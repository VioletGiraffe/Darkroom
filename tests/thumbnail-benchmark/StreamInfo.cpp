#include "StreamInfo.h"
#include "BenchmarkCommon.h"
#include "VideoDecoding/LibavLibraries.h"
#include "VideoDecoding/VideoDecoding.h"

#include "utility/performance_cores.hpp"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLatin1StringView>
#include <QScopeGuard>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <initializer_list>
#include <map>
#include <random>
#include <vector>

namespace {

// As VideoDecoding's openVideo encodes it: FFmpeg's file protocol takes UTF-8 on Windows and the native encoding elsewhere
QByteArray encodedPath(const QString& path)
{
#ifdef Q_OS_WIN
	return path.toUtf8();
#else
	return QFile::encodeName(path);
#endif
}

QString libavError(const LibavLibraries& av, const char* step, int error)
{
	char text[AV_ERROR_MAX_STRING_SIZE]{};
	av.av_strerror(error, text, sizeof text);
	return QStringLiteral("%1: %2").arg(QLatin1StringView{ step }, QString::fromUtf8(text));
}

// The values VideoDecoding reads from an opened file, of the video stream it picks.
// Every video field of AVCodecParameters counts: FrameReader::open hands them all to the decoder (avcodec_parameters_to_context).
struct StreamValues
{
	int streamIndex = -1; // negative: no video stream
	AVCodecID codec = AV_CODEC_ID_NONE;
	uint32_t codecTag = 0;
	int profile = 0;
	int level = 0;
	int pixelFormat = 0;
	int width = 0;
	int height = 0;
	AVFieldOrder fieldOrder = AV_FIELD_UNKNOWN;
	int64_t bitRate = 0;
	int bitsPerCodedSample = 0;
	int bitsPerRawSample = 0;
	int videoDelay = 0;
	int colorRange = 0;
	int colorPrimaries = 0;
	int colorTransfer = 0;
	int colorSpace = 0;
	int chromaLocation = 0;
	int alphaMode = 0;
	AVRational codecFrameRate{};
	AVRational codecSampleAspect{};
	QByteArray extradata;
	QByteArray displayMatrix;
	QByteArray codedSideData; // every entry's type, then its bytes; the display matrix among them
	AVRational sampleAspect{}; // av_guess_sample_aspect_ratio's: the stream's, else the codec's
	AVRational timeBase{};
	int64_t startTime = 0;
	int64_t streamDuration = 0;
	int64_t formatDuration = 0;
	AVRational averageFrameRate{};
	AVRational realFrameRate{};
};

StreamValues readStreamValues(const LibavLibraries& av, AVFormatContext* format)
{
	StreamValues values{ .formatDuration = format->duration };
	// As openVideo picks it: given somewhere to put the decoder, FFmpeg skips streams that no decoder decodes
	const AVCodec* decoder = nullptr;
	values.streamIndex = av.av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
	if (values.streamIndex < 0)
		return values;

	AVStream& stream = *format->streams[values.streamIndex];
	const AVCodecParameters& parameters = *stream.codecpar;
	values.codec = parameters.codec_id;
	values.codecTag = parameters.codec_tag;
	values.profile = parameters.profile;
	values.level = parameters.level;
	values.pixelFormat = parameters.format;
	values.width = parameters.width;
	values.height = parameters.height;
	values.fieldOrder = parameters.field_order;
	values.bitRate = parameters.bit_rate;
	values.bitsPerCodedSample = parameters.bits_per_coded_sample;
	values.bitsPerRawSample = parameters.bits_per_raw_sample;
	values.videoDelay = parameters.video_delay;
	values.colorRange = parameters.color_range;
	values.colorPrimaries = parameters.color_primaries;
	values.colorTransfer = parameters.color_trc;
	values.colorSpace = parameters.color_space;
	values.chromaLocation = parameters.chroma_location;
	values.alphaMode = parameters.alpha_mode;
	values.codecFrameRate = parameters.framerate;
	values.codecSampleAspect = parameters.sample_aspect_ratio;
	values.extradata = QByteArray{ reinterpret_cast<const char*>(parameters.extradata), parameters.extradata_size };
	if (const AVPacketSideData* matrix = av.av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX))
		values.displayMatrix = QByteArray{ reinterpret_cast<const char*>(matrix->data), static_cast<qsizetype>(matrix->size) };
	for (int i = 0; i < parameters.nb_coded_side_data; ++i)
	{
		const AVPacketSideData& entry = parameters.coded_side_data[i];
		values.codedSideData += QByteArray::number(entry.type) + ':' + QByteArray{ reinterpret_cast<const char*>(entry.data), static_cast<qsizetype>(entry.size) };
	}
	values.sampleAspect = av.av_guess_sample_aspect_ratio(format, &stream, nullptr);
	values.timeBase = stream.time_base;
	values.startTime = stream.start_time;
	values.streamDuration = stream.duration;
	values.averageFrameRate = stream.avg_frame_rate;
	values.realFrameRate = stream.r_frame_rate;
	return values;
}

