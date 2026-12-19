#include "SystemFileCache.h"

#if defined _WIN32 || defined __linux__

DISABLE_COMPILER_WARNINGS
#include <QFileInfo>
#include <QProcess>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <random>

namespace {

constexpr qint64 evictionBytes = qint64{ driveCacheEvictionMiB } << 20;
constexpr qint64 evictionChunkBytes = 1 << 20; // a multiple of the sector size, as Windows requires of reads past the file cache

QString storedDriveCacheEvictionFile;
QStringList storedRemountCommand; // the program, then its arguments; empty: the platform's purge

// Defined per platform below
QString readPastFileCache(const QString& path);
QString purgeFileCache(const std::vector<QString>& files);

// Whole chunks of the file, evictionBytes in all, in a random order: on the 8500T's drive, a sequential read leaves the regions read before it cached
std::vector<qint64> evictionChunkOffsets(const QString& path)
{
	static std::mt19937 random{ std::random_device{}() };
	std::vector<qint64> offsets(static_cast<size_t>(QFileInfo{ path }.size() / evictionChunkBytes));
	for (size_t i = 0; i < offsets.size(); ++i)
		offsets[i] = static_cast<qint64>(i) * evictionChunkBytes;
	std::ranges::shuffle(offsets, random);
	offsets.resize(static_cast<size_t>(evictionBytes / evictionChunkBytes));
	return offsets;
}

QString storeColdSettings(const QString& driveCacheEvictionFile, const QStringList& remountCommand)
{
	if (const QFileInfo info{ driveCacheEvictionFile }; !info.isFile() || info.size() < evictionBytes)
		return QStringLiteral("--evict: %1 is not a file of at least %2 MiB").arg(driveCacheEvictionFile).arg(driveCacheEvictionMiB);
	storedDriveCacheEvictionFile = driveCacheEvictionFile;
	storedRemountCommand = remountCommand;
	return {};
}

QString runRemountCommand()
{
	QProcess process;
	process.setProcessChannelMode(QProcess::MergedChannels);
	process.start(storedRemountCommand.front(), storedRemountCommand.mid(1));
	if (!process.waitForFinished(-1) || process.exitStatus() != QProcess::NormalExit)
		return QStringLiteral("--remount: %1 failed: %2").arg(storedRemountCommand.join(' '), process.errorString());
	if (process.exitCode() != 0)
	{
		return QStringLiteral("--remount: %1 exited with code %2: %3")
			.arg(storedRemountCommand.join(' '), QString::number(process.exitCode()), QString::fromLocal8Bit(process.readAll()).trimmed());
	}
	return {};
}

} // namespace

QString fileCachePurgeDescription()
{
	return storedRemountCommand.empty() ? QStringLiteral("the file cache purged") : QStringLiteral("the files' volume remounted");
}

QString purgeSystemFileCache(const std::vector<QString>& files)
{
	if (QString error = readPastFileCache(storedDriveCacheEvictionFile); !error.isEmpty())
		return error;
	return storedRemountCommand.empty() ? purgeFileCache(files) : runRemountCommand();
}

#endif

#ifdef _WIN32

#include <Windows.h>

