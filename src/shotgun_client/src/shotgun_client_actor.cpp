// SPDX-License-Identifier: Apache-2.0
#include <caf/actor_registry.hpp>

#include "xstudio/atoms.hpp"
#include "xstudio/broadcast/broadcast_actor.hpp"
#include "xstudio/thumbnail/thumbnail.hpp"
#include "xstudio/http_client/http_client_actor.hpp"
#include "xstudio/shotgun_client/shotgun_client_actor.hpp"
#include "xstudio/utility/helpers.hpp"
#include "xstudio/utility/logging.hpp"
#include "xstudio/utility/string_helpers.hpp"
#include "xstudio/utility/uuid.hpp"

using namespace xstudio;
using namespace xstudio::shotgun_client;
using namespace xstudio::http_client;
using namespace xstudio::utility;
using namespace caf;


using sce = shotgun_client_error;

ShotgunClientActor::ShotgunClientActor(caf::actor_config &cfg,
    const time_t &connection_timeout,
    const time_t &read_timeout,
    const time_t &write_timeout
) : caf::event_based_actor(cfg) {

    spdlog::debug("Created ShotgunClientActor");
    print_on_exit(this, "ShotgunClientActor");

    http_ = spawn<HTTPClientActor>(connection_timeout, read_timeout, write_timeout);

    link_to(http_);

    event_group_ = spawn<broadcast::BroadcastActor>(this);
    link_to(event_group_);
    secret_source_ = actor_cast<caf::actor_addr>(this);

    behavior_.assign(
        [=](xstudio::broadcast::broadcast_down_atom, const caf::actor_addr &) {},
        [=](utility::get_event_group_atom) -> caf::actor { return event_group_; },

        [=](shotgun_authentication_source_atom, caf::actor source) {
            secret_source_ = actor_cast<caf::actor_addr>(source);
        },
        [=](shotgun_authentication_source_atom) -> caf::actor {
            return actor_cast<caf::actor>(secret_source_);
        },

        [=](shotgun_acquire_authentication_atom) -> result<AuthenticateShotgun> {
            return make_error(sce::authentication_error, "No authentication source.");
        },

        [=](shotgun_acquire_token_atom) -> result<std::pair<std::string, std::string>> {
            auto rp = make_response_promise<std::pair<std::string, std::string>>();
            acquire_token_primary(rp);
            return rp;
        },

        [=](shotgun_authenticate_atom,
            const AuthenticateShotgun &auth) -> result<std::pair<std::string, std::string>> {
            // spdlog::error("shotgun_authenticate_atom");
            auto rp = make_response_promise<std::pair<std::string, std::string>>();
            base_.set_credentials_method(auth);
            acquire_token_primary(rp);
            return rp;
        },

        [=](shotgun_link_atom, const std::string &link) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_link(rp, link); });
            return rp;
        },

        [=](shotgun_update_entity_atom,
            const std::string &entity,
            const int record_id,
            const JsonStore &body) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() {
                update_entity(rp, entity, record_id, body, std::vector<std::string>());
            });
            return rp;
        },

        [=](shotgun_update_entity_atom,
            const std::string &entity,
            const int record_id,
            const JsonStore &body,
            const std::vector<std::string> &fields) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { update_entity(rp, entity, record_id, body, fields); });
            return rp;
        },

        [=](shotgun_create_entity_atom,
            const std::string &entity,
            const JsonStore &body) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { create_entity(rp, entity, body); });
            return rp;
        },

        [=](shotgun_delete_entity_atom,
            const std::string &entity,
            const int record_id) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { delete_entity(rp, entity, record_id); });
            return rp;
        },

        [=](shotgun_entity_atom, const std::string &entity, const int record_id) {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() {
                request_entity(rp, entity, record_id, std::vector<std::string>());
            });
            return rp;
        },

        [=](shotgun_entity_atom,
            const std::string &entity,
            const int record_id,
            const std::vector<std::string> &fields) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_entity(rp, entity, record_id, fields); });
            return rp;
        },

        [=](shotgun_entity_filter_atom,
            const std::string &entity,
            const JsonStore &filter,
            const std::vector<std::string> &fields,
            const std::vector<std::string> &sort) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() {
                request_entity_filter(rp, entity, filter, fields, sort);
            });
            return rp;
        },


        [=](shotgun_entity_filter_atom,
            const std::string &entity,
            const JsonStore &filter,
            const std::vector<std::string> &fields,
            const std::vector<std::string> &sort,
            const int page,
            const int page_size) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() {
                request_entity_filter(rp, entity, filter, fields, sort, page, page_size);
            });
            return rp;
        },

        [=](shotgun_entity_search_atom,
            const std::string &entity,
            const JsonStore &conditions,
            const std::vector<std::string> &fields,
            const std::vector<std::string> &sort) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() {
                request_entity_search(rp, entity, conditions, fields, sort);
            });
            return rp;
        },

        [=](shotgun_entity_search_atom,
            const std::string &entity,
            const JsonStore &conditions,
            const std::vector<std::string> &fields,
            const std::vector<std::string> &sort,
            const int page,
            const int page_size) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() {
                request_entity_search(rp, entity, conditions, fields, sort, page, page_size);
            });
            return rp;
        },

        [=](shotgun_host_atom) -> std::string { return base_.scheme_host_port(); },

        [=](shotgun_host_atom, const std::string &scheme_host_port) {
            base_.set_scheme_host_port(scheme_host_port);
        },

        [=](shotgun_credential_atom, const shotgun_client::AuthenticateShotgun &auth) {
            base_.set_credentials_method(auth);
        },

        [=](shotgun_info_atom) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            request_info(rp);
            return rp;
        },

        [=](shotgun_preferences_atom) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_preference(rp); });
            return rp;
        },

        [=](shotgun_groups_atom, const int project_id) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();

            auto filter = FilterBy().And(
                StatusList("sg_status").is_not("Archive"),
                RelationType("sg_project").is(R"({"type": "Project", "id": 0})"_json));
            auto jfilter                      = JsonStore(static_cast<nlohmann::json>(filter));
            jfilter["conditions"][1][2]["id"] = project_id;
            authenticate(rp, [=]() {
                request_entity_search(
                    rp,
                    "groups",
                    jfilter,
                    std::vector<std::string>({"code", "id"}),
                    std::vector<std::string>({"code"})
                );
            });

            return rp;
        },

        [=](shotgun_projects_atom,
            const std::vector<std::string> &fields,
            const std::vector<std::string> &sort) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();

            auto filter = FilterBy().And(
                StatusList("sg_status").is_not("Archive"), Text("sg_type").is_not("Template"));

            authenticate(rp, [=]() {
                request_entity_search(
                    rp,
                    "projects",
                    JsonStore(static_cast<nlohmann::json>(filter)),
                    fields,
                    sort
                );
            });
            return rp;
        },

        [=](shotgun_projects_atom) {
            auto rp = make_response_promise<JsonStore>();

            auto filter = FilterBy().And(
                StatusList("sg_status").is_not("Archive"), Text("sg_type").is_not("Template"));

            authenticate(rp, [=]() {
                request_entity_search(
                    rp,
                    "projects",
                    JsonStore(static_cast<nlohmann::json>(filter)),
                    std::vector<std::string>({"name"}),
                    std::vector<std::string>({"name"})
                );
            });
            return rp;
        },

        [=](shotgun_refresh_token_atom) -> result<std::pair<std::string, std::string>> {
            auto rp = make_response_promise<std::pair<std::string, std::string>>();
            refresh_token(rp, true);
            return rp;
        },

        [=](shotgun_refresh_token_atom,
            bool force) -> result<std::pair<std::string, std::string>> {
            auto rp = make_response_promise<std::pair<std::string, std::string>>();
            refresh_token(rp, force);
            return rp;
        },

        [=](shotgun_schema_atom) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_schema(rp, -1); });
            return rp;
        },

        [=](shotgun_schema_atom, const int id) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_schema(rp, id); });
            return rp;
        },

        [=](shotgun_schema_entity_atom, const std::string &entity) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_schema_entity(rp, entity, -1); });
            return rp;
        },

        [=](shotgun_schema_entity_atom,
            const std::string &entity,
            const int id) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_schema_entity(rp, entity, id); });
            return rp;
        },

        [=](shotgun_schema_entity_fields_atom, const std::string &entity) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_schema_entity_fields(rp, entity, "", -1); });
            return rp;
        },

        [=](shotgun_schema_entity_fields_atom,
            const std::string &entity,
            const std::string &field) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_schema_entity_fields(rp, entity, field, -1); });
            return rp;
        },

        [=](shotgun_schema_entity_fields_atom,
            const std::string &entity,
            const int id) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_schema_entity_fields(rp, entity, "", id); });
            return rp;
        },

        [=](shotgun_schema_entity_fields_atom,
            const std::string &entity,
            const std::string &field,
            const int id) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_schema_entity_fields(rp, entity, field, id); });
            return rp;
        },

        [=](shotgun_text_search_atom,
            const std::string &text,
            const JsonStore &conditions) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(rp, [=]() { request_text_search(rp, text, conditions); });
            return rp;
        },

        [=](shotgun_text_search_atom,
            const std::string &text,
            const JsonStore &conditions,
            const int page,
            const int page_size) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            authenticate(
                rp, [=]() { request_text_search(rp, text, conditions, page, page_size); });
            return rp;
        },

        // upload request
        [=](shotgun_upload_atom,
            const std::string &entity,
            const int record_id,
            const std::string &field,
            const std::string &name) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            upload_start(rp, entity, record_id, field, name);
            return rp;
        },

        // upload transfer
        [=](shotgun_upload_atom,
            const std::string &url,
            const std::string &content_type,
            const std::vector<std::byte> &data) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            upload_transfer(rp, url, content_type, data);
            return rp;
        },

        // upload finalise
        [=](shotgun_upload_atom,
            const std::string &path,
            const JsonStore &info) -> result<JsonStore> {
            auto rp = make_response_promise<JsonStore>();
            upload_finish(rp, path, info);
            return rp;
        },

        [=](shotgun_upload_atom,
            const std::string &entity,
            const int record_id,
            const std::string &field,
            const std::string &name,
            const std::vector<std::byte> &data,
            const std::string &content_type) -> result<bool> {
            // request upload url.
            auto rp = make_response_promise<bool>();
            upload(rp, entity, record_id, field, name, data, content_type);
            return rp;
        },

        [=](shotgun_attachment_atom,
            const std::string &entity,
            const int id,
            const std::string &property) -> result<std::string> {
            auto rp = make_response_promise<std::string>();
            authenticate(rp, [=]() { request_attachment(rp, entity, id, property); });
            return rp;
        },

        [=](shotgun_image_atom,
            const std::string &entity,
            const int record_id,
            const bool thumbnail) -> result<std::string> {
            auto rp = make_response_promise<std::string>();
            authenticate(rp, [=]() { request_image(rp, entity, record_id, thumbnail); });
            return rp;
        },

        [=](shotgun_image_atom,
            const std::string &entity,
            const int record_id,
            const bool thumbnail,
            const bool as_buffer) -> result<thumbnail::ThumbnailBufferPtr> {
            auto rp = make_response_promise<thumbnail::ThumbnailBufferPtr>();
            authenticate(rp, [=]() {
                request_image_buffer(rp, entity, record_id, thumbnail, as_buffer);
            });
            return rp;
        });
}

