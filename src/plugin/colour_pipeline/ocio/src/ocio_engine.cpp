// SPDX-License-Identifier: Apache-2.0
#include "ocio_engine.hpp"

#include "xstudio/utility/helpers.hpp"
#include "xstudio/utility/string_helpers.hpp"
#include "xstudio/ui/opengl/shader_program_base.hpp"
#include "xstudio/thumbnail/thumbnail.hpp"

#include "shaders.hpp"
#include "ocio_shader.hpp"

using namespace xstudio::colour_pipeline;
using namespace xstudio::colour_pipeline::ocio;
using namespace xstudio;


namespace {
const static utility::Uuid PLUGIN_UUID{"b39d1e3d-58f8-475f-82c1-081a048df705"};


struct ShaderDescriptor {
    ShaderBuilder shader_builder;
    std::mutex mutex;
};
typedef std::shared_ptr<ShaderDescriptor> ShaderDescriptorPtr;

// Every OCIOEngine instance hits the same problems with the same config, so
// only report each of them once per process.
template <typename... Args> void warn_once(fmt::format_string<Args...> format, Args &&...args) {
    static std::mutex mutex;
    static std::set<std::string> reported;

    const std::string message = fmt::format(format, std::forward<Args>(args)...);

    std::scoped_lock lock(mutex);
    if (reported.insert(message).second) {
        spdlog::warn("{}", message);
    }
}

// OCIO's ICC parser is not public, get the profile description (the name
// OCIO gives to an instantiated display) by instantiating it on a raw config.
std::string icc_profile_description(const std::string &profile) {
    OCIO::ConfigRcPtr config = OCIO::Config::CreateRaw()->createEditableCopy();
    config->clearDisplays();
    config->addVirtualDisplayView("Raw", "", "raw", "", "", "");
    config->instantiateDisplayFromICCProfile(profile.c_str());

    return config->getNumDisplaysAll() > 0 ? config->getDisplayAll(0) : "";
}

// Name of the display instantiated from an ICC profile, unique among the
// displays, colour spaces and named transforms of the config.
std::string icc_display_name(
    const OCIO::ConstConfigRcPtr &config,
    const std::string &description,
    const std::string &profile) {

    // Active displays are a comma (or colon) separated list, a display with
    // either in its name could never be made active.
    std::string label;
    for (const char c : description) {
        if (c == ',' || c == ':' || std::isspace(static_cast<unsigned char>(c))) {
            if (!label.empty() && label.back() != ' ')
                label += ' ';
        } else {
            label += c;
        }
    }
    if (!label.empty() && label.back() == ' ')
        label.pop_back();
    if (label.empty())
        label = fs::path(profile).stem().string();

    std::set<std::string> displays;
    for (int i = 0; i < config->getNumDisplaysAll(); ++i) {
        displays.insert(utility::to_lower(config->getDisplayAll(i)));
    }

    // getColorSpace() also resolves roles and aliases
    const auto in_use = [&](const std::string &name) {
        return displays.count(utility::to_lower(name)) || config->getColorSpace(name.c_str()) ||
               config->getNamedTransform(name.c_str());
    };

    std::string name = fmt::format("{} (ICC)", label);
    for (int i = 2; in_use(name); ++i) {
        name = fmt::format("{} (ICC {})", label, i);
    }

    return name;
}

} // anonymous namespace

ColourOperationDataPtr OCIOEngine::linearise_op_data(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const bool untonemapped_mode,
    const bool bypass) {

    auto data = std::make_shared<ColourOperationData>("OCIO Linearise OP");

    OCIO::ConstConfigRcPtr config = get_ocio_config(src_colour_mgmt_metadata);
    OCIO::ContextRcPtr context    = setup_ocio_context(src_colour_mgmt_metadata);
    OCIO::TransformRcPtr transform =
        source_transform(src_colour_mgmt_metadata, untonemapped_mode, bypass);

    auto shader_builder = ShaderBuilder()
                              .setConfig(config)
                              .setContext(context)
                              .setTransform(transform)
                              .setLanguage(OCIO::GPU_LANGUAGE_GLSL_4_0)
                              .setFunctionName("OCIOLinearise")
                              .setResourcePrefix("to_linear_");

    std::string shader_text = xstudio::utility::replace_once(
        ShaderTemplates::OCIO_linearise, "//OCIOLinearise", shader_builder.getShaderText());

    shader_builder.setupTextures(data);

    data->shader_ =
        std::make_shared<ui::opengl::OpenGLShader>(utility::Uuid::generate(), shader_text);

    data->set_cache_id(to_string(PLUGIN_UUID) + shader_builder.getCacheString());

    return data;
}

