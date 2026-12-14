-- Atomically create/update a daily roster and replace its runner/waiter assignments.
-- p_assignments is the complete desired list for that restaurant-local date.
BEGIN;

CREATE FUNCTION save_daily_roster_assignments(
    p_restaurant_id uuid,
    p_work_date date,
    p_actor_membership_id uuid,
    p_assignments jsonb
) RETURNS TABLE(roster_id uuid, assignments_count integer)
LANGUAGE plpgsql
AS $function$
DECLARE
    v_role text;
    v_membership_active boolean;
    v_restaurant_active boolean;
    v_roster_id uuid;
    v_count integer := 0;
    v_item jsonb;
    v_employee_id uuid;
    v_profile_id uuid;
    v_position_code text;
    v_work_area_id uuid;
    v_note text;
BEGIN
    IF p_assignments IS NULL OR jsonb_typeof(p_assignments) <> 'array' THEN
        RAISE EXCEPTION 'assignments must be a JSON array'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT role, is_active INTO v_role, v_membership_active
      FROM restaurant_memberships
     WHERE restaurant_id = p_restaurant_id AND id = p_actor_membership_id;

    IF NOT FOUND OR v_membership_active IS DISTINCT FROM true
       OR v_role NOT IN ('owner', 'manager') THEN
        RAISE EXCEPTION 'Only an active owner or manager can save daily rosters'
            USING ERRCODE = 'check_violation';
    END IF;

    SELECT is_active INTO v_restaurant_active
      FROM restaurants WHERE id = p_restaurant_id;
    IF v_restaurant_active IS DISTINCT FROM true THEN
        RAISE EXCEPTION 'Restaurant is inactive'
            USING ERRCODE = 'check_violation';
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
        RAISE EXCEPTION 'Daily roster is closed or unavailable'
            USING ERRCODE = 'check_violation';
    END IF;

    -- Delete-and-reinsert is one transaction; append-only triggers preserve
    -- the complete before/after history if any subsequent validation fails,
    -- the whole operation (including history) rolls back.
    -- Re-attribute existing rows to the currently authenticated manager before
    -- replacement. This allows a new active manager to safely revise work
    -- originally assigned by a membership that has since been deactivated.
    UPDATE daily_position_assignments AS existing_assignment
       SET assigned_by = p_actor_membership_id,
           updated_at = clock_timestamp()
     WHERE existing_assignment.restaurant_id = p_restaurant_id
       AND existing_assignment.roster_id = v_roster_id
       AND existing_assignment.assigned_by <> p_actor_membership_id;

    DELETE FROM daily_position_assignments AS existing_assignment
     WHERE existing_assignment.restaurant_id = p_restaurant_id
       AND existing_assignment.roster_id = v_roster_id;

    FOR v_item IN SELECT value FROM jsonb_array_elements(p_assignments)
    LOOP
        IF jsonb_typeof(v_item) <> 'object'
           OR NOT (v_item ? 'employee_id')
           OR NOT (v_item ? 'position_profile_id')
           OR NOT (v_item ? 'position_code')
           OR NOT (v_item ? 'work_area_id') THEN
            RAISE EXCEPTION 'Each assignment requires employee_id, position_profile_id, position_code and work_area_id'
                USING ERRCODE = 'check_violation';
        END IF;

        v_employee_id := (v_item->>'employee_id')::uuid;
        v_profile_id := (v_item->>'position_profile_id')::uuid;
        v_position_code := v_item->>'position_code';
        v_work_area_id := (v_item->>'work_area_id')::uuid;
        v_note := NULLIF(btrim(v_item->>'note'), '');

        IF v_position_code NOT IN ('runner', 'waiter') THEN
            RAISE EXCEPTION 'Only runner and waiter employees can receive daily work-area assignments'
                USING ERRCODE = 'check_violation';
        END IF;

        INSERT INTO daily_position_assignments(
            restaurant_id, roster_id, employee_id, position_profile_id,
            position_code, work_area_id, assignment_note, assigned_by
        ) VALUES (
            p_restaurant_id, v_roster_id, v_employee_id, v_profile_id,
            v_position_code, v_work_area_id, v_note, p_actor_membership_id
        );
        v_count := v_count + 1;
    END LOOP;

    UPDATE daily_rosters
       SET updated_by = p_actor_membership_id,
           updated_at = clock_timestamp()
     WHERE id = v_roster_id;

    RETURN QUERY SELECT v_roster_id, v_count;
END;
$function$;

REVOKE ALL ON FUNCTION save_daily_roster_assignments(uuid, date, uuid, jsonb) FROM PUBLIC;
GRANT EXECUTE ON FUNCTION save_daily_roster_assignments(uuid, date, uuid, jsonb) TO asmox_app;

COMMIT;
