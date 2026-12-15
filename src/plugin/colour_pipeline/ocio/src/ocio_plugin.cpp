// SPDX-License-Identifier: Apache-2.0
#include <caf/actor_registry.hpp>

#include "ocio_plugin.hpp"
#include "ocio_shared_settings.hpp"

#include "xstudio/utility/string_helpers.hpp"
#include "xstudio/ui/opengl/shader_program_base.hpp"

using namespace xstudio::colour_pipeline::ocio;
using namespace xstudio;


namespace {
const static utility::Uuid PLUGIN_UUID{"b39d1e3d-58f8-475f-82c1-081a048df705"};
} // anonymous namespace


OCIOColourPipeline::OCIOColourPipeline(
    caf::actor_config &cfg, const utility::JsonStore &init_settings)
    : ColourPipeline(cfg, init_settings) {

    viewport_name_    = init_settings["viewport_name"];
    window_id_        = init_settings.value("window_id", std::string());
    sync_with_others_ = init_settings.value("join_sync_group", true);

    global_controls_ = system().registry().template get<caf::actor>(OCIOGlobalControls::NAME());
    if (!global_controls_) {
        global_controls_ = spawn<OCIOGlobalControls>(init_settings);
    }

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

    worker_pool_ = caf::actor_pool::make(
        system(),
        4,
        [=] {
            caf::actor worker = system().spawn<OCIOEngineActor>();
            workers_.push_back(worker);
            return worker;
        },
        caf::actor_pool::round_robin());
    link_to(worker_pool_);

#pragma GCC diagnostic pop

    setup_ui();

    // Register with the global controls actor to get notified on changes
    mail(global_ocio_controls_atom_v, caf::actor_cast<caf::actor>(this)).send(global_controls_);
}

OCIOColourPipeline::~OCIOColourPipeline() { global_controls_ = caf::actor(); }

caf::message_handler OCIOColourPipeline::message_handler_extensions() {

    return caf::message_handler(
               {

                   [=](global_ocio_controls_atom atom,
                       const std::string &ocio_config) -> utility::JsonStore {
                       utility::JsonStore res;

                       if (ocio_config == current_config_name_) {
                           res["source_colour_space"] = source_colour_space_->value();
                           res["display"]             = display_->value();
                           res["view"]                = view_->value();
                           res["channel"]             = channel_->value();
                           res["exposure"]            = exposure_->value();
                           res["gamma"]               = gamma_->value();
                           res["saturation"]          = saturation_->value();
                       }

                       return res;
                   },
                   [=](global_ocio_controls_atom,
                       const std::string &_override,
                       const bool val) {
                       // special message that lets us force 'force_global_view_'. The video
                       // renderer uses this to force its colour pipeline to use the global
                       // view behaviour. This is used by the VideoRenderer, for example,
                       // because we don't want 'live' View picking during rendering (I think)
                       if (_override == "force_global_view") {
                           force_global_view_ = val;
                       }
                   },
                   [=](global_ocio_controls_atom, const utility::JsonStore &settings) {
                       if (settings.is_null())
                           return;

                       OCIOGlobalData old_settings = global_settings_;
                       from_json(settings, global_settings_);

                       m_engine_.set_default_config(global_settings_.default_config);
                       m_engine_.set_preferred_config_version(
                           global_settings_.preferred_config_version);
                       m_engine_.set_monitor_icc_profiles(
                           global_settings_.monitor_icc_profiles);
                       for (auto &actor : workers_) {
                           anon_mail(global_ocio_controls_atom_v, settings).send(actor);
                       }

                       if (global_settings_.colour_bypass != old_settings.colour_bypass) {
                           update_bypass(global_settings_.colour_bypass);
                       }

                       if (global_settings_.untonemapped_mode !=
                           old_settings.untonemapped_mode) {
                           update_untonemapped(current_source_colour_mgmt_metadata_);

                           if (!global_settings_.untonemapped_mode) {
                               view_->set_value(
                                   view_for_source(current_source_colour_mgmt_metadata_));
                           }
                       }

                       const bool monitor_icc_profiles_changed =
                           global_settings_.monitor_icc_profiles !=
                           old_settings.monitor_icc_profiles;

                       if (monitor_icc_profiles_changed) {
                           joined_monitor_icc_profiles_ = utility::join_as_string(
                               global_settings_.monitor_icc_profiles, "|");
                           // the list of displays may change but not the config name
                           force_populate_ui_ = true;
                       }

                       if (global_settings_ != old_settings) {
                           // this forces an update ot the UI - OCIO view/display menus
                           // etc.
                           media_source_changed(
                               current_source_uuid_, current_source_colour_mgmt_metadata_);
                       }

                       // let the global controls tell the user if a monitor ICC
                       // profile could not be turned into a display
                       if (monitor_icc_profiles_changed && current_source_uuid_ &&
                           !global_settings_.colour_bypass && sync_with_others_) {
                           report_monitor_icc_profiles_status();
                       }
                   },
                   [=](global_ocio_controls_atom atom,
                       const std::string &attr_title,
                       const int attr_role,
                       const utility::JsonStore &attr_value,
                       const std::string &window_id) {
                       // quickview windows DON'T sync OCIO settings
                       if (!sync_with_others_)
                           return;

                       auto attr = get_attribute(attr_title);
                       if (attr) {
                           attr->update_role_data_from_json(attr_role, attr_value, false);
                           redraw_viewport();
                       }
                   },
                   [=](global_ocio_controls_atom atom,
                       const std::string &ocio_config,
                       const std::string &attr_title,
                       const int attr_role,
                       const utility::JsonStore &attr_value,
                       const std::string &window_id) {
                       // quickview windows DON'T sync OCIO settings
                       if (!sync_with_others_)
                           return;

                       // snapshot viewport settings don't affect other viewports
                       if (window_id == "snapshot_viewport")
                           return;

                       if (ocio_config == current_config_name_) {

                           // we don't sync OCIO Display if it's coming from a different window
                           if (attr_title == "Display" && window_id != window_id_)
                               return;

                           auto attr = get_attribute(attr_title);
                           if (attr) {
                               attr->update_role_data_from_json(attr_role, attr_value, false);
                               redraw_viewport();
                           }
                       }
                    },
                    [=](get_colourspace_info_atom, caf::actor media_source) -> result<utility::JsonStore> {
                        // this message handler is used by the python plugin to get the colourspace options for
                        // the given media soure.
                        auto rp = make_response_promise<utility::JsonStore>();
                        mail(get_colour_pipe_params_atom_v)
                            .request(media_source, infinite)
                            .then(
                                [=](const utility::JsonStore &colour_params) mutable {

                                    // Determine the source colourspace
                                    std::string src_cs = m_engine_.detect_source_colourspace(
                                        colour_params, global_settings_.untonemapped_mode);
                
                                    std::vector<std::string> all_colourspaces;
                                    std::vector<std::string> displays;
                                    std::map<std::string, std::vector<std::string>> display_views;

                                    m_engine_.get_ocio_displays_view_colourspaces(
                                        colour_params, all_colourspaces, displays, display_views);

                                    utility::JsonStore result;
                                    result["current_colourspace"] = src_cs;
                                    result["available_colourspaces"] = all_colourspaces;
                                    rp.deliver(result);

                                },
                                [=](const caf::error &err) mutable {
                                    rp.deliver(err);
                                });
                        return rp;
                    }
               })
        .or_else(ColourPipeline::message_handler_extensions());
}

