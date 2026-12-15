// SPDX-License-Identifier: Apache-2.0
#include <algorithm>
#include <filesystem>

#include <caf/actor_registry.hpp>

#include <OpenColorIO/OpenColorIO.h> //NOLINT

#include "ocio_shared_settings.hpp"

#include "xstudio/utility/string_helpers.hpp"
#include "xstudio/utility/helpers.hpp"

using namespace xstudio::colour_pipeline;
using namespace xstudio;

namespace fs = std::filesystem;

namespace OCIO = OCIO_NAMESPACE;

namespace {

// File path preferences may hold a file:// URI, convert it to a posix path
std::string to_posix_path(const std::string &path) {
    if (path.find("file") == 0) {
        // looks like a uri - convert
        auto uri = caf::make_uri(path);
        if (uri) {
            return utility::uri_to_posix_path(*uri);
        }

        // caf::make_uri rejects some URIs the file browser produces (with
        // unencoded apostrophes for example), strip the scheme and authority
        if (path.find("file://") == 0) {
            const auto slash = path.find('/', 7);
            if (slash != std::string::npos) {
                return utility::forward_remap_file_path(
                    utility::uri_decode(path.substr(slash)));
            }
        }
    }
    return path;
}

// ICC profiles the operating system associates with the attached monitors,
// without duplicates. OCIO only reports them on macOS and Windows.
std::vector<std::string> system_monitor_icc_profiles() {

    std::vector<std::string> paths;

    try {
        const auto monitors = OCIO::SystemMonitors::Get();
        for (size_t i = 0; monitors && i < monitors->getNumMonitors(); ++i) {
            const char *path = monitors->getProfileFilepath(i);
            if (path && *path && std::find(paths.begin(), paths.end(), path) == paths.end()) {
                paths.emplace_back(path);
            }
        }
    } catch (const std::exception &e) {
        spdlog::warn("Failed to query the monitor ICC profiles: {}", e.what());
    }

    return paths;
}

} // anonymous namespace

void xstudio::colour_pipeline::from_json(const nlohmann::json &j, OCIOGlobalData &d) {

    j.at("colour_bypass").get_to(d.colour_bypass);
    j.at("global_view").get_to(d.global_view);
    j.at("untonemapped_mode").get_to(d.untonemapped_mode);
    j.at("apply_saturation_after_lut").get_to(d.apply_saturation_after_lut);
    j.at("default_config").get_to(d.default_config);
    j.at("preferred_config_version").get_to(d.preferred_config_version);
    j.at("monitor_icc_profiles").get_to(d.monitor_icc_profiles);
}

void xstudio::colour_pipeline::to_json(nlohmann::json &j, const OCIOGlobalData &d) {

    j["colour_bypass"]              = d.colour_bypass;
    j["global_view"]                = d.global_view;
    j["untonemapped_mode"]          = d.untonemapped_mode;
    j["apply_saturation_after_lut"] = d.apply_saturation_after_lut;
    j["default_config"]             = d.default_config;
    j["preferred_config_version"]   = d.preferred_config_version;
    j["monitor_icc_profiles"]       = d.monitor_icc_profiles;
}

