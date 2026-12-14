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


bool valid_work_area_code(const std::string &code) {
    if (code.empty() || code.size() > 50) return false;
    for (const unsigned char ch : code) {
        if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_')) return false;
    }
    return true;
}


bool valid_employee_code(const std::string &code) {
    if (code.empty() || code.size() > 40) return false;
    for (const unsigned char ch : code) {
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '-' || ch == '_')) return false;
    }
    return true;
}

bool valid_employee_phone(const std::string &phone) {
    if (phone.size() < 7 || phone.size() > 20) return false;
    for (std::size_t i = 0; i < phone.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(phone[i]);
        if (ch == '+' && i == 0) continue;
        if (ch < '0' || ch > '9') return false;
    }
    return phone.back() >= '0' && phone.back() <= '9';
}

void create_employee_invitation(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("employee_code") ||
        !(*body)["employee_code"].isString() || !body->isMember("full_name") ||
        !(*body)["full_name"].isString() || !body->isMember("phone") ||
        !(*body)["phone"].isString()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "employee_code, full_name and phone are required.");
        return;
    }
    const std::string employee_code = (*body)["employee_code"].asString();
    const std::string full_name = (*body)["full_name"].asString();
    std::string phone = (*body)["phone"].asString();
    // Accept common human phone formatting, but store one canonical form.
    std::string normalized_phone;
    normalized_phone.reserve(phone.size());
    for (const unsigned char ch : phone) {
        if (ch >= '0' && ch <= '9') normalized_phone.push_back(static_cast<char>(ch));
        else if (ch == '+' && normalized_phone.empty()) normalized_phone.push_back('+');
    }
    phone = std::move(normalized_phone);
    if (!valid_employee_code(employee_code) || full_name.empty() ||
        full_name.size() > 160 || full_name.find_first_not_of(" \t\r\n") == std::string::npos ||
        !valid_employee_phone(phone)) {
        send_error(callback, drogon::k400BadRequest, "INVALID_EMPLOYEE_DATA",
                   "employee_code must be 1–40 letters, digits, hyphens or underscores; full_name must be 1–160 characters; phone must contain 7–20 digits and an optional leading plus.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    const std::string raw_invitation_token = security::generate_session_token();
    const std::string invitation_hash = security::sha256_hex(raw_invitation_token);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, rm.id AS membership_id, r.timezone "
        " FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        " AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        " AND rm.role = 'manager'"
        "), created_employee AS ("
        " INSERT INTO employees(restaurant_id, employee_code, full_name, phone, hired_at) "
        " SELECT a.restaurant_id, $2, $3, $4, (clock_timestamp() AT TIME ZONE a.timezone)::date FROM actor a "
        " WHERE NOT EXISTS (SELECT 1 FROM users u WHERE u.phone IS NOT NULL AND regexp_replace(u.phone, '[^0-9]', '', 'g') = regexp_replace($4, '[^0-9]', '', 'g')) "
        " RETURNING id, restaurant_id, employee_code, full_name, phone"
        "), created_invitation AS ("
        " INSERT INTO employee_invitations(restaurant_id, employee_id, invited_by, phone, token_hash, expires_at) "
        " SELECT e.restaurant_id, e.id, a.membership_id, e.phone, $5, clock_timestamp() + interval '7 days' "
        " FROM created_employee e CROSS JOIN actor a "
        " RETURNING id, employee_id, expires_at"
        ") SELECT e.id::text AS employee_id, e.employee_code, e.full_name, e.phone, "
        "i.id::text AS invitation_id, i.expires_at::text AS expires_at "
        "FROM created_employee e JOIN created_invitation i ON i.employee_id = e.id",
        [shared_callback, raw_invitation_token](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "EMPLOYEE_INVITATION_NOT_CREATED",
                           "An active manager session is required; the phone may already belong to an account.");
                return;
            }
            Json::Value result;
            result["employee"]["id"] = rows[0]["employee_id"].as<std::string>();
            result["employee"]["employee_code"] = rows[0]["employee_code"].as<std::string>();
            result["employee"]["full_name"] = rows[0]["full_name"].as<std::string>();
            result["employee"]["phone"] = rows[0]["phone"].as<std::string>();
            result["invitation"]["id"] = rows[0]["invitation_id"].as<std::string>();
            result["invitation"]["token"] = raw_invitation_token;
            result["invitation"]["expires_at"] = rows[0]["expires_at"].as<std::string>();
            result["invitation"]["delivery"] = "manual_secure_sharing";
            (*shared_callback)(make_response(result, drogon::k201Created));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k409Conflict, "EMPLOYEE_OR_INVITATION_CONFLICT",
                       "Employee code or phone is already in use, or an open invitation already exists.");
        },
        token_hash, employee_code, full_name, phone, invitation_hash);
}

