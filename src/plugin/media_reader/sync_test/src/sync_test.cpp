// SPDX-License-Identifier: Apache-2.0

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <stdexcept>

#include <ImfArray.h>
#include <ImfRgbaFile.h>

#include "sync_test.hpp"

#include "xstudio/media_reader/media_reader.hpp"
#include "xstudio/ui/opengl/shader_program_base.hpp"
#include "xstudio/utility/helpers.hpp"

using namespace xstudio;
using namespace xstudio::media_reader;
using namespace xstudio::utility;

namespace fs = std::filesystem;

namespace {

static Uuid shader_uuid{"6f8a467e-84c7-4fda-8f71-7375a740ec78"};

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

static ui::viewport::GPUShaderPtr
    pixel_unpack_shader(new ui::opengl::OpenGLShader(shader_uuid, shader));

static const Uuid s_plugin_uuid{"42c9b9aa-c657-4ca9-88df-2381272e43a6"};

std::string sync_test_exr_path_24fps() {
    return xstudio_resources_dir("images/sync_test_card_24fps.exr");
}

std::string sync_test_exr_path_60fps() {
    return xstudio_resources_dir("images/sync_test_card_60fps.exr");
}

constexpr int kAudioSampleRate = 48000;
constexpr int kAudioChannels   = 2;

int samples_per_frame(const utility::FrameRate &rate) {
    const utility::FrameRate r =
        rate.count() ? rate : utility::FrameRate(timebase::k_flicks_24fps);
    const double frame_seconds = r.to_seconds();
    return std::max(1, int(std::lround(double(kAudioSampleRate) * frame_seconds)));
}

} // namespace

extern "C" {
plugin_manager::PluginFactoryCollection *plugin_factory_collection_ptr() {
    std::cerr << "Sync Test Media Reader plugin_factory_collection_ptr()" << std::endl;
    return new plugin_manager::PluginFactoryCollection(
        std::vector<std::shared_ptr<plugin_manager::PluginFactory>>(
            {std::make_shared<MediaReaderPlugin<MediaReaderActor<SyncTestImageReader>>>(
                s_plugin_uuid,
                "Sync Test",
                "xStudio",
                "Sync Test Media Reader",
                semver::version("1.0.0"))}));
}
}

SyncTestImageReader::SyncTestImageReader(const utility::JsonStore &prefs)
    : MediaReader("SyncTestImageReader", prefs) {}

utility::Uuid SyncTestImageReader::plugin_uuid() const { return s_plugin_uuid; }

std::vector<std::string> SyncTestImageReader::supported_extensions() const {
    return {"refmedia"};
}

ImageBufPtr SyncTestImageReader::image(const media::AVFrameID &mptr) {

    const int rate = int(round(1.0/mptr.rate().to_seconds()));

    ImageBufPtr &bg_exr = (rate < 40) ? bg_exr_24_fps_ : bg_exr_60_fps_;

    if (!bg_exr) {

        Imf::RgbaInputFile exr((rate < 40) ? sync_test_exr_path_24fps().c_str() : sync_test_exr_path_60fps().c_str());

        const Imath::Box2i dw = exr.dataWindow();
        const int w  = dw.max.x - dw.min.x + 1;
        const int h = dw.max.y - dw.min.y + 1;

        JsonStore jsn;
        jsn["width"]  = w;
        jsn["height"] = h;

        bg_exr = ImageBufPtr(new ImageBuffer(shader_uuid, jsn));

        bg_exr->allocate(w*h*4*sizeof(half));
        Imf_3_1::Rgba* buf = reinterpret_cast<Imf_3_1::Rgba *>(bg_exr->buffer());

        exr.setFrameBuffer(buf - dw.min.x - dw.min.y * w, 1, w);
        exr.readPixels(dw.min.y, dw.max.y);

        bg_exr->set_shader(pixel_unpack_shader);
        bg_exr->set_has_alpha(true);
        bg_exr->set_image_dimensions(
            Imath::V2i(w, h),
            Imath::Box2i(Imath::V2i(0, 0), Imath::V2i(w, h)));

        bg_exr->params()["stream_id"] = mptr.stream_id();

        utility::JsonStore shader_params;
        shader_params["width"]         = w;
        shader_params["height"]        = h;
        bg_exr->set_shader_params(shader_params);

    }

    ImageBufPtr buf = bg_exr;

    const int r_pos = (mptr.frame() % rate) - rate/2;

    buf.extra_shader_uniforms()["bar_x"]  = 960 + ((rate > 40) ? int(round(910.0f*r_pos/19.0f)) : r_pos*80);
    buf.extra_shader_uniforms()["bar_y_px"]      = 708;
    buf.extra_shader_uniforms()["bar_height_px"] = 840-708;

    const int first_frame      = mptr.first_frame();
    const int frame_index      = mptr.frame() - first_frame;
    const double t0   = double(frame_index) * mptr.rate().to_seconds() + 0.5;
    const double sec_frac = t0 - std::floor(t0);
    const double burst_duration = 0.04; // seconds

    buf.extra_shader_uniforms()["bar2_y"] = 420 - int(round(fabs(sin(sec_frac*M_PI))*340.0f));
    if (sec_frac < burst_duration) {
        buf.extra_shader_uniforms()["ping"] = true;
    } else {
        buf.extra_shader_uniforms()["ping"] = false;
    }

    return buf;
}

