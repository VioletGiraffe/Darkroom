# Regenerates VideoDecodingTests' videos in this folder.
# Needs an ffmpeg with h264_vulkan and a GPU whose Vulkan driver encodes H.264: libopenh264 and h264_mf make no B-frames.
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
# The same stream in Matroska, for which VideoDecoding always calls avformat_find_stream_info
Invoke-Ffmpeg -i frames.mp4 -c copy frames.mkv
# The same video 0.5 s after the start of an audio track: the container starts before the video stream
Invoke-Ffmpeg -f lavfi -i anullsrc=r=8000:cl=mono -itsoffset 0.5 -i frames.mp4 -map 0:a -map 1:v '-c:v' copy '-c:a' aac -t 3.5 audio-first.mkv
