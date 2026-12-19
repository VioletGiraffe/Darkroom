# Video thumbnail performance

[← Back to the thumbnail benchmark](build.md#thumbnail-benchmark)

The time to make one video thumbnail with each candidate method, measured 2026-12-08 to 2026-12-10 with
`tests/thumbnail-benchmark`: an ffmpeg process, Qt Multimedia, Qt's own FFmpeg libraries called in-process through
`VideoDecoding` (libav), and the system thumbnailer.

## Setups

| | i5-12600KF, Windows 11 | Raspberry Pi 4, Debian 13 | i5-8500T, Windows 10 | i3-2310M laptop, Windows |
|---|---|---|---|---|
| CPU | process pinned to the 6 P-cores, 12 logical CPUs; power throttling disabled | 4 Cortex-A72, `ondemand` governor; 1.8 GB RAM | 6 cores, no SMT, 35 W; power throttling disabled; 32 GB RAM | 2 cores, 4 logical CPUs; power throttling disabled; 16 GB RAM |
| ffmpeg | n9.1 LGPL build, libdav1d for AV1; `-hwaccel auto` picks `dxva2` | the distribution's 7.1.5 (RPi build), libdav1d; `-hwaccel auto` picks Vulkan for H.264 and AV1, `drm` for HEVC | not measured | not measured |
| Qt | 6.12.1, its bundled FFmpeg 9.0.2: no libdav1d | the distribution's 6.8.2 on the system FFmpeg 7.1 | 6.12.1, as on the 12600KF | 6.12.1, as on the 12600KF |
| libav | Qt's FFmpeg 9.0.2; `libav-hw` decodes through D3D11VA on an RTX 3070 | the Qt 6.12.1 kit's FFmpeg 9.0.2, as in the AppImage: no hardware decoder | Qt's FFmpeg 9.0.2; `libav-hw` decodes through D3D11VA on the UHD 630, which has no AV1 decoder | Qt's FFmpeg 9.0.2; `libav-hw` on the HD 3000 or the GT 640M |
| System thumbnailer | `IThumbnailCache` | `ffmpegthumbnailer` under bubblewrap | not measured | not measured |

The Pi's Qt rows describe a build against the system Qt, not the AppImage: the AppImage bundles Qt's own FFmpeg, which
has no libdav1d and none of Raspberry Pi's hardware decoding patches.

## Method

- One grab makes one thumbnail fitting a 256 px box (1024 px where stated), from the start of the call to a `QImage`.
  - ffmpeg: a new process per grab. `ffmpeg-hw` adds `-hwaccel auto`, and for AV1 FFmpeg's own `av1` decoder.
  - Qt: one `QMediaPlayer` reused across grabs; its creation is timed apart. Qt picks hardware decoding first unless
    the run turns it off (`qt-sw`).
  - System: qtutils' `systemThumbnail`, extracting without storing; the thumbnailer picks the frame.
  - libav: `VideoDecoding::decodeFrame`, scaled to the box. `libav` decodes in software; `libav-hw` tries hardware
    first, its device created once per process.
- Positions: the first frame; a keyframe; the exact frame at 10% of the duration. Cells list them as first / keyframe /
  exact.
  - The preview runs of 2026-12-18 time Darkroom's video preview instead: one grab is 4 exact frames from 10% to 90%,
    each fitted to 360 px high.
  - In the ffmpeg and Qt runs of 2026-12-08 and 2026-12-09, the keyframe is the first one at or after 10%, else the
    last one. Those grabs ran in separate runs on the same days as the rest, under the same conditions.
  - In the runs of 2026-12-10, it is the keyframe at or before 10%, where a seek lands. Qt has no such position:
    `QMediaPlayer` always decodes on to the exact frame.
  - 5 AV1 clips have a single keyframe, so their keyframe grab is the first frame. The other 43 land 0.5-11.3 s in
    with the first definition.
- The files are read into the page cache first. An untimed warm-up pass runs every grab; 3 timed passes follow, each in
  a new random order. A grab that fails in the warm-up (20 s timeout) is not timed.
- A cell is the median over files of each file's median over the 3 passes. A cell with failures covers the files that
  succeeded.
- Spread of the pass medians over all files: 1-4% on the 12600KF (Qt software: 11% for keyframes at 256 px, 6-12% at
  1024 px). On the Pi 2-17% at
  1024 px and 10-58% at 256 px: differences under 2x there are not findings. The 12600KF runs of 2026-12-10: 1-12%.
  The Pi run of 2026-12-10: 1%, Qt 6%.
- The Qt software run on the 12600KF covers the 21 non-AV1 files: its bundled FFmpeg has no software AV1 decoder.
- On the Pi, the 4 phone clips ran a day later than the rest; their samples are merged into the same cells.

## Samples

48 files, outside the repository.

| Codec | Files | Sources |
|---|---|---|
| AV1 | 27 | 26 short-form portrait clips from ShortVid-Bench (up to 7 s between keyframes); Big Buck Bunny 1080p |
| H.264 | 12 | 5 ShortVid-Bench clips; Big Buck Bunny; Samsung phone 1920x888; Canon 6D MOV; iPhone 4 MOV; GoPro; interlaced 1080 MKV; AVCHD 1440x1080 anamorphic 50i TS |
| HEVC | 5 | Big Buck Bunny; Samsung phone clips: 2336x1080 (2), 4K portrait with a -90° rotation (2) |
| HEVC 10-bit | 1 | 4K HDR10 MKV |
| MPEG-2, VP9, WMV3 | 1 each | Blu-ray M2TS; Big Buck Bunny WebM; 320x200 ASF |

Traits, a file counting in each that applies: under 720p 2, 720p-1080p 39, above 1080p 7 (by the shorter side);
rotated 2, over 8-bit 1, interlaced 2, moov at end 5.

## i5-12600KF

Median ms. Qt software cells cover non-AV1 files only.

| Codec | ffmpeg-sw | ffmpeg-hw | Qt, hardware first | Qt, software | System | System, 1024 px |
|---|---|---|---|---|---|---|
| all | 54 / 55 / 100 | 169 / 172 / 251 | 55 / 56 / 104 | 39 / 40 / 60 | 289 | 370 |
| AV1 | 50 / 51 / 97 | 164 / 163 / 244 | 49 / 49 / 104 | | none | none |
| H.264 | 74 / 76 / 109 | 188 / 187 / 258 | 68 / 73 / 120 | 36 / 40 / 56 | 273 | 362 |
| HEVC | 88 / 128 / 181 | 184 / 181 / 219 | 57 / 57 / 84 | 60 / 79 / 125 | 1408 | 503 |
| HEVC 10-bit | 274 / 524 / 467 | 238 / 389 / 347 | 120 / 124 / 138 | 184 / 191 / 246 | 793 | 855 |
| MPEG-2 | 43 / 55 / 49 | 169 / 177 / 176 | 58 / 60 / 60 | 15 / 22 / 23 | none | none |
| VP9 | 115 / 116 / 175 | 203 / 204 / 257 | 98 / 99 / 137 | 79 / 86 / 114 | 345 | 459 |
| WMV3 | 30 / 49 / 58 | 153 / 171 / 179 | 42 / 57 / 61 | 5 / 33 / 43 | 243 | 236 |

| Trait | ffmpeg-sw | ffmpeg-hw | Qt, hardware first | Qt, software | System | System, 1024 px |
|---|---|---|---|---|---|---|
| under 720p | 34 / 44 / 53 | 157 / 164 / 181 | 44 / 52 / 60 | 5 / 33 / 43 | 243 | 236 |
| 720p-1080p | 52 / 54 / 99 | 167 / 168 / 244 | 51 / 52 / 104 | 36 / 40 / 59 | 282 | 364 |
| above 1080p | 98 / 100 / 273 | 197 / 189 / 316 | 70 / 66 / 138 | 95 / 103 / 178 | 793 | 855 |
| rotated | 132 / 131 / 278 | 210 / 209 / 310 | 82 / 83 / 120 | 95 / 102 / 171 | 1096 | 1245 |
| interlaced | 152 / 185 / 189 | 232 / 273 / 264 | 108 / 118 / 146 | 81 / 96 / 108 | 295 | 387 |
| moov at end | 78 / 76 / 130 | 184 / 181 / 203 | 61 / 57 / 67 | 39 / 40 / 60 | 604 | 487 |

Startup, outside the cells: the first ffmpeg call 108 ms; Qt's player creation 28 ms and its first grab 675 ms with
hardware decoding, 3 ms and 577 ms without; the first system call 115 ms.

By thumbnail size, all files, median ms. Qt software covers the non-AV1 files, System the 20 files it makes a thumbnail for.

| Method | 256 px | 1024 px | Change |
|---|---|---|---|
| ffmpeg-sw | 54 / 55 / 100 | 56 / 57 / 103 | 2-4% slower |
| ffmpeg-hw | 169 / 172 / 251 | 176 / 178 / 257 | 2-4% slower |
| Qt, hardware first | 55 / 56 / 104 | 55 / 55 / 104 | the same |
| Qt, software | 39 / 40 / 60 | 36 / 38 / 59 | 2-8% faster, within its spread |
| System | 289 | 370 | 28% slower |

Qt's exact grab in the AVCHD file takes either about 170 ms or 410-550 ms from pass to pass, at both sizes.

### libav and Qt, 2026-12-10

256 px, median ms; Qt rerun in the same session. Software cells cover the non-AV1 files: Qt's FFmpeg has no software
AV1 decoder.

| Codec | libav-hw | libav | Qt, hardware first | Qt, software |
|---|---|---|---|---|
| all | 19 / 20 / 71 | 33 / 31 / 131 | 55 / - / 104 | 38 / - / 60 |
| AV1 | 16 / 17 / 69 | fails | 49 / - / 100 | |
| H.264 | 34 / 34 / 79 | 33 / 32 / 134 | 67 / - / 119 | 35 / - / 56 |
| HEVC | 22 / 22 / 49 | 31 / 31 / 161 | 60 / - / 82 | 60 / - / 123 |
| HEVC 10-bit | 47 / 49 / 85 | 186 / 196 / 690 | 125 / - / 141 | 180 / - / 231 |
| MPEG-2 | 27 / 29 / 28 | 10 / 14 / 13 | 57 / - / 61 | 16 / - / 21 |
| VP9 | 56 / 55 / 95 | 53 / 53 / 123 | 95 / - / 132 | 79 / - / 115 |
| WMV3 | 15 / 14 / 28 | 3 / 3 / 38 | 42 / - / 60 | 6 / - / 42 |

| Trait | libav-hw | libav | Qt, hardware first | Qt, software |
|---|---|---|---|---|
| under 720p | 14 / 14 / 28 | 3 / 3 / 38 | 44 / - / 58 | 6 / - / 42 |
| 720p-1080p | 18 / 18 / 69 | 33 / 31 / 123 | 53 / - / 100 | 37 / - / 57 |
| above 1080p | 25 / 26 / 85 | 58 / 60 / 684 | 68 / - / 136 | 91 / - / 173 |
| rotated | 25 / 25 / 79 | 57 / 58 / 632 | 82 / - / 119 | 91 / - / 166 |
| interlaced | 70 / 91 / 100 | 74 / 130 / 162 | 106 / - / 267 | 80 / - / 109 |
| moov at end | 25 / 25 / 73 | 31 / 31 / 161 | 61 / - / 68 | 41 / - / 57 |

Startup, outside the cells: loading Qt's FFmpeg libraries 14 ms; libav's first grab 3 ms, libav-hw's 145 ms with the
device's creation; Qt's player creation 9 ms and its first grab 473 ms with hardware decoding, 2 ms and 603 ms without.

### Cold reads, 2026-12-10

`--cold`, both folders on an HDD: per method and position, the first video of each codec and file type grabbed untimed,
the Windows file cache purged, then each video grabbed once in folder order. The drive's own cache is not purged. 256 px,
median ms, first / keyframe at or before 10%.

The corpus, 3 passes; libav cells cover the non-AV1 files:

| Codec | libav-hw | libav | Qt, hardware first |
|---|---|---|---|
| all | 42 / 33 | 54 / 38 | 72 |
| AV1 | 37 / 22 | fails | 60 |
| H.264 | 58 / 50 | 49 / 37 | 80 |
| HEVC | 42 / 38 | 58 / 33 | 68 |
| HEVC 10-bit | 147 / 172 | 274 / 244 | 205 |
| MPEG-2 | 94 / 124 | 74 / 100 | 118 |
| VP9 | 71 / 67 | 56 / 60 | 103 |
| WMV3 | 40 / 72 | 31 / 7 | 73 |

A personal collection of 1,071 H.264 files, 2 passes:

| Files | libav-hw | libav | Qt, hardware first |
|---|---|---|---|
| all | 49 / 58 | 35 / 45 | 83 |
| under 720p, 604 | 47 / 56 | 34 / 43 | 80 |
| 720p-1080p, 465 | 52 / 61 | 36 / 50 | 87 |
| moov at end, 225 | 51 / 59 | 37 / 47 | 83 |

- Spread of the pass medians: the collection 1-4%. The corpus's all-files rows 1-5%, except libav-hw's first frame
  (31-45 ms) and libav's keyframe (36-59 ms); single-file cells up to 1.6x.
- The corpus's keyframe grabs mostly beat its first-frame grabs, unlike the warm run and the collection. Per file,
  against the warm run, a cold first frame costs libav and libav-hw 19-20 ms more in the median file and Qt 11 ms; a
  cold keyframe 5-7 ms in the median file but 28-38 ms in the upper quartile. A hypothesis, unverified: the drive's
  cache still holds what the same method's first-frame grabs read just before, which covers a small file's keyframe.
  The corpus's keyframe cells are not comparable with the rest.
- In the collection, the first frame is black in 577 files (54%) for every method, the keyframe at or before 10% in 3.

### Concurrent grabs, 2026-12-11

`--threads 1` against `--threads 4`, the corpus, 3 passes per run, two runs each, alternated. A game ran in the
background: the times are higher than in the other runs, the ratios compare like with like. libav-hw decodes H.264 in
software here (see the failures). Grabs per second, one value per run:

| Method/position | 1 thread | 4 threads | Gain |
|---|---|---|---|
| libav/first, 21 files | 19.6, 19.6 | 52.3, 59.1 | 2.7-3.0x |
| libav/keyframe | 17.4, 17.7 | 46.1, 54.8 | 2.6-3.1x |
| libav-hw/first, 48 files | 31.2, 32.6 | 93.5, 94.1 | 2.9-3.0x |
| libav-hw/keyframe | 31.4, 30.4 | 93.5, 96.0 | 3.0-3.2x |

- Per grab, 4 threads cost libav about 10% (36 to 40 ms over all files); libav-hw's AV1, decoded by D3D11VA, 18 to
  30 ms.
- No crash and no new failure: the concurrent decoders share one D3D11VA device under FFmpeg's device lock.
- Opening a file and reading its stream info, the probe, takes 8.3 ms per file from the file cache.

### Concurrent cold grabs, 2026-12-11

`--cold --threads N`, N = 1, 2, 3, one run each, 3 passes. The corpus with every file duplicated: 96 files, 1.3 GB, on
an HDD with a 256 MB cache. Grabs per second, the median pass; libav's rows from passes 2-3, without the failing AV1
grabs:

| Method/position | 1 thread | 2 threads | 3 threads | Gain at 3 |
|---|---|---|---|---|
| libav/first, 42 files | 13.2 | 20.9 | 26.8 | 2.0x |
| libav/keyframe | 12.4 | 23.3 | 31.1 | 2.5x |
| libav-hw/first, 96 files | 18.9 | 29.5 | 39.4 | 2.1x |
| libav-hw/keyframe | 15.4 | 18.7 | 22.8 | 1.5x |

- Per grab, libav-hw's pass medians in passes 2-3 rise from 41-42 to 56-57 to 66-69 ms for the first frame, and from
  48-49 to 72-76 to 84-94 ms for the keyframe.
- libav's failing AV1 grabs take 58 ms in the median from one thread, 460-530 ms from two, 740-840 ms from three. Pass
  1's libav groups, which run them, take 9.7-10.1 s at one thread and 21.5-22.6 s at two and three.
- libav-hw's first-frame pass 1 is slower than its passes 2-3 at two and three threads: the summed grab times are 1.5x
  and 1.9x higher. Unexplained.

### Concurrent cold grabs from an SSD, 2026-12-12

`--cold --threads N`, N = 1-6, keyframe only, one run each, 3 passes. The corpus on an NVMe SSD (WD SN720). Grabs per
second, the median pass; libav's rows from passes 2-3, without the failing AV1 grabs:

| Method/position | 1 | 2 | 3 | 4 | 5 | 6 | Gain at 4 / 6 |
|---|---|---|---|---|---|---|---|
| libav/keyframe, 21 files | 18.6 | 34.6 | 47.1 | 53.1 | 59.6 | 63.0 | 2.9x / 3.4x |
| libav-hw/keyframe, 48 files | 30.2 | 54.2 | 71.1 | 84.3 | 90.7 | 98.7 | 2.8x / 3.3x |

- At one thread, the all-files medians are 2 ms over the warm run's: libav-hw 22 against 20 ms, libav 33 against 31.
- Per grab, the all-files median rises with the thread count: libav-hw 22, 28, 32, 36, 38, 42 ms; libav 33, 34, 37, 38,
  39, 41 ms. libav-hw's HEVC rises the most, 29 to 75 ms.
- Spread of the pass wall times: libav 0-3%, libav-hw 13-22%.

### Concurrent grabs on DXVA2 and D3D11VA, GeForce RTX 3070, 2026-12-17

`--threads N`, N = 1, 2, 4, 6, from the file cache, 3 passes. A temporary build limited `libav-hw` to one device type and let
H.264 try it. The 21 videos all three decode: not AV1, not the AVCHD file. Grabs per second, the median pass, first frame /
keyframe:

| Threads | libav (software) | libav-hw, DXVA2 | libav-hw, D3D11VA |
|---|---|---|---|
| 1 | 21.2 / 19.6 | 27.5 / 26.5 | 25.2 / 23.0 |
| 2 | 41.3 / 36.2 | 44.9 / 40.3 | 45.8 / 40.7 |
| 4 | 58.6 / 63.7 | 48.1 / 49.3 | 69.1 / 57.7 |
| 6 | 73.8 / 73.0 | 57.4 / 52.7 | 83.4 / 77.4 |

- DXVA2 is the fastest from one thread and the slowest from 4: 2.1x at 6 threads, against 3.3x on D3D11VA and 3.5x in software.
- Per grab at 6 threads, the first frame's median over the 21 videos: DXVA2 91 ms, D3D11VA 62 ms; H.264 alone 111 against 65 ms.
- With all 49 videos, AV1 included, DXVA2 levels off at 62 grabs per second from 4 threads on.
- Spread of the pass wall times: 0-29%, the most in software at 4 and 6 threads.
- The iPhone 4 video was refused by both device types and decoded in software.
- D3D11VA at 6 threads crashed once (access violation) in the warm-up pass over all 49 videos, its last decoder messages the
  AVCHD file's. DXVA2 ran the same 49 videos at 1-6 threads without a crash.
- MPEG-2 per grab, the median at 1 / 6 threads, first frame and keyframe: software 10.1 / 15.1 and 13.9 / 22.5 ms; DXVA2
  28.7 / 72.7 and 31.4 / 93.0; D3D11VA 30.6 / 48.6 and 35.3 / 53.2.
- The benchmark's probe pass took 13.7-14.2 ms per file over the 21 videos.

### Video previews, GeForce RTX 3070, 2026-12-18

Every grab and pass of this section and the two after it: [the run data](measurements/video-decoding-2026-12-18/README.md).

`--positions preview`, `--threads N`, N = 1, 2, 3, 4 and 6 (the size of `IoThreadPool`'s fast pool), 3 passes each. The
49-file corpus on an NVMe SSD and 6 long videos on an HDD, all read into the file cache first. `libav-hw` decodes on DXVA2,
except interlaced H.264, which goes to software.

Wall time per pass, all of a method's previews, median pass; one thread's row is the summed preview time:

| Threads | libav, 28 previews | Gain | libav-hw, 55 previews (AV1 included) | Gain |
|---|---|---|---|---|
| 1 | 23.19 s | | 30.86 s | |
| 2 | 12.25 s | 1.9x | 20.62 s | 1.5x |
| 3 | 8.44 s | 2.7x | 20.30 s | 1.5x |
| 4 | 7.23 s | 3.2x | 19.27 s | 1.6x |
| 6 | 6.26 s | 3.7x | 19.01 s | 1.6x |

Seconds per pass, the sum of the files' preview times, median pass, libav / libav-hw:

| Codec (files) | 1 thread | 2 threads | 3 threads | 4 threads | 6 threads |
|---|---|---|---|---|---|
| H.264 (18) | 12.67 / 10.00 | 13.10 / 13.78 | 13.43 / 17.62 | 13.96 / 24.37 | 16.32 / 34.85 |
| HEVC (5) | 6.30 / 1.53 | 6.61 / 2.62 | 6.86 / 3.91 | 7.40 / 5.47 | 7.76 / 8.64 |
| HEVC 10-bit, 4K (1) | 3.26 / 0.61 | 3.34 / 0.55 | 3.44 / 0.76 | 3.71 / 0.99 | 3.79 / 1.39 |
| MPEG-2 (2) | 0.12 / 0.23 | 0.13 / 0.31 | 0.13 / 0.62 | 0.13 / 1.03 | 0.15 / 1.69 |
| VP9 (1) | 0.71 / 0.52 | 0.72 / 0.84 | 0.79 / 1.27 | 0.83 / 1.43 | 0.96 / 2.72 |
| WMV3 (1) | 0.12 / 0.15 | 0.12 / 0.33 | 0.13 / 0.30 | 0.12 / 0.62 | 0.12 / 1.52 |
| Not AV1 (28) | 23.19 / 13.13 | 24.09 / 19.29 | 24.97 / 24.91 | 26.16 / 34.05 | 29.06 / 50.17 |

Short and long videos apart, ms per preview, the median over files of each file's median, libav / libav-hw. Both kinds ran
together in each pass:

| Videos | 1 thread | 2 threads | 3 threads | 4 threads | 6 threads |
|---|---|---|---|---|---|
| Corpus, not AV1 (22) | 663 / 516 | 680 / 578 | 709 / 650 | 744 / 928 | 914 / 1546 |
| Corpus, AV1 (27), hardware only | 553 | 718 | 1028 | 1152 | 1945 |
| Long (6) | 250 / 337 | 251 / 455 | 257 / 731 | 267 / 956 | 317 / 1717 |

The same, as seconds per pass, the sum of the files' preview times, median pass:

| Videos | 1 thread | 2 threads | 3 threads | 4 threads | 6 threads |
|---|---|---|---|---|---|
| Corpus, not AV1 (22) | 20.00 / 10.59 | 20.67 / 14.38 | 21.55 / 18.94 | 22.68 / 26.98 | 25.07 / 38.57 |
| Long (6) | 3.19 / 2.67 | 3.33 / 3.89 | 3.37 / 5.95 | 3.46 / 7.07 | 3.89 / 11.61 |

- From one thread, hardware first is slower on the median long video and faster on their sum: the 1080p video with a
  4.98 s keyframe interval saves 0.9 s, more than the others lose.

The long videos, ms per preview, the median of 3 passes:

| Video | Keyframe interval | 1 thread: libav | 1 thread: libav-hw | 6 threads: libav | 6 threads: libav-hw |
|---|---|---|---|---|---|
| H.264 1920x960, 57 min | 2.65 s | 241 | 615 | 326 | 1757 |
| H.264 640x480, 24 min | 2.52 s | 477 | 406 | 569 | 2766 |
| H.264 1080p25 MP4, 25 min | 1.2 s | 118 | 268 | 154 | 1678 |
| H.264 1080p, 44 min | 4.98 s | 2035 | 1149 | 2429 | 3344 |
| MPEG-2 480i VOB, 16 min | 0.5 s | 67 | 119 | 88 | 930 |
| H.264 1080i M2TS, 46 min, software in both | 0.71 s | 259 | 259 | 308 | 259 |

- From one thread, hardware first takes 0.57x software's time over the 28 videos, HEVC 4-5x faster.
  - Of the 13 progressive H.264 files, hardware first is 1.2-2x faster on 9, the 4.98 s interval video among them.
    Software is 1.3-2.6x faster on 3, the 2.65 s and 1.2 s interval videos among them.
  - Software is faster for MPEG-2 and WMV3.
- Hardware first's wall time stops falling at 2 threads: 19.0-20.6 s per pass from 2 to 6. Its summed preview time for the
  28 videos grows instead: 13.1, 19.3, 24.9, 34.1 and 50.2 s from 1 to 6 threads. Software's grows from 23.2 to 29.1 s.
- The summed times of the two methods for the 28 videos cross at 3 threads. At 6, hardware first's is 1.7x software's;
  only HEVC 10-bit 4K still decodes faster in hardware, and HEVC is 11% slower.
- Spread of the pass wall times: 2-13% for libav, 3-7% for libav-hw. Of the summed times at 6 threads: libav 2%, libav-hw
  20%.
- The 1080p 44 min video's frame at 90% is black in the video itself: ffmpeg measures a mean luma of 16 there, 28 and 110
  10 s before and after.

### Video previews cold from an HDD, 2026-12-18

`--positions preview --cold --threads N`, N = 1, 2, 3, 3 passes each. 25 videos on a 6 TB SATA HDD (Seagate ST6000VX001), the
6 long ones above among them: 20 H.264 (TV episodes at 480p and 1080p, 1080p MP4 concerts, 1080i M2TS) and 5 MPEG-2 VOBs.
Wall time per pass, all 25 previews, median pass (range):

| Threads | libav | Gain | libav-hw | Gain |
|---|---|---|---|---|
| 1 | 19.26 s (19.20-19.74) | | 15.70 s (15.47-15.72) | |
| 2 | 13.26 s (13.18-13.65) | 1.45x | 14.10 s (13.43-14.31) | 1.11x |
| 3 | 16.07 s (15.60-16.36) | 1.20x | 15.26 s (14.90-15.57) | 1.03x |

- 3 threads are slower than 2 with both methods. The summed preview time grows from 1 to 2 to 3 threads: libav 19.2-19.7,
  24.7-25.6, 43.6-45.0 s; libav-hw 15.5-15.7, 26.9-28.5, 43.8-45.4 s.
- From one thread, hardware first takes 0.82x software's time; the 1080p 44 min video and 3 other episodes of its
  series decode 1.8x faster in hardware.
- Cold from one thread, the 6 long videos' previews take 80-270 ms more than from the file cache, with either method; the
  long VOB and M2TS take the most.
- 3 previews end on a black frame at 90% with both methods: the 44 min episode above, one of the other VOBs and the 3 min
  M2TS.
- Measured before `--evict` existed: the drive's own cache may have served part of the reads, as it served the 8500T's
  [copies of one video](#cold-previews-and-thumbnails-drive-cache-evicted-uhd-graphics-630-2026-12-18).

### The GPU's clocks during hardware previews, 2026-12-18

`libav-hw` only, from the file cache, 3 passes; `nvidia-smi` logging every 100 ms. Its decoder utilization is averaged over
about a second.

| Run | Previews, ms (median pass) | P-state | Video clock (max 1950 MHz) | Decoder utilization |
|---|---|---|---|---|
| The 6 long videos, 1 thread, DXVA2 | 338.5 (336.9-345.4) | P5, P3 | 630-780 MHz | 60-93%, median 74% |
| The same, D3D11VA (`--hw-device d3d11va`) | 332.2 (329.0-336.1) | P5, P3 | 690-780 MHz | 60-96%, median 74% |
| Corpus and long videos, 6 threads, DXVA2 | 18.06 s per pass (17.90-19.67) | P0 most of the time, P3/P5 | 1305 MHz in P0 | median 91%, max 98% |

- From one thread the GPU stays in the low P-states with the video clock at 32-40% of its maximum, while the decoder engine
  is busy most of the time.
- Under the sustained load of 6 threads the GPU reaches P0 at 1305 MHz, and the decoder engine is saturated. Wall time per
  pass stays at 18-21 s from 2 threads up (see above).
- D3D11VA takes the same time as DXVA2 from one thread: 0-4% apart per H.264 video, the VOB 18% slower (140 against 119 ms).

### Hardware decoding capped at 2 previews, GeForce RTX 3070, 2026-12-18

Every grab and pass: [the run data](measurements/video-decoding-mixed-12600kf-2026-12-18/README.md).

`--positions preview --threads N`, N = 3 and 6, 3 passes, from the file cache after a warm-up pass that reads the same bytes;
core parking off. `libav-mixed` decodes as Darkroom's previews: one `decodeExactFrames` call per preview, which opens the
file once and holds one of 2 hardware slots for the whole video while one is free, else decodes in software; AV1 takes a
slot even when none is free; MPEG-2 and interlaced H.264 in software. The earlier version took a slot and opened the file
per frame, kept WMV3 in software and ran AV1 in hardware without a slot when none was free. The corpus and the 6 long
videos above: software first previews the 28 that are not AV1, the others all 55. Wall time per pass, median pass (range);
CPU time per pass, the median:

| Threads | Videos | libav | libav-mixed | libav-mixed, earlier version | libav-hw (earlier runs above) |
|---|---|---|---|---|---|
| 3 | 28, no AV1 | 8.45 s (8.08-9.35), CPU 31.2 s | 4.74 s (4.48-5.09), CPU 11.0 s | 5.70 s (5.63-5.91) | |
| 6 | 28, no AV1 | 5.63 s (5.21-6.64), CPU 35.3 s | 3.86 s (3.74-4.23), CPU 21.1 s | 3.89 s (3.89-4.39) | |
| 3 | 55 | | 14.70 s (14.65-14.91), CPU 17.7 s | 17.66 s (16.40-18.13) | 20.30 s (19.72-20.42) |
| 6 | 55 | | 13.15 s (12.24-13.81), CPU 30.4 s | 14.01 s (13.83-14.15) | 19.01 s (18.99-20.27) |

- Without AV1, `libav-mixed` previews 1.8x faster than software first at 3 threads and 1.5x at 6, with 2.8x and 1.7x less
  CPU time. Software first's 6-thread passes ranged 5.21-6.64 s here and 5.78-7.16 s in the earlier version's run.
- With AV1, it previews 1.4x faster than hardware first at 3 threads and 1.45x at 6. The hardware-first runs read every file
  whole into the file cache first; these warm up with a pass instead.
- One slot per video instead of per frame makes 3 threads 1.2x faster; at 6 threads the two versions are within 7%.
- The AV1 previews take 60-66% of `libav-mixed`'s summed preview time.

## Raspberry Pi 4

Median ms. "fails" marks a method that produced no image for any file of the row.

| Codec | ffmpeg-sw | ffmpeg-hw | Qt, hardware first | Qt, software | System | System, 1024 px |
|---|---|---|---|---|---|---|
| all | 521 / 509 / 1052 | 736 / 1024 / 984 | 323 / 520 / 523 | 116 / 192 / 661 | 464 | 1458 |
| AV1 | 442 / 436 / 1061 | fails | fails | 80 / 146 / 730 | 444 | 1293 |
| H.264 | 576 / 601 / 791 | 746 / 1420 / 1019 | 521 / 582 / 740 | 239 / 380 / 569 | 454 | 1766 |
| HEVC | 935 / 961 / 1592 | 565 / 578 / 562 | 148 / 149 / 187 | 213 / 424 / 711 | 1168 | 1861 |
| HEVC 10-bit | 1513 / 4370 / 3307 | 1325 / 2899 / 1457 | 348 / 748 / 491 | fails | 1891 | 2575 |
| MPEG-2 | 395 / 422 / 427 | 433 / 420 / 434 | 82 / 132 / 85 | 84 / 198 / 84 | 300 | 523 |
| VP9 | 768 / 851 / 1206 | 587 / 599 / 964 | 256 / 270 / 1351 | 244 / 664 / 604 | 579 | 969 |

| Trait | ffmpeg-sw | ffmpeg-hw | Qt, hardware first | Qt, software | System | System, 1024 px |
|---|---|---|---|---|---|---|
| 720p-1080p | 480 / 462 / 858 | 738 / 1153 / 957 | 327 / 520 / 595 | 92 / 180 / 604 | 448 | 1465 |
| above 1080p | 969 / 923 / 2577 | 633 / 669 / 1457 | 319 / 637 / 512 | 364 / 501 / 1421 | 705 | 1838 |
| rotated | 952 / 942 / 3163 | 599 / 623 / 1466 | 318 / 482 / 529 | 522 / 537 / 1394 | 961 | 1525 |
| interlaced | 684 / 1518 / 814 | 1726 / 1592 / 1086 | 583 / 829 / 668 | 332 / 937 / 719 | 4205 | 5451 |
| moov at end | 935 / 961 / 1592 | 565 / 578 / 820 | 317 / 327 / 371 | 167 / 424 / 327 | 705 | 1861 |

- The WMV3 file is missing from the 256 px runs at the first and exact positions, except Qt's software run
  (14 / 325 / 156). Its keyframe grabs: ffmpeg-sw 515, ffmpeg-hw 1024, Qt hardware first 114. At 1024 px, first / exact:
  ffmpeg-sw 288 / 426, Qt hardware first 14 / 156.
- At 1024 px, ffmpeg and Qt stay within the 256 px runs' spread.
- Startup: the first ffmpeg call 538 ms; Qt's player creation 359 ms with hardware decoding, 1073 ms without.

### libav and Qt with the Qt 6.12.1 kit, 2026-12-10

The AppImage's configuration: the benchmark built against the kit, its FFmpeg loaded from the kit. 256 px, the 21
non-AV1 files, median ms, first / keyframe at or before 10%. Nothing decodes in hardware: `libav-hw` finds no device, and
Qt reports no hardware decoder for any file, so its column is its software decoding.

| Codec | libav-hw | libav | Qt, hardware first |
|---|---|---|---|
| all | 117 / 118 | 117 / 118 | 145 |
| H.264 | 118 / 120 | 118 / 118 | 130 |
| HEVC | 103 / 102 | 103 / 102 | 212 |
| HEVC 10-bit | 804 / 801 | 796 / 805 | fails |
| MPEG-2 | 54 / 75 | 54 / 75 | 83 |
| VP9 | 148 / 149 | 148 / 149 | 250 |
| WMV3 | 10 / 11 | 10 / 11 | 13 |

| Trait | libav-hw | libav | Qt, hardware first |
|---|---|---|---|
| under 720p | 10 / 11 | 10 / 11 | 13 |
| 720p-1080p | 110 / 107 | 117 / 108 | 143 |
| above 1080p | 203 / 214 | 209 / 203 | 499 |
| rotated | 202 / 211 | 204 / 201 | 499 |
| interlaced | 281 / 522 | 279 / 529 | 314 |
| moov at end | 133 / 127 | 134 / 126 | 152 |

- The Pi reports under-voltage on its power supply. A per-second log of `vcgencmd get_throttled` saw the CPU held at
  600 MHz for 3 s of this run's timed passes.
- Startup: loading Qt's FFmpeg libraries 120 ms; Qt's player creation 323 ms.

### Cold reads with the Qt 6.12.1 kit, 2026-12-11

`--cold`, the videos on the SD card; libav and libav-hw, the keyframe at or before 10% only, 3 passes. `get_throttled`
read 0x0 every 5 s, the CPU at 1.8 GHz. Median ms over the 21 non-AV1 files, against the warm keyframe above; libav and
libav-hw agree within 1% except HEVC 10-bit:

| Codec | Cold | Warm | Cost |
|---|---|---|---|
| all | 125 | 118 | +7 |
| H.264 | 125 | 118-120 | +5-7 |
| HEVC | 111-112 | 102 | +9-10 |
| HEVC 10-bit | 929-998 | 801-805 | +125-195 |
| MPEG-2 | 239-240 | 75 | +164 |
| VP9 | 164-166 | 149 | +15-17 |
| WMV3 | 38 | 11 | +27 |

- Traits: interlaced 612 against 522-529 ms, moov at end 168 against 126-127 ms, above 1080p 218 against 203-214 ms.
- Spread of the pass medians under 1%, except libav's HEVC 10-bit: 925-1018 ms.
- The probe takes 51.6 ms per file.

### Concurrent cold grabs, 2026-12-11

`--cold --threads N`, N = 1 to 5, one run each, 3 passes; the keyframe at or before 10% only. `get_throttled` read 0x0
every 5 s. Grabs per second over the 21 non-AV1 files, the median of passes 2-3:

| Method | 1 thread | 2 | 3 | 4 | 5 | Gain at 4 |
|---|---|---|---|---|---|---|
| libav | 4.3 | 7.7 | 9.3 | 10.5 | 10.8 | 2.4x |
| libav-hw | 4.4 | 7.6 | 9.4 | 10.3 | 10.8 | 2.3x |

- The Pi 4 has 4 cores.
- Median grab over all files, libav: 127, 136, 148, 200 and 248 ms from 1 to 5 threads; libav-hw within 12% of it.
- H.264 grabs: 124 ms from one thread, 216-223 ms from five.
- Spread of the passes 2-3 wall times: 3% or less.

### swscale's filter and full-size frames, 2026-12-13

`VideoDecoding`'s scaling pass with `SWS_BILINEAR` or `SWS_LANCZOS` in place of `SWS_AREA` (temporary patches), built
against the kit, at 256 px and at full size (`--size 8192`: no scaling except the anamorphic stretch). libav, the
keyframe at or before 10%, warm, 3 passes, one run each; `get_throttled` read 0x0 every 5 s, the CPU at 1.8 GHz in the
timed passes. Median ms over the 21 non-AV1 files, SWS_AREA / SWS_BILINEAR / SWS_LANCZOS:

| Codec | 256 px | Full size |
|---|---|---|
| all | 118 / 119 / 130 | 123 / 122 / 123 |
| H.264 | 119 / 120 / 130 | 125 / 123 / 123 |
| HEVC | 103 / 104 / 117 | 105 / 102 / 104 |
| HEVC 10-bit | 810 / 805 / 848 | 923 / 911 / 982 |
| MPEG-2 | 74 / 76 / 87 | 81 / 74 / 75 |
| VP9 | 151 / 154 / 161 | 151 / 160 / 153 |
| WMV3 | 11 / 11 / 12 | 12 / 12 / 15 |

Per file, from the median of each file's passes:
- Bilinear at 256 px: within -2% to +2.5% of SWS_AREA, +0.8 ms in the median.
- Lanczos at 256 px: +9% in the median, -0.3% to +17.5%. The cost follows the frame size: +5-6 ms at 720p, +7-14 ms at
  1080p, +33-37 ms at 4K; 3.5-7 ms per source megapixel. The interlaced AVCHD file shows no cost: 828 against 825 ms.
- At full size, two runs of the same work differ by up to 9% per file (bilinear against area, -8% to +9%). Lanczos
  exceeds that only for the two anamorphic files (AVCHD +31 ms, WMV3 +3 ms, +29%) and HEVC 10-bit (+59 ms).
- A full-size frame against 256 px, SWS_AREA: +3 ms in the median (-2% to +11%) below 4K; +113-123 ms for the three
  4K files, the two rotated clips +60%, the HEVC 10-bit file +14%.
- Spread of the all-files pass medians under 1.5%.

### Concurrent grabs, 2026-12-17

The same 21 videos as on the [RTX 3070](#concurrent-grabs-on-dxva2-and-d3d11va-geforce-rtx-3070-2026-12-17), `libav` only:
Qt's FFmpeg has no path to the Pi's decoders. From the file cache, the Qt 6.12.1 kit; 1.8 GHz and no throttling throughout,
60-72 °C. Grabs per second, the fastest of 3 passes, first frame / keyframe:

| Threads | 1 | 2 | 4 | 6 |
|---|---|---|---|---|
| libav (software) | 6.1 / 5.5 | 11.2 / 10.0 | 17.5 / 14.3 | 15.6 / 15.4 |

- Per grab, the median over all grabs: 117-118 ms at 1 thread, 242-246 ms at 6.
- MPEG-2 per grab, the fastest, first frame / keyframe: 54.7 / 75.4 ms at 1 thread, 88.3 / 164.0 at 6.
- Spread of the pass wall times: 1-9%, 35% for first frames at 4 threads. No grab failed.

## i5-8500T, 2026-12-15

`--cold --threads N`, N = 1-4, `libav` and `libav-hw`, one run each, 3 passes. The corpus as it is, not duplicated, on
the system disk, a 2.5" 5400 rpm HDD (WD10SPZX); the runs started once the disk had read under 1 MB/s and been under
5% busy for two 5 s samples in a row. Grabs per second, the median pass, the 21 non-AV1 files:

| Method/position | 1 thread | 2 | 3 | 4 |
|---|---|---|---|---|
| libav/first | 7.3 | 6.9 | 7.5 | 7.7 |
| libav/keyframe | 8.5 | 6.6 | 6.9 | 6.1 |
| libav-hw/first | 6.4 | 6.5 | 7.7 | 7.7 |
| libav-hw/keyframe | 6.9 | 5.3 | 6.5 | 6.5 |

- Per grab, the all-files median rises with the thread count: libav-hw first frame 152, 242, 313, 401 ms; libav
  keyframe 79, 235, 268, 347 ms.
- Spread of the pass wall times: 14-73% at one thread, 0-26% at 2-4.
- All 27 AV1 files fail in both methods: the UHD 630 decodes no AV1, and `libav-hw` falls back to software, where Qt's
  FFmpeg has no AV1 decoder.
- Measured before `--evict` existed: the drive's own cache may have served part of the reads; the corpus's previews were
  within the spread without it ([2026-12-18](#cold-previews-and-thumbnails-drive-cache-evicted-uhd-graphics-630-2026-12-18)).

### Concurrent grabs on DXVA2 and D3D11VA, UHD Graphics 630, 2026-12-17

The same runs as on the [RTX 3070](#concurrent-grabs-on-dxva2-and-d3d11va-geforce-rtx-3070-2026-12-17), the same 21 videos,
from a RAM disk and the file cache, in the desktop session; all 6 cores. Grabs per second, the median pass, first frame /
keyframe:

| Threads | libav (software) | libav-hw, DXVA2 | libav-hw, D3D11VA |
|---|---|---|---|
| 1 | 14.1 / 12.8 | 24.5 / 23.0 | 18.2 / 18.2 |
| 2 | 26.3 / 23.5 | 40.8 / 38.1 | 27.3 / 27.7 |
| 4 | 47.3 / 39.8 | 59.9 / 53.9 | 36.4 / 34.5 |
| 6 | 48.7 / 42.3 | 62.1 / 59.3 | 41.2 / 39.2 |

- DXVA2 is the fastest at every thread count: 2.5x at 6 threads, against 2.3x on D3D11VA and 3.5x in software.
- Per grab, the first frame's median over the 21 videos: DXVA2 34 ms at 1 thread, 83 at 6; D3D11VA 46 and 121; software 51
  and 59.
- Spread of the pass wall times: 0-37%, the most in software at 6 threads.
- No failures; the iPhone 4 video was refused by both device types and decoded in software.
- MPEG-2 per grab, the median at 1 / 6 threads, first frame and keyframe: software 20.7 / 29.1 and 28.5 / 47.4 ms; DXVA2
  28.0 / 79.7 and 36.0 / 101.0; D3D11VA 37.4 / 114.8 and 44.2 / 103.2.

### Video previews and thumbnails with CPU time, UHD Graphics 630, 2026-12-18

Every grab and pass, per-file times included: [the run data](measurements/video-decoding-2026-12-18/README.md).

`libav`, `libav-hw` (DXVA2) and `libav-mixed` (2 hardware slots), 3 passes. The corpus and the 5 long videos of the
[RTX 3070 preview runs](#video-previews-geforce-rtx-3070-2026-12-18) without the M2TS, on the HDD: a warm-up pass brings what
the grabs read into the file cache, with no whole-file read. Release build, power throttling off, all 6 cores, in the desktop
session, the disk idle before each run. The coordinating PC read the run's log over ssh every 45-60 s, a PowerShell start
on the 8500T each time. The UHD 630 decodes no AV1: the 27 AV1 files fail in every method and are left out. One thread is a
serial run, its wall time the summed grab times, its CPU time measured per grab.

Previews, wall time per pass, the 27 previews, median pass (range); CPU time of the median pass:

| Threads | libav | libav-hw | libav-mixed |
|---|---|---|---|
| 1 | 38.32 s (38.20-38.35), CPU 47.3 s | 12.31 s (11.47-12.60), CPU 6.4 s | 12.82 s (12.61-12.93), CPU 6.6 s |
| 2 | 20.21 s (20.20-21.30), CPU 48.7 s | 7.23 s (7.19-7.38), CPU 6.9 s | 7.09 s (6.29-7.15), CPU 7.0 s |
| 3 | 15.43 s (14.62-15.91), CPU 49.5 s | 5.79 s (5.69-5.95), CPU 7.2 s | 5.72 s (5.22-5.85), CPU 10.7 s |
| 6 | 11.36 s (10.66-12.01), CPU 50.9 s | 5.65 s (5.48-5.95), CPU 7.5 s | 4.60 s (4.29-5.23), CPU 20.7 s |

Previews per category from one thread, summed seconds per pass, median pass, libav / libav-hw / libav-mixed:

| Category (files) | Wall time | CPU time |
|---|---|---|
| H.264 progressive, corpus (10) | 13.48 / 3.86 / 4.28 | 13.45 / 0.90 / 0.89 |
| H.264 progressive, long (4) | 4.77 / 1.58 / 1.59 | 5.86 / 0.47 / 0.46 |
| H.264 interlaced, software in all (3) | 2.69 / 2.69 / 2.69 | 3.70 / 3.70 / 3.71 |
| HEVC 8-bit (5) | 10.50 / 2.00 / 2.24 | 15.19 / 0.47 / 0.48 |
| HEVC 10-bit 4K (1) | 5.22 / 0.76 / 0.74 | 5.21 / 0.27 / 0.28 |
| MPEG-2 (2) | 0.25 / 0.30 / 0.27 | 0.30 / 0.27 / 0.30 |
| VP9 (1) | 1.15 / 0.72 / 0.71 | 3.28 / 0.27 / 0.27 |
| WMV3 (1) | 0.20 / 0.06 / 0.20 | 0.20 / 0.04 / 0.20 |

Previews, short and long videos apart, ms per preview, the median over files of each file's median, libav / libav-hw /
libav-mixed:

| Videos | 1 thread | 2 threads | 3 threads | 6 threads |
|---|---|---|---|---|
| Corpus (22) | 1058 / 472 / 469 | 1091 / 552 / 495 | 1158 / 670 / 483 | 1607 / 1064 / 1018 |
| Long (5) | 588 / 288 / 286 | 614 / 311 / 252 | 657 / 546 / 214 | 691 / 1329 / 425 |

First frame and keyframe, grabs per second, median pass; one thread from the summed grab times:

| Threads | libav | libav-hw | libav-mixed |
|---|---|---|---|
| 1 | 18.3 / 14.5 | 16.6 / 13.1 | 15.1 / 13.9 |
| 2 | 34.9 / 27.6 | 47.9 / 32.0 | 49.7 / 37.8 |
| 4 | 59.8 / 44.9 | 67.2 / 44.9 | 81.6 / 55.7 |
| 6 | 59.7 / 56.6 | 70.4 / 51.3 | 91.3 / 58.5 |

First frame per codec from one thread, ms per grab (CPU ms), the median over files of each file's median; the keyframe within
8 ms of it, except interlaced H.264 (about 250 ms in all three):

| Codec (files) | libav | libav-hw | libav-mixed |
|---|---|---|---|
| H.264 progressive (14) | 24.4 (28.3) | 15.1 (8.2) | 14.7 (8.4) |
| H.264 interlaced, software in all (3) | 107.1 (135.0) | 107.6 (134.6) | 108.8 (132.5) |
| HEVC 8-bit (5) | 49.7 (89.6) | 24.9 (10.4) | 31.5 (11.1) |
| HEVC 10-bit 4K (1) | 299.9 (299.2) | 63.5 (40.5) | 71.0 (45.6) |
| MPEG-2, M2TS (1) / VOB (1) | 22.1 / 33.8 | 26.7 / 36.0 | 21.2 / 33.8 |
| VP9 (1) | 73.3 (111.7) | 69.3 (59.6) | 69.5 (59.6) |
| WMV3 (1) | 4.6 | 5.4 | 5.4 |

- Hardware first makes a preview 1.6-7x faster than software for every codec but MPEG-2 (1.2x slower) and interlaced H.264
  (software in all), at 7x less CPU time over the 27 previews. Even WMV3, slower in hardware on the RTX 3070, is 3.3x faster.
- Hardware first's preview throughput stops growing at 3 threads, as on the RTX 3070, but stays 2-2.8x software's.
- `libav-mixed` adds 23% to hardware first's preview throughput at 6 threads, and 30% to its first-frame grabs per second,
  by spending the idle cores: 4.5 cores against 1.3-2.5.
- At 1-3 threads `libav-mixed` and hardware first are within the spread, except WMV3, which `libav-mixed` keeps in software.
- Per thumbnail grab, hardware first is faster for H.264 and HEVC; its serial grabs per second are still below software's.
  7% of its serial grabs (12 of 162) took 300-500 ms over their file's median, with almost no CPU time; software had none.
  At 2 threads 4 of 162, at 6 none. The cause is unexplored; the ssh polls cannot account for 12 in a 49 s run.

### Cold previews and thumbnails, drive cache evicted, UHD Graphics 630, 2026-12-18

Every grab and pass, per-file times included: [the run data](measurements/video-decoding-cold-8500t-2026-12-18/README.md).

`--cold --evict`, `libav` and `libav-hw` (DXVA2), 1 and 2 threads, 3 passes, previews and keyframe thumbnails. Release build,
power throttling off, all 6 cores, in the desktop session, the disk idle before each run. Three sets on the HDD:
- short: the corpus's 22 non-AV1 videos; its 27 AV1 files fail;
- long: 12 videos of 16-57 min: 9 H.264 progressive (480p and 1080p episodes, 1080p MP4 concerts) and 3 MPEG-2 VOBs;
- copies: the 57 min web episode and two byte-identical copies of it, each in another place on the disk.

Before every purge, the benchmark reads 150 MiB of a 200 MiB file of random bytes, in 1 MiB chunks at random offsets: without
it, the drive's own cache served the copies (see below). One thread is a serial run, its wall time the summed grab times;
two threads' wall time is the pass's.

Wall time per pass, median pass (range); the gain of 2 threads over 1:

| Set | Grab | libav, 1 thread | libav, 2 | Gain | libav-hw, 1 | libav-hw, 2 | Gain |
|---|---|---|---|---|---|---|---|
| short (22) | preview | 44.80 s (40.97-50.90) | 22.60 s (21.97-24.11) | 1.98x | 21.04 s (20.71-25.43) | 12.96 s (12.66-15.32) | 1.62x |
| long (12) | preview | 12.82 s (12.35-17.13) | 7.18 s (7.07-7.47) | 1.79x | 8.85 s (8.25-9.59) | 6.71 s (6.15-8.32) | 1.32x |
| copies (3) | preview | 2.66 s (2.43-2.93) | 2.25 s (2.10-4.13) | 1.18x | 3.05 s (2.97-3.07) | 2.90 s (2.70-3.62) | 1.05x |
| short (22) | keyframe | 4.93 s (4.91-5.27) | 4.08 s (3.55-5.86) | 1.21x | 5.78 s (5.42-6.44) | 5.03 s (4.13-7.13) | 1.15x |
| long (12) | keyframe | 2.56 s (2.05-3.10) | 1.97 s (1.95-8.41) | 1.30x | 3.76 s (3.25-6.31) | 2.19 s (1.74-2.55) | 1.72x |

CPU time per pass, median pass, 1 / 2 threads: short previews 41.4 / 42.5 s (libav) and 5.9 / 6.2 s (libav-hw); long previews
9.2 / 9.4 and 1.3 / 1.3 s; short keyframes 1.96 / 1.98 and 1.12 / 1.17 s; long keyframes 0.41 / 0.41 and 0.29 / 0.30 s. The
copies' keyframe passes, 3 grabs each, took 0.25-9.82 s: one stall decides a pass.

ms per grab, the median over files of each file's median, libav / libav-hw:

| Set, category (files) | Preview, 1 thread | Preview, 2 | Keyframe, 1 | Keyframe, 2 |
|---|---|---|---|---|
| short, H.264 progressive (10) | 1558 / 688 | 1589 / 851 | 95 / 89 | 146 / 182 |
| short, H.264 interlaced, software in both (3) | 1445 / 1424 | 1381 / 1641 | 531 / 453 | 563 / 661 |
| short, HEVC 8-bit (5) | 1992 / 675 | 1708 / 1242 | 131 / 124 | 232 / 227 |
| short, HEVC 10-bit 4K (1) | 5881 / 1483 | 6666 / 1781 | 515 / 606 | 662 / 297 |
| short, MPEG-2 (1) | 934 / 1244 | 1088 / 1452 | 476 / 814 | 1432 / 1605 |
| short, VP9 (1) | 1378 / 1404 | 1487 / 1545 | 197 / 198 | 258 / 597 |
| short, WMV3 (1) | 448 / 364 | 433 / 658 | 169 / 193 | 350 / 252 |
| long, H.264 progressive (9) | 716 / 384 | 751 / 768 | 96 / 123 | 158 / 147 |
| long, MPEG-2 (3) | 621 / 1076 | 897 / 1279 | 397 / 704 | 650 / 632 |

The disk's share from one thread, the summed per-file medians cold minus warm (the
[warm runs](#video-previews-and-thumbnails-with-cpu-time-uhd-graphics-630-2026-12-18), the same files), libav / libav-hw:
short previews 8.2 of 41.6 s (20%) / 10.4 of 20.5 s (51%); short keyframes 3.0 of 4.7 s (64%) / 4.1 of 5.2 s (79%). The 5
long videos of the warm runs: previews 39% / 58%, keyframes 84% / 95%.

- The HDD sustains two preview decodes of different videos: a second thread gives software 1.8-2.0x the throughput of one,
  hardware first 1.3-1.6x. At 2 threads hardware first is still 1.7x faster on the corpus, 1.07x on the long videos.
- Three copies of the 57 min video gain only 1.05-1.2x from a second thread; each preview reads at 10-90% of a 4.7 GB file.
- Keyframe thumbnails gain 1.15-1.3x from a second thread; the long videos' 1.72x in hardware first rests on a 6.31 s pass
  at one thread. Cold, hardware first's keyframe passes take 1.2-1.5x software's: the disk is 64-95% of a grab.
- From one thread, MPEG-2 is 1.3-1.8x slower in hardware, previews and keyframes alike.
- The drive's cache, on the copies from one thread, each file's median first frame: after the file cache's purge alone,
  copy-1 and copy-2 took 27-33 ms, about as long as warm (21-27 ms), the original 99-217 ms; after one sequential 150 MiB
  read the copies still took 34 ms in hardware first; after the scattered reads, 126-566 ms. The short set's previews from
  one thread were within the spread without eviction: 47.21 s (41.05-56.36) in software, 22.42 s (19.34-24.05) in hardware
  first.
- Without eviction, 3 threads gave the short previews 2.8x (software, 17.10 s) and 1.8x (hardware first, 12.30 s) the
  throughput of one; not run with eviction.
- Measured with the system-wide purge of the file cache, on the system disk. In later runs that purge stalled single reads
  for 4-21 s, and remounting a VHDX in place of it did not ([cold staged decoding](#cold-from-the-8500ts-hdd)): the wide
  pass ranges here may include such stalls.

## i3-2310M, 2026-12-17

### Concurrent grabs on DXVA2 and D3D11VA, HD Graphics 3000 and GeForce GT 640M

The same runs as on the [RTX 3070](#concurrent-grabs-on-dxva2-and-d3d11va-geforce-rtx-3070-2026-12-17), the same 21
videos, from the file cache, in the desktop session. The GT 640M through D3D11VA by adapter index, through DXVA2 with a
build exporting `NvOptimusEnablement` ([video-frame-extraction-performance.md](video-frame-extraction-performance.md)).
Grabs per second, the fastest of 3 passes, first frame / keyframe:

| Threads | libav (software) | HD 3000, DXVA2 | HD 3000, D3D11VA | GT 640M, D3D11VA | GT 640M, DXVA2 |
|---|---|---|---|---|---|
| 1 | 7.3 / 6.8 | 8.1 / 8.0 | 7.9 / 8.0 | 7.4 / 7.1 | 7.3 / 7.0 |
| 2 | 12.3 / 10.9 | 12.1 / 12.3 | 11.4 / 11.4 | 12.8 / 13.0 | 11.1 / 10.6 |
| 4 | 15.8 / 15.1 | 18.7 / 18.6 | 17.5 / 16.8 | 15.1 / 14.4 | 15.8 / 15.2 |
| 6 | 16.0 / 13.6 | 19.1 / 18.3 | 16.8 / 17.6 | 18.4 / 16.9 | 14.7 / 14.4 |

- The HD 3000 decodes 7 of the 12 H.264 videos and the MPEG-2 one. It refuses the 4 coded 1080x1920, the iPhone 4's
  Baseline profile, and all HEVC, VP9 and WMV3.
- The GT 640M decodes 11 of the 12 H.264 videos, 3 of the 6 HEVC, the MPEG-2 and the WMV3 one. It refuses VP9.
- The largest hardware gain: 1.2-1.3x over software, the HD 3000 on DXVA2 at 4 and 6 threads.
- Spread of the pass wall times: up to 99% (the HD 3000 on DXVA2 at 2 threads); at 1 thread within 4%, except the GT 640M
  (10-35%).
- MPEG-2 per grab, the fastest at 1 thread, first frame / keyframe: software 37.6 / 49.6 ms; HD 3000 DXVA2 43.8 / 57.1,
  D3D11VA 53.7 / 65.8; GT 640M D3D11VA 61.3 / 81.4, DXVA2 59.1 / 73.2.
- No grab failed. The HD 3000 logged "hardware accelerator failed to decode picture" on 7 grabs per pass, on both device
  types; the GT 640M on none.
- The HD 3000 on D3D11VA returned garbled images, without an error: 4 of its 7 H.264 videos (Canon 6D, GoPro, Big Buck Bunny,
  the AVCHD re-encode) came out solid green or missing blocks, at both positions. Software decoded the same frames intact.
  The HD 3000 on DXVA2 and the GT 640M on either device type returned images identical to software's, as did the RTX 3070.

## Keyframe thumbnails with hardware decoding capped at 2, 2026-12-18

Every grab and pass: [the run data](measurements/video-thumbnails-mixed-2026-12-18/README.md).

`--positions keyframe --threads N`, N = 6 and 3, from the file cache after a warm-up pass that reads the same bytes; Release
build, power throttling off, pinned to the P-cores. `libav-mixed` decodes as Darkroom's previews: in hardware while one of 2
slots is free, else in software. The 12600KF with the RTX 3070: the corpus and 6 long videos, 5 passes, core parking off.
The 8500T with the UHD 630: the corpus and 12 long videos, 20 passes, in the desktop session; the 27 AV1 files fail in every
method there, leaving 34. Software decodes no AV1, so on the 12600KF it makes 28 thumbnails, the others 55.

Wall time per pass, median pass (range); CPU time per pass, the median:

| Machine | Threads | libav | libav-hw | libav-mixed |
|---|---|---|---|---|
| 12600KF | 6 | 0.34 s (0.30-0.37), 28 videos, CPU 1.79 s | 0.83 s (0.78-0.89), CPU 1.30 s | 0.52 s (0.47-0.54), CPU 1.90 s |
| 12600KF | 3 | 0.45 s (0.45-0.50), 28 videos, CPU 1.60 s | 0.89 s (0.87-0.97), CPU 1.25 s | 0.78 s (0.72-0.81), CPU 1.38 s |
| 8500T | 6 | 0.52 s (0.41-0.61), CPU 2.35 s | 0.84 s (0.41-1.03), CPU 1.40 s | 0.55 s (0.45-0.68), CPU 2.20 s |
| 8500T | 3 | 0.79 s (0.71-0.92), CPU 2.32 s | 0.64 s (0.53-0.86), CPU 1.36 s | 0.65 s (0.53-1.04), CPU 1.42 s |

Per codec and resolution class (by the shorter side): `libav-hw`'s summed grab time over `libav-mixed`'s, median pass; above 1
means `libav-mixed` is faster. With N grabs at once, a grab's time includes its wait for the hardware.

| Codec, class | Files, 12600KF / 8500T | 12600KF, 6 / 3 threads | 8500T, 6 / 3 threads |
|---|---|---|---|
| AV1 1080p | 18 / - | 1.46 / 1.06 | |
| AV1 720p | 4 / - | 1.98 / 1.08 | |
| AV1 above 1080p | 4 / - | 1.46 / 1.00 | |
| AV1 under 720p | 1 / - | 1.62 / 0.71 | |
| H.264 1080p | 7 / 8 | 3.14 / 1.25 | 2.54 / 1.11 |
| H.264 720p | 6 / 6 | 4.01 / 1.63 | 2.16 / 1.03 |
| H.264 under 720p | 1 / 5 | 9.30 / 1.99 | 4.53 / 1.48 |
| H.264 interlaced 1080i, software in both | 4 / 3 | 0.97 / 1.04 | 0.97 / 1.02 |
| HEVC 1080p | 3 / 3 | 3.09 / 1.16 | 1.48 / 0.96 |
| HEVC above 1080p | 2 / 2 | 1.37 / 0.98 | 0.74 / 0.87 |
| HEVC 10-bit 4K | 1 / 1 | 0.58 / 1.31 | 0.38 / 0.98 |
| MPEG-2 1080p | 1 / 1 | 5.26 / 2.43 | 2.40 / 1.40 |
| MPEG-2 under 720p | - / 2 | | 2.26 / 1.29 |
| MPEG-2 interlaced, under 720p | 1 / 1 | 3.53 / 2.39 | 1.84 / 1.12 |
| VP9 1080p | 1 / 1 | 1.79 / 1.52 | 1.21 / 0.94 |
| WMV3 under 720p | 1 / 1 | 23.8 / 3.58 | 5.22 / 1.18 |
| All | 55 / 34 | 1.68 / 1.13 | 1.35 / 1.04 |

- At 6 threads `libav-mixed` makes keyframe thumbnails 1.6x faster than hardware first on the RTX 3070 and 1.5x on the
  UHD 630; at 3 threads 1.14x faster and level.
- On the videos software decodes, `libav-mixed` is level with software at 6 threads on both machines: 1477 against 1508 ms
  summed over the 28 on the 12600KF. At 3 threads it is level on the 12600KF and 1.2x faster on the 8500T.
- The UHD 630's hardware-first passes at 6 threads ranged 0.41-1.03 s over 20 passes, `libav-mixed`'s 0.45-0.68 s.
- Only 4K HEVC is slower through `libav-mixed`, at 6 threads: 10-bit 0.58x on the 12600KF and 0.38x on the 8500T, 8-bit
  0.74x on the 8500T. Without a free slot it decodes in software, which for the 10-bit 4K file is 1.8x slower than hardware
  first on the 12600KF and 2.8x on the 8500T.
- AV1 thumbnails on the RTX 3070, which always take a slot, are 1.5-2x faster at 6 threads with the other videos in software.

## Staged decoding: reads apart from decodes, 2026-12-18

`libav-staged` reads each video's packets for its frames on I/O threads (`readPackets`) and decodes them on decoding
threads (`decodePackets`), which never touch the file. Of N decoding threads, 2 are GPU threads; they take AV1 and, routed
`PrefersHardware`, HEVC and VP9 above 1080p or 8 bits. The CPU threads take MPEG-2 and interlaced H.264. Either kind takes
the rest, and a video the hardware fails on goes to the CPU threads. `libav-mixed` decodes as Darkroom's previews (see
[above](#hardware-decoding-capped-at-2-previews-geforce-rtx-3070-2026-12-18)).

### Warm

Every grab and pass: [the run data](measurements/video-decoding-staged-2026-12-18/README.md).

`--positions keyframe,preview --threads N`, N = 6 and 3, from the file cache after a warm-up pass; Release build, power
throttling off, pinned to the P-cores. `libav-staged` has N decoding threads and N I/O threads.
- The 12600KF with the RTX 3070, core parking off: the corpus and 6 long videos (55), 3 passes. These runs predate the
  `PrefersHardware` route: 4K HEVC went to whichever decoding thread was free.
- The 8500T with the UHD 630, in the desktop session: the corpus and 12 long videos, 34 of which decode, 3 passes.
- HEVC only: the corpus's 6 HEVC files, 5 passes; 3 of them route `PrefersHardware`: the two 4K phone clips and the
  10-bit 4K MKV.

Wall time per pass, median pass (range); CPU time per pass, the median; `libav-mixed`'s wall time over `libav-staged`'s:

| Machine, videos | Threads | Grab | libav-mixed | libav-staged | Gain |
|---|---|---|---|---|---|
| 12600KF, 55 | 6 | preview | 12.80 s (12.36-12.93), CPU 31.3 s | 11.75 s (11.45-12.19), CPU 33.8 s | 1.09x |
| 12600KF, 55 | 3 | preview | 14.48 s (14.17-15.07), CPU 16.7 s | 13.90 s (13.58-14.51), CPU 21.5 s | 1.04x |
| 12600KF, 55 | 6 | keyframe | 0.48 s (0.44-0.54), CPU 1.85 s | 0.49 s (0.42-0.54), CPU 2.03 s | 0.98x |
| 12600KF, 55 | 3 | keyframe | 0.57 s (0.57-0.58), CPU 1.32 s | 0.58 s (0.58-0.66), CPU 1.38 s | 0.98x |
| 8500T, 34 | 6 | preview | 5.40 s (4.75-6.46), CPU 22.4 s | 5.15 s (4.39-5.25), CPU 19.8 s | 1.05x |
| 8500T, 34 | 3 | preview | 6.54 s (4.93-6.61), CPU 13.2 s | 6.73 s (6.18-7.23), CPU 10.3 s | 0.97x |
| 8500T, 34 | 6 | keyframe | 0.49 s (0.49-0.59), CPU 1.93 s | 0.46 s (0.43-0.49), CPU 1.88 s | 1.07x |
| 8500T, 34 | 3 | keyframe | 0.65 s (0.63-0.66), CPU 1.43 s | 0.67 s (0.66-0.68), CPU 1.50 s | 0.97x |
| 12600KF, HEVC 6 | 6 | preview | 3.56 s (3.55-3.64), CPU 13.6 s | 1.18 s (1.10-1.25), CPU 5.7 s | 3.0x |
| 12600KF, HEVC 6 | 3 | preview | 3.21 s (0.83-3.23), CPU 3.4 s | 1.24 s (0.86-1.42), CPU 4.7 s | 2.6x |
| 12600KF, HEVC 6 | 6 | keyframe | 0.21 s (0.20-0.22), CPU 0.42 s | 0.15 s (0.13-0.17), CPU 0.16 s | 1.4x |
| 12600KF, HEVC 6 | 3 | keyframe | 0.20 s (0.08-0.21), CPU 0.27 s | 0.11 s (0.08-0.18), CPU 0.17 s | 1.8x |
| 8500T, HEVC 6 | 6 | preview | 6.09 s (6.08-6.16), CPU 19.2 s | 1.48 s (1.44-1.53), CPU 6.7 s | 4.1x |
| 8500T, HEVC 6 | 3 | preview | 5.26 s (4.28-5.31), CPU 5.6 s | 1.71 s (1.47-2.17), CPU 6.8 s | 3.1x |
| 8500T, HEVC 6 | 6 | keyframe | 0.34 s (0.32-0.36), CPU 0.62 s | 0.17 s (0.16-0.74), CPU 0.24 s | 2.0x |
| 8500T, HEVC 6 | 3 | keyframe | 0.14 s (0.12-0.33), CPU 0.24 s | 0.14 s (0.13-0.15), CPU 0.28 s | 1.0x |

- On the whole corpus, `libav-staged` is within 0.97-1.09x of `libav-mixed` on both machines; on the 8500T within the
  passes' spread.
- On the RTX 3070 at 6 threads, the AV1 previews' decodes take 22.8 s per pass in `libav-staged`, 2 at a time; their grabs
  take 45.5 s in `libav-mixed`, where AV1 takes a slot even when none is free. At 3 threads, 22.8 against 25.4 s.
- Without `PrefersHardware`, at 3 threads on the 12600KF, `libav-staged` decoded the 10-bit 4K HEVC in software and took
  29% more CPU time than `libav-mixed`.
- With it, the 4K HEVC previews wait for a GPU thread instead of decoding in software: the 6 HEVC files preview 3-4x
  faster at 6 threads, with 2.4-2.9x less CPU time. The files above 1080p, their grab times summed per pass at 6 threads,
  `libav-mixed` / `libav-staged`: 8-bit 5.05 / 1.75 s on the 12600KF and 8.98 / 1.78 s on the 8500T; 10-bit 3.56 / 1.18
  and 6.09 / 1.41 s. A `libav-staged` grab's time includes its wait for a decoding thread.

### Cold from the 8500T's HDD

Every grab and pass: [the run data](measurements/video-decoding-staged-cold-8500t-2026-12-18/README.md).

`--cold --evict` with `--remount`, 2 passes, previews and keyframe thumbnails; Release build, power throttling off, all 6
cores, in the desktop session, the disk idle before each run. The inputs were copied onto a fixed-size VHDX on the HDD,
which `scripts/cold_volume.ps1 -Remount` remounts read-only in place of each purge of the file cache:
- short: the corpus's 22 files that are not AV1;
- long: the 12 videos of 16-57 min of the [earlier cold runs](#cold-previews-and-thumbnails-drive-cache-evicted-uhd-graphics-630-2026-12-18).

`libav-mixed` runs on 1 and 2 threads, a serial run's wall time the summed grab times; it always finds a free hardware
slot. `libav-staged` runs on 2 GPU threads, 1 CPU thread and 1 I/O thread.

Wall time per pass, the mean of 2 (range); the gain of `libav-staged` over `libav-mixed` on 1 and 2 threads:

| Set | Grab | libav-mixed, 1 thread | libav-mixed, 2 | libav-staged | Gain over 1 / 2 |
|---|---|---|---|---|---|
| short (22) | preview | 13.88 s (13.32-14.44) | 8.93 s (8.42-9.45) | 7.32 s (7.27-7.38) | 1.90x / 1.22x |
| long (12) | preview | 6.58 s (6.18-6.98) | 3.70 s (3.58-3.82) | 2.51 s (2.50-2.53) | 2.62x / 1.47x |
| short (22) | keyframe | 3.33 s (3.03-3.64) | 2.67 s (2.11-3.22) | 1.75 s (1.65-1.85) | 1.90x / 1.53x |
| long (12) | keyframe | 1.67 s (1.40-1.94) | 1.55 s (1.38-1.73) | 1.43 s (1.41-1.45) | 1.17x / 1.08x |

CPU time per pass, the mean, `libav-mixed` on 1 / 2 threads / `libav-staged`: short previews 4.5 / 4.8 / 9.3 s, long
previews 0.8 / 0.8 / 2.2 s, short keyframes 1.17 / 1.23 / 1.37 s, long keyframes 0.28 / 0.29 / 0.32 s.

- `libav-staged`'s I/O thread read 59-100% of each pass: summed reads of 4.32 s in the short previews' 7.32 s pass,
  2.50 s in the long previews' 2.51 s, 1.50 s and 1.43 s for the keyframes. The median wait for a decoding thread was 0.
  Not run with 2 I/O threads.
- No read stalled: the slowest `libav-mixed` grab took 1.6 s, the slowest `libav-staged` read 0.64 s.
- With the system-wide purge of the file cache in place of the remount, single reads in the same set of runs stalled for
  4-21 s, in different files each pass; those runs are not recorded.

### On the dispatcher, 2026-12-19

Every grab and pass: [the run data](measurements/video-decoding-dispatcher-8500t-2026-12-19/README.md).

`libav-staged` moved into the apps as `VideoDecoding`'s dispatcher: reads on the I/O pool, decodes on 2 GPU threads and CPU pool
tasks. The 8500T with the UHD 630, the inputs and conditions of its warm runs above; `--threads N` sets N - 2 CPU tasks and a
window of N. The inputs are on the HDD, so the I/O pool reads them on its one serial worker, as the apps do; the prototype
read on N threads. The same build ran twice; a build for this test only, with that worker count raised to 2, ran once. Wall
time per pass, median pass (range):

| Videos | Threads | Grab | Prototype, 2026-12-18 | 1 reader | 1 reader, again | 2 readers |
|---|---|---|---|---|---|---|
| 34 | 6 | preview | 5.15 s (4.39-5.25) | 5.97 s (4.43-6.78) | 5.21 s (4.23-6.31) | 5.17 s (5.13-5.38) |
| 34 | 3 | preview | 6.73 s (6.18-7.23) | 7.33 s (6.26-7.60) | 7.71 s (4.98-8.12) | 5.64 s (5.31-6.12) |
| 34 | 6 | keyframe | 0.46 s (0.43-0.49) | 0.53 s (0.53-0.54) | 0.63 s (0.63-0.71) | 0.50 s (0.49-0.59) |
| 34 | 3 | keyframe | 0.67 s (0.66-0.68) | 0.79 s (0.68-0.82) | 0.76 s (0.75-0.82) | 0.69 s (0.68-0.71) |
| HEVC 6 | 6 | preview | 1.48 s (1.44-1.53) | 1.54 s (1.50-1.96) | 1.59 s (1.57-1.92) | 1.96 s (1.52-1.98) |
| HEVC 6 | 3 | preview | 1.71 s (1.47-2.17) | 1.63 s (1.46-2.02) | 1.66 s (1.60-2.12) | 1.99 s (1.46-2.11) |
| HEVC 6 | 6 | keyframe | 0.17 s (0.16-0.74) | 0.12 s (0.11-0.13) | 0.12 s (0.11-0.13) | 0.13 s (0.12-0.14) |
| HEVC 6 | 3 | keyframe | 0.14 s (0.13-0.15) | 0.15 s (0.12-0.17) | 0.12 s (0.12-0.13) | 0.13 s (0.12-0.14) |

The HEVC set again, 1 and 2 readers alternating, 3 runs each; the mean of the runs' median passes, 1 / 2 readers: previews
1.79 / 1.79 s at 6 threads and 1.80 / 1.75 s at 3, keyframes 0.13 / 0.14 s and 0.12 / 0.13 s. With either count the preview
passes take about 1.5 s or about 1.95 s, and a run's median lands on either.

- With 1 reader, keyframe thumbnails take 1.13-1.37x the prototype's time in both runs; previews vary from run to run. With 2
  readers, both are within 9% of the prototype or faster, and the HEVC set is level with 1 reader.
- Reads summed per pass at 6 threads, 1 reader / prototype: keyframes 0.48 / 0.54 s, in a 0.53 s pass on the one worker;
  previews 1.23 / 0.74 s. Per keyframe grab, the median wait for a decoder is 0.1 ms with 1 reader, 2.6 ms with 2, 16.5 ms in
  the prototype. The next section splits the reads.
- The previews' reads take 25.4 ms per grab, the median, against 7.4 ms: they read the stream info, which decodes packets,
  on the I/O worker.
- A first run on the 12600KF, with the GPU busy with other work, is not recorded.

### The read stage and the codec parser, 2026-12-19

Every grab, pass and read: [the run data](measurements/video-decoding-parser-route-2026-12-19/README.md).

A build timing each step of `readPackets` ran the warm runs above and the cold set of the previous part on the 8500T. Per pass,
timed grabs only: the reads summed, the pass's wall time, the reads' CPU time, and `avformat_find_stream_info`'s wall time.

| Run | Grab | Reads | Pass | Reads' CPU | Stream info |
|---|---|---|---|---|---|
| warm, 6 threads | keyframe | 0.48 s | 0.63 s | 0.50 s | 0.39 s |
| warm, 3 threads | keyframe | 0.48 s | 0.74 s | 0.51 s | 0.38 s |
| warm, 6 threads | preview | 1.14 s | 6.10 s | 1.05 s | 0.82 s |
| warm, 3 threads | preview | 0.96 s | 6.97 s | 1.02 s | 0.70 s |
| cold short, 3 threads | keyframe | 1.48 s | 1.66 s | 0.39 s | 0.62 s |
| cold long, 3 threads | keyframe | 1.41 s | 1.41 s | 0.21 s | 0.62 s |
| cold short, 3 threads | preview | 5.34 s | 6.10 s | 0.97 s | 1.07 s |
| cold long, 3 threads | preview | 3.30 s | 3.32 s | 0.35 s | 0.88 s |

- Warm, the reads' wall time equals their CPU time in every step: the worker waits on nothing but its own work. The stream
  info is 72-81% of it. It runs on every preview read, and on keyframe reads of every container but MP4 and MOV.
- Cold, the one worker is busy 88-100% of the pass; CPU is 11-26% of its time, the stream info 46-77% of that CPU. The stream
  info's wall time exceeds its CPU time cold: it reads past what the frames need.

`VideoDecoding` then skipped the stream info for fractions in MP4, MOV, Matroska, WebM, ASF and AVI, taking the route's
inputs from FFmpeg's codec parser. The same routes as with the stream info for all 49 files of the 12600KF's corpus;
durations within 1 ms for 46, 1.4-21 ms shorter for 3 MP4s. Wall time per pass, median pass (range); on the 8500T against
the build before, its three warm runs (two from the previous part) and one cold:

| Machine | Run | Grab | Before | Parser |
|---|---|---|---|---|
| 8500T | warm, 6 threads | preview | 5.21-6.10 s | 4.79 s (4.44-4.84) |
| 8500T | warm, 3 threads | preview | 6.97-7.71 s | 7.48 s (5.52-8.54) |
| 8500T | warm, 6 threads | keyframe | 0.53-0.63 s | 0.58 s (0.50-0.58) |
| 8500T | warm, 3 threads | keyframe | 0.74-0.79 s | 0.79 s (0.71-0.82) |
| 8500T | cold short | preview | 6.10 s (5.40-6.80) | 6.51 s (5.58-7.43), 5.45 s (5.37-5.52) |
| 8500T | cold long | preview | 3.32 s (2.98-3.66) | 2.98 s (2.87-3.10), 2.86 s (2.65-3.08) |
| 8500T | cold short | keyframe | 1.66 s (1.65-1.67) | 1.95 s (1.89-2.02), 1.67 s (1.57-1.77) |
| 8500T | cold long | keyframe | 1.41 s (1.39-1.44) | 1.65 s (1.51-1.79), 1.59 s (1.34-1.84) |
| 12600KF | 6 threads | preview | 11.75 s (11.45-12.19), prototype | 12.18 s (12.10-12.33) |
| 12600KF | 3 threads | preview | 13.90 s (13.58-14.51), prototype | 14.24 s (13.71-14.30) |
| 12600KF | 6 threads | keyframe | 0.49 s (0.42-0.54), prototype | 0.47 s (0.37-0.49) |
| 12600KF | 3 threads | keyframe | 0.58 s (0.58-0.66), prototype | 0.61 s (0.49-0.71) |
| 12600KF | HEVC 6, 6 threads | preview | 1.18 s (1.10-1.25), prototype | 0.83 s (0.83-0.86) |
| 12600KF | HEVC 6, 3 threads | preview | 1.24 s (0.86-1.42), prototype | 0.83 s (0.82-0.87) |

- Warm on the 8500T, the reads per pass drop from 0.47-0.50 to 0.34-0.35 s for keyframes and from 0.96-1.26 to 0.50-0.54 s
  for previews; a preview's median read from 24-26 to 6-7 ms. Of the warm passes, only the 6-thread previews are faster.
- Cold, the previews' reads drop from 5.35 to 4.35-4.43 s per pass (short) and from 3.30 to 2.85-2.97 s (long). The keyframe
  passes of the two parser sessions differ by up to 17%. Reads of the containers that keep the stream info moved by as much
  (the VOBs' 0.83 against 1.14 and 0.95 s per pass), those that dropped it fell (Matroska 0.24 against 0.15 and 0.17 s, WebM
  0.12 against 0.06 and 0.08 s).
- The slowest cold keyframes are hardware decodes in pass 1, 340-510 ms; the same files take 12-25 ms in pass 2. Cold short
  previews of the "either" route decode in 863 ms on a CPU task and 407 ms on the hardware, the medians.
- The 12600KF's inputs are on NVMe, read by the I/O pool's 6 workers: level with the prototype except the HEVC set's previews.

### Decoder threads in bundle decodes, 2026-12-19

Every grab and pass: [the run data](measurements/video-decoding-decoder-threads-2026-12-19/README.md).

Bundle decoders open with `thread_count` 0: FFmpeg's automatic count of slice threads, min(cores + 1, 16, height / 16), created at
every open. A test build set it to 1. Previews only; wall time per pass, median pass (range), and the process's CPU time per pass:

| Machine | Decoders | Automatic | One thread | CPU, automatic | CPU, one |
|---|---|---|---|---|---|
| 8500T | warm, 2 GPU + 5 CPU | 4.87 s (4.71-5.59), 5.41 s (4.93-5.58) | 7.28 s (5.91-7.78), 7.11 s (5.56-7.77) | 21.8, 23.1 s | 25.2, 23.0 s |
| 8500T | warm, 2 GPU + 1 CPU | 6.08 s (6.02-6.09) | 7.28 s (5.40-7.54) | 11.2 s | 9.1 s |
| 8500T | cold short, 2 GPU + 5 CPU | 6.42 s (6.05-6.79) | 6.80 s (6.79-6.82) | 19.3 s | 20.4 s |
| 8500T | cold long, 2 GPU + 5 CPU | 2.89 s (2.83-2.95) | 2.81 s (2.71-2.91) | 2.7 s | 2.8 s |
| 12600KF | 2 GPU + 12 CPU | 12.68 s (12.40-12.87), 12.54 s (12.40-13.00) | 12.32 s (12.30-12.52), 12.37 s (12.35-12.42) | 28.7, 29.0 s | 24.9, 23.7 s |
| 12600KF | 2 GPU + 4 CPU | 12.56 s (12.53-12.60) | 12.49 s (12.48-12.50) | 26.0 s | 22.4 s |
| 12600KF | 2 GPU + 1 CPU | 13.60 s (13.42-13.88) | 14.05 s (13.99-14.96) | 19.8 s | 16.1 s |

- 8500T warm, software decodes, median per preview, automatic against one thread: `BBB_1080_10s_h265` 2.07 against 5.48 s,
  `BBB_1080_10s_vp9` 1.17 against 2.94 s, `PE2_Leopard_1080` (H.264) 0.91 against 1.76 s. The two slowest H.264 files are
  1.1-1.3x slower with automatic threads. With one thread, the HEVC file is every pass's slowest grab.
- FFmpeg runs slice threads for HEVC only with WPP or several slices or tiles, for VP9 with tile columns, for H.264 with
  several slices per frame; which of these files have them is unverified.
- 12600KF: the AV1 files decode on the RTX 3070, 22.6 s per pass summed over the 2 GPU threads. One thread saves 13-19% of
  the CPU time at the same wall time.

The same with `cpuThreadPool` hard-coded to one worker more than the apps' logical processors - 1, each pool size its own
build, alternating. Wall time per pass, every pass, in seconds:

| Machine | CPU tasks | Automatic | One thread |
|---|---|---|---|
| 8500T, warm | 5 (the apps') | 6.28, 4.80, 6.68, 5.54, 4.82, 4.31 | 6.09, 5.91, 5.84, 7.88, 5.84, 6.65 |
| 8500T, warm | 6 | 6.46, 6.53, 6.61, 5.05, 5.32, 6.87 | 6.38, 7.85, 5.59, 6.36, 6.04, 8.49 |
| Pi 4, 22 videos | 3 (the apps') | 43.24, 48.77 | 49.05, 49.87 |
| Pi 4, 22 videos | 4 | 42.15, 43.57 | 38.54, 39.55 |

- 8500T: 6 workers are no faster with either setting. With automatic threads the slowest single-slice H.264 decodes take
  5.4-6.1 s against 4.0-4.7 s with 5 workers.
- 8500T: a pass's wall time follows where `BBB_1080_10s_h265` decodes. With one thread, a pass in which it decodes in
  software takes 5.8-7.1 s for that grab alone; in passes where it decodes on the GPU, one thread is close to automatic.
- Pi: every decode is in software. 4 workers with one thread are the fastest, 0.79-0.91x the apps' setup. One run per cell.
- 8500T, 5 workers, automatic threads: 3.6-4.7 of the 6 cores busy (CPU time over wall time), and the slowest preview,
  a single-slice H.264 file on a CPU task, takes 0.65-0.97x its pass's wall time. One thread lengthens the slowest preview
  whenever `BBB_1080_10s_h265` decodes in software.
- Pi: 2.7-3.3 of the 4 cores busy with 3 workers, 3.7-3.8 with 4 workers on one thread, 3.4-3.5 with 4 workers on automatic
  threads; 134-148 s of CPU time per pass in every setting.

## ffmpeg's process start

`ffmpeg -version` and a 16x16 synthetic frame, one process per run; 2 warm-up runs, then 3 passes of 10 runs per case in
random order; the pass medians agree within 2%.

| | i5-12600KF, n9.1 static build | Raspberry Pi 4, the distribution's 7.1.5 |
|---|---|---|
| `-version` | | 255 ms |
| A synthetic frame | 17 ms | 261 ms |

- The Pi's ffmpeg links 213 shared libraries. `perf` puts 95% of the user-space CPU time of `ffmpeg -version` in the
  dynamic loader, which resolves about 45,000 relocations.

## ffmpeg's hardware decoding cost, i5-12600KF

One ffmpeg process per run, decoding the first video frame to the `null` muxer, without audio, subtitle and data
streams. Pinned to the P-cores, power throttling off in each ffmpeg process; 2 warm-up runs, then 3 passes of 10 runs
per case in random order; the pass medians agree within 2%. Median ms:

| Case | Software | `-hwaccel dxva2` | `-hwaccel d3d11va` |
|---|---|---|---|
| A 16x16 synthetic frame, the device only created (`-init_hw_device`) | 17 | 117 | 112 |
| WMV3 320x200 | 21 | 142 | 147 |
| H.264 1080p (Big Buck Bunny; 131 ms in the benchmark, scaled to a BMP) | 121 | 204 | 203 |
| HEVC 10-bit 4K | 263 | 202 | 224 |

- Creating the GPU device costs about 100 ms per process with either API; `-hwaccel auto` picks `dxva2`.
- Hardware decoding saves about 15 ms on the H.264 1080p frame and about 160 ms on the HEVC 10-bit 4K frame.
- Leaving the ffmpeg process's power throttling at its default changes nothing: 17.0 vs 17.0 ms for the synthetic
  frame, 143.1 vs 143.2 ms for the WMV with `dxva2`.

## The probe's two steps, 2026-12-17

`--stream-info` over the 49 videos, on the 12600KF and the 8500T. Conditions:
- Release build, power throttling off; the 12600KF pinned to its P-cores.
- Warm: the 12600KF read from the file cache, the 8500T from a RAM disk.
- 5 timed passes after an untimed pass.
- Pass spreads up to 20% (12600KF) and 33% (8500T) for steps over 2 ms; below 1 ms, up to 81%.

Means over the files of the per-file medians, ms:

| Container / codec | Files | open, 12600KF | info, 12600KF | open, 8500T | info, 8500T |
|---|---|---|---|---|---|
| MOV/MP4 AV1 | 27 | 0.36 | 0.46 | 0.68 | 0.73 |
| MOV/MP4 HEVC | 5 | 0.27 | 0.51 | 0.50 | 0.80 |
| MOV/MP4 H.264 | 10 | 0.32 | 18.1 | 0.59 | 26.6 |
| MKV H.264 | 1 | 0.20 | 29.1 | 0.38 | 42.5 |
| MKV HEVC 10-bit 4K | 1 | 0.19 | 2.07 | 0.35 | 3.43 |
| WebM VP9 | 1 | 0.14 | 36.6 | 0.25 | 51.1 |
| MPEG-TS H.264 (AVCHD) | 2 | 0.17 | 48.3 | 0.29 | 71.0 |
| MPEG-TS MPEG-2 | 1 | 0.21 | 7.64 | 0.36 | 14.9 |
| ASF WMV3 | 1 | 0.19 | 1.51 | 0.34 | 2.41 |
| All | 49 | 0.32 | 7.53 | 0.59 | 11.1 |

open: `avformat_open_input`. info: `avformat_find_stream_info`.

- `avformat_find_stream_info` is nearly all of the probe. Its cost sits in H.264, VP9 and the transport streams.
- Both machines report the same changed values for every file.
- No file keeps every value `VideoDecoding` reads. On all 49, the call fills in the profile and the pixel format.
- In the MOV/MP4 files, the call leaves the extradata, the size, the time base, the start time, the stream's duration and the stream's
  frame rates unchanged, with two exceptions: the iPhone 4 MOV's `r_frame_rate` and the HEVC Big Buck Bunny's
  `video_delay`. It changes the format's duration and codec-level fields: `level`, `field_order`, `bits_per_raw_sample`,
  `chroma_location`, the codec's `framerate` and sample aspect ratio, and for AV1 the guessed sample aspect ratio.
- In the transport streams, the size and the extradata are known only after the call.

`--stream-info-limits` on the 12600KF, same conditions; each file timed with and without the limits. Means over the 49
files of the per-file medians, ms, and the files whose values match the call without limits:

| Limits | Without | With | Match |
|---|---|---|---|
| `fps_frames=0` | 7.42 | 6.09 | 46 |
| `analyze_ms=500` | 7.46 | 6.72 | 47 |
| `analyze_ms=200` | 7.35 | 6.18 | 47 |
| `analyze_ms=100` | 7.40 | 5.70 | 45 |
| `analyze_ms=100,fps_frames=0` | 7.43 | 5.37 | 43 |

- For 7 of the 10 H.264 MP4s the call takes 9-46 ms with or without any of the limits, within 1 ms; for the H.264 MKV and
  the VP9 WebM, 29 and 36 ms, within 2 ms.
- The one H.264 MP4 that gains with its values intact: the Samsung phone's 1920x888 clip, 26-27 against 15 ms at `analyze_ms=100`, with
  or without `fps_frames=0`.
- The other two H.264 MOVs gain only with values changed. At every `analyze_ms` the Canon 6D MOV and the iPhone 4 MOV drop
  to 0.1-0.6 ms with the profile, the pixel format and the field order unknown.
- At `fps_frames=0` the AVCHD file drops from 67 to 19 ms with a different `avg_frame_rate`.
- Beyond H.264, only the MPEG-2 M2TS gains with its values intact: 6.6 against 1.9-2.2 ms at `analyze_ms` 200 or 100.

### Skipping it for MP4 and MOV, 2026-12-17

`VideoDecoding` before and after it skips `avformat_find_stream_info` for MP4 and MOV, two builds of the benchmark. Conditions:
- Release builds, power throttling off; the 12600KF pinned to its P-cores.
- Warm: the 12600KF read from the file cache, the 8500T from a RAM disk.
- Per machine, the two builds alternate, two runs each; each run has 3 timed passes after a warm-up pass.
- The 8500T ran libav only: in an ssh session, DXVA2 creates no device.
- On the 12600KF, an AnyDesk process was running, its window closed.

The output is unchanged:
- Every saved thumbnail is byte-identical: 142 per run on the 12600KF, 44 on the 8500T. Frame times, decoders and errors match.
- `--oscillation --save-frames`, 12600KF: all 98 preparations give the same middle frames, frame counts and cache bytes.

H.264 MP4/MOV, 10 files; means over the files of the per-file medians over both runs, ms:

| Machine, method, position | Before | After |
|---|---|---|
| 12600KF, libav, first frame | 38.8 | 21.2 |
| 12600KF, libav, keyframe | 38.3 | 20.5 |
| 12600KF, libav-hw, first frame | 35.2 | 18.5 |
| 12600KF, libav-hw, keyframe | 34.9 | 18.0 |
| 8500T, libav, first frame | 57.4 | 31.7 |
| 8500T, libav, keyframe | 56.6 | 31.0 |

- The other codecs and containers stay within 2.2 ms per method and position, with these exceptions on the 12600KF's
  libav-hw, all files that open the same way in both builds and that DXVA2 does not refuse:
  - The HEVC 10-bit 4K MKV: 42-65 ms per pass before, two clusters, and 62-68 ms after.
  - The VP9 WebM's keyframe: 0.3 and 6.6 ms slower in the two runs.
  - The AVCHD keyframe: slow in one of the two runs before.
- AV1 MP4 on libav-hw: 0.3-0.4 ms slower over both runs; the skipped call took 0.46 ms.
- The iPhone 4 MOV, which DXVA2 refuses: 29.0 against 8.7 ms on libav-hw, 28.5 against 7.1 ms on libav. The declined
  hardware attempt and the file's reopen cost it 1.6 ms.

The 8500T's libav-hw, DXVA2 on the UHD 630, the same two builds in the desktop session ([every grab](measurements/stream-info-skip-2026-12-17/README.md)): `--threads 1` and `--threads 6`,
from a RAM disk, two runs per build and thread count, alternating, 3 timed passes after a warm-up pass. 48 files: the
original interlaced AVCHD is left out, since it crashes both builds at 6 threads (see
[Failures and wrong images](#failures-and-wrong-images)).
- Every saved thumbnail is byte-identical across the 8 runs: 42 per run. Frame times match; decoders too, except AV1's.
- AV1, which the UHD 630 refuses and Qt's FFmpeg cannot decode in software, fails in both builds with another decoder
  and message. Before, 2 of the 54 AV1 grabs per run reached the device; the others skipped the remembered refusal and
  failed in software ("the decoder rejected a packet: Function not implemented"). After, each attempts the device and
  reports "the device refused the stream".

| H.264 MP4/MOV, 10 files, mean of the per-file medians over both runs, ms | Before | After |
|---|---|---|
| 1 thread, first frame | 41.7 | 15.7 |
| 1 thread, keyframe | 41.2 | 14.7 |
| 6 threads, first frame | 86.4 | 62.4 |
| 6 threads, keyframe | 81.5 | 64.0 |

- The other files at 1 thread: within 2.9 ms. At 6 threads, single files range from 28 ms faster to 64 ms slower.

#### Edge cases checked

"The same" below means, for every grab of the file, both builds gave byte-identical thumbnails and the same frame time,
decoder and error. Grabs: libav and libav-hw, first frame and keyframe at or before 10%; on the 8500T libav only. Where
the oscillation cache is listed, `--oscillation --save-frames` also gave the same middle frame, frame count and cache
bytes per method. "Codec-level fields only": `--stream-info` found the call changing only the profile, pixel format,
level, field order, bits per raw sample, chroma location, codec frame rate, codec sample aspect and the format's duration.

The corpus's 42 MP4 and MOV files (27 AV1, 10 H.264, 5 HEVC), all skipping the call: the same on both machines and in
the oscillation cache, each case below included.
- `moov` at the end of the file: the 4 phone HEVC MP4s and the iPhone 4 MOV.
- Rotated by a display matrix: the 2 phone HEVC 4K MP4s, a quarter turn.
- Coded size larger than the display size: the 4 H.264 1080x1920 MP4s (coded 1088 wide), the H.264 1920x888 MP4 (coded
  896 high), the 2 HEVC 2336x1080 MP4s (coded 1088 high).
- Above 1080p: 3 AV1 2160x3840, 1 AV1 1440x2160, the 2 HEVC 4K; under 720p: 1 AV1 576x1024.
- A stream the device refuses: the iPhone 4 MOV's H.264 Baseline on DXVA2. The refusal key now comes from `get_format`;
  the refusal is logged once, and every grab decodes in software.
- Other tracks: the Canon 6D MOV has PCM audio and a timecode track; 38 others an AAC track; the 3 Big Buck Bunny MP4s
  only the video.
- Sample entry tags: `avc1`, `hvc1`, `hev1` (the HEVC Big Buck Bunny, its parameter sets in the `hvcC` only) and `av01`.
  The H.264 Big Buck Bunny, tagged `avc1`, also repeats its SPS and PPS in the first keyframe.
- AV1, where the call also changes the stream's sample aspect: the thumbnail takes the decoded frame's.
- The HEVC Big Buck Bunny, where the call also changes `video_delay`: the decoder starts without it.

The corpus's other 7 files (3 MKV, 2 AVCHD and 1 MPEG-2 MPEG-TS, 1 ASF) take the call as before: the same on both
machines and in the oscillation cache, with the refusal key taken from `get_format` instead of the stream.

The refusal key's values: in `get_format`, on DXVA2, the decoder's profile, software pixel format and size equal the
stream's after the call, for all 49 files and 6 codecs (AV1, H.264, HEVC, MPEG-2, VP9, WMV3). Without the call, on the
MP4s, the profile is known there too, never `AV_PROFILE_UNKNOWN`.

Made with ffmpeg 9.1 from the H.264 Big Buck Bunny, 1920x1080 at 60 fps, 10 s, and for the second track a 720x1280
H.264 clip; 12600KF, the oscillation cache included:
- `avc3` sample entry with SPS and PPS in the packets: `h264_mp4toannexb` to a raw stream, remuxed with `-tag:v avc3`;
  presentation and decode times are equal in it. Codec-level fields only, plus `video_delay`. The same. ffmpeg also
  writes the parameter sets into the `avcC`; an `avc3` file without them there was not made.
- Fragmented MP4, first fragment in the `moov`: `-movflags frag_keyframe`. Codec-level fields only. The same.
- Fragmented MP4, empty `moov`: `-movflags frag_keyframe+empty_moov`. Beyond the codec-level fields, the call also sets
  `video_delay`, `r_frame_rate` and the start time, from unset or 0 to 0.033 s. Same thumbnails, frame times 33 ms later;
  the oscillation interval 2 frames off, the same frame count. Accepted (the user's decision, 2026-12-17).
  - Its stream duration is known without the call, though `mvhd`, `tkhd` and `mdhd` give none. A copy with the `mfra`
    (fragment index) renamed to `free`, thumbnails only, behaves the same: no missing duration, same thumbnails, the
    same offset. With the
    `moov` durations at 0 and no `mfra`, the fragments are the only source of the duration left in the file, so a
    complete fragmented file could not be made to lack one this way.
- Two video tracks, the 720x1280 one first, then the 1080p one first: `-map` both, stream copy. The same track picked
  with and without the call; the same.
- A cover image as an attached picture next to the video: `-disposition:v:1 attached_pic`. The same stream picked with
  and without the call; the same.
- Motion JPEG in MOV, no extradata: `-c:v mjpeg`. Takes the call; the same.
- An edit list that starts mid-GOP: `-ss 1.3` before `-i`, stream copy. Codec-level fields only. The same.

Timings of these files, medians over 3 passes and both positions, ms: the H.264 ones 108-117 before and 62-65 after on
libav, 76-84 and 27-32 on libav-hw; the mid-GOP edit list one 418 and 373, 349 and 270.

Not covered: a fragmented recording cut off inside a fragment, which may lack a duration: a tile would then fall back
to the first frame.

## Failures and wrong images

- System thumbnailer, Windows: no thumbnail for any AV1 file or for the MPEG-2 M2TS. The anamorphic AVCHD and the WMV come
  out at their stored aspect: the sample aspect ratio is ignored.
- System thumbnailer, Pi: the interlaced AVCHD takes 7.4-10 s; once it reached the 10 s limit and was killed.
- Qt with hardware decoding first, Pi: no frame for any AV1 file. Qt picks FFmpeg's hardware-only `av1` decoder through a
  Vulkan device without video decoding, then reports no error. The exact seek in the AVCHD file times out with
  `h264_v4l2m2m`.
- Qt software, Pi: the HEVC 10-bit 4K frames arrive with a null `toImage()`.
- ffmpeg-hw, Pi: AV1 fails; FFmpeg's `av1` decoder has no software path.
- libav: AV1 fails; Qt's FFmpeg has no software AV1 decoder. The decoder rejects every packet, and in these runs the
  grab read the whole file before it failed: from the HDD, its time grew with the file's size at about 90 MB/s, 650 ms
  for 59 MB. `VideoDecoding` now stops at the first rejection that means the decoder cannot decode the stream.
- libav-hw, the 8500T: AV1 fails as in software; its UHD 630 has no AV1 decoder.
- System thumbnailer, the 8500T: no thumbnail for any of the 27 AV1 MP4s, extracting without storing, with or without
  the AV1 Video Extension (2.0.35) installed, run from an ssh session or the desktop session. The `.mp4` thumbnail
  provider there is shell32's Property Thumbnail Handler. A probe in both COM apartments got `WTS_E_FAILEDEXTRACTION`
  from `IThumbnailCache` (storing or not) and `IShellItemImageFactory`, and `E_NOTIMPL` from the provider itself; an
  H.264 MP4 got a thumbnail from each. Explorer showed thumbnails for 18 of the 27 once, right after Movies & TV was
  installed; a fresh copy of one of those 18 then got none in Explorer either.
- libav-hw, Windows: the iPhone 4 H.264 MOV decodes in software at every position.
- libav-hw, Windows: the keyframe grab of the interlaced AVCHD sometimes crashed in `avcodec-63.dll` (access violation):
  2 of 3 runs of 200 grabs; libav in software 0 of 3. After the seek, every grab logged about 9 missing-reference errors,
  in software too, and returned the frame at 3.36 s.
  - `VideoDecoding` then decoded H.264 in software: 1,000 grabs, no crash. It now decodes progressive H.264 in hardware again.
  - Other codecs start decoding at a keyframe packet. Skipping H.264 packets the same way fails on this file: H.264's
    parser flags only IDR and recovery-point pictures, and FFmpeg takes the packet key flag from the parser.
  - Skipping non-intra pictures in the decoder (`skip_frame`) also stopped the crash, but delays the first output:
    skipped pictures do not count toward the decoder's reordering delay.
  - The 8500T's UHD 630 on DXVA2, 2026-12-17, the whole corpus with `--threads 6`: 12 of 20 runs crashed at the same
    offset in `avcodec-63.dll`, before and after the stream-info skip. With this file left out: 0 of 10 runs; with only
    its MBAFF re-encode added back: 0 of 10; this file alone: 0 of 10. With `--threads 1`, 1 of 14 whole-corpus runs
    crashed. A build that decodes interlaced H.264 in software, as `VideoDecoding` now does: 0 of 10, the
    final code another 0 of 10.
- Rotation: every method returns the rotated clips upright on both machines.
- Black images: the MPEG-2 sample at every position and the WMV's first frame, from every method, which points to the
  content.

## Findings

1. ffmpeg's cheapest grabs take 30-50 ms on the 12600KF and 290-440 ms on the Pi, one new process each. Starting the
   process alone takes 17 ms and 255-261 ms respectively, most of it on the Pi in the dynamic loader.
2. Hardware decoding rarely pays for one frame:
   - ffmpeg-hw is slower than ffmpeg-sw except for HEVC 10-bit 4K on both machines and HEVC on the Pi.
   - On the 12600KF, Qt in software beats Qt with hardware decoding for H.264, MPEG-2, VP9 and WMV3. Hardware wins for
     HEVC 10-bit 4K, and for HEVC at the exact position.
   - On the Pi, Qt's hardware HEVC (`drm`) is the fastest path for HEVC. Its hardware H.264 (`h264_v4l2m2m`) takes about
     0.5 s per frame, twice its software decoder.
3. On the 12600KF, ffmpeg-sw and Qt with hardware decoding first tie at about 54 ms for a first frame; Qt in software is
   faster still for the non-AV1 files.
4. On the Pi, Qt's faster mode per codec makes the first frame 2-10x faster than ffmpeg-sw: software for AV1 and H.264,
   hardware for HEVC. At the exact position the lead shrinks to 1.4x for AV1.
5. The system thumbnailer is the slowest method on the 12600KF and misses AV1 and MPEG-2 there. Its HEVC took 1.4 s at
   256 px but 0.5 s at 1024 px: unexplained. On the Pi it matches ffmpeg at 256 px.
6. Above 1080p doubles ffmpeg-sw's first-frame time on the 12600KF and nearly triples its exact seek; Qt with hardware
   decoding grows by 40%.
7. On the 12600KF, a keyframe 0.5-11 s into the video costs 1-5 ms over the first frame in the all-files medians.
   - HEVC is the exception: +40 ms with ffmpeg-sw, +19 ms with Qt in software.
   - ffmpeg-sw takes longer for the keyframe of the HEVC 10-bit 4K MKV than for the exact frame before it: 524 against
     467 ms. Qt reaches that keyframe in 124 ms. The cause is unexplored.
8. The costs of rotation and of moov at the end are not separable here: the rotated files are the only 4K 8-bit HEVC
   clips, and 4 of the 5 moov-at-end files are the phone's HEVC clips.
9. A 1024 px thumbnail costs ffmpeg and Qt at most 4% more than a 256 px one on the 12600KF; on the Pi the difference is
   within the spread. Only the system thumbnailer slows down: 1.3x on the 12600KF, 3x on the Pi.
10. On the 12600KF, libav-hw is the fastest method for the first frame and the keyframe at or before 10%: 19-20 ms over
    all files, 2.8x faster than Qt with hardware decoding first.
    - Its hardware decoding wins for HEVC (1.4x) and HEVC 10-bit (4x), ties software for H.264 and VP9, and loses 12-17
      ms for the MPEG-2 and WMV3 files.
    - Its first grab takes 145 ms, the device's creation included; the device is created once per process, against
      about 100 ms in every ffmpeg-hw process.
11. A keyframe at or before 10% costs libav no more than the first frame, except the interlaced files: 70 to 91 ms with
    libav-hw, 74 to 130 ms with libav.
12. For one frame, libav in software is as fast as Qt in software or faster: 33 against 38 ms over the non-AV1 files;
    H.264 33 against 35, HEVC 10-bit 186 against 180. Frame threads, which Qt's decoder may use (it sets `threads=auto`) and
    `VideoDecoding` does not, gain nothing for one frame.
13. At the exact position, libav in software is 2.2x slower than Qt in software: 131 against 60 ms, 690 against 231 ms
    for HEVC 10-bit. The cause is unverified; frame threading is the hypothesis. The thumbnail positions do not decode
    to an exact frame.
14. On the Pi with the AppImage's FFmpeg, libav makes a first frame 1.2x faster than Qt over all files: 117 against 145
    ms. For HEVC it is 2x faster (103 against 212 ms), above 1080p 2.4x (209 against 499 ms).
    - The system Qt's hardware HEVC took 148 ms in the noisier runs of 2026-12-08; the AppImage has no such decoder.
    - HEVC 10-bit 4K takes libav 0.8 s; Qt delivers no image for it.
15. On the Pi, the keyframe at or before 10% costs libav the same as the first frame, except MPEG-2 (54 to 75 ms) and the
    interlaced files (280 to 525 ms).
16. Read from an HDD, a first frame costs about 20 ms more than from the file cache with libav, 11 ms with Qt (the
    corpus, per-file medians). Over all files: libav-hw 42 against 19 ms, libav 54 against 33 (non-AV1), Qt 72 against 55.
17. In the 1,071-file H.264 collection, cold, libav in software beats hardware first by 14 ms per file and Qt by 2.4x:
    35, 49 and 83 ms for a first frame.
18. More than half of the collection's videos start on a black frame; the keyframe at or before 10% avoids it in all
    but 3 files, for 10 ms more per file.
19. Four threads give about 3x the grabs per second of one, in software and with hardware decoding first; each grab
    takes 10% longer, an AV1 grab on the GPU 70%.
20. From an HDD, three threads give 1.5-2.5x the grabs per second of one, two threads 1.2-1.9x; each grab takes
    1.6-1.9x longer at three. From the 8500T's 2.5" HDD, 1-4 threads give the same 5.3-8.5 grabs per second; each grab
    takes 2.6-4.4x longer at four.
21. On the Pi, reading from the SD card adds 7 ms to the median keyframe grab, 125 against 118 ms; single files add
    5-195 ms, the MPEG-2 file 164 ms.
22. On the Pi, cold from the SD card, four threads give 2.3-2.4x the grabs per second of one; a fifth adds 3-5%.
23. Cold from an NVMe SSD, a grab costs 2 ms more than from the file cache; four threads give 2.8-2.9x the grabs per
    second of one, six 3.3-3.4x, and the sixth still adds 6-9%.
24. On the Pi, swscale's Lanczos filter costs a warm keyframe grab 9-10% over `SWS_AREA`: 130 against 118 ms, 3.5-7 ms
    per source megapixel; at full size it costs the same, except for HEVC 10-bit and the anamorphic files.
    `SWS_BILINEAR` costs the same as `SWS_AREA` within 2.5% per file.
25. On the Pi, a full-size frame costs libav about as much as a 256 px thumbnail below 4K (+3 ms in the median); a 4K
    frame costs 113-123 ms more.
26. A 4-frame video preview takes 0.07-3.3 s in software on the 12600KF from one thread, the long HDD videos included;
    HEVC 10-bit 4K is the slowest. Hardware first takes 0.57x software's total from one thread, mostly gained on HEVC, and
    1.7x from 6 threads on DXVA2; only HEVC 10-bit 4K is faster in hardware at every thread count. Software's throughput
    grows to 3.7x at 6 threads; hardware first's levels off at 1.5-1.6x from 2 threads. Cold from an HDD, 2 threads give
    software 1.45x the throughput of one and hardware first 1.1x; 3 threads give both less than 2.
27. The RTX 3070's decoder engine limits hardware previews. From one thread it runs mostly busy at the low P-states' video
    clock, 630-780 MHz of 1950. From 6 threads it is saturated at P0's 1305 MHz. D3D11VA is no faster than DXVA2.
28. On the 8500T's UHD 630, hardware first makes previews 3.1x faster than software from one thread and 2-2.8x from 2-6
    threads, at 7x less CPU time; only MPEG-2 is slower in hardware. Capping the hardware decodes at 2 and decoding the rest
    in software (`libav-mixed`) adds 23% to the preview throughput at 6 threads and 30% to the first-frame grabs.
29. Cold from the 8500T's 2.5" HDD, a second thread gives previews of different videos 1.8-2.0x the throughput of one in
    software and 1.3-1.6x in hardware first, but three copies of one long video only 1.05-1.2x; keyframe thumbnails gain
    1.15-1.3x. A cold measurement must evict the drive's own read cache: after the file cache's purge alone, re-read regions
    came at nearly warm speed. One sequential 150 MiB read left the files' starts cached; 150 reads of 1 MiB at random
    offsets did not.
30. On the 12600KF with the RTX 3070, warm, capping hardware decoding at 2 previews and decoding the rest in software
    (`libav-mixed`, one slot per video) previews 1.5-1.8x faster than software first at 3-6 threads, with 1.7-2.8x less CPU
    time, and 1.4-1.45x faster than hardware first. A slot per frame instead was 1.2x slower at 3 threads.
31. Keyframe thumbnails decoded as the previews are, in hardware while one of 2 slots is free (`libav-mixed`), come 1.6x
    faster than hardware first at 6 threads on the RTX 3070 and 1.5x on the UHD 630, and 1.14x and level at 3 threads; on
    the videos software decodes, they are level with software or faster. Only 4K HEVC is slower, at 6 threads: without a
    free slot it decodes in software.
32. Reading each video's packets on I/O threads and decoding them on 2 GPU threads and the rest CPU threads
    (`libav-staged`) previews the whole corpus warm within 0.97-1.09x of `libav-mixed`. With HEVC and VP9 above 1080p or
    8 bits waiting for a GPU thread, the corpus's HEVC files preview 3-4x faster at 6 threads.
33. Cold from the 8500T's HDD, one I/O thread feeding 3 decoding threads previews 1.9-2.6x faster than `libav-mixed` on one
    thread and 1.2-1.5x faster than on two; keyframe thumbnails 1.2-1.9x and 1.1-1.5x. The I/O thread reads 59-100% of the
    time. Remounting the inputs' own volume in place of the system-wide purge of the file cache removed stalls of 4-21 s
    in single reads.
34. In the apps the dispatcher reads an HDD's files on the I/O pool's one serial worker. Warm on the 8500T, keyframe
    thumbnails take 1.13-1.37x the time of the prototype, which read on N threads; a test build with 2 serial workers came
    within 9% of the prototype or faster, HEVC level.
35. On that one worker, `avformat_find_stream_info` is 72-81% of the reads' time warm, all of it CPU; cold the worker is busy
    88-100% of the pass, mostly waiting on the disk. Taking the route's inputs from FFmpeg's codec parser in its place cuts the
    8500T's warm reads by about 30% for keyframes and 50% for previews, and the cold previews' reads by 10-19%. Faster passes:
    the warm previews at 6 threads and the cold previews in 3 of 4 runs; the rest stay within the sessions' spread.
36. Bundle decoders limited to one thread, in place of FFmpeg's automatic slice threads, make the 8500T's warm preview passes
    1.2-1.5x slower: single-threaded software decodes of HEVC and VP9 take 2.5-2.6x as long. Cold, and on the 12600KF, where
    the AV1 files decode on the GPU, the wall time stays within the spread, with 13-19% less CPU time on the 12600KF.
37. A CPU worker more than logical processors - 1 makes the 8500T's warm previews no faster. On the Pi, which decodes
    everything in software, 4 workers with one decoder thread each preview 0.79-0.91x the time of 3 workers with automatic
    threads, from one run per setting.
