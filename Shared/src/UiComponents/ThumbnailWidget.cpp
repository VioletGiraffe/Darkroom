#include "UiComponents/ThumbnailWidget.h"
#include "MediaDetails.h"
#include "Theme/Theme.h"
#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "qtcore_helpers/displayformatting.hpp"
#include "utils/painterutils.h"

DISABLE_COMPILER_WARNINGS
#include <QColor>
#include <QCoreApplication>
#include <QFont>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPolygonF>
#include <QStringList>
#include <QTextDocument> // Qt::mightBeRichText, Qt::convertFromPlainText
#include <QTimer>
#include <QToolTip>
#include <QUrl>
#include <QtMath>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <functional>
#include <initializer_list>
#include <optional>
#include <utility>
#include <variant>

static constexpr int MIN_FILE_TYPE_ICON_SIDE = 16; // logical; the smallest native size of the icons
static constexpr int FILE_TYPE_ICON_GAP = 3;

// QWidget does not derive contentsMargins from QSS border/padding; mirror the central sheet manually.
static constexpr int THUMBNAIL_BORDER_WIDTH = 1;
static constexpr int THUMBNAIL_PADDING = 2;
static constexpr int FRAMED_MARGIN = THUMBNAIL_BORDER_WIDTH + THUMBNAIL_PADDING;

// Avoid reading cards merely flicked past during scrolling.
static constexpr std::chrono::milliseconds LOAD_DWELL{ 100 };
static constexpr std::chrono::seconds BLOCKED_RETRY_INTERVAL{ 1 };

namespace {
	// Runs every card's dwell on one coarse timer: a precise timer per card exceeds Windows' multimedia timer limit.
	// The dwell is constant, so entries are queued in deadline order.
	class LoadDwellQueue {
	public:
		static LoadDwellQueue& instance()
		{
			static LoadDwellQueue queue;
			return queue;
		}

		// Calls callback after the dwell unless context is destroyed first.
		void schedule(QObject* context, std::function<void()> callback)
		{
			_entries.push_back({ context, Clock::now() + LOAD_DWELL, std::move(callback) });
			if (!timer().isActive())
				startTimerForFront();
		}

	private:
		using Clock = std::chrono::steady_clock;

		struct Entry {
			QPointer<QObject> context;
			Clock::time_point deadline;
			std::function<void()> callback;
		};

		QTimer& timer()
		{
			if (!_timer)
			{
				_timer = new QTimer(qApp);
				_timer->setSingleShot(true);
				_timer->setTimerType(Qt::CoarseTimer);
				QObject::connect(_timer, &QTimer::timeout, _timer, [this] { runDueEntries(); });
			}
			return *_timer;
		}

		void runDueEntries()
		{
			const Clock::time_point now = Clock::now();
			while (!_entries.empty() && _entries.front().deadline <= now)
			{
				const Entry entry = std::move(_entries.front());
				_entries.pop_front();
				if (entry.context)
					entry.callback();
			}

			if (!_entries.empty())
				startTimerForFront();
		}

		void startTimerForFront()
		{
			const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(_entries.front().deadline - Clock::now());
			timer().start(std::max(remaining, std::chrono::milliseconds{ 0 }));
		}

	private:
		std::deque<Entry> _entries;
		QPointer<QTimer> _timer; // owned by qApp
	};

	// The largest of the icon's native sizes within side logical pixels, unscaled: scaling blurs hand-tuned pixels.
	// Null when every native size is larger.
	QPixmap nativeIconPixmap(const QIcon& icon, int side, qreal dpr)
	{
		const int deviceSide = qFloor(side * dpr);
		QSize best;
		for (const QSize& size : icon.availableSizes())
		{
			if (size.width() <= deviceSide && size.height() <= deviceSide && size.width() > best.width())
				best = size;
		}
		if (best.isEmpty())
			return {};

		QPixmap pixmap = icon.pixmap(best, 1.0);
		pixmap.setDevicePixelRatio(dpr);
		return pixmap;
	}

