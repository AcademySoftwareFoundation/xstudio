// SPDX-License-Identifier: Apache-2.0

#include <caf/actor_registry.hpp>

#include "mask_renderer.hpp"
#include "../mask_renderer_plugin.hpp"
#include "xstudio/media_reader/image_buffer.hpp"
#include "xstudio/ui/viewport/viewport_helpers.hpp"
#include "xstudio/utility/helpers.hpp"
#include "xstudio/utility/logging.hpp"

#ifdef __apple__
#include <OpenGL/gl3.h>
#else
#include <GL/glew.h>
#include <GL/gl.h>
#endif

using namespace xstudio;
using namespace xstudio::ui::viewport;

namespace {
const char *vertex_shader = R"(
    #version 330 core
    layout (location = 0) in vec4 aPos;
    out vec2 normImageCoordinate;
    uniform mat4 to_coord_system;
    uniform mat4 to_canvas;
    uniform mat4 image_transform_matrix;
    uniform float extra_scale;

    void main()
    {
        vec4 rpos = vec4(aPos.x*extra_scale, aPos.y*extra_scale, aPos.zw);
        gl_Position = (rpos*image_transform_matrix*to_coord_system*to_canvas);
        normImageCoordinate = aPos.xy;
    }
    )";

const char *frag_shader = R"(
    #version 330 core
    in vec2 normImageCoordinate;
    out vec4 FragColor;
    uniform float mask_safety;
    uniform float mask_aspect_ratio;
    uniform float mask_opac;
    uniform float line_opac;
    uniform float line_thickness;
    uniform float viewport_du_dx;
    uniform float mask_left;
    uniform float mask_top;
    uniform float mask_right;
    uniform float mask_bottom;

    vec4 gen_mask_colour(vec2 uv) {

        float x_p = min(uv.x-mask_left, mask_right-uv.x);
        float y_p = min(uv.y-mask_bottom, mask_top-uv.y);
        float p_p = min(x_p, y_p);

        // compute line colour from the overlap of the line thickness with
        // the fragment - viewport_du_dx etc. tell us how 'wide' a display
        // pixel is in units of the coordinate system of the viewport
        float p_p0 = p_p-viewport_du_dx*0.5;
        float p_p1 = p_p+viewport_du_dx*0.5;

        if (line_opac > 0.0 && line_thickness > 0.0) {
            float lt = line_thickness*viewport_du_dx;

            // slight anti-aliasing for the line so it doesn't flicker when
            // it's thin and viewport is being translated
            float l = min(smoothstep(
                -viewport_du_dx*0.5-lt,
                +viewport_du_dx*0.5-lt,
                p_p), smoothstep(
                +viewport_du_dx*0.5+lt,
                -viewport_du_dx*0.5+lt,
                p_p));

            if (p_p < 0.0) {
                return l < mask_opac ? vec4(0.0,0.0,0.0, mask_opac) : vec4(line_opac, line_opac, line_opac, l*line_opac);
            } else if (l > 0.0) {
                return vec4(line_opac, line_opac, line_opac, l*line_opac);
            } else {
                discard;
            }
        } else if (p_p < 0.0) {
            return vec4(0.0,0.0,0.0, mask_opac);
        } else {
            discard;
        }

    }

    void main(void)
    {
        vec2 uv = vec2(normImageCoordinate.x, normImageCoordinate.y);
        FragColor = gen_mask_colour(uv);
    }

    )";

Imath::V2f get_transformed_point(
    Imath::V2i point,
    Imath::V2i image_dims,
    const float pixel_aspect,
    const Imath::M44f &im_transform) {
    const float aspect = float(image_dims.y) / float(image_dims.x);

    float norm_x = float(point.x) / image_dims.x;
    float norm_y = float(point.y) / image_dims.y;

    auto v =
        Imath::V4f(
            norm_x * 2.0f - 1.0f, (norm_y * 2.0f - 1.0f) * aspect / pixel_aspect, 0.0f, 1.0f) *
        im_transform;

    return Imath::V2f(v.x / v.w, v.y / v.w);
};

