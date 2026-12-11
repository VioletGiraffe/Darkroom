#include "VideoDecoding.h"
#include "LibavLibraries.h"

DISABLE_COMPILER_WARNINGS
#include <QFile>
#include <QScopeGuard>
#include <QTransform>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <map>
#include <mutex>
#include <utility>

namespace VideoDecoding {

namespace {

// In order of preference. Not Vulkan: Qt's player stalled on AV1 with the Raspberry Pi 4's Vulkan device, which has no video decoding.
constexpr AVHWDeviceType PlatformDeviceTypes[]{
#if defined(Q_OS_WIN)
	AV_HWDEVICE_TYPE_D3D11VA, AV_HWDEVICE_TYPE_DXVA2,
#elif defined(Q_OS_MACOS)
	AV_HWDEVICE_TYPE_VIDEOTOOLBOX,
#else
	AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_CUDA,
#endif
};

// One device per type for the process, never released: creating one took about 100 ms in ffmpeg's process on an i5-12600KF.
// Null when the creation failed, which is not retried.
// Every decoder of the type shares it: FFmpeg locks a D3D11VA device itself; concurrent decoders on the other types are unverified.
AVBufferRef* hardwareDevice(const LibavLibraries& av, AVHWDeviceType type)
{
	static std::mutex mutex;
	static std::map<AVHWDeviceType, AVBufferRef*> devices;
	const std::scoped_lock lock{ mutex };
	const auto [device, created] = devices.try_emplace(type, nullptr);
	if (created && av.av_hwdevice_ctx_create(&device->second, type, nullptr, nullptr, 0) < 0)
		device->second = nullptr;
	return device->second;
}

// AVCodecContext::get_format: the hardware format attachHardwareDevice stored in opaque, else the first software format
AVPixelFormat chooseDecoderFormat(AVCodecContext* codec, const AVPixelFormat* offered)
{
	const auto hardwareFormat = static_cast<AVPixelFormat>(reinterpret_cast<intptr_t>(codec->opaque));
	for (const AVPixelFormat* format = offered; *format != AV_PIX_FMT_NONE; ++format)
	{
		if (*format == hardwareFormat)
			return *format;
	}
	const LibavLibraries& av = loadLibavLibraries();
	for (const AVPixelFormat* format = offered; *format != AV_PIX_FMT_NONE; ++format)
	{
		if (const AVPixFmtDescriptor* descriptor = av.av_pix_fmt_desc_get(*format); descriptor && !(descriptor->flags & AV_PIX_FMT_FLAG_HWACCEL))
			return *format;
	}
	return AV_PIX_FMT_NONE;
}

// The most preferred device type the decoder supports and the device of which exists; none leaves the codec in software
AVHWDeviceType attachHardwareDevice(const LibavLibraries& av, const AVCodec& decoder, AVCodecContext& codec)
{
	for (const AVHWDeviceType type : PlatformDeviceTypes)
	{
		for (int i = 0; const AVCodecHWConfig* config = av.avcodec_get_hw_config(&decoder, i); ++i)
		{
			if (config->device_type != type || !(config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
				continue;
			AVBufferRef* device = hardwareDevice(av, type);
			if (!device)
				break;
			codec.hw_device_ctx = av.av_buffer_ref(device); // released by avcodec_free_context
			codec.opaque = reinterpret_cast<void*>(static_cast<intptr_t>(config->pix_fmt));
			codec.get_format = chooseDecoderFormat;
			return type;
		}
	}
	return AV_HWDEVICE_TYPE_NONE;
}

QString errorText(const LibavLibraries& av, const char* step, int error)
{
	char text[AV_ERROR_MAX_STRING_SIZE]{};
	av.av_strerror(error, text, sizeof(text));
	return QStringLiteral("%1: %2").arg(QLatin1StringView{ step }, QString::fromUtf8(text));
}

DecodedFrame failure(const LibavLibraries& av, const char* step, int error)
{
	return { .error = errorText(av, step, error) };
}

// A file opened, its streams' parameters read, and its best video stream found; closed on destruction
struct OpenedVideo
{
	const LibavLibraries& av;
	AVFormatContext* format;
	int streamIndex;
	const AVCodec* decoder; // the one FFmpeg prefers for the stream

	OpenedVideo(const LibavLibraries& libraries, AVFormatContext* context, int index, const AVCodec* codec) :
		av{ libraries }, format{ context }, streamIndex{ index }, decoder{ codec } {}
	OpenedVideo(OpenedVideo&& other) noexcept :
		av{ other.av }, format{ std::exchange(other.format, nullptr) }, streamIndex{ other.streamIndex }, decoder{ other.decoder } {}
	OpenedVideo& operator=(OpenedVideo&&) = delete;
	~OpenedVideo()
	{
		if (format)
			av.avformat_close_input(&format);
	}

	[[nodiscard]] AVStream& stream() const { return *format->streams[streamIndex]; }

	// Negative when unknown
	[[nodiscard]] double durationS() const
	{
		if (format->duration > 0)
			return static_cast<double>(format->duration) / AV_TIME_BASE;
		const AVStream& video = stream();
		return video.duration > 0 ? static_cast<double>(video.duration) * av_q2d(video.time_base) : -1;
	}
};

std::expected<OpenedVideo, QString> openVideo(const LibavLibraries& av, const QString& path)
{
	// FFmpeg's file protocol takes UTF-8 on Windows and the native encoding elsewhere
#ifdef Q_OS_WIN
	const QByteArray encodedPath = path.toUtf8();
#else
	const QByteArray encodedPath = QFile::encodeName(path);
#endif
	AVFormatContext* format = nullptr;
	if (const int error = av.avformat_open_input(&format, encodedPath.constData(), nullptr, nullptr); error < 0)
		return std::unexpected{ errorText(av, "open", error) };
	auto closeOnFailure = qScopeGuard([&] { av.avformat_close_input(&format); });

	if (const int error = av.avformat_find_stream_info(format, nullptr); error < 0)
		return std::unexpected{ errorText(av, "stream info", error) };
	const AVCodec* decoder = nullptr;
	const int streamIndex = av.av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
	if (streamIndex < 0)
		return std::unexpected{ errorText(av, "video stream", streamIndex) };

	closeOnFailure.dismiss();
	return OpenedVideo{ av, format, streamIndex, decoder };
}

// The picture's size on screen: coded size, stretched by the sample aspect, then turned upright
QSize uprightDisplaySize(QSize coded, AVRational sampleAspect, int rotation)
{
	QSize display = coded;
	if (sampleAspect.num > 0 && sampleAspect.den > 0)
		display.setWidth(static_cast<int>(std::lround(static_cast<double>(coded.width()) * sampleAspect.num / sampleAspect.den)));
	return rotation % 180 != 0 ? display.transposed() : display;
}

// Degrees clockwise, a multiple of 90
int clockwiseRotation(const LibavLibraries& av, const AVCodecParameters& parameters)
{
	const AVPacketSideData* matrix = av.av_packet_side_data_get(parameters.coded_side_data, parameters.nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
	if (!matrix || matrix->size < 9 * sizeof(int32_t))
		return 0;
	// Counterclockwise, NaN for a matrix that is not a rotation
	const double counterclockwise = av.av_display_rotation_get(reinterpret_cast<const int32_t*>(matrix->data));
	if (std::isnan(counterclockwise))
		return 0;
	const int quarterTurns = static_cast<int>(std::lround(-counterclockwise / 90.0));
	return ((quarterTurns % 4) + 4) % 4 * 90;
}

// The frame converted to RGB and scaled in one swscale pass from the decoder's format, then turned upright
QImage toUprightImage(const LibavLibraries& av, const AVFrame& frame, AVRational sampleAspect, int rotation, QSize box)
{
	const bool sideways = rotation % 180 != 0;
	QSize upright = uprightDisplaySize({ frame.width, frame.height }, sampleAspect, rotation);
	if (upright.width() > box.width() || upright.height() > box.height())
		upright = upright.scaled(box, Qt::KeepAspectRatio).expandedTo({ 1, 1 });
	const QSize scaled = sideways ? upright.transposed() : upright;

	SwsContext* scaler = av.sws_getContext(frame.width, frame.height, static_cast<AVPixelFormat>(frame.format), scaled.width(), scaled.height(),
		AV_PIX_FMT_RGB32, SWS_AREA, nullptr, nullptr, nullptr);
	if (!scaler)
		return {};
	const auto freeScaler = qScopeGuard([&] { av.sws_freeContext(scaler); });

	// swscale assumes BT.601 unless told; untagged video at 720 lines and up is HD, BT.709 by convention
	const int colorSpace = frame.colorspace != AVCOL_SPC_UNSPECIFIED ? frame.colorspace : frame.height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
	const int fullRangeSource = frame.color_range == AVCOL_RANGE_JPEG ? 1 : 0;
	const int* coefficients = av.sws_getCoefficients(colorSpace);
	av.sws_setColorspaceDetails(scaler, coefficients, fullRangeSource, coefficients, 1, 0, 1 << 16, 1 << 16);

	QImage image{ scaled, QImage::Format_RGB32 };
	uint8_t* const destination[4]{ image.bits() };
	const int destinationStride[4]{ static_cast<int>(image.bytesPerLine()) };
	av.sws_scale(scaler, frame.data, frame.linesize, 0, frame.height, destination, destinationStride);
	return rotation == 0 ? image : image.transformed(QTransform{}.rotate(rotation));
}

} // namespace

QString unavailableReason()
{
	return loadLibavLibraries().unavailableReason;
}

QString ffmpegVersion()
{
	const LibavLibraries& av = loadLibavLibraries();
	return av.unavailableReason.isEmpty() ? QString::fromLatin1(av.av_version_info()) : QString{};
}

std::expected<VideoProperties, QString> readVideoProperties(const QString& path)
{
	const LibavLibraries& av = loadLibavLibraries();
	if (!av.unavailableReason.isEmpty())
		return std::unexpected{ av.unavailableReason };
	auto video = openVideo(av, path);
	if (!video)
		return std::unexpected{ video.error() };

	AVStream& stream = video->stream();
	const AVCodecParameters& parameters = *stream.codecpar;
	VideoProperties properties;
	properties.codec = QString::fromLatin1(av.avcodec_get_name(parameters.codec_id));
	if (const AVPixFmtDescriptor* pixelFormat = av.av_pix_fmt_desc_get(static_cast<AVPixelFormat>(parameters.format)))
		properties.bitDepth = pixelFormat->comp[0].depth;
	properties.rotation = clockwiseRotation(av, parameters);
	properties.displaySize = uprightDisplaySize({ parameters.width, parameters.height }, av.av_guess_sample_aspect_ratio(video->format, &stream, nullptr),
		properties.rotation);
	properties.interlaced = parameters.field_order != AV_FIELD_UNKNOWN && parameters.field_order != AV_FIELD_PROGRESSIVE;
	properties.durationS = video->durationS();
	properties.containerFormat = QString::fromLatin1(video->format->iformat->name);
	return properties;
}

namespace {

// attemptedDecoder: set once the decoder is known, then extended with the device attached to it
DecodedFrame decodeOpenedVideo(const LibavLibraries& av, const OpenedVideo& video, FramePosition position, double durationFraction, QSize box,
	Decoding decoding, QString& attemptedDecoder)
{
	AVFormatContext* const format = video.format;
	const int streamIndex = video.streamIndex;
	const AVCodec* const decoder = video.decoder;
	attemptedDecoder = QString::fromLatin1(decoder->name);
	AVStream& stream = video.stream();
	// The demuxer still reads an interleaved file's other streams, but makes no packets of them
	for (unsigned i = 0; i < format->nb_streams; ++i)
	{
		if (static_cast<int>(i) != streamIndex)
			format->streams[i]->discard = AVDISCARD_ALL;
	}

	AVCodecContext* codec = av.avcodec_alloc_context3(decoder);
	if (!codec)
		return failure(av, "decoder", AVERROR(ENOMEM));
	const auto freeCodec = qScopeGuard([&] { av.avcodec_free_context(&codec); });
	if (const int error = av.avcodec_parameters_to_context(codec, stream.codecpar); error < 0)
		return failure(av, "decoder parameters", error);
	codec->pkt_timebase = stream.time_base;
	// Slice threads only: frame threading holds each frame back until a frame per thread has been queued, a delay that one frame pays in full.
	// Measured: a first or keyframe grab is as fast as through Qt's decoder, which allows frame threads (docs/video-thumbnail-performance.md).
	codec->thread_count = 0;
	codec->thread_type = FF_THREAD_SLICE;
	// H.264 always decodes in software: after a seek into an MPEG-TS (AVCHD) it gets frames missing their references, and D3D11VA can crash on them.
	const bool useHardware = decoding == Decoding::HardwareFirst && decoder->id != AV_CODEC_ID_H264;
	const AVHWDeviceType deviceType = useHardware ? attachHardwareDevice(av, *decoder, *codec) : AV_HWDEVICE_TYPE_NONE;
	if (deviceType != AV_HWDEVICE_TYPE_NONE)
		attemptedDecoder += QStringLiteral(" + ") + QString::fromLatin1(av.av_hwdevice_get_type_name(deviceType));
	if (const int error = av.avcodec_open2(codec, decoder, nullptr); error < 0)
		return failure(av, "decoder open", error);

	const int64_t streamStart = stream.start_time != AV_NOPTS_VALUE ? stream.start_time : 0;
	const double secondsPerTick = av_q2d(stream.time_base);
	int64_t target = streamStart;
	if (position != FramePosition::First)
	{
		const double durationS = video.durationS();
		if (durationS < 0)
			return { .failure = DecodeFailure::NoDuration, .error = QStringLiteral("no duration") };
		target += std::llround(durationS * durationFraction / secondsPerTick);
		if (const int error = av.av_seek_frame(format, streamIndex, target, AVSEEK_FLAG_BACKWARD); error < 0)
			return failure(av, "seek", error);
	}

	AVPacket* packet = av.av_packet_alloc();
	AVFrame* frame = av.av_frame_alloc();
	AVFrame* downloaded = nullptr; // a hardware frame's pixels, copied from the device
	const auto freeFrames = qScopeGuard([&] {
		av.av_packet_free(&packet);
		av.av_frame_free(&frame);
		av.av_frame_free(&downloaded);
	});
	if (!packet || !frame)
		return failure(av, "allocation", AVERROR(ENOMEM));

	// The decoder starts at a keyframe packet: a seek without an index (MPEG-TS) or a cut recording can start between keyframes.
	// Not for H.264: its parser flags only IDR and recovery-point pictures, not the I-frames between them (AVCHD).
	bool awaitingKeyframe = decoder->id != AV_CODEC_ID_H264;
	bool draining = false;
	int lastRejection = 0;
	static constexpr int MaxDamagedPacketsInARow = 500;
	int damagedPacketsInARow = 0;
	// A rejected packet is skipped, at most MaxDamagedPacketsInARow in a row: one damaged packet need not end the video.
	// Damage has no common error code: INVALIDDATA in H.264 and HEVC, -1 in VC-1 and H.263. Only frame-level errors are returned: damaged slices are concealed.
	// ENOSYS, PATCHWELCOME and ENOMEM end the decode at once: the decoder cannot decode the stream (AV1 without a hardware device rejects every packet).
	// Either call returns rejections: avcodec_receive_frame decodes the rest of a packet the decoder splits (a VP9 superframe) after avcodec_send_packet failed on its first part.
	const auto rejectionEndsDecode = [&](int error) {
		lastRejection = error;
		return error == AVERROR(ENOSYS) || error == AVERROR_PATCHWELCOME || error == AVERROR(ENOMEM) || ++damagedPacketsInARow > MaxDamagedPacketsInARow;
	};
	for (;;)
	{
		const int received = av.avcodec_receive_frame(codec, frame);
		if (received == 0)
		{
			const int64_t start = frame->best_effort_timestamp;
			// The frame showing at the target ends past it; one without a timestamp cannot be placed and is taken
			const bool reachesTarget = start == AV_NOPTS_VALUE || start + std::max<int64_t>(frame->duration, 1) > target;
			if (position != FramePosition::Exact || reachesTarget)
				break;
			continue;
		}
		if (received != AVERROR_EOF && received != AVERROR(EAGAIN))
		{
			if (rejectionEndsDecode(received))
				return failure(av, "the decoder rejected a packet", received);
			continue;
		}
		if (received == AVERROR_EOF || draining)
			return lastRejection < 0 ? failure(av, "no frame, the decoder rejected the packets", lastRejection) : DecodedFrame{ .error = QStringLiteral("no frame") };

		// The decoder needs input
		const int read = av.av_read_frame(format, packet);
		if (read == AVERROR_EOF)
		{
			if (awaitingKeyframe)
				return { .error = QStringLiteral("no keyframe") };
			draining = true;
			av.avcodec_send_packet(codec, nullptr);
			continue;
		}
		if (read < 0)
			return failure(av, "read", read);
		if (packet->stream_index == streamIndex)
		{
			awaitingKeyframe = awaitingKeyframe && !(packet->flags & AV_PKT_FLAG_KEY);
			if (!awaitingKeyframe)
			{
				const int sent = av.avcodec_send_packet(codec, packet);
				if (sent >= 0)
					damagedPacketsInARow = 0;
				else if (rejectionEndsDecode(sent))
					return failure(av, "the decoder rejected a packet", sent);
			}
		}
		av.av_packet_unref(packet);
	}

	// A device that cannot decode the stream leaves the frame in software
	const bool hardwareFrame = frame->hw_frames_ctx != nullptr;
	if (hardwareFrame)
	{
		downloaded = av.av_frame_alloc();
		if (!downloaded)
			return failure(av, "allocation", AVERROR(ENOMEM));
		if (const int error = av.av_hwframe_transfer_data(downloaded, frame, 0); error < 0)
			return failure(av, "copy from the device", error);
		// The color space and range the conversion reads
		av.av_frame_copy_props(downloaded, frame);
	}
	const AVFrame& pixels = hardwareFrame ? *downloaded : *frame;

	// The container's aspect first: a Matroska or MP4 header can override the codec's
	const AVRational sampleAspect = av.av_guess_sample_aspect_ratio(format, &stream, frame);
	DecodedFrame decoded{ .image = toUprightImage(av, pixels, sampleAspect, clockwiseRotation(av, *stream.codecpar), box) };
	decoded.decoder = QString::fromLatin1(decoder->name);
	if (hardwareFrame)
		decoded.decoder += QStringLiteral(" + ") + QString::fromLatin1(av.av_hwdevice_get_type_name(deviceType));
	if (frame->best_effort_timestamp != AV_NOPTS_VALUE)
		decoded.timeS = static_cast<double>(frame->best_effort_timestamp - streamStart) * secondsPerTick;
	if (decoded.image.isNull())
		decoded.error = QStringLiteral("no converter for pixel format %1").arg(pixels.format);
	return decoded;
}

} // namespace

DecodedFrame decodeFrame(const QString& path, FramePosition position, double durationFraction, QSize box, Decoding decoding)
{
	const LibavLibraries& av = loadLibavLibraries();
	if (!av.unavailableReason.isEmpty())
		return { .failure = DecodeFailure::Unavailable, .error = av.unavailableReason };
	auto video = openVideo(av, path);
	if (!video)
		return { .failure = DecodeFailure::Other, .error = video.error() };

	QString attemptedDecoder;
	DecodedFrame decoded = decodeOpenedVideo(av, *video, position, durationFraction, box, decoding, attemptedDecoder);
	if (!decoded.error.isEmpty())
	{
		decoded.decoder = std::move(attemptedDecoder);
		// decodeOpenedVideo types only the failures a caller handles
		if (decoded.failure == DecodeFailure::None)
			decoded.failure = DecodeFailure::Other;
	}
	return decoded;
}

} // namespace VideoDecoding