	// One row below the image: the info row or the caption
	int textRowHeight(int captionPixelSize)
	{
		return qRound(captionPixelSize * 20 / 12.0);
	}

	int textRowsHeight(const ThumbnailWidget::Options& options, bool captioned)
	{
		return ((options.infoRow ? 1 : 0) + (captioned ? 1 : 0)) * textRowHeight(options.captionPixelSize);
	}

	// Only the bands are filled: the frame area between them shows the widget's background, so text there keeps the theme's color.
	void paintFilmBands(QPainter& painter, const QRect& imageArea, int bandHeight)
	{
		const int matteRadius = Theme::current().metrics.thumbnailMatteRadius;
		const QRect topBand(imageArea.left(), imageArea.top(), imageArea.width(), bandHeight);
		const QRect bottomBand(imageArea.left(), imageArea.bottom() + 1 - bandHeight, imageArea.width(), bandHeight);

		const int holeHeight = qMax(3, bandHeight * 40 / 100);
		const int holeWidth  = qMax(4, holeHeight * 14 / 10);
		const int pitch      = holeWidth * 14 / 5;
		const int count      = qMax(2, imageArea.width() / pitch);
		const int cell       = imageArea.width() / count;
		const int radius     = qMax(1, holeHeight / 3);
		const int topY       = imageArea.top() + (bandHeight - holeHeight) / 2;
		const int bottomY    = imageArea.bottom() - bandHeight + (bandHeight - holeHeight) / 2;

		painter.save();
		painter.setRenderHint(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);
		painter.setBrush(QColor(18, 18, 18));
		// The film's rounded outline, clipped to each band: cheaper per paint than a path subtraction
		for (const QRect& band : { topBand, bottomBand })
		{
			painter.setClipRect(band);
			painter.drawRoundedRect(imageArea, matteRadius, matteRadius);
		}
		painter.setClipping(false);
		painter.setBrush(QColor(233, 231, 225));   // film base showing through the perforations - warm off-white, fixed in both themes
		for (int i = 0; i < count; ++i)
		{
			const int x = imageArea.left() + i * cell + (cell - holeWidth) / 2;
			painter.drawRoundedRect(QRect(x, topY, holeWidth, holeHeight), radius, radius);
			painter.drawRoundedRect(QRect(x, bottomY, holeWidth, holeHeight), radius, radius);
		}
		painter.restore();
	}

	// A translucent pill with a play triangle and the text, in the lower right corner of area
	void paintDurationPill(QPainter& painter, const QRect& area, const QString& text, int captionPixelSize)
	{
		const auto scaled = [&](int sizeAtDefaultCaption) { return qRound(sizeAtDefaultCaption * captionPixelSize / 12.0); };
		const int margin = scaled(4), horizontalPadding = scaled(6), verticalPadding = scaled(3), gap = scaled(4), radius = scaled(5);

		painter.save();
		QFont font = painter.font();
		font.setPixelSize(captionPixelSize - 1);
		painter.setFont(font);
		const QFontMetrics metrics = painter.fontMetrics();
		const int triangleHeight = qRound(metrics.ascent() * 0.62);
		const int triangleWidth = qRound(triangleHeight * 0.85);
		const int textWidth = roundedUpTextWidth(font, text);

		QRect pill({}, QSize(2 * horizontalPadding + triangleWidth + gap + textWidth, metrics.height() + 2 * verticalPadding));
		pill.moveBottomRight(area.bottomRight() - QPoint(margin, margin));

		painter.setRenderHint(QPainter::Antialiasing);
		painter.setPen(Qt::NoPen);
		painter.setBrush(QColor(0, 0, 0, 128));
		painter.drawRoundedRect(pill, radius, radius);

		const QColor foreground(255, 255, 255, 245);
		const double left = pill.left() + horizontalPadding;
		const double centerY = pill.top() + pill.height() / 2.0;
		painter.setBrush(foreground);
		painter.drawPolygon(QPolygonF{ { left, centerY - triangleHeight / 2.0 }, { left, centerY + triangleHeight / 2.0 }, { left + triangleWidth, centerY } });

		painter.setPen(foreground);
		painter.drawText(pill.adjusted(horizontalPadding + triangleWidth + gap, 0, -horizontalPadding, 0), Qt::AlignVCenter | Qt::AlignLeft, text);
		painter.restore();
	}

} // anonymous namespace

