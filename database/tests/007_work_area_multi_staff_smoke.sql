-- Verify that several employees can work in the same station on one day.

BEGIN;

DO $test$
DECLARE
    v_restaurant_id uuid;
    v_manager_user_id uuid;
    v_manager_membership_id uuid;
    v_area_id uuid;
    v_roster_id uuid;
    v_employee_user_id uuid;
    v_employee_membership_id uuid;
    v_employee_id uuid;
    v_profile_id uuid;
    v_assignment_count integer;
    i integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Shared Work Area Test')
    RETURNING id INTO v_restaurant_id;

    INSERT INTO users(email, display_name)
    VALUES ('shared-area-manager@example.test', 'Shared Area Manager')
    RETURNING id INTO v_manager_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_manager_user_id, 'manager')
    RETURNING id INTO v_manager_membership_id;

    INSERT INTO restaurant_work_areas(
        restaurant_id, code, display_name, created_by, updated_by
    ) VALUES (
        v_restaurant_id, 'grill', 'Mangal', v_manager_membership_id, v_manager_membership_id
    ) RETURNING id INTO v_area_id;

    INSERT INTO daily_rosters(
        restaurant_id, work_date, created_by, updated_by
    ) VALUES (
        v_restaurant_id, DATE '2026-12-16',
        v_manager_membership_id, v_manager_membership_id
    ) RETURNING id INTO v_roster_id;

    -- Four different employees can be assigned to one and the same station.
    FOR i IN 1..4 LOOP
        INSERT INTO users(email, display_name)
        VALUES ('grill-worker-' || i || '@example.test', 'Grill Worker ' || i)
        RETURNING id INTO v_employee_user_id;

        INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
        VALUES (v_restaurant_id, v_employee_user_id, 'employee')
        RETURNING id INTO v_employee_membership_id;

        INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
        VALUES (
            v_restaurant_id, v_employee_membership_id,
            'GRILL-' || i, 'Grill Worker ' || i
        ) RETURNING id INTO v_employee_id;

        INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant_id, v_employee_id, 'runner') RETURNING id INTO v_profile_id;
    UPDATE employee_position_profiles SET status = 'active', approved_by = v_manager_membership_id,
        approved_at = clock_timestamp() WHERE id = v_profile_id;

        INSERT INTO daily_position_assignments(
            restaurant_id, roster_id, employee_id, position_profile_id,
            position_code, work_area_id, assigned_by
        ) VALUES (
            v_restaurant_id, v_roster_id, v_employee_id, v_profile_id,
            'runner', v_area_id, v_manager_membership_id
        );
    END LOOP;

    SELECT count(*) INTO v_assignment_count
      FROM daily_position_assignments
     WHERE roster_id = v_roster_id AND work_area_id = v_area_id;

    IF v_assignment_count <> 4 THEN
        RAISE EXCEPTION 'Expected four employees in one station; got %', v_assignment_count;
    END IF;

    -- Work stations are not offered as employee job roles.
    IF EXISTS (
        SELECT 1 FROM job_positions
         WHERE code IN ('bar', 'pass', 'steak', 'grill', 'salad')
           AND is_active
    ) THEN
        RAISE EXCEPTION 'A work station is still active as a job role';
    END IF;
END;
$test$;

ROLLBACK;
