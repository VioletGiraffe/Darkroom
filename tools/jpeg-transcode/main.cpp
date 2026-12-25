// Lossless JPEG transcoder for the image test corpus: copies the DCT coefficients and every APPn/COM segment,
// and changes only the entropy coding. No mode writes restart markers.
// Of the data after the end of image, only the images an MPF segment lists are copied, its offsets rewritten for the copy.

#include "compiler/compiler_warnings_control.h"

#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

DISABLE_COMPILER_WARNINGS
#include <jpeglib.h>
RESTORE_COMPILER_WARNINGS

namespace {

enum class Mode { Baseline, DropRestart, Arithmetic };

constexpr const char* USAGE =
	"Usage: jpeg_transcode <mode> <input.jpg> <output.jpg>\n"
	"  --baseline      sequential Huffman coding with optimized tables\n"
	"  --drop-restart  drops restart markers and keeps the source's Huffman tables; baseline sources only\n"
	"  --arithmetic    arithmetic coding; a progressive source stays progressive\n";

using Bytes = std::vector<unsigned char>;

std::optional<Bytes> readFile(const char* path)
{
	FILE* file = std::fopen(path, "rb");
	if (!file)
		return std::nullopt;

	Bytes bytes;
	unsigned char buffer[1 << 16];
	size_t read = 0;
	while ((read = std::fread(buffer, 1, sizeof buffer, file)) > 0)
		bytes.insert(bytes.end(), buffer, buffer + read);
	const bool failed = std::ferror(file) != 0;
	std::fclose(file);
	if (failed)
		return std::nullopt;
	return bytes;
}

// Multi-Picture Format (CIPA DC-007): an APP2 segment whose MP Index IFD lists the file's images, 16 bytes per entry:
// attribute, size, offset, two dependent image numbers. The offsets count from the MP header, the TIFF header after "MPF\0";
// the first entry is the image the file decodes as, at offset 0.
struct MpEntries {
	size_t header = 0; // the MP header's offset in the file
	size_t first = 0;  // the first entry's offset in the file
	size_t count = 0;  // 0: the file has no MP entries
	bool bigEndian = false;
};

uint32_t read16(const unsigned char* p, bool bigEndian)
{
	return bigEndian ? uint32_t{ p[0] } << 8 | p[1] : uint32_t{ p[1] } << 8 | p[0];
}

uint32_t read32(const unsigned char* p, bool bigEndian)
{
	return bigEndian ? read16(p, true) << 16 | read16(p + 2, true) : read16(p + 2, false) << 16 | read16(p, false);
}

void write32(unsigned char* p, uint32_t value, bool bigEndian)
{
	for (int i = 0; i < 4; ++i)
		p[bigEndian ? i : 3 - i] = static_cast<unsigned char>(value >> (24 - 8 * i));
}

// The MP entries of the segment's MP Index IFD, every offset checked to lie within the segment
std::expected<MpEntries, std::string> parseMpIndex(const unsigned char* jpeg, size_t header, size_t segmentEnd)
{
	if (header + 8 > segmentEnd || (std::memcmp(jpeg + header, "MM", 2) != 0 && std::memcmp(jpeg + header, "II", 2) != 0))
		return std::unexpected{ "MPF: no MP header" };
	const bool bigEndian = jpeg[header] == 'M';
	const size_t ifd = header + read32(jpeg + header + 4, bigEndian);
	if (ifd + 2 > segmentEnd)
		return std::unexpected{ "MPF: the MP Index IFD lies outside its segment" };

	const size_t tagCount = read16(jpeg + ifd, bigEndian);
	for (size_t i = 0; i < tagCount; ++i)
	{
		const size_t tag = ifd + 2 + 12 * i;
		if (tag + 12 > segmentEnd)
			return std::unexpected{ "MPF: the MP Index IFD lies outside its segment" };
		if (read16(jpeg + tag, bigEndian) != 0xB002) // MPEntry
			continue;

		const size_t length = read32(jpeg + tag + 4, bigEndian);
		const size_t first = header + read32(jpeg + tag + 8, bigEndian);
		if (length == 0 || length % 16 != 0 || first + length > segmentEnd)
			return std::unexpected{ "MPF: the MP entries lie outside their segment" };
		return MpEntries{ .header = header, .first = first, .count = length / 16, .bigEndian = bigEndian };
	}
	return MpEntries{};
}

// The MP entries of the first MPF segment before the first scan; none without one
std::expected<MpEntries, std::string> findMpEntries(const Bytes& jpeg)
{
	// Marker segments after SOI: FF, the marker, a big-endian length that counts itself
	size_t marker = 2;
	while (marker + 4 <= jpeg.size() && !(jpeg[marker] == 0xFF && jpeg[marker + 1] == 0xDA)) // SOS
	{
		if (jpeg[marker] != 0xFF || jpeg[marker + 1] == 0xFF) // extraneous bytes and fill bytes, skipped as libjpeg skips them
		{
			++marker;
			continue;
		}
		if (jpeg[marker + 1] == 0x01 || (jpeg[marker + 1] >= 0xD0 && jpeg[marker + 1] <= 0xD7)) // TEM, RSTn: no length; libjpeg skips them
		{
			marker += 2;
			continue;
		}
		const size_t length = size_t{ jpeg[marker + 2] } << 8 | jpeg[marker + 3];
		const size_t segmentEnd = marker + 2 + length;
		if (length < 2 || segmentEnd > jpeg.size())
			return std::unexpected{ "a marker segment runs past the end of the file" };
		if (jpeg[marker + 1] == 0xE2 && length >= 2 + 4 && std::memcmp(jpeg.data() + marker + 4, "MPF\0", 4) == 0)
			return parseMpIndex(jpeg.data(), marker + 8, segmentEnd);
		marker = segmentEnd;
	}
	return MpEntries{};
}

// Appends each image the source's MP entries list after the copy's end of image, and rewrites the copy's entries to match.
// The copy's MPF segment is the source's, copied verbatim. Empty on success, else what is wrong with the source's entries.
std::string transferMpImages(const Bytes& source, Bytes& copy)
{
	const std::expected<MpEntries, std::string> sourceEntries = findMpEntries(source);
	if (!sourceEntries)
		return sourceEntries.error();
	if (sourceEntries->count == 0)
		return {};
	const std::expected<MpEntries, std::string> copyEntries = findMpEntries(copy);
	if (!copyEntries || copyEntries->count != sourceEntries->count || copyEntries->bigEndian != sourceEntries->bigEndian)
		return "MPF: the copy's segment differs from the source's";

	const bool bigEndian = sourceEntries->bigEndian;
	if (read32(source.data() + sourceEntries->first + 8, bigEndian) != 0)
		return "MPF: the first MP entry is not the image the file decodes as";
	write32(copy.data() + copyEntries->first + 4, static_cast<uint32_t>(copy.size()), bigEndian);

	for (size_t i = 1; i < sourceEntries->count; ++i)
	{
		const unsigned char* const sourceEntry = source.data() + sourceEntries->first + 16 * i;
		const size_t size = read32(sourceEntry + 4, bigEndian);
		const size_t offset = read32(sourceEntry + 8, bigEndian);
		if (offset == 0) // an image not in this file
			continue;

		const size_t start = sourceEntries->header + offset;
		if (size < 2 || start + size > source.size() || source[start] != 0xFF || source[start + 1] != 0xD8)
			return "MPF: MP entry " + std::to_string(i + 1) + " does not point at a JPEG within the file";
		write32(copy.data() + copyEntries->first + 16 * i + 8, static_cast<uint32_t>(copy.size() - copyEntries->header), bigEndian);
		copy.insert(copy.end(), source.begin() + static_cast<ptrdiff_t>(start), source.begin() + static_cast<ptrdiff_t>(start + size));
	}
	return {};
}

void copyHuffmanTable(j_compress_ptr dst, JHUFF_TBL*& dstTable, const JHUFF_TBL* srcTable)
{
	if (!srcTable)
		return;

	if (!dstTable)
		dstTable = jpeg_alloc_huff_table(reinterpret_cast<j_common_ptr>(dst));
	std::memcpy(dstTable->bits, srcTable->bits, sizeof srcTable->bits);
	std::memcpy(dstTable->huffval, srcTable->huffval, sizeof srcTable->huffval);
	dstTable->sent_table = FALSE;
}

struct ErrorManager {
	jpeg_error_mgr pub; // first: libjpeg reaches this struct through its err pointer
	std::jmp_buf* jump = nullptr; // in the frame of the setjmp, not here: its alignment would pad this struct
	const char* inputPath = nullptr;
};

// Replaces libjpeg's default handler, which prints the message and exits the process
[[noreturn]] void printAndJumpOnError(j_common_ptr info)
{
	auto& errors = *reinterpret_cast<ErrorManager*>(info->err);
	char message[JMSG_LENGTH_MAX];
	info->err->format_message(info, message);
	std::fprintf(stderr, "%s: %s\n", errors.inputPath, message);
	std::longjmp(*errors.jump, 1);
}

// One transcode's input, output and libjpeg objects, kept outside the frames a longjmp from printAndJumpOnError crosses:
// those frames hold only trivially destructible locals. jpeg_destroy_* is safe on a zero-initialized object.
struct Transcode {
	Mode mode = Mode::Baseline;
	const Bytes* source = nullptr;
	Bytes copy; // the output: the copy's image, up to its end of image

