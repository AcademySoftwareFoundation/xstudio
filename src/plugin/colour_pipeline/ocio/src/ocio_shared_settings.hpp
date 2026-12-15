// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "xstudio/plugin_manager/plugin_base.hpp"
#include "ui_text.hpp"

namespace xstudio::colour_pipeline {

/* OCIOGlobalData is used for communications to OCIOPlugin(s). */
struct OCIOGlobalData {
    bool colour_bypass{false};
    bool global_view{true};
    bool untonemapped_mode{true};
    bool apply_saturation_after_lut{false};
    std::string default_config;
    std::string preferred_config_version;
    std::vector<std::string> monitor_icc_profiles;

    bool operator==(const OCIOGlobalData &other) const {
        return colour_bypass == other.colour_bypass and global_view == other.global_view and
               untonemapped_mode == other.untonemapped_mode and
               apply_saturation_after_lut == other.apply_saturation_after_lut and
               default_config == other.default_config and
               preferred_config_version == other.preferred_config_version and
               monitor_icc_profiles == other.monitor_icc_profiles;
    }

    bool operator!=(const OCIOGlobalData &other) const { return not(*this == other); }
};

void from_json(const nlohmann::json &j, OCIOGlobalData &d);
void to_json(nlohmann::json &j, const OCIOGlobalData &d);

/*  OCIOGlobalControls provides application wide colour management settings
    and facilitate cross viewport settings synchronization.

    It is instanciated once for the whole application.
*/
class OCIOGlobalControls : public plugin::StandardPlugin {

  public:
    explicit OCIOGlobalControls(
        caf::actor_config &cfg, const utility::JsonStore &init_settings);

    void attribute_changed(const utility::Uuid &attribute_uuid, const int role) override;

    caf::message_handler message_handler_extensions() override;

    void on_exit() override;

    void connect_to_viewport(
        const std::string &viewport_name,
        const std::string &viewport_toolbar_name,
        bool connect,
        caf::actor viewport) override;

    inline static std::string NAME() { return "OCIO_GLOBAL_CONTROLS"; }

  private:
    bool default_config_enabled();

    bool custom_config_enabled();

    std::string default_ocio_config();

    void apply_monitor_icc_profile(const bool user_change);

    void monitor_icc_profile_error(const std::string &message, const bool show_popup);

    utility::JsonStore settings_json();

    void synchronize_attributes();

  private:
    UiText ui_text_;
    bool ui_initialized_{false};

    // General settings
    module::BooleanAttribute *colour_bypass_;
    module::BooleanAttribute *global_view_;
    module::BooleanAttribute *untonemapped_mode_;
    module::BooleanAttribute *apply_saturation_after_lut_;
    module::Attribute *user_view_display_settings_attr_;
    module::StringAttribute *custom_ocio_config_;
    module::StringAttribute *default_ocio_config_;
    module::StringAttribute *preferred_config_version_;
    module::StringAttribute *monitor_icc_profile_;

    utility::JsonStore user_view_display_settings_;

    std::vector<caf::actor> watchers_;
    std::set<std::string> bad_configs_;
    std::vector<std::string> system_monitor_icc_profiles_;

    // Effective list of monitor ICC profiles sent to the colour pipelines
    std::vector<std::string> monitor_icc_profiles_;
    // Counts the changes of the monitor ICC profile preference, to only apply
    // the last of a quick series of changes (typing in the preference field)
    int monitor_icc_profile_changes_{0};
    // Profile set by the user that the colour pipelines have not reported on yet
    std::string pending_monitor_icc_profile_;
    std::map<std::string, std::string> builting_config_name_to_ui_name_;
};

} // namespace xstudio::colour_pipeline
