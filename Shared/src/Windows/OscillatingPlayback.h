#pragma once

#include "Windows/OscillationCache.h"
#include "Windows/OscillationCurve.h"
#include "Windows/OscillationRequest.h"
#include "compiler/compiler_warnings_control.h"
#include "threading/cinterruptablethread.h"

DISABLE_COMPILER_WARNINGS
#include <QElapsedTimer>
#include <QTimer>
RESTORE_COMPILER_WARNINGS

#include <cstdint>
#include <expected>
#include <optional>

class QString;
class VideoPlayerWindow;

struct OscillationStopResult
{
	std::optional<qint64> displayedPositionMs;
	bool shouldResumePlayback = false;
};

// Prepares the frame cache on a worker thread, then presents it forward and backward from a timer on the GUI thread
class OscillatingPlayback final
{
public:
	enum class State
	{
		Inactive,
		Preparing,
		Playing,
		Paused,
	};

	explicit OscillatingPlayback(VideoPlayerWindow& window);
	~OscillatingPlayback();

	[[nodiscard]] State state() const { return _state; }
	[[nodiscard]] bool active() const { return _state != State::Inactive; }
	[[nodiscard]] bool playingOrPending() const { return _state == State::Playing || (_state == State::Preparing && _playWhenReady); }
	[[nodiscard]] std::optional<qint64> displayedPositionMs() const { return _displayedPositionMs; }

	[[nodiscard]] bool start(const OscillationRequest& request, bool playWhenReady, QString* immediateError);
	[[nodiscard]] OscillationStopResult stop();
	void setPlaying(bool playing);
	void setMaximumSpeed(double speed);
	void setCurve(OscillationCurve curve);
	// Shows the frame again when the video area's new size or pixel ratio calls for another DCT scale
	void onVideoAreaChanged();

private:
	void startPreparation();
	void finishPreparation(uint64_t preparation, const std::expected<OscillationCache, OscillationCacheFailure>& cache);
	void stopPreparation();
	// diagnostics: the details behind message, for the error dialog
	void fail(const QString& message, const QString& diagnostics = {});
	void advanceAndPresent();
	void presentCurrentPhase();
	[[nodiscard]] int videoAreaScaleEighths() const;
	[[nodiscard]] bool presentFrame(int frameIndex, int scaleEighths, QString* error);
	void clearCache();

	VideoPlayerWindow& _window;
	State _state = State::Inactive;
	OscillationRequest _request;
	bool _playWhenReady = false;
	double _maximumSpeed = 1.0;
	OscillationCurve _curve = OscillationCurve::Cosine;

	CInterruptableThread _preparationThread{ "Oscillation cache" };
	uint64_t _preparation = 0; // counts the preparations started: the result of an earlier one is ignored
	QTimer _presentationTimer;
	QElapsedTimer _elapsedTimer;

	OscillationCache _cache;

	double _cyclePhase = 0;
	int _displayedFrameIndex = -1;
	int _displayedScaleEighths = 8;
	std::optional<qint64> _displayedPositionMs;
};
