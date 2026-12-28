#include "Windows/MainWindow.h"
#include "App/AboutDialog.h"
#include "Core/Catalog.h"
#include "Core/Library.h"
#include "Windows/FrameExtraction.h"
#include "Windows/FrameViewerWindow.h"
#include "Windows/IntegrityCheckDialog.h"
#include "UiComponents/MediaBrowserWidget.h"
#include "Windows/ImportDialog.h"
#include "Windows/OpenFileRelease.h"
#include "Windows/PathDeletion.h"
#include "Windows/SettingsDialog.h"
#include "Core/MediaItemId.h"
#include "Windows/VideoPlayerWindow.h"
#include "RecentPaths.h"
#include "MediaFiles.h"
#include "PathComparison.h"
#include "Utils.h"
#include "DarkroomSettings.h"
#include "Shortcuts.h"
#include "DarkroomShortcuts.h"

#include "appdialogs/reportbugdialog.h"
#include "appimage/appimagedesktopentry.h"
#include "compiler/compiler_warnings_control.h"
#include "dialogs/messagedialog.h"
#include "logger/cloggerinmemory.h"
#include "threading/cthreadpool.h"
#include "utils/naturalsorting/cnaturalsorterqcollator.h"
#include "widgets/cpersistenceenabler.h"
#include "widgets/widgetutils.h"

DISABLE_COMPILER_WARNINGS
#include <QAbstractButton>
#include <QApplication>
#include <QCloseEvent>
#include <QColor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFuture>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPalette>
#include <QPromise>
#include <QPushButton>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace {

QString libraryPickerStartFolder(const QString& path)
{
	const QFileInfo info(path);
	if (info.isDir())
		return info.absoluteFilePath();
	const QString parent = info.absolutePath();
	return QDir(parent).exists() ? parent : QDir::homePath();
}

// The window is not yet displayable, so the first-run dialogs are intentionally unparented.
[[nodiscard]] QString chooseFirstRunLibraryFolder()
{
	QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
	if (documents.isEmpty())
		documents = QDir::homePath();
	const QString suggested = QDir(documents).filePath(QStringLiteral("Darkroom"));

	QMessageBox box(QMessageBox::Information, QObject::tr("Welcome to Darkroom"),
		QObject::tr("Darkroom keeps your photos, extracted frames and catalog together in one library folder.\n\n"
			"Suggested location:\n%1\n\nUse this folder, or choose a different one.").arg(QDir::toNativeSeparators(suggested)));
	QPushButton* useSuggested = box.addButton(QObject::tr("Use This Folder"), QMessageBox::AcceptRole);
	QPushButton* chooseOther  = box.addButton(QObject::tr("Choose Folder..."), QMessageBox::ActionRole);
	box.addButton(QObject::tr("Quit"), QMessageBox::RejectRole);
	box.setDefaultButton(useSuggested);
	box.exec();

	if (box.clickedButton() == useSuggested)
		return suggested;
	if (box.clickedButton() == chooseOther)
		return QFileDialog::getExistingDirectory(nullptr, QObject::tr("Choose library folder"), libraryPickerStartFolder(suggested));
	return {};
}

constexpr int MAX_RECENT_LIBRARIES = 8;

void recordCurrentLibrary(const QString& root)
{
	QSettings{}.setValue(Settings::RootFolder, root);
	RecentPaths::record(Settings::RecentLibraries, root, MAX_RECENT_LIBRARIES);
}

// A check on a disconnected network share can block for the OS timeout, so shutdown must not wait for it.
// Its tasks can outlive main(): they must not touch this executable's static data.
[[nodiscard]] CThreadPool& libraryCheckPool()
{
	static CThreadPool pool{ MAX_RECENT_LIBRARIES, "Library availability check", CThreadPool::ShutdownPolicy::AbandonRunningTasks };
	return pool;
}

// onUnavailable runs on context's thread, and never after context is destroyed.
void runIfLibraryUnavailable(const QString& root, QObject* context, std::function<void()> onUnavailable)
{
	QPromise<bool> promise;
	QFuture<bool> future = promise.future();
	libraryCheckPool().enqueue([root, promise = std::move(promise)]() mutable {
		promise.start();
		if (!promise.isCanceled())
			promise.addResult(Library::holdsLibrary(root));
		promise.finish();
	});
	future.then(context, [onUnavailable = std::move(onUnavailable)](bool holdsLibrary) {
		if (!holdsLibrary)
			onUnavailable();
	});
	// Lets a check that has not started when context dies skip the filesystem: then() cancels only the continuation's future.
	QObject::connect(context, &QObject::destroyed, [future]() mutable { future.cancel(); });
}

