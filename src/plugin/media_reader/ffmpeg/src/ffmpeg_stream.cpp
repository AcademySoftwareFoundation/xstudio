// SPDX-License-Identifier: Apache-2.0
#include <chrono>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include "ffmpeg_stream.hpp"
#include "xstudio/media/media_error.hpp"
#include "xstudio/ui/opengl/shader_program_base.hpp"

#ifdef __GNUC__ // Check if GCC compiler is being used
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

using namespace xstudio::media_reader::ffmpeg;
using namespace xstudio::media_reader;
using namespace xstudio;
// check for error code on an avcodec function and throw an exception
void xstudio::media_reader::ffmpeg::AVC_CHECK_THROW(int errorNum, const char *avc_command) {
    if (!errorNum)
        return;
    std::array<char, 4096> buf{};

    if (!av_strerror(errorNum, buf.data(), buf.size())) {
        if (-errorNum == ENOENT) {
            throw media_missing_error(
                std::string() + avc_command + " " + buf.data() + " (ffmpeg reader).");
        } else {
            throw media_corrupt_error(
                std::string() + avc_command + " " + buf.data() + " (ffmpeg reader).");
        }
    } else {
        throw media_corrupt_error(
            std::string("FFMPEG reader: ") + avc_command + " unknown error num " +
            std::to_string(errorNum) + ".");
    }
}

namespace {

static const utility::Uuid ffmpeg_shader_uuid_yuv{"9854e7c0-2e32-4600-aedd-463b2a6de95a"};
static const utility::Uuid ffmpeg_shader_uuid_rgb{"20015805-0b83-426a-bf7e-f6549226bfef"};

static const std::string the_shader_yuv = R"(
#version 410 core
uniform ivec2 texture_dims;
uniform int pix_fmt;
uniform int y_linesize;
uniform int u_linesize;
uniform int v_linesize;
uniform int a_linesize;
uniform int y_plane_bytes_offset;
uniform int u_plane_bytes_offset;
uniform int v_plane_bytes_offset;
uniform int a_plane_bytes_offset;
uniform bool half_scale_uvy;
uniform bool half_scale_uvx;
uniform int bits_per_channel;
uniform mat3 yuv_conv;
uniform ivec3 yuv_offsets;
uniform float norm_coeff;

uvec4 get_image_data_4bytes(int byte_address);

int get_image_data_2bytes(int byte_address);

int get_image_data_1byte(int byte_address);

int yuv_tex_lookup_10bit(
	ivec2 image_coord,
	int offset,
	int linestride)
{
    int address = offset + image_coord.x*2 + image_coord.y*linestride;
    return get_image_data_2bytes(address);
}

int yuv_tex_lookup_8bit(
	ivec2 image_coord,
	int offset,
	int linestride)
{
    int address = offset + image_coord.x + image_coord.y*linestride;
    return get_image_data_1byte(address);
}

vec4 fetch_rgba_pixel(ivec2 image_coord)
{

    if (image_coord.x < image_bounds_min.x || image_coord.x >= image_bounds_max.x) return vec4(0.0,0.0,0.0,0.0);
	if (image_coord.y < image_bounds_min.y || image_coord.y >= image_bounds_max.y) return vec4(0.0,0.0,0.0,0.0);

	ivec3 yuv;
	float a = 1.0;

	ivec2 uv_coord = ivec2(
		half_scale_uvx ? image_coord.x >> 1 : image_coord.x,
		half_scale_uvy ? image_coord.y >> 1 : image_coord.y
		);

	if (bits_per_channel == 10 || bits_per_channel == 12) {

		yuv = ivec3(yuv_tex_lookup_10bit(image_coord, y_plane_bytes_offset, y_linesize),
			yuv_tex_lookup_10bit(uv_coord, u_plane_bytes_offset, u_linesize),
			yuv_tex_lookup_10bit(uv_coord, v_plane_bytes_offset, v_linesize)
			);

		// 4:2:2 chroma is co-sited with the even columns: an odd column takes the average
		// of the samples either side, when there is one to its right.
		if (half_scale_uvx && ((image_coord.x & 1) == 1) && image_coord.x + 1 < image_bounds_max.x) {

			uv_coord.x = uv_coord.x + 1;
			ivec3 yuv2 = ivec3(yuv.x,
				yuv_tex_lookup_10bit(uv_coord, u_plane_bytes_offset, u_linesize),
				yuv_tex_lookup_10bit(uv_coord, v_plane_bytes_offset, v_linesize)
				);

			yuv = (yuv + yuv2 + 1) >> 1;

		}

		if (a_linesize != 0) {
			a = float(yuv_tex_lookup_10bit(image_coord, a_plane_bytes_offset, a_linesize))*norm_coeff;
		}

	} else {

		yuv = ivec3( yuv_tex_lookup_8bit(image_coord, y_plane_bytes_offset, y_linesize),
				yuv_tex_lookup_8bit(uv_coord, u_plane_bytes_offset, u_linesize),
				yuv_tex_lookup_8bit(uv_coord, v_plane_bytes_offset, v_linesize));

		if (a_linesize != 0) {
			a = float(yuv_tex_lookup_8bit(image_coord, a_plane_bytes_offset, a_linesize))*norm_coeff;
		}

	}

	yuv -= yuv_offsets;

	return vec4(vec3(yuv) * yuv_conv * norm_coeff, a); //divide by 1023.0
}
)";

static const std::string the_shader_rgb = R"(
#version 410 core
uniform ivec2 texture_dims;
uniform int pix_fmt;
uniform int y_linesize;
uniform int u_linesize;
uniform int v_linesize;
uniform int a_linesize;
uniform int y_plane_bytes_offset;
uniform int u_plane_bytes_offset;
uniform int v_plane_bytes_offset;
uniform int a_plane_bytes_offset;
uniform bool half_scale_uvy;
uniform bool half_scale_uvx;
uniform int bits_per_channel;
uniform mat3 yuv_conv;
uniform ivec3 yuv_offsets;
uniform float norm_coeff;

uvec4 get_image_data_4bytes(int byte_address);

int get_image_data_2bytes(int byte_address);

int get_image_data_1byte(int byte_address);

vec4 fetch_rgba_pixel_from_rgb24(ivec2 image_coord, bool bgr)
{
	int address = image_coord.x*3 + image_coord.y*y_linesize;
	uvec3 pix_fmt = bgr ? get_image_data_4bytes(address).zyx : get_image_data_4bytes(address).xyz;
	return vec4(vec3(pix_fmt) * norm_coeff, 1.0);
}

vec4 fetch_rgba_pixel_from_rgba32(ivec2 image_coord)
{
	int address = image_coord.x*4 + image_coord.y*y_linesize;
	uvec4 rgba = get_image_data_4bytes(address);
	if (pix_fmt == 3) { // AV_PIX_FMT_ARGB
		rgba.xyzw = rgba.yzwx;
	} else if (pix_fmt == 4) { // AV_PIX_FMT_RGBA
        //nope
	} else if (pix_fmt == 5) { // AV_PIX_FMT_ABGR
		rgba.xyzw = rgba.wzyx;
	} else if (pix_fmt == 6) { // AV_PIX_FMT_BGRA
		rgba.xyzw = rgba.zyxw;
	}

	return vec4(rgba) * norm_coeff;
}

vec4 fetch_rgba_pixel_from_rgb_48(ivec2 image_coord)
{
    // 2 bytes per channel, 3 channels per pix
	int address = image_coord.x*6 + image_coord.y*y_linesize;
    ivec4 rgba;
    rgba.x = get_image_data_2bytes(address);
    rgba.y = get_image_data_2bytes(address+2);
    rgba.z = get_image_data_2bytes(address+4);
    return vec4(vec3(rgba.xyz) * norm_coeff, 1.0f);
}

