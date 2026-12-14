-- Manager-issued, single-use employee invitations.
-- Invitation tokens are random bearer secrets; only their SHA-256 digests are stored.
BEGIN;

UPDATE job_positions
   SET is_active = false
 WHERE code IN ('bar', 'pass', 'steak', 'grill', 'salad');

CREATE TABLE employee_invitations (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    employee_id         uuid NOT NULL,
    invited_by          uuid NOT NULL,
    phone               text NOT NULL CHECK (length(btrim(phone)) BETWEEN 7 AND 20),
    token_hash          char(64) NOT NULL UNIQUE
                        CHECK (token_hash ~ '^[0-9a-f]{64}$'),
    created_at          timestamptz NOT NULL DEFAULT clock_timestamp(),
    expires_at          timestamptz NOT NULL,
    accepted_at         timestamptz,
    revoked_at          timestamptz,
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, invited_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK (expires_at > created_at),
    CHECK (accepted_at IS NULL OR accepted_at >= created_at),
    CHECK (revoked_at IS NULL OR revoked_at >= created_at),
    CHECK (accepted_at IS NULL OR revoked_at IS NULL),
    UNIQUE (restaurant_id, id)
);

CREATE UNIQUE INDEX employee_invitations_one_open_per_employee_uq
    ON employee_invitations(restaurant_id, employee_id)
    WHERE accepted_at IS NULL AND revoked_at IS NULL;

CREATE INDEX employee_invitations_restaurant_recent_idx
    ON employee_invitations(restaurant_id, created_at DESC);

CREATE FUNCTION guard_employee_invitation() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_role text;
    v_membership_active boolean;
    v_restaurant_active boolean;
    v_employee_phone text;
    v_employee_status text;
    v_employee_membership uuid;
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
           OR v_role NOT IN ('owner', 'manager') THEN
            RAISE EXCEPTION 'Only an active owner or manager can issue employee invitations'
                USING ERRCODE = 'check_violation';
        END IF;

        SELECT phone, employment_status, membership_id
          INTO v_employee_phone, v_employee_status, v_employee_membership
          FROM employees
         WHERE restaurant_id = NEW.restaurant_id AND id = NEW.employee_id;

        IF NOT FOUND OR v_employee_phone IS DISTINCT FROM NEW.phone
           OR v_employee_status <> 'active' OR v_employee_membership IS NOT NULL THEN
            RAISE EXCEPTION 'Invitation must target an active, unlinked employee with the same phone'
                USING ERRCODE = 'check_violation';
        END IF;
        RETURN NEW;
    END IF;

    IF NEW.id IS DISTINCT FROM OLD.id
       OR NEW.restaurant_id IS DISTINCT FROM OLD.restaurant_id
       OR NEW.employee_id IS DISTINCT FROM OLD.employee_id
       OR NEW.invited_by IS DISTINCT FROM OLD.invited_by
       OR NEW.phone IS DISTINCT FROM OLD.phone
       OR NEW.token_hash IS DISTINCT FROM OLD.token_hash
       OR NEW.created_at IS DISTINCT FROM OLD.created_at
       OR NEW.expires_at IS DISTINCT FROM OLD.expires_at THEN
        RAISE EXCEPTION 'Employee invitation identity and token are immutable'
            USING ERRCODE = 'check_violation';
    END IF;

    IF OLD.accepted_at IS NOT NULL OR OLD.revoked_at IS NOT NULL
       OR ((NEW.accepted_at IS NULL) = (NEW.revoked_at IS NULL)) THEN
        RAISE EXCEPTION 'An open invitation can be accepted or revoked exactly once'
            USING ERRCODE = 'check_violation';
    END IF;

    IF NEW.accepted_at IS NOT NULL THEN
        SELECT membership_id INTO v_employee_membership
          FROM employees
         WHERE restaurant_id = NEW.restaurant_id AND id = NEW.employee_id;
        IF v_employee_membership IS NULL THEN
            RAISE EXCEPTION 'Invitation cannot be accepted before employee membership is linked'
                USING ERRCODE = 'check_violation';
        END IF;
    END IF;
    RETURN NEW;
END;
$function$;

CREATE TRIGGER employee_invitations_guard
BEFORE INSERT OR UPDATE ON employee_invitations
FOR EACH ROW EXECUTE FUNCTION guard_employee_invitation();

COMMIT;
