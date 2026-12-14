# Image thumbnail performance

[← Back to the thumbnail benchmark](build.md#thumbnail-benchmark)

The time to make one image tile as Quickroom does, stage by stage, measured with `thumbnail_benchmark --images`:
`readEncodedImage` (a camera raw's embedded JPEG preview only), `decode` at full resolution, `makeThumbnail` (resize,
sRGB conversion, orientation) into a 256 px box.

## Setups

| | Raspberry Pi 4, Debian 13 | i5-12600KF, Windows 11 |
|---|---|---|
| CPU | 4 Cortex-A72, `ondemand` governor; 1.8 GB RAM | 6 P-cores and 4 E-cores; 64 GB RAM |
| Build | release, GCC 14, the distribution's Qt 6.8.2 | release, MSVC (VS 2026), Qt 6.12.1 |
| Libraries | vcpkg's LibRaw 0.22.2 and libjpeg-turbo 3.2.0 | the same |
| Storage | the SD card (`mmcblk0`): Quickroom classes it as fast storage, 6 read threads | an NVMe SSD (WD SN720), fast storage, 6 read threads; a SATA HDD (Seagate ST6000VX001), slow storage, 1 read thread |

## Method

- A probe pass reads and decodes every file untimed; for `--threads` and `--decode-threads` it only reads the JPEGs and camera raws. 3 timed
  passes follow: warm in a new random order, or `--cold` in folder order after purging the files' cached pages.
- A cell is the median over the 3 passes. Spread of the pass medians, per kind:
  - Pi: warm and cold under 4%, `--reduced` 1-7%.
  - 12600KF: warm 1-19%, cold 4-22%; the larger spreads come from one pass of three, slower in its decode (warm), its
    first SSD pass or one HDD pass (cold).
- Pi: every run ran under `ulimit -v 1600000` and started below 55 °C. `get_throttled` showed no current throttling at
  any 5 s sample, and the clock read 1.8 GHz while decoding. The read-only runs idle on the card, and `ondemand` then
  lowers the clock to 600-900 MHz in some samples.
- 12600KF: pinned to the 12 P-core logical processors, power throttling off, nothing else running. Core parking was on
  (the power plan let Windows park every P-core) in the read-only runs, which use at most 6 threads, and off in the
  others: see finding 22.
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

| Kind | Files | Warm | Warm, `--reduced` | Cold |
|---|---|---|---|---|
| Raw preview | 27 | 318 | 88 | 406 |
| JPEG | 30 | 254 | 97 | 317 |
| Raw without a preview | 2 | 659 and 7,652 | same | 1,591 and 10,081 |

Selected files, ms:

| File | Source | Read | Decode | Fit | Total | `--reduced` | Cold |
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

`--reduced` decodes at the smallest DCT scale whose output covers the target width, 3840, 1920, 240 or 85 px; whole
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

## Findings

1. On the Pi a warm image tile costs 254 ms for a JPEG and 318 ms for a raw's preview, the medians. A video keyframe
   costs libav 118 ms ([video-thumbnail-performance.md](video-thumbnail-performance.md)): images are 2.2-2.7x more expensive.
2. Decoding at full resolution dominates. The resize costs 3.9 ms per source megapixel, 19-26% of a tile from a large
   preview or camera JPEG. sRGB conversion runs only for files with an embedded profile, under 2 ms at 256 px;
   orientation under 0.2 ms.
3. A DCT-reduced decode makes a tile 3.6x faster for raw previews and 2.6x for JPEGs, the medians: at 256 px most files
   decode at 1/8 and their resize drops under 10 ms. Progressive JPEGs and raws without a preview gain nothing.
4. A raw without a preview is the worst case: the 150 MP IIQ takes 7.7 s warm and 10.1 s cold, 24x a median preview.
5. JPEG decode time follows the coded size: at 8.3 MP 4:4:4, 79 to 424 ms from 0.5 to 17 bits per pixel, about 21 ms
   per bit per pixel.
6. Restart markers cost libjpeg-turbo 0-6% here, although they turn off its fast Huffman path for the whole file.
   Progressive coding costs 2.4-2.5x against the same coefficients as baseline.
7. Cold from the SD card, a raw preview's read costs 75 ms more than warm. The card delivers 56% more than the reader
   returns: read-ahead around LibRaw's scattered header reads (hypothesis; not isolated).
8. More read threads gain at most 5% on the SD card, with or without whole-file reads. Quickroom's 6 threads cost
   nothing there and gain nothing.
9. In the warm runs one raw (11 RAF) read 1.2 MB from the device in every pass. Hypothesis: the large half-size renders
   evict its pages from the 1.8 GB Pi's file cache.
10. On the 12600KF a warm tile costs 44 ms for a JPEG and 49 ms for a raw's preview, 5.8-6.5x faster than the Pi. The
    resize costs 0.47-0.52 ms per source megapixel with Lanczos3, a median 15-16% of a tile from a preview or JPEG of
    10 MP and more.
11. The resize with `ResizeKernel::Area` is 4.8-5.4x faster than Lanczos3 at 128-512 px. Tiles get 10-11% faster for
    JPEGs and 13-14% for raw previews; raws without a preview 2-3%.
12. On the 12600KF, JPEG decode time follows the coded size too, about 5.3 ms per bit per pixel at 8.3 MP 4:4:4. Restart
    markers cost 2-10%, progressive coding 2.9-3.1x.
13. Cold from the NVMe SSD a tile costs the same as warm, within the spread. From the HDD it costs 1.8-1.9x warm: a read
    takes 31-32 ms per file.
14. For raw previews, which are read in parts, more read threads pay on both of the 12600KF's drives: on the SSD 6
    threads read 2.7x the files per second of one; on the HDD 3 threads 1.8x and 2 threads 1.4x, without a drop at 3.
    Quickroom reads an HDD with one thread.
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

## Not covered

- Whole tiles made in parallel, as the app's CPU pool runs them, resize included: `--decode-threads` times the decode only.
- `ResizeKernel::Area` on the Pi.
- More than 3 read threads on the HDD, and whole-file raw reads (raws without a preview) from it with several threads.
- JPEG folders on the HDD whose files are scattered rather than laid out in folder order.