vec4 fetch_rgba_pixel_from_rgbf32(ivec2 image_coord)
{
    // 4 bytes per channel, 3 channels per pix
	int address = image_coord.x*12 + image_coord.y*y_linesize;
    ivec4 rgba;
    return vec4(get_image_data_float32(address),
        get_image_data_float32(address+4),
        get_image_data_float32(address+8),
        1.0
    );
}

vec4 fetch_rgba_pixel_from_rgba_64(ivec2 image_coord)
{
    // 2 bytes per channel, 4 channels per pix
	int address = image_coord.x*8 + image_coord.y*y_linesize;
    ivec4 rgba;
    rgba.x = get_image_data_2bytes(address);
    rgba.y = get_image_data_2bytes(address+2);
    rgba.z = get_image_data_2bytes(address+4);
    rgba.w = get_image_data_2bytes(address+6);
    return vec4(rgba) * norm_coeff;
}


vec4 fetch_rgba_pixel_from_gbr_planar(ivec2 image_coord)
{
    // 2 bytes per channel, 3 channels per pix
	int address = image_coord.x*2 + image_coord.y*y_linesize;

    ivec4 rgba;
    rgba.x = get_image_data_2bytes(address+v_plane_bytes_offset);
    rgba.y = get_image_data_2bytes(address+y_plane_bytes_offset);
    rgba.z = get_image_data_2bytes(address+u_plane_bytes_offset);
    if (a_linesize != 0) {
        rgba.w = get_image_data_2bytes(address+a_plane_bytes_offset);
        return vec4(rgba) * norm_coeff;
    } else {
        return vec4(vec3(rgba.xyz) * norm_coeff, 1.0f);
    }

}

vec4 fetch_rgba_pixel(ivec2 image_coord)
{
	if (pix_fmt == 10) {
        return fetch_rgba_pixel_from_rgbf32(image_coord);
    } else if (pix_fmt == 9) {
        return fetch_rgba_pixel_from_rgba_64(image_coord);
     }else if (pix_fmt == 8) {
		return fetch_rgba_pixel_from_rgb_48(image_coord);
	} else if (pix_fmt == 7) {
		return fetch_rgba_pixel_from_gbr_planar(image_coord);
	} else if (pix_fmt > 2) {
		return fetch_rgba_pixel_from_rgba32(image_coord);
	} else {
		return fetch_rgba_pixel_from_rgb24(image_coord, pix_fmt == 2);
	}
}
)";

static const ui::viewport::GPUShaderPtr
    ffmpeg_shader_yuv(new ui::opengl::OpenGLShader(ffmpeg_shader_uuid_yuv, the_shader_yuv));

static const ui::viewport::GPUShaderPtr
    ffmpeg_shader_rgb(new ui::opengl::OpenGLShader(ffmpeg_shader_uuid_rgb, the_shader_rgb));

static const std::set<int> shader_supported_pix_formats = {
    AV_PIX_FMT_RGB24,       AV_PIX_FMT_BGR24,        AV_PIX_FMT_RGB48LE,
    AV_PIX_FMT_RGBA64LE,    AV_PIX_FMT_ARGB,         AV_PIX_FMT_RGBA,
    AV_PIX_FMT_BGRA,        AV_PIX_FMT_YUV422P,      AV_PIX_FMT_YUVJ422P,
    AV_PIX_FMT_YUV420P,     AV_PIX_FMT_YUVJ420P,     AV_PIX_FMT_YUV422P10LE,
    AV_PIX_FMT_YUV420P10LE, AV_PIX_FMT_YUV444P,      AV_PIX_FMT_YUVJ444P,
    AV_PIX_FMT_YUV444P10LE, AV_PIX_FMT_YUVA444P10LE, AV_PIX_FMT_YUV422P12LE,
    AV_PIX_FMT_YUV444P12LE, AV_PIX_FMT_YUVA422P12LE, AV_PIX_FMT_YUVA444P12LE,
    AV_PIX_FMT_YUVA420P,    AV_PIX_FMT_YUVA422P,     AV_PIX_FMT_YUVA444P,
    AV_PIX_FMT_GBRP10LE,    AV_PIX_FMT_GBRP12LE,     AV_PIX_FMT_GBRAP10LE,
    AV_PIX_FMT_GBRAP12LE,   AV_PIX_FMT_GBRAP16LE,    AV_PIX_FMT_GBRAP16LE,
    AV_PIX_FMT_RGBF32LE};

// Matrix generated with colour science for Python 0.3.15

// BT.601 (also see Poynton Digital Video and HD 2012 Eq 29.4)
static const Imath::M33f
    YCbCr_to_RGB_601(1., 0., 1.402, 1., -0.34413629, -0.71413629, 1., 1.772, -0.);
// BT.2020
static const Imath::M33f
    YCbCr_to_RGB_2020(1., -0., 1.4746, 1., -0.16455313, -0.57135313, 1., 1.8814, 0.);
// BT.709 (also see Poynton Digital Video and HD 2012 Eq 30.4)
static const Imath::M33f
    YCbCr_to_RGB_709(1., 0., 1.5748, 1., -0.18732427, -0.46812427, 1., 1.8556, 0.);

void set_shader_pix_format_info(
    xstudio::utility::JsonStore &jsn,
    AVCodecID codec_id,
    AVPixelFormat pix_fmt,
    AVColorRange color_range,
    AVColorSpace colorspace) {
    const AVPixFmtDescriptor *pixel_desc = av_pix_fmt_desc_get(pix_fmt);

    // Pixel format
    switch (pix_fmt) {
    case AV_PIX_FMT_RGB24:
        jsn["pix_fmt"] = 1;
        break;
    case AV_PIX_FMT_BGR24:
        jsn["pix_fmt"] = 2;
        break;
    case AV_PIX_FMT_ARGB:
        jsn["pix_fmt"] = 3;
        break;
    case AV_PIX_FMT_RGBA:
        jsn["pix_fmt"] = 4;
        break;
    case AV_PIX_FMT_ABGR:
        jsn["pix_fmt"] = 5;
        break;
    case AV_PIX_FMT_BGRA:
        jsn["pix_fmt"] = 6;
        break;
    case AV_PIX_FMT_GBRP10LE:
        jsn["pix_fmt"] = 7;
        break;
    case AV_PIX_FMT_GBRP12LE:
        jsn["pix_fmt"] = 7;
        break;
    case AV_PIX_FMT_GBRAP10LE:
        jsn["pix_fmt"] = 7;
        break;
    case AV_PIX_FMT_GBRAP12LE:
        jsn["pix_fmt"] = 7;
        break;
    case AV_PIX_FMT_GBRP16LE:
        jsn["pix_fmt"] = 7;
        break;
    case AV_PIX_FMT_GBRAP16LE:
        jsn["pix_fmt"] = 7;
        break;
    case AV_PIX_FMT_RGB48LE:
        jsn["pix_fmt"] = 8;
        break;
    case AV_PIX_FMT_RGBA64LE:
        jsn["pix_fmt"] = 9;
        break;
    case AV_PIX_FMT_RGBF32LE:
        jsn["pix_fmt"] = 10;
        break;
    default:
        jsn["pix_fmt"] = 0;
    };

    // Chroma subsampling
    jsn["half_scale_uvx"] = pixel_desc->log2_chroma_w;
    jsn["half_scale_uvy"] = pixel_desc->log2_chroma_h;

    // Bit depth
    const int bitdepth      = pixel_desc->comp[0].depth;
    const int max_cv        = std::floor(std::pow(2, bitdepth) - 1);
    jsn["bits_per_channel"] = bitdepth;
    jsn["norm_coeff"]       = 1.0f / max_cv;

    // YCbCr to RGB matrix and offset
    Imath::M33f yuv_to_rgb;

    switch (colorspace) {
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
        // TODO: ColSci
        // Handle BT2020 CL
        yuv_to_rgb = YCbCr_to_RGB_2020;
        break;
    case AVCOL_SPC_BT709:
        yuv_to_rgb = YCbCr_to_RGB_709;
        break;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M:
    default:
        yuv_to_rgb = YCbCr_to_RGB_601;
        break;
    }

    switch (color_range) {
    case AVCOL_RANGE_JPEG: {
        Imath::V3f offset(0, 128, 128);
        offset *= std::pow(2.0f, float(bitdepth - 8));
        jsn["yuv_offsets"] = {"ivec3", 1, offset[0], offset[1], offset[2]};
    } break;
    case AVCOL_RANGE_MPEG:
    default: {
        Imath::V4f range(16, 235, 16, 240);
        range *= std::pow(2.0f, float(bitdepth - 8));

        Imath::M33f scale;
        scale[0][0] = 1.f * max_cv / (range[1] - range[0]);
        scale[1][1] = 1.f * max_cv / (range[3] - range[2]);
        scale[2][2] = 1.f * max_cv / (range[3] - range[2]);
        yuv_to_rgb *= scale;

        Imath::V3f offset(16, 128, 128);
        offset *= std::pow(2, bitdepth - 8);
        jsn["yuv_offsets"] = {"ivec3", 1, offset[0], offset[1], offset[2]};
    }
    }

    jsn["yuv_conv"] = yuv_to_rgb.transposed();
}


