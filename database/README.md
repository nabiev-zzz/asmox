# Database

## Migrations

Apply migrations in numeric order to a new PostgreSQL 15+ database:

1. `001_initial_schema.sql`
2. `002_scan_challenges.sql`
3. `003_atomic_scan_workflow.sql`
4. `004_auth_sessions.sql`
5. `005_employee_position_profiles.sql`
6. `006_daily_manager_assignments.sql`

The PostgreSQL 16 CI workflow applies all migrations and runs their smoke tests.

## Data model

The schema provides:
- tenant isolation through restaurant IDs and composite foreign keys;
- users, restaurant memberships, employees, schedules and attendance;
- separate employee job-position profiles, pending until owner/manager approval;
- restaurant-configurable work areas such as dining halls, bar and kitchen stations;
- one daily roster per restaurant-local work date, controlled by an active owner/manager;
- manager-selected employee, approved position profile, work area and optional numbered station;
- draft, published and closed roster states;
- uniqueness protection against double-booking a numbered position slot;
- append-only history for each daily assignment create/update/delete, including manager identity and old/new values;
- QR/PIN credentials, single-use scan challenges and atomic attendance workflows;
- effective-dated pay rates, payroll snapshots and audit records.

## Important implementation requirements

1. Derive restaurant and actor from authenticated session; never trust client-supplied restaurant or manager IDs.
2. All tenant-owned reads and writes must be restaurant-scoped.
3. Only active owners/managers may manage work areas, create/edit/publish/close daily rosters or assign employees.
4. Employees cannot self-assign or modify their daily position. They can read only their own daily assignment.
5. Only approved active employee-position profiles can be assigned to a daily roster.
6. Daily work dates use the restaurant's configured IANA timezone; timestamps use server/database clock.
7. Assignment changes are recorded in append-only history.
8. Attendance timestamps are generated server-side; QR tokens are stored only as hashes; PINs use Argon2id.
9. Do not calculate payroll from unapproved or incomplete sessions. Break pay, overtime, rounding and approval policy require explicit product decisions.

Treat applied migrations as immutable. Add a new numbered migration for future changes.
