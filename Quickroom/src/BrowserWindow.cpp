#include "BrowserWindow.h"
#include "App/AboutDialog.h"
#include "BatchConvert/BatchConvertDialog.h"
#include "ExplorerContextMenuItem.h"
#include "FileOperations.h"
#include "FileTypeIcons.h"
#include "FolderListing.h"
#include "ImageDecoding/ImageDecoding.h"
#include "MediaDetails.h"
#include "RecentPaths.h"
#include "SettingsDialog.h"
#include "Theme/Theme.h"
#include "UiComponents/FolderSource.h"
#include "UiComponents/IconSource.h"
#include "UiComponents/ImageFilesSource.h"
#include "UiComponents/MediaGrid.h"
#include "UiComponents/NameFilterField.h"
#include "UiComponents/SegmentedToggle.h"
#include "UiComponents/SortControl.h"
#include "UiComponents/ThumbnailWidget.h"
#include "UiComponents/VideoFrameSource.h"
#include "VideoDecoding/VideoDecoding.h"
#include "Windows/ImageViewerWindow.h"
#include "Windows/OpenFileRelease.h"
#include "Windows/PhotoCompareWindow.h"
#include "Windows/VideoPlayerWindow.h"
#include "PathComparison.h"
#include "Utils.h"
#include "appdialogs/reportbugdialog.h"
#include "appimage/appimagedesktopentry.h"
#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "container/flat_map.hpp"
#include "logger/cloggerinmemory.h"
#include "theme/cthemecontroller.h"
#include "utils/filemanager.h"
#include "utils/naturalsorting/cnaturalsorterqcollator.h"
#include "widgets/chistorycombobox.h"
#include "widgets/clabelelided.h"
#include "widgets/cpersistenceenabler.h"

DISABLE_COMPILER_WARNINGS
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLineEdit>
#include <QListWidgetItem>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMetaObject>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVariant>
#include <QVBoxLayout>
#include <QWidget>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <ranges>
#include <stdint.h>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

const QString LAST_FOLDER_KEY = QStringLiteral("browser/lastFolder");
const QString TILE_SIZE_KEY   = QStringLiteral("browser/tileSize");
const QString MEDIA_TYPE_FILTER_KEY = QStringLiteral("browser/mediaTypeFilter");
const QString EXTRA_INFO_KEY = QStringLiteral("browser/extraInfo");
const QString SELECTED_ENTRY_KEY = QStringLiteral("browser/selectedEntry");
const QString PATH_FIELD_HISTORY_KEY = QStringLiteral("browser/pathFieldHistory");
constexpr int PATH_FIELD_HISTORY_SIZE = 100;
const QString RECENT_TRANSFER_FOLDERS_KEY = QStringLiteral("browser/recentTransferFolders");
constexpr int RECENT_TRANSFER_FOLDERS_SIZE = 10;
constexpr int DEFAULT_TILE_WIDTH = 160;
constexpr int MIN_TILE_WIDTH  = 80;
constexpr int MAX_TILE_WIDTH  = 800;
// Added files x files in the folder: how much row layout a refresh may repeat in order to keep the tiles. Takes 0.1 to 0.2 s.
constexpr int64_t MAX_ROW_LAYOUTS_TO_KEEP_TILES = 1'000'000;

// Not QKeySequence::Cut: on Windows and Linux it includes Shift+Del, the permanent deletion.
const QKeySequence CUT_KEYS{ Qt::CTRL | Qt::Key_X };
const QKeySequence COPY_PATHS_KEYS{ Qt::CTRL | Qt::SHIFT | Qt::Key_X };
const QKeySequence RENAME_KEYS{ Qt::Key_F2 };
const QKeySequence NEW_FOLDER_KEYS{ Qt::Key_F7 };
const QKeySequence COMPARE_KEYS{ Qt::SHIFT | Qt::Key_C };
const QKeySequence BATCH_CONVERT_KEYS{ Qt::SHIFT | Qt::Key_R };

QKeySequence deletionKeys(PathDeletion::Mode mode)
{
	return mode == PathDeletion::Mode::Trash ? QKeySequence{ Qt::Key_Delete } : QKeySequence{ Qt::SHIFT | Qt::Key_Delete };
}

QString transferMenuTitle(TransferKind kind)
{
	return kind == TransferKind::Copy ? QObject::tr("Copy to") : QObject::tr("Move to");
}

int savedTileWidth()
{
	return qBound(MIN_TILE_WIDTH, QSettings{}.value(TILE_SIZE_KEY, DEFAULT_TILE_WIDTH).toInt(), MAX_TILE_WIDTH);
}

ThumbnailWidget::Options tileOptions(int tileWidth, EntryKind kind, bool extraInfo)
{
	return {
		.filmStrip = kind == EntryKind::Video,
		.captionPixelSize = ThumbnailWidget::captionPixelSizeFor(tileWidth),
		.infoRow = extraInfo && kind != EntryKind::Folder,
		.showSourceDuration = extraInfo,
		.sourceDetailsInToolTip = true,
	};
}

// A cut file's tile is drawn faded, as file managers draw theirs.
void setCutMark(QWidget* card, bool cut)
{
	if ((card->graphicsEffect() != nullptr) == cut)
		return;

	QGraphicsOpacityEffect* effect = nullptr;
	if (cut)
	{
		effect = new QGraphicsOpacityEffect();
		effect->setOpacity(0.5);
	}
	card->setGraphicsEffect(effect); // deletes the previous effect
}

[[nodiscard]] bool clipboardHasFiles()
{
	const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
	return mime && (!FileOperations::localFilePaths(*mime).empty() || FileOperations::holdsVirtualFiles(*mime));
}

// The requested folder, else the remembered one, else Pictures, else home. A requested folder that has gone
// missing falls back like an absent one.
QString resolveStartFolder(const QString& requested)
{
	const auto usable = [](const QString& path) { return !path.isEmpty() && QFileInfo(path).isDir(); };

	if (usable(requested))
		return requested;
	if (const QString remembered = QSettings{}.value(LAST_FOLDER_KEY).toString(); usable(remembered))
		return remembered;
	if (const QString pictures = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation); usable(pictures))
		return pictures;
	return QDir::homePath();
}

class GridEntry final : public QListWidgetItem, public FolderEntry {
public:
	// order and tileSize are read on every use, so a change to either applies to all entries.
	GridEntry(FolderEntry entry, const SortOrder& order, const QSize& tileSize)
		: FolderEntry{ std::move(entry) }, _order{ &order }, _tileSize{ &tileSize } {}

	// Not setSizeHint() on every entry: it makes a call through the item, see the MediaGrid class comment.
	QVariant data(int role) const override
	{
		return role == Qt::SizeHintRole ? QVariant{ *_tileSize } : QListWidgetItem::data(role);
	}

	bool operator<(const QListWidgetItem& other) const override
	{
		return precedesInOrder(*this, static_cast<const GridEntry&>(other), *_order);
	}

private:
	// Not static: each browser window has its own sort control and tile size.
	const SortOrder* _order;
	const QSize* _tileSize;
};

// The row that keeps the sorted grid sorted with entry inserted.
int sortedInsertionRow(const QListWidget& grid, const GridEntry& entry)
{
	return *std::ranges::partition_point(std::views::iota(0, grid.count()), [&](int row) { return *grid.item(row) < entry; });
}

