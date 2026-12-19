#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QElapsedTimer>
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cstdio>
#include <vector>

[[nodiscard]] bool stdoutIsConsole();

template <typename F>
double timedMs(F&& f)
{
	QElapsedTimer timer;
	timer.start();
	f();
	return static_cast<double>(timer.nsecsElapsed()) / 1e6;
}

// The files among paths, and the files of the folders among them in name order; absolute paths
[[nodiscard]] std::vector<QString> collectFiles(const QStringList& paths);

// The file name of each path, with its index in front when an earlier path has that name: files from two folders can share one
[[nodiscard]] std::vector<QString> distinctFileNames(const std::vector<QString>& paths);

// One console line, rewritten in place as the work goes on. Prints nothing when stdout is not a console: a file would keep every rewrite.
class ProgressLine
{
public:
	void show(QString text)
	{
		if (!_console)
			return;
		text.truncate(MaxLength);
		const qsizetype padding = std::max<qsizetype>(_shownLength - text.size(), 0);
		printf("\r%s%*s", qUtf8Printable(text), static_cast<int>(padding), "");
		fflush(stdout);
		_shownLength = text.size();
	}

	// Before a permanent line
	void clear()
	{
		if (_shownLength == 0)
			return;
		printf("\r%*s\r", static_cast<int>(_shownLength), "");
		fflush(stdout);
		_shownLength = 0;
	}

private:
	static constexpr qsizetype MaxLength = 79; // a line wider than the console wraps, and \r then rewrites only its last row
	const bool _console = stdoutIsConsole();
	qsizetype _shownLength = 0;
};

void writeTextFile(const QString& path, const QString& text);
// Quoted when it holds a comma, a quote or a line break
[[nodiscard]] QString csvField(QString value);
// Requires values not empty
[[nodiscard]] double median(std::vector<double> values);
// The CPU time all of the process's threads have used so far, user and kernel.
// Windows: from the process's cycle count, converted at the time-stamp counter's rate, measured at the first call (50 ms).
[[nodiscard]] double processCpuMs();

// The build, the power throttling and the core pinning, for a results header's "Conditions:" line
[[nodiscard]] QString buildAndPinningConditions(int pinnedProcessors);
// "; hardware decoding on d3d11va:1" under --hw-device, else empty: for the same line
[[nodiscard]] QString hardwareDeviceCondition();
