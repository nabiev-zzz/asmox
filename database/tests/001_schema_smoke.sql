-- PostgreSQL integration smoke test for the initial ASMOX schema.
-- Run after applying 001_initial_schema.sql with psql -v ON_ERROR_STOP=1.

DO $test$
DECLARE
    r1 uuid;
    r2 uuid;
    u1 uuid;
    m1 uuid;
    e1 uuid;
    e2 uuid;
    qr1 uuid;
    s1 uuid;
BEGIN
    INSERT INTO restaurants(name) VALUES ('ASMOX test restaurant A') RETURNING id INTO r1;
    INSERT INTO restaurants(name) VALUES ('ASMOX test restaurant B') RETURNING id INTO r2;

    INSERT INTO users(display_name, phone) VALUES ('Test Owner', '+998900000001') RETURNING id INTO u1;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
        VALUES (r1, u1, 'owner') RETURNING id INTO m1;

    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
        VALUES (r1, m1, 'EMP-001', 'Test Employee') RETURNING id INTO e1;
    INSERT INTO employees(restaurant_id, employee_code, full_name)
        VALUES (r1, 'EMP-002', 'Second Employee') RETURNING id INTO e2;

    INSERT INTO employee_credentials(restaurant_id, employee_id, credential_type, secret_hash)
        VALUES (r1, e1, 'qr_token', repeat('a', 64)) RETURNING id INTO qr1;

    INSERT INTO attendance_sessions(
        restaurant_id, employee_id, clock_in_at, clock_in_method
    ) VALUES (r1, e1, now(), 'qr') RETURNING id INTO s1;

    INSERT INTO attendance_events(
        restaurant_id, session_id, employee_id, event_type, method, credential_id
    ) VALUES (r1, s1, e1, 'clock_in', 'qr', qr1);

    -- A second open session for the same employee must be rejected.
    BEGIN
        INSERT INTO attendance_sessions(
            restaurant_id, employee_id, clock_in_at, clock_in_method
        ) VALUES (r1, e1, now(), 'qr');
        RAISE EXCEPTION 'TEST FAILED: duplicate open session was accepted';
    EXCEPTION WHEN unique_violation THEN
        NULL;
    END;

    -- An event must not be reassigned to another employee's session.
    BEGIN
        INSERT INTO attendance_events(
            restaurant_id, session_id, employee_id, event_type, method
        ) VALUES (r1, s1, e2, 'clock_out', 'manual');
        RAISE EXCEPTION 'TEST FAILED: mismatched employee/session was accepted';
    EXCEPTION WHEN foreign_key_violation THEN
        NULL;
    END;

    -- Attendance history must be append-only.
    BEGIN
        UPDATE attendance_events SET metadata = '{"tampered": true}'::jsonb
        WHERE restaurant_id = r1 AND session_id = s1 AND event_type = 'clock_in';
        RAISE EXCEPTION 'TEST FAILED: attendance event update was accepted';
    EXCEPTION WHEN raise_exception THEN
        IF SQLERRM LIKE 'TEST FAILED:%' THEN
            RAISE;
        END IF;
    END;

    -- Tenant-scoped composite foreign keys must reject a membership from another tenant.
    BEGIN
        INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
            VALUES (r2, m1, 'CROSS-TENANT', 'Should Not Exist');
        RAISE EXCEPTION 'TEST FAILED: cross-tenant membership was accepted';
    EXCEPTION WHEN foreign_key_violation THEN
        NULL;
    END;

    RAISE NOTICE 'ASMOX schema smoke tests passed';
END;
$test$;
