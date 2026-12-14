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
    v_second_employee uuid;
    v_second_invitation uuid;
    v_accepted_user uuid;
    v_token_hash text := repeat('a', 64);
    v_second_token_hash text := repeat('d', 64);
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

    -- Exercise the same atomic account-activation transaction used by the HTTP route.
    INSERT INTO employees(restaurant_id, employee_code, full_name, phone)
    VALUES (v_restaurant, 'INV-002', 'Second Employee', '+998907654321')
    RETURNING id INTO v_second_employee;
    INSERT INTO employee_invitations(
        restaurant_id, employee_id, invited_by, phone, token_hash, expires_at
    ) VALUES (
        v_restaurant, v_second_employee, v_owner_membership, '+998907654321',
        v_second_token_hash, clock_timestamp() + interval '7 days'
    ) RETURNING id INTO v_second_invitation;

    WITH invitation AS MATERIALIZED (
        SELECT i.id, i.restaurant_id, i.employee_id, i.phone, e.full_name
        FROM employee_invitations i
        JOIN employees e ON e.restaurant_id = i.restaurant_id AND e.id = i.employee_id
        JOIN restaurants r ON r.id = i.restaurant_id
        WHERE i.token_hash = v_second_token_hash AND i.accepted_at IS NULL
          AND i.revoked_at IS NULL AND i.expires_at > clock_timestamp()
          AND e.membership_id IS NULL AND e.employment_status = 'active'
          AND r.is_active = true
        FOR UPDATE OF i, e
    ), created_user AS (
        INSERT INTO users(phone, password_hash, display_name)
        SELECT i.phone, 'test-argon2id-hash', i.full_name FROM invitation i
        RETURNING id, phone, display_name
    ), created_membership AS (
        INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
        SELECT i.restaurant_id, u.id, 'employee'
        FROM invitation i CROSS JOIN created_user u
        RETURNING id, restaurant_id, user_id
    ), linked_employee AS (
        UPDATE employees e SET membership_id = m.id, updated_at = clock_timestamp()
        FROM invitation i CROSS JOIN created_membership m
        WHERE e.restaurant_id = i.restaurant_id AND e.id = i.employee_id
        RETURNING e.id AS employee_id, e.restaurant_id, e.membership_id, m.user_id
    ), accepted_invitation AS (
        UPDATE employee_invitations i SET accepted_at = clock_timestamp()
        FROM linked_employee e
        WHERE i.restaurant_id = e.restaurant_id AND i.employee_id = e.employee_id
          AND i.accepted_at IS NULL AND i.revoked_at IS NULL
        RETURNING i.id AS invitation_id, i.restaurant_id, i.employee_id
    ), created_session AS (
        INSERT INTO auth_sessions(user_id, restaurant_id, membership_id, token_hash, expires_at)
        SELECT e.user_id, e.restaurant_id, e.membership_id, repeat('e', 64),
               now() + interval '1 day'
        FROM linked_employee e
        JOIN accepted_invitation i
          ON i.restaurant_id = e.restaurant_id AND i.employee_id = e.employee_id
        RETURNING user_id
    )
    SELECT user_id INTO v_accepted_user FROM created_session;

    IF v_accepted_user IS NULL
       OR NOT EXISTS (SELECT 1 FROM employees WHERE id = v_second_employee AND membership_id IS NOT NULL)
       OR NOT EXISTS (SELECT 1 FROM employee_invitations WHERE id = v_second_invitation AND accepted_at IS NOT NULL)
       OR NOT EXISTS (SELECT 1 FROM restaurant_memberships WHERE user_id = v_accepted_user AND role = 'employee') THEN
        RAISE EXCEPTION 'Atomic employee invitation acceptance did not create user, membership and session';
    END IF;

    IF EXISTS (SELECT 1 FROM job_positions WHERE code IN ('bar','pass','steak','grill','salad') AND is_active) THEN
        RAISE EXCEPTION 'Work areas were incorrectly left active as job positions';
    END IF;
    IF NOT EXISTS (SELECT 1 FROM job_positions WHERE code IN ('runner','waiter') AND is_active) THEN
        RAISE EXCEPTION 'Runner and waiter must remain selectable job roles';
    END IF;
END;
$test$;
ROLLBACK;
