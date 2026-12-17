# Video frame extraction performance

[← Back to the benchmark](build.md#oscillation-cache)

Extracting video frames as images in software and on each hardware decoder, per CPU + GPU.
- Measured with `tests/thumbnail-benchmark --oscillation`: each frame of an interval is decoded, scaled to the frame cap and
  encoded as a JPEG, the way the [oscillation cache](oscillation-cache-performance.md) is prepared.
- `libav` decodes in software first, `libav-hw` in hardware first.
- The Raspberry Pi 4 section times decoding alone, with the system's FFmpeg.

## Software first against hardware first, i5-12600KF + GeForce RTX 3070, 2026-12-16

With the scaling in the encoder tasks: `libav` and `libav-hw` at quality 80, frames capped at the 1920x1080 screen. 5 s
intervals of the 48 videos (3 passes) and 30 s intervals of the 21 not in AV1 (2 passes). `libav-hw` was run again with the
GPU idle; its first run, with the GPU busy, is left out.

| ms per frame | 5 s: software first | 5 s: hardware first | 30 s: software first | 30 s: hardware first |
|---|---|---|---|---|
| H.264 (12), always in software | 1.35 | 1.28 | 0.99 | 0.98 |
| HEVC, 8-bit (5) | 4.44 | 2.81 | 3.35 | 2.08 |
| HEVC 10-bit, 4K source (1) | 10.01 | 7.37 | 10.10 | 6.23 |
| AV1 (27) | no software decoder | 2.60 | | |
| VP9 (1) | 2.97 | 2.62 | 2.30 | 2.77 |
| MPEG-2 (1) | 0.71 | 3.40 | 0.65 | 2.23 |
| WMV3 (1) | 0.87 | 0.59 | 0.55 | 0.41 |
| Not AV1 (21) | 2.31 | 1.92 | 1.41 | 1.30 |

- The passes' totals for the 21 videos not in AV1: at 5 s 7.3-7.5 s in software first, 5.9-6.3 s in hardware first; at 30 s
  12.2-12.3 s and 11.2-11.4 s.

## H.264 in hardware, i5-12600KF + GeForce RTX 3070, 2026-12-17

Timed with a temporary build that let H.264 try D3D11VA, which `VideoDecoding` then kept to software; the same conditions,
both methods in one run.

| ms per frame | Software | D3D11VA |
|---|---|---|
| 11 videos, 5 s (3 passes) | 1.23 | 2.93 |
| 11 videos, 30 s (2 passes) | 0.90 | 2.27 |
| AVCHD (MPEG-TS, 50i), 5 s (3 passes) | 2.15 | 13.80 |

- Software is faster on every video: 1.1-4x at 5 s. One iPhone 4 video stayed in software: the device refused its stream.
- The AVCHD file decoded without a crash in all 4 hardware runs.

## DXVA2, i5-12600KF + GeForce RTX 3070, 2026-12-17

The same conditions, with the temporary build limiting the hardware attempt to DXVA2 and letting H.264 try it; `libav-hw`
only. The 47 videos besides AVCHD at 5 s (3 passes), the 20 of them not in AV1 at 30 s (2 passes), AVCHD at 5 s (3 passes).
The software and D3D11VA columns are from the two sections above.

| ms per frame | 5 s: software | 5 s: D3D11VA | 5 s: DXVA2 | 30 s: software | 30 s: D3D11VA | 30 s: DXVA2 |
|---|---|---|---|---|---|---|
| H.264 (11) | 1.23 | 2.93 | 2.37 | 0.90 | 2.27 | 1.63 |
| HEVC, 8-bit (5) | 4.44 | 2.81 | 2.55 | 3.35 | 2.08 | 2.04 |
| HEVC 10-bit, 4K source (1) | 10.01 | 7.37 | 5.20 | 10.10 | 6.23 | 6.01 |
| AV1 (27) | no software decoder | 2.60 | 2.39 | | | |
| VP9 (1) | 2.97 | 2.62 | 2.15 | 2.30 | 2.77 | 2.52 |
| MPEG-2 (1) | 0.71 | 3.40 | 2.15 | 0.65 | 2.23 | 3.38 |
| WMV3 (1) | 0.87 | 0.59 | 0.43 | 0.55 | 0.41 | 0.39 |
| AVCHD (MPEG-TS, 50i) | 2.15 | 13.80 | 13.75 | | | |

- The DXVA2 passes' totals: at 5 s 19.5-22.3 s for all 47, 7.1-7.9 s for the 20 not in AV1; at 30 s 14.4-14.9 s.
- The iPhone 4 video was refused by DXVA2 too and decoded in software. AVCHD decoded without a crash in all 4 DXVA2 runs.

## Where H.264's hardware time goes, i5-12600KF + GeForce RTX 3070, 2026-12-17

A temporary build timed each step of `decodeOpenedSequence`, 5 s intervals, medians of 3 passes, ms per decoded frame:
- decoding: `FrameReader::next`;
- the copy: `FrameReader::pixels`.

Either step can hold the wait for the GPU to finish the frame, so the split does not isolate the copy.

| Video | Frames decoded | Software: decoding | D3D11VA: decoding | D3D11VA: copy |
|---|---|---|---|---|
| AVCHD (MPEG-TS, 50i), after the seek to 10% | 101 | 2.15 | 13.38 | 3.21 |
| AVCHD, from the start, no seek | 128 | 1.98 | 0.43 | 3.12 |
| AVCHD re-encoded by x264, closed GOP, MPEG-TS, after the seek | 111 | 2.40 | 0.51 | 3.12 |
| AVCHD re-encoded by x264, open GOP, MPEG-TS, after the seek | 111 | 2.35 | 0.60 | 3.06 |
| AVCHD stream copied into MKV, after the seek | 188 | 1.77 | 1.37 | 3.71 |
| Interlaced 1080 MKV, after the seek | 101 | 2.78 | 0.42 | 4.28 |
| Big Buck Bunny 1080p, after the seek | 361 | 1.43 | 0.60 | 2.94 |

| Video | Frames decoded | Software: decoding | DXVA2: decoding | DXVA2: copy |
|---|---|---|---|---|
| AVCHD, after the seek to 10% | 101 | 1.90 | 11.38 | 0.78 |
| AVCHD, from the start, no seek | 128 | 1.85 | 2.47 | 0.80 |
| AVCHD re-encoded by x264, closed GOP (`canon_hg10_avchd_50i_x264_mbaff_closed_gop.m2ts`), after the seek | 111 | 2.17 | 2.67 | 0.83 |

- D3D11VA waits for the GPU in the copy, DXVA2 in decoding. The two steps together take about the same on both: AVCHD from the
  start 3.55 ms per frame on D3D11VA against 3.27 on DXVA2, the closed-GOP re-encode 3.63 against 3.50.
- The seek into the AVCHD file makes the two steps together 4.7x slower on D3D11VA (16.6 ms per frame) and 3.7x on DXVA2
  (12.2), over the whole interval; software's decoding is barely affected. DXVA2's decoding there spread from 5.3 to 19.5 ms
  per frame between passes.
- After that seek every run prints FFmpeg's decoding errors (missing references, a field pair of a reference and a non-reference
  field, which FFmpeg does not implement); from the start there are none. The 125 frames of the interval come from only 101
  decoded frames after the seek, from 128 without it.
