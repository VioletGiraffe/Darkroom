#include "Windows/VideoPlayerWindow.h"
#include "Windows/FrameSeriesExtraction.h"
#include "Windows/SingleFrameExtraction.h"
#include "Windows/OscillatingPlayback.h"
#include "Windows/OscillationCurve.h"
#include "UiComponents/MarkerSlider.h"
#include "VideoDecoding/VideoDecoding.h"
#include "SharedSettings.h"
#include "Shortcuts.h"
#include "Theme/Theme.h"
#include "theme/ctintedsvgiconengine.h"
#include "PathComparison.h"
#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "dialogs/messagedialog.h"
#include "qtcore_helpers/displayformatting.hpp"
#include "utils/filemanager.h"

DISABLE_COMPILER_WARNINGS
#include <QAudio>
#include <QAudioOutput>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCursor>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMediaMetaData>
#include <QMediaPlayer>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QTime>
#include <QTimer>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>
#include <QVideoFrame>
#include <QVideoSink>
#include <QVideoWidget>
#include <QWheelEvent>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <optional>
#include <stdint.h>
#include <utility>

namespace {
// A zero speed preserves legacy loops saved before speed became an attribute.
enum LoopItemDataRole { LoopStartRole = Qt::UserRole, LoopEndRole = Qt::UserRole + 1, LoopNameRole = Qt::UserRole + 2, LoopSpeedRole = Qt::UserRole + 3 };

QString formatLoopLabel(qint64 startMs, qint64 endMs, const QString& name, double speed)
{
	QString label = millisecondsToClockString(startMs) + " + " + QString::number((endMs - startMs) / 1000.0, 'f', 1) + "s";
	if (speed > 0 && qAbs(speed - 1.0) > 0.001)
		label += " @" + QString::number(speed) + "×";
	return name.isEmpty() ? label : name + "   " + label;
}

constexpr int VolumeWheelStep = 5;
constexpr qint64 MaxSeekStepMs = 15000;
constexpr int MaxFineSeekStepMs = 500;

// QVideoWidget has no minimum size hint of its own, so without this the video area can be squeezed to nothing.
constexpr QSize MinVideoAreaSize{ 640, 400 };

// With makeOscillationRequest's size and rate limits, this keeps the cache's worst-case memory acceptable
constexpr qint64 MaxOscillationDurationMs = 30000;

OscillationCurve oscillationCurveFromSetting(const QString& value)
{
	if (value == "linear")
		return OscillationCurve::Linear;
	if (value == "true_cosine")
		return OscillationCurve::TrueCosine;
	if (value == "smoothstep")
		return OscillationCurve::Smoothstep;
	if (value == "smootherstep")
		return OscillationCurve::Smootherstep;
	return OscillationCurve::Cosine;
}

QString oscillationCurveSetting(OscillationCurve curve)
{
	switch (curve)
	{
	case OscillationCurve::Linear:
		return "linear";
	case OscillationCurve::Cosine:
		return "cosine";
	case OscillationCurve::TrueCosine:
		return "true_cosine";
	case OscillationCurve::Smoothstep:
		return "smoothstep";
	case OscillationCurve::Smootherstep:
		return "smootherstep";
	}
	assert_r(false);
	return "cosine";
}

}

std::vector<VideoPlayerWindow*> VideoPlayerWindow::_instances;


