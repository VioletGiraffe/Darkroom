#include "UiComponents/VideoFrameSource.h"
#include "VideoDecoding/DecodeDispatcher.h"
#include "compiler/compiler_warnings_control.h"
#include "threading/call_and_wait.h"

DISABLE_COMPILER_WARNINGS
#include <QDebug>
#include <QImage>
#include <QObject>
#include <QtMath>
RESTORE_COMPILER_WARNINGS

#include <memory>
#include <utility>

static constexpr VideoDecoding::FractionOfDuration FRAME_POSITION{ 0.1 };

namespace {
	// Shared lifetime spans the decode and the AsyncRequest. Immutable after posting except the delivery's own state.
	struct FrameJob {
		FrameJob(QObject* context, std::function<void(ImageSource::Result)> done, QString path, qreal dpr, QByteArray fileType)
			: _delivery{ context, std::move(done) }
			, _path{ std::move(path) }
			, _dpr{ dpr }
			, _fileType{ std::move(fileType) }
		{}

		AsyncDelivery<ImageSource::Result> _delivery;
		const QString _path;
		const qreal _dpr;
		const QByteArray _fileType;
	};

	// The keyframe at or before FRAME_POSITION, or with firstFrame the first frame; a NoDuration failure retries with firstFrame
	void dispatchTileDecode(const QString& path, QSize boxPx, bool firstFrame, std::function<bool()> isCancelled,
		std::function<void(VideoFrameSource::TileFrame)> onDone)
	{
		using namespace VideoDecoding;
		FrameRequest request{ .path = path, .position = firstFrame ? FramePosition::First : FramePosition::KeyframeAtOrBefore,
			.times{ firstFrame ? FractionOfDuration{ 0.0 } : FRAME_POSITION }, .box = boxPx, .isCancelled = isCancelled, .yieldsToOperations = true,
			.ahead = firstFrame };
		dispatchDecode(std::move(request), [path, boxPx, firstFrame, isCancelled, onDone = std::move(onDone)](RequestedFrames decoded) {
			DecodedFrame frame = decoded.frames.empty() ? std::move(decoded.failure) : std::move(decoded.frames.front());
			if (!firstFrame && frame.failure == DecodeFailure::NoDuration)
				return dispatchTileDecode(path, boxPx, true, isCancelled, onDone);
			onDone({ .frame = std::move(frame), .properties = std::move(decoded.properties), .firstFrame = firstFrame });
		});
	}

	void deliverTileFrame(const std::shared_ptr<FrameJob>& jobPtr, VideoFrameSource::TileFrame tile)
	{
		FrameJob& job = *jobPtr;
		VideoDecoding::DecodedFrame& frame = tile.frame;
		if (frame.failure == VideoDecoding::DecodeFailure::Cancelled)
		{
			// Not delivered when the tile cancelled: then an operation reserved the file
			job._delivery.deliver({ .state = ImageSource::ResultState::Blocked }, jobPtr);
			return;
		}

		ImageSource::Result result{ .fileType = job._fileType, .fullSize = tile.properties.frameSize, .durationMs = tile.properties.durationMs() };
		if (frame.image.isNull())
		{
			qInfo().noquote() << "Video thumbnail failed:" << job._path << "-" << frame.decoder << "-" << frame.error;
			result.error = frame.decoder.isEmpty() ? frame.error : QObject::tr("%1\nDecoders tried: %2").arg(frame.error, frame.decoder);
		}
		else
		{
			result.image = std::move(frame.image);
			result.image.setDevicePixelRatio(job._dpr);
		}
		job._delivery.deliver(std::move(result), jobPtr);
	}
} // anonymous namespace

VideoFrameSource::TileFrame VideoFrameSource::decodeTileFrame(const QString& path, QSize boxPx, const std::function<bool()>& isCancelled)
{
	return callAndWait<TileFrame>([&](auto onDone) { dispatchTileDecode(path, boxPx, false, isCancelled, std::move(onDone)); });
}

VideoFrameSource::VideoFrameSource(QString path, QByteArray fileType)
	: _path{ std::move(path) }, _fileType{ std::move(fileType) }
{
}

std::optional<ImageSource::Result> VideoFrameSource::renderNow(QSize /*box*/, qreal /*dpr*/) const
{
	// The first call loads the libraries, once for the process
	if (const QString reason = VideoDecoding::unavailableReason(); !reason.isEmpty())
		return ImageSource::Result{ .error = reason, .fileType = _fileType };
	return std::nullopt;
}

AsyncRequest VideoFrameSource::renderAsync(QSize box, qreal dpr, QObject* context, std::function<void(ImageSource::Result)> done) const
{
	// Floored: the delivered logical size must not exceed the box
	const QSize boxPx{ qFloor(box.width() * dpr), qFloor(box.height() * dpr) };
	auto job = std::make_shared<FrameJob>(context, std::move(done), _path, dpr, _fileType);
	AsyncRequest request{ std::shared_ptr<AsyncDeliveryState>{ job, &job->_delivery } };
	dispatchTileDecode(_path, boxPx, false, [job] { return job->_delivery.isCancelled(); },
		[job](TileFrame tile) { deliverTileFrame(job, std::move(tile)); });
	return request;
}
