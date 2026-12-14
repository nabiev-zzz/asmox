-- Apply approved attendance corrections atomically while preserving original events.
BEGIN;

CREATE UNIQUE INDEX attendance_adjustments_one_pending_per_session_uq
    ON attendance_adjustments(restaurant_id, session_id)
    WHERE status = 'pending';

CREATE FUNCTION decide_attendance_adjustment(
    p_restaurant_id uuid,
    p_actor_membership_id uuid,
    p_adjustment_id uuid,
    p_decision text,
    p_decision_note text DEFAULT NULL
) RETURNS TABLE (
    adjustment_id uuid,
    resulting_status text,
    decided_at timestamptz,
    session_id uuid
)
LANGUAGE plpgsql
AS $function$
DECLARE
    v_adjustment attendance_adjustments%ROWTYPE;
    v_session attendance_sessions%ROWTYPE;
    v_now timestamptz := clock_timestamp();
    v_clock_in timestamptz;
    v_clock_out timestamptz;
BEGIN
    IF p_decision NOT IN ('approved', 'rejected') THEN
        RAISE EXCEPTION 'INVALID_ATTENDANCE_ADJUSTMENT_DECISION' USING ERRCODE = '22023';
    END IF;
    IF p_decision = 'rejected'
       AND length(btrim(COALESCE(p_decision_note, ''))) < 3 THEN
        RAISE EXCEPTION 'ADJUSTMENT_REJECTION_REASON_REQUIRED' USING ERRCODE = '22023';
    END IF;
    IF p_decision_note IS NOT NULL AND length(p_decision_note) > 1000 THEN
        RAISE EXCEPTION 'ADJUSTMENT_DECISION_NOTE_TOO_LONG' USING ERRCODE = '22023';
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

    SELECT * INTO v_adjustment
      FROM attendance_adjustments
     WHERE restaurant_id = p_restaurant_id
       AND id = p_adjustment_id
     FOR UPDATE;
    IF NOT FOUND OR v_adjustment.status <> 'pending' THEN
        RAISE EXCEPTION 'ATTENDANCE_ADJUSTMENT_NOT_PENDING'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT * INTO v_session
      FROM attendance_sessions
     WHERE restaurant_id = p_restaurant_id
       AND id = v_adjustment.session_id
     FOR UPDATE;
    IF NOT FOUND OR v_session.clock_out_at IS NULL
       OR v_session.status = 'rejected' THEN
        RAISE EXCEPTION 'ATTENDANCE_SESSION_NOT_CORRECTABLE'
            USING ERRCODE = 'check_violation';
    END IF;

    v_clock_in := COALESCE(v_adjustment.proposed_clock_in, v_session.clock_in_at);
    v_clock_out := COALESCE(v_adjustment.proposed_clock_out, v_session.clock_out_at);
    IF v_clock_out <= v_clock_in THEN
        RAISE EXCEPTION 'INVALID_ADJUSTED_ATTENDANCE_RANGE'
            USING ERRCODE = 'check_violation';
    END IF;

    UPDATE attendance_adjustments
       SET status = p_decision,
           decided_by = p_actor_membership_id,
           decided_at = v_now,
           decision_note = NULLIF(btrim(p_decision_note), '')
     WHERE restaurant_id = p_restaurant_id
       AND id = p_adjustment_id;

    IF p_decision = 'approved' THEN
        UPDATE attendance_sessions
           SET clock_in_at = v_clock_in,
               clock_out_at = v_clock_out,
               updated_at = v_now
         WHERE restaurant_id = p_restaurant_id
           AND id = v_adjustment.session_id;
    END IF;

    RETURN QUERY SELECT p_adjustment_id, p_decision, v_now, v_adjustment.session_id;
END;
$function$;

REVOKE ALL ON FUNCTION decide_attendance_adjustment(uuid, uuid, uuid, text, text) FROM PUBLIC;
GRANT EXECUTE ON FUNCTION decide_attendance_adjustment(uuid, uuid, uuid, text, text) TO asmox_app;

COMMIT;
