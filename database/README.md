# Database

## Initial schema

The initial schema was previously validated in PostgreSQL 16 CI. The workflow now applies both migrations and runs the corresponding smoke tests; the newly added scan-challenge migration is awaiting its first CI result. See the [database workflow](../.github/workflows/database.yml).

Apply migrations in order: `001_initial_schema.sql`, `002_scan_challenges.sql`, then `003_atomic_scan_workflow.sql` to a new PostgreSQL 15+ database.

The migration creates the initial ASMOX attendance and hourly-payroll data model:
- tenant isolation through `restaurant_id` and composite foreign keys;
- global users with restaurant-scoped memberships and roles;
- employee records that can exist before an employee login is created;
- revocable QR/PIN credential hashes (raw secrets must never be stored);
- short-lived, single-use scan challenges bound to restaurant, employee, credential, guard membership, and scanner-session hash;
- database functions that issue challenges and atomically record QR clock-in/clock-out sessions and immutable events;
- recurring weekly schedules and date-specific flexible assignments;
- attendance sessions, event history, reviews, and approved correction requests;
- effective-dated hourly pay rates and payroll snapshots;
- audit records.

## Important implementation requirements

1. The API derives the active restaurant and actor from the authenticated session. Never trust a client-supplied `restaurant_id`, role, employee ID, or event timestamp without authorization and validation.
2. Generate attendance timestamps on the server using the database/server clock. Store as `timestamptz`; display using the restaurant's configured IANA timezone.
3. Perform clock-in/out in a database transaction. The partial unique index prevents more than one open session per employee; handle a uniqueness conflict as a rejected duplicate clock-in.
4. Insert attendance events in the same transaction as the session change. Application permissions should prevent UPDATE/DELETE on attendance event and audit history tables.
5. QR values must be high-entropy random tokens. Store only a cryptographic hash; rotate/revoke credentials. Require an additional employee identity check (such as PIN) and rate-limit failed attempts. Scan challenges must be short-lived and consumed atomically once. The trusted API must verify the employee PIN with Argon2id before calling `confirm_attendance_scan`; never expose direct database access to clients.
6. The migration revokes PUBLIC execution on the scanner functions. Create a dedicated least-privilege backend database role and explicitly grant it only the required function execution and table privileges; never connect as the database owner in production.
6. All reads and writes must be tenant-scoped. Composite foreign keys prevent cross-restaurant references, but they do not replace API authorization or row-level security.
7. Do not calculate payroll from unapproved or incomplete sessions. Keep exact minutes in the source data and snapshot the rate and calculation version in payroll entries.
8. Break pay, overtime premiums, payroll rounding, and final approval policy are intentionally not guessed in this schema; confirm them before implementing payroll calculations.

## Migration discipline

Treat an applied migration as immutable. Add a new numbered migration for future changes. Back up production data before applying schema changes.
