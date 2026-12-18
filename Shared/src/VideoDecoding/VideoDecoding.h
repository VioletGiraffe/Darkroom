#pragma once

#include "compiler/compiler_warnings_control.h"
#include "utility/named_type_wrapper.hpp"

DISABLE_COMPILER_WARNINGS
#include <QImage>
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <span>
#include <vector>

struct AVFrame;
struct SwsContext;

// A video's properties, one of its frames or a sequence of them, read in this process by Qt Multimedia's own FFmpeg libraries (see LibavLibraries.h).
// The first call of any function here loads the libraries, once for the process: requires a QCoreApplication, whose folder is searched first.
namespace VideoDecoding {

// Empty when the libraries are usable, else why not
[[nodiscard]] QString unavailableReason();

// "9.0.2"; empty when the libraries are unavailable
[[nodiscard]] QString ffmpegVersion();

// For benchmarks: hardware decoding uses only this FFmpeg device type ("d3d11va"), on the given device (an adapter index for DXVA2 and
// D3D11VA, a DRM render node for VA-API; empty: the default), instead of the platform's types. Creates the device at once.
// Must precede every decode, and is not thread-safe against one.
// Empty on success, else why not: an unknown type, one no decoder takes, a device that cannot be created, a second call or one after
// hardware decoding started, unusable libraries.
[[nodiscard]] QString overrideHardwareDevice(const QString& type, const QString& device = {});
// "d3d11va:1" or "d3d11va"; empty without an override
[[nodiscard]] QString hardwareDeviceOverride();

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
	Exact,              // the frame showing at the time: decoded forward from the keyframe at or before it; past the last frame, the last frame
};

// A frame's time as a fraction of the video's duration, which is read from the file
DECLARE_NAMED_TYPE(double, FractionOfDuration);
// A frame's time in seconds from the container's start, as QMediaPlayer's positions count; the video stream may start later.
// Qt documents a position only as counted from "the beginning of the media": the container's start is a private detail of its FFmpeg backend.
// Known and not acted on: a change in Qt would shift frames only in files whose container starts before their video stream, and the detail is unreliable to pin.
DECLARE_NAMED_TYPE(double, SecondsIntoVideo);

// A decode that fails in its decoder is tried again with the next one; a failure in the file, such as a read or seek error, ends it.
// A device that refused a kind of stream (codec, profile, pixel format, larger than 1920x1088 or not) does not decode that kind again in this process.
enum class Decoding {
	Software,      // FFmpeg's decoders that decode in software, libdav1d first, the rest in FFmpeg's order; Qt's FFmpeg has none for AV1
	HardwareFirst, // a decoder on each of the platform's video decoding devices in turn (Windows: DXVA2; see overrideHardwareDevice), then as Software;
	               // interlaced H.264 decodes as Software
	SoftwareFirst, // as Software; HardwareFirst's hardware decoders only when no decoder decodes in software (AV1 in Qt's FFmpeg)
	HardwareWhenSlotFree, // a slot stands for a decode running on the hardware: as HardwareFirst while one is free, else as SoftwareFirst.
	                      // A decode with no software decoder (AV1) takes one even when none is free: it runs on the hardware regardless.
	                      // No slot, as SoftwareFirst: MPEG-2 (it decoded slower in hardware on every GPU measured), a codec with no
	                      // hardware decoder, interlaced H.264 (as Software, see HardwareFirst).
	                      // The slot is given back when the decode ends or falls back to a software decoder.
	                      // Only HardwareWhenSlotFree decodes count: HardwareFirst ones (the tiles, the frame cache) take no slot.
};

// For benchmarks: HardwareWhenSlotFree's slots, 2 by default, the count measured (docs/video-thumbnail-performance.md).
// Must precede every decode, and is not thread-safe against one.
void setHardwareSlotCount(int count);

// Software for interlaced H.264 (see HardwareFirst), else decoding: for a caller that read the properties anyway.
// A decode of a fraction of the duration opens an MP4 or MOV without avformat_find_stream_info and sees the interlacing only when the header states it.
[[nodiscard]] Decoding decodingFor(const VideoProperties& properties, Decoding decoding);

enum class DecodeFailure {
	None,
	Unavailable, // the libraries are unusable: see unavailableReason()
	NoDuration,  // a FractionOfDuration needs the duration, which the file does not give
	Cancelled,
	Other,
};

struct DecodedFrame {
	QImage image;      // null on failure
	double timeS = -1; // the frame's start, from the start of the video; negative when unknown
	QString decoder;   // FFmpeg's decoder name, and the hardware device type when one decoded the frame: "av1 + dxva2"
	                   // On failure: each decoder tried and the device it was given, "av1 + dxva2, then libdav1d"; empty when no decoder was tried
	DecodeFailure failure = DecodeFailure::None;
	QString error;     // on failure, each attempt's in order
};

