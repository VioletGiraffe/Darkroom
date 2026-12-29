#pragma once

#include "VideoDecoding/VideoDecoding.h"

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <functional>
#include <optional>
#include <vector>

// Decodes videos' frames in two stages: each video's packets read on IoThreadPool (readPackets), then decoded without touching the file on one of the
// GPU threads (hardware decoders) or in a task on cpuThreadPool() (software decoders), as its route allows (see DecoderRoute).
// Process-wide; the first dispatch starts the GPU threads.
namespace VideoDecoding {

// One video's frames to decode
struct FrameRequest
{
	QString path;
	FramePosition position = FramePosition::KeyframeAtOrBefore;
	std::vector<FractionOfDuration> times; // First takes a single time
	QSize box;
	std::function<bool()> isCancelled; // optional; as decodeFrame's, and also before the read
	bool yieldsToOperations = false; // reads within a FileReads::Read: the request ends as Cancelled when an operation reserves the file before the read ends
	bool ahead = false; // queued ahead of the requests not read yet: for a retry of a request that already waited its turn
};

struct RequestedFrames
{
	std::vector<DecodedFrame> frames; // every frame on success, else empty
	DecodedFrame failure;             // empty error on success
	VideoProperties properties;       // from the read, also when no frame decodes; on success, completed from the first frame. Empty when the read failed.
	// For benchmarks
	double readMs = 0;   // readPackets and decoderRoute: the process's first decoderRoute may create the hardware device
	double waitMs = 0;   // in the decode queues until a decoder took the bundle, both waits when it moved on from the hardware
	double decodeMs = 0; // every decodePackets call
	double totalMs = 0;  // from the read's start to the decode's end
	std::optional<DecoderRoute> route; // the read's; empty when the read failed
};

// Queues the request and returns at once; onDone runs once, with the result.
// The reads start in the order requested, requests marked ahead first (the latest first), while fewer bundles than there are decoders (GPU threads and
// CPU tasks) are being read or wait for one. A request cancelled before its read starts completes as Cancelled without one.
// Queues: hardware-only and prefers-hardware bundles wait for a GPU thread, software-only ones for a CPU task, the rest for whichever takes them first;
// each kind takes its own queue's bundles first. A bundle the hardware fails on moves to the front of the software queue, its frames decoded so far kept,
// unless it is hardware-only.
// onDone runs on the thread that finished the request, an I/O, GPU or CPU pool thread, and must return quickly: a decoder or a reader waits for it.
// A request cancelled before its read completes on the thread that finds it cancelled, which may be one dispatching a decode, this call included.
// A request dropped by finishDispatcher completes as Cancelled on the thread that dropped it.
void dispatchDecode(FrameRequest request, std::function<void(RequestedFrames)> onDone);

// dispatchDecode, waiting for the result.
// Never call it on an IoThreadPool or cpuThreadPool() thread: the stages it waits for may need that very thread.
[[nodiscard]] RequestedFrames dispatchDecodeAndWait(FrameRequest request);

// For benchmarks: 2 GPU threads and cpuThreadPool()'s worker count of CPU tasks by default. Must precede the first dispatch.
void setDispatcherLimits(int gpuThreads, int cpuTasks);

// Cancels the requests not finished, and ends the GPU threads once their decodes stop. Later dispatches complete as Cancelled at once.
// CPU decodes already running still finish, and call onDone, until cpuThreadPool().finishAllThreads().
// Must precede IoThreadPool::finishAllThreads and cpuThreadPool().finishAllThreads(), which drop the stages' queued tasks.
void finishDispatcher();

} // namespace VideoDecoding
