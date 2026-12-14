-- Manager-controlled employee employment lifecycle and auditable separation reasons.
BEGIN;

ALTER TABLE employees
    ADD COLUMN employment_status_reason text,
    ADD COLUMN employment_status_note text;

ALTER TABLE employees
    ADD CONSTRAINT employees_employment_status_reason_check
    CHECK (
        employment_status_reason IS NULL OR employment_status_reason IN (
            'resigned', 'dismissed', 'contract_ended', 'mutual_agreement',
            'no_show', 'temporary_leave', 'disciplinary', 'other', 'rehired'
        )
    );

CREATE TABLE employee_employment_history (
    id uuid PRIMARY KEY DEFAULT gen_random_uuid(),
    restaurant_id uuid NOT NULL,
    employee_id uuid NOT NULL,
    actor_membership_id uuid NOT NULL,
    old_status text NOT NULL CHECK (old_status IN ('active', 'paused', 'terminated')),
    new_status text NOT NULL CHECK (new_status IN ('active', 'paused', 'terminated')),
    reason text NOT NULL CHECK (reason IN (
        'resigned', 'dismissed', 'contract_ended', 'mutual_agreement',
        'no_show', 'temporary_leave', 'disciplinary', 'other', 'rehired'
    )),
    note text,
    occurred_at timestamptz NOT NULL DEFAULT clock_timestamp(),
    FOREIGN KEY (restaurant_id, employee_id)
        REFERENCES employees(restaurant_id, id) ON DELETE RESTRICT,
    FOREIGN KEY (restaurant_id, actor_membership_id)
        REFERENCES restaurant_memberships(restaurant_id, id) ON DELETE RESTRICT
);

CREATE INDEX employee_employment_history_recent_idx
    ON employee_employment_history(restaurant_id, employee_id, occurred_at DESC);

COMMIT;
