#include "ImageThumbnails.h"
#include "BenchmarkCommon.h"
#include "SystemFileCache.h"
#include "ImageDecoding/ColorManagement.h"
#include "ImageDecoding/ImageDecoding.h"

#include "utility/performance_cores.hpp"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QImageIOHandler>
#include <QSize>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <map>
#include <random>
#include <set>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#elif defined __linux__
#include <fstream>
#include <string>
#endif

namespace {

constexpr bool ColorManaged = true; // the setting's default
constexpr qreal DevicePixelRatio = 1; // the box is in device pixels

struct IoCounters
{
	int64_t bytesRead = -1;   // what the process's read calls returned, the file cache's pages included
	int64_t deviceBytes = -1; // Linux only: what the device delivered for the process, read-ahead included
};

IoCounters processIoCounters()
{
#ifdef _WIN32
	IO_COUNTERS counters{};
	if (!GetProcessIoCounters(GetCurrentProcess(), &counters))
		return {};
	return { .bytesRead = static_cast<int64_t>(counters.ReadTransferCount) };
#elif defined __linux__
	IoCounters counters;
	std::ifstream file{ "/proc/self/io" };
	std::string key;
	int64_t value = 0;
	while (file >> key >> value)
	{
		if (key == "rchar:")
			counters.bytesRead = value;
		else if (key == "read_bytes:")
			counters.deviceBytes = value;
	}
	return counters;
#else
	return {};
#endif
}

int64_t counterDelta(int64_t before, int64_t after)
{
	return before < 0 || after < 0 ? -1 : after - before;
}

enum class Kind { Jpeg, RawPreview, RawHalfSize, Other };

QString kindName(Kind kind)
{
	switch (kind)
	{
	case Kind::Jpeg: return QStringLiteral("jpeg");
	case Kind::RawPreview: return QStringLiteral("raw preview");
	case Kind::RawHalfSize: return QStringLiteral("raw half");
	case Kind::Other: return QStringLiteral("other");
	}
	return {};
}

Kind kindOf(const ImageDecoding::EncodedImage& encoded)
{
	if (!encoded.format.isEmpty()) // set for camera raws only
		return encoded.rawRendering ? Kind::RawHalfSize : Kind::RawPreview;
	return encoded.bytes.startsWith("\xFF\xD8\xFF") ? Kind::Jpeg : Kind::Other;
}

struct ImageFile
{
	QString path;
	Kind kind = Kind::Other;
	QByteArray format; // decode()'s name for it, e.g. "jpeg", or a camera raw's suffix
	int64_t fileBytes = 0;
	int64_t encodedBytes = 0; // a camera raw's preview, else the whole file
	QSize sourceSize;         // the full decode's, as stored; invalid when the probe skipped the decode
	int boxScaleEighths = 8; // decodeForBox()'s scale for the box; --whole decodes at 8

	// -1 when the probe skipped the decode
	[[nodiscard]] double bitsPerPixel() const
	{
		return sourceSize.isEmpty() ? -1 : static_cast<double>(encodedBytes) * 8 / (static_cast<double>(sourceSize.width()) * sourceSize.height());
	}
};

// The file's traits from an untimed read and a whole decode; or why it does not read or decode
// Without decodeAll, JPEGs and camera raws are not decoded and keep the default format and sourceSize: --threads and
// --decode-threads need neither. Other kinds still decode: only the decode tells an image from another file in the folder.
std::expected<ImageFile, QString> probeImage(const QString& path, QSize box, bool decodeAll)
{
	const ImageDecoding::EncodedImage encoded = ImageDecoding::readEncodedImage(path, ImageDecoding::RawRendering::EmbeddedPreview);
	if (!encoded.error.isEmpty())
		return std::unexpected(encoded.error);
	ImageFile image{ .path = path, .kind = kindOf(encoded), .fileBytes = QFileInfo{ path }.size(), .encodedBytes = encoded.bytes.size(),
		.boxScaleEighths = ImageDecoding::boxDecodeScaleEighths(encoded, box) };
	if (!decodeAll && image.kind != Kind::Other)
		return image;

	const ImageDecoding::DecodedImage decoded = ImageDecoding::decode(encoded);
	if (decoded.image.isNull())
		return std::unexpected(decoded.error);

	image.format = decoded.format;
	image.sourceSize = decoded.image.size();
	return image;
}

struct Sample
{
	int pass = 0;
	size_t image = 0;
	int threadCount = 0; // 0: every stage timed; else only the read or only the decode ran, on one of this many threads
	double readMs = -1;
	double decodeMs = -1;
	double fitMs = -1; // makeThumbnail(), as the app calls it
	// makeThumbnail()'s steps, timed again one by one on their own copies of its input
	double resizeMs = -1;
	double colorMs = -1;
	double orientationMs = -1;
	int scaleEighths = 8;
	int64_t bytesRead = -1;
	int64_t deviceBytes = -1;
	QSize thumbnailSize;
	QString error;

