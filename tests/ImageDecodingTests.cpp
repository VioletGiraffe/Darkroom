#include "ImageDecoding/ColorManagement.h"
#include "ImageDecoding/ImageDecoding.h"
#include "ImageDecoding/LibRawDecoder.h"
#include "ImageDecoding/TurboJpegDecoder.h"
#include "ImageMetadata/ImageInfo.h"
#include "Exif.h" // image-metadata
#include "Jpeg.h" // image-metadata
#include "MetadataTestData.h" // image-metadata
#include "TestHelpers.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QBuffer>
#include <QByteArray>
#include <QColorSpace>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPoint>
#include <QSize>
#include <QTemporaryDir>

#include <turbojpeg.h>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <vector>

using namespace ImageDecoding;

namespace {

enum class JpegKind { Rgb, Gray, Cmyk, Ycck, Rgb12Bit, Progressive, Arithmetic };

// Each fills a half of every test JPEG; the halves meet on a block boundary, so both stay flat after compression
constexpr QRgb LeftColor = qRgb(200, 30, 40);
constexpr QRgb RightColor = qRgb(20, 60, 210);

constexpr QSize JpegSize{ 64, 32 };

[[nodiscard]] int sampleOf(QRgb color, int channel, int pixelFormat)
{
	switch (pixelFormat)
	{
	case TJPF_GRAY: return qGray(color);
	case TJPF_RGB: return channel == 0 ? qRed(color) : channel == 1 ? qGreen(color) : qBlue(color);
	default: return 40 * channel; // CMYK: any ink
	}
}

[[nodiscard]] QByteArray encodeJpeg(JpegKind kind, QByteArray iccProfile = {})
{
	const std::unique_ptr<void, decltype(&tj3Destroy)> handle{ tj3Init(TJINIT_COMPRESS), &tj3Destroy };
	REQUIRE(handle != nullptr);
	if (!iccProfile.isEmpty())
		REQUIRE(tj3SetICCProfile(handle.get(), reinterpret_cast<unsigned char*>(iccProfile.data()), static_cast<size_t>(iccProfile.size())) == 0);

	const bool gray = kind == JpegKind::Gray;
	const bool cmyk = kind == JpegKind::Cmyk || kind == JpegKind::Ycck;
	REQUIRE(tj3Set(handle.get(), TJPARAM_QUALITY, 95) == 0);
	REQUIRE(tj3Set(handle.get(), TJPARAM_SUBSAMP, gray ? TJSAMP_GRAY : TJSAMP_444) == 0);
	if (cmyk)
		REQUIRE(tj3Set(handle.get(), TJPARAM_COLORSPACE, kind == JpegKind::Cmyk ? TJCS_CMYK : TJCS_YCCK) == 0);
	if (kind == JpegKind::Progressive)
		REQUIRE(tj3Set(handle.get(), TJPARAM_PROGRESSIVE, 1) == 0);
	if (kind == JpegKind::Arithmetic)
		REQUIRE(tj3Set(handle.get(), TJPARAM_ARITHMETIC, 1) == 0);

	const int pixelFormat = gray ? TJPF_GRAY : cmyk ? TJPF_CMYK : TJPF_RGB;
	// scale: 16 maps 8-bit levels onto 12-bit samples
	const auto samples = [&]<typename Sample>(Sample scale) {
		std::vector<Sample> values;
		for (int y = 0; y < JpegSize.height(); ++y)
		{
			for (int x = 0; x < JpegSize.width(); ++x)
			{
				for (int c = 0; c < tjPixelSize[pixelFormat]; ++c)
					values.push_back(static_cast<Sample>(sampleOf(x < JpegSize.width() / 2 ? LeftColor : RightColor, c, pixelFormat) * scale));
			}
		}
		return values;
	};

	unsigned char* jpegBuffer = nullptr;
	size_t jpegSize = 0;
	const int result = kind == JpegKind::Rgb12Bit
		? tj3Compress12(handle.get(), samples(short{ 16 }).data(), JpegSize.width(), 0, JpegSize.height(), pixelFormat, &jpegBuffer, &jpegSize)
		: tj3Compress8(handle.get(), samples(static_cast<unsigned char>(1)).data(), JpegSize.width(), 0, JpegSize.height(), pixelFormat, &jpegBuffer, &jpegSize);
	const std::unique_ptr<unsigned char, decltype(&tj3Free)> jpegOwner{ jpegBuffer, &tj3Free };
	REQUIRE(result == 0);
	return QByteArray{ reinterpret_cast<const char*>(jpegBuffer), static_cast<qsizetype>(jpegSize) };
}

[[nodiscard]] QByteArray withExifOrientation(const QByteArray& jpeg, uint16_t orientation)
{
	return jpeg.first(2) + exifSegment(exifTiff(ByteOrder::Big, { { OrientationTag, orientation } })) + jpeg.sliced(2);
}

// Within a few levels per channel: JPEG is lossy
[[nodiscard]] bool isNear(QRgb actual, QRgb expected)
{
	constexpr int tolerance = 4;
	return std::abs(qRed(actual) - qRed(expected)) <= tolerance && std::abs(qGreen(actual) - qGreen(expected)) <= tolerance
		&& std::abs(qBlue(actual) - qBlue(expected)) <= tolerance;
}

// Sampled at the centre of each half
[[nodiscard]] bool showsBothHalves(const QImage& image)
{
	const int y = image.height() / 2;
	return isNear(image.pixel(image.width() / 4, y), LeftColor) && isNear(image.pixel(image.width() * 3 / 4, y), RightColor);
}

// Format_RGB32 requires 0xFF in every pixel's unused byte
[[nodiscard]] bool hasOpaqueFourthBytes(const QImage& image)
{
	for (int y = 0; y < image.height(); ++y)
	{
		const auto* line = reinterpret_cast<const uint32_t*>(image.constScanLine(y));
		for (int x = 0; x < image.width(); ++x)
		{
			if (line[x] >> 24 != 0xFF)
				return false;
		}
	}
	return true;
}

// A Format_RGBX64 or Format_Grayscale16 image as a 16-bit binary PPM or PGM, each pixel the average of a factor x factor block.
// A partial block at the right or bottom edge is dropped.
[[nodiscard]] QByteArray boxAveragedNetpbm(const QImage& image, int factor)
{
	const bool gray = image.format() == QImage::Format_Grayscale16;
	const int channels = gray ? 1 : 3, valuesPerPixel = gray ? 1 : 4;
	const int width = image.width() / factor, height = image.height() / factor;
	QByteArray netpbm = QStringLiteral("%1\n%2 %3\n65535\n").arg(gray ? "P5" : "P6").arg(width).arg(height).toLatin1();
	std::vector<double> sums(static_cast<size_t>(width) * channels);
	for (int y = 0; y < height * factor; ++y)
	{
		const auto* values = reinterpret_cast<const uint16_t*>(image.constScanLine(y));
		for (int x = 0; x < width * factor; ++x)
		{
			for (int c = 0; c < channels; ++c)
				sums[static_cast<size_t>(x / factor) * channels + c] += values[x * valuesPerPixel + c];
		}
		if ((y + 1) % factor != 0)
			continue;

		for (double& sum : sums)
		{
			const auto value = static_cast<uint16_t>(std::lround(sum / (factor * factor)));
			netpbm.append(static_cast<char>(value >> 8)).append(static_cast<char>(value & 0xFF)); // Netpbm is big-endian
			sum = 0.0;
		}
	}
	return netpbm;
}

} // namespace

TEST_CASE("ImageDecoding::decode: JPEGs through libjpeg-turbo", "[imagedecoding]")
{
	SECTION("colour")
	{
		const QByteArray jpeg = encodeJpeg(JpegKind::Rgb);
		const DecodedImage decoded = decode(jpeg);
		REQUIRE(decoded.error.isEmpty());
		REQUIRE(decoded.format == "jpeg");
		REQUIRE(decoded.orientation == QImageIOHandler::TransformationNone);
		REQUIRE(decoded.image.size() == JpegSize);
		REQUIRE(decoded.image.format() == QImage::Format_RGB32);
		REQUIRE(hasOpaqueFourthBytes(decoded.image));
		REQUIRE(showsBothHalves(decoded.image));
	}

	SECTION("grayscale")
	{
		const DecodedImage decoded = decode(encodeJpeg(JpegKind::Gray));
		REQUIRE(decoded.error.isEmpty());
		REQUIRE(decoded.image.size() == JpegSize);
		REQUIRE(decoded.image.format() == QImage::Format_Grayscale8);
		const int y = JpegSize.height() / 2;
		REQUIRE(std::abs(qGray(decoded.image.pixel(JpegSize.width() / 4, y)) - qGray(LeftColor)) <= 4);
		REQUIRE(std::abs(qGray(decoded.image.pixel(JpegSize.width() * 3 / 4, y)) - qGray(RightColor)) <= 4);
	}
}

