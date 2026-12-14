#include "asmox/auth_routes.h"

#include "asmox/authentication.h"
#include "asmox/credential_security.h"

#include <drogon/drogon.h>
#include <drogon/orm/DbClient.h>

#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <string>

namespace asmox::http {
namespace {

using ResponseCallback =
    std::function<void(const drogon::HttpResponsePtr &)>;

drogon::HttpResponsePtr json_response(const Json::Value &body,
                                      drogon::HttpStatusCode status) {
    auto response = drogon::HttpResponse::newHttpJsonResponse(body);
    response->setStatusCode(status);
    return response;
}

void send_error(const ResponseCallback &callback,
                drogon::HttpStatusCode status,
                const char *code,
                const char *message) {
    Json::Value body;
    body["error"]["code"] = code;
    body["error"]["message"] = message;
    callback(json_response(body, status));
}

std::string session_ttl_seconds() {
    const char *value = std::getenv("ASMOX_SESSION_TTL_SECONDS");
    if (value == nullptr || *value == '\0') {
        return "86400";
    }
    try {
        const long long parsed = std::stoll(value);
        if (parsed < 300 || parsed > 2592000) {
            throw std::invalid_argument("out of range");
        }
        return std::to_string(parsed);
    } catch (...) {
        throw std::runtime_error(
            "ASMOX_SESSION_TTL_SECONDS must be between 300 and 2592000");
    }
}

bool read_bearer(const drogon::HttpRequestPtr &request,
                 std::string &token) {
    const auto parsed = auth::extract_bearer_token(
        request->getHeader("authorization"));
    if (!parsed.has_value()) {
        return false;
    }
    token = *parsed;
    return true;
}

void login(const drogon::HttpRequestPtr &request,
           ResponseCallback &&callback) {
    const auto body = request->getJsonObject();
    if (!body || !body->isObject()) {
        send_error(callback, drogon::k400BadRequest,
                   "INVALID_REQUEST", "A JSON request body is required.");
        return;
    }

    std::string identifier;
    if (body->isMember("identifier") && (*body)["identifier"].isString()) {
        identifier = (*body)["identifier"].asString();
    } else if (body->isMember("email") && (*body)["email"].isString()) {
        identifier = (*body)["email"].asString();
    } else if (body->isMember("phone") && (*body)["phone"].isString()) {
        identifier = (*body)["phone"].asString();
    }

    if (identifier.empty() || !body->isMember("password") ||
        !(*body)["password"].isString() ||
        (*body)["password"].asString().empty()) {
        send_error(callback, drogon::k400BadRequest,
                   "INVALID_REQUEST",
                   "Provide an email or phone identifier and password.");
        return;
    }

    const std::string password = (*body)["password"].asString();
    auto response_callback =
        std::make_shared<ResponseCallback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "SELECT id::text, display_name, password_hash, is_active "
        "FROM users "
        "WHERE lower(email) = lower($1) OR phone = $1 "
        "LIMIT 2",
        [request, response_callback, password](
            const drogon::orm::Result &users) {
            if (users.size() != 1 ||
                !users[0]["is_active"].as<bool>() ||
                users[0]["password_hash"].isNull()) {
                send_error(*response_callback, drogon::k401Unauthorized,
                           "INVALID_CREDENTIALS",
                           "The identifier or password is incorrect.");
                return;
            }

            const std::string password_hash =
                users[0]["password_hash"].as<std::string>();
            bool password_ok = false;
            try {
                password_ok =
                    security::verify_password(password, password_hash);
            } catch (...) {
                password_ok = false;
            }
            if (!password_ok) {
                send_error(*response_callback, drogon::k401Unauthorized,
                           "INVALID_CREDENTIALS",
                           "The identifier or password is incorrect.");
                return;
            }

            const std::string user_id = users[0]["id"].as<std::string>();
            const std::string display_name =
                users[0]["display_name"].as<std::string>();
            const std::string raw_token = security::generate_session_token();
            const std::string token_hash = security::sha256_hex(raw_token);
            std::string ttl;
            try {
                ttl = session_ttl_seconds();
            } catch (...) {
                send_error(*response_callback,
                           drogon::k500InternalServerError,
                           "SESSION_CONFIGURATION_INVALID",
                           "Session lifetime configuration is invalid.");
                return;
            }
            const std::string ip_address =
                request->peerAddr().toIp();
            const std::string user_agent =
                request->getHeader("user-agent");

            drogon::app().getDbClient()->execSqlAsync(
                "INSERT INTO auth_sessions "
                "(user_id, token_hash, expires_at, ip_address, user_agent) "
                "VALUES ($1::uuid, $2, "
                "now() + ($3::bigint * interval '1 second'), "
                "NULLIF($4, '')::inet, NULLIF($5, '')) "
                "RETURNING expires_at::text",
                [response_callback, raw_token, user_id, display_name](
                    const drogon::orm::Result &sessions) {
                    const std::string expires_at =
                        sessions[0]["expires_at"].as<std::string>();
                    drogon::app().getDbClient()->execSqlAsync(
                        "SELECT rm.id::text AS membership_id, "
                        "rm.restaurant_id::text, rm.role, r.name AS restaurant_name "
                        "FROM restaurant_memberships rm "
                        "JOIN restaurants r ON r.id = rm.restaurant_id "
                        "WHERE rm.user_id = $1::uuid "
                        "AND rm.is_active = true AND r.is_active = true "
                        "ORDER BY r.name",
                        [response_callback, raw_token, user_id,
                         display_name, expires_at](
                            const drogon::orm::Result &memberships) {
                            Json::Value body;
                            body["access_token"] = raw_token;
                            body["token_type"] = "Bearer";
                            body["expires_at"] = expires_at;
                            body["user"]["id"] = user_id;
                            body["user"]["display_name"] = display_name;
                            body["memberships"] = Json::arrayValue;
                            for (const auto &membership : memberships) {
                                Json::Value item;
                                item["membership_id"] =
                                    membership["membership_id"].as<std::string>();
                                item["restaurant_id"] =
                                    membership["restaurant_id"].as<std::string>();
                                item["role"] =
                                    membership["role"].as<std::string>();
                                item["restaurant_name"] =
                                    membership["restaurant_name"].as<std::string>();
                                body["memberships"].append(item);
                            }
                            (*response_callback)(
                                json_response(body, drogon::k200OK));
                        },
                        [response_callback](const std::exception_ptr &) {
                            send_error(*response_callback,
                                       drogon::k500InternalServerError,
                                       "MEMBERSHIP_LOOKUP_FAILED",
                                       "Could not load restaurant memberships.");
                        },
                        user_id);
                },
                [response_callback](const std::exception_ptr &) {
                    send_error(*response_callback,
                               drogon::k500InternalServerError,
                               "SESSION_CREATE_FAILED",
                               "Could not create an authentication session.");
                },
                user_id, token_hash, ttl, ip_address, user_agent);
        },
        [response_callback](const std::exception_ptr &) {
            send_error(*response_callback,
                       drogon::k500InternalServerError,
                       "AUTHENTICATION_UNAVAILABLE",
                       "Authentication is temporarily unavailable.");
        },
        identifier);
}

void logout(const drogon::HttpRequestPtr &request,
            ResponseCallback &&callback) {
    std::string token;
    if (!read_bearer(request, token)) {
        send_error(callback, drogon::k401Unauthorized,
                   "AUTHENTICATION_REQUIRED",
                   "A valid Bearer session token is required.");
        return;
    }

    const std::string token_hash = security::sha256_hex(token);
    auto response_callback =
        std::make_shared<ResponseCallback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "UPDATE auth_sessions SET revoked_at = now() "
        "WHERE token_hash = $1 AND revoked_at IS NULL",
        [response_callback](const drogon::orm::Result &) {
            Json::Value body;
            body["status"] = "logged_out";
            (*response_callback)(json_response(body, drogon::k200OK));
        },
        [response_callback](const std::exception_ptr &) {
            send_error(*response_callback,
                       drogon::k500InternalServerError,
                       "LOGOUT_FAILED", "Could not revoke the session.");
        },
        token_hash);
}

