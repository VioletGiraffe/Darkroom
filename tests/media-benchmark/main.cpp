// Times making one video thumbnail three ways: Qt Multimedia, Qt's FFmpeg libraries in this process, and the system's thumbnailer.
// With --images, times making image thumbnails as Quickroom's tiles make them: see ImageThumbnails.h.
// With --viewer-preview, times the image viewer's JPEG preview against the full decode: see ViewerPreview.h.
// With --raw-render, times camera raw renders, LibRaw's own stages and the image viewer's whole decode: see RawRender.h.
// With --oscillation, times preparing oscillating playback's frame cache; with --oscillation-decode, decoding a cached frame: see OscillationPreparation.h.
// With --stream-info, times opening a video apart from reading its stream info: see StreamInfo.h.
// With --check-tiles, lists the videos under a folder that Quickroom's tiles get no frame for: see TileCheck.h.
// How to run it, and what to check before trusting the numbers: docs/build.md, "Media benchmark".

#include "BenchmarkCommon.h"
#include "FrameGrabbers.h"
#include "ImageThumbnails.h"
#include "OscillationPreparation.h"
#include "RawRender.h"
#include "StreamInfo.h"
#include "SystemFileCache.h"
#include "TileCheck.h"
#include "VideoProbe.h"
#include "ViewerPreview.h"
#include "VideoDecoding/DecodeDispatcher.h"
#include "VideoDecoding/VideoDecoding.h"
#include "Windows/OscillationCache.h"

#include "compiler/compiler_warnings_control.h"
#include "utility/performance_cores.hpp"
#include "utility/power_throttling.hpp"

DISABLE_COMPILER_WARNINGS
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QLatin1StringView>
#include <QRegularExpression>
#include <QRgb>
#include <QSize>
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <iterator>
#include <latch>
#include <map>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace {

enum class Method { QtMultimedia, Libav, LibavHardware, LibavStaged, System };
enum class Position { First, Keyframe, Preview };

constexpr Method AllMethods[]{ Method::QtMultimedia, Method::Libav, Method::LibavHardware, Method::LibavStaged, Method::System };
constexpr Position AllPositions[]{ Position::First, Position::Keyframe, Position::Preview };

bool isLibav(Method method)
{
	return method == Method::Libav || method == Method::LibavHardware || method == Method::LibavStaged;
}

constexpr double KeyframeTimeFraction = 0.1; // the keyframe at or before this fraction of the duration
constexpr int PreviewFrameCount = 4; // Darkroom's default
constexpr int BlackMeanLuma = 16;
constexpr double AspectTolerance = 0.03;

struct Job
{
	size_t video = 0;
	Method method = Method::System;
	Position position = Position::First; // ignored for System: the thumbnailer picks its own frame

	bool operator==(const Job&) const = default;
};

struct Sample
{
	int pass = 0; // 0: the warm-up pass, left out of the summary's times
	Job job;
	bool firstCall = false; // the method's first grab in the process, startup included
	double ms = 0;
	double cpuMs = -1; // the process's CPU time during the grab; negative when other grabs ran at the same time
	QString error;
	QSize imageSize;
	bool aspectMatches = false;
	int meanLuma = -1;
	double frameTimeS = -1;
	QString decoder; // warm-up pass only, except libav-staged's: every grab's
	// libav-staged only: see Grab
	double readMs = -1;
	double waitMs = -1;
	double decodeMs = -1;
	QString route;
};

struct Setup
{
	std::vector<VideoInfo> videos;
	std::vector<QString> videoNames; // per video: distinctFileNames
	QSize box;
	int timeoutMs = 0;
	bool qtSoftwareDecoding = false;
	std::optional<QtMultimediaGrabber> qt;
};

QString methodName(Method method, bool qtSoftwareDecoding)
{
	switch (method)
	{
	case Method::QtMultimedia: return qtSoftwareDecoding ? QStringLiteral("qt-sw") : QStringLiteral("qt");
	case Method::Libav: return QStringLiteral("libav");
	case Method::LibavHardware: return QStringLiteral("libav-hw");
	case Method::LibavStaged: return QStringLiteral("libav-staged");
	case Method::System: return QStringLiteral("system");
	}
	return {};
}

QString positionName(Position position)
{
	switch (position)
	{
	case Position::First: return QStringLiteral("first");
	case Position::Keyframe: return QStringLiteral("keyframe");
	case Position::Preview: return QStringLiteral("preview");
	}
	return {};
}

QString jobLabel(const Job& job, const Setup& setup)
{
	return methodName(job.method, setup.qtSoftwareDecoding) + '/' + (job.method == Method::System ? QStringLiteral("own") : positionName(job.position));
}

// Qt grabs only the first frame here
bool canGrab(Method method, Position position)
{
	return method != Method::QtMultimedia || position == Position::First;
}

// A single frame's position: not for Preview
VideoDecoding::FramePosition framePosition(Position position)
{
	return position == Position::Keyframe ? VideoDecoding::FramePosition::KeyframeAtOrBefore : VideoDecoding::FramePosition::First;
}

VideoDecoding::FrameRequest stagedRequest(const Setup& setup, const VideoInfo& video, Position position)
{
	if (position == Position::Preview)
		return stagedPreviewRequest(video, PreviewFrameCount);
	return { .path = video.path, .position = framePosition(position), .times{ VideoDecoding::FractionOfDuration{ KeyframeTimeFraction } }, .box = setup.box };
}

Grab runGrab(Setup& setup, const VideoInfo& video, Method method, Position position, bool collectLog)
{
	switch (method)
	{
	case Method::QtMultimedia:
		return setup.qt->grabFirstFrame(video, setup.timeoutMs, collectLog);
	case Method::Libav:
	case Method::LibavHardware:
	{
		using VideoDecoding::Decoding;
		const Decoding decoding = method == Method::Libav ? Decoding::Software : Decoding::HardwareFirst;
		if (position == Position::Preview)
			return grabPreviewWithLibav(video, PreviewFrameCount, decoding, collectLog);
		return grabWithLibav(video, framePosition(position), KeyframeTimeFraction, setup.box, decoding, collectLog);
	}
	case Method::LibavStaged:
		return stagedGrab(VideoDecoding::dispatchDecodeAndWait(stagedRequest(setup, video, position)));
	case Method::System:
		return grabWithSystemThumbnailer(video.path, std::max(setup.box.width(), setup.box.height()));
	}
	return {};
}

// What the log shows of the decoder: the Qt backend's "found decoder <name>", VideoDecoding's decoder name
QString decoderFromLog(Method method, const QString& log)
{
	if (method == Method::QtMultimedia)
	{
		// One line per stream, the audio stream's too: found decoder "h264" for id 27
		static const QRegularExpression decoderPattern{ R"(found decoder "?([\w-]+))" };
		QStringList decoders;
		for (QRegularExpressionMatchIterator it = decoderPattern.globalMatch(log); it.hasNext();)
		{
			if (const QString decoder = it.next().captured(1); !decoders.contains(decoder))
				decoders.push_back(decoder);
		}
		return decoders.join(' ') + (log.contains(QLatin1StringView{ "HW device is OK" }) ? " + hw device" : "");
	}
	if (isLibav(method))
		return log;
	return {};
}

bool aspectMatches(QSize image, QSize display)
{
	if (image.isEmpty() || display.isEmpty())
		return false;
	const double imageAspect = static_cast<double>(image.width()) / image.height();
	const double displayAspect = static_cast<double>(display.width()) / display.height();
	return std::abs(imageAspect / displayAspect - 1.0) < AspectTolerance;
}

int meanLuma(const QImage& image)
{
	const QImage rgb = image.convertToFormat(QImage::Format_RGB32);
	uint64_t sum = 0;
	for (int y = 0; y < rgb.height(); ++y)
	{
		const auto* line = reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
		for (int x = 0; x < rgb.width(); ++x)
			sum += static_cast<uint64_t>(qGray(line[x]));
	}
	return static_cast<int>(sum / (static_cast<uint64_t>(rgb.width()) * static_cast<uint64_t>(rgb.height())));
}

