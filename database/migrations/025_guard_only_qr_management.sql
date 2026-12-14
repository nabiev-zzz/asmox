-- QR credential issuance, rotation and revocation are guard-only operations.
-- This database-level check mirrors the HTTP authorization rule.
BEGIN;

CREATE OR REPLACE FUNCTION issue_employee_qr_credential(
    p_restaurant_id uuid,
    p_actor_membership_id uuid,
    p_employee_id uuid,
    p_secret_hash char(64)
) RETURNS uuid
LANGUAGE plpgsql
AS $function$
DECLARE
    v_credential_id uuid;
BEGIN
    IF p_secret_hash !~ '^[0-9a-f]{64}$' THEN
        RAISE EXCEPTION 'INVALID_QR_SECRET_HASH' USING ERRCODE = '22023';
    END IF;

    PERFORM 1
      FROM restaurant_memberships rm
      JOIN restaurants r ON r.id = rm.restaurant_id
     WHERE rm.restaurant_id = p_restaurant_id
       AND rm.id = p_actor_membership_id
       AND rm.is_active = true
       AND rm.role = 'guard'
       AND r.is_active = true;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'GUARD_ACCESS_REQUIRED' USING ERRCODE = '42501';
    END IF;

    PERFORM 1 FROM employees e
     WHERE e.restaurant_id = p_restaurant_id
       AND e.id = p_employee_id
       AND e.employment_status = 'active'
     FOR UPDATE;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'EMPLOYEE_NOT_FOUND' USING ERRCODE = 'P0002';
    END IF;

    UPDATE employee_credentials
       SET revoked_at = clock_timestamp()
     WHERE restaurant_id = p_restaurant_id
       AND employee_id = p_employee_id
       AND credential_type = 'qr_token'
       AND revoked_at IS NULL;

    INSERT INTO employee_credentials(
        restaurant_id, employee_id, credential_type, secret_hash
    ) VALUES (
        p_restaurant_id, p_employee_id, 'qr_token', p_secret_hash
    ) RETURNING id INTO v_credential_id;

    INSERT INTO audit_logs(
        restaurant_id, actor_membership_id, action, entity_type, entity_id, details
    ) VALUES (
        p_restaurant_id, p_actor_membership_id, 'employee_qr_issued',
        'employee_credential', v_credential_id,
        jsonb_build_object('employee_id', p_employee_id, 'credential_type', 'qr_token')
    );
    RETURN v_credential_id;
END;
$function$;

COMMIT;