// Equal as numbers: 1/25 and 2/50 are the same rate; a zero denominator (unknown) equals only itself
bool sameRational(AVRational a, AVRational b)
{
	if (a.den == 0 || b.den == 0)
		return a.num == b.num && a.den == b.den;
	return static_cast<int64_t>(a.num) * b.den == static_cast<int64_t>(b.num) * a.den;
}

// FFmpeg's names of the values that differ
QStringList changedValues(const StreamValues& header, const StreamValues& probed)
{
	if (header.streamIndex < 0)
		return { QStringLiteral("no video stream before") };
	QStringList changed;
	const auto check = [&changed](const char* name, bool same) {
		if (!same)
			changed.push_back(QLatin1StringView{ name });
	};
	check("stream_index", header.streamIndex == probed.streamIndex);
	check("codec_id", header.codec == probed.codec);
	check("codec_tag", header.codecTag == probed.codecTag);
	check("profile", header.profile == probed.profile);
	check("level", header.level == probed.level);
	check("format", header.pixelFormat == probed.pixelFormat);
	check("width", header.width == probed.width);
	check("height", header.height == probed.height);
	check("field_order", header.fieldOrder == probed.fieldOrder);
	check("bit_rate", header.bitRate == probed.bitRate);
	check("bits_per_coded_sample", header.bitsPerCodedSample == probed.bitsPerCodedSample);
	check("bits_per_raw_sample", header.bitsPerRawSample == probed.bitsPerRawSample);
	check("video_delay", header.videoDelay == probed.videoDelay);
	check("color_range", header.colorRange == probed.colorRange);
	check("color_primaries", header.colorPrimaries == probed.colorPrimaries);
	check("color_trc", header.colorTransfer == probed.colorTransfer);
	check("color_space", header.colorSpace == probed.colorSpace);
	check("chroma_location", header.chromaLocation == probed.chromaLocation);
	check("alpha_mode", header.alphaMode == probed.alphaMode);
	check("framerate", sameRational(header.codecFrameRate, probed.codecFrameRate));
	check("codecpar.sample_aspect_ratio", sameRational(header.codecSampleAspect, probed.codecSampleAspect));
	check("extradata", header.extradata == probed.extradata);
	check("displaymatrix", header.displayMatrix == probed.displayMatrix);
	check("coded_side_data", header.codedSideData == probed.codedSideData);
	check("av_guess_sample_aspect_ratio", sameRational(header.sampleAspect, probed.sampleAspect));
	check("time_base", sameRational(header.timeBase, probed.timeBase));
	check("start_time", header.startTime == probed.startTime);
	check("stream.duration", header.streamDuration == probed.streamDuration);
	check("duration", header.formatDuration == probed.formatDuration);
	check("avg_frame_rate", sameRational(header.averageFrameRate, probed.averageFrameRate));
	check("r_frame_rate", sameRational(header.realFrameRate, probed.realFrameRate));
	return changed;
}

void applyLimits(AVFormatContext& format, const StreamInfoLimits& limits)
{
	if (limits.maxAnalyzeDurationUs >= 0)
		format.max_analyze_duration = limits.maxAnalyzeDurationUs;
	if (limits.fpsProbeFrames >= 0)
		format.fps_probe_size = limits.fpsProbeFrames;
	if (limits.probeBytes >= 0)
		format.probesize = limits.probeBytes;
}

QString limitsText(const StreamInfoLimits& limits)
{
	QStringList parts;
	if (limits.maxAnalyzeDurationUs >= 0)
		parts.push_back(QStringLiteral("max_analyze_duration %1 ms").arg(limits.maxAnalyzeDurationUs / 1000));
	if (limits.fpsProbeFrames >= 0)
		parts.push_back(QStringLiteral("fps_probe_size %1").arg(limits.fpsProbeFrames));
	if (limits.probeBytes >= 0)
		parts.push_back(QStringLiteral("probesize %1").arg(limits.probeBytes));
	return parts.join(QStringLiteral(", "));
}

