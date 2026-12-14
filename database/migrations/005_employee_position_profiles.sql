-- ASMOX employee job-position profiles.
-- A single employee may have multiple distinct job profiles in one restaurant.
-- Employee-selected profiles remain pending until approved by an owner/manager.

BEGIN;

CREATE TABLE job_positions (
    code            text PRIMARY KEY,
    display_name    text NOT NULL,
    is_active       boolean NOT NULL DEFAULT true,
    sort_order      smallint NOT NULL UNIQUE
);

INSERT INTO job_positions(code, display_name, sort_order) VALUES
    ('runner', 'Ranner', 1),
    ('waiter', 'Ofitsiant', 2),
    ('bar', 'Bar', 3),
    ('pass', 'Razdacha', 4),
    ('steak', 'Steyk', 5),
    ('grill', 'Mangal', 6),
    ('salad', 'Salatchi', 7);

CREATE TABLE employee_position_profiles (
    id                      uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id           uuid NOT NULL,
    employee_id             uuid NOT NULL,
    position_code           text NOT NULL REFERENCES job_positions(code) ON DELETE RESTRICT,
    profile_data            jsonb NOT NULL DEFAULT '{}'::jsonb,
    status                  text NOT NULL DEFAULT 'pending'
                            CHECK (status IN ('pending', 'active', 'rejected')),
    approved_by             uuid,
    approved_at             timestamptz,
    rejection_reason        text,
    created_at              timestamptz NOT NULL DEFAULT now(),
    updated_at              timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, approved_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, id),
    UNIQUE (restaurant_id, employee_id, position_code),
    CHECK (jsonb_typeof(profile_data) = 'object'),
    CHECK (
        (status = 'pending' AND approved_by IS NULL AND approved_at IS NULL)
        OR
        (status IN ('active', 'rejected') AND approved_by IS NOT NULL
         AND approved_at IS NOT NULL)
    ),
    CHECK (status <> 'rejected' OR rejection_reason IS NOT NULL)
);

-- Only an active owner or manager may approve/reject a position profile.
CREATE FUNCTION enforce_employee_position_profile_approval() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_approver_role text;
    v_approver_active boolean;
BEGIN
    IF NEW.status = 'pending' THEN
        IF NEW.approved_by IS NOT NULL OR NEW.approved_at IS NOT NULL THEN
            RAISE EXCEPTION 'Pending position profiles cannot have an approver';
        END IF;
        RETURN NEW;
    END IF;

    SELECT role, is_active
      INTO v_approver_role, v_approver_active
      FROM restaurant_memberships
     WHERE restaurant_id = NEW.restaurant_id
       AND id = NEW.approved_by;

    IF NOT FOUND OR v_approver_active IS DISTINCT FROM true
       OR v_approver_role NOT IN ('owner', 'manager') THEN
        RAISE EXCEPTION 'Only an active owner or manager can approve a position profile'
            USING ERRCODE = 'check_violation';
    END IF;

    IF NEW.approved_at IS NULL THEN
        RAISE EXCEPTION 'Position profile decision timestamp is required'
            USING ERRCODE = 'check_violation';
    END IF;

    RETURN NEW;
END;
$function$;

CREATE TRIGGER employee_position_profiles_approval_guard
BEFORE INSERT OR UPDATE OF status, approved_by, approved_at
ON employee_position_profiles
FOR EACH ROW EXECUTE FUNCTION enforce_employee_position_profile_approval();

CREATE INDEX employee_position_profiles_employee_idx
    ON employee_position_profiles(restaurant_id, employee_id, status);

CREATE INDEX employee_position_profiles_pending_idx
    ON employee_position_profiles(restaurant_id, created_at)
    WHERE status = 'pending';

COMMIT;
