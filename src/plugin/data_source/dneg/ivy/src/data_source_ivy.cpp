// SPDX-License-Identifier: Apache-2.0

#include <fmt/format.h>
#include <filesystem>

#include <opentimelineio/timeline.h>
#include <opentimelineio/gap.h>
#include <opentimelineio/clip.h>
#include <opentimelineio/marker.h>
#include <opentimelineio/track.h>

#include <caf/policy/select_all.hpp>
#include <caf/actor_registry.hpp>

#include "data_source_ivy.hpp"
#include "xstudio/atoms.hpp"
#include "xstudio/media/media_actor.hpp"
#include "xstudio/global_store/global_store.hpp"
#include "xstudio/utility/helpers.hpp"
#include "xstudio/utility/uuid.hpp"
#include "xstudio/utility/chrono.hpp"
#include "xstudio/http_client/http_client_actor.hpp"
#include "xstudio/utility/logging.hpp"
#include "xstudio/utility/notification_handler.hpp"

using namespace xstudio;
using namespace xstudio::utility;
using namespace xstudio::global_store;
using namespace std::chrono_literals;

namespace fs = std::filesystem;

const auto GetShotFromId =
    R"({"shot_id": 0, "project_id": 0, "operation": "GetShotFromId"})"_json;
const auto ShotgunMetadataPath = std::string("/metadata/shotgun");
const auto IvyMetadataPath     = std::string("/metadata/ivy");
const auto SHOW_REGEX = std::regex(R"(^(?:/jobs|/hosts/[^/]+/user_data\d*)/([A-Z0-9]+)/.+$)");
const auto VALID_SHOW_REGEX = std::regex(R"(^[A-Z0-9]+$)");

const auto GetVersionIvyUuid =
    R"({"operation": "VersionIvyUuid", "job":null, "ivy_uuid": null})"_json;

// fkyaml::node load_yaml(const std::string &path) {
//     fkyaml::node root;

//     try {
//         spdlog::warn("{}", path);
//         std::ifstream ifs(path);

//         // deserialize the loaded file contents.
//         fkyaml::node root = fkyaml::node::deserialize(ifs);

//         // print only values associated with "title" key.
//         // std::cout << root["dictitems"].as_str() << std::endl;

//     } catch(const std::exception &err) {
//         spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
//     }

//     return root;
// }

namespace {
bool server_path_or_local(const caf::uri &uri) {
    // this is unmapped.
    auto result                   = true;
    const auto path               = to_string(uri);
    const static auto hostname    = get_host_name();
    const static auto hostname_re = std::regex(R"(^file:.+?/hosts/([^/]+)/.+$)");
    std::cmatch m;

    if (std::regex_match(path.c_str(), m, hostname_re)) {
        if (m[1] != hostname) {
            result = false;
            spdlog::warn("Leaf skipped, unsafe path {}", path);
        }
    }

    return result;
}
} // namespace

void read_otio_sidecar(
    const std::string &otio_path, const caf::actor &media_actor, caf::scoped_actor &sys);

class IvyMediaWorker : public caf::event_based_actor {
  public:
    IvyMediaWorker(caf::actor_config &cfg, caf::actor ivyactor);
    ~IvyMediaWorker() override = default;

    [[nodiscard]] const char *name() const override { return NAME.c_str(); }

  private:
    inline static const std::string NAME = "IvyMediaWorker";
    caf::behavior make_behavior() override { return behavior_; }


    void get_shotgun_metadata(
        caf::typed_response_promise<bool> rp,
        const caf::actor &media,
        const std::string &project,
        const utility::Uuid &stalk_dnuuid);

    void get_shotgun_version(
        caf::typed_response_promise<bool> rp,
        const caf::actor &media,
        const std::string &project,
        const utility::Uuid &stalk_dnuuid);

    void get_shotgun_shot(
        caf::typed_response_promise<bool> rp,
        const caf::actor &media,
        const int project_id,
        const int shot_id);

    void get_show_stalk_uuid(
        caf::typed_response_promise<std::pair<utility::Uuid, std::string>> rp,
        const caf::actor &media);

    void add_media(
        caf::typed_response_promise<utility::UuidActorVector> rp,
        const JsonStore &jsn,
        const FrameRate &media_rate);

    void add_media_source(
        caf::typed_response_promise<utility::UuidActor> rp,
        const JsonStore &jsn,
        const FrameRate &media_rate,
        const bool use_stalk_name_for_audio_sources = false);

    void add_sources_to_media(
        caf::typed_response_promise<utility::UuidActorVector> rp,
        const JsonStore &jsn,
        const FrameRate &media_rate,
        const std::vector<std::pair<std::string, UuidActor>> &sources);

  private:
    caf::behavior behavior_;
    caf::actor ivy_actor_;
};

// {
//    "id": "10cc3fa1-e5ac-441b-b036-dbf9fd806d1e",
//    "name": "variance_alpha_proxy0",
//    "path":
//    "/jobs/NSFL/ldev_pipe/CG/CG_ldev_pipe_lighting_sgco_test_L010_BEAUTY_v004/variance_alpha/1000x1000/CG_ldev_pipe_lighting_sgco_test_L010_BEAUTY_v004___variance_alpha.1-1####.exr",
//    "version": {
//      "id": "716c59f1-17b1-49c0-bf73-25fbbb02fe1f",
//      "name": "CG_ldev_pipe_lighting_sgco_test_L010_BEAUTY_v004"
//    }
//  }

IvyMediaWorker::IvyMediaWorker(caf::actor_config &cfg, caf::actor ivyactor)
    : caf::event_based_actor(cfg), ivy_actor_(std::move(ivyactor)) {

    behavior_.assign(
        // frames
        [=](media::add_media_source_atom,
            const JsonStore &jsn,
            const FrameRate &media_rate) -> result<UuidActor> {
            // should have obj..
            auto rp = make_response_promise<UuidActor>();
            add_media_source(rp, jsn, media_rate);
            return rp;
        },

        [=](media::add_media_source_atom,
            const JsonStore &jsn,
            const FrameRate &media_rate,
            const bool use_stalk_name_for_audio_sources) -> result<UuidActor> {
            // should have obj..
            auto rp = make_response_promise<UuidActor>();
            add_media_source(rp, jsn, media_rate, use_stalk_name_for_audio_sources);
            return rp;
        },

        [=](data_source::use_data_atom,
            const caf::actor &media) -> result<std::pair<utility::Uuid, std::string>> {
            auto rp = make_response_promise<std::pair<utility::Uuid, std::string>>();
            get_show_stalk_uuid(rp, media);
            return rp;
        },

        // get shotgun metadata
        [=](data_source::use_data_atom,
            const caf::actor &media,
            const std::string &project,
            const utility::Uuid &stalk_dnuuid,
            const bool /*add_shotgun_data*/) -> result<bool> {
            auto rp = make_response_promise<bool>();
            get_shotgun_metadata(rp, media, project, stalk_dnuuid);
            return rp;
        },

        [=](playlist::add_media_atom,
            const JsonStore &jsn,
            const FrameRate &media_rate) -> result<UuidActorVector> {
            auto rp = make_response_promise<UuidActorVector>();
            add_media(rp, jsn, media_rate);
            return rp;
        });
}

IvyDataSource::IvyDataSource() : DataSource("Ivy"), module::Module("IvyDataSource") {
    /*add_attributes();*/
    app_name_    = XSTUDIO_GLOBAL_NAME;
    app_version_ = XSTUDIO_GLOBAL_VERSION;

    host_ = get_host_name();
    user_ = get_login_name();

    auto show = get_env("SHOW");
    if (show)
        show_ = *show;
    else
        show_ = "NSFL";

    billing_code_ = show ? *show : std::string("costcentre");
    // billing_code_ = "costcentre";

    auto site = get_env("DNSITEDATA_SHORT_NAME");
    if (site)
        site_ = *site;
    else
        site_ = "gps";
}

template <typename T> void IvyDataSourceActor<T>::update_preferences(const JsonStore &js) {
    try {
        use_stalk_name_for_audio_sources_ = preference_value<bool>(
            js, "/plugin/data_source/ivy/use_stalk_name_for_audio_sources");
        enable_audio_autoload_ =
            preference_value<bool>(js, "/plugin/data_source/ivy/enable_audio_autoload");
        default_audio_source_ =
            preference_value<std::string>(js, "/plugin/data_source/ivy/default_audio_source");

        data_source_.set_app_id(
            preference_value<std::string>(js, "/plugin/data_source/ivy/pipequery/app_id"));
        data_source_.set_app_key(
            preference_value<std::string>(js, "/plugin/data_source/ivy/pipequery/app_key"));

        auto preferred_vid_source = 
            preference_value<utility::JsonStore>(js, "/plugin/data_source/ivy/preferred_ivy_video_source");

        if (preferred_vid_source.is_array() && preferred_vid_source.size() && preferred_vid_source[0].is_string()) {
            preferred_video_source_.clear();
            for (size_t i = 0; i < preferred_vid_source.size(); ++i) {
                preferred_video_source_.push_back(preferred_vid_source[i].get<std::string>());
            }
        }

    } catch (const std::exception &err) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
    }
}

