// SPDX-License-Identifier: Apache-2.0
#include "ffmpeg_stream_media_foundation.hpp"

#include "mf_decoder.hpp"
#include "xstudio/media/media_error.hpp"
#include "xstudio/ui/opengl/shader_program_base.hpp"
#include "xstudio/utility/logging.hpp"

#include <array>
#include <mutex>
#include <set>
#include <vector>

namespace xstudio::media_reader::ffmpeg {
namespace {

    bool first_time_for(const std::string &key) {
        static std::mutex mutex;
        static std::set<std::string> seen;
        std::lock_guard<std::mutex> lock(mutex);
        return seen.insert(key).second;
    }

    // Unpacks the biplanar images MfDecoder produces: a Y plane, then an
    // interleaved CbCr plane, with 8 bit, 10 bit (in the top bits of 16) or 16 bit
    // samples. Same layout and uniforms as the VideoToolbox shader.
    const utility::Uuid media_foundation_shader_uuid{"5b0f7c3e-2a41-4d8e-9c6b-1f3a8e0d72c4"};

    const std::string media_foundation_shader_source = R"(
#version 410 core
uniform ivec2 texture_dims;
uniform int y_linesize;
uniform int crcb_linesize;
uniform int y_plane_bytes_offset;
uniform int crcb_plane_bytes_offset;
uniform bool half_scale_uvy;
uniform bool half_scale_uvx;
uniform mat3 yuv_conv;
uniform ivec3 yuv_offsets;
uniform float norm_coeff;
uniform int sample_bits;

int get_image_data_2bytes(int byte_address);
int get_image_data_1byte(int byte_address);

int mf_read_sample(int address)
{
    if (sample_bits == 8)
        return get_image_data_1byte(address);
    int samp = get_image_data_2bytes(address);
    return sample_bits == 10 ? (samp >> 6) : samp;
}

ivec2 get_cb_cr(ivec2 uv_coord) {
    int bytes_per_sample = sample_bits == 8 ? 1 : 2;
    int address =
        crcb_plane_bytes_offset +
        uv_coord.x * 2 * bytes_per_sample +
        uv_coord.y * crcb_linesize;
    return ivec2(mf_read_sample(address), mf_read_sample(address + bytes_per_sample));
}

vec4 fetch_rgba_pixel(ivec2 image_coord)
{
    if (image_coord.x < image_bounds_min.x ||
        image_coord.x >= image_bounds_max.x ||
        image_coord.y < image_bounds_min.y ||
        image_coord.y >= image_bounds_max.y)
        return vec4(0.0);

    ivec2 uv_coord = ivec2(
        half_scale_uvx ? image_coord.x >> 1 : image_coord.x,
        half_scale_uvy ? image_coord.y >> 1 : image_coord.y);

    ivec2 cb_cr = get_cb_cr(uv_coord);
    // 4:2:x chroma is co-sited with the even columns: an odd column takes the
    // average of the samples either side, when there is one to its right.
    if (half_scale_uvx && ((image_coord.x & 1) == 1) && image_coord.x + 1 < image_dims.x) {
        uv_coord.x = uv_coord.x + 1;
        cb_cr = (cb_cr + get_cb_cr(uv_coord) + 1) >> 1;
    }

    int bytes_per_sample = sample_bits == 8 ? 1 : 2;
    int y = mf_read_sample(
        y_plane_bytes_offset + image_coord.x * bytes_per_sample + image_coord.y * y_linesize);

    ivec3 yuv = ivec3(y, cb_cr.x, cb_cr.y) - yuv_offsets;
    vec3 rgb = vec3(yuv) * yuv_conv * norm_coeff;
    return vec4(clamp(rgb, 0.0, 1.0), 1.0);
}
)";

    const ui::viewport::GPUShaderPtr media_foundation_shader(new ui::opengl::OpenGLShader(
        media_foundation_shader_uuid, media_foundation_shader_source));

    AVColorSpace av_colour_space(const std::string &name) {
        if (name == "bt709")
            return AVCOL_SPC_BT709;
        if (name == "bt2020")
            return AVCOL_SPC_BT2020_NCL;
        if (name == "smpte240")
            return AVCOL_SPC_SMPTE240M;
        return AVCOL_SPC_SMPTE170M;
    }

} // namespace

