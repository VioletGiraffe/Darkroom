#include "Core/CatalogIntegrity.h"
#include "Core/Catalog.h"
#include "Core/Library.h"
#include "Core/MetadataStore.h"
#include "PathComparison.h"
#include "TestHelpers.h"
#include "compiler/compiler_warnings_control.h"

DISABLE_COMPILER_WARNINGS
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QSet>
#include <QTemporaryDir>
RESTORE_COMPILER_WARNINGS

namespace
{
	// A loaded library plus the disk-staging helpers the scan needs: it reasons purely over the catalog model
	// and the on-disk layout, so every test here builds a concrete <root>/<label>/<frameFolder> + preview tree.
	struct IntegrityFixture
	{
		IntegrityFixture()
		{
			REQUIRE(tempDir.isValid());
			REQUIRE(library.setRoot(tempDir.path(), Library::OpenMode::CreateIfAbsent));
			root = library.rootFolder();
		}

		[[nodiscard]] Catalog& catalog() { return library.catalog(); }

		[[nodiscard]] QString frameFolder(const QString& name, const QString& label) const
		{
			return root + '/' + label + '/' + QFileInfo(name).completeBaseName();
		}

		// A dummy frame image inside dir (created if needed). Only its presence and suffix matter to the scan.
		void putFrame(const QString& dir, const QString& name = "frame_0001.png")
		{
			REQUIRE(QDir{}.mkpath(dir));
			writeFile(dir + '/' + name, "x");
		}

		// Registers a video with frame folder <root>/<label>/<base>. Its source lives under <root>/sources, created iff sourcePresent.
		MediaItemId addVideo(const QString& name, const QString& label, bool splitComplete, bool sourcePresent)
		{
			REQUIRE(QDir{}.mkpath(frameFolder(name, label)));
			const QString sourcePath = root + "/sources/" + name;
			if (sourcePresent)
			{
				REQUIRE(QDir{}.mkpath(root + "/sources"));
				writeFile(sourcePath, "src");
			}
			const MediaItemId id = catalog().addMediaItem(sourcePath, frameFolder(name, label), splitComplete);
			REQUIRE(id != MediaItemId::None);
			return id;
		}

		QTemporaryDir tempDir;
		Library library;
		QString root;
	};

	[[nodiscard]] const CatalogIntegrity::MediaIssue* videoIssueFor(const CatalogIntegrity::IntegrityReport& r, MediaItemId id)
	{
		for (const CatalogIntegrity::MediaIssue& i : r.issues)
			if (i.id == id)
				return &i;
		return nullptr;
	}

	[[nodiscard]] const CatalogIntegrity::PhotoIssue* photoIssueFor(const CatalogIntegrity::IntegrityReport& r, MediaItemId id)
	{
		for (const CatalogIntegrity::PhotoIssue& i : r.photoIssues)
			if (i.id == id)
				return &i;
		return nullptr;
	}
}

