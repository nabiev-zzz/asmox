-- Verify manager-controlled employee day-off/active status and role-limited allocations.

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
    v_other_user_id uuid;
    v_other_membership_id uuid;
    v_other_employee_id uuid;
    v_other_profile_id uuid;
    v_area_id uuid;
    v_roster_id uuid;
    v_status_id uuid;
    v_history_count integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Daily Off Status Test')
    RETURNING id INTO v_restaurant_id;

    INSERT INTO users(email, display_name)
    VALUES ('off-manager@example.test', 'Off Manager')
    RETURNING id INTO v_manager_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_manager_user_id, 'manager')
    RETURNING id INTO v_manager_membership_id;

    INSERT INTO users(email, display_name)
    VALUES ('off-runner@example.test', 'Off Runner')
    RETURNING id INTO v_employee_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_employee_user_id, 'employee')
    RETURNING id INTO v_employee_membership_id;

    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
    VALUES (v_restaurant_id, v_employee_membership_id, 'OFF-001', 'Off Runner')
    RETURNING id INTO v_employee_id;

    INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant_id, v_employee_id, 'runner') RETURNING id INTO v_profile_id;
    UPDATE employee_position_profiles SET status = 'active', approved_by = v_manager_membership_id,
        approved_at = clock_timestamp() WHERE id = v_profile_id;

    INSERT INTO users(email, display_name)
    VALUES ('off-kitchen@example.test', 'Kitchen Employee')
    RETURNING id INTO v_other_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_other_user_id, 'employee')
    RETURNING id INTO v_other_membership_id;

    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
    VALUES (v_restaurant_id, v_other_membership_id, 'OFF-002', 'Kitchen Employee')
    RETURNING id INTO v_other_employee_id;

    INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant_id, v_other_employee_id, 'grill') RETURNING id INTO v_other_profile_id;
    UPDATE employee_position_profiles SET status = 'active', approved_by = v_manager_membership_id,
        approved_at = clock_timestamp() WHERE id = v_other_profile_id;

    INSERT INTO restaurant_work_areas(
        restaurant_id, code, display_name, created_by, updated_by
    ) VALUES (
        v_restaurant_id, 'mangal', 'Mangal',
        v_manager_membership_id, v_manager_membership_id
    ) RETURNING id INTO v_area_id;

    INSERT INTO daily_rosters(restaurant_id, work_date, created_by, updated_by)
    VALUES (v_restaurant_id, DATE '2026-12-17',
            v_manager_membership_id, v_manager_membership_id)
    RETURNING id INTO v_roster_id;

    -- Manager marks a runner off for this date.
    INSERT INTO daily_employee_statuses(
        restaurant_id, roster_id, employee_id, status, changed_by
    ) VALUES (
        v_restaurant_id, v_roster_id, v_employee_id, 'off', v_manager_membership_id
    ) RETURNING id INTO v_status_id;

    SELECT count(*) INTO v_history_count
      FROM daily_employee_status_history
     WHERE status_record_id = v_status_id AND action = 'set';
    IF v_history_count <> 1 THEN
        RAISE EXCEPTION 'Initial off status was not historized';
    END IF;

    -- An off employee cannot be allocated to a work area.
    BEGIN
        INSERT INTO daily_position_assignments(
            restaurant_id, roster_id, employee_id, position_profile_id,
            position_code, work_area_id, assigned_by
        ) VALUES (
            v_restaurant_id, v_roster_id, v_employee_id, v_profile_id,
            'runner', v_area_id, v_manager_membership_id
        );
        RAISE EXCEPTION 'Off employee unexpectedly received a daily assignment';
    EXCEPTION WHEN check_violation THEN
        NULL;
    END;

    -- When the employee returns, manager changes the day status back to active.
    UPDATE daily_employee_statuses
       SET status = 'active',
           changed_by = v_manager_membership_id,
           updated_at = clock_timestamp()
     WHERE id = v_status_id;

    SELECT count(*) INTO v_history_count
      FROM daily_employee_status_history
     WHERE status_record_id = v_status_id;
    IF v_history_count <> 2 THEN
        RAISE EXCEPTION 'Return-to-active status change was not historized';
    END IF;

    -- The runner can now be allocated by the manager.
    INSERT INTO daily_position_assignments(
        restaurant_id, roster_id, employee_id, position_profile_id,
        position_code, work_area_id, assigned_by
    ) VALUES (
        v_restaurant_id, v_roster_id, v_employee_id, v_profile_id,
        'runner', v_area_id, v_manager_membership_id
    );

    -- Other professional roles are not controlled by the manager's station roster.
    BEGIN
        INSERT INTO daily_position_assignments(
            restaurant_id, roster_id, employee_id, position_profile_id,
            position_code, work_area_id, assigned_by
        ) VALUES (
            v_restaurant_id, v_roster_id, v_other_employee_id, v_other_profile_id,
            'grill', v_area_id, v_manager_membership_id
        );
        RAISE EXCEPTION 'Non-runner/waiter role unexpectedly received manager assignment';
    EXCEPTION WHEN check_violation THEN
        NULL;
    END;

    -- Status records cannot be deleted; changes must preserve history.
    BEGIN
        DELETE FROM daily_employee_statuses WHERE id = v_status_id;
        RAISE EXCEPTION 'Daily employee status record was deleted';
    EXCEPTION WHEN raise_exception THEN
        IF SQLERRM = 'Daily employee status record was deleted' THEN
            RAISE;
        END IF;
    WHEN OTHERS THEN
        IF SQLERRM = 'Daily employee status record was deleted' THEN
            RAISE;
        END IF;
    END;

    -- Employees cannot change their own day status.
    BEGIN
        UPDATE daily_employee_statuses
           SET status = 'off', changed_by = v_employee_membership_id
         WHERE id = v_status_id;
        RAISE EXCEPTION 'Employee was able to change own day status';
    EXCEPTION WHEN check_violation THEN
        NULL;
    END;
END;
$test$;

ROLLBACK;
