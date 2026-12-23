// SPDX-License-Identifier: Apache-2.0
#include <caf/all.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <vector>

#include "wipe_viewport_layout.hpp"
#include "xstudio/media_reader/image_buffer.hpp"
#include "xstudio/ui/opengl/opengl_viewport_renderer.hpp"
#include "xstudio/ui/opengl/shader_program_base.hpp"
#include "xstudio/ui/opengl/opengl_multi_buffered_texture.hpp"

using namespace xstudio::utility;
using namespace xstudio::ui::viewport;
using namespace xstudio;


using namespace xstudio::ui::opengl;

namespace {

// Returns the part of the image that lies on one side of the wipe line, as a
// convex polygon in the vertex space of the image shader (where the image spans
// -1.0 to 1.0 in x & y). The result is empty if no part of the image is on that side.
//
// 'wipe_pos' is the position of the wipe handle normalised to the viewport size,
// with the origin at the top left. 'wipe_angle' is the clockwise on-screen rotation
// of the wipe line in degrees, where zero is a vertical line. 'near_side' is the side
// to the left of the line when the angle is zero.
std::vector<Imath::V4f> image_polygon_on_wipe_side(
    const media_reader::ImageBufPtr &image,
    const Imath::M44f &viewport_to_image_space,
    const Imath::V2f &wipe_pos,
    const float wipe_angle,
    const bool near_side) {

    const std::array<Imath::V4f, 4> corners = {
        Imath::V4f(-1.0f, 1.0f, 0.0f, 1.0f),
        Imath::V4f(1.0f, 1.0f, 0.0f, 1.0f),
        Imath::V4f(1.0f, -1.0f, 0.0f, 1.0f),
        Imath::V4f(-1.0f, -1.0f, 0.0f, 1.0f)};

    // This is the transform that the vertex shader applies, to get from the vertices
    // to normalised viewport coordinates. It must account for overscan, where the
    // data window of the image is not the same as its display window.
    Imath::V2f scale(1.0f, 1.0f), offset(0.0f, 0.0f);
    const Imath::V2i dims = image->image_size_in_pixels();
    if (dims.x > 0 && dims.y > 0) {
        const Imath::Box2i bounds = image->image_pixels_bounding_box();
        scale.x                   = float(bounds.max.x - bounds.min.x) / float(dims.x);
        scale.y                   = float(bounds.max.y - bounds.min.y) / float(dims.y);
        offset.x                  = float(bounds.min.x + bounds.max.x) / float(dims.x) - 1.0f;
        offset.y                  = float(bounds.min.y + bounds.max.y) / float(dims.y) - 1.0f;
    }
    const float aspect = image_aspect(image);
    const Imath::M44f image_to_viewport =
        image.layout_transform() * viewport_to_image_space.inverse();

    // height/width of the viewport, so that the angle is correct in screen pixels
    const auto &m               = viewport_to_image_space;
    const float viewport_aspect = std::hypot(m[1][0], m[1][1]) / std::hypot(m[0][0], m[0][1]);

    const float theta = wipe_angle * float(M_PI) / 180.0f;
    const Imath::V2f normal(std::cos(theta), std::sin(theta));

    // signed distance of each corner from the wipe line, positive is inside
    std::array<float, 4> distance;
    for (size_t i = 0; i < corners.size(); ++i) {
        Imath::V4f p(
            offset.x + scale.x * corners[i].x,
            (offset.y + scale.y * corners[i].y) / aspect,
            0.0f,
            1.0f);
        p *= image_to_viewport;
        const Imath::V2f from_handle(
            p.x / p.w - (wipe_pos.x * 2.0f - 1.0f),
            ((1.0f - wipe_pos.y * 2.0f) - p.y / p.w) * viewport_aspect);
        distance[i] = from_handle.dot(normal) * (near_side ? -1.0f : 1.0f);
    }

    // clip the image rectangle against the wipe line
    std::vector<Imath::V4f> result;
    for (size_t i = 0; i < corners.size(); ++i) {
        const size_t j = (i + 1) % corners.size();
        if (distance[i] >= 0.0f)
            result.push_back(corners[i]);
        if ((distance[i] >= 0.0f) != (distance[j] >= 0.0f)) {
            const float t = distance[i] / (distance[i] - distance[j]);
            result.push_back(corners[i] + (corners[j] - corners[i]) * t);
        }
    }
    return result;
}

} // namespace

class OpenGLViewportWipeRenderer : public OpenGLViewportRenderer {

  public:
    OpenGLViewportWipeRenderer(const std::string &window_id, const utility::JsonStore &prefs)
        : OpenGLViewportRenderer(window_id, prefs) {}

    ~OpenGLViewportWipeRenderer() override {
        if (wipe_vbo_)
            glDeleteBuffers(1, &wipe_vbo_);
        if (wipe_vao_)
            glDeleteVertexArrays(1, &wipe_vao_);
    }

    void pre_init() override {
        OpenGLViewportRenderer::pre_init();
        glGenBuffers(1, &wipe_vbo_);
        glGenVertexArrays(1, &wipe_vao_);
    }

