// SPDX-License-Identifier: Apache-2.0
#include <filesystem>

#include <iostream>
#include <map>
#include <mutex>
#include <regex>

#ifndef _WIN32
#include <sys/time.h>
#endif

#include "xstudio/global_store/global_store.hpp"
#include "xstudio/media/media.hpp"
#include "xstudio/media_reader/media_reader.hpp"
#include "xstudio/utility/helpers.hpp"
#include "xstudio/ui/opengl/shader_program_base.hpp"

#include "ffmpeg.hpp"
#include "ffmpeg_decoder.hpp"

namespace fs = std::filesystem;


using namespace xstudio;
using namespace xstudio::global_store;
using namespace xstudio::media_reader::ffmpeg;
using namespace xstudio::media_reader;
using namespace xstudio::utility;

namespace {

static Uuid blankshader_uuid{"d6c8722b-dc2a-42f9-981d-a2485c6ceea1"};

static std::string blankshader{R"(
#version 330 core
uniform int blank_width;
uniform int dummy;

// forward declaration
uvec4 get_image_data_4bytes(int byte_address);

vec4 fetch_rgba_pixel(ivec2 image_coord)
{
    int bytes_per_pixel = 4;
    int pixel_bytes_offset_in_texture_memory = (image_coord.x + image_coord.y*blank_width)*bytes_per_pixel;
    uvec4 c = get_image_data_4bytes(pixel_bytes_offset_in_texture_memory);
    return vec4(float(c.x)/255.0f,float(c.y)/255.0f,float(c.z)/255.0f,1.0f);
}
)"};

static ui::viewport::GPUShaderPtr
    blank_shader(new ui::opengl::OpenGLShader(blankshader_uuid, blankshader));

ImageBufPtr make_blank_image() {

    ImageBufPtr buf;
    int width             = 192;
    int height            = 108;
    size_t size           = width * height;
    int bytes_per_channel = 1;

    // we are totally free to choose the pixel layout, but we need to unpack
    // in the shader. RGBA 4 bytes matches underlying texture format, so most
    // simple option.
    int bytes_per_pixel = 4 * bytes_per_channel;

    JsonStore jsn;
    jsn["blank_width"] = width;

    buf.reset(new ImageBuffer(blankshader_uuid, jsn));
    buf->allocate(size * bytes_per_pixel);
    buf->set_shader(blank_shader);
    buf->set_image_dimensions(Imath::V2i(width, height));

    std::array<uint8_t, 4> c = {48, 48, 48};
    size_t i                 = 0;
    auto b                   = (uint8_t *)buf->buffer();
    while (i < size) {
        if (((i / 16) & 1) == (i / (192 * 16) & 1)) {
            b[0] = c[0];
            b[1] = c[1];
            b[2] = c[2];
        } else {
            b[0] = 0;
            b[1] = 0;
            b[2] = 0;
        }
        b += 4; // buf is implicitly rgba
        ++i;
    }
    return buf;
}


static Uuid s_plugin_uuid("87557f93-55f8-4650-8905-4834f1f4b78d");
static Uuid ffmpeg_shader_uuid_yuv{"9854e7c0-2e32-4600-aedd-463b2a6de95a"};
static Uuid ffmpeg_shader_uuid_rgb{"20015805-0b83-426a-bf7e-f6549226bfef"};

static std::string the_shader_yuv = {R"(
#version 410 core
uniform ivec2 texture_dims;
uniform int frame_width_pixels;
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
		if (half_scale_uvx && ((image_coord.x & 1) == 1) && image_coord.x + 1 < frame_width_pixels) {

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
)"};

static std::string the_shader_rgb = {R"(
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
)"};

static ui::viewport::GPUShaderPtr
    ffmpeg_shader_yuv(new ui::opengl::OpenGLShader(ffmpeg_shader_uuid_yuv, the_shader_yuv));

static ui::viewport::GPUShaderPtr
    ffmpeg_shader_rgb(new ui::opengl::OpenGLShader(ffmpeg_shader_uuid_rgb, the_shader_rgb));

// See 'uri_convert' - I'm doing this because 'uri_to_posix_path' which is used
// in most places we need to go from uri to filsystem can't deal with uris like
// https://aswf.s3-accelerate.amazonaws.com/ALab_h264_MOVs/mk020_0220.mov. For
// FFMPEG reader, we might want to access media via https and other protocols
// so I have avoided using uri_to_posix_path
// std::string uri_decode(const std::string &eString) {
//     std::string ret;
//     char ch;
//     unsigned int i, j;
//     for (i = 0; i < eString.length(); i++) {
//         if (int(eString[i]) == 37) {
//             sscanf(eString.substr(i + 1, 2).c_str(), "%x", &j);
//             ch = static_cast<char>(j);
//             ret += ch;
//             i = i + 2;
//         } else {
//             ret += eString[i];
//         }
//     }
//     return (ret);
// }

std::string uri_convert(const caf::uri &uri) {

    const auto uri_string = to_string(uri);
    if (uri_string.find("http") == 0) {
        return utility::forward_remap_file_path(uri_string);
    }

    // Note, turning off non-file uri support for now
    return utility::uri_to_posix_path(uri);

    // This may be a kettle of fish.

    // uri like https://aswf.s3-accelerate.amazonaws.com/ALab_h264_MOVs/mk020_0220.mov
    // can be passed through.
    // uri like file://localhost/user_data/my_vid.mov needs the 'localhost' removed.
    /*auto path = to_string(uri);
    utility::replace_string_in_place(path, "file://localhost", "file:");
    return forward_remap_file_path(uri_decode(path));*/
}

} // namespace


extern "C" {
plugin_manager::PluginFactoryCollection *plugin_factory_collection_ptr() {
    return new plugin_manager::PluginFactoryCollection(
        std::vector<std::shared_ptr<plugin_manager::PluginFactory>>(
            {std::make_shared<MediaReaderPlugin<MediaReaderActor<FFMpegMediaReader>>>(
                s_plugin_uuid,
                "FFMPEG",
                "xStudio",
                "FFMPEG Media Reader",
                semver::version("1.0.0"))}));
}
}

FFMpegMediaReader::FFMpegMediaReader(const utility::JsonStore &prefs)
    : MediaReader("FFMPEG", prefs) {
    readers_per_source_ = 1;
    videotoolbox_mode_  = VideoToolboxMode::Prefer;
    update_preferences(prefs);
}

utility::Uuid FFMpegMediaReader::plugin_uuid() const { return s_plugin_uuid; }

void FFMpegMediaReader::update_preferences(const utility::JsonStore &prefs) {

    try {
        supported_ =
            preference_value<JsonStore>(prefs, "/plugin/media_reader/FFMPEG/supported");
    } catch (const std::exception &e) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, e.what());
    }

    try {
        const auto mode = videotoolbox_mode_from_string(
            preference_value<std::string>(prefs, "/plugin/media_reader/FFMPEG/videotoolbox"));
        if (mode != videotoolbox_mode_) {
            // Don't hand out a frame decoded under the previous mode, and decode
            // with the new one from the next request on.
            last_decoded_image_.reset();
            decoder.reset();
            thumbnail_decoder.reset();
        }
        videotoolbox_mode_ = mode;
    } catch (const std::exception &e) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, e.what());
    }

    try {

        readers_per_source_ =
            preference_value<int>(prefs, "/plugin/media_reader/FFMPEG/readers_per_source");

#ifdef _WIN32
        soundcard_sample_rate_ =
            preference_value<int>(prefs, "/core/audio/windows_audio_prefs/sample_rate");
#else
        soundcard_sample_rate_ =
            preference_value<int>(prefs, "/core/audio/pulse_audio_prefs/sample_rate");
#endif

        default_rate_ = utility::FrameRate(
            preference_value<std::string>(prefs, "/core/session/media_rate"));

    } catch (const std::exception &e) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, e.what());
    }
}

