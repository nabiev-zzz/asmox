-- Employee job-position profile schema smoke test.

BEGIN;

DO $test$
DECLARE
    v_restaurant_id uuid;
    v_user_id uuid;
    v_membership_id uuid;
    v_manager_user_id uuid;
    v_manager_membership_id uuid;
    v_employee_id uuid;
    v_runner_profile_id uuid;
    v_waiter_profile_id uuid;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Position Profile Test')
    RETURNING id INTO v_restaurant_id;

    INSERT INTO users(email, display_name)
    VALUES ('position-profile@example.test', 'Position Profile Test')
    RETURNING id INTO v_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_user_id, 'employee')
    RETURNING id INTO v_membership_id;

    INSERT INTO users(email, display_name)
    VALUES ('position-manager@example.test', 'Position Manager')
    RETURNING id INTO v_manager_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_manager_user_id, 'manager')
    RETURNING id INTO v_manager_membership_id;

    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
    VALUES (v_restaurant_id, v_membership_id, 'POS-001', 'Test Employee')
    RETURNING id INTO v_employee_id;

    -- A position selected during registration is pending manager approval.
    INSERT INTO employee_position_profiles(
        restaurant_id, employee_id, position_code, profile_data
    ) VALUES (
        v_restaurant_id, v_employee_id, 'runner', '{"station":"dining"}'::jsonb
    ) RETURNING id INTO v_runner_profile_id;

    IF NOT EXISTS (
        SELECT 1 FROM employee_position_profiles
        WHERE id = v_runner_profile_id AND status = 'pending'
    ) THEN
        RAISE EXCEPTION 'Self-selected position must remain pending';
    END IF;

    -- The same employee may hold another position with its own independent profile.
    INSERT INTO employee_position_profiles(
        restaurant_id, employee_id, position_code, profile_data
    ) VALUES (
        v_restaurant_id, v_employee_id, 'waiter', '{"section":"A"}'::jsonb
    ) RETURNING id INTO v_waiter_profile_id;

    IF v_runner_profile_id = v_waiter_profile_id OR
       (SELECT count(*) FROM employee_position_profiles
        WHERE restaurant_id = v_restaurant_id AND employee_id = v_employee_id) <> 2 THEN
        RAISE EXCEPTION 'Each job position must have a separate profile';
    END IF;

    -- Duplicate profiles for the same employee and position are forbidden.
    BEGIN
        INSERT INTO employee_position_profiles(
            restaurant_id, employee_id, position_code
        ) VALUES (v_restaurant_id, v_employee_id, 'runner');
        RAISE EXCEPTION 'Duplicate employee position profile was accepted';
    EXCEPTION WHEN unique_violation THEN
        NULL;
    END;

    -- An employee cannot approve their own position.
    BEGIN
        UPDATE employee_position_profiles
        SET status = 'active', approved_by = v_membership_id,
            approved_at = clock_timestamp()
        WHERE id = v_runner_profile_id;
        RAISE EXCEPTION 'Employee was able to approve their own position';
    EXCEPTION WHEN check_violation THEN
        NULL;
    END;

    -- Only an active manager/owner membership can approve a position.
    UPDATE employee_position_profiles
    SET status = 'active', approved_by = v_manager_membership_id,
        approved_at = clock_timestamp()
    WHERE id = v_runner_profile_id;

    IF NOT EXISTS (
        SELECT 1 FROM employee_position_profiles
        WHERE id = v_runner_profile_id AND status = 'active'
          AND approved_by = v_manager_membership_id AND approved_at IS NOT NULL
    ) THEN
        RAISE EXCEPTION 'Position profile approval failed';
    END IF;
END;
$test$;

ROLLBACK;
