#include "OscillationPreparation.h"
#include "BenchmarkCommon.h"
#include "ImageDecoding/ImageDecoding.h"
#include "ImageEncoding/ImageEncoding.h"
#include "VideoDecoding/VideoDecoding.h"
#include "Windows/OscillationCache.h"
#include "Windows/OscillationRequest.h"

#include "utility/performance_cores.hpp"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QScreen>
#include <QSize>
#include <QVideoFrame>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <utility>
#include <vector>

namespace {

constexpr double IntervalStartFraction = 0.1;

struct Video
{
	QString path;
	QString name; // distinctFileNames
	QString codec;
	QSize displaySize;
	OscillationRequest request;
};

// The interval and the request built from the file's properties, as the player builds them from its own; or why the video is skipped
std::expected<Video, QString> probeVideo(const QString& path, double seconds, QSize screenPixels)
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
		properties->frameRate, screenPixels);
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
	QString decoder;        // as FrameSequence::decoder names it
	QImage middleFrame;     // the frame at the middle grid point, upright and in RGB; null unless asked for
	QString error;
};

// From the call to the cache with every frame encoded
Preparation prepare(OscillationMethod method, const Video& video, const OscillationPreparationOptions& options, bool keepMiddleFrame)
{
	const OscillationJpegSettings jpeg{ .quality = options.quality, .optimizeHuffman = options.optimizeHuffman };
	const VideoDecoding::Decoding decoding = method == OscillationMethod::Libav ? VideoDecoding::Decoding::SoftwareFirst : VideoDecoding::Decoding::HardwareFirst;
	QElapsedTimer timer;
	timer.start();
	const std::expected<OscillationCache, OscillationCacheFailure> cache = prepareOscillationCache(video.path, video.request, jpeg, decoding);
	const double ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;
	if (!cache)
		return { .ms = ms, .error = cache.error().error };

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
		preparation.middleFrame = oscillationVideoFrame(*cache, cache->frames.size() / 2).toImage();
		if (preparation.middleFrame.size() != video.request.frameSize)
			preparation.error = QStringLiteral("the middle frame does not decode at the requested size");
	}
	return preparation;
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
			oscillationVideoFrame(single, 0).toImage().save(frameFolder->filePath(QStringLiteral("q%1.png").arg(quality)));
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
	OscillationMethod method = OscillationMethod::Libav;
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
			csvField(video.name),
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
		table += video.name.left(NameWidth).leftJustified(NameWidth) + ' ';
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

constexpr int MaxSampledFrames = 300;
constexpr int DecodesPerPass = 20;

struct BusiestFrame
{
	QByteArray jpeg;
	QSize size;       // not turned upright
	double timeS = 0; // approximate
	int sampledFrames = 0;
	QString error;
};

// Of up to MaxSampledFrames frames spread evenly over the video at its display size, the one with the largest JPEG at quality
BusiestFrame findBusiestFrame(const QString& path, int quality)
{
	const auto properties = VideoDecoding::readVideoProperties(path);
	if (!properties)
		return { .error = properties.error() };
	if (properties->durationS <= 0)
		return { .error = QStringLiteral("no duration") };
	const QSize size{ properties->displaySize.width() / 2 * 2, properties->displaySize.height() / 2 * 2 };
	if (size.isEmpty())
		return { .error = QStringLiteral("too small") };
	const double videoFrameRate = properties->frameRate > 0 ? properties->frameRate : 30;
	const int frameCount = std::clamp(static_cast<int>(properties->durationS * videoFrameRate), 1, MaxSampledFrames);
	const double frameRate = frameCount / properties->durationS;

	BusiestFrame busiest;
	VideoDecoding::YuvScaler scaler;
	int point = 0;
	QString failure; // the decode would report the stop it causes as a cancellation
	const auto sample = [&](VideoDecoding::UnscaledFrame unscaled, int repeats) {
		const double timeS = point / frameRate;
		point += repeats;
		++busiest.sampledFrames;
		const VideoDecoding::YuvFrame frame = scaler.scale(unscaled);
		if (!frame.planes[0])
		{
			failure = QStringLiteral("scaling failed");
			return false;
		}
		QByteArray jpeg = ImageEncoding::encodeYuv420Jpeg(frame.planes, frame.strides, frame.size, quality, false);
		if (jpeg.isEmpty())
		{
			failure = QStringLiteral("TurboJPEG failed");
			return false;
		}
		if (jpeg.size() > busiest.jpeg.size())
		{
			busiest.jpeg = std::move(jpeg);
			busiest.size = frame.size;
			busiest.timeS = timeS;
		}
		return true;
	};
	const VideoDecoding::FrameSequence sequence = VideoDecoding::decodeFrames(path, 0, frameRate, frameCount, size, VideoDecoding::Decoding::SoftwareFirst, sample);
	if (!failure.isEmpty())
		return { .error = failure };
	if (!sequence.error.isEmpty())
		return { .error = sequence.error };
	return busiest;
}

