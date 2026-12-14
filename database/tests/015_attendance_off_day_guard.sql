-- OFF employees cannot receive QR scan challenges or clock in directly.
DO $test$
DECLARE
    v_restaurant uuid;
    v_user uuid;
    v_manager uuid;
    v_guard_user uuid;
    v_guard uuid;
    v_employee uuid;
    v_credential uuid;
    v_roster uuid;
    v_challenge_count integer;
    v_session_count integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Attendance OFF Guard Test')
        RETURNING id INTO v_restaurant;
    INSERT INTO users(email, display_name)
        VALUES ('attendance-off-manager@example.test', 'Attendance OFF Manager')
        RETURNING id INTO v_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
        VALUES (v_restaurant, v_user, 'manager') RETURNING id INTO v_manager;
    INSERT INTO users(email, display_name)
        VALUES ('attendance-off-guard@example.test', 'Attendance OFF Guard')
        RETURNING id INTO v_guard_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
        VALUES (v_restaurant, v_guard_user, 'guard') RETURNING id INTO v_guard;
    INSERT INTO employees(restaurant_id, employee_code, full_name)
        VALUES (v_restaurant, 'OFF-001', 'OFF Employee') RETURNING id INTO v_employee;
    INSERT INTO employee_credentials(restaurant_id, employee_id, credential_type, secret_hash)
        VALUES (v_restaurant, v_employee, 'qr_token', repeat('7',64))
        RETURNING id INTO v_credential;

    INSERT INTO daily_rosters(restaurant_id, work_date, created_by, updated_by)
    VALUES (v_restaurant, (clock_timestamp() AT TIME ZONE 'Asia/Tashkent')::date,
            v_manager, v_manager)
    RETURNING id INTO v_roster;
    INSERT INTO daily_employee_statuses(
        restaurant_id, roster_id, employee_id, status, changed_by
    ) VALUES (v_restaurant, v_roster, v_employee, 'off', v_manager);

    BEGIN
        PERFORM * FROM issue_attendance_scan_challenge(
            v_restaurant, v_guard, repeat('7',64), repeat('6',64), repeat('5',64)
        );
        RAISE EXCEPTION 'OFF employee was issued a scan challenge';
    EXCEPTION WHEN check_violation THEN
        IF SQLERRM <> 'EMPLOYEE_OFF_TODAY' THEN RAISE; END IF;
    END;

    BEGIN
        INSERT INTO attendance_sessions(
            restaurant_id, employee_id, clock_in_at, clock_in_method
        ) VALUES (v_restaurant, v_employee, clock_timestamp(), 'qr');
        RAISE EXCEPTION 'OFF employee was allowed to clock in';
    EXCEPTION WHEN check_violation THEN
        IF SQLERRM <> 'EMPLOYEE_OFF_TODAY' THEN RAISE; END IF;
    END;

    SELECT count(*) INTO v_challenge_count
      FROM attendance_scan_challenges
     WHERE restaurant_id = v_restaurant AND employee_id = v_employee;
    SELECT count(*) INTO v_session_count
      FROM attendance_sessions
     WHERE restaurant_id = v_restaurant AND employee_id = v_employee;
    IF v_challenge_count <> 0 OR v_session_count <> 0 THEN
        RAISE EXCEPTION 'OFF employee attendance records were unexpectedly created';
    END IF;
END;
$test$;
