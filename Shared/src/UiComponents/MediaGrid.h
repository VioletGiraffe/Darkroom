#pragma once

#include "compiler/compiler_warnings_control.h"
#include "widgets/wheelstepcounter.h"

DISABLE_COMPILER_WARNINGS
#include <QListWidget>
RESTORE_COMPILER_WARNINGS

#include <functional>

class QItemSelection;
class QResizeEvent;
class QUrl;

// Icon-mode media grid that exports the selected source URLs by drag and paints an empty message when
// no item is visible. Its owner supplies the data sources; the view contains no catalog logic.
// Every card carries a "selected" dynamic property mirroring its row, so the central sheet can style the selected state.
// Hidden rows are never selected, so actions on the selection never reach them.
// A width change keeps the scroll anchor at its viewport offset through the reflow: the first selected item in view, else the first item in view.
//
// Loops over the rows must address a row by its number or model index (isRowHidden(row), cardAt(row), visualRect(index)), never through
// its item (item->isHidden(), itemWidget(item), visualItemRect(item), item->setSizeHint()). A call through an item has to find the item's row.
// Qt caches that row in the item, but sorting the grid, or inserting or removing a row above, makes the cached row wrong, and Qt then
// searches the whole list. A loop that does so for every item takes time quadratic in the number of rows.
// The replacement for each call, and the exceptions: "Qt item lists" in docs/guidelines.md.
class MediaGrid final : public QListWidget {
public:
	explicit MediaGrid(QWidget* parent = nullptr);

	// Called with the current selection; an empty result cancels the drag.
	void setDragUrlsProvider(std::function<QList<QUrl>(const QList<QListWidgetItem*>&)> provider);
	// The actions a drag offers its target; CopyAction unless set. The grid never deletes anything after a move.
	void setDragActions(Qt::DropActions actions);
	// Called once a drag ends, with the action the target reported and the URLs dragged.
	void setDragFinishedHandler(std::function<void(Qt::DropAction action, const QList<QUrl>& urls)> handler);

	// Rows carry no card until they approach the viewport; the owner builds one for the given row on demand.
	void setCardFactory(std::function<QWidget*(QListWidgetItem*)> factory);

	// Idempotent. Call after changing which rows exist, which are hidden, or where the view is scrolled to.
	void ensureVisibleCardsExist();

	// Null for a row that carries no card
	[[nodiscard]] QWidget* cardAt(int row) const;
	// Drops the row's card, if any; ensureVisibleCardsExist() rebuilds it when it is on screen.
	void removeCardAt(int row);
	// Drops every card; ensureVisibleCardsExist() rebuilds the ones still on screen.
	void discardAllCards();

	[[nodiscard]] bool isRowSelected(int row) const;

	// Runs changeItemSizes and the item layout with the scroll anchor kept as through a width change, then calls ensureVisibleCardsExist().
	// changeItemSizes must not remove items.
	void reflowKeepingPosition(const std::function<void()>& changeItemSizes);

	struct ViewportAnchor
	{
		QListWidgetItem* item = nullptr;
		int top = 0;   // viewport coordinates
		bool fullyInView = false;
	};
	// The first selected item in view, else the first item in view; no item when none is in view.
	[[nodiscard]] ViewportAnchor viewportAnchor() const;
	// Scrolls anchor.item to anchor.top, and wholly into view when it was. Runs the pending item layout first.
	void scrollToAnchor(const ViewportAnchor& anchor);

	// Hides the rows isShown rejects and shows the rest. A hidden current row stops being current.
	void filterRows(const std::function<bool(const QListWidgetItem&)>& isShown);

	// What an action on item applies to: the selection when it contains item, else item alone
	[[nodiscard]] static QList<QListWidgetItem*> effectiveSelection(QListWidgetItem& item);

	void setEmptyMessage(const QString& message);

	// Ctrl+wheel anywhere over the grid calls handler with signed steps instead of scrolling.
	void setZoomHandler(std::function<void(int steps)> handler);
	// The size that many zoom steps away in a fixed list of sizes about 10% apart, clamped to [minSize, maxSize].
	// size need not be listed: its first step goes to the nearest listed size in that direction.
	// minSize and maxSize must be listed; steps must not be 0.
	[[nodiscard]] static int zoomedSize(int size, int steps, int minSize, int maxSize);

protected:
	void startDrag(Qt::DropActions supportedActions) override;
	void paintEvent(QPaintEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;
	void resizeEvent(QResizeEvent* event) override;
	void scrollContentsBy(int dx, int dy) override;
	void selectionChanged(const QItemSelection& selected, const QItemSelection& deselected) override;

private:
	// Runs reflow and the item layout it scheduled, restores the scroll anchor, then calls ensureVisibleCardsExist().
	void keepPositionThrough(const std::function<void()>& reflow);
	void deselectHiddenRows();

	std::function<QList<QUrl>(const QList<QListWidgetItem*>&)> _dragUrlsProvider;
	std::function<void(Qt::DropAction action, const QList<QUrl>& urls)> _dragFinishedHandler;
	Qt::DropActions _dragActions = Qt::CopyAction;
	std::function<QWidget*(QListWidgetItem*)> _cardFactory;
	std::function<void(int steps)> _zoomHandler;
	WheelStepCounter _zoomWheelSteps;
	QString _emptyMessage;
};