TEST_CASE("scan: each video verdict is reported; a healthy video is not", "[integrity]")
{
	IntegrityFixture f;

	// Healthy: split done, real frames + preview + source all present.
	const MediaItemId healthy = f.addVideo("healthy.mp4", "L", true, true);
	f.putFrame(f.frameFolder("healthy.mp4", "L"));
	f.putFrame(Catalog::previewDirFor(f.frameFolder("healthy.mp4", "L")));

	// Extracted frames missing: split done but the real frames (the deliverable) are gone; preview still renders the card.
	const MediaItemId noFrames = f.addVideo("noframes.mp4", "L", true, true);
	f.putFrame(Catalog::previewDirFor(f.frameFolder("noframes.mp4", "L")));

	// Preview missing: the card falls back to the real frames, which are still there.
	const MediaItemId noPreview = f.addVideo("nopreview.mp4", "L", true, true);
	f.putFrame(f.frameFolder("nopreview.mp4", "L"));

	// Stale split flag: real frames already exist but the entry is still flagged preview-only.
	const MediaItemId staleFlag = f.addVideo("staleflag.mp4", "L", false, true);
	f.putFrame(f.frameFolder("staleflag.mp4", "L"));
	f.putFrame(Catalog::previewDirFor(f.frameFolder("staleflag.mp4", "L")));

	// Source missing: backing intact, but the source file is gone (overlays any cell; here the only fault).
	const MediaItemId noSource = f.addVideo("nosource.mp4", "L", true, false);
	f.putFrame(f.frameFolder("nosource.mp4", "L"));
	f.putFrame(Catalog::previewDirFor(f.frameFolder("nosource.mp4", "L")));

	const CatalogIntegrity::IntegrityReport report = CatalogIntegrity::scan(f.catalog(), f.root);

	REQUIRE(videoIssueFor(report, healthy) == nullptr);

	// Each verdict holds in isolation - the predicates are orthogonal, so exactly one fires per entry here.
	const CatalogIntegrity::MediaIssue* nf = videoIssueFor(report, noFrames);
	REQUIRE(nf);
	REQUIRE(nf->extractedFramesMissing());
	REQUIRE_FALSE(nf->previewMissing());
	REQUIRE_FALSE(nf->splitFlagStale());
	REQUIRE_FALSE(nf->sourceMissing());

	const CatalogIntegrity::MediaIssue* np = videoIssueFor(report, noPreview);
	REQUIRE(np);
	REQUIRE(np->previewMissing());
	REQUIRE_FALSE(np->extractedFramesMissing());
	REQUIRE_FALSE(np->splitFlagStale());
	REQUIRE_FALSE(np->sourceMissing());

	const CatalogIntegrity::MediaIssue* sf = videoIssueFor(report, staleFlag);
	REQUIRE(sf);
	REQUIRE(sf->splitFlagStale());
	REQUIRE_FALSE(sf->extractedFramesMissing());
	REQUIRE_FALSE(sf->previewMissing());
	REQUIRE_FALSE(sf->sourceMissing());

	const CatalogIntegrity::MediaIssue* ns = videoIssueFor(report, noSource);
	REQUIRE(ns);
	REQUIRE(ns->sourceMissing());
	REQUIRE_FALSE(ns->extractedFramesMissing());
	REQUIRE_FALSE(ns->previewMissing());
	REQUIRE_FALSE(ns->splitFlagStale());

	REQUIRE(report.issues.size() == 4u);
	REQUIRE(report.photoIssues.empty());
	REQUIRE(report.untracked.empty());
	REQUIRE(report.untrackedPhotos.empty());
	REQUIRE(report.untrackedVideos.empty());
	REQUIRE(report.unknownItems.empty());
}

TEST_CASE("inspectVideo: a split video whose frames are gone is healthy once marked preview-only", "[integrity]")
{
	IntegrityFixture f;
	const MediaItemId id = f.addVideo("lost.mp4", "L", true, true);
	f.putFrame(Catalog::previewDirFor(f.frameFolder("lost.mp4", "L")));
	REQUIRE(CatalogIntegrity::inspectVideo(f.catalog(), id).extractedFramesMissing());

	f.catalog().markPreviewOnly(id);
	REQUIRE_FALSE(f.catalog().isSplitIntoFrames(id));
	requireRebuildStable(f.catalog());
	REQUIRE(CatalogIntegrity::inspectVideo(f.catalog(), id).healthy());
}

TEST_CASE("scan: a photo with a missing source is flagged (owned vs referenced)", "[integrity]")
{
	IntegrityFixture f;
	Catalog& catalog = f.catalog();

	const QString photosAlpha = f.root + "/Photos/Alpha";
	REQUIRE(QDir{}.mkpath(photosAlpha));

	// Present owned photo -> healthy, no issue.
	const QString presentPath = photosAlpha + "/present.png";
	writeFile(presentPath, "x");
	const MediaItemId present = catalog.addPhoto(presentPath, photosAlpha, false);
	REQUIRE(present != MediaItemId::None);

	// Owned photo whose library file is gone -> LOST (referenced == false).
	const MediaItemId lost = catalog.addPhoto(photosAlpha + "/lost.png", photosAlpha, false);
	REQUIRE(lost != MediaItemId::None);

	// Referenced photo whose external file moved/unmounted -> GONE (referenced == true).
	const MediaItemId gone = catalog.addPhoto(f.root + "/nonexistent/gone.png", {}, true);
	REQUIRE(gone != MediaItemId::None);

	const CatalogIntegrity::IntegrityReport report = CatalogIntegrity::scan(catalog, f.root);

	REQUIRE(photoIssueFor(report, present) == nullptr);

	const CatalogIntegrity::PhotoIssue* lostIssue = photoIssueFor(report, lost);
	REQUIRE(lostIssue);
	REQUIRE_FALSE(lostIssue->referenced);

	const CatalogIntegrity::PhotoIssue* goneIssue = photoIssueFor(report, gone);
	REQUIRE(goneIssue);
	REQUIRE(goneIssue->referenced);

	REQUIRE(report.photoIssues.size() == 2u);
	REQUIRE(report.issues.empty());
	REQUIRE(report.untrackedPhotos.empty());  // the present photo is claimed; the missing ones aren't on disk
}