size_t OCIOColourPipeline::fast_colour_transform_hash(const media::AVFrameID &media_ptr) {

    size_t hash = 0;

    if (!global_settings_.colour_bypass) {

        const utility::JsonStore &src_colour_mgmt_metadata = media_ptr.params();
        const std::string view = view_for_source(src_colour_mgmt_metadata, false);

        hash = m_engine_.compute_hash(
            media_ptr.params(),
            display_->value() + view + global_settings_.default_config +
                global_settings_.preferred_config_version +
                joined_monitor_icc_profiles_
                // Un-tone-mapped mode can affect the source colour space for linearisation
                + std::to_string(global_settings_.untonemapped_mode));
    }

    return hash;
}

void OCIOColourPipeline::linearise_op_data(
    caf::typed_response_promise<ColourOperationDataPtr> &rp,
    const media::AVFrameID &media_ptr) {

    rp.delegate(
        worker_pool_,
        colour_pipe_linearise_data_atom_v,
        media_ptr.params(), // src_colour_mgmt_metadata
        global_settings_.untonemapped_mode,
        global_settings_.colour_bypass);
}

void OCIOColourPipeline::linear_to_display_op_data(
    caf::typed_response_promise<ColourOperationDataPtr> &rp,
    const media::AVFrameID &media_ptr) {

    const utility::JsonStore &src_colour_mgmt_metadata = media_ptr.params();
    std::string view = view_for_source(src_colour_mgmt_metadata);

    rp.delegate(
        worker_pool_,
        colour_pipe_display_data_atom_v,
        media_ptr.params(), // src_colour_mgmt_metadata
        display_->value(),
        view,
        global_settings_.colour_bypass);
}

utility::JsonStore OCIOColourPipeline::update_shader_uniforms(
    const media_reader::ImageBufPtr &image, std::any &user_data) {

    utility::JsonStore uniforms;
    if (channel_->value() == "Red") {
        uniforms["show_chan"] = 1;
    } else if (channel_->value() == "Green") {
        uniforms["show_chan"] = 2;
    } else if (channel_->value() == "Blue") {
        uniforms["show_chan"] = 3;
    } else if (channel_->value() == "Alpha") {
        uniforms["show_chan"] = 4;
    } else if (channel_->value() == "Luminance") {
        uniforms["show_chan"] = 5;
    } else {
        uniforms["show_chan"] = 0;
    }

    // TODO: ColSci
    // Saturation is not managed by OCIO currently
    uniforms["saturation"]                 = saturation_->value();
    uniforms["apply_saturation_after_lut"] = global_settings_.apply_saturation_after_lut;

    m_engine_.update_shader_uniforms(user_data, uniforms, exposure_->value(), gamma_->value());

    return uniforms;
}

