#include "UiComponents/MediaBrowserWidget.h"
#include "Core/Catalog.h"
#include "Core/Library.h"
#include "DarkroomSettings.h"
#include "MediaDetails.h"
#include "Shortcuts.h"
#include "DarkroomShortcuts.h"
#include "UiComponents/LabelVisuals.h"
#include "UiComponents/LabelSidebar.h"
#include "UiComponents/MediaGrid.h"
#include "UiComponents/MediaItemWidget.h"
#include "UiComponents/NameFilterField.h"
#include "UiComponents/PreviewFrameCountCombo.h"
#include "UiComponents/SegmentedToggle.h"
#include "UiComponents/SortControl.h"
#include "Utils.h"
#include "Windows/CompareWindow.h"
#include "Windows/ImageViewerWindow.h"
#include "Windows/LabelManagement.h"
#include "Windows/LibraryPhotoCompare.h"
#include "Windows/LibraryPlayer.h"
#include "Windows/MediaItemManagement.h"
#include "Windows/MediaRename.h"
#include "Windows/PhotoCompareWindow.h"
#include "Windows/VideoPlayerWindow.h"

#include "compiler/compiler_warnings_control.h"
#include "qtcore_helpers/displayformatting.hpp"
#include "qtcore_helpers/rowselection.hpp"
#include "utils/filemanager.h"
#include "utils/naturalsorting/cnaturalsorterqcollator.h"

DISABLE_COMPILER_WARNINGS
#include <3rdparty/ankerl/unordered_dense.h>

#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QModelIndex>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTimer>
#include <QUrl>
#include <QVariant>
#include <QVBoxLayout>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <tuple>
#include <utility>
#include <vector>

namespace {

// Card width scales with this per-frame height.
const QString CARD_IMAGE_HEIGHT_KEY = QStringLiteral("mainWindow/cardImageHeight");
const QString MEDIA_TYPE_FILTER_KEY = QStringLiteral("mainWindow/mediaTypeFilter");
constexpr int DEFAULT_CARD_IMAGE_HEIGHT = 120;
constexpr int MIN_CARD_IMAGE_HEIGHT = 60;
constexpr int MAX_CARD_IMAGE_HEIGHT = 360;

// Bounds the auto-fit only; a manual drag can exceed it.
constexpr int LABEL_SIDEBAR_MAX_WIDTH = 400;

int cardImageHeight()
{
	return qBound(MIN_CARD_IMAGE_HEIGHT, QSettings{}.value(CARD_IMAGE_HEIGHT_KEY, DEFAULT_CARD_IMAGE_HEIGHT).toInt(), MAX_CARD_IMAGE_HEIGHT);
}

// Cached so sorting never performs filesystem I/O.
struct ItemInfo
{
	bool isBest = false;
	qint64 dateAddedMs = -1; // set only when sorting by it; an unrecorded date is also -1 and sorts as the oldest
	QDateTime fileDate;
	QString name;
};

// The source file's date, or the storage folder's when the source has none, such as a missing file.
// DateKind::Added gives the created date, which orders the items whose date added is not recorded.
QDateTime itemFileDate(const Catalog& catalog, MediaItemId id, int dateKind)
{
	const auto dateAt = [dateKind](const QString& path) {
		const QFileInfo info(path);
		return dateKind == DateKind::Modified ? info.lastModified() : earliestFileDate(info.fileName(), info.birthTime(), info.lastModified());
	};
	const QDateTime sourceDate = dateAt(catalog.sourcePathForMediaItem(id));
	return sourceDate.isValid() ? sourceDate : dateAt(catalog.folderForMediaItem(id));
}

ItemInfo itemInfoFor(const Catalog& catalog, MediaItemId id, const SortOrder& order)
{
	ItemInfo info{ .isBest = catalog.mediaItemHasLabel(id, Catalog::BestLabelId), .name = catalog.displayName(id) };
	if (order.sortBy == SortBy::Date)
	{
		info.fileDate = itemFileDate(catalog, id, order.dateKind);
		if (order.dateKind == DateKind::Added)
			info.dateAddedMs = catalog.mediaItem(id).dateAddedMs;
	}
	return info;
}

class GridItem final : public QListWidgetItem {
public:
	// Shared by every item, set immediately before sortItems()
	static inline SortOrder order;
	// The size hints of every item. A change needs a new item layout.
	static inline QSize photoCardSize, videoCardSize;

	MediaItemId mediaId = MediaItemId::None;
	bool isPhoto = false;
	ItemInfo info;
	// Position among the visible rows; kept here because the card that shows it may not exist yet.
	int displayNumber = 0;

	// Not setSizeHint() on every item: it makes a call through the item, see the MediaGrid class comment.
	QVariant data(int role) const override
	{
		return role == Qt::SizeHintRole ? QVariant{ isPhoto ? photoCardSize : videoCardSize } : QListWidgetItem::data(role);
	}

