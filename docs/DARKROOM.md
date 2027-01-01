# Darkroom architecture

Darkroom is a C++/Qt 6 desktop application for organizing videos and photos, extracting video frames, and comparing
media. Qt 6.8 is the minimum supported version because decoded cache images are presented through
`QVideoFrame(QImage)`; Qt 6.10 or newer is recommended. The minimum supported macOS version is 15.0, the target of
Homebrew's oldest `libomp` build (see [build.md](build.md)); only Apple Silicon Macs are supported.

This file is the architectural entry point. Subsystem documents contain structure, rationale, and invariants; code
contains implementation detail. Keep both in sync.

## Working route

1. Read [the coding conventions](guidelines.md).
2. Follow the relevant subsystem link below and inspect the implementation plus nearby examples.
3. Before changing QSS, `QComboBox`, or custom styling, read
   [the Qt styling-system quirks](../qtutils/docs/qt-styling-quirks.md).
4. Keep changes in the app unless responsibility genuinely belongs in a shared submodule, and update durable
   architectural facts when they change.

## Repository layout

| Path | Holds |
|---|---|
| `Darkroom/` | Darkroom: `Darkroom.pro`, `src/`, `res/` (app icon, Linux `.desktop` file, its `UI/` icon SVGs, `resources.qrc`) |
| `Quickroom/` | [Quickroom](QUICKROOM.md): `Quickroom.pro`, `src/`, `res/` |
| `Shared/` | the static library both apps link: `Shared.pro`, `src/`, `res/` (the shared `UI/` icon SVGs, `shared.qrc`) |
| `tests/` | Catch2 tests over the Core model; `media-benchmark/` (see [build.md](build.md#media-benchmark)) |
| `docs/` | this documentation; `mockups/` holds static HTML UI mockups, design input only and not kept in sync with the code |
| `scripts/` | `build` and `run_tests` (see [build.md](build.md#scripts)), `create_dmg.sh` (macOS packaging), `create_appimage.sh` (Linux packaging), `build-filetype-icons.py` (Quickroom file-type icons) and `preview-filetype-icons.py` (contact sheets of them), `image_read_benchmark` (see [build.md](build.md#image-read-benchmark)), `thumbnail_cold_benchmark.ps1` (see [build.md](build.md#media-benchmark)), `fit_tone_curve.py` (fits LibRaw renderings' tone curve to cameras' JPEGs) |
| `installer.iss` | Windows installer script (Inno Setup) |
| `.github/workflows/` | CI |
| `Darkroom.pro`, `Tests.pro`, `global.pri` | the two qmake roots and their shared compiler settings |
| `version.pri` | the version of both apps and their packages |
| `info-plist.pri` | builds each app's macOS `Info.plist` from its `res/Info.plist` |
| `vcpkg.json`, `vcpkg-configuration.json`, `vcpkg-triplets/`, `vcpkg.pri` | the third-party libraries and how the projects link them (see [build.md](build.md#vcpkg-libraries)) |
| `update_repository.sh` / `.bat` | fast-forwards the default branch and moves every submodule to its own default branch |
| `gh-pages/` | when present, a git worktree of the CI metrics branch; excluded through `.git/info/exclude` |

Projects, the tests' link trap, CI, and packaging are in [build.md](build.md). Generated solutions,
Makefiles, IDE state, `bin/`, and `build/` are not sources of truth.

The apps' `.ico`, `.icns` and Linux `.png` icons are generated from their SVGs, which are the masters:
`python qtutils/scripts/svg_to_icons.py Darkroom/res/darkroom.svg Darkroom/res/darkroom.ico`, then the same with
`.icns` and `.png`, and all three again for `Quickroom/res/quickroom.svg`.

### Submodules

The git submodules build as static libraries; `file-operations` builds two, the engine and its dialogs.
Each is its own include root except where noted:

| Submodule | Supplies here |
|---|---|
| `cpputils` | `assert/advanced_assert.h`, `CThreadPool`, interruptible threads, storage-speed detection, `timing/profiler.h` (compiled in when `PROFILING_ENABLED` is defined) |
| `cpp-template-utils` | header-only: compiler-warning control macros, `macro_utils.h`, hashing |
| `qtutils` | theme machinery (`CThemeController`, `CBasePalette`, tinted icon engine, `themeicon:/`, style fixups), `CImageViewerWidget`, `CFlowLayout`, natural sort, `CLoggerInMemory`, settings/about dialog bases, message-box helpers, file-manager reveal, sRGB window tagging on macOS |
| `magic-alignment` (root `src/`) | automatic photo alignment fits for PhotoCompareWindow |
| `image-metadata` (root `src/`) | image file parsing that needs only Qt: EXIF read and written, XMP read, reduced to its descriptive fields and written, a JPEG's segments and traits (size, subsampling, coding process, restart interval), the EXIF, ICC profile, bit depth and channels a JPEG, TIFF, PNG, WebP, GIF or BMP states, the common EXIF fields decoded; the capture fields, EXIF tags and JPEG traits as display text for the image info panel |
| `image-processing` | SIMD image resize for ImageViewerWindow and Quickroom's icon tiles; has its own tests and a resize-comparison tool |
| `thin_io` (root `src/`) | native filesystem access for `file-operations`, Quickroom's folder listing and folder watch, and `ImageDecoding`'s reads |
| `file-operations` | inline rename, new-name checks and their user-facing texts for `Shared` and both apps; Quickroom's copy/move engine and its progress and decision dialogs; has its own tests |
| `3rdparty-submodules/ffmpeg-headers` (root `include/`) | headers only, nothing built: the FFmpeg declarations `VideoDecoding` compiles against, matching the FFmpeg version Qt bundles; a Qt under `/usr` (a system Qt) uses the distribution's FFmpeg headers in their place |

Link order matters on GNU ld: a library precedes the ones it uses. The `LIBS` comments in each `.pro` state the order.

### Source trees

- `Shared/src` holds the code both apps use; `Darkroom/src` and `Quickroom/src` hold each app's own.
- `Shared/src` never includes from an app tree: none is on `Shared.pro`'s include path.
- `Darkroom/src` and `Shared/src` share one directory layout and are both include roots, so an include does not name its tree.
- Sources and headers are globbed recursively, so a new file needs no registration.

The directories:

- `Core/` - library, catalog, persistence, identity, the two thread pools (`IoThreadPool` routes disk reads by
  storage speed, `CpuThreadPool` is the process-wide compute pool), `AsyncDelivery`, which delivers a pooled job's
  results to the GUI thread and cancels them, and `FileReads`, which keeps thumbnail reads out of the way of file operations. UI-free.
- `ImageDecoding/` - image loading. Camera raws, chosen by extension, go through LibRaw. The embedded JPEG
  previews count the one in a Leica maker note, which LibRaw does not list. Thumbnails use the smallest, by byte length,
  that is at least 3/2 of its fit into the tile, else the largest. Of the smaller ones, those with the raw's aspect ratio
  come first: many cameras pad a 3:2 raw's 160x120 preview with black bars. The viewer and photo compare use the shared
  raw rendering setting (the largest preview, or LibRaw's half-size or full rendering). A `.tif` thumbnail is made from
  the smallest of the TIFF's embedded previews that is large enough in the same sense. When none is, a TIFF of 16 MiB or
  more uses its largest preview upscaled, by 2 at most: a soft tile is preferred to reading such a file whole. Any other
  TIFF is read whole. A preview is a reduced-resolution IFD, JPEG-compressed (Helicon Focus writes one, 3840 px wide in
  the files seen) or uncompressed (Capture One, 160 px or 386 px), or the thumbnail in the Photoshop image resources
  (160 px from Photoshop, 256 px from Camera Raw and Lightroom). A JPEG one is decoded by libjpeg-turbo, not by Qt's
  TIFF reader: 6.12.1's supports JPEG compression, 6.11.2's does not. A preview is given no profile: Helicon Focus, Lightroom
  and Capture One 12 write theirs in sRGB into Adobe RGB TIFFs. Older Capture One versions do not, and their tiles come out
  less saturated.
  A few TIFFs hold a thumbnail as their first image, with the full-size one in a SubIFD or on the next page: see
  `findTiffImageBehindPreview` in `image-metadata`. Qt's reader always decodes the first image, so it is given such a file
  through a `QIODevice` that reports the full-size image as the first. That avoids a patched copy of a file that may be
  hundreds of MB. The decoded size, the header-only size read and the image info panel all describe the full-size image.
  When it does not decode, the thumbnail stands in for it, marked as an embedded preview.
  Qt's reader ignores the orientation in a PNG's or a WebP's EXIF, so it is read through `image-metadata`.
  A raw without a JPEG preview gets the half-size rendering in its place, except for thumbnails: those use its largest bitmap
  preview, upscaled by 4 at most, when it has one. A DNG whose color matrix is a placeholder, the identity matrix Capture
  One 20 writes, renders with LibRaw's own matrix for the camera. LibRaw's linear output goes through our tone curve after
  the exposure the camera's rendering adds: a DNG's BaselineExposure, Fujifilm's DR modes, Canon's Highlight Tone
  Priority.
  The curve is fitted to cameras' own JPEGs, with deeper blacks by choice. With an embedded JPEG preview, that exposure
  is then shifted to match the preview's midtones, which catches what the metadata does not record, such as Canon's Auto
  Lighting Optimizer. A thumbnail-sized preview is not matched: its exposure need not follow the camera's rendering.
  Other files are routed by content: JPEG
  through libjpeg-turbo, every other format through Qt's image plugins. Reading and decoding are separate calls, for
  the I/O and CPU pools. For thumbnails and the viewer's previews, a JPEG decodes DCT-reduced, and a raw
  rendered by LibRaw hands over its embedded JPEG before the whole file is read. A LibRaw rendering reports its
  progress and can be abandoned between its stages. `readUprightImageSize` reads only the headers, for layouts sized
  before decoding. UI-free.
- `VideoDecoding/` - a video's properties read, and one of its frames, a sequence of them at a fixed rate, or every N-th of its frames or of a range's decoded
  (a sequence's frames scaled to 8-bit Y'CbCr 4:2:0 in the video's own matrix and range, or to RGB), in this process by Qt Multimedia's own FFmpeg libraries: loaded at run time
  from Qt's folder and called through `ffmpeg-headers`, so nothing links FFmpeg. `QMediaPlayer` only seeks to the exact
  frame, decoding forward from the keyframe before it; `VideoDecoding` can also stop at that keyframe. Software,
  hardware-first or software-first decoding (hardware only for a codec with no software decoder): Qt's FFmpeg decodes AV1 only in hardware.
  The frame cache decodes hardware first, falling back to software.
  - Single frames and preview frames decode in two stages, which may run on different threads: `readPackets` reads the compressed packets
    each frame needs, from the keyframe a seek lands on to a margin past the frame; `decodePackets` decodes them with
    decoders of one kind, hardware or software, without touching the file. The frame cache's sequences decode as they read.
  - Video tiles and previews decode on `DecodeDispatcher`, in those two stages: each video's read on `IoThreadPool`, while fewer
    videos than there are decoders are being read or wait for one; its decode on one of 2 GPU threads (hardware decoders) or in a
    task on `cpuThreadPool()` (software), up to the pool's size. A video's route sets where it may decode: AV1, and HEVC or VP9
    above 1080p or 8 bits, wait for a GPU thread; MPEG-2 and interlaced H.264 decode in software; the rest go to whichever
    decoder takes them first. A video the hardware fails on moves on to software.
    Measured on the benchmark's prototype of this design (its own reader and decoder threads, not the pools) against the earlier
    2 hardware slots that a decode took while one was free: level on whole corpora warm, 3-4x faster for 4K HEVC previews,
    1.2-2.6x faster cold from an HDD ([video-thumbnail-performance.md](video-thumbnail-performance.md)).
  - On Windows the hardware path is DXVA2 alone. D3D11VA was slower on Intel and older NVIDIA GPUs, crashed after a seek into
    an AVCHD file, and returned garbled H.264 frames on an HD 3000 without an error.
  - A device that refuses a kind of stream (codec, profile, pixel format, larger than 1920x1088 or not) does not decode that
    kind again in the process. The kind comes from the decoder once it has read the stream, so each such file still opens a
    decoder on the device, which declines it.
  - Frames at a fraction of the duration (tiles, previews) skip `avformat_find_stream_info` for an MP4, MOV, Matroska, WebM,
    ASF or AVI whose header gives the size and the duration. The call decodes frames for what the header leaves out; it was
    most of the read stage's CPU time, on the HDD's single I/O worker
    ([video-thumbnail-performance.md](video-thumbnail-performance.md)). Without it:
    - FFmpeg's codec parser reads what the route needs from the packets already read: H.264's field order, HEVC's pixel
      format, VP9's profile. Where it cannot, the file is read again with the call.
    - A Matroska, WebM or ASF file without a start in its header gets the container's start from its first packets.
    - A fragmented MP4 whose `moov` holds no samples loses its start time, so its frame times count from 0, not from its
      first frame: an accepted offset.
    - `VideoProperties` lacks what only the video stream states: often the transfer function (HDR), the bit depth and an
      MP4's sample aspect. `DecodeDispatcher` completes them from the first decoded frame.
    MPEG-TS and MPEG-PS always make the call: their duration is estimated from the timestamps at the end of the file.
    The frame cache and the decode of every N-th frame always make it too: the frame cache and a range, which
    single-frame extraction decodes as well, take their times from the player, which counts from the container's start,
    which only the call computes for every container.
  - Counting from the container's start is what Qt's FFmpeg backend does, not what Qt documents: known and not acted on,
    see [non-contractual-behavior.md](non-contractual-behavior.md).
  - Interlaced H.264 decodes in software: on a UHD 630, DXVA2 crashed FFmpeg on an interlaced AVCHD file decoded among
    other videos, not on the file alone. MPEG-2 also decodes in software, whatever the decoding mode: slower in hardware
    on three of the four GPUs measured.
  - Each hardware device is created once per process. Its creation, with the GPU (DXVA2) or driver (VA-API) it runs on, and
    each newly remembered refusal are logged, once each.
  Used by Quickroom's video tiles, oscillating playback's frame cache, the video player's frame extraction, `VideoPreviews`,
  `VideoSplitting` and the media benchmark. UI-free.
- `ImageEncoding/` - saving an image: JPEG through our libjpeg-turbo, whose SIMD Qt's bundled copy lacks; the other
  formats through Qt's writer plugins. Also the formats offered, atomic writes, and the EXIF and XMP of a JPEG
  or a PNG from `ImageMetadata`. A JPEG goes without EXIF or XMP over 64 KB, its segment's limit; a PNG has no such limit.
  XMP over 1 MB is not read for any output: a hostile packet would take too long to parse.
  On request a file is saved without metadata, only with its color profile. UI-free. Known limitations, accepted:
  - A PNG's compressed XMP or ICC profile is decompressed whole, before any size check: a hostile file of a few MB can take several GB of memory.
  - LibRaw skips a raw's XMP of 5.1 MB or more, so its loss is not reported, unlike that of other XMP over 1 MB.
- `ImageMetadata/` - what needs LibRaw on top of the `image-metadata` submodule. `RawExif`: a camera raw's EXIF and XMP
  through LibRaw, and both for an image written from any source, fitted to its upright pixels. A JPEG source's EXIF is edited
  in place, so its MakerNote stays valid; a raw's, or the one a TIFF, PNG or WebP embeds, is rewritten without one.
  The source's XMP is reduced to a fixed list of descriptive fields, such as keywords, rating, caption, author and rights: the others
  describe the source file, and would be wrong in the output (orientation, raw settings still to be applied, a gain map or a video).
  `readImageInfo` gathers what a file states about itself: the common EXIF fields decoded, the other tags with their
  specification names, the bit depth and the channels (a raw's from LibRaw), a TIFF's page count, a JPEG's traits, the color profile, embedded or declared in EXIF, and a PNG's or JPEG's texts. It returns values
  only; `Windows/ImageInfoRows` formats them for display. UI-free.
- `UiComponents/` - widgets reused by more than one window.
- `Windows/` - top-level windows and dialogs, the workflows that prompt the user or pump events (import execution,
  rename, delete, label management, frame extraction, source relocation), and collaborators that serve one window
  (`OscillatingPlayback`).
- `Theme/` - the selectable themes and application styling.
- `App/` - `Application`, the startup and shutdown both apps' `main()` share, and `MemoryLog`, the in-memory log sink
  it installs; `showAboutDialog`, both apps' About box with the third-party components they ship.
- `crashhandler/` - Windows-only minidump writer, a no-op elsewhere; `Application` installs it with the temp directory
  as the dump location.
- Root - app-wide modules: `SharedSettings.h` (the shared settings store, its keys and defaults), `Shortcuts.h`
  (shortcut strings shared by several windows), each with a Darkroom-only counterpart (`DarkroomSettings.h`,
  `DarkroomShortcuts.h`), `Import` (per-item import workers, UI-free),
  `VideoPreviews` (a video's preview frames, decoded in this process, UI-free), `VideoSplitting` (a video's frames, all or those
  of a range, as image files, decoded in this process, UI-free),
  `PathComparison` (paths compared as text, case- and separator-insensitively, and rebased by moves, UI-free),
  `FolderPreviewFiles` (the files a Quickroom folder tile shows, UI-free),
  `RecentPaths` (most-recent-first path lists in the settings store, and their numbered menu text), `Utils`
  (path and file helpers, the supported-extension lists, error-reporting message boxes), and
  `main.cpp`.

Placement rule: a file that prompts or pumps events belongs in `Windows/`; a UI-free worker at the root or in
`Core/`; a widget shared by several windows in `UiComponents/`.

App includes are layer-qualified from `src`, such as `"Core/Catalog.h"` and `"UiComponents/MediaItemWidget.h"`.

### Supported media types

The two extension lists in `Shared`'s `MediaFiles.cpp` and the camera raws in `ImageDecoding::RawFileSuffixes` define what both
apps treat as a video or an image. An extension listed twice does not compile. `classifyListedEntry` in `MediaFiles.cpp` applies
them to a folder listing, for Quickroom's folder view. Five artifacts mirror the lists by hand and must be extended with them:
- the installer's file associations;
- the `MimeType` key of Quickroom's Linux desktop entry, `Quickroom/res/quickroom.desktop`;
- the document types of Quickroom's macOS `Quickroom/res/Info.plist`, with a type declaration for any suffix macOS has no type for;
- the Quickroom file-type icons under `Quickroom/res/filetypes/`, generated by `scripts/build-filetype-icons.py` and
  listed in `quickroom.qrc`;
- Quickroom's `FileTypeIcons`, mapping image formats and camera raw and video suffixes to those icons.

### Resources

- Resources are not globbed: an icon added to a `res/UI/` folder must be listed in that tree's `.qrc`.
- An icon goes with the code using it: the theme's and the shared windows' icons are in `Shared/res/UI/`.
- Both trees' icons are under `:/UI`.
- `Application` registers the shared resources with `Q_INIT_RESOURCE(shared)`, which a static library requires.

## Cross-cutting principles

- **Catalog is the authoritative media-item and label model.** It is keyed by `MediaItemId`, maintained through its
  mutation API, and never reconstructed from disk during normal refresh. Disk reconciliation is explicit.
- **Library is the stable root-bound owner.** MainWindow owns one immovable `Library`; a complete private state
  containing root, MetadataStore, and Catalog is replaced transactionally. Persistent collaborators borrow
  `Library&`; narrow direct borrows cannot span `setRoot`.
- **`Library::catalogChanged` is the stable invalidation seam.** Persistent views subscribe to Library rather than
  the replaceable Catalog state.
- **JSON has one checked boundary.** Candidate files are distinguished as absent, invalid, or valid before model
  construction. Atomic write failure remains dirty and retryable and blocks silent state loss.
- **Labels own no disk objects.** A stored item's location may imply one ordinary label, but that relationship belongs
  to the item. Catalog refuses ambiguous mutations, item orphaning, unsafe label paths, and destructive registry
  changes whose relocation did not complete.
- **Container replacement must preserve capabilities.** Selection, keyboard navigation, drag-and-drop, focus, and
  other behavior supplied by the old widget need explicit equivalents in the new one; see
  [main-window.md](architecture/main-window.md#media-grid--multi-select).
- **Background disk reads use `Core::IoThreadPool`.** Fast storage receives bounded parallel reads; slow,
  external, network, or unknown storage shares a serial worker to avoid seek thrashing. CPU work follows on the
  process-wide `cpuThreadPool()`. Long-running non-read work owns an appropriate separate worker instead of
  blocking the I/O route; so do recent-library availability checks, which can hang on unreachable storage.
- **Never wait for a dispatched video decode on a pool thread.** `DecodeDispatcher`'s stages run on `IoThreadPool` and
  `cpuThreadPool()`: a pool task that waits for one can hold the thread its own read needs. Pool tasks dispatch and return.
- **Every image decode goes through `ImageDecoding`**, never `QImageReader` or `QImage::load` directly. qtutils'
  viewer widget displays images decoded outside it and reads only animated files itself.
- **Decoders carry the color profile, displays convert.** A decoded image comes with its ICC profile: the one a JPEG
  embeds, the one Qt reads for the formats it decodes, or Adobe RGB when only EXIF declares it. With the shared color
  management setting on, each display converts to sRGB at its own resolution: the viewer widget its display buffer,
  thumbnails after their resize, photo compare on load. Conversion goes through Little CMS, never Qt: Qt rejects valid
  profiles. macOS windows are tagged sRGB, so the system converts them to the display.
- **Reliance on behavior a dependency does not promise is listed in
  [non-contractual-behavior.md](non-contractual-behavior.md)**, each with how its loss would show. Look there first
  when something breaks after a Qt, FFmpeg or system update.
- **Language and framework conventions live in [guidelines.md](guidelines.md).**

## Subsystems

### [Data model and identity](architecture/data-model.md)

Stable Library lifetime and root replacement, library layout, `MediaItemId` and `LabelId`, dumb per-item
`MetadataStore` persistence, nested writers, and checked JSON publication.

### [Catalog and labels](architecture/catalog-and-labels.md)

The authoritative item/label model, stable label ids, storage-label reconciliation, mutation and relocation
invariants, verified paths, batching, empty-label persistence, and explicit integrity checking.

### [Main window](architecture/main-window.md)

Library startup and switching, browser update layers, lazy grid population, native multi-selection, item and label
workflow ownership, rename transactions, integrity-check ownership, and diagnostic logging.

### [Media cards and thumbnails](architecture/media-widgets.md)

`MediaItemWidget`, `ThumbnailWidget` and its image sources, label-drop and drag behavior, asynchronous read/decode ownership, rendering
invariants, and card geometry controls.

### [Frame viewing, playback, and photo comparison](architecture/playback.md)

Persistent frame viewing, multi-video frame comparison, the single-image viewer, built-in playback and saved loops,
oscillating cache presentation, frame extraction, and PhotoCompareWindow's shared-view/per-photo-alignment
model.

### [Settings and theme](architecture/settings-and-theme.md)

`QSettings` ownership, SettingsDialog behavior, the selectable theme system and its qtutils machinery, central
application styling, and custom controls used where platform widgets cannot express the intended visuals.

### [Import and frame extraction](architecture/import.md)

UI-free photo/video workers and interactive coordination, preview generation and reuse, transactional on-demand full
extraction, ImportDialog staging and provisional labels, duplicate boundaries, relocation, and catalog publication.

## Improvement backlog

See [darkroom-backlog.md](darkroom-backlog.md).
