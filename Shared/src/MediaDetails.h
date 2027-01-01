#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <cstdint>

class QDateTime;
class QSize;

namespace VideoDecoding { struct VideoProperties; }

// What is known about a media file, as display text
namespace MediaDetails {

// "24.5 MiB (25,690,112 bytes)"
[[nodiscard]] QString fileSizeText(int64_t size);
// A UTC date is shown in local time, any other in its own time zone
[[nodiscard]] QString dateText(const QDateTime& date);
// "6000 × 4000 (24.0 MP)"
[[nodiscard]] QString dimensionsText(QSize size);

// "name: value"
[[nodiscard]] QString line(const QString& name, const QString& value);
// The duration, the streams and the container's tags, one line each, without what is unknown. Leaves out the dimensions.
[[nodiscard]] QStringList videoLines(const VideoDecoding::VideoProperties& video);

} // namespace MediaDetails
