#include "Windows/IntegrityCheckTabs.h"
#include "Theme/Theme.h"
#include "MediaFiles.h"
#include "PathComparison.h"
#include "Utils.h"

#include "assert/advanced_assert.h"
#include "compiler/compiler_warnings_control.h"
#include "qtcore_helpers/displayformatting.hpp"
#include "qtcore_helpers/rowselection.hpp"
#include "utils/filemanager.h"
#include "utils/naturalsorting/cnaturalsorterqcollator.h"
#include "utils/scoped_cursor.h"

DISABLE_COMPILER_WARNINGS
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QModelIndex>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSet>
#include <QStandardItemModel>
#include <QTableView>
#include <QTabWidget>
#include <QVBoxLayout>
RESTORE_COMPILER_WARNINGS

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

using CatalogIntegrity::MediaIssue;
using FrameExtraction::Outcome;

namespace {

// Adapts a per-row action to the batch form EachSpec::act takes.
[[nodiscard]] std::function<std::vector<Outcome>(const std::vector<int>&)> perFinding(std::function<bool(int finding)> act)
{
	return [act = std::move(act)](const std::vector<int>& findings) {
		std::vector<Outcome> outcomes;
		outcomes.reserve(findings.size());
		for (const int f : findings)
			outcomes.push_back(act(f) ? Outcome::Done : Outcome::Failed);
		return outcomes;
	};
}

constexpr int FindingRole = Qt::UserRole;
constexpr int MaxInitialColumnWidth = 360;

class NaturalSortItem final : public QStandardItem
{
public:
	using QStandardItem::QStandardItem;

	[[nodiscard]] bool operator<(const QStandardItem& other) const override
	{
		return NaturalSort::lessCaseInsensitive(text(), other.text());
	}
};

[[nodiscard]] QList<QStandardItem*> makeItems(const QStringList& texts, const QStringList& toolTips = {})
{
	QList<QStandardItem*> items;
	for (qsizetype c = 0; c < texts.size(); ++c)
	{
		auto* item = new NaturalSortItem(texts[c]);
		item->setToolTip(toolTips.value(c));
		items.push_back(item);
	}
	return items;
}

[[nodiscard]] QTableView* createTableView(QStandardItemModel* model, QWidget* parent)
{
	QTableView* view = new QTableView(parent);
	view->setModel(model);
	view->setSelectionBehavior(QAbstractItemView::SelectRows);
	view->setSelectionMode(QAbstractItemView::ExtendedSelection);
	view->setEditTriggers(QAbstractItemView::NoEditTriggers);
	view->setWordWrap(false);
	view->setTextElideMode(Qt::ElideMiddle);
	view->verticalHeader()->hide();
	view->horizontalHeader()->setStretchLastSection(true);
	view->horizontalHeader()->setSortIndicator(0, Qt::AscendingOrder);
	view->setSortingEnabled(true);

	view->resizeColumnsToContents();
	for (int c = 0; c < model->columnCount() - 1; ++c)
		view->setColumnWidth(c, std::min(view->columnWidth(c), MaxInitialColumnWidth));
	return view;
}

[[nodiscard]] bool canReextractFrames(const MediaIssue& i)   { return i.extractedFramesMissing() && i.sourcePresent; }
[[nodiscard]] bool canKeepPreviewOnly(const MediaIssue& i)   { return i.extractedFramesMissing() && (i.previewPresent || i.sourcePresent); }
[[nodiscard]] bool canRegeneratePreview(const MediaIssue& i) { return i.previewMissing() && !i.extractedFramesMissing() && (i.realFramesPresent || i.sourcePresent); }
[[nodiscard]] bool canMarkSplit(const MediaIssue& i)         { return i.splitFlagStale() && !i.previewMissing(); }

// Integrity verdicts are orthogonal, so every applicable problem is listed.
[[nodiscard]] QString videoProblems(const MediaIssue& issue)
{
	QStringList problems;
	if (issue.extractedFramesMissing())
		problems << QObject::tr("extracted frames are gone");
	if (issue.previewMissing())
		problems << (issue.realFramesPresent ? QObject::tr("no preview - the card renders the full-size frames instead")
		                                     : QObject::tr("no preview - the card has no image to show"));
	if (issue.splitFlagStale())
		problems << QObject::tr("marked not-yet-split, but frames exist");
	if (issue.sourceMissing())
		problems << (issue.sourcePath.isEmpty() ? QObject::tr("no source recorded") : QObject::tr("source missing"));
	return problems.join(QStringLiteral("; "));
}

// Locate matches a moved file by name and size; names compare case-insensitively.
[[nodiscard]] QString nameAndSizeKey(const QString& fileName, qint64 size)
{
	return QString::number(size) + ':' + fileName.toLower();
}

} // namespace