/*void make_tri_verts_for_rectangle(
    const Imath::V2f &top_left,
    const Imath::V2f &bottom_right,
    std::vector<Imath::V4f> &vertices) {
    vertices.push_back(Imath::V4f(top_left.x, top_left.y, 0.0f, 1.0f));
    vertices.push_back(Imath::V4f(top_left.x, bottom_right.y, 0.0f, 1.0f));
    vertices.push_back(Imath::V4f(bottom_right.x, bottom_right.y, 0.0f, 1.0f));
    vertices.push_back(Imath::V4f(bottom_right.x, bottom_right.y, 0.0f, 1.0f));
    vertices.push_back(Imath::V4f(bottom_right.x, top_left.y, 0.0f, 1.0f));
    vertices.push_back(Imath::V4f(top_left.x, top_left.y, 0.0f, 1.0f));
}*/


} // namespace

void MaskRenderer::render_mask(
    const Imath::M44f &transform_window_to_viewport_space,
    const Imath::M44f &transform_viewport_to_image_space,
    const float viewport_du_dpixel,
    const float device_pixel_ratio,
    const xstudio::media_reader::ImageBufPtr &frame,
    const Mask &mask) {

    // bounds is the image area in union with the bounding box of the pixels that have data in
    // them. This means the mask area will be drawn correctly on overscan areas if there are
    // any.
    const auto image_dims = frame ? frame->image_size_in_pixels() : Imath::V2i(0);
    auto bounds           = frame->image_pixels_bounding_box();
    bounds.extendBy(Imath::Box2i(Imath::V2i(0, 0), frame->image_size_in_pixels()));

    // By expanding the edges of the area that the mask is drawn into we endusre
    // that the mask lines show correctly and aren't cropped off at the edges
    // of the image.
    const float padding = mask.line_thickness()*viewport_du_dpixel*2.0f;

    // If the media, mediaStream, or mediaSource has a transform (e.g. scaling
    // or re-projection etc.) we DON'T want this to apply to the mask.
    Imath::M44f im_transform = frame.frame_id().transform_matrix();

    Imath::V2f image_bottom_left =
        get_transformed_point(
            bounds.min, image_dims, frame.frame_id().pixel_aspect(), im_transform);

    Imath::V2f image_top_right =
        get_transformed_point(
            bounds.max, image_dims, frame.frame_id().pixel_aspect(), im_transform);

    utility::JsonStore shader_params;
    shader_params["image_transform_matrix"] = im_transform.inverse();
    shader_params["to_coord_system"]        = transform_viewport_to_image_space.inverse();
    shader_params["to_canvas"]              = transform_window_to_viewport_space;
    shader_params["viewport_du_dx"]         = viewport_du_dpixel;

    // what happens if the top and bottom of the mask go outside the image area? This will
    // happen if the mask is 1.33 aspect, say, and the image is 1.78 aspect. The assumption is
    // that we want to mask off the left and right of the image. At this point the mask has
    // simply been width fitted to the image. So now we apply a scale such that the mask is
    // effectively height fitted to the image.
    float extra_scale = 1.0f;
    if (mask.auto_fit()) {
        const float mask_aspect = (mask.right() - mask.left()) / (mask.top() - mask.bottom());
        const float im_aspect   = image_aspect(frame);
        if (mask_aspect < im_aspect) {
            extra_scale = mask_aspect / im_aspect;
        }
    }
    shader_params["extra_scale"] = extra_scale;

    if (last_mask_hash_ != mask.hash() || bounds != last_bounds_) {

        // we want to avoid doing this work if the mask isn't changing. This
        // optimisation only really helps if there's a single mask on the
        // screen but that is generally the common use case.

        last_bounds_ = bounds;
        std::vector<Imath::V4f> vertices;

        image_bottom_left *= 1.0f / extra_scale;
        image_top_right *= 1.0f / extra_scale;

        // we only want to run the maks shader over the area of the image that
        // is acually masked off, not the unmasked area of the image. 

        // To achieve this we evaluate the edges of the mask area and the edges
        // of the image and make a set of 8 vertices that define the outside
        // corners and inside corners of the mask area. We then make a set of triangles
        // that cover the area of the image that is masked off. The shader will then
        // only be run over the area of the image that is masked off.

        static const std::vector<int> vtx_indeces{
            4, 0, 1, 5, 4, 1, 6, 5, 1, 2, 6, 1, 3, 6, 2, 3, 7 ,6 ,3, 0, 4, 7,3, 4};            

        const float m0 = std::min(image_bottom_left.x, mask.left())-padding;
        const float m1 = std::max(image_bottom_left.x, mask.left())+padding;
        const float m2 = std::min(image_top_right.x, mask.right())-padding;
        const float m3 = std::max(image_top_right.x, mask.right())+padding;

        const float m4 = std::min(image_bottom_left.y, mask.bottom())-padding;
        const float m5 = std::max(image_bottom_left.y, mask.bottom())+padding;
        const float m6 = std::min(image_top_right.y, mask.top())-padding;
        const float m7 = std::max(image_top_right.y, mask.top())+padding;

         std::vector<Imath::V2f> vtxs{
            Imath::V2f(m0, m7),
            Imath::V2f(m3, m7),
            Imath::V2f(m3, m4),
            Imath::V2f(m0, m4),

            Imath::V2f(m1, m6),
            Imath::V2f(m2, m6),
            Imath::V2f(m2, m5),
            Imath::V2f(m1, m5)
        };

        for (const auto &i : vtx_indeces) {
            vertices.push_back(Imath::V4f(vtxs[i].x, vtxs[i].y, 0.0f, 1.0f));
        }

        glBindVertexArray(vertex_array_object_);
        // 2. copy our vertices array in a buffer for OpenGL to use
        glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer_object_);
        glBufferData(
            GL_ARRAY_BUFFER,
            vertices.size() * sizeof(Imath::V4f),
            vertices.data(),
            GL_STATIC_DRAW);
        // 3. then set our vertex module pointers
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
        glEnableVertexAttribArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);

        shader_params["line_thickness"] = mask.line_thickness();
        shader_params["line_opac"]      = mask.line_opacity();
        shader_params["mask_opac"]      = mask.mask_opacity();

        shader_params["mask_left"]   = mask.left();
        shader_params["mask_top"]    = mask.top();
        shader_params["mask_right"]  = mask.right();
        shader_params["mask_bottom"] = mask.bottom();

        num_vertices_ = vertices.size();
    }

    shader_->set_shader_parameters(shader_params);

    shader_->use();
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_DEPTH_TEST);
    glBindVertexArray(vertex_array_object_);
    glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(num_vertices_));
    shader_->stop_using();
    glBindVertexArray(0);

    if (mask.label().empty()) {
        last_mask_hash_ = mask.hash();
        return;
    }

    // to make the label a costant size, regardless of the viewport transformation,
    // we scale the font plotting size with 'viewport_du_dx'
    auto font_scale = mask.label_size() * 1920.0f * viewport_du_dpixel * device_pixel_ratio;

    if (font_scale != font_scale_ || last_mask_hash_ != mask.hash()) {
        font_scale_ = font_scale;
        std::ignore = text_renderer_->precompute_text_rendering_vertex_layout(
            precomputed_text_vertex_buffer_,
            mask.label(),
            Imath::V2f(
                mask.left() * extra_scale,
                mask.bottom() * extra_scale -
                    (mask.line_thickness() + 5.0f) * viewport_du_dpixel),
            1.0f,
            font_scale,
            JustifyLeft,
            1.0f);
        last_mask_hash_ = mask.hash();
    }

    text_renderer_->render_text(
        precomputed_text_vertex_buffer_,
        transform_window_to_viewport_space,
        transform_viewport_to_image_space * im_transform,
        utility::ColourTriplet(1.0, 1.0, 1.0),
        viewport_du_dpixel,
        font_scale,
        1.0f);
}

