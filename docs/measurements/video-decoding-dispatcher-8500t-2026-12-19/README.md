# Video decoding on the dispatcher, i5-8500T, 2026-12-19

[← Back to the results](../../video-thumbnail-performance.md)

Every timed grab of the 2026-12-19 `libav-staged` runs of `tests/thumbnail-benchmark` on the i5-8500T with the UHD 630, from
which the table in [video-thumbnail-performance.md](../../video-thumbnail-performance.md) is computed: its section "Staged
decoding: reads apart from decodes, 2026-12-18", part "On the dispatcher, 2026-12-19".

## Runs

| Run | Inputs | Passes |
|---|---|---|
| `8500t-dispatcher-t6`, `-t3`; `8500t-dispatcher2-t6`, `-t3` | the corpus and 12 long videos; 34 decode | 3 |
| `8500t-dispatcher-hevc-t6`, `-t3`; `8500t-dispatcher2-hevc-t6`, `-t3` | the corpus's 6 HEVC files | 5 |
| `8500t-dispatcher-io2-t6`, `-t3`, `-hevc-t6`, `-hevc-t3` | as above | 3; 5 for HEVC |
| `8500t-ab-io1-hevc-t{6,3}-{1,2,3}`, `8500t-ab-io2-hevc-t{6,3}-{1,2,3}` | the corpus's 6 HEVC files | 5 |

- All runs: `libav-staged` only, on `VideoDecoding`'s dispatcher, `--positions keyframe,preview`, from the file cache after a
  warm-up pass; Release build, power throttling off, all 6 cores, in the desktop session. The inputs are on the HDD.
- `dispatcher` and `dispatcher2`: the same build run twice, the I/O pool's serial worker reading every file, as the apps do.
- `-io2`: a build for this test only, with that worker count raised to 2. `ab-io1` and `ab-io2` alternate the two builds, in
  the order of the run names' last digit, then threads 6 before 3, then `io1` before `io2`.
- `-tN`: N decoders, 2 GPU threads and N - 2 CPU tasks on the CPU pool; reads on the I/O pool while fewer than N bundles are
  being read or wait for a decoder.

## Files

- `grabs.csv`: one row per timed grab.
  - `ms`: the grab's time, from the start of its read to the end of its decode, the wait for a decoder included; a preview's
    covers its 4 frames.
  - `read_ms`, `wait_ms`, `decode_ms`: the read, the wait for a decoder, the decode.
  - `cpu_ms`: -1: other grabs ran at the same time.
  - `mean_luma`, `frame_time_s`: of the last frame grabbed.
  - `decoder`: from the warm-up pass.
- `passes.csv`: per pass and position, the wall time and CPU time of all its grabs together.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.

The corpus files keep their names, except its phone recordings, which have labels. The other videos, from a personal
collection, have labels as in [the 2026-12-18 run data](../video-decoding-2026-12-18/README.md).
