#include "ImageDecoding/ColorManagement.h"
#include "ImageDecoding/ImageDecoding.h"
#include "ImageEncoding/ImageEncoding.h"
#include "ImageMetadata/RawExif.h"
#include "EmbeddedMetadata.h" // image-metadata
#include "Exif.h" // image-metadata
#include "MetadataTestData.h" // image-metadata
#include "Xmp.h" // image-metadata
#include "TestHelpers.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <turbojpeg.h>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <vector>

using namespace ImageEncoding;

namespace {

[[nodiscard]] QByteArray readFile(const QString& path)
{
	QFile file{ path };
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

[[nodiscard]] QImage grayImage()
{
	QImage image{ 40, 30, QImage::Format_RGB32 };
	image.fill(Qt::gray);
	return image;
}

// TJSAMP_*; -1 when jpeg is not one libjpeg-turbo reads
[[nodiscard]] int jpegSubsampling(const QByteArray& jpeg)
{
	const std::unique_ptr<void, decltype(&tj3Destroy)> handle{ tj3Init(TJINIT_DECOMPRESS), &tj3Destroy };
	if (tj3DecompressHeader(handle.get(), reinterpret_cast<const unsigned char*>(jpeg.constData()), static_cast<size_t>(jpeg.size())) != 0)
		return -1;
	return tj3Get(handle.get(), TJPARAM_SUBSAMP);
}

} // namespace

TEST_CASE("ImageEncoding: JPEG and PNG are writable and take the source's metadata; JPEG is lossy", "[imageencoding]")
{
	const QStringList types = writableMimeTypes();
	REQUIRE(types.contains("image/jpeg"));
	REQUIRE(types.contains("image/png"));
	REQUIRE(isLossy("image/jpeg"));
	REQUIRE_FALSE(isLossy("image/png"));
	REQUIRE(takesSourceMetadata("image/jpeg"));
	REQUIRE(takesSourceMetadata("image/png"));
	REQUIRE_FALSE(takesSourceMetadata("image/tiff"));
}

TEST_CASE("ImageEncoding: a JPEG and a PNG carry the source's EXIF fitted to the image", "[imageencoding]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QByteArray source = QByteArray{ "\xFF\xD8" } + exifSegment(exifTiff(ByteOrder::Little, { { OrientationTag, 6 } })) + QByteArray{ "\xFF\xD9" };
	const QImage image = grayImage();

	const QString jpegPath = dir.filePath("out.jpg");
	REQUIRE(writeImage(image, {}, jpegPath, { .mimeType = "image/jpeg" }, source).isEmpty());
	const QByteArray jpeg = readFile(jpegPath);
	const std::optional<QByteArrayView> exif = ImageMetadata::findExifApp1(jpeg);
	REQUIRE(exif);
	const QByteArray expected = ImageMetadata::metadataForOutput(source, image.size()).exifTiff;
	REQUIRE_FALSE(expected.isEmpty());
	REQUIRE(exif->toByteArray() == exifPayload(expected));
	REQUIRE(ImageDecoding::decode(jpeg).image.size() == image.size());

	const QString pngPath = dir.filePath("out.png");
	REQUIRE(writeImage(image, {}, pngPath, { .mimeType = "image/png" }, source).isEmpty());
	const QByteArray png = readFile(pngPath);
	REQUIRE(ImageMetadata::readEmbeddedMetadata(png).exif == ImageMetadata::exifTagsFromTiff(expected));
	const ImageDecoding::DecodedImage decoded = ImageDecoding::decode(png);
	REQUIRE(decoded.image == image);
	REQUIRE(decoded.orientation == QImageIOHandler::TransformationNone);
}

TEST_CASE("ImageEncoding: EXIF too large for a JPEG is reported and kept in a PNG", "[imageencoding]")
{
	const auto sourceWithDescriptionOf = [](qsizetype size) {
		const TestEntry description{ 0x010E, AsciiType, static_cast<uint32_t>(size), QByteArray(size - 1, 'x') + '\0' };
		return QByteArray{ "\x89PNG\r\n\x1A\n", 8 } + pngChunk("IHDR", QByteArray(13, '\0')) + pngChunk("eXIf", tiffWithIfds(ByteOrder::Little, { description }))
			+ pngChunk("IEND", {});
	};
	const QByteArray small = sourceWithDescriptionOf(1000), large = sourceWithDescriptionOf(70000);

	REQUIRE_FALSE(encodeImage(grayImage(), {}, { .mimeType = "image/jpeg" }, small).exifTooLarge);
	const EncodedFile jpeg = encodeImage(grayImage(), {}, { .mimeType = "image/jpeg" }, large);
	REQUIRE(jpeg.exifTooLarge);
	REQUIRE_FALSE(ImageMetadata::findExifApp1(jpeg.bytes));

	const EncodedFile png = encodeImage(grayImage(), {}, { .mimeType = "image/png" }, large);
	REQUIRE_FALSE(png.exifTooLarge);
	REQUIRE(ImageMetadata::readEmbeddedMetadata(png.bytes).exif == ImageMetadata::readEmbeddedMetadata(large).exif);
}

TEST_CASE("ImageEncoding: a JPEG and a PNG carry the source's descriptive XMP once; the image's other texts stay", "[imageencoding]")
{
	const QByteArray packet = "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"><rdf:Description"
		" xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" xmlns:tiff=\"http://ns.adobe.com/tiff/1.0/\" xmp:Rating=\"4\" tiff:Orientation=\"6\"/></rdf:RDF></x:xmpmeta>";
	const QByteArray expected = ImageMetadata::descriptiveXmp(packet);
	REQUIRE_FALSE(expected.isEmpty());
	const QByteArray jpegSource = ImageMetadata::jpegWithXmp(jpegFile(exifSegment(exifTiff(ByteOrder::Little, { { OrientationTag, 6 } }))), packet);
	const QByteArray pngSource = ImageMetadata::pngWithXmp(encodeImage(grayImage(), {}, { .mimeType = "image/png" }, {}).bytes, packet);
	// As Qt reads a PNG with XMP
	QImage image = grayImage();
	image.setText("XML:com.adobe.xmp", QString::fromUtf8(packet));
	image.setText("Description", "A lake");

	for (const QByteArray& source : { jpegSource, pngSource })
	{
		const QByteArray jpeg = encodeImage(image, {}, { .mimeType = "image/jpeg" }, source).bytes;
		CHECK(ImageMetadata::readEmbeddedMetadata(jpeg).xmp == expected);
		CHECK(ImageDecoding::decode(jpeg).error.isEmpty());

		const QByteArray png = encodeImage(image, {}, { .mimeType = "image/png" }, source).bytes;
		CHECK(ImageMetadata::readEmbeddedMetadata(png).xmp == expected);
		CHECK(png.count("XML:com.adobe.xmp" + QByteArray(1, '\0')) == 1);
		const QImage decoded = ImageDecoding::decode(png).image;
		CHECK(decoded == image);
		CHECK(decoded.text("Description") == "A lake");

		for (const char* mimeType : { "image/jpeg", "image/png" })
			CHECK(ImageMetadata::readEmbeddedMetadata(encodeImage(image, {}, { .mimeType = mimeType, .removeMetadata = true }, source).bytes).xmp.isEmpty());
	}
	// EXIF requires its APP1 before the others
	const QByteArray jpeg = encodeImage(image, {}, { .mimeType = "image/jpeg" }, jpegSource).bytes;
	CHECK(jpeg.indexOf("Exif") > 0);
	CHECK(jpeg.indexOf("Exif") < jpeg.indexOf("http://ns.adobe.com/xap/1.0/"));
}

TEST_CASE("ImageEncoding: XMP too large to read is reported and left out", "[imageencoding]")
{
	const QByteArray packet = "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"><rdf:Description xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" xmp:Rating=\"4\"/></rdf:RDF>";
	const QByteArray plain = encodeImage(grayImage(), {}, { .mimeType = "image/png" }, {}).bytes;
	const QByteArray small = ImageMetadata::pngWithXmp(plain, packet);
	const QByteArray large = ImageMetadata::pngWithXmp(plain, packet + QByteArray(ImageMetadata::MaxXmpSize, ' '));
	for (const char* mimeType : { "image/jpeg", "image/png" })
	{
		CAPTURE(mimeType);
		const EncodedFile withSmall = encodeImage(grayImage(), {}, { .mimeType = mimeType }, small);
		CHECK_FALSE(withSmall.xmpTooLarge);
		CHECK_FALSE(ImageMetadata::readEmbeddedMetadata(withSmall.bytes).xmp.isEmpty());
		const EncodedFile withLarge = encodeImage(grayImage(), {}, { .mimeType = mimeType }, large);
		CHECK(withLarge.xmpTooLarge);
		CHECK(ImageMetadata::readEmbeddedMetadata(withLarge.bytes).xmp.isEmpty());
		CHECK_FALSE(encodeImage(grayImage(), {}, { .mimeType = mimeType, .removeMetadata = true }, large).xmpTooLarge);
	}
}

TEST_CASE("ImageEncoding: removeMetadata keeps only the pixels and their color profile", "[imageencoding]")
{
	const QByteArray source = QByteArray{ "\xFF\xD8" } + exifSegment(exifTiff(ByteOrder::Little, { { OrientationTag, 6 } })) + QByteArray{ "\xFF\xD9" };
	constexpr int SourceDotsPerMeter = 12300; // a multiple of 100: Qt's TIFF writer rounds others to whole DPI
	QImage trueColor = grayImage();
	QImage indexed{ 40, 30, QImage::Format_Indexed8 };
	indexed.setColorTable({ qRgb(200, 30, 40), qRgb(10, 20, 220) });
	indexed.fill(1);
	for (QImage* image : { &trueColor, &indexed })
	{
		image->setText("Description", "A lake");
		image->setDotsPerMeterX(SourceDotsPerMeter);
		image->setDotsPerMeterY(SourceDotsPerMeter);

		for (const char* mimeType : { "image/jpeg", "image/png", "image/tiff" })
		{
			CAPTURE(mimeType, image->format());
			const auto encoded = [&](bool removeMetadata) {
				return encodeImage(*image, ImageDecoding::adobeRgbIccProfile(), { .mimeType = mimeType, .removeMetadata = removeMetadata }, source).bytes;
			};
			const QByteArray kept = encoded(false), stripped = encoded(true);
			const ImageDecoding::DecodedImage decodedKept = ImageDecoding::decode(kept), decodedStripped = ImageDecoding::decode(stripped);
			CHECK(decodedStripped.image == decodedKept.image);
			CHECK_FALSE(decodedStripped.iccProfile.isEmpty());
			CHECK(decodedStripped.iccProfile == decodedKept.iccProfile);
			CHECK(decodedStripped.image.textKeys().isEmpty());

			if (takesSourceMetadata(mimeType))
			{
				CHECK_FALSE(ImageMetadata::readEmbeddedMetadata(kept).exif.entries.empty());
				CHECK(ImageMetadata::readEmbeddedMetadata(stripped).exif.entries.empty());
			}
			CHECK(decodedKept.image.dotsPerMeterX() == SourceDotsPerMeter);
			CHECK(decodedStripped.image.dotsPerMeterX() != SourceDotsPerMeter);
			if (QByteArrayView{ mimeType } == "image/png")
				CHECK_FALSE(decodedKept.image.textKeys().isEmpty());
		}
	}
}

TEST_CASE("ImageEncoding: a JPEG states the image's resolution in its JFIF header; none for Qt's default or one JFIF cannot hold", "[imageencoding]")
{
	// The units, then the horizontal and vertical densities, big-endian
	const auto jfifDensity = [](QSize dotsPerMeter, const EncodingOptions& options = { .mimeType = "image/jpeg" }) {
		QImage image = grayImage();
		if (!dotsPerMeter.isEmpty())
		{
			image.setDotsPerMeterX(dotsPerMeter.width());
			image.setDotsPerMeterY(dotsPerMeter.height());
		}
		const QByteArray jpeg = encodeImage(image, {}, options, {}).bytes;
		REQUIRE(jpeg.sliced(6, 5) == QByteArray{ "JFIF\0", 5 });
		return jpeg.sliced(13, 5);
	};
	const auto density = [](char units, uint16_t x, uint16_t y) { return QByteArray(1, units) + bytesOf(x, ByteOrder::Big) + bytesOf(y, ByteOrder::Big); };
	const QByteArray unstated = density(0, 1, 1);

	CHECK(jfifDensity({ 11811, 5906 }) == density(1, 300, 150));
	CHECK(jfifDensity({ 11800, 6000 }) == density(2, 118, 60));
	CHECK(jfifDensity({}) == unstated);
	CHECK(jfifDensity({ 1, 1 }) == unstated);
	CHECK(jfifDensity({ 11811, 5906 }, { .mimeType = "image/jpeg", .removeMetadata = true }) == unstated);
}

TEST_CASE("ImageEncoding: a JPEG embeds the ICC profile and has the chroma subsampling asked for", "[imageencoding]")
{
	const QByteArray& profile = ImageDecoding::adobeRgbIccProfile();
	const auto encoded = [&](const QImage& image, JpegSubsampling subsampling) {
		const EncodedFile jpeg = encodeImage(image, profile, { .mimeType = "image/jpeg", .jpegSubsampling = subsampling }, {});
		REQUIRE(jpeg.error.isEmpty());
		return jpeg.bytes;
	};

	const QByteArray jpeg = encoded(grayImage(), JpegSubsampling::Chroma444);
	REQUIRE(ImageDecoding::decode(jpeg).iccProfile == profile);
	REQUIRE(jpegSubsampling(jpeg) == TJSAMP_444);
	REQUIRE(jpegSubsampling(encoded(grayImage(), JpegSubsampling::Chroma420)) == TJSAMP_420);
	REQUIRE(jpegSubsampling(encoded(grayImage().convertToFormat(QImage::Format_Grayscale8), JpegSubsampling::Chroma420)) == TJSAMP_GRAY);
}

TEST_CASE("ImageEncoding: a Y'CbCr 4:2:0 JPEG decodes back to its planes at its own size only", "[imageencoding]")
{
	constexpr int Width = 64, Height = 48;
	constexpr size_t LumaBytes = size_t{ Width } * Height;
	std::vector<uint8_t> source(LumaBytes * 3 / 2);
	for (size_t i = 0; i < LumaBytes; ++i)
		source[i] = static_cast<uint8_t>(16 + (i % Width) * 3);
	std::fill(source.begin() + LumaBytes, source.begin() + LumaBytes * 5 / 4, uint8_t{ 100 });
	std::fill(source.begin() + LumaBytes * 5 / 4, source.end(), uint8_t{ 160 });
	const uint8_t* const sourcePlanes[3]{ source.data(), source.data() + LumaBytes, source.data() + LumaBytes * 5 / 4 };
	const int strides[3]{ Width, Width / 2, Width / 2 };
	const QByteArray jpeg = encodeYuv420Jpeg(sourcePlanes, strides, { Width, Height }, 95, false);
	REQUIRE(jpegSubsampling(jpeg) == TJSAMP_420);

	std::vector<uint8_t> decoded(source.size());
	uint8_t* const planes[3]{ decoded.data(), decoded.data() + LumaBytes, decoded.data() + LumaBytes * 5 / 4 };
	REQUIRE(ImageDecoding::decodeYuv420Jpeg(jpeg, { Width, Height }, planes, strides));
	int largestDifference = 0;
	for (size_t i = 0; i < source.size(); ++i)
		largestDifference = std::max(largestDifference, std::abs(int{ source[i] } - int{ decoded[i] }));
	REQUIRE(largestDifference <= 3);

	REQUIRE_FALSE(ImageDecoding::decodeYuv420Jpeg(jpeg, { Width - 2, Height }, planes, strides));
	REQUIRE_FALSE(ImageDecoding::decodeYuv420Jpeg(QByteArray{ "not a JPEG" }, { Width, Height }, planes, strides));
	// The header reads, the scan does not
	REQUIRE_FALSE(ImageDecoding::decodeYuv420Jpeg(jpeg.left(jpeg.size() - 64), { Width, Height }, planes, strides));
	const QImage gray = grayImage();
	const EncodedFile jpeg444 = encodeImage(gray, {}, { .mimeType = "image/jpeg", .jpegSubsampling = JpegSubsampling::Chroma444 }, {});
	REQUIRE(jpegSubsampling(jpeg444.bytes) == TJSAMP_444);
	REQUIRE_FALSE(ImageDecoding::decodeYuv420Jpeg(jpeg444.bytes, gray.size(), planes, strides));
}

TEST_CASE("ImageEncoding: a Y'CbCr 4:2:0 JPEG decodes DCT-reduced to dctScaledSize planes padded to even sides by repeating the edge", "[imageencoding]")
{
	constexpr int Width = 72, Height = 40;
	constexpr size_t LumaBytes = size_t{ Width } * Height;
	std::vector<uint8_t> source(LumaBytes * 3 / 2, uint8_t{ 120 });
	std::fill(source.begin() + LumaBytes, source.begin() + LumaBytes * 5 / 4, uint8_t{ 100 });
	std::fill(source.begin() + LumaBytes * 5 / 4, source.end(), uint8_t{ 160 });
	const uint8_t* const sourcePlanes[3]{ source.data(), source.data() + LumaBytes, source.data() + LumaBytes * 5 / 4 };
	const int sourceStrides[3]{ Width, Width / 2, Width / 2 };
	const QByteArray jpeg = encodeYuv420Jpeg(sourcePlanes, sourceStrides, { Width, Height }, 95, false);

	const QSize scaled = ImageDecoding::dctScaledSize({ Width, Height }, 3);
	REQUIRE(scaled == QSize{ 27, 15 });
	const QSize padded{ 28, 16 };
	const QSize chroma = padded / 2;
	// Each plane is followed by guard bytes that the decode must leave untouched
	static constexpr uint8_t Guard = 0xA5;
	static constexpr size_t GuardBytes = 64;
	const auto planeBytes = [](QSize size) { return static_cast<size_t>(size.width()) * size.height(); };
	std::vector<uint8_t> luma(planeBytes(padded) + GuardBytes, Guard), cb(planeBytes(chroma) + GuardBytes, Guard), cr(planeBytes(chroma) + GuardBytes, Guard);
	uint8_t* const planes[3]{ luma.data(), cb.data(), cr.data() };
	const int strides[3]{ padded.width(), chroma.width(), chroma.width() };
	REQUIRE(ImageDecoding::decodeYuv420Jpeg(jpeg, { Width, Height }, planes, strides, 3));

	const auto planeHolds = [&](const std::vector<uint8_t>& plane, QSize size, int value) {
		const auto sampleMatches = [value](uint8_t sample) { return std::abs(int{ sample } - value) <= 3; };
		return std::all_of(plane.begin(), plane.begin() + static_cast<ptrdiff_t>(planeBytes(size)), sampleMatches)
			&& std::all_of(plane.begin() + static_cast<ptrdiff_t>(planeBytes(size)), plane.end(), [](uint8_t byte) { return byte == Guard; });
	};
	REQUIRE(planeHolds(luma, padded, 120));
	REQUIRE(planeHolds(cb, chroma, 100));
	REQUIRE(planeHolds(cr, chroma, 160));

	// The padding column and row repeat the edge exactly
	const auto lumaAt = [&](int x, int y) { return luma[static_cast<size_t>(y) * padded.width() + x]; };
	bool edgeRepeated = true;
	for (int y = 0; y < padded.height(); ++y)
		edgeRepeated = edgeRepeated && lumaAt(scaled.width(), y) == lumaAt(scaled.width() - 1, y);
	for (int x = 0; x < padded.width(); ++x)
		edgeRepeated = edgeRepeated && lumaAt(x, scaled.height()) == lumaAt(x, scaled.height() - 1);
	REQUIRE(edgeRepeated);
}

TEST_CASE("ImageEncoding: a JPEG of a transparent image is white", "[imageencoding]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	QImage transparent{ 16, 16, QImage::Format_ARGB32_Premultiplied };
	transparent.fill(Qt::transparent);

	const QString path = dir.filePath("out.jpg");
	REQUIRE(writeImage(transparent, {}, path, { .mimeType = "image/jpeg", .quality = 100 }, {}).isEmpty());
	const QImage written = ImageDecoding::decode(readFile(path)).image;
	REQUIRE(written.size() == transparent.size());
	REQUIRE(qGray(written.pixel(8, 8)) >= 250);
}

TEST_CASE("ImageEncoding: a TIFF is compressed and lossless", "[imageencoding]")
{
	REQUIRE(writableMimeTypes().contains("image/tiff"));
	QImage flat{ 256, 256, QImage::Format_RGB32 };
	flat.fill(qRgb(40, 120, 200));

	const EncodedFile encoded = encodeImage(flat, {}, { .mimeType = "image/tiff" }, {});
	INFO(encoded.error.toStdString());
	REQUIRE(!encoded.bytes.isEmpty());
	// Uncompressed, the samples alone take 256 * 256 * 3 bytes
	CHECK(encoded.bytes.size() < 256 * 256 * 3 / 10);
	const QImage decoded = QImage::fromData(encoded.bytes).convertToFormat(QImage::Format_RGB32);
	CHECK(decoded == flat);
}

TEST_CASE("ImageEncoding: a failed write leaves the target as it was", "[imageencoding]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString path = writeFile(dir.filePath("out.png"), "old");

	REQUIRE_FALSE(writeImage(QImage{}, {}, path, { .mimeType = "image/png" }, {}).isEmpty());
	REQUIRE(readFile(path) == "old");
	REQUIRE_FALSE(writeImage(grayImage(), {}, dir.filePath("missing/out.png"), { .mimeType = "image/png" }, {}).isEmpty());
}

TEST_CASE("ImageEncoding: writeFileAtomically runs beforeReplacing before the file takes its path", "[imageencoding]")
{
	QTemporaryDir dir;
	REQUIRE(dir.isValid());
	const QString path = dir.filePath("out.bin");
	QByteArray seenBeforeReplacing = "unset";
	REQUIRE(writeFileAtomically(path, "new", [&] { seenBeforeReplacing = readFile(path); return QString{}; }).isEmpty());
	REQUIRE(seenBeforeReplacing.isEmpty()); // no file there yet
	REQUIRE(readFile(path) == "new");

	// An error it returns fails the write
	REQUIRE(writeFileAtomically(path, "newer", [] { return QStringLiteral("refused"); }) == "refused");
	REQUIRE(readFile(path) == "new");
	REQUIRE(QDir{ dir.path() }.entryList(QDir::Files) == QStringList{ "out.bin" }); // no temporary file is left
}
