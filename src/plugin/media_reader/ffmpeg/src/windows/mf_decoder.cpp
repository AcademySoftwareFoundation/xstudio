// SPDX-License-Identifier: Apache-2.0

// xstudio headers first, so that windows.h macros can't break them.
#include "mf_decoder.hpp"
#include "xstudio/media_reader/image_buffer.hpp"
#include "xstudio/utility/logging.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iterator>
#include <mutex>
#include <type_traits>
#include <vector>

extern "C" {
#include <libavcodec/bsf.h>
#include <libavutil/pixdesc.h>
}

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <combaseapi.h>
#include <d3d11.h>
#include <d3d10.h> // ID3D10Multithread; after d3d11.h
#include <dxgi.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace xstudio::media_reader::ffmpeg {

namespace {

    // ------------------------------------------------------------------------
    // mfplat.dll is loaded at run time: Windows N editions ship without Media
    // Foundation, and linking it would stop the whole plugin from loading there.

    struct MfFunctions {
        HRESULT(WINAPI *MFStartup)(ULONG, DWORD)                                      = nullptr;
        HRESULT(WINAPI *MFShutdown)()                                                 = nullptr;
        HRESULT(WINAPI *MFCreateSample)(IMFSample **)                                 = nullptr;
        HRESULT(WINAPI *MFCreateAlignedMemoryBuffer)(DWORD, DWORD, IMFMediaBuffer **) = nullptr;
        HRESULT(WINAPI *MFCreateMediaType)(IMFMediaType **)                           = nullptr;
        HRESULT(WINAPI *MFTEnumEx)
        (GUID,
         UINT32,
         const MFT_REGISTER_TYPE_INFO *,
         const MFT_REGISTER_TYPE_INFO *,
         IMFActivate ***,
         UINT32 *)                                                                  = nullptr;
        HRESULT(WINAPI *MFCreateDXGIDeviceManager)(UINT *, IMFDXGIDeviceManager **) = nullptr;
        bool loaded                                                                 = false;
        std::string error;
    };

    const MfFunctions &mf_functions() {
        static MfFunctions f;
        static std::once_flag once;
        std::call_once(once, [] {
            HMODULE lib = LoadLibraryW(L"mfplat.dll");
            if (!lib) {
                f.error = "Media Foundation (mfplat.dll) is not available. On Windows N "
                          "editions, install the Media Feature Pack";
                return;
            }
            bool ok   = true;
            auto load = [&](auto &fn, const char *name) {
                fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(
                    reinterpret_cast<void *>(GetProcAddress(lib, name)));
                if (!fn) {
                    f.error = std::string("mfplat.dll is missing ") + name;
                    ok      = false;
                }
            };
            load(f.MFStartup, "MFStartup");
            load(f.MFShutdown, "MFShutdown");
            load(f.MFCreateSample, "MFCreateSample");
            load(f.MFCreateAlignedMemoryBuffer, "MFCreateAlignedMemoryBuffer");
            load(f.MFCreateMediaType, "MFCreateMediaType");
            load(f.MFTEnumEx, "MFTEnumEx");
            load(f.MFCreateDXGIDeviceManager, "MFCreateDXGIDeviceManager");
            // mfplat.dll stays loaded for the life of the process.
            f.loaded = ok;
        });
        return f;
    }

    std::string hr_string(const HRESULT hr) { return fmt::format("0x{:08x}", uint32_t(hr)); }

