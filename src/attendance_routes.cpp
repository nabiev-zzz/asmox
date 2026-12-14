#include "asmox/attendance_routes.h"

#include "asmox/authentication.h"
#include "asmox/credential_security.h"

#include <drogon/drogon.h>
#include <drogon/orm/DbClient.h>

#include <cctype>
#include <memory>
#include <string>
#include <utility>

namespace asmox::http {
namespace {
using Callback = std::function<void(const drogon::HttpResponsePtr &)>;

drogon::HttpResponsePtr response(const Json::Value &body,
                                 drogon::HttpStatusCode status) {
    auto result = drogon::HttpResponse::newHttpJsonResponse(body);
    result->setStatusCode(status);
    return result;
}

void error(const Callback &callback, drogon::HttpStatusCode status,
           const char *code, const char *message) {
    Json::Value body;
    body["error"]["code"] = code;
    body["error"]["message"] = message;
    callback(response(body, status));
}

bool read_bearer(const drogon::HttpRequestPtr &request, std::string &token) {
    const auto parsed = auth::extract_bearer_token(
        request->getHeader("authorization"));
    if (!parsed) return false;
    token = *parsed;
    return true;
}

[[maybe_unused]] bool is_hex_token(const std::string &value) {
    if (value.size() != 64) return false;
    for (const unsigned char ch : value) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
            return false;
        }
    }
    return true;
}

[[maybe_unused]] bool is_six_digit_pin(const std::string &pin) {
    if (pin.size() != 6) return false;
    for (const unsigned char ch : pin) {
        if (!std::isdigit(ch)) return false;
    }
    return true;
}

[[maybe_unused]] void issue_employee_qr(const drogon::HttpRequestPtr &request,
                       Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("employee_id") ||
        !(*body)["employee_id"].isString() ||
        (*body)["employee_id"].asString().empty()) {
        error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
              "employee_id is required.");
        return;
    }

    std::string raw_qr;
    try {
        raw_qr = security::generate_qr_token();
    } catch (...) {
        error(callback, drogon::k500InternalServerError,
              "QR_GENERATION_FAILED", "A secure QR credential could not be generated.");
        return;
    }
    const std::string token_hash = security::sha256_hex(bearer);
    const std::string qr_hash = security::sha256_hex(raw_qr);
    const std::string employee_id = (*body)["employee_id"].asString();
    auto cb = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "SELECT issue_employee_qr_credential("
        "s.restaurant_id, rm.id, $2::uuid, $3::char(64))::text AS credential_id "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'guard'",
        [cb, raw_qr](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k403Forbidden, "GUARD_ACCESS_REQUIRED",
                      "An active guard session is required to manage employee QR credentials.");
                return;
            }
            Json::Value result;
            result["credential_id"] = rows[0]["credential_id"].as<std::string>();
            result["qr_token"] = raw_qr;
            result["delivery"] = "display_or_print_once";
            result["warning"] = "Save this QR token securely. It is shown only once.";
            (*cb)(response(result, drogon::k201Created));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k409Conflict, "QR_CREDENTIAL_NOT_ISSUED",
                  "The employee was not found, is inactive, or the guard lacks access.");
        },
        token_hash, employee_id, qr_hash);
}

[[maybe_unused]] void revoke_employee_qr(const drogon::HttpRequestPtr &request,
                         Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("credential_id") ||
        !(*body)["credential_id"].isString() ||
        (*body)["credential_id"].asString().empty()) {
        error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
              "credential_id is required.");
        return;
    }
    const std::string token_hash = security::sha256_hex(bearer);
    const std::string credential_id = (*body)["credential_id"].asString();
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT revoke_employee_qr_credential("
        "s.restaurant_id, rm.id, $2::uuid)::text AS credential_id "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'guard'",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k403Forbidden, "GUARD_ACCESS_REQUIRED",
                      "An active guard session is required to revoke employee QR credentials.");
                return;
            }
            Json::Value result;
            result["credential_id"] = rows[0]["credential_id"].as<std::string>();
            result["status"] = "revoked";
            (*cb)(response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k409Conflict, "QR_CREDENTIAL_NOT_REVOKED",
                  "The QR credential is not active in this restaurant or could not be revoked.");
        },
        token_hash, credential_id);
}

