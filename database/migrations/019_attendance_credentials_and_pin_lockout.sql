-- Secure employee QR/PIN credential lifecycle and PIN brute-force throttling.
-- Apply after 018_employee_invitations.sql.
BEGIN;

ALTER TABLE employee_credentials
    ADD COLUMN failed_attempts smallint NOT NULL DEFAULT 0
        CHECK (failed_attempts BETWEEN 0 AND 5),
    ADD COLUMN locked_until timestamptz;

CREATE UNIQUE INDEX employee_credentials_one_active_qr_per_employee_uq
    ON employee_credentials(restaurant_id, employee_id)
    WHERE credential_type = 'qr_token' AND revoked_at IS NULL;

CREATE UNIQUE INDEX employee_credentials_one_active_pin_per_employee_uq
    ON employee_credentials(restaurant_id, employee_id)
    WHERE credential_type = 'pin' AND revoked_at IS NULL;

ALTER TABLE attendance_scan_challenges
    ADD COLUMN pin_attempts smallint NOT NULL DEFAULT 0
        CHECK (pin_attempts BETWEEN 0 AND 5),
    ADD COLUMN locked_at timestamptz;

CREATE FUNCTION issue_employee_qr_credential(
    p_restaurant_id uuid,
    p_actor_membership_id uuid,
    p_employee_id uuid,
    p_secret_hash char(64)
) RETURNS uuid
LANGUAGE plpgsql
AS $function$
DECLARE
    v_credential_id uuid;
BEGIN
    IF p_secret_hash !~ '^[0-9a-f]{64}$' THEN
        RAISE EXCEPTION 'INVALID_QR_SECRET_HASH' USING ERRCODE = '22023';
    END IF;

    PERFORM 1
      FROM restaurant_memberships rm
      JOIN restaurants r ON r.id = rm.restaurant_id
     WHERE rm.restaurant_id = p_restaurant_id
       AND rm.id = p_actor_membership_id
       AND rm.is_active = true
       AND rm.role IN ('owner', 'manager')
       AND r.is_active = true;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'MANAGER_ACCESS_REQUIRED' USING ERRCODE = '42501';
    END IF;

    PERFORM 1 FROM employees e
     WHERE e.restaurant_id = p_restaurant_id
       AND e.id = p_employee_id
       AND e.employment_status = 'active'
     FOR UPDATE;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'EMPLOYEE_NOT_FOUND' USING ERRCODE = 'P0002';
    END IF;

    UPDATE employee_credentials
       SET revoked_at = clock_timestamp()
     WHERE restaurant_id = p_restaurant_id
       AND employee_id = p_employee_id
       AND credential_type = 'qr_token'
       AND revoked_at IS NULL;

    INSERT INTO employee_credentials(
        restaurant_id, employee_id, credential_type, secret_hash
    ) VALUES (
        p_restaurant_id, p_employee_id, 'qr_token', p_secret_hash
    ) RETURNING id INTO v_credential_id;

    INSERT INTO audit_logs(
        restaurant_id, actor_membership_id, action, entity_type, entity_id, details
    ) VALUES (
        p_restaurant_id, p_actor_membership_id, 'employee_qr_issued',
        'employee_credential', v_credential_id,
        jsonb_build_object('employee_id', p_employee_id, 'credential_type', 'qr_token')
    );
    RETURN v_credential_id;
END;
$function$;

CREATE FUNCTION set_employee_attendance_pin(
    p_restaurant_id uuid,
    p_employee_membership_id uuid,
    p_secret_hash text
) RETURNS uuid
LANGUAGE plpgsql
AS $function$
DECLARE
    v_employee_id uuid;
    v_credential_id uuid;
BEGIN
    IF p_secret_hash IS NULL OR length(p_secret_hash) < 30 THEN
        RAISE EXCEPTION 'INVALID_PIN_HASH' USING ERRCODE = '22023';
    END IF;

    SELECT e.id INTO v_employee_id
      FROM restaurant_memberships rm
      JOIN restaurants r ON r.id = rm.restaurant_id
      JOIN employees e ON e.restaurant_id = rm.restaurant_id
                       AND e.membership_id = rm.id
     WHERE rm.restaurant_id = p_restaurant_id
       AND rm.id = p_employee_membership_id
       AND rm.role = 'employee'
       AND rm.is_active = true
       AND r.is_active = true
       AND e.employment_status = 'active'
     FOR UPDATE OF e;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'EMPLOYEE_ACCESS_REQUIRED' USING ERRCODE = '42501';
    END IF;

    UPDATE employee_credentials
       SET revoked_at = clock_timestamp()
     WHERE restaurant_id = p_restaurant_id
       AND employee_id = v_employee_id
       AND credential_type = 'pin'
       AND revoked_at IS NULL;

    INSERT INTO employee_credentials(
        restaurant_id, employee_id, credential_type, secret_hash,
        failed_attempts, locked_until
    ) VALUES (
        p_restaurant_id, v_employee_id, 'pin', p_secret_hash, 0, NULL
    ) RETURNING id INTO v_credential_id;

    INSERT INTO audit_logs(
        restaurant_id, actor_membership_id, action, entity_type, entity_id, details
    ) VALUES (
        p_restaurant_id, p_employee_membership_id, 'employee_attendance_pin_set',
        'employee_credential', v_credential_id,
        jsonb_build_object('employee_id', v_employee_id, 'credential_type', 'pin')
    );
    RETURN v_credential_id;