template <typename T> caf::message_handler IvyDataSourceActor<T>::message_handler_extensions() {
    return caf::message_handler(
        [=](utility::name_atom) -> std::string { return name(); },
        [=](xstudio::broadcast::broadcast_down_atom, const caf::actor_addr &) {},

        // get version uuid..
        [=](data_source::use_data_atom,
            const caf::actor &media) -> result<std::pair<utility::Uuid, std::string>> {
            auto rp = make_response_promise<std::pair<utility::Uuid, std::string>>();
            get_show_stalk_uuid(rp, media);
            return rp;
        },
        [=](json_store::update_atom,
            const JsonStore & /*change*/,
            const std::string & /*path*/,
            const JsonStore &full) {
            return mail(json_store::update_atom_v, full).delegate(actor_cast<caf::actor>(this));
        },

        [=](json_store::update_atom, const JsonStore &js) {
            try {
                update_preferences(js);
            } catch (const std::exception &err) {
                spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
            }
        },
        [=](data_source::use_data_atom,
            const std::string &show,
            const std::vector<caf::uri> &paths) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            std::vector<std::string> ppaths;
            for (const auto &i : paths) {
                // Note: image sequence paths from ivybrowser will cause uri of
                // some_exr.{:04d}.exr .. This will not return a match in pipequery. We need
                // format .#. for the frame numbers instead.
                std::string posix_path = uri_to_posix_path(i);
                posix_path             = utility::replace_once(posix_path, ".{:04d}.", ".#.");
                ppaths.emplace_back(posix_path);
            }

            if (not std::regex_match(show.c_str(), VALID_SHOW_REGEX)) {
                spdlog::warn("{} Invalid show {}", __PRETTY_FUNCTION__, show);
                rp.deliver(make_error(xstudio_error::error, "Invalid show" + show));
                return rp;
            }

            auto httpquery = std::string(
                fmt::format(
                    R"({{
                    files_by_path(show: "{}", paths: ["{}"]){{
                        id, name, path, timeline_range, ondisk_sites{{short_name}}
                        version{{
                            id, name, show{{id, name}}, scope {{id, name}}, kind{{id, name}}, status
                        }},
                    }}
                }})",
                    show,
                    join_as_string(ppaths, "\",\"")));

            http_post_retry(
                httpquery,
                [=](const httplib::Response &response) mutable {
                    try {
                        auto jsn = nlohmann::json::parse(response.body);

                        // spdlog::warn("ivy_load_version_sources {}", jsn.dump(2));

                        if (jsn.count("errors")) {
                            spdlog::warn("{} {}", __PRETTY_FUNCTION__, jsn.dump(2));
                            rp.deliver(make_error(xstudio_error::error, jsn.dump(2)));
                        } else {
                            rp.deliver(JsonStore(jsn));
                        }
                    } catch (const std::exception &err) {
                        spdlog::warn(
                            "{} {} {}", __PRETTY_FUNCTION__, err.what(), response.body);
                        rp.deliver(make_error(
                            xstudio_error::error, "PipeQL failure: " + response.body));
                    }
                },
                [=](const error &err) mutable {
                    log_caf_error(err);
                    rp.deliver(err);
                });

            return rp;
        },

        [=](media_hook::gather_media_sources_atom,
            const caf::actor &media,
            const FrameRate &media_rate) -> result<UuidActorVector> {

            auto rp = make_response_promise<UuidActorVector>();
            // execute the message handler below to get new media sources to add
            // to 'media'
            mail(media_hook::gather_media_sources_atom_v, media, media_rate, true).request(caf::actor_cast<caf::actor>(this), infinite).then(
                [=](const UuidActorVector new_sources) mutable {

                    // now we want to remove any duplicate media sources that might
                    // already exist in 'media'. This is because when you add media
                    // to xSTUDIO from ivybrowser, it first adds the main leaf to
                    // the new media item, then sends 'gather_media_sources_atom' to
                    // this class, which gathers ALL leaves leaving us with a duplicate
                    // leaf. The original (duplicate) leaf messes up our logic for 
                    // picking the 'best' audio and video media source, and therefore 
                    // we strip it out of 'media' here.

                    try {
                        caf::scoped_actor sys(system());
                        auto current_sources = utility::request_receive<utility::UuidActorVector>(*sys, media, media::get_media_source_atom_v);

                        std::vector<MediaReference> new_media_refs;
                        for (const auto &new_source: new_sources) {
                            new_media_refs.push_back(utility::request_receive<utility::MediaReference>(*sys, new_source.actor(), media::media_reference_atom_v));
                        }

                        UuidVector to_remove;
                        for (const auto &current: current_sources) {

                            const auto media_ref = utility::request_receive<utility::MediaReference>(*sys, current.actor(), media::media_reference_atom_v);

                            if (std::find(new_media_refs.begin(), new_media_refs.end(), media_ref) != new_media_refs.end()) {
                                to_remove.push_back(current.uuid());
                            }

                        }

                        if (to_remove.size()) {
                            utility::request_receive<bool>(*sys, media, media::remove_media_source_atom_v, to_remove);
                        }
                    } catch (std::exception & e) {
                        spdlog::warn("{} {}", __PRETTY_FUNCTION__, e.what());
                    }

                    rp.deliver(new_sources);

                },
                [=](caf::error &err) mutable {
                    rp.deliver(err);
                });
            return rp;
        },  

        [=](media_hook::gather_media_sources_atom,
            const caf::actor &media,
            const FrameRate &media_rate,
            bool /*unused*/) -> result<UuidActorVector> {

            // backpopulate an existing media item with more media sources.
            // Called by ourselves from message handler above.

            auto rp = make_response_promise<UuidActorVector>();

            mail(data_source::use_data_atom_v, media)
                .request(caf::actor_cast<caf::actor>(this), infinite)
                .then(
                    [=](const std::pair<utility::Uuid, std::string> &uuid_show) mutable {
                        // spdlog::warn("{} {}", to_string(uuid_show.first), uuid_show.second);
                        // we've got a uuid
                        // get ivy data..
                        if (uuid_show.first.is_null())
                            return rp.deliver(UuidActorVector());

                        // get shotgun data.
                        anon_mail(
                            use_data_atom_v, media, uuid_show.second, uuid_show.first, true)
                            .send(pool_);
                        // delegate.. get sources from ivy

                        // this will now run 'ivy_load_version_sources' to find extra source
                        // (ivy leaves) for the version in 'media_actor'
                        mail(
                            data_source::use_data_atom_v,
                            uuid_show.second,
                            uuid_show.first,
                            media,
                            media_rate)
                            .request(caf::actor_cast<caf::actor>(this), infinite)
                            .then(
                                [=](const UuidActorVector &new_media_sources) mutable {
                                    order_new_media_sources(rp, new_media_sources);
                                },
                                [=](caf::error &err) mutable { rp.deliver(err); });
                    },
                    [=](const error &err) mutable {
                        log_caf_error(err);
                        rp.deliver(UuidActorVector());
                    });

            return rp;
        },

        // drop event, returns a list of media actors.
        [=](data_source::use_data_atom,
            const JsonStore &jsn,
            const FrameRate &media_rate,
            const bool) -> result<UuidActorVector> {
            auto rp = make_response_promise<UuidActorVector>();
            handle_drop(rp, jsn, media_rate);
            return rp;
        },

        // create audio sources from stem..
        [=](use_data_atom,
            const std::string &show,
            const utility::Uuid &stem_uuid,
            const FrameRate &media_rate,
            const bool pointless) -> result<UuidActorVector> {
            // get pipequery data.
            if (!enable_audio_autoload_) return UuidActorVector();
            auto rp = make_response_promise<UuidActorVector>();
            ivy_load_audio_sources(rp, show, stem_uuid, media_rate, utility::UuidActorVector());
            return rp;
        },

        // run query..
        [=](get_data_atom, const std::string &query) -> result<utility::JsonStore> {
            // get pipequery data.
            auto rp = make_response_promise<utility::JsonStore>();
            pipequery(rp, query);
            return rp;
        },

        // get version
        [=](get_data_atom,
            const std::string &show,
            const utility::Uuid &version_id) -> result<utility::JsonStore> {
            // get pipequery data.
            auto rp = make_response_promise<utility::JsonStore>();
            get_version(rp, show, version_id);
            return rp;
        },

        // This handler is run only from the one directly below. It enables
        // us to chain two a-sync requests.
        [=](use_data_atom,
            const std::string &show,
            const utility::Uuid &dnuuid,
            const caf::actor &media_actor,
            const FrameRate &media_rate,
            const bool /*dummy*/) -> result<UuidActorVector> {
            // get pipequery data.
            auto rp = make_response_promise<UuidActorVector>();
            ivy_load_version_sources(rp, show, dnuuid, media_actor, media_rate);
            return rp;
        },

        // create media sources from stalk..
        [=](use_data_atom,
            const std::string &show,
            const utility::Uuid &dnuuid,
            const caf::actor &media_actor,
            const FrameRate &media_rate) -> result<UuidActorVector> {
            // get pipequery data.
            auto rp = make_response_promise<UuidActorVector>();
            mail(use_data_atom_v, show, dnuuid, media_actor, media_rate, true).request(
                caf::actor_cast<caf::actor>(this), infinite).then(
                    [=](UuidActorVector new_media_sources) mutable {
                        // this applies ordering of 
                        rp.delegate(caf::actor_cast<caf::actor>(this), new_media_sources);
                    },
                    [=](caf::error &err) mutable {
                        rp.deliver(err);
                    });
            return rp;
        },

        // handle ivy URI
        [=](use_data_atom,
            const caf::uri &uri,
            const FrameRate &media_rate) -> result<UuidActorVector> {
            if (uri.scheme() != "ivy")
                return UuidActorVector();

            if (to_string(uri.authority()) == "load") {
                auto rp = make_response_promise<UuidActorVector>();
                ivy_load(rp, uri, media_rate);
                return rp;
            } else {
                spdlog::warn(
                    "Invalid Ivy action {} {}", to_string(uri.authority()), to_string(uri));
            }
            return UuidActorVector();
        },

        // handle ivy URI
        [=](use_data_atom,
            const caf::uri &uri,
            const FrameRate &media_rate,
            const bool create_playlist) -> result<UuidActorVector> {
            if (uri.scheme() != "ivy")
                return UuidActorVector();

            if (to_string(uri.authority()) == "load") {
                auto rp = make_response_promise<UuidActorVector>();
                ivy_load(rp, uri, media_rate);
                return rp;
            } else {
                spdlog::warn(
                    "Invalid Ivy action {} {}", to_string(uri.authority()), to_string(uri));
            }
            return UuidActorVector();
        },
        [=](const UuidActorVector &new_media_sources) -> result<UuidActorVector> {
            // this message comes from a worker. It wants us to order 
            // new_media_sources according to our preferences.
            auto rp = make_response_promise<UuidActorVector>();
            order_new_media_sources(rp, new_media_sources);
            return rp;
        }
    );
}

