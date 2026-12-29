#include "ImageDecoding/ImageDecoding.h"
#include "ImageDecoding/ColorManagement.h"
#include "ImageDecoding/ImageScaling.h"
#include "ImageDecoding/LibRawDecoder.h"
#include "ImageDecoding/TurboJpegDecoder.h"
#include "EmbeddedMetadata.h" // image-metadata
#include "Exif.h" // image-metadata
#include "Jpeg.h" // image-metadata
#include "TiffPreviews.h" // image-metadata
#include "assert/advanced_assert.h"
#include "buffered_reader.hpp" // thin_io
#include "qt_paths.hpp"        // thin_io
#include "timing/profiler.h"

DISABLE_COMPILER_WARNINGS
#include <QBuffer>
#include <QByteArrayView>
#include <QColorSpace>
#include <QFileInfo>
#include <QIODevice>
#include <QImageReader>
#include <QSize>
#include <QTransform>
#include <QtEndian>
#include <QtMath>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <span>
#include <utility>

namespace ImageDecoding {

// The largest DCT scale worth a reduced decode: above 1/2 every IDCT is scalar, and a reduced decode costs about as much as a full one, or more
static constexpr int HalfSizeEighths = 4;

// A smaller TIFF is read whole when only an upscaled preview fills the tile: the read is short, and the tile sharp
static constexpr uint64_t MinTiffSizeForUpscaledPreview = 16 * 1024 * 1024;
static constexpr int MaxTiffPreviewUpscale = 2;
// Qt's reader refuses a PPM or PGM with a longer side
static constexpr int MaxNetpbmSide = 32767;

static bool isJpeg(QByteArrayView encoded) noexcept
{
	return encoded.startsWith("\xFF\xD8\xFF"); // SOI, then the next marker
}

// Lowercase; empty unless the path has a camera raw's extension
static QString rawFileSuffix(const QString& path)
{
	QString suffix = QFileInfo{ path }.suffix().toLower();
	return isRawFileSuffix(suffix) ? suffix : QString{};
}

static bool hasTiffFileSuffix(const QString& path)
{
	const QString suffix = QFileInfo{ path }.suffix();
	return suffix.compare(QLatin1String{ "tif" }, Qt::CaseInsensitive) == 0 || suffix.compare(QLatin1String{ "tiff" }, Qt::CaseInsensitive) == 0;
}

static size_t readerWindowSize(bool raw) noexcept
{
	return raw ? LibRawReadWindowSize : thin_io::buffered_reader::default_window_size;
}

static thin_io::file::sys_cache_mode readerCacheMode(bool raw) noexcept
{
	return raw ? LibRawReadCacheMode : thin_io::file::sys_cache_mode::CachingEnabled;
}

static EncodedImage readWholeFile(thin_io::buffered_reader& file)
{
	const std::optional<uint64_t> size = file.size();
	if (!size)
		return { .error = QString::fromStdString(thin_io::buffered_reader::text_for_last_error()) };

	QByteArray bytes{ static_cast<qsizetype>(*size), Qt::Uninitialized };
	file.set_pos(0);
	const std::optional<uint64_t> bytesRead = file.read(bytes.data(), *size);
	if (!bytesRead)
		return { .error = QString::fromStdString(thin_io::buffered_reader::text_for_last_error()) };

	bytes.truncate(static_cast<qsizetype>(*bytesRead)); // the file shrank
	return { .bytes = std::move(bytes) };
}

namespace {

// Presents a TIFF file as if its first IFD were the one at ifdOffset, without copying the file: only the header's first-IFD offset,
// its bytes 4 to 7, reads differently. QImageReader decodes that IFD's image. It can jump to the IFDs chained after it, but never to a SubIFD.
// Not a QBuffer subclass: Qt's TIFF plugin reads a QBuffer's data directly, past readData().
class TiffFromIfdDevice final : public QIODevice
{
public:
	// tiff must outlive the device
	TiffFromIfdDevice(const QByteArray& tiff, uint32_t ifdOffset)
		: _tiff{ tiff }
	{
		if (tiff.startsWith("II"))
			qToLittleEndian(ifdOffset, _firstIfdField.data());
		else
			qToBigEndian(ifdOffset, _firstIfdField.data());
		open(QIODevice::ReadOnly | QIODevice::Unbuffered); // the data is in memory already
	}