[[nodiscard]] QString unavailableLibraryText(const QString& text)
{
	return QObject::tr("%1  (unavailable)").arg(text);
}

struct LibraryChoice
{
	QString root;
	Library::OpenMode mode;
};

// ExistingOnly when folder holds a library. Otherwise asks whether to create one there: CreateIfAbsent on yes, empty on no.
[[nodiscard]] std::optional<Library::OpenMode> chooseOpenModeForFolder(const QString& folder, QWidget* dialogParent)
{
	if (Library::holdsLibrary(folder))
		return Library::OpenMode::ExistingOnly;

	const QMessageBox::StandardButton answer = QMessageBox::question(dialogParent, QObject::tr("Open library"),
		QObject::tr("This folder does not hold a library:\n\n%1\n\nCreate a new library in it?").arg(QDir::toNativeSeparators(folder)));
	if (answer != QMessageBox::Yes)
		return std::nullopt;
	return Library::OpenMode::CreateIfAbsent;
}

// Unparented for the same reason as chooseFirstRunLibraryFolder. Empty when the user quits.
[[nodiscard]] std::optional<LibraryChoice> chooseLibraryAfterLoadFailure(const QString& failedRoot, const QString& error)
{
	const QStringList recentRoots = RecentPaths::read(Settings::RecentLibraries);

	QDialog dialog;
	dialog.setWindowTitle(QObject::tr("Open library"));
	auto* layout = new QVBoxLayout(&dialog);
	layout->addWidget(new QLabel(recentRoots.isEmpty()
		? QObject::tr("Could not open the library:\n\n%1\n\nChoose another library folder.").arg(error)
		: QObject::tr("Could not open the library:\n\n%1\n\nOpen a recent library or choose another folder.").arg(error), &dialog));

	std::optional<LibraryChoice> choice;
	auto* buttons = new QDialogButtonBox(&dialog);
	QPushButton* chooseFolder = buttons->addButton(QObject::tr("Choose Folder..."), QDialogButtonBox::ActionRole);
	buttons->addButton(QObject::tr("Quit"), QDialogButtonBox::RejectRole);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	QObject::connect(chooseFolder, &QPushButton::clicked, &dialog, [&dialog, &choice, &failedRoot] {
		const QString root = QFileDialog::getExistingDirectory(&dialog, QObject::tr("Open library"), libraryPickerStartFolder(failedRoot));
		if (root.isEmpty())
			return;
		const std::optional<Library::OpenMode> mode = chooseOpenModeForFolder(root, &dialog);
		if (!mode)
			return;
		choice = LibraryChoice{ root, *mode };
		dialog.accept();
	});

	if (!recentRoots.isEmpty())
	{
		auto* recentList = new QListWidget(&dialog);
		const QColor unavailableColor = recentList->palette().color(QPalette::Disabled, QPalette::Text);
		for (const QString& root : recentRoots)
		{
			auto* item = new QListWidgetItem(QDir::toNativeSeparators(root), recentList);
			runIfLibraryUnavailable(root, recentList, [item, unavailableColor] {
				item->setText(unavailableLibraryText(item->text()));
				item->setForeground(unavailableColor);
			});
		}
		recentList->setCurrentRow(0);
		layout->addWidget(recentList);

		QPushButton* openRecent = buttons->addButton(QObject::tr("Open"), QDialogButtonBox::AcceptRole);
		openRecent->setDefault(true);
		const auto acceptRecent = [&dialog, &choice, &recentRoots, recentList] {
			choice = LibraryChoice{ recentRoots.at(recentList->currentRow()), Library::OpenMode::ExistingOnly };
			dialog.accept();
		};
		QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, acceptRecent);
		QObject::connect(recentList, &QListWidget::itemActivated, &dialog, acceptRecent);
	}
	layout->addWidget(buttons);

	dialog.exec();
	return choice;
}

} // namespace

