# Quickroom architecture

Quickroom is a fast image browser/viewer: a filesystem browser showing folders and media as a thumbnail grid,
with Darkroom's image viewer and video player for opening items. It has no library, catalog, or labels - items
are files, identified by path. It ships from this repo as a second exe built on Darkroom's components, and is
distributed with Darkroom: the same Windows installer, the same macOS disk image.

Read [DARKROOM.md](DARKROOM.md) first for the repository layout, including the `Shared` library both apps link, and
the coding conventions.

## Structure

`Quickroom/src/` holds the Quickroom-only code:

- `main.cpp` - Shared's `Application` startup, plus the startup routing below. Its own
  application identity ("Quickroom") keeps its QSettings separate from Darkroom's; see
  [settings-and-theme.md](architecture/settings-and-theme.md) for the store both apps share.
- `FileOpenRequests` - macOS only: the files Finder asks Quickroom to open, at launch and while it runs; see Startup.
- `BrowserWindow` - the main window: navigation header (back/forward/up, path field, Browse button, Photos/All/Videos
  filter, name filter, `SortControl`), `MediaGrid` of tiles, status-bar counts (of the folder, and of the selection per extension), main
  menu. Owns the Back/Forward history. The path field's dropdown is a separate, saved history of the folders opened from
  the field itself, Browse, or a folder on the command line. Self-deleting, created through `showForFolder`, which
  resolves the folder to open and can select one entry in it. Both filters stay set across navigation; the media type
  filter never hides folders.
- `FolderListing` - the folder's entries, listed through thin_io: folders and supported media files, without hidden
  entries. Also the browser's order: by name, date (created or modified, see `SortControl` in
  [main-window.md](architecture/main-window.md)) or extension, folders first when ascending and last when descending.
  The viewer and player opened from the command line browse in that order too.
- `SettingsDialog` - Quickroom's own: theming, camera raw rendering, color management, the video player's frame extraction format.
- `FileOperations` - file operations with Quickroom's confirmation policy, shared by the browser and the
  standalone viewer: deletion, the file clipboard, and copy/move through the `file-operations` engine.
- `BatchConvert/` - resizing and converting images in batch: `BatchConvertPlan` (options, resizing, target names),
  `BatchConvertJob` (the pipeline), `ConvertedOriginals` (which originals may be deleted afterwards), `BatchConvertDialog`.

