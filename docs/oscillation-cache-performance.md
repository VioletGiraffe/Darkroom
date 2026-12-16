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