	bool operator<(const QListWidgetItem& other) const override
	{
		const ItemInfo& b = static_cast<const GridItem&>(other).info;
		if (order.favoritesFirst && info.isBest != b.isBest)
			return info.isBest;
		if (order.sortBy == SortBy::Date)
		{
			const auto dates = [](const ItemInfo& i) { return std::tie(i.dateAddedMs, i.fileDate); };
			return order.descending ? dates(b) < dates(info) : dates(info) < dates(b);
		}

		return order.descending
			? NaturalSort::lessCaseInsensitive(b.name, info.name)
			: NaturalSort::lessCaseInsensitive(info.name, b.name);
	}
};

QString gridCaption(int displayNumber, const QString& name)
{
	return QString::number(displayNumber) + ":  " + name;
}

// From the catalog alone: the source file may be on a slow or disconnected drive.
QString itemToolTip(const Catalog& catalog, MediaItemId id, const QStringList& labelNames)
{
	const Catalog::Entry& entry = catalog.mediaItem(id);
	QStringList lines{ catalog.displayName(id) };
	if (entry.type == Catalog::MediaType::Video)
	{
		lines.push_back(entry.splitIntoFrames ? MediaBrowserWidget::tr("Frames extracted")
		                                      : MediaBrowserWidget::tr("Not extracted yet - middle-click to extract"));
	}
	lines.push_back(MediaBrowserWidget::tr("Labels: %1").arg(labelNames.join(", ")));
	lines.push_back(MediaDetails::line(MediaBrowserWidget::tr("Source"), QDir::toNativeSeparators(entry.sourcePath)));
	if (entry.sourceSize >= 0)
		lines.push_back(MediaDetails::line(MediaBrowserWidget::tr("Size"), MediaDetails::fileSizeText(entry.sourceSize)));
	if (entry.dateAddedMs >= 0)
		lines.push_back(MediaDetails::line(MediaBrowserWidget::tr("Added"), MediaDetails::dateText(QDateTime::fromMSecsSinceEpoch(entry.dateAddedMs))));
	if (entry.durationMs > 0)
		lines.push_back(MediaDetails::line(MediaBrowserWidget::tr("Duration"), millisecondsToClockString(entry.durationMs)));
	return lines.join(u'\n');
}

void applyLabels(Catalog& catalog, MediaItemId id, MediaItemWidget& card)
{
	std::vector<QColor> dotColors;
	QStringList dotNames;
	for (const LabelId labelId : catalog.labelsForMediaItem(id))
	{
		const Catalog::Label* label = catalog.labelById(labelId);
		if (!label)
			continue;
		dotColors.push_back(label->color.isEmpty() ? QColor() : QColor(label->color));
		dotNames.push_back(label->displayName);
	}

	card.setLabelDots(dotColors);
	card.setThumbnailToolTip(itemToolTip(catalog, id, dotNames));
}

// A card can be built at any moment, so everything it shows must derive from (Catalog, GridItem) alone.
void applyItemStateToCard(Catalog& catalog, const GridItem& item, MediaItemWidget& card)
{
	const MediaItemId id = item.mediaId;
	const bool isPhoto = catalog.mediaType(id) == Catalog::MediaType::Photo;

	card.setLabel(gridCaption(item.displayNumber, item.info.name));
	card.setInBest(item.info.isBest);
	card.setFramesExtracted(!isPhoto && catalog.isSplitIntoFrames(id));
	card.setDuration(catalog.durationMsForMediaItem(id));
	applyLabels(catalog, id, card);
}

// Loops over the grid's rows use isRowHidden(row), not item->isHidden(), here and below: see the MediaGrid class comment.

void renumberGridCaptions(MediaGrid* grid)
{
	int visibleNumber = 0;
	for (int row = 0; row < grid->count(); ++row)
	{
		if (grid->isRowHidden(row))
			continue;
		auto* item = static_cast<GridItem*>(grid->item(row));
		item->displayNumber = ++visibleNumber;
		if (auto* card = static_cast<MediaItemWidget*>(grid->cardAt(row)))
			card->setLabel(gridCaption(item->displayNumber, item->info.name));
	}
}

std::vector<MediaItemId> visibleItemsInViewOrder(const QListWidget* grid, const Catalog& catalog, Catalog::MediaType type)
{
	const int count = grid->count();
	std::vector<MediaItemId> items;
	items.reserve(count);
	for (int row = 0; row < count; ++row)
	{
		const auto* item = static_cast<const GridItem*>(grid->item(row));
		if (grid->isRowHidden(row) || catalog.mediaType(item->mediaId) != type)
			continue;
		items.push_back(item->mediaId);
	}
	return items;
}

} // namespace

struct MediaBrowserWidget::GridViewState
{
	QString scrollAnchorKey;
	QSet<QString> selectedKeys;
	QString currentKey;
};

MediaBrowserWidget::MediaBrowserWidget(Library& library, QWidget* parent)
	: QWidget(parent)
	, _library(library)
{
	setupUi();
}

