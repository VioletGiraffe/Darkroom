#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

struct RawRenderOptions
{
	QStringList paths; // camera raws, and folders of them
	QString outFolder;
	int passes = 0;
	bool pinned = true; // to the performance cores of a hybrid CPU, with LibRaw's OpenMP threads set to their count
};

// Times rendering camera raws at half and full size, each two ways: LibRaw's own stages, as docs/image-decode-performance.md
// tabulates them, and the image viewer's whole decode. Returns the process's exit code.
[[nodiscard]] int runRawRenderBenchmark(const RawRenderOptions& options);
