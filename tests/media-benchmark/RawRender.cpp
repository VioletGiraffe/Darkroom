#include "RawRender.h"
#include "BenchmarkCommon.h"
#include "ImageDecoding/ImageDecoding.h"
#include "ImageDecoding/LibRawDecoder.h"

DISABLE_COMPILER_WARNINGS
#include <libraw/libraw.h>
RESTORE_COMPILER_WARNINGS
#include <omp.h> // MSVC without /openmp: links vcomp, or vcompd under _DEBUG, the runtime raw_r.lib or raw_rd.lib links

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
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <memory>
#include <random>
#include <span>
#include <utility>
#include <vector>

using namespace ImageDecoding;

namespace {

using CodeTable = std::array<uint8_t, 65536>; // indexed by LibRaw's 16-bit output, as decodeRaw()'s tone curve table

constexpr std::array Renderings{ RawRendering::HalfSize, RawRendering::Full };

QString renderingName(RawRendering rendering)
{
	return rendering == RawRendering::HalfSize ? QStringLiteral("half") : QStringLiteral("full");
}

struct LibRawTiming
{
	double unpackMs = -1;
	double ms = -1;   // unpack through the copy out
	QSize outputSize; // as stored
	QString error;
};

// decodeRaw()'s LibRaw stages: unpack, dcraw_process and the copy into 8-bit codes. The parse in open_buffer stays outside the clock.
LibRawTiming timeLibRaw(const QByteArray& file, RawRendering rendering, const CodeTable& toCodes)
{
	const auto raw = std::make_unique<LibRaw>(); // heap: a LibRaw instance is hundreds of KB
	configureLibRawRendering(*raw, rendering);
	if (const int result = raw->open_buffer(file.constData(), static_cast<size_t>(file.size())); result != LIBRAW_SUCCESS)
		return { .error = QString::fromLatin1(LibRaw::strerror(result)) };

	LibRawTiming timing;
	std::vector<uint8_t> codes;
	QElapsedTimer timer;
	timer.start();
	int result = raw->unpack();
	timing.unpackMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
	if (result == LIBRAW_SUCCESS)
		result = raw->dcraw_process();
	if (result != LIBRAW_SUCCESS)
		return { .error = QString::fromLatin1(LibRaw::strerror(result)) };

	const int width = raw->imgdata.sizes.width, height = raw->imgdata.sizes.height, colors = raw->imgdata.idata.colors;
	const size_t pixels = static_cast<size_t>(width) * static_cast<size_t>(height);
	codes.resize(pixels * static_cast<size_t>(colors));
	uint8_t* code = codes.data();
	for (const auto& pixel : std::span{ raw->imgdata.image, pixels })
	{
		for (int c = 0; c < colors; ++c)
			*code++ = toCodes[pixel[c]];
	}
	timing.ms = static_cast<double>(timer.nsecsElapsed()) / 1e6;
	timing.outputSize = { width, height };
	return timing;
}

struct ViewerTiming
{
	double ms = -1;
	QString error;
};

// The viewer's final stage: decode(), then turned upright. The image is destroyed outside the clock: the viewer hands it on.
ViewerTiming timeViewer(const EncodedImage& encoded, const DecodedRawPreviewSource& decodedPreview)
{
	DecodedImage decoded;
	const double ms = timedMs([&] {
		decoded = ImageDecoding::decode(encoded, {}, decodedPreview); // qualified: libraw.h declares a global struct decode
		if (!decoded.image.isNull())
			applyOrientation(decoded.image, decoded.orientation);
	});
	return decoded.image.isNull() ? ViewerTiming{ .error = decoded.error } : ViewerTiming{ .ms = ms };
}

struct Sample
{
	int pass = 0;
	size_t file = 0;
	RawRendering rendering = RawRendering::HalfSize;
	LibRawTiming libRaw;
	ViewerTiming viewer;