struct VideoFile
{
	QString path;
	QString name;      // distinctFileNames
	QString container; // the demuxer's first name
	QString codec;
	QStringList changedValues;      // by avformat_find_stream_info
	QStringList limitedDifferences; // under the limits, against the call without them; or the step that failed. Empty without limits.
};

// The values that differ between avformat_find_stream_info without and with the limits, by FFmpeg's names; or the step that failed
QStringList limitedDifferences(const LibavLibraries& av, const QByteArray& encodedPath, const StreamInfoLimits& limits, const StreamValues& unlimited)
{
	AVFormatContext* format = nullptr;
	if (const int error = av.avformat_open_input(&format, encodedPath.constData(), nullptr, nullptr); error < 0)
		return { libavError(av, "open", error) };
	const auto closeFile = qScopeGuard([&] { av.avformat_close_input(&format); });
	applyLimits(*format, limits);
	if (const int error = av.avformat_find_stream_info(format, nullptr); error < 0)
		return { libavError(av, "limited stream info", error) };
	return changedValues(unlimited, readStreamValues(av, format));
}

// The untimed pass: compares the values before and after avformat_find_stream_info, and under the limits when given; also brings what is read into
// the file cache and loads the code
std::expected<VideoFile, QString> probeFile(const LibavLibraries& av, const QString& path, const std::optional<StreamInfoLimits>& limits)
{
	const QByteArray encoded = encodedPath(path);
	AVFormatContext* format = nullptr;
	if (const int error = av.avformat_open_input(&format, encoded.constData(), nullptr, nullptr); error < 0)
		return std::unexpected(libavError(av, "open", error));
	const auto closeFile = qScopeGuard([&] { av.avformat_close_input(&format); });

	const StreamValues header = readStreamValues(av, format);
	if (const int error = av.avformat_find_stream_info(format, nullptr); error < 0)
		return std::unexpected(libavError(av, "stream info", error));
	const StreamValues probed = readStreamValues(av, format);
	if (probed.streamIndex < 0)
		return std::unexpected(libavError(av, "video stream", probed.streamIndex));
	return VideoFile{ .path = path, .container = QString::fromLatin1(format->iformat->name).section(',', 0, 0),
		.codec = QString::fromLatin1(av.avcodec_get_name(probed.codec)), .changedValues = changedValues(header, probed),
		.limitedDifferences = limits ? limitedDifferences(av, encoded, *limits, probed) : QStringList{} };
}

struct TimedSteps
{
	double openMs = -1;
	double streamInfoMs = -1;
	QString error;
};

// avformat_open_input and avformat_find_stream_info, under the limits when given; the close is outside the clock
TimedSteps timeSteps(const LibavLibraries& av, const QByteArray& encodedPath, const StreamInfoLimits* limits)
{
	AVFormatContext* format = nullptr;
	int error = 0;
	const double openMs = timedMs([&] { error = av.avformat_open_input(&format, encodedPath.constData(), nullptr, nullptr); });
	if (error < 0)
		return { .error = libavError(av, "open", error) };
	const auto closeFile = qScopeGuard([&] { av.avformat_close_input(&format); });

	if (limits)
		applyLimits(*format, *limits);
	const double streamInfoMs = timedMs([&] { error = av.avformat_find_stream_info(format, nullptr); });
	if (error < 0)
		return { .error = libavError(av, limits ? "limited stream info" : "stream info", error) };
	return { .openMs = openMs, .streamInfoMs = streamInfoMs };
}

struct Sample
{
	int pass = 0;
	size_t file = 0;
	double openMs = -1;
	double streamInfoMs = -1;
	double limitedStreamInfoMs = -1; // negative without limits
	QString error;
};

// Without limits and, when given, with them: the two in a random order
Sample timeFile(const LibavLibraries& av, const VideoFile& file, size_t index, int pass, const std::optional<StreamInfoLimits>& limits,
	std::mt19937& random)
{
	const QByteArray encoded = encodedPath(file.path);
	const bool limitedFirst = limits && std::bernoulli_distribution{}(random);
	TimedSteps limited;
	if (limitedFirst)
		limited = timeSteps(av, encoded, &*limits);
	const TimedSteps unlimited = timeSteps(av, encoded, nullptr);
	if (limits && !limitedFirst)
		limited = timeSteps(av, encoded, &*limits);
	return { .pass = pass, .file = index, .openMs = unlimited.openMs, .streamInfoMs = unlimited.streamInfoMs,
		.limitedStreamInfoMs = limited.streamInfoMs, .error = unlimited.error.isEmpty() ? limited.error : unlimited.error };
}