VideoPlayerWindow::VideoPlayerWindow(const QString& videoPath, PlaybackSettingsStore settingsStore, QWidget* parent)
	: QMainWindow(parent), _settingsStore(std::move(settingsStore))
{
	setAttribute(Qt::WA_DeleteOnClose);

	const QSettings settings = sharedSettings();

	_instances.push_back(this);
	_videoWidget = new QVideoWidget(this);
	_player = new QMediaPlayer(this);
	_audioOutput = new QAudioOutput(this);
	_player->setVideoOutput(_videoWidget);
	_player->setAudioOutput(_audioOutput);
	_oscillatingPlayback = std::make_unique<OscillatingPlayback>(*this);

	_videoWidget->installEventFilter(this);
	_videoWidget->setMinimumSize(MinVideoAreaSize);

	QWidget* centralWidget = new QWidget(this);
	QVBoxLayout* mainLayout = new QVBoxLayout(centralWidget);
	mainLayout->setContentsMargins(4, 0, 4, 4);
	mainLayout->setSpacing(0);
	mainLayout->addWidget(_videoWidget, 1);

	QHBoxLayout* controlsLayout = new QHBoxLayout();
	controlsLayout->setSpacing(6);
	_seekSlider = new MarkerSlider(Qt::Horizontal, this);
	_timeLabel = new QLabel(tr("video is loading..."), this);

	static constexpr double speeds[] { 0.25, 0.35, 0.5, 0.6, 0.8, 1.0, 1.5, 2.0, 2.5, 3.0, 4.0, 6.0, 8.0, 10.0 };
	_speedCombo = new QComboBox(this);
	_speedCombo->setToolTip(tr("Playback speed. During oscillation this is the approximate maximum speed."));
	for (const auto& s : speeds)
		_speedCombo->addItem(QString::number(s) + "×", s);

	_pauseOnSeek = settings.value(Settings::VideoPlayerPauseOnSeek, Defaults::VideoPlayerPauseOnSeek).toBool();

	connect(_speedCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
		if (index < 0)
			return;
		const double speed = _speedCombo->itemData(index).toDouble();
		applyPlaybackSpeed(speed);
		saveSetting(u"playbackSpeed", qAbs(speed - 1.0) < 0.001 ? QJsonValue(QJsonValue::Undefined) : QJsonValue(speed));
	});

	auto* pauseOnSeekCheck = new QCheckBox(tr("Pause on seek"), this);
	pauseOnSeekCheck->setChecked(_pauseOnSeek);

	connect(pauseOnSeekCheck, &QCheckBox::toggled, this, [this](bool checked) {
		_pauseOnSeek = checked;
		sharedSettings().setValue(Settings::VideoPlayerPauseOnSeek, checked);
	});

	_volumeSlider = new QSlider(Qt::Horizontal, this);
	_volumeSlider->setRange(0, 100);
	_volumeSlider->setFixedWidth(90);
	_volumeSlider->setToolTip(tr("Volume"));

	auto* muteButton = new QPushButton(this);
	muteButton->setCheckable(true);
	muteButton->setToolTip(tr("Mute (M). Oscillating playback is always muted."));

	const auto applyVolume = [this](int position) {
		_audioOutput->setVolume(QAudio::convertVolume((float)position / 100.0f, QAudio::LogarithmicVolumeScale, QAudio::LinearVolumeScale));
	};
	const auto updateMuteIcon = [muteButton] {
		muteButton->setIcon(tintedSvgIcon(muteButton->isChecked() ? QStringLiteral(":/UI/icon_volume_muted.svg") : QStringLiteral(":/UI/icon_volume.svg"),
		                    [] { return Theme::current().palette.text; }));
	};

	{
		const int savedVolume = settings.value(Settings::VideoPlayerVolume, Defaults::VideoPlayerVolume).toInt();
		_userMuted = settings.value(Settings::VideoPlayerMuted, Defaults::VideoPlayerMuted).toBool();
		_volumeSlider->setValue(savedVolume);
		applyVolume(savedVolume);
		muteButton->setChecked(_userMuted);
		applyEffectiveMute();
		updateMuteIcon();
	}

	connect(_volumeSlider, &QAbstractSlider::valueChanged, this, [applyVolume](int position) {
		applyVolume(position);
		sharedSettings().setValue(Settings::VideoPlayerVolume, position);
	});
	connect(muteButton, &QPushButton::toggled, this, [this, updateMuteIcon](bool muted) {
		_userMuted = muted;
		applyEffectiveMute();
		updateMuteIcon();
		sharedSettings().setValue(Settings::VideoPlayerMuted, muted);
	});

	_loopStartButton = new QPushButton("A", this);
	_loopEndButton = new QPushButton("B", this);
	auto* clearLoopButton = new QPushButton(tr("Clear"), this);
	_loopStartButton->setCheckable(true);
	_loopEndButton->setCheckable(true);
	_loopStartButton->setToolTip(tr("Set loop start at the current position"));
	_loopEndButton->setToolTip(tr("Set loop end at the current position"));

	_savedLoopCombo = new QComboBox(this);
	_savedLoopCombo->setToolTip(tr("Saved loops for this video"));
	auto* saveLoopButton = new QPushButton(tr("Save"), this);
	auto* renameLoopButton = new QPushButton(tr("Rename"), this);
	auto* deleteLoopButton = new QPushButton(tr("Delete"), this);
	saveLoopButton->setToolTip(tr("Save the current loop for this video"));
	renameLoopButton->setToolTip(tr("Rename the selected saved loop"));
	deleteLoopButton->setToolTip(tr("Delete the selected saved loop"));

	_oscillationCheck = new QCheckBox(tr("Oscillate"), this);
	_oscillationCurveCombo = new QComboBox(this);
	_oscillationCurveCombo->setToolTip(tr("Motion curve for oscillating playback"));
	_oscillationCurveCombo->addItem(tr("Linear"), "linear");
	_oscillationCurveCombo->addItem(tr("Cosine"), "cosine");
	_oscillationCurveCombo->addItem(tr("True cosine"), "true_cosine");
	_oscillationCurveCombo->addItem(tr("Smooth"), "smoothstep");
	_oscillationCurveCombo->addItem(tr("Extra smooth"), "smootherstep");
	const OscillationCurve savedCurve = oscillationCurveFromSetting(settings.value(
		Settings::VideoPlayerOscillationCurve, Defaults::VideoPlayerOscillationCurve).toString());
	const QString savedCurveSetting = oscillationCurveSetting(savedCurve);
	_oscillationCurveCombo->setCurrentIndex(_oscillationCurveCombo->findData(savedCurveSetting));
	_oscillatingPlayback->setCurve(savedCurve);

	const auto activateLoop = [this](qint64 start, qint64 end, double speed) {
		exitOscillatingPlayback();
		_loopStart = start;
		_loopEnd = end;
		_seekSlider->setMarkerA(static_cast<int>(start));
		_seekSlider->setMarkerB(static_cast<int>(end));
		_loopStartButton->setChecked(true);
		_loopEndButton->setChecked(true);
		selectPlaybackSpeed(speed);
		seekPlayer(start);
		updateOscillationAvailability();
	};
	const auto persistIntervals = [this] {
		QJsonArray array;
		for (int i = 1; i < _savedLoopCombo->count(); ++i)
		{
			QJsonObject object;
			object.insert("start", _savedLoopCombo->itemData(i, LoopStartRole).toLongLong());
			object.insert("end", _savedLoopCombo->itemData(i, LoopEndRole).toLongLong());
			object.insert("name", _savedLoopCombo->itemData(i, LoopNameRole).toString());
			object.insert("speed", _savedLoopCombo->itemData(i, LoopSpeedRole).toDouble());
			array.append(object);
		}
		saveSetting(u"intervals", array);
	};
	const auto promptLoopName = [this](const QString& title, const QString& initial) -> std::optional<QString> {
		bool ok = false;
		const QString name = QInputDialog::getText(this, title, tr("Loop name (optional):"), QLineEdit::Normal, initial, &ok).trimmed();
		if (!ok)
			return std::nullopt;
		return name;
	};

	connect(_loopStartButton, &QPushButton::clicked, this, [this] {
		const qint64 position = shownFramePositionMs();
		exitOscillatingPlayback();
		_loopStart = position;
		_seekSlider->setMarkerA(static_cast<int>(_loopStart));
		_loopStartButton->setChecked(true);
		updateOscillationAvailability();
	});
	connect(_loopEndButton, &QPushButton::clicked, this, [this] {
		const qint64 position = shownFramePositionMs();
		exitOscillatingPlayback();
		_loopEnd = position;
		_seekSlider->setMarkerB(static_cast<int>(_loopEnd));
		_loopEndButton->setChecked(true);
		updateOscillationAvailability();
	});
	connect(clearLoopButton, &QPushButton::clicked, this, [this] {
		clearAbInterval();
		const QSignalBlocker blocker{ _savedLoopCombo };
		_savedLoopCombo->setCurrentIndex(0);
	});

	connect(_savedLoopCombo, &QComboBox::currentIndexChanged, this, [this, activateLoop](int index) {
		if (index <= 0)
		{
			clearAbInterval();
			return;
		}
		activateLoop(_savedLoopCombo->itemData(index, LoopStartRole).toLongLong(),
		             _savedLoopCombo->itemData(index, LoopEndRole).toLongLong(),
		             _savedLoopCombo->itemData(index, LoopSpeedRole).toDouble());
	});
	connect(saveLoopButton, &QPushButton::clicked, this, [this, persistIntervals, promptLoopName] {
		if (!hasAbInterval())
			return;
		const std::optional<QString> name = promptLoopName(tr("Save loop"), {});
		if (!name)
			return;
		const int index = addSavedLoopItem(_loopStart, _loopEnd, *name, _speedCombo->currentData().toDouble());
		persistIntervals();
		_savedLoopCombo->setCurrentIndex(index);
	});
	connect(deleteLoopButton, &QPushButton::clicked, this, [this, persistIntervals] {
		const int index = _savedLoopCombo->currentIndex();
		if (index <= 0)
			return;
		clearAbInterval();
		// Removing the current item would otherwise activate its neighbour.
		const QSignalBlocker blocker{ _savedLoopCombo };
		_savedLoopCombo->removeItem(index);
		_savedLoopCombo->setCurrentIndex(0);
		persistIntervals();
	});

	connect(renameLoopButton, &QPushButton::clicked, this, [this, promptLoopName, persistIntervals] {
		const int index = _savedLoopCombo->currentIndex();
		if (index <= 0)
			return;
		const std::optional<QString> name = promptLoopName(tr("Rename loop"), _savedLoopCombo->itemData(index, LoopNameRole).toString());
		if (!name)
			return;
		const qint64 start = _savedLoopCombo->itemData(index, LoopStartRole).toLongLong();
		const qint64 end   = _savedLoopCombo->itemData(index, LoopEndRole).toLongLong();
		const double speed = _savedLoopCombo->itemData(index, LoopSpeedRole).toDouble();
		_savedLoopCombo->setItemText(index, formatLoopLabel(start, end, *name, speed));
		_savedLoopCombo->setItemData(index, *name, LoopNameRole);
		persistIntervals();
	});

	QShortcut* setLoopStartShortcut = new QShortcut(QKeySequence(Qt::Key_BracketLeft), this);
	connect(setLoopStartShortcut, &QShortcut::activated, _loopStartButton, &QPushButton::click);
	QShortcut* setLoopEndShortcut = new QShortcut(QKeySequence(Qt::Key_BracketRight), this);
	connect(setLoopEndShortcut, &QShortcut::activated, _loopEndButton, &QPushButton::click);

	controlsLayout->addWidget(_seekSlider);
	controlsLayout->addWidget(_timeLabel);
	controlsLayout->addWidget(_speedCombo);
	controlsLayout->addWidget(pauseOnSeekCheck);
	controlsLayout->addWidget(muteButton);
	controlsLayout->addWidget(_volumeSlider);

	QHBoxLayout* loopLayout = new QHBoxLayout();
	loopLayout->setSpacing(6);
	loopLayout->addWidget(new QLabel(tr("Loop:"), this));
	loopLayout->addWidget(_loopStartButton);
	loopLayout->addWidget(_loopEndButton);
	loopLayout->addWidget(clearLoopButton);
	loopLayout->addWidget(_oscillationCheck);
	loopLayout->addWidget(_oscillationCurveCombo);
	loopLayout->addWidget(_savedLoopCombo, 1);
	loopLayout->addWidget(saveLoopButton);
	loopLayout->addWidget(renameLoopButton);
	loopLayout->addWidget(deleteLoopButton);

	connect(_oscillationCurveCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
		if (index < 0)
			return;
		const OscillationCurve curve = oscillationCurveFromSetting(_oscillationCurveCombo->itemData(index).toString());
		_oscillatingPlayback->setCurve(curve);
		sharedSettings().setValue(Settings::VideoPlayerOscillationCurve, oscillationCurveSetting(curve));
	});
	connect(_oscillationCheck, &QCheckBox::toggled, this, [this](bool checked) {
		if (checked)
			startOscillatingPlayback();
		else
			exitOscillatingPlayback();
	});

	mainLayout->addLayout(controlsLayout);
	mainLayout->addLayout(loopLayout);

	setCentralWidget(centralWidget);

	_player->setLoops(QMediaPlayer::Infinite);
	connect(_player, &QMediaPlayer::errorOccurred, this, [this](QMediaPlayer::Error error, const QString& details) {
		if (error == QMediaPlayer::NoError || _fatalPlaybackErrorReported)
			return;
		if (error == QMediaPlayer::FormatError)
		{
			if (_formatWarningReported)
				return;
			_pendingFormatError = details;
			resolvePendingFormatError();
			return;
		}
		reportFatalPlaybackError(details);
	});
	connect(_player, &QMediaPlayer::mediaStatusChanged, this, [this](QMediaPlayer::MediaStatus status) {
		if (status == QMediaPlayer::InvalidMedia)
			reportFatalPlaybackError(_pendingFormatError.value_or(_player->errorString()));
		else
			resolvePendingFormatError();

		if (_positionToRestoreMs && (status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia))
			seekPlayer(*std::exchange(_positionToRestoreMs, std::nullopt));
	});
	connect(_player, &QMediaPlayer::hasVideoChanged, this, [this] { resolvePendingFormatError(); });

	connect(_player, &QMediaPlayer::durationChanged, this, [this](qint64 duration) {
		_seekSlider->setRange(0, static_cast<int>(duration));
		_seekSlider->setSingleStep(static_cast<int>(qMin(duration / 100, MaxSeekStepMs)));
		updateOscillationAvailability();
	});

	connect(_player, &QMediaPlayer::positionChanged, this, [this](qint64 position) {
		// While B's frame plays, the position is its start rounded down, one less than the marker (see shownFramePositionMs).
		// While paused, that is also where a step back from B's frame seeks.
		if (!_oscillatingPlayback->active() && hasAbInterval() && position >= (isPlaybackActive() ? _loopEnd - 1 : _loopEnd))
		{
			seekPlayer(_loopStart);
			return;
		}
		if (!_oscillatingPlayback->active())
			updatePlaybackPositionUi(position);
	});

	// Keyboard seeks do not emit sliderPressed/sliderReleased.
	connect(_seekSlider, &QAbstractSlider::sliderPressed, this, [this] {
		_wasPlayingBeforeSeek = isPlaybackActive();
		setPlaybackActive(false);
	});
	connect(_seekSlider, &QAbstractSlider::valueChanged, this, [this](int value) {
		if (_oscillatingPlayback->active())
			exitOscillatingPlayback();
		if (!_seekSlider->isSliderDown() && _pauseOnSeek)
			setPlaybackActive(false);
		seekPlayer(value);
	});
	connect(_seekSlider, &QAbstractSlider::sliderReleased, this, [this] {
		if (!_pauseOnSeek && _wasPlayingBeforeSeek)
			setPlaybackActive(true);
	});

	connect(_videoWidget->videoSink(), &QVideoSink::videoSizeChanged, this, [this] { resizeAndMoveWindow(); });
	// Per frame, not on videoSizeChanged: a video loaded after oscillating emits none when its size matches the oscillation frames'
	connect(_videoWidget->videoSink(), &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame& frame) {
		// A player's frame has times; an oscillation frame and the empty frame of a stopped player have none
		if (frame.startTime() >= 0)
		{
			_awaitingPlayerFrame = false;
			if (std::optional<PreviousFrameSearch> search = std::exchange(_previousFrameSearch, std::nullopt))
			{
				if (const std::optional<qint64> positionMs = search->nextPosition(frame.startTime()))
					seekPlayer(*positionMs, search);
			}
		}
		else
			_previousFrameSearch.reset(); // its seek found no frame

		const QSize sinkSize = _videoWidget->videoSink()->videoSize();
		if (_oscillatingPlayback->active() || sinkSize == _videoSize)
			return;
		_videoSize = sinkSize;
		updateOscillationAvailability();
	});

	QShortcut* spaceShortcut = new QShortcut(QKeySequence(Qt::Key_Space), this);
	connect(spaceShortcut, &QShortcut::activated, this, &VideoPlayerWindow::togglePlayPause);

	// Stepping the slider reuses its seek handling: oscillation exit and pause-on-seek.
	QShortcut* seekBackShortcut = new QShortcut(QKeySequence(Qt::Key_Left), this);
	connect(seekBackShortcut, &QShortcut::activated, this, [this] { _seekSlider->triggerAction(QAbstractSlider::SliderSingleStepSub); });
	QShortcut* seekForwardShortcut = new QShortcut(QKeySequence(Qt::Key_Right), this);
	connect(seekForwardShortcut, &QShortcut::activated, this, [this] { _seekSlider->triggerAction(QAbstractSlider::SliderSingleStepAdd); });

	const auto seekFinely = [this](Direction direction) {
		_seekSlider->setValue(_seekSlider->value() + static_cast<int>(direction) * std::min(_seekSlider->singleStep() / 2, MaxFineSeekStepMs));
	};
	QShortcut* fineSeekBackShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Left), this);
	connect(fineSeekBackShortcut, &QShortcut::activated, this, [seekFinely] { seekFinely(Direction::Previous); });
	QShortcut* fineSeekForwardShortcut = new QShortcut(QKeySequence(Qt::ALT | Qt::Key_Right), this);
	connect(fineSeekForwardShortcut, &QShortcut::activated, this, [seekFinely] { seekFinely(Direction::Next); });

	// < and > are the , and . keys with Shift on a US keyboard
	for (const QKeySequence& keys : { QKeySequence(Qt::Key_Comma), QKeySequence(Qt::Key_Less), QKeySequence(Qt::CTRL | Qt::Key_Left) })
		connect(new QShortcut(keys, this), &QShortcut::activated, this, [this] { stepToAdjacentFrame(Direction::Previous); });
	for (const QKeySequence& keys : { QKeySequence(Qt::Key_Period), QKeySequence(Qt::Key_Greater), QKeySequence(Qt::CTRL | Qt::Key_Right) })
		connect(new QShortcut(keys, this), &QShortcut::activated, this, [this] { stepToAdjacentFrame(Direction::Next); });

	QShortcut* previousFileShortcut = new QShortcut(QKeySequence(Qt::Key_PageUp), this);
	connect(previousFileShortcut, &QShortcut::activated, this, [this] { loadAdjacentFile(Direction::Previous); });
	QShortcut* nextFileShortcut = new QShortcut(QKeySequence(Qt::Key_PageDown), this);
	connect(nextFileShortcut, &QShortcut::activated, this, [this] { loadAdjacentFile(Direction::Next); });

	QShortcut* closeWindowShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
	connect(closeWindowShortcut, &QShortcut::activated, this, [this] {
		if (isFullScreen())
			showNormal();
		else
			close();
	});

	QShortcut* fullScreenShortcut = new QShortcut(QKeySequence(Qt::Key_F), this);
	connect(fullScreenShortcut, &QShortcut::activated, this, &VideoPlayerWindow::toggleFullScreen);

	QShortcut* muteShortcut = new QShortcut(QKeySequence(Qt::Key_M), this);
	connect(muteShortcut, &QShortcut::activated, muteButton, &QAbstractButton::toggle);

	QShortcut* extractFrameShortcut = new QShortcut(QKeySequence(Qt::Key_E), this);
	connect(extractFrameShortcut, &QShortcut::activated, this, [this] { repeatLastExtraction(shownFramePositionMs()); });

	QShortcut* copyFileShortcut = new QShortcut(QKeySequence::Copy, this);
	connect(copyFileShortcut, &QShortcut::activated, this, &VideoPlayerWindow::copyFileToClipboard);

	loadFile(videoPath);
}