Sample makeSample(int pass, const Job& job, const Grab& grab, const VideoInfo& video, double cpuMs = -1)
{
	Sample sample{ .pass = pass, .job = job, .ms = grab.ms, .cpuMs = cpuMs, .error = grab.error, .frameTimeS = grab.frameTimeS, .decoder = grab.decoder,
		.readMs = grab.readMs, .waitMs = grab.waitMs, .decodeMs = grab.decodeMs, .route = grab.route };
	if (!grab.image.isNull())
	{
		sample.imageSize = grab.image.size();
		sample.aspectMatches = aspectMatches(grab.image.size(), video.displaySize);
		sample.meanLuma = meanLuma(grab.image);
	}
	return sample;
}

// Only while no other grab runs: the sample's CPU time is the whole process's
std::pair<Sample, Grab> grabAlone(Setup& setup, int pass, const Job& job, bool collectLog)
{
	const VideoInfo& video = setup.videos[job.video];
	const double cpuBefore = processCpuMs();
	Grab grab = runGrab(setup, video, job.method, job.position, collectLog);
	const double cpuMs = processCpuMs() - cpuBefore;
	return { makeSample(pass, job, grab, video, cpuMs), std::move(grab) };
}

// The warm-up pass runs every job once untimed, collecting each method's log and saving each image to look at
std::vector<Sample> runPass(Setup& setup, std::vector<Job> jobs, int pass, std::mt19937& random, const QDir& out, const QString& passName,
	ProgressLine& progress)
{
	std::ranges::shuffle(jobs, random);
	const bool warmUp = pass == 0;
	std::set<Method> methodsCalled;

	std::vector<Sample> samples;
	samples.reserve(jobs.size());
	for (const Job& job : jobs)
	{
		const VideoInfo& video = setup.videos[job.video];
		progress.show(QStringLiteral("%1: %2/%3 grabs, %4").arg(passName).arg(samples.size() + 1).arg(jobs.size()).arg(QFileInfo{ video.path }.fileName()));
		auto [measured, grab] = grabAlone(setup, pass, job, warmUp);
		Sample& sample = samples.emplace_back(std::move(measured));
		if (!warmUp)
			continue;

		sample.firstCall = methodsCalled.insert(job.method).second;
		if (sample.decoder.isEmpty())
			sample.decoder = decoderFromLog(job.method, grab.log);
		const QString folder = jobLabel(job, setup).replace('/', '-');
		const QString& fileName = setup.videoNames[job.video];
		if (!grab.image.isNull() && out.mkpath("images/" + folder))
			grab.image.save(out.filePath("images/" + folder + '/' + fileName + ".png"));
		if (!grab.log.isEmpty() && out.mkpath("logs/" + folder))
			writeTextFile(out.filePath("logs/" + folder + '/' + fileName + ".txt"), grab.log);
	}
	return samples;
}

// One method and position's grabs in one pass, all threads together
struct GroupWallTime
{
	int pass = 0;
	Method method = Method::Libav;
	Position position = Position::First;
	size_t grabs = 0;
	double ms = 0;
	double cpuMs = 0; // the whole process's
};

// The end of the method and position group starting at groupBegin
size_t jobGroupEnd(const std::vector<Job>& jobs, size_t groupBegin)
{
	size_t groupEnd = groupBegin;
	while (groupEnd < jobs.size() && jobs[groupEnd].method == jobs[groupBegin].method && jobs[groupEnd].position == jobs[groupBegin].position)
		++groupEnd;
	return groupEnd;
}

// The group's jobs taken from a shared queue in their order by threadCount threads; libav-staged's all dispatched at once, its decoders limited
// by setDispatcherLimits. Each sample is stored at its job's index, made after the wall time.
// Only for the libav methods: a Qt grab requires the GUI thread.
void grabGroupConcurrently(Setup& setup, const std::vector<Job>& jobs, size_t groupBegin, size_t groupEnd, int pass, int threadCount,
	const QString& groupName, ProgressLine& progress, std::vector<Sample>& samples, std::vector<GroupWallTime>& wallTimes)
{
	const bool staged = jobs[groupBegin].method == Method::LibavStaged;
	progress.show(QStringLiteral("%1: %2 videos, %3 threads").arg(groupName).arg(groupEnd - groupBegin).arg(threadCount));
	std::vector<VideoDecoding::FrameRequest> stagedRequests;
	if (staged)
	{
		for (size_t index = groupBegin; index < groupEnd; ++index)
			stagedRequests.push_back(stagedRequest(setup, setup.videos[jobs[index].video], jobs[index].position));
	}
	std::vector<Grab> grabs(groupEnd - groupBegin);
	std::vector<VideoDecoding::RequestedFrames> stagedResults(stagedRequests.size());
	const double cpuBefore = processCpuMs();
	QElapsedTimer timer;
	timer.start();
	if (staged)
	{
		std::latch allDecoded{ static_cast<std::ptrdiff_t>(stagedRequests.size()) };
		for (size_t i = 0; i < stagedRequests.size(); ++i)
		{
			VideoDecoding::dispatchDecode(std::move(stagedRequests[i]), [&stagedResults, &allDecoded, i](VideoDecoding::RequestedFrames result) {
				stagedResults[i] = std::move(result);
				allDecoded.count_down();
			});
		}
		allDecoded.wait();
	}
	else
	{
		std::atomic<size_t> next{ groupBegin };
		std::vector<std::jthread> threads;
		for (int i = 0; i < threadCount; ++i)
		{
			threads.emplace_back([&] {
				for (size_t index = next++; index < groupEnd; index = next++)
					grabs[index - groupBegin] = runGrab(setup, setup.videos[jobs[index].video], jobs[index].method, jobs[index].position, false);
			});
		}
	}
	const double ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;
	const double cpuMs = processCpuMs() - cpuBefore;
	for (size_t i = 0; i < stagedResults.size(); ++i)
		grabs[i] = stagedGrab(std::move(stagedResults[i]));
	for (size_t index = groupBegin; index < groupEnd; ++index)
		samples[index] = makeSample(pass, jobs[index], grabs[index - groupBegin], setup.videos[jobs[index].video]);
	wallTimes.push_back({ pass, jobs[groupBegin].method, jobs[groupBegin].position, groupEnd - groupBegin, ms, cpuMs });
	progress.clear();
	printf("%s: %zu videos, %.2f s, CPU %.2f s\n", qUtf8Printable(groupName), groupEnd - groupBegin, ms / 1000, cpuMs / 1000);
	fflush(stdout);
}

// Per method and position, in a new random order: the jobs grabbed by threadCount threads
std::vector<Sample> runParallelPass(Setup& setup, std::vector<Job> jobs, int pass, std::mt19937& random, int threadCount, const QString& passName,
	ProgressLine& progress, std::vector<GroupWallTime>& wallTimes)
{
	std::ranges::shuffle(jobs, random);
	std::ranges::stable_sort(jobs, {}, [](const Job& job) { return std::pair{ job.method, job.position }; });

	std::vector<Sample> samples(jobs.size());
	for (size_t groupBegin = 0; groupBegin < jobs.size();)
	{
		const size_t groupEnd = jobGroupEnd(jobs, groupBegin);
		grabGroupConcurrently(setup, jobs, groupBegin, groupEnd, pass, threadCount, passName + ", " + jobLabel(jobs[groupBegin], setup), progress, samples,
			wallTimes);
		groupBegin = groupEnd;
	}
	return samples;
}

// The first video of each codec and file type: grabbing it loads the code a method runs for files of its kind
std::vector<size_t> warmUpVideos(const Setup& setup)
{
	std::vector<size_t> videos;
	std::set<std::pair<QString, QString>> kinds;
	for (size_t video = 0; video < setup.videos.size(); ++video)
	{
		if (kinds.insert({ setup.videos[video].codec, QFileInfo{ setup.videos[video].path }.suffix().toLower() }).second)
			videos.push_back(video);
	}
	return videos;
}

