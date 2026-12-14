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

The PostgreSQL 16 CI workflow applies all migrations and runs their smoke tests.

## Data model

- Restaurant-scoped users, memberships, employees, schedules and attendance.
- Employee job-role profiles, pending until owner/manager approval.
- Confirmed initial job roles: runner and waiter. Additional job titles must be confirmed.
- Restaurant-configurable work areas/stations: Mangal, Bar, Salat, Razdacha, halls and other stations.
- One daily roster per restaurant-local work date, controlled by an active owner/manager.
- Manager selects each employee's approved job profile and the work area for that day.
- Any number of employees can share the same work area on the same date; no numbered station slot or one-person capacity limit.
- One daily assignment per employee per roster.
- Draft, published and closed roster states.
- Append-only history for each assignment create/update/delete, including manager identity and old/new values.
- QR/PIN credentials, single-use scan challenges and atomic attendance workflows.
- Effective-dated pay rates, payroll snapshots and audit records.

## Important implementation requirements

1. Derive restaurant and actor from authenticated session; never trust client-supplied restaurant or manager IDs.
2. All tenant-owned reads and writes must be restaurant-scoped.
3. Only active owners/managers may manage work areas, create/edit/publish/close daily rosters or assign employees.
4. Employees cannot self-assign or modify their daily work area. They can read only their own daily assignment.
5. Only approved active employee job-role profiles can be assigned to a daily roster.
6. Work areas are not job titles. Multiple employees may share one station; do not introduce a hidden single-person capacity.
7. Daily work dates use the restaurant's configured IANA timezone; timestamps use server/database clock.
8. Assignment changes are recorded in append-only history.
9. Attendance timestamps are generated server-side; QR tokens are stored only as hashes; PINs use Argon2id.
10. Do not calculate payroll from unapproved or incomplete sessions. Break pay, overtime, rounding and approval policy require explicit product decisions.

Treat applied migrations as immutable. Add a new numbered migration for future changes.
