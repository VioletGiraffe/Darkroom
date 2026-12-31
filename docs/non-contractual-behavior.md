# Reliance on non-contractual behavior

[← Back to architecture index](DARKROOM.md)

Places where the apps' correctness or speed depends on something Qt, FFmpeg, LibRaw, an operating system or a tool
does without promising it: behavior read from its source or observed, a convention, or a private interface. An update
of that dependency can change it without notice. When something breaks after such an update, look here first.

- An entry is added with the code that starts relying on the behavior, and removed with it.
- "Checked in" is the version whose source or behavior was read. A newer version is unverified.
- Quirks the code works around without relying on them are not listed here.

## Qt Multimedia

### A seek shows the first frame that ends at or after its position

- **Breaks as:** a frame step in the video player moves between keyframes, or not at all; an A-B loop starts on another
  frame than the one marked.
- **Relied on:** Qt's FFmpeg backend seeks to the exact frame. Qt's documentation of `QMediaPlayer` positions does not
  say which frame a seek shows.
- **Checked in:** Qt 6.12.1. `StreamDecoder` and `Renderer` (`src/plugins/multimedia/ffmpeg/playbackengine`) discard
  the frames that end before the seek position. A seek reports its frame through `videoFrameChanged` even when it is the
  one already shown (`VideoRenderer` makes a new `QVideoFrame`), which ends the wait for it.