OCIOGlobalControls::OCIOGlobalControls(
    caf::actor_config &cfg, const utility::JsonStore &init_settings)
    : StandardPlugin(cfg, "OCIOGlobalControls", init_settings) {

    system().registry().put(OCIOGlobalControls::NAME(), this);

    // make sure we get cleaned up when the global actor exits
    link_to(system().registry().template get<caf::actor>(global_registry));

    // Colour bypass

    colour_bypass_ = add_boolean_attribute(ui_text_.CMS_OFF, ui_text_.CMS_OFF_SHORT, false);
    colour_bypass_->set_redraw_viewport_on_change(true);
    colour_bypass_->set_role_data(
        module::Attribute::UIDataModels, nlohmann::json{"colour_pipe_attributes"});
    // colour_bypass_->set_role_data(module::Attribute::Enabled, false);
    colour_bypass_->set_role_data(module::Attribute::ToolTip, ui_text_.CS_BYPASS_TOOLTIP);
    // 'colour bypass' is a global setting.
    colour_bypass_->set_role_data(
        module::Attribute::UuidRole, utility::Uuid("222902ee-167b-4c74-91aa-04eb74fd4357"));

    // View mode

    global_view_ =
        add_boolean_attribute(ui_text_.GLOBAL_VIEW, ui_text_.GLOBAL_VIEW_SHORT, true);
    global_view_->set_redraw_viewport_on_change(true);
    global_view_->set_role_data(
        module::Attribute::UIDataModels, nlohmann::json{"colour_pipe_attributes"});
    global_view_->set_role_data(module::Attribute::ToolTip, ui_text_.GLOBAL_VIEW_TOOLTIP);
    global_view_->set_preference_path("/plugin/colour_pipeline/ocio/global_view_mode");

    // Un-tone-mapped mode

    untonemapped_mode_ =
        add_boolean_attribute(ui_text_.UTM_MODE, ui_text_.UTM_MODE_SHORT, true);
    untonemapped_mode_->set_redraw_viewport_on_change(true);
    untonemapped_mode_->set_role_data(
        module::Attribute::UIDataModels, nlohmann::json{"colour_pipe_attributes"});
    untonemapped_mode_->set_role_data(module::Attribute::ToolTip, ui_text_.UTM_MODE_TOOLTIP);
    untonemapped_mode_->set_preference_path("/plugin/colour_pipeline/ocio/untonemapped_mode");

    // Viewport saturation order
    apply_saturation_after_lut_ =
        add_boolean_attribute(ui_text_.SAT_ORDER, ui_text_.SAT_ORDER_SHORT, false);
    apply_saturation_after_lut_->set_redraw_viewport_on_change(true);
    apply_saturation_after_lut_->set_role_data(
        module::Attribute::UIDataModels, nlohmann::json{"colour_pipe_attributes"});
    apply_saturation_after_lut_->set_role_data(
        module::Attribute::ToolTip, ui_text_.SAT_ORDER_TOOLTIP);
    apply_saturation_after_lut_->set_preference_path(
        "/plugin/colour_pipeline/ocio/apply_saturation_after_lut");

    // this attr is used to store the display/view that the user has selected
    // so the settings can be restored between xstudio instances
    user_view_display_settings_attr_ = add_attribute("User OCIO Settings");
    user_view_display_settings_attr_->set_preference_path(
        "/plugin/colour_pipeline/ocio/user_ocio_settings");

    // Plugin global preferences

    auto prefs = global_store::GlobalStoreHelper(system());

    // For visibility, show the current OCIO environment variable in the preferences
    auto ocio = utility::get_env("OCIO");
    prefs.set(
        ocio ? *ocio : "OCIO env var is not set",
        "/plugin/colour_pipeline/ocio/ocio_env_var/value");

    // Likewise, show the version of the OCIO library xStudio was compiled against
    prefs.set(
        std::string(OCIO_VERSION), "/plugin/colour_pipeline/ocio/ocio_library_version/value");

    // Expose list of available configs builtin to OCIO or shipped with xStudio
    utility::JsonStore config_options =
        prefs.get("/plugin/colour_pipeline/ocio/default_ocio_config/options");

    if (!config_options.is_array() || !config_options.size()) {
        config_options = nlohmann::json::array();
    }

    // 1. Add configs shipped as part of xStudio install
    const std::string ocio_configs_dir = utility::xstudio_resources_dir("ocio-configs");
    for (auto const &dir_entry : fs::directory_iterator{ocio_configs_dir}) {
        if (dir_entry.path().extension() == ".ocio") {
            config_options.push_back(dir_entry.path().filename());
            builting_config_name_to_ui_name_[dir_entry.path().filename().string()] =
                dir_entry.path().string();
        }
    }

    // 2. Add OCIO builtin configs, note that this list is queried at runtime
    // as it depends on the OCIO library version used to compile xStudio.

#if OCIO_VERSION_HEX >= 0x02020100
    try {
        const auto &built_in_cfg_reg = OCIO::BuiltinConfigRegistry::Get();
        for (size_t i = 0; i < built_in_cfg_reg.getNumBuiltinConfigs(); ++i) {
            const auto config_name    = built_in_cfg_reg.getBuiltinConfigName(i);
            const auto config_ui_name = built_in_cfg_reg.getBuiltinConfigUIName(i);

            // Only expose the recommended configs and ignore legacy versions
            if (built_in_cfg_reg.isBuiltinConfigRecommended(i)) {
                // For now use a simple logic where the default is the first item
                // of the choice list, this will pick our xstudio custom config.
                // TODO: deprecated, switch to ResolveConfigPath("ocio://default") in OCIO 2.3
                // if (config_name == built_in_cfg_reg.getDefaultBuiltinConfigName()) {
                //     default_cfg_ui_name = config_ui_name;
                // }
                config_options.push_back(config_ui_name);
                builting_config_name_to_ui_name_[config_ui_name] = config_name;
            }
        }
    } catch (std::exception &e) {
        spdlog::warn("Error loading built-in OCIO configs {}", e.what());
    }
#endif

    // 3. Custom option that allow the file browser option (always last)

    config_options.push_back("Custom");
    builting_config_name_to_ui_name_["Custom"] = "";

    /*if (!default_config.value_.is_string() ||
        default_config.value_.get<std::string>() == "" && !default_config.options_.empty()) {
        default_config.value_         = default_config.options_[0];
        default_config.default_value_ = default_config.options_[0];
    }*/
    prefs.set(config_options, "/plugin/colour_pipeline/ocio/default_ocio_config/options");

    // These attributes will track the respective preferences
    default_ocio_config_ = add_string_attribute("Default OCIO", "Default OCIO", "");
    default_ocio_config_->set_preference_path(
        "/plugin/colour_pipeline/ocio/default_ocio_config");

    prefs.set(
        default_config_enabled() ? "multichoice string" : "read only string",
        "/plugin/colour_pipeline/ocio/default_ocio_config/datatype");

    custom_ocio_config_ = add_string_attribute("Custom OCIO", "Custom OCIO", "");
    custom_ocio_config_->set_preference_path("/plugin/colour_pipeline/ocio/custom_ocio_config");

    prefs.set(
        custom_config_enabled() ? "file path" : "read only file path",
        "/plugin/colour_pipeline/ocio/custom_ocio_config/datatype");

    preferred_config_version_ = add_string_attribute(
        "Preferred OCIO config version", "Preferred OCIO config version", "");
    preferred_config_version_->set_preference_path(
        "/plugin/colour_pipeline/ocio/preferred_config_version");

    monitor_icc_profile_ =
        add_string_attribute("Monitor ICC Profile", "Monitor ICC Profile", "");
    monitor_icc_profile_->set_preference_path(
        "/plugin/colour_pipeline/ocio/monitor_icc_profile");

    // ICC profiles of the attached monitors, used to instantiate OCIO virtual
    // displays unless the user names a profile in the preferences
    system_monitor_icc_profiles_ = system_monitor_icc_profiles();
    for (const auto &profile : system_monitor_icc_profiles_) {
        spdlog::info("Monitor ICC profile reported by the operating system: {}", profile);
    }
    monitor_icc_profiles_ = system_monitor_icc_profiles_;

    // we need to call this base class method before calling insert_menu_item
    make_behavior();

    insert_menu_item("main menu bar", ui_text_.CMS_OFF, "Colour", 1.0f, colour_bypass_, false);
    insert_menu_item(
        "main menu bar", ui_text_.GLOBAL_VIEW, "Colour", 2.0f, global_view_, false);
    insert_menu_item(
        "main menu bar", ui_text_.UTM_MODE, "Colour", 2.0f, untonemapped_mode_, false);
    insert_menu_item(
        "main menu bar",
        ui_text_.SAT_ORDER,
        "Colour",
        3.0f,
        apply_saturation_after_lut_,
        false);

    // make sure the colour menu appears in the right place in the main menu bar.
    set_submenu_position_in_parent("main menu bar", "Colour", 30.0f);

    ui_initialized_ = true;

    // the user_view_display_settings_ attr should be updated from the preferences
    // store at this point
    user_view_display_settings_ =
        user_view_display_settings_attr_->role_data_as_json(module::Attribute::Value);

    // The monitor ICC profile preference value has been loaded at this point,
    // only report problems with it in the log
    apply_monitor_icc_profile(false);

    synchronize_attributes();
    connect_to_ui();

    // In order to inject a menu item into the media list context menu, we need to
    // do this on the QML side. Since there are multiple instances of the
    // OCIOColourPipeline (one for each viewport), we need to use the
    // reguster_singleton_qml mechanism to ensure that we only register the menu item once.
    /*register_singleton_qml(
        R"(
            import OCIOPlugin 1.0
            OCIOMediaListMenuItems {}
        )");*/
}

