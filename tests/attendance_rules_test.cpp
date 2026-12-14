#include "asmox/attendance_rules.h"

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

int failures = 0;

template <typename T>
void expect(T actual, T expected, std::string_view name) {
    if (actual != expected) {
        std::cerr << "FAIL: " << name << '\n';
        ++failures;
    } else {
        std::cout << "PASS: " << name << '\n';
    }
}

}  // namespace

int main() {
    using asmox::attendance::Decision;
    using asmox::attendance::ScanConfirmationFacts;
    using asmox::attendance::ScanDecision;

    expect(asmox::attendance::validate_clock_in(false),
           Decision::allowed,
           "clock-in allowed when no session is open");
    expect(asmox::attendance::validate_clock_in(true),
           Decision::session_already_open,
           "duplicate clock-in rejected");
    expect(asmox::attendance::validate_clock_out(true),
           Decision::allowed,
           "clock-out allowed when a session is open");
    expect(asmox::attendance::validate_clock_out(false),
           Decision::no_open_session,
           "clock-out rejected when no session is open");

    const ScanConfirmationFacts valid_scan{
        true, false, false, true, true, true, true};
    expect(asmox::attendance::validate_scan_confirmation(valid_scan),
           ScanDecision::allowed,
           "valid scan challenge and credentials accepted");

    auto facts = valid_scan;
    facts.challenge_exists = false;
    expect(asmox::attendance::validate_scan_confirmation(facts),
           ScanDecision::challenge_not_found,
           "unknown challenge rejected");

    facts = valid_scan;
    facts.challenge_expired = true;
    expect(asmox::attendance::validate_scan_confirmation(facts),
           ScanDecision::challenge_expired,
           "expired challenge rejected");

    facts = valid_scan;
    facts.challenge_already_used = true;
    expect(asmox::attendance::validate_scan_confirmation(facts),
           ScanDecision::challenge_already_used,
           "reused challenge rejected");

    facts = valid_scan;
    facts.qr_credential_active = false;
    expect(asmox::attendance::validate_scan_confirmation(facts),
           ScanDecision::invalid_credential,
           "revoked QR credential rejected");

    facts = valid_scan;
    facts.pin_valid = false;
    expect(asmox::attendance::validate_scan_confirmation(facts),
           ScanDecision::invalid_credential,
           "incorrect PIN rejected");

    facts = valid_scan;
    facts.employee_active = false;
    expect(asmox::attendance::validate_scan_confirmation(facts),
           ScanDecision::employee_inactive,
           "inactive employee rejected");

    facts = valid_scan;
    facts.restaurant_active = false;
    expect(asmox::attendance::validate_scan_confirmation(facts),
           ScanDecision::restaurant_inactive,
           "inactive restaurant rejected");

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }

    std::cout << "All attendance domain tests passed\n";
    return EXIT_SUCCESS;
}
