#pragma once

#include "Core/AsyncDelivery.h"
#include "UiComponents/ImageSource.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QIcon>
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <optional>

// A video's keyframe at or before 10% of its duration, or its first frame when the file gives no duration.
// Shows the file icon, as IconSource does, when no frame decodes.
class VideoFrameSource final {
public:
	// fileType: the video's type, reported in every result
	VideoFrameSource(QString path, QIcon icon, QByteArray fileType);

	[[nodiscard]] std::optional<ImageSource::Result> renderNow(QSize box, qreal dpr) const;
	[[nodiscard]] AsyncRequest renderAsync(QSize box, qreal dpr, QObject* context, std::function<void(ImageSource::Result)> done) const;
	[[nodiscard]] bool roundsCorners() const { return true; }

private:
	QString _path;
	QIcon _icon;
	QByteArray _fileType;
};