ImageBufPtr FFMpegMediaReader::image(const media::AVFrameID &mptr) {

    ImageBufPtr rt;

    if (mptr.stream_id() == "stream -1") {
        // dummy stream, return empty image
        ImageBufPtr blank = make_blank_image();
        if (mptr.error() != "") {
            blank->set_error(mptr.error());
        }
        return blank;
    }

    try {
        std::string path = uri_convert(mptr.uri());

        if (last_decoded_image_ && last_decoded_image_->media_key() == mptr.key()) {
            return last_decoded_image_;
        }

        if (!decoder || decoder->path() != path || decoder->stream_id() != mptr.stream_id() ||
            decoder->videotoolbox_mode() != videotoolbox_mode_) {
            decoder.reset(new FFMpegDecoder(
                path,
                soundcard_sample_rate_,
                default_rate_,
                mptr.stream_id(),
                videotoolbox_mode_));
        }

        decoder->decode_video_frame(mptr.frame(), rt);

        if (rt && !rt->shader_params().is_null()) {
            if (rt->shader_params().value("pix_fmt", 0) != 0) {
                rt->set_shader(ffmpeg_shader_rgb);
            } else {
                rt->set_shader(ffmpeg_shader_yuv);
            }
            last_decoded_image_ = rt;
        }

    } catch (const videotoolbox_unavailable_error &e) {
        // Always shown on the frame: the user needs to know why there's no picture
        // (e.g. the 'only' preference, or a build without FFmpeg's decoder).
        rt = make_blank_image();
        rt->set_error(e.what());
    } catch (std::exception &e) {
        rt = make_blank_image();
        if (mptr.error() != "") {
            rt->set_error(e.what());
        }
    }

    return rt;
}