void OCIOColourPipeline::process_thumbnail(
    caf::typed_response_promise<thumbnail::ThumbnailBufferPtr> &rp,
    const media::AVFrameID &media_ptr,
    const thumbnail::ThumbnailBufferPtr &buf) {

    const utility::JsonStore &src_colour_mgmt_metadata = media_ptr.params();
    std::string view = view_for_source(src_colour_mgmt_metadata);

    rp.delegate(
        worker_pool_,
        media_reader::process_thumbnail_atom_v,
        media_ptr.params(), // src_colour_mgmt_metadata
        buf,
        display_->value(),
        view,
        global_settings_.untonemapped_mode);
}

utility::JsonStore OCIOColourPipeline::get_current_display_and_view() const {
    utility::JsonStore display_and_view;
    display_and_view["display"] = display_->value();
    display_and_view["view"] = view_->value();
    return display_and_view;
}

std::string OCIOColourPipeline::get_icc_profile_path(
    const std::string &display, const std::string &view) const {
    return m_engine_.get_icc_profile_path(current_source_colour_mgmt_metadata_, display, view);
}

void OCIOColourPipeline::extend_pixel_info(
    media_reader::PixelInfo &pixel_info, const media::AVFrameID &frame_id) {

    try {

        m_engine_.extend_pixel_info(
            pixel_info,
            frame_id,
            display_->value(),
            view_->value(),
            global_settings_.untonemapped_mode,
            global_settings_.apply_saturation_after_lut,
            exposure_->value(),
            gamma_->value(),
            saturation_->value());

    } catch (const std::exception &e) {

        spdlog::warn("OCIOColourPipeline: Failed to compute pixel probe: {}", e.what());
    }
}

void OCIOColourPipeline::register_hotkeys() {

    for (const auto &hotkey_props : ui_text_.channel_hotkeys) {
        auto hotkey_id = register_hotkey(
            hotkey_props.key,
            hotkey_props.modifier,
            hotkey_props.name,
            hotkey_props.description,
            false,
            "Viewer");

        channel_hotkeys_[hotkey_id] = hotkey_props.channel_name;
    }

    for (int i = 1; i <= 9; ++i) {
        auto suffix    = std::string(fmt::format(" #{}", i));
        auto hotkey_id = register_hotkey(
            int('0') + i,
            ui::MetaModifier,
            std::string("Change OCIO View Transform") + suffix,
            "Changes OCIO view transform",
            false,
            "Viewer");
        view_hotkeys_[hotkey_id] = i;
    }

    reset_hotkey_ = register_hotkey(
        int('R'),
        ui::ControlModifier,
        "Reset Colour Viewing Setting",
        "Resets viewer exposure and channel mode",
        false,
        "Viewer");

    exposure_hotkey_ = register_hotkey(
        int('E'),
        ui::NoModifier,
        "Exposure Scrubbing",
        "Hold this key down and click-scrub the mouse pointer left/right in the viewport to "
        "adjust viewer exposure",
        false,
        "Viewer");

    gamma_hotkey_ = register_hotkey(
        int('Y'),
        ui::NoModifier,
        "Gamma Scrubbing",
        "Hold this key down and click-scrub the mouse pointer left/right in the viewport to "
        "adjust viewer gamma",
        false,
        "Viewer");

    saturation_hotkey_ = register_hotkey(
        int('S'),
        ui::AltModifier,
        "Saturation Scrubbing",
        "Hold this key down and click-scrub the mouse pointer left/right in the viewport to "
        "adjust viewer saturation",
        false,
        "Viewer");
}

void OCIOColourPipeline::hotkey_pressed(
    const utility::Uuid &hotkey_uuid, const std::string &context, const std::string &window) {

    // Ignore hotkey events that have not come from the viewport that this
    // OCIOColourPipeline is connected to.
    if (context != viewport_name_)
        return;

    // If user hits 'R' hotkey and we're already looking at the red channel,
    // then we revert back to RGB, same for 'G' and 'B'.
    auto p = channel_hotkeys_.find(hotkey_uuid);
    if (p != channel_hotkeys_.end()) {
        if (channel_->value() == p->second) {
            channel_->set_value("RGB");
        } else {
            channel_->set_value(p->second);
        }
    } else if (hotkey_uuid == reset_hotkey_) {
        reset();
    } else if (hotkey_uuid == exposure_hotkey_) {
        exposure_->set_role_data(module::Attribute::Activated, true);
        grab_mouse_focus();
    } else if (hotkey_uuid == gamma_hotkey_) {
        gamma_->set_role_data(module::Attribute::Activated, true);
        grab_mouse_focus();
    } else if (hotkey_uuid == saturation_hotkey_) {
        saturation_->set_role_data(module::Attribute::Activated, true);
        grab_mouse_focus();
    } else {
        auto v = view_hotkeys_.find(hotkey_uuid);
        if (v != view_hotkeys_.end()) {
            const auto &views = display_views_[display_->value()];
            int idx           = v->second - 1;
            if (idx >= 0 and idx < static_cast<int>(views.size())) {
                const auto &new_view = views[idx];
                if (new_view != view_->value()) {
                    view_->set_value(new_view);
                }
            }
        }
    }
}

