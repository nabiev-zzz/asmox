#pragma once

namespace asmox::auth {

enum class SessionState {
    active,
    not_found,
    expired,
    revoked,
    user_inactive,
    membership_inactive,
    restaurant_inactive,
    restaurant_not_selected
};

struct SessionFacts {
    bool found{false};
    bool revoked{false};
    bool user_active{false};
    bool membership_required{false};
    bool membership_active{false};
    bool restaurant_active{false};
    bool has_restaurant{false};
    bool expired{true};
};

[[nodiscard]] SessionState evaluate_session(const SessionFacts &facts);

}  // namespace asmox::auth
