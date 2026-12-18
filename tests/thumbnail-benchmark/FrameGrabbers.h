#pragma once

#include "VideoDecoding/VideoDecoding.h"

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QImage>
#include <QMediaPlayer>
#include <QSize>
#include <QString>
#include <QVideoSink>
RESTORE_COMPILER_WARNINGS

struct VideoInfo;

struct Grab
{
	QImage image; // null on failure
	QString error;
	double ms = 0;
	double frameTimeS = -1; // the start of the frame delivered; negative when the method does not report it
	QString log; // the method's diagnostics; empty unless collected
};

// One player for every grab, as a thumbnail source would keep it. The frame comes at the video's own size.
// Requires the GUI thread: it runs an event loop until the frame arrives.
class QtMultimediaGrabber
{
public:
	QtMultimediaGrabber();

	// collectLog captures the multimedia backend's decoder selection messages
	[[nodiscard]] Grab grabFirstFrame(const VideoInfo& video, int timeoutMs, bool collectLog);

private:
	QVideoSink _sink;
	QMediaPlayer _player; // after _sink: destroyed before it
};

enum class LibavDecoding {
	Software,
	HardwareFirst, // the platform's decoding device decodes, the first grab creating it
	// HardwareFirst while one of the slots setLibavHardwareSlots sets is free, else SoftwareFirst.
	// MPEG-2, WMV3 and interlaced H.264 decode as SoftwareFirst and take no slot.
	HardwareWhenSlotFree,
};

// Before the first HardwareWhenSlotFree grab
void setLibavHardwareSlots(int count);

// In this process, by Qt Multimedia's own FFmpeg libraries: see Shared's VideoDecoding. The frame comes scaled to fit box.
// The duration is read inside the timed grab, as decodeFrame reads it.
// collectLog sets the log to the decoder that ran. No timeout: the grab runs on the calling thread.
[[nodiscard]] Grab grabWithLibav(const VideoInfo& video, VideoDecoding::FramePosition position, double durationFraction, QSize box, LibavDecoding decoding,
	bool collectLog);

// The frames of Darkroom's video preview, placed and sized as VideoPreviews::generate places and sizes them: frameCount exact frames evenly spaced
// from 10% to 90% of the duration, fitted to 360 px high, each decode opening the file. Decoded as grabWithLibav decodes.
// Untimed and not done here: the preview's duration read and its JPEG encoding.
// ms sums the decodes; the rest is the last frame's, or the first failure's.
[[nodiscard]] Grab grabPreviewWithLibav(const VideoInfo& video, int frameCount, LibavDecoding decoding, bool collectLog);

// Stores nothing it extracts, but returns a thumbnail already cached: see qtutils' systemThumbnail.
[[nodiscard]] Grab grabWithSystemThumbnailer(const QString& path, int size);
[[nodiscard]] bool systemThumbnailIsCached(const QString& path, int size);
