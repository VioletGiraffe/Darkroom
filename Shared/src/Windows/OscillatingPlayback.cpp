#include "Windows/OscillatingPlayback.h"

#include "Windows/VideoPlayerWindow.h"

#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QCoreApplication>
#include <QMetaObject>
#include <QObject>
#include <QVideoFrame>
#include <QVideoSink>
#include <QVideoWidget>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>

namespace {

constexpr int OscillationTimerIntervalMs = 16;
// A longer gap between ticks is a blocked GUI thread, not a late tick: the motion resumes where it stopped.
constexpr qint64 OscillationStallThresholdMs = 250;
constexpr VideoDecoding::Decoding OscillationDecoding = VideoDecoding::Decoding::HardwareFirst;

} // namespace

OscillatingPlayback::OscillatingPlayback(VideoPlayerWindow& window)
	: _window(window)
{
	_presentationTimer.setTimerType(Qt::PreciseTimer);
	_presentationTimer.setInterval(OscillationTimerIntervalMs);

	QObject::connect(&_presentationTimer, &QTimer::timeout, &_window, [this] { advanceAndPresent(); });
	// The preparation waits for its encodes on the CPU pool, which shuts down before the remaining windows are destroyed
	QObject::connect(qApp, &QCoreApplication::aboutToQuit, &_window, [this] {
		if (active())
			(void)stop();
	});
}

OscillatingPlayback::~OscillatingPlayback()
{
	if (active())
		(void)stop();
}

bool OscillatingPlayback::start(const OscillationRequest& request, bool playWhenReady, QString* immediateError)
{
	if (_state != State::Inactive)
	{
		assert_r(false);
		if (immediateError)
			*immediateError = _window.tr("Oscillating playback is already active.");
		return false;
	}

	_request = request;
	_playWhenReady = playWhenReady;
	try
	{
		startPreparation();
	}
	catch (const std::exception& e) // the thread could not be created
	{
		if (immediateError)
			*immediateError = _window.tr("Could not start preparing the oscillation: %1").arg(QString::fromLocal8Bit(e.what()));
		return false;
	}
	_state = State::Preparing;
	return true;
}

OscillationStopResult OscillatingPlayback::stop()
{
	const OscillationStopResult result{ _displayedPositionMs, playingOrPending() };
	_presentationTimer.stop();
	stopPreparation();
	_state = State::Inactive;
	clearCache();
	return result;
}

void OscillatingPlayback::setPlaying(bool playing)
{
	if (_state == State::Preparing)
	{
		_playWhenReady = playing;
		return;
	}
	if (_state == State::Playing && !playing)
	{
		_presentationTimer.stop();
		_state = State::Paused;
		return;
	}
	if (_state == State::Paused && playing)
	{
		_state = State::Playing;
		_elapsedTimer.restart();
		_presentationTimer.start();
	}
}

void OscillatingPlayback::setMaximumSpeed(double speed)
{
	if (std::isfinite(speed) && speed > 0)
		_maximumSpeed = speed;
}

void OscillatingPlayback::setCurve(OscillationCurve curve)
{
	_curve = curve;
}

void OscillatingPlayback::onVideoAreaChanged()
{
	if (_state != State::Playing && _state != State::Paused)
		return;
	const int scaleEighths = videoAreaScaleEighths();
	if (scaleEighths == _displayedScaleEighths)
		return;

	QString error;
	if (!presentFrame(_displayedFrameIndex, scaleEighths, &error))
		fail(error);
}

// Throws when the thread cannot be created
void OscillatingPlayback::startPreparation()
{
	const uint64_t preparation = ++_preparation;
	_preparationThread.start([this, preparation, videoPath = _window._videoPath, request = _request](const std::atomic<bool>& cancelled) {
		std::expected<OscillationCache, OscillationCacheFailure> cache;
		try
		{
			cache = prepareOscillationCache(videoPath, request, OscillationCacheJpeg, OscillationDecoding, [&cancelled] { return cancelled.load(); });
		}
		catch (const std::exception& e)
		{
			cache = std::unexpected{ OscillationCacheFailure{ .error = QString::fromLocal8Bit(e.what()) } };
		}
		// The window outlives this thread: stop() joins it
		QMetaObject::invokeMethod(&_window, [this, preparation, cache] { finishPreparation(preparation, cache); }, Qt::QueuedConnection);
	});
}

