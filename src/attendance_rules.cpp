#include "asmox/attendance_rules.h"

namespace asmox::attendance {

Decision validate_clock_in(bool has_open_session) noexcept {
    return has_open_session ? Decision::session_already_open : Decision::allowed;
}

Decision validate_clock_out(bool has_open_session) noexcept {
    return has_open_session ? Decision::allowed : Decision::no_open_session;
}

ScanDecision validate_scan_confirmation(
    const ScanConfirmationFacts &facts) noexcept {
    if (!facts.challenge_exists) {
        return ScanDecision::challenge_not_found;
    }
    if (facts.challenge_expired) {
        return ScanDecision::challenge_expired;
    }
    if (facts.challenge_already_used) {
        return ScanDecision::challenge_already_used;
    }
    if (!facts.qr_credential_active || !facts.pin_valid) {
        return ScanDecision::invalid_credential;
    }
    if (!facts.employee_active) {
        return ScanDecision::employee_inactive;
    }
    if (!facts.restaurant_active) {
        return ScanDecision::restaurant_inactive;
    }
    return ScanDecision::allowed;
}

}  // namespace asmox::attendance
