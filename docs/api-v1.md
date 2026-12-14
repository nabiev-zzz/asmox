# ASMOX API v1 — Attendance, Authentication and Daily Operations

Status: authentication, employee onboarding and employment lifecycle management, job-profile approval, work-area and daily roster APIs, QR/PIN attendance, manager attendance decisions, and employee attendance correction requests with manager review are implemented. Database CI also starts the HTTP server and exercises QR/PIN clock-in and clock-out, employee attendance history, manager daily attendance review and approval, plus attendance correction endpoints against PostgreSQL. Attendance history/review APIs and manager/employee screens are not implemented yet.

## API rules

- Base path: `/api/v1`.
- JSON request and response bodies use UTF-8.
- Server determines current timestamps. Clients must not submit attendance or audit timestamps.
- Restaurant and actor come from the authenticated session, never client-supplied IDs or roles.
- All tenant-owned reads and writes are scoped to the active restaurant.
- Mutations use database transactions and stable machine-readable errors.

## Health

- `GET /health` — process liveness.
- `GET /ready` — verifies PostgreSQL connectivity.

## Authentication and account registration

Restaurant owner self-registration is enabled. The public endpoint always creates the `owner` role server-side; the client cannot choose a role. An active owner/manager can also create an employee record and issue a one-time invitation. The employee activates their account through that invitation, sets a password, and is linked to the restaurant's employee membership. Invitation tokens are random 256-bit secrets; only SHA-256 digests are stored. Tokens expire after 7 days, are single-use, and are returned only once to the manager. The current API returns the token for secure manual sharing; SMS delivery and phone OTP verification are not yet integrated. The invitation token is a bearer credential and must be shared privately.

Manager employee onboarding endpoints (implemented):
- `POST /api/v1/manager/employees` — accepts `{ "employee_code": "EMP-001", "full_name": "Ali Valiyev", "phone": "+998901234567" }`; creates an active employee record and one-time invitation. Returns employee data, invitation ID, raw invitation token and expiry. Only active owner/manager sessions can create employees.
- `GET /api/v1/manager/employee-invitations` — lists invitations in the selected restaurant with `pending`, `accepted`, `revoked` or `expired` state. Token values and hashes are never returned.
- `PATCH /api/v1/manager/employee-invitations` — accepts `{ "invitation_id": "uuid" }`; revokes a pending invitation. Accepted invitations cannot be revoked.
- `GET /api/v1/manager/employees` — lists all employee records for the authenticated restaurant, including active, paused and terminated staff, with invitation/account status.
- `PATCH /api/v1/manager/employees/status` — accepts `{ "employee_id": "uuid", "status": "paused", "reason": "temporary_leave", "note": "optional" }`; allowed statuses are `active`, `paused`, `terminated`. Termination reasons: `resigned`, `dismissed`, `contract_ended`, `mutual_agreement`, `no_show`, `disciplinary`, `other`. Paused reasons: `temporary_leave`, `disciplinary`, `other`; reactivation requires `reason: "rehired"`. The manager's restaurant and identity are derived from the authenticated session. Pausing/termination disables that restaurant membership and revokes its sessions, active employee credentials and pending invitations. Historical attendance is preserved. An employee with an open attendance session cannot be paused or terminated until the shift is closed. Each change is written to `employee_employment_history` and `audit_logs`.
- `POST /api/v1/auth/accept-employee-invitation` — accepts `{ "token": "...", "password": "at-least-12-characters" }`; creates the user, employee membership and authenticated session atomically. The employee's display name and phone come from the manager-created employee record. The token cannot be reused.
- `GET /api/v1/me/available-position-roles` — returns the active job-role catalog for the authenticated employee. Current active selectable roles are Runner and Ofitsiant; Bar, Razdacha, Mangal and Salat are work areas, not job titles.
- After activation, the employee submits their role through `POST /api/v1/me/position-profiles`; the role remains pending until manager approval. The employee does not choose their work area.

Account credentials use Argon2id password hashing and opaque server-side sessions. Phone OTP, SMS delivery, password recovery and account transfer for an already registered phone remain future work.

