#include "ImageDecoding/ImageDecoding.h"
#include "ImageDecoding/LibRawDecoder.h"
#include "ImageMetadata/ImageInfo.h"
#include "ImageMetadata/RawExif.h"
#include "CaptureMetadata.h" // image-metadata
#include "EmbeddedMetadata.h" // image-metadata
#include "Exif.h" // image-metadata
#include "MetadataRows.h" // image-metadata
#include "MetadataTestData.h" // image-metadata
#include "buffered_reader.hpp" // thin_io
#include "qt_paths.hpp"        // thin_io

#include "3rdparty/catch2/catch.hpp"

#include <QBuffer>
#include <QByteArray>
#include <QColorSpace>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSize>
#include <QString>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

using namespace ImageMetadata;

TEST_CASE("exifApp1ForOutput: empty for a JPEG without EXIF or a file holding none", "[exif]")
{
	REQUIRE(exifApp1ForOutput(jpegFile({}), QSize{ 300, 200 }).isEmpty());
	REQUIRE(exifApp1ForOutput(jpegFile(segment(0xE1, "http://ns.adobe.com/xap/1.0/")), QSize{ 300, 200 }).isEmpty());
	REQUIRE(exifApp1ForOutput(QByteArray{ "not an image" }, QSize{ 300, 200 }).isEmpty());
}

TEST_CASE("exifApp1ForOutput: the EXIF a TIFF or a PNG embeds", "[exif]")
{
	const QByteArray tiff = tiffWithIfds(ByteOrder::Big,
		{ { MakeTag, AsciiType, 6, ascii("Canon") }, { OrientationTag, ShortType, 1, bytesOf<uint16_t>(6, ByteOrder::Big) } },
		{ { 0x829A, RationalType, 1, bytesOf<uint32_t>(1, ByteOrder::Big) + bytesOf<uint32_t>(250, ByteOrder::Big) } }); // ExposureTime
	const QByteArray png = QByteArray{ "\x89PNG\r\n\x1A\n", 8 } + pngChunk("IHDR", QByteArray(13, '\0')) + pngChunk("eXIf", tiff) + pngChunk("IEND", {});
	const QSize outputSize{ 300, 200 };
	ExifTags expected = exifTagsFromTiff(tiff);
	prepareExifTagsForOutput(expected, outputSize);

	CHECK(sortedEntries(exifTagsFromApp1(exifApp1ForOutput(tiff, outputSize)).entries) == sortedEntries(expected.entries));
	CHECK(sortedEntries(exifTagsFromApp1(exifApp1ForOutput(png, outputSize)).entries) == sortedEntries(expected.entries));
}

// Hidden: reads the EXIF of every camera raw at the top level of the folder named by DARKROOM_RAW_SAMPLES, reporting what each directory holds
TEST_CASE("exifTagsFromRaw: camera raw samples", "[.][rawexif]")
{
	const QString folder = qEnvironmentVariable("DARKROOM_RAW_SAMPLES");
	REQUIRE_FALSE(folder.isEmpty());

	for (const QFileInfo& file : QDir{ folder }.entryInfoList(QDir::Files, QDir::Name))
	{
		if (!ImageDecoding::rawFileSuffixes().contains(file.suffix().toLower()))
			continue;

		QFile input{ file.filePath() };
		REQUIRE(input.open(QIODevice::ReadOnly));
		const QByteArray bytes = input.readAll();
		const ExifTags tags = exifTagsFromRaw(bytes);

		const auto entryCount = [&](ExifDirectory directory) { return std::ranges::count(tags.entries, directory, &ExifEntry::directory); };
		const auto text = [&](ExifDirectory directory, uint16_t tag) {
			const ExifEntry* entry = findEntry(tags, directory, tag);
			return entry ? QString::fromLatin1(entry->value.constData()) : QStringLiteral("none");
		};
		WARN(QStringLiteral("%1: IFD0 %2, Exif %3, GPS %4, interoperability %5 entries; Make %6, DateTimeOriginal %7")
			.arg(file.fileName()).arg(entryCount(ExifDirectory::Ifd0)).arg(entryCount(ExifDirectory::Exif)).arg(entryCount(ExifDirectory::Gps))
			.arg(entryCount(ExifDirectory::Interoperability)).arg(text(ExifDirectory::Ifd0, MakeTag), text(ExifDirectory::Exif, 0x9003)).toStdString());
		CHECK(findEntry(tags, ExifDirectory::Ifd0, MakeTag));
		CHECK(findEntry(tags, ExifDirectory::Exif, 0x9003)); // DateTimeOriginal
		CHECK_FALSE(findEntry(tags, ExifDirectory::Exif, MakerNoteTag));

		thin_io::buffered_reader reader{ ImageDecoding::LibRawReadWindowSize };
		REQUIRE(reader.open(thin_io::native_path(file.filePath()).data()));
		const std::optional<ImageDecoding::RawMetadata> metadata = ImageDecoding::readRawMetadata(reader);
		REQUIRE(metadata);
		CHECK(metadata->exif == tags);
		CHECK_FALSE(metadata->uprightSize.isEmpty());
		const std::optional<LensSpecification>& lens = metadata->lensSpecification;
		const QString lensSpecification = lens ? QStringLiteral("%1-%2 mm f/%3-%4").arg(lens->minFocalLength).arg(lens->maxFocalLength)
			.arg(lens->fNumberAtMinFocal.value_or(0)).arg(lens->fNumberAtMaxFocal.value_or(0)) : QStringLiteral("none");
		WARN(QStringLiteral("%1: lens \"%2\", lens specification %3, lens serial \"%4\", body serial \"%5\", ICC profile %6 bytes, bit depth %7").arg(file.fileName(),
			metadata->lens, lensSpecification, metadata->lensSerial, metadata->bodySerial).arg(metadata->iccProfile.size())
			.arg(metadata->bitDepth ? bitDepthText(*metadata->bitDepth) : QStringLiteral("none")).toStdString());
		CHECK(metadata->bitDepth);

		const QSize outputSize{ 1200, 800 };
		ExifTags expected = tags;
		prepareExifTagsForOutput(expected, outputSize);
		const QByteArray payload = exifApp1ForOutput(bytes, outputSize);
		CHECK_FALSE(payload.isEmpty());
		CHECK(sortedEntries(exifTagsFromApp1(payload).entries) == sortedEntries(expected.entries));
	}
}