END;
$function$;

CREATE FUNCTION record_employee_pin_failure(
    p_restaurant_id uuid,
    p_employee_id uuid
) RETURNS TABLE(attempts smallint, locked_until timestamptz)
LANGUAGE plpgsql
AS $function$
BEGIN
    RETURN QUERY
    UPDATE employee_credentials ec
       SET failed_attempts = CASE
             WHEN ec.locked_until IS NOT NULL AND ec.locked_until <= clock_timestamp()
               THEN 1
             ELSE LEAST(ec.failed_attempts + 1, 5)
           END,
           locked_until = CASE
             WHEN (CASE
                 WHEN ec.locked_until IS NOT NULL AND ec.locked_until <= clock_timestamp()
                   THEN 1
                 ELSE LEAST(ec.failed_attempts + 1, 5)
             END) >= 5
               THEN clock_timestamp() + interval '15 minutes'
             ELSE NULL
           END
     WHERE ec.restaurant_id = p_restaurant_id
       AND ec.employee_id = p_employee_id
       AND ec.credential_type = 'pin'
       AND ec.revoked_at IS NULL
    RETURNING ec.failed_attempts, ec.locked_until;
END;
$function$;

CREATE FUNCTION reset_employee_pin_failures(
    p_restaurant_id uuid,
    p_employee_id uuid
) RETURNS void
LANGUAGE plpgsql
AS $function$
BEGIN
    UPDATE employee_credentials
       SET failed_attempts = 0, locked_until = NULL
     WHERE restaurant_id = p_restaurant_id
       AND employee_id = p_employee_id
       AND credential_type = 'pin'
       AND revoked_at IS NULL;
END;
$function$;

CREATE FUNCTION record_scan_challenge_pin_failure(
    p_restaurant_id uuid,
    p_challenge_token_hash char(64),
    p_scanner_session_hash char(64)
) RETURNS smallint
LANGUAGE plpgsql
AS $function$
DECLARE
    v_attempts smallint;
BEGIN
    UPDATE attendance_scan_challenges
       SET pin_attempts = LEAST(pin_attempts + 1, 5),
           locked_at = CASE WHEN pin_attempts + 1 >= 5
                            THEN clock_timestamp() ELSE locked_at END,
           consumed_at = CASE WHEN pin_attempts + 1 >= 5
                              THEN clock_timestamp() ELSE consumed_at END
     WHERE restaurant_id = p_restaurant_id
       AND challenge_token_hash = p_challenge_token_hash
       AND scanner_session_hash = p_scanner_session_hash
       AND consumed_at IS NULL
       AND expires_at > clock_timestamp()
    RETURNING pin_attempts INTO v_attempts;
    RETURN v_attempts;
END;
$function$;

REVOKE ALL ON FUNCTION issue_employee_qr_credential(uuid, uuid, uuid, char) FROM PUBLIC;
REVOKE ALL ON FUNCTION set_employee_attendance_pin(uuid, uuid, text) FROM PUBLIC;
REVOKE ALL ON FUNCTION record_employee_pin_failure(uuid, uuid) FROM PUBLIC;
REVOKE ALL ON FUNCTION reset_employee_pin_failures(uuid, uuid) FROM PUBLIC;
REVOKE ALL ON FUNCTION record_scan_challenge_pin_failure(uuid, char, char) FROM PUBLIC;

GRANT EXECUTE ON FUNCTION issue_attendance_scan_challenge(uuid, uuid, char, char, char) TO asmox_app;
GRANT EXECUTE ON FUNCTION confirm_attendance_scan(uuid, char, char) TO asmox_app;
GRANT EXECUTE ON FUNCTION issue_employee_qr_credential(uuid, uuid, uuid, char) TO asmox_app;
GRANT EXECUTE ON FUNCTION set_employee_attendance_pin(uuid, uuid, text) TO asmox_app;
GRANT EXECUTE ON FUNCTION record_employee_pin_failure(uuid, uuid) TO asmox_app;
GRANT EXECUTE ON FUNCTION reset_employee_pin_failures(uuid, uuid) TO asmox_app;
GRANT EXECUTE ON FUNCTION record_scan_challenge_pin_failure(uuid, char, char) TO asmox_app;

COMMIT;