#define STRIDE_ALIGN 64
/*
 * The following function replaces avcodec_default_get_buffer2 and update_frame_pool
 * from libavcodec/decode.c in ffmpeg libs. This means we allocate buffers for
 * ffmpeg to decode into. The trick is we 'hide' an xstudio ImageBuffer object
 * on the AVFrame ... this ImageBuffer actually owns the allocated memory that
 * is given to ffmpeg for decoding. When we want to 'copy' the decoded image
 * from the AVFrame to an xstudio ImageBuffer, we just steal that hidden
 * ImageBuffer (via shared_ptr).
 *
 * FFMpeg does some sneaky stuff with AVFrames, creating them when it needs to
 * but not necessarily giving them to us, or giving them to us at some point
 * in the future. We therefore also need our own 'deleter' function that will
 * destroy our hidden ImageBuffer if it was never stolen by xstudio - i.e. in
 * the case when ffmpeg needed an AVFrame for it's own use but not as something
 * it would return to the client for image display.
 */

void image_buf_ptr_deleter(void *, uint8_t *data) {
    auto *buf_object_ptr = (ImageBufPtr *)data;
    if (buf_object_ptr) {
        delete buf_object_ptr;
    }
}

static int setup_video_buffer(AVCodecContext *ctx, AVFrame *ffmpeg_frame_, int /*flags*/) {
    // Code adapted from tools/target_dec_fuzzer.c

    std::array<ptrdiff_t, 4> linesizes;
    std::array<size_t, 4> planesizes;
    std::array<int, AV_NUM_DATA_POINTERS> linesizes_align;
    size_t total_size = 0;
    int i             = 0;
    int ret           = 0;
    int w             = ffmpeg_frame_->width;
    int h             = ffmpeg_frame_->height;

    avcodec_align_dimensions2(ctx, &w, &h, linesizes_align.data());
    ret = av_image_fill_linesizes(ffmpeg_frame_->linesize, ctx->pix_fmt, w);
    if (ret < 0)
        return ret;

    for (i = 0; i < 4 && ffmpeg_frame_->linesize[i]; i++)
        linesizes[i] = ffmpeg_frame_->linesize[i] =
            FFALIGN(ffmpeg_frame_->linesize[i], linesizes_align[i]);
    for (; i < 4; i++)
        linesizes[i] = 0;

    ret = av_image_fill_plane_sizes(planesizes.data(), ctx->pix_fmt, h, linesizes.data());
    if (ret < 0)
        return ret;

    for (i = 0; i < 4; i++)
        total_size += planesizes[i];

    // Data is backed by a single continuous buffer.
    ImageBufPtr buf_ptr(new ImageBuffer());
    auto *buffer = (uint8_t *)buf_ptr->allocate(total_size + 4096);

    ffmpeg_frame_->extended_data = ffmpeg_frame_->data;
    for (i = 0; i < 4 && planesizes[i]; i++) {
        // Create an AVBuffer from our existing data
        auto *buf_object_ptr  = new ImageBufPtr(buf_ptr);
        ffmpeg_frame_->buf[i] = av_buffer_create(
            (uint8_t *)buf_object_ptr, planesizes[i], image_buf_ptr_deleter, nullptr, 0);

        ffmpeg_frame_->data[i] = buffer;
        buffer += planesizes[i];
    }
    for (; i < AV_NUM_DATA_POINTERS; i++) {
        ffmpeg_frame_->data[i]     = nullptr;
        ffmpeg_frame_->linesize[i] = 0;
    }

    return 0;
}

} // namespace

namespace xstudio::media_reader::ffmpeg {

void populate_shader_pix_format_info(
    xstudio::utility::JsonStore &metadata,
    const AVCodecID codec_id,
    const AVPixelFormat pixel_format,
    const AVColorRange color_range,
    const AVColorSpace colorspace) {
    set_shader_pix_format_info(metadata, codec_id, pixel_format, color_range, colorspace);
}

// The SWS_CS_* coefficient set matching a stream's colourspace. Only needed where
// sws does the YUV to RGB conversion itself - everywhere else our own shader does
// it, from the matrix built in set_shader_pix_format_info.
int sws_colourspace_from_av(const AVColorSpace colorspace) {
    switch (colorspace) {
    case AVCOL_SPC_BT709:
        return SWS_CS_ITU709;
    case AVCOL_SPC_FCC:
        return SWS_CS_FCC;
    case AVCOL_SPC_SMPTE240M:
        return SWS_CS_SMPTE240M;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
        return SWS_CS_BT2020;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M:
    default:
        return SWS_CS_ITU601;
    }
}

// For pixel formats our shader can't unpack directly (packed YUV like uyvy422/v210,
// big-endian RGB etc), pick the closest shader-supported format that is a lossless (or
// near lossless) repack. This preserves bit depth and, for YUV, the original code
// values so that they can be inspected with the pixel probe. Returns AV_PIX_FMT_NONE
// if there is no sensible match, in which case we fall back to 8 bit RGBA.
AVPixelFormat shader_friendly_pix_format(const AVPixelFormat src) {
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(src);
    if (!d || d->nb_components < 3 ||
        (d->flags & (AV_PIX_FMT_FLAG_PAL | AV_PIX_FMT_FLAG_BITSTREAM | AV_PIX_FMT_FLAG_FLOAT |
                     AV_PIX_FMT_FLAG_BAYER)))
        return AV_PIX_FMT_NONE;

    const int depth     = d->comp[0].depth;
    const bool has_a    = d->flags & AV_PIX_FMT_FLAG_ALPHA;
    const bool is_rgb   = d->flags & AV_PIX_FMT_FLAG_RGB;
    const int chroma_w  = d->log2_chroma_w;
    const int chroma_h  = d->log2_chroma_h;

    if (is_rgb) {
        if (depth <= 8)
            return AV_PIX_FMT_NONE; // handled by RGBA
        if (depth > 16)
            return AV_PIX_FMT_NONE;
        return has_a ? AV_PIX_FMT_RGBA64LE : AV_PIX_FMT_RGB48LE;
    }

    // YUV
    if (depth <= 8) {
        if (has_a) {
            if (chroma_h)
                return AV_PIX_FMT_YUVA420P;
            return chroma_w ? AV_PIX_FMT_YUVA422P : AV_PIX_FMT_YUVA444P;
        }
        if (chroma_h)
            return AV_PIX_FMT_YUV420P;
        return chroma_w ? AV_PIX_FMT_YUV422P : AV_PIX_FMT_YUV444P;
    } else if (depth <= 10) {
        if (has_a)
            return AV_PIX_FMT_YUVA444P10LE;
        if (chroma_h)
            return AV_PIX_FMT_YUV420P10LE;
        return chroma_w ? AV_PIX_FMT_YUV422P10LE : AV_PIX_FMT_YUV444P10LE;
    } else if (depth <= 12) {
        if (has_a)
            return chroma_w ? AV_PIX_FMT_YUVA422P12LE : AV_PIX_FMT_YUVA444P12LE;
        return chroma_w ? AV_PIX_FMT_YUV422P12LE : AV_PIX_FMT_YUV444P12LE;
    }
    return AV_PIX_FMT_NONE;
}
} // namespace xstudio::media_reader::ffmpeg