ColourOperationDataPtr OCIOEngine::linear_to_display_op_data(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const std::string &display,
    const std::string &view,
    const bool bypass) {

    auto data = std::make_shared<ColourOperationData>(ColourOperationData("OCIO Display OP"));

    OCIO::ConstConfigRcPtr config = get_ocio_config(src_colour_mgmt_metadata);
    OCIO::ContextRcPtr context    = setup_ocio_context(src_colour_mgmt_metadata);
    OCIO::TransformRcPtr transform =
        display_transform(src_colour_mgmt_metadata, display, view, bypass);

    // CDLs will be turned into uniform baked transforms in the generated shader.
    DynamicCDLMap cdls;
    if (src_colour_mgmt_metadata.contains("dynamic_cdl")) {
        if (src_colour_mgmt_metadata["dynamic_cdl"].is_object()) {
            for (auto &item : src_colour_mgmt_metadata["dynamic_cdl"].items()) {
                const std::string xstudio_name = fmt::format("xstudio_cdl_{}", item.key());
                cdls[xstudio_name].look_name   = item.key();
                cdls[xstudio_name].file_name   = item.value();
            }
        } else {
            spdlog::warn(
                "OCIOEngine: 'dynamic_cdl' should be a dictionary, got {} instead",
                src_colour_mgmt_metadata["dynamic_cdl"].dump(2));
        }
    }

    // CDL dynamic patching can use different methods.
    const std::string dynamic_cdl_mode =
        src_colour_mgmt_metadata.get_or("dynamic_cdl_mode", std::string("config"));
    ShaderBuilder::DynamicCDLMode cdl_mode = dynamic_cdl_mode == "config"
                                                 ? ShaderBuilder::DynamicCDLMode::Config
                                                 : ShaderBuilder::DynamicCDLMode::Processor;

    auto shader_builder = ShaderBuilder()
                              .setConfig(config)
                              .setContext(context)
                              .setDynamicCDLs(cdls)
                              .setDynamicCDLMode(cdl_mode)
                              .setTransform(transform)
                              .setLanguage(OCIO::GPU_LANGUAGE_GLSL_4_0)
                              .setFunctionName("OCIODisplay")
                              .setResourcePrefix("to_display_");

    std::string shader_text = xstudio::utility::replace_once(
        ShaderTemplates::OCIO_display, "//OCIODisplay", shader_builder.getShaderText());

    shader_builder.setupTextures(data);

    data->shader_ =
        std::make_shared<ui::opengl::OpenGLShader>(utility::Uuid::generate(), shader_text);

    // Store ShaderBuilder for later use during uniform binding / update.
    auto desc            = std::make_shared<ShaderDescriptor>();
    desc->shader_builder = shader_builder;
    data->user_data_     = desc;

    // Cache ID needs to contain the shot specific grades as the shader
    // will be identical otherwise and individual shots won't get proper
    // grades applied.
    data->set_cache_id(to_string(PLUGIN_UUID) + shader_builder.getCacheString());

    return data;
}

thumbnail::ThumbnailBufferPtr OCIOEngine::process_thumbnail(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const thumbnail::ThumbnailBufferPtr &buf,
    const std::string &display,
    const std::string &view,
    const bool untonemapped_mode) {

    if (buf->format() != thumbnail::TF_RGBF96) {
        throw std::runtime_error(
            "OCIOEngine: Invalid thumbnail buffer type, expects TF_RGBF96");
    }

    // Create to_lin and to_display processors and concatenate them

    const auto &ocio_config = get_ocio_config(src_colour_mgmt_metadata);

    std::string _display = display;
    std::string _view    = view;
    // Fill display and view INDEPENDENTLY. The dedicated 'thumbnail_processor'
    // OCIO instance is never attached to a viewport/media source, so its Display
    // attribute is empty; the old combined `display.empty() or view.empty()`
    // check then reset _view to the config default view (e.g. Client-look),
    // double-grading raw / display-referred media in thumbnails. Only fill in a
    // value that is actually empty so a valid caller-supplied view survives.
    if (_display.empty())
        _display = ocio_config->getDefaultDisplay();
    if (_view.empty())
        _view = ocio_config->getDefaultView(_display.c_str());

    auto to_lin_group =
        make_to_lin_processor(src_colour_mgmt_metadata, _view, untonemapped_mode, false)
            ->createGroupTransform();
    auto to_display_group =
        make_display_processor(src_colour_mgmt_metadata, _display, _view, false)
            ->createGroupTransform();

    OCIO::GroupTransformRcPtr concat_group = OCIO::GroupTransform::Create();
    concat_group->appendTransform(to_lin_group);
    concat_group->appendTransform(to_display_group);

    auto cpu_proc =
        ocio_config->getProcessor(concat_group)
            ->getOptimizedCPUProcessor(
                OCIO::BIT_DEPTH_F32, OCIO::BIT_DEPTH_UINT8, OCIO::OPTIMIZATION_DEFAULT);

    auto thumb = std::make_shared<thumbnail::ThumbnailBuffer>(
        buf->width(), buf->height(), thumbnail::TF_RGB24);
    auto src = reinterpret_cast<float *>(buf->data().data());
    auto dst = reinterpret_cast<uint8_t *>(thumb->data().data());

    OCIO::PackedImageDesc in_img(
        src,
        buf->width(),
        buf->height(),
        buf->channels(),
        OCIO::BIT_DEPTH_F32,
        OCIO::AutoStride,
        OCIO::AutoStride,
        OCIO::AutoStride);

    OCIO::PackedImageDesc out_img(
        dst,
        thumb->width(),
        thumb->height(),
        thumb->channels(),
        OCIO::BIT_DEPTH_UINT8,
        OCIO::AutoStride,
        OCIO::AutoStride,
        OCIO::AutoStride);

    cpu_proc->apply(in_img, out_img);

    return thumb;
}

