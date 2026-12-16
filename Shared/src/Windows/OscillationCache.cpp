#include "Windows/OscillationCache.h"
#include "Core/CpuThreadPool.h"
#include "ImageEncoding/ImageEncoding.h"

#include "assert/advanced_assert.h"
#include "threading/thread_helpers.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <future>

namespace {

// A YuvFrame's planes copied out of the decoder's buffers, which the next frame overwrites
struct OwnedYuvFrame
{
	explicit OwnedYuvFrame(const VideoDecoding::YuvFrame& frame) : size{ frame.size }
	{
		const size_t lumaBytes = static_cast<size_t>(size.width()) * size.height();
		bytes.resize(lumaBytes + lumaBytes / 2);
		uint8_t* destination = bytes.data();
		for (int plane = 0; plane < 3; ++plane)
		{
			const int width = plane == 0 ? size.width() : size.width() / 2;
			const int height = plane == 0 ? size.height() : size.height() / 2;
			for (int row = 0; row < height; ++row, destination += width)
				std::memcpy(destination, frame.planes[plane] + static_cast<ptrdiff_t>(row) * frame.strides[plane], static_cast<size_t>(width));
		}
	}

	[[nodiscard]] VideoDecoding::YuvFrame view() const
	{
		const size_t lumaBytes = static_cast<size_t>(size.width()) * size.height();
		const uint8_t* const cb = bytes.data() + lumaBytes;
		return { .planes{ bytes.data(), cb, cb + lumaBytes / 4 }, .strides{ size.width(), size.width() / 2, size.width() / 2 }, .size = size };
	}

	std::vector<uint8_t> bytes;
	QSize size;
};

} // namespace

std::expected<OscillationCache, QString> prepareOscillationCache(const QString& videoPath, const OscillationRequest& request,
	OscillationJpegSettings jpeg, VideoDecoding::Decoding decoding, const std::function<bool()>& isCancelled)
{
	const int frameCount = request.expectedFrameCount();
	assert_and_return_r(frameCount > 0, std::unexpected{ QStringLiteral("invalid request") });
	// By distinct frame, in order: at most one per grid point, so the tasks never see the vector grow
	std::vector<QByteArray> encoded(static_cast<size_t>(frameCount));
	std::vector<int> repeats;
	repeats.reserve(encoded.size());
	std::atomic<bool> encodingFailed{ false };

	// Bounds the frame copies waiting for a CPU thread when the decode outpaces the encoding
	const size_t maxFramesInFlight = 2 * static_cast<size_t>(CpuCount::get().logicalProcessorCount());
	std::deque<std::future<void>> framesInFlight;
	const auto waitForEncoding = [&](size_t framesLeft) {
		while (framesInFlight.size() > framesLeft)
		{
			framesInFlight.front().wait();
			framesInFlight.pop_front();
		}
	};

	const auto encodeFrame = [&](const VideoDecoding::YuvFrame& frame, int frameRepeats) {
		const size_t index = repeats.size();
		repeats.push_back(frameRepeats);
		framesInFlight.push_back(cpuThreadPool().enqueueWithFuture([&encoded, &encodingFailed, index, jpeg, owned = OwnedYuvFrame{ frame }] {
			const VideoDecoding::YuvFrame view = owned.view();
			encoded[index] = ImageEncoding::encodeYuv420Jpeg(view.planes, view.strides, view.size, jpeg.quality, jpeg.optimizeHuffman);
			if (encoded[index].isEmpty())
				encodingFailed = true;
		}));
		waitForEncoding(maxFramesInFlight);
		return !encodingFailed;
	};
	const VideoDecoding::FrameSequence sequence = VideoDecoding::decodeFrames(videoPath, static_cast<double>(request.startMs) / 1000, request.frameRate,
		frameCount, request.frameSize, decoding, encodeFrame, isCancelled);
	waitForEncoding(0);

	if (encodingFailed)
		return std::unexpected{ QStringLiteral("JPEG encoding failed") };
	if (!sequence.error.isEmpty())
		return std::unexpected{ sequence.error };

	OscillationCache cache{ .rotation = sequence.rotation, .matrix = sequence.matrix, .fullRange = sequence.fullRange, .decoder = sequence.decoder };
	cache.storedSize = sequence.rotation % 180 != 0 ? request.frameSize.transposed() : request.frameSize;
	cache.frames.reserve(static_cast<size_t>(frameCount));
	for (size_t i = 0; i < repeats.size(); ++i)
		cache.frames.insert(cache.frames.end(), static_cast<size_t>(repeats[i]), encoded[i]);
	return cache;
}
