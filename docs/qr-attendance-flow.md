# ASMOX QR attendance flow

Status: provisional product/security specification. The guard-operated shared scanner is the working default; confirm the exact staff experience before building the production UI.

## Actors and devices

- **Guard:** operates the restaurant's registered/shared scanner device and checks that the person presenting the QR matches the employee name/photo shown by the system (if a photo is configured).
- **Employee:** presents their own QR and privately enters their own PIN. The guard must not ask the employee to disclose the PIN aloud.
- **Server:** resolves credentials, decides clock-in versus clock-out, applies authorization and rate limits, and supplies all timestamps.

## Normal flow

1. Guard signs in and selects the correct restaurant location/device. The active restaurant comes from the authenticated membership, never from a request body.
2. Scanner reads the employee's QR token. The QR contains only a high-entropy random opaque secret; it contains no employee ID or personal information.
3. Server hashes the submitted token, resolves an active credential within the guard's restaurant, and creates a short-lived single-use challenge bound to the restaurant, employee, scanner session, and current intended action.
4. Server returns only the minimum identity information needed for confirmation (for example, employee display name and optional profile photo) and the intended action: **Kirish** if there is no open session, otherwise **Chiqish**.
5. Employee checks the displayed identity/action and enters their PIN themselves. The PIN field must be masked. Do not expose the PIN to guard-facing logs or screens after submission.
6. Server verifies and consumes the challenge exactly once, verifies the PIN, re-checks employee/restaurant/credential status and session state inside a database transaction, then writes the session and immutable event with server time.
7. UI shows success or a safe error. A network retry must not create a second event; use a one-time challenge/idempotency strategy.

## Security and abuse controls

- Generate QR tokens with a cryptographically secure random generator; use at least 256 bits of entropy.
- Store only SHA-256(token) for QR lookup. Never store or log the raw token.
- Store PINs using Argon2id (unique salt and suitable work parameters); never store plaintext or reversible PIN encryption.
- Require a minimum PIN length and block common/weak PINs. The exact minimum and recovery policy are product decisions.
- Rate-limit failed PIN attempts by credential and scanner/device, with escalating temporary lockouts and security audit events. Return generic credential errors so attackers cannot enumerate employees or distinguish QR from PIN failures.
- Challenges expire quickly (recommended 60–90 seconds), are single-use, and are invalidated after successful confirmation or credential revocation.
- A QR token is a bearer credential: a photo can be copied. PIN verification and guard identity checking reduce this risk but do not eliminate collusion or coercion.
- Provide immediate QR revocation/reissue after loss or suspected sharing. The previous token must stop working.
- Only registered restaurant devices and authorized guard/manager/owner memberships may resolve scans. Every lookup is tenant-scoped.
- Do not accept client timestamps, employee IDs, restaurant IDs, or a client-selected clock-in/clock-out action as authoritative.
- Never silently close an old session. Missing clock-outs become review exceptions.
- Keep original attendance events append-only; corrections use the approved adjustment workflow.

## Required error behavior

- Invalid, revoked, expired, or unknown QR/PIN: generic `INVALID_CREDENTIAL`.
- Expired or already-consumed challenge: `SCAN_CHALLENGE_EXPIRED` or `SCAN_CHALLENGE_USED`.
- Existing open session on clock-in race: `ATTENDANCE_SESSION_ALREADY_OPEN`.
- No open session on clock-out race: `ATTENDANCE_SESSION_NOT_OPEN`.
- Rate limit reached: `RATE_LIMITED`.

Do not return raw SQL errors, credential hashes, challenge values, or stack traces.

## Decisions before production

- Confirm whether guard-operated shared scanning is the desired final workflow.
- Confirm minimum PIN length, reset/recovery method, and lockout thresholds.
- Decide whether a profile photo is required for guard identity checking.
- Decide whether devices must be registered per restaurant and whether a dedicated kiosk mode is needed.
- Decide whether the employee or guard taps the final confirmation after the employee enters the PIN.
