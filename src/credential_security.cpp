#include "asmox/credential_security.h"

#include <array>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <stdexcept>

#include <argon2.h>
#include <openssl/evp.h>
#include <openssl/rand.h>

namespace asmox::security {
namespace {

std::string to_hex(const unsigned char *bytes, std::size_t length) {
    std::ostringstream output;
    output << std::hex << std::setfill('0');
    for (std::size_t i = 0; i < length; ++i) {
        output << std::setw(2) << static_cast<unsigned int>(bytes[i]);
    }
    return output.str();
}

std::string hash_argon2id(std::string_view secret) {
    if (secret.empty()) {
        throw std::invalid_argument("Secret must not be empty");
    }

    constexpr std::uint32_t time_cost = 3;
    constexpr std::uint32_t memory_cost_kib = 65536;
    constexpr std::uint32_t parallelism = 1;
    constexpr std::size_t salt_length = 16;
    constexpr std::size_t hash_length = 32;
    const std::size_t encoded_length = argon2_encodedlen(
        time_cost, memory_cost_kib, parallelism,
        salt_length, hash_length, Argon2_id);

    std::array<unsigned char, salt_length> salt{};
    if (RAND_bytes(salt.data(), static_cast<int>(salt.size())) != 1) {
        throw std::runtime_error("Cryptographic salt generation failed");
    }

    std::string encoded(encoded_length, '\0');
    const int result = argon2id_hash_encoded(
        time_cost, memory_cost_kib, parallelism,
        secret.data(), secret.size(),
        salt.data(), salt.size(),
        hash_length, encoded.data(), encoded.size());

    if (result != ARGON2_OK) {
        throw std::runtime_error("Argon2id hashing failed");
    }
    return std::string(encoded.c_str());
}

bool verify_argon2id(std::string_view secret,
                     std::string_view encoded_hash) {
    if (secret.empty() || encoded_hash.empty()) {
        return false;
    }
    const std::string hash(encoded_hash);
    return argon2id_verify(hash.c_str(), secret.data(), secret.size()) == ARGON2_OK;
}

}  // namespace

std::string generate_qr_token() {
    std::array<unsigned char, 32> random_bytes{};
    if (RAND_bytes(random_bytes.data(),
                   static_cast<int>(random_bytes.size())) != 1) {
        throw std::runtime_error("Cryptographic random generation failed");
    }
    return to_hex(random_bytes.data(), random_bytes.size());
}

std::string generate_session_token() {
    return generate_qr_token();
}

std::string sha256_hex(std::string_view value) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_length = 0;
    const auto *input = reinterpret_cast<const unsigned char *>(value.data());

    if (EVP_Digest(input, value.size(), digest.data(), &digest_length,
                   EVP_sha256(), nullptr) != 1) {
        throw std::runtime_error("SHA-256 digest operation failed");
    }
    return to_hex(digest.data(), digest_length);
}

std::string hash_password(std::string_view password) {
    return hash_argon2id(password);
}

bool verify_password(std::string_view password,
                     std::string_view encoded_hash) {
    return verify_argon2id(password, encoded_hash);
}

std::string hash_pin(std::string_view pin) {
    return hash_argon2id(pin);
}

bool verify_pin(std::string_view pin,
                std::string_view encoded_hash) {
    return verify_argon2id(pin, encoded_hash);
}

}  // namespace asmox::security