template <typename T>
IvyDataSourceActor<T>::IvyDataSourceActor(caf::actor_config &cfg, const utility::JsonStore &)
    : caf::event_based_actor(cfg) {

    spdlog::debug("Created IvyDataSourceActor {}", name());

    data_source_.set_parent_actor_addr(actor_cast<caf::actor_addr>(this));

    http_ = spawn<http_client::HTTPClientActor>(CPPHTTPLIB_CONNECTION_TIMEOUT_SECOND, 60, 60);
    link_to(http_);

    try {
        auto prefs = GlobalStoreHelper(system());
        JsonStore j;
        join_broadcast(this, prefs.get_group(j));
        update_preferences(j);
    } catch (const std::exception &err) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
    }

    size_t worker_count = 5;
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

    pool_ = caf::actor_pool::make(
        system(),
        worker_count,
        [&] { return system().template spawn<IvyMediaWorker>(actor_cast<caf::actor>(this)); },
        caf::actor_pool::round_robin());
    link_to(pool_);
#pragma GCC diagnostic pop

    system().registry().put(ivy_registry, this);
}

template <typename T> void IvyDataSourceActor<T>::on_exit() {
    system().registry().erase(ivy_registry);
}

httplib::Headers IvyDataSource::get_headers() const {
    auto headers = httplib::Headers(
        {// {"Host", host_},
         {"Content-Type", "application/graphql"},
         {"X-Client-App-Name", to_lower(app_name_)},
         {"X-Client-App-Version", app_version_},
         {"X-Client-Billing-Code", billing_code_},
         {"X-Client-Site", site_},
         {"X-Client-User", user_},
         {"X-Client-host", host_}});

    if (not app_id_.empty())
        headers.insert(std::make_pair("x-app-id", app_id_));

    if (not app_key_.empty())
        headers.insert(std::make_pair("x-app-key", app_key_));

    return headers;
}


void IvyMediaWorker::add_sources_to_media(
    caf::typed_response_promise<utility::UuidActorVector> rp,
    const JsonStore &jsn,
    const FrameRate &media_rate,
    const std::vector<std::pair<std::string, UuidActor>> &sources) {

    // it's a beauty !
    std::vector<std::pair<std::string, std::vector<std::pair<std::string, UuidActor>>>>
        media_list;
    bool decompose = false;
    auto name      = jsn.at("name").get<std::string>();

    utility::UuidActorVector result;

    try {
        const auto kind = jsn.at("kind").at("id").get<std::string>();
        if (kind == "psref")
            decompose = true;
    } catch (...) {
    }


    if (decompose) {
        std::map<std::string, std::vector<std::pair<std::string, UuidActor>>> bucket;
        auto strip_ext = std::regex(R"(_(EXR|TIFF|JPEG)$)");

        for (const auto &i : sources) {
            auto media_name = name + " - " + i.first;

            media_name = std::regex_replace(media_name, strip_ext, "");

            if (not bucket.count(media_name))
                bucket[media_name] = std::vector<std::pair<std::string, UuidActor>>();

            bucket[media_name].emplace_back(std::make_pair(i.first, i.second));
        }

        for (const auto &i : bucket)
            media_list.emplace_back(std::make_pair(i.first, i.second));
    } else {
        media_list.emplace_back(std::make_pair(name, sources));
    }

    for (const auto &i : media_list) {

        UuidActorVector media_sources;
        for (const auto &j : i.second) {
            media_sources.push_back(j.second);
        }

        auto uuid  = utility::Uuid::generate();
        auto media = spawn<media::MediaActor>(i.first, uuid);

        try {
            // Here we look for an OTIO sidecar file that might be a leaf of the stalk.
            // This is FEAT ANIM pipeline only. We get metadata from the otio and
            // add it to the media actor so it can be used later when exporting
            // otios from xSTUDIO that are then processed by FEAT pipeline steps
            // like the 'shot breakout' tool. (PTSUP-342318)
            const auto &ivy_files = jsn.at("files");
            caf::scoped_actor sys{system()};
            for (const auto &i : ivy_files) {
                if (i.contains("name") && i.at("name") == "otio") {

                    read_otio_sidecar(i.at("path"), media, sys);
                    break;
                }
            }
        } catch (std::exception &) {
        }

        anon_mail(
            json_store::set_json_atom_v, utility::Uuid(), jsn, IvyMetadataPath + "/version")
            .send(media);

        result.emplace_back(UuidActor(uuid, media));

        // only bother with shotgun  / audio on single media
        if (media_list.size() == 1)
            try {
                anon_mail(
                    data_source::use_data_atom_v,
                    media,
                    jsn.at("show").get<std::string>(),
                    utility::Uuid(jsn.at("id")),
                    true)
                    .send(caf::actor_cast<caf::actor>(this));
            } catch (...) {
            }

        // this step finds audio sources to add to the media item
        mail(
            use_data_atom_v,
            jsn.at("show").get<std::string>(),
            jsn.at("scope").at("id").get<Uuid>(),
            media_rate,
            true)
            .request(ivy_actor_, infinite)
            .then(
                [=](const UuidActorVector &uas) mutable {

                    // add any audio sources to the media_sources we've already
                    // constructed
                    media_sources.insert(media_sources.end(), uas.begin(), uas.end());

                    // get the ivy actor to order them to respect our preference
                    // for best audio and video source
                    mail(media_sources).request(ivy_actor_, infinite).then(
                        [=](const UuidActorVector &ordererd_media_sources) mutable {
                            anon_mail(media::add_media_source_atom_v, ordererd_media_sources).send(media);
                        },
                        [=](const error &err) mutable {
                            log_caf_error(err);
                            anon_mail(media::add_media_source_atom_v, media_sources).send(media);
                        });

                },
                [=](const error &err) mutable {
                    log_caf_error(err);
                    rp.deliver(err);
                });
    }

    rp.deliver(result);
}