Employee self-registration endpoints (implemented):
- `GET /api/v1/restaurants?q=<text>` — public searchable directory of active restaurants and imported dining venues (up to 1,000 results). Search is case-insensitive across name, region, district and address. Imported OpenStreetMap entries are marked `is_claimed=false` until an owner claims them. The directory snapshot is built from the Uzbekistan Geofabrik extract and is included in the API image at startup.
- `POST /api/v1/auth/register-employee` — accepts `{ "full_name": "...", "phone": "...", "email": "...", "password": "...", "restaurant_id": "uuid" }`. The server verifies that the selected restaurant is active, creates the user, an `employee` membership and an employee record with a generated employee code, and issues a session atomically. The role is fixed server-side; client-supplied role fields are ignored. The employee's initial Runner job profile is submitted by the web client and remains pending until manager approval.
- Employee self-registration does not create a manager or guard membership. Contact ownership verification is not yet integrated and must be added before relying on phone/email as verified identity.

Owner registration endpoint (implemented):
- `POST /api/v1/auth/register-owner` — accepts `{ "full_name": "...", "restaurant_name": "...", "phone": "...", "email": "...", "password": "..." }`. At least one of phone or email is required; password must be 12–128 characters. A single PostgreSQL statement atomically creates the user, restaurant, `owner` membership and initial session. The role is hard-coded server-side and is never accepted from the request. Duplicate phone/email values are rejected by database uniqueness constraints.
- The current first-release flow does not yet send phone OTP or email verification. Contact ownership verification and business/restaurant verification must be added before treating these accounts as fully verified in production.

Owner-controlled Manager and Guard appointments (implemented):
- `POST /api/v1/owner/role-invitations` — accepts { "phone": "+998901234567", "role": "manager" | "guard" }. Only an active Owner session can create an invitation. The server fixes the invited role; client input cannot create another Owner or Employee. The invitation expires after 7 days and returns a one-time token for private sharing.
- `GET /api/v1/owner/role-invitations` — returns active Manager/Guard memberships and invitation states for the Owner's restaurant. Raw invitation tokens and token hashes are never returned.
- `PATCH /api/v1/owner/role-invitations` — accepts { "invitation_id": "uuid" } and revokes an open invitation. Accepted invitations cannot be revoked.
- `POST /api/v1/auth/accept-role-invitation` — accepts { "token": "...", "full_name": "...", "password": "at-least-12-characters" }. The invited role and phone come from the stored invitation, not the request. It creates the user, Manager/Guard membership and session atomically. Tokens are single-use.
- Existing phone accounts cannot be invited through this first-release flow; account linking is a later feature. The invite URL/token is manually shared by the Owner; SMS delivery and phone OTP verification are not integrated yet.
- Manager and Guard roles cannot create or view these invitations. Manager retains daily restaurant operations; Guard remains restricted to QR attendance.

- `POST /api/v1/auth/login` — accepts `{ "identifier": "email-or-phone", "password": "..." }`, verifies Argon2id password and creates an opaque 256-bit bearer token; only its SHA-256 digest is stored. Default session lifetime is 24 hours; configure `ASMOX_SESSION_TTL_SECONDS` between 300 and 2592000 seconds. The response includes the active restaurant memberships so the client can present a restaurant selector.
- `POST /api/v1/auth/select-restaurant` — accepts `{ "restaurant_id": "uuid" }` and binds the session to an active membership belonging to the user.
- `GET /api/v1/me` — returns authenticated user and membership context.
- `POST /api/v1/auth/logout` — immediately revokes the session.

Session tokens are opaque random values, not JWTs. The login response lists active restaurant memberships. The implemented `/api/v1/me` route checks expiry, revocation, user and selected membership/restaurant activity. Logout immediately revokes the session. Idle timeout, recovery and phone OTP provider remain production decisions.

### Employee job roles and profiles

The employee chooses a job role from the active role catalog. The confirmed selectable roles currently include `runner` (Ranner) and `waiter` (Ofitsiant). Work areas such as Mangal, Bar, Salat and Razdacha are not job titles. Other employee roles are not part of the manager's daily work-area assignment flow. A selected job profile remains pending until an active owner/manager approves it. Attendance and payroll remain attached to the shared employee identity.

