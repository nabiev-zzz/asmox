#include "asmox/attendance_rules.h"

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

int failures = 0;

void expect(asmox::attendance::Decision actual,
            asmox::attendance::Decision expected,
            std::string_view name) {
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

    if (failures != 0) {
        std::cerr << failures << " test(s) failed\n";
        return EXIT_FAILURE;
    }

    std::cout << "All attendance domain tests passed\n";
    return EXIT_SUCCESS;
}
