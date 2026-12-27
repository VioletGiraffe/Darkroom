#include "Core/AsyncDelivery.h"
#include "Core/FileReads.h"
#include "FolderPreviewFiles.h"
#include "TestHelpers.h"
#include "UiComponents/FolderSource.h"
#include "VideoDecoding/DecodeDispatcher.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>
RESTORE_COMPILER_WARNINGS

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

namespace {

const QColor FOLDER_COLOR{ 197, 52, 77 };

// Paths relative to folder, '/'-separated
QStringList pickedNames(const QString& folder, size_t maxCount, const QSet<QString>& excludedPaths = {})
{
	const auto files = pickFolderPreviewFiles(folder, maxCount, excludedPaths, [] { return false; }).value();
	QStringList names;
	for (const FolderPreviewFile& file : files)
		names.push_back(QDir{ folder }.relativeFilePath(file.path));
	return names;
}

void writeFiles(const QDir& dir, const QStringList& relativePaths)
{
	for (const QString& path : relativePaths)
	{
		REQUIRE(dir.mkpath(QFileInfo{ path }.path()));
		writeFile(dir.filePath(path), "x");
	}
}

// False when none arrives within 10 s
bool waitForResult(const std::optional<ImageSource::Result>& result)
{
	QElapsedTimer timer;
	timer.start();
	while (!result && timer.elapsed() < 10'000)
		QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 50);
	return result.has_value();
}

} // namespace

TEST_CASE("pickFolderPreviewFiles: the folder's own media in natural order up to the limit", "[folderpreview]")
{
	const QTemporaryDir temp;
	const QDir dir{ temp.path() };
	writeFiles(dir, { "img10.jpg", "IMG2.jpg", "clip1.mp4", "notes.txt", "sub/a.jpg" });

	REQUIRE(pickedNames(dir.path(), 9) == QStringList{ "clip1.mp4", "IMG2.jpg", "img10.jpg" });
	REQUIRE(pickedNames(dir.path(), 2) == QStringList{ "clip1.mp4", "IMG2.jpg" });

	const auto files = pickFolderPreviewFiles(dir.path(), 9, {}, [] { return false; }).value();
	REQUIRE(files[0].kind == EntryKind::Video);
	REQUIRE(files[1].kind == EntryKind::Image);
}

TEST_CASE("pickFolderPreviewFiles: the subfolders take turns when the folder has no media of its own", "[folderpreview]")
{
	const QTemporaryDir temp;
	const QDir dir{ temp.path() };
	writeFiles(dir, { "notes.txt", "s2/a.jpg", "s2/b.jpg", "s2/c.jpg", "s10/d.jpg", "s1/readme.txt" });

	REQUIRE(pickedNames(dir.path(), 9) == QStringList{ "s2/a.jpg", "s10/d.jpg", "s2/b.jpg", "s2/c.jpg" });
	REQUIRE(pickedNames(dir.path(), 3) == QStringList{ "s2/a.jpg", "s10/d.jpg", "s2/b.jpg" });
	REQUIRE(pickedNames(dir.path(), 1) == QStringList{ "s2/a.jpg" });
}

TEST_CASE("pickFolderPreviewFiles: searches one level down and 30 subfolders at most", "[folderpreview]")
{
	const QTemporaryDir temp;
	const QDir dir{ temp.path() };
	writeFiles(dir, { "s1/deeper/a.jpg" });
	REQUIRE(pickedNames(dir.path(), 4).empty());

	for (int i = 2; i <= 31; ++i)
		REQUIRE(dir.mkpath(QStringLiteral("s%1").arg(i)));
	writeFiles(dir, { "s31/b.jpg" });
	REQUIRE(pickedNames(dir.path(), 4).empty());
	writeFiles(dir, { "s30/c.jpg" });
	REQUIRE(pickedNames(dir.path(), 4) == QStringList{ "s30/c.jpg" });
}

TEST_CASE("pickFolderPreviewFiles: excluded files count as missing", "[folderpreview]")
{
	const QTemporaryDir temp;
	const QDir dir{ temp.path() };
	writeFiles(dir, { "a.jpg", "b.jpg", "c.jpg", "s1/d.jpg", "s1/e.jpg" });
	const QString a = dir.absoluteFilePath("a.jpg"), b = dir.absoluteFilePath("b.jpg"), c = dir.absoluteFilePath("c.jpg");

	REQUIRE(pickedNames(dir.path(), 2, { a }) == QStringList{ "b.jpg", "c.jpg" });
	REQUIRE(pickedNames(dir.path(), 2, { a, b }) == QStringList{ "c.jpg" });
	REQUIRE(pickedNames(dir.path(), 2, { a, b, c }) == QStringList{ "s1/d.jpg", "s1/e.jpg" });
	REQUIRE(pickedNames(dir.path(), 2, { a, b, c, dir.absoluteFilePath("s1/d.jpg") }) == QStringList{ "s1/e.jpg" });
}