void IvyMediaWorker::add_media_source(
    caf::typed_response_promise<utility::UuidActor> rp,
    const JsonStore &jsn,
    const FrameRate &media_rate,
    const bool use_stalk_name_for_audio_sources) {

    // get info on file...
    FrameList frame_list;
    try {

        auto uri = parse_cli_posix_path(jsn.at("path"), frame_list, false);

        auto name = jsn.at("name").get<std::string>();

        if (jsn.at("version").at("kind").at("name") == "Audio") {
            auto label     = std::string();
            auto type      = std::string();
            auto actor     = std::string();
            auto character = std::string();
            auto language  = std::string();
            auto camera    = std::string();

            for (const auto &nt : jsn.at("version").at("name_tags")) {
                if (nt.at("name") == "label") {
                    label = nt.at("value");
                    name  = label;
                } else if (nt.at("name") == "type") {
                    type = nt.at("value");
                    name = type;
                } else if (nt.at("name") == "actor") {
                    actor = nt.at("value");
                } else if (nt.at("name") == "character") {
                    character = nt.at("value");
                } else if (nt.at("name") == "language") {
                    language = nt.at("value");
                } else if (nt.at("name") == "camera_type") {
                    camera = nt.at("value");
                }
            }

            if (not actor.empty() or not character.empty() or not language.empty() or
                not camera.empty()) {
                name = join_as_string(
                    {type, actor, character, camera, language, label}, "-", true);
            } else if (not label.empty() and not type.empty()) {
                name = label + "-" + type;
            } else if (
                use_stalk_name_for_audio_sources && jsn.at("version").contains("name") &&
                jsn.at("version").at("name").is_string()) {

                // here, name == ivy leaf name. Sometimes ivy leaf name is useful, other times
                // it's not.... that's the pipeline for you! When the ivy leaf name is not very
                // useful (e.g. it's called 'main' or 'character') then the stalkname might be
                // more useful. So here, we show the stalkname AND the ivy leaf name. This can
                // make the final string pretty long but we'll have to live with that.
                name = jsn.at("version").at("name").get<std::string>() + " (" + name + ")";
            }
        }

        const auto source_uuid = Uuid::generate();
        auto source            = frame_list.empty()
                                     ? spawn<media::MediaSourceActor>(name, uri, media_rate, source_uuid)
                                     : spawn<media::MediaSourceActor>(
                                name, uri, frame_list, media_rate, source_uuid);
        anon_mail(json_store::set_json_atom_v, jsn, IvyMetadataPath + "/file").send(source);

        rp.deliver(UuidActor(source_uuid, source));
    } catch (const std::exception &err) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
        rp.deliver(make_error(xstudio_error::error, err.what()));
    }
}

void IvyMediaWorker::add_media(
    caf::typed_response_promise<utility::UuidActorVector> rp,
    const JsonStore &jsn,
    const FrameRate &media_rate) {

    auto count   = std::make_shared<int>(jsn.at("files").size());
    auto sources = std::make_shared<std::vector<std::pair<std::string, UuidActor>>>();

    for (const auto &i : jsn.at("files")) {
        // check we want it..
        // let SOURCE in, as it's sometimes useful.
        if (i.at("type") == "METADATA" or i.at("type") == "THUMBNAIL") {
            (*count)--;
            continue;
        }

        // need to filter unsupported leafs..
        FrameList frame_list;
        try {
            auto uri = parse_cli_posix_path(i.at("path"), frame_list, false);
            if (not is_file_supported(uri) or not server_path_or_local(uri)) {
                (*count)--;
                continue;
            }
        } catch (const std::exception &err) {
            spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
            (*count)--;
            continue;
        }

        mail(media::add_media_source_atom_v, JsonStore(i), media_rate)
            .request(caf::actor_cast<caf::actor>(this), infinite)
            .then(
                [=](const UuidActor &ua) mutable {
                    if (not ua.uuid().is_null())
                        sources->emplace_back(std::make_pair(i.at("name"), ua));
                    (*count)--;
                    if (not(*count))
                        add_sources_to_media(rp, jsn, media_rate, *sources);
                },
                [=](error &err) mutable {
                    log_caf_error(err);
                    (*count)--;
                    if (not(*count))
                        add_sources_to_media(rp, jsn, media_rate, *sources);
                });
    }
}


void IvyMediaWorker::get_show_stalk_uuid(
    caf::typed_response_promise<std::pair<utility::Uuid, std::string>> rp,
    const caf::actor &media) {
    mail(media::media_reference_atom_v)
        .request(media, infinite)
        .then(
            [=](const std::vector<MediaReference> &mr) mutable {
                static std::regex res_re(R"(^\d+x\d+$)");
                std::cmatch m;
                auto dnuuid = utility::Uuid();
                auto show   = std::string();

                // turn paths into possible dir locations...
                std::set<fs::path> paths;
                for (const auto &i : mr) {
                    auto tmp            = fs::path(uri_to_posix_path(i.uri())).parent_path();
                    const auto filename = tmp.filename().string();

                    if (std::regex_match(filename.c_str(), m, res_re)) {
                        // depth is sort of random..
                        // we recurse up till we reach the TWIGTYPE level e.g. SHOT/CG
                        tmp = tmp.parent_path();
                        paths.insert(tmp);

                        while (true) {
                            tmp      = tmp.parent_path();
                            auto str = tmp.string();
                            if (std::count_if(str.begin(), str.end(), [](char c) {
                                    return c == '/';
                                }) < 5)
                                break;
                            paths.insert(tmp);
                        }
                    } else {
                        // movie path...
                        // extract
                        // best try...
                        auto stalk = filename;
                        tmp        = tmp.parent_path();
                        auto type  = to_upper(filename);
                        if (type == "ELMR")
                            type = "ELEMENT";
                        else if (type == "CGR")
                            type = "CG";

                        tmp = tmp.parent_path();
                        tmp = tmp.parent_path(); // FIXED bug in fs::filesystem.
                        tmp /= type;
                        tmp /= stalk;
                        paths.insert(tmp);
                    }
                }

                for (const auto &i : paths) {
                    try {
                        if (fs::is_directory(i)) {
                            // iterate looking for stalk..
                            for (auto const &de : std::filesystem::directory_iterator{i}) {
                                auto fn = de.path().filename().string();
                                if (starts_with(fn, ".stalk_")) {
                                    // extract uuid..
                                    const auto dirname = i.string();
                                    if (std::regex_match(dirname.c_str(), m, SHOW_REGEX)) {
                                        dnuuid = utility::Uuid(fn.substr(7));
                                        show   = m[1];
                                    }
                                    break;
                                }
                            }
                        }
                    } catch (...) {
                    }
                    if (not dnuuid.is_null())
                        break;
                }

                // spdlog::warn("{} {}", to_string(dnuuid), show);
                rp.deliver(std::make_pair(dnuuid, show));
            },
            [=](const error &err) mutable {
                log_caf_error(err);
                rp.deliver(err);
            });
}


void IvyMediaWorker::get_shotgun_metadata(
    caf::typed_response_promise<bool> rp,
    const caf::actor &media,
    const std::string &project,
    const utility::Uuid &stalk_dnuuid) {

    get_shotgun_version(rp, media, project, stalk_dnuuid);
}

