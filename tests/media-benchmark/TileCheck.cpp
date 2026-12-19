#include "TileCheck.h"
#include "BenchmarkCommon.h"
#include "MediaFiles.h"
#include "UiComponents/VideoFrameSource.h"
#include "VideoDecoding/VideoDecoding.h"

#include "fs.hpp"        // thin_io
#include "qt_paths.hpp"  // thin_io
#include "utils/naturalsorting/cnaturalsorterqcollator.h"

DISABLE_COMPILER_WARNINGS
#include <QDir>
#include <QFileInfo>
#include <QSize>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <vector>

namespace {

// The videos in folder and its subfolders that Quickroom's folder view lists and its tiles grab: cloud files whose contents are not local get an icon
void collectVideos(const QString& folder, std::vector<QString>& videos, QStringList& unlisted, ProgressLine& progress)
{
	progress.show(QStringLiteral("Listing: %1 videos found, in %2").arg(videos.size()).arg(QDir::toNativeSeparators(folder)));
	const auto listing = thin_io::list_directory(thin_io::native_path(folder).data(), thin_io::listing_detail::full);
	if (!listing)
	{
		unlisted.push_back(folder);
		return;
	}

	const QDir dir{ folder };
	for (const thin_io::directory_entry& listed : *listing)
	{
		const std::optional<ListedMediaEntry> entry = classifyListedEntry(listed);
		if (!entry)
			continue;
		// A linked folder can lead back to an ancestor
		if (entry->kind == EntryKind::Folder && !entry->isLink)
			collectVideos(dir.absoluteFilePath(entry->name), videos, unlisted, progress);
		else if (entry->kind == EntryKind::Video && !entry->status->attributes.contents_not_local)
			videos.push_back(dir.absoluteFilePath(entry->name));
	}
}

} // namespace

int runTileCheck(const TileCheckOptions& options)
{
	if (const QString reason = VideoDecoding::unavailableReason(); !reason.isEmpty())
	{
		fprintf(stderr, "%s\n", qUtf8Printable(reason));
		return EXIT_FAILURE;
	}
	QDir out{ options.outFolder };
	if (!options.outFolder.isEmpty() && !out.mkpath("."))
	{
		fprintf(stderr, "Cannot create %s\n", qUtf8Printable(out.path()));
		return EXIT_FAILURE;
	}

	ProgressLine progress;
	std::vector<QString> videos;
	QStringList unlisted;
	for (const QString& path : options.paths)
	{
		const QFileInfo info{ path };
		if (info.isDir())
			collectVideos(info.absoluteFilePath(), videos, unlisted, progress);
		else if (info.isFile() && isSupportedVideoFile(path))
			videos.push_back(info.absoluteFilePath());
		else if (!info.exists())
			unlisted.push_back(path);
	}
	std::ranges::sort(videos, [](const QString& a, const QString& b) { return NaturalSort::lessCaseInsensitive(a, b); });
	progress.clear();
	printf("Found %zu videos\n", videos.size());
	fflush(stdout);

	QString report;
	const auto addToReport = [&](const QString& text) {
		progress.clear();
		printf("%s", qUtf8Printable(text));
		fflush(stdout);
		report += text;
	};
	for (const QString& folder : unlisted)
		addToReport(QStringLiteral("Not listed: %1\n").arg(QDir::toNativeSeparators(folder)));

	size_t noFrame = 0, firstFrame = 0;
	const QSize box{ options.size, options.size };
	for (size_t i = 0; i < videos.size(); ++i)
	{
		const QString path = QDir::toNativeSeparators(videos[i]);
		progress.show(QStringLiteral("Checking file %1/%2: %3").arg(i + 1).arg(videos.size()).arg(QFileInfo{ videos[i] }.fileName()));
		const VideoFrameSource::TileFrame tile = VideoFrameSource::decodeTileFrame(videos[i], box, {});
		if (tile.frame.image.isNull())
		{
			++noFrame;
			const QString decoders = tile.frame.decoder.isEmpty() ? QString{} : QStringLiteral("  decoders tried: %1\n").arg(tile.frame.decoder);
			addToReport(QStringLiteral("No frame: %1\n%2  %3\n").arg(path, decoders, tile.frame.error));
		}
		else if (tile.firstFrame)
		{
			++firstFrame;
			addToReport(QStringLiteral("First frame, no duration: %1\n").arg(path));
		}
	}
	progress.clear();

	const QString counts = QStringLiteral("%1 videos: %2 with no frame, %3 showing the first frame for want of a duration, %4 folders or paths not listed\n")
		.arg(videos.size()).arg(noFrame).arg(firstFrame).arg(unlisted.size());
	addToReport((report.isEmpty() ? QString{} : QStringLiteral("\n")) + counts);
	if (!options.outFolder.isEmpty())
		writeTextFile(out.filePath("failures.txt"), report);
	return noFrame == 0 && unlisted.empty() ? EXIT_SUCCESS : EXIT_FAILURE;
}
