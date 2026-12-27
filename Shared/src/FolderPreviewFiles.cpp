#include "FolderPreviewFiles.h"
#include "Core/FileReads.h"
#include "compiler/compiler_warnings_control.h"
#include "directoryscan/thinioqstring.h"
#include "utils/naturalsorting/cnaturalsorterqcollator.h"

DISABLE_COMPILER_WARNINGS
#include <QDir>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <functional>
#include <utility>

static constexpr size_t MAX_SUBFOLDERS_SEARCHED = 30;

namespace {

struct LocalEntries
{
	std::vector<FolderPreviewFile> files;
	std::vector<QString> subfolders;
};

// Keeps the first maxCount in name order, sorted.
template <typename T, typename PathOf>
void keepFirstInNameOrder(std::vector<T>& entries, size_t maxCount, PathOf pathOf)
{
	const size_t count = std::min(entries.size(), maxCount);
	// All entries share a folder, so paths compare as names do
	std::ranges::partial_sort(entries, entries.begin() + static_cast<ptrdiff_t>(count), &NaturalSort::lessCaseInsensitive, pathOf);
	entries.resize(count);
}

// nullopt when an operation has reserved the folder.
std::optional<LocalEntries> listLocalEntries(const QString& folder, size_t maxFiles, size_t maxSubfolders, const QSet<QString>& excludedPaths)
{
	const auto folderRead = FileReads::tryBegin(folder);
	if (!folderRead)
		return std::nullopt;
	const auto listing = listDirectoryWithDetails(folder);
	if (!listing)
		return LocalEntries{};

	const QDir dir{ folder };
	LocalEntries entries;
	for (const thin_io::directory_entry& listed : *listing)
	{
		const std::optional<ListedMediaEntry> entry = classifyListedEntry(listed);
		if (!entry || entry->status->attributes.contents_not_local)
			continue;

		QString path = dir.absoluteFilePath(entry->name);
		if (entry->kind == EntryKind::Folder)
			entries.subfolders.push_back(std::move(path));
		else if (!excludedPaths.contains(path))
			entries.files.push_back({ .path = std::move(path), .kind = entry->kind });
	}
	keepFirstInNameOrder(entries.files, maxFiles, &FolderPreviewFile::path);
	keepFirstInNameOrder(entries.subfolders, maxSubfolders, std::identity{});
	return entries;
}

} // namespace

std::optional<std::vector<FolderPreviewFile>> pickFolderPreviewFiles(const QString& folder, size_t maxCount,
	const QSet<QString>& excludedPaths, const std::function<bool()>& isCancelled)
{
	std::optional<LocalEntries> own = listLocalEntries(folder, maxCount, MAX_SUBFOLDERS_SEARCHED, excludedPaths);
	if (!own)
		return std::nullopt;
	if (!own->files.empty())
		return std::move(own->files);

	std::vector<std::vector<FolderPreviewFile>> filesPerSubfolder;
	for (const QString& subfolder : own->subfolders)
	{
		if (filesPerSubfolder.size() == maxCount)
			break;
		if (isCancelled())
			return std::vector<FolderPreviewFile>{};
		std::optional<LocalEntries> nested = listLocalEntries(subfolder, maxCount, 0, excludedPaths);
		if (!nested)
			return std::nullopt;
		if (!nested->files.empty())
			filesPerSubfolder.push_back(std::move(nested->files));
	}

	std::vector<FolderPreviewFile> picked;
	for (size_t rank = 0; rank < maxCount; ++rank)
	{
		for (std::vector<FolderPreviewFile>& files : filesPerSubfolder)
		{
			if (rank < files.size() && picked.size() < maxCount)
				picked.push_back(std::move(files[rank]));
		}
	}
	return picked;
}