void MediaBrowserWidget::setupUi()
{
	// catalogChanged arrives inside the mutating call stack, so its refresh is queued: rebuilding there would
	// destroy the card or sidebar row whose handler is still running.
	// Zero interval, single shot, coalescing - a multi-item operation's per-item notifications collapse into one rebuild.
	_catalogRefreshTimer = new QTimer(this);
	_catalogRefreshTimer->setSingleShot(true);
	_catalogRefreshTimer->setInterval(0);
	connect(_catalogRefreshTimer, &QTimer::timeout, this, &MediaBrowserWidget::refreshLibraryView);
	connect(&_library, &Library::catalogChanged, this, [this] { _catalogRefreshTimer->start(); });

	auto* rootLayout = new QHBoxLayout(this);
	rootLayout->setContentsMargins(0, 0, 0, 0);
	rootLayout->setSpacing(0);

	_labelSidebar = new LabelSidebar(_library);
	connect(_labelSidebar, &LabelSidebar::filterChanged, this, &MediaBrowserWidget::rebuildGridItems);
	connect(_labelSidebar, &LabelSidebar::addLabelRequested, this, [this] {
		static_cast<void>(LabelManagement::createLabelInteractive(_library.catalog(), window()));
	});
	connect(_labelSidebar, &LabelSidebar::renameLabelRequested, this, [this](LabelId labelId) {
		LabelManagement::renameLabelInteractive(_library.catalog(), labelId, window());
	});
	connect(_labelSidebar, &LabelSidebar::setLabelColorRequested, this, [this](LabelId labelId) {
		LabelManagement::setLabelColorInteractive(_library.catalog(), labelId, window());
	});
	connect(_labelSidebar, &LabelSidebar::deleteLabelRequested, this, [this](LabelId labelId) {
		LabelManagement::deleteLabelInteractive(_library.catalog(), labelId, window());
	});

	auto* rightPanel = new QWidget();
	auto* mainLayout = new QVBoxLayout(rightPanel);
	mainLayout->setContentsMargins(0, 0, 0, 0);
	mainLayout->setSpacing(0);

	auto* headerWidget = new QWidget();
	auto* headerLayout = new QHBoxLayout(headerWidget);
	headerLayout->setContentsMargins(0, 4, 4, 4);
	headerLayout->setSpacing(4);

	_nameFilter = new NameFilterField();
	connect(_nameFilter, &QLineEdit::textChanged, this, &MediaBrowserWidget::applyNameFilter);
	headerLayout->addWidget(_nameFilter, 0, Qt::AlignVCenter);

	_mediaTypeFilter = new SegmentedToggle({ tr("All"), tr("Videos"), tr("Photos") });
	_mediaTypeFilter->setCurrentIndex(qBound(0, QSettings{}.value(MEDIA_TYPE_FILTER_KEY, 0).toInt(), 2));
	connect(_mediaTypeFilter, &SegmentedToggle::currentChanged, this, [this](int index) {
		QSettings{}.setValue(MEDIA_TYPE_FILTER_KEY, index);
		rebuildGridItems();
	});
	headerLayout->addWidget(_mediaTypeFilter, 0, Qt::AlignVCenter);

	auto* focusFilterShortcut = new QShortcut(QKeySequence("Ctrl+F"), this);
	focusFilterShortcut->setContext(Qt::ApplicationShortcut);
	connect(focusFilterShortcut, &QShortcut::activated, this, [this] {
		window()->raise();
		window()->activateWindow();
		_nameFilter->setFocus();
		_nameFilter->selectAll();
	});

	headerLayout->addStretch(1);

	const int savedFrameCount = QSettings{}.value(Settings::PreviewFrameCount, Defaults::PreviewFrameCount).toInt();
	_previewFrameCountCombo = new PreviewFrameCountCombo(savedFrameCount);

	connect(_previewFrameCountCombo, &QComboBox::currentIndexChanged, this, [this] {
		QSettings{}.setValue(Settings::PreviewFrameCount, previewFrameCount());
		rebuildAllCards();
	});
	headerLayout->addWidget(_previewFrameCountCombo, 0, Qt::AlignVCenter);

	_sortControl = new SortControl(QStringLiteral("mainWindow"), SortOrder{ .sortBy = SortBy::Date, .dateKind = DateKind::Created, .descending = true },
		SortControl::NameField | SortControl::DateField | SortControl::DateAddedOption | SortControl::FavoritesOption);
	connect(_sortControl, &SortControl::changed, this, &MediaBrowserWidget::resortMediaGrid);
	headerLayout->addWidget(_sortControl, 0, Qt::AlignVCenter);

	mainLayout->addWidget(headerWidget);

	_mediaGrid = new MediaGrid();
	// Video and photo cards have different fixed sizes.
	_mediaGrid->setUniformItemSizes(false);
	_mediaGrid->setDragEnabled(true);
	_mediaGrid->setDragUrlsProvider([this](const QList<QListWidgetItem*>& items) { return dragUrlsForItems(items); });
	_mediaGrid->setCardFactory([this](QListWidgetItem* item) { return buildMediaCard(item); });
	_mediaGrid->setZoomHandler([this](int steps) { zoomCards(steps); });
	connect(_mediaGrid, &QListWidget::itemSelectionChanged, this, &MediaBrowserWidget::selectionChanged);

	mainLayout->addWidget(_mediaGrid, 1);

	// Coalesce wheel steps into one grid rebuild.
	_gridZoomDebounce = new QTimer(this);
	_gridZoomDebounce->setSingleShot(true);
	_gridZoomDebounce->setInterval(80);
	connect(_gridZoomDebounce, &QTimer::timeout, this, &MediaBrowserWidget::rebuildAllCards);

	_splitter = new QSplitter(Qt::Horizontal);
	_splitter->setObjectName("labelPaneSplitter"); // the window's enablePersistence saves named splitters
	_splitter->addWidget(_labelSidebar);
	_splitter->addWidget(rightPanel);
	_splitter->setStretchFactor(0, 0);
	_splitter->setStretchFactor(1, 1);
	_splitter->setCollapsible(0, false);
	rootLayout->addWidget(_splitter);

	// Connected last: the fit needs _splitter, and the sidebar can announce a width as soon as it is laid out.
	// Queued: the announcement can arrive inside QSplitter's own layout pass, which would overwrite setSizes() made there.
	connect(_labelSidebar, &LabelSidebar::preferredWidthChanged, this, &MediaBrowserWidget::fitLabelSidebarWidth, Qt::QueuedConnection);
}

void MediaBrowserWidget::activateMediaItem(MediaItemId id)
{
	if (_library.catalog().mediaType(id) == Catalog::MediaType::Photo)
		viewPhoto(id);
	else
		playVideo(id);
}

