-- Guard displays a short-lived restaurant QR; employees scan it from their own authenticated account.
BEGIN;

CREATE TABLE guard_attendance_qr_sessions (
    id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id uuid NOT NULL REFERENCES restaurants(id) ON DELETE RESTRICT,
    guard_membership_id uuid NOT NULL,
    token_hash char(64) NOT NULL UNIQUE CHECK (token_hash ~ '^[0-9a-f]{64}$'),
    issued_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    expires_at timestamptz NOT NULL,
    revoked_at timestamptz,
    FOREIGN KEY (restaurant_id, guard_membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, id),
    CHECK (expires_at > issued_at)
);

CREATE UNIQUE INDEX guard_attendance_qr_one_current_per_restaurant
    ON guard_attendance_qr_sessions(restaurant_id)
    WHERE revoked_at IS NULL;

CREATE INDEX guard_attendance_qr_lookup_idx
    ON guard_attendance_qr_sessions(restaurant_id, token_hash, expires_at)
    WHERE revoked_at IS NULL;

CREATE TABLE guard_attendance_qr_scans (
    id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id uuid NOT NULL,
    qr_session_id uuid NOT NULL,
    employee_id uuid NOT NULL,
    attendance_session_id uuid NOT NULL,
    action text NOT NULL CHECK (action IN ('clock_in', 'clock_out')),
    scanned_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    FOREIGN KEY (restaurant_id, qr_session_id)
        REFERENCES guard_attendance_qr_sessions(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, attendance_session_id, employee_id)
        REFERENCES attendance_sessions(restaurant_id, id, employee_id) ON DELETE RESTRICT,
    UNIQUE (qr_session_id, employee_id)
);

CREATE INDEX guard_attendance_qr_scans_employee_time_idx
    ON guard_attendance_qr_scans(restaurant_id, employee_id, scanned_at DESC);

CREATE FUNCTION issue_guard_attendance_qr(
    p_restaurant_id uuid,
    p_guard_membership_id uuid,
    p_token_hash char(64)
) RETURNS TABLE(qr_session_id uuid, expires_at timestamptz)
LANGUAGE plpgsql
AS $function$
DECLARE
    v_now timestamptz := clock_timestamp();
BEGIN
    IF p_token_hash !~ '^[0-9a-f]{64}$' THEN
        RAISE EXCEPTION 'INVALID_QR_TOKEN_HASH' USING ERRCODE = '22023';
    END IF;

    PERFORM 1
      FROM restaurant_memberships rm
      JOIN restaurants r ON r.id = rm.restaurant_id
     WHERE rm.restaurant_id = p_restaurant_id
       AND rm.id = p_guard_membership_id
       AND rm.role = 'guard'
       AND rm.is_active = true
       AND r.is_active = true
     FOR UPDATE OF r;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'GUARD_ACCESS_REQUIRED' USING ERRCODE = '42501';
    END IF;

    UPDATE guard_attendance_qr_sessions
       SET revoked_at = v_now
     WHERE restaurant_id = p_restaurant_id
       AND revoked_at IS NULL;

    RETURN QUERY
    INSERT INTO guard_attendance_qr_sessions(
        restaurant_id, guard_membership_id, token_hash, issued_at, expires_at
    ) VALUES (
        p_restaurant_id, p_guard_membership_id, p_token_hash,
        v_now, v_now + interval '60 seconds'
    )
    RETURNING id, guard_attendance_qr_sessions.expires_at;

    INSERT INTO audit_logs(
        restaurant_id, actor_membership_id, action, entity_type, entity_id, details
    )
    SELECT p_restaurant_id, p_guard_membership_id, 'guard_attendance_qr_issued',
           'guard_attendance_qr_session', q.id,
           jsonb_build_object('expires_at', q.expires_at)
      FROM guard_attendance_qr_sessions q
     WHERE q.restaurant_id = p_restaurant_id
       AND q.token_hash = p_token_hash;
END;
$function$;

CREATE FUNCTION record_employee_guard_qr_scan(
    p_restaurant_id uuid,
    p_employee_membership_id uuid,
    p_token_hash char(64)
) RETURNS TABLE(
    attendance_session_id uuid,
    completed_action text,
    recorded_at timestamptz,
    employee_name text
)
LANGUAGE plpgsql
AS $function$
DECLARE
    v_employee employees%ROWTYPE;
    v_qr guard_attendance_qr_sessions%ROWTYPE;
    v_now timestamptz := clock_timestamp();
    v_session_id uuid;
    v_action text;
    v_timezone text;