ImageBufPtr FFMpegStream::get_ffmpeg_frame_as_xstudio_image() {

    ImageBufPtr image_buffer;
    // DebugTimer d("copy_avframe_to_xstudio_buffer", 1);

    int ffmpeg_pixel_format = codec_context_->pix_fmt;

    xstudio::utility::JsonStore jsn;

    if (shader_supported_pix_formats.find(ffmpeg_pixel_format) ==
        shader_supported_pix_formats.end()) {

        if (ffmpeg_pixel_format == -1) {
            throw media_corrupt_error("FFMPEG could not decode the image.");
        }

        if (!format_conversion_warning_issued) {
            format_conversion_warning_issued = true;
            spdlog::warn(
                "Pixel format for {} of {} not supported in GPU shader, using CPU to convert. "
                "Playback performance may be affected.",
                source_path,
                ffmpeg_pixel_format);
        }

        // Try to repack to a planar/16bit format the shader can unpack (keeps bit depth and
        // YUV code values), otherwise convert to 8 bit RGBA.
        AVPixelFormat dst_fmt = shader_friendly_pix_format((AVPixelFormat)ffmpeg_pixel_format);
        if (dst_fmt != AV_PIX_FMT_NONE) {
            sws_context_ = sws_getCachedContext(
                sws_context_,
                ffmpeg_frame_->width,
                ffmpeg_frame_->height,
                (AVPixelFormat)ffmpeg_pixel_format,
                ffmpeg_frame_->width,
                ffmpeg_frame_->height,
                dst_fmt,
                0,
                nullptr,
                nullptr,
                nullptr);
            if (!sws_context_)
                dst_fmt = AV_PIX_FMT_NONE;
        }
        if (dst_fmt == AV_PIX_FMT_NONE) {
            dst_fmt      = AV_PIX_FMT_RGBA;
            sws_context_ = sws_getCachedContext(
                sws_context_,
                ffmpeg_frame_->width,
                ffmpeg_frame_->height,
                (AVPixelFormat)ffmpeg_pixel_format,
                ffmpeg_frame_->width,
                ffmpeg_frame_->height,
                dst_fmt,
                0,
                nullptr,
                nullptr,
                nullptr);

            // Here sws is doing the YUV to RGB conversion itself, rather than just
            // repacking for our own shader to convert. Left to itself it assumes
            // BT.601 (SWS_CS_DEFAULT) whatever the stream actually says, which gives
            // visibly wrong colour for BT.709 and BT.2020 media, so tell it what the
            // stream really is.
            if (sws_context_) {
                int *inv_table = nullptr, *table = nullptr;
                int src_range = 0, dst_range = 0, brightness = 0, contrast = 0, saturation = 0;

                if (sws_getColorspaceDetails(
                        sws_context_,
                        &inv_table,
                        &src_range,
                        &table,
                        &dst_range,
                        &brightness,
                        &contrast,
                        &saturation) >= 0) {

                    sws_setColorspaceDetails(
                        sws_context_,
                        sws_getCoefficients(
                            sws_colourspace_from_av(ffmpeg_frame_->colorspace)),
                        ffmpeg_frame_->color_range == AVCOL_RANGE_JPEG ? 1 : 0,
                        table,
                        1, // RGB output is always full range
                        brightness,
                        contrast,
                        saturation);
                }
            }
        }

        if (!sws_context_) {
            const char *fmt_name = av_get_pix_fmt_name((AVPixelFormat)ffmpeg_pixel_format);
            if (fmt_name) {
                throw std::runtime_error(
                    fmt::format(
                        "Unable to read image with pixel format {} to a playable image format.",
                        fmt_name));
            } else {
                throw std::runtime_error(
                    fmt::format(
                        "Unable to read image with pixel format ID {} to a playable image "
                        "format.",
                        ffmpeg_pixel_format));
            }
        }

        std::array<ptrdiff_t, 4> dst_linesizes_pd = {0, 0, 0, 0};
        std::array<size_t, 4> dst_planesizes      = {0, 0, 0, 0};
        std::array<size_t, 4> dst_offsets         = {0, 0, 0, 0};
        std::array<int, 4> dst_linesizes          = {0, 0, 0, 0};
        size_t dst_total                          = 0;

        if (av_image_fill_linesizes(dst_linesizes.data(), dst_fmt, ffmpeg_frame_->width) < 0)
            throw std::runtime_error("Failed to compute converted image line sizes.");
        for (int i = 0; i < 4; ++i) {
            dst_linesizes[i]    = FFALIGN(dst_linesizes[i], 32);
            dst_linesizes_pd[i] = dst_linesizes[i];
        }
        if (av_image_fill_plane_sizes(
                dst_planesizes.data(), dst_fmt, ffmpeg_frame_->height, dst_linesizes_pd.data()) <
            0)
            throw std::runtime_error("Failed to compute converted image plane sizes.");
        for (int i = 0; i < 4; ++i) {
            dst_offsets[i] = dst_total;
            dst_total += dst_planesizes[i];
        }

        image_buffer.reset(new ImageBuffer());
        auto buffer = (uint8_t *)image_buffer->allocate(dst_total + 4096);

        std::array<uint8_t *, 4> planes;
        for (int i = 0; i < 4; ++i)
            planes[i] = dst_planesizes[i] ? buffer + dst_offsets[i] : nullptr;

        sws_scale(
            sws_context_,
            ffmpeg_frame_->data,
            ffmpeg_frame_->linesize,
            0,
            ffmpeg_frame_->height,
            planes.data(),
            dst_linesizes.data());

        jsn["y_linesize"]           = dst_linesizes[0];
        jsn["u_linesize"]           = dst_linesizes[1];
        jsn["v_linesize"]           = dst_linesizes[2];
        jsn["a_linesize"]           = dst_linesizes[3];
        jsn["y_plane_bytes_offset"] = dst_offsets[0];
        jsn["u_plane_bytes_offset"] = dst_offsets[1];
        jsn["v_plane_bytes_offset"] = dst_offsets[2];
        jsn["a_plane_bytes_offset"] = dst_offsets[3];

        ffmpeg_pixel_format = dst_fmt;

    } else {

        std::array<ptrdiff_t, 4> linesizes;
        std::array<size_t, 4> planesizes;
        std::array<size_t, 4> offsets;
        size_t total_size = 0;

        // av_image_fill_plane_sizes wants pdtrdiff_t array, AVFrame gives int array.
        for (int i = 0; i < 4; i++)
            linesizes[i] = ffmpeg_frame_->linesize[i];

        int ret = av_image_fill_plane_sizes(
            planesizes.data(),
            (AVPixelFormat)ffmpeg_frame_->format,
            ffmpeg_frame_->height,
            linesizes.data());
        if (ret < 0) {
            spdlog::error("Error detecting decoded ffmpeg_frame_ plane sizes");
        }

        // Decoder supports custom allocators (AV_CODEC_CAP_DR1)
        if (using_own_frame_allocation && ffmpeg_frame_->buf[0] &&
            ffmpeg_frame_->buf[0]->data) {

            // Copy the shared ptr to our image buffer (see setup_video_buffer)
            image_buffer = *((ImageBufPtr *)ffmpeg_frame_->buf[0]->data);

            // Compute the offsets determined in setup_video_buffer using
            // avcodec_align_dimensions2().
            for (int i = 0; i < 4; ++i) {
                if (ffmpeg_frame_->data[i]) {
                    offsets[i] =
                        (size_t)ffmpeg_frame_->data[i] - (size_t)ffmpeg_frame_->data[0];
                }
            }

            // Decoder manages video memory, so we don't have guaranteed ownership
            // of it and we need to copy it to xstudio image buffer.
        } else {

            offsets[0] = 0;
            for (int i = 1; i < 4; i++)
                offsets[i] = offsets[i - 1] + planesizes[i - 1];
            for (int i = 0; i < 4; i++)
                total_size += planesizes[i];

            image_buffer.reset(new ImageBuffer());
            auto buffer = (uint8_t *)image_buffer->allocate(total_size);

            for (int i = 0; i < 4; ++i) {
                if (ffmpeg_frame_->data[i]) {
                    std::memcpy(buffer + offsets[i], ffmpeg_frame_->data[i], planesizes[i]);
                }
            }
        }

        jsn["y_linesize"]           = ffmpeg_frame_->linesize[0];
        jsn["u_linesize"]           = ffmpeg_frame_->linesize[1];
        jsn["v_linesize"]           = ffmpeg_frame_->linesize[2];
        jsn["a_linesize"]           = ffmpeg_frame_->linesize[3];
        jsn["y_plane_bytes_offset"] = offsets[0];
        jsn["u_plane_bytes_offset"] = offsets[1];
        jsn["v_plane_bytes_offset"] = offsets[2];
        jsn["a_plane_bytes_offset"] = offsets[3];
    }

    image_buffer->set_image_dimensions(Imath::V2i(ffmpeg_frame_->width, ffmpeg_frame_->height));

    // TODO: ColSci
    // Remove DNxHD Video range override
    // Shows created after March 2022 do not need this override
    // See http://stash/projects/RND/repos/showsetup_data/pull-requests/794/overview
    const bool is_dneg_mov   = utility::ends_with(format_context_->url, ".dneg.mov");
    AVColorRange color_range = ffmpeg_frame_->color_range;
    if (is_dneg_mov && avc_stream_->codecpar->codec_id == AV_CODEC_ID_DNXHD) {
        color_range = AVCOL_RANGE_MPEG;
    }

    set_shader_pix_format_info(
        jsn,
        avc_stream_->codecpar->codec_id,
        (AVPixelFormat)ffmpeg_pixel_format,
        color_range,
        ffmpeg_frame_->colorspace);

    image_buffer->set_shader_params(jsn);
    image_buffer->set_shader(
        jsn.value("pix_fmt", 0) != 0 ? ffmpeg_shader_rgb : ffmpeg_shader_yuv);

    image_buffer->set_display_timestamp_seconds(
        double(ffmpeg_frame_->pts) * double(avc_stream_->time_base.num) /
        double(avc_stream_->time_base.den));

    // determine if image has alpha - if planar, look for 'a_linesize' != 0.
    // Otherwise check for interleaved RGB pix formats that have an alpha
    int pix_fmt_code    = jsn.value("pix_fmt", 0);
    int alpha_line_size = jsn.value("a_linesize", 0);

    if (pix_fmt_code == 8 || pix_fmt_code == 1 || pix_fmt_code == 2) {
        image_buffer->set_has_alpha(false);
    } else if (pix_fmt_code == 9 || (pix_fmt_code > 2 && pix_fmt_code < 7)) {
        image_buffer->set_has_alpha(true);
    } else {
        // pix_fmt == 7 (RGB(A) planar) or pix_fmt == 0 (i.e. YUV(A))
        image_buffer->set_has_alpha(alpha_line_size != 0);
    }

    image_buffer->set_decoder_frame_number(current_frame());

    return image_buffer;
}

