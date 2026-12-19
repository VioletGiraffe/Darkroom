#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <cstdint>
#include <functional>

// A video's preview: a few of its frames, decoded in this process (VideoDecoding) and saved as small JPEGs. UI- and catalog-free.
namespace VideoPreviews {

struct PreviewJob
{
	QString videoFilePath;
	QString destinationFolder;
};

struct PreviewResult
{
	enum class Status
	{
		Ok,
		Failed,
		Cancelled,
	};

	Status status = Status::Ok;
	int64_t durationMs = -1; // -1 when the duration was not read
	[[nodiscard]] bool ok() const { return status == Status::Ok; }
};

// Creates destinationFolder and writes frameCount frames into it, evenly spaced from 10% to 90% of the duration, as 0001.jpg, 0002.jpg and so on.
// The frames decode on VideoDecoding's dispatcher (DecodeDispatcher.h); the files are written on IoThreadPool. Thread-safe.
// Returns at once; onDone runs once with the result, on a dispatcher or IoThreadPool thread, or for a request cancelled before its read as
// dispatchDecode says, possibly within this call. A failure's reason goes to the log.
// Failure leaves the frames already written for the caller to remove.
// isCancelled, when given, is called before the read and while decoding.
void generateAsync(const QString& videoFilePath, const QString& destinationFolder, int frameCount, std::function<bool()> isCancelled,
	std::function<void(PreviewResult)> onDone);

// generateAsync, waiting for the result.
// Never call it on an IoThreadPool or cpuThreadPool() thread: the stages it waits for may need that very thread.
[[nodiscard]] PreviewResult generate(const QString& videoFilePath, const QString& destinationFolder, int frameCount,
	std::function<bool()> isCancelled = {});

} // namespace VideoPreviews
