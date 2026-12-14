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
    v_reject_session uuid;
    v_reject_adjustment uuid;
    v_original_clock_in timestamptz;
    v_original_clock_out timestamptz;
    v_event_count integer;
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

    -- Duplicate pending requests for one attendance session must be blocked.
    BEGIN
        INSERT INTO attendance_adjustments(restaurant_id,session_id,requested_by,proposed_clock_out,reason)
        VALUES (v_restaurant,v_session,v_employee_membership,clock_timestamp()-interval '30 minutes','Second pending request');
        RAISE EXCEPTION 'A second pending correction was accepted';
    EXCEPTION WHEN unique_violation THEN
        NULL;
    END;

    -- Original scan events are retained independently from any correction.
    INSERT INTO attendance_events(restaurant_id,session_id,employee_id,event_type,occurred_at,method)
    SELECT v_restaurant,v_session,v_employee,'clock_in',clock_in_at,'qr'
      FROM attendance_sessions WHERE id=v_session;
    INSERT INTO attendance_events(restaurant_id,session_id,employee_id,event_type,occurred_at,method)
    SELECT v_restaurant,v_session,v_employee,'clock_out',clock_out_at,'qr'
      FROM attendance_sessions WHERE id=v_session;
    SELECT count(*) INTO v_event_count FROM attendance_events
     WHERE restaurant_id=v_restaurant AND session_id=v_session;
    IF v_event_count <> 2 THEN RAISE EXCEPTION 'Expected both original QR events'; END IF;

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

    -- Employee membership must never be able to approve its own correction.
    BEGIN
        PERFORM * FROM decide_attendance_adjustment(
            v_restaurant, v_employee_membership, v_adjustment, 'approved', NULL
        );
        RAISE EXCEPTION 'An employee approved an attendance correction';
    EXCEPTION WHEN insufficient_privilege THEN
        IF SQLERRM <> 'MANAGER_ACCESS_REQUIRED' THEN RAISE; END IF;
    END;

    -- Approval requires the authorized manager and applies the requested time.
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
        UPDATE attendance_adjustment_history
           SET snapshot = '{}'::jsonb
         WHERE restaurant_id=v_restaurant AND adjustment_id=v_adjustment;
        RAISE EXCEPTION 'Attendance correction history was mutable';
    EXCEPTION WHEN raise_exception THEN
        IF SQLERRM <> 'Attendance adjustment history is append-only' THEN RAISE; END IF;
    END;

    SELECT count(*) INTO v_count FROM attendance_events
     WHERE restaurant_id=v_restaurant AND session_id=v_session;
    IF v_count <> v_event_count THEN
        RAISE EXCEPTION 'Correction modified or removed an original attendance event';
    END IF;

    -- Rejection records the decision but must not change the attendance session.
    INSERT INTO attendance_sessions(restaurant_id,employee_id,clock_in_at,clock_out_at,status,clock_in_method,clock_out_method)
    VALUES (v_restaurant,v_employee,clock_timestamp()-interval '7 hours',clock_timestamp()-interval '45 minutes','pending_approval','qr','qr')
    RETURNING id,clock_in_at,clock_out_at INTO v_reject_session,v_original_clock_in,v_original_clock_out;
    INSERT INTO attendance_adjustments(restaurant_id,session_id,requested_by,proposed_clock_out,reason)
    VALUES (v_restaurant,v_reject_session,v_employee_membership,v_original_clock_out-interval '15 minutes','Clock-out time was recorded incorrectly')
    RETURNING id INTO v_reject_adjustment;

    BEGIN
        PERFORM * FROM decide_attendance_adjustment(
            v_restaurant, v_manager, v_reject_adjustment, 'rejected', 'Evidence does not support the requested time'
        );
    EXCEPTION WHEN OTHERS THEN
        RAISE EXCEPTION 'Manager rejection failed: %', SQLERRM;
    END;

    SELECT count(*) INTO v_count FROM attendance_adjustment_history
     WHERE restaurant_id=v_restaurant AND adjustment_id=v_reject_adjustment
       AND action IN ('requested','rejected');
    IF v_count <> 2 THEN RAISE EXCEPTION 'Rejected correction decision history was not recorded'; END IF;

    IF (SELECT clock_in_at FROM attendance_sessions WHERE id=v_reject_session)
       IS DISTINCT FROM v_original_clock_in
       OR (SELECT clock_out_at FROM attendance_sessions WHERE id=v_reject_session)
       IS DISTINCT FROM v_original_clock_out THEN
        RAISE EXCEPTION 'Rejected correction changed the attendance session';
    END IF;

    BEGIN
        UPDATE attendance_adjustments SET reason='Tampered reason' WHERE id=v_adjustment;
        RAISE EXCEPTION 'Original correction request was mutable';
    EXCEPTION WHEN check_violation THEN
        IF SQLERRM <> 'INVALID_ATTENDANCE_ADJUSTMENT_TRANSITION' THEN RAISE; END IF;
    END;
END;
$test$;
ROLLBACK;