std::shared_ptr<thumbnail::ThumbnailBuffer>
FFMpegStream::convert_av_frame_to_thumbnail(const size_t size_hint) {

    // to make the thumbnail image we use sws api to rescale the image into an unsigned 16 bit
    // int RGB buffer, which we convert to floating point. xstudio then uses the colour pipeline
    // to process the image into a display space as appropriate

    if (!ffmpeg_frame_->height || !ffmpeg_frame_->width)
        return std::shared_ptr<thumbnail::ThumbnailBuffer>();

    int ffmpeg_pixel_format = codec_context_->pix_fmt;

    // this hack stops sws emitting errors about deprecated pixel format
    if (ffmpeg_pixel_format == AV_PIX_FMT_YUVJ420P) {
        ffmpeg_pixel_format = AV_PIX_FMT_YUV420P;
    } else if (ffmpeg_pixel_format == AV_PIX_FMT_YUVJ422P) {
        ffmpeg_pixel_format = AV_PIX_FMT_YUV422P;
    } else if (ffmpeg_pixel_format == AV_PIX_FMT_YUVJ444P) {
        ffmpeg_pixel_format = AV_PIX_FMT_YUV444P;
    }

    int thumb_width  = ffmpeg_frame_->width > ffmpeg_frame_->height
                           ? size_hint
                           : (size_hint * ffmpeg_frame_->width) / ffmpeg_frame_->height;
    int thumb_height = ffmpeg_frame_->height > ffmpeg_frame_->width
                           ? size_hint
                           : (size_hint * ffmpeg_frame_->height) / ffmpeg_frame_->width;

    auto thumb = std::make_shared<thumbnail::ThumbnailBuffer>(
        thumb_width, thumb_height, thumbnail::TF_RGBF96);

    std::vector<uint8_t> t_data(thumb_width * thumb_height * 3 * 2);

    auto d      = reinterpret_cast<uint8_t *>(t_data.data());
    auto buffer = static_cast<uint8_t *const *>(&d);

    sws_context_ = sws_getCachedContext(
        sws_context_,
        ffmpeg_frame_->width,
        ffmpeg_frame_->height,
        (AVPixelFormat)ffmpeg_pixel_format,
        thumb_width,
        thumb_height,
        AV_PIX_FMT_RGB48, // 16 bits per channel
        0,
        nullptr,
        nullptr,
        nullptr);

    if (!sws_context_) {
        return std::shared_ptr<thumbnail::ThumbnailBuffer>();
    }

    const std::array<int, 1> out_linesize({3 * 2 * thumb_width});

    sws_scale(
        sws_context_,
        ffmpeg_frame_->data,
        ffmpeg_frame_->linesize,
        0,
        ffmpeg_frame_->height,
        buffer,
        out_linesize.data());

    // now convert from 16 bit to float:
    auto s = reinterpret_cast<uint16_t *>(t_data.data());
    auto f = reinterpret_cast<float *>(thumb->data().data());

    const size_t nv = thumb_width * thumb_height * 3;
    for (size_t i = 0; i < nv; i++) {
        *(f++) = float(*(s++)) / 65535.0f;
    }

    return thumb;
}

