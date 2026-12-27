#include "Windows/FrameExtraction.h"
#include "Core/Catalog.h"
#include "Core/FileReads.h"
#include "DarkroomSettings.h"
#include "SharedSettings.h"
#include "Utils.h"
#include "VideoSplitting.h"

#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "dialogs/messagedialog.h"
#include "utils/naturalsorting/cnaturalsorterqcollator.h"

DISABLE_COMPILER_WARNINGS
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QObject>
#include <QProgressDialog>
#include <QScopeGuard>
#include <QSettings>
#include <QStringList>
#include <QUuid>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <atomic>
#include <functional>
#include <latch>
#include <vector>

namespace {

VideoSplitting::SplitOptions configuredSplitOptions()
{
	return {
		.tiff = sharedSettings().value(Settings::UseTiff, Defaults::UseTiff).toBool(),
		.jpegQuality = sharedSettings().value(Settings::JpegQuality, Defaults::JpegQuality).toInt(),
		.frameStep = QSettings{}.value(Settings::FrameStep, Defaults::FrameStep).toInt(),
	};
}

void reportSplitFailure(QWidget* parent, const VideoSplitting::SplitResult& result, const QString& videoFilePath, const QString& outputFolder)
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

FrameExtraction::Outcome extractFramesOrReport(const QString& videoFilePath, const QString& outputFolder,
	const std::atomic<bool>& cancelled, const std::function<void(double)>& onProgress, QWidget* dialogParent)
{
	const VideoSplitting::SplitResult result =
		VideoSplitting::splitVideoIntoFrames(videoFilePath, outputFolder, configuredSplitOptions(), cancelled, onProgress);
	if (result.ok())
		return FrameExtraction::Outcome::Done;
	if (result.status == VideoSplitting::SplitResult::Status::Cancelled)
		return FrameExtraction::Outcome::Cancelled;

	reportSplitFailure(dialogParent, result, videoFilePath, outputFolder);
	return FrameExtraction::Outcome::Failed;
}

bool regeneratePreviewFromRealFrames(const QString& folderPath, int previewFrameCount)
{
	QDir folderDir(folderPath);
	const QStringList realFrames = listFrameImageFiles(folderDir);
	if (realFrames.empty())
		return false;

	const QString previewFolder = Catalog::previewDirFor(folderPath);
	if (!QDir{}.mkpath(previewFolder))
		return false;

	// Partial previews are useful, so attempt every copy and succeed if any landed.
	bool anyCopied = false;
	for (const QString& sourceFrame : pickEvenlySpacedFrames(folderDir, realFrames, previewFrameCount))
	{
		if (QFile::copy(sourceFrame, previewFolder + "/" + QFileInfo(sourceFrame).fileName()))
			anyCopied = true;
	}
	return anyCopied;
}

} // namespace

bool FrameExtraction::ensureFramesExtracted(
	Catalog& catalog, MediaItemId id, int previewFrameCount, QWidget* dialogParent)
{
	assert_and_return_r(catalog.containsMediaItem(id), false);
	assert_and_return_r(catalog.mediaType(id) == Catalog::MediaType::Video, false);
	assert_and_return_r(!catalog.folderForMediaItem(id).isEmpty(), false);
	if (catalog.isSplitIntoFrames(id))
		return true;

	return reextractVideoFrames(catalog, { id }, PreviewHandling::PreserveExisting, previewFrameCount, dialogParent).front()
		== Outcome::Done;
}

