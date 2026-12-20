# Image decode performance

[← Back to frame viewing and playback](architecture/playback.md)

Decode times on the image viewer's JPEG and camera raw paths, measured 2026-10-31; raws 29 and 32-34 on 2026-11-01;
the 12600KF's raw cells and the Pi's 35 and 36 on 2026-12-20.
All machines ran the same library sources: libjpeg-turbo 3.2.0 and LibRaw 0.22.2, from vcpkg's source trees.

## Setups

| | i5-12600KF | Raspberry Pi 4 | i3-2310M |
|---|---|---|---|
| CPU | process pinned to the 6 P-cores, 12 logical CPUs | 4 Cortex-A72 at 1.8 GHz, `ondemand` governor; 1.8 GB RAM | 2 cores, 4 logical CPUs at 2.1 GHz, no turbo; AVX without AVX2, so libjpeg-turbo runs its SSE2 code; 16 GB RAM |
| Build | MSVC `/O2`, vcpkg release libraries | libjpeg-turbo: Clang 22, CMake Release; LibRaw: GCC 14 `-O3` | the 12600KF's binaries |
| LibRaw OpenMP threads | 12 | 4 | 4 |
| Throttling | Windows power throttling disabled | none occurred: `vcgencmd get_throttled` 0x0, peak 74 °C | Windows power throttling disabled; 2.1 GHz at every check |

## Method

- Files are read into memory before the clock starts. Every cell is the mean of two passes.
- JPEG: each decode runs `decodeJpeg`'s sequence: a fresh tj3 handle, the header, the scaling factor, a newly allocated
  output buffer, `tj3Decompress8`. A cell is the median of 5-50 repetitions, single-threaded.
- Raw: one render per pass with `decodeRaw`'s parameters. On the Pi each file renders in its own process, capped at
  1.4 GB of address space; 21 and later at 1.6 GB, measured with 200 MB more RAM free.
- The 12600KF's raw cells come from `media_benchmark --raw-render` ([build.md](build.md#raw-renders)), with Windows core
  parking off. The Pi's and the 2310M's come from an earlier harness that timed the same stages, except the Pi's
  35 and 36: `media_benchmark`, built there with GCC 14 against vcpkg's release LibRaw. Against that harness's
  12600KF cells, measured with core parking on, the new ones are a median 3% lower, from 19% lower to 11% higher; the
  widest gaps are on renders under 300 ms.
- Pass-to-pass spread: at most 7% for JPEG and 10% for raw renders on the 12600KF, a median 2% for raw. Between runs
  there, the unpack of the lossy GFX RAF (33) varied from 280 to 410 ms. On the Pi, JPEG cells reach 20%: 6 of 128
  cells differ by more than 8%, while repetitions within a pass agree to 0.3%. Pi raw renders stay within 4%, except
  X-Trans full renders at 13-18%. On the 2310M, at most 7% in the JPEG tables and 10% for raw renders.
- On the 2310M the start of a run disturbed its first file's first pass, by up to 28%: those files were re-run.

## Samples

The samples come from a collection of test-stack images, one per kind.

- JPEG: 16 of 12,196 files. The collection is baseline 8-bit except 47 progressive files, with no CMYK, 12-bit,
  arithmetic-coded or lossless JPEGs. Labels give the subsampling, restart markers, megapixels and source.
- Raw: 32 files: one per format and decoder variant, plus an iPhone ProRAW DNG, a Pentax pixel-shift PEF, a burst-crop
  RAF, a rotated RAF, a Sony pixel-shift ARQ and a lossless monochrome DNG. Labels give the format and the attributes that matter for decoding.
  Numbers 10 and 12 are retired; 23 and 28, a JPEG XL DNG and a Nikon High Efficiency NEF, are missing: LibRaw cannot render them.

## JPEG: DCT-reduced decodes

Each scale's time as a fraction of the full decode; the 8/8 column is the full decode in ms.

i5-12600KF:

| File | 8/8 ms | 1/8 | 2/8 | 3/8 | 4/8 |
|---|---|---|---|---|---|
| 01 422 6000x4000 24MP camera D7100 | 75 | 0.51 | 0.60 | 0.67 | 0.71 |
| 02 422 restart 5184x3888 20MP camera E-M1II | 88 | 0.64 | 0.73 | 0.77 | 0.81 |
| 03 422 8368x5584 47MP camera S1R | 116 | 0.46 | 0.57 | 0.64 | 0.66 |
| 04 422 8688x5792 50MP camera 5DS | 141 | 0.46 | 0.56 | 0.63 | 0.68 |
| 05 422 3840x2160 8MP 4K frame | 14 | 0.31 | 0.41 | 0.52 | 0.53 |
| 06 420 8254x5502 45MP D850 stacked | 120 | 0.52 | 0.60 | 0.74 | 0.71 |
| 07 420 8995x8324 75MP Phase One Capture One | 148 | 0.41 | 0.49 | 0.68 | 0.61 |
| 08 420 4288x2848 12MP D90 stacked | 27 | 0.41 | 0.51 | 0.67 | 0.64 |
| 09 420 restart 4752x3168 15MP Photoshop | 24 | 0.28 | 0.36 | 0.60 | 0.52 |
| 10 444 6000x4000 24MP Capture One | 57 | 0.43 | 0.53 | 0.65 | 0.63 |
| 11 444 restart 6000x4000 24MP Photoshop | 97 | 0.59 | 0.70 | 0.76 | 0.78 |
| 12 444 restart 11608x8708 101MP Phase One Photoshop | 245 | 0.45 | 0.57 | 0.67 | 0.65 |
| 13 gray restart 4288x2848 12MP camera D300 | 14 | 0.57 | 0.67 | 0.73 | 0.76 |
| 14 gray 7461x4974 37MP Photoshop | 55 | 0.65 | 0.76 | 0.80 | 0.81 |
| 15 progressive 444 5758x3838 22MP GIMP | 611 | 0.95 | 0.95 | 0.96 | 0.97 |
| 16 progressive 420 1783x1637 3MP Lightroom | 16 | 0.79 | 0.79 | 0.86 | 0.87 |

Raspberry Pi 4:

| File | 8/8 ms | 1/8 | 2/8 | 3/8 | 4/8 |
|---|---|---|---|---|---|
| 01 422 6000x4000 24MP camera D7100 | 369 | 0.34 | 0.45 | 0.46 | 0.52 |
| 02 422 restart 5184x3888 20MP camera E-M1II | 414 | 0.43 | 0.58 | 0.60 | 0.62 |
| 03 422 8368x5584 47MP camera S1R | 634 | 0.29 | 0.40 | 0.43 | 0.55 |
| 04 422 8688x5792 50MP camera 5DS | 728 | 0.31 | 0.41 | 0.44 | 0.57 |
| 05 422 3840x2160 8MP 4K frame | 54 | 0.34 | 0.51 | 0.56 | 0.62 |
| 06 420 8254x5502 45MP D850 stacked | 667 | 0.31 | 0.39 | 0.47 | 0.54 |
| 07 420 8995x8324 75MP Phase One Capture One | 937 | 0.23 | 0.30 | 0.43 | 0.47 |
| 08 420 4288x2848 12MP D90 stacked | 152 | 0.26 | 0.34 | 0.43 | 0.41 |
| 09 420 restart 4752x3168 15MP Photoshop | 156 | 0.19 | 0.25 | 0.37 | 0.31 |
| 10 444 6000x4000 24MP Capture One | 351 | 0.28 | 0.39 | 0.42 | 0.49 |
| 11 444 restart 6000x4000 24MP Photoshop | 495 | 0.40 | 0.56 | 0.56 | 0.64 |
| 12 444 restart 11608x8708 101MP Phase One Photoshop | 1419 | 0.31 | 0.44 | 0.51 | 0.58 |
| 13 gray restart 4288x2848 12MP camera D300 | 54 | 0.53 | 0.71 | 0.73 | 0.81 |
| 14 gray 7461x4974 37MP Photoshop | 237 | 0.51 | 0.69 | 0.70 | 0.77 |
| 15 progressive 444 5758x3838 22MP GIMP | 2126 | 0.89 | 0.90 | 0.90 | 0.92 |
| 16 progressive 420 1783x1637 3MP Lightroom | 54 | 0.78 | 0.81 | 0.87 | 0.85 |

i3-2310M:

| File | 8/8 ms | 1/8 | 2/8 | 3/8 | 4/8 |
|---|---|---|---|---|---|
| 01 422 6000x4000 24MP camera D7100 | 267 | 0.40 | 0.57 | 0.62 | 0.68 |
| 02 422 restart 5184x3888 20MP camera E-M1II | 311 | 0.54 | 0.68 | 0.71 | 0.75 |
| 03 422 8368x5584 47MP camera S1R | 433 | 0.37 | 0.52 | 0.58 | 0.63 |
| 04 422 8688x5792 50MP camera 5DS | 515 | 0.37 | 0.53 | 0.58 | 0.65 |
| 05 422 3840x2160 8MP 4K frame | 59 | 0.26 | 0.39 | 0.46 | 0.51 |
| 06 420 8254x5502 45MP D850 stacked | 437 | 0.42 | 0.56 | 0.69 | 0.68 |
| 07 420 8995x8324 75MP Phase One Capture One | 551 | 0.34 | 0.46 | 0.64 | 0.60 |
| 08 420 4288x2848 12MP D90 stacked | 102 | 0.34 | 0.46 | 0.61 | 0.60 |
| 09 420 restart 4752x3168 15MP Photoshop | 94 | 0.25 | 0.33 | 0.55 | 0.49 |
| 10 444 6000x4000 24MP Capture One | 224 | 0.36 | 0.50 | 0.57 | 0.61 |
| 11 444 restart 6000x4000 24MP Photoshop | 354 | 0.50 | 0.66 | 0.70 | 0.74 |
| 12 444 restart 11608x8708 101MP Phase One Photoshop | 945 | 0.39 | 0.55 | 0.62 | 0.64 |
| 13 gray restart 4288x2848 12MP camera D300 | 51 | 0.51 | 0.64 | 0.70 | 0.75 |
| 14 gray 7461x4974 37MP Photoshop | 201 | 0.53 | 0.71 | 0.74 | 0.78 |
| 15 progressive 444 5758x3838 22MP GIMP | 1566 | 0.92 | 0.95 | 0.95 | 0.95 |
| 16 progressive 420 1783x1637 3MP Lightroom | 50 | 0.73 | 0.75 | 0.83 | 0.82 |

- 1/8 is the floor every scale pays: each scale entropy-decodes the whole stream. On baseline files 1/8 costs 28-65% of
  a full decode on the 12600KF, 25-54% on the 2310M and 19-53% on the Pi.
- On the 2310M 1/8 costs 3-12 percentage points less of a full decode than on the 12600KF: libjpeg-turbo has AVX2 code
  for the full-size IDCT, upsampling and color conversion, but only SSE2 code for the reduced IDCTs.
- A full decode of a baseline file takes 3.5-4.2x as long on the 2310M as on the 12600KF. The Pi takes 0.9-1.7x as long
  as the 2310M.
- 2/8 is never slower than 3/8: libjpeg-turbo has a SIMD 2x2 IDCT and only a scalar 3x3 one. It saves 17-40% on 4:2:0,
  0-21% on the rest.
- 4/8 against 3/8: on the 12600KF 4/8 is 4-13% faster on 4:2:0 and up to 8% slower on 4:2:2 and gray. On the 2310M it
  is 1-11% faster on 4:2:0 and 3-12% slower on baseline 4:2:2, 4:4:4 and gray. On the Pi 4/8 is slower, by up to 29%,
  except on two 4:2:0 files.
- libjpeg-turbo decodes 4:2:0 chroma at twice the luma's IDCT size, which skips upsampling: at 3/8 a scalar 6x6 IDCT, at
  4/8 the SIMD 8x8 one. 4:2:2 chroma, subsampled on one axis, is upsampled at every scale.
- Progressive files cost 73-97% of a full decode at every scale: entropy decoding dominates.
- Above 4/8 every IDCT is scalar: 6/8 takes up to 1.6x a full decode, 7/8 up to 2.3x.

## JPEG: the viewer's 1/8 preview