void OCIOEngine::extend_pixel_info(
    media_reader::PixelInfo &pixel_info,
    const media::AVFrameID &frame_id,
    const std::string &display,
    const std::string &view,
    const bool untonemapped_mode,
    const bool apply_saturation_after_lut,
    const float exposure,
    const float gamma,
    const float saturation) {

    if (pixel_info.raw_channels_info().size() < 3)
        return;

    auto raw_info = pixel_info.raw_channels_info();

    const auto hash = compute_hash(frame_id.params(), display + view);

    if (hash != last_pixel_probe_source_hash_) {

        auto colour_mgmt_params = frame_id.params();

        auto display_proc = make_display_processor(colour_mgmt_params, display, view, false);
        pixel_probe_to_display_proc_ = display_proc->getDefaultCPUProcessor();
        pixel_probe_to_lin_proc_ =
            make_to_lin_processor(colour_mgmt_params, view, untonemapped_mode, false)
                ->getDefaultCPUProcessor();
        last_pixel_probe_source_hash_ = hash;
    }

    // Update Dynamic Properties on the CPUProcessor instance
    try {
        {
            // Exposure
            OCIO::DynamicPropertyRcPtr property =
                pixel_probe_to_display_proc_->getDynamicProperty(
                    OCIO::DYNAMIC_PROPERTY_EXPOSURE);
            OCIO::DynamicPropertyDoubleRcPtr exposure_prop =
                OCIO::DynamicPropertyValue::AsDouble(property);
            exposure_prop->setValue(exposure);
        }
        {
            // Gamma
            OCIO::DynamicPropertyRcPtr property =
                pixel_probe_to_display_proc_->getDynamicProperty(OCIO::DYNAMIC_PROPERTY_GAMMA);
            OCIO::DynamicPropertyDoubleRcPtr gamma_prop =
                OCIO::DynamicPropertyValue::AsDouble(property);
            gamma_prop->setValue(gamma);
        }
    } catch (const OCIO::Exception &e) {
        // TODO: ColSci
        // Update when OCIO::CPUProcessor include hasDynamicProperty()
    }

    // Source

    std::string source_cs = detect_source_colourspace(frame_id.params(), untonemapped_mode);

    if (!source_cs.empty()) {

        pixel_info.set_raw_colourspace_name(
            std::string("Source (") + source_cs + std::string(")"));
    }

    // Working space (scene_linear)

    {
        float RGB[3] = {
            raw_info[0].channel_value, raw_info[1].channel_value, raw_info[2].channel_value};

        pixel_probe_to_lin_proc_->applyRGB(RGB);

        pixel_info.add_linear_channel_info(raw_info[0].channel_name, RGB[0]);
        pixel_info.add_linear_channel_info(raw_info[1].channel_name, RGB[1]);
        pixel_info.add_linear_channel_info(raw_info[2].channel_name, RGB[2]);

        pixel_info.set_linear_colourspace_name(
            std::string("Scene Linear (") + working_space(frame_id.params()) +
            std::string(")"));
    }

    // Display output

    // TODO: ColSci
    // Saturation is not managed by OCIO currently
    auto apply_saturation = [](float RGB[], float saturation) {
        const float W[3] = {0.2126f, 0.7152f, 0.0722f};
        const float LUMA = RGB[0] * W[0] + RGB[1] * W[1] + RGB[2] * W[2];
        RGB[0]           = LUMA + saturation * (RGB[0] - LUMA);
        RGB[1]           = LUMA + saturation * (RGB[1] - LUMA);
        RGB[2]           = LUMA + saturation * (RGB[2] - LUMA);
    };

    {
        float RGB[3] = {
            raw_info[0].channel_value, raw_info[1].channel_value, raw_info[2].channel_value};

        pixel_probe_to_lin_proc_->applyRGB(RGB);

        if (saturation != 1.0 and !apply_saturation_after_lut) {
            apply_saturation(RGB, saturation);
        }

        pixel_probe_to_display_proc_->applyRGB(RGB);

        if (saturation != 1.0 and apply_saturation_after_lut) {
            apply_saturation(RGB, saturation);
        }

        pixel_info.add_display_rgb_info("R", RGB[0]);
        pixel_info.add_display_rgb_info("G", RGB[1]);
        pixel_info.add_display_rgb_info("B", RGB[2]);

        pixel_info.set_display_colourspace_name(
            std::string("Display (") + view + std::string("|") + display + std::string(")"));

        for (const auto &extra_pix : pixel_info.extra_pixel_raw_rgba_values()) {
            // Transform from source colourspace to display, any 'extra' pixel
            // rgb values stored in pixel_info
            float RGB[3] = {extra_pix.x, extra_pix.y, extra_pix.z};
            pixel_probe_to_lin_proc_->applyRGB(RGB);

            if (saturation != 1.0 and !apply_saturation_after_lut) {
                apply_saturation(RGB, saturation);
            }

            pixel_probe_to_display_proc_->applyRGB(RGB);

            if (saturation != 1.0 and apply_saturation_after_lut) {
                apply_saturation(RGB, saturation);
            }

            pixel_info.add_extra_pixel_display_rgba(Imath::V4f(RGB[0], RGB[1], RGB[2], 1.0f));
        }
    }
}