    std::string narrow(const wchar_t *w) {
        if (!w)
            return {};
        const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 1)
            return {};
        std::string s(size_t(n - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
        return s;
    }

    // ------------------------------------------------------------------------
    // Decoder output layouts.

    enum class Layout {
        Planar420,  // I420 / IYUV: Y, U, V planes; U and V at half pitch
        PlanarYV12, // as Planar420 with U and V swapped
        SemiPlanar, // NV12, P010, P016 (4:2:0), P210, P216 (4:2:2): Y, then interleaved UV
        Packed422,  // YUY2, Y210, Y216: Y0 U Y1 V
        PackedAYUV, // bytes V U Y A
        PackedY410, // 32 bits: U 0-9, Y 10-19, V 20-29, A 30-31
        PackedY416, // 16 bit U Y V A
    };

    enum class Chroma { C420 = 0, C422 = 1, C444 = 2 };

    struct MfFormat {
        const GUID *guid;
        const char *name;
        Layout layout;
        Chroma chroma;
        int bits;        // 8, 10 or 16 (16: a 16 bit container, MSB aligned)
        int pixel_bytes; // bytes per pixel in the luma (or only) plane
        int size_num;    // whole picture size, in rows of pitch bytes,
        int size_den;    // per coded row
        int cpu_pref;    // tie breaks between equally good formats
        int gpu_pref;
    };

    // The output image is always biplanar, so the semi-planar layouts copy
    // straight across and are preferred. NV12 is also what DXVA produces for 8
    // bit 4:2:0; asking for anything else can make the decoder leave the GPU.
    const MfFormat k_formats[] = {
        {&MFVideoFormat_NV12, "NV12", Layout::SemiPlanar, Chroma::C420, 8, 1, 3, 2, 3, 3},
        {&MFVideoFormat_I420, "I420", Layout::Planar420, Chroma::C420, 8, 1, 3, 2, 1, 1},
        {&MFVideoFormat_IYUV, "IYUV", Layout::Planar420, Chroma::C420, 8, 1, 3, 2, 1, 1},
        {&MFVideoFormat_YV12, "YV12", Layout::PlanarYV12, Chroma::C420, 8, 1, 3, 2, 0, 0},
        {&MFVideoFormat_P010, "P010", Layout::SemiPlanar, Chroma::C420, 10, 2, 3, 2, 2, 2},
        {&MFVideoFormat_P016, "P016", Layout::SemiPlanar, Chroma::C420, 16, 2, 3, 2, 2, 2},
        {&MFVideoFormat_P210, "P210", Layout::SemiPlanar, Chroma::C422, 10, 2, 2, 1, 2, 2},
        {&MFVideoFormat_P216, "P216", Layout::SemiPlanar, Chroma::C422, 16, 2, 2, 1, 2, 2},
        {&MFVideoFormat_YUY2, "YUY2", Layout::Packed422, Chroma::C422, 8, 2, 1, 1, 2, 2},
        {&MFVideoFormat_Y210, "Y210", Layout::Packed422, Chroma::C422, 10, 4, 1, 1, 2, 2},
        {&MFVideoFormat_Y216, "Y216", Layout::Packed422, Chroma::C422, 16, 4, 1, 1, 2, 2},
        {&MFVideoFormat_AYUV, "AYUV", Layout::PackedAYUV, Chroma::C444, 8, 4, 1, 1, 2, 2},
        {&MFVideoFormat_Y410, "Y410", Layout::PackedY410, Chroma::C444, 10, 4, 1, 1, 2, 2},
        {&MFVideoFormat_Y416, "Y416", Layout::PackedY416, Chroma::C444, 16, 8, 1, 1, 2, 2},
    };

    const MfFormat *find_format(const GUID &subtype) {
        for (const auto &f : k_formats)
            if (IsEqualGUID(subtype, *f.guid))
                return &f;
        return nullptr;
    }

    std::string fourcc_of(const GUID &subtype) {
        // Video subtypes are FOURCC-00000000-0010-8000-00AA00389B71
        std::string s;
        for (int i = 0; i < 4; ++i) {
            const char c = char((subtype.Data1 >> (8 * i)) & 0xff);
            s += (c >= 32 && c < 127) ? c : '?';
        }
        return s;
    }

    // What the stream itself is, from the container / parser, when known.
    struct StreamFormat {
        bool known    = false;
        Chroma chroma = Chroma::C420;
        int depth     = 8;
        bool rgb      = false; // RGB coded (4:4:4 with an identity matrix)
        std::string name;
    };

    StreamFormat stream_format(const AVCodecParameters *par) {
        StreamFormat s;
        const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(AVPixelFormat(par->format));
        if (desc && !(desc->flags & AV_PIX_FMT_FLAG_HWACCEL) && desc->nb_components >= 3) {
            s.known  = true;
            s.name   = desc->name;
            s.rgb    = desc->flags & AV_PIX_FMT_FLAG_RGB;
            s.chroma = s.rgb                 ? Chroma::C444
                       : desc->log2_chroma_h ? Chroma::C420
                       : desc->log2_chroma_w ? Chroma::C422
                                             : Chroma::C444;
            s.depth  = desc->comp[0].depth;
        }
        return s;
    }

    // How well an output format suits the stream. Losing chroma resolution or
    // bit depth is never chosen over a format that keeps them; otherwise the
    // closest match wins.
    int format_score(const StreamFormat &s, const MfFormat &f, const bool gpu) {
        int score = gpu ? f.gpu_pref : f.cpu_pref;
        if (s.known) {
            const int fc = int(f.chroma), sc = int(s.chroma);
            score -= fc < sc ? 100000 : 1000 * (fc - sc);
            score -= f.bits < s.depth ? 50000 : 10 * (f.bits - s.depth);
        } else {
            score += 1000 * int(f.chroma) + 10 * f.bits;
        }
        return score;
    }

    // The biplanar layout a picture is copied to: Y, then interleaved CbCr.
    struct OutLayout {
        Chroma chroma;
        int bytes;       // per sample: 1 or 2
        int sample_bits; // 8; 10 (in the top bits of 16); or 16
        int width, height;
        int chroma_width, chroma_height;
        size_t y_stride, c_stride;
        size_t y_size, c_size;
    };

    size_t align_up(const size_t v, const size_t a) { return (v + a - 1) & ~(a - 1); }

    OutLayout make_out_layout(const MfFormat &f, const int depth, const int w, const int h) {
        OutLayout o;
        o.chroma = f.chroma;
        o.bytes  = f.bits == 8 ? 1 : 2;
        // 16 bit containers carrying 10 bit samples are treated as 10 bit; the
        // Windows decoders don't go above 10 bits.
        o.sample_bits   = f.bits == 8 ? 8 : (f.bits == 10 || depth <= 10 ? 10 : 16);
        o.width         = w;
        o.height        = h;
        o.chroma_width  = f.chroma == Chroma::C444 ? w : (w + 1) / 2;
        o.chroma_height = f.chroma == Chroma::C420 ? (h + 1) / 2 : h;
        o.y_stride      = align_up(size_t(w) * o.bytes, 64);
        o.c_stride      = align_up(size_t(o.chroma_width) * 2 * o.bytes, 64);
        o.y_size        = o.y_stride * h;
        o.c_size        = o.c_stride * o.chroma_height;
        return o;
    }

    // Copy the visible part of a decoded picture into the biplanar output.
    // 'src'/'pitch' describe the decoder's buffer; for planar and semi-planar
    // layouts the chroma starts 'plane_height' rows after the luma.
    void copy_picture(
        const MfFormat &f,
        const OutLayout &o,
        const uint8_t *src,
        const ptrdiff_t pitch,
        const int plane_height,
        const int cx,
        const int cy,
        uint8_t *dst) {

        uint8_t *dy        = dst;
        uint8_t *dc        = dst + o.y_size;
        const int w        = o.width;
        const int h        = o.height;
        const int cw       = o.chroma_width;
        const int ch       = o.chroma_height;
        const int cy_shift = f.chroma == Chroma::C420 ? 1 : 0;

        switch (f.layout) {
        case Layout::Planar420:
        case Layout::PlanarYV12: {
            const ptrdiff_t cpitch = pitch / 2;
            const uint8_t *p1      = src + ptrdiff_t(plane_height) * pitch;
            const uint8_t *p2      = p1 + cpitch * ((plane_height + 1) / 2);
            const bool yv12        = f.layout == Layout::PlanarYV12;
            const uint8_t *y       = src + ptrdiff_t(cy) * pitch + cx;
            const uint8_t *u       = (yv12 ? p2 : p1) + ptrdiff_t(cy >> 1) * cpitch + (cx >> 1);
            const uint8_t *v       = (yv12 ? p1 : p2) + ptrdiff_t(cy >> 1) * cpitch + (cx >> 1);
            for (int r = 0; r < h; ++r)
                std::memcpy(dy + r * o.y_stride, y + r * pitch, size_t(w));
            for (int r = 0; r < ch; ++r) {
                const uint8_t *su = u + r * cpitch;
                const uint8_t *sv = v + r * cpitch;
                uint8_t *d        = dc + r * o.c_stride;
                for (int i = 0; i < cw; ++i) {
                    d[2 * i]     = su[i];
                    d[2 * i + 1] = sv[i];
                }
            }
            break;
        }

        case Layout::SemiPlanar: {
            const uint8_t *y  = src + ptrdiff_t(cy) * pitch + ptrdiff_t(cx) * f.pixel_bytes;
            const uint8_t *uv = src + ptrdiff_t(plane_height + (cy >> cy_shift)) * pitch +
                                ptrdiff_t(cx >> 1) * 2 * f.pixel_bytes;
            for (int r = 0; r < h; ++r)
                std::memcpy(dy + r * o.y_stride, y + r * pitch, size_t(w) * o.bytes);
            for (int r = 0; r < ch; ++r)
                std::memcpy(dc + r * o.c_stride, uv + r * pitch, size_t(cw) * 2 * o.bytes);
            break;
        }

        case Layout::Packed422:
            // Pairs of pixels: Y0 U Y1 V, as bytes (YUY2) or 16 bit words (Y210, Y216).
            for (int r = 0; r < h; ++r) {
                const uint8_t *row =
                    src + ptrdiff_t(cy + r) * pitch + ptrdiff_t(cx >> 1) * 2 * f.pixel_bytes;
                if (f.bits == 8) {
                    uint8_t *yr = dy + r * o.y_stride;
                    uint8_t *cr = dc + r * o.c_stride;
                    for (int i = 0; i < cw; ++i) {
                        yr[2 * i] = row[4 * i];
                        if (2 * i + 1 < w)
                            yr[2 * i + 1] = row[4 * i + 2];
                        cr[2 * i]     = row[4 * i + 1];
                        cr[2 * i + 1] = row[4 * i + 3];
                    }
                } else {
                    const auto *s = reinterpret_cast<const uint16_t *>(row);
                    auto *yr      = reinterpret_cast<uint16_t *>(dy + r * o.y_stride);
                    auto *cr      = reinterpret_cast<uint16_t *>(dc + r * o.c_stride);
                    for (int i = 0; i < cw; ++i) {
                        yr[2 * i] = s[4 * i];
                        if (2 * i + 1 < w)
                            yr[2 * i + 1] = s[4 * i + 2];
                        cr[2 * i]     = s[4 * i + 1];
                        cr[2 * i + 1] = s[4 * i + 3];
                    }
                }
            }
            break;

        case Layout::PackedAYUV:
            for (int r = 0; r < h; ++r) {
                const uint8_t *s = src + ptrdiff_t(cy + r) * pitch + ptrdiff_t(cx) * 4;
                uint8_t *yr      = dy + r * o.y_stride;
                uint8_t *cr      = dc + r * o.c_stride;
                for (int i = 0; i < w; ++i) {
                    yr[i]         = s[4 * i + 2];
                    cr[2 * i]     = s[4 * i + 1];
                    cr[2 * i + 1] = s[4 * i];
                }
            }
            break;

        case Layout::PackedY410:
            // 10 bit fields, LSB aligned: move them to the top of 16 bits.
            for (int r = 0; r < h; ++r) {
                const auto *s =
                    reinterpret_cast<const uint32_t *>(src + ptrdiff_t(cy + r) * pitch) + cx;
                auto *yr = reinterpret_cast<uint16_t *>(dy + r * o.y_stride);
                auto *cr = reinterpret_cast<uint16_t *>(dc + r * o.c_stride);
                for (int i = 0; i < w; ++i) {
                    const uint32_t p = s[i];
                    cr[2 * i]        = uint16_t((p & 0x3ff) << 6);
                    yr[i]            = uint16_t(((p >> 10) & 0x3ff) << 6);
                    cr[2 * i + 1]    = uint16_t(((p >> 20) & 0x3ff) << 6);
                }
            }
            break;

        case Layout::PackedY416:
            for (int r = 0; r < h; ++r) {
                const auto *s =
                    reinterpret_cast<const uint16_t *>(src + ptrdiff_t(cy + r) * pitch) +
                    ptrdiff_t(cx) * 4;
                auto *yr = reinterpret_cast<uint16_t *>(dy + r * o.y_stride);
                auto *cr = reinterpret_cast<uint16_t *>(dc + r * o.c_stride);
                for (int i = 0; i < w; ++i) {
                    cr[2 * i]     = s[4 * i];
                    yr[i]         = s[4 * i + 1];
                    cr[2 * i + 1] = s[4 * i + 2];
                }
            }
            break;
        }
    }

    // FFmpeg's name for an output layout, so thumbnails can go through sws.
    AVPixelFormat av_format_for(const OutLayout &o) {
        if (o.bytes == 1)
            return o.chroma == Chroma::C420   ? AV_PIX_FMT_NV12
                   : o.chroma == Chroma::C422 ? AV_PIX_FMT_NV16
                                              : AV_PIX_FMT_NV24;
        if (o.sample_bits == 10)
            return o.chroma == Chroma::C420   ? AV_PIX_FMT_P010LE
                   : o.chroma == Chroma::C422 ? AV_PIX_FMT_P210LE
                                              : AV_PIX_FMT_P410LE;
        return o.chroma == Chroma::C420   ? AV_PIX_FMT_P016LE
               : o.chroma == Chroma::C422 ? AV_PIX_FMT_P216LE
                                          : AV_PIX_FMT_P416LE;
    }

    // ------------------------------------------------------------------------
    // Colour.

    struct Colour {
        AVColorSpace space                = AVCOL_SPC_UNSPECIFIED;
        AVColorPrimaries primaries        = AVCOL_PRI_UNSPECIFIED;
        AVColorTransferCharacteristic trc = AVCOL_TRC_UNSPECIFIED;
        AVColorRange range                = AVCOL_RANGE_UNSPECIFIED;
    };

    AVColorSpace matrix_to_av(const UINT32 v) {
        switch (v) {
        case MFVideoTransferMatrix_BT709:
            return AVCOL_SPC_BT709;
        case MFVideoTransferMatrix_BT601:
            return AVCOL_SPC_SMPTE170M;
        case MFVideoTransferMatrix_SMPTE240M:
            return AVCOL_SPC_SMPTE240M;
        case 4: // MFVideoTransferMatrix_BT2020_10
        case 5: // MFVideoTransferMatrix_BT2020_12
            return AVCOL_SPC_BT2020_NCL;
        default:
            return AVCOL_SPC_UNSPECIFIED;
        }
    }

    AVColorPrimaries primaries_to_av(const UINT32 v) {
        switch (v) {
        case MFVideoPrimaries_BT709:
            return AVCOL_PRI_BT709;
        case MFVideoPrimaries_BT470_2_SysM:
            return AVCOL_PRI_BT470M;
        case MFVideoPrimaries_BT470_2_SysBG:
            return AVCOL_PRI_BT470BG;
        case MFVideoPrimaries_SMPTE170M:
        case MFVideoPrimaries_SMPTE_C:
            return AVCOL_PRI_SMPTE170M;
        case MFVideoPrimaries_SMPTE240M:
            return AVCOL_PRI_SMPTE240M;
        case MFVideoPrimaries_EBU3213:
            return AVCOL_PRI_EBU3213;
        case 9: // MFVideoPrimaries_BT2020
            return AVCOL_PRI_BT2020;
        default:
            return AVCOL_PRI_UNSPECIFIED;
        }
    }

    AVColorTransferCharacteristic transfer_to_av(const UINT32 v) {
        switch (v) {
        case MFVideoTransFunc_10:
            return AVCOL_TRC_LINEAR;
        case MFVideoTransFunc_22:
            return AVCOL_TRC_GAMMA22;
        case MFVideoTransFunc_28:
            return AVCOL_TRC_GAMMA28;
        case MFVideoTransFunc_709:
            return AVCOL_TRC_BT709;
        case MFVideoTransFunc_240M:
            return AVCOL_TRC_SMPTE240M;
        case MFVideoTransFunc_sRGB:
            return AVCOL_TRC_IEC61966_2_1;
        case 13: // MFVideoTransFunc_2020
            return AVCOL_TRC_BT2020_10;
        case 15: // MFVideoTransFunc_2084
            return AVCOL_TRC_SMPTE2084;
        case 16: // MFVideoTransFunc_HLG
            return AVCOL_TRC_ARIB_STD_B67;
        default:
            return AVCOL_TRC_UNSPECIFIED;
        }
    }

    // Fill in from the decoder's output type whatever the container left unset.
    void colour_from_type(IMFMediaType *type, Colour &c) {
        UINT32 v = 0;
        if (c.space == AVCOL_SPC_UNSPECIFIED &&
            SUCCEEDED(type->GetUINT32(MF_MT_YUV_MATRIX, &v)))
            c.space = matrix_to_av(v);
        if (c.primaries == AVCOL_PRI_UNSPECIFIED &&
            SUCCEEDED(type->GetUINT32(MF_MT_VIDEO_PRIMARIES, &v)))
            c.primaries = primaries_to_av(v);
        if (c.trc == AVCOL_TRC_UNSPECIFIED &&
            SUCCEEDED(type->GetUINT32(MF_MT_TRANSFER_FUNCTION, &v)))
            c.trc = transfer_to_av(v);
        if (c.range == AVCOL_RANGE_UNSPECIFIED &&
            SUCCEEDED(type->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &v))) {
            if (v == MFNominalRange_0_255)
                c.range = AVCOL_RANGE_JPEG;
            else if (v == MFNominalRange_16_235)
                c.range = AVCOL_RANGE_MPEG;
        }
    }