void VideoPlayerWindow::loadFile(const QString& videoPath)
{
	exitOscillatingPlayback(false);
	_player->stop();
	_awaitingPlayerFrame = true; // the sink may still hold the previous video's frame

	// The settings below are loaded for _videoPath, so it has to be in place first.
	_videoPath = videoPath;
	setWindowTitle(QFileInfo{ videoPath }.completeBaseName());

	_pendingFormatError.reset();
	_formatWarningReported = false;
	_fatalPlaybackErrorReported = false;
	_positionToRestoreMs.reset();

	clearAbInterval();
	{
		const QSignalBlocker blocker{ _savedLoopCombo };
		_savedLoopCombo->clear();
		_savedLoopCombo->addItem(tr("No loop"));
		const QJsonArray saved = loadSetting(u"intervals").toArray();
		for (const QJsonValue& value : saved)
		{
			const QJsonObject object = value.toObject();
			addSavedLoopItem(object.value("start").toInteger(), object.value("end").toInteger(),
			                 object.value("name").toString(), object.value("speed").toDouble());
		}
	}

	const double storedSpeed = loadSetting(u"playbackSpeed").toDouble();
	selectPlaybackSpeed(storedSpeed > 0 ? storedSpeed : 1.0);

	{
		// The new duration only arrives with durationChanged; until then the slider would span the previous video.
		const QSignalBlocker blocker{ _seekSlider };
		_seekSlider->setRange(0, 0);
	}
	_timeLabel->setText(tr("video is loading..."));

	_player->setSource(QUrl::fromLocalFile(videoPath));
	if (!_fatalPlaybackErrorReported)
		setPlaybackActive(true);
}

