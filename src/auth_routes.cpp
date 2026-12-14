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

void register_owner(const drogon::HttpRequestPtr &request,
                   ResponseCallback &&callback) {
    const auto body = request->getJsonObject();
    if (!body || !body->isObject()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
                   "A JSON request body is required.");
        return;
    }
    const auto string_value = [&body](const char *key) -> std::string {
        return body->isMember(key) && (*body)[key].isString()
            ? (*body)[key].asString() : std::string{};
    };
    const std::string full_name = string_value("full_name");
    const std::string restaurant_name = string_value("restaurant_name");
    std::string email = string_value("email");
    std::string phone = string_value("phone");
    const std::string password = string_value("password");

    if (full_name.size() < 2 || full_name.size() > 160 ||
        restaurant_name.empty() || restaurant_name.size() > 160 ||
        (email.empty() && phone.empty()) ||
        (!email.empty() && (email.size() > 254 || email.find('@') == std::string::npos)) ||
        (!phone.empty() && (phone.size() < 7 || phone.size() > 20)) ||
        password.size() < 12 || password.size() > 128) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REGISTRATION",
                   "Ism, restoran nomi, telefon yoki email va 12–128 belgili parolni to‘g‘ri kiriting.");
        return;
    }
    try {
        while (!phone.empty() && phone.front() == ' ') phone.erase(phone.begin());
        while (!phone.empty() && phone.back() == ' ') phone.pop_back();
    } catch (...) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REGISTRATION",
                   "Telefon raqami noto‘g‘ri.");
        return;
    }

    std::string password_hash;
    std::string ttl;
    std::string raw_token;
    try {
        password_hash = security::hash_password(password);
        ttl = session_ttl_seconds();
        raw_token = security::generate_session_token();
    } catch (...) {
        send_error(callback, drogon::k500InternalServerError,
                   "REGISTRATION_UNAVAILABLE",
                   "Ro‘yxatdan o‘tish vaqtincha ishlamayapti.");
        return;
    }
    const std::string token_hash = security::sha256_hex(raw_token);
    const std::string ip_address = request->peerAddr().toIp();
    const std::string user_agent = request->getHeader("user-agent");
    auto response_callback =
        std::make_shared<ResponseCallback>(std::move(callback));

    // One PostgreSQL statement creates the identity, restaurant, owner
    // membership and first session atomically. The role is never client-selected.
    drogon::app().getDbClient()->execSqlAsync(
        "WITH new_user AS ("
        " INSERT INTO users(email, phone, password_hash, display_name) "
        " VALUES (NULLIF($1, ''), NULLIF($2, ''), $3, $4) "
        " RETURNING id, display_name"
        "), new_restaurant AS ("
        " INSERT INTO restaurants(name) SELECT $5 FROM new_user "
        " RETURNING id, name"
        "), new_membership AS ("
        " INSERT INTO restaurant_memberships(restaurant_id, user_id, role) "
        " SELECT r.id, u.id, 'owner' FROM new_restaurant r CROSS JOIN new_user u "
        " RETURNING id, restaurant_id, user_id, role"
        "), new_session AS ("
        " INSERT INTO auth_sessions(user_id, restaurant_id, membership_id, token_hash, "
        " expires_at, ip_address, user_agent) "
        " SELECT m.user_id, m.restaurant_id, m.id, $6, "
        " now() + ($7::bigint * interval '1 second'), NULLIF($8, '')::inet, NULLIF($9, '') "
        " FROM new_membership m RETURNING user_id, restaurant_id, membership_id, expires_at"
        ") SELECT u.id::text AS user_id, u.display_name, "
        "m.id::text AS membership_id, m.restaurant_id::text, m.role, "
        "r.name AS restaurant_name, s.expires_at::text "
        "FROM new_session s JOIN new_user u ON u.id = s.user_id "
        "JOIN new_membership m ON m.id = s.membership_id "
        "JOIN new_restaurant r ON r.id = s.restaurant_id",
        [response_callback, raw_token](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*response_callback, drogon::k500InternalServerError,
                           "REGISTRATION_FAILED", "Hisob yaratilmadi.");
                return;
            }
            Json::Value result;
            result["access_token"] = raw_token;
            result["token_type"] = "Bearer";
            result["expires_at"] = rows[0]["expires_at"].as<std::string>();
            result["user"]["id"] = rows[0]["user_id"].as<std::string>();
            result["user"]["display_name"] = rows[0]["display_name"].as<std::string>();
            Json::Value membership;
            membership["membership_id"] = rows[0]["membership_id"].as<std::string>();
            membership["restaurant_id"] = rows[0]["restaurant_id"].as<std::string>();
            membership["role"] = rows[0]["role"].as<std::string>();
            membership["restaurant_name"] = rows[0]["restaurant_name"].as<std::string>();
            result["memberships"] = Json::arrayValue;
            result["memberships"].append(membership);
            (*response_callback)(json_response(result, drogon::k201Created));
        },
        [response_callback](const std::exception_ptr &) {
            send_error(*response_callback, drogon::k409Conflict,
                       "ACCOUNT_ALREADY_EXISTS_OR_INVALID",
                       "Bu telefon yoki email avval ro‘yxatdan o‘tgan bo‘lishi mumkin. Ma’lumotlarni tekshiring.");
        },
        email, phone, password_hash, full_name, restaurant_name,
        token_hash, ttl, ip_address, user_agent);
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


