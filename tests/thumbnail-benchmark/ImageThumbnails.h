#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

struct ImageBenchmarkOptions
{
	QStringList paths; // image files, and folders of them
	QString outFolder;
	int size = 0; // the thumbnail box's side, in pixels
	int passes = 0;
	bool cold = false; // requires a successful enableSystemFileCachePurge
	int threadCount = 0; // positive: the timed passes run only the read, from this many threads
	int decodeThreadCount = 0; // positive: the timed passes run only the decode of files read into memory beforehand, from this many threads
	bool whole = false; // decode() in place of decodeForBox(): no DCT-reduced decoding
	bool saveThumbnails = false; // the first timed pass's thumbnails written to <outFolder>/thumbnails after the timed passes
	bool pinned = true; // to the performance cores of a hybrid CPU
};

// Times making image thumbnails as Quickroom's tiles make them, stage by stage. Returns the process's exit code.
[[nodiscard]] int runImageBenchmark(const ImageBenchmarkOptions& options);
