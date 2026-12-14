-- Manager approval/rejection of completed attendance sessions.
-- Decisions are append-only and tenant-scoped.
BEGIN;

CREATE TABLE attendance_session_decisions (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    session_id          uuid NOT NULL,
    actor_membership_id uuid NOT NULL,
    decision            text NOT NULL CHECK (decision IN ('approved', 'rejected')),
    note                text,
    session_snapshot    jsonb NOT NULL,
    decided_at          timestamptz NOT NULL DEFAULT clock_timestamp(),
    FOREIGN KEY (restaurant_id, session_id)
        REFERENCES attendance_sessions(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, actor_membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, session_id),
    CHECK (decision <> 'rejected' OR length(btrim(COALESCE(note, ''))) >= 3)
);

CREATE INDEX attendance_session_decisions_actor_time_idx
    ON attendance_session_decisions(restaurant_id, actor_membership_id, decided_at DESC);

CREATE FUNCTION guard_attendance_session_decision_insert() RETURNS trigger
LANGUAGE plpgsql
AS $function$
DECLARE
    v_role text;
    v_membership_active boolean;
    v_restaurant_active boolean;
    v_session_status text;
    v_clock_out_at timestamptz;
BEGIN
    SELECT rm.role, rm.is_active, r.is_active
      INTO v_role, v_membership_active, v_restaurant_active
      FROM restaurant_memberships rm
      JOIN restaurants r ON r.id = rm.restaurant_id
     WHERE rm.restaurant_id = NEW.restaurant_id
       AND rm.id = NEW.actor_membership_id;

    IF NOT FOUND OR v_membership_active IS DISTINCT FROM true
       OR v_restaurant_active IS DISTINCT FROM true
       OR v_role NOT IN ('owner', 'manager') THEN
        RAISE EXCEPTION 'MANAGER_ACCESS_REQUIRED' USING ERRCODE = '42501';
    END IF;

    SELECT status, clock_out_at
      INTO v_session_status, v_clock_out_at
      FROM attendance_sessions
     WHERE restaurant_id = NEW.restaurant_id
       AND id = NEW.session_id
     FOR UPDATE;

    IF NOT FOUND OR v_session_status IS DISTINCT FROM 'pending_approval'
       OR v_clock_out_at IS NULL THEN
        RAISE EXCEPTION 'ATTENDANCE_SESSION_NOT_PENDING' USING ERRCODE = 'check_violation';
    END IF;

    IF NEW.decision = 'rejected'
       AND length(btrim(COALESCE(NEW.note, ''))) < 3 THEN
        RAISE EXCEPTION 'REJECTION_REASON_REQUIRED' USING ERRCODE = 'check_violation';
    END IF;

    IF NEW.session_snapshot->>'status' IS DISTINCT FROM 'pending_approval' THEN
        RAISE EXCEPTION 'INVALID_ATTENDANCE_SNAPSHOT' USING ERRCODE = 'check_violation';
    END IF;

    RETURN NEW;
END;
$function$;

CREATE TRIGGER attendance_session_decision_insert_guard
BEFORE INSERT ON attendance_session_decisions
FOR EACH ROW EXECUTE FUNCTION guard_attendance_session_decision_insert();

CREATE FUNCTION guard_attendance_session_decision_transition() RETURNS trigger
LANGUAGE plpgsql
AS $function$
DECLARE
    v_decision attendance_session_decisions%ROWTYPE;
    v_role text;
    v_active boolean;
BEGIN
    IF OLD.status = 'pending_approval'
       AND NEW.status IN ('approved', 'rejected') THEN
        SELECT * INTO v_decision
          FROM attendance_session_decisions
         WHERE restaurant_id = NEW.restaurant_id
           AND session_id = NEW.id
           AND decision = NEW.status;

        IF NOT FOUND THEN
            RAISE EXCEPTION 'ATTENDANCE_DECISION_RECORD_REQUIRED'
                USING ERRCODE = 'check_violation';
        END IF;

        SELECT role, is_active INTO v_role, v_active
          FROM restaurant_memberships
         WHERE restaurant_id = NEW.restaurant_id
           AND id = v_decision.actor_membership_id;

        IF NOT FOUND OR v_active IS DISTINCT FROM true
           OR v_role NOT IN ('owner', 'manager') THEN
            RAISE EXCEPTION 'MANAGER_ACCESS_REQUIRED' USING ERRCODE = '42501';
        END IF;

        IF NEW.status = 'approved' THEN
            IF NEW.approved_by IS DISTINCT FROM v_decision.actor_membership_id
               OR NEW.approved_at IS NULL THEN
                RAISE EXCEPTION 'APPROVAL_ACTOR_MISMATCH'
                    USING ERRCODE = 'check_violation';
            END IF;
        ELSE
            IF NEW.approved_by IS NOT NULL OR NEW.approved_at IS NOT NULL THEN
                RAISE EXCEPTION 'REJECTED_SESSION_CANNOT_HAVE_APPROVAL_FIELDS'
                    USING ERRCODE = 'check_violation';
            END IF;
        END IF;
    ELSIF OLD.status <> NEW.status THEN
        RAISE EXCEPTION 'INVALID_ATTENDANCE_STATUS_TRANSITION'
            USING ERRCODE = 'check_violation';
    END IF;

    RETURN NEW;
