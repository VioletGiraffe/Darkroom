#include "FrameGrabbers.h"
#include "VideoProbe.h"

#include "utils/systemthumbnail.h"
#include "VideoDecoding/VideoDecoding.h"

DISABLE_COMPILER_WARNINGS
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLatin1StringView>
#include <QLoggingCategory>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVideoFrame>
RESTORE_COMPILER_WARNINGS

#include <climits>
#include <expected>
#include <mutex>
#include <utility>
#include <vector>

namespace {

double elapsedMs(const QElapsedTimer& timer)
{
	return static_cast<double>(timer.nsecsElapsed()) / 1e6;
}

std::mutex backendLogMutex;
bool capturingBackendLog = false; // guarded by backendLogMutex
QStringList backendLog; // guarded by backendLogMutex
QtMessageHandler previousMessageHandler = nullptr;

// The playback engine logs from its own threads
void captureBackendMessages(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
	if (context.category && QLatin1StringView{ context.category }.startsWith(QLatin1StringView{ "qt.multimedia." }))
	{
		const std::scoped_lock lock{ backendLogMutex };
		if (capturingBackendLog)
		{
			backendLog.push_back(QString::fromLatin1(context.category) + QStringLiteral(": ") + message);
			return;
		}
	}
	if (previousMessageHandler)
		previousMessageHandler(type, context, message);
}

void setCapturingBackendLog(bool capturing)
{
	// The decoder choice: "found decoder <name>" and the hardware device check
	QLoggingCategory::setFilterRules(capturing ? "qt.multimedia.playbackengine.codec.debug=true\nqt.multimedia.ffmpeg.hwaccel.debug=true"
	                                           : "qt.multimedia.playbackengine.codec.debug=false\nqt.multimedia.ffmpeg.hwaccel.debug=false");
	const std::scoped_lock lock{ backendLogMutex };
	capturingBackendLog = capturing;
}

QString takeBackendLog()
{
	const std::scoped_lock lock{ backendLogMutex };
	return std::exchange(backendLog, {}).join('\n');
}

} // namespace

QtMultimediaGrabber::QtMultimediaGrabber()
{
	static const bool handlerInstalled = [] {
		previousMessageHandler = qInstallMessageHandler(captureBackendMessages);
		return true;
	}();
	(void)handlerInstalled;

	_player.setVideoSink(&_sink);
}

Grab QtMultimediaGrabber::grabFirstFrame(const VideoInfo& video, int timeoutMs, bool collectLog)
{
	if (collectLog)
		setCapturingBackendLog(true);

	Grab grab;
	{
		QEventLoop loop;
		QVideoFrame frame;
		bool done = false;
		bool paused = false;

		// Owns the connections: a queued frame or status from this grab never reaches the next one
		QObject grabScope;
		const auto finish = [&](const QString& error) {
			if (done)
				return;
			done = true;
			grab.error = error;
			loop.quit();
		};

		QObject::connect(&_player, &QMediaPlayer::errorOccurred, &grabScope, [&](QMediaPlayer::Error error, const QString& description) {
			if (error != QMediaPlayer::NoError)
				finish(description.isEmpty() ? QStringLiteral("player error %1").arg(static_cast<int>(error)) : description);
		});
		QObject::connect(&_player, &QMediaPlayer::mediaStatusChanged, &grabScope, [&](QMediaPlayer::MediaStatus status) {
			if (status == QMediaPlayer::InvalidMedia)
				finish(QStringLiteral("invalid media"));
			else if (status == QMediaPlayer::LoadedMedia && !paused)
			{
				paused = true;
				if (!_player.hasVideo())
					return finish(QStringLiteral("no video track"));
				_player.pause();
			}
		});
		QObject::connect(&_sink, &QVideoSink::videoFrameChanged, &grabScope, [&](const QVideoFrame& delivered) {
			if (done || !paused || !delivered.isValid())
				return;
			frame = delivered;
			finish({});
		});
		QTimer::singleShot(timeoutMs, &grabScope, [&] { finish(QStringLiteral("timeout")); });

		QElapsedTimer timer;
		timer.start();
		_player.setSource(QUrl::fromLocalFile(video.path));
		// finish() may have run already: a quit before exec() would be lost
		if (!done)
			loop.exec();
		if (frame.isValid())
		{
			grab.image = frame.toImage();
			grab.frameTimeS = static_cast<double>(frame.startTime()) / 1e6;
		}
		grab.ms = elapsedMs(timer);
		if (grab.image.isNull() && grab.error.isEmpty())
			grab.error = QStringLiteral("frame without an image");
	}

	_player.stop();
	_player.setSource(QUrl{});

	if (collectLog)
	{
		setCapturingBackendLog(false);
		grab.log = takeBackendLog();
	}
	return grab;
}

