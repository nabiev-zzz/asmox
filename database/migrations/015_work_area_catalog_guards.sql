-- Keep work-area identifiers stable and unique regardless of code casing.
BEGIN;

CREATE UNIQUE INDEX restaurant_work_areas_code_ci_uq
    ON restaurant_work_areas(restaurant_id, lower(code));

CREATE FUNCTION enforce_work_area_identity() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    IF TG_OP = 'UPDATE' AND (
        NEW.id IS DISTINCT FROM OLD.id
        OR NEW.restaurant_id IS DISTINCT FROM OLD.restaurant_id
        OR NEW.code IS DISTINCT FROM OLD.code
        OR NEW.created_by IS DISTINCT FROM OLD.created_by
        OR NEW.created_at IS DISTINCT FROM OLD.created_at
    ) THEN
        RAISE EXCEPTION 'Work-area identity fields are immutable'
            USING ERRCODE = 'check_violation';
    END IF;

    IF NEW.code !~ '^[a-z0-9_-]{1,50}$' THEN
        RAISE EXCEPTION 'Work-area code must use lowercase letters, digits, hyphens or underscores'
            USING ERRCODE = 'check_violation';
    END IF;
    RETURN NEW;
END;
$function$;

CREATE TRIGGER restaurant_work_areas_identity_guard
BEFORE INSERT OR UPDATE ON restaurant_work_areas
FOR EACH ROW EXECUTE FUNCTION enforce_work_area_identity();

COMMIT;
