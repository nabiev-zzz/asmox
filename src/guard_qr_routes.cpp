#include "asmox/guard_qr_routes.h"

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

drogon::HttpResponsePtr json_response(const Json::Value &body,
                                      drogon::HttpStatusCode status) {
    auto result = drogon::HttpResponse::newHttpJsonResponse(body);
    result->setStatusCode(status);
    return result;
}

void fail(const Callback &callback, drogon::HttpStatusCode status,
          const char *code, const char *message) {
    Json::Value body;
    body["error"]["code"] = code;
    body["error"]["message"] = message;
    callback(json_response(body, status));
}

bool bearer_token(const drogon::HttpRequestPtr &request, std::string &token) {
    const auto parsed = auth::extract_bearer_token(
        request->getHeader("authorization"));
    if (!parsed) return false;
    token = *parsed;
    return true;
}

bool valid_qr_token(const std::string &value) {
    if (value.size() != 64) return false;
    for (const unsigned char ch : value) {
        if (!std::isxdigit(ch) || (ch >= 'A' && ch <= 'F')) return false;
    }
    return true;
}

void issue_guard_qr(const drogon::HttpRequestPtr &request,
                    Callback &&callback) {
    std::string bearer;
    if (!bearer_token(request, bearer)) {
        fail(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
             "Qorovul akkauntiga qayta kiring.");
        return;
    }

    std::string raw_qr;
    try {
        raw_qr = security::generate_qr_token();
    } catch (...) {
        fail(callback, drogon::k500InternalServerError, "QR_GENERATION_FAILED",
             "Davomat QR-kodini yaratib bo‘lmadi.");
        return;
    }

    const std::string session_hash = security::sha256_hex(bearer);
    const std::string qr_hash = security::sha256_hex(raw_qr);
    auto cb = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, rm.id AS guard_membership_id "
        " FROM auth_sessions s "
        " JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "  AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND rm.role = 'guard' AND r.is_active = true"
        ") SELECT q.qr_session_id::text, q.expires_at::text "
        "FROM actor a CROSS JOIN LATERAL "
        "issue_guard_attendance_qr(a.restaurant_id, a.guard_membership_id, $2::char(64)) q",
        [cb, raw_qr](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                fail(*cb, drogon::k403Forbidden, "GUARD_ACCESS_REQUIRED",
                     "QR-kodni faqat faol Qorovul profili chiqara oladi.");
                return;
            }
            Json::Value result;
            result["qr_session_id"] = rows[0]["qr_session_id"].as<std::string>();
            result["qr_token"] = raw_qr;
            result["expires_at"] = rows[0]["expires_at"].as<std::string>();
            result["valid_for_seconds"] = 60;
            result["refresh_after_seconds"] = 40;
            result["usage"] = "one_scan_per_employee";
            (*cb)(json_response(result, drogon::k201Created));
        },
        [cb](const std::exception_ptr &) {
            fail(*cb, drogon::k409Conflict, "GUARD_QR_NOT_ISSUED",
                 "Qorovul QR-kodini chiqarib bo‘lmadi. Qayta urinib ko‘ring.");
        },
        session_hash, qr_hash);
}

void record_employee_scan(const drogon::HttpRequestPtr &request,
                          Callback &&callback) {
    std::string bearer;
    if (!bearer_token(request, bearer)) {
        fail(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
             "Davomatni qayd etish uchun akkauntingizga kiring.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("qr_token") ||
        !(*body)["qr_token"].isString() ||
        !valid_qr_token((*body)["qr_token"].asString())) {
        fail(callback, drogon::k400BadRequest, "INVALID_QR_TOKEN",
             "Qorovul ekranidagi QR-kodni qayta skanerlang.");
        return;
    }

    const std::string session_hash = security::sha256_hex(bearer);
    const std::string qr_hash = security::sha256_hex((*body)["qr_token"].asString());
    auto cb = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, rm.id AS employee_membership_id "
        " FROM auth_sessions s "
        " JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "  AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND rm.role = 'employee' AND r.is_active = true"
        ") SELECT x.attendance_session_id::text, x.completed_action, "
        " x.recorded_at::text, x.employee_name "
        "FROM actor a CROSS JOIN LATERAL "
        "record_employee_guard_qr_scan(a.restaurant_id, a.employee_membership_id, $2::char(64)) x",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                fail(*cb, drogon::k403Forbidden, "EMPLOYEE_ACCESS_REQUIRED",
                     "Davomat QR-kodini faqat faol xodim akkaunti skanerlay oladi.");
                return;
            }
            Json::Value result;
            result["attendance_session_id"] = rows[0]["attendance_session_id"].as<std::string>();
            result["action"] = rows[0]["completed_action"].as<std::string>();
            result["recorded_at"] = rows[0]["recorded_at"].as<std::string>();
            result["employee_name"] = rows[0]["employee_name"].as<std::string>();
            result["status"] = rows[0]["completed_action"].as<std::string>() == "clock_in"
                ? "working" : "pending_approval";
            result["message"] = rows[0]["completed_action"].as<std::string>() == "clock_in"
                ? "Ishga kelganingiz qayd etildi." : "Ishdan ketganingiz qayd etildi.";
            (*cb)(json_response(result, drogon::k201Created));
        },
        [cb](const std::exception_ptr &) {
            fail(*cb, drogon::k409Conflict, "ATTENDANCE_SCAN_REJECTED",
                 "QR-kod eskirgan, takroran ishlatilgan yoki bugungi holatingiz davomatga ruxsat bermaydi.");
        },
        session_hash, qr_hash);
}