TEST_CASE("scan: everything the layout does not account for surfaces; adoptable items get their own categories", "[integrity]")
{
	IntegrityFixture f;
	Catalog& catalog = f.catalog();

	// A claimed, healthy video and an empty label folder -> nothing to report.
	f.addVideo("kept.mp4", "Kept", true, true);
	const QString keptFolder = f.frameFolder("kept.mp4", "Kept");
	f.putFrame(keptFolder);
	f.putFrame(Catalog::previewDirFor(keptFolder));
	REQUIRE(catalog.createLabel("Empty") != LabelId::None);

	// Darkroom-shaped unclaimed folders, with extracted frames or with a preview only, in an unlabeled storage folder -> untracked.
	const QString orphan = f.root + "/Stray/Orphan";
	f.putFrame(orphan, "0001_Orphan.jpg");
	const QString previewOnly = f.root + "/Stray/PreviewOnly";
	f.putFrame(Catalog::previewDirFor(previewOnly));

	// Beside them, a folder of ordinary images -> each image is an untracked photo.
	const QString holiday = f.root + "/Stray/Pictures/holiday.jpg";
	f.putFrame(QFileInfo(holiday).path(), QFileInfo(holiday).fileName());

	// A folder with no media -> unknown as a whole.
	const QString frameless = f.root + "/Stray/Frameless";
	REQUIRE(QDir{}.mkpath(frameless));
	writeFile(frameless + "/notes.txt", "x");

	// An unlabeled storage folder with no media anywhere inside -> one unknown item.
	const QString junkFolder = f.root + "/Junk";
	REQUIRE(QDir{}.mkpath(junkFolder + "/Nested"));
	writeFile(junkFolder + "/Nested/notes.txt", "x");

	// Videos in a label folder and deep in an unknown folder -> untracked videos; the unknown folder's other files are listed individually.
	const QString strayVideo = f.root + "/Kept/stray.mp4";
	writeFile(strayVideo, "x");
	const QString inboxVideo = f.root + "/Inbox/Sub/clip.mov";
	REQUIRE(QDir{}.mkpath(QFileInfo(inboxVideo).path()));
	writeFile(inboxVideo, "x");
	const QString inboxNotes = f.root + "/Inbox/readme.txt";
	writeFile(inboxNotes, "x");

	// Strays inside known folders, including a hidden-on-Unix leftover -> unknown.
	const QString strayInFrames = keptFolder + "/ffmpeg.log";
	writeFile(strayInFrames, "x");
	const QString strayInPreview = Catalog::previewDirFor(keptFolder) + "/notes.txt";
	writeFile(strayInPreview, "x");
	const QString resplitLeftover = f.root + "/Kept/.darkroom-resplit-0123";
	REQUIRE(QDir{}.mkpath(resplitLeftover));
	const QString strayRootFile = f.root + "/catalog.json.tmp";
	writeFile(strayRootFile, "x");

	// OS metadata -> ignored.
	writeFile(f.root + "/Kept/Thumbs.db", "x");
	writeFile(keptFolder + "/.DS_Store", "x");

	// Under Photos: a claimed photo, a loose image, a non-image, and an unlabeled folder with no images.
	const QString photosAlpha = f.root + "/Photos/Alpha";
	REQUIRE(QDir{}.mkpath(photosAlpha));
	const QString trackedPhoto = photosAlpha + "/tracked.png";
	writeFile(trackedPhoto, "x");
	REQUIRE(catalog.addPhoto(trackedPhoto, photosAlpha, false) != MediaItemId::None);
	const QString loose = photosAlpha + "/loose.png";
	writeFile(loose, "x");
	const QString photoNotes = photosAlpha + "/notes.txt";
	writeFile(photoNotes, "x");
	const QString unlabeledPhotos = f.root + "/Photos/Unlabeled";
	REQUIRE(QDir{}.mkpath(unlabeledPhotos));
	writeFile(unlabeledPhotos + "/readme.txt", "x");

	const CatalogIntegrity::IntegrityReport report = CatalogIntegrity::scan(catalog, f.root);

	REQUIRE(report.issues.empty());

	REQUIRE(report.untracked.size() == 2u);
	for (const CatalogIntegrity::UntrackedFolder& folder : report.untracked)
	{
		const bool isOrphan = pathComparisonKey(folder.folderPath) == pathComparisonKey(orphan);
		REQUIRE((isOrphan || pathComparisonKey(folder.folderPath) == pathComparisonKey(previewOnly)));
		REQUIRE(folder.realFramesPresent == isOrphan);
		REQUIRE(folder.previewPresent == !isOrphan);
	}

	// Only a photo under Photos/<label> carries a label.
	QHash<QString, QString> labelByPhoto;
	for (const CatalogIntegrity::UntrackedPhoto& photo : report.untrackedPhotos)
		labelByPhoto.insert(pathComparisonKey(photo.filePath), photo.labelName);
	REQUIRE(report.untrackedPhotos.size() == 2u);
	REQUIRE(labelByPhoto == QHash<QString, QString>{ { pathComparisonKey(loose), "Alpha" }, { pathComparisonKey(holiday), {} } });

	QSet<QString> videoKeys;
	for (const CatalogIntegrity::UntrackedVideo& video : report.untrackedVideos)
		videoKeys.insert(pathComparisonKey(video.filePath));
	REQUIRE(report.untrackedVideos.size() == 2u);
	REQUIRE(videoKeys == QSet<QString>{ pathComparisonKey(strayVideo), pathComparisonKey(inboxVideo) });

	QSet<QString> unknownKeys;
	for (const CatalogIntegrity::UnknownItem& item : report.unknownItems)
	{
		unknownKeys.insert(pathComparisonKey(item.path));
		REQUIRE(item.isFolder == QFileInfo(item.path).isDir());
	}
	QSet<QString> expectedKeys;
	for (const QString& path : { frameless, junkFolder, inboxNotes, strayInFrames, strayInPreview, resplitLeftover, strayRootFile, photoNotes,
	                             unlabeledPhotos })
		expectedKeys.insert(pathComparisonKey(path));
	REQUIRE(unknownKeys == expectedKeys);
	REQUIRE(report.unknownItems.size() == static_cast<size_t>(expectedKeys.size()));
}

