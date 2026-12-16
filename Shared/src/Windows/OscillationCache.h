#pragma once

#include "VideoDecoding/VideoDecoding.h"
#include "Windows/OscillationRequest.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <expected>
#include <functional>
#include <vector>

// Oscillating playback's frames as JPEGs of the video's own Y'CbCr samples: never converted to RGB, their matrix and range applied when shown
struct OscillationCache
{
	std::vector<QByteArray> frames; // one per grid point; a frame shown at several points shares one JPEG
	QSize storedSize;               // the frames' size, before turning upright
	int rotation = 0;               // clockwise degrees that turn them upright
	VideoDecoding::YuvMatrix matrix = VideoDecoding::YuvMatrix::Bt709;
	bool fullRange = false;
	QString decoder;
};

struct OscillationJpegSettings
{
	int quality = 0;
	bool optimizeHuffman = false;
};

// The request's frames, decoded in this process; each encoded as jpeg says on the CPU pool as it arrives.
// Fails with the decoders' errors, the scaler's or the encoder's, and once isCancelled returns true.
// Never called from a CPU pool task: it waits for the encodes queued there.
[[nodiscard]] std::expected<OscillationCache, QString> prepareOscillationCache(const QString& videoPath, const OscillationRequest& request,
	OscillationJpegSettings jpeg, VideoDecoding::Decoding decoding, const std::function<bool()>& isCancelled = {});
