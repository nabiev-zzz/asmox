-- ASMOX initial schema
-- PostgreSQL 15+
-- Timestamps are stored as timestamptz (UTC); render using restaurants.timezone.
-- Apply once to a new database. Do not edit this migration after it has been applied.

BEGIN;

CREATE TABLE restaurants (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    name            text NOT NULL CHECK (length(btrim(name)) BETWEEN 1 AND 160),
    timezone        text NOT NULL DEFAULT 'Asia/Tashkent',
    currency_code   char(3) NOT NULL DEFAULT 'UZS',
    is_active       boolean NOT NULL DEFAULT true,
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now()
);

-- One global login identity can have different roles in different restaurants.
CREATE TABLE users (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    email           text,
    phone           text,
    password_hash   text,
    display_name    text NOT NULL CHECK (length(btrim(display_name)) BETWEEN 1 AND 160),
    is_active       boolean NOT NULL DEFAULT true,
    created_at      timestamptz NOT NULL DEFAULT now(),
    updated_at      timestamptz NOT NULL DEFAULT now(),
    CHECK (email IS NOT NULL OR phone IS NOT NULL)
);
CREATE UNIQUE INDEX users_email_lower_uq ON users (lower(email)) WHERE email IS NOT NULL;
CREATE UNIQUE INDEX users_phone_uq ON users (phone) WHERE phone IS NOT NULL;

CREATE TABLE restaurant_memberships (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id   uuid NOT NULL REFERENCES restaurants(id) ON DELETE RESTRICT,
    user_id         uuid NOT NULL REFERENCES users(id) ON DELETE RESTRICT,
    role            text NOT NULL CHECK (role IN ('owner', 'manager', 'guard', 'employee')),
    is_active       boolean NOT NULL DEFAULT true,
    created_at      timestamptz NOT NULL DEFAULT now(),
    UNIQUE (restaurant_id, user_id),
    UNIQUE (restaurant_id, id)
);

CREATE TABLE employees (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL REFERENCES restaurants(id) ON DELETE RESTRICT,
    membership_id       uuid,
    employee_code       text NOT NULL,
    full_name           text NOT NULL CHECK (length(btrim(full_name)) BETWEEN 1 AND 160),
    phone               text,
    employment_status   text NOT NULL DEFAULT 'active'
                        CHECK (employment_status IN ('active', 'paused', 'terminated')),
    hired_at            date,
    terminated_at       date,
    notes               text,
    created_at          timestamptz NOT NULL DEFAULT now(),
    updated_at          timestamptz NOT NULL DEFAULT now(),
    UNIQUE (restaurant_id, id),
    UNIQUE (restaurant_id, employee_code),
    UNIQUE (restaurant_id, membership_id),
    FOREIGN KEY (restaurant_id, membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK (terminated_at IS NULL OR hired_at IS NULL OR terminated_at >= hired_at)
);

-- QR tokens are random, revocable credentials. Store only their SHA-256 hex digest.
-- Never store the raw QR token or PIN in this table.
CREATE TABLE employee_credentials (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    employee_id         uuid NOT NULL,
    credential_type     text NOT NULL CHECK (credential_type IN ('qr_token', 'pin')),
    secret_hash         text NOT NULL,
    created_at          timestamptz NOT NULL DEFAULT now(),
    expires_at          timestamptz,
    revoked_at          timestamptz,
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, id),
    UNIQUE (restaurant_id, id, employee_id)
);
CREATE UNIQUE INDEX employee_credentials_active_hash_uq
    ON employee_credentials(credential_type, secret_hash)
    WHERE revoked_at IS NULL;
CREATE INDEX employee_credentials_employee_idx
    ON employee_credentials(restaurant_id, employee_id, credential_type)
    WHERE revoked_at IS NULL;

-- Weekly recurring schedule template and its day rows (ISO weekday: Monday=1 ... Sunday=7).
CREATE TABLE schedule_templates (
    id              uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id   uuid NOT NULL,
    employee_id     uuid NOT NULL,
    name            text NOT NULL DEFAULT 'Asosiy jadval',
    valid_from      date NOT NULL,
    valid_until     date,
    is_active       boolean NOT NULL DEFAULT true,
    created_at      timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, id),
    CHECK (valid_until IS NULL OR valid_until >= valid_from)
);

CREATE TABLE schedule_template_days (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    template_id         uuid NOT NULL,
    weekday             smallint NOT NULL CHECK (weekday BETWEEN 1 AND 7),
    is_working_day      boolean NOT NULL DEFAULT true,
    start_local_time    time,
    end_local_time      time,
    break_minutes       integer NOT NULL DEFAULT 0 CHECK (break_minutes >= 0),
    FOREIGN KEY (restaurant_id, template_id)
        REFERENCES schedule_templates(restaurant_id, id) ON DELETE CASCADE,
    UNIQUE (template_id, weekday),
    CHECK (
      (is_working_day = false AND start_local_time IS NULL AND end_local_time IS NULL)
      OR
      (is_working_day = true AND start_local_time IS NOT NULL
       AND end_local_time IS NOT NULL AND start_local_time <> end_local_time)
    )
);