OCIO::ConstConfigRcPtr
OCIOEngine::get_ocio_config(const utility::JsonStore &src_colour_mgmt_metadata) const {

    std::string config_name = utility::forward_remap_file_path(
        src_colour_mgmt_metadata.get_or("ocio_config", default_config_));
    const std::string displays =
        src_colour_mgmt_metadata.get_or("active_displays", std::string(""));
    const std::string views = src_colour_mgmt_metadata.get_or("active_views", std::string(""));

    // The config name is the key under which the user's Display / View
    // selection is persisted, so it must not depend on the monitor profiles.
    const std::string ocio_name = config_name + displays + views;
    const std::string config_cache_key =
        ocio_name + utility::join_as_string(monitor_icc_profiles_, "|");
    auto it = ocio_config_cache_.find(config_cache_key);
    if (it != ocio_config_cache_.end()) {
        return it->second;
    }

    // For performance reasons, we do this after the cache lookup.
    // Note this only works because the preferred version setting is read-only
    // and can't be changed after xStudio launch.
    get_ocio_config_version_override(src_colour_mgmt_metadata, config_name);

    // This specific OCIO config has not been loaded yet.
    OCIO::ConstConfigRcPtr config;

    try {
        if (config_name == "__raw__") {
            config = OCIO::Config::CreateRaw();
        } else if (config_name == "__current__") {
            config = OCIO::GetCurrentConfig();
        } else if (!config_name.empty()) {

#if OCIO_VERSION_HEX >= 0x02020100
            // CreateFromBuiltinConfig introduced in OCIO v2.2
            if (fs::exists(config_name)) {
                config = OCIO::Config::CreateFromFile(config_name.c_str());
            } else {
                config = OCIO::Config::CreateFromBuiltinConfig(config_name.c_str());
            }
#else
            config = OCIO::Config::CreateFromFile(config_name.c_str());
#endif

        } else {
            config = OCIO::GetCurrentConfig();
        }
    } catch (const std::exception &e) {
        spdlog::warn("OCIOEngine: Failed to load OCIO config {}: {}", config_name, e.what());
        spdlog::warn("OCIOEngine: Fallback on raw config");
        config = OCIO::Config::CreateRaw();
    }

    auto econfig = config->createEditableCopy();
    econfig->setName(ocio_name.c_str());
    // Workaround OCIO < 2.3.1 bug
    // See https://github.com/AcademySoftwareFoundation/OpenColorIO/issues/1885
    econfig->setDefaultViewTransformName(config->getDefaultViewTransformName());
    if (!displays.empty())
        econfig->setActiveDisplays(displays.c_str());
    if (!views.empty())
        econfig->setActiveViews(views.c_str());

    econfig->clearSearchPaths();
    for (int i = 0; i < config->getNumSearchPaths(); ++i) {
        auto path    = std::string(config->getSearchPath(i));
        auto newpath = utility::forward_remap_file_path(path);
        econfig->addSearchPath(newpath.c_str());
    }

    // Must happen after setActiveDisplays() for the new displays to be
    // appended to the active displays list.
    std::vector<MonitorICCProfileStatus> profiles_status;
    econfig = instantiate_virtual_displays(econfig, profiles_status);

    config                               = econfig;
    ocio_config_cache_[config_cache_key] = config;
    ocio_config_details_[config.get()]   = {config_name, std::move(profiles_status)};

    return config;
}

OCIO::ConfigRcPtr OCIOEngine::instantiate_virtual_displays(
    OCIO::ConfigRcPtr config, std::vector<MonitorICCProfileStatus> &profiles_status) const {

    // Normal for most configs, so only reported through the status
    if (config->getVirtualDisplayNumViews(OCIO::VIEW_DISPLAY_DEFINED) +
            config->getVirtualDisplayNumViews(OCIO::VIEW_SHARED) ==
        0) {
        for (const auto &profile : monitor_icc_profiles_) {
            profiles_status.push_back(
                {profile, "", "the OCIO config does not define a virtual display"});
        }
        return config;
    }

    for (const auto &profile : monitor_icc_profiles_) {

        auto &status   = profiles_status.emplace_back();
        status.profile = profile;

        try {
            // OCIO only supports matrix / TRC ICC profiles, other profiles
            // instantiate fine but fail later when building a processor.
            auto file_transform = OCIO::FileTransform::Create();
            file_transform->setSrc(profile.c_str());
            config->getProcessor(file_transform);

            // instantiateDisplayFromICCProfile() names the display after the
            // profile description and silently replaces any existing display
            // or colour space of that name, so build the display ourselves
            // under a unique name instead, on a copy of the config.
            const std::string description = icc_profile_description(profile);
            const std::string name        = icc_display_name(config, description, profile);

            OCIO::ConfigRcPtr candidate = config->createEditableCopy();

            auto cs = OCIO::ColorSpace::Create(OCIO::REFERENCE_SPACE_DISPLAY);
            cs->setName(name.c_str());
            cs->setDescription(fmt::format("Profile description: {}", description).c_str());
            cs->setTransform(file_transform, OCIO::COLORSPACE_DIR_FROM_REFERENCE);
#if OCIO_VERSION_HEX >= 0x02050000
            // Interchange attributes are only valid in configs of version 2.5
            // and above, older configs rely on the profile status lookup in
            // get_icc_profile_path().
            if (config->getMajorVersion() > 2 ||
                (config->getMajorVersion() == 2 && config->getMinorVersion() >= 5)) {
                cs->setInterchangeAttribute("icc_profile_name", profile.c_str());
            }
#endif
            candidate->addColorSpace(cs);

            // Views may use the display colour space through the
            // <USE_DISPLAY_NAME> token, so the display must have the same name.
            // Read the views from config, mutating candidate may invalidate
            // the strings returned.
            for (int i = 0; i < config->getVirtualDisplayNumViews(OCIO::VIEW_DISPLAY_DEFINED);
                 ++i) {
                const char *view = config->getVirtualDisplayView(OCIO::VIEW_DISPLAY_DEFINED, i);
                candidate->addDisplayView(
                    name.c_str(),
                    view,
                    config->getVirtualDisplayViewTransformName(view),
                    config->getVirtualDisplayViewColorSpaceName(view),
                    config->getVirtualDisplayViewLooks(view),
                    config->getVirtualDisplayViewRule(view),
                    config->getVirtualDisplayViewDescription(view));
            }
            for (int i = 0; i < config->getVirtualDisplayNumViews(OCIO::VIEW_SHARED); ++i) {
                candidate->addDisplaySharedView(
                    name.c_str(), config->getVirtualDisplayView(OCIO::VIEW_SHARED, i));
            }

            const std::string active_displays = candidate->getActiveDisplays();
            if (!active_displays.empty()) {
                candidate->setActiveDisplays((active_displays + ", " + name).c_str());
            }

#if OCIO_VERSION_HEX >= 0x02050000
            // Like natively instantiated displays, not saved with the config
            const int index = candidate->getDisplayAllByName(name.c_str());
            if (index >= 0) {
                candidate->setDisplayTemporary(index, true);
            }
#endif

            config         = candidate;
            status.display = name;

        } catch (const std::exception &e) {
            status.error = e.what();
            status.error = status.error.substr(0, status.error.find('\n'));
            warn_once(
                "OCIOEngine: Ignoring monitor ICC profile {} for OCIO config {}: {}",
                profile,
                config->getName(),
                e.what());
        }
    }

    return config;
}