    const char *colour_space_name(const AVColorSpace s) {
        switch (s) {
        case AVCOL_SPC_BT709:
            return "bt709";
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL:
            return "bt2020";
        case AVCOL_SPC_SMPTE240M:
            return "smpte240";
        default:
            return "bt601";
        }
    }

    // Shader params for the biplanar YCbCr shader (see
    // ffmpeg_stream_media_foundation.cpp).
    void populate_shader_params(
        utility::JsonStore &params,
        const OutLayout &o,
        const Colour &colour,
        const bool rgb_coded) {

        static const Imath::M33f bt601(
            1., 0., 1.402, 1., -0.34413629, -0.71413629, 1., 1.772, -0.);
        static const Imath::M33f bt2020(
            1., -0., 1.4746, 1., -0.16455313, -0.57135313, 1., 1.8814, 0.);
        static const Imath::M33f bt709(
            1., 0., 1.5748, 1., -0.18732427, -0.46812427, 1., 1.8556, 0.);
        // RGB coded streams come out with G, B and R where Y, Cb and Cr would be.
        static const Imath::M33f gbr(0., 0., 1., 1., 0., 0., 0., 1., 0.);

        const int bits           = o.sample_bits;
        const int max_cv         = (1 << bits) - 1;
        params["sample_bits"]    = bits;
        params["half_scale_uvx"] = o.chroma != Chroma::C444;
        params["half_scale_uvy"] = o.chroma == Chroma::C420;
        params["norm_coeff"]     = 1.0f / float(max_cv);

        if (rgb_coded) {
            params["yuv_offsets"] = {"ivec3", 1, 0.0f, 0.0f, 0.0f};
            params["yuv_conv"]    = gbr.transposed();
            return;
        }

        Imath::M33f yuv_to_rgb;
        switch (colour.space) {
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL:
            yuv_to_rgb = bt2020;
            break;
        case AVCOL_SPC_BT709:
            yuv_to_rgb = bt709;
            break;
        default:
            yuv_to_rgb = bt601;
            break;
        }

        const float scale_8 = std::pow(2.0f, float(bits - 8));
        if (colour.range == AVCOL_RANGE_JPEG) {
            params["yuv_offsets"] = {"ivec3", 1, 0.0f, 128.0f * scale_8, 128.0f * scale_8};
        } else {
            Imath::M33f scale;
            scale[0][0] = float(max_cv) / ((235.0f - 16.0f) * scale_8);
            scale[1][1] = float(max_cv) / ((240.0f - 16.0f) * scale_8);
            scale[2][2] = float(max_cv) / ((240.0f - 16.0f) * scale_8);
            yuv_to_rgb *= scale;
            params["yuv_offsets"] = {
                "ivec3", 1, 16.0f * scale_8, 128.0f * scale_8, 128.0f * scale_8};
        }
        params["yuv_conv"] = yuv_to_rgb.transposed();
    }

