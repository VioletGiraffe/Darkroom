#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

struct TileCheckOptions
{
	QStringList paths; // videos, and folders searched recursively
	QString outFolder; // for failures.txt, a copy of the console's report; none when empty
	int size = 0; // the tile's box side, in pixels
};

// Grabs every video under the paths as Quickroom's video tiles grab it (VideoFrameSource::decodeTileFrame), one at a time.
// Skips the files Quickroom hides or shows without a frame: hidden files and cloud files whose contents are not local. Linked folders are not entered.
// Lists the files with no frame, and the files that show their first frame because they give no duration; files that decode are only counted.
// Returns the process's exit code: failure when a file has no frame or a path could not be listed.
[[nodiscard]] int runTileCheck(const TileCheckOptions& options);