[[maybe_unused]] void set_my_attendance_pin(const drogon::HttpRequestPtr &request,
                           Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("pin") ||
        !(*body)["pin"].isString() ||
        !is_six_digit_pin((*body)["pin"].asString())) {
        error(callback, drogon::k400BadRequest, "INVALID_PIN",
              "PIN must contain exactly six digits.");
        return;
    }

    std::string pin_hash;
    try {
        pin_hash = security::hash_pin((*body)["pin"].asString());
    } catch (...) {
        error(callback, drogon::k500InternalServerError, "PIN_SETUP_FAILED",
              "A secure PIN could not be created.");
        return;
    }
    const std::string token_hash = security::sha256_hex(bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "SELECT set_employee_attendance_pin("
        "s.restaurant_id, rm.id, $2)::text AS credential_id "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'employee'",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k403Forbidden, "EMPLOYEE_ACCESS_REQUIRED",
                      "An active employee account is required to set an attendance PIN.");
                return;
            }
            Json::Value result;
            result["credential_id"] = rows[0]["credential_id"].as<std::string>();
            result["status"] = "pin_set";
            result["pin"] = "never_returned";
            (*cb)(response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k409Conflict, "PIN_NOT_SET",
                  "The PIN could not be saved for this employee account.");
        },
        token_hash, pin_hash);
}

[[maybe_unused]] void resolve_attendance_scan(const drogon::HttpRequestPtr &request,
                             Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("qr_token") ||
        !(*body)["qr_token"].isString() ||
        !is_hex_token((*body)["qr_token"].asString())) {
        error(callback, drogon::k400BadRequest, "INVALID_QR_TOKEN",
              "A valid 256-bit QR token is required.");
        return;
    }

    std::string raw_challenge;
    try {
        raw_challenge = security::generate_session_token();
    } catch (...) {
        error(callback, drogon::k500InternalServerError,
              "SCAN_CHALLENGE_FAILED", "A secure scan challenge could not be generated.");
        return;
    }
    const std::string session_hash = security::sha256_hex(bearer);
    const std::string qr_hash = security::sha256_hex((*body)["qr_token"].asString());
    const std::string challenge_hash = security::sha256_hex(raw_challenge);
    auto cb = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, rm.id AS membership_id, s.token_hash "
        " FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "  AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND r.is_active = true "
        " AND rm.role = 'guard'"
        "), target AS MATERIALIZED ("
        " SELECT e.id AS employee_id, e.employee_code, e.full_name "
        " FROM actor a JOIN employee_credentials ec "
        " ON ec.restaurant_id = a.restaurant_id "
        " AND ec.credential_type = 'qr_token' AND ec.secret_hash = $2 "
        " AND ec.revoked_at IS NULL "
        " AND (ec.expires_at IS NULL OR ec.expires_at > clock_timestamp()) "
        " JOIN employees e ON e.restaurant_id = ec.restaurant_id "
        " AND e.id = ec.employee_id AND e.employment_status = 'active'"
        "), issued AS MATERIALIZED ("
        " SELECT x.* FROM actor a CROSS JOIN target t CROSS JOIN LATERAL "
        " issue_attendance_scan_challenge(a.restaurant_id, a.membership_id, "
        " $2::char(64), a.token_hash, $3::char(64)) x"
        ") SELECT i.challenge_id::text, i.intended_action, i.expires_at::text, "
        "t.employee_id::text AS employee_id, t.employee_code, t.full_name "
        "FROM issued i CROSS JOIN target t",
        [cb, raw_challenge](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k403Forbidden, "SCAN_NOT_AUTHORIZED_OR_QR_INVALID",
                      "The scanner is not authorized or the employee QR credential is invalid.");
                return;
            }
            Json::Value result;
            result["challenge_token"] = raw_challenge;
            result["challenge_expires_at"] = rows[0]["expires_at"].as<std::string>();
            result["intended_action"] = rows[0]["intended_action"].as<std::string>();
            result["employee"]["id"] = rows[0]["employee_id"].as<std::string>();
            result["employee"]["employee_code"] = rows[0]["employee_code"].as<std::string>();
            result["employee"]["full_name"] = rows[0]["full_name"].as<std::string>();
            result["requires_pin"] = true;
            (*cb)(response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k403Forbidden, "SCAN_NOT_AUTHORIZED_OR_QR_INVALID",
                  "The scanner is not authorized or the employee QR credential is invalid.");
        },
        session_hash, qr_hash, challenge_hash);
}

