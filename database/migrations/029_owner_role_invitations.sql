-- Owner-controlled invitations for Manager and Guard memberships.
-- Invitation tokens are random bearer secrets; only SHA-256 digests are stored.
BEGIN;

CREATE TABLE restaurant_role_invitations (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL REFERENCES restaurants(id) ON DELETE RESTRICT,
    invited_by          uuid NOT NULL,
    phone               text NOT NULL
                        CHECK (phone ~ '^[+]?[0-9]{7,19}$'),
    role                text NOT NULL CHECK (role IN ('manager', 'guard')),
    token_hash          char(64) NOT NULL UNIQUE
                        CHECK (token_hash ~ '^[0-9a-f]{64}$'),
    created_at          timestamptz NOT NULL DEFAULT clock_timestamp(),
    expires_at          timestamptz NOT NULL,
    accepted_at         timestamptz,
    revoked_at          timestamptz,
    FOREIGN KEY (restaurant_id, invited_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK (expires_at > created_at),
    CHECK (accepted_at IS NULL OR accepted_at >= created_at),
    CHECK (revoked_at IS NULL OR revoked_at >= created_at),
    CHECK (accepted_at IS NULL OR revoked_at IS NULL),
    UNIQUE (restaurant_id, id)
);

CREATE UNIQUE INDEX restaurant_role_invitations_one_open_per_phone_uq
    ON restaurant_role_invitations(restaurant_id, phone)
    WHERE accepted_at IS NULL AND revoked_at IS NULL;

CREATE INDEX restaurant_role_invitations_restaurant_recent_idx
    ON restaurant_role_invitations(restaurant_id, created_at DESC);

CREATE FUNCTION guard_restaurant_role_invitation() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_role text;
    v_membership_active boolean;
    v_restaurant_active boolean;
BEGIN
    IF TG_OP = 'INSERT' THEN
        SELECT rm.role, rm.is_active, r.is_active
          INTO v_role, v_membership_active, v_restaurant_active
          FROM restaurant_memberships rm
          JOIN restaurants r ON r.id = rm.restaurant_id
         WHERE rm.restaurant_id = NEW.restaurant_id
           AND rm.id = NEW.invited_by;

        IF NOT FOUND OR v_membership_active IS DISTINCT FROM true
           OR v_restaurant_active IS DISTINCT FROM true
           OR v_role <> 'owner' THEN
            RAISE EXCEPTION 'Only an active restaurant owner can invite managers or guards'
                USING ERRCODE = 'check_violation';
        END IF;

        IF EXISTS (SELECT 1 FROM users WHERE phone = NEW.phone) THEN
            RAISE EXCEPTION 'This phone number already belongs to an account'
                USING ERRCODE = 'unique_violation';
        END IF;
        RETURN NEW;
    END IF;

    IF NEW.id IS DISTINCT FROM OLD.id
       OR NEW.restaurant_id IS DISTINCT FROM OLD.restaurant_id
       OR NEW.invited_by IS DISTINCT FROM OLD.invited_by
       OR NEW.phone IS DISTINCT FROM OLD.phone
       OR NEW.role IS DISTINCT FROM OLD.role
       OR NEW.token_hash IS DISTINCT FROM OLD.token_hash
       OR NEW.created_at IS DISTINCT FROM OLD.created_at
       OR NEW.expires_at IS DISTINCT FROM OLD.expires_at THEN
        RAISE EXCEPTION 'Role invitation identity and token are immutable'
            USING ERRCODE = 'check_violation';
    END IF;

    IF OLD.accepted_at IS NOT NULL OR OLD.revoked_at IS NOT NULL
       OR ((NEW.accepted_at IS NULL) = (NEW.revoked_at IS NULL)) THEN
        RAISE EXCEPTION 'An open role invitation can be accepted or revoked exactly once'
            USING ERRCODE = 'check_violation';
    END IF;

    RETURN NEW;
END;
$function$;

CREATE TRIGGER restaurant_role_invitations_guard
BEFORE INSERT OR UPDATE ON restaurant_role_invitations
FOR EACH ROW EXECUTE FUNCTION guard_restaurant_role_invitation();

-- The acceptance check is deferred so the atomic signup statement can create
-- the user, membership, session and accepted state in one transaction.
CREATE FUNCTION ensure_role_invitation_membership() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    IF NOT EXISTS (
        SELECT 1
          FROM restaurant_role_invitations i
          JOIN restaurant_memberships rm
            ON rm.restaurant_id = i.restaurant_id
           AND rm.role = i.role
          JOIN users u ON u.id = rm.user_id AND u.phone = i.phone
         WHERE i.id = NEW.id
    ) THEN
        RAISE EXCEPTION 'Accepted role invitation must have a matching membership'
            USING ERRCODE = 'check_violation';
    END IF;
    RETURN NEW;
END;
$function$;

CREATE CONSTRAINT TRIGGER restaurant_role_invitation_membership_check
AFTER UPDATE ON restaurant_role_invitations
DEFERRABLE INITIALLY DEFERRED
FOR EACH ROW WHEN (NEW.accepted_at IS NOT NULL)
EXECUTE FUNCTION ensure_role_invitation_membership();

DO $grant$
BEGIN
    IF EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'asmox_runtime') THEN
        EXECUTE 'GRANT SELECT, INSERT, UPDATE ON restaurant_role_invitations TO asmox_runtime';
    END IF;
