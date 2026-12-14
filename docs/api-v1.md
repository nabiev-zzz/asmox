# ASMOX API v1 — Attendance and Authentication Contract

Status: design baseline. The C++ core now validates bearer-token syntax and evaluates session lifecycle facts. Database-backed authentication middleware and HTTP handlers are not implemented yet.

## API rules

- Base path: `/api/v1`.
- JSON request and response bodies use UTF-8.
- The server determines the current time. Clients must not submit attendance timestamps.
- The server derives the active restaurant and actor from the authenticated session. A client-provided `restaurant_id` is never authoritative.
- IDs are UUIDs. All tenant-owned reads and writes are scoped to the active restaurant.
- Mutating attendance requests run in a database transaction.
- Return stable machine-readable error codes; do not expose SQL errors, secrets, hashes, or stack traces.

## Health

- `GET /health` — process liveness; no database guarantee.
- `GET /ready` — readiness; verifies PostgreSQL connectivity.

## Authentication and employee registration

The initial account credential contract is an email address or phone number plus a password. The phone/email verification and recovery channel must be finalized before public account creation is enabled.

- `POST /api/v1/auth/login` — verifies the account password using Argon2id and creates an opaque 256-bit bearer session token. The raw token is returned once; only its SHA-256 digest is stored.
- `POST /api/v1/auth/select-restaurant` — binds the authenticated session to one active restaurant membership after verifying that it belongs to the user and is active. A session with multiple memberships must explicitly select one before tenant-scoped operations.
- `GET /api/v1/me` — returns the authenticated user and active membership; before selection it may return the user's available memberships.
- `POST /api/v1/auth/logout` — revokes the current session immediately.

Use `Authorization: Bearer <session_token>` for protected routes. The backend rejects malformed bearer tokens before attempting a database lookup. Session-state evaluation must reject missing, revoked, expired, inactive-user, inactive-membership, and inactive-restaurant sessions. A session without a selected restaurant is valid only for endpoints that explicitly allow pre-selection; tenant-scoped operations must require an active membership. Session tokens are opaque random values, not self-contained JWTs. This allows immediate revocation and avoids trusting client-held role claims. Store only the SHA-256 token digest in `auth_sessions`; compare the digest on each authenticated request. Enforce expiry, user active state, session revocation, and active membership on every request. Never log the bearer token or password.

Session lifetime, idle timeout, account recovery, phone OTP provider, and password reset policy remain production decisions. Do not enable public sign-up until verification and abuse controls are in place.

### Employee job-position profiles

During employee registration, the employee selects their job position. The initial position catalog is:

| Code | Display name |
|---|---|
| `runner` | Ranner |
| `waiter` | Ofitsiant |
| `bar` | Bar |
| `pass` | Razdacha |
| `steak` | Steyk |
| `grill` | Mangal |
| `salad` | Salatchi |

“Runner” and “ranner” are one position, not two different positions. The selected profile is created with `pending` status. An owner or authorized manager must approve it before the employee is treated as active in that position. An employee cannot approve their own position or grant themselves owner, manager, or guard permissions.

Each employee has one shared identity, attendance history, schedule and payroll identity, but every assigned job position has its own independent profile row and role-specific `profile_data`. This supports one person having multiple restaurant jobs without duplicating their employee account or attendance/pay records. A unique constraint prevents duplicate profiles for the same employee and position. The API must validate `profile_data` against a strict schema for the selected position; never accept arbitrary permission fields from it.

The database foundation is in `database/migrations/005_employee_position_profiles.sql`. The employee registration HTTP flow and role-specific profile screens are not implemented yet.

## Shared scanner and employee credentials

The provisional attendance flow is guard-operated scanning on a restaurant-owned/shared device. The employee presents their personal QR and enters their PIN themselves on that device. The UI must show the intended action (clock-in or clock-out) and ask the employee to confirm before submission. The server, not the client, determines the action from the employee's current session state.

- `POST /api/v1/attendance/scan/resolve` — guard-authorized scanner submits `qr_token`; returns a short-lived, opaque scan challenge and the intended action. It must not return private employee data beyond the minimum display name needed for identity confirmation.
- `POST /api/v1/attendance/scan/confirm` — submits the challenge and employee-entered `pin`; the trusted API verifies the PIN using Argon2id before calling the database's `confirm_attendance_scan` function. That function consumes the challenge once and records the server-timestamped session/event atomically. The raw PIN is never sent to PostgreSQL or logged.
- `POST /api/v1/employees/{employee_id}/credentials/qr/rotate` — owner/authorized manager revokes the old QR credential and issues a new random token. Show the raw token only once.
- `POST /api/v1/employees/{employee_id}/credentials/pin/reset` — authorized reset flow; employee sets the new PIN privately. Staff must not be able to read the PIN.

