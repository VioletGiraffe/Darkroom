#pragma once

#include "Exif.h" // image-metadata
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QByteArrayView>
#include <QSize>
RESTORE_COMPILER_WARNINGS

class LibRaw;

namespace ImageMetadata {

struct RawExifAndXmp
{
	ExifTags exif;  // the EXIF directories LibRaw parses, as ExifTagsAssembler builds them
	QByteArray xmp; // the packet the raw embeds, empty without one
};

// Empty when LibRaw cannot open rawFile
[[nodiscard]] RawExifAndXmp readRawExifAndXmp(QByteArrayView rawFile);

// Collects the EXIF directories LibRaw parses while it opens a raw, as RawExifAndXmp holds them: construct before the open,
// take the tags after a successful one.
// Must be destroyed before the LibRaw instance.
class RawExifCollector
{
public:
	explicit RawExifCollector(LibRaw& raw);
	~RawExifCollector();
	RawExifCollector(const RawExifCollector&) = delete;
	RawExifCollector& operator=(const RawExifCollector&) = delete;

	[[nodiscard]] ExifTags takeTags();

private:
	LibRaw& _raw;
	ExifTagsAssembler _assembler; // LibRaw's callback holds its address
};

struct OutputMetadata
{
	QByteArray exifTiff; // a TIFF structure; empty without EXIF
	QByteArray xmp;      // a packet; empty without descriptive fields
	bool xmpTooLarge = false; // the source's XMP is longer than MaxXmpSize and is left out
};

// What an image of sourceFile written upright at uprightOutputSize takes from it:
// - A JPEG's EXIF goes through jpegExifTiffForOutput(). Any other file's is readRawExifAndXmp()'s, else readEmbeddedMetadata()'s, fitted by
//   prepareExifTagsForOutput().
// - The XMP is reduced by descriptiveXmp().
[[nodiscard]] OutputMetadata metadataForOutput(QByteArrayView sourceFile, QSize uprightOutputSize);

} // namespace ImageMetadata
