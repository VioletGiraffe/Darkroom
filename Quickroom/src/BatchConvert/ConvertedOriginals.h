#pragma once

#include "BatchConvert/BatchConvertJob.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <vector>

namespace BatchConvert {

struct KeptOriginal
{
	QString path;
	QString reason; // a clause for the user
};

// The originals of the outputs written without a problem, less those replaced by their own output
struct ConvertedOriginals
{
	QStringList deletable;
	// Deleting these could lose an image. Two paths can lead to one file, such as through a mapped drive, and files change during a long job.
	std::vector<KeptOriginal> kept;
};

// Requires the results of a finished job: compares them with the outputs and originals on disk.
[[nodiscard]] ConvertedOriginals findConvertedOriginals(const std::vector<TargetResult>& results);

} // namespace BatchConvert
