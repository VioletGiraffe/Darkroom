#include "Windows/OscillationRequest.h"

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QDir>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace {

constexpr int OscillationJpegQuality = 2;

// With VideoPlayerWindow's interval limit, these keep the cache's worst-case memory acceptable; no separate byte cap is needed
constexpr qreal MaxOscillationFrameRate = 60.0;
constexpr QSize MaxOscillationFrameSize{ 2560, 1440 }; // for a landscape frame; transposed for a portrait one
constexpr int ExpectedFrameCountAllowance = 2;

} // namespace

int OscillationRequest::expectedFrameCount() const
{
	return static_cast<int>(std::ceil((endMs - startMs) * frameRate / 1000.0));
}

int OscillationRequest::maximumFrameCount() const
{
	return expectedFrameCount() + ExpectedFrameCountAllowance;
}

OscillationRequest makeOscillationRequest(qint64 startMs, qint64 endMs, QSize videoSize, qreal videoFrameRate, QSize screenSize)
{
	const QSize sizeLimit = videoSize.height() > videoSize.width() ? MaxOscillationFrameSize.transposed() : MaxOscillationFrameSize;
	QSize frameSize = videoSize;
	for (const QSize box : { sizeLimit, screenSize })
	{
		if (frameSize.width() > box.width() || frameSize.height() > box.height())
			frameSize.scale(box, Qt::KeepAspectRatio);
	}
	frameSize = { frameSize.width() / 2 * 2, frameSize.height() / 2 * 2 };
	if (frameSize.width() < 2 || frameSize.height() < 2)
		frameSize = {};

	const qreal frameRate = std::isfinite(videoFrameRate) && videoFrameRate > 0 ? std::min(videoFrameRate, MaxOscillationFrameRate) : MaxOscillationFrameRate;
	return { .startMs = startMs, .endMs = endMs, .frameSize = frameSize, .frameRate = frameRate };
}

QStringList oscillationFfmpegArguments(const OscillationRequest& request, const QString& videoPath)
{
	const qreal durationSeconds = (request.endMs - request.startMs) / qreal(1000);
	const QString filter = QString("fps=%1:start_time=0,scale=%2:%3,setsar=1")
		.arg(QString::number(request.frameRate, 'f', 6))
		.arg(request.frameSize.width())
		.arg(request.frameSize.height());
	return {
		"-nostdin",
		"-hide_banner",
		"-loglevel", "error",
		"-ss", QString::number(request.startMs / qreal(1000), 'f', 3),
		"-i", QDir::toNativeSeparators(videoPath),
		"-map", "0:v:0",
		"-an",
		"-sn",
		"-dn",
		"-t", QString::number(durationSeconds, 'f', 3),
		"-vf", filter,
		"-frames:v", QString::number(request.maximumFrameCount()),
		"-c:v", "mjpeg",
		"-q:v", QString::number(OscillationJpegQuality),
		"-f", "mpjpeg",
		"-boundary_tag", OscillationMjpegBoundary,
		"pipe:1",
	};
}
