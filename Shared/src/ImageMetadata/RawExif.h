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

// The EXIF directories LibRaw parses in a camera raw, as ExifTagsAssembler builds them; no entries when LibRaw cannot open it
[[nodiscard]] ExifTags exifTagsFromRaw(QByteArrayView rawFile);

// Collects the EXIF directories LibRaw parses while it opens a raw, as exifTagsFromRaw() returns them: construct before the open,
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

// The EXIF, as a TIFF structure, for sourceFile's image written upright at uprightOutputSize; empty when sourceFile has none.
// - A JPEG's goes through jpegExifTiffForOutput().
// - Any other file's EXIF is exifTagsFromRaw()'s, else readEmbeddedMetadata()'s, fitted by prepareExifTagsForOutput().
[[nodiscard]] QByteArray exifTiffForOutput(QByteArrayView sourceFile, QSize uprightOutputSize);

} // namespace ImageMetadata