IntegrityCheckTabs::IntegrityCheckTabs(Catalog& catalog, CatalogIntegrity::IntegrityReport report,
                                       IntegrityCheckDialog::Callbacks& callbacks, QTabWidget* tabWidget, QLabel* statusLabel,
                                       QWidget* dialog)
	: _catalog(catalog), _report(std::move(report)), _callbacks(callbacks), _tabWidget(tabWidget), _statusLabel(statusLabel),
	  _dialog(dialog)
{
	buildUntrackedFolders();
	buildUntrackedPhotos();
	buildUntrackedVideos();
	buildUnknownItems();
	buildVideos();
	buildMissingPhotos();
	buildChangedSizes();
	buildInvalidLabels();
	buildResolvedTab();
	updateTabTitles();
}

void IntegrityCheckTabs::buildUntrackedFolders()
{
	if (_report.untracked.empty())
		return;

	Tab& tab = addTab(QObject::tr("Untracked folders"), QObject::tr("Folders of frames or previews that no catalog entry claims."),
		{ QObject::tr("Folder"), QObject::tr("Contents"), QObject::tr("Path") }, _report.untracked.size(),
		[this](int f, const QStringList&) {
			const CatalogIntegrity::UntrackedFolder& folder = _report.untracked[f];
			const QString path = QDir::toNativeSeparators(folder.folderPath);
			const QString contents = !folder.realFramesPresent ? QObject::tr("preview only")
				: folder.previewPresent ? QObject::tr("frames and preview") : QObject::tr("frames, no preview");
			return std::vector<Cell>{ { QFileInfo(path).fileName(), path }, { contents, {} }, { path, path } };
		});

	// Name alone cannot safely identify the source video, so each folder is registered with a picked file.
	addAction(tab, QObject::tr("Register..."), QObject::tr("Pick the source video these frames were extracted from"),
		[](int) { return true; }, /*singleRowOnly=*/true,
		[this, &tab](const std::vector<int>& findings) {
			const int f = findings.front();
			const CatalogIntegrity::UntrackedFolder& folder = _report.untracked[f];
			const QString picked = browseForSourceVideo(folder.folderPath);
			if (picked.isEmpty())
				return;
			if (!_callbacks.registerRequested(folder.folderPath, picked, folder.realFramesPresent))
			{
				reportResult({}, QObject::tr("Could not register - that file, or one with the same content, is already in the library."));
				return;
			}
			const QString outcome = QObject::tr("Registered with %1").arg(QDir::toNativeSeparators(picked));
			settle(tab, { { f, outcome } });
			showStatus(outcome);
		});

	addMoveToTrashAction(tab, [this](int f) { return _report.untracked[f].folderPath; });
	addRevealContextMenu(tab, [this](int f) { return _report.untracked[f].folderPath; });
}

void IntegrityCheckTabs::buildUntrackedPhotos()
{
	if (_report.untrackedPhotos.empty())
		return;

	Tab& tab = addTab(QObject::tr("Untracked photos"), QObject::tr("Images in the library that are not in the catalog."),
		{ QObject::tr("File"), QObject::tr("Label"), QObject::tr("Path") }, _report.untrackedPhotos.size(),
		[this](int f, const QStringList&) {
			const CatalogIntegrity::UntrackedPhoto& photo = _report.untrackedPhotos[f];
			const QString path = QDir::toNativeSeparators(photo.filePath);
			return std::vector<Cell>{ { QFileInfo(path).fileName(), path }, { photo.labelName, {} }, { path, path } };
		});

	addEachAction(tab, QObject::tr("Add to catalog"), QObject::tr("Track a photo under Photos in place, under its folder's label"),
		[this](int f) { return !_report.untrackedPhotos[f].labelName.isEmpty(); }, {
		.act = perFinding([this](int f) { return _callbacks.adoptPhotoRequested(_report.untrackedPhotos[f].filePath); }),
		.outcome = QObject::tr("Added to catalog"),
		.doneFmt = QObject::tr("Added %1 photo(s) to the catalog."),
		.failedFmt = QObject::tr("%1 could not be added - a photo with the same content is already in the library."),
		.quick = true,
	});

	addImportAction(tab, [this](int f) { return _report.untrackedPhotos[f].labelName.isEmpty(); },
		[this](int f) { return _report.untrackedPhotos[f].filePath; });
	addMoveToTrashAction(tab, [this](int f) { return _report.untrackedPhotos[f].filePath; });
	addRevealContextMenu(tab, [this](int f) { return _report.untrackedPhotos[f].filePath; });
}

