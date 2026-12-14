#include "asmox/auth_session_rules.h"

namespace asmox::auth {

SessionState evaluate_session(const SessionFacts &facts) {
    if (!facts.found) {
        return SessionState::not_found;
    }
    if (facts.revoked) {
        return SessionState::revoked;
    }
    if (facts.expired) {
        return SessionState::expired;
    }
    if (!facts.user_active) {
        return SessionState::user_inactive;
    }
    if (!facts.has_restaurant) {
        return facts.membership_required
            ? SessionState::restaurant_not_selected
            : SessionState::active;
    }
    if (!facts.membership_active) {
        return SessionState::membership_inactive;
    }
    if (!facts.restaurant_active) {
        return SessionState::restaurant_inactive;
    }
    return SessionState::active;
}

}  // namespace asmox::auth
