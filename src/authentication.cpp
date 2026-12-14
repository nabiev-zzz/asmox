#include "asmox/authentication.h"

#include <cctype>

namespace asmox::auth {
namespace {

bool is_hex_token(std::string_view token) {
    if (token.size() != 64) {
        return false;
    }
    for (const unsigned char character : token) {
        if (!std::isxdigit(character)) {
            return false;
        }
    }
    return true;
}

}  // namespace

std::optional<std::string> extract_bearer_token(
    std::string_view authorization) {
    constexpr std::string_view prefix = "Bearer ";
    if (authorization.size() <= prefix.size()) {
        return std::nullopt;
    }

    for (std::size_t index = 0; index < prefix.size(); ++index) {
        const auto actual = static_cast<unsigned char>(authorization[index]);
        const auto expected = static_cast<unsigned char>(prefix[index]);
        if (std::tolower(actual) != std::tolower(expected)) {
            return std::nullopt;
        }
    }

    const std::string_view token = authorization.substr(prefix.size());
    if (!is_hex_token(token)) {
        return std::nullopt;
    }
    return std::string(token);
}

}  // namespace asmox::auth
