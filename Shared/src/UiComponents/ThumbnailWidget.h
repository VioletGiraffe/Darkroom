#pragma once

#include "Core/AsyncDelivery.h"
#include "UiComponents/DragGestureHelper.h"
#include "UiComponents/FolderSource.h"
#include "UiComponents/IconSource.h"
#include "UiComponents/ImageFilesSource.h"
#include "UiComponents/ImageSource.h"
#include "UiComponents/VideoFrameSource.h"
#include "VideoDecoding/VideoDecoding.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QByteArray>
#include <QIcon>
#include <QImage>
#include <QPixmap>
#include <QSize>
#include <QString>
#include <QWidget>
RESTORE_COMPILER_WARNINGS

#include <functional>
#include <stdint.h>
#include <variant>

class QFontMetrics;
class QMimeData;

// Shows a source's image in a matte, with an optional frame, info row, caption, duration and film-strip treatment.
// Renders on paint, so only shown widgets load; a size or pixel-ratio change re-renders, keeping the old image until then.
class ThumbnailWidget final : public QWidget {
public:
	// Each alternative provides the members listed in ImageSource.h.
	using Source = std::variant<ImageFilesSource, IconSource, VideoFrameSource, FolderSource>;

	struct Options {
		QSize canvasSize;            // the image area; empty: follows the widget's size
		bool dynamicSizeHint = true; // the size hint tightens to the loaded image
		bool framed = true;          // false leaves only the matte
		bool filmStrip = false;      // perforated black bands above and below the image
		int captionPixelSize = 12;   // see captionPixelSizeFor()
		// A row above the caption, empty until the source has rendered: the image's full size, then infoRowFileSize when both fit,
		// with 2 decimals or as many as fit.
		// Only infoRowFileSize when the full size is unknown.
		bool infoRow = false;
		uint64_t infoRowFileSize = 0;
		bool showSourceDuration = false; // as setDuration() with each result's duration
		// Adds to the tooltip what rendering the source found: the file type, the full size and a video's properties.
		bool sourceDetailsInToolTip = false;
	};

	ThumbnailWidget(Source source, const QString& caption, const Options& options, QWidget* parent);

	// Clears the shown image; the new one renders on the next paint.
	void setSource(Source source);
	// Renders the source again, keeping the shown image until then. A rendering in progress finishes first.
	void reload();

	void setCaption(const QString& caption);

	// A video's length, shown over the image area's lower right corner; none when not positive
	void setDuration(int64_t ms);

	// Maps each result's file type to the icon drawn at the right end of the info row, or of the caption without one; a null icon draws none.
	using FileTypeIconLookup = QIcon (*)(const QByteArray& fileType);
	void setFileTypeIconLookup(FileTypeIconLookup lookup);

	// Called on a double-click. Without a handler a double-click does nothing.
	void setOnActivatedCallback(std::function<void()> handler);

	// Drags the file as a URL; empty: no drag, so the surrounding view can drive one instead.
	void setDragFilePath(const QString& path);

	QSize sizeHint() const override;

	// The caption text size for a tile of this width, within limits. The rows below the image, the file type icon and the duration scale with it.
	[[nodiscard]] static int captionPixelSizeFor(int tileWidth);
	// The widget's extent around its image area: the frame's margins, the info row and the caption
	[[nodiscard]] static QSize chromeSize(const Options& options, bool captioned);

	// Exposed so MediaItemWidget can keep its corner badge clear of proportional film bands.
	[[nodiscard]] static int filmStripBandHeight(int imageAreaHeight);
	// The smallest image area height that leaves at least frameHeight between the film bands
	[[nodiscard]] static int filmStripAreaHeight(int frameHeight);

protected:
	bool event(QEvent* event) override;
	void mouseDoubleClickEvent(QMouseEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void paintEvent(QPaintEvent* /*event*/) override;

private:
	void applyStyleSettings();

	[[nodiscard]] int textRowsHeight() const; // of the info row and the caption
	// The load error, the owner's tooltip as plain text, then the source's details if the options ask for them
	[[nodiscard]] QString composedToolTip() const;
	[[nodiscard]] QString infoRowText(const QFontMetrics& metrics, int maxWidth) const;
	[[nodiscard]] QSize currentImageArea() const;
	[[nodiscard]] QSize imageAreaBounds() const;
	[[nodiscard]] QSize renderBox() const;

	// Whether the shown or pending image was requested for this box and ratio.
	[[nodiscard]] bool isRenderedFor(QSize box, qreal dpr) const;
	// Renders at once when the source can, else after the widget stays visible for a dwell.
	void renderIfStale();
	void startAsyncRender();
	void applyResult(ImageSource::Result result);

private:
	Source _source;
	const Options _options;
	QString _caption;
	int64_t _durationMs = -1;

	QImage _image;
	QSize _fullImageSize; // empty when unknown
	QByteArray _fileType; // empty when unknown
	VideoDecoding::VideoProperties _video;
	QString _errorMessage;
	bool _nothingToShow = false;

	FileTypeIconLookup _fileTypeIconLookup = nullptr;
	QIcon _fileTypeIcon;
	QPixmap _fileTypePixmap; // _fileTypeIcon at a native size for the current pixel ratio

	QSize _renderedBox; // empty: nothing requested yet
	qreal _renderedDpr = 0.0;
	AsyncRequest _request;
	bool _rendering = false; // _request has not delivered yet
	bool _reloadWhenRendered = false;
	bool _loadArmed = false;

	DragGestureHelper _dragHelper;
	std::function<QMimeData*()> _dragMimeDataFactory;

	std::function<void()> _onActivated;
};