[[maybe_unused]] void confirm_attendance_scan(const drogon::HttpRequestPtr &request,
                             Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("challenge_token") ||
        !(*body)["challenge_token"].isString() ||
        !body->isMember("pin") || !(*body)["pin"].isString() ||
        !is_hex_token((*body)["challenge_token"].asString()) ||
        !is_six_digit_pin((*body)["pin"].asString())) {
        error(callback, drogon::k400BadRequest, "INVALID_SCAN_CONFIRMATION",
              "A valid challenge token and six-digit employee PIN are required.");
        return;
    }

    const std::string session_hash = security::sha256_hex(bearer);
    const std::string challenge_hash = security::sha256_hex((*body)["challenge_token"].asString());
    const std::string pin = (*body)["pin"].asString();
    auto cb = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "SELECT s.restaurant_id::text AS restaurant_id, c.employee_id::text AS employee_id, "
        "ec.secret_hash AS pin_hash, ec.failed_attempts, "
        "COALESCE(ec.locked_until > clock_timestamp(), false) AS pin_locked "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "JOIN attendance_scan_challenges c ON c.restaurant_id = s.restaurant_id "
        " AND c.scanner_session_hash = $2::char(64) "
        " AND c.challenge_token_hash = $3::char(64) "
        " AND c.consumed_at IS NULL AND c.locked_at IS NULL "
        " AND c.expires_at > clock_timestamp() "
        "JOIN employees e ON e.restaurant_id = c.restaurant_id "
        " AND e.id = c.employee_id AND e.employment_status = 'active' "
        "JOIN employee_credentials ec ON ec.restaurant_id = e.restaurant_id "
        " AND ec.employee_id = e.id AND ec.credential_type = 'pin' "
        " AND ec.revoked_at IS NULL "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'guard'",
        [cb, pin, session_hash, challenge_hash](
            const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k409Conflict, "SCAN_CHALLENGE_INVALID",
                      "The scan challenge is invalid, expired, used, or has no active employee PIN.");
                return;
            }
            if (rows[0]["pin_locked"].as<bool>()) {
                error(*cb, drogon::k423Locked, "EMPLOYEE_PIN_LOCKED",
                      "The employee PIN is temporarily locked after repeated failures.");
                return;
            }

            const std::string restaurant_id = rows[0]["restaurant_id"].as<std::string>();
            const std::string employee_id = rows[0]["employee_id"].as<std::string>();
            const std::string pin_hash = rows[0]["pin_hash"].as<std::string>();
            if (!security::verify_pin(pin, pin_hash)) {
                auto failure_cb = std::make_shared<Callback>(*cb);
                drogon::app().getDbClient()->execSqlAsync(
                    "SELECT f.attempts, record_scan_challenge_pin_failure("
                    "$1::uuid, $3::char(64), $4::char(64)) AS challenge_attempts "
                    "FROM record_employee_pin_failure($1::uuid, $2::uuid) f",
                    [failure_cb](const drogon::orm::Result &) {
                        error(*failure_cb, drogon::k401Unauthorized, "EMPLOYEE_PIN_INVALID",
                              "The employee PIN is incorrect.");
                    },
                    [failure_cb](const std::exception_ptr &) {
                        error(*failure_cb, drogon::k500InternalServerError,
                              "PIN_ATTEMPT_RECORD_FAILED",
                              "The failed PIN attempt could not be recorded.");
                    },
                    restaurant_id, employee_id, challenge_hash, session_hash);
                return;
            }

            drogon::app().getDbClient()->execSqlAsync(
                "WITH confirmed AS MATERIALIZED ("
                " SELECT * FROM confirm_attendance_scan("
                " $1::uuid, $2::char(64), $3::char(64))"
                "), reset_failures AS MATERIALIZED ("
                " SELECT reset_employee_pin_failures($1::uuid, $4::uuid) "
                " FROM confirmed"
                ") SELECT c.attendance_session_id::text AS attendance_session_id, "
                "c.completed_action, c.recorded_at::text AS recorded_at "
                "FROM confirmed c CROSS JOIN reset_failures",
                [cb](const drogon::orm::Result &confirmed) {
                    if (confirmed.empty()) {
                        error(*cb, drogon::k409Conflict, "ATTENDANCE_NOT_RECORDED",
                              "The scan could not be completed. The employee's attendance state may have changed.");
                        return;
                    }
                    Json::Value result;
                    result["attendance_session_id"] =
                        confirmed[0]["attendance_session_id"].as<std::string>();
                    result["action"] = confirmed[0]["completed_action"].as<std::string>();
                    result["recorded_at"] = confirmed[0]["recorded_at"].as<std::string>();
                    result["status"] = result["action"].asString() == "clock_in"
                        ? "KELDI" : "KETDI";
                    (*cb)(response(result, drogon::k200OK));
                },
                [cb](const std::exception_ptr &) {
                    error(*cb, drogon::k409Conflict, "ATTENDANCE_NOT_RECORDED",
                          "The scan could not be completed. The employee's attendance state may have changed.");
                },
                restaurant_id, challenge_hash, session_hash, employee_id);
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k500InternalServerError, "SCAN_CONFIRMATION_UNAVAILABLE",
                  "The scan confirmation could not be verified.");
        },
        security::sha256_hex(bearer), session_hash, challenge_hash);
}


