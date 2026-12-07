# Encodes H.264 and HEVC variants of a mezzanine clip (e.g. an HDR ProRes master)
# for testing the Media Foundation decode backend with real content. See README.md.
#
#   .\encode_variants.ps1 -Source master.mov -Ffmpeg path\to\ffmpeg.exe [-OutDir path]
#                         [-Start 60] [-Duration 30]
#
# Needs an FFmpeg with libx264 and a high bit depth libx265 (8/10/12 bit), and for
# the *_nvenc variants an NVIDIA GPU with hevc_nvenc. The UHD variants use
# -Duration seconds from -Start; the *_full variants are the whole clip at 1080p.
# Colour tags are copied from the source (the defaults assume HDR10: BT.2020, PQ).

param(
    [Parameter(Mandatory)] [string] $Source,
    [Parameter(Mandatory)] [string] $Ffmpeg,
    [string] $OutDir,
    [double] $Start = 60,
    [double] $Duration = 30,
    [string] $Primaries = 'bt2020',
    [string] $Transfer = 'smpte2084',
    [string] $Matrix = 'bt2020nc',
    [string[]] $Only
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..\..\..\..')).Path
if (-not $OutDir) { $OutDir = Join-Path $root 'build\test_media\media_foundation_variants' }
New-Item -ItemType Directory -Force $OutDir | Out-Null
$env:PATH = (Split-Path $Ffmpeg) + ';' + $env:PATH

$tags = @('-color_primaries', $Primaries, '-color_trc', $Transfer, '-colorspace', $Matrix, '-color_range', 'tv')
# Mastering display metadata for a P3-D65 1000 nit grade, written by x265's HDR10 mode.
$hdr10 = 'hdr10=1:hdr10-opt=1:repeat-headers=1:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,50)'
$x265_colour = "colorprim=${Primaries}:transfer=${Transfer}:colormatrix=${Matrix}:range=limited"

$excerpt = @('-ss', "$Start", '-t', "$Duration", '-i', $Source, '-map', '0:v:0', '-an')
$full = @('-i', $Source, '-map', '0:v:0', '-map', '0:a:1?', '-c:a', 'aac', '-b:a', '256k', '-ac', '2')

function Write-Variant([string] $name, [string[]] $input_args, [string[]] $video_args) {
    if ($Only -and -not ($Only -contains $name)) { return }
    $out = Join-Path $OutDir $name
    if (Test-Path $out) { Write-Host "  $name (exists, skipped)"; return }
    Write-Host "  $name"
    $started = Get-Date
    # Windows PowerShell treats ffmpeg's progress on stderr as an error under 'Stop'.
    $ErrorActionPreference = 'Continue'
    & $Ffmpeg -hide_banner -loglevel error -stats -y @input_args @video_args @tags $out 2>&1 |
        ForEach-Object { "$_" } | Select-Object -Last 1 | Write-Host
    $ErrorActionPreference = 'Stop'
    if ($LASTEXITCODE -ne 0) {
        Remove-Item -ErrorAction SilentlyContinue $out
        throw "ffmpeg failed writing $name"
    }
    Write-Host ("    done in {0:n0} s" -f ((Get-Date) - $started).TotalSeconds)
}

function X265([string] $pix_fmt, [string] $params) {
    return @('-vf', "format=$pix_fmt", '-c:v', 'libx265', '-preset', 'fast', '-crf', '16',
             '-x265-params', "${params}:${x265_colour}:log-level=error")
}

Write-Host "Writing to $OutDir"

# HDR10-style delivery: 10 bit 4:2:0, open GOP of 48 with 4 B-frames.
Write-Variant 'sl_hevc_main10_uhd.mp4' $excerpt `
    ((X265 'yuv420p10le' "keyint=48:open-gop=1:bframes=4:$hdr10") + @('-tag:v', 'hvc1'))

# The same stream in a MOV container.
if (-not $Only -or $Only -contains 'sl_hevc_main10_uhd.mov') {
    $mp4 = Join-Path $OutDir 'sl_hevc_main10_uhd.mp4'
    $mov = Join-Path $OutDir 'sl_hevc_main10_uhd.mov'
    if ((Test-Path $mp4) -and -not (Test-Path $mov)) {
        Write-Host '  sl_hevc_main10_uhd.mov'
        & $Ffmpeg -hide_banner -loglevel error -y -i $mp4 -c copy -tag:v hvc1 $mov
        if ($LASTEXITCODE -ne 0) { throw 'ffmpeg failed writing sl_hevc_main10_uhd.mov' }
    }
}

# A different encoder: NVENC's GOP and reference structure, 10 bit 4:2:0.
Write-Variant 'sl_hevc_main10_uhd_nvenc.mp4' $excerpt `
    @('-vf', 'format=p010le', '-c:v', 'hevc_nvenc', '-preset', 'p5', '-profile:v', 'main10',
      '-rc', 'vbr', '-cq', '18', '-b:v', '60M', '-maxrate', '100M', '-bf', '3', '-g', '48', '-tag:v', 'hvc1')

Write-Variant 'sl_hevc_main_uhd.mp4' $excerpt ((X265 'yuv420p' 'keyint=48:bframes=4') + @('-tag:v', 'hvc1'))
Write-Variant 'sl_hevc_422_10bit_uhd.mp4' $excerpt ((X265 'yuv422p10le' 'keyint=48:bframes=4') + @('-tag:v', 'hvc1'))
Write-Variant 'sl_hevc_444_10bit_uhd.mp4' $excerpt ((X265 'yuv444p10le' 'keyint=48:bframes=4') + @('-tag:v', 'hvc1'))

Write-Variant 'sl_h264_uhd.mp4' $excerpt `
    @('-vf', 'format=yuv420p', '-c:v', 'libx264', '-preset', 'fast', '-crf', '16', '-level', '5.1',
      '-bf', '3', '-g', '48')

# Not decodable by the Windows decoders: these must go to FFmpeg's decoder.
Write-Variant 'sl_hevc_main12_uhd.mp4' $excerpt ((X265 'yuv420p12le' 'keyint=48:bframes=4') + @('-tag:v', 'hvc1'))
Write-Variant 'sl_h264_10bit_uhd.mp4' $excerpt `
    @('-vf', 'format=yuv420p10le', '-c:v', 'libx264', '-preset', 'fast', '-crf', '16', '-bf', '3', '-g', '48')

# The whole clip at 1080p with stereo audio, for long playback and scrubbing.
Write-Variant 'sl_h264_hd_full.mp4' $full `
    @('-vf', 'scale=1920:1080,format=yuv420p', '-c:v', 'libx264', '-preset', 'fast', '-crf', '18',
      '-bf', '3', '-g', '48')
Write-Variant 'sl_hevc_main10_hd_full.mp4' $full `
    @('-vf', 'scale=1920:1080,format=p010le', '-c:v', 'hevc_nvenc', '-preset', 'p5', '-profile:v', 'main10',
      '-rc', 'vbr', '-cq', '20', '-b:v', '15M', '-bf', '3', '-g', '48', '-tag:v', 'hvc1')