ThumbnailWidget::ThumbnailWidget(Source source, const QString& caption, const Options& options, QWidget* parent)
	: QWidget(parent), _source{ std::move(source) }, _options{ options }, _caption{ caption }
{
	applyStyleSettings();
}

void ThumbnailWidget::setSource(Source source)
{
	_request = {};
	_rendering = false;
	_source = std::move(source);
	_image = {};
	_fullImageSize = {};
	_fileType.clear();
	_video = {};
	_errorMessage.clear();
	_nothingToShow = false;
	if (_options.showSourceDuration)
		_durationMs = -1;
	_fileTypeIcon = {};
	_fileTypePixmap = {};
	_renderedBox = {};
	_renderedDpr = 0.0;
	updateGeometry();
	update();
}

void ThumbnailWidget::reload()
{
	if (_rendering)
	{
		_reloadWhenRendered = true;
		return;
	}
	_renderedBox = {};
	update();
}

void ThumbnailWidget::setCaption(const QString& caption)
{
	if (_caption == caption)
		return;

	_caption = caption;
	update();
}

void ThumbnailWidget::setDuration(int64_t ms)
{
	if (_durationMs == ms)
		return;

	_durationMs = ms;
	update();
}

void ThumbnailWidget::setFileTypeIconLookup(FileTypeIconLookup lookup)
{
	_fileTypeIconLookup = lookup;
}

int ThumbnailWidget::textRowsHeight() const
{
	return ::textRowsHeight(_options, !_caption.isEmpty());
}

QSize ThumbnailWidget::currentImageArea() const
{
	const QRect c = contentsRect();
	return QSize(c.width(), c.height() - textRowsHeight());
}

QSize ThumbnailWidget::imageAreaBounds() const
{
	return _options.canvasSize.isEmpty() ? currentImageArea() : _options.canvasSize;
}

QSize ThumbnailWidget::renderBox() const
{
	const QSize bounds = imageAreaBounds();
	// Film frames render between the bands while the bounds retain the full card footprint.
	if (_options.filmStrip)
		return QSize(bounds.width(), qMax(1, bounds.height() - 2 * filmStripBandHeight(bounds.height())));
	return bounds;
}

int ThumbnailWidget::filmStripBandHeight(int imageAreaHeight)
{
	// Scale with zoom but cap the bands at both extremes.
	return qBound(7, imageAreaHeight / 11, 18);
}

int ThumbnailWidget::filmStripAreaHeight(int frameHeight)
{
	// Searched: the frame height left between the bands is not monotonic in the area height
	int areaHeight = frameHeight;
	while (areaHeight - 2 * filmStripBandHeight(areaHeight) < frameHeight)
		++areaHeight;
	return areaHeight;
}

bool ThumbnailWidget::isRenderedFor(QSize box, qreal dpr) const
{
	return box == _renderedBox && qFuzzyCompare(dpr, _renderedDpr);
}

void ThumbnailWidget::renderIfStale()
{
	const QSize box = renderBox();
	const qreal dpr = devicePixelRatioF();
	if (box.isEmpty() || isRenderedFor(box, dpr))
		return;

	if (std::optional<ImageSource::Result> result = std::visit([&](const auto& source) { return source.renderNow(box, dpr); }, _source))
	{
		if (result->state != ImageSource::ResultState::Provisional)
		{
			_request = {};
			_rendering = false;
			_renderedBox = box;
			_renderedDpr = dpr;
			applyResult(std::move(*result));
			updateGeometry();
			return;
		}

		if (_image.isNull())
		{
			applyResult(std::move(*result));
			updateGeometry();
		}
	}

	if (_loadArmed)
		return;

	_loadArmed = true;
	LoadDwellQueue::instance().schedule(this, [this] {
		_loadArmed = false;
		if (!visibleRegion().isEmpty())
			startAsyncRender();
	});
}

