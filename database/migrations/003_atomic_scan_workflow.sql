-- Atomic shared-scanner attendance operations.
-- Apply after 001_initial_schema.sql and 002_scan_challenges.sql.
-- PIN verification (Argon2id) must be completed by the trusted API before
-- calling confirm_attendance_scan. The database role is private to the API.

BEGIN;

CREATE FUNCTION issue_attendance_scan_challenge(
    p_restaurant_id uuid,
    p_scanner_membership_id uuid,
    p_qr_token_hash char(64),
    p_scanner_session_hash char(64),
    p_challenge_token_hash char(64)
)
RETURNS TABLE (
    challenge_id uuid,
    intended_action text,
    expires_at timestamptz
)
LANGUAGE plpgsql
AS $function$
DECLARE
    v_employee_id uuid;
    v_credential_id uuid;
    v_action text;
    v_issued_at timestamptz := clock_timestamp();
BEGIN
    IF p_qr_token_hash !~ '^[0-9a-f]{64}$'
       OR p_scanner_session_hash !~ '^[0-9a-f]{64}$'
       OR p_challenge_token_hash !~ '^[0-9a-f]{64}$' THEN
        RAISE EXCEPTION USING ERRCODE = '22023',
            MESSAGE = 'INVALID_SCAN_INPUT';
    END IF;

    -- Only an active owner, manager, or guard in this restaurant may scan.
    PERFORM 1
      FROM restaurant_memberships rm
      JOIN restaurants r ON r.id = rm.restaurant_id
     WHERE rm.restaurant_id = p_restaurant_id
       AND rm.id = p_scanner_membership_id
       AND rm.is_active = true
       AND rm.role IN ('owner', 'manager', 'guard')
       AND r.is_active = true;

    IF NOT FOUND THEN
        RAISE EXCEPTION USING ERRCODE = '42501',
            MESSAGE = 'SCANNER_NOT_AUTHORIZED';
    END IF;

    SELECT ec.employee_id, ec.id
      INTO v_employee_id, v_credential_id
      FROM employee_credentials ec
      JOIN employees e
        ON e.restaurant_id = ec.restaurant_id
       AND e.id = ec.employee_id
      JOIN restaurants r ON r.id = ec.restaurant_id
     WHERE ec.restaurant_id = p_restaurant_id
       AND ec.credential_type = 'qr_token'
       AND ec.secret_hash = p_qr_token_hash
       AND ec.revoked_at IS NULL
       AND (ec.expires_at IS NULL OR ec.expires_at > v_issued_at)
       AND e.employment_status = 'active'
       AND r.is_active = true;

    IF NOT FOUND THEN
        RAISE EXCEPTION USING ERRCODE = 'P0002',
            MESSAGE = 'INVALID_CREDENTIAL';
    END IF;

    IF EXISTS (
        SELECT 1 FROM attendance_sessions s
         WHERE s.restaurant_id = p_restaurant_id
           AND s.employee_id = v_employee_id
           AND s.clock_out_at IS NULL
    ) THEN
        v_action := 'clock_out';
    ELSE
        v_action := 'clock_in';
    END IF;

    RETURN QUERY
    INSERT INTO attendance_scan_challenges (
        restaurant_id, employee_id, credential_id,
        scanner_membership_id, challenge_token_hash,
        scanner_session_hash, intended_action, issued_at, expires_at
    )
    VALUES (
        p_restaurant_id, v_employee_id, v_credential_id,
        p_scanner_membership_id, p_challenge_token_hash,
        p_scanner_session_hash, v_action, v_issued_at,
        v_issued_at + interval '90 seconds'
    )
    RETURNING id, attendance_scan_challenges.intended_action,
              attendance_scan_challenges.expires_at;
END;
$function$;

CREATE FUNCTION confirm_attendance_scan(
    p_restaurant_id uuid,
    p_challenge_token_hash char(64),
    p_scanner_session_hash char(64)
)
RETURNS TABLE (
    attendance_session_id uuid,
    completed_action text,
    recorded_at timestamptz
)
LANGUAGE plpgsql
AS $function$
DECLARE
    v_challenge attendance_scan_challenges%ROWTYPE;
    v_now timestamptz := clock_timestamp();
    v_session_id uuid;
