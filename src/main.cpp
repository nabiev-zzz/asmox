#include "asmox/auth_routes.h"
#include "asmox/attendance_routes.h"
#include "asmox/guard_report_routes.h"
#include "asmox/guard_qr_routes.h"
#include "asmox/manager_routes.h"
#include "asmox/owner_routes.h"

#include <drogon/drogon.h>
#include <drogon/orm/DbClient.h>

#include <charconv>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

std::string requiredEnv(const char *name) {
    const char *value = std::getenv(name);
    if (value == nullptr || *value == '\0') {
        throw std::runtime_error(std::string("Missing required environment variable: ") + name);
    }
    return value;
}

unsigned short parsePort(const char *name, unsigned short defaultValue) {
    const char *value = std::getenv(name);
    if (value == nullptr || *value == '\0') {
        return defaultValue;
    }

    unsigned int parsed = 0;
    const std::string_view input(value);
    const auto result = std::from_chars(input.data(), input.data() + input.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != input.data() + input.size() ||
        parsed == 0 || parsed > 65535) {
        throw std::runtime_error(std::string(name) + " must be an integer between 1 and 65535");
    }
    return static_cast<unsigned short>(parsed);
}

void importRestaurantDirectory() {
    const char *configuredPath = std::getenv("ASMOX_RESTAURANT_DIRECTORY_FILE");
    const std::string path = configuredPath != nullptr && *configuredPath != '\0'
        ? configuredPath : "/app/database/seeds/restaurant_directory.json";
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        LOG_INFO << "Restaurant directory seed not present; skipping startup import.";
        return;
    }
    const std::string payload(
        (std::istreambuf_iterator<char>(input)),
        std::istreambuf_iterator<char>());
    if (payload.empty() || payload == "[]\n" || payload == "[]") {
        LOG_INFO << "Restaurant directory seed is empty; skipping startup import.";
        return;
    }
    if (payload.size() > 25U * 1024U * 1024U) {
        throw std::runtime_error("Restaurant directory seed exceeds the 25 MiB safety limit.");
    }
    const auto first = payload.find_first_not_of(" \t\r\n");
    if (first == std::string::npos || payload[first] != '[') {
        throw std::runtime_error("Restaurant directory seed must be a JSON array.");
    }

    const auto imported = drogon::app().getDbClient()->execSqlSync(
        "INSERT INTO restaurants (name, directory_source, directory_source_id, "
        "region, district, address, latitude, longitude, category, phone, website, "
        "source_updated_at, is_claimed) "
        "SELECT left(btrim(x.name), 160), 'openstreetmap', x.source_id, "
        "NULLIF(x.region, ''), NULLIF(x.district, ''), NULLIF(x.address, ''), "
        "x.latitude, x.longitude, NULLIF(x.category, ''), NULLIF(x.phone, ''), "
        "NULLIF(x.website, ''), NULLIF(x.source_updated_at, '')::timestamptz, false "
        "FROM jsonb_to_recordset($1::jsonb) AS x("
        "source_id text, name text, region text, district text, address text, "
        "latitude double precision, longitude double precision, category text, "
        "phone text, website text, source_updated_at text) "
        "WHERE NULLIF(btrim(x.name), '') IS NOT NULL "
        "AND NULLIF(x.source_id, '') IS NOT NULL "
        "AND (x.latitude IS NULL OR x.latitude BETWEEN -90 AND 90) "
        "AND (x.longitude IS NULL OR x.longitude BETWEEN -180 AND 180) "
        "ON CONFLICT (directory_source, directory_source_id) "
        "WHERE directory_source IS NOT NULL AND directory_source_id IS NOT NULL "
        "DO UPDATE SET name = EXCLUDED.name, region = EXCLUDED.region, "
        "district = EXCLUDED.district, address = EXCLUDED.address, "
        "latitude = EXCLUDED.latitude, longitude = EXCLUDED.longitude, "
        "category = EXCLUDED.category, phone = EXCLUDED.phone, "
        "website = EXCLUDED.website, source_updated_at = EXCLUDED.source_updated_at, "
        "is_active = true, updated_at = clock_timestamp() "
        "RETURNING id",
        payload);
    LOG_INFO << "Restaurant directory snapshot imported/upserted "
             << imported.size() << " places from OpenStreetMap.";
}