void list_employee_invitations(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT COALESCE(jsonb_agg(jsonb_build_object("
        "'invitation_id', i.id::text, 'employee_id', e.id::text, "
        "'employee_code', e.employee_code, 'full_name', e.full_name, 'phone', i.phone, "
        "'created_at', i.created_at, 'expires_at', i.expires_at, "
        "'status', CASE WHEN i.accepted_at IS NOT NULL THEN 'accepted' "
        "WHEN i.revoked_at IS NOT NULL THEN 'revoked' "
        "WHEN i.expires_at <= now() THEN 'expired' ELSE 'pending' END) "
        "ORDER BY i.created_at DESC) FILTER (WHERE i.id IS NOT NULL), '[]'::jsonb)::text AS invitations "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "LEFT JOIN employee_invitations i ON i.restaurant_id = s.restaurant_id "
        "LEFT JOIN employees e ON e.restaurant_id = i.restaurant_id AND e.id = i.employee_id "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'manager' GROUP BY s.restaurant_id",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED", "An active manager session is required.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["invitations"].as<std::string>(), result["invitations"]);
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k500InternalServerError, "EMPLOYEE_INVITATIONS_UNAVAILABLE", "Employee invitations could not be loaded.");
        },
        token_hash);
}

void list_work_areas(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const bool include_inactive = request->getParameter("include_inactive") == "true";
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT COALESCE(jsonb_agg(jsonb_build_object('id', wa.id::text, 'code', wa.code, "
        "'name', wa.display_name, 'is_active', wa.is_active, 'sort_order', wa.sort_order) "
        "ORDER BY wa.sort_order, wa.display_name) FILTER (WHERE wa.id IS NOT NULL), '[]'::jsonb)::text AS work_areas "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "LEFT JOIN restaurant_work_areas wa ON wa.restaurant_id = s.restaurant_id "
        "AND ($2::boolean OR wa.is_active = true) "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'manager' GROUP BY s.restaurant_id",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED", "An active manager session is required.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["work_areas"].as<std::string>(), result["work_areas"]);
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k500InternalServerError, "WORK_AREAS_UNAVAILABLE", "Work areas could not be loaded.");
        },
        token_hash, include_inactive);
}

void create_work_area(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("code") || !(*body)["code"].isString() ||
        !body->isMember("name") || !(*body)["name"].isString()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "code and name are required.");
        return;
    }
    const std::string code = (*body)["code"].asString();
    const std::string name = (*body)["name"].asString();
    if (!valid_work_area_code(code) || name.empty() || name.size() > 100) {
        send_error(callback, drogon::k400BadRequest, "INVALID_WORK_AREA", "code must use lowercase letters, digits, hyphens or underscores; name must be 1–100 characters.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "INSERT INTO restaurant_work_areas(restaurant_id, code, display_name, created_by, updated_by) "
        "SELECT s.restaurant_id, $2, $3, rm.id, rm.id FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'manager' "
        "RETURNING id::text, code, display_name, is_active",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED", "An active manager session is required.");
                return;
            }
            Json::Value result;
            result["id"] = rows[0]["id"].as<std::string>();
            result["code"] = rows[0]["code"].as<std::string>();
            result["name"] = rows[0]["display_name"].as<std::string>();
            result["is_active"] = rows[0]["is_active"].as<bool>();
            (*shared_callback)(make_response(result, drogon::k201Created));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k409Conflict, "WORK_AREA_CODE_CONFLICT", "The work area could not be created; its code may already exist in this restaurant.");
        },
        token_hash, code, name);
}