bool MainWindow::loadInitialLibrary()
{
	QSettings settings;
	const bool firstRun = !settings.contains(Settings::RootFolder);
	LibraryChoice choice = firstRun
		? LibraryChoice{ chooseFirstRunLibraryFolder(), Library::OpenMode::CreateIfAbsent }
		: LibraryChoice{ settings.value(Settings::RootFolder).toString(), Library::OpenMode::ExistingOnly };
	if (firstRun && choice.root.isEmpty())
		return false;

	for(;;)
	{
		QString error;
		if (_library.setRoot(choice.root, choice.mode, &error))
		{
			recordCurrentLibrary(_library.rootFolder());
			return true;
		}

		std::optional<LibraryChoice> nextChoice = chooseLibraryAfterLoadFailure(choice.root, error);
		if (!nextChoice)
			return false;
		choice = std::move(*nextChoice);
	}
}

MainWindow::MainWindow(QWidget* parent)
	: QMainWindow(parent)
{
	// All subsequently created objects borrow the library.
	if (!loadInitialLibrary())
		return;

	setWindowTitle("Darkroom");
	resize(1500, 800);
	enablePersistence(this, "mainWindow/window", CPersistenceEnabler::Delayed{ true }, CPersistenceEnabler::SetDefaultSize{ false });
	setAcceptDrops(true);

	_frameViewer = new FrameViewerWindow();

	setupUI();
	_library.setPersistenceFailureHandler([this] { schedulePersistenceFailureWarning(); });
	const auto reservations = std::make_shared<std::vector<FileReads::Reservation>>();
	_library.setStorageMoveHandlers({
		.beforeMove = [reservations](const QStringList& paths) { reservations->push_back(releaseMediaFilesHeldOpen(paths)); },
		.afterMove = [reservations](const QStringList& paths, const std::vector<PathMove>& completedMoves) {
			reservations->clear();
			followMovedMediaFiles(paths, completedMoves);
		},
	});

	// restoreSettings() performs the initial grid build after applying the saved filters.
	QMetaObject::invokeMethod(this, [this] {
		restoreSettings();
	}, Qt::QueuedConnection);
}

MainWindow::~MainWindow()
{
	if (!_library.isLoaded())
		return;

	_library.setPersistenceFailureHandler({});
	saveSettings();
	VideoPlayerWindow::closeAll();
	delete _frameViewer;
	delete takeCentralWidget();  // These children borrow _library and must die first.
}

Catalog& MainWindow::libraryCatalog()
{
	return _library.catalog();
}

const Catalog& MainWindow::libraryCatalog() const
{
	return _library.catalog();
}

void MainWindow::setupUI()
{
	_mediaBrowser = new MediaBrowserWidget(_library, this);
	setCentralWidget(_mediaBrowser);

	connect(_mediaBrowser, &MediaBrowserWidget::inspectVideoFramesRequested, this, [this](MediaItemId id) {
		if (FrameExtraction::ensureFramesExtracted(
				libraryCatalog(), id, _mediaBrowser->previewFrameCount(), this))
			_frameViewer->showForFolder(libraryCatalog().folderForMediaItem(id), libraryCatalog().displayName(id));
	});
	connect(_mediaBrowser, &MediaBrowserWidget::frameFolderPathChanged, this,
		[this](const QString& oldFolderPath, const QString& newFolderPath, const QString& newDisplayName) {
			if (_frameViewer->currentFolder() != oldFolderPath)
				return;
			if (newFolderPath.isEmpty())
				_frameViewer->showForFolder({});
			else if (_frameViewer->isVisible())
				_frameViewer->showForFolder(newFolderPath, newDisplayName);
		});

	setupMainMenu();
}

