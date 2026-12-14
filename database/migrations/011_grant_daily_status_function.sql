-- Grant the guarded daily-status operation only to the trusted application role.
-- Provision the login role separately and grant it membership in asmox_app.
BEGIN;

DO $role$
BEGIN
    IF NOT EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'asmox_app') THEN
        CREATE ROLE asmox_app NOLOGIN;
    END IF;
END;
$role$;

REVOKE ALL ON FUNCTION set_employee_daily_status(uuid, date, uuid, text, uuid, text) FROM PUBLIC;
GRANT EXECUTE ON FUNCTION set_employee_daily_status(uuid, date, uuid, text, uuid, text) TO asmox_app;

COMMIT;