// False when items is empty.
bool areAllImages(const QList<QListWidgetItem*>& items)
{
	const auto isImage = [](const QListWidgetItem* item) { return static_cast<const GridEntry*>(item)->kind == EntryKind::Image; };
	return !items.empty() && std::ranges::all_of(items, isImage);
}

QStringList entryPaths(const QList<QListWidgetItem*>& items)
{
	QStringList paths;
	for (const QListWidgetItem* item : items)
		paths.push_back(static_cast<const GridEntry*>(item)->path);
	return paths;
}

// The segments of the media type filter, left to right. Stored in the settings by value.
enum MediaTypeSegment { PhotosOnly, AllMedia, VideosOnly };

// Folders are always shown: they are the way to navigate.
bool isKindShown(EntryKind kind, int mediaTypeSegment)
{
	switch (kind)
	{
	case EntryKind::Folder: return true;
	case EntryKind::Image:  return mediaTypeSegment != VideosOnly;
	case EntryKind::Video:  return mediaTypeSegment != PhotosOnly;
	}
	return true;
}

// The loops below use grid.isRowHidden(row), not entry.isHidden(): see the MediaGrid class comment.

// Paths of the shown entries of kind, in grid order.
QStringList shownPathsOfKind(const QListWidget& grid, EntryKind kind)
{
	QStringList paths;
	for (int row = 0, rows = grid.count(); row < rows; ++row)
	{
		const auto& entry = static_cast<const GridEntry&>(*grid.item(row));
		if (entry.kind == kind && !grid.isRowHidden(row))
			paths.push_back(entry.path);
	}
	return paths;
}

// Null when no shown entry matches.
const GridEntry* firstShownEntryOfKind(const QListWidget& grid, EntryKind kind, bool localOnly)
{
	for (int row = 0, rows = grid.count(); row < rows; ++row)
	{
		const auto& entry = static_cast<const GridEntry&>(*grid.item(row));
		if (entry.kind == kind && !grid.isRowHidden(row) && !(localOnly && entry.contentsNotLocal))
			return &entry;
	}
	return nullptr;
}

QString firstSelectedPathInGridOrder(const MediaGrid& grid)
{
	for (int row = 0, rows = grid.count(); row < rows; ++row)
		if (grid.isRowSelected(row))
			return static_cast<const GridEntry*>(grid.item(row))->path;
	return {};
}

// Paths of the shown images among items, in grid order: a batch conversion numbers clashing names in that order
QStringList imagePathsInGridOrder(const QListWidget& grid, const QList<QListWidgetItem*>& items)
{
	const QSet<const QListWidgetItem*> itemSet{ items.cbegin(), items.cend() };
	QStringList paths;
	for (int row = 0, rows = grid.count(); row < rows; ++row)
	{
		const auto* entry = static_cast<const GridEntry*>(grid.item(row));
		if (entry->kind == EntryKind::Image && !grid.isRowHidden(row) && itemSet.contains(entry))
			paths.push_back(entry->path);
	}
	return paths;
}

QListWidgetItem* shownItemAtPath(const QListWidget& grid, const QString& path)
{
	for (int row = 0, rows = grid.count(); row < rows; ++row)
		if (QListWidgetItem* item = grid.item(row); !grid.isRowHidden(row) && static_cast<const GridEntry*>(item)->path == path)
			return item;
	return nullptr;
}

// By path: a folder's items are rebuilt on every listing.
struct FolderView
{
	QString currentPath;   // empty without a selection
	QString anchorPath;    // empty: currentPath is scrolled into view instead
	int anchorTop = 0;
	bool anchorFullyInView = false;
};

// By pathComparisonKey of the folder
std::unordered_map<QString, FolderView> rememberedFolderViews;

// The first shown item at or after row, else the last shown one before it.
QListWidgetItem* nearestShownItem(const QListWidget& grid, int row)
{
	for (int next = row, rows = grid.count(); next < rows; ++next)
		if (!grid.isRowHidden(next))
			return grid.item(next);
	for (int previous = row - 1; previous >= 0; --previous)
		if (!grid.isRowHidden(previous))
			return grid.item(previous);
	return nullptr;
}

// A file's name without its extension: the tile's type icon stands in for it. A name that is all extension stays whole.
QString tileCaption(const FolderEntry& entry)
{
	if (entry.kind == EntryKind::Folder)
		return entry.name;
	const QString baseName = QFileInfo(entry.name).completeBaseName();
	return baseName.isEmpty() ? entry.name : baseName;
}

// What the listing states; the tile adds what its source found.
QString tileToolTip(const FolderEntry& entry)
{
	QStringList lines{ entry.name };
	if (entry.contentsNotLocal)
		lines.push_back(QObject::tr("In the cloud, not downloaded"));
	if (entry.kind != EntryKind::Folder)
		lines.push_back(MediaDetails::line(QObject::tr("Size"), MediaDetails::fileSizeText(entry.size)));
	lines.push_back(MediaDetails::line(QObject::tr("Modified"), MediaDetails::dateText(entry.lastModified)));
	if (entry.created.isValid())
		lines.push_back(MediaDetails::line(QObject::tr("Created"), MediaDetails::dateText(entry.created)));
	return lines.join(u'\n');
}

// Reading a cloud folder would download it: it is drawn without thumbnails.
FolderSource folderSource(const FolderEntry& folder)
{
	return FolderSource{ folder.contentsNotLocal ? QString{} : folder.path, Theme::current().palette.accent };
}

// path itself when it is a folder, else its closest ancestor that is; a filesystem root when none is.
QString nearestExistingFolder(QString path)
{
	while (!QFileInfo(path).isDir())
	{
		const QString parent = QFileInfo(path).absolutePath();
		if (parent == path)
			break;
		path = parent;
	}
	return path;
}

} // anonymous namespace

BrowserWindow* BrowserWindow::showForFolder(const QString& folder, const QString& selectPath, PathFieldHistory history)
{
	auto* window = new BrowserWindow(resolveStartFolder(folder), history);
	window->setAttribute(Qt::WA_DeleteOnClose);
	window->show();
	// Scrolling to the item needs the laid-out viewport the window only has once shown.
	if (!selectPath.isEmpty())
	{
		if (!shownItemAtPath(*window->_grid, selectPath))
		{
			window->_mediaTypeFilter->setCurrentIndex(AllMedia); // for this window only: not saved
			window->applyFilters();
		}
		window->selectAndScrollToPath(selectPath);
	}
	else if (!window->restoreFolderView())
		window->selectAndScrollToPath(QSettings{}.value(SELECTED_ENTRY_KEY).toString());
	return window;
}

BrowserWindow::BrowserWindow(const QString& folder, PathFieldHistory history)
	: _tileWidth{ savedTileWidth() }
	, _extraInfo{ QSettings{}.value(EXTRA_INFO_KEY, true).toBool() }
{
	setupUi();
	setupMainMenu();

	resize(1200, 800);
	enablePersistence(this, "browser/window", CPersistenceEnabler::Delayed{ true }, CPersistenceEnabler::SetDefaultSize{ false });
	// Some quits close no window, such as the end of a Windows session.
	// Only an open browser stores its state then: a closed one stored it on closing, and a browser closed later may have replaced it.
	connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
		if (isVisible())
			storeFolderAndSelection();
	});

	navigateTo(folder, history);
}