TEST_CASE("scan: dangling label references are reported and repairable; normal mutation rejects them", "[integrity]")
{
	IntegrityFixture f;
	Catalog& catalog = f.catalog();

	const MediaItemId video = f.addVideo("labeled.mp4", "Storage", true, true);
	f.putFrame(f.frameFolder("labeled.mp4", "Storage"));
	f.putFrame(Catalog::previewDirFor(f.frameFolder("labeled.mp4", "Storage")));
	const LabelId validExtra = catalog.createLabel("Extra");
	REQUIRE(validExtra != LabelId::None);

	const LabelId missing = labelIdFromUInt64(999999);
	QJsonArray storedLabels;
	storedLabels.append(static_cast<qint64>(toUInt64(validExtra)));
	storedLabels.append(static_cast<qint64>(toUInt64(missing)));
	{
		MetadataStore::Writer writer = f.library.metadataStore().beginBatch();
		writer.set(video, u"labels", storedLabels);
	}
	catalog.rebuildIndex();

	CatalogIntegrity::IntegrityReport report = CatalogIntegrity::scan(catalog, f.root);
	REQUIRE(report.danglingLabelIssues.size() == 1u);
	REQUIRE(report.danglingLabelIssues.front().id == video);
	REQUIRE(report.danglingLabelIssues.front().missingLabelIds == std::vector<LabelId>{ missing });
	REQUIRE(catalog.mediaItemHasLabel(video, validExtra));
	REQUIRE(catalog.mediaItemHasLabel(video, missing));

	REQUIRE(catalog.removeInvalidLabelReferences(video));
	REQUIRE(catalog.mediaItemHasLabel(video, validExtra));
	REQUIRE_FALSE(catalog.mediaItemHasLabel(video, missing));
	REQUIRE_FALSE(catalog.removeInvalidLabelReferences(video));
	requireRebuildStable(catalog);
	REQUIRE(CatalogIntegrity::scan(catalog, f.root).isEmpty());

	catalog.addLabel(video, missing);
	REQUIRE_FALSE(catalog.mediaItemHasLabel(video, missing));
}

TEST_CASE("scan: a source whose size changed since it was recorded is reported until the size is recorded again", "[integrity]")
{
	IntegrityFixture f;
	Catalog& catalog = f.catalog();

	const QString photosAlpha = f.root + "/Photos/Alpha";
	REQUIRE(QDir{}.mkpath(photosAlpha));
	const QString photoPath = photosAlpha + "/edited.jpg";
	writeFile(photoPath, "png bytes");
	const MediaItemId photo = catalog.addPhoto(photoPath, photosAlpha, false);
	REQUIRE(CatalogIntegrity::scan(catalog, f.root).changedSizeIssues.empty());

	writeFile(photoPath, "converted jpeg bytes");
	const CatalogIntegrity::IntegrityReport report = CatalogIntegrity::scan(catalog, f.root);
	REQUIRE(report.changedSizeIssues.size() == 1u);
	REQUIRE(report.changedSizeIssues.front().id == photo);
	REQUIRE(report.changedSizeIssues.front().recordedSize == 9);
	REQUIRE(report.changedSizeIssues.front().currentSize == 20);
	REQUIRE(report.photoIssues.empty());

	REQUIRE(catalog.refreshSourceSize(photo));
	REQUIRE(CatalogIntegrity::scan(catalog, f.root).isEmpty());
}