void OCIOEngine::get_ocio_config_version_override(
    const utility::JsonStore &src_colour_mgmt_metadata, std::string &config_name) const {

    // User preference driven OCIO config version override
    if (!preferred_config_version_.empty() and preferred_config_version_ != "default") {
        if (src_colour_mgmt_metadata.contains("ocio_config_versions")) {
            if (src_colour_mgmt_metadata["ocio_config_versions"].is_object()) {
                for (auto &item : src_colour_mgmt_metadata["ocio_config_versions"].items()) {
                    if (item.key() == preferred_config_version_) {
                        config_name = item.value();
                        return;
                    }
                }
            }
        }
    }
}

std::string
OCIOEngine::working_space(const utility::JsonStore &src_colour_mgmt_metadata) const {
    auto config = get_ocio_config(src_colour_mgmt_metadata);
    if (not config) {
        return "";
    } else if (src_colour_mgmt_metadata.contains("working_space")) {
        return src_colour_mgmt_metadata["working_space"].get<std::string>();
    } else if (config->hasRole(OCIO::ROLE_SCENE_LINEAR)) {
        return OCIO::ROLE_SCENE_LINEAR;
    } else {
        return OCIO::ROLE_DEFAULT;
    }
}

const char *
OCIOEngine::ocio_config_name(const utility::JsonStore &src_colour_mgmt_metadata) const {
    return get_ocio_config(src_colour_mgmt_metadata)->getName();
}

std::string
OCIOEngine::ocio_config_path(const utility::JsonStore &src_colour_mgmt_metadata) const {
    return ocio_config_details_[get_ocio_config(src_colour_mgmt_metadata).get()].path;
}

std::vector<MonitorICCProfileStatus> OCIOEngine::monitor_icc_profiles_status(
    const utility::JsonStore &src_colour_mgmt_metadata) const {
    return ocio_config_details_[get_ocio_config(src_colour_mgmt_metadata).get()]
        .monitor_icc_profiles_status;
}

const char *
OCIOEngine::default_display(const utility::JsonStore &src_colour_mgmt_metadata) const {

    auto config = get_ocio_config(src_colour_mgmt_metadata);
    return config->getDefaultDisplay();
}

const char *OCIOEngine::default_view(
    const utility::JsonStore &src_colour_mgmt_metadata, const std::string &display) const {

    auto config = get_ocio_config(src_colour_mgmt_metadata);
    return config->getDefaultView(
        !display.empty() ? display.c_str() : config->getDefaultDisplay());
}

bool OCIOEngine::has_display(
    const utility::JsonStore &src_colour_mgmt_metadata, const std::string &display) const {

    auto config = get_ocio_config(src_colour_mgmt_metadata);
    for (int i = 0; i < config->getNumDisplays(); ++i) {
        if (display == std::string(config->getDisplay(i))) {
            return true;
        }
    }
    return false;
}

// This follows OCIO 2.5 implementation, can be removed when migrating
// to this version and use config->hasView().
bool OCIOEngine::has_view(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const std::string &view,
    const std::string &display) const {

    auto config           = get_ocio_config(src_colour_mgmt_metadata);
    const char *disp_name = !display.empty() ? display.c_str() : config->getDefaultDisplay();
    const char *cs        = config->getDisplayViewColorSpaceName(disp_name, view.c_str());
    return (cs && *cs);
}