Employee profile endpoints (implemented for an already provisioned employee account):
- `GET /api/v1/me/position-profiles` — returns only the authenticated employee's own submitted, approved and rejected job-role profiles.
- `POST /api/v1/me/position-profiles` — accepts `{ "position_code": "runner", "profile_data": {} }`; creates a pending request. The restaurant, employee and membership are derived from the session. The employee cannot self-approve.
- If a request is rejected, the employee can submit the same job role again. Previous submissions and decisions remain in immutable history. A role cannot have more than one pending or active profile for the same employee.


Manager approval endpoints (implemented):
- `GET /api/v1/manager/position-approvals` — lists pending position-profile requests for the authenticated restaurant, including employee identity, selected role and submitted profile data.
- `PATCH /api/v1/manager/position-approvals` — accepts `{ "profile_id": "uuid", "decision": "approve" }` or `{ "profile_id": "uuid", "decision": "reject", "reason": "..." }`. Rejection requires a reason of at least 3 characters. Only a pending profile can receive one decision.
- Every submission and manager decision is recorded in append-only `employee_position_profile_history`. Submitted profile details cannot be edited after submission and a decision cannot be overwritten.
- Both endpoints require an active owner/manager session and are restaurant-scoped.


### Work areas and manager-controlled daily assignment

A work area is a station/location where work is performed, not a job title. Examples include:
- Mangal
- Bar
- Salat
- Razdacha
- 1-zal, 2-zal, 3-zal
- other restaurant-defined halls or stations.

The restaurant's owner/manager maintains its work-area catalog. Every restaurant-local work date has one daily roster.

Work-area catalog endpoints (implemented):
- `GET /api/v1/manager/work-areas` — lists active work areas. Add `?include_inactive=true` to include disabled entries.
- `POST /api/v1/manager/work-areas` — accepts `{ "code": "third-hall", "name": "3-zal" }`; code is a stable lowercase identifier using letters, digits, hyphens or underscores.
- `PATCH /api/v1/manager/work-areas` — accepts `{ "work_area_id": "uuid", "name": "3-zal (yangilangan)", "is_active": false }`; updates the display name and active state. Deactivation is soft; historical assignments remain. Work-area codes cannot be renamed.
- All endpoints derive restaurant and manager identity from the session. A work area from another restaurant is never returned or updated. Only owner/manager sessions are accepted.
 The manager independently chooses a daily work area only for employees whose approved job role is `waiter` or `runner`:
- the employee's approved waiter/runner job-role profile;
- the work area/station where that employee will work that day;
- an optional operational note.

The manager does not allocate daily work areas to employees in other job roles.

**Many employees can be assigned to the same work area on the same day.** For example, 3–4 employees can all be assigned to Mangal, Bar or Salat. There is no numbered slot or one-person limit for a work area. The database enforces one daily assignment per employee in a roster, but does not limit how many employees share a station.

The manager can prepare a roster as a draft, publish it for staff to see, change allocations and employee day statuses while the roster remains open, and close it when the day is finalized. Only an active owner/manager can create, publish, edit or close rosters and assignments. Employees cannot choose or change their own daily work area. Any number of waiters or runners may share one work area. Every create/update/delete is recorded in append-only history with manager identity and old/new values.

### Daily rest days and availability

For every employee and restaurant-local date, the manager can set a day status of `off` (DAM/OFF) or `active` (FAOLIYATDA/ACTIVE). This is separate from the employee's employment status: an OFF day does not pause or terminate employment and does not count as worked time. When the employee returns, the manager changes that date's status to `active`. Each change is preserved in append-only history; status records cannot be deleted. An employee marked OFF cannot receive a runner/waiter work-area assignment for that date.