void MainWindow::setupMainMenu()
{
	auto* menuBar = new QMenuBar(this);
	setMenuBar(menuBar);

	QMenu* fileMenu = new QMenu(tr("&File"), menuBar);
	fileMenu->addAction(tr("Settings..."), QKeySequence("Ctrl+Alt+P"), this, &MainWindow::openSettings);
	fileMenu->addSeparator();
	fileMenu->addAction(tr("Exit"), QKeySequence("Ctrl+Q"), this, &QMainWindow::close);

	_libraryMenu = new QMenu(tr("&Library"), menuBar);
	_libraryMenu->addAction(tr("Open library..."), QKeySequence("Ctrl+O"), this, [this] { pickAndSwitchLibrary(LibraryPickerMode::Open); });
	_libraryMenu->addAction(tr("Create new library..."), this, [this] { pickAndSwitchLibrary(LibraryPickerMode::CreateNew); });
	_libraryMenu->addSeparator();
	connect(_libraryMenu, &QMenu::aboutToShow, this, &MainWindow::rebuildRecentLibraryActions);

	QMenu* editMenu = new QMenu(tr("&Edit"), menuBar);
	_deleteAction = editMenu->addAction(
		tr("Delete"), QKeySequence(Shortcuts::DeleteFile), _mediaBrowser, &MediaBrowserWidget::deleteSelectedMediaItemsInteractive);
	_removeFromLibraryAction = editMenu->addAction(tr("Remove from library"), QKeySequence(Shortcuts::RemoveFromList),
		_mediaBrowser, &MediaBrowserWidget::removeSelectedMediaItemsFromLibraryInteractive);
	_renameAction = editMenu->addAction(
		tr("Rename"), QKeySequence(Shortcuts::Rename), _mediaBrowser, &MediaBrowserWidget::renameSelectedMediaItemInteractive);
	connect(_mediaBrowser, &MediaBrowserWidget::selectionChanged, this, &MainWindow::updateEditActions);
	updateEditActions();

	QMenu* toolsMenu = new QMenu(tr("&Tools"), menuBar);
	toolsMenu->addAction(tr("Import..."), QKeySequence("Ctrl+Shift+A"), this, [this] { openImportDialog(); });
	toolsMenu->addAction(tr("Scan for untracked files..."), this, &MainWindow::scanForUntrackedFiles);
	toolsMenu->addAction(tr("Check catalog integrity..."), this, &MainWindow::checkCatalogIntegrity);
	toolsMenu->addSeparator();
	toolsMenu->addAction(tr("Compare photos..."), QKeySequence("Shift+C"), _mediaBrowser, &MediaBrowserWidget::compareSelectedPhotos)
		->setAutoRepeat(false); // The shortcut also works in the comparison window it opens
	toolsMenu->addSeparator();
	toolsMenu->addAction(tr("Restart all videos"), QKeySequence("Shift+R"), this, &VideoPlayerWindow::restartAll);
	toolsMenu->addAction(tr("Close all videos"),   QKeySequence("Shift+W"), this, &VideoPlayerWindow::closeAll);
	toolsMenu->addSeparator();
	toolsMenu->addAction(tr("Re-extract frames of all videos"), QKeySequence("Ctrl+Shift+E"), this, &MainWindow::reextractAllVideoFrames);

	QMenu* helpMenu = new QMenu(tr("&Help"), menuBar);
	helpMenu->addAction(tr("Report a bug..."), this, [this] {
		ReportBugDialog::show(this, loggerInstance<CLoggerInMemory>(), QUrl(IssueTrackerUrl));
	});
	AppImageDesktopEntry::addToggleAction(*helpMenu, this);
	helpMenu->addSeparator();
	helpMenu->addAction(tr("About Darkroom..."), this, [this] { showAboutDialog(this); });

	menuBar->addMenu(fileMenu);
	menuBar->addMenu(_libraryMenu);
	menuBar->addMenu(editMenu);
	menuBar->addMenu(toolsMenu);
	menuBar->addMenu(helpMenu);

	for (QAction* action : menuBar->actions())
	{
		if (!action->menu())
			continue;
		for (QAction* sub : action->menu()->actions())
			sub->setShortcutContext(Qt::ApplicationShortcut);
	}

	// Del/Shift+Del/F2 must not fire while typing in a text field - scope them to the grid.
	for (QAction* a : { _deleteAction, _removeFromLibraryAction, _renameAction })
	{
		_mediaBrowser->installGridAction(a);
		a->setShortcutContext(Qt::WidgetWithChildrenShortcut);
	}
}

void MainWindow::saveSettings()
{
	_mediaBrowser->saveSettings();
}

void MainWindow::restoreSettings()
{
	_mediaBrowser->restoreSettings();
}

bool MainWindow::refuseLibraryChangeWhileProcessing()
{
	if (!_isProcessing)
		return false;

	QMessageBox::information(this, tr("Busy"), tr("The library cannot be changed while media processing is in progress."));
	return true;
}

