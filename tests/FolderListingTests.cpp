#include "FolderListing.h"
#include "TestHelpers.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QStringList>
#include <QTemporaryDir>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <vector>

TEST_CASE("listFolder and precedesInOrder: the two kinds of date", "[folder-listing]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());

	const auto writeFileModifiedIn = [&dir](const QString& name, int year) {
		QFile file(writeFile(QDir(dir.path()).filePath(name), "x"));
		REQUIRE(file.open(QIODevice::ReadWrite));
		REQUIRE(file.setFileTime(QDateTime{ QDate{ year, 6, 1 }, QTime{ 12, 0 } }, QFileDevice::FileModificationTime));
	};
	writeFileModifiedIn("IMG_20050607_080910.jpg", 2020);
	writeFileModifiedIn("b.jpg", 2010);
	writeFileModifiedIn("a.jpg", 2015);

	std::vector<FolderEntry> entries = listFolder(dir.path()).value();
	const auto namesInOrder = [&entries](const SortOrder& order) {
		std::ranges::sort(entries, [&order](const FolderEntry& a, const FolderEntry& b) { return precedesInOrder(a, b, order); });
		QStringList names;
		for (const FolderEntry& entry : entries)
			names.push_back(entry.name);
		return names;
	};

	REQUIRE(namesInOrder({ .sortBy = SortBy::Date, .dateKind = DateKind::Created }) == QStringList{ "IMG_20050607_080910.jpg", "b.jpg", "a.jpg" });
	REQUIRE(namesInOrder({ .sortBy = SortBy::Date, .dateKind = DateKind::Modified }) == QStringList{ "b.jpg", "a.jpg", "IMG_20050607_080910.jpg" });
	REQUIRE(namesInOrder({ .sortBy = SortBy::Date, .dateKind = DateKind::Modified, .descending = true }) == QStringList{ "IMG_20050607_080910.jpg", "a.jpg", "b.jpg" });
}
