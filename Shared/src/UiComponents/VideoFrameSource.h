#pragma once

#include "Core/AsyncDelivery.h"
#include "UiComponents/ImageSource.h"
#include "VideoDecoding/VideoDecoding.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <functional>
#include <optional>

// A video's keyframe at or before 10% of its duration, or its first frame when the file gives no duration.
// When no frame decodes, the result carries why: the decoders' errors, or why FFmpeg's libraries are unusable.
// The size and the duration come with either result, once the file was read.
class VideoFrameSource final {
public:
	// fileType: the video's type, reported in every result
	VideoFrameSource(QString path, QByteArray fileType);

	[[nodiscard]] std::optional<ImageSource::Result> renderNow(QSize box, qreal dpr) const;
	[[nodiscard]] AsyncRequest renderAsync(QSize box, qreal dpr, QObject* context, std::function<void(ImageSource::Result)> done) const;
	[[nodiscard]] bool roundsCorners() const { return true; }

	struct TileFrame
	{
		VideoDecoding::DecodedFrame frame;
		VideoDecoding::VideoProperties properties; // as RequestedFrames'
		bool firstFrame = false; // the file gives no duration
	};
	// The frame a tile shows, decoded as the tiles decode it (DecodeDispatcher.h), waiting for the result; boxPx in physical pixels.
	// Never call it on an IoThreadPool or cpuThreadPool() thread: see dispatchDecodeAndWait.
	[[nodiscard]] static TileFrame decodeTileFrame(const QString& path, QSize boxPx, const std::function<bool()>& isCancelled);

private:
	QString _path;
	QByteArray _fileType;
};