AudioBufPtr FFMpegMediaReader::audio(const media::AVFrameID &mptr) {

    try {

        // Set the path for the media file. Currently, it's hard-coded to a specific file.
        // This may be updated later to use the URI from the AVFrameID object.
        std::string path = uri_convert(mptr.uri());

        // If the audio_decoder object doesn't exist or the path it's using differs
        // from the one we're interested in, then create a new audio_decoder.
        if (!audio_decoder || audio_decoder->path() != path) {
            audio_decoder.reset(new FFMpegDecoder(
                path, soundcard_sample_rate_, default_rate_, mptr.stream_id()));
        }

        AudioBufPtr rt;

        // Decode the audio frame using the decoder and get the resulting audio buffer.
        audio_decoder->decode_audio_frame(mptr.frame(), rt);


        // If decoding didn't produce an audio buffer (i.e., rt is null), then initialize
        // a new empty audio buffer.
        if (!rt) {
            rt.reset(new AudioBuffer());
        }

        if (audio_decoder->frame_rate() != mptr.rate()) {
            // The media rate has been overridden, meaning we need to stretch or
            // shrink the audio buffer to match
            rt->set_new_sample_rate(rt->sample_rate(), mptr.rate().to_flicks());
        }

        // Return the obtained/created audio buffer.
        return rt;

    } catch ([[maybe_unused]] std::exception &e) {
        // If an exception is encountered, rethrow it to be handled by the caller.
        throw;
    }

    // If everything else fails, return an empty shared pointer.
    return {};
}


xstudio::media::MediaDetail FFMpegMediaReader::detail(const caf::uri &uri) const {

    FFMpegDecoder t_decoder(
        uri_convert(uri), soundcard_sample_rate_, default_rate_, "", videotoolbox_mode_);
    // N.B. MediaDetail needs frame duration, so invert frame rate
    std::vector<media::StreamDetail> streams;

    bool have_video_stream = false;
    bool have_audio_stream = false;

    for (auto &p : t_decoder.streams()) {
        if (p.second->codec_type() == AVMEDIA_TYPE_VIDEO ||
            p.second->codec_type() == AVMEDIA_TYPE_AUDIO) {

            auto frameRate = t_decoder.frame_rate(p.first);

            have_audio_stream |= p.second->codec_type() == AVMEDIA_TYPE_AUDIO;
            have_video_stream |= p.second->codec_type() == AVMEDIA_TYPE_VIDEO;

            // If the stream has a duration of 1 then it is probably frame based.
            // FFMPEG assigns a default frame rate of 25fps to JPEGs, for example -
            // If this has happened, we want to ignore this and let xstudio apply
            // xSTUDIO's default frame rate preference instead.
            if ((t_decoder.duration_frames() == 1 &&
                 frameRate.to_flicks() == timebase::flicks(28224000))) {
                // setting a null frame rate will make xstudio use its own preference
                frameRate = utility::FrameRate();
            }

            streams.emplace_back(
                media::StreamDetail(
                    utility::FrameRateDuration(
                        static_cast<int>(t_decoder.duration_frames()), frameRate),
                    fmt::format("stream {}", p.first),
                    (p.second->codec_type() == AVMEDIA_TYPE_VIDEO ? media::MT_IMAGE
                                                                  : media::MT_AUDIO),
                    p.second->codec_type() == AVMEDIA_TYPE_VIDEO
                        ? "{0}@{1}/{2},{3}"
                        : "{0}@{1}/{2},{3},{4}", // for audio source, the media rate is made
                                                 // part of the cache key
                    p.second->resolution(),
                    p.second->pixel_aspect(),
                    p.first));
        }
    }


    // Leaving this here - dummy video streams was a bad idea because audio only
    // sources were showing up in the list of valid video sources.
    /*if (have_audio_stream && !have_video_stream) {
        // audio only source. We need a dummy video stream, because xstudio playheads
        // currently require an media::MT_IMAGE type media stream to be available for
        // a given source. The duration of the source is always inferred from the
        // active video track. This is easily done by adding a phoney video stream with
        // the same duration as the first audio stream:
        streams.emplace_back(media::StreamDetail(
            streams[0].duration_,
            "stream -1",
            media::MT_IMAGE,
            "{0}@{1}/{2},{3}",
            Imath::V2f(1920, 1080),
            1.0f,
            -1));
    }*/

    return xstudio::media::MediaDetail(name(), streams, t_decoder.first_frame_timecode());
}

