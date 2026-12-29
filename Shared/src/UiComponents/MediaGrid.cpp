#include "UiComponents/MediaGrid.h"
#include "Theme/Theme.h"
#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "qtcore_helpers/rowselection.hpp"

DISABLE_COMPILER_WARNINGS
#include <QAbstractItemModel>
#include <QColor>
#include <QCursor>
#include <QDrag>
#include <QFont>
#include <QItemSelection>
#include <QItemSelectionModel>
#include <QMimeData>
#include <QModelIndex>
#include <QPainter>
#include <QPixmap>
#include <QRect>
#include <QResizeEvent>
#include <QScrollBar>
#include <QStyle>
#include <QUrl>
#include <QWheelEvent>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <utility>
#include <vector>

namespace {

static constexpr int MAX_DRAG_IMAGE_EDGE = 180;
static constexpr int PRELOAD_VISUAL_ROWS_PER_SIDE = 3;
static constexpr int EMPTY_MESSAGE_POINT_SIZE = 16;

void paintDragCountBadge(QPixmap& pixmap, int count)
{
	QPainter p{ &pixmap };
	p.setRenderHint(QPainter::Antialiasing);

	static constexpr int DIAMETER = 22;
	static constexpr int MARGIN = 4;
	const QRect badge{ pixmap.width() - DIAMETER - MARGIN, MARGIN, DIAMETER, DIAMETER };

	p.setPen(Qt::NoPen);
	p.setBrush(QColor(0, 0, 0, 200));
	p.drawEllipse(badge);

	QFont font = p.font();
	font.setBold(true);
	p.setFont(font);
	p.setPen(QColor(255, 255, 255));
	p.drawText(badge, Qt::AlignCenter, QString::number(count));
}

// A dynamic property change recomputes no stylesheet rule by itself.
// Only the card is repolished, so no stylesheet rule may style a card's descendants by its state.
void setCardSelected(QWidget& card, bool selected)
{
	card.setProperty("selected", selected);
	card.style()->unpolish(&card);
	card.style()->polish(&card);
	card.update();
}

}  // namespace

MediaGrid::MediaGrid(QWidget* parent)
	: QListWidget(parent)
{
	setObjectName("mediaGrid");   // the central sheet styles this grid's cells; an owner may rename for its own cell rules
	setViewMode(QListView::IconMode);
	setFlow(QListView::LeftToRight);
	setWrapping(true);
	setResizeMode(QListView::Adjust);
	setMovement(QListView::Static);
	setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	setSelectionMode(QAbstractItemView::ExtendedSelection);
	setSpacing(Theme::current().metrics.mediaGridSpacing);
}

void MediaGrid::setDragUrlsProvider(std::function<QList<QUrl>(const QList<QListWidgetItem*>&)> provider)
{
	_dragUrlsProvider = std::move(provider);
}

void MediaGrid::setDragActions(Qt::DropActions actions)
{
	_dragActions = actions;
}

void MediaGrid::setDragFinishedHandler(std::function<void(Qt::DropAction action, const QList<QUrl>& urls)> handler)
{
	_dragFinishedHandler = std::move(handler);
}

void MediaGrid::setCardFactory(std::function<QWidget*(QListWidgetItem*)> factory)
{
	_cardFactory = std::move(factory);
}

void MediaGrid::ensureVisibleCardsExist()
{
	if (!_cardFactory)
		return;

	// visualRect() is not documented to run a pending item layout.
	executeDelayedItemsLayout();

	const int rows = count();
	// Browser cards share one fixed height, so a pixel margin of three row pitches cannot reach a fourth off-screen row.
	const int rowPitch = rows == 0 ? 0 : item(0)->sizeHint().height() + spacing();
	const int slack = std::min(viewport()->height(), PRELOAD_VISUAL_ROWS_PER_SIDE * rowPitch);
	const QRect visibleArea = viewport()->rect();
	const QRect materializeArea = visibleArea.adjusted(0, -slack, 0, slack);

	// All rects are read before any card is attached: each attachment schedules a full item layout, which the next rect read runs.
	std::vector<int> visibleRows;
	std::vector<int> preloadRows;
	for (int row = 0; row < rows; ++row)
	{
		if (isRowHidden(row) || cardAt(row))
			continue;
		if (const QRect rect = visualRect(model()->index(row, 0)); rect.intersects(visibleArea))
			visibleRows.push_back(row);
		else if (rect.intersects(materializeArea))
			preloadRows.push_back(row);
	}

	// Start the useful work in view order before filling the bounded off-screen preload margin.
	for (const std::vector<int>* newCardRows : { &visibleRows, &preloadRows })
	{
		for (const int row : *newCardRows)
		{
			QWidget* card = _cardFactory(item(row));
			card->setProperty("selected", isRowSelected(row));   // read by the first polish, so no repolish needed
			setIndexWidget(model()->index(row, 0), card);
		}
	}

	// Only the first attachment sets its card's geometry; this layout sets the others'.
	executeDelayedItemsLayout();
}

