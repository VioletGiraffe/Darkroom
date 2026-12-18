#include "Ffmpeg.h"
#include "Utils.h"
#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <functional>

namespace {

// -1 until ffmpeg's stderr carries the input's Duration banner.
qint64 parseDurationMs(const QString& ffmpegStderr)
{
	static const QRegularExpression re(R"(Duration:\s*(\d+):(\d+):(\d+\.\d+))");
	const QRegularExpressionMatch match = re.match(ffmpegStderr);
	if (!match.hasMatch())
		return -1;

	const qint64 hours   = match.captured(1).toLongLong();
	const qint64 minutes = match.captured(2).toLongLong();
	const double seconds = match.captured(3).toDouble();
	return hours * 3600000 + minutes * 60000 + static_cast<qint64>(seconds * 1000);
}

// ffmpeg's -qscale:v for a JPEG quality of 1 to 100: a straight line from 31 at 1 to 1 at 100, not a measured equivalence
[[nodiscard]] int ffmpegJpegQscale(int quality)
{
	return 1 + (100 - std::clamp(quality, 1, 100)) * 30 / 99;
}

} // namespace

namespace Ffmpeg {

SplitResult splitVideoIntoFrames(const QString& videoFilePath, const QString& outputFolder, const SplitOptions& options,
	const std::atomic<bool>& cancelled, const std::function<void(double)>& onProgress)
{
	SplitResult result;

	if (!QFileInfo::exists(videoFilePath))
	{
		result.status = SplitResult::Status::SourceMissing;
		return result;
	}

	if (!QDir{}.mkpath(outputFolder))
	{
		result.status = SplitResult::Status::FolderCreateFailed;
		return result;
	}

	// Every caller invokes this only after the process has stopped and the folder has been created.
	const auto cleanupAfterFailure = [&outputFolder] { assert_r(QDir(outputFolder).removeRecursively()); };

	const QString baseName      = QFileInfo(videoFilePath).completeBaseName();
	const QString outputPattern = outputFolder + "/%04d_" + baseName + (options.tiff ? ".tif" : ".jpg");

	QStringList arguments;
	arguments << "-nostats" << "-progress" << "pipe:1" // machine-readable progress on stdout
		<< "-i" << QDir::toNativeSeparators(videoFilePath)
		<< "-an" << "-sn" << "-dn" // No audio, no subtitles, no data
		<< "-y"; // Overwrite output files without asking

	if (options.frameStep > 1)
	{
		// The comma inside mod(n,N) must be escaped: ffmpeg's filtergraph parser splits filters on commas and
		// doesn't track parentheses, so an unescaped one would truncate the select expression. The comma before
		// format= is left bare - it's the real select->format chain separator.
		arguments << "-filter:v" << QString("select=not(mod(n\\,%1)),format=pix_fmts=rgb24").arg(options.frameStep)
			<< "-fps_mode" << "vfr";
	}
	else
	{
		arguments << "-filter:v" << "format=pix_fmts=rgb24";
	}

	// Deflate is lossless and substantially better than TIFF's packbits default on photographic frames.
	if (options.tiff)
		arguments << "-compression_algo" << "deflate";
	else
		arguments << "-qscale:v" << QString::number(ffmpegJpegQscale(options.jpegQuality));
	arguments << QDir::toNativeSeparators(outputPattern);

	QProcess process;
	process.start(ffmpegPath(), arguments);

	if (!process.waitForStarted())
	{
		cleanupAfterFailure();
		result.status = SplitResult::Status::StartFailed;
		return result;
	}

	// The total comes from the input's Duration banner on stderr, the position from -progress's out_time_us on stdout.
	static const QRegularExpression outTimeUs(R"(out_time_us=(\d+))");
	QString errorOutput;
	qint64 durationMs = -1;
	qint64 doneMs = 0;
	constexpr int sliceMs = 100;
	while (!process.waitForFinished(sliceMs) && process.state() != QProcess::NotRunning)
	{
		if (cancelled)
		{
			process.kill();
			process.waitForFinished();  // reap the killed process rather than leaving it orphaned
			cleanupAfterFailure();
			result.status = SplitResult::Status::Cancelled;
			return result;
		}

		errorOutput += QString::fromUtf8(process.readAllStandardError());
		if (durationMs <= 0)
			durationMs = parseDurationMs(errorOutput);
		for (const QRegularExpressionMatch& match : outTimeUs.globalMatch(QString::fromLatin1(process.readAllStandardOutput())))
			doneMs = std::max(doneMs, match.captured(1).toLongLong() / 1000);
		if (onProgress)
			onProgress(durationMs > 0 ? std::clamp(static_cast<double>(doneMs) / static_cast<double>(durationMs), 0.0, 1.0) : -1.0);
	}

	if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
	{
		result.exitCode    = process.exitCode();
		result.errorOutput = errorOutput + QString::fromUtf8(process.readAllStandardError());
		cleanupAfterFailure();
		result.status = SplitResult::Status::ExtractionFailed;
		return result;
	}

	const int frameCount = static_cast<int>(QDir(outputFolder).entryList({ "*.jpg", "*.tif" }, QDir::Files).count());
	if (frameCount == 0)
	{
		cleanupAfterFailure();
		result.status = SplitResult::Status::NoFrames;
		return result;
	}

	result.frameCount = frameCount;
	return result;
}

} // namespace Ffmpeg
