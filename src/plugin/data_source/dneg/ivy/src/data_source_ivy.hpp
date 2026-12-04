// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <caf/all.hpp>
#include <chrono>
#include <functional>

#ifndef CPPHTTPLIB_OPENSSL_SUPPORT
#define CPPHTTPLIB_OPENSSL_SUPPORT
#endif
#ifndef CPPHTTPLIB_ZLIB_SUPPORT
#define CPPHTTPLIB_ZLIB_SUPPORT
#endif
#include <cpp-httplib/httplib.h>

#include "xstudio/data_source/data_source.hpp"
#include "xstudio/utility/json_store.hpp"
#include "xstudio/module/module.hpp"

using namespace xstudio;
using namespace xstudio::data_source;

const std::string ivy_registry{"IVYDATASOURCE"};

class IvyDataSource : public DataSource, public module::Module {
  public:
    IvyDataSource();
    ~IvyDataSource() override = default;

    // handled directly in actor.
    utility::JsonStore get_data(const utility::JsonStore &) override { return {}; }
    utility::JsonStore put_data(const utility::JsonStore &) override { return {}; }
    utility::JsonStore post_data(const utility::JsonStore &) override { return {}; }
    utility::JsonStore use_data(const utility::JsonStore &) override { return {}; }

    std::string url() const { return "http://pipequery"; }
    std::string path() const { return "/v1/graphql"; }
    std::string show() const { return show_; }
    std::string content_type() const { return "application/graphql"; }
    httplib::Headers get_headers() const;

    void set_app_id(const std::string &value) { app_id_ = value; }
    void set_app_key(const std::string &value) { app_key_ = value; }

  private:
    std::string host_;
    std::string user_;
    std::string show_;
    std::string site_;
    std::string app_version_;
    std::string app_name_;
    std::string billing_code_;
    std::string app_id_;
    std::string app_key_;
};

template <typename T> class IvyDataSourceActor : public caf::event_based_actor {
  public:
    IvyDataSourceActor(
        caf::actor_config &cfg, const utility::JsonStore & = utility::JsonStore());

    caf::behavior make_behavior() override {
        return message_handler_extensions().or_else(data_source_.message_handler());
    }
    void on_exit() override;

  private:
    caf::message_handler message_handler_extensions();

    void get_version(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &show,
        const utility::Uuid &id);

    void
    pipequery(caf::typed_response_promise<utility::JsonStore> rp, const std::string &query);

    void ivy_load(
        caf::typed_response_promise<utility::UuidActorVector> rp,
        const caf::uri &uri,
        const utility::FrameRate &media_rate);

    void ivy_load_version(
        caf::typed_response_promise<utility::UuidActorVector> rp,
        const caf::uri &uri,
        const utility::FrameRate &media_rate);

    void ivy_load_file(
        caf::typed_response_promise<utility::UuidActorVector> rp,
        const caf::uri &uri,
        const utility::FrameRate &media_rate);

    void ivy_load_version_sources(
        caf::typed_response_promise<utility::UuidActorVector> rp,
        const std::string &show,
        const utility::Uuid &stalk_dnuuid,
        const caf::actor &media_actor,
        const utility::FrameRate &media_rate);

    void order_new_media_sources(
        caf::typed_response_promise<utility::UuidActorVector> rp,
        const utility::UuidActorVector &new_media_sources);

    void ivy_load_audio_sources(
        caf::typed_response_promise<utility::UuidActorVector> rp,
        const std::string &show,
        const utility::Uuid &stem_dnuuid,
        const utility::FrameRate &media_rate,
        const utility::UuidActorVector &extend = utility::UuidActorVector());

    void get_show_stalk_uuid(
        caf::typed_response_promise<std::pair<utility::Uuid, std::string>> rp,
        const caf::actor &media);

    void handle_drop(
        caf::typed_response_promise<utility::UuidActorVector> rp,
        const utility::JsonStore &jsn,
        const utility::FrameRate &media_rate);

    void update_preferences(const utility::JsonStore &js);

    // POST query to http_, retrying on transport errors with exponential backoff.
    void http_post_retry(
        const std::string &query,
        std::function<void(const httplib::Response &)> on_success,
        std::function<void(caf::error &)> on_error,
        int retries                        = 3,
        std::chrono::milliseconds delay    = std::chrono::milliseconds(500),
        std::chrono::milliseconds wait_for = std::chrono::milliseconds(0));

    T data_source_;
    caf::actor http_;
    caf::actor pool_;
    bool enable_audio_autoload_{true};
    bool use_stalk_name_for_audio_sources_{false};
    std::string default_audio_source_ = {"ax"};
    std::vector<std::string> preferred_video_source_ = {"movie_dneg", "dneg_movie", "review_proxy_1", "main_proxy0"};
    utility::Uuid uuid_               = {utility::Uuid::generate()};
};
