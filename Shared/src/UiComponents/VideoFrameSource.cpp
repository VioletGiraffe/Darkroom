#include "UiComponents/VideoFrameSource.h"
#include "Core/IoThreadPool.h"
#include "VideoDecoding/VideoDecoding.h"
#include "compiler/compiler_warnings_control.h"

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
		FrameJob(QObject* context, std::function<void(ImageSource::Result)> done, QString path, QSize boxPx, qreal dpr, QByteArray fileType)
			: _delivery{ context, std::move(done) }
			, _path{ std::move(path) }
			, _boxPx{ boxPx }
			, _dpr{ dpr }
			, _fileType{ std::move(fileType) }
		{}

		AsyncDelivery<ImageSource::Result> _delivery;
		const QString _path;
		const QSize _boxPx;
		const qreal _dpr;
		const QByteArray _fileType;
	};

	void decodeFrameStage(const std::shared_ptr<FrameJob>& jobPtr)
	{
		FrameJob& job = *jobPtr;
		if (job._delivery.isCancelled())
			return;

		const auto isCancelled = [&job] { return job._delivery.isCancelled(); };
		VideoDecoding::DecodedFrame frame = VideoFrameSource::decodeTileFrame(job._path, job._boxPx, isCancelled).frame;
		if (frame.failure == VideoDecoding::DecodeFailure::Cancelled)
			return;

		if (frame.image.isNull())
		{
			qInfo().noquote() << "Video thumbnail failed:" << job._path << "-" << frame.decoder << "-" << frame.error;
			const QString error = frame.decoder.isEmpty() ? frame.error : QObject::tr("%1\nDecoders tried: %2").arg(frame.error, frame.decoder);
			job._delivery.deliver({ .error = error, .fileType = job._fileType }, jobPtr);
			return;
		}

		frame.image.setDevicePixelRatio(job._dpr);
		job._delivery.deliver({ .image = std::move(frame.image), .fileType = job._fileType }, jobPtr);
	}
} // anonymous namespace

VideoFrameSource::TileFrame VideoFrameSource::decodeTileFrame(const QString& path, QSize boxPx, const std::function<bool()>& isCancelled)
{
	using namespace VideoDecoding;
	TileFrame tile{ .frame = decodeFrame(path, FramePosition::KeyframeAtOrBefore, FRAME_POSITION, boxPx, Decoding::HardwareFirst, isCancelled) };
	if (tile.frame.failure == DecodeFailure::NoDuration)
	{
		tile.frame = decodeFrame(path, FramePosition::First, FractionOfDuration{ 0.0 }, boxPx, Decoding::HardwareFirst, isCancelled);
		tile.firstFrame = true;
	}
	return tile;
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
	auto job = std::make_shared<FrameJob>(context, std::move(done), _path, boxPx, dpr, _fileType);
	AsyncRequest request{ std::shared_ptr<AsyncDeliveryState>{ job, &job->_delivery } };
	IoThreadPool::enqueue(_path, [job] { decodeFrameStage(job); });
	return request;
}
