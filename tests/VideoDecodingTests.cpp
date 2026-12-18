#include "VideoDecoding/DecodeDispatcher.h"
#include "VideoDecoding/VideoDecoding.h"

#include "3rdparty/catch2/catch.hpp"

#include <QImage>
#include <QSize>
#include <QString>

#include <cmath>
#include <latch>
#include <string>
#include <type_traits>
#include <vector>

using namespace VideoDecoding;

namespace {

// Made by tests/data/video/make_video_fixtures.ps1:
//   frames.mp4 - 30 frames at 10 fps, a keyframe every 10, B-frames; frame N is a flat gray of luma 16 + 7N
//   frames.mkv - the same stream in Matroska
//   audio-first.mkv - the same video 0.5 s after the start of an audio track
//   hevc-10bit.mp4, hevc-8bit.mp4 - 10 flat frames of 256x256 in HEVC at those bit depths
const QString VideosFolder = QStringLiteral(TEST_VIDEOS_DIR);
constexpr QSize Box{ 256, 256 };

void requireLibraries()
{
	INFO(unavailableReason().toStdString());
	REQUIRE(unavailableReason().isEmpty());
}

[[nodiscard]] DecodedFrame decode(const QString& fileName, FramePosition position, auto time)
{
	return decodeFrame(VideosFolder + '/' + fileName, position, time, Box, Decoding::Software);
}

// The fixture frame's N from its gray, flat across the frame: limited range maps luma 16 + 7N to 7N * 255 / 219
[[nodiscard]] int frameIndex(const DecodedFrame& frame)
{
	INFO(frame.error.toStdString());
	REQUIRE(!frame.image.isNull());
	const int gray = qGray(frame.image.pixel(frame.image.width() / 2, frame.image.height() / 2));
	return static_cast<int>(std::lround(gray * 219 / (7 * 255.0)));
}

} // namespace

TEST_CASE("VideoDecoding: an exact frame past the last one is the last frame", "[VideoDecoding]")
{
	requireLibraries();
	for (const char* fileName : { "frames.mp4", "frames.mkv" })
	{
		INFO(fileName);
		const DecodedFrame pastTheEnd = decode(fileName, FramePosition::Exact, SecondsIntoVideo{ 60.0 });
		CHECK(frameIndex(pastTheEnd) == 29);
		CHECK(pastTheEnd.timeS == Approx(2.9).margin(0.01));
		// The end of the duration: the last frame starts before it, and no frame follows
		CHECK(frameIndex(decode(fileName, FramePosition::Exact, FractionOfDuration{ 1.0 })) == 29);
	}
}

TEST_CASE("VideoDecoding: a time counts from the container's start", "[VideoDecoding]")
{
	requireLibraries();
	for (const char* fileName : { "frames.mp4", "frames.mkv" })
	{
		INFO(fileName);
		const DecodedFrame exact = decode(fileName, FramePosition::Exact, SecondsIntoVideo{ 1.55 });
		CHECK(frameIndex(exact) == 15);
		CHECK(exact.timeS == Approx(1.5).margin(0.01));
		CHECK(frameIndex(decode(fileName, FramePosition::Exact, SecondsIntoVideo{ 0.05 })) == 0);

		const DecodedFrame keyframe = decode(fileName, FramePosition::KeyframeAtOrBefore, SecondsIntoVideo{ 1.55 });
		CHECK(frameIndex(keyframe) == 10);
		CHECK(keyframe.timeS == Approx(1.0).margin(0.01));
		CHECK(frameIndex(decode(fileName, FramePosition::KeyframeAtOrBefore, SecondsIntoVideo{ 0.95 })) == 0);
	}

	// The video stream starts 0.5 s after the container: its frame N shows from 0.5 + N / 10 s
	const DecodedFrame exact = decode("audio-first.mkv", FramePosition::Exact, SecondsIntoVideo{ 1.75 });
	CHECK(frameIndex(exact) == 12);
	CHECK(exact.timeS == Approx(1.7).margin(0.01));
	CHECK(frameIndex(decode("audio-first.mkv", FramePosition::KeyframeAtOrBefore, SecondsIntoVideo{ 1.75 })) == 10);
}

