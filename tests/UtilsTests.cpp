#include "MediaFiles.h"
#include "PathComparison.h"
#include "Utils.h"
#include "TestHelpers.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtGlobal>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <functional>
#include <vector>

TEST_CASE("listFrameImageFiles: matches every image suffix case-insensitively; excludes the rest", "[utils]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QDir d(dir.path());

	for (const char* name : { "a.jpg", "B.JPG", "c.jpeg", "d.PNG", "e.tif", "f.TIFF" })
		writeFile(d.filePath(name), "x");
	writeFile(d.filePath("notes.txt"), "x");   // wrong suffix
	writeFile(d.filePath("noext"), "x");        // no suffix at all
	REQUIRE(d.mkdir("sub"));                        // a directory is not a file
	writeFile(d.filePath("sub/inner.png"), "x"); // and a nested image is not a direct child

	// Sorted for the compare: the function returns QDir enumeration order, whose case handling varies by
	// platform - not our logic to pin. What is ours is that ".JPG"/".PNG"/".TIFF" are matched alongside
	// their lowercase spellings while the non-image entries are dropped.
	QStringList files = listFrameImageFiles(d);
	files.sort();
	REQUIRE(files == QStringList({ "B.JPG", "a.jpg", "c.jpeg", "d.PNG", "e.tif", "f.TIFF" }));
}

TEST_CASE("isPathAtOrUnder: the root itself and its descendants; case- and separator-insensitively", "[utils]")
{
	const QStringList roots{ "C:/Lib/Photos/Cats" };
	REQUIRE(isPathAtOrUnder("C:/Lib/Photos/Cats", roots));
	REQUIRE(isPathAtOrUnder("c:/lib/photos/cats/a.gif", roots));
#ifdef Q_OS_WIN
	REQUIRE(isPathAtOrUnder("c:\\lib\\photos\\cats\\a.gif", roots)); // a backslash separates on Windows only
#endif
	REQUIRE(isPathAtOrUnder("C:/Lib/Photos/Dogs/../Cats/a.gif", roots));
	REQUIRE(isPathAtOrUnder("C:/Lib/Photos/Cats/a.gif", { "C:/Lib/Photos/Cats/" }));
	REQUIRE(isPathAtOrUnder("C:/Lib/Photos/Dogs/a.gif", { "C:/Lib/Photos/Cats", "C:/Lib/Photos/Dogs" }));
	REQUIRE_FALSE(isPathAtOrUnder("C:/Lib/Photos/Catsup/a.gif", roots)); // a sibling sharing the name prefix
	REQUIRE_FALSE(isPathAtOrUnder("C:/Lib/Photos", roots));
	REQUIRE_FALSE(isPathAtOrUnder("", roots));
	REQUIRE_FALSE(isPathAtOrUnder("/x", { "" }));
}

TEST_CASE("pathRelativeTo: the remainder below root in the path's spelling; empty for root itself; nullopt outside it", "[utils]")
{
	REQUIRE(pathRelativeTo("C:/Lib/Photos/Trip/A.jpg", "C:/Lib") == "Photos/Trip/A.jpg");
	REQUIRE(pathRelativeTo("c:/lib/Photos/Trip/A.jpg", "C:/Lib/") == "Photos/Trip/A.jpg");
#ifdef Q_OS_WIN
	REQUIRE(pathRelativeTo("C:\\Lib\\Photos\\A.jpg", "C:/Lib") == "Photos/A.jpg");
#endif
	REQUIRE(pathRelativeTo("C:/Lib", "C:/Lib") == "");
	REQUIRE_FALSE(pathRelativeTo("C:/Library/A.jpg", "C:/Lib"));
	REQUIRE_FALSE(pathRelativeTo("D:/videos/Clip.mp4", "C:/Lib"));
	REQUIRE_FALSE(pathRelativeTo("", "C:/Lib"));
}

TEST_CASE("PathMoveLookup: rebases the moved path and its descendants and keeps the descendants' spelling", "[utils]")
{
	const std::vector<PathMove> moves{ { "C:/Lib/Photos/Cats", "C:/Lib/Photos/Kittens" }, { "C:/v/clip.mp4", "C:/v/renamed.mp4" } };
	const PathMoveLookup lookup{ moves };
	REQUIRE(lookup.pathAfterMoves("C:/Lib/Photos/Cats") == "C:/Lib/Photos/Kittens");
	REQUIRE(lookup.pathAfterMoves("c:/lib/photos/cats/Sub/A.gif") == "C:/Lib/Photos/Kittens/Sub/A.gif");
	REQUIRE(lookup.pathAfterMoves("C:/V/Clip.mp4") == "C:/v/renamed.mp4");
#ifdef Q_OS_WIN
	REQUIRE(lookup.pathAfterMoves("C:\\v\\clip.mp4") == "C:/v/renamed.mp4");
#endif
	REQUIRE(lookup.pathAfterMoves("C:/Lib/Photos/Catsup/a.gif") == "C:/Lib/Photos/Catsup/a.gif");
	REQUIRE(lookup.pathAfterMoves("C:/Lib/Photos") == "C:/Lib/Photos");
	REQUIRE(lookup.pathAfterMoves("").isEmpty());

	const std::vector<PathMove> noMoves;
	REQUIRE(PathMoveLookup{ noMoves }.pathAfterMoves("C:\\v/Clip.mp4") == "C:\\v/Clip.mp4"); // the spelling stays
}

