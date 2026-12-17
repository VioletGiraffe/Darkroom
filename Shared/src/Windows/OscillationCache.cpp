#include "Windows/OscillationCache.h"
#include "Core/CpuThreadPool.h"
#include "ImageDecoding/ImageDecoding.h"
#include "ImageEncoding/ImageEncoding.h"

#include "assert/advanced_assert.h"
#include "threading/thread_helpers.h"

DISABLE_COMPILER_WARNINGS
#include <QScopeGuard>
#include <QVideoFrameFormat>
RESTORE_COMPILER_WARNINGS

#include <atomic>
#include <cstdint>
#include <cstddef>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <vector>

std::expected<OscillationCache, OscillationCacheFailure> prepareOscillationCache(const QString& videoPath, const OscillationRequest& request,
	OscillationJpegSettings jpeg, VideoDecoding::Decoding decoding, const std::function<bool()>& isCancelled)
{
	const int frameCount = request.expectedFrameCount();
	assert_and_return_r(frameCount > 0, std::unexpected{ OscillationCacheFailure{ .error = QStringLiteral("invalid request") } });
	// By distinct frame, in order: at most one per grid point, so the tasks never see the vector grow
	std::vector<QByteArray> encoded(static_cast<size_t>(frameCount));
	std::vector<int> repeats;
	repeats.reserve(encoded.size());
	std::atomic<bool> scalingFailed{ false }, encodingFailed{ false };

	// A scaler serves one task at a time
	std::mutex idleScalersMutex;
	std::vector<std::unique_ptr<VideoDecoding::YuvScaler>> idleScalers;

	// Bounds the decoded frames held for the CPU threads when the decode outpaces the scaling and encoding: a 4K 10-bit frame takes 25 MB
	const size_t maxFramesInFlight = 2 * static_cast<size_t>(CpuCount::get().logicalProcessorCount());
	static constexpr size_t MaxBytesInFlight = size_t{ 256 } << 20;
	struct FrameInFlight
	{
		std::future<void> done;
		size_t bytes;
	};
	std::deque<FrameInFlight> framesInFlight;
	// The queued encodes write to the locals above: a throw must not leave before they finish
	const auto finishEncodesOnThrow = qScopeGuard([&] {
		for (const FrameInFlight& frame : framesInFlight)
		{
			if (frame.done.valid()) // not when queuing its task threw
				frame.done.wait();
		}
	});
	size_t bytesInFlight = 0;
	const auto waitForEncoding = [&](size_t framesLeft, size_t bytesLeft) {
		while (!framesInFlight.empty() && (framesInFlight.size() > framesLeft || bytesInFlight > bytesLeft))
		{
			// A task that threw, logged by the pool, left its frame without a JPEG
			try
			{
				framesInFlight.front().done.get();
			}
			catch (const std::future_error&)
			{
				encodingFailed = true;
			}
			bytesInFlight -= framesInFlight.front().bytes;
			framesInFlight.pop_front();
		}
	};

	const auto encodeFrame = [&](VideoDecoding::UnscaledFrame frame, int frameRepeats) {
		const size_t index = repeats.size();
		repeats.push_back(frameRepeats);
		const size_t frameBytes = frame.bytes();
		// Listed before the task is queued, so that finishEncodesOnThrow never misses a queued task
		FrameInFlight& inFlight = framesInFlight.emplace_back(FrameInFlight{ .bytes = frameBytes });
		inFlight.done = cpuThreadPool().enqueueWithFuture(
			[&encoded, &scalingFailed, &encodingFailed, &idleScalersMutex, &idleScalers, index, jpeg, frame = std::move(frame)] () mutable {
				// Released before the future is ready: the pool destroys a task's captures only after that
				const VideoDecoding::UnscaledFrame unscaled = std::move(frame);
				std::unique_ptr<VideoDecoding::YuvScaler> scaler;
				{
					const std::lock_guard lock{ idleScalersMutex };
					if (!idleScalers.empty())
					{
						scaler = std::move(idleScalers.back());
						idleScalers.pop_back();
					}
				}
				if (!scaler)
					scaler = std::make_unique<VideoDecoding::YuvScaler>();

				const VideoDecoding::YuvFrame yuv = scaler->scale(unscaled);
				if (!yuv.planes[0])
					scalingFailed = true;
				else
				{
					encoded[index] = ImageEncoding::encodeYuv420Jpeg(yuv.planes, yuv.strides, yuv.size, jpeg.quality, jpeg.optimizeHuffman);
					if (encoded[index].isEmpty())
						encodingFailed = true;
				}

				const std::lock_guard lock{ idleScalersMutex };
				idleScalers.push_back(std::move(scaler));
			});
		bytesInFlight += frameBytes;
		waitForEncoding(maxFramesInFlight, MaxBytesInFlight);
		return !scalingFailed && !encodingFailed;
	};
	const VideoDecoding::FrameSequence sequence = VideoDecoding::decodeFrames(videoPath, static_cast<double>(request.startMs) / 1000, request.frameRate,
		frameCount, request.frameSize, decoding, encodeFrame, isCancelled);
	waitForEncoding(0, 0);

	// Before the sequence's failure: the stop these cause reads as a cancellation
	if (scalingFailed)
		return std::unexpected{ OscillationCacheFailure{ .error = QStringLiteral("frame scaling failed") } };
	if (encodingFailed)
		return std::unexpected{ OscillationCacheFailure{ .error = QStringLiteral("JPEG encoding failed") } };
	if (!sequence.error.isEmpty())
		return std::unexpected{ OscillationCacheFailure{ .kind = sequence.failure, .error = sequence.error } };

	OscillationCache cache{ .rotation = sequence.rotation, .matrix = sequence.matrix, .fullRange = sequence.fullRange, .decoder = sequence.decoder };
	cache.storedSize = sequence.rotation % 180 != 0 ? request.frameSize.transposed() : request.frameSize;
	cache.frames.reserve(static_cast<size_t>(frameCount));
	for (size_t i = 0; i < repeats.size(); ++i)
		cache.frames.insert(cache.frames.end(), static_cast<size_t>(repeats[i]), encoded[i]);
	return cache;
}

