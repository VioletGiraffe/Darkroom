# Cold staged video decoding runs on the i5-8500T, 2026-12-18

[← Back to the results](../../video-thumbnail-performance.md)

Every timed grab of the 2026-12-18 cold `libav-staged` runs of `tests/thumbnail-benchmark` on the i5-8500T, from which the
tables in [video-thumbnail-performance.md](../../video-thumbnail-performance.md) are computed: its section "Staged decoding:
reads apart from decodes, 2026-12-18".

## Runs

| Run | Method | Threads |
|---|---|---|
| `8500t-cold-{preview,grab}-{short,long}-mixed-t1` | libav-mixed | 1 |
| `8500t-cold-{preview,grab}-{short,long}-mixed-t2` | libav-mixed | 2 |
| `8500t-cold-{preview,grab}-{short,long}-staged` | libav-staged | 3 decoding threads (2 GPU, 1 CPU) and 1 I/O thread |

- Positions: preview; keyframe for `grab`.
- Inputs, copied onto a fixed-size VHDX on the system disk, a 2.5" 5400 rpm HDD (WD10SPZX), mounted read-only:
  - `short`: the corpus's 22 files that are not AV1, which the UHD 630 does not decode;
  - `long`: 12 videos of 16-57 min.
- All runs: `--cold --evict`, with `--remount` running `scripts/cold_volume.ps1 -Remount` in place of the file cache's purge;
  Release build, power throttling off, all 6 cores, in the desktop session, the disk idle before each run, 2 timed passes.
- `-t1` runs one grab at a time.

## Files

- `grabs.csv`: one row per timed grab.
  - `ms`: the grab's time; a preview's is the sum of its 4 frames. In `libav-staged`, from the start of its read to the end
    of its decode, the wait for a decoding thread included.
  - `read_ms`, `wait_ms`, `decode_ms`: `libav-staged` only, -1 elsewhere; the read, the wait for a decoding thread, the decode.
  - `cpu_ms`: the process's CPU time during the grab, from its cycle count; -1 when other grabs ran at the same time.
  - `mean_luma`, `frame_time_s`: of the last frame grabbed.
  - `decoder`: empty: the benchmark records it in a warm-up pass, and cold runs have none.
- `passes.csv`: per pass of the 2- and 3-thread runs, the wall time and CPU time of all its grabs together. A 1-thread pass's
  time is the sum of its grabs' `ms`.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.

The corpus files keep their names, except its phone recordings, which have labels. The other videos, from a personal
collection, have labels as in [the 2026-12-18 run data](../video-decoding-2026-12-18/README.md).
