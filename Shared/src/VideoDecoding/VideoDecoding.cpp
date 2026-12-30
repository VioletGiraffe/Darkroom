#include "VideoDecoding.h"
#include "LibavLibraries.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QDateTime>
#include <QDebug>
#include <QFile>
#include <QScopeGuard>
#include <QStringList>
#include <QTransform>
RESTORE_COMPILER_WARNINGS

#include "assert/advanced_assert.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cmath>
#include <compare>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#ifdef Q_OS_LINUX
#include <dlfcn.h>
#endif

namespace VideoDecoding {

namespace {

// In order of preference. Not Vulkan: Qt's player stalled on AV1 with the Raspberry Pi 4's Vulkan device, which has no video decoding.
// Not D3D11VA: slower than DXVA2 on the UHD 630, HD 3000 and GT 640M; it crashed on an AVCHD file after a seek, and returned garbled H.264 frames
// on the HD 3000 without an error (docs/video-frame-extraction-performance.md, docs/video-thumbnail-performance.md).
constexpr AVHWDeviceType PlatformDeviceTypes[]{
#if defined(Q_OS_WIN)
	AV_HWDEVICE_TYPE_DXVA2,
#elif defined(Q_OS_MACOS)
	AV_HWDEVICE_TYPE_VIDEOTOOLBOX,
#else
	AV_HWDEVICE_TYPE_VAAPI, AV_HWDEVICE_TYPE_CUDA,
#endif
};

// overrideHardwareDevice's choice; none by default.
// The decoding threads read it without a lock: overrideHardwareDevice's precondition is that no decode has started.
struct DeviceOverride
{
	AVHWDeviceType type = AV_HWDEVICE_TYPE_NONE;
	QByteArray device; // empty: the type's default
};

DeviceOverride& deviceOverride()
{
	static DeviceOverride instance;
	return instance;
}

// Set once the device types were read or overridden: overrideHardwareDevice comes too late from then on
std::atomic<bool> hardwareDeviceTypesFixed = false;

std::span<const AVHWDeviceType> hardwareDeviceTypes()
{
	hardwareDeviceTypesFixed = true;
	const DeviceOverride& chosen = deviceOverride();
	return chosen.type != AV_HWDEVICE_TYPE_NONE ? std::span<const AVHWDeviceType>{ &chosen.type, 1 } : std::span<const AVHWDeviceType>{ PlatformDeviceTypes };
}

QString errorText(const LibavLibraries& av, const char* step, int error)
{
	char text[AV_ERROR_MAX_STRING_SIZE]{};
	av.av_strerror(error, text, sizeof(text));
	return QStringLiteral("%1: %2").arg(QLatin1StringView{ step }, QString::fromUtf8(text));
}

// The GPU or driver a device decodes on, for the log; empty when unknown
QString deviceAdapterName(const AVBufferRef& device)
{
	const auto& context = *reinterpret_cast<const AVHWDeviceContext*>(device.data);
#if defined(Q_OS_WIN)
	if (context.type != AV_HWDEVICE_TYPE_DXVA2)
		return {};
	IDirect3DDeviceManager9* const manager = static_cast<const AVDXVA2DeviceContext*>(context.hwctx)->devmgr;
	HANDLE handle = nullptr;
	if (FAILED(manager->OpenDeviceHandle(&handle)))
		return {};
	const auto closeHandle = qScopeGuard([&] { manager->CloseDeviceHandle(handle); });
	IDirect3DDevice9* direct3dDevice = nullptr;
	if (FAILED(manager->LockDevice(handle, &direct3dDevice, TRUE)))
		return {};
	const auto unlockDevice = qScopeGuard([&] {
		direct3dDevice->Release();
		manager->UnlockDevice(handle, FALSE);
	});
	D3DDEVICE_CREATION_PARAMETERS creation{};
	IDirect3D9* direct3d = nullptr;
	if (FAILED(direct3dDevice->GetCreationParameters(&creation)) || FAILED(direct3dDevice->GetDirect3D(&direct3d)))
		return {};
	const auto releaseDirect3d = qScopeGuard([&] { direct3d->Release(); });
	D3DADAPTER_IDENTIFIER9 identifier{};
	if (FAILED(direct3d->GetAdapterIdentifier(creation.AdapterOrdinal, 0, &identifier)))
		return {};
	return QString::fromLocal8Bit(identifier.Description);
#elif defined(Q_OS_LINUX)
	if (context.type != AV_HWDEVICE_TYPE_VAAPI)
		return {};
	// Only the libva already in the process, which Qt's FFmpeg links: Darkroom does not link it
	void* const libva = dlopen("libva.so.2", RTLD_NOW | RTLD_NOLOAD);
	if (!libva)
		return {};
	const auto closeLibva = qScopeGuard([&] { dlclose(libva); });
	const auto queryVendor = reinterpret_cast<decltype(&vaQueryVendorString)>(dlsym(libva, "vaQueryVendorString"));
	const char* const vendor = queryVendor ? queryVendor(static_cast<const AVVAAPIDeviceContext*>(context.hwctx)->display) : nullptr;
	return vendor ? QString::fromUtf8(vendor) : QString{};
#else
	(void)context;
	return {};
#endif
}

// One device per type for the process, never released: creating one took about 100 ms in ffmpeg's process on an i5-12600KF.
// Null when the creation failed, which is not retried.
// Every decoder of the type shares it: 6 concurrent decoders on one DXVA2 device ran without a failure on four GPUs.
// The creation is logged, once per type and process.
AVBufferRef* hardwareDevice(const LibavLibraries& av, AVHWDeviceType type)
{
	static std::mutex mutex;
	static std::map<AVHWDeviceType, AVBufferRef*> devices;
	const std::scoped_lock lock{ mutex };
	const auto [device, created] = devices.try_emplace(type, nullptr);
	if (created)
	{
		const char* const typeName = av.av_hwdevice_get_type_name(type);
		const DeviceOverride& chosen = deviceOverride();
		const char* const deviceName = chosen.type == type && !chosen.device.isEmpty() ? chosen.device.constData() : nullptr;
		if (const int error = av.av_hwdevice_ctx_create(&device->second, type, deviceName, nullptr, 0); error < 0)
		{
			device->second = nullptr;
			qInfo().noquote() << "Hardware video decoding:" << typeName << errorText(av, "device creation failed", error);
		}
		else if (const QString adapter = deviceAdapterName(*device->second); !adapter.isEmpty())
			qInfo().noquote() << "Hardware video decoding:" << typeName << "device created on" << adapter;
		else
			qInfo().noquote() << "Hardware video decoding:" << typeName << "device created";
	}
	return device->second;
}

// A kind of stream a device refused. Coarse on purpose: one refused stream larger than 1920x1088 stands for every larger one of its kind.
struct RefusalKey
{
	AVHWDeviceType deviceType;
	AVCodecID codec;
	int profile;
	int pixelFormat;
	bool fitsFullHd; // as coded, not turned upright: a device can take 1920x1080 and refuse 1080x1920

