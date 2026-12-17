#include "ViewerPreview.h"
#include "BenchmarkCommon.h"
#include "SystemFileCache.h"
#include "ImageDecoding/ImageDecoding.h"

#include "utility/performance_cores.hpp"

DISABLE_COMPILER_WARNINGS
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QSize>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <initializer_list>
#include <latch>
#include <random>
#include <thread>
#include <utility>
#include <vector>

using namespace ImageDecoding;

namespace {

constexpr int PreviewScaleEighths = 1; // StagedImageLoad's JpegPreviewScaleEighths
constexpr int FullScaleEighths = 8;

struct JpegFile
{
	QString path;
	QString name; // distinctFileNames
	int64_t encodedBytes = 0;
	QSize uprightSize;

	[[nodiscard]] double megapixels() const { return static_cast<double>(uprightSize.width()) * uprightSize.height() / 1e6; }
	[[nodiscard]] double bitsPerPixel() const { return static_cast<double>(encodedBytes) * 8 / (megapixels() * 1e6); }
};

// A stage's image as StagedImageLoad makes it: decoded, then turned upright
DecodedImage stageImage(const EncodedImage& encoded, int scaleEighths)
{
	DecodedImage decoded = scaleEighths < FullScaleEighths ? decodeReduced(encoded, scaleEighths) : decode(encoded);
	if (!decoded.image.isNull())
		applyOrientation(decoded.image, decoded.orientation);
	return decoded;
}

// The file's traits, from an untimed read and both decodes, which also load the decoding code; or why the viewer gives it no preview
std::expected<JpegFile, QString> probeJpeg(const QString& path)
{
	const EncodedImage encoded = readEncodedImage(path, RawRendering::EmbeddedPreview);
	if (!encoded.error.isEmpty())
		return std::unexpected(encoded.error);
	const QSize uprightSize = readReducibleJpegUprightSize(encoded);
	if (uprightSize.isEmpty())
		return std::unexpected(QStringLiteral("no preview: not a JPEG decodeReduced() applies to"));
	for (const int scaleEighths : { FullScaleEighths, PreviewScaleEighths })
	{
		if (const DecodedImage decoded = stageImage(encoded, scaleEighths); decoded.image.isNull())
			return std::unexpected(decoded.error);
	}
	return JpegFile{ .path = path, .encodedBytes = encoded.bytes.size(), .uprightSize = uprightSize };
}

struct TimedStage
{
	double ms = -1;
	QString error;
};

// The image is destroyed outside the clock: StagedImageLoad hands it on
TimedStage timeStage(const EncodedImage& encoded, int scaleEighths)
{
	DecodedImage decoded;
	const double ms = timedMs([&] { decoded = stageImage(encoded, scaleEighths); });
	return decoded.image.isNull() ? TimedStage{ .error = decoded.error } : TimedStage{ .ms = ms };
}

// The preview and the full decode started together on two threads, as StagedImageLoad::decodeFinal runs them; each ms from the common start
std::pair<TimedStage, TimedStage> timeStagesAtOnce(const EncodedImage& encoded)
{
	TimedStage preview, full;
	DecodedImage previewImage, fullImage;
	QElapsedTimer timer;
	std::latch threadsWaiting{ 2 };
	std::latch start{ 1 };
	const auto runStage = [&](int scaleEighths, DecodedImage& image, TimedStage& stage) {
		threadsWaiting.count_down();
		start.wait();
		image = stageImage(encoded, scaleEighths);
		stage = image.image.isNull() ? TimedStage{ .error = image.error } : TimedStage{ .ms = static_cast<double>(timer.nsecsElapsed()) / 1e6 };
	};
	{
		const std::jthread previewThread{ [&] { runStage(PreviewScaleEighths, previewImage, preview); } };
		const std::jthread fullThread{ [&] { runStage(FullScaleEighths, fullImage, full); } };
		threadsWaiting.wait();
		timer.start();
		start.count_down();
	}
	return { preview, full };
}

struct Sample
{
	int pass = 0;
	size_t file = 0;
	double readMs = -1;
	double fullAloneMs = -1;
	double previewAloneMs = -1;
	double previewAtOnceMs = -1; // the stages started together: each from their common start
	double fullAtOnceMs = -1;
	QString error;
};

enum class Setup { FullAlone, PreviewAlone, AtOnce };

// The read, then the three setups in a new random order
Sample timeFile(const JpegFile& file, size_t index, int pass, std::mt19937& random)
{
	Sample sample{ .pass = pass, .file = index };
	EncodedImage encoded;
	sample.readMs = timedMs([&] { encoded = readEncodedImage(file.path, RawRendering::EmbeddedPreview); });
	if (!encoded.error.isEmpty())
	{
		sample.error = encoded.error;
		return sample;
	}

	const auto record = [&sample](const TimedStage& stage, double& ms) {
		ms = stage.ms;
		if (sample.error.isEmpty())
			sample.error = stage.error;
	};
	std::array setups{ Setup::FullAlone, Setup::PreviewAlone, Setup::AtOnce };
	std::ranges::shuffle(setups, random);
	for (const Setup setup : setups)
	{
		switch (setup)
		{
		case Setup::FullAlone:
			record(timeStage(encoded, FullScaleEighths), sample.fullAloneMs);
			break;
		case Setup::PreviewAlone:
			record(timeStage(encoded, PreviewScaleEighths), sample.previewAloneMs);
			break;
		case Setup::AtOnce:
		{
			const auto [preview, full] = timeStagesAtOnce(encoded);
			record(preview, sample.previewAtOnceMs);
			record(full, sample.fullAtOnceMs);
			break;
		}
		}
	}
	return sample;
}

QString resultsCsv(const std::vector<Sample>& samples, const std::vector<JpegFile>& files)
{
	QString csv = "pass,file,upright_width,upright_height,encoded_bytes,bits_per_pixel,read_ms,full_alone_ms,preview_alone_ms,preview_at_once_ms,"
		"full_at_once_ms,error\n";
	for (const Sample& sample : samples)
	{
		const JpegFile& file = files[sample.file];
		const QStringList fields{
			QString::number(sample.pass),
			csvField(file.name),
			QString::number(file.uprightSize.width()),
			QString::number(file.uprightSize.height()),
			QString::number(file.encodedBytes),
			QString::number(file.bitsPerPixel(), 'f', 2),
			QString::number(sample.readMs, 'f', 3),
			QString::number(sample.fullAloneMs, 'f', 3),
			QString::number(sample.previewAloneMs, 'f', 3),
			QString::number(sample.previewAtOnceMs, 'f', 3),
			QString::number(sample.fullAtOnceMs, 'f', 3),
			csvField(sample.error),
		};
		csv += fields.join(',') + '\n';
	}
	return csv;
}

// Per file: the medians over passes, and the widest pass range of the decode timings, in % of its median. Failed samples are left out.
QString fileTable(const std::vector<Sample>& samples, const std::vector<JpegFile>& files)
{
	struct Timings
	{
		std::vector<double> read, fullAlone, previewAlone, previewAtOnce, fullAtOnce;
		size_t failed = 0;
	};
	std::vector<Timings> perFile(files.size());
	for (const Sample& sample : samples)
	{
		Timings& timings = perFile[sample.file];
		if (!sample.error.isEmpty())
		{
			++timings.failed;
			continue;
		}
		timings.read.push_back(sample.readMs);
		timings.fullAlone.push_back(sample.fullAloneMs);
		timings.previewAlone.push_back(sample.previewAloneMs);
		timings.previewAtOnce.push_back(sample.previewAtOnceMs);
		timings.fullAtOnce.push_back(sample.fullAtOnceMs);
	}

	constexpr int NameWidth = 34;
	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9 %10 %11 %12 %13 %14 %15\n")
		.arg("file", -NameWidth).arg("upright", 11).arg("MP", 5).arg("MB", 6).arg("bpp", 5).arg("read", 7).arg("full", 7).arg("ms/MP", 5)
		.arg("preview", 7).arg("both:pv", 7).arg("both:fl", 7).arg("delay", 6).arg("sooner", 7).arg("spread", 6).arg("failed", 6);
	for (size_t i = 0; i < files.size(); ++i)
	{
		const JpegFile& file = files[i];
		const Timings& timings = perFile[i];
		// The name stays out of the arg() chain: each arg() also replaces markers such as "%5" in the text already inserted
		table += file.name.left(NameWidth).leftJustified(NameWidth) + ' ';
		const QString traits = QStringLiteral("%1 %2 %3 %4 ")
			.arg(QStringLiteral("%1x%2").arg(file.uprightSize.width()).arg(file.uprightSize.height()), 11)
			.arg(file.megapixels(), 5, 'f', 1).arg(static_cast<double>(file.encodedBytes) / 1e6, 6, 'f', 2).arg(file.bitsPerPixel(), 5, 'f', 2);
		if (timings.read.empty())
		{
			table += traits + QStringLiteral("every pass failed\n");
			continue;
		}

		const double fullAlone = median(timings.fullAlone);
		const double previewAtOnce = median(timings.previewAtOnce);
		const double fullAtOnce = median(timings.fullAtOnce);
		// The decodes only: a warm read's range, relative to its short median, would swamp theirs
		double spread = 0;
		for (const std::vector<double>* values : { &timings.fullAlone, &timings.previewAlone, &timings.previewAtOnce, &timings.fullAtOnce })
			spread = std::max(spread, (*std::ranges::max_element(*values) - *std::ranges::min_element(*values)) / median(*values) * 100);
		table += traits + QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9 %10\n")
			.arg(median(timings.read), 7, 'f', 1).arg(fullAlone, 7, 'f', 1).arg(fullAlone / file.megapixels(), 5, 'f', 1)
			.arg(median(timings.previewAlone), 7, 'f', 1).arg(previewAtOnce, 7, 'f', 1).arg(fullAtOnce, 7, 'f', 1)
			.arg(fullAtOnce - fullAlone, 6, 'f', 1).arg(fullAlone - previewAtOnce, 7, 'f', 1).arg(QString::number(spread, 'f', 0) + '%', 6)
			.arg(static_cast<qulonglong>(timings.failed), 6);
	}
	return table;
}

} // namespace