The scan challenge must be short-lived, single-use, bound to the restaurant, employee, scanner session, and intended action. Do not put employee IDs, names, phone numbers, or other personal data inside the QR payload. QR values must be cryptographically random and stored only as a SHA-256 digest. PINs must be stored using Argon2id (or an equivalent approved password hash) with per-credential salt. Never log raw QR tokens, PINs, or challenge secrets.

## Employee attendance

- `GET /api/v1/attendance/my` — employee's own attendance only.
- `GET /api/v1/employees/{employee_id}/attendance` — owner/manager view, subject to restaurant scope.

## Guard review and corrections

- `POST /api/v1/attendance/{session_id}/reviews` — guard reports identity check or an exception. The guard cannot alter timestamps, pay rates, or approve payroll.
- `POST /api/v1/attendance/{session_id}/adjustments` — authorized actor requests a correction with a reason.
- `POST /api/v1/attendance/adjustments/{adjustment_id}/decision` — authorized approver accepts or rejects a correction. The original attendance events remain unchanged.

## Authorization baseline

| Capability | Owner | Manager | Guard | Employee |
|---|---:|---:|---:|---:|
| View all employees in restaurant | Yes | Yes | Limited | No |
| View own attendance | Yes | Yes | Yes | Yes |
| View restaurant attendance | Yes | Yes | Operational view | No |
| Record QR attendance | System workflow | System workflow | May operate scanner | Self-service |
| Report an exception | Yes | Yes | Yes | Yes |
| Change hourly pay rate | Yes | No by default | No | No |
| Approve attendance correction | Yes | Configurable | No | No |
| View payroll summaries | Yes | Yes | No | Own only |

Role permissions must be enforced on the server for every request. Hiding a button in the frontend is not authorization.

## Attendance transaction invariants

1. A valid clock-in creates one session and one `clock_in` event in the same transaction.
2. A valid clock-out closes the active session and creates one `clock_out` event in the same transaction.
3. The partial unique index is the final concurrency guard against duplicate open sessions.
4. Credential validation includes revocation and expiry checks. QR token values are high-entropy random secrets; PINs require a slow password hash (Argon2id or an equivalent approved password-hashing algorithm), not plain SHA-256.
5. Failed credential attempts are rate-limited and security-logged without storing submitted secrets.
6. Missing clock-outs become review exceptions. The server never invents an end time.
7. Original attendance events are append-only. Corrections are separately requested, approved, and audited.

## Error response shape

```json
{
  "error": {
    "code": "UNAUTHENTICATED",
    "message": "Authentication is required."
  }
}
```

Initial error codes:
- `UNAUTHENTICATED`
- `FORBIDDEN`
- `INVALID_CREDENTIAL`
- `SESSION_EXPIRED`
- `SESSION_REVOKED`
- `RESTAURANT_MEMBERSHIP_REQUIRED`
- `INVALID_RESTAURANT_MEMBERSHIP`
- `CREDENTIAL_REVOKED`
- `CREDENTIAL_EXPIRED`
- `ATTENDANCE_SESSION_ALREADY_OPEN`
- `ATTENDANCE_SESSION_NOT_OPEN`
- `ATTENDANCE_SESSION_NEEDS_REVIEW`
- `RESOURCE_NOT_FOUND`
- `VALIDATION_ERROR`
- `RATE_LIMITED`
- `SCANNER_NOT_AUTHORIZED`
- `SCAN_CHALLENGE_INVALID`
- `SCAN_CHALLENGE_USED`
- `SCAN_CHALLENGE_EXPIRED`
- `ATTENDANCE_STATE_CHANGED`

## Decisions still required before production

- Phone verification and account recovery provider/process.
- Session lifetime and idle timeout.
- Whether the guard scans the employee's QR on a shared device, or the employee scans a restaurant QR on their own phone.
- Whether a PIN is entered by the employee or checked by the guard.
- Break treatment, overtime rules, rounding, and final payroll approval.
