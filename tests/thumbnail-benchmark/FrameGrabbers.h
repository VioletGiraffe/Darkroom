#pragma once

#include "VideoDecoding/DecodeDispatcher.h"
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
	// libav-staged's stages, as VideoDecoding::RequestedFrames times them; negative for the other methods
	double readMs = -1;
	double waitMs = -1;
	double decodeMs = -1;
	QString decoder; // libav-staged: the last frame's, or the failure's, as DecodedFrame::decoder names it; empty for the other methods
	QString route;   // libav-staged: the read's DecoderRoute; empty for the other methods and when the read failed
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

// In this process, by Qt Multimedia's own FFmpeg libraries: see Shared's VideoDecoding. The frame comes scaled to fit box.
// The duration is read inside the timed grab, as decodeFrame reads it.
// collectLog sets the log to the decoder that ran. No timeout: the grab runs on the calling thread.
[[nodiscard]] Grab grabWithLibav(const VideoInfo& video, VideoDecoding::FramePosition position, double durationFraction, QSize box,
	VideoDecoding::Decoding decoding, bool collectLog);

// The frames of Darkroom's video preview: frameCount exact frames evenly spaced from 10% to 90% of the duration, fitted to 360 px high, by one
// decodeExactFrames call.
// Untimed and not done here: the probe and the JPEG encoding.
// ms is the whole call's; the rest is the last frame's, or the failure's.
[[nodiscard]] Grab grabPreviewWithLibav(const VideoInfo& video, int frameCount, VideoDecoding::Decoding decoding, bool collectLog);

// The libav-staged method's request for the frames grabPreviewWithLibav decodes, as VideoPreviews requests them
[[nodiscard]] VideoDecoding::FrameRequest stagedPreviewRequest(const VideoInfo& video, int frameCount);
// ms is the result's total; the rest is the last frame's, or the failure's, as grabPreviewWithLibav reports them
[[nodiscard]] Grab stagedGrab(VideoDecoding::RequestedFrames result);

// Stores nothing it extracts, but returns a thumbnail already cached: see qtutils' systemThumbnail.
[[nodiscard]] Grab grabWithSystemThumbnailer(const QString& path, int size);
[[nodiscard]] bool systemThumbnailIsCached(const QString& path, int size);
