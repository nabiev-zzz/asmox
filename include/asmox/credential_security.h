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

// Hashes an employee PIN with Argon2id and a fresh cryptographic salt.
// The encoded result is suitable for storage in employee_credentials.secret_hash.
[[nodiscard]] std::string hash_pin(std::string_view pin);

// Verifies a PIN against an Argon2id encoded hash. Returns false for malformed hashes.
[[nodiscard]] bool verify_pin(std::string_view pin,
                              std::string_view encoded_hash) noexcept;

}  // namespace asmox::security
