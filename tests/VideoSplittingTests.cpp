#include "Core/FileReads.h"
#include "TestHelpers.h"
#include "VideoFixtures.h"
#include "VideoSplitting.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QDir>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
RESTORE_COMPILER_WARNINGS

#include <atomic>
#include <chrono>
#include <future>
#include <optional>

namespace {

[[nodiscard]] VideoSplitting::SplitResult split(const char* fileName, const QString& outputFolder, const VideoSplitting::SplitOptions& options,
	bool cancelled = false)
{
	const std::atomic<bool> cancelledFlag{ cancelled };
	return VideoSplitting::splitVideoIntoFrames(VideosFolder + '/' + fileName, outputFolder, options, cancelledFlag, {});
}

} // namespace

TEST_CASE("VideoSplitting: every N-th frame written in order", "[VideoSplitting]")
{
	QTemporaryDir root;
	REQUIRE(root.isValid());
	const QString folder = root.filePath(QStringLiteral("frames"));
	const VideoSplitting::SplitResult result = split("frames.mp4", folder, { .frameStep = 3 });
	INFO(result.error.toStdString());
	REQUIRE(result.ok());
	CHECK(result.frameCount == 10);

	const QStringList files = QDir{ folder }.entryList(QDir::Files, QDir::Name);
	REQUIRE(files.size() == 10);
	CHECK(files.front() == QStringLiteral("0001_frames.jpg"));
	CHECK(files.back() == QStringLiteral("0010_frames.jpg"));
	for (int i = 0; i < 10; ++i)
	{
		const QImage frame{ folder + '/' + files[i] };
		INFO(files[i].toStdString());
		REQUIRE(frame.size() == QSize{ 256, 256 });
		CHECK(fixtureFrameIndex(frame) == 3 * i);
	}
}

TEST_CASE("VideoSplitting: a range's frames numbered from 1", "[VideoSplitting]")
{
	QTemporaryDir root;
	REQUIRE(root.isValid());
	const QString folder = root.filePath(QStringLiteral("frames"));
	// Frame N shows from N / 10 s: frames 12 to 18
	const VideoSplitting::SplitResult result = split("frames.mp4", folder, { .range = VideoDecoding::TimeRange{ 1.25, 1.85 } });
	INFO(result.error.toStdString());
	REQUIRE(result.ok());
	CHECK(result.frameCount == 7);

	const QStringList files = QDir{ folder }.entryList(QDir::Files, QDir::Name);
	REQUIRE(files.size() == 7);
	CHECK(files.front() == QStringLiteral("0001_frames.jpg"));
	CHECK(fixtureFrameIndex(QImage{ folder + '/' + files.front() }) == 12);
	CHECK(fixtureFrameIndex(QImage{ folder + '/' + files.back() }) == 18);
}

TEST_CASE("VideoSplitting: TIFF frames at their display size upright", "[VideoSplitting]")
{
	QTemporaryDir root;
	REQUIRE(root.isValid());
	const QString folder = root.filePath(QStringLiteral("frames"));
	const VideoSplitting::SplitResult result = split("anamorphic-rotated.mp4", folder, { .tiff = true });
	INFO(result.error.toStdString());
	REQUIRE(result.ok());

	const QStringList files = QDir{ folder }.entryList(QDir::Files, QDir::Name);
	REQUIRE(files.size() == 5);
	CHECK(files.front() == QStringLiteral("0001_anamorphic-rotated.tif"));
	for (const QString& file : files)
		CHECK(QImage{ folder + '/' + file }.size() == QSize{ 96, 256 });
}

TEST_CASE("VideoSplitting: a cancelled split and a missing source leave no folder", "[VideoSplitting]")
{
	QTemporaryDir root;
	REQUIRE(root.isValid());
	const QString folder = root.filePath(QStringLiteral("frames"));
	CHECK(split("frames.mp4", folder, {}, true).status == VideoSplitting::SplitResult::Status::Cancelled);
	CHECK(!QDir{ folder }.exists());
	// The player's extraction creates the folder before the split
	REQUIRE(QDir{}.mkpath(folder));
	CHECK(split("no such file.mp4", folder, {}).status == VideoSplitting::SplitResult::Status::SourceMissing);
	CHECK(!QDir{ folder }.exists());
}

TEST_CASE("VideoSplitting: the output folder is reserved until the split returns", "[VideoSplitting]")
{
	QTemporaryDir root;
	REQUIRE(root.isValid());
	const QString folder = root.filePath(QStringLiteral("frames"));

	std::optional<FileReads::Read> read = FileReads::tryBegin(folder + QStringLiteral("/0001_frames.jpg"));
	REQUIRE(read);
	std::future<VideoSplitting::SplitResult> result = std::async(std::launch::async, [&folder] { return split("frames.mp4", folder, {}); });
	// The split waits for the read, or without a reservation finishes despite it
	while (!read->shouldStop() && result.wait_for(std::chrono::milliseconds{ 1 }) != std::future_status::ready)
		;
	CHECK(read->shouldStop());
	read.reset();

	// Every frame is written by the time the folder can be read
	while (!FileReads::tryBegin(folder) && result.wait_for(std::chrono::milliseconds{ 1 }) != std::future_status::ready)
		;
	CHECK(QDir{ folder }.entryList(QDir::Files).size() == 30);
	CHECK(result.get().ok());
	CHECK(FileReads::tryBegin(folder));
}

TEST_CASE("VideoSplitting: a file that is no video fails to decode and leaves no folder", "[VideoSplitting]")
{
	QTemporaryDir root;
	REQUIRE(root.isValid());
	const QString notAVideo = writeFile(root.filePath(QStringLiteral("text.mp4")), "not a video");

	const QString folder = root.filePath(QStringLiteral("frames"));
	const std::atomic<bool> cancelled{ false };
	const VideoSplitting::SplitResult result = VideoSplitting::splitVideoIntoFrames(notAVideo, folder, {}, cancelled, {});
	CHECK(result.status == VideoSplitting::SplitResult::Status::DecodeFailed);
	CHECK(!result.error.isEmpty());
	CHECK(!QDir{ folder }.exists());
}