QJsonValue VideoPlayerWindow::loadSetting(QStringView field) const
{
	return _settingsStore.load ? _settingsStore.load(_videoPath, field) : QJsonValue(QJsonValue::Undefined);
}

void VideoPlayerWindow::saveSetting(QStringView field, const QJsonValue& value) const
{
	if (_settingsStore.save)
		_settingsStore.save(_videoPath, field, value);
}

void VideoPlayerWindow::setNavigation(QStringList videoPaths, std::function<void(const QString& path)> onNavigated)
{
	// By pathComparisonKey: the player may have been opened with a differently spelled path, such as from the command line.
	const QString currentKey = pathComparisonKey(_videoPath);
	const auto current = std::find_if(videoPaths.cbegin(), videoPaths.cend(), [&currentKey](const QString& path) { return pathComparisonKey(path) == currentKey; });
	_navigationIndex = current == videoPaths.cend() ? -1 : static_cast<int>(current - videoPaths.cbegin());
	_navigationPaths = std::move(videoPaths);
	_onNavigated = std::move(onNavigated);
}

void VideoPlayerWindow::setFrameTarget(FrameTarget target)
{
	assert_and_return_r(!_frameTarget.prepareFolder, );
	_frameTarget = std::move(target);
}

int VideoPlayerWindow::adjacentIndex(Direction direction) const
{
	if (_navigationIndex < 0)
		return -1;

	const int step = static_cast<int>(direction);
	for (int index = _navigationIndex + step; index >= 0 && index < _navigationPaths.size(); index += step)
	{
		// The list is a snapshot from when the player opened; a since-deleted file must not block navigation past it.
		const QString& candidate = _navigationPaths[index];
		if (!candidate.isEmpty() && QFileInfo::exists(candidate))
			return index;
	}
	return -1;
}

void VideoPlayerWindow::loadAdjacentFile(Direction direction)
{
	const int index = adjacentIndex(direction);
	if (index < 0)
		return;

	_navigationIndex = index;
	loadFile(_navigationPaths[index]);

	if (_onNavigated)
		_onNavigated(_videoPath);
}

void VideoPlayerWindow::setRemovalActions(RemovalAction onDelete, RemovalAction onShiftDelete)
{
	assert_and_return_r(!_deleteKeyAction.remove && !_shiftDeleteKeyAction.remove, );
	_deleteKeyAction = std::move(onDelete);
	_shiftDeleteKeyAction = std::move(onShiftDelete);

	QShortcut* deleteKeyShortcut = new QShortcut(QKeySequence(Shortcuts::RemoveFromList), this);
	connect(deleteKeyShortcut, &QShortcut::activated, this, [this] { performRemoval(_deleteKeyAction); });
	QShortcut* shiftDeleteKeyShortcut = new QShortcut(QKeySequence(Shortcuts::DeleteFile), this);
	connect(shiftDeleteKeyShortcut, &QShortcut::activated, this, [this] { performRemoval(_shiftDeleteKeyAction); });
}