void ShotgunClientActor::acquire_token_primary(
    caf::typed_response_promise<std::pair<std::string, std::string>> rp) {
    if (not base_.refresh_token().empty()) {
        // spdlog::warn("not base_.refresh_token().empty()");
        if (request_refresh_queue_.empty()) {
            request_refresh_queue_.push(rp);
            mail(shotgun_refresh_token_atom_v)
                .request(actor_cast<caf::actor>(this), infinite)
                .then(
                    [=](const std::pair<std::string, std::string> &tokens) mutable {
                        // spdlog::info("refresh from token");
                        base_.set_authenticated(true);
                        while (not request_refresh_queue_.empty()) {
                            request_refresh_queue_.front().deliver(tokens);
                            request_refresh_queue_.pop();
                        }
                    },
                    [=](error &) mutable {
                        // log_caf_error(err);
                        // try using login
                        base_.expire_refresh_token();
                        while (not request_refresh_queue_.empty()) {
                            request_refresh_queue_.front().delegate(
                                actor_cast<caf::actor>(this), shotgun_acquire_token_atom_v);
                            request_refresh_queue_.pop();
                        }
                    });
        } else {
            request_refresh_queue_.push(rp);
        }
    } else {
        if (not base_.failed_authentication()) {
            acquire_token(rp);
        } else {
            // spdlog::info("refresh from login");
            // request secret.
            mail(
                shotgun_acquire_authentication_atom_v,
                base_.failed_authentication() ? "Authentication failed, try again." : "")
                .request(actor_cast<caf::actor>(secret_source_), infinite)
                .then(
                    [=](const AuthenticateShotgun &auth) mutable {
                        base_.set_credentials_method(auth);
                        acquire_token_primary(rp);
                    },
                    [=](error &err) mutable {
                        log_caf_error(err);
                        base_.set_authenticated(false);
                        rp.deliver(std::move(err));
                    });
        }
    }
}

