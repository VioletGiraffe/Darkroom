# Oscillation cache performance

[← Back to the benchmark](build.md#oscillation-cache)

The time to prepare oscillating playback's frame cache, measured with `tests/thumbnail-benchmark --oscillation`.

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

## In-process against ffmpeg.exe, i5-12600KF, 2026-12-16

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

## Scaling in the encoder tasks, i5-12600KF, 2026-12-16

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

## Software first against hardware first, i5-12600KF, 2026-12-16

With the scaling in the encoder tasks: `libav` and `libav-hw` at quality 80, frames capped at the 1920x1080 screen. 5 s
intervals of the 48 videos (3 passes) and 30 s intervals of the 21 not in AV1 (2 passes). `libav-hw` was run again with the
GPU idle; its first run, with the GPU busy, is left out.

| ms per frame | 5 s: software first | 5 s: hardware first | 30 s: software first | 30 s: hardware first |
|---|---|---|---|---|
| H.264 (12), always in software | 1.35 | 1.28 | 0.99 | 0.98 |
| HEVC, 8-bit (5) | 4.44 | 2.81 | 3.35 | 2.08 |
| HEVC 10-bit, 4K source (1) | 10.01 | 7.37 | 10.10 | 6.23 |
| AV1 (27), always in hardware | 3.01 | 2.60 | | |
| VP9 (1) | 2.97 | 2.62 | 2.30 | 2.77 |
| MPEG-2 (1) | 0.71 | 3.40 | 0.65 | 2.23 |
| WMV3 (1) | 0.87 | 0.59 | 0.55 | 0.41 |
| Not AV1 (21) | 2.31 | 1.92 | 1.41 | 1.30 |
| All (48) | 2.75 | 2.34 | | |

- The passes' totals: at 5 s 21.5-25.4 s in software first, 18.6-21.0 s in hardware first; at 30 s 12.2-12.3 s and 11.2-11.4 s.
- The AV1 row differs between the columns although both decode it in hardware: the software-first run had the busy GPU.