void update_work_area(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("work_area_id") ||
        !(*body)["work_area_id"].isString() || !body->isMember("name") ||
        !(*body)["name"].isString() || !body->isMember("is_active") ||
        !(*body)["is_active"].isBool()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "work_area_id, name and is_active are required.");
        return;
    }
    const std::string id = (*body)["work_area_id"].asString();
    const std::string name = (*body)["name"].asString();
    const bool is_active = (*body)["is_active"].asBool();
    if (name.empty() || name.size() > 100) {
        send_error(callback, drogon::k400BadRequest, "INVALID_WORK_AREA_NAME", "name must be 1–100 characters.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "UPDATE restaurant_work_areas wa SET display_name = $3, is_active = $4, "
        "updated_by = rm.id, updated_at = now() "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE wa.restaurant_id = s.restaurant_id AND wa.id = $2::uuid "
        "AND s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'manager' "
        "RETURNING wa.id::text, wa.code, wa.display_name, wa.is_active",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k404NotFound, "WORK_AREA_NOT_FOUND", "Work area not found in the selected restaurant or access denied.");
                return;
            }
            Json::Value result;
            result["id"] = rows[0]["id"].as<std::string>();
            result["code"] = rows[0]["code"].as<std::string>();
            result["name"] = rows[0]["display_name"].as<std::string>();
            result["is_active"] = rows[0]["is_active"].as<bool>();
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k400BadRequest, "INVALID_WORK_AREA_ID", "The work_area_id is invalid.");
        },
        token_hash, id, name, is_active);
}




void list_available_job_positions(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT COALESCE(jsonb_agg(jsonb_build_object("
        "'code', jp.code, 'name', jp.display_name, 'sort_order', jp.sort_order) "
        "ORDER BY jp.sort_order), '[]'::jsonb)::text AS positions "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "JOIN employees e ON e.restaurant_id = rm.restaurant_id AND e.membership_id = rm.id "
        "CROSS JOIN job_positions jp "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'employee' AND e.employment_status = 'active' AND jp.is_active = true",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "EMPLOYEE_ACCESS_REQUIRED", "An active employee membership is required.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["positions"].as<std::string>(), result["positions"]);
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k500InternalServerError, "JOB_POSITIONS_UNAVAILABLE", "Selectable job roles could not be loaded.");
        },
        token_hash);
}

void revoke_employee_invitation(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("invitation_id") ||
        !(*body)["invitation_id"].isString() || (*body)["invitation_id"].asString().empty()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "invitation_id is required.");
        return;
    }
    const std::string invitation_id = (*body)["invitation_id"].asString();
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "UPDATE employee_invitations i SET revoked_at = clock_timestamp() "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE i.restaurant_id = s.restaurant_id AND i.id = $2::uuid "
        "AND i.accepted_at IS NULL AND i.revoked_at IS NULL "
        "AND s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'manager' "
        "RETURNING i.id::text AS invitation_id",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k409Conflict, "INVITATION_NOT_REVOCABLE",
                           "The invitation is not pending, is outside this restaurant, or access is denied.");
                return;
            }
            Json::Value result;
            result["invitation_id"] = rows[0]["invitation_id"].as<std::string>();
            result["status"] = "revoked";
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k400BadRequest, "INVALID_INVITATION_ID", "The invitation ID is invalid.");
        },
        token_hash, invitation_id);
}

void list_my_position_profiles(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT COALESCE(jsonb_agg(jsonb_build_object("
        "'profile_id', p.id::text, 'position_code', p.position_code, "
        "'position_name', jp.display_name, 'status', p.status, "
        "'rejection_reason', p.rejection_reason, 'submitted_at', p.created_at, "
        "'decided_at', p.approved_at) ORDER BY p.created_at DESC) "
        "FILTER (WHERE p.id IS NOT NULL), '[]'::jsonb)::text AS profiles "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "LEFT JOIN employees e ON e.restaurant_id = rm.restaurant_id AND e.membership_id = rm.id "
        "LEFT JOIN employee_position_profiles p ON p.restaurant_id = e.restaurant_id AND p.employee_id = e.id "
        "LEFT JOIN job_positions jp ON jp.code = p.position_code "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'employee' GROUP BY s.restaurant_id",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "EMPLOYEE_ACCESS_REQUIRED", "An active employee membership is required.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["profiles"].as<std::string>(), result["profiles"]);
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k500InternalServerError, "POSITION_PROFILES_UNAVAILABLE", "Your job-role profiles could not be loaded.");
        },
        token_hash);
}