END;
$grant$;

COMMIT;
),
    role                text NOT NULL CHECK (role IN ('manager', 'guard')),
    token_hash          char(64) NOT NULL UNIQUE
                        CHECK (token_hash ~ '^[0-9a-f]{64}$'),
    created_at          timestamptz NOT NULL DEFAULT clock_timestamp(),
    expires_at          timestamptz NOT NULL,
    accepted_at         timestamptz,
    revoked_at          timestamptz,
    FOREIGN KEY (restaurant_id, invited_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK (expires_at > created_at),
    CHECK (accepted_at IS NULL OR accepted_at >= created_at),
    CHECK (revoked_at IS NULL OR revoked_at >= created_at),
    CHECK (accepted_at IS NULL OR revoked_at IS NULL),
    UNIQUE (restaurant_id, id)
);

CREATE UNIQUE INDEX restaurant_role_invitations_one_open_per_phone_uq
    ON restaurant_role_invitations(restaurant_id, phone)
    WHERE accepted_at IS NULL AND revoked_at IS NULL;

CREATE INDEX restaurant_role_invitations_restaurant_recent_idx
    ON restaurant_role_invitations(restaurant_id, created_at DESC);

CREATE FUNCTION guard_restaurant_role_invitation() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_role text;
    v_membership_active boolean;
    v_restaurant_active boolean;
BEGIN
    IF TG_OP = 'INSERT' THEN
        SELECT rm.role, rm.is_active, r.is_active
          INTO v_role, v_membership_active, v_restaurant_active
          FROM restaurant_memberships rm
          JOIN restaurants r ON r.id = rm.restaurant_id
         WHERE rm.restaurant_id = NEW.restaurant_id
           AND rm.id = NEW.invited_by;

        IF NOT FOUND OR v_membership_active IS DISTINCT FROM true
           OR v_restaurant_active IS DISTINCT FROM true
           OR v_role <> 'owner' THEN
            RAISE EXCEPTION 'Only an active restaurant owner can invite managers or guards'
                USING ERRCODE = 'check_violation';
        END IF;

        IF EXISTS (SELECT 1 FROM users WHERE phone = NEW.phone) THEN
            RAISE EXCEPTION 'This phone number already belongs to an account'
                USING ERRCODE = 'unique_violation';
        END IF;
        RETURN NEW;
    END IF;

    IF NEW.id IS DISTINCT FROM OLD.id
       OR NEW.restaurant_id IS DISTINCT FROM OLD.restaurant_id
       OR NEW.invited_by IS DISTINCT FROM OLD.invited_by
       OR NEW.phone IS DISTINCT FROM OLD.phone
       OR NEW.role IS DISTINCT FROM OLD.role
       OR NEW.token_hash IS DISTINCT FROM OLD.token_hash
       OR NEW.created_at IS DISTINCT FROM OLD.created_at
       OR NEW.expires_at IS DISTINCT FROM OLD.expires_at THEN
        RAISE EXCEPTION 'Role invitation identity and token are immutable'
            USING ERRCODE = 'check_violation';
    END IF;

    IF OLD.accepted_at IS NOT NULL OR OLD.revoked_at IS NOT NULL
       OR ((NEW.accepted_at IS NULL) = (NEW.revoked_at IS NULL)) THEN
        RAISE EXCEPTION 'An open role invitation can be accepted or revoked exactly once'
            USING ERRCODE = 'check_violation';
    END IF;

    RETURN NEW;
END;
$function$;

CREATE TRIGGER restaurant_role_invitations_guard
BEFORE INSERT OR UPDATE ON restaurant_role_invitations
FOR EACH ROW EXECUTE FUNCTION guard_restaurant_role_invitation();

-- The acceptance check is deferred so the atomic signup statement can create
-- the user, membership, session and accepted state in one transaction.
CREATE FUNCTION ensure_role_invitation_membership() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    IF NOT EXISTS (
        SELECT 1
          FROM restaurant_role_invitations i
          JOIN restaurant_memberships rm
            ON rm.restaurant_id = i.restaurant_id
           AND rm.role = i.role
          JOIN users u ON u.id = rm.user_id AND u.phone = i.phone
         WHERE i.id = NEW.id
    ) THEN
        RAISE EXCEPTION 'Accepted role invitation must have a matching membership'
            USING ERRCODE = 'check_violation';
    END IF;
    RETURN NEW;
END;
$function$;

CREATE CONSTRAINT TRIGGER restaurant_role_invitation_membership_check
AFTER UPDATE ON restaurant_role_invitations
DEFERRABLE INITIALLY DEFERRED
FOR EACH ROW WHEN (NEW.accepted_at IS NOT NULL)
EXECUTE FUNCTION ensure_role_invitation_membership();

DO $grant$
BEGIN
    IF EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'asmox_runtime') THEN
        EXECUTE 'GRANT SELECT, INSERT, UPDATE ON restaurant_role_invitations TO asmox_runtime';
    END IF;
END;
$grant$;

COMMIT;
