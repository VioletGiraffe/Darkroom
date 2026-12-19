# The read stage, and the codec parser in place of the stream info, 2026-12-19

[← Back to the results](../../video-thumbnail-performance.md)

Every timed grab and read of the 2026-12-19 `libav-staged` runs of `tests/thumbnail-benchmark` behind the section "The read
stage and the codec parser, 2026-12-19" of [video-thumbnail-performance.md](../../video-thumbnail-performance.md).

## Runs

| Run | Machine | Build | Inputs | Passes |
|---|---|---|---|---|
| `8500t-r1-warm-t6`, `-t3` | i5-8500T, UHD 630 | before the change, logging each read's split | the corpus and 12 long videos, from the file cache; 34 decode | 3 |
| `8500t-r1-cold-{preview,grab}-{short,long}-t3` | i5-8500T | as above | cold from the VHDX: 22 short or 12 long videos | 2 |
| `8500t-parser-warm-t6`, `-t3` | i5-8500T | the parser route | as `r1-warm` | 3 |
| `8500t-parser-cold-...`, `8500t-parser2-cold-...` | i5-8500T | the parser route; `parser2` also logs each grab's route and decoder | as `r1-cold`, two sessions | 2 |
| `12600kf-parser-t6`, `-t3` | i5-12600KF, RTX 3070 | the parser route, before the container duration without the stream info | the corpus and 6 long videos, from the file cache | 3 |
| `12600kf-parser-hevc-t6`, `-t3` | i5-12600KF | as above | the corpus's 6 HEVC files | 5 |

- All runs: `libav-staged` only, on `VideoDecoding`'s dispatcher; Release build, power throttling off, all cores of the 8500T,
  the 12 P-core logical processors of the 12600KF, in the desktop session. The GPU was idle before the 12600KF runs.
- `-tN`: N decoders, 2 GPU threads and N - 2 CPU tasks; reads on the I/O pool while fewer than N bundles are being read or
  wait for a decoder. The 8500T's inputs are on its HDD, read on the I/O pool's one serial worker; the 12600KF's on NVMe.
- Cold: per pass, 10 warm-up grabs, then 150 MiB of another file read and the VHDX remounted, then the timed grabs.
- `grab` runs: the keyframe at or before 10% of the duration. `preview` runs: 4 exact frames from 10% to 90%.

## Files

- `grabs.csv`: one row per timed grab.
  - `ms`: from the start of its read to the end of its decode; a preview's covers its 4 frames.
  - `read_ms`, `wait_ms`, `decode_ms`: the read, the wait for a decoder, the decode.
  - `decoder`: per grab in the `parser2` runs; in the warm runs, from the warm-up pass; empty in the other cold runs.
    A hardware decode names its device: `h264 + dxva2`.
  - `route`: the read's `DecoderRoute`, `parser2` runs only.
- `passes.csv`: per pass and position, the wall time and CPU time of all its grabs together.
- `reads.csv`: the `r1` runs' reads, one row per `readPackets` call, from a build timing each step inside it.
  - `timed`: 1 for the timed grabs' reads; 0 for the warm-up pass's and the cold runs' warm-up grabs'.
  - `stream_info`: 1 when `avformat_find_stream_info` ran.
  - `*_wall_ms`: wall time of the open (`avformat_open_input` and finding the stream), the stream info, and the seeks and
    packet reads with the file's close.
  - `*_cpu_ms`: the thread's CPU cycles over the same steps, converted at a rate calibrated against wall time, which can
    read up to about 15% high.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.

The corpus files keep their names, except its phone recordings, which have labels. The other videos, from a personal
collection, have labels as in [the 2026-12-18 run data](../video-decoding-2026-12-18/README.md).
