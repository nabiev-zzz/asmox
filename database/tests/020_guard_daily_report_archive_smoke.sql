BEGIN;

DO $test$
BEGIN
    IF to_regclass('public.guard_daily_reports') IS NULL THEN
        RAISE EXCEPTION 'guard_daily_reports table is missing';
    END IF;
    IF NOT EXISTS (
        SELECT 1 FROM pg_trigger
         WHERE tgrelid = 'public.guard_daily_reports'::regclass
           AND tgname = 'guard_daily_reports_immutable'
           AND NOT tgisinternal
    ) THEN
        RAISE EXCEPTION 'guard daily report immutability trigger is missing';
    END IF;
    IF NOT EXISTS (
        SELECT 1 FROM pg_indexes
         WHERE schemaname = 'public'
           AND tablename = 'guard_daily_reports'
           AND indexname = 'guard_daily_reports_one_per_day'
    ) THEN
        RAISE EXCEPTION 'one-report-per-restaurant-day constraint is missing';
    END IF;
END;
$test$;

ROLLBACK;
