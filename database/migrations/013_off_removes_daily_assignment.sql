-- When a manager marks a worker OFF, atomically remove that day's work-area allocation.
-- Assignment removal is retained in the append-only assignment history.
BEGIN;

CREATE OR REPLACE FUNCTION set_employee_daily_status(
    p_restaurant_id uuid,
    p_work_date date,
    p_employee_id uuid,
    p_status text,
    p_actor_membership_id uuid,
    p_note text DEFAULT NULL
) RETURNS uuid
LANGUAGE plpgsql AS $function$
DECLARE
    v_role text;
    v_membership_active boolean;
    v_restaurant_active boolean;
    v_roster_id uuid;
    v_status_id uuid;
BEGIN
    IF p_status NOT IN ('active', 'off') THEN
        RAISE EXCEPTION 'Status must be active or off'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT role, is_active INTO v_role, v_membership_active
      FROM restaurant_memberships
     WHERE restaurant_id = p_restaurant_id AND id = p_actor_membership_id;

    IF NOT FOUND OR v_membership_active IS DISTINCT FROM true
       OR v_role NOT IN ('owner', 'manager') THEN
        RAISE EXCEPTION 'Only an active owner or manager can set employee day status'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT is_active INTO v_restaurant_active
      FROM restaurants WHERE id = p_restaurant_id;
    IF v_restaurant_active IS DISTINCT FROM true THEN
        RAISE EXCEPTION 'Restaurant is inactive'
            USING ERRCODE = 'check_violation';
    END IF;

    IF NOT EXISTS (
        SELECT 1 FROM employees
         WHERE restaurant_id = p_restaurant_id
           AND id = p_employee_id
           AND employment_status = 'active'
    ) THEN
        RAISE EXCEPTION 'Active employee not found in this restaurant'
            USING ERRCODE = 'foreign_key_violation';
    END IF;

    INSERT INTO daily_rosters(restaurant_id, work_date, created_by, updated_by)
    VALUES (p_restaurant_id, p_work_date, p_actor_membership_id, p_actor_membership_id)
    ON CONFLICT (restaurant_id, work_date) DO NOTHING;

    SELECT id INTO v_roster_id
      FROM daily_rosters
     WHERE restaurant_id = p_restaurant_id AND work_date = p_work_date
     FOR UPDATE;

    IF NOT FOUND OR NOT EXISTS (
        SELECT 1 FROM daily_rosters
         WHERE id = v_roster_id AND status IN ('draft', 'published')
    ) THEN
        RAISE EXCEPTION 'Cannot change employee status in a closed roster'
            USING ERRCODE = 'check_violation';
    END IF;

    IF p_status = 'off' THEN
        -- Re-attribute old rows so a newly appointed active manager can
        -- remove assignments originally created by a deactivated manager.
        UPDATE daily_position_assignments AS existing_assignment
           SET assigned_by = p_actor_membership_id,
               updated_at = clock_timestamp()
         WHERE existing_assignment.restaurant_id = p_restaurant_id
           AND existing_assignment.roster_id = v_roster_id
           AND existing_assignment.employee_id = p_employee_id
           AND existing_assignment.assigned_by <> p_actor_membership_id;

        DELETE FROM daily_position_assignments AS existing_assignment
         WHERE existing_assignment.restaurant_id = p_restaurant_id
           AND existing_assignment.roster_id = v_roster_id
           AND existing_assignment.employee_id = p_employee_id;
    END IF;

    INSERT INTO daily_employee_statuses(
        restaurant_id, roster_id, employee_id, status, note, changed_by
    ) VALUES (
        p_restaurant_id, v_roster_id, p_employee_id, p_status,
        NULLIF(btrim(p_note), ''), p_actor_membership_id
    )
    ON CONFLICT (restaurant_id, roster_id, employee_id)
    DO UPDATE SET
        status = EXCLUDED.status,
        note = EXCLUDED.note,
        changed_by = EXCLUDED.changed_by,
        updated_at = clock_timestamp()
    RETURNING id INTO v_status_id;

    UPDATE daily_rosters
       SET updated_by = p_actor_membership_id,
           updated_at = clock_timestamp()
     WHERE id = v_roster_id;

    RETURN v_status_id;
END;
$function$;

REVOKE ALL ON FUNCTION set_employee_daily_status(uuid, date, uuid, text, uuid, text) FROM PUBLIC;
GRANT EXECUTE ON FUNCTION set_employee_daily_status(uuid, date, uuid, text, uuid, text) TO asmox_app;

COMMIT;