void OCIOColourPipeline::hotkey_released(
    const utility::Uuid &hotkey_uuid,
    const std::string &context,
    const bool due_to_focus_change) {

    if (hotkey_uuid == exposure_hotkey_) {
        exposure_->set_role_data(module::Attribute::Activated, false);
        release_mouse_focus();
    } else if (hotkey_uuid == gamma_hotkey_) {
        gamma_->set_role_data(module::Attribute::Activated, false);
        release_mouse_focus();
    } else if (hotkey_uuid == saturation_hotkey_) {
        saturation_->set_role_data(module::Attribute::Activated, false);
        release_mouse_focus();
    }
}

bool OCIOColourPipeline::pointer_event(const ui::PointerEvent &e) {

    module::FloatAttribute *active_attr = nullptr;
    if (exposure_->get_role_data<bool>(module::Attribute::Activated)) {
        active_attr = exposure_;
    } else if (gamma_->get_role_data<bool>(module::Attribute::Activated)) {
        active_attr = gamma_;
    } else if (saturation_->get_role_data<bool>(module::Attribute::Activated)) {
        active_attr = saturation_;
    }

    // Nothing to be done
    if (!active_attr) {
        return false;
    }

    // Implementing exposure scrubbing in viewport
    static int x_down;
    static float e_down;
    static auto dragging = false;
    bool used            = false;

    if (e.type() == ui::EventType::ButtonDown && e.buttons() == ui::Signature::Left) {
        x_down   = e.x();
        e_down   = active_attr->value();
        dragging = true;
        used     = true;
    } else if (dragging && e.buttons() == ui::Signature::Left) {
        const auto sensitivity =
            active_attr->get_role_data<float>(module::Attribute::FloatScrubSensitivity);
        const auto step = active_attr->get_role_data<float>(module::Attribute::FloatScrubStep);
        const auto min  = active_attr->get_role_data<float>(module::Attribute::FloatScrubMin);
        const auto max  = active_attr->get_role_data<float>(module::Attribute::FloatScrubMax);

        auto val = 0.0f;
        val      = round((e_down + (e.x() - x_down) * sensitivity) / step) * step;
        val      = std::max(std::min(val, max), min);
        active_attr->set_value(val);
        used = true;
    } else if (
        e.type() == ui::EventType::ButtonRelease && (e.buttons() & ui::Signature::Left)) {
        dragging = false;
        used     = true;
    }

    if (e.type() == ui::EventType::DoubleClick) {
        static auto last_value = 0.0f;
        const auto def = active_attr->get_role_data<float>(module::Attribute::DefaultValue);

        if (active_attr->value() == def) {
            active_attr->set_value(last_value);
        } else {
            last_value = active_attr->value();
            active_attr->set_value(def);
        }
        used = true;
    }
    return used;
}

void OCIOColourPipeline::media_source_changed(
    const utility::Uuid &source_uuid, const utility::JsonStore &src_colour_mgmt_metadata) {

    current_source_uuid_                 = source_uuid;
    current_source_colour_mgmt_metadata_ = src_colour_mgmt_metadata;

    if (global_settings_.colour_bypass)
        return;

    if (!source_uuid)
        return;

    // Update the UI if the OCIO config changes
    //  (xStudio support per media OCIO config)
    populate_ui(src_colour_mgmt_metadata);

    // Determine the view
    std::string view = view_for_source(src_colour_mgmt_metadata);
    view_->set_value(view, false);

    // Determine the source colourspace
    std::string src_cs = m_engine_.detect_source_colourspace(
        src_colour_mgmt_metadata, global_settings_.untonemapped_mode);

    if (!src_cs.empty()) {
        // We do not 'notify' this attribute change as it's not the user selecting
        // a source colourspace but (possibly) driven by dynamic plugin logic
        source_colour_space_->set_value(src_cs, false);
    }

    update_untonemapped(src_colour_mgmt_metadata);
}

