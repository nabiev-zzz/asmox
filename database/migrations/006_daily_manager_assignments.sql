-- ASMOX daily manager-controlled floor/position assignments.
-- A daily roster is restaurant-local (work_date), and every employee receives
-- a manager-selected active job profile, work area, and optional numbered slot.

BEGIN;

ALTER TABLE employee_position_profiles
    ADD CONSTRAINT employee_position_profiles_assignment_fk_uq
    UNIQUE (restaurant_id, id, employee_id, position_code);

CREATE TABLE restaurant_work_areas (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id   uuid NOT NULL REFERENCES restaurants(id) ON DELETE RESTRICT,
    code            text NOT NULL,
    display_name    text NOT NULL CHECK (length(btrim(display_name)) BETWEEN 1 AND 100),
    is_active       boolean NOT NULL DEFAULT true,
    sort_order      smallint NOT NULL DEFAULT 0,
    created_by      uuid NOT NULL,
    updated_by      uuid NOT NULL,
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, created_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, updated_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, id),
    UNIQUE (restaurant_id, code),
    CHECK (length(btrim(code)) BETWEEN 1 AND 50)
);

CREATE FUNCTION enforce_manager_work_area_write() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_restaurant_id uuid;
    v_actor_id uuid;
    v_role text;
    v_active boolean;
BEGIN
    IF TG_OP = 'DELETE' THEN
        v_restaurant_id := OLD.restaurant_id;
        v_actor_id := OLD.updated_by;
    ELSE
        v_restaurant_id := NEW.restaurant_id;
        v_actor_id := NEW.updated_by;
    END IF;

    SELECT role, is_active INTO v_role, v_active
      FROM restaurant_memberships
     WHERE restaurant_id = v_restaurant_id AND id = v_actor_id;

    IF NOT FOUND OR v_active IS DISTINCT FROM true
       OR v_role NOT IN ('owner', 'manager') THEN
        RAISE EXCEPTION 'Only an active owner or manager can manage work areas'
            USING ERRCODE = 'check_violation';
    END IF;

    RETURN CASE WHEN TG_OP = 'DELETE' THEN OLD ELSE NEW END;
END;
$function$;

CREATE TRIGGER restaurant_work_areas_manager_guard
BEFORE INSERT OR UPDATE OR DELETE ON restaurant_work_areas
FOR EACH ROW EXECUTE FUNCTION enforce_manager_work_area_write();

CREATE TABLE daily_rosters (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id   uuid NOT NULL REFERENCES restaurants(id) ON DELETE RESTRICT,
    work_date       date NOT NULL,
    status          text NOT NULL DEFAULT 'draft'
                    CHECK (status IN ('draft', 'published', 'closed')),
    created_by      uuid NOT NULL,
    updated_by      uuid NOT NULL,
    published_by    uuid,
    published_at    timestamptz,
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, created_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, updated_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, published_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, id),
    UNIQUE (restaurant_id, work_date),
    CHECK (
        (status = 'draft' AND published_by IS NULL AND published_at IS NULL)
        OR
        (status IN ('published', 'closed') AND published_by IS NOT NULL
         AND published_at IS NOT NULL)
    )
);

CREATE FUNCTION enforce_manager_daily_roster_write() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_restaurant_id uuid;
    v_actor_id uuid;
    v_role text;
    v_active boolean;
BEGIN
    IF TG_OP = 'DELETE' THEN
        v_restaurant_id := OLD.restaurant_id;
        v_actor_id := OLD.updated_by;
    ELSE
        v_restaurant_id := NEW.restaurant_id;
        v_actor_id := NEW.updated_by;
    END IF;

    SELECT role, is_active INTO v_role, v_active
      FROM restaurant_memberships
     WHERE restaurant_id = v_restaurant_id AND id = v_actor_id;

    IF NOT FOUND OR v_active IS DISTINCT FROM true
       OR v_role NOT IN ('owner', 'manager') THEN
        RAISE EXCEPTION 'Only an active owner or manager can manage daily rosters'
            USING ERRCODE = 'check_violation';
    END IF;

    IF TG_OP = 'DELETE' THEN
        RETURN OLD;
    END IF;

    IF NEW.status IN ('published', 'closed') THEN
        SELECT role, is_active INTO v_role, v_active
          FROM restaurant_memberships
         WHERE restaurant_id = NEW.restaurant_id AND id = NEW.published_by;
        IF NOT FOUND OR v_active IS DISTINCT FROM true
           OR v_role NOT IN ('owner', 'manager') OR NEW.published_at IS NULL THEN
            RAISE EXCEPTION 'Publishing a daily roster requires an active owner or manager'
                USING ERRCODE = 'check_violation';
        END IF;
    END IF;

    RETURN CASE WHEN TG_OP = 'DELETE' THEN OLD ELSE NEW END;
END;
$function$;

CREATE TRIGGER daily_rosters_manager_guard
BEFORE INSERT OR UPDATE OR DELETE ON daily_rosters
FOR EACH ROW EXECUTE FUNCTION enforce_manager_daily_roster_write();