void MediaBrowserWidget::viewPhoto(MediaItemId id)
{
	const Catalog& catalog = _library.catalog();
	const QString sourcePath = catalog.sourcePathForMediaItem(id);
	if (!QFile::exists(sourcePath))
	{
		reportMissingFile(window(), sourcePath);
		return;
	}

	QStringList paths;
	int startIndex = -1;
	for (const MediaItemId photoId : visiblePhotosInViewOrder())
	{
		if (photoId == id)
			startIndex = static_cast<int>(paths.size());
		paths << catalog.sourcePathForMediaItem(photoId);
	}

	if (startIndex < 0) // Not in the grid's current view: nothing to browse through, so show it alone
	{
		paths = { sourcePath };
		startIndex = 0;
	}

	ImageViewerWindow* const viewer = ImageViewerWindow::showForImages(std::move(paths), startIndex, window(),
		[this](const QString& path) { selectAndScrollToMediaItem(_library.catalog().mediaItemAtSourcePath(path)); });
	if (!viewer)
		return;

	auto* bestAction = new QAction(tr("Best"), viewer);
	bestAction->setCheckable(true);
	bestAction->setShortcut(QKeySequence(Qt::Key_B));
	connect(bestAction, &QAction::triggered, viewer, [this, viewer] {
		if (const MediaItemId shownId = _library.catalog().mediaItemAtSourcePath(viewer->currentImagePath()); shownId != MediaItemId::None)
			toggleBest(shownId);
	});
	viewer->addImageAction(bestAction, [this, bestAction](const QString& path) {
		const Catalog& catalog = _library.catalog();
		const MediaItemId shownId = catalog.mediaItemAtSourcePath(path);
		bestAction->setEnabled(shownId != MediaItemId::None);
		bestAction->setChecked(catalog.mediaItemHasLabel(shownId, Catalog::BestLabelId));
	});

	viewer->setRemovalActions(
		{ tr("Remove from library (untrack)"), [this](const QString& path) { return untrackMediaItemAndReportGone(path); } },
		{ tr("Delete"), [this](const QString& path) { return deleteMediaItemAndReportGone(path); } });
}

void MediaBrowserWidget::playVideo(MediaItemId id)
{
	const QString sourcePath = _library.catalog().sourcePathForMediaItem(id);
	if (!QFile::exists(sourcePath))
	{
		reportMissingFile(window(), sourcePath);
		return;
	}

	VideoPlayerWindow* const playerWindow = LibraryPlayer::open(_library, sourcePath, nullptr);

	QStringList navigationPaths;
	for (const MediaItemId videoId : visibleVideosInViewOrder())
		navigationPaths << _library.catalog().sourcePathForMediaItem(videoId);
	playerWindow->setNavigation(std::move(navigationPaths),
		[this](const QString& path) { selectAndScrollToMediaItem(_library.catalog().mediaItemAtSourcePath(path)); });

	playerWindow->setRemovalActions(
		{ tr("Remove from library (untrack)"), [this](const QString& path) { return untrackMediaItemAndReportGone(path); } },
		{ tr("Delete"), [this](const QString& path) { return deleteMediaItemAndReportGone(path); } });
}