TEST_CASE("ImageDecoding::decode: a JPEG's resolution from its EXIF or else its JFIF header", "[imagedecoding]")
{
	const QByteArray jpeg = encodeJpeg(JpegKind::Rgb);
	const auto withJfifDensity = [&](char units, uint16_t x, uint16_t y) {
		REQUIRE(jpeg.sliced(6, 5) == QByteArray{ "JFIF\0", 5 });
		return jpeg.first(13) + QByteArray(1, units) + bytesOf(x, ByteOrder::Big) + bytesOf(y, ByteOrder::Big) + jpeg.sliced(18);
	};
	const auto dotsPerMeter = [](const QByteArray& encoded) {
		const DecodedImage decoded = decode(encoded);
		REQUIRE(decoded.error.isEmpty());
		return QSize{ decoded.image.dotsPerMeterX(), decoded.image.dotsPerMeterY() };
	};
	const QImage plain{ 1, 1, QImage::Format_RGB32 };
	const QSize unstated{ plain.dotsPerMeterX(), plain.dotsPerMeterY() };

	CHECK(dotsPerMeter(jpeg) == unstated);
	CHECK(dotsPerMeter(withJfifDensity(0, 4, 3)) == unstated); // an aspect ratio
	CHECK(dotsPerMeter(withJfifDensity(1, 300, 144)) == QSize{ 11811, 5669 });
	CHECK(dotsPerMeter(withJfifDensity(2, 118, 60)) == QSize{ 11800, 6000 });

	const auto density = [](uint16_t tag) { return TestEntry{ tag, RationalType, 1, bytesOf<uint32_t>(240, ByteOrder::Little) + bytesOf<uint32_t>(1, ByteOrder::Little) }; };
	const QByteArray exif = exifSegment(tiffWithIfds(ByteOrder::Little, { density(0x011A), density(0x011B) }));
	const QByteArray withBoth = withJfifDensity(1, 300, 144);
	CHECK(dotsPerMeter(withBoth.first(2) + exif + withBoth.sliced(2)) == QSize{ 9449, 9449 });
}

TEST_CASE("ImageDecoding::decode: the color profile comes with the image", "[imagedecoding]")
{
	const QByteArray displayP3 = QColorSpace{ QColorSpace::DisplayP3 }.iccProfile();
	const QByteArray adobeRgbExif = exifSegment(exifTiffWithColorSpace(ByteOrder::Big, 0xFFFF, "R03"));
	const auto withSegment = [](const QByteArray& jpeg, const QByteArray& segment) { return jpeg.first(2) + segment + jpeg.sliced(2); };

	SECTION("embedded in a JPEG")
	{
		const DecodedImage decoded = decode(encodeJpeg(JpegKind::Rgb, displayP3));
		REQUIRE(decoded.error.isEmpty());
		REQUIRE(decoded.iccProfile == displayP3);
		REQUIRE(showsBothHalves(decoded.image)); // unconverted
	}

	SECTION("Adobe RGB declared in a JPEG's EXIF, a profile it embeds taking precedence")
	{
		REQUIRE(decode(withSegment(encodeJpeg(JpegKind::Rgb), adobeRgbExif)).iccProfile == adobeRgbIccProfile());
		REQUIRE(decode(withSegment(encodeJpeg(JpegKind::Rgb, displayP3), adobeRgbExif)).iccProfile == displayP3);
	}

	SECTION("Adobe RGB declared for a camera raw's preview, a profile it embeds taking precedence")
	{
		REQUIRE(decode(EncodedImage{ .bytes = encodeJpeg(JpegKind::Rgb), .adobeRgb = true }).iccProfile == adobeRgbIccProfile());
		REQUIRE(decode(EncodedImage{ .bytes = encodeJpeg(JpegKind::Rgb, displayP3), .adobeRgb = true }).iccProfile == displayP3);
		REQUIRE(decode(EncodedImage{ .error = "read failed", .adobeRgb = true }).iccProfile.isEmpty());
	}

	SECTION("through Qt")
	{
		QImage source{ 8, 4, QImage::Format_RGB32 };
		source.fill(LeftColor);
		source.setColorSpace(QColorSpace::DisplayP3);
		QByteArray png;
		QBuffer buffer{ &png };
		REQUIRE(buffer.open(QIODevice::WriteOnly));
		REQUIRE(source.save(&buffer, "PNG"));

		const DecodedImage decoded = decode(png);
		REQUIRE(decoded.error.isEmpty());
		REQUIRE(QColorSpace::fromIccProfile(decoded.iccProfile) == QColorSpace{ QColorSpace::DisplayP3 });
		REQUIRE_FALSE(decoded.animated);
	}

	SECTION("none")
	{
		REQUIRE(decode(encodeJpeg(JpegKind::Rgb)).iccProfile.isEmpty());
	}
}

TEST_CASE("decodeJpeg: CMYK and YCCK JPEGs and 12-bit ones are left to Qt", "[imagedecoding]")
{
	for (const JpegKind kind : { JpegKind::Cmyk, JpegKind::Ycck, JpegKind::Rgb12Bit })
	{
		CAPTURE(static_cast<int>(kind));
		REQUIRE_FALSE(decodeJpeg(encodeJpeg(kind)).has_value());
	}
}

TEST_CASE("ImageDecoding::decode: the EXIF orientation comes with the image as stored", "[imagedecoding]")
{
	const DecodedImage decoded = decode(withExifOrientation(encodeJpeg(JpegKind::Rgb), 6));
	REQUIRE(decoded.error.isEmpty());
	REQUIRE(decoded.orientation == QImageIOHandler::TransformationRotate90);
	REQUIRE(decoded.image.size() == JpegSize);
	REQUIRE(showsBothHalves(decoded.image));
}

TEST_CASE("ImageDecoding::decode: damaged JPEGs", "[imagedecoding]")
{
	const QByteArray jpeg = encodeJpeg(JpegKind::Rgb);

	SECTION("a truncated scan keeps the image, the decoded part intact")
	{
		const qsizetype scanStart = jpeg.indexOf("\xFF\xDA");
		REQUIRE(scanStart > 0);
		const DecodedImage decoded = decode(jpeg.first(scanStart + (jpeg.size() - scanStart) / 2));
		REQUIRE(decoded.error.isEmpty());
		REQUIRE(decoded.image.size() == JpegSize);
		REQUIRE(isNear(decoded.image.pixel(0, 0), LeftColor));
		REQUIRE_FALSE(decoded.damage.isEmpty());
		REQUIRE(decode(jpeg).damage.isEmpty());
	}

	SECTION("a damaged header fails")
	{
		const DecodedImage decoded = decode(jpeg.first(3) + QByteArray(64, '\x55')); // SOI, then a marker's FF
		REQUIRE(decoded.image.isNull());
		REQUIRE_FALSE(decoded.error.isEmpty());
		REQUIRE(decoded.format == "jpeg");
	}
}

TEST_CASE("ImageDecoding::decode: other formats through Qt", "[imagedecoding]")
{
	QImage source{ 8, 4, QImage::Format_RGB32 };
	source.fill(LeftColor);
	source.setPixel(5, 2, RightColor);
	QByteArray png;
	QBuffer buffer{ &png };
	REQUIRE(buffer.open(QIODevice::WriteOnly));
	REQUIRE(source.save(&buffer, "PNG"));

	const DecodedImage decoded = decode(png);
	REQUIRE(decoded.error.isEmpty());
	REQUIRE(decoded.format == "png");
	REQUIRE(decoded.image.convertToFormat(QImage::Format_RGB32) == source);

	const DecodedImage garbage = decode(QByteArray{ "not an image" });
	REQUIRE(garbage.image.isNull());
	REQUIRE_FALSE(garbage.error.isEmpty());
	REQUIRE(garbage.format.isEmpty());
}

