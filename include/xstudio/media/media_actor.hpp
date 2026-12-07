// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <caf/all.hpp>
#include <limits>

#include "xstudio/media/media.hpp"
#include "xstudio/utility/container.hpp"
#include "xstudio/utility/json_store.hpp"
#include "xstudio/json_store/json_store_handler.hpp"
#include "xstudio/utility/tree.hpp"
#include "xstudio/utility/uuid.hpp"
#include "xstudio/utility/notification_handler.hpp"

namespace xstudio::media {
class MediaActor : public caf::event_based_actor {
  public:
    // MediaActor(
    //     caf::actor_config &cfg,
    //     const std::string &name            = "Unnamed",
    //     const utility::Uuid &uuid          = utility::Uuid(),
    //     caf::actor submedia                = caf::actor(),
    //     const utility::Uuid &submedia_uuid = utility::Uuid());

    MediaActor(
        caf::actor_config &cfg,
        const std::string &name              = "Unnamed",
        const utility::Uuid &uuid            = utility::Uuid(),
        const utility::UuidActorVector &srcs = utility::UuidActorVector());

    MediaActor(caf::actor_config &cfg, const utility::JsonStore &jsn, const bool async = false);
    ~MediaActor() override = default;

    caf::message_handler message_handler();

    caf::behavior make_behavior() override {
        return message_handler().or_else(base_.container_message_handler(this))
                .or_else(notification_.message_handler(this, base_.event_group()))
                .or_else(utility::NotificationHandler::default_event_handler());
    }
    [[nodiscard]] const char *name() const override { return NAME.c_str(); }
    static caf::message_handler default_event_handler();

  private:
    inline static const std::string NAME = "MediaActor";
    void init();

    void deserialise(const utility::JsonStore &jsn);

    void add_or_rename_media_source(
        const utility::MediaReference &ref,
        const std::string &name,
        const std::vector<utility::MediaReference> &existing_source_refs,
        const bool set_as_current_source);

    void clone_bookmarks_to(
        caf::typed_response_promise<utility::UuidUuidActor> rp,
        const utility::UuidUuidActor &uua,
        caf::actor src_bookmark,
        caf::actor dst_bookmark);

    void switch_current_source_to_named_source(
        caf::typed_response_promise<bool> rp,
        const std::string &source_name,
        const media::MediaType mt,
        const bool auto_select_source_if_failed = false);

    void auto_set_current_source(
        const media::MediaType media_type, caf::typed_response_promise<bool> rp);

    void update_human_readable_details(caf::typed_response_promise<utility::JsonStore> rp);

    void build_media_list_info(caf::typed_response_promise<utility::JsonStore> rp);

    void display_info_item(
        const utility::JsonStore item_query_info,
        caf::typed_response_promise<utility::JsonStore> rp);

    void duplicate(
        caf::typed_response_promise<utility::UuidUuidActor> rp,
        caf::actor src_bookmarks,
        caf::actor dst_bookmarks);

    Media base_;
    utility::NotificationHandler notification_;

    caf::actor json_store_;
    std::map<utility::Uuid, caf::actor> media_sources_;
    utility::UuidList bookmark_uuids_;
    bool pending_change_{false};
    utility::JsonTree media_list_columns_config_;
    utility::JsonStore human_readable_info_;
    utility::JsonStore media_list_columns_info_;
    utility::time_point creation_time_ = {utility::clock::now()};
    bool pending_media_display_info_{false};
};

class MediaSourceActor : public caf::event_based_actor {
  public:
    MediaSourceActor(
        caf::actor_config &cfg,
        const std::string &name,
        const caf::uri &_uri,
        const utility::FrameList &frame_list,
        const utility::FrameRate &rate = utility::FrameRate(timebase::k_flicks_24fps),
        const utility::Uuid &uuid      = utility::Uuid(),
        const utility::JsonStore &initial_json =
            utility::JsonStore(R"({"colour_pipeline": {}})"_json));
    MediaSourceActor(
        caf::actor_config &cfg,
        const std::string &name,
        const std::string &reader,
        const utility::MediaReference &media_reference,
        const utility::Uuid &uuid = utility::Uuid(),
        const utility::JsonStore &initial_json =
            utility::JsonStore(R"({"colour_pipeline": {}})"_json));
    MediaSourceActor(
        caf::actor_config &cfg,
        const std::string &name        = "Unnamed",
        const caf::uri &_uri           = caf::uri(),
        const utility::FrameRate &rate = utility::FrameRate(timebase::k_flicks_24fps),
        const utility::Uuid &uuid      = utility::Uuid(),
        const utility::JsonStore &initial_json =
            utility::JsonStore(R"({"colour_pipeline": {}})"_json));
    MediaSourceActor(caf::actor_config &cfg, const utility::JsonStore &jsn);
    ~MediaSourceActor() override = default;