CREATE TABLE daily_position_assignments (
    id                      uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id           uuid NOT NULL,
    roster_id               uuid NOT NULL,
    employee_id             uuid NOT NULL,
    position_profile_id     uuid NOT NULL,
    position_code           text NOT NULL REFERENCES job_positions(code) ON DELETE RESTRICT,
    work_area_id            uuid NOT NULL,
    position_number         integer CHECK (position_number IS NULL OR position_number > 0),
    assignment_note         text,
    assigned_by             uuid NOT NULL,
    created_at              timestamptz NOT NULL DEFAULT now(),
    updated_at              timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, roster_id)
        REFERENCES daily_rosters(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, position_profile_id, employee_id, position_code)
        REFERENCES employee_position_profiles(restaurant_id, id, employee_id, position_code)
        ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, work_area_id)
        REFERENCES restaurant_work_areas(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, assigned_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, id),
    UNIQUE (roster_id, employee_id)
);

-- Prevent two staff members being allocated the same numbered slot in the same
-- job position and work area on one date.
CREATE UNIQUE INDEX daily_position_slot_uq
    ON daily_position_assignments(roster_id, position_code, work_area_id, position_number)
    WHERE position_number IS NOT NULL;

CREATE INDEX daily_position_assignments_employee_idx
    ON daily_position_assignments(restaurant_id, employee_id, roster_id);

CREATE INDEX daily_position_assignments_roster_idx
    ON daily_position_assignments(restaurant_id, roster_id, position_code, work_area_id);

CREATE FUNCTION enforce_manager_daily_assignment_write() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_role text;
    v_active boolean;
    v_profile_status text;
    v_roster_status text;
    v_area_active boolean;
    v_restaurant_active boolean;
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

    SELECT status INTO v_profile_status
      FROM employee_position_profiles
     WHERE restaurant_id = NEW.restaurant_id
       AND id = NEW.position_profile_id
       AND employee_id = NEW.employee_id
       AND position_code = NEW.position_code;
    IF v_profile_status IS DISTINCT FROM 'active' THEN
        RAISE EXCEPTION 'Employee must have an approved active profile for the assigned position'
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

CREATE TRIGGER daily_position_assignments_manager_guard
BEFORE INSERT OR UPDATE OR DELETE ON daily_position_assignments
FOR EACH ROW EXECUTE FUNCTION enforce_manager_daily_assignment_write();

-- Append-only history records who changed the roster and the old/new assignment.
CREATE TABLE daily_assignment_history (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    roster_id           uuid NOT NULL,
    assignment_id       uuid NOT NULL,
    action              text NOT NULL CHECK (action IN ('assigned', 'updated', 'removed')),
    actor_membership_id uuid NOT NULL,
    old_values          jsonb,
    new_values          jsonb,
    occurred_at         timestamptz NOT NULL DEFAULT clock_timestamp(),
    FOREIGN KEY (restaurant_id, roster_id)
        REFERENCES daily_rosters(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, actor_membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK ((action = 'assigned' AND old_values IS NULL AND new_values IS NOT NULL)
        OR (action = 'updated' AND old_values IS NOT NULL AND new_values IS NOT NULL)
        OR (action = 'removed' AND old_values IS NOT NULL AND new_values IS NULL))
);

CREATE FUNCTION record_daily_assignment_history() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    IF TG_OP = 'INSERT' THEN
        INSERT INTO daily_assignment_history(
            restaurant_id, roster_id, assignment_id, action,
            actor_membership_id, new_values
        ) VALUES (
            NEW.restaurant_id, NEW.roster_id, NEW.id, 'assigned',
            NEW.assigned_by, to_jsonb(NEW)
        );
        RETURN NEW;
    ELSIF TG_OP = 'UPDATE' THEN
        INSERT INTO daily_assignment_history(
            restaurant_id, roster_id, assignment_id, action,
            actor_membership_id, old_values, new_values
        ) VALUES (
            NEW.restaurant_id, NEW.roster_id, NEW.id, 'updated',
            NEW.assigned_by, to_jsonb(OLD), to_jsonb(NEW)
        );
        RETURN NEW;
    ELSE
        INSERT INTO daily_assignment_history(
            restaurant_id, roster_id, assignment_id, action,
            actor_membership_id, old_values
        ) VALUES (
            OLD.restaurant_id, OLD.roster_id, OLD.id, 'removed',
            OLD.assigned_by, to_jsonb(OLD)
        );
        RETURN OLD;
    END IF;
END;
$function$;

CREATE TRIGGER daily_position_assignments_history
AFTER INSERT OR UPDATE OR DELETE ON daily_position_assignments
FOR EACH ROW EXECUTE FUNCTION record_daily_assignment_history();

CREATE FUNCTION reject_daily_assignment_history_mutation() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    RAISE EXCEPTION 'Daily assignment history is append-only';
END;
$function$;

CREATE TRIGGER daily_assignment_history_no_mutation
BEFORE UPDATE OR DELETE ON daily_assignment_history
FOR EACH ROW EXECUTE FUNCTION reject_daily_assignment_history_mutation();

COMMIT;