TEST_CASE("ImageDecoding::imageCount: an animation's frames; a TIFF's pages; else 1", "[imagedecoding]")
{
	const auto gif = [](int frames) {
		const QByteArray header = QByteArray{ "GIF89a" } + QByteArray::fromHex("01000100800000" "000000ffffff"); // 1x1, two colors
		return EncodedImage{ .bytes = header + QByteArray::fromHex("2c00000000010001000002024401" "00").repeated(frames) + ';' };
	};
	REQUIRE(imageCount(gif(1)) == 1);
	REQUIRE(imageCount(gif(3)) == 3);

	const QByteArray pngStart = QByteArray{ "\x89PNG\r\n\x1A\n", 8 } + pngChunk("IHDR", QByteArray(13, '\0'));
	const QByteArray animationControl = pngChunk("acTL", bytesOf<uint32_t>(3, ByteOrder::Big) + QByteArray(4, '\0'));
	REQUIRE(imageCount({ .bytes = pngStart + animationControl + pngChunk("IEND", {}) }) == 3);

	const auto tiffWithSecondIfd = [](uint32_t newSubfileType) {
		const TestEntry make{ MakeTag, AsciiType, 6, ascii("Canon") };
		return EncodedImage{ .bytes = tiffWithIfds(ByteOrder::Little, { make }, {}, {}, {}, { longEntry(0x00FE, newSubfileType, ByteOrder::Little) }) };
	};
	REQUIRE(imageCount(tiffWithSecondIfd(2)) == 2); // a page
	REQUIRE(imageCount(tiffWithSecondIfd(1)) == 1); // a reduced-resolution image

	REQUIRE(imageCount({ .bytes = encodeJpeg(JpegKind::Rgb) }) == 1);
	REQUIRE(imageCount({ .bytes = "not a raw", .rawRendering = RawRendering::Full }) == 1);
	REQUIRE(imageCount({ .bytes = "not an image" }) == 1);
}

TEST_CASE("ImageDecoding::decode: a PNG's orientation comes from its EXIF", "[imagedecoding]")
{
	QImage source{ 8, 4, QImage::Format_RGB32 };
	source.fill(LeftColor);
	QByteArray png;
	QBuffer buffer{ &png };
	REQUIRE(buffer.open(QIODevice::WriteOnly));
	REQUIRE(source.save(&buffer, "PNG"));
	REQUIRE(decode(png).orientation == QImageIOHandler::TransformationNone);

	png = ImageMetadata::pngWithExif(png, exifTiff(ByteOrder::Little, { { OrientationTag, 6 } }));
	const DecodedImage decoded = decode(png);
	REQUIRE(decoded.error.isEmpty());
	CHECK(decoded.image.size() == QSize{ 8, 4 }); // as stored
	CHECK(decoded.orientation == QImageIOHandler::TransformationRotate90);

	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString path = writeFile(dir.filePath("turned.png"), png);
	CHECK(readUprightImageSize(path) == QSize{ 4, 8 });
	CHECK(ImageMetadata::readImageInfo(path).uprightSize == QSize{ 4, 8 });
}

TEST_CASE("ImageDecoding::decode: a TIFF that starts with its thumbnail decodes to the full-size image", "[imagedecoding]")
{
	const ByteOrder order = GENERATE(ByteOrder::Little, ByteOrder::Big);
	const FullSizeIfd placement = GENERATE(FullSizeIfd::SubIfd, FullSizeIfd::Chained);
	const TestEntry turned = shortEntry(OrientationTag, 6, order);
	const QByteArray tiff = tiffWithThumbnailFirst(order, placement, { turned });

	const DecodedImage decoded = decode(tiff);
	REQUIRE(decoded.error.isEmpty());
	CHECK(decoded.format == "tiff");
	CHECK(decoded.image.size() == QSize{ 64, 32 });
	CHECK(qGray(decoded.image.pixel(0, 0)) == 0xC8);
	CHECK(qGray(decoded.image.pixel(63, 31)) == 0xC8);
	CHECK(decoded.orientation == QImageIOHandler::TransformationRotate90);
	CHECK_FALSE(decoded.embeddedPreview);
	CHECK(imageCount({ .bytes = tiff }) == 1);

	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString path = writeFile(dir.filePath("scan.tif"), tiff);
	CHECK(readUprightImageSize(path) == QSize{ 32, 64 });
	CHECK(ImageMetadata::readImageInfo(path).uprightSize == QSize{ 32, 64 });
	CHECK(decode(readEncodedImageForBox(path, { 160, 160 })).image.size() == QSize{ 64, 32 });
}

TEST_CASE("ImageDecoding::decode: a TIFF's thumbnail stands in for a full-size image that does not decode", "[imagedecoding]")
{
	QByteArray tiff = tiffWithThumbnailFirst(ByteOrder::Little, FullSizeIfd::SubIfd);
	const QByteArray compression = bytesOf<uint16_t>(0x0103, ByteOrder::Little) + bytesOf<uint16_t>(3, ByteOrder::Little) + bytesOf<uint32_t>(1, ByteOrder::Little);
	const qsizetype fullSizeCompression = tiff.lastIndexOf(compression);
	REQUIRE(fullSizeCompression > tiff.indexOf(compression));
	tiff.replace(fullSizeCompression + compression.size(), 2, bytesOf<uint16_t>(60000, ByteOrder::Little)); // no codec has this value

	const DecodedImage decoded = decode(tiff);
	REQUIRE(decoded.error.isEmpty());
	CHECK(decoded.image.size() == QSize{ 8, 4 });
	CHECK(decoded.embeddedPreview);
}

TEST_CASE("ImageDecoding::decode: an EncodedImage's format and orientation replace the ones in its bytes", "[imagedecoding]")
{
	const QByteArray jpeg = withExifOrientation(encodeJpeg(JpegKind::Rgb), 6);

	const DecodedImage plain = decode(EncodedImage{ .bytes = jpeg });
	REQUIRE(plain.format == "jpeg");
	REQUIRE(plain.orientation == QImageIOHandler::TransformationRotate90);

	const DecodedImage preview = decode(EncodedImage{ .bytes = jpeg, .format = "nef", .orientation = QImageIOHandler::TransformationRotate180 });
	REQUIRE_FALSE(preview.image.isNull());
	REQUIRE(preview.format == "nef");
	REQUIRE(preview.orientation == QImageIOHandler::TransformationRotate180);

	const DecodedImage failed = decode(EncodedImage{ .error = "read failed", .format = "nef" });
	REQUIRE(failed.image.isNull());
	REQUIRE(failed.error == "read failed");
	REQUIRE(failed.format == "nef");
}

TEST_CASE("decodeJpeg: DCT scaling rounds each side up", "[imagedecoding]")
{
	const QByteArray jpeg = encodeJpeg(JpegKind::Rgb);
	for (const int scaleEighths : { 1, 2, 3, 4, 5, 6, 7, 8 })
	{
		CAPTURE(scaleEighths);
		const std::optional<DecodedImage> decoded = decodeJpeg(jpeg, scaleEighths);
		REQUIRE(decoded.has_value());
		REQUIRE(decoded->error.isEmpty());
		REQUIRE(decoded->image.size() == QSize{ (JpegSize.width() * scaleEighths + 7) / 8, (JpegSize.height() * scaleEighths + 7) / 8 });
		REQUIRE(hasOpaqueFourthBytes(decoded->image));
		REQUIRE(showsBothHalves(decoded->image));
	}
}

TEST_CASE("ImageMetadata::readJpegTraits: the JPEGs libjpeg-turbo writes", "[imagedecoding]")
{
	using ImageMetadata::JpegChromaSubsampling;
	const auto traitsOf = [](JpegKind kind) {
		std::optional<ImageMetadata::JpegTraits> traits = ImageMetadata::readJpegTraits(encodeJpeg(kind));
		REQUIRE(traits);
		return std::move(*traits);
	};

	const ImageMetadata::JpegTraits rgb = traitsOf(JpegKind::Rgb);
	CHECK(rgb.storedSize == JpegSize);
	CHECK(rgb.precision == 8);
	CHECK(rgb.components.size() == 3);
	CHECK(rgb.chromaSubsampling() == JpegChromaSubsampling::Chroma444);
	CHECK_FALSE(rgb.progressive);
	CHECK_FALSE(rgb.arithmetic);
	CHECK_FALSE(rgb.lossless);
	CHECK(rgb.restartInterval == 0);

	CHECK(traitsOf(JpegKind::Gray).chromaSubsampling() == JpegChromaSubsampling::Gray);
	CHECK(traitsOf(JpegKind::Cmyk).components.size() == 4);
	CHECK(traitsOf(JpegKind::Rgb12Bit).precision == 12);
	CHECK(traitsOf(JpegKind::Progressive).progressive);
	CHECK(traitsOf(JpegKind::Arithmetic).arithmetic);
}

