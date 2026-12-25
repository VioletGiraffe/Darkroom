#pragma once

#include "compiler/compiler_warnings_control.h"
#include "container/flat_map.hpp"
#include "container/static_flat_map.hpp"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QIcon>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <string_view>

// Quickroom's per-format icons from res/filetypes, the ones the installer associates with each type.
namespace FileTypeIcons
{
	// Keys: image formats as QImageReader::format names them, and lowercase file suffixes. Values: icon file stems.
	inline constexpr auto ICON_STEMS = make_static_flat_map<std::string_view, std::string_view>({
		{ "jpeg", "jpg" }, { "png", "png" }, { "webp", "webp" }, { "tiff", "tiff" }, { "gif", "gif" }, { "bmp", "bmp" },
		{ "svg", "svg" }, { "svgz", "svg" }, { "jpg", "jpg" }, { "jfif", "jpg" }, { "tif", "tiff" },
		{ "3fr", "3fr" }, { "ari", "ari" }, { "arq", "arq" }, { "arw", "arw" }, { "bay", "bay" }, { "cr2", "cr2" }, { "cr3", "cr3" },
		{ "crw", "crw" }, { "dcr", "dcr" }, { "dng", "dng" }, { "erf", "erf" }, { "fff", "fff" }, { "iiq", "iiq" },
		{ "k25", "k25" }, { "kdc", "kdc" }, { "mdc", "mdc" }, { "mef", "mef" }, { "mos", "mos" }, { "mrw", "mrw" },
		{ "nef", "nef" }, { "nefx", "nefx" }, { "nrw", "nrw" }, { "orf", "orf" }, { "pef", "pef" }, { "raf", "raf" },
		{ "raw", "raw" }, { "rw2", "rw2" }, { "rwl", "rwl" }, { "sr2", "sr2" }, { "srf", "srf" }, { "srw", "srw" },
		{ "mp4", "mp4" }, { "m4v", "mp4" }, { "mov", "mov" }, { "avi", "avi" }, { "mkv", "mkv" }, { "flv", "flv" },
		{ "webm", "webm" }, { "wmv", "wmv" }, { "mpg", "mpg" }, { "mpeg", "mpg" }, { "vob", "vob" }, { "m2ts", "mts" },
		{ "mts", "mts" }, { "ts", "mts" },
	});

	// Null for a type without an icon.
	[[nodiscard]] inline QIcon forType(const QByteArray& type)
	{
		const std::string_view* const stem = ICON_STEMS.find_value(std::string_view{ type });
		if (!stem)
			return {};

		// Loaded once per icon, on first use: QIcon needs the application object and reads every size of the file.
		static flat_map<std::string_view, QIcon> loaded;
		if (const QIcon* const icon = loaded.find_value(*stem))
			return *icon;
		return loaded.try_emplace(*stem, QStringLiteral(":/filetypes/%1.ico").arg(QString::fromLatin1(*stem))).first.value();
	}
}
