#include "MediaFiles.h"
#include "ImageDecoding/ImageDecoding.h"

#include "compiler/compiler_warnings_control.h"
#include "container/static_flat_map.hpp"
#include "filesystem_types.hpp" // thin_io
#include "qt_paths.hpp"         // thin_io

DISABLE_COMPILER_WARNINGS
#include <QFileInfo>
#include <QStringList>
#include <QStringView>
RESTORE_COMPILER_WARNINGS

#include <array>
#include <iterator>
#include <span>
#include <string_view>
#include <utility>

static constexpr std::u16string_view VIDEO_SUFFIXES[]{
	u"mp4", u"m4v", u"mov", u"avi", u"mkv", u"flv", u"webm", u"wmv", u"mpg", u"mpeg", u"vob", u"m2ts", u"mts", u"ts"
};

// Formats the deployed Qt image plugins decode. The camera raws are supported too: ImageDecoding::RawFileSuffixes
static constexpr std::u16string_view NON_RAW_IMAGE_SUFFIXES[]{ u"jpg", u"jpeg", u"jfif", u"png", u"tif", u"tiff", u"webp", u"gif", u"bmp", u"svg" };

static constexpr static_flat_map KIND_BY_SUFFIX{ [] {
	std::array<std::pair<std::u16string_view, EntryKind>, std::size(VIDEO_SUFFIXES) + std::size(NON_RAW_IMAGE_SUFFIXES) + ImageDecoding::RawFileSuffixes.size()> kinds;
	auto next = kinds.begin();
	for (const std::u16string_view suffix : VIDEO_SUFFIXES)
		*next++ = { suffix, EntryKind::Video };
	for (const std::u16string_view suffix : NON_RAW_IMAGE_SUFFIXES)
		*next++ = { suffix, EntryKind::Image };
	for (const std::u16string_view suffix : ImageDecoding::RawFileSuffixes)
		*next++ = { suffix, EntryKind::Image };
	return kinds;
}() };

// Video or Image by the path's suffix; nullopt when it is not supported
static std::optional<EntryKind> supportedFileKind(const QString& filePath)
{
	const QString suffix = QFileInfo(filePath).suffix().toLower();
	const EntryKind* const kind = KIND_BY_SUFFIX.find_value(std::u16string_view{ QStringView{ suffix } });
	return kind ? std::optional{ *kind } : std::nullopt;
}

static QStringList toStringList(std::span<const std::u16string_view> suffixes)
{
	QStringList list;
	for (const std::u16string_view suffix : suffixes)
		list.push_back(QStringView{ suffix }.toString());
	return list;
}

QString suffixesToGlobs(const QStringList& suffixes)
{
	return QStringLiteral("*.") + suffixes.join(QStringLiteral(" *."));
}

bool isSupportedVideoFile(const QString& filePath)
{
	return supportedFileKind(filePath) == EntryKind::Video;
}

bool isSupportedImageFile(const QString& filePath)
{
	return supportedFileKind(filePath) == EntryKind::Image;
}

QString supportedVideoFileGlobs()
{
	static const QString globs = suffixesToGlobs(toStringList(VIDEO_SUFFIXES));
	return globs;
}

QString supportedImageFileGlobs()
{
	static const QString globs = suffixesToGlobs(toStringList(NON_RAW_IMAGE_SUFFIXES) + toStringList(ImageDecoding::RawFileSuffixes.keys()));
	return globs;
}

bool isSupportedMediaFile(const QString& filePath)
{
	return supportedFileKind(filePath).has_value();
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
	std::optional<EntryKind> kind;
	if (status.attributes.kind == thin_io::entry_kind::directory)
		kind = EntryKind::Folder;
	else if (status.attributes.kind == thin_io::entry_kind::regular_file)
		kind = supportedFileKind(name);
	if (!kind)
		return std::nullopt;
	return ListedMediaEntry{ .name = std::move(name), .kind = *kind, .status = &status, .isLink = listed.attributes.is_link };
}
