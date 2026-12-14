-- Owner-only Manager/Guard invitation schema smoke test.
DO $$
BEGIN
    IF to_regclass('public.restaurant_role_invitations') IS NULL THEN
        RAISE EXCEPTION 'restaurant_role_invitations table is missing';
    END IF;
    IF NOT EXISTS (
        SELECT 1 FROM pg_indexes
         WHERE schemaname = 'public'
           AND indexname = 'restaurant_role_invitations_one_open_per_phone_uq'
    ) THEN
        RAISE EXCEPTION 'open role invitation uniqueness index is missing';
    END IF;
    IF NOT EXISTS (
        SELECT 1 FROM pg_trigger
         WHERE tgname = 'restaurant_role_invitations_guard'
           AND NOT tgisinternal
    ) THEN
        RAISE EXCEPTION 'role invitation integrity trigger is missing';
    END IF;
END
$$;

SELECT 'Owner role invitation schema smoke test passed.' AS result;
