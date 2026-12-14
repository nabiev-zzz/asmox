#include "asmox/auth_routes.h"
#include "asmox/attendance_routes.h"
#include "asmox/manager_routes.h"

#include <drogon/drogon.h>
#include <drogon/orm/DbClient.h>

#include <charconv>
#include <cstdlib>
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
    asmox::http::register_attendance_routes();

    drogon::app()
        .addListener("0.0.0.0", port)
        .setThreadNum(1)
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