void MediaBrowserWidget::showMediaItemContextMenu(MediaItemId id, const QPoint& globalPos)
{
	Catalog& catalog = _library.catalog();
	const std::vector<MediaItemId> selection = effectiveSelection(id);
	const QString folderPath = catalog.folderForMediaItem(id);
	const bool isPhoto = catalog.mediaType(id) == Catalog::MediaType::Photo;

	QMenu menu(window());
	const auto addActionWithShortcut = [&menu, this](
			const QString& text, const QKeySequence& shortcut, auto&& slot) {
		QAction* action = menu.addAction(text, this, std::forward<decltype(slot)>(slot));
		action->setShortcut(shortcut);
		action->setShortcutContext(Qt::WidgetShortcut);
	};

	size_t videoCount = 0;
	for (const MediaItemId selectedId : selection)
		if (catalog.mediaType(selectedId) == Catalog::MediaType::Video)
			++videoCount;
	const bool selectionAllVideos = videoCount == selection.size();
	const bool selectionAllPhotos = videoCount == 0;

	if (selectionAllVideos)
	{
		menu.addAction(selection.size() > 1 ? tr("Compare selected") : tr("Inspect"), this, [this, selection] {
			QStringList folders;
			for (const MediaItemId selectedId : selection)
				folders << _library.catalog().folderForMediaItem(selectedId);
			auto* compareWindow = new CompareWindow(folders, window());
			compareWindow->setAttribute(Qt::WA_DeleteOnClose);
			compareWindow->show();
		});
		menu.addSeparator();
	}

	if (selectionAllPhotos && selection.size() >= 2)
	{
		menu.addAction(tr("Compare photos"), this, [this, selection] { comparePhotos(selection); });
		menu.addSeparator();
	}

	if (!isPhoto)
	{
		menu.addAction(tr("Open frame folder"), this, [folderPath, this] {
			if (!openFolderInFileManager(folderPath))
				reportMissingFile(window(), folderPath);
		});
	}
	menu.addAction(isPhoto ? tr("Open photo") : tr("Play source video"), this, [this, id] {
		openInSystemApp(window(), _library.catalog().sourcePathForMediaItem(id));
	});
	menu.addAction(tr("Locate source file"), this, [this, id] {
		const QString sourcePath = _library.catalog().sourcePathForMediaItem(id);
		if (sourcePath.isEmpty())
			QMessageBox::warning(window(), tr("Error"), tr("No source file is recorded for this item."));
		else
			revealInFileManagerInteractive(sourcePath, window());
	});
	menu.addAction(tr("Copy source path to clipboard"), this, [this, id] {
		const QString sourcePath = _library.catalog().sourcePathForMediaItem(id);
		if (!sourcePath.isEmpty())
			QApplication::clipboard()->setText(QDir::toNativeSeparators(sourcePath));
	});
	addActionWithShortcut(isPhoto ? tr("Rename photo") : tr("Rename media file"), QKeySequence(Shortcuts::Rename),
		[this, id] { renameMediaItemInteractive(id); });
	menu.addSeparator();

	const bool inBest = catalog.mediaItemHasLabel(id, Catalog::BestLabelId);
	menu.addAction(inBest ? tr("Remove from Best") : tr("Add to Best"), this, [this, id] {
		toggleBest(id);
	});

	ankerl::unordered_dense::map<LabelId, int> selectedItemCounts;
	for (const MediaItemId selectedId : selection)
		for (const LabelId labelId : catalog.mediaItem(selectedId).labelIds)
			++selectedItemCounts[labelId];

	std::vector<LabelVisuals::ChecklistRow> labelRows;
	for (const Catalog::Label& label : catalog.allLabels())
	{
		if (label.isVirtual())
			continue;
		const LabelId labelId = label.id;

		labelRows.push_back({ label.displayName, QColor(label.color),
			LabelVisuals::presenceForCount(selectedItemCounts[labelId], static_cast<int>(selection.size())),
			[this, selection, labelId](bool addToAll) {
				if (!addToAll)
				{
					_library.catalog().removeLabel(selection, labelId);
					return;
				}
				Catalog::BatchScope batch(_library.catalog());
				for (const MediaItemId selectedId : selection)
					_library.catalog().addLabel(selectedId, labelId);
			} });
	}
	LabelVisuals::buildChecklistMenu(menu.addMenu(tr("Labels")), std::move(labelRows));
	menu.addSeparator();

	addActionWithShortcut(
		selection.size() > 1
			? tr("Remove %1 items from library (untrack)").arg(selection.size())
			: tr("Remove from library (untrack)"),
		QKeySequence(Shortcuts::RemoveFromList), [this, selection] { removeMediaItemsFromLibraryInteractive(selection); });
	addActionWithShortcut(selection.size() > 1 ? tr("Delete (%1 items)").arg(selection.size()) : tr("Delete"),
		QKeySequence(Shortcuts::DeleteFile), [this, selection] { deleteMediaItemsInteractive(selection); });

	menu.exec(globalPos);
}

void MediaBrowserWidget::removeMediaItemsFromLibrary(const std::vector<MediaItemId>& ids)
{
	syncViewsAfterRemoval(MediaItemManagement::removeItemsFromLibrary(_library.catalog(), ids, window()));
}

void MediaBrowserWidget::deleteMediaItemsInteractive(const std::vector<MediaItemId>& selection)
{
	syncViewsAfterRemoval(MediaItemManagement::deleteItemsInteractive(_library.catalog(), selection, window()));
}

void MediaBrowserWidget::removeMediaItemsFromLibraryInteractive(const std::vector<MediaItemId>& selection)
{
	syncViewsAfterRemoval(MediaItemManagement::removeItemsFromLibraryInteractive(_library.catalog(), selection, window()));
}

void MediaBrowserWidget::syncViewsAfterRemoval(const MediaItemManagement::RemovalResult& result)
{
	if (result.storageRefreshRequired)
		refreshLibraryView();
	for (const QString& folderPath : result.affectedFrameFolders)
		emit frameFolderPathChanged(folderPath, {}, {});
}

bool MediaBrowserWidget::deleteMediaItemAndReportGone(const QString& sourcePath)
{
	const MediaItemId id = _library.catalog().mediaItemAtSourcePath(sourcePath);
	if (id == MediaItemId::None)
		return false;
	deleteMediaItemsInteractive({ id });
	return !_library.catalog().containsMediaItem(id);
}

bool MediaBrowserWidget::untrackMediaItemAndReportGone(const QString& sourcePath)
{
	const MediaItemId id = _library.catalog().mediaItemAtSourcePath(sourcePath);
	if (id == MediaItemId::None)
		return false;
	removeMediaItemsFromLibraryInteractive({ id });
	return !_library.catalog().containsMediaItem(id);
}

void MediaBrowserWidget::renameMediaItemInteractive(MediaItemId id)
{
	const MediaRename::Result result = MediaRename::renameItemInteractive(_library.catalog(), id, window());
	if (!result.renamed)
		return;

	if (!result.oldFolderPath.isEmpty())
		emit frameFolderPathChanged(result.oldFolderPath, result.newFolderPath, result.newName);
}

void MediaBrowserWidget::deleteSelectedMediaItemsInteractive()
{
	deleteMediaItemsInteractive(selectedMediaItems());
}

void MediaBrowserWidget::removeSelectedMediaItemsFromLibraryInteractive()
{
	removeMediaItemsFromLibraryInteractive(selectedMediaItems());
}

void MediaBrowserWidget::renameSelectedMediaItemInteractive()
{
	const std::vector<MediaItemId> selection = selectedMediaItems();
	if (selection.size() == 1)
		renameMediaItemInteractive(selection.front());
}

