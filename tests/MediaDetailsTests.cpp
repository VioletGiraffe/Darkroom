#include "MediaDetails.h"
#include "VideoDecoding/VideoDecoding.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QDateTime>
#include <QLocale>
#include <QString>
#include <QStringList>
#include <QTimeZone>
RESTORE_COMPILER_WARNINGS

using VideoDecoding::TransferFunction, VideoDecoding::VideoProperties;

TEST_CASE("MediaDetails: a video's lines in order", "[mediadetails]")
{
	const QDateTime recorded{ QDate{ 2024, 5, 6 }, QTime{ 7, 8, 9 }, QTimeZone::fromSecondsAheadOfUtc(2 * 3600) };
	const VideoProperties video{ .codec = "hevc", .bitDepth = 10, .transfer = TransferFunction::Pq, .frameSize = { 3840, 2160 }, .durationS = 83.4,
		.frameRate = 60000.0 / 1001, .bitRate = 45'230'000, .audioCodec = "aac", .audioChannels = 2, .creationTime = recorded,
		.cameraMake = "Apple", .cameraModel = "iPhone 15", .location = "+48.8577+002.2950/" };
	CHECK(MediaDetails::videoLines(video) == QStringList{
		"Duration: 1:23",
		"Video: HEVC, 10-bit, HDR (PQ), 59.94 fps, 45.2 Mbit/s",
		"Audio: AAC, stereo",
		"Media created: " + MediaDetails::dateText(recorded),
		"Camera: Apple iPhone 15",
		"Location: +48.8577+002.2950/",
	});
}

TEST_CASE("MediaDetails: what a video does not state is left out", "[mediadetails]")
{
	CHECK(MediaDetails::videoLines({}).empty());
	CHECK(MediaDetails::videoLines({ .codec = "h264", .transfer = TransferFunction::Sdr, .bitRate = 800'000 }) == QStringList{ "Video: H264, 800 kbit/s" });
	CHECK(MediaDetails::videoLines({ .audioCodec = "ac3", .audioChannels = 6 }) == QStringList{ "Audio: AC3, 6 channels" });
}

TEST_CASE("MediaDetails: a camera model that starts with the make is shown alone", "[mediadetails]")
{
	CHECK(MediaDetails::videoLines({ .cameraMake = "Canon", .cameraModel = "Canon EOS R5" }) == QStringList{ "Camera: Canon EOS R5" });
	CHECK(MediaDetails::videoLines({ .cameraMake = "Canon" }) == QStringList{ "Camera: Canon" });
	CHECK(MediaDetails::videoLines({ .cameraModel = "EOS R5" }) == QStringList{ "Camera: EOS R5" });
}

TEST_CASE("MediaDetails: a UTC date is shown in local time and any other in its own time zone", "[mediadetails]")
{
	const QDateTime utc{ QDate{ 2024, 5, 6 }, QTime{ 5, 8, 9 }, QTimeZone::UTC };
	CHECK(MediaDetails::dateText(utc) == QLocale{}.toString(utc.toLocalTime(), QLocale::ShortFormat));

	// 14 hours ahead: no local time zone the tests run in shows the same time
	const QDateTime ahead = utc.toOffsetFromUtc(14 * 3600);
	CHECK(MediaDetails::dateText(ahead) == QLocale{}.toString(QDateTime{ QDate{ 2024, 5, 6 }, QTime{ 19, 8, 9 } }, QLocale::ShortFormat));
}
