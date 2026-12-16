#include "OscillationPreparation.h"
#include "BenchmarkCommon.h"
#include "ImageDecoding/ImageDecoding.h"
#include "MJpegParser.h"
#include "VideoDecoding/VideoDecoding.h"
#include "Windows/OscillationRequest.h"

#include "utility/performance_cores.hpp"
#include "utility/power_throttling.hpp"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QSize>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <random>
#include <vector>

namespace {

constexpr double IntervalStartFraction = 0.1;

struct Video
{
	QString path;
	QString codec;
	QSize displaySize;
	OscillationRequest request;
};

// The interval and the request built from the file's properties, as the player builds them from its own; or why the video is skipped
std::expected<Video, QString> probeVideo(const QString& path, double seconds)
{
	auto properties = VideoDecoding::readVideoProperties(path);
	if (!properties)
		return std::unexpected(properties.error());
	if (properties->durationS <= 0)
		return std::unexpected(QStringLiteral("no duration"));

	const double durationS = properties->durationS;
	const double startS = durationS > seconds ? std::min(durationS * IntervalStartFraction, durationS - seconds) : 0.0;
	const double endS = std::min(startS + seconds, durationS);
	const OscillationRequest request = makeOscillationRequest(std::llround(startS * 1000), std::llround(endS * 1000), properties->displaySize,
		properties->frameRate);
	if (request.frameSize.isEmpty() || request.expectedFrameCount() < 2)
		return std::unexpected(QStringLiteral("too small or too short to oscillate"));

	QString codec = properties->codec;
	if (properties->bitDepth > 8)
		codec += QStringLiteral(" %1-bit").arg(properties->bitDepth);
	return Video{ .path = path, .codec = codec, .displaySize = properties->displaySize, .request = request };
}

struct Preparation
{
	double ms = -1;
	size_t frames = 0;
	int64_t cacheBytes = 0;
	QString error;
};

// From starting ffmpeg to its exit, its output split into frames as it arrives, as OscillatingPlayback splits it
Preparation prepareWithFfmpeg(const QString& ffmpeg, const Video& video)
{
	std::vector<QByteArray> frames;
	MJpegParser parser{ OscillationMjpegBoundary };
	MJpegParser::Error parseError = MJpegParser::Error::None;
	QProcess process;
	process.setProcessChannelMode(QProcess::SeparateChannels);

	QElapsedTimer timer;
	timer.start();
	process.start(ffmpeg, oscillationFfmpegArguments(video.request, video.path));
	if (!process.waitForStarted(-1))
		return { .error = QStringLiteral("could not start ffmpeg: ") + process.errorString() };
	disablePowerThrottling(static_cast<uint64_t>(process.processId()));
	// False once the process has exited, its last output still to read
	while (process.waitForReadyRead(-1))
	{
		if (parseError == MJpegParser::Error::None)
			parseError = parser.append(process.readAllStandardOutput(), frames);
	}
	process.waitForFinished(-1);
	if (parseError == MJpegParser::Error::None)
		parseError = parser.append(process.readAllStandardOutput(), frames);
	const double ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;

	Preparation preparation{ .ms = ms, .frames = frames.size() };
	for (const QByteArray& frame : frames)
		preparation.cacheBytes += frame.size();
	if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0)
		preparation.error = QStringLiteral("ffmpeg failed: ") + QString::fromUtf8(process.readAllStandardError()).trimmed();
	else if (parseError != MJpegParser::Error::None || !parser.endsCleanly())
		preparation.error = QStringLiteral("malformed or truncated output");
	else if (frames.size() < 2 || frames.size() > static_cast<size_t>(video.request.maximumFrameCount()))
		preparation.error = QStringLiteral("%1 frames, expected %2").arg(frames.size()).arg(video.request.expectedFrameCount());
	else if (const QSize size = ImageDecoding::decode(frames.front()).image.size(); size != video.request.frameSize)
		preparation.error = QStringLiteral("frame size %1x%2").arg(size.width()).arg(size.height());
	return preparation;
}

struct Sample
{
	int pass = 0; // 0: the warm-up pass, left out of the summary
	size_t video = 0;
	Preparation preparation;
};

