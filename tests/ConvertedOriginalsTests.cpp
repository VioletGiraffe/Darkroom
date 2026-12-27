#include "../Quickroom/src/BatchConvert/ConvertedOriginals.h"
#include "TestHelpers.h"
#include "compiler/compiler_warnings_control.h"
#include "fs.hpp"       // thin_io
#include "qt_paths.hpp" // thin_io

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
RESTORE_COMPILER_WARNINGS

using namespace BatchConvert;

namespace {

// The result of converting sourcePath as it is now
[[nodiscard]] TargetResult written(const QString& sourcePath, const QString& targetPath)
{
	const auto times = thin_io::get_times(thin_io::native_path(sourcePath).data());
	REQUIRE(times);
	return { .target = { .sourcePath = sourcePath, .targetPath = targetPath }, .sourceBytes = QFileInfo{ sourcePath }.size(), .sourceModified = times->last_write };
}

[[nodiscard]] QStringList keptPaths(const ConvertedOriginals& originals)
{
	QStringList paths;
	for (const KeptOriginal& kept : originals.kept)
	{
		REQUIRE_FALSE(kept.reason.isEmpty());
		paths.push_back(kept.path);
	}
	return paths;
}

// A link to folder that needs no privilege on Windows
void linkFolder(const QString& linkPath, const QString& folder)
{
#ifdef _WIN32
	constexpr auto type = thin_io::link_type::junction;
#else
	constexpr auto type = thin_io::link_type::symbolic_link;
#endif
	const thin_io::native_string target{ thin_io::native_path(QDir::toNativeSeparators(folder)).data() };
	REQUIRE(thin_io::create_link(thin_io::native_path(linkPath).data(), { .type = type, .target = target }));
}

} // namespace

TEST_CASE("BatchConvert::findConvertedOriginals: only originals written without a problem", "[batchconvert]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const auto result = [&](const QString& name) {
		return written(writeFile(dir.filePath(name + ".png"), "original"), writeFile(dir.filePath(name + ".jpg"), "output"));
	};

	const TargetResult good = result("good");
	TargetResult withProblem = result("problem"), failed = result("failed"), skipped = result("skipped"), cancelled = result("cancelled");
	withProblem.problem = "damaged";
	failed.ending = Ending::Failed;
	skipped.ending = Ending::Skipped;
	cancelled.ending = Ending::Cancelled;
	const QString replacedPath = writeFile(dir.filePath("replaced.jpg"), "output");
	TargetResult replaced = written(replacedPath, replacedPath);
	replaced.target.replacesSource = true;

	const ConvertedOriginals originals = findConvertedOriginals({ withProblem, good, failed, skipped, cancelled, replaced });
	REQUIRE(originals.deletable == QStringList{ good.target.sourcePath });
	REQUIRE(originals.kept.empty());
}

TEST_CASE("BatchConvert::findConvertedOriginals: an output under another path is not deletable", "[batchconvert]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	REQUIRE(QDir{ dir.path() }.mkdir("photos"));
	linkFolder(dir.filePath("link"), dir.filePath("photos"));

	// b.jpg was overwritten through the link by a.png's output, c.jpg by its own
	const QString a = writeFile(dir.filePath("photos/a.png"), "a");
	const QString b = writeFile(dir.filePath("photos/b.jpg"), "b");
	const QString c = writeFile(dir.filePath("photos/c.jpg"), "c");
	writeFile(dir.filePath("photos/b (2).jpg"), "b2");
	const ConvertedOriginals originals = findConvertedOriginals(
		{ written(a, dir.filePath("link/b.jpg")), written(b, dir.filePath("link/b (2).jpg")), written(c, dir.filePath("link/c.jpg")) });
	REQUIRE(originals.deletable == QStringList{ a });
	REQUIRE(keptPaths(originals) == QStringList{ b, c });
}

TEST_CASE("BatchConvert::findConvertedOriginals: originals whose outputs are one file are kept", "[batchconvert]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	REQUIRE(QDir{ dir.path() }.mkdir("photos"));
	linkFolder(dir.filePath("link"), dir.filePath("photos"));

	const QString a = writeFile(dir.filePath("photos/a.png"), "a"), aTiff = writeFile(dir.filePath("photos/a.tif"), "tiff");
	const QString b = writeFile(dir.filePath("photos/b.png"), "b");
	writeFile(dir.filePath("photos/a.jpg"), "output");
	const ConvertedOriginals originals = findConvertedOriginals({ written(a, dir.filePath("photos/a.jpg")), written(aTiff, dir.filePath("link/a.jpg")),
		written(b, writeFile(dir.filePath("photos/b.jpg"), "output")) });
	REQUIRE(originals.deletable == QStringList{ b });
	REQUIRE(keptPaths(originals) == QStringList{ a, aTiff });
}

TEST_CASE("BatchConvert::findConvertedOriginals: an original is kept when its output is missing or it changed since", "[batchconvert]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const auto convert = [&](const QString& name) {
		return written(writeFile(dir.filePath(name + ".png"), "original"), writeFile(dir.filePath(name + ".jpg"), "output"));
	};
	const TargetResult good = convert("good"), outputMissing = convert("missing"), resized = convert("resized"), retouched = convert("retouched"), moved = convert("moved");

	REQUIRE(QFile::remove(outputMissing.target.targetPath));
	writeFile(resized.target.sourcePath, "a longer original");
	REQUIRE(thin_io::set_times(thin_io::native_path(resized.target.sourcePath).data(), { .last_write = resized.sourceModified }));
	REQUIRE(thin_io::set_times(thin_io::native_path(retouched.target.sourcePath).data(), { .last_write = { .seconds = retouched.sourceModified.seconds + 3600 } }));
	REQUIRE(QFile::remove(moved.target.sourcePath));

	const ConvertedOriginals originals = findConvertedOriginals({ outputMissing, good, resized, retouched, moved });
	REQUIRE(originals.deletable == QStringList{ good.target.sourcePath });
	REQUIRE(keptPaths(originals)
		== QStringList{ outputMissing.target.sourcePath, resized.target.sourcePath, retouched.target.sourcePath, moved.target.sourcePath });
}
