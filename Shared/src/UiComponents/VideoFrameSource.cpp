#include "UiComponents/VideoFrameSource.h"
#include "Core/IoThreadPool.h"
#include "UiComponents/IconSource.h"
#include "VideoDecoding/VideoDecoding.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QDebug>
#include <QImage>
#include <QtMath>
RESTORE_COMPILER_WARNINGS

#include <memory>
#include <utility>

static constexpr double FRAME_POSITION = 0.1; // of the duration

namespace {
	// Shared lifetime spans the decode and the AsyncRequest. Immutable after posting except the delivery's own state.
	struct FrameJob {
		FrameJob(QObject* context, std::function<void(ImageSource::Result)> done, QString path, QSize boxPx, qreal dpr, QImage fallbackIcon, QByteArray fileType)
			: _delivery{ context, std::move(done) }
			, _path{ std::move(path) }
			, _boxPx{ boxPx }
			, _dpr{ dpr }
			, _fallbackIcon{ std::move(fallbackIcon) }
			, _fileType{ std::move(fileType) }
		{}

		AsyncDelivery<ImageSource::Result> _delivery;
		const QString _path;
		const QSize _boxPx;
		const qreal _dpr;
		const QImage _fallbackIcon; // a QImage, not the QIcon: the job may be destroyed on the worker
		const QByteArray _fileType;
	};

	void decodeFrameStage(const std::shared_ptr<FrameJob>& jobPtr)
	{
		FrameJob& job = *jobPtr;
		if (job._delivery.isCancelled())
			return;

		using namespace VideoDecoding;
		DecodedFrame frame = decodeFrame(job._path, FramePosition::KeyframeAtOrBefore, FRAME_POSITION, job._boxPx, Decoding::HardwareFirst);
		if (frame.failure == DecodeFailure::NoDuration)
			frame = decodeFrame(job._path, FramePosition::First, 0.0, job._boxPx, Decoding::HardwareFirst);

		QImage image = std::move(frame.image);
		if (image.isNull())
		{
			qInfo().noquote() << "Video thumbnail failed:" << job._path << "-" << frame.decoder << "-" << frame.error;
			image = job._fallbackIcon;
		}
		else
			image.setDevicePixelRatio(job._dpr);
		job._delivery.deliver({ .image = std::move(image), .fileType = job._fileType }, jobPtr);
	}
} // anonymous namespace

VideoFrameSource::VideoFrameSource(QString path, QIcon icon, QByteArray fileType)
	: _path{ std::move(path) }, _icon{ std::move(icon) }, _fileType{ std::move(fileType) }
{
}

std::optional<ImageSource::Result> VideoFrameSource::renderNow(QSize box, qreal dpr) const
{
	// The first call loads the libraries, once for the process
	if (!VideoDecoding::unavailableReason().isEmpty())
		return IconSource{ _icon, _fileType }.renderNow(box, dpr);
	return std::nullopt;
}

AsyncRequest VideoFrameSource::renderAsync(QSize box, qreal dpr, QObject* context, std::function<void(ImageSource::Result)> done) const
{
	// Floored: the delivered logical size must not exceed the box
	const QSize boxPx{ qFloor(box.width() * dpr), qFloor(box.height() * dpr) };
	// Rendered here: QIcon and QPixmap are GUI-thread only
	QImage fallbackIcon = IconSource{ _icon }.renderNow(box, dpr)->image;
	auto job = std::make_shared<FrameJob>(context, std::move(done), _path, boxPx, dpr, std::move(fallbackIcon), _fileType);
	AsyncRequest request{ std::shared_ptr<AsyncDeliveryState>{ job, &job->_delivery } };
	IoThreadPool::enqueue(_path, [job] { decodeFrameStage(job); });
	return request;
}