void IntegrityCheckTabs::buildUntrackedVideos()
{
	if (_report.untrackedVideos.empty())
		return;

	Tab& tab = addTab(QObject::tr("Untracked videos"), QObject::tr("Video files in the library that are not in the catalog."),
		{ QObject::tr("File"), QObject::tr("Path") }, _report.untrackedVideos.size(),
		[this](int f, const QStringList&) {
			const QString path = QDir::toNativeSeparators(_report.untrackedVideos[f].filePath);
			return std::vector<Cell>{ { QFileInfo(path).fileName(), path }, { path, path } };
		});

	addImportAction(tab, [](int) { return true; }, [this](int f) { return _report.untrackedVideos[f].filePath; });
	addMoveToTrashAction(tab, [this](int f) { return _report.untrackedVideos[f].filePath; });
	addRevealContextMenu(tab, [this](int f) { return _report.untrackedVideos[f].filePath; });
}

void IntegrityCheckTabs::buildUnknownItems()
{
	if (_report.unknownItems.empty())
		return;

	Tab& tab = addTab(QObject::tr("Unknown items"),
		QObject::tr("Other files and folders in the library that the catalog does not account for. A folder without media is listed as a whole."),
		{ QObject::tr("Name"), QObject::tr("Type"), QObject::tr("Path") }, _report.unknownItems.size(),
		[this](int f, const QStringList&) {
			const CatalogIntegrity::UnknownItem& item = _report.unknownItems[f];
			const QString path = QDir::toNativeSeparators(item.path);
			return std::vector<Cell>{ { QFileInfo(path).fileName(), path }, { item.isFolder ? QObject::tr("Folder") : QObject::tr("File"), {} },
			                          { path, path } };
		});

	addMoveToTrashAction(tab, [this](int f) { return _report.unknownItems[f].path; });
	addRevealContextMenu(tab, [this](int f) { return _report.unknownItems[f].path; });
}

void IntegrityCheckTabs::buildVideos()
{
	if (_report.issues.empty())
		return;

	Tab& tab = addTab(QObject::tr("Videos"), QObject::tr("Tracked videos whose source, frames or preview are missing on disk."),
		{ QObject::tr("Folder"), QObject::tr("Problems"), QObject::tr("Source"), QObject::tr("Done") }, _report.issues.size(),
		[this](int f, const QStringList& done) {
			const MediaIssue& issue = _report.issues[f];
			const QString problems = videoProblems(issue);
			const QString source = QDir::toNativeSeparators(issue.sourcePath);
			const QString doneText = done.join(QStringLiteral("; "));
			return std::vector<Cell>{ { QFileInfo(issue.folder).fileName(), QDir::toNativeSeparators(issue.folder) },
			                          { problems, problems }, { source, source }, { doneText, doneText } };
		});

	tab.recheckLeavesProblems = [this](int f) {
		MediaIssue& issue = _report.issues[f];
		if (!_catalog.containsMediaItem(issue.id))
			return false;
		issue = CatalogIntegrity::inspectVideo(_catalog, issue.id);
		return !issue.healthy();
	};

	addAction(tab, QObject::tr("Locate..."),
		QObject::tr("One row: pick the source video. Several rows: search a folder for files with the same name and size."),
		[this](int f) { return _report.issues[f].sourceMissing(); }, /*singleRowOnly=*/false,
		[this, &tab](const std::vector<int>& findings) {
			locate(tab, findings, {
				.idOf = [this](int f) { return _report.issues[f].id; },
				.browseForFile = [this](int f) { return browseForSourceVideo(_report.issues[f].sourcePath); },
				.isCandidateFile = isSupportedVideoFile,
				.folderPrompt = QObject::tr("Select folder to search for moved source videos"),
				.doneFmt = QObject::tr("Relocated %1 video(s)."),
			});
		});

	addEachAction(tab, QObject::tr("Re-extract frames"), QObject::tr("Extract every frame and the preview again from the source video"),
		[this](int f) { return canReextractFrames(_report.issues[f]); }, {
		.act = [this](const std::vector<int>& findings) { return _callbacks.reextractFramesRequested(videoIds(findings)); },
		.outcome = QObject::tr("Frames re-extracted"),
		.doneFmt = QObject::tr("Re-extracted the frames of %1 video(s)."),
		.failedFmt = QObject::tr("%1 could not be re-extracted - see the error dialogs for details."),
		.confirmFmt = QObject::tr("Re-extract every frame of %1 videos? This can take a while."),
	});

	addEachAction(tab, QObject::tr("Keep preview only"),
		QObject::tr("Go back to preview-only: frames are extracted again the first time they are viewed"),
		[this](int f) { return canKeepPreviewOnly(_report.issues[f]); }, {
		.act = [this](const std::vector<int>& findings) { return _callbacks.keepPreviewOnlyRequested(videoIds(findings)); },
		.outcome = QObject::tr("Kept as preview only"),
		.doneFmt = QObject::tr("Kept %1 video(s) as preview only."),
		.failedFmt = QObject::tr("%1 could not get a preview - the source may be unavailable."),
	});

	addEachAction(tab, QObject::tr("Regenerate preview"), {}, [this](int f) { return canRegeneratePreview(_report.issues[f]); }, {
		.act = [this](const std::vector<int>& findings) { return _callbacks.regeneratePreviewRequested(videoIds(findings)); },
		.outcome = QObject::tr("Preview regenerated"),
		.doneFmt = QObject::tr("Regenerated %1 preview(s)."),
		.failedFmt = QObject::tr("%1 could not be regenerated - the source may be unavailable."),
	});

	addEachAction(tab, QObject::tr("Mark as fully split"), {}, [this](int f) { return canMarkSplit(_report.issues[f]); }, {
		.act = perFinding([this](int f) { return _callbacks.markSplitRequested(_report.issues[f].id); }),
		.outcome = QObject::tr("Marked as fully split"),
		.doneFmt = QObject::tr("Marked %1 video(s) as fully split."),
		.failedFmt = QObject::tr("%1 could not be updated."),
		.quick = true,
	});

	addEachAction(tab, QObject::tr("Remove"), QObject::tr("Forget the entry and move its frames and preview to the %1; the source file is not touched").arg(trashName()),
		[](int) { return true; }, {
		.act = [this](const std::vector<int>& findings) { return removeEntries(findings, [this](int f) { return _report.issues[f].id; }); },
		.outcome = QObject::tr("Removed from catalog"),
		.doneFmt = QObject::tr("Removed %1 video(s) from the catalog."),
		.failedFmt = QObject::tr("%1 could not be removed - see the error dialogs for details."),
		.confirmFmt = QObject::tr("Remove %2 videos from the catalog and move their frames and previews to the %1? Source files are not touched.").arg(trashName()),
	});
}

