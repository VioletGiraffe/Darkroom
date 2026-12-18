# Staged video decoding runs, 2026-12-18

[← Back to the results](../../video-thumbnail-performance.md)

Every timed grab of the 2026-12-18 warm `libav-staged` runs of `tests/thumbnail-benchmark`, from which the tables in
[video-thumbnail-performance.md](../../video-thumbnail-performance.md) are computed: its section "Staged decoding: reads
apart from decodes, 2026-12-18".

## Runs

| Run | Inputs | Passes |
|---|---|---|
| `12600kf-staged-t6`, `-t3` | the corpus and 6 long videos (55) | 3 |
| `12600kf-hevc-t6`, `-t3` | the corpus's 6 HEVC files | 5 |
| `8500t-staged-t6`, `-t3` | the corpus and 12 long videos; 34 decode | 3 |
| `8500t-hevc-t6`, `-t3` | the corpus's 6 HEVC files | 5 |

- All runs: `libav-mixed` and `libav-staged`, `--positions keyframe,preview`, from the file cache after a warm-up pass;
  Release build, power throttling off, pinned to the P-cores. The 12600KF with the RTX 3070, core parking off; the 8500T
  with the UHD 630, in the desktop session.
- `-tN`: N threads per method and position. `libav-staged` has N decoding threads, 2 of them GPU threads, and N I/O threads.
- `12600kf-staged-*` ran before the `PrefersHardware` route: HEVC and VP9 above 1080p or 8 bits went to whichever decoding
  thread was free. All other runs have it.

## Files

- `grabs.csv`: one row per timed grab.
  - `ms`: the grab's time; a preview's is the sum of its 4 frames. In `libav-staged`, from the start of its read to the end
    of its decode, the wait for a decoding thread included.
  - `read_ms`, `wait_ms`, `decode_ms`: `libav-staged` only, -1 elsewhere; the read, the wait for a decoding thread, the decode.
  - `cpu_ms`: -1: other grabs ran at the same time.
  - `mean_luma`, `frame_time_s`: of the last frame grabbed.
  - `decoder`: from the warm-up pass.
- `passes.csv`: per pass, method and position, the wall time and CPU time of all its grabs together.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.

The corpus files keep their names, except its phone recordings, which have labels. The other videos, from a personal
collection, have labels as in [the 2026-12-18 run data](../video-decoding-2026-12-18/README.md).
