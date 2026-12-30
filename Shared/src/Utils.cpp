#include "Utils.h"
#include "ImageDecoding/ImageDecoding.h"
#include "MediaFiles.h"
#include "SharedSettings.h"

#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "fileoperations/centrypath.h"
#include "fileoperations/inlinerename.h"
#include "utils/desktopservices.h"
#include "utils/naturalsorting/cnaturalsorterqcollator.h"

DISABLE_COMPILER_WARNINGS
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QRegularExpression>
#include <QStringList>
#include <QTime>
#include <QTimeZone>
#include <QUrl>
#include <QWidget>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>

void clearStuckHoverIfCursorLeft(QWidget* w)
{
	if (!w->rect().contains(w->mapFromGlobal(QCursor::pos())))
	{
		w->setAttribute(Qt::WA_UnderMouse, false);
		w->update();
	}
}

QStringList pickEvenlySpacedFrames(const QDir& dir, const QStringList& files, int maxFrames)
{
	const int count = static_cast<int>(files.size());
	const int n = qMin(count, maxFrames);

	int startIdx = static_cast<int>(count * 0.1f);
	int endIdx   = static_cast<int>(count * 0.9f);
	if (endIdx - startIdx + 1 < n)
	{
		startIdx = 0;
		endIdx = count - 1;
	}

	QStringList out;
	out.reserve(n);
	for (int i = 0; i < n; ++i)
	{
		const int idx = (n == 1) ? startIdx : startIdx + i * (endIdx - startIdx) / (n - 1);
		out << dir.filePath(files[idx]);
	}
	return out;
}

bool isDirectoryOrSupportedFile(const QString& path)
{
	return QFileInfo(path).isDir() || isSupportedMediaFile(path);
}

QStringList collectFilesInDirectory(const QString& directory, bool recursive, const std::function<bool(const QString&)>& filterPredicate)
{
	QStringList files;
	QDirIterator it(directory, QDir::Files, recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);
	while (it.hasNext())
	{
		it.next();
		if (filterPredicate(it.filePath()))
			files.push_back(it.filePath());
	}
	return files;
}

bool hasSupportedPaths(const QMimeData* mime)
{
	for (const QUrl& url : mime->urls())
	{
		if (const QString path = url.toLocalFile(); isDirectoryOrSupportedFile(path))
			return true;
	}
	return false;
}

QStringList supportedPaths(const QMimeData* mime)
{
	QStringList paths;
	for (const QUrl& url : mime->urls())
	{
		if (const QString path = url.toLocalFile(); isDirectoryOrSupportedFile(path))
			paths.push_back(path);
	}
	return paths;
}

QStringList droppedFilesWithFolderImages(const QMimeData* mime)
{
	QStringList paths;
	for (const QUrl& url : mime->urls())
	{
		if (!url.isLocalFile())
			continue;
		const QString localPath = url.toLocalFile();
		if (!QFileInfo(localPath).isDir())
		{
			paths.push_back(localPath);
			continue;
		}
		QStringList folderImages = collectFilesInDirectory(localPath, /*recursive=*/true, isSupportedImageFile);
		std::ranges::sort(folderImages, &NaturalSort::lessCaseSensitive);
		paths += folderImages;
	}
	return paths;
}

bool filesAreIdentical(const QString& pathA, const QString& pathB)
{
	if (QFileInfo(pathA).size() != QFileInfo(pathB).size())
		return false;

	QFile fileA(pathA);
	QFile fileB(pathB);
	if (!fileA.open(QIODevice::ReadOnly) || !fileB.open(QIODevice::ReadOnly))
		return false;

	// Files of equal size but different content usually differ early.
	constexpr qint64 chunkSize = 512 * 1024;
	while (!fileA.atEnd())
	{
		if (fileA.read(chunkSize) != fileB.read(chunkSize))
			return false;
	}
	return true;
}

bool deleteFolderRecursivelyIfPresent(const QString& folderPath)
{
	if (folderPath.isEmpty())
		return false;

	const QFileInfo info(folderPath);
	if (!info.exists() && !info.isSymLink())
		return true;
	if (!info.isDir())
		return false;
	return QDir(folderPath).removeRecursively();
}

bool renameInPlace(const QString& path, const QString& newName)
{
	const std::optional<CEntryPath> source = parseOperationPath(path);
	assert_and_return_r(source && !source->isRoot(), false);

	const InlineRenameStatus status = inlineRename(*source, newName, InlineRenameReplacement::Never).status;
	return status == InlineRenameStatus::Renamed || status == InlineRenameStatus::NothingToDo;
}

static const QStringList FRAME_IMAGE_SUFFIXES { "jpg", "jpeg", "tif", "tiff", "png" };

bool isFrameImageFile(const QString& fileName)
{
	return FRAME_IMAGE_SUFFIXES.contains(QFileInfo(fileName).suffix(), Qt::CaseInsensitive);
}

