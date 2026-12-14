#include "asmox/credential_security.h"

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

int failures = 0;

void expect(bool condition, std::string_view name) {
    if (!condition) {
        std::cerr << "FAIL: " << name << '\n';
        ++failures;
    } else {
        std::cout << "PASS: " << name << '\n';
    }
}

bool is_lower_hex_64(std::string_view value) {
    if (value.size() != 64) {
        return false;
    }
    for (const char ch : value) {
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) {
            return false;
        }
    }
    return true;
}

}  // namespace

int main() {
    const auto first = asmox::security::generate_qr_token();
    const auto second = asmox::security::generate_qr_token();

    expect(is_lower_hex_64(first), "QR token is 256-bit lowercase hex");
    expect(first != second, "QR token generator returns distinct values");
    expect(asmox::security::sha256_hex("abc") ==
               "ba7816bf8f01cfea414140de5dae2223"
               "b00361a396177a9cb410ff61f20015ad",
           "SHA-256 matches the standard abc test vector");
    expect(is_lower_hex_64(asmox::security::sha256_hex(first)),
           "QR token digest is 64 lowercase hex characters");
    expect(asmox::security::sha256_hex(first) != first,
           "persisted digest differs from the raw QR token");

    const auto pin_hash = asmox::security::hash_pin("483921");
    expect(pin_hash.starts_with("$argon2id$"),
           "PIN is stored as an Argon2id encoded hash");
    expect(asmox::security::verify_pin("483921", pin_hash),
           "correct PIN verifies");
    expect(!asmox::security::verify_pin("483920", pin_hash),
           "incorrect PIN is rejected");
    expect(!asmox::security::verify_pin("", pin_hash),
           "empty PIN is rejected");
    expect(asmox::security::hash_pin("483921") != pin_hash,
           "same PIN receives a fresh salt and a different hash");

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }

    std::cout << "All credential security tests passed\n";
    return EXIT_SUCCESS;
}
