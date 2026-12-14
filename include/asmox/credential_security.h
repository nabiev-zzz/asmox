#pragma once

#include <string>
#include <string_view>

namespace asmox::security {

// Generates a 256-bit cryptographically random bearer token encoded as
// 64 lowercase hexadecimal characters. Return raw tokens only once.
[[nodiscard]] std::string generate_qr_token();
[[nodiscard]] std::string generate_session_token();

// Returns the lowercase hexadecimal SHA-256 digest. Persist the digest,
// never the raw QR or session bearer token.
[[nodiscard]] std::string sha256_hex(std::string_view value);

// Argon2id password hashing with a fresh random salt.
[[nodiscard]] std::string hash_password(std::string_view password);
[[nodiscard]] bool verify_password(std::string_view password,
                                   std::string_view encoded_hash);

// Employee PIN helpers use the same Argon2id parameters and format.
[[nodiscard]] std::string hash_pin(std::string_view pin);
[[nodiscard]] bool verify_pin(std::string_view pin,
                              std::string_view encoded_hash);

}  // namespace asmox::security