// One decoder for every frame: the end first, which drains it, then times backwards and forwards
TEST_CASE("VideoDecoding: several exact frames from one open of the file", "[VideoDecoding]")
{
	requireLibraries();
	const FractionOfDuration times[]{ FractionOfDuration{ 1.0 }, FractionOfDuration{ 3.5 / 30 }, FractionOfDuration{ 27.5 / 30 }, FractionOfDuration{ 15.5 / 30 } };
	for (const char* fileName : { "frames.mp4", "frames.mkv" })
	{
		INFO(fileName);
		const auto frames = decodeExactFrames(VideosFolder + '/' + fileName, times, Box, Decoding::Software);
		INFO((frames ? std::string{} : frames.error().error.toStdString()));
		REQUIRE(frames.has_value());
		REQUIRE(frames->size() == 4);
		CHECK(frameIndex((*frames)[0]) == 29);
		CHECK(frameIndex((*frames)[1]) == 3);
		CHECK(frameIndex((*frames)[2]) == 27);
		CHECK(frameIndex((*frames)[3]) == 15);
		CHECK((*frames)[3].timeS == Approx(1.5).margin(0.01));
	}
}

// A dispatcher continues a bundle from its first frame not decoded yet when a decoder of the other kind failed
TEST_CASE("VideoDecoding: packets read once decode from a later frame", "[VideoDecoding]")
{
	requireLibraries();
	const FractionOfDuration times[]{ FractionOfDuration{ 3.5 / 30 }, FractionOfDuration{ 27.5 / 30 }, FractionOfDuration{ 15.5 / 30 } };
	for (const char* fileName : { "frames.mp4", "frames.mkv" })
	{
		INFO(fileName);
		const auto bundle = readPackets(VideosFolder + '/' + fileName, FramePosition::Exact, times, StreamInfo::SkippedWhenMp4HeaderSuffices);
		INFO((bundle ? std::string{} : bundle.error().error.toStdString()));
		REQUIRE(bundle.has_value());
		REQUIRE(bundle->frameCount() == 3);
		const DecodedPackets decoded = decodePackets(*bundle, 1, Box, DecoderKind::Software);
		INFO(decoded.failure.error.toStdString());
		REQUIRE(decoded.frames.size() == 2);
		CHECK(frameIndex(decoded.frames[0]) == 27);
		CHECK(frameIndex(decoded.frames[1]) == 15);
	}
}

// A fraction without the stream info leaves an MP4's pixel format unknown: the bit depth comes from the hvcC record.
// Seconds, and a fraction with the stream info, read it: the bit depth comes from the pixel format.
// Without a hardware device for HEVC, every one routes to software only.
TEST_CASE("VideoDecoding: 10-bit HEVC prefers the hardware and 8-bit HEVC of the same size does not", "[VideoDecoding]")
{
	requireLibraries();
	// Seconds take no streamInfo: they always read it
	const auto route = [](const char* fileName, auto time, [[maybe_unused]] StreamInfo streamInfo) {
		const decltype(time) start[]{ time };
		const QString path = VideosFolder + '/' + fileName;
		const auto bundle = [&] {
			if constexpr (std::is_same_v<decltype(time), FractionOfDuration>)
				return readPackets(path, FramePosition::KeyframeAtOrBefore, start, streamInfo);
			else
				return readPackets(path, FramePosition::KeyframeAtOrBefore, start);
		}();
		INFO(fileName << ": " << (bundle ? std::string{} : bundle.error().error.toStdString()));
		REQUIRE(bundle.has_value());
		return decoderRoute(*bundle);
	};
	const auto checkRoutes = [&](const char* timeKind, auto time, StreamInfo streamInfo) {
		INFO(timeKind);
		const DecoderRoute tenBit = route("hevc-10bit.mp4", time, streamInfo);
		const DecoderRoute eightBit = route("hevc-8bit.mp4", time, streamInfo);
		if (eightBit == DecoderRoute::SoftwareOnly)
			CHECK(tenBit == DecoderRoute::SoftwareOnly);
		else
		{
			CHECK(eightBit == DecoderRoute::Either);
			CHECK(tenBit == DecoderRoute::PrefersHardware);
		}
	};
	checkRoutes("fraction", FractionOfDuration{ 0.0 }, StreamInfo::SkippedWhenMp4HeaderSuffices);
	checkRoutes("fraction with the stream info", FractionOfDuration{ 0.0 }, StreamInfo::Read);
	checkRoutes("seconds", SecondsIntoVideo{ 0.0 }, StreamInfo::Read);
}

