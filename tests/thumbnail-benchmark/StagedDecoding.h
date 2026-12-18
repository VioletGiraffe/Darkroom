#pragma once

#include "VideoDecoding/VideoDecoding.h"

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <cstddef>
#include <span>
#include <vector>

// The libav-staged method: each video's packets read on an I/O thread (VideoDecoding::readPackets), then decoded without touching the file on a GPU
// thread (hardware decoders) or a CPU thread (software decoders), as a dispatcher of the two stages would run them in Darkroom.

// One video's frames to decode
struct StagedRequest
{
	QString path;
	VideoDecoding::FramePosition position = VideoDecoding::FramePosition::KeyframeAtOrBefore;
	std::vector<VideoDecoding::FractionOfDuration> times;
	QSize box;
	bool softwareOnly = false; // the caller's probe found interlaced H.264: see VideoDecoding::decodingFor
};

struct StagedResult
{
	std::vector<VideoDecoding::DecodedFrame> frames; // every frame on success, else empty
	VideoDecoding::DecodedFrame failure;            // empty error on success
	double readMs = 0;   // readPackets and decoderRoute: the first may create the hardware device
	double waitMs = 0;   // in the decode queues until a decoder took the bundle, both waits when it moved on from the hardware
	double decodeMs = 0; // every decodePackets call
	double totalMs = 0;  // from the read's start to the decode's end
};

struct StagedThreads
{
	int io = 1;
	int gpu = 2; // the hardware slots: a GPU thread stands for one
	int cpu = 1;
	size_t maxWaitingBundles = 1; // an I/O thread starts a read only while fewer bundles than this are being read or wait for a decoder
};

// Every request, on threads made for the call; the results in the requests' order.
// Queues (see VideoDecoding::DecoderRoute): hardware-only and prefers-hardware bundles go to the GPU threads, software-only ones to the CPU threads,
// the rest to whichever takes them first; each kind takes its own queue's bundles first. A bundle the hardware fails on moves to the front of the
// software queue, its frames decoded so far kept, unless it is hardware-only.
// Requires at least one thread of each kind and a positive maxWaitingBundles.
[[nodiscard]] std::vector<StagedResult> decodeStaged(std::span<const StagedRequest> requests, const StagedThreads& threads);

// One request on the calling thread: the read, then the hardware unless the route is software-only, then the software for the frames left unless
// the route is hardware-only
[[nodiscard]] StagedResult decodeStagedSerially(const StagedRequest& request);
