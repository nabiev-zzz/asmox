-- Smoke tests for the short-lived scanner challenge migration.
-- Run after 001_initial_schema.sql and 002_scan_challenges.sql.

DO $test$
DECLARE
    r_id uuid;
    u_id uuid;
    m_id uuid;
    e_id uuid;
    qr_id uuid;
    challenge_id uuid;
BEGIN
    INSERT INTO restaurants(name) VALUES ('ASMOX challenge test') RETURNING id INTO r_id;
    INSERT INTO users(display_name, phone) VALUES ('Challenge Guard', '+998900000099')
        RETURNING id INTO u_id;
    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
        VALUES (r_id, u_id, 'guard') RETURNING id INTO m_id;
    INSERT INTO employees(restaurant_id, employee_code, full_name)
        VALUES (r_id, 'CH-001', 'Challenge Employee') RETURNING id INTO e_id;
    INSERT INTO employee_credentials(restaurant_id, employee_id, credential_type, secret_hash)
        VALUES (r_id, e_id, 'qr_token', repeat('b', 64)) RETURNING id INTO qr_id;

    INSERT INTO attendance_scan_challenges(
        restaurant_id, employee_id, credential_id, scanner_membership_id,
        challenge_token_hash, scanner_session_hash, intended_action,
        expires_at
    ) VALUES (
        r_id, e_id, qr_id, m_id, repeat('c', 64), repeat('d', 64),
        'clock_in', now() + interval '60 seconds'
    ) RETURNING id INTO challenge_id;

    IF NOT EXISTS (
        SELECT 1 FROM attendance_scan_challenges
        WHERE id = challenge_id AND consumed_at IS NULL
    ) THEN
        RAISE EXCEPTION 'TEST FAILED: valid challenge was not stored';
    END IF;

    BEGIN
        INSERT INTO attendance_scan_challenges(
            restaurant_id, employee_id, credential_id, scanner_membership_id,
            challenge_token_hash, scanner_session_hash, intended_action,
            expires_at
        ) VALUES (
            r_id, e_id, qr_id, m_id, repeat('c', 64), repeat('d', 64),
            'clock_in', now() + interval '60 seconds'
        );
        RAISE EXCEPTION 'TEST FAILED: duplicate challenge token hash was accepted';
    EXCEPTION WHEN unique_violation THEN
        NULL;
    END;

    BEGIN
        INSERT INTO attendance_scan_challenges(
            restaurant_id, employee_id, credential_id, scanner_membership_id,
            challenge_token_hash, scanner_session_hash, intended_action,
            expires_at
        ) VALUES (
            r_id, e_id, qr_id, m_id, repeat('e', 64), repeat('f', 64),
            'clock_out', now() + interval '3 minutes'
        );
        RAISE EXCEPTION 'TEST FAILED: challenge lifetime over two minutes was accepted';
    EXCEPTION WHEN check_violation THEN
        NULL;
    END;

    RAISE NOTICE 'ASMOX scan challenge smoke tests passed';
END;
$test$;