void IntegrityCheckTabs::buildMissingPhotos()
{
	if (_report.photoIssues.empty())
		return;

	Tab& tab = addTab(QObject::tr("Missing photos"), QObject::tr("Tracked photos whose file is missing."),
		{ QObject::tr("File"), QObject::tr("Problem"), QObject::tr("Path") }, _report.photoIssues.size(),
		[this](int f, const QStringList&) {
			const CatalogIntegrity::PhotoIssue& photo = _report.photoIssues[f];
			const QString name = photo.sourcePath.isEmpty() ? QObject::tr("(no source recorded)") : QFileInfo(photo.sourcePath).fileName();
			const QString problem = photo.referenced ? QObject::tr("referenced file moved or unmounted") : QObject::tr("the library's own file is gone");
			const QString path = QDir::toNativeSeparators(photo.sourcePath);
			return std::vector<Cell>{ { name, path }, { problem, {} }, { path, path } };
		});

	addAction(tab, QObject::tr("Locate..."),
		QObject::tr("One row: pick the photo. Several rows: search a folder for files with the same name and size."),
		[this](int f) { return _report.photoIssues[f].referenced; }, /*singleRowOnly=*/false,
		[this, &tab](const std::vector<int>& findings) {
			locate(tab, findings, {
				.idOf = [this](int f) { return _report.photoIssues[f].id; },
				.browseForFile = [this](int f) { return browseForSourcePhoto(_report.photoIssues[f].sourcePath); },
				.isCandidateFile = isSupportedImageFile,
				.folderPrompt = QObject::tr("Select folder to search for missing photos"),
				.doneFmt = QObject::tr("Relocated %1 photo(s)."),
			});
		});

	addEachAction(tab, QObject::tr("Remove"), QObject::tr("Forget the entry; any file still on disk is not touched"),
		[](int) { return true; }, {
		.act = [this](const std::vector<int>& findings) { return removeEntries(findings, [this](int f) { return _report.photoIssues[f].id; }); },
		.outcome = QObject::tr("Removed from catalog"),
		.doneFmt = QObject::tr("Removed %1 photo(s) from the catalog."),
		.failedFmt = QObject::tr("%1 could not be removed."),
		.confirmFmt = QObject::tr("Remove %1 missing-photo entries from the catalog? Any files still on disk are not touched."),
	});
}