- The AVCHD stream: open GOPs of 15 frames; each field coded as a picture of its own (`field_pic_flag`); one keyframe-flagged
  packet in the file, the first.
- The x264 re-encodes keep the container, resolution, aspect, field order and GOP length, but code frames with per-macroblock
  interlacing. Neither MPEG-TS nor an open GOP slows them down after the seek.
- The MKV copy's only index entry is the first keyframe, so its seek goes back to the start: no errors, 188 frames decoded.

## Hardware decoding on an i3-2310M laptop: + HD Graphics 3000, + GeForce GT 640M, 2026-12-17

A laptop, Windows: the HD 3000 (driver 9.17.10.4229) drives the display; the GT 640M (driver 21.21.13.7654) is DXGI's second
adapter. Release build; power throttling disabled; 2 cores, 4 logical processors, no hybrid CPU to pin to. A temporary build
let H.264 try hardware and limited the hardware attempt to one device type, on the adapter given. Frames capped at the
1366x768 screen; in the desktop session. The 8500T's 20 videos at 5 s and 30 s, and the AVCHD file at 5 s; 2 timed passes,
each video's faster pass (the other machines: the median of their passes). Not run: HEVC and VP9 on the HD 3000, which has no decoder for either,
and VP9 on the GT 640M, which refused it.