void MediaBrowserWidget::compareSelectedPhotos()
{
	const std::vector<MediaItemId> selection = selectedMediaItems();
	const bool photosOnly = std::all_of(selection.cbegin(), selection.cend(),
		[this](MediaItemId id) { return _library.catalog().mediaType(id) == Catalog::MediaType::Photo; });
	comparePhotos(photosOnly ? selection : std::vector<MediaItemId>{});
}

void MediaBrowserWidget::comparePhotos(const std::vector<MediaItemId>& photoIds)
{
	QStringList paths;
	for (const MediaItemId id : photoIds)
		paths << _library.catalog().sourcePathForMediaItem(id);
	if (PhotoCompareWindow* const compareWindow = PhotoCompareWindow::showForFiles(paths, window()))
		LibraryPhotoCompare::installDeleteAction(*compareWindow, _library);
}

void MediaBrowserWidget::saveSettings()
{
	QVariantList activeIds;
	for (const LabelId id : _labelSidebar->activeLabelIds())
		activeIds.push_back(static_cast<qulonglong>(toUInt64(id)));
	QSettings{}.setValue("mainWindow/activeLabelIds", activeIds);
	QSettings{}.setValue("mainWindow/labelsAndMode", _labelSidebar->isAndMode());
	QSettings{}.setValue("mainWindow/scrollAnchor", topAnchorKey());
}

void MediaBrowserWidget::restoreSettings()
{
	QList<LabelId> activeIds;
	for (const QVariant& v : QSettings{}.value("mainWindow/activeLabelIds").toList())
		activeIds.push_back(labelIdFromUInt64(v.toULongLong()));
	const bool andMode = QSettings{}.value("mainWindow/labelsAndMode", false).toBool();
	_labelSidebar->setActiveFilter(activeIds, andMode);

	const QString scrollAnchorKey = QSettings{}.value("mainWindow/scrollAnchor").toString();
	// The wrapped grid's final geometry is available only after post-show resize events. Build rows then, restore
	// the persisted position against that layout, and only afterward materialize the cards around it.
	QMetaObject::invokeMethod(this, [this, scrollAnchorKey] {
		rebuildGridRows();
		scrollGridToAnchorKey(scrollAnchorKey);
		_mediaGrid->ensureVisibleCardsExist();
	}, Qt::QueuedConnection);
}

void MediaBrowserWidget::resetForLibrarySwitch()
{
	// rebuildGridItems() captures the scroll anchor before rebuilding: clearing first drops the old library's.
	_mediaGrid->clear();
	_labelSidebar->setActiveFilter({}, _labelSidebar->isAndMode());
}

// Keep sidebar rebuilding out of rebuildGridItems(): that function can run from a sidebar item's click signal.
void MediaBrowserWidget::refreshLibraryView()
{
	_catalogRefreshTimer->stop(); // drops a queued repeat of the work done here
	rebuildGridItems();
	_labelSidebar->refresh();
}

void MediaBrowserWidget::fitLabelSidebarWidth()
{
	const QList<int> paneWidths = _splitter->sizes();
	const int fitted = qMax(paneWidths[0], qMin(_labelSidebar->sizeHint().width(), LABEL_SIDEBAR_MAX_WIDTH));
	if (fitted == paneWidths[0])
		return;

	_splitter->setSizes({ fitted, paneWidths[0] + paneWidths[1] - fitted });
}

int MediaBrowserWidget::previewFrameCount() const
{
	return _previewFrameCountCombo->frameCount();
}

void MediaBrowserWidget::installGridAction(QAction* action)
{
	_mediaGrid->addAction(action);
}

bool MediaBrowserWidget::isGridDragSource(const QObject* source) const
{
	return source == _mediaGrid;
}

void MediaBrowserWidget::zoomCards(int steps)
{
	const int current = cardImageHeight();
	const int next = MediaGrid::zoomedSize(current, steps, MIN_CARD_IMAGE_HEIGHT, MAX_CARD_IMAGE_HEIGHT);
	if (next == current)
		return;

	QSettings{}.setValue(CARD_IMAGE_HEIGHT_KEY, next);
	_gridZoomDebounce->start();
}

std::vector<MediaItemId> MediaBrowserWidget::mediaItemsMatchingFilters() const
{
	const Catalog& catalog = _library.catalog();

	const QList<LabelId> activeLabelIds = _labelSidebar->activeLabelIds();
	const bool everyLabelRequired = _labelSidebar->isAndMode();
	const auto matchesLabels = [&](const Catalog::Entry& entry) {
		if (activeLabelIds.empty())
			return true;
		const auto hasLabel = [&](LabelId labelId) { return entry.labelIds.contains(labelId); };
		return everyLabelRequired ? std::ranges::all_of(activeLabelIds, hasLabel) : std::ranges::any_of(activeLabelIds, hasLabel);
	};

	const int typeFilterIdx = _mediaTypeFilter->currentIndex();
	const auto matchesType = [&](const Catalog::Entry& entry) {
		return typeFilterIdx == 0 || entry.type == (typeFilterIdx == 2 ? Catalog::MediaType::Photo : Catalog::MediaType::Video);
	};

	std::vector<MediaItemId> mediaItems;
	for (const auto& [id, entry] : catalog.mediaItems().asKeyValueRange())
		if (matchesType(entry) && matchesLabels(entry))
			mediaItems.push_back(id);
	return mediaItems;
}

