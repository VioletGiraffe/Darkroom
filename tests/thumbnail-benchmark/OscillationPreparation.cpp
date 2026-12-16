#include "OscillationPreparation.h"
#include "BenchmarkCommon.h"
#include "ImageDecoding/ImageDecoding.h"
#include "ImageEncoding/ImageEncoding.h"
#include "MJpegParser.h"
#include "VideoDecoding/VideoDecoding.h"
#include "Windows/OscillationCache.h"
#include "Windows/OscillationRequest.h"

#include "utility/performance_cores.hpp"
#include "utility/power_throttling.hpp"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QProcess>
#include <QSize>
#include <QTransform>
#include <QVideoFrame>
#include <QVideoFrameFormat>
RESTORE_COMPILER_WARNINGS

#include <turbojpeg.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <utility>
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
	int64_t cacheBytes = 0; // each JPEG once, however many grid points share it
	QString decoder;        // the in-process methods' decoder
	QImage middleFrame;     // the frame at the middle grid point, upright and in RGB; null unless asked for
	QString error;
};

// From starting ffmpeg to its exit, its output split into frames as it arrives, as OscillatingPlayback splits it
Preparation prepareWithFfmpeg(const QString& ffmpeg, const Video& video, bool keepMiddleFrame)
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
	else if (keepMiddleFrame)
		preparation.middleFrame = ImageDecoding::decode(frames[frames.size() / 2]).image;
	return preparation;
}

// The planes of a JPEG that ImageEncoding::encodeYuv420Jpeg made; false when TurboJPEG fails
bool decodeYuvJpeg(const QByteArray& jpeg, unsigned char* const planes[3], const int strides[3])
{
	const std::unique_ptr<void, decltype(&tj3Destroy)> handle{ tj3Init(TJINIT_DECOMPRESS), &tj3Destroy };
	return handle && tj3DecompressToYUVPlanes8(handle.get(), reinterpret_cast<const unsigned char*>(jpeg.constData()), static_cast<size_t>(jpeg.size()),
		const_cast<unsigned char**>(planes), const_cast<int*>(strides)) == 0;
}

// The frame converted to RGB as the player shows it, by Qt's video frame conversion with the cache's matrix and range, then turned upright
QImage cachedFrameImage(const OscillationCache& cache, size_t index)
{
	QVideoFrameFormat format{ cache.storedSize, QVideoFrameFormat::Format_YUV420P };
	format.setColorSpace(cache.matrix == VideoDecoding::YuvMatrix::Bt601   ? QVideoFrameFormat::ColorSpace_BT601
		: cache.matrix == VideoDecoding::YuvMatrix::Bt2020                ? QVideoFrameFormat::ColorSpace_BT2020
		                                                                  : QVideoFrameFormat::ColorSpace_BT709);
	format.setColorRange(cache.fullRange ? QVideoFrameFormat::ColorRange_Full : QVideoFrameFormat::ColorRange_Video);
	QVideoFrame frame{ format };
	if (!frame.map(QVideoFrame::WriteOnly))
		return {};
	unsigned char* const planes[3]{ frame.bits(0), frame.bits(1), frame.bits(2) };
	const int strides[3]{ frame.bytesPerLine(0), frame.bytesPerLine(1), frame.bytesPerLine(2) };
	const bool decoded = decodeYuvJpeg(cache.frames[index], planes, strides);
	frame.unmap();
	if (!decoded)
		return {};
	const QImage image = frame.toImage();
	return cache.rotation == 0 ? image : image.transformed(QTransform{}.rotate(cache.rotation));
}

// From the call to the cache with every frame encoded
Preparation prepareInProcess(const Video& video, OscillationJpegSettings jpeg, VideoDecoding::Decoding decoding, bool keepMiddleFrame)
{
	QElapsedTimer timer;
	timer.start();
	const std::expected<OscillationCache, QString> cache = prepareOscillationCache(video.path, video.request, jpeg, decoding);
	const double ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;
	if (!cache)
		return { .ms = ms, .error = cache.error() };

	Preparation preparation{ .ms = ms, .frames = cache->frames.size(), .decoder = cache->decoder };
	std::set<const char*> distinct;
	for (const QByteArray& frame : cache->frames)
	{
		if (distinct.insert(frame.constData()).second)
			preparation.cacheBytes += frame.size();
	}
	if (cache->frames.size() != static_cast<size_t>(video.request.expectedFrameCount()))
		preparation.error = QStringLiteral("%1 frames, expected %2").arg(cache->frames.size()).arg(video.request.expectedFrameCount());
	else if (keepMiddleFrame)
	{
		preparation.middleFrame = cachedFrameImage(*cache, cache->frames.size() / 2);
		if (preparation.middleFrame.size() != video.request.frameSize)
			preparation.error = QStringLiteral("the middle frame does not decode at the requested size");
	}
	return preparation;
}