Every tile is a `ThumbnailWidget`: images through a single-file `ImageFilesSource` (the FrameViewerWindow pattern),
videos through `VideoFrameSource` in a film strip, folders through `FolderSource`. A cloud file
whose contents are not on this machine (thin_io's `contents_not_local`) gets `IconSource`, the native file icon: browsing never
reads it, since reading would download it. Its tile is rebuilt when its contents are downloaded or freed up. Video frames
have no disk cache, like images: they decode again each time a folder is shown. Lazy dwell-loading, async decode, and
Ctrl+wheel zoom are shared behavior, and `MediaGrid`'s card factory materializes tiles on demand. The grid drives drag and drop -
a multi-selection exports all selected paths as file URLs - so tiles offer no single-file drag of their own. Each tile
is its row's card and fills the cell; the view paints no cell background, and the tile shows selection itself through
the `selected` property the grid keeps on every card.

A folder tile is our own drawing of a folder, the same on every platform, with thumbnails of the media inside:
- `pickFolderPreviewFiles` picks the files, whatever the browser's sort order and filters: the folder's own first ones by name,
  else files from its subfolders, one level down and from a limited number of them. Cloud files not on this machine are skipped.
- A file that fails to load counts as missing: the next one replaces it, up to a limited number of failures per tile.
- The tile's width sets how many: 1, 2, 4 or 9.
- The folder has the theme's accent color; a theme switch redraws the tiles.
- The tile reloads when the folder's modification date changes, which adding, removing or renaming an entry directly in it
  does. A file rewritten in place or a change in a subfolder shows when the parent folder is listed anew.
- On Windows, listing a cloud folder never opened on this machine may fetch its names: thin_io does not report such folders.

All tiles share one size, as the grid's uniform item sizes require. Zoom sets the width; the height gives the image area
the aspect of the folder's first local image in sort order, within 1:2 to 2:1, read from its headers when the folder is listed.
Without an image, the first local video's frame sets the aspect, between the film bands. Only the header is read when it
gives the video's size and duration, since decoding frames would hold up the window; the pixels count as square unless the
header states their aspect. The tiles are square when the folder has neither images nor videos, or when every file of the
kind that sets the aspect is in the cloud.
Re-sorting, filtering and refreshing keep the size.

A file tile's caption is its name without the extension. An image or video tile has an info row above it, unless View > Extra
info is off: the resolution stored in the file, turned upright, and the file size where both fit. A cloud file's shows only its
size: the file is never read. A folder tile has no info row, so its picture gets the row's height. The same menu item shows the
duration over a video tile's picture. The resolution and the duration come from the thumbnail's own read of the video, also when
no frame decodes.

The file type's icon, from `FileTypeIcons`, ends the info row, or the caption without one: for images the format detected from
the decoded data, so a misnamed file shows its real type; for camera raws, videos and cloud files the suffix.

Activation: the grid's (double-click, or Cmd+O on macOS) and Enter on every platform. Folders navigate in place
(queued: the rebuild would delete the row whose activation is still being handled); images open `ImageViewerWindow`
browsing the images shown, and videos open `VideoPlayerWindow` browsing the videos shown, each with the browse
position reflected back into the grid selection.
Neither window gets Darkroom's library features: no Best action, no persisted speed or saved loops, no frame target
(see [playback.md](architecture/playback.md)).

Deletion: Del moves to Trash, Shift+Del deletes permanently, in the grid (the whole selection, folders with
their contents) and in the image viewer and video player (the current item). Only a permanent deletion or one
including a folder asks first. The filesystem step is the shared `PathDeletion` module; the viewer and player delete
through the removal actions `FileOperations` installs, and the browser removes the deleted entries in place instead
of relisting.

Rename: F2 or a tile's menu, for a single entry, through file-operations' `inlineRename`. Renaming onto a file asks
before replacing it permanently; a folder is never replaced. Open viewers and players follow the renamed file.

New folder: F7, the File menu or the menu of the grid's empty area. A relative path such as `a/b` creates every folder
missing on it. The suggested name is the first free "New folder (n)".

Photo comparison is Darkroom's `PhotoCompareWindow` (see [playback.md](architecture/playback.md#photocomparewindow)),
opened from the context menu of a selection of two or more images, or from Tools > Compare photos (Shift+C), which
also takes a single selected image and otherwise opens empty to take dropped files. It is parentless, for a taskbar
button of its own. Its pane menu moves the photo to Trash unasked and removes its entry from the grid.

Copy and move:

- Ctrl+C / Ctrl+X put the selection on the clipboard as file URLs, a cut with the marker file managers use for
  "move on paste" (Explorer's on Windows, KDE's and GNOME's elsewhere). Tiles of cut files are faded, whichever app cut
  them. Ctrl+Shift+X puts the selection's full paths on the clipboard as text, one per line.
- A tile's menu copies or moves to a chosen folder or to one of the 10 most recently used, one list for both. The
  folder shown is listed disabled; a listed folder is checked for existence only when picked.
- Ctrl+V pastes into the folder shown; a folder tile's menu pastes into that folder. Everything on the clipboard is
  pasted, folders and unsupported files included. A cut is moved and taken off the clipboard.
- A drop lands in the folder tile under the cursor, else in the folder shown. It follows file managers: a move within
  one volume, a copy across volumes, unless the copy or move key is held. Dragging out offers copy and move; the target
  performs a move itself.
- The `file-operations` engine runs each transfer except a paste on Windows in its own progress dialog, which asks about
  collisions. Its copies and moves keep links as links.
- On Windows every paste is Explorer's own Paste, with Explorer's dialogs. It also handles what the engine cannot read:
  virtual files (contents without a path), and files copied on a VMware host, whose paths are listed before the files
  exist. On quit, Quickroom waits for such pastes to finish.
- Before a move, open players, viewers and tiles release the files moved. The folder watch shows the result.

Resize / convert, from the menu of a tile selection with images, or from Tools (Shift+R) for the selected images, if any:
- The dialog lists the images. Images and folders dropped on it join the list until the conversion starts; Del removes
  images from it. During the conversion the list marks the images being converted, written, skipped and failed.
- Resizing is optional: the image fits a box inside or outside, locked to enlarging or shrinking if asked. The box's sides
  swap for an image of the other orientation, unless that is turned off.
- The format is the original's where writable, else JPEG, or one chosen for all. Lossy formats take a quality; JPEG takes
  a chroma subsampling.
- "Remove metadata" saves only the pixels and their color profile. The output file still gets the original's modification time.
- Each image is written to a subfolder beside its original, to one folder for all, or into its original's folder.
- A name already taken by another image of the batch gets a counter. Before starting, one question covers the files
  already on disk: replace, keep both (with a counter), or skip. An original replaced by its own conversion goes to Trash,
  and back if the conversion cannot be saved. The image fails, and its original stays, when the original cannot go to
  Trash, such as on a network drive without one, or when its conversion has one of the problems below. The modification
  time is the exception: it is set after the replacement.
- "Delete originals" moves the originals to Trash after the whole batch, unless it was cancelled. It keeps the originals of
  failed and skipped images and of outputs with a problem, and any whose deletion could lose an image, see `ConvertedOriginals`.
- An output has a problem when it lacks something of its original: the original is damaged, holds more frames or pages,
  decoded only as its embedded preview, or has EXIF too large for a JPEG or XMP too large to keep, unless metadata is removed; or its
  modification time could not be kept. The dialog lists these with the failures.
- Damage is noticed only where libjpeg-turbo or LibRaw reports it. The formats Qt decodes report none, CMYK and 12-bit JPEGs
  included, and LibRaw misses it in some raws, such as uncompressed ones.
- Camera raws get the full rendering. An output keeps the original's modification time. Unless metadata is removed, it also keeps:
  - as a JPEG or a PNG, the EXIF and the descriptive fields of the XMP, see `ImageMetadata`. A TIFF, WebP or BMP output has neither, and
    the dialog does not list that as a problem;
  - as a PNG, the other texts of a PNG original;
  - as a JPEG, a PNG, a TIFF or a BMP, the DPI of an original in one of these formats.
- Each image goes through three stages: reading on the I/O pool for its source; decoding, resizing and encoding on the
  CPU pool; writing on the I/O pool for its target. A target on a slow volume other than its slow source's is written by a
  one-thread pool of the job's own: the I/O pool's single serial worker would otherwise serialize the two volumes.
- The parallelism is one image per CPU worker, with twice as many images in flight.

On Windows a tile's menu ends with "Explorer context menu": Explorer's own (classic) menu for the same files, opened beside
the item like a submenu, on hover or click, while Quickroom's menu stays open behind it. The shell side is cpputils'
`system/shellcontextmenu`.

The browser watches the folder it shows through thin_io's `directory_watcher` (`FolderWatcher`) and refreshes it
shortly after a change, so changes made by other programs appear without F5. A refresh compares the listing with the
grid: unchanged entries keep their tiles, and a file rewritten in place gets a new one. A large batch of added files drops
all tiles, since adding rows around them is slow; those on screen are built again. When the shown folder disappears, the
browser moves to its nearest existing ancestor.
- A change to a file whose extension the browser does not show causes no refresh.
- Where notifications may miss changes (such as a network volume on Linux or macOS) or the folder cannot be watched, the browser also refreshes every few seconds.
- A watch that ends (the volume ejected, the folder replaced) restarts a few seconds later, with a refresh. The watch never keeps a volume from ejecting.

Each folder's selection and scroll position is remembered when the browser leaves it, and restored when any browser lists
it again during the same run: by Back, Forward, Up, or opening it anew. Up always selects the folder left.

Browser state (last folder, tile width, extra info, sort order, media type filter, window geometry) persists under `browser/*` settings
keys. The name filter is not saved. A browser asked to select an entry that the saved media type filter hides starts on All
and leaves the saved choice alone.

The last folder is stored together with its first selected entry when a browser closes or the app quits. The next browser
selects that entry and scrolls to it if it lists the entry, is not asked to select another, and has no view of the folder
remembered from the same run.

## Startup

The first command-line path decides which window opens; further paths are ignored.

- **Folder** - the browser, listing it.
- **Image** - the viewer alone, browsing the images beside it in that folder. No browser is created: building
  one lists a directory, and its folder replaces the remembered one on exit, which opening a single file must not do.
- **Video** - the player alone, browsing the videos beside it in that folder.
- **Missing path** - reported, then the browser.
- **Any other file** - the browser on its folder, where that file is not listed.
- **No path** - the browser, on the remembered folder, else Pictures, else home.

On macOS, Finder passes files as file-open requests (`QFileOpenEvent`), not as arguments: when it launches Quickroom,
and for Open With or a drop on the Dock icon while Quickroom runs. `FileOpenRequests` routes them as above:
- The startup window waits for AppKit's did-finish-launching notification, which comes after the requests the launch
  brought. It opens the command-line path, else the first requested path.
- A request while Quickroom runs opens a new window. A request for several files opens only the first.
- Both rely on Qt behavior it does not document: Qt delivers all events of one request before the event loop runs again.
  In Qt 6.11, `application:openFiles:` (`src/plugins/platforms/cocoa/qcocoaapplicationdelegate.mm`) calls
  `QWindowSystemInterface::handleFileOpenEvent` (`src/gui/kernel/qwindowsysteminterface.cpp`) once per file, and that
  delivers the event at once through `QGuiApplicationPrivate::processWindowSystemEvent`. If Qt queued them
  instead, a launch with a file would open the browser as well, and a multi-file request several windows.
- The alternative, an open-documents Apple Event handler of our own, needs no Qt behavior but replaces the handler
  AppKit installs beneath Qt.

With a single file the viewer is the only window, so Esc closes it and the app exits. Leaving fullscreen hands
off to the browser instead: the viewer's exit-fullscreen handler opens it on the image currently shown, then
closes the viewer. The browser must open first, because closing the only window would quit the app.

## Improvement backlog

See [quickroom-backlog.md](quickroom-backlog.md).