TEST_CASE("ImageDecoding::readReducibleJpegUprightSize", "[imagedecoding]")
{
	const QByteArray jpeg = encodeJpeg(JpegKind::Rgb);
	REQUIRE(readReducibleJpegUprightSize(EncodedImage{ .bytes = jpeg }) == JpegSize);

	SECTION("upright: EXIF's orientation, or the EncodedImage's in its place")
	{
		const QByteArray rotated = withExifOrientation(jpeg, 6);
		REQUIRE(readReducibleJpegUprightSize(EncodedImage{ .bytes = rotated }) == JpegSize.transposed());
		REQUIRE(readReducibleJpegUprightSize(EncodedImage{ .bytes = rotated, .orientation = QImageIOHandler::TransformationNone }) == JpegSize);
	}

	SECTION("empty for what decode() does not read through libjpeg-turbo, and for progressive and arithmetic-coded JPEGs")
	{
		REQUIRE(readReducibleJpegUprightSize(EncodedImage{ .bytes = encodeJpeg(JpegKind::Cmyk) }).isEmpty());
		REQUIRE(readReducibleJpegUprightSize(EncodedImage{ .bytes = jpeg, .rawRendering = RawRendering::HalfSize }).isEmpty());
		REQUIRE(readReducibleJpegUprightSize(EncodedImage{ .error = "read failed" }).isEmpty());
		REQUIRE(readReducibleJpegUprightSize(EncodedImage{ .bytes = QByteArray{ "not an image" } }).isEmpty());
		REQUIRE(readReducibleJpegUprightSize(EncodedImage{ .bytes = encodeJpeg(JpegKind::Progressive) }).isEmpty());
		REQUIRE(readReducibleJpegUprightSize(EncodedImage{ .bytes = encodeJpeg(JpegKind::Arithmetic) }).isEmpty());
	}
}

TEST_CASE("ImageDecoding::fittedScaleEighths: the smallest scale covering the box", "[imagedecoding]")
{
	SECTION("the fit scale rounded up to eighths")
	{
		REQUIRE(fittedScaleEighths(JpegSize, QSize{ 100, 8 }) == 2);
		REQUIRE(fittedScaleEighths(JpegSize, QSize{ 17, 100 }) == 3);
		REQUIRE(fittedScaleEighths(JpegSize, JpegSize.transposed()) == 4);
	}

	SECTION("never below 1/8 or above 1")
	{
		REQUIRE(fittedScaleEighths(JpegSize, QSize{ 1, 1 }) == 1);
		REQUIRE(fittedScaleEighths(JpegSize, QSize{ 1000, 1000 }) == 8);
		REQUIRE(fittedScaleEighths(JpegSize, QSize{}) == 8);
	}
}

TEST_CASE("ImageDecoding::decodeReduced: an EncodedImage's format and orientation apply", "[imagedecoding]")
{
	const QByteArray jpeg = withExifOrientation(encodeJpeg(JpegKind::Rgb), 6);
	const DecodedImage reduced = decodeReduced(EncodedImage{ .bytes = jpeg, .format = "nef", .orientation = QImageIOHandler::TransformationRotate180 }, 4);
	REQUIRE(reduced.error.isEmpty());
	REQUIRE(reduced.image.size() == JpegSize / 2);
	REQUIRE(reduced.format == "nef");
	REQUIRE(reduced.orientation == QImageIOHandler::TransformationRotate180);
	REQUIRE(showsBothHalves(reduced.image));

	const DecodedImage plain = decodeReduced(EncodedImage{ .bytes = jpeg }, 2);
	REQUIRE(plain.format == "jpeg");
	REQUIRE(plain.orientation == QImageIOHandler::TransformationRotate90);
	REQUIRE(plain.image.size() == JpegSize / 4);
}

TEST_CASE("ImageDecoding::decodeForBox: DCT-reduced at 1/2 and below and whole above", "[imagedecoding]")
{
	const EncodedImage jpeg{ .bytes = encodeJpeg(JpegKind::Rgb) };
	REQUIRE(boxDecodeScaleEighths(jpeg, QSize{ 16, 16 }) == 2);
	REQUIRE(boxDecodeScaleEighths(jpeg, QSize{ 32, 16 }) == 4);
	REQUIRE(boxDecodeScaleEighths(jpeg, QSize{ 40, 40 }) == 8); // 5/8 covers it
	REQUIRE(boxDecodeScaleEighths(jpeg, QSize{}) == 8);
	REQUIRE(boxDecodeScaleEighths(EncodedImage{ .bytes = encodeJpeg(JpegKind::Progressive) }, QSize{ 16, 16 }) == 8);

	REQUIRE(decodeForBox(jpeg, QSize{ 16, 16 }).image.size() == JpegSize / 4);
	REQUIRE(decodeForBox(jpeg, QSize{ 40, 40 }).image.size() == JpegSize);
}

TEST_CASE("ImageDecoding::uprightFullSize: the file's image and not the decoded one", "[imagedecoding]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const auto fullSizeInBox = [&](const char* name, const QByteArray& file, QSize box, QSize expectedDecodedSize) {
		const EncodedImage encoded = readEncodedImageForBox(writeFile(dir.filePath(name), file), box);
		const DecodedImage decoded = decodeForBox(encoded, box);
		CHECK(decoded.image.size() == expectedDecodedSize);
		return uprightFullSize(encoded, decoded);
	};

	const QByteArray jpeg = encodeJpeg(JpegKind::Rgb);
	CHECK(fullSizeInBox("reduced.jpg", jpeg, { 16, 16 }, JpegSize / 4) == JpegSize);
	CHECK(fullSizeInBox("whole.jpg", jpeg, { 40, 40 }, JpegSize) == JpegSize);
	CHECK(fullSizeInBox("turned.jpg", withExifOrientation(jpeg, 6), { 16, 16 }, JpegSize / 4) == JpegSize.transposed());

	// Decoded whole, stored turned
	constexpr ByteOrder order = ByteOrder::Little;
	const TestEntry turned = shortEntry(OrientationTag, 6, order);
	CHECK(fullSizeInBox("whole.tif", tiffWithThumbnailFirst(order, FullSizeIfd::SubIfd, { turned }), { 160, 160 }, { 64, 32 }) == QSize{ 32, 64 });

	// Embedded previews of a TIFF: IFD0 states 640x320, or no size
	const uint32_t previewIfd = 8 + ifdSize(11);
	std::vector<TestEntry> ifd0 = grayImageEntries(order, { 640, 320 }, 0, 0);
	ifd0.insert(ifd0.end(), { turned, longEntry(0x014A, previewIfd, order) });
	std::ranges::stable_sort(ifd0, {}, &TestEntry::tag);
	const uint32_t jpegOffset = previewIfd + static_cast<uint32_t>(ifdAt(order, previewIfd, jpegPreviewEntries(order, JpegSize, 0, 0)).size());
	const QByteArray tiff = tiffHeader(order) + ifdAt(order, 8, ifd0)
		+ ifdAt(order, previewIfd, jpegPreviewEntries(order, JpegSize, jpegOffset, static_cast<uint32_t>(jpeg.size()))) + jpeg;
	CHECK(fullSizeInBox("preview.tif", tiff, { 1000, 40 }, JpegSize) == QSize{ 320, 640 });
	CHECK(fullSizeInBox("no-size.tif", tiffWithJpegPreview(order, 6, jpeg, JpegSize), { 1000, 40 }, JpegSize).isEmpty());
}

TEST_CASE("ImageDecoding::readUprightImageSize: a JPEG header longer than buffered_reader's window", "[imagedecoding]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());

	// Three APP13 segments of 65000 bytes ahead of the EXIF and the frame header
	const QByteArray app13 = segment(0xED, QByteArray(65000, 'x'));
	const QByteArray jpeg = withExifOrientation(encodeJpeg(JpegKind::Rgb), 6);
	const QByteArray longHeader = jpeg.first(2) + app13 + app13 + app13 + jpeg.sliced(2);
	CHECK(readUprightImageSize(writeFile(dir.filePath("long-header.jpg"), longHeader)) == JpegSize.transposed());
	CHECK(readUprightImageSize(writeFile(dir.filePath("cut.jpg"), longHeader.first(150 * 1024))).isEmpty()); // the file ends inside the header

	// A header of 100000 empty COM segments, 400 KB
	const QByteArray comments = QByteArray{ "\xFF\xFE\x00\x02", 4 }.repeated(100000);
	CHECK(readUprightImageSize(writeFile(dir.filePath("comments.jpg"), jpeg.first(2) + comments + jpeg.sliced(2))) == JpegSize.transposed());
}

