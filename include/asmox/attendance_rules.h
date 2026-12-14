#pragma once

namespace asmox::attendance {

enum class Decision {
    allowed,
    session_already_open,
    no_open_session
};

// Pure domain rules. The API/database layer remains responsible for authorization,
// locking, timestamps, transactions, and persistence.
[[nodiscard]] Decision validate_clock_in(bool has_open_session) noexcept;
[[nodiscard]] Decision validate_clock_out(bool has_open_session) noexcept;

}  // namespace asmox::attendance
