#include "BenchmarkCommon.h"

DISABLE_COMPILER_WARNINGS
#include <QFile>
#include <QLatin1StringView>
RESTORE_COMPILER_WARNINGS

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

bool stdoutIsConsole()
{
#ifdef _WIN32
	return _isatty(_fileno(stdout)) != 0;
#else
	return isatty(fileno(stdout)) != 0;
#endif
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

double median(std::vector<double> values)
{
	std::ranges::sort(values);
	const size_t middle = values.size() / 2;
	return values.size() % 2 ? values[middle] : (values[middle - 1] + values[middle]) / 2;
}

QString buildAndPinningConditions(int pinnedProcessors)
{
#ifdef QT_NO_DEBUG
	const QString build = QStringLiteral("Release build");
#else
	const QString build = QStringLiteral("Debug build, not a measurement");
#endif
#ifdef _WIN32
	const QString throttling = QStringLiteral("power throttling off; ");
#else
	const QString throttling;
#endif
	return build + "; " + throttling
		+ (pinnedProcessors > 0 ? QStringLiteral("pinned to %1 performance-core logical processors").arg(pinnedProcessors) : QStringLiteral("not pinned"));
}