namespace {

// Replaces one video's frame folder transactionally and marks the catalog complete only after the new folder commits.
FrameExtraction::Outcome reextractOneVideo(Catalog& catalog, MediaItemId id, FrameExtraction::PreviewHandling previewHandling,
	int previewFrameCount, const std::atomic<bool>& cancelled, const std::function<void(double)>& onProgress, QWidget* dialogParent)
{
	using FrameExtraction::Outcome;
	using FrameExtraction::PreviewHandling;

	assert_and_return_r(catalog.containsMediaItem(id), Outcome::Failed);
	assert_and_return_r(catalog.mediaType(id) == Catalog::MediaType::Video, Outcome::Failed);
	const QString videoFilePath = catalog.sourcePathForMediaItem(id);
	const QString outputFolder = catalog.folderForMediaItem(id);
	assert_and_return_r(!outputFolder.isEmpty(), Outcome::Failed);  // QDir("") addresses the working directory
	const bool hadExistingFolder = QDir(outputFolder).exists();
	const FileReads::Reservation reservation{ QStringList{ outputFolder } }; // the video's card shows previews from this folder
	const QString preservedFolder = hadExistingFolder
		? QFileInfo(outputFolder).dir().filePath(".darkroom-resplit-" + QUuid::createUuid().toString(QUuid::Id128))
		: QString{};

	if (hadExistingFolder && !renameInPlace(outputFolder, QFileInfo(preservedFolder).fileName()))
	{
		QMessageBox::critical(dialogParent, QObject::tr("Error"),
			QObject::tr("Failed to preserve the existing frame folder before replacing it:\n%1").arg(outputFolder));
		return Outcome::Failed;
	}

	// Until commit, every exit restores the previous folder with same-filesystem renames.
	auto rollback = qScopeGuard([&] {
		if (!deleteFolderRecursivelyIfPresent(outputFolder))
		{
			QString message = QObject::tr("Failed to discard the replacement frame folder:\n%1").arg(outputFolder);
			if (hadExistingFolder)
				message += "\n\n" + QObject::tr("The previous frame folder remains preserved at:\n%1").arg(preservedFolder);
			QMessageBox::critical(dialogParent, QObject::tr("Error"), message);
			return;
		}

		if (hadExistingFolder && !renameInPlace(preservedFolder, QFileInfo(outputFolder).fileName()))
		{
			QMessageBox::critical(dialogParent, QObject::tr("Error"),
				QObject::tr("Failed to restore the previous frame folder.\n\nPreserved folder:\n%1\n\nOriginal location:\n%2")
					.arg(preservedFolder).arg(outputFolder));
		}
	});

	if (const Outcome extraction = extractFramesOrReport(videoFilePath, outputFolder, cancelled, onProgress, dialogParent);
		extraction != Outcome::Done)
		return extraction;

	const QString preservedPreviewDir = Catalog::previewDirFor(preservedFolder);
	const bool preservePreview = previewHandling == PreviewHandling::PreserveExisting
		&& hadExistingFolder && QDir(preservedPreviewDir).exists();
	if (preservePreview)
	{
		if (!QDir{}.rename(preservedPreviewDir, Catalog::previewDirFor(outputFolder)))
		{
			QMessageBox::critical(dialogParent, QObject::tr("Error"),
				QObject::tr("Failed to carry the existing preview into the new frame folder.\n\nPreserved folder:\n%1\n\nNew folder:\n%2")
					.arg(preservedFolder).arg(outputFolder));
			return Outcome::Failed;
		}
	}
	else
	{
		const VideoPreviews::PreviewResult result =
			VideoPreviews::generate(videoFilePath, Catalog::previewDirFor(outputFolder), previewFrameCount);
		catalog.setDurationMs(id, result.durationMs);
	}

	rollback.dismiss();
	catalog.markSplitComplete(id);

	if (hadExistingFolder && !deleteFolderRecursivelyIfPresent(preservedFolder))
	{
		QMessageBox::warning(dialogParent, QObject::tr("Cleanup incomplete"),
			QObject::tr("The new frames are ready, but the previous frame folder could not be completely removed:\n%1")
				.arg(preservedFolder));
	}
	return Outcome::Done;
}

// The video folder of a tracked video; empty, with an assertion, otherwise.
QString trackedVideoFolder(const Catalog& catalog, MediaItemId id)
{
	assert_and_return_r(catalog.containsMediaItem(id), {});
	assert_and_return_r(catalog.mediaType(id) == Catalog::MediaType::Video, {});
	const QString folder = catalog.folderForMediaItem(id);
	assert_r(!folder.isEmpty());  // QDir("") addresses the working directory
	return folder;
}

// Generates the previews of ids[i] for each i in indices from their source videos, recording each result in outcomes[i].
// onGenerated runs for each success. A video whose source is missing fails without a job.
void generatePreviewsFromSources(Catalog& catalog, const std::vector<MediaItemId>& ids, const std::vector<size_t>& indices,
	int previewFrameCount, const QString& title, QWidget* dialogParent, std::vector<FrameExtraction::Outcome>& outcomes,
	const std::function<void(MediaItemId)>& onGenerated)
{
	using FrameExtraction::Outcome;

	std::vector<VideoPreviews::PreviewJob> jobs;
	std::vector<size_t> jobIndices;
	for (const size_t i : indices)
	{
		const QString source = catalog.sourcePathForMediaItem(ids[i]);
		if (!QFile::exists(source))
		{
			outcomes[i] = Outcome::Failed;
			continue;
		}
		jobs.push_back({ source, Catalog::previewDirFor(catalog.folderForMediaItem(ids[i])) });
		jobIndices.push_back(i);
	}

	const std::vector<VideoPreviews::PreviewResult> results =
		FrameExtraction::generatePreviewFramesInteractively(jobs, previewFrameCount, title, dialogParent);

	// Opened only after the runner: a BatchScope must not span its event loop.
	Catalog::BatchScope batch(catalog);
	for (size_t k = 0; k < results.size(); ++k)
	{
		const size_t i = jobIndices[k];
		catalog.setDurationMs(ids[i], results[k].durationMs);
		if (results[k].ok())
		{
			onGenerated(ids[i]);
			outcomes[i] = Outcome::Done;
		}
		else
			outcomes[i] = results[k].status == VideoPreviews::PreviewResult::Status::Cancelled ? Outcome::Cancelled : Outcome::Failed;
	}
}

} // namespace

