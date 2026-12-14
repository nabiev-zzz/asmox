#include <drogon/drogon.h>

int main() {
    drogon::app()
        .addListener("0.0.0.0", 8080)
        .setThreadNum(1)
        .registerHandler(
            "/health",
            [](const drogon::HttpRequestPtr &,
               std::function<void(const drogon::HttpResponsePtr &)> &&callback) {
                Json::Value body;
                body["status"] = "ok";
                body["service"] = "asmox-api";
                body["version"] = "0.1.0";

                auto response = drogon::HttpResponse::newHttpJsonResponse(body);
                callback(response);
            },
            {drogon::Get}
        )
        .run();
}
