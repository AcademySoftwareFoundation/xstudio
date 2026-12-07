// SPDX-License-Identifier: Apache-2.0

#include "sync_test_unpack_shader.hpp"

using namespace xstudio;
using namespace xstudio::media_reader;

namespace {

static std::string shader{R"(
#version 410 core
uniform int width;
uniform int height;
uniform int bar_x;
uniform int bar_y_px;
uniform int bar_height_px;
uniform int bar2_y;
uniform bool ping;

vec2 get_image_data_2floats(int byte_address);

vec4 fetch_rgba_pixel(ivec2 image_coord)
{
    if (image_coord.x < 0 || image_coord.x >= width) return vec4(0.0,0.0,0.0,0.0);
    if (image_coord.y < 0 || image_coord.y >= height) return vec4(0.0,0.0,0.0,0.0);

    int pixel_address_bytes = (image_coord.x + image_coord.y*width)*8;
    vec2 pixRG = get_image_data_2floats(pixel_address_bytes);
    vec2 pixBA = get_image_data_2floats(pixel_address_bytes+4);
    vec4 col = vec4(pixRG, pixBA)*0.8;

    int y0 = bar_y_px;
    int y1 = y0 + bar_height_px;
    if (image_coord.y >= y0 && image_coord.y < y1 && image_coord.x < bar_x) {
        vec3 bar_col = vec3(0.8, 0.8, 0.8);
        col.rgb = mix(col.rgb, bar_col, 0.8);
    }
    if (image_coord.y >= 70 && image_coord.y < bar2_y && image_coord.x >= 1520 && image_coord.x < 1650) {
        vec3 bar_col = vec3(0.8, 0.8, 0.8);
        col.rgb = mix(col.rgb, bar_col, 0.8);
    }
    if (ping) {
        if ((image_coord.y > 20 && image_coord.y < 30) ||
            (image_coord.y > 540 && image_coord.y < 550) ||
            (image_coord.y > 1060 && image_coord.y < 1070)) {
            vec3 bar_col = vec3(0.8, 0.8, 0.8);
            col.rgb = mix(col.rgb, bar_col, 0.8);
        }
    }

    return col;
}

)"};
}

AudioSyncTestPixelUnpackShader::AudioSyncTestPixelUnpackShader(const utility::Uuid &shader_uuid)
    : ui::opengl::OpenGLShader(shader_uuid, shader) {}
