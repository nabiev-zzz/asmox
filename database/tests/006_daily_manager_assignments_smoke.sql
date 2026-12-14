-- Manager-controlled daily position allocation smoke test.

BEGIN;

DO $test$
DECLARE
    v_restaurant_id uuid;
    v_manager_user_id uuid;
    v_manager_membership_id uuid;
    v_employee_user_id uuid;
    v_employee_membership_id uuid;
    v_employee_id uuid;
    v_profile_id uuid;
    v_employee2_user_id uuid;
    v_employee2_membership_id uuid;
    v_employee2_id uuid;
    v_profile2_id uuid;
    v_area_id uuid;
    v_roster_id uuid;
    v_assignment_id uuid;
    v_history_count integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Daily Roster Test')
    RETURNING id INTO v_restaurant_id;

    INSERT INTO users(email, display_name)
    VALUES ('daily-manager@example.test', 'Daily Manager')
    RETURNING id INTO v_manager_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_manager_user_id, 'manager')
    RETURNING id INTO v_manager_membership_id;

    INSERT INTO users(email, display_name)
    VALUES ('daily-employee@example.test', 'Daily Employee')
    RETURNING id INTO v_employee_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_employee_user_id, 'employee')
    RETURNING id INTO v_employee_membership_id;

    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
    VALUES (v_restaurant_id, v_employee_membership_id, 'DAY-001', 'Daily Employee')
    RETURNING id INTO v_employee_id;

    INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant_id, v_employee_id, 'waiter') RETURNING id INTO v_profile_id;
    UPDATE employee_position_profiles SET status = 'active', approved_by = v_manager_membership_id,
        approved_at = clock_timestamp() WHERE id = v_profile_id;

    INSERT INTO users(email, display_name)
    VALUES ('daily-employee2@example.test', 'Daily Employee Two')
    RETURNING id INTO v_employee2_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_employee2_user_id, 'employee')
    RETURNING id INTO v_employee2_membership_id;

    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
    VALUES (v_restaurant_id, v_employee2_membership_id, 'DAY-002', 'Daily Employee Two')
    RETURNING id INTO v_employee2_id;

    INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant_id, v_employee2_id, 'waiter') RETURNING id INTO v_profile2_id;
    UPDATE employee_position_profiles SET status = 'active', approved_by = v_manager_membership_id,
        approved_at = clock_timestamp() WHERE id = v_profile2_id;

    INSERT INTO restaurant_work_areas(
        restaurant_id, code, display_name, created_by, updated_by
    ) VALUES (
        v_restaurant_id, 'hall-1', '1-zal', v_manager_membership_id, v_manager_membership_id
    ) RETURNING id INTO v_area_id;

    INSERT INTO daily_rosters(
        restaurant_id, work_date, created_by, updated_by
    ) VALUES (
        v_restaurant_id, DATE '2026-12-15',
        v_manager_membership_id, v_manager_membership_id
    ) RETURNING id INTO v_roster_id;

    INSERT INTO daily_position_assignments(
        restaurant_id, roster_id, employee_id, position_profile_id,
        position_code, work_area_id, assigned_by
    ) VALUES (
        v_restaurant_id, v_roster_id, v_employee_id, v_profile_id,
        'waiter', v_area_id, v_manager_membership_id
    ) RETURNING id INTO v_assignment_id;

    SELECT count(*) INTO v_history_count
      FROM daily_assignment_history
     WHERE assignment_id = v_assignment_id AND action = 'assigned';
    IF v_history_count <> 1 THEN
        RAISE EXCEPTION 'Assignment history was not recorded';
    END IF;

    -- Two employees may share the same work area on the same date.
    INSERT INTO daily_position_assignments(
        restaurant_id, roster_id, employee_id, position_profile_id,
        position_code, work_area_id, assigned_by
    ) VALUES (
        v_restaurant_id, v_roster_id, v_employee2_id, v_profile2_id,
        'waiter', v_area_id, v_manager_membership_id
    );

    IF (SELECT count(*) FROM daily_position_assignments
        WHERE roster_id = v_roster_id AND work_area_id = v_area_id) <> 2 THEN
        RAISE EXCEPTION 'Multiple employees must be allowed in one work area';
    END IF;

    -- An employee cannot assign themselves a daily position.
    BEGIN
        UPDATE daily_position_assignments
           SET assigned_by = v_employee_membership_id
         WHERE id = v_assignment_id;
        RAISE EXCEPTION 'Employee was able to modify a daily assignment';
    EXCEPTION WHEN check_violation THEN
        NULL;
    END;

    -- Manager can publish the roster.
    UPDATE daily_rosters
       SET status = 'published',
           published_by = v_manager_membership_id,
           published_at = clock_timestamp(),
           updated_by = v_manager_membership_id,
           updated_at = clock_timestamp()
     WHERE id = v_roster_id;

    -- Manager can still adjust a published roster; change is historized.
    UPDATE daily_position_assignments
       SET assignment_note = 'Manager updated daily assignment',
           assigned_by = v_manager_membership_id,
           updated_at = clock_timestamp()
     WHERE id = v_assignment_id;

    SELECT count(*) INTO v_history_count
      FROM daily_assignment_history
     WHERE assignment_id = v_assignment_id;
    IF v_history_count <> 2 THEN
        RAISE EXCEPTION 'Assignment update history was not recorded';
    END IF;

    -- Closed rosters cannot be edited.
    UPDATE daily_rosters SET status = 'closed',
        updated_by = v_manager_membership_id
     WHERE id = v_roster_id;

    BEGIN
        UPDATE daily_position_assignments
           SET assignment_note = 'Should fail after roster close',
               assigned_by = v_manager_membership_id
         WHERE id = v_assignment_id;
        RAISE EXCEPTION 'Closed roster assignment was modified';
    EXCEPTION WHEN check_violation THEN
        NULL;
    END;
END;
$test$;

ROLLBACK;