void VideoPlayerWindow::performRemoval(const RemovalAction& action)
{
	if (action.remove(_videoPath))
	{
		// Cleared so that navigation skips it as it skips a deleted file: a removal may leave the file on disk.
		if (_navigationIndex >= 0)
			_navigationPaths[_navigationIndex].clear();
		leaveRemovedItem();
	}
	else if (_player->source().isEmpty()) // released for a file operation that then failed or was cancelled
		resumeReleasedFile(_videoPath);
}

void VideoPlayerWindow::leaveRemovedItem()
{
	if (adjacentIndex(Direction::Next) >= 0)
		loadAdjacentFile(Direction::Next);
	else if (adjacentIndex(Direction::Previous) >= 0)
		loadAdjacentFile(Direction::Previous);
	else
		close();
}

void VideoPlayerWindow::resumeReleasedFile(const QString& videoPath)
{
	loadFile(videoPath);
	_positionToRestoreMs = _releasedPositionMs;
	setPlaybackActive(_releasedWasPlaying);
}

void VideoPlayerWindow::releaseFilesMatching(const std::function<bool(const QString& path)>& isAffected)
{
	for (VideoPlayerWindow* player : _instances)
	{
		if (!isAffected(player->_videoPath))
			continue;

		player->_releasedPositionMs = player->shownFramePositionMs();
		player->_releasedWasPlaying = player->isPlaybackActive();
		player->exitOscillatingPlayback(false);
		player->_player->setSource({});
	}
}

void VideoPlayerWindow::followMovedFiles(const std::function<bool(const QString& path)>& wasReleased,
	const std::function<QString(const QString& path)>& newLocation)
{
	for (VideoPlayerWindow* player : _instances)
	{
		for (QString& path : player->_navigationPaths)
			path = newLocation(path);

		if (player->_player->source().isEmpty() && wasReleased(player->_videoPath))
			player->resumeReleasedFile(newLocation(player->_videoPath));
	}
}

VideoPlayerWindow::~VideoPlayerWindow()
{
	// The sink's handlers and the event filter read _oscillatingPlayback
	disconnect(_videoWidget->videoSink(), nullptr, this, nullptr);
	_videoWidget->removeEventFilter(this);
	_oscillatingPlayback.reset();
	std::erase(_instances, this);
}

void VideoPlayerWindow::restartAll()
{
	for (VideoPlayerWindow* win : _instances)
	{
		win->exitOscillatingPlayback(false);
		win->_player->pause();
		win->seekPlayer(0);
	}

	// Let every paused seek settle before restarting.
	QTimer::singleShot(100, [] {
		for (VideoPlayerWindow* win : _instances)
		{
			win->setPlaybackActive(true);
		}
		});
}

void VideoPlayerWindow::closeAll()
{
	// Destroy synchronously so a root switch cannot return to the event loop with players for the old library.
	const std::vector<VideoPlayerWindow*> instances = _instances;
	for (VideoPlayerWindow* win : instances)
		delete win;
}

VideoPlayerWindow* VideoPlayerWindow::createPlayerWindow(const QString& videoPath, QWidget* parent, PlaybackSettingsStore settingsStore)
{
	auto* player = new VideoPlayerWindow(videoPath, std::move(settingsStore), parent);
	player->show();
	return player;
}

void VideoPlayerWindow::resizeAndMoveWindow()
{
	if (_windowPlacementDone)
		return;

	const QSize sourceVideoSize = _videoWidget->videoSink()->videoSize();
	if (!sourceVideoSize.isValid())
		return;
	_windowPlacementDone = true;

	QScreen* const targetScreen = screen() ? screen() : QGuiApplication::primaryScreen();
	const QRect available = targetScreen ? targetScreen->availableGeometry() : QRect(0, 0, 1600, 900);

	QSize targetVideoSize = sourceVideoSize;
	if (targetVideoSize.width() > 1280 || targetVideoSize.height() > 720)
		targetVideoSize.scale(QSize(1280, 720), Qt::KeepAspectRatio);
	targetVideoSize = targetVideoSize.expandedTo(MinVideoAreaSize);

	_videoWidget->setMinimumSize(targetVideoSize);
	adjustSize();

	const QSize frameOverhead(qMax(0, frameSize().width() - _videoWidget->width()),
	                          qMax(0, frameSize().height() - _videoWidget->height()));
	const QSize videoAreaLimit(qMax(1, qMin(1280, available.width() - frameOverhead.width())),
	                           qMax(1, qMin(720, available.height() - frameOverhead.height())));
	if (targetVideoSize.width() > videoAreaLimit.width() || targetVideoSize.height() > videoAreaLimit.height())
	{
		targetVideoSize = sourceVideoSize.scaled(videoAreaLimit, Qt::KeepAspectRatio);
		_videoWidget->setMinimumSize(targetVideoSize);
		adjustSize();
	}
	// The target size was only a lever for adjustSize.
	_videoWidget->setMinimumSize(MinVideoAreaSize);

	if (frameSize().width() > available.width() || frameSize().height() > available.height())
	{
		const QSize decorationSize = frameSize() - size();
		resize(qMax(1, available.width() - decorationSize.width()), qMax(1, available.height() - decorationSize.height()));
	}

	constexpr int preferredZoneOrder[]{ 1, 0, 2 };
	QRect bestFrame;
	int64_t leastOverlap = std::numeric_limits<int64_t>::max();
	for (const int zone : preferredZoneOrder)
	{
		QRect candidateFrame(QPoint(), frameSize());
		const int anchorX = available.left() + available.width() * (zone * 2 + 1) / 6;
		candidateFrame.moveCenter(QPoint(anchorX, available.center().y()));
		candidateFrame.moveLeft(qBound(available.left(), candidateFrame.left(),
		                               qMax(available.left(), available.right() - candidateFrame.width() + 1)));
		candidateFrame.moveTop(qBound(available.top(), candidateFrame.top(),
		                              qMax(available.top(), available.bottom() - candidateFrame.height() + 1)));

		int64_t overlapArea = 0;
		for (VideoPlayerWindow* win : _instances)
		{
			if (win == this || !win->isVisible() || win->isMinimized() || win->screen() != targetScreen)
				continue;
			const QRect overlap = candidateFrame.intersected(win->frameGeometry());
			if (!overlap.isEmpty())
				overlapArea += static_cast<int64_t>(overlap.width()) * overlap.height();
		}

		if (overlapArea < leastOverlap)
		{
			leastOverlap = overlapArea;
			bestFrame = candidateFrame;
		}
	}

	move(bestFrame.topLeft());
}

qint64 VideoPlayerWindow::currentPlaybackPosition() const
{
	if (const std::optional<qint64> displayedPosition = _oscillatingPlayback->displayedPositionMs())
		return *displayedPosition;
	return _player->position();
}

