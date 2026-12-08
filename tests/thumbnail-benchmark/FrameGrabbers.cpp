#include "FrameGrabbers.h"
#include "VideoProbe.h"

#include "utils/systemthumbnail.h"

DISABLE_COMPILER_WARNINGS
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLatin1StringView>
#include <QLoggingCategory>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVideoFrame>
RESTORE_COMPILER_WARNINGS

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

Grab grabWithFfmpeg(const QString& ffmpeg, bool hwaccel, const VideoInfo& video, const FrameRequest& request, QSize box, int timeoutMs, bool collectLog)
{
	QStringList arguments{ "-hide_banner", "-nostdin", "-nostats", "-loglevel", collectLog ? "verbose" : "error" };
	if (hwaccel)
	{
		arguments << "-hwaccel" << "auto";
		// ffmpeg prefers libdav1d for AV1, which decodes in software only
		if (video.codec.section(' ', 0, 0) == QLatin1StringView{ "av1" })
			arguments << "-c:v" << "av1";
	}
	if (request.timeS)
	{
		// An accurate seek drops a frame that starts before -ss, and timeS lies inside the keyframe
		if (request.timeIsInKeyframe)
			arguments << "-noaccurate_seek";
		arguments << "-ss" << QString::number(*request.timeS, 'f', 6);
	}

	QSize size = video.displaySize;
	if (size.width() > box.width() || size.height() > box.height())
		size = size.scaled(box, Qt::KeepAspectRatio);
	// Explicit dimensions and setsar=1 square anamorphic pixels; ffmpeg rotates before the filters run
	arguments << "-i" << video.path << "-map" << "0:v:0" << "-frames:v" << "1"
	          << "-vf" << QStringLiteral("scale=%1:%2,setsar=1").arg(size.width()).arg(size.height())
	          << "-c:v" << "bmp" << "-f" << "image2pipe" << "pipe:1";

	Grab grab;
	QProcess process;
	QElapsedTimer timer;
	timer.start();
	process.start(ffmpeg, arguments);
	const bool finished = process.waitForFinished(timeoutMs);
	if (finished && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0)
		grab.image = QImage::fromData(process.readAllStandardOutput(), "BMP");
	grab.ms = elapsedMs(timer);

	if (!finished && process.state() != QProcess::NotRunning)
	{
		process.kill();
		process.waitForFinished();
		grab.error = QStringLiteral("timeout");
	}
	else if (!finished)
		grab.error = process.errorString();

	const QString errorOutput = QString::fromUtf8(process.readAllStandardError()).trimmed();
	if (grab.image.isNull() && grab.error.isEmpty())
		grab.error = errorOutput.isEmpty() ? QStringLiteral("no image") : errorOutput.section('\n', -1);
	if (collectLog)
		grab.log = errorOutput;
	return grab;
}

QtMultimediaGrabber::QtMultimediaGrabber()
{
	static const bool handlerInstalled = [] {
		previousMessageHandler = qInstallMessageHandler(captureBackendMessages);
		return true;
	}();
	(void)handlerInstalled;

	_player.setVideoSink(&_sink);
}

Grab QtMultimediaGrabber::grab(const VideoInfo& video, const FrameRequest& request, int timeoutMs, bool collectLog)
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
			// setPosition reports LoadedMedia again
			else if (status == QMediaPlayer::LoadedMedia && !paused)
			{
				paused = true;
				if (!_player.hasVideo())
					return finish(QStringLiteral("no video track"));
				// Before pause(): a stopped player only records the position, and pausing renders the frame there, not the first one.
				// The renderer drops the frames that end before it, so the first frame delivered is the one requested.
				if (request.timeS)
					_player.setPosition(static_cast<qint64>(*request.timeS * 1000));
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

Grab grabWithSystemThumbnailer(const QString& path, int size)
{
	Grab grab;
	QElapsedTimer timer;
	timer.start();
	grab.image = systemThumbnail(path, size, ThumbnailSource::CacheOrExtractWithoutStoring);
	grab.ms = elapsedMs(timer);
	if (grab.image.isNull())
		grab.error = QStringLiteral("no thumbnail");
	return grab;
}

bool systemThumbnailIsCached(const QString& path, int size)
{
	return !systemThumbnail(path, size, ThumbnailSource::CacheOnly).isNull();
}
