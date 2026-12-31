#pragma once

#include "Windows/PreviousFrameSearch.h"
#include "Windows/RemovalAction.h"
#include "compiler/compiler_warnings_control.h"
#include "widgets/wheelstepcounter.h"

DISABLE_COMPILER_WARNINGS
#include <QJsonValue>
#include <QMainWindow>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QStringView>
RESTORE_COMPILER_WARNINGS

#include <functional>
#include <memory>
#include <optional>
#include <vector>

class QMediaPlayer;
class QAudioOutput;
class QVideoWidget;
class QSlider;
class QLabel;
class QCheckBox;
class QComboBox;
class QPushButton;
class MarkerSlider;
class OscillatingPlayback;
struct OscillationRequest;

class VideoPlayerWindow final : public QMainWindow
{
public:
	// Persists speed and saved loops per video, as named JSON fields; without it they last until another video loads.
	struct PlaybackSettingsStore
	{
		// Undefined when nothing is stored.
		std::function<QJsonValue(const QString& videoPath, QStringView field)> load;
		// An undefined value removes the field.
		std::function<void(const QString& videoPath, QStringView field, const QJsonValue& value)> save;
	};

	VideoPlayerWindow(const QString& videoPath, PlaybackSettingsStore settingsStore, QWidget* parent);
	~VideoPlayerWindow() override;

	// Previous/next navigation through videoPaths; it stays inert unless they include the video playing.
	// onNavigated reports the path navigated to, current as in ImageViewerWindow; the initial video does not call it.
	void setNavigation(QStringList videoPaths, std::function<void(const QString& path)> onNavigated);

	// A fixed frame destination offered beside "Extract frame to folder...", and repeated by E when used last.
	struct FrameTarget
	{
		QString text;       // menu wording
		QString repeatText; // menu wording when E repeats it
		// Returns the folder to extract into, empty after reporting why there is none.
		std::function<QString()> prepareFolder;
		std::function<void(const QString& framePath)> frameWritten;
	};
	// Call at most once.
	void setFrameTarget(FrameTarget target);

	// Del and Shift+Del, for the playing item. Call at most once. After a removal the player moves to an adjacent item, or closes when it has none.
	void setRemovalActions(RemovalAction onDelete, RemovalAction onShiftDelete);

	static void restartAll();
	static void closeAll();
	// Players whose video matches drop their source and stay open without it, see releaseMediaFilesHeldOpen.
	static void releaseFilesMatching(const std::function<bool(const QString& path)>& isAffected);
	// Rebases the navigation paths by newLocation; a player whose dropped video wasReleased resumes it there. See followMovedMediaFiles.
	static void followMovedFiles(const std::function<bool(const QString& path)>& wasReleased,
		const std::function<QString(const QString& path)>& newLocation);

	// Opens a self-managing player.
	static VideoPlayerWindow* createPlayerWindow(const QString& videoPath, QWidget* parent, PlaybackSettingsStore settingsStore = {});

private:
	friend class OscillatingPlayback;

	// The values are the sign of the step: through _navigationPaths, and of a seek.
	enum class Direction { Previous = -1, Next = 1 };

