-- Preserve the existing QR clock-out transition while guarding manager decisions.
-- Migration 021's status guard must allow open -> pending_approval from the QR workflow.
BEGIN;

CREATE OR REPLACE FUNCTION guard_attendance_session_decision_transition() RETURNS trigger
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
    ELSIF OLD.status = 'open'
       AND NEW.status = 'pending_approval'
       AND NEW.clock_out_at IS NOT NULL
       AND NEW.clock_out_method IS NOT NULL THEN
        -- This is the existing atomic QR clock-out operation.
        NULL;
    ELSIF OLD.status <> NEW.status THEN
        RAISE EXCEPTION 'INVALID_ATTENDANCE_STATUS_TRANSITION'
            USING ERRCODE = 'check_violation';
    END IF;

    RETURN NEW;
END;
$function$;

COMMIT;
