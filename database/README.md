# Database

## Migrations

Apply migrations in numeric order to a new PostgreSQL 15+ database:

1. `001_initial_schema.sql`
2. `002_scan_challenges.sql`
3. `003_atomic_scan_workflow.sql`
4. `004_auth_sessions.sql`
5. `005_employee_position_profiles.sql`
6. `006_daily_manager_assignments.sql`
7. `007_work_area_multi_staff.sql`
8. `008_daily_employee_off_status.sql`
9. `009_daily_employee_status_immutable.sql`
10. `010_atomic_employee_day_status.sql`
11. `011_grant_daily_status_function.sql`
12. `012_atomic_daily_roster_assignments.sql`
13. `013_off_removes_daily_assignment.sql`
14. `014_assignment_audit_reassignment.sql`
15. `015_work_area_catalog_guards.sql`
16. `016_employee_position_profile_history.sql`
17. `017_reapply_rejected_position_profile.sql`
18. `018_employee_invitations.sql`
19. `019_attendance_credentials_and_pin_lockout.sql`
20. `020_attendance_respects_off_days.sql`
21. `021_manager_attendance_decisions.sql`
22. `022_allow_qr_clockout_transition.sql`
23. `023_attendance_adjustment_integrity.sql`
24. `024_apply_attendance_adjustments.sql`
25. `025_guard_only_qr_management.sql`
26. `026_guard_only_qr_scanning.sql`
27. `027_guard_qr_revocation.sql`
28. `028_restaurant_directory.sql`
29. `029_owner_role_invitations.sql`
30. `030_guard_daily_report_archive.sql`
31. `031_guard_display_employee_scan.sql`
32. `032_employee_employment_lifecycle.sql`

The PostgreSQL 16 CI workflow applies all migrations and runs their smoke tests.

## Data model

- Restaurant-scoped users, memberships, employees, schedules and attendance.
- Employee job-role profiles, pending until owner/manager approval.
- Employee employment lifecycle: active, paused, terminated and rehired; reasoned changes are append-only in employment history, and termination revokes restaurant membership sessions/credentials while preserving attendance history.
- Confirmed initial job roles: runner and waiter. Additional job titles must be confirmed.
- Restaurant-configurable work areas/stations: Mangal, Bar, Salat, Razdacha, halls and other stations.
- One daily roster per restaurant-local work date, controlled by an active owner/manager.
- Manager assigns daily work areas only to runner and waiter employees; other job roles are outside the manager's daily station-allocation workflow.
- Manager sets each employee's day status to `active` or `off` for each restaurant-local date. `off` is a day-specific rest status, not a change to employment status; returning to work is recorded as `active`.
- Any number of employees can share the same work area on the same date; no numbered station slot or one-person capacity limit.
- One daily assignment per employee per roster.
- Draft, published and closed roster states.
- Append-only history for each assignment create/update/delete, including manager identity and old/new values.
- Append-only history for daily `active`/`off` status changes; status rows cannot be deleted.
- Short-lived Guard-displayed QR sessions, employee-side authenticated scanning, duplicate-scan prevention and atomic attendance workflows.
- Immutable Guard daily-report archive stored in the cloud database; reports are not automatically sent to the Manager.
- Effective-dated pay rates, payroll snapshots and audit records.

## Important implementation requirements

1. Derive restaurant and actor from authenticated session; never trust client-supplied restaurant or manager IDs.
2. All tenant-owned reads and writes must be restaurant-scoped.
3. Only active owners/managers may manage work areas, create/edit/publish/close daily rosters or assign employees.
4. Only runner and waiter profiles may receive daily work-area assignments. Other employee roles are not assigned by the manager's daily station roster.
5. Employees cannot self-assign or modify their daily work area or day status. They can read only their own daily assignment and status.
6. Only approved active runner/waiter job-role profiles can be assigned to a daily work-area roster.
7. Work areas are not job titles. Multiple employees may share one station; do not introduce a hidden single-person capacity.
8. Daily work dates use the restaurant's configured IANA timezone; timestamps use server/database clock.
9. Assignment and day-status changes are recorded in append-only history.
10. Attendance timestamps are generated server-side; QR tokens are stored only as hashes; PINs use Argon2id.
11. Do not calculate payroll from unapproved or incomplete sessions. Break pay, overtime, rounding and approval policy require explicit product decisions.

Treat applied migrations as immutable. Add a new numbered migration for future changes.

## Application database role

Migration 011 creates the non-login role `asmox_app`, revokes function execution from `PUBLIC`, and grants the guarded daily-status function to `asmox_app`. Provision the actual login role separately, then grant it membership with `GRANT asmox_app TO your_application_login_role;`. Never grant this function to `PUBLIC` or expose database credentials to clients.