void BrowserWindow::setupUi()
{
	auto* header = new QWidget();
	auto* headerLayout = new QHBoxLayout(header);
	headerLayout->setContentsMargins(4, 4, 4, 4);
	headerLayout->setSpacing(4);

	// The actions belong to the window, so their shortcuts work wherever the focus is.
	const int navigationIconSize = style()->pixelMetric(QStyle::PM_ToolBarIconSize);
	const auto addNavigationButton = [&](QStyle::StandardPixmap icon, const QString& text, void (BrowserWindow::*navigate)()) {
		QAction* action = addAction(style()->standardIcon(icon), text, this, navigate);
		auto* button = new QToolButton();
		button->setDefaultAction(action);
		button->setAutoRaise(true);
		button->setFocusPolicy(Qt::NoFocus);
		button->setIconSize({ navigationIconSize, navigationIconSize });
		headerLayout->addWidget(button);
		return action;
	};
	_backAction = addNavigationButton(QStyle::SP_ArrowBack, tr("Back"), &BrowserWindow::goBack);
	_backAction->setShortcuts(QKeySequence::Back);
	_forwardAction = addNavigationButton(QStyle::SP_ArrowForward, tr("Forward"), &BrowserWindow::goForward);
	_forwardAction->setShortcuts(QKeySequence::Forward);
	_upAction = addNavigationButton(QStyle::SP_ArrowUp, tr("Up"), &BrowserWindow::goUp);
	_upAction->setShortcut(QKeySequence(Qt::Key_Backspace));

	_pathField = new CHistoryComboBox(header);
	// Not sized by its items: a long path in the history would set the window's minimum width
	_pathField->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
	_pathField->setMaxCount(PATH_FIELD_HISTORY_SIZE);
	_pathField->setSettingsKeyForHistoryPersistence(PATH_FIELD_HISTORY_KEY);
	// A failed navigation leaves the focus in the path field, for correcting the path.
	const auto navigateToPathFieldText = [this](const QString& text) {
		if (navigateTo(QDir::fromNativeSeparators(text.trimmed()), PathFieldHistory::Record))
			_grid->setFocus();
	};
	connect(_pathField, &CHistoryComboBox::itemActivated, this, navigateToPathFieldText);
	// Queued: navigating rebuilds the items while the combo box is still handling the pick
	connect(_pathField, &QComboBox::textActivated, this, navigateToPathFieldText, Qt::QueuedConnection);
	headerLayout->addWidget(_pathField, 1);

	auto* browseButton = new QPushButton(tr("Browse..."));
	browseButton->setFocusPolicy(Qt::NoFocus);
	connect(browseButton, &QPushButton::clicked, this, [this] {
		if (const QString folder = QFileDialog::getExistingDirectory(this, tr("Open folder"), _currentPath); !folder.isEmpty() && navigateTo(folder, PathFieldHistory::Record))
			_grid->setFocus();
	});
	headerLayout->addWidget(browseButton);
	headerLayout->addSpacing(8);

	_mediaTypeFilter = new SegmentedToggle({ tr("Photos"), tr("All"), tr("Videos") }); // MediaTypeSegment's order
	_mediaTypeFilter->setCurrentIndex(QSettings{}.value(MEDIA_TYPE_FILTER_KEY, AllMedia).toInt());
	connect(_mediaTypeFilter, &SegmentedToggle::currentChanged, this, [this](int index) {
		QSettings{}.setValue(MEDIA_TYPE_FILTER_KEY, index);
		applyFilters();
	});
	headerLayout->addWidget(_mediaTypeFilter, 0, Qt::AlignVCenter);

	_nameFilter = new NameFilterField();
	connect(_nameFilter, &QLineEdit::textChanged, this, &BrowserWindow::applyFilters);
	headerLayout->addWidget(_nameFilter);
	new QShortcut(QKeySequence::Find, this, [this] {
		_nameFilter->setFocus();
		_nameFilter->selectAll();
	});

	_sortControl = new SortControl(BROWSER_SORT_SETTINGS_GROUP, {}, BROWSER_SORT_OPTIONS);
	connect(_sortControl, &SortControl::changed, this, [this] {
		_grid->sortItems(Qt::AscendingOrder);
		_grid->ensureVisibleCardsExist();
	});
	headerLayout->addWidget(_sortControl);

	auto* refreshShortcut = new QShortcut(QKeySequence::Refresh, this);
	connect(refreshShortcut, &QShortcut::activated, this, &BrowserWindow::refresh);

	_grid = new MediaGrid();
	_grid->setObjectName("tileGrid");   // the central sheet leaves this grid's cells unpainted, replacing MediaGrid's own name
	_grid->setSpacing(Theme::current().metrics.tileGridSpacing);
	_grid->setUniformItemSizes(true);
	_grid->setDragEnabled(true);
	_grid->setCardFactory([this](QListWidgetItem* item) { return buildTile(item); });
	_grid->setZoomHandler([this](int steps) { zoomTiles(steps); });
	// Runs after Style's own handler, connected at startup: Theme::current() is the new theme.
	connect(&CThemeController::instance(), &CThemeController::themeChanged, this, [this] {
		for (int row = 0, rows = _grid->count(); row < rows; ++row)
		{
			const auto& entry = static_cast<const GridEntry&>(*_grid->item(row));
			if (QWidget* tile = entry.kind == EntryKind::Folder ? _grid->cardAt(row) : nullptr)
				static_cast<ThumbnailWidget*>(tile)->setSource(folderSource(entry));
		}
	});
	_grid->setDragUrlsProvider([](const QList<QListWidgetItem*>& items) {
		QList<QUrl> urls;
		for (const QListWidgetItem* item : items)
			urls.push_back(QUrl::fromLocalFile(static_cast<const GridEntry*>(item)->path));
		return urls;
	});
	// The target performs a move itself, possibly after the drag returns; released files let it, or its retry, succeed.
	// Nothing reports the end of such a move, so the files are not reserved for it.
	_grid->setDragActions(Qt::CopyAction | Qt::MoveAction);
	_grid->setDragFinishedHandler([](Qt::DropAction action, const QList<QUrl>& urls) {
		if (action != Qt::MoveAction && action != Qt::TargetMoveAction)
			return;
		QStringList paths;
		for (const QUrl& url : urls)
			paths.push_back(url.toLocalFile());
		static_cast<void>(releaseMediaFilesHeldOpen(paths));
	});
	_grid->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(_grid, &QWidget::customContextMenuRequested, this, [this](QPoint pos) {
		const QPoint globalPos = _grid->viewport()->mapToGlobal(pos);
		if (QListWidgetItem* item = _grid->itemAt(pos))
			showEntryContextMenu(*item, globalPos);
		else
			showBackgroundContextMenu(globalPos);
	});
	_grid->viewport()->installEventFilter(this);

	auto* central = new QWidget();
	auto* centralLayout = new QVBoxLayout(central);
	centralLayout->setContentsMargins(0, 0, 0, 0);
	centralLayout->setSpacing(0);
	centralLayout->addWidget(header);
	centralLayout->addWidget(_grid);
	setCentralWidget(central);
	_grid->setFocus();
	setAcceptDrops(true);

	connect(_grid, &QListWidget::itemActivated, this, &BrowserWindow::activateEntry);

	// Not showMessage: hovering a menu item replaces the temporary message with the item's status tip, usually empty.
	// CLabelElided: a QLabel's full text width would set the window's minimum width.
	// ElideRight: both texts lead with their totals.
	_entryCountsLabel = new CLabelElided();
	_entryCountsLabel->setElideMode(Qt::ElideRight);
	statusBar()->addWidget(_entryCountsLabel);
	_selectionSummaryLabel = new CLabelElided();
	_selectionSummaryLabel->setElideMode(Qt::ElideRight);
	statusBar()->addPermanentWidget(_selectionSummaryLabel);
	// Coalesces the per-row selection changes of a bulk row removal into one summary.
	_selectionSummaryDebounce = new QTimer(this);
	_selectionSummaryDebounce->setSingleShot(true);
	_selectionSummaryDebounce->setInterval(0);
	connect(_selectionSummaryDebounce, &QTimer::timeout, this, &BrowserWindow::updateSelectionSummary);
	connect(_grid, &QListWidget::itemSelectionChanged, _selectionSummaryDebounce, qOverload<>(&QTimer::start));

	// Grid-only: the path field keeps its own keys.
	// Enter activates on macOS too: item views there activate with Cmd+O and leave Enter to editing.
	const auto activateCurrent = [this] { activateEntry(_grid->currentItem()); };
	new QShortcut(QKeySequence(Qt::Key_Return), _grid, activateCurrent, Qt::WidgetShortcut);
	new QShortcut(QKeySequence(Qt::Key_Enter), _grid, activateCurrent, Qt::WidgetShortcut);
	for (const PathDeletion::Mode mode : { PathDeletion::Mode::Trash, PathDeletion::Mode::Permanent })
		new QShortcut(deletionKeys(mode), _grid, [this, mode] { deletePaths(selectedPaths(), mode); }, Qt::WidgetShortcut);
	new QShortcut(QKeySequence::Copy, _grid, [this] { FileOperations::putPathsOnClipboard(selectedPaths(), false); }, Qt::WidgetShortcut);
	new QShortcut(CUT_KEYS, _grid, [this] { FileOperations::putPathsOnClipboard(selectedPaths(), true); }, Qt::WidgetShortcut);
	new QShortcut(COPY_PATHS_KEYS, _grid, [this] { FileOperations::putPathsOnClipboardAsText(selectedPaths()); }, Qt::WidgetShortcut);
	auto* pasteShortcut = new QShortcut(QKeySequence::Paste, _grid, [this] { pasteInto(_currentPath); }, Qt::WidgetShortcut);
	pasteShortcut->setAutoRepeat(false); // Each paste runs on its own, without waiting for the previous one
	new QShortcut(RENAME_KEYS, _grid, [this] {
		if (const QStringList paths = selectedPaths(); paths.size() == 1)
			renameEntry(paths.front());
	}, Qt::WidgetShortcut);

	connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, &BrowserWindow::updateCutMarks);
	updateCutMarks();

	// Coalesce wheel steps into one grid rebuild.
	_zoomDebounce = new QTimer(this);
	_zoomDebounce->setSingleShot(true);
	_zoomDebounce->setInterval(80);
	connect(_zoomDebounce, &QTimer::timeout, this, &BrowserWindow::rebuildTiles);

	// Not restarted by further changes: a long copy into the folder refreshes it periodically, not only once it ends.
	_refreshDebounce = new QTimer(this);
	_refreshDebounce->setSingleShot(true);
	_refreshDebounce->setInterval(300);
	connect(_refreshDebounce, &QTimer::timeout, this, &BrowserWindow::refresh);
}

