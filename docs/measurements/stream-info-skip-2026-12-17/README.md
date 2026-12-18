# Skipping the stream info for MP4 and MOV, i5-8500T, 2026-12-17

[← Back to the results](../../video-thumbnail-performance.md#skipping-it-for-mp4-and-mov-2026-12-17)

Every timed grab of the 8500T's desktop-session runs in "Skipping it for MP4 and MOV": `VideoDecoding` before and after it
skips `avformat_find_stream_info` for MP4 and MOV, two builds of `tests/thumbnail-benchmark`.

- `libav-hw` (DXVA2 on the UHD 630), first frame and keyframe at or before 10%, 256 px.
- `--threads 1` and `--threads 6`; two runs per build and thread count, alternating; 3 timed passes after a warm-up pass.
- 48 files from a RAM disk, read whole into the file cache first: the corpus without the interlaced AVCHD original, which
  crashes both builds at 6 threads.
- Release builds, power throttling off, all 6 cores, in the desktop session.
- The 12600KF's runs of the same A/B are not kept.

## Files

- `grabs.csv`: one row per timed grab.
  - `build`: `before` or `after` the skip; `run`: 1 or 2.
  - `mean_luma`, `frame_time_s`: of the frame grabbed.
  - `decoder`: the decoder of the same grab in the warm-up pass.
  - The 27 AV1 files fail in the warm-up pass, since the UHD 630 refuses AV1, and have no timed rows.
- `files.csv`: each video's codec (with the bit depth above 8), traits and display size.
- The corpus's phone recordings, named by their recording time, are labelled: `phone-h264-1920x888.mp4`,
  `phone-hevc-2336x1080-1.mp4` and `-2.mp4`, `phone-hevc-4k-portrait-1.mp4` and `-2.mp4`.