QString resultsCsv(const std::vector<Sample>& samples, const std::vector<Video>& videos)
{
	QString csv = "pass,file,codec,display,frame_width,frame_height,frame_rate,start_ms,end_ms,method,ms,frames,cache_bytes,error\n";
	for (const Sample& sample : samples)
	{
		const Video& video = videos[sample.video];
		const QStringList fields{
			QString::number(sample.pass),
			csvField(QFileInfo{ video.path }.fileName()),
			video.codec,
			QStringLiteral("%1x%2").arg(video.displaySize.width()).arg(video.displaySize.height()),
			QString::number(video.request.frameSize.width()),
			QString::number(video.request.frameSize.height()),
			QString::number(video.request.frameRate, 'f', 3),
			QString::number(video.request.startMs),
			QString::number(video.request.endMs),
			QStringLiteral("ffmpeg-cli"),
			QString::number(sample.preparation.ms, 'f', 2),
			QString::number(sample.preparation.frames),
			QString::number(sample.preparation.cacheBytes),
			csvField(sample.preparation.error),
		};
		csv += fields.join(',') + '\n';
	}
	return csv;
}

// Per video: the median over the timed passes, ms per frame, KB per frame from the last pass, the pass range in % of the median; then the totals
QString videoTable(const std::vector<Sample>& samples, const std::vector<Video>& videos)
{
	struct Timings
	{
		std::vector<double> ms;
		size_t frames = 0;
		int64_t cacheBytes = 0;
		size_t failed = 0;
	};
	std::vector<Timings> perVideo(videos.size());
	for (const Sample& sample : samples)
	{
		if (sample.pass == 0)
			continue;
		Timings& timings = perVideo[sample.video];
		if (!sample.preparation.error.isEmpty())
		{
			++timings.failed;
			continue;
		}
		timings.ms.push_back(sample.preparation.ms);
		timings.frames = sample.preparation.frames;
		timings.cacheBytes = sample.preparation.cacheBytes;
	}

	constexpr int NameWidth = 34;
	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9 %10\n")
		.arg("file", -NameWidth).arg("codec", -12).arg("frame", 9).arg("fps", 6).arg("frames", 6).arg("ms", 8).arg("ms/frame", 8).arg("KB/frame", 8)
		.arg("spread", 6).arg("failed", 6);
	double totalMs = 0;
	size_t totalFrames = 0;
	int64_t totalBytes = 0;
	for (size_t i = 0; i < videos.size(); ++i)
	{
		const Video& video = videos[i];
		const Timings& timings = perVideo[i];
		// The name stays out of the arg() chain: each arg() also replaces markers such as "%5" in the text already inserted
		table += QFileInfo{ video.path }.fileName().left(NameWidth).leftJustified(NameWidth) + ' ';
		const QString traits = QStringLiteral("%1 %2 %3 ").arg(video.codec, -12)
			.arg(QStringLiteral("%1x%2").arg(video.request.frameSize.width()).arg(video.request.frameSize.height()), 9)
			.arg(video.request.frameRate, 6, 'f', 2);
		if (timings.ms.empty())
		{
			table += traits + QStringLiteral("every pass failed\n");
			continue;
		}
		const double ms = median(timings.ms);
		const double spread = (*std::ranges::max_element(timings.ms) - *std::ranges::min_element(timings.ms)) / ms * 100;
		totalMs += ms;
		totalFrames += timings.frames;
		totalBytes += timings.cacheBytes;
		table += traits + QStringLiteral("%1 %2 %3 %4 %5 %6\n")
			.arg(static_cast<qulonglong>(timings.frames), 6).arg(ms, 8, 'f', 0).arg(ms / static_cast<double>(timings.frames), 8, 'f', 2)
			.arg(static_cast<double>(timings.cacheBytes) / 1024 / static_cast<double>(timings.frames), 8, 'f', 0)
			.arg(QString::number(spread, 'f', 0) + '%', 6).arg(static_cast<qulonglong>(timings.failed), 6);
	}
	if (totalFrames > 0)
	{
		table += QStringLiteral("\nAll successful videos: %1 frames in %2 s, %3 ms per frame, %4 KB per frame, %5 MB in all\n")
			.arg(static_cast<qulonglong>(totalFrames)).arg(totalMs / 1000, 0, 'f', 1).arg(totalMs / static_cast<double>(totalFrames), 0, 'f', 2)
			.arg(static_cast<double>(totalBytes) / 1024 / static_cast<double>(totalFrames), 0, 'f', 0)
			.arg(static_cast<double>(totalBytes) / 1024 / 1024, 0, 'f', 0);
	}
	return table;
}

