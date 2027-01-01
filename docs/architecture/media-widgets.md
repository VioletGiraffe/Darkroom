# Media cards and thumbnails

[← Back to architecture index](../DARKROOM.md)

## MediaItemWidget

`MediaItemWidget` is the rich card attached to a materialized browser or staging row. It holds no item identity or
storage path. `MediaBrowserWidget` retains ids, paths and Catalog knowledge and supplies plain display state to the card:
preview inputs, label colors, tooltip, duration, Best state, and full-frame readiness. The governing split is
**browser computes, card draws**.

The card is a label-drop target. It receives a stable label-id payload and invokes a browser-owned handler that applies
the label to the effective card selection. Catalog mutation is queued until the drop event unwinds because the
resulting structural refresh may delete the receiving card.

Cards never originate source-file drags; the owning `MediaGrid` exports the current view selection. Keeping outgoing
drag at the view preserves native multi-selection behavior while the card remains responsible only for incoming label
drops. The grid also mirrors each row's selection onto its card as a `selected` dynamic property, which the central
stylesheet styles; cards hold no selection logic. Only the card is repolished on a change, so those rules style the
card itself, never its descendants.

Photo and video cards share a configured image height but have different fixed widths. Photos are square; a video's
strip spans the selected number of photo columns including grid gaps. This makes mixed media align on one column grid.
Each row therefore has a size hint specific to its media type; the grid cannot use uniform item sizes.

## ThumbnailWidget

`ThumbnailWidget` presents an image in a matte beneath media cards, standalone frame thumbnails and Quickroom's tiles,
with optional frame, info row, caption, duration and film-strip treatment. A source produces the image, so the widget is independent of
where the pixels come from. In the zoomable grids of the last two, the text rows below the image and their icon scale
with the tile width.

### Image sources

- The widget holds its source by value in `ThumbnailWidget::Source`, a variant of value types sharing the members listed
  in `ImageSource.h`.
- `renderNow` answers on the GUI thread when the image is cheap to produce there. Otherwise the widget waits out the
  load dwell and calls `renderAsync`, so cheap sources skip the dwell without the widget telling sources apart.
  A provisional answer is shown in place of "Loading..." while `renderAsync` runs.
- Asynchronous results arrive on the GUI thread through an `AsyncDelivery`. The returned `AsyncRequest` cancels on
  destruction or replacement, and pending stages skip their work once cancelled.
- A source states whether its image gets the matte's rounded corners.
- A result without an image carries an error, shown as "Failed to load" with the error in the tooltip, or has nothing to
  show ("No preview").
- A result carries the file's type: detected from the data for decoded images, given by the caller otherwise. An
  optional caller-supplied lookup maps it to an icon at the right end of the top text row, drawn at one of the icon's
  native sizes on whole device pixels: scaling would blur hand-tuned pixels.
- A result carries the full size of the image or video in the file when that is known: the rendered image often comes from a
  reduced decode or an embedded preview. A thumbnail's read finds the size without reading the file again.
- A video's result also carries the properties its read found. Quickroom's tiles show the duration; a Darkroom card shows the catalog's instead.
- The widget can add the file type, the full size and a video's properties to its owner's tooltip. A Darkroom card does so for a photo only:
  a video card's source is preview frames. The rest of a Darkroom card's tooltip comes from the catalog alone, so a source on a slow or
  disconnected drive does not hold up the window.
