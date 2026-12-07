#include "ffmpeg_videotoolbox_pixel_unpack_shader.hpp"

namespace {
    static constexpr char video_toolbox_shader_yuv_source[] = R"(
#version 410 core
uniform ivec2 texture_dims;
uniform int y_linesize;
uniform int crcb_linesize;
uniform int a_linesize;
uniform int y_plane_bytes_offset;
uniform int crcb_plane_bytes_offset;
uniform int a_plane_bytes_offset;
uniform bool half_scale_uvy;
uniform bool half_scale_uvx;
uniform mat3 yuv_conv;
uniform ivec3 yuv_offsets;
uniform float norm_coeff;
uniform int vt_sample_bits;

int get_image_data_2bytes(int byte_address);
int get_image_data_1byte(int byte_address);

int vt_read_sample(ivec2 coord, int offset, int stride)
{
    if (vt_sample_bits == 8)
        return get_image_data_1byte(offset + coord.x + coord.y * stride);

    int samp = get_image_data_2bytes(
        offset + coord.x * 2 + coord.y * stride);
    return vt_sample_bits == 10 ? (samp >> 6) : samp;
}

ivec2 get_cb_cr(ivec2 uv_coord) {

    int bytes_per_sample = vt_sample_bits == 8 ? 1 : 2;
    int cb;
    int cr;
    int chroma_address =
        crcb_plane_bytes_offset +
        uv_coord.x * 2 * bytes_per_sample +
        uv_coord.y * crcb_linesize;
    cb = vt_sample_bits == 8
        ? get_image_data_1byte(chroma_address)
        : get_image_data_2bytes(chroma_address);
    cr = vt_sample_bits == 8
        ? get_image_data_1byte(chroma_address + 1)
        : get_image_data_2bytes(chroma_address + 2);
    if (vt_sample_bits == 10) {
        cb >>= 6;
        cr >>= 6;
    }
    return ivec2(cb, cr);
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
    // 4:2:2 chroma is co-sited with the even columns: an odd column takes the average
    // of the samples either side, when there is one to its right.
    if (half_scale_uvx && ((image_coord.x & 1) == 1) && image_coord.x + 1 < image_dims.x) {

        uv_coord.x = uv_coord.x + 1;
        cb_cr = (cb_cr + get_cb_cr(uv_coord) + 1) >> 1;
    }

    ivec3 yuv = ivec3(
        vt_read_sample(image_coord, y_plane_bytes_offset, y_linesize),
        cb_cr.x,
        cb_cr.y) - yuv_offsets;
    vec3 rgb = vec3(yuv) * yuv_conv * norm_coeff;

    float alpha = 1.0;
    if (a_linesize != 0) {
        alpha = float(vt_read_sample(
            image_coord, a_plane_bytes_offset, a_linesize)) * norm_coeff;
    }

    return vec4(clamp(rgb, 0.0, 1.0), clamp(alpha, 0.0, 1.0));
}
)";

}

namespace xstudio::media_reader
{
    FFMPegVTPixelUnpackShader::FFMPegVTPixelUnpackShader(
        const utility::Uuid &shader_uuid)
        : ui::opengl::OpenGLShader(shader_uuid, video_toolbox_shader_yuv_source)
    {
    }
}