struct Timings
{
	std::vector<double> open, streamInfo, limitedStreamInfo;
	size_t failed = 0;
};

std::vector<Timings> timingsPerFile(const std::vector<Sample>& samples, size_t fileCount)
{
	std::vector<Timings> perFile(fileCount);
	for (const Sample& sample : samples)
	{
		Timings& timings = perFile[sample.file];
		if (!sample.error.isEmpty())
		{
			++timings.failed;
			continue;
		}
		timings.open.push_back(sample.openMs);
		timings.streamInfo.push_back(sample.streamInfoMs);
		if (sample.limitedStreamInfoMs >= 0)
			timings.limitedStreamInfo.push_back(sample.limitedStreamInfoMs);
	}
	return perFile;
}

// The pass range, in % of the median
QString spread(const std::vector<double>& values)
{
	const double percent = (*std::ranges::max_element(values) - *std::ranges::min_element(values)) / median(values) * 100;
	return QString::number(percent, 'f', 0) + '%';
}

// With limits, the limited timing's columns and its differences in place of the changed values
QString fileTable(const std::vector<Timings>& perFile, const std::vector<VideoFile>& files, bool limited)
{
	constexpr int NameWidth = 34;
	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 ").arg("file", -NameWidth).arg("container", -10).arg("codec", -10).arg("open", 7)
		.arg("info", 7).arg("info%", 6).arg("spr:op", 6).arg("spr:in", 6);
	table += limited ? QStringLiteral("%1 %2 %3 %4\n").arg("limited", 7).arg("spr:lm", 6).arg("failed", 6).arg("limited differs")
					 : QStringLiteral("%1 %2\n").arg("failed", 6).arg("changed");
	for (size_t i = 0; i < files.size(); ++i)
	{
		const VideoFile& file = files[i];
		const Timings& timings = perFile[i];
		// The name stays out of the arg() chain: each arg() also replaces markers such as "%5" in the text already inserted
		table += file.name.left(NameWidth).leftJustified(NameWidth) + ' ';
		const QString traits = QStringLiteral("%1 %2 ").arg(file.container, -10).arg(file.codec, -10);
		if (timings.open.empty())
		{
			table += traits + QStringLiteral("every pass failed\n");
			continue;
		}
		const double openMs = median(timings.open);
		const double streamInfoMs = median(timings.streamInfo);
		table += traits + QStringLiteral("%1 %2 %3 %4 %5 ").arg(openMs, 7, 'f', 2).arg(streamInfoMs, 7, 'f', 2)
			.arg(QString::number(streamInfoMs / (openMs + streamInfoMs) * 100, 'f', 0) + '%', 6).arg(spread(timings.open), 6)
			.arg(spread(timings.streamInfo), 6);
		if (limited)
			table += QStringLiteral("%1 %2 ").arg(median(timings.limitedStreamInfo), 7, 'f', 2).arg(spread(timings.limitedStreamInfo), 6);
		const QStringList& listed = limited ? file.limitedDifferences : file.changedValues;
		table += QStringLiteral("%1 ").arg(static_cast<qulonglong>(timings.failed), 6)
			+ (listed.empty() ? QStringLiteral("-") : listed.join(QStringLiteral(", "))) + '\n';
	}
	return table;
}