void IvyMediaWorker::get_shotgun_version(
    caf::typed_response_promise<bool> rp,
    const caf::actor &media,
    const std::string &project,
    const utility::Uuid &stalk_dnuuid) {

    auto shotgun_actor = system().registry().template get<caf::actor>("SHOTBROWSER");

    if (not shotgun_actor)
        rp.deliver(false);
    else {
        // check it's not already there..
        mail(json_store::get_json_atom_v, utility::Uuid(), ShotgunMetadataPath + "/version")
            .request(media, infinite)
            .then(
                [=](const JsonStore &jsn) mutable {
                    try {
                        spdlog::debug("ivy {}", jsn.dump(2));
                        get_shotgun_shot(
                            rp,
                            media,
                            jsn.at("relationships").at("project").at("data").value("id", 0),
                            jsn.at("relationships").at("entity").at("data").value("id", 0));
                    } catch (const std::exception &err) {
                        spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
                        rp.deliver(false);
                    }
                },
                [=](const error &err) mutable {
                    // get from shotgun..
                    auto jsre        = JsonStore(GetVersionIvyUuid);
                    jsre["ivy_uuid"] = to_string(stalk_dnuuid);
                    jsre["job"]      = project;

                    mail(data_source::get_data_atom_v, jsre)
                        .request(shotgun_actor, infinite)
                        .then(
                            [=](const JsonStore &jsn) mutable {
                                if (jsn.count("payload")) {
                                    mail(
                                        json_store::set_json_atom_v,
                                        utility::Uuid(),
                                        JsonStore(jsn.at("payload")),
                                        ShotgunMetadataPath + "/version")
                                        .request(media, infinite)
                                        .then(
                                            [=](const bool result) mutable {
                                                try {
                                                    get_shotgun_shot(
                                                        rp,
                                                        media,
                                                        jsn.at("payload")
                                                            .at("relationships")
                                                            .at("project")
                                                            .at("data")
                                                            .value("id", 0),
                                                        jsn.at("payload")
                                                            .at("relationships")
                                                            .at("entity")
                                                            .at("data")
                                                            .value("id", 0));
                                                } catch (const std::exception &err) {
                                                    spdlog::warn(
                                                        "{} {}",
                                                        __PRETTY_FUNCTION__,
                                                        err.what());
                                                    rp.deliver(false);
                                                }
                                            },
                                            [=](const error &err) mutable {
                                                rp.deliver(false);
                                            });
                                } else {
                                    rp.deliver(false);
                                }
                            },
                            [=](const error &err) mutable {
                                // get from shotgun..
                                rp.deliver(false);
                            });
                });
    }
}

void IvyMediaWorker::get_shotgun_shot(
    caf::typed_response_promise<bool> rp,
    const caf::actor &media,
    const int project_id,
    const int shot_id) {

    auto shotgun_actor = system().registry().template get<caf::actor>("SHOTBROWSER");

    if (not shotgun_actor)
        rp.deliver(false);
    else {
        // check it's not already there..
        mail(json_store::get_json_atom_v, utility::Uuid(), ShotgunMetadataPath + "/shot")
            .request(media, infinite)
            .then(
                [=](const JsonStore &jsn) mutable { rp.deliver(true); },
                [=](const error &err) mutable {
                    // get from shotgun..
                    try {
                        auto shotreq          = JsonStore(GetShotFromId);
                        shotreq["shot_id"]    = shot_id;
                        shotreq["project_id"] = project_id;

                        mail(get_data_atom_v, shotreq)
                            .request(shotgun_actor, infinite)
                            .then(
                                [=](const JsonStore &jsn) mutable {
                                    try {
                                        if (not jsn.empty()) {
                                            anon_mail(
                                                json_store::set_json_atom_v,
                                                utility::Uuid(),
                                                jsn,
                                                ShotgunMetadataPath + "/shot")
                                                .send(media);
                                            rp.deliver(true);
                                        } else {
                                            rp.deliver(false);
                                        }
                                    } catch (const std::exception &err) {
                                        rp.deliver(false);
                                        spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
                                    }
                                },
                                [=](const error &err) mutable {
                                    rp.deliver(false);
                                    log_caf_error(err);
                                });
                    } catch (const std::exception &err) {
                        rp.deliver(false);
                        spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
                    }
                });
    }
}

template <typename T>
void IvyDataSourceActor<T>::ivy_load(
    caf::typed_response_promise<utility::UuidActorVector> rp,
    const caf::uri &uri,
    const utility::FrameRate &media_rate) {

    auto query = uri.query();

    if (query.count("type") and query["type"] == "Version" and query.count("show") and
        query.count("ids")) {
        ivy_load_version(rp, uri, media_rate);
    } else if (
        query.count("type") and query["type"] == "File" and query.count("show") and
        query.count("ids")) {
        ivy_load_file(rp, uri, media_rate);
    } else {
        spdlog::warn("Invalid Ivy action WOZZ {}, requires type, id", to_string(uri));
        rp.deliver(utility::UuidActorVector());
    }
}

// load stalk as vector of sources.
template <typename T>
void IvyDataSourceActor<T>::get_version(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &show,
    const utility::Uuid &stalk_dnuuid) {

    if (not std::regex_match(show.c_str(), VALID_SHOW_REGEX)) {
        spdlog::warn("{} Invalid show {}", __PRETTY_FUNCTION__, show);
        return rp.deliver(make_error(xstudio_error::error, "Invalid show" + show));
    }

    auto httpquery = std::string(
        fmt::format(
            R"({{
            versions_by_id(show: "{}", ids: ["{}"]){{
                id, name, show{{name}}, number{{major,minor,micro}}, kind{{id,name}},scope{{id,name}}, status
                files{{
                    id,name,path,timeline_range,ondisk_sites{{short_name}},type,version{{id,name,kind{{id,name}},scope{{id,name}}}}
                }},
            }}
        }})",
            show,
            to_string(stalk_dnuuid)));

    http_post_retry(
        httpquery,
        [=](const httplib::Response &response) mutable {
            try {
                auto jsn = nlohmann::json::parse(response.body);
                if (jsn.count("errors")) {
                    spdlog::warn("{} {}", __PRETTY_FUNCTION__, jsn.dump(2));
                    rp.deliver(make_error(xstudio_error::error, "Ivy Query Failed"));
                } else {
                    rp.deliver(jsn);
                }
            } catch (const std::exception &err) {
                spdlog::warn("{} {} {}", __PRETTY_FUNCTION__, err.what(), response.body);
                rp.deliver(
                    make_error(xstudio_error::error, "PipeQL failure: " + response.body));
            }
        },
        [=](error &err) mutable {
            log_caf_error(err);
            rp.deliver(std::move(err));
        });
}

template <typename T>
void IvyDataSourceActor<T>::ivy_load_version_sources(
    caf::typed_response_promise<utility::UuidActorVector> rp,
    const std::string &show,
    const utility::Uuid &stalk_dnuuid,
    const caf::actor &media_actor,
    const utility::FrameRate &media_rate) {

    mail(get_data_atom_v, show, stalk_dnuuid)
        .request(caf::actor_cast<caf::actor>(this), infinite)
        .then(
            [=](const JsonStore &jsn) mutable {
                // spdlog::warn("{}", jsn.dump(2));
                // we got valid results..
                // get number of leafs

                const auto &ivy_files = jsn.at("data").at("versions_by_id").at(0).at("files");

                if (media_actor) {
                    anon_mail(
                        json_store::set_json_atom_v,
                        utility::Uuid(),
                        JsonStore(jsn.at("data").at("versions_by_id").at(0)),
                        IvyMetadataPath + "/version")
                        .send(media_actor);
                }

                const auto scope_uuid =
                    jsn.at("data").at("versions_by_id").at(0).at("scope").at("id").get<Uuid>();

                auto files = JsonStore(R"([])"_json);
                for (const auto &i : ivy_files) {

                    // check we want it..
                    if (i.at("type") == "METADATA" or i.at("type") == "THUMBNAIL") {
                        continue;
                    }

                    // [XSTUDIO-3509] - FEAT anim include an otio sidecar file with
                    // some outputs (like playblasts). Here we store that path as
                    // metadata so we can potentially make use if it later.
                    if (i.contains("name") && i.at("name") == "otio" && media_actor) {

                        caf::scoped_actor sys{system()};
                        read_otio_sidecar(i.at("path"), media_actor, sys);
                    }

                    // need to filter unsupported leafs..
                    FrameList frame_list;
                    try {
                        auto uri = parse_cli_posix_path(i.at("path"), frame_list, false);
                        if (is_file_supported(uri) and server_path_or_local(uri))
                            files.push_back(i);
                    } catch (const std::exception &err) {
                        spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
                    }
                    // spdlog::warn("{}", i.at("name"));
                }

                auto count   = std::make_shared<int>(files.size());
                auto results = std::make_shared<UuidActorVector>();
                if (not*count)
                    return rp.deliver(UuidActorVector());

                for (const auto &i : files) {
                    auto payload    = JsonStore(i);
                    payload["show"] = show;
                    mail(media::add_media_source_atom_v, payload, media_rate)
                        .request(pool_, infinite)
                        .then(
                            [=](const UuidActor &ua) mutable {
                                (*count)--;
                                if (not ua.uuid().is_null())
                                    results->push_back(ua);
                                if (not(*count)) {
                                    if (enable_audio_autoload_)
                                        ivy_load_audio_sources(
                                            rp, show, scope_uuid, media_rate, *results);
                                    else
                                        rp.deliver(*results);
                                }
                            },
                            [=](error &err) mutable {
                                (*count)--;
                                if (not(*count)) {
                                    if (enable_audio_autoload_)
                                        ivy_load_audio_sources(
                                            rp, show, scope_uuid, media_rate, *results);
                                    else
                                        rp.deliver(*results);
                                }
                                log_caf_error(err);
                            });
                }
            },

            [=](error &err) mutable {
                // notify media of failure..
                anon_mail(
                    notification_atom_v,
                    utility::Notification::WarnNotification(to_string(err)))
                    .send(media_actor);
                log_caf_error(err);
                rp.deliver(UuidActorVector());
            });
}