// Return the transform to bring incoming data to scene_linear space.
OCIO::TransformRcPtr OCIOEngine::source_transform(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const bool untonemapped_mode,
    const bool bypass) const {

    auto config = get_ocio_config(src_colour_mgmt_metadata);

    if (bypass) {
        return identity_transform();
    }

    std::string untonemapped_cs =
        src_colour_mgmt_metadata.get_or("untonemapped_colorspace", std::string());

    // get the user source colourspace override, if it has been set
    std::string override_input_cs =
        src_colour_mgmt_metadata.get_or("override_input_cs", std::string(""));

    const std::string filepath   = src_colour_mgmt_metadata.get_or("path", std::string(""));
    const std::string working_cs = working_space(src_colour_mgmt_metadata);
    const std::string display =
        src_colour_mgmt_metadata.get_or("input_display", std::string(""));
    const std::string view = src_colour_mgmt_metadata.get_or("input_view", std::string(""));

    // Expand input_colorspace to the first valid colorspace found.
    const std::string input_cs_metadata =
        src_colour_mgmt_metadata.get_or("input_colorspace", std::string(""));
    std::string input_cs;

    for (const auto &cs : xstudio::utility::split(input_cs_metadata, ':')) {
        if (config->getColorSpace(cs.c_str())) {
            input_cs = cs;
            break;
        }
    }

    // Note that Un-tone-mapped mode takes precedence over user source selection
    // This could happen if a choice was made, then the Un-tone-mapped mode was
    // enabled after.
    if (untonemapped_mode && !untonemapped_cs.empty()) {
        OCIO::ColorSpaceTransformRcPtr csc = OCIO::ColorSpaceTransform::Create();
        csc->setSrc(untonemapped_cs.c_str());
        csc->setDst(working_cs.c_str());
        return csc;
    } else if (!override_input_cs.empty()) {
        OCIO::ColorSpaceTransformRcPtr csc = OCIO::ColorSpaceTransform::Create();
        csc->setSrc(override_input_cs.c_str());
        csc->setDst(working_cs.c_str());
        return csc;
    } else if (!input_cs.empty()) {
        OCIO::ColorSpaceTransformRcPtr csc = OCIO::ColorSpaceTransform::Create();
        csc->setSrc(input_cs.c_str());
        csc->setDst(working_cs.c_str());
        return csc;
    } else if (!display.empty() and !view.empty()) {
        OCIO::DisplayViewTransformRcPtr dt = OCIO::DisplayViewTransform::Create();
        dt->setSrc(working_cs.c_str());
        dt->setDisplay(display.c_str());
        dt->setView(view.c_str());
        dt->setDirection(OCIO::TRANSFORM_DIR_INVERSE);
        return dt;
    } else {
        std::string auto_input_cs;

        // FileRules, ignore if only matched by the default rule
        if (!config->filepathOnlyMatchesDefaultRule(filepath.c_str())) {
            auto_input_cs = config->getColorSpaceFromFilepath(filepath.c_str());
        }

        // Manual file type (int8, int16, float, etc) to role / colorspace mapping
        // => Not Implemented

        // Fallback to default rule
        auto_input_cs = config->getColorSpaceFromFilepath(filepath.c_str());

        OCIO::ColorSpaceTransformRcPtr csc = OCIO::ColorSpaceTransform::Create();
        csc->setSrc(auto_input_cs.c_str());
        csc->setDst(working_cs.c_str());
        return csc;
    }
}

OCIO::TransformRcPtr OCIOEngine::display_transform(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const std::string &display,
    const std::string &view,
    const bool bypass) const {

    const auto &ocio_config = get_ocio_config(src_colour_mgmt_metadata);

    OCIO::GroupTransformRcPtr group = OCIO::GroupTransform::Create();

    // We always include exposure / gamma transforms to generate similar processors
    // for both viewport and thumbnails / pixel probe, hoping for better caching.

    auto exp = OCIO::ExposureContrastTransform::Create();
    exp->setStyle(OCIO::EXPOSURE_CONTRAST_LINEAR);
    exp->setDirection(OCIO::TRANSFORM_DIR_FORWARD);
    exp->makeExposureDynamic();
    exp->setExposure(0.0);
    group->appendTransform(exp);

    if (!bypass) {
        std::string _display = display;
        std::string _view    = view;
        // Fill display and view INDEPENDENTLY (same fix as process_thumbnail):
        // offscreen/snapshot viewport pipeline instances are never attached to
        // a physical display so their Display attribute is empty; the combined
        // `display.empty() or view.empty()` check then discarded a valid
        // caller-supplied view (e.g. 'raw' for un-tone-mapped media) and
        // double-graded offscreen renders such as annotation exports.
        if (_display.empty())
            _display = ocio_config->getDefaultDisplay();
        if (_view.empty())
            _view = ocio_config->getDefaultView(_display.c_str());

        OCIO::DisplayViewTransformRcPtr dt = OCIO::DisplayViewTransform::Create();
        dt->setSrc(working_space(src_colour_mgmt_metadata).c_str());
        dt->setDisplay(_display.c_str());
        dt->setView(_view.c_str());
        dt->setDirection(OCIO::TRANSFORM_DIR_FORWARD);
        group->appendTransform(dt);
    }

    auto gam = OCIO::ExposureContrastTransform::Create();
    gam->setStyle(OCIO::EXPOSURE_CONTRAST_LINEAR);
    gam->setDirection(OCIO::TRANSFORM_DIR_INVERSE);
    gam->makeGammaDynamic();
    // default gamma pivot in OCIO is 0.18, avoid divide by zero too
    gam->setPivot(1.0f);
    gam->setGamma(1.0f);
    group->appendTransform(gam);

    return group;
}

OCIO::TransformRcPtr OCIOEngine::identity_transform() const {
    return OCIO::MatrixTransform::Create();
}

OCIO::ContextRcPtr OCIOEngine::setup_ocio_context(const utility::JsonStore &metadata) const {

    const auto &ocio_config = get_ocio_config(metadata);

    OCIO::ContextRcPtr context = ocio_config->getCurrentContext()->createEditableCopy();

    // Setup the OCIO context based on incoming metadata

    if (metadata.contains("ocio_context")) {
        if (metadata["ocio_context"].is_object()) {
            for (auto &item : metadata["ocio_context"].items()) {
                context->setStringVar(item.key().c_str(), std::string(item.value()).c_str());
            }
        } else {
            spdlog::warn(
                "OCIOEngine: 'ocio_context' should be a dictionary, got {} instead",
                metadata["ocio_context"].dump(2));
        }
    }

    return context;
}

