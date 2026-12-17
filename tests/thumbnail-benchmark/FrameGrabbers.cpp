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

#include <expected>
#include <mutex>
#include <utility>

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

Grab grabWithLibav(const VideoInfo& video, VideoDecoding::FramePosition position, double durationFraction, QSize box, bool hardwareFirst,
	bool collectLog)
{
	const VideoDecoding::Decoding decoding = hardwareFirst ? VideoDecoding::Decoding::HardwareFirst : VideoDecoding::Decoding::Software;
	QElapsedTimer timer;
	timer.start();
	VideoDecoding::DecodedFrame frame = VideoDecoding::decodeFrame(video.path, position, VideoDecoding::FractionOfDuration{ durationFraction }, box, decoding);
	Grab grab{ .image = std::move(frame.image), .error = std::move(frame.error), .ms = elapsedMs(timer), .frameTimeS = frame.timeS };
	if (collectLog)
		grab.log = std::move(frame.decoder);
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
