# Bundle decoders with automatic slice threads against one thread, 2026-12-19

[← Back to the results](../../video-thumbnail-performance.md)

Every timed grab of the 2026-12-19 `libav-staged` preview runs of `tests/thumbnail-benchmark` behind the section "Decoder
threads in bundle decodes, 2026-12-19" of [video-thumbnail-performance.md](../../video-thumbnail-performance.md).

## Runs

| Run | Machine | Inputs | Passes |
|---|---|---|---|
| `8500t-warm-t7-{auto,one}-{1,2}`, `8500t-warm-t3-{auto,one}` | i5-8500T, UHD 630 | the corpus and 12 long videos, from the file cache; 34 decode | 3 |
| `8500t-cold-{short,long}-t7-{auto,one}` | i5-8500T | cold from the VHDX: 22 short or 12 long videos | 2 |
| `12600kf-t14-{auto,one}-{1,2}`, `12600kf-t{6,3}-{auto,one}-1` | i5-12600KF, RTX 3070 | the corpus and 6 long videos, from the file cache | 3 |
| `8500t-pool{5,6}-{auto,one}-{1,2}` | i5-8500T | as `8500t-warm` | 3 |
| `pi-pool{3,4}-{auto,one}` | Raspberry Pi 4 | the corpus's 22 videos that decode there (no AV1), from the file cache | 2 |

- A test switch, read from the environment, set the bundle decoders' `thread_count` to 1 (`one`) in place of 0 (`auto`,
  FFmpeg's automatic count). The runs alternate in the order of their names' last digit; the Pi's in the order listed in
  the section.
- `pool`: `cpuThreadPool` hard-coded to that many workers, the dispatcher using one CPU task per worker beside its 2 GPU threads.
  5 on the 8500T and 3 on the Pi are the apps' count, logical processors - 1. Each pool size is its own build, the two
  alternating.
- The Pi decodes everything in software, with the Qt 6.12.1 kit's FFmpeg; not pinned. Each Pi run started below 61 °C; clock
  and throttling were sampled every 5 s: 1.8 GHz and no throttling in every timed pass, except one 1.78 GHz sample at the
  soft temperature limit (82 °C) 5 s before the end of `pi-pool4-one`.
- All runs: `libav-staged` only, on `VideoDecoding`'s dispatcher, preview grabs only (4 exact frames from 10% to 90%);
  Release build, power throttling off, all cores of the 8500T, the 12 P-core logical processors of the 12600KF, in the
  desktop session. The GPU was idle before the 12600KF runs.
- `-tN` (and `threads` in the tables): N decoders, 2 GPU threads and N - 2 CPU tasks. `t7` on the 8500T is the apps' setup (`cpuThreadPool` has 5 workers
  there); `t14` on the 12600KF has a CPU task per P-core logical processor the benchmark is pinned to (the apps' pool has 15).
- The 8500T's inputs are on its HDD, read on the I/O pool's one serial worker; the 12600KF's on NVMe.
- Cold: per pass, 10 warm-up grabs, then 150 MiB of another file read and the VHDX remounted, then the timed grabs.

## Files

- `grabs.csv`: one row per timed grab; the columns as in [the parser route's run data](../video-decoding-parser-route-2026-12-19/README.md).
  `decoder` and `route` are per grab.
- `passes.csv`: per pass, the wall time and CPU time of all its grabs together.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.

The corpus files keep their names, except its phone recordings, which have labels. The other videos, from a personal
collection, have labels as in [the 2026-12-18 run data](../video-decoding-2026-12-18/README.md).
