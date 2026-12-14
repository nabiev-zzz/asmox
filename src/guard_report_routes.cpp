#include "asmox/guard_report_routes.h"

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

drogon::HttpResponsePtr make_response(const Json::Value &body,
                                      drogon::HttpStatusCode status) {
    auto result = drogon::HttpResponse::newHttpJsonResponse(body);
    result->setStatusCode(status);
    return result;
}

void send_error(const Callback &callback, drogon::HttpStatusCode status,
                const char *code, const char *message) {
    Json::Value body;
    body["error"]["code"] = code;
    body["error"]["message"] = message;
    callback(make_response(body, status));
}

bool read_token(const drogon::HttpRequestPtr &request, std::string &token) {
    const auto parsed = auth::extract_bearer_token(
        request->getHeader("authorization"));
    if (!parsed) return false;
    token = *parsed;
    return true;
}

void close_daily_report(const drogon::HttpRequestPtr &request,
                        Callback &&callback) {
    std::string bearer;
    if (!read_token(request, bearer)) {
        send_error(callback, drogon::k401Unauthorized,
                   "AUTHENTICATION_REQUIRED", "Qorovul akkaunti bilan kiring.");
        return;
    }

    std::string work_date;
    const auto body = request->getJsonObject();
    if (body && body->isObject() && body->isMember("work_date")) {
        if (!(*body)["work_date"].isString()) {
            send_error(callback, drogon::k400BadRequest,
                       "INVALID_WORK_DATE", "work_date YYYY-MM-DD formatida bo‘lishi kerak.");
            return;
        }
        work_date = (*body)["work_date"].asString();
        if (work_date.size() != 10) {
            send_error(callback, drogon::k400BadRequest,
                       "INVALID_WORK_DATE", "work_date YYYY-MM-DD formatida bo‘lishi kerak.");
            return;
        }
    }

    const std::string token_hash = security::sha256_hex(bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, rm.id AS guard_membership_id, r.timezone "
        " FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "  AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND r.is_active = true AND rm.role = 'guard'"
        "), day AS MATERIALIZED ("
        " SELECT a.*, COALESCE(NULLIF($2, '')::date, "
        " (clock_timestamp() AT TIME ZONE a.timezone)::date) AS work_date "
        " FROM actor a"
        "), employee_rows AS MATERIALIZED ("
        " SELECT e.id, e.employee_code, e.full_name, "
        " COALESCE(sess.sessions, '[]'::jsonb) AS sessions, "
        " COALESCE(sess.session_count, 0) AS session_count, "
        " COALESCE(sess.clocked_out_count, 0) AS clocked_out_count "
        " FROM day d JOIN employees e ON e.restaurant_id = d.restaurant_id "
        " AND e.employment_status = 'active' "
        " LEFT JOIN LATERAL ("
        "  SELECT jsonb_agg(jsonb_build_object("
        "   'session_id', s.id::text, 'clock_in_at', s.clock_in_at, "
        "   'clock_out_at', s.clock_out_at, "
        "   'clock_in_method', s.clock_in_method, "
        "   'clock_out_method', s.clock_out_method"
        "  ) ORDER BY s.clock_in_at) AS sessions, "
        "  count(*)::int AS session_count, "
        "  count(*) FILTER (WHERE s.clock_out_at IS NOT NULL)::int AS clocked_out_count "
        "  FROM attendance_sessions s "
        "  WHERE s.restaurant_id = e.restaurant_id AND s.employee_id = e.id "
        "   AND s.clock_in_at >= (d.work_date::timestamp AT TIME ZONE d.timezone) "
        "   AND s.clock_in_at < ((d.work_date + 1)::timestamp AT TIME ZONE d.timezone)"
        " ) sess ON true"
        "), summary AS ("
        " SELECT count(*)::int AS employee_count, "
        " count(*) FILTER (WHERE session_count > 0)::int AS clocked_in_count, "
        " count(*) FILTER (WHERE session_count > clocked_out_count)::int AS still_working_count, "
        " count(*) FILTER (WHERE session_count > 0 AND session_count = clocked_out_count)::int AS clocked_out_count, "
        " COALESCE(jsonb_agg(jsonb_build_object("
        "  'employee_id', id::text, 'employee_code', employee_code, "
        "  'full_name', full_name, 'sessions', sessions, "
        "  'status', CASE WHEN session_count = 0 THEN 'not_arrived' "
        "   WHEN session_count > clocked_out_count THEN 'working' ELSE 'left' END"
        " ) ORDER BY lower(full_name)),'[]'::jsonb) AS employees "
        " FROM employee_rows"
        "), saved AS ("
        " INSERT INTO guard_daily_reports("
        "  restaurant_id, work_date, guard_membership_id, report, "
        "  employee_count, clocked_in_count, clocked_out_count, still_working_count"
        " ) "
        " SELECT d.restaurant_id, d.work_date, d.guard_membership_id, "
        " jsonb_build_object('work_date', d.work_date, 'timezone', d.timezone, "
        "  'generated_at', clock_timestamp(), 'employees', s.employees), "
        " s.employee_count, s.clocked_in_count, s.clocked_out_count, s.still_working_count "
        " FROM day d CROSS JOIN summary s "
        " ON CONFLICT (restaurant_id, work_date) DO NOTHING "
        " RETURNING id, work_date, report, employee_count, clocked_in_count, "
        "  clocked_out_count, still_working_count, created_at"
        "), chosen AS ("
        " SELECT id, work_date, report, employee_count, clocked_in_count, "
        "  clocked_out_count, still_working_count, created_at, true AS created "
        " FROM saved "
        " UNION ALL "
        " SELECT r.id, r.work_date, r.report, r.employee_count, r.clocked_in_count, "
        "  r.clocked_out_count, r.still_working_count, r.created_at, false AS created "
        " FROM day d JOIN guard_daily_reports r "
        "  ON r.restaurant_id = d.restaurant_id AND r.work_date = d.work_date "
        " WHERE NOT EXISTS (SELECT 1 FROM saved)"
        ") SELECT c.id::text AS report_id, c.work_date::text AS work_date, "
        " c.report::text AS report, c.employee_count, c.clocked_in_count, "
        " c.clocked_out_count, c.still_working_count, c.created_at::text AS created_at, "
        " c.created, (SELECT count(*) FROM actor)::int AS actor_count FROM chosen c",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty() || rows[0]["actor_count"].as<int>() == 0) {
                send_error(*cb, drogon::k403Forbidden, "GUARD_ACCESS_REQUIRED",
                           "Kunlik hisobotni faqat faol Qorovul yopishi mumkin.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            result["report_id"] = rows[0]["report_id"].as<std::string>();
            result["work_date"] = rows[0]["work_date"].as<std::string>();
            reader.parse(rows[0]["report"].as<std::string>(), result["report"]);
            result["employee_count"] = rows[0]["employee_count"].as<int>();
            result["clocked_in_count"] = rows[0]["clocked_in_count"].as<int>();
            result["clocked_out_count"] = rows[0]["clocked_out_count"].as<int>();
            result["still_working_count"] = rows[0]["still_working_count"].as<int>();
            result["created_at"] = rows[0]["created_at"].as<std::string>();
            result["created_now"] = rows[0]["created"].as<bool>();
            result["immutable"] = true;
            (*cb)(make_response(result, rows[0]["created"].as<bool>()
                ? drogon::k201Created : drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            send_error(*cb, drogon::k409Conflict, "DAILY_REPORT_NOT_CLOSED",
                       "Hisobot saqlanmadi. Sana, davomat yozuvlari yoki arxiv holatini tekshiring.");
        },
        token_hash, work_date);
}

void list_daily_reports(const drogon::HttpRequestPtr &request,
                        Callback &&callback) {
    std::string bearer;
    if (!read_token(request, bearer)) {
        send_error(callback, drogon::k401Unauthorized,
                   "AUTHENTICATION_REQUIRED", "Qorovul akkaunti bilan kiring.");
        return;
    }
    const std::string token_hash = security::sha256_hex(bearer);
    auto cb = std::make_shared<Callback>(std::move(callback));
    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id FROM auth_sessions s "
        " JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "  AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND r.is_active = true AND rm.role = 'guard'"
        ") SELECT COALESCE(jsonb_agg(jsonb_build_object("
        " 'report_id', d.id::text, 'work_date', d.work_date, "
        " 'employee_count', d.employee_count, 'clocked_in_count', d.clocked_in_count, "
        " 'clocked_out_count', d.clocked_out_count, "
        " 'still_working_count', d.still_working_count, "
        " 'created_at', d.created_at, 'report', d.report"
        " ) ORDER BY d.work_date DESC), '[]'::jsonb)::text AS reports, "
        " (SELECT count(*) FROM actor)::int AS actor_count "
        " FROM actor a LEFT JOIN guard_daily_reports d "
        " ON d.restaurant_id = a.restaurant_id "
        " AND ($2 = '' OR d.work_date = $2::date)",
        [cb](const drogon::orm::Result &rows) {
            if (rows.empty() || rows[0]["actor_count"].as<int>() == 0) {
                send_error(*cb, drogon::k403Forbidden, "GUARD_ACCESS_REQUIRED",
                           "Arxivni faqat faol Qorovul ko‘ra oladi.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["reports"].as<std::string>(), result["reports"]);
            (*cb)(make_response(result, drogon::k200OK));
        },
        [cb](const std::exception_ptr &) {
            send_error(*cb, drogon::k500InternalServerError,
                       "DAILY_REPORT_ARCHIVE_UNAVAILABLE",
                       "Kunlik hisobotlar arxivini yuklab bo‘lmadi.");
        },
        token_hash, request->getParameter("work_date"));
}
}  // namespace

void register_guard_report_routes() {
    drogon::app().registerHandler(
        "/api/v1/guard/daily-reports/close",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            close_daily_report(request, std::move(callback));
        }, {drogon::Post});
    drogon::app().registerHandler(
        "/api/v1/guard/daily-reports",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            list_daily_reports(request, std::move(callback));
        }, {drogon::Get});
}
}  // namespace asmox::http