void submit_my_position_profile(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("position_code") ||
        !(*body)["position_code"].isString()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "position_code is required.");
        return;
    }
    const std::string position_code = (*body)["position_code"].asString();
    Json::Value profile_data(Json::objectValue);
    if (body->isMember("profile_data") && !(*body)["profile_data"].isNull()) {
        if (!(*body)["profile_data"].isObject()) {
            send_error(callback, drogon::k400BadRequest, "INVALID_PROFILE_DATA", "profile_data must be a JSON object.");
            return;
        }
        profile_data = (*body)["profile_data"];
    }
    if (position_code.empty() || position_code.size() > 40) {
        send_error(callback, drogon::k400BadRequest, "INVALID_POSITION_CODE", "position_code is invalid.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    const std::string profile_json = profile_data.toStyledString();
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code, profile_data) "
        "SELECT s.restaurant_id, e.id, jp.code, $3::jsonb "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "JOIN employees e ON e.restaurant_id = rm.restaurant_id AND e.membership_id = rm.id "
        "JOIN job_positions jp ON jp.code = $2 AND jp.is_active = true "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'employee' AND e.employment_status = 'active' "
        "RETURNING id::text AS profile_id, position_code, status, created_at",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "EMPLOYEE_OR_POSITION_NOT_AVAILABLE",
                           "An active employee record and selectable job role are required.");
                return;
            }
            Json::Value result;
            result["profile_id"] = rows[0]["profile_id"].as<std::string>();
            result["position_code"] = rows[0]["position_code"].as<std::string>();
            result["status"] = rows[0]["status"].as<std::string>();
            result["submitted_at"] = rows[0]["created_at"].as<std::string>();
            (*shared_callback)(make_response(result, drogon::k201Created));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k409Conflict, "POSITION_PROFILE_CONFLICT",
                       "This job role is already pending or approved, or the profile could not be submitted.");
        },
        token_hash, position_code, profile_json);
}

void list_position_approvals(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT COALESCE(jsonb_agg(jsonb_build_object("
        "'profile_id', p.id::text, 'employee_id', e.id::text, "
        "'employee_code', e.employee_code, 'full_name', e.full_name, "
        "'phone', e.phone, 'position_code', p.position_code, "
        "'position_name', jp.display_name, 'profile_data', p.profile_data, "
        "'submitted_at', p.created_at) ORDER BY p.created_at), '[]'::jsonb)::text AS pending_profiles "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "LEFT JOIN employee_position_profiles p ON p.restaurant_id = s.restaurant_id AND p.status = 'pending' "
        "LEFT JOIN employees e ON e.restaurant_id = p.restaurant_id AND e.id = p.employee_id "
        "LEFT JOIN job_positions jp ON jp.code = p.position_code "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'manager' GROUP BY s.restaurant_id",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED", "An active manager session is required.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["pending_profiles"].as<std::string>(), result["pending_profiles"]);
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k500InternalServerError, "POSITION_APPROVALS_UNAVAILABLE", "Pending position profiles could not be loaded.");
        },
        token_hash);
}