void get_guard_live_attendance(const drogon::HttpRequestPtr &request,
                               Callback &&callback) {
    std::string bearer;
    if (!bearer_token(request, bearer)) {
        fail(callback, drogon::k401Unauthorized, "AUTHENTICATION_REQUIRED",
             "Qorovul akkauntiga qayta kiring.");
        return;
    }
    const std::string session_hash = security::sha256_hex(bearer);
    const std::string work_date = request->getParameter("work_date");
    auto cb = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, r.timezone "
        " FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "  AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND rm.role = 'guard' AND r.is_active = true"
        "), day AS MATERIALIZED ("
        " SELECT restaurant_id, timezone, "
        " COALESCE(NULLIF($2, '')::date, (clock_timestamp() AT TIME ZONE timezone)::date) AS work_date "
        " FROM actor"
        "), people AS ("
        " SELECT e.id, e.employee_code, e.full_name, "
        " s.id AS session_id, s.clock_in_at, s.clock_out_at, s.status "
        " FROM day d JOIN employees e ON e.restaurant_id = d.restaurant_id "
        " AND e.employment_status = 'active' "
        " LEFT JOIN LATERAL ("
        "  SELECT x.id, x.clock_in_at, x.clock_out_at, x.status "
        "  FROM attendance_sessions x "
        "  WHERE x.restaurant_id = e.restaurant_id AND x.employee_id = e.id "
        "   AND x.clock_in_at >= (d.work_date::timestamp AT TIME ZONE d.timezone) "
        "   AND x.clock_in_at < ((d.work_date + 1)::timestamp AT TIME ZONE d.timezone) "
        "  ORDER BY x.clock_in_at DESC LIMIT 1"
        " ) s ON true"
        ") SELECT (SELECT count(*) FROM actor)::int AS actor_count, "
        " COALESCE(jsonb_agg(jsonb_build_object("
        "  'employee_id', id::text, 'employee_code', employee_code, "
        "  'full_name', full_name, 'session_id', session_id::text, "
        "  'clock_in_at', clock_in_at, 'clock_out_at', clock_out_at, "
        "  'status', CASE WHEN session_id IS NULL THEN 'not_arrived' "
        "    WHEN clock_out_at IS NULL THEN 'working' ELSE 'left' END"
        " ) ORDER BY lower(full_name)), '[]'::jsonb)::text AS employees, "
        " count(*) FILTER (WHERE session_id IS NOT NULL)::int AS arrived_count, "
        " count(*) FILTER (WHERE session_id IS NOT NULL AND clock_out_at IS NULL)::int AS working_count, "
        " count(*) FILTER (WHERE session_id IS NOT NULL AND clock_out_at IS NOT NULL)::int AS left_count "
        "FROM people",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty() || rows[0]["actor_count"].as<int>() == 0) {
                fail(*cb, drogon::k403Forbidden, "GUARD_ACCESS_REQUIRED",
                     "Davomat ro‘yxatini faqat faol Qorovul ko‘ra oladi.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["employees"].as<std::string>(), result["employees"]);
            result["arrived_count"] = rows[0]["arrived_count"].as<int>();
            result["working_count"] = rows[0]["working_count"].as<int>();
            result["left_count"] = rows[0]["left_count"].as<int>();
            (*cb)(json_response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            fail(*cb, drogon::k500InternalServerError, "ATTENDANCE_LIST_FAILED",
                 "Davomat ro‘yxatini yuklab bo‘lmadi.");
        },
        session_hash, work_date);
}
}  // namespace

void register_guard_qr_routes() {
    drogon::app().registerHandler(
        "/api/v1/guard/attendance-qr",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            issue_guard_qr(request, std::move(callback));
        }, {drogon::Post});
    drogon::app().registerHandler(
        "/api/v1/me/attendance-scan",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            record_employee_scan(request, std::move(callback));
        }, {drogon::Post});
    drogon::app().registerHandler(
        "/api/v1/guard/attendance",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            get_guard_live_attendance(request, std::move(callback));
        }, {drogon::Get});
}
}  // namespace asmox::http