void IntegrityCheckTabs::buildChangedSizes()
{
	if (_report.changedSizeIssues.empty())
		return;

	Tab& tab = addTab(QObject::tr("Changed files"),
		QObject::tr("Tracked files whose size differs from the one recorded, such as after editing in another app. "
		            "Duplicate detection compares recorded sizes."),
		{ QObject::tr("File"), QObject::tr("Recorded size"), QObject::tr("Current size"), QObject::tr("Path") }, _report.changedSizeIssues.size(),
		[this](int f, const QStringList&) {
			const CatalogIntegrity::ChangedSizeIssue& issue = _report.changedSizeIssues[f];
			const QString path = QDir::toNativeSeparators(issue.sourcePath);
			const QString recorded = issue.recordedSize < 0 ? QObject::tr("none") : QString::number(issue.recordedSize);
			return std::vector<Cell>{ { QFileInfo(path).fileName(), path }, { recorded, {} }, { QString::number(issue.currentSize), {} }, { path, path } };
		});

	addEachAction(tab, QObject::tr("Record current size"), {}, [](int) { return true; }, {
		.act = perFinding([this](int f) { return _callbacks.refreshSourceSizeRequested(_report.changedSizeIssues[f].id); }),
		.outcome = QObject::tr("Size recorded"),
		.doneFmt = QObject::tr("Recorded the size of %1 file(s)."),
		.failedFmt = QObject::tr("%1 file(s) could not be read."),
		.quick = true,
	});
	addRevealContextMenu(tab, [this](int f) { return _report.changedSizeIssues[f].sourcePath; });
}

void IntegrityCheckTabs::buildInvalidLabels()
{
	if (_report.danglingLabelIssues.empty())
		return;

	Tab& tab = addTab(QObject::tr("Invalid labels"), QObject::tr("Items that refer to labels no longer in the label registry."),
		{ QObject::tr("Item"), QObject::tr("Missing label IDs") }, _report.danglingLabelIssues.size(),
		[this](int f, const QStringList&) {
			const CatalogIntegrity::DanglingLabelIssue& issue = _report.danglingLabelIssues[f];
			QStringList missingIds;
			for (const LabelId labelId : issue.missingLabelIds)
				missingIds << QString::number(toUInt64(labelId));
			return std::vector<Cell>{ { QFileInfo(_catalog.sourcePathForMediaItem(issue.id)).fileName(), {} },
			                          { missingIds.join(QStringLiteral(", ")), {} } };
		});

	addEachAction(tab, QObject::tr("Drop invalid references"), {}, [](int) { return true; }, {
		.act = perFinding([this](int f) { return _callbacks.removeInvalidLabelReferencesRequested(_report.danglingLabelIssues[f].id); }),
		.outcome = QObject::tr("Invalid label references dropped"),
		.doneFmt = QObject::tr("Cleaned %1 item(s)."),
		.failedFmt = QObject::tr("%1 item(s) could not be updated."),
		.quick = true,
	});
}

void IntegrityCheckTabs::buildResolvedTab()
{
	_resolvedPage = new QWidget(_tabWidget);
	QVBoxLayout* layout = new QVBoxLayout(_resolvedPage);
	_resolvedModel = new QStandardItemModel(0, 3, _resolvedPage);
	_resolvedModel->setHorizontalHeaderLabels({ QObject::tr("Category"), QObject::tr("Item"), QObject::tr("Outcome") });
	layout->addWidget(createTableView(_resolvedModel, _resolvedPage));
	_tabWidget->addTab(_resolvedPage, {});
}

IntegrityCheckTabs::Tab& IntegrityCheckTabs::addTab(const QString& title, const QString& description, const QStringList& headers,
                                                     size_t findingCount, std::function<std::vector<Cell>(int, const QStringList&)> cells)
{
	Tab& tab = _tabs.emplace_back();
	tab.title = title;
	tab.cells = std::move(cells);
	tab.page = new QWidget(_tabWidget);
	tab.done.resize(findingCount);
	tab.rows.reserve(findingCount);

	QVBoxLayout* layout = new QVBoxLayout(tab.page);
	QLabel* descriptionLabel = new QLabel(description, tab.page);
	descriptionLabel->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::current().instructionText.name()));
	layout->addWidget(descriptionLabel);
	tab.actionBar = new QHBoxLayout();
	tab.actionBar->addStretch(1);
	layout->addLayout(tab.actionBar);

	// Filled before the view attaches, so the rows cost no view updates.
	tab.model = new QStandardItemModel(0, static_cast<int>(headers.size()), tab.page);
	tab.model->setHorizontalHeaderLabels(headers);
	for (int f = 0; f < static_cast<int>(findingCount); ++f)
	{
		QStringList texts, toolTips;
		for (const Cell& cell : tab.cells(f, {}))
		{
			texts << cell.text;
			toolTips << cell.toolTip;
		}
		QList<QStandardItem*> items = makeItems(texts, toolTips);
		items.front()->setData(f, FindingRole);
		tab.model->appendRow(items);
		tab.rows.emplace_back(tab.model->index(tab.model->rowCount() - 1, 0));
	}

	tab.view = createTableView(tab.model, tab.page);
	layout->addWidget(tab.view, 1);
	QObject::connect(tab.view->selectionModel(), &QItemSelectionModel::selectionChanged, tab.view, [this, &tab] {
		if (!_removingRows)
			updateActions(tab);
	});

	_tabWidget->addTab(tab.page, title);
	return tab;
}