AudioBufPtr FFMpegStream::get_ffmpeg_frame_as_xstudio_audio() {

    AudioBufPtr audio_buffer(new AudioBuffer());
    audio_buffer->allocate(
        ffmpeg_frame_->sample_rate, // sample rate
        2,                          // num channels
        0,                          // num samples ... don't know yet
        audio::SampleFormat::INT16  // format
    );

    // N.B. We aren't supporting 'planar' audio data in xstudio (yet) - if a source codec_
    // supplies planar audio ffmpeg will convert to interleaved which is what soundcards want
    switch (audio_buffer->sample_format()) {
    case audio::SampleFormat::UINT8:
        target_sample_format_ = AV_SAMPLE_FMT_U8;
        break;
    case audio::SampleFormat::INT16:
        target_sample_format_ = AV_SAMPLE_FMT_S16;
        break;
    case audio::SampleFormat::SFINT32:
        target_sample_format_ = AV_SAMPLE_FMT_S32;
        break;
    case audio::SampleFormat::FLOAT32:
        target_sample_format_ = AV_SAMPLE_FMT_FLT;
        break;
    case audio::SampleFormat::DOUBLE64:
        target_sample_format_ = AV_SAMPLE_FMT_DBL;
        break;
    case audio::SampleFormat::INT64:
        target_sample_format_ = AV_SAMPLE_FMT_S64;
        break;
    default:
        throw media_corrupt_error("Audio buffer format is not set.");
    }

    target_audio_channels_ = audio_buffer->num_channels();

    // the call below only ensures that we have 2 channels, interleaved.
    // No sample rate change is applied here anymore. The reason is that
    // sws_convert resampling is intended for resampling *streamed* audio -
    // its black-box nature means I can't predict the exact PTS for a given
    // resampled buffer that it returns without starting at ffmpeg_frame_ zero and
    // decoding and resampling the entire stream from start to finsih. This does
    // not fit the efficient 'random access' decoding that xSTUDIO does.
    // I need the EXACT PTS so that I can glue the ffmpeg buffers together
    // into buffers that exactly match video frames correctly before they hit
    // the xSTUDIO audio cache. Instead, audio resampling is done through the
    // AudioBufPtr class.
    resample_audio(ffmpeg_frame_, audio_buffer, -1, ffmpeg_frame_->sample_rate);

    if (avc_stream_->time_base.den >= ffmpeg_frame_->sample_rate) {

        // if the numerator of the timebase is greater than the sample rate, then
        // the frame pts should be accurate to withing one sample. This means
        // that we can rely on the pts to exactly tell us where this frame of
        // audio lies relative to the start of the audio stream
        audio_buffer->set_display_timestamp_flicks(
            (timebase::k_flicks_one_second * ffmpeg_frame_->pts * avc_stream_->time_base.num) /
            avc_stream_->time_base.den);

    } else {
        // uh-oh ... timebase is NOT accurate enough for us to know exactly the timestamp
        // for this audio frame. Seem like orbis can do this - the timebase gives
        // us millisecond accuracy but sample rate is 48kHz.
        if (current_audio_sample_ == -1) {

            // current_audio_sample_ is -1 if we've done a seek or otherwise
            // this is the first frame decoded

            // best guess for the position of the first sample of this frame
            // within the overall stream
            current_audio_sample_ =
                (ffmpeg_frame_->pts * ffmpeg_frame_->sample_rate * avc_stream_->time_base.num) /
                avc_stream_->time_base.den;

            // subsequent decoded frames will at least have accurate timestamp
            // vs. this frame because we increment current_audio_sample_ by the
            // number of samples in the frame.
            // This should be good enough to assemble and re-sample the audio
            // in ffmpeg_decoder.cpp where ffmpeg audio frames are lined up to
            // a virtual video frame rate and re-sampled to match the soundcard
            // sample rate.
        }

        audio_buffer->set_display_timestamp_flicks(
            (timebase::k_flicks_one_second * current_audio_sample_) /
            ffmpeg_frame_->sample_rate);

        current_audio_sample_ += ffmpeg_frame_->nb_samples;
    }

    return audio_buffer;
}

FFMpegStream::FFMpegStream(
    AVFormatContext *fmt_ctx, AVStream *stream, int index, int thread_count, std::string path)
    : FFMpegStreamInterface(fmt_ctx, stream, index, std::move(path)),
      format_context_(fmt_ctx),
      avc_stream_(stream) {
    codec_type_   = avc_stream_->codecpar->codec_type;
    ffmpeg_frame_ = av_frame_alloc();
    if (codec_type_ == AVMEDIA_TYPE_VIDEO)
        stream_type_ = VIDEO_STREAM;

    codec_        = avcodec_find_decoder(avc_stream_->codecpar->codec_id);
#ifdef __APPLE__
    if (codec_type_ == AVMEDIA_TYPE_AUDIO &&
        avc_stream_->codecpar->codec_id == AV_CODEC_ID_AAC) {
        if (const AVCodec *aac_at = avcodec_find_decoder_by_name("aac_at"))
            codec_ = aac_at;
    }
#endif

    codec_context_ = avcodec_alloc_context3(codec_);

    bool is_mjpeg = false;

    if (codec_type_ == AVMEDIA_TYPE_DATA) {

        AVC_CHECK_THROW(
            avcodec_parameters_to_context(codec_context_, avc_stream_->codecpar),
            "avcodec_parameters_to_context");

        if (avc_stream_->codecpar->codec_tag == MKTAG('t', 'm', 'c', 'd')) {
            stream_type_            = TIMECODE_STREAM;
            is_drop_frame_timecode_ = false;

#if LIBAVFORMAT_VERSION_MAJOR > 59
            // TODO: Work out how to get timecode drop ffmpeg_frame_ out of avcodec!!
            // for current version of ffmpeg. Nothing in ffmpeg 'documentation'
            // as far as I can tell.
#else
            if (codec_context_->flags2 & AV_CODEC_FLAG2_DROP_FRAME_TIMECODE) {
                is_drop_frame_timecode_ = true;
            } else {
                is_drop_frame_timecode_ = false;
            }
#endif
        }

    } else if (codec_type_ == AVMEDIA_TYPE_VIDEO && codec_) {

        stream_type_ = VIDEO_STREAM;

        if (codec_->capabilities & AV_CODEC_CAP_SLICE_THREADS) {
            codec_context_->thread_count = thread_count;
            codec_context_->thread_type  = FF_THREAD_SLICE;
        }
        if (codec_->capabilities & AV_CODEC_CAP_FRAME_THREADS) {
            codec_context_->thread_count = thread_count;
            codec_context_->thread_type |= FF_THREAD_FRAME;
        }

        /** initialize the stream parameters with demuxer information */
        AVC_CHECK_THROW(
            avcodec_parameters_to_context(codec_context_, avc_stream_->codecpar),
            "avcodec_parameters_to_context");
        AVC_CHECK_THROW(avcodec_open2(codec_context_, codec_, nullptr), "avcodec_open2");

        ffmpeg_frame_->width  = avc_stream_->codecpar->width;
        ffmpeg_frame_->height = avc_stream_->codecpar->height;
        ffmpeg_frame_->format = codec_context_->pix_fmt;

        // Note - gif decoder has AV_CODEC_CAP_DR1 flag, but it doesn't appear to work, i.e.
        // if xstudio takes over ffmpeg_frame_ buffer mem allocation decoding doesn't work
        // correctly and we get repeated frames in the stream decode
        if (strcmp(codec_->name, "gif") && (codec_->capabilities & AV_CODEC_CAP_DR1)) {

            // See Note 1 below
            // codec_ allows us to allocated AVFrame buffers
            codec_context_->get_buffer2 = setup_video_buffer;
            using_own_frame_allocation  = true;
            if (!strcmp(codec_->name, "mjpeg")) {
                is_mjpeg = true;
            }
        }
        codec_context_->opaque = this;

    } else if (codec_type_ == AVMEDIA_TYPE_AUDIO && codec_) {
        stream_type_ = AUDIO_STREAM;

        /** initialize the stream parameters with demuxer information */
        AVC_CHECK_THROW(
            avcodec_parameters_to_context(codec_context_, avc_stream_->codecpar),
            "avcodec_parameters_to_context");
        AVC_CHECK_THROW(avcodec_open2(codec_context_, codec_, nullptr), "avcodec_open2");
    } else {
        throw std::runtime_error("No decoder found.");
    }

    if ((avc_stream_->disposition & AV_DISPOSITION_ATTACHED_PIC) ==
        AV_DISPOSITION_ATTACHED_PIC) {

        // for attached pic stream, we override ffmpeg_frame_ rate to 24pfs
        frame_rate_      = xstudio::utility::FrameRate(timebase::k_flicks_24fps);
        is_attached_pic_ = true;
        decode_attached_pic();

    } else {

        // Set the fps if it has been set correctly in the stream

        // Note that neither r_frame_rate or avg_frame_rate seem to be completely reliable! And
        // the best one to use also seems codec dependent. We've seen 48fps mjpeg encodings
        // where r_frame_rate is correct and avg_frame_rate is not. We've seen other encodings
        // where the reverse is true. Hence the ordering below:

        if (is_mjpeg && avc_stream_->r_frame_rate.num != 0 &&
            avc_stream_->r_frame_rate.den != 0) {
            fps_num_    = avc_stream_->r_frame_rate.num;
            fps_den_    = avc_stream_->r_frame_rate.den;
            frame_rate_ = xstudio::utility::FrameRate(
                static_cast<double>(fps_den_) / static_cast<double>(fps_num_));
        } else if (
            avc_stream_->avg_frame_rate.num != 0 && avc_stream_->avg_frame_rate.den != 0) {
            fps_num_    = avc_stream_->avg_frame_rate.num;
            fps_den_    = avc_stream_->avg_frame_rate.den;
            frame_rate_ = xstudio::utility::FrameRate(
                static_cast<double>(fps_den_) / static_cast<double>(fps_num_));
        } else if (avc_stream_->r_frame_rate.num != 0 && avc_stream_->r_frame_rate.den != 0) {
            fps_num_    = avc_stream_->r_frame_rate.num;
            fps_den_    = avc_stream_->r_frame_rate.den;
            frame_rate_ = xstudio::utility::FrameRate(
                static_cast<double>(fps_den_) / static_cast<double>(fps_num_));
        } else {
            fps_num_    = 0;
            fps_den_    = 0;
            frame_rate_ = xstudio::utility::FrameRate(timebase::k_flicks_24fps);
        }
    }
}

