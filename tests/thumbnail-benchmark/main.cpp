// Times making one video thumbnail three ways: an ffmpeg process, Qt Multimedia, and the system's thumbnailer.
// How to run it, and what to check before trusting the numbers: docs/build.md, "Thumbnail benchmark".

#include "FrameGrabbers.h"
#include "VideoProbe.h"

#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "utility/performance_cores.hpp"
#include "utility/power_throttling.hpp"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QCommandLineParser>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QLatin1StringView>
#include <QProcess>
#include <QRegularExpression>
#include <QRgb>
#include <QSize>
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <utility>
#include <vector>

namespace {

enum class Method { FfmpegSoftware, FfmpegHardware, QtMultimedia, System };
enum class Position { First, Keyframe, Exact };

constexpr Method AllMethods[]{ Method::FfmpegSoftware, Method::FfmpegHardware, Method::QtMultimedia, Method::System };
constexpr Position AllPositions[]{ Position::First, Position::Keyframe, Position::Exact };

constexpr double ExactPositionFraction = 0.1;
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
	QString error;
	QSize imageSize;
	bool aspectMatches = false;
	int meanLuma = -1;
	double frameTimeS = -1;
	QString decoder; // warm-up pass only
};

struct Setup
{
	std::vector<VideoInfo> videos;
	QString ffmpeg;
	QSize box;
	int timeoutMs = 0;
	bool qtSoftwareDecoding = false;
	std::optional<QtMultimediaGrabber> qt;
};

QString methodName(Method method, bool qtSoftwareDecoding)
{
	switch (method)
	{
	case Method::FfmpegSoftware: return QStringLiteral("ffmpeg-sw");
	case Method::FfmpegHardware: return QStringLiteral("ffmpeg-hw");
	case Method::QtMultimedia: return qtSoftwareDecoding ? QStringLiteral("qt-sw") : QStringLiteral("qt");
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
	case Position::Exact: return QStringLiteral("exact");
	}
	return {};
}

QString jobLabel(const Job& job, const Setup& setup)
{
	return methodName(job.method, setup.qtSoftwareDecoding) + '/' + (job.method == Method::System ? QStringLiteral("own") : positionName(job.position));
}

FrameRequest frameRequest(const VideoInfo& video, Position position)
{
	const double exactS = video.durationS * ExactPositionFraction;
	switch (position)
	{
	case Position::First:
		return {};
	case Position::Exact:
		return { exactS, false };
	case Position::Keyframe:
	{
		assert_and_return_r(!video.keyframesS.empty(), {});
		// The last keyframe at or before the exact position, else the first; 1 ms into it, clear of the timestamp's rounding
		const auto after = std::ranges::upper_bound(video.keyframesS, exactS);
		const double keyframeS = after == video.keyframesS.begin() ? video.keyframesS.front() : *std::prev(after);
		return { std::max(keyframeS, 0.0) + 0.001, true };
	}
	}
	return {};
}

Grab runJob(Setup& setup, const Job& job, bool collectLog)
{
	const VideoInfo& video = setup.videos[job.video];
	switch (job.method)
	{
	case Method::FfmpegSoftware:
	case Method::FfmpegHardware:
		return grabWithFfmpeg(setup.ffmpeg, job.method == Method::FfmpegHardware, video, frameRequest(video, job.position), setup.box, setup.timeoutMs,
			collectLog);
	case Method::QtMultimedia:
		return setup.qt->grab(video, frameRequest(video, job.position), setup.timeoutMs, collectLog);
	case Method::System:
		return grabWithSystemThumbnailer(video.path, std::max(setup.box.width(), setup.box.height()));
	}
	return {};
}