// load as vector of media.

template <typename T>
void IvyDataSourceActor<T>::ivy_load_version(
    caf::typed_response_promise<utility::UuidActorVector> rp,
    const caf::uri &uri,
    const utility::FrameRate &media_rate) {

    auto query = uri.query();
    auto ids   = std::string("\"") + join_as_string(split(query["ids"], '|'), "\",\"") + "\"";
    auto show  = query["show"];
    auto httpquery = std::string(
        fmt::format(
            R"({{
            versions_by_id(show: "{}", ids: [{}]){{
                id, name, show{{name}}, number{{major,minor,micro}}, kind{{id,name}},scope{{id,name}}, status
                files{{id,name,path,timeline_range,ondisk_sites{{short_name}},type,version{{id,name,kind{{id,name}},scope{{id,name}}}}}},
            }}
        }})",
            show,
            ids));

    if (not std::regex_match(show.c_str(), VALID_SHOW_REGEX)) {
        spdlog::warn("{} Invalid show {}", __PRETTY_FUNCTION__, show);
        return rp.deliver(make_error(xstudio_error::error, "Invalid show" + show));
    }


    http_post_retry(
        httpquery,
        [=](const httplib::Response &response) mutable {
            try {
                auto jsn = nlohmann::json::parse(response.body);

                if (jsn.count("errors")) {
                    spdlog::warn("{} {}", __PRETTY_FUNCTION__, jsn.dump(2));
                    rp.deliver(UuidActorVector());
                } else {
                    // we got valid results..
                    auto count =
                        std::make_shared<int>(jsn.at("data").at("versions_by_id").size());
                    auto results = std::make_shared<UuidActorVector>();

                    if (not*count)
                        return rp.deliver(UuidActorVector());

                    for (const auto &i : jsn.at("data").at("versions_by_id")) {
                        auto payload = JsonStore(i);

                        // spdlog::warn("ivy_load_version {}", payload.dump(2));

                        payload["show"] = show;

                        mail(playlist::add_media_atom_v, payload, media_rate)
                            .request(pool_, infinite)
                            .then(
                                [=](const UuidActorVector &uav) mutable {
                                    (*count)--;

                                    for (const auto &ua : uav)
                                        if (not ua.uuid().is_null())
                                            results->push_back(ua);

                                    if (not(*count))
                                        rp.deliver(*results);
                                },
                                [=](error &err) mutable {
                                    (*count)--;
                                    if (not(*count))
                                        rp.deliver(*results);
                                    log_caf_error(err);
                                });
                    }
                }
            } catch (const std::exception &err) {
                spdlog::warn("{} {} {}", __PRETTY_FUNCTION__, err.what(), response.body);
                rp.deliver(UuidActorVector());
            }
        },
        [=](error &err) mutable {
            log_caf_error(err);
            rp.deliver(UuidActorVector());
        });
}

template <typename T>
void IvyDataSourceActor<T>::ivy_load_file(
    caf::typed_response_promise<utility::UuidActorVector> rp,
    const caf::uri &uri,
    const utility::FrameRate &media_rate) {

    auto query = uri.query();
    auto ids   = std::string("\"") + join_as_string(split(query["ids"], '|'), "\",\"") + "\"";
    auto show  = query["show"];
    auto httpquery = std::string(
        fmt::format(
            R"({{
            files_by_id(show: "{}", ids: [{}]){{
                id, name, path,timeline_range,ondisk_sites{{short_name}}, type, version{{id,name,kind{{id,name}},scope{{id,name}}}}
            }}
        }})",
            show,
            ids));

    if (not std::regex_match(show.c_str(), VALID_SHOW_REGEX)) {
        spdlog::warn("{} Invalid show {}", __PRETTY_FUNCTION__, show);
        return rp.deliver(make_error(xstudio_error::error, "Invalid show" + show));
    }

    http_post_retry(
        httpquery,
        [=](const httplib::Response &response) mutable {
            try {
                auto jsn = nlohmann::json::parse(response.body);
                // spdlog::warn("ivy_load_file {}", jsn.dump(2));
                // check result and distribuite to loader..
                if (jsn.count("errors")) {
                    spdlog::warn("{} {}", __PRETTY_FUNCTION__, jsn.dump(2));
                    rp.deliver(UuidActorVector());
                } else {
                    auto count = std::make_shared<int>(jsn.at("data").at("files_by_id").size());
                    auto results = std::make_shared<UuidActorVector>();

                    if (not*count)
                        return rp.deliver(UuidActorVector());

                    for (const auto &i : jsn.at("data").at("files_by_id")) {
                        auto payload    = JsonStore(i);
                        payload["show"] = show;

                        // process media files.
                        mail(media::add_media_source_atom_v, payload, media_rate)
                            .request(pool_, infinite)
                            .then(
                                [=](const UuidActor &ua) mutable {
                                    // may have a new media item to add to playlist..
                                    (*count)--;
                                    if (not ua.uuid().is_null()) {
                                        auto uuid = utility::Uuid::generate();

                                        auto media = spawn<media::MediaActor>(
                                            i.at("version").at("name"),
                                            uuid,
                                            utility::UuidActorVector({ua}));
                                        try {
                                            // add shotgun ?
                                            anon_mail(
                                                data_source::use_data_atom_v,
                                                media,
                                                std::string(show),
                                                utility::Uuid(i.at("version").at("id")),
                                                true)
                                                .send(pool_);
                                        } catch (...) {
                                        }

                                        results->push_back(UuidActor(uuid, media));
                                    }
                                    if (not(*count)) {
                                        rp.deliver(*results);
                                    }
                                },
                                [=](error &err) mutable {
                                    (*count)--;
                                    if (not(*count)) {
                                        rp.deliver(*results);
                                    }
                                    log_caf_error(err);
                                });
                    }
                }
            } catch (const std::exception &err) {
                spdlog::warn("{} {} {}", __PRETTY_FUNCTION__, err.what(), response.body);
                rp.deliver(UuidActorVector());
            }
        },
        [=](error &err) mutable {
            log_caf_error(err);
            rp.deliver(UuidActorVector());
        });
}

template <typename T>
void IvyDataSourceActor<T>::handle_drop(
    caf::typed_response_promise<UuidActorVector> rp,
    const JsonStore &jsn,
    const utility::FrameRate &media_rate) {

    auto uris = std::vector<caf::uri>();

    if (jsn.count("application/x-dneg-ivy-entities-v1") and
        not jsn.at("application/x-dneg-ivy-entities-v1").empty()) {
        try {
            auto obj = nlohmann::json::parse(
                jsn.at("application/x-dneg-ivy-entities-v1")[0].get<std::string>());
            // should be a json object...
            for (const auto &entry : obj) {
                try {
                    // name, and path are also available
                    auto uri = caf::make_uri(
                        std::string(
                            fmt::format(
                                "ivy://load?show={}&type={}&ids={}",
                                entry.at("show").get<std::string>(),
                                entry.at("type").get<std::string>(),
                                entry.at("id").get<std::string>())));

                    if (uri)
                        uris.push_back(*uri);
                } catch (const std::exception &err) {
                    spdlog::warn(
                        "{} Invalid drop data {} {}",
                        __PRETTY_FUNCTION__,
                        err.what(),
                        obj.dump(2));
                }
            }
        } catch (const std::exception &err) {
            spdlog::warn("{} Invalid drop data {}", __PRETTY_FUNCTION__, err.what());
        }
    } else if (
        jsn.count("text/plain") and jsn["text/plain"].size() and
        (ends_with(jsn["text/plain"][0].get<std::string>(), " Leaf") or
         ends_with(jsn["text/plain"][0].get<std::string>(), " Stalk"))) {

        for (const auto &i : jsn["text/plain"]) {
            // "movie_dneg (1920x1080) 01bb500c-2b22-416a-a4b3-f8e1b37fd615 Leaf"
            // CG_ldev_pipe_lighting_sgco_test_L010_BEAUTY_v005
            // 8ae34a08-b586-474a-b862-863e9c5bad98 Stalk
            auto terms = resplit(i);

            if (terms.size() >= 3) {
                auto type = "File";
                if (terms[terms.size() - 1] == "Stalk")
                    type = "Version";

                auto uri = caf::make_uri(
                    std::string("ivy://load?show=") + data_source_.show() + "&type=" + type +
                    "&ids=" + terms[terms.size() - 2]);
                if (uri)
                    uris.push_back(*uri);
                // anon_mail(use_data_atom_v, *uri,
                // playlist.second.second).send(caf::actor_cast<caf::actor>(this));
            }
        }
    }

    if (not uris.empty()) {
        auto count = std::make_shared<int>(uris.size());
        auto media = std::make_shared<UuidActorVector>();

        for (const auto &i : uris) {
            mail(use_data_atom_v, i, media_rate)
                .request(caf::actor_cast<caf::actor>(this), infinite)
                .then(
                    [=](const UuidActorVector &uav) mutable {
                        (*count)--;
                        for (const auto &i : uav)
                            media->push_back(i);
                        if (not(*count))
                            rp.deliver(*media);
                    },
                    [=](error &err) mutable {
                        (*count)--;
                        if (not(*count))
                            rp.deliver(*media);
                        log_caf_error(err);
                    });
        }
    } else {
        rp.deliver(UuidActorVector());
    }
}


