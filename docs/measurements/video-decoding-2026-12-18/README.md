# Video decoding runs, 2026-12-18

[← Back to the results](../../video-thumbnail-performance.md)

Every timed grab of the 2026-12-18 runs of `tests/thumbnail-benchmark`, from which the tables in
[video-thumbnail-performance.md](../../video-thumbnail-performance.md) are computed: its sections "Video previews, GeForce
RTX 3070", "Video previews cold from an HDD", "The GPU's clocks during hardware previews" and "Video previews and thumbnails
with CPU time, UHD Graphics 630".

## Runs

| Run | Machine | Positions | Methods | Inputs and procedure |
|---|---|---|---|---|
| `12600kf-preview-cached-t1`, `-t2`, `-t3`, `-t4`, `-t6` | i5-12600KF + RTX 3070 | preview | libav, libav-hw | The corpus and 6 long videos, read whole into the file cache, then a warm-up pass |
| `12600kf-preview-cold-t1`, `-t2`, `-t3` | i5-12600KF + RTX 3070 | preview | libav, libav-hw | 25 videos on an HDD, `--cold` |
| `12600kf-gpu-dxva2-t1`, `12600kf-gpu-d3d11va-t1` | i5-12600KF + RTX 3070 | preview | libav-hw | The 6 long videos, from the file cache; `--hw-device d3d11va` for the second |
| `12600kf-gpu-dxva2-t6` | i5-12600KF + RTX 3070 | preview | libav-hw | The corpus and the 6 long videos, from the file cache |
| `8500t-preview-t1`, `-t2`, `-t3`, `-t6` | i5-8500T + UHD 630 | preview | libav, libav-hw, libav-mixed | The corpus and 5 long videos on an HDD, a warm-up pass only |
| `8500t-grab-t1`, `-t2`, `-t4`, `-t6` | i5-8500T + UHD 630 | first, keyframe | libav, libav-hw, libav-mixed | As above |

- `-tN`: N threads per method and position. `-t1` runs one grab at a time: `12600kf-preview-cached-t1` and the 8500T's
  `-t1` runs in one random order across the methods, the cold and GPU runs one method after another (`--threads 1`).
- All runs: Release build, power throttling off, 3 timed passes. The 12600KF runs are pinned to its 12 P-core logical
  processors, with core parking off; the 8500T runs use all 6 cores, in the desktop session.
- Only the 8500T runs record CPU time: the 12600KF runs predate it.
- The 12600KF's `nvidia-smi` logs cover the three `12600kf-gpu-*` runs, sampled every 100 ms, from 3 s before the decoder's
  first load to 3 s after its last.

## Files

- `grabs.csv`: one row per timed grab.
  - `ms`: the grab's time; a preview's is the sum of its 4 frames.
  - `cpu_ms`: the process's CPU time during the grab, from its cycle count; -1 when other grabs ran at the same time, empty
    when the run predates it.
  - `mean_luma`, `frame_time_s`: of the last frame grabbed.
  - `decoder`: the decoder of the same grab in the warm-up pass; empty in the cold runs, which have none.
- `passes.csv`: per threaded or cold pass and method, the wall time and CPU time of all its grabs together.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.
- `nvidia-smi-*.csv`: P-state, video and graphics clocks, decoder and GPU utilization.

The corpus files keep their names, except its phone recordings, named by their recording time: `phone-h264-1920x888.mp4`,
`phone-hevc-2336x1080-1.mp4` and `-2.mp4`, `phone-hevc-4k-portrait-1.mp4` and `-2.mp4`. The other videos, from a personal
collection, have labels instead:

| Label | Video | In the results doc |
|---|---|---|
| `web-1080p-series-1.mkv` to `-4` | H.264 1920x960 web episodes, 2.65 s between keyframes, ~57 min | the 57 min video |
| `bluray-1080p-series-1.mkv` to `-4` | H.264 1080p episodes, 4.98 s between keyframes, ~44 min | the 44 min video and its series |
| `dvdrip-480p-series-1.mkv` to `-5` | H.264 640x480 episodes, 2.52 s between keyframes, ~24 min | the 24 min video |
| `concert-1080p-1.mp4` to `-4` | H.264 1080p25 MP4 concerts, 1.2 s between keyframes, ~25 min | the 25 min MP4 |
| `concert-1080p-75min.mkv` | H.264 1080p progressive concert, 75 min | |
| `dvd-concert-1.vob` to `-5` | MPEG-2 480i DVD video; `-1` is 16 min | the VOB |
| `bluray-1080i-concert-1.m2ts`, `-2` | H.264 1080i MPEG-TS; `-1` 46 min, `-2` 3 min | the M2TS |

Only the first of each series is among the long videos of the cached and 8500T runs; the cold runs have all of them.