void OCIOGlobalControls::on_exit() {
    system().registry().erase(OCIOGlobalControls::NAME());
    watchers_.clear();
}

caf::message_handler OCIOGlobalControls::message_handler_extensions() {

    return caf::message_handler(
               {[=](connect_to_viewport_atom,
                    const std::string &viewport_name,
                    const std::string &viewport_toolbar_name,
                    bool connect,
                    caf::actor vp) {
                    connect_to_viewport(viewport_name, viewport_toolbar_name, connect, vp);
                },
                // TODO: Most likely need more fine grained control over what's linked
                // or not between the different viewports, maybe a way to allow user
                // to override the default linking behaviour per attribute and set which
                // viewport is the reference. This handler would then accept optionaly
                // the list of attributes to synchronize.
                [=](global_ocio_controls_atom, caf::actor watcher) {
                    monitor(watcher, [this, addr = watcher.address()](const error &) {
                        auto p = watchers_.begin();
                        while (p != watchers_.end()) {
                            if (addr == *p)
                                p = watchers_.erase(p);
                            else
                                p++;
                        }
                    });

                    watchers_.push_back(watcher);
                    mail(global_ocio_controls_atom_v, settings_json()).send(watcher);
                },
                // Allow new viewport to query the last Display/View settings for
                // a given config
                [=](global_ocio_controls_atom atom,
                    const std::string &ocio_config,
                    const std::string &window_id) -> utility::JsonStore {
                    utility::JsonStore res;

                    if (user_view_display_settings_.contains(ocio_config)) {

                        const auto &ds = user_view_display_settings_[ocio_config];

                        // N.B. View is the same for all viewers (for a given ocio_config)
                        // but Display is independent per window_id
                        if (ds.contains("View")) {
                            res["View"] = ds["View"];
                        }
                        if (ds.contains(window_id) && ds[window_id].contains("Display")) {
                            res["Display"] = ds[window_id]["Display"];
                        } else if (
                            window_id.find("xstudio_quickview_window") != std::string::npos) {

                            // special case - a quickview window wants to set its
                            // display but no quickview has been set-up before for
                            // the current ocio_config so we fallback to the main window display
                            if (ds.contains("xstudio_main_window") &&
                                ds["xstudio_main_window"].contains("Display")) {
                                res["Display"] = ds["xstudio_main_window"]["Display"];
                            }
                        }
                        return res;
                    }
                    return utility::JsonStore();
                },
                // Delayed notification of a monitor ICC profile preference change
                [=](global_ocio_controls_atom,
                    const utility::Uuid &attr_uuid,
                    const int change_count) {
                    // ignore it if the preference changed again in the meantime
                    if (attr_uuid == monitor_icc_profile_->uuid() &&
                        change_count == monitor_icc_profile_changes_) {
                        apply_monitor_icc_profile(true);
                        synchronize_attributes();
                    }
                },
                // Status of the monitor ICC profiles reported by a colour pipeline
                // for the OCIO config used by the media on screen
                [=](global_ocio_controls_atom,
                    const std::string &ocio_config,
                    const utility::JsonStore &profiles_status) {
                    // only the first report about the profile set by the user matters
                    if (pending_monitor_icc_profile_.empty())
                        return;

                    for (const auto &status : profiles_status) {
                        if (status.value("profile", std::string()) !=
                            pending_monitor_icc_profile_)
                            continue;

                        if (status.value("display", std::string()).empty()) {
                            std::string error = status.value("error", std::string());
                            if (!error.empty() && error.back() != '.')
                                error += ".";
                            monitor_icc_profile_error(
                                fmt::format(
                                    "The ICC profile {} could not be added to the Display "
                                    "menu for the OCIO config {} used by the media on "
                                    "screen: {}",
                                    pending_monitor_icc_profile_,
                                    ocio_config,
                                    error),
                                true);
                        }
                        pending_monitor_icc_profile_.clear();
                        break;
                    }
                },
                [=](global_ocio_controls_atom atom,
                    const std::string &attr_title,
                    const int attr_role,
                    const utility::JsonStore &attr_value,
                    const std::string &window_id,
                    const bool sync_with_others) {
                    if (sync_with_others) {
                        for (auto &watcher : watchers_) {
                            if (watcher != current_sender()) {
                                mail(atom, attr_title, attr_role, attr_value, window_id)
                                    .send(watcher);
                            }
                        }
                    }
                },
                [=](global_ocio_controls_atom atom,
                    const std::string &ocio_config,
                    const std::string &attr_title,
                    const int attr_role,
                    const utility::JsonStore &attr_value,
                    const std::string &window_id,
                    const bool sync_with_others) {
                    // we need to store Display and View (per OCIO config) between
                    // xstudio sessions. This attribute has a preference path so
                    // it's value is written (and retrieved from) user prefs.
                    // Note Display is independent for xstudio window ids, but
                    // View is the same across all windows
                    if (attr_title == "Display") {
                        user_view_display_settings_[ocio_config][window_id][attr_title] =
                            attr_value;
                        user_view_display_settings_attr_->set_role_data(
                            module::Attribute::Value, user_view_display_settings_, false);
                    } else if (attr_title == "View" && sync_with_others) {
                        user_view_display_settings_[ocio_config][attr_title] = attr_value;
                        user_view_display_settings_attr_->set_role_data(
                            module::Attribute::Value, user_view_display_settings_, false);
                    }

                    if (sync_with_others) {
                        for (auto &watcher : watchers_) {
                            if (watcher != current_sender()) {
                                mail(
                                    atom,
                                    ocio_config,
                                    attr_title,
                                    attr_role,
                                    attr_value,
                                    window_id)
                                    .send(watcher);
                            }
                        }
                    }
                }})
        .or_else(StandardPlugin::message_handler_extensions());
}