void get_my_attendance(const drogon::HttpRequestPtr &request,
                       Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const std::string token_hash = security::sha256_hex(bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT COALESCE(jsonb_agg(jsonb_build_object("
        "'session_id', a.id::text, 'clock_in_at', a.clock_in_at, "
        "'clock_out_at', a.clock_out_at, 'status', a.status, "
        "'clock_in_method', a.clock_in_method, "
        "'clock_out_method', a.clock_out_method) "
        "ORDER BY a.clock_in_at DESC) FILTER (WHERE a.id IS NOT NULL), "
        "'[]'::jsonb)::text AS attendance "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "JOIN employees e ON e.restaurant_id = rm.restaurant_id "
        " AND e.membership_id = rm.id "
        "LEFT JOIN attendance_sessions a ON a.restaurant_id = e.restaurant_id "
        " AND a.employee_id = e.id "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'employee' AND e.employment_status = 'active' "
        "GROUP BY e.id",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k403Forbidden, "EMPLOYEE_ACCESS_REQUIRED",
                      "An active employee membership is required to view attendance.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["attendance"].as<std::string>(),
                         result["attendance"]);
            (*cb)(response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k500InternalServerError,
                  "ATTENDANCE_HISTORY_UNAVAILABLE",
                  "Attendance history could not be loaded.");
        },
        token_hash);
}



bool is_work_date(const std::string &value) {
    if (value.size() != 10 || value[4] != '-' || value[7] != '-') return false;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (i == 4 || i == 7) continue;
        if (value[i] < '0' || value[i] > '9') return false;
    }
    return true;
}