bool MainWindow::switchLibraryToOrReport(const QString& root, Library::OpenMode mode, const QString& dialogTitle)
{
	QString error;
	if (switchLibraryTo(root, mode, &error))
		return true;

	QMessageBox::warning(this, dialogTitle, error);
	return false;
}

void MainWindow::pickAndSwitchLibrary(LibraryPickerMode mode)
{
	if (refuseLibraryChangeWhileProcessing())
		return;

	const bool creating = mode == LibraryPickerMode::CreateNew;
	const QString title = creating ? tr("Create new library") : tr("Open library");
	QString startFolder = QFileInfo{ _library.rootFolder() }.absolutePath();
	for(;;)
	{
		const QString requestedRoot = QFileDialog::getExistingDirectory(this, title, libraryPickerStartFolder(startFolder));
		if (requestedRoot.isEmpty())
			return;
		startFolder = requestedRoot;

		if (creating && Library::holdsLibrary(requestedRoot))
		{
			QMessageBox::warning(this, title,
				tr("This folder already holds a library:\n\n%1\n\nUse Open library to open it, or pick another folder for the new one.")
					.arg(QDir::toNativeSeparators(requestedRoot)));
			continue;
		}
		Library::OpenMode openMode = Library::OpenMode::CreateIfAbsent;
		if (!creating)
		{
			// Treat aliases of the current library as the current library.
			const QString requestedReal = QFileInfo(requestedRoot).canonicalFilePath();
			const QString currentReal   = QFileInfo(_library.rootFolder()).canonicalFilePath();
			if (!requestedReal.isEmpty() && requestedReal.compare(currentReal, Qt::CaseInsensitive) == 0)
				return;

			const std::optional<Library::OpenMode> chosenMode = chooseOpenModeForFolder(requestedRoot, this);
			if (!chosenMode)
				continue;
			openMode = *chosenMode;
		}

		if (switchLibraryToOrReport(requestedRoot, openMode, title))
			return;
	}
}

void MainWindow::openRecentLibrary(const QString& root)
{
	if (refuseLibraryChangeWhileProcessing())
		return;

	switchLibraryToOrReport(root, Library::OpenMode::ExistingOnly, tr("Open library"));
}

void MainWindow::rebuildRecentLibraryActions()
{
	qDeleteAll(_recentLibraryActions);
	_recentLibraryActions.clear();

	const QString currentRoot = _library.rootFolder();
	const QStringList recentRoots = RecentPaths::read(Settings::RecentLibraries);
	for (qsizetype index = 0; index < recentRoots.size(); ++index)
	{
		const QString& root = recentRoots[index];
		QAction* action = _libraryMenu->addAction(RecentPaths::menuEntryText(index, root), this, [this, root] { openRecentLibrary(root); });

		if (pathComparisonKey(root) == pathComparisonKey(currentRoot))
		{
			action->setCheckable(true);
			action->setChecked(true);
			action->setEnabled(false);
		}
		else
			runIfLibraryUnavailable(root, action, [action] { action->setText(unavailableLibraryText(action->text())); });
		_recentLibraryActions.push_back(action);
	}
}

bool MainWindow::switchLibraryTo(const QString& root, Library::OpenMode mode, QString* error)
{
	if (!_library.setRoot(root, mode, error))
		return false;

	// Finish invalidating users of the old catalog before returning to the event loop.
	VideoPlayerWindow::closeAll();
	_frameViewer->showForFolder({});
	_mediaBrowser->resetForLibrarySwitch();

	recordCurrentLibrary(_library.rootFolder());
	return true;
}

void MainWindow::schedulePersistenceFailureWarning()
{
	if (_persistenceWarningQueued)
		return;
	_persistenceWarningQueued = true;
	QMetaObject::invokeMethod(this, [this] {
		_persistenceWarningQueued = false;
		QString error = _library.pendingPersistenceError();
		while (!error.isEmpty())
		{
			QMessageBox message(QMessageBox::Critical, tr("Library save failed"),
				tr("Some library changes are still in memory but could not be saved."),
				QMessageBox::Retry | QMessageBox::Ok, this);
			message.setInformativeText(error);
			message.button(QMessageBox::Ok)->setText(tr("Keep working"));
			if (message.exec() != QMessageBox::Retry)
				return;
			if (_library.flushPendingWrites(&error))
				return;
		}
	}, Qt::QueuedConnection);
}

