-- Verify the atomic manager operation creates/updates a day status and preserves history.

BEGIN;

DO $test$
DECLARE
    v_restaurant_id uuid;
    v_manager_user_id uuid;
    v_manager_membership_id uuid;
    v_employee_user_id uuid;
    v_employee_membership_id uuid;
    v_employee_id uuid;
    v_status_id uuid;
    v_count integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Atomic Daily Status Test')
    RETURNING id INTO v_restaurant_id;

    INSERT INTO users(email, display_name)
    VALUES ('atomic-status-manager@example.test', 'Manager')
    RETURNING id INTO v_manager_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_manager_user_id, 'manager')
    RETURNING id INTO v_manager_membership_id;

    INSERT INTO users(email, display_name)
    VALUES ('atomic-status-employee@example.test', 'Employee')
    RETURNING id INTO v_employee_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_employee_user_id, 'employee')
    RETURNING id INTO v_employee_membership_id;

    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
    VALUES (v_restaurant_id, v_employee_membership_id, 'AT-001', 'Employee')
    RETURNING id INTO v_employee_id;

    v_status_id := set_employee_daily_status(
        v_restaurant_id, DATE '2026-12-18', v_employee_id,
        'off', v_manager_membership_id, 'Dam olish kuni'
    );

    SELECT count(*) INTO v_count
      FROM daily_employee_status_history
     WHERE status_record_id = v_status_id AND action = 'set';
    IF v_count <> 1 THEN
        RAISE EXCEPTION 'Initial OFF status history missing';
    END IF;

    PERFORM set_employee_daily_status(
        v_restaurant_id, DATE '2026-12-18', v_employee_id,
        'active', v_manager_membership_id, 'Ishga qaytdi'
    );

    SELECT count(*) INTO v_count
      FROM daily_employee_status_history
     WHERE status_record_id = v_status_id;
    IF v_count <> 2 THEN
        RAISE EXCEPTION 'ACTIVE return status history missing';
    END IF;

    IF NOT EXISTS (
        SELECT 1 FROM daily_employee_statuses
         WHERE id = v_status_id AND status = 'active'
    ) THEN
        RAISE EXCEPTION 'Employee day status was not updated to active';
    END IF;

    -- An employee cannot act as the manager, even for their own status.
    BEGIN
        PERFORM set_employee_daily_status(
            v_restaurant_id, DATE '2026-12-19', v_employee_id,
            'off', v_employee_membership_id, NULL
        );
        RAISE EXCEPTION 'Employee unexpectedly changed own day status';
    EXCEPTION WHEN check_violation THEN
        NULL;
    END;
END;
$test$;

ROLLBACK;