void configureDatabase() {
    Json::Value database(Json::objectValue);
    database["name"] = "default";
    database["rdbms"] = "postgresql";
    database["host"] = requiredEnv("ASMOX_DB_HOST");
    database["port"] = parsePort("ASMOX_DB_PORT", 5432);
    database["dbname"] = requiredEnv("ASMOX_DB_NAME");
    database["user"] = requiredEnv("ASMOX_DB_USER");
    database["passwd"] = requiredEnv("ASMOX_DB_PASSWORD");
    database["is_fast"] = false;
    database["connection_number"] = 4;
    database["timeout"] = 5.0;

    Json::Value config(Json::objectValue);
    config["db_clients"].append(std::move(database));
    drogon::app().loadConfigJson(config);
}

drogon::HttpResponsePtr jsonResponse(const Json::Value &body,
                                     drogon::HttpStatusCode status) {
    auto response = drogon::HttpResponse::newHttpJsonResponse(body);
    response->setStatusCode(status);
    return response;
}

}  // namespace

int main() {
    try {
        configureDatabase();
    } catch (const std::exception &error) {
        // Startup errors identify missing/invalid configuration only.
        // Never print database credentials or connection strings.
        LOG_FATAL << "ASMOX startup configuration error: " << error.what();
        return 1;
    }

    unsigned short port = 8080;
    try {
        port = parsePort("PORT", 8080);
    } catch (const std::exception &error) {
        LOG_FATAL << "ASMOX server configuration error: " << error.what();
        return 1;
    }

    asmox::http::register_auth_routes();
    asmox::http::register_manager_routes();
    asmox::http::register_owner_routes();
    asmox::http::register_attendance_routes();
    asmox::http::register_guard_report_routes();
    asmox::http::register_guard_qr_routes();

    drogon::app()
        .addListener("0.0.0.0", port)
        .setThreadNum(1)
        .registerBeginningAdvice([] {
            try {
                importRestaurantDirectory();
            } catch (const std::exception &error) {
                LOG_FATAL << "ASMOX restaurant directory import failed: " << error.what();
                drogon::app().quit();
            }
        })
        .registerHandler(
            "/health",
            [](const drogon::HttpRequestPtr &,
               std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
                Json::Value body;
                body["status"] = "ok";
                body["service"] = "asmox-api";
                body["version"] = "0.1.0";
                callback(jsonResponse(body, drogon::k200OK));
            },
            {drogon::Get}
        )
        .registerHandler(
            "/ready",
            [](const drogon::HttpRequestPtr &,
               std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
                auto responseCallback =
                    std::make_shared<std::function<void(const drogon::HttpResponsePtr &)>>(std::move(callback));

                try {
                    auto database = drogon::app().getDbClient();
                    database->execSqlAsync(
                        "SELECT 1",
                        [responseCallback](const drogon::orm::Result &) {
                            Json::Value body;
                            body["status"] = "ready";
                            body["database"] = "ok";
                            (*responseCallback)(jsonResponse(body, drogon::k200OK));
                        },
                        [responseCallback](const std::exception_ptr &) {
                            Json::Value body;
                            body["status"] = "not_ready";
                            body["database"] = "unavailable";
                            (*responseCallback)(jsonResponse(body, drogon::k503ServiceUnavailable));
                        }
                    );
                } catch (...) {
                    Json::Value body;
                    body["status"] = "not_ready";
                    body["database"] = "unavailable";
                    (*responseCallback)(jsonResponse(body, drogon::k503ServiceUnavailable));
                }
            },
            {drogon::Get}
        )
        .run();
}