// Per method and position: the warm-up videos grabbed untimed, the file cache purged, then every video once, in the order given,
// by threadCount threads when it is positive. Requires the jobs grouped by method and position. Fails when the cache cannot be purged.
std::expected<std::vector<Sample>, QString> runColdPass(Setup& setup, const std::vector<Job>& jobs, int pass, const std::vector<size_t>& warmUps,
	int threadCount, const QString& passName, ProgressLine& progress, std::vector<GroupWallTime>& wallTimes)
{
	std::vector<QString> videoPaths;
	videoPaths.reserve(setup.videos.size());
	for (const VideoInfo& video : setup.videos)
		videoPaths.push_back(video.path);

	std::vector<Sample> samples(jobs.size());
	for (size_t groupBegin = 0; groupBegin < jobs.size();)
	{
		const size_t groupEnd = jobGroupEnd(jobs, groupBegin);
		const Method method = jobs[groupBegin].method;
		const Position position = jobs[groupBegin].position;
		const QString groupName = passName + ", " + jobLabel(jobs[groupBegin], setup);
		QElapsedTimer timer;
		timer.start();

		for (size_t i = 0; i < warmUps.size(); ++i)
		{
			progress.show(QStringLiteral("%1: warm-up %2/%3").arg(groupName).arg(i + 1).arg(warmUps.size()));
			std::ignore = runGrab(setup, setup.videos[warmUps[i]], method, position, false);
		}
		progress.show(groupName + ": purging the file cache");
		if (QString error = purgeSystemFileCache(videoPaths); !error.isEmpty())
		{
			progress.clear();
			return std::unexpected(std::move(error));
		}

		if (threadCount > 0)
			grabGroupConcurrently(setup, jobs, groupBegin, groupEnd, pass, threadCount, groupName, progress, samples, wallTimes);
		else
		{
			for (size_t index = groupBegin; index < groupEnd; ++index)
			{
				const VideoInfo& video = setup.videos[jobs[index].video];
				progress.show(QStringLiteral("%1: %2/%3 videos, %4").arg(groupName).arg(index - groupBegin + 1).arg(groupEnd - groupBegin)
					.arg(QFileInfo{ video.path }.fileName()));
				samples[index] = grabAlone(setup, pass, jobs[index], false).first;
			}
			progress.clear();
			printf("%s: %zu videos, %.1f s\n", qUtf8Printable(groupName), groupEnd - groupBegin, static_cast<double>(timer.elapsed()) / 1000);
			fflush(stdout);
		}
		groupBegin = groupEnd;
	}
	return samples;
}

// A video's groups in a summary table, each with its rank in the table's order
using VideoGroups = std::vector<std::pair<int, QString>>;

VideoGroups codecGroups(const VideoInfo& video)
{
	return { { 0, QStringLiteral("(all)") }, { 1, video.codec } };
}

// The resolution class, by the shorter side, then the traits that change how a file decodes or seeks
VideoGroups traitGroups(const VideoInfo& video)
{
	const int shorterSide = std::min(video.displaySize.width(), video.displaySize.height());
	VideoGroups groups;
	if (shorterSide < 720)
		groups.emplace_back(0, QStringLiteral("under 720p"));
	else if (shorterSide <= 1088)
		groups.emplace_back(1, QStringLiteral("720p-1080p"));
	else
		groups.emplace_back(2, QStringLiteral("above 1080p"));
	if (video.rotated)
		groups.emplace_back(3, QStringLiteral("rotated"));
	if (video.bitDepth > 8)
		groups.emplace_back(4, QStringLiteral("over 8-bit"));
	if (video.interlaced)
		groups.emplace_back(5, QStringLiteral("interlaced"));
	if (video.moovAtEnd)
		groups.emplace_back(6, QStringLiteral("moov at end"));
	return groups;
}

QString resultsCsv(const std::vector<Sample>& samples, const Setup& setup)
{
	QString csv = "pass,file,codec,traits,display,method,position,first_call,ms,cpu_ms,error,width,height,aspect_ok,mean_luma,frame_time_s,decoder,"
		"read_ms,wait_ms,decode_ms,route\n";
	for (const Sample& sample : samples)
	{
		const VideoInfo& video = setup.videos[sample.job.video];
		QStringList traits;
		for (const auto& [rank, name] : traitGroups(video))
			traits.push_back(name);
		const QStringList fields{
			QString::number(sample.pass),
			csvField(setup.videoNames[sample.job.video]),
			video.codec,
			traits.join(';'),
			QStringLiteral("%1x%2").arg(video.displaySize.width()).arg(video.displaySize.height()),
			methodName(sample.job.method, setup.qtSoftwareDecoding),
			sample.job.method == Method::System ? QStringLiteral("own") : positionName(sample.job.position),
			sample.firstCall ? QStringLiteral("1") : QStringLiteral("0"),
			QString::number(sample.ms, 'f', 2),
			QString::number(sample.cpuMs, 'f', 2),
			csvField(sample.error),
			QString::number(sample.imageSize.width()),
			QString::number(sample.imageSize.height()),
			sample.aspectMatches ? QStringLiteral("1") : QStringLiteral("0"),
			QString::number(sample.meanLuma),
			QString::number(sample.frameTimeS, 'f', 3),
			csvField(sample.decoder),
			QString::number(sample.readMs, 'f', 2),
			QString::number(sample.waitMs, 'f', 2),
			QString::number(sample.decodeMs, 'f', 2),
			sample.route,
		};
		csv += fields.join(',') + '\n';
	}
	return csv;
}

// Per job label and group: the median over passes of each pass's median over files, and the range of the pass medians.
// The CPU time, where the grabs ran one at a time: the median over passes of each pass's mean.
// Failures, black frames and aspect mismatches count files; the last two only from inspectedPass.
QString summaryTable(const std::vector<Sample>& samples, const Setup& setup, int passes, int inspectedPass, const QString& groupColumn,
	VideoGroups (*groupsOf)(const VideoInfo&))
{
	struct Group
	{
		std::map<int, std::vector<double>> msByPass, cpuMsByPass;
		std::set<size_t> videos, failed, black, wrongAspect;
	};
	std::map<std::tuple<QString, int, QString>, Group> groups;
	for (const Sample& sample : samples)
	{
		const QString label = jobLabel(sample.job, setup);
		for (const auto& [rank, name] : groupsOf(setup.videos[sample.job.video]))
		{
			Group& group = groups[{ label, rank, name }];
			group.videos.insert(sample.job.video);
			if (!sample.error.isEmpty())
				group.failed.insert(sample.job.video);
			else if (sample.pass > 0)
			{
				group.msByPass[sample.pass].push_back(sample.ms);
				if (sample.cpuMs >= 0)
					group.cpuMsByPass[sample.pass].push_back(sample.cpuMs);
			}
			if (sample.pass == inspectedPass && sample.error.isEmpty())
			{
				if (sample.meanLuma < BlackMeanLuma)
					group.black.insert(sample.job.video);
				if (!sample.aspectMatches)
					group.wrongAspect.insert(sample.job.video);
			}
		}
	}

	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9\n")
		.arg("method/position", -18).arg(groupColumn, -16).arg("files", 5).arg("median ms", 10).arg("pass range", 16).arg("cpu ms", 8)
		.arg("failed", 6).arg("black", 5).arg("aspect", 6);
	QString previousLabel;
	for (const auto& [key, group] : groups)
	{
		const auto& [label, rank, name] = key;
		std::vector<double> passMedians;
		for (const auto& [pass, ms] : group.msByPass)
			passMedians.push_back(median(ms));
		std::vector<double> cpuPassMeans;
		for (const auto& [pass, cpuMs] : group.cpuMsByPass)
			cpuPassMeans.push_back(std::accumulate(cpuMs.begin(), cpuMs.end(), 0.0) / static_cast<double>(cpuMs.size()));
		const QString cpuText = cpuPassMeans.empty() ? QStringLiteral("-") : QString::number(median(cpuPassMeans), 'f', 1);

		const bool complete = static_cast<int>(passMedians.size()) == passes;
		const QString medianText = passMedians.empty() ? QStringLiteral("-") : QString::number(median(passMedians), 'f', 1) + (complete ? "" : "*");
		const QString rangeText = passMedians.empty() ? QStringLiteral("-")
			: QStringLiteral("%1-%2").arg(*std::ranges::min_element(passMedians), 0, 'f', 1).arg(*std::ranges::max_element(passMedians), 0, 'f', 1);
		if (!previousLabel.isEmpty() && label != previousLabel)
			table += '\n';
		previousLabel = label;
		table += QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9\n")
			.arg(label, -18).arg(name, -16).arg(static_cast<qulonglong>(group.videos.size()), 5).arg(medianText, 10).arg(rangeText, 16).arg(cpuText, 8)
			.arg(static_cast<qulonglong>(group.failed.size()), 6).arg(static_cast<qulonglong>(group.black.size()), 5)
			.arg(static_cast<qulonglong>(group.wrongAspect.size()), 6);
	}
	return table;
}