	auto operator<=>(const RefusalKey&) const = default;
};

// From the decoder's values when it calls get_format: openVideo can leave the stream's profile and pixel format unknown
RefusalKey refusalKey(const AVCodecContext& codec, AVHWDeviceType deviceType)
{
	return { .deviceType = deviceType, .codec = codec.codec_id, .profile = codec.profile, .pixelFormat = codec.sw_pix_fmt,
		.fitsFullHd = codec.width <= 1920 && codec.height <= 1088 };
}

// The kinds of stream refused in this process: a device does not decode a kind it refused again
struct Refusals
{
	std::mutex mutex;
	std::set<RefusalKey> keys;
};

Refusals& refusals()
{
	static Refusals instance;
	return instance;
}

bool isRefused(const RefusalKey& key)
{
	Refusals& known = refusals();
	const std::scoped_lock lock{ known.mutex };
	return known.keys.contains(key);
}

// A new kind is logged: once per kind and process
void rememberRefusal(const LibavLibraries& av, const RefusalKey& key)
{
	Refusals& known = refusals();
	{
		const std::scoped_lock lock{ known.mutex };
		if (!known.keys.insert(key).second)
			return;
	}
	const char* const profile = av.avcodec_profile_name(key.codec, key.profile);
	const AVPixFmtDescriptor* const pixelFormat = av.av_pix_fmt_desc_get(static_cast<AVPixelFormat>(key.pixelFormat));
	qInfo().noquote() << "Hardware video decoding:" << av.av_hwdevice_get_type_name(key.deviceType) << "refused" << av.avcodec_get_name(key.codec)
		<< "-" << (profile ? QString::fromLatin1(profile) : QStringLiteral("profile %1").arg(key.profile)) << "-"
		<< (pixelFormat ? QString::fromLatin1(pixelFormat->name) : QStringLiteral("pixel format %1").arg(key.pixelFormat)) << "-"
		<< (key.fitsFullHd ? "up to 1920x1088" : "larger than 1920x1088") << "- not tried again for this kind of stream";
}

// A hardware decoder's device and the format it delivers; AVCodecContext::opaque points to it
struct HardwareRequest
{
	AVHWDeviceType deviceType = AV_HWDEVICE_TYPE_NONE;
	AVPixelFormat format = AV_PIX_FMT_NONE;
	RefusalKey key{}; // the stream's kind, from get_format; not written once refused is set, so that the caller's thread can read it then
	std::atomic<bool> refused = false; // set on a decoder thread under frame threading
};

// AVCodecContext::get_format: the requested hardware format, unless the device refused this kind of stream before.
// FFmpeg offers the formats again without it after the device fails to set up for the stream.
// A refusal fails the attempt, so that the next decoder is tried.
AVPixelFormat chooseDecoderFormat(AVCodecContext* codec, const AVPixelFormat* offered)
{
	HardwareRequest& request = *static_cast<HardwareRequest*>(codec->opaque);
	if (request.refused)
		return AV_PIX_FMT_NONE;
	request.key = refusalKey(*codec, request.deviceType);
	for (const AVPixelFormat* format = offered; *format != AV_PIX_FMT_NONE; ++format)
	{
		if (*format == request.format && !isRefused(request.key))
			return *format;
	}
	request.refused = true;
	return AV_PIX_FMT_NONE;
}

// FFmpeg's decoders for the codec in its order of preference, experimental ones last
std::vector<const AVCodec*> decodersFor(const LibavLibraries& av, AVCodecID id)
{
	std::vector<const AVCodec*> decoders, experimental;
	void* iteration = nullptr;
	while (const AVCodec* codec = av.av_codec_iterate(&iteration))
	{
		if (codec->id == id && av.av_codec_is_decoder(codec))
			((codec->capabilities & AV_CODEC_CAP_EXPERIMENTAL) ? experimental : decoders).push_back(codec);
	}
	decoders.insert(decoders.end(), experimental.begin(), experimental.end());
	return decoders;
}

// A decoder, and the device it decodes on: none for software
struct DecoderChoice
{
	const AVCodec* decoder = nullptr;
	AVHWDeviceType deviceType = AV_HWDEVICE_TYPE_NONE;
	AVPixelFormat hardwareFormat = AV_PIX_FMT_NONE;
};

// Neither a wrapper of a platform's decoder nor FFmpeg's own AV1 decoder, which decodes only through a hardware device
bool decodesInSoftware(const AVCodec& decoder)
{
	return !(decoder.capabilities & AV_CODEC_CAP_HARDWARE) && std::string_view{ decoder.name } != "av1";
}

// Software decoders tried before the rest, in this order; the rest follow in FFmpeg's.
// libdav1d: faster at AV1 than libaom-av1 by reputation; not measured here.
constexpr std::string_view PreferredSoftwareDecoders[]{ "libdav1d" };

// The pixel format the decoder delivers from a device of the type; AV_PIX_FMT_NONE when it takes no such device
AVPixelFormat hardwareFormat(const LibavLibraries& av, const AVCodec& decoder, AVHWDeviceType type)
{
	for (int i = 0; const AVCodecHWConfig* config = av.avcodec_get_hw_config(&decoder, i); ++i)
	{
		if (config->device_type == type && (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
			return config->pix_fmt;
	}
	return AV_PIX_FMT_NONE;
}

// Per hardware device type in order: the first decoder that takes the type. chooseDecoderFormat declines a kind of stream the type refused before.
// Only the first type's device is created here, and the type skipped when that fails: a later one is created once its decoder is tried.
std::vector<DecoderChoice> hardwareDecoders(const LibavLibraries& av, const std::vector<const AVCodec*>& decoders)
{
	std::vector<DecoderChoice> choices;
	for (const AVHWDeviceType type : hardwareDeviceTypes())
	{
		for (const AVCodec* decoder : decoders)
		{
			const AVPixelFormat format = hardwareFormat(av, *decoder, type);
			if (format == AV_PIX_FMT_NONE)
				continue;
			if (!choices.empty() || hardwareDevice(av, type))
				choices.push_back({ .decoder = decoder, .deviceType = type, .hardwareFormat = format });
			break;
		}
	}
	return choices;
}

// The decoders of kind for the codec, in the order to try. Software: every decoder that decodes in software, the preferred ones first.
std::vector<DecoderChoice> decodersOfKind(const LibavLibraries& av, const std::vector<const AVCodec*>& decoders, DecoderKind kind)
{
	if (kind == DecoderKind::Hardware)
		return hardwareDecoders(av, decoders);

	std::vector<const AVCodec*> software;
	std::ranges::copy_if(decoders, std::back_inserter(software), [](const AVCodec* decoder) { return decodesInSoftware(*decoder); });
	// A decoder not in the list ranks past its end; the stable sort keeps FFmpeg's order among equal ranks
	const auto preferenceRank = [](const AVCodec* decoder) {
		return std::ranges::distance(std::ranges::begin(PreferredSoftwareDecoders), std::ranges::find(PreferredSoftwareDecoders, std::string_view{ decoder->name }));
	};
	std::ranges::stable_sort(software, {}, preferenceRank);
	std::vector<DecoderChoice> choices;
	for (const AVCodec* decoder : software)
		choices.push_back({ .decoder = decoder });
	return choices;
}

bool softwareDecodes(const std::vector<const AVCodec*>& decoders)
{
	return std::ranges::any_of(decoders, [](const AVCodec* decoder) { return decodesInSoftware(*decoder); });
}

DecodedFrame failure(const LibavLibraries& av, const char* step, int error)
{
	return { .error = errorText(av, step, error) };
}

bool cancelled(const std::function<bool()>& isCancelled)
{
	return isCancelled && isCancelled();
}

DecodedFrame cancelledFrame()
{
	return { .failure = DecodeFailure::Cancelled, .error = QStringLiteral("cancelled") };
}

// What decoding a video stream's frames needs besides its packets
struct StreamDescription
{
	const AVCodecParameters* parameters = nullptr; // valid while its owner lives
	AVRational timeBase{ 0, 1 };
	int64_t startTicks = 0;           // see OpenedVideo::startTicks; as at the open, before any packet was read
	double durationS = -1;            // negative when unknown
	AVRational sampleAspect{ 0, 1 }; // the container's: 0/1 when it sets none
};

// The container's sample aspect when it sets a valid one, else the frame's: av_guess_sample_aspect_ratio's documented rule
AVRational displaySampleAspect(const StreamDescription& stream, const AVFrame& frame)
{
	return stream.sampleAspect.num > 0 && stream.sampleAspect.den > 0 ? stream.sampleAspect : frame.sample_aspect_ratio;
}

// avformat_find_stream_info reads and decodes packets for what the header leaves out: 9-46 ms for an H.264 MP4 on an i5-12600KF.
// SkippedWhenHeaderSuffices skips it for a demuxer in HeaderSufficingDemuxers whose header gives the video stream's size and the duration:
//   - routeFor's other inputs come from the codec's parser (fillRouteParameters); a read that leaves one unknown reads the file again with it
//   - the decoder reads the rest from the stream
//   - the container's start comes from the first packets (OpenedVideo::readContainerStart), else from the video stream
// Times in seconds always read it: they count from the container's start, which only it computes for every demuxer.
// A fragmented MP4 whose moov holds no samples leaves the start time unset or 0: its frame times then count from 0, not from its first frame.
// That offset is accepted: 33 ms, 2 frames, in the 60 fps sample (docs/video-thumbnail-performance.md).
enum class StreamInfo { Read, SkippedWhenHeaderSuffices };

// FFmpeg's names of the demuxers whose header may give the video stream's size and the duration
constexpr std::string_view HeaderSufficingDemuxers[]{ "mov,mp4,m4a,3gp,3g2,mj2", "matroska,webm", "asf", "avi" };

// Stops readContainerStart in a file whose video stream starts late
constexpr int MaxPacketsBeforeVideo = 256;

// A file opened, its best video stream found, and its streams' parameters read past the header unless openVideo skipped it; closed on destruction
struct OpenedVideo
{
	const LibavLibraries& av;
	AVFormatContext* format;
	int streamIndex;
	// openVideo's argument: a reopening must pass it again to count times from the same start
	StreamInfo streamInfo;
	bool streamInfoSkipped = false;
	int64_t packetsStart = AV_NOPTS_VALUE; // see readContainerStart; in AV_TIME_BASE units

	OpenedVideo(const LibavLibraries& libraries, AVFormatContext* context, int index, StreamInfo info) :
		av{ libraries }, format{ context }, streamIndex{ index }, streamInfo{ info } {}
	OpenedVideo(OpenedVideo&& other) noexcept :
		av{ other.av }, format{ std::exchange(other.format, nullptr) }, streamIndex{ other.streamIndex }, streamInfo{ other.streamInfo },
		streamInfoSkipped{ other.streamInfoSkipped }, packetsStart{ other.packetsStart } {}
	OpenedVideo& operator=(OpenedVideo&&) = delete;
	~OpenedVideo()
	{
		if (format)
			av.avformat_close_input(&format);
	}

	[[nodiscard]] AVStream& stream() const { return *format->streams[streamIndex]; }

	// The start of the video, in the video stream's ticks: the container's start, which QMediaPlayer's positions count from, else the stream's
	[[nodiscard]] int64_t startTicks() const
	{
		const AVStream& video = stream();
		const int64_t containerStart = format->start_time != AV_NOPTS_VALUE ? format->start_time : packetsStart;
		if (containerStart != AV_NOPTS_VALUE)
			return std::llround(static_cast<double>(containerStart) / AV_TIME_BASE / av_q2d(video.time_base));
		return video.start_time != AV_NOPTS_VALUE ? video.start_time : 0;
	}

	// Without the stream info and the header's start: the container's start as avformat_find_stream_info computes it, from the earliest times among
	// the packets up to the video stream's first.
	// Only called before a seek: the demuxer moves past those packets.
	void readContainerStart()
	{
		if (format->start_time != AV_NOPTS_VALUE || stream().start_time != AV_NOPTS_VALUE)
			return;
		AVPacket* packet = av.av_packet_alloc();
		if (!packet)
			return;
		const auto freePacket = qScopeGuard([&] { av.av_packet_free(&packet); });
		int64_t mediaStart = AV_NOPTS_VALUE, textStart = AV_NOPTS_VALUE; // in AV_TIME_BASE units
		for (int i = 0; i < MaxPacketsBeforeVideo && av.av_read_frame(format, packet) >= 0; ++i)
		{
			const bool videoPacket = packet->stream_index == streamIndex;
			const AVStream& packetStream = *format->streams[packet->stream_index];
			if (const int64_t time = packet->pts != AV_NOPTS_VALUE ? packet->pts : packet->dts; time != AV_NOPTS_VALUE)
			{
				const AVCodecParameters& packetParameters = *packetStream.codecpar;
				const AVMediaType type = packetParameters.codec_type;
				int64_t& earliest = type == AVMEDIA_TYPE_SUBTITLE || type == AVMEDIA_TYPE_DATA ? textStart : mediaStart;
				double timeS = static_cast<double>(time) * av_q2d(packetStream.time_base);
				// avformat_find_stream_info starts an audio stream after the samples the demuxer skips: Matroska's are the encoder delay
				if (type == AVMEDIA_TYPE_AUDIO && packetParameters.sample_rate > 0)
					timeS += static_cast<double>(packetParameters.initial_padding) / packetParameters.sample_rate;
				const int64_t start = std::llround(timeS * AV_TIME_BASE);
				earliest = earliest == AV_NOPTS_VALUE ? start : std::min(earliest, start);
			}
			av.av_packet_unref(packet);
			if (videoPacket)
				break;
		}
		// avformat_find_stream_info's rule: a subtitle or data stream sets the start only when no other stream does, or when it starts under 1 s earlier
		const bool textCounts = textStart != AV_NOPTS_VALUE && (mediaStart == AV_NOPTS_VALUE || (textStart < mediaStart && mediaStart - textStart < AV_TIME_BASE));
		packetsStart = textCounts ? textStart : mediaStart;
	}

	// The container's, which QMediaPlayer's duration is; negative when unknown.
	// Without the stream info, it comes from the streams as avformat_find_stream_info computes it: the longest audio or video stream, or the span
	// from their earliest start to their latest end when that is longer.
	[[nodiscard]] double durationS() const
	{
		if (format->duration > 0)
			return static_cast<double>(format->duration) / AV_TIME_BASE;
		double longestS = -1;
		std::optional<double> earliestStartS, latestEndS;
		for (unsigned i = 0; i < format->nb_streams; ++i)
		{
			const AVStream& media = *format->streams[i];
			const AVMediaType type = media.codecpar->codec_type;
			if ((type != AVMEDIA_TYPE_VIDEO && type != AVMEDIA_TYPE_AUDIO) || media.time_base.den <= 0)
				continue;
			const double secondsPerTick = av_q2d(media.time_base);
			const double mediaS = media.duration > 0 ? static_cast<double>(media.duration) * secondsPerTick : -1;
			longestS = std::max(longestS, mediaS);
			if (media.start_time == AV_NOPTS_VALUE)
				continue;
			const double startS = static_cast<double>(media.start_time) * secondsPerTick;
			earliestStartS = std::min(earliestStartS.value_or(startS), startS);
			if (mediaS > 0)
				latestEndS = std::max(latestEndS.value_or(startS + mediaS), startS + mediaS);
		}
		if (earliestStartS && latestEndS)
			longestS = std::max(longestS, *latestEndS - *earliestStartS);
		return longestS;
	}

	// Valid while this lives
	[[nodiscard]] StreamDescription description() const
	{
		const AVStream& video = stream();
		return { .parameters = video.codecpar, .timeBase = video.time_base, .startTicks = startTicks(), .durationS = durationS(),
			.sampleAspect = video.sample_aspect_ratio };
	}
};

std::expected<OpenedVideo, QString> openVideo(const LibavLibraries& av, const QString& path, StreamInfo streamInfo)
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
	OpenedVideo video{ av, format, -1, streamInfo }; // closes the file on every return

	// Given somewhere to put the decoder, FFmpeg skips streams that no decoder decodes
	const AVCodec* decoder = nullptr;
	video.streamIndex = av.av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
	video.streamInfoSkipped = streamInfo == StreamInfo::SkippedWhenHeaderSuffices && video.streamIndex >= 0
		&& std::ranges::contains(HeaderSufficingDemuxers, std::string_view{ format->iformat->name })
		&& video.stream().codecpar->width > 0 && video.stream().codecpar->height > 0 && video.durationS() > 0;
	if (!video.streamInfoSkipped)
	{
		if (const int error = av.avformat_find_stream_info(format, nullptr); error < 0)
			return std::unexpected{ errorText(av, "stream info", error) };
		video.streamIndex = av.av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
	}
	if (video.streamIndex < 0)
		return std::unexpected{ errorText(av, "video stream", video.streamIndex) };
	return video;
}

// The picture's size on screen: coded size, stretched by the sample aspect, then turned upright
QSize uprightDisplaySize(QSize coded, AVRational sampleAspect, int rotation)
{
	QSize display = coded;
	if (sampleAspect.num > 0 && sampleAspect.den > 0)
		display.setWidth(static_cast<int>(std::lround(static_cast<double>(coded.width()) * sampleAspect.num / sampleAspect.den)));
	return rotation % 180 != 0 ? display.transposed() : display;
}

// False when the field order is unknown
bool isInterlaced(const AVCodecParameters& parameters)
{
	return parameters.field_order != AV_FIELD_UNKNOWN && parameters.field_order != AV_FIELD_PROGRESSIVE;
}

// Negative for an unknown pixel format
int bitsPerSample(const LibavLibraries& av, int pixelFormat)
{
	const AVPixFmtDescriptor* description = av.av_pix_fmt_desc_get(static_cast<AVPixelFormat>(pixelFormat));
	return description ? description->comp[0].depth : -1;
}

TransferFunction transferFunction(AVColorTransferCharacteristic transfer)
{
	switch (transfer)
	{
	case AVCOL_TRC_UNSPECIFIED: return TransferFunction::Unknown;
	case AVCOL_TRC_SMPTE2084: return TransferFunction::Pq;
	case AVCOL_TRC_ARIB_STD_B67: return TransferFunction::Hlg;
	default: return TransferFunction::Sdr;
	}
}

// The value of the first of keys that the video's container or stream has; empty when none
QString tagValue(const OpenedVideo& video, std::initializer_list<const char*> keys)
{
	for (const char* key : keys)
	{
		for (const AVDictionary* tags : { video.format->metadata, video.stream().metadata })
		{
			if (const AVDictionaryEntry* tag = video.av.av_dict_get(tags, key, nullptr, 0); tag && *tag->value)
				return QString::fromUtf8(tag->value);
		}
	}
	return {};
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

// A converter of the frame to full-range RGB32 of size in one swscale pass, from the frame's format, matrix and range; null on failure
SwsContext* rgbConverter(const LibavLibraries& av, const AVFrame& frame, QSize size)
{
	SwsContext* converter = av.sws_getContext(frame.width, frame.height, static_cast<AVPixelFormat>(frame.format), size.width(), size.height(),
		AV_PIX_FMT_RGB32, SWS_AREA, nullptr, nullptr, nullptr);
	if (!converter)
		return nullptr;
	// swscale assumes BT.601 unless told; untagged video at 720 lines and up is HD, BT.709 by convention
	const int colorSpace = frame.colorspace != AVCOL_SPC_UNSPECIFIED ? frame.colorspace : frame.height >= 720 ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M;
	const int fullRangeSource = frame.color_range == AVCOL_RANGE_JPEG ? 1 : 0;
	const int* coefficients = av.sws_getCoefficients(colorSpace);
	av.sws_setColorspaceDetails(converter, coefficients, fullRangeSource, coefficients, 1, 0, 1 << 16, 1 << 16);
	return converter;
}

// The frame through converter, made by rgbConverter for size, turned upright; null on failure
QImage toUprightRgb(const LibavLibraries& av, SwsContext& converter, const AVFrame& frame, QSize size, int rotation)
{
	QImage image{ size, QImage::Format_RGB32 };
	if (image.isNull())
		return {};
	uint8_t* const destination[4]{ image.bits() };
	const int destinationStride[4]{ static_cast<int>(image.bytesPerLine()) };
	av.sws_scale(&converter, frame.data, frame.linesize, 0, frame.height, destination, destinationStride);
	return rotation == 0 ? image : image.transformed(QTransform{}.rotate(rotation));
}

// The frame converted to RGB and scaled in one swscale pass from the decoder's format, then turned upright; displaySize is uprightDisplaySize's
QImage toUprightImage(const LibavLibraries& av, const AVFrame& frame, QSize displaySize, int rotation, QSize box)
{
	const bool sideways = rotation % 180 != 0;
	QSize upright = displaySize;
	if (upright.width() > box.width() || upright.height() > box.height())
		upright = upright.scaled(box, Qt::KeepAspectRatio).expandedTo({ 1, 1 });
	const QSize scaled = sideways ? upright.transposed() : upright;

	SwsContext* converter = rgbConverter(av, frame, scaled);
	if (!converter)
		return {};
	const auto freeConverter = qScopeGuard([&] { av.sws_freeContext(converter); });
	return toUprightRgb(av, *converter, frame, scaled, rotation);
}

// Untagged video at 720 lines and up is HD, BT.709 by convention, as rgbConverter assumes
YuvMatrix yuvMatrix(const AVFrame& frame)
{
	switch (frame.colorspace)
	{
	case AVCOL_SPC_BT709: return YuvMatrix::Bt709;
	case AVCOL_SPC_BT2020_NCL:
	case AVCOL_SPC_BT2020_CL: return YuvMatrix::Bt2020;
	case AVCOL_SPC_UNSPECIFIED: return frame.height >= 720 ? YuvMatrix::Bt709 : YuvMatrix::Bt601;
	default: return YuvMatrix::Bt601;
	}
}

} // namespace

UnscaledFrame::UnscaledFrame(UnscaledFrame&& other) noexcept :
	_frame{ std::exchange(other._frame, nullptr) }, _scaledSize{ other._scaledSize }, _rotation{ other._rotation } {}

UnscaledFrame::~UnscaledFrame()
{
	if (_frame)
		loadLibavLibraries().av_frame_free(&_frame);
}

size_t UnscaledFrame::bytes() const
{
	size_t total = 0;
	for (const AVBufferRef* buffer : _frame->buf)
		total += buffer ? buffer->size : 0;
	return total;
}

YuvScaler::~YuvScaler()
{
	if (_context)
		loadLibavLibraries().sws_freeContext(_context);
}

YuvFrame YuvScaler::scale(const UnscaledFrame& unscaled)
{
	const LibavLibraries& av = loadLibavLibraries();
	const AVFrame& frame = *unscaled._frame;
	if (!_context || unscaled._scaledSize != _size || frame.width != _sourceWidth || frame.height != _sourceHeight || frame.format != _sourceFormat)
	{
		av.sws_freeContext(_context);
		_size = unscaled._scaledSize;
		_context = av.sws_getContext(frame.width, frame.height, static_cast<AVPixelFormat>(frame.format), _size.width(), _size.height(), AV_PIX_FMT_YUV420P,
			SWS_AREA, nullptr, nullptr, nullptr);
		if (!_context)
			return {};
		_sourceWidth = frame.width;
		_sourceHeight = frame.height;
		_sourceFormat = frame.format;
		// The same range on both sides: the samples stay as coded, the range is recorded for presentation
		const int fullRange = frame.color_range == AVCOL_RANGE_JPEG ? 1 : 0;
		const int* coefficients = av.sws_getCoefficients(SWS_CS_DEFAULT);
		av.sws_setColorspaceDetails(_context, coefficients, fullRange, coefficients, fullRange, 0, 1 << 16, 1 << 16);
		_planes.resize(static_cast<size_t>(_size.width()) * _size.height() * 3 / 2);
	}

	const size_t lumaBytes = static_cast<size_t>(_size.width()) * _size.height();
	const int chromaStride = _size.width() / 2;
	uint8_t* const cb = _planes.data() + lumaBytes;
	uint8_t* const cr = cb + lumaBytes / 4;
	uint8_t* const destination[4]{ _planes.data(), cb, cr };
	const int destinationStride[4]{ _size.width(), chromaStride, chromaStride };
	av.sws_scale(_context, frame.data, frame.linesize, 0, frame.height, destination, destinationStride);
	return { .planes{ _planes.data(), cb, cr }, .strides{ _size.width(), chromaStride, chromaStride }, .size = _size };
}

RgbScaler::~RgbScaler()
{
	if (_context)
		loadLibavLibraries().sws_freeContext(_context);
}

QImage RgbScaler::scale(const UnscaledFrame& unscaled)
{
	const LibavLibraries& av = loadLibavLibraries();
	const AVFrame& frame = *unscaled._frame;
	if (!_context || unscaled._scaledSize != _size || frame.width != _sourceWidth || frame.height != _sourceHeight || frame.format != _sourceFormat
		|| frame.colorspace != _colorSpace || frame.color_range != _colorRange)
	{
		av.sws_freeContext(_context);
		_context = rgbConverter(av, frame, unscaled._scaledSize);
		if (!_context)
			return {};
		_size = unscaled._scaledSize;
		_sourceWidth = frame.width;
		_sourceHeight = frame.height;
		_sourceFormat = frame.format;
		_colorSpace = frame.colorspace;
		_colorRange = frame.color_range;
	}
	return toUprightRgb(av, *_context, frame, _size, unscaled._rotation);
}

QString unavailableReason()
{
	return loadLibavLibraries().unavailableReason;
}

QString ffmpegVersion()
{
	const LibavLibraries& av = loadLibavLibraries();
	return av.unavailableReason.isEmpty() ? QString::fromLatin1(av.av_version_info()) : QString{};
}

QString overrideHardwareDevice(const QString& type, const QString& device)
{
	const LibavLibraries& av = loadLibavLibraries();
	if (!av.unavailableReason.isEmpty())
		return av.unavailableReason;
	if (hardwareDeviceTypesFixed)
		return QStringLiteral("too late: hardware decoding has already chosen its device types");
	const AVHWDeviceType found = av.av_hwdevice_find_type_by_name(type.toUtf8().constData());
	if (found == AV_HWDEVICE_TYPE_NONE)
		return QStringLiteral("FFmpeg has no device type \"%1\"").arg(type);
	bool decoderTakesType = false;
	void* iteration = nullptr;
	while (const AVCodec* codec = av.av_codec_iterate(&iteration))
		decoderTakesType = decoderTakesType || (av.av_codec_is_decoder(codec) && hardwareFormat(av, *codec, found) != AV_PIX_FMT_NONE);
	if (!decoderTakesType)
		return QStringLiteral("no decoder in this FFmpeg decodes on %1").arg(type);
	deviceOverride() = { .type = found, .device = device.toUtf8() };
	hardwareDeviceTypesFixed = true;
	// Created now, so that a device that cannot be created fails this call: later, every decode would fall back to software
	if (!hardwareDevice(av, found))
		return QStringLiteral("the %1 device could not be created").arg(hardwareDeviceOverride());
	return {};
}

QString hardwareDeviceOverride()
{
	const DeviceOverride& chosen = deviceOverride();
	if (chosen.type == AV_HWDEVICE_TYPE_NONE)
		return {};
	const QString type = QString::fromLatin1(loadLibavLibraries().av_hwdevice_get_type_name(chosen.type));
	return chosen.device.isEmpty() ? type : type + ':' + QString::fromUtf8(chosen.device);
}

int64_t VideoProperties::durationMs() const
{
	return durationS > 0 ? std::llround(durationS * 1000) : -1;
}

namespace {

// Reads nothing from the file. description: the video's, its parameters possibly a copy with more of them known.
VideoProperties propertiesOf(const OpenedVideo& video, const StreamDescription& description)
{
	const LibavLibraries& av = video.av;
	const AVCodecParameters& parameters = *description.parameters;
	AVStream& stream = video.stream();
	const QSize coded{ parameters.width, parameters.height };

	VideoProperties properties;
	properties.codec = QString::fromLatin1(av.avcodec_get_name(parameters.codec_id));
	properties.bitDepth = bitsPerSample(av, parameters.format);
	properties.transfer = transferFunction(parameters.color_trc);
	properties.rotation = clockwiseRotation(av, parameters);
	properties.frameSize = uprightDisplaySize(coded, { 1, 1 }, properties.rotation);
	// An MP4's sample aspect can be in its video stream alone, which only the stream info reads
	if (const AVRational sampleAspect = av.av_guess_sample_aspect_ratio(video.format, &stream, nullptr); sampleAspect.num > 0 || !video.streamInfoSkipped)
		properties.displaySize = uprightDisplaySize(coded, sampleAspect, properties.rotation);
	properties.interlaced = isInterlaced(parameters);
	properties.durationS = description.durationS;
	// The real base rate when the container gives no average
	for (const AVRational rate : { stream.avg_frame_rate, stream.r_frame_rate })
	{
		if (rate.num > 0 && rate.den > 0)
		{
			properties.frameRate = av_q2d(rate);
			break;
		}
	}
	if (parameters.bit_rate > 0)
		properties.bitRate = parameters.bit_rate;
	properties.containerFormat = QString::fromLatin1(video.format->iformat->name);

	if (const int audio = av.av_find_best_stream(video.format, AVMEDIA_TYPE_AUDIO, -1, video.streamIndex, nullptr, 0); audio >= 0)
	{
		const AVCodecParameters& audioParameters = *video.format->streams[audio]->codecpar;
		properties.audioCodec = QString::fromLatin1(av.avcodec_get_name(audioParameters.codec_id));
		properties.audioChannels = audioParameters.ch_layout.nb_channels;
	}

	// Apple's date first: it has the time zone, the other is in UTC
	const QString creationTime = tagValue(video, { "com.apple.quicktime.creationdate", "creation_time" });
	properties.creationTime = QDateTime::fromString(creationTime.section(';', 0, 0), Qt::ISODate); // FFmpeg joins a repeated tag's values with ';'
	properties.cameraMake = tagValue(video, { "com.apple.quicktime.make", "com.android.manufacturer", "make" });
	properties.cameraModel = tagValue(video, { "com.apple.quicktime.model", "com.android.model", "model" });
	properties.location = tagValue(video, { "com.apple.quicktime.location.ISO6709", "location" });
	return properties;
}

std::expected<VideoProperties, QString> openAndReadProperties(const QString& path, StreamInfo streamInfo)
{
	const LibavLibraries& av = loadLibavLibraries();
	if (!av.unavailableReason.isEmpty())
		return std::unexpected{ av.unavailableReason };
	const auto video = openVideo(av, path, streamInfo);
	if (!video)
		return std::unexpected{ video.error() };

	return propertiesOf(*video, video->description());
}

} // namespace

std::expected<VideoProperties, QString> readVideoProperties(const QString& path)
{
	return openAndReadProperties(path, StreamInfo::Read);
}

std::expected<VideoProperties, QString> readVideoHeaderProperties(const QString& path)
{
	return openAndReadProperties(path, StreamInfo::SkippedWhenHeaderSuffices);
}

namespace {

struct Attempt
{
	DecodedFrame frame;
	bool decoderFailed = false; // the decoder failed, not the file: another decoder may succeed
};

// The decoder and the device it was given, as DecodedFrame::decoder names them: "av1 + dxva2"
QString decoderName(const LibavLibraries& av, const DecoderChoice& choice)
{
	QString name = QString::fromLatin1(choice.decoder->name);
	if (choice.deviceType != AV_HWDEVICE_TYPE_NONE)
		name += QStringLiteral(" + ") + QString::fromLatin1(av.av_hwdevice_get_type_name(choice.deviceType));
	return name;
}

// The packets of one video stream that a FrameReader decodes, in decode order
class PacketSource
{
public:
	virtual ~PacketSource() = default;

	// The next packet, valid until the next call of next() or seek(); null once the packets end
	[[nodiscard]] virtual std::expected<const AVPacket*, Attempt> next() = 0;
	// The packets from the keyframe at or before target, in the stream's time base
	[[nodiscard]] virtual std::optional<Attempt> seek(int64_t target) = 0;
	// Once next() returned null: whether the packets ended with the file, or earlier, where a bundle's reading stopped
	[[nodiscard]] virtual bool endsAtEndOfFile() const = 0;
};

// An opened video's packets as its demuxer reads them, from where it stands: the start, or the keyframe a seek landed on.
// isCancelled is called before each read; it and video must outlive the source.
class DemuxerSource final : public PacketSource
{
public:
	DemuxerSource(const LibavLibraries& av, const OpenedVideo& video, const std::function<bool()>& isCancelled);
	~DemuxerSource() override;

	[[nodiscard]] std::expected<const AVPacket*, Attempt> next() override;
	[[nodiscard]] std::optional<Attempt> seek(int64_t target) override;
	[[nodiscard]] bool endsAtEndOfFile() const override { return true; }

private:
	const LibavLibraries& _av;
	const OpenedVideo& _video;
	const std::function<bool()>& _isCancelled;
	AVPacket* _packet; // null when its allocation failed

	// The packets start at a keyframe packet: a seek without an index (MPEG-TS) or a cut recording can start between keyframes.
	// Not for H.264: its parser flags only IDR and recovery-point pictures, not the I-frames between them (AVCHD).
	bool _startsAtKeyframe;
	bool _awaitingKeyframe;
};

DemuxerSource::DemuxerSource(const LibavLibraries& av, const OpenedVideo& video, const std::function<bool()>& isCancelled) :
	_av{ av }, _video{ video }, _isCancelled{ isCancelled }, _packet{ av.av_packet_alloc() },
	_startsAtKeyframe{ video.stream().codecpar->codec_id != AV_CODEC_ID_H264 }, _awaitingKeyframe{ _startsAtKeyframe }
{
	// The demuxer still reads an interleaved file's other streams, but makes no packets of them
	AVFormatContext* const format = video.format;
	for (unsigned i = 0; i < format->nb_streams; ++i)
	{
		if (static_cast<int>(i) != video.streamIndex)
			format->streams[i]->discard = AVDISCARD_ALL;
	}
}

DemuxerSource::~DemuxerSource()
{
	_av.av_packet_free(&_packet);
}

std::expected<const AVPacket*, Attempt> DemuxerSource::next()
{
	if (!_packet)
		return std::unexpected{ Attempt{ failure(_av, "allocation", AVERROR(ENOMEM)) } };
	for (;;)
	{
		_av.av_packet_unref(_packet);
		if (cancelled(_isCancelled))
			return std::unexpected{ Attempt{ cancelledFrame() } };
		const int read = _av.av_read_frame(_video.format, _packet);
		if (read == AVERROR_EOF)
		{
			if (_awaitingKeyframe)
				return std::unexpected{ Attempt{ DecodedFrame{ .error = QStringLiteral("no keyframe") } } };
			return nullptr;
		}
		if (read < 0)
			return std::unexpected{ Attempt{ failure(_av, "read", read) } };
		if (_packet->stream_index != _video.streamIndex)
			continue;
		_awaitingKeyframe = _awaitingKeyframe && !(_packet->flags & AV_PKT_FLAG_KEY);
		if (!_awaitingKeyframe)
			return _packet;
	}
}

std::optional<Attempt> DemuxerSource::seek(int64_t target)
{
	if (const int error = _av.av_seek_frame(_video.format, _video.streamIndex, target, AVSEEK_FLAG_BACKWARD); error < 0)
		return Attempt{ failure(_av, "seek", error) };
	_awaitingKeyframe = _startsAtKeyframe;
	return std::nullopt;
}

// The frames a packet source's packets decode to, in order
class FrameReader
{
public:
	// stream: the decoder's parameters and time base, read here only. threadType: FF_THREAD_SLICE where one frame's delay matters, with
	// FF_THREAD_FRAME where the throughput does.
	// Fails in the decoder's parameters or open, decoderFailed set, or in an allocation.
	[[nodiscard]] static std::expected<std::unique_ptr<FrameReader>, Attempt> open(const LibavLibraries& av, const StreamDescription& stream,
		const DecoderChoice& choice, int threadType, std::unique_ptr<PacketSource> source);

	FrameReader(const FrameReader&) = delete;
	FrameReader& operator=(const FrameReader&) = delete;
	~FrameReader();

	// The source to the keyframe at or before target, in the stream's time base; the decoder starts over from there
	[[nodiscard]] std::optional<Attempt> seek(int64_t target);
	// The next frame, valid until the next call; null at the end of the stream.
	// Fails, decoderFailed set, once the device refuses the stream: the refusal is remembered for its kind of stream.
	[[nodiscard]] std::expected<AVFrame*, Attempt> next();
	// Once next() returned null: see PacketSource::endsAtEndOfFile
	[[nodiscard]] bool endsAtEndOfFile() const { return _source->endsAtEndOfFile(); }
	// The failure to report when next() returned null before the frame a caller needed
	[[nodiscard]] Attempt endOfStream() const;
	// The frame itself, or for a frame on the device its copy in memory, valid until the next call of next() or pixels()
	[[nodiscard]] std::expected<const AVFrame*, Attempt> pixels(const AVFrame& frame);

private:
	FrameReader(const LibavLibraries& av, std::unique_ptr<PacketSource> source) : _av{ av }, _source{ std::move(source) } {}

	[[nodiscard]] bool rejectionEndsDecode(int error);
	[[nodiscard]] Attempt refusal() const;

	const LibavLibraries& _av;
	std::unique_ptr<PacketSource> _source;
	HardwareRequest _hardware; // the decoder's opaque: must outlive _codec
	AVCodecContext* _codec = nullptr;
	AVFrame* _frame = nullptr;
	std::vector<AVFrame*> _downloads;
	const uint8_t* _downloadsPool = nullptr; // the hardware frame pool the buffers in _downloads were filled from

	bool _draining = false;
	bool _frameDecoded = false;
	int _lastRejection = 0;
	int _damagedPacketsInARow = 0;
};

std::expected<std::unique_ptr<FrameReader>, Attempt> FrameReader::open(const LibavLibraries& av, const StreamDescription& stream,
	const DecoderChoice& choice, int threadType, std::unique_ptr<PacketSource> source)
{
	std::unique_ptr<FrameReader> reader{ new FrameReader{ av, std::move(source) } };
	AVCodecContext*& codec = reader->_codec;
	codec = av.avcodec_alloc_context3(choice.decoder);
	if (!codec)
		return std::unexpected{ Attempt{ failure(av, "decoder", AVERROR(ENOMEM)) } };
	if (const int error = av.avcodec_parameters_to_context(codec, stream.parameters); error < 0)
		return std::unexpected{ Attempt{ failure(av, "decoder parameters", error), true } };
	codec->pkt_timebase = stream.timeBase;
	codec->thread_count = 0;
	codec->thread_type = threadType;
	if (choice.deviceType != AV_HWDEVICE_TYPE_NONE)
	{
		AVBufferRef* const device = hardwareDevice(av, choice.deviceType);
		if (!device)
			return std::unexpected{ Attempt{ DecodedFrame{ .error = QStringLiteral("no device") }, true } };
		codec->hw_device_ctx = av.av_buffer_ref(device); // released by avcodec_free_context
		reader->_hardware.deviceType = choice.deviceType;
		reader->_hardware.format = choice.hardwareFormat;
		codec->opaque = &reader->_hardware;
		codec->get_format = chooseDecoderFormat;
	}
	if (const int error = av.avcodec_open2(codec, choice.decoder, nullptr); error < 0)
		return std::unexpected{ reader->_hardware.refused ? reader->refusal() : Attempt{ failure(av, "decoder open", error), true } };

	reader->_frame = av.av_frame_alloc();
	if (!reader->_frame)
		return std::unexpected{ Attempt{ failure(av, "allocation", AVERROR(ENOMEM)) } };
	return reader;
}

FrameReader::~FrameReader()
{
	_av.av_frame_free(&_frame);
	for (AVFrame*& download : _downloads)
		_av.av_frame_free(&download);
	_av.avcodec_free_context(&_codec);
}

std::optional<Attempt> FrameReader::seek(int64_t target)
{
	if (std::optional<Attempt> failed = _source->seek(target))
		return failed;
	// A decoder that decoded before holds frames from the old position, and after draining it takes no packets
	_av.avcodec_flush_buffers(_codec);
	_draining = false;
	_damagedPacketsInARow = 0;
	// endOfStream judges the decoder by what it decoded since the seek
	_frameDecoded = false;
	_lastRejection = 0;
	return std::nullopt;
}

// A rejected packet is skipped, at most MaxDamagedPacketsInARow in a row: one damaged packet need not end the video.
// Damage has no common error code: INVALIDDATA in H.264 and HEVC, -1 in VC-1 and H.263. Only frame-level errors are returned: damaged slices are concealed.
// ENOSYS, PATCHWELCOME and ENOMEM end the decode at once: the decoder cannot decode the stream (AV1 without a hardware device rejects every packet).
// Either call returns rejections: avcodec_receive_frame decodes the rest of a packet the decoder splits (a VP9 superframe) after avcodec_send_packet failed on its first part.
bool FrameReader::rejectionEndsDecode(int error)
{
	static constexpr int MaxDamagedPacketsInARow = 500;
	_lastRejection = error;
	return error == AVERROR(ENOSYS) || error == AVERROR_PATCHWELCOME || error == AVERROR(ENOMEM) || ++_damagedPacketsInARow > MaxDamagedPacketsInARow;
}

std::expected<AVFrame*, Attempt> FrameReader::next()
{
	for (;;)
	{
		const int received = _av.avcodec_receive_frame(_codec, _frame);
		if (_hardware.refused)
			return std::unexpected{ refusal() };
		if (received == 0)
		{
			_frameDecoded = true;
			return _frame;
		}
		if (received != AVERROR_EOF && received != AVERROR(EAGAIN))
		{
			if (rejectionEndsDecode(received))
				return std::unexpected{ Attempt{ failure(_av, "the decoder rejected a packet", received), true } };
			continue;
		}
		if (received == AVERROR_EOF || _draining)
			return nullptr;

		// The decoder needs input
		const std::expected<const AVPacket*, Attempt> packet = _source->next();
		if (!packet)
			return std::unexpected{ packet.error() };
		if (!*packet)
		{
			_draining = true;
			_av.avcodec_send_packet(_codec, nullptr);
			continue;
		}
		const int sent = _av.avcodec_send_packet(_codec, *packet);
		// A refusal is reported by the next receive
		if (sent >= 0)
			_damagedPacketsInARow = 0;
		else if (!_hardware.refused && rejectionEndsDecode(sent))
			return std::unexpected{ Attempt{ failure(_av, "the decoder rejected a packet", sent), true } };
	}
}

Attempt FrameReader::refusal() const
{
	rememberRefusal(_av, _hardware.key);
	return { DecodedFrame{ .error = QStringLiteral("the device refused the stream") }, true };
}

Attempt FrameReader::endOfStream() const
{
	// Frames decoded before the end are the file's: another decoder would decode the same
	if (_lastRejection < 0)
		return { failure(_av, "no frame, the decoder rejected the packets", _lastRejection), !_frameDecoded };
	return { DecodedFrame{ .error = endsAtEndOfFile() ? QStringLiteral("no frame") : QStringLiteral("no frame in the packets read") }, !_frameDecoded };
}

std::expected<const AVFrame*, Attempt> FrameReader::pixels(const AVFrame& frame)
{
	// Already in memory
	if (!frame.hw_frames_ctx)
		return &frame;

	// The copy goes into an earlier copy's buffers that nothing else references, while the frames keep their size and pool, which sets their format:
	// a new buffer per frame doubled the copy's time (D3D11VA, measured)
	if (_downloadsPool != frame.hw_frames_ctx->data)
	{
		for (AVFrame* download : _downloads)
			_av.av_frame_unref(download);
		_downloadsPool = frame.hw_frames_ctx->data;
	}
	const auto reusable = std::find_if(_downloads.begin(), _downloads.end(), [&](const AVFrame* download) {
		return !download->buf[0] || _av.av_buffer_is_writable(download->buf[0]);
	});
	AVFrame* download = reusable != _downloads.end() ? *reusable : _downloads.emplace_back(_av.av_frame_alloc());
	if (!download)
	{
		_downloads.pop_back();
		return std::unexpected{ Attempt{ failure(_av, "allocation", AVERROR(ENOMEM)) } };
	}
	if (download->width != frame.width || download->height != frame.height)
		_av.av_frame_unref(download);
	if (const int error = _av.av_hwframe_transfer_data(download, &frame, 0); error < 0)
		return std::unexpected{ Attempt{ failure(_av, "copy from the device", error), true } };
	// Only the color space and range the conversion reads: av_frame_copy_props also copies the side data, into a frame that is reused
	download->colorspace = frame.colorspace;
	download->color_range = frame.color_range;
	return download;
}

using FrameTime = std::variant<FractionOfDuration, SecondsIntoVideo>;

// The tick a time falls in, never the nearest one: a time in the second half of a tick still belongs to the frame showing then, and where a tick lasts
// a whole frame (AVI) the nearest tick is the next frame's.
// The margin keeps a time of a whole number of ticks in its own tick when the division comes out just under it. At 1/1000 of a tick it is above the
// division's rounding error for a time under 10^12 ticks (11 days of microseconds), and far below one tick, the smallest step between timestamps.
int64_t ticksInto(double timeS, AVRational timeBase)
{
	constexpr double WholeTickMargin = 1e-3;
	return static_cast<int64_t>(std::floor(timeS / av_q2d(timeBase) + WholeTickMargin));
}

// The time a frame position stands for, in the stream's ticks: the video's start for First
std::expected<int64_t, DecodedFrame> targetTicks(const StreamDescription& stream, FramePosition position, FrameTime time)
{
	if (position == FramePosition::First)
		return stream.startTicks;
	double timeS = 0;
	if (const FractionOfDuration* fraction = std::get_if<FractionOfDuration>(&time))
	{
		if (stream.durationS < 0)
			return std::unexpected{ DecodedFrame{ .failure = DecodeFailure::NoDuration, .error = QStringLiteral("no duration") } };
		timeS = stream.durationS * *fraction;
	}
	else
		timeS = std::get<SecondsIntoVideo>(time);
	return stream.startTicks + ticksInto(timeS, stream.timeBase);
}

// One frame from reader, from the packets a seek to target gives
Attempt decodeOnReader(const LibavLibraries& av, FrameReader& reader, const StreamDescription& stream, FramePosition position, int64_t target,
	QSize box, const DecoderChoice& choice, const std::function<bool()>& isCancelled)
{
	const int64_t videoStart = stream.startTicks;
	const double secondsPerTick = av_q2d(stream.timeBase);
	if (std::optional<Attempt> failed = reader.seek(target))
		return std::move(*failed);
	if (cancelled(isCancelled))
		return { cancelledFrame() };

	// Exact: the last frame before the target, referenced, which still shows when the stream ends before the target
	AVFrame* held = position == FramePosition::Exact ? av.av_frame_alloc() : nullptr;
	const auto freeHeld = qScopeGuard([&] { av.av_frame_free(&held); });
	if (position == FramePosition::Exact && !held)
		return { failure(av, "allocation", AVERROR(ENOMEM)) };
	bool holding = false;

	AVFrame* frame = nullptr;
	for (;;)
	{
		std::expected<AVFrame*, Attempt> next = reader.next();
		if (!next)
			return std::move(next.error());
		frame = *next;
		if (!frame)
		{
			// The held frame is the last one only at the end of the file
			if (!holding || !reader.endsAtEndOfFile())
				return reader.endOfStream();
			frame = held;
			break;
		}
		const int64_t start = frame->best_effort_timestamp;
		// The frame showing at the target ends past it; one without a timestamp cannot be placed and is taken
		const bool reachesTarget = start == AV_NOPTS_VALUE || start + std::max<int64_t>(frame->duration, 1) > target;
		if (position != FramePosition::Exact || reachesTarget)
			break;
		av.av_frame_unref(held);
		if (const int error = av.av_frame_ref(held, frame); error < 0)
			return { failure(av, "frame reference", error) };
		holding = true;
	}

	if (cancelled(isCancelled))
		return { cancelledFrame() };

	const std::expected<const AVFrame*, Attempt> pixels = reader.pixels(*frame);
	if (!pixels)
		return pixels.error();
	const bool hardwareFrame = *pixels != frame;

	// The container's aspect first: a Matroska or MP4 header can override the codec's
	const int rotation = clockwiseRotation(av, *stream.parameters);
	const QSize displaySize = uprightDisplaySize({ (*pixels)->width, (*pixels)->height }, displaySampleAspect(stream, *frame), rotation);
	DecodedFrame decoded{ .image = toUprightImage(av, **pixels, displaySize, rotation, box), .bitDepth = bitsPerSample(av, (*pixels)->format),
		.transfer = transferFunction(frame->color_trc), .displaySize = displaySize };
	decoded.decoder = hardwareFrame ? decoderName(av, choice) : QString::fromLatin1(choice.decoder->name);
	if (frame->best_effort_timestamp != AV_NOPTS_VALUE)
		decoded.timeS = static_cast<double>(frame->best_effort_timestamp - videoStart) * secondsPerTick;
	// Another decoder may deliver a pixel format the conversion takes
	if (decoded.image.isNull())
		return { DecodedFrame{ .error = QStringLiteral("no converter for pixel format %1").arg((*pixels)->format) }, true };
	return { std::move(decoded) };
}

// The failures a caller handles keep their type, the rest are Other
DecodedFrame typedFailure(DecodedFrame frame)
{
	if (frame.failure == DecodeFailure::None)
		frame.failure = DecodeFailure::Other;
	return frame;
}

struct PacketDeleter
{
	void operator()(AVPacket* packet) const { loadLibavLibraries().av_packet_free(&packet); }
};

struct ParametersDeleter
{
	void operator()(AVCodecParameters* parameters) const { loadLibavLibraries().avcodec_parameters_free(&parameters); }
};

} // namespace

struct PacketBundle::Data
{
	// One frame's packets, in decode order
	struct Frame
	{
		int64_t target = 0; // see targetTicks
		std::vector<std::unique_ptr<AVPacket, PacketDeleter>> packets;
		bool endsAtEndOfFile = false; // else reading stopped once the packets held the frame
	};

	std::unique_ptr<AVCodecParameters, ParametersDeleter> parameters;
	StreamDescription stream; // its parameters are the copy above
	FramePosition position = FramePosition::First;
	std::vector<Frame> frames;
	VideoProperties properties;
};

PacketBundle::PacketBundle(std::unique_ptr<Data> data) noexcept : _data{ std::move(data) } {}

PacketBundle::PacketBundle(PacketBundle&&) noexcept = default;

PacketBundle::~PacketBundle() = default;

size_t PacketBundle::frameCount() const
{
	return _data->frames.size();
}

const VideoProperties& PacketBundle::properties() const
{
	return _data->properties;
}

namespace {

// A bundle's packets, one frame's at a time: each seek moves on to the next frame's, the first to firstFrame's.
// isCancelled is called before each packet; it and data must outlive the source.
class BundleSource final : public PacketSource
{
public:
	BundleSource(const PacketBundle::Data& data, size_t firstFrame, const std::function<bool()>& isCancelled) :
		_data{ data }, _isCancelled{ isCancelled }, _nextFrame{ firstFrame } {}

	[[nodiscard]] std::expected<const AVPacket*, Attempt> next() override
	{
		assert_and_return_r(_frame, (std::expected<const AVPacket*, Attempt>{ std::unexpect, Attempt{ DecodedFrame{ .error = QStringLiteral("no frame chosen") } } }));
		if (cancelled(_isCancelled))
			return std::unexpected{ Attempt{ cancelledFrame() } };
		if (_nextPacket == _frame->packets.size())
			return nullptr;
		return _frame->packets[_nextPacket++].get();
	}

	[[nodiscard]] std::optional<Attempt> seek(int64_t target) override
	{
		assert_and_return_r(_nextFrame < _data.frames.size() && _data.frames[_nextFrame].target == target,
			(Attempt{ DecodedFrame{ .error = QStringLiteral("no packets for the time") } }));
		_frame = &_data.frames[_nextFrame++];
		_nextPacket = 0;
		return std::nullopt;
	}

	[[nodiscard]] bool endsAtEndOfFile() const override { return _frame->endsAtEndOfFile; }

private:
	const PacketBundle::Data& _data;
	const std::function<bool()>& _isCancelled;
	size_t _nextFrame;
	const PacketBundle::Data::Frame* _frame = nullptr; // the last seek's
	size_t _nextPacket = 0;
};

// A frame coded as two fields takes two packets, and a decoder holds back up to 16 frames
constexpr size_t ReorderMarginPackets = 16;
// How far past the time H.264 is read when its first packet is no keyframe: AVCHD's and Blu-ray's GOPs last 0.5-1 s
constexpr double RecoveryAllowanceS = 2;
// Stops a stream without timestamps, which no other rule stops before the end of the file
constexpr size_t MaxFrameBytes = 128 * 1024 * 1024;

// routeFor's inputs beyond the header's codec and size are known: H.264's field order, HEVC's and VP9's bit depth (see moreThan8Bits)
bool routeParametersKnown(const AVCodecParameters& parameters)
{
	switch (parameters.codec_id)
	{
	case AV_CODEC_ID_H264: return parameters.field_order != AV_FIELD_UNKNOWN;
	case AV_CODEC_ID_HEVC: return parameters.format >= 0;
	case AV_CODEC_ID_VP9: return parameters.format >= 0 || parameters.profile != AV_PROFILE_UNKNOWN;
	default: return true;
	}
}

// For a bundle read without the stream info: fills routeParametersKnown's parameters from the codec's parser, run over the packets in order until they
// are known, as avformat_find_stream_info's parser fills them. False when one stays unknown.
// An H.264 stream coded as fields gets its field order from a frame's second field.
// H.264's field order comes only from the container's header or this parser, also with avformat_find_stream_info: FFmpeg's decoder never sets it.
bool fillRouteParameters(const LibavLibraries& av, PacketBundle::Data& data)
{
	AVCodecParameters& parameters = *data.parameters;
	if (routeParametersKnown(parameters))
		return true;
	AVCodecParserContext* parser = av.av_parser_init(parameters.codec_id);
	AVCodecContext* context = av.avcodec_alloc_context3(nullptr);
	const auto release = qScopeGuard([&] {
		av.av_parser_close(parser);
		av.avcodec_free_context(&context);
	});
	if (!parser || !context || av.avcodec_parameters_to_context(context, &parameters) < 0)
		return false;
	parser->flags |= PARSER_FLAG_COMPLETE_FRAMES; // a demuxed packet holds a whole frame
	for (const PacketBundle::Data::Frame& frame : data.frames)
	{
		for (const auto& packet : frame.packets)
		{
			uint8_t* output = nullptr;
			int outputSize = 0;
			av.av_parser_parse2(parser, context, &output, &outputSize, packet->data, packet->size, packet->pts, packet->dts, packet->pos);
			// The field order and VP9's profile go to the context, the pixel format stays in the parser
			if (parameters.field_order == AV_FIELD_UNKNOWN)
				parameters.field_order = context->field_order;
			if (parameters.format < 0)
				parameters.format = parser->format;
			if (parameters.profile == AV_PROFILE_UNKNOWN)
				parameters.profile = context->profile;
			if (routeParametersKnown(parameters))
				return true;
		}
	}
	return false;
}

// One frame's packets for position, read from where source stands; readPackets's comment lists where they end
std::expected<PacketBundle::Data::Frame, Attempt> readFramePackets(const LibavLibraries& av, DemuxerSource& source, const StreamDescription& stream,
	FramePosition position, int64_t target)
{
	PacketBundle::Data::Frame frame{ .target = target };
	size_t bytes = 0;
	std::optional<int64_t> recoveryEnd; // set when the first packet is no keyframe
	std::optional<int64_t> firstShownAtOrPastTarget; // Exact: the earliest presentation time at or past the target so far
	std::optional<size_t> packetsPastTarget; // Exact without decode times: from the first packet shown past the target on
	for (;;)
	{
		const std::expected<const AVPacket*, Attempt> next = source.next();
		if (!next)
			return std::unexpected{ next.error() };
		if (!*next)
		{
			frame.endsAtEndOfFile = true;
			return frame;
		}
		const AVPacket& packet = **next;
		const int64_t time = packet.dts != AV_NOPTS_VALUE ? packet.dts : packet.pts;
		if (frame.packets.empty() && !(packet.flags & AV_PKT_FLAG_KEY))
			recoveryEnd = std::max(target, time != AV_NOPTS_VALUE ? time : target) + std::llround(RecoveryAllowanceS / av_q2d(stream.timeBase));
		frame.packets.emplace_back(av.av_packet_clone(&packet));
		if (!frame.packets.back())
			return std::unexpected{ Attempt{ failure(av, "allocation", AVERROR(ENOMEM)) } };
		bytes += static_cast<size_t>(packet.size);

		if (packet.pts != AV_NOPTS_VALUE && packet.pts >= target)
			firstShownAtOrPastTarget = std::min(packet.pts, firstShownAtOrPastTarget.value_or(packet.pts));

		bool holdsFrame = false;
		if (recoveryEnd)
			holdsFrame = time != AV_NOPTS_VALUE && time > *recoveryEnd;
		else if (position != FramePosition::Exact)
			holdsFrame = frame.packets.size() > ReorderMarginPackets;
		// Decode times only grow, and no frame shows before it is decoded: no later packet shows before firstShownAtOrPastTarget.
		// That holds the frame showing at the target, and the first frame at or past it when durations are unknown. At least two packets: two fields.
		else if (packet.dts != AV_NOPTS_VALUE)
			holdsFrame = frame.packets.size() >= 2 && firstShownAtOrPastTarget && packet.dts >= *firstShownAtOrPastTarget;
		else
		{
			if (packetsPastTarget)
				++*packetsPastTarget;
			else if (packet.pts != AV_NOPTS_VALUE && packet.pts > target)
				packetsPastTarget = 0;
			holdsFrame = packetsPastTarget == ReorderMarginPackets;
		}
		if (holdsFrame || bytes >= MaxFrameBytes)
			return frame;
	}
}

std::expected<PacketBundle, DecodedFrame> readPacketsAt(const QString& path, FramePosition position, std::span<const FrameTime> times, StreamInfo streamInfo,
	const std::function<bool()>& isCancelled)
{
	const LibavLibraries& av = loadLibavLibraries();
	if (!av.unavailableReason.isEmpty())
		return std::unexpected{ DecodedFrame{ .failure = DecodeFailure::Unavailable, .error = av.unavailableReason } };
	assert_and_return_r(position != FramePosition::First || times.size() == 1,
		(std::unexpected{ DecodedFrame{ .failure = DecodeFailure::Other, .error = QStringLiteral("invalid request") } }));
	if (cancelled(isCancelled))
		return std::unexpected{ cancelledFrame() };
	auto video = openVideo(av, path, streamInfo);
	if (!video)
		return std::unexpected{ DecodedFrame{ .failure = DecodeFailure::Other, .error = video.error() } };
	if (video->streamInfoSkipped && position != FramePosition::First)
		video->readContainerStart();

	auto data = std::make_unique<PacketBundle::Data>();
	data->parameters.reset(av.avcodec_parameters_alloc());
	if (!data->parameters)
		return std::unexpected{ typedFailure(failure(av, "allocation", AVERROR(ENOMEM))) };
	if (const int error = av.avcodec_parameters_copy(data->parameters.get(), video->stream().codecpar); error < 0)
		return std::unexpected{ typedFailure(failure(av, "codec parameters", error)) };
	data->stream = video->description();
	data->stream.parameters = data->parameters.get();
	data->position = position;

	DemuxerSource source{ av, *video, isCancelled };
	for (const FrameTime& time : times)
	{
		const std::expected<int64_t, DecodedFrame> target = targetTicks(data->stream, position, time);
		if (!target)
			return std::unexpected{ target.error() };
		if (position != FramePosition::First)
		{
			if (std::optional<Attempt> failed = source.seek(*target))
				return std::unexpected{ typedFailure(std::move(failed->frame)) };
		}
		std::expected<PacketBundle::Data::Frame, Attempt> frame = readFramePackets(av, source, data->stream, position, *target);
		if (!frame)
			return std::unexpected{ typedFailure(std::move(frame.error().frame)) };
		data->frames.push_back(std::move(*frame));
	}
	// Once at most: a read with the stream info never skips it
	if (video->streamInfoSkipped && !fillRouteParameters(av, *data))
		return readPacketsAt(path, position, times, StreamInfo::Read, isCancelled);
	data->properties = propertiesOf(*video, data->stream);
	return PacketBundle{ std::move(data) };
}

// Slice threads only: frame threading holds each frame back until a frame per thread has been queued, a delay that one frame pays in full.
// Measured: a first or keyframe grab is as fast as through Qt's decoder, which allows frame threads (docs/video-thumbnail-performance.md).
// From the bundle's frame firstFrame + frames.size() on, one decoder: an earlier decoder's frames stay.
Attempt decodeBundleFrames(const LibavLibraries& av, const PacketBundle::Data& data, size_t firstFrame, QSize box, const DecoderChoice& choice,
	const std::function<bool()>& isCancelled, std::vector<DecodedFrame>& frames)
{
	auto reader = FrameReader::open(av, data.stream, choice, FF_THREAD_SLICE, std::make_unique<BundleSource>(data, firstFrame + frames.size(), isCancelled));
	if (!reader)
		return std::move(reader.error());
	while (firstFrame + frames.size() < data.frames.size())
	{
		const PacketBundle::Data::Frame& frame = data.frames[firstFrame + frames.size()];
		Attempt attempt = decodeOnReader(av, **reader, data.stream, data.position, frame.target, box, choice, isCancelled);
		if (!attempt.frame.error.isEmpty())
			return attempt;
		frames.push_back(std::move(attempt.frame));
	}
	return {};
}

// The frame's pixels in memory, referenced for a caller on any thread. emitted: whether this decoder emitted a frame before; set here.
// The first frame any decoder emits fills sequence's matrix and range; the first frame of each decoder adds that decoder to sequence's decoder.
std::expected<UnscaledFrame, Attempt> referencedPixels(const LibavLibraries& av, FrameReader& reader, const AVFrame& frame, QSize scaledSize, int rotation,
	const DecoderChoice& choice, FrameSequence& sequence, bool& emitted)
{
	const std::expected<const AVFrame*, Attempt> pixels = reader.pixels(frame);
	if (!pixels)
		return std::unexpected{ pixels.error() };
	if (!av.sws_isSupportedInput(static_cast<AVPixelFormat>((*pixels)->format)))
		return std::unexpected{ Attempt{ DecodedFrame{ .error = QStringLiteral("no converter for pixel format %1").arg((*pixels)->format) }, true } };
	AVFrame* const referenced = av.av_frame_clone(*pixels);
	if (!referenced)
		return std::unexpected{ Attempt{ failure(av, "frame reference", AVERROR(ENOMEM)) } };
	if (!emitted)
	{
		const QString decoder = *pixels != &frame ? decoderName(av, choice) : QString::fromLatin1(choice.decoder->name);
		if (sequence.decoder.isEmpty())
		{
			sequence.matrix = yuvMatrix(**pixels);
			sequence.fullRange = (*pixels)->color_range == AVCOL_RANGE_JPEG;
			sequence.decoder = decoder;
		}
		else
			sequence.decoder += QStringLiteral(", then ") + decoder;
		emitted = true;
	}
	return UnscaledFrame{ referenced, scaledSize, rotation };
}

// decodeFrames on one decoder, from the grid point deliveredPoints on: the points given to onFrame so far, by earlier decoders too.
// On success the attempt's error is empty and sequence holds the result.
Attempt decodeOpenedSequence(const LibavLibraries& av, const OpenedVideo& video, double startS, double frameRate, int frameCount, QSize storedSize,
	int rotation, const DecoderChoice& choice, const std::function<bool(UnscaledFrame, int)>& onFrame, const std::function<bool()>& isCancelled,
	FrameSequence& sequence, int& deliveredPoints)
{
	const StreamDescription stream = video.description();
	auto reader = FrameReader::open(av, stream, choice, FF_THREAD_FRAME | FF_THREAD_SLICE, std::make_unique<DemuxerSource>(av, video, isCancelled));
	if (!reader)
		return std::move(reader.error());

	const int64_t videoStart = stream.startTicks;
	const auto gridTime = [&](int point) { return videoStart + ticksInto(startS + point / frameRate, stream.timeBase); };
	if (startS > 0 || deliveredPoints > 0)
	{
		if (std::optional<Attempt> failed = (*reader)->seek(gridTime(deliveredPoints)))
			return std::move(*failed);
	}

	// The previous frame, referenced: emitted only when it is replaced or the stream ends, and only when grid points fall to it
	AVFrame* held = av.av_frame_alloc();
	const auto freeHeld = qScopeGuard([&] { av.av_frame_free(&held); });
	if (!held)
		return { failure(av, "allocation", AVERROR(ENOMEM)) };
	bool holding = false;

	bool emitted = false;
	const auto emitFrame = [&](const AVFrame& frame, int repeats) -> std::optional<Attempt> {
		if (cancelled(isCancelled))
			return Attempt{ cancelledFrame() };
		std::expected<UnscaledFrame, Attempt> unscaled = referencedPixels(av, **reader, frame, storedSize, rotation, choice, sequence, emitted);
		if (!unscaled)
			return std::move(unscaled.error());
		if (!onFrame(std::move(*unscaled), repeats))
			return Attempt{ cancelledFrame() };
		deliveredPoints += repeats;
		return std::nullopt;
	};

	int point = deliveredPoints; // the first grid point not yet assigned to a frame
	int heldRepeats = 0; // the points assigned to the held frame: it is emitted once, when replaced or at the end
	while (point < frameCount)
	{
		std::expected<AVFrame*, Attempt> next = (*reader)->next();
		if (!next)
			return std::move(next.error());
		AVFrame* const frame = *next;
		if (!frame)
			break;

		// The grid points before this frame starts show the previous one, or this one when it is the first. One without a timestamp follows the previous.
		int repeats = 0;
		if (frame->best_effort_timestamp != AV_NOPTS_VALUE)
		{
			while (point + repeats < frameCount && gridTime(point + repeats) < frame->best_effort_timestamp)
				++repeats;
		}
		point += repeats;
		if (holding)
		{
			if (heldRepeats + repeats > 0)
			{
				if (std::optional<Attempt> failed = emitFrame(*held, heldRepeats + repeats))
					return std::move(*failed);
			}
			heldRepeats = 0;
		}
		else
			heldRepeats = repeats;

		av.av_frame_unref(held);
		if (const int error = av.av_frame_ref(held, frame); error < 0)
			return { failure(av, "frame reference", error) };
		holding = true;
	}

	if (!holding)
		return (*reader)->endOfStream();
	if (const int remaining = heldRepeats + frameCount - point; remaining > 0)
	{
		if (std::optional<Attempt> failed = emitFrame(*held, remaining))
			return std::move(*failed);
	}
	return {};
}

// How far before a range's start the second seek for it aims; each further one aims four times as far
constexpr double FirstSeekBeforeRangeS = 2;

// Seeks reader for a range that starts at rangeStart, in the stream's ticks, and returns the first frame with a timestamp decoded there, which starts
// at or before rangeStart. The frames without a timestamp before it are dropped: they show before it, so before the range.
// A seek can land past its target. In a file without an index (MPEG-TS, MPEG-PS) it lands by decode time, and the frames then start at the next
// keyframe, up to a keyframe interval late. So a seek whose first frame starts past rangeStart is repeated from further back, down to the video's start.
// Null when that one lands late too, or when the video's first frame starts past rangeStart: only a decode from the start of the file shows which.
std::expected<AVFrame*, Attempt> seekToRangeStart(FrameReader& reader, const StreamDescription& stream, int64_t rangeStart)
{
	const int64_t firstStepBack = std::max<int64_t>(std::llround(FirstSeekBeforeRangeS / av_q2d(stream.timeBase)), 1); // a tick can last longer
	for (int64_t stepBack = 0;; stepBack = stepBack == 0 ? firstStepBack : stepBack * 4)
	{
		const int64_t target = std::max(rangeStart - stepBack, stream.startTicks);
		if (std::optional<Attempt> failed = reader.seek(target))
			return std::unexpected{ std::move(*failed) };

		// A seek past the last keyframe lands late too: the packets then end with an error, or without a frame
		AVFrame* frame = nullptr;
		do
		{
			std::expected<AVFrame*, Attempt> next = reader.next();
			if (!next && (next.error().decoderFailed || next.error().frame.failure == DecodeFailure::Cancelled))
				return next;
			frame = next ? *next : nullptr;
		} while (frame && frame->best_effort_timestamp == AV_NOPTS_VALUE);

		if (frame && frame->best_effort_timestamp <= rangeStart)
			return frame;
		if (target == stream.startTicks)
			return nullptr;
	}
}

// decodeEveryNthFrame on one decoder, giving onFrame only the frames past lastDeliveredIndex: the last given so far, by earlier decoders too, -1 for none.
// The index counts the video's frames, or the range's. On success the attempt's error is empty and sequence holds the result.
// seekToRange: a range is sought, not decoded from the start of the file. When no seek lands at or before its start (see seekToRangeStart), the attempt
// fails before any frame is given, and seekLandedLate is set.
Attempt decodeOpenedEveryNth(const LibavLibraries& av, const OpenedVideo& video, int frameStep, std::optional<TimeRange> range, bool seekToRange,
	int rotation, const DecoderChoice& choice, const std::function<bool(UnscaledFrame, double)>& onFrame, const std::function<bool()>& isCancelled,
	FrameSequence& sequence, int64_t& lastDeliveredIndex, bool& seekLandedLate)
{
	const StreamDescription stream = video.description();
	auto reader = FrameReader::open(av, stream, choice, FF_THREAD_FRAME | FF_THREAD_SLICE, std::make_unique<DemuxerSource>(av, video, isCancelled));
	if (!reader)
		return std::move(reader.error());

	const double secondsPerTick = av_q2d(stream.timeBase);
	// A time in seconds always has ticks
	const auto ticksAt = [&](double timeS) { return *targetTicks(stream, FramePosition::Exact, SecondsIntoVideo{ timeS }); };
	const int64_t rangeStart = range ? ticksAt(range->startS) : 0, rangeEnd = range ? ticksAt(range->endS) : 0;
	AVFrame* soughtFrame = nullptr; // the frame a seek to the range has read already
	// A range that starts with the video needs no seek
	if (range && seekToRange && rangeStart > stream.startTicks)
	{
		std::expected<AVFrame*, Attempt> first = seekToRangeStart(**reader, stream, rangeStart);
		if (!first)
			return std::move(first.error());
		if (!*first)
		{
			seekLandedLate = true;
			return { DecodedFrame{ .error = QStringLiteral("no seek landed at or before the range's start") } };
		}
		soughtFrame = *first;
	}

	bool emitted = false;
	int64_t framesInRange = 0; // those this decoder decoded: all of them without a range
	// Counts the next frame of the range, and gives it to onFrame when the step and lastDeliveredIndex say so
	const auto addFrame = [&](const AVFrame& frame) -> std::optional<Attempt> {
		const int64_t index = framesInRange++;
		if (index % frameStep != 0 || index <= lastDeliveredIndex)
			return std::nullopt;
		if (cancelled(isCancelled))
			return Attempt{ cancelledFrame() };
		const QSize scaledSize = uprightDisplaySize({ frame.width, frame.height }, displaySampleAspect(stream, frame), 0);
		std::expected<UnscaledFrame, Attempt> unscaled = referencedPixels(av, **reader, frame, scaledSize, rotation, choice, sequence, emitted);
		if (!unscaled)
			return std::move(unscaled.error());
		const double timeS = frame.best_effort_timestamp != AV_NOPTS_VALUE
			? static_cast<double>(frame.best_effort_timestamp - stream.startTicks) * secondsPerTick : -1;
		if (!onFrame(std::move(*unscaled), timeS))
			return Attempt{ cancelledFrame() };
		lastDeliveredIndex = index;
		return std::nullopt;
	};

	// The last frame that starts at or before the range's start, referenced: the range's first, known once a later one or the end of the video follows.
	// Its duration does not tell: it can end before the next frame starts (Matroska's whole milliseconds, a gap), or after.
	AVFrame* held = range ? av.av_frame_alloc() : nullptr;
	const auto freeHeld = qScopeGuard([&] { av.av_frame_free(&held); });
	if (range && !held)
		return { failure(av, "allocation", AVERROR(ENOMEM)) };
	bool holding = false;

	int64_t previousEnd = stream.startTicks; // where a frame without a timestamp starts
	for (;;)
	{
		const AVFrame* frame = std::exchange(soughtFrame, nullptr);
		if (!frame)
		{
			std::expected<AVFrame*, Attempt> next = (*reader)->next();
			if (!next)
				return std::move(next.error());
			frame = *next;
		}
		int64_t start = 0;
		if (range && frame)
		{
			start = frame->best_effort_timestamp != AV_NOPTS_VALUE ? frame->best_effort_timestamp : previousEnd;
			previousEnd = start + std::max<int64_t>(frame->duration, 1);
			if (start <= rangeStart)
			{
				av.av_frame_unref(held);
				if (const int error = av.av_frame_ref(held, frame); error < 0)
					return { failure(av, "frame reference", error) };
				holding = true;
				continue;
			}
		}
		if (holding && framesInRange == 0)
		{
			if (std::optional<Attempt> failed = addFrame(*held))
				return std::move(*failed);
		}
		// With no frame in the range yet, this one is the video's first: a range before it gives it alone
		if (!frame || (range && start > rangeEnd && framesInRange > 0))
			break;
		if (std::optional<Attempt> failed = addFrame(*frame))
			return std::move(*failed);
	}
	if (framesInRange == 0)
		return (*reader)->endOfStream();
	return {};
}

// decode on each candidate in turn until one succeeds, the file opened again for each after the first: the attempt read its streams on and set their
// discard flags. A failure that is not the decoder's ends the tries. Returns the success, or the failure with every attempt's decoder and error joined.
DecodedFrame tryDecoders(const LibavLibraries& av, const QString& path, OpenedVideo video, const std::vector<DecoderChoice>& candidates,
	const std::function<bool()>& isCancelled, const std::function<Attempt(const OpenedVideo&, const DecoderChoice&)>& decode)
{
	const StreamInfo streamInfo = video.streamInfo;
	QStringList attempted, errors;
	for (size_t i = 0; i < candidates.size(); ++i)
	{
		if (cancelled(isCancelled))
			return cancelledFrame();
		const std::expected<OpenedVideo, QString> opened = i == 0 ? std::expected<OpenedVideo, QString>{ std::move(video) }
			: openVideo(av, path, streamInfo);
		if (!opened)
		{
			errors.push_back(QStringLiteral("reopening: ") + opened.error());
			break;
		}

		Attempt attempt = decode(*opened, candidates[i]);
		if (attempt.frame.error.isEmpty())
			return std::move(attempt.frame);

		attempted.push_back(decoderName(av, candidates[i]));
		errors.push_back(attempt.frame.error);
		if (!attempt.decoderFailed || i + 1 == candidates.size())
		{
			DecodedFrame failed = typedFailure(std::move(attempt.frame));
			failed.decoder = attempted.join(QStringLiteral(", then "));
			failed.error = errors.join(QStringLiteral("; then "));
			return failed;
		}
	}
	return { .decoder = attempted.join(QStringLiteral(", then ")), .failure = DecodeFailure::Other, .error = errors.join(QStringLiteral("; then ")) };
}

// Decoded in software only:
//   - interlaced H.264: a UHD 630's DXVA2 crashed FFmpeg on an interlaced AVCHD file decoded among other videos (docs/video-thumbnail-performance.md)
//   - MPEG-2: slower in hardware than in software on the RTX 3070, the UHD 630 and the GT 640M; faster only on the HD 3000
//     (docs/video-frame-extraction-performance.md)
bool decodesOnlyInSoftware(const AVCodecParameters& parameters)
{
	return (parameters.codec_id == AV_CODEC_ID_H264 && isInterlaced(parameters)) || parameters.codec_id == AV_CODEC_ID_MPEG2VIDEO;
}

// More than 8 bits per luma sample: from the pixel format, else for VP9 from the profile, which its parser gives without the pixel format
// (profiles 2 and 3 carry 10 or 12 bits). False when neither is known.
bool moreThan8Bits(const LibavLibraries& av, const AVCodecParameters& parameters)
{
	if (const AVPixFmtDescriptor* pixelFormat = av.av_pix_fmt_desc_get(static_cast<AVPixelFormat>(parameters.format)))
		return pixelFormat->comp[0].depth > 8;
	return parameters.codec_id == AV_CODEC_ID_VP9 && parameters.profile >= AV_PROFILE_VP9_2;
}

DecoderRoute routeFor(const LibavLibraries& av, const AVCodecParameters& parameters, const std::vector<const AVCodec*>& decoders)
{
	if (decodesOnlyInSoftware(parameters) || hardwareDecoders(av, decoders).empty())
		return DecoderRoute::SoftwareOnly;
	if (!softwareDecodes(decoders))
		return DecoderRoute::HardwareOnly;
	const bool heavyCodec = parameters.codec_id == AV_CODEC_ID_HEVC || parameters.codec_id == AV_CODEC_ID_VP9;
	if (heavyCodec && (std::min(parameters.width, parameters.height) > 1080 || moreThan8Bits(av, parameters)))
		return DecoderRoute::PrefersHardware;
	return DecoderRoute::Either;
}

// The kinds of decoder to try in turn, as decoding says
std::vector<DecoderKind> planKinds(const AVCodecParameters& parameters, const std::vector<const AVCodec*>& decoders, Decoding decoding)
{
	using enum DecoderKind;
	if (decodesOnlyInSoftware(parameters))
		return { Software };
	switch (decoding)
	{
	case Decoding::Software: return { Software };
	case Decoding::HardwareFirst: return { Hardware, Software };
	case Decoding::SoftwareFirst: return { softwareDecodes(decoders) ? Software : Hardware };
	}
	assert_and_return_unconditional_r("Unknown decoding", { Software });
}

// The video opened and the decoders to try for it, in order; or why not
struct DecoderPlan
{
	std::optional<OpenedVideo> video; // empty on failure
	std::vector<DecoderChoice> candidates;
	DecodedFrame failure;
};

DecoderPlan planDecoders(const LibavLibraries& av, const QString& path, StreamInfo streamInfo, Decoding decoding, const std::function<bool()>& isCancelled)
{
	if (!av.unavailableReason.isEmpty())
		return { .failure = { .failure = DecodeFailure::Unavailable, .error = av.unavailableReason } };
	if (cancelled(isCancelled))
		return { .failure = cancelledFrame() };
	auto video = openVideo(av, path, streamInfo);
	if (!video)
		return { .failure = { .failure = DecodeFailure::Other, .error = video.error() } };

	const AVCodecParameters& parameters = *video->stream().codecpar;
	const std::vector<const AVCodec*> decoders = decodersFor(av, parameters.codec_id);
	assert_and_return_r(!decoders.empty(), (DecoderPlan{ .failure = { .failure = DecodeFailure::Other, .error = QStringLiteral("no decoder") } }));
	std::vector<DecoderChoice> candidates;
	for (const DecoderKind kind : planKinds(parameters, decoders, decoding))
		std::ranges::move(decodersOfKind(av, decoders, kind), std::back_inserter(candidates));
	// FFmpeg's first when there is none of either: its failure is the report
	if (candidates.empty())
		candidates.push_back({ .decoder = decoders.front() });
	return { .video{ std::move(*video) }, .candidates = std::move(candidates) };
}

// decodeFrame and decodeExactFrames: the bundle decoded with each kind decoding names in turn, the frames decoded so far kept
std::expected<std::vector<DecodedFrame>, DecodedFrame> decodeBundle(const PacketBundle& bundle, QSize box, Decoding decoding,
	const std::function<bool()>& isCancelled)
{
	const LibavLibraries& av = loadLibavLibraries();
	const AVCodecParameters& parameters = *bundle.data().parameters;
	std::vector<DecodedFrame> frames;
	frames.reserve(bundle.frameCount());
	QStringList attempted, errors;
	DecodedFrame failed;
	for (const DecoderKind kind : planKinds(parameters, decodersFor(av, parameters.codec_id), decoding))
	{
		DecodedPackets decoded = decodePackets(bundle, frames.size(), box, kind, isCancelled);
		std::ranges::move(decoded.frames, std::back_inserter(frames));
		if (decoded.failure.error.isEmpty())
			return frames;
		if (!decoded.failure.decoder.isEmpty())
			attempted.push_back(decoded.failure.decoder);
		errors.push_back(decoded.failure.error);
		failed = std::move(decoded.failure);
		if (!decoded.otherKindMayDecode)
			break;
	}
	failed = typedFailure(std::move(failed));
	failed.decoder = attempted.join(QStringLiteral(", then "));
	failed.error = errors.join(QStringLiteral("; then "));
	return std::unexpected{ std::move(failed) };
}

DecodedFrame decodeFrameAt(const QString& path, FramePosition position, FrameTime time, QSize box, Decoding decoding,
	const std::function<bool()>& isCancelled)
{
	// A time in seconds comes from the player: see StreamInfo
	const StreamInfo streamInfo = std::holds_alternative<SecondsIntoVideo>(time) ? StreamInfo::Read : StreamInfo::SkippedWhenHeaderSuffices;
	const std::expected<PacketBundle, DecodedFrame> bundle = readPacketsAt(path, position, std::span{ &time, 1 }, streamInfo, isCancelled);
	if (!bundle)
		return bundle.error();
	std::expected<std::vector<DecodedFrame>, DecodedFrame> frames = decodeBundle(*bundle, box, decoding, isCancelled);
	if (!frames)
		return std::move(frames.error());
	return std::move(frames->front());
}

} // namespace

DecodedFrame decodeFrame(const QString& path, FramePosition position, FractionOfDuration time, QSize box, Decoding decoding,
	const std::function<bool()>& isCancelled)
{
	return decodeFrameAt(path, position, time, box, decoding, isCancelled);
}

DecodedFrame decodeFrame(const QString& path, FramePosition position, SecondsIntoVideo time, QSize box, Decoding decoding,
	const std::function<bool()>& isCancelled)
{
	return decodeFrameAt(path, position, time, box, decoding, isCancelled);
}

std::expected<std::vector<DecodedFrame>, DecodedFrame> decodeExactFrames(const QString& path, std::span<const FractionOfDuration> times, QSize box,
	Decoding decoding, const std::function<bool()>& isCancelled)
{
	const std::expected<PacketBundle, DecodedFrame> bundle = readPackets(path, FramePosition::Exact, times, isCancelled);
	if (!bundle)
		return std::unexpected{ bundle.error() };
	return decodeBundle(*bundle, box, decoding, isCancelled);
}

std::expected<PacketBundle, DecodedFrame> readPackets(const QString& path, FramePosition position, std::span<const FractionOfDuration> times,
	const std::function<bool()>& isCancelled)
{
	const std::vector<FrameTime> frameTimes(times.begin(), times.end());
	return readPacketsAt(path, position, frameTimes, StreamInfo::SkippedWhenHeaderSuffices, isCancelled);
}

std::expected<PacketBundle, DecodedFrame> readPackets(const QString& path, FramePosition position, std::span<const SecondsIntoVideo> times,
	const std::function<bool()>& isCancelled)
{
	const std::vector<FrameTime> frameTimes(times.begin(), times.end());
	// A time in seconds comes from the player: see StreamInfo
	return readPacketsAt(path, position, frameTimes, StreamInfo::Read, isCancelled);
}

DecoderRoute decoderRoute(const PacketBundle& bundle)
{
	const LibavLibraries& av = loadLibavLibraries();
	const AVCodecParameters& parameters = *bundle.data().parameters;
	return routeFor(av, parameters, decodersFor(av, parameters.codec_id));
}

DecodedPackets decodePackets(const PacketBundle& bundle, size_t firstFrame, QSize box, DecoderKind kind, const std::function<bool()>& isCancelled)
{
	const PacketBundle::Data& data = bundle.data();
	assert_and_return_r(firstFrame <= data.frames.size(), (DecodedPackets{ .failure = { .failure = DecodeFailure::Other, .error = QStringLiteral("invalid request") } }));
	DecodedPackets result;
	if (firstFrame == data.frames.size())
		return result;
	const LibavLibraries& av = loadLibavLibraries();
	if (kind == DecoderKind::Hardware && decodesOnlyInSoftware(*data.parameters))
		return { .failure = { .failure = DecodeFailure::Other, .error = QStringLiteral("interlaced H.264 and MPEG-2 decode in software") }, .otherKindMayDecode = true };
	const std::vector<DecoderChoice> candidates = decodersOfKind(av, decodersFor(av, data.parameters->codec_id), kind);
	if (candidates.empty())
		return { .failure = { .failure = DecodeFailure::Other,
			.error = kind == DecoderKind::Hardware ? QStringLiteral("no hardware decoder") : QStringLiteral("no software decoder") }, .otherKindMayDecode = true };

	QStringList attempted, errors;
	for (size_t i = 0; i < candidates.size(); ++i)
	{
		if (cancelled(isCancelled))
		{
			result.failure = cancelledFrame();
			return result;
		}
		Attempt attempt = decodeBundleFrames(av, data, firstFrame, box, candidates[i], isCancelled, result.frames);
		if (attempt.frame.error.isEmpty())
			return result;
		attempted.push_back(decoderName(av, candidates[i]));
		errors.push_back(attempt.frame.error);
		if (!attempt.decoderFailed || i + 1 == candidates.size())
		{
			result.failure = typedFailure(std::move(attempt.frame));
			result.failure.decoder = attempted.join(QStringLiteral(", then "));
			result.failure.error = errors.join(QStringLiteral("; then "));
			result.otherKindMayDecode = attempt.decoderFailed;
			return result;
		}
	}
	return result;
}

namespace {

// decodeFrames and decodeEveryNthFrame: decodeOne decodes on each planned decoder in turn, as tryDecoders tries them, adding to sequence.
// The stream info is read: their times count from the container's start, see StreamInfo.
FrameSequence decodeSequence(const LibavLibraries& av, const QString& path, Decoding decoding, const std::function<bool()>& isCancelled,
	const std::function<Attempt(const OpenedVideo& video, const DecoderChoice& choice, int rotation, FrameSequence& sequence)>& decodeOne)
{
	DecoderPlan plan = planDecoders(av, path, StreamInfo::Read, decoding, isCancelled);
	if (!plan.video)
		return { .failure = plan.failure.failure, .error = plan.failure.error };

	const int rotation = clockwiseRotation(av, *plan.video->stream().codecpar);
	FrameSequence sequence{ .rotation = rotation };
	const DecodedFrame result = tryDecoders(av, path, std::move(*plan.video), plan.candidates, isCancelled,
		[&](const OpenedVideo& video, const DecoderChoice& choice) { return decodeOne(video, choice, rotation, sequence); });
	if (!result.error.isEmpty())
		return { .rotation = rotation, .decoder = result.decoder, .failure = result.failure, .error = result.error };
	return sequence;
}

} // namespace

FrameSequence decodeFrames(const QString& path, double startS, double frameRate, int frameCount, QSize uprightSize, Decoding decoding,
	const std::function<bool(UnscaledFrame frame, int repeats)>& onFrame, const std::function<bool()>& isCancelled)
{
	assert_and_return_r(frameCount > 0 && frameRate > 0 && !uprightSize.isEmpty() && uprightSize.width() % 2 == 0 && uprightSize.height() % 2 == 0,
		(FrameSequence{ .failure = DecodeFailure::Other, .error = QStringLiteral("invalid request") }));
	const LibavLibraries& av = loadLibavLibraries();
	int deliveredPoints = 0;
	return decodeSequence(av, path, decoding, isCancelled,
		[&](const OpenedVideo& video, const DecoderChoice& choice, int rotation, FrameSequence& sequence) {
			const QSize storedSize = rotation % 180 != 0 ? uprightSize.transposed() : uprightSize;
			return decodeOpenedSequence(av, video, startS, frameRate, frameCount, storedSize, rotation, choice, onFrame, isCancelled, sequence,
				deliveredPoints);
		});
}

FrameSequence decodeEveryNthFrame(const QString& path, int frameStep, std::optional<TimeRange> range, Decoding decoding,
	const std::function<bool(UnscaledFrame frame, double timeS)>& onFrame, const std::function<bool()>& isCancelled)
{
	assert_and_return_r(frameStep > 0 && (!range || (range->startS >= 0 && range->endS >= range->startS)),
		(FrameSequence{ .failure = DecodeFailure::Other, .error = QStringLiteral("invalid request") }));
	const LibavLibraries& av = loadLibavLibraries();
	int64_t lastDeliveredIndex = -1;
	bool seekLandedLate = false;
	const auto decode = [&](bool seekToRange) {
		return decodeSequence(av, path, decoding, isCancelled,
			[&](const OpenedVideo& video, const DecoderChoice& choice, int rotation, FrameSequence& sequence) {
				return decodeOpenedEveryNth(av, video, frameStep, range, seekToRange, rotation, choice, onFrame, isCancelled, sequence, lastDeliveredIndex,
					seekLandedLate);
			});
	};
	FrameSequence sequence = decode(true);
	// No seek reached the range's start: the range is then found by decoding the file from its start, which reads every frame before it
	return seekLandedLate ? decode(false) : sequence;
}

} // namespace VideoDecoding
