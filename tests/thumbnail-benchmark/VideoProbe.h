#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <expected>

struct VideoInfo
{
	QString path;
	QString codec; // FFmpeg's codec name, with the bit depth appended when it is above 8: "hevc 10-bit"
	int bitDepth = 8;
	QSize displaySize; // the sample aspect ratio and the rotation applied
	bool rotated = false;
	bool interlaced = false;
	bool moovAtEnd = false; // MP4 and MOV: the index after the media data
};

// The first video stream of the file, read by Qt's FFmpeg (VideoDecoding). Fails on a file without one, or without a duration: an image, for one.
[[nodiscard]] std::expected<VideoInfo, QString> probeVideo(const QString& path);