bool VideoPlayerWindow::isPlaybackActive() const
{
	if (_oscillatingPlayback->active())
		return _oscillatingPlayback->playingOrPending();
	return _player->playbackState() == QMediaPlayer::PlayingState;
}

void VideoPlayerWindow::setPlaybackActive(bool active)
{
	_previousFrameSearch.reset();
	if (_oscillatingPlayback->active())
	{
		_oscillatingPlayback->setPlaying(active);
		return;
	}

	if (active)
	{
		_player->play();
		return;
	}

	const bool wasPlaying = isPlaybackActive();
	_player->pause();
	// A paused player shows the frame of a seek only if it was already paused at the seek
	if (wasPlaying && _awaitingPlayerFrame)
		seekPlayer(_player->position());
}

void VideoPlayerWindow::stepToAdjacentFrame(Direction direction)
{
	// That step is still in progress; another one would start it over
	if (direction == Direction::Previous && retryingPreviousFrame())
		return;

	const std::optional<FrameTimesUs> shown = shownFrameTimesUs();
	const std::optional<qint64> positionMs = adjacentFramePositionMs(direction);
	const bool wasPlaying = isPlaybackActive();
	setPlaybackActive(false);
	if (!positionMs)
		return;

	std::optional<PreviousFrameSearch> search;
	// Not from playback: a frame shown before the pause can still be reported after it, and would pass for the one of this seek
	if (direction == Direction::Previous && shown && !wasPlaying)
	{
		// The nominal duration is an average, which gaps lengthen
		const qint64 durationMs = (shown->end - shown->start) / 1000;
		search.emplace(shown->start, *positionMs, std::min(durationMs, nominalFrameDurationMs().value_or(durationMs)));
	}
	if (_oscillatingPlayback->active())
		exitOscillatingPlayback();
	// Not through the slider: it can be at this position already, and then emits nothing
	seekPlayer(*positionMs, search);
}

void VideoPlayerWindow::seekPlayer(qint64 positionMs, const std::optional<PreviousFrameSearch>& search)
{
	_awaitingPlayerFrame = true;
	// Before the seek: its positionChanged can make another one, back to A
	_previousFrameSearch = search;
	_player->setPosition(positionMs);
}

std::optional<VideoPlayerWindow::FrameTimesUs> VideoPlayerWindow::shownFrameTimesUs() const
{
	if (_awaitingPlayerFrame && !retryingPreviousFrame())
		return std::nullopt;
	const QVideoFrame shown = _videoWidget->videoSink()->videoFrame();
	if (!shown.isValid() || shown.startTime() < 0 || shown.endTime() <= shown.startTime())
		return std::nullopt;
	return FrameTimesUs{ .start = shown.startTime(), .end = shown.endTime() };
}

qint64 VideoPlayerWindow::shownFramePositionMs() const
{
	const std::optional<FrameTimesUs> shown = shownFrameTimesUs();
	return shown ? shown->start / 1000 + 1 : currentPlaybackPosition();
}

std::optional<qint64> VideoPlayerWindow::adjacentFramePositionMs(Direction direction) const
{
	qint64 targetMs = 0;
	if (const std::optional<FrameTimesUs> shown = shownFrameTimesUs())
	{
		// A seek shows the first frame that ends at or after its position: the first whole millisecond past this frame's end belongs to the next frame,
		// and the last one before its start to the previous frame.
		targetMs = direction == Direction::Next ? shown->end / 1000 + 1 : std::max<qint64>(shown->start - 1, 0) / 1000;
	}
	else
	{
		// From the position: that of the awaited frame's seek, or an oscillation's
		const std::optional<qint64> frameMs = nominalFrameDurationMs();
		if (!frameMs)
			return std::nullopt;
		targetMs = currentPlaybackPosition() + static_cast<int>(direction) * *frameMs;
	}

	if (targetMs < 0 || targetMs > _seekSlider->maximum())
		return std::nullopt;
	return targetMs;
}

std::optional<qint64> VideoPlayerWindow::nominalFrameDurationMs() const
{
	const double frameRate = _player->metaData().value(QMediaMetaData::VideoFrameRate).toDouble();
	if (!(frameRate > 0))
		return std::nullopt;
	return std::max<qint64>(std::llround(1000.0 / frameRate), 1);
}

void VideoPlayerWindow::applyPlaybackSpeed(double speed)
{
	_player->setPlaybackRate(speed);
	_oscillatingPlayback->setMaximumSpeed(speed);
}

void VideoPlayerWindow::selectPlaybackSpeed(double speed)
{
	if (!(speed > 0))
		return;

	int nearest = -1;
	double nearestDiff = std::numeric_limits<double>::max();
	for (int i = 0; i < _speedCombo->count(); ++i)
	{
		const double diff = qAbs(_speedCombo->itemData(i).toDouble() - speed);
		if (diff < nearestDiff)
		{
			nearestDiff = diff;
			nearest = i;
		}
	}
	if (nearest < 0)
		return;

	const QSignalBlocker blocker{ _speedCombo };
	_speedCombo->setCurrentIndex(nearest);
	applyPlaybackSpeed(_speedCombo->itemData(nearest).toDouble());
}

void VideoPlayerWindow::clearAbInterval()
{
	exitOscillatingPlayback();
	_loopStart = _loopEnd = -1;
	_seekSlider->clearMarkers();
	_loopStartButton->setChecked(false);
	_loopEndButton->setChecked(false);
	updateOscillationAvailability();
}

int VideoPlayerWindow::addSavedLoopItem(qint64 startMs, qint64 endMs, const QString& name, double speed)
{
	_savedLoopCombo->addItem(formatLoopLabel(startMs, endMs, name, speed));
	const int index = _savedLoopCombo->count() - 1;
	_savedLoopCombo->setItemData(index, startMs, LoopStartRole);
	_savedLoopCombo->setItemData(index, endMs, LoopEndRole);
	_savedLoopCombo->setItemData(index, name, LoopNameRole);
	_savedLoopCombo->setItemData(index, speed, LoopSpeedRole);
	return index;
}

bool VideoPlayerWindow::buildOscillationRequest(OscillationRequest* request, QString* error) const
{
	assert_r(request);
	assert_r(error);

	const qint64 duration = _player->duration();
	if (duration <= 0)
	{
		*error = tr("The video duration is not available yet.");
		return false;
	}

	const qint64 startMs = hasAbInterval() ? _loopStart : 0;
	const qint64 endMs = hasAbInterval() ? _loopEnd : duration;
	if (endMs > duration)
	{
		*error = tr("The A-B interval must be within the loaded video.");
		return false;
	}

	const qint64 intervalDuration = endMs - startMs;
	if (intervalDuration > MaxOscillationDurationMs)
	{
		const qint64 maxSeconds = MaxOscillationDurationMs / 1000;
		*error = hasAbInterval()
			? tr("Oscillating playback supports intervals up to %1 seconds.").arg(maxSeconds)
			: tr("The video is longer than %1 seconds; set an A-B interval to oscillate.").arg(maxSeconds);
		return false;
	}

	const QSize videoSize = _videoSize;
	if (videoSize.width() <= 0 || videoSize.height() <= 0)
	{
		*error = tr("The video dimensions are not available yet.");
		return false;
	}

	bool frameRateOk = false;
	const qreal frameRate = _player->metaData().value(QMediaMetaData::VideoFrameRate).toDouble(&frameRateOk);
	const QScreen* const windowScreen = screen();
	const QSize screenPixels = windowScreen->geometry().size() * windowScreen->devicePixelRatio();
	const OscillationRequest candidate = makeOscillationRequest(startMs, endMs, videoSize, frameRateOk ? frameRate : 0, screenPixels);
	if (candidate.frameSize.isEmpty())
	{
		*error = tr("The video dimensions are too small for oscillating playback.");
		return false;
	}
	if (candidate.expectedFrameCount() < 2)
	{
		*error = tr("The interval is too short for oscillating playback.");
		return false;
	}

	*request = candidate;
	error->clear();
	return true;
}