void get_manager_attendance(const drogon::HttpRequestPtr &request,
                            Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const std::string work_date = request->getParameter("work_date");
    if (!is_work_date(work_date)) {
        error(callback, drogon::k400BadRequest, "INVALID_WORK_DATE",
              "work_date must use YYYY-MM-DD.");
        return;
    }
    const std::string token_hash = security::sha256_hex(bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, s.membership_id, r.timezone "
        " FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "  AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND r.is_active = true "
        " AND rm.role IN ('owner', 'manager')"
        ") "
        "SELECT $2::date::text AS work_date, "
        "jsonb_build_object("
        " 'present', count(a.id), "
        " 'working_now', count(a.id) FILTER (WHERE a.clock_out_at IS NULL), "
        " 'awaiting_approval', count(a.id) FILTER (WHERE a.status = 'pending_approval'), "
        " 'needs_review', count(a.id) FILTER (WHERE a.status = 'needs_review'), "
        " 'approved', count(a.id) FILTER (WHERE a.status = 'approved'), "
        " 'rejected', count(a.id) FILTER (WHERE a.status = 'rejected')"
        ")::text AS summary, "
        "COALESCE(jsonb_agg(jsonb_build_object("
        " 'session_id', a.id::text, "
        " 'employee', jsonb_build_object('id', e.id::text, "
        "   'employee_code', e.employee_code, 'full_name', e.full_name, 'phone', e.phone), "
        " 'day_status', COALESCE(des.status, 'active'), "
        " 'clock_in_at', a.clock_in_at, 'clock_out_at', a.clock_out_at, "
        " 'clock_in_method', a.clock_in_method, 'clock_out_method', a.clock_out_method, "
        " 'status', a.status, "
        " 'elapsed_seconds', floor(extract(epoch FROM "
        "   (COALESCE(a.clock_out_at, clock_timestamp()) - a.clock_in_at)))::bigint, "
        " 'events', COALESCE((SELECT jsonb_agg(jsonb_build_object("
        "   'event_type', ev.event_type, 'occurred_at', ev.occurred_at, 'method', ev.method) "
        "   ORDER BY ev.occurred_at) FROM attendance_events ev "
        "   WHERE ev.restaurant_id = a.restaurant_id AND ev.session_id = a.id), '[]'::jsonb), "
        " 'decision', (SELECT jsonb_build_object('decision', d.decision, "
        "   'note', d.note, 'decided_at', d.decided_at, 'manager_name', du.display_name) "
        "   FROM attendance_session_decisions d "
        "   JOIN restaurant_memberships drm ON drm.restaurant_id = d.restaurant_id "
        "    AND drm.id = d.actor_membership_id "
        "   JOIN users du ON du.id = drm.user_id "
        "   WHERE d.restaurant_id = a.restaurant_id AND d.session_id = a.id)"
        ") ORDER BY a.clock_in_at DESC) FILTER (WHERE a.id IS NOT NULL), "
        "'[]'::jsonb)::text AS sessions "
        "FROM actor x "
        "LEFT JOIN attendance_sessions a ON a.restaurant_id = x.restaurant_id "
        " AND a.clock_in_at >= ($2::date::timestamp AT TIME ZONE x.timezone) "
        " AND a.clock_in_at < (($2::date + 1)::timestamp AT TIME ZONE x.timezone) "
        "LEFT JOIN employees e ON e.restaurant_id = a.restaurant_id AND e.id = a.employee_id "
        "LEFT JOIN daily_rosters dr ON dr.restaurant_id = x.restaurant_id AND dr.work_date = $2::date "
        "LEFT JOIN daily_employee_statuses des ON des.restaurant_id = x.restaurant_id "
        " AND des.roster_id = dr.id AND des.employee_id = a.employee_id",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED",
                      "An active owner or manager session is required.");
                return;
            }
            Json::Value result;
            result["work_date"] = rows[0]["work_date"].as<std::string>();
            Json::Reader reader;
            reader.parse(rows[0]["summary"].as<std::string>(), result["summary"]);
            reader.parse(rows[0]["sessions"].as<std::string>(), result["sessions"]);
            (*cb)(response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k400BadRequest, "ATTENDANCE_REPORT_UNAVAILABLE",
                  "The selected date is invalid or the attendance report could not be loaded.");
        },
        token_hash, work_date);
}

void decide_manager_attendance(const drogon::HttpRequestPtr &request,
                               Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("session_id") ||
        !(*body)["session_id"].isString() || !body->isMember("decision") ||
        !(*body)["decision"].isString()) {
        error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
              "session_id and decision are required.");
        return;
    }
    const std::string session_id = (*body)["session_id"].asString();
    const std::string requested_decision = (*body)["decision"].asString();
    std::string decision;
    if (requested_decision == "approve") decision = "approved";
    else if (requested_decision == "reject") decision = "rejected";
    else {
        error(callback, drogon::k400BadRequest, "INVALID_DECISION",
              "decision must be approve or reject.");
        return;
    }
    std::string note;
    if (body->isMember("note") && !(*body)["note"].isNull()) {
        if (!(*body)["note"].isString()) {
            error(callback, drogon::k400BadRequest, "INVALID_NOTE", "note must be a string.");
            return;
        }
        note = (*body)["note"].asString();
    }
    if ((decision == "rejected" && note.size() < 3) || note.size() > 1000) {
        error(callback, drogon::k400BadRequest, "INVALID_NOTE",
              "A rejection reason must contain at least 3 characters; notes may not exceed 1000 characters.");
        return;
    }
    const std::string token_hash = security::sha256_hex(bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT result.decided_session_id::text AS session_id, "
        "result.resulting_status, result.decided_at::text AS decided_at "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "CROSS JOIN LATERAL decide_attendance_session("
        "s.restaurant_id, s.membership_id, $2::uuid, $3::text, NULLIF($4, '')) result "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true "
        "AND rm.role IN ('owner', 'manager')",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k409Conflict, "ATTENDANCE_DECISION_CONFLICT",
                      "The session is not awaiting approval, does not belong to this restaurant, or access is not authorized.");
                return;
            }
            Json::Value result;
            result["session_id"] = rows[0]["session_id"].as<std::string>();
            result["status"] = rows[0]["resulting_status"].as<std::string>();
            result["decided_at"] = rows[0]["decided_at"].as<std::string>();
            (*cb)(response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k409Conflict, "ATTENDANCE_DECISION_REJECTED",
                  "The attendance decision could not be recorded. Check the session state and rejection reason.");
        },
        token_hash, session_id, decision, note);
}



