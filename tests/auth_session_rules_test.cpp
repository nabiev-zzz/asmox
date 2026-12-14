#include "asmox/auth_session_rules.h"

#include <cstdlib>
#include <iostream>

namespace {

void expect(asmox::auth::SessionState actual,
            asmox::auth::SessionState expected,
            const char *message) {
    if (actual != expected) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

asmox::auth::SessionFacts valid_session() {
    asmox::auth::SessionFacts facts;
    facts.found = true;
    facts.user_active = true;
    facts.membership_required = true;
    facts.membership_active = true;
    facts.restaurant_active = true;
    facts.has_restaurant = true;
    facts.expired = false;
    return facts;
}

}  // namespace

int main() {
    using asmox::auth::SessionState;
    auto facts = valid_session();
    expect(asmox::auth::evaluate_session(facts), SessionState::active,
           "valid session is active");

    facts.revoked = true;
    expect(asmox::auth::evaluate_session(facts), SessionState::revoked,
           "revoked session is rejected");

    facts = valid_session();
    facts.expired = true;
    expect(asmox::auth::evaluate_session(facts), SessionState::expired,
           "expired session is rejected");

    facts = valid_session();
    facts.user_active = false;
    expect(asmox::auth::evaluate_session(facts), SessionState::user_inactive,
           "inactive user is rejected");

    facts = valid_session();
    facts.membership_active = false;
    expect(asmox::auth::evaluate_session(facts), SessionState::membership_inactive,
           "inactive membership is rejected");

    facts = valid_session();
    facts.restaurant_active = false;
    expect(asmox::auth::evaluate_session(facts), SessionState::restaurant_inactive,
           "inactive restaurant is rejected");

    facts = valid_session();
    facts.has_restaurant = false;
    expect(asmox::auth::evaluate_session(facts), SessionState::restaurant_not_selected,
           "required restaurant selection is enforced");

    facts.membership_required = false;
    expect(asmox::auth::evaluate_session(facts), SessionState::active,
           "unselected session may be active before restaurant selection");

    facts = valid_session();
    facts.found = false;
    expect(asmox::auth::evaluate_session(facts), SessionState::not_found,
           "unknown session is rejected");

    std::cout << "Authentication session rules tests passed\n";
    return 0;
}
