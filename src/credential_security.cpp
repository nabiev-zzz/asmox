#include "asmox/credential_security.h"

#include <array>
#include <iomanip>
#include <sstream>
#include <stdexcept>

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

}  // namespace

std::string generate_qr_token() {
    std::array<unsigned char, 32> random_bytes{};
    if (RAND_bytes(random_bytes.data(),
                   static_cast<int>(random_bytes.size())) != 1) {
        throw std::runtime_error("Cryptographic random generation failed");
    }
    return to_hex(random_bytes.data(), random_bytes.size());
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

}  // namespace asmox::security
