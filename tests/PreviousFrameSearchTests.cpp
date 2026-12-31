#include "Windows/PreviousFrameSearch.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <vector>

namespace {

constexpr qint64 FrameMs = 40;

struct Frame
{
	qint64 startMs;
	[[nodiscard]] qint64 endMs() const { return startMs + FrameMs; }
};

// The start of the frame that a seek to a position shows
using Seek = std::function<qint64(qint64 positionMs)>;

std::vector<Frame> framesFrom(qint64 startMs, int count)
{
	std::vector<Frame> frames;
	for (int i = 0; i < count; ++i)
		frames.push_back({ startMs + i * FrameMs });
	return frames;
}

// The first frame, from firstIndex on, that ends at or after the position
qint64 shownFrom(const std::vector<Frame>& frames, size_t firstIndex, qint64 positionMs)
{
	const auto shown = std::find_if(frames.begin() + static_cast<ptrdiff_t>(firstIndex), frames.end(), [positionMs](const Frame& frame) { return frame.endMs() >= positionMs; });
	return shown != frames.end() ? shown->startMs : frames.back().startMs;
}

struct SearchResult
{
	qint64 shownMs;
	int seeks;
	bool returned; // a later frame showed again after an earlier one
	bool retried;
};

// Steps back from the frame starting at frameStartMs, as VideoPlayerWindow does
SearchResult stepBack(const Seek& seek, qint64 frameStartMs)
{
	const qint64 firstPositionMs = std::max<qint64>(frameStartMs * 1000 - 1, 0) / 1000;
	PreviousFrameSearch search{ frameStartMs * 1000, firstPositionMs, FrameMs };
	SearchResult result{ .shownMs = seek(firstPositionMs), .seeks = 1, .returned = false, .retried = false };
	CHECK(!search.retrying());
	while (const std::optional<qint64> positionMs = search.nextPosition(result.shownMs * 1000))
	{
		REQUIRE(*positionMs >= 0);
		REQUIRE(++result.seeks < 100);
		const qint64 shownMs = seek(*positionMs);
		result.returned |= shownMs > result.shownMs;
		result.shownMs = shownMs;
		CHECK(search.retrying());
	}
	result.retried = search.retrying();
	return result;
}

} // namespace

TEST_CASE("PreviousFrameSearch: one seek between adjacent frames", "[previousframe]")
{
	const std::vector<Frame> frames = framesFrom(0, 20);
	const SearchResult result = stepBack([&](qint64 positionMs) { return shownFrom(frames, 0, positionMs); }, 400);
	CHECK(result.shownMs == 360);
	CHECK(result.seeks == 1);
	CHECK(!result.retried);
}

TEST_CASE("PreviousFrameSearch: the last frame before a gap whatever its length", "[previousframe]")
{
	const qint64 gapMs = GENERATE(2, 20, 39, 100, 160, 161, 500, 5'000, 600'000);
	CAPTURE(gapMs);
	std::vector<Frame> frames = framesFrom(0, 100);
	const qint64 beforeGapMs = frames.back().startMs;
	for (const Frame& frame : framesFrom(frames.back().endMs() + gapMs, 5))
		frames.push_back(frame);

	const SearchResult result = stepBack([&](qint64 positionMs) { return shownFrom(frames, 0, positionMs); }, beforeGapMs + FrameMs + gapMs);
	CHECK(result.shownMs == beforeGapMs);
	CHECK(result.seeks <= 40);
	// Up to 4 frames the picture changes only once
	if (gapMs <= 4 * FrameMs)
		CHECK(!result.returned);
}

TEST_CASE("PreviousFrameSearch: the last reachable frame before an AVI keyframe", "[previousframe]")
{
	const std::vector<Frame> frames = framesFrom(FrameMs, 60);
	constexpr size_t KeyframeInterval = 12;
	// With B-frames, a keyframe's place in the file is that of the frame before it, and seeks round to the nearest frame
	const qint64 bFrameDelay = GENERATE(0, 1, 2);
	CAPTURE(bFrameDelay);
	const Seek seek = [&](qint64 positionMs) {
		const qint64 index = std::llround(static_cast<double>(positionMs) / FrameMs) - 1 + bFrameDelay;
		const size_t keyframe = static_cast<size_t>(std::max<qint64>(index, 0)) / KeyframeInterval * KeyframeInterval;
		return shownFrom(frames, keyframe, positionMs);
	};
	const qint64 keyframeMs = frames[2 * KeyframeInterval].startMs;
	const SearchResult result = stepBack(seek, keyframeMs);

	qint64 lastReachableMs = 0;
	for (qint64 positionMs = 0; positionMs < keyframeMs; ++positionMs)
	{
		if (const qint64 shownMs = seek(positionMs); shownMs < keyframeMs)
			lastReachableMs = std::max(lastReachableMs, shownMs);
	}
	CHECK(result.shownMs == lastReachableMs);
	CHECK(!result.returned);
}

TEST_CASE("PreviousFrameSearch: ends at the first frame", "[previousframe]")
{
	const qint64 firstFrameMs = GENERATE(0, 40, 10'000);
	CAPTURE(firstFrameMs);
	const std::vector<Frame> frames = framesFrom(firstFrameMs, 5);
	const SearchResult result = stepBack([&](qint64 positionMs) { return shownFrom(frames, 0, positionMs); }, firstFrameMs);
	CHECK(result.shownMs == firstFrameMs);
	CHECK(result.seeks <= 20);
}

TEST_CASE("PreviousFrameSearch: ends when the same seek shows another frame than before", "[previousframe]")
{
	int seeks = 0;
	const SearchResult result = stepBack([&](qint64) { return ++seeks % 2 ? 4000 : 1000; }, 4000);
	CHECK(result.seeks < 40);
}