- `GET /api/v1/manager/daily-roster?work_date=YYYY-MM-DD` — implemented; returns roster state, active employees, approved job profiles, daily OFF/ACTIVE state, assignments and active work areas for the selected restaurant.
- `PUT /api/v1/manager/daily-roster` — implemented; accepts `{ "work_date": "YYYY-MM-DD", "assignments": [{ "employee_id": "uuid", "position_profile_id": "uuid", "position_code": "runner|waiter", "work_area_id": "uuid", "note": "optional" }] }`. The assignments array is the complete desired list; an empty array clears assignments. A single database function creates/locks the roster and replaces assignments atomically, validates the manager, approved profile, role, work area, OFF status and tenant, and preserves assignment history. Several employees may share one work area.
- `POST /api/v1/manager/daily-roster/publish?work_date=YYYY-MM-DD` — implemented; publishes an existing draft roster using the authenticated manager membership.
- `POST /api/v1/manager/daily-roster/close?work_date=YYYY-MM-DD` — implemented; closes an existing published roster. Invalid state transitions are rejected.
- `GET /api/v1/me/daily-assignment` — employee sees only their own runner/waiter assignment for the restaurant-local date.
- `PUT /api/v1/manager/daily-status` — implemented; accepts `{ "work_date": "YYYY-MM-DD", "employee_id": "uuid", "status": "active|off", "note": "optional" }`. Restaurant and manager membership are derived from the bearer session. The database validates manager authority, employee, roster state and preserves immutable history.
- `PUT /api/v1/manager/daily-rosters/{work_date}/employees/{employee_id}/status` — planned route shape; not yet implemented.
- `GET /api/v1/me/daily-status` — employee sees only their own `ACTIVE`/`OFF` status for the restaurant-local date.

Database foundation: migrations `005_employee_position_profiles.sql` through `023_attendance_adjustment_integrity.sql`. Manager employee creation and single-use invitation issuance, employee invitation acceptance/account activation, employee self-service job-profile submission/read, manager position-approval queue/decision, work-area catalog and daily roster read/save/day-status/publish/close HTTP handlers are implemented. SMS/OTP delivery, attendance history/review APIs and manager/employee screens are not implemented yet.

## Attendance

Guard-displayed QR and employee-side scanning (implemented):
- `POST /api/v1/guard/attendance-qr` — an active Guard creates a restaurant-wide QR session. The raw 256-bit token is returned only to the Guard dashboard and shown as a QR image. It expires after 60 seconds; the dashboard refreshes it every 40 seconds. Issuing a new code revokes the previous active code for that restaurant.
- `POST /api/v1/me/attendance-scan` — an authenticated Employee submits `{ "qr_token": "..." }` after scanning the Guard's screen. The server derives employee and restaurant identity from the Employee session; the client cannot submit another employee's ID. The database chooses `clock_in` or `clock_out` from the current open attendance session and records the exact server timestamp.
- Each Guard QR session can be used once per employee. A duplicate scan by the same employee against the same QR session is rejected. QR token hashes, not raw tokens, are stored.
- `GET /api/v1/guard/attendance?work_date=YYYY-MM-DD` — Guard sees all active employees, their arrival/departure times and current state for the selected restaurant-local day.
- `POST /api/v1/guard/daily-reports/close` and `GET /api/v1/guard/daily-reports` — Guard archives and reads immutable daily snapshots in the cloud database. Reports are not sent to the Manager.
- Clock-out sessions become `pending_approval`; attendance time is not treated as approved payroll time until the Manager reviews it.
- Employees marked `OFF` cannot clock in. Existing open sessions may still be clocked out.
- Legacy `/guard/employee-qr`, `/guard/employee-qr/revoke`, `/me/attendance-pin`, and `/attendance/scan/*` routes return HTTP 410 and are no longer part of the attendance workflow.

Manager attendance monitoring and completed-session decisions (implemented):
- `GET /api/v1/manager/attendance?work_date=YYYY-MM-DD` — returns restaurant-local daily attendance sessions, employee identity, clock-in/out timestamps, elapsed seconds, immutable event timeline, and summary counts for present, currently working, awaiting approval, approved and rejected sessions. Results are scoped to the authenticated restaurant and owner/manager membership.
- `PATCH /api/v1/manager/attendance/decision` — accepts `{ "session_id": "uuid", "decision": "approve" }` or `{ "session_id": "uuid", "decision": "reject", "note": "reason" }`. Rejection requires a reason of at least 3 characters. Only a completed `pending_approval` session can be decided, once.
- Every decision is stored in append-only `attendance_session_decisions` with the manager, timestamp, decision and pre-decision session snapshot. The original attendance events are never edited.
- A rejected session is not treated as approved work time. Payroll calculation/finalization is a separate future workflow.