// What the log shows of the decoder: ffmpeg's "[dec:<name>" prefix and its hwaccel line, the Qt backend's "found decoder <name>"
QString decoderFromLog(Method method, const QString& log)
{
	if (method == Method::FfmpegSoftware || method == Method::FfmpegHardware)
	{
		static const QRegularExpression decoderPattern{ R"(\[dec:([\w-]+))" };
		static const QRegularExpression hwaccelPattern{ R"(hwaccel type (\w+))", QRegularExpression::CaseInsensitiveOption };
		QString decoder = decoderPattern.match(log).captured(1);
		if (const QRegularExpressionMatch hwaccel = hwaccelPattern.match(log); hwaccel.hasMatch())
			decoder += " + " + hwaccel.captured(1);
		return decoder;
	}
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

Sample makeSample(int pass, const Job& job, const Grab& grab, const VideoInfo& video)
{
	Sample sample{ .pass = pass, .job = job, .ms = grab.ms, .error = grab.error, .frameTimeS = grab.frameTimeS };
	if (!grab.image.isNull())
	{
		sample.imageSize = grab.image.size();
		sample.aspectMatches = aspectMatches(grab.image.size(), video.displaySize);
		sample.meanLuma = meanLuma(grab.image);
	}
	return sample;
}

void readIntoFileCache(const std::vector<VideoInfo>& videos)
{
	std::vector<char> buffer(4 << 20);
	for (const VideoInfo& video : videos)
	{
		QFile file{ video.path };
		if (file.open(QIODevice::ReadOnly))
		{
			while (file.read(buffer.data(), static_cast<qint64>(buffer.size())) > 0) {}
		}
	}
}

void writeTextFile(const QString& path, const QString& text)
{
	QFile file{ path };
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		file.write(text.toUtf8());
}

// The warm-up pass runs every job once untimed, collecting each method's log and saving each image to look at
std::vector<Sample> runPass(Setup& setup, std::vector<Job> jobs, int pass, std::mt19937& random, const QDir& out)
{
	std::ranges::shuffle(jobs, random);
	const bool warmUp = pass == 0;
	std::set<Method> methodsCalled;

	std::vector<Sample> samples;
	samples.reserve(jobs.size());
	for (const Job& job : jobs)
	{
		const VideoInfo& video = setup.videos[job.video];
		const Grab grab = runJob(setup, job, warmUp);
		Sample& sample = samples.emplace_back(makeSample(pass, job, grab, video));
		if (!warmUp)
			continue;

		sample.firstCall = methodsCalled.insert(job.method).second;
		sample.decoder = decoderFromLog(job.method, grab.log);
		const QString folder = jobLabel(job, setup).replace('/', '-');
		const QString fileName = QFileInfo{ video.path }.fileName();
		if (!grab.image.isNull() && out.mkpath("images/" + folder))
			grab.image.save(out.filePath("images/" + folder + '/' + fileName + ".png"));
		if (!grab.log.isEmpty() && out.mkpath("logs/" + folder))
			writeTextFile(out.filePath("logs/" + folder + '/' + fileName + ".txt"), grab.log);
	}
	return samples;
}

QString csvField(QString value)
{
	if (!value.contains(',') && !value.contains('"') && !value.contains('\n'))
		return value;
	return '"' + value.replace('"', QLatin1StringView{ "\"\"" }) + '"';
}

QString resultsCsv(const std::vector<Sample>& samples, const Setup& setup)
{
	QString csv = "pass,file,codec,display,method,position,first_call,ms,error,width,height,aspect_ok,mean_luma,frame_time_s,decoder\n";
	for (const Sample& sample : samples)
	{
		const VideoInfo& video = setup.videos[sample.job.video];
		const QStringList fields{
			QString::number(sample.pass),
			csvField(QFileInfo{ video.path }.fileName()),
			video.codec,
			QStringLiteral("%1x%2").arg(video.displaySize.width()).arg(video.displaySize.height()),
			methodName(sample.job.method, setup.qtSoftwareDecoding),
			sample.job.method == Method::System ? QStringLiteral("own") : positionName(sample.job.position),
			sample.firstCall ? QStringLiteral("1") : QStringLiteral("0"),
			QString::number(sample.ms, 'f', 2),
			csvField(sample.error),
			QString::number(sample.imageSize.width()),
			QString::number(sample.imageSize.height()),
			sample.aspectMatches ? QStringLiteral("1") : QStringLiteral("0"),
			QString::number(sample.meanLuma),
			QString::number(sample.frameTimeS, 'f', 3),
			csvField(sample.decoder),
		};
		csv += fields.join(',') + '\n';
	}
	return csv;
}

double median(std::vector<double> values)
{
	std::ranges::sort(values);
	const size_t middle = values.size() / 2;
	return values.size() % 2 ? values[middle] : (values[middle - 1] + values[middle]) / 2;
}

// Per job label and codec, then for all codecs together: the median over passes of each pass's median over files, and the
// range of the pass medians. Failures, black frames and aspect mismatches count files.
QString summaryTable(const std::vector<Sample>& samples, const Setup& setup, int passes)
{
	struct Group
	{
		std::map<int, std::vector<double>> msByPass;
		std::set<size_t> videos, failed, black, wrongAspect;
	};
	std::map<std::pair<QString, QString>, Group> groups;
	for (const Sample& sample : samples)
	{
		const QString label = jobLabel(sample.job, setup);
		for (const QString& codec : { setup.videos[sample.job.video].codec, QStringLiteral("(all)") })
		{
			Group& group = groups[{ label, codec }];
			group.videos.insert(sample.job.video);
			if (!sample.error.isEmpty())
				group.failed.insert(sample.job.video);
			else if (sample.pass > 0)
				group.msByPass[sample.pass].push_back(sample.ms);
			if (sample.pass == 0 && sample.error.isEmpty())
			{
				if (sample.meanLuma < BlackMeanLuma)
					group.black.insert(sample.job.video);
				if (!sample.aspectMatches)
					group.wrongAspect.insert(sample.job.video);
			}
		}
	}

	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8\n")
		.arg("method/position", -18).arg("codec", -16).arg("files", 5).arg("median ms", 10).arg("pass range", 16)
		.arg("failed", 6).arg("black", 5).arg("aspect", 6);
	QString previousLabel;
	for (const auto& [key, group] : groups)
	{
		std::vector<double> passMedians;
		for (const auto& [pass, ms] : group.msByPass)
			passMedians.push_back(median(ms));

		const bool complete = static_cast<int>(passMedians.size()) == passes;
		const QString medianText = passMedians.empty() ? QStringLiteral("-") : QString::number(median(passMedians), 'f', 1) + (complete ? "" : "*");
		const QString rangeText = passMedians.empty() ? QStringLiteral("-")
			: QStringLiteral("%1-%2").arg(*std::ranges::min_element(passMedians), 0, 'f', 1).arg(*std::ranges::max_element(passMedians), 0, 'f', 1);
		if (!previousLabel.isEmpty() && key.first != previousLabel)
			table += '\n';
		previousLabel = key.first;
		table += QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8\n")
			.arg(key.first, -18).arg(key.second, -16).arg(static_cast<qulonglong>(group.videos.size()), 5).arg(medianText, 10).arg(rangeText, 16)
			.arg(static_cast<qulonglong>(group.failed.size()), 6).arg(static_cast<qulonglong>(group.black.size()), 5)
			.arg(static_cast<qulonglong>(group.wrongAspect.size()), 6);
	}
	return table;
}

// "ffmpeg version n9.1 Copyright (c) ..." -> "ffmpeg version n9.1"
QString ffmpegVersionLine(const QByteArray& versionOutput)
{
	return QString::fromUtf8(versionOutput).section('\n', 0, 0).section(QLatin1StringView{ " Copyright" }, 0, 0).trimmed();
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

int main(int argc, char* argv[])
{
	disablePowerThrottling();
	QGuiApplication app{ argc, argv };

	QCommandLineParser parser;
	parser.setApplicationDescription("Times making one video thumbnail with ffmpeg, Qt Multimedia and the system's thumbnailer. See docs/build.md, \"Thumbnail benchmark\".");
	parser.addHelpOption();
	parser.addPositionalArgument("videos", "The folder of videos; files ffprobe finds no video in are skipped.");
	const QCommandLineOption outOption{ "out", "The folder for results.csv, summary.txt, and the warm-up pass's images and logs.", "folder" };
	const QCommandLineOption ffmpegOption{ "ffmpeg", "The ffmpeg executable.", "file" };
	const QCommandLineOption ffprobeOption{ "ffprobe", "The ffprobe executable; by default the one beside ffmpeg.", "file" };
	const QCommandLineOption sizeOption{ "size", "The thumbnail's longer side, in pixels.", "pixels", "256" };
	const QCommandLineOption passesOption{ "passes", "Timed passes after the warm-up pass; each runs every job once, in a new random order.", "count", "3" };
	const QCommandLineOption methodsOption{ "methods", "Comma-separated, of ffmpeg-sw, ffmpeg-hw, qt and system; all by default.", "names" };
	const QCommandLineOption positionsOption{ "positions",
		"Comma-separated, of first, keyframe (the last one at or before 10%) and exact (the frame at 10%); all by default. The system thumbnailer picks its own.", "names" };
	const QCommandLineOption qtSoftwareOption{ "qt-software", "Qt Multimedia decodes in software only, its method named qt-sw." };
	const QCommandLineOption timeoutOption{ "timeout", "Seconds one grab may take before it fails.", "seconds", "60" };
	parser.addOptions({ outOption, ffmpegOption, ffprobeOption, sizeOption, passesOption, methodsOption, positionsOption, qtSoftwareOption, timeoutOption });
	parser.process(app);

	if (parser.positionalArguments().size() != 1 || !parser.isSet(outOption) || !parser.isSet(ffmpegOption))
		parser.showHelp(EXIT_FAILURE);

	Setup setup;
	setup.ffmpeg = parser.value(ffmpegOption);
	const int size = parser.value(sizeOption).toInt();
	const int passes = parser.value(passesOption).toInt();
	setup.box = { size, size };
	setup.timeoutMs = parser.value(timeoutOption).toInt() * 1000;
	setup.qtSoftwareDecoding = parser.isSet(qtSoftwareOption);
	if (size <= 0 || passes <= 0 || setup.timeoutMs <= 0)
		parser.showHelp(EXIT_FAILURE);

	const auto methods = parseNames<Method>(parser.isSet(methodsOption) ? parser.value(methodsOption) : "ffmpeg-sw,ffmpeg-hw,qt,system", AllMethods,
		[](Method method) { return methodName(method, false); });
	const auto positions = parseNames<Position>(parser.isSet(positionsOption) ? parser.value(positionsOption) : "first,keyframe,exact", AllPositions,
		positionName);
	if (!methods || !positions)
		return EXIT_FAILURE;

	// Read once per process, at the first decode
	if (setup.qtSoftwareDecoding)
		qputenv("QT_FFMPEG_DECODING_HW_DEVICE_TYPES", ",");

	QProcess ffmpegVersion;
	ffmpegVersion.start(setup.ffmpeg, { "-hide_banner", "-version" });
	if (!ffmpegVersion.waitForFinished() || ffmpegVersion.exitCode() != 0)
	{
		fprintf(stderr, "ffmpeg did not run: %s\n", qUtf8Printable(setup.ffmpeg));
		return EXIT_FAILURE;
	}

	const QString ffprobe = parser.isSet(ffprobeOption) ? parser.value(ffprobeOption)
		: QFileInfo{ setup.ffmpeg }.dir().filePath(QStringLiteral("ffprobe") + (QFileInfo{ setup.ffmpeg }.suffix().isEmpty() ? "" : ".exe"));

	const QDir videoFolder{ parser.positionalArguments().front() };
	QString skipped;
	for (const QFileInfo& file : videoFolder.entryInfoList(QDir::Files, QDir::Name))
	{
		if (auto video = probeVideo(ffprobe, file.absoluteFilePath()))
			setup.videos.push_back(std::move(*video));
		else
			skipped += QStringLiteral("  %1: %2\n").arg(file.fileName(), video.error());
	}
	if (setup.videos.empty())
	{
		fprintf(stderr, "No videos in %s\n%s", qUtf8Printable(videoFolder.path()), qUtf8Printable(skipped));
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
	QString withoutKeyframes;
	std::vector<Job> jobs;
	for (size_t video = 0; video < setup.videos.size(); ++video)
	{
		const bool hasKeyframes = !setup.videos[video].keyframesS.empty();
		if (!hasKeyframes && std::ranges::find(*positions, Position::Keyframe) != positions->end())
			withoutKeyframes += "  " + QFileInfo{ setup.videos[video].path }.fileName() + '\n';

		for (const Method method : *methods)
		{
			if (method != Method::System)
			{
				for (const Position position : *positions)
				{
					if (position != Position::Keyframe || hasKeyframes)
						jobs.push_back({ video, method, position });
				}
			}
			else if (systemThumbnailIsCached(setup.videos[video].path, size))
				cached += "  " + QFileInfo{ setup.videos[video].path }.fileName() + '\n';
			else
				jobs.push_back({ video, method });
		}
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
	const QString conditions = QStringLiteral("Conditions: %1; %2%3; timed passes: %4, after a warm-up pass, files read into the cache first; %5 px; seed %6; %7; Qt %8, %9\n")
		.arg(build, throttling,
			pinnedProcessors > 0 ? QStringLiteral("pinned to %1 performance-core logical processors").arg(pinnedProcessors) : QStringLiteral("not pinned"))
		.arg(passes).arg(size).arg(seed)
		.arg(ffmpegVersionLine(ffmpegVersion.readAllStandardOutput()), qVersion(),
			setup.qtSoftwareDecoding ? QStringLiteral("software decoding only") : QStringLiteral("hardware decoding first"));
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	readIntoFileCache(setup.videos);

	std::vector<Sample> samples;
	size_t warmUpFailures = 0;
	for (int pass = 0; pass <= passes; ++pass)
	{
		QElapsedTimer timer;
		timer.start();
		std::vector<Sample> passSamples = runPass(setup, jobs, pass, random, out);
		samples.insert(samples.end(), std::make_move_iterator(passSamples.begin()), std::make_move_iterator(passSamples.end()));
		printf("%s: %zu grabs, %.0f s\n", pass == 0 ? "Warm-up pass" : qUtf8Printable(QStringLiteral("Pass %1/%2").arg(pass).arg(passes)), jobs.size(),
			static_cast<double>(timer.elapsed()) / 1000);
		fflush(stdout);

		// Not timed: a grab that fails can take the whole timeout, as Qt's AV1 grabs without a hardware decoder do
		if (pass == 0)
		{
			warmUpFailures = std::erase_if(jobs, [&](const Job& job) {
				return std::ranges::any_of(samples, [&](const Sample& sample) { return sample.job == job && !sample.error.isEmpty(); });
			});
		}
	}

	QString summary = conditions + '\n';
	summary += "First call of each method, startup included:\n";
	for (const Sample& sample : samples)
	{
		if (sample.firstCall)
			summary += QStringLiteral("  %1: %2 ms, %3\n").arg(jobLabel(sample.job, setup)).arg(sample.ms, 0, 'f', 1).arg(QFileInfo{ setup.videos[sample.job.video].path }.fileName());
	}
	if (qtPlayerCreationMs >= 0)
		summary += QStringLiteral("  Qt player creation, before the first grab: %1 ms\n").arg(qtPlayerCreationMs, 0, 'f', 1);
	if (!skipped.isEmpty())
		summary += "\nSkipped, not a video:\n" + skipped;
	if (!withoutKeyframes.isEmpty())
		summary += "\nNo keyframe position, ffprobe found no keyframe with a timestamp:\n" + withoutKeyframes;
	if (!cached.isEmpty())
		summary += "\nNot timed with the system thumbnailer, already in its cache:\n" + cached;
	if (warmUpFailures > 0)
		summary += QStringLiteral("\nGrabs that failed in the warm-up pass, not run again: %1\n").arg(static_cast<qulonglong>(warmUpFailures));
	summary += "\nmedian ms: of each pass's median over the files; * when a pass had no success. Failed, black (mean luma < 16) and aspect "
		"(more than 3% off the display aspect) count files, the last two from the warm-up pass.\n\n";
	summary += summaryTable(samples, setup, passes);

	writeTextFile(out.filePath("results.csv"), resultsCsv(samples, setup));
	writeTextFile(out.filePath("summary.txt"), summary);
	printf("\n%s", qUtf8Printable(summary));
	return EXIT_SUCCESS;
}