namespace {

QString readPastFileCache(const QString& path)
{
	const HANDLE file = CreateFileW(reinterpret_cast<const wchar_t*>(path.utf16()), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
		FILE_FLAG_NO_BUFFERING, nullptr);
	if (file == INVALID_HANDLE_VALUE)
		return QStringLiteral("Cannot open %1: %2").arg(path).arg(GetLastError());

	// Page-aligned, as FILE_FLAG_NO_BUFFERING requires of the buffer
	void* buffer = VirtualAlloc(nullptr, evictionChunkBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
	QString error = buffer ? QString{} : QStringLiteral("VirtualAlloc failed: %1").arg(GetLastError());
	for (const qint64 offset : evictionChunkOffsets(path))
	{
		if (!error.isEmpty())
			break;
		OVERLAPPED position{};
		position.Offset = static_cast<DWORD>(offset);
		position.OffsetHigh = static_cast<DWORD>(offset >> 32);
		DWORD bytesRead = 0;
		if (!ReadFile(file, buffer, static_cast<DWORD>(evictionChunkBytes), &bytesRead, &position))
			error = QStringLiteral("Reading %1 failed: %2").arg(path).arg(GetLastError());
		else if (bytesRead != evictionChunkBytes)
			error = QStringLiteral("%1 ended early").arg(path);
	}
	if (buffer)
		VirtualFree(buffer, 0, MEM_RELEASE);
	CloseHandle(file);
	return error;
}

QString enablePrivilege(HANDLE token, const wchar_t* privilegeName)
{
	TOKEN_PRIVILEGES privileges{ .PrivilegeCount = 1 };
	privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
	if (!LookupPrivilegeValueW(nullptr, privilegeName, &privileges.Privileges[0].Luid))
		return QStringLiteral("LookupPrivilegeValue(%1) failed: %2").arg(QString::fromWCharArray(privilegeName)).arg(GetLastError());

	// Returns TRUE even when the token lacks the privilege: GetLastError() is then ERROR_NOT_ALL_ASSIGNED
	const BOOL adjusted = AdjustTokenPrivileges(token, FALSE, &privileges, 0, nullptr, nullptr);
	if (!adjusted || GetLastError() == ERROR_NOT_ALL_ASSIGNED)
		return QStringLiteral("Purging the file cache requires an elevated process (Run as administrator)");
	return {};
}

QString purgeFileCache(const std::vector<QString>& /*files*/)
{
	// Undocumented: not in the SDK headers
	using NtSetSystemInformationFunction = LONG(NTAPI*)(INT informationClass, PVOID information, ULONG length);
	static const auto ntSetSystemInformation =
		reinterpret_cast<NtSetSystemInformationFunction>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetSystemInformation"));
	if (!ntSetSystemInformation)
		return QStringLiteral("ntdll.dll has no NtSetSystemInformation");

	// Trims the cache's working set: file data still mapped there is on neither list below
	if (!SetSystemFileCacheSize(static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0))
		return QStringLiteral("SetSystemFileCacheSize failed: %1").arg(GetLastError());

	constexpr INT SystemMemoryListInformation = 80;
	constexpr INT MemoryFlushModifiedList = 3; // a file written shortly before, a fresh copy of the videos for one, is still in the modified list
	constexpr INT MemoryPurgeStandbyList = 4;
	for (INT command : { MemoryFlushModifiedList, MemoryPurgeStandbyList })
	{
		if (const LONG status = ntSetSystemInformation(SystemMemoryListInformation, &command, sizeof(command)); status < 0)
			return QStringLiteral("NtSetSystemInformation(SystemMemoryListInformation, %1) failed: 0x%2").arg(command).arg(static_cast<ulong>(status), 8, 16, QChar{ '0' });
	}
	return {};
}

} // namespace

QString enableSystemFileCachePurge(const QString& driveCacheEvictionFile, const QStringList& remountCommand)
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
		return QStringLiteral("OpenProcessToken failed: %1").arg(GetLastError());

	// SetSystemFileCacheSize requires the first, the memory list commands the second
	QString error = enablePrivilege(token, SE_INCREASE_QUOTA_NAME);
	if (error.isEmpty())
		error = enablePrivilege(token, SE_PROF_SINGLE_PROCESS_NAME);
	CloseHandle(token);
	return error.isEmpty() ? storeColdSettings(driveCacheEvictionFile, remountCommand) : error;
}

#elif defined __linux__

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QFile>
RESTORE_COMPILER_WARNINGS

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace {

QString readPastFileCache(const QString& path)
{
	const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return QStringLiteral("Cannot open %1: %2").arg(path, QString::fromLocal8Bit(std::strerror(errno)));

	// Drops the pages the previous read cached, so that this one reaches the drive
	QString error;
	if (const int adviseError = ::posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED); adviseError != 0)
		error = QStringLiteral("posix_fadvise(%1) failed: %2").arg(path, QString::fromLocal8Bit(std::strerror(adviseError)));
	std::vector<char> buffer(static_cast<size_t>(evictionChunkBytes));
	for (const qint64 offset : evictionChunkOffsets(path))
	{
		if (!error.isEmpty())
			break;
		if (const ssize_t bytesRead = ::pread(fd, buffer.data(), buffer.size(), offset); bytesRead < 0)
			error = QStringLiteral("Reading %1 failed: %2").arg(path, QString::fromLocal8Bit(std::strerror(errno)));
		else if (bytesRead != evictionChunkBytes)
			error = QStringLiteral("%1 ended early").arg(path);
	}
	::close(fd);
	return error;
}

QString purgeFileCache(const std::vector<QString>& files)
{
	// POSIX_FADV_DONTNEED drops clean pages only: a file written shortly before, a fresh copy of the videos for one, still has modified pages
	::sync();
	for (const QString& path : files)
	{
		const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			return QStringLiteral("Cannot open %1: %2").arg(path, QString::fromLocal8Bit(std::strerror(errno)));
		// Returns the error number, not -1 with errno
		const int error = ::posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
		::close(fd);
		if (error != 0)
			return QStringLiteral("posix_fadvise(%1) failed: %2").arg(path, QString::fromLocal8Bit(std::strerror(error)));
	}
	return {};
}

} // namespace

QString enableSystemFileCachePurge(const QString& driveCacheEvictionFile, const QStringList& remountCommand)
{
	return storeColdSettings(driveCacheEvictionFile, remountCommand);
}

#else

QString enableSystemFileCachePurge(const QString& /*driveCacheEvictionFile*/, const QStringList& /*remountCommand*/)
{
	return QStringLiteral("Purging the file cache is implemented on Windows and Linux only");
}

QString fileCachePurgeDescription()
{
	return {};
}

QString purgeSystemFileCache(const std::vector<QString>& /*files*/)
{
	return QStringLiteral("Purging the file cache is implemented on Windows and Linux only");
}

#endif