// Per container and over all files: means over the files of their medians. Files whose every pass failed are left out.
// With limits, also the limited timing and the files where it matches the call without limits.
QString containerTable(const std::vector<Timings>& perFile, const std::vector<VideoFile>& files, bool limited)
{
	struct Group
	{
		size_t files = 0;
		size_t unchanged = 0;
		size_t limitedMatches = 0;
		double openMs = 0;
		double streamInfoMs = 0;
		double unchangedStreamInfoMs = 0;
		double limitedStreamInfoMs = 0;
	};
	std::map<QString, Group> groups;
	Group all;
	for (size_t i = 0; i < files.size(); ++i)
	{
		if (perFile[i].open.empty())
			continue;
		const double openMs = median(perFile[i].open);
		const double streamInfoMs = median(perFile[i].streamInfo);
		const bool unchanged = files[i].changedValues.empty();
		for (Group* group : { &groups[files[i].container], &all })
		{
			++group->files;
			group->openMs += openMs;
			group->streamInfoMs += streamInfoMs;
			if (unchanged)
			{
				++group->unchanged;
				group->unchangedStreamInfoMs += streamInfoMs;
			}
			if (limited)
			{
				group->limitedStreamInfoMs += median(perFile[i].limitedStreamInfo);
				if (files[i].limitedDifferences.empty())
					++group->limitedMatches;
			}
		}
	}

	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6").arg("container", -12).arg("files", 5).arg("same", 5).arg("open", 7).arg("info", 7).arg("info:same", 9);
	table += limited ? QStringLiteral(" %1 %2\n").arg("limited", 7).arg("match", 5) : QStringLiteral("\n");
	const auto addRow = [&table, limited](const QString& name, const Group& group) {
		const QString unchangedStreamInfo = group.unchanged == 0 ? QStringLiteral("-")
			: QString::number(group.unchangedStreamInfoMs / static_cast<double>(group.unchanged), 'f', 2);
		const auto fileCount = static_cast<double>(group.files);
		table += QStringLiteral("%1 %2 %3 %4 %5 %6").arg(name, -12).arg(static_cast<qulonglong>(group.files), 5)
			.arg(static_cast<qulonglong>(group.unchanged), 5).arg(group.openMs / fileCount, 7, 'f', 2).arg(group.streamInfoMs / fileCount, 7, 'f', 2)
			.arg(unchangedStreamInfo, 9);
		table += limited ? QStringLiteral(" %1 %2\n").arg(group.limitedStreamInfoMs / fileCount, 7, 'f', 2).arg(static_cast<qulonglong>(group.limitedMatches), 5)
						 : QStringLiteral("\n");
	};
	for (const auto& [container, group] : groups)
		addRow(container, group);
	if (all.files > 0)
		addRow(QStringLiteral("(all)"), all);
	return table;
}

QString resultsCsv(const std::vector<Sample>& samples, const std::vector<VideoFile>& files)
{
	QString csv = "pass,file,container,codec,open_ms,stream_info_ms,limited_stream_info_ms,changed,limited_differs,error\n";
	for (const Sample& sample : samples)
	{
		const VideoFile& file = files[sample.file];
		const QStringList fields{
			QString::number(sample.pass),
			csvField(file.name),
			file.container,
			file.codec,
			QString::number(sample.openMs, 'f', 3),
			QString::number(sample.streamInfoMs, 'f', 3),
			QString::number(sample.limitedStreamInfoMs, 'f', 3),
			csvField(file.changedValues.join(';')),
			csvField(file.limitedDifferences.join(';')),
			csvField(sample.error),
		};
		csv += fields.join(',') + '\n';
	}
	return csv;
}

} // namespace

std::expected<StreamInfoLimits, QString> parseStreamInfoLimits(const QString& text)
{
	StreamInfoLimits limits;
	const QStringList items = text.split(',', Qt::SkipEmptyParts);
	if (items.empty())
		return std::unexpected(QStringLiteral("no limit given"));
	for (const QString& item : items)
	{
		const QString key = item.section('=', 0, 0).trimmed();
		bool isNumber = false;
		const qlonglong value = item.section('=', 1).trimmed().toLongLong(&isNumber);
		// FFmpeg reads 0 as its default for max_analyze_duration, and needs at least 32 bytes for probesize
		if (key == QLatin1StringView{ "analyze_ms" } && isNumber && value > 0 && value <= LLONG_MAX / 1000)
			limits.maxAnalyzeDurationUs = value * 1000;
		else if (key == QLatin1StringView{ "fps_frames" } && isNumber && value >= 0 && value <= INT_MAX)
			limits.fpsProbeFrames = static_cast<int>(value);
		else if (key == QLatin1StringView{ "probe_bytes" } && isNumber && value >= 32)
			limits.probeBytes = value;
		else
			return std::unexpected(QStringLiteral("not a limit: %1 (analyze_ms above 0, fps_frames from 0, probe_bytes from 32)").arg(item));
	}
	return limits;
}

