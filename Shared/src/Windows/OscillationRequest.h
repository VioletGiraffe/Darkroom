#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QSize>
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

// The interval of a video that oscillating playback caches as frames, their size and rate
struct OscillationRequest
{
	qint64 startMs = 0;
	qint64 endMs = 0;
	QSize frameSize;
	qreal frameRate = 0;

	[[nodiscard]] int expectedFrameCount() const;
	// ffmpeg's frame count may exceed the expected one by a frame or two
	[[nodiscard]] int maximumFrameCount() const;
};

// The interval of a video of videoSize and videoFrameRate, within the cache's limits: the size capped, the aspect kept, each side even,
// and empty when a side would be under 2; the rate capped, the cap when the rate is not finite or not positive.
[[nodiscard]] OscillationRequest makeOscillationRequest(qint64 startMs, qint64 endMs, QSize videoSize, qreal videoFrameRate);

// ffmpeg's arguments for the request's cache: MJPEG frames on stdout, split by OscillationMjpegBoundary
[[nodiscard]] QStringList oscillationFfmpegArguments(const OscillationRequest& request, const QString& videoPath);
inline constexpr const char* OscillationMjpegBoundary = "darkroom_oscillation";