void IntegrityCheckTabs::addAction(Tab& tab, const QString& label, const QString& toolTip, std::function<bool(int)> applies,
                                   bool singleRowOnly, std::function<void(const std::vector<int>&)> run)
{
	QPushButton* button = new QPushButton(label, tab.page);
	button->setToolTip(toolTip);
	button->setEnabled(false);
	tab.actionBar->insertWidget(tab.actionBar->count() - 1, button);  // before the trailing stretch
	tab.actions.push_back({ button, std::move(applies), singleRowOnly, std::move(run) });

	QObject::connect(button, &QPushButton::clicked, button, [this, &tab, actionIndex = tab.actions.size() - 1] {
		const Action& action = tab.actions[actionIndex];
		std::vector<int> findings = selectedFindings(tab);
		std::erase_if(findings, [&action](int f) { return !action.applies(f); });
		if (findings.empty())
			return;

		action.run(findings);
		updateTabTitles();
		updateActions(tab);
	});
}

void IntegrityCheckTabs::addEachAction(Tab& tab, const QString& label, const QString& toolTip, std::function<bool(int)> applies, EachSpec spec)
{
	addAction(tab, label, toolTip, std::move(applies), /*singleRowOnly=*/false,
		[this, &tab, spec = std::move(spec)](const std::vector<int>& findings) { runEach(tab, findings, spec); });
}

void IntegrityCheckTabs::addMoveToTrashAction(Tab& tab, std::function<QString(int finding)> pathOf)
{
	addEachAction(tab, QObject::tr("Move to %1").arg(trashName()), {}, [](int) { return true; }, {
		.act = [this, pathOf = std::move(pathOf)](const std::vector<int>& findings) {
			QStringList paths;
			for (const int f : findings)
				paths.push_back(pathOf(f));
			const QSet<QString> removed = _callbacks.trashRequested(paths);

			std::vector<Outcome> outcomes;
			outcomes.reserve(findings.size());
			for (const QString& path : std::as_const(paths))
				outcomes.push_back(removed.contains(path) ? Outcome::Done : Outcome::Failed);
			return outcomes;
		},
		.outcome = QObject::tr("Moved to %1").arg(trashName()),
		.doneFmt = QObject::tr("Moved %2 item(s) to the %1.").arg(trashName()),
		.failedFmt = QObject::tr("%1 could not be removed."),
		.confirmFmt = QObject::tr("Move %2 items to the %1?").arg(trashName()),
	});
}

void IntegrityCheckTabs::addImportAction(Tab& tab, std::function<bool(int finding)> applies, std::function<QString(int finding)> pathOf)
{
	addEachAction(tab, QObject::tr("Import..."), QObject::tr("Open the Import dialog with these files staged"), std::move(applies), {
		.act = [this, pathOf = std::move(pathOf)](const std::vector<int>& findings) {
			QStringList paths;
			for (const int f : findings)
				paths.push_back(pathOf(f));
			_callbacks.importRequested(paths);

			QSet<QString> trackedSources;
			for (const Catalog::Entry& entry : _catalog.mediaItems())
				trackedSources.insert(pathComparisonKey(entry.sourcePath));

			// A file moved into the library is gone from its old path.
			std::vector<Outcome> outcomes;
			outcomes.reserve(findings.size());
			for (const QString& path : std::as_const(paths))
				outcomes.push_back(trackedSources.contains(pathComparisonKey(path)) || !QFileInfo::exists(path) ? Outcome::Done : Outcome::Cancelled);
			return outcomes;
		},
		.outcome = QObject::tr("Imported"),
		.doneFmt = QObject::tr("Imported %1 file(s)."),
	});
}

void IntegrityCheckTabs::addRevealContextMenu(Tab& tab, std::function<QString(int finding)> pathOf)
{
	tab.view->setContextMenuPolicy(Qt::CustomContextMenu);
	QObject::connect(tab.view, &QWidget::customContextMenuRequested, tab.view, [this, &tab, pathOf = std::move(pathOf)](const QPoint& pos) {
		const QModelIndex index = tab.view->indexAt(pos);
		if (!index.isValid())
			return;

		const QString path = pathOf(index.siblingAtColumn(0).data(FindingRole).toInt());
		QMenu menu(tab.view);
		menu.addAction(revealInFileManagerActionText(), tab.view, [this, path] { revealInFileManagerInteractive(path, _dialog); });
		menu.exec(tab.view->viewport()->mapToGlobal(pos));
	});
}