TEST_CASE("ImageDecoding::readEncodedImage: files are read whole; camera raws through LibRaw", "[imagedecoding]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());

	const QByteArray jpeg = encodeJpeg(JpegKind::Rgb);
	const QString photoPath = writeFile(dir.filePath("photo.jpg"), jpeg);
	for (const RawRendering rawRendering : { RawRendering::EmbeddedPreview, RawRendering::HalfSize, RawRendering::Full })
	{
		CAPTURE(static_cast<int>(rawRendering));
		const EncodedImage photo = readEncodedImage(photoPath, rawRendering);
		REQUIRE(photo.error.isEmpty());
		REQUIRE(photo.bytes == jpeg);
		REQUIRE(photo.format.isEmpty());
		REQUIRE_FALSE(photo.orientation.has_value());
		REQUIRE_FALSE(photo.rawRendering.has_value());
	}

	// Larger than buffered_reader's window
	QByteArray large(300 * 1024, Qt::Uninitialized);
	for (qsizetype i = 0; i < large.size(); ++i)
		large[i] = static_cast<char>(i * 7 + i / 251);
	REQUIRE(readEncodedImage(writeFile(dir.filePath("large.bin"), large), RawRendering::Full).bytes == large);

	const EncodedImage missing = readEncodedImage(dir.filePath("missing.jpg"), RawRendering::EmbeddedPreview);
	REQUIRE_FALSE(missing.error.isEmpty());
	REQUIRE(missing.bytes.isEmpty());

	// A JPEG is no raw to LibRaw, whatever its extension
	const QString notRawPath = writeFile(dir.filePath("photo.nef"), jpeg);
	const EncodedImage notRawPreview = readEncodedImage(notRawPath, RawRendering::EmbeddedPreview);
	REQUIRE_FALSE(notRawPreview.error.isEmpty());
	REQUIRE(notRawPreview.bytes.isEmpty());
	REQUIRE(notRawPreview.format == "nef");

	// A box applies to camera raws' previews only
	for (const QSize box : { QSize{}, QSize{ 160, 160 } })
	{
		CAPTURE(box.width());
		REQUIRE(readEncodedImageForBox(photoPath, box).bytes == jpeg);
		const EncodedImage notRawForBox = readEncodedImageForBox(notRawPath, box);
		REQUIRE_FALSE(notRawForBox.error.isEmpty());
		REQUIRE(notRawForBox.bytes.isEmpty());
		REQUIRE(notRawForBox.format == "nef");
	}

	// Rendered raws are read whole and fail only in decode()
	for (const RawRendering rawRendering : { RawRendering::HalfSize, RawRendering::Full })
	{
		CAPTURE(static_cast<int>(rawRendering));
		const EncodedImage notRaw = readEncodedImage(notRawPath, rawRendering);
		REQUIRE(notRaw.error.isEmpty());
		REQUIRE(notRaw.bytes == jpeg);
		REQUIRE(notRaw.format == "nef");
		REQUIRE(notRaw.rawRendering == rawRendering);

		const DecodedImage decoded = decode(notRaw);
		REQUIRE(decoded.image.isNull());
		REQUIRE_FALSE(decoded.error.isEmpty());
		REQUIRE(decoded.format == "nef");
	}

	// Only a raw LibRaw parses has a preview to hand over first; everything else reads as without the handler
	bool previewHandled = false;
	const RawPreviewHandler abandon = [&](EncodedImage, QSize) {
		previewHandled = true;
		return false;
	};
	for (const RawRendering rawRendering : { RawRendering::EmbeddedPreview, RawRendering::HalfSize, RawRendering::Full })
	{
		CAPTURE(static_cast<int>(rawRendering));
		REQUIRE(readEncodedImage(photoPath, rawRendering, abandon).bytes == jpeg);
		const EncodedImage notRaw = readEncodedImage(notRawPath, rawRendering, abandon);
		REQUIRE(notRaw.format == "nef");
		REQUIRE(notRaw.bytes == (rawRendering == RawRendering::EmbeddedPreview ? QByteArray{} : jpeg));
	}
	REQUIRE_FALSE(previewHandled);
}

TEST_CASE("ImageDecoding::readEncodedImageForBox: a TIFF is read as its embedded JPEG preview when that covers the box", "[imagedecoding]")
{
	// 3/2 of the fit: 160x67 for the first two, 67x160 for the third
	CHECK(coversBoxWithMargin({ 240, 100 }, { 160, 160 }));
	CHECK_FALSE(coversBoxWithMargin({ 239, 100 }, { 160, 160 }));
	CHECK(coversBoxWithMargin({ 100, 240 }, { 160, 160 }));
	CHECK_FALSE(coversBoxWithMargin({}, { 160, 160 }));

	QTemporaryDir dir;
	REQUIRE(dir.isValid());

	// Orientation 6 turns the preview upright to 32x64: it covers the wide box by its height, and not the tall one.
	// As stored, 64x32, it would cover the tall box and not the wide one.
	const QByteArray jpeg = encodeJpeg(JpegKind::Rgb);
	const QByteArray tiff = tiffWithJpegPreview(ByteOrder::Little, 6, jpeg, JpegSize);
	const QString tiffPath = writeFile(dir.filePath("stack.TIF"), tiff);
	const QSize wideBox{ 1000, 40 }, tallBox{ 40, 1000 };

	const EncodedImage preview = readEncodedImageForBox(tiffPath, wideBox);
	REQUIRE(preview.error.isEmpty());
	CHECK(preview.bytes == jpeg);
	CHECK(preview.format == "tiff");
	CHECK(preview.orientation == QImageIOHandler::TransformationRotate90);
	CHECK_FALSE(preview.rawRendering.has_value());

	const DecodedImage decoded = decodeForBox(preview, wideBox);
	CHECK(decoded.image.size() == JpegSize);
	CHECK(decoded.format == "tiff");
	CHECK(decoded.orientation == QImageIOHandler::TransformationRotate90);

	// The whole file: no preview covers the box, there is no box, or the read is not for a box
	CHECK(readEncodedImageForBox(tiffPath, tallBox).bytes == tiff);
	CHECK(readEncodedImageForBox(tiffPath, {}).bytes == tiff);
	CHECK(readEncodedImage(tiffPath, RawRendering::EmbeddedPreview).bytes == tiff);
	// Only a .tif or .tiff file is searched for previews
	CHECK(readEncodedImageForBox(writeFile(dir.filePath("stack.dat"), tiff), wideBox).bytes == tiff);
	// The TIFF states a size that covers the box; the JPEG's own does not
	const QByteArray misstated = tiffWithJpegPreview(ByteOrder::Big, 1, jpeg, { 640, 480 });
	CHECK(readEncodedImageForBox(writeFile(dir.filePath("misstated.tiff"), misstated), { 200, 200 }).bytes == misstated);
}

TEST_CASE("ImageDecoding::readEncodedImageForBox: a TIFF of 16 MiB or more is read as a preview upscaled at most twice", "[imagedecoding]")
{
	constexpr qsizetype MinFileSize = 16 * 1024 * 1024;
	constexpr ByteOrder Order = ByteOrder::Little;
	QTemporaryDir dir;
	REQUIRE(dir.isValid());

	// Upright, the preview is 32x64
	const QByteArray jpeg = encodeJpeg(JpegKind::Rgb);
	const QByteArray tiff = tiffWithJpegPreview(Order, 6, jpeg, JpegSize).leftJustified(MinFileSize, '\0');
	const QString path = writeFile(dir.filePath("large.tif"), tiff);
	const EncodedImage preview = readEncodedImageForBox(path, { 64, 1000 });
	CHECK(preview.bytes == jpeg);
	CHECK(preview.format == "tiff");
	CHECK(preview.orientation == QImageIOHandler::TransformationRotate90);
	CHECK(readEncodedImageForBox(path, { 65, 1000 }).bytes.size() == MinFileSize);

	const QString smallerPath = writeFile(dir.filePath("smaller.tif"), tiff.first(MinFileSize - 1));
	CHECK(readEncodedImageForBox(smallerPath, { 64, 1000 }).bytes.size() == MinFileSize - 1);

	// Of two previews in SubIFDs, the one with more pixels, listed second. A box it covers with margin still gets the smaller file.
	QImage smallImage{ JpegSize / 2, QImage::Format_RGB32 };
	smallImage.fill(LeftColor);
	QBuffer smallJpeg;
	REQUIRE(smallImage.save(&smallJpeg, "JPG"));
	const uint32_t firstSubIfd = 8 + ifdSize(1) + 8; // after IFD0 and its two offsets
	const uint32_t secondSubIfd = firstSubIfd + static_cast<uint32_t>(ifdAt(Order, 0, jpegPreviewEntries(Order, {}, 0, 0)).size());
	const uint32_t smallOffset = 2 * secondSubIfd - firstSubIfd, largeOffset = smallOffset + static_cast<uint32_t>(smallJpeg.size());
	const QByteArray twoPreviews = tiffHeader(Order) + ifdAt(Order, 8, { { 0x014A, LongType, 2, bytesOf(firstSubIfd, Order) + bytesOf(secondSubIfd, Order) } })
		+ ifdAt(Order, firstSubIfd, jpegPreviewEntries(Order, JpegSize / 2, smallOffset, static_cast<uint32_t>(smallJpeg.size())))
		+ ifdAt(Order, secondSubIfd, jpegPreviewEntries(Order, JpegSize, largeOffset, static_cast<uint32_t>(jpeg.size()))) + smallJpeg.data() + jpeg;
	const QString twoPreviewsPath = writeFile(dir.filePath("two-previews.tif"), twoPreviews.leftJustified(MinFileSize, '\0'));
	CHECK(readEncodedImageForBox(twoPreviewsPath, { 60, 60 }).bytes == jpeg);
	CHECK(readEncodedImageForBox(twoPreviewsPath, { 20, 20 }).bytes == smallJpeg.data());
}

