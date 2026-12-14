-- Authentication session schema smoke test.

BEGIN;

DO $test$
DECLARE
    restaurant_id uuid;
    user_id uuid;
    membership_id uuid;
    session_id uuid;
BEGIN
    INSERT INTO restaurants(name) VALUES ('Auth Test Restaurant')
    RETURNING id INTO restaurant_id;

    INSERT INTO users(email, display_name)
    VALUES ('auth-smoke@example.test', 'Auth Smoke')
    RETURNING id INTO user_id;

    INSERT INTO restaurant_memberships(restaurant_id, user_id, role)
    VALUES (restaurant_id, user_id, 'owner')
    RETURNING id INTO membership_id;

    INSERT INTO auth_sessions(user_id, token_hash, expires_at)
    VALUES (user_id, repeat('c', 64), now() + interval '1 day')
    RETURNING id INTO session_id;

    IF NOT EXISTS (
        SELECT 1 FROM auth_sessions
        WHERE id = session_id AND user_id = user_id AND membership_id IS NULL
    ) THEN
        RAISE EXCEPTION 'Unselected restaurant session was not stored';
    END IF;

    UPDATE auth_sessions
    SET restaurant_id = restaurant_id, membership_id = membership_id
    WHERE id = session_id;

    IF NOT EXISTS (
        SELECT 1 FROM auth_sessions
        WHERE id = session_id AND restaurant_id = restaurant_id
          AND membership_id = membership_id
    ) THEN
        RAISE EXCEPTION 'Restaurant membership binding failed';
    END IF;

    UPDATE auth_sessions SET revoked_at = now() WHERE id = session_id;
    IF NOT EXISTS (SELECT 1 FROM auth_sessions WHERE id = session_id AND revoked_at IS NOT NULL) THEN
        RAISE EXCEPTION 'Session revocation failed';
    END IF;
END;
$test$;

ROLLBACK;
