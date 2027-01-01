#include "UiComponents/MediaItemWidget.h"
#include "UiComponents/ImageFilesSource.h"
#include "UiComponents/LabelMimeType.h"
#include "UiComponents/ThumbnailWidget.h"
#include "Theme/Theme.h"
#include "compiler/compiler_warnings_control.h"
#include "theme/ctintedsvgiconengine.h"
#include "widgets/clabelelided.h"
#include "Utils.h"

DISABLE_COMPILER_WARNINGS
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QIcon>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>
RESTORE_COMPILER_WARNINGS

namespace {

static constexpr int CARD_FOOTER_SPACING = 5;

class LabelDotStrip final : public QWidget {
public:
	explicit LabelDotStrip(QWidget* parent) : QWidget(parent)
	{
		setAttribute(Qt::WA_TransparentForMouseEvents);
	}

	void setColors(const std::vector<QColor>& colors)
	{
		_colors = colors;
		updateGeometry();
		update();
	}

	[[nodiscard]] QSize sizeHint() const override
	{
		const int n = static_cast<int>(_colors.size());
		if (n == 0)
			return { 0, 0 };
		return { n * DOT + (n - 1) * GAP, DOT };
	}

protected:
	void paintEvent(QPaintEvent*) override
	{
		if (_colors.empty())
			return;

		QPainter p{ this };
		p.setRenderHint(QPainter::Antialiasing);
		p.setPen(Qt::NoPen);

		const int y = (height() - DOT) / 2;
		int x = 0;
		for (const QColor& c : _colors)
		{
			p.setBrush(c.isValid() ? c : QColor("#888888"));
			p.drawEllipse(x, y, DOT, DOT);
			x += DOT + GAP;
		}
	}

private:
	static constexpr int DOT = 8;
	static constexpr int GAP = 4;

	std::vector<QColor> _colors;
};

class FramesReadyBadge final : public QWidget {
public:
	explicit FramesReadyBadge(QWidget* parent)
		: QWidget(parent), _icon(tintedSvgIcon(QStringLiteral(":/UI/icon_grid.svg"), [] { return Theme::current().readyGreen; }))
	{
		setAttribute(Qt::WA_TransparentForMouseEvents);
		resize(sizeHint());
	}

	[[nodiscard]] QSize sizeHint() const override { return { 2 * PAD + SIZE, 2 * PAD + SIZE }; }

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter p{ this };
		p.setRenderHint(QPainter::Antialiasing);

		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0, 0, 0, 90));
		p.drawRoundedRect(rect(), BACKDROP_RADIUS, BACKDROP_RADIUS);

		_icon.paint(&p, QRect(PAD, PAD, SIZE, SIZE));
	}

private:
	static constexpr int SIZE = 16;
	static constexpr int PAD = 3;
	static constexpr int BACKDROP_RADIUS = 6;
	QIcon _icon;
};

}  // namespace

MediaItemWidget::MediaItemWidget(
	QSize maxImageSize, const QStringList& previewPaths, const QString& label,
	bool inBest, std::function<void()> onToggleBest,
	std::function<void()> onDoubleClick,
	std::function<void(QPoint)> onContextMenu,
	bool dynamicSizeHint,
	bool filmStrip,
	QWidget* parent
)
	: QWidget{ parent }
	, _filmStrip{ filmStrip }
	, _onDoubleClick{ std::move(onDoubleClick) }
	, _onContextMenu{ std::move(onContextMenu) }
{
	setObjectName("mediaItemCard");
	setAcceptDrops(true);

	setAttribute(Qt::WA_StyledBackground);
	setAttribute(Qt::WA_Hover);
	setContentsMargins(CardChromePerSide, CardChromePerSide, CardChromePerSide, CardChromePerSide);

	auto* layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(CARD_FOOTER_SPACING);

	_thumb = new ThumbnailWidget(ImageFilesSource{ previewPaths }, QString(),
		{ .canvasSize = maxImageSize, .dynamicSizeHint = dynamicSizeHint, .framed = false, .filmStrip = _filmStrip,
			.sourceDetailsInToolTip = !_filmStrip }, this); // a film strip's source is preview frames, not the video
	_thumb->installEventFilter(this);

	_framesReadyBadge = new FramesReadyBadge(_thumb);
	_framesReadyBadge->hide();

	if (_onContextMenu)
	{
		_thumb->setContextMenuPolicy(Qt::CustomContextMenu);
		connect(_thumb, &QWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
			// A menu action can rebuild the grid and delete this card synchronously.
			QPointer<MediaItemWidget> self(this);
			_onContextMenu(_thumb->mapToGlobal(pos));
			if (self)
				clearStuckHoverIfCursorLeft(self);
		});
	}

	layout->addWidget(_thumb, 1);

	_footer = new QWidget(this);
	_footer->setObjectName("cardFooter");
	auto* footerLayout = new QHBoxLayout(_footer);
	footerLayout->setContentsMargins(0, 0, 0, 0);
	footerLayout->setSpacing(6);

	_starButton = new QPushButton("★", _footer);
	_starButton->setObjectName("cardStar");
	_starButton->setCheckable(true);
	_starButton->setChecked(inBest);
	_starButton->setFlat(true);
	_starButton->setCursor(Qt::PointingHandCursor);
	_starButton->setFocusPolicy(Qt::NoFocus);
	_starButton->setFixedSize(18, 18);
	connect(_starButton, &QPushButton::clicked, this, [onToggleBest = std::move(onToggleBest)]() {
		onToggleBest();
	});
	footerLayout->addWidget(_starButton, 0, Qt::AlignVCenter);

	_labelDots = new LabelDotStrip(_footer);
	_labelDots->setObjectName("cardLabelDots");
	_labelDots->hide();
	footerLayout->addWidget(_labelDots, 0, Qt::AlignVCenter);

	auto* name = new CLabelElided(_footer);
	name->setObjectName("cardName");
	name->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	name->setPreferredWidthFollowsText(false);
	QFont nameFont = name->font();
	nameFont.setPointSize(9);
	name->setFont(nameFont);
	name->setText(label);
	_name = name;
	footerLayout->addWidget(name, 1);

	layout->addWidget(_footer, 0);
}

