-- Authentication sessions use opaque random bearer tokens.
-- Only SHA-256 digests are persisted; raw tokens are returned once at login.
-- Session rows are mutable only for last_seen_at, membership selection and revocation.

BEGIN;

CREATE TABLE auth_sessions (
    id                      uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    user_id                 uuid NOT NULL REFERENCES users(id) ON DELETE RESTRICT,
    restaurant_id           uuid,
    membership_id           uuid,
    token_hash              char(64) NOT NULL UNIQUE
                            CHECK (token_hash ~ '^[0-9a-f]{64}$'),
    created_at              timestamptz NOT NULL DEFAULT now(),
    last_seen_at            timestamptz NOT NULL DEFAULT now(),
    expires_at              timestamptz NOT NULL,
    revoked_at              timestamptz,
    ip_address              inet,
    user_agent              text,
    FOREIGN KEY (restaurant_id, membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK ((restaurant_id IS NULL AND membership_id IS NULL)
        OR (restaurant_id IS NOT NULL AND membership_id IS NOT NULL)),
    CHECK (expires_at > created_at),
    CHECK (revoked_at IS NULL OR revoked_at >= created_at)
);

CREATE INDEX auth_sessions_user_active_idx
    ON auth_sessions(user_id, expires_at DESC)
    WHERE revoked_at IS NULL;
CREATE INDEX auth_sessions_membership_active_idx
    ON auth_sessions(restaurant_id, membership_id, expires_at DESC)
    WHERE revoked_at IS NULL AND membership_id IS NOT NULL;

COMMIT;