void ThumbnailWidget::startAsyncRender()
{
	const QSize box = renderBox();
	const qreal dpr = devicePixelRatioF();
	if (box.isEmpty() || isRenderedFor(box, dpr))
		return;

	_renderedBox = box;
	_renderedDpr = dpr;
	_rendering = true;
	_reloadWhenRendered = false;
	auto done = [this](ImageSource::Result result) {
		_rendering = false;
		if (result.state == ImageSource::ResultState::Blocked)
		{
			_renderedBox = {};
			// Coarse for the reason LoadDwellQueue is: a move blocks many cards at once
			QTimer::singleShot(BLOCKED_RETRY_INTERVAL, Qt::CoarseTimer, this, [this] { update(); });
			return;
		}
		if (_reloadWhenRendered)
			_renderedBox = {};
		applyResult(std::move(result));
		updateGeometry();
		update();
	};
	_request = std::visit([&](const auto& source) { return source.renderAsync(box, dpr, this, std::move(done)); }, _source);
}

void ThumbnailWidget::applyResult(ImageSource::Result result)
{
	_nothingToShow = result.image.isNull() && result.error.isEmpty();
	_image = std::move(result.image);
	_fullImageSize = result.fullSize;
	_fileType = std::move(result.fileType);
	_video = std::move(result.video);
	_errorMessage = std::move(result.error);
	if (_options.showSourceDuration)
		_durationMs = _video.durationMs();
	_fileTypeIcon = _fileTypeIconLookup ? _fileTypeIconLookup(_fileType) : QIcon{};
	_fileTypePixmap = {};
}

bool ThumbnailWidget::event(QEvent* event)
{
	if (event->type() == QEvent::ToolTip)
	{
		if (const QString text = composedToolTip(); !text.isEmpty())
		{
			QToolTip::showText(static_cast<QHelpEvent*>(event)->globalPos(), text, this);
			return true;
		}
	}
	return QWidget::event(event);
}

QString ThumbnailWidget::composedToolTip() const
{
	QStringList lines;
	if (const QString ownerToolTip = toolTip(); !ownerToolTip.isEmpty())
		lines.push_back(ownerToolTip);
	if (_options.sourceDetailsInToolTip)
	{
		if (!_fileType.isEmpty())
			lines.push_back(MediaDetails::line(tr("Format"), QString::fromLatin1(_fileType).toUpper()));
		if (!_fullImageSize.isEmpty())
			lines.push_back(MediaDetails::line(tr("Dimensions"), MediaDetails::dimensionsText(_fullImageSize)));
		lines += MediaDetails::videoLines(_video);
	}

	QStringList sections;
	if (!_errorMessage.isEmpty())
		sections.push_back(tr("Failed to load:\n%1").arg(_errorMessage));
	if (!lines.empty())
		sections.push_back(lines.join(u'\n'));
	const QString text = sections.join(QStringLiteral("\n\n"));
	// QToolTip would render a file name such as "a&lt;b.jpg" or "<b>.jpg" as HTML
	return Qt::mightBeRichText(text) ? Qt::convertFromPlainText(text) : text;
}

void ThumbnailWidget::setOnActivatedCallback(std::function<void()> handler)
{
	_onActivated = std::move(handler);
}

void ThumbnailWidget::setDragFilePath(const QString& path)
{
	if (path.isEmpty())
	{
		_dragMimeDataFactory = {};
		return;
	}

	_dragMimeDataFactory = [path] {
		auto* mime = new QMimeData();
		mime->setUrls({ QUrl::fromLocalFile(path) });
		return mime;
	};
}