	[[nodiscard]] double totalMs() const { return readMs + decodeMs + fitMs; }
};

// One thumbnail as ImageFilesSource makes it for a single-file tile, each stage timed; keptThumbnail, when given, receives the thumbnail
Sample makeTimedThumbnail(const ImageFile& image, size_t index, int pass, QSize box, bool whole, QImage* keptThumbnail = nullptr)
{
	Sample sample{ .pass = pass, .image = index };
	ImageDecoding::EncodedImage encoded;
	const IoCounters before = processIoCounters();
	sample.readMs = timedMs([&] { encoded = ImageDecoding::readEncodedImage(image.path, ImageDecoding::RawRendering::EmbeddedPreview); });
	const IoCounters after = processIoCounters();
	sample.bytesRead = counterDelta(before.bytesRead, after.bytesRead);
	sample.deviceBytes = counterDelta(before.deviceBytes, after.deviceBytes);

	sample.scaleEighths = whole ? 8 : image.boxScaleEighths;
	ImageDecoding::DecodedImage decoded;
	sample.decodeMs = timedMs([&] { decoded = whole ? ImageDecoding::decode(encoded) : ImageDecoding::decodeForBox(encoded, box); });
	if (decoded.image.isNull())
	{
		sample.error = decoded.error;
		return sample;
	}

	QImage thumbnail;
	sample.fitMs = timedMs([&] { thumbnail = ImageDecoding::makeThumbnail(decoded, box, DevicePixelRatio, ColorManaged); });
	sample.thumbnailSize = thumbnail.size();
	if (keptThumbnail)
		*keptThumbnail = thumbnail;

	// The resize alone: no profile, no orientation, the box as stored
	ImageDecoding::DecodedImage storedOnly{ .image = decoded.image };
	const QSize storedBox = decoded.orientation.testFlag(QImageIOHandler::TransformationRotate90) ? box.transposed() : box;
	QImage step;
	sample.resizeMs = timedMs([&] { step = ImageDecoding::makeThumbnail(storedOnly, storedBox, DevicePixelRatio, false); });
	// Deep copies outside the clock: a step must not time a detach
	step = step.copy();
	sample.colorMs = timedMs([&] { ImageDecoding::convertToSrgb(step, decoded.iccProfile); });
	step = step.copy();
	sample.orientationMs = timedMs([&] { ImageDecoding::applyOrientation(step, decoded.orientation); });
	return sample;
}

// One pass of readConcurrently() or decodeConcurrently()
struct PassWallTime
{
	int pass = 0;
	size_t files = 0;
	double ms = 0;
	int64_t bytesRead = -1;
	int64_t deviceBytes = -1;
	double megapixels = -1; // decodeConcurrently() only: the decoded images' pixels
};

// body(index) for every index below count, from threadCount threads taking the indices in order; returns when all are done
template <typename Body>
void forEachIndexOnThreads(size_t count, int threadCount, const Body& body)
{
	std::atomic<size_t> next{ 0 };
	std::vector<std::jthread> threads;
	for (int i = 0; i < threadCount; ++i)
	{
		threads.emplace_back([&] {
			for (size_t index = next++; index < count; index = next++)
				body(index);
		});
	}
}

// The read only, from threadCount threads taking the files in the order given
void readConcurrently(const std::vector<ImageFile>& images, int pass, int threadCount, std::vector<Sample>& samples, std::vector<PassWallTime>& wallTimes)
{
	std::vector<Sample> passSamples(images.size());
	const IoCounters before = processIoCounters();
	QElapsedTimer timer;
	timer.start();
	forEachIndexOnThreads(images.size(), threadCount, [&](size_t index) {
		Sample& sample = passSamples[index];
		sample = { .pass = pass, .image = index, .threadCount = threadCount };
		ImageDecoding::EncodedImage encoded;
		sample.readMs = timedMs([&] { encoded = ImageDecoding::readEncodedImage(images[index].path, ImageDecoding::RawRendering::EmbeddedPreview); });
		sample.error = encoded.error;
	});
	const double ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;
	const IoCounters after = processIoCounters();
	wallTimes.push_back({ .pass = pass, .files = images.size(), .ms = ms, .bytesRead = counterDelta(before.bytesRead, after.bytesRead),
		.deviceBytes = counterDelta(before.deviceBytes, after.deviceBytes) });
	samples.insert(samples.end(), passSamples.begin(), passSamples.end());
}

// The decode only, of encodedImages read beforehand (one per images entry), from threadCount threads taking the files in the order given
void decodeConcurrently(const std::vector<ImageFile>& images, const std::vector<ImageDecoding::EncodedImage>& encodedImages, bool whole, int pass,
	int threadCount, std::vector<Sample>& samples, std::vector<PassWallTime>& wallTimes)
{
	std::vector<Sample> passSamples(encodedImages.size());
	std::vector<int64_t> pixels(encodedImages.size(), 0);
	QElapsedTimer timer;
	timer.start();
	forEachIndexOnThreads(encodedImages.size(), threadCount, [&](size_t index) {
		Sample& sample = passSamples[index];
		sample = { .pass = pass, .image = index, .threadCount = threadCount, .scaleEighths = whole ? 8 : images[index].boxScaleEighths };
		ImageDecoding::DecodedImage decoded;
		sample.decodeMs = timedMs([&] {
			decoded = sample.scaleEighths < 8 ? ImageDecoding::decodeReduced(encodedImages[index], sample.scaleEighths) : ImageDecoding::decode(encodedImages[index]);
		});
		sample.error = decoded.error;
		pixels[index] = static_cast<int64_t>(decoded.image.width()) * decoded.image.height();
	});
	const double ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;
	double megapixels = 0;
	for (const int64_t imagePixels : pixels)
		megapixels += static_cast<double>(imagePixels) / 1e6;
	wallTimes.push_back({ .pass = pass, .files = encodedImages.size(), .ms = ms, .megapixels = megapixels });
	samples.insert(samples.end(), passSamples.begin(), passSamples.end());
}

// The first image of each kind and file type: making its thumbnail loads the code that files of its kind run
std::vector<size_t> warmUpImages(const std::vector<ImageFile>& images)
{
	std::vector<size_t> warmUps;
	std::set<std::pair<Kind, QString>> kinds;
	for (size_t i = 0; i < images.size(); ++i)
	{
		if (kinds.insert({ images[i].kind, QFileInfo{ images[i].path }.suffix().toLower() }).second)
			warmUps.push_back(i);
	}
	return warmUps;
}

// Saves each non-null thumbnails[i] in folder as "<images[i]'s file name>.png", with i in front when an earlier file took that name.
// Returns the paths that failed to save, one per line.
QString saveThumbnails(const std::vector<ImageFile>& images, const std::vector<QImage>& thumbnails, const QDir& folder)
{
	QString failed;
	std::set<QString> usedNames;
	for (size_t i = 0; i < images.size(); ++i)
	{
		if (thumbnails[i].isNull())
			continue;
		QString name = QFileInfo{ images[i].path }.fileName() + ".png";
		if (!usedNames.insert(name.toLower()).second)
			name = QStringLiteral("%1 %2").arg(i).arg(name);
		if (!thumbnails[i].save(folder.filePath(name)))
			failed += QStringLiteral("  %1\n").arg(folder.filePath(name));
	}
	return failed;
}

QString resultsCsv(const std::vector<Sample>& samples, const std::vector<ImageFile>& images)
{
	QString csv = "pass,file,kind,format,file_bytes,encoded_bytes,source_width,source_height,bits_per_pixel,threads,scale_eighths,read_ms,decode_ms,fit_ms,"
		"resize_ms,color_ms,orientation_ms,bytes_read,device_bytes,thumbnail_width,thumbnail_height,error\n";
	for (const Sample& sample : samples)
	{
		const ImageFile& image = images[sample.image];
		const QStringList fields{
			QString::number(sample.pass),
			csvField(QFileInfo{ image.path }.fileName()),
			kindName(image.kind),
			QString::fromLatin1(image.format),
			QString::number(image.fileBytes),
			QString::number(image.encodedBytes),
			QString::number(image.sourceSize.width()),
			QString::number(image.sourceSize.height()),
			QString::number(image.bitsPerPixel(), 'f', 2),
			QString::number(sample.threadCount),
			QString::number(sample.scaleEighths),
			QString::number(sample.readMs, 'f', 3),
			QString::number(sample.decodeMs, 'f', 3),
			QString::number(sample.fitMs, 'f', 3),
			QString::number(sample.resizeMs, 'f', 3),
			QString::number(sample.colorMs, 'f', 3),
			QString::number(sample.orientationMs, 'f', 3),
			QString::number(sample.bytesRead),
			QString::number(sample.deviceBytes),
			QString::number(sample.thumbnailSize.width()),
			QString::number(sample.thumbnailSize.height()),
			csvField(sample.error),
		};
		csv += fields.join(',') + '\n';
	}
	return csv;
}

QString msText(const std::vector<double>& values, int decimals = 1)
{
	return values.empty() ? QStringLiteral("-") : QString::number(median(values), 'f', decimals);
}

QString kbText(const std::vector<double>& bytes)
{
	return bytes.empty() || median(bytes) < 0 ? QStringLiteral("-") : QString::number(median(bytes) / 1024, 'f', 0);
}

// Per file: the median over passes of each stage and of the total, and the total's range. Failed samples are left out.
QString fileTable(const std::vector<Sample>& samples, const std::vector<ImageFile>& images, bool scaleColumn, bool deviceColumn)
{
	struct Stages
	{
		std::vector<double> read, decode, fit, resize, color, orientation, total, bytesRead, deviceBytes;
		size_t failed = 0;
	};
	std::vector<Stages> perImage(images.size());
	for (const Sample& sample : samples)
	{
		Stages& stages = perImage[sample.image];
		if (!sample.error.isEmpty())
		{
			++stages.failed;
			continue;
		}
		// -1: the stage did not run, in the read-only and decode-only modes
		if (sample.readMs >= 0)
		{
			stages.read.push_back(sample.readMs);
			stages.bytesRead.push_back(static_cast<double>(sample.bytesRead));
			stages.deviceBytes.push_back(static_cast<double>(sample.deviceBytes));
		}
		if (sample.decodeMs >= 0)
			stages.decode.push_back(sample.decodeMs);
		if (sample.threadCount > 0)
			continue;
		stages.fit.push_back(sample.fitMs);
		stages.resize.push_back(sample.resizeMs);
		stages.color.push_back(sample.colorMs);
		stages.orientation.push_back(sample.orientationMs);
		stages.total.push_back(sample.totalMs());
	}

	constexpr int NameWidth = 34;
	QString table = QStringLiteral("%1 %2 %3 %4 %5%6 %7 %8 %9 %10 %11 %12 %13 %14 %15%16 %17\n")
		.arg("file", -NameWidth).arg("kind", -11).arg("source", 11).arg("MB", 6).arg("bpp", 5).arg(scaleColumn ? QStringLiteral(" scale") : QString{})
		.arg("read", 7).arg("decode", 7).arg("fit", 6).arg("resize", 6).arg("color", 5).arg("orient", 6).arg("total", 7).arg("total range", 15)
		.arg("KB read", 8).arg(deviceColumn ? QStringLiteral(" dev KB") : QString{}).arg("failed", 6);
	std::map<Kind, std::vector<double>> totalsByKind;
	for (size_t i = 0; i < images.size(); ++i)
	{
		const ImageFile& image = images[i];
		const Stages& stages = perImage[i];
		if (!stages.total.empty())
			totalsByKind[image.kind].push_back(median(stages.total));
		const bool decoded = !image.sourceSize.isEmpty();
		const QString range = stages.total.empty() ? QStringLiteral("-")
			: QStringLiteral("%1-%2").arg(*std::ranges::min_element(stages.total), 0, 'f', 1).arg(*std::ranges::max_element(stages.total), 0, 'f', 1);
		// The name stays out of the arg() chain: each arg() also replaces markers such as "%5" in the text already inserted
		table += QFileInfo{ image.path }.fileName().left(NameWidth).leftJustified(NameWidth) + ' ';
		table += QStringLiteral("%1 %2 %3 %4%5 %6 %7 %8 %9 %10 %11 %12 %13 %14%15 %16\n")
			.arg(kindName(image.kind), -11)
			.arg(decoded ? QStringLiteral("%1x%2").arg(image.sourceSize.width()).arg(image.sourceSize.height()) : QStringLiteral("-"), 11)
			.arg(static_cast<double>(image.encodedBytes) / 1e6, 6, 'f', 2)
			.arg(decoded ? QString::number(image.bitsPerPixel(), 'f', 2) : QStringLiteral("-"), 5)
			.arg(scaleColumn ? QStringLiteral(" %1/8").arg(image.boxScaleEighths, 3) : QString{})
			.arg(msText(stages.read), 7).arg(msText(stages.decode), 7).arg(msText(stages.fit), 6).arg(msText(stages.resize), 6)
			.arg(msText(stages.color, 2), 5).arg(msText(stages.orientation, 2), 6).arg(msText(stages.total), 7).arg(range, 15)
			.arg(kbText(stages.bytesRead), 8).arg(deviceColumn ? ' ' + kbText(stages.deviceBytes).rightJustified(6) : QString{})
			.arg(static_cast<qulonglong>(stages.failed), 6);
	}

	if (totalsByKind.empty())
		return table;
	table += QStringLiteral("\nPer kind, of the files' median totals:\n%1 %2 %3 %4\n").arg("kind", -11).arg("files", 5).arg("median", 7).arg("mean", 7);
	for (const auto& [kind, totals] : totalsByKind)
	{
		double sum = 0;
		for (const double total : totals)
			sum += total;
		table += QStringLiteral("%1 %2 %3 %4\n").arg(kindName(kind), -11).arg(static_cast<qulonglong>(totals.size()), 5).arg(median(totals), 7, 'f', 1)
			.arg(sum / static_cast<double>(totals.size()), 7, 'f', 1);
	}
	return table;
}

// Per pass: the wall time of every file's read, and the files and megabytes per second it gives
QString readThroughputTable(const std::vector<PassWallTime>& wallTimes)
{
	const bool deviceColumn = std::ranges::any_of(wallTimes, [](const PassWallTime& wallTime) { return wallTime.deviceBytes >= 0; });
	QString table = QStringLiteral("%1 %2 %3 %4%5 %6 %7\n").arg("pass", 4).arg("files", 5).arg("s", 7).arg("MB read", 8)
		.arg(deviceColumn ? QStringLiteral("   dev MB") : QString{}).arg("files/s", 8).arg("MB/s", 7);
	std::vector<double> filesPerSecond, megabytesPerSecond;
	for (const PassWallTime& wallTime : wallTimes)
	{
		const double seconds = wallTime.ms / 1000;
		const double megabytes = static_cast<double>(wallTime.bytesRead) / 1e6;
		filesPerSecond.push_back(static_cast<double>(wallTime.files) / seconds);
		megabytesPerSecond.push_back(megabytes / seconds);
		table += QStringLiteral("%1 %2 %3 %4%5 %6 %7\n").arg(wallTime.pass, 4).arg(static_cast<qulonglong>(wallTime.files), 5).arg(seconds, 7, 'f', 2)
			.arg(megabytes, 8, 'f', 1).arg(deviceColumn ? QStringLiteral(" %1").arg(static_cast<double>(wallTime.deviceBytes) / 1e6, 8, 'f', 1) : QString{})
			.arg(filesPerSecond.back(), 8, 'f', 1).arg(megabytesPerSecond.back(), 7, 'f', 1);
	}
	table += QStringLiteral("Median: %1 files/s, %2 MB/s\n").arg(median(filesPerSecond), 0, 'f', 1).arg(median(megabytesPerSecond), 0, 'f', 1);
	return table;
}

// Per pass: the wall time of every file's decode, and the files and megapixels per second it gives
QString decodeThroughputTable(const std::vector<PassWallTime>& wallTimes)
{
	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6\n").arg("pass", 4).arg("files", 5).arg("s", 7).arg("MP", 8).arg("files/s", 8).arg("MP/s", 7);
	std::vector<double> filesPerSecond, megapixelsPerSecond;
	for (const PassWallTime& wallTime : wallTimes)
	{
		const double seconds = wallTime.ms / 1000;
		filesPerSecond.push_back(static_cast<double>(wallTime.files) / seconds);
		megapixelsPerSecond.push_back(wallTime.megapixels / seconds);
		table += QStringLiteral("%1 %2 %3 %4 %5 %6\n").arg(wallTime.pass, 4).arg(static_cast<qulonglong>(wallTime.files), 5).arg(seconds, 7, 'f', 2)
			.arg(wallTime.megapixels, 8, 'f', 1).arg(filesPerSecond.back(), 8, 'f', 1).arg(megapixelsPerSecond.back(), 7, 'f', 1);
	}
	table += QStringLiteral("Median: %1 files/s, %2 MP/s\n").arg(median(filesPerSecond), 0, 'f', 1).arg(median(megapixelsPerSecond), 0, 'f', 1);
	return table;
}

} // namespace

