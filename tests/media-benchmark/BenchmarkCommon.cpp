#include "BenchmarkCommon.h"
#include "VideoDecoding/VideoDecoding.h"
#include "assert/advanced_assert.h"

DISABLE_COMPILER_WARNINGS
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLatin1StringView>
RESTORE_COMPILER_WARNINGS

#ifdef _WIN32
#include <intrin.h>
#include <io.h>
#include <Windows.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <cstdint>
#include <set>

bool stdoutIsConsole()
{
#ifdef _WIN32
	return _isatty(_fileno(stdout)) != 0;
#else
	return isatty(fileno(stdout)) != 0;
#endif
}

std::vector<QString> collectFiles(const QStringList& paths)
{
	std::vector<QString> files;
	for (const QString& path : paths)
	{
		const QFileInfo info{ path };
		if (!info.isDir())
		{
			files.push_back(info.absoluteFilePath());
			continue;
		}
		for (const QFileInfo& file : QDir{ path }.entryInfoList(QDir::Files, QDir::Name))
			files.push_back(file.absoluteFilePath());
	}
	return files;
}

std::vector<QString> distinctFileNames(const std::vector<QString>& paths)
{
	std::vector<QString> names;
	names.reserve(paths.size());
	std::set<QString> usedNames; // lower case: Windows file names are case-insensitive
	for (size_t i = 0; i < paths.size(); ++i)
	{
		QString name = QFileInfo{ paths[i] }.fileName();
		while (!usedNames.insert(name.toLower()).second)
			name = QStringLiteral("%1 %2").arg(i).arg(name);
		names.push_back(std::move(name));
	}
	return names;
}

void writeTextFile(const QString& path, const QString& text)
{
	QFile file{ path };
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		file.write(text.toUtf8());
}

QString csvField(QString value)
{
	if (!value.contains(',') && !value.contains('"') && !value.contains('\n'))
		return value;
	return '"' + value.replace('"', QLatin1StringView{ "\"\"" }) + '"';
}

#ifdef _WIN32
// The time-stamp counter's cycles per millisecond: QueryProcessCycleTime counts in them
static double timeStampCyclesPerMs()
{
	static const double cyclesPerMs = [] {
		LARGE_INTEGER frequency, start, now;
		QueryPerformanceFrequency(&frequency);
		QueryPerformanceCounter(&start);
		const uint64_t startCycles = __rdtsc();
		do
			QueryPerformanceCounter(&now);
		while (now.QuadPart - start.QuadPart < frequency.QuadPart / 20);
		const double elapsedMs = static_cast<double>(now.QuadPart - start.QuadPart) * 1e3 / static_cast<double>(frequency.QuadPart);
		return static_cast<double>(__rdtsc() - startCycles) / elapsedMs;
	}();
	return cyclesPerMs;
}
#endif

double processCpuMs()
{
#ifdef _WIN32
	// Not GetProcessTimes: it charges each clock tick to the thread running at that moment, and charged a 1.5 s DXVA2 decode 0 ms
	// Before the count: the first call's measurement spins the CPU
	const double cyclesPerMs = timeStampCyclesPerMs();
	ULONG64 cycles = 0;
	assert_and_return_r(QueryProcessCycleTime(GetCurrentProcess(), &cycles), 0.0);
	return static_cast<double>(cycles) / cyclesPerMs;
#else
	rusage usage{};
	assert_and_return_r(getrusage(RUSAGE_SELF, &usage) == 0, 0.0);
	const auto ms = [](const timeval& time) { return static_cast<double>(time.tv_sec) * 1e3 + static_cast<double>(time.tv_usec) / 1e3; };
	return ms(usage.ru_utime) + ms(usage.ru_stime);
#endif
}

double median(std::vector<double> values)
{
	std::ranges::sort(values);
	const size_t middle = values.size() / 2;
	return values.size() % 2 ? values[middle] : (values[middle - 1] + values[middle]) / 2;
}

QString buildAndPinningConditions(int pinnedProcessors)
{
#ifdef QT_NO_DEBUG
	QString build = QStringLiteral("Release build");
#else
	QString build = QStringLiteral("Debug build, not a measurement");
#endif
#ifdef PREFER_NVIDIA_GPU
	build += QStringLiteral(", NVIDIA Optimus asked for the discrete GPU");
#endif
#ifdef _WIN32
	const QString throttling = QStringLiteral("power throttling off; ");
#else
	const QString throttling;
#endif
	return build + "; " + throttling
		+ (pinnedProcessors > 0 ? QStringLiteral("pinned to %1 performance-core logical processors").arg(pinnedProcessors) : QStringLiteral("not pinned"));
}

QString hardwareDeviceCondition()
{
	const QString device = VideoDecoding::hardwareDeviceOverride();
	return device.isEmpty() ? QString{} : QStringLiteral("; hardware decoding on ") + device;
}
