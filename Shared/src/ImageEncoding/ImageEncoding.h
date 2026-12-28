#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QByteArrayView>
#include <QSize>
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <cstdint>
#include <functional>

class QImage;
class QMimeType;

// Saving images: JPEG through libjpeg-turbo, the other formats through Qt's writer plugins
namespace ImageEncoding {

constexpr int DefaultQuality = 90;

enum class JpegSubsampling { Chroma420, Chroma444 };

struct EncodingOptions
{
	QString mimeType; // a writable type
	int quality = DefaultQuality; // 1 to 100, for lossy types only: the PNG writer maps quality to its compression level
	JpegSubsampling jpegSubsampling = JpegSubsampling::Chroma420;
	bool removeMetadata = false; // writes the pixels and their color profile only
};

struct EncodedFile
{
	QByteArray bytes; // empty on failure
	QString error;
	bool exifTooLarge = false; // the source's EXIF does not fit a JPEG and is left out
	bool xmpTooLarge = false;  // the source's XMP is too large to read, or does not fit a JPEG, and is left out
};

// The formats images can be saved in, as MIME types: a fixed list, filtered to those a writer is present for
[[nodiscard]] QStringList writableMimeTypes();
// The writable types to offer the user: without HEIF when HEIC is there, which writes the same files under the conventional extension
[[nodiscard]] QStringList offeredMimeTypes();
// The entry of writableMimeTypes() that is type; empty when there is none. Compares resolved types: a platform's MIME database may
// know a listed name as an alias.
[[nodiscard]] QString writableMimeTypeOf(const QMimeType& type);
// Requires a writable type
[[nodiscard]] bool isLossy(const QString& mimeType);
// True for the types encodeImage() carries the source's EXIF and XMP into
[[nodiscard]] bool takesSourceMetadata(const QString& mimeType);

// image encoded as options say; iccProfile is the color profile of its pixels, empty when unknown.
// - A JPEG has optimized Huffman tables and embeds iccProfile. An image with alpha is composed onto white: JPEG has no alpha.
// - A TIFF is compressed with LZW.
// - The other formats embed the profile only when QColorSpace can parse it.
// - A type that takesSourceMetadata() carries sourceFile's EXIF and XMP, fitted to image: see ImageMetadata::metadataForOutput().
//   sourceFile may be empty. XMP longer than ImageMetadata::MaxXmpSize is left out, and a JPEG goes without EXIF or XMP too long for its segment.
// - image's own metadata: its texts, except XMP, and its offset go into a PNG; its resolution into a JPEG, a PNG, a TIFF or a BMP. A JPEG states
//   no resolution for an image with Qt's default one.
// - removeMetadata leaves out the EXIF, the XMP, the texts, the offset and the resolution; a PNG, a TIFF or a BMP then states Qt's default one.
[[nodiscard]] EncodedFile encodeImage(const QImage& image, const QByteArray& iccProfile, const EncodingOptions& options, QByteArrayView sourceFile);

// 8-bit Y'CbCr 4:2:0 planes (Y, Cb, Cr) of an image of size, its sides even, as a baseline JPEG. Never converted to RGB: the samples keep their matrix
// and range, whatever a JPEG decoder assumes. optimizeHuffman: smaller files, slower encoding. Empty when TurboJPEG fails.
[[nodiscard]] QByteArray encodeYuv420Jpeg(const uint8_t* const planes[3], const int strides[3], QSize size, int quality, bool optimizeHuffman);

// Empty on success, otherwise the error. A failed write leaves path as it was.
// beforeReplacing, when given, runs once bytes are written, just before they take path's place. A non-empty return value is an error that fails the write.
[[nodiscard]] QString writeFileAtomically(const QString& path, QByteArrayView bytes, const std::function<QString()>& beforeReplacing = {});

// encodeImage(), then writeFileAtomically()
[[nodiscard]] QString writeImage(const QImage& image, const QByteArray& iccProfile, const QString& targetPath, const EncodingOptions& options,
	QByteArrayView sourceFile);

} // namespace ImageEncoding