int runViewerPreviewBenchmark(const ViewerPreviewOptions& options)
{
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

	const int pinnedProcessors = options.pinned ? pinToPerformanceCores() : 0;

	ProgressLine progress;
	const std::vector<QString> paths = collectFiles(options.paths);
	const std::vector<QString> fileNames = distinctFileNames(paths);
	std::vector<JpegFile> files;
	QString skipped;
	for (size_t i = 0; i < paths.size(); ++i)
	{
		progress.show(QStringLiteral("Probing %1/%2: %3").arg(i + 1).arg(paths.size()).arg(fileNames[i]));
		if (auto file = probeJpeg(paths[i]))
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
		fprintf(stderr, "No JPEG the viewer previews\n%s", qUtf8Printable(skipped));
		return EXIT_FAILURE;
	}

	const unsigned seed = std::random_device{}();
	std::mt19937 random{ seed };

	const QString procedure = QStringLiteral("timed passes: %1, after a probe pass that read every file and decoded it whole and at %2/8; per pass the files "
		"in a new random order, per file the read, then the setups in a new random order; reads %3; seed %4")
		.arg(options.passes).arg(PreviewScaleEighths)
		.arg(options.cold ? QStringLiteral("cold, each file's cached pages purged before its read") : QStringLiteral("from the file cache")).arg(seed);
	const QString conditions = QStringLiteral("Conditions: %1; %2; Qt %3\n").arg(buildAndPinningConditions(pinnedProcessors), procedure, qVersion());
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	std::vector<Sample> samples;
	for (int pass = 1; pass <= options.passes; ++pass)
	{
		const QString passName = QStringLiteral("Pass %1/%2").arg(pass).arg(options.passes);
		QElapsedTimer timer;
		timer.start();
		std::vector<size_t> order(files.size());
		for (size_t i = 0; i < order.size(); ++i)
			order[i] = i;
		std::ranges::shuffle(order, random);
		for (size_t i = 0; i < order.size(); ++i)
		{
			const JpegFile& file = files[order[i]];
			progress.show(QStringLiteral("%1: %2/%3, %4").arg(passName).arg(i + 1).arg(order.size()).arg(QFileInfo{ file.path }.fileName()));
			if (options.cold)
			{
				if (const QString error = purgeSystemFileCache({ file.path }); !error.isEmpty())
				{
					progress.clear();
					fprintf(stderr, "%s\n", qUtf8Printable(error));
					return EXIT_FAILURE;
				}
			}
			samples.push_back(timeFile(file, order[i], pass, random));
		}
		progress.clear();
		printf("%s: %zu files, %.1f s\n", qUtf8Printable(passName), files.size(), static_cast<double>(timer.elapsed()) / 1000);
		fflush(stdout);
	}

	QString summary = conditions;
	if (!skipped.isEmpty())
		summary += "\nSkipped:\n" + skipped;
	summary += QStringLiteral("\nMedians over the passes, ms. Each stage is decoded, then turned upright, as the viewer delivers it. full and preview "
		"(%1/8): each alone. both:pv and both:fl: started together on two threads, each from their common start. delay: both:fl - full. sooner: full - "
		"both:pv, how much earlier the preview shows than the full image would without it. ms/MP: full per upright megapixel. spread: the widest pass range "
		"of the four decode timings, in % of its median.\n\n").arg(PreviewScaleEighths);
	summary += fileTable(samples, files);

	writeTextFile(out.filePath("results.csv"), resultsCsv(samples, files));
	writeTextFile(out.filePath("summary.txt"), summary);
	printf("\n%s", qUtf8Printable(summary));
	return EXIT_SUCCESS;
}
