#pragma once

#include "VideoDecoding/VideoDecoding.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <atomic>
#include <functional>
#include <optional>

// A video's frames written as image files, decoded in this process (VideoDecoding). UI- and catalog-free.
namespace VideoSplitting {

struct SplitOptions
{
	bool tiff        = false;  // TIFF (LZW, lossless) output vs JPEG
	int  jpegQuality = 80;     // 1 to 100, JPEG only (ignored for TIFF)
	int  frameStep   = 1;      // keep every frameStep-th frame (1 = every frame)
	std::optional<VideoDecoding::TimeRange> range; // the whole video without one
};

struct SplitResult
{
	enum class Status
	{
		Ok,
		SourceMissing,
		FolderCreateFailed,
		DecodeFailed,
		WriteFailed, // converting, encoding or writing a frame
		Cancelled,
	};

	Status  status     = Status::Ok;
	int     frameCount = 0;   // valid on Ok
	QString error;            // on DecodeFailed and WriteFailed
	[[nodiscard]] bool ok() const { return status == Status::Ok; }
};

// The frames VideoDecoding::decodeEveryNthFrame gives for options.frameStep and options.range, at their display size and upright, written into outputFolder as
// 0001_<video's base name>.jpg (.tif for TIFF), 0002_..., and so on.
// Blocks the calling thread; onProgress runs on it about every 100 ms with the fraction done, negative while the duration is unknown.
// Failure and cancellation remove the entire output folder, also one that existed before the call.
// Holds a FileReads::Reservation on the folder until it returns: the calling thread must hold no FileReads::Read.
[[nodiscard]] SplitResult splitVideoIntoFrames(const QString& videoFilePath, const QString& outputFolder, const SplitOptions& options,
	const std::atomic<bool>& cancelled, const std::function<void(double fractionDone)>& onProgress);

} // namespace VideoSplitting