void MediaItemWidget::setInBest(bool inBest)
{
	_starButton->setChecked(inBest);
}

void MediaItemWidget::setLabel(const QString& label)
{
	_name->setText(label);
}

void MediaItemWidget::setLabelDots(const std::vector<QColor>& colors)
{
	auto* strip = static_cast<LabelDotStrip*>(_labelDots);
	strip->setColors(colors);
	strip->setVisible(!colors.empty());
}

void MediaItemWidget::setThumbnailToolTip(const QString& text)
{
	_thumb->setToolTip(text);
}

void MediaItemWidget::setFramesExtracted(bool extracted)
{
	_framesReadyBadge->setVisible(extracted);
	if (extracted)
	{
		repositionFramesReadyBadge();
		_framesReadyBadge->raise();
	}
}

void MediaItemWidget::repositionFramesReadyBadge()
{
	static constexpr int MARGIN = 4;
	const int bandOffset = _filmStrip ? ThumbnailWidget::filmStripBandHeight(_thumb->height()) : 0;
	_framesReadyBadge->move(_thumb->width() - _framesReadyBadge->width() - MARGIN, MARGIN + bandOffset);
}

void MediaItemWidget::setDuration(qint64 durationMs)
{
	_thumb->setDuration(durationMs);
}

void MediaItemWidget::setOnMiddleButtonClick(std::function<void()> onClick)
{
	_onMiddleButtonClick = std::move(onClick);
	_thumb->installEventFilter(this);
}

void MediaItemWidget::setOnLabelDropped(std::function<void(const QString&)> handler)
{
	_onLabelDropped = std::move(handler);
}

void MediaItemWidget::dragEnterEvent(QDragEnterEvent* event)
{
	if (_onLabelDropped && event->mimeData()->hasFormat(LabelMimeType))
		event->acceptProposedAction();
}

void MediaItemWidget::dragMoveEvent(QDragMoveEvent* event)
{
	if (_onLabelDropped && event->mimeData()->hasFormat(LabelMimeType))
		event->acceptProposedAction();
}

void MediaItemWidget::dropEvent(QDropEvent* event)
{
	if (!_onLabelDropped || !event->mimeData()->hasFormat(LabelMimeType))
		return;

	const QString labelId = QString::fromUtf8(event->mimeData()->data(LabelMimeType));
	if (labelId.isEmpty())
		return;

	event->acceptProposedAction();
	_onLabelDropped(labelId);
}

QSize MediaItemWidget::sizeHint() const
{
	if (!_thumb)
		return QWidget::sizeHint();

	const QMargins m = contentsMargins();
	const QSize thumb = _thumb->sizeHint();
	const int footerHeight = _footer->sizeHint().height();
	return QSize(thumb.width() + m.left() + m.right(),
	            thumb.height() + CARD_FOOTER_SPACING + footerHeight + m.top() + m.bottom());
}

bool MediaItemWidget::eventFilter(QObject* watched, QEvent* event)
{
	if (watched != _thumb)
		return QWidget::eventFilter(watched, event);

	if (event->type() == QEvent::MouseButtonDblClick)
	{
		const auto* me = static_cast<QMouseEvent*>(event);

		if (me->button() == Qt::LeftButton && _onDoubleClick)
		{
			_onDoubleClick();
			return true;
		}
	}
	else if (event->type() == QEvent::MouseButtonRelease)
	{
		const auto* me = static_cast<QMouseEvent*>(event);
		if (me->button() == Qt::MiddleButton && _onMiddleButtonClick)
		{
			_onMiddleButtonClick();
			return true;
		}
	}
	else if (event->type() == QEvent::Resize || event->type() == QEvent::Show)
	{
		// Fixed-size thumbnails may resize while hidden and receive only Show afterward.
		repositionFramesReadyBadge();
	}

	return QWidget::eventFilter(watched, event);
}