void BrowserWindow::setupMainMenu()
{
	QMenu* fileMenu = menuBar()->addMenu(tr("&File"));
	fileMenu->addAction(tr("New folder..."), NEW_FOLDER_KEYS, this, &BrowserWindow::createFolderInShownFolder);
	fileMenu->addSeparator();
	fileMenu->addAction(tr("Settings..."), QKeySequence("Ctrl+Alt+P"), this, [this] { SettingsDialog(this).exec(); });
	fileMenu->addSeparator();
	// Closes every window: video players are top-level and outlive the browser.
	fileMenu->addAction(tr("Exit"), QKeySequence("Ctrl+Q"), this, &QApplication::closeAllWindows);

	QMenu* viewMenu = menuBar()->addMenu(tr("&View"));
	QAction* extraInfoAction = viewMenu->addAction(tr("Extra info"));
	extraInfoAction->setCheckable(true);
	extraInfoAction->setChecked(_extraInfo);
	connect(extraInfoAction, &QAction::toggled, this, [this](bool show) {
		_extraInfo = show;
		QSettings{}.setValue(EXTRA_INFO_KEY, show);
		rebuildTiles();
	});

	QMenu* toolsMenu = menuBar()->addMenu(tr("&Tools"));
	toolsMenu->addAction(tr("Compare photos..."), COMPARE_KEYS, this, [this] {
		comparePhotos(areAllImages(_grid->selectedItems()) ? selectedPaths() : QStringList{});
	});
	toolsMenu->addAction(tr("Resize / convert images..."), BATCH_CONVERT_KEYS, this, [this] {
		BatchConvertDialog::showForImages(imagePathsInGridOrder(*_grid, _grid->selectedItems()));
	});

	QMenu* helpMenu = menuBar()->addMenu(tr("&Help"));
	helpMenu->addAction(tr("Report a bug..."), this, [this] {
		ReportBugDialog::show(this, loggerInstance<CLoggerInMemory>(), QUrl(IssueTrackerUrl));
	});
	AppImageDesktopEntry::addToggleAction(*helpMenu, this);
	helpMenu->addSeparator();
	helpMenu->addAction(tr("About Quickroom..."), this, [this] { showAboutDialog(this); });
}

bool BrowserWindow::listDirectory(const QString& path)
{
	const QDir dir(path);
	QString absolutePath = dir.absolutePath();
	// Before the listing: a change made before the watch starts may go unreported.
	auto watcher = std::make_unique<FolderWatcher>(absolutePath, [this] {
		if (!_refreshDebounce->isActive())
			_refreshDebounce->start();
	});
	std::optional<std::vector<FolderEntry>> entries = listFolder(absolutePath);
	if (!entries)
		return false;

	rememberFolderView();
	_grid->clear();
	_currentPath = std::move(absolutePath);
	_folderWatcher = std::move(watcher);

	for (FolderEntry& entry : *entries)
		_grid->addItem(new GridEntry(std::move(entry), _sortControl->order(), _tileSize));
	_grid->sortItems(Qt::AscendingOrder);

	_firstPictureIsVideo = !firstShownEntryOfKind(*_grid, EntryKind::Image, /* localOnly */ false)
		&& firstShownEntryOfKind(*_grid, EntryKind::Video, /* localOnly */ false);
	// Reading a cloud file's headers would download it
	const GridEntry* firstPicture = firstShownEntryOfKind(*_grid, _firstPictureIsVideo ? EntryKind::Video : EntryKind::Image, /* localOnly */ true);
	_firstPictureSize = {};
	if (firstPicture && !_firstPictureIsVideo)
		_firstPictureSize = ImageDecoding::readUprightImageSize(firstPicture->path);
	else if (firstPicture)
	{
		// The pixels are taken as square when the header does not state their aspect: finding it would decode frames, for tens of milliseconds
		if (const auto properties = VideoDecoding::readVideoHeaderProperties(firstPicture->path))
			_firstPictureSize = properties->displaySize.isEmpty() ? properties->frameSize : properties->displaySize;
	}
	_tileSize = tileSizeForFirstPicture();
	// The view is positioned after the filter, which changes the layout, and before the cards are built for it.
	hideRowsFilteredOut();
	if (!isVisible() || !restoreFolderView())
		_grid->scrollToTop();
	_grid->ensureVisibleCardsExist();
	updateCountsAndEmptyMessage();

	const QString nativePath = QDir::toNativeSeparators(_currentPath);
	_pathField->setCurrentIndex(_pathField->findText(nativePath)); // the dropdown highlights the listed folder, or nothing
	_pathField->setEditText(nativePath);
	setWindowTitle((dir.dirName().isEmpty() ? nativePath : dir.dirName()) + QStringLiteral(" - Quickroom"));
	return true;
}

