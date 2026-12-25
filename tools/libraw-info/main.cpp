// Prints what LibRaw reads from camera raws: identification, sizes, sensor layout, levels and the embedded previews.
// Two lines mirror Darkroom's own choices and say so: the preview its viewer shows and the size of its half-size rendering.

#include "ImageDecoding/MakerNotePreview.h" // Shared
#include "compiler/compiler_warnings_control.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

DISABLE_COMPILER_WARNINGS
#include <libraw/libraw.h>
RESTORE_COMPILER_WARNINGS

namespace {

constexpr const char* USAGE = "Usage: libraw_info <raw file>...\n";

std::string utf8(const std::filesystem::path& path)
{
	const std::u8string text = path.u8string();
	return { reinterpret_cast<const char*>(text.data()), text.size() };
}

const char* listedFormatName(LibRaw_internal_thumbnail_formats format)
{
	switch (format)
	{
	case LIBRAW_INTERNAL_THUMBNAIL_KODAK_THUMB: return "Kodak thumb";
	case LIBRAW_INTERNAL_THUMBNAIL_KODAK_YCBCR: return "Kodak YCbCr";
	case LIBRAW_INTERNAL_THUMBNAIL_KODAK_RGB: return "Kodak RGB";
	case LIBRAW_INTERNAL_THUMBNAIL_JPEG: return "JPEG";
	case LIBRAW_INTERNAL_THUMBNAIL_LAYER: return "layer";
	case LIBRAW_INTERNAL_THUMBNAIL_ROLLEI: return "Rollei";
	case LIBRAW_INTERNAL_THUMBNAIL_PPM: return "PPM";
	case LIBRAW_INTERNAL_THUMBNAIL_PPM16: return "PPM16";
	case LIBRAW_INTERNAL_THUMBNAIL_X3F: return "X3F";
	case LIBRAW_INTERNAL_THUMBNAIL_DNG_YCBCR: return "DNG YCbCr";
	case LIBRAW_INTERNAL_THUMBNAIL_JPEGXL: return "JPEG XL";
	default: return "unknown";
	}
}

const char* unpackedFormatName(LibRaw_thumbnail_formats format)
{
	switch (format)
	{
	case LIBRAW_THUMBNAIL_JPEG: return "JPEG";
	case LIBRAW_THUMBNAIL_BITMAP: return "bitmap";
	case LIBRAW_THUMBNAIL_BITMAP16: return "bitmap16";
	case LIBRAW_THUMBNAIL_LAYER: return "layer";
	case LIBRAW_THUMBNAIL_ROLLEI: return "Rollei";
	case LIBRAW_THUMBNAIL_H265: return "H.265";
	case LIBRAW_THUMBNAIL_JPEGXL: return "JPEG XL";
	default: return "unknown";
	}
}

struct FrameSize {
	int width = 0;
	int height = 0;
};

// From the first SOF segment; empty when the bytes do not start with a JPEG header
std::optional<FrameSize> jpegFrameSize(const unsigned char* data, size_t size)
{
	if (size < 4 || data[0] != 0xFF || data[1] != 0xD8)
		return std::nullopt;

	size_t pos = 2;
	while (pos + 9 <= size && data[pos] == 0xFF)
	{
		const unsigned marker = data[pos + 1];
		if (marker == 0xFF) // fill byte
		{
			++pos;
			continue;
		}

		const size_t length = static_cast<size_t>(data[pos + 2] << 8 | data[pos + 3]);
		if (marker == 0xDA || length < 2)
			return std::nullopt;
		// 0xC4, 0xC8 and 0xCC share the SOF range but are DHT, JPG and DAC
		if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC)
			return FrameSize{ .width = data[pos + 7] << 8 | data[pos + 8], .height = data[pos + 5] << 8 | data[pos + 6] };
		pos += 2 + length;
	}
	return std::nullopt;
}

std::string filterPattern(LibRaw& raw)
{
	const libraw_iparams_t& params = raw.imgdata.idata;
	if (params.filters == 0)
		return "none";

	// LibRaw's codes: 9 is X-Trans, 1 is Leaf's 16x16 pattern; larger values pack up to 8 rows of 2 columns
	int rows = 8;
	int columns = 2;
	if (params.filters == 9)
		rows = columns = 6;
	else if (params.filters == 1)
		rows = columns = 16;
	else if (params.filters == (params.filters & 0xFF) * 0x01010101u)
		rows = 2;

	std::string pattern;
	for (int row = 0; row < rows; ++row)
	{
		if (row > 0)
			pattern += '/';
		for (int column = 0; column < columns; ++column)
			pattern += params.cdesc[raw.COLOR(row, column)];
	}
	return pattern;
}