template <typename T>
void IvyDataSourceActor<T>::get_show_stalk_uuid(
    caf::typed_response_promise<std::pair<utility::Uuid, std::string>> rp,
    const caf::actor &media) {
    mail(json_store::get_json_atom_v, utility::Uuid(), "")
        .request(media, infinite)
        .then(
            [=](const JsonStore &jsn) mutable {
                // spdlog::warn("{}", jsn.dump(2));

                try {
                    return rp.deliver(
                        std::make_pair(
                            utility::Uuid(jsn.at("metadata")
                                              .at("shotgun")
                                              .at("version")
                                              .at("attributes")
                                              .at("sg_ivy_dnuuid")
                                              .get<std::string>()),
                            jsn.at("metadata")
                                .at("shotgun")
                                .at("version")
                                .at("relationships")
                                .at("project")
                                .at("data")
                                .at("name")
                                .get<std::string>()));
                } catch (...) {
                    try {
                        // needs fixing.. purposely broke..
                        // so how do you get the show ????
                        auto path = jsn.at("metadata")
                                        .at("ivy")
                                        .at("version")
                                        .at("files")
                                        .at(0)
                                        .at("path")
                                        .get<std::string>();
                        std::cmatch m;

                        if (std::regex_match(path.c_str(), m, SHOW_REGEX)) {
                            return rp.deliver(
                                std::make_pair(
                                    utility::Uuid(jsn.at("metadata")
                                                      .at("ivy")
                                                      .at("version")
                                                      .at("id")
                                                      .get<std::string>()),
                                    m[1]));
                        } else
                            throw XStudioError("Show not found in ivy metadata");
                    } catch (...) {
                        // try finding via media source paths...
                        // collect media source paths.
                        mail(media::media_reference_atom_v)
                            .request(media, infinite)
                            .then(
                                [=](const std::vector<MediaReference> &refs) mutable {
                                    // collect paths.
                                    auto eshow       = get_env("SHOW");
                                    std::string show = eshow ? *eshow : std::string("");
                                    std::vector<caf::uri> paths;
                                    // spdlog::error("594 {}", show);

                                    for (const auto &mr : refs) {
                                        try {
                                            // extract show...
                                            std::cmatch m;
                                            auto ppath = uri_to_posix_path(mr.uri());
                                            if (std::regex_match(
                                                    ppath.c_str(), m, SHOW_REGEX)) {

                                                show = m[1].str();
                                                paths.push_back(mr.uri());
                                                // spdlog::error("606 {}", show);
                                            }
                                        } catch (const std::exception &err) {
                                            spdlog::warn(
                                                "{} {}", __PRETTY_FUNCTION__, err.what());
                                        }
                                    }

                                    if (not show.empty()) {
                                        // spdlog::error("615 {}", show);

                                        // get stalks from paths
                                        mail(data_source::use_data_atom_v, show, paths)
                                            .request(
                                                caf::actor_cast<caf::actor>(this), infinite)
                                            .then(
                                                [=](const JsonStore &data) mutable {
                                                    try {
                                                        if (data.at("data")
                                                                .at("files_by_path")
                                                                .size()) {
                                                            rp.deliver(
                                                                std::make_pair(
                                                                    data.at("data")
                                                                        .at("files_by_path")
                                                                        .at(0)
                                                                        .at("version")
                                                                        .at("id")
                                                                        .get<Uuid>(),
                                                                    show));
                                                        } else {
                                                            rp.delegate(
                                                                pool_,
                                                                data_source::use_data_atom_v,
                                                                media);
                                                        }
                                                    } catch (const std::exception &err) {
                                                        spdlog::warn(
                                                            "{} {}",
                                                            __PRETTY_FUNCTION__,
                                                            err.what());
                                                        rp.delegate(
                                                            pool_,
                                                            data_source::use_data_atom_v,
                                                            media);
                                                    }
                                                },
                                                [=](const error &err) mutable {
                                                    log_caf_error(err);
                                                    rp.deliver(err);
                                                });
                                    } else {
                                        // last stand... ivy uuid from filesystem.
                                        rp.delegate(pool_, data_source::use_data_atom_v, media);
                                    }
                                },
                                [=](const error &err) mutable {
                                    log_caf_error(err);
                                    rp.deliver(err);
                                });
                    }
                }
            },
            [=](const error &err) mutable {
                log_caf_error(err);
                rp.deliver(err);
            });
}

template <typename T>
void IvyDataSourceActor<T>::http_post_retry(
    const std::string &query,
    std::function<void(const httplib::Response &)> on_success,
    std::function<void(caf::error &)> on_error,
    const int retries,
    const std::chrono::milliseconds delay,
    const std::chrono::milliseconds wait_for) {

    auto on_failure = [=](caf::error &err) mutable {
        if (retries > 0) {
            spdlog::warn(
                "Ivy http request failed, retrying in {}ms ({} left): {}",
                delay.count(),
                retries,
                to_string(err));
            // exponential backoff
            http_post_retry(query, on_success, on_error, retries - 1, delay * 2, delay);
        } else {
            on_error(err);
        }
    };

    auto request = mail(
        http_client::http_post_atom_v,
        data_source_.url(),
        data_source_.path(),
        data_source_.get_headers(),
        query,
        data_source_.content_type());

    if (wait_for.count() > 0) {
        std::move(request).delay(wait_for)
            .request(http_, infinite)
            .then(
                [=](const httplib::Response &response) mutable { on_success(response); },
                on_failure);
    } else {
        std::move(request).request(http_, infinite)
            .then(
                [=](const httplib::Response &response) mutable { on_success(response); },
                on_failure);
    }
}

template <typename T>
void IvyDataSourceActor<T>::pipequery(
    caf::typed_response_promise<utility::JsonStore> rp, const std::string &query) {

    http_post_retry(
        query,
        [=](const httplib::Response &response) mutable {
            try {
                auto jsn = nlohmann::json::parse(response.body);
                rp.deliver(JsonStore(jsn));
            } catch (const std::exception &err) {
                spdlog::warn("{} {} {}", __PRETTY_FUNCTION__, err.what(), response.body);
                rp.deliver(
                    make_error(xstudio_error::error, "PipeQL failure: " + response.body));
            }
        },
        [=](error &err) mutable {
            log_caf_error(err);
            rp.deliver(err);
        });
}

