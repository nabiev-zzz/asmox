-- ASMOX daily employee availability (active/off) and restricted daily assignments.
-- Only runners and waiters receive manager-controlled work-area allocations.
-- Every employee may be marked off or active for a restaurant-local work date.

BEGIN;

CREATE TABLE daily_employee_statuses (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    roster_id           uuid NOT NULL,
    employee_id         uuid NOT NULL,
    status              text NOT NULL CHECK (status IN ('active', 'off')),
    note                text,
    changed_by          uuid NOT NULL,
    created_at          timestamptz NOT NULL DEFAULT now(),
    updated_at          timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, roster_id)
        REFERENCES daily_rosters(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, changed_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, roster_id, employee_id),
    UNIQUE (restaurant_id, id)
);

CREATE INDEX daily_employee_statuses_roster_idx
    ON daily_employee_statuses(restaurant_id, roster_id, status);

CREATE TABLE daily_employee_status_history (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    roster_id           uuid NOT NULL,
    employee_id         uuid NOT NULL,
    status_record_id    uuid NOT NULL,
    action              text NOT NULL CHECK (action IN ('set', 'changed')),
    actor_membership_id uuid NOT NULL,
    old_values          jsonb,
    new_values          jsonb NOT NULL,
    occurred_at         timestamptz NOT NULL DEFAULT clock_timestamp(),
    FOREIGN KEY (restaurant_id, roster_id)
        REFERENCES daily_rosters(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, actor_membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK (
        (action = 'set' AND old_values IS NULL)
        OR (action = 'changed' AND old_values IS NOT NULL)
    )
);

CREATE FUNCTION enforce_daily_employee_status_write() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_role text;
    v_membership_active boolean;
    v_roster_status text;
    v_employee_status text;
    v_restaurant_active boolean;
BEGIN
    SELECT role, is_active INTO v_role, v_membership_active
      FROM restaurant_memberships
     WHERE restaurant_id = NEW.restaurant_id AND id = NEW.changed_by;

    IF NOT FOUND OR v_membership_active IS DISTINCT FROM true
       OR v_role NOT IN ('owner', 'manager') THEN
        RAISE EXCEPTION 'Only an active owner or manager can change employee day status'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT status INTO v_roster_status
      FROM daily_rosters
     WHERE restaurant_id = NEW.restaurant_id AND id = NEW.roster_id;

    IF v_roster_status IS DISTINCT FROM 'draft'
       AND v_roster_status IS DISTINCT FROM 'published' THEN
        RAISE EXCEPTION 'Cannot change employee day status in a closed roster'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT employment_status INTO v_employee_status
      FROM employees
     WHERE restaurant_id = NEW.restaurant_id AND id = NEW.employee_id;

    IF v_employee_status IS DISTINCT FROM 'active' THEN
        RAISE EXCEPTION 'Only an active employee can have an active/off day status'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT is_active INTO v_restaurant_active
      FROM restaurants WHERE id = NEW.restaurant_id;

    IF v_restaurant_active IS DISTINCT FROM true THEN
        RAISE EXCEPTION 'Restaurant is inactive'
            USING ERRCODE = 'check_violation';
    END IF;

    IF NEW.status = 'off' AND EXISTS (
        SELECT 1 FROM daily_position_assignments dpa
         WHERE dpa.restaurant_id = NEW.restaurant_id
           AND dpa.roster_id = NEW.roster_id
           AND dpa.employee_id = NEW.employee_id
    ) THEN
        RAISE EXCEPTION 'An employee marked off cannot have a daily work-area assignment'
            USING ERRCODE = 'check_violation';
    END IF;

    RETURN NEW;
END;
$function$;

CREATE TRIGGER daily_employee_status_manager_guard
BEFORE INSERT OR UPDATE ON daily_employee_statuses
FOR EACH ROW EXECUTE FUNCTION enforce_daily_employee_status_write();

CREATE FUNCTION record_daily_employee_status_history() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    IF TG_OP = 'INSERT' THEN
        INSERT INTO daily_employee_status_history(
            restaurant_id, roster_id, employee_id, status_record_id,
            action, actor_membership_id, new_values
        ) VALUES (
            NEW.restaurant_id, NEW.roster_id, NEW.employee_id, NEW.id,
            'set', NEW.changed_by, to_jsonb(NEW)
        );
    ELSE
        INSERT INTO daily_employee_status_history(
            restaurant_id, roster_id, employee_id, status_record_id,
            action, actor_membership_id, old_values, new_values
        ) VALUES (
            NEW.restaurant_id, NEW.roster_id, NEW.employee_id, NEW.id,
            'changed', NEW.changed_by, to_jsonb(OLD), to_jsonb(NEW)
        );
    END IF;
    RETURN NEW;
END;
$function$;

CREATE TRIGGER daily_employee_status_history_write
AFTER INSERT OR UPDATE ON daily_employee_statuses
FOR EACH ROW EXECUTE FUNCTION record_daily_employee_status_history();

CREATE FUNCTION reject_daily_employee_status_history_mutation() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    RAISE EXCEPTION 'Daily employee status history is append-only';
END;
$function$;

CREATE TRIGGER daily_employee_status_history_no_mutation
BEFORE UPDATE OR DELETE ON daily_employee_status_history
FOR EACH ROW EXECUTE FUNCTION reject_daily_employee_status_history_mutation();

-- Replace the assignment guard with the product's final role/availability rules.
CREATE OR REPLACE FUNCTION enforce_manager_daily_assignment_write() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_role text;
    v_active boolean;
    v_profile_status text;
    v_position_active boolean;
    v_roster_status text;
    v_area_active boolean;
    v_restaurant_active boolean;
    v_employee_status text;
BEGIN
    IF TG_OP = 'DELETE' THEN
        SELECT role, is_active INTO v_role, v_active
          FROM restaurant_memberships
         WHERE restaurant_id = OLD.restaurant_id AND id = OLD.assigned_by;
        IF NOT FOUND OR v_active IS DISTINCT FROM true
           OR v_role NOT IN ('owner', 'manager') THEN
            RAISE EXCEPTION 'Only an active owner or manager can change daily assignments'
                USING ERRCODE = 'check_violation';
        END IF;
        RETURN OLD;
    END IF;

    SELECT role, is_active INTO v_role, v_active
      FROM restaurant_memberships
     WHERE restaurant_id = NEW.restaurant_id AND id = NEW.assigned_by;
    IF NOT FOUND OR v_active IS DISTINCT FROM true
       OR v_role NOT IN ('owner', 'manager') THEN
        RAISE EXCEPTION 'Only an active owner or manager can assign daily positions'
            USING ERRCODE = 'check_violation';
    END IF;

    IF NEW.position_code NOT IN ('runner', 'waiter') THEN
        RAISE EXCEPTION 'Daily work-area assignment is only for runner and waiter roles'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT e.employment_status INTO v_employee_status
      FROM employees e
     WHERE e.restaurant_id = NEW.restaurant_id AND e.id = NEW.employee_id;

    IF v_employee_status IS DISTINCT FROM 'active' THEN
        RAISE EXCEPTION 'Only active employees can receive a daily assignment'
            USING ERRCODE = 'check_violation';
    END IF;

    IF EXISTS (
        SELECT 1 FROM daily_employee_statuses des
         WHERE des.restaurant_id = NEW.restaurant_id
           AND des.roster_id = NEW.roster_id
           AND des.employee_id = NEW.employee_id
           AND des.status = 'off'
    ) THEN
        RAISE EXCEPTION 'An employee marked off cannot receive a daily assignment'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT epp.status, jp.is_active
      INTO v_profile_status, v_position_active
      FROM employee_position_profiles epp
      JOIN job_positions jp ON jp.code = epp.position_code
     WHERE epp.restaurant_id = NEW.restaurant_id
       AND epp.id = NEW.position_profile_id
       AND epp.employee_id = NEW.employee_id
       AND epp.position_code = NEW.position_code;

    IF v_profile_status IS DISTINCT FROM 'active'
       OR v_position_active IS DISTINCT FROM true THEN
        RAISE EXCEPTION 'Employee must have an approved active job-role profile'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT status INTO v_roster_status
      FROM daily_rosters
     WHERE restaurant_id = NEW.restaurant_id AND id = NEW.roster_id;
    IF v_roster_status IS DISTINCT FROM 'draft'
       AND v_roster_status IS DISTINCT FROM 'published' THEN
        RAISE EXCEPTION 'Cannot change assignments in a closed roster'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT is_active INTO v_area_active
      FROM restaurant_work_areas
     WHERE restaurant_id = NEW.restaurant_id AND id = NEW.work_area_id;
    IF v_area_active IS DISTINCT FROM true THEN
        RAISE EXCEPTION 'Work area is inactive or does not exist'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT is_active INTO v_restaurant_active
      FROM restaurants WHERE id = NEW.restaurant_id;
    IF v_restaurant_active IS DISTINCT FROM true THEN
        RAISE EXCEPTION 'Restaurant is inactive'
            USING ERRCODE = 'check_violation';
    END IF;

    RETURN NEW;
END;
$function$;

COMMIT;