void ShotgunClientActor::acquire_token(
    caf::typed_response_promise<std::pair<std::string, std::string>> rp) {

    if (request_acquire_queue_.empty()) {
        request_acquire_queue_.push(rp);

        // spdlog::error("REQUEST ACCESS TOKEN");
        mail(
            http_post_simple_atom_v,
            base_.scheme_host_port(),
            "/api/v1/auth/access_token",
            base_.get_headers(),
            base_.get_auth_request_params())
            .request(http_, infinite)
            .then(
                [=](const std::string &body) mutable {
                    try {
                        auto j = nlohmann::json::parse(body);
                        // should have valid token
                        base_.set_token(
                            j["token_type"],
                            j["access_token"],
                            j["refresh_token"],
                            j["expires_in"]);
                        base_.set_authenticated(true);
                        mail(
                            utility::event_atom_v,
                            shotgun_acquire_token_atom_v,
                            std::make_pair(base_.token(), base_.refresh_token()))
                            .send(event_group_);

                        while (not request_acquire_queue_.empty()) {
                            request_acquire_queue_.front().deliver(
                                std::make_pair(base_.token(), base_.refresh_token()));
                            request_acquire_queue_.pop();
                        }
                    } catch (const std::exception &err) {
                        spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
                        // spurious result ?
                        while (not request_acquire_queue_.empty()) {
                            request_acquire_queue_.front().deliver(
                                make_error(sce::response_error, err.what()));
                            request_acquire_queue_.pop();
                        }
                        base_.set_authenticated(false);
                    }
                },
                [=](error &err) mutable {
                    log_caf_error(err);
                    base_.set_failed_authentication();
                    base_.set_authenticated(false);
                    while (not request_acquire_queue_.empty()) {
                        request_acquire_queue_.front().delegate(
                            actor_cast<caf::actor>(this), shotgun_acquire_token_atom_v);
                        request_acquire_queue_.pop();
                    }
                });
    } else {
        // spdlog::warn("request access token, add to queue");
        request_acquire_queue_.push(rp);
    }
}

