-- Immutable cloud archive of each restaurant's guard-closed daily attendance report.
BEGIN;

CREATE TABLE guard_daily_reports (
    id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id uuid NOT NULL REFERENCES restaurants(id) ON DELETE RESTRICT,
    work_date date NOT NULL,
    guard_membership_id uuid NOT NULL,
    report jsonb NOT NULL,
    employee_count integer NOT NULL CHECK (employee_count >= 0),
    clocked_in_count integer NOT NULL CHECK (clocked_in_count >= 0),
    clocked_out_count integer NOT NULL CHECK (clocked_out_count >= 0),
    still_working_count integer NOT NULL CHECK (still_working_count >= 0),
    created_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    CONSTRAINT guard_daily_reports_one_per_day UNIQUE (restaurant_id, work_date),
    CONSTRAINT guard_daily_reports_guard_membership_fk
        FOREIGN KEY (guard_membership_id) REFERENCES restaurant_memberships(id) ON DELETE RESTRICT,
    CONSTRAINT guard_daily_reports_valid_counts CHECK (
        clocked_in_count <= employee_count
        AND clocked_out_count <= clocked_in_count
        AND still_working_count <= clocked_in_count
        AND clocked_out_count + still_working_count <= clocked_in_count
    ),
    CONSTRAINT guard_daily_reports_json_object CHECK (jsonb_typeof(report) = 'object')
);

CREATE INDEX guard_daily_reports_restaurant_created_idx
    ON guard_daily_reports (restaurant_id, work_date DESC, created_at DESC);

CREATE FUNCTION prevent_guard_daily_report_mutation()
RETURNS trigger
LANGUAGE plpgsql
AS $function$
BEGIN
    RAISE EXCEPTION 'Guard daily reports are immutable archive records'
        USING ERRCODE = '55000';
END;
$function$;

CREATE TRIGGER guard_daily_reports_immutable
BEFORE UPDATE OR DELETE ON guard_daily_reports
FOR EACH ROW EXECUTE FUNCTION prevent_guard_daily_report_mutation();

DO $grant$
BEGIN
    IF EXISTS (SELECT 1 FROM pg_roles WHERE rolname = 'asmox_runtime') THEN
        EXECUTE 'GRANT SELECT, INSERT ON guard_daily_reports TO asmox_runtime';
    END IF;
END;
$grant$;

COMMIT;
