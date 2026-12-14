-- Preserve the daily employee status history by preventing deletion of status rows.
BEGIN;

CREATE FUNCTION reject_daily_employee_status_delete() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    RAISE EXCEPTION 'Daily employee status records cannot be deleted; change the status instead';
END;
$function$;

CREATE TRIGGER daily_employee_status_no_delete
BEFORE DELETE ON daily_employee_statuses
FOR EACH ROW EXECUTE FUNCTION reject_daily_employee_status_delete();

COMMIT;