FFMpegStreamInterface::FFMpegStreamInterface(
    AVFormatContext *fmt_ctx, AVStream *stream, int index, std::string path)
    : stream_index_(index), stream_data_{}, source_path(std::move(path)) {
    stream_data_.resolution         = {stream->codecpar->width, stream->codecpar->height};
    stream_data_.codec_id           = stream->codecpar->codec_id;
    stream_data_.time_base          = stream->time_base;
    stream_data_.duration           = stream->duration;
    stream_data_.format_duration    = fmt_ctx->duration;
    stream_data_.frame_count        = stream->nb_frames;
    stream_data_.average_frame_rate = stream->avg_frame_rate;
    stream_data_.tags               = stream->metadata;
    stream_data_.dneg_mov           = utility::ends_with(fmt_ctx->url, ".dneg.mov");
    const auto sar                  = av_guess_sample_aspect_ratio(fmt_ctx, stream, nullptr);
    stream_data_.pixel_aspect = sar.num && sar.den ? float(sar.num) / float(sar.den) : 1.0f;

    if (stream->avg_frame_rate.num && stream->avg_frame_rate.den) {
        fps_num_ = stream->avg_frame_rate.num;
        fps_den_ = stream->avg_frame_rate.den;
    } else if (stream->r_frame_rate.num && stream->r_frame_rate.den) {
        fps_num_ = stream->r_frame_rate.num;
        fps_den_ = stream->r_frame_rate.den;
    }
    frame_rate_ = fps_num_ && fps_den_ ? utility::FrameRate(double(fps_den_) / double(fps_num_))
                                       : utility::FrameRate(timebase::k_flicks_24fps);
}

FFMpegStream::~FFMpegStream() {

    if (audio_resampler_ctx_)
        swr_free(&audio_resampler_ctx_);
    if (ffmpeg_frame_) {
        av_frame_unref(ffmpeg_frame_);
        av_frame_free(&ffmpeg_frame_);
    }
    if (codec_context_) {
        avcodec_free_context(&codec_context_);
    }
    if (sws_context_)
        sws_freeContext(sws_context_);
}

void FFMpegStreamInterface::set_virtual_frame_rate(const utility::FrameRate &vfr) {
    frame_rate_ = vfr;
}

int64_t FFMpegStream::current_frame() {

    // no ffmpeg_frame_!
    if (nothing_decoded_yet_)
        return -1;

    if (current_frame_ != CURRENT_FRAME_UNKNOWN)
        return current_frame_;

    current_frame_ = frame_for_timestamp(ffmpeg_frame_->best_effort_timestamp);

    return current_frame_;
}

int64_t FFMpegStreamInterface::frame_to_pts(int ffmpeg_frame_) const {

    return seconds_to_pts(double(ffmpeg_frame_) * frame_rate().to_seconds());
}

size_t FFMpegStream::resample_audio(
    AVFrame *ffmpeg_frame_,
    AudioBufPtr &audio_buffer,
    int offset_into_output_buffer,
    int target_sample_rate) {

    // N.B. this method is based loosely on the audio resampling in ffplay.c in ffmpeg source
#if LIBAVFORMAT_VERSION_MAJOR > 59

    const int wanted_nb_samples =
        ffmpeg_frame_->nb_samples * target_sample_rate / ffmpeg_frame_->sample_rate;

    if (!audio_resampler_ctx_ || ffmpeg_frame_->format != src_audio_fmt_ ||
        ffmpeg_frame_->sample_rate != src_audio_sample_rate_ ||
        ffmpeg_frame_->ch_layout.nb_channels != src_audio_chans_) {

        swr_free(&audio_resampler_ctx_);
        audio_resampler_ctx_ = nullptr;

        auto dest_layout = AVChannelLayout(AV_CHANNEL_LAYOUT_STEREO);

        std::ignore = swr_alloc_set_opts2(
            &audio_resampler_ctx_,                 // we're allocating a new context
            &dest_layout,                          // out_ch_layout
            target_sample_format_,                 // out_sample_fmt
            target_sample_rate,                    // out_sample_rate
            &(ffmpeg_frame_->ch_layout),           // in_ch_layout
            (AVSampleFormat)ffmpeg_frame_->format, // in_sample_fmt
            ffmpeg_frame_->sample_rate,            // in_sample_rate
            0,                                     // log_offset
            nullptr);                              // log_ctx

        if (!audio_resampler_ctx_ || swr_init(audio_resampler_ctx_) < 0) {
            std::array<char, 4096> errbuf;

            // naughty naughty.. don't use sprintf when you can't guarantee len..
            // this is open to overflow..
            // this is safe..
            snprintf(
                errbuf.data(),
                errbuf.size(),
                "Cannot create sample rate converter for conversion of %d"
                " Hz %s %d channels to %d Hz %s %d channels!\n",
                ffmpeg_frame_->sample_rate,
                av_get_sample_fmt_name((AVSampleFormat)ffmpeg_frame_->format),
                ffmpeg_frame_->ch_layout.nb_channels,
                target_sample_rate,
                av_get_sample_fmt_name(target_sample_format_),
                target_audio_channels_);
            throw media_corrupt_error(errbuf.data());
        }

        src_audio_fmt_         = (AVSampleFormat)ffmpeg_frame_->format;
        src_audio_sample_rate_ = ffmpeg_frame_->sample_rate;
        src_audio_chans_       = ffmpeg_frame_->ch_layout.nb_channels;
    }
#else

    const int64_t target_channel_layout = av_get_default_channel_layout(2);

    av_samples_get_buffer_size(
        nullptr,
        ffmpeg_frame_->channels,
        ffmpeg_frame_->nb_samples,
        (AVSampleFormat)ffmpeg_frame_->format,
        1);

    const int64_t dec_channel_layout =
        (ffmpeg_frame_->channel_layout &&
         ffmpeg_frame_->channels ==
             av_get_channel_layout_nb_channels(ffmpeg_frame_->channel_layout))
            ? ffmpeg_frame_->channel_layout
            : av_get_default_channel_layout(ffmpeg_frame_->channels);

    const int wanted_nb_samples =
        ffmpeg_frame_->nb_samples * target_sample_rate / ffmpeg_frame_->sample_rate;


    if (!audio_resampler_ctx_ || ffmpeg_frame_->format != src_audio_fmt_ ||
        ffmpeg_frame_->sample_rate != src_audio_sample_rate_ ||
        dec_channel_layout != src_audio_channel_layout_) {

        swr_free(&audio_resampler_ctx_);
        audio_resampler_ctx_ = swr_alloc_set_opts(
            nullptr,
            target_channel_layout,
            target_sample_format_,
            target_sample_rate,
            dec_channel_layout,
            (AVSampleFormat)ffmpeg_frame_->format,
            ffmpeg_frame_->sample_rate,
            0,
            nullptr);

        if (!audio_resampler_ctx_ || swr_init(audio_resampler_ctx_) < 0) {
            std::array<char, 4096> errbuf;

            // naughty naughty.. don't use sprintf when you can't guarantee len..
            // this is open to overflow..
            // this is safe..
            snprintf(
                errbuf.data(),
                errbuf.size(),
                "Cannot create sample rate converter for conversion of %d"
                " Hz %s %d channels to %d Hz %s %d channels!\n",
                ffmpeg_frame_->sample_rate,
                av_get_sample_fmt_name((AVSampleFormat)ffmpeg_frame_->format),
                ffmpeg_frame_->channels,
                target_sample_rate,
                av_get_sample_fmt_name(target_sample_format_),
                target_audio_channels_);
            throw media_corrupt_error(errbuf.data());
        }

        src_audio_fmt_            = (AVSampleFormat)ffmpeg_frame_->format;
        src_audio_sample_rate_    = ffmpeg_frame_->sample_rate;
        src_audio_channel_layout_ = dec_channel_layout;
    }

#endif

    const auto in       = (const uint8_t **)ffmpeg_frame_->extended_data;
    int out_count       = wanted_nb_samples + 256;
    int target_out_size = av_samples_get_buffer_size(
        nullptr, target_audio_channels_, out_count, target_sample_format_, 0);

    if (target_out_size < 0) {
        throw media_corrupt_error("av_samples_get_buffer_size() failed.");
    }

    uint8_t *out;
    if (offset_into_output_buffer == -1) {
        // automatically extend the buffer the exact required amount
        // size_t sz = audio_buffer->size();
        // The multiplication by 2 * 2 seems to be an assumption based on specific audio data
        // properties. Here's a possible explanation:
        //
        // 2 Channels: The first 2 likely represents the fact that there are 2 channels. This
        // makes sense given that you've defined the target channel layout to be stereo
        // (av_get_default_channel_layout(2)). So, for each sample, there's data for both the
        // left and right channels.
        //
        // 2 Bytes per Sample (16-bit audio): The second 2 presumably represents 2 bytes per
        // sample, which corresponds to 16-bit audio samples. This is a common format for audio,
        // especially in CD-quality audio.
        //
        // By multiplying the number of samples by 2 * 2, is calculating the
        // offset in bytes to where the new data should be written in the buffer.
        //
        // However, this calculation has a couple of assumptions:
        //
        // - The audio always has 2 channels.
        // - The audio samples are always 16 bits.
        //
        // If either of these assumptions is violated (for example, if the audio is mono or if
        // the bit depth is different), then the calculation would be incorrect.
        //
        // It would be safer and clearer to derive these values from variables or constants that
        // explicitly state their purpose (like NUM_CHANNELS and BYTES_PER_SAMPLE), rather than
        // hardcoding them as 2 and 2. Alternatively, adding a comment to explain this
        // arithmetic can also help future maintainers understand the intent.
        audio_buffer->extend_size(target_out_size);
        out = (uint8_t *)(audio_buffer->buffer() + audio_buffer->num_samples() * 2 * 2);

    } else {

        if (size_t(target_out_size + offset_into_output_buffer) > audio_buffer->size()) {
            throw media_corrupt_error("Buffer too small for audio resampling.");
        }

        out = (uint8_t *)(audio_buffer->buffer() + offset_into_output_buffer);
    }

    int converted_n_samps =
        swr_convert(audio_resampler_ctx_, &out, out_count, in, ffmpeg_frame_->nb_samples);

    if (offset_into_output_buffer == -1) {
        audio_buffer->set_num_samples(audio_buffer->num_samples() + converted_n_samps);
    }

    if (converted_n_samps < 0) {
        throw media_corrupt_error("swr_convert() failed");
    }

    return converted_n_samps * target_audio_channels_ *
           av_get_bytes_per_sample(target_sample_format_);
}

