-- Employee position-profile decision and immutable history smoke test.
BEGIN;
DO $test$
DECLARE
    v_restaurant uuid;
    v_employee_user uuid;
    v_employee_membership uuid;
    v_manager_user uuid;
    v_manager_membership uuid;
    v_employee uuid;
    v_profile uuid;
    v_retry_profile uuid;
    v_history_count integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Position Approval History Test') RETURNING id INTO v_restaurant;
    INSERT INTO users(email, display_name) VALUES ('profile-history-employee@example.test', 'Profile Employee') RETURNING id INTO v_employee_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role) VALUES (v_restaurant, v_employee_user, 'employee') RETURNING id INTO v_employee_membership;
    INSERT INTO users(email, display_name) VALUES ('profile-history-manager@example.test', 'Profile Manager') RETURNING id INTO v_manager_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role) VALUES (v_restaurant, v_manager_user, 'manager') RETURNING id INTO v_manager_membership;
    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
    VALUES (v_restaurant, v_employee_membership, 'APH-001', 'Profile Employee') RETURNING id INTO v_employee;

    INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant, v_employee, 'runner') RETURNING id INTO v_profile;

    SELECT count(*) INTO v_history_count FROM employee_position_profile_history WHERE profile_id = v_profile;
    IF v_history_count <> 1 THEN RAISE EXCEPTION 'Profile submission history missing'; END IF;

    UPDATE employee_position_profiles
       SET status = 'active', approved_by = v_manager_membership,
           approved_at = clock_timestamp()
     WHERE id = v_profile;

    SELECT count(*) INTO v_history_count FROM employee_position_profile_history WHERE profile_id = v_profile;
    IF v_history_count <> 2 OR NOT EXISTS (
        SELECT 1 FROM employee_position_profile_history WHERE profile_id = v_profile AND action = 'approved'
    ) THEN RAISE EXCEPTION 'Manager approval history missing'; END IF;

    BEGIN
        UPDATE employee_position_profiles SET status = 'rejected',
            rejection_reason = 'Second decision', approved_by = v_manager_membership,
            approved_at = clock_timestamp() WHERE id = v_profile;
        RAISE EXCEPTION 'A second profile decision was accepted';
    EXCEPTION WHEN check_violation THEN NULL;
    END;

    BEGIN
        UPDATE employee_position_profile_history SET action = 'rejected' WHERE profile_id = v_profile;
        RAISE EXCEPTION 'Profile history was mutable';
    EXCEPTION WHEN raise_exception THEN
        IF SQLERRM <> 'Employee position-profile history is append-only' THEN RAISE; END IF;
    END;

    -- A rejected application may be submitted again; old profile/history remains.
    INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant, v_employee, 'waiter') RETURNING id INTO v_retry_profile;
    UPDATE employee_position_profiles
       SET status = 'rejected', approved_by = v_manager_membership,
           approved_at = clock_timestamp(), rejection_reason = 'Please correct details'
     WHERE id = v_retry_profile;

    INSERT INTO employee_position_profiles(restaurant_id, employee_id, position_code)
    VALUES (v_restaurant, v_employee, 'waiter') RETURNING id INTO v_profile;
    IF NOT EXISTS (
        SELECT 1 FROM employee_position_profiles
         WHERE id = v_profile AND status = 'pending'
    ) THEN RAISE EXCEPTION 'Rejected job role could not be resubmitted'; END IF;
END;
$test$;
ROLLBACK;
