-- Explicit QR revocation is guard-only and tenant-scoped.
BEGIN;
CREATE OR REPLACE FUNCTION revoke_employee_qr_credential(
    p_restaurant_id uuid,
    p_actor_membership_id uuid,
    p_credential_id uuid
) RETURNS uuid
LANGUAGE plpgsql
AS $function$
DECLARE
    v_employee_id uuid;
BEGIN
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

    SELECT ec.employee_id INTO v_employee_id
      FROM employee_credentials ec
     WHERE ec.restaurant_id = p_restaurant_id
       AND ec.id = p_credential_id
       AND ec.credential_type = 'qr_token'
       AND ec.revoked_at IS NULL
     FOR UPDATE;
    IF NOT FOUND THEN
        RAISE EXCEPTION 'ACTIVE_QR_CREDENTIAL_NOT_FOUND' USING ERRCODE = 'P0002';
    END IF;

    UPDATE employee_credentials
       SET revoked_at = clock_timestamp()
     WHERE restaurant_id = p_restaurant_id
       AND id = p_credential_id
       AND credential_type = 'qr_token'
       AND revoked_at IS NULL;

    INSERT INTO audit_logs(
        restaurant_id, actor_membership_id, action, entity_type, entity_id, details
    ) VALUES (
        p_restaurant_id, p_actor_membership_id, 'employee_qr_revoked',
        'employee_credential', p_credential_id,
        jsonb_build_object('employee_id', v_employee_id, 'credential_type', 'qr_token')
    );
    RETURN p_credential_id;
END;
$function$;
COMMIT;