void printLevels(const libraw_colordata_t& color)
{
	std::printf("  %-13s %u; per channel %u %u %u %u", "Black", color.black, color.cblack[0], color.cblack[1], color.cblack[2], color.cblack[3]);
	// cblack[4] and cblack[5] are the dimensions of the pattern that follows them
	const unsigned patternSize = color.cblack[4] * color.cblack[5];
	if (patternSize > 0 && patternSize <= LIBRAW_CBLACK_SIZE - 6)
	{
		std::printf("; pattern %ux%u:", color.cblack[5], color.cblack[4]);
		for (unsigned i = 0; i < patternSize; ++i)
			std::printf(" %u", color.cblack[6 + i]);
	}
	std::printf("\n  %-13s %u\n", "White", color.maximum);
}

void printPreviews(LibRaw& raw, const std::filesystem::path& path, const std::optional<ImageDecoding::FileSpan>& makerNotePreview)
{
	const libraw_thumbnail_list_t& previews = raw.imgdata.thumbs_list;
	std::printf("  %-13s %d listed%s; * marks the largest JPEG by bytes, listed or in the maker note: the one Darkroom's viewer shows\n", "Previews",
		previews.thumbcount, makerNotePreview ? ", 1 in the maker note" : "");

	struct Unpacked {
		std::string description;
		bool jpeg = false;
	};
	std::vector<Unpacked> unpacked;
	int shown = -1;
	for (int i = 0; i < previews.thumbcount; ++i)
	{
		const int result = raw.unpack_thumb_ex(i);
		const libraw_thumbnail_t& thumbnail = raw.imgdata.thumbnail;
		Unpacked entry;
		if (result != LIBRAW_SUCCESS)
			entry.description = std::string{ "failed: " } + LibRaw::strerror(result);
		else
		{
			entry.description = unpackedFormatName(thumbnail.tformat);
			entry.jpeg = thumbnail.tformat == LIBRAW_THUMBNAIL_JPEG;
			const std::optional<FrameSize> frame =
				entry.jpeg ? jpegFrameSize(reinterpret_cast<const unsigned char*>(thumbnail.thumb), thumbnail.tlength) : std::nullopt;
			if (frame)
				entry.description += ' ' + std::to_string(frame->width) + 'x' + std::to_string(frame->height);
			else if (entry.jpeg)
				entry.description += ", no frame header found";
		}

		const libraw_thumbnail_item_t& item = previews.thumblist[i];
		if (entry.jpeg && item.tformat == LIBRAW_INTERNAL_THUMBNAIL_JPEG && (shown < 0 || item.tlength > previews.thumblist[shown].tlength))
			shown = i;
		unpacked.push_back(std::move(entry));
	}

	// As Darkroom's jpegPreviewForBox() ranks it: a JPEG start marker qualifies it
	std::string makerNoteDescription;
	bool makerNoteShown = false;
	if (makerNotePreview)
	{
		std::error_code error;
		const std::uintmax_t fileSize = std::filesystem::file_size(path, error);
		const auto end = static_cast<std::uintmax_t>(makerNotePreview->offset + makerNotePreview->length);
		std::vector<unsigned char> bytes;
		if (!error && end <= fileSize)
		{
			bytes.resize(static_cast<size_t>(makerNotePreview->length));
			std::ifstream file{ path, std::ios::binary };
			file.seekg(makerNotePreview->offset);
			if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
				bytes.clear();
		}

		const bool jpeg = bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xD8;
		const std::optional<FrameSize> frame = jpeg ? jpegFrameSize(bytes.data(), bytes.size()) : std::nullopt;
		makerNoteDescription = frame  ? "JPEG " + std::to_string(frame->width) + 'x' + std::to_string(frame->height)
			: jpeg                    ? "JPEG, no frame header found"
			: bytes.empty()           ? "unreadable"
			                          : "not a JPEG";
		makerNoteShown = jpeg && (shown < 0 || makerNotePreview->length > previews.thumblist[shown].tlength);
		if (makerNoteShown)
			shown = -1;
	}

	for (int i = 0; i < previews.thumbcount; ++i)
	{
		const libraw_thumbnail_item_t& item = previews.thumblist[i];
		std::printf("  %c %2d  %-9s %5ux%-5u %9u bytes at %lld, flip %u; unpacked: %s\n", i == shown ? '*' : ' ', i, listedFormatName(item.tformat),
			item.twidth, item.theight, item.tlength, static_cast<long long>(item.toffset), item.tflip, unpacked[static_cast<size_t>(i)].description.c_str());
	}
	if (makerNotePreview)
	{
		std::printf("  %c  M  maker note  %20lld bytes at %lld, not listed by LibRaw; read: %s\n", makerNoteShown ? '*' : ' ',
			static_cast<long long>(makerNotePreview->length), static_cast<long long>(makerNotePreview->offset), makerNoteDescription.c_str());
	}
}