AudioBufPtr SyncTestImageReader::audio(const media::AVFrameID &mptr) {

    const int first_frame      = mptr.first_frame();
    const int frame_index      = mptr.frame() - first_frame;
    const utility::FrameRate r =
        mptr.rate().count() ? mptr.rate() : utility::FrameRate(timebase::k_flicks_24fps);

    const int num_samples = samples_per_frame(r);

    AudioBufPtr buf(new AudioBuffer());
    buf->allocate(
        kAudioSampleRate,
        kAudioChannels,
        num_samples,
        audio::SampleFormat::INT16);

    auto *samples     = reinterpret_cast<int16_t *>(buf->buffer());
    const double t0   = double(frame_index) * r.to_seconds();
    const double dt   = 1.0 / double(kAudioSampleRate);
    const double amp  = 30000.0;
    const double freq = 1200.0;
    const double burst_duration = 0.04; // seconds
    constexpr double pi = 3.14159265358979323846;

    for (int i = 0; i < num_samples; ++i) {

        const double t        = 0.5 + t0 + double(i) * dt;
        const double sec_frac = t - std::floor(t);

        int16_t v = 0;
        if (sec_frac < burst_duration) {
            const double env = 1.0 - (sec_frac / burst_duration);
            const double s   = std::sin(2.0 * pi * freq * sec_frac);
            v                = int16_t(std::lround(amp * env * s));
        }

        samples[i * kAudioChannels]     = v;
        samples[i * kAudioChannels + 1] = v;
    }

    buf->set_display_timestamp_flicks(frame_index * r.to_flicks());

    return buf;
}

MRCertainty
SyncTestImageReader::supported(const caf::uri &uri, const std::array<uint8_t, 16> &) {

    if (std::string(uri.scheme()) == "xstudio" && to_string(uri.authority()) == "sync_test") {
        return MRC_FORCE;
    }

    fs::path p(uri_to_posix_path(uri));
#ifdef _WIN32
    std::string ext = ltrim_char(to_upper_path(p.extension()), '.');
#else
    std::string ext = ltrim_char(to_upper(p.extension().string()), '.');
#endif
    if (ext == "refmedia") {
        return MRC_FORCE;
    }

    return MRC_NO;
}

xstudio::media::MediaDetail SyncTestImageReader::detail(const caf::uri &uri) const {

    static const std::map<std::string, timebase::flicks> ref_rates = {
        {"23_976", timebase::flicks(29429400)},      
        {"24", timebase::k_flicks_24fps},
        {"25", timebase::flicks(28224000)},
        {"29_97", timebase::flicks(23543520)},
        {"30", timebase::k_flicks_one_thirtieth_second},
        {"48", timebase::flicks(14700000)},
        {"50", timebase::flicks(14112000)},
        {"59_94", timebase::flicks(11771760)},
        {"60", timebase::k_flicks_one_sixtieth_second}};

    const std::string path = to_string(uri);

    timebase::flicks media_rate = timebase::k_flicks_24fps;
    for (const auto &i : ref_rates) {
        if (path.find(i.first) != std::string::npos) {
            media_rate = i.second;
            break;
        }
    }
    int int_rate = int(round(1.0 / timebase::to_seconds(media_rate)));

    std::vector<media::StreamDetail> streams;
    const int first_frame = 1001;
    const int last_frame  = int_rate*10 + first_frame - 1; // 10 seconds of frames at the given rate

    utility::FrameRateDuration frd(
        last_frame - first_frame + 1, utility::FrameRate(media_rate));

    utility::Timecode tc(first_frame, 1.0 / timebase::to_seconds(media_rate));

    try {
        Imf::RgbaInputFile exr(sync_test_exr_path_24fps().c_str());
        const Imath::Box2i dw = exr.dataWindow();

        streams.emplace_back(media::StreamDetail(frd, "RGBA"));
        streams.back().resolution_   = Imath::V2f(dw.max.x - dw.min.x + 1, dw.max.y - dw.min.y + 1);
        streams.back().pixel_aspect_ = 1.0f;
        streams.back().index_        = 0;

        streams.emplace_back(media::StreamDetail(
            frd,
            "Click",
            media::MT_AUDIO,
            "{0}@{1}/{2},{3},{4}",
            Imath::V2i(0, 0),
            1.0f,
            1));

    } catch (std::exception & e) {
        std::cerr << "ERR " << e.what() << "\n";
    }

    return xstudio::media::MediaDetail(name(), streams, tc);
}

thumbnail::ThumbnailBufferPtr
SyncTestImageReader::thumbnail(const media::AVFrameID &mptr, const size_t thumb_size) {

    // by returning a null result, this forces xSTUDIO into fallback behavior where it will
    // load the fullsize image and then render it (via the offscreen_viewport) to convert
    // to the desired thumbnail format.
    return thumbnail::ThumbnailBufferPtr();
}