	[[nodiscard]] QString error() const { return libRaw.error.isEmpty() ? viewer.error : libRaw.error; }
};

QString resultsCsv(const std::vector<Sample>& samples, const std::vector<QString>& fileNames)
{
	QString csv = "pass,file,rendering,width,height,libraw_unpack_ms,libraw_ms,viewer_ms,error\n";
	for (const Sample& sample : samples)
	{
		const QStringList fields{
			QString::number(sample.pass),
			csvField(fileNames[sample.file]),
			renderingName(sample.rendering),
			QString::number(sample.libRaw.outputSize.width()),
			QString::number(sample.libRaw.outputSize.height()),
			QString::number(sample.libRaw.unpackMs, 'f', 3),
			QString::number(sample.libRaw.ms, 'f', 3),
			QString::number(sample.viewer.ms, 'f', 3),
			csvField(sample.error()),
		};
		csv += fields.join(',') + '\n';
	}
	return csv;
}

// Per file and rendering: the medians over passes, and the widest pass range of the two renders, in % of its median. Failed samples are left out.
QString fileTable(const std::vector<Sample>& samples, const std::vector<QString>& fileNames)
{
	struct Timings
	{
		std::vector<double> unpack, libRaw, viewer;
		QSize outputSize;
		size_t failed = 0;
		QString error;
	};
	// Indexed by file * 2 + rendering
	std::vector<Timings> perRow(fileNames.size() * Renderings.size());
	for (const Sample& sample : samples)
	{
		Timings& timings = perRow[sample.file * Renderings.size() + (sample.rendering == RawRendering::HalfSize ? 0 : 1)];
		if (const QString error = sample.error(); !error.isEmpty())
		{
			++timings.failed;
			timings.error = error;
			continue;
		}
		timings.unpack.push_back(sample.libRaw.unpackMs);
		timings.libRaw.push_back(sample.libRaw.ms);
		timings.viewer.push_back(sample.viewer.ms);
		timings.outputSize = sample.libRaw.outputSize;
	}

	constexpr int NameWidth = 44;
	QString table = QStringLiteral("%1 %2 %3 %4 %5 %6 %7 %8 %9\n").arg("file", -NameWidth).arg("render", 6).arg("output", 11).arg("unpack", 7)
		.arg("LibRaw", 7).arg("viewer", 7).arg("v-L", 6).arg("spread", 6).arg("failed", 6);
	for (size_t row = 0; row < perRow.size(); ++row)
	{
		const Timings& timings = perRow[row];
		if (timings.libRaw.empty() && timings.failed == 0)
			continue; // its read failed: listed as skipped
		// The name stays out of the arg() chain: each arg() also replaces markers such as "%5" in the text already inserted
		table += fileNames[row / Renderings.size()].left(NameWidth).leftJustified(NameWidth) + ' '
			+ QStringLiteral("%1 ").arg(renderingName(Renderings[row % Renderings.size()]), 6);
		if (timings.libRaw.empty())
		{
			table += QStringLiteral("every pass failed: %1\n").arg(timings.error);
			continue;
		}

		const double libRaw = median(timings.libRaw);
		const double viewer = median(timings.viewer);
		double spread = 0;
		for (const std::vector<double>* values : { &timings.libRaw, &timings.viewer })
			spread = std::max(spread, (*std::ranges::max_element(*values) - *std::ranges::min_element(*values)) / median(*values) * 100);
		table += QStringLiteral("%1 %2 %3 %4 %5 %6 %7\n")
			.arg(QStringLiteral("%1x%2").arg(timings.outputSize.width()).arg(timings.outputSize.height()), 11)
			.arg(median(timings.unpack), 7, 'f', 0).arg(libRaw, 7, 'f', 0).arg(viewer, 7, 'f', 0).arg(viewer - libRaw, 6, 'f', 0)
			.arg(QString::number(spread, 'f', 0) + '%', 6).arg(static_cast<qulonglong>(timings.failed), 6);
	}
	return table;
}

enum class Setup { LibRawHalf, LibRawFull, ViewerHalf, ViewerFull };

} // namespace