// Per method, position and grab count: the median over passes of the group's wall time, the grabs per second it gives, and the median CPU time
// with the cores it kept busy on average. A cold run's pass 1 can have more grabs than later passes: the grabs that fail in it are not run again.
QString throughputTable(const std::vector<GroupWallTime>& wallTimes, const Setup& setup)
{
	struct Times
	{
		std::vector<double> ms, cpuMs;
	};
	std::map<std::tuple<Method, Position, size_t>, Times> groups;
	for (const GroupWallTime& wallTime : wallTimes)
	{
		Times& times = groups[{ wallTime.method, wallTime.position, wallTime.grabs }];
		times.ms.push_back(wallTime.ms);
		times.cpuMs.push_back(wallTime.cpuMs);
	}

	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6 %7\n")
		.arg("method/position", -18).arg("grabs", 5).arg("median s", 9).arg("pass range", 16).arg("grabs/s", 8).arg("cpu s", 8).arg("cores", 6);
	for (const auto& [key, times] : groups)
	{
		const auto& [method, position, grabs] = key;
		const double medianMs = median(times.ms);
		const double medianCpuMs = median(times.cpuMs);
		table += QStringLiteral("%1 %2 %3 %4 %5 %6 %7\n")
			.arg(jobLabel({ .method = method, .position = position }, setup), -18)
			.arg(static_cast<qulonglong>(grabs), 5)
			.arg(medianMs / 1000, 9, 'f', 2)
			.arg(QStringLiteral("%1-%2").arg(*std::ranges::min_element(times.ms) / 1000, 0, 'f', 2).arg(*std::ranges::max_element(times.ms) / 1000, 0, 'f', 2),
				16)
			.arg(static_cast<double>(grabs) * 1000 / medianMs, 8, 'f', 1)
			.arg(medianCpuMs / 1000, 8, 'f', 2)
			.arg(medianCpuMs / medianMs, 6, 'f', 2);
	}
	return table;
}

template <typename T>
std::optional<std::vector<T>> parseNames(const QString& list, const auto& all, const auto& nameOf)
{
	std::vector<T> chosen;
	for (const QString& name : list.split(',', Qt::SkipEmptyParts))
	{
		const auto match = std::ranges::find_if(all, [&](const T& item) { return nameOf(item) == name.trimmed(); });
		if (match == std::end(all))
		{
			fprintf(stderr, "Unknown name: %s\n", qUtf8Printable(name));
			return std::nullopt;
		}
		if (std::ranges::find(chosen, *match) == chosen.end())
			chosen.push_back(*match);
	}
	return chosen;
}

} // namespace

#ifdef PREFER_NVIDIA_GPU
// NVIDIA's Optimus driver reads this export: it creates the process's Direct3D devices on the discrete GPU, which DXVA2 cannot reach otherwise
extern "C" __declspec(dllexport) unsigned long NvOptimusEnablement = 1;
#endif

