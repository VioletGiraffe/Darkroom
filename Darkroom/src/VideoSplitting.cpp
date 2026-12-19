#include "VideoSplitting.h"
#include "Core/CpuThreadPool.h"
#include "Core/IoThreadPool.h"
#include "ImageEncoding/ImageEncoding.h"
#include "VideoDecoding/VideoDecoding.h"

#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "threading/cinterruptablethread.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QChar>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QScopeGuard>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace {

// Against software, with DXVA2: faster on a UHD 630; on an RTX 3070 faster for HEVC and WMV3, slower for H.264 (docs/video-frame-extraction-performance.md).
// MPEG-2 decodes in software: see Decoding::HardwareFirst.
constexpr VideoDecoding::Decoding SplitDecoding = VideoDecoding::Decoding::HardwareFirst;

// How often the calling thread reports the progress and a waiting decode reads the cancellation
constexpr std::chrono::milliseconds PollInterval{ 100 };

// The frames between their decode and the end of their file's write, and the first error among them
class FramesInFlight
{
public:
	// A frame's place, given back once: by release(), else with an error by the destructor (a task that threw, or one a pool dropped at shutdown)
	class Place
	{
	public:
		Place(Place&& other) noexcept : _owner{ std::exchange(other._owner, nullptr) }, _bytes{ other._bytes } {}
		Place& operator=(Place&&) = delete;

		~Place()
		{
			if (_owner)
				_owner->release(_bytes, QStringLiteral("a frame was not written"));
		}

		// error: empty on success
		void release(const QString& error) { std::exchange(_owner, nullptr)->release(_bytes, error); }

	private:
		friend class FramesInFlight;
		Place(FramesInFlight& owner, size_t bytes) noexcept : _owner{ &owner }, _bytes{ bytes } {}

		FramesInFlight* _owner;
		size_t _bytes;
	};

	explicit FramesInFlight(size_t maxFrames) : _maxFrames{ maxFrames } {}

	// Waits for a place for a decoded frame of bytes. Empty once a frame failed or stop() returns true; stop() is called under the lock.
	[[nodiscard]] std::optional<Place> acquire(size_t bytes, const std::function<bool()>& stop)
	{
		std::unique_lock lock{ _mutex };
		// One frame is admitted whatever its size
		while (_error.isEmpty() && (_frames >= _maxFrames || (_frames > 0 && _bytes + bytes > MaxBytes)))
		{
			if (stop())
				return std::nullopt;
			_changed.wait_for(lock, PollInterval);
		}
		if (!_error.isEmpty())
			return std::nullopt;
		++_frames;
		_bytes += bytes;
		return Place{ *this, bytes };
	}

	// True once no frame is in flight, waiting up to timeout
	[[nodiscard]] bool waitUntilEmpty(std::chrono::milliseconds timeout)
	{
		std::unique_lock lock{ _mutex };
		return _changed.wait_for(lock, timeout, [this] { return _frames == 0; });
	}

	[[nodiscard]] QString error() const
	{
		const std::lock_guard lock{ _mutex };
		return _error;
	}

	[[nodiscard]] bool failed() const
	{
		const std::lock_guard lock{ _mutex };
		return !_error.isEmpty();
	}

private:
	// Only through a Place. error: empty on success.
	void release(size_t bytes, const QString& error)
	{
		{
			const std::lock_guard lock{ _mutex };
			--_frames;
			_bytes -= bytes;
			if (_error.isEmpty())
				_error = error;
		}
		_changed.notify_all();
	}

	// Bounds the decoded frames held when the decode outpaces the encoding and the writes: a 4K 10-bit frame takes 25 MB
	static constexpr size_t MaxBytes = size_t{ 256 } << 20;

	mutable std::mutex _mutex;
	std::condition_variable _changed;
	const size_t _maxFrames;
	size_t _frames = 0;
	size_t _bytes = 0;
	QString _error;
};

// Empty on success, else the error
QString writeFrameFile(const QString& path, const QByteArray& bytes)
{
	QFile file{ path };
	if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
		return QStringLiteral("cannot write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
	file.close();
	if (file.error() != QFileDevice::NoError)
		return QStringLiteral("cannot write %1: %2").arg(QDir::toNativeSeparators(path), file.errorString());
	return {};
}

} // namespace

