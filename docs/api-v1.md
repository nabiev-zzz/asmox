# ASMOX API v1 — Attendance Contract

Status: design baseline. Authentication transport and production deployment configuration are not implemented yet.

## API rules

- Base path: `/api/v1`.
- JSON request and response bodies use UTF-8.
- The server determines the current time. Clients must not submit attendance timestamps.
- The server derives the active restaurant and actor from the authenticated identity. A client-provided `restaurant_id` is never authoritative.
- IDs are UUIDs. All tenant-owned reads and writes are scoped to the active restaurant.
- Mutating attendance requests run in a database transaction.
- Return stable machine-readable error codes; do not expose SQL errors, secrets, hashes, or stack traces.

## Initial endpoints

### Health

- `GET /health` — process liveness; no database guarantee.
- `GET /ready` — readiness; must verify required dependencies before returning ready.

### Identity

- `GET /api/v1/me` — authenticated user and active restaurant membership.
- `POST /api/v1/auth/logout` — revoke the current session/token.

Login and session issuance are intentionally not specified until the account recovery and phone-verification policy is chosen.

### Shared scanner and employee credentials

The provisional attendance flow is guard-operated scanning on a restaurant-owned/shared device. The employee presents their personal QR and enters their PIN themselves on that device. The UI must show the intended action (clock-in or clock-out) and ask the employee to confirm before submission. The server, not the client, determines the action from the employee's current session state.

- `POST /api/v1/attendance/scan/resolve` — guard-authorized scanner submits `qr_token`; returns a short-lived, opaque scan challenge and the intended action. It must not return private employee data beyond the minimum display name needed for identity confirmation.
- `POST /api/v1/attendance/scan/confirm` — submits the challenge and employee-entered `pin`; the trusted API verifies the PIN using Argon2id before calling the database's `confirm_attendance_scan` function. That function consumes the challenge once and records the server-timestamped session/event atomically. The raw PIN is never sent to PostgreSQL or logged.
- `POST /api/v1/employees/{employee_id}/credentials/qr/rotate` — owner/authorized manager revokes the old QR credential and issues a new random token. Show the raw token only once.
- `POST /api/v1/employees/{employee_id}/credentials/pin/reset` — authorized reset flow; employee sets the new PIN privately. Staff must not be able to read the PIN.

The scan challenge must be short-lived, single-use, bound to the restaurant, employee, scanner session, and intended action. Do not put employee IDs, names, phone numbers, or other personal data inside the QR payload. QR values must be cryptographically random and stored only as a SHA-256 digest. PINs must be stored using Argon2id (or an equivalent approved password hash) with per-credential salt. Never log raw QR tokens, PINs, or challenge secrets.

### Employee attendance

- `POST /api/v1/attendance/clock-in`
  - Input: `qr_token`, `pin`.
  - The server hashes and resolves the QR token, checks it is active and unexpired, validates the PIN, checks employee and restaurant status, then creates an open session and a `clock_in` event atomically.
  - Do not accept an employee ID or timestamp from the client.
- `POST /api/v1/attendance/clock-out`
  - Input: `qr_token`, `pin`.
  - Resolve the credential to the employee on the server. Require exactly one active session. Set the server timestamp and add a `clock_out` event atomically.
  - A missing active session is a conflict; never fabricate a clock-in.
- `GET /api/v1/attendance/my` — employee's own attendance only.
- `GET /api/v1/employees/{employee_id}/attendance` — owner/manager view, subject to restaurant scope.

### Guard review and corrections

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
    "code": "ATTENDANCE_SESSION_ALREADY_OPEN",
    "message": "An active attendance session already exists."
  }
}
```

Initial error codes:
- `UNAUTHENTICATED`
- `FORBIDDEN`
- `INVALID_CREDENTIAL`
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

- Employee account login and recovery (phone OTP, password, or another method).
- Whether the guard scans the employee's QR on a shared device, or the employee scans a restaurant QR on their own phone.
- Whether a PIN is entered by the employee or checked by the guard.
- Break treatment, overtime rules, rounding, and final payroll approval.
