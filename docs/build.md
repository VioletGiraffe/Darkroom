# Build, tests, CI, and release

[← Back to architecture index](DARKROOM.md)

Toolchain minimums (Qt 6.8, macOS 15.0) and their reasons are stated at the top of [DARKROOM.md](DARKROOM.md).

## Two qmake roots

| Project | Builds | Purpose |
|---|---|---|
| `Darkroom.pro` | Darkroom, Quickroom, the `Shared` library they both link, and all seven submodule libraries | the product |
| `Tests.pro` | `cpputils`, `qtutils`, `Shared`, `image-metadata`, `image-processing`, `thin_io`, `fileoperations`, `tests/`, and the [media benchmark](#media-benchmark) | the test binary builds and runs on its own, including when the apps' own code does not compile |

Every qmake and msbuild invocation names its project: `qmake -tp vc -r Tests.pro`, `msbuild Darkroom.sln /t:Darkroom`.
On Unix both roots generate the same top-level `Makefile`, so generating one overwrites the other; each script below
re-runs qmake for its own project. `global.pri` holds the compiler settings every project includes. The
[JPEG transcoder](#jpeg-transcoder) and [LibRaw info](#raw-inspection) tools are projects of their own, outside both roots.

## Scripts

CI and local builds run the same scripts in `scripts/`; the `.bat` files start their `.ps1` counterparts.

| Script | Does |
|---|---|
| `build.bat` / `build.sh` | qmake and build of `Darkroom.pro`; runs nothing |
| `run_tests.bat` / `run_tests.sh` | qmake and build of `Tests.pro`, then `DarkroomTests`; the media benchmark is built, never run |

Both build the release configuration by default. The `.sh` scripts take their options as keywords, in the order listed:

| Option | Windows | macOS, Linux |
|---|---|---|
| `build`: one app only, both when omitted | `darkroom` or `quickroom` | `darkroom` or `quickroom` |
| `build`: the whole project from scratch | `-Rebuild` | `rebuild` |
| Debug configuration | `-Configuration debug` | `debug` |
| `run_tests`: build without running, run without building | `-BuildOnly`, `-NoBuild` | `build`, `nobuild` |
| `run_tests`: arguments for `DarkroomTests`, e.g. a Catch2 test spec | the remaining arguments | the remaining arguments |
| The toolset qmake writes into the projects, not older than the vcpkg triplet's | `-PlatformToolset v145` | |
| `run_tests`: qmake `CONFIG` names for this build, such as the media benchmark's `prefer_nvidia_gpu` | `-QmakeConfig name` | |

- Run one build script at a time, those in `tools/` included: each first runs `vcpkg install`, which fails when another one
  holds its lock.
- The Qt kit comes from `QT_ROOT_DIR`, else from a git-ignored `scripts/local-env.ps1` or `local-env.sh` that sets it;
  the `.sh` scripts also fall back to a `qmake6` or `qmake` on `PATH`.
- A Qt installed under `/usr`, a distribution's, runs on the distribution's FFmpeg, so `Shared` and the media benchmark
  compile against that FFmpeg's headers (`ffmpeg-headers.pri`): install `libavcodec-dev libavformat-dev libavutil-dev
  libswresample-dev libswscale-dev`. Any other Qt bundles its own FFmpeg, which the `ffmpeg-headers` submodule matches.
- Linux builds need libva's headers, `libva-dev`: `VideoDecoding` includes FFmpeg's VA-API header. Darkroom does not link libva.
- On Windows the scripts set up the MSVC environment through vswhere when `cl` is not on `PATH` (`msvc-environment.ps1`).
  CI runs that setup as a step of its own, for the steps that start no script: `windeployqt` and `dumpbin`.
- Exit codes: 1 for a build or test failure, 2 for an incomplete environment.

## vcpkg libraries

`vcpkg.json` lists the third-party libraries, LibRaw, Little CMS and libjpeg-turbo, at exact versions in its `overrides`; its
`builtin-baseline` pins their dependencies. Every platform links them statically.

- The scripts run `vcpkg install` into `vcpkg_installed/` before qmake. vcpkg comes from `VCPKG_ROOT`, else from `PATH`.
  A build started from an IDE needs that install done first.
- `vcpkg.pri` gives `Shared` the include path and the apps the libraries, debug or release by configuration. It selects
  the same triplet as the scripts.
- `vcpkg-triplets/` overrides the built-in triplets:
  - Windows builds with the v145 toolset; the apps must not use an older one.
  - macOS is Apple Silicon only and targets 15.0, as `global.pri` does.
  - x64 Linux fails rather than build libjpeg-turbo without SIMD, which needs `nasm` installed.
- LibRaw is built with OpenMP. On macOS the runtime is Homebrew's `libomp`, linked statically.
  - CI unpacks its `arm64_sequoia` bottle, the oldest Homebrew has, which targets macOS 15.
  - `brew install libomp` installs the build for the Mac's own macOS: on a newer macOS the linker warns, and the apps
    may not start on 15.
- Updating a library changes its override; a version newer than the baseline's also needs the baseline moved to a vcpkg
  commit that has it, which the local vcpkg checkout must contain.

## Shared library and tests

- `Shared/` builds a static library both apps and the tests link.
- qmake does not pass a static library's `LIBS` on: a library `Shared` starts using must be added to both apps' `LIBS`
  and to their `depends` in `Darkroom.pro`.
- Every static library a project links is in its `PRE_TARGETDEPS` on Unix, so make relinks when the library changes.
- Both apps link the `file-operations` libraries through that submodule's `libraries/fileoperationsui.pri`, which
  adds their dependencies and include paths.

`tests/tests.pro` compiles in the app sources under test, the model half of Darkroom's `Core/` (`Catalog`,
`CatalogIntegrity`, `Library`, `MetadataStore`) and Quickroom's `BatchConvertPlan` and `ConvertedOriginals`, and links `Shared` for the rest.
Only `build` compiles the other app sources: a passing test run says nothing about them.

**The link trap:** the tests link only the `Shared` objects they reference. One of those, or a compiled-in source,
gaining a dependency on a library the tests do not link breaks the tests' link while the apps still build. CI builds tests before the apps,
so the failure appears on every OS and looks unrelated to the change. The fix is `tests.pro`'s `LIBS` plus `Tests.pro`'s
`depends` (without the latter the library is never built first). `Utils.cpp` is the usual entry point: its
error-reporting functions are why the tests link widgets and qtutils at all. Code moves out of a `Shared` file only when it
forms a unit of its own, as `MediaFiles` does; avoiding a library alone is not a reason.

`tests/tests.pro` also compiles in the `image-metadata` submodule's tests, with its sample JPEGs as a resource; the
submodule's own `scripts/run_tests` builds and runs the same tests standalone.

`VideoDecodingTests` decode the videos in `tests/data/video/` in place, through Qt Multimedia's FFmpeg libraries, so
the tests need Qt Multimedia installed. Each frame's gray gives its index; `make_video_fixtures.ps1` beside them
regenerates them and describes each.

The tests run on Qt's `offscreen` platform unless `QT_QPA_PLATFORM` is set, so widgets under test show no windows.

Test sources are listed explicitly in `tests/tests.pro`; a new test file must be registered there. Tests protect
silent breakage: persisted-format compatibility, identity invariants, catalog mutations, case-sensitive filesystem
behavior, and catalog-integrity verdicts.

Hidden tests run only when named, e.g. `run_tests.bat "[rawsamples]"`:
- `[rawsamples]` decodes every camera raw at the top level of the folder named by `DARKROOM_RAW_SAMPLES`, in each raw
  rendering. A raw fails when it does not decode, when its progress reports go backwards, when abandoning its rendering
  halfway still yields an image, when its predicted rendering size is more than 2% off, or when a box gets a preview
  that is neither the largest nor at least 3/2 of its fit into the box, or one padded with bars although a smaller one
  than the largest without them suits the box. The folder must hold a raw with several JPEG previews. It logs each
  rendering's size, read and decode times, and progress against time, the data for tuning LibRaw's stage weights. Keep
  raws LibRaw cannot render out of that top level.
- `[tonecurvedata]` writes, for the same raws, the data `scripts/fit_tone_curve.py` fits LibRaw renderings' tone curve
  to: each raw's half-size rendering before the curve, its embedded JPEG preview, and the exposures the decoder applies.
  It writes into the folder named by `DARKROOM_TONE_CURVE_DATA`. The script's header describes the whole procedure.
- `[rawexif]` reads the EXIF of the same raws through LibRaw, logging each directory's entry count, and the lens, lens
  specification, serial numbers and ICC profile size `readRawMetadata` finds. A raw fails without a Make or a
  DateTimeOriginal, with a MakerNote read, when `readRawMetadata` reads other tags from the file than LibRaw does from
  memory, or when the EXIF written for a JPEG of it does not read back as its tags fitted to that JPEG.

## Image read benchmark

`scripts/image_read_benchmark.py` times reading image files cold: one screenful under the I/O strategies a loader can
use on slow storage, and read throughput by thread count. Windows only; `--help` lists the options. The results and the
method's validation: [image-read-performance.md](image-read-performance.md).

- `generate <root>` writes two folders of the same synthetic files, random bytes of 250-500 KiB named `*.jpg`:
  `name-order` is written in name order, as an import lays it out; `shuffled` in random order. A screenful is
  consecutive names: contiguous on disk in the first, scattered in the second.
- Variants: serial buffered reads (the loader's current path), the same sorted by first cluster, 4 threads buffered and
  unbuffered, unbuffered overlapped reads 4 and 8 in flight.
- `scripts/image_read_benchmark.ps1` owns the fixed VHDX the samples run on and needs an elevated prompt; start it
  through `powershell -ExecutionPolicy Bypass -File`. `-Setup` creates it and generates the files; `-Samples N -Out <csv>`
  takes N rounds, each timing every variant on both layouts in a shuffled order.
- A sample remounts the volume, which discards its file and metadata caches, lists the folder untimed, then reads a
  batch no earlier sample of the run read. With `--warm-metadata` it first opens every file of the batch untimed: cold
  data behind warm metadata.
- The drive's own cache survives a remount: each run first reads a filler file, which must exceed twice that cache.
- Confirm cold numbers are cold before trusting them: `buffered` on `shuffled` must take HDD time, over 10 ms per file,
  and the disk's read bytes must about equal the batch's. More bytes means another reader, such as a malware scanner.
- `threads <folder>` sweeps thread counts on the drive holding the folder, without a VHDX or elevation. Each trial
  writes fresh files unbuffered, so their data is cold and their metadata warm, then reads them unbuffered and buffered.
  `--cpus` confines the process to some logical CPUs.

## Media benchmark

`tests/media-benchmark` (`media_benchmark`) times the apps' image and video paths, one mode each. By default it times
making one thumbnail per video three ways: Qt Multimedia (a `QMediaPlayer` into a `QVideoSink`), Qt's own FFmpeg
libraries called in-process through `Shared`'s `VideoDecoding`, and the system thumbnailer through qtutils' `systemThumbnail`.
`--help` lists the options; run the release build, its stderr redirected: Qt's bundled FFmpeg writes its own messages there.
On Windows, `VideoDecoding`'s log lines (the hardware device, refusals) reach a redirected stderr only with
`QT_FORCE_STDERR_LOGGING=1`: Qt's default handler sends them to the debugger otherwise.
Without a display (Linux over ssh) it needs `QT_QPA_PLATFORM=offscreen`. That screen is 800x800, which caps the
`--oscillation` frames: `QT_QPA_PLATFORM=offscreen:configfile=<file>` sets its size, from a JSON file such as
`{"screens": [{"name": "s", "x": 0, "y": 0, "width": 1920, "height": 1080, "dpr": 1.0}]}`.
Every mode names a file by its file name. When an earlier file has the same name, the file's index in the list of files
goes in front of its name, in the saved files and in the tables.

- `media_benchmark <videos and folders> --out <folder>`. Before anything is timed, `VideoDecoding` reads each file's headers:
  codec, display size, duration and the traits below.
- Methods: `libav` (software decoding), `libav-hw` (hardware first, as the frame cache decodes; the device is created once
  per process) and `system` by default; `qt` only when `--methods` names it, with `--positions first`. Qt's FFmpeg has
  no software AV1 decoder: only `libav-hw` and `libav-staged` decode AV1.
  Qt chooses hardware decoding once per process: `--qt-software` makes a run that decodes in software only, its method
  named `qt-sw`.
- `libav-staged`, only when `--methods` names it, decodes as the tiles and previews do, on `VideoDecoding`'s dispatcher
  (`DecodeDispatcher.h`): each video's packets read on `IoThreadPool`, then decoded on GPU threads (hardware) or CPU pool
  tasks (software), as the video's route allows. `results.csv` adds each grab's read, wait and decode times and its route,
  and has its decoder in every pass, where the other methods have it only in the warm-up pass. With `--threads N`, a pass
  dispatches the group's grabs at once, decoded on `--hw-slots` (default 2) GPU threads and N minus those CPU tasks;
  without it, one grab at a time on the dispatcher's own decoders.
- `--hw-device type[:device]` makes hardware decoding use that FFmpeg device type alone, such as `d3d11va`, which the apps
  do not use, optionally on a given adapter (`d3d11va:1`): `libav-hw` and `libav-staged`, and with `--oscillation` also `libav`'s AV1, which
  has no software decoder. The device is created before anything runs: a type no decoder takes, or a device that cannot
  be created, fails the run. The summary's conditions name the device.
  - DXVA2 reaches only the adapters Direct3D 9 lists, which on an NVIDIA Optimus laptop leaves out the discrete GPU.
    `run_tests.ps1 -QmakeConfig prefer_nvidia_gpu` builds the benchmark exporting `NvOptimusEnablement`, so that its
    Direct3D devices, DXVA2's included, are created on the NVIDIA GPU. A build without it restores the default.
- Positions: the keyframe at or before 10% of the duration, the one frame a seek lands on and the frame the tiles show,
  by default; `first` names the first frame, the tiles' fallback. libav reads
  the duration inside the timed grab, as an app would. Qt times the first frame only: `QMediaPlayer` cannot stop
  at a keyframe, it always decodes forward to the exact frame. The system thumbnailer picks its own frame.
  `--positions preview` times the frames of Darkroom's video preview instead, placed and sized as `VideoPreviews` does:
  4 exact frames from 10% to 90% of the duration, fitted to 360 px high, from one open of the file; libav methods
  only. The duration read and the JPEG encoding stay out of the time.
- A timed grab ends with the frame as a `QImage`: libav's already scaled to `--size`, Qt's at the video's size, the
  thumbnailer's at its cache's size.
- A warm-up pass runs every grab once, which brings the bytes the timed passes read into the file cache: each grab reads
  the same ones every time. It saves each image under `images/`, and each Qt decoder log and `libav` or `libav-hw` decoder
  name under `logs/`. Its first grab per method, the Qt player's creation and the loading of Qt's FFmpeg libraries are reported on
  their own. A first grab includes the startup, and reads from the disk unless the probe or an earlier grab cached its
  bytes. The first hardware grab, `libav-hw`'s or `libav-staged`'s (in its read time), includes creating the device, except under
  `--hw-device`. The probe has already run Qt's FFmpeg on every file, so the first libav grab does not include loading
  its demuxer and decoder code.
- Each timed pass runs every grab once, in a new random order, except those that failed in the warm-up pass: a failing
  grab can take the whole `--timeout`. `results.csv` holds every grab, `summary.txt` the medians
  per method and position, by codec and by trait: a resolution class, and the rotated, over 8-bit, interlaced and
  moov-at-end files. A grab that runs alone also records the process's CPU time, all threads, the decoder's and the
  graphics driver's included. On Windows it comes from the process's cycle count: `GetProcessTimes` charges whole clock
  ticks to whichever thread runs at each tick, and charged a 1.5 s DXVA2 decode 0 ms.
- `--threads N` (the libav methods only) runs each timed pass one method and position at a time, its videos grabbed by
  N threads at once, and adds each group's grabs per second and CPU time to the summary. `--threads 1` is the baseline to
  compare.
- `--cold` (Windows elevated, and Linux) times reads from the disk instead. Per method and position, the first video of
  each codec and file type is grabbed untimed, to load the method's code. Then the drive's cache is evicted, the file
  cache is purged, and each video is grabbed once, in the order given, a folder's in name order. Windows purges the whole system's file cache (its working set trimmed, modified
  pages written, the standby list emptied). Linux needs no root: it writes modified pages out, then drops only the
  videos' cached pages (`posix_fadvise`); their metadata stays cached. No
  warm-up pass, images or logs; a grab that fails in pass 1 is not run again.
- `--evict <file>`, required with `--cold`: every purge first reads 150 MiB of this file past the file cache, in 1 MiB
  chunks at random offsets, to evict a hard drive's own read cache, which no purge reaches. On the 8500T's 2.5" drive,
  copies of one video grabbed in turn came out at nearly warm speed after a purge alone; after one sequential 150 MiB
  read, their first frames still did. The file must be on the measured files' drive and none of them.
  `scripts/thumbnail_cold_benchmark.ps1 -Folder <folder> -OutFolder <folder> -EvictFile <file>` runs it on the release
  build, both libav methods unless `-Methods` says otherwise.
- `--remount <argument>` with `--cold`, one per argument of a command, the program first: every purge runs that command
  instead, after the `--evict` read. Emptying the whole file cache also drops the system's own files; on the 8500T, where
  the files share the system's drive, single reads stalled for 4-21 s, suspected but unconfirmed to be the system reading
  its files back. `scripts/cold_volume.ps1` keeps the files on a fixed-size VHDX volume instead: `-Setup <folders>`
  creates it and copies the folders, `-Remount` detaches it and attaches it again read-only, at the same drive letter,
  which discards that volume's cache alone. Pass `thumbnail_cold_benchmark.ps1 -VhdxPath <file>` to use it. Confirm a
  cold read is cold: the first grab of a file after a remount must take longer than the same grab again warm.

Before trusting the numbers:
- The numbers hold for the Qt the benchmark was built with. A system Qt runs on the distribution's FFmpeg, not the one
  Qt's own builds bundle and the packages ship: build against a Qt kit to measure what users get. The warm-up rows'
  `decoder` column shows the decoder that ran; hardware decoding falls back to software silently.
- The system thumbnailer extracts without storing, but a thumbnail Explorer cached earlier would be returned from the
  cache: such files are left out of its method and listed in the summary.
- Look at `images/`: which frame each method picked, and the frames the summary flags as black or off the display aspect.

Results on the 12600KF and the Pi 4: [video-thumbnail-performance.md](video-thumbnail-performance.md).

### Image thumbnails

`media_benchmark --images <files and folders> --out <folder>` times a single-file tile as `ImageFilesSource` makes
it, with the same `Shared` calls: `readEncodedImageForBox` (a camera raw's or a TIFF's embedded preview only),
`decodeForBox`, `makeThumbnail` at a device pixel ratio of 1.
- A probe pass reads and decodes every file untimed, recording its kind (JPEG, raw preview, raw without a preview,
  TIFF preview, other), encoded size and bits per pixel. Files that do not decode are skipped and listed: among them
  images Qt decodes to over 256 MB, its default limit, which the apps raise at startup. With `--threads` or
  `--decode-threads` it does not decode JPEGs, camera raws and TIFF previews, so their source size and bits per pixel
  stay unknown.
- Each timed pass makes every thumbnail once, in a new random order. `makeThumbnail`'s steps (resize, sRGB conversion,
  orientation) are timed again one by one on copies; its own time is the one in the total.
- Bytes read per file come from the process's I/O counters: what the read calls returned, and on Linux also what the
  device delivered, read-ahead included.
- `--whole` decodes every file whole, with `decode`, for comparison with the DCT-reduced decodes.
- `--save-thumbnails` saves each file's thumbnail from the first timed pass as `thumbnails/<file name>.png` in the out
  folder. They are written after the last timed pass, so neither the clock nor a cold pass's reads see the writes.
- `--cold`, `--evict` and `--remount` as for videos: per pass, the first file of each kind and file type is made untimed, the drive's
  cache evicted and the file cache purged, then every file is made in the order given. `thumbnail_cold_benchmark.ps1 -Images` runs it on Windows.
- `--threads N` times the read only, from N threads, and adds the read throughput; it does not combine with `--whole`.
  Quickroom reads with 6 threads from an internal drive without a seek penalty (an SD card included), with 1 from the others.
- `--decode-threads N` reads every file into memory first, then times the decode only, from N threads, and adds the
  files and megapixels decoded per second: the CPU's decoding capacity, at the DCT scale `decodeForBox` picks for `--size`, or whole with `--whole`.
- `--unpinned` skips pinning to a hybrid CPU's performance cores, to measure the whole CPU.
- The thumbnails run one at a time, each resize with the whole CPU pool: a tile's latency, not the app's throughput
  while many tiles decode at once.

Results: [image-thumbnail-performance.md](image-thumbnail-performance.md).

### Viewer JPEG preview

`media_benchmark --viewer-preview <files and folders> --out <folder>` times the image viewer's DCT-reduced JPEG
preview against the full decode it stands in for, with `StagedImageLoad`'s calls and scale.
- A probe pass reads every file and decodes it whole and at 1/8, untimed. Files the viewer gives no preview are skipped and listed.
  The viewer's threshold on the predicted decode time is not applied: every other file is timed.
- Per pass, each file is read, then decoded three ways in a new random order: whole alone, at 1/8 alone, and both
  started together on two threads, as the viewer runs them. Each decode includes turning the image upright.
- `--cold` (with `--evict`) evicts the drive's cache and purges each file's cached pages before its read (Windows, elevated: the whole file cache),
  or with `--remount` remounts the files' volume; without it the read is from the file cache.

### Raw renders

`media_benchmark --raw-render <files and folders> --out <folder>` times camera raw renders at half and full size, each two ways.
Results: [image-decode-performance.md](image-decode-performance.md#camera-raw-libraw-renders).
- Each file is read into memory untimed, then all its passes run in a row before the next file is read; one raw is in
  memory at a time. Per pass, the four renders run in a new random order.
- LibRaw: `decodeRaw`'s LibRaw stages with its parameters (`openRawForRendering`): `unpack`, `dcraw_process` and the
  copy into 8-bit codes. The parse in `open_buffer` is untimed. `unpack` is also reported alone.
- viewer: `decode` as the viewer's final stage runs it, then turned upright. That adds the parse, the exposure matching, the
  tone curve and the conversion to RGB32. The embedded preview is decoded beforehand with `decodeRawPreview` and no box;
  the viewer's preview task passes the view's box, which can pick a larger decode.
- Pinned, LibRaw's OpenMP threads are set to the pinned processors' count; MSVC's runtime otherwise starts one per logical
  processor, whatever the affinity. With `--unpinned` the runtime's default applies, as in the apps. The summary's
  conditions name the count.

### Oscillation cache

`media_benchmark --oscillation <videos and folders> --out <folder>` times preparing oscillating playback's frame cache,
the way the video player prepares it.
- Per video: an interval of `--seconds` (5 by default) from 10% of the duration, earlier when it would run past the end,
  or the whole video when it is shorter.
  The request's frame size and rate come from `makeOscillationRequest`, given the display size and frame rate that
  `VideoDecoding` reads, and the primary screen's size in physical pixels. The player passes its own video sink's size,
  Qt's metadata frame rate and its window's screen instead.
- `libav` and `libav-hw` run `prepareOscillationCache`, decoding in software first or hardware first, the JPEGs at `--quality`
  (the player's by default), with optimized Huffman tables under `--optimize`. Each is timed from the call to the last frame encoded.
- `--methods` picks either; both by default.
- A warm-up pass, which also brings what is read into the file cache, precedes the timed passes. Each pass runs every
  video and method once, in a new random order.
- `--quality-sweep 80,85` adds a pass after the timed ones: every video's frames decoded in software first, each encoded at
  each quality without and with optimized Huffman tables, for the size and one frame's encode time on one thread.
- `--save-frames` saves each video's middle frame per method (warm-up pass) and per swept quality as PNG under
  `frames/<file name>/`, converted to RGB by `QVideoFrame` with the cache's matrix and range, as the player shows them.

`media_benchmark --oscillation-decode <videos and folders> --out <folder>` times decoding one cached frame for display, at
the video's display size, on one thread.
- The frame is the busiest of up to 300 frames spread over the video: the largest JPEG, encoded as the cache encodes it. It is
  saved as `<file name>.jpg`.
- It is decoded to RGB with `ImageDecoding::decode`, and to Y'CbCr planes with `decodeYuv420Jpeg` at every DCT scale from
  8/8 to 1/8 of each side. `OscillatingPlayback` decodes each frame it shows to planes.

Results: [oscillation-cache-performance.md](oscillation-cache-performance.md); software against hardware decoding per CPU + GPU:
[video-frame-extraction-performance.md](video-frame-extraction-performance.md).

`media_benchmark --stream-info <videos and folders> --out <folder>` times the two steps of `VideoDecoding`'s file opening
apart: `avformat_open_input`, which reads the container's header, and `avformat_find_stream_info`, which reads and decodes
packets for what the header leaves out.
- An untimed pass, which also brings what is read into the file cache, compares the values `VideoDecoding` reads before and
  after `avformat_find_stream_info`. A file where none changed could skip that step.
- Each timed pass opens every file once, in a new random order.
- `--stream-info-limits analyze_ms=200,fps_frames=0,probe_bytes=1000000` (any of them) also times `avformat_find_stream_info`
  with `AVFormatContext`'s `max_analyze_duration`, `fps_probe_size` and `probesize` set, each file with and without the limits
  in a random order. Per file, the untimed pass lists the values that differ from the call without limits. The summary ends
  with the count of files that match: a check of the limits on any folder, with `--passes 1` for speed.
- `StreamInfo.cpp` calls `LibavLibraries` directly, the only code outside `VideoDecoding` that does.

Results: [video-thumbnail-performance.md](video-thumbnail-performance.md).

`media_benchmark --check-tiles <videos and folders>` is a check, not timed: it grabs every video as Quickroom's tiles
do, through `VideoFrameSource::decodeTileFrame`, and lists only what goes wrong.
- Folders are searched recursively for the files Quickroom lists as videos, skipping the files Quickroom hides or shows
  without a frame: hidden files and cloud files whose contents are not local. Linked folders are not entered.
- Listed on the console, and with `--out <folder>` in its `failures.txt` too: videos with no frame, with the decoders
  tried and their errors; videos showing their first frame because they give no duration; folders that could not be
  listed. A fallback from the GPU to software is not listed.
- It prints the number of videos found once the folders are listed. In a console, a progress line shows the folder
  being listed, then "Checking file i/N" with the file's name.
- The exit code is a failure when a video has no frame or a folder could not be listed.

## JPEG transcoder

`tools/jpeg-transcode` (`jpeg_transcode`) makes the image test corpus's lossless JPEG variants: the DCT coefficients and
every APPn/COM segment are copied, only the entropy coding changes. Of the data after the end of image, the images an MPF
segment lists are copied, with its offsets rewritten. Each copy is decoded again and compared with the source's
coefficients before anything is written; a mismatch writes no file. Build it with `tools\jpeg-transcode\build.bat` on
Windows, `tools/jpeg-transcode/build.sh` elsewhere; it links vcpkg's libjpeg-turbo.

- `--baseline`: sequential Huffman coding, optimized tables.
- `--drop-restart`: restart markers dropped, the source's Huffman tables kept, so the copy isolates the markers' cost.
- `--arithmetic`: arithmetic coding; a progressive source stays progressive.

## Raw inspection

Two tools print what a camera raw holds:

- `tools/libraw-info` (`libraw_info`) prints what LibRaw reads from each raw given:
  - identification and decoder;
  - sizes and the color filter pattern;
  - the levels after `unpack()`;
  - every preview LibRaw lists, each unpacked to show its real format and, for a JPEG, its size;
  - a maker note's preview that LibRaw parses but does not list, which Darkroom also uses (`MakerNotePreview.h`).

  It marks the preview Darkroom's viewer shows and prints the size of Darkroom's half-size rendering. Build it like the
  transcoder: `tools\libraw-info\build.bat` or `tools/libraw-info/build.sh`. It links vcpkg's LibRaw.
- `scripts/tiff_tags.py` prints the TIFF tag structure of TIFF-based raws (DNG, NEF, ARW, CR2, PEF, 3FR, ORF, RW2). It
  reads the file directly, without LibRaw, and covers every IFD, SubIFD, EXIF and GPS IFD. It does not follow maker
  notes, so it misses previews stored inside one.

## CI

`.github/workflows/CI.yml` runs on every push (except to `gh-pages`) and pull request, on Windows (MSVC), Ubuntu 24.04
x64 and arm64 (GCC 14), and macOS (clang), each against Qt 6.12. Windows gets Qt from the trimmed kit released by
`VioletGiraffe/qt-for-win`, pinned by release tag; macOS and Linux install it with `install-qt-action`.
Per OS, in order:

1. Set up vcpkg at `vcpkg.json`'s baseline. Its built packages are cached across runs.
2. Build and run the tests: `run_tests`.
3. Build both apps, even when the tests failed: `build`. Windows pins the v145 toolset. The libraries the tests step
   built are reused: both roots build into the same directories.
4. Package whenever the apps built, so packaging is checked even when the tests failed: `windeployqt` into
   `dist/` and Inno Setup on Windows; `scripts/create_dmg.sh` on macOS; `scripts/create_appimage.sh` on Linux.
   The packages are uploaded as workflow artifacts only when every step passed.
5. Start each packaged app with `--test-run`, without the Qt install's library and plugin paths, which would hide
   what the deployment left out. On Linux it runs under `xvfb-run`, then again with the system's libva removed.
6. Record metrics: LOC per project and executable sizes (per PE section on Windows) go to the `gh-pages` branch under
   `dev/metrics` through github-action-benchmark, which regenerates the chart there.

`cleanup.yml` is a manual run that deletes old workflow runs.

## Packaging

Both apps share one version, `VERSION` in `version.pri`; the packages below take it from there.

- **Windows:** `installer.iss` installs the exes from `dist/`, the VC++ redistributable, and the file-type icons
  from `Quickroom/res/filetypes/`. Darkroom and Quickroom are components, at least one required; the shared runtime is
  always installed, and a component unticked on reinstall has its files and registry entries removed. The installer's
  version is read from the built `Darkroom.exe`.
  `AppId` is fixed: changing it makes an upgrade install beside the old copy. The `[Registry]` section
  registers Quickroom as an eligible handler per supported type under a distinct ProgID each, so every type keeps its
  own icon; Windows forbids claiming the default handler programmatically, so the finish page offers an opt-in
  checkbox that opens Settings for the user to choose. It also adds "Browse with Quickroom" to the context menu of
  folders, folder backgrounds and drives.
- **macOS:** `scripts/create_dmg.sh <Qt dir>` runs `macdeployqt` on both already-built release bundles and packages
  them into one `Darkroom.dmg`. It treats macdeployqt's `ERROR` output as failure, since the tool exits 0 regardless.
  It thins each bundle's universal Qt binaries to its executable's architecture, then re-signs the bundle ad-hoc.
- **Linux:** `scripts/create_appimage.sh <Qt dir>` runs linuxdeploy and its Qt plugin (continuous builds, downloaded
  into `build/`) on each release binary with its `res/*.desktop` file, deploying the xcb and Wayland platform plugins.
  Of Qt Multimedia's backends, the AppImages carry only FFmpeg, Qt's default, along with Qt Quick, which that plugin links on Linux.
  It produces `Darkroom-<arch>.AppImage` and `Quickroom-<arch>.AppImage`, `<arch>` being `x86_64` or `arm64`.
  The AppImages use the system's glibc and libstdc++, so they run only where both are at least as new as the build
  machine's: CI pins Ubuntu 24.04. Qt Multimedia links libva, which loads the GPU drivers from a location that varies
  by distro, so the AppImages use the system's libva. On a system without it, an AppRun hook
  (`scripts/appimage-libva-hook.sh`) falls back to the build machine's copy, which finds drivers only at the build
  distro's location.
- **Linux desktop entry:** run from its AppImage, each app offers once to add itself to the applications menu, and its
  Help menu installs or uninstalls the entry (qtutils `appimage/appimagedesktopentry.h`). Every start rewrites an installed entry
  that no longer matches the AppImage, which also undoes manual edits. The entry's file ID is the app name in lowercase,
  set by `Application`: `res/<id>.desktop` must be named after it.
- **AppStream metadata**, for software catalogs: each AppImage holds its app's `res/*.metainfo.xml`, named after the application id
  inside. `create_appimage.sh` fills in its `<release>` entry: the app's version, dated by the commit being packaged. CI validates
  the filled-in files, and a warning fails the validation too.

## Test run

`--test-run` as the first argument starts an app on settings in a temporary folder; Darkroom also gets a new library
there, and neither app offers or refreshes the desktop entry. After a few seconds the app exits 0 when a window is shown,
no dialog is open, and the Qt plugins the apps rely on are present: the image formats and a Qt Multimedia backend.
Otherwise it prints the reason and exits 1.
`Shared/src/App/TestRun.cpp` holds the checks.