std::vector<std::string> FFMpegMediaReader::supported_extensions() const {
    auto result = std::vector<std::string>();

    for (const auto &i : supported_.items()) {
        if (from_string(i.value()) != MRC_NO)
            result.push_back(i.key());
    }

    return result;
}


MRCertainty FFMpegMediaReader::supported(const caf::uri &uri, const std::array<uint8_t, 16> &) {
    // we ignore the signature..
    // we cover so MANY...
    // but we're pretty good at movs..
    auto result = MRC_NO;

    fs::path p(uri_to_posix_path(uri));

#ifdef _WIN32
    std::string ext = ltrim_char(to_upper_path(p.extension()), '.');
#else
    std::string ext = ltrim_char(to_upper(p.extension().string()), '.');
#endif

    try {
        auto value = supported_.value(ext, "");
        if (value.empty()) {
            result = from_string(supported_.value("", "MRC_NO"));
        } else
            result = from_string(value);
    } catch (const std::exception &err) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
    }

    return result;
}

std::shared_ptr<thumbnail::ThumbnailBuffer>
FFMpegMediaReader::thumbnail(const media::AVFrameID &mptr, const size_t thumb_size) {
    try {

        std::string path = uri_convert(mptr.uri());

        // DebugTimer d(path, mptr.frame());
        if (!thumbnail_decoder || thumbnail_decoder->path() != path) {
            thumbnail_decoder.reset(new FFMpegDecoder(
                path,
                soundcard_sample_rate_,
                default_rate_,
                mptr.stream_id(),
                videotoolbox_mode_));
        }

        std::shared_ptr<thumbnail::ThumbnailBuffer> rt =
            thumbnail_decoder->decode_thumbnail_frame(mptr.frame(), thumb_size);

        // for now immediately deleting the decoder to prevent memory hogging
        // when generating many thumbnails. This could make the scrubbable
        // thumbnail feature slower since we might get consecutive calls to
        // the same FFMpegMediaReader. Need better management in the
        // MediaReaderActor
        thumbnail_decoder.reset();
        return rt;

    } catch ([[maybe_unused]] std::exception &e) {
        throw;
    }
}

#define ALPHA_UNSET -1e6f

