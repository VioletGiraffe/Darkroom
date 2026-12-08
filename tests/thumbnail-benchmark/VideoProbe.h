#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <expected>
#include <vector>

struct VideoInfo
{
	QString path;
	QString codec; // ffprobe's codec name, with the bit depth appended when it is above 8: "hevc 10-bit"
	QSize displaySize; // the sample aspect ratio and the rotation applied
	double durationS = 0;
	// Ascending, relative to the start of the file, as -ss and QMediaPlayer::setPosition count. Empty when no keyframe has a timestamp.
	std::vector<double> keyframesS;
};

// The first video stream of the file, read by ffprobe. Fails on a file without one, or without a duration: an image, for one.
[[nodiscard]] std::expected<VideoInfo, QString> probeVideo(const QString& ffprobe, const QString& path);
