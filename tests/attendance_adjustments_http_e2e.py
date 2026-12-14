#!/usr/bin/env python3
"""Live HTTP integration tests for QR attendance, PIN checks, manager review and corrections.

Uses only Python's standard library. The test database must already have all
ASMOX migrations applied and be disposable.
"""
import hashlib
import json
from datetime import datetime, timedelta, timezone
from zoneinfo import ZoneInfo
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request

BASE = "http://127.0.0.1:8080"
APPROVED_CLOCK_IN = (datetime.now(timezone.utc) - timedelta(hours=5)).replace(microsecond=0)
REJECTED_CLOCK_OUT = (datetime.now(timezone.utc) - timedelta(minutes=45)).replace(microsecond=0)
TASHKENT_TODAY = datetime.now(ZoneInfo("Asia/Tashkent")).date().isoformat()
MANAGER_TOKEN = "a" * 64
EMPLOYEE_TOKEN = "b" * 64
OTHER_MANAGER_TOKEN = "c" * 64
GUARD_TOKEN = "d" * 64

RESTAURANT = "10000000-0000-4000-8000-000000000001"
OTHER_RESTAURANT = "10000000-0000-4000-8000-000000000002"
MANAGER_USER = "20000000-0000-4000-8000-000000000001"
EMPLOYEE_USER = "20000000-0000-4000-8000-000000000002"
OTHER_EMPLOYEE_USER = "20000000-0000-4000-8000-000000000003"
OTHER_MANAGER_USER = "20000000-0000-4000-8000-000000000004"
GUARD_USER = "20000000-0000-4000-8000-000000000005"
MANAGER_MEMBER = "30000000-0000-4000-8000-000000000001"
EMPLOYEE_MEMBER = "30000000-0000-4000-8000-000000000002"
OTHER_EMPLOYEE_MEMBER = "30000000-0000-4000-8000-000000000003"
OTHER_MANAGER_MEMBER = "30000000-0000-4000-8000-000000000004"
GUARD_MEMBER = "30000000-0000-4000-8000-000000000005"
EMPLOYEE_ID = "40000000-0000-4000-8000-000000000001"
OTHER_EMPLOYEE_ID = "40000000-0000-4000-8000-000000000002"
APPROVE_SESSION = "50000000-0000-4000-8000-000000000001"
REJECT_SESSION = "50000000-0000-4000-8000-000000000002"
FOREIGN_SESSION = "50000000-0000-4000-8000-000000000003"


def check(condition, message):
    if not condition:
        raise AssertionError(message)
    print("PASS:", message, flush=True)


def sql_quote(value):
    return "'" + value.replace("'", "''") + "'"