// First ignores the time. A FractionOfDuration fails without a duration.
// timeS counts from the container's start; with a FractionOfDuration, an MP4's or MOV's may count from its video stream's start.
// Decoding starts at the first keyframe reached, and H.264's output at the first frame its decoder recovers: after a seek
// in a file without an index (MPEG-TS), that frame may lie past the time.
// The image fits box, never enlarged, with square pixels and upright.
// A hardware decode creates each device type once for the process, on its first use, and keeps it.
// isCancelled, when given, is called between the steps and before each packet read; once it returns true, the decode ends as Cancelled.
// It cannot stop a step already running: an open, a seek, one packet's decoding, the conversion.
[[nodiscard]] DecodedFrame decodeFrame(const QString& path, FramePosition position, FractionOfDuration time, QSize box, Decoding decoding,
	const std::function<bool()>& isCancelled = {});
[[nodiscard]] DecodedFrame decodeFrame(const QString& path, FramePosition position, SecondsIntoVideo time, QSize box, Decoding decoding,
	const std::function<bool()>& isCancelled = {});

// The frames decodeFrame decodes for Exact at each of times, in that order, from one open of the file on one decoder: HardwareWhenSlotFree holds
// one slot for all of them. A decoder failure moves the frames not decoded yet on to the next decoder.
// On failure, the failure as decodeFrame returns it; the frames decoded before it are not returned.
[[nodiscard]] std::expected<std::vector<DecodedFrame>, DecodedFrame> decodeExactFrames(const QString& path, std::span<const FractionOfDuration> times,
	QSize box, Decoding decoding, const std::function<bool()>& isCancelled = {});

// The Y'CbCr-to-RGB matrices a video's samples are coded with
enum class YuvMatrix {
	Bt601,
	Bt709,
	Bt2020,
};

// One frame as 8-bit Y'CbCr 4:2:0 planes in the video's own matrix and range, not turned upright
struct YuvFrame {
	const uint8_t* planes[3]{}; // Y, Cb, Cr
	int strides[3]{};
	QSize size; // of the Y plane: even sides
};

// A decoded frame in its own size and pixel format, held by reference until destroyed, and the size YuvScaler scales it to.
// Usable on any thread, also after decodeFrames returns.
class UnscaledFrame
{
public:
	// Takes over the reference: for VideoDecoding
	UnscaledFrame(AVFrame* referenced, QSize scaledSize) noexcept : _frame{ referenced }, _scaledSize{ scaledSize } {}
	UnscaledFrame(UnscaledFrame&& other) noexcept;
	UnscaledFrame& operator=(UnscaledFrame&&) = delete;
	~UnscaledFrame();

	// The memory the reference keeps alive
	[[nodiscard]] size_t bytes() const;

private:
	friend class YuvScaler;
	AVFrame* _frame;
	QSize _scaledSize;
};

// Scales frames to YuvFrames in one swscale pass, their matrix and range kept; one thread at a time
class YuvScaler
{
public:
	YuvScaler() = default;
	YuvScaler(const YuvScaler&) = delete;
	YuvScaler& operator=(const YuvScaler&) = delete;
	~YuvScaler();

	// Valid until the next call; null planes on failure
	[[nodiscard]] YuvFrame scale(const UnscaledFrame& frame);

private:
	std::vector<uint8_t> _planes; // Y, then Cb, then Cr
	QSize _size;
	SwsContext* _context = nullptr;
	int _sourceWidth = 0, _sourceHeight = 0, _sourceFormat = -1;
};

struct FrameSequence {
	int rotation = 0; // clockwise degrees that turn the frames upright
	YuvMatrix matrix = YuvMatrix::Bt709;
	bool fullRange = false;
	QString decoder;  // as DecodedFrame::decoder names it
	DecodeFailure failure = DecodeFailure::None;
	QString error;    // on failure, each attempt's in order
};

// The frames showing at startS + k / frameRate from the container's start, for k from 0 to frameCount - 1: decoded forward from the keyframe at or before
// startS, each to be scaled to uprightSize turned to the stored orientation, with square pixels. Grid points before the first frame show it; those after
// the last frame show the last one.
// onFrame gets each distinct frame once, with the number of consecutive grid points it shows at; returning false ends the decode as Cancelled.
// A decoder failure moves on to the next decoder only before onFrame was first called. Decoding and isCancelled as for decodeFrame.
// Frame threading: throughput over the first frame's delay.
[[nodiscard]] FrameSequence decodeFrames(const QString& path, double startS, double frameRate, int frameCount, QSize uprightSize, Decoding decoding,
	const std::function<bool(UnscaledFrame frame, int repeats)>& onFrame, const std::function<bool()>& isCancelled = {});

} // namespace VideoDecoding
