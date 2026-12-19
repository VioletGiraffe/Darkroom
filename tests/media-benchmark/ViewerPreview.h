#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

struct ViewerPreviewOptions
{
	QStringList paths; // JPEG files, and folders of them
	QString outFolder;
	int passes = 0;
	bool cold = false;  // each file read from the disk, not the file cache; requires a successful enableSystemFileCachePurge
	bool pinned = true; // to the performance cores of a hybrid CPU
};

// Times the image viewer's DCT-reduced JPEG preview against the full decode it stands in for, alone and running at once as
// StagedImageLoad runs them. Returns the process's exit code.
[[nodiscard]] int runViewerPreviewBenchmark(const ViewerPreviewOptions& options);
