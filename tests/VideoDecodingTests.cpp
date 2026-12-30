#include "VideoDecoding/DecodeDispatcher.h"
#include "VideoDecoding/VideoDecoding.h"
#include "VideoFixtures.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QDateTime>
#include <QImage>
#include <QSize>
#include <QString>
#include <QTimeZone>
RESTORE_COMPILER_WARNINGS

#include <atomic>
#include <latch>
#include <optional>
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
[[nodiscard]] std::vector<SeriesFrame> decodeSeries(const char* fileName, int frameStep, std::optional<TimeRange> range = {})
{
	std::vector<SeriesFrame> frames;
	RgbScaler scaler;
	const FrameSequence sequence = decodeEveryNthFrame(VideosFolder + '/' + fileName, frameStep, range, Decoding::Software, [&](UnscaledFrame frame, double timeS) {
		frames.push_back({ scaler.scale(frame), timeS });
		return true;
	});
	INFO(fileName << ": " << sequence.error.toStdString());
	REQUIRE(sequence.error.isEmpty());
	return frames;
}

[[nodiscard]] std::vector<int> indexes(const std::vector<SeriesFrame>& frames)
{
	std::vector<int> result;
	for (const SeriesFrame& frame : frames)
		result.push_back(fixtureFrameIndex(frame.image));
	return result;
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
		CHECK(exact.properties.durationS == Approx(3.0).margin(0.05));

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

// The dispatched read takes the properties without the stream info, and completes them from the decoded frame
TEST_CASE("VideoDecoding: a dispatched decode gives the properties that a full read of the file does", "[VideoDecoding]")
{
	requireLibraries();
	for (const char* fileName : { "frames.mp4", "frames.mkv", "audio-first.mkv", "hevc-10bit.mp4", "h264-interlaced.mp4", "anamorphic-rotated.mp4", "phone-tags.mp4" })
	{
		INFO(fileName);
		const auto expected = readVideoProperties(VideosFolder + '/' + fileName);
		REQUIRE(expected.has_value());
		const RequestedFrames decoded = dispatchDecodeAndWait(dispatchRequest(fileName, FramePosition::KeyframeAtOrBefore, { FractionOfDuration{ 0.1 } }));
		INFO(decoded.failure.error.toStdString());
		REQUIRE(decoded.frames.size() == 1);
		const VideoProperties& properties = decoded.properties;

		CHECK(properties.codec == expected->codec);
		CHECK(properties.bitDepth == expected->bitDepth);
		CHECK(properties.transfer == expected->transfer);
		CHECK(properties.frameSize == expected->frameSize);
		CHECK(properties.displaySize == expected->displaySize);
		CHECK(properties.rotation == expected->rotation);
		CHECK(properties.interlaced == expected->interlaced);
		CHECK(properties.durationS == Approx(expected->durationS).margin(0.05));
		CHECK(properties.frameRate == Approx(expected->frameRate));
		CHECK(properties.bitRate == expected->bitRate);
		CHECK(properties.containerFormat == expected->containerFormat);
		CHECK(properties.audioCodec == expected->audioCodec);
		CHECK(properties.audioChannels == expected->audioChannels);
		CHECK(properties.creationTime == expected->creationTime);
		CHECK(properties.cameraMake == expected->cameraMake);
		CHECK(properties.cameraModel == expected->cameraModel);
		CHECK(properties.location == expected->location);
	}
}

TEST_CASE("VideoDecoding: the properties of a video", "[VideoDecoding]")
{
	requireLibraries();
	const auto propertiesOf = [](const char* fileName) {
		INFO(fileName);
		const auto properties = readVideoProperties(VideosFolder + '/' + fileName);
		REQUIRE(properties.has_value());
		return *properties;
	};

	const VideoProperties rotated = propertiesOf("anamorphic-rotated.mp4");
	CHECK(rotated.frameSize == QSize{ 96, 128 });
	CHECK(rotated.displaySize == QSize{ 96, 256 });

	const VideoProperties withAudio = propertiesOf("audio-first.mkv");
	CHECK(withAudio.audioCodec == "aac");
	CHECK(withAudio.audioChannels == 1);
	CHECK(withAudio.frameRate == Approx(10.0));
	CHECK(withAudio.durationMs() == 3628);

	CHECK(propertiesOf("hevc-10bit.mp4").bitDepth == 10);
	CHECK(propertiesOf("frames.mp4").bitRate > 0);

	const VideoProperties phone = propertiesOf("phone-tags.mp4");
	CHECK(phone.transfer == TransferFunction::Pq);
	CHECK(phone.frameSize == QSize{ 128, 96 });
	CHECK(phone.displaySize == QSize{ 256, 96 });
	CHECK(phone.creationTime == QDateTime{ QDate{ 2024, 5, 6 }, QTime{ 5, 8, 9 }, QTimeZone::UTC });
	CHECK(phone.creationTime.offsetFromUtc() == 2 * 3600);
	CHECK(phone.cameraMake == "Maker");
	CHECK(phone.cameraModel == "Phone 1");
	CHECK(phone.location == "+48.8577+002.2950/");
}

// What a tile gets for a video whose frame does not decode
TEST_CASE("VideoDecoding: packets read without the stream info leave unknown what the header does not state", "[VideoDecoding]")
{
	requireLibraries();
	const FractionOfDuration times[]{ FractionOfDuration{ 0.1 } };
	const auto bundle = readPackets(VideosFolder + "/phone-tags.mp4", FramePosition::KeyframeAtOrBefore, times);
	REQUIRE(bundle.has_value());
	const VideoProperties& properties = bundle->properties();
	CHECK(properties.frameSize == QSize{ 128, 96 });
	CHECK(properties.durationMs() == 500);
	CHECK(properties.displaySize.isEmpty());
	CHECK(properties.bitDepth == 8); // from the H.264 parser, which runs for the field order
	CHECK(properties.transfer == TransferFunction::Unknown);
}

TEST_CASE("VideoDecoding: the header alone gives a video's size and leaves unknown what only the stream states", "[VideoDecoding]")
{
	requireLibraries();
	const auto rotated = readVideoHeaderProperties(VideosFolder + "/anamorphic-rotated.mp4");
	REQUIRE(rotated.has_value());
	CHECK(rotated->frameSize == QSize{ 96, 128 });
	CHECK(rotated->displaySize == QSize{ 96, 256 });

	const auto phone = readVideoHeaderProperties(VideosFolder + "/phone-tags.mp4");
	REQUIRE(phone.has_value());
	CHECK(phone->frameSize == QSize{ 128, 96 });
	CHECK(phone->displaySize.isEmpty());
	CHECK(phone->bitDepth < 0);
	CHECK(phone->durationMs() == 500);

	CHECK(!readVideoHeaderProperties(VideosFolder + "/no such file.mp4").has_value());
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
	const FrameSequence sequence = decodeEveryNthFrame(VideosFolder + "/frames.mp4", 1, {}, Decoding::Software, [&](UnscaledFrame, double) {
		return ++framesGiven < 2;
	});
	CHECK(framesGiven == 2);
	CHECK(sequence.failure == DecodeFailure::Cancelled);
}

TEST_CASE("VideoDecoding: a range gives the frames showing from its start through its end", "[VideoDecoding]")
{
	requireLibraries();
	for (const char* fileName : { "frames.mp4", "frames.mkv" })
	{
		INFO(fileName);
		// Between keyframes, both ends inside a frame: frame N shows from N / 10 s
		const std::vector<SeriesFrame> inside = decodeSeries(fileName, 1, TimeRange{ 1.25, 1.85 });
		CHECK(indexes(inside) == std::vector{ 12, 13, 14, 15, 16, 17, 18 });
		REQUIRE(!inside.empty());
		CHECK(inside.front().timeS == Approx(1.2).margin(0.01));

		// Both ends where a frame starts: the frame ending at the start is out, the one starting at the end is in
		CHECK(indexes(decodeSeries(fileName, 1, TimeRange{ 1.0, 1.5 })) == std::vector{ 10, 11, 12, 13, 14, 15 });
		// The step counts from the range's first frame
		CHECK(indexes(decodeSeries(fileName, 3, TimeRange{ 1.25, 1.85 })) == std::vector{ 12, 15, 18 });
		CHECK(indexes(decodeSeries(fileName, 1, TimeRange{ 0.45, 0.45 })) == std::vector{ 4 });
	}

	// The video stream starts 0.5 s after the container: its frame N shows from 0.5 + N / 10 s
	CHECK(indexes(decodeSeries("audio-first.mkv", 1, TimeRange{ 1.75, 1.95 })) == std::vector{ 12, 13, 14 });
	// A range that starts before the video's first frame: no seek lands at or before its start
	CHECK(indexes(decodeSeries("audio-first.mkv", 1, TimeRange{ 0.2, 0.75 })) == std::vector{ 0, 1, 2 });
}

TEST_CASE("VideoDecoding: a range in a file without an index starts at its first frame", "[VideoDecoding]")
{
	requireLibraries();
	const auto firstAndLast = [](const std::vector<SeriesFrame>& frames) {
		REQUIRE(!frames.empty());
		return std::vector{ fixtureFrameIndex(frames.front().image), fixtureFrameIndex(frames.back().image), static_cast<int>(frames.size()) };
	};
	// A seek in MPEG-TS lands past its target, on the next keyframe: frames 10 and 20 here
	CHECK(firstAndLast(decodeSeries("frames.ts", 1, TimeRange{ 1.25, 1.85 })) == std::vector{ 12, 18, 7 });
	CHECK(firstAndLast(decodeSeries("frames.ts", 1, TimeRange{ 2.25, 2.95 })) == std::vector{ 22, 29, 8 });
	CHECK(firstAndLast(decodeSeries("frames.ts", 1, TimeRange{ 0.45, 0.45 })) == std::vector{ 4, 4, 1 });
}

TEST_CASE("VideoDecoding: a time nearer to the next tick still belongs to the frame showing then", "[VideoDecoding]")
{
	requireLibraries();
	// Matroska's tick is 1 ms and frame N shows from N / 10 s: 1.2996 s is inside frame 12, and nearer to the tick where frame 13 starts
	CHECK(frameIndex(decode("frames.mkv", FramePosition::Exact, SecondsIntoVideo{ 1.2996 })) == 12);
	CHECK(frameIndex(decode("frames.mkv", FramePosition::Exact, SecondsIntoVideo{ 1.3 })) == 13);

	std::vector<int> rangeFrames;
	for (const SeriesFrame& frame : decodeSeries("frames.mkv", 1, TimeRange{ 1.2996, 1.4996 }))
		rangeFrames.push_back(fixtureFrameIndex(frame.image));
	CHECK(rangeFrames == std::vector{ 12, 13, 14 });

	// decodeFrames' grid: points at 1.2996 s and 1.3996 s
	std::vector<int> gridFrames;
	RgbScaler scaler;
	const FrameSequence sequence = decodeFrames(VideosFolder + "/frames.mkv", 1.2996, 10, 2, Box, Decoding::Software, [&](UnscaledFrame frame, int repeats) {
		gridFrames.insert(gridFrames.end(), static_cast<size_t>(repeats), fixtureFrameIndex(scaler.scale(frame)));
		return true;
	});
	INFO(sequence.error.toStdString());
	CHECK(gridFrames == std::vector{ 12, 13 });
}

TEST_CASE("VideoDecoding: a time of a whole number of ticks stays in its tick", "[VideoDecoding]")
{
	requireLibraries();
	// As doubles, 0.7 s / 1 ms and 1.4 s / 1 ms come out just under 700 and 1400, the ticks where frames 7 and 14 start
	CHECK(frameIndex(decode("frames.mkv", FramePosition::Exact, SecondsIntoVideo{ 0.7 })) == 7);
	CHECK(indexes(decodeSeries("frames.mkv", 1, TimeRange{ 0.7, 1.4 })) == std::vector{ 7, 8, 9, 10, 11, 12, 13, 14 });
	// The same for 0.3 s and 0.6 s in MPEG-TS's ticks of 1/90000 s
	CHECK(indexes(decodeSeries("frames.ts", 1, TimeRange{ 0.3, 0.6 })) == std::vector{ 3, 4, 5, 6 });
}

TEST_CASE("VideoDecoding: a range past the last frame is the last frame", "[VideoDecoding]")
{
	requireLibraries();
	for (const char* fileName : { "frames.mp4", "frames.mkv", "frames.ts" })
	{
		INFO(fileName);
		const std::vector<SeriesFrame> frames = decodeSeries(fileName, 1, TimeRange{ 10, 11 });
		REQUIRE(frames.size() == 1);
		CHECK(fixtureFrameIndex(frames.front().image) == 29);
		CHECK(frames.front().timeS == Approx(2.9).margin(0.01));
	}
}

TEST_CASE("VideoDecoding: a range before the first frame is the first frame", "[VideoDecoding]")
{
	requireLibraries();
	// The video stream starts 0.5 s after the container
	CHECK(indexes(decodeSeries("audio-first.mkv", 1, TimeRange{ 0, 0 })) == std::vector{ 0 });
	CHECK(indexes(decodeSeries("audio-first.mkv", 1, TimeRange{ 0.2, 0.3 })) == std::vector{ 0 });
}

TEST_CASE("VideoDecoding: a range that starts in a gap between frames starts at the frame before the gap", "[VideoDecoding]")
{
	requireLibraries();
	// Frame 19 ends at 2 s, frame 20 starts at 2.5 s
	CHECK(indexes(decodeSeries("frames-gap.mkv", 1, TimeRange{ 2.2, 2.2 })) == std::vector{ 19 });
	CHECK(indexes(decodeSeries("frames-gap.mkv", 1, TimeRange{ 2.2, 2.65 })) == std::vector{ 19, 20, 21 });
	CHECK(indexes(decodeSeries("frames-gap.mkv", 2, TimeRange{ 2.2, 2.75 })) == std::vector{ 19, 21 });
}

TEST_CASE("VideoDecoding: a frame without a timestamp starts where the frame before it ends", "[VideoDecoding]")
{
	requireLibraries();
	// Frame 28 shows from 2.9 s; frame 29, the last, has no timestamp
	CHECK(indexes(decodeSeries("frames.avi", 1, TimeRange{ 2.95, 2.95 })) == std::vector{ 28 });
	CHECK(indexes(decodeSeries("frames.avi", 1, TimeRange{ 2.75, 2.95 })) == std::vector{ 26, 27, 28 });
	CHECK(indexes(decodeSeries("frames.avi", 1, TimeRange{ 2.95, 3.05 })) == std::vector{ 28, 29 });
	CHECK(indexes(decodeSeries("frames.avi", 1, TimeRange{ 10, 11 })) == std::vector{ 29 });
}