void submit_my_attendance_adjustment(const drogon::HttpRequestPtr &request,
                                     Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("session_id") ||
        !(*body)["session_id"].isString() || (*body)["session_id"].asString().empty() ||
        !body->isMember("reason") || !(*body)["reason"].isString()) {
        error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
              "session_id and reason are required.");
        return;
    }

    auto read_timestamp = [&](const char *field, std::string &value) -> bool {
        if (!body->isMember(field) || (*body)[field].isNull()) return true;
        if (!(*body)[field].isString()) return false;
        value = (*body)[field].asString();
        return value.size() <= 80;
    };
    std::string proposed_clock_in;
    std::string proposed_clock_out;
    if (!read_timestamp("proposed_clock_in", proposed_clock_in) ||
        !read_timestamp("proposed_clock_out", proposed_clock_out) ||
        (proposed_clock_in.empty() && proposed_clock_out.empty())) {
        error(callback, drogon::k400BadRequest, "INVALID_PROPOSED_TIME",
              "Provide at least one valid proposed_clock_in or proposed_clock_out timestamp.");
        return;
    }
    const std::string reason = (*body)["reason"].asString();
    if (reason.size() < 3 || reason.size() > 1000) {
        error(callback, drogon::k400BadRequest, "INVALID_REASON",
              "The correction reason must contain 3 to 1000 characters.");
        return;
    }

    const std::string token_hash = security::sha256_hex(bearer);
    const std::string session_id = (*body)["session_id"].asString();
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "INSERT INTO attendance_adjustments("
        "restaurant_id, session_id, requested_by, proposed_clock_in, proposed_clock_out, reason) "
        "SELECT s.restaurant_id, a.id, s.membership_id, "
        "NULLIF($3, '')::timestamptz, NULLIF($4, '')::timestamptz, $5 "
        "FROM auth_sessions s "
        "JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "JOIN employees e ON e.restaurant_id = rm.restaurant_id "
        " AND e.membership_id = rm.id "
        "JOIN attendance_sessions a ON a.restaurant_id = e.restaurant_id "
        " AND a.employee_id = e.id AND a.id = $2::uuid "
        "WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true "
        "AND rm.role = 'employee' "
        "RETURNING id::text AS adjustment_id, status, created_at::text AS created_at",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k403Forbidden, "EMPLOYEE_SESSION_ACCESS_REQUIRED",
                      "An active employee may request corrections only for their own attendance session.");
                return;
            }
            Json::Value result;
            result["adjustment_id"] = rows[0]["adjustment_id"].as<std::string>();
            result["status"] = rows[0]["status"].as<std::string>();
            result["created_at"] = rows[0]["created_at"].as<std::string>();
            (*cb)(response(result, drogon::k201Created));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k409Conflict, "ATTENDANCE_ADJUSTMENT_NOT_CREATED",
                  "The correction request conflicts with the session, proposed times, or an existing pending request.");
        },
        token_hash, session_id, proposed_clock_in, proposed_clock_out, reason);
}

