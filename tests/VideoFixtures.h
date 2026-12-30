#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QImage>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <cmath>

// Made by tests/data/video/make_video_fixtures.ps1:
//   frames.mp4 - 30 frames at 10 fps, a keyframe every 10, B-frames; frame N is a flat gray of luma 16 + 7N
//   frames.mkv - the same stream in Matroska
//   frames.ts - the same stream in MPEG-TS, which has no index
//   frames-gap.mkv - the same stream in Matroska, frames 20 and later 0.5 s later: frame 19 is followed by a gap
//   frames.avi - the same stream in AVI: frame N shows from 0.1 + N / 10 s, and the last one has no timestamp
//   audio-first.mkv - the same video 0.5 s after the start of an audio track
//   hevc-10bit.mp4, hevc-8bit.mp4 - 10 flat frames of 256x256 in HEVC at those bit depths
//   h264-interlaced.mp4 - 25 flat frames of interlaced H.264, whose field order an MP4 header never states
//   h264-interlaced.mkv - the same stream in Matroska, whose header states it
//   anamorphic-rotated.mp4 - 5 flat frames of 128x96 with a sample aspect of 2:1 and a 90-degree display rotation: shown as 96x256
//   phone-tags.mp4 - 5 flat frames of 128x96 with a sample aspect of 2:1 and a PQ transfer that only the H.264 stream states, and a phone's tags
inline const QString VideosFolder = QStringLiteral(TEST_VIDEOS_DIR);

// The frames fixture's N from a frame's gray, flat across the frame: limited range maps luma 16 + 7N to 7N * 255 / 219
[[nodiscard]] inline int fixtureFrameIndex(const QImage& frame)
{
	const int gray = qGray(frame.pixel(frame.width() / 2, frame.height() / 2));
	return static_cast<int>(std::lround(gray * 219 / (7 * 255.0)));
}