	// Everything per-file lives here; the constructor is the first caller.
	void loadFile(const QString& videoPath);
	// For the current video; inert without a store.
	[[nodiscard]] QJsonValue loadSetting(QStringView field) const;
	void saveSetting(QStringView field, const QJsonValue& value) const;
	// Skips entries cleared by a removal or gone from the disk; -1 when the list ends first.
	[[nodiscard]] int adjacentIndex(Direction direction) const;
	void loadAdjacentFile(Direction direction);
	void performRemoval(const RemovalAction& action);
	// Next item, else previous, else closes the window.
	void leaveRemovedItem();
	// Loads videoPath in the playback state releaseFilesMatching recorded.
	void resumeReleasedFile(const QString& videoPath);
	void resizeAndMoveWindow();
	void togglePlayPause();
	void toggleFullScreen();
	[[nodiscard]] qint64 currentPlaybackPosition() const;
	// Every seek of _player goes through here: see _awaitingPlayerFrame. Ends the search in progress unless the seek belongs to one.
	void seekPlayer(qint64 positionMs, const std::optional<PreviousFrameSearch>& search = {});
	struct FrameTimesUs
	{
		qint64 start = 0;
		qint64 end = 0;
	};
	// A step to the previous frame is seeking further back: the frame on screen is known although another one is awaited.
	[[nodiscard]] bool retryingPreviousFrame() const { return _previousFrameSearch && _previousFrameSearch->retrying(); }
	// The times of the player's frame on screen.
	// Empty while _awaitingPlayerFrame, except when retryingPreviousFrame(), and for a frame without times, which an oscillation frame is.
	[[nodiscard]] std::optional<FrameTimesUs> shownFrameTimesUs() const;
	// The position that stands for the frame on screen: the first whole millisecond past that frame's start, else the playback position.
	// Past the start, not at it: a seek to the start shows the frame before (see adjacentFramePositionMs).
	// Not the playback position alone: after a pause, Qt's position can be the one of an earlier frame.
	[[nodiscard]] qint64 shownFramePositionMs() const;
	[[nodiscard]] bool isPlaybackActive() const;
	void setPlaybackActive(bool active);
	// Pauses, then shows the frame before or after the one on screen. A step back does nothing when retryingPreviousFrame().
	void stepToAdjacentFrame(Direction direction);
	// The position whose seek shows that frame. Empty past either end of the video, and when neither the frame on screen has times nor the video a frame rate.
	[[nodiscard]] std::optional<qint64> adjacentFramePositionMs(Direction direction) const;
	// By the video's frame rate; empty without one.
	[[nodiscard]] std::optional<qint64> nominalFrameDurationMs() const;
	void applyPlaybackSpeed(double speed);
	// Snaps to the nearest offered speed.
	void selectPlaybackSpeed(double speed);
	[[nodiscard]] bool hasAbInterval() const { return _loopStart >= 0 && _loopEnd > _loopStart; }
	void clearAbInterval();
	// Returns the new item's index in the saved-loop combo.
	int addSavedLoopItem(qint64 startMs, qint64 endMs, const QString& name, double speed);
	void exitOscillatingPlayback(bool restorePlaybackState = true);
	void updatePlaybackPositionUi(qint64 position);
	void applyEffectiveMute();
	void updateOscillationAvailability();
	void startOscillatingPlayback();
	[[nodiscard]] bool buildOscillationRequest(OscillationRequest* request, QString* error) const;
	void onOscillationPrepared();
	void onOscillationPositionChanged(qint64 position);
	// error is the summary; diagnostics, for a detail pane, the decoders' errors when the preparation failed.
	void onOscillationFailed(const QString& error, const QString& diagnostics, qint64 displayedPosition,
		bool hasDisplayedPosition, bool shouldResumePlayback);
	void resolvePendingFormatError();
	void reportFatalPlaybackError(const QString& details);
	void reportRecoverableFormatError(const QString& details);

	void showContextMenu(const QPoint& globalPos);
	void copyFileToClipboard() const;
	void extractFrameToTarget(qint64 timestampMs);
	void extractFrameToFolder(qint64 timestampMs, const QString& folder);
	void repeatLastExtraction(qint64 timestampMs);
	enum class FrameSeries { WholeVideo, AbInterval };
	// Pauses for its duration. AbInterval requires hasAbInterval().
	void extractFrameSeries(FrameSeries series);

	bool eventFilter(QObject* watched, QEvent* event) override;

private:
	static std::vector<VideoPlayerWindow*> _instances;

	const PlaybackSettingsStore _settingsStore;
	QString _videoPath;
	QStringList _navigationPaths;
	int _navigationIndex = -1;
	std::function<void(const QString& path)> _onNavigated;
	FrameTarget _frameTarget;
	// Both empty until setRemovalActions.
	RemovalAction _deleteKeyAction;
	RemovalAction _shiftDeleteKeyAction;
	// Seek target for when the file being loaded becomes seekable.
	std::optional<qint64> _positionToRestoreMs;
	// Recorded by releaseFilesMatching for resumeReleasedFile.
	qint64 _releasedPositionMs = 0;
	bool _releasedWasPlaying = false;

	QMediaPlayer* _player = nullptr;
	QAudioOutput* _audioOutput = nullptr;
	QVideoWidget* _videoWidget = nullptr;
	MarkerSlider* _seekSlider = nullptr;
	QLabel* _timeLabel = nullptr;
	QSlider* _volumeSlider = nullptr;
	WheelStepCounter _volumeWheelSteps;
	QComboBox* _speedCombo = nullptr;
	QPushButton* _loopStartButton = nullptr;
	QPushButton* _loopEndButton = nullptr;
	QCheckBox* _oscillationCheck = nullptr;
	QComboBox* _oscillationCurveCombo = nullptr;
	QComboBox* _savedLoopCombo = nullptr;
	// Borrows this window and its video sink; the destructor resets it before QObject child teardown begins.
	std::unique_ptr<OscillatingPlayback> _oscillatingPlayback;
	// The video's own size, upright: the video sink's size holds the oscillation frames' size while oscillating and until the player shows a frame again
	QSize _videoSize;
	bool _windowPlacementDone = false;
	// The video sink's frame is not the player's current one: a seek or a new video has yet to show its frame
	bool _awaitingPlayerFrame = false;
	// Of a step to the previous frame, until its last seek has shown its frame
	std::optional<PreviousFrameSearch> _previousFrameSearch;
	bool _pauseOnSeek = true;
	bool _wasPlayingBeforeSeek = false;
	bool _userMuted = false;
	std::optional<QString> _pendingFormatError;
	bool _formatWarningReported = false;
	bool _fatalPlaybackErrorReported = false;

	qint64 _loopStart = -1;
	qint64 _loopEnd = -1;
};
