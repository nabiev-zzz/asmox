#include "asmox/owner_routes.h"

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
    auto response = drogon::HttpResponse::newHttpJsonResponse(body);
    response->setStatusCode(status);
    return response;
}

void send_error(const Callback &callback,
                drogon::HttpStatusCode status,
                const char *code,
                const char *message) {
    Json::Value body;
    body["error"]["code"] = code;
    body["error"]["message"] = message;
    callback(make_response(body, status));
}

bool valid_phone(const std::string &phone) {
    if (phone.size() < 7 || phone.size() > 20) return false;
    std::size_t digits = 0;
    for (std::size_t i = 0; i < phone.size(); ++i) {
        const unsigned char ch = static_cast<unsigned char>(phone[i]);
        if (ch == '+' && i == 0) continue;
        if (ch < '0' || ch > '9') return false;
        ++digits;
    }
    return digits >= 7 && digits <= 19;
}

void create_role_invitation(const drogon::HttpRequestPtr &request,
                            Callback &&callback) {
    const auto bearer =
        auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized,
                   "AUTHENTICATION_REQUIRED",
                   "A valid Bearer session token is required.");
        return;
    }

    const auto body = request->getJsonObject();
    if (!body || !body->isObject() ||
        !body->isMember("phone") || !(*body)["phone"].isString() ||
        !body->isMember("role") || !(*body)["role"].isString()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
                   "phone and role (manager or guard) are required.");
        return;
    }

    const std::string phone = (*body)["phone"].asString();
    const std::string role = (*body)["role"].asString();
    if (!valid_phone(phone) || (role != "manager" && role != "guard")) {
        send_error(callback, drogon::k400BadRequest, "INVALID_INVITATION_DATA",
                   "Telefon raqami noto‘g‘ri yoki lavozim Manager/Guard bo‘lishi kerak.");
        return;
    }

    const std::string token_hash = security::sha256_hex(*bearer);
    const std::string raw_invitation_token = security::generate_session_token();
    const std::string invitation_hash =
        security::sha256_hex(raw_invitation_token);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id, rm.id AS membership_id "
        " FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND r.is_active = true AND rm.role = 'owner'"
        "), created AS ("
        " INSERT INTO restaurant_role_invitations "
        " (restaurant_id, invited_by, phone, role, token_hash, expires_at) "
        " SELECT a.restaurant_id, a.membership_id, $2, $3, $4, "
        " clock_timestamp() + interval '7 days' "
        " FROM actor a WHERE NOT EXISTS (SELECT 1 FROM users u WHERE u.phone = $2) "
        " RETURNING id, phone, role, expires_at"
        ") SELECT (SELECT count(*) FROM actor)::int AS actor_count, "
        "(SELECT id::text FROM created LIMIT 1) AS invitation_id, "
        "(SELECT phone FROM created LIMIT 1) AS phone, "
        "(SELECT role FROM created LIMIT 1) AS role, "
        "(SELECT expires_at::text FROM created LIMIT 1) AS expires_at",
        [shared_callback, raw_invitation_token](
            const drogon::orm::Result &rows) {
            if (rows.empty() || rows[0]["actor_count"].as<int>() == 0) {
                send_error(*shared_callback, drogon::k403Forbidden,
                           "OWNER_ACCESS_REQUIRED",
                           "Manager yoki Qorovul taklif qilish faqat restoran egasiga ruxsat etilgan.");
                return;
            }
            if (rows[0]["invitation_id"].isNull()) {
                send_error(*shared_callback, drogon::k409Conflict,
                           "ROLE_INVITATION_CONFLICT",
                           "Bu telefon avval ro‘yxatdan o‘tgan yoki shu telefon uchun ochiq taklifnoma mavjud.");
                return;
            }

            Json::Value result;
            result["invitation"]["id"] =
                rows[0]["invitation_id"].as<std::string>();
            result["invitation"]["token"] = raw_invitation_token;
            result["invitation"]["phone"] = rows[0]["phone"].as<std::string>();
            result["invitation"]["role"] = rows[0]["role"].as<std::string>();
            result["invitation"]["expires_at"] =
                rows[0]["expires_at"].as<std::string>();
            result["invitation"]["delivery"] = "manual_secure_sharing";
            (*shared_callback)(make_response(result, drogon::k201Created));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k409Conflict,
                       "ROLE_INVITATION_CONFLICT",
                       "Taklifnoma yaratilmadi. Telefon raqami yoki ochiq taklifnomani tekshiring.");
        },
        token_hash, phone, role, invitation_hash);
}