    // ------------------------------------------------------------------------
    // Eligibility.

    bool choose(const AVStream *stream, StreamFormat &format, std::string &reason) {

        const AVCodecParameters *par = stream->codecpar;
        if (par->codec_type != AVMEDIA_TYPE_VIDEO) {
            reason = "not a video stream";
            return false;
        }
        if (par->width <= 0 || par->height <= 0) {
            reason = "unknown picture size";
            return false;
        }
        if (stream->disposition & AV_DISPOSITION_ATTACHED_PIC) {
            reason = "attached picture";
            return false;
        }
        if (par->codec_id != AV_CODEC_ID_H264 && par->codec_id != AV_CODEC_ID_HEVC) {
            reason = std::string("codec ") + avcodec_get_name(par->codec_id) +
                     " is not decoded with Media Foundation";
            return false;
        }

        format = stream_format(par);

        // Refuse up front what the Windows decoders can't decode, rather than
        // failing on the first packet.
        if (par->codec_id == AV_CODEC_ID_H264) {
            if (format.known && (format.chroma != Chroma::C420 || format.depth > 8)) {
                reason = "the Windows H.264 decoder only decodes 8 bit 4:2:0, this stream is " +
                         format.name;
                return false;
            }
            if (!format.known && par->profile > AV_PROFILE_H264_HIGH &&
                par->profile != AV_PROFILE_UNKNOWN) {
                reason = fmt::format(
                    "the Windows H.264 decoder doesn't decode profile {}", par->profile);
                return false;
            }
        } else {
            if (format.known && format.depth > 10) {
                reason = "the Windows HEVC decoder decodes up to 10 bits, this stream is " +
                         format.name;
                return false;
            }
            if (par->profile != AV_PROFILE_UNKNOWN && par->profile > AV_PROFILE_HEVC_REXT) {
                reason = fmt::format(
                    "the Windows HEVC decoder doesn't decode profile {}", par->profile);
                return false;
            }
        }
        return true;
    }

    // An avcC/hvcC record (first byte 1) means length prefixed packets, which
    // the decoder can't take: they go through mp4toannexb first.
    bool is_length_prefixed(const AVCodecParameters *par) {
        return par->extradata_size >= 7 && par->extradata[0] == 1;
    }

    // ------------------------------------------------------------------------
    // The D3D11 device for GPU decoding, shared by every decoder.
    //
    // xstudio opens several readers per source, so a device per decoder would
    // mean dozens of devices with a playlist loaded. One device and one DXGI
    // device manager serve every decoder instead; each decoder keeps its own
    // staging texture. The device is multithread protected, so decoders on
    // different reader threads can use its immediate context.
    //
    // It is created when the first decoder needs it and released with the
    // last one, so it never outlives MFShutdown. Decoders created after the
    // device is lost (a driver reset) get a new one.
    //
    // It uses the default adapter. If the renderer moves to Vulkan and takes
    // decoded textures without reading them back, this is the place to pick
    // the adapter the renderer uses (by LUID).
    struct SharedGpu {
        ComPtr<ID3D11Device> device;
        ComPtr<ID3D11DeviceContext> context;
        ComPtr<IMFDXGIDeviceManager> manager;
        std::string adapter;
    };

    std::shared_ptr<SharedGpu> create_shared_gpu() {
        auto gpu   = std::make_shared<SharedGpu>();
        HRESULT hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_HARDWARE,
            nullptr,
            D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            nullptr,
            0,
            D3D11_SDK_VERSION,
            &gpu->device,
            nullptr,
            &gpu->context);
        if (FAILED(hr)) {
            spdlog::debug("Media Foundation: no D3D11 video device ({})", hr_string(hr));
            return nullptr;
        }

        ComPtr<IDXGIDevice> dxgi_device;
        ComPtr<IDXGIAdapter> dxgi_adapter;
        DXGI_ADAPTER_DESC desc;
        if (SUCCEEDED(gpu->device.As(&dxgi_device)) &&
            SUCCEEDED(dxgi_device->GetAdapter(&dxgi_adapter)) &&
            SUCCEEDED(dxgi_adapter->GetDesc(&desc)))
            gpu->adapter = narrow(desc.Description);

        // Decoders use the device from their own threads.
        ComPtr<ID3D10Multithread> multithread;
        if (SUCCEEDED(gpu->device.As(&multithread)))
            multithread->SetMultithreadProtected(TRUE);

        UINT token = 0;
        hr         = mf_functions().MFCreateDXGIDeviceManager(&token, &gpu->manager);
        if (SUCCEEDED(hr))
            hr = gpu->manager->ResetDevice(gpu->device.Get(), token);
        if (FAILED(hr)) {
            spdlog::debug("Media Foundation: no DXGI device manager ({})", hr_string(hr));
            return nullptr;
        }
        spdlog::debug("Media Foundation: created the shared D3D11 device on {}", gpu->adapter);
        return gpu;
    }

    std::shared_ptr<SharedGpu> shared_gpu() {
        static std::mutex mutex;
        static std::weak_ptr<SharedGpu> current;
        std::lock_guard<std::mutex> lock(mutex);
        auto gpu = current.lock();
        if (gpu && gpu->device->GetDeviceRemovedReason() == S_OK)
            return gpu;
        gpu     = create_shared_gpu();
        current = gpu;
        return gpu;
    }

} // namespace

// ----------------------------------------------------------------------------