END;
$function$;

CREATE TRIGGER attendance_session_decision_transition_guard
BEFORE UPDATE OF status ON attendance_sessions
FOR EACH ROW EXECUTE FUNCTION guard_attendance_session_decision_transition();

CREATE FUNCTION reject_attendance_session_decision_mutation() RETURNS trigger
LANGUAGE plpgsql
AS $function$
BEGIN
    RAISE EXCEPTION 'Attendance session decisions are append-only';
END;
$function$;

CREATE TRIGGER attendance_session_decisions_no_mutation
BEFORE UPDATE OR DELETE ON attendance_session_decisions
FOR EACH ROW EXECUTE FUNCTION reject_attendance_session_decision_mutation();

CREATE FUNCTION decide_attendance_session(
    p_restaurant_id uuid,
    p_actor_membership_id uuid,
    p_session_id uuid,
    p_decision text,
    p_note text DEFAULT NULL
) RETURNS TABLE (
    decided_session_id uuid,
    resulting_status text,
    decided_at timestamptz
)
LANGUAGE plpgsql
AS $function$
DECLARE
    v_session attendance_sessions%ROWTYPE;
    v_now timestamptz := clock_timestamp();
    v_snapshot jsonb;
BEGIN
    IF p_decision NOT IN ('approved', 'rejected') THEN
        RAISE EXCEPTION 'INVALID_ATTENDANCE_DECISION' USING ERRCODE = '22023';
    END IF;
    IF p_decision = 'rejected' AND length(btrim(COALESCE(p_note, ''))) < 3 THEN
        RAISE EXCEPTION 'REJECTION_REASON_REQUIRED' USING ERRCODE = '22023';
    END IF;
    IF p_note IS NOT NULL AND length(p_note) > 1000 THEN
        RAISE EXCEPTION 'DECISION_NOTE_TOO_LONG' USING ERRCODE = '22023';
    END IF;

    PERFORM 1
      FROM restaurant_memberships rm
      JOIN restaurants r ON r.id = rm.restaurant_id
     WHERE rm.restaurant_id = p_restaurant_id
       AND rm.id = p_actor_membership_id
       AND rm.is_active = true
       AND rm.role IN ('owner', 'manager')
       AND r.is_active = true;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'MANAGER_ACCESS_REQUIRED' USING ERRCODE = '42501';
    END IF;

    SELECT * INTO v_session
      FROM attendance_sessions
     WHERE restaurant_id = p_restaurant_id
       AND id = p_session_id
     FOR UPDATE;
    IF NOT FOUND OR v_session.status <> 'pending_approval'
       OR v_session.clock_out_at IS NULL THEN
        RAISE EXCEPTION 'ATTENDANCE_SESSION_NOT_PENDING'
            USING ERRCODE = 'check_violation';
    END IF;

    v_snapshot := jsonb_build_object(
        'session_id', v_session.id,
        'employee_id', v_session.employee_id,
        'clock_in_at', v_session.clock_in_at,
        'clock_out_at', v_session.clock_out_at,
        'clock_in_method', v_session.clock_in_method,
        'clock_out_method', v_session.clock_out_method,
        'status', v_session.status
    );

    INSERT INTO attendance_session_decisions(
        restaurant_id, session_id, actor_membership_id,
        decision, note, session_snapshot, decided_at
    ) VALUES (
        p_restaurant_id, p_session_id, p_actor_membership_id,
        p_decision, NULLIF(btrim(p_note), ''), v_snapshot, v_now
    );

    UPDATE attendance_sessions
       SET status = p_decision,
           approved_by = CASE WHEN p_decision = 'approved'
                              THEN p_actor_membership_id ELSE NULL END,
           approved_at = CASE WHEN p_decision = 'approved'
                              THEN v_now ELSE NULL END,
           updated_at = v_now
     WHERE restaurant_id = p_restaurant_id
       AND id = p_session_id;

    RETURN QUERY SELECT p_session_id, p_decision, v_now;
END;
$function$;

REVOKE ALL ON FUNCTION decide_attendance_session(uuid, uuid, uuid, text, text) FROM PUBLIC;
GRANT EXECUTE ON FUNCTION decide_attendance_session(uuid, uuid, uuid, text, text) TO asmox_app;

COMMIT;