    void draw_image(
        const media_reader::ImageBufPtr &image,
        const media_reader::ImageSetLayoutDataPtr &layout_data,
        const int index,
        const Imath::M44f &window_to_viewport_matrix,
        const Imath::M44f &viewport_to_image_space,
        const float viewport_du_dx) override;

    unsigned int wipe_vbo_ = 0;
    unsigned int wipe_vao_ = 0;
};

void OpenGLViewportWipeRenderer::draw_image(
    const media_reader::ImageBufPtr &image_to_be_drawn,
    const media_reader::ImageSetLayoutDataPtr &layout_data,
    const int index,
    const Imath::M44f &window_to_viewport_matrix,
    const Imath::M44f &viewport_to_image_space,
    const float viewport_du_dx) {

    // position of the wipe handle normalised to the viewport size, and the
    // rotation of the wipe line in degrees
    Imath::V2f wipe_pos(0.5f, 0.5f);
    float wipe_angle = 0.0f;
    if (layout_data) {
        wipe_pos.x = layout_data->custom_layout_data_.value("wipe_pos_x", 0.5f);
        wipe_pos.y = layout_data->custom_layout_data_.value("wipe_pos_y", 0.5f);
        wipe_angle = layout_data->custom_layout_data_.value("wipe_angle", 0.0f);
    }

    if (layout_data && layout_data->custom_layout_data_.contains("wipe_image_box")) {

        // The wipe is locked to the image, so wipe_pos is normalised to the on-screen
        // rectangle of the image. Convert to a position in the viewport. The rectangle is
        // the same as the one that Viewport provides to the QML overlay.
        const auto box                = layout_data->custom_layout_data_["wipe_image_box"];
        const Imath::M44f to_viewport = viewport_to_image_space.inverse();
        Imath::V4f a(box[0].get<float>(), box[1].get<float>(), 0.0f, 1.0f);
        Imath::V4f b(box[2].get<float>(), box[3].get<float>(), 0.0f, 1.0f);
        a *= to_viewport;
        b *= to_viewport;
        const float x0 = (a.x / a.w + 1.0f) * 0.5f;
        const float x1 = (b.x / b.w + 1.0f) * 0.5f;
        const float y0 = (1.0f - a.y / a.w) * 0.5f;
        const float y1 = (1.0f - b.y / b.w) * 0.5f;
        wipe_pos.x     = std::min(x0, x1) + wipe_pos.x * std::abs(x1 - x0);
        wipe_pos.y     = std::min(y0, y1) + wipe_pos.y * std::abs(y1 - y0);

    } else {

        // The handle can't be dragged right to the edge of the viewport. When it is as
        // close as it can get put the wipe line on the edge, so that only one image is
        // visible.
        auto snap_to_edge = [](const float v) {
            return v <= 0.011f ? 0.0f : v >= 0.989f ? 1.0f : v;
        };
        wipe_pos.x = snap_to_edge(wipe_pos.x);
        wipe_pos.y = snap_to_edge(wipe_pos.y);
    }

    std::vector<Imath::V4f> vertices = {
        Imath::V4f(-1.0f, 1.0f, 0.0f, 1.0f),
        Imath::V4f(1.0f, 1.0f, 0.0f, 1.0f),
        Imath::V4f(1.0f, -1.0f, 0.0f, 1.0f),
        Imath::V4f(-1.0f, -1.0f, 0.0f, 1.0f)};

    if (image_to_be_drawn && layout_data && layout_data->image_draw_order_hint_.size() > 1) {
        const bool first_image = index != layout_data->image_draw_order_hint_[1];
        vertices               = image_polygon_on_wipe_side(
            image_to_be_drawn, viewport_to_image_space, wipe_pos, wipe_angle, first_image);
        if (vertices.empty())
            return;
    }

    active_shader_program_->use();

    // set-up core shader parameters (e.g. image transform matrix etc)
    init_shader_uniforms(
        image_to_be_drawn,
        window_to_viewport_matrix,
        viewport_to_image_space,
        viewport_du_dx,
        layout_data->custom_layout_data_,
        index);

    glBindVertexArray(wipe_vao_);
    // 2. copy our vertices array in a buffer for OpenGL to use
    glBindBuffer(GL_ARRAY_BUFFER, wipe_vbo_);
    glBufferData(
        GL_ARRAY_BUFFER, vertices.size() * sizeof(Imath::V4f), vertices.data(), GL_STREAM_DRAW);
    // 3. then set our vertex module pointers
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(Imath::V4f), nullptr);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    glDisable(GL_BLEND);

    // the actual draw! The polygon is always convex.
    glDrawArrays(GL_TRIANGLE_FAN, 0, static_cast<GLsizei>(vertices.size()));
    glDisableVertexAttribArray(0);
    glBindVertexArray(0);

    glUseProgram(0);
}