void BrowserWindow::storeFolderAndSelection() const
{
	QSettings settings;
	settings.setValue(LAST_FOLDER_KEY, _currentPath);
	settings.setValue(SELECTED_ENTRY_KEY, firstSelectedPathInGridOrder(*_grid));
}

bool BrowserWindow::navigateTo(const QString& path, PathFieldHistory history)
{
	const bool samePath = _historyIndex >= 0 && _history[static_cast<size_t>(_historyIndex)] == QDir(path).absolutePath();
	if (!listDirectory(path))
	{
		statusBar()->showMessage(tr("Cannot open \"%1\"").arg(QDir::toNativeSeparators(path)));
		_pathField->setEditText(QDir::toNativeSeparators(_currentPath));
		return false;
	}
	if (history == PathFieldHistory::Record)
		_pathField->addToHistory(QDir::toNativeSeparators(_currentPath));
	if (!samePath)
	{
		// A new navigation discards the forward tail.
		_history.resize(static_cast<size_t>(_historyIndex + 1));
		_history.push_back(_currentPath);
		++_historyIndex;
	}
	updateNavigationActions();
	return true;
}

void BrowserWindow::goBack()
{
	if (_historyIndex > 0 && listDirectory(_history[static_cast<size_t>(_historyIndex - 1)]))
		--_historyIndex;
	updateNavigationActions();
}

void BrowserWindow::goForward()
{
	if (_historyIndex + 1 < static_cast<int>(_history.size()) && listDirectory(_history[static_cast<size_t>(_historyIndex + 1)]))
		++_historyIndex;
	updateNavigationActions();
}

void BrowserWindow::goUp()
{
	QDir dir(_currentPath);
	if (!dir.cdUp())
		return;

	// The parent selects the folder left; its remembered scroll position is kept only when its selection is that folder.
	FolderView& parentView = rememberedFolderViews[pathComparisonKey(dir.absolutePath())];
	if (pathComparisonKey(parentView.currentPath) != pathComparisonKey(_currentPath))
		parentView = FolderView{ .currentPath = _currentPath };
	navigateTo(dir.absolutePath());
}

void BrowserWindow::refresh()
{
	if (!QDir(_currentPath).exists())
	{
		navigateTo(resolveStartFolder(nearestExistingFolder(_currentPath)));
		return;
	}

	std::optional<std::vector<FolderEntry>> listing = listFolder(_currentPath);
	if (!listing)
		return;

	std::unordered_map<QString, FolderEntry> onDisk;
	for (FolderEntry& entry : *listing)
	{
		QString path = entry.path;
		onDisk.emplace(std::move(path), std::move(entry));
	}

	// Afterwards onDisk holds only the entries the grid lacks.
	bool changed = false;
	bool datesChanged = false;
	for (int row = _grid->count() - 1; row >= 0; --row)
	{
		auto* shown = static_cast<GridEntry*>(_grid->item(row));
		const auto found = onDisk.find(shown->path);
		if (found == onDisk.end() || found->second.kind != shown->kind)
		{
			delete _grid->takeItem(row);
			changed = true;
			continue;
		}

		const FolderEntry& current = found->second;
		const bool isFolder = shown->kind == EntryKind::Folder;
		// A file rewritten in place, and any entry downloaded from the cloud or freed to it, needs a new tile.
		if (current.contentsNotLocal != shown->contentsNotLocal
			|| (!isFolder && (current.size != shown->size || current.lastModified != shown->lastModified)))
		{
			_grid->removeCardAt(row);
			changed = true;
		}
		// Entries were added to the folder or removed from it: other files may represent it now.
		else if (isFolder && current.lastModified != shown->lastModified)
		{
			if (QWidget* tile = _grid->cardAt(row))
				static_cast<ThumbnailWidget*>(tile)->reload();
		}
		const bool entryDatesChanged = current.lastModified != shown->lastModified || current.created != shown->created;
		datesChanged = datesChanged || entryDatesChanged;
		static_cast<FolderEntry&>(*shown) = std::move(found->second);
		if (QWidget* tile = entryDatesChanged ? _grid->cardAt(row) : nullptr)
			tile->setToolTip(tileToolTip(*shown));
		onDisk.erase(found);
	}

	// Before the insertions below: they require a sorted grid.
	if (datesChanged && _sortControl->order().sortBy == SortBy::Date)
	{
		_grid->sortItems(Qt::AscendingOrder);
		changed = true;
	}

	// While the grid has tiles, Qt lays out all rows after each insertion to keep the tiles in place. Without tiles, it lays them out once,
	// after the last insertion. So a large batch drops the tiles first, and applyFilters() builds the ones on screen again.
	// Qt does not document this. If it changes, the insertions only get slower.
	const auto addedCount = static_cast<int64_t>(onDisk.size());
	if (addedCount * (_grid->count() + addedCount) > MAX_ROW_LAYOUTS_TO_KEEP_TILES)
		_grid->discardAllCards();

	for (auto& [path, entry] : onDisk)
	{
		auto* item = new GridEntry(std::move(entry), _sortControl->order(), _tileSize);
		_grid->insertItem(sortedInsertionRow(*_grid, *item), item);
		changed = true;
	}

	if (changed)
		applyFilters();
}

void BrowserWindow::applyFilters()
{
	hideRowsFilteredOut();
	_grid->ensureVisibleCardsExist();
	updateCountsAndEmptyMessage();
}

void BrowserWindow::hideRowsFilteredOut()
{
	_grid->filterRows([this](const QListWidgetItem& item) {
		const auto& entry = static_cast<const GridEntry&>(item);
		return isKindShown(entry.kind, _mediaTypeFilter->currentIndex()) && _nameFilter->matches(entry.name);
	});
}

void BrowserWindow::rememberFolderView() const
{
	if (_currentPath.isEmpty())
		return;

	FolderView view;
	if (const QListWidgetItem* current = _grid->currentItem(); current && current->isSelected())
		view.currentPath = static_cast<const GridEntry*>(current)->path;
	if (const MediaGrid::ViewportAnchor anchor = _grid->viewportAnchor(); anchor.item)
	{
		view.anchorPath = static_cast<const GridEntry*>(anchor.item)->path;
		view.anchorTop = anchor.top;
		view.anchorFullyInView = anchor.fullyInView;
	}
	rememberedFolderViews[pathComparisonKey(_currentPath)] = std::move(view);
}

