#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <cstdint>
#include <expected>
#include <optional>

// Limits on what avformat_find_stream_info reads, set in AVFormatContext's fields of these names; negative: FFmpeg's default
struct StreamInfoLimits
{
	int64_t maxAnalyzeDurationUs = -1; // max_analyze_duration
	int fpsProbeFrames = -1;           // fps_probe_size
	int64_t probeBytes = -1;           // probesize
};

// "analyze_ms=200,fps_frames=0,probe_bytes=1000000", any subset, at least one; or why the text does not parse
[[nodiscard]] std::expected<StreamInfoLimits, QString> parseStreamInfoLimits(const QString& text);

struct StreamInfoOptions
{
	QStringList paths; // videos, and folders of them
	QString outFolder;
	int passes = 0;
	std::optional<StreamInfoLimits> limits; // also times and checks avformat_find_stream_info under them
	bool pinned = true;                     // to the performance cores of a hybrid CPU
};

// Times the two steps of VideoDecoding's file opening apart: avformat_open_input, which reads the container's header, and avformat_find_stream_info,
// which reads and decodes packets for what the header leaves out. Lists, per file, the values VideoDecoding reads that the second step changes: a file
// with none could skip it.
// With limits, also times avformat_find_stream_info under them, and lists per file the values that differ from the call without them.
// Returns the process's exit code.
[[nodiscard]] int runStreamInfoBenchmark(const StreamInfoOptions& options);