void MainWindow::openSettings()
{
	if (_isProcessing)
	{
		QMessageBox::information(this, tr("Busy"), tr("Settings cannot be changed while media processing is in progress."));
		return;
	}

	SettingsDialog dialog(this);
	dialog.exec();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event)
{
	dragMoveEvent(event);
}

void MainWindow::dragMoveEvent(QDragMoveEvent* event)
{
	// Reject the grid's exported URLs so they cannot be re-imported into this window.
	if (!_mediaBrowser->isGridDragSource(event->source()) && hasSupportedPaths(event->mimeData()))
		WidgetUtils::acceptDropAsCopy(event);
	else
		event->ignore();
}

void MainWindow::dropEvent(QDropEvent* event)
{
	WidgetUtils::acceptDropAsCopy(event);
	QStringList paths = supportedPaths(event->mimeData());

	// Release the source application's drag before opening the import workflow.
	QMetaObject::invokeMethod(this, [this, paths = std::move(paths)] {
		openImportDialog(paths);
	}, Qt::QueuedConnection);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
	VideoPlayerWindow::closeAll();
	QString error;
	while (!_library.flushPendingWrites(&error))
	{
		QMessageBox message(QMessageBox::Critical, tr("Library save failed"),
			tr("The library still has unsaved changes. Closing now will discard them."),
			QMessageBox::Retry | QMessageBox::Discard | QMessageBox::Cancel, this);
		message.setInformativeText(error);
		message.setDefaultButton(QMessageBox::Cancel);
		const int choice = message.exec();
		if (choice == QMessageBox::Retry)
			continue;
		if (choice != QMessageBox::Discard)
		{
			event->ignore();
			return;
		}
		break;
	}
	QMainWindow::closeEvent(event);
}

void MainWindow::updateEditActions()
{
	const std::vector<MediaItemId> selected = _mediaBrowser->selectedMediaItems();
	const bool hasSelection = !selected.empty();
	_deleteAction->setEnabled(hasSelection);
	_removeFromLibraryAction->setEnabled(hasSelection);

	_renameAction->setEnabled(selected.size() == 1);
}

void MainWindow::reextractAllVideoFrames()
{
	if (_isProcessing)
	{
		QMessageBox::information(this, tr("Busy"), tr("Already extracting frames. Please wait for the current operation to finish."));
		return;
	}

	_isProcessing = true;
	const auto processingGuard = qScopeGuard([this] { _isProcessing = false; });

	if (FrameExtraction::reextractAllVideoFramesInteractive(
			libraryCatalog(), _mediaBrowser->previewFrameCount(), this))
		_mediaBrowser->refreshLibraryView();
}

void MainWindow::openImportDialog(const QStringList& initialStaging)
{
	ImportDialog dialog(_library, libraryCatalog().anySourceDir(), nullptr);
	if (!initialStaging.isEmpty())
		dialog.addToStaging(initialStaging);
	dialog.exec();
}

void MainWindow::scanForUntrackedFiles()
{
	QSet<QString> tracked;
	Catalog& catalog = libraryCatalog();
	for (const Catalog::Entry& entry : catalog.mediaItems())
	{
		if (!entry.sourcePath.isEmpty())
			tracked.insert(pathComparisonKey(entry.sourcePath));
	}

	QSettings settings;
	constexpr const char* lastFolderKey = "untrackedScan/lastFolder";
	const QString defaultStartDir = tracked.empty() ? _library.rootFolder() : QFileInfo(*tracked.begin()).absolutePath();
	QString startDir = settings.value(lastFolderKey, defaultStartDir).toString();
	if (!QFileInfo(startDir).exists())
		startDir = defaultStartDir;
	const QString dir = QFileDialog::getExistingDirectory(this, tr("Scan folder for untracked media"), startDir);
	if (dir.isEmpty())
		return;
	settings.setValue(lastFolderKey, dir);

	const std::optional<int> depth = MessageDialog::question(this, tr("Scan for untracked media"),
		tr("Scan subfolders as well, or only this folder?\n\n%1").arg(QDir::toNativeSeparators(dir)),
		{tr("Include Subfolders"), tr("This Folder Only")});
	if (!depth)
		return;
	const bool scanRecursively = *depth == 0;

	// Match both the selected spelling and its canonical spelling when scanning through an alias.
	const QString realScanRoot = QFileInfo(dir).canonicalFilePath();
	const QDir scanRoot(dir);
	const bool aliasedScanRoot = !realScanRoot.isEmpty() && pathComparisonKey(realScanRoot) != pathComparisonKey(dir);

	QStringList untracked;
	for (const QString& path : collectFilesInDirectory(dir, scanRecursively, isSupportedMediaFile))
	{
		const bool isTracked = tracked.contains(pathComparisonKey(path))
			|| (aliasedScanRoot && tracked.contains(pathComparisonKey(realScanRoot + '/' + scanRoot.relativeFilePath(path))));
		if (!isTracked)
			untracked.push_back(QDir::toNativeSeparators(path));
	}

	if (untracked.isEmpty())
	{
		const QString message = scanRecursively
			? tr("No untracked media files were found under:\n%1").arg(QDir::toNativeSeparators(dir))
			: tr("No untracked media files were found directly in:\n%1").arg(QDir::toNativeSeparators(dir));
		QMessageBox::information(this, tr("Scan complete"), message);
		return;
	}

	std::ranges::sort(untracked, &NaturalSort::lessCaseInsensitive);
	openImportDialog(untracked);
}

