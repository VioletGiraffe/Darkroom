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
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>
#include <QWidget>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <utility>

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

void acceptDropAsCopy(QDropEvent* event)
{
	if (!event->possibleActions().testFlag(Qt::CopyAction))
	{
		event->ignore();
		return;
	}
	event->setDropAction(Qt::CopyAction);
	event->accept();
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

QString pathComparisonKey(const QString& path)
{
	// Callers that must see through aliases canonicalize their shared root before using this lexical key.
	return QDir::cleanPath(QDir::fromNativeSeparators(path)).toLower();
}

bool isPathAtOrUnder(const QString& path, const QStringList& roots)
{
	if (path.isEmpty())
		return false;

	const QString key = pathComparisonKey(path);
	return std::any_of(roots.cbegin(), roots.cend(), [&key](const QString& root) {
		if (root.isEmpty())
			return false;
		const QString rootKey = pathComparisonKey(root);
		return key == rootKey || key.startsWith(rootKey + '/');
	});
}

std::optional<QString> pathRelativeTo(const QString& path, const QString& root)
{
	if (!isPathAtOrUnder(path, { root }))
		return std::nullopt;

	// By segment count: lowercasing can change a key's length.
	const QStringList segments = QDir::cleanPath(QDir::fromNativeSeparators(path)).split('/');
	const qsizetype rootDepth = pathComparisonKey(root).count('/') + 1;
	return segments.mid(rootDepth).join('/');
}

PathMoveLookup::PathMoveLookup(std::vector<PathMove> moves) : _moves(std::move(moves))
{
	for (size_t i = 0; i < _moves.size(); ++i)
		if (const QString key = pathComparisonKey(_moves[i].from); !key.isEmpty() && !_firstMoveByKey.contains(key))
			_firstMoveByKey.insert(key, i);
}

QString PathMoveLookup::pathAfterMoves(const QString& path) const
{
	if (_moves.empty() || path.isEmpty())
		return path;

	// The path, then each folder above it
	std::optional<size_t> firstMove;
	QString key = pathComparisonKey(path);
	for (qsizetype length = key.size(); length > 0; length = key.lastIndexOf('/'))
	{
		key.truncate(length);
		if (const auto found = _firstMoveByKey.constFind(key); found != _firstMoveByKey.cend())
			firstMove = std::min(*found, firstMove.value_or(*found));
	}
	if (!firstMove)
		return path;

	const PathMove& move = _moves[*firstMove];
	const std::optional<QString> relative = pathRelativeTo(path, move.from);
	assert_and_return_r(relative.has_value(), path);
	return relative->isEmpty() ? move.to : move.to + '/' + *relative;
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

QDateTime parseTrailingTimestamp(const QString& text)
{
	static const QRegularExpression re(R"((\d{14})\d*$)");
	const QRegularExpressionMatch match = re.match(text);
	if (!match.hasMatch())
		return {};

	const QDateTime dt = QDateTime::fromString(match.captured(1), "yyyyMMddHHmmss");
	if (!dt.isValid())
		return {};

	// Guards against an unrelated 14+ digit trailing run (e.g. a device serial) that
	// happens to parse as a syntactically valid date.
	const int year = dt.date().year();
	if (year < 1990 || year > QDate::currentDate().year() + 1)
		return {};

	return dt;
}

QDateTime getSourceFileDate(const QString& sourcePath, const QString& folderPath)
{
	if (!sourcePath.isEmpty())
	{
		const QDateTime fromName = parseTrailingTimestamp(QFileInfo(sourcePath).completeBaseName());
		if (fromName.isValid())
			return fromName;

		const QFileInfo sourceInfo(sourcePath);
		if (sourceInfo.exists())
		{
			const QDateTime birth = sourceInfo.birthTime();
			return birth.isValid() ? birth : sourceInfo.lastModified();
		}
	}

	const QFileInfo folderInfo(folderPath);
	const QDateTime birth = folderInfo.birthTime();
	return birth.isValid() ? birth : folderInfo.lastModified();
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