void decide_position_approval(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("profile_id") ||
        !(*body)["profile_id"].isString() || !body->isMember("decision") ||
        !(*body)["decision"].isString()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST", "profile_id and decision are required.");
        return;
    }
    const std::string profile_id = (*body)["profile_id"].asString();
    const std::string decision = (*body)["decision"].asString();
    std::string reason;
    if (body->isMember("reason") && !(*body)["reason"].isNull()) {
        if (!(*body)["reason"].isString()) {
            send_error(callback, drogon::k400BadRequest, "INVALID_REASON", "reason must be a string.");
            return;
        }
        reason = (*body)["reason"].asString();
    }
    if ((decision != "approve" && decision != "reject") ||
        (decision == "reject" && reason.size() < 3) ||
        (decision == "approve" && !reason.empty())) {
        send_error(callback, drogon::k400BadRequest, "INVALID_DECISION",
                   "decision must be approve or reject; rejection requires a reason of at least 3 characters and approval must not include a rejection reason.");
        return;
    }
    const std::string target_status = decision == "approve" ? "active" : "rejected";
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "UPDATE employee_position_profiles p "
        "SET status = $3, rejection_reason = CASE WHEN $3 = 'rejected' THEN $4 ELSE NULL END, "
        "approved_by = rm.id, approved_at = clock_timestamp(), updated_at = clock_timestamp() "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE p.restaurant_id = s.restaurant_id AND p.id = $2::uuid AND p.status = 'pending' "
        "AND s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'manager' "
        "RETURNING p.id::text AS profile_id, p.employee_id::text AS employee_id, "
        "p.position_code, p.status, p.rejection_reason, p.approved_at",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k409Conflict, "POSITION_DECISION_CONFLICT",
                           "The profile is not pending, does not belong to this restaurant, or the session is not authorized.");
                return;
            }
            Json::Value result;
            result["profile_id"] = rows[0]["profile_id"].as<std::string>();
            result["employee_id"] = rows[0]["employee_id"].as<std::string>();
            result["position_code"] = rows[0]["position_code"].as<std::string>();
            result["status"] = rows[0]["status"].as<std::string>();
            result["rejection_reason"] = rows[0]["rejection_reason"].isNull()
                ? Json::Value(Json::nullValue) : Json::Value(rows[0]["rejection_reason"].as<std::string>());
            result["approved_at"] = rows[0]["approved_at"].as<std::string>();
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k400BadRequest, "POSITION_DECISION_REJECTED",
                       "The profile ID is invalid or the decision could not be recorded.");
        },
        token_hash, profile_id, target_status, reason);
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
        "AND rm.role = 'manager'",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED", "An active manager session is required.");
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
          "AND rm.role = 'manager' RETURNING dr.id::text, dr.status"
        : "UPDATE daily_rosters dr SET status = 'closed', updated_by = rm.id, updated_at = now() "
          "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
          "JOIN restaurant_memberships rm ON rm.id = s.membership_id AND rm.restaurant_id = s.restaurant_id "
          "JOIN restaurants r ON r.id = s.restaurant_id "
          "WHERE dr.restaurant_id = s.restaurant_id AND dr.work_date = $2::date AND dr.status = 'published' "
          "AND s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
          "AND u.is_active = true AND rm.is_active = true AND r.is_active = true "
          "AND rm.role = 'manager' RETURNING dr.id::text, dr.status";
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
        "AND rm.role = 'manager'",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED",
                           "An active manager session is required.");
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
        "AND rm.role = 'manager'",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED", "An active manager session is required.");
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

void list_employees(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "Manager akkauntiga qayta kiring.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT COALESCE(jsonb_agg(jsonb_build_object("
        "'employee_id', e.id::text, 'employee_code', e.employee_code, "
        "'full_name', e.full_name, 'phone', e.phone, "
        "'employment_status', e.employment_status, "
        "'employment_status_reason', e.employment_status_reason, "
        "'employment_status_note', e.employment_status_note, "
        "'hired_at', e.hired_at, 'terminated_at', e.terminated_at, "
        "'account_active', COALESCE(rm.is_active, false), "
        "'invitation_status', CASE WHEN i.accepted_at IS NOT NULL THEN 'accepted' "
        "WHEN i.revoked_at IS NOT NULL THEN 'revoked' "
        "WHEN i.expires_at <= now() THEN 'expired' "
        "WHEN i.id IS NOT NULL THEN 'pending' ELSE 'not_invited' END) "
        "ORDER BY e.created_at DESC) FILTER (WHERE e.id IS NOT NULL), '[]'::jsonb)::text AS employees "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships actor ON actor.id = s.membership_id AND actor.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "LEFT JOIN employees e ON e.restaurant_id = s.restaurant_id "
        "LEFT JOIN restaurant_memberships rm ON rm.id = e.membership_id AND rm.restaurant_id = e.restaurant_id "
        "LEFT JOIN LATERAL (SELECT ei.* FROM employee_invitations ei "
        "WHERE ei.restaurant_id = e.restaurant_id AND ei.employee_id = e.id "
        "ORDER BY ei.created_at DESC LIMIT 1) i ON true "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        "AND u.is_active = true AND actor.is_active = true AND r.is_active = true "
        "AND actor.role = 'manager' GROUP BY s.restaurant_id",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*cb, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED", "Faqat faol Manager yoki Owner xodimlarni boshqarishi mumkin.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["employees"].as<std::string>(), result["employees"]);
            (*cb)(make_response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            send_error(*cb, drogon::k500InternalServerError, "EMPLOYEE_LIST_UNAVAILABLE", "Xodimlar ro‘yxatini yuklab bo‘lmadi.");
        }, token_hash);
}