QSize ThumbnailWidget::sizeHint() const
{
	if (!_options.dynamicSizeHint)
		return _options.canvasSize.isEmpty() ? QWidget::sizeHint() : _options.canvasSize;

	// Dynamic consumers tighten after load; QListWidget callers must update their cached item hint themselves.
	const QSize imageArea = _image.isNull() ? imageAreaBounds() : _image.deviceIndependentSize().toSize();
	return imageArea + chromeSize(_options, !_caption.isEmpty());
}

int ThumbnailWidget::captionPixelSizeFor(int tileWidth)
{
	// 12 px on 109 to 180 px tiles, tuned with the default Windows font
	// The square root: a wider tile gets both larger text and more of the name
	const double nearestTunedWidth = qBound(109, tileWidth, 180);
	return qBound(10, qRound(12 * std::sqrt(tileWidth / nearestTunedWidth)), 17);
}

QSize ThumbnailWidget::chromeSize(const Options& options, bool captioned)
{
	const int margins = options.framed ? 2 * FRAMED_MARGIN : 0;
	return { margins, margins + ::textRowsHeight(options, captioned) };
}

void ThumbnailWidget::mouseDoubleClickEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton && _onActivated)
		_onActivated();

	QWidget::mouseDoubleClickEvent(event);
}

void ThumbnailWidget::mousePressEvent(QMouseEvent* event)
{
	_dragHelper.mousePressed(event);
	QWidget::mousePressEvent(event);
}

void ThumbnailWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (_dragMimeDataFactory)
	{
		if (_dragHelper.tryStartDrag(this, event, _dragMimeDataFactory, Qt::CopyAction))
			return;
	}
	QWidget::mouseMoveEvent(event);
}