QWidget* MediaGrid::cardAt(int row) const
{
	return indexWidget(model()->index(row, 0));
}

void MediaGrid::removeCardAt(int row)
{
	setIndexWidget(model()->index(row, 0), nullptr);   // deletes the widget it replaces
}

void MediaGrid::discardAllCards()
{
	for (int row = 0, rows = count(); row < rows; ++row)
		removeCardAt(row);
}

bool MediaGrid::isRowSelected(int row) const
{
	return selectionModel()->isSelected(model()->index(row, 0));
}

void MediaGrid::reflowKeepingPosition(const std::function<void()>& changeItemSizes)
{
	keepPositionThrough([this, &changeItemSizes] {
		changeItemSizes();
		scheduleDelayedItemsLayout();   // an item size change schedules none
	});
}

void MediaGrid::keepPositionThrough(const std::function<void()>& reflow)
{
	const ViewportAnchor anchor = viewportAnchor();
	reflow();
	if (anchor.item)
		scrollToAnchor(anchor);
	ensureVisibleCardsExist();
}

// Rows flow left to right and wrap: a later row is never above an earlier one.
MediaGrid::ViewportAnchor MediaGrid::viewportAnchor() const
{
	const QRect viewportRect = viewport()->rect();
	ViewportAnchor firstInView;
	for (int row = 0, rows = count(); row < rows; ++row)
	{
		if (isRowHidden(row))
			continue;

		const QRect rect = visualRect(model()->index(row, 0));
		if (rect.bottom() < 0)
			continue;
		if (rect.top() > viewportRect.bottom())
			break;

		const ViewportAnchor candidate{ item(row), rect.top(), viewportRect.contains(rect) };
		if (isRowSelected(row))
			return candidate;
		if (!firstInView.item)
			firstInView = candidate;
	}
	return firstInView;
}

void MediaGrid::scrollToAnchor(const ViewportAnchor& anchor)
{
	assert_and_return_r(anchor.item, );

	executeDelayedItemsLayout();   // QListView may defer a reflow
	verticalScrollBar()->setValue(verticalScrollBar()->value() + visualItemRect(anchor.item).top() - anchor.top);
	if (anchor.fullyInView)
		scrollToItem(anchor.item);   // a grown item may reach past the viewport's bottom
}

void MediaGrid::filterRows(const std::function<bool(const QListWidgetItem&)>& isShown)
{
	for (int row = 0, rows = count(); row < rows; ++row)
		setRowHidden(row, !isShown(*item(row)));
	deselectHiddenRows();

	if (const QListWidgetItem* current = currentItem(); current && current->isHidden())
		selectionModel()->setCurrentIndex({}, QItemSelectionModel::NoUpdate);
}

void MediaGrid::deselectHiddenRows()
{
	std::vector<QModelIndex> rows = selectedRowIndexes(*selectionModel());
	if (std::erase_if(rows, [this](const QModelIndex& row) { return isIndexHidden(row); }) > 0)
		selectOnlyRows(*selectionModel(), rows, OnShiftClick::KeepRows);
}

QList<QListWidgetItem*> MediaGrid::effectiveSelection(QListWidgetItem& item)
{
	if (!item.isSelected())
		return { &item };
	return item.listWidget()->selectedItems();
}

void MediaGrid::setEmptyMessage(const QString& message)
{
	if (_emptyMessage == message)
		return;
	_emptyMessage = message;
	viewport()->update();
}

void MediaGrid::paintEvent(QPaintEvent* event)
{
	QListWidget::paintEvent(event);

	if (_emptyMessage.isEmpty())
		return;
	for (int row = 0; row < count(); ++row)
		if (!isRowHidden(row))
			return;

	QPainter p{ viewport() };
	p.setPen(Theme::current().instructionText);
	QFont font = p.font();
	font.setPointSize(EMPTY_MESSAGE_POINT_SIZE);
	p.setFont(font);
	p.drawText(viewport()->rect().adjusted(20, 20, -20, -20), Qt::AlignCenter | Qt::TextWordWrap, _emptyMessage);
}