FFMpegStreamMediaFoundation::FFMpegStreamMediaFoundation(
    AVFormatContext *fmt_ctx,
    AVStream *stream,
    int index,
    int /*thread_count*/,
    std::string path,
    const MediaFoundationMode mode)
    : FFMpegStreamInterface(fmt_ctx, stream, index, std::move(path)), mode_(mode) {

    const char *codec_name = avcodec_get_name(codec_id());
    std::string reason;

    eligible_ = MfDecoder::eligible(stream, reason);
    if (!eligible_) {
        error_ =
            fmt::format("Media Foundation decoding unavailable for {}: {}", codec_name, reason);
        if (first_time_for(source_path + "|ffmpeg"))
            spdlog::debug(
                "{}: {} video decoded by FFmpeg ({})", source_path, codec_name, reason);
        return;
    }

    mf_decoder_ = MfDecoder::create(stream, reason);
    if (!mf_decoder_) {
        error_ =
            fmt::format("Media Foundation decoding unavailable for {}: {}", codec_name, reason);
        if (mode_ == MediaFoundationMode::Prefer) {
            if (first_time_for(source_path + "|fallback"))
                spdlog::warn(
                    "{}: Media Foundation can't decode this {} video ({}); using FFmpeg's "
                    "decoder",
                    source_path,
                    codec_name,
                    reason);
        } else if (first_time_for(source_path + "|failed")) {
            spdlog::warn("{}: {}", source_path, error_);
        }
        return;
    }
}

FFMpegStreamMediaFoundation::~FFMpegStreamMediaFoundation() {
    if (sws_context_)
        sws_freeContext(sws_context_);
}

int64_t FFMpegStreamMediaFoundation::current_frame() {
    if (nothing_decoded_yet_)
        return -1;
    if (current_frame_ != CURRENT_FRAME_UNKNOWN)
        return current_frame_;

    current_frame_ = frame_for_timestamp(frame_timestamp_);
    return current_frame_;
}

int64_t FFMpegStreamMediaFoundation::receive_frame() {
    if (!error_.empty())
        throw media_foundation_unavailable_error(error_);
    if (duration_frames() == 1 && !nothing_decoded_yet_)
        return AVERROR_EOF;

    const int result = mf_decoder_->receive_frame(decoded_image_);
    if (!result) {
        frame_timestamp_ = decoded_image_->metadata().value("pts", int64_t(AV_NOPTS_VALUE));
        if (current_frame_ != CURRENT_FRAME_UNKNOWN)
            current_frame_++;
        nothing_decoded_yet_ = false;

        if (!logged_decoder_) {
            logged_decoder_ = true;
            if (first_time_for(source_path + "|media_foundation")) {
                const auto adapter = mf_decoder_->adapter_name();
                spdlog::debug(
                    "{}: {} video decoded by Media Foundation (output {}, {}{})",
                    source_path,
                    avcodec_get_name(codec_id()),
                    mf_decoder_->output_format_name(),
                    mf_decoder_->using_hardware() ? "GPU" : "CPU",
                    mf_decoder_->using_hardware() && !adapter.empty() ? " " + adapter : "");
            }
        }
    }

    if (result != AVERROR(EAGAIN) && result != AVERROR_EOF)
        AVC_CHECK_THROW(result, "media_foundation_receive_frame");
    return result;
}

void FFMpegStreamMediaFoundation::send_flush_packet() {
    if (mf_decoder_)
        mf_decoder_->send_packet(nullptr);
}

int FFMpegStreamMediaFoundation::send_packet(AVPacket *packet) {
    if (!error_.empty() || !mf_decoder_) {
        av_packet_unref(packet);
        throw media_foundation_unavailable_error(error_);
    }
    const int result = mf_decoder_->send_packet(packet);
    if (result != AVERROR(ENOTSUP)) {
        av_packet_unref(packet);
        return result;
    }

    // Only discovered once packets arrive. In 'prefer' mode the caller swaps
    // this stream for FFmpeg's decoder and resends the packet, so keep it.
    const std::string reason = mf_decoder_->unsupported_reason();
    if (mode_ == MediaFoundationMode::Prefer)
        throw media_foundation_fallback_error(reason);

    error_ = fmt::format(
        "Media Foundation decoding unavailable for {}: {}",
        avcodec_get_name(codec_id()),
        reason);
    av_packet_unref(packet);
    throw media_foundation_unavailable_error(error_);
}

void FFMpegStreamMediaFoundation::flush_buffers() {
    if (mf_decoder_)
        mf_decoder_->flush();
}

