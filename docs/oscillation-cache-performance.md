# Oscillation cache performance

[← Back to the benchmark](build.md#oscillation-cache)

The time to prepare oscillating playback's frame cache, measured with `tests/thumbnail-benchmark --oscillation`.
Software against hardware decoding, per CPU + GPU: [video-frame-extraction-performance.md](video-frame-extraction-performance.md).

## ffmpeg.exe, i5-12600KF, 2026-12-16

Conditions: release build; process pinned to the 6 P-cores (12 logical CPUs), core parking off, power throttling
disabled, ffmpeg exempted as it starts; files from the file cache; 3 timed passes after a warm-up pass. ffmpeg n9.1
LGPL build with libdav1d (2026-12-08), decoding in software, as the player runs it.

The 48-video test set, per video an interval of 5 s from 10% of the duration (the whole video when shorter): 8,461
frames, at the video's frame rate capped at 60 and its display size capped at 1920x1080. ms per frame: the summed
medians over passes, divided by the frames. KB: the cached JPEGs at `-q:v 2`.

| Videos | Files | Frames | ms per frame | KB per frame |
|---|---|---|---|---|
| All | 48 | 8,461 | 2.45 | 160 |
| Frames of 1.5 MP and up | 11 | 1,573 | 4.01 | 416 |
| Smaller frames (mostly 606x1080) | 37 | 6,888 | 2.10 | 102 |
| AV1 | 27 | 5,263 | 2.02 | 113 |
| H.264 | 12 | 2,026 | 2.15 | 226 |
| HEVC, 8-bit | 5 | 676 | 5.43 | 257 |
| HEVC 10-bit, 4K source | 1 | 101 | 11.51 | 316 |

- Per video: 0.1-1.6 s for a 5 s interval; the three passes' totals 20.8-21.0 s.
- The cache for 5 s of every video: 1,324 MB. A 30 s interval of 1080p at 60 fps would take about 1 GB at the
  1080p rate of 416 KB per frame.
- The slowest per frame: the 4K HEVC 10-bit source (11.5 ms) and two phone HEVC recordings cached at 606x1080 (7.1-7.5 ms).

## In-process against ffmpeg.exe, i5-12600KF + GeForce RTX 3070, 2026-12-16

The same conditions and videos; Qt 6.12.1's FFmpeg 9.0.2 in-process. `libav` and `libav-hw` run `prepareOscillationCache`:
frame-threaded decoding in software first or in hardware first (D3D11VA on an RTX 3070; H.264 always in software), the
frames' Y'CbCr 4:2:0 planes encoded as JPEG on the CPU pool. Qt's FFmpeg has no software AV1 decoder, so `libav` decodes
AV1 in hardware too. ffmpeg's JPEGs are 4:2:0 as well.

At JPEG quality 85, without optimized Huffman tables:

| Videos | Frames | ffmpeg.exe | libav | libav-hw |
|---|---|---|---|---|
| All (48) | 8,471 | 2.36 ms, 160 KB | 4.10 ms, 132 KB | 4.16 ms, 132 KB |
| Not AV1 (21) | 3,203 | 3.03 ms, 238 KB | 2.43 ms, 192 KB | 2.61 ms, 192 KB |
| H.264 (12) | 2,027 | 2.07 ms | 1.46 ms | 1.46 ms |
| HEVC, 8-bit (5) | 679 | 5.15 ms | 4.52 ms | 4.25 ms |
| HEVC 10-bit, 4K source (1) | 102 | 10.88 ms | 10.06 ms | 13.21 ms |
| AV1 (27) | 5,268 | 1.95 ms, 113 KB | 5.12 ms, 96 KB | 5.11 ms, 96 KB |

- ms per frame as before. The three passes' totals: ffmpeg.exe 20.0-20.1 s, libav 33.1-34.4 s, libav-hw 34.5-35.1 s.
- The in-process frame count is the request's expected count, one more than ffmpeg's on some videos.
- The in-process cache is 17% smaller than ffmpeg's (1,094 against 1,324 MB for the 48 videos).

Encoding, the 48 videos' distinct frames, each encoded on one thread at each quality, without and with optimized Huffman
tables:

| JPEG quality | KB per frame | Encode ms | Optimized: KB per frame | Encode ms |
|---|---|---|---|---|
| 80 | 114.2 | 1.33 | 111.6 | 3.80 |
| 85 | 133.2 | 1.37 | 130.7 | 4.06 |

The whole preparation, `libav` on the 21 videos not in AV1 (decoding in software), 3 passes within 0.3 s of each other:

| JPEG quality | ms per frame | KB per frame |
|---|---|---|
| 80 | 2.42 | 163 |
| 80, optimized tables | 2.72 | 160 |
| 85 | 2.42 | 192 |
| 85, optimized tables | 2.76 | 189 |

The decode bounds the preparation: the quality changes the size only, and optimized tables cost 12-14% of the time for 2%
of the size.

30 s intervals (2 passes), on the 21 videos not in AV1 and 5 AV1 videos; the whole video when shorter:

| Videos | Frames | ffmpeg.exe | libav, quality 85 |
|---|---|---|---|
| Not AV1 (21) | about 8,690 | 1.91 ms, 212 KB | 1.60 ms, 174 KB |
| AV1 (5) | about 5,120 | 1.86 ms | 6.13 ms |

- Both ffmpeg.exe and software decoding cost less per frame than over 5 s; the AV1 hardware path does not.
- The largest cache of one video: 260 MB in-process, 324 MB from ffmpeg.exe.

Where the hardware path's time goes, timed step by step on single runs: per AV1 frame about 0.7 ms decoding, 1.3-2.5 ms
copying the frame from the GPU, 0.6 ms scaling and 0.1-0.3 ms handing it to the encoder, all on the decoding thread;
opening, seeking and the last encodes about 2 ms per video. Copying each frame into a newly allocated buffer took about
twice as long as into the previous frame's buffers, which `FrameReader::pixels` now reuses: `libav-hw` went from 5.77 to 5.11 ms
per AV1 frame and from 15.82 to 13.21 ms per frame of the 4K HEVC 10-bit source. ffmpeg.exe decodes AV1 with libdav1d in
software, which Qt's FFmpeg lacks.

ffmpeg's frames had a higher mean green than the in-process ones, by 1 level on a phone video and 3-5 levels on two HD
videos, converted to RGB as each will be shown. Hypothesis, unverified: ffmpeg's JPEGs hold BT.709 samples that a JPEG
decoder reads as BT.601.

## Scaling in the encoder tasks, i5-12600KF + GeForce RTX 3070, 2026-12-16

The tables above were measured with the decoding thread scaling each frame to the cache size (swscale, `SWS_AREA`) before
handing it to the encoder. Compared here, on the same conditions and videos, `libav` at JPEG quality 80, 3 passes:
- **Decoding thread:** the scaling as above.
- **swscale threads:** swscale's own slice threads (`SwsContext::threads`, automatic count), still called from the decoding thread.
- **Encoder tasks:** each frame held by reference until its task on the CPU pool scales and encodes it, as `prepareOscillationCache` now does.

| ms per frame | Decoding thread | swscale threads | Encoder tasks |
|---|---|---|---|
| All (48) | 4.10 | 3.57 | 3.27 |
| Not AV1 (21) | 2.43 | 2.40 | 2.27 |
| H.264 (12) | 1.46 | 1.38 | 1.29 |
| HEVC, 8-bit (5) | 4.49 | 4.55 | 4.41 |
| HEVC 10-bit, 4K source (1) | 10.22 | 10.46 | 9.97 |
| AV1 (27) | 5.12 | 4.29 | 3.88 |

- The three passes' totals: 33.9-35.3 s, 27.9-31.0 s and 24.8-28.2 s.
- The encoder tasks' caches are byte-identical to the decoding thread's. swscale's slices change some frames: the cache came
  out 0.5 MB larger.

## Decoding a 4K frame for display, i5-12600KF, 2026-12-16

`--oscillation-decode` on `PE2_Leopard_4K.mkv`, HEVC 10-bit. The same conditions; one thread; 3 passes of 20 decodes each way.
The busiest of the clip's 101 frames, at 3840x2160 and quality 80: a 783 KB JPEG.

| Decoded to | ms per decode | Pass range |
|---|---|---|
| RGB, `ImageDecoding::decode` | 17.76 | 2% |
| Y'CbCr planes, `tj3DecompressToYUVPlanes8`, as `OscillatingPlayback` decodes each frame it shows | 10.70 | 8% |

`OscillatingPlayback` presents frames from a 16 ms timer on the GUI thread.

## DCT-reduced decodes to planes, i5-12600KF, 2026-12-17

Per video, on both machines: [the run data](measurements/oscillation-decode-dct-2026-12-17/README.md).

`--oscillation-decode` on the 49-video test set: per video the busiest frame at its display size, decoded to Y'CbCr
planes at each DCT scale. The same conditions; one thread; 3 passes of 20 decodes each way; pass ranges 1% median, 11%
at most.

| Decode | Time against the full decode to planes: median | Lowest | Highest | All 49, summed ms |
|---|---|---|---|---|
| RGB, `ImageDecoding::decode` | 1.58 | 1.17 | 2.27 | 267.1 |
| Planes, 8/8 | 1 | | | 167.1 |
| Planes, 7/8 | 2.15 | 1.72 | 3.47 | 370.0 |
| Planes, 6/8 | 1.37 | 1.22 | 1.94 | 234.4 |
| Planes, 5/8 | 1.13 | 1.06 | 1.51 | 193.8 |
| Planes, 4/8 | 0.84 | 0.72 | 0.89 | 139.9 |
| Planes, 3/8 | 0.83 | 0.75 | 0.87 | 138.2 |
| Planes, 2/8 | 0.77 | 0.66 | 0.86 | 127.7 |
| Planes, 1/8 | 0.64 | 0.51 | 0.72 | 106.1 |

- 7/8, 6/8 and 5/8 are slower than the full decode for every video; 4/8 and below are faster for every video.
- Median ms per decode at 8/8 and 4/8: 9.04 and 7.54 for the 6 4K frames, 2.94 and 2.48 for the 33 of 1.7 to 3.1 MP
  (mostly 1080p), 1.25 and 1.08 for the 10 smaller ones.
- libjpeg-turbo pads an odd reduced side to even. At 3/8 and 1/8, 33 of the 49 frames have an odd side; at 4/8 and 2/8, 1.
- The i5-8500T, the same build and conditions from a RAM disk, pinned to its 6 cores: 22 videos, the AV1 ones skipped
  (no software AV1 decoder for finding the busiest frame); pass ranges 1% median, 6% at most. Medians against the full
  decode: RGB 1.42; planes 7/8 1.83, 6/8 1.39, 5/8 1.09, 4/8 0.84, 3/8 0.82, 2/8 0.75, 1/8 0.59. 5/8 and above are slower
  than the full decode for every video, 4/8 and below faster for every video.