TEST_CASE("ImageDecoding::readEncodedImageForBox: a TIFF is read as its uncompressed preview", "[imagedecoding]")
{
	static constexpr ByteOrder Order = ByteOrder::Big;
	static constexpr QSize PreviewSize{ 40, 30 };
	const QByteArray pixels = QByteArray{ "\xC8\x1E\x28", 3 }.repeated(PreviewSize.width() * PreviewSize.height()); // LeftColor
	// Chained after IFD0, as Capture One writes it
	const auto tiffWithBitmap = [](QSize size, const QByteArray& bitmap) {
		const uint32_t previewIfd = 8 + ifdSize(1);
		const auto previewEntries = [&](uint32_t offset) {
			std::vector<TestEntry> entries = jpegPreviewEntries(Order, size, offset, static_cast<uint32_t>(bitmap.size()));
			std::erase_if(entries, [](const TestEntry& entry) { return entry.tag == 0x0103 || entry.tag == 0x0106; });
			entries.push_back(shortEntry(0x0103, 1, Order)); // Compression: none
			entries.push_back(shortEntry(0x0106, 2, Order)); // PhotometricInterpretation: RGB
			return entries;
		};
		const uint32_t bitmapOffset = previewIfd + static_cast<uint32_t>(ifdAt(Order, 0, previewEntries(0)).size());
		return tiffHeader(Order) + ifdAt(Order, 8, { shortEntry(OrientationTag, 6, Order) }, previewIfd)
			+ ifdAt(Order, previewIfd, previewEntries(bitmapOffset)) + bitmap;
	};
	const QByteArray tiff = tiffWithBitmap(PreviewSize, pixels);

	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString path = writeFile(dir.filePath("bitmap-preview.tif"), tiff);

	// Upright, the preview is 30x40
	const EncodedImage preview = readEncodedImageForBox(path, { 20, 100 });
	CHECK(preview.bytes == "P6\n40 30\n255\n" + pixels);
	CHECK(preview.format == "tiff");
	CHECK(preview.orientation == QImageIOHandler::TransformationRotate90);
	const DecodedImage decoded = decodeForBox(preview, { 20, 100 });
	REQUIRE(decoded.image.size() == PreviewSize);
	CHECK(decoded.image.pixel(20, 15) == LeftColor);

	CHECK(readEncodedImageForBox(path, { 21, 100 }).bytes == tiff);
	// The bitmap is cut short
	const QByteArray truncated = tiff.chopped(1);
	CHECK(readEncodedImageForBox(writeFile(dir.filePath("truncated.tif"), truncated), { 20, 100 }).bytes == truncated);
	// A side longer than Qt's PPM reader accepts
	const QByteArray tooLong = tiffWithBitmap({ 32768, 1 }, QByteArray(32768 * 3, '\0'));
	CHECK(readEncodedImageForBox(writeFile(dir.filePath("too-long.tif"), tooLong), { 20, 100 }).bytes == tooLong);
}

static constexpr ByteOrder DngByteOrder = ByteOrder::Little;

// An uncompressed image of a DNG, stored as one strip at offset
[[nodiscard]] static std::vector<TestEntry> dngImageEntries(uint32_t subfileType, QSize size, uint16_t bits, uint16_t samples, uint16_t photometric, uint32_t offset)
{
	const auto width = static_cast<uint32_t>(size.width()), height = static_cast<uint32_t>(size.height());
	return { longEntry(0x00FE, subfileType, DngByteOrder), longEntry(0x0100, width, DngByteOrder), longEntry(0x0101, height, DngByteOrder),
		{ 0x0102, ShortType, samples, bytesOf(bits, DngByteOrder).repeated(samples) }, shortEntry(0x0103, 1, DngByteOrder),
		shortEntry(0x0106, photometric, DngByteOrder), longEntry(0x0111, offset, DngByteOrder), shortEntry(0x0115, samples, DngByteOrder),
		longEntry(0x0116, height, DngByteOrder), longEntry(0x0117, width * height * samples * bits / 8, DngByteOrder) };
}

// A DNG's main image: 16-bit, RGGB
[[nodiscard]] static std::vector<TestEntry> bayerImageEntries(QSize size, uint32_t offset)
{
	std::vector<TestEntry> entries = dngImageEntries(0, size, 16, 1, 32803, offset);
	entries.push_back({ 0x828D, ShortType, 2, bytesOf<uint16_t>(2, DngByteOrder).repeated(2) }); // CFARepeatPatternDim
	entries.push_back({ 0x828E, ByteType, 4, QByteArray{ "\0\1\1\2", 4 } });                    // CFAPattern
	return entries;
}

TEST_CASE("ImageDecoding::readEncodedImageForBox: a raw without a JPEG preview is read as its bitmap preview upscaled at most 4 times", "[imagedecoding]")
{
	// A DNG whose IFD0 is a 40x30 RGB preview, half black and half white, and whose SubIFD is a 320x240 Bayer image
	static constexpr ByteOrder Order = DngByteOrder;
	static constexpr QSize PreviewSize{ 40, 30 }, RawSize{ 320, 240 };
	const auto previewPixels = [&](uint16_t bits) {
		const qsizetype halfRowSize = PreviewSize.width() / 2 * 3 * bits / 8;
		return (QByteArray(halfRowSize, '\0') + QByteArray(halfRowSize, '\xFF')).repeated(PreviewSize.height());
	};
	const QByteArray bayer(RawSize.width() * RawSize.height() * 2, '\x10');

	const auto rawIfd = [&](uint32_t ifdOffset, uint32_t imageOffset) { return ifdAt(Order, ifdOffset, bayerImageEntries(RawSize, imageOffset)); };
	const auto previewIfd = [&](uint16_t bits, uint32_t subIfd, uint32_t pixelsOffset) {
		std::vector<TestEntry> entries = dngImageEntries(1, PreviewSize, bits, 3, 2, pixelsOffset);
		entries.push_back({ 0x010F, AsciiType, 5, ascii("Test") });
		entries.push_back({ 0x0110, AsciiType, 5, ascii("Test") });
		entries.push_back(shortEntry(OrientationTag, 6, Order));
		entries.push_back(longEntry(0x014A, subIfd, Order));
		entries.push_back({ 0xC612, ByteType, 4, QByteArray{ "\1\4\0\0", 4 } }); // DNGVersion
		return ifdAt(Order, 8, entries);
	};
	const auto dngWithPreview = [&](uint16_t bits) {
		const QByteArray pixels = previewPixels(bits);
		const uint32_t subIfd = 8 + static_cast<uint32_t>(previewIfd(bits, 0, 0).size()), pixelsOffset = subIfd + static_cast<uint32_t>(rawIfd(0, 0).size());
		return tiffHeader(Order) + previewIfd(bits, subIfd, pixelsOffset) + rawIfd(subIfd, pixelsOffset + static_cast<uint32_t>(pixels.size())) + pixels + bayer;
	};
	const QByteArray dng = dngWithPreview(8);

	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString path = writeFile(dir.filePath("bitmap-preview.dng"), dng);

	// Upright, the preview is 30x40
	const QSize box{ 120, 1000 };
	const EncodedImage preview = readEncodedImageForBox(path, box);
	REQUIRE(preview.error.isEmpty());
	CHECK(preview.bytes == "P6\n40 30\n255\n" + previewPixels(8));
	CHECK(preview.format == "dng");
	CHECK(preview.orientation == QImageIOHandler::TransformationRotate90);
	CHECK(preview.uprightFullSize == RawSize.transposed());
	CHECK_FALSE(preview.rawRendering.has_value());

	// The whole raw, to be rendered: the preview would be upscaled more, there is no box, or the read is not for a box
	for (const EncodedImage& whole : { readEncodedImageForBox(path, { 121, 1000 }), readEncodedImageForBox(path, {}), readEncodedImage(path, RawRendering::EmbeddedPreview) })
	{
		CHECK(whole.bytes == dng);
		CHECK(whole.rawRendering == RawRendering::HalfSize);
		CHECK(whole.uprightFullSize == RawSize.transposed());
	}

	// As stored too when LibRaw converts it: by default LibRaw turns a 16-bit preview upright
	const EncodedImage preview16Bit = readEncodedImageForBox(writeFile(dir.filePath("16-bit-preview.dng"), dngWithPreview(16)), box);
	CHECK(preview16Bit.bytes.startsWith("P6\n40 30\n255\n"));
	CHECK(preview16Bit.orientation == QImageIOHandler::TransformationRotate90);

	// Smooth at 4x, where an image that is not a preview shows its pixels plainly
	DecodedImage decoded = decodeForBox(preview, box);
	REQUIRE(decoded.image.size() == PreviewSize);
	REQUIRE(decoded.embeddedPreview);
	const auto hasGray = [&] {
		const QImage thumbnail = makeThumbnail(decoded, box, 1.0, false).convertToFormat(QImage::Format_Grayscale8);
		REQUIRE(thumbnail.size() == QSize{ 120, 160 });
		const std::span levels{ thumbnail.constBits(), static_cast<size_t>(thumbnail.sizeInBytes()) };
		return std::ranges::any_of(levels, [](uchar level) { return level > 64 && level < 192; });
	};
	CHECK(hasGray());
	decoded.embeddedPreview = false;
	CHECK_FALSE(hasGray());
}

