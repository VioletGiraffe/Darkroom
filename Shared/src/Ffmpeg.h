#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <atomic>
#include <functional>

// UI- and catalog-free ffmpeg operations.
namespace Ffmpeg {

struct SplitOptions
{
	bool tiff        = false;  // TIFF (deflate, lossless) output vs JPEG
	int  jpegQuality = 80;     // 1 to 100, JPEG only (ignored for TIFF)
	int  frameStep   = 1;      // keep every frameStep-th frame (1 = every frame)
};

struct SplitResult
{
	enum class Status
	{
		Ok,
		SourceMissing,
		FolderCreateFailed,
		StartFailed,
		ExtractionFailed,
		NoFrames,
		Cancelled,
	};

	Status  status     = Status::Ok;
	int     frameCount = 0;   // valid on Ok
	int     exitCode   = 0;   // valid on ExtractionFailed
	QString errorOutput;      // stderr + stdout on ExtractionFailed
	[[nodiscard]] bool ok() const { return status == Status::Ok; }
};

// Full-resolution extraction, blocking the calling thread. onProgress runs on it about every 100 ms with the fraction
// done, negative while the duration is unknown. Failure and cancellation remove the entire partial output folder.
[[nodiscard]] SplitResult splitVideoIntoFrames(const QString& videoFilePath, const QString& outputFolder, const SplitOptions& options,
	const std::atomic<bool>& cancelled, const std::function<void(double fractionDone)>& onProgress);

} // namespace Ffmpeg
