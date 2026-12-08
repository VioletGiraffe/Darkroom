#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QImage>
#include <QMediaPlayer>
#include <QSize>
#include <QString>
#include <QVideoSink>
RESTORE_COMPILER_WARNINGS

#include <optional>

struct VideoInfo;

struct Grab
{
	QImage image; // null on failure
	QString error;
	double ms = 0;
	double frameTimeS = -1; // the start of the frame delivered; negative when the method does not report it
	QString log; // the method's diagnostics; empty unless collected
};

// No time: the first frame. Otherwise the frame showing at timeS.
struct FrameRequest
{
	std::optional<double> timeS;
	bool timeIsInKeyframe = false; // the frame at timeS is a keyframe: nothing past it needs decoding
};

// ffmpeg scales the frame to fit box, never up. hwaccel lets it pick a hardware decoder, which it falls back from silently;
// AV1 then goes through FFmpeg's own av1 decoder, which decodes only in hardware.
// collectLog runs ffmpeg with verbose logging, which also costs time.
[[nodiscard]] Grab grabWithFfmpeg(const QString& ffmpeg, bool hwaccel, const VideoInfo& video, const FrameRequest& request, QSize box, int timeoutMs,
	bool collectLog);

// One player for every grab, as a thumbnail source would keep it. The frame comes at the video's own size.
// Requires the GUI thread: it runs an event loop until the frame arrives.
class QtMultimediaGrabber
{
public:
	QtMultimediaGrabber();

	// collectLog captures the multimedia backend's decoder selection messages
	[[nodiscard]] Grab grab(const VideoInfo& video, const FrameRequest& request, int timeoutMs, bool collectLog);

private:
	QVideoSink _sink;
	QMediaPlayer _player; // after _sink: destroyed before it
};

// Stores nothing it extracts, but returns a thumbnail already cached: see qtutils' systemThumbnail.
[[nodiscard]] Grab grabWithSystemThumbnailer(const QString& path, int size);
[[nodiscard]] bool systemThumbnailIsCached(const QString& path, int size);