std::vector<FrameExtraction::Outcome> FrameExtraction::reextractVideoFrames(Catalog& catalog, const std::vector<MediaItemId>& ids,
	PreviewHandling previewHandling, int previewFrameCount, QWidget* dialogParent)
{
	if (ids.empty())
		return {};

	constexpr int stepsPerVideo = 100;
	QProgressDialog progress(QString{}, QObject::tr("Cancel"), 0, static_cast<int>(ids.size()) * stepsPerVideo, dialogParent);
	progress.setWindowTitle(QObject::tr("Extracting frames"));
	progress.setModal(true);
	progress.setMinimumDuration(0);
	progress.setAutoClose(false);
	progress.setAutoReset(false);

	std::atomic<bool> cancelled = false;
	QObject::connect(&progress, &QProgressDialog::canceled, &progress, [&cancelled] { cancelled = true; });
	progress.show();

	// One change notification, at the end: each one makes the media grid rebuild itself in the next processEvents().
	// Not a BatchScope: every finished video is saved at once, so a crash keeps it.
	Catalog::ChangeBatchScope catalogChanges(catalog);
	std::vector<Outcome> outcomes(ids.size(), Outcome::Cancelled);
	for (size_t i = 0; i < ids.size() && !cancelled; ++i)
	{
		const int videoStart = static_cast<int>(i) * stepsPerVideo;
		progress.setLabelText(QObject::tr("Extracting frames of video %1 of %2:\n%3").arg(i + 1).arg(ids.size()).arg(catalog.displayName(ids[i])));
		progress.setValue(videoStart);
		QApplication::processEvents();

		outcomes[i] = reextractOneVideo(catalog, ids[i], previewHandling, previewFrameCount, cancelled,
			[&progress, videoStart](double fractionDone) {
				if (fractionDone >= 0)
					progress.setValue(videoStart + static_cast<int>(fractionDone * stepsPerVideo));
				// Explicit: a modal setValue processes events only when the value changes.
				QApplication::processEvents();
			}, &progress);
	}
	return outcomes;
}

std::vector<FrameExtraction::Outcome> FrameExtraction::regeneratePreviews(Catalog& catalog, const std::vector<MediaItemId>& ids,
	int previewFrameCount, QWidget* dialogParent)
{
	std::vector<Outcome> outcomes(ids.size(), Outcome::Failed);
	std::vector<size_t> needSource;
	{
		Catalog::BatchScope batch(catalog);
		for (size_t i = 0; i < ids.size(); ++i)
		{
			const QString folder = trackedVideoFolder(catalog, ids[i]);
			if (folder.isEmpty())
				continue;
			// Real frames are authoritative even if the stored split state disagrees.
			if (regeneratePreviewFromRealFrames(folder, previewFrameCount))
			{
				catalog.markSplitComplete(ids[i]);
				outcomes[i] = Outcome::Done;
			}
			else
				needSource.push_back(i);
		}
	}

	generatePreviewsFromSources(catalog, ids, needSource, previewFrameCount, QObject::tr("Regenerating previews"), dialogParent,
		outcomes, [](MediaItemId) {});
	return outcomes;
}

