# Regenerates VideoDecodingTests' videos in this folder.
# Needs an ffmpeg with h264_vulkan and hevc_vulkan and a GPU whose Vulkan driver encodes both: libopenh264 and h264_mf make no B-frames.
# Also needs libx264: h264_vulkan codes no interlaced H.264.
param([string]$Ffmpeg = 'ffmpeg')
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

function Invoke-Ffmpeg
{
	& $Ffmpeg -hide_banner -loglevel error -y @args
	if ($LASTEXITCODE -ne 0) { throw "ffmpeg failed: $args" }
}

# 30 frames at 10 fps; frame N is a flat gray of luma 16 + 7N, so a decoded frame gives its own index.
# A keyframe every 10 frames (0, 1 and 2 s) and 2 B-frames: an exact decode decodes forward from a keyframe and reorders.
Invoke-Ffmpeg -init_hw_device vulkan=gpu -filter_hw_device gpu -f lavfi -i "nullsrc=s=256x256:r=10:d=3,format=yuv420p,geq=lum='16+7*N':cb=128:cr=128" `
	-vf 'format=nv12,hwupload' '-c:v' h264_vulkan -qp 8 -g 10 -bf 2 -color_range tv frames.mp4
# The same stream in Matroska
Invoke-Ffmpeg -i frames.mp4 -c copy frames.mkv
# The same stream in MPEG-TS, which has no index: a seek lands by decode time, and the frames start at the next keyframe
Invoke-Ffmpeg -i frames.mp4 -c copy frames.ts
# The same stream in Matroska with half a second without a frame before frame 20
Invoke-Ffmpeg -i frames.mp4 -c copy '-bsf:v' 'setts=pts=PTS+gte(N\,20)*0.5/TB:dts=DTS+gte(N\,20)*0.5/TB' frames-gap.mkv
# The same stream in AVI, which has no presentation times: the last decoded frame has no timestamp. A tick is one frame.
Invoke-Ffmpeg -i frames.mp4 -c copy '-bsf:v' 'setts=time_base=1/10:pts=PTS*TB*10:dts=DTS*TB*10' frames.avi
# The same video 0.5 s after the start of an audio track: the container starts before the video stream
Invoke-Ffmpeg -f lavfi -i anullsrc=r=8000:cl=mono -itsoffset 0.5 -i frames.mp4 -map 0:a -map 1:v '-c:v' copy '-c:a' aac -t 3.5 audio-first.mkv
# HEVC MP4s at 10 and 8 bits, 10 frames of 256x256: their bit depth comes from the HEVC parser when VideoDecoding skips the stream info
Invoke-Ffmpeg -init_hw_device vulkan=gpu -filter_hw_device gpu -f lavfi -i "nullsrc=s=256x256:r=10:d=1,format=yuv420p10le,geq=lum=512:cb=512:cr=512" `
	-vf 'format=p010,hwupload' '-c:v' hevc_vulkan '-profile:v' main10 -qp 20 hevc-10bit.mp4
Invoke-Ffmpeg -init_hw_device vulkan=gpu -filter_hw_device gpu -f lavfi -i "nullsrc=s=256x256:r=10:d=1,format=yuv420p,geq=lum=128:cb=128:cr=128" `
	-vf 'format=nv12,hwupload' '-c:v' hevc_vulkan -qp 20 hevc-8bit.mp4
# 25 flat frames of 256x256 in interlaced H.264. The MP4 muxer writes no field order for H.264: VideoDecoding gets it from the H.264 parser when it
# skips the stream info. The Matroska copy's header states it.
Invoke-Ffmpeg -f lavfi -i "nullsrc=s=256x256:r=25:d=1,format=yuv420p,geq=lum=128:cb=128:cr=128,setfield=tff" '-c:v' libx264 -flags +ildct+ilme h264-interlaced.mp4
Invoke-Ffmpeg -i h264-interlaced.mp4 -c copy h264-interlaced.mkv
# 5 flat frames of 128x96 with a sample aspect of 2:1 and a 90-degree display rotation: shown as 96x256
$anamorphic = Join-Path ([IO.Path]::GetTempPath()) 'anamorphic.mp4'
Invoke-Ffmpeg -f lavfi -i "nullsrc=s=128x96:r=10:d=0.5,format=yuv420p,geq=lum=128:cb=128:cr=128,setsar=2" '-c:v' libx264 $anamorphic
Invoke-Ffmpeg -display_rotation:v 90 -i $anamorphic -c copy anamorphic-rotated.mp4
Remove-Item $anamorphic
# 5 flat frames of 128x96 whose sample aspect of 2:1 and PQ transfer are in the H.264 stream alone, not in the MP4's header, with a phone's tags
$untagged = Join-Path ([IO.Path]::GetTempPath()) 'untagged.mp4'
Invoke-Ffmpeg -f lavfi -i "nullsrc=s=128x96:r=10:d=0.5,format=yuv420p,geq=lum=128:cb=128:cr=128,setsar=0" '-c:v' libx264 $untagged
Invoke-Ffmpeg -i $untagged -c copy '-bsf:v' 'h264_metadata=sample_aspect_ratio=2/1:transfer_characteristics=16' -movflags use_metadata_tags `
	-metadata 'creation_time=2024-05-06T05:08:09Z' -metadata 'com.apple.quicktime.creationdate=2024-05-06T07:08:09+0200' `
	-metadata 'com.apple.quicktime.make=Maker' -metadata 'com.apple.quicktime.model=Phone 1' `
	-metadata 'com.apple.quicktime.location.ISO6709=+48.8577+002.2950/' phone-tags.mp4
Remove-Item $untagged