void OCIOGlobalControls::connect_to_viewport(
    const std::string &viewport_name,
    const std::string &viewport_toolbar_name,
    bool connect,
    caf::actor viewport) {

    Module::connect_to_viewport(viewport_name, viewport_toolbar_name, connect, viewport);
}

void OCIOGlobalControls::attribute_changed(
    const utility::Uuid &attribute_uuid, const int role) {

    if (!ui_initialized_)
        return;

    if (attribute_uuid == default_ocio_config_->uuid()) {
        auto prefs = global_store::GlobalStoreHelper(system());
        // modify the data type
        prefs.set(
            custom_config_enabled() ? "file path" : "read only file path",
            "/plugin/colour_pipeline/ocio/custom_ocio_config/datatype");
    } else if (
        attribute_uuid == monitor_icc_profile_->uuid() && role == module::Attribute::Value) {
        // The preference field is updated on every key stroke, wait for the
        // value to settle before using it
        anon_mail(global_ocio_controls_atom_v, attribute_uuid, ++monitor_icc_profile_changes_)
            .delay(std::chrono::seconds(1))
            .send(this);
        return;
    }

    synchronize_attributes();
}

bool OCIOGlobalControls::default_config_enabled() {
    char *ocio_env_var = std::getenv("OCIO");
    return !(ocio_env_var && *ocio_env_var);
}

