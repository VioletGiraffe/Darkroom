#pragma once

#include "FolderWatcher.h"
#include "Windows/PathDeletion.h"
#include "compiler/compiler_warnings_control.h"
#include "fileoperations/fileoperationtypes.h"

DISABLE_COMPILER_WARNINGS
#include <QFileIconProvider>
#include <QMainWindow>
#include <QSet>
#include <QSize>
#include <QString>
#include <QStringList>
RESTORE_COMPILER_WARNINGS

#include <functional>
#include <memory>
#include <vector>

class CHistoryComboBox;
class CLabelElided;
class MediaGrid;
class NameFilterField;
class QAction;
class QCloseEvent;
class QDragEnterEvent;
class QDragMoveEvent;
class QDropEvent;
class QListWidgetItem;
class QMenu;
class QTimer;
class SegmentedToggle;
class SortControl;

// Quickroom's main window: a filesystem browser showing folders and media items as a thumbnail grid.
// Double-click opens folders in place, images in ImageViewerWindow, videos in VideoPlayerWindow.
class BrowserWindow final : public QMainWindow
{
public:
	// Record: a successful navigation adds its folder to the path field's dropdown
	enum class PathFieldHistory { Skip, Record };

	// Creates a self-deleting browser window at folder, or at the remembered folder when folder is empty.
	// selectPath becomes the current item if the listed folder contains it.
	// Without selectPath: the folder's view as last left during this run, else the entry stored with the remembered folder.
	static BrowserWindow* showForFolder(const QString& folder = {}, const QString& selectPath = {}, PathFieldHistory history = PathFieldHistory::Skip);

protected:
	void closeEvent(QCloseEvent* event) override;
	// Forwards mouse back/forward buttons from the grid viewport to history navigation.
	bool eventFilter(QObject* watched, QEvent* event) override;

	// Files dropped anywhere on the window are copied or moved into the folder shown, or into the folder tile under the cursor.
	void dragEnterEvent(QDragEnterEvent* event) override;
	void dragMoveEvent(QDragMoveEvent* event) override;
	void dropEvent(QDropEvent* event) override;

private:
	BrowserWindow(const QString& folder, PathFieldHistory history);

	void setupUi();
	void setupMainMenu();

	// Lists path into the grid and watches it; false and no state change when path cannot be listed.
	bool listDirectory(const QString& path);
	// The remembered folder and its entry to select are only written together: the entry must belong to the folder.
	void storeFolderAndSelection() const;
	// listDirectory plus a Back/Forward history push; a failed listing reverts the path field and returns false.
	bool navigateTo(const QString& path, PathFieldHistory history = PathFieldHistory::Skip);
	void goBack();
	void goForward();
	void goUp();
	// Brings the grid in line with the folder on disk; unchanged entries keep their tiles, unless a large batch of files was added.
	// A folder that is gone navigates to its nearest existing ancestor.
	void refresh();
	void updateNavigationActions();
	// Call after any change to the grid's rows: new rows start shown.
	void applyFilters();
	// applyFilters without building cards or updating the counts.
	void hideRowsFilteredOut();

	// The folder shown's selection and scroll position, kept for this run and shared by all browser windows.
	void rememberFolderView() const;
	// false when nothing remembered is shown. Requires the shown window: positions need the laid-out viewport.
	bool restoreFolderView();

	void activateEntry(const QListWidgetItem* item);
	// Opens the viewer browsing all images the grid currently shows.
	void viewImage(const QString& path);
	void playVideo(const QString& path);
	// Empty paths open the comparison's drop-target state.
	void comparePhotos(const QStringList& paths);
	// Acts on MediaGrid::effectiveSelection(item); reveal and paste-into act on item alone.
	void showEntryContextMenu(QListWidgetItem& item, QPoint globalPos);
	void showBackgroundContextMenu(QPoint globalPos);
	// Does nothing when the grid does not show the path.
	void selectAndScrollToPath(const QString& path);
	// selectAndScrollToPath, safe to call after this window is gone, as entryRemover.
	[[nodiscard]] std::function<void(const QString& path)> pathSelector();