void me(const drogon::HttpRequestPtr &request,
        ResponseCallback &&callback) {
    std::string token;
    if (!read_bearer(request, token)) {
        send_error(callback, drogon::k401Unauthorized,
                   "AUTHENTICATION_REQUIRED",
                   "A valid Bearer session token is required.");
        return;
    }

    const std::string token_hash = security::sha256_hex(token);
    auto response_callback =
        std::make_shared<ResponseCallback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "SELECT u.id::text, u.display_name, s.id::text AS session_id, "
        "s.expires_at::text, s.restaurant_id::text, "
        "s.membership_id::text, rm.role, r.name AS restaurant_name "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "LEFT JOIN restaurant_memberships rm "
        "ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "LEFT JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > now() AND u.is_active = true "
        "AND (s.membership_id IS NULL OR "
        "(rm.is_active = true AND r.is_active = true))",
        [response_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*response_callback, drogon::k401Unauthorized,
                           "SESSION_INVALID",
                           "The session is invalid, expired or revoked.");
                return;
            }

            Json::Value body;
            body["user"]["id"] = rows[0]["id"].as<std::string>();
            body["user"]["display_name"] =
                rows[0]["display_name"].as<std::string>();
            body["session"]["id"] =
                rows[0]["session_id"].as<std::string>();
            body["session"]["expires_at"] =
                rows[0]["expires_at"].as<std::string>();
            if (!rows[0]["restaurant_id"].isNull()) {
                body["membership"]["restaurant_id"] =
                    rows[0]["restaurant_id"].as<std::string>();
                body["membership"]["membership_id"] =
                    rows[0]["membership_id"].as<std::string>();
                body["membership"]["role"] =
                    rows[0]["role"].as<std::string>();
                body["membership"]["restaurant_name"] =
                    rows[0]["restaurant_name"].as<std::string>();
            } else {
                body["membership"] = Json::nullValue;
            }
            (*response_callback)(json_response(body, drogon::k200OK));
        },
        [response_callback](const std::exception_ptr &) {
            send_error(*response_callback,
                       drogon::k500InternalServerError,
                       "AUTHENTICATION_UNAVAILABLE",
                       "Authentication is temporarily unavailable.");
        },
        token_hash);
}

