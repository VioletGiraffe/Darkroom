#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
RESTORE_COMPILER_WARNINGS

// Windows only: elsewhere both fail.
// Empty when the process may now purge the file cache, else why not: it requires an elevated process.
[[nodiscard]] QString enableSystemFileCachePurge();

// Trims the file cache's working set, writes the modified pages out, then empties the standby list: the whole system's
// file cache, programs' files included.
// Empty on success, else the error.
[[nodiscard]] QString purgeSystemFileCache();