BEGIN
    IF p_challenge_token_hash !~ '^[0-9a-f]{64}$'
       OR p_scanner_session_hash !~ '^[0-9a-f]{64}$' THEN
        RAISE EXCEPTION USING ERRCODE = '22023',
            MESSAGE = 'INVALID_SCAN_INPUT';
    END IF;

    -- Row lock serializes concurrent confirmations for the same challenge.
    SELECT c.*
      INTO v_challenge
      FROM attendance_scan_challenges c
     WHERE c.restaurant_id = p_restaurant_id
       AND c.challenge_token_hash = p_challenge_token_hash
       AND c.scanner_session_hash = p_scanner_session_hash
     FOR UPDATE;

    IF NOT FOUND THEN
        RAISE EXCEPTION USING ERRCODE = 'P0002',
            MESSAGE = 'SCAN_CHALLENGE_INVALID';
    END IF;

    IF v_challenge.consumed_at IS NOT NULL THEN
        RAISE EXCEPTION USING ERRCODE = 'P0001',
            MESSAGE = 'SCAN_CHALLENGE_USED';
    END IF;

    IF v_challenge.expires_at <= v_now THEN
        RAISE EXCEPTION USING ERRCODE = 'P0001',
            MESSAGE = 'SCAN_CHALLENGE_EXPIRED';
    END IF;

    -- Re-check every mutable authorization/credential fact at confirmation.
    PERFORM 1
      FROM restaurant_memberships rm
      JOIN restaurants r ON r.id = rm.restaurant_id
      JOIN employees e ON e.restaurant_id = rm.restaurant_id
                       AND e.id = v_challenge.employee_id
      JOIN employee_credentials ec
        ON ec.restaurant_id = rm.restaurant_id
       AND ec.id = v_challenge.credential_id
       AND ec.employee_id = v_challenge.employee_id
     WHERE rm.restaurant_id = p_restaurant_id
       AND rm.id = v_challenge.scanner_membership_id
       AND rm.is_active = true
       AND rm.role IN ('owner', 'manager', 'guard')
       AND r.is_active = true
       AND e.employment_status = 'active'
       AND ec.credential_type = 'qr_token'
       AND ec.revoked_at IS NULL
       AND (ec.expires_at IS NULL OR ec.expires_at > v_now);

    IF NOT FOUND THEN
        RAISE EXCEPTION USING ERRCODE = 'P0002',
            MESSAGE = 'INVALID_CREDENTIAL';
    END IF;

    -- Verify that the employee's state still matches the action shown to them.
    IF v_challenge.intended_action = 'clock_in' THEN
        IF EXISTS (
            SELECT 1 FROM attendance_sessions s
             WHERE s.restaurant_id = p_restaurant_id
               AND s.employee_id = v_challenge.employee_id
               AND s.clock_out_at IS NULL
        ) THEN
            RAISE EXCEPTION USING ERRCODE = 'P0001',
                MESSAGE = 'ATTENDANCE_STATE_CHANGED';
        END IF;

        INSERT INTO attendance_sessions (
            restaurant_id, employee_id, clock_in_at, clock_in_method
        )
        VALUES (
            p_restaurant_id, v_challenge.employee_id, v_now, 'qr'
        )
        RETURNING id INTO v_session_id;

        INSERT INTO attendance_events (
            restaurant_id, session_id, employee_id, event_type,
            occurred_at, recorded_by, method, credential_id
        )
        VALUES (
            p_restaurant_id, v_session_id, v_challenge.employee_id,
            'clock_in', v_now, v_challenge.scanner_membership_id,
            'qr', v_challenge.credential_id
        );
    ELSE
        SELECT s.id
          INTO v_session_id
          FROM attendance_sessions s
         WHERE s.restaurant_id = p_restaurant_id
           AND s.employee_id = v_challenge.employee_id
           AND s.clock_out_at IS NULL
         FOR UPDATE;

        IF NOT FOUND THEN
            RAISE EXCEPTION USING ERRCODE = 'P0001',
                MESSAGE = 'ATTENDANCE_STATE_CHANGED';
        END IF;

        UPDATE attendance_sessions
           SET clock_out_at = v_now,
               clock_out_method = 'qr',
               status = 'pending_approval',
               updated_at = v_now
         WHERE restaurant_id = p_restaurant_id
           AND id = v_session_id;

        INSERT INTO attendance_events (
            restaurant_id, session_id, employee_id, event_type,
            occurred_at, recorded_by, method, credential_id
        )
        VALUES (
            p_restaurant_id, v_session_id, v_challenge.employee_id,
            'clock_out', v_now, v_challenge.scanner_membership_id,
            'qr', v_challenge.credential_id
        );
    END IF;

    UPDATE attendance_scan_challenges
       SET consumed_at = v_now
     WHERE id = v_challenge.id;

    RETURN QUERY SELECT v_session_id, v_challenge.intended_action, v_now;
END;
$function$;

REVOKE ALL ON FUNCTION issue_attendance_scan_challenge(uuid, uuid, char, char, char) FROM PUBLIC;
REVOKE ALL ON FUNCTION confirm_attendance_scan(uuid, char, char) FROM PUBLIC;

COMMIT;