MediaItemWidget* MediaBrowserWidget::buildMediaCard(QListWidgetItem* item)
{
	const auto& gridItem = *static_cast<GridItem*>(item);
	const MediaItemId id = gridItem.mediaId;

	Catalog& catalog = _library.catalog();
	const bool isPhoto = catalog.mediaType(id) == Catalog::MediaType::Photo;
	QStringList previewPaths;
	if (isPhoto)
	{
		previewPaths.push_back(catalog.sourcePathForMediaItem(id));
	}
	else
	{
		// Fall back to full-size frames when the preview cache is missing.
		const QString folderPath = catalog.folderForMediaItem(id);
		QDir frameSource(Catalog::previewDirFor(folderPath));
		QStringList imageFiles = listFrameImageFiles(frameSource);
		if (imageFiles.empty())
		{
			frameSource.setPath(folderPath);
			imageFiles = listFrameImageFiles(frameSource);
		}

		previewPaths = pickEvenlySpacedFrames(frameSource, imageFiles, previewFrameCount());
	}

	auto* card = new MediaItemWidget(
		isPhoto ? _photoCanvas : _videoCanvas,
		previewPaths, QString(),
		gridItem.info.isBest,
		[this, id] { toggleBest(id); },
		[this, id] { activateMediaItem(id); },
		[this, id](QPoint globalPos) { showMediaItemContextMenu(id, globalPos); },
		/* dynamic size hint */false,
		/* film strip */ !isPhoto
	);
	if (!isPhoto)
		card->setOnMiddleButtonClick([this, id] { emit inspectVideoFramesRequested(id); });

	// Defer rebuilding the grid until this card's dropEvent has unwound.
	card->setOnLabelDropped([this, id](const QString& labelId) {
		const std::vector<MediaItemId> targets = effectiveSelection(id);
		const LabelId dropped = labelIdFromString(labelId);
		const uint64_t libraryGeneration = _library.generation();
		QMetaObject::invokeMethod(this, [this, libraryGeneration, targets, dropped] {
			if (_library.generation() != libraryGeneration)
				return;
			Catalog::BatchScope batch(_library.catalog());
			for (const MediaItemId target : targets)
				_library.catalog().addLabel(target, dropped);
		}, Qt::QueuedConnection);
	});

	applyItemStateToCard(catalog, gridItem, *card);
	return card;
}

void MediaBrowserWidget::updateCardCanvasSizes()
{
	const int imageHeight = cardImageHeight();
	// Make each video span the same grid width as previewFrameCount photo cards.
	_photoCanvas = { imageHeight, imageHeight };
	_videoCanvas = { MediaItemWidget::videoCanvasWidthForTiling(imageHeight, previewFrameCount(), _mediaGrid->spacing()), imageHeight };
}

// Every card of one media type is the same size, and rows need their hint before any card exists.
QSize MediaBrowserWidget::cardSizeHintFor(bool isPhoto) const
{
	MediaItemWidget probe{
		isPhoto ? _photoCanvas : _videoCanvas,
		{}, QString(),
		false,
		{}, {}, {},
		/* dynamic size hint */ false,
		/* film strip */ !isPhoto
	};
	return probe.sizeHint();
}

void MediaBrowserWidget::updateItemSizes()
{
	GridItem::photoCardSize = cardSizeHintFor(/* isPhoto */ true);
	GridItem::videoCardSize = cardSizeHintFor(/* isPhoto */ false);
}

void MediaBrowserWidget::rebuildGridItems()
{
	const GridViewState viewState = captureGridViewState();
	rebuildGridRows();

	// Restore against the final post-filter layout; materialize only then, so no cards are built at the pre-restore scroll position.
	restoreGridViewState(viewState);
	_mediaGrid->ensureVisibleCardsExist();
}

void MediaBrowserWidget::rebuildGridRows()
{
	_mediaGrid->clear();

	updateCardCanvasSizes();
	updateItemSizes();

	Catalog& catalog = _library.catalog();

	GridItem::order = _sortControl->order();

	const std::vector<MediaItemId> mediaItems = mediaItemsMatchingFilters();

	_mediaGrid->setEmptyMessage(catalog.mediaItemCount() == 0
		? tr("The library is empty.\nDrop media files here, or use Tools > Import.")
		: tr("No items match the current filters."));

	for (const MediaItemId id : mediaItems)
	{
		auto* item = new GridItem();
		item->mediaId = id;
		item->isPhoto = catalog.mediaType(id) == Catalog::MediaType::Photo;
		item->info = itemInfoFor(catalog, id, GridItem::order);
		_mediaGrid->addItem(item);
	}

	_mediaGrid->sortItems(Qt::AscendingOrder);
	applyNameFilterToRows();
}

void MediaBrowserWidget::rebuildAllCards()
{
	updateCardCanvasSizes();
	_mediaGrid->discardAllCards();
	_mediaGrid->reflowKeepingPosition([this] { updateItemSizes(); });
}

QString MediaBrowserWidget::topAnchorKey() const
{
	for (int row = 0; row < _mediaGrid->count(); ++row)
	{
		if (!_mediaGrid->isRowHidden(row) && _mediaGrid->visualRect(_mediaGrid->model()->index(row, 0)).bottom() >= 0)
			return toString(static_cast<const GridItem*>(_mediaGrid->item(row))->mediaId);
	}
	return {};
}

void MediaBrowserWidget::scrollGridToAnchorKey(const QString& anchorKey)
{
	if (anchorKey.isEmpty())
		return;
	for (int row = 0; row < _mediaGrid->count(); ++row)
	{
		QListWidgetItem* item = _mediaGrid->item(row);
		if (!_mediaGrid->isRowHidden(row) && toString(static_cast<const GridItem*>(item)->mediaId) == anchorKey)
		{
			_mediaGrid->scrollToItem(item, QAbstractItemView::PositionAtTop);
			return;
		}
	}
}

