#include "ImageMetadata/RawExif.h"
#include "EmbeddedMetadata.h" // image-metadata
#include "Xmp.h" // image-metadata

DISABLE_COMPILER_WARNINGS
#include <libraw/libraw.h>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <utility>

namespace ImageMetadata {

namespace {

// Where a tag LibRaw's exif_cb reports was found, which LibRaw marks in the tag's upper bits
struct LibRawTagSource
{
	ExifDirectory directory;
	// For Ifd0: the TIFF IFD's index in LibRaw's parsing order, -1 for every IFD of a Panasonic raw
	int ifd0Index = 0;
};

std::optional<LibRawTagSource> libRawTagSource(int markedTag) noexcept
{
	const int marks = markedTag >> 16;
	switch (marks)
	{
	case 0x00: return LibRawTagSource{ ExifDirectory::Exif };
	case 0x03: return LibRawTagSource{ ExifDirectory::Ifd0, -1 };
	case 0x04: return LibRawTagSource{ ExifDirectory::Interoperability };
	case 0x05: return LibRawTagSource{ ExifDirectory::Gps };
	default: break;
	}
	// A TIFF IFD is marked (index + 1) << 20; the other marks are makers' own structures
	if (marks >= 0x10 && (marks & 0xF) == 0)
		return LibRawTagSource{ ExifDirectory::Ifd0, (marks >> 4) - 1 };
	return std::nullopt;
}

// LibRaw's exif_cb: adds the entry to the ExifTagsAssembler at context. stream is positioned at the value.
void collectLibRawExifEntry(void* context, int markedTag, int type, int count, unsigned int byteOrder, void* stream, INT64 /*base*/)
{
	const std::optional<LibRawTagSource> source = libRawTagSource(markedTag);
	if (!source || count < 0)
		return;

	auto& assembler = *static_cast<ExifTagsAssembler*>(context);
	const auto tag = static_cast<uint16_t>(markedTag & 0xFFFF);
	const auto fieldType = static_cast<uint16_t>(type);
	const std::optional<qsizetype> valueSize = assembler.takenValueSize(source->directory, tag, fieldType, static_cast<uint32_t>(count), source->ifd0Index);
	auto& input = *static_cast<LibRaw_abstract_datastream*>(stream);
	if (!valueSize || *valueSize > std::max<INT64>(input.size() - input.tell(), 0))
		return;

	QByteArray value(*valueSize, Qt::Uninitialized);
	if (input.read(value.data(), 1, static_cast<size_t>(value.size())) != value.size())
		return;

	const bool littleEndian = byteOrder == 0x4949; // "II"
	assembler.add({ source->directory, tag, fieldType, static_cast<uint32_t>(count), std::move(value) }, littleEndian, source->ifd0Index);
}

} // namespace

RawExifAndXmp readRawExifAndXmp(QByteArrayView rawFile)
{
	// Heap-allocated: a LibRaw instance is hundreds of KB
	const auto raw = std::make_unique<LibRaw>();
	RawExifCollector collector{ *raw };
	if (raw->open_buffer(rawFile.data(), static_cast<size_t>(rawFile.size())) != LIBRAW_SUCCESS)
		return {};

	// LibRaw ends the packet with a NUL, which xmplen may count
	const auto& params = raw->imgdata.idata;
	const QByteArray xmp = params.xmpdata ? QByteArray{ params.xmpdata, static_cast<qsizetype>(qstrnlen(params.xmpdata, params.xmplen)) } : QByteArray{};
	return { .exif = collector.takeTags(), .xmp = xmp };
}

RawExifCollector::RawExifCollector(LibRaw& raw)
	: _raw{ raw }
{
	_raw.set_exifparser_handler(&collectLibRawExifEntry, &_assembler);
}

RawExifCollector::~RawExifCollector()
{
	_raw.set_exifparser_handler(nullptr, nullptr);
}

ExifTags RawExifCollector::takeTags()
{
	return _assembler.takeTags();
}

OutputMetadata metadataForOutput(QByteArrayView sourceFile, QSize uprightOutputSize)
{
	const auto outputMetadata = [](QByteArray exifTiff, const QByteArray& sourceXmp) {
		return OutputMetadata{ .exifTiff = std::move(exifTiff), .xmp = descriptiveXmp(sourceXmp), .xmpTooLarge = sourceXmp.size() > MaxXmpSize };
	};
	if (sourceFile.startsWith("\xFF\xD8")) // SOI
		return outputMetadata(jpegExifTiffForOutput(sourceFile, uprightOutputSize), readEmbeddedMetadata(sourceFile).xmp);

	// LibRaw first: a TIFF-based raw also reads as a TIFF, without LibRaw's choice of IFD0
	RawExifAndXmp source = readRawExifAndXmp(sourceFile);
	if (source.exif.entries.empty())
	{
		EmbeddedMetadata embedded = readEmbeddedMetadata(sourceFile);
		source = { .exif = std::move(embedded.exif), .xmp = std::move(embedded.xmp) };
	}
	prepareExifTagsForOutput(source.exif, uprightOutputSize);
	return outputMetadata(exifTiffFromTags(source.exif), source.xmp);
}

} // namespace ImageMetadata