PixelInfo FFMpegMediaReader::ffmpeg_buffer_pixel_picker(
    const ImageBuffer &buf,
    const utility::JsonStore &pixel_unpack_uniforms,
    const Imath::V2i &pixel_location,
    const std::vector<Imath::V2i> &extra_pixel_locations) {

    // This function is close to being a C++ implementation of the the
    // glsl shader(s) at the top of this file. It allows xstudio to inspect
    // individual pixel values from the frame buffer.
    try {

        PixelInfo r(pixel_location);
        if (pixel_unpack_uniforms.is_null())
            return r;

        const int width  = buf.image_size_in_pixels().x;
        const int height = buf.image_size_in_pixels().y;

        if (pixel_location.x < 0 || pixel_location.x >= width || pixel_location.y < 0 ||
            pixel_location.y >= height) {
            return r;
        }

        const int pix_fmt              = pixel_unpack_uniforms.value("pix_fmt", 0);
        const int y_linesize           = pixel_unpack_uniforms.value("y_linesize", 0);
        const int u_linesize           = pixel_unpack_uniforms.value("u_linesize", 0);
        const int v_linesize           = pixel_unpack_uniforms.value("v_linesize", 0);
        const int a_linesize           = pixel_unpack_uniforms.value("a_linesize", 0);
        const int y_plane_bytes_offset = pixel_unpack_uniforms.value("y_plane_bytes_offset", 0);
        const int u_plane_bytes_offset = pixel_unpack_uniforms.value("u_plane_bytes_offset", 0);
        const int v_plane_bytes_offset = pixel_unpack_uniforms.value("v_plane_bytes_offset", 0);
        const int a_plane_bytes_offset = pixel_unpack_uniforms.value("a_plane_bytes_offset", 0);
        const int half_scale_uvy       = pixel_unpack_uniforms.value("half_scale_uvy", 0);
        const int half_scale_uvx       = pixel_unpack_uniforms.value("half_scale_uvx", 0);
        const int bits_per_channel     = pixel_unpack_uniforms.value("bits_per_channel", 0);
        const int frame_width_pixels   = pixel_unpack_uniforms.value("frame_width_pixels", 0);
        const Imath::M33f yuv_conv     = pixel_unpack_uniforms.value("yuv_conv", Imath::M33f());
        const Imath::V3i yuv_offsets =
            pixel_unpack_uniforms.value("yuv_offsets", Imath::V3i(0));
        const float norm_coeff       = pixel_unpack_uniforms.value("norm_coeff", 1.0f);

        auto get_image_data_4bytes = [&](const int address) -> std::array<uint8_t, 4> {
            if (address < 0 || address >= (int)buf.size())
                return std::array<uint8_t, 4>({0, 0, 0, 0});
            std::array<uint8_t, 4> r;
            memcpy(r.data(), buf.buffer() + address, 4 * sizeof(uint8_t));
            return r;
        };

        auto get_image_data_2bytes = [&](const int address) -> int {
            if (address < 0 || address >= (int)buf.size())
                return 0;
            int *r = (int *)(buf.buffer() + address);
            return *r & 65535;
        };

        auto get_image_data_1byte = [&](const int address) -> int {
            if (address < 0 || address >= (int)buf.size())
                return 0;
            int *r = (int *)(buf.buffer() + address);
            return *r & 255;
        };

        auto yuv_tex_lookup_10bit =
            [&](const Imath::V2i image_coord, int offset, int linestride) -> int {
            int address = offset + image_coord.x * 2 + image_coord.y * linestride;
            return get_image_data_2bytes(address);
        };

        auto yuv_tex_lookup_8bit =
            [&](const Imath::V2i image_coord, int offset, int linestride) -> int {
            int address = offset + image_coord.x + image_coord.y * linestride;
            return get_image_data_1byte(address);
        };

        auto fetch_rgba_pixel_from_rgb24 = [&](const Imath::V2i image_coord,
                                               bool bgr) -> Imath::V4f {
            auto bytes4 = get_image_data_4bytes(image_coord.x * 3 + image_coord.y * y_linesize);
            Imath::V4f rgb = bgr ? Imath::V4f(bytes4[2], bytes4[1], bytes4[0], 0.0f)
                                 : Imath::V4f(bytes4[0], bytes4[1], bytes4[2], 0.0f);
            r.add_code_value_info("R", (int)rgb.x);
            r.add_code_value_info("G", (int)rgb.y);
            r.add_code_value_info("B", (int)rgb.z);
            rgb *= norm_coeff;
            rgb.w = 1.0f;
            return rgb;
        };

        auto fetch_rgba_pixel_from_rgba32 = [&](const Imath::V2i image_coord) -> Imath::V4f {
            int address = image_coord.x * 4 + image_coord.y * y_linesize;
            auto bytes4 = get_image_data_4bytes(address);
            Imath::V4f rgba(0, 0, 0, 0);
            if (pix_fmt == 3) { // AV_PIX_FMT_ARGB
                rgba = Imath::V4f(bytes4[1], bytes4[2], bytes4[3], bytes4[0]);
            } else if (pix_fmt == 4) { // AV_PIX_FMT_RGBA
                rgba = Imath::V4f(bytes4[0], bytes4[1], bytes4[2], bytes4[3]);
            } else if (pix_fmt == 5) { // AV_PIX_FMT_ABGR
                rgba = Imath::V4f(bytes4[3], bytes4[2], bytes4[1], bytes4[0]);
            } else if (pix_fmt == 6) { // AV_PIX_FMT_BGRA
                rgba = Imath::V4f(bytes4[2], bytes4[1], bytes4[0], bytes4[3]);
            }

            r.add_code_value_info("R", (int)rgba.x);
            r.add_code_value_info("G", (int)rgba.y);
            r.add_code_value_info("B", (int)rgba.z);
            r.add_code_value_info("A", (int)rgba.w);

            return rgba * norm_coeff;
        };

        auto fetch_rgba_pixel_from_yuv = [&](const Imath::V2i image_coord) -> Imath::V4f {
            Imath::V3i yuv;
            float a = ALPHA_UNSET;
            // the alpha code value as stored, kept separately from the normalised
            // value that goes into the returned pixel
            int a_code = -1;

            Imath::V2i uv_coord = Imath::V2i(
                half_scale_uvx ? image_coord.x >> 1 : image_coord.x,
                half_scale_uvy ? image_coord.y >> 1 : image_coord.y);

            if (bits_per_channel == 10 || bits_per_channel == 12) {

                yuv = Imath::V3i(
                    yuv_tex_lookup_10bit(image_coord, y_plane_bytes_offset, y_linesize),
                    yuv_tex_lookup_10bit(uv_coord, u_plane_bytes_offset, u_linesize),
                    yuv_tex_lookup_10bit(uv_coord, v_plane_bytes_offset, v_linesize));

                // as the shader: average the co-sited samples either side of an odd column
                if (half_scale_uvx && (image_coord.x & 1) == 1 &&
                    image_coord.x + 1 < frame_width_pixels) {

                    uv_coord.x = uv_coord.x + 1;
                    Imath::V3i yuv2(
                        yuv.x,
                        yuv_tex_lookup_10bit(uv_coord, u_plane_bytes_offset, u_linesize),
                        yuv_tex_lookup_10bit(uv_coord, v_plane_bytes_offset, v_linesize));

                    yuv = (yuv + yuv2 + Imath::V3i(1)) / 2;
                }

                if (a_linesize != 0) {
                    a_code =
                        yuv_tex_lookup_10bit(image_coord, a_plane_bytes_offset, a_linesize);
                    a = float(a_code) * norm_coeff;
                }

            } else {

                yuv = Imath::V3i(
                    yuv_tex_lookup_8bit(image_coord, y_plane_bytes_offset, y_linesize),
                    yuv_tex_lookup_8bit(uv_coord, u_plane_bytes_offset, u_linesize),
                    yuv_tex_lookup_8bit(uv_coord, v_plane_bytes_offset, v_linesize));

                if (a_linesize != 0) {
                    a_code = yuv_tex_lookup_8bit(image_coord, a_plane_bytes_offset, a_linesize);
                    a      = float(a_code) * norm_coeff;
                }
            }

            // record the code values
            r.add_code_value_info("Y", yuv.x);
            r.add_code_value_info("Cb", yuv.y);
            r.add_code_value_info("Cr", yuv.z);
            if (a_code >= 0)
                r.add_code_value_info("A", a_code);

            yuv -= yuv_offsets;
            Imath::V3f yuvf(yuv.x, yuv.y, yuv.z);

            yuvf *= yuv_conv;
            yuvf *= norm_coeff;

            return Imath::V4f(yuvf.x, yuvf.y, yuvf.z, a); // divide by 1023.0
        };

        auto fetch_rgba_pixel_from_rgb_48 = [&](const Imath::V2i image_coord) -> Imath::V4f {
            // 2 bytes per channel, 3 channels per pix
            int address = image_coord.x * 6 + image_coord.y * y_linesize;
            Imath::V4f rgba;
            rgba.x = get_image_data_2bytes(address);
            rgba.y = get_image_data_2bytes(address + 2);
            rgba.z = get_image_data_2bytes(address + 4);

            // record the code values
            r.add_code_value_info("R", rgba.x);
            r.add_code_value_info("G", rgba.y);
            r.add_code_value_info("B", rgba.z);

            rgba *= norm_coeff;
            rgba.w = 1.0f;
            return rgba;
        };

        auto fetch_rgba_pixel_from_rgba_64 = [&](const Imath::V2i image_coord) -> Imath::V4f {
            // 2 bytes per channel, 4 channels per pix
            int address = image_coord.x * 8 + image_coord.y * y_linesize;
            Imath::V4f rgba;
            rgba.x = get_image_data_2bytes(address);
            rgba.y = get_image_data_2bytes(address + 2);
            rgba.z = get_image_data_2bytes(address + 4);
            rgba.w = get_image_data_2bytes(address + 6);

            // record the code values
            r.add_code_value_info("R", rgba.x);
            r.add_code_value_info("G", rgba.y);
            r.add_code_value_info("B", rgba.z);
            r.add_code_value_info("A", rgba.w);

            return rgba * norm_coeff;
        };


        auto fetch_rgba_pixel_from_gbr_planar =
            [&](const Imath::V2i image_coord) -> Imath::V4f {
            // 2 bytes per channel, 3 channels per pix
            int address = image_coord.x * 2 + image_coord.y * y_linesize;

            Imath::V4f rgba;
            rgba.x = get_image_data_2bytes(address + v_plane_bytes_offset);
            rgba.y = get_image_data_2bytes(address + y_plane_bytes_offset);
            rgba.z = get_image_data_2bytes(address + u_plane_bytes_offset);
            r.add_code_value_info("R", rgba.x);
            r.add_code_value_info("G", rgba.y);
            r.add_code_value_info("B", rgba.z);
            if (a_linesize != 0) {
                rgba.w = get_image_data_2bytes(address + a_plane_bytes_offset);
                r.add_code_value_info("A", rgba.w);
                return rgba * norm_coeff;
            } else {
                rgba *= norm_coeff;
                rgba.w = ALPHA_UNSET;
                return rgba;
            }
        };

        auto fetch_rgba_pixel = [&](const Imath::V2i pixel_location) -> Imath::V4f {
            Imath::V4f rgba_pix;
            if (pix_fmt == 0) {
                rgba_pix = fetch_rgba_pixel_from_yuv(pixel_location);
            } else if (pix_fmt == 9) {
                rgba_pix = fetch_rgba_pixel_from_rgba_64(pixel_location);
            } else if (pix_fmt == 8) {
                rgba_pix = fetch_rgba_pixel_from_rgb_48(pixel_location);
            } else if (pix_fmt == 7) {
                rgba_pix = fetch_rgba_pixel_from_gbr_planar(pixel_location);
            } else if (pix_fmt > 2) {
                rgba_pix = fetch_rgba_pixel_from_rgba32(pixel_location);
            } else {
                rgba_pix = fetch_rgba_pixel_from_rgb24(pixel_location, pix_fmt == 2);
            }
            return rgba_pix;
        };

        Imath::V4f rgba_pix = fetch_rgba_pixel(pixel_location);
        r.add_raw_channel_info("R", rgba_pix.x);
        r.add_raw_channel_info("G", rgba_pix.y);
        r.add_raw_channel_info("B", rgba_pix.z);
        if (rgba_pix.w != ALPHA_UNSET)
            r.add_raw_channel_info("A", rgba_pix.w);


        for (const auto &p : extra_pixel_locations) {

            if (pixel_location.x < 0 || pixel_location.x >= width || pixel_location.y < 0 ||
                pixel_location.y >= height) {
                r.add_extra_pixel_raw_rgba(Imath::V4f(0.0f, 0.0f, 0.0f, 0.0f));
            } else {
                Imath::V4f rgba_pix = fetch_rgba_pixel(pixel_location);
                r.add_extra_pixel_raw_rgba(fetch_rgba_pixel(p));
            }
        }

        return r;

    } catch (std::exception &e) {

        std::cerr << "E " << e.what() << "\n";
    }
    return {};
}