int oscillationDecodeScaleEighths(const OscillationCache& cache, QSize uprightBox)
{
	const QSize uprightSize = cache.rotation % 180 != 0 ? cache.storedSize.transposed() : cache.storedSize;
	return ImageDecoding::reducedDecodeScaleEighths(uprightSize, uprightBox);
}

QVideoFrame oscillationVideoFrame(const OscillationCache& cache, size_t index, int scaleEighths)
{
	// Even sides hold the padded planes decodeYuv420Jpeg writes
	// QVideoWidget ignores a format's viewport, so the padding is shown
	const QSize scaled = ImageDecoding::dctScaledSize(cache.storedSize, scaleEighths);
	QVideoFrameFormat format{ QSize{ scaled.width() + scaled.width() % 2, scaled.height() + scaled.height() % 2 }, QVideoFrameFormat::Format_YUV420P };
	format.setColorSpace(cache.matrix == VideoDecoding::YuvMatrix::Bt601   ? QVideoFrameFormat::ColorSpace_BT601
		: cache.matrix == VideoDecoding::YuvMatrix::Bt2020                ? QVideoFrameFormat::ColorSpace_BT2020
		                                                                  : QVideoFrameFormat::ColorSpace_BT709);
	format.setColorRange(cache.fullRange ? QVideoFrameFormat::ColorRange_Full : QVideoFrameFormat::ColorRange_Video);
	// On the format, not the frame: QVideoWidget draws with the format's rotation only
	format.setRotation(static_cast<QtVideo::Rotation>(cache.rotation));
	QVideoFrame frame{ format };
	if (!frame.map(QVideoFrame::WriteOnly))
		return {};
	uint8_t* const planes[3]{ frame.bits(0), frame.bits(1), frame.bits(2) };
	const int strides[3]{ frame.bytesPerLine(0), frame.bytesPerLine(1), frame.bytesPerLine(2) };
	const bool decoded = ImageDecoding::decodeYuv420Jpeg(cache.frames[index], cache.storedSize, planes, strides, scaleEighths);
	frame.unmap();
	if (!decoded)
		return {};
	return frame;
}
