#pragma once

#include "ImageDecoding/ImageDecoding.h"
#include "CaptureMetadata.h" // image-metadata
#include "EmbeddedMetadata.h" // image-metadata
#include "Exif.h" // image-metadata
#include "buffered_reader.hpp" // thin_io

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <cstddef>
#include <optional>

class LibRaw;

namespace ImageDecoding {

// The buffered_reader window size and cache mode for LibRaw's reads: chosen in docs/image-read-performance.md
inline constexpr size_t LibRawReadWindowSize = 256 * 1024;
inline constexpr auto LibRawReadCacheMode = thin_io::file::sys_cache_mode::RandomAccessCaching;

// A JPEG preview a camera raw embeds, oriented as the raw is; format is left to the caller.
// The smallest by byte length that, turned upright, is at least 3/2 of its fit into uprightBox.
// The largest by byte length when none is, or uprightBox is empty.
// For a raw without a JPEG preview: its largest bitmap preview, as a PPM or PGM, when that needs upscaling by 4 at most to its fit
// into uprightBox. Empty when there is none, or uprightBox is empty.
// uprightRenderSize receives the upright size decodeRaw() renders the raw at with rawRendering; the full size with EmbeddedPreview.
// Unchanged when LibRaw cannot parse the raw.
[[nodiscard]] std::optional<EncodedImage> readRawPreview(thin_io::buffered_reader& file, RawRendering rawRendering, QSize& uprightRenderSize,
	QSize uprightBox);
// A whole camera raw file rendered by LibRaw, rawRendering being HalfSize or Full; format is left to the caller. onProgress may be empty.
// The rendering's exposure is matched to the raw's embedded JPEG preview: from decodedPreview when given, else decoded from file.
[[nodiscard]] DecodedImage decodeRaw(const QByteArray& file, RawRendering rawRendering, const RawRenderProgressHandler& onProgress,
	const DecodedRawPreviewSource& decodedPreview);
// Opens file, a whole camera raw, with the parameters decodeRaw() renders with, rawRendering being HalfSize or Full. file must outlive
// raw's use of it. A DNG with a placeholder color matrix gets LibRaw's own for the camera, when LibRaw has one. Returns LibRaw's error code.
[[nodiscard]] int openRawForRendering(LibRaw& raw, const QByteArray& file, RawRendering rawRendering);
// The raw images in file, a whole camera raw, of which decodeRaw() renders the first: 4 for a Pentax pixel shift. 1 when LibRaw cannot parse it.
[[nodiscard]] int rawFrameCount(const QByteArray& file);

// decodeRaw()'s rendering before its tone curve, for fitting that curve: see the [tonecurvedata] test.
// decodeRaw() applies cameraExposureEv + previewShiftEv before the curve.
struct LinearRawRendering {
	QImage image;                  // linear 16-bit in sRGB primaries, as stored: Format_RGBX64, or Format_Grayscale16 for a monochrome raw; null on failure
	double cameraExposureEv = 0.0; // from the raw's metadata: the exposure the camera's own rendering adds
	double previewShiftEv = 0.0;   // matches the curve's midtones to the embedded JPEG preview's; 0 without a usable preview
	QString error;
};
[[nodiscard]] LinearRawRendering decodeRawLinear(const QByteArray& file, RawRendering rawRendering);

// From the raw's metadata, without unpacking; empty when LibRaw cannot parse it
[[nodiscard]] QSize readRawUprightSize(thin_io::buffered_reader& file);

// A camera raw's metadata as LibRaw parses it, without unpacking; a field is empty when the raw does not state it
struct RawMetadata {
	ImageMetadata::ExifTags exif;
	QSize uprightSize;                                  // as readRawUprightSize()
	QString lensMake, lens, lensSerial, bodySerial;     // from the EXIF, or decoded from the maker notes
	std::optional<ImageMetadata::LensSpecification> lensSpecification; // decoded from the maker notes
	QByteArray iccProfile;
	// An integer raw's from its white level, a DNG's capped at the stored bits; a YCbCr raw's and a floating-point DNG's as stored
	std::optional<ImageMetadata::BitDepth> bitDepth;
	ImageMetadata::Channels channels; // as rendered: gray for a monochrome sensor, else RGB
};
// Empty when LibRaw cannot parse the raw
[[nodiscard]] std::optional<RawMetadata> readRawMetadata(thin_io::buffered_reader& file);

} // namespace ImageDecoding