QStringList listFrameImageFiles(const QDir& dir)
{
	static const QStringList frameImageGlobs = suffixesToGlobs(FRAME_IMAGE_SUFFIXES).split(' ');
	return dir.entryList(frameImageGlobs, QDir::Files, QDir::Name);
}

// Invalid when the name has no date and time, or a date without a time.
static QDateTime dateFromFileName(const QString& fileName)
{
	// yyyy MM dd HH mm ss; \2 and \6: the same separator, or none, throughout the date and throughout the time
	static const QRegularExpression re(R"((?<!\d)(\d{4})([-_.]?)(\d\d)\2(\d\d)[-_. T]?(\d\d)([-_.]?)(\d\d)\6(\d\d))");
	const QRegularExpressionMatch match = re.match(fileName);
	if (!match.hasMatch())
		return {};

	const auto number = [&match](int group) { return match.capturedView(group).toInt(); };
	const QTime time{ number(5), number(7), number(8) };
	// QDateTime would replace an invalid time with midnight
	if (!time.isValid())
		return {};

	// Pixel phones name files in UTC
	const auto timeZone = fileName.startsWith("PXL_") ? QTimeZone::UTC : QTimeZone::LocalTime;
	return QDateTime{ QDate{ number(1), number(3), number(4) }, time, timeZone };
}

QDateTime earliestFileDate(const QString& fileName, const QDateTime& creationTime, const QDateTime& modificationTime)
{
	// An earlier year is a placeholder: an unset camera clock, a zero timestamp.
	constexpr int firstPlausibleYear = 1997;

	// Copying a file resets its creation time, editing it in place resets its modification time.
	QDateTime earliest;
	for (const QDateTime& date : { dateFromFileName(fileName), creationTime, modificationTime })
	{
		if (date.isValid() && date.date().year() >= firstPlausibleYear && (!earliest.isValid() || date < earliest))
			earliest = date;
	}
	return earliest;
}

QString positionForFileName(qint64 positionMs)
{
	return QTime::fromMSecsSinceStartOfDay(static_cast<int>(positionMs)).toString("h.mm.ss.zzz");
}

QString firstFreePath(const QString& folder, const QString& stem, const QString& suffix)
{
	for (int copyIndex = 0; ; ++copyIndex)
	{
		const QString numberedSuffix = copyIndex == 0 ? QString{} : QString(" (%1)").arg(copyIndex);
		const QString candidatePath = QDir{ folder }.filePath(stem + numberedSuffix + suffix);
		if (!QFileInfo::exists(candidatePath))
			return candidatePath;
	}
}

void reportMissingFile(QWidget* parent, const QString& path)
{
	QMessageBox::warning(parent, QObject::tr("File not found"), QObject::tr("This file or folder no longer exists:\n") + path);
}

void openInSystemApp(QWidget* parent, const QString& path)
{
	if (!QFileInfo::exists(path))
	{
		reportMissingFile(parent, path);
		return;
	}

	// The failure may be reported after parent is gone
	openUrl(QUrl::fromLocalFile(path), [parent = QPointer<QWidget>{ parent }, path] {
		QMessageBox::warning(parent, QObject::tr("Error"), QObject::tr("Could not open this file:\n%1").arg(QDir::toNativeSeparators(path)));
	});
}

namespace {

struct RawRenderingSettingValue
{
	ImageDecoding::RawRendering rawRendering;
	const char* value;
};

constexpr RawRenderingSettingValue RawRenderingSettingValues[]{
	{ ImageDecoding::RawRendering::EmbeddedPreview, "embeddedPreview" },
	{ ImageDecoding::RawRendering::HalfSize,        "halfSize" },
	{ ImageDecoding::RawRendering::Full,            "full" },
};

std::optional<ImageDecoding::RawRendering> rawRenderingFromSettingValue(const QString& value)
{
	const auto entry = std::ranges::find_if(RawRenderingSettingValues, [&](const RawRenderingSettingValue& e) { return value == QLatin1StringView{ e.value }; });
	return entry != std::end(RawRenderingSettingValues) ? std::optional{ entry->rawRendering } : std::nullopt;
}

} // namespace

ImageDecoding::RawRendering rawRenderingSetting()
{
	const QString stored = sharedSettings().value(Settings::RawRendering, Defaults::RawRendering).toString();
	// An unknown stored value means the default
	return rawRenderingFromSettingValue(stored).value_or(*rawRenderingFromSettingValue(Defaults::RawRendering));
}

void saveRawRenderingSetting(ImageDecoding::RawRendering rawRendering)
{
	const auto entry = std::ranges::find(RawRenderingSettingValues, rawRendering, &RawRenderingSettingValue::rawRendering);
	assert_and_return_r(entry != std::end(RawRenderingSettingValues), );
	sharedSettings().setValue(Settings::RawRendering, QString::fromLatin1(entry->value));
}

bool colorManagementSetting()
{
	return sharedSettings().value(Settings::ColorManagement, Defaults::ColorManagement).toBool();
}