void change_employment_status(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED", "Manager akkauntiga qayta kiring.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("employee_id") ||
        !(*body)["employee_id"].isString() || !body->isMember("status") ||
        !(*body)["status"].isString() || !body->isMember("reason") ||
        !(*body)["reason"].isString()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
                   "employee_id, status va reason maydonlari majburiy.");
        return;
    }
    const std::string employee_id = (*body)["employee_id"].asString();
    const std::string status = (*body)["status"].asString();
    const std::string reason = (*body)["reason"].asString();
    const std::string note = body->isMember("note") && (*body)["note"].isString()
        ? (*body)["note"].asString() : std::string{};
    const bool valid_status = status == "active" || status == "paused" || status == "terminated";
    const bool valid_reason = reason == "resigned" || reason == "dismissed" ||
        reason == "contract_ended" || reason == "mutual_agreement" ||
        reason == "no_show" || reason == "temporary_leave" ||
        reason == "disciplinary" || reason == "other" || reason == "rehired";
    if (!valid_status || !valid_reason || employee_id.empty() || note.size() > 500 ||
        (status == "active" && reason != "rehired") ||
        (status == "paused" && reason != "temporary_leave" && reason != "disciplinary" && reason != "other") ||
        (status == "terminated" && reason == "temporary_leave")) {
        send_error(callback, drogon::k400BadRequest, "INVALID_EMPLOYMENT_CHANGE",
                   "Ish holati, sabab yoki izoh noto‘g‘ri. Faollashtirishda rehired, vaqtincha to‘xtatishda mos sabab tanlang.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, actor.id AS membership_id "
        " FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships actor ON actor.id = s.membership_id AND actor.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL AND s.expires_at > now() "
        " AND u.is_active = true AND actor.is_active = true AND r.is_active = true "
        " AND actor.role = 'manager'"
        "), target AS MATERIALIZED ("
        " SELECT e.id, e.restaurant_id, e.membership_id, e.employment_status AS old_status, a.membership_id AS actor_id "
        " FROM employees e CROSS JOIN actor a "
        " WHERE e.restaurant_id = a.restaurant_id AND e.id = $2::uuid "
        " AND e.employment_status <> $3 "
        " AND NOT EXISTS (SELECT 1 FROM attendance_sessions ats "
        "   WHERE ats.restaurant_id = e.restaurant_id AND ats.employee_id = e.id AND ats.clock_out_at IS NULL) "
        " FOR UPDATE OF e"
        "), updated AS ("
        " UPDATE employees e SET employment_status = $3, "
        " employment_status_reason = $4, employment_status_note = NULLIF($5, ''), "
        " terminated_at = CASE WHEN $3 = 'terminated' THEN CURRENT_DATE ELSE NULL END, updated_at = now() "
        " FROM target t WHERE e.id = t.id "
        " RETURNING e.id, e.restaurant_id, e.membership_id, t.old_status, e.employment_status, "
        " e.employment_status_reason, e.terminated_at, t.actor_id"
        "), membership_change AS ("
        " UPDATE restaurant_memberships rm SET is_active = ($3 = 'active') "
        " FROM updated u WHERE rm.id = u.membership_id AND rm.restaurant_id = u.restaurant_id RETURNING rm.id"
        "), revoked_sessions AS ("
        " UPDATE auth_sessions s SET revoked_at = clock_timestamp() "
        " FROM updated u WHERE $3 <> 'active' AND s.membership_id = u.membership_id "
        " AND s.restaurant_id = u.restaurant_id AND s.revoked_at IS NULL RETURNING s.id"
        "), revoked_credentials AS ("
        " UPDATE employee_credentials ec SET revoked_at = clock_timestamp() "
        " FROM updated u WHERE $3 <> 'active' AND ec.employee_id = u.id "
        " AND ec.restaurant_id = u.restaurant_id AND ec.revoked_at IS NULL RETURNING ec.id"
        "), revoked_invitations AS ("
        " UPDATE employee_invitations ei SET revoked_at = clock_timestamp() "
        " FROM updated u WHERE $3 <> 'active' AND ei.employee_id = u.id "
        " AND ei.restaurant_id = u.restaurant_id AND ei.accepted_at IS NULL AND ei.revoked_at IS NULL RETURNING ei.id"
        "), history AS ("
        " INSERT INTO employee_employment_history(restaurant_id, employee_id, actor_membership_id, old_status, new_status, reason, note) "
        " SELECT restaurant_id, id, actor_id, old_status, employment_status, $4, NULLIF($5, '') FROM updated RETURNING id"
        "), audit AS ("
        " INSERT INTO audit_logs(restaurant_id, actor_membership_id, action, entity_type, entity_id, details) "
        " SELECT restaurant_id, actor_id, 'employee.employment_status_changed', 'employee', id, "
        " jsonb_build_object('old_status', old_status, 'new_status', employment_status, 'reason', $4, 'note', NULLIF($5, '')) "
        " FROM updated RETURNING id"
        ") SELECT id::text AS employee_id, old_status, employment_status AS status, "
        " employment_status_reason AS reason, terminated_at::text AS terminated_at FROM updated",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*cb, drogon::k409Conflict, "EMPLOYEE_STATUS_CHANGE_REJECTED",
                           "Xodim topilmadi, holati allaqachon shu yoki ochiq ish smenasi bor. Avval smenani yakunlang.");
                return;
            }
            Json::Value result;
            result["employee_id"] = rows[0]["employee_id"].as<std::string>();
            result["old_status"] = rows[0]["old_status"].as<std::string>();
            result["status"] = rows[0]["status"].as<std::string>();
            result["reason"] = rows[0]["reason"].as<std::string>();
            result["terminated_at"] = rows[0]["terminated_at"].isNull()
                ? Json::Value(Json::nullValue) : Json::Value(rows[0]["terminated_at"].as<std::string>());
            (*cb)(make_response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            send_error(*cb, drogon::k500InternalServerError, "EMPLOYEE_STATUS_CHANGE_FAILED",
                       "Xodim holatini o‘zgartirib bo‘lmadi. Ma’lumotlarni tekshiring.");
        }, token_hash, employee_id, status, reason, note);
}

}
void get_my_daily_status(const drogon::HttpRequestPtr &request, Callback &&callback);
void get_my_daily_assignment(const drogon::HttpRequestPtr &request, Callback &&callback);