void MediaBrowserWidget::selectAndScrollToMediaItem(MediaItemId id)
{
	for (int row = 0; row < _mediaGrid->count(); ++row)
	{
		QListWidgetItem* const item = _mediaGrid->item(row);
		if (_mediaGrid->isRowHidden(row) || static_cast<const GridItem*>(item)->mediaId != id)
			continue;

		_mediaGrid->setCurrentItem(item, QItemSelectionModel::ClearAndSelect);
		_mediaGrid->scrollToItem(item);
		return;
	}
}

MediaBrowserWidget::GridViewState MediaBrowserWidget::captureGridViewState() const
{
	GridViewState state;
	state.scrollAnchorKey = topAnchorKey();
	for (const QListWidgetItem* item : _mediaGrid->selectedItems())
		state.selectedKeys.insert(toString(static_cast<const GridItem*>(item)->mediaId));
	if (const QListWidgetItem* current = _mediaGrid->currentItem())
		state.currentKey = toString(static_cast<const GridItem*>(current)->mediaId);
	return state;
}

void MediaBrowserWidget::restoreGridViewState(const GridViewState& state)
{
	if (!state.selectedKeys.empty() || !state.currentKey.isEmpty())
	{
		std::vector<QModelIndex> selectedRows;
		QListWidgetItem* currentItem = nullptr;
		{
			const QSignalBlocker blocker{ _mediaGrid };
			for (int row = 0; row < _mediaGrid->count(); ++row)
			{
				if (_mediaGrid->isRowHidden(row))
					continue;
				auto* item = static_cast<GridItem*>(_mediaGrid->item(row));
				const QString key = toString(item->mediaId);
				if (state.selectedKeys.contains(key))
					selectedRows.push_back(_mediaGrid->model()->index(row, 0));
				if (!state.currentKey.isEmpty() && key == state.currentKey)
					currentItem = item;
			}
			selectOnlyRows(*_mediaGrid->selectionModel(), selectedRows, OnShiftClick::KeepRows);
			if (currentItem)
				_mediaGrid->setCurrentItem(currentItem, QItemSelectionModel::NoUpdate);
		}
		emit selectionChanged();
	}

	scrollGridToAnchorKey(state.scrollAnchorKey);
}

// Reorder existing cards to avoid re-decoding their thumbnails.
void MediaBrowserWidget::resortMediaGrid()
{
	const int count = _mediaGrid->count();
	if (count == 0)
		return;

	Catalog& catalog = _library.catalog();

	GridItem::order = _sortControl->order();

	for (int row = 0; row < count; ++row)
	{
		auto* item = static_cast<GridItem*>(_mediaGrid->item(row));
		item->info = itemInfoFor(catalog, item->mediaId, GridItem::order);
	}

	_mediaGrid->sortItems(Qt::AscendingOrder);
	renumberGridCaptions(_mediaGrid);
	_mediaGrid->ensureVisibleCardsExist();
}

void MediaBrowserWidget::applyNameFilterToRows()
{
	_mediaGrid->filterRows([this](const QListWidgetItem& item) { return _nameFilter->matches(static_cast<const GridItem&>(item).info.name); });
	renumberGridCaptions(_mediaGrid);
}

void MediaBrowserWidget::applyNameFilter()
{
	applyNameFilterToRows();
	_mediaGrid->ensureVisibleCardsExist();
}

std::vector<MediaItemId> MediaBrowserWidget::selectedMediaItems() const
{
	const QList<QListWidgetItem*> selectedItems = _mediaGrid->selectedItems();
	std::vector<MediaItemId> selected;
	selected.reserve(selectedItems.size());
	for (const QListWidgetItem* item : selectedItems)
		selected.push_back(static_cast<const GridItem*>(item)->mediaId);
	return selected;
}

std::vector<MediaItemId> MediaBrowserWidget::visibleVideosInViewOrder() const
{
	return visibleItemsInViewOrder(_mediaGrid, _library.catalog(), Catalog::MediaType::Video);
}

std::vector<MediaItemId> MediaBrowserWidget::visiblePhotosInViewOrder() const
{
	return visibleItemsInViewOrder(_mediaGrid, _library.catalog(), Catalog::MediaType::Photo);
}

std::vector<MediaItemId> MediaBrowserWidget::effectiveSelection(MediaItemId target) const
{
	std::vector<MediaItemId> selected = selectedMediaItems();
	if (std::find(selected.cbegin(), selected.cend(), target) == selected.cend())
		selected = { target };
	return selected;
}

QList<QUrl> MediaBrowserWidget::dragUrlsForItems(const QList<QListWidgetItem*>& items) const
{
	const Catalog& catalog = _library.catalog();
	QList<QUrl> urls;
	urls.reserve(items.size());
	for (const QListWidgetItem* item : items)
	{
		const QString path = catalog.sourcePathForMediaItem(static_cast<const GridItem*>(item)->mediaId);
		if (!path.isEmpty() && QFile::exists(path))
			urls.push_back(QUrl::fromLocalFile(path));
	}
	return urls;
}

void MediaBrowserWidget::toggleBest(MediaItemId id)
{
	Catalog& catalog = _library.catalog();
	if (catalog.mediaItemHasLabel(id, Catalog::BestLabelId))
		catalog.removeLabel(id, Catalog::BestLabelId);
	else
		catalog.addLabel(id, Catalog::BestLabelId);
}