- **Used by:** frame stepping, which seeks just outside the frame on screen, `PreviousFrameSearch` (see
  [playback.md](architecture/playback.md#seek-keys)); an A-B loop and the reopening of a released file, which seek just
  past the start of the frame that was on screen.
- **Without it:** stepped frames would need a decoder of the player's own, presenting to the video sink as
  oscillating playback does.

### Player positions count from the container's start

- **Breaks as:** in a file whose container starts before its video stream, an extracted frame, the ends of an extracted
  interval and the oscillation frames are offset from the frame on screen by that difference.
- **Relied on:** Qt's FFmpeg backend counts `QMediaPlayer` positions, and the start times of the frames it shows, from the
  container's start. Qt documents the positions only as counted from "the beginning of the media".
- **Checked in:** Qt 6.12.1. `Demuxer` (`src/plugins/multimedia/ffmpeg/playbackengine`) adds the container's
  `start_time` to a seek position. Its own comment calls positions not calculated correctly for a non-zero start, to be
  fixed separately: a change here is likely.
- **Used by:** `VideoDecoding::TimeRange` and `decodeFrames`' start, the times that single-frame extraction, frame series
  extraction and the frame cache take from the player.
- **Without it:** not acted on. The impact is limited to the files above, and the detail is unreliable to pin.

### Its FFmpeg is a set of shared libraries an app can load

- **Breaks as:** no video tiles, previews, frame extraction or oscillating playback, while playback itself still works.
  The reason shown names the library file that was not found, or the function a library lacks.
- **Relied on:** Qt's own builds bundle FFmpeg as separate shared libraries under FFmpeg's own file names, which carry
  the major version (`avcodec-<major>.dll`, `libavcodec.<major>.dylib`, `libavcodec.so.<major>`), in the Qt
  installation's binaries or libraries folder, and deployed beside the app (Windows), in `../Frameworks` (macOS) or in
  `../lib` (Linux). Qt promises neither the files, their names and place, nor the FFmpeg version.
- **Checked in:** Qt 6.12.1, which bundles FFmpeg 9.0.2.
- **Used by:** `VideoDecoding`, which loads them through `LibavLibraries`, each library after the ones it depends on,
  and calls them through the `ffmpeg-headers` submodule. A Qt that bundles another FFmpeg major version needs that
  submodule updated to match.

### A paused player submits no frames to its video sink

- **Breaks as:** flicker or stray frames during oscillating playback.
- **Relied on:** while paused, `QMediaPlayer` submits a frame to the `QVideoSink` it is attached to only after a seek, so
  the frames we submit to that sink stay on screen.
- **Checked in:** Qt 6.12.1. A paused `Renderer` (`src/plugins/multimedia/ffmpeg/playbackengine`) renders only a step
  the engine forces.
- **Used by:** `OscillatingPlayback`, which keeps the paused player attached (see
  [playback.md](architecture/playback.md#oscillating-playback)).

## Qt

### `QProgressDialog` hides on Cancel only through one replaceable connection

- **Breaks as:** after Cancel or Esc, the extraction progress dialog disappears while the extraction still runs, and a
  click can then close the window that owns it; or Esc does nothing. The `[cancellingdialog]` test fails.
- **Relied on:** the dialog hides on Cancel only because its constructor connects `canceled()` to its own `cancel()`,
  which a disconnect without a named slot removes, and `setCancelButton()` creates the one Esc shortcut.
- **Checked in:** Qt 6.12.1. `QProgressDialogPrivate::init` and `QProgressDialog::setCancelButton`
  (`src/widgets/dialogs/qprogressdialog.cpp`).
- **Used by:** `CancellingProgressDialog`.
- **Without it:** a progress dialog of our own, built on `QDialog`.

### macOS: all file-open events of one request arrive before the event loop runs again

- **Breaks as:** launching Quickroom with a file from Finder also opens the browser; a request for several files opens
  several windows.
- **Relied on:** Qt delivers every `QFileOpenEvent` of one Finder request at once, not through the event queue.
- **Checked in:** Qt 6.11. `application:openFiles:` (`src/plugins/platforms/cocoa/qcocoaapplicationdelegate.mm`) calls
  `QWindowSystemInterface::handleFileOpenEvent` (`src/gui/kernel/qwindowsysteminterface.cpp`) once per file, and that
  delivers the event at once through `QGuiApplicationPrivate::processWindowSystemEvent`.
- **Used by:** Quickroom's `FileOpenRequests` (see [QUICKROOM.md](QUICKROOM.md#startup)).
- **Without it:** an open-documents Apple Event handler of our own, which needs no Qt behavior but replaces the handler
  AppKit installs beneath Qt.

### A list lays out all rows after each insertion only while it has item widgets

- **Breaks as:** speed only. Adding a large batch of files to a folder shown in Quickroom's browser gets slower, or the
  tiles are dropped and rebuilt without need.
- **Relied on:** while a `QListWidget` has item widgets, Qt lays out all rows after each insertion to keep the widgets
  in place; without them, it lays the rows out once, after the last insertion.
- **Checked in:** Qt 6.12.1. `QListView::rowsInserted` schedules a layout; `QAbstractItemView::rowsInserted` then calls
  `updateEditorGeometries`, which runs the scheduled layout at once unless the view has no item widgets.
- **Used by:** the browser's refresh after a folder change, which drops all tiles before a large batch of insertions
  (`BrowserWindow`).

### The TIFF reader takes the first image's place from the device, through `readData()`

- **Breaks as:** a TIFF that starts with a thumbnail shows the thumbnail in place of its full-size image.
- **Relied on:** Qt's TIFF plugin decodes the image of the first IFD, whose offset it reads from the device. It reads
  any device through `readData()`, except a `QBuffer`, whose data it reads directly.
- **Checked in:** Qt 6.12.1, `qtiffhandler.cpp` in `qtimageformats`.
- **Used by:** `ImageDecoding`'s `TiffFromIfdDevice`, which reports the full-size image's IFD as the first.

### A private header: `QAbstractFileEngineHandler`

- **Breaks as:** a compile error after a Qt update, or the theme's `themeicon:/` icons missing.
- **Relied on:** Qt's private Core headers (`QT += core-private`), which carry no compatibility promise.
- **Used by:** qtutils' `CThemeIconHandler`, which `Theme/Style.cpp` includes.

### A zero timer fires after the native event queue has drained

- **Breaks as:** the image viewer repaints or rescales once more, visibly, when it enters or leaves fullscreen.
- **Relied on:** a `QTimer` of 0 ms runs after the platform's pending resize messages, unlike a queued call. Qt
  documents the order between zero timers and other sources of events as unspecified.
- **Checked in:** Qt 6.12.1's `QTimer` documentation, for the missing promise. Where the order itself was established is
  not recorded.
- **Used by:** `ImageViewerWindow::toggleFullScreen`, to turn updates back on at the settled geometry.

### A stylesheet's `:hover` follows `WA_UnderMouse`, which the app may clear

- **Breaks as:** cosmetic: a widget stays drawn as hovered after a popup over it closes.
- **Relied on:** clearing `WA_UnderMouse` on a widget ends its `:hover`. Qt documents the attribute as set or cleared
  by the Qt kernel.
- **Checked in:** Qt 6.12.1. `QStyleOption::initFrom` sets `State_MouseOver` from `QWidget::underMouse()`, and the
  stylesheet style takes `:hover` from that state.
- **Used by:** `clearStuckHoverIfCursorLeft` (`Utils.h`).

### An open `QMenu` holds its mouse grab on its window handle

- **Breaks as:** on Windows, after Explorer's context menu is dismissed, a click outside Quickroom's own menu may not
  close it.
- **Relied on:** re-enabling the grab on the menu's `windowHandle()` gives the Qt menu back the mouse capture that
  Explorer's menu took.
- **Checked in:** Qt 6.12.1. A popup's mouse grab is `QWindow::setMouseGrabEnabled` on the popup's own window
  (`QWidgetPrivate::stealMouseGrab`).
- **Used by:** Quickroom's `ExplorerContextMenuItem`.

## FFmpeg

Within one major version FFmpeg promises API and ABI compatibility (`avutil.h`). The entries below are outside that
promise. Checked against the headers of FFmpeg 9.0.2 in `ffmpeg-headers`.

### Demuxer names are compared whole

- **Breaks as:** speed only, with no error: tiles and previews of one container type get slower, because
  `avformat_find_stream_info` runs for it again.
- **Relied on:** the names of the MP4/MOV, Matroska/WebM, ASF and AVI demuxers stay the exact strings in
  `HeaderSufficingDemuxers`. The header allows a change: "New names may be appended with a minor bump".
- **Used by:** `VideoDecoding`'s choice to skip the stream info.

### Decoders are listed in order of preference

- **Breaks as:** another decoder is picked for a codec, such as a platform wrapper (NVIDIA's CUVID) before FFmpeg's
  own: different speed, or failures.
- **Relied on:** `av_codec_iterate` returns FFmpeg's own decoders before the wrappers. Its header says only "Iterate
  over all registered codecs".
- **Used by:** `VideoDecoding`'s `decodersFor`.

### The decoder named "av1" is the only one that decodes solely through a hardware device

- **Breaks as:** another such decoder is tried as a software decoder and fails; an "av1" that gained software decoding
  would still be treated as hardware-only.
- **Relied on:** no flag marks FFmpeg's own AV1 decoder: it is recognized by its name.
- **Used by:** `VideoDecoding`'s `decodesInSoftware`.

### The rules by which `avformat_find_stream_info` sets a container's start and duration

- **Breaks as:** a file opened without the stream info gets another start or duration than with it, so tiles and
  previews show slightly different frames than before.
- **Relied on:** rules read from FFmpeg's source and repeated in our code: the start from the earliest packet times, an
  audio stream starting after the samples its demuxer skips, a subtitle or data stream counting only in some cases, the
  duration from the streams' spans.
- **Used by:** `OpenedVideo` in `VideoDecoding.cpp`, for the files that skip the stream info.

### The codec parser fills what the decoder route needs

- **Breaks as:** files are read a second time with the stream info, which is slower. If H.264's field order stayed
  unknown, interlaced H.264 would go to a hardware decoder, where DXVA2 crashed (see `VideoDecoding/` in
  [DARKROOM.md](DARKROOM.md)).
- **Relied on:** the parser gives H.264's field order, HEVC's pixel format and VP9's profile from the packets, and
  FFmpeg's H.264 decoder never sets the field order.
- **Used by:** `VideoDecoding`'s `fillRouteParameters`.

### Several decoders can share one hardware device

- **Breaks as:** crashes or corrupt frames when several videos decode at once.
- **Relied on:** concurrent decoders on one device context. The headers say nothing about threads; the evidence is
  6 concurrent decoders on one DXVA2 device, run without a failure on four GPUs.
- **Used by:** `VideoDecoding`'s `hardwareDevice`, one device per type for the process.

### Which error codes mean that a decoder cannot decode the stream

- **Breaks as:** speed only: a video no decoder can decode takes long to fail, because every packet is tried up to a limit.
- **Relied on:** a decoder that cannot decode a stream returns ENOSYS, PATCHWELCOME or ENOMEM, as observed: AV1 without
  a hardware device rejects every packet this way. Damage has other codes, and those packets are skipped.
- **Used by:** `FrameReader::rejectionEndsDecode`.

## LibRaw

The installed headers state none of these. LibRaw's API notes were not checked.

### The rendered buffer is linear, and the half-size rendering's dimensions are predictable

- **Breaks as:** wrong tones in every rendered raw; a preview and its final image laid out at different sizes. The
  hidden `[rawsamples]` test fails on a predicted size more than 2% off.
- **Relied on:** after `dcraw_process()`, `imgdata.image` holds linear pixels in sRGB primaries, before LibRaw's gamma;
  the half-size rendering merges color filter array blocks, rounding each side up.
- **Used by:** `LibRawDecoder`.

### The EXIF callback marks a tag's source in the tag's upper bits

- **Breaks as:** a raw's EXIF is lost or filed under the wrong directory, in the image info panel and in converted
  files. The hidden `[rawexif]` test covers it.
- **Relied on:** the numeric marks LibRaw's `exif_cb` adds for the TIFF IFD index and for makers' own structures.
- **Used by:** `RawExif`.

### Two values LibRaw sets while opening a raw

- **Breaks as:** every raw that is not a DNG renders far too dark or too bright; wrong colors in a DNG whose color
  matrix is a placeholder (Capture One 20).
- **Relied on:** `dng_levels.baseline_exposure` is exactly -999 for a raw without the DNG tag; `cam_xyz` is LibRaw's
  own matrix for the camera, chosen while the raw is opened.
- **Used by:** `LibRawDecoder`.

### The progress callback runs on the calling thread only

- **Breaks as:** a data race in the rendering progress, if LibRaw reported from its other OpenMP threads; a progress bar
  that jumps, if the iteration counts changed.
- **Relied on:** an OpenMP loop in LibRaw reports only from its master thread, which is the thread that called into
  LibRaw; a stage's iterations run from 0 to one less than the count announced.
- **Used by:** `LibRawDecoder`'s rendering progress.

### The option named for Kodak thumbnails stops LibRaw turning any preview upright

- **Breaks as:** the bitmap previews of some raws are turned twice.
- **Relied on:** without `LIBRAW_RAWOPTIONS_NO_ROTATE_FOR_KODAK_THUMBNAILS`, LibRaw turns some formats' previews
  upright, not only Kodak's, and leaves others as stored; with it, none.
- **Used by:** `LibRawDecoder`'s preview decoding, which turns every preview itself.

### The maker-note handler is called with the stream at the entry's value

- **Breaks as:** the Leica M (Typ 240, 246) and S2 get a smaller preview, or none.
- **Relied on:** LibRaw reports the entries of Leica's maker note to the handler set with `set_makernotes_handler`,
  with its data stream positioned at the entry's value, which gives the preview's offset.
- **Checked in:** LibRaw 0.22.2.
- **Used by:** `MakerNotePreviewCollector`.

## Desktop conventions

### The KDE and GNOME clipboard markers for a cut

- **Breaks as:** a cut pastes as a copy between Quickroom and the file manager, and tiles of cut files are not faded.
- **Relied on:** `application/x-kde-cutselection` and `x-special/gnome-copied-files`, formats that KDE's and GNOME's own
  file handling defines. A web search in December 2026 found no specification for either.
- **Potential, not verified:** the same search's summaries say that some versions of GNOME's file manager, Nautilus,
  used another format, `x-special/nautilus-clipboard`, and later went back. If so, a cut already pastes as a copy with
  those versions. Neither Nautilus's source nor its behavior was checked.
- **Used by:** Quickroom's `FileOperations`.

## Build and packaging tools

| Relied on | Breaks as | Where |
| --- | --- | --- |
| Qt Multimedia links libva | `create_appimage.sh` stops, saying that Qt Multimedia no longer links libva | the AppImages' libva fallback (see [build.md](build.md#packaging)) |
| linuxdeploy's Qt plugin, a continuous build, deploys the Wayland graphics integration plugins only for the module `waylandcompositor` | no error: no OpenGL on Wayland, so `QVideoWidget` renders in software | `create_appimage.sh` |
| macdeployqt exits 0 on failure and reports it only in `ERROR` lines | a bundle with nothing deployed is packaged; CI's start of the packaged app is the second check | `create_dmg.sh` |
| windeployqt leaves the Visual C++ runtime out with only a warning when `VCINSTALLDIR` is not set | the Windows installer is built without the runtime, which `installer.iss` skips when the file is missing | `CI.yml`, `installer.iss` |
| Homebrew's package registry serves the `arm64_sequoia` libomp bottle to the anonymous token Homebrew itself sends | the macOS CI job fails while installing libomp | `CI.yml` |
