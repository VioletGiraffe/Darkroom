#include "ImageEncoding/ImageEncoding.h"
#include "ImageMetadata/RawExif.h"
#include "Exif.h" // image-metadata
#include "Xmp.h" // image-metadata
#include "assert/advanced_assert.h"

DISABLE_COMPILER_WARNINGS
#include <QBuffer>
#include <QColorSpace>
#include <QImage>
#include <QImageWriter>
#include <QList>
#include <QMimeDatabase>
#include <QMimeType>
#include <QObject>
#include <QPainter>
#include <QSaveFile>
#include <QSize>
#include <QtGlobal>
#include <turbojpeg.h>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <array>
#include <memory>
#include <utility>

namespace ImageEncoding {

namespace {

constexpr const char* JpegMimeType = "image/jpeg";
constexpr const char* PngMimeType = "image/png";

struct Format
{
	const char* mimeType;
	bool lossy;
};

constexpr std::array Formats{
	Format{ "image/avif", true },
	Format{ "image/bmp", false },
	Format{ "image/heic", true },
	Format{ "image/heif", true },
	Format{ JpegMimeType, true },
	Format{ "image/jxl", true },
	Format{ PngMimeType, false },
	Format{ "image/tiff", false },
	Format{ "image/webp", true },
};

QString notEnoughMemoryError(const QImage& image)
{
	return QObject::tr("Not enough memory to save a %1x%2 image").arg(image.width()).arg(image.height());
}

// image in a layout tj3Compress8() takes: RGB32, RGB888 or Grayscale8. Alpha is composed onto white. Null when out of memory.
QImage jpegCompressibleImage(const QImage& image)
{
	if (image.hasAlphaChannel())
	{
		QImage flattened{ image.size(), QImage::Format_RGB32 };
		if (flattened.isNull())
			return {};
		flattened.fill(Qt::white);
		QPainter{ &flattened }.drawImage(0, 0, image);
		return flattened;
	}

	switch (image.format())
	{
	case QImage::Format_RGB32:
	case QImage::Format_RGB888:
	case QImage::Format_Grayscale8:
		return image;
	case QImage::Format_Grayscale16:
		return image.convertToFormat(QImage::Format_Grayscale8);
	default:
		return image.convertToFormat(QImage::Format_RGB32);
	}
}

// Writes image's resolution into the JFIF header. None for Qt's default, which an image has when its file states none.
void setJfifDensity(tjhandle handle, const QImage& image)
{
	const QSize dotsPerMeter{ image.dotsPerMeterX(), image.dotsPerMeterY() };
	const QImage plain{ 1, 1, QImage::Format_Grayscale8 };
	if (dotsPerMeter == QSize{ plain.dotsPerMeterX(), plain.dotsPerMeterY() })
		return;

	// JFIF holds whole dots per inch or centimeter
	const bool wholePerCentimeter = dotsPerMeter.width() % 100 == 0 && dotsPerMeter.height() % 100 == 0;
	const double unitsPerMeter = wholePerCentimeter ? 100 : 100 / 2.54;
	const int x = qRound(dotsPerMeter.width() / unitsPerMeter), y = qRound(dotsPerMeter.height() / unitsPerMeter);
	constexpr int MaxDensity = 65535;
	if (x < 1 || y < 1 || x > MaxDensity || y > MaxDensity)
		return;

	tj3Set(handle, TJPARAM_DENSITYUNITS, wholePerCentimeter ? 2 : 1);
	tj3Set(handle, TJPARAM_XDENSITY, x);
	tj3Set(handle, TJPARAM_YDENSITY, y);
}

EncodedFile encodeJpeg(const QImage& image, const QByteArray& iccProfile, const EncodingOptions& options)
{
	const QImage source = jpegCompressibleImage(image);
	if (source.isNull())
		return { .error = notEnoughMemoryError(image) };

	const std::unique_ptr<void, decltype(&tj3Destroy)> handle{ tj3Init(TJINIT_COMPRESS), &tj3Destroy };
	const auto error = [&] { return EncodedFile{ .error = QString::fromLocal8Bit(tj3GetErrorStr(handle.get())) }; };
	if (!handle)
		return error();

	const bool gray = source.format() == QImage::Format_Grayscale8;
	const int pixelFormat = gray ? TJPF_GRAY
		: source.format() == QImage::Format_RGB888 ? TJPF_RGB
		: Q_BYTE_ORDER == Q_LITTLE_ENDIAN ? TJPF_BGRX : TJPF_XRGB; // Format_RGB32 is 0xffRRGGBB
	const int chromaSubsampling = options.jpegSubsampling == JpegSubsampling::Chroma444 ? TJSAMP_444 : TJSAMP_420;
	tj3Set(handle.get(), TJPARAM_QUALITY, std::clamp(options.quality, 1, 100));
	tj3Set(handle.get(), TJPARAM_SUBSAMP, gray ? TJSAMP_GRAY : chromaSubsampling);
	tj3Set(handle.get(), TJPARAM_OPTIMIZE, 1);
	if (!options.removeMetadata)
		setJfifDensity(handle.get(), image);
	// tj3SetICCProfile() copies the profile
	if (!iccProfile.isEmpty()
		&& tj3SetICCProfile(handle.get(), reinterpret_cast<unsigned char*>(const_cast<char*>(iccProfile.constData())), static_cast<size_t>(iccProfile.size())) != 0)
		return error();

	unsigned char* jpeg = nullptr;
	size_t jpegSize = 0;
	const int result = tj3Compress8(handle.get(), source.constBits(), source.width(), static_cast<int>(source.bytesPerLine()), source.height(), pixelFormat, &jpeg, &jpegSize);
	const std::unique_ptr<unsigned char, decltype(&tj3Free)> jpegOwner{ jpeg, &tj3Free };
	if (result != 0)
		return error();
	return { .bytes = QByteArray{ reinterpret_cast<const char*>(jpeg), static_cast<qsizetype>(jpegSize) } };
}

// Only image's pixels, palette and color space: QImage has no way to remove a text. Shares image's pixels, so must not outlive it.
QImage withoutMetadata(const QImage& image)
{
	QImage stripped{ image.constBits(), image.width(), image.height(), image.bytesPerLine(), image.format() };
	stripped.setColorTable(image.colorTable());
	stripped.setColorSpace(image.colorSpace());
	return stripped;
}

// Qt's reader takes a PNG's XMP as a text, and its writer would store that text whole. Shares image's pixels, so must not outlive it.
QImage withoutXmpText(const QImage& image)
{
	const QString xmpKey = QString::fromLatin1(ImageMetadata::PngXmpKeyword);
	const QStringList keys = image.textKeys();
	if (!keys.contains(xmpKey))
		return image;

	QImage result = withoutMetadata(image);
	result.setDotsPerMeterX(image.dotsPerMeterX());
	result.setDotsPerMeterY(image.dotsPerMeterY());
	result.setOffset(image.offset());
	for (const QString& key : keys)
	{
		if (key != xmpKey)
			result.setText(key, image.text(key));
	}
	return result;
}

EncodedFile encodeWithQt(const QImage& image, const QByteArray& iccProfile, const EncodingOptions& options)
{
	QImage tagged = options.removeMetadata ? withoutMetadata(image) : withoutXmpText(image);
	if (!tagged.colorSpace().isValid() && !iccProfile.isEmpty())
		tagged.setColorSpace(QColorSpace::fromIccProfile(iccProfile));

	QBuffer encoded;
	encoded.open(QIODevice::WriteOnly);
	QImageWriter writer{ &encoded, QImageWriter::imageFormatsForMimeType(options.mimeType.toLatin1()).value(0) };
	if (isLossy(options.mimeType))
		writer.setQuality(options.quality);
	// LZW: Qt's TIFF writer offers no deflate, and writes uncompressed by default
	if (options.mimeType == QLatin1StringView{ "image/tiff" })
		writer.setCompression(1);
	if (!writer.write(tagged))
		return { .error = writer.errorString() };
	return { .bytes = encoded.data() };
}

} // namespace

QStringList writableMimeTypes()
{
	const QList<QByteArray> qtWritableTypes = QImageWriter::supportedMimeTypes();
	QStringList writableTypes;
	for (const Format& format : Formats)
	{
		if (QLatin1String(format.mimeType) == QLatin1String(JpegMimeType) || qtWritableTypes.contains(format.mimeType))
			writableTypes.push_back(QString::fromLatin1(format.mimeType));
	}
	return writableTypes;
}

QStringList offeredMimeTypes()
{
	QStringList types = writableMimeTypes();
	if (types.contains(QLatin1String("image/heic")))
		types.removeOne(QStringLiteral("image/heif"));
	return types;
}

QString writableMimeTypeOf(const QMimeType& type)
{
	const QMimeDatabase mimeDatabase;
	const QStringList writableTypes = writableMimeTypes();
	const auto listed = std::ranges::find_if(writableTypes, [&](const QString& name) { return mimeDatabase.mimeTypeForName(name) == type; });
	return listed != writableTypes.end() ? *listed : QString{};
}

bool isLossy(const QString& mimeType)
{
	const auto format = std::ranges::find_if(Formats, [&](const Format& listed) { return mimeType == QLatin1String(listed.mimeType); });
	assert_and_return_r(format != Formats.end(), false);
	return format->lossy;
}

bool takesSourceMetadata(const QString& mimeType)
{
	return mimeType == QLatin1String(JpegMimeType) || mimeType == QLatin1String(PngMimeType);
}

EncodedFile encodeImage(const QImage& image, const QByteArray& iccProfile, const EncodingOptions& options, QByteArrayView sourceFile)
{
	const bool jpeg = options.mimeType == QLatin1String(JpegMimeType);
	EncodedFile file = jpeg ? encodeJpeg(image, iccProfile, options) : encodeWithQt(image, iccProfile, options);
	if (file.bytes.isEmpty() || sourceFile.empty() || options.removeMetadata || !takesSourceMetadata(options.mimeType))
		return file;

	const ImageMetadata::OutputMetadata metadata = ImageMetadata::metadataForOutput(sourceFile, image.size());
	file.xmpTooLarge = metadata.xmpTooLarge || (jpeg && metadata.xmp.size() > ImageMetadata::MaxJpegXmpSize);
	// The EXIF is inserted last: it then precedes the XMP, as EXIF requires of its APP1
	if (jpeg)
	{
		file.exifTooLarge = metadata.exifTiff.size() > ImageMetadata::MaxJpegExifTiffSize;
		file.bytes = ImageMetadata::jpegWithExif(ImageMetadata::jpegWithXmp(file.bytes, metadata.xmp), metadata.exifTiff);
	}
	else
		file.bytes = ImageMetadata::pngWithExif(ImageMetadata::pngWithXmp(std::move(file.bytes), metadata.xmp), metadata.exifTiff);
	return file;
}

QByteArray encodeYuv420Jpeg(const uint8_t* const planes[3], const int strides[3], QSize size, int quality, bool optimizeHuffman)
{
	const std::unique_ptr<void, decltype(&tj3Destroy)> handle{ tj3Init(TJINIT_COMPRESS), &tj3Destroy };
	if (!handle)
		return {};
	tj3Set(handle.get(), TJPARAM_QUALITY, quality);
	tj3Set(handle.get(), TJPARAM_SUBSAMP, TJSAMP_420);
	tj3Set(handle.get(), TJPARAM_OPTIMIZE, optimizeHuffman ? 1 : 0);

	unsigned char* jpeg = nullptr;
	size_t jpegSize = 0;
	const int result = tj3CompressFromYUVPlanes8(handle.get(), planes, size.width(), strides, size.height(), &jpeg, &jpegSize);
	const std::unique_ptr<unsigned char, decltype(&tj3Free)> jpegOwner{ jpeg, &tj3Free };
	if (result != 0)
		return {};
	return QByteArray{ reinterpret_cast<const char*>(jpeg), static_cast<qsizetype>(jpegSize) };
}

QString writeFileAtomically(const QString& path, QByteArrayView bytes, const std::function<QString()>& beforeReplacing)
{
	QSaveFile file{ path };
	if (!file.open(QIODevice::WriteOnly))
		return file.errorString();
	if (file.write(bytes.data(), bytes.size()) != bytes.size())
		return file.errorString();
	if (beforeReplacing)
	{
		if (QString error = beforeReplacing(); !error.isEmpty())
			return error;
	}
	return file.commit() ? QString{} : file.errorString();
}

QString writeImage(const QImage& image, const QByteArray& iccProfile, const QString& targetPath, const EncodingOptions& options, QByteArrayView sourceFile)
{
	const EncodedFile encoded = encodeImage(image, iccProfile, options, sourceFile);
	return encoded.bytes.isEmpty() ? encoded.error : writeFileAtomically(targetPath, encoded.bytes, {});
}

} // namespace ImageEncoding