TEST_CASE("ImageDecoding: a DNG with an identity color matrix renders with LibRaw's own matrix for the camera", "[imagedecoding]")
{
	using ColorMatrix = std::array<int32_t, 9>; // from XYZ to the camera's RGB, in 1/10000
	static constexpr QSize RawSize{ 320, 240 };
	// Evenly colored
	const auto renderedColor = [&](const char* make, const char* model, const ColorMatrix& matrix) {
		const auto rationals = [](const auto& numerators) {
			QByteArray values;
			for (const auto numerator : numerators)
				values += bytesOf(numerator, DngByteOrder) + bytesOf<uint32_t>(10000, DngByteOrder);
			return values;
		};
		const auto ifd = [&](uint32_t imageOffset) {
			std::vector<TestEntry> entries = bayerImageEntries(RawSize, imageOffset);
			entries.push_back({ 0x010F, AsciiType, static_cast<uint32_t>(ascii(make).size()), ascii(make) });
			entries.push_back({ 0x0110, AsciiType, static_cast<uint32_t>(ascii(model).size()), ascii(model) });
			entries.push_back({ 0xC612, ByteType, 4, QByteArray{ "\1\1\0\0", 4 } });                                      // DNGVersion
			entries.push_back({ 0xC621, SRationalType, 9, rationals(matrix) });                                            // ColorMatrix1
			entries.push_back({ 0xC628, RationalType, 3, rationals(std::array<uint32_t, 3>{ 5000, 10000, 6500 }) });       // AsShotNeutral
			return ifdAt(DngByteOrder, 8, entries);
		};
		const QByteArray redGreen = bytesOf<uint16_t>(12000, DngByteOrder) + bytesOf<uint16_t>(16000, DngByteOrder);
		const QByteArray greenBlue = bytesOf<uint16_t>(16000, DngByteOrder) + bytesOf<uint16_t>(7000, DngByteOrder);
		const QByteArray image = (redGreen.repeated(RawSize.width() / 2) + greenBlue.repeated(RawSize.width() / 2)).repeated(RawSize.height() / 2);
		const QByteArray dng = tiffHeader(DngByteOrder) + ifd(8 + static_cast<uint32_t>(ifd(0).size())) + image;

		const DecodedImage decoded = decode({ .bytes = dng, .format = "dng", .rawRendering = RawRendering::HalfSize });
		INFO(decoded.error.toStdString());
		REQUIRE(decoded.image.size() == RawSize / 2);
		return decoded.image.pixel(RawSize.width() / 4, RawSize.height() / 4);
	};

	constexpr ColorMatrix Identity{ 10000, 0, 0, 0, 10000, 0, 0, 0, 10000 }, AlmostIdentity{ 10001, 0, 0, 0, 10000, 0, 0, 0, 10000 };
	constexpr ColorMatrix LibRawEos5DMarkIII{ 6722, -635, -963, -4287, 12460, 2028, -908, 2162, 5668 };
	const QRgb expected = renderedColor("Canon", "Canon EOS 5D Mark III", LibRawEos5DMarkIII);
	CHECK(renderedColor("Canon", "Canon EOS 5D Mark III", Identity) == expected);
	CHECK_FALSE(isNear(renderedColor("Canon", "Canon EOS 5D Mark III", AlmostIdentity), expected));
	// LibRaw has no matrix for this camera: the file's is used
	CHECK(isNear(renderedColor("Test", "Test", Identity), renderedColor("Test", "Test", AlmostIdentity)));
}