	ErrorManager errors{};
	jpeg_decompress_struct src{};
	jpeg_compress_struct dst{};
	jpeg_decompress_struct check{}; // decodes the copy
	// jpeg_mem_dest's buffer. Freed once jpeg_finish_compress has made it final; an error before that leaks it, the process then exiting.
	unsigned char* encoded = nullptr;
	unsigned long encodedSize = 0;

	~Transcode()
	{
		jpeg_destroy_decompress(&check);
		jpeg_destroy_compress(&dst);
		jpeg_destroy_decompress(&src);
	}
};

bool copyMatchesSource(Transcode& job, jvirt_barray_ptr* srcCoefficients)
{
	jpeg_decompress_struct& src = job.src;
	jpeg_decompress_struct& check = job.check;
	jpeg_create_decompress(&check);
	jpeg_mem_src(&check, job.copy.data(), static_cast<unsigned long>(job.copy.size()));
	jpeg_read_header(&check, TRUE);
	jvirt_barray_ptr* copyCoefficients = jpeg_read_coefficients(&check);

	// Compares coefficients, not warnings: libjpeg only warns on corrupt entropy-coded data
	bool match = check.num_components == src.num_components;
	for (int ci = 0; match && ci < src.num_components; ++ci)
	{
		const jpeg_component_info& component = src.comp_info[ci];
		for (JDIMENSION row = 0; match && row < component.height_in_blocks; ++row)
		{
			const JBLOCKARRAY srcRow = src.mem->access_virt_barray(reinterpret_cast<j_common_ptr>(&src), srcCoefficients[ci], row, 1, FALSE);
			const JBLOCKARRAY copyRow = check.mem->access_virt_barray(reinterpret_cast<j_common_ptr>(&check), copyCoefficients[ci], row, 1, FALSE);
			match = std::memcmp(srcRow[0], copyRow[0], component.width_in_blocks * sizeof(JBLOCK)) == 0;
		}
	}
	return match;
}

// Fills job.copy. On failure, prints why and returns false.
bool encodeCheckedCopy(Transcode& job)
{
	jpeg_decompress_struct& src = job.src;
	jpeg_create_decompress(&src);
	jpeg_mem_src(&src, job.source->data(), static_cast<unsigned long>(job.source->size()));
	jpeg_save_markers(&src, JPEG_COM, 0xFFFF);
	for (int app = 0; app < 16; ++app)
		jpeg_save_markers(&src, JPEG_APP0 + app, 0xFFFF);
	jpeg_read_header(&src, TRUE);

	if (job.mode == Mode::DropRestart && (src.progressive_mode || src.arith_code))
	{
		std::fprintf(stderr, "%s is not baseline Huffman-coded\n", job.errors.inputPath);
		return false;
	}

	jvirt_barray_ptr* coefficients = jpeg_read_coefficients(&src);

	jpeg_compress_struct& dst = job.dst;
	jpeg_create_compress(&dst);
	jpeg_copy_critical_parameters(&src, &dst);

	switch (job.mode)
	{
	case Mode::Baseline:
		dst.optimize_coding = TRUE;
		break;
	case Mode::DropRestart:
		// jpeg_copy_critical_parameters assigns tables by color space, not as the source did
		for (int ci = 0; ci < src.num_components; ++ci)
		{
			dst.comp_info[ci].dc_tbl_no = src.comp_info[ci].dc_tbl_no;
			dst.comp_info[ci].ac_tbl_no = src.comp_info[ci].ac_tbl_no;
		}
		// A DC difference across a former restart boundary may need a symbol these tables lack.
		// The sequential Huffman encoder emits nothing for a missing symbol: copyMatchesSource detects the damage.
		for (int i = 0; i < NUM_HUFF_TBLS; ++i)
		{
			copyHuffmanTable(&dst, dst.dc_huff_tbl_ptrs[i], src.dc_huff_tbl_ptrs[i]);
			copyHuffmanTable(&dst, dst.ac_huff_tbl_ptrs[i], src.ac_huff_tbl_ptrs[i]);
		}
		dst.optimize_coding = FALSE;
		break;
	case Mode::Arithmetic:
		dst.arith_code = TRUE;
		if (src.progressive_mode)
			jpeg_simple_progression(&dst);
		break;
	}

	dst.restart_interval = 0;
	dst.restart_in_rows = 0;
	// The source's own JFIF and Adobe segments are among the copied markers
	dst.write_JFIF_header = FALSE;
	dst.write_Adobe_marker = FALSE;

	jpeg_mem_dest(&dst, &job.encoded, &job.encodedSize);
	jpeg_write_coefficients(&dst, coefficients);
	for (jpeg_saved_marker_ptr marker = src.marker_list; marker; marker = marker->next)
		jpeg_write_marker(&dst, marker->marker, marker->data, marker->data_length);
	jpeg_finish_compress(&dst);
	job.copy.assign(job.encoded, job.encoded + job.encodedSize);
	std::free(job.encoded);
	job.encoded = nullptr;

	if (!copyMatchesSource(job, coefficients))
	{
		std::fprintf(stderr, "%s: the copy does not decode to the source's coefficients\n", job.errors.inputPath);
		return false;
	}
	return true;
}

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4611) // setjmp with C++ objects: the frames the longjmp crosses hold none with destructors (see Transcode)
#endif