void list_public_restaurants(const drogon::HttpRequestPtr &request,
                            ResponseCallback &&callback) {
    auto response_callback =
        std::make_shared<ResponseCallback>(std::move(callback));
    std::string query = request->getParameter("q");
    if (query.size() > 100) query.resize(100);
    // Treat SQL wildcard characters as literal search text.
    std::string pattern = "%";
    if (!query.empty()) {
        pattern.clear();
        pattern.push_back('%');
        for (const char ch : query) {
            if (ch == '%' || ch == '_' || ch == '!') pattern.push_back('!');
            pattern.push_back(ch);
        }
        pattern.push_back('%');
    }
    drogon::app().getDbClient()->execSqlAsync(
        "SELECT id::text, name, region, district, address, category, is_claimed "
        "FROM restaurants "
        "WHERE is_active = true AND ("
        "$1 = '%' OR name ILIKE $1 ESCAPE '!' "
        "OR COALESCE(region, '') ILIKE $1 ESCAPE '!' "
        "OR COALESCE(district, '') ILIKE $1 ESCAPE '!' "
        "OR COALESCE(address, '') ILIKE $1 ESCAPE '!') "
        "ORDER BY lower(name), COALESCE(region, ''), COALESCE(district, '') "
        "LIMIT 1000",
        [response_callback](const drogon::orm::Result &rows) {
            Json::Value result;
            result["restaurants"] = Json::arrayValue;
            for (const auto &row : rows) {
                Json::Value item;
                item["restaurant_id"] = row["id"].as<std::string>();
                item["name"] = row["name"].as<std::string>();
                item["region"] = row["region"].isNull() ? "" : row["region"].as<std::string>();
                item["district"] = row["district"].isNull() ? "" : row["district"].as<std::string>();
                item["address"] = row["address"].isNull() ? "" : row["address"].as<std::string>();
                item["category"] = row["category"].isNull() ? "" : row["category"].as<std::string>();
                item["is_claimed"] = row["is_claimed"].as<bool>();
                result["restaurants"].append(item);
            }
            (*response_callback)(json_response(result, drogon::k200OK));
        },
        [response_callback](const std::exception_ptr &) {
            send_error(*response_callback, drogon::k500InternalServerError,
                       "RESTAURANT_LIST_UNAVAILABLE",
                       "Restoranlar ro‘yxatini yuklab bo‘lmadi.");
        },
        pattern);
}

