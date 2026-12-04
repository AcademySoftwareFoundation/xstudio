// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <caf/all.hpp>
#include <queue>

#include "xstudio/shotgun_client/shotgun_client.hpp"
#include "xstudio/utility/uuid.hpp"
#include "xstudio/thumbnail/thumbnail.hpp"
#include "xstudio/utility/logging.hpp"

namespace xstudio::shotgun_client {
class ShotgunClientActor : public caf::event_based_actor {
  public:
    ShotgunClientActor(
        caf::actor_config &cfg,
        const time_t &connection_timeout = CPPHTTPLIB_CONNECTION_TIMEOUT_SECOND,
        const time_t &read_timeout       = 10,
        const time_t &write_timeout      = 10
    );
    ~ShotgunClientActor() override = default;

    [[nodiscard]] const char *name() const override { return NAME.c_str(); }

  private:
    inline static const std::string NAME = "ShotgunClientActor";
    caf::behavior make_behavior() override { return behavior_; }

    template <typename T> void authenticate(T rp, std::function<void()> lambda) {
        if (not base_.authenticated()) {
            // spdlog::error("NOT AUTH REQUEST IT {}",
            // to_string(caf::actor_cast<caf::actor>(this)));

            mail(shotgun_acquire_token_atom_v)
                .request(actor_cast<caf::actor>(this), infinite)
                .then(
                    [=](const std::pair<std::string, std::string> &) mutable { lambda(); },
                    [=](error &err) mutable {
                        utility::log_caf_error(err);
                        rp.deliver(err);
                    });
        } else
            lambda();
    }

    template <typename T>
    bool check_failed_authenticate(
        T rp, const utility::JsonStore &jsn, std::function<void()> lambda) {
        const static auto path = nlohmann::json::json_pointer("/errors/0/status");
        auto result            = false;
        try {
            if (jsn.contains(path) and not jsn.at(path).is_null() and
                jsn.at(path).get<int>() == 401) {
                result = true;
                // spdlog::error("FAILED REQUEST NOT AUTH");

                // try and authorise..
                mail(shotgun_acquire_token_atom_v)
                    .request(actor_cast<caf::actor>(this), infinite)
                    .then(
                        [=](const std::pair<std::string, std::string> &) mutable { lambda(); },
                        [=](error &err) mutable {
                            utility::log_caf_error(err);
                            rp.deliver(utility::JsonStore(std::move(jsn)));
                        });
            }
        } catch (const std::exception &err) {
            spdlog::warn("{} {} {}", __PRETTY_FUNCTION__, err.what(), jsn.dump(2));
        }

        return result;
    }

    void
    acquire_token_primary(caf::typed_response_promise<std::pair<std::string, std::string>> rp);
    void acquire_token(caf::typed_response_promise<std::pair<std::string, std::string>> rp);

    void request_image(
        caf::typed_response_promise<std::string> rp,
        const std::string &entity,
        const int record_id,
        const bool thumbnail);

    void request_attachment(
        caf::typed_response_promise<std::string> rp,
        const std::string &entity,
        const int record_id,
        const std::string &property);

    void request_text_search(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &text,
        const utility::JsonStore &conditions,
        const int page=1,
        const int page_size=-1,
        std::shared_ptr<std::vector<nlohmann::json>> results=std::make_shared<std::vector<nlohmann::json>>());

    void request_schema_entity_fields(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &entity,
        const std::string &field,
        const int id);

    void request_entity_filter(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &entity,
        const utility::JsonStore &filter,
        const std::vector<std::string> &fields,
        const std::vector<std::string> &sort,
        const int page=1,
        const int page_size=-1,
        std::shared_ptr<std::vector<nlohmann::json>> results=std::make_shared<std::vector<nlohmann::json>>());

    void request_entity(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &entity,
        const int record_id,
        const std::vector<std::string> &fields);

    void request_entity_search(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &entity,
        const utility::JsonStore &conditions,
        const std::vector<std::string> &fields,
        const std::vector<std::string> &sort,
        const int page=1,
        const int page_size=-1,
        std::shared_ptr<std::vector<nlohmann::json>> results=std::make_shared<std::vector<nlohmann::json>>());

    void request_schema_entity(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &entity,
        const int record_id);

    void
    request_schema(caf::typed_response_promise<utility::JsonStore> rp, const int record_id);

    void
    request_link(caf::typed_response_promise<utility::JsonStore> rp, const std::string &link);

    void update_entity(
         caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &entity,
        const int record_id,
        const utility::JsonStore &body,
        const std::vector<std::string> &fields);

    void delete_entity(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &entity,
        const int record_id);

    void create_entity(
         caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &entity,
        const utility::JsonStore &body);

    void request_info(caf::typed_response_promise<utility::JsonStore> rp);

    void request_preference(caf::typed_response_promise<utility::JsonStore> rp);

    void upload(
        caf::typed_response_promise<bool> rp,
        const std::string &entity,
        const int record_id,
        const std::string &field,
        const std::string &name,
        const std::vector<std::byte> &data,
        const std::string &content_type);

    void upload_start(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &entity,
        const int record_id,
        const std::string &field,
        const std::string &name);

    void upload_transfer(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &url,
        const std::string &content_type,
        const std::vector<std::byte> &data);

    void upload_finish(
        caf::typed_response_promise<utility::JsonStore> rp,
        const std::string &path,
        const utility::JsonStore &info);


    void refresh_token(
        caf::typed_response_promise<std::pair<std::string, std::string>> rp,
        const bool force);

    void request_image_buffer(
        caf::typed_response_promise<thumbnail::ThumbnailBufferPtr> rp,
        const std::string &entity,
        const int record_id,
        const bool thumbnail,
        const bool as_buffer);

  private:
    std::queue<caf::typed_response_promise<std::pair<std::string, std::string>>>
        request_refresh_queue_;
    std::queue<caf::typed_response_promise<std::pair<std::string, std::string>>>
        request_acquire_queue_;

    caf::behavior behavior_;
    ShotgunClient base_;
    caf::actor_addr secret_source_;
    caf::actor http_;
    caf::actor event_group_;
};
} // namespace xstudio::shotgun_client
