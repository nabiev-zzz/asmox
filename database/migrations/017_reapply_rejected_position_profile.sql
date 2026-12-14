-- Permit a rejected job-role application to be submitted again without
-- deleting its previous decision or history.
BEGIN;

DO $migration$
DECLARE
    v_constraint_name text;
BEGIN
    SELECT c.conname
      INTO v_constraint_name
      FROM pg_constraint c
     WHERE c.conrelid = 'employee_position_profiles'::regclass
       AND c.contype = 'u'
       AND (
           SELECT array_agg(a.attname::text ORDER BY array_position(c.conkey, a.attnum))
             FROM pg_attribute a
            WHERE a.attrelid = c.conrelid
              AND a.attnum = ANY(c.conkey)
       ) = ARRAY['restaurant_id', 'employee_id', 'position_code']::text[];

    IF v_constraint_name IS NULL THEN
        RAISE EXCEPTION 'Expected employee position-profile unique constraint was not found';
    END IF;

    EXECUTE format(
        'ALTER TABLE employee_position_profiles DROP CONSTRAINT %I',
        v_constraint_name
    );
END;
$migration$;

CREATE UNIQUE INDEX employee_position_profiles_one_live_role_uq
    ON employee_position_profiles(restaurant_id, employee_id, position_code)
    WHERE status IN ('pending', 'active');

COMMIT;
