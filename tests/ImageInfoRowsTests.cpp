#include "Windows/ImageInfoRows.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include "3rdparty/catch2/catch.hpp"

#include <QByteArray>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <optional>
#include <vector>

using namespace ImageInfoRows;
using ImageMetadata::ExifRational;

namespace {

[[nodiscard]] std::vector<QString> titles(const std::vector<Group>& groups)
{
	std::vector<QString> titles;
	for (const Group& group : groups)
		titles.push_back(group.title);
	return titles;
}

[[nodiscard]] const Row* findRow(const std::vector<Group>& groups, const QString& title, const QString& key)
{
	const auto group = std::ranges::find(groups, title, &Group::title);
	if (group == groups.end())
		return nullptr;
	const auto row = std::ranges::find(group->rows, key, &Row::key);
	return row != group->rows.end() ? &*row : nullptr;
}

} // namespace

TEST_CASE("groups: the summary groups then the other tags by directory", "[imageinfo]")
{
	ImageMetadata::ImageInfo info{ .fileSize = 1234, .format = "jpeg", .uprightSize = { 6000, 4000 } };
	info.capture.make = "Canon";
	info.capture.model = "Canon EOS R5";
	info.capture.lensMake = "Canon";
	info.capture.lens = "RF50mm";
	info.capture.lensSpecification = ImageMetadata::LensSpecification{ 50.0, 50.0, 1.8, 1.8 };
	info.capture.exposureTime = ExifRational{ 1, 250 };
	info.capture.focalLength = 50.0;
	info.capture.focalLength35mm = 50;
	info.capture.meteringMode = 5;
	info.capture.gps = ImageMetadata::GpsPosition{ .latitude = -33.5, .longitude = 151.25, .altitude = -2.0 };
	info.texts = { { "Comment", "Hello" } };
	info.otherExif.entries = {
		{ ImageMetadata::ExifDirectory::Exif, 0xA434, 7, 1, QByteArray{ "\x05", 1 } },
		{ ImageMetadata::ExifDirectory::Exif, 0x927C, 7, 4, QByteArray{ "\x01\x02\x03\x04", 4 } }, // MakerNote
		{ ImageMetadata::ExifDirectory::Ifd0, 0xFFFE, 7, 1, QByteArray{ "\x06", 1 } },
	};

	const std::vector<Group> groups = ImageInfoRows::groups("C:/Photos/IMG_1.jpg", info);
	CHECK(titles(groups) == std::vector<QString>{ "File", "Image", "Camera", "Exposure", "Location", "Texts", "Other tags: IFD0", "Other tags: Exif" });

	REQUIRE(findRow(groups, "File", "Name"));
	CHECK(findRow(groups, "File", "Name")->value == "IMG_1.jpg");
	CHECK(findRow(groups, "Image", "Dimensions")->value == "6000 × 4000 (24.0 MP)");
	CHECK_FALSE(findRow(groups, "Image", "Bit depth"));
	CHECK_FALSE(findRow(groups, "Image", "EXIF"));
	// The rows of image-metadata's groups: its own tests cover them
	CHECK(findRow(groups, "Camera", "Camera")->value == "Canon EOS R5");
	CHECK(findRow(groups, "Exposure", "Shutter speed")->value == "1/250 s");
	CHECK(findRow(groups, "Location", "Coordinates")->value == "33.5° S, 151.25° E");
	CHECK(findRow(groups, "Texts", "Comment")->value == "Hello");

	CHECK(groups.back().rows.size() == 2);
	CHECK(findRow(groups, "Other tags: Exif", "MakerNote"));
	CHECK(findRow(groups, "Other tags: IFD0", "Tag 0xFFFE"));
}