std::vector<int> IntegrityCheckTabs::selectedFindings(const Tab& tab) const
{
	std::vector<QModelIndex> selectedRows = selectedRowIndexes(*tab.view->selectionModel());
	std::ranges::sort(selectedRows, {}, &QModelIndex::row);

	std::vector<int> findings;
	findings.reserve(selectedRows.size());
	for (const QModelIndex& index : selectedRows)
		findings.push_back(index.data(FindingRole).toInt());
	return findings;
}

void IntegrityCheckTabs::updateActions(Tab& tab)
{
	const std::vector<int> selected = selectedFindings(tab);
	for (const Action& action : tab.actions)
	{
		const auto applicable = std::ranges::count_if(selected, action.applies);
		action.button->setEnabled(action.singleRowOnly ? applicable == 1 : applicable > 0);
	}
}

void IntegrityCheckTabs::updateTabTitles()
{
	for (const Tab& tab : _tabs)
		_tabWidget->setTabText(_tabWidget->indexOf(tab.page), QStringLiteral("%1 (%2)").arg(tab.title).arg(tab.model->rowCount()));
	_tabWidget->setTabText(_tabWidget->indexOf(_resolvedPage), QObject::tr("Resolved (%1)").arg(_resolvedModel->rowCount()));
}

void IntegrityCheckTabs::runEach(Tab& tab, const std::vector<int>& findings, const EachSpec& spec)
{
	const int count = static_cast<int>(findings.size());
	if (count > 1 && !spec.confirmFmt.isEmpty()
		&& QMessageBox::question(_dialog, _dialog->windowTitle(), spec.confirmFmt.arg(count)) != QMessageBox::Yes)
		return;

	std::vector<Repair> repairs;
	int failed = 0, cancelled = 0;
	{
		std::optional<ScopedWaitCursor> waitCursor;
		std::optional<Catalog::BatchScope> batch;
		if (spec.quick)
		{
			waitCursor.emplace();
			batch.emplace(_catalog);
		}

		// Long actions show their own progress dialog.
		const std::vector<Outcome> outcomes = spec.act(findings);
		assert_r(outcomes.size() == findings.size());
		for (size_t k = 0; k < std::min(outcomes.size(), findings.size()); ++k)
		{
			switch (outcomes[k])
			{
			case Outcome::Done:
				repairs.push_back({ findings[k], spec.outcome });
				break;
			case Outcome::Failed:
				++failed;
				break;
			case Outcome::Cancelled:
				++cancelled;
				break;
			}
		}
		settle(tab, repairs);
	}

	QString doneText = spec.doneFmt.arg(repairs.size());
	if (cancelled)
		doneText += ' ' + QObject::tr("%1 cancelled.").arg(cancelled);
	reportResult(doneText, failed ? spec.failedFmt.arg(failed) : QString{});
}

std::vector<MediaItemId> IntegrityCheckTabs::videoIds(const std::vector<int>& findings) const
{
	std::vector<MediaItemId> ids;
	ids.reserve(findings.size());
	for (const int f : findings)
		ids.push_back(_report.issues[f].id);
	return ids;
}

std::vector<Outcome> IntegrityCheckTabs::removeEntries(const std::vector<int>& findings, const std::function<MediaItemId(int finding)>& idOf)
{
	std::vector<MediaItemId> ids;
	ids.reserve(findings.size());
	for (const int f : findings)
		ids.push_back(idOf(f));
	_callbacks.removeEntriesRequested(ids);

	std::vector<Outcome> outcomes;
	outcomes.reserve(ids.size());
	for (const MediaItemId id : ids)
		outcomes.push_back(_catalog.containsMediaItem(id) ? Outcome::Failed : Outcome::Done);
	return outcomes;
}

