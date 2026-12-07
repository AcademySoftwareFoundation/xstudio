# Media Foundation decode test media

`media_foundation_test` (Windows only) checks the Media Foundation decode backend of the FFmpeg
reader against FFmpeg's own decoders. It uses two sets of clips, and skips tests whose clips are
missing.

**Multi-frame clips with B-frames**, for reordering, seeking and random access. Write them with:

```powershell
.\generate.ps1   # into build\test_media\media_foundation, using the vcpkg-built FFmpeg
```

The vcpkg x265 is 8-bit only, so the script tries the Windows `hevc_mf` encoder for
`mf_hevc_main10.mp4`. Where that can't encode Main 10, copy in any 10-bit HEVC clip with B-frames
under that name, e.g. `tests/bitdepth-8vs10/bitdepth_test_10bit_hevc.mp4` from EncodingGuidelines.

| File | Codec | Format | Structure |
|---|---|---|---|
| `mf_h264_bframes.mp4` | H.264 High | 8-bit 4:2:0 | 3 B-frames, closed GOP of 24 |
| `mf_hevc_opengop.mp4` | HEVC Main | 8-bit 4:2:0 | 4 B-frames, open GOP, keyint 24 |
| `mf_hevc_422_bframes.mp4` | HEVC RExt | 8-bit 4:2:2 | 3 B-frames, GOP 24 |
| `mf_hevc_main10.mp4` | HEVC Main 10 | 10-bit 4:2:0 | B-frames |
| `mf_h264_annexb.h264` | H.264, raw Annex B | 8-bit 4:2:0 | No timestamps: must fall back to FFmpeg |

**Single frames covering every format**, from the ASWF
[EncodingGuidelines](https://github.com/AcademySoftwareFoundation/EncodingGuidelines) repository,
committed under `tests/codec_web_tests`. Point the test at them:

```powershell
$env:XSTUDIO_MF_TEST_MEDIA_DIR = "C:\path\to\EncodingGuidelines\tests\codec_web_tests"
.\build\src\plugin\media_reader\ffmpeg\test\media_foundation_test.exe
```

Clips are looked for in `XSTUDIO_MF_TEST_MEDIA_DIR` first, then in `build/test_media/media_foundation`.

HEVC needs the "HEVC Video Extensions" from the Microsoft Store. Without them the HEVC parity tests
fail with a message saying so.

| File | Codec | Format | Expected |
|---|---|---|---|
| `test420-test_8_420-libx264.mp4` | H.264 High | 8-bit 4:2:0 | Decoded by Media Foundation, bit-exact |
| `test420-test_10_420-libx264.mp4` | H.264 High 10 | 10-bit 4:2:0 | Not eligible (the Windows H.264 decoder is 8-bit 4:2:0 only) |
| `test422-test_8_422-libx264.mp4` | H.264 High 4:2:2 | 8-bit 4:2:2 | Not eligible |
| `test444-test_8_444-libx264.mp4` | H.264 High 4:4:4 | 8-bit 4:4:4 | Not eligible |
| `test420-test_8_420-libx265.mp4` | HEVC Main | 8-bit 4:2:0 | Bit-exact |
| `test420-test_10_420-libx265.mp4` | HEVC Main 10 | 10-bit 4:2:0 | Bit-exact |
| `test422-test_8_422-libx265.mp4` | HEVC RExt | 8-bit 4:2:2 | Bit-exact |
| `test422-test_10_422-libx265.mp4` | HEVC RExt | 10-bit 4:2:2 | Bit-exact |
| `test444-test_8_444-libx265.mp4` | HEVC RExt | 8-bit 4:4:4 | Bit-exact |
| `test444-test_10_444-libx265.mp4` | HEVC RExt | 10-bit 4:4:4 | Bit-exact |
| `testrgb-test_8_rgb-libx265.mp4` | HEVC RExt, RGB coded | 8-bit 4:4:4 GBR | Bit-exact |
| `testrgb-test_10_rgb-libx265.mp4` | HEVC RExt, RGB coded | 10-bit 4:4:4 GBR | Bit-exact |
| `test420-test_12_420-libx265.mp4` | HEVC RExt | 12-bit 4:2:0 | Not eligible (the Windows HEVC decoder goes up to 10 bits) |
| `test420-test_8_420-vp9.mp4` | VP9 | 8-bit 4:2:0 | Not eligible |

The parity tests run each clip twice, once on the GPU (through D3D11/DXVA where the GPU supports
the format) and once on the CPU (`XSTUDIO_MEDIA_FOUNDATION_NO_GPU`).

## Real content: variants of an HDR master

`encode_variants.ps1` encodes H.264 and HEVC variants of a mezzanine clip, for testing with real
content rather than test patterns. It was written for Netflix's *Sol Levante* HDR10 ProRes 4444 XQ
master (BT.2020, PQ, 3840x2160, 24 fps), but takes any source; pass `-Primaries`, `-Transfer` and
`-Matrix` if it isn't HDR10. It needs an FFmpeg with libx264, a high bit depth libx265 and
`hevc_nvenc` (the vcpkg FFmpeg has none of the last two):

```powershell
.\encode_variants.ps1 -Source E:\SolLevante_HDR10_r2020_ST2084_UHD_24fps_1000nit.mov `
    -Ffmpeg C:\path\to\ffmpeg.exe
```

It writes to `build/test_media/media_foundation_variants` (about 2.5 GB), where `MfVariants` finds
them, or to `XSTUDIO_MF_VARIANTS_DIR`. The UHD variants are 30 s from 1:00 into the source; the
`_full` ones are the whole clip at 1080p with stereo AAC.

| File | Encoder | Format | Expected |
|---|---|---|---|
| `sl_hevc_main10_uhd.mp4` | x265 | 10-bit 4:2:0, open GOP of 48, 4 B-frames, HDR10 metadata | Media Foundation (P010), bit-exact, GPU and CPU |
| `sl_hevc_main10_uhd.mov` | (remux of the above) | MOV, `hvc1` | " |
| `sl_hevc_main10_uhd_nvenc.mp4` | NVENC | 10-bit 4:2:0, 3 B-frames | Media Foundation (P010), bit-exact |
| `sl_hevc_main_uhd.mp4` | x265 | 8-bit 4:2:0 | Media Foundation (NV12), bit-exact |
| `sl_hevc_422_10bit_uhd.mp4` | x265 | 10-bit 4:2:2 | Media Foundation (Y210), bit-exact |
| `sl_hevc_444_10bit_uhd.mp4` | x265 | 10-bit 4:4:4 | Media Foundation (Y410), bit-exact |
| `sl_h264_uhd.mp4` | x264 | 8-bit 4:2:0, level 5.1 | Media Foundation (NV12), bit-exact |
| `sl_h264_hd_full.mp4` | x264 | 8-bit 4:2:0, 1080p, full length | Media Foundation, every 8th frame compared |
| `sl_hevc_main10_hd_full.mp4` | NVENC | 10-bit 4:2:0, 1080p, full length | Media Foundation; also random access through the reader |
| `sl_hevc_main12_uhd.mp4` | x265 | 12-bit 4:2:0 | FFmpeg's decoder (beyond the Windows HEVC decoder) |
| `sl_h264_10bit_uhd.mp4` | x264 | 10-bit 4:2:0 | FFmpeg's decoder (beyond the Windows H.264 decoder) |

Every decoded variant must also carry the master's colour through: BT.2020 matrix and primaries,
PQ transfer, video range.
