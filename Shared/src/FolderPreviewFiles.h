#pragma once

#include "MediaFiles.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QSet>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <stddef.h>

#include <functional>
#include <optional>
#include <vector>

struct FolderPreviewFile
{
	QString path;
	EntryKind kind = EntryKind::Image; // Image or Video
};

// Up to maxCount images and videos that represent folder: its first ones in name order.
// Without any, those of its subfolders, not deeper: the first of each subfolder in name order, then the second of each, and so on.
// Only the first 30 subfolders are searched.
// Entries whose contents are not on this machine are skipped: reading them downloads them.
// Files at excludedPaths count as missing: with all of its own files excluded, a folder is represented by its subfolders' files.
// Empty when cancelled between two listings, or when folder cannot be listed.
// nullopt when an operation has reserved a folder to list, see FileReads.
[[nodiscard]] std::optional<std::vector<FolderPreviewFile>> pickFolderPreviewFiles(const QString& folder, size_t maxCount,
	const QSet<QString>& excludedPaths, const std::function<bool()>& isCancelled);