bool BrowserWindow::restoreFolderView()
{
	const auto found = rememberedFolderViews.find(pathComparisonKey(_currentPath));
	if (found == rememberedFolderViews.end())
		return false;

	const FolderView& view = found->second;
	QListWidgetItem* current = shownItemAtPath(*_grid, view.currentPath);
	QListWidgetItem* anchor = shownItemAtPath(*_grid, view.anchorPath);
	if (current)
		_grid->setCurrentItem(current);
	// After setCurrentItem: it scrolls to the item.
	if (anchor)
		_grid->scrollToAnchor({ anchor, view.anchorTop, view.anchorFullyInView });
	else if (current)
		_grid->scrollToItem(current);
	return current || anchor;
}

void BrowserWindow::updateNavigationActions()
{
	_backAction->setEnabled(_historyIndex > 0);
	_forwardAction->setEnabled(_historyIndex + 1 < static_cast<int>(_history.size()));
	_upAction->setEnabled(!QDir(_currentPath).isRoot());
}

void BrowserWindow::activateEntry(const QListWidgetItem* item)
{
	if (!item)
		return;

	const auto& entry = static_cast<const GridEntry&>(*item);
	switch (entry.kind)
	{
	case EntryKind::Folder:
		// Queued: navigating rebuilds the grid, deleting the row and tile whose activation is still being handled.
		QMetaObject::invokeMethod(this, [this, path = entry.path] { navigateTo(path); }, Qt::QueuedConnection);
		break;
	case EntryKind::Image:  viewImage(entry.path);  break;
	case EntryKind::Video:  playVideo(entry.path);  break;
	}
}

void BrowserWindow::viewImage(const QString& path)
{
	const QStringList imagePaths = shownPathsOfKind(*_grid, EntryKind::Image);
	const int startIndex = static_cast<int>(imagePaths.indexOf(path));
	assert_and_return_r(startIndex >= 0, );

	ImageViewerWindow* const viewer = ImageViewerWindow::showForImages(imagePaths, startIndex, this, pathSelector());
	if (!viewer)
		return;

	FileOperations::installDeleteActions(*viewer, entryRemover());
}

void BrowserWindow::playVideo(const QString& path)
{
	if (!QFile::exists(path))
	{
		reportMissingFile(this, path);
		return;
	}

	VideoPlayerWindow* const player = VideoPlayerWindow::createPlayerWindow(path, nullptr);
	FileOperations::installDeleteActions(*player, entryRemover());
	player->setNavigation(shownPathsOfKind(*_grid, EntryKind::Video), pathSelector());
}

void BrowserWindow::comparePhotos(const QStringList& paths)
{
	// Parentless, for a taskbar button of its own.
	if (PhotoCompareWindow* const compareWindow = PhotoCompareWindow::showForFiles(paths, nullptr))
		FileOperations::installDeleteAction(*compareWindow, entryRemover());
}

std::function<void(const QString& path)> BrowserWindow::entryRemover()
{
	return [self = QPointer<BrowserWindow>{ this }](const QString& path) {
		if (self)
			self->removeEntries({ path });
	};
}

std::function<void(const QString& path)> BrowserWindow::pathSelector()
{
	return [self = QPointer<BrowserWindow>{ this }](const QString& path) {
		if (self)
			self->selectAndScrollToPath(path);
	};
}

void BrowserWindow::showEntryContextMenu(QListWidgetItem& item, QPoint globalPos)
{
	const auto& entry = static_cast<const GridEntry&>(item);
	const QString path = entry.path;
	QMenu menu(this);
	menu.addAction(revealInFileManagerActionText(), this, [this, path] { revealInFileManagerInteractive(path, this); });

	const QList<QListWidgetItem*> targetItems = MediaGrid::effectiveSelection(item);
	const QStringList targets = entryPaths(targetItems);

	const bool comparable = targetItems.size() >= 2 && areAllImages(targetItems);
	const QStringList targetImages = imagePathsInGridOrder(*_grid, targetItems);
	if (comparable || !targetImages.empty())
		menu.addSeparator();
	if (comparable)
		menu.addAction(tr("Compare photos"), COMPARE_KEYS, this, [this, targets] { comparePhotos(targets); });
	if (!targetImages.empty())
		menu.addAction(tr("Resize / convert..."), BATCH_CONVERT_KEYS, this, [targetImages] { BatchConvertDialog::showForImages(targetImages); });

	menu.addSeparator();
	menu.addAction(tr("Cut"), CUT_KEYS, this, [targets] { FileOperations::putPathsOnClipboard(targets, true); });
	menu.addAction(tr("Copy"), QKeySequence::Copy, this, [targets] { FileOperations::putPathsOnClipboard(targets, false); });
	const QString copyPathsText = targets.size() == 1 ? tr("Copy full path") : tr("Copy full paths");
	menu.addAction(copyPathsText, COPY_PATHS_KEYS, this, [targets] { FileOperations::putPathsOnClipboardAsText(targets); });
	addTransferSubmenu(menu, TransferKind::Copy, targets);
	addTransferSubmenu(menu, TransferKind::Move, targets);
	if (entry.kind == EntryKind::Folder)
		menu.addAction(tr("Paste into folder"), this, [this, path] { pasteInto(path); })->setEnabled(clipboardHasFiles());

	// Rename and deletion are queued, like folder activation in activateEntry: the tile showing this menu may be among those removed.
	const auto addDeleteAction = [this, &menu, targets](PathDeletion::Mode mode) {
		menu.addAction(FileOperations::deleteActionText(mode), deletionKeys(mode), this, [this, targets, mode] {
			QMetaObject::invokeMethod(this, [this, targets, mode] { deletePaths(targets, mode); }, Qt::QueuedConnection);
		});
	};
	menu.addSeparator();
	if (targets.size() == 1)
	{
		menu.addAction(tr("Rename..."), RENAME_KEYS, this, [this, path] {
			QMetaObject::invokeMethod(this, [this, path] { renameEntry(path); }, Qt::QueuedConnection);
		});
	}
	addDeleteAction(PathDeletion::Mode::Trash);
	addDeleteAction(PathDeletion::Mode::Permanent);

#ifdef Q_OS_WIN
	menu.addSeparator();
	addExplorerContextMenuItem(menu, targets, *this);
#endif

	menu.exec(globalPos);
}

void BrowserWindow::showBackgroundContextMenu(QPoint globalPos)
{
	QMenu menu(this);
	menu.addAction(tr("Paste"), QKeySequence::Paste, this, [this] { pasteInto(_currentPath); })->setEnabled(clipboardHasFiles());
	menu.addSeparator();
	menu.addAction(tr("New folder..."), NEW_FOLDER_KEYS, this, &BrowserWindow::createFolderInShownFolder);
	menu.exec(globalPos);
}

void BrowserWindow::pasteInto(const QString& folder)
{
	if (!clipboardHasFiles())
		return;

#ifdef Q_OS_WIN
	// Not the engine: VMware puts a path on the clipboard before the file exists, and only the shell's Paste handles that.
	FileOperations::startShellPaste(folder);
#else
	const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
	const QStringList sources = FileOperations::localFilePaths(*mime);
	const bool cut = FileOperations::isMarkedAsCut(*mime);
	if (cut)
		QGuiApplication::clipboard()->clear(); // invalidates mime
	FileOperations::startTransfer(cut ? TransferKind::Move : TransferKind::Copy, sources, folder, this);
#endif
}