void register_employee(const drogon::HttpRequestPtr &request,
                       ResponseCallback &&callback) {
    const auto body = request->getJsonObject();
    if (!body || !body->isObject()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
                   "A JSON request body is required.");
        return;
    }
    const auto string_value = [&body](const char *key) -> std::string {
        return body->isMember(key) && (*body)[key].isString()
            ? (*body)[key].asString() : std::string{};
    };
    const std::string full_name = string_value("full_name");
    std::string email = string_value("email");
    std::string phone = string_value("phone");
    const std::string password = string_value("password");
    const std::string restaurant_id = string_value("restaurant_id");

    if (full_name.size() < 2 || full_name.size() > 160 ||
        (email.empty() && phone.empty()) ||
        (!email.empty() && (email.size() > 254 || email.find('@') == std::string::npos)) ||
        (!phone.empty() && (phone.size() < 7 || phone.size() > 20)) ||
        password.size() < 12 || password.size() > 128 ||
        restaurant_id.empty()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REGISTRATION",
                   "Ism, telefon yoki email, restoran va kamida 12 belgili parolni kiriting.");
        return;
    }
    std::string password_hash;
    std::string ttl;
    std::string raw_token;
    try {
        password_hash = security::hash_password(password);
        ttl = session_ttl_seconds();
        raw_token = security::generate_session_token();
    } catch (...) {
        send_error(callback, drogon::k500InternalServerError,
                   "REGISTRATION_UNAVAILABLE",
                   "Ro‘yxatdan o‘tish vaqtincha ishlamayapti.");
        return;
    }
    const std::string token_hash = security::sha256_hex(raw_token);
    const std::string ip_address = request->peerAddr().toIp();
    const std::string user_agent = request->getHeader("user-agent");
    auto response_callback =
        std::make_shared<ResponseCallback>(std::move(callback));

    // Employees may join a selected active restaurant, but the role is fixed
    // to employee and the initial job profile is submitted for manager approval.
    drogon::app().getDbClient()->execSqlAsync(
        "WITH selected_restaurant AS MATERIALIZED ("
        " SELECT id, name FROM restaurants WHERE id = $5::uuid AND is_active = true"
        "), new_user AS ("
        " INSERT INTO users(email, phone, password_hash, display_name) "
        " SELECT NULLIF($1, ''), NULLIF($2, ''), $3, $4 "
        " FROM selected_restaurant RETURNING id, display_name"
        "), new_membership AS ("
        " INSERT INTO restaurant_memberships(restaurant_id, user_id, role) "
        " SELECT r.id, u.id, 'employee' FROM selected_restaurant r CROSS JOIN new_user u "
        " RETURNING id, restaurant_id, user_id, role"
        "), new_employee AS ("
        " INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name, phone) "
        " SELECT m.restaurant_id, m.id, "
        " 'EMP-' || upper(substr(gen_random_uuid()::text, 1, 8)), $4, NULLIF($2, '') "
        " FROM new_membership m RETURNING id, restaurant_id, membership_id"
        "), new_session AS ("
        " INSERT INTO auth_sessions(user_id, restaurant_id, membership_id, token_hash, "
        " expires_at, ip_address, user_agent) "
        " SELECT m.user_id, m.restaurant_id, m.id, $6, "
        " now() + ($7::bigint * interval '1 second'), NULLIF($8, '')::inet, NULLIF($9, '') "
        " FROM new_membership m RETURNING user_id, restaurant_id, membership_id, expires_at"
        ") SELECT u.id::text AS user_id, u.display_name, "
        "m.id::text AS membership_id, m.restaurant_id::text, m.role, "
        "r.name AS restaurant_name, e.id::text AS employee_id, s.expires_at::text "
        "FROM new_session s JOIN new_user u ON u.id = s.user_id "
        "JOIN new_membership m ON m.id = s.membership_id "
        "JOIN new_employee e ON e.membership_id = m.id "
        "JOIN selected_restaurant r ON r.id = m.restaurant_id",
        [response_callback, raw_token](const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*response_callback, drogon::k404NotFound,
                           "RESTAURANT_NOT_AVAILABLE",
                           "Tanlangan restoran topilmadi yoki faol emas.");
                return;
            }
            Json::Value result;
            result["access_token"] = raw_token;
            result["token_type"] = "Bearer";
            result["expires_at"] = rows[0]["expires_at"].as<std::string>();
            result["user"]["id"] = rows[0]["user_id"].as<std::string>();
            result["user"]["display_name"] = rows[0]["display_name"].as<std::string>();
            result["employee"]["id"] = rows[0]["employee_id"].as<std::string>();
            Json::Value membership;
            membership["membership_id"] = rows[0]["membership_id"].as<std::string>();
            membership["restaurant_id"] = rows[0]["restaurant_id"].as<std::string>();
            membership["role"] = rows[0]["role"].as<std::string>();
            membership["restaurant_name"] = rows[0]["restaurant_name"].as<std::string>();
            result["memberships"] = Json::arrayValue;
            result["memberships"].append(membership);
            result["next_step"] = "submit_job_position";
            (*response_callback)(json_response(result, drogon::k201Created));
        },
        [response_callback](const std::exception_ptr &) {
            send_error(*response_callback, drogon::k409Conflict,
                       "ACCOUNT_ALREADY_EXISTS_OR_REGISTRATION_FAILED",
                       "Hisob yaratilmagan. Telefon/email avval ro‘yxatdan o‘tgan yoki kiritilgan ma’lumot noto‘g‘ri.");
        },
        email, phone, password_hash, full_name, restaurant_id,
        token_hash, ttl, ip_address, user_agent);
}