struct MfDecoder::Impl {
    AVCodecID codec_id = AV_CODEC_ID_NONE;
    AVRational time_base{1, 1};
    int par_width = 0, par_height = 0;
    StreamFormat stream;
    Colour stream_colour;

    bool mf_started = false;
    bool mta_held   = false;
    CO_MTA_USAGE_COOKIE mta_cookie{};

    // GPU decoding: the shared device (see SharedGpu), given to the decoder
    // through the manager. The ComPtrs below point into 'gpu'.
    std::shared_ptr<SharedGpu> gpu;
    ComPtr<ID3D11Device> d3d_device;
    ComPtr<ID3D11DeviceContext> d3d_context;
    ComPtr<IMFDXGIDeviceManager> dxgi_manager;
    ComPtr<ID3D11Texture2D> staging; // reused for reading frames back
    D3D11_TEXTURE2D_DESC staging_desc{};
    std::string adapter;
    bool hw_checked = false;
    bool hardware   = false;

    ComPtr<IMFTransform> mft;
    DWORD in_stream_id = 0, out_stream_id = 0;
    MFT_OUTPUT_STREAM_INFO out_info{};
    bool mft_provides_samples = false;

    // Negotiated output.
    ComPtr<IMFMediaType> out_type;
    const MfFormat *out_format = nullptr;
    UINT32 coded_width = 0, coded_height = 0; // MF_MT_FRAME_SIZE (buffer layout)
    int crop_x = 0, crop_y = 0;               // display aperture offset
    int width = 0, height = 0;                // display aperture size
    LONG default_stride = 0;
    Colour colour;

    // Packets: length prefixed streams go through mp4toannexb.
    AVBSFContext *bsf    = nullptr;
    AVPacket *bsf_packet = nullptr;
    // Annex B parameter sets, put in front of the first packet after a start or
    // flush in case the next picture isn't an IDR that mp4toannexb decorates.
    std::vector<uint8_t> parameter_sets;
    bool sample_sent = false;

    std::deque<ImageBufPtr> ready; // decoded while making room for input
    bool draining      = false;
    bool draining_done = false;
    bool produced_any  = false;
    std::string unsupported;

    ~Impl() {
        ready.clear();
        if (bsf)
            av_bsf_free(&bsf);
        if (bsf_packet)
            av_packet_free(&bsf_packet);
        out_type.Reset();
        if (mft) {
            mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
            mft.Reset();
        }
        // After the decoder, which holds on to the device manager.
        staging.Reset();
        dxgi_manager.Reset();
        d3d_context.Reset();
        d3d_device.Reset();
        gpu.reset(); // the last decoder releases the shared device here
        if (mf_started)
            mf_functions().MFShutdown();
        if (mta_held)
            CoDecrementMTAUsage(mta_cookie);
    }

    IMFSample *create_memory_sample(const void *data, const size_t size, DWORD align) {
        const auto &mf = mf_functions();
        ComPtr<IMFSample> sample;
        ComPtr<IMFMediaBuffer> buffer;
        align = std::max<DWORD>(align, 16);
        if (FAILED(mf.MFCreateSample(&sample)))
            return nullptr;
        if (FAILED(mf.MFCreateAlignedMemoryBuffer(DWORD(size), align - 1, &buffer)))
            return nullptr;
        if (data) {
            BYTE *dst = nullptr;
            if (FAILED(buffer->Lock(&dst, nullptr, nullptr)))
                return nullptr;
            std::memcpy(dst, data, size);
            buffer->Unlock();
            buffer->SetCurrentLength(DWORD(size));
        }
        if (FAILED(sample->AddBuffer(buffer.Get())))
            return nullptr;
        return sample.Detach();
    }

    // The first synchronous decoder registered for the codec. The process-wide
    // MTA is kept alive with CoIncrementMTAUsage rather than calling
    // CoInitializeEx, which leaves the calling thread's apartment untouched. The
    // Microsoft decoders are free threaded, so any decode thread can drive them.
    bool create_mft(const GUID &subtype, std::string &error) {
        const auto &mf = mf_functions();

        HRESULT hr = CoIncrementMTAUsage(&mta_cookie);
        if (FAILED(hr)) {
            error = "CoIncrementMTAUsage failed (" + hr_string(hr) + ")";
            return false;
        }
        mta_held = true;

        hr = mf.MFStartup(MF_VERSION, MFSTARTUP_LITE);
        if (FAILED(hr)) {
            error = "MFStartup failed (" + hr_string(hr) + ")";
            return false;
        }
        mf_started = true;

        MFT_REGISTER_TYPE_INFO in_type{MFMediaType_Video, subtype};
        IMFActivate **activate = nullptr;
        UINT32 count           = 0;
        hr                     = mf.MFTEnumEx(
            MFT_CATEGORY_VIDEO_DECODER,
            MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
            &in_type,
            nullptr,
            &activate,
            &count);
        if (FAILED(hr) || !count) {
            if (activate)
                CoTaskMemFree(activate);
            error = codec_id == AV_CODEC_ID_HEVC
                        ? "no Media Foundation HEVC decoder is installed; install \"HEVC "
                          "Video Extensions\" from the Microsoft Store"
                        : "no Media Foundation H.264 decoder is installed; on Windows N "
                          "editions, install the Media Feature Pack";
            return false;
        }

        std::string name;
        for (UINT32 i = 0; i < count; ++i) {
            if (!mft &&
                SUCCEEDED(activate[i]->ActivateObject(IID_PPV_ARGS(mft.GetAddressOf())))) {
                wchar_t wname[256];
                if (SUCCEEDED(activate[i]->GetString(
                        MFT_FRIENDLY_NAME_Attribute, wname, UINT32(std::size(wname)), nullptr)))
                    name = narrow(wname);
            }
            activate[i]->Release();
        }
        CoTaskMemFree(activate);

        if (!mft) {
            error = "could not create the Media Foundation decoder";
            return false;
        }
        spdlog::debug("Media Foundation: using decoder '{}'", name);
        return true;
    }

    // Give the decoder a D3D11 device so that it decodes on the GPU. Any
    // failure just leaves it on the CPU.
    void setup_gpu() {
        ComPtr<IMFAttributes> attrs;
        UINT32 aware = 0;
        if (FAILED(mft->GetAttributes(&attrs)) || !attrs ||
            FAILED(attrs->GetUINT32(MF_SA_D3D11_AWARE, &aware)) || !aware) {
            spdlog::debug("Media Foundation: the decoder can't use a D3D11 device");
            return;
        }

        gpu = shared_gpu();
        if (!gpu)
            return;
        HRESULT hr = mft->ProcessMessage(
            MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(gpu->manager.Get()));
        if (FAILED(hr)) {
            spdlog::debug(
                "Media Foundation: the decoder refused the D3D11 device ({})", hr_string(hr));
            gpu.reset();
            return;
        }
        d3d_device   = gpu->device;
        d3d_context  = gpu->context;
        dxgi_manager = gpu->manager;
        adapter      = gpu->adapter;
    }