// Hidden: renders every camera raw in the folder named by DARKROOM_RAW_SAMPLES in each way, reporting size and time
TEST_CASE("ImageDecoding: camera raw samples", "[.][rawsamples]")
{
	const QString folder = qEnvironmentVariable("DARKROOM_RAW_SAMPLES");
	REQUIRE_FALSE(folder.isEmpty());

	const QFileInfoList files = QDir{ folder }.entryInfoList(QDir::Files, QDir::Name);
	int smallerPreviews = 0; // boxes that got a preview other than the largest
	for (const QFileInfo& file : files)
	{
		if (!isRawFileSuffix(file.suffix().toLower()))
			continue;

		for (const RawRendering rawRendering : { RawRendering::EmbeddedPreview, RawRendering::HalfSize, RawRendering::Full })
		{
			QElapsedTimer timer;
			timer.start();
			const EncodedImage encoded = readEncodedImage(file.filePath(), rawRendering);
			const qint64 readMs = timer.restart();
			// For tuning LibRaw's stage weights: each reported fraction with the time it came at
			std::vector<double> fractions;
			QString progressLog;
			const DecodedImage decoded = decode(encoded, [&](double fraction) {
				fractions.push_back(fraction);
				progressLog += QStringLiteral(" %1 ms %2,").arg(timer.elapsed()).arg(fraction, 0, 'f', 2);
				return true;
			});
			const qint64 decodeMs = timer.elapsed();

			const QString report = QStringLiteral("%1, rendering %2: %3x%4, read %5 ms, decode %6 ms %7%8\nprogress:%9")
				.arg(file.fileName()).arg(static_cast<int>(rawRendering)).arg(decoded.image.width()).arg(decoded.image.height())
				.arg(readMs).arg(decodeMs).arg(decoded.error, decoded.damage, progressLog);
			WARN(report.toStdString());
			CHECK_FALSE(decoded.image.isNull());
			CHECK(decoded.damage.isEmpty());
			CHECK(decoded.format == file.suffix().toLower().toLatin1());
			CHECK(std::ranges::is_sorted(fractions));
			CHECK(std::ranges::all_of(fractions, [](double fraction) { return fraction >= 0.0 && fraction <= 1.0; }));
		}

		const DecodedImage abandoned = decode(readEncodedImage(file.filePath(), RawRendering::Full), [](double fraction) { return fraction < 0.5; });
		CHECK(abandoned.image.isNull());
		CHECK_FALSE(abandoned.error.isEmpty());

		// The rendering's predicted size, which the viewer lays its preview out at, is right within 2% per side
		for (const RawRendering rawRendering : { RawRendering::HalfSize, RawRendering::Full })
		{
			QSize predicted;
			const EncodedImage encoded = readEncodedImage(file.filePath(), rawRendering, [&](EncodedImage, QSize uprightRenderSize) {
				predicted = uprightRenderSize;
				return true;
			});
			if (predicted.isEmpty())
				continue; // no embedded JPEG preview

			const DecodedImage decoded = decode(encoded);
			const bool rotated = decoded.orientation.testFlag(QImageIOHandler::TransformationRotate90);
			const QSize rendered = rotated ? decoded.image.size().transposed() : decoded.image.size();
			WARN(QStringLiteral("%1, rendering %2: predicted %3x%4, rendered %5x%6").arg(file.fileName()).arg(static_cast<int>(rawRendering))
				.arg(predicted.width()).arg(predicted.height()).arg(rendered.width()).arg(rendered.height()).toStdString());
			CHECK(std::abs(predicted.width() - rendered.width()) <= 0.02 * rendered.width());
			CHECK(std::abs(predicted.height() - rendered.height()) <= 0.02 * rendered.height());
		}

		// A box's preview is the largest, or a smaller one that, turned upright, is at least 3/2 of its fit into the box
		const EncodedImage largestPreview = readEncodedImage(file.filePath(), RawRendering::EmbeddedPreview);
		CHECK(readEncodedImageForBox(file.filePath(), {}).bytes == largestPreview.bytes);
		if (largestPreview.rawRendering)
			continue; // no embedded JPEG preview

		const std::optional<ImageMetadata::JpegTraits> largestTraits = ImageMetadata::readJpegTraits(largestPreview.bytes);
		REQUIRE(largestTraits);
		const double largestAspectRatio = static_cast<double>(largestTraits->storedSize.width()) / largestTraits->storedSize.height();
		bool smallerWithSameAspectRatio = false; // some box got one
		// The last box is within each other one: a preview that suits any of them suits it too
		for (const QSize box : { QSize{ 160, 160 }, QSize{ 320, 320 }, QSize{ 100, 1024 }, QSize{ 100, 100 } })
		{
			const EncodedImage preview = readEncodedImageForBox(file.filePath(), box);
			const std::optional<ImageMetadata::JpegTraits> traits = ImageMetadata::readJpegTraits(preview.bytes);
			const QSize storedSize = traits ? traits->storedSize : QSize{};
			WARN(QStringLiteral("%1, box %2x%3: preview %4x%5, %6 of %7 bytes").arg(file.fileName()).arg(box.width()).arg(box.height())
				.arg(storedSize.width()).arg(storedSize.height()).arg(preview.bytes.size()).arg(largestPreview.bytes.size()).toStdString());
			CHECK(preview.orientation == largestPreview.orientation);
			CHECK(preview.format == largestPreview.format);
			if (preview.bytes == largestPreview.bytes)
				continue;

			++smallerPreviews;
			CHECK(preview.bytes.size() <= largestPreview.bytes.size());
			const bool turned = preview.orientation && preview.orientation->testFlag(QImageIOHandler::TransformationRotate90);
			const QSize uprightSize = turned ? storedSize.transposed() : storedSize;
			CHECK((2 * uprightSize.width() >= 3 * box.width() || 2 * uprightSize.height() >= 3 * box.height()));

			// A preview padded with bars is not used where a smaller one than the largest without them suits the box
			const double aspectRatio = static_cast<double>(storedSize.width()) / storedSize.height();
			const bool sameAspectRatio = std::abs(aspectRatio / largestAspectRatio - 1.0) < 0.05;
			smallerWithSameAspectRatio = smallerWithSameAspectRatio || sameAspectRatio;
			if (box == QSize{ 100, 100 })
				CHECK(sameAspectRatio == smallerWithSameAspectRatio);
		}
	}
	// Requires a sample with a smaller JPEG preview that suits one of the boxes
	CHECK(smallerPreviews > 0);
}

// Hidden: writes the data scripts/fit_tone_curve.py fits decodeRaw()'s tone curve to, into the folder named by DARKROOM_TONE_CURVE_DATA.
// For every camera raw at the top level of the folder named by DARKROOM_RAW_SAMPLES:
//   <raw file name>.ppm, or .pgm for a monochrome raw - its half-size rendering before the tone curve, box-averaged to about 480 pixels wide
//   <raw file name>.jpg - its embedded JPEG preview, when it has one
//   an entry in samples.json - the raw's file name, the two exposures decodeRaw() applies before the curve, whether the preview exists and is Adobe RGB
TEST_CASE("ImageDecoding: tone curve fitting data", "[.][tonecurvedata]")
{
	const QString samplesFolder = qEnvironmentVariable("DARKROOM_RAW_SAMPLES");
	const QString dataFolderPath = qEnvironmentVariable("DARKROOM_TONE_CURVE_DATA");
	REQUIRE_FALSE(samplesFolder.isEmpty());
	REQUIRE_FALSE(dataFolderPath.isEmpty());
	REQUIRE(QDir{}.mkpath(dataFolderPath));
	const QDir dataFolder{ dataFolderPath };

	QJsonArray samples;
	for (const QFileInfo& file : QDir{ samplesFolder }.entryInfoList(QDir::Files, QDir::Name))
	{
		if (!isRawFileSuffix(file.suffix().toLower()))
			continue;

		INFO(file.fileName().toStdString());
		QFile raw{ file.filePath() };
		REQUIRE(raw.open(QIODevice::ReadOnly));
		const LinearRawRendering linear = decodeRawLinear(raw.readAll(), RawRendering::HalfSize);
		CHECK(linear.error.isEmpty());
		if (linear.image.isNull())
			continue;

		const bool gray = linear.image.format() == QImage::Format_Grayscale16;
		writeFile(dataFolder.filePath(file.fileName() + (gray ? ".pgm" : ".ppm")), boxAveragedNetpbm(linear.image, std::max(1, linear.image.width() / 480)));

		const EncodedImage preview = readEncodedImage(file.filePath(), RawRendering::EmbeddedPreview);
		const bool hasPreview = !preview.rawRendering && !preview.bytes.isEmpty();
		if (hasPreview)
			writeFile(dataFolder.filePath(file.fileName() + ".jpg"), preview.bytes);

		samples.append(QJsonObject{
			{ "raw", file.fileName() },
			{ "cameraExposureEv", linear.cameraExposureEv },
			{ "previewShiftEv", linear.previewShiftEv },
			{ "preview", hasPreview },
			{ "previewAdobeRgb", preview.adobeRgb },
		});
	}
	writeFile(dataFolder.filePath("samples.json"), QJsonDocument{ samples }.toJson());
}

TEST_CASE("ImageDecoding::applyOrientation: every transformation as EXIF defines it", "[imagedecoding]")
{
	constexpr int W = 3;
	constexpr int H = 2;
	QImage source{ W, H, QImage::Format_RGB32 };
	for (int y = 0; y < H; ++y)
	{
		for (int x = 0; x < W; ++x)
			source.setPixel(x, y, qRgb(x * 80, y * 80, 0));
	}

	struct Expected
	{
		QImageIOHandler::Transformations orientation;
		bool turned;
		QPoint (*sourceOf)(int x, int y); // the source pixel shown at (x, y)
	};
	const Expected expected[]{
		{ QImageIOHandler::TransformationNone, false, [](int x, int y) { return QPoint{ x, y }; } },
		{ QImageIOHandler::TransformationMirror, false, [](int x, int y) { return QPoint{ W - 1 - x, y }; } },
		{ QImageIOHandler::TransformationFlip, false, [](int x, int y) { return QPoint{ x, H - 1 - y }; } },
		{ QImageIOHandler::TransformationRotate180, false, [](int x, int y) { return QPoint{ W - 1 - x, H - 1 - y }; } },
		{ QImageIOHandler::TransformationRotate90, true, [](int x, int y) { return QPoint{ y, H - 1 - x }; } },          // clockwise
		{ QImageIOHandler::TransformationFlipAndRotate90, true, [](int x, int y) { return QPoint{ y, x }; } },           // transpose
		{ QImageIOHandler::TransformationMirrorAndRotate90, true, [](int x, int y) { return QPoint{ W - 1 - y, H - 1 - x }; } }, // transverse
		{ QImageIOHandler::TransformationRotate270, true, [](int x, int y) { return QPoint{ W - 1 - y, x }; } },         // counterclockwise
	};

	for (const Expected& e : expected)
	{
		CAPTURE(e.orientation.toInt());
		QImage image = source;
		applyOrientation(image, e.orientation);
		REQUIRE(image.size() == (e.turned ? source.size().transposed() : source.size()));
		for (int y = 0; y < image.height(); ++y)
		{
			for (int x = 0; x < image.width(); ++x)
			{
				CAPTURE(x, y);
				REQUIRE(image.pixel(x, y) == source.pixel(e.sourceOf(x, y)));
			}
		}
	}
}