Preparation prepare(OscillationMethod method, const Video& video, const OscillationPreparationOptions& options, bool keepMiddleFrame)
{
	const OscillationJpegSettings jpeg{ .quality = options.quality, .optimizeHuffman = options.optimizeHuffman };
	switch (method)
	{
	case OscillationMethod::FfmpegCli: return prepareWithFfmpeg(options.ffmpeg, video, keepMiddleFrame);
	case OscillationMethod::Libav: return prepareInProcess(video, jpeg, VideoDecoding::Decoding::SoftwareFirst, keepMiddleFrame);
	case OscillationMethod::LibavHardware: return prepareInProcess(video, jpeg, VideoDecoding::Decoding::HardwareFirst, keepMiddleFrame);
	}
	return {};
}

// Per JPEG quality, over the distinct frames of every video: the JPEG bytes and encode time without and with optimized Huffman tables
struct QualityTotals
{
	int64_t bytes = 0, optimizedBytes = 0;
	size_t frames = 0;
	double encodeMs = 0, optimizedEncodeMs = 0;
};

// Outside the timed passes: the request's frames decoded in software first, each encoded at every quality both ways. Saves each quality's middle frame
// when frameFolder is set.
QString sweepQualities(const Video& video, const std::vector<int>& qualities, std::map<int, QualityTotals>& totals, const QDir* frameFolder)
{
	const int middlePoint = video.request.expectedFrameCount() / 2;
	int point = 0;
	std::map<int, QByteArray> middleJpegs;
	QSize storedSize;
	QString codecFailure; // the decode would report the stop it causes as a cancellation
	size_t encodes = 0;
	VideoDecoding::YuvScaler scaler;
	const auto measureFrame = [&](VideoDecoding::UnscaledFrame unscaled, int repeats) {
		const VideoDecoding::YuvFrame frame = scaler.scale(unscaled);
		if (!frame.planes[0])
		{
			codecFailure = QStringLiteral("scaling failed");
			return false;
		}
		const bool middle = point <= middlePoint && middlePoint < point + repeats;
		point += repeats;
		storedSize = frame.size;
		for (const int quality : qualities)
		{
			QByteArray jpeg, optimized;
			double encodeMs = 0, optimizedEncodeMs = 0;
			const auto encodePlain = [&] { encodeMs = timedMs([&] { jpeg = ImageEncoding::encodeYuv420Jpeg(frame.planes, frame.strides, frame.size, quality, false); }); };
			const auto encodeOptimized = [&] {
				optimizedEncodeMs = timedMs([&] { optimized = ImageEncoding::encodeYuv420Jpeg(frame.planes, frame.strides, frame.size, quality, true); });
			};
			// The order alternates: the second encode finds the planes in the CPU caches
			if (++encodes % 2 == 0)
			{
				encodePlain();
				encodeOptimized();
			}
			else
			{
				encodeOptimized();
				encodePlain();
			}
			if (jpeg.isEmpty() || optimized.isEmpty())
			{
				codecFailure = QStringLiteral("TurboJPEG failed at quality %1").arg(quality);
				return false;
			}

			QualityTotals& total = totals[quality];
			total.bytes += jpeg.size();
			total.optimizedBytes += optimized.size();
			++total.frames;
			total.encodeMs += encodeMs;
			total.optimizedEncodeMs += optimizedEncodeMs;
			if (middle)
				middleJpegs[quality] = jpeg;
		}
		return true;
	};
	const VideoDecoding::FrameSequence sequence = VideoDecoding::decodeFrames(video.path, static_cast<double>(video.request.startMs) / 1000,
		video.request.frameRate, video.request.expectedFrameCount(), video.request.frameSize, VideoDecoding::Decoding::SoftwareFirst, measureFrame);
	if (!codecFailure.isEmpty())
		return codecFailure;
	if (!sequence.error.isEmpty())
		return sequence.error;

	// After the decode: the rotation, matrix and range come with the sequence
	if (frameFolder)
	{
		for (const auto& [quality, jpeg] : middleJpegs)
		{
			const OscillationCache single{ .frames{ jpeg }, .storedSize = storedSize, .rotation = sequence.rotation, .matrix = sequence.matrix,
				.fullRange = sequence.fullRange };
			cachedFrameImage(single, 0).save(frameFolder->filePath(QStringLiteral("q%1.png").arg(quality)));
		}
	}
	return {};
}