// The DCT scales the planes are decoded at, in eighths of each side
constexpr int PlaneScalesEighths[]{ 8, 7, 6, 5, 4, 3, 2, 1 };

struct DecodeTimes
{
	std::vector<double> rgbMs;                 // per pass, the median decode
	std::vector<std::vector<double>> planesMs; // the same per PlaneScalesEighths entry
};

struct PlaneBuffers
{
	std::vector<uint8_t> bytes;
	uint8_t* planes[3]{};
	int strides[3]{};
};

// Contiguous Y'CbCr 4:2:0 planes of size, its sides rounded up to even as decodeYuv420Jpeg writes them
PlaneBuffers planeBuffers(QSize size)
{
	const int chromaWidth = (size.width() + 1) / 2, chromaHeight = (size.height() + 1) / 2;
	const size_t lumaBytes = static_cast<size_t>(chromaWidth) * chromaHeight * 4;
	const size_t chromaBytes = static_cast<size_t>(chromaWidth) * chromaHeight;
	PlaneBuffers buffers{ .bytes = std::vector<uint8_t>(lumaBytes + 2 * chromaBytes) };
	buffers.planes[0] = buffers.bytes.data();
	buffers.planes[1] = buffers.planes[0] + lumaBytes;
	buffers.planes[2] = buffers.planes[1] + chromaBytes;
	buffers.strides[0] = chromaWidth * 2;
	buffers.strides[1] = buffers.strides[2] = chromaWidth;
	return buffers; // moving the vector keeps its data where the planes point
}

// Per pass, DecodesPerPass decodes each way, each pass starting one way further along; after one untimed decode each way. Empty on a failed decode.
std::optional<DecodeTimes> timeDecodes(const BusiestFrame& frame, int passes)
{
	bool failed = false;
	std::vector<std::function<void()>> decodes{ [&] { failed = ImageDecoding::decode(frame.jpeg).image.isNull() || failed; } };
	std::vector<PlaneBuffers> buffers;
	buffers.reserve(std::size(PlaneScalesEighths)); // the decodes refer to the buffers
	for (const int scaleEighths : PlaneScalesEighths)
	{
		const PlaneBuffers& target = buffers.emplace_back(planeBuffers(ImageDecoding::dctScaledSize(frame.size, scaleEighths)));
		decodes.emplace_back([&frame, &failed, &target, scaleEighths] {
			failed = !ImageDecoding::decodeYuv420Jpeg(frame.jpeg, frame.size, target.planes, target.strides, scaleEighths) || failed;
		});
	}

	for (const auto& decode : decodes)
		decode();
	std::vector<std::vector<double>> passMedians(decodes.size());
	for (int pass = 0; pass < passes && !failed; ++pass)
	{
		for (size_t i = 0; i < decodes.size(); ++i)
		{
			const size_t way = (static_cast<size_t>(pass) + i) % decodes.size();
			std::vector<double> ms;
			for (int decode = 0; decode < DecodesPerPass; ++decode)
				ms.push_back(timedMs(decodes[way]));
			passMedians[way].push_back(median(std::move(ms)));
		}
	}
	if (failed)
		return std::nullopt;
	DecodeTimes times{ .rgbMs = std::move(passMedians.front()) };
	times.planesMs.assign(std::make_move_iterator(passMedians.begin() + 1), std::make_move_iterator(passMedians.end()));
	return times;
}