// The first line of ffmpeg -version; empty when ffmpeg does not run
QString ffmpegVersionLine(const QString& ffmpeg)
{
	QProcess process;
	process.start(ffmpeg, { "-hide_banner", "-version" });
	if (!process.waitForFinished(-1) || process.exitCode() != 0)
		return {};
	return QString::fromUtf8(process.readAllStandardOutput()).section('\n', 0, 0).trimmed();
}

} // namespace

int runOscillationPreparationBenchmark(const OscillationPreparationOptions& options)
{
	const QString ffmpegVersion = ffmpegVersionLine(options.ffmpeg);
	if (ffmpegVersion.isEmpty())
	{
		fprintf(stderr, "ffmpeg does not run: %s\n", qUtf8Printable(options.ffmpeg));
		return EXIT_FAILURE;
	}

	QDir out{ options.outFolder };
	if (!out.mkpath("."))
	{
		fprintf(stderr, "Cannot create %s\n", qUtf8Printable(out.path()));
		return EXIT_FAILURE;
	}

	// Inherited by every ffmpeg process this one starts
	const int pinnedProcessors = options.pinned ? pinToPerformanceCores() : 0;

	ProgressLine progress;
	const std::vector<QString> paths = collectFiles(options.paths);
	std::vector<Video> videos;
	QString skipped;
	for (size_t i = 0; i < paths.size(); ++i)
	{
		progress.show(QStringLiteral("Probing %1/%2: %3").arg(i + 1).arg(paths.size()).arg(QFileInfo{ paths[i] }.fileName()));
		if (auto video = probeVideo(paths[i], options.seconds))
			videos.push_back(std::move(*video));
		else
			skipped += QStringLiteral("  %1: %2\n").arg(QFileInfo{ paths[i] }.fileName(), video.error());
	}
	progress.clear();
	if (videos.empty())
	{
		fprintf(stderr, "No video to oscillate\n%s", qUtf8Printable(skipped));
		return EXIT_FAILURE;
	}

	const unsigned seed = std::random_device{}();
	std::mt19937 random{ seed };

	const QString procedure = QStringLiteral("timed passes: %1, after a warm-up pass that also brings what ffmpeg reads into the file cache; per pass the "
		"videos in a new random order; interval %2 s from %3% of the duration, earlier when it would run past the end, the whole video when shorter; seed %4")
		.arg(options.passes).arg(options.seconds, 0, 'f', 1).arg(IntervalStartFraction * 100, 0, 'f', 0).arg(seed);
	const QString conditions = QStringLiteral("Conditions: %1; ffmpeg inherits the pinning and is exempted from power throttling once started; %2; %3\n")
		.arg(buildAndPinningConditions(pinnedProcessors), procedure, ffmpegVersion);
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	std::vector<Sample> samples;
	for (int pass = 0; pass <= options.passes; ++pass)
	{
		const QString passName = pass == 0 ? QStringLiteral("Warm-up pass") : QStringLiteral("Pass %1/%2").arg(pass).arg(options.passes);
		QElapsedTimer timer;
		timer.start();
		std::vector<size_t> order(videos.size());
		for (size_t i = 0; i < order.size(); ++i)
			order[i] = i;
		std::ranges::shuffle(order, random);
		for (size_t i = 0; i < order.size(); ++i)
		{
			const Video& video = videos[order[i]];
			progress.show(QStringLiteral("%1: %2/%3, %4").arg(passName).arg(i + 1).arg(order.size()).arg(QFileInfo{ video.path }.fileName()));
			samples.push_back({ .pass = pass, .video = order[i], .preparation = prepareWithFfmpeg(options.ffmpeg, video) });
		}
		progress.clear();
		printf("%s: %zu videos, %.1f s\n", qUtf8Printable(passName), videos.size(), static_cast<double>(timer.elapsed()) / 1000);
		fflush(stdout);
	}

	QString summary = conditions;
	if (!skipped.isEmpty())
		summary += "\nSkipped:\n" + skipped;
	summary += "\nffmpeg-cli: OscillatingPlayback's ffmpeg command, from its start to its exit, its output split into frames as it arrives. ms: the median "
		"over the timed passes. KB/frame: the cached JPEGs. spread: the pass range, in % of the median.\n\n";
	summary += videoTable(samples, videos);

	writeTextFile(out.filePath("results.csv"), resultsCsv(samples, videos));
	writeTextFile(out.filePath("summary.txt"), summary);
	printf("\n%s", qUtf8Printable(summary));
	return EXIT_SUCCESS;
}