QString qualityTable(const std::map<int, QualityTotals>& totals)
{
	QString table = QStringLiteral("%1 %2 %3 %4 %5\n").arg("quality", 7).arg("KB/frame", 8).arg("encode ms", 9).arg("optimized KB", 12).arg("encode ms", 9);
	for (const auto& [quality, total] : totals)
	{
		const double frames = static_cast<double>(total.frames);
		table += QStringLiteral("%1 %2 %3 %4 %5\n").arg(quality, 7).arg(static_cast<double>(total.bytes) / 1024 / frames, 8, 'f', 1)
			.arg(total.encodeMs / frames, 9, 'f', 2).arg(static_cast<double>(total.optimizedBytes) / 1024 / frames, 12, 'f', 1)
			.arg(total.optimizedEncodeMs / frames, 9, 'f', 2);
	}
	return table;
}

struct Sample
{
	int pass = 0; // 0: the warm-up pass, left out of the summary
	size_t video = 0;
	OscillationMethod method = OscillationMethod::FfmpegCli;
	Preparation preparation;
};

QString resultsCsv(const std::vector<Sample>& samples, const std::vector<Video>& videos)
{
	QString csv = "pass,file,codec,display,frame_width,frame_height,frame_rate,start_ms,end_ms,method,ms,frames,cache_bytes,decoder,error\n";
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
			oscillationMethodName(sample.method),
			QString::number(sample.preparation.ms, 'f', 2),
			QString::number(sample.preparation.frames),
			QString::number(sample.preparation.cacheBytes),
			csvField(sample.preparation.decoder),
			csvField(sample.preparation.error),
		};
		csv += fields.join(',') + '\n';
	}
	return csv;
}

// The method's row per video: the median over the timed passes, ms per frame, KB per frame from the last pass, the pass range in % of the median;
// then the totals
QString videoTable(const std::vector<Sample>& samples, const std::vector<Video>& videos, OscillationMethod method)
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
		if (sample.pass == 0 || sample.method != method)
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
		table += QStringLiteral("\n%1, all successful videos: %2 frames in %3 s, %4 ms per frame, %5 KB per frame, %6 MB in all\n").arg(oscillationMethodName(method))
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

QString oscillationMethodName(OscillationMethod method)
{
	switch (method)
	{
	case OscillationMethod::FfmpegCli: return QStringLiteral("ffmpeg-cli");
	case OscillationMethod::Libav: return QStringLiteral("libav");
	case OscillationMethod::LibavHardware: return QStringLiteral("libav-hw");
	}
	return {};
}

