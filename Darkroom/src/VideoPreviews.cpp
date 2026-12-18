#include "VideoPreviews.h"
#include "ImageEncoding/ImageEncoding.h"
#include "VideoDecoding/VideoDecoding.h"

#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QChar>
#include <QDebug>
#include <QDir>
#include <QSize>
RESTORE_COMPILER_WARNINGS

#include <climits>
#include <cmath>
#include <expected>

namespace {

// Width follows the display aspect; decodeFrame never enlarges, so smaller sources keep their size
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

	// The duration is part of the result; decodeFrame reads it again for each frame
	const std::expected<VideoProperties, QString> properties = readVideoProperties(videoFilePath);
	if (!properties)
		return failed(properties.error());
	if (properties->durationS <= 0)
		return failed(QStringLiteral("no duration"));
	durationMs = std::llround(properties->durationS * 1000);

	for (int i = 0; i < frameCount; ++i)
	{
		// The same 10%-90% window as pickEvenlySpacedFrames
		const double fraction = frameCount == 1 ? 0.1 : 0.1 + 0.8 * i / (frameCount - 1);
		const DecodedFrame frame = decodeFrame(videoFilePath, FramePosition::Exact, FractionOfDuration{ fraction }, PreviewFrameBox,
			Decoding::SoftwareFirst, isCancelled);
		if (frame.failure == DecodeFailure::Cancelled)
			return { .status = PreviewResult::Status::Cancelled, .durationMs = durationMs };
		if (frame.image.isNull())
			return failed(frame.decoder.isEmpty() ? frame.error : frame.error + QStringLiteral("; decoders tried: ") + frame.decoder);

		const QString framePath = destinationFolder + QStringLiteral("/%1.jpg").arg(i + 1, 4, 10, QChar('0'));
		if (const QString error = ImageEncoding::writeImage(frame.image, {}, framePath, { .mimeType = "image/jpeg", .quality = PreviewJpegQuality }, {});
			!error.isEmpty())
			return failed(error);
	}
	return { .status = PreviewResult::Status::Ok, .durationMs = durationMs };
}

} // namespace VideoPreviews