void IntegrityCheckTabs::locate(Tab& tab, const std::vector<int>& findings, const LocateSpec& spec)
{
	if (findings.size() == 1)
	{
		const int f = findings.front();
		const QString picked = spec.browseForFile(f);
		if (picked.isEmpty())
			return;
		if (!_callbacks.locateRequested(spec.idOf(f), picked))
		{
			reportResult({}, QObject::tr("Could not relocate - that file is already recorded for another item."));
			return;
		}
		const QString outcome = QObject::tr("Relocated to %1").arg(QDir::toNativeSeparators(picked));
		settle(tab, { { f, outcome } });
		showStatus(outcome);
		return;
	}

	const QString dir = QFileDialog::getExistingDirectory(_dialog, spec.folderPrompt);
	if (dir.isEmpty())
		return;

	std::vector<Repair> repairs;
	int unmatched = 0, failed = 0;
	{
		const ScopedWaitCursor waitCursor;
		QHash<QString, QString> byNameAndSize;   // nameAndSizeKey -> first file found under dir
		for (const QString& path : collectFilesInDirectory(dir, /*recursive=*/true, spec.isCandidateFile))
		{
			const QFileInfo info{ path };
			const QString key = nameAndSizeKey(info.fileName(), info.size());
			if (!byNameAndSize.contains(key))
				byNameAndSize.insert(key, QDir::toNativeSeparators(path));
		}

		Catalog::BatchScope batch(_catalog);
		for (const int f : findings)
		{
			const MediaItemId id = spec.idOf(f);
			const Catalog::Entry& entry = _catalog.mediaItem(id);
			const auto found = byNameAndSize.constFind(nameAndSizeKey(QFileInfo(entry.sourcePath).fileName(), entry.sourceSize));
			if (found == byNameAndSize.constEnd())
			{
				++unmatched;
				continue;
			}
			if (!_callbacks.locateRequested(id, found.value()))
			{
				++failed;
				continue;
			}
			repairs.push_back({ f, QObject::tr("Relocated to %1").arg(found.value()) });
		}
		settle(tab, repairs);
	}

	QString doneText = spec.doneFmt.arg(repairs.size());
	if (unmatched)
		doneText += ' ' + QObject::tr("%1 had no matching file in that folder.").arg(unmatched);
	reportResult(doneText, failed ? QObject::tr("%1 could not be relocated - the file is already recorded for another item.").arg(failed)
	                              : QString{});
}

void IntegrityCheckTabs::settle(Tab& tab, const std::vector<Repair>& repairs)
{
	std::vector<int> resolvedRows;
	for (const auto& [finding, outcome] : repairs)
	{
		tab.done[finding] << outcome;
		if (tab.recheckLeavesProblems && tab.recheckLeavesProblems(finding))
		{
			updateRow(tab, finding);
			continue;
		}

		const QPersistentModelIndex& row = tab.rows[finding];
		_resolvedModel->appendRow(makeItems({ tab.title, row.data().toString(), tab.done[finding].join(QStringLiteral("; ")) }));
		resolvedRows.push_back(row.row());
	}

	// Adjacent rows go in one call: each call updates every index in tab.rows. From the bottom up, so the row numbers left stay valid.
	const QScopedValueRollback removingRows{ _removingRows, true };
	std::ranges::sort(resolvedRows, std::greater{});
	for (size_t i = 0; i < resolvedRows.size(); )
	{
		int firstRow = resolvedRows[i];
		const int lastRow = firstRow;
		for (++i; i < resolvedRows.size() && resolvedRows[i] == firstRow - 1; ++i)
			--firstRow;
		tab.model->removeRows(firstRow, lastRow - firstRow + 1);
	}
}

void IntegrityCheckTabs::updateRow(Tab& tab, int finding)
{
	const int row = tab.rows[finding].row();
	const std::vector<Cell> cells = tab.cells(finding, tab.done[finding]);
	for (int c = 0; c < static_cast<int>(cells.size()); ++c)
	{
		QStandardItem* item = tab.model->item(row, c);
		item->setText(cells[c].text);
		item->setToolTip(cells[c].toolTip);
	}
}

void IntegrityCheckTabs::showStatus(const QString& text)
{
	_statusLabel->setText(text);
}

void IntegrityCheckTabs::reportResult(const QString& doneText, const QString& failureText)
{
	if (failureText.isEmpty())
	{
		showStatus(doneText);
		return;
	}
	const QString text = doneText.isEmpty() ? failureText : doneText + ' ' + failureText;
	showStatus(text);
	QMessageBox::warning(_dialog, _dialog->windowTitle(), text);
}

QString IntegrityCheckTabs::browseForSourceVideo(const QString& hint) const
{
	const QString startDir = hint.isEmpty() ? _catalog.anySourceDir() : QFileInfo(hint).absolutePath();
	const QString filter = QObject::tr("Video files (%1);;All files (*)").arg(supportedVideoFileGlobs());
	return QFileDialog::getOpenFileName(_dialog, QObject::tr("Select source video"), startDir, filter);
}

QString IntegrityCheckTabs::browseForSourcePhoto(const QString& hint) const
{
	const QString startDir = hint.isEmpty() ? QString{} : QFileInfo(hint).absolutePath();
	const QString filter = QObject::tr("Image files (%1);;All files (*)").arg(supportedImageFileGlobs());
	return QFileDialog::getOpenFileName(_dialog, QObject::tr("Locate photo"), startDir, filter);
}