The viewer's preview against the full decode it stands in for, on the Raspberry Pi 4 only, measured 2026-12-15 with
`media_benchmark --viewer-preview` ([build.md](build.md#viewer-jpeg-preview)).

- Files: the 22 corpus JPEGs of 8 MP and more that the viewer previews. Progressive files get no preview; files of 2 MP
  and less were left out, none plausibly taking 100 ms to show.
- Build: GCC 14, vcpkg's libjpeg-turbo 3.2.0, Qt 6.12.1. Reads cold from the SD card: each file's cached pages dropped
  before its read. 5 passes; every cell is the median.
- Pass-to-pass spread: 1-9%, except one outlier pass each in 05, 14, 19 and 32 (14-57%). The clock read 1.8 GHz in 33
  of 34 samples, the other 800 MHz in the run's first 30 s.
- Each decode includes turning the image upright, as the viewer delivers it. Both: the two decodes started together on
  two threads, as the viewer runs them, each timed from their common start. Sooner: full alone - both 1/8, how much
  earlier the preview shows than the full image would without it.

| File | Read ms | Full ms | 1/8 ms | Both: 1/8 | Both: full | Sooner |
|---|---|---|---|---|---|---|
| 01 422 6000x4000 24MP camera D7100 | 121 | 374 | 133 | 135 | 380 | 239 |
| 02 422 restart 5184x3888 20MP camera E-M1II | 162 | 419 | 189 | 187 | 417 | 232 |
| 03 422 8368x5584 47MP camera S1R | 149 | 636 | 197 | 198 | 637 | 439 |
| 04 422 8688x5792 50MP camera 5DS | 178 | 745 | 236 | 237 | 729 | 508 |
| 05 422 3840x2160 8MP 4K frame | 10 | 58 | 20 | 20 | 57 | 39 |
| 06 420 8254x5502 45MP D850 stacked | 199 | 664 | 219 | 221 | 663 | 444 |
| 07 420 8995x8324 75MP Phase One Capture One | 159 | 936 | 227 | 231 | 935 | 705 |
| 08 420 4288x2848 12MP D90 stacked | 33 | 102 | 42 | 42 | 147 | 60 |
| 09 420 restart 4752x3168 15MP Photoshop | 11 | 148 | 29 | 29 | 149 | 119 |
| 10 444 6000x4000 24MP Capture One | 43 | 329 | 105 | 104 | 333 | 225 |
| 11 444 restart 6000x4000 24MP Photoshop | 163 | 486 | 216 | 214 | 486 | 272 |
| 12 444 restart 11608x8708 101MP Phase One Photoshop | 241 | 1453 | 485 | 483 | 1462 | 970 |
| 13 gray restart 4288x2848 12MP camera D300 | 20 | 55 | 31 | 31 | 55 | 24 |
| 14 gray 7461x4974 37MP Photoshop | 105 | 222 | 128 | 129 | 249 | 93 |
| 17 444 3840x2160 8MP Photoshop, medium detail | 172 | 235 | 148 | 149 | 239 | 86 |
| 18 444 3840x2160 8MP Photoshop, dense detail | 388 | 406 | 283 | 286 | 407 | 120 |
| 19 444 3840x2160 8MP, low detail | 13 | 78 | 34 | 34 | 79 | 45 |
| 26 422 5184x3888 20MP camera E-M1II, 02 without restart markers | 150 | 385 | 165 | 165 | 387 | 220 |
| 27 444 11608x8708 101MP Phase One, 12 without restart markers | 247 | 1412 | 453 | 451 | 1409 | 961 |
| 28 gray 4288x2848 12MP camera D300, 13 without restart markers | 20 | 52 | 28 | 28 | 52 | 23 |
| 31 422 9504x6336 60MP camera A7RV, 4.9 bits per pixel | 870 | 1525 | 774 | 779 | 1543 | 746 |
| 32 420 3840x2160 8MP wallhaven | 62 | 102 | 54 | 53 | 102 | 49 |

- The preview shows 220-970 ms sooner on the files of 20 MP and more, 23-120 ms sooner on the 8-15 MP files.
- Running both at once costs neither decode: the preview takes its time alone, and the full decode ends within -15 to
  +9 ms of its time alone, except in 08 (+44 ms) and 14 (+27 ms), in every pass.
- The read comes before both decodes, so the time to the first image shrinks less than the decode: read + preview
  against read + full decode is 0.43-0.45x for the 50 and 101 MP files (04, 12), 0.69x for the 37 MB file (31) and
  0.85x for the densest 4K file (18).
- The full decode takes 4.2-49 ms per megapixel, against the 15 ms the viewer's estimate starts from: the 12 MP
  grayscale files (13, 28) are predicted at 183 ms and get a preview that saves 23-24 ms.
- Against the Pi's full decodes in the table above (a Clang build): 9 of the 14 shared files within 3%, 05, 09, 10 and
  14 within 7%, and 08 at 102 ms against 152, a difference not looked into.

## JPEG: arithmetic coding

The 16 JPEGs, transcoded losslessly with `tj3Transform` as `jpegtran -arithmetic` does: all markers copied, progressive
files kept progressive, restart markers dropped. Every copy decodes to pixels identical to its original. The optimized
Huffman column is the same transcode with `TJXOPT_OPTIMIZE`: the share of the saving any lossless re-encode gets.
Timed on the i5-12600KF only, by the method above; pass-to-pass spread at most 7%.

Size:

| File | Original MB | Optimized Huffman | Arithmetic | Arithmetic vs optimized |
|---|---|---|---|---|
| 01 422 6000x4000 24MP camera D7100 | 5.05 | -13.6% | -27.0% | -15.5% |
| 02 422 restart 5184x3888 20MP camera E-M1II | 6.79 | -16.2% | -24.5% | -10.0% |
| 03 422 8368x5584 47MP camera S1R | 6.28 | -9.2% | -21.8% | -13.8% |
| 04 422 8688x5792 50MP camera 5DS | 7.18 | -13.1% | -22.6% | -10.9% |
| 05 422 3840x2160 8MP 4K frame | 0.37 | -14.1% | -31.2% | -19.9% |
| 06 420 8254x5502 45MP D850 stacked | 8.47 | 0.0% | -13.5% | -13.5% |
| 07 420 8995x8324 75MP Phase One Capture One | 6.73 | -2.2% | -14.7% | -12.7% |
| 08 420 4288x2848 12MP D90 stacked | 1.31 | -2.0% | -12.7% | -10.9% |
| 09 420 restart 4752x3168 15MP Photoshop | 0.40 | -26.8% | -38.7% | -16.3% |
| 10 444 6000x4000 24MP Capture One | 1.71 | 0.0% | -18.6% | -18.6% |
| 11 444 restart 6000x4000 24MP Photoshop | 6.75 | -9.4% | -21.9% | -13.8% |
| 12 444 restart 11608x8708 101MP Phase One Photoshop | 10.30 | -8.0% | -25.3% | -18.8% |
| 13 gray restart 4288x2848 12MP camera D300 | 0.77 | -0.6% | -12.5% | -11.9% |
| 14 gray 7461x4974 37MP Photoshop | 4.34 | -2.7% | -16.0% | -13.8% |
| 15 progressive 444 5758x3838 22MP GIMP | 20.37 | 0.0% | -4.9% | -4.9% |
| 16 progressive 420 1783x1637 3MP Lightroom | 0.25 | 0.0% | -7.5% | -7.5% |
| Total | 87.1 | -6.0% | -17.0% | -11.7% |

Decode, with each scale as a fraction of the arithmetic-coded full decode:

| File | Huffman 8/8 ms | Arithmetic 8/8 ms | Slowdown | 1/8 | 2/8 | 3/8 | 4/8 |
|---|---|---|---|---|---|---|---|
| 01 422 6000x4000 24MP camera D7100 | 75 | 427 | 5.7x | 0.92 | 0.95 | 0.94 | 0.97 |
| 02 422 restart 5184x3888 20MP camera E-M1II | 88 | 565 | 6.4x | 0.93 | 0.94 | 0.96 | 0.95 |
| 03 422 8368x5584 47MP camera S1R | 116 | 600 | 5.2x | 0.90 | 0.91 | 0.93 | 0.92 |
| 04 422 8688x5792 50MP camera 5DS | 141 | 651 | 4.6x | 0.91 | 0.93 | 0.93 | 0.93 |
| 05 422 3840x2160 8MP 4K frame | 14 | 40 | 2.8x | 0.75 | 0.78 | 0.83 | 0.82 |
| 06 420 8254x5502 45MP D850 stacked | 120 | 853 | 7.1x | 0.94 | 0.93 | 0.96 | 0.95 |
| 07 420 8995x8324 75MP Phase One Capture One | 148 | 703 | 4.7x | 0.89 | 0.89 | 0.94 | 0.92 |
| 08 420 4288x2848 12MP D90 stacked | 27 | 136 | 5.0x | 0.89 | 0.91 | 0.95 | 0.93 |
| 09 420 restart 4752x3168 15MP Photoshop | 24 | 45 | 1.9x | 0.62 | 0.65 | 0.79 | 0.74 |
| 10 444 6000x4000 24MP Capture One | 57 | 183 | 3.2x | 0.82 | 0.85 | 0.89 | 0.90 |
| 11 444 restart 6000x4000 24MP Photoshop | 97 | 595 | 6.1x | 0.95 | 0.95 | 0.96 | 0.97 |
| 12 444 restart 11608x8708 101MP Phase One Photoshop | 245 | 954 | 3.9x | 0.93 | 0.92 | 0.95 | 0.93 |
| 13 gray restart 4288x2848 12MP camera D300 | 14 | 71 | 5.1x | 0.94 | 0.94 | 0.97 | 0.96 |
| 14 gray 7461x4974 37MP Photoshop | 55 | 398 | 7.3x | 0.93 | 0.94 | 0.93 | 0.94 |
| 15 progressive 444 5758x3838 22MP GIMP | 611 | 2033 | 3.3x | 0.99 | 0.99 | 1.00 | 0.98 |
| 16 progressive 420 1783x1637 3MP Lightroom | 16 | 32 | 2.0x | 0.88 | 0.90 | 0.92 | 0.92 |

- Arithmetic coding saves 10-20% over optimized Huffman on baseline files, 5-8% on progressive ones.
- A full decode is 1.9-7.3x slower than the Huffman original's, 4.6-6.4x on camera JPEGs.
- A 1/8 decode costs 62-99% of the full one, mostly 89-95%: entropy decoding dominates, as in progressive files.

## Camera raw: LibRaw renders

Total time from `unpack` through the copy out of LibRaw, in ms. Viewer: the whole `decode` as the image viewer's final
stage runs it, exposure matching and tone curve included. Linear and monochrome raws (08, 18, 19, 20, 25, 26, 27, 35, 36) have
no color filter array: their half-size rendering is full size.

Half size:

| File | Output | 12600KF ms | 12600KF viewer ms | Pi 4 ms | Pi / 12600KF | i3-2310M ms | 2310M / 12600KF |
|---|---|---|---|---|---|---|---|
| 01 ARW lossy small preview | 3984x2660 | 281 | 308 | 1278 | 4.5 | 1137 | 4.0 |
| 02 CR2 lossless JPEG 14-bit | 2898x1935 | 454 | 487 | 1741 | 3.8 | 1857 | 4.1 |
| 03 CR3 lossless 14-bit | 4095x2731 | 263 | 300 | 1063 | 4.0 | 1256 | 4.8 |
| 04 NEF lossless 14-bit | 4144x2760 | 736 | 763 | 2994 | 4.1 | 2694 | 3.7 |
| 05 NEF lossy 12-bit | 3689x2462 | 592 | 626 | 2242 | 3.8 | 2150 | 3.6 |
| 06 NEF uncompressed 14-bit | 4144x2760 | 155 | 190 | 812 | 5.2 | 744 | 4.8 |
| 07 NEF packed 14-bit | 3032x2020 | 96 | 126 | 480 | 5.0 | 455 | 4.7 |
| 08 NEFX Z8 merged linear 182MP | 16512x11008 | 2284 | 2390 | out of memory | | 10600 | 4.6 |
| 09 ORF lossless 12-bit | 2620x1956 | 441 | 472 | 1501 | 3.4 | 1476 | 3.3 |
| 11 RAF X-Trans lossless compressed 14-bit | 3132x2088 | 260 | 285 | 1490 | 5.7 | 1958 | 7.5 |
| 13 RAF GFX100 lossless compressed 16-bit | 5831x4373 | 881 | 931 | 4410 | 5.0 | 6192 | 7.0 |
| 14 IIQ Phase One 150MP no preview | 7102x5326 | 1584 | 1623 | 7165 | 4.5 | 6554 | 4.1 |
| 15 RW2 S1R high-res packed 14-bit | 8384x5610 | 946 | 1015 | 4988 | 5.3 | 4614 | 4.9 |
| 16 DNG lossless bayer small preview | 2610x1956 | 395 | 414 | 1470 | 3.7 | 1426 | 3.6 |
| 17 DNG uncompressed bayer no preview | 2880x1920 | 109 | 128 | 490 | 4.5 | 543 | 5.0 |
| 18 DNG lossless linear | 8224x5490 | 2416 | 2459 | 9424 | 3.9 | 8815 | 3.6 |
| 19 DNG deflate 16-bit float linear portrait | 3840x5760 | 798 | 834 | 3263 | 4.1 | 2605 | 3.3 |
| 20 DNG mono uncompressed 12-bit small preview | 5984x4000 | 421 | 443 | 2342 | 5.6 | 1767 | 4.2 |
| 21 3FR Hasselblad 16-bit uncompressed | 5832x4375 | 325 | 360 | 1840 | 5.7 | 1668 | 5.1 |
| 22 CR3 C-RAW lossy 14-bit | 3012x2010 | 167 | 193 | 583 | 3.5 | 748 | 4.5 |
| 24 ARW lossless 14-bit | 3514x2344 | 668 | 703 | 2326 | 3.5 | 2078 | 3.1 |
| 25 ARW lossless S YCbCr | 3516x2344 | 230 | 256 | 1048 | 4.6 | 886 | 3.9 |
| 26 CR2 sRAW YCbCr | 3000x2000 | 324 | 348 | 1362 | 4.2 | 1101 | 3.4 |
| 27 DNG ProRAW lossless linear 10-bit | 8064x6048 | 2398 | 2488 | 9520 | 4.0 | 8618 | 3.6 |
| 29 PEF compressed 14-bit | 3012x2012 | 397 | 436 | 1548 | 3.9 | 1400 | 3.5 |
| 30 PEF compressed 14-bit pixel shift 4 frames | 3112x2080 | 414 | 443 | 1620 | 3.9 | 1458 | 3.5 |
| 31 RAF X-Trans lossy compressed 14-bit | 3876x2589 | 377 | 407 | 2054 | 5.4 | 3024 | 8.0 |
| 32 RAF X-Trans uncompressed 14-bit crop | 2502x1674 | 79 | 104 | 399 | 5.1 | 440 | 5.6 |
| 33 RAF GFX50S II lossy compressed 14-bit | 4140x3104 | 438 | 458 | 2327 | 5.3 | 3388 | 7.7 |
| 34 RAF GFX50S uncompressed 14-bit rotated | 4140x3104 | 211 | 268 | 1176 | 5.6 | 1154 | 5.5 |
| 35 ARQ uncompressed 14-bit pixel shift 4 frames merged | 7968x5320 | 766 | 839 | 3063 | 4.0 | not measured | |
| 36 DNG mono lossless 14-bit full-size preview | 9536x6344 | 1496 | 1514 | 6595 | 4.4 | not measured | |

Full size:

| File | Output | 12600KF ms | 12600KF viewer ms | Pi 4 ms | Pi / 12600KF | i3-2310M ms | 2310M / 12600KF |
|---|---|---|---|---|---|---|---|
| 01 ARW lossy small preview | 7968x5320 | 970 | 1021 | 5378 | 5.5 | 6164 | 6.4 |
| 02 CR2 lossless JPEG 14-bit | 5796x3870 | 904 | 948 | 3840 | 4.2 | 4450 | 4.9 |
| 03 CR3 lossless 14-bit | 8191x5463 | 960 | 1041 | 5244 | 5.5 | 6563 | 6.8 |
| 04 NEF lossless 14-bit | 8288x5520 | 1464 | 1516 | 7246 | 4.9 | 8186 | 5.6 |
| 05 NEF lossy 12-bit | 7378x4924 | 1210 | 1266 | 5760 | 4.8 | 6612 | 5.5 |
| 06 NEF uncompressed 14-bit | 8288x5520 | 881 | 952 | 5096 | 5.8 | 6243 | 7.1 |
| 07 NEF packed 14-bit | 6064x4040 | 558 | 595 | 2732 | 4.9 | 3280 | 5.9 |
| 08 NEFX Z8 merged linear 182MP | 16512x11008 | 2218 | 2405 | out of memory | | 11038 | 5.0 |
| 09 ORF lossless 12-bit | 5240x3912 | 828 | 860 | 3507 | 4.2 | 3870 | 4.7 |
| 11 RAF X-Trans lossless compressed 14-bit | 6264x4176 | 2261 | 2322 | 18968 | 8.4 | 18736 | 8.3 |
| 13 RAF GFX100 lossless compressed 16-bit | 11662x8746 | 2525 | 2651 | crashed at the memory cap | | 18954 | 7.5 |
| 14 IIQ Phase One 150MP no preview | 14204x10652 | 3935 | 4072 | out of memory | | 25132 | 6.4 |
| 15 RW2 S1R high-res packed 14-bit | 16768x11220 | 4021 | 4224 | out of memory | | 28558 | 7.1 |
| 16 DNG lossless bayer small preview | 5220x3912 | 791 | 826 | 3488 | 4.4 | 3852 | 4.9 |
| 17 DNG uncompressed bayer no preview | 5760x3840 | 544 | 568 | 2608 | 4.8 | 3253 | 6.0 |
| 18 DNG lossless linear | 8224x5490 | 2370 | 2494 | 9514 | 4.0 | 8548 | 3.6 |
| 19 DNG deflate 16-bit float linear portrait | 3840x5760 | 792 | 824 | 3323 | 4.2 | 2613 | 3.3 |
| 20 DNG mono uncompressed 12-bit small preview | 5984x4000 | 423 | 447 | 2228 | 5.3 | 1780 | 4.2 |
| 21 3FR Hasselblad 16-bit uncompressed | 11664x8750 | 1988 | 2119 | 11894 | 6.0 | 14218 | 7.2 |
| 22 CR3 C-RAW lossy 14-bit | 6024x4020 | 623 | 671 | 2826 | 4.5 | 3598 | 5.8 |
| 24 ARW lossless 14-bit | 7028x4688 | 1254 | 1304 | 5663 | 4.5 | 6092 | 4.9 |
| 25 ARW lossless S YCbCr | 3516x2344 | 231 | 258 | 1041 | 4.5 | 890 | 3.9 |
| 26 CR2 sRAW YCbCr | 3000x2000 | 321 | 346 | 1374 | 4.3 | 1082 | 3.4 |
| 27 DNG ProRAW lossless linear 10-bit | 8064x6048 | 2407 | 2492 | 9533 | 4.0 | 8453 | 3.5 |
| 29 PEF compressed 14-bit | 6024x4024 | 876 | 910 | 3858 | 4.4 | 4100 | 4.7 |
| 30 PEF compressed 14-bit pixel shift 4 frames | 6224x4160 | 882 | 934 | 4058 | 4.6 | 4348 | 4.9 |
| 31 RAF X-Trans lossy compressed 14-bit | 7752x5178 | 3202 | 3235 | 24678 | 7.7 | 27065 | 8.5 |
| 32 RAF X-Trans uncompressed 14-bit crop | 5004x3348 | 1502 | 1599 | 12030 | 8.0 | 10796 | 7.2 |
| 33 RAF GFX50S II lossy compressed 14-bit | 8280x6208 | 1258 | 1345 | 7328 | 5.8 | 9227 | 7.3 |
| 34 RAF GFX50S uncompressed 14-bit rotated | 8280x6208 | 1044 | 1186 | 6212 | 6.0 | 6971 | 6.7 |
| 35 ARQ uncompressed 14-bit pixel shift 4 frames merged | 7968x5320 | 782 | 832 | 3057 | 3.9 | not measured | |
| 36 DNG mono lossless 14-bit full-size preview | 9536x6344 | 1479 | 1508 | 6596 | 4.5 | not measured | |

- Over the files both rendered, the Pi is 4.3x slower than the 12600KF at half size and 5.5x at full size. Over all
  files but 35 and 36 the 2310M is 4.3x and 6.1x slower, about the Pi's speed.
- The viewer's `decode` adds 1-32% to LibRaw's stages, a median 6%: 18-203 ms, the most on the largest renders.
- In the earlier harness's stage times, unpacking is mostly 3-5x slower on the Pi, 8-10x for the uncompressed NEF and
  3FR (06, 21); `dcraw_process` is 4-6x slower, except X-Trans full renders at 7.9-8.2x.
- In the same stage times, the 2310M unpacks mostly 3-4x slower, Fujifilm's compressed formats (11, 13, 31, 33) 7-9x;
  `dcraw_process` is 4-7x slower, X-Trans full renders 7-9x.
- The pixel-shift PEF (30) holds 4 raw frames: LibRaw renders only the first, in the time of a single-frame PEF from
  the same camera.
- The monochrome DNG (36) spends about 830 ms of its 1,480-1,500 in `unpack`. Its whole image is one lossless JPEG strip,
  and `lossless_dng_load_raw` decodes strips and tiles one after another.
- Under the Pi's 1.4 GB cap renders up to 51 MP fit. At 1.6 GB the 102 MP 3FR fits, as do the ARQ (35) and the 61 MP
  monochrome DNG (36), while the 102 MP GFX100 RAF, the IIQ, the RW2 and the NEFX still fail: the memory needed depends on
  the decoder, not on the pixel count alone.
- Uncapped, with zram and then a disk swapfile as swap: the GFX100 RAF renders full size in 15 s with almost no swapping,
  the IIQ in 48 s and the RW2 in 234 s with about 4 and 19 GB of swap traffic. The NEFX does not complete even at half
  size.
- An OpenMP build of LibRaw reports a failed allocation as "mempool overflowed", not as insufficient memory.