// encodeCheckedCopy with libjpeg's errors printed and returned as false
bool encodeCheckedCopyGuarded(Transcode& job)
{
	job.src.err = jpeg_std_error(&job.errors.pub);
	job.dst.err = job.check.err = &job.errors.pub;
	job.errors.pub.error_exit = printAndJumpOnError;
	std::jmp_buf jump;
	job.errors.jump = &jump;
	// Volatile: GCC's -Wclobbered flags a variable live across setjmp that a register may hold
	Transcode* volatile guarded = &job;
	if (setjmp(jump))
		return false;
	return encodeCheckedCopy(*guarded);
}

#ifdef _MSC_VER
#pragma warning(pop)
#endif

} // namespace

int main(int argc, char* argv[])
{
	if (argc != 4)
	{
		std::fputs(USAGE, stderr);
		return 2;
	}

	const std::string_view modeArgument = argv[1];
	Mode mode;
	if (modeArgument == "--baseline")
		mode = Mode::Baseline;
	else if (modeArgument == "--drop-restart")
		mode = Mode::DropRestart;
	else if (modeArgument == "--arithmetic")
		mode = Mode::Arithmetic;
	else
	{
		std::fputs(USAGE, stderr);
		return 2;
	}

	const std::optional<Bytes> source = readFile(argv[2]);
	if (!source)
	{
		std::fprintf(stderr, "Cannot read %s\n", argv[2]);
		return 1;
	}

	Bytes copy;
	{
		Transcode job{ .mode = mode, .source = &*source };
		job.errors.inputPath = argv[2];
		if (!encodeCheckedCopyGuarded(job))
			return 1;
		copy = std::move(job.copy);
	}
	if (const std::string error = transferMpImages(*source, copy); !error.empty())
	{
		std::fprintf(stderr, "%s: %s\n", argv[2], error.c_str());
		return 1;
	}

	// Created only after every check: a failure before this point leaves no output file
	FILE* output = std::fopen(argv[3], "wb");
	if (!output)
	{
		std::fprintf(stderr, "Cannot create %s\n", argv[3]);
		return 1;
	}
	const bool written = std::fwrite(copy.data(), 1, copy.size(), output) == copy.size();
	if (std::fclose(output) != 0 || !written)
	{
		std::fprintf(stderr, "Cannot write %s; deleted\n", argv[3]);
		std::remove(argv[3]);
		return 1;
	}
	return 0;
}
