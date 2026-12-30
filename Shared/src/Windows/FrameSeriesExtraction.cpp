#include "Windows/FrameSeriesExtraction.h"

#include "SharedSettings.h"
#include "Utils.h"
#include "compiler/compiler_warnings_control.h"
#include "dialogs/messagedialog.h"

DISABLE_COMPILER_WARNINGS
#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QObject>
#include <QProgressDialog>
#include <QSettings>
RESTORE_COMPILER_WARNINGS

#include <atomic>
#include <cmath>
#include <expected>

namespace Settings {
	constexpr const char* LastFrameSeriesFolder = "VideoPlayer/LastFrameSeriesFolder";
}

void FrameSeriesExtraction::extractInteractive(const QString videoPath, std::optional<VideoDecoding::TimeRange> range, QWidget* dialogParent)
{
	if (!QFileInfo::exists(videoPath))
	{
		reportMissingFile(dialogParent, videoPath);
		return;
	}

	const QString title = range ? QObject::tr("Extract the frames of a range") : QObject::tr("Extract all frames");
	QSettings settings;
	const QString lastParentFolder = settings.value(Settings::LastFrameSeriesFolder).toString();
	const QString parentFolder = QFileDialog::getExistingDirectory(dialogParent, QObject::tr("Extract frames into a new subfolder of"),
		lastParentFolder.isEmpty() ? QFileInfo{ videoPath }.absolutePath() : lastParentFolder);
	if (parentFolder.isEmpty())
		return;

	QString folderName = QFileInfo{ videoPath }.completeBaseName();
	if (range)
		folderName += ' ' + positionForFileName(std::llround(range->startS * 1000)) + '-' + positionForFileName(std::llround(range->endS * 1000));
	QString folder = firstFreePath(parentFolder, folderName);

	const QSettings shared = sharedSettings();
	const bool tiff = shared.value(Settings::UseTiff, Defaults::UseTiff).toBool();
	const QString format = tiff ? QStringLiteral("TIFF") : QStringLiteral("JPEG");

	// For the estimate only: the split reads the properties itself, and reports a file it cannot read
	const std::expected<VideoDecoding::VideoProperties, QString> properties = VideoDecoding::readVideoProperties(videoPath);
	const double lengthS = range ? range->endS - range->startS : properties ? properties->durationS : -1;
	const double frameRate = properties ? properties->frameRate : -1;
	const QString question = lengthS >= 0 && frameRate > 0
		? QObject::tr("Extract about %1 frames as %2 into this new folder?\n%3").arg(std::llround(lengthS * frameRate) + (range ? 1 : 0))
			.arg(format, QDir::toNativeSeparators(folder))
		: QObject::tr("Extract the frames as %1 into this new folder?\n%2").arg(format, QDir::toNativeSeparators(folder));
	if (QMessageBox::question(dialogParent, title, question, QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok) != QMessageBox::Ok)
		return;
	settings.setValue(Settings::LastFrameSeriesFolder, parentFolder);

	// The split removes its whole folder when it fails or is cancelled, so the folder must be ours alone: mkdir fails on one that exists, such as one
	// created since the question was asked. The next free name is taken then.
	while (!QDir{}.mkdir(folder))
	{
		if (!QFileInfo::exists(folder))
		{
			reportSplitFailure(dialogParent, { .status = VideoSplitting::SplitResult::Status::FolderCreateFailed }, videoPath, folder);
			return;
		}
		folder = firstFreePath(parentFolder, folderName);
	}

	const VideoSplitting::SplitOptions options{ .tiff = tiff, .jpegQuality = shared.value(Settings::JpegQuality, Defaults::JpegQuality).toInt(),
		.range = range };
	VideoSplitting::SplitResult result;
	{
		constexpr int ProgressSteps = 1000;
		QProgressDialog progress(QObject::tr("Extracting frames of:\n%1").arg(QDir::toNativeSeparators(videoPath)), QObject::tr("Cancel"), 0, ProgressSteps,
			dialogParent);
		progress.setWindowTitle(title);
		progress.setModal(true);
		progress.setMinimumDuration(0);
		progress.setAutoClose(false);
		progress.setAutoReset(false);

		std::atomic<bool> cancelled = false;
		QObject::connect(&progress, &QProgressDialog::canceled, &progress, [&cancelled] { cancelled = true; });
		progress.show();

		// Cancel, Esc and closing the dialog hide it, and with it goes the modality that keeps input away from the windows behind it. From then on no
		// events are processed until the split returns: an event could close dialogParent, which owns the dialog and whose caller is still on the stack.
		// Both calls process events, so each is guarded.
		result = VideoSplitting::splitVideoIntoFrames(videoPath, folder, options, cancelled, [&](double fractionDone) {
			if (fractionDone >= 0 && !cancelled)
				progress.setValue(static_cast<int>(fractionDone * ProgressSteps));
			// Explicit: a modal setValue processes events only when the value changes.
			if (!cancelled)
				QApplication::processEvents();
		});
	}

	if (result.ok())
		QMessageBox::information(dialogParent, title, QObject::tr("%1 frames saved to:\n%2").arg(result.frameCount).arg(QDir::toNativeSeparators(folder)));
	else
		reportSplitFailure(dialogParent, result, videoPath, folder);
}

void FrameSeriesExtraction::reportSplitFailure(QWidget* parent, const VideoSplitting::SplitResult& result, const QString& videoFilePath, const QString& outputFolder)
{
	using Status = VideoSplitting::SplitResult::Status;
	switch (result.status)
	{
	case Status::Ok:
	case Status::Cancelled:
		break;
	case Status::SourceMissing:
		reportMissingFile(parent, videoFilePath);
		break;
	case Status::FolderCreateFailed:
		QMessageBox::critical(parent, QObject::tr("Error"), QObject::tr("Failed to create output folder:\n%1").arg(outputFolder));
		break;
	case Status::DecodeFailed:
		MessageDialog::notice(parent, QObject::tr("Error"), QObject::tr("Failed to decode the frames of:\n%1").arg(videoFilePath), result.error,
			QMessageBox::Critical);
		break;
	case Status::WriteFailed:
		MessageDialog::notice(parent, QObject::tr("Error"), QObject::tr("Failed to write the frames of:\n%1").arg(videoFilePath), result.error,
			QMessageBox::Critical);
		break;
	}
}
