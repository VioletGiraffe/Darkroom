# JPEG reads by size class from the 8500T's HDD, 2026-12-18

[← Back to the results](../../image-thumbnail-performance.md#jpeg-reads-by-size-class-on-the-hdd-drive-cache-evicted-2026-12-18)

Every read of the runs in "JPEG reads by size class on the HDD, drive cache evicted": `tests/thumbnail-benchmark --images
--cold --evict <file> --threads N`, the read only, N = 1, 2, 3 and 4.

- Five sets on the system disk, a 2.5" 5400 rpm HDD (WD10SPZX):
  - `73-82 KB`: 5,200 copies of JPEG 22 and 30, alternating;
  - `381-505 KB`: 900 copies of JPEG 05 and 19, alternating;
  - `2.5 MB`: 160 copies of JPEG 32;
  - `37 MB`: 20 copies of JPEG 31;
  - `corpus`: the 32 corpus JPEGs as they lie on the disk.
- The class folders were written in name order in one go, and every set is read in name order.
- One run per set and thread count, threads ascending, each after the disk had read under 1 MB/s and been under 5% busy
  for two 5 s samples in a row: 3 passes for the classes, 5 for the corpus.
- Before every pass: one file made untimed, then 150 MiB of a 200 MiB file of random bytes read in 1 MiB chunks at
  random offsets, past the file cache, then the file cache purged.
- Release build, power throttling off, all 6 cores, in the desktop session.
- Corpus files are named by the descriptive part of their name, as the results doc names them.

## Files

- `reads.csv`: one row per file and pass, the benchmark's own columns after `set`; the corpus, `2.5 MB` and `37 MB` only.
  The two small classes' copies would add 73,000 rows of identical files: `passes.csv` has their pass times.
  - `read_ms`: the file's read.
  - The decode, fit, resize, color and orientation columns are -1: these runs time the read only.
- `passes.csv`: per set, thread count and pass, the wall time of all its reads and the MB they read. The eviction, the
  purge and the untimed file are outside it.
