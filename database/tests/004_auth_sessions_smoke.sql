-- Authentication session schema smoke test.

BEGIN;

DO $test$
DECLARE
    v_restaurant_id uuid;
    v_user_id uuid;
    v_membership_id uuid;
    v_session_id uuid;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Auth Test Restaurant')
    RETURNING id INTO v_restaurant_id;

    INSERT INTO users(email, display_name)
    VALUES ('auth-smoke@example.test', 'Auth Smoke')
    RETURNING id INTO v_user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (v_restaurant_id, v_user_id, 'owner')
    RETURNING id INTO v_membership_id;

    INSERT INTO auth_sessions(user_id, token_hash, expires_at)
    VALUES (v_user_id, repeat('c', 64), now() + interval '1 day')
    RETURNING id INTO v_session_id;

    IF NOT EXISTS (
        SELECT 1 FROM auth_sessions s
        WHERE s.id = v_session_id AND s.user_id = v_user_id
          AND s.membership_id IS NULL
    ) THEN
        RAISE EXCEPTION 'Unselected restaurant session was not stored';
    END IF;

    UPDATE auth_sessions
    SET restaurant_id = v_restaurant_id, membership_id = v_membership_id
    WHERE id = v_session_id;

    IF NOT EXISTS (
        SELECT 1 FROM auth_sessions s
        WHERE s.id = v_session_id AND s.restaurant_id = v_restaurant_id
          AND s.membership_id = v_membership_id
    ) THEN
        RAISE EXCEPTION 'Restaurant membership binding failed';
    END IF;

    UPDATE auth_sessions SET revoked_at = now() WHERE id = v_session_id;
    IF NOT EXISTS (
        SELECT 1 FROM auth_sessions s
        WHERE s.id = v_session_id AND s.revoked_at IS NOT NULL
    ) THEN
        RAISE EXCEPTION 'Session revocation failed';
    END IF;
END;
$test$;

ROLLBACK;
