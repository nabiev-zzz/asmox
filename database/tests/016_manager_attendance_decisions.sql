-- Manager approval/rejection of completed attendance sessions.
BEGIN;
DO $test$
DECLARE
    v_restaurant uuid;
    v_manager_user uuid;
    v_manager_membership uuid;
    v_guard_user uuid;
    v_guard_membership uuid;
    v_employee_user uuid;
    v_employee_membership uuid;
    v_employee uuid;
    v_approved_session uuid;
    v_rejected_session uuid;
    v_result record;
    v_decision_count integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Attendance Approval Test')
        RETURNING id INTO v_restaurant;

    INSERT INTO users(email, display_name)
    VALUES ('attendance-approval-manager@example.test', 'Attendance Approval Manager')
    RETURNING id INTO v_manager_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant, v_manager_user, 'manager')
    RETURNING id INTO v_manager_membership;

    INSERT INTO users(email, display_name)
    VALUES ('attendance-approval-guard@example.test', 'Attendance Approval Guard')
    RETURNING id INTO v_guard_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant, v_guard_user, 'guard')
    RETURNING id INTO v_guard_membership;

    INSERT INTO users(email, display_name)
    VALUES ('attendance-approval-employee@example.test', 'Attendance Approval Employee')
    RETURNING id INTO v_employee_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant, v_employee_user, 'employee')
    RETURNING id INTO v_employee_membership;
    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
    VALUES (v_restaurant, v_employee_membership, 'AP-001', 'Attendance Approval Employee')
    RETURNING id INTO v_employee;

    INSERT INTO attendance_sessions(
        restaurant_id, employee_id, clock_in_at, clock_out_at,
        status, clock_in_method, clock_out_method
    ) VALUES (
        v_restaurant, v_employee, clock_timestamp() - interval '8 hours',
        clock_timestamp() - interval '1 hour', 'pending_approval', 'qr', 'qr'
    ) RETURNING id INTO v_approved_session;

    SELECT * INTO v_result
      FROM decide_attendance_session(
        v_restaurant, v_manager_membership, v_approved_session, 'approved', NULL
      );
    IF v_result.resulting_status <> 'approved' THEN
        RAISE EXCEPTION 'Manager approval did not update attendance status';
    END IF;
    IF NOT EXISTS (
        SELECT 1 FROM attendance_sessions
         WHERE id = v_approved_session AND status = 'approved'
           AND approved_by = v_manager_membership AND approved_at IS NOT NULL
    ) THEN
        RAISE EXCEPTION 'Approved attendance session metadata is incomplete';
    END IF;

    BEGIN
        PERFORM * FROM decide_attendance_session(
            v_restaurant, v_manager_membership, v_approved_session, 'rejected', 'Duplicate'
        );
        RAISE EXCEPTION 'A decided attendance session was decided twice';
    EXCEPTION WHEN check_violation THEN
        IF SQLERRM <> 'ATTENDANCE_SESSION_NOT_PENDING' THEN RAISE; END IF;
    END;

    INSERT INTO attendance_sessions(
        restaurant_id, employee_id, clock_in_at, clock_out_at,
        status, clock_in_method, clock_out_method
    ) VALUES (
        v_restaurant, v_employee, clock_timestamp() - interval '7 hours',
        clock_timestamp() - interval '30 minutes', 'pending_approval', 'qr', 'qr'
    ) RETURNING id INTO v_rejected_session;

    SELECT * INTO v_result
      FROM decide_attendance_session(
        v_restaurant, v_manager_membership, v_rejected_session, 'rejected', 'Clock-out time disputed'
      );
    IF v_result.resulting_status <> 'rejected' OR NOT EXISTS (
        SELECT 1 FROM attendance_sessions
         WHERE id = v_rejected_session AND status = 'rejected'
           AND approved_by IS NULL AND approved_at IS NULL
    ) THEN
        RAISE EXCEPTION 'Attendance rejection did not persist correctly';
    END IF;

    BEGIN
        PERFORM * FROM decide_attendance_session(
            v_restaurant, v_guard_membership, gen_random_uuid(), 'approved', NULL
        );
        RAISE EXCEPTION 'Guard was allowed to approve attendance';
    EXCEPTION WHEN insufficient_privilege THEN
        IF SQLERRM <> 'MANAGER_ACCESS_REQUIRED' THEN RAISE; END IF;
    END;

    SELECT count(*) INTO v_decision_count
      FROM attendance_session_decisions
     WHERE restaurant_id = v_restaurant;
    IF v_decision_count <> 2 THEN
        RAISE EXCEPTION 'Expected two immutable attendance decisions';
    END IF;

    BEGIN
        UPDATE attendance_session_decisions
           SET note = 'tampered'
         WHERE restaurant_id = v_restaurant;
        RAISE EXCEPTION 'Attendance decision history was mutable';
    EXCEPTION WHEN raise_exception THEN
        IF SQLERRM <> 'Attendance session decisions are append-only' THEN RAISE; END IF;
    END;
END;
$test$;
ROLLBACK;
