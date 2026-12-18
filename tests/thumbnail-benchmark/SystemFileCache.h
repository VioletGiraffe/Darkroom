#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <vector>

// The drive's own read cache, which no purge reaches, is evicted by reading this much of another file
inline constexpr int driveCacheEvictionMiB = 150;

// Windows and Linux only: elsewhere both fail.
// Empty when the process may now purge the file cache, else why not: Windows requires an elevated process.
// driveCacheEvictionFile must hold at least driveCacheEvictionMiB, on the drive the measured files are read from, and be none of them.
[[nodiscard]] QString enableSystemFileCachePurge(const QString& driveCacheEvictionFile);

// First reads driveCacheEvictionMiB of the eviction file from the drive, past the file cache, in 1 MiB chunks at random offsets. Then:
// Windows: trims the file cache's working set, writes the modified pages out, then empties the standby list: the whole
// system's file cache, programs' files included, whatever files says.
// Linux: writes the modified pages out, then drops the files' cached pages; the files' metadata stays cached. No root needed.
// Empty on success, else the error.
[[nodiscard]] QString purgeSystemFileCache(const std::vector<QString>& files);