void accept_employee_invitation(const drogon::HttpRequestPtr &request,
                                ResponseCallback &&callback) {
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() || !body->isMember("token") ||
        !(*body)["token"].isString() || !body->isMember("password") ||
        !(*body)["password"].isString()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
                   "A one-time invitation token and a new password are required.");
        return;
    }
    const std::string invitation_token = (*body)["token"].asString();
    const std::string password = (*body)["password"].asString();
    if (invitation_token.size() != 64 || password.size() < 12 ||
        password.size() > 128) {
        send_error(callback, drogon::k400BadRequest, "INVALID_INVITATION_OR_PASSWORD",
                   "The invitation token is invalid or the password must be 12–128 characters.");
        return;
    }
    std::string password_hash;
    std::string ttl;
    std::string raw_session_token;
    try {
        password_hash = security::hash_password(password);
        ttl = session_ttl_seconds();
        raw_session_token = security::generate_session_token();
    } catch (...) {
        send_error(callback, drogon::k500InternalServerError,
                   "ACCOUNT_SETUP_UNAVAILABLE",
                   "Secure account setup is temporarily unavailable.");
        return;
    }

    const std::string invitation_hash = security::sha256_hex(invitation_token);
    const std::string session_hash = security::sha256_hex(raw_session_token);
    const std::string ip_address = request->peerAddr().toIp();
    const std::string user_agent = request->getHeader("user-agent");
    auto response_callback =
        std::make_shared<ResponseCallback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "WITH invitation AS MATERIALIZED ("
        " SELECT i.id, i.restaurant_id, i.employee_id, i.phone, e.full_name "
        " FROM employee_invitations i "
        " JOIN employees e ON e.restaurant_id = i.restaurant_id AND e.id = i.employee_id "
        " JOIN restaurants r ON r.id = i.restaurant_id "
        " WHERE i.token_hash = $1 AND i.accepted_at IS NULL AND i.revoked_at IS NULL "
        " AND i.expires_at > clock_timestamp() AND e.membership_id IS NULL "
        " AND e.employment_status = 'active' AND r.is_active = true "
        " FOR UPDATE OF i, e"
        "), created_user AS ("
        " INSERT INTO users(phone, password_hash, display_name) "
        " SELECT i.phone, $2, i.full_name FROM invitation i "
        " RETURNING id, phone, display_name"
        "), created_membership AS ("
        " INSERT INTO restaurant_memberships(restaurant_id, user_id, role) "
        " SELECT i.restaurant_id, u.id, 'employee' "
        " FROM invitation i CROSS JOIN created_user u "
        " RETURNING id, restaurant_id, user_id"
        "), linked_employee AS ("
        " UPDATE employees e SET membership_id = m.id, updated_at = clock_timestamp() "
        " FROM invitation i CROSS JOIN created_membership m "
        " WHERE e.restaurant_id = i.restaurant_id AND e.id = i.employee_id "
        " RETURNING e.id AS employee_id, e.restaurant_id, e.membership_id, m.user_id, e.full_name"
        "), accepted_invitation AS ("
        " UPDATE employee_invitations i SET accepted_at = clock_timestamp() "
        " FROM linked_employee e "
        " WHERE i.restaurant_id = e.restaurant_id AND i.employee_id = e.employee_id "
        " AND i.accepted_at IS NULL AND i.revoked_at IS NULL "
        " RETURNING i.id AS invitation_id, i.restaurant_id, i.employee_id"
        "), created_session AS ("
        " INSERT INTO auth_sessions(user_id, restaurant_id, membership_id, token_hash, "
        " expires_at, ip_address, user_agent) "
        " SELECT e.user_id, e.restaurant_id, e.membership_id, $3, "
        " now() + ($6::bigint * interval '1 second'), NULLIF($4, '')::inet, NULLIF($5, '') "
        " FROM linked_employee e JOIN accepted_invitation i "
        " ON i.restaurant_id = e.restaurant_id AND i.employee_id = e.employee_id "
        " RETURNING id, user_id, restaurant_id, membership_id, expires_at"
        ") SELECT u.id::text AS user_id, u.display_name, e.employee_id::text, "
        "e.restaurant_id::text, e.membership_id::text, r.name AS restaurant_name, "
        "cs.id::text AS session_id, cs.expires_at::text "
        "FROM created_session cs JOIN linked_employee e ON e.user_id = cs.user_id "
        "JOIN users u ON u.id = cs.user_id "
        "JOIN restaurants r ON r.id = cs.restaurant_id",
        [response_callback, raw_session_token](
            const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*response_callback, drogon::k409Conflict,
                           "INVITATION_INVALID_OR_USED",
                           "The invitation is expired, revoked, already used, or its phone number is already registered.");
                return;
            }
            Json::Value result;
            result["access_token"] = raw_session_token;
            result["token_type"] = "Bearer";
            result["expires_at"] = rows[0]["expires_at"].as<std::string>();
            result["user"]["id"] = rows[0]["user_id"].as<std::string>();
            result["user"]["display_name"] = rows[0]["display_name"].as<std::string>();
            result["employee"]["id"] = rows[0]["employee_id"].as<std::string>();
            result["membership"]["restaurant_id"] = rows[0]["restaurant_id"].as<std::string>();
            result["membership"]["membership_id"] = rows[0]["membership_id"].as<std::string>();
            result["membership"]["role"] = "employee";
            result["membership"]["restaurant_name"] = rows[0]["restaurant_name"].as<std::string>();
            result["next_step"] = "submit_job_position";
            (*response_callback)(json_response(result, drogon::k201Created));
        },
        [response_callback](const std::exception_ptr &) {
            send_error(*response_callback, drogon::k409Conflict,
                       "INVITATION_ACCEPTANCE_FAILED",
                       "The invitation could not be accepted. It may have expired, been used, or conflict with an existing account.");
        },
        invitation_hash, password_hash, session_hash, ip_address,
        user_agent, ttl);
}