int runOscillationPreparationBenchmark(const OscillationPreparationOptions& options)
{
	const bool runsFfmpeg = std::ranges::find(options.methods, OscillationMethod::FfmpegCli) != options.methods.end();
	const QString ffmpegVersion = runsFfmpeg ? ffmpegVersionLine(options.ffmpeg) : QStringLiteral("ffmpeg not run");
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

	QStringList methodNames;
	for (const OscillationMethod method : options.methods)
		methodNames.push_back(oscillationMethodName(method));
	const QString procedure = QStringLiteral("timed passes: %1, after a warm-up pass that also brings what is read into the file cache; per pass every "
		"video and method in a new random order; interval %2 s from %3% of the duration, earlier when it would run past the end, the whole video when shorter; "
		"methods %4; in-process JPEG quality %5; seed %6")
		.arg(options.passes).arg(options.seconds, 0, 'f', 1).arg(IntervalStartFraction * 100, 0, 'f', 0).arg(methodNames.join(QStringLiteral(", ")))
		.arg(options.quality).arg(seed);
	const QString conditions = QStringLiteral("Conditions: %1; ffmpeg inherits the pinning and is exempted from power throttling once started; %2; %3; "
		"Qt's FFmpeg %4\n").arg(buildAndPinningConditions(pinnedProcessors), procedure, ffmpegVersion, VideoDecoding::ffmpegVersion());
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	struct Job
	{
		size_t video = 0;
		OscillationMethod method = OscillationMethod::FfmpegCli;
	};
	std::vector<Job> jobs;
	for (size_t video = 0; video < videos.size(); ++video)
	{
		for (const OscillationMethod method : options.methods)
			jobs.push_back({ video, method });
	}

	std::vector<Sample> samples;
	for (int pass = 0; pass <= options.passes; ++pass)
	{
		const QString passName = pass == 0 ? QStringLiteral("Warm-up pass") : QStringLiteral("Pass %1/%2").arg(pass).arg(options.passes);
		const bool keepMiddleFrames = pass == 0 && options.saveFrames;
		QElapsedTimer timer;
		timer.start();
		std::ranges::shuffle(jobs, random);
		for (size_t i = 0; i < jobs.size(); ++i)
		{
			const Video& video = videos[jobs[i].video];
			const QString fileName = QFileInfo{ video.path }.fileName();
			progress.show(QStringLiteral("%1: %2/%3, %4").arg(passName).arg(i + 1).arg(jobs.size()).arg(fileName));
			Sample& sample = samples.emplace_back(Sample{ .pass = pass, .video = jobs[i].video, .method = jobs[i].method,
				.preparation = prepare(jobs[i].method, video, options, keepMiddleFrames) });
			if (keepMiddleFrames && !sample.preparation.middleFrame.isNull() && out.mkpath("frames/" + fileName))
				sample.preparation.middleFrame.save(out.filePath("frames/" + fileName + '/' + oscillationMethodName(jobs[i].method) + ".png"));
			sample.preparation.middleFrame = {};
		}
		progress.clear();
		printf("%s: %zu preparations, %.1f s\n", qUtf8Printable(passName), jobs.size(), static_cast<double>(timer.elapsed()) / 1000);
		fflush(stdout);
	}

	std::map<int, QualityTotals> qualityTotals;
	QString sweepFailures;
	for (size_t i = 0; i < videos.size() && !options.sweptQualities.empty(); ++i)
	{
		const QString fileName = QFileInfo{ videos[i].path }.fileName();
		progress.show(QStringLiteral("Quality sweep: %1/%2, %3").arg(i + 1).arg(videos.size()).arg(fileName));
		const QDir frameFolder{ out.filePath("frames/" + fileName) };
		const bool saveFrames = options.saveFrames && out.mkpath("frames/" + fileName);
		if (const QString error = sweepQualities(videos[i], options.sweptQualities, qualityTotals, saveFrames ? &frameFolder : nullptr); !error.isEmpty())
			sweepFailures += QStringLiteral("  %1: %2\n").arg(fileName, error);
	}
	progress.clear();

	QString summary = conditions;
	if (!skipped.isEmpty())
		summary += "\nSkipped:\n" + skipped;
	summary += "\nffmpeg-cli: OscillatingPlayback's ffmpeg command, from its start to its exit, its output split into frames as it arrives. libav and "
		"libav-hw: prepareOscillationCache, decoding in software first or hardware first, from the call to every frame encoded. ms: the median over the timed "
		"passes. KB/frame: the cached JPEGs, each once. spread: the pass range, in % of the median.\n";
	for (const OscillationMethod method : options.methods)
		summary += '\n' + oscillationMethodName(method) + ":\n" + videoTable(samples, videos, method);
	if (!qualityTotals.empty())
	{
		summary += "\nQuality sweep, after the timed passes: every video's distinct frames decoded in software first, each encoded at each quality without and "
			"with optimized Huffman tables. encode ms: one frame on one thread.\n\n";
		summary += qualityTable(qualityTotals);
		if (!sweepFailures.isEmpty())
			summary += "Failed in the sweep:\n" + sweepFailures;
	}

	writeTextFile(out.filePath("results.csv"), resultsCsv(samples, videos));
	writeTextFile(out.filePath("summary.txt"), summary);
	printf("\n%s", qUtf8Printable(summary));
	return EXIT_SUCCESS;
}
