-- Short-lived, single-use challenges for the shared QR scanner flow.
-- Apply after 001_initial_schema.sql. Do not edit after it has been applied.

BEGIN;

CREATE TABLE attendance_scan_challenges (
    id                      uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id           uuid NOT NULL,
    employee_id             uuid NOT NULL,
    credential_id           uuid NOT NULL,
    scanner_membership_id   uuid NOT NULL,
    challenge_token_hash    char(64) NOT NULL
                            CHECK (challenge_token_hash ~ '^[0-9a-f]{64}$'),
    scanner_session_hash    char(64) NOT NULL
                            CHECK (scanner_session_hash ~ '^[0-9a-f]{64}$'),
    intended_action         text NOT NULL
                            CHECK (intended_action IN ('clock_in', 'clock_out')),
    issued_at               timestamptz NOT NULL DEFAULT now(),
    expires_at              timestamptz NOT NULL,
    consumed_at             timestamptz,
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, credential_id, employee_id)
        REFERENCES employee_credentials(restaurant_id, id, employee_id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, scanner_membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, challenge_token_hash),
    CHECK (expires_at > issued_at),
    CHECK (expires_at <= issued_at + interval '2 minutes'),
    CHECK (consumed_at IS NULL OR consumed_at >= issued_at)
);

CREATE INDEX attendance_scan_challenges_expiry_idx
    ON attendance_scan_challenges(expires_at)
    WHERE consumed_at IS NULL;

CREATE INDEX attendance_scan_challenges_employee_idx
    ON attendance_scan_challenges(restaurant_id, employee_id, issued_at DESC);

COMMIT;
