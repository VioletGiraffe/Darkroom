#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <optional>

namespace thin_io {
struct directory_entry;
struct entry_status;
}

[[nodiscard]] bool isSupportedVideoFile(const QString& filePath);
[[nodiscard]] bool isSupportedImageFile(const QString& filePath);
// Space-separated globs of the same suffixes, for a file dialog name filter.
[[nodiscard]] QString supportedVideoFileGlobs();
[[nodiscard]] QString supportedImageFileGlobs();
[[nodiscard]] bool isSupportedMediaFile(const QString& filePath);
// "*.a *.b" for the suffixes a and b
[[nodiscard]] QString suffixesToGlobs(const QStringList& suffixes);

enum class EntryKind { Folder, Image, Video };

// A folder or a supported media file in a listing, as Quickroom's folder view shows it
struct ListedMediaEntry
{
	QString name;
	EntryKind kind = EntryKind::Folder;
	const thin_io::entry_status* status = nullptr; // never null: the link's target for a link; valid while the listed entry exists
	bool isLink = false;
};

// nullopt for what Quickroom's folder view leaves out: hidden entries, links without a target, special files and unsupported files.
// Cloud files whose contents are not local are kept: status tells them apart.
[[nodiscard]] std::optional<ListedMediaEntry> classifyListedEntry(const thin_io::directory_entry& listed);
