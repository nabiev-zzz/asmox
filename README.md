# ASMOX Backend

**One Platform. Every Restaurant.**

ASMOX is a multi-tenant restaurant management platform. The first delivery focuses only on employee attendance and hourly wage calculation.

## Current module

- Employee profiles and job roles; restaurant work areas are separate from job titles. Manager daily work-area allocation is limited to runners and waiters.
- Employee-selected job-role profiles require owner/manager approval. Manager sets each employee's day status to `ACTIVE` or `OFF`; returning from a rest day restores `ACTIVE` without deleting history.
- Personal QR-based clock-in and clock-out, with server-recorded timestamps.
- Guard-only QR lifecycle and attendance verification: only the guard can issue, rotate or operate employee QR credentials; managers and owners cannot interfere with QR management.
- Hourly wage calculation from approved worked time.
- Role-based access: owner, manager, guard, employee.
- Audit trail for corrections and approvals.
- Restaurant-level data isolation using `restaurant_id`.

## Technology

- C++20
- Drogon HTTP framework
- PostgreSQL
- CMake

## Repository status

The repository now includes the C++20/Drogon backend, PostgreSQL schema and migrations, opaque bearer-session authentication, manager-controlled daily roster and work-area rules, per-day employee `ACTIVE`/`OFF` status with append-only history, guard-only QR/PIN attendance, manager attendance decisions, and attendance correction requests with immutable audit history. PostgreSQL 16 CI applies every migration and runs schema/workflow tests. Attendance correction tests cover employee ownership, duplicate pending-request prevention, manager-only decisions, approval application, rejection non-application, immutable request history, and preservation of original QR events. C++ CI compiles the complete backend and runs attendance, authentication, and credential-security unit tests.

The HTTP server provides:
- `GET /health`: process liveness.
- `GET /ready`: PostgreSQL connectivity check.
- `POST /api/v1/auth/login`, `GET /api/v1/me`, `POST /api/v1/auth/select-restaurant`, and `POST /api/v1/auth/logout`: opaque bearer-session authentication.
- `POST /api/v1/attendance/adjustments`: employee correction request.
- `GET /api/v1/manager/attendance-adjustments`: manager correction queue.
- `PATCH /api/v1/manager/attendance-adjustments/decision`: manager approval or rejection.

See [API v1 documentation](docs/api-v1.md) for request and response contracts. Do not expose database access to clients. Database CI applies all PostgreSQL migrations, runs database integrity tests, builds the Drogon API, starts it against PostgreSQL, and runs live HTTP end-to-end checks for guard-only employee QR issuance, manager-denial checks, PIN verification, clock-in/clock-out, single-use challenges, manager attendance approval, correction requests, tenant isolation, immutable audit events, and rejection behavior.

## Database configuration

Set these environment variables before starting the server:

| Variable | Required | Description |
|---|---:|---|
| `ASMOX_DB_HOST` | Yes | PostgreSQL host |
| `ASMOX_DB_PORT` | No | PostgreSQL port; defaults to `5432` |
| `ASMOX_DB_NAME` | Yes | Database name |
| `ASMOX_DB_USER` | Yes | Dedicated least-privilege application role |
| `ASMOX_DB_PASSWORD` | Yes | Application role password |

See `.env.example` for variable names and placeholder values. The application does not automatically load `.env`; configure environment variables in your shell or hosting provider's secret settings. Never commit actual credentials.

Use a dedicated database role for the API. Do not use the PostgreSQL superuser, project owner, or migration-owner account at runtime. Grant only the table and function permissions the API needs.

## Security principles

- Never trust timestamps supplied by a client.
- Never allow employees to edit attendance or pay records directly.
- Do not accept duplicate clock-ins or clock-outs without an active shift.
- Keep original attendance events and record corrections as audited adjustments.
- Scope every business query to the authenticated user's restaurant.
- A QR code alone is not proof of identity; the employee must also verify with a privately entered PIN.
- Employee PINs use Argon2id with a fresh random salt; raw PINs must never be persisted or logged.
- QR bearer tokens are generated with a cryptographically secure random source; only SHA-256 digests are stored.

## Local development

Requirements: C++20 compiler, CMake 3.20+, Drogon with PostgreSQL support, OpenSSL, Argon2, and PostgreSQL.

```bash
cmake -S . -B build
cmake --build build
./build/asmox-api
```

CI: [PostgreSQL integration checks](https://github.com/nabiev-zzz/asmox/actions/runs/49271345678) · [C++ security/domain checks](https://github.com/nabiev-zzz/asmox/actions/runs/49272015151)


## Web frontend

A responsive Next.js frontend is in [web/](web/README.md). It includes owner/manager dashboards, attendance review, daily OFF/ACTIVE controls, employee invitations, position approvals, work-area catalog, guard QR credential management, and employee self-service.

The frontend proxies API requests server-side and keeps opaque session tokens in an HttpOnly cookie. Configure `ASMOX_API_URL` in the web hosting environment. Do not expose database credentials in frontend configuration.

## CI

- C++ backend and security tests
- PostgreSQL migrations, database smoke tests and live HTTP attendance end-to-end tests
- Next.js TypeScript and production build checks