TEST_CASE("readImageInfo: a JPEG's EXIF/comments/upright size; a PNG's text chunks/EXIF/color profile", "[exif]")
{
	QTemporaryDir folder;
	REQUIRE(folder.isValid());

	QImage image{ 3, 2, QImage::Format_RGB32 };
	image.fill(Qt::gray);
	image.setText("Title", "Sunset");

	SECTION("JPEG")
	{
		QBuffer encoded;
		REQUIRE(image.save(&encoded, "JPG"));
		const QByteArray tiff = tiffWithIfds(ByteOrder::Big, { { MakeTag, AsciiType, 6, ascii("Canon") }, { OrientationTag, ShortType, 1, bytesOf<uint16_t>(6, ByteOrder::Big) } },
			{ { MakerNoteTag, UndefinedType, 9, QByteArray{ "MakerNote", 9 } } });
		const QString path = folder.filePath("photo.jpg");
		QFile file{ path };
		REQUIRE(file.open(QIODevice::WriteOnly));
		const QByteArray bytes = jpegWithExifApp1(encoded.data(), exifPayload(tiff));
		REQUIRE(file.write(bytes) == bytes.size());
		file.close();

		const ImageInfo info = readImageInfo(path);
		CHECK(info.error.isEmpty());
		CHECK(info.fileSize == bytes.size());
		CHECK(info.lastModified.isValid());
		CHECK(info.format == "jpeg");
		CHECK(info.uprightSize == QSize{ 2, 3 });
		CHECK(info.bitDepth == BitDepth{ .bits = 8 });
		CHECK(info.channels == Channels{ .count = 3, .model = Channels::Model::YCbCr });
		REQUIRE(info.jpegTraits);
		CHECK(info.jpegTraits->storedSize == QSize{ 3, 2 });
		CHECK_FALSE(info.colorProfile);
		CHECK(std::ranges::contains(info.texts, std::pair{ QString{ "Title" }, QString{ "Sunset" } }));
		CHECK(info.capture.make == "Canon");
		CHECK(info.capture.orientation == 6);
		REQUIRE(info.otherExif.entries.size() == 1);
		CHECK(info.otherExif.entries.front().tag == MakerNoteTag);
	}

	SECTION("PNG")
	{
		image.setColorSpace(QColorSpace::DisplayP3);
		QBuffer encoded;
		REQUIRE(image.save(&encoded, "PNG"));
		QByteArray png = encoded.data();
		png.insert(8 + 25, pngChunk("eXIf", exifTiff(ByteOrder::Little, { { OrientationTag, 1 } }))); // after the signature and IHDR
		const QString path = folder.filePath("image.png");
		QFile file{ path };
		REQUIRE(file.open(QIODevice::WriteOnly));
		REQUIRE(file.write(png) == png.size());
		file.close();

		const ImageInfo info = readImageInfo(path);
		CHECK(info.format == "png");
		CHECK(info.uprightSize == QSize{ 3, 2 });
		CHECK(info.bitDepth == BitDepth{ .bits = 8 });
		CHECK(info.channels == Channels{ .count = 3, .model = Channels::Model::Rgb });
		CHECK_FALSE(info.jpegTraits);
		REQUIRE(info.colorProfile);
		CHECK(info.colorProfile->source == ColorProfile::Source::Embedded);
		REQUIRE(info.colorProfile->name);
		CHECK_FALSE(info.colorProfile->name->isEmpty());
		CHECK(std::ranges::contains(info.texts, std::pair{ QString{ "Title" }, QString{ "Sunset" } }));
		CHECK(info.capture.orientation == 1);
	}

	SECTION("16-bit TIFF: the sample format stated; BitsPerSample not also a tag")
	{
		const QString path = folder.filePath("image.tif");
		REQUIRE(image.convertToFormat(QImage::Format_RGBA64).save(path, "TIFF"));

		const ImageInfo info = readImageInfo(path);
		CHECK(info.format == "tiff");
		CHECK(info.bitDepth == BitDepth{ .bits = 16, .format = SampleFormat::UnsignedInteger });
		CHECK(info.channels == Channels{ .count = 4, .model = Channels::Model::Rgb, .alpha = true });
		CHECK_FALSE(findEntry(info.otherExif, ExifDirectory::Ifd0, 0x0115)); // SamplesPerPixel
		CHECK_FALSE(findEntry(info.otherExif, ExifDirectory::Ifd0, 0x0102));
	}
}