// An MP4's fractions skip avformat_find_stream_info, Matroska's do not: both must land on the same frames.
// Each time is mid-frame, (N + 0.5) / 10 s of the 3 s: a duration read slightly off still lands on frame N.
TEST_CASE("VideoDecoding: a fraction of the duration lands on the same frame with and without the MP4 header's shortcut", "[VideoDecoding]")
{
	requireLibraries();
	for (const char* fileName : { "frames.mp4", "frames.mkv" })
	{
		INFO(fileName);
		CHECK(frameIndex(decode(fileName, FramePosition::Exact, FractionOfDuration{ 3.5 / 30 })) == 3);
		CHECK(frameIndex(decode(fileName, FramePosition::Exact, FractionOfDuration{ 15.5 / 30 })) == 15);
		CHECK(frameIndex(decode(fileName, FramePosition::Exact, FractionOfDuration{ 27.5 / 30 })) == 27);
		CHECK(frameIndex(decode(fileName, FramePosition::KeyframeAtOrBefore, FractionOfDuration{ 15.5 / 30 })) == 10);
	}
}

namespace {

[[nodiscard]] FrameRequest dispatchRequest(const char* fileName, FramePosition position, std::vector<FractionOfDuration> times)
{
	return { .path = VideosFolder + '/' + fileName, .position = position, .times = std::move(times), .box = Box };
}

} // namespace

TEST_CASE("VideoDecoding: the dispatcher decodes the frames a direct decode does", "[VideoDecoding]")
{
	requireLibraries();
	for (const char* fileName : { "frames.mp4", "frames.mkv" })
	{
		INFO(fileName);
		const RequestedFrames exact =
			dispatchDecodeAndWait(dispatchRequest(fileName, FramePosition::Exact, { FractionOfDuration{ 3.5 / 30 }, FractionOfDuration{ 27.5 / 30 } }));
		INFO(exact.failure.error.toStdString());
		REQUIRE(exact.frames.size() == 2);
		CHECK(frameIndex(exact.frames[0]) == 3);
		CHECK(frameIndex(exact.frames[1]) == 27);
		CHECK(exact.durationS == Approx(3.0).margin(0.05));

		const RequestedFrames keyframe = dispatchDecodeAndWait(dispatchRequest(fileName, FramePosition::KeyframeAtOrBefore, { FractionOfDuration{ 15.5 / 30 } }));
		REQUIRE(keyframe.frames.size() == 1);
		CHECK(frameIndex(keyframe.frames[0]) == 10);
	}
	// Prefers the hardware where a device decodes HEVC, else software only
	const RequestedFrames tenBit = dispatchDecodeAndWait(dispatchRequest("hevc-10bit.mp4", FramePosition::First, { FractionOfDuration{ 0.0 } }));
	INFO(tenBit.failure.error.toStdString());
	REQUIRE(tenBit.frames.size() == 1);
	CHECK(!tenBit.frames[0].image.isNull());
}

// More requests than the dispatcher has decoders: the reads wait for room, and every request still completes
TEST_CASE("VideoDecoding: many dispatched decodes at once each complete with their own frame", "[VideoDecoding]")
{
	requireLibraries();
	constexpr int RequestCount = 64;
	std::vector<RequestedFrames> results(RequestCount);
	std::latch allDone{ RequestCount };
	for (int i = 0; i < RequestCount; ++i)
	{
		const int frame = i % 30;
		dispatchDecode(dispatchRequest(i % 2 ? "frames.mkv" : "frames.mp4", FramePosition::Exact, { FractionOfDuration{ (frame + 0.5) / 30 } }),
			[&results, &allDone, i](RequestedFrames decoded) {
				results[static_cast<size_t>(i)] = std::move(decoded);
				allDone.count_down();
			});
	}
	allDone.wait();
	for (int i = 0; i < RequestCount; ++i)
	{
		INFO(i << ": " << results[static_cast<size_t>(i)].failure.error.toStdString());
		REQUIRE(results[static_cast<size_t>(i)].frames.size() == 1);
		CHECK(frameIndex(results[static_cast<size_t>(i)].frames[0]) == i % 30);
	}
}

TEST_CASE("VideoDecoding: a cancelled dispatched decode completes as Cancelled and a missing file as a failure", "[VideoDecoding]")
{
	requireLibraries();
	FrameRequest cancelled = dispatchRequest("frames.mp4", FramePosition::Exact, { FractionOfDuration{ 0.5 } });
	cancelled.isCancelled = [] { return true; };
	const RequestedFrames cancelledResult = dispatchDecodeAndWait(std::move(cancelled));
	CHECK(cancelledResult.frames.empty());
	CHECK(cancelledResult.failure.failure == DecodeFailure::Cancelled);

	const RequestedFrames missing = dispatchDecodeAndWait(dispatchRequest("no such file.mp4", FramePosition::Exact, { FractionOfDuration{ 0.5 } }));
	CHECK(missing.frames.empty());
	CHECK(missing.failure.failure == DecodeFailure::Other);
	CHECK(!missing.failure.error.isEmpty());
}
