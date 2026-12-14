-- PostgreSQL integration test for the atomic scanner workflow.
-- Run after migrations 001, 002, and 003.
-- In production, the API must verify the employee PIN with Argon2id before
-- calling confirm_attendance_scan; this SQL test exercises the DB transaction.

DO $test$
DECLARE
    r_id uuid;
    u_id uuid;
    guard_id uuid;
    manager_user_id uuid;
    manager_id uuid;
    e_id uuid;
    qr_id uuid;
    issued record;
    completed record;
    open_count integer;
    event_count integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('ASMOX atomic scan test')
        RETURNING id INTO r_id;
    INSERT INTO users(display_name, phone)
        VALUES ('Atomic Scan Guard', '+998900000088')
        RETURNING id INTO u_id;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
        VALUES (r_id, u_id, 'guard') RETURNING id INTO guard_id;
    INSERT INTO users(display_name, phone)
        VALUES ('Atomic Scan Manager', '+998900000089')
        RETURNING id INTO manager_user_id;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
        VALUES (r_id, manager_user_id, 'manager') RETURNING id INTO manager_id;
    BEGIN
        PERFORM * FROM issue_attendance_scan_challenge(
            r_id, manager_id, repeat('f', 64), repeat('a', 64), repeat('9', 64)
        );
        RAISE EXCEPTION 'TEST FAILED: manager was allowed to scan employee QR';
    EXCEPTION WHEN insufficient_privilege THEN
        NULL;
    END;
    INSERT INTO employees(restaurant_id, employee_code, full_name)
        VALUES (r_id, 'AT-001', 'Atomic Scan Employee') RETURNING id INTO e_id;
    INSERT INTO employee_credentials(
        restaurant_id, employee_id, credential_type, secret_hash
    ) VALUES (r_id, e_id, 'qr_token', repeat('f', 64))
      RETURNING id INTO qr_id;

    SELECT * INTO issued
      FROM issue_attendance_scan_challenge(
        r_id, guard_id, repeat('f', 64), repeat('b', 64), repeat('c', 64)
      );

    IF issued.intended_action <> 'clock_in' THEN
        RAISE EXCEPTION 'TEST FAILED: first scan should request clock_in';
    END IF;

    SELECT * INTO completed
      FROM confirm_attendance_scan(r_id, repeat('c', 64), repeat('b', 64));

    IF completed.completed_action <> 'clock_in' THEN
        RAISE EXCEPTION 'TEST FAILED: clock_in was not completed';
    END IF;

    SELECT count(*) INTO open_count
      FROM attendance_sessions
     WHERE restaurant_id = r_id AND employee_id = e_id
       AND clock_out_at IS NULL;
    IF open_count <> 1 THEN
        RAISE EXCEPTION 'TEST FAILED: expected exactly one open session';
    END IF;

    -- The same challenge must not be reusable.
    BEGIN
        PERFORM * FROM confirm_attendance_scan(
            r_id, repeat('c', 64), repeat('b', 64)
        );
        RAISE EXCEPTION 'TEST FAILED: reused challenge was accepted';
    EXCEPTION WHEN SQLSTATE 'P0001' THEN
        IF SQLERRM <> 'SCAN_CHALLENGE_USED' THEN
            RAISE;
        END IF;
    END;

    -- The next scan for this employee must be clock_out.
    SELECT * INTO issued
      FROM issue_attendance_scan_challenge(
        r_id, guard_id, repeat('f', 64), repeat('b', 64), repeat('d', 64)
      );
    IF issued.intended_action <> 'clock_out' THEN
        RAISE EXCEPTION 'TEST FAILED: second scan should request clock_out';
    END IF;

    SELECT * INTO completed
      FROM confirm_attendance_scan(r_id, repeat('d', 64), repeat('b', 64));

    IF completed.completed_action <> 'clock_out' THEN
        RAISE EXCEPTION 'TEST FAILED: clock_out was not completed';
    END IF;

    SELECT count(*) INTO open_count
      FROM attendance_sessions
     WHERE restaurant_id = r_id AND employee_id = e_id
       AND clock_out_at IS NULL;
    IF open_count <> 0 THEN
        RAISE EXCEPTION 'TEST FAILED: clock-out did not close the session';
    END IF;

    SELECT count(*) INTO event_count
      FROM attendance_events
     WHERE restaurant_id = r_id AND employee_id = e_id;
    IF event_count <> 2 THEN
        RAISE EXCEPTION 'TEST FAILED: expected clock_in and clock_out events';
    END IF;

    RAISE NOTICE 'ASMOX atomic scan workflow tests passed';
END;
$test$;