Attendance correction request and manager review endpoints (implemented):
- `POST /api/v1/attendance/adjustments` — employee submits `{ "session_id": "uuid", "proposed_clock_in": "2026-12-14T08:00:00+05:00", "proposed_clock_out": null, "reason": "Forgot to scan at arrival" }`. At least one proposed timestamp and a reason of 3–1000 characters are required. The session and employee identity are derived from the authenticated employee membership; employees cannot request changes to another employee’s session. Only one pending correction request is allowed per session.
- `GET /api/v1/manager/attendance-adjustments` — owner/manager sees pending requests in the selected restaurant, including employee, original times, proposed times, reason and immutable request history.
- `PATCH /api/v1/manager/attendance-adjustments/decision` — accepts `{ "adjustment_id": "uuid", "decision": "approve", "note": "optional" }` or `{ "adjustment_id": "uuid", "decision": "reject", "note": "reason" }`. Rejection requires a reason of at least 3 characters.
- Approval atomically applies the proposed clock-in/out values to the attendance session (a null proposed value preserves the existing value); rejection leaves the session unchanged. The original QR attendance events are never modified. The adjustment request and decision are preserved in append-only `attendance_adjustment_history`.

Not yet implemented:
- `GET /api/v1/employees/{employee_id}/attendance` — owner/manager view within the active restaurant.
- `POST /api/v1/attendance/{session_id}/reviews` — reports an exception; guard cannot change timestamps or pay rates.


Daily guard report archive (implemented):
- `POST /api/v1/guard/daily-reports/close` — active guard closes the selected restaurant-local day (optional body: `{ "work_date": "YYYY-MM-DD" }`; omitted means today in the restaurant timezone). The server builds the snapshot from employee and attendance records; client-supplied totals or timestamps are never trusted.
- `GET /api/v1/guard/daily-reports` — active guard reads the restaurant's archived daily reports. Optional `work_date=YYYY-MM-DD` filters to one day.
- Each restaurant has one immutable report per local work date. The cloud archive stores the full employee/session snapshot, report timestamp, timezone and totals. Duplicate close requests return the existing report instead of overwriting it. Reports are not automatically sent to the Manager.

## Authorization baseline

| Capability | Owner | Manager | Guard | Employee |
|---|---:|---:|---:|---:|
| View all employees | Yes | Yes | Limited | No |
| View own attendance | Yes | Yes | Yes | Yes |
| View restaurant attendance | Yes | Yes | Operational | No |
| Operate QR scanner | No | No | Yes | No |
| Manage work areas and daily rosters | Yes | Yes | No | No |
| Set employee day status (ACTIVE/OFF) | Yes | Yes | No | No |
| View own daily assignment | Yes | Yes | Yes | Yes |
| Change hourly pay rate | Yes | No by default | No | No |
| Report attendance exception | Yes | Yes | Yes | Yes |
| View payroll summaries | Yes | Yes | No | Own only |

Role permissions must be enforced server-side for every request.

## Security and audit invariants

- QR tokens are random high-entropy secrets; store only SHA-256 digest. PINs/passwords use Argon2id.
- Attendance timestamps are generated by server/database clock.
- Attendance events, audit history, daily assignment history and daily employee status history are append-only.
- All reads/writes are restaurant-scoped. Composite foreign keys do not replace API authorization.
- Payroll must not include unapproved or incomplete sessions. Break pay, overtime, rounding and final payroll approval remain undecided.


### Restaurant directory data source

The nationwide snapshot is generated from the daily Uzbekistan OpenStreetMap extract published by Geofabrik. The scheduled GitHub workflow filters named `restaurant`, `fast_food`, `cafe`, and `food_court` venues and commits a compact JSON snapshot. The API imports/upserts this snapshot into `restaurants` at startup. OSM/Geofabrik data is licensed under ODbL 1.0; display attribution to OpenStreetMap contributors and follow the ODbL when redistributing the database. Coverage depends on what contributors have mapped; the snapshot is not a guarantee of every real-world venue.
