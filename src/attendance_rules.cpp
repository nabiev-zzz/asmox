#include "asmox/attendance_rules.h"

namespace asmox::attendance {

Decision validate_clock_in(bool has_open_session) noexcept {
    return has_open_session ? Decision::session_already_open : Decision::allowed;
}

Decision validate_clock_out(bool has_open_session) noexcept {
    return has_open_session ? Decision::allowed : Decision::no_open_session;
}

}  // namespace asmox::attendance