void OCIOColourPipeline::attribute_changed(
    const utility::Uuid &attribute_uuid, const int role) {

    // These attributes are synchronized for viewports sharing the same
    // current OCIO config.
    if (attribute_uuid == source_colour_space_->uuid()) {

        // we only get notified here when the USER has changed the source
        // colourspace via the OCIO menu options in the UI
        update_media_metadata(
            current_source_uuid_,
            "/colour_pipeline/override_input_cs",
            source_colour_space_->value());

        synchronize_attribute(attribute_uuid, role, true);

    } else if (attribute_uuid == display_->uuid()) {

        if (role == module::Attribute::Value) {

            update_views(display_->value());
            synchronize_attribute(attribute_uuid, role, true);
        }

    } else if (attribute_uuid == view_->uuid()) {

        // Adjust the per media view override
        if (!global_settings_.global_view) {
            update_media_metadata(
                current_source_uuid_, "/colour_pipeline/override_view", view_->value());
        }

        synchronize_attribute(attribute_uuid, role, true);

        // Remaning attributes are synchronized unconditionally
    } else {

        synchronize_attribute(attribute_uuid, role, false);
    }

    redraw_viewport();
}

void OCIOColourPipeline::screen_changed(
    const std::string &name,
    const std::string &model,
    const std::string &manufacturer,
    const std::string &serialNumber) {

    auto menu_populated = [](module::StringChoiceAttribute *attr) {
        return attr->get_role_data<std::vector<std::string>>(module::Attribute::StringChoices)
                   .size() > 0;
    };

    std::string display, view;
    stored_per_config_display_view(current_source_colour_mgmt_metadata_, display, view);
    bool has_saved_display = !display.empty();

    // Update the display selection only if the user have not selected it manually before
    // for this config. In which case it will have been found in the preferences.
    //
    // TODO:
    // Note that this effectively disable auto display detection after the first use
    // of xStudio on a particular show, it could be worth reviewing this decision.
    // We could for example store the name of the screen associated to the user
    // display selection, so that we don't restore a DCI-P3 display on a desktop
    // monitor for example. The only distinction at the moment is with the "window_id".
    if (menu_populated(display_) && !has_saved_display) {

        const std::string detected_display = detect_display(
            name, model, manufacturer, serialNumber, current_source_colour_mgmt_metadata_);

        display_->set_value(detected_display);
    }

    monitor_name_         = name;
    monitor_model_        = model;
    monitor_manufacturer_ = manufacturer;
    monitor_serialNumber_ = serialNumber;
}

void OCIOColourPipeline::connect_to_viewport(
    const std::string &viewport_name,
    const std::string &viewport_toolbar_name,
    bool connect,
    caf::actor viewport) {

    viewport_name_ = viewport_name;

    Module::connect_to_viewport(viewport_name, viewport_toolbar_name, connect, viewport);

    // Here we can add attrs to show up in the viewer context menu (right click)
    std::string viewport_context_menu_model_name = viewport_name + "_context_menu";

    insert_menu_item(
        viewport_context_menu_model_name, "Source", "OCIO", 1.0f, source_colour_space_, false);
    insert_menu_item(
        viewport_context_menu_model_name, "Display", "OCIO", 2.0f, display_, false);
    insert_menu_item(viewport_context_menu_model_name, "View", "OCIO", 3.0f, view_, false);
    insert_menu_item(viewport_context_menu_model_name, "Channel", "", 21.5f, channel_, false);
    insert_menu_item(viewport_context_menu_model_name, "", "", 22.0f, nullptr, true); // divider

    set_submenu_position_in_parent(viewport_context_menu_model_name, "OCIO", 19.0f);

    make_attribute_visible_in_viewport_toolbar(view_);
    make_attribute_visible_in_viewport_toolbar(display_);

    // the OCIOGlobalControls actor instance needs to connect to the viewport
    // too so it can expose its controls in the viewport toolbar etc.
    mail(
        colour_pipeline::connect_to_viewport_atom_v,
        viewport_name,
        viewport_toolbar_name,
        connect,
        viewport)
        .send(global_controls_);
}

std::string OCIOColourPipeline::view_for_source(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const bool check_shared_settings) const {

    const std::string untonemapped_view =
        src_colour_mgmt_metadata.get_or("untonemapped_view", std::string(""));
    const std::string override_view =
        src_colour_mgmt_metadata.get_or("override_view", std::string(""));
    const bool is_untonemapped =
        global_settings_.untonemapped_mode && !untonemapped_view.empty();

    std::string view;
    // Note that Un-tone-mapped mode takes precedence over user selection
    // This could happen if a choice was made, then the Un-tone-mapped mode was
    // enabled after.
    if (is_untonemapped) {
        view = untonemapped_view;
    } else if (!force_global_view_ && !global_settings_.global_view && !override_view.empty()) {
        view = override_view;
    } else if (!force_global_view_ && !global_settings_.global_view) {
        view = m_engine_.automatic_view(src_colour_mgmt_metadata);
    } else if (check_shared_settings) {
        std::string _display, _view;
        stored_per_config_display_view(src_colour_mgmt_metadata, _display, _view);
        view = !_view.empty() ? _view : m_engine_.default_view(src_colour_mgmt_metadata);
    } else {
        view = view_->value();
    }

    return view;
}

