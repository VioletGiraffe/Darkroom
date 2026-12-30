#include "Windows/SingleFrameExtraction.h"

#include "ImageEncoding/ImageEncoding.h"
#include "SharedSettings.h"
#include "Utils.h"
#include "VideoDecoding/VideoDecoding.h"
#include "compiler/compiler_warnings_control.h"
#include "utils/scoped_cursor.h"

DISABLE_COMPILER_WARNINGS
#include <QCursor>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QMessageBox>
#include <QObject>
#include <QSettings>
#include <QToolTip>
RESTORE_COMPILER_WARNINGS

namespace Settings {
	constexpr const char* LastFrameExtractionMode   = "VideoPlayer/LastFrameExtractionMode";
	constexpr const char* LastFrameExtractionFolder = "VideoPlayer/LastFrameExtractionFolder";
}

namespace {

constexpr const char* ExtractToTargetMode = "library"; // value written when the library was the only target
constexpr const char* ExtractToFolderMode = "folder";

} // namespace

SingleFrameExtraction::LastDestination SingleFrameExtraction::lastDestination()
{
	const QString mode = QSettings{}.value(Settings::LastFrameExtractionMode).toString();
	if (mode == ExtractToTargetMode)
		return LastDestination::Target;
	if (mode == ExtractToFolderMode)
		return LastDestination::Folder;
	return LastDestination::None;
}

QString SingleFrameExtraction::lastFolder()
{
	return QSettings{}.value(Settings::LastFrameExtractionFolder).toString();
}

void SingleFrameExtraction::rememberTargetAsLastDestination()
{
	QSettings{}.setValue(Settings::LastFrameExtractionMode, ExtractToTargetMode);
}

void SingleFrameExtraction::extractFrame(const QString& videoPath, qint64 timestampMs, const QString& folder, QWidget* dialogParent,
	const std::function<void(const QString& framePath)>& onWritten)
{
	if (!QFileInfo::exists(videoPath))
	{
		reportMissingFile(dialogParent, videoPath);
		return;
	}
	if (!QDir{}.mkpath(folder))
	{
		QMessageBox::critical(dialogParent, QObject::tr("Error"), QObject::tr("Failed to create the folder:\n%1").arg(QDir::toNativeSeparators(folder)));
		return;
	}

	const QSettings settings = sharedSettings();
	const bool tiff       = settings.value(Settings::UseTiff, Defaults::UseTiff).toBool();
	const int jpegQuality = settings.value(Settings::JpegQuality, Defaults::JpegQuality).toInt();
	const QString filePath = firstFreePath(folder, QFileInfo{ videoPath }.completeBaseName() + ' ' + positionForFileName(timestampMs), tiff ? ".tif" : ".jpg");

	QString error;
	{
		const ScopedWaitCursor waitCursor;
		// A range of one time, not decodeFrame's Exact frame: in a file without an index (MPEG-TS, MPEG-PS), that one can be a later frame
		const double timeS = static_cast<double>(timestampMs) / 1000;
		QImage image;
		VideoDecoding::RgbScaler scaler;
		const VideoDecoding::FrameSequence sequence = VideoDecoding::decodeEveryNthFrame(videoPath, 1, VideoDecoding::TimeRange{ timeS, timeS },
			VideoDecoding::Decoding::SoftwareFirst, [&](VideoDecoding::UnscaledFrame frame, double) {
				image = scaler.scale(frame);
				return true;
			});
		if (!sequence.error.isEmpty())
			error = sequence.error;
		else if (image.isNull())
			error = QStringLiteral("the frame's conversion to RGB failed");
		else
			error = ImageEncoding::writeImage(image, {}, filePath, { .mimeType = tiff ? "image/tiff" : "image/jpeg", .quality = jpegQuality }, {});
	}
	if (!error.isEmpty())
	{
		QMessageBox::critical(dialogParent, QObject::tr("Error"),
			QObject::tr("Could not save the frame of %1:\n%2").arg(QDir::toNativeSeparators(videoPath), error));
		return;
	}
	onWritten(filePath);
}

void SingleFrameExtraction::extractToFolderInteractive(const QString& videoPath, qint64 timestampMs, const QString& folder, QWidget* dialogParent)
{
	extractFrame(videoPath, timestampMs, folder, dialogParent, [folder, dialogParent](const QString& filePath) {
		QSettings settings;
		settings.setValue(Settings::LastFrameExtractionMode, ExtractToFolderMode);
		settings.setValue(Settings::LastFrameExtractionFolder, folder);
		QToolTip::showText(QCursor::pos(), QObject::tr("Frame saved:\n%1").arg(QDir::toNativeSeparators(filePath)), dialogParent);
	});
}