void ThumbnailWidget::paintEvent(QPaintEvent*)
{
	// Rendering waits for paint: only shown widgets load, and a parentless card's pixel ratio is stale until shown.
	renderIfStale();

	QPainter painter(this);

	const QRect content = contentsRect();
	const QRect imageArea(content.left(), content.top(), content.width(), content.height() - textRowsHeight());

	const int bandHeight = _options.filmStrip ? filmStripBandHeight(imageArea.height()) : 0;
	const QRect frameArea = imageArea.adjusted(0, bandHeight, 0, -bandHeight);

	if (!_image.isNull())
	{
		// Blit 1:1 so sizing mistakes remain visible; only transient oversize during rerender scales down.
		const QSizeF imageLogical = _image.deviceIndependentSize();
		const bool fits = imageLogical.width() <= imageArea.width() && imageLogical.height() <= imageArea.height();
		QRectF r(QPointF(0, 0), fits ? imageLogical : imageLogical.scaled(imageArea.size(), Qt::KeepAspectRatio));
		r.moveCenter(QRectF(imageArea).center());
		if (fits)
			r.moveTopLeft(snappedToDevicePixel(painter, r.topLeft()));

		const auto blit = [&] {
			if (fits)
				painter.drawImage(r.topLeft(), _image);
			else
			{
				painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
				painter.drawImage(r, _image);
			}
		};

		// Film frames keep square corners between the bands.
		if (_options.filmStrip || !std::visit([](const auto& source) { return source.roundsCorners(); }, _source))
			blit();
		else
		{
			// QSS border-radius does not clip custom painting, so clip the image explicitly to the matte.
			painter.save();
			QPainterPath roundedImage;
			const int matteRadius = Theme::current().metrics.thumbnailMatteRadius;
			roundedImage.addRoundedRect(r, matteRadius, matteRadius);
			painter.setRenderHint(QPainter::Antialiasing);
			painter.setClipPath(roundedImage);
			blit();
			painter.restore();
		}
	}
	else if (!_errorMessage.isEmpty())
		painter.drawText(frameArea, Qt::AlignCenter | Qt::TextWordWrap, tr("Failed to load")); // the error itself is in the tooltip
	else if (_nothingToShow)
		painter.drawText(frameArea, Qt::AlignCenter, tr("No preview"));
	else
		painter.drawText(frameArea, Qt::AlignCenter, tr("Loading..."));

	// Over the image: a transient oversized image is scaled to the whole image area
	if (_options.filmStrip)
		paintFilmBands(painter, imageArea, bandHeight);

	if (_durationMs > 0)
		paintDurationPill(painter, frameArea, millisecondsToClockString(_durationMs), _options.captionPixelSize);

	const int rowsHeight = textRowsHeight();
	if (rowsHeight == 0)
		return;

	const int rowHeight = textRowHeight(_options.captionPixelSize);
	const QRect topRow(content.left() + 2, content.bottom() - rowsHeight + 1, content.width() - 4, rowHeight);
	QRect besideIcon = topRow;
	if (!_fileTypeIcon.isNull())
	{
		const qreal dpr = devicePixelRatioF();
		if (_fileTypePixmap.isNull() || !qFuzzyCompare(_fileTypePixmap.devicePixelRatio(), dpr))
			_fileTypePixmap = nativeIconPixmap(_fileTypeIcon, qMax(MIN_FILE_TYPE_ICON_SIDE, rowHeight * 4 / 5), dpr);
		if (!_fileTypePixmap.isNull())
		{
			const QSizeF iconLogical = _fileTypePixmap.deviceIndependentSize();
			const QPointF iconPos = snappedToDevicePixel(painter,
				QPointF(topRow.right() + 1 - iconLogical.width(), topRow.top() + (topRow.height() - iconLogical.height()) / 2));
			painter.drawPixmap(iconPos, _fileTypePixmap);
			besideIcon.setRight(qFloor(iconPos.x()) - FILE_TYPE_ICON_GAP);
		}
	}

	QFont font = painter.font();
	font.setPixelSize(_options.captionPixelSize);
	painter.setFont(font);
	const QFontMetrics metrics = painter.fontMetrics();
	const auto drawRow = [&](const QRect& row, const QString& text) {
		painter.drawText(row, Qt::AlignCenter, metrics.elidedText(text, Qt::ElideMiddle, row.width()));
	};
	if (_options.infoRow)
	{
		drawRow(topRow.translated(0, rowHeight), _caption);
		painter.setPen(Theme::current().palette.textDim);
		drawRow(besideIcon, infoRowText(metrics, besideIcon.width()));
	}
	else
		drawRow(besideIcon, _caption);
}

QString ThumbnailWidget::infoRowText(const QFontMetrics& metrics, int maxWidth) const
{
	const bool loading = _image.isNull() && _errorMessage.isEmpty() && !_nothingToShow;
	if (loading)
		return {};

	if (_fullImageSize.isEmpty())
		return fileSizeToShortString(_options.infoRowFileSize, 2);

	const QString resolution = QStringLiteral("%1×%2").arg(_fullImageSize.width()).arg(_fullImageSize.height());
	for (const int decimalPlaces : { 2, 1, 0 })
	{
		const QString both = resolution + QStringLiteral("  ") + fileSizeToShortString(_options.infoRowFileSize, decimalPlaces);
		if (metrics.horizontalAdvance(both) <= maxWidth)
			return both;
	}
	return resolution;
}

void ThumbnailWidget::applyStyleSettings()
{
	setAttribute(Qt::WA_StyledBackground);

	// Object-name rules in the central sheet avoid per-instance polish across hundreds of thumbnails.
	if (!_options.framed)
	{
		setObjectName("cardThumbnailWell");
		setContentsMargins(0, 0, 0, 0);
		return;
	}

	setObjectName("framedThumbnail");
	setAttribute(Qt::WA_Hover);
	setContentsMargins(FRAMED_MARGIN, FRAMED_MARGIN, FRAMED_MARGIN, FRAMED_MARGIN);
}
