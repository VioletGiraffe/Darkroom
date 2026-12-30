#pragma once

#include "compiler/compiler_warnings_control.h"
#include "utility/named_type_wrapper.hpp"

DISABLE_COMPILER_WARNINGS
#include <QDateTime>
#include <QImage>
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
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

// How a video's samples code brightness
enum class TransferFunction {
	Unknown, // not read, or the video does not state it: then SDR by convention
	Sdr,
	Pq,      // HDR10, HDR10+ and most Dolby Vision
	Hlg,
};

struct VideoProperties {
	QString codec;           // FFmpeg's codec name, whichever decoder decodes it: "h264", "av1"
	int bitDepth = -1;       // negative when unknown
	TransferFunction transfer = TransferFunction::Unknown;
	QSize frameSize;         // in stored pixels, the rotation applied
	QSize displaySize;       // the sample aspect and the rotation applied; empty when the aspect was not read
	int rotation = 0;        // clockwise degrees, a multiple of 90
	bool interlaced = false; // false when unknown
	double durationS = -1;   // negative when unknown
	double frameRate = -1;   // frames per second: the stream's average, else its base rate; negative when unknown
	int64_t bitRate = -1;    // the video stream's, bits per second; negative when the container does not give it, as in Matroska
	QString containerFormat; // FFmpeg's demuxer names: "mov,mp4,m4a,3gp,3g2,mj2"
	QString audioCodec;      // the best audio stream's, FFmpeg's name; empty without one or when the file does not give its format
	int audioChannels = 0;   // 0 when audioCodec is empty

	// From the container's tags, as written there; mostly a camera's or a phone's
	QDateTime creationTime;  // of the recording, or of the encoding; invalid when absent
	QString cameraMake;
	QString cameraModel;
	QString location;        // ISO 6709: "+48.8577+002.2950/"

	[[nodiscard]] int64_t durationMs() const; // negative when unknown
};

// The first video stream, from the file's headers and the few packets FFmpeg reads to complete them.
// Fails on a file without a video stream.
[[nodiscard]] std::expected<VideoProperties, QString> readVideoProperties(const QString& path);

// readVideoProperties from the header alone, without decoding frames, where that gives the size and the duration (MP4, MOV, Matroska, WebM, ASF, AVI).
// What the header does not state stays unknown: bitDepth, interlaced, transfer and displaySize can.
[[nodiscard]] std::expected<VideoProperties, QString> readVideoHeaderProperties(const QString& path);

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
	               // interlaced H.264 and MPEG-2 decode as Software
	SoftwareFirst, // as Software; HardwareFirst's hardware decoders only when no decoder decodes in software (AV1 in Qt's FFmpeg)
};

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

	// As in VideoProperties: a file's header may not give them
	int bitDepth = -1;
	TransferFunction transfer = TransferFunction::Unknown;
	QSize displaySize;
};

// readPackets, then decodePackets with each kind of decoder decoding names in turn.
// First ignores the time. A FractionOfDuration fails without a duration.
// timeS counts from the container's start; with a FractionOfDuration, an MP4's or MOV's may count from its video stream's start.
// Decoding starts at the first keyframe reached, and H.264's output at the first frame its decoder recovers: after a seek
// in a file without an index (MPEG-TS), that frame may lie past the time.
// The image fits box, never enlarged, with square pixels and upright.
// A hardware decode creates each device type once for the process, on its first use, and keeps it.
// isCancelled, when given, is called between the steps, before each packet read and before each packet decoded; once it returns true, the decode
// ends as Cancelled. It cannot stop a step already running: an open, a seek, one packet's decoding, the conversion.
[[nodiscard]] DecodedFrame decodeFrame(const QString& path, FramePosition position, FractionOfDuration time, QSize box, Decoding decoding,
	const std::function<bool()>& isCancelled = {});
[[nodiscard]] DecodedFrame decodeFrame(const QString& path, FramePosition position, SecondsIntoVideo time, QSize box, Decoding decoding,
	const std::function<bool()>& isCancelled = {});