-- Date-specific overrides support flexible/one-off shifts and days off.
CREATE TABLE schedule_assignments (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    employee_id         uuid NOT NULL,
    work_date           date NOT NULL,
    assignment_type     text NOT NULL CHECK (assignment_type IN ('shift', 'day_off')),
    start_local_time    time,
    end_local_time      time,
    break_minutes       integer NOT NULL DEFAULT 0 CHECK (break_minutes >= 0),
    created_by          uuid,
    created_at          timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, created_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, employee_id, work_date),
    CHECK (
      (assignment_type = 'day_off' AND start_local_time IS NULL AND end_local_time IS NULL)
      OR
      (assignment_type = 'shift' AND start_local_time IS NOT NULL
       AND end_local_time IS NOT NULL AND start_local_time <> end_local_time)
    )
);

-- A session represents one actual attendance interval. Missing clock-out remains NULL.
CREATE TABLE attendance_sessions (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    employee_id         uuid NOT NULL,
    clock_in_at         timestamptz NOT NULL,
    clock_out_at        timestamptz,
    status              text NOT NULL DEFAULT 'open'
                        CHECK (status IN ('open', 'needs_review', 'pending_approval',
                                           'approved', 'rejected')),
    clock_in_method     text NOT NULL CHECK (clock_in_method IN ('qr', 'manual')),
    clock_out_method    text CHECK (clock_out_method IN ('qr', 'manual')),
    approved_by         uuid,
    approved_at         timestamptz,
    created_at          timestamptz NOT NULL DEFAULT now(),
    updated_at          timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, approved_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (restaurant_id, id),
    UNIQUE (restaurant_id, id, employee_id),
    CHECK (clock_out_at IS NULL OR clock_out_at > clock_in_at),
    CHECK (
      (status <> 'approved') OR
      (clock_out_at IS NOT NULL AND approved_by IS NOT NULL AND approved_at IS NOT NULL)
    ),
    CHECK (
      (clock_out_at IS NULL AND clock_out_method IS NULL)
      OR (clock_out_at IS NOT NULL AND clock_out_method IS NOT NULL)
    )
);
-- Enforces at most one open session per employee at database level.
CREATE UNIQUE INDEX attendance_one_open_session_per_employee_uq
    ON attendance_sessions(restaurant_id, employee_id)
    WHERE clock_out_at IS NULL;
CREATE INDEX attendance_employee_time_idx
    ON attendance_sessions(restaurant_id, employee_id, clock_in_at DESC);
CREATE INDEX attendance_restaurant_time_idx
    ON attendance_sessions(restaurant_id, clock_in_at DESC);

-- Immutable event history: application DB role should receive INSERT/SELECT, not UPDATE/DELETE.
CREATE TABLE attendance_events (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    session_id          uuid NOT NULL,
    employee_id         uuid NOT NULL,
    event_type          text NOT NULL CHECK (event_type IN ('clock_in', 'clock_out')),
    occurred_at         timestamptz NOT NULL DEFAULT now(),
    recorded_by         uuid,
    method              text NOT NULL CHECK (method IN ('qr', 'manual')),
    credential_id       uuid,
    metadata            jsonb NOT NULL DEFAULT '{}'::jsonb,
    FOREIGN KEY (restaurant_id, session_id)
        REFERENCES attendance_sessions(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, session_id, employee_id)
        REFERENCES attendance_sessions(restaurant_id, id, employee_id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, recorded_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, credential_id, employee_id)
        REFERENCES employee_credentials(restaurant_id, id, employee_id) ON DELETE RESTRICT,
    UNIQUE (session_id, event_type)
);
CREATE INDEX attendance_events_employee_time_idx
    ON attendance_events(restaurant_id, employee_id, occurred_at DESC);

CREATE TABLE attendance_reviews (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    session_id          uuid NOT NULL,
    reported_by         uuid NOT NULL,
    review_type         text NOT NULL CHECK (review_type IN
                         ('identity_check', 'missing_clock_out', 'time_dispute', 'other')),
    outcome             text NOT NULL DEFAULT 'pending'
                        CHECK (outcome IN ('pending', 'confirmed', 'rejected', 'escalated')),
    note                text,
    reviewed_by         uuid,
    reviewed_at         timestamptz,
    created_at          timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, session_id)
        REFERENCES attendance_sessions(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, reported_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, reviewed_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK ((reviewed_by IS NULL AND reviewed_at IS NULL)
        OR (reviewed_by IS NOT NULL AND reviewed_at IS NOT NULL))
);
CREATE INDEX attendance_reviews_pending_idx
    ON attendance_reviews(restaurant_id, created_at DESC)
    WHERE outcome = 'pending';