// "12.3 ms (4%)": the median over the passes, the pass range in % of it
QString msWithSpread(const std::vector<double>& passMs)
{
	const double ms = median(passMs);
	const double spread = (*std::ranges::max_element(passMs) - *std::ranges::min_element(passMs)) / ms * 100;
	return QStringLiteral("%1 ms (%2%)").arg(ms, 0, 'f', 2).arg(spread, 0, 'f', 0);
}

} // namespace

QString oscillationMethodName(OscillationMethod method)
{
	switch (method)
	{
	case OscillationMethod::Libav: return QStringLiteral("libav");
	case OscillationMethod::LibavHardware: return QStringLiteral("libav-hw");
	}
	return {};
}

int runOscillationPreparationBenchmark(const OscillationPreparationOptions& options)
{
	QDir out{ options.outFolder };
	if (!out.mkpath("."))
	{
		fprintf(stderr, "Cannot create %s\n", qUtf8Printable(out.path()));
		return EXIT_FAILURE;
	}

	const int pinnedProcessors = options.pinned ? pinToPerformanceCores() : 0;

	// The player caps the frames at its window's screen
	const QScreen* const screen = QGuiApplication::primaryScreen();
	const QSize screenPixels = screen->geometry().size() * screen->devicePixelRatio();

	ProgressLine progress;
	const std::vector<QString> paths = collectFiles(options.paths);
	const std::vector<QString> fileNames = distinctFileNames(paths);
	std::vector<Video> videos;
	QString skipped;
	for (size_t i = 0; i < paths.size(); ++i)
	{
		progress.show(QStringLiteral("Probing %1/%2: %3").arg(i + 1).arg(paths.size()).arg(fileNames[i]));
		if (auto video = probeVideo(paths[i], options.seconds, screenPixels))
		{
			video->name = fileNames[i];
			videos.push_back(std::move(*video));
		}
		else
			skipped += QStringLiteral("  %1: %2\n").arg(fileNames[i], video.error());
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
		"methods %4; JPEG quality %5; frames capped at the primary screen's %6x%7 pixels and 1440p; seed %8")
		.arg(options.passes).arg(options.seconds, 0, 'f', 1).arg(IntervalStartFraction * 100, 0, 'f', 0).arg(methodNames.join(QStringLiteral(", ")))
		.arg(options.quality).arg(screenPixels.width()).arg(screenPixels.height()).arg(seed) + hardwareDeviceCondition();
	const QString conditions = QStringLiteral("Conditions: %1; %2; Qt's FFmpeg %3\n").arg(buildAndPinningConditions(pinnedProcessors), procedure,
		VideoDecoding::ffmpegVersion());
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	struct Job
	{
		size_t video = 0;
		OscillationMethod method = OscillationMethod::Libav;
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
			progress.show(QStringLiteral("%1: %2/%3, %4").arg(passName).arg(i + 1).arg(jobs.size()).arg(video.name));
			Sample& sample = samples.emplace_back(Sample{ .pass = pass, .video = jobs[i].video, .method = jobs[i].method,
				.preparation = prepare(jobs[i].method, video, options, keepMiddleFrames) });
			if (keepMiddleFrames && !sample.preparation.middleFrame.isNull() && out.mkpath("frames/" + video.name))
				sample.preparation.middleFrame.save(out.filePath("frames/" + video.name + '/' + oscillationMethodName(jobs[i].method) + ".png"));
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
		const QString& fileName = videos[i].name;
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
	summary += "\nlibav and libav-hw: prepareOscillationCache, decoding in software first or hardware first, from the call to every frame encoded. ms: the median over the timed "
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

int runOscillationDecodeBenchmark(const OscillationDecodeOptions& options)
{
	QDir out{ options.outFolder };
	if (!out.mkpath("."))
	{
		fprintf(stderr, "Cannot create %s\n", qUtf8Printable(out.path()));
		return EXIT_FAILURE;
	}

	const int pinnedProcessors = options.pinned ? pinToPerformanceCores() : 0;
	const QString conditions = QStringLiteral("Conditions: %1; per video the busiest of up to %2 frames spread over it, at its display size: the largest JPEG at "
		"quality %3, 4:2:0, without optimized Huffman tables; one thread; one untimed decode each way, then %4 passes of %5 decodes each way, each pass "
		"starting one way further along\n").arg(buildAndPinningConditions(pinnedProcessors)).arg(MaxSampledFrames).arg(options.quality).arg(options.passes).arg(DecodesPerPass);
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	constexpr int NameWidth = 34;
	constexpr int TimeWidth = 15;
	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6").arg("file", -NameWidth).arg("frame", 9).arg("KB", 6).arg("at s", 6).arg("sampled", 7)
		.arg("to RGB", TimeWidth);
	for (const int scaleEighths : PlaneScalesEighths)
		table += QStringLiteral(" %1").arg(QStringLiteral("planes %1/8").arg(scaleEighths), TimeWidth);
	table += '\n';
	QString skipped;
	ProgressLine progress;
	const std::vector<QString> paths = collectFiles(options.paths);
	const std::vector<QString> fileNames = distinctFileNames(paths);
	for (size_t i = 0; i < paths.size(); ++i)
	{
		const QString& fileName = fileNames[i];
		progress.show(QStringLiteral("%1/%2: %3").arg(i + 1).arg(paths.size()).arg(fileName));
		const BusiestFrame frame = findBusiestFrame(paths[i], options.quality);
		if (!frame.error.isEmpty())
		{
			skipped += QStringLiteral("  %1: %2\n").arg(fileName, frame.error);
			continue;
		}
		if (QFile jpegFile{ out.filePath(fileName + ".jpg") }; jpegFile.open(QIODevice::WriteOnly))
			jpegFile.write(frame.jpeg);
		const std::optional<DecodeTimes> times = timeDecodes(frame, options.passes);
		if (!times)
		{
			skipped += QStringLiteral("  %1: the JPEG does not decode\n").arg(fileName);
			continue;
		}
		// The name stays out of the arg() chain: each arg() also replaces markers such as "%5" in the text already inserted
		table += fileName.left(NameWidth).leftJustified(NameWidth) + ' ';
		table += QStringLiteral("%1 %2 %3 %4 %5").arg(QStringLiteral("%1x%2").arg(frame.size.width()).arg(frame.size.height()), 9)
			.arg(static_cast<double>(frame.jpeg.size()) / 1024, 6, 'f', 0).arg(frame.timeS, 6, 'f', 2).arg(frame.sampledFrames, 7)
			.arg(msWithSpread(times->rgbMs), TimeWidth);
		for (const std::vector<double>& planesMs : times->planesMs)
			table += ' ' + msWithSpread(planesMs).rightJustified(TimeWidth);
		table += '\n';
	}
	progress.clear();

	QString summary = conditions;
	if (!skipped.isEmpty())
		summary += "\nSkipped:\n" + skipped;
	summary += "\nframe: as stored, not turned upright. KB: the busiest frame's JPEG, saved as <file name>.jpg. at s: about where it shows. to RGB: "
		"ImageDecoding::decode. planes n/8: decodeYuv420Jpeg, the decode OscillatingPlayback uses for each frame it shows, DCT-reduced to n/8 of each side. "
		"Each: the median decode over the passes, the pass range in % of it.\n\n" + table;
	writeTextFile(out.filePath("summary.txt"), summary);
	printf("\n%s", qUtf8Printable(summary));
	return EXIT_SUCCESS;
}
