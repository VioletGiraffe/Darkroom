# Hardware decoding capped at 2 previews on the i5-12600KF, 2026-12-18

[← Back to the results](../../video-thumbnail-performance.md)

Every timed grab of the `libav-mixed` runs of `tests/thumbnail-benchmark` on the i5-12600KF with the GeForce RTX 3070, from
which the tables in [video-thumbnail-performance.md](../../video-thumbnail-performance.md) are computed: its section
"Hardware decoding capped at 2 previews, GeForce RTX 3070".

## Runs

| Run | Methods | Inputs |
|---|---|---|
| `12600kf-mixed-t3`, `-t6` | libav, libav-mixed | The corpus and the 6 long videos; libav fails the 27 AV1 files |
| `12600kf-mixed-non-av1-t3`, `-t6` | libav-mixed | The same without the AV1 files: 28 videos |
| `12600kf-mixed-per-frame-t3`, `-t6`, `-per-frame-non-av1-t3`, `-t6` | as above | as above, with the earlier version of `libav-mixed` |

- `libav-mixed`, the version Darkroom's previews ship with: one `decodeExactFrames` call per preview, which opens the file
  once and holds one hardware slot for the whole video; AV1 takes a slot even when none is free; MPEG-2 and interlaced
  H.264 in software, the interlacing from the benchmark's full probe.
- The earlier version (`per-frame`): a slot taken and the file opened for each of the 4 frames; WMV3 also in software; AV1
  in hardware without a slot when none was free.
- `--positions preview --threads N`: N previews at once per method; 3 timed passes after a warm-up pass that reads the
  same bytes, so every read comes from the file cache.
- Release build, power throttling off, pinned to the 12 P-core logical processors, core parking off.

## Files

- `grabs.csv`: one row per timed grab.
  - `ms`: the preview's time: the `decodeExactFrames` call, or in the `per-frame` runs the sum of its 4 frames.
  - `cpu_ms`: -1: other grabs ran at the same time.
  - `mean_luma`, `frame_time_s`: of the last frame grabbed.
  - `decoder`: the decoder of the same grab in the warm-up pass. With `libav-mixed` it depends on the slots free at that
    moment, so a timed grab may have used the other one.
- `passes.csv`: per pass and method, the wall time and CPU time of all its grabs together.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.

The corpus files keep their names, except its phone recordings, which have labels. The long videos, from a personal
collection, have labels as in [the 2026-12-18 run data](../video-decoding-2026-12-18/README.md).