int runRawRenderBenchmark(const RawRenderOptions& options)
{
	QDir out{ options.outFolder };
	if (!out.mkpath("."))
	{
		fprintf(stderr, "Cannot create %s\n", qUtf8Printable(out.path()));
		return EXIT_FAILURE;
	}

	const int pinnedProcessors = options.pinned ? pinToPerformanceCores() : 0;
	// The OpenMP runtime's default counts every logical processor, whatever the process's affinity
	if (pinnedProcessors > 0)
		omp_set_num_threads(pinnedProcessors);

	std::vector<QString> paths;
	QString skipped;
	for (const QString& path : collectFiles(options.paths))
	{
		if (rawFileSuffixes().contains(QFileInfo{ path }.suffix().toLower()))
			paths.push_back(path);
		else
			skipped += QStringLiteral("  %1: not a camera raw\n").arg(QFileInfo{ path }.fileName());
	}
	if (paths.empty())
	{
		fprintf(stderr, "No camera raw\n%s", qUtf8Printable(skipped));
		return EXIT_FAILURE;
	}
	const std::vector<QString> fileNames = distinctFileNames(paths);

	CodeTable toCodes{};
	for (size_t i = 0; i < toCodes.size(); ++i)
		toCodes[i] = static_cast<uint8_t>(std::lround(255.0 * std::pow(static_cast<double>(i) / 65535.0, 1 / 2.2)));

	const unsigned seed = std::random_device{}();
	std::mt19937 random{ seed };

	const QString procedure = QStringLiteral("LibRaw %1 with %2 OpenMP threads; timed passes: %3 per file, the file's passes in a row after its untimed "
		"read and preview decode; per pass the four renders in a new random order; seed %4")
		.arg(LibRaw::version()).arg(omp_get_max_threads()).arg(options.passes).arg(seed);
	const QString conditions = QStringLiteral("Conditions: %1; %2; Qt %3\n").arg(buildAndPinningConditions(pinnedProcessors), procedure, qVersion());
	printf("%s", qUtf8Printable(conditions));
	fflush(stdout);

	ProgressLine progress;
	std::vector<Sample> samples;
	for (size_t file = 0; file < paths.size(); ++file)
	{
		const QString fileProgress = QStringLiteral("%1/%2, %3").arg(file + 1).arg(paths.size()).arg(fileNames[file]);
		progress.show("Reading " + fileProgress);
		// One read serves both renderings: they differ only in rawRendering
		EncodedImage preview;
		EncodedImage encoded = readEncodedImage(paths[file], RawRendering::HalfSize, [&preview](EncodedImage rawPreview, QSize) {
			preview = std::move(rawPreview);
			return true;
		});
		if (!encoded.error.isEmpty())
		{
			skipped += QStringLiteral("  %1: %2\n").arg(fileNames[file], encoded.error);
			continue;
		}
		EncodedImage encodedFull = encoded;
		encodedFull.rawRendering = RawRendering::Full;

		// As the viewer: its preview task decodes the read's preview, which the rendering then reuses; without one, decode() looks in the whole file
		const DecodedImage decodedPreview = preview.bytes.isEmpty() ? DecodedImage{} : decodeRawPreview(preview, {});
		const DecodedRawPreviewSource previewSource = preview.bytes.isEmpty() ? DecodedRawPreviewSource{}
			: DecodedRawPreviewSource{ [&decodedPreview] { return decodedPreview; } };

		for (int pass = 1; pass <= options.passes; ++pass)
		{
			progress.show(QStringLiteral("Pass %1/%2: %3").arg(pass).arg(options.passes).arg(fileProgress));
			Sample half{ .pass = pass, .file = file, .rendering = RawRendering::HalfSize };
			Sample full{ .pass = pass, .file = file, .rendering = RawRendering::Full };
			std::array setups{ Setup::LibRawHalf, Setup::LibRawFull, Setup::ViewerHalf, Setup::ViewerFull };
			std::ranges::shuffle(setups, random);
			for (const Setup setup : setups)
			{
				switch (setup)
				{
				case Setup::LibRawHalf: half.libRaw = timeLibRaw(encoded.bytes, RawRendering::HalfSize, toCodes); break;
				case Setup::LibRawFull: full.libRaw = timeLibRaw(encoded.bytes, RawRendering::Full, toCodes); break;
				case Setup::ViewerHalf: half.viewer = timeViewer(encoded, previewSource); break;
				case Setup::ViewerFull: full.viewer = timeViewer(encodedFull, previewSource); break;
				}
			}
			samples.push_back(std::move(half));
			samples.push_back(std::move(full));
		}
		progress.clear();
		printf("%s: done\n", qUtf8Printable(fileProgress));
		fflush(stdout);
	}

	QString summary = conditions;
	if (!skipped.isEmpty())
		summary += "\nSkipped:\n" + skipped;
	summary += "\nMedians over the passes, ms. The file is in memory before every clock starts. LibRaw: decodeRaw()'s LibRaw stages, from unpack "
		"through dcraw_process and the copy into 8-bit codes, the parse in open_buffer untimed. unpack: its unpack alone. viewer: decode() as the image "
		"viewer's final stage runs it, then turned upright; the embedded preview it matches its exposure to is decoded beforehand by decodeRawPreview "
		"with no box, where the viewer's preview task passes the view's. output: LibRaw's rendering as stored. v-L: viewer - LibRaw. spread: the widest pass range of LibRaw and viewer, in % of its median.\n\n";
	summary += fileTable(samples, fileNames);

	writeTextFile(out.filePath("results.csv"), resultsCsv(samples, fileNames));
	writeTextFile(out.filePath("summary.txt"), summary);
	printf("\n%s", qUtf8Printable(summary));
	return EXIT_SUCCESS;
}