bool OCIOGlobalControls::custom_config_enabled() {
    return default_config_enabled() && default_ocio_config_->value() == "Custom";
}

std::string OCIOGlobalControls::default_ocio_config() {

    // Logic to get the default OCIO config from user preferences
    // 1. if OCIO env var is set, we always use that and ignore user prefs
    // 2. else check if user OCIO config is set and if it is on-disk use it
    // 3. else pick selected built-in fallback config from the list

    char *ocio_env_var = std::getenv("OCIO");
    if (ocio_env_var && ocio_env_var[0]) {
        return ocio_env_var;
    }

    std::string config_path = custom_ocio_config_->value();
    if (custom_config_enabled() && !config_path.empty() &&
        bad_configs_.find(config_path) == bad_configs_.end()) {

        config_path = to_posix_path(config_path);

        if (fs::exists(config_path)) {
            return config_path;
        } else {
            spdlog::warn(
                "User OpenColorIO config \"{}\" is not a valid file path.",
                custom_ocio_config_->value());
            bad_configs_.insert(custom_ocio_config_->value());
        }
    }

    std::string builtin_config = default_ocio_config_->value();
    if (!custom_config_enabled() && builting_config_name_to_ui_name_.count(builtin_config)) {
        return builting_config_name_to_ui_name_.at(builtin_config);
    }

    return "";
}

