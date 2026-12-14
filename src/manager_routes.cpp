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

void get_daily_roster(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer.has_value()) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const std::string work_date = request->getParameter("work_date");
    if (work_date.size() != 10 || work_date[4] != '-' || work_date[7] != '-') {
        send_error(callback, drogon::k400BadRequest, "INVALID_WORK_DATE", "work_date query parameter must use YYYY-MM-DD.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT $2::date::text AS work_date, "
        "dr.id::text AS roster_id, COALESCE(dr.status, 'not_created') AS roster_status, "
        "dr.published_at::text AS published_at, "
        "COALESCE((SELECT jsonb_agg(jsonb_build_object("
        "'employee_id', e.id::text, 'employee_code', e.employee_code, "
        "'full_name', e.full_name, 'day_status', COALESCE(des.status, 'active'), "
        "'day_status_note', des.note, "
        "'job_profiles', COALESCE((SELECT jsonb_agg(jsonb_build_object("
        "'profile_id', epp.id::text, 'position_code', epp.position_code, "
        "'position_name', jp.display_name)) "
        "FROM employee_position_profiles epp JOIN job_positions jp ON jp.code = epp.position_code "
        "WHERE epp.restaurant_id = e.restaurant_id AND epp.employee_id = e.id "
        "AND epp.status = 'active' AND jp.is_active = true), '[]'::jsonb), "
        "'assignment', CASE WHEN dpa.id IS NULL THEN NULL ELSE jsonb_build_object("
        "'assignment_id', dpa.id::text, 'position_code', dpa.position_code, "
        "'work_area_id', dpa.work_area_id::text, 'work_area_name', rwa.display_name, "
        "'note', dpa.assignment_note) END) ORDER BY e.full_name) "
        "FROM employees e "
        "LEFT JOIN daily_employee_statuses des ON des.restaurant_id = e.restaurant_id "
        "AND des.employee_id = e.id AND des.roster_id = dr.id "
        "LEFT JOIN daily_position_assignments dpa ON dpa.restaurant_id = e.restaurant_id "
        "AND dpa.employee_id = e.id AND dpa.roster_id = dr.id "
        "LEFT JOIN restaurant_work_areas rwa ON rwa.restaurant_id = dpa.restaurant_id "
        "AND rwa.id = dpa.work_area_id "
        "WHERE e.restaurant_id = s.restaurant_id AND e.employment_status = 'active'), "
        "'[]'::jsonb)::text AS employees, "
        "COALESCE((SELECT jsonb_agg(jsonb_build_object("
        "'id', wa.id::text, 'code', wa.code, 'name', wa.display_name) ORDER BY wa.sort_order, wa.display_name) "
        "FROM restaurant_work_areas wa WHERE wa.restaurant_id = s.restaurant_id "
        "AND wa.is_active = true), '[]'::jsonb)::text AS work_areas "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "LEFT JOIN daily_rosters dr ON dr.restaurant_id = s.restaurant_id AND dr.work_date = $2::date "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role IN ('owner', 'manager')",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED", "An active owner or manager session is required.");
                return;
            }
            Json::Value result;
            result["work_date"] = rows[0]["work_date"].as<std::string>();
            result["roster"]["id"] = rows[0]["roster_id"].isNull() ? Json::Value(Json::nullValue) : Json::Value(rows[0]["roster_id"].as<std::string>());
            result["roster"]["status"] = rows[0]["roster_status"].as<std::string>();
            result["roster"]["published_at"] = rows[0]["published_at"].isNull() ? Json::Value(Json::nullValue) : Json::Value(rows[0]["published_at"].as<std::string>());
            Json::Reader reader;
            Json::Value employees;
            Json::Value areas;
            reader.parse(rows[0]["employees"].as<std::string>(), employees);
            reader.parse(rows[0]["work_areas"].as<std::string>(), areas);
            result["employees"] = employees;
            result["work_areas"] = areas;
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k400BadRequest, "INVALID_WORK_DATE", "The work_date is not a valid calendar date.");
        },
        token_hash, work_date);
}