TEST_CASE("groups: the bit depth and the channels after the dimensions; the JPEG parameters after the image group", "[imageinfo]")
{
	ImageMetadata::ImageInfo info{ .format = "jpeg", .uprightSize = { 64, 48 }, .bitDepth = ImageMetadata::BitDepth{ .bits = 8 },
		.channels = ImageMetadata::Channels{ .count = 3, .model = ImageMetadata::Channels::Model::YCbCr },
		.jpegTraits = ImageMetadata::JpegTraits{ .components = { { 1, 1, 1 } }, .baseline = true } };
	info.capture.make = "Canon";

	const std::vector<Group> groups = ImageInfoRows::groups("image.jpg", info);
	CHECK(titles(groups) == std::vector<QString>{ "File", "Image", "JPEG parameters", "Camera" });
	const auto image = std::ranges::find(groups, QString{ "Image" }, &Group::title);
	REQUIRE(image != groups.end());
	REQUIRE(image->rows.size() >= 4);
	CHECK(image->rows[0].key == "Format");
	CHECK(image->rows[1].key == "Dimensions");
	CHECK(image->rows[2].key == "Bit depth");
	CHECK(image->rows[2].value == "8 bits per channel");
	CHECK(image->rows[3].key == "Channels");
	CHECK(image->rows[3].value == "3 (YCbCr)");
	// The rows of the JPEG group: image-metadata's tests cover them
	CHECK(findRow(groups, "JPEG parameters", "Coding process"));
}

TEST_CASE("groups: the page count of a TIFF with more than one page", "[imageinfo]")
{
	const std::vector<Group> twoPages = groups("pages.tif", ImageMetadata::ImageInfo{ .format = "tiff", .pageCount = 2 });
	REQUIRE(findRow(twoPages, "Image", "Pages"));
	CHECK(findRow(twoPages, "Image", "Pages")->value == "2 (the first shown and described)");
	CHECK_FALSE(findRow(groups("page.tif", ImageMetadata::ImageInfo{ .format = "tiff", .pageCount = 1 }), "Image", "Pages"));
}

TEST_CASE("groups: the color profile by its source; a profile without a name or unreadable", "[imageinfo]")
{
	using Source = ImageMetadata::ColorProfile::Source;
	const auto profileRow = [](Source source, std::optional<QString> name) {
		const std::vector<Group> rows = groups("image.jpg", ImageMetadata::ImageInfo{ .colorProfile = ImageMetadata::ColorProfile{ source, std::move(name) } });
		const auto group = std::ranges::find(rows, QString{ "Image" }, &Group::title);
		REQUIRE(group != rows.end());
		REQUIRE_FALSE(group->rows.empty());
		return group->rows.front();
	};

	const Row embedded = profileRow(Source::Embedded, "sRGB IEC61966-2.1");
	CHECK(embedded.key == "Color profile");
	CHECK(embedded.value == "sRGB IEC61966-2.1");
	CHECK(profileRow(Source::Embedded, QString{}).value == "Unnamed");
	CHECK(profileRow(Source::Embedded, std::nullopt).value == "Unreadable");
	CHECK(profileRow(Source::ExifAdobeRgb, "Adobe RGB (1998)").value == "Adobe RGB (1998) (declared in EXIF)");

	const Row raw = profileRow(Source::CameraRaw, "Camera");
	CHECK(raw.key == "Embedded profile");
	CHECK(raw.value == "Camera");
	CHECK_FALSE(raw.keyToolTip.isEmpty());
}

TEST_CASE("groups: a file without EXIF says so; an unreadable file shows the error only", "[imageinfo]")
{
	const std::vector<Group> plain = groups("image.png", ImageMetadata::ImageInfo{ .format = "png" });
	REQUIRE(findRow(plain, "Image", "EXIF"));
	CHECK(findRow(plain, "Image", "EXIF")->value == "None");

	const std::vector<Group> failed = groups("gone.jpg", ImageMetadata::ImageInfo{ .error = "Not found" });
	CHECK(titles(failed) == std::vector<QString>{ "File" });
	CHECK(findRow(failed, "File", "Error")->value == "Not found");
}
