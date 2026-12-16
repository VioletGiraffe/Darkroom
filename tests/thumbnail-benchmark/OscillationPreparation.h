#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

struct OscillationPreparationOptions
{
	QStringList paths; // videos, and folders of them
	QString outFolder;
	QString ffmpeg;    // the ffmpeg executable
	int passes = 0;
	double seconds = 0; // the interval's length
	bool pinned = true; // to the performance cores of a hybrid CPU
};

// Times preparing oscillating playback's frame cache, as the video player prepares it: per video, the interval of options.seconds from 10% of the
// duration, earlier when it would run past the end, or the whole video when it is shorter. Returns the process's exit code.
[[nodiscard]] int runOscillationPreparationBenchmark(const OscillationPreparationOptions& options);
