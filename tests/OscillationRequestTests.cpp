#include "Windows/OscillationRequest.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QSize>
RESTORE_COMPILER_WARNINGS

namespace {

constexpr QSize Screen4K{ 3840, 2160 };

QSize frameSize(QSize videoSize, QSize screenPixels)
{
	return makeOscillationRequest(0, 1000, videoSize, 30, screenPixels).frameSize;
}

} // namespace

TEST_CASE("makeOscillationRequest: frames are capped at 1440p in the video's orientation", "[oscillation]")
{
	REQUIRE(frameSize({ 3840, 2160 }, Screen4K) == QSize{ 2560, 1440 });
	REQUIRE(frameSize({ 2160, 3840 }, Screen4K.transposed()) == QSize{ 1440, 2560 });
	REQUIRE(frameSize({ 1920, 1080 }, Screen4K) == QSize{ 1920, 1080 });
}

TEST_CASE("makeOscillationRequest: frames fit the screen as it stands", "[oscillation]")
{
	REQUIRE(frameSize({ 3840, 2160 }, { 1920, 1080 }) == QSize{ 1920, 1080 });
	// A portrait video on a landscape screen is capped by the screen's height
	REQUIRE(frameSize({ 2160, 3840 }, Screen4K) == QSize{ 1214, 2160 });
	REQUIRE(frameSize({ 2160, 3840 }, { 2560, 1440 }) == QSize{ 810, 1440 });
}

TEST_CASE("makeOscillationRequest: frames are never enlarged and have even sides", "[oscillation]")
{
	REQUIRE(frameSize({ 641, 361 }, Screen4K) == QSize{ 640, 360 });
	REQUIRE(frameSize({ 1, 1 }, Screen4K).isEmpty());
}
