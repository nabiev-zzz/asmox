#include "asmox/manager_routes.h"
#include "asmox/authentication.h"
#include "asmox/credential_security.h"
#include <drogon/drogon.h>
#include <drogon/orm/DbClient.h>
#include <memory>
#include <string>
#include <utility>
namespace asmox::http {
namespace {
using Callback = std::function<void(const drogon::HttpResponsePtr &)>;
drogon::HttpResponsePtr make_response(const Json::Value &body, drogon::HttpStatusCode status) {
    auto result = drogon::HttpResponse::newHttpJsonResponse(body);
    result->setStatusCode(status);
    return result;
}
void send_error(const Callback &callback, drogon::HttpStatusCode status, const char *code, const char *message) {
    Json::Value body;
    body["error"]["code"] = code;
    body["error"]["message"] = message;
    callback(make_response(body, status));
}
void set_daily_status(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer.has_value()) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("work_date") ||
        !(*body)["work_date"].isString() || !body->isMember("employee_id") ||
        !(*body)["employee_id"].isString() || !body->isMember("status") ||
        !(*body)["status"].isString()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "work_date, employee_id and status are required.");
        return;
    }
    const std::string work_date = (*body)["work_date"].asString();
    const std::string employee_id = (*body)["employee_id"].asString();
    const std::string status = (*body)["status"].asString();
    std::string note;
    if (body->isMember("note") && !(*body)["note"].isNull()) {
        if (!(*body)["note"].isString()) {
            send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "note must be a string.");
            return;
        }
        note = (*body)["note"].asString();
    }
    if (work_date.size() != 10 || work_date[4] != '-' || work_date[7] != '-' ||
        (status != "active" && status != "off")) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "work_date must use YYYY-MM-DD and status must be active or off.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT set_employee_daily_status(s.restaurant_id, $2::date, $3::uuid, $4, s.membership_id, NULLIF($5, ''))::text AS status_id "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role IN ('owner', 'manager')",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED", "An active owner or manager session is required.");
                return;
            }
            Json::Value result;
            result["status"] = "saved";
            result["status_id"] = rows[0]["status_id"].as<std::string>();
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k400BadRequest, "DAILY_STATUS_REJECTED", "The employee, date or roster state is invalid.");
        },
        token_hash, work_date, employee_id, status, note);
}
}
void register_manager_routes() {
    drogon::app().registerHandler("/api/v1/manager/daily-status",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            set_daily_status(request, std::move(callback));
        }, {drogon::Put});
}
}
