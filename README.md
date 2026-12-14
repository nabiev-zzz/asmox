# ASMOX Backend

**One Platform. Every Restaurant.**

ASMOX is a multi-tenant restaurant management platform. The first delivery focuses only on employee attendance and hourly wage calculation.

## Current module

- Employee profiles and job roles; restaurant work areas are separate from job titles. Manager daily work-area allocation is limited to runners and waiters.
- Employee-selected job-role profiles require owner/manager approval. Manager sets each employee's day status to `ACTIVE` or `OFF`; returning from a rest day restores `ACTIVE` without deleting history.
- Personal QR-based clock-in and clock-out, with server-recorded timestamps.
- Guard attendance verification and exception reporting.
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

The repository contains the C++ backend scaffold, PostgreSQL schema, one-time scan-challenge workflow, revocable opaque authentication-session schema, manager-controlled daily roster and work-area rules, per-day employee `ACTIVE`/`OFF` status with append-only history, and credential security primitives. PostgreSQL 16 CI validates the schema, atomic attendance workflow, and authentication sessions. C++ CI compiles and tests attendance state rules, cryptographically random QR/session token generation, SHA-256 token digests, and Argon2id password/PIN hashing and verification.

The HTTP server now has:
- `GET /health`: lightweight process liveness check.
- `GET /ready`: asynchronous PostgreSQL connectivity check (`SELECT 1`); returns HTTP 200 when ready and HTTP 503 when the database is unavailable.

Authentication HTTP endpoints now support password login, current-session inspection, restaurant membership selection, and logout/revocation using opaque bearer tokens and Argon2id password verification. A reusable authentication middleware for future protected business routes, employee registration, attendance endpoints, and payroll calculations are not implemented yet. Do not expose database access to clients.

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