OCIO::ConstProcessorRcPtr OCIOEngine::make_to_lin_processor(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const std::string &view,
    const bool untonemapped_mode,
    const bool bypass) const {

    const auto &ocio_config = get_ocio_config(src_colour_mgmt_metadata);

    try {

        OCIO::TransformRcPtr transform =
            source_transform(src_colour_mgmt_metadata, untonemapped_mode, bypass);
        OCIO::ContextRcPtr context = setup_ocio_context(src_colour_mgmt_metadata);
        auto proc = ocio_config->getProcessor(context, transform, OCIO::TRANSFORM_DIR_FORWARD);
        return proc;

    } catch (const std::exception &e) {
        spdlog::warn("OCIOEngine: Failed to construct OCIO lin processor: {}", e.what());
        spdlog::warn("OCIOEngine: Defaulting to no-op processor");
        return ocio_config->getProcessor(identity_transform());
    }
}

OCIO::ConstProcessorRcPtr OCIOEngine::make_display_processor(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const std::string &display,
    const std::string &view,
    const bool bypass) const {

    auto ocio_config = get_ocio_config(src_colour_mgmt_metadata);

    try {

        OCIO::TransformRcPtr transform =
            display_transform(src_colour_mgmt_metadata, display, view, bypass);
        OCIO::ContextRcPtr context = setup_ocio_context(src_colour_mgmt_metadata);
        auto proc = ocio_config->getProcessor(context, transform, OCIO::TRANSFORM_DIR_FORWARD);
        return proc;

    } catch (const std::exception &e) {
        spdlog::warn("OCIOEngine: Failed to construct OCIO processor: {}", e.what());
        spdlog::warn("OCIOEngine: Defaulting to no-op processor");
        return ocio_config->getProcessor(identity_transform());
    }
}

std::string OCIOEngine::detect_source_colourspace(
    const utility::JsonStore &src_colour_mgmt_metadata, const bool untonemapped_mode) {

    auto config = get_ocio_config(src_colour_mgmt_metadata);

    // Extract the input colorspace as detected by the plugin and update the UI
    std::string detected_cs;
    OCIO::TransformRcPtr transform =
        source_transform(src_colour_mgmt_metadata, untonemapped_mode, false);
    if (transform->getTransformType() == OCIO::TRANSFORM_TYPE_COLORSPACE) {
        OCIO::ColorSpaceTransformRcPtr csc =
            std::static_pointer_cast<OCIO::ColorSpaceTransform>(transform);
        detected_cs = csc->getSrc();
    } else if (transform->getTransformType() == OCIO::TRANSFORM_TYPE_DISPLAY_VIEW) {
        // TODO: ColSci
        // Note that in case the view uses looks, the colour space returned here
        // is not representing the input processing accurately and will be out
        // of sync with what the input transform actually is (inverse display view).
        OCIO::DisplayViewTransformRcPtr disp =
            std::static_pointer_cast<OCIO::DisplayViewTransform>(transform);
        const std::string view_cs =
            config->getDisplayViewColorSpaceName(disp->getDisplay(), disp->getView());
        detected_cs = view_cs;
    } else {
        spdlog::warn(
            "OCIOColourPipeline: Internal error trying to extract source colour space.");
    }

    // Avoid role names, helps with the source colour space menu
    if (!detected_cs.empty()) {
        detected_cs = config->getCanonicalName(detected_cs.c_str());
    }

    return detected_cs;
}

std::string
OCIOEngine::automatic_view(const utility::JsonStore &src_colour_mgmt_metadata) const {

    auto ocio_config = get_ocio_config(src_colour_mgmt_metadata);

    // Get the default display from OCIO config
    const std::string default_display = ocio_config->getDefaultDisplay();
    const std::string default_view    = ocio_config->getDefaultView(default_display.c_str());

    std::string _automatic_view = default_view;

    // Metadata from the media hook
    if (src_colour_mgmt_metadata.get_or("automatic_view", std::string("")) != "") {
        _automatic_view = src_colour_mgmt_metadata.get_or("automatic_view", default_view);
    }
    // Viewing Rules from OCIO v2 config
    else if (ocio_config->getViewingRules()->getNumEntries() > 0) {
        const std::string filepath = src_colour_mgmt_metadata.get_or("path", std::string(""));
        const std::string auto_input_cs =
            ocio_config->getColorSpaceFromFilepath(filepath.c_str());
        const int num_cs =
            ocio_config->getNumViews(default_display.c_str(), auto_input_cs.c_str());
        if (num_cs > 0) {
            _automatic_view =
                ocio_config->getView(default_display.c_str(), auto_input_cs.c_str(), 0);
        }
    }

    // Validate that the view is in ocio config
    std::map<std::string, std::vector<std::string>> display_views;
    std::vector<std::string> displays, cs;
    get_ocio_displays_view_colourspaces(src_colour_mgmt_metadata, cs, displays, display_views);

    for (auto it = begin(display_views); it != end(display_views); ++it) {
        for (auto view_in_ocio_config : it->second) {
            if (view_in_ocio_config == _automatic_view) {
                return _automatic_view;
            }
        }
    }
    // If view is not avaialble return the default view
    return ocio_config->getDefaultView(default_display.c_str());
}

void OCIOEngine::get_ocio_displays_view_colourspaces(
    const utility::JsonStore &src_colour_mgmt_metadata,
    std::vector<std::string> &all_colourspaces,
    std::vector<std::string> &displays,
    std::map<std::string, std::vector<std::string>> &display_views) const {

    auto ocio_config = get_ocio_config(src_colour_mgmt_metadata);

    all_colourspaces.clear();
    displays.clear();
    display_views.clear();

    for (int i = 0; i < ocio_config->getNumDisplays(); ++i) {
        const std::string display = ocio_config->getDisplay(i);
        displays.push_back(display);

        display_views[display] = std::vector<std::string>();
        for (int j = 0; j < ocio_config->getNumViews(display.c_str()); ++j) {
            const std::string view = ocio_config->getView(display.c_str(), j);
            display_views[display].push_back(view);
        }
    }

    for (int i = 0; i < ocio_config->getNumColorSpaces(); ++i) {
        const char *cs_name = ocio_config->getColorSpaceNameByIndex(i);
        if (cs_name && *cs_name) {
            all_colourspaces.emplace_back(cs_name);
        }
    }
}

