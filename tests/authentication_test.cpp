#include "asmox/authentication.h"

#include <cstdlib>
#include <iostream>
#include <string>

namespace {

void expect(bool condition, const char *message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    const std::string token(64, 'a');
    const auto parsed = asmox::auth::extract_bearer_token("Bearer " + token);
    expect(parsed.has_value(), "valid bearer token is accepted");
    expect(*parsed == token, "token is returned unchanged");

    const auto mixed_case =
        asmox::auth::extract_bearer_token("bEaReR " + token);
    expect(mixed_case.has_value(), "scheme comparison is case-insensitive");

    expect(!asmox::auth::extract_bearer_token("").has_value(),
           "empty header is rejected");
    expect(!asmox::auth::extract_bearer_token(token).has_value(),
           "missing bearer scheme is rejected");
    expect(!asmox::auth::extract_bearer_token("Basic " + token).has_value(),
           "non-bearer scheme is rejected");
    expect(!asmox::auth::extract_bearer_token("Bearer short").has_value(),
           "short token is rejected");
    expect(!asmox::auth::extract_bearer_token("Bearer " + std::string(64, 'z')).has_value(),
           "non-hex token is rejected");
    expect(!asmox::auth::extract_bearer_token("Bearer  " + token).has_value(),
           "extra whitespace is rejected");
    expect(!asmox::auth::extract_bearer_token("Bearer " + token + " "),
           "trailing whitespace is rejected");

    std::cout << "Authentication parsing tests passed\\n";
    return 0;
}
