#pragma once

#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QImage>
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <cstdint>
#include <expected>
#include <functional>

// A video's properties, one of its frames or a sequence of them, read in this process by Qt Multimedia's own FFmpeg libraries (see LibavLibraries.h).
// The first call of any function here loads the libraries, once for the process: requires a QCoreApplication, whose folder is searched first.
namespace VideoDecoding {

// Empty when the libraries are usable, else why not
[[nodiscard]] QString unavailableReason();

// "9.0.2"; empty when the libraries are unavailable
[[nodiscard]] QString ffmpegVersion();

struct VideoProperties {
	QString codec;           // FFmpeg's codec name, whichever decoder decodes it: "h264", "av1"
	int bitDepth = 8;
	QSize displaySize;       // the sample aspect and the rotation applied
	int rotation = 0;        // clockwise degrees, a multiple of 90
	bool interlaced = false;
	double durationS = -1;   // negative when unknown
	double frameRate = -1;   // frames per second: the stream's average, else its base rate; negative when unknown
	QString containerFormat; // FFmpeg's demuxer names: "mov,mp4,m4a,3gp,3g2,mj2"
};

// The first video stream, from the file's headers and the few packets FFmpeg reads to complete them.
// Fails on a file without a video stream.
[[nodiscard]] std::expected<VideoProperties, QString> readVideoProperties(const QString& path);

enum class FramePosition {
	First,
	KeyframeAtOrBefore, // the keyframe at or before the time: one frame decoded, wherever that keyframe lies
	Exact,              // the frame showing at the time: decoded forward from the keyframe at or before it
};

// A decode that fails in its decoder is tried again with the next one; a failure in the file, such as a read or seek error, ends it
enum class Decoding {
	Software,      // FFmpeg's decoders that decode in software, libdav1d first, the rest in FFmpeg's order; Qt's FFmpeg has none for AV1
	HardwareFirst, // a decoder on the platform's video decoding device, then as Software; H.264 always as Software
	SoftwareFirst, // as Software; the decoder HardwareFirst would try first only when no decoder decodes in software (AV1 in Qt's FFmpeg); H.264 always as Software
};

enum class DecodeFailure {
	None,
	Unavailable, // the libraries are unusable: see unavailableReason()
	NoDuration,  // the position needs the duration, which the file does not give
	Cancelled,
	Other,
};

struct DecodedFrame {
	QImage image;      // null on failure
	double timeS = -1; // the frame's start, from the start of the video; negative when unknown
	QString decoder;   // FFmpeg's decoder name, and the hardware device type when one decoded the frame: "av1 + d3d11va"
	                   // On failure: each decoder tried and the device it was given, "av1 + d3d11va, then libdav1d"; empty when no decoder was tried
	DecodeFailure failure = DecodeFailure::None;
	QString error;     // on failure, each attempt's in order
};

// The time is durationFraction of the video's duration, which is read from the file; First ignores it, the others fail without a duration.
// Decoding starts at the first keyframe reached, and H.264's output at the first frame its decoder recovers: after a seek
// in a file without an index (MPEG-TS), that frame may lie past the time.
// The image fits box, never enlarged, with square pixels and upright.
// A hardware decode creates each device type once for the process, on its first use, and keeps it.
// isCancelled, when given, is called between the steps and before each packet read; once it returns true, the decode ends as Cancelled.
// It cannot stop a step already running: an open, a seek, one packet's decoding, the conversion.
[[nodiscard]] DecodedFrame decodeFrame(const QString& path, FramePosition position, double durationFraction, QSize box, Decoding decoding,
	const std::function<bool()>& isCancelled = {});

// The Y'CbCr-to-RGB matrices a video's samples are coded with
enum class YuvMatrix {
	Bt601,
	Bt709,
	Bt2020,
};

// One frame as 8-bit Y'CbCr 4:2:0 planes in the video's own matrix and range, not turned upright; valid during the callback only
struct YuvFrame {
	const uint8_t* planes[3]{}; // Y, Cb, Cr
	int strides[3]{};
	QSize size; // of the Y plane: even sides
};

struct FrameSequence {
	int rotation = 0; // clockwise degrees that turn the frames upright
	YuvMatrix matrix = YuvMatrix::Bt709;
	bool fullRange = false;
	QString decoder;  // as DecodedFrame::decoder names it
	DecodeFailure failure = DecodeFailure::None;
	QString error;    // on failure, each attempt's in order
};

// The frames showing at startS + k / frameRate from the start of the video, for k from 0 to frameCount - 1: decoded forward from the keyframe at or before
// startS, each scaled to uprightSize turned to the stored orientation, with square pixels. Grid points before the first frame show it; those after the
// last frame show the last one.
// onFrame gets each distinct frame once, with the number of consecutive grid points it shows at; returning false ends the decode as Cancelled.
// A decoder failure moves on to the next decoder only before onFrame was first called. Decoding and isCancelled as for decodeFrame.
// Frame threading: throughput over the first frame's delay.
[[nodiscard]] FrameSequence decodeFrames(const QString& path, double startS, double frameRate, int frameCount, QSize uprightSize, Decoding decoding,
	const std::function<bool(const YuvFrame& frame, int repeats)>& onFrame, const std::function<bool()>& isCancelled = {});

} // namespace VideoDecoding
