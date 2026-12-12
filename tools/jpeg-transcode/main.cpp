// Lossless JPEG transcoder for the image test corpus: copies the DCT coefficients and every APPn/COM segment,
// and changes only the entropy coding. No mode writes restart markers; data after the end of image is not copied.

#include <cstdio>
#include <cstring>
#include <string_view>

#include <jpeglib.h>

namespace {

enum class Mode { Baseline, DropRestart, Arithmetic };

constexpr const char* USAGE =
	"Usage: jpeg_transcode <mode> <input.jpg> <output.jpg>\n"
	"  --baseline      sequential Huffman coding with optimized tables\n"
	"  --drop-restart  drops restart markers and keeps the source's Huffman tables; baseline sources only\n"
	"  --arithmetic    arithmetic coding; a progressive source stays progressive\n";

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

// Must run before jpeg_finish_decompress(src): it reads src's coefficient arrays
bool outputMatchesSource(j_decompress_ptr src, jvirt_barray_ptr* srcCoefficients, const char* outputPath)
{
	FILE* file = std::fopen(outputPath, "rb");
	if (!file)
		return false;

	jpeg_decompress_struct copy{};
	jpeg_error_mgr errors{};
	copy.err = jpeg_std_error(&errors);
	jpeg_create_decompress(&copy);
	jpeg_stdio_src(&copy, file);
	jpeg_read_header(&copy, TRUE);
	jvirt_barray_ptr* copyCoefficients = jpeg_read_coefficients(&copy);

	// Compares coefficients, not warnings: libjpeg only warns on corrupt entropy-coded data
	bool match = copy.num_components == src->num_components;
	for (int ci = 0; match && ci < src->num_components; ++ci)
	{
		const jpeg_component_info& component = src->comp_info[ci];
		for (JDIMENSION row = 0; match && row < component.height_in_blocks; ++row)
		{
			const JBLOCKARRAY srcRow = src->mem->access_virt_barray(reinterpret_cast<j_common_ptr>(src), srcCoefficients[ci], row, 1, FALSE);
			const JBLOCKARRAY copyRow = copy.mem->access_virt_barray(reinterpret_cast<j_common_ptr>(&copy), copyCoefficients[ci], row, 1, FALSE);
			match = std::memcmp(srcRow[0], copyRow[0], component.width_in_blocks * sizeof(JBLOCK)) == 0;
		}
	}

	jpeg_destroy_decompress(&copy);
	std::fclose(file);
	return match;
}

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

	FILE* input = std::fopen(argv[2], "rb");
	if (!input)
	{
		std::fprintf(stderr, "Cannot open %s\n", argv[2]);
		return 1;
	}

	// libjpeg's default error handler prints the message and exits
	jpeg_decompress_struct src{};
	jpeg_error_mgr srcErrors{};
	src.err = jpeg_std_error(&srcErrors);
	jpeg_create_decompress(&src);
	jpeg_stdio_src(&src, input);
	jpeg_save_markers(&src, JPEG_COM, 0xFFFF);
	for (int app = 0; app < 16; ++app)
		jpeg_save_markers(&src, JPEG_APP0 + app, 0xFFFF);
	jpeg_read_header(&src, TRUE);

	if (mode == Mode::DropRestart && (src.progressive_mode || src.arith_code))
	{
		std::fprintf(stderr, "%s is not baseline Huffman-coded\n", argv[2]);
		return 1;
	}

	jvirt_barray_ptr* coefficients = jpeg_read_coefficients(&src);

	jpeg_compress_struct dst{};
	jpeg_error_mgr dstErrors{};
	dst.err = jpeg_std_error(&dstErrors);
	jpeg_create_compress(&dst);
	jpeg_copy_critical_parameters(&src, &dst);

	switch (mode)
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
		// The sequential Huffman encoder emits nothing for a missing symbol: outputMatchesSource detects the damage.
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

	FILE* output = std::fopen(argv[3], "wb");
	if (!output)
	{
		std::fprintf(stderr, "Cannot create %s\n", argv[3]);
		return 1;
	}

	jpeg_stdio_dest(&dst, output);
	jpeg_write_coefficients(&dst, coefficients);
	for (jpeg_saved_marker_ptr marker = src.marker_list; marker; marker = marker->next)
		jpeg_write_marker(&dst, marker->marker, marker->data, marker->data_length);

	jpeg_finish_compress(&dst);
	jpeg_destroy_compress(&dst);
	if (std::fclose(output) != 0)
	{
		std::fprintf(stderr, "Cannot write %s\n", argv[3]);
		return 1;
	}

	const bool lossless = outputMatchesSource(&src, coefficients, argv[3]);
	jpeg_finish_decompress(&src);
	jpeg_destroy_decompress(&src);
	std::fclose(input);

	if (!lossless)
	{
		std::fprintf(stderr, "%s does not decode to the source's coefficients; deleted\n", argv[3]);
		std::remove(argv[3]);
		return 1;
	}

	return 0;
}
