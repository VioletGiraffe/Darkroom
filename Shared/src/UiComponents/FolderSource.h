#pragma once

#include "Core/AsyncDelivery.h"
#include "UiComponents/ImageSource.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QColor>
#include <QSize>
#include <QString>
RESTORE_COMPILER_WARNINGS

#include <functional>
#include <optional>

// A folder drawn with thumbnails of its images and videos inside: 1, 2, 4 or 9 by the box's width, see pickFolderPreviewFiles.
// The folder is drawn closed until they load, and when there are none.
class FolderSource final {
public:
	// An empty path: a closed folder, nothing is read. color is the front's, the back is a darker shade of it.
	FolderSource(QString folder, const QColor& color);

	[[nodiscard]] std::optional<ImageSource::Result> renderNow(QSize box, qreal dpr) const;
	[[nodiscard]] AsyncRequest renderAsync(QSize box, qreal dpr, QObject* context, std::function<void(ImageSource::Result)> done) const;
	[[nodiscard]] bool roundsCorners() const { return false; }

private:
	QString _folder;
	QColor _color;
};