TEST_CASE("pickFolderPreviewFiles: nothing when cancelled or not listable", "[folderpreview]")
{
	const QTemporaryDir temp;
	const QDir dir{ temp.path() };
	writeFiles(dir, { "s1/a.jpg" });
	REQUIRE(pickFolderPreviewFiles(dir.path(), 4, {}, [] { return true; }).value().empty());
	REQUIRE(pickedNames(dir.filePath("missing"), 4).empty());
}

TEST_CASE("FileReads: a reservation refuses reads at and under its paths until it ends", "[filereads]")
{
	{
		const FileReads::Reservation folder{ { "C:/Photos/Cats", "" } };
		const FileReads::Reservation sameFolder{ { "C:/Photos/Cats" } };
		REQUIRE_FALSE(FileReads::tryBegin("C:/Photos/Cats"));
		REQUIRE_FALSE(FileReads::tryBegin("C:/Photos/Cats/sub/a.jpg"));
		REQUIRE(FileReads::tryBegin("C:/Photos/Catsup/a.jpg"));
		REQUIRE(FileReads::tryBegin("C:/Photos"));
	}
	REQUIRE(FileReads::tryBegin("C:/Photos/Cats/sub/a.jpg"));

	auto first = std::make_optional<FileReads::Reservation>(QStringList{ "C:/Photos/Cats" });
	const FileReads::Reservation second{ { "C:/Photos/Cats" } };
	first.reset();
	REQUIRE_FALSE(FileReads::tryBegin("C:/Photos/Cats/a.jpg"));
}

TEST_CASE("FileReads: a reservation waits for the reads in progress and tells them to stop", "[filereads]")
{
	std::atomic<bool> readStarted = false, readEnded = false;
	std::thread reader{ [&] {
		const auto read = FileReads::tryBegin("C:/Photos/Cats/a.mp4");
		readStarted = true;
		while (!read->shouldStop())
			std::this_thread::yield();
		std::this_thread::sleep_for(std::chrono::milliseconds{ 50 });
		readEnded = true;
	} };
	while (!readStarted)
		std::this_thread::yield();

	const FileReads::Reservation reservation{ { "C:/Photos" } };
	const bool endedBeforeReturn = readEnded;
	reader.join();
	REQUIRE(endedBeforeReturn);
}

TEST_CASE("FileReads: a video request that yields ends as cancelled while its file is reserved", "[filereads]")
{
	const QString path = QStringLiteral(TEST_VIDEOS_DIR "/frames.mp4");
	const FileReads::Reservation reservation{ { path } };
	const auto failureOf = [&](bool yields) {
		return VideoDecoding::dispatchDecodeAndWait({ .path = path, .times = { VideoDecoding::FractionOfDuration{ 0.5 } }, .box = { 64, 64 },
			.yieldsToOperations = yields }).failure.failure;
	};
	REQUIRE(failureOf(true) == VideoDecoding::DecodeFailure::Cancelled);
	REQUIRE(failureOf(false) == VideoDecoding::DecodeFailure::None);
}

TEST_CASE("FolderSource: a closed folder at once and then the thumbnails inside", "[folderpreview]")
{
	const QTemporaryDir temp;
	const QDir dir{ temp.path() };
	QImage blue{ 300, 200, QImage::Format_RGB32 };
	blue.fill(Qt::blue);
	REQUIRE(blue.save(dir.filePath("a.png")));

	const FolderSource source{ dir.path(), FOLDER_COLOR };
	const QSize box{ 200, 150 };
	const std::optional<ImageSource::Result> closed = source.renderNow(box, 1.5);
	REQUIRE(closed);
	REQUIRE(closed->state == ImageSource::ResultState::Provisional);
	REQUIRE(closed->image.size() == QSize(300, 225));

	QObject context;
	std::optional<ImageSource::Result> result;
	const AsyncRequest request = source.renderAsync(box, 1.5, &context, [&](ImageSource::Result r) { result = std::move(r); });
	REQUIRE(waitForResult(result));
	REQUIRE(result->state == ImageSource::ResultState::Final);
	REQUIRE(result->image.size() == QSize(300, 225));
	const QColor center = result->image.pixelColor(150, 112);
	REQUIRE(center.blue() > 200);
	REQUIRE(center.red() < 50);
	REQUIRE(closed->image.pixelColor(150, 112) == FOLDER_COLOR);
}