void VideoPlayerWindow::updateOscillationAvailability()
{
	if (!_oscillationCheck)
		return;

	OscillationRequest request;
	QString error;
	const bool available = buildOscillationRequest(&request, &error);
	_oscillationCheck->setEnabled(_oscillationCheck->isChecked() || available);
	_oscillationCheck->setToolTip(available
		? (hasAbInterval()
			? tr("Play the A-B interval forward and backward. Audio is muted while active.")
			: tr("Play the whole video forward and backward. Audio is muted while active."))
		: error);
}

void VideoPlayerWindow::startOscillatingPlayback()
{
	OscillationRequest request;
	QString error;
	if (!buildOscillationRequest(&request, &error))
	{
		const QSignalBlocker blocker{ _oscillationCheck };
		_oscillationCheck->setChecked(false);
		updateOscillationAvailability();
		QToolTip::showText(QCursor::pos(), error, _oscillationCheck);
		return;
	}

	const bool wasPlaying = isPlaybackActive();
	setPlaybackActive(false);
	if (!_oscillatingPlayback->start(request, wasPlaying, &error))
	{
		const QSignalBlocker blocker{ _oscillationCheck };
		_oscillationCheck->setChecked(false);
		setPlaybackActive(wasPlaying);
		updateOscillationAvailability();
		QToolTip::showText(QCursor::pos(), error, _oscillationCheck);
		return;
	}

	applyEffectiveMute();
	_timeLabel->setText(tr("Preparing oscillation..."));
	updateOscillationAvailability();
}

void VideoPlayerWindow::exitOscillatingPlayback(bool restorePlaybackState)
{
	if (!_oscillatingPlayback || !_oscillatingPlayback->active())
	{
		if (_oscillationCheck)
		{
			const QSignalBlocker blocker{ _oscillationCheck };
			_oscillationCheck->setChecked(false);
			updateOscillationAvailability();
		}
		return;
	}

	const OscillationStopResult result = _oscillatingPlayback->stop();
	{
		const QSignalBlocker blocker{ _oscillationCheck };
		_oscillationCheck->setChecked(false);
	}
	if (result.displayedPositionMs)
		seekPlayer(*result.displayedPositionMs);
	applyEffectiveMute();
	if (restorePlaybackState)
		setPlaybackActive(result.shouldResumePlayback);
	updatePlaybackPositionUi(result.displayedPositionMs.value_or(_player->position()));
	updateOscillationAvailability();
}

void VideoPlayerWindow::updatePlaybackPositionUi(qint64 position)
{
	if (!_seekSlider->isSliderDown())
	{
		const QSignalBlocker blocker{ _seekSlider };
		_seekSlider->setValue(static_cast<int>(position));
	}

	const qint64 duration = _player->duration();
	const QTime posTime = QTime::fromMSecsSinceStartOfDay(static_cast<int>(position));
	const QTime durTime = QTime::fromMSecsSinceStartOfDay(static_cast<int>(duration));
	const QString format = duration >= 3600000 ? "hh:mm:ss.zzz" : "mm:ss.zzz";
	_timeLabel->setText(QString("%1 / %2").arg(posTime.toString(format), durTime.toString(format)));
}

void VideoPlayerWindow::applyEffectiveMute()
{
	_audioOutput->setMuted(_userMuted || (_oscillatingPlayback && _oscillatingPlayback->active()));
}

void VideoPlayerWindow::onOscillationPrepared()
{
	applyEffectiveMute();
	updatePlaybackPositionUi(currentPlaybackPosition());
}

void VideoPlayerWindow::onOscillationPositionChanged(qint64 position)
{
	updatePlaybackPositionUi(position);
}

void VideoPlayerWindow::onOscillationFailed(
	const QString& error, const QString& diagnostics, qint64 displayedPosition, bool hasDisplayedPosition, bool shouldResumePlayback)
{
	{
		const QSignalBlocker blocker{ _oscillationCheck };
		_oscillationCheck->setChecked(false);
	}
	if (hasDisplayedPosition)
		seekPlayer(displayedPosition);
	applyEffectiveMute();
	setPlaybackActive(shouldResumePlayback);
	updatePlaybackPositionUi(hasDisplayedPosition ? displayedPosition : _player->position());
	updateOscillationAvailability();
	MessageDialog::notice(this, tr("Oscillating playback"), error, diagnostics);
}

void VideoPlayerWindow::resolvePendingFormatError()
{
	if (!_pendingFormatError || _formatWarningReported || _fatalPlaybackErrorReported)
		return;

	if (_player->mediaStatus() == QMediaPlayer::InvalidMedia)
	{
		const QString details = std::exchange(_pendingFormatError, std::nullopt).value();
		reportFatalPlaybackError(details);
		return;
	}
	if (_player->hasVideo())
	{
		const QString details = std::exchange(_pendingFormatError, std::nullopt).value();
		reportRecoverableFormatError(details);
		return;
	}

	const QMediaPlayer::MediaStatus status = _player->mediaStatus();
	if (status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia || status == QMediaPlayer::EndOfMedia)
	{
		const QString details = std::exchange(_pendingFormatError, std::nullopt).value();
		reportFatalPlaybackError(details);
	}
}

void VideoPlayerWindow::reportFatalPlaybackError(const QString& details)
{
	if (_fatalPlaybackErrorReported)
		return;

	_fatalPlaybackErrorReported = true;
	_pendingFormatError.reset();
	exitOscillatingPlayback(false);
	_player->stop();
	_timeLabel->setText(tr("Playback failed"));
	// The box appears after this returns, by which time the window may hold a different file.
	const QString fileName = QFileInfo{ _videoPath }.fileName();
	QTimer::singleShot(0, this, [this, details, fileName] {
		MessageDialog::notice(this, tr("Video playback"),
			tr("Could not play \"%1\".").arg(fileName), details, QMessageBox::Critical);
	});
}

void VideoPlayerWindow::reportRecoverableFormatError(const QString& details)
{
	if (_formatWarningReported || _fatalPlaybackErrorReported)
		return;

	_formatWarningReported = true;
	QTimer::singleShot(0, this, [this, details] {
		if (!_fatalPlaybackErrorReported)
			MessageDialog::notice(this, tr("Limited video playback"),
				tr("Some media content is unsupported, but the video can still be played."), details);
	});
}

