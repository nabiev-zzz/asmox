-- Verify atomic roster save, multi-staff work areas, OFF protection and rollback.
BEGIN;
DO $test$
DECLARE
    v_restaurant uuid;
    v_manager_user uuid;
    v_manager_membership uuid;
    v_employee_user uuid;
    v_employee_membership uuid;
    v_employee uuid;
    v_profile uuid;
    v_employee2_user uuid;
    v_employee2_membership uuid;
    v_employee2 uuid;
    v_profile2 uuid;
    v_area uuid;
    v_roster uuid;
    v_count integer;
    v_history integer;
    v_status_id uuid;
    v_payload jsonb;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Atomic Roster Save Test') RETURNING id INTO v_restaurant;
    INSERT INTO users(email, display_name) VALUES ('atomic-roster-manager@example.test', 'Manager') RETURNING id INTO v_manager_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role) VALUES (v_restaurant, v_manager_user, 'manager') RETURNING id INTO v_manager_membership;

    INSERT INTO users(email, display_name) VALUES ('atomic-roster-emp1@example.test', 'Runner One') RETURNING id INTO v_employee_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role) VALUES (v_restaurant, v_employee_user, 'employee') RETURNING id INTO v_employee_membership;
    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name) VALUES (v_restaurant, v_employee_membership, 'AR-001', 'Runner One') RETURNING id INTO v_employee;
    INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant, v_employee, 'runner') RETURNING id INTO v_profile;
    UPDATE employee_position_profiles SET status = 'active', approved_by = v_manager_membership, approved_at = clock_timestamp() WHERE id = v_profile;

    INSERT INTO users(email, display_name) VALUES ('atomic-roster-emp2@example.test', 'Waiter Two') RETURNING id INTO v_employee2_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role) VALUES (v_restaurant, v_employee2_user, 'employee') RETURNING id INTO v_employee2_membership;
    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name) VALUES (v_restaurant, v_employee2_membership, 'AR-002', 'Waiter Two') RETURNING id INTO v_employee2;
    INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant, v_employee2, 'waiter') RETURNING id INTO v_profile2;
    UPDATE employee_position_profiles SET status = 'active', approved_by = v_manager_membership, approved_at = clock_timestamp() WHERE id = v_profile2;

    INSERT INTO restaurant_work_areas(restaurant_id, code, display_name, created_by, updated_by)
    VALUES (v_restaurant, 'mangal', 'Mangal', v_manager_membership, v_manager_membership) RETURNING id INTO v_area;

    v_payload := jsonb_build_array(
        jsonb_build_object('employee_id', v_employee, 'position_profile_id', v_profile, 'position_code', 'runner', 'work_area_id', v_area),
        jsonb_build_object('employee_id', v_employee2, 'position_profile_id', v_profile2, 'position_code', 'waiter', 'work_area_id', v_area, 'note', 'Birga ishlaydi')
    );
    SELECT roster_id, assignments_count INTO v_roster, v_count
      FROM save_daily_roster_assignments(v_restaurant, DATE '2026-12-19', v_manager_membership, v_payload);
    IF v_count <> 2 THEN RAISE EXCEPTION 'Expected two assignments, got %', v_count; END IF;
    IF (SELECT count(*) FROM daily_position_assignments WHERE roster_id = v_roster AND work_area_id = v_area) <> 2 THEN
        RAISE EXCEPTION 'Multiple employees were not assigned to the same area';
    END IF;

    SELECT count(*) INTO v_history FROM daily_assignment_history WHERE roster_id = v_roster;
    IF v_history <> 2 THEN RAISE EXCEPTION 'Expected two assignment history records'; END IF;

    -- A failed replacement must roll back the prior assignments and history.
    BEGIN
        PERFORM * FROM save_daily_roster_assignments(v_restaurant, DATE '2026-12-19', v_manager_membership,
            jsonb_build_array(jsonb_build_object('employee_id', v_employee, 'position_profile_id', v_profile,
                'position_code', 'grill', 'work_area_id', v_area)));
        RAISE EXCEPTION 'Invalid role unexpectedly accepted';
    EXCEPTION WHEN check_violation THEN NULL;
    END;
    IF (SELECT count(*) FROM daily_position_assignments WHERE roster_id = v_roster) <> 2 THEN
        RAISE EXCEPTION 'Failed replacement did not roll back assignments';
    END IF;

    v_status_id := set_employee_daily_status(v_restaurant, DATE '2026-12-19', v_employee, 'off', v_manager_membership, NULL);
    BEGIN
        PERFORM * FROM save_daily_roster_assignments(v_restaurant, DATE '2026-12-19', v_manager_membership, v_payload);
        RAISE EXCEPTION 'OFF employee unexpectedly received an assignment';
    EXCEPTION WHEN check_violation THEN NULL;
    END;
    IF (SELECT count(*) FROM daily_position_assignments WHERE roster_id = v_roster) <> 1
       OR NOT EXISTS (SELECT 1 FROM daily_position_assignments WHERE roster_id = v_roster AND employee_id = v_employee2) THEN
        RAISE EXCEPTION 'OFF status must remove only the OFF employee assignment';
    END IF;

    -- Employees cannot invoke the function as the actor.
    BEGIN
        PERFORM * FROM save_daily_roster_assignments(v_restaurant, DATE '2026-12-20', v_employee_membership, '[]'::jsonb);
        RAISE EXCEPTION 'Employee unexpectedly saved a roster';
    EXCEPTION WHEN check_violation THEN NULL;
    END;
END;
$test$;
ROLLBACK;