void BrowserWindow::addTransferSubmenu(QMenu& menu, TransferKind kind, const QStringList& sources)
{
	QMenu* submenu = menu.addMenu(transferMenuTitle(kind));
	const QStringList recentFolders = RecentPaths::read(RECENT_TRANSFER_FOLDERS_KEY);
	const QString currentFolderKey = pathComparisonKey(_currentPath);
	for (qsizetype index = 0; index < recentFolders.size(); ++index)
	{
		const QString& folder = recentFolders[index];
		QAction* action = submenu->addAction(RecentPaths::menuEntryText(index, folder), this, [this, kind, sources, folder] { transferInto(kind, sources, folder); });
		// Disabled, not left out: the other entries keep their numbers.
		action->setEnabled(pathComparisonKey(folder) != currentFolderKey);
	}

	if (!recentFolders.empty())
		submenu->addSeparator();
	const QString startFolder = recentFolders.empty() ? _currentPath : recentFolders.front();
	submenu->addAction(tr("Choose folder..."), this, [this, kind, sources, startFolder] {
		if (const QString folder = QFileDialog::getExistingDirectory(this, transferMenuTitle(kind), startFolder); !folder.isEmpty())
			transferInto(kind, sources, folder);
	});
}

void BrowserWindow::transferInto(TransferKind kind, const QStringList& sources, const QString& folder)
{
	// Not checked when the menu is built: the check can block on an unavailable network share.
	if (!QFileInfo(folder).isDir())
	{
		const QString question = tr("The folder cannot be found:\n%1\n\nRemove it from the recently used folders?").arg(QDir::toNativeSeparators(folder));
		if (QMessageBox::question(this, transferMenuTitle(kind), question) == QMessageBox::Yes)
			RecentPaths::remove(RECENT_TRANSFER_FOLDERS_KEY, folder);
		return;
	}

	RecentPaths::record(RECENT_TRANSFER_FOLDERS_KEY, folder, RECENT_TRANSFER_FOLDERS_SIZE);
	FileOperations::startTransfer(kind, sources, folder, this);
}

void BrowserWindow::updateCutMarks()
{
	_cutPathKeys.clear();
	if (const QMimeData* mime = QGuiApplication::clipboard()->mimeData(); mime && FileOperations::isMarkedAsCut(*mime))
	{
		for (const QString& path : FileOperations::localFilePaths(*mime))
			_cutPathKeys.insert(pathComparisonKey(path));
	}

	for (int row = 0, rows = _grid->count(); row < rows; ++row)
	{
		if (QWidget* card = _grid->cardAt(row))
			setCutMark(card, isCut(static_cast<const GridEntry*>(_grid->item(row))->path));
	}
}

bool BrowserWindow::isCut(const QString& path) const
{
	return !_cutPathKeys.empty() && _cutPathKeys.contains(pathComparisonKey(path));
}

QString BrowserWindow::dropTargetFolder(const QDropEvent& event, const QStringList& sources) const
{
	const QPoint viewportPos = _grid->viewport()->mapFrom(this, event.position().toPoint());
	const auto* entry = _grid->viewport()->rect().contains(viewportPos) ? static_cast<const GridEntry*>(_grid->itemAt(viewportPos)) : nullptr;
	const bool ontoFolderTile = entry && entry->kind == EntryKind::Folder;
	if (!ontoFolderTile && event.source() == _grid)
		return {};

	const QString target = ontoFolderTile ? entry->path : _currentPath;
	const QString targetKey = pathComparisonKey(target);
	const bool intoASource = std::any_of(sources.cbegin(), sources.cend(), [&targetKey](const QString& source) { return pathComparisonKey(source) == targetKey; });
	return intoASource ? QString() : target;
}

Qt::DropAction BrowserWindow::dropAction(const QDropEvent& event, const QString& source, const QString& targetFolder)
{
	const Qt::KeyboardModifiers modifiers = event.modifiers();
#ifdef Q_OS_MACOS
	// Finder's keys: Option copies, Command moves. Qt reports them as Alt and Control.
	const bool copyKey = modifiers.testFlag(Qt::AltModifier);
	const bool moveKey = modifiers.testFlag(Qt::ControlModifier);
#else
	const bool copyKey = modifiers.testFlag(Qt::ControlModifier);
	const bool moveKey = modifiers.testFlag(Qt::ShiftModifier);
#endif
	if (!copyKey && !moveKey && targetFolder != _volumeCheckedDropFolder)
	{
		_volumeCheckedDropFolder = targetFolder;
		_dropFolderOnSourceVolume = FileOperations::isOnSameVolume(source, targetFolder);
	}
	const bool move = !copyKey && (moveKey || _dropFolderOnSourceVolume);
	const Qt::DropAction preferred = move ? Qt::MoveAction : Qt::CopyAction;
	if (event.possibleActions().testFlag(preferred))
		return preferred;
	return event.possibleActions().testFlag(Qt::CopyAction) ? Qt::CopyAction : Qt::IgnoreAction;
}

void BrowserWindow::dragEnterEvent(QDragEnterEvent* event)
{
	if (FileOperations::localFilePaths(*event->mimeData()).empty())
		return;

	_volumeCheckedDropFolder.clear();
	dragMoveEvent(event);
}

void BrowserWindow::dragMoveEvent(QDragMoveEvent* event)
{
	const QStringList sources = FileOperations::localFilePaths(*event->mimeData());
	const QString target = dropTargetFolder(*event, sources);
	const Qt::DropAction action = sources.empty() || target.isEmpty() ? Qt::IgnoreAction : dropAction(*event, sources.front(), target);
	if (action == Qt::IgnoreAction)
	{
		event->ignore();
		return;
	}
	event->setDropAction(action);
	event->accept();
}

void BrowserWindow::dropEvent(QDropEvent* event)
{
	const QStringList sources = FileOperations::localFilePaths(*event->mimeData());
	const QString target = dropTargetFolder(*event, sources);
	const Qt::DropAction action = sources.empty() || target.isEmpty() ? Qt::IgnoreAction : dropAction(*event, sources.front(), target);
	if (action == Qt::IgnoreAction)
	{
		event->ignore();
		return;
	}

	// TargetMoveAction: the source must not delete the files, the move below does.
	event->setDropAction(action == Qt::MoveAction ? Qt::TargetMoveAction : action);
	event->accept();

	// Queued: the drag source waits for this handler, and a message box here would hold it.
	const TransferKind kind = action == Qt::MoveAction ? TransferKind::Move : TransferKind::Copy;
	QMetaObject::invokeMethod(this, [this, kind, sources, target] { FileOperations::startTransfer(kind, sources, target, this); }, Qt::QueuedConnection);
}

void BrowserWindow::selectAndScrollToPath(const QString& path)
{
	if (QListWidgetItem* item = shownItemAtPath(*_grid, path))
	{
		_grid->setCurrentItem(item);
		_grid->scrollToItem(item);
	}
}

QStringList BrowserWindow::selectedPaths() const
{
	return entryPaths(_grid->selectedItems());
}