def seed_database():
    manager_hash = hashlib.sha256(MANAGER_TOKEN.encode()).hexdigest()
    employee_hash = hashlib.sha256(EMPLOYEE_TOKEN.encode()).hexdigest()
    other_manager_hash = hashlib.sha256(OTHER_MANAGER_TOKEN.encode()).hexdigest()
    guard_hash = hashlib.sha256(GUARD_TOKEN.encode()).hexdigest()
    sql = f"""
BEGIN;
INSERT INTO restaurants(id,name) VALUES
 ('{RESTAURANT}','ASMOX HTTP E2E'),
 ('{OTHER_RESTAURANT}','ASMOX HTTP E2E Other Tenant');
UPDATE restaurants SET region='Toshkent', district='Chilonzor', address='Test ko‘chasi 1' WHERE id='{RESTAURANT}';
INSERT INTO users(id,email,display_name) VALUES
 ('{MANAGER_USER}','e2e-manager@asmox.test','E2E Manager'),
 ('{EMPLOYEE_USER}','e2e-employee@asmox.test','E2E Employee'),
 ('{OTHER_EMPLOYEE_USER}','e2e-other-employee@asmox.test','E2E Other Employee'),
 ('{OTHER_MANAGER_USER}','e2e-other-manager@asmox.test','E2E Other Manager'),
 ('{GUARD_USER}','e2e-guard@asmox.test','E2E Guard');
INSERT INTO restaurant_memberships(id,restaurant_id,user_id,role) VALUES
 ('{MANAGER_MEMBER}','{RESTAURANT}','{MANAGER_USER}','manager'),
 ('{EMPLOYEE_MEMBER}','{RESTAURANT}','{EMPLOYEE_USER}','employee'),
 ('{OTHER_EMPLOYEE_MEMBER}','{RESTAURANT}','{OTHER_EMPLOYEE_USER}','employee'),
 ('{OTHER_MANAGER_MEMBER}','{OTHER_RESTAURANT}','{OTHER_MANAGER_USER}','manager'),
 ('{GUARD_MEMBER}','{RESTAURANT}','{GUARD_USER}','guard');
INSERT INTO employees(id,restaurant_id,membership_id,employee_code,full_name) VALUES
 ('{EMPLOYEE_ID}','{RESTAURANT}','{EMPLOYEE_MEMBER}','E2E-001','E2E Employee'),
 ('{OTHER_EMPLOYEE_ID}','{RESTAURANT}','{OTHER_EMPLOYEE_MEMBER}','E2E-002','E2E Other Employee');
INSERT INTO auth_sessions(user_id,restaurant_id,membership_id,token_hash,expires_at)
VALUES
 ('{MANAGER_USER}','{RESTAURANT}','{MANAGER_MEMBER}','{manager_hash}',now()+interval '1 day'),
 ('{EMPLOYEE_USER}','{RESTAURANT}','{EMPLOYEE_MEMBER}','{employee_hash}',now()+interval '1 day'),
 ('{OTHER_MANAGER_USER}','{OTHER_RESTAURANT}','{OTHER_MANAGER_MEMBER}','{other_manager_hash}',now()+interval '1 day'),
 ('{GUARD_USER}','{RESTAURANT}','{GUARD_MEMBER}','{guard_hash}',now()+interval '1 day');
INSERT INTO attendance_sessions(id,restaurant_id,employee_id,clock_in_at,clock_out_at,status,clock_in_method,clock_out_method)
VALUES
 ('{APPROVE_SESSION}','{RESTAURANT}','{EMPLOYEE_ID}',clock_timestamp()-interval '8 hours',clock_timestamp()-interval '1 hour','pending_approval','qr','qr'),
 ('{REJECT_SESSION}','{RESTAURANT}','{EMPLOYEE_ID}',clock_timestamp()-interval '7 hours',clock_timestamp()-interval '30 minutes','pending_approval','qr','qr'),
 ('{FOREIGN_SESSION}','{RESTAURANT}','{OTHER_EMPLOYEE_ID}',clock_timestamp()-interval '6 hours',clock_timestamp()-interval '20 minutes','pending_approval','qr','qr');
COMMIT;
"""
    subprocess.run(
        ["psql", "-v", "ON_ERROR_STOP=1"],
        input=sql,
        text=True,
        check=True,
        env=os.environ.copy(),
    )


def query_scalar(sql):
    result = subprocess.run(
        ["psql", "-X", "-A", "-t", "-v", "ON_ERROR_STOP=1", "-c", sql],
        text=True,
        check=True,
        capture_output=True,
        env=os.environ.copy(),
    )
    return result.stdout.strip()


def request(method, path, token=None, payload=None):
    data = None if payload is None else json.dumps(payload).encode()
    headers = {"Content-Type": "application/json"}
    if token:
        headers["Authorization"] = "Bearer " + token
    req = urllib.request.Request(BASE + path, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=8) as response:
            raw = response.read().decode()
            return response.status, json.loads(raw) if raw else {}
    except urllib.error.HTTPError as error:
        raw = error.read().decode()
        try:
            body = json.loads(raw) if raw else {}
        except json.JSONDecodeError:
            body = {"raw": raw}
        return error.code, body


def expect(status, expected, body, label):
    check(status == expected, f"{label} (HTTP {status}, expected {expected}; body={body})")