void OscillatingPlayback::finishPreparation(uint64_t preparation, const std::expected<OscillationCache, OscillationCacheFailure>& cache)
{
	if (preparation != _preparation || _state != State::Preparing)
		return;

	_preparationThread.join(); // posting the result was its last step
	if (!cache)
	{
		fail(_window.tr("The oscillation could not be prepared."), cache.error().error);
		return;
	}
	_cache = *cache;

	QString error;
	if (!presentFrame(0, videoAreaScaleEighths(), &error))
	{
		fail(error);
		return;
	}

	_state = _playWhenReady ? State::Playing : State::Paused;
	if (_state == State::Playing)
	{
		_elapsedTimer.start();
		_presentationTimer.start();
	}
	_window.onOscillationPrepared();
}

void OscillatingPlayback::stopPreparation()
{
	_preparationThread.requestCancellation();
	_preparationThread.join();
}

void OscillatingPlayback::fail(const QString& message, const QString& diagnostics)
{
	if (_state == State::Inactive)
		return;

	const bool shouldResumePlayback = playingOrPending();
	const bool hasDisplayedPosition = _displayedPositionMs.has_value();
	const qint64 displayedPosition = _displayedPositionMs.value_or(0);

	_presentationTimer.stop();
	stopPreparation();
	_state = State::Inactive;
	clearCache();
	_window.onOscillationFailed(message, diagnostics, displayedPosition, hasDisplayedPosition, shouldResumePlayback);
}

void OscillatingPlayback::advanceAndPresent()
{
	if (_state != State::Playing)
		return;

	const qint64 elapsedMs = _elapsedTimer.restart();
	if (elapsedMs > OscillationStallThresholdMs)
		return;

	const double intervalSeconds = (_request.endMs - _request.startMs) / 1000.0;
	const double phaseRate = _maximumSpeed / (intervalSeconds * oscillationCurvePeakSlope(_curve));
	_cyclePhase = std::fmod(_cyclePhase + elapsedMs / 1000.0 * phaseRate, 2.0);
	if (_cyclePhase < 0)
		_cyclePhase += 2.0;
	presentCurrentPhase();
}

void OscillatingPlayback::presentCurrentPhase()
{
	const double legPhase = _cyclePhase <= 1.0 ? _cyclePhase : 2.0 - _cyclePhase;
	const double offsetMs = oscillationCurvePosition(_curve, legPhase) * (_request.endMs - _request.startMs);
	const qint64 candidateIndex = std::llround(offsetMs * _request.frameRate / 1000.0);
	const int frameIndex = static_cast<int>(std::clamp<qint64>(candidateIndex, 0, static_cast<qint64>(_cache.frames.size() - 1)));
	const int scaleEighths = videoAreaScaleEighths();
	if (frameIndex == _displayedFrameIndex && scaleEighths == _displayedScaleEighths)
		return;

	QString error;
	if (!presentFrame(frameIndex, scaleEighths, &error))
		fail(error);
}

int OscillatingPlayback::videoAreaScaleEighths() const
{
	const QVideoWidget& videoWidget = *_window._videoWidget;
	return oscillationDecodeScaleEighths(_cache, videoWidget.size() * videoWidget.devicePixelRatio());
}

bool OscillatingPlayback::presentFrame(int frameIndex, int scaleEighths, QString* error)
{
	const QVideoFrame videoFrame = oscillationVideoFrame(_cache, static_cast<size_t>(frameIndex), scaleEighths);
	if (!videoFrame.isValid())
	{
		*error = _window.tr("A cached oscillation frame could not be decoded.");
		return false;
	}
	_window._videoWidget->videoSink()->setVideoFrame(videoFrame);

	_displayedFrameIndex = frameIndex;
	_displayedScaleEighths = scaleEighths;
	_displayedPositionMs = std::clamp(
		_request.startMs + std::llround(frameIndex * 1000.0 / _request.frameRate),
		_request.startMs,
		_request.endMs - 1);
	_window.onOscillationPositionChanged(*_displayedPositionMs);
	return true;
}

void OscillatingPlayback::clearCache()
{
	_cache = {};
	_displayedFrameIndex = -1;
	_displayedPositionMs.reset();
	_cyclePhase = 0;
}