    bool set_input_type(const GUID &subtype, const AVStream *s, std::string &error) {
        ComPtr<IMFMediaType> type;
        if (FAILED(mf_functions().MFCreateMediaType(&type))) {
            error = "MFCreateMediaType failed";
            return false;
        }
        const AVCodecParameters *par = s->codecpar;
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE, subtype);
        type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_MixedInterlaceOrProgressive);
        MFSetAttributeSize(
            type.Get(), MF_MT_FRAME_SIZE, UINT32(par->width), UINT32(par->height));
        if (s->avg_frame_rate.num > 0 && s->avg_frame_rate.den > 0)
            MFSetAttributeRatio(
                type.Get(),
                MF_MT_FRAME_RATE,
                UINT32(s->avg_frame_rate.num),
                UINT32(s->avg_frame_rate.den));
        if (par->sample_aspect_ratio.num > 0 && par->sample_aspect_ratio.den > 0)
            MFSetAttributeRatio(
                type.Get(),
                MF_MT_PIXEL_ASPECT_RATIO,
                UINT32(par->sample_aspect_ratio.num),
                UINT32(par->sample_aspect_ratio.den));

        const HRESULT hr = mft->SetInputType(in_stream_id, type.Get(), 0);
        if (FAILED(hr)) {
            error = "the decoder rejected the input type (" + hr_string(hr) + ")";
            return false;
        }
        return true;
    }

    // Pick and set the best output type the decoder offers, and record the
    // buffer layout that goes with it. Called at start and on every stream
    // change. Before it has seen an SPS the decoder offers placeholder types
    // (the HEVC decoder offers P010 even for 8 bit streams); the real ones come
    // with the first stream change.
    bool choose_output_type(std::string &error) {
        ComPtr<IMFMediaType> best;
        const MfFormat *best_format = nullptr;
        const bool gpu              = bool(dxgi_manager);
        std::string offered;

        for (DWORD i = 0;; ++i) {
            ComPtr<IMFMediaType> type;
            const HRESULT hr = mft->GetOutputAvailableType(out_stream_id, i, &type);
            if (hr == MF_E_NO_MORE_TYPES)
                break;
            if (hr == MF_E_TRANSFORM_TYPE_NOT_SET) {
                error = "the decoder has no input type";
                return false;
            }
            if (FAILED(hr))
                continue;

            GUID subtype;
            if (FAILED(type->GetGUID(MF_MT_SUBTYPE, &subtype)))
                continue;
            const MfFormat *f = find_format(subtype);
            offered += " " + fourcc_of(subtype) + (f ? "" : "(unsupported)");
            if (f && (!best_format || format_score(stream, *f, gpu) >
                                          format_score(stream, *best_format, gpu))) {
                best        = type;
                best_format = f;
            }
        }

        spdlog::debug(
            "Media Foundation: the decoder offers{}; using {}",
            offered,
            best_format ? best_format->name : "none");

        if (!best) {
            error = "the decoder offers no supported output format";
            return false;
        }

        HRESULT hr = mft->SetOutputType(out_stream_id, best.Get(), 0);
        if (FAILED(hr)) {
            error = "could not set the output type (" + hr_string(hr) + ")";
            return false;
        }
        out_format = best_format;

        if (FAILED(MFGetAttributeSize(
                best.Get(), MF_MT_FRAME_SIZE, &coded_width, &coded_height)) ||
            !coded_width || !coded_height) {
            coded_width  = UINT32(par_width);
            coded_height = UINT32(par_height);
        }

        // The decoder pads the coded size to whole macroblocks (1080 -> 1088) and
        // describes the visible part with the display aperture.
        crop_x = crop_y = 0;
        width           = int(coded_width);
        height          = int(coded_height);
        MFVideoArea area;
        if (SUCCEEDED(best->GetBlob(
                MF_MT_MINIMUM_DISPLAY_APERTURE,
                reinterpret_cast<UINT8 *>(&area),
                sizeof(area),
                nullptr)) ||
            SUCCEEDED(best->GetBlob(
                MF_MT_GEOMETRIC_APERTURE,
                reinterpret_cast<UINT8 *>(&area),
                sizeof(area),
                nullptr))) {
            if (area.Area.cx > 0 && area.Area.cy > 0 && area.OffsetX.value >= 0 &&
                area.OffsetY.value >= 0 &&
                area.OffsetX.value + area.Area.cx <= LONG(coded_width) &&
                area.OffsetY.value + area.Area.cy <= LONG(coded_height)) {
                crop_x = area.OffsetX.value & ~1;
                crop_y = area.OffsetY.value & ~1;
                width  = area.Area.cx;
                height = area.Area.cy;
            }
        }
        // Never more than the container says the picture is.
        width  = std::min(width, par_width);
        height = std::min(height, par_height);

        UINT32 stride = 0;
        default_stride =
            SUCCEEDED(best->GetUINT32(MF_MT_DEFAULT_STRIDE, &stride)) ? LONG(stride) : 0;

        colour = stream_colour;
        colour_from_type(best.Get(), colour);
        out_type = best;

        hr = mft->GetOutputStreamInfo(out_stream_id, &out_info);
        if (FAILED(hr)) {
            error = "could not get the output stream info (" + hr_string(hr) + ")";
            return false;
        }
        mft_provides_samples = out_info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES |
                                                   MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES);
        return true;
    }

    // Copy a picture the decoder left in a D3D11 texture into 'dst'.
    bool copy_from_texture(IMFDXGIBuffer *dxgi, const OutLayout &o, uint8_t *dst) {
        ComPtr<ID3D11Texture2D> texture;
        HRESULT hr = dxgi->GetResource(IID_PPV_ARGS(&texture));
        if (FAILED(hr)) {
            spdlog::warn(
                "Media Foundation: could not get the decoded texture ({})", hr_string(hr));
            return false;
        }
        UINT subresource = 0;
        dxgi->GetSubresourceIndex(&subresource);
        D3D11_TEXTURE2D_DESC desc;
        texture->GetDesc(&desc);
        if (int(desc.Height) < crop_y + height || int(desc.Width) < crop_x + width) {
            spdlog::warn(
                "Media Foundation: decoded texture {}x{} is smaller than the picture",
                desc.Width,
                desc.Height);
            return false;
        }

        // One staging texture, recreated only when the size or format changes.
        if (!staging || staging_desc.Width != desc.Width ||
            staging_desc.Height != desc.Height || staging_desc.Format != desc.Format) {
            staging.Reset();
            D3D11_TEXTURE2D_DESC sd{};
            sd.Width            = desc.Width;
            sd.Height           = desc.Height;
            sd.MipLevels        = 1;
            sd.ArraySize        = 1;
            sd.Format           = desc.Format;
            sd.SampleDesc.Count = 1;
            sd.Usage            = D3D11_USAGE_STAGING;
            sd.CPUAccessFlags   = D3D11_CPU_ACCESS_READ;
            hr                  = d3d_device->CreateTexture2D(&sd, nullptr, &staging);
            if (FAILED(hr)) {
                spdlog::warn(
                    "Media Foundation: could not create a staging texture ({})", hr_string(hr));
                return false;
            }
            staging_desc = sd;
        }

        d3d_context->CopySubresourceRegion(
            staging.Get(), 0, 0, 0, 0, texture.Get(), subresource, nullptr);

        D3D11_MAPPED_SUBRESOURCE map;
        hr = d3d_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map);
        if (FAILED(hr)) {
            spdlog::warn(
                "Media Foundation: could not map the staging texture ({})", hr_string(hr));
            return false;
        }
        // NV12/P010 textures: the chroma follows the luma at the full texture height.
        copy_picture(
            *out_format,
            o,
            static_cast<const uint8_t *>(map.pData),
            ptrdiff_t(map.RowPitch),
            int(desc.Height),
            crop_x,
            crop_y,
            dst);
        d3d_context->Unmap(staging.Get(), 0);
        return true;
    }

    // Copy a picture from a system memory buffer into 'dst'.
    bool copy_from_memory(IMFMediaBuffer *buffer, const OutLayout &o, uint8_t *dst) {
        ComPtr<IMF2DBuffer> buffer2d;
        BYTE *data    = nullptr;
        LONG pitch    = 0;
        DWORD length  = 0;
        bool locked2d = false;

        if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&buffer2d))) &&
            SUCCEEDED(buffer2d->Lock2D(&data, &pitch)))
            locked2d = true;

        const MfFormat &f = *out_format;
        if (!locked2d) {
            if (FAILED(buffer->Lock(&data, nullptr, &length))) {
                spdlog::warn("Media Foundation: could not lock the output buffer");
                return false;
            }
            // The software HEVC decoder reports the NV12 stride even for the
            // packed layouts (Y210, AYUV...), so only trust the stride if it fits;
            // otherwise derive it from the buffer size.
            pitch = default_stride;
            if (pitch < LONG(coded_width) * f.pixel_bytes)
                pitch = LONG(
                    (uint64_t(length) * f.size_den) / (uint64_t(f.size_num) * coded_height));
        }

        bool ok = true;
        if (pitch <= 0 || pitch < LONG(coded_width) * f.pixel_bytes ||
            (!locked2d && uint64_t(pitch) * coded_height * f.size_num / f.size_den > length)) {
            spdlog::warn(
                "Media Foundation: unexpected output buffer layout (pitch {}, size {})",
                pitch,
                length);
            ok = false;
        } else {
            copy_picture(f, o, data, ptrdiff_t(pitch), int(coded_height), crop_x, crop_y, dst);
        }

        if (locked2d)
            buffer2d->Unlock2D();
        else
            buffer->Unlock();
        return ok;
    }

    // Turn a decoded sample into an xstudio image.
    int sample_to_image(IMFSample *sample, ImageBufPtr &image) {
        const OutLayout o = make_out_layout(*out_format, stream.depth, width, height);

        image.reset(new ImageBuffer());
        auto *dst = reinterpret_cast<uint8_t *>(image->allocate(o.y_size + o.c_size));

        // A GPU picture is a single DXGI buffer; ConvertToContiguousBuffer() would
        // have the decoder copy it to system memory itself, so look at it first.
        bool ok       = false;
        bool from_gpu = false;
        DWORD count   = 0;
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFDXGIBuffer> dxgi;
        if (SUCCEEDED(sample->GetBufferCount(&count)) && count == 1 &&
            SUCCEEDED(sample->GetBufferByIndex(0, &buffer)) && SUCCEEDED(buffer.As(&dxgi))) {
            from_gpu = true;
            ok       = d3d_context && copy_from_texture(dxgi.Get(), o, dst);
        } else {
            buffer.Reset();
            if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)))
                ok = copy_from_memory(buffer.Get(), o, dst);
        }

        // The decoder accepts the GPU but still decodes on the CPU when the GPU
        // can't handle the stream (e.g. 4:2:2), so confirm it from the first frame.
        if (!hw_checked) {
            hw_checked = true;
            hardware   = from_gpu;
        }
        if (!ok) {
            image.reset();
            return AVERROR_EXTERNAL;
        }

        LONGLONG time = 0;
        const int64_t pts =
            SUCCEEDED(sample->GetSampleTime(&time)) ? int64_t(time) : int64_t(AV_NOPTS_VALUE);

        utility::JsonStore params;
        params["y_linesize"]              = int(o.y_stride);
        params["y_plane_bytes_offset"]    = size_t(0);
        params["crcb_linesize"]           = int(o.c_stride);
        params["crcb_plane_bytes_offset"] = o.y_size;
        populate_shader_params(params, o, colour, stream.rgb);

        utility::JsonStore metadata;
        metadata["pts"]             = pts;
        metadata["mf_format"]       = out_format->name;
        metadata["av_pix_fmt"]      = int(av_format_for(o));
        metadata["rgb_coded"]       = stream.rgb;
        metadata["color_space"]     = colour_space_name(colour.space);
        metadata["color_primaries"] = int(colour.primaries);
        metadata["color_trc"]       = int(colour.trc);
        metadata["full_range"]      = colour.range == AVCOL_RANGE_JPEG;
        metadata["value_bits"]      = std::min(stream.depth, out_format->bits);
        metadata["has_alpha"]       = false;

        image->set_image_dimensions({width, height});
        image->set_shader_params(params);
        image->set_metadata(metadata);
        if (pts != AV_NOPTS_VALUE)
            image->set_display_timestamp_seconds(
                double(pts) * double(time_base.num) / double(time_base.den));
        produced_any = true;
        return 0;
    }

    // One ProcessOutput round. Returns 0 with 'image' set, AVERROR(EAGAIN) if
    // the decoder needs more input, or a negative AVERROR on failure.
    int process_output(ImageBufPtr &image) {
        for (int stream_changes = 0;;) {
            ComPtr<IMFSample> sample;
            if (!mft_provides_samples) {
                sample.Attach(
                    create_memory_sample(nullptr, out_info.cbSize, out_info.cbAlignment));
                if (!sample)
                    return AVERROR(ENOMEM);
            }

            MFT_OUTPUT_DATA_BUFFER out{};
            out.dwStreamID = out_stream_id;
            out.pSample    = sample.Get();
            DWORD status   = 0;

            const HRESULT hr = mft->ProcessOutput(0, 1, &out, &status);
            if (out.pEvents)
                out.pEvents->Release();
            // When the decoder provides the sample, we own the reference it returns.
            ComPtr<IMFSample> produced;
            if (out.pSample && out.pSample != sample.Get())
                produced.Attach(out.pSample);
            else
                produced = sample;

            if (SUCCEEDED(hr))
                return produced ? sample_to_image(produced.Get(), image) : AVERROR(EAGAIN);

            if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                return AVERROR(EAGAIN);

            if (hr == MF_E_TRANSFORM_STREAM_CHANGE && stream_changes++ < 4) {
                // Always happens once the first SPS has been parsed, and again on
                // a resolution or bit depth change.
                std::string error;
                if (!choose_output_type(error)) {
                    spdlog::warn("Media Foundation: {}", error);
                    return AVERROR_EXTERNAL;
                }
                continue;
            }

            spdlog::warn("Media Foundation: ProcessOutput failed ({})", hr_string(hr));
            return AVERROR_EXTERNAL;
        }
    }

    // Hand one Annex B access unit to the decoder.
    int process_input(const uint8_t *data, const size_t size, const AVPacket *packet) {
        std::vector<uint8_t> with_parameter_sets;
        if (!sample_sent && !parameter_sets.empty()) {
            with_parameter_sets.reserve(parameter_sets.size() + size);
            with_parameter_sets.insert(
                with_parameter_sets.end(), parameter_sets.begin(), parameter_sets.end());
            with_parameter_sets.insert(with_parameter_sets.end(), data, data + size);
        }
        const uint8_t *payload =
            with_parameter_sets.empty() ? data : with_parameter_sets.data();
        const size_t length = with_parameter_sets.empty() ? size : with_parameter_sets.size();

        ComPtr<IMFSample> sample;
        sample.Attach(create_memory_sample(payload, length, 1));
        if (!sample)
            return AVERROR(ENOMEM);

        // Timestamps go through unchanged rather than rescaled to 100ns units:
        // the decoder only reorders them along with the pictures, so they stay
        // exact for any time base.
        sample->SetSampleTime(packet->pts);
        if (packet->duration > 0)
            sample->SetSampleDuration(packet->duration);
        if (packet->flags & AV_PKT_FLAG_KEY)
            sample->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        if (!sample_sent)
            sample->SetUINT32(MFSampleExtension_Discontinuity, TRUE);

        for (int attempt = 0; attempt < 64; ++attempt) {
            const HRESULT hr = mft->ProcessInput(in_stream_id, sample.Get(), 0);
            if (SUCCEEDED(hr)) {
                sample_sent = true;
                return 0;
            }
            if (hr != MF_E_NOTACCEPTING) {
                if (!produced_any) {
                    // Most likely a profile, bit depth or chroma format the
                    // Windows decoder doesn't support.
                    unsupported =
                        "the Windows decoder rejected the stream (" + hr_string(hr) + ")";
                    return AVERROR(ENOTSUP);
                }
                spdlog::warn("Media Foundation: ProcessInput failed ({})", hr_string(hr));
                return AVERROR_INVALIDDATA;
            }

            // The decoder has output waiting: take it, then try again.
            ImageBufPtr image;
            const int ret = process_output(image);
            if (ret == 0)
                ready.push_back(std::move(image));
            else if (ret != AVERROR(EAGAIN))
                return ret;
        }
        spdlog::warn("Media Foundation: the decoder neither accepts input nor produces output");
        return AVERROR_EXTERNAL;
    }

    void reset_bitstream_filter() {
        if (bsf)
            av_bsf_flush(bsf);
        if (bsf_packet)
            av_packet_unref(bsf_packet);
    }
};

