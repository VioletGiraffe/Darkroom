# DCT-reduced decodes to planes, 2026-12-17

[← Back to the results](../../oscillation-cache-performance.md#dct-reduced-decodes-to-planes-i5-12600kf-2026-12-17)

The per-video results of "DCT-reduced decodes to planes": `tests/thumbnail-benchmark --oscillation-decode`, on the
i5-12600KF (all 49 videos) and the i5-8500T (22 videos, the AV1 ones skipped).

- Per video the busiest of up to 300 sampled frames, at its display size, encoded as the oscillation cache encodes it
  (JPEG quality 80, 4:2:0).
- One thread; one untimed decode each way, then 3 passes of 20 decodes each way.
- Release build, power throttling off; the 12600KF pinned to its P-cores; the 8500T from a RAM disk, on its 6 cores.
- These runs keep no per-pass rows: the benchmark reports each decode's median and its pass range.

## Files

- `decodes.csv`: one row per machine and video.
  - `frame`: the frame's stored size, not turned upright; `kb`: its JPEG's size; `at_s`: about where it shows;
    `frames_sampled`: how many frames were compared to find it.
  - `rgb_ms`: `ImageDecoding::decode` to RGB; `planes_N_8_ms`: `decodeYuv420Jpeg` at the DCT scale N/8, the decode
    oscillating playback uses. Each is the benchmark's "median decode over the passes".
  - `*_pass_range_pct`: the range of the three passes, in % of that median.
- The corpus's phone recordings, named by their recording time, are labelled: `phone-h264-1920x888.mp4`,
  `phone-hevc-2336x1080-1.mp4` and `-2.mp4`, `phone-hevc-4k-portrait-1.mp4` and `-2.mp4`.
