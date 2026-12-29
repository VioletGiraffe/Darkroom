#include "FolderListing.h"
#include "MediaFiles.h"
#include "Utils.h"
#include "directory_watcher.hpp" // thin_io
#include "directoryscan/thinioqstring.h"
#include "qt_paths.hpp" // thin_io
#include "utils/naturalsorting/cnaturalsorterqcollator.h"

DISABLE_COMPILER_WARNINGS
#include <QDir>
#include <QStringView>
#include <QTimeZone>
RESTORE_COMPILER_WARNINGS

#include <utility>

namespace {

QDateTime toDateTime(const thin_io::timestamp& time)
{
	return QDateTime::fromMSecsSinceEpoch(time.seconds * 1000 + time.nanoseconds / 1'000'000, QTimeZone::UTC);
}

// Empty without a dot.
QStringView extension(const QString& name)
{
	const qsizetype dot = name.lastIndexOf(u'.');
	return dot < 0 ? QStringView{} : QStringView{ name }.sliced(dot + 1);
}

bool precedesAscending(const FolderEntry& a, const FolderEntry& b, const SortOrder& order)
{
	const bool aIsFolder = a.kind == EntryKind::Folder;
	if (aIsFolder != (b.kind == EntryKind::Folder))
		return aIsFolder;
	if (order.sortBy == SortBy::Date)
	{
		const auto date = order.dateKind == DateKind::Modified ? &FolderEntry::lastModified : &FolderEntry::created;
		if (a.*date != b.*date)
			return a.*date < b.*date;
	}
	if (order.sortBy == SortBy::Type && !aIsFolder)
	{
		if (const int byExtension = NaturalSort::compare(extension(a.name), extension(b.name), /* caseSensitive */ false); byExtension != 0)
			return byExtension < 0;
	}
	return NaturalSort::lessCaseInsensitive(a.name, b.name);
}

} // namespace

std::optional<std::vector<FolderEntry>> listFolder(const QString& folder)
{
	const auto listing = listDirectoryWithDetails(folder);
	if (!listing)
		return std::nullopt;

	const QDir dir(folder);
	std::vector<FolderEntry> entries;
	for (const thin_io::directory_entry& listed : *listing)
	{
		std::optional<ListedMediaEntry> entry = classifyListedEntry(listed);
		if (!entry)
			continue;

		const thin_io::entry_status& status = *entry->status;
		const QDateTime lastModified = toDateTime(status.times.last_write);
		// UTC like lastModified, so that comparisons need no time zone conversion
		const QDateTime created = earliestFileDate(entry->name, toDateTime(status.times.creation), lastModified).toUTC();
		QString path = dir.absoluteFilePath(entry->name);
		entries.push_back({
			.path = std::move(path),
			.name = std::move(entry->name),
			.kind = entry->kind,
			.size = static_cast<qint64>(status.logical_size.value_or(0)),
			.lastModified = lastModified,
			.created = created,
			.contentsNotLocal = status.attributes.contents_not_local,
		});
	}
	return entries;
}

bool isChangeToUnsupportedFile(const thin_io::watch_event& event)
{
	const auto isSupported = [](const thin_io::native_string& name) { return isSupportedMediaFile(thin_io::to_qstring(name)); };
	using enum thin_io::watch_event_kind;
	switch (event.kind)
	{
	case modified:
	case metadata_changed:
		// An entry of unknown kind counts as a file: Linux reports no kind for files.
		// A link's own change never shows: the listing follows links.
		// A subfolder's new date waits for the next refresh on a Windows filesystem without extended change information: Windows reports no kind there.
		return event.entry != thin_io::entry_kind::directory && !isSupported(event.path);
	case created:
	case removed:
	case renamed:
		// An entry of unknown kind may be a link to a folder.
		return event.entry == thin_io::entry_kind::regular_file && !isSupported(event.path) && !isSupported(event.old_path);
	default:
		return false;
	}
}

bool precedesInOrder(const FolderEntry& a, const FolderEntry& b, const SortOrder& order)
{
	return order.descending ? precedesAscending(b, a, order) : precedesAscending(a, b, order);
}