MfDecoder::MfDecoder(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

MfDecoder::~MfDecoder() = default;

bool MfDecoder::eligible(const AVStream *stream, std::string &reason) {
    StreamFormat format;
    return choose(stream, format, reason);
}

std::unique_ptr<MfDecoder> MfDecoder::create(const AVStream *stream, std::string &error) {

    auto impl = std::make_unique<Impl>();
    if (!choose(stream, impl->stream, error))
        return nullptr;

    // Debugging aid, and how the fallback/failure paths are tested.
    if (std::getenv("XSTUDIO_MEDIA_FOUNDATION_FORCE_FAILURE")) {
        error = "decoder creation disabled by XSTUDIO_MEDIA_FOUNDATION_FORCE_FAILURE";
        return nullptr;
    }

    const auto &mf = mf_functions();
    if (!mf.loaded) {
        error = mf.error;
        return nullptr;
    }

    const AVCodecParameters *par  = stream->codecpar;
    impl->codec_id                = par->codec_id;
    impl->time_base               = stream->time_base;
    impl->par_width               = par->width;
    impl->par_height              = par->height;
    impl->stream_colour.space     = par->color_space;
    impl->stream_colour.primaries = par->color_primaries;
    impl->stream_colour.trc       = par->color_trc;
    impl->stream_colour.range     = par->color_range;

    // Length prefixed (MP4/MOV) packets are converted to Annex B, which is all
    // the Windows decoders take. The filter's output extradata holds the
    // parameter sets in Annex B form.
    if (is_length_prefixed(par)) {
        const AVBitStreamFilter *filter = av_bsf_get_by_name(
            par->codec_id == AV_CODEC_ID_H264 ? "h264_mp4toannexb" : "hevc_mp4toannexb");
        if (!filter || av_bsf_alloc(filter, &impl->bsf) < 0 ||
            avcodec_parameters_copy(impl->bsf->par_in, par) < 0) {
            error = "could not create the mp4toannexb bitstream filter";
            return nullptr;
        }
        impl->bsf->time_base_in = stream->time_base;
        if (av_bsf_init(impl->bsf) < 0) {
            error = "could not initialise the mp4toannexb bitstream filter";
            return nullptr;
        }
        impl->bsf_packet = av_packet_alloc();
        if (!impl->bsf_packet) {
            error = "out of memory";
            return nullptr;
        }
        const AVCodecParameters *out = impl->bsf->par_out;
        if (out->extradata_size > 0)
            impl->parameter_sets.assign(out->extradata, out->extradata + out->extradata_size);
    } else if (par->extradata_size > 4) {
        impl->parameter_sets.assign(par->extradata, par->extradata + par->extradata_size);
    }

    const GUID &subtype =
        par->codec_id == AV_CODEC_ID_H264 ? MFVideoFormat_H264 : MFVideoFormat_HEVC;

    if (!impl->create_mft(subtype, error))
        return nullptr;

    HRESULT hr = impl->mft->GetStreamIDs(1, &impl->in_stream_id, 1, &impl->out_stream_id);
    if (hr == E_NOTIMPL) {
        impl->in_stream_id = impl->out_stream_id = 0;
    } else if (FAILED(hr)) {
        error = "could not get the decoder's stream IDs (" + hr_string(hr) + ")";
        return nullptr;
    }

    // Before the media types are set, so that they are negotiated for the GPU.
    if (!std::getenv("XSTUDIO_MEDIA_FOUNDATION_NO_GPU"))
        impl->setup_gpu();

    if (!impl->set_input_type(subtype, stream, error))
        return nullptr;
    if (!impl->choose_output_type(error))
        return nullptr;

    impl->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    impl->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);

    return std::unique_ptr<MfDecoder>(new MfDecoder(std::move(impl)));
}

