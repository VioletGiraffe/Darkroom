#include "VideoPreviews.h"
#include "Core/IoThreadPool.h"
#include "ImageEncoding/ImageEncoding.h"
#include "VideoDecoding/DecodeDispatcher.h"

#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QChar>
#include <QDebug>
#include <QDir>
#include <QImage>
#include <QSize>
RESTORE_COMPILER_WARNINGS

#include <climits>
#include <cmath>
#include <future>
#include <memory>
#include <utility>
#include <vector>

namespace {

// Width follows the display aspect; the decode never enlarges, so smaller sources keep their size
constexpr QSize PreviewFrameBox{ INT_MAX, 360 };

// Independent of the full extraction's quality setting
constexpr int PreviewJpegQuality = 80;

VideoPreviews::PreviewResult failed(const QString& videoFilePath, const QString& reason, int64_t durationMs)
{
	qInfo().noquote() << "Video preview failed:" << videoFilePath << "-" << reason;
	return { .status = VideoPreviews::PreviewResult::Status::Failed, .durationMs = durationMs };
}

// The decoded frames on their way to the files.
// Reports Failed when destroyed before report(): the write threw, or IoThreadPool dropped the task at shutdown.
// Never copied: a copy would report too.
struct PreviewFiles
{
	~PreviewFiles()
	{
		if (onDone)
			report(failed(videoFilePath, QStringLiteral("the files were not written"), durationMs));
	}

	void report(VideoPreviews::PreviewResult result) { std::exchange(onDone, nullptr)(result); }

	QString videoFilePath;
	QString destinationFolder;
	std::vector<VideoDecoding::DecodedFrame> frames;
	int64_t durationMs = -1;
	std::function<void(VideoPreviews::PreviewResult)> onDone;
};

void writePreviewFiles(PreviewFiles& files)
{
	if (!QDir{}.mkpath(files.destinationFolder))
		return files.report(failed(files.videoFilePath, QStringLiteral("cannot create ") + files.destinationFolder, files.durationMs));
	for (size_t i = 0; i < files.frames.size(); ++i)
	{
		const QString framePath = files.destinationFolder + QStringLiteral("/%1.jpg").arg(i + 1, 4, 10, QChar('0'));
		if (const QString error = ImageEncoding::writeImage(files.frames[i].image, {}, framePath, { .mimeType = "image/jpeg", .quality = PreviewJpegQuality }, {});
			!error.isEmpty())
			return files.report(failed(files.videoFilePath, error, files.durationMs));
	}
	files.report({ .status = VideoPreviews::PreviewResult::Status::Ok, .durationMs = files.durationMs });
}

} // namespace

namespace VideoPreviews {

void generateAsync(const QString& videoFilePath, const QString& destinationFolder, int frameCount, std::function<bool()> isCancelled,
	std::function<void(PreviewResult)> onDone)
{
	using namespace VideoDecoding;
	assert_and_return_r(frameCount > 0, onDone(failed(videoFilePath, QStringLiteral("no frames requested"), -1)));

	FrameRequest request{ .path = videoFilePath, .position = FramePosition::Exact, .box = PreviewFrameBox,
		// The interlacing chooses the decoding, and an MP4's header may not state it
		.streamInfo = StreamInfo::Read, .isCancelled = std::move(isCancelled) };
	request.times.reserve(static_cast<size_t>(frameCount));
	// The same 10%-90% window as pickEvenlySpacedFrames
	for (int i = 0; i < frameCount; ++i)
		request.times.push_back(FractionOfDuration{ frameCount == 1 ? 0.1 : 0.1 + 0.8 * i / (frameCount - 1) });

	dispatchDecode(std::move(request), [videoFilePath, destinationFolder, onDone = std::move(onDone)](RequestedFrames decoded) {
		const int64_t durationMs = decoded.durationS > 0 ? std::llround(decoded.durationS * 1000) : -1;
		if (const DecodedFrame& failure = decoded.failure; !failure.error.isEmpty())
		{
			if (failure.failure == DecodeFailure::Cancelled)
				return onDone({ .status = PreviewResult::Status::Cancelled, .durationMs = durationMs });
			return onDone(failed(videoFilePath,
				failure.decoder.isEmpty() ? failure.error : failure.error + QStringLiteral("; decoders tried: ") + failure.decoder, durationMs));
		}
		// The encoding and the writes: off the decoder, on the destination's I/O worker.
		// Built in place: PreviewFiles has no move constructor, so make_unique from a temporary would copy it.
		std::unique_ptr<PreviewFiles> files{ new PreviewFiles{ .videoFilePath = videoFilePath, .destinationFolder = destinationFolder,
			.frames = std::move(decoded.frames), .durationMs = durationMs, .onDone = onDone } };
		IoThreadPool::enqueue(destinationFolder, [files = std::move(files)] { writePreviewFiles(*files); });
	});
}

PreviewResult generate(const QString& videoFilePath, const QString& destinationFolder, int frameCount, std::function<bool()> isCancelled)
{
	// Shared with onDone: set_value may still be running when the wait returns and this call ends
	auto promise = std::make_shared<std::promise<PreviewResult>>();
	std::future<PreviewResult> result = promise->get_future();
	generateAsync(videoFilePath, destinationFolder, frameCount, std::move(isCancelled), [promise](PreviewResult preview) { promise->set_value(preview); });
	return result.get();
}

} // namespace VideoPreviews
