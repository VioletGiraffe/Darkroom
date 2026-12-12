#pragma once

#include "ImageMetadata/ImageInfo.h"
#include "MetadataRows.h" // image-metadata

DISABLE_COMPILER_WARNINGS
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <vector>

// ImageInfoPanel's content: an ImageInfo's values as text, in groups
namespace ImageInfoRows {

using Row = ImageMetadata::MetadataRow;
using Group = ImageMetadata::MetadataGroup;

// Groups without rows are left out
[[nodiscard]] std::vector<Group> groups(const QString& path, const ImageMetadata::ImageInfo& info);

} // namespace ImageInfoRows