void change_roster_state(const drogon::HttpRequestPtr &request, Callback &&callback,
                         const std::string &target_status) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer.has_value()) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const std::string work_date = request->getParameter("work_date");
    if (work_date.size() != 10 || work_date[4] != '-' || work_date[7] != '-') {
        send_error(callback, drogon::k400BadRequest, "INVALID_WORK_DATE", "work_date query parameter must use YYYY-MM-DD.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    const std::string sql = target_status == "published"
        ? "UPDATE daily_rosters dr SET status = 'published', published_by = rm.id, published_at = now(), updated_by = rm.id, updated_at = now() "
          "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
          "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
          "JOIN restaurants r ON r.id = s.restaurant_id "
          "WHERE dr.restaurant_id = s.restaurant_id AND dr.work_date = $2::date AND dr.status = 'draft' "
          "AND s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
          "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
          "AND rm.role IN ('owner', 'manager') RETURNING dr.id::text, dr.status"
        : "UPDATE daily_rosters dr SET status = 'closed', updated_by = rm.id, updated_at = now() "
          "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
          "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
          "JOIN restaurants r ON r.id = s.restaurant_id "
          "WHERE dr.restaurant_id = s.restaurant_id AND dr.work_date = $2::date AND dr.status = 'published' "
          "AND s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
          "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
          "AND rm.role IN ('owner', 'manager') RETURNING dr.id::text, dr.status";
    drogon::app().getDbClient()->execSqlAsync(
        sql,
        [shared_callback, target_status](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k409Conflict, "ROSTER_STATE_CONFLICT",
                           "The roster is missing, the session is not authorized, or the roster is not in the required state.");
                return;
            }
            Json::Value result;
            result["roster_id"] = rows[0]["id"].as<std::string>();
            result["status"] = target_status;
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k400BadRequest, "INVALID_WORK_DATE", "The work_date is not a valid calendar date.");
        },
        token_hash, work_date);
}


void save_daily_roster(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer.has_value()) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("work_date") ||
        !(*body)["work_date"].isString() || !body->isMember("assignments") ||
        !(*body)["assignments"].isArray()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "work_date and assignments array are required.");
        return;
    }
    const std::string work_date = (*body)["work_date"].asString();
    if (work_date.size() != 10 || work_date[4] != '-' || work_date[7] != '-') {
        send_error(callback, drogon::k400BadRequest, "INVALID_WORK_DATE", "work_date must use YYYY-MM-DD.");
        return;
    }
    const auto &assignments = (*body)["assignments"];
    for (const auto &item : assignments) {
        if (!item.isObject() || !item.isMember("employee_id") || !item["employee_id"].isString() ||
            !item.isMember("position_profile_id") || !item["position_profile_id"].isString() ||
            !item.isMember("position_code") || !item["position_code"].isString() ||
            !item.isMember("work_area_id") || !item["work_area_id"].isString() ||
            (item.isMember("note") && !item["note"].isNull() && !item["note"].isString())) {
            send_error(callback, drogon::k400BadRequest, "INVALID_ASSIGNMENT",
                       "Each assignment requires employee_id, position_profile_id, position_code, work_area_id and an optional string note.");
            return;
        }
        const auto role = item["position_code"].asString();
        if (role != "runner" && role != "waiter") {
            send_error(callback, drogon::k400BadRequest, "INVALID_ASSIGNMENT_ROLE",
                       "Only runner and waiter employees can receive daily work-area assignments.");
            return;
        }
    }
    const std::string assignments_json = assignments.toStyledString();
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT result.roster_id::text AS roster_id, result.assignments_count "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "CROSS JOIN LATERAL save_daily_roster_assignments(s.restaurant_id, $2::date, s.membership_id, $3::jsonb) AS result "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role IN ('owner', 'manager')",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED",
                           "An active owner or manager session is required.");
                return;
            }
            Json::Value result;
            result["status"] = "saved";
            result["roster_id"] = rows[0]["roster_id"].as<std::string>();
            result["assignments_count"] = rows[0]["assignments_count"].as<int>();
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k400BadRequest, "DAILY_ROSTER_REJECTED",
                       "The roster could not be saved. Check employee profiles, OFF status, work areas and roster state.");
        },
        token_hash, work_date, assignments_json);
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
    drogon::app().registerHandler("/api/v1/manager/daily-roster",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            save_daily_roster(request, std::move(callback));
        }, {drogon::Put});
    drogon::app().registerHandler("/api/v1/manager/daily-roster/publish",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            change_roster_state(request, std::move(callback), "published");
        }, {drogon::Post});
    drogon::app().registerHandler("/api/v1/manager/daily-roster/close",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            change_roster_state(request, std::move(callback), "closed");
        }, {drogon::Post});
    drogon::app().registerHandler("/api/v1/manager/daily-roster",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            get_daily_roster(request, std::move(callback));
        }, {drogon::Get});

    drogon::app().registerHandler("/api/v1/manager/daily-status",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            set_daily_status(request, std::move(callback));
        }, {drogon::Put});
}
}