void VideoPlayerWindow::togglePlayPause()
{
	setPlaybackActive(!isPlaybackActive());
}

void VideoPlayerWindow::toggleFullScreen()
{
	if (isFullScreen())
		showNormal();
	else
		showFullScreen();
}

bool VideoPlayerWindow::eventFilter(QObject* watched, QEvent* event)
{
	if (event->type() == QEvent::Resize || event->type() == QEvent::DevicePixelRatioChange)
		_oscillatingPlayback->onVideoAreaChanged();

	if (event->type() == QEvent::MouseButtonRelease)
	{
		const auto* mouseEvent = static_cast<const QMouseEvent*>(event);
		if (mouseEvent->button() == Qt::LeftButton)
			togglePlayPause();
		else if (mouseEvent->button() == Qt::RightButton)
			showContextMenu(mouseEvent->globalPosition().toPoint());
		return true;
	}

	if (event->type() == QEvent::Wheel)
	{
		if (const int steps = _volumeWheelSteps.stepsCompletedBy(*static_cast<const QWheelEvent*>(event)); steps != 0)
			_volumeSlider->setValue(_volumeSlider->value() + steps * VolumeWheelStep);
		return true;
	}

	return QMainWindow::eventFilter(watched, event);
}

void VideoPlayerWindow::showContextMenu(const QPoint& globalPos)
{
	// Playback may continue while the menu is open; preserve the clicked frame.
	const qint64 timestampMs = shownFramePositionMs();

	QMenu menu(this);
	if (_frameTarget.prepareFolder)
		menu.addAction(_frameTarget.text, this, [this, timestampMs] { extractFrameToTarget(timestampMs); });
	menu.addAction(tr("Extract frame to folder..."), this, [this, timestampMs] {
		const QString folder = QFileDialog::getExistingDirectory(this, tr("Extract frame to folder"),
			SingleFrameExtraction::lastFolder());
		if (!folder.isEmpty())
			extractFrameToFolder(timestampMs, folder);
	});

	const SingleFrameExtraction::LastDestination lastDestination = SingleFrameExtraction::lastDestination();
	const QString lastFolder = SingleFrameExtraction::lastFolder();
	QString repeatText;
	if (lastDestination == SingleFrameExtraction::LastDestination::Target && _frameTarget.prepareFolder)
		repeatText = _frameTarget.repeatText;
	else if (lastDestination == SingleFrameExtraction::LastDestination::Folder && !lastFolder.isEmpty())
		repeatText = tr("Extract frame → %1").arg(QDir::toNativeSeparators(lastFolder));

	QAction* repeatAction = menu.addAction((repeatText.isEmpty() ? tr("Extract frame (last used)") : repeatText) + "\tE",
		this, [this, timestampMs] { repeatLastExtraction(timestampMs); });
	repeatAction->setEnabled(!repeatText.isEmpty());

	menu.addAction(tr("Extract all frames..."), this, [this] { extractFrameSeries(FrameSeries::WholeVideo); });
	QAction* intervalFramesAction = menu.addAction(tr("Extract the frames from A to B..."), this, [this] { extractFrameSeries(FrameSeries::AbInterval); });
	intervalFramesAction->setEnabled(hasAbInterval());

	menu.addSeparator();
	menu.addAction(tr("Previous frame") + "\t,", this, [this] { stepToAdjacentFrame(Direction::Previous); });
	menu.addAction(tr("Next frame") + "\t.", this, [this] { stepToAdjacentFrame(Direction::Next); });
	menu.addSeparator();
	if (_navigationIndex >= 0)
	{
		const auto addNavigationAction = [this, &menu](const QString& text, Direction direction) {
			QAction* action = menu.addAction(text, this, [this, direction] { loadAdjacentFile(direction); });
			action->setEnabled(adjacentIndex(direction) >= 0);
		};
		addNavigationAction(tr("Previous video") + "\tPgUp", Direction::Previous);
		addNavigationAction(tr("Next video") + "\tPgDown", Direction::Next);
		menu.addSeparator();
	}

	menu.addAction(revealInFileManagerActionText(), this, [this] { revealInFileManagerInteractive(_videoPath, this); });
	menu.addAction(tr("Copy file") + "\t" + QKeySequence(QKeySequence::Copy).toString(QKeySequence::NativeText), this, &VideoPlayerWindow::copyFileToClipboard);
	menu.addAction((isFullScreen() ? tr("Exit fullscreen") : tr("Fullscreen")) + "\tF", this, &VideoPlayerWindow::toggleFullScreen);

	if (_deleteKeyAction.remove)
	{
		menu.addSeparator();
		menu.addAction(_deleteKeyAction.text + "\tDel", this, [this] { performRemoval(_deleteKeyAction); });
		menu.addAction(_shiftDeleteKeyAction.text + "\tShift+Del", this, [this] { performRemoval(_shiftDeleteKeyAction); });
	}

	menu.exec(globalPos);
}

void VideoPlayerWindow::repeatLastExtraction(qint64 timestampMs)
{
	const SingleFrameExtraction::LastDestination lastDestination = SingleFrameExtraction::lastDestination();
	if (lastDestination == SingleFrameExtraction::LastDestination::Target && _frameTarget.prepareFolder)
		extractFrameToTarget(timestampMs);
	else if (lastDestination == SingleFrameExtraction::LastDestination::Folder)
	{
		const QString lastFolder = SingleFrameExtraction::lastFolder();
		if (!lastFolder.isEmpty())
			extractFrameToFolder(timestampMs, lastFolder);
	}
}

void VideoPlayerWindow::extractFrameToFolder(qint64 timestampMs, const QString& folder)
{
	SingleFrameExtraction::extractToFolderInteractive(_videoPath, timestampMs, folder, this);
}

void VideoPlayerWindow::extractFrameSeries(FrameSeries series)
{
	assert_and_return_r(series == FrameSeries::WholeVideo || hasAbInterval(), );
	const std::optional<VideoDecoding::TimeRange> range = series == FrameSeries::AbInterval
		? std::optional{ VideoDecoding::TimeRange{ .startS = _loopStart / 1000.0, .endS = _loopEnd / 1000.0 } } : std::nullopt;

	const bool wasPlaying = isPlaybackActive();
	if (wasPlaying)
		setPlaybackActive(false);
	FrameSeriesExtraction::extractInteractive(_videoPath, range, this);
	if (wasPlaying)
		setPlaybackActive(true);
}

void VideoPlayerWindow::copyFileToClipboard() const
{
	auto* mime = new QMimeData();
	mime->setUrls({ QUrl::fromLocalFile(_videoPath) });
	QGuiApplication::clipboard()->setMimeData(mime);
}

void VideoPlayerWindow::extractFrameToTarget(qint64 timestampMs)
{
	assert_and_return_r(_frameTarget.prepareFolder, );
	const QString folder = _frameTarget.prepareFolder();
	if (folder.isEmpty())
		return;

	SingleFrameExtraction::extractFrame(_videoPath, timestampMs, folder, this, [this](const QString& framePath) {
		SingleFrameExtraction::rememberTargetAsLastDestination();
		_frameTarget.frameWritten(framePath);
	});
}