-- Corrections never overwrite original attendance events; they require a separate approval.
CREATE TABLE attendance_adjustments (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    session_id          uuid NOT NULL,
    requested_by        uuid NOT NULL,
    proposed_clock_in   timestamptz,
    proposed_clock_out  timestamptz,
    reason              text NOT NULL CHECK (length(btrim(reason)) >= 3),
    status              text NOT NULL DEFAULT 'pending'
                        CHECK (status IN ('pending', 'approved', 'rejected')),
    decided_by          uuid,
    decided_at          timestamptz,
    decision_note       text,
    created_at          timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, session_id)
        REFERENCES attendance_sessions(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, requested_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, decided_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK (proposed_clock_out IS NULL OR proposed_clock_in IS NULL
           OR proposed_clock_out > proposed_clock_in),
    CHECK ((status = 'pending' AND decided_by IS NULL AND decided_at IS NULL)
        OR (status <> 'pending' AND decided_by IS NOT NULL AND decided_at IS NOT NULL))
);
CREATE INDEX attendance_adjustments_pending_idx
    ON attendance_adjustments(restaurant_id, created_at DESC)
    WHERE status = 'pending';

-- Effective-dated pay history. Never update an old rate to rewrite past payroll.
CREATE TABLE hourly_pay_rates (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL,
    employee_id         uuid NOT NULL,
    hourly_rate         numeric(14,2) NOT NULL CHECK (hourly_rate >= 0),
    currency_code       char(3) NOT NULL DEFAULT 'UZS',
    effective_from      date NOT NULL,
    effective_until     date,
    set_by              uuid NOT NULL,
    created_at          timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, set_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK (effective_until IS NULL OR effective_until >= effective_from)
);
CREATE INDEX hourly_pay_rates_employee_effective_idx
    ON hourly_pay_rates(restaurant_id, employee_id, effective_from DESC);

CREATE TABLE payroll_periods (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL REFERENCES restaurants(id) ON DELETE RESTRICT,
    period_start        date NOT NULL,
    period_end          date NOT NULL,
    status              text NOT NULL DEFAULT 'draft'
                        CHECK (status IN ('draft', 'review', 'approved', 'closed')),
    created_by          uuid NOT NULL,
    approved_by         uuid,
    approved_at         timestamptz,
    created_at          timestamptz NOT NULL DEFAULT now(),
    UNIQUE (restaurant_id, id),
    UNIQUE (restaurant_id, period_start, period_end),
    FOREIGN KEY (restaurant_id, created_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, approved_by)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT,
    CHECK (period_end >= period_start),
    CHECK ((status NOT IN ('approved', 'closed'))
        OR (approved_by IS NOT NULL AND approved_at IS NOT NULL))
);

-- Snapshot values make a finalized payroll reproducible even after later rate changes.
CREATE TABLE payroll_entries (
    id                      uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id           uuid NOT NULL,
    payroll_period_id       uuid NOT NULL,
    employee_id             uuid NOT NULL,
    approved_minutes        integer NOT NULL CHECK (approved_minutes >= 0),
    hourly_rate_snapshot    numeric(14,2) NOT NULL CHECK (hourly_rate_snapshot >= 0),
    gross_amount            numeric(16,2) NOT NULL CHECK (gross_amount >= 0),
    currency_code           char(3) NOT NULL DEFAULT 'UZS',
    calculation_version     text NOT NULL DEFAULT 'v1',
    created_at              timestamptz NOT NULL DEFAULT now(),
    FOREIGN KEY (restaurant_id, payroll_period_id)
        REFERENCES payroll_periods(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    UNIQUE (payroll_period_id, employee_id)
);

CREATE TABLE audit_logs (
    id                  uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id       uuid NOT NULL REFERENCES restaurants(id) ON DELETE RESTRICT,
    actor_membership_id uuid,
    action              text NOT NULL,
    entity_type         text NOT NULL,
    entity_id           uuid,
    occurred_at         timestamptz NOT NULL DEFAULT now(),
    request_id          text,
    details             jsonb NOT NULL DEFAULT '{}'::jsonb,
    FOREIGN KEY (restaurant_id, actor_membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT
);
CREATE INDEX audit_logs_restaurant_time_idx
    ON audit_logs(restaurant_id, occurred_at DESC);
CREATE INDEX audit_logs_entity_idx
    ON audit_logs(restaurant_id, entity_type, entity_id);

-- Defense in depth: event and audit history is append-only.
CREATE FUNCTION reject_history_mutation() RETURNS trigger
LANGUAGE plpgsql AS $function$
BEGIN
    RAISE EXCEPTION 'Table %.% is append-only; create a correcting record instead',
        TG_TABLE_SCHEMA, TG_TABLE_NAME;
END;
$function$;

CREATE TRIGGER attendance_events_no_mutation
BEFORE UPDATE OR DELETE ON attendance_events
FOR EACH ROW EXECUTE FUNCTION reject_history_mutation();

CREATE TRIGGER audit_logs_no_mutation
BEFORE UPDATE OR DELETE ON audit_logs
FOR EACH ROW EXECUTE FUNCTION reject_history_mutation();

COMMIT;
