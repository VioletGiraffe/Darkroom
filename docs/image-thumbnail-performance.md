# Image thumbnail performance

[← Back to the media benchmark](build.md#media-benchmark)

The time to make one image tile as Quickroom does, stage by stage, measured with `media_benchmark --images`:
`readEncodedImage` (a camera raw's embedded JPEG preview only), the decode, `makeThumbnail` (resize, sRGB conversion,
orientation) into a 256 px box. Up to 2026-12-15 the tiles decoded at full resolution, with Lanczos3 for the resize;
DCT-reduced columns from then reduce at any scale. Since 2026-12-16 the tiles decode through `decodeForBox`, still downscaled
with Lanczos3: see [The tile path since 2026-12-16](#the-tile-path-since-2026-12-16).

The raw preview numbers come from the raw's largest embedded JPEG, and "without a preview" means without a JPEG one, except
in [Smaller raw previews since 2026-12-25](#smaller-raw-previews-since-2026-12-25).

## Setups

| | Raspberry Pi 4, Debian 13 | i5-12600KF, Windows 11 | i5-8500T, Windows 10 |
|---|---|---|---|
| CPU | 4 Cortex-A72, `ondemand` governor; 1.8 GB RAM | 6 P-cores and 4 E-cores; 64 GB RAM | 6 cores, no SMT, 35 W; 32 GB RAM |
| Build | release, GCC 14, the distribution's Qt 6.8.2 | release, MSVC (VS 2026), Qt 6.12.1 | the same as the 12600KF |
| Libraries | vcpkg's LibRaw 0.22.2 and libjpeg-turbo 3.2.0 | the same | the same |
| Storage | the SD card (`mmcblk0`): Quickroom classes it as fast storage, 6 read threads | an NVMe SSD (WD SN720), fast storage, 6 read threads; a SATA HDD (Seagate ST6000VX001), slow storage, 1 read thread | the system disk, a 2.5" 5400 rpm HDD (WD10SPZX), slow storage, 1 read thread |

## Method

- A probe pass reads and decodes every file untimed; for `--threads` and `--decode-threads` it only reads the JPEGs and camera raws. 3 timed
  passes follow: warm in a new random order, or `--cold` in folder order after purging the files' cached pages.
- A cell is the median over the 3 passes. Spread of the pass medians, per kind:
  - Pi: warm and cold under 4%, DCT-reduced 1-7%.
  - 12600KF: warm 1-19%, cold 4-22%; the larger spreads come from one pass of three, slower in its decode (warm), its
    first SSD pass or one HDD pass (cold).
- Pi: every run ran under `ulimit -v 1600000` and started below 55 °C. `get_throttled` showed no current throttling at
  any 5 s sample, and the clock read 1.8 GHz while decoding. The read-only runs idle on the card, and `ondemand` then
  lowers the clock to 600-900 MHz in some samples.
- 12600KF: pinned to the 12 P-core logical processors, power throttling off, nothing else running. Core parking was on
  (the power plan let Windows park every P-core) in the read-only runs, which use at most 6 threads, and off in the
  others: see finding 22.
- 8500T: High performance power plan, power throttling off. Each round of runs started once the disk had read under
  1 MB/s and been under 5% busy for two 5 s samples in a row.
- `ResizeKernel::Area` columns: `makeThumbnail` with image-processing's Area kernel in place of Lanczos3, a temporary
  build. It has no cold runs: the kernel does not change the read.
- Bytes read: what the read calls returned; on the Pi also what the device delivered, read-ahead included
  (`/proc/self/io`).
- Per-file results are kept with the corpus, outside the repository.

## Samples

The test corpus, outside the repository: 29 camera raws, one per format variant, and 30 JPEGs.
- The raws exclude the 182 MP NEFX, which does not fit the Pi's memory. 27 have an embedded JPEG preview, 0.01-11 MB;
  2 have none and render at half size through LibRaw: a 150 MP IIQ (112 MB) and an uncompressed DNG (44 MB).
- The JPEGs: 0.5-101 MP, 4:2:0, 4:2:2, 4:4:4 and gray, 0.2-17 bits per pixel; 5 progressive, 5 with restart markers.
  Three are lossless copies of restart-marker files without the markers, and two of progressive files as baseline.

## Raspberry Pi 4, 2026-12-13

Median ms over the files' medians, per kind:

| Kind | Files | Warm | Warm, DCT-reduced | Cold |
|---|---|---|---|---|
| Raw preview | 27 | 318 | 88 | 406 |
| JPEG | 30 | 254 | 97 | 317 |
| Raw without a preview | 2 | 659 and 7,652 | same | 1,591 and 10,081 |

Selected files, ms:

| File | Source | Read | Decode | Fit | Total | DCT-reduced | Cold |
|---|---|---|---|---|---|---|---|
| 04 NEF lossless, preview | 8256x5504, 0.30 bpp | 4.0 | 496 | 176 | 676 | 114 | 751 |
| 27 DNG ProRAW, preview | 8064x6048, 1.82 bpp | 14.3 | 733 | 176 | 923 | 275 | 1,272 |
| 14 IIQ 150 MP, no preview | half size 7102x5326 | 149 | 7,351 | 152 | 7,652 | same | 10,081 |
| JPEG 01, 24 MP 4:2:2 camera | 1.76 bpp | 4.3 | 384 | 92 | 480 | 141 | 587 |
| JPEG 12, 101 MP 4:4:4 | 0.86 bpp | 8.5 | 1,471 | 392 | 1,874 | 495 | 2,105 |
| JPEG 15, 22 MP progressive | 7.73 bpp | 17.2 | 2,001 | 89 | 2,108 | same | 2,543 |

JPEG decode, warm:

| Pair | Decode ms |
|---|---|
| 8.3 MP 4:4:4 at 0.50 / 7.47 / 16.94 bpp (19, 17, 18) | 79 / 248 / 424 |
| Restart markers against none: 02 / 26, 12 / 27, 13 / 28 | 420 / 401, 1,471 / 1,480, 55 / 52 |
| Progressive against baseline: 24 / 29, 25 / 30 | 14.8 / 5.9, 22.1 / 9.4 |

Cold reads, the 27 raws with a preview: per file a median 79 ms, against 4.4 warm. Their reads returned 77 MB in all;
the card delivered 120 MB. The JPEGs, read whole: a median 55 ms, the device bytes equal to the file sizes.

`--cold --threads N`, read only, one run each, 3 passes:

| Files | 1 thread | 2 | 4 | 6 |
|---|---|---|---|---|
| 27 raws with a preview, files/s | 9.6 | 10.1 | 10.0 | 9.9 |
| All 29 raws, files/s | 4.5 | 4.6 | 4.7 | 4.7 |

- With a preview: 78.8 MB returned, 122.7 MB delivered per pass, 44 MB/s from the device at 1 thread.
- All 29: the two raws without a preview are read whole, 155 of the 237 MB returned.

### Read-ahead off, 2026-12-15

`LibRawReadCacheMode` `RandomAccessCaching` (`POSIX_FADV_RANDOM`) against `CachingEnabled`, the 27 raws with a preview,
`--cold --threads 1`: two runs of 5 passes per mode, alternating. Built with GCC 14 and Qt 6.12.1.

| | `CachingEnabled` | `RandomAccessCaching` |
|---|---|---|
| Files/s, per run | 9.7 / 9.6 | 13.9 / 14.0 |
| MB delivered by the card per pass | 122.7 | 77.5 |
| Read per file, median ms | 82 | 58 |

- 78.8 MB returned per pass in both modes; pass spread under 4%.
- Every file reads as fast or faster: 0.52-1.00x its `CachingEnabled` time, median 0.65x. The 3FR, whose 5.7 MB
  preview is most of its read, gains nothing.

Selected files, cold read ms, the median over both runs:

| File | Preview | `CachingEnabled` | `RandomAccessCaching` |
|---|---|---|---|
| 03 CR3 lossless | 1.9 MB | 111 | 58 |
| 04 NEF lossless | 1.7 MB | 82 | 50 |
| 26 CR2 sRAW | 4.8 MB | 227 | 122 |
| 27 DNG ProRAW | 11.1 MB | 364 | 279 |
| 13 RAF GFX100 | 3.2 MB | 133 | 84 |
| 15 RW2 high-res, 353 MB | 0.7 MB | 49 | 26 |
| 21 3FR | 5.7 MB | 143 | 142 |
| 18 DNG linear | 0.03 MB | 17.5 | 14.8 |

## i5-12600KF, 2026-12-14

Median ms over the files' medians, per kind:

| Kind | Files | Warm | Warm, Area | Cold, SSD | Cold, HDD |
|---|---|---|---|---|---|
| Raw preview | 27 | 48.6 | 44.5 | 50.3 | 86.5 |
| JPEG | 30 | 43.5 | 40.2 | 45.9 | 81.6 |
| Raw without a preview | 2 | 134 and 1,617 | 130 and 1,604 | 146 and 1,617 | 521 and 2,741 |

Selected files, ms:

| File | Read | Decode | Fit | Total | Fit, Area | Total, Area | Cold, SSD | Cold, HDD |
|---|---|---|---|---|---|---|---|---|
| 04 NEF lossless, preview | 1.3 | 71 | 21.5 | 93 | 4.4 | 77 | 93 | 121 |
| 27 DNG ProRAW, preview | 4.9 | 127 | 22.3 | 155 | 5.0 | 136 | 154 | 243 |
| 14 IIQ 150 MP, no preview | 24.5 | 1,574 | 19.4 | 1,617 | 3.6 | 1,604 | 1,617 | 2,741 |
| JPEG 01, 24 MP 4:2:2 camera | 1.1 | 69 | 11.6 | 82 | 2.3 | 72 | 84 | 133 |
| JPEG 12, 101 MP 4:4:4 | 2.4 | 226 | 49.2 | 284 | 10.3 | 237 | 272 | 370 |
| JPEG 15, 22 MP progressive | 4.5 | 589 | 11.3 | 605 | 2.2 | 586 | 597 | 774 |

JPEG decode, warm:

| Pair | Decode ms |
|---|---|
| 8.3 MP 4:4:4 at 0.50 / 7.47 / 16.94 bpp (19, 17, 18) | 17 / 59 / 104 |
| Restart markers against none: 02 / 26, 12 / 27, 13 / 28 | 85 / 78, 223 / 217, 12.9 / 12.7 |
| Progressive against baseline: 24 / 29, 25 / 30 | 4.3 / 1.4, 6.3 / 2.2 |

The resize step alone, files of 10 MP and more, Lanczos3 against Area:

| Box | ms per source MP, Lanczos3 / Area | Area faster by | Tile, JPEG | Tile, raw preview |
|---|---|---|---|---|
| 128 px | 0.519 / 0.095 | 5.4x (4.4-6.4x) | -11% | -14% |
| 256 px | 0.480 / 0.097 | 4.9x (3.7-5.4x) | -11% | -13% |
| 512 px | 0.466 / 0.097 | 4.8x (4.2-5.9x) | -10% | -13% |

- `makeThumbnail` takes 0-0.2 ms longer than its resize step timed alone, the median over those files, with either
  kernel. With core parking on, Lanczos3's `makeThumbnail` took 1.3-5 ms longer, and a large file's fit varied by up to
  50% between runs; the resize step timed alone did not change.
- Cold reads, per file the median: from the SSD 3.1 ms for a raw preview and 1.7 ms for a JPEG, against 1.3 and 0.6
  warm; from the HDD 32 and 31 ms (36 and 39 in an earlier run).

`--cold --threads N`, read only, the 27 raws with a preview, one run each, 3 passes; 78.8 MB returned per pass:

| Drive | 1 thread | 2 | 3 | 4 | 6 |
|---|---|---|---|---|---|
| NVMe SSD, files/s | 314 | 498 | | 743 | 857 |
| HDD, files/s | 33 | 47 | 58 | | |

- The SSD from 916 to 2,501 MB/s, the HDD from 96 to 170 MB/s.
- On the HDD the first pass of every run was the slowest, 28-48 files/s. Hypothesis: the drive's 256 MB cache keeps the
  79 MB the later passes read; not isolated.

JPEGs by file size, `--cold --threads N`, read only, one run each, 2 passes. Each class is a folder of copies of one or
two corpus JPEGs, 0.8-1.2 GB so that the HDD's 256 MB cache holds little of it, written in name order in one go and read
in folder order. Classes 2-4 were rebuilt afterwards for the decode runs below; these rows read JPEG 05 and 09 (381-411
KB), 14 and 20 (2.7-4.4 MB), and 18 (17 MB). Files per second:

| Class | Files | SSD, 1 / 4 / 6 threads | HDD, 1 / 2 / 3 threads |
|---|---|---|---|
| 73-82 KB | 10,575 | 3,457 / 11,951 / 15,573 | 816 / 829 / 826 |
| 381-411 KB | 3,102 | 1,619 / 5,739 / 7,438 | 310 / 310 / 309 |
| 2.7-4.4 MB | 342 | 412 / 928 / 941 | 34.5 / 34.5 / 34.0 |
| 17 MB | 72 | 96 / 194 / 196 | 7.2 / 7.1 / 7.2 |

- The SSD reaches 3.4 GB/s from 4 threads for files of several MB; at 6 threads the 73-82 KB class reads 1.2 GB/s.
- The HDD reads 125-127 MB/s from 381 KB up at every thread count, 65-66 MB/s for the 73-82 KB class.
- Spread of the two passes: the HDD 0-4%, the SSD 0-9%.

JPEG decoding only, `--decode-threads N`, warm: every file read into memory first, then decoded from N threads, no
resize; 3 passes; core parking off. Classes of baseline JPEGs without restart markers, each a folder of copies:
- 73-82 KB: JPEG 22 (1920x1080) and 30 (1081x739) alternating, 10,575 files.
- 381-505 KB: JPEG 05 and 19 (both 3840x2160) alternating, 2,775 files.
- 2.5 MB: JPEG 32 (3840x2160), a 4K wallpaper, 4:2:0, 2.5 bits per pixel, 485 files.
- 37 MB: JPEG 31 (9504x6336), a camera original, 4:2:2, 4.9 bits per pixel, 33 files.

The reduced runs decode at the smallest DCT scale whose output covers the target width, 3840, 1920, 240 or 85 px; whole
where the source is not wider. A row stands for every target width that gives its decode. Files per second:

| Class, decode | Output width | 6 threads, P-cores | 12 threads, P-cores | 16 threads, unpinned |
|---|---|---|---|---|
| 73-82 KB, whole | 1920 / 1081 | 1,788 | 2,420 | 2,565 |
| 73-82 KB, 1/8 / 2/8 for 240 | 240 / 271 | 5,597 | 7,615 | 9,842 |
| 73-82 KB, 1/8 for 85 | 240 / 136 | 6,232 | 8,691 | 11,309 |
| 381-505 KB, whole | 3840 | 300 | 411 | 457 |
| 381-505 KB, 1/2 for 1920 | 1920 | 572 | 752 | 946 |
| 381-505 KB, 1/8 for 240 and 85 | 480 | 967 | 1,312 | 1,717 |
| 2.5 MB, whole | 3840 | 199 | 286 | 344 |
| 2.5 MB, 1/2 for 1920 | 1920 | 280 | 407 | 524 |
| 2.5 MB, 1/8 for 240 and 85 | 480 | 391 | 601 | 782 |
| 37 MB, whole | 9504 | 14.5 | 21.2 | 23.8 |
| 37 MB, 1/2 for 3840 | 4752 | 18.4 | 26.8 | 29.8 |
| 37 MB, 1/4 for 1920 | 2376 | 19.9 | 29.0 | 32.2 |
| 37 MB, 1/8 for 240 and 85 | 1188 | 24.0 | 38.5 | 41.6 |

- Output widths with a slash: JPEG 22 / JPEG 30.
- Spread of the pass medians: 0-2.8%.
- With core parking on, the 12-thread runs of the 2.5 MB and 37 MB classes stalled: single decodes took up to 22x the
  median, and throughput was 23-47% lower. The 6-thread and unpinned runs showed no stalls, and runs of the two small
  classes with parking on came within 4% of these.

### Read-ahead off, HDD and SSD, 2026-12-15

`LibRawReadCacheMode` `RandomAccessCaching` (`FILE_FLAG_RANDOM_ACCESS`) against `CachingEnabled`, the 27 raws with a
preview, `--cold --threads N`: two runs per mode and thread count, alternating, of 5 passes from the HDD and 10 from the
SSD; core parking off. Files per second, per run:

| Threads | HDD, `CachingEnabled` | HDD, `RandomAccessCaching` | SSD, `CachingEnabled` | SSD, `RandomAccessCaching` |
|---|---|---|---|---|
| 1 | 35.7 / 35.5 | 35.7 / 35.6 | 306 / 320 | 310 / 311 |
| 2 | 42.4 / 42.7 | 46.3 / 46.4 | 491 / 492 | 482 / 486 |
| 3 | 50.7 / 51.1 | 52.3 / 52.3 | 634 / 635 | 639 / 645 |
| 4 | | | 743 / 753 | 746 / 751 |
| 6 | | | 860 / 875 | 886 / 886 |

- Spread of the pass times: the HDD 3-24%, the widest from a slow first pass; the SSD 3-39%, the widest from one pass in
  ten at 0.6-0.8x the others, at any position.
- The SSD shows no difference beyond the spread at any thread count.

HDD:
- One thread, per file: a median 29.2 ms against 29.0. Reads of 2-8 ms take 0.56-0.83x as long; 24 ARW and 33 and 34
  RAF GFX50S take about 10 ms longer, 1.28-1.38x.
- The two raws without a preview, read whole, one thread: the IIQ in 1,201 ms against 1,202, the DNG in 373 against 370;
  about 100 MB/s in both modes.
- Against the 2026-12-14 runs above (33 / 47 / 58 files/s, core parking on), `CachingEnabled` read 8% more at one
  thread and 9-12% less at 2 and 3; not looked into.

## i5-8500T, 2026-12-15

Warm tiles, median ms over the files' medians, per kind; two runs each, 3 passes:

| Kind | Files | Lanczos3 | Area |
|---|---|---|---|
| Raw preview | 27 | 83.6 / 82.6 | 75.2 / 73.1 |
| JPEG | 32 | 76.0 / 73.8 | 66.9 / 67.1 |
| Raw without a preview | 2 | 241 and 3,099 | 239 and 3,058 |

- The resize alone with Area: a median 5.5x faster per file than Lanczos3, 8.1 against 1.5 ms for JPEGs and 12.8
  against 2.3 for raw previews. Tiles take 0.89x as long for JPEGs, 0.85x for raw previews, 0.98x without a preview.
- Spread of the pass medians 1-9%; one Lanczos3 run's raw previews 18%.

`LibRawReadCacheMode` `RandomAccessCaching` against `CachingEnabled`, the 27 raws with a preview, `--cold --threads N`:
two runs of 5 passes per mode and thread count, alternating. Files per second, per run:

| Threads | `CachingEnabled` | `RandomAccessCaching` |
|---|---|---|
| 1 | 5.5 / 5.8 | 5.9 / 6.3 |
| 2 | 6.6 / 6.7 | 7.1 / 7.2 |
| 3 | 6.9 / 7.1 | 7.5 / 7.7 |

- Spread of the pass times 4-44%.
- Per file at one thread: a median 157 ms against 174; single files 0.50-1.15x.
- The two raws without a preview, read whole: the IIQ in 3,892 ms against 3,991, the DNG in 870 against 900; 32-33 MB/s
  in both modes.
- A first round of these runs, started before the idle check existed, ran 0.5-0.7x as fast at one and two threads, and
  the disk was 79% busy right after it; its numbers are left out.
- Measured with the system-wide purge of the file cache, on the system disk. In later video runs that purge stalled single
  reads for 4-21 s, and remounting a VHDX in place of it did not
  ([cold staged decoding](video-thumbnail-performance.md#cold-from-the-8500ts-hdd)): the wide pass ranges here may include
  such stalls.

### More read threads on the HDD, 2026-12-17

Every read and pass: [the run data](measurements/image-hdd-read-threads-2026-12-17/README.md).

`--cold --threads N`, read only, one run of 5 passes per set and thread count, threads ascending, each run after the idle
check. Two sets: the 29 raws (the 27 previews and the 2 raws without a preview read whole, 236.7 MB returned per pass)
and the 32 JPEGs, read whole (179.4 MB). MB/s, the median pass and the pass range:

| Threads | Raws | JPEGs |
|---|---|---|
| 1 | 10.5 (9.8-16.7) | 10.7 (7.7-23.3) |
| 2 | 8.4 (7.7-8.5) | 18.8 (8.3-22.4) |
| 3 | 8.3 (8.0-8.4) | 7.7 (7.4-18.7) |
| 4 | 7.6 (7.4-8.1) | 6.9 (5.7-7.2) |
| 6 | 7.6 (7.3-7.9) | 6.7 (5.8-7.1) |

- Raws: every thread count above 1 reads 20-28% slower than 1.
- JPEGs: 4 and 6 threads read about 35% slower than 1, in every pass. At 1-3 threads single passes range 2-3x, so those
  medians do not rank them.
- Measured before `--evict` existed: the drive's own cache may have served part of the reads. With it, 2 threads do not
  read the JPEGs faster ([2026-12-18](#jpeg-reads-by-size-class-on-the-hdd-drive-cache-evicted-2026-12-18)).
- Measured with the system-wide purge of the file cache: the pass ranges may include read stalls
  ([see above](#i5-8500t-2026-12-15)).

### JPEG reads by size class on the HDD, drive cache evicted, 2026-12-18

Every read and pass: [the run data](measurements/image-hdd-jpeg-classes-2026-12-18/README.md).

`--cold --evict --threads N`, read only, N = 1-4, threads ascending, each run after the idle check; before every pass the
benchmark reads 150 MiB of another file in 1 MiB chunks at random offsets. Five sets on the system disk:
- the four size classes of the [12600KF's class runs](#i5-12600kf-2026-12-14), rebuilt the same way: folders of copies of
  JPEG 22 and 30 (5,200 files, 412 MB), 05 and 19 (900, 408 MB), 32 (160, 415 MB) and 31 (20, 742 MB), written in name
  order in one go and read in folder order; 3 passes;
- the 32 corpus JPEGs as they are (179.4 MB), 5 passes.

MB/s, the median pass and the pass range; the gain over one thread:

| Threads | 73-82 KB | 381-505 KB | 2.5 MB | 37 MB | Corpus |
|---|---|---|---|---|---|
| 1 | 33.0 (17.9-36.5) | 69.4 (56.2-70.7) | 57.1 (36.4-61.5) | 71.8 (67.1-72.1) | 22.6 (20.1-23.3) |
| 2 | 37.9 (36.7-39.0), 1.15x | 67.7 (58.2-69.5), 0.98x | 62.6 (60.0-63.3), 1.10x | 65.7 (64.0-70.3), 0.92x | 21.1 (19.1-22.5), 0.93x |
| 3 | 39.3 (39.0-39.9), 1.19x | 70.4 (66.6-71.1), 1.01x | 59.7 (56.4-61.4), 1.05x | 66.7 (65.6-71.2), 0.93x | 22.7 (22.2-23.0), 1.01x |
| 4 | 37.7 (36.5-40.2), 1.14x | 72.6 (71.6-72.8), 1.05x | 59.0 (55.9-61.5), 1.03x | 67.7 (62.3-72.0), 0.94x | 21.6 (21.3-21.8), 0.96x |

The corpus per file from one thread, the median over files of each file's median read: 55-82 KB (5 files) 34 ms, 255-792
KB (8) 65 ms, 1.3-10.6 MB (16) 303 ms, 17-36 MB (3) 773 ms. At 2 threads: 103, 428, 489 and 1,016 ms.

- Only the smallest class gains from more threads, 1.14-1.19x; the others stay within 0.92-1.10x, the 37 MB files
  slightly slower from 2 threads on.
- The corpus reads at the same rate from 1-4 threads, 0.93-1.01x. Its 22.6 MB/s from one thread is a third of the
  classes' for files of the same sizes: a 55-82 KB corpus file takes 34 ms, a class file 2.4 ms.
- The 2026-12-17 run's 18.8 MB/s for the corpus at 2 threads does not reproduce: 21.1 MB/s now, against 22.6 at one
  thread. Its one-thread median was 10.7 MB/s, with passes from 7.7 to 23.3.
- Measured with the system-wide purge of the file cache: the pass ranges may include read stalls
  ([see above](#i5-8500t-2026-12-15)).

## The tile path since 2026-12-16

Warm tiles, median ms over the files' medians, per kind; two runs of 3 passes per variant, alternating. The corpus as
above, with 32 JPEGs. The Lanczos3 columns come from the build before the change, whole or DCT-reduced at any scale; the
Area columns from a build with Area. `decodeForBox` reduces at 1/2 and below only, which gives every file of this corpus the
same scale as the reduced Lanczos3 runs: that column is the tile path since 2026-12-16.

| Machine | Kind | Whole, Lanczos3 | Reduced, Lanczos3 (current) | Whole, Area | Reduced, Area |
|---|---|---|---|---|---|
| Pi 4 | JPEG | 245 / 248 | 105 / 96 | 211 / 219 | 92 / 93 |
| Pi 4 | Raw preview | 307 / 309 | 90 / 88 | 281 / 279 | 93 / 88 |
| 12600KF | JPEG | 47.1 / 49.1 | 25.5 / 25.1 | 43.2 / 43.5 | 24.6 / 24.3 |
| 12600KF | Raw preview | 53.6 / 57.7 | 26.0 / 26.4 | 48.4 / 48.1 | 25.9 / 25.5 |
| 8500T | JPEG | 76.4 / 73.2 | 37.8 / 37.9 | 65.9 / 66.2 | 37.4 / 37.3 |
| 8500T | Raw preview | 83.2 / 84.5 | 37.4 / 37.6 | 72.2 / 73.7 | 37.5 / 37.6 |

- Raws without a preview decode whole in every variant: Pi 4.1 s, 12600KF 0.94-1.0 s, 8500T 1.64-1.67 s (medians of the two).
- Pi: built against the Qt 6.12.1 kit, not the distribution's Qt; `get_throttled` 0x0 in every 5 s sample, each run
  started below 55 °C, under `ulimit -v 1600000`.
- The saved tiles are byte-identical between the 12600KF and the 8500T; the Pi's differ in 1-11 of 61 files per variant.
- Results and tiles, with a side-by-side `compare.html` per machine, are kept with the corpus.

## Smaller raw previews since 2026-12-25

A tile reads through `readEncodedImageForBox`: a raw gives a smaller JPEG preview that is at least 3/2 of its fit into the
box, if it has one, and a raw without a JPEG preview its bitmap preview, upscaled by 4 at most. Measured on the 12600KF
against a build that always reads the largest JPEG preview, or renders a raw without one. Warm, the 29 raws from the NVMe
SSD, two runs of 3 passes per variant, alternating; pinned to the P-cores, power throttling off, under 1% CPU load before
each run.

Median ms over the files' medians, the two runs:

| Box | Raws | Files | Largest preview | Current |
|---|---|---|---|---|
| 160 px | with a JPEG preview | 27 | 23.5 / 23.2 | 5.0 / 5.1 |
| 160 px | 14 IIQ, 150 MP | 1 | 1,621 / 1,624 | 1.7 / 1.7 |
| 160 px | 17 DNG, 22 MP | 1 | 142 / 137 | 0.6 / 0.6 |
| 256 px | with a JPEG preview | 27 | 23.7 / 23.7 | 6.2 / 5.9 |
| 256 px | 14 IIQ, 150 MP | 1 | 1,634 / 1,628 | 1.7 / 1.6 |
| 256 px | 17 DNG, 22 MP | 1 | 138 / 135 | 0.7 / 0.7 |

- 8 of the 27 have a smaller preview that fits: their median goes from 23.7 to 1.9 ms at 160 px, 3.3-20x per file, and from
  23.1 to 2.2 ms at 256 px, 2.7-17x. The other 19 read the same preview as before; their median stays within 5%.
- The sum over the 27 falls by 25-28%: the median overstates the gain, because it moves from one group of files to the other.
- Bytes read per pass by the 27: 62.8 MB, from 75.4. The IIQ reads 1.9 MB, from 108, and the DNG 0.5 MB, from 43.

## Findings

1. On the Pi a warm image tile costs 254 ms for a JPEG and 318 ms for a raw's preview, the medians. A video keyframe
   costs libav 118 ms ([video-thumbnail-performance.md](video-thumbnail-performance.md)): images are 2.2-2.7x more expensive.
2. Decoding at full resolution dominates. The resize costs 3.9 ms per source megapixel, 19-26% of a tile from a large
   preview or camera JPEG. sRGB conversion runs only for files with an embedded profile, under 2 ms at 256 px;
   orientation under 0.2 ms.
3. A DCT-reduced decode makes a tile 3.6x faster for raw previews and 2.6x for JPEGs, the medians: at 256 px most files
   decode at 1/8 and their resize drops under 10 ms. Progressive JPEGs and raws without a preview gain nothing.
4. A raw rendered for want of a preview is the worst case: the 150 MP IIQ takes 7.7 s warm and 10.1 s cold, 24x a median
   preview. Its bitmap preview removes the rendering: see finding 25.
5. JPEG decode time follows the coded size: at 8.3 MP 4:4:4, 79 to 424 ms from 0.5 to 17 bits per pixel, about 21 ms
   per bit per pixel.
6. Restart markers cost libjpeg-turbo 0-6% here, although they turn off its fast Huffman path for the whole file.
   Progressive coding costs 2.4-2.5x against the same coefficients as baseline.
7. Cold from the SD card, a raw preview's read costs 75 ms more than warm. With OS read-ahead on, the card delivers 56%
   more than the reader returns. Turning it off (`RandomAccessCaching`) makes the card deliver what the reader returns,
   and the reads take a median 0.65x as long: 1.45x the files per second. The card delivers 40-44 MB/s either way, so
   the read time follows the bytes delivered: the read-ahead's bytes take the card's bandwidth from the requested ones.
   On the 12600KF's HDD it changes nothing from one thread, and reads 9% more files per second from 2; from 3 the
   difference is within the spread. On its NVMe SSD it changes nothing at 1-6 threads. On the 8500T's 2.5" HDD it reads
   6-9% more files per second at 1-3 threads. Whole-file reads from both HDDs take the same time either way.
8. More read threads gain at most 5% on the SD card, with or without whole-file reads. Quickroom's 6 threads cost
   nothing there and gain nothing.
9. In the warm runs one raw (11 RAF) read 1.2 MB from the device in every pass. Hypothesis: the large half-size renders
   evict its pages from the 1.8 GB Pi's file cache.
10. On the 12600KF a warm tile costs 44 ms for a JPEG and 49 ms for a raw's preview, 5.8-6.5x faster than the Pi. The
    resize costs 0.47-0.52 ms per source megapixel with Lanczos3, a median 15-16% of a tile from a preview or JPEG of
    10 MP and more.
11. The resize with `ResizeKernel::Area` is 4.8-5.4x faster than Lanczos3 at 128-512 px. Tiles get 10-11% faster for
    JPEGs and 13-14% for raw previews; raws without a preview 2-3%. On the 8500T: 11%, 15% and 2%.
12. On the 12600KF, JPEG decode time follows the coded size too, about 5.3 ms per bit per pixel at 8.3 MP 4:4:4. Restart
    markers cost 2-10%, progressive coding 2.9-3.1x.
13. Cold from the NVMe SSD a tile costs the same as warm, within the spread. From the HDD it costs 1.8-1.9x warm: a read
    takes 31-32 ms per file.
14. For raw previews, which are read in parts, more read threads pay on both of the 12600KF's drives: on the SSD 6
    threads read 2.7x the files per second of one; on the HDD 3 threads 1.8x and 2 threads 1.4x, without a drop at 3.
    On the 8500T's 2.5" HDD 3 threads read 1.2-1.25x. Quickroom reads an HDD with one thread.
15. Whole JPEGs laid out on the HDD in folder order read at the same rate from 1, 2 or 3 threads in every size class, 73 KB
    to 17 MB: extra threads neither gain nor thrash there.
16. On the NVMe SSD, 6 threads read 4.5-4.6x the files per second of one for JPEGs up to 411 KB, and 2.0-2.3x for files
    of several MB, where the drive saturates at about 3.4 GB/s.
17. The whole 12600KF decodes about 2,550 small JPEGs (73-82 KB) and 460 mid ones (381-505 KB) per second. One read
    thread on the NVMe SSD delivers more than that, cold: 3,457 and 1,619 files/s. The HDD delivers a third of the small
    class's decode rate and two thirds of the mid one's.
18. Whole-decode throughput falls with coded density: the whole 12600KF decodes 3,700-3,800 MP/s at 0.3-0.8 bits per
    pixel, 2,850 at 2.5, and 1,430 at 4.9. A 60 MP camera original decodes at 24 files/s, 0.9 GB/s of JPEG data.
19. DCT-reduced decoding gains less the denser the file. At 1/8, against whole: the 381-505 KB class (0.4-0.5 bits per
    pixel) 3.2-3.8x, the 4K wallpaper (2.5) 2.0-2.3x, the camera original (4.9) 1.65-1.8x. At 1/2: 1.8-2.1x, 1.4-1.5x
    and 1.25x. Hypothesis: the Huffman decoding of all the coded data, which no scale skips, dominates the dense files;
    not isolated.
20. 12 threads on the 6 P-cores decode 1.32-1.6x what 6 do. The 4 E-cores add 6-31%.
21. At a thumbnail's 1/8 scale the whole 12600KF decodes 11,300 small JPEGs and 1,700 mid ones per second, more than one
    NVMe SSD read thread delivers cold (3,457 and 1,619 files/s); 6 read threads still deliver more.
22. With Windows core parking on, 12 decode threads pinned to the 12 P-core logical processors stalled, single decodes
    taking up to 1.3 s against a 0.5 s median, and lost 23-47% of their throughput; turning parking off removed the
    stalls. Unpinned runs and 6 pinned threads were unaffected. In the tile runs, parking cost Lanczos3's
    `makeThumbnail`, which runs on the whole CPU pool, 1.3-5 ms per large file: with parking off, warm tiles got 9%
    faster for JPEGs and 13% for raw previews, cold ones 3-8%, and Area tiles 1-2%.
23. The tile path since 2026-12-16 makes a warm tile 2.3-2.6x faster for JPEGs and 3.4-3.5x for raw previews on the Pi,
    1.85-2.25x on the 12600KF and the 8500T. After a DCT-reduced decode the kernel barely matters: Area against Lanczos3
    saves 0-4% on the PCs and is within the run-to-run spread on the Pi (up to 10%). On whole decodes Area saves 8-17%.
24. Cold from the 8500T's 2.5" HDD with the drive's cache evicted, whole JPEGs read at the same rate from 1-4 threads,
    0.92-1.10x, except files under 100 KB laid out in folder order, 1.14-1.19x. The corpus as it lies on the disk reads
    0.93-1.01x. One read thread for an HDD stays right for JPEGs.
25. On the 12600KF a smaller embedded preview makes a warm tile 3.3-20x faster at 160 px for the 8 of 27 raws that have one,
    and saves 25-28% over all 27. A bitmap preview in place of a rendering takes the 150 MP IIQ's tile from 1.6 s to 1.7 ms.

## Not covered

- The smaller raw previews on the Pi 4 and the 8500T, and cold reads of them.
- Whole tiles made in parallel, as the app's CPU pool runs them, resize included: `--decode-threads` times the decode only.
- `RandomAccessCaching` on macOS, and its effect on whole-file raw reads from the SD card and the SSD.
- Whole-file raw reads (raws without a preview) from the HDD with several threads: the corpus has only 2 such raws.
- JPEG folders on the HDD whose files are scattered rather than laid out in folder order.