	[[nodiscard]] qint64 size() const override { return _tiff.size(); }

	bool seek(qint64 pos) override
	{
		if (pos < 0 || pos > _tiff.size() || !QIODevice::seek(pos))
			return false;
		_readPos = pos;
		return true;
	}

protected:
	qint64 readData(char* data, qint64 maxSize) override
	{
		constexpr qint64 fieldPos = 4;
		const qint64 count = std::min<qint64>(maxSize, _tiff.size() - _readPos);
		std::copy_n(_tiff.constData() + _readPos, count, data);
		const qint64 fieldSize = std::ssize(_firstIfdField);
		for (qint64 pos = std::max(_readPos, fieldPos); pos < std::min(_readPos + count, fieldPos + fieldSize); ++pos)
			data[pos - _readPos] = _firstIfdField[static_cast<size_t>(pos - fieldPos)];
		_readPos += count;
		return count;
	}

	qint64 writeData(const char*, qint64) override { return -1; }

private:
	const QByteArray& _tiff;
	std::array<char, sizeof(uint32_t)> _firstIfdField{};
	qint64 _readPos = 0;
};

} // namespace

static DecodedImage readWithQt(QIODevice& device)
{
	QImageReader reader(&device); // A format hint would suppress content detection.

	DecodedImage decoded{ .format = reader.format() };
	decoded.image = reader.read();
	if (decoded.image.isNull())
		decoded.error = reader.errorString();
	else
	{
		decoded.orientation = reader.transformation();
		// The profile as Qt parsed it from the file, or one Qt describes the file's color chunks with, such as PNG's gAMA
		decoded.iccProfile = decoded.image.colorSpace().iccProfile();
		decoded.animated = reader.supportsAnimation();
	}
	return decoded;
}

static DecodedImage decodeWithQt(const QByteArray& encoded)
{
	const std::optional<ImageMetadata::TiffFullSizeImage> behindPreview = ImageMetadata::findTiffImageBehindPreview(ImageMetadata::rangeReaderOf(encoded));
	if (behindPreview)
	{
		TiffFromIfdDevice device{ encoded, behindPreview->ifdOffset };
		DecodedImage decoded = readWithQt(device);
		if (!decoded.image.isNull())
		{
			decoded.orientation = behindPreview->orientation;
			return decoded;
		}
	}

	QBuffer buffer;
	buffer.setData(encoded);
	buffer.open(QIODevice::ReadOnly);
	DecodedImage decoded = readWithQt(buffer);
	decoded.embeddedPreview = behindPreview && !decoded.image.isNull();
	if (const auto orientation = ImageMetadata::pngOrWebPOrientation(encoded))
		decoded.orientation = *orientation;
	return decoded;
}

// Reads from file, which must outlive the reader. A failed read returns nothing.
static ImageMetadata::FileRangeReader rangeReaderOf(thin_io::buffered_reader& file)
{
	// Reads are cut at the file's end before they allocate: a TIFF's fields can state any length
	return [&file, fileSize = file.size().value_or(0)](int64_t offset, qsizetype size) {
		if (offset < 0 || static_cast<uint64_t>(offset) >= fileSize || size <= 0)
			return QByteArray{};

		QByteArray bytes{ static_cast<qsizetype>(std::min(static_cast<uint64_t>(size), fileSize - static_cast<uint64_t>(offset))), Qt::Uninitialized };
		file.set_pos(static_cast<uint64_t>(offset));
		bytes.truncate(static_cast<qsizetype>(file.read(bytes.data(), static_cast<uint64_t>(bytes.size())).value_or(0)));
		return bytes;
	};
}

// Parses the header straight from the reader's windows: a window larger than any segment always lets the parse go on.
// Empty unless a frame header precedes the image data.
static QSize readJpegUprightSize(thin_io::buffered_reader& file)
{
	assert_and_return_r(file.window_size() > static_cast<size_t>(ImageMetadata::MaxJpegSegmentSize), {});

	ImageMetadata::JpegUprightSizeReader reader;
	for (;;)
	{
		file.set_pos(static_cast<uint64_t>(reader.position()));
		const std::optional<std::span<const std::byte>> window = file.peek(file.window_size());
		if (!window)
			return {};

		const ImageMetadata::JpegUprightSizeRead read = reader.read(QByteArrayView{ window->data(), static_cast<qsizetype>(window->size()) });
		if (read.requiredSize == 0)
			return read.size;
		if (window->size() < file.window_size()) // the file ends inside its header
			return {};
	}
}

// orientation replaces what Qt reads
static QSize readUprightSizeWithQt(const QString& path, std::optional<QImageIOHandler::Transformations> orientation)
{
	QImageReader reader{ path };
	reader.setDecideFormatFromContent(true); // as decodeWithQt, which gives no format hint
	const QSize stored = reader.size();
	return orientation.value_or(reader.transformation()).testFlag(QImageIOHandler::TransformationRotate90) ? stored.transposed() : stored;
}

// What the read established replaces what decoding found
static DecodedImage withEncodedMetadata(DecodedImage decoded, const EncodedImage& encoded)
{
	if (!encoded.format.isEmpty())
		decoded.format = encoded.format;
	if (encoded.orientation) // set with an embedded preview only
	{
		decoded.orientation = *encoded.orientation;
		decoded.embeddedPreview = true;
	}
	if (encoded.adobeRgb && decoded.iccProfile.isEmpty() && !decoded.image.isNull())
		decoded.iccProfile = adobeRgbIccProfile();
	return decoded;
}

// The smallest by byte length of a TIFF file's embedded previews that, turned upright, coversBoxWithMargin() of uprightBox.
// When none does, and file is at least MinTiffSizeForUpscaledPreview: the one with the most pixels that coversBoxUpscaled() by
// MaxTiffPreviewUpscale at most.
// Empty when there is neither, or file is not a TIFF.
// A bitmap preview is returned as a PPM or PGM.
// The preview is given no profile, whatever the TIFF's own: Helicon Focus 9.0.8, Lightroom Classic 7.4 and Capture One 12 write sRGB
// previews into Adobe RGB TIFFs. Capture One 3.7 and 10 do not: their previews' colors come out less saturated.
static std::optional<EncodedImage> readTiffPreview(thin_io::buffered_reader& file, QSize uprightBox)
{
	const ImageMetadata::FileRangeReader readRange = rangeReaderOf(file);
	ImageMetadata::TiffPreviews previews = ImageMetadata::findTiffPreviews(readRange);
	const bool turned = previews.orientation.testFlag(QImageIOHandler::TransformationRotate90);
	const QSize storedBox = turned ? uprightBox.transposed() : uprightBox;
	const QSize uprightFullSize = turned ? previews.fullSize.transposed() : previews.fullSize;
	const auto readFirstCovering = [&](const auto& coversBox) -> std::optional<EncodedImage> {
		for (const ImageMetadata::TiffPreview& preview : previews.images)
		{
			const bool bitmap = preview.bitmapSamples != 0;
			if (!coversBox(preview.size, storedBox) || (bitmap && std::max(preview.size.width(), preview.size.height()) > MaxNetpbmSide))
				continue;

			QByteArray bytes = readRange(preview.offset, static_cast<qsizetype>(preview.length));
			if (bitmap)
			{
				if (bytes.size() == preview.length)
				{
					return EncodedImage{ .bytes = bitmapAsNetpbm(preview.size, preview.bitmapSamples, bytes), .format = "tiff", .orientation = previews.orientation,
						.uprightFullSize = uprightFullSize };
				}
				continue;
			}

			QByteArray jpeg = ImageMetadata::jpegWithTables(preview.jpegTables, std::move(bytes));
			// The TIFF states the size apart from the JPEG
			const std::optional<ImageMetadata::JpegTraits> traits = isJpeg(jpeg) ? ImageMetadata::readJpegTraits(jpeg) : std::nullopt;
			if (traits && coversBox(traits->storedSize, storedBox))
				return EncodedImage{ .bytes = std::move(jpeg), .format = "tiff", .orientation = previews.orientation, .uprightFullSize = uprightFullSize };
		}
		return std::nullopt;
	};

	std::ranges::stable_sort(previews.images, {}, &ImageMetadata::TiffPreview::length);
	if (std::optional<EncodedImage> preview = readFirstCovering(coversBoxWithMargin); preview || file.size().value_or(0) < MinTiffSizeForUpscaledPreview)
		return preview;

	std::ranges::stable_sort(previews.images, std::greater{}, [](const ImageMetadata::TiffPreview& preview) {
		return int64_t{ preview.size.width() } * preview.size.height();
	});
	return readFirstCovering([](QSize size, QSize box) { return coversBoxUpscaled(size, box, MaxTiffPreviewUpscale); });
}

// uprightPreviewBox, for EmbeddedPreview: the box readEncodedImageForBox() picks a preview for
static EncodedImage readEncoded(const QString& path, RawRendering rawRendering, const RawPreviewHandler& onRawPreview, QSize uprightPreviewBox)
{
	const QString rawSuffix = rawFileSuffix(path);
	const bool raw = !rawSuffix.isEmpty();
	thin_io::buffered_reader file{ readerWindowSize(raw) };
	if (!file.open(thin_io::native_path(path).data(), readerCacheMode(raw)))
		return { .error = QString::fromStdString(thin_io::buffered_reader::text_for_last_error()) };

	if (!raw)
	{
		// By suffix: a look at the content would read the start of every other file twice
		if (!uprightPreviewBox.isEmpty() && hasTiffFileSuffix(path))
		{
			if (std::optional<EncodedImage> preview = readTiffPreview(file, uprightPreviewBox))
				return std::move(*preview);
		}
		return readWholeFile(file);
	}

	QSize uprightFullSize;
	if (rawRendering == RawRendering::EmbeddedPreview)
	{
		if (std::optional<EncodedImage> preview = readRawPreview(file, rawRendering, uprightFullSize, uprightPreviewBox))
		{
			preview->format = rawSuffix.toLatin1();
			preview->uprightFullSize = uprightFullSize;
			return std::move(*preview);
		}
	}
	else if (onRawPreview)
	{
		QSize uprightRenderSize;
		// A preview that fails to read is skipped: the whole file's read reports the error
		// The largest: the viewer shows it first, and the rendering's exposure is matched to it
		if (std::optional<EncodedImage> preview = readRawPreview(file, rawRendering, uprightRenderSize, {}); preview && preview->error.isEmpty())
		{
			preview->format = rawSuffix.toLatin1();
			if (!onRawPreview(std::move(*preview), uprightRenderSize))
				return {};
		}
	}

	EncodedImage encoded = readWholeFile(file);
	encoded.rawRendering = rawRendering == RawRendering::EmbeddedPreview ? RawRendering::HalfSize : rawRendering;
	encoded.format = rawSuffix.toLatin1();
	encoded.uprightFullSize = uprightFullSize;
	return encoded;
}

EncodedImage readEncodedImage(const QString& path, RawRendering rawRendering)
{
	return readEncoded(path, rawRendering, {}, {});
}

EncodedImage readEncodedImage(const QString& path, RawRendering rawRendering, const RawPreviewHandler& onRawPreview)
{
	return readEncoded(path, rawRendering, onRawPreview, {});
}

bool coversBoxWithMargin(QSize size, QSize box) noexcept
{
	return !size.isEmpty() && (2 * size.width() >= 3 * box.width() || 2 * size.height() >= 3 * box.height());
}

bool coversBoxUpscaled(QSize size, QSize box, int maxUpscale) noexcept
{
	return !size.isEmpty() && (maxUpscale * size.width() >= box.width() || maxUpscale * size.height() >= box.height());
}

QByteArray bitmapAsNetpbm(QSize size, int samples, QByteArrayView pixels)
{
	assert_r((samples == 1 || samples == 3) && pixels.size() == qsizetype{ size.width() } * size.height() * samples);
	const QByteArray header = (samples == 3 ? "P6\n" : "P5\n") + QByteArray::number(size.width()) + ' ' + QByteArray::number(size.height()) + "\n255\n";
	return header + pixels;
}

EncodedImage readEncodedImageForBox(const QString& path, QSize uprightBox)
{
	return readEncoded(path, RawRendering::EmbeddedPreview, {}, uprightBox);
}

DecodedImage decode(const EncodedImage& encoded, const RawRenderProgressHandler& onRawProgress, const DecodedRawPreviewSource& decodedRawPreview)
{
	DecodedImage decoded = !encoded.error.isEmpty() ? DecodedImage{ .error = encoded.error }
		: encoded.rawRendering                     ? decodeRaw(encoded.bytes, *encoded.rawRendering, onRawProgress, decodedRawPreview)
		                                           : decode(encoded.bytes);
	return withEncodedMetadata(std::move(decoded), encoded);
}

DecodedImage decode(const QByteArray& encoded)
{
	if (isJpeg(encoded))
	{
		if (std::optional<DecodedImage> decoded = decodeJpeg(encoded))
			return std::move(*decoded);
	}
	return decodeWithQt(encoded);
}

int imageCount(const EncodedImage& encoded)
{
	if (encoded.rawRendering)
		return rawFrameCount(encoded.bytes);
	if (isJpeg(encoded.bytes))
		return 1;
	// Qt reads an animated PNG as its first image
	if (const int pngFrames = ImageMetadata::pngFrameCount(encoded.bytes); pngFrames > 0)
		return pngFrames;
	// Qt also counts a TIFF's reduced-resolution images
	if (const int tiffPages = ImageMetadata::tiffPageCount(encoded.bytes); tiffPages > 0)
		return tiffPages;

	QBuffer buffer;
	buffer.setData(encoded.bytes);
	buffer.open(QIODevice::ReadOnly);
	return std::max(1, QImageReader{ &buffer }.imageCount());
}

QSize readReducibleJpegUprightSize(const EncodedImage& encoded)
{
	if (!encoded.error.isEmpty() || encoded.rawRendering || !isJpeg(encoded.bytes))
		return {};

	// DCT-based sequential, not hierarchical, Huffman-coded, among the JPEGs decodeJpeg() does not leave to Qt
	const std::optional<ImageMetadata::JpegTraits> traits = ImageMetadata::readJpegTraits(encoded.bytes);
	if (!traits || traits->storedSize.isEmpty() || traits->precision != 8 || (traits->components.size() != 1 && traits->components.size() != 3)
		|| traits->hierarchical || traits->progressive || traits->arithmetic || traits->lossless)
		return {};

	const QImageIOHandler::Transformations orientation = encoded.orientation ? *encoded.orientation : ImageMetadata::readJpegExif(encoded.bytes).orientation;
	return orientation.testFlag(QImageIOHandler::TransformationRotate90) ? traits->storedSize.transposed() : traits->storedSize;
}

int fittedScaleEighths(QSize uprightSize, QSize uprightBox)
{
	assert_and_return_r(!uprightSize.isEmpty(), 8);
	if (uprightBox.isEmpty())
		return 8;

	// Rounded up: a side scaled by n/8 is rounded up too, so the decode covers the fitted image
	const qreal fitScale = std::min((qreal)uprightBox.width() / uprightSize.width(), (qreal)uprightBox.height() / uprightSize.height());
	return std::clamp(qCeil(fitScale * 8), 1, 8);
}

int reducedDecodeScaleEighths(QSize uprightSize, QSize uprightBox)
{
	const int scaleEighths = fittedScaleEighths(uprightSize, uprightBox);
	return scaleEighths <= HalfSizeEighths ? scaleEighths : 8;
}

DecodedImage decodeReduced(const EncodedImage& encoded, int scaleEighths)
{
	std::optional<DecodedImage> decoded = decodeJpeg(encoded.bytes, scaleEighths);
	assert_and_return_r(decoded, decode(encoded));
	return withEncodedMetadata(std::move(*decoded), encoded);
}

int boxDecodeScaleEighths(const EncodedImage& encoded, QSize uprightBox)
{
	const QSize jpegSize = readReducibleJpegUprightSize(encoded);
	return jpegSize.isEmpty() ? 8 : reducedDecodeScaleEighths(jpegSize, uprightBox);
}

DecodedImage decodeForBox(const EncodedImage& encoded, QSize uprightBox, const RawRenderProgressHandler& onRawProgress)
{
	const int scaleEighths = boxDecodeScaleEighths(encoded, uprightBox);
	return scaleEighths < 8 ? decodeReduced(encoded, scaleEighths) : decode(encoded, onRawProgress);
}

QSize uprightFullSize(const EncodedImage& encoded, const DecodedImage& decoded)
{
	if (!encoded.uprightFullSize.isEmpty() || decoded.embeddedPreview)
		return encoded.uprightFullSize;
	if (const QSize jpegSize = readReducibleJpegUprightSize(encoded); !jpegSize.isEmpty())
		return jpegSize;
	return decoded.orientation.testFlag(QImageIOHandler::TransformationRotate90) ? decoded.image.size().transposed() : decoded.image.size();
}

DecodedImage decodeRawPreview(const EncodedImage& preview, QSize uprightBox)
{
	// A DCT-reduced decode averages sRGB codes, which biases the exposure matching: on the camera raw samples by up to 0.09 EV at 1/2, 0.19 EV at 1/4
	const QSize jpegSize = readReducibleJpegUprightSize(preview);
	const bool halfSizeCovers = !jpegSize.isEmpty() && (uprightBox.isEmpty() || fittedScaleEighths(jpegSize, uprightBox) <= HalfSizeEighths);
	return halfSizeCovers ? decodeReduced(preview, HalfSizeEighths) : decode(preview);
}

void applyOrientation(QImage& image, QImageIOHandler::Transformations orientation)
{
	// The flags compose as flips first, then the 90-degree turn
	Qt::Orientations flips;
	if (orientation.testFlag(QImageIOHandler::TransformationMirror))
		flips |= Qt::Horizontal;
	if (orientation.testFlag(QImageIOHandler::TransformationFlip))
		flips |= Qt::Vertical;
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
	image.flip(flips);
#else
	image.mirror(flips.testFlag(Qt::Horizontal), flips.testFlag(Qt::Vertical));
#endif
	if (orientation.testFlag(QImageIOHandler::TransformationRotate90))
		image = image.transformed(QTransform{}.rotate(90));
}

QImage makeThumbnail(const DecodedImage& decoded, QSize boxPx, qreal devicePixelRatio, bool colorManaged)
{
	assert_and_return_r(!decoded.image.isNull() && !boxPx.isEmpty(), {});

	// The orientation and the color conversion are applied after the resize, at thumbnail size
	const QImage& src = decoded.image;
	const bool rotates90 = decoded.orientation.testFlag(QImageIOHandler::TransformationRotate90);
	// At least 1 px: an extreme aspect ratio fits the box at zero width or height
	const QSize orientedSizePx = (rotates90 ? src.size().transposed() : src.size()).scaled(boxPx, Qt::KeepAspectRatio).expandedTo({ 1, 1 });
	QImage thumbnail{ rotates90 ? orientedSizePx.transposed() : orientedSizePx, src.format() };
	{
		PROFILE_SAMPLE("Thumbnail resize");
		if (decoded.embeddedPreview)
			scaleWithImageProcessing(thumbnail, src, {}, ScaleFilter::Auto);
		else
			resizeForDisplay(thumbnail, src, {}, devicePixelRatio, scaleWithImageProcessing);
	}

	if (colorManaged)
		convertToSrgb(thumbnail, decoded.iccProfile);
	applyOrientation(thumbnail, decoded.orientation);
	return thumbnail;
}

QSize readUprightImageSize(const QString& path)
{
	const bool raw = !rawFileSuffix(path).isEmpty();
	thin_io::buffered_reader file{ readerWindowSize(raw) };
	if (!file.open(thin_io::native_path(path).data(), readerCacheMode(raw)))
		return {};
	if (raw)
		return readRawUprightSize(file);

	const std::optional<std::span<const std::byte>> start = file.peek(3);
	if (start && isJpeg(QByteArrayView{ start->data(), static_cast<qsizetype>(start->size()) }))
		return readJpegUprightSize(file);
	if (const auto behindPreview = ImageMetadata::findTiffImageBehindPreview(rangeReaderOf(file)))
		return behindPreview->uprightSize();

	file.set_pos(0);
	const std::optional<std::span<const std::byte>> head = file.peek(file.window_size());
	return readUprightSizeWithQt(path, head ? ImageMetadata::pngOrWebPOrientation(QByteArrayView{ head->data(), static_cast<qsizetype>(head->size()) }) : std::nullopt);
}

} // namespace ImageDecoding