std::string OCIOEngine::get_icc_profile_path(
    const utility::JsonStore &src_colour_mgmt_metadata,
    const std::string &display,
    const std::string &view) const {

    auto ocio_config = get_ocio_config(src_colour_mgmt_metadata);

#if OCIO_VERSION_HEX >= 0x02050000
    try {
        std::string cs_name = ocio_config->getDisplayViewColorSpaceName(display.c_str(), view.c_str());
        if (cs_name == "<USE_DISPLAY_NAME>") {
            cs_name = display;
        }

        const auto cs = ocio_config->getColorSpace(cs_name.c_str());
        if (cs) {
            const std::string icc_profile_name = cs->getInterchangeAttribute("icc_profile_name");
            if (!icc_profile_name.empty()) {
                return ocio_config->getCurrentContext()->resolveFileLocation(icc_profile_name.c_str());
            }
        }
    } catch (const std::exception &e) {
        spdlog::warn("OCIOEngine: Failed to get ICC profile path: {}", e.what());
        return "";
    }
#endif

    // Displays instantiated from a monitor ICC profile, also covers OCIO < 2.5
    // and views not using the display colour space (e.g. Raw).
    for (const auto &status :
         ocio_config_details_[ocio_config.get()].monitor_icc_profiles_status) {
        if (!status.display.empty() && status.display == display) {
            return status.profile;
        }
    }

    // Fallback to hard coded rules for DNEG
    // TODO: ColSci
    // Remove these rules when switch to OCIO 2.5 and 2.5 configs
    if (display == "DisplayP3") {
        return utility::xstudio_resources_dir("icc-profiles") + "/Display P3.icc";
    } else if (display == "sRGB") {
        // Do not explicitly write sRGB ICC profile as this is the default assumed
        return "";
    }

    return "";
}

void OCIOEngine::update_shader_uniforms(
    std::any &user_data,
    utility::JsonStore &uniforms,
    const float exposure,
    const float gamma) {
    if (user_data.has_value() && user_data.type() == typeid(ShaderDescriptorPtr)) {
        try {
            auto shader = std::any_cast<ShaderDescriptorPtr>(user_data);
            if (shader) {
                // ColourOperationDataPtr is shared among MediaSource using the same OCIO
                // shader. Hence ShaderDesc objects holding OCIO DynamicProperty are shared too.
                // DynamicProperty are used to hold the uniforms representing the transform,
                // we need to update them before querying the updated uniforms. The mutex is
                // needed to protect against multiple workers concurrently updating the
                // ShaderDesc's DynamicProperty resulting in queried uniforms not reflecting
                // values for the current shot.
                std::scoped_lock lock(shader->mutex);
                shader->shader_builder.updateUniforms(uniforms, exposure, gamma);
            }
        } catch (const std::exception &e) {
            spdlog::warn("OCIOColourPipeline: Failed to update shader uniforms: {}", e.what());
        }
    }
}

size_t OCIOEngine::compute_hash(
    const utility::JsonStore &src_colour_mgmt_metadata, const std::string &extra) const {
    size_t hash = 0;
    hash        = std::hash<std::string>{}(src_colour_mgmt_metadata.dump() + extra);
    return hash;
}

OCIOEngineActor::OCIOEngineActor(caf::actor_config &cfg)
    : caf::event_based_actor(cfg), OCIOEngine() {

    behavior_.assign(
        [=](global_ocio_controls_atom, const utility::JsonStore &settings) {
            set_default_config(settings.value("default_config", ""));
            set_preferred_config_version(settings.value("preferred_config_version", ""));
            set_monitor_icc_profiles(
                settings.value("monitor_icc_profiles", std::vector<std::string>()));
        },
        [=](colour_pipe_display_data_atom,
            const utility::JsonStore &media_metadata,
            const std::string &display,
            const std::string &view,
            const bool bypass) -> result<ColourOperationDataPtr> {
            // This message is sent from main OCIOColourPipeline
            try {
                return linear_to_display_op_data(media_metadata, display, view, bypass);
            } catch (std::exception &e) {
                return caf::make_error(xstudio_error::error, e.what());
            }
        },
        [=](colour_pipe_linearise_data_atom,
            const utility::JsonStore &media_metadata,
            const bool untonemapped_mode,
            const bool bypass) -> result<ColourOperationDataPtr> {
            // This message is sent from main OCIOColourPipeline
            try {
                return linearise_op_data(media_metadata, untonemapped_mode, bypass);
            } catch (std::exception &e) {
                return caf::make_error(xstudio_error::error, e.what());
            }
        },
        [=](media_reader::process_thumbnail_atom,
            const utility::JsonStore &media_metadata,
            const thumbnail::ThumbnailBufferPtr &buf,
            const std::string &display,
            const std::string &view,
            const bool untonemapped_mode) -> result<thumbnail::ThumbnailBufferPtr> {
            // This message is sent from main OCIOColourPipeline
            try {
                return process_thumbnail(media_metadata, buf, display, view, untonemapped_mode);
            } catch (std::exception &e) {
                return caf::make_error(xstudio_error::error, e.what());
            }
        });
}