void OCIOGlobalControls::apply_monitor_icc_profile(const bool user_change) {

    // A profile set in the user preferences overrides the ones reported by
    // the operating system
    monitor_icc_profiles_ = system_monitor_icc_profiles_;
    pending_monitor_icc_profile_.clear();

    const std::string profile = monitor_icc_profile_->value();
    if (profile.empty())
        return;

    const std::string profile_path = to_posix_path(profile);

    std::error_code ec;
    if (!fs::is_regular_file(profile_path, ec)) {
        monitor_icc_profile_error(
            fmt::format(
                "The ICC profile {} cannot be used, the file was not found.", profile_path),
            user_change);
        return;
    }

    // Checks that do not depend on the OCIO config, the colour pipelines
    // report on the virtual display instantiation itself
    try {
        auto file_transform = OCIO::FileTransform::Create();
        file_transform->setSrc(profile_path.c_str());
        OCIO::Config::CreateRaw()->getProcessor(file_transform);
    } catch (const std::exception &e) {
        // OCIO's first line is generic, the useful reason is on the last non-empty line.
        std::string error;
        for (const auto &line : utility::split(e.what(), '\n')) {
            const auto trimmed = utility::trim(line);
            if (!trimmed.empty()) {
                error = trimmed;
            }
        }
        monitor_icc_profile_error(
            fmt::format(
                "The ICC profile {} cannot be read by OpenColorIO, which only supports "
                "matrix/TRC profiles: {}",
                profile_path,
                error),
            user_change);
        return;
    }

    monitor_icc_profiles_ = {profile_path};
    if (user_change) {
        pending_monitor_icc_profile_ = profile_path;
    }
}

void OCIOGlobalControls::monitor_icc_profile_error(
    const std::string &message, const bool show_popup) {

    // Always log, headless sessions have no UI
    spdlog::warn("{}", message);

    if (show_popup) {
        auto studio = system().registry().template get<caf::actor>(studio_registry);
        if (studio) {
            anon_mail(
                ui::show_message_box_atom_v,
                std::string("Monitor ICC Profile"),
                message,
                true,
                0)
                .send(studio);
        }
    }
}

utility::JsonStore OCIOGlobalControls::settings_json() {

    utility::JsonStore j;
    j["colour_bypass"]              = colour_bypass_->value();
    j["global_view"]                = global_view_->value();
    j["untonemapped_mode"]          = untonemapped_mode_->value();
    j["apply_saturation_after_lut"] = apply_saturation_after_lut_->value();
    j["default_config"]             = default_ocio_config();
    j["preferred_config_version"]   = preferred_config_version_->value();
    j["monitor_icc_profiles"]       = monitor_icc_profiles_;
    return j;
}

void OCIOGlobalControls::synchronize_attributes() {

    for (auto &watcher : watchers_) {
        mail(global_ocio_controls_atom_v, settings_json()).send(watcher);
    }
}