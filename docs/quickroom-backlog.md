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
- Low priority, an idea: after a seek, `VideoDecoding` could start H.264 at the next intra-coded packet, as it starts
  other codecs at the next keyframe. It now starts at whatever packet the seek lands on: H.264's parser flags only IDR
  and recovery-point pictures as keyframes, and an AVCHD file can have one in the whole file.
  - Affects only H.264 in containers without an index (MPEG-TS, AVCHD): thumbnails' keyframe grabs, and frame caches
    that start past the beginning.
  - Measured on an AVCHD file after a seek: decoder errors, about 1 s of frames lost, and decoding on an RTX 3070
    (DXVA2) 3.7x slower than from the start ([video-frame-extraction-performance.md](video-frame-extraction-performance.md)).
  - Why it could be worth doing:
    - Oscillating playback of an A-B range starting mid-video holds the first decoded frame over those lost frames: the
      motion freezes for about a second at that end.
    - AVCHD frame caches and thumbnails on NVIDIA GPUs decode several times slower than they need to.
    - Decoding pictures whose references are missing is where D3D11VA crashed; a cleaner start leaves other drivers
      less of that input.
  - FFmpeg's parser API (`av_parser_parse2`) reports each packet's picture type. Unverified: whether the AVCHD file's
    field-coded pictures recover cleanly from an intra-coded one.
- Camera raws LibRaw cannot render:
  - JPEG XL DNG (DNG 1.7): LibRaw decodes it only through Adobe's DNG SDK.
  - Lossy DNG: needs LibRaw built with libjpeg; our build has none.
  - Nikon High Efficiency NEF (Z 8, Z 9, Z f, Z6III): JPEG XS-based; LibRaw has no decoder for it.
- Pentax pixel-shift and HDR PEFs hold 4 and 3 raw frames; LibRaw renders only the first, so the half-size and full
  renderings show one unmerged frame.
- TIFF thumbnails, in both apps, decode the whole first image at full size: an embedded preview is never used. A scan of
  663 TIFFs from test stacks (2026-12-20) found previews in two places only, all thumbnail-sized:
  - Photoshop, Camera Raw and Lightroom (439 files): a JPEG in the Photoshop resource block (tag 34377, resource 1036),
    160 px on the long side from Photoshop, 256 px from Camera Raw and Lightroom. Photoshop Elements writes the block
    without one.
  - Capture One (51 files): IFD1 marked reduced-resolution, uncompressed 8-bit RGB, up to 257x386.
  - darktable, RawTherapee and files without a Software tag: none. No file had a SubIFD preview, an XMP or EXIF JPEG
    thumbnail, a tiled pyramid or BigTIFF.

  A preview this small covers only small tiles (the default is 160 logical px), so it needs the rule raw previews
  follow (`readEncodedImageForBox`). No libtiff needed: the `image-metadata` TIFF walker can follow SubIFDs and
  reduced-resolution chain IFDs (the two standard places), assemble an uncompressed preview from its strips, and read
  resource 1036 from the Photoshop block, a JPEG after a 28-byte header.
- Resize / convert:
  - No memory limit: full raw renderings take about 16 bytes per pixel, so many large raws at once can exhaust the RAM.
  - Each resize is single-threaded; a batch of fewer images than CPU workers could resize each one in parallel.
  - LibRaw's OpenMP threads add to the CPU pool's when several raws render at once.