- `ImageFilesSource` tiles image files side by side. `IconSource` (Quickroom's cloud files) draws a file icon,
  synchronously and without rounded corners.
- `FolderSource` (Quickroom's folders) draws a folder: closed as its provisional image, then with thumbnails inside. It lists the
  folder on `IoThreadPool`, then renders each file through `ImageFilesSource` or `VideoFrameSource`.
- Every source that reads files does so within a `Core/FileReads` read, so that a file operation can reserve its paths:
  see [playback.md](playback.md). A source refused a file reports itself blocked, and the widget tries again every second.
- `VideoFrameSource` (Quickroom's videos) decodes one frame on `VideoDecoding`'s dispatcher (`DecodeDispatcher.h`): the read on
  `IoThreadPool`, the decode on a GPU thread or a CPU pool task, as the video's route allows. When no frame decodes, its
  result is the decoders' errors, or why FFmpeg's libraries are unusable.
  A cancelled request also stops a decode in progress, at its next step, packet read or packet decoded.
  - `VideoDecoding` picks its decoder from all of FFmpeg's for the codec: the one on each of the platform's decoding
    devices first (DXVA2 on Windows), then each that decodes in software, moving on when a decoder fails or a device
    refuses the stream.
    NVIDIA's CUVID wrappers in Qt's Linux FFmpeg are never picked: FFmpeg lists its own decoders first, and those
    take CUDA devices as well as VAAPI ones.
  - `VideoDecoding` scales the frame with swscale's `SWS_AREA`: visibly better than `SWS_BILINEAR` at the same cost,
    and `SWS_LANCZOS` is only slightly better for about 10% more per grab
    ([video-thumbnail-performance.md](../video-thumbnail-performance.md)).

### Sizing and rendering

Target image-area dimensions are maximum bounds. A loaded image that fits is painted one-to-one and centered; a live
resize may temporarily scale it. This makes incorrect layout calculations visible as clipping instead of silently
hiding them behind permanent resampling.

The image area is a configured canvas (cards) or follows the widget's size. A size or pixel-ratio change re-renders,
keeping the old image until the new one arrives.

A source with nothing to show is a valid final state: `ImageFilesSource` without paths answers `renderNow` with an empty
result and the widget paints a no-preview placeholder, so broken or preview-less items still have reachable cards.

Dynamic size hints return the loaded image's tight bounds. Browser and staging grids use fixed hints because row
geometry must be known before asynchronous loading and because photo/video widths differ. Layout-sized widgets use
fixed hints too: a hint following the image would resize the widget, which re-renders the image. Framing and the film
strip do not involve the source; the film strip only shrinks the requested box by its bands.

Thumbnail pixels are explicitly clipped to the rounded matte; stylesheet border radius alone cannot clip child
painting.

### Loading

Nothing renders at construction. Rendering is decided at paint time, so only shown widgets load. For asynchronous
sources, first paint starts a short dwell and loading proceeds only if the widget remains visible, preventing
off-screen materialization and fast scrolling from reading images that never need presentation. All widgets' dwells share
one coarse timer: a precise timer per widget exceeds Windows' multimedia timer limit.

For video cards, preview-directory enumeration and fallback to the full frame folder occur before asynchronous image
loading and currently run on the GUI thread. Lazy card materialization bounds this work to nearby rows, but slow or
unavailable storage can still delay card creation; investigations must not assume the complete thumbnail path is
background-only.

`ImageFilesSource` loads in two stages:

1. File reads go through `Core::IoThreadPool`, which routes fast storage to 6 parallel workers, whatever the core
   count, and slow, external, network, or unknown storage to a shared serial worker. On fast storage a card's files are
   read in parallel.
   On an HDD, threaded and queued reads measured no faster than the serial worker with cold metadata, and at most 12%
   faster with warm metadata: [image-read-performance.md](../image-read-performance.md).
   Raw previews and video grabs gain from 3 threads on a 3.5" desktop HDD (1.8x and 1.5-2.5x), much less on a 2.5"
   laptop HDD (1.2x and none). HDD reads stay serial by decision: the drive's wear matters more than the time saved, more threads thrash harder when other apps use the
   drive too, and users who care about speed keep their files on SSDs.
2. CPU decoding runs on `cpuThreadPool()`, a card's frames in parallel.

`ImageDecoding::decodeForBox` decodes a JPEG DCT-reduced to the smallest scale still covering the tile when that scale is
1/2 or below, where a reduced decode saves time; anything else decodes whole. `makeThumbnail` then scales to the tile through
`resizeForDisplay` (nearest neighbor from 3x logical magnification, else Lanczos3 downscaling and Catmull-Rom enlarging), its slices also on `cpuThreadPool()`.
Orientation metadata is applied after the resize, at thumbnail size.

With `PROFILING_ENABLED` defined, each batch of overlapping loads logs its wall time and the read and decode totals:
the time to fill a screenful of thumbnails.

Cards are initially parentless, so their real screen and device-pixel ratio may not yet be known. Deciding at paint
time renders for the ratio of the screen the widget is shown on.

### Dragging standalone frames

A source-file URL drag is opt-in through `setDragFilePath`: the compare window's panes offer one. Cards in a `MediaGrid`
do not: the grid drags its selection. `ThumbnailWidget` delegates gesture recognition to `DragGestureHelper`.

## Drag helpers

`DragGestureHelper` starts a drag after the platform movement threshold and asks a caller-supplied factory for MIME
data; a null result vetoes the drag.

`ListRowDragFilter` provides the equivalent complete gesture for `QListWidget` rows. LabelSidebar and
ImportDialog use it to produce label-id payloads rather than implementing separate drag state machines.

## Preview sizing

Ctrl+wheel anywhere over a `MediaGrid` passes zoom steps to its owner's handler; a plain wheel scrolls. Each step
goes to the next of a fixed list of sizes (`MediaGrid::zoomedSize`), so zooming out and in again passes the same sizes.
Each owner bounds and persists its setting, then debounces card reconstruction:

- The main browser and FrameViewerWindow preserve rows and recreate attached cards.
- ImportDialog rebuilds staged cards while preserving pending state.

Every owner resizes its items through `MediaGrid::reflowKeepingPosition`, which keeps the view in place as a width change
does: the first selected item in view stays at its viewport offset, else the first item in view.

These small owner-specific persistence/debounce paths remain intentionally separate; see the
[backlog](../darkroom-backlog.md).