void list_manager_attendance_adjustments(const drogon::HttpRequestPtr &request,
                                         Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const std::string token_hash = security::sha256_hex(bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, s.membership_id "
        " FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "  AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND r.is_active = true "
        " AND rm.role IN ('owner', 'manager')"
        ") "
        "SELECT COALESCE(jsonb_agg(jsonb_build_object("
        " 'adjustment_id', a.id::text, 'session_id', a.session_id::text, "
        " 'employee', jsonb_build_object('id', e.id::text, "
        "  'employee_code', e.employee_code, 'full_name', e.full_name), "
        " 'requested_by', requester.display_name, "
        " 'clock_in_at', s.clock_in_at, 'clock_out_at', s.clock_out_at, "
        " 'proposed_clock_in', a.proposed_clock_in, "
        " 'proposed_clock_out', a.proposed_clock_out, "
        " 'reason', a.reason, 'status', a.status, 'created_at', a.created_at, "
        " 'history', COALESCE((SELECT jsonb_agg(jsonb_build_object("
        "  'action', h.action, 'snapshot', h.snapshot, 'occurred_at', h.occurred_at, "
        "  'actor', actor_user.display_name) ORDER BY h.occurred_at) "
        "  FROM attendance_adjustment_history h "
        "  JOIN restaurant_memberships actor_rm ON actor_rm.restaurant_id = h.restaurant_id "
        "   AND actor_rm.id = h.actor_membership_id "
        "  JOIN users actor_user ON actor_user.id = actor_rm.user_id "
        "  WHERE h.restaurant_id = a.restaurant_id AND h.adjustment_id = a.id), '[]'::jsonb)"
        ") ORDER BY a.created_at DESC) FILTER (WHERE a.id IS NOT NULL), "
        "'[]'::jsonb)::text AS adjustments "
        "FROM actor x "
        "LEFT JOIN attendance_adjustments a ON a.restaurant_id = x.restaurant_id "
        " AND a.status = 'pending' "
        "LEFT JOIN attendance_sessions s ON s.restaurant_id = a.restaurant_id AND s.id = a.session_id "
        "LEFT JOIN employees e ON e.restaurant_id = s.restaurant_id AND e.id = s.employee_id "
        "LEFT JOIN restaurant_memberships req_rm ON req_rm.restaurant_id = a.restaurant_id "
        " AND req_rm.id = a.requested_by "
        "LEFT JOIN users requester ON requester.id = req_rm.user_id "
        "GROUP BY x.restaurant_id",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k403Forbidden, "MANAGER_ACCESS_REQUIRED",
                      "An active owner or manager session is required.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["adjustments"].as<std::string>(), result["adjustments"]);
            result["count"] = static_cast<Json::UInt>(result["adjustments"].size());
            (*cb)(response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k500InternalServerError, "ATTENDANCE_ADJUSTMENTS_UNAVAILABLE",
                  "The attendance correction queue could not be loaded.");
        },
        token_hash);
}

void decide_manager_attendance_adjustment(const drogon::HttpRequestPtr &request,
                                          Callback &&callback) {
    std::string bearer;
    if (!read_bearer(request, bearer)) {
        error(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
              "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("adjustment_id") ||
        !(*body)["adjustment_id"].isString() || !body->isMember("decision") ||
        !(*body)["decision"].isString()) {
        error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
              "adjustment_id and decision are required.");
        return;
    }
    const std::string adjustment_id = (*body)["adjustment_id"].asString();
    const std::string decision = (*body)["decision"].asString();
    if (decision != "approve" && decision != "reject") {
        error(callback, drogon::k400BadRequest, "INVALID_DECISION",
              "decision must be approve or reject.");
        return;
    }
    std::string note;
    if (body->isMember("note") && !(*body)["note"].isNull()) {
        if (!(*body)["note"].isString()) {
            error(callback, drogon::k400BadRequest, "INVALID_NOTE",
                  "note must be a string.");
            return;
        }
        note = (*body)["note"].asString();
    }
    if ((decision == "reject" && note.size() < 3) || note.size() > 1000) {
        error(callback, drogon::k400BadRequest, "INVALID_NOTE",
              "A rejection reason must contain 3 to 1000 characters; notes may not exceed 1000 characters.");
        return;
    }

    const std::string db_decision = decision == "approve" ? "approved" : "rejected";
    const std::string token_hash = security::sha256_hex(bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, s.membership_id "
        " FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "  AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND r.is_active = true "
        " AND rm.role IN ('owner', 'manager')"
        ") "
        "SELECT result.adjustment_id::text AS adjustment_id, "
        "result.resulting_status, result.decided_at::text AS decided_at, "
        "result.session_id::text AS session_id, "
        "COALESCE(adj.proposed_clock_in, sess.clock_in_at)::text AS applied_clock_in, "
        "COALESCE(adj.proposed_clock_out, sess.clock_out_at)::text AS applied_clock_out "
        "FROM actor s "
        "CROSS JOIN LATERAL decide_attendance_adjustment("
        "s.restaurant_id, s.membership_id, $2::uuid, $3::text, NULLIF($4, '')) result "
        "JOIN attendance_adjustments adj ON adj.restaurant_id = s.restaurant_id "
        " AND adj.id = result.adjustment_id "
        "JOIN attendance_sessions sess ON sess.restaurant_id = s.restaurant_id "
        " AND sess.id = result.session_id",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                error(*cb, drogon::k409Conflict, "ATTENDANCE_ADJUSTMENT_DECISION_CONFLICT",
                      "The request is no longer pending, is outside this restaurant, or cannot be applied.");
                return;
            }
            Json::Value result;
            result["adjustment_id"] = rows[0]["adjustment_id"].as<std::string>();
            result["session_id"] = rows[0]["session_id"].as<std::string>();
            result["status"] = rows[0]["resulting_status"].as<std::string>();
            result["decided_at"] = rows[0]["decided_at"].as<std::string>();
            if (result["status"].asString() == "approved") {
                result["applied_clock_in"] = rows[0]["applied_clock_in"].as<std::string>();
                result["applied_clock_out"] = rows[0]["applied_clock_out"].as<std::string>();
            }
            (*cb)(response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            error(*cb, drogon::k409Conflict, "ATTENDANCE_ADJUSTMENT_DECISION_REJECTED",
                  "The decision could not be recorded. Check the request state and decision note.");
        },
        token_hash, adjustment_id, db_decision, note);
}

}  // namespace

