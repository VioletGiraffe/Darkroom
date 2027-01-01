#include "ImageMetadata/ImageInfo.h"
#include "ImageDecoding/ColorManagement.h"
#include "ImageDecoding/ImageDecoding.h"
#include "ImageDecoding/LibRawDecoder.h"
#include "EmbeddedMetadata.h" // image-metadata
#include "Exif.h" // image-metadata
#include "TiffPreviews.h" // image-metadata
#include "buffered_reader.hpp" // thin_io
#include "qt_paths.hpp"        // thin_io

DISABLE_COMPILER_WARNINGS
#include <QBuffer>
#include <QFileInfo>
#include <QImageIOHandler>
#include <QImageReader>
RESTORE_COMPILER_WARNINGS

#include <optional>
#include <vector>

namespace ImageMetadata {

namespace {

constexpr uint16_t InterColorProfileTag = 0x8773, AsShotIccProfileTag = 0xC68F;

ColorProfile colorProfile(ColorProfile::Source source, const QByteArray& iccProfile)
{
	return { source, ImageDecoding::iccProfileDescription(iccProfile) };
}

// Leaves out IFD0's entries holding iccProfile: colorProfile shows it
void setExif(ImageInfo& info, ExifTags exif, const QByteArray& iccProfile)
{
	if (!iccProfile.isEmpty())
	{
		std::erase_if(exif.entries, [&](const ExifEntry& entry) {
			return entry.directory == ExifDirectory::Ifd0 && (entry.tag == InterColorProfileTag || entry.tag == AsShotIccProfileTag) && entry.value == iccProfile;
		});
	}
	info.capture = takeCaptureMetadata(exif);
	info.otherExif = std::move(exif);
}

ImageInfo readRaw(ImageInfo info, const QString& path, const QString& suffix)
{
	thin_io::buffered_reader file{ ImageDecoding::LibRawReadWindowSize };
	if (!file.open(thin_io::native_path(path).data(), ImageDecoding::LibRawReadCacheMode))
		return { .error = QString::fromStdString(thin_io::buffered_reader::text_for_last_error()) };

	info.format = suffix.toLatin1();
	std::optional<ImageDecoding::RawMetadata> raw = ImageDecoding::readRawMetadata(file);
	if (!raw)
		return info;

	info.uprightSize = raw->uprightSize;
	info.bitDepth = raw->bitDepth;
	info.channels = raw->channels;
	if (!raw->iccProfile.isEmpty())
		info.colorProfile = colorProfile(ColorProfile::Source::CameraRaw, raw->iccProfile);
	setExif(info, std::move(raw->exif), raw->iccProfile);

	const auto fillIn = [](QString& field, QString& decoded) {
		if (field.isEmpty())
			field = std::move(decoded);
	};
	fillIn(info.capture.lensMake, raw->lensMake);
	fillIn(info.capture.lens, raw->lens);
	fillIn(info.capture.lensSerial, raw->lensSerial);
	fillIn(info.capture.bodySerial, raw->bodySerial);
	// The maker notes' specification stands in for a missing lens name
	if (info.capture.lens.isEmpty() && !info.capture.lensSpecification)
		info.capture.lensSpecification = raw->lensSpecification;
	return info;
}

ImageInfo readOther(ImageInfo info, const QByteArray& bytes)
{
	QBuffer buffer;
	buffer.setData(bytes);
	buffer.open(QIODevice::ReadOnly);
	QImageReader reader{ &buffer }; // without a format hint, as decoding: by content

	info.format = reader.format();
	const QSize storedSize = reader.size();
	const QImageIOHandler::Transformations orientation = pngOrWebPOrientation(bytes).value_or(reader.transformation());
	info.uprightSize = orientation.testFlag(QImageIOHandler::TransformationRotate90) ? storedSize.transposed() : storedSize;
	// The image decoding shows, where Qt's reader reports the thumbnail before it
	if (const std::optional<TiffFullSizeImage> behindPreview = findTiffImageBehindPreview(rangeReaderOf(bytes)))
		info.uprightSize = behindPreview->uprightSize();
	if (info.format == "png" || info.format == "jpeg")
	{
		for (const QString& key : reader.textKeys())
			info.texts.emplace_back(key, reader.text(key));
	}

	EmbeddedMetadata embedded = readEmbeddedMetadata(bytes);
	info.jpegTraits = std::move(embedded.jpegTraits);
	info.bitDepth = embedded.bitDepth;
	info.channels = embedded.channels;
	info.pageCount = embedded.pageCount;
	if (!embedded.iccProfile.isEmpty())
		info.colorProfile = colorProfile(ColorProfile::Source::Embedded, embedded.iccProfile);
	else if (info.format == "jpeg" && declaresAdobeRgb(embedded.exif))
		info.colorProfile = colorProfile(ColorProfile::Source::ExifAdobeRgb, ImageDecoding::adobeRgbIccProfile());
	setExif(info, std::move(embedded.exif), embedded.iccProfile);
	return info;
}

} // namespace

ImageInfo readImageInfo(const QString& path)
{
	const QFileInfo fileInfo{ path };
	ImageInfo info{ .fileSize = fileInfo.size(), .lastModified = fileInfo.lastModified() };
	if (const QString suffix = fileInfo.suffix().toLower(); ImageDecoding::isRawFileSuffix(suffix))
		return readRaw(std::move(info), path, suffix);

	// Not through QFile: Windows refuses to delete or rename a file QFile holds open
	const ImageDecoding::EncodedImage file = ImageDecoding::readEncodedImage(path, ImageDecoding::RawRendering::EmbeddedPreview);
	if (!file.error.isEmpty())
		return { .error = file.error };
	return readOther(std::move(info), file.bytes);
}

} // namespace ImageMetadata