Grab grabWithLibav(const VideoInfo& video, VideoDecoding::FramePosition position, double durationFraction, QSize box,
	VideoDecoding::Decoding decoding, bool collectLog)
{
	QElapsedTimer timer;
	timer.start();
	VideoDecoding::DecodedFrame frame = VideoDecoding::decodeFrame(video.path, position, VideoDecoding::FractionOfDuration{ durationFraction }, box,
		decoding);
	const double ms = elapsedMs(timer);

	Grab grab{ .image = std::move(frame.image), .error = std::move(frame.error), .ms = ms, .frameTimeS = frame.timeS };
	if (collectLog)
		grab.log = std::move(frame.decoder);
	return grab;
}

namespace {

constexpr QSize PreviewBox{ INT_MAX, 360 };

std::vector<VideoDecoding::FractionOfDuration> previewTimes(int frameCount)
{
	std::vector<VideoDecoding::FractionOfDuration> times;
	for (int i = 0; i < frameCount; ++i)
		times.push_back(VideoDecoding::FractionOfDuration{ frameCount == 1 ? 0.1 : 0.1 + 0.8 * i / (frameCount - 1) });
	return times;
}

// The probe's interlacing: decodeExactFrames opens an MP4 without the stream info, which its header may not state
VideoDecoding::Decoding previewDecoding(const VideoInfo& video, VideoDecoding::Decoding decoding)
{
	const VideoDecoding::VideoProperties probed{ .codec = video.codec.section(' ', 0, 0), .interlaced = video.interlaced };
	return VideoDecoding::decodingFor(probed, decoding);
}

} // namespace

Grab grabPreviewWithLibav(const VideoInfo& video, int frameCount, VideoDecoding::Decoding decoding, bool collectLog)
{
	const std::vector<VideoDecoding::FractionOfDuration> times = previewTimes(frameCount);
	const VideoDecoding::Decoding resolvedDecoding = previewDecoding(video, decoding);

	QElapsedTimer timer;
	timer.start();
	std::expected<std::vector<VideoDecoding::DecodedFrame>, VideoDecoding::DecodedFrame> frames =
		VideoDecoding::decodeExactFrames(video.path, times, PreviewBox, resolvedDecoding);
	const double ms = elapsedMs(timer);

	VideoDecoding::DecodedFrame last = frames ? std::move(frames->back()) : std::move(frames.error());
	Grab preview{ .image = std::move(last.image), .error = std::move(last.error), .ms = ms, .frameTimeS = last.timeS };
	if (collectLog)
		preview.log = std::move(last.decoder);
	return preview;
}

VideoDecoding::FrameRequest stagedPreviewRequest(const VideoInfo& video, int frameCount)
{
	return { .path = video.path, .position = VideoDecoding::FramePosition::Exact, .times = previewTimes(frameCount), .box = PreviewBox,
		.streamInfo = VideoDecoding::StreamInfo::Read };
}

Grab stagedGrab(VideoDecoding::RequestedFrames result, bool collectLog)
{
	VideoDecoding::DecodedFrame last = result.frames.empty() ? std::move(result.failure) : std::move(result.frames.back());
	Grab grab{ .image = std::move(last.image), .error = std::move(last.error), .ms = result.totalMs, .frameTimeS = last.timeS,
		.readMs = result.readMs, .waitMs = result.waitMs, .decodeMs = result.decodeMs };
	if (collectLog)
		grab.log = std::move(last.decoder);
	return grab;
}

Grab grabWithSystemThumbnailer(const QString& path, int size)
{
	Grab grab;
	QElapsedTimer timer;
	timer.start();
	std::expected<QImage, QString> thumbnail = systemThumbnail(path, size, ThumbnailSource::CacheOrExtractWithoutStoring);
	grab.ms = elapsedMs(timer);
	if (thumbnail)
		grab.image = std::move(*thumbnail);
	else
		grab.error = thumbnail.error();
	return grab;
}

bool systemThumbnailIsCached(const QString& path, int size)
{
	return systemThumbnail(path, size, ThumbnailSource::CacheOnly).has_value();
}
