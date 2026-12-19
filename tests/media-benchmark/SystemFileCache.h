#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <vector>

// The drive's own read cache, which no purge reaches, is evicted by reading this much of another file
inline constexpr int driveCacheEvictionMiB = 150;

// Windows and Linux only: elsewhere this and purgeSystemFileCache fail.
// Empty when the process may now purge the file cache, else why not: Windows requires an elevated process.
// driveCacheEvictionFile must hold at least driveCacheEvictionMiB, on the drive the measured files are read from, and be none of them.
// remountCommand, the program and then its arguments, replaces the purge when not empty: it must remount the volume holding the measured files,
// which discards that volume's cache alone (scripts/cold_volume.ps1 -Remount). The volume must come back at the same path.
[[nodiscard]] QString enableSystemFileCachePurge(const QString& driveCacheEvictionFile, const QStringList& remountCommand);

// What purgeSystemFileCache does to the file cache, for a run's conditions: "the file cache purged" or "the files' volume remounted"
[[nodiscard]] QString fileCachePurgeDescription();

// First reads driveCacheEvictionMiB of the eviction file from the drive, past the file cache, in 1 MiB chunks at random offsets. Then runs the
// remount command when there is one, else:
// Windows: trims the file cache's working set, writes the modified pages out, then empties the standby list: the whole
// system's file cache, programs' files included, whatever files says. Suspected, unverified: on the system's drive, the system reading its own files
// back causes the multi-second read stalls measured on the 8500T.
// Linux: writes the modified pages out, then drops the files' cached pages; the files' metadata stays cached. No root needed.
// Empty on success, else the error.
[[nodiscard]] QString purgeSystemFileCache(const std::vector<QString>& files);
