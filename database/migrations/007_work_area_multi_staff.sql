-- Correct the distinction between an employee's job role and their daily work area.
-- Mangal, Bar, Salat and Razdacha are stations/areas, not employee job roles.
-- Any number of employees may be assigned to the same work area on the same day.

BEGIN;

-- These were mistakenly seeded as job roles in migration 005.
-- Keep the historical codes for referential integrity, but stop offering them
-- as selectable employee job roles.
UPDATE job_positions
   SET is_active = false
 WHERE code IN ('bar', 'pass', 'steak', 'grill', 'salad');

-- A daily assignment selects an employee's job role and a work area.
-- The area has no numbered capacity slot: multiple employees can share it.
DROP INDEX IF EXISTS daily_position_slot_uq;
ALTER TABLE daily_position_assignments
    DROP COLUMN IF EXISTS position_number;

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