int runStreamInfoBenchmark(const StreamInfoOptions& options)
{
	const LibavLibraries& av = loadLibavLibraries();
	if (!av.unavailableReason.isEmpty())
	{
		fprintf(stderr, "%s\n", qUtf8Printable(av.unavailableReason));
		return EXIT_FAILURE;
	}

	QDir out{ options.outFolder };
	if (!out.mkpath("."))
	{
		fprintf(stderr, "Cannot create %s\n", qUtf8Printable(out.path()));
		return EXIT_FAILURE;
	}

	const int pinnedProcessors = options.pinned ? pinToPerformanceCores() : 0;

	ProgressLine progress;
	const std::vector<QString> paths = collectFiles(options.paths);
	const std::vector<QString> fileNames = distinctFileNames(paths);
	std::vector<VideoFile> files;
	QString skipped;
	for (size_t i = 0; i < paths.size(); ++i)
	{
		progress.show(QStringLiteral("Probing %1/%2: %3").arg(i + 1).arg(paths.size()).arg(fileNames[i]));
		if (auto file = probeFile(av, paths[i], options.limits))
		{
			file->name = fileNames[i];
			files.push_back(std::move(*file));
		}
		else
			skipped += QStringLiteral("  %1: %2\n").arg(fileNames[i], file.error());
	}
	progress.clear();
	if (files.empty())
	{
		fprintf(stderr, "No video\n%s", qUtf8Printable(skipped));
		return EXIT_FAILURE;
	}

	const unsigned seed = std::random_device{}();
	std::mt19937 random{ seed };

	QString procedure = QStringLiteral("timed passes: %1, after an untimed pass over every file that also brings what is read into the file cache; "
		"per pass the files in a new random order").arg(options.passes);
	if (options.limits)
		procedure += QStringLiteral("; limited: %1, per file timed with and without the limits in a random order").arg(limitsText(*options.limits));
	procedure += QStringLiteral("; seed %1").arg(seed);
	const QString conditions = QStringLiteral("Conditions: %1; %2; Qt's FFmpeg %3\n").arg(buildAndPinningConditions(pinnedProcessors), procedure,
		VideoDecoding::ffmpegVersion());
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	std::vector<Sample> samples;
	std::vector<size_t> order(files.size());
	for (size_t i = 0; i < order.size(); ++i)
		order[i] = i;
	for (int pass = 1; pass <= options.passes; ++pass)
	{
		const QString passName = QStringLiteral("Pass %1/%2").arg(pass).arg(options.passes);
		QElapsedTimer timer;
		timer.start();
		std::ranges::shuffle(order, random);
		for (size_t i = 0; i < order.size(); ++i)
		{
			progress.show(QStringLiteral("%1: %2/%3, %4").arg(passName).arg(i + 1).arg(order.size()).arg(files[order[i]].name));
			samples.push_back(timeFile(av, files[order[i]], order[i], pass, options.limits, random));
		}
		progress.clear();
		printf("%s: %zu files, %.1f s\n", qUtf8Printable(passName), files.size(), static_cast<double>(timer.elapsed()) / 1000);
		fflush(stdout);
	}

	const std::vector<Timings> perFile = timingsPerFile(samples, files.size());
	QString summary = conditions;
	if (!skipped.isEmpty())
		summary += "\nSkipped:\n" + skipped;
	const bool limited = options.limits.has_value();
	summary += "\nPer file, medians over the passes, ms. open: avformat_open_input, the container's header. info: avformat_find_stream_info. info%: "
		"info's share of both. spr:op and spr:in: the pass range of each, in % of its median. ";
	summary += limited ? "limited: avformat_find_stream_info under the limits; spr:lm, its pass range. limited differs: the values VideoDecoding reads "
						 "that differ from the call without limits, by FFmpeg's names; - for none.\n\n"
					   : "changed: the values VideoDecoding reads that avformat_find_stream_info changed, by FFmpeg's names; - for none.\n\n";
	summary += fileTable(perFile, files, limited);
	summary += "\nPer container, means over the files of the medians above, ms. same: the files that avformat_find_stream_info changed nothing in. "
		"info:same: info over those files only, what skipping avformat_find_stream_info could save them at most.";
	summary += limited ? " limited: avformat_find_stream_info under the limits. match: the files where it gives the values of the call without "
						 "limits.\n\n"
					   : "\n\n";
	summary += containerTable(perFile, files, limited);
	if (limited)
	{
		const auto matches = std::ranges::count_if(files, [](const VideoFile& file) { return file.limitedDifferences.empty(); });
		summary += QStringLiteral("\nUnder the limits, %1 of %2 files give the values of the call without limits.\n").arg(matches).arg(files.size());
	}

	writeTextFile(out.filePath("results.csv"), resultsCsv(samples, files));
	writeTextFile(out.filePath("summary.txt"), summary);
	printf("\n%s", qUtf8Printable(summary));
	return EXIT_SUCCESS;
}
