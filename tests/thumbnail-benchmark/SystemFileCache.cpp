#include "SystemFileCache.h"

#ifdef _WIN32

#include <Windows.h>

namespace {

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

} // namespace

QString enableSystemFileCachePurge()
{
	HANDLE token = nullptr;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
		return QStringLiteral("OpenProcessToken failed: %1").arg(GetLastError());

	// SetSystemFileCacheSize requires the first, the memory list commands the second
	QString error = enablePrivilege(token, SE_INCREASE_QUOTA_NAME);
	if (error.isEmpty())
		error = enablePrivilege(token, SE_PROF_SINGLE_PROCESS_NAME);
	CloseHandle(token);
	return error;
}

QString purgeSystemFileCache()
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

#else

QString enableSystemFileCachePurge()
{
	return QStringLiteral("Purging the file cache is implemented on Windows only");
}

QString purgeSystemFileCache()
{
	return QStringLiteral("Purging the file cache is implemented on Windows only");
}

#endif