void ShotgunClientActor::refresh_token(
    caf::typed_response_promise<std::pair<std::string, std::string>> rp, const bool force) {
    // check we need one..
    if (not base_.token().empty() and not force and
        base_.token_lifetime() > std::chrono::seconds(30)) {
        // spdlog::warn("REUSE TOKEN {} {}", base_.token(), base_.refresh_token());
        rp.deliver(std::make_pair(base_.token(), base_.refresh_token()));
    } else {
        // spdlog::error("REFRESH TOKEN");
        mail(
            http_post_simple_atom_v,
            base_.scheme_host_port(),
            "/api/v1/auth/access_token",
            base_.get_headers(),
            base_.get_auth_refresh_params())
            .request(http_, infinite)
            .then(
                [=](const std::string &body) mutable {
                    try {
                        auto j = nlohmann::json::parse(body);
                        // should have valid token
                        base_.set_token(
                            j["token_type"],
                            j["access_token"],
                            j["refresh_token"],
                            j["expires_in"]);
                        mail(
                            utility::event_atom_v,
                            shotgun_acquire_token_atom_v,
                            std::make_pair(base_.token(), base_.refresh_token()))
                            .send(event_group_);
                        rp.deliver(std::make_pair(base_.token(), base_.refresh_token()));
                    } catch (const std::exception &err) {
                        // spdlog::error("FAILED REFRESH");
                        rp.deliver(make_error(sce::response_error, err.what()));
                    }
                },
                [=](error &err) mutable { rp.deliver(std::move(err)); });
    }
}

void ShotgunClientActor::request_image(
    caf::typed_response_promise<std::string> rp,
    const std::string &entity,
    const int record_id,
    const bool thumbnail) {

    mail(
        http_get_atom_v,
        base_.scheme_host_port(),
        std::string(
            fmt::format(
                "/api/v1/entity/{}/{}/image?alt={}",
                entity,
                record_id,
                (thumbnail ? "thumbnail" : "original"))),
        base_.get_auth_headers())
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                if (response.status == 200)
                    return rp.deliver(response.body);

                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(rp, jsn, [=]() {
                            request_image(rp, entity, record_id, thumbnail);
                        })) {
                        // missing thumbnail
                        rp.deliver(make_error(sce::response_error, response.body));
                    }

                } catch (const std::exception &err) {
                    spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable {
                log_caf_error(err);
                rp.deliver(std::move(err));
            });
}

void ShotgunClientActor::request_attachment(
    caf::typed_response_promise<std::string> rp,
    const std::string &entity,
    const int record_id,
    const std::string &property) {

    std::string path;

    if (property.empty())
        path = std::string(fmt::format("/api/v1/entity/{}/{}?alt=original", entity, record_id));
    else
        path = std::string(
            fmt::format("/api/v1/entity/{}/{}/{}?alt=original", entity, record_id, property));

    mail(http_get_atom_v, base_.scheme_host_port(), path, base_.get_auth_headers())
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                if (response.status == 200) {
                    return rp.deliver(response.body);
                }

                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(rp, jsn, [=]() {
                            request_attachment(rp, entity, record_id, property);
                        })) {
                        // missing thumbnail
                        rp.deliver(make_error(sce::response_error, response.body));
                    }

                } catch (const std::exception &err) {
                    spdlog::warn("{} {}", __PRETTY_FUNCTION__, err.what());
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable {
                log_caf_error(err);
                rp.deliver(std::move(err));
            });
}

