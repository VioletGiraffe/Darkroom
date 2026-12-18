#include "VideoPreviews.h"
#include "ImageEncoding/ImageEncoding.h"
#include "VideoDecoding/VideoDecoding.h"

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
#include <expected>
#include <vector>

namespace {

// Width follows the display aspect; the decode never enlarges, so smaller sources keep their size
constexpr QSize PreviewFrameBox{ INT_MAX, 360 };

// Independent of the full extraction's quality setting
constexpr int PreviewJpegQuality = 80;

} // namespace

namespace VideoPreviews {

PreviewResult generate(const QString& videoFilePath, const QString& destinationFolder, int frameCount, const std::function<bool()>& isCancelled)
{
	using namespace VideoDecoding;

	int64_t durationMs = -1;
	const auto failed = [&](const QString& reason) {
		qInfo().noquote() << "Video preview failed:" << videoFilePath << "-" << reason;
		return PreviewResult{ .status = PreviewResult::Status::Failed, .durationMs = durationMs };
	};
	assert_and_return_r(frameCount > 0, failed(QStringLiteral("no frames requested")));

	if (isCancelled && isCancelled())
		return { .status = PreviewResult::Status::Cancelled };
	if (!QDir{}.mkpath(destinationFolder))
		return failed(QStringLiteral("cannot create ") + destinationFolder);

	// The duration is part of the result, and the interlacing chooses the decoding; decodeExactFrames reads the header again
	const std::expected<VideoProperties, QString> properties = readVideoProperties(videoFilePath);
	if (!properties)
		return failed(properties.error());
	if (properties->durationS <= 0)
		return failed(QStringLiteral("no duration"));
	durationMs = std::llround(properties->durationS * 1000);

	// The same 10%-90% window as pickEvenlySpacedFrames
	std::vector<FractionOfDuration> times;
	times.reserve(static_cast<size_t>(frameCount));
	for (int i = 0; i < frameCount; ++i)
		times.push_back(FractionOfDuration{ frameCount == 1 ? 0.1 : 0.1 + 0.8 * i / (frameCount - 1) });
	const std::expected<std::vector<DecodedFrame>, DecodedFrame> frames =
		decodeExactFrames(videoFilePath, times, PreviewFrameBox, decodingFor(*properties, Decoding::HardwareWhenSlotFree), isCancelled);
	if (!frames)
	{
		const DecodedFrame& failure = frames.error();
		if (failure.failure == DecodeFailure::Cancelled)
			return { .status = PreviewResult::Status::Cancelled, .durationMs = durationMs };
		return failed(failure.decoder.isEmpty() ? failure.error : failure.error + QStringLiteral("; decoders tried: ") + failure.decoder);
	}

	for (int i = 0; i < frameCount; ++i)
	{
		const QString framePath = destinationFolder + QStringLiteral("/%1.jpg").arg(i + 1, 4, 10, QChar('0'));
		const QImage& image = (*frames)[static_cast<size_t>(i)].image;
		if (const QString error = ImageEncoding::writeImage(image, {}, framePath, { .mimeType = "image/jpeg", .quality = PreviewJpegQuality }, {});
			!error.isEmpty())
			return failed(error);
	}
	return { .status = PreviewResult::Status::Ok, .durationMs = durationMs };
}

} // namespace VideoPreviews