void MediaGrid::setZoomHandler(std::function<void(int steps)> handler)
{
	_zoomHandler = std::move(handler);
}

int MediaGrid::zoomedSize(int size, int steps, int minSize, int maxSize)
{
	// Must contain every grid's limits: the result is clamped to them.
	static constexpr std::array sizes{ 60, 66, 72, 80, 88, 97, 109, 120, 132, 145, 160, 180, 200, 220, 240, 265, 290, 320, 360, 400, 440, 480, 530, 600, 660,
		730, 800 };
	assert_r(steps != 0 && std::ranges::binary_search(sizes, minSize) && std::ranges::binary_search(sizes, maxSize));

	const auto next = steps > 0 ? std::ranges::upper_bound(sizes, size) - sizes.begin() + steps - 1 : std::ranges::lower_bound(sizes, size) - sizes.begin() + steps;
	return qBound(minSize, sizes[static_cast<size_t>(std::clamp<ptrdiff_t>(next, 0, std::ssize(sizes) - 1))], maxSize);
}

void MediaGrid::wheelEvent(QWheelEvent* event)
{
	const int dy = event->angleDelta().y();
	if (dy == 0)
	{
		QListWidget::wheelEvent(event);
		return;
	}

	if (_zoomHandler && (event->modifiers() & Qt::ControlModifier))
	{
		if (const int steps = _zoomWheelSteps.stepsCompletedBy(*event); steps != 0)
			_zoomHandler(steps);
	}
	else
	{
		// Scrolls by the raw delta: QListView resets the scrollbar step to the row height on every layout pass.
		verticalScrollBar()->setValue(verticalScrollBar()->value() - dy);
	}
	event->accept();
}

void MediaGrid::resizeEvent(QResizeEvent* event)
{
	// Only a width change reflows the items.
	if (event->size().width() != event->oldSize().width())
		keepPositionThrough([this, event] { QListWidget::resizeEvent(event); });
	else
	{
		QListWidget::resizeEvent(event);
		ensureVisibleCardsExist();
	}
}

void MediaGrid::scrollContentsBy(int dx, int dy)
{
	QListWidget::scrollContentsBy(dx, dy);
	ensureVisibleCardsExist();
}

void MediaGrid::selectionChanged(const QItemSelection& selected, const QItemSelection& deselected)
{
	QListWidget::selectionChanged(selected, deselected);

	for (const QItemSelection* delta : { &selected, &deselected })
		for (const QModelIndex& index : delta->indexes())
			if (QWidget* card = indexWidget(index))
				setCardSelected(*card, delta == &selected);

	// Select-all and Shift range selections span hidden rows.
	if (!selected.empty())
		deselectHiddenRows();
}

void MediaGrid::startDrag(Qt::DropActions /*supportedActions*/)
{
	const QList<QListWidgetItem*> items = selectedItems();
	if (items.isEmpty() || !_dragUrlsProvider)
		return;

	const QList<QUrl> urls = _dragUrlsProvider(items);
	if (urls.isEmpty())
		return;

	auto* mime = new QMimeData();
	mime->setUrls(urls);

	auto* drag = new QDrag(this);
	drag->setMimeData(mime);

	QListWidgetItem* grabbed = itemAt(viewport()->mapFromGlobal(QCursor::pos()));
	if (!grabbed || !grabbed->isSelected())
		grabbed = items.first();
	if (QWidget* card = itemWidget(grabbed))
	{
		QPixmap pixmap = card->grab();
		if (pixmap.width() > MAX_DRAG_IMAGE_EDGE || pixmap.height() > MAX_DRAG_IMAGE_EDGE)
			pixmap = pixmap.scaled(MAX_DRAG_IMAGE_EDGE, MAX_DRAG_IMAGE_EDGE, Qt::KeepAspectRatio, Qt::SmoothTransformation);
		if (urls.size() > 1)
			paintDragCountBadge(pixmap, static_cast<int>(urls.size()));
		drag->setPixmap(pixmap);
		drag->setHotSpot(QPoint(pixmap.width() / 2, pixmap.height() / 2));
	}

	const Qt::DropAction result = drag->exec(_dragActions);
	if (_dragFinishedHandler)
		_dragFinishedHandler(result, urls);
}