ImageBufPtr FFMpegStreamMediaFoundation::get_ffmpeg_frame_as_xstudio_image() {
    if (!decoded_image_)
        throw media_corrupt_error("Media Foundation returned a frame without an image buffer.");

    ImageBufPtr image = decoded_image_;
    image->set_shader(media_foundation_shader);
    image->set_display_timestamp_seconds(pts_to_seconds(frame_timestamp_));
    image->set_has_alpha(false);
    image->set_decoder_frame_number(current_frame());
    return image;
}

std::shared_ptr<thumbnail::ThumbnailBuffer>
FFMpegStreamMediaFoundation::convert_av_frame_to_thumbnail(const size_t size_hint) {
    if (!decoded_image_)
        return {};

    const auto dims = decoded_image_->image_size_in_pixels();
    if (dims.x <= 0 || dims.y <= 0)
        return {};
    const int width      = dims.x > dims.y ? int(size_hint) : int(size_hint * dims.x / dims.y);
    const int height     = dims.y > dims.x ? int(size_hint) : int(size_hint * dims.y / dims.x);
    const auto &params   = decoded_image_->shader_params();
    const auto &metadata = decoded_image_->metadata();
    const auto pixel_format = AVPixelFormat(metadata.value("av_pix_fmt", int(AV_PIX_FMT_NONE)));
    if (pixel_format == AV_PIX_FMT_NONE)
        return {};

    auto *base = reinterpret_cast<uint8_t *>(decoded_image_->buffer());
    const std::array<uint8_t *, 4> planes{
        base + params.value("y_plane_bytes_offset", size_t(0)),
        base + params.value("crcb_plane_bytes_offset", size_t(0)),
        nullptr,
        nullptr};
    const std::array<int, 4> strides{
        params.value("y_linesize", 0), params.value("crcb_linesize", 0), 0, 0};

    auto thumbnail =
        std::make_shared<thumbnail::ThumbnailBuffer>(width, height, thumbnail::TF_RGBF96);
    auto *dst = reinterpret_cast<float *>(thumbnail->data().data());

    if (metadata.value("rgb_coded", false)) {
        // G, B and R in the Y, Cb and Cr positions: nearest sample is plenty.
        const int bits    = params.value("sample_bits", 8);
        const float scale = 1.0f / float((1 << bits) - 1);
        auto read         = [&](const uint8_t *p) {
            if (bits == 8)
                return float(*p) * scale;
            const int v = *reinterpret_cast<const uint16_t *>(p);
            return float(bits == 10 ? v >> 6 : v) * scale;
        };
        const int bytes = bits == 8 ? 1 : 2;
        for (int y = 0; y < height; ++y) {
            const int sy     = y * dims.y / height;
            const uint8_t *g = planes[0] + size_t(sy) * strides[0];
            const uint8_t *c = planes[1] + size_t(sy) * strides[1];
            for (int x = 0; x < width; ++x) {
                const int sx = x * dims.x / width;
                *(dst++)     = read(c + size_t(sx) * 2 * bytes + bytes); // R
                *(dst++)     = read(g + size_t(sx) * bytes);             // G
                *(dst++)     = read(c + size_t(sx) * 2 * bytes);         // B
            }
        }
        return thumbnail;
    }

    sws_context_ = sws_getCachedContext(
        sws_context_,
        dims.x,
        dims.y,
        pixel_format,
        width,
        height,
        AV_PIX_FMT_RGB48LE,
        SWS_BILINEAR,
        nullptr,
        nullptr,
        nullptr);
    if (!sws_context_)
        return {};

    // Left to itself sws assumes BT.601 limited range.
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
                sws_colourspace_from_av(av_colour_space(metadata.value("color_space", "")))),
            metadata.value("full_range", false) ? 1 : 0,
            table,
            1,
            brightness,
            contrast,
            saturation);
    }

    std::vector<uint16_t> rgb(size_t(width) * height * 3);
    auto *output = reinterpret_cast<uint8_t *>(rgb.data());
    const std::array<int, 1> output_stride{width * 3 * 2};
    if (sws_scale(
            sws_context_,
            planes.data(),
            strides.data(),
            0,
            dims.y,
            &output,
            output_stride.data()) <= 0)
        return {};

    for (const uint16_t sample : rgb)
        *(dst++) = float(sample) / 65535.0f;
    return thumbnail;
}

} // namespace xstudio::media_reader::ffmpeg
