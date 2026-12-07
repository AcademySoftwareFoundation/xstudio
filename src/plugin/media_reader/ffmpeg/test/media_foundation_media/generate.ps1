# Writes the multi-frame clips media_foundation_test uses for reordering, seeking and
# random access through the reader. See README.md.
#
#   .\generate.ps1 [-Ffmpeg path\to\ffmpeg.exe] [-OutDir path]
#
# Defaults to the vcpkg-built FFmpeg in build\vcpkg_installed and writes to
# build\test_media\media_foundation.

param(
    [string] $Ffmpeg,
    [string] $OutDir
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..\..\..')).Path
if (-not $Ffmpeg) { $Ffmpeg = Join-Path $root 'build\vcpkg_installed\x64-windows\tools\ffmpeg\ffmpeg.exe' }
if (-not $OutDir) { $OutDir = Join-Path $root 'build\test_media\media_foundation' }

# The vcpkg FFmpeg's DLLs live in vcpkg_installed\x64-windows\bin.
$env:PATH = (Join-Path $root 'build\vcpkg_installed\x64-windows\bin') + ';' + $env:PATH
New-Item -ItemType Directory -Force $OutDir | Out-Null

# 2 s of testsrc2 at 24 fps, so each frame shows a counter, tagged BT.709 video range.
$src = @('-f', 'lavfi', '-i', 'testsrc2=size=1920x1080:rate=24:duration=2')
$tags = @('-color_primaries', 'bt709', '-color_trc', 'bt709', '-colorspace', 'bt709', '-color_range', 'tv')

function Write-Clip([string] $name, [string[]] $codec) {
    $out = Join-Path $OutDir $name
    Write-Host "  $name"
    & $Ffmpeg -hide_banner -loglevel error -y @src @codec @tags $out
    if ($LASTEXITCODE -ne 0) {
        Remove-Item -ErrorAction SilentlyContinue $out
        throw "ffmpeg failed writing $name"
    }
}

Write-Host "Writing to $OutDir"

# H.264 High, 3 B-frames, closed GOP of 24: reordering and random access.
Write-Clip 'mf_h264_bframes.mp4' @('-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-bf', '3', '-g', '24', '-crf', '18')

# HEVC Main, 4 B-frames, open GOP: leading pictures after a seek.
Write-Clip 'mf_hevc_opengop.mp4' @('-c:v', 'libx265', '-pix_fmt', 'yuv420p', '-x265-params', 'bframes=4:keyint=24:open-gop=1:log-level=error', '-crf', '18')

# HEVC 4:2:2 8 bit with B-frames: packed 4:2:2 output with reordering.
Write-Clip 'mf_hevc_422_bframes.mp4' @('-c:v', 'libx265', '-pix_fmt', 'yuv422p', '-x265-params', 'bframes=3:keyint=24:log-level=error', '-crf', '18')

# HEVC Main 10 from the Windows encoder (the vcpkg x265 is 8 bit only). Skipped
# if the GPU's encoder doesn't do Main 10.
try {
    Write-Clip 'mf_hevc_main10.mp4' @('-c:v', 'hevc_mf', '-pix_fmt', 'p010le', '-b:v', '20M', '-g', '24')
} catch {
    Write-Warning "hevc_mf couldn't write Main 10 ($_); mf_hevc_main10.mp4 skipped"
}

# Raw Annex B H.264: no timestamps, so Media Foundation must hand it to FFmpeg.
Write-Clip 'mf_h264_annexb.h264' @('-c:v', 'libx264', '-pix_fmt', 'yuv420p', '-bf', '3', '-g', '24', '-crf', '18')
