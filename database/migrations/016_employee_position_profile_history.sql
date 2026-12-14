-- Preserve every employee job-profile submission and manager decision.
BEGIN;

CREATE TABLE employee_position_profile_history (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    profile_id          uuid NOT NULL,
    employee_id         uuid NOT NULL,
    actor_membership_id uuid,
    action              text NOT NULL CHECK (action IN ('submitted', 'approved', 'rejected')),
    old_values          jsonb,
    new_values          jsonb NOT NULL,
    occurred_at         timestamptz NOT NULL DEFAULT clock_timestamp(),
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, actor_membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK ((action = 'submitted' AND old_values IS NULL)
        OR (action IN ('approved', 'rejected') AND old_values IS NOT NULL))
);

CREATE FUNCTION guard_and_record_employee_position_profile() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_employee_membership_id uuid;
BEGIN
    IF TG_OP = 'INSERT' THEN
        IF NEW.status <> 'pending' OR NEW.approved_by IS NOT NULL OR NEW.approved_at IS NOT NULL THEN
            RAISE EXCEPTION 'New employee job profiles must be submitted as pending'
                USING ERRCODE = 'check_violation';
        END IF;

        SELECT membership_id INTO v_employee_membership_id
          FROM employees
         WHERE restaurant_id = NEW.restaurant_id AND id = NEW.employee_id;

        INSERT INTO employee_position_profile_history(
            restaurant_id, profile_id, employee_id, actor_membership_id,
            action, new_values
        ) VALUES (
            NEW.restaurant_id, NEW.id, NEW.employee_id, v_employee_membership_id,
            'submitted', to_jsonb(NEW)
        );
        RETURN NEW;
    END IF;

    IF NEW.id IS DISTINCT FROM OLD.id
       OR NEW.restaurant_id IS DISTINCT FROM OLD.restaurant_id
       OR NEW.employee_id IS DISTINCT FROM OLD.employee_id
       OR NEW.position_code IS DISTINCT FROM OLD.position_code
       OR NEW.profile_data IS DISTINCT FROM OLD.profile_data
       OR NEW.created_at IS DISTINCT FROM OLD.created_at THEN
        RAISE EXCEPTION 'Submitted employee job-profile details are immutable'
            USING ERRCODE = 'check_violation';
    END IF;

    IF OLD.status <> 'pending'
       OR NEW.status NOT IN ('active', 'rejected')
       OR NEW.status = OLD.status THEN
        RAISE EXCEPTION 'A pending job profile can receive exactly one manager decision'
            USING ERRCODE = 'check_violation';
    END IF;

    INSERT INTO employee_position_profile_history(
        restaurant_id, profile_id, employee_id, actor_membership_id,
        action, old_values, new_values
    ) VALUES (
        NEW.restaurant_id, NEW.id, NEW.employee_id, NEW.approved_by,
        CASE WHEN NEW.status = 'active' THEN 'approved' ELSE 'rejected' END,
        to_jsonb(OLD), to_jsonb(NEW)
    );
    RETURN NEW;
END;
$function$;

CREATE TRIGGER employee_position_profile_history_guard
BEFORE INSERT OR UPDATE ON employee_position_profiles
FOR EACH ROW EXECUTE FUNCTION guard_and_record_employee_position_profile();

CREATE FUNCTION reject_employee_position_profile_history_mutation() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    RAISE EXCEPTION 'Employee position-profile history is append-only';
END;
$function$;

CREATE TRIGGER employee_position_profile_history_no_mutation
BEFORE UPDATE OR DELETE ON employee_position_profile_history
FOR EACH ROW EXECUTE FUNCTION reject_employee_position_profile_history_mutation();

CREATE INDEX employee_position_profile_history_profile_idx
    ON employee_position_profile_history(restaurant_id, profile_id, occurred_at);

COMMIT;