TEST_CASE("PathMoveLookup: the first applicable move wins", "[utils]")
{
	const std::vector<PathMove> innerFirst{ { "C:/a/b", "C:/x" }, { "C:/a", "C:/y" }, { "C:/A/B", "C:/z" } };
	REQUIRE(PathMoveLookup{ innerFirst }.pathAfterMoves("C:/a/b/c.jpg") == "C:/x/c.jpg");
	REQUIRE(PathMoveLookup{ innerFirst }.pathAfterMoves("C:/a/d.jpg") == "C:/y/d.jpg");

	const std::vector<PathMove> outerFirst{ { "C:/a", "C:/y" }, { "C:/a/b", "C:/x" } };
	REQUIRE(PathMoveLookup{ outerFirst }.pathAfterMoves("C:/a/b/c.jpg") == "C:/y/b/c.jpg");
}

TEST_CASE("PathMoveLookup: a moved folder whose lowercase key is longer than its name", "[utils]")
{
	// U+0130 lowercases to two UTF-16 units, so the key and the path disagree on where the folder ends.
	REQUIRE(pathComparisonKey("C:/İstanbul").size() > QString("C:/İstanbul").size());
	const std::vector<PathMove> moves{ { "C:/İstanbul", "C:/Trips" } };
	REQUIRE(PathMoveLookup{ moves }.pathAfterMoves("C:/İstanbul/Day 1/a.jpg") == "C:/Trips/Day 1/a.jpg");
}

TEST_CASE("pickEvenlySpacedFrames: distinct ordered picks from the 10%-90% window or from all files when it is too small", "[utils]")
{
	const QDir dir("/f");
	const auto pickedIndices = [&dir](int fileCount, int maxFrames) {
		QStringList files;
		for (int i = 0; i < fileCount; ++i)
			files.push_back(QString::number(i));
		std::vector<int> indices;
		for (const QString& path : pickEvenlySpacedFrames(dir, files, maxFrames))
			indices.push_back(QFileInfo(path).fileName().toInt());
		return indices;
	};

	REQUIRE(pickedIndices(21, 4) == std::vector<int>{ 2, 7, 12, 18 });
	REQUIRE(pickedIndices(21, 1) == std::vector<int>{ 2 });
	REQUIRE(pickedIndices(3, 10) == std::vector<int>{ 0, 1, 2 });
	REQUIRE(pickedIndices(10, 10) == std::vector<int>{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9 }); // the window holds 9
	REQUIRE(pickedIndices(20, 0).empty());
	REQUIRE(pickedIndices(0, 4).empty());

	for (int fileCount = 1; fileCount <= 40; ++fileCount)
	{
		for (int maxFrames = 1; maxFrames <= 10; ++maxFrames)
		{
			const std::vector<int> indices = pickedIndices(fileCount, maxFrames);
			CAPTURE(fileCount, maxFrames);
			REQUIRE(static_cast<int>(indices.size()) == std::min(fileCount, maxFrames));
			REQUIRE(std::ranges::adjacent_find(indices, std::greater_equal<>{}) == indices.end());
		}
	}
}

TEST_CASE("earliestFileDate: camera and screenshot names", "[utils]")
{
	const QDateTime expected{ QDate{ 2024, 3, 15 }, QTime{ 12, 30, 45 } };
	for (const char* name : {
		"VID_20240315123045.mp4",
		"VID_20240315123045123.mp4", // sub-second digits
		"DJI_20240315123045_0001_D.MP4",
		"IMG_20240315_123045.jpg",
		"IMG_20240315_123045_edit.jpg",
		"20240315_123045(0).jpg",
		"Screenshot_20240315-123045.png",
		"photo_2024-03-15_12-30-45.jpg",
		"signal-2024-03-15-12-30-45-678.jpg",
		"Screenshot 2024-03-15 123045.png",
		"2024-03-15 12-30-45.mkv",
		"2024-03-15 12.30.45.jpg" })
	{
		CAPTURE(name);
		REQUIRE(earliestFileDate(name, {}, {}) == expected);
	}

	REQUIRE(earliestFileDate("PXL_20240315_123045678.MP.jpg", {}, {}) == QDateTime{ expected.date(), expected.time(), QTimeZone::UTC });
}

TEST_CASE("earliestFileDate: names without a plausible date and time", "[utils]")
{
	for (const char* name : {
		"",
		"DSC_0123.jpg",
		"IMG-20240315-WA0001.jpg", // no time
		"VID_2024031512304.mp4", // 13 digits
		"120240315123045.jpg", // the date starts inside a longer number
		"2024-0315_123045.jpg", // mismatched date separators
		"VID_20241315123045.mp4", // month 13
		"VID_20240315253045.mp4", // hour 25
		"VID_19961231235959.mp4" })
	{
		CAPTURE(name);
		REQUIRE_FALSE(earliestFileDate(name, {}, {}).isValid());
	}
}