int64_t FFMpegStream::receive_frame() {

    // for single ffmpeg_frame_ video source, check if the ffmpeg_frame_ has already been
    // decoded
    if (duration_frames() == 1 && !nothing_decoded_yet_) {
        return AVERROR_EOF;
    }

    av_frame_unref(ffmpeg_frame_);

    int rt = avcodec_receive_frame(codec_context_, ffmpeg_frame_);

    // std::cerr << source_path << " WAS " << ffmpeg_frame_->pts << "\n";

    // we have decoded a ffmpeg_frame_, increment the ffmpeg_frame_ counter
    // if our ffmpeg_frame_ counter is set.
    if (!rt && current_frame_ != CURRENT_FRAME_UNKNOWN)
        current_frame_++;

    if (rt != AVERROR(EAGAIN) && rt != AVERROR_EOF) {
        AVC_CHECK_THROW(rt, "avcodec_receive_frame");
    }

    if (!rt && nothing_decoded_yet_)
        nothing_decoded_yet_ = false;

    // no error, but might need more packet data to receive aother ffmpeg_frame_ or we've
    // hit the end of the file

    return rt;
}

void FFMpegStream::send_flush_packet() { avcodec_send_packet(codec_context_, nullptr); }

int FFMpegStream::send_packet(AVPacket *avc_packet_) {
    int rt = avcodec_send_packet(codec_context_, avc_packet_);
    av_packet_unref(avc_packet_);
    return rt;
}

void FFMpegStream::flush_buffers() { avcodec_flush_buffers(codec_context_); }

double FFMpegStreamInterface::duration_seconds() const {
    if (stream_data_.time_base.num &&
        stream_data_.duration != std::numeric_limits<int64_t>::lowest())
        return double(stream_data_.duration * stream_data_.time_base.num) /
               double(stream_data_.time_base.den);
    if (stream_data_.format_duration > 0 &&
        stream_data_.duration == std::numeric_limits<int64_t>::lowest())
        return double(stream_data_.format_duration) * 0.000001;
    if (stream_data_.frame_count > 0 && stream_data_.average_frame_rate.num)
        return double(stream_data_.frame_count * stream_data_.average_frame_rate.den) /
               double(stream_data_.average_frame_rate.num);
    if (stream_data_.time_base.num)
        return double(stream_data_.time_base.num) / double(stream_data_.time_base.den);
    return frame_rate().to_seconds();
}

int FFMpegStreamInterface::duration_frames() const {
    if (stream_type() == VIDEO_STREAM && !fps_den_)
        return 1;
    return int(round(duration_seconds() / frame_rate().to_seconds()));
}

int64_t FFMpegStreamInterface::seconds_to_pts(const double seconds) const {
    return stream_data_.time_base.num ? int64_t(
                                            seconds * double(stream_data_.time_base.den) /
                                            double(stream_data_.time_base.num))
                                      : 0;
}

double FFMpegStreamInterface::pts_to_seconds(const int64_t pts) const {
    return stream_data_.time_base.den
               ? double(pts) * double(stream_data_.time_base.num) /
                     double(stream_data_.time_base.den)
               : 0.0;
}

int64_t FFMpegStreamInterface::frame_for_timestamp(const int64_t timestamp) const {
    if (fps_num_) {
        return int(round(
            double(timestamp * stream_data_.time_base.num * fps_num_) /
            double(stream_data_.time_base.den * fps_den_)));
    }
    return timestamp * stream_data_.time_base.num / stream_data_.time_base.den;
}


void FFMpegStream::decode_attached_pic() {

    std::ignore = send_packet(&(avc_stream_->attached_pic));
    av_frame_unref(ffmpeg_frame_);
    int rt = avcodec_receive_frame(codec_context_, ffmpeg_frame_);
    if (rt == 0) {
        attached_pic_ = get_ffmpeg_frame_as_xstudio_image();
    } else {
        try {
            AVC_CHECK_THROW(rt, "avcodec_receive_frame");
        } catch (std::exception &e) {
            spdlog::warn("{} {}", __PRETTY_FUNCTION__, e.what());
        }
    }
}
