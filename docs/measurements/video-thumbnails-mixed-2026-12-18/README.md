# Keyframe thumbnails with hardware decoding capped at 2, i5-12600KF and i5-8500T, 2026-12-18

[← Back to the results](../../video-thumbnail-performance.md)

Every timed grab of the keyframe thumbnail runs of `tests/thumbnail-benchmark` comparing `libav-mixed` with `libav` and
`libav-hw`, from which the tables in [video-thumbnail-performance.md](../../video-thumbnail-performance.md) are computed: its
section "Keyframe thumbnails with hardware decoding capped at 2, 2026-12-18".

## Runs

| Run | Machine | Passes | Inputs |
|---|---|---|---|
| `12600kf-thumb-t6`, `-t3` | i5-12600KF, GeForce RTX 3070 | 5 | The 49-file corpus and 6 long videos: 55 |
| `8500t-thumb-t6`, `-t3` | i5-8500T, UHD Graphics 630 | 20 | The 49-file corpus and 12 long videos: 61; the 27 AV1 files fail in every method |

- `libav`: software; `libav-hw`: hardware first (DXVA2); `libav-mixed`: `HardwareWhenSlotFree`, 2 hardware slots, as
  Darkroom's previews decode. `libav` fails the AV1 files on both machines.
- `--positions keyframe --threads N`: N thumbnails at once per method; timed passes after a warm-up pass that reads the same
  bytes, so every read comes from the file cache.
- Release build, power throttling off, pinned to the P-core logical processors (12 on the 12600KF, 6 on the 8500T); core
  parking off on the 12600KF; the 8500T in the desktop session, its disk idle before each run.
- The 8500T ran 20 passes: with 5, its hardware-first pass times ranged 0.40-0.82 s at 6 threads.

## Files

- `grabs.csv`: one row per timed grab.
  - `cpu_ms`: -1: other grabs ran at the same time.
  - `decoder`: the decoder of the same grab in the warm-up pass. With `libav-mixed` it depends on the slots free at that
    moment, so a timed grab may have used the other one.
- `passes.csv`: per pass and method, the wall time and CPU time of all its grabs together.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.

The corpus files keep their names, except its phone recordings, which have labels. The long videos, from a personal
collection, have labels as in [the 2026-12-18 run data](../video-decoding-2026-12-18/README.md).
