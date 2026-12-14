-- Enforce manager-assigned OFF days at both QR challenge and attendance write time.
BEGIN;

CREATE FUNCTION reject_attendance_for_off_employee() RETURNS trigger
LANGUAGE plpgsql
AS $function$
DECLARE
    v_timezone text;
    v_work_date date;
    v_timestamp timestamptz;
BEGIN
    IF TG_TABLE_NAME = 'attendance_sessions' THEN
        v_timestamp := NEW.clock_in_at;
    ELSE
        v_timestamp := clock_timestamp();
    END IF;

    SELECT timezone INTO v_timezone
      FROM restaurants
     WHERE id = NEW.restaurant_id AND is_active = true;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'Restaurant is inactive or missing'
            USING ERRCODE = 'check_violation';
    END IF;

    v_work_date := (v_timestamp AT TIME ZONE v_timezone)::date;

    IF EXISTS (
        SELECT 1
          FROM daily_rosters dr
          JOIN daily_employee_statuses des
            ON des.restaurant_id = dr.restaurant_id
           AND des.roster_id = dr.id
         WHERE dr.restaurant_id = NEW.restaurant_id
           AND dr.work_date = v_work_date
           AND des.employee_id = NEW.employee_id
           AND des.status = 'off'
    ) THEN
        RAISE EXCEPTION 'EMPLOYEE_OFF_TODAY'
            USING ERRCODE = 'check_violation';
    END IF;

    RETURN NEW;
END;
$function$;

CREATE TRIGGER attendance_scan_challenge_reject_off_employee
BEFORE INSERT ON attendance_scan_challenges
FOR EACH ROW EXECUTE FUNCTION reject_attendance_for_off_employee();

CREATE TRIGGER attendance_session_reject_off_employee
BEFORE INSERT ON attendance_sessions
FOR EACH ROW EXECUTE FUNCTION reject_attendance_for_off_employee();

COMMIT;