std::vector<FrameExtraction::Outcome> FrameExtraction::keepPreviewOnly(Catalog& catalog, const std::vector<MediaItemId>& ids,
	int previewFrameCount, QWidget* dialogParent)
{
	std::vector<Outcome> outcomes(ids.size(), Outcome::Failed);
	std::vector<size_t> needSource;
	{
		Catalog::BatchScope batch(catalog);
		for (size_t i = 0; i < ids.size(); ++i)
		{
			const QString folder = trackedVideoFolder(catalog, ids[i]);
			if (folder.isEmpty())
				continue;
			const bool hasRealFrames = !listFrameImageFiles(QDir(folder)).isEmpty();
			assert_r(!hasRealFrames);
			if (hasRealFrames)
				continue;

			if (listFrameImageFiles(QDir(Catalog::previewDirFor(folder))).isEmpty())
			{
				needSource.push_back(i);
				continue;
			}
			catalog.markPreviewOnly(ids[i]);
			outcomes[i] = Outcome::Done;
		}
	}

	generatePreviewsFromSources(catalog, ids, needSource, previewFrameCount, QObject::tr("Generating previews"), dialogParent,
		outcomes, [&catalog](MediaItemId id) { catalog.markPreviewOnly(id); });
	return outcomes;
}

bool FrameExtraction::reextractAllVideoFramesInteractive(
	Catalog& catalog, int previewFrameCount, QWidget* dialogParent)
{
	if (QMessageBox::question(dialogParent, QObject::tr("Re-extract frames of all videos"),
			QObject::tr("This will extract every frame of every video whose source is still available - including videos that "
				"so far have only a preview - replacing their frame folders and previews.\n\n"
				"This applies to all videos in the library.\n\nContinue?"),
			QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
		return false;

	std::vector<MediaItemId> toReextract;
	for (const auto& [id, entry] : catalog.mediaItems().asKeyValueRange())
	{
		if (entry.type == Catalog::MediaType::Video && !entry.sourcePath.isEmpty() && QFile::exists(entry.sourcePath))
			toReextract.push_back(id);
	}

	if (toReextract.empty())
	{
		QMessageBox::information(dialogParent, QObject::tr("Re-extract frames of all videos"),
			QObject::tr("No videos with an available source were found."));
		return false;
	}

	std::ranges::sort(toReextract, [&catalog](MediaItemId a, MediaItemId b) {
		return NaturalSort::lessCaseInsensitive(catalog.displayName(a), catalog.displayName(b));
	});

	static_cast<void>(reextractVideoFrames(catalog, toReextract, PreviewHandling::Regenerate, previewFrameCount, dialogParent));
	return true;
}

std::vector<VideoPreviews::PreviewResult> FrameExtraction::generatePreviewFramesInteractively(
	const std::vector<VideoPreviews::PreviewJob>& jobs, int frameCount, const QString& title, QWidget* parent)
{
	if (jobs.empty())
		return {};

	const int total = static_cast<int>(jobs.size());
	QProgressDialog progress(QObject::tr("Generating preview %1/%2...").arg(0).arg(total), QObject::tr("Cancel"), 0, total, parent);
	progress.setWindowTitle(title);
	progress.setModal(true);
	progress.setMinimumDuration(0);
	// The last job accepts the dialog; Cancel, Esc and closing hide it regardless
	progress.setAutoClose(false);
	progress.setAutoReset(false);

	std::atomic<bool> cancelled = false;
	QObject::connect(&progress, &QProgressDialog::canceled, &progress, [&cancelled] { cancelled = true; });

	// Each job writes its own result; all are read after allJobsDone
	std::vector<VideoPreviews::PreviewResult> results(jobs.size(), { .status = VideoPreviews::PreviewResult::Status::Failed });
	std::atomic<int> jobsDone = 0;
	std::latch allJobsDone{ total };
	for (size_t i = 0; i < jobs.size(); ++i)
	{
		VideoPreviews::generateAsync(jobs[i].videoFilePath, jobs[i].destinationFolder, frameCount, [&cancelled] { return cancelled.load(); },
			[&, i](VideoPreviews::PreviewResult result) {
				results[i] = result;
				const int done = ++jobsDone;
				// Delivered only while exec() runs: progress discards the pending ones when destroyed
				QMetaObject::invokeMethod(&progress, [&progress, &cancelled, done, total] {
					// setValue would show the dialog again once Cancel has reset it
					if (cancelled)
						return;
					progress.setValue(done);
					progress.setLabelText(QObject::tr("Generating preview %1/%2...").arg(done).arg(total));
					if (done == total)
						progress.accept();
				}, Qt::QueuedConnection);
				allJobsDone.count_down();
			});
	}

	progress.exec();

	// Jobs not read yet return at once; decoding ones stop at their next cancellation check
	cancelled = true;
	allJobsDone.wait();
	return results;
}
