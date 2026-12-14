-- QR/PIN credential lifecycle, single active credentials and PIN lockout.
BEGIN;
DO $test$
DECLARE
    v_restaurant uuid;
    v_owner_user uuid;
    v_owner_membership uuid;
    v_guard_user uuid;
    v_guard_membership uuid;
    v_employee_user uuid;
    v_employee_membership uuid;
    v_employee uuid;
    v_qr_one uuid;
    v_qr_two uuid;
    v_pin_one uuid;
    v_pin_two uuid;
    v_challenge_id uuid;
    v_attempt smallint;
    v_lock timestamptz;
    i integer;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Attendance Credential Test') RETURNING id INTO v_restaurant;
    INSERT INTO users(email, display_name) VALUES ('credential-owner@example.test', 'Credential Owner') RETURNING id INTO v_owner_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant, v_owner_user, 'owner') RETURNING id INTO v_owner_membership;
    INSERT INTO users(email, display_name) VALUES ('credential-guard@example.test', 'Credential Guard') RETURNING id INTO v_guard_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant, v_guard_user, 'guard') RETURNING id INTO v_guard_membership;
    INSERT INTO users(email, display_name) VALUES ('credential-employee@example.test', 'Credential Employee') RETURNING id INTO v_employee_user;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant, v_employee_user, 'employee') RETURNING id INTO v_employee_membership;
    INSERT INTO employees(restaurant_id, membership_id, employee_code, full_name)
    VALUES (v_restaurant, v_employee_membership, 'CR-001', 'Credential Employee') RETURNING id INTO v_employee;

    BEGIN
        PERFORM issue_employee_qr_credential(v_restaurant, v_owner_membership, v_employee, repeat('7',64));
        RAISE EXCEPTION 'Manager/owner must not issue employee QR credentials';
    EXCEPTION WHEN insufficient_privilege THEN
        NULL;
    END;
    v_qr_one := issue_employee_qr_credential(v_restaurant, v_guard_membership, v_employee, repeat('9',64));
    v_qr_two := issue_employee_qr_credential(v_restaurant, v_guard_membership, v_employee, repeat('8',64));
    IF EXISTS (SELECT 1 FROM employee_credentials WHERE id = v_qr_one AND revoked_at IS NULL) THEN
        RAISE EXCEPTION 'Old QR credential was not revoked';
    END IF;
    IF NOT EXISTS (SELECT 1 FROM employee_credentials WHERE id = v_qr_two AND revoked_at IS NULL) THEN
        RAISE EXCEPTION 'New QR credential is not active';
    END IF;

    SELECT challenge_id INTO v_challenge_id
      FROM issue_attendance_scan_challenge(
        v_restaurant, v_guard_membership, repeat('8',64),
        repeat('d',64), repeat('c',64)
      );

    FOR i IN 1..5 LOOP
        PERFORM record_scan_challenge_pin_failure(
            v_restaurant, repeat('c',64), repeat('d',64)
        );
    END LOOP;
    IF NOT EXISTS (
        SELECT 1 FROM attendance_scan_challenges
         WHERE id = v_challenge_id AND pin_attempts = 5
           AND locked_at IS NOT NULL AND consumed_at IS NOT NULL
    ) THEN
        RAISE EXCEPTION 'Scan challenge was not consumed after five invalid PIN attempts';
    END IF;

    v_pin_one := set_employee_attendance_pin(v_restaurant, v_employee_membership, '$argon2id$test-hash-one-long-enough');
    v_pin_two := set_employee_attendance_pin(v_restaurant, v_employee_membership, '$argon2id$test-hash-two-long-enough');
    IF EXISTS (SELECT 1 FROM employee_credentials WHERE id = v_pin_one AND revoked_at IS NULL) THEN
        RAISE EXCEPTION 'Old PIN credential was not revoked';
    END IF;

    FOR i IN 1..5 LOOP
        SELECT * INTO v_attempt, v_lock
          FROM record_employee_pin_failure(v_restaurant, v_employee);
    END LOOP;
    IF v_attempt <> 5 OR v_lock IS NULL OR v_lock <= clock_timestamp() THEN
        RAISE EXCEPTION 'PIN did not lock after five failed attempts';
    END IF;

    IF (SELECT count(*) FROM employee_credentials
         WHERE restaurant_id = v_restaurant AND employee_id = v_employee
           AND credential_type = 'pin' AND revoked_at IS NULL) <> 1 THEN
        RAISE EXCEPTION 'Expected exactly one active PIN';
    END IF;
    IF (SELECT count(*) FROM employee_credentials
         WHERE restaurant_id = v_restaurant AND employee_id = v_employee
           AND credential_type = 'qr_token' AND revoked_at IS NULL) <> 1 THEN
        RAISE EXCEPTION 'Expected exactly one active QR token';
    END IF;

    BEGIN
        PERFORM revoke_employee_qr_credential(v_restaurant, v_owner_membership, v_qr_two);
        RAISE EXCEPTION 'Owner/manager must not revoke employee QR credentials';
    EXCEPTION WHEN insufficient_privilege THEN
        NULL;
    END;
    IF revoke_employee_qr_credential(v_restaurant, v_guard_membership, v_qr_two) <> v_qr_two THEN
        RAISE EXCEPTION 'Guard QR revocation returned the wrong credential';
    END IF;
    IF EXISTS (SELECT 1 FROM employee_credentials WHERE id = v_qr_two AND revoked_at IS NULL) THEN
        RAISE EXCEPTION 'Guard revocation did not deactivate the QR credential';
    END IF;
END;
$test$;
ROLLBACK;