void OCIOColourPipeline::stored_per_config_display_view(
    const utility::JsonStore &src_colour_mgmt_metadata,
    std::string &display,
    std::string &view) const {

    const std::string config_name = m_engine_.ocio_config_name(src_colour_mgmt_metadata);

    try {

        scoped_actor sys{system()};

        auto settings = utility::request_receive<utility::JsonStore>(
            *sys, global_controls_, global_ocio_controls_atom_v, config_name, window_id_);

        if (settings.contains("Display") and
            m_engine_.has_display(src_colour_mgmt_metadata, settings["Display"])) {
            display = settings["Display"];
        }
        if (settings.contains("View") and
            m_engine_.has_view(src_colour_mgmt_metadata, settings["View"])) {
            view = settings["View"];
        }

    } catch (std::exception &e) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, e.what());
    }
}

void OCIOColourPipeline::setup_ui() {

    // OCIO Source colour space

    source_colour_space_ =
        add_string_choice_attribute(ui_text_.SOURCE_CS, ui_text_.SOURCE_CS_SHORT);
    source_colour_space_->set_redraw_viewport_on_change(true);
    source_colour_space_->set_role_data(module::Attribute::ToolTip, ui_text_.SOURCE_CS_TOOLTIP);

    // OCIO display selection

    display_ = add_string_choice_attribute(ui_text_.DISPLAY, ui_text_.DISPLAY_SHORT);
    display_->set_redraw_viewport_on_change(true);
    display_->set_role_data(
        module::Attribute::UIDataModels, nlohmann::json{"colour_pipe_attributes"});
    display_->set_role_data(module::Attribute::Enabled, true);
    display_->set_role_data(module::Attribute::ToolbarPosition, 10.0f);
    display_->set_role_data(module::Attribute::ToolTip, ui_text_.DISPLAY_TOOLTIP);

    // OCIO view selection

    view_ = add_string_choice_attribute(ui_text_.VIEW, ui_text_.VIEW);
    view_->set_redraw_viewport_on_change(true);
    view_->set_role_data(module::Attribute::Enabled, true);
    view_->set_role_data(module::Attribute::ToolbarPosition, 11.0f);
    view_->set_role_data(module::Attribute::ToolTip, ui_text_.VIEW_TOOLTIP);

    // Hot channel selection

    channel_ = add_string_choice_attribute(
        ui_text_.CHANNEL,
        ui_text_.CHANNEL_SHORT,
        ui_text_.RGB,
        {ui_text_.RGB,
         ui_text_.RED,
         ui_text_.GREEN,
         ui_text_.BLUE,
         ui_text_.ALPHA,
         ui_text_.LUMINANCE},
        {ui_text_.RGB, ui_text_.R, ui_text_.G, ui_text_.B, ui_text_.A, ui_text_.L});
    channel_->set_redraw_viewport_on_change(true);
    channel_->set_role_data(module::Attribute::Enabled, true);
    channel_->set_role_data(module::Attribute::ToolbarPosition, 8.0f);
    channel_->set_role_data(module::Attribute::ToolTip, ui_text_.CS_MSG_CMS_SELECT_CLR_TIP);

    // Exposure slider

    exposure_ = add_float_attribute(
        ui_text_.EXPOSURE, ui_text_.EXPOSURE_SHORT, 0.0f, -10.0f, 10.0f, 0.05f);
    exposure_->set_redraw_viewport_on_change(true);
    exposure_->set_role_data(module::Attribute::ToolbarPosition, 4.0f);
    exposure_->set_role_data(module::Attribute::Activated, false);
    exposure_->set_role_data(module::Attribute::DefaultValue, 0.0f);
    exposure_->set_role_data(module::Attribute::ToolTip, ui_text_.CS_MSG_CMS_SET_EXP_TIP);

    // Gamma slider

    gamma_ = add_float_attribute(ui_text_.GAMMA, ui_text_.GAMMA_SHORT, 1.0f, 0.0f, 5.0f, 0.05f);
    gamma_->set_redraw_viewport_on_change(true);
    gamma_->set_role_data(module::Attribute::ToolbarPosition, 4.1f);
    gamma_->set_role_data(module::Attribute::Activated, false);
    gamma_->set_role_data(module::Attribute::DefaultValue, 1.0f);
    gamma_->set_role_data(module::Attribute::ToolTip, ui_text_.CS_MSG_CMS_SET_GAMMA_TIP);

    // Saturation slider

    saturation_ = add_float_attribute(
        ui_text_.SATURATION, ui_text_.SATURATION_SHORT, 1.0f, 0.0f, 10.0f, 0.05f);
    saturation_->set_redraw_viewport_on_change(true);
    saturation_->set_role_data(module::Attribute::ToolbarPosition, 4.2f);
    saturation_->set_role_data(module::Attribute::Activated, false);
    saturation_->set_role_data(module::Attribute::DefaultValue, 1.0f);
    saturation_->set_role_data(
        module::Attribute::ToolTip, ui_text_.CS_MSG_CMS_SET_SATURATION_TIP);

    make_attribute_visible_in_viewport_toolbar(exposure_);
    make_attribute_visible_in_viewport_toolbar(channel_);
    make_attribute_visible_in_viewport_toolbar(gamma_);
    make_attribute_visible_in_viewport_toolbar(saturation_);
}

