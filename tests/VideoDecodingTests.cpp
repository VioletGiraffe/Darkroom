#include "VideoDecoding/DecodeDispatcher.h"
#include "VideoDecoding/VideoDecoding.h"
#include "VideoFixtures.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QImage>
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <atomic>
#include <latch>
#include <string>
#include <vector>

using namespace VideoDecoding;

namespace {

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

[[nodiscard]] int frameIndex(const DecodedFrame& frame)
{
	INFO(frame.error.toStdString());
	REQUIRE(!frame.image.isNull());
	return fixtureFrameIndex(frame.image);
}

struct SeriesFrame
{
	QImage image;
	double timeS;
};

// decodeEveryNthFrame's frames converted by RgbScaler, in software
[[nodiscard]] std::vector<SeriesFrame> decodeSeries(const char* fileName, int frameStep)
{
	std::vector<SeriesFrame> frames;
	RgbScaler scaler;
	const FrameSequence sequence = decodeEveryNthFrame(VideosFolder + '/' + fileName, frameStep, Decoding::Software, [&](UnscaledFrame frame, double timeS) {
		frames.push_back({ scaler.scale(frame), timeS });
		return true;
	});
	INFO(fileName << ": " << sequence.error.toStdString());
	REQUIRE(sequence.error.isEmpty());
	return frames;
}

// decoderRoute of the packets read for the keyframe at or before time: a fraction reads them without the stream info, seconds with it
template <typename Time>
[[nodiscard]] DecoderRoute routeAt(const char* fileName, Time time)
{
	const Time times[]{ time };
	const auto bundle = readPackets(VideosFolder + '/' + fileName, FramePosition::KeyframeAtOrBefore, times);
	INFO(fileName << ": " << (bundle ? std::string{} : bundle.error().error.toStdString()));
	REQUIRE(bundle.has_value());
	return decoderRoute(*bundle);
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
		const auto bundle = readPackets(VideosFolder + '/' + fileName, FramePosition::Exact, times);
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

// A fraction gets the bit depth from the codec's parser, seconds from avformat_find_stream_info.
// Without a hardware device for HEVC, every one routes to software only.
TEST_CASE("VideoDecoding: 10-bit HEVC prefers the hardware and 8-bit HEVC of the same size does not", "[VideoDecoding]")
{
	requireLibraries();
	const auto checkRoutes = [](const char* timeKind, auto time) {
		INFO(timeKind);
		const DecoderRoute tenBit = routeAt("hevc-10bit.mp4", time);
		const DecoderRoute eightBit = routeAt("hevc-8bit.mp4", time);
		if (eightBit == DecoderRoute::SoftwareOnly)
			CHECK(tenBit == DecoderRoute::SoftwareOnly);
		else
		{
			CHECK(eightBit == DecoderRoute::Either);
			CHECK(tenBit == DecoderRoute::PrefersHardware);
		}
	};
	checkRoutes("fraction", FractionOfDuration{ 0.0 });
	checkRoutes("seconds", SecondsIntoVideo{ 0.0 });
}

// A fraction gets the MP4's field order from the codec's parser, seconds from avformat_find_stream_info; the Matroska header states it
TEST_CASE("VideoDecoding: interlaced H.264 routes to software only", "[VideoDecoding]")
{
	requireLibraries();
	for (const char* fileName : { "h264-interlaced.mp4", "h264-interlaced.mkv" })
	{
		INFO(fileName);
		CHECK(routeAt(fileName, FractionOfDuration{ 0.5 }) == DecoderRoute::SoftwareOnly);
		CHECK(routeAt(fileName, SecondsIntoVideo{ 0.5 }) == DecoderRoute::SoftwareOnly);
	}
}

// Fractions read without the stream info, and still count from the container's start as times in seconds do.
// Each frames.* time is mid-frame, (N + 0.5) / 10 s of the 3 s: a duration read slightly off still lands on frame N.
// audio-first.mkv's container starts 0.5 s before its video, after the AAC encoder delay its first audio packet's time includes, and lasts 3.628 s:
// 1.75 s of it is frame 12, as SecondsIntoVideo{ 1.75 } decodes.
TEST_CASE("VideoDecoding: a fraction of the duration counts from the container's start", "[VideoDecoding]")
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
	CHECK(frameIndex(decode("audio-first.mkv", FramePosition::Exact, FractionOfDuration{ 1.75 / 3.628 })) == 12);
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

// Far more requests than places, half cancelled while most still wait for one: each gives its place to the next request.
// A place lost or returned twice would stop the reads, and the last dispatch would never complete.
TEST_CASE("VideoDecoding: dispatched decodes cancelled while they wait for a place complete and the dispatcher keeps decoding", "[VideoDecoding]")
{
	requireLibraries();
	constexpr int RequestCount = 200;
	std::atomic<bool> cancelOdd = false;
	std::vector<RequestedFrames> results(RequestCount);
	std::latch allDone{ RequestCount };
	for (int i = 0; i < RequestCount; ++i)
	{
		FrameRequest request = dispatchRequest("frames.mp4", FramePosition::Exact, { FractionOfDuration{ (i % 30 + 0.5) / 30 } });
		if (i % 2)
			request.isCancelled = [&cancelOdd] { return cancelOdd.load(); };
		dispatchDecode(std::move(request), [&results, &allDone, i](RequestedFrames decoded) {
			results[static_cast<size_t>(i)] = std::move(decoded);
			allDone.count_down();
		});
	}
	cancelOdd = true;
	allDone.wait();
	for (int i = 0; i < RequestCount; ++i)
	{
		const RequestedFrames& result = results[static_cast<size_t>(i)];
		INFO(i << ": " << result.failure.error.toStdString());
		// An odd request may have finished before the flag was set
		if (i % 2 && result.frames.empty())
			CHECK(result.failure.failure == DecodeFailure::Cancelled);
		else
		{
			REQUIRE(result.frames.size() == 1);
			CHECK(frameIndex(result.frames[0]) == i % 30);
		}
	}
	const RequestedFrames after = dispatchDecodeAndWait(dispatchRequest("frames.mp4", FramePosition::Exact, { FractionOfDuration{ 3.5 / 30 } }));
	REQUIRE(after.frames.size() == 1);
	CHECK(frameIndex(after.frames[0]) == 3);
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

TEST_CASE("VideoDecoding: every N-th frame is each frame of the video once in order", "[VideoDecoding]")
{
	requireLibraries();
	for (const char* fileName : { "frames.mp4", "frames.mkv" })
	{
		INFO(fileName);
		const std::vector<SeriesFrame> everyFrame = decodeSeries(fileName, 1);
		REQUIRE(everyFrame.size() == 30);
		for (int i = 0; i < 30; ++i)
		{
			INFO("frame " << i);
			CHECK(fixtureFrameIndex(everyFrame[i].image) == i);
			CHECK(everyFrame[i].timeS == Approx(i / 10.0).margin(0.01));
		}

		const std::vector<SeriesFrame> everyThird = decodeSeries(fileName, 3);
		REQUIRE(everyThird.size() == 10);
		for (int i = 0; i < 10; ++i)
			CHECK(fixtureFrameIndex(everyThird[i].image) == 3 * i);
	}
}

TEST_CASE("VideoDecoding: every N-th frame converts to its display size upright", "[VideoDecoding]")
{
	requireLibraries();
	const std::vector<SeriesFrame> frames = decodeSeries("anamorphic-rotated.mp4", 1);
	REQUIRE(frames.size() == 5);
	for (const SeriesFrame& frame : frames)
		CHECK(frame.image.size() == QSize{ 96, 256 });
}

TEST_CASE("VideoDecoding: every N-th frame stops as Cancelled when onFrame returns false", "[VideoDecoding]")
{
	requireLibraries();
	int framesGiven = 0;
	const FrameSequence sequence = decodeEveryNthFrame(VideosFolder + "/frames.mp4", 1, Decoding::Software, [&](UnscaledFrame, double) {
		return ++framesGiven < 2;
	});
	CHECK(framesGiven == 2);
	CHECK(sequence.failure == DecodeFailure::Cancelled);
}
