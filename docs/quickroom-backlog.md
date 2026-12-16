# Quickroom improvement backlog

- Leaving fullscreen closes the viewer; a setting could keep it open behind the browser instead. The
  exit-fullscreen handler's return value already selects between the two.
- The player has no such hand-off: a video opened from the command line never reaches the browser.
- Drive/computer view above filesystem roots; today the path field is the way across drives.
- Opening several files at once starts one process each - no single-instance handover.
- Pasting a clipboard bitmap as a new file.
- Deduplicate the logging/message-handler block shared verbatim by both apps' `main.cpp`.
- SVG opens through the raster image path; zooming should re-render from the vector.
- AVIF, HEIC and JPEG XL are unsupported; all need the `kimageformats` plugins.
- AV1 videos get no thumbnail and do not play without AV1 hardware decoding (Intel before 11th gen Core, NVIDIA before
  RTX 30, Apple M1/M2, Raspberry Pi, VMs), in both apps' players too:
  - Qt's prebuilt FFmpeg has no software AV1 decoder on any platform.
  - Qt's player commits to its hardware path once the decoding device opens, without checking the codec, so it never reaches its software path.
  - Waiting on a Qt issue requesting libdav1d and that fallback.
- Camera raws LibRaw cannot render:
  - JPEG XL DNG (DNG 1.7): LibRaw decodes it only through Adobe's DNG SDK.
  - Lossy DNG: needs LibRaw built with libjpeg; our build has none.
  - Nikon High Efficiency NEF (Z 8, Z 9, Z f, Z6III): JPEG XS-based; LibRaw has no decoder for it.
- Pentax pixel-shift and HDR PEFs hold 4 and 3 raw frames; LibRaw renders only the first, so the half-size and full
  renderings show one unmerged frame.
- TIFF thumbnails, in both apps, decode the whole first image at full size: a reduced-size preview (IFD1, a SubIFD) is never used.
  They should use the preview and fall back to the full decode only when the file has none.
- Resize / convert:
  - No memory limit: full raw renderings take about 16 bytes per pixel, so many large raws at once can exhaust the RAM.
  - Each resize is single-threaded; a batch of fewer images than CPU workers could resize each one in parallel.
  - LibRaw's OpenMP threads add to the CPU pool's when several raws render at once.