void MaskRenderer::render_image_overlay(viewport::RendererInterfacePtr &renderer_interface,
    const Imath::M44f &transform_window_to_viewport_space,
    const Imath::M44f &transform_viewport_to_image_space,
    const float viewport_du_dpixel,
    const float device_pixel_ratio,
    const xstudio::media_reader::ImageBufPtr &frame) {

    const auto *data = frame.plugin_blind_data<const MaskData>(MaskRendererPlugin::PLUGIN_UUID);
    if (!data)
        return;

    if (!shader_)
        init_overlay_opengl();

    for (const auto &mask : *data) {
        render_mask(
            transform_window_to_viewport_space,
            transform_viewport_to_image_space,
            viewport_du_dpixel,
            device_pixel_ratio,
            frame,
            *mask);
    }

    // how car does the mask intrude into the edge of the image?
    /*const float edge = 1.0f-data->mask_shader_params_["mask_safety"].get<float>()/100.0f -
    (data->mask_shader_params_["line_thickness"].get<float>()/1920.0f);

    update_image_edge_vertices(
        frame,
        edge,
        edge/data->mask_shader_params_["mask_aspect_ratio"].get<float>());
            *(data->masks_.at(i)));
    }

    // how car does the mask intrude into the edge of the image?
    const float edge = 1.0f-data->mask_shader_params_["mask_safety"].get<float>()/100.0f -
    (data->mask_shader_params_["line_thickness"].get<float>()/1920.0f);

    update_image_edge_vertices(
        frame,
        edge,
        edge/data->mask_shader_params_["mask_aspect_ratio"].get<float>());

    utility::JsonStore shader_params;
    shader_params["to_coord_system"]        = transform_viewport_to_image_space.inverse();
    shader_params["to_canvas"]              = transform_window_to_viewport_space;
    shader_params["viewport_du_dx"]         = viewport_du_dpixel;
    shader_params["image_transform_matrix"] = frame.layout_transform();
    shader_->set_shader_parameters(shader_params);

    shader_->use();
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE);
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_DEPTH_TEST);
    glBindVertexArray(vertex_array_object_);
    glDrawArrays(GL_TRIANGLES, 0, 24);
    shader_->stop_using();
    glBindVertexArray(0);

    auto aspect = data->mask_shader_params_["mask_aspect_ratio"].get<float>();

    // to make the label a costant size, regardless of the viewport transformation,
    // we scale the font plotting size with 'viewport_du_dx'
    auto font_scale = data->label_size_ * 1920.0f * viewport_du_dpixel * device_pixel_ratio;

    auto mask_safety = data->mask_shader_params_["mask_safety"].get<float>();
    auto line_thickness =
        data->mask_shader_params_["line_thickness"].get<float>() * device_pixel_ratio;
    auto ma = mask_safety + aspect + line_thickness;

    if (text_ != data->mask_caption_ || font_scale != font_scale_ || ma != ma_) {
        font_scale_ = font_scale;
        text_       = data->mask_caption_;

        const Imath::V2f text_position =
            Imath::V2f(
                -1.0 - (line_thickness * viewport_du_dpixel),
                -1.0 / aspect - (line_thickness * viewport_du_dpixel) -
                    (viewport_du_dpixel * 24.0f)) *
            ((100.0f - mask_safety) / 100.0f);

        std::ignore = text_renderer_->precompute_text_rendering_vertex_layout(
            precomputed_text_vertex_buffer_,
            text_,
            text_position,
            1.0f,
            font_scale,
            JustifyLeft,
            1.0f);
    }

    text_renderer_->render_text(
        precomputed_text_vertex_buffer_,
        transform_window_to_viewport_space,
        transform_viewport_to_image_space,
        utility::ColourTriplet(1.0, 1.0, 1.0),
        viewport_du_dpixel,
        font_scale,
        data->mask_shader_params_["line_opac"].get<float>());*/
}

void MaskRenderer::init_overlay_opengl() {

    glGenBuffers(1, &vertex_buffer_object_);
    glGenVertexArrays(1, &vertex_array_object_);

    shader_ = std::make_unique<ui::opengl::GLShaderProgram>(vertex_shader, frag_shader);

    text_renderer_ = std::make_unique<ui::opengl::OpenGLTextRendererSDF>(
        utility::xstudio_resources_dir("fonts/Overpass-Regular.ttf"), 96);
}

