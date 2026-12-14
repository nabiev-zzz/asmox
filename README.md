# ASMOX Backend

**One Platform. Every Restaurant.**

ASMOX is a multi-tenant restaurant management platform. The first delivery focuses only on employee attendance and hourly wage calculation.

## Current module

- Employee profiles and individual work schedules.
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
- GoogleTest (planned)

## Repository status

This repository contains the C++ backend scaffold, PostgreSQL schema, scan-challenge workflow, and credential security primitives. PostgreSQL 16 CI validates the schema, one-time challenge lifecycle, and atomic clock-in/clock-out database functions. C++ CI compiles and tests attendance state rules, cryptographically random QR token generation, SHA-256 token digests, and Argon2id PIN hashing/verification. HTTP authentication, QR scan endpoints, and payroll calculations remain to be implemented.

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

Requirements: C++20 compiler, CMake 3.20+, Drogon, OpenSSL, Argon2, and PostgreSQL.

CI: [PostgreSQL integration checks](https://github.com/nabiev-zzz/asmox/actions/runs/49271345678) · [C++ security/domain checks](https://github.com/nabiev-zzz/asmox/actions/runs/49272015151)

```bash
cmake -S . -B build
cmake --build build
./build/asmox-api
```

The initial scaffold is being prepared for cloud-based development and deployment.