    static caf::message_handler default_event_handler();

    caf::message_handler message_handler();

    caf::behavior make_behavior() override {
        return message_handler().or_else(base_.container_message_handler(this));
    }

    [[nodiscard]] const char *name() const override { return NAME.c_str(); }

  private:
    void update_media_status();

    void update_media_detail();

    void acquire_detail(const utility::FrameRate &rate, caf::typed_response_promise<bool> rp);

    void get_media_pointers_for_frames(
        const MediaType media_type,
        const LogicalFrameRanges &ranges,
        caf::typed_response_promise<media::AVFrameIDs> rp,
        const utility::Uuid clip_uuid,
        const utility::FrameRate &override_rate);

    void get_media_pointers_for_frames(
        const MediaType media_type,
        const LogicalFrameRanges &ranges,
        caf::typed_response_promise<media::AVFrameIDs> rp,
        const utility::Uuid clip_uuid,
        const utility::JsonStore &colour_mgmt_data,
        const StreamDetail &media_detail,
        const Imath::M44f &parent_tform,
        const Imath::M44f &stream_tform,
        const utility::FrameRate &override_rate);

    caf::uri uri_for_logical_frame(
        const MediaType media_type,
        const int logical_frame,
        int &frame,
        int &keyframe,
        FrameStatus &frame_status,
        std::filesystem::file_time_type &mod_time,
        const utility::FrameRate & override_rate);

    void update_stream_media_reference(
        StreamDetail &stream_detail,
        const utility::Uuid &stream_uuid,
        const utility::FrameRate &rate,
        const utility::Timecode &timecode);

    void send_stream_metadata_to_stream_actors(const utility::JsonStore &meta);

    void duplicate(caf::typed_response_promise<utility::UuidUuidActor> rp);

    void build_media_streams(
        caf::typed_response_promise<bool> rp,
        const MediaDetail &md,
        const utility::FrameRate &rate);

    inline static const std::string NAME = "MediaSourceActor";
    void init();

    MediaSource base_;
    caf::actor json_store_;
    std::map<utility::Uuid, caf::actor> media_streams_;
    caf::actor_addr parent_;
    utility::Uuid parent_uuid_;
    std::vector<caf::typed_response_promise<bool>> pending_stream_detail_requests_;
    MediaSourceChecksum media_metadata_ref_checksum_;
    std::set<media::MediaKey> all_requested_frames_;
    std::filesystem::file_time_type container_file_timestamp_;

    struct UriStatus {
        UriStatus(const UriStatus &o) = default;
        UriStatus()                   = default;
        UriStatus(const caf::uri _uri, const FrameStatus status, const int f);
        caf::uri uri_;
        FrameStatus status_;
        int frame_;
        std::filesystem::file_time_type mod_timestamp_;
    };

    std::map<int, UriStatus> uri_status_cache_;
};

class MediaStreamActor : public caf::event_based_actor {
  public:
    MediaStreamActor(
        caf::actor_config &cfg,
        const StreamDetail &detail,
        const utility::Uuid &uuid      = utility::Uuid(),
        const utility::JsonStore &meta = utility::JsonStore());
    MediaStreamActor(caf::actor_config &cfg, const utility::JsonStore &jsn);
    ~MediaStreamActor() override = default;
    caf::message_handler message_handler();

    caf::behavior make_behavior() override {
        return message_handler()
            .or_else(base_.container_message_handler(this))
            .or_else(jsn_handler_.message_handler());
    }

    [[nodiscard]] const char *name() const override { return NAME.c_str(); }

  private:
    void apply_auto_rotation(const float rotation_degrees);

    inline static const std::string NAME = "MediaStreamActor";
    void init();
    MediaStream base_;
    json_store::JsonStoreHandler jsn_handler_;
};
} // namespace xstudio::media