int main(int argc, char* argv[])
{
	disablePowerThrottling();
	QGuiApplication app{ argc, argv };

	QCommandLineParser parser;
	parser.setApplicationDescription("Times making one video thumbnail with Qt Multimedia, Qt's FFmpeg libraries in this process, and the system's thumbnailer; "
		"with --images, making image thumbnails stage by stage; with --viewer-preview, the image viewer's JPEG preview against the full decode; "
		"with --raw-render, camera raw renders at half and full size, LibRaw's own stages and the image viewer's whole decode; "
		"with --oscillation, preparing oscillating playback's frame cache; with --oscillation-decode, decoding a cached frame; with --stream-info, "
		"opening a video apart from reading its stream info; with --check-tiles, which videos under a folder Quickroom's tiles get no frame for. "
		"See docs/build.md, \"Media benchmark\".");
	parser.addHelpOption();
	parser.addPositionalArgument("paths", "Videos and folders of them; files Qt's FFmpeg finds no video in are skipped. "
		"With --images: image files and folders of them; files that do not decode are skipped (with --threads or --decode-threads, the probe only reads JPEGs and camera raws). "
		"With --viewer-preview: JPEG files and folders of them; files the viewer gives no preview are skipped. "
		"With --raw-render: camera raws and folders of them; other files are skipped. "
		"With --oscillation or --oscillation-decode: videos and folders of them; files Qt's FFmpeg finds no video or no duration in are skipped. "
		"With --stream-info: videos and folders of them; files Qt's FFmpeg finds no video in are skipped. "
		"With --check-tiles: videos and folders, searched recursively for the files Quickroom shows as videos.");
	const QCommandLineOption outOption{ "out",
		"The folder for results.csv, summary.txt, for videos the warm-up pass's images and logs, and the thumbnails --save-thumbnails saves.", "folder" };
	const QCommandLineOption sizeOption{ "size", "The thumbnail's longer side, in pixels.", "pixels", "256" };
	const QCommandLineOption passesOption{ "passes",
		"Timed passes, each running every job once: in a new random order after a warm-up pass, or as --cold describes.", "count", "3" };
	const QCommandLineOption methodsOption{ "methods",
		"Comma-separated, of qt, libav, libav-hw, libav-staged and system; libav, libav-hw and system by default. qt grabs only the first frame "
		"(--positions first). libav-staged decodes as Darkroom does, on VideoDecoding's dispatcher: each video's packets read on the I/O pool, then "
		"decoded on GPU threads (hardware) or CPU pool tasks (software) as the video's route allows; one grab at a time without --threads.", "names" };
	const QCommandLineOption hardwareSlotsOption{ "hw-slots", "With --threads: libav-staged's GPU threads.", "count", "2" };
	const QCommandLineOption positionsOption{ "positions",
		"Comma-separated, of first, keyframe (the keyframe at or before 10%, not for qt) and preview (Darkroom's video preview: 4 exact frames from 10% to 90%, "
		"fitted to 360 px high whatever --size says, not for qt); keyframe by default, the frame the tiles show. "
		"The system thumbnailer picks its own.", "names" };
	const QCommandLineOption qtSoftwareOption{ "qt-software", "Qt Multimedia decodes in software only, its method named qt-sw." };
	const QCommandLineOption timeoutOption{ "timeout", "Seconds one grab may take before it fails.", "seconds", "60" };
	const QCommandLineOption coldOption{ "cold",
		"Windows (elevated) and Linux: the videos are read from the disk, not the file cache. Per method and position, the first video of each "
		"codec and file type is grabbed untimed, the file cache is purged (Linux: the videos' pages only), then each video is grabbed once in "
		"the order given, a folder's in name order. No warm-up pass, images or logs. With --images: per pass, the first file of each kind and file type is "
		"made untimed, the file cache is purged, then each file is made once in the order given. With --viewer-preview: each file's cached pages are purged before its read "
		"(Windows: the whole file cache). Requires --evict." };
	const QCommandLineOption evictOption{ "evict",
		QStringLiteral("Required with --cold: every purge of the file cache first reads %1 MiB of this file from the drive, past the file cache, to evict the "
			"drive's own read cache. Must be on the drive the measured files are read from, and none of them.").arg(driveCacheEvictionMiB), "file" };
	const QCommandLineOption remountOption{ "remount",
		"With --cold: every purge of the file cache runs this command instead, after the --evict read, one --remount per argument, the program first. "
		"It must remount the volume holding the measured files, which discards that volume's cache and leaves the system's own files cached "
		"(scripts/cold_volume.ps1 -Remount). The volume must come back at the same path.", "argument" };
	const QCommandLineOption threadsOption{ "threads",
		"libav methods only: each timed pass grabs one method and position's videos from this many threads at once, "
		"and the summary adds the grabs per second and the CPU time. libav-staged dispatches them all at once and decodes on this many threads, "
		"--hw-slots of them GPU threads, the rest CPU pool tasks. With --images: the timed passes run only the read, from this many threads, "
		"and the summary adds the read throughput.", "count" };
	const QCommandLineOption imagesOption{ "images",
		"Image thumbnails instead, as Quickroom's tiles make them: read (a camera raw's embedded preview), decode, fit; each stage timed. "
		"Timed passes follow an untimed probe pass over every file. Takes none of the video-only options." };
	const QCommandLineOption wholeOption{ "whole",
		"With --images: every file decodes whole. Without it, a JPEG decodes as the tiles decode it: DCT-reduced to the smallest scale covering the box, "
		"when that scale is 1/2 or below." };
	const QCommandLineOption saveThumbnailsOption{ "save-thumbnails",
		"With --images: each file's thumbnail from the first timed pass is saved in the out folder's thumbnails/ as <file name>.png, after the timed passes." };
	const QCommandLineOption decodeThreadsOption{ "decode-threads",
		"With --images: every file is read into memory first, then the timed passes run only the decode, from this many threads, "
		"and the summary adds the decode throughput.", "count" };
	const QCommandLineOption viewerPreviewOption{ "viewer-preview",
		"The image viewer's JPEG preview instead: per file the read, then the full decode alone, the 1/8 preview alone, and both started together on two "
		"threads, as the viewer runs them. Takes only --out, --passes, --cold and --unpinned." };
	const QCommandLineOption rawRenderOption{ "raw-render",
		"Camera raw renders instead: per file, read into memory untimed, its passes in a row, each rendering it at half and full size twice: LibRaw's own "
		"stages, and the image viewer's whole decode. Pinned, LibRaw's OpenMP threads are set to the performance cores' count. "
		"Takes only --out, --passes and --unpinned." };
	const QCommandLineOption oscillationOption{ "oscillation",
		"Oscillating playback's frame cache instead, prepared as the video player prepares it, per video an interval from 10% of the duration. "
		"Timed passes follow a warm-up pass. Takes only --out, --passes, --methods (libav, libav-hw; both by default), --seconds, "
		"--quality, --optimize, --quality-sweep, --save-frames and --unpinned." };
	const QCommandLineOption oscillationDecodeOption{ "oscillation-decode",
		"Decoding one of oscillating playback's cached frames for display instead: per video the busiest frame at its display size, encoded as the cache "
		"encodes it, decoded to RGB and to Y'CbCr planes at every DCT scale from 8/8 to 1/8. Takes only --out, --passes, --quality and --unpinned." };
	const QCommandLineOption streamInfoOption{ "stream-info",
		"VideoDecoding's opening of a file instead, its two steps timed apart: avformat_open_input and avformat_find_stream_info, with the values "
		"VideoDecoding reads that the second step changes. Timed passes follow an untimed pass, reading from the file cache. "
		"Takes only --out, --passes, --stream-info-limits and --unpinned." };
	const QCommandLineOption streamInfoLimitsOption{ "stream-info-limits",
		"With --stream-info: also times avformat_find_stream_info under these limits, comma-separated, any of analyze_ms=, fps_frames= and probe_bytes= "
		"(AVFormatContext's max_analyze_duration, fps_probe_size and probesize), and lists per file the values that differ from the call without them.",
		"limits" };
	const QCommandLineOption checkTilesOption{ "check-tiles",
		"A check of Quickroom's video tiles instead, not timed: every video under the paths, folders searched recursively, grabbed as a tile grabs it. "
		"Lists the videos with no frame and those showing their first frame for want of a duration; with --out, in that folder's failures.txt too. "
		"Takes only --out (optional here), --size and --hw-device." };
	const QCommandLineOption secondsOption{ "seconds", "With --oscillation: the interval's length; the whole video when it is shorter.", "seconds", "5" };
	const QCommandLineOption qualityOption{ "quality", "With --oscillation: the JPEG quality of libav and libav-hw; with --oscillation-decode, of the frame.",
		"1-100", QString::number(OscillationCacheJpeg.quality) };
	const QCommandLineOption optimizeOption{ "optimize", "With --oscillation: libav and libav-hw optimize their JPEGs' Huffman tables." };
	const QCommandLineOption qualitySweepOption{ "quality-sweep",
		"With --oscillation: after the timed passes, an untimed pass encodes every video's frames at each of these comma-separated qualities and reports "
		"the size and the encode time, without and with optimized Huffman tables.", "qualities" };
	const QCommandLineOption saveFramesOption{ "save-frames",
		"With --oscillation: each video's middle frame from the warm-up pass, per method, and from the quality sweep, per quality, saved as PNG in "
		"frames/<file name>/, converted to RGB as the player shows it." };
	const QCommandLineOption unpinnedOption{ "unpinned",
		"With --images, --viewer-preview, --raw-render, --oscillation, --oscillation-decode or --stream-info: the process is not pinned to a hybrid CPU's performance "
		"cores." };
	const QCommandLineOption hardwareDeviceOption{ "hw-device",
		"Hardware decoding (libav-hw and libav-staged, here and with --oscillation; there also libav's AV1, which has no software decoder) uses this FFmpeg device "
		"type only, instead of the platform's (DXVA2 on Windows), optionally on a device after a colon: an adapter index for dxva2 and d3d11va, "
		"a DRM render node for vaapi. Examples: d3d11va, d3d11va:1.", "type[:device]" };
	parser.addOptions({ outOption, sizeOption, passesOption, methodsOption, hardwareSlotsOption, positionsOption, qtSoftwareOption, timeoutOption, coldOption, evictOption, remountOption, threadsOption,
		imagesOption, wholeOption, saveThumbnailsOption, decodeThreadsOption, viewerPreviewOption, rawRenderOption, oscillationOption, oscillationDecodeOption,
		streamInfoOption, streamInfoLimitsOption, checkTilesOption, secondsOption, qualityOption, optimizeOption, qualitySweepOption, saveFramesOption, unpinnedOption, hardwareDeviceOption });
	parser.process(app);

	const bool images = parser.isSet(imagesOption);
	const bool viewerPreview = parser.isSet(viewerPreviewOption);
	const bool rawRender = parser.isSet(rawRenderOption);
	const bool oscillation = parser.isSet(oscillationOption);
	const bool oscillationDecode = parser.isSet(oscillationDecodeOption);
	const bool streamInfo = parser.isSet(streamInfoOption);
	const bool checkTiles = parser.isSet(checkTilesOption);
	if (parser.positionalArguments().empty() || (!parser.isSet(outOption) && !checkTiles))
		parser.showHelp(EXIT_FAILURE);

	Setup setup;
	const int size = parser.value(sizeOption).toInt();
	const int passes = parser.value(passesOption).toInt();
	setup.box = { size, size };
	setup.timeoutMs = parser.value(timeoutOption).toInt() * 1000;
	setup.qtSoftwareDecoding = parser.isSet(qtSoftwareOption);
	if (size <= 0 || passes <= 0 || setup.timeoutMs <= 0)
		parser.showHelp(EXIT_FAILURE);

	if (parser.isSet(hardwareDeviceOption) && (images || viewerPreview || rawRender || oscillationDecode || streamInfo))
	{
		fprintf(stderr, "--hw-device requires the video thumbnails, --oscillation or --check-tiles\n");
		return EXIT_FAILURE;
	}
	if (parser.isSet(hardwareSlotsOption) && (images || viewerPreview || rawRender || oscillation || oscillationDecode || streamInfo || checkTiles))
	{
		fprintf(stderr, "--hw-slots requires the video thumbnails\n");
		return EXIT_FAILURE;
	}
	if (parser.isSet(coldOption) != parser.isSet(evictOption) || (parser.isSet(remountOption) && !parser.isSet(coldOption)))
	{
		fprintf(stderr, "--cold and --evict require each other, and --remount requires --cold\n");
		return EXIT_FAILURE;
	}
	// Before the probe, which can take long on a hard drive
	if (parser.isSet(coldOption))
	{
		if (const QString error = enableSystemFileCachePurge(parser.value(evictOption), parser.values(remountOption)); !error.isEmpty())
		{
			fprintf(stderr, "%s\n", qUtf8Printable(error));
			return EXIT_FAILURE;
		}
	}
	// Must precede every decode: VideoDecoding creates each device once
	const auto applyHardwareDevice = [&] {
		if (!parser.isSet(hardwareDeviceOption))
			return true;
		const QString value = parser.value(hardwareDeviceOption);
		const qsizetype colon = value.indexOf(':');
		const QString error = VideoDecoding::overrideHardwareDevice(value.left(colon), colon < 0 ? QString{} : value.mid(colon + 1));
		if (!error.isEmpty())
			fprintf(stderr, "--hw-device: %s\n", qUtf8Printable(error));
		return error.isEmpty();
	};

	if (checkTiles)
	{
		const bool otherOptions = images || viewerPreview || rawRender || oscillation || oscillationDecode || streamInfo || parser.isSet(passesOption)
			|| parser.isSet(methodsOption) || parser.isSet(positionsOption) || parser.isSet(qtSoftwareOption) || parser.isSet(timeoutOption)
			|| parser.isSet(coldOption) || parser.isSet(threadsOption) || parser.isSet(wholeOption) || parser.isSet(decodeThreadsOption)
			|| parser.isSet(saveThumbnailsOption) || parser.isSet(secondsOption) || parser.isSet(qualityOption) || parser.isSet(optimizeOption)
			|| parser.isSet(qualitySweepOption) || parser.isSet(saveFramesOption) || parser.isSet(streamInfoLimitsOption) || parser.isSet(unpinnedOption);
		if (otherOptions)
		{
			fprintf(stderr, "--check-tiles takes only --out, --size and --hw-device\n");
			return EXIT_FAILURE;
		}
		if (!applyHardwareDevice())
			return EXIT_FAILURE;
		return runTileCheck({ .paths = parser.positionalArguments(), .outFolder = parser.value(outOption), .size = size });
	}
	if (streamInfo)
	{
		const bool otherOptions = images || viewerPreview || rawRender || oscillation || oscillationDecode || parser.isSet(sizeOption) || parser.isSet(methodsOption)
			|| parser.isSet(positionsOption) || parser.isSet(qtSoftwareOption) || parser.isSet(timeoutOption) || parser.isSet(coldOption)
			|| parser.isSet(threadsOption) || parser.isSet(wholeOption) || parser.isSet(decodeThreadsOption) || parser.isSet(saveThumbnailsOption)
			|| parser.isSet(secondsOption) || parser.isSet(qualityOption) || parser.isSet(optimizeOption) || parser.isSet(qualitySweepOption)
			|| parser.isSet(saveFramesOption);
		if (otherOptions)
		{
			fprintf(stderr, "--stream-info takes only --out, --passes, --stream-info-limits and --unpinned\n");
			return EXIT_FAILURE;
		}
		std::optional<StreamInfoLimits> limits;
		if (parser.isSet(streamInfoLimitsOption))
		{
			auto parsed = parseStreamInfoLimits(parser.value(streamInfoLimitsOption));
			if (!parsed)
			{
				fprintf(stderr, "--stream-info-limits: %s\n", qUtf8Printable(parsed.error()));
				return EXIT_FAILURE;
			}
			limits = *parsed;
		}
		return runStreamInfoBenchmark({ .paths = parser.positionalArguments(), .outFolder = parser.value(outOption), .passes = passes,
			.limits = limits, .pinned = !parser.isSet(unpinnedOption) });
	}
	if (parser.isSet(streamInfoLimitsOption))
	{
		fprintf(stderr, "--stream-info-limits requires --stream-info\n");
		return EXIT_FAILURE;
	}
	if (oscillationDecode)
	{
		const bool otherOptions = images || viewerPreview || rawRender || oscillation || parser.isSet(sizeOption) || parser.isSet(methodsOption)
			|| parser.isSet(positionsOption) || parser.isSet(qtSoftwareOption) || parser.isSet(timeoutOption) || parser.isSet(coldOption)
			|| parser.isSet(threadsOption) || parser.isSet(wholeOption) || parser.isSet(decodeThreadsOption) || parser.isSet(saveThumbnailsOption)
			|| parser.isSet(secondsOption) || parser.isSet(optimizeOption) || parser.isSet(qualitySweepOption)
			|| parser.isSet(saveFramesOption);
		const int quality = parser.value(qualityOption).toInt();
		if (otherOptions || quality < 1 || quality > 100)
		{
			fprintf(stderr, "--oscillation-decode takes only --out, --passes, --quality (1-100) and --unpinned\n");
			return EXIT_FAILURE;
		}
		return runOscillationDecodeBenchmark({ .paths = parser.positionalArguments(), .outFolder = parser.value(outOption), .passes = passes,
			.quality = quality, .pinned = !parser.isSet(unpinnedOption) });
	}
	if (oscillation)
	{
		const bool otherOptions = images || viewerPreview || rawRender || parser.isSet(sizeOption) || parser.isSet(positionsOption)
			|| parser.isSet(qtSoftwareOption) || parser.isSet(timeoutOption) || parser.isSet(coldOption) || parser.isSet(threadsOption)
			|| parser.isSet(wholeOption) || parser.isSet(decodeThreadsOption) || parser.isSet(saveThumbnailsOption);
		const double seconds = parser.value(secondsOption).toDouble();
		const int quality = parser.value(qualityOption).toInt();
		const std::vector<OscillationMethod> oscillationMethods = parseNames<OscillationMethod>(
			parser.isSet(methodsOption) ? parser.value(methodsOption) : "libav,libav-hw", AllOscillationMethods, oscillationMethodName)
			.value_or(std::vector<OscillationMethod>{});
		std::vector<int> sweptQualities;
		bool qualitiesValid = quality >= 1 && quality <= 100;
		for (const QString& text : parser.value(qualitySweepOption).split(',', Qt::SkipEmptyParts))
		{
			const int swept = text.trimmed().toInt();
			qualitiesValid = qualitiesValid && swept >= 1 && swept <= 100;
			sweptQualities.push_back(swept);
		}
		if (otherOptions || !(seconds > 0) || oscillationMethods.empty() || !qualitiesValid)
		{
			fprintf(stderr, "--oscillation takes only --out, --passes, --methods (libav, libav-hw), --seconds (a positive length), "
				"--quality and --quality-sweep (1-100), --optimize, --save-frames, --hw-device and --unpinned\n");
			return EXIT_FAILURE;
		}
		if (parser.isSet(hardwareDeviceOption) && std::ranges::find(oscillationMethods, OscillationMethod::LibavHardware) == oscillationMethods.end())
		{
			fprintf(stderr, "--hw-device requires the libav-hw method\n");
			return EXIT_FAILURE;
		}
		if (!applyHardwareDevice())
			return EXIT_FAILURE;
		return runOscillationPreparationBenchmark({ .paths = parser.positionalArguments(), .outFolder = parser.value(outOption),
			.methods = oscillationMethods, .passes = passes, .seconds = seconds, .quality = quality,
			.optimizeHuffman = parser.isSet(optimizeOption), .sweptQualities = sweptQualities, .saveFrames = parser.isSet(saveFramesOption),
			.pinned = !parser.isSet(unpinnedOption) });
	}
	if (parser.isSet(secondsOption) || parser.isSet(qualityOption) || parser.isSet(optimizeOption)
		|| parser.isSet(qualitySweepOption) || parser.isSet(saveFramesOption))
	{
		fprintf(stderr, "--seconds, --optimize, --quality-sweep and --save-frames require --oscillation; --quality requires --oscillation or "
			"--oscillation-decode\n");
		return EXIT_FAILURE;
	}
	if (viewerPreview)
	{
		const bool otherOptions = images || rawRender || parser.isSet(sizeOption) || parser.isSet(methodsOption) || parser.isSet(positionsOption)
			|| parser.isSet(qtSoftwareOption) || parser.isSet(timeoutOption) || parser.isSet(threadsOption) || parser.isSet(wholeOption)
			|| parser.isSet(decodeThreadsOption) || parser.isSet(saveThumbnailsOption);
		if (otherOptions)
		{
			fprintf(stderr, "--viewer-preview takes only --out, --passes, --cold and --unpinned\n");
			return EXIT_FAILURE;
		}
		return runViewerPreviewBenchmark({ .paths = parser.positionalArguments(), .outFolder = parser.value(outOption), .passes = passes,
			.cold = parser.isSet(coldOption), .pinned = !parser.isSet(unpinnedOption) });
	}
	if (rawRender)
	{
		const bool otherOptions = images || parser.isSet(sizeOption) || parser.isSet(methodsOption) || parser.isSet(positionsOption)
			|| parser.isSet(qtSoftwareOption) || parser.isSet(timeoutOption) || parser.isSet(coldOption) || parser.isSet(threadsOption)
			|| parser.isSet(wholeOption) || parser.isSet(decodeThreadsOption) || parser.isSet(saveThumbnailsOption);
		if (otherOptions)
		{
			fprintf(stderr, "--raw-render takes only --out, --passes and --unpinned\n");
			return EXIT_FAILURE;
		}
		return runRawRenderBenchmark({ .paths = parser.positionalArguments(), .outFolder = parser.value(outOption), .passes = passes,
			.pinned = !parser.isSet(unpinnedOption) });
	}
	if (images)
	{
		const bool videoOptions = parser.isSet(methodsOption) || parser.isSet(positionsOption) || parser.isSet(qtSoftwareOption) || parser.isSet(timeoutOption);
		const int imageThreadCount = parser.isSet(threadsOption) ? parser.value(threadsOption).toInt() : 0;
		if (videoOptions || (parser.isSet(threadsOption) && imageThreadCount <= 0))
		{
			fprintf(stderr, "--images takes none of --methods, --positions, --qt-software and --timeout, and --threads takes a positive count\n");
			return EXIT_FAILURE;
		}
		if (imageThreadCount > 0 && parser.isSet(wholeOption))
		{
			fprintf(stderr, "--whole does not combine with --threads, which times the read only\n");
			return EXIT_FAILURE;
		}
		const int decodeThreadCount = parser.isSet(decodeThreadsOption) ? parser.value(decodeThreadsOption).toInt() : 0;
		if (parser.isSet(decodeThreadsOption)
			&& (decodeThreadCount <= 0 || parser.isSet(threadsOption) || parser.isSet(coldOption)))
		{
			fprintf(stderr, "--decode-threads takes a positive count, and neither --threads nor --cold\n");
			return EXIT_FAILURE;
		}
		if (parser.isSet(saveThumbnailsOption) && (parser.isSet(threadsOption) || parser.isSet(decodeThreadsOption)))
		{
			fprintf(stderr, "--save-thumbnails combines with neither --threads nor --decode-threads, which make no thumbnails\n");
			return EXIT_FAILURE;
		}
		return runImageBenchmark({ .paths = parser.positionalArguments(), .outFolder = parser.value(outOption), .size = size, .passes = passes,
			.cold = parser.isSet(coldOption), .threadCount = imageThreadCount, .decodeThreadCount = decodeThreadCount, .whole = parser.isSet(wholeOption),
			.saveThumbnails = parser.isSet(saveThumbnailsOption), .pinned = !parser.isSet(unpinnedOption) });
	}
	if (parser.isSet(wholeOption) || parser.isSet(saveThumbnailsOption) || parser.isSet(decodeThreadsOption) || parser.isSet(unpinnedOption))
	{
		fprintf(stderr, "--whole, --save-thumbnails and --decode-threads require --images; --unpinned requires --images, --viewer-preview, "
			"--raw-render, --oscillation, --oscillation-decode or --stream-info\n");
		return EXIT_FAILURE;
	}

	const auto methods = parseNames<Method>(parser.isSet(methodsOption) ? parser.value(methodsOption) : "libav,libav-hw,system", AllMethods,
		[](Method method) { return methodName(method, false); });
	const auto positions = parseNames<Position>(parser.isSet(positionsOption) ? parser.value(positionsOption) : "keyframe", AllPositions,
		positionName);
	if (!methods || !positions)
		return EXIT_FAILURE;
	if (std::ranges::find(*methods, Method::QtMultimedia) != methods->end() && std::ranges::find(*positions, Position::First) == positions->end())
	{
		fprintf(stderr, "qt grabs only the first frame: it requires --positions first\n");
		return EXIT_FAILURE;
	}
	const bool staged = std::ranges::find(*methods, Method::LibavStaged) != methods->end();
	if (parser.isSet(hardwareDeviceOption) && std::ranges::find(*methods, Method::LibavHardware) == methods->end() && !staged)
	{
		fprintf(stderr, "--hw-device requires the libav-hw or libav-staged method\n");
		return EXIT_FAILURE;
	}
	// 0: every timed pass runs its jobs one at a time, in one random order
	const int threadCount = parser.isSet(threadsOption) ? parser.value(threadsOption).toInt() : 0;
	if (parser.isSet(threadsOption) && (threadCount <= 0 || !std::ranges::all_of(*methods, isLibav)))
	{
		fprintf(stderr, "--threads takes a positive count and the libav methods only\n");
		return EXIT_FAILURE;
	}
	// libav-staged without --threads runs one grab at a time, on the dispatcher's default decoders
	const int hardwareSlots = parser.value(hardwareSlotsOption).toInt();
	if ((parser.isSet(hardwareSlotsOption) && !(staged && threadCount > 0)) || hardwareSlots <= 0)
	{
		fprintf(stderr, "--hw-slots takes a positive count and requires the libav-staged method with --threads\n");
		return EXIT_FAILURE;
	}
	// A CPU task at least: software-only bundles have nowhere else to go
	if (staged && threadCount > 0 && threadCount <= hardwareSlots)
	{
		fprintf(stderr, "libav-staged with --threads requires more threads than --hw-slots: the rest decode in software\n");
		return EXIT_FAILURE;
	}
	if (staged && threadCount > 0)
		VideoDecoding::setDispatcherLimits(hardwareSlots, threadCount - hardwareSlots);

	// Loads Qt's FFmpeg libraries, which the probe and the libav methods use: timed apart from the grabs
	QElapsedTimer libavTimer;
	libavTimer.start();
	if (const QString reason = VideoDecoding::unavailableReason(); !reason.isEmpty())
	{
		fprintf(stderr, "Qt's FFmpeg libraries: %s\n", qUtf8Printable(reason));
		return EXIT_FAILURE;
	}
	const double libavLoadingMs = static_cast<double>(libavTimer.nsecsElapsed()) / 1e6;
	if (!applyHardwareDevice())
		return EXIT_FAILURE;

	const bool cold = parser.isSet(coldOption);

	// Read once per process, at the first decode
	if (setup.qtSoftwareDecoding)
		qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", ",");

	ProgressLine progress;
	const std::vector<QString> files = collectFiles(parser.positionalArguments());
	const std::vector<QString> fileNames = distinctFileNames(files);
	QString skipped;
	QElapsedTimer probeTimer;
	probeTimer.start();
	for (size_t i = 0; i < files.size(); ++i)
	{
		progress.show(QStringLiteral("Probing %1/%2: %3").arg(i + 1).arg(files.size()).arg(fileNames[i]));
		if (auto video = probeVideo(files[i]))
		{
			setup.videos.push_back(std::move(*video));
			setup.videoNames.push_back(fileNames[i]);
		}
		else
			skipped += QStringLiteral("  %1: %2\n").arg(fileNames[i], video.error());
	}
	progress.clear();
	const double probeMs = static_cast<double>(probeTimer.nsecsElapsed()) / 1e6;
	printf("Probed %lld files: %zu videos, %.1f s, %.1f ms per file\n", static_cast<long long>(files.size()), setup.videos.size(), probeMs / 1000,
		files.empty() ? 0.0 : probeMs / static_cast<double>(files.size()));
	fflush(stdout);
	if (setup.videos.empty())
	{
		fprintf(stderr, "No videos in %s\n%s", qUtf8Printable(parser.positionalArguments().join(", ")), qUtf8Printable(skipped));
		return EXIT_FAILURE;
	}

	QDir out{ parser.value(outOption) };
	if (!out.mkpath("."))
	{
		fprintf(stderr, "Cannot create %s\n", qUtf8Printable(out.path()));
		return EXIT_FAILURE;
	}

	// A cached thumbnail would time a lookup, not an extraction
	QString cached;
	std::vector<Job> jobs;
	for (size_t video = 0; video < setup.videos.size(); ++video)
	{
		for (const Method method : *methods)
		{
			if (method != Method::System)
			{
				for (const Position position : *positions)
				{
					if (canGrab(method, position))
						jobs.push_back({ video, method, position });
				}
			}
			else if (systemThumbnailIsCached(setup.videos[video].path, size))
				cached += "  " + setup.videoNames[video] + '\n';
			else
				jobs.push_back({ video, method });
		}
	}

	std::vector<size_t> warmUps;
	if (cold)
	{
		std::ranges::stable_sort(jobs, {}, [](const Job& job) { return std::pair{ job.method, job.position }; });
		warmUps = warmUpVideos(setup);
	}

	const int pinnedProcessors = pinToPerformanceCores();

	// The player's creation loads the multimedia backend: timed apart from the grabs
	double qtPlayerCreationMs = -1;
	if (std::ranges::find(*methods, Method::QtMultimedia) != methods->end())
	{
		QElapsedTimer timer;
		timer.start();
		setup.qt.emplace();
		qtPlayerCreationMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
	}

	const unsigned seed = std::random_device{}();
	std::mt19937 random{ seed };

	const QString procedure = (cold
		? QStringLiteral("timed passes: %1, cold: per method and position %2 warm-up videos grabbed, then %3 MiB of another file read from the drive "
			"and %4; in the order given").arg(passes).arg(warmUps.size()).arg(driveCacheEvictionMiB).arg(fileCachePurgeDescription())
		: QStringLiteral("timed passes: %1, after a warm-up pass that brings what the grabs read into the file cache; seed %2").arg(passes).arg(seed))
		+ (threadCount > 0 ? QStringLiteral("; %1 threads per method and position").arg(threadCount) : QString{}) + hardwareDeviceCondition()
		+ (staged && threadCount > 0
			? QStringLiteral("; libav-staged: %1 GPU threads and %2 CPU pool tasks, reads on the I/O pool started only while fewer than %3 bundles are "
				"being read or wait for a decoder").arg(hardwareSlots).arg(threadCount - hardwareSlots).arg(threadCount)
			: QString{});
	const QString conditions = QStringLiteral("Conditions: %1; %2; %3 px; Qt %4 with FFmpeg %5, qt method: %6\n")
		.arg(buildAndPinningConditions(pinnedProcessors), procedure)
		.arg(size)
		.arg(qVersion(), VideoDecoding::ffmpegVersion(),
			setup.qtSoftwareDecoding ? QStringLiteral("software decoding only") : QStringLiteral("hardware decoding first"));
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	// Pass 0 is the warm-up pass
	const int firstPass = cold ? 1 : 0;
	std::vector<Sample> samples;
	std::vector<GroupWallTime> wallTimes;
	size_t firstPassFailures = 0;
	for (int pass = firstPass; pass <= passes; ++pass)
	{
		QElapsedTimer timer;
		timer.start();
		const QString passName = pass == 0 ? QStringLiteral("Warm-up pass") : QStringLiteral("Pass %1/%2").arg(pass).arg(passes);
		std::vector<Sample> passSamples;
		if (cold)
		{
			auto coldSamples = runColdPass(setup, jobs, pass, warmUps, threadCount, passName, progress, wallTimes);
			if (!coldSamples)
			{
				fprintf(stderr, "%s\n", qUtf8Printable(coldSamples.error()));
				return EXIT_FAILURE;
			}
			passSamples = std::move(*coldSamples);
		}
		else if (threadCount > 0 && pass > 0)
			passSamples = runParallelPass(setup, jobs, pass, random, threadCount, passName, progress, wallTimes);
		else
			passSamples = runPass(setup, jobs, pass, random, out, passName, progress);
		progress.clear();
		samples.insert(samples.end(), std::make_move_iterator(passSamples.begin()), std::make_move_iterator(passSamples.end()));
		printf("%s: %zu grabs, %.0f s\n", qUtf8Printable(passName), jobs.size(), static_cast<double>(timer.elapsed()) / 1000);
		fflush(stdout);

		// Not run again: a grab that fails can take the whole timeout, as Qt's AV1 grabs without a hardware decoder do
		if (pass == firstPass)
		{
			firstPassFailures = std::erase_if(jobs, [&](const Job& job) {
				return std::ranges::any_of(samples, [&](const Sample& sample) { return sample.job == job && !sample.error.isEmpty(); });
			});
		}
	}

	QString startup;
	for (const Sample& sample : samples)
	{
		if (sample.firstCall)
			startup += QStringLiteral("  %1: %2 ms, %3\n").arg(jobLabel(sample.job, setup)).arg(sample.ms, 0, 'f', 1).arg(setup.videoNames[sample.job.video]);
	}
	if (qtPlayerCreationMs >= 0)
		startup += QStringLiteral("  Qt player creation, before the first grab: %1 ms\n").arg(qtPlayerCreationMs, 0, 'f', 1);
	startup += QStringLiteral("  Loading Qt's FFmpeg libraries, before the probe: %1 ms\n").arg(libavLoadingMs, 0, 'f', 1);

	QString summary = conditions + '\n';
	// A cold run has no first calls among its samples: the warm-up videos make them
	summary += (cold ? "Startup:\n" : "First call of each method, startup and uncached reads included:\n") + startup;
	if (!skipped.isEmpty())
		summary += "\nSkipped, not a video:\n" + skipped;
	if (!cached.isEmpty())
		summary += "\nNot timed with the system thumbnailer, already in its cache:\n" + cached;
	const QString firstPassName = cold ? QStringLiteral("pass 1") : QStringLiteral("the warm-up pass");
	if (firstPassFailures > 0)
		summary += QStringLiteral("\nGrabs that failed in %1, not run again: %2\n").arg(firstPassName).arg(static_cast<qulonglong>(firstPassFailures));
	summary += QStringLiteral("\nmedian ms: of each pass's median over the files; * when a pass had no success. cpu ms: the median of each pass's mean process "
		"CPU time per grab, where the grabs ran one at a time; the system thumbnailer works in other processes. Failed, black (mean luma < 16) and aspect "
		"(more than 3% off the display aspect) count files, the last two from %1.\n\n").arg(firstPassName);
	summary += summaryTable(samples, setup, passes, firstPass, QStringLiteral("codec"), codecGroups);
	summary += "\nBy trait: each file counts in one resolution class, by its shorter side, and in every trait row that applies to it.\n\n";
	summary += summaryTable(samples, setup, passes, firstPass, QStringLiteral("trait"), traitGroups);
	if (!wallTimes.empty())
	{
		summary += QStringLiteral("\nThroughput, %1 threads: each method and position's wall time per pass, all its videos, and the process's CPU time; "
			"cores is the CPU time over the wall time. A cold run's pass 1 has a row of its own when grabs failed in it.\n\n").arg(threadCount);
		summary += throughputTable(wallTimes, setup);
	}

	writeTextFile(out.filePath("results.csv"), resultsCsv(samples, setup));
	writeTextFile(out.filePath("summary.txt"), summary);
	printf("\n%s", qUtf8Printable(summary));
	return EXIT_SUCCESS;
}
