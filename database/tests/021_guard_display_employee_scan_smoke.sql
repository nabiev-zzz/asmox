BEGIN;

DO $test$
BEGIN
    IF to_regclass('public.guard_attendance_qr_sessions') IS NULL THEN
        RAISE EXCEPTION 'guard_attendance_qr_sessions table is missing';
    END IF;
    IF to_regclass('public.guard_attendance_qr_scans') IS NULL THEN
        RAISE EXCEPTION 'guard_attendance_qr_scans table is missing';
    END IF;
    IF to_regprocedure('public.issue_guard_attendance_qr(uuid,uuid,character)') IS NULL THEN
        RAISE EXCEPTION 'issue_guard_attendance_qr function is missing';
    END IF;
    IF to_regprocedure('public.record_employee_guard_qr_scan(uuid,uuid,character)') IS NULL THEN
        RAISE EXCEPTION 'record_employee_guard_qr_scan function is missing';
    END IF;
    IF NOT EXISTS (
        SELECT 1 FROM pg_indexes
         WHERE schemaname = 'public'
           AND indexname = 'guard_attendance_qr_one_current_per_restaurant'
    ) THEN
        RAISE EXCEPTION 'one-current-QR-per-restaurant index is missing';
    END IF;
    IF NOT EXISTS (
        SELECT 1 FROM pg_indexes
         WHERE schemaname = 'public'
           AND indexname = 'guard_attendance_qr_scans_qr_session_id_employee_id_key'
    ) THEN
        RAISE EXCEPTION 'duplicate employee scan protection is missing';
    END IF;
END;
$test$;

ROLLBACK;
