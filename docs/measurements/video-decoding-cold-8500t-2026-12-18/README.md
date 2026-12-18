# Cold video decoding runs on the i5-8500T, 2026-12-18

[← Back to the results](../../video-thumbnail-performance.md)

Every timed grab of the 2026-12-18 cold runs of `tests/thumbnail-benchmark` on the i5-8500T, from which the tables in
[video-thumbnail-performance.md](../../video-thumbnail-performance.md) are computed: its section "Cold previews and
thumbnails, drive cache evicted, UHD Graphics 630".

## Runs

| Run | Positions | Methods | Eviction |
|---|---|---|---|
| `8500t-cold-{preview,grab}-{short,long,copies}-t1`, `-t2` | preview; keyframe for `grab` | libav, libav-hw | 150 MiB in 1 MiB chunks at random offsets |
| `8500t-noevict-preview-short-t1` to `-t3` | preview | libav, libav-hw, libav-mixed | none |
| `8500t-noevict-{preview,grab}-copies-t1` to `-t3` | preview; first and keyframe for `grab` | libav, libav-hw, libav-mixed | none |
| `8500t-evict-sequential-{preview,grab}-copies-t1` | preview; first and keyframe for `grab` | libav, libav-hw, libav-mixed | one sequential 150 MiB read |
| `8500t-evict-scattered-{preview,grab}-copies-t1` | preview; first and keyframe for `grab` | libav, libav-hw, libav-mixed | as the `8500t-cold-*` runs |

- Inputs, on the system disk, a 2.5" 5400 rpm HDD (WD10SPZX):
  - `short`: the corpus; its 27 AV1 files fail in pass 1 and are not run again.
  - `long`: 12 videos of 16-57 min.
  - `copies`: `web-1080p-series-1.mkv` and two byte-identical copies of it, each in another place on the disk.
- All runs: `--cold`, Release build, power throttling off, all 6 cores, in the desktop session, the disk idle before each
  run, 3 timed passes.
- Eviction: what each purge of the file cache reads first, from a 200 MiB file of random bytes, past the file cache.
- `-tN`: N threads per method and position. `-t1` runs one grab at a time, one method after another.

## Files

- `grabs.csv`: one row per timed grab.
  - `ms`: the grab's time; a preview's is the sum of its 4 frames.
  - `cpu_ms`: the process's CPU time during the grab, from its cycle count; -1 when other grabs ran at the same time.
  - `mean_luma`, `frame_time_s`: of the last frame grabbed.
  - `decoder`: empty: the benchmark records it in a warm-up pass, and cold runs have none.
- `passes.csv`: per pass and method of the 2- and 3-thread runs, the wall time and CPU time of all its grabs together. A
  1-thread pass's time is the sum of its grabs' `ms`.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.

The corpus files keep their names, except its phone recordings, which have labels. The other videos, from a personal
collection, have labels as in [the 2026-12-18 run data](../video-decoding-2026-12-18/README.md), and the copies
`web-1080p-series-1-copy-1.mkv` and `-copy-2.mkv`.
