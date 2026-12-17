#include "MediaFiles.h"
#include "ImageDecoding/ImageDecoding.h"

#include "compiler/compiler_warnings_control.h"
#include "filesystem_types.hpp" // thin_io
#include "qt_paths.hpp"         // thin_io

DISABLE_COMPILER_WARNINGS
#include <QFileInfo>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <utility>

static const QStringList SUPPORTED_VIDEO_SUFFIXES {
	"mp4", "m4v", "mov", "avi", "mkv", "flv", "webm", "wmv", "mpg", "mpeg", "vob", "m2ts", "mts", "ts"
};

// Formats the deployed Qt image plugins decode, then the camera raws
static const QStringList SUPPORTED_IMAGE_SUFFIXES = QStringList{ "jpg", "jpeg", "jfif", "png", "tif", "tiff", "webp", "gif", "bmp", "svg" }
	+ ImageDecoding::rawFileSuffixes();

QString suffixesToGlobs(const QStringList& suffixes)
{
	return QStringLiteral("*.") + suffixes.join(QStringLiteral(" *."));
}

bool isSupportedVideoFile(const QString& filePath)
{
	return SUPPORTED_VIDEO_SUFFIXES.contains(QFileInfo(filePath).suffix().toLower());
}

bool isSupportedImageFile(const QString& filePath)
{
	return SUPPORTED_IMAGE_SUFFIXES.contains(QFileInfo(filePath).suffix().toLower());
}

QString supportedVideoFileGlobs()
{
	static const QString globs = suffixesToGlobs(SUPPORTED_VIDEO_SUFFIXES);
	return globs;
}

QString supportedImageFileGlobs()
{
	static const QString globs = suffixesToGlobs(SUPPORTED_IMAGE_SUFFIXES);
	return globs;
}

bool isSupportedMediaFile(const QString& filePath)
{
	return isSupportedVideoFile(filePath) || isSupportedImageFile(filePath);
}

std::optional<ListedMediaEntry> classifyListedEntry(const thin_io::directory_entry& listed)
{
	QString name = thin_io::to_qstring(listed.name);
	bool hidden = listed.attributes.hidden;
#ifndef _WIN32
	hidden = hidden || name.startsWith(u'.'); // thin_io never infers hidden from the name
#endif
	if (hidden || (listed.attributes.is_link && !listed.link_target))
		return std::nullopt;

	const thin_io::entry_status& status = listed.attributes.is_link ? *listed.link_target : listed;
	EntryKind kind;
	if (status.attributes.kind == thin_io::entry_kind::directory)
		kind = EntryKind::Folder;
	else if (status.attributes.kind != thin_io::entry_kind::regular_file)
		return std::nullopt;
	else if (isSupportedImageFile(name))
		kind = EntryKind::Image;
	else if (isSupportedVideoFile(name))
		kind = EntryKind::Video;
	else
		return std::nullopt;
	return ListedMediaEntry{ .name = std::move(name), .kind = kind, .status = &status, .isLink = listed.attributes.is_link };
}
