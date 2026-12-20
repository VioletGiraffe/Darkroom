#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <libraw/libraw.h>
RESTORE_COMPILER_WARNINGS

#include <cstdint>
#include <optional>

// Header-only and free of Qt: tools/libraw-info includes it too

namespace ImageDecoding {

// A byte range of a file
struct FileSpan {
	int64_t offset = 0;
	int64_t length = 0;
};

// Finds the JPEG preview of a maker note that LibRaw parses but does not list in thumbs_list: Leica's PreviewImage, in the maker notes
// of the M (Typ 240, 246) and S2.
// Not OM System's: LibRaw 0.22.2 misreads the maker note header of an OM System DNG and reports none of its entries.
// Construct before the open. Must be destroyed before the LibRaw instance.
class MakerNotePreviewCollector
{
public:
	explicit MakerNotePreviewCollector(LibRaw& raw) noexcept
		: _raw{ raw }
	{
		raw.set_makernotes_handler(&collectEntry, this);
	}

	~MakerNotePreviewCollector() { _raw.set_makernotes_handler(nullptr, nullptr); }
	MakerNotePreviewCollector(const MakerNotePreviewCollector&) = delete;
	MakerNotePreviewCollector& operator=(const MakerNotePreviewCollector&) = delete;

	// After a successful open; empty when the maker note has no preview or LibRaw lists one at the same offset.
	// The bytes are unchecked: the caller must verify that they hold a JPEG.
	[[nodiscard]] std::optional<FileSpan> preview() const noexcept
	{
		if (_raw.imgdata.idata.maker_index != LIBRAW_CAMERAMAKER_Leica || !_leicaPreview)
			return std::nullopt;

		const libraw_thumbnail_list_t& listed = _raw.imgdata.thumbs_list;
		for (int i = 0; i < listed.thumbcount; ++i)
		{
			if (listed.thumblist[i].toffset == _leicaPreview->offset)
				return std::nullopt;
		}
		return _leicaPreview;
	}

private:
	// LibRaw's makernotes_cb: stream is positioned at the entry's value
	static void collectEntry(void* context, int tag, int type, int count, unsigned int /*byteOrder*/, void* stream, INT64 /*base*/)
	{
		constexpr int UndefinedType = 7;
		// Other Leica maker notes hold a number under this tag: the type and size tell them apart
		if (tag == 0x0300 && type == UndefinedType && count > 4)
		{
			auto& collector = *static_cast<MakerNotePreviewCollector*>(context);
			collector._leicaPreview = FileSpan{ .offset = static_cast<LibRaw_abstract_datastream*>(stream)->tell(), .length = count };
		}
	}

private:
	LibRaw& _raw;
	std::optional<FileSpan> _leicaPreview;
};

} // namespace ImageDecoding
