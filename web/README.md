# ASMOX Web

Responsive Next.js frontend for the ASMOX C++/Drogon API.

## Local development

1. Install Node.js 20.9+.
2. Copy `.env.example` to `.env.local`.
3. Set `ASMOX_API_URL` to the reachable ASMOX API origin.
4. Install and run:

```bash
npm install
npm run dev
```

Open http://localhost:3000.

The frontend proxies API calls through a Next.js route handler. The opaque session token is stored in an HttpOnly, SameSite=Lax cookie and is never exposed to browser JavaScript. Set `ASMOX_API_URL` in the hosting environment; do not expose database credentials to the frontend.

## Current screens

- Owner / manager: dashboard, daily attendance, roster and OFF/ACTIVE controls, employee invitations, position approvals, work-area catalog.
- Guard: issue/rotate and explicitly revoke employee QR credentials.
- Employee: personal attendance, day status and daily assignment.
- Login and restaurant selection use the existing opaque-session API.

The UI only renders values returned by the API. Payroll totals, full employee directory, camera-based QR scanning, roster assignment editing, password recovery and SMS delivery are not represented as completed features until their backend/API workflows are implemented.

## Production deployment

The production Netlify site uses `ASMOX_API_URL=https://asmoxx-api.onrender.com` to proxy requests to the ASMOXX API. Keep PostgreSQL credentials only in the backend host environment; never add them to frontend variables or source files.
