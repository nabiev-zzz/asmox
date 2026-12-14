-- Attendance correction request authorization and immutable history.
BEGIN;
DO $test$
DECLARE
    v_restaurant uuid;
    v_manager_user uuid;
    v_manager uuid;
    v_employee_user uuid;
    v_employee_membership uuid;
    v_other_user uuid;
    v_other_membership uuid;
    v_employee uuid;
    v_other_employee uuid;
    v_session uuid;
    v_adjustment uuid;
    v_count integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Attendance Adjustment Test') RETURNING id INTO v_restaurant;
    INSERT INTO users(email, display_name) VALUES ('adjustment-manager@example.test','Adjustment Manager') RETURNING id INTO v_manager_user;
    INSERT INTO restaurant_memberships(restaurant_id,user_id,role) VALUES (v_restaurant,v_manager_user,'manager') RETURNING id INTO v_manager;
    INSERT INTO users(email, display_name) VALUES ('adjustment-employee@example.test','Adjustment Employee') RETURNING id INTO v_employee_user;
    INSERT INTO restaurant_memberships(restaurant_id,user_id,role) VALUES (v_restaurant,v_employee_user,'employee') RETURNING id INTO v_employee_membership;
    INSERT INTO employees(restaurant_id,membership_id,employee_code,full_name) VALUES (v_restaurant,v_employee_membership,'ADJ-001','Adjustment Employee') RETURNING id INTO v_employee;
    INSERT INTO users(email, display_name) VALUES ('adjustment-other@example.test','Other Employee') RETURNING id INTO v_other_user;
    INSERT INTO restaurant_memberships(restaurant_id,user_id,role) VALUES (v_restaurant,v_other_user,'employee') RETURNING id INTO v_other_membership;
    INSERT INTO employees(restaurant_id,membership_id,employee_code,full_name) VALUES (v_restaurant,v_other_membership,'ADJ-002','Other Employee') RETURNING id INTO v_other_employee;
    INSERT INTO attendance_sessions(restaurant_id,employee_id,clock_in_at,clock_out_at,status,clock_in_method,clock_out_method)
    VALUES (v_restaurant,v_employee,clock_timestamp()-interval '8 hours',clock_timestamp()-interval '1 hour','pending_approval','qr','qr')
    RETURNING id INTO v_session;

    INSERT INTO attendance_adjustments(restaurant_id,session_id,requested_by,proposed_clock_in,proposed_clock_out,reason)
    VALUES (v_restaurant,v_session,v_employee_membership,clock_timestamp()-interval '8 hours 15 minutes',NULL,'Forgot to scan at arrival')
    RETURNING id INTO v_adjustment;

    SELECT count(*) INTO v_count FROM attendance_adjustment_history
     WHERE restaurant_id=v_restaurant AND adjustment_id=v_adjustment AND action='requested';
    IF v_count <> 1 THEN RAISE EXCEPTION 'Correction request history was not recorded'; END IF;

    BEGIN
        INSERT INTO attendance_adjustments(restaurant_id,session_id,requested_by,proposed_clock_in,reason)
        VALUES (v_restaurant,v_session,v_other_membership,clock_timestamp(),'Wrong employee request');
        RAISE EXCEPTION 'Employee created a correction for another employee';
    EXCEPTION WHEN insufficient_privilege THEN
        IF SQLERRM <> 'EMPLOYEE_CAN_ONLY_REQUEST_OWN_CORRECTION' THEN RAISE; END IF;
    END;

    PERFORM * FROM decide_attendance_adjustment(
        v_restaurant, v_manager, v_adjustment, 'approved', 'Verified against shift records'
    );

    IF (SELECT clock_in_at FROM attendance_sessions WHERE id=v_session)
       IS DISTINCT FROM (SELECT proposed_clock_in FROM attendance_adjustments WHERE id=v_adjustment) THEN
        RAISE EXCEPTION 'Approved correction was not applied to the attendance session';
    END IF;

    SELECT count(*) INTO v_count FROM attendance_adjustment_history
     WHERE restaurant_id=v_restaurant AND adjustment_id=v_adjustment;
    IF v_count <> 2 THEN RAISE EXCEPTION 'Decision history was not appended'; END IF;

    BEGIN
        UPDATE attendance_adjustments SET reason='Tampered reason' WHERE id=v_adjustment;
        RAISE EXCEPTION 'Original correction request was mutable';
    EXCEPTION WHEN check_violation THEN
        IF SQLERRM <> 'INVALID_ATTENDANCE_ADJUSTMENT_TRANSITION' THEN RAISE; END IF;
    END;
END;
$test$;
ROLLBACK;
