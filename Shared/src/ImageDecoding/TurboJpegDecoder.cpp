#include "ImageDecoding/TurboJpegDecoder.h"
#include "ImageDecoding/ColorManagement.h"
#include "Exif.h" // image-metadata
#include "assert/advanced_assert.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QObject>
#include <QSize>
#include <QtGlobal>
#include <turbojpeg.h>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

static_assert(Q_BYTE_ORDER == Q_LITTLE_ENDIAN, "TJPF_BGRA lays out Format_RGB32 on little-endian machines only");

namespace ImageDecoding {

namespace {

constexpr char FormatName[] = "jpeg"; // QImageReader's

QString errorString(tjhandle handle)
{
	return QString::fromLocal8Bit(tj3GetErrorStr(handle));
}

// Empty when the file embeds no ICC profile. Requires the header read with TJPARAM_SAVEMARKERS 2 or 4.
QByteArray embeddedIccProfile(tjhandle handle)
{
	unsigned char* icc = nullptr;
	size_t iccSize = 0;
	if (tj3GetICCProfile(handle, &icc, &iccSize) != 0 || !icc)
		return {};

	const std::unique_ptr<unsigned char, decltype(&tj3Free)> iccOwner{ icc, &tj3Free };
	return QByteArray{ reinterpret_cast<const char*>(icc), static_cast<qsizetype>(iccSize) };
}

// The resolution the JPEG states; empty when it states none in absolute units. Requires the header read.
// EXIF's before JFIF's: a converted image carries the same EXIF.
QSize dotsPerMeter(tjhandle handle, const ImageMetadata::ExifMetadata& exif)
{
	if (!exif.dotsPerMeter.isEmpty())
		return exif.dotsPerMeter;

	const int units = tj3Get(handle, TJPARAM_DENSITYUNITS);
	const double unitsPerMeter = units == 1 ? 100 / 2.54 : units == 2 ? 100 : 0; // inch, centimeter
	return { qRound(tj3Get(handle, TJPARAM_XDENSITY) * unitsPerMeter), qRound(tj3Get(handle, TJPARAM_YDENSITY) * unitsPerMeter) };
}

// Requires the header read.
// readReducibleJpegUprightSize() must exclude the same JPEGs: decodeReduced() asserts on them.
bool isLeftToQt(tjhandle handle)
{
	const int colorspace = tj3Get(handle, TJPARAM_COLORSPACE);
	return colorspace == TJCS_CMYK || colorspace == TJCS_YCCK || tj3Get(handle, TJPARAM_PRECISION) != 8;
}

// libjpeg-turbo's factor equal to scaleEighths/8; absent when it offers none
std::optional<tjscalingfactor> scalingFactorForEighths(int scaleEighths)
{
	int count = 0;
	const tjscalingfactor* factors = tj3GetScalingFactors(&count);
	for (const tjscalingfactor& factor : std::span{ factors, factors ? static_cast<size_t>(count) : 0u })
	{
		if (factor.num * 8 == scaleEighths * factor.denom)
			return factor;
	}
	return std::nullopt;
}

} // namespace

std::optional<DecodedImage> decodeJpeg(const QByteArray& encoded, int scaleEighths)
{
	const std::unique_ptr<void, decltype(&tj3Destroy)> handle{ tj3Init(TJINIT_DECOMPRESS), &tj3Destroy };
	if (!handle)
		return DecodedImage{ .format = FormatName, .error = errorString(nullptr) };

	const auto* data = reinterpret_cast<const unsigned char*>(encoded.constData());
	const auto size = static_cast<size_t>(encoded.size());
	tj3Set(handle.get(), TJPARAM_SAVEMARKERS, 4); // the ICC profile only
	if (tj3DecompressHeader(handle.get(), data, size) != 0)
		return DecodedImage{ .format = FormatName, .error = errorString(handle.get()) };

	if (isLeftToQt(handle.get()))
		return std::nullopt;

	const std::optional<tjscalingfactor> factor = scalingFactorForEighths(scaleEighths);
	assert_and_return_r(factor, (DecodedImage{ .format = FormatName, .error = QObject::tr("Unsupported JPEG scale: %1/8").arg(scaleEighths) }));
	const tjscalingfactor scale = *factor;
	if (tj3SetScalingFactor(handle.get(), scale) != 0)
		return DecodedImage{ .format = FormatName, .error = errorString(handle.get()) };

	const int width = TJSCALED(tj3Get(handle.get(), TJPARAM_JPEGWIDTH), scale);
	const int height = TJSCALED(tj3Get(handle.get(), TJPARAM_JPEGHEIGHT), scale);
	const bool grayscale = tj3Get(handle.get(), TJPARAM_COLORSPACE) == TJCS_GRAY;
	QImage image{ width, height, grayscale ? QImage::Format_Grayscale8 : QImage::Format_RGB32 };
	if (image.isNull())
		return DecodedImage{ .format = FormatName, .error = QObject::tr("Not enough memory to decode a %1x%2 image").arg(width).arg(height) };
	QByteArray iccProfile = embeddedIccProfile(handle.get());

	// BGRA, not BGRX: Format_RGB32 requires the fourth byte to be 0xFF, which only BGRA sets
	const int pixelFormat = grayscale ? TJPF_GRAY : TJPF_BGRA;
	QString damage;
	if (tj3Decompress8(handle.get(), data, size, image.bits(), static_cast<int>(image.bytesPerLine()), pixelFormat) != 0)
	{
		// A warning leaves a usable, possibly damaged image: kept, as Qt's plugin keeps it
		if (tj3GetErrorCode(handle.get()) != TJERR_WARNING)
			return DecodedImage{ .format = FormatName, .error = errorString(handle.get()) };
		damage = errorString(handle.get());
	}

	const ImageMetadata::ExifMetadata exif = ImageMetadata::readJpegExif(encoded);
	if (iccProfile.isEmpty() && exif.adobeRgb)
		iccProfile = adobeRgbIccProfile();
	if (const QSize density = dotsPerMeter(handle.get(), exif); !density.isEmpty())
	{
		image.setDotsPerMeterX(density.width());
		image.setDotsPerMeterY(density.height());
	}
	return DecodedImage{ .image = std::move(image), .orientation = exif.orientation, .iccProfile = std::move(iccProfile), .format = FormatName, .damage = std::move(damage) };
}

bool decodeYuv420Jpeg(const QByteArray& jpeg, QSize size, uint8_t* const planes[3], const int strides[3], int scaleEighths)
{
	const std::optional<tjscalingfactor> scale = scalingFactorForEighths(scaleEighths);
	assert_and_return_r(scale, false);
	const std::unique_ptr<void, decltype(&tj3Destroy)> handle{ tj3Init(TJINIT_DECOMPRESS), &tj3Destroy };
	if (!handle)
		return false;

	const auto* data = reinterpret_cast<const unsigned char*>(jpeg.constData());
	const auto byteCount = static_cast<size_t>(jpeg.size());
	// The planes are written at the JPEG's own size, scaled: a mismatch would overrun the buffers
	if (tj3DecompressHeader(handle.get(), data, byteCount) != 0 || tj3Get(handle.get(), TJPARAM_JPEGWIDTH) != size.width()
		|| tj3Get(handle.get(), TJPARAM_JPEGHEIGHT) != size.height() || tj3Get(handle.get(), TJPARAM_SUBSAMP) != TJSAMP_420
		|| tj3Get(handle.get(), TJPARAM_PRECISION) != 8 || tj3SetScalingFactor(handle.get(), *scale) != 0)
		return false;
	if (tj3DecompressToYUVPlanes8(handle.get(), data, byteCount, const_cast<unsigned char**>(planes), const_cast<int*>(strides)) != 0)
		return false;

	// libjpeg-turbo pads an odd luma side to even with undefined samples; the chroma planes have no padding
	const QSize scaled = dctScaledSize(size, scaleEighths);
	uint8_t* const luma = planes[0];
	const auto lumaRow = [&](int y) { return luma + static_cast<ptrdiff_t>(y) * strides[0]; };
	if (scaled.width() % 2 != 0)
	{
		for (int y = 0; y < scaled.height(); ++y)
			lumaRow(y)[scaled.width()] = lumaRow(y)[scaled.width() - 1];
	}
	if (scaled.height() % 2 != 0)
		std::copy_n(lumaRow(scaled.height() - 1), scaled.width() + scaled.width() % 2, lumaRow(scaled.height()));
	return true;
}

QSize dctScaledSize(QSize size, int scaleEighths)
{
	return { (size.width() * scaleEighths + 7) / 8, (size.height() * scaleEighths + 7) / 8 };
}

} // namespace ImageDecoding