utility::JsonStore OCIOColourPipeline::get_display_and_view_options_for_media(
    const utility::JsonStore &src_colour_mgmt_metadata) const {

    // The video render plugin needs to query the OCIO options available for
    // a given piece of media, so that they can be presented to the user independently
    // of the state of the OCIO plugin ...

    // Config has changed, so update views and displays
    std::vector<std::string> all_colourspaces;
    std::vector<std::string> displays;
    std::map<std::string, std::vector<std::string>> display_views;

    m_engine_.get_ocio_displays_view_colourspaces(
        src_colour_mgmt_metadata, all_colourspaces, displays, display_views);

    // Default display and view to current viewport selection
    std::string display = display_->value();
    std::string view    = view_->value();

    // Update with per config saved settings, if any
    stored_per_config_display_view(src_colour_mgmt_metadata, display, view);

    if (std::find(displays.begin(), displays.end(), display) == displays.end()) {
        display = detect_display(
            monitor_name_,
            monitor_model_,
            monitor_manufacturer_,
            monitor_serialNumber_,
            src_colour_mgmt_metadata);
    }

    if (std::find(displays.begin(), displays.end(), display) == displays.end()) {
        display = displays[0];
    }

    if (std::find(display_views[display].begin(), display_views[display].end(), view) ==
        display_views[display].end()) {
        view = view_for_source(src_colour_mgmt_metadata);
    }


    utility::JsonStore result;
    result["display"]         = display;
    result["display_options"] = displays;
    result["view"]            = view;
    for (const auto &p : display_views) {
        result["views_per_display"][p.first] = p.second;
    }

    return result;
}

void OCIOColourPipeline::populate_ui(const utility::JsonStore &src_colour_mgmt_metadata) {

    const std::string config_name = m_engine_.ocio_config_name(src_colour_mgmt_metadata);

    if (current_config_name_ != config_name || force_populate_ui_) {

        force_populate_ui_ = false;

        // Config has changed, so update views and displays
        std::vector<std::string> all_colourspaces;
        std::vector<std::string> displays;
        m_engine_.get_ocio_displays_view_colourspaces(
            src_colour_mgmt_metadata, all_colourspaces, displays, display_views_);

        source_colour_space_->set_role_data(
            module::Attribute::StringChoices, all_colourspaces, false);

        // Default display and view to current viewport selection
        std::string display = display_->value();
        std::string view    = view_->value();

        // Update with per config saved settings, if any
        stored_per_config_display_view(src_colour_mgmt_metadata, display, view);

        current_config_name_ = config_name;

        if (std::find(displays.begin(), displays.end(), display) == displays.end()) {
            display = detect_display(
                monitor_name_,
                monitor_model_,
                monitor_manufacturer_,
                monitor_serialNumber_,
                src_colour_mgmt_metadata);
        }

        if (std::find(displays.begin(), displays.end(), display) == displays.end()) {
            display = displays[0];
        }

        if (std::find(display_views_[display].begin(), display_views_[display].end(), view) ==
            display_views_[display].end()) {
            view = view_for_source(src_colour_mgmt_metadata);
        }

        display_->set_role_data(module::Attribute::StringChoices, displays, false);
        display_->set_value(display, false);

        view_->set_role_data(module::Attribute::StringChoices, display_views_[display], false);
        view_->set_value(view, false);

        update_untonemapped(src_colour_mgmt_metadata);

        // Note (Ted): Commenting out this line, because if view is set to
        // 'un-tone-mapped' because the current media is not colour-managed then
        // this is stored in the shared settings actor as the USER's chosen view
        // for this particular OCIO config, which we do not want.
        // synchronize_attribute(view_->uuid(), module::Attribute::Value, true);
    }
}

void OCIOColourPipeline::update_views(const std::string &new_display) {

    if (!current_source_uuid_)
        return;

    const std::vector<std::string> &new_views = display_views_[new_display];
    view_->set_role_data(module::Attribute::StringChoices, new_views, false);

    // Reset the view if no longer available under the new display
    if (std::find(new_views.begin(), new_views.end(), view_->value()) == new_views.end()) {
        view_->set_value(m_engine_.automatic_view(current_source_colour_mgmt_metadata_));
    }
}