	[[nodiscard]] QStringList selectedPaths() const;
	// FileOperations::renameInteractive, then the renamed entry becomes current.
	void renameEntry(const QString& path);
	// FileOperations::createFolderInteractive in the folder shown, then the new folder becomes current.
	void createFolderInShownFolder();
	void deletePaths(const QStringList& paths, PathDeletion::Mode mode);
	// Drops the entries of paths; the shown entry nearest to the last of them becomes current.
	void removeEntries(const QSet<QString>& paths);
	// removeEntries for one path, safe to call after this window is gone: viewers and players can outlive it.
	[[nodiscard]] std::function<void(const QString& path)> entryRemover();
	void updateCountsAndEmptyMessage();
	void updateSelectionSummary();

	// Copies or moves the files on the clipboard into folder; a cut is moved and taken off the clipboard.
	void pasteInto(const QString& folder);
	// A "Copy to" or "Move to" submenu for sources: the recently used folders, then a folder picker.
	void addTransferSubmenu(QMenu& menu, TransferKind kind, const QStringList& sources);
	// Starts the transfer and makes folder the most recently used; a missing folder is offered for removal from the list instead.
	void transferInto(TransferKind kind, const QStringList& sources, const QString& folder);
	// Fades the tiles of the files cut to the clipboard, by this or any other app.
	void updateCutMarks();
	[[nodiscard]] bool isCut(const QString& path) const;

	// The folder a drop lands in. Empty where it makes no sense: the grid's own items back into their folder or into themselves.
	[[nodiscard]] QString dropTargetFolder(const QDropEvent& event, const QStringList& sources) const;
	// Follows file managers: a move within one volume and a copy across volumes, unless the copy or move key is held.
	// The volume is compared between source and targetFolder.
	[[nodiscard]] Qt::DropAction dropAction(const QDropEvent& event, const QString& source, const QString& targetFolder);

	[[nodiscard]] QWidget* buildTile(QListWidgetItem* item);
	// The zoomed width; the height gives the image area the first image's aspect, square without one
	[[nodiscard]] QSize tileSizeForFirstPicture() const;
	void zoomTiles(int steps);
	// For a new tile width or other tile options
	void rebuildTiles();

private:
	MediaGrid* _grid = nullptr;
	CHistoryComboBox* _pathField = nullptr;
	SegmentedToggle* _mediaTypeFilter = nullptr;
	NameFilterField* _nameFilter = nullptr;
	SortControl* _sortControl = nullptr;
	CLabelElided* _entryCountsLabel = nullptr;
	CLabelElided* _selectionSummaryLabel = nullptr;
	QAction*   _backAction = nullptr;
	QAction*   _forwardAction = nullptr;
	QAction*   _upAction = nullptr;
	QTimer*    _zoomDebounce = nullptr;
	QTimer*    _refreshDebounce = nullptr;
	QTimer*    _selectionSummaryDebounce = nullptr;
	std::unique_ptr<FolderWatcher> _folderWatcher;
	QFileIconProvider _iconProvider;

	int _tileWidth = -1;
	bool _extraInfo = true; // image and video tiles have an info row, video tiles their duration
	// Upright, of the listed folder's first image in sort order, else of its first video; empty when unknown
	QSize _firstPictureSize;
	bool _firstPictureIsVideo = false;
	// Every grid entry reports this as its size hint. A change needs a new item layout.
	QSize _tileSize;
	QString _currentPath;
	std::vector<QString> _history;
	int _historyIndex = -1;

	QSet<QString> _cutPathKeys; // pathComparisonKey of each cut file
	// The drop folder whose volume dropAction last compared, and the result; cleared when a drag enters.
	QString _volumeCheckedDropFolder;
	bool _dropFolderOnSourceVolume = false;
};