int runImageBenchmark(const ImageBenchmarkOptions& options)
{
	const QSize box{ options.size, options.size };
	if (options.cold)
	{
		if (const QString error = enableSystemFileCachePurge(); !error.isEmpty())
		{
			fprintf(stderr, "%s\n", qUtf8Printable(error));
			return EXIT_FAILURE;
		}
	}

	QDir out{ options.outFolder };
	if (!out.mkpath("."))
	{
		fprintf(stderr, "Cannot create %s\n", qUtf8Printable(out.path()));
		return EXIT_FAILURE;
	}

	// Before the probe: in a warm run it is the warm-up
	const int pinnedProcessors = options.pinned ? pinToPerformanceCores() : 0;

	// The read-only and decode-only modes need no decoded size: the decode-only passes decode every file anyway
	const bool probeDecodesAll = options.threadCount == 0 && options.decodeThreadCount == 0;
	ProgressLine progress;
	const std::vector<QString> files = collectFiles(options.paths);
	std::vector<ImageFile> images;
	QString skipped;
	for (size_t i = 0; i < files.size(); ++i)
	{
		progress.show(QStringLiteral("Probing %1/%2: %3").arg(i + 1).arg(files.size()).arg(QFileInfo{ files[i] }.fileName()));
		if (auto image = probeImage(files[i], box, probeDecodesAll))
			images.push_back(std::move(*image));
		else
			skipped += QStringLiteral("  %1: %2\n").arg(QFileInfo{ files[i] }.fileName(), image.error());
	}
	progress.clear();
	if (images.empty())
	{
		fprintf(stderr, "No images decoded\n%s", qUtf8Printable(skipped));
		return EXIT_FAILURE;
	}

	std::vector<QString> imagePaths;
	for (const ImageFile& image : images)
		imagePaths.push_back(image.path);
	const std::vector<size_t> warmUps = options.cold ? warmUpImages(images) : std::vector<size_t>{};

	const unsigned seed = std::random_device{}();
	std::mt19937 random{ seed };

	const QString procedure = (options.cold
		? QStringLiteral("timed passes: %1, cold: per pass %2 warm-up files made untimed, then the file cache purged; in the order given")
			.arg(options.passes).arg(warmUps.size())
		: QStringLiteral("timed passes: %1, after a probe pass that %2 every file; seed %3").arg(options.passes)
			.arg(probeDecodesAll ? QStringLiteral("read and decoded") : QStringLiteral("read (JPEGs and camera raws not decoded)")).arg(seed))
		+ (options.threadCount > 0 ? QStringLiteral("; the read only, from %1 threads").arg(options.threadCount) : QString{})
		+ (options.decodeThreadCount > 0 ? QStringLiteral("; the decode only, from %1 threads, every file read into memory beforehand; in the order given")
			.arg(options.decodeThreadCount) : QString{})
		+ (options.threadCount > 0 ? QString{} : options.whole ? QStringLiteral("; whole decodes") : QStringLiteral("; DCT-reduced decoding where decodeForBox() applies it"));
	const QString conditions = QStringLiteral("Conditions: %1; %2; %3 px box; color managed; Qt %4\n")
		.arg(buildAndPinningConditions(pinnedProcessors), procedure).arg(options.size).arg(qVersion());
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	std::vector<ImageDecoding::EncodedImage> encodedImages;
	if (options.decodeThreadCount > 0)
	{
		encodedImages.reserve(images.size());
		for (size_t i = 0; i < images.size(); ++i)
		{
			progress.show(QStringLiteral("Reading into memory %1/%2").arg(i + 1).arg(images.size()));
			encodedImages.push_back(ImageDecoding::readEncodedImage(images[i].path, ImageDecoding::RawRendering::EmbeddedPreview));
		}
		progress.clear();
	}

	std::vector<Sample> samples;
	std::vector<PassWallTime> wallTimes;
	std::vector<QImage> thumbnails(options.saveThumbnails ? images.size() : 0); // the first timed pass's, saved after the timed passes
	for (int pass = 1; pass <= options.passes; ++pass)
	{
		const QString passName = QStringLiteral("Pass %1/%2").arg(pass).arg(options.passes);
		QElapsedTimer timer;
		timer.start();
		if (options.cold)
		{
			for (size_t i = 0; i < warmUps.size(); ++i)
			{
				progress.show(QStringLiteral("%1: warm-up %2/%3").arg(passName).arg(i + 1).arg(warmUps.size()));
				const ImageFile& image = images[warmUps[i]];
				if (options.threadCount > 0)
					std::ignore = ImageDecoding::readEncodedImage(image.path, ImageDecoding::RawRendering::EmbeddedPreview);
				else
					std::ignore = makeTimedThumbnail(image, warmUps[i], pass, box, options.whole);
			}
			progress.show(passName + ": purging the file cache");
			if (const QString error = purgeSystemFileCache(imagePaths); !error.isEmpty())
			{
				progress.clear();
				fprintf(stderr, "%s\n", qUtf8Printable(error));
				return EXIT_FAILURE;
			}
		}

		if (options.threadCount > 0)
		{
			progress.show(QStringLiteral("%1: %2 files, %3 threads").arg(passName).arg(images.size()).arg(options.threadCount));
			readConcurrently(images, pass, options.threadCount, samples, wallTimes);
		}
		else if (options.decodeThreadCount > 0)
		{
			progress.show(QStringLiteral("%1: %2 files, %3 decode threads").arg(passName).arg(images.size()).arg(options.decodeThreadCount));
			decodeConcurrently(images, encodedImages, options.whole, pass, options.decodeThreadCount, samples, wallTimes);
		}
		else
		{
			std::vector<size_t> order(images.size());
			for (size_t i = 0; i < order.size(); ++i)
				order[i] = i;
			if (!options.cold)
				std::ranges::shuffle(order, random);
			for (size_t i = 0; i < order.size(); ++i)
			{
				progress.show(QStringLiteral("%1: %2/%3, %4").arg(passName).arg(i + 1).arg(order.size()).arg(QFileInfo{ images[order[i]].path }.fileName()));
				QImage* keptThumbnail = options.saveThumbnails && pass == 1 ? &thumbnails[order[i]] : nullptr;
				samples.push_back(makeTimedThumbnail(images[order[i]], order[i], pass, box, options.whole, keptThumbnail));
			}
		}
		progress.clear();
		printf("%s: %zu files, %.1f s\n", qUtf8Printable(passName), images.size(), static_cast<double>(timer.elapsed()) / 1000);
		fflush(stdout);
	}

	const bool deviceColumn = std::ranges::any_of(samples, [](const Sample& sample) { return sample.deviceBytes >= 0; });
	QString summary = conditions;
	if (!skipped.isEmpty())
		summary += "\nSkipped, not decoded in the probe:\n" + skipped;
	summary += QStringLiteral("\nMedians over the passes, ms. read: readEncodedImage(), a camera raw's embedded preview only. fit: makeThumbnail(); resize, color "
		"and orient: its steps timed again one by one. total: read + decode + fit. MB and bpp: the encoded image, a camera raw's preview. KB read: what the "
		"read calls returned%1.\n\n").arg(deviceColumn ? QStringLiteral("; dev KB: what the device delivered, read-ahead included") : QString{});
	summary += fileTable(samples, images, !options.whole && options.threadCount == 0, deviceColumn);
	if (options.threadCount > 0)
	{
		summary += QStringLiteral("\nRead throughput, %1 threads: every file's read per pass. MB read: what the read calls returned.\n\n").arg(options.threadCount);
		summary += readThroughputTable(wallTimes);
	}
	else if (options.decodeThreadCount > 0)
	{
		summary += QStringLiteral("\nDecode throughput, %1 threads: every file's decode per pass. MP: the decoded images' megapixels.\n\n").arg(options.decodeThreadCount);
		summary += decodeThroughputTable(wallTimes);
	}

	writeTextFile(out.filePath("results.csv"), resultsCsv(samples, images));
	writeTextFile(out.filePath("summary.txt"), summary);
	printf("\n%s", qUtf8Printable(summary));

	if (!options.saveThumbnails)
		return EXIT_SUCCESS;
	const QDir thumbnailFolder{ out.filePath("thumbnails") };
	if (!thumbnailFolder.mkpath("."))
	{
		fprintf(stderr, "Cannot create %s\n", qUtf8Printable(thumbnailFolder.path()));
		return EXIT_FAILURE;
	}
	if (const QString failed = saveThumbnails(images, thumbnails, thumbnailFolder); !failed.isEmpty())
	{
		fprintf(stderr, "Thumbnails not saved:\n%s", qUtf8Printable(failed));
		return EXIT_FAILURE;
	}
	printf("\nThumbnails saved in %s\n", qUtf8Printable(QDir::toNativeSeparators(thumbnailFolder.path())));
	return EXIT_SUCCESS;
}