WipeViewportLayout::WipeViewportLayout(
    caf::actor_config &cfg, const utility::JsonStore &init_settings)
    : ViewportLayoutPlugin(cfg, init_settings) {

    wipe_position_ = add_vec4f_attribute(
        "Wipe Position", "Wipe Position", Imath::V4f(0.5f, 0.5f, 0.0f, 1.0f));
    wipe_position_->set_redraw_viewport_on_change(true);
    wipe_position_->set_role_data(
        module::Attribute::ToolTip,
        "Position of the wipe handle, normalised to the size of the viewport, or of the "
        "image if the wipe is locked to the image.");
    wipe_position_->expose_in_ui_attrs_group("wipe_layout_attrs");

    wipe_angle_ =
        add_float_attribute("Wipe Angle", "Wipe Angle", 0.0f, -180.0f, 180.0f, 1.0f, 1);
    wipe_angle_->set_redraw_viewport_on_change(true);
    wipe_angle_->set_role_data(
        module::Attribute::ToolTip,
        "Clockwise rotation of the wipe line in degrees. Zero is a vertical line.");
    wipe_angle_->expose_in_ui_attrs_group("wipe_layout_attrs");

    // The range is limited in the QML code, not here. The preferences dialog updates the
    // value on every keystroke, so a limit here would interfere with typing.
    handle_size_ = add_integer_attribute("Wipe Handle Size", "Handle Size", 160);
    handle_size_->set_role_data(
        module::Attribute::ToolTip, "Length of the on-screen wipe handle in pixels.");
    handle_size_->expose_in_ui_attrs_group("wipe_layout_attrs");
    handle_size_->set_preference_path("/plugin/viewport_layout/wipe_handle_size");

    lock_to_image_ = add_boolean_attribute("Lock Wipe To Image", "Lock To Image", false);
    lock_to_image_->set_redraw_viewport_on_change(true);
    lock_to_image_->set_role_data(
        module::Attribute::ToolTip,
        "The wipe stays at the same place on the image when zooming and panning.");
    lock_to_image_->expose_in_ui_attrs_group("wipe_layout_attrs");
    lock_to_image_->set_preference_path("/plugin/viewport_layout/wipe_lock_to_image");

    add_layout_mode(
        "Wipe", 2.0, playhead::AssemblyMode::AM_TEN, playhead::AutoAlignMode::AAM_ALIGN_AUTO);

    add_viewport_layout_qml_overlay(
        "Wipe",
        R"(
            import WipeLayoutOverlay 1.0
            WipeLayoutOverlay {
            }
        )");
}

void WipeViewportLayout::do_layout(
    const std::string &layout_mode,
    const media_reader::ImageBufDisplaySetPtr &image_set,
    media_reader::ImageSetLayoutData &layout_data) {
    const int num_images = image_set->num_onscreen_images();
    if (!num_images) {
        return;
    }

    // if 'hero' image is at index 0, we wipe between image 0 and image 1
    // otherwise we wipe between hero image and image 0.
    int wipeA = image_set->hero_sub_playhead_index();

    layout_data.image_draw_order_hint_.push_back(wipeA);
    if (num_images > 1) {
        int wipeB = image_set->previous_hero_sub_playhead_index() != -1
                        ? image_set->previous_hero_sub_playhead_index()
                    : wipeA ? 0
                            : 1;
        layout_data.image_draw_order_hint_.push_back(wipeB);
    }

    // identity matrices here, no transform for A/B wipes
    layout_data.image_transforms_.resize(image_set->num_onscreen_images());
    layout_data.custom_layout_data_["wipe_pos_x"] = wipe_position_->value().x;
    layout_data.custom_layout_data_["wipe_pos_y"] = wipe_position_->value().y;
    layout_data.custom_layout_data_["wipe_angle"] = wipe_angle_->value();

    if (lock_to_image_->value()) {
        // opposite corners of the first image, before the zoom & pan of the viewport
        const auto &image = image_set->onscreen_image(wipeA);
        const float y     = 1.0f / image_aspect(image);
        Imath::V4f a(-1.0f, -y, 0.0f, 1.0f), b(1.0f, y, 0.0f, 1.0f);
        if (image) {
            a *= image.frame_id().transform_matrix();
            b *= image.frame_id().transform_matrix();
        }
        layout_data.custom_layout_data_["wipe_image_box"] = {
            a.x / a.w, a.y / a.w, b.x / b.w, b.y / b.w};
    }

    layout_data.layout_aspect_ = image_layout_aspect(image_set->onscreen_image(wipeA));
    layout_data.draw_hero_overlays_only_ = false;
}

ViewportRenderer *WipeViewportLayout::make_renderer(
    const std::string &window_id, const utility::JsonStore &prefs) {
    return new OpenGLViewportWipeRenderer(window_id, prefs);
}

extern "C" {
plugin_manager::PluginFactoryCollection *plugin_factory_collection_ptr() {
    return new plugin_manager::PluginFactoryCollection(
        std::vector<std::shared_ptr<plugin_manager::PluginFactory>>(
            {std::make_shared<plugin_manager::PluginFactoryTemplate<WipeViewportLayout>>(
                WipeViewportLayout::PLUGIN_UUID,
                "WipeViewportLayout",
                plugin_manager::PluginFlags::PF_VIEWPORT_RENDERER,
                false,
                "Ted Waine",
                "Wipe Viewport Layout Plugin")}));
}
}