void OCIOColourPipeline::report_monitor_icc_profiles_status() {

    utility::JsonStore profiles_status(nlohmann::json::array());
    for (const auto &status :
         m_engine_.monitor_icc_profiles_status(current_source_colour_mgmt_metadata_)) {
        profiles_status.push_back(
            {{"profile", status.profile},
             {"display", status.display},
             {"error", status.error}});
    }

    mail(
        global_ocio_controls_atom_v,
        m_engine_.ocio_config_path(current_source_colour_mgmt_metadata_),
        profiles_status)
        .send(global_controls_);
}

void OCIOColourPipeline::update_bypass(bool bypass) {

    // Just disable these settings when colour management is off.
    view_->set_role_data(module::Attribute::Enabled, !bypass, false);
    display_->set_role_data(module::Attribute::Enabled, !bypass, false);
}

void OCIOColourPipeline::update_untonemapped(
    const utility::JsonStore &src_colour_mgmt_metadata) {

    // Current media is locked to un-tone-mapped workflow
    const std::string untonemapped_view =
        src_colour_mgmt_metadata.get_or("untonemapped_view", std::string(""));
    const bool untonemapped_source =
        global_settings_.untonemapped_mode && !untonemapped_view.empty();
    source_colour_space_->set_role_data(
        module::Attribute::Enabled, !untonemapped_source, false);
    view_->set_role_data(module::Attribute::Enabled, !untonemapped_source, false);
    if (untonemapped_source) {
        view_->set_value(untonemapped_view, false);
    }
}

void OCIOColourPipeline::update_media_metadata(
    const utility::Uuid &media_uuid, const std::string &key, const std::string &val) {

    if (!media_uuid)
        return;

    try {
        scoped_actor sys{system()};

        // first, get to the session
        auto session = utility::request_receive<caf::actor>(
            *sys,
            system().registry().template get<caf::actor>(global_registry),
            session::session_atom_v);

        // get the session to search its playlists for the media source
        auto media_source_actor = utility::request_receive<caf::actor>(
            *sys, session, media::get_media_source_atom_v, media_uuid);

        if (media_source_actor) {
            std::ignore = utility::request_receive<bool>(
                *sys,
                media_source_actor,
                json_store::set_json_atom_v,
                utility::JsonStore(val),
                key);
        }

    } catch (std::exception &e) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, e.what());
    }
}

void OCIOColourPipeline::synchronize_attribute(const utility::Uuid &uuid, int role, bool ocio) {

    // Don't bother synchronizing anything beyond values
    if (role != (int)module::Attribute::Value)
        return;

    const auto attr = get_attribute(uuid);
    if (!attr)
        return;

    const auto title = attr->get_role_data<std::string>((int)module::Attribute::Title);
    const auto value = utility::JsonStore(attr->role_data_as_json(role));

    if (ocio) {
        mail(
            global_ocio_controls_atom_v,
            current_config_name_,
            title,
            role,
            value,
            window_id_,
            sync_with_others_)
            .send(global_controls_);
    } else {
        mail(global_ocio_controls_atom_v, title, role, value, window_id_, sync_with_others_)
            .send(global_controls_);
    }
}

void OCIOColourPipeline::reset() {

    channel_->set_value("RGB");
    exposure_->set_value(exposure_->get_role_data<float>(module::Attribute::DefaultValue));
    gamma_->set_value(gamma_->get_role_data<float>(module::Attribute::DefaultValue));
    saturation_->set_value(saturation_->get_role_data<float>(module::Attribute::DefaultValue));
}

std::string OCIOColourPipeline::detect_display(
    const std::string &name,
    const std::string &model,
    const std::string &manufacturer,
    const std::string &serialNumber,
    const utility::JsonStore &meta) const {

    std::string detected_display = m_engine_.default_display(meta);

    if (meta.get_or("viewing_rules", false)) {

        try {

            auto hook = system().registry().template get<caf::actor>(media_hook_registry);

            if (hook) {
                caf::scoped_actor sys(system());
                const std::string display = utility::request_receive<std::string>(
                    *sys,
                    hook,
                    media_hook::detect_display_atom_v,
                    name,
                    model,
                    manufacturer,
                    serialNumber,
                    meta);
                if (!display.empty()) {
                    detected_display = display;
                }
            }

        } catch (std::exception &e) {
            spdlog::warn("{} {}", __PRETTY_FUNCTION__, e.what());
        }
    }

    return detected_display;
}

XSTUDIO_PLUGIN_DECLARE_BEGIN()

XSTUDIO_REGISTER_PLUGIN(
    OCIOColourPipeline,
    PLUGIN_UUID,
    OCIOColourPipeline,
    plugin_manager::PluginFlags::PF_COLOUR_MANAGEMENT,
    false,
    Remi Achard & Ted Waine,
    OCIO (v2) Colour Management Plugin for xStudio,
    1.0.0)

XSTUDIO_PLUGIN_DECLARE_END()