TEST_CASE("FolderSource: files that fail to load are replaced until 10 have failed", "[folderpreview]")
{
	const QTemporaryDir temp;
	const QDir dir{ temp.path() };
	QImage blue{ 300, 200, QImage::Format_RGB32 };
	blue.fill(Qt::blue);
	const FolderSource source{ dir.path(), FOLDER_COLOR };
	const QImage closed = source.renderNow({ 200, 150 }, 1.0)->image;

	const auto renderedFolder = [&] {
		QObject context;
		std::optional<ImageSource::Result> result;
		const AsyncRequest request = source.renderAsync({ 200, 150 }, 1.0, &context, [&](ImageSource::Result r) { result = std::move(r); });
		REQUIRE(waitForResult(result));
		return result->image;
	};
	// Four cells, the image in the middle of the first
	const auto isBlueInFirstCell = [](const QImage& image) { return image.pixelColor(60, 45).blue() > 200 && image.pixelColor(60, 45).red() < 50; };
	const auto isBlueInTheMiddle = [](const QImage& image) { return image.pixelColor(100, 75).blue() > 200 && image.pixelColor(100, 75).red() < 50; };

	QStringList broken;
	for (int i = 1; i <= 9; ++i)
		broken.push_back(QStringLiteral("%1.jpg").arg(i));

	SECTION("by the folder's own files")
	{
		writeFiles(dir, broken);
		for (int i = 20; i < 24; ++i)
			REQUIRE(blue.save(dir.filePath(QStringLiteral("%1.png").arg(i))));
		REQUIRE(isBlueInFirstCell(renderedFolder()));
	}
	SECTION("by the subfolders' files when the folder's own all fail")
	{
		writeFiles(dir, broken);
		REQUIRE(dir.mkdir("sub"));
		REQUIRE(blue.save(dir.filePath("sub/a.png")));
		REQUIRE(isBlueInTheMiddle(renderedFolder()));
	}
	SECTION("not after the tenth")
	{
		writeFiles(dir, broken + QStringList{ "10.jpg" });
		REQUIRE(blue.save(dir.filePath("20.png")));
		REQUIRE(renderedFolder() == closed);
	}
}

TEST_CASE("FolderSource: without media the final image is the closed folder", "[folderpreview]")
{
	const QTemporaryDir temp;
	const FolderSource source{ temp.path(), FOLDER_COLOR };
	QObject context;
	std::optional<ImageSource::Result> result;
	const AsyncRequest request = source.renderAsync({ 160, 160 }, 1.0, &context, [&](ImageSource::Result r) { result = std::move(r); });
	REQUIRE(waitForResult(result));
	REQUIRE(result->image == source.renderNow({ 160, 160 }, 1.0)->image);

	REQUIRE(FolderSource{ QString{}, FOLDER_COLOR }.renderNow({ 160, 160 }, 1.0)->state == ImageSource::ResultState::Final);
}

TEST_CASE("FolderSource: blocked while the folder or a file in it or a folder above it is reserved", "[folderpreview]")
{
	const QTemporaryDir temp;
	const QDir dir{ temp.path() };
	writeFiles(dir, { "parent/shown/sub/a.jpg", "parent/other/b.jpg" });
	const FolderSource source{ dir.filePath("parent/shown"), FOLDER_COLOR };

	const auto stateWhileReserved = [&](const QString& path) {
		const FileReads::Reservation reservation{ { dir.filePath(path) } };
		QObject context;
		std::optional<ImageSource::Result> result;
		const AsyncRequest request = source.renderAsync({ 160, 160 }, 1.0, &context, [&](ImageSource::Result r) { result = std::move(r); });
		REQUIRE(waitForResult(result));
		return result->state;
	};
	using enum ImageSource::ResultState;
	REQUIRE(stateWhileReserved("parent") == Blocked);
	REQUIRE(stateWhileReserved("parent/shown") == Blocked);
	REQUIRE(stateWhileReserved("parent/shown/sub") == Blocked);
	REQUIRE(stateWhileReserved("parent/shown/sub/a.jpg") == Blocked);
	REQUIRE(stateWhileReserved("parent/other") == Final);
}

#ifdef Q_OS_WIN
TEST_CASE("FolderSource: a folder can be renamed at any moment of its rendering while it is reserved", "[folderpreview]")
{
	const QTemporaryDir temp;
	const QDir dir{ temp.path() };
	QImage noise{ 1500, 1000, QImage::Format_RGB32 };
	for (int y = 0; y < noise.height(); ++y)
		for (int x = 0; x < noise.width(); ++x)
			noise.setPixel(x, y, static_cast<QRgb>(x * 2654435761u ^ y * 40503u));
	REQUIRE(dir.mkdir("0"));
	for (int i = 0; i < 9; ++i)
		REQUIRE(noise.save(dir.filePath(QStringLiteral("0/%1.png").arg(i))));

	for (int i = 0; i < 50; ++i)
	{
		const QString from = dir.filePath(QString::number(i)), to = dir.filePath(QString::number(i + 1));
		QObject context;
		{
			const AsyncRequest request = FolderSource{ from, FOLDER_COLOR }.renderAsync({ 400, 300 }, 1.0, &context, [](const ImageSource::Result&) {});
			QElapsedTimer timer;
			timer.start();
			while (timer.elapsed() < i % 10)
				QCoreApplication::processEvents();
		} // the reads in progress outlive the request
		const FileReads::Reservation reservation{ { from } };
		REQUIRE(QDir{}.rename(from, to));
	}
}
#endif