int MfDecoder::send_packet(const AVPacket *packet) {
    Impl &d = *impl_;

    if (!packet || !packet->size) {
        // Start draining: everything sent so far comes out of receive_frame,
        // then AVERROR_EOF.
        if (!d.draining) {
            d.mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
            d.draining = true;
        }
        return 0;
    }
    if (d.draining)
        return AVERROR_EOF;

    // Output frames are matched to the stream by their timestamps.
    if (packet->pts == AV_NOPTS_VALUE) {
        d.unsupported = "stream packets have no timestamps";
        return AVERROR(ENOTSUP);
    }

    if (!d.bsf)
        return d.process_input(packet->data, size_t(packet->size), packet);

    int ret = av_packet_ref(d.bsf_packet, packet);
    if (ret < 0)
        return ret;
    ret = av_bsf_send_packet(d.bsf, d.bsf_packet);
    if (ret < 0) {
        av_packet_unref(d.bsf_packet);
        return ret;
    }
    while ((ret = av_bsf_receive_packet(d.bsf, d.bsf_packet)) == 0) {
        // mp4toannexb doesn't touch the timestamps, but take the caller's to be sure.
        const int r = d.process_input(d.bsf_packet->data, size_t(d.bsf_packet->size), packet);
        av_packet_unref(d.bsf_packet);
        if (r < 0)
            return r;
    }
    return ret == AVERROR(EAGAIN) || ret == AVERROR_EOF ? 0 : ret;
}

int MfDecoder::receive_frame(ImageBufPtr &image) {
    Impl &d = *impl_;

    if (!d.ready.empty()) {
        image = std::move(d.ready.front());
        d.ready.pop_front();
        return 0;
    }
    if (d.draining_done)
        return AVERROR_EOF;

    const int ret = d.process_output(image);
    if (ret == AVERROR(EAGAIN) && d.draining) {
        d.draining_done = true;
        return AVERROR_EOF;
    }
    if (ret < 0 && ret != AVERROR(EAGAIN) && d.draining) {
        // Never let a failed drain stall callers that loop until EOF.
        d.draining_done = true;
    }
    return ret;
}

void MfDecoder::flush() {
    Impl &d = *impl_;
    if (d.mft)
        d.mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    d.ready.clear();
    d.reset_bitstream_filter();
    d.sample_sent   = false;
    d.draining      = false;
    d.draining_done = false;
}

std::string MfDecoder::output_format_name() const {
    return impl_->out_format ? impl_->out_format->name : "none";
}

bool MfDecoder::using_hardware() const { return impl_->hardware; }

std::string MfDecoder::adapter_name() const { return impl_->adapter; }

const std::string &MfDecoder::unsupported_reason() const { return impl_->unsupported; }

} // namespace xstudio::media_reader::ffmpeg