// False when LibRaw cannot open the file
bool printRawInfo(const std::filesystem::path& path)
{
	std::printf("\n%s\n", utf8(path).c_str());

	// Heap-allocated: a LibRaw instance is hundreds of KB
	const auto raw = std::make_unique<LibRaw>();
	const ImageDecoding::MakerNotePreviewCollector makerNotes{ *raw };
	if (const int result = raw->open_file(path.c_str()); result != LIBRAW_SUCCESS)
	{
		std::printf("  open failed: %s\n", LibRaw::strerror(result));
		return false;
	}

	const libraw_iparams_t& params = raw->imgdata.idata;
	const libraw_image_sizes_t& sizes = raw->imgdata.sizes;
	std::printf("  %-13s %s / %s (normalized %s / %s)\n", "Camera", params.make, params.model, params.normalized_make, params.normalized_model);
	std::printf("  %-13s %s\n", "Software", params.software);
	if (params.dng_version != 0)
	{
		std::printf("  %-13s %u.%u.%u.%u\n", "DNG version", params.dng_version >> 24, params.dng_version >> 16 & 0xFF, params.dng_version >> 8 & 0xFF,
			params.dng_version & 0xFF);
	}

	libraw_decoder_info_t decoder{};
	raw->get_decoder_info(&decoder);
	std::printf("  %-13s %s\n", "Decoder", decoder.decoder_name ? decoder.decoder_name : "none");
	std::printf("  %-13s %u\n", "Raw frames", params.raw_count);
	std::printf("  %-13s %ux%u\n", "Raw size", sizes.raw_width, sizes.raw_height);

	// Flips 4 to 7 swap the axes, as in Darkroom's orientationForFlip()
	const bool turned = (sizes.flip & 4) != 0;
	const unsigned uprightWidth = turned ? sizes.height : sizes.width;
	const unsigned uprightHeight = turned ? sizes.width : sizes.height;
	std::printf("  %-13s %ux%u at top %u, left %u; flip %d; upright %ux%u\n", "Image size", sizes.width, sizes.height, sizes.top_margin,
		sizes.left_margin, sizes.flip, uprightWidth, uprightHeight);
	// As Darkroom's readRawPreview() computes it
	const bool halves = params.filters != 0;
	std::printf("  %-13s %ux%u (Darkroom's half-size rendering, upright)\n", "Half size", halves ? (uprightWidth + 1) / 2 : uprightWidth,
		halves ? (uprightHeight + 1) / 2 : uprightHeight);
	// Only cdesc's first `colors` letters apply: LibRaw sets "GMCY" for a monochrome sensor too
	std::printf("  %-13s %d (%.*s), filters %s\n", "Colors", params.colors, std::clamp(params.colors, 0, 4), params.cdesc,
		filterPattern(*raw).c_str());
	std::printf("  %-13s %u\n", "Bits", raw->imgdata.color.raw_bps);

	printPreviews(*raw, path, makerNotes.preview());

	// unpack() settles the levels: some decoders measure black from the masked pixels
	if (const int result = raw->unpack(); result != LIBRAW_SUCCESS)
		std::printf("  %-13s failed: %s; levels as parsed\n", "Unpack", LibRaw::strerror(result));
	printLevels(raw->imgdata.color);
	return true;
}

} // anonymous namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[])
#else
int main(int argc, char* argv[])
#endif
{
	if (argc < 2)
	{
		std::fputs(USAGE, stderr);
		return 2;
	}

	std::printf("LibRaw %s\n", LibRaw::version());
	bool allOpened = true;
	for (int i = 1; i < argc; ++i)
		allOpened = printRawInfo(argv[i]) && allOpened;
	return allOpened ? 0 : 1;
}