void MainWindow::checkCatalogIntegrity()
{
	// The library holds no two items with the same bytes, as import ensures.
	const auto contentIsTracked = [this](const QString& filePath) {
		return libraryCatalog().findMediaItemWithSameContent(filePath) != MediaItemId::None;
	};

	IntegrityCheckDialog::Callbacks callbacks{
		.registerRequested = [this, contentIsTracked](const QString& folderPath, const QString& sourcePath, bool splitIntoFrames) {
			return !contentIsTracked(sourcePath) && libraryCatalog().addMediaItem(sourcePath, folderPath, splitIntoFrames) != MediaItemId::None;
		},
		.adoptPhotoRequested = [this, contentIsTracked](const QString& filePath) {
			return !contentIsTracked(filePath)
				&& libraryCatalog().addPhoto(filePath, QFileInfo(filePath).absolutePath(), /*referenced=*/false) != MediaItemId::None;
		},
		.trashRequested = [this](const QStringList& paths) {
			return PathDeletion::removePathsInteractive(paths, PathDeletion::Mode::Trash, this);
		},
		.importRequested = [this](const QStringList& paths) { openImportDialog(paths); },
		.reextractFramesRequested = [this](const std::vector<MediaItemId>& ids) {
			return FrameExtraction::reextractVideoFrames(libraryCatalog(), ids,
				FrameExtraction::PreviewHandling::Regenerate, _mediaBrowser->previewFrameCount(), this);
		},
		.regeneratePreviewRequested = [this](const std::vector<MediaItemId>& ids) {
			return FrameExtraction::regeneratePreviews(libraryCatalog(), ids, _mediaBrowser->previewFrameCount(), this);
		},
		.keepPreviewOnlyRequested = [this](const std::vector<MediaItemId>& ids) {
			return FrameExtraction::keepPreviewOnly(libraryCatalog(), ids, _mediaBrowser->previewFrameCount(), this);
		},
		.markSplitRequested = [this](MediaItemId id) {
			libraryCatalog().markSplitComplete(id);
			return true;
		},
		.locateRequested = [this](MediaItemId id, const QString& newSourcePath) {
			Catalog& catalog = libraryCatalog();
			return catalog.updateMediaItemPaths(id, newSourcePath, catalog.folderForMediaItem(id));
		},
		.removeEntriesRequested = [this](const std::vector<MediaItemId>& ids) { _mediaBrowser->removeMediaItemsFromLibrary(ids); },
		.refreshSourceSizeRequested = [this](MediaItemId id) { return libraryCatalog().refreshSourceSize(id); },
		.removeInvalidLabelReferencesRequested = [this](MediaItemId id) {
			return libraryCatalog().removeInvalidLabelReferences(id);
		},
	};

	bool catalogOrStorageChanged = false;
	{
		// This spans dialog.exec()'s nested event loop; a BatchScope would retain a persistence writer across re-entrant UI processing.
		Catalog::ChangeBatchScope catalogChanges(libraryCatalog());
		catalogOrStorageChanged = IntegrityCheckDialog::scanAndShowUi(libraryCatalog(), _library.rootFolder(), std::move(callbacks), this);
	}
	if (catalogOrStorageChanged)
		_mediaBrowser->refreshLibraryView();
}
