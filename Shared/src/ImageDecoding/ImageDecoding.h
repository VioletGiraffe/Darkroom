#pragma once

#include "compiler/compiler_warnings_control.h"
#include "container/static_flat_map.hpp"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QImage>
#include <QImageIOHandler>
#include <QSize>
#include <QString>
#include <QStringView>
RESTORE_COMPILER_WARNINGS

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

// Image loading: camera raws through LibRaw, chosen by extension; other files by content, JPEG through libjpeg-turbo and
// every other format through Qt's image plugins.
// Split in two for the pipelines that read on the I/O pool and decode on the CPU pool: readEncodedImage, then decode.
namespace ImageDecoding {

// How a camera raw becomes an image; other files ignore it
enum class RawRendering {
	EmbeddedPreview, // the largest embedded JPEG; HalfSize for a raw without one
	HalfSize,        // LibRaw's rendering without demosaicing: each 2x2 sensor block is one pixel
	Full,            // LibRaw's demosaiced rendering
};

// Lowercase extensions of the camera raw formats. In the header: callers that only list files link no decoder.
inline constexpr auto RawFileSuffixes = make_static_flat_set<std::u16string_view>({
	u"3fr", u"ari", u"arq", u"arw", u"bay", u"cr2", u"cr3", u"crw", u"dcr", u"dng", u"erf", u"fff", u"iiq", u"k25", u"kdc", u"mdc", u"mef",
	u"mos", u"mrw", u"nef", u"nefx", u"nrw", u"orf", u"pef", u"raf", u"raw", u"rw2", u"rwl", u"sr2", u"srf", u"srw"
});
[[nodiscard]] inline bool isRawFileSuffix(QStringView lowercaseSuffix) { return RawFileSuffixes.contains(std::u16string_view{ lowercaseSuffix }); }

// Everything decode() needs: decoding never touches the file
struct EncodedImage {
	QByteArray bytes;
	QString error; // set when the read failed
	// Set for camera raws, the orientation only with the embedded preview, and for a TIFF read as its embedded preview: they
	// replace what decode() finds in the bytes
	QByteArray format;
	std::optional<QImageIOHandler::Transformations> orientation;
	// Set for a camera raw read whole, never to EmbeddedPreview: decode() renders it through LibRaw
	std::optional<RawRendering> rawRendering;
	// Set for a camera raw's preview when the raw's EXIF declares Adobe RGB: applies when the preview embeds no profile
	bool adobeRgb = false;
	// The upright size of the image in the file. Set by reads that can return less than that image: a camera raw's with
	// EmbeddedPreview, and a TIFF's as its embedded preview. See uprightFullSize().
	QSize uprightFullSize;
};

struct DecodedImage {
	QImage image;                                                                       // as stored; null on failure
	QImageIOHandler::Transformations orientation = QImageIOHandler::TransformationNone; // turns the image upright: see applyOrientation()
	QByteArray iccProfile;                                                              // the color profile of the pixels, for convertToSrgb(); empty when unknown
	QByteArray format;                                                                  // QImageReader's name for it, e.g. "jpeg", or a camera raw's suffix; empty when unrecognized
	QString error;                                                                      // set when image is null
	QString damage;                                                                     // set when libjpeg-turbo or LibRaw noticed damaged data: image is usable, but may be incomplete
	bool animated = false;                                                              // the file may hold more frames: Qt's reader supports animation for it
	bool embeddedPreview = false;                                                       // a camera raw's or a TIFF's: stands in for a larger image
};

// Camera raws are read as rawRendering prescribes, other files whole.
[[nodiscard]] EncodedImage readEncodedImage(const QString& path, RawRendering rawRendering);

// Receives a camera raw's embedded JPEG preview, with its format, and the upright size of the LibRaw rendering to come.
// Returning false abandons the read.
using RawPreviewHandler = std::function<bool (EncodedImage preview, QSize uprightRenderSize)>;
// As above, except that a raw rendered by LibRaw (HalfSize, Full) hands onRawPreview its embedded JPEG preview, when it has
// one, before the whole file is read. Empty, without an error, when onRawPreview abandons the read.
[[nodiscard]] EncodedImage readEncodedImage(const QString& path, RawRendering rawRendering, const RawPreviewHandler& onRawPreview);
// True when size is at least 3/2 of its fit into box: the preview size readEncodedImageForBox() looks for first
[[nodiscard]] bool coversBoxWithMargin(QSize size, QSize box) noexcept;
// True when size is upscaled maxUpscale times at most to its fit into box
[[nodiscard]] bool coversBoxUpscaled(QSize size, QSize box, int maxUpscale) noexcept;
// pixels, an 8-bit bitmap of size without padding, as a PPM (3 samples per pixel, RGB) or a PGM (1, gray).
// decode() reads both, up to 32767 px per side.
[[nodiscard]] QByteArray bitmapAsNetpbm(QSize size, int samples, QByteArrayView pixels);
// As readEncodedImage() with EmbeddedPreview, for an image shown in uprightBox:
// - a camera raw's embedded JPEG is the smallest by byte length that, turned upright, coversBoxWithMargin() of uprightBox; the largest
//   when none does, or uprightBox is empty. A smaller one with the raw's aspect ratio is preferred: cameras pad some with black bars;
// - a camera raw without a JPEG preview is read as its largest bitmap preview, a PPM or PGM, when that needs upscaling by 4 at most.
//   Whole, to be rendered, when there is none, or uprightBox is empty;
// - a .tif or .tiff file is read as its smallest embedded preview that, turned upright, coversBoxWithMargin() of uprightBox, with
//   the format "tiff" and the first page's orientation: see ImageMetadata::findTiffPreviews(). When none does, a file of 16 MiB or
//   more is read as its largest one that needs upscaling by 2 at most. Whole when there is neither, or uprightBox is empty.
[[nodiscard]] EncodedImage readEncodedImageForBox(const QString& path, QSize uprightBox);

// Receives the fraction of a LibRaw rendering done, 0 to 1, on the decoding thread. Returning false abandons the rendering.
using RawRenderProgressHandler = std::function<bool (double fraction)>;
// Returns decodeRawPreview() of the raw's embedded JPEG preview; a null image when the raw has none
using DecodedRawPreviewSource = std::function<DecodedImage ()>;
// A TIFF that starts with a thumbnail decodes to its full-size image: see ImageMetadata::findTiffImageBehindPreview().
// A camera raw read whole reports its rendering's progress to onRawProgress; an abandoned rendering fails.
// Its rendering's exposure is matched to its embedded JPEG preview: from decodedRawPreview when given, else decoded from the raw.
[[nodiscard]] DecodedImage decode(const EncodedImage& encoded, const RawRenderProgressHandler& onRawProgress = {},
	const DecodedRawPreviewSource& decodedRawPreview = {});
[[nodiscard]] DecodedImage decode(const QByteArray& encoded);
// The images in the file, of which decode() returns the first: an animation's frames, a TIFF's pages, or a camera raw's frames.
// 1 for a JPEG, whatever else it embeds. encoded is a whole file: not a camera raw's or a TIFF's preview.
[[nodiscard]] int imageCount(const EncodedImage& encoded);
// The Y'CbCr planes (Y, Cb, Cr) of an 8-bit 4:2:0 JPEG of size, as stored: never converted to RGB, see ImageEncoding::encodeYuv420Jpeg.
// The luma plane is written at dctScaledSize(size, scaleEighths) with each side rounded up to even, the chroma planes at half of that:
// an odd side gains a row or column that repeats the edge. strides must be given in full: 0 for a plane's width is not supported.
// False when the JPEG is not 4:2:0 or not of size, or does not decode.
[[nodiscard]] bool decodeYuv420Jpeg(const QByteArray& jpeg, QSize size, uint8_t* const planes[3], const int strides[3], int scaleEighths = 8);
// size at scaleEighths/8 of each side, rounded up: the size of a DCT-reduced decode
[[nodiscard]] QSize dctScaledSize(QSize size, int scaleEighths);
void applyOrientation(QImage& image, QImageIOHandler::Transformations orientation);
// decoded resized to fit boxPx, at least 1 px per side, then turned upright; converted to sRGB when colorManaged.
// Resized as resizeForDisplay() resizes for a screen of devicePixelRatio, with image-processing's Auto kernel below 3x. An embedded
// preview is resized with that kernel at any scale: its pixels are not the image's own.
// Requires a decoded image and a non-empty box.
[[nodiscard]] QImage makeThumbnail(const DecodedImage& decoded, QSize boxPx, qreal devicePixelRatio, bool colorManaged);

// The full decode's size, turned upright, from the headers only.
// Empty unless a DCT-reduced decode of encoded saves time: a JPEG, a camera raw's preview included, that decode() reads
// through libjpeg-turbo, neither progressive nor arithmetic-coded: entropy decoding dominates those at every scale.
[[nodiscard]] QSize readReducibleJpegUprightSize(const EncodedImage& encoded);
// 1 to 8: the smallest DCT scale, in eighths, whose decode is at least as large as uprightSize fitted into uprightBox.
// 8 for an empty uprightBox.
[[nodiscard]] int fittedScaleEighths(QSize uprightSize, QSize uprightBox);
// fittedScaleEighths() when that is 1/2 or less, else 8: above 1/2 a DCT-reduced decode costs as much as a full one, or more
[[nodiscard]] int reducedDecodeScaleEighths(QSize uprightSize, QSize uprightBox);
// As decode(), at scaleEighths/8 of each side. Requires a JPEG readReducibleJpegUprightSize() accepts.
[[nodiscard]] DecodedImage decodeReduced(const EncodedImage& encoded, int scaleEighths);
// The scale decodeForBox() decodes encoded at: reducedDecodeScaleEighths() into uprightBox when encoded is reducible, else 8.
[[nodiscard]] int boxDecodeScaleEighths(const EncodedImage& encoded, QSize uprightBox);
// As decode(), DCT-reduced to boxDecodeScaleEighths(): the image still covers uprightBox's fit.
[[nodiscard]] DecodedImage decodeForBox(const EncodedImage& encoded, QSize uprightBox, const RawRenderProgressHandler& onRawProgress = {});
// The upright size of the image in the file that encoded was read from by readEncodedImageForBox(), decoded being its decodeForBox():
// that can be a DCT-reduced decode or an embedded preview. Empty when unknown.
[[nodiscard]] QSize uprightFullSize(const EncodedImage& encoded, const DecodedImage& decoded);
// A camera raw's embedded JPEG preview at 1/2 where readReducibleJpegUprightSize() accepts it and 1/2 covers uprightBox, or
// uprightBox is empty; else whole. No smaller: decode() matches the raw's exposure to this decode.
[[nodiscard]] DecodedImage decodeRawPreview(const EncodedImage& preview, QSize uprightBox);

// The image's size once turned upright, read from the file's headers only; empty when they do not state it.
// A camera raw's is the size LibRaw renders it at.
// A PNG's or a WebP's is as stored when the EXIF that turns it does not lie within the first 128 KB: a WebP's follows the image.
[[nodiscard]] QSize readUprightImageSize(const QString& path);

} // namespace ImageDecoding
