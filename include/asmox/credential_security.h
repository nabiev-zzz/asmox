#pragma once

#include <string>
#include <string_view>

namespace asmox::security {

// Generates a 256-bit cryptographically random QR bearer token encoded as
// 64 lowercase hexadecimal characters. Return the raw token only once.
[[nodiscard]] std::string generate_qr_token();

// Returns the lowercase hexadecimal SHA-256 digest of the supplied token.
// Persist this digest, never the raw QR token.
[[nodiscard]] std::string sha256_hex(std::string_view value);

}  // namespace asmox::security