void register_attendance_routes() {
    drogon::app().registerHandler(
        "/api/v1/manager/attendance",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            get_manager_attendance(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler(
        "/api/v1/manager/attendance/decision",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            decide_manager_attendance(request, std::move(callback));
        }, {drogon::Patch});
    drogon::app().registerHandler(
        "/api/v1/guard/employee-qr",
        [](const drogon::HttpRequestPtr &, Callback &&callback) {
            error(callback, drogon::k410Gone, "LEGACY_QR_FLOW_DISABLED",
                  "Endi Qorovul xodim QR-kodini yaratmaydi. Qorovul umumiy QR chiqaradi, xodim esa o‘z telefonidan skanerlaydi.");
        }, {drogon::Post});
    drogon::app().registerHandler(
        "/api/v1/guard/employee-qr/revoke",
        [](const drogon::HttpRequestPtr &, Callback &&callback) {
            error(callback, drogon::k410Gone, "LEGACY_QR_FLOW_DISABLED",
                  "Shaxsiy xodim QR-kodlari bekor qilindi. Qorovulning vaqtinchalik QR sessiyasi ishlatiladi.");
        }, {drogon::Patch});
    drogon::app().registerHandler(
        "/api/v1/me/attendance-pin",
        [](const drogon::HttpRequestPtr &, Callback &&callback) {
            error(callback, drogon::k410Gone, "LEGACY_PIN_FLOW_DISABLED",
                  "Davomat QR orqali xodimning tizimga kirgan akkaunti bilan tasdiqlanadi.");
        }, {drogon::Post});
    drogon::app().registerHandler(
        "/api/v1/attendance/my",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            get_my_attendance(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler(
        "/api/v1/attendance/scan/resolve",
        [](const drogon::HttpRequestPtr &, Callback &&callback) {
            error(callback, drogon::k410Gone, "LEGACY_QR_FLOW_DISABLED",
                  "Davomatni xodim Qorovul ekranidagi QR-kodni skanerlash orqali qayd etadi.");
        }, {drogon::Post});
    drogon::app().registerHandler(
        "/api/v1/attendance/scan/confirm",
        [](const drogon::HttpRequestPtr &, Callback &&callback) {
            error(callback, drogon::k410Gone, "LEGACY_QR_FLOW_DISABLED",
                  "PIN bilan Qorovul skaneri oqimi o‘chirildi. Yangi xodim QR skaneridan foydalaning.");
        }, {drogon::Post});
    drogon::app().registerHandler(
        "/api/v1/attendance/adjustments",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            submit_my_attendance_adjustment(request, std::move(callback));
        }, {drogon::Post});
    drogon::app().registerHandler(
        "/api/v1/manager/attendance-adjustments",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            list_manager_attendance_adjustments(request, std::move(callback));
        }, {drogon::Get});
    drogon::app().registerHandler(
        "/api/v1/manager/attendance-adjustments/decision",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            decide_manager_attendance_adjustment(request, std::move(callback));
        }, {drogon::Patch});

}

}  // namespace asmox::http