TEST_CASE("earliestFileDate: the earliest plausible date of the name and the file times", "[utils]")
{
	const QString datedName = "IMG_20240315_123045.jpg";
	const QDateTime inName{ QDate{ 2024, 3, 15 }, QTime{ 12, 30, 45 } };
	const QDateTime earlier = inName.addDays(-10);
	const QDateTime later = inName.addDays(10);
	const QDateTime bogus{ QDate{ 1996, 12, 31 }, QTime{ 23, 59, 59 } };
	const QDateTime firstPlausible{ QDate{ 1997, 1, 1 }, QTime{ 0, 0 } };

	REQUIRE(earliestFileDate(datedName, later, later) == inName);
	REQUIRE(earliestFileDate(datedName, later, earlier) == earlier);
	REQUIRE(earliestFileDate("a.jpg", later, earlier) == earlier);
	REQUIRE(earliestFileDate("a.jpg", earlier, later) == earlier);

	REQUIRE(earliestFileDate("a.jpg", bogus, later) == later);
	REQUIRE(earliestFileDate("a.jpg", later, bogus) == later);
	REQUIRE(earliestFileDate("a.jpg", firstPlausible, later) == firstPlausible);
	REQUIRE_FALSE(earliestFileDate("a.jpg", bogus, bogus).isValid());
}

TEST_CASE("filesAreIdentical: every byte across chunk boundaries", "[utils]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QDir d(dir.path());

	// Spans several comparison chunks.
	QByteArray content(1536 * 1024 + 7, 'a');
	writeFile(d.filePath("a.bin"), content);
	writeFile(d.filePath("same.bin"), content);
	REQUIRE(filesAreIdentical(d.filePath("a.bin"), d.filePath("same.bin")));

	content.back() = 'b';
	writeFile(d.filePath("lastByte.bin"), content);
	REQUIRE_FALSE(filesAreIdentical(d.filePath("a.bin"), d.filePath("lastByte.bin")));

	content.chop(1);
	writeFile(d.filePath("shorter.bin"), content);
	REQUIRE_FALSE(filesAreIdentical(d.filePath("a.bin"), d.filePath("shorter.bin")));
}

TEST_CASE("isSupportedVideoFile / isSupportedImageFile: by suffix case-insensitively", "[utils]")
{
	REQUIRE(isSupportedVideoFile("C:/v/clip.MP4"));
	REQUIRE(isSupportedImageFile("C:/p/photo.JPEG"));
	REQUIRE(isSupportedImageFile("C:/p/raw.NEF"));
	REQUIRE_FALSE(isSupportedImageFile("C:/v/clip.mp4"));
	REQUIRE_FALSE(isSupportedVideoFile("C:/p/photo.jpg"));
	REQUIRE_FALSE(isSupportedMediaFile("C:/a/archive.mp4.zip"));
	REQUIRE_FALSE(isSupportedMediaFile("C:/a/noext"));
	REQUIRE(isSupportedMediaFile("C:/v/clip.mkv"));
	REQUIRE(isSupportedMediaFile("C:/p/raw.3fr"));
}

TEST_CASE("File dialog globs: every suffix is supported as its kind and the common ones come first", "[utils]")
{
	const QStringList videoGlobs = supportedVideoFileGlobs().split(' ');
	const QStringList imageGlobs = supportedImageFileGlobs().split(' ');
	REQUIRE(videoGlobs.front() == "*.mp4");
	REQUIRE(imageGlobs.front() == "*.jpg");
	REQUIRE(imageGlobs.back() == "*.srw");
	for (const QString& glob : videoGlobs)
		REQUIRE((isSupportedVideoFile(glob) && !isSupportedImageFile(glob)));
	for (const QString& glob : imageGlobs)
		REQUIRE((isSupportedImageFile(glob) && !isSupportedVideoFile(glob)));
}

TEST_CASE("firstFreePath: the plain name first; then the first counter that names nothing", "[utils]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QDir d(dir.path());

	CHECK(firstFreePath(dir.path(), "clip 0.01.02.003", ".jpg") == d.filePath("clip 0.01.02.003.jpg"));
	writeFile(d.filePath("clip 0.01.02.003.jpg"), "x");
	REQUIRE(d.mkdir("clip 0.01.02.003 (1).jpg")); // a folder takes a name as a file does
	CHECK(firstFreePath(dir.path(), "clip 0.01.02.003", ".jpg") == d.filePath("clip 0.01.02.003 (2).jpg"));
	// Another suffix is another name
	CHECK(firstFreePath(dir.path(), "clip 0.01.02.003") == d.filePath("clip 0.01.02.003"));
}

TEST_CASE("positionForFileName: unpadded hours and milliseconds without a colon", "[utils]")
{
	CHECK(positionForFileName(0) == "0.00.00.000");
	CHECK(positionForFileName(((1 * 60 + 2) * 60 + 3) * 1000 + 4) == "1.02.03.004");
}