TEST_CASE("readImageInfo color profile: Adobe RGB a JPEG's EXIF declares unless one is embedded; InterColorProfile not also a tag", "[exif]")
{
	QTemporaryDir folder;
	REQUIRE(folder.isValid());
	const auto written = [&](const QString& name, const QByteArray& bytes) {
		const QString path = folder.filePath(name);
		QFile file{ path };
		REQUIRE(file.open(QIODevice::WriteOnly));
		REQUIRE(file.write(bytes) == bytes.size());
		return path;
	};

	QImage image{ 3, 2, QImage::Format_RGB32 };
	image.fill(Qt::gray);
	QBuffer encoded;
	REQUIRE(image.save(&encoded, "JPG"));
	// Uncalibrated, with the interoperability index R03
	const QByteArray tiff = tiffWithIfds(ByteOrder::Little, { { MakeTag, AsciiType, 6, ascii("Canon") } },
		{ { 0xA001, ShortType, 1, bytesOf<uint16_t>(0xFFFF, ByteOrder::Little) } }, {}, { { 0x0001, AsciiType, 4, ascii("R03") } });
	const QByteArray declaring = jpegWithExifApp1(encoded.data(), exifPayload(tiff));

	const ImageInfo declared = readImageInfo(written("declared.jpg", declaring));
	REQUIRE(declared.colorProfile);
	CHECK(declared.colorProfile->source == ColorProfile::Source::ExifAdobeRgb);
	CHECK(declared.colorProfile->name == "Adobe RGB (1998)");

	QByteArray embedding = declaring;
	embedding.insert(2, iccSegment(1, 1, QColorSpace{ QColorSpace::SRgb }.iccProfile()));
	const ImageInfo embedded = readImageInfo(written("embedded.jpg", embedding));
	REQUIRE(embedded.colorProfile);
	CHECK(embedded.colorProfile->source == ColorProfile::Source::Embedded);

	const QByteArray profile{ "profile data" };
	const ImageInfo tiffInfo = readImageInfo(written("image.tif", tiffWithIfds(ByteOrder::Little, { { MakeTag, AsciiType, 6, ascii("Canon") }, { 0x8773, UndefinedType, 12, profile } })));
	REQUIRE(tiffInfo.colorProfile);
	CHECK(tiffInfo.colorProfile->source == ColorProfile::Source::Embedded);
	CHECK_FALSE(tiffInfo.colorProfile->name); // not a profile Little CMS reads
	CHECK(tiffInfo.capture.make == "Canon");
	CHECK(tiffInfo.otherExif.entries.empty());

	// Decoding applies the declaration to a JPEG only
	const ImageInfo tiffDeclaring = readImageInfo(written("declared.tif",
		tiffWithIfds(ByteOrder::Little, { { MakeTag, AsciiType, 6, ascii("Canon") } }, { { 0xA001, ShortType, 1, bytesOf<uint16_t>(2, ByteOrder::Little) } })));
	CHECK(tiffDeclaring.format == "tiff");
	CHECK_FALSE(tiffDeclaring.colorProfile);
}

TEST_CASE("readImageInfo: only an error for a file that cannot be read", "[exif]")
{
	const ImageInfo info = readImageInfo(QDir::temp().filePath("no such file.jpg"));
	CHECK_FALSE(info.error.isEmpty());
	CHECK(info.fileSize == 0);
	CHECK(info.format.isEmpty());
}