void ShotgunClientActor::request_text_search(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &text,
    const utility::JsonStore &conditions,
    const int page,
    const int page_size,
    std::shared_ptr<std::vector<nlohmann::json>> results) {

    auto search              = R"({"page":{},"entity_types":{}})"_json;
    search["text"]           = text;
    search["page"]["size"]   = page_size == -1 or page_size > MAXIMUM_PAGE_SIZE ? MAXIMUM_PAGE_SIZE : page_size;
    search["page"]["number"] = page;
    search["entity_types"]   = conditions;

    // requires authentication..
    mail(
        http_post_atom_v,
        base_.scheme_host_port(),
        std::string("/api/v1/entity/_text_search"),
        base_.get_auth_headers(),
        search.dump(),
        base_.content_type_hash())
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(rp, jsn, [=]() {
                            request_text_search(rp, text, conditions, page, page_size, results);
                        })) {

                        // we have results.. check count to see if we're done..
                        if(results->empty() and page_size != -1 and page_size <= MAXIMUM_PAGE_SIZE)
                            rp.deliver(JsonStore(std::move(jsn)));
                        else {
                            // otherwise we're in batchmode..
                            // get row count..
                            auto row_count = jsn.at("data").size();

                            results->emplace_back(jsn);

                            // get more
                            if(row_count == MAXIMUM_PAGE_SIZE)
                                request_text_search(rp, text, conditions, page + 1, page_size == -1 ? -1 : page_size - row_count , results);
                            else {
                                // concat results..
                                auto result = JsonStore();
                                for(const auto &i : *results) {
                                    if(result.is_null())
                                        result = JsonStore(i);
                                    else
                                        result.at("data").insert(
                                            result.at("data").end(),
                                            i.at("data").begin(),
                                            i.at("data").end()
                                        );
                                }

                                rp.deliver(std::move(result));
                            }
                        }
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::request_schema_entity_fields(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &entity,
    const std::string &field,
    const int id) {

    httplib::Params params;
    if (id != -1)
        params.insert(std::make_pair("project_id", std::to_string(id)));

    auto path = std::string("/api/v1/schema/" + entity + "/fields");
    if (not field.empty())
        path += "/" + field;

    // requires authentication..
    mail(http_get_atom_v, base_.scheme_host_port(), path, base_.get_auth_headers(), params)
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(rp, jsn, [=]() {
                            request_schema_entity_fields(rp, entity, field, id);
                        })) {
                        rp.deliver(JsonStore(std::move(jsn)));
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::request_entity_filter(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &entity,
    const JsonStore &filter,
    const std::vector<std::string> &fields,
    const std::vector<std::string> &sort,
    const int page,
    const int page_size,
    std::shared_ptr<std::vector<nlohmann::json>> results) {

    try {
        httplib::Params params;

        params.insert(std::make_pair("number", std::to_string(page)));
        params.insert(std::make_pair("size", std::to_string(page_size == -1 or page_size > MAXIMUM_PAGE_SIZE ? MAXIMUM_PAGE_SIZE : page_size)));

        if (fields.empty()) {
            params.insert(std::make_pair("fields", "*"));
        } else {
            params.insert(std::make_pair("fields", join_as_string(fields, ",")));
        }

        if (not sort.empty()) {
            params.insert(std::make_pair("sort", join_as_string(sort, ",")));
        }

        if (not filter.empty()) {
            // should be an array..
            for (const auto &[key, value] : filter.items()) {
                if (value.is_array())
                    params.insert(
                        std::make_pair(
                            "filter[" + key + "]",
                            join_as_string(value.get<std::vector<std::string>>(), ",")));
                else
                    params.insert(
                        std::make_pair("filter[" + key + "]", value.get<std::string>()));
            }
        }

        /*
           curl -X GET
           https://yoursite.shotgunstudio.com/api/v1/entity/assets?filter[sg_status_list]=ip&filter[sg_asset_type]=Prop,Character,Environment&filter[shots.Shot.code]=bunny_010_0020
           \
        */
        // requires authentication..

        mail(
            http_get_atom_v,
            base_.scheme_host_port(),
            std::string("/api/v1/entity/" + entity),
            base_.get_auth_headers(),
            params)
            .request(http_, infinite)
            .then(
                [=](const httplib::Response &response) mutable {

                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(rp, jsn, [=]() {
                            request_entity_filter(rp, entity, filter, fields, sort, page, page_size, results);
                        })) {
                            // we have results.. check count to see if we're done..
                            if(results->empty() and page_size != -1 and page_size <= MAXIMUM_PAGE_SIZE)
                                rp.deliver(JsonStore(std::move(jsn)));
                            else {
                                // otherwise we're in batchmode..
                                // get row count..
                                auto row_count = jsn.at("data").size();

                                results->emplace_back(jsn);

                                // get more
                                if(row_count == MAXIMUM_PAGE_SIZE)
                                    request_entity_filter(rp, entity, filter, fields, sort, page + 1, page_size == -1 ? -1 : page_size - row_count , results);
                                else {
                                    // concat results..
                                    auto result = JsonStore();
                                    for(const auto &i : *results) {
                                        if(result.is_null())
                                            result = JsonStore(i);
                                        else
                                            result.at("data").insert(
                                                result.at("data").end(),
                                                i.at("data").begin(),
                                                i.at("data").end()
                                            );
                                    }

                                    rp.deliver(std::move(result));
                                }
                            }
                        }
                    } catch (const std::exception &err) {
                        rp.deliver(make_error(sce::response_error, err.what() + response.body));
                    }
                },
                [=](error &err) mutable { rp.deliver(std::move(err)); });
    } catch (const std::exception &err) {
        rp.deliver(make_error(sce::args_error, err.what()));
    }
}