template <typename T>
void IvyDataSourceActor<T>::ivy_load_audio_sources(
    caf::typed_response_promise<utility::UuidActorVector> rp,
    const std::string &show,
    const utility::Uuid &stem_dnuuid,
    const utility::FrameRate &media_rate,
    const utility::UuidActorVector &extend) {

    auto httpquery = std::string(
        fmt::format(
            R"({{
  latest_versions(
    mode: VERSION_NUMBER
    show: "{}"
    scopes: {{
      id: "{}"
    }}
    statuses: APPROVED
    kinds: "aud"
  ) {{
    id
    name
    show{{name}}
    number {{
      major
      minor
      micro
    }}
    kind {{
      id
    }}
    scope{{id,name}}
    name_tags {{name,value}}
    files {{
      id
      name
      path
      timeline_range,
      ondisk_sites{{short_name}},
      type
      version{{
        id
        name
        kind {{id, name}}
        name_tags {{
            name
            value
        }}
        scope{{id,name}}
      }}
    }}
  }}
        }})",
            show,
            to_string(stem_dnuuid)));

    if (not std::regex_match(show.c_str(), VALID_SHOW_REGEX)) {
        spdlog::warn("{} Invalid show {}", __PRETTY_FUNCTION__, show);
        return rp.deliver(make_error(xstudio_error::error, "Invalid show" + show));
    }

    http_post_retry(
        httpquery,
        [=](const httplib::Response &response) mutable {
            try {

                auto jsn = nlohmann::json::parse(response.body);

                if (jsn.count("errors")) {
                    spdlog::warn("{} {}", __PRETTY_FUNCTION__, jsn.dump(2));
                    rp.deliver(extend);
                } else {
                    // we got valid results..
                    // get number of leafs
                    auto files = JsonStore(R"([])"_json);
                    // scan audio versions

                    for (const auto &v : jsn.at("data").at("latest_versions")) {
                        for (const auto &i : v.at("files")) {
                            // check we want it..
                            if (i.at("type") == "METADATA" or i.at("type") == "THUMBNAIL")
                                continue;

                            // need to filter unsupported leafs..
                            FrameList frame_list;

                            try {
                                auto uri =
                                    parse_cli_posix_path(i.at("path"), frame_list, false);
                                if (is_file_supported(uri) and server_path_or_local(uri))
                                    files.push_back(i);
                            } catch (const std::exception &err) {
                                spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
                            }
                        }
                    }

                    // spdlog::warn("{} {}", *count, (*results).size());
                    auto auto_responder     = AutoResponder<UuidActorVector>(files.size(), rp);
                    auto_responder.result() = extend;

                    for (const auto &i : files) {
                        // spdlog::warn("{}", i.dump(2));
                        auto payload    = JsonStore(i);
                        payload["show"] = show;

                        mail(
                            media::add_media_source_atom_v,
                            payload,
                            media_rate,
                            use_stalk_name_for_audio_sources_)
                            .request(pool_, infinite)
                            .then(
                                [=](const UuidActor &ua) mutable {
                                    if (not ua.uuid().is_null())
                                        auto_responder.result().push_back(ua);
                                    auto_responder.decrement();
                                },
                                [=](error &err) mutable {
                                    auto_responder.decrement(err);
                                    log_caf_error(err);
                                });
                    }
                }
            } catch (const std::exception &err) {
                spdlog::warn("{} {} {}", __PRETTY_FUNCTION__, err.what(), response.body);
                rp.deliver(extend);
            }
        },
        [=](error &err) mutable {
            log_caf_error(err);
            rp.deliver(extend);
        });
}

template <typename T>
void IvyDataSourceActor<T>::order_new_media_sources(
    caf::typed_response_promise<utility::UuidActorVector> rp,
    const UuidActorVector &new_media_sources) {

    // we are adding one or more (and often many) new media sources to a media item.
    // The sources are ivy 'leafs', and often the sources are audio files.
    // In Feat. Anim. there are several audio leafs, usually including 'ax', 'dx'
    // 'sfxdx', 'mx' etc.
    //
    // At this point, new_media_sources ius randomised and depends which of our
    // ivy pool actors returned fastest when building the media sources.
    //
    // We will now order new_media_sources alphabetically according to the name,
    // but also ensuring that a source with a name that matches
    // default_audio_source_ is always first.
    // This means that when these sources are added to the Media item the
    // default_audio_source_ audio source will always be chosen as the audio
    // source, as long as there wasn't already an audio source set on the
    // Media item.

    if (new_media_sources.empty()) {
        rp.deliver(new_media_sources);
        return;
    }

    auto ord = [=](const std::string &a) -> int {
        auto ff = std::find(preferred_video_source_.begin(), preferred_video_source_.end(), a);
        if (ff != preferred_video_source_.end()) {
            return std::distance(preferred_video_source_.begin(), ff);
        }
        return std::numeric_limits<int>::max();
    };

    std::string alt = fmt::format("({})", default_audio_source_);
    fan_out_request<policy::select_all>(
        vector_to_caf_actor_vector(new_media_sources), infinite, utility::detail_atom_v)
        .then(
            [=](std::vector<ContainerDetail> details) mutable {
                // sort alphabetically, except for source with name matching
                // default_audio_source_ which will be first in the list
                std::sort(
                    details.begin(), details.end(), [=](const auto &a, const auto &b) -> bool {
                        if (a.name_ == default_audio_source_ || a.name_.find(alt) != std::string::npos)
                            return true;
                        if (b.name_ == default_audio_source_ || b.name_.find(alt) != std::string::npos)
                            return false;

                        int a_ord = ord(a.name_);
                        int b_ord = ord(b.name_);
                        if (a_ord != b_ord) return a_ord < b_ord;
                        return a.name_ < b.name_;

                    });

                utility::UuidActorVector reordered;
                for (const auto &i : details) {
                    for (const auto &j : new_media_sources) {
                        if (j.uuid() == i.uuid_) {
                            reordered.push_back(j);
                        }
                    }
                }

                rp.deliver(reordered);
            },
            [=](caf::error &err) mutable {
                log_caf_error(err);
                rp.deliver(new_media_sources);
            });
}

void read_otio_sidecar(
    const std::string &otio_path, const caf::actor &media_actor, caf::scoped_actor &sys) {

    /*
    http://jira.dneg.com/browse/XSTUDIO-3509

    FEAT Anim RLO has been adding an OTIO sidecar to some outputs (like playblasts). This sets
    'suggested' frame ranges for the media for insertion into the RLO cut. It comes from the
    client edit and here we use it to set 'suggested' frame range for the media to be used later
    in the conform engine fallback behaviour. See
    TimelineActor::auto_insert_media_at_playhead_clip and
    TimelineActor::auto_replace_media_at_playhead_clip for where it gets used.

    Arguably this is DNEG business logic polluting the core classes, but the frame handles
    suggestion metadata could be generic and of use to other studios so we will keep it here for
    now.

    */

    namespace otio = opentimelineio::OPENTIMELINEIO_VERSION;

    try {

        otio::ErrorStatus error_status;
        auto timeline =
            otio::SerializableObject::Retainer<otio::Timeline>(dynamic_cast<otio::Timeline *>(
                otio::Timeline::from_json_file(otio_path, &error_status)));
        if (otio::is_error(error_status)) {
            throw std::runtime_error(error_status.full_description.c_str());
        }
        if (timeline) {

            for (const auto &vid_track : timeline->video_tracks()) {
                for (const auto &clip : vid_track->children()) {
                    if (auto clip_ptr = dynamic_cast<otio::Clip *>(&(*clip))) {

                        utility::JsonStore clip_meta;
                        try {
                            otio::ErrorStatus err;
                            auto clip_meta =
                                nlohmann::json::parse(clip_ptr->to_json_string(&err, {}, 0));
                            if (clip_meta.contains("metadata")) {
                                request_receive<bool>(
                                    *sys,
                                    media_actor,
                                    json_store::set_json_atom_v,
                                    utility::Uuid(),
                                    JsonStore(clip_meta.at("metadata")),
                                    "/metadata/conform/otio_sidecar_metadata");
                            }
                            /*if (clip_meta.count("metadata"))
                                clip_metadata = JsonStore(clip_meta.at("metadata"));*/

                        } catch (const std::exception &err) {
                            spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
                        }

                        if (clip_ptr->source_range() && clip_ptr->media_reference() &&
                            clip_ptr->media_reference()->available_range()) {

                            if (clip_ptr->source_range()->start_time() !=
                                    clip_ptr->media_reference()
                                        ->available_range()
                                        ->start_time() ||
                                clip_ptr->source_range()->duration() !=
                                    clip_ptr->media_reference()
                                        ->available_range()
                                        ->duration()) {

                                request_receive<bool>(
                                    *sys,
                                    media_actor,
                                    json_store::set_json_atom_v,
                                    utility::Uuid(),
                                    JsonStore(
                                        {{"otio_sidecar", otio_path},
                                         {"start_frame",
                                          clip_ptr->source_range()->start_time().to_frames()},
                                         {"duration_frames",
                                          clip_ptr->source_range()->duration().to_frames()}}),
                                    "/metadata/conform/suggested_clip_range");


                                return;
                            }
                        }
                    }
                }
            }
        }

    } catch (std::exception &e) {
        spdlog::warn("{} {}", __PRETTY_FUNCTION__, e.what());
    }
}


extern "C" {
plugin_manager::PluginFactoryCollection *plugin_factory_collection_ptr() {
    return new plugin_manager::PluginFactoryCollection(
        std::vector<std::shared_ptr<plugin_manager::PluginFactory>>(
            {std::make_shared<DataSourcePlugin<IvyDataSourceActor<IvyDataSource>>>(
                Uuid("3dae2d56-8ac5-4b88-b923-5ac03eefe4c3"),
                "Ivy",
                "DNeg",
                "Ivy Data Source",
                semver::version("1.0.0"))}));
}
}
