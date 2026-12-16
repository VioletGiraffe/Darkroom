#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <vector>

enum class OscillationMethod {
	FfmpegCli,     // OscillatingPlayback's ffmpeg command
	Libav,         // prepareOscillationCache, decoding in software first
	LibavHardware, // prepareOscillationCache, decoding in hardware first
};

struct OscillationPreparationOptions
{
	QStringList paths; // videos, and folders of them
	QString outFolder;
	QString ffmpeg;    // the ffmpeg executable
	std::vector<OscillationMethod> methods;
	int passes = 0;
	double seconds = 0;           // the interval's length
	int quality = 0;              // the in-process methods' JPEG quality
	bool optimizeHuffman = false; // the in-process methods' JPEGs with optimized Huffman tables
	std::vector<int> sweptQualities; // empty: no quality sweep
	bool saveFrames = false;      // each method's and swept quality's middle frame as a PNG
	bool pinned = true;           // to the performance cores of a hybrid CPU
};

inline constexpr OscillationMethod AllOscillationMethods[]{ OscillationMethod::FfmpegCli, OscillationMethod::Libav, OscillationMethod::LibavHardware };

// "ffmpeg-cli", "libav", "libav-hw"
[[nodiscard]] QString oscillationMethodName(OscillationMethod method);

// Times preparing oscillating playback's frame cache, as the video player prepares it: per video, the interval of options.seconds from 10% of the
// duration, earlier when it would run past the end, or the whole video when it is shorter. Returns the process's exit code.
[[nodiscard]] int runOscillationPreparationBenchmark(const OscillationPreparationOptions& options);

struct OscillationDecodeOptions
{
	QStringList paths; // videos, and folders of them
	QString outFolder;
	int passes = 0;
	int quality = 0;   // the cached JPEGs' quality
	bool pinned = true;
};

// Times decoding one cached frame for display, at the video's display size: of the frames sampled over the video, the one with the largest JPEG
// as the cache encodes it, decoded to RGB as OscillatingPlayback decodes it and to Y'CbCr planes. Returns the process's exit code.
[[nodiscard]] int runOscillationDecodeBenchmark(const OscillationDecodeOptions& options);
