#include "LibavLibraries.h"

DISABLE_COMPILER_WARNINGS
extern "C" {
#include <libswresample/version_major.h>
}
#include <QCoreApplication>
#include <QFileInfo>
#include <QLibrary>
#include <QLibraryInfo>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <array>
#include <iterator>

namespace {

struct LibraryFile
{
	const char* name;
	int majorVersion;
};

// The file names carry the major versions of the headers this build uses, as FFmpeg names its libraries: another major is not found.
// Dependencies before their users: Windows' LoadLibrary with a full path looks for a DLL's dependencies in the standard folders, not beside it,
// but reuses a library already loaded under the same name. avcodec depends on swresample, which nothing here calls.
constexpr LibraryFile LibraryFiles[]{
	{ "avutil", LIBAVUTIL_VERSION_MAJOR },
	{ "swresample", LIBSWRESAMPLE_VERSION_MAJOR },
	{ "avcodec", LIBAVCODEC_VERSION_MAJOR },
	{ "avformat", LIBAVFORMAT_VERSION_MAJOR },
	{ "swscale", LIBSWSCALE_VERSION_MAJOR },
};

QString libraryFileName(const LibraryFile& library)
{
#if defined(Q_OS_WIN)
	return QStringLiteral("%1-%2.dll").arg(QLatin1StringView{ library.name }).arg(library.majorVersion);
#elif defined(Q_OS_MACOS)
	return QStringLiteral("lib%1.%2.dylib").arg(QLatin1StringView{ library.name }).arg(library.majorVersion);
#else
	return QStringLiteral("lib%1.so.%2").arg(QLatin1StringView{ library.name }).arg(library.majorVersion);
#endif
}

// Where Qt's FFmpeg plugin finds them: a deployed app's own folder first, then the Qt installation it runs from.
// Never a bare name: a system FFmpeg of the same major version could be found first.
QStringList libraryFolders()
{
	const QString appFolder = QCoreApplication::applicationDirPath();
#if defined(Q_OS_WIN)
	return { appFolder, QLibraryInfo::path(QLibraryInfo::BinariesPath) };
#elif defined(Q_OS_MACOS)
	return { appFolder + QStringLiteral("/../Frameworks"), QLibraryInfo::path(QLibraryInfo::LibrariesPath) };
#else
	return { appFolder + QStringLiteral("/../lib"), QLibraryInfo::path(QLibraryInfo::LibrariesPath) };
#endif
}

LibavLibraries load()
{
	LibavLibraries libav;

	const QStringList folders = libraryFolders();
	const QString probeFileName = libraryFileName(LibraryFiles[0]);
	const auto folder = std::ranges::find_if(folders, [&](const QString& candidate) { return QFileInfo::exists(candidate + '/' + probeFileName); });
	if (folder == folders.end())
	{
		libav.unavailableReason = QStringLiteral("%1 is in none of %2: Qt's FFmpeg is missing, or its major version differs from the headers'")
			.arg(probeFileName, folders.join(QStringLiteral(", ")));
		return libav;
	}

	// Never unloaded: the function pointers must stay valid for the process
	static std::array<QLibrary, std::size(LibraryFiles)> libraries;
	for (size_t i = 0; i < libraries.size(); ++i)
	{
		libraries[i].setFileName(*folder + '/' + libraryFileName(LibraryFiles[i]));
		if (!libraries[i].load())
		{
			libav.unavailableReason = libraries[i].errorString();
			return libav;
		}
	}

	const auto library = [](const char* name) -> QLibrary& {
		const auto file = std::ranges::find_if(LibraryFiles, [&](const LibraryFile& candidate) { return qstrcmp(candidate.name, name) == 0; });
		return libraries[static_cast<size_t>(std::distance(std::begin(LibraryFiles), file))];
	};
#define LIBAV_RESOLVE(libraryName, function) \
	libav.function = reinterpret_cast<decltype(libav.function)>(library(#libraryName).resolve(#function)); \
	if (!libav.function) \
	{ \
		libav.unavailableReason = QStringLiteral("%1 has no %2").arg(library(#libraryName).fileName(), QLatin1StringView{ #function }); \
		return libav; \
	}
	LIBAV_FUNCTIONS(LIBAV_RESOLVE)
#undef LIBAV_RESOLVE
	return libav;
}

} // namespace

const LibavLibraries& loadLibavLibraries()
{
	static const LibavLibraries libav = load();
	return libav;
}
