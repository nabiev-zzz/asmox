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

This repository currently contains the initial backend scaffold. Authentication, database migrations, QR verification, attendance workflows, and payroll calculations will be implemented incrementally.

## Security principles

- Never trust timestamps supplied by a client.
- Never allow employees to edit attendance or pay records directly.
- Do not accept duplicate clock-ins or clock-outs without an active shift.
- Keep original attendance events and record corrections as audited adjustments.
- Scope every business query to the authenticated user's restaurant.
- A QR code alone is not treated as proof of identity; additional verification will be required.

## Local development

Requirements: C++20 compiler, CMake 3.20+, Drogon, and PostgreSQL.

```bash
cmake -S . -B build
cmake --build build
./build/asmox-api
```

The initial scaffold is being prepared for cloud-based development and deployment.
