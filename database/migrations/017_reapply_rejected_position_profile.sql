-- Permit a rejected job-role application to be submitted again without
-- deleting its previous decision or history.
BEGIN;

ALTER TABLE employee_position_profiles
    DROP CONSTRAINT employee_position_profiles_restaurant_id_employee_id_position_code_key;

CREATE UNIQUE INDEX employee_position_profiles_one_live_role_uq
    ON employee_position_profiles(restaurant_id, employee_id, position_code)
    WHERE status IN ('pending', 'active');

COMMIT;