// The frames decodeFrame decodes for Exact at each of times, in that order, from one read of the file on one decoder.
// A decoder failure moves the frames not decoded yet on to the next decoder.
// On failure, the failure as decodeFrame returns it; the frames decoded before it are not returned.
[[nodiscard]] std::expected<std::vector<DecodedFrame>, DecodedFrame> decodeExactFrames(const QString& path, std::span<const FractionOfDuration> times,
	QSize box, Decoding decoding, const std::function<bool()>& isCancelled = {});

// A decode in two stages, for a caller that runs reading and decoding on different threads: readPackets reads the compressed packets of a video's
// frames from the file, decodePackets decodes them without touching the file.

// The packets readPackets read for each of its frames, with what decoding them needs: the codec parameters, time base, start and sample aspect.
// Usable on any thread, by one at a time.
class PacketBundle
{
public:
	struct Data; // VideoDecoding's
	explicit PacketBundle(std::unique_ptr<Data> data) noexcept;
	PacketBundle(PacketBundle&&) noexcept;
	PacketBundle& operator=(PacketBundle&&) = delete;
	~PacketBundle();

	[[nodiscard]] size_t frameCount() const;
	// From the file's header and the packets read; without the stream info (see readPackets), bitDepth, transfer and displaySize can be unknown
	[[nodiscard]] const VideoProperties& properties() const;

	[[nodiscard]] const Data& data() const { return *_data; }

private:
	std::unique_ptr<Data> _data;
};

// The packets decodeFrame decodes for position at each of times, in that order, from one open of the file. Each frame's packets start where a seek to
// its time lands, at the first keyframe for codecs other than H.264, and end at the end of the file or once they hold the frame:
//   First, KeyframeAtOrBefore - the first packet and 16 more: a frame coded as two fields takes two packets, and a decoder holds back up to 16 frames
//   Exact - up to the first packet decoded at or past the earliest time shown at or past the time, at least two; without decode times,
//     16 packets past the first shown past the time
//   H.264 whose first packet is no keyframe (a seek by bytes, in MPEG-TS) - up to 2 s past the time: its decoder's output starts where it
//     recovers, which no packet flag shows
// Reading stops once a frame's packets reach 128 MiB. A decode that runs out of packets before its frame fails.
// Fails as decodeFrame does in the file, such as in an open, a seek or a read, never in a decoder: none is created. First takes a single time.
// Times in seconds always read the stream info (avformat_find_stream_info); fractions skip it where the header and the packets give what decoding and
// decoderRoute need.
[[nodiscard]] std::expected<PacketBundle, DecodedFrame> readPackets(const QString& path, FramePosition position, std::span<const FractionOfDuration> times,
	const std::function<bool()>& isCancelled = {});
[[nodiscard]] std::expected<PacketBundle, DecodedFrame> readPackets(const QString& path, FramePosition position, std::span<const SecondsIntoVideo> times,
	const std::function<bool()>& isCancelled = {});

// Where a dispatcher (DecodeDispatcher.h) may decode a bundle
enum class DecoderRoute {
	HardwareOnly,    // no software decoder (AV1 in Qt's FFmpeg)
	PrefersHardware, // HEVC or VP9 with the shorter side above 1080 or more than 8 bits per sample; software when the hardware fails.
	                 // The one measured, a 10-bit 4K HEVC, decoded 1.8-2.8x slower in software than hardware first, waiting included
	                 // (docs/video-thumbnail-performance.md)
	SoftwareOnly,    // interlaced H.264 and MPEG-2 (see Decoding::HardwareFirst),
	                 // no hardware decoder with a device
	Either,
};
// May create the first hardware device type's device
[[nodiscard]] DecoderRoute decoderRoute(const PacketBundle& bundle);

enum class DecoderKind {
	Hardware, // a decoder on each of the platform's video decoding devices in turn, as HardwareFirst tries them; never for interlaced H.264 or MPEG-2
	Software, // as Software
};