void ShotgunClientActor::request_entity(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &entity,
    const int record_id,
    const std::vector<std::string> &fields) {

    mail(
        http_get_atom_v,
        base_.scheme_host_port(),
        std::string("/api/v1/entity/" + entity + "/" + std::to_string(record_id)),
        base_.get_auth_headers(),
        httplib::Params({{"fields", fields.empty() ? "*" : join_as_string(fields, ",")}}))
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(rp, jsn, [=]() {
                            request_entity(rp, entity, record_id, fields);
                        })) {
                        rp.deliver(JsonStore(std::move(jsn)));
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::request_entity_search(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &entity,
    const JsonStore &conditions,
    const std::vector<std::string> &fields,
    const std::vector<std::string> &sort,
    const int page,
    const int page_size,
    std::shared_ptr<std::vector<nlohmann::json>> results) {

    auto search              = R"({"page":{}})"_json;
    search["page"]["size"]   = page_size == -1 or page_size > MAXIMUM_PAGE_SIZE ? MAXIMUM_PAGE_SIZE : page_size;
    search["page"]["number"] = page;
    search["fields"]         = fields;
    if (not sort.empty())
        search["sort"] = sort;
    search["filters"] = conditions;

    // requires authentication..
    mail(
        http_post_atom_v,
        base_.scheme_host_port(),
        std::string("/api/v1/entity/" + entity + "/_search"),
        base_.get_auth_headers(),
        search.dump(),
        base_.content_type_hash())
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(rp, jsn, [=]() {
                            request_entity_search(rp, entity, conditions, fields, sort, page, page_size, results);
                        })) {

                        // we have results.. check count to see if we're done..
                        if(results->empty() and page_size != -1 and page_size <= MAXIMUM_PAGE_SIZE)
                            rp.deliver(JsonStore(std::move(jsn)));
                        else {
                            // otherwise we're in batchmode..
                            // get row count..
                            auto row_count = jsn.at("data").size();

                            results->emplace_back(jsn);

                            // get more
                            if(row_count == MAXIMUM_PAGE_SIZE)
                                request_entity_search(rp, entity, conditions, fields, sort, page + 1, page_size == -1 ? -1 : page_size - row_count , results);
                            else {
                                // concat results..
                                auto result = JsonStore();
                                for(const auto &i : *results) {
                                    if(result.is_null())
                                        result = JsonStore(i);
                                    else
                                        result.at("data").insert(
                                            result.at("data").end(),
                                            i.at("data").begin(),
                                            i.at("data").end()
                                        );
                                }

                                rp.deliver(std::move(result));
                            }
                        }
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::request_schema_entity(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &entity,
    const int id) {

    httplib::Params params;
    if (id != -1)
        params.insert(std::make_pair("project_id", std::to_string(id)));

    // requires authentication..
    mail(
        http_get_atom_v,
        base_.scheme_host_port(),
        "/api/v1/schema/" + entity,
        base_.get_auth_headers(),
        params)
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(
                            rp, jsn, [=]() { request_schema_entity(rp, entity, id); })) {
                        rp.deliver(JsonStore(std::move(jsn)));
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::request_schema(
    caf::typed_response_promise<utility::JsonStore> rp,
    const int id) {

    // requires authentication..
    // spdlog::warn("shotgun_schema_atom");
    httplib::Params params;
    if (id != -1)
        params.insert(std::make_pair("project_id", std::to_string(id)));

    mail(
        http_get_atom_v,
        base_.scheme_host_port(),
        "/api/v1/schema",
        base_.get_auth_headers(),
        params)
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(
                            rp, jsn, [=]() { request_schema(rp, id); })) {
                        rp.deliver(JsonStore(std::move(jsn)));
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::request_link(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &link) {
    // spdlog::warn("shotgun_link_atom");
    mail(http_get_atom_v, base_.scheme_host_port(), link, base_.get_auth_headers())
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(
                            rp, jsn, [=]() { request_link(rp, link); })) {
                        rp.deliver(JsonStore(std::move(jsn)));
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::update_entity(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &entity,
    const int record_id,
    const JsonStore &body,
    const std::vector<std::string> &fields) {

    mail(
        http_put_atom_v,
        base_.scheme_host_port(),
        std::string("/api/v1/entity/" + entity + "/" + std::to_string(record_id)),
        base_.get_auth_headers(),
        body.dump(),
        httplib::Params(
            {{"options[fields]", fields.empty() ? "*" : join_as_string(fields, ",")}}),
        base_.content_type_json())
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(rp, jsn, [=]() {
                            update_entity(rp, entity, record_id, body, fields);
                        })) {
                        rp.deliver(JsonStore(std::move(jsn)));
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::delete_entity(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &entity,
    const int record_id) {
    mail(
        http_delete_atom_v,
        base_.scheme_host_port(),
        std::string("/api/v1/entity/" + entity + "/") + std::to_string(record_id),
        base_.get_auth_headers(),
        "",
        base_.content_type_json())
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    if (response.body == "")
                        rp.deliver(JsonStore());
                    else {
                        auto jsn = nlohmann::json::parse(response.body);
                        if (not check_failed_authenticate(
                                rp, jsn, [=]() { delete_entity(rp, entity, record_id); })) {
                            rp.deliver(JsonStore(std::move(jsn)));
                        }
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::create_entity(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &entity,
    const JsonStore &body) {
    mail(
        http_post_atom_v,
        base_.scheme_host_port(),
        std::string("/api/v1/entity/" + entity),
        base_.get_auth_headers(),
        body.dump(),
        base_.content_type_json())
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(
                            rp, jsn, [=]() { create_entity(rp, entity, body); })) {
                        rp.deliver(JsonStore(std::move(jsn)));
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::request_info(caf::typed_response_promise<utility::JsonStore> rp) {

    // spdlog::warn("shotgun_info_atom");
    mail(http_get_simple_atom_v, base_.scheme_host_port(), "/api/v1/", base_.get_headers())
        .request(http_, infinite)
        .then(
            [=](const std::string &body) mutable {
                try {
                    rp.deliver(JsonStore(nlohmann::json::parse(body)));
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::request_preference(
    caf::typed_response_promise<utility::JsonStore> rp) {
    mail(
        http_get_atom_v,
        base_.scheme_host_port(),
        "/api/v1/preferences",
        base_.get_auth_headers())
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(
                            rp, jsn, [=]() { request_preference(rp); })) {
                        rp.deliver(JsonStore(std::move(jsn)));
                    }
                } catch (const std::exception &err) {
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::upload_start(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &entity,
    const int record_id,
    const std::string &field,
    const std::string &name) {
    httplib::Params params({{"filename", name}});
    auto url = std::string(fmt::format("/api/v1/entity/{}/{}/", entity, record_id));
    if (not field.empty())
        url += field + "/";
    url += "_upload";

    mail(http_get_atom_v, base_.scheme_host_port(), url, base_.get_auth_headers(), params)
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    auto jsn = nlohmann::json::parse(response.body);
                    if (not check_failed_authenticate(rp, jsn, [=]() {
                            upload_start(rp, entity, record_id, field, name);
                        })) {
                        rp.deliver(JsonStore(std::move(jsn)));
                    }
                } catch (const std::exception &err) {
                    spdlog::warn("{} {} {}", __PRETTY_FUNCTION__, err.what(), response.body);
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](const error &err) mutable {
                log_caf_error(err);
                rp.deliver(err);
            });
}


void ShotgunClientActor::upload_transfer(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &_url,
    const std::string &content_type,
    const std::vector<std::byte> &data) {

    // substitute our url for what xstudio suggests,
    static std::regex re(R"(^.+?/api/)");
    const auto url = std::regex_replace(_url, re, base_.scheme_host_port() + "/api/");

    auto uri = caf::make_uri(url);
    if (uri) {
        auto host_port = to_string(*(uri->authority_only()));
        auto path      = url.substr(host_port.size());
        auto headers   = httplib::Headers({{"Content-Type", content_type}});

        mail(
            http_put_atom_v,
            host_port,
            path,
            headers,
            std::string(reinterpret_cast<const char *>(data.data()), data.size()),
            content_type)
            .request(http_, infinite)
            .then(
                [=](const httplib::Response &response) mutable {
                    try {
                        auto jsn = nlohmann::json::parse(response.body);
                        if (response.status != 200) {
                            rp.deliver(make_error(sce::response_error, jsn.dump(2)));
                        } else
                            rp.deliver(jsn);
                    } catch (const std::exception &err) {
                        spdlog::warn(
                            "{} {} {}", __PRETTY_FUNCTION__, err.what(), response.body);
                        rp.deliver(make_error(sce::response_error, err.what()));
                    }
                },
                [=](error &err) mutable { rp.deliver(std::move(err)); });
    } else {
        rp.deliver(make_error(sce::response_error, fmt::format("Invalid uri {}", url) ));
    }
}
void ShotgunClientActor::upload_finish(
    caf::typed_response_promise<utility::JsonStore> rp,
    const std::string &path,
    const JsonStore &info) {
    mail(
        http_post_atom_v,
        base_.scheme_host_port(),
        path,
        base_.get_auth_headers(),
        info.dump(2),
        "application/json")
        .request(http_, infinite)
        .then(
            [=](const httplib::Response &response) mutable {
                try {
                    if (response.status != 201) {
                        spdlog::warn(
                            "{} {} {}", __PRETTY_FUNCTION__, response.status, response.body);
                        return rp.deliver(make_error(sce::response_error, response.body));
                    }
                    auto jsn    = JsonStore(R"({"status": "Success", "body": ""})"_json);
                    jsn["body"] = response.body;
                    rp.deliver(jsn);
                } catch (const std::exception &err) {
                    spdlog::warn("{} {} {}", __PRETTY_FUNCTION__, err.what(), response.body);
                    rp.deliver(make_error(sce::response_error, err.what()));
                }
            },
            [=](error &err) mutable {
                log_caf_error(err);
                rp.deliver(std::move(err));
            });
}

void ShotgunClientActor::upload(
    caf::typed_response_promise<bool> rp,
    const std::string &entity,
    const int record_id,
    const std::string &field,
    const std::string &name,
    const std::vector<std::byte> &data,
    const std::string &content_type) {
    mail(shotgun_upload_atom_v, entity, record_id, field, name)
        .request(caf::actor_cast<caf::actor>(this), infinite)
        .then(
            [=](const JsonStore &upload_req) mutable {
                // should have destination for upload and completion url.
                auto upload_link = upload_req.at("links").at("upload").get<std::string>();
                // trim prefix..
                // upload..
                // spdlog::warn("{}", upload_req.dump(2));
                mail(shotgun_upload_atom_v, upload_link, content_type, data)
                    .request(caf::actor_cast<caf::actor>(this), infinite)
                    .then(
                        [=](const JsonStore &upload_resp) mutable {
                            // if good...
                            // spdlog::warn("{}", upload_resp.dump(2));

                            auto info                           = JsonStore();
                            info["upload_info"]                 = upload_req.at("data");
                            info["upload_data"]["display_name"] = name;
                            if (upload_req["data"]["storage_service"] == "sg")
                                info["upload_info"]["upload_id"] =
                                    upload_resp["data"]["upload_id"];

                            // finalise upload..
                            mail(
                                shotgun_upload_atom_v,
                                upload_resp.at("links")
                                    .at("complete_upload")
                                    .get<std::string>(),
                                info)
                                .request(caf::actor_cast<caf::actor>(this), infinite)
                                .then(
                                    [=](const JsonStore &final) mutable {
                                        // spdlog::warn("{}", final.dump(2));
                                        rp.deliver(true);
                                    },
                                    [=](error &err) mutable { rp.deliver(std::move(err)); });
                        },
                        [=](error &err) mutable { rp.deliver(std::move(err)); });
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}

void ShotgunClientActor::request_image_buffer(
    caf::typed_response_promise<thumbnail::ThumbnailBufferPtr> rp,
    const std::string &entity,
    const int record_id,
    const bool thumbnail,
    const bool as_buffer) {
    mail(shotgun_image_atom_v, entity, record_id, thumbnail)
        .request(actor_cast<caf::actor>(this), infinite)
        .then(
            [=](const std::string &data) mutable {
                // request conversion..
                auto thumbgen =
                    system().registry().template get<caf::actor>(thumbnail_manager_registry);
                if (thumbgen) {
                    std::vector<std::byte> bytedata(data.size());
                    std::memcpy(bytedata.data(), data.data(), data.size());
                    rp.delegate(thumbgen, media_reader::get_thumbnail_atom_v, bytedata);
                } else {
                    rp.deliver(
                        make_error(sce::response_error, "Thumbnail manager not available"));
                }
            },
            [=](error &err) mutable { rp.deliver(std::move(err)); });
}
