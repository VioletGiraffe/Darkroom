# Image reads from the 8500T's HDD by thread count, 2026-12-17

[← Back to the results](../../image-thumbnail-performance.md#more-read-threads-on-the-hdd-2026-12-17)

Every read of the runs in "More read threads on the HDD": `tests/thumbnail-benchmark --images --cold --threads N`, the read
only, N = 1, 2, 3, 4 and 6.

- Two sets: the 29 raws (27 embedded previews and 2 raws without a preview, read whole) and the 32 JPEGs, read whole.
- One run of 5 passes per set and thread count, threads ascending, each run after the disk idle check.
- The 8500T's 2.5" HDD (WD10SPZX). Release build, power throttling off, all 6 cores.
- Files are named by the descriptive part of their name, as the results doc names them.

## Files

- `reads.csv`: one row per file and pass, the benchmark's own columns after `set`.
  - `read_ms`: the file's read; `bytes_read`: what the read calls returned.
  - The decode, fit, resize, color and orientation columns are -1: these runs time the read only.
- `passes.csv`: per set, thread count and pass, the wall time of all its reads and the MB they returned.
