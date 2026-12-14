# ASMOX API v1 — Attendance, Authentication and Daily Operations

Status: design baseline. The C++ core validates bearer-token syntax and session lifecycle facts. Database-backed authentication middleware, employee registration, daily roster HTTP handlers, and other business HTTP handlers are not implemented yet.

## API rules

- Base path: `/api/v1`.
- JSON request and response bodies use UTF-8.
- The server determines current timestamps. Clients must not submit attendance or audit timestamps.
- The server derives restaurant and actor from the authenticated session; client-supplied `restaurant_id`, role, and actor IDs are never authoritative.
- All tenant-owned reads and writes are scoped to the active restaurant.
- Mutating operations use database transactions and stable machine-readable errors.

## Health

- `GET /health` — process liveness.
- `GET /ready` — verifies PostgreSQL connectivity.

## Authentication and employee registration

Accounts use email or phone plus password. Phone/email verification and recovery must be finalized before public account creation is enabled.

- `POST /api/v1/auth/login` — verifies Argon2id password and creates an opaque 256-bit bearer token; only its SHA-256 digest is stored.
- `POST /api/v1/auth/select-restaurant` — binds the session to an active membership belonging to the user.
- `GET /api/v1/me` — returns authenticated user and membership context.
- `POST /api/v1/auth/logout` — immediately revokes the session.

Session tokens are opaque random values, not JWTs. Check expiry, revocation, user and membership activity on every request. Session lifetime, idle timeout, recovery and phone OTP provider remain production decisions.

### Employee job-position profiles

At registration an employee selects their requested job position:

| Code | Display name |
|---|---|
| `runner` | Ranner |
| `waiter` | Ofitsiant |
| `bar` | Bar |
| `pass` | Razdacha |
| `steak` | Steyk |
| `grill` | Mangal |
| `salad` | Salatchi |

The selected profile is pending until an active owner/manager approves it. An employee cannot approve their own profile or grant themselves privileged system roles. One employee identity can have multiple separate position profiles, while attendance and payroll remain attached to the shared employee identity. Position-specific data must be validated against strict server-side schemas.

### Manager-controlled daily position assignment

Every restaurant-local work date has one daily roster. The manager independently creates and controls that day's allocations. The manager chooses, for each employee:
- the employee's already-approved job profile (for example waiter or runner);
- the work area (for example 1-zal, 2-zal, 3-zal, bar, razdacha, steak or grill station);
- an optional numbered place within that job and area (for example waiter #1, #2, #3 in 1-zal);
- an optional operational note.

The work-area catalog is restaurant-specific and maintained by an active owner/manager. It can be adapted to the restaurant's actual halls and stations. The database prevents two people from occupying the same numbered slot for the same position, area and date. An employee receives at most one daily assignment in a roster; if split shifts or multiple simultaneous roles are later required, that policy must be explicitly designed rather than silently creating conflicting assignments.

The manager can prepare a roster as a draft, publish it for staff to see, make later changes while it remains open, and close it when the day is finalized. Only an active owner/manager can create, publish, edit or close rosters and their assignments. Employees cannot choose, move, or approve their own daily positions. Every assignment create/update/delete is written to append-only history with the responsible manager and old/new values.

- `GET /api/v1/manager/daily-rosters/{work_date}` — owner/manager reads the roster and staff allocations for a date.
- `PUT /api/v1/manager/daily-rosters/{work_date}` — owner/manager creates or updates the draft/published roster and its complete assignment list in one transaction. The server validates each employee, approved position profile, work area, numbered slot and tenant membership; never trusts a client-supplied manager ID.
- `POST /api/v1/manager/daily-rosters/{work_date}/publish` — owner/manager publishes the roster.
- `POST /api/v1/manager/daily-rosters/{work_date}/close` — owner/manager closes the finalized roster.
- `GET /api/v1/me/daily-assignment` — employee sees only their own assignment for the restaurant-local date.

The database foundation is `database/migrations/006_daily_manager_assignments.sql`. These HTTP handlers and manager/employee screens are not implemented yet.

## Attendance

- `POST /api/v1/attendance/scan/resolve` — guard-authorized scanner submits a QR token and receives a short-lived challenge and intended action.
- `POST /api/v1/attendance/scan/confirm` — trusted API verifies the employee PIN with Argon2id, then calls the atomic PostgreSQL scan function. Raw PINs and QR tokens are never logged or stored.
- `GET /api/v1/attendance/my` — employee's own attendance only.
- `GET /api/v1/employees/{employee_id}/attendance` — owner/manager view within the active restaurant.
- `POST /api/v1/attendance/{session_id}/reviews` — reports an exception; guard cannot change timestamps or pay rates.
- `POST /api/v1/attendance/{session_id}/adjustments` — requests a correction with a reason.
- `POST /api/v1/attendance/adjustments/{adjustment_id}/decision` — authorized approval/rejection; original events remain immutable.

## Authorization baseline

| Capability | Owner | Manager | Guard | Employee |
|---|---:|---:|---:|---:|
| View all employees | Yes | Yes | Limited | No |
| View own attendance | Yes | Yes | Yes | Yes |
| View restaurant attendance | Yes | Yes | Operational | No |
| Operate QR scanner | System workflow | System workflow | Yes | No |
| Manage daily rosters and floor assignments | Yes | Yes | No | No |
| View own daily assignment | Yes | Yes | Yes | Yes |
| Change hourly pay rate | Yes | No by default | No | No |
| Report attendance exception | Yes | Yes | Yes | Yes |
| View payroll summaries | Yes | Yes | No | Own only |

Role permissions must be enforced server-side for every request. Hiding a button in the frontend is not authorization.

## Security and audit invariants

- QR tokens are random high-entropy secrets; store only SHA-256 digest. PINs/passwords use Argon2id.
- Attendance timestamps are generated by server/database clock.
- Attendance events and audit history are append-only.
- Daily assignment changes are append-only historized with actor, timestamp, and old/new values.
- All reads/writes are restaurant-scoped. Composite foreign keys do not replace API authorization.
- Payroll must not include unapproved or incomplete sessions. Break pay, overtime, rounding and final payroll approval remain undecided.
