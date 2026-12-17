#pragma once

#include "VideoDecoding/VideoDecoding.h"
#include "Windows/OscillationRequest.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QSize>
#include <QString>
#include <QVideoFrame>
RESTORE_COMPILER_WARNINGS

#include <cstddef>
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

// The player's. Optimized Huffman tables cost 12-14% of the preparation time for 2% of the size (docs/oscillation-cache-performance.md).
inline constexpr OscillationJpegSettings OscillationCacheJpeg{ .quality = 80, .optimizeHuffman = false };

struct OscillationCacheFailure
{
	VideoDecoding::DecodeFailure kind = VideoDecoding::DecodeFailure::Other;
	QString error;
};

// The request's frames, decoded in this process; each encoded as jpeg says on the CPU pool as it arrives.
// Fails with the decoders' errors, the scaler's or the encoder's, and as Cancelled once isCancelled returns true.
// Never called from a CPU pool task: it waits for the encodes queued there.
[[nodiscard]] std::expected<OscillationCache, OscillationCacheFailure> prepareOscillationCache(const QString& videoPath, const OscillationRequest& request,
	OscillationJpegSettings jpeg, VideoDecoding::Decoding decoding, const std::function<bool()>& isCancelled = {});

// The DCT scale for showing the cache's frames in a video area of uprightBox device pixels: see ImageDecoding::reducedDecodeScaleEighths
[[nodiscard]] int oscillationDecodeScaleEighths(const OscillationCache& cache, QSize uprightBox);
// The cache's frame at index as Y'CbCr 4:2:0 with the cache's matrix, range and rotation, for a QVideoSink; invalid when the JPEG does not decode.
// DCT-reduced to scaleEighths/8 of each side; an odd side gains a row or column that repeats the edge, see ImageDecoding::decodeYuv420Jpeg.
[[nodiscard]] QVideoFrame oscillationVideoFrame(const OscillationCache& cache, size_t index, int scaleEighths = 8);