void select_restaurant(const drogon::HttpRequestPtr &request,
                       ResponseCallback &&callback) {
    std::string token;
    if (!read_bearer(request, token)) {
        send_error(callback, drogon::k401Unauthorized,
                   "AUTHENTICATION_REQUIRED",
                   "A valid Bearer session token is required.");
        return;
    }

    const auto body = request->getJsonObject();
    if (!body || !body->isObject() ||
        !body->isMember("restaurant_id") ||
        !(*body)["restaurant_id"].isString() ||
        (*body)["restaurant_id"].asString().empty()) {
        send_error(callback, drogon::k400BadRequest,
                   "INVALID_REQUEST", "restaurant_id is required.");
        return;
    }

    const std::string restaurant_id =
        (*body)["restaurant_id"].asString();
    const std::string token_hash = security::sha256_hex(token);
    auto response_callback =
        std::make_shared<ResponseCallback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "UPDATE auth_sessions s "
        "SET restaurant_id = rm.restaurant_id, membership_id = rm.id, "
        "last_seen_at = now() "
        "FROM restaurant_memberships rm "
        "JOIN restaurants r ON r.id = rm.restaurant_id "
        "JOIN users u ON u.id = rm.user_id "
        "WHERE s.token_hash = $1 AND s.user_id = rm.user_id "
        "AND rm.restaurant_id = $2::uuid "
        "AND rm.is_active = true AND r.is_active = true "
        "AND u.is_active = true AND s.revoked_at IS NULL "
        "AND s.expires_at > now() "
        "RETURNING rm.id::text AS membership_id, "
        "rm.restaurant_id::text, rm.role, r.name",
        [response_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*response_callback, drogon::k403Forbidden,
                           "MEMBERSHIP_NOT_AVAILABLE",
                           "No active membership exists for this restaurant.");
                return;
            }
            Json::Value body;
            body["status"] = "selected";
            body["membership"]["membership_id"] =
                rows[0]["membership_id"].as<std::string>();
            body["membership"]["restaurant_id"] =
                rows[0]["restaurant_id"].as<std::string>();
            body["membership"]["role"] =
                rows[0]["role"].as<std::string>();
            body["membership"]["restaurant_name"] =
                rows[0]["name"].as<std::string>();
            (*response_callback)(json_response(body, drogon::k200OK));
        },
        [response_callback](const std::exception_ptr &) {
            send_error(*response_callback,
                       drogon::k500InternalServerError,
                       "RESTAURANT_SELECTION_FAILED",
                       "Could not select the restaurant.");
        },
        token_hash, restaurant_id);
}

}  // namespace

void register_auth_routes() {
    drogon::app()
        .registerHandler(
            "/api/v1/auth/login",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                login(request, std::move(callback));
            },
            {drogon::Post})
        .registerHandler(
            "/api/v1/auth/logout",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                logout(request, std::move(callback));
            },
            {drogon::Post})
        .registerHandler(
            "/api/v1/auth/select-restaurant",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                select_restaurant(request, std::move(callback));
            },
            {drogon::Post})
        .registerHandler(
            "/api/v1/me",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                me(request, std::move(callback));
            },
            {drogon::Get});
}

}  // namespace asmox::http