BEGIN
    IF p_token_hash !~ '^[0-9a-f]{64}$' THEN
        RAISE EXCEPTION 'INVALID_QR_TOKEN_HASH' USING ERRCODE = '22023';
    END IF;

    SELECT e.* INTO v_employee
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

    SELECT r.timezone INTO v_timezone
      FROM restaurants r
     WHERE r.id = p_restaurant_id AND r.is_active = true;

    SELECT q.* INTO v_qr
      FROM guard_attendance_qr_sessions q
      JOIN restaurant_memberships gm
        ON gm.restaurant_id = q.restaurant_id
       AND gm.id = q.guard_membership_id
       AND gm.role = 'guard'
       AND gm.is_active = true
     WHERE q.restaurant_id = p_restaurant_id
       AND q.token_hash = p_token_hash
       AND q.revoked_at IS NULL
       AND q.expires_at > v_now
     FOR SHARE OF q, gm;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'GUARD_QR_INVALID_OR_EXPIRED' USING ERRCODE = 'P0002';
    END IF;

    IF EXISTS (
        SELECT 1 FROM guard_attendance_qr_scans s
         WHERE s.qr_session_id = v_qr.id
           AND s.employee_id = v_employee.id
    ) THEN
        RAISE EXCEPTION 'QR_ALREADY_USED_BY_EMPLOYEE' USING ERRCODE = '23505';
    END IF;

    IF EXISTS (
        SELECT 1
          FROM daily_rosters dr
          JOIN daily_employee_statuses des
            ON des.restaurant_id = dr.restaurant_id
           AND des.roster_id = dr.id
         WHERE dr.restaurant_id = p_restaurant_id
           AND dr.work_date = (v_now AT TIME ZONE v_timezone)::date
           AND des.employee_id = v_employee.id
           AND des.status = 'off'
    ) AND NOT EXISTS (
        SELECT 1 FROM attendance_sessions s
         WHERE s.restaurant_id = p_restaurant_id
           AND s.employee_id = v_employee.id
           AND s.clock_out_at IS NULL
    ) THEN
        RAISE EXCEPTION 'EMPLOYEE_OFF_TODAY' USING ERRCODE = 'check_violation';
    END IF;

    SELECT s.id INTO v_session_id
      FROM attendance_sessions s
     WHERE s.restaurant_id = p_restaurant_id
       AND s.employee_id = v_employee.id
       AND s.clock_out_at IS NULL
     FOR UPDATE;

    IF NOT FOUND THEN
        v_action := 'clock_in';
        INSERT INTO attendance_sessions(
            restaurant_id, employee_id, clock_in_at, clock_in_method
        ) VALUES (
            p_restaurant_id, v_employee.id, v_now, 'qr'
        ) RETURNING id INTO v_session_id;

        INSERT INTO attendance_events(
            restaurant_id, session_id, employee_id, event_type,
            occurred_at, recorded_by, method, credential_id, metadata
        ) VALUES (
            p_restaurant_id, v_session_id, v_employee.id, 'clock_in',
            v_now, v_qr.guard_membership_id, 'qr', NULL,
            jsonb_build_object('guard_qr_session_id', v_qr.id)
        );
    ELSE
        v_action := 'clock_out';
        UPDATE attendance_sessions
           SET clock_out_at = v_now,
               clock_out_method = 'qr',
               status = 'pending_approval',
               updated_at = v_now
         WHERE restaurant_id = p_restaurant_id
           AND id = v_session_id;

        INSERT INTO attendance_events(
            restaurant_id, session_id, employee_id, event_type,
            occurred_at, recorded_by, method, credential_id, metadata
        ) VALUES (
            p_restaurant_id, v_session_id, v_employee.id, 'clock_out',
            v_now, v_qr.guard_membership_id, 'qr', NULL,
            jsonb_build_object('guard_qr_session_id', v_qr.id)
        );
    END IF;

    INSERT INTO guard_attendance_qr_scans(
        restaurant_id, qr_session_id, employee_id, attendance_session_id,
        action, scanned_at
    ) VALUES (
        p_restaurant_id, v_qr.id, v_employee.id, v_session_id, v_action, v_now
    );

    RETURN QUERY SELECT v_session_id, v_action, v_now, v_employee.full_name;
END;
$function$;

REVOKE ALL ON FUNCTION issue_guard_attendance_qr(uuid, uuid, char) FROM PUBLIC;
REVOKE ALL ON FUNCTION record_employee_guard_qr_scan(uuid, uuid, char) FROM PUBLIC;

DO $grant$
BEGIN
    IF EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'asmox_runtime') THEN
        EXECUTE 'GRANT SELECT, INSERT, UPDATE ON guard_attendance_qr_sessions TO asmox_runtime';
        EXECUTE 'GRANT SELECT, INSERT ON guard_attendance_qr_scans TO asmox_runtime';
        EXECUTE 'GRANT EXECUTE ON FUNCTION issue_guard_attendance_qr(uuid, uuid, char) TO asmox_runtime';
        EXECUTE 'GRANT EXECUTE ON FUNCTION record_employee_guard_qr_scan(uuid, uuid, char) TO asmox_runtime';
    END IF;
END;
$grant$;

COMMIT;
