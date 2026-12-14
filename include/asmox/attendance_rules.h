#pragma once

namespace asmox::attendance {

enum class Decision {
    allowed,
    session_already_open,
    no_open_session
};

enum class ScanDecision {
    allowed,
    challenge_not_found,
    challenge_expired,
    challenge_already_used,
    invalid_credential,
    employee_inactive,
    restaurant_inactive
};

struct ScanConfirmationFacts {
    bool challenge_exists{false};
    bool challenge_expired{false};
    bool challenge_already_used{false};
    bool qr_credential_active{false};
    bool pin_valid{false};
    bool employee_active{false};
    bool restaurant_active{false};
};

// Pure domain rules. The API/database layer remains responsible for authorization,
// locking, timestamps, transactions, rate limits, and persistence.
[[nodiscard]] Decision validate_clock_in(bool has_open_session) noexcept;
[[nodiscard]] Decision validate_clock_out(bool has_open_session) noexcept;
[[nodiscard]] ScanDecision validate_scan_confirmation(
    const ScanConfirmationFacts &facts) noexcept;

}  // namespace asmox::attendance