| ms per frame, 5 s | i3-2310M, software | + HD 3000, DXVA2 | + HD 3000, D3D11VA | + GT 640M, D3D11VA | + GT 640M, DXVA2 |
|---|---|---|---|---|---|
| H.264 (11) | 10.30 | 6.52 ¹ | 8.58 ¹ | 7.97 | 7.51 |
| HEVC, 8-bit (5) | 35.69 | not run | not run | 50.95 ² | 45.88 ² |
| HEVC 10-bit, 4K source (1) | 81.33 | not run | not run | 106.94 ³ | 94.35 ³ |
| VP9 (1) | 19.26 | not run | not run | not run | not run |
| MPEG-2 (1) | 6.02 | 5.01 | 10.47 | 10.72 | 5.54 |
| WMV3 (1) | 2.98 | 2.90 ³ | 2.93 ³ | 2.16 | 1.28 |
| AVCHD (MPEG-TS, 50i) | 16.24 | 6.88 | 9.47 | 10.29 | 8.51 |

| ms per frame, 30 s | i3-2310M, software | + HD 3000, DXVA2 | + HD 3000, D3D11VA | + GT 640M, D3D11VA | + GT 640M, DXVA2 |
|---|---|---|---|---|---|
| H.264 (11) | 8.91 | 5.99 ¹ | 7.79 ¹ | 6.38 | 5.76 |
| HEVC, 8-bit (5) | 29.59 | not run | not run | 40.88 ² | 45.52 ² |
| HEVC 10-bit, 4K source (1) | 86.27 | not run | not run | 96.43 ³ | 100.79 ³ |
| VP9 (1) | 17.77 | not run | not run | not run | not run |
| MPEG-2 (1) | 6.88 | 5.44 | 11.00 | 6.93 | 7.44 |
| WMV3 (1) | 1.88 | 1.89 ³ | 1.88 ³ | 0.95 | 0.83 |