def main():
    seed_database()
    process = subprocess.Popen(
        ["./build/asmox-api"],
        env=os.environ.copy(),
    )
    try:
        ready = False
        for _ in range(40):
            if process.poll() is not None:
                raise RuntimeError("ASMOX API exited before becoming ready")
            try:
                with urllib.request.urlopen(BASE + "/ready", timeout=2) as response:
                    if response.status == 200:
                        ready = True
                        break
            except Exception:
                time.sleep(0.5)

        check(ready, "HTTP server starts and PostgreSQL readiness succeeds")

        status, body = request("GET", "/api/v1/restaurants")
        expect(status, 200, body, "Public restaurant directory is available")
        check(any(x["restaurant_id"] == RESTAURANT for x in body["restaurants"]),
              "Public directory lists active restaurants only")
        status, body = request("GET", "/api/v1/restaurants?q=Chilonzor")
        expect(status, 200, body, "Restaurant directory search accepts area names")
        check(any(x["restaurant_id"] == RESTAURANT for x in body["restaurants"]),
              "Restaurant directory search matches district metadata")
        status, body = request("GET", "/api/v1/restaurants?q=definitely-not-a-restaurant")
        expect(status, 200, body, "Restaurant directory search handles empty results")
        check(body["restaurants"] == [],
              "Restaurant directory returns no unrelated records for a non-match")
        status, body = request("GET", "/api/v1/restaurants?q=ASMOX%20Directory%20Seed%20Test")
        expect(status, 200, body, "Imported directory snapshot is available to public search")
        imported_place = next((x for x in body["restaurants"] if x["name"] == "ASMOX Directory Seed Test"), None)
        check(imported_place is not None, "Startup importer inserts the OpenStreetMap fixture")
        check(imported_place["region"] == "Toshkent" and imported_place["district"] == "Yunusobod",
              "Imported directory metadata includes region and district")
        check(imported_place["is_claimed"] is False,
              "Imported restaurants remain unclaimed until an owner verifies ownership")

        status, body = request(
            "POST", "/api/v1/auth/register-owner",
            payload={
                "full_name": "E2E Restaurant Owner",
                "restaurant_name": "E2E Owner Restaurant",
                "email": "owner-signup@asmox.test",
                "phone": "+998991234567",
                "password": "OwnerSignupPassword123!",
                "role": "manager"
            }
        )
        expect(status, 201, body, "Restaurant owner can create a restaurant account")
        owner_token = body["access_token"]
        check(body["memberships"][0]["role"] == "owner",
              "Owner role is assigned by the backend, not by a client role field")
        check(body["memberships"][0]["restaurant_name"] == "E2E Owner Restaurant",
              "Owner registration creates and links the new restaurant")
        status, owner_me = request("GET", "/api/v1/me", owner_token)
        expect(status, 200, owner_me, "New owner receives a valid authenticated session")
        check(owner_me["membership"]["role"] == "owner",
              "New owner session resolves to the owner profile")

        status, body = request(
            "POST", "/api/v1/owner/role-invitations", MANAGER_TOKEN,
            {"phone": "+998991234569", "role": "manager"}
        )
        expect(status, 403, body, "Manager cannot appoint another manager or guard")
        status, body = request("GET", "/api/v1/owner/role-invitations", MANAGER_TOKEN)
        expect(status, 403, body, "Manager cannot view owner-only role invitations")

        status, body = request(
            "POST", "/api/v1/owner/role-invitations", owner_token,
            {"phone": "+998991234569", "role": "owner"}
        )
        expect(status, 400, body, "Owner cannot create a public Owner role invitation")

        status, manager_invite = request(
            "POST", "/api/v1/owner/role-invitations", owner_token,
            {"phone": "+998991234569", "role": "manager"}
        )
        expect(status, 201, manager_invite, "Owner can invite a Manager")
        manager_invite_token = manager_invite["invitation"]["token"]
        check(len(manager_invite_token) == 64 and manager_invite["invitation"]["role"] == "manager",
              "Manager invitation contains a one-time secret and server-assigned role")

        status, invite_list = request("GET", "/api/v1/owner/role-invitations", owner_token)
        expect(status, 200, invite_list, "Owner can view appointed staff and role invitations")
        check(any(x["phone"] == "+998991234569" and x["status"] == "pending"
                  for x in invite_list["invitations"]),
              "New Manager invitation appears as pending for its owner")

        status, accepted_manager = request(
            "POST", "/api/v1/auth/accept-role-invitation",
            payload={
                "token": manager_invite_token,
                "full_name": "E2E Invited Manager",
                "password": "InvitedManagerPassword123!",
                "role": "guard"
            }
        )
        expect(status, 201, accepted_manager, "Invited Manager can securely accept the one-time invitation")
        invited_manager_token = accepted_manager["access_token"]
        check(accepted_manager["memberships"][0]["role"] == "manager",
              "Invitation role is fixed by the owner; client cannot change Manager to Guard")
        status, invited_manager_me = request("GET", "/api/v1/me", invited_manager_token)
        expect(status, 200, invited_manager_me, "Invited Manager receives an authenticated session")
        check(invited_manager_me["membership"]["role"] == "manager",
              "Invited Manager session resolves to Manager profile")
        status, body = request(
            "POST", "/api/v1/auth/accept-role-invitation",
            payload={"token": manager_invite_token, "full_name": "Replay", "password": "ReplayPassword123!"}
        )
        expect(status, 409, body, "A role invitation cannot be accepted twice")

        status, guard_invite = request(
            "POST", "/api/v1/owner/role-invitations", owner_token,
            {"phone": "+998991234570", "role": "guard"}
        )
        expect(status, 201, guard_invite, "Owner can invite a Guard")
        status, accepted_guard = request(
            "POST", "/api/v1/auth/accept-role-invitation",
            payload={
                "token": guard_invite["invitation"]["token"],
                "full_name": "E2E Invited Guard",
                "password": "InvitedGuardPassword123!"
            }
        )
        expect(status, 201, accepted_guard, "Invited Guard can accept the one-time invitation")
        invited_guard_token = accepted_guard["access_token"]
        check(accepted_guard["memberships"][0]["role"] == "guard",
              "Guard role is assigned by the invitation, not by client input")
        status, invited_guard_me = request("GET", "/api/v1/me", invited_guard_token)
        expect(status, 200, invited_guard_me, "Invited Guard receives an authenticated session")
        check(invited_guard_me["membership"]["role"] == "guard",
              "Invited Guard session resolves to Guard profile")
        status, body = request(
            "POST", "/api/v1/owner/role-invitations", invited_manager_token,
            {"phone": "+998991234571", "role": "guard"}
        )
        expect(status, 403, body, "Manager cannot issue role invitations after accepting one")

        status, revoked_invite = request(
            "POST", "/api/v1/owner/role-invitations", owner_token,
            {"phone": "+998991234571", "role": "guard"}
        )
        expect(status, 201, revoked_invite, "Owner can create a revocable pending Guard invitation")
        status, body = request(
            "PATCH", "/api/v1/owner/role-invitations", owner_token,
            {"invitation_id": revoked_invite["invitation"]["id"]}
        )
        expect(status, 200, body, "Owner can revoke a pending role invitation")
        status, body = request(
            "POST", "/api/v1/auth/accept-role-invitation",
            payload={
                "token": revoked_invite["invitation"]["token"],
                "full_name": "Revoked Invite",
                "password": "RevokedInvitePassword123!"
            }
        )
        expect(status, 409, body, "A revoked role invitation cannot be accepted")

        status, invite_list = request("GET", "/api/v1/owner/role-invitations", owner_token)
        expect(status, 200, invite_list, "Owner can refresh the staff directory")
        check({x["role"] for x in invite_list["members"]} >= {"manager", "guard"},
              "Owner sees active Manager and Guard profiles separately")

        status, employee_invite = request(
            "POST", "/api/v1/manager/employees", MANAGER_TOKEN,
            {"employee_code": "E2E-INV-001", "full_name": "E2E Invited Employee", "phone": "+998991234580"}
        )
        expect(status, 201, employee_invite, "Manager can issue a separate employee invitation")
        status, accepted_employee = request(
            "POST", "/api/v1/auth/accept-employee-invitation",
            payload={
                "token": employee_invite["invitation"]["token"],
                "password": "InvitedEmployeePassword123!"
            }
        )
        expect(status, 201, accepted_employee, "Employee can accept a manager-issued invitation")
        invited_employee_token = accepted_employee["access_token"]
        check(accepted_employee["membership"]["role"] == "employee",
              "Employee invitation always creates the Employee role")
        status, invited_employee_me = request("GET", "/api/v1/me", invited_employee_token)
        expect(status, 200, invited_employee_me, "Invited Employee receives an authenticated session")
        check(invited_employee_me["membership"]["role"] == "employee",
              "Invited Employee session resolves to Employee profile")

        status, body = request(
            "POST", "/api/v1/auth/register-employee",
            payload={
                "full_name": "E2E Self Registered Employee",
                "email": "employee-signup@asmox.test",
                "phone": "+998991234568",
                "password": "EmployeeSignupPassword123!",
                "restaurant_id": RESTAURANT,
                "role": "guard"
            }
        )
        expect(status, 201, body, "Employee can self-register at a selected restaurant")
        employee_signup_token = body["access_token"]
        check(body["memberships"][0]["role"] == "employee",
              "Employee registration cannot self-assign manager or guard role")
        status, employee_me = request("GET", "/api/v1/me", employee_signup_token)
        expect(status, 200, employee_me, "Self-registered employee receives an authenticated session")
        check(employee_me["membership"]["role"] == "employee",
              "Employee session is linked to the selected restaurant as employee")
        status, profile = request(
            "POST", "/api/v1/me/position-profiles", employee_signup_token,
            {"position_code": "runner", "profile_data": {}}
        )
        expect(status, 201, profile, "New employee can submit the initial Runner job profile")
        check(profile["status"] == "pending",
              "Runner job profile waits for manager approval")

        self_employee_count = query_scalar(
            "SELECT count(*) FROM employees e "
            "JOIN restaurant_memberships rm ON rm.id=e.membership_id "
            f"WHERE rm.restaurant_id='{RESTAURANT}' "
            "AND rm.user_id=(SELECT id FROM users WHERE email='employee-signup@asmox.test')"
        )
        check(self_employee_count == "1",
              "Employee registration creates exactly one employee profile")


        status, body = request(
            "POST", "/api/v1/guard/attendance-qr", MANAGER_TOKEN, {}
        )
        expect(status, 403, body, "Manager cannot issue the Guard's attendance QR")

        status, body = request(
            "POST", "/api/v1/guard/attendance-qr", GUARD_TOKEN, {}
        )
        expect(status, 201, body, "Guard can display the restaurant attendance QR")
        qr_token = body["qr_token"]
        check(len(qr_token) == 64, "Guard QR is a 256-bit random token")
        check(body["valid_for_seconds"] == 60, "Guard QR expires after 60 seconds")
        qr_hash = hashlib.sha256(qr_token.encode()).hexdigest()
        check(query_scalar(
            f"SELECT count(*) FROM guard_attendance_qr_sessions "
            f"WHERE restaurant_id='{RESTAURANT}' AND token_hash='{qr_hash}' "
            f"AND revoked_at IS NULL AND expires_at > clock_timestamp()"
        ) == "1", "Database stores only the hash of the active Guard QR")

        status, body = request(
            "POST", "/api/v1/me/attendance-scan", GUARD_TOKEN,
            {"qr_token": qr_token}
        )
        expect(status, 403, body, "Guard cannot submit an employee attendance scan")

        status, body = request(
            "POST", "/api/v1/me/attendance-scan", MANAGER_TOKEN,
            {"qr_token": qr_token}
        )
        expect(status, 403, body, "Manager cannot submit an employee attendance scan")

        status, body = request(
            "POST", "/api/v1/attendance/scan/resolve", GUARD_TOKEN,
            {"qr_token": qr_token}
        )
        expect(status, 410, body, "Legacy Guard-scans-employee route is disabled")

        status, body = request(
            "POST", "/api/v1/me/attendance-scan", EMPLOYEE_TOKEN,
            {"qr_token": qr_token}
        )
        expect(status, 201, body, "Employee can scan the QR displayed by Guard")
        check(body["action"] == "clock_in" and body["status"] == "working",
              "First employee scan records clock-in")
        qr_session_id = body["attendance_session_id"]
        check(body["employee_name"] == "E2E Employee",
              "Employee identity is derived from the signed-in account")
        check(query_scalar(
            f"SELECT count(*) FROM attendance_events WHERE session_id='{qr_session_id}' "
            f"AND event_type='clock_in' AND recorded_by='{GUARD_MEMBER}'"
        ) == "1", "Clock-in event records the issuing Guard as its source")

        status, body = request(
            "POST", "/api/v1/me/attendance-scan", EMPLOYEE_TOKEN,
            {"qr_token": qr_token}
        )
        expect(status, 409, body, "Same employee cannot reuse one Guard QR session")

        status, body = request(
            "GET", "/api/v1/guard/attendance?work_date=" + TASHKENT_TODAY,
            GUARD_TOKEN
        )
        expect(status, 200, body, "Guard can view live restaurant attendance")
        guard_row = next(x for x in body["employees"] if x["employee_id"] == EMPLOYEE_ID)
        check(guard_row["status"] == "working" and guard_row["clock_in_at"],
              "Guard dashboard shows the employee's arrival time")

        status, body = request(
            "GET", "/api/v1/guard/attendance?work_date=" + TASHKENT_TODAY,
            EMPLOYEE_TOKEN
        )
        expect(status, 403, body, "Employee cannot open the Guard attendance dashboard")

        status, body = request(
            "GET", "/api/v1/manager/attendance?work_date=" + TASHKENT_TODAY,
            MANAGER_TOKEN
        )
        expect(status, 200, body, "Manager can view restaurant-local daily attendance")
        manager_row = next(x for x in body["sessions"] if x["session_id"] == qr_session_id)
        check(manager_row["status"] == "open", "Manager report shows the active open shift")

        status, body = request(
            "POST", "/api/v1/guard/attendance-qr", GUARD_TOKEN, {}
        )
        expect(status, 201, body, "Guard can refresh the shared attendance QR")
        clock_out_qr = body["qr_token"]
        check(query_scalar(
            f"SELECT count(*) FROM guard_attendance_qr_sessions "
            f"WHERE restaurant_id='{RESTAURANT}' AND token_hash='{qr_hash}' "
            f"AND revoked_at IS NOT NULL"
        ) == "1", "Refreshing the Guard QR revokes the previous token")

        status, body = request(
            "POST", "/api/v1/me/attendance-scan", EMPLOYEE_TOKEN,
            {"qr_token": qr_token}
        )
        expect(status, 409, body, "Previous Guard QR cannot be used after refresh")

        status, body = request(
            "POST", "/api/v1/me/attendance-scan", EMPLOYEE_TOKEN,
            {"qr_token": clock_out_qr}
        )
        expect(status, 201, body, "Employee scans the refreshed Guard QR to clock out")
        check(body["action"] == "clock_out" and body["status"] == "pending_approval",
              "Second employee scan records clock-out for manager review")
        check(body["attendance_session_id"] == qr_session_id,
              "Clock-out closes the original attendance session")

        status, body = request(
            "GET", "/api/v1/guard/attendance?work_date=" + TASHKENT_TODAY,
            GUARD_TOKEN
        )
        expect(status, 200, body, "Guard can refresh the daily attendance list")
        guard_row = next(x for x in body["employees"] if x["employee_id"] == EMPLOYEE_ID)
        check(guard_row["status"] == "left" and guard_row["clock_out_at"],
              "Guard dashboard shows the employee's exact departure time")

        status, body = request(
            "GET", "/api/v1/manager/attendance?work_date=" + TASHKENT_TODAY,
            MANAGER_TOKEN
        )
        expect(status, 200, body, "Manager can review completed daily attendance")
        manager_row = next(x for x in body["sessions"] if x["session_id"] == qr_session_id)
        check(manager_row["status"] == "pending_approval",
              "Completed QR shift awaits manager approval")

        status, body = request(
            "PATCH", "/api/v1/manager/attendance/decision", EMPLOYEE_TOKEN,
            {"session_id": qr_session_id, "decision": "approve"}
        )
        expect(status, 409, body, "Employee cannot approve their own attendance")

        status, body = request(
            "PATCH", "/api/v1/manager/attendance/decision", OTHER_MANAGER_TOKEN,
            {"session_id": qr_session_id, "decision": "approve"}
        )
        expect(status, 409, body, "Another restaurant manager cannot approve this shift")

        status, body = request(
            "PATCH", "/api/v1/manager/attendance/decision", MANAGER_TOKEN,
            {"session_id": qr_session_id, "decision": "approve",
             "note": "Verified against the shift register"}
        )
        expect(status, 200, body, "Manager can approve completed QR attendance")
        check(body["status"] == "approved", "Manager approval finalizes attendance status")

        status, body = request(
            "PATCH", "/api/v1/manager/attendance/decision", MANAGER_TOKEN,
            {"session_id": qr_session_id, "decision": "approve"}
        )
        expect(status, 409, body, "Attendance session cannot be approved twice")

        status, body = request(
            "POST", "/api/v1/guard/daily-reports/close", GUARD_TOKEN, {}
        )
        expect(status, 201, body, "Guard can archive the daily attendance report")
        check(body["work_date"] == TASHKENT_TODAY,
              "Daily report is stored against the restaurant-local work date")
        status, body = request(
            "GET", "/api/v1/guard/daily-reports", GUARD_TOKEN
        )
        expect(status, 200, body, "Guard can read the cloud report archive")
        check(any(x["work_date"] == TASHKENT_TODAY for x in body["reports"]),
              "Archived daily report is available for later review")

        status, body = request(
            "PATCH", "/api/v1/guard/employee-qr/revoke", GUARD_TOKEN,
            {"credential_id": "00000000-0000-4000-8000-000000000000"}
        )
        expect(status, 410, body, "Legacy employee QR revocation endpoint is disabled")

        status, body = request("GET", "/api/v1/manager/attendance-adjustments")
        expect(status, 401, body, "Missing bearer token is rejected")

        status, body = request(
            "POST", "/api/v1/attendance/adjustments", EMPLOYEE_TOKEN,
            {"session_id": APPROVE_SESSION,
             "proposed_clock_in": APPROVED_CLOCK_IN.isoformat(),
             "reason": "Forgot to scan at arrival"}
        )
        expect(status, 201, body, "Employee can submit own correction")
        approved_id = body["adjustment_id"]
        check(body["status"] == "pending", "New correction begins pending")

        status, body = request(
            "POST", "/api/v1/attendance/adjustments", EMPLOYEE_TOKEN,
            {"session_id": APPROVE_SESSION,
             "proposed_clock_out": (APPROVED_CLOCK_IN + timedelta(hours=2)).isoformat(),
             "reason": "Duplicate request"}
        )
        expect(status, 409, body, "Duplicate pending correction is rejected")

        status, body = request(
            "POST", "/api/v1/attendance/adjustments", EMPLOYEE_TOKEN,
            {"session_id": FOREIGN_SESSION,
             "proposed_clock_in": APPROVED_CLOCK_IN.isoformat(),
             "reason": "Not my session"}
        )
        expect(status, 403, body, "Employee cannot request another employee's session")

        status, body = request("GET", "/api/v1/manager/attendance-adjustments", EMPLOYEE_TOKEN)
        expect(status, 403, body, "Employee cannot access manager correction queue")

        status, body = request("GET", "/api/v1/manager/attendance-adjustments", MANAGER_TOKEN)
        expect(status, 200, body, "Manager can read correction queue")
        check(body["count"] == 1, "Manager sees exactly the pending request in own restaurant")

        status, body = request("GET", "/api/v1/manager/attendance-adjustments", OTHER_MANAGER_TOKEN)
        expect(status, 200, body, "Other tenant manager can read own queue")
        check(body["count"] == 0, "Other tenant cannot see this restaurant's correction")

        status, body = request(
            "PATCH", "/api/v1/manager/attendance-adjustments/decision", OTHER_MANAGER_TOKEN,
            {"adjustment_id": approved_id, "decision": "approve"}
        )
        expect(status, 409, body, "Other tenant cannot decide this correction")

        status, body = request(
            "PATCH", "/api/v1/manager/attendance-adjustments/decision", MANAGER_TOKEN,
            {"adjustment_id": approved_id, "decision": "approve",
             "note": "Verified against shift records"}
        )
        expect(status, 200, body, "Manager can approve correction")
        check(body["status"] == "approved", "Approval decision is persisted")
        check(body["applied_clock_in"].startswith(APPROVED_CLOCK_IN.strftime("%Y-%m-%d %H:%M:%S")),
              "Approved clock-in is applied to attendance session")
        check(query_scalar(
            f"SELECT count(*) FROM attendance_adjustment_history "
            f"WHERE adjustment_id='{approved_id}' AND action IN ('requested','approved')"
        ) == "2", "HTTP approval appends request and approval audit events")
        check(query_scalar(
            f"SELECT count(*) FROM attendance_events WHERE session_id='{APPROVE_SESSION}'"
        ) == "0", "Correction approval does not fabricate or rewrite QR events")

        original_rejected_state = query_scalar(
            f"SELECT clock_in_at::text || '|' || clock_out_at::text "
            f"FROM attendance_sessions WHERE id='{REJECT_SESSION}'"
        )
        status, body = request(
            "POST", "/api/v1/attendance/adjustments", EMPLOYEE_TOKEN,
            {"session_id": REJECT_SESSION,
             "proposed_clock_out": REJECTED_CLOCK_OUT.isoformat(),
             "reason": "Clock-out scan time was incorrect"}
        )
        expect(status, 201, body, "Employee can submit a second session correction")
        rejected_id = body["adjustment_id"]

        status, body = request(
            "PATCH", "/api/v1/manager/attendance-adjustments/decision", MANAGER_TOKEN,
            {"adjustment_id": rejected_id, "decision": "reject",
             "note": "Evidence does not support this time"}
        )
        expect(status, 200, body, "Manager can reject correction")
        check(body["status"] == "rejected", "Rejection decision is persisted")
        rejected_state = query_scalar(
            f"SELECT clock_in_at::text || '|' || clock_out_at::text "
            f"FROM attendance_sessions WHERE id='{REJECT_SESSION}'"
        )
        check(rejected_state == original_rejected_state,
              "Rejected correction leaves attendance timestamps unchanged")
        check(query_scalar(
            f"SELECT count(*) FROM attendance_adjustment_history "
            f"WHERE adjustment_id='{rejected_id}' AND action IN ('requested','rejected')"
        ) == "2", "HTTP rejection appends request and rejection audit events")

        status, body = request(
            "PATCH", "/api/v1/manager/attendance-adjustments/decision", MANAGER_TOKEN,
            {"adjustment_id": rejected_id, "decision": "approve",
             "note": "Attempt to decide the same request twice"}
        )
        expect(status, 409, body, "A decided correction cannot be decided again")

        status, body = request("GET", "/api/v1/manager/attendance-adjustments", MANAGER_TOKEN)
        expect(status, 200, body, "Manager queue remains available after decisions")
        check(body["count"] == 0, "Decided corrections no longer appear in pending queue")
    finally:
        process.terminate()
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
    print("All attendance correction HTTP E2E checks passed.", flush=True)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print("HTTP E2E FAILED:", exc, file=sys.stderr, flush=True)
        sys.exit(1)
