-- Allow the application database role to invoke the guarded daily-status function.
-- The function itself verifies an active owner/manager membership in the target restaurant.
BEGIN;
GRANT EXECUTE ON FUNCTION set_employee_daily_status(uuid, date, uuid, text, uuid, text) TO PUBLIC;
COMMIT;