void accept_role_invitation(const drogon::HttpRequestPtr &request,
                                ResponseCallback &&callback) {
    const auto body = request->getJsonObject();
    if (!body || !body->isObject() ||
        !body->isMember("token") || !(*body)["token"].isString() ||
        !body->isMember("full_name") || !(*body)["full_name"].isString() ||
        !body->isMember("password") || !(*body)["password"].isString()) {
        send_error(callback, drogon::k400BadRequest, "INVALID_REQUEST",
                   "A one-time invitation token, full_name and password are required.");
        return;
    }

    const std::string invitation_token = (*body)["token"].asString();
    const std::string full_name = (*body)["full_name"].asString();
    const std::string password = (*body)["password"].asString();
    if (invitation_token.size() != 64 || full_name.size() < 2 ||
        full_name.size() > 160 ||
        full_name.find_first_not_of(" \\t\\r\\n") == std::string::npos ||
        password.size() < 12 || password.size() > 128) {
        send_error(callback, drogon::k400BadRequest,
                   "INVALID_INVITATION_OR_PASSWORD",
                   "Taklifnoma havolasi, ism va 12–128 belgili parolni to‘g‘ri kiriting.");
        return;
    }

    std::string password_hash;
    std::string ttl;
    std::string raw_session_token;
    try {
        password_hash = security::hash_password(password);
        ttl = session_ttl_seconds();
        raw_session_token = security::generate_session_token();
    } catch (...) {
        send_error(callback, drogon::k500InternalServerError,
                   "ACCOUNT_SETUP_UNAVAILABLE",
                   "Secure account setup is temporarily unavailable.");
        return;
    }

    const std::string invitation_hash = security::sha256_hex(invitation_token);
    const std::string session_hash = security::sha256_hex(raw_session_token);
    const std::string ip_address = request->peerAddr().toIp();
    const std::string user_agent = request->getHeader("user-agent");
    auto response_callback =
        std::make_shared<ResponseCallback>(std::move(callback));

    drogon::app().getDbClient()->execSqlAsync(
        "WITH invitation AS MATERIALIZED ("
        " SELECT i.id, i.restaurant_id, i.phone, i.role "
        " FROM restaurant_role_invitations i "
        " JOIN restaurants r ON r.id = i.restaurant_id "
        " WHERE i.token_hash = $1 AND i.accepted_at IS NULL "
        " AND i.revoked_at IS NULL AND i.expires_at > clock_timestamp() "
        " AND r.is_active = true "
        " AND NOT EXISTS (SELECT 1 FROM users u WHERE u.phone = i.phone) "
        " FOR UPDATE OF i"
        "), created_user AS ("
        " INSERT INTO users(phone, password_hash, display_name) "
        " SELECT i.phone, $2, $3 FROM invitation i "
        " RETURNING id, phone, display_name"
        "), created_membership AS ("
        " INSERT INTO restaurant_memberships(restaurant_id, user_id, role) "
        " SELECT i.restaurant_id, u.id, i.role "
        " FROM invitation i CROSS JOIN created_user u "
        " RETURNING id, restaurant_id, user_id, role"
        "), accepted_invitation AS ("
        " UPDATE restaurant_role_invitations i "
        " SET accepted_at = clock_timestamp() "
        " FROM invitation inv JOIN created_membership m "
        " ON m.restaurant_id = inv.restaurant_id "
        " AND m.role = inv.role "
        " WHERE i.id = inv.id AND i.accepted_at IS NULL "
        " AND i.revoked_at IS NULL "
        " RETURNING i.id AS invitation_id, i.restaurant_id, i.role"
        "), created_session AS ("
        " INSERT INTO auth_sessions(user_id, restaurant_id, membership_id, token_hash, "
        " expires_at, ip_address, user_agent) "
        " SELECT m.user_id, m.restaurant_id, m.id, $4, "
        " now() + ($7::bigint * interval '1 second'), "
        " NULLIF($5, '')::inet, NULLIF($6, '') "
        " FROM created_membership m JOIN accepted_invitation i "
        " ON i.restaurant_id = m.restaurant_id AND i.role = m.role "
        " RETURNING id, user_id, restaurant_id, membership_id, expires_at"
        ") SELECT u.id::text AS user_id, u.display_name, "
        "m.id::text AS membership_id, m.restaurant_id::text, m.role, "
        "r.name AS restaurant_name, s.expires_at::text "
        "FROM created_session s JOIN created_user u ON u.id = s.user_id "
        "JOIN created_membership m ON m.id = s.membership_id "
        "JOIN restaurants r ON r.id = s.restaurant_id",
        [response_callback, raw_session_token](
            const drogon::orm::Result &rows) {
            if (rows.empty()) {
                send_error(*response_callback, drogon::k409Conflict,
                           "ROLE_INVITATION_INVALID_OR_USED",
                           "Taklifnoma muddati o‘tgan, bekor qilingan, ishlatilgan yoki telefon avval ro‘yxatdan o‘tgan.");
                return;
            }
            Json::Value result;
            result["access_token"] = raw_session_token;
            result["token_type"] = "Bearer";
            result["expires_at"] = rows[0]["expires_at"].as<std::string>();
            result["user"]["id"] = rows[0]["user_id"].as<std::string>();
            result["user"]["display_name"] =
                rows[0]["display_name"].as<std::string>();
            Json::Value membership;
            membership["membership_id"] =
                rows[0]["membership_id"].as<std::string>();
            membership["restaurant_id"] =
                rows[0]["restaurant_id"].as<std::string>();
            membership["role"] = rows[0]["role"].as<std::string>();
            membership["restaurant_name"] =
                rows[0]["restaurant_name"].as<std::string>();
            result["memberships"] = Json::arrayValue;
            result["memberships"].append(membership);
            (*response_callback)(json_response(result, drogon::k201Created));
        },
        [response_callback](const std::exception_ptr &) {
            send_error(*response_callback, drogon::k409Conflict,
                       "ROLE_INVITATION_ACCEPTANCE_FAILED",
                       "Taklifnomani qabul qilib bo‘lmadi. Telefon yoki taklifnoma holatini tekshiring.");
        },
        invitation_hash, password_hash, full_name, session_hash,
        ip_address, user_agent, ttl);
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
            "/api/v1/restaurants",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                list_public_restaurants(request, std::move(callback));
            },
            {drogon::Get})
        .registerHandler(
            "/api/v1/auth/register-employee",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                register_employee(request, std::move(callback));
            },
            {drogon::Post})
        .registerHandler(
            "/api/v1/auth/register-owner",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                register_owner(request, std::move(callback));
            },
            {drogon::Post})
        .registerHandler(
            "/api/v1/auth/login",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                login(request, std::move(callback));
            },
            {drogon::Post})
        .registerHandler(
            "/api/v1/auth/accept-employee-invitation",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                accept_employee_invitation(request, std::move(callback));
            },
            {drogon::Post})
        .registerHandler(
            "/api/v1/auth/accept-role-invitation",
            [](const drogon::HttpRequestPtr &request,
               ResponseCallback &&callback) {
                accept_role_invitation(request, std::move(callback));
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