- ¹ 5 of the 11 refused and decoded in software: the 4 coded 1080x1920, and the iPhone 4's Baseline profile. On D3D11VA,
  4 of the 6 it decodes come out garbled, without an error ([video-thumbnail-performance.md](video-thumbnail-performance.md#i3-2310m-2026-12-17)).
- ² 2 of the 5 refused and decoded in software.
- ³ Refused and decoded in software.
- Spread between the 2 passes: software up to 8% at 5 s and 12% at 30 s; the HD 3000 up to 33% at 5 s and 2% at 30 s; the
  GT 640M up to 101% at 5 s (its HEVC on DXVA2) and 36% at 30 s.
- D3D9 lists only the HD 3000, so DXVA2 cannot open the GT 640M by adapter index: that creation fails.
  The GT 640M DXVA2 column comes from a build that exports `NvOptimusEnablement = 1`: D3D9's only adapter is then the GT 640M.
- Over ssh, in session 0, neither device type could create its device. FFmpeg opens the default adapter, the HD 3000, unless
  given another.

## Hardware decoding on an i5-8500T + UHD Graphics 630, 2026-12-17

Windows, the UHD 630's driver 27.20.100.8682, a 1920x1080 screen. Release build; power throttling disabled; all 6 cores; files from
the file cache after the warm-up pass, the disk idle before each run. The same temporary build as on the i3-2310M, in the desktop
session: H.264 allowed in hardware, the device type limited to one. The 20 videos not in AV1 and not AVCHD, at 5 s (3 passes)
and 30 s (2 passes); the UHD 630 decodes no AV1.

| ms per frame | 5 s: software | 5 s: D3D11VA | 5 s: DXVA2 | 30 s: software | 30 s: D3D11VA | 30 s: DXVA2 |
|---|---|---|---|---|---|---|
| H.264 (11) | 2.65 | 3.80 | 1.94 | 2.01 | 3.84 | 1.44 |
| HEVC, 8-bit (5) | 8.82 | 9.83 | 4.93 | 6.84 | 8.42 | 3.39 |
| HEVC 10-bit, 4K source (1) | 20.02 | 22.91 | 18.95 | 20.02 | 24.41 | 19.04 |
| VP9 (1) | 5.82 | 5.29 | 2.78 | 4.78 | 5.28 | 2.18 |
| MPEG-2 (1) | 1.52 | 4.15 | 1.81 | 1.51 | 5.00 | 1.69 |
| WMV3 (1) | 1.48 | 0.67 | 0.34 | 0.93 | 0.47 | 0.21 |
| All 20 | 4.65 | 5.72 | 3.13 | 2.93 | 4.63 | 1.89 |

- The passes' totals: at 5 s 14.3-14.4 s in software, 17.0-18.1 s on D3D11VA, 9.7-9.8 s on DXVA2; at 30 s 23.7-23.8 s,
  37.1-37.9 s and 15.3 s.
- One H.264 video, from an iPhone 4, was refused by both device types and decoded in software.
- AVCHD (MPEG-TS, 50i), 5 s, 3 passes: 4.48 ms per frame in software, 4.31 on D3D11VA, 2.97 on DXVA2.

## Hardware decoders on a Raspberry Pi 4 (Cortex-A72 + VideoCore VI), 2026-12-17

Qt's FFmpeg has no path to the Pi 4's decoders: it decodes in hardware through VA-API or CUDA only, and the Pi has no VA-API
driver. Timed instead with the system's FFmpeg 7.1.6 (Raspberry Pi's build, Debian 13, kernel 6.18): whole files decoded to
`-f null`, decode only, nothing scaled or encoded; 3 runs each, within 2%; no throttling, 1.8 GHz under load. Wall time:

| Video, frames | Software (4 cores) | Hardware | Hardware path |
|---|---|---|---|
| H.264 1080p60, 600 | 6.74 s | 6.64 s | `h264_v4l2m2m` |
| H.264 1080p24, 101 | 1.88 s | 1.19 s | `h264_v4l2m2m` |
| HEVC 1080p30, 300 | 5.92 s | 1.88 s | `-hwaccel drm` |
| HEVC 10-bit 4K, 101 | 11.10 s | 4.32 s | `-hwaccel drm` |

- The CPU time: 6.6-41.8 s in software, 0.1-3.3 s in hardware.
- `hevc_v4l2m2m`, `mpeg2_v4l2m2m` and `vp9_v4l2m2m` failed to open: the Pi 4 decodes HEVC through the stateless decoder only,
  and has no MPEG-2 or VP9 decoder.
- The HEVC frames stay in GPU memory (DRM PRIME): the copy to memory, and its conversion from the decoder's column layout, are
  not timed.

This pipeline in software on the Pi: the Qt 6.12.1 kit, frames capped at a 1920x1080 offscreen screen, the 8500T's 20 videos.
One video per run, each run started below 61 °C; the faster of 2 passes; 1.8 GHz and no throttling throughout, 56-76 °C.

| ms per frame | 5 s | 30 s |
|---|---|---|
| H.264 (11) | 13.18 | 10.88 |
| HEVC, 8-bit (5) | 41.01 | 32.08 |
| HEVC 10-bit, 4K source (1) | 113.26 | 112.84 |
| VP9 (1) | 24.43 | 20.92 |
| MPEG-2 (1) | 8.82 | 9.41 |
| WMV3 (1) | 3.09 | 2.04 |
| AVCHD (MPEG-TS, 50i) | 20.0 ¹ | |

- ¹ From an earlier run of the AVCHD file alone, without the cooldown rule: 1.8 GHz, no throttling.
- Spread between the 2 passes: up to 5% at 5 s, 2% at 30 s.
- Back to back, all 20 videos in one run heated the SoC to 80-85 °C, and the firmware's soft temperature limit capped the
  clock at 0.60-1.80 GHz.