namespace VideoSplitting {

SplitResult splitVideoIntoFrames(const QString& videoFilePath, const QString& outputFolder, const SplitOptions& options,
	const std::atomic<bool>& cancelled, const std::function<void(double)>& onProgress)
{
	using Status = SplitResult::Status;
	if (!QFileInfo::exists(videoFilePath))
		return { .status = Status::SourceMissing };
	if (!QDir{}.mkpath(outputFolder))
		return { .status = Status::FolderCreateFailed };
	// Dismissed on success only
	auto removeOutput = qScopeGuard([&outputFolder] { assert_r(QDir(outputFolder).removeRecursively()); });

	// For the progress
	const std::expected<VideoDecoding::VideoProperties, QString> properties = VideoDecoding::readVideoProperties(videoFilePath);
	if (!properties)
		return { .status = Status::DecodeFailed, .error = properties.error() };

	const QString filePrefix = outputFolder + QChar('/');
	const QString fileSuffix = QChar('_') + QFileInfo(videoFilePath).completeBaseName() + (options.tiff ? QStringLiteral(".tif") : QStringLiteral(".jpg"));
	const ImageEncoding::EncodingOptions encoding{ .mimeType = options.tiff ? QStringLiteral("image/tiff") : QStringLiteral("image/jpeg"),
		.quality = options.jpegQuality };

	// Every task below refers to these: the function returns only once framesInFlight is empty
	FramesInFlight framesInFlight{ 2 * cpuThreadPool().maxWorkersCount() };
	std::mutex idleScalersMutex;
	std::vector<std::unique_ptr<VideoDecoding::RgbScaler>> idleScalers; // a scaler serves one task at a time
	const auto takeScaler = [&idleScalersMutex, &idleScalers] {
		const std::lock_guard lock{ idleScalersMutex };
		if (idleScalers.empty())
			return std::make_unique<VideoDecoding::RgbScaler>();
		std::unique_ptr<VideoDecoding::RgbScaler> scaler = std::move(idleScalers.back());
		idleScalers.pop_back();
		return scaler;
	};
	const auto returnScaler = [&idleScalersMutex, &idleScalers](std::unique_ptr<VideoDecoding::RgbScaler> scaler) {
		const std::lock_guard lock{ idleScalersMutex };
		idleScalers.push_back(std::move(scaler));
	};

	// The decode thread's, read once it has joined: a throw out of the decode leaves the failure
	VideoDecoding::FrameSequence sequence{ .failure = VideoDecoding::DecodeFailure::Other, .error = QStringLiteral("the decode did not finish") };
	int frameCount = 0;
	std::atomic<double> decodedS{ -1 }; // the latest frame's time
	std::promise<void> decodeFinished;
	const std::future<void> decoded = decodeFinished.get_future();

	CInterruptableThread decoder{ "Video splitting" };
	decoder.start([&](const std::atomic<bool>&) {
		const auto publishFinished = qScopeGuard([&] { decodeFinished.set_value(); });
		const auto isCancelled = [&cancelled] { return cancelled.load(); };
		sequence = VideoDecoding::decodeEveryNthFrame(videoFilePath, options.frameStep, SplitDecoding,
			[&](VideoDecoding::UnscaledFrame frame, double timeS) {
				std::optional<FramesInFlight::Place> place = framesInFlight.acquire(frame.bytes(), isCancelled);
				if (!place)
					return false;
				if (timeS >= 0)
					decodedS = timeS;
				const QString path = filePrefix + QStringLiteral("%1").arg(++frameCount, 4, 10, QChar('0')) + fileSuffix;
				cpuThreadPool().enqueue(
					[&cancelled, &takeScaler, &returnScaler, encoding, path, place = std::move(*place), frame = std::move(frame)]() mutable {
						if (cancelled)
							return place.release({});

						QImage image;
						{
							// Released once converted
							const VideoDecoding::UnscaledFrame unscaled = std::move(frame);
							std::unique_ptr<VideoDecoding::RgbScaler> scaler = takeScaler();
							image = scaler->scale(unscaled);
							returnScaler(std::move(scaler));
						}
						if (image.isNull())
							return place.release(QStringLiteral("a frame's conversion to RGB failed"));
						ImageEncoding::EncodedFile encoded = ImageEncoding::encodeImage(image, {}, encoding, {});
						if (encoded.bytes.isEmpty())
							return place.release(QStringLiteral("encoding a frame failed: ") + encoded.error);

						IoThreadPool::enqueue(path, [path, place = std::move(place), bytes = std::move(encoded.bytes)]() mutable {
							place.release(writeFrameFile(path, bytes));
						});
					});
				return true;
			},
			[&] { return cancelled.load() || framesInFlight.failed(); });
	});

	const auto reportProgress = [&] {
		if (onProgress)
			onProgress(properties->durationS > 0 && decodedS >= 0 ? std::clamp(decodedS / properties->durationS, 0.0, 1.0) : -1.0);
	};
	while (decoded.wait_for(PollInterval) != std::future_status::ready)
		reportProgress();
	decoder.join();
	while (!framesInFlight.waitUntilEmpty(PollInterval))
		reportProgress();

	if (cancelled)
		return { .status = Status::Cancelled };
	if (const QString error = framesInFlight.error(); !error.isEmpty())
		return { .status = Status::WriteFailed, .error = error };
	if (!sequence.error.isEmpty())
	{
		return { .status = Status::DecodeFailed,
			.error = sequence.decoder.isEmpty() ? sequence.error : sequence.error + QStringLiteral("; decoders tried: ") + sequence.decoder };
	}
	removeOutput.dismiss();
	return { .status = Status::Ok, .frameCount = frameCount };
}

} // namespace VideoSplitting
