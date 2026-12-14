-- Employee invitation authorization, immutability and one-time use smoke test.
BEGIN;
DO $test$
DECLARE
    v_restaurant uuid;
    v_owner_user uuid;
    v_owner_membership uuid;
    v_employee_user uuid;
    v_employee_membership uuid;
    v_employee uuid;
    v_invitation uuid;
    v_token_hash text := repeat('a', 64);
BEGIN
    INSERT INTO restaurants(name) VALUES ('Employee Invitation Test') RETURNING id INTO v_restaurant;
    INSERT INTO users(email, display_name) VALUES ('invite-owner@example.test', 'Invite Owner') RETURNING id INTO v_owner_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant, v_owner_user, 'owner') RETURNING id INTO v_owner_membership;
    INSERT INTO employees(restaurant_id, employee_code, full_name, phone)
    VALUES (v_restaurant, 'INV-001', 'Invited Employee', '+998901234567') RETURNING id INTO v_employee;

    INSERT INTO employee_invitations(
        restaurant_id, employee_id, invited_by, phone, token_hash, expires_at
    ) VALUES (
        v_restaurant, v_employee, v_owner_membership, '+998901234567',
        v_token_hash, clock_timestamp() + interval '7 days'
    ) RETURNING id INTO v_invitation;

    BEGIN
        INSERT INTO employee_invitations(
            restaurant_id, employee_id, invited_by, phone, token_hash, expires_at
        ) VALUES (
            v_restaurant, v_employee, v_owner_membership, '+998901234567',
            repeat('b', 64), clock_timestamp() + interval '7 days'
        );
        RAISE EXCEPTION 'Second open invitation was accepted';
    EXCEPTION WHEN unique_violation THEN NULL;
    END;

    BEGIN
        UPDATE employee_invitations SET token_hash = repeat('c', 64)
         WHERE id = v_invitation;
        RAISE EXCEPTION 'Invitation token hash was mutable';
    EXCEPTION WHEN check_violation THEN NULL;
    END;

    INSERT INTO users(email, display_name) VALUES ('invite-employee@example.test', 'Invite Employee') RETURNING id INTO v_employee_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant, v_employee_user, 'employee') RETURNING id INTO v_employee_membership;
    UPDATE employees SET membership_id = v_employee_membership WHERE id = v_employee;

    UPDATE employee_invitations SET accepted_at = clock_timestamp() WHERE id = v_invitation;

    BEGIN
        UPDATE employee_invitations SET revoked_at = clock_timestamp() WHERE id = v_invitation;
        RAISE EXCEPTION 'Accepted invitation could also be revoked';
    EXCEPTION WHEN check_violation THEN NULL;
    END;

    IF EXISTS (SELECT 1 FROM job_positions WHERE code IN ('bar','pass','steak','grill','salad') AND is_active) THEN
        RAISE EXCEPTION 'Work areas were incorrectly left active as job positions';
    END IF;
    IF NOT EXISTS (SELECT 1 FROM job_positions WHERE code IN ('runner','waiter') AND is_active) THEN
        RAISE EXCEPTION 'Runner and waiter must remain selectable job roles';
    END IF;
END;
$test$;
ROLLBACK;