void BrowserWindow::renameEntry(const QString& path)
{
	const QString newPath = FileOperations::renameInteractive(path, this);
	if (newPath.isEmpty())
		return;

	refresh();
	selectAndScrollToPath(newPath);
}

void BrowserWindow::createFolderInShownFolder()
{
	const QString newPath = FileOperations::createFolderInteractive(_currentPath, this);
	if (newPath.isEmpty())
		return;

	refresh();
	selectAndScrollToPath(newPath);
}

void BrowserWindow::deletePaths(const QStringList& paths, PathDeletion::Mode mode)
{
	removeEntries(FileOperations::deleteWithConfirmation(paths, mode, this));
}

void BrowserWindow::removeEntries(const QSet<QString>& paths)
{
	int rowAfterLastRemoved = -1;
	for (int row = _grid->count() - 1; row >= 0; --row)
	{
		if (!paths.contains(static_cast<const GridEntry*>(_grid->item(row))->path))
			continue;

		delete _grid->takeItem(row);
		// Bottom-up: the first removal sets the row, each one above it shifts that row up.
		rowAfterLastRemoved = rowAfterLastRemoved < 0 ? row : rowAfterLastRemoved - 1;
	}
	if (rowAfterLastRemoved < 0)
		return;

	if (QListWidgetItem* next = nearestShownItem(*_grid, rowAfterLastRemoved))
		_grid->setCurrentItem(next);
	_grid->ensureVisibleCardsExist();
	updateCountsAndEmptyMessage();
}

void BrowserWindow::updateCountsAndEmptyMessage()
{
	int folders = 0, images = 0, videos = 0, hidden = 0;
	for (int row = 0, rows = _grid->count(); row < rows; ++row)
	{
		const auto& entry = static_cast<const GridEntry&>(*_grid->item(row));
		if (_grid->isRowHidden(row))
		{
			++hidden;
			continue;
		}
		switch (entry.kind)
		{
		case EntryKind::Folder: ++folders; break;
		case EntryKind::Image:  ++images;  break;
		case EntryKind::Video:  ++videos;  break;
		}
	}

	QString counts = tr("%1 folder(s), %2 image(s), %3 video(s)").arg(folders).arg(images).arg(videos);
	if (hidden > 0)
		counts += tr(", %1 hidden by filter").arg(hidden);
	_entryCountsLabel->setText(counts);
	statusBar()->clearMessage(); // ends a navigation error message, which hides the counts
	_grid->setEmptyMessage(hidden > 0 ? tr("Nothing here matches the filter.") : tr("No folders or supported media files here."));
}

void BrowserWindow::updateSelectionSummary()
{
	const QList<QListWidgetItem*> selection = _grid->selectedItems();
	if (selection.empty())
	{
		_selectionSummaryLabel->clear();
		return;
	}

	int folders = 0, files = 0;
	flat_map<QString, int, NaturalSort::MapKeyLess> filesPerExtension;
	for (const QListWidgetItem* item : selection)
	{
		const auto& entry = static_cast<const GridEntry&>(*item);
		if (entry.kind == EntryKind::Folder)
		{
			++folders;
			continue;
		}
		++files;
		++filesPerExtension[QFileInfo(entry.name).suffix().toUpper()];
	}

	QStringList extensionTexts;
	for (const auto& [extension, count] : filesPerExtension)
		extensionTexts.push_back(QStringLiteral("%1: %2").arg(extension).arg(count));

	QString summary = tr("Selected: %1 folder(s), %2 file(s)").arg(folders).arg(files);
	if (!extensionTexts.empty())
		summary += QStringLiteral(" (%1)").arg(extensionTexts.join(QStringLiteral(", ")));
	_selectionSummaryLabel->setText(summary);
}

QWidget* BrowserWindow::buildTile(QListWidgetItem* item)
{
	const auto& entry = static_cast<const GridEntry&>(*item);
	const QFileInfo fileInfo(entry.path);
	const bool isVideo = entry.kind == EntryKind::Video;
	const QByteArray suffix = fileInfo.suffix().toLower().toLatin1();
	// A cloud file shows its icon: rendering a preview would download it
	ThumbnailWidget::Source source = entry.kind == EntryKind::Folder ? ThumbnailWidget::Source{ folderSource(entry) }
		: entry.contentsNotLocal ? ThumbnailWidget::Source{ IconSource{ _iconProvider.icon(fileInfo), suffix } }
		: isVideo ? ThumbnailWidget::Source{ VideoFrameSource{ entry.path, suffix } }
		: ThumbnailWidget::Source{ ImageFilesSource{ QStringList{ entry.path } } };

	// No drag or activation of its own: the grid drags the selection and activates the row.
	ThumbnailWidget::Options options = tileOptions(_tileSize.width(), entry.kind, _extraInfo);
	options.infoRowFileSize = static_cast<uint64_t>(entry.size);
	auto* tile = new ThumbnailWidget(std::move(source), tileCaption(entry), options, nullptr);
	tile->setFixedSize(_tileSize);
	tile->setFileTypeIconLookup(&FileTypeIcons::forType);
	tile->setToolTip(tileToolTip(entry));
	setCutMark(tile, isCut(entry.path));
	return tile;
}

QSize BrowserWindow::tileSizeForFirstPicture() const
{
	if (_firstPictureSize.isEmpty())
		return { _tileWidth, _tileWidth };

	// Bounded: a panorama or a tall strip would squeeze every other tile's image
	const double heightPerWidth = std::clamp(static_cast<double>(_firstPictureSize.height()) / _firstPictureSize.width(), 0.5, 2.0);
	const ThumbnailWidget::Options options = tileOptions(_tileWidth, _firstPictureIsVideo ? EntryKind::Video : EntryKind::Image, _extraInfo);
	const QSize chrome = ThumbnailWidget::chromeSize(options, true); // tileCaption is never empty
	const int pictureHeight = static_cast<int>(std::lround((_tileWidth - chrome.width()) * heightPerWidth));
	return { _tileWidth, chrome.height() + (_firstPictureIsVideo ? ThumbnailWidget::filmStripAreaHeight(pictureHeight) : pictureHeight) };
}

void BrowserWindow::zoomTiles(int steps)
{
	const int next = MediaGrid::zoomedSize(_tileWidth, steps, MIN_TILE_WIDTH, MAX_TILE_WIDTH);
	if (next == _tileWidth)
		return;

	_tileWidth = next;
	QSettings{}.setValue(TILE_SIZE_KEY, next);
	_zoomDebounce->start();
}

void BrowserWindow::rebuildTiles()
{
	_grid->discardAllCards();
	_grid->reflowKeepingPosition([this] { _tileSize = tileSizeForFirstPicture(); });
}

void BrowserWindow::closeEvent(QCloseEvent* event)
{
	rememberFolderView();
	storeFolderAndSelection();
	QMainWindow::closeEvent(event);
}

bool BrowserWindow::eventFilter(QObject* watched, QEvent* event)
{
	if (event->type() == QEvent::MouseButtonPress)
	{
		const auto* mouseEvent = static_cast<const QMouseEvent*>(event);
		if (mouseEvent->button() == Qt::BackButton)
		{
			goBack();
			return true;
		}
		if (mouseEvent->button() == Qt::ForwardButton)
		{
			goForward();
			return true;
		}
	}
	return QMainWindow::eventFilter(watched, event);
}