void register_manager_routes() {
    drogon::app().registerHandler("/api/v1/me/available-position-roles",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            list_available_job_positions(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler("/api/v1/manager/employee-invitations",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            revoke_employee_invitation(request, std::move(callback));
        }, {drogon::Patch});

    drogon::app().registerHandler("/api/v1/manager/employees",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            create_employee_invitation(request, std::move(callback));
        }, {drogon::Post});
    drogon::app().registerHandler("/api/v1/manager/employees",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            list_employees(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler("/api/v1/manager/employees/status",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            change_employment_status(request, std::move(callback));
        }, {drogon::Patch});
    drogon::app().registerHandler("/api/v1/manager/employee-invitations",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            list_employee_invitations(request, std::move(callback));
        }, {drogon::Get});

    drogon::app().registerHandler("/api/v1/me/position-profiles",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            list_my_position_profiles(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler("/api/v1/me/position-profiles",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            submit_my_position_profile(request, std::move(callback));
        }, {drogon::Post});

    drogon::app().registerHandler("/api/v1/manager/position-approvals",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            list_position_approvals(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler("/api/v1/manager/position-approvals",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            decide_position_approval(request, std::move(callback));
        }, {drogon::Patch});

    drogon::app().registerHandler("/api/v1/manager/work-areas",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            list_work_areas(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler("/api/v1/manager/work-areas",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            create_work_area(request, std::move(callback));
        }, {drogon::Post});
    drogon::app().registerHandler("/api/v1/manager/work-areas",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            update_work_area(request, std::move(callback));
        }, {drogon::Patch});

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

    drogon::app().registerHandler("/api/v1/me/daily-status",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            get_my_daily_status(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler("/api/v1/me/daily-assignment",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            get_my_daily_assignment(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler("/api/v1/manager/daily-status",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            set_daily_status(request, std::move(callback));
        }, {drogon::Put});
}

void get_my_daily_status(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
                   "Xodim akkauntiga qayta kiring.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT (clock_timestamp() AT TIME ZONE r.timezone)::date::text AS work_date, "
        "COALESCE(des.status, 'active') AS status, des.note, "
        "COALESCE(dr.status, 'not_created') AS roster_status "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "JOIN employees e ON e.restaurant_id = rm.restaurant_id "
        " AND e.membership_id = rm.id "
        "LEFT JOIN daily_rosters dr ON dr.restaurant_id = e.restaurant_id "
        " AND dr.work_date = (clock_timestamp() AT TIME ZONE r.timezone)::date "
        "LEFT JOIN daily_employee_statuses des ON des.restaurant_id = e.restaurant_id "
        " AND des.employee_id = e.id AND des.roster_id = dr.id "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'employee' AND e.employment_status = 'active'",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*cb, drogon::k403Forbidden, "EMPLOYEE_ACCESS_REQUIRED",
                           "Faol xodim profili topilmadi.");
                return;
            }
            Json::Value result;
            result["work_date"] = rows[0]["work_date"].as<std::string>();
            result["status"] = rows[0]["status"].as<std::string>();
            result["note"] = rows[0]["note"].isNull()
                ? Json::Value(Json::nullValue)
                : Json::Value(rows[0]["note"].as<std::string>());
            result["roster_status"] = rows[0]["roster_status"].as<std::string>();
            (*cb)(make_response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            send_error(*cb, drogon::k500InternalServerError, "DAILY_STATUS_UNAVAILABLE",
                       "Bugungi ish holatini yuklab bo‘lmadi.");
        },
        token_hash);
}

void get_my_daily_assignment(const drogon::HttpRequestPtr &request, Callback &&callback) {
    const auto bearer = auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
                   "Xodim akkauntiga qayta kiring.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT (clock_timestamp() AT TIME ZONE r.timezone)::date::text AS work_date, "
        "COALESCE(des.status, 'active') AS day_status, "
        "dpa.id::text AS assignment_id, dpa.position_code, "
        "dpa.work_area_id::text AS work_area_id, rwa.display_name AS work_area_name, "
        "dpa.assignment_note AS note, jp.display_name AS position_name "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "JOIN employees e ON e.restaurant_id = rm.restaurant_id "
        " AND e.membership_id = rm.id "
        "LEFT JOIN daily_rosters dr ON dr.restaurant_id = e.restaurant_id "
        " AND dr.work_date = (clock_timestamp() AT TIME ZONE r.timezone)::date "
        "LEFT JOIN daily_employee_statuses des ON des.restaurant_id = e.restaurant_id "
        " AND des.employee_id = e.id AND des.roster_id = dr.id "
        "LEFT JOIN daily_position_assignments dpa ON dpa.restaurant_id = e.restaurant_id "
        " AND dpa.employee_id = e.id AND dpa.roster_id = dr.id "
        "LEFT JOIN restaurant_work_areas rwa ON rwa.restaurant_id = dpa.restaurant_id "
        " AND rwa.id = dpa.work_area_id "
        "LEFT JOIN job_positions jp ON jp.code = dpa.position_code "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'employee' AND e.employment_status = 'active'",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*cb, drogon::k403Forbidden, "EMPLOYEE_ACCESS_REQUIRED",
                           "Faol xodim profili topilmadi.");
                return;
            }
            Json::Value result;
            result["work_date"] = rows[0]["work_date"].as<std::string>();
            result["day_status"] = rows[0]["day_status"].as<std::string>();
            if (!rows[0]["assignment_id"].isNull()) {
                result["assignment_id"] = rows[0]["assignment_id"].as<std::string>();
                result["position_code"] = rows[0]["position_code"].as<std::string>();
                result["position_name"] = rows[0]["position_name"].isNull()
                    ? Json::Value(Json::nullValue)
                    : Json::Value(rows[0]["position_name"].as<std::string>());
                result["work_area_id"] = rows[0]["work_area_id"].as<std::string>();
                result["work_area_name"] = rows[0]["work_area_name"].isNull()
                    ? Json::Value(Json::nullValue)
                    : Json::Value(rows[0]["work_area_name"].as<std::string>());
                result["note"] = rows[0]["note"].isNull()
                    ? Json::Value(Json::nullValue)
                    : Json::Value(rows[0]["note"].as<std::string>());
            } else {
                result["assignment_id"] = Json::Value(Json::nullValue);
                result["position_code"] = Json::Value(Json::nullValue);
                result["work_area_id"] = Json::Value(Json::nullValue);
                result["work_area_name"] = Json::Value(Json::nullValue);
                result["note"] = Json::Value(Json::nullValue);
            }
            (*cb)(make_response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            send_error(*cb, drogon::k500InternalServerError, "DAILY_ASSIGNMENT_UNAVAILABLE",
                       "Bugungi ish joyini yuklab bo‘lmadi.");
        },
        token_hash);
}

}