struct DecodedPackets {
	std::vector<DecodedFrame> frames; // from firstFrame on, in order, up to the first that failed
	DecodedFrame failure;             // why the next frame failed; empty error when every frame was decoded
	bool otherKindMayDecode = false;  // a decoder failed or refused, not the file: the frames left may decode with the other kind
};

// The bundle's frames from firstFrame on, decoded with decoders of kind only, each tried in turn until one decodes them. A decoder failure moves the frames
// not decoded yet on to the next decoder. Images and isCancelled as decodeFrame's.
[[nodiscard]] DecodedPackets decodePackets(const PacketBundle& bundle, size_t firstFrame, QSize box, DecoderKind kind,
	const std::function<bool()>& isCancelled = {});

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

// A decoded frame in its own size and pixel format, held by reference until destroyed; the size a scaler scales it to, in the stored orientation,
// and the clockwise rotation that turns it upright. Usable on any thread, also after the decode returns.
class UnscaledFrame
{
public:
	// Takes over the reference: for VideoDecoding
	UnscaledFrame(AVFrame* referenced, QSize scaledSize, int rotation) noexcept : _frame{ referenced }, _scaledSize{ scaledSize }, _rotation{ rotation } {}
	UnscaledFrame(UnscaledFrame&& other) noexcept;
	UnscaledFrame& operator=(UnscaledFrame&&) = delete;
	~UnscaledFrame();

	// The memory the reference keeps alive
	[[nodiscard]] size_t bytes() const;

private:
	friend class YuvScaler;
	friend class RgbScaler;
	AVFrame* _frame;
	QSize _scaledSize;
	int _rotation;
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

// Scales frames to RGB images in one swscale pass and turns them upright, as decodeFrame's images; one thread at a time
class RgbScaler
{
public:
	RgbScaler() = default;
	RgbScaler(const RgbScaler&) = delete;
	RgbScaler& operator=(const RgbScaler&) = delete;
	~RgbScaler();

	// Null on failure
	[[nodiscard]] QImage scale(const UnscaledFrame& frame);

private:
	SwsContext* _context = nullptr;
	QSize _size;
	int _sourceWidth = 0, _sourceHeight = 0, _sourceFormat = -1, _colorSpace = -1, _colorRange = -1;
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
// A decoder failure moves on to the next decoder, which continues from the first grid point not given to onFrame. Decoding and isCancelled as for decodeFrame.
// Frame threading: throughput over the first frame's delay.
[[nodiscard]] FrameSequence decodeFrames(const QString& path, double startS, double frameRate, int frameCount, QSize uprightSize, Decoding decoding,
	const std::function<bool(UnscaledFrame frame, int repeats)>& onFrame, const std::function<bool()>& isCancelled = {});

// A stretch of a video, from the frame showing at startS through the frame showing at endS; the times as SecondsIntoVideo counts them
struct TimeRange {
	double startS = 0;
	double endS = 0;
};

// The frames of the video, or of range when given, as the decoder outputs them, each once: the 1st, then every frameStep-th.
// A skipped frame is not copied from a device.
// A range is decoded forward from a keyframe at or before its start. Where no seek lands there, as in some files without an index (MPEG-TS, MPEG-PS),
// the file is decoded from its start instead, which takes as long as the frames before the range take to decode.
// A frame shows until the next one starts, whatever its duration: a range of one time gives one frame. A range past the last frame gives that frame, one
// before the first frame gives the first. A frame without a timestamp counts as starting where the frame before it ends.
// Each frame is to be scaled to its display size, with square pixels; timeS counts from the container's start, negative when unknown.
// onFrame returning false ends the decode as Cancelled. A decoder failure moves on to the next decoder, which decodes from the same place again and
// gives onFrame only the frames past the last it was given. Decoding and isCancelled as for decodeFrames.
// Frame threading: throughput over the first frame's delay.
[[nodiscard]] FrameSequence decodeEveryNthFrame(const QString& path, int frameStep, std::optional<TimeRange> range, Decoding decoding,
	const std::function<bool(UnscaledFrame frame, double timeS)>& onFrame, const std::function<bool()>& isCancelled = {});

} // namespace VideoDecoding
