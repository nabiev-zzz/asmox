-- Allow safe manager re-attribution of an existing assignment before removal.
-- The assignment's employee, role, profile, roster and work area remain immutable
-- during this narrow operation; normal updates still pass every business guard.
BEGIN;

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

    -- A current manager may take ownership of the audit action so they can
    -- remove an old assignment even if its original manager was deactivated.
    -- No operational assignment field may change in this branch.
    IF TG_OP = 'UPDATE'
       AND NEW.id = OLD.id
       AND NEW.restaurant_id = OLD.restaurant_id
       AND NEW.roster_id = OLD.roster_id
       AND NEW.employee_id = OLD.employee_id
       AND NEW.position_profile_id = OLD.position_profile_id
       AND NEW.position_code = OLD.position_code
       AND NEW.work_area_id = OLD.work_area_id
       AND NEW.assignment_note IS NOT DISTINCT FROM OLD.assignment_note
       AND NEW.created_at = OLD.created_at
       AND NEW.assigned_by IS DISTINCT FROM OLD.assigned_by THEN
        RETURN NEW;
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

    SELECT epp.status, jp.is_active INTO v_profile_status, v_position_active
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