void list_role_invitations(const drogon::HttpRequestPtr &request,
                           Callback &&callback) {
    const auto bearer =
        auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized,
                   "AUTHENTICATION_REQUIRED",
                   "A valid Bearer session token is required.");
        return;
    }
    const std::string token_hash = security::sha256_hex(*bearer);
    auto shared_callback = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "WITH actor AS MATERIALIZED ("
        " SELECT s.restaurant_id FROM auth_sessions s "
        " JOIN users u ON u.id = s.user_id "
        " JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        " AND rm.restaurant_id = s.restaurant_id "
        " JOIN restaurants r ON r.id = s.restaurant_id "
        " WHERE s.token_hash = $1 AND s.revoked_at IS NULL "
        " AND s.expires_at > clock_timestamp() AND u.is_active = true "
        " AND rm.is_active = true AND r.is_active = true AND rm.role = 'owner'"
        ") SELECT "
        "COALESCE((SELECT jsonb_agg(jsonb_build_object("
        "'membership_id', rm.id::text, 'display_name', u.display_name, "
        "'phone', u.phone, 'role', rm.role) ORDER BY rm.role, lower(u.display_name)) "
        "FROM actor a JOIN restaurant_memberships rm ON rm.restaurant_id = a.restaurant_id "
        "JOIN users u ON u.id = rm.user_id "
        "WHERE rm.is_active = true AND rm.role IN ('manager', 'guard')), "
        "'[]'::jsonb)::text AS members, "
        "COALESCE((SELECT jsonb_agg(jsonb_build_object("
        "'invitation_id', i.id::text, 'phone', i.phone, 'role', i.role, "
        "'created_at', i.created_at, 'expires_at', i.expires_at, "
        "'status', CASE WHEN i.accepted_at IS NOT NULL THEN 'accepted' "
        "WHEN i.revoked_at IS NOT NULL THEN 'revoked' "
        "WHEN i.expires_at <= clock_timestamp() THEN 'expired' ELSE 'pending' END) "
        "ORDER BY i.created_at DESC) "
        "FROM actor a JOIN restaurant_role_invitations i "
        "ON i.restaurant_id = a.restaurant_id), '[]'::jsonb)::text AS invitations "
        "FROM actor",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k403Forbidden,
                           "OWNER_ACCESS_REQUIRED",
                           "Bu bo‘lim faqat restoran egasi uchun.");
                return;
            }
            Json::Value result;
            Json::Reader reader;
            reader.parse(rows[0]["members"].as<std::string>(),
                         result["members"]);
            reader.parse(rows[0]["invitations"].as<std::string>(),
                         result["invitations"]);
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k500InternalServerError,
                       "ROLE_INVITATIONS_UNAVAILABLE",
                       "Boshqaruvchilar ro‘yxatini yuklab bo‘lmadi.");
        },
        token_hash);
}

void revoke_role_invitation(const drogon::HttpRequestPtr &request,
                            Callback &&callback) {
    const auto bearer =
        auth::extract_bearer_token(request->getHeader("authorization"));
    if (!bearer) {
        send_error(callback, drogon::k401Unauthorized,
                   "AUTHENTICATION_REQUIRED",
                   "A valid Bearer session token is required.");
        return;
    }
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() ||
        !body->isMember("invitation_id") ||
        !(*body)["invitation_id"].isString() ||
        (*body)["invitation_id"].asString().empty()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
                   "invitation_id is required.");
        return;
    }

    const std::string token_hash = security::sha256_hex(*bearer);
    const std::string invitation_id =
        (*body)["invitation_id"].asString();
    auto shared_callback = std::make_shared<Callback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "UPDATE restaurant_role_invitations i SET revoked_at = clock_timestamp() "
        "FROM auth_sessions s JOIN users u ON u.id = s.user_id "
        "JOIN restaurant_memberships rm ON rm.id = s.membership_id "
        "AND rm.restaurant_id = s.restaurant_id "
        "JOIN restaurants r ON r.id = s.restaurant_id "
        "WHERE i.restaurant_id = s.restaurant_id AND i.id = $2::uuid "
        "AND i.accepted_at IS NULL AND i.revoked_at IS NULL "
        "AND i.expires_at > clock_timestamp() "
        "AND s.token_hash = $1 AND s.revoked_at IS NULL "
        "AND s.expires_at > clock_timestamp() AND u.is_active = true "
        "AND rm.is_active = true AND r.is_active = true AND rm.role = 'owner' "
        "RETURNING i.id::text AS invitation_id",
        [shared_callback](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*shared_callback, drogon::k409Conflict,
                           "ROLE_INVITATION_NOT_REVOCABLE",
                           "Taklifnoma bekor qilinmagan, muddati o‘tgan yoki sizning restoraningizga tegishli emas.");
                return;
            }
            Json::Value result;
            result["invitation_id"] =
                rows[0]["invitation_id"].as<std::string>();
            result["status"] = "revoked";
            (*shared_callback)(make_response(result, drogon::k200OK));
        },
        [shared_callback](const std::exception_ptr &) {
            send_error(*shared_callback, drogon::k409Conflict,
                       "ROLE_INVITATION_NOT_REVOCABLE",
                       "Taklifnomani bekor qilib bo‘lmadi.");
        },
        token_hash, invitation_id);
}

}  // namespace

void register_owner_routes() {
    drogon::app().registerHandler(
        "/api/v1/owner/role-invitations",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            create_role_invitation(request, std::move(callback));
        },
        {drogon::Post});
    drogon::app().registerHandler(
        "/api/v1/owner/role-invitations",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            list_role_invitations(request, std::move(callback));
        },
        {drogon::Get});
    drogon::app().registerHandler(
        "/api/v1/owner/role-invitations",
        [](const drogon::HttpRequestPtr &request, Callback &&callback) {
            revoke_role_invitation(request, std::move(callback));
        },
        {drogon::Patch});
}

}  // namespace asmox::http
