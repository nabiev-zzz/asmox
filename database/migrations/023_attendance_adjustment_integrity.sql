-- Attendance correction request integrity and immutable history.
BEGIN;

ALTER TABLE attendance_adjustments
    ADD CONSTRAINT attendance_adjustments_restaurant_id_id_uq UNIQUE (restaurant_id, id);

CREATE TABLE attendance_adjustment_history (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    adjustment_id       uuid NOT NULL,
    actor_membership_id uuid NOT NULL,
    action              text NOT NULL CHECK (action IN ('requested', 'approved', 'rejected')),
    snapshot            jsonb NOT NULL,
    occurred_at         timestamptz NOT NULL DEFAULT clock_timestamp(),
    FOREIGN KEY (restaurant_id, adjustment_id)
        REFERENCES attendance_adjustments(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, actor_membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT
);
CREATE INDEX attendance_adjustment_history_lookup_idx
    ON attendance_adjustment_history(restaurant_id, adjustment_id, occurred_at);

CREATE FUNCTION reject_attendance_adjustment_history_mutation() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    RAISE EXCEPTION 'Attendance adjustment history is append-only';
END;
$function$;
CREATE TRIGGER attendance_adjustment_history_no_mutation
BEFORE UPDATE OR DELETE ON attendance_adjustment_history
FOR EACH ROW EXECUTE FUNCTION reject_attendance_adjustment_history_mutation();

CREATE FUNCTION guard_attendance_adjustment_write() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_role text;
    v_active boolean;
    v_session_employee uuid;
    v_actor_employee uuid;
BEGIN
    SELECT role, is_active INTO v_role, v_active
      FROM restaurant_memberships
     WHERE restaurant_id = NEW.restaurant_id AND id = NEW.requested_by;
    IF NOT FOUND OR v_active IS DISTINCT FROM true
       OR v_role NOT IN ('owner', 'manager', 'guard', 'employee') THEN
        RAISE EXCEPTION 'ATTENDANCE_REPORTER_ACCESS_REQUIRED' USING ERRCODE = '42501';
    END IF;

    IF TG_OP = 'INSERT' THEN
        SELECT employee_id INTO v_session_employee
          FROM attendance_sessions
         WHERE restaurant_id = NEW.restaurant_id AND id = NEW.session_id;
        IF NOT FOUND THEN
            RAISE EXCEPTION 'ATTENDANCE_SESSION_NOT_FOUND' USING ERRCODE = 'foreign_key_violation';
        END IF;
        IF v_role = 'employee' THEN
            SELECT id INTO v_actor_employee FROM employees
             WHERE restaurant_id = NEW.restaurant_id AND membership_id = NEW.requested_by;
            IF v_actor_employee IS DISTINCT FROM v_session_employee THEN
                RAISE EXCEPTION 'EMPLOYEE_CAN_ONLY_REQUEST_OWN_CORRECTION'
                    USING ERRCODE = '42501';
            END IF;
        END IF;
        RETURN NEW;
    END IF;

    IF OLD.restaurant_id IS DISTINCT FROM NEW.restaurant_id
       OR OLD.session_id IS DISTINCT FROM NEW.session_id
       OR OLD.requested_by IS DISTINCT FROM NEW.requested_by
       OR OLD.proposed_clock_in IS DISTINCT FROM NEW.proposed_clock_in
       OR OLD.proposed_clock_out IS DISTINCT FROM NEW.proposed_clock_out
       OR OLD.reason IS DISTINCT FROM NEW.reason
       OR OLD.created_at IS DISTINCT FROM NEW.created_at
       OR OLD.status <> 'pending'
       OR NEW.status NOT IN ('approved', 'rejected')
       OR NEW.decided_by IS NULL OR NEW.decided_at IS NULL THEN
        RAISE EXCEPTION 'INVALID_ATTENDANCE_ADJUSTMENT_TRANSITION'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT role, is_active INTO v_role, v_active
      FROM restaurant_memberships
     WHERE restaurant_id = NEW.restaurant_id AND id = NEW.decided_by;
    IF NOT FOUND OR v_active IS DISTINCT FROM true
       OR v_role NOT IN ('owner', 'manager') THEN
        RAISE EXCEPTION 'MANAGER_ACCESS_REQUIRED' USING ERRCODE = '42501';
    END IF;
    IF NEW.status = 'rejected'
       AND length(btrim(COALESCE(NEW.decision_note, ''))) < 3 THEN
        RAISE EXCEPTION 'ADJUSTMENT_REJECTION_REASON_REQUIRED'
            USING ERRCODE = 'check_violation';
    END IF;
    RETURN NEW;
END;
$function$;
CREATE TRIGGER attendance_adjustment_write_guard
BEFORE INSERT OR UPDATE ON attendance_adjustments
FOR EACH ROW EXECUTE FUNCTION guard_attendance_adjustment_write();

CREATE FUNCTION record_attendance_adjustment_history() RETURNS trigger
LANGUAGE plpgsql AS $function$
DECLARE
    v_action text;
    v_actor uuid;
BEGIN
    IF TG_OP = 'INSERT' THEN
        v_action := 'requested';
        v_actor := NEW.requested_by;
    ELSE
        v_action := NEW.status;
        v_actor := NEW.decided_by;
    END IF;
    INSERT INTO attendance_adjustment_history(
        restaurant_id, adjustment_id, actor_membership_id, action, snapshot
    ) VALUES (
        NEW.restaurant_id, NEW.id, v_actor, v_action,
        jsonb_build_object(
            'session_id', NEW.session_id,
            'requested_by', NEW.requested_by,
            'proposed_clock_in', NEW.proposed_clock_in,
            'proposed_clock_out', NEW.proposed_clock_out,
            'reason', NEW.reason,
            'status', NEW.status,
            'decided_by', NEW.decided_by,
            'decided_at', NEW.decided_at,
            'decision_note', NEW.decision_note,
            'created_at', NEW.created_at
        )
    );
    RETURN NEW;
END;
$function$;
CREATE TRIGGER attendance_adjustment_history_record
AFTER INSERT OR UPDATE ON attendance_adjustments
FOR EACH ROW EXECUTE FUNCTION record_attendance_adjustment_history();

COMMIT;
