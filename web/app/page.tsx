"use client";

import { FormEvent, useCallback, useEffect, useMemo, useState } from "react";
import { QRCodeSVG } from "qrcode.react";
import EmployeeQrScanner from "./EmployeeQrScanner";

type AnyRecord = Record<string, any>;
type Membership = { membership_id: string; restaurant_id: string; role: string; restaurant_name: string };
type Section = "overview" | "attendance" | "roster" | "employees" | "approvals" | "areas" | "team" | "qr" | "my";

async function api(path: string, init: RequestInit = {}) {
  const response = await fetch(`/api/asmox/v1/${path.replace(/^\//, "")}`, {
    ...init,
    headers: { "Content-Type": "application/json", ...(init.headers || {}) },
    cache: "no-store"
  });
  const data = await response.json().catch(() => ({}));
  if (!response.ok) {
    throw new Error(data?.error?.message || data?.message || `So‘rov bajarilmadi (${response.status})`);
  }
  return data;
}

function todayLocal() {
  const now = new Date();
  return `${now.getFullYear()}-${String(now.getMonth() + 1).padStart(2, "0")}-${String(now.getDate()).padStart(2, "0")}`;
}
function formatTime(value?: string | number | null) {
  if (value === null || value === undefined || value === "") return "—";
  const date = new Date(value);
  if (!Number.isFinite(date.getTime())) return "—";
  try {
    return new Intl.DateTimeFormat("uz-UZ", { hour: "2-digit", minute: "2-digit" }).format(date);
  } catch {
    return "—";
  }
}
function duration(seconds = 0) {
  const h = Math.floor(seconds / 3600);
  const m = Math.floor((seconds % 3600) / 60);
  return `${h} soat ${m} daq.`;
}
function statusLabel(status: string) {
  const labels: Record<string, string> = {
    approved: "Tasdiqlangan", pending_approval: "Tasdiq kutilmoqda",
    needs_review: "Tekshiruv kerak", rejected: "Rad etilgan",
    active: "Faoliyatda", off: "Dam / OFF", draft: "Qoralama",
    published: "E’lon qilingan", closed: "Yopilgan"
  };
  return labels[status] || status || "—";
}
function roleLabel(role: string) {
  return ({ owner: "Owner", manager: "Manager", guard: "Qorovul", employee: "Ishchi" } as Record<string, string>)[role] || role;
}

export default function HomePage() {
  const [loading, setLoading] = useState(true);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState("");
  const [notice, setNotice] = useState("");
  const [me, setMe] = useState<AnyRecord | null>(null);
  const [memberships, setMemberships] = useState<Membership[]>([]);
  const [pendingRestaurant, setPendingRestaurant] = useState("");
  const [section, setSection] = useState<Section>("overview");
  const [workDate, setWorkDate] = useState(todayLocal());
  const [attendance, setAttendance] = useState<AnyRecord>({ summary: {}, sessions: [] });
  const [roster, setRoster] = useState<AnyRecord>({ roster: {}, employees: [], work_areas: [] });
  const [assignmentDraft, setAssignmentDraft] = useState<Record<string, AnyRecord>>({});
  const [invitations, setInvitations] = useState<AnyRecord[]>([]);
  const [employees, setEmployees] = useState<AnyRecord[]>([]);
  const [employmentAction, setEmploymentAction] = useState<AnyRecord | null>(null);
  const [approvals, setApprovals] = useState<AnyRecord[]>([]);
  const [areas, setAreas] = useState<AnyRecord[]>([]);
  const [myAttendance, setMyAttendance] = useState<AnyRecord[]>([]);
  const [myDay, setMyDay] = useState<AnyRecord>({});
  const [myAssignment, setMyAssignment] = useState<AnyRecord>({});
  const [loginIdentifier, setLoginIdentifier] = useState("");
  const [loginPassword, setLoginPassword] = useState("");
  const [authMode, setAuthMode] = useState<"login" | "register" | "invite" | "employee-invite">("login");
  const [registerRole, setRegisterRole] = useState<"owner" | "employee">("owner");
  const [loginRole, setLoginRole] = useState<"owner" | "manager" | "employee">("owner");
  const [publicRestaurants, setPublicRestaurants] = useState<{ restaurant_id: string; name: string; region?: string; district?: string; address?: string; category?: string; is_claimed?: boolean }[]>([]);
  const [restaurantSearch, setRestaurantSearch] = useState("");
  const [restaurantLoading, setRestaurantLoading] = useState(false);
  const [selfEmployeeForm, setSelfEmployeeForm] = useState({ full_name: "", phone: "", email: "", password: "", restaurant_id: "" });
  const [ownerForm, setOwnerForm] = useState({ full_name: "", restaurant_name: "", phone: "", email: "", password: "" });
  const [employeeForm, setEmployeeForm] = useState({ employee_code: "", full_name: "", phone: "" });
  const [newInvitation, setNewInvitation] = useState<AnyRecord | null>(null);
  const [roleTeam, setRoleTeam] = useState<{ members: AnyRecord[]; invitations: AnyRecord[] }>({ members: [], invitations: [] });
  const [roleInviteForm, setRoleInviteForm] = useState({ phone: "", role: "manager" });
  const [newRoleInvitation, setNewRoleInvitation] = useState<AnyRecord | null>(null);
  const [roleInviteToken, setRoleInviteToken] = useState("");
  const [employeeInviteToken, setEmployeeInviteToken] = useState("");
  const [employeeInvitePassword, setEmployeeInvitePassword] = useState("");
  const [roleInviteAcceptance, setRoleInviteAcceptance] = useState({ full_name: "", password: "" });
  const [newArea, setNewArea] = useState({ code: "", name: "" });
  const [guardQr, setGuardQr] = useState<AnyRecord | null>(null);
  const [guardAttendance, setGuardAttendance] = useState<AnyRecord>({ employees: [], arrived_count: 0, working_count: 0, left_count: 0 });
  const [guardReports, setGuardReports] = useState<AnyRecord[]>([]);
  const [scannerOpen, setScannerOpen] = useState(false);
  const [rejectReason, setRejectReason] = useState("");

  const role = me?.membership?.role || "";
  const isOwner = role === "owner";
  const isManager = role === "manager";
  const isGuard = role === "guard";
  const isEmployee = role === "employee";
  const displayName = me?.user?.display_name || "ASMOX foydalanuvchisi";

  useEffect(() => {
    if (isGuard && section !== "qr") setSection("qr");
    else if (isEmployee && section !== "my") setSection("my");
    else if (isOwner && section !== "team") setSection("team");
    else if (isManager && (section === "qr" || section === "my" || section === "team")) setSection("overview");
  }, [isGuard, isEmployee, isOwner, isManager, section]);

  const loadIdentity = useCallback(async () => {
    try {
      const result = await api("me");
      setMe(result);
      if (result.membership?.role) {
        setMemberships([{ membership_id: result.membership.membership_id, restaurant_id: result.membership.restaurant_id, role: result.membership.role, restaurant_name: result.membership.restaurant_name }]);
      }
    } catch {
      setMe(null);
    } finally {
      setLoading(false);
    }
  }, []);

  const loadWorkspace = useCallback(async (activeRole: string, date: string) => {
    setError("");
    if (activeRole === "owner") {
      try {
        const team = await api("owner/role-invitations");
        setRoleTeam({ members: team.members || [], invitations: team.invitations || [] });
      } catch (e) {
        setError(e instanceof Error ? e.message : "Owner ma’lumotlarini yuklashda xatolik.");
      }
    } else if (activeRole === "manager") {
      const [a, r, i, p, w, em] = await Promise.allSettled([
        api(`manager/attendance?work_date=${date}`),
        api(`manager/daily-roster?work_date=${date}`),
        api("manager/employee-invitations"),
        api("manager/position-approvals"),
        api("manager/work-areas"),
        api("manager/employees")
      ]);
      if (a.status === "fulfilled") setAttendance(a.value);
      if (r.status === "fulfilled") {
        setRoster(r.value);
        const draft: Record<string, AnyRecord> = {};
        for (const person of (r.value.employees || []) as AnyRecord[]) {
          if (person.assignment) {
            const profile = (person.job_profiles || []).find((p: AnyRecord) => p.position_code === person.assignment.position_code);
            draft[person.employee_id] = {
              position_profile_id: profile?.profile_id || "",
              position_code: person.assignment.position_code,
              work_area_id: person.assignment.work_area_id || "",
              note: person.assignment.note || ""
            };
          }
        }
        setAssignmentDraft(draft);
      }
      if (i.status === "fulfilled") setInvitations(i.value.invitations || []);
      if (em.status === "fulfilled") setEmployees(em.value.employees || []);
      if (p.status === "fulfilled") setApprovals(p.value.pending_profiles || []);
      if (w.status === "fulfilled") setAreas(w.value.work_areas || []);
      const failed = [a, r, i, p, w, em].find(x => x.status === "rejected");
      if (failed?.status === "rejected") setError(failed.reason instanceof Error ? failed.reason.message : "Ma’lumotlarni yuklashda xatolik.");
    } else if (activeRole === "employee") {
      const [a, d, w] = await Promise.allSettled([
        api("attendance/my"), api("me/daily-status"), api("me/daily-assignment")
      ]);
      if (a.status === "fulfilled") setMyAttendance(a.value.attendance || []);
      if (d.status === "fulfilled") setMyDay(d.value);
      if (w.status === "fulfilled") setMyAssignment(w.value);
      const failed = [a, d, w].find(x => x.status === "rejected");
      if (failed?.status === "rejected") setError(failed.reason instanceof Error ? failed.reason.message : "Ma’lumotlarni yuklashda xatolik.");
    }
  }, []);

  useEffect(() => { void loadIdentity(); }, [loadIdentity]);
  useEffect(() => {
    if (me?.membership?.role) void loadWorkspace(me.membership.role, workDate);
  }, [me?.membership?.role, workDate, loadWorkspace]);

  const navItems = useMemo(() => {
    if (isOwner) return [{ id: "team" as Section, label: "Boshqaruvchilar", icon: "♙" }];
    if (isManager) {
      const items: { id: Section; label: string; icon: string }[] = [
        { id: "overview", label: "Umumiy ko‘rinish", icon: "◫" },
        { id: "attendance", label: "Davomat", icon: "◷" },
        { id: "roster", label: "Kunlik smena", icon: "▦" },
        { id: "employees", label: "Xodimlar", icon: "♙" },
        { id: "approvals", label: "Tasdiqlashlar", icon: "✓" },
        { id: "areas", label: "Ish joylari", icon: "⌘" }
      ];
      return items;
    }
    if (isGuard) return [{ id: "qr" as Section, label: "QR boshqaruvi", icon: "▧" }];
    return [{ id: "my" as Section, label: "Mening kabinetim", icon: "◉" }];
  }, [isOwner, isManager, isGuard]);

  async function finishLogin(data: AnyRecord) {
    const available = (data.memberships || []) as Membership[];
    setMemberships(available);
    if (available.length === 1) {
      await api("auth/select-restaurant", { method: "POST", body: JSON.stringify({ restaurant_id: available[0].restaurant_id }) });
      await loadIdentity();
      setNotice("Tizimga muvaffaqiyatli kirdingiz.");
    } else if (available.length > 1) {
      setPendingRestaurant(available[0].restaurant_id);
      setNotice("Ishlamoqchi bo‘lgan restoraningizni tanlang.");
    } else {
      await loadIdentity();
      setError("Hisobingizda faol restoran a’zoligi topilmadi.");
    }
  }

  async function handleLogin(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError(""); setNotice("");
    try {
      const result = await api("auth/login", { method: "POST", body: JSON.stringify({ identifier: loginIdentifier.trim(), password: loginPassword }) });
      const available = (result.memberships || []) as Membership[];
      const acceptedRoles = loginRole === "owner" ? ["owner"] : loginRole === "manager" ? ["manager"] : ["employee", "guard"];
      if (!available.some(item => acceptedRoles.includes(item.role))) {
        await api("auth/logout", { method: "POST", body: "{}" }).catch(() => undefined);
        throw new Error(loginRole === "owner"
          ? "Bu Owner akkaunti emas. Manager yoki Ishchi bo‘lsangiz, tegishli kirish turini tanlang."
          : loginRole === "manager"
            ? "Bu Manager akkaunti emas. Owner yoki Ishchi bo‘lsangiz, tegishli kirish turini tanlang."
            : "Bu akkaunt Ishchi yoki Qorovul profili emas. Owner yoki Manager bo‘lsangiz, tegishli kirish turini tanlang.");
      }
      await finishLogin(result);
    } catch (e) { setError(e instanceof Error ? e.message : "Kirish amalga oshmadi."); }
    finally { setBusy(false); }
  }

  async function handleOwnerRegistration(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError(""); setNotice("");
    try {
      const result = await api("auth/register-owner", {
        method: "POST",
        body: JSON.stringify({
          full_name: ownerForm.full_name.trim(),
          restaurant_name: ownerForm.restaurant_name.trim(),
          phone: ownerForm.phone.trim(),
          email: ownerForm.email.trim(),
          password: ownerForm.password
        })
      });
      await finishLogin(result);
      setNotice("Owner akkaunti yaratildi. ASMOX egasi kabinetiga xush kelibsiz.");
    } catch (e) {
      setError(e instanceof Error ? e.message : "Ro‘yxatdan o‘tish amalga oshmadi.");
    } finally { setBusy(false); }
  }

  async function createRoleInvitation(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError(""); setNotice(""); setNewRoleInvitation(null);
    try {
      const result = await api("owner/role-invitations", {
        method: "POST",
        body: JSON.stringify({ phone: roleInviteForm.phone.trim(), role: roleInviteForm.role })
      });
      setNewRoleInvitation(result);
      setRoleInviteForm({ phone: "", role: "manager" });
      await loadWorkspace(role, workDate);
      setNotice("Taklifnoma yaratildi. Havolani faqat taklif qilinayotgan odamga yuboring.");
    } catch (e) {
      setError(e instanceof Error ? e.message : "Taklifnoma yaratilmadi.");
    } finally { setBusy(false); }
  }

  async function revokeRoleInvitation(invitationId: string) {
    setBusy(true); setError("");
    try {
      await api("owner/role-invitations", {
        method: "PATCH", body: JSON.stringify({ invitation_id: invitationId })
      });
      await loadWorkspace(role, workDate); setNotice("Taklifnoma bekor qilindi.");
    } catch (e) { setError(e instanceof Error ? e.message : "Taklifnoma bekor qilinmadi."); }
    finally { setBusy(false); }
  }

  async function acceptRoleInvitation(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError(""); setNotice("");
    try {
      const result = await api("auth/accept-role-invitation", {
        method: "POST",
        body: JSON.stringify({
          token: roleInviteToken,
          full_name: roleInviteAcceptance.full_name.trim(),
          password: roleInviteAcceptance.password
        })
      });
      await finishLogin(result);
      setNotice("Taklifnoma qabul qilindi. Sizga berilgan profil faollashtirildi.");
    } catch (e) { setError(e instanceof Error ? e.message : "Taklifnomani qabul qilib bo‘lmadi."); }
    finally { setBusy(false); }
  }

  async function acceptEmployeeInvitation(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError(""); setNotice("");
    try {
      await api("auth/accept-employee-invitation", {
        method: "POST",
        body: JSON.stringify({ token: employeeInviteToken, password: employeeInvitePassword })
      });
      await loadIdentity();
      setAuthMode("login");
      setLoginRole("employee");
      setNotice("Ishchi akkauntingiz faollashtirildi. Endi Ishchi sifatida tizimga kiring.");
    } catch (e) { setError(e instanceof Error ? e.message : "Ishchi taklifnomasini faollashtirib bo‘lmadi."); }
    finally { setBusy(false); }
  }

  async function copyEmployeeInvitationLink(token: string) {
    const url = `${window.location.origin}/#employee-invite=${token}`;
    try {
      await navigator.clipboard.writeText(url);
      setNotice("Xodim taklifnomasi havolasi nusxalandi.");
    } catch { setNotice(url); }
  }

  async function copyRoleInvitationLink(token: string) {
    const url = `${window.location.origin}/#role-invite=${token}`;
    try {
      await navigator.clipboard.writeText(url);
      setNotice("Taklif havolasi nusxalandi. Uni faqat taklif qilingan odamga yuboring.");
    } catch {
      setNotice(url);
    }
  }

  function openEmployeeSignup() {
    setAuthMode("register"); setRegisterRole("employee"); setError(""); setNotice("");
  }

  useEffect(() => {
    const hash = window.location.hash;
    const employeeMatch = hash.match(/^#employee-invite=([a-f0-9]{64})$/i);
    const roleMatch = hash.match(/^#role-invite=([a-f0-9]{64})$/i);
    if (employeeMatch) {
      setEmployeeInviteToken(employeeMatch[1]);
      setAuthMode("employee-invite");
      window.history.replaceState(null, "", window.location.pathname + window.location.search);
    } else if (roleMatch) {
      setRoleInviteToken(roleMatch[1]);
      setAuthMode("invite");
      window.history.replaceState(null, "", window.location.pathname + window.location.search);
    }
  }, []);

  useEffect(() => {
    if (authMode !== "register" || registerRole !== "employee") return;
    let active = true;
    const timer = window.setTimeout(async () => {
      setRestaurantLoading(true);
      try {
        const suffix = restaurantSearch.trim()
          ? `?q=${encodeURIComponent(restaurantSearch.trim())}`
          : "";
        const result = await api(`restaurants${suffix}`);
        if (!active) return;
        const list = (result.restaurants || []) as { restaurant_id: string; name: string; region?: string; district?: string; address?: string; category?: string; is_claimed?: boolean }[];
        setPublicRestaurants(list);
        setSelfEmployeeForm(form => ({
          ...form,
          restaurant_id: list.some(item => item.restaurant_id === form.restaurant_id)
            ? form.restaurant_id : (list[0]?.restaurant_id || "")
        }));
      } catch (e) {
        if (active) setError(e instanceof Error ? e.message : "Restoranlar ro‘yxatini yuklab bo‘lmadi.");
      } finally {
        if (active) setRestaurantLoading(false);
      }
    }, 250);
    return () => { active = false; window.clearTimeout(timer); };
  }, [authMode, registerRole, restaurantSearch]);

  async function handleEmployeeRegistration(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError(""); setNotice("");
    try {
      const result = await api("auth/register-employee", {
        method: "POST",
        body: JSON.stringify({
          full_name: selfEmployeeForm.full_name.trim(),
          phone: selfEmployeeForm.phone.trim(),
          email: selfEmployeeForm.email.trim(),
          password: selfEmployeeForm.password,
          restaurant_id: selfEmployeeForm.restaurant_id
        })
      });
      await finishLogin(result);
      await api("me/position-profiles", {
        method: "POST",
        body: JSON.stringify({ position_code: "runner", profile_data: {} })
      });
      setNotice("Xodim hisobi yaratildi. Runner lavozimingiz Manager tasdig‘iga yuborildi.");
    } catch (e) {
      setError(e instanceof Error ? e.message : "Xodim sifatida ro‘yxatdan o‘tish amalga oshmadi.");
    } finally { setBusy(false); }
  }

  async function chooseRestaurant() {
    setBusy(true); setError("");
    try {
      await api("auth/select-restaurant", { method: "POST", body: JSON.stringify({ restaurant_id: pendingRestaurant }) });
      await loadIdentity(); setNotice("Restoran tanlandi.");
    } catch (e) { setError(e instanceof Error ? e.message : "Restoran tanlanmadi."); }
    finally { setBusy(false); }
  }

  async function logout() {
    setBusy(true);
    try { await api("auth/logout", { method: "POST", body: "{}" }); } catch {}
    setMe(null); setMemberships([]); setSection("overview"); setBusy(false);
  }

  async function refresh() {
    if (!role) return;
    setBusy(true);
    try { await loadWorkspace(role, workDate); setNotice("Ma’lumotlar yangilandi."); }
    finally { setBusy(false); }
  }

  async function createEmployee(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError(""); setNotice(""); setNewInvitation(null);
    try {
      const result = await api("manager/employees", { method: "POST", body: JSON.stringify(employeeForm) });
      setNewInvitation(result); setEmployeeForm({ employee_code: "", full_name: "", phone: "" });
      await loadWorkspace(role, workDate); setNotice("Xodim taklifnomasi yaratildi. Tokenni xavfsiz saqlang.");
    } catch (e) { setError(e instanceof Error ? e.message : "Xodim yaratilmadi."); }
    finally { setBusy(false); }
  }

  function beginEmploymentChange(employee: AnyRecord, status: "active" | "paused" | "terminated") {
    setEmploymentAction({ employee_id: employee.employee_id, full_name: employee.full_name, status, reason: status === "active" ? "rehired" : status === "paused" ? "temporary_leave" : "dismissed", note: "" });
    setError("");
  }

  async function saveEmploymentChange() {
    if (!employmentAction) return;
    setBusy(true); setError(""); setNotice("");
    try {
      await api("manager/employees/status", { method: "PATCH", body: JSON.stringify({ employee_id: employmentAction.employee_id, status: employmentAction.status, reason: employmentAction.reason, note: employmentAction.note || "" }) });
      setEmploymentAction(null);
      await loadWorkspace(role, workDate);
      setNotice("Xodimning mehnat holati saqlandi.");
    } catch (e) {
      setError(e instanceof Error ? e.message : "Xodim holatini o‘zgartirib bo‘lmadi.");
    } finally { setBusy(false); }
  }

  async function decideApproval(profileId: string, decision: "approve" | "reject") {
    const reason = decision === "reject" ? rejectReason.trim() : "";
    if (decision === "reject" && reason.length < 3) { setError("Rad etish sababi kamida 3 ta belgidan iborat bo‘lsin."); return; }
    setBusy(true); setError("");
    try {
      await api("manager/position-approvals", { method: "PATCH", body: JSON.stringify({ profile_id: profileId, decision, ...(reason ? { reason } : {}) }) });
      setRejectReason(""); await loadWorkspace(role, workDate); setNotice("Qaror saqlandi.");
    } catch (e) { setError(e instanceof Error ? e.message : "Qaror saqlanmadi."); }
    finally { setBusy(false); }
  }

  async function createWorkArea(event: FormEvent) {
    event.preventDefault(); setBusy(true); setError("");
    try {
      await api("manager/work-areas", { method: "POST", body: JSON.stringify(newArea) });
      setNewArea({ code: "", name: "" }); await loadWorkspace(role, workDate); setNotice("Ish joyi qo‘shildi.");
    } catch (e) { setError(e instanceof Error ? e.message : "Ish joyi qo‘shilmadi."); }
    finally { setBusy(false); }
  }

  async function saveRoster() {
    const assignments = rosterEmployees
      .filter((person: AnyRecord) => person.day_status !== "off")
      .map((person: AnyRecord) => {
        const draft = assignmentDraft[person.employee_id];
        if (!draft?.work_area_id || !draft?.position_profile_id) return null;
        return {
          employee_id: person.employee_id,
          position_profile_id: draft.position_profile_id,
          position_code: draft.position_code,
          work_area_id: draft.work_area_id,
          note: draft.note || ""
        };
      })
      .filter(Boolean);
    setBusy(true); setError("");
    try {
      await api("manager/daily-roster", {
        method: "PUT",
        body: JSON.stringify({ work_date: workDate, assignments })
      });
      await loadWorkspace(role, workDate);
      setNotice("Kunlik smena saqlandi.");
    } catch (e) { setError(e instanceof Error ? e.message : "Smena saqlanmadi."); }
    finally { setBusy(false); }
  }

  async function changeRosterState(action: "publish" | "close") {
    setBusy(true); setError("");
    try {
      await api(`manager/daily-roster/${action}?work_date=${workDate}`, { method: "POST", body: "{}" });
      await loadWorkspace(role, workDate);
      setNotice(action === "publish" ? "Smena xodimlarga e’lon qilindi." : "Kunlik smena yopildi.");
    } catch (e) { setError(e instanceof Error ? e.message : "Smena holati o‘zgartirilmadi."); }
    finally { setBusy(false); }
  }

  async function setDayStatus(employeeId: string, status: "active" | "off") {
    setBusy(true); setError("");
    try {
      await api("manager/daily-status", { method: "PUT", body: JSON.stringify({ work_date: workDate, employee_id: employeeId, status }) });
      await loadWorkspace(role, workDate); setNotice(status === "off" ? "Xodim dam olishga belgilandi." : "Xodim faoliyatga qaytarildi.");
    } catch (e) { setError(e instanceof Error ? e.message : "Kunlik holat o‘zgartirilmadi."); }
    finally { setBusy(false); }
  }

  const refreshGuardQr = useCallback(async () => {
    try {
      const result = await api("guard/attendance-qr", { method: "POST", body: "{}" });
      setGuardQr(result);
      setError("");
    } catch (e) {
      setError(e instanceof Error ? e.message : "Qorovul QR-kodi chiqarilmadi.");
    }
  }, []);

  const loadGuardAttendance = useCallback(async () => {
    try {
      const result = await api(`guard/attendance?work_date=${todayLocal()}`);
      setGuardAttendance(result);
    } catch (e) {
      setError(e instanceof Error ? e.message : "Davomat ro‘yxatini yuklab bo‘lmadi.");
    }
  }, []);

  const loadGuardReports = useCallback(async () => {
    try {
      const result = await api("guard/daily-reports");
      setGuardReports(result.reports || []);
    } catch (e) {
      setError(e instanceof Error ? e.message : "Hisobotlar arxivini yuklab bo‘lmadi.");
    }
  }, []);

  useEffect(() => {
    if (!isGuard || section !== "qr") return;
    void refreshGuardQr();
    void loadGuardAttendance();
    void loadGuardReports();
    const qrTimer = window.setInterval(() => { void refreshGuardQr(); }, 40000);
    const attendanceTimer = window.setInterval(() => { void loadGuardAttendance(); }, 10000);
    return () => {
      window.clearInterval(qrTimer);
      window.clearInterval(attendanceTimer);
    };
  }, [isGuard, section, refreshGuardQr, loadGuardAttendance, loadGuardReports]);

  const handleEmployeeQrScan = useCallback(async (qrToken: string) => {
    setBusy(true); setError("");
    try {
      const result = await api("me/attendance-scan", {
        method: "POST",
        body: JSON.stringify({ qr_token: qrToken })
      });
      setScannerOpen(false);
      const recordedAt = result.recorded_at ?? result.scanned_at ?? result.clock_in_at ?? result.clock_out_at ?? null;
      setNotice(`${result.message || "Davomat muvaffaqiyatli qayd etildi."} Vaqt: ${formatTime(recordedAt)}.`);
      try {
        const history = await api("attendance/my");
        setMyAttendance(Array.isArray(history.attendance) ? history.attendance : []);
      } catch {
        // Attendance scan is already committed; a history refresh failure must not undo its success notice.
      }
    } catch (e) {
      setScannerOpen(false);
      setError(e instanceof Error ? e.message : "Davomat QR-kodi qabul qilinmadi.");
    } finally {
      setBusy(false);
    }
  }, []);

  const handleScannerError = useCallback((message: string) => setError(message), []);

  async function closeGuardDailyReport() {
    setBusy(true); setError("");
    try {
      const result = await api("guard/daily-reports/close", { method: "POST", body: JSON.stringify({}) });
      await loadGuardReports();
      setNotice(`Kunlik hisobot bulut arxiviga saqlandi: ${result.work_date}.`);
    } catch (e) {
      setError(e instanceof Error ? e.message : "Kunlik hisobot arxivlanmadi.");
    } finally {
      setBusy(false);
    }
  }

  if (loading) return <div className="screen-center"><div className="loader" /><span>ASMOX yuklanmoqda…</span></div>;

  if (!me) return (
    <main className="auth-shell">
      <section className="auth-art">
        <div className="brand"><span className="brand-mark">A</span><span>ASMOX</span></div>
        <div className="auth-copy">
          <span className="eyebrow">RESTAURANT OPERATING SYSTEM</span>
          <h1>Restoraningiz.<br /><em>Bitta boshqaruvda.</em></h1>
          <p>Xodimlar, davomat va kundalik operatsiyalarni yagona tizimda nazorat qiling.</p>
          <div className="auth-points"><span>01 <b>Davomat nazorati</b></span><span>02 <b>Jamoa boshqaruvi</b></span><span>03 <b>Shaffof hisobotlar</b></span></div>
        </div>
        <div className="auth-foot">ONE PLATFORM. EVERY RESTAURANT.</div>
      </section>
      <section className="auth-form-wrap">
        <div className="auth-card">
          <div className="mobile-brand brand"><span className="brand-mark">A</span><span>ASMOX</span></div>
          <span className="eyebrow">{authMode === "login" ? "XUSH KELIBSIZ" : authMode === "invite" ? "MAXSUS TAKLIFNOMA" : "ASMOX AKKAUNTI"}</span>
          {authMode !== "invite" && <div className="auth-tabs">
            <button type="button" className={authMode === "login" ? "auth-tab active" : "auth-tab"} onClick={() => { setAuthMode("login"); setError(""); setNotice(""); }}>Kirish</button>
            <button type="button" className={authMode === "register" ? "auth-tab active" : "auth-tab"} onClick={() => { setAuthMode("register"); setError(""); setNotice(""); }}>Ro‘yxatdan o‘tish</button>
          </div>}
          {authMode === "login" ? (
            <form onSubmit={handleLogin}>
              <h2>Akkauntga kirish</h2>
              <p className="muted">Profilingizni tanlang va akkaunt ma’lumotlarini kiriting.</p>
              <div className="auth-tabs role-tabs" aria-label="Kirish profili">
                <button type="button" className={loginRole === "owner" ? "auth-tab active" : "auth-tab"} onClick={() => { setLoginRole("owner"); setError(""); }}>Owner</button>
                <button type="button" className={loginRole === "manager" ? "auth-tab active" : "auth-tab"} onClick={() => { setLoginRole("manager"); setError(""); }}>Manager</button>
                <button type="button" className={loginRole === "employee" ? "auth-tab active" : "auth-tab"} onClick={() => { setLoginRole("employee"); setError(""); }}>Ishchi</button>
              </div>
              <label>Telefon yoki email<input autoComplete="username" value={loginIdentifier} onChange={e => setLoginIdentifier(e.target.value)} placeholder="+998 90 123 45 67" required /></label>
              <label>Parol<input autoComplete="current-password" type="password" value={loginPassword} onChange={e => setLoginPassword(e.target.value)} placeholder="Parolingiz" required /></label>
              {error && <div className="alert error">{error}</div>}
              {notice && <div className="alert success">{notice}</div>}
              <button className="primary full" disabled={busy}>{busy ? "Kirilmoqda…" : (loginRole === "owner" ? "Owner sifatida kirish" : loginRole === "manager" ? "Manager sifatida kirish" : "Ishchi sifatida kirish")} <span>→</span></button>
            </form>
          ) : authMode === "employee-invite" ? (
            <form onSubmit={acceptEmployeeInvitation}>
              <h2>Ishchi taklifnomasini qabul qilish</h2>
              <p className="muted">Manager sizni restoran xodimi sifatida qo‘shdi. Taklifnomani faollashtirish uchun shaxsiy parolingizni yarating.</p>
              <label>Yangi parol (kamida 12 belgi)<input autoComplete="new-password" type="password" value={employeeInvitePassword} onChange={e => setEmployeeInvitePassword(e.target.value)} minLength={12} maxLength={128} required /></label>
              {error && <div className="alert error">{error}</div>}
              <button className="primary full" disabled={busy}>{busy ? "Faollashtirilmoqda…" : "Ishchi akkauntini faollashtirish"} <span>→</span></button>
            </form>
          ) : authMode === "invite" ? (
            <form onSubmit={acceptRoleInvitation}>
              <h2>Taklifnomani qabul qilish</h2>
              <p className="muted">Restoran rahbari sizni alohida Manager yoki Qorovul profiliga taklif qildi. Profil turi taklifnomada belgilanadi.</p>
              <label>Ism va familiya<input autoComplete="name" value={roleInviteAcceptance.full_name} onChange={e => setRoleInviteAcceptance({ ...roleInviteAcceptance, full_name: e.target.value })} placeholder="Ism Familiya" minLength={2} maxLength={160} required /></label>
              <label>Yangi parol (kamida 12 belgi)<input autoComplete="new-password" type="password" value={roleInviteAcceptance.password} onChange={e => setRoleInviteAcceptance({ ...roleInviteAcceptance, password: e.target.value })} minLength={12} maxLength={128} placeholder="Kuchli parol yarating" required /></label>
              {error && <div className="alert error">{error}</div>}
              {notice && <div className="alert success">{notice}</div>}
              <button className="primary full" disabled={busy}>{busy ? "Faollashtirilmoqda…" : "Taklifnomani qabul qilish"} <span>→</span></button>
              <button type="button" className="secondary full" onClick={() => { setAuthMode("login"); setRoleInviteToken(""); setError(""); setNotice(""); }}>Kirish sahifasiga qaytish</button>
            </form>
          ) : (
            <>
              <div className="auth-tabs role-tabs" aria-label="Ro‘yxatdan o‘tish profili">
                <button type="button" className={registerRole === "owner" ? "auth-tab active" : "auth-tab"} onClick={() => { setRegisterRole("owner"); setError(""); setNotice(""); }}>Owner</button>
                <button type="button" className={registerRole === "employee" ? "auth-tab active" : "auth-tab"} onClick={() => { setRegisterRole("employee"); setError(""); setNotice(""); }}>Ishchi</button>
              </div>
              {registerRole === "owner" ? (
                <form onSubmit={handleOwnerRegistration}>
                  <h2>Owner akkauntini yarating</h2>
                  <p className="muted">Restoraningizni ASMOX tizimiga ulang va Owner kabinetini oching. Manager keyin Owner tomonidan tayinlanadi.</p>
                  <label>Ism va familiya<input autoComplete="name" value={ownerForm.full_name} onChange={e => setOwnerForm({ ...ownerForm, full_name: e.target.value })} placeholder="Ism Familiya" minLength={2} maxLength={160} required /></label>
                  <label>Restoran nomi<input value={ownerForm.restaurant_name} onChange={e => setOwnerForm({ ...ownerForm, restaurant_name: e.target.value })} placeholder="Masalan, Oqtepa" maxLength={160} required /></label>
                  <label>Telefon<input autoComplete="tel" type="tel" value={ownerForm.phone} onChange={e => setOwnerForm({ ...ownerForm, phone: e.target.value })} placeholder="+998 90 123 45 67" /></label>
                  <label>Email<input autoComplete="email" type="email" value={ownerForm.email} onChange={e => setOwnerForm({ ...ownerForm, email: e.target.value })} placeholder="name@example.com" /></label>
                  <label>Parol (kamida 12 belgi)<input autoComplete="new-password" type="password" value={ownerForm.password} onChange={e => setOwnerForm({ ...ownerForm, password: e.target.value })} minLength={12} maxLength={128} placeholder="Kuchli parol yarating" required /></label>
                  <p className="muted small">Telefon yoki emaildan kamida bittasini kiriting.</p>
                  {error && <div className="alert error">{error}</div>}
                  {notice && <div className="alert success">{notice}</div>}
                  <button className="primary full" disabled={busy || (!ownerForm.phone.trim() && !ownerForm.email.trim())}>{busy ? "Hisob yaratilmoqda…" : "Owner akkauntini yaratish"} <span>→</span></button>
                </form>
              ) : (
                <div className="auth-invitation-notice">
                  <h2>Ishchi akkauntini faollashtirish</h2>
                  <p className="muted">Xavfsizlik uchun ishchi o‘zi mustaqil akkaunt ocholmaydi. Avval Manager sizni xodim sifatida tizimga qo‘shishi va shaxsiy taklifnoma yuborishi kerak.</p>
                  <p className="muted">Taklifnoma havolasi orqali akkauntingizni faollashtiring. Manager bergan login ma’lumotlari bilan esa faqat <b>Kirish → Ishchi</b> bo‘limidan kiring.</p>
                  {error && <div className="alert error">{error}</div>}
                  {notice && <div className="alert success">{notice}</div>}
                  <button type="button" className="secondary full" onClick={() => { setAuthMode("login"); setLoginRole("employee"); setError(""); setNotice(""); }}>Ishchi sifatida kirish</button>
                </div>

              )}
            </>
          )}
          <div className="secure-note"><span>◈</span> Himoyalangan sessiya · ASMOX</div>
        </div>
        {memberships.length > 1 && <div className="modal-backdrop"><div className="modal-card"><span className="eyebrow">RESTORAN TANLASH</span><h3>Ish joyini tanlang</h3><select value={pendingRestaurant} onChange={e => setPendingRestaurant(e.target.value)}>{memberships.map(m => <option key={m.restaurant_id} value={m.restaurant_id}>{m.restaurant_name} · {roleLabel(m.role)}</option>)}</select><button className="primary full" onClick={chooseRestaurant} disabled={busy}>Davom etish</button></div></div>}
      </section>
    </main>
  );

  const title = navItems.find(x => x.id === section)?.label || "Umumiy ko‘rinish";
  const summary = attendance.summary || {};
  const sessions: AnyRecord[] = attendance.sessions || [];
  const rosterEmployees: AnyRecord[] = roster.employees || [];

  return (
    <main className="app-shell">
      <aside className="sidebar">
        <div className="brand"><span className="brand-mark">A</span><span>ASMOX</span></div>
        <div className="workspace-label">ISH JOYI</div>
        <div className="restaurant-chip"><span className="restaurant-avatar">{(me.membership?.restaurant_name || "R").slice(0,1).toUpperCase()}</span><span><b>{me.membership?.restaurant_name || "Restoran"}</b><small>{roleLabel(role)}</small></span><span className="chevron">⌄</span></div>
        <div className="nav-caption">BOSHQARUV</div>
        <nav className="side-nav">
          {navItems.map(item => <button key={item.id} className={section === item.id ? "nav-item active" : "nav-item"} onClick={() => { setSection(item.id); setError(""); }}><span className="nav-icon">{item.icon}</span>{item.label}{item.id === "approvals" && approvals.length > 0 && <i className="nav-count">{approvals.length}</i>}</button>)}
        </nav>
        <div className="sidebar-bottom"><div className="support-card"><span className="support-icon">✳</span><b>ASMOX yordam</b><small>Operatsiyalar nazorati</small></div><div className="user-row"><div className="user-avatar">{displayName.slice(0,1).toUpperCase()}</div><div className="user-meta"><b>{displayName}</b><small>{roleLabel(role)}</small></div><button type="button" className="logout-button" title="Akkauntdan chiqish" onClick={logout} disabled={busy}>↪ Akkauntdan chiqish</button></div></div>
      </aside>

      <section className="main-area">
        <header className="topbar"><div className="breadcrumb"><span>ASMOX</span><b>/</b>{title}</div><div className="top-actions"><span className="live-indicator"><i /> Tizim faol</span><button className="icon-button" onClick={refresh} title="Yangilash" disabled={busy}>↻</button><button type="button" className="logout-button" onClick={logout} disabled={busy}>Akkauntdan chiqish</button><div className="top-avatar">{displayName.slice(0,1).toUpperCase()}</div></div></header>
        <div className="page-content">
          <div className="page-heading"><div><span className="eyebrow">{isOwner ? "OWNER KABINETI" : isManager ? "MANAGER BOSHQARUV MARKAZI" : isGuard ? "XAVFSIZLIK VA DAVOMAT" : "SHAXSIY KABINET"}</span><h1>{section === "overview" ? "Xayrli kun, " + displayName.split(" ")[0] : title}</h1><p>{isOwner ? "Restoran egasi sifatida Manager va Qorovul vakolatlarini boshqaring." : isManager ? "Restoran faoliyati va jamoangiz natijalarini bir joydan kuzating." : isGuard ? "Xodimlarning shaxsiy QR-kodlarini xavfsiz boshqaring." : "O‘zingizga tegishli ish ma’lumotlari."}</p></div><div className="heading-actions">{isManager && <label className="date-control"><span>ISH KUNI</span><input type="date" value={workDate} onChange={e => setWorkDate(e.target.value)} /></label>}<button className="secondary" onClick={refresh} disabled={busy}>↻ <span>Yangilash</span></button></div></div>
          {error && <div className="alert error page-alert">{error}</div>}
          {notice && <div className="alert success page-alert">{notice}<button onClick={() => setNotice("")}>×</button></div>}

          {isManager && section === "overview" && <>
            <div className="metric-grid">
              <Metric label="Bugun kelganlar" value={summary.present ?? "—"} detail="Davomat qayd etilgan" icon="◷" />
              <Metric label="Hozir ishda" value={summary.working_now ?? "—"} detail="Faol ish sessiyasi" icon="⌁" tone="teal" />
              <Metric label="Tasdiq kutilmoqda" value={summary.awaiting_approval ?? "—"} detail="Manager qarorini kutmoqda" icon="◌" tone="amber" />
              <Metric label="Tasdiqlangan" value={summary.approved ?? "—"} detail="Yakunlangan davomat" icon="✓" tone="blue" />
            </div>
            <div className="content-grid">
              <section className="panel attendance-panel"><div className="panel-head"><div><span className="eyebrow">BUGUNGI NAZORAT</span><h3>So‘nggi davomatlar</h3></div><button className="text-button" onClick={() => setSection("attendance")}>Barchasi <span>→</span></button></div><AttendanceTable rows={sessions.slice(0,6)} onApprove={id => api("manager/attendance/decision",{method:"PATCH",body:JSON.stringify({session_id:id,decision:"approve"})}).then(()=>loadWorkspace(role,workDate)).catch(e=>setError(e.message))} /></section>
              <section className="panel side-summary"><div className="panel-head"><div><span className="eyebrow">JAMOA</span><h3>Kunlik holat</h3></div><span className="soft-pill">{rosterEmployees.length} xodim</span></div><div className="summary-line"><span>Faoliyatda</span><b>{rosterEmployees.filter(x=>x.day_status!=="off").length}</b></div><div className="summary-line"><span>Dam olishda</span><b>{rosterEmployees.filter(x=>x.day_status==="off").length}</b></div><div className="summary-line"><span>Biriktirilgan ish joyi</span><b>{rosterEmployees.filter(x=>x.assignment).length}</b></div><div className="summary-footer"><span className="status-dot" /> {statusLabel(roster.roster?.status || "not_created")}</div></section>
            </div>
            <section className="panel"><div className="panel-head"><div><span className="eyebrow">TEZKOR AMALLAR</span><h3>Boshqaruv</h3></div></div><div className="quick-grid"><QuickAction icon="♙" title="Xodim qo‘shish" desc="Yangi xodim va taklifnoma" onClick={()=>setSection("employees")} /><QuickAction icon="▦" title="Kunlik smena" desc="Ish joylarini taqsimlash" onClick={()=>setSection("roster")} /><QuickAction icon="✓" title="Tasdiqlashlar" desc={`${approvals.length} ta kutilayotgan so‘rov`} onClick={()=>setSection("approvals")} /></div></section>
          </>}

          {isManager && section === "attendance" && <section className="panel"><div className="panel-head"><div><span className="eyebrow">DAVOMAT HISOBOTI</span><h3>{workDate} · {sessions.length} ta sessiya</h3></div><div className="status-legend"><span><i className="dot green" /> Tasdiqlangan</span><span><i className="dot amber" /> Kutilmoqda</span></div></div><AttendanceTable rows={sessions} onApprove={id=>api("manager/attendance/decision",{method:"PATCH",body:JSON.stringify({session_id:id,decision:"approve"})}).then(()=>loadWorkspace(role,workDate)).catch(e=>setError(e.message))} /></section>}

          {isManager && section === "roster" && <section className="panel"><div className="panel-head"><div><span className="eyebrow">KUNLIK TASHKILOT</span><h3>Xodimlar va ish joylari</h3></div><div className="roster-toolbar"><span className="soft-pill">{statusLabel(roster.roster?.status || "not_created")}</span><button className="primary compact" disabled={busy} onClick={saveRoster}>Smenani saqlash</button>{roster.roster?.status==="draft"&&<button className="secondary compact" disabled={busy} onClick={()=>changeRosterState("publish")}>E’lon qilish</button>}{roster.roster?.status==="published"&&<button className="danger-button compact" disabled={busy} onClick={()=>changeRosterState("close")}>Smenani yopish</button>}</div></div><div className="roster-list">{rosterEmployees.map((person:AnyRecord)=>{const eligible=(person.job_profiles||[]).find((p:AnyRecord)=>p.position_code==="runner"||p.position_code==="waiter");const draft=assignmentDraft[person.employee_id]||{};return <div className="roster-row" key={person.employee_id}><div className="person-avatar">{person.full_name?.slice(0,1)}</div><div className="person-info"><b>{person.full_name}</b><small>{person.employee_code} · {(person.job_profiles||[]).map((p:AnyRecord)=>p.position_name).join(", ") || "Lavozim belgilanmagan"}</small></div><span className={person.day_status==="off"?"state-tag off":"state-tag active"}>{statusLabel(person.day_status)}</span>{person.day_status!=="off"&&eligible?<select className="assignment-select" value={draft.work_area_id||""} onChange={e=>setAssignmentDraft({...assignmentDraft,[person.employee_id]:{position_profile_id:eligible.profile_id,position_code:eligible.position_code,work_area_id:e.target.value,note:draft.note||""}})}><option value="">Ish joyini tanlang</option>{(roster.work_areas||[]).map((area:AnyRecord)=><option key={area.id} value={area.id}>{area.name}</option>)}</select>:<span className="assignment-name">{person.day_status==="off"?"Dam olish kuni":person.assignment?.work_area_name||"Ish joyi belgilanmaydi"}</span>}<button className="small-button" disabled={busy} onClick={()=>setDayStatus(person.employee_id,person.day_status==="off"?"active":"off")}>{person.day_status==="off"?"Faol qilish":"Dam berish"}</button></div>})}{rosterEmployees.length===0&&<Empty text="Tanlangan kunda xodimlar ro‘yxati bo‘sh."/>}</div><div className="panel-note">Faqat Runner va Ofitsiant xodimlariga ish joyi biriktiriladi. Bir ish joyida bir nechta xodim ishlashi mumkin. OFF xodimga smena biriktirilmaydi. Boshqa lavozimlar uchun ish joyi taqsimoti qo‘llanmaydi.</div></section>}

          {isManager && section === "employees" && <div className="content-grid employee-grid">
            <section className="panel"><div className="panel-head"><div><span className="eyebrow">JAMOANI KENGAYTIRISH</span><h3>Yangi xodim</h3></div></div><form className="stack-form" onSubmit={createEmployee}><label>Xodim kodi<input value={employeeForm.employee_code} onChange={e=>setEmployeeForm({...employeeForm,employee_code:e.target.value})} placeholder="EMP-001" required /></label><label>To‘liq ism<input value={employeeForm.full_name} onChange={e=>setEmployeeForm({...employeeForm,full_name:e.target.value})} placeholder="Ism Familiya" required /></label><label>Telefon<input value={employeeForm.phone} onChange={e=>setEmployeeForm({...employeeForm,phone:e.target.value})} placeholder="+998901234567" required /></label><button className="primary" disabled={busy}>Taklifnoma yaratish <span>→</span></button></form>{newInvitation&&<div className="invitation-result"><b>Taklifnoma tayyor</b><span>{newInvitation.employee?.full_name} · {newInvitation.employee?.employee_code}</span><small>Bir martalik maxfiy token. Xodimga xavfsiz kanal orqali yuboring.</small><code>{newInvitation.invitation?.token}</code><button type="button" className="secondary" onClick={()=>void copyEmployeeInvitationLink(newInvitation.invitation?.token || "")}>Ishchiga yuborish uchun havolani nusxalash</button></div>}</section>
            <section className="panel"><div className="panel-head"><div><span className="eyebrow">TAKLIFNOMALAR</span><h3>Taklifnoma holati</h3></div><span className="soft-pill">{invitations.length} ta</span></div><div className="simple-list">{invitations.map((inv:AnyRecord)=><div className="simple-row" key={inv.invitation_id}><div className="person-avatar">{inv.full_name?.slice(0,1)}</div><div className="person-info"><b>{inv.full_name}</b><small>{inv.employee_code} · {inv.phone}</small></div><span className={"state-tag " + (inv.status==="accepted"?"active":"off")}>{statusLabel(inv.status)}</span></div>)}{invitations.length===0&&<Empty text="Hozircha taklifnomalar yo‘q."/>}</div></section>
            <section className="panel employee-lifecycle"><div className="panel-head"><div><span className="eyebrow">XODIMLARNI BOSHQARISH</span><h3>Ish holati va ishdan bo‘shatish</h3></div><span className="soft-pill">{employees.length} ta</span></div>
              <div className="simple-list">{employees.map((person:AnyRecord)=><div className="employee-lifecycle-row" key={person.employee_id}>
                <div className="person-avatar">{person.full_name?.slice(0,1)}</div>
                <div className="person-info"><b>{person.full_name}</b><small>{person.employee_code} · {person.phone || "Telefon yo‘q"}</small><small>{person.employment_status==="active"?"Faol":person.employment_status==="paused"?"Vaqtincha to‘xtatilgan":"Ishdan bo‘shatilgan"}{person.terminated_at ? " · " + String(person.terminated_at).slice(0,10) : ""}</small></div>
                <span className={"state-tag " + (person.employment_status==="active"?"active":person.employment_status==="paused"?"pending":"off")}>{person.employment_status==="active"?"Faol":person.employment_status==="paused"?"Tanaffusda":"Bo‘shatilgan"}</span>
                <div className="employee-lifecycle-actions">{person.employment_status==="active"?<><button className="small-button" disabled={busy} onClick={()=>beginEmploymentChange(person,"paused")}>Vaqtincha to‘xtatish</button><button className="reject-button" disabled={busy} onClick={()=>beginEmploymentChange(person,"terminated")}>Ishdan bo‘shatish</button></>:<button className="approve-button" disabled={busy} onClick={()=>beginEmploymentChange(person,"active")}>Qayta faollashtirish</button>}</div>
              </div>)}{employees.length===0&&<Empty text="Hali xodimlar qo‘shilmagan."/>}</div>
              {employmentAction&&<div className="employment-action-form"><div className="panel-head"><div><span className="eyebrow">HOLATNI TASDIQLASH</span><h3>{employmentAction.full_name}</h3></div><button type="button" className="text-button" onClick={()=>setEmploymentAction(null)}>Bekor qilish</button></div>
                <label>Sabab<select value={employmentAction.reason} onChange={e=>setEmploymentAction({...employmentAction,reason:e.target.value})}>
                  {employmentAction.status==="active"?<option value="rehired">Qayta ishga qabul qilindi</option>:employmentAction.status==="paused"?<><option value="temporary_leave">Vaqtincha ta’til/tanaffus</option><option value="disciplinary">Intizomiy sabab</option><option value="other">Boshqa</option></>:<><option value="dismissed">Ish beruvchi qarori bilan</option><option value="resigned">O‘z xohishi bilan</option><option value="contract_ended">Shartnoma muddati tugadi</option><option value="mutual_agreement">O‘zaro kelishuv</option><option value="no_show">Ishga kelmaslik</option><option value="disciplinary">Intizomiy sabab</option><option value="other">Boshqa</option></>}
                </select></label>
                <label>Izoh (ixtiyoriy)<input value={employmentAction.note} onChange={e=>setEmploymentAction({...employmentAction,note:e.target.value})} maxLength={500} placeholder="Qo‘shimcha izoh..." /></label>
                <button type="button" className={employmentAction.status==="terminated"?"danger-button":"primary"} disabled={busy} onClick={()=>void saveEmploymentChange()}>{employmentAction.status==="terminated"?"Ishdan bo‘shatishni tasdiqlash":employmentAction.status==="paused"?"Vaqtincha to‘xtatish":"Qayta faollashtirish"}</button>
                <p className="panel-note">Ochiq ish smenasi bo‘lsa, avval davomatni yakunlash kerak. Ishdan bo‘shatilganda shu restorandagi akkaunt kirishi va faol taklifnomalari bekor qilinadi; tarixiy davomat saqlanadi.</p>
              </div>}
            </section>
          </div>}

          {isManager && section === "approvals" && <section className="panel"><div className="panel-head"><div><span className="eyebrow">LAVOZIM SO‘ROVLARI</span><h3>Tasdiqlash navbati</h3></div><span className="soft-pill">{approvals.length} ta kutilmoqda</span></div><div className="approval-list">{approvals.map((item:AnyRecord)=><div className="approval-row" key={item.profile_id}><div className="person-avatar">{item.full_name?.slice(0,1)}</div><div className="person-info"><b>{item.full_name}</b><small>{item.employee_code} · {item.phone}</small><span className="approval-role">{item.position_name}</span></div><div className="approval-actions"><button className="approve-button" disabled={busy} onClick={()=>decideApproval(item.profile_id,"approve")}>✓ Tasdiqlash</button><button className="reject-button" disabled={busy} onClick={()=>decideApproval(item.profile_id,"reject")}>Rad etish</button></div></div>)}{approvals.length>0&&<label className="reason-field">Rad etish sababi (kamida 3 belgi)<input value={rejectReason} onChange={e=>setRejectReason(e.target.value)} placeholder="Sababni kiriting…" /></label>}{approvals.length===0&&<Empty text="Tasdiqlash kutilayotgan so‘rovlar yo‘q."/>}</div></section>}

          {isOwner && section === "team" && <div className="content-grid">
            <section className="panel">
              <div className="panel-head"><div><span className="eyebrow">OWNER VAKOLATI</span><h3>Manager yoki Qorovul tayinlash</h3></div></div>
              <p className="muted">Manager restoran ishlarini boshqaradi. Qorovul faqat xodimlarning QR davomatini nazorat qiladi. Bu rollarni faqat Owner tayinlaydi.</p>
              <form className="stack-form" onSubmit={createRoleInvitation}>
                <label>Telefon raqami<input type="tel" value={roleInviteForm.phone} onChange={e=>setRoleInviteForm({...roleInviteForm,phone:e.target.value})} placeholder="+998901234567" required /></label>
                <label>Profil turi<select value={roleInviteForm.role} onChange={e=>setRoleInviteForm({...roleInviteForm,role:e.target.value})}><option value="manager">Manager</option><option value="guard">Qorovul</option></select></label>
                <button className="primary" disabled={busy}>Taklifnoma yaratish <span>→</span></button>
              </form>
              {newRoleInvitation && <div className="invitation-result">
                <b>{newRoleInvitation.invitation.role === "manager" ? "Manager" : "Qorovul"} taklifnomasi tayyor</b>
                <span>{newRoleInvitation.invitation.phone} · 7 kun amal qiladi</span>
                <small>Maxfiy bir martalik havolani faqat shu xodimga yuboring.</small>
                <code>{newRoleInvitation.invitation.token}</code>
                <button type="button" className="secondary" onClick={()=>void copyRoleInvitationLink(newRoleInvitation.invitation.token)}>Taklif havolasini nusxalash</button>
              </div>}
            </section>
            <section className="panel">
              <div className="panel-head"><div><span className="eyebrow">FAOL BOSHQARUVCHILAR</span><h3>Manager va Qorovullar</h3></div><span className="soft-pill">{roleTeam.members.length} ta</span></div>
              <div className="simple-list">{roleTeam.members.map((member:AnyRecord)=><div className="simple-row" key={member.membership_id}><div className="person-avatar">{member.display_name?.slice(0,1) || "A"}</div><div className="person-info"><b>{member.display_name}</b><small>{member.phone || "Telefon ko‘rsatilmagan"}</small></div><span className="state-tag active">{member.role === "manager" ? "Manager" : "Qorovul"}</span></div>)}{roleTeam.members.length===0&&<Empty text="Hozircha tayinlangan Manager yoki Qorovul yo‘q."/>}</div>
            </section>
            <section className="panel">
              <div className="panel-head"><div><span className="eyebrow">TAKLIFNOMALAR</span><h3>Takliflar tarixi</h3></div><span className="soft-pill">{roleTeam.invitations.length} ta</span></div>
              <div className="simple-list">{roleTeam.invitations.map((inv:AnyRecord)=><div className="simple-row" key={inv.invitation_id}><div className="person-avatar">{inv.role === "manager" ? "M" : "Q"}</div><div className="person-info"><b>{inv.role === "manager" ? "Manager" : "Qorovul"}</b><small>{inv.phone} · {new Date(inv.expires_at).toLocaleDateString("uz-UZ")}</small></div><span className={`state-tag ${inv.status==="accepted"?"active":inv.status==="pending"?"pending":"off"}`}>{inv.status==="accepted"?"Qabul qilingan":inv.status==="pending"?"Kutilmoqda":inv.status==="revoked"?"Bekor qilingan":"Muddati o‘tgan"}</span>{inv.status==="pending"&&<button type="button" className="reject-button" disabled={busy} onClick={()=>void revokeRoleInvitation(inv.invitation_id)}>Bekor qilish</button>}</div>)}{roleTeam.invitations.length===0&&<Empty text="Hali taklifnoma yaratilmagan."/>}</div>
            </section>
          </div>}

          {isManager && section === "areas" && <div className="content-grid"><section className="panel"><div className="panel-head"><div><span className="eyebrow">RESTORAN TUZILMASI</span><h3>Ish joylari</h3></div></div><div className="area-grid">{areas.map((area:AnyRecord)=><div className="area-card" key={area.id}><span>⌘</span><b>{area.name}</b><small>{area.code}</small></div>)}{areas.length===0&&<Empty text="Ish joylari hali kiritilmagan."/>}</div></section><section className="panel"><div className="panel-head"><div><span className="eyebrow">YANGI JOY</span><h3>Ish joyi qo‘shish</h3></div></div><form className="stack-form" onSubmit={createWorkArea}><label>Texnik kodi<input value={newArea.code} onChange={e=>setNewArea({...newArea,code:e.target.value.toLowerCase().replace(/\s/g,"-")})} placeholder="third-hall" required /></label><label>Ko‘rinadigan nom<input value={newArea.name} onChange={e=>setNewArea({...newArea,name:e.target.value})} placeholder="3-zal" required /></label><button className="primary" disabled={busy}>Ish joyini saqlash <span>→</span></button></form></section></div>}

          {isGuard && section === "qr" && <div className="content-grid">
            <section className="panel guard-qr-panel">
              <div className="panel-head"><div><span className="eyebrow">QOROVUL DAVOMAT NUQTASI</span><h3>Xodimlar skanerlaydigan QR</h3></div><span className="role-lock">GUARD ONLY</span></div>
              <p className="muted">Xodimlar shu ekrandagi QR-kodni o‘z telefonidan skanerlaydi. Kod har 40 soniyada yangilanadi va 60 soniyadan keyin eskiradi.</p>
              {guardQr?.qr_token ? <div className="guard-qr-code"><QRCodeSVG value={guardQr.qr_token} size={260} level="H" includeMargin /><small>Amal qilish muddati: {formatTime(guardQr.expires_at)}</small></div> : <div className="qr-placeholder">QR-kod tayyorlanmoqda…</div>}
              <button className="secondary" disabled={busy} onClick={() => void refreshGuardQr()}>QR-kodni yangilash</button>
              <div className="panel-note">Har bir xodim bir QR sessiyasidan faqat bir marta foydalana oladi. QR tokenning o‘zi bazada saqlanmaydi — faqat xesh saqlanadi.</div>
            </section>
            <section className="panel">
              <div className="panel-head"><div><span className="eyebrow">BUGUNGI DAVOMAT</span><h3>Xodimlar holati</h3></div><button className="secondary compact" onClick={() => void loadGuardAttendance()}>Yangilash</button></div>
              <div className="metric-grid three">
                <Metric label="Kelganlar" value={guardAttendance.arrived_count || 0} detail="Bugun kelgan" icon="✓" tone="teal" />
                <Metric label="Hozir ishda" value={guardAttendance.working_count || 0} detail="Ketish qaydi yo‘q" icon="◷" />
                <Metric label="Ketganlar" value={guardAttendance.left_count || 0} detail="Ketishi qayd etilgan" icon="↗" tone="blue" />
              </div>
              <div className="simple-list">{(guardAttendance.employees || []).map((person:AnyRecord)=><div className="simple-row" key={person.employee_id}><div className="person-avatar">{person.full_name?.slice(0,1) || "X"}</div><div className="person-info"><b>{person.full_name}</b><small>{person.employee_code} · {person.clock_in_at ? `Keldi ${formatTime(person.clock_in_at)}` : "Hali kelmagan"}{person.clock_out_at ? ` · Ketdi ${formatTime(person.clock_out_at)}` : ""}</small></div><span className={`state-tag ${person.status==="working"?"active":person.status==="left"?"pending":"off"}`}>{person.status==="working"?"Ishda":person.status==="left"?"Ketdi":"Kelmagan"}</span></div>)}{(guardAttendance.employees || []).length===0&&<Empty text="Bugun xodimlar ro‘yxati bo‘sh."/>}</div>
            </section>
            <section className="panel">
              <div className="panel-head"><div><span className="eyebrow">BULUT ARXIVI</span><h3>Kunlik hisobotlar</h3></div><button className="primary compact" disabled={busy} onClick={() => void closeGuardDailyReport()}>Bugungi hisobotni yopish</button></div>
              <p className="muted">Kun yakunida hisobotni yopish orqali davomat nusxasi o‘zgarmas holda bulut bazasiga saqlanadi. Managerga yuborilmaydi.</p>
              <div className="simple-list">{guardReports.map((report:AnyRecord)=><div className="simple-row" key={report.report_id}><div className="person-avatar">▤</div><div className="person-info"><b>{report.work_date}</b><small>{report.employee_count} xodim · {report.clocked_in_count} kelgan · {report.clocked_out_count} ketgan</small></div><span className="state-tag active">Arxivlangan</span></div>)}{guardReports.length===0&&<Empty text="Hali arxivlangan hisobot yo‘q."/>}</div>
            </section>
          </div>}

          {isEmployee && section === "my" && (() => {
            const code = String(myAssignment.position_code || myAssignment.assignment?.position_code || myDay.position_code || "runner").toLowerCase();
            const position = code === "waiter" ? "Ofitsiant" : code === "runner" ? "Runner" : (myAssignment.position_name || myAssignment.assignment?.position_name || "Ishchi");
            const area = myAssignment.work_area_name || myAssignment.assignment?.work_area_name || "";
            const note = myAssignment.note || myAssignment.assignment?.note || "";
            return <>
              <section className="employee-welcome">
                <div className="employee-welcome-copy"><span className="eyebrow">SHAXSIY ISH KABINETI</span><h2>{position} kabineti</h2><p>{me.membership?.restaurant_name || "Restoran"} · Bugungi ish ma’lumotlaringiz</p></div>
                <span className={`position-chip ${code === "waiter" ? "waiter" : "runner"}`}>{position}</span>
              </section>
              <section className="workplace-card">
                <div className="workplace-icon">⌖</div>
                <div className="workplace-main"><span className="eyebrow">BUGUNGI BIRIKTIRILGAN ISH JOYI</span><h3>{area || "Ish joyi hali belgilanmagan"}</h3><p>{area ? "Manager tomonidan bugungi smena uchun biriktirilgan joy." : "Ish joyingiz Manager kunlik smenani e’lon qilgach shu yerda ko‘rinadi."}</p>{note && <small>Izoh: {note}</small>}</div>
                <span className="workplace-status">{area ? "BIRIKTIRILGAN" : "KUTILMOQDA"}</span>
              </section>
              <div className="metric-grid employee-metrics">
                <Metric label="Bugungi holat" value={statusLabel(myDay.status || "—")} detail="Manager belgilagan kunlik status" icon="◷" />
                <Metric label="Davomat yozuvlari" value={myAttendance.length} detail="Shaxsiy ish tarixi" icon="▤" tone="blue" />
              </div>
              <section className="panel"><div className="panel-head"><div><span className="eyebrow">KELISH / KETISH</span><h3>Davomat QR-kodini skanerlash</h3></div><span className="role-lock">EMPLOYEE</span></div><p className="muted">Qorovul ekranidagi QR-kodni skanerlang. Tizim bugungi holatingizga qarab kelish yoki ketish vaqtini avtomatik qayd etadi.</p>{!scannerOpen ? <button className="primary" disabled={busy} onClick={() => { setError(""); setScannerOpen(true); }}>Kamerani ochish <span>→</span></button> : <div className="scanner-shell"><EmployeeQrScanner onScan={handleEmployeeQrScan} onError={handleScannerError} /><button className="secondary" disabled={busy} onClick={() => setScannerOpen(false)}>Skanerni yopish</button></div>}</section>
              <section className="panel"><div className="panel-head"><div><span className="eyebrow">SHAXSIY DAVOMAT</span><h3>Oxirgi ish sessiyalari</h3></div></div><AttendanceTable rows={myAttendance.map((x:AnyRecord)=>({...x,employee:{full_name:displayName}}))} /><div className="panel-note">Davomatni xodim o‘zi o‘zgartira olmaydi. Xato bo‘lsa, Managerga murojaat qiling.</div></section>
            </>;
          })()}
          <footer className="page-footer"><span>ASMOX · Restaurant Operations</span><span>Secure workspace · v0.1</span></footer>
        </div>
      </section>
    </main>
  );
}

function Metric({label,value,detail,icon,tone=""}:{label:string;value:React.ReactNode;detail:string;icon:string;tone?:string}) {
  return <div className="metric-card"><div className="metric-top"><span>{label}</span><i className={`metric-icon ${tone}`}>{icon}</i></div><strong>{value}</strong><small>{detail}</small></div>;
}
function Empty({text}:{text:string}) { return <div className="empty-state"><span>◇</span><p>{text}</p></div>; }
function QuickAction({icon,title,desc,onClick}:{icon:string;title:string;desc:string;onClick:()=>void}) {
  return <button className="quick-action" onClick={onClick}><span className="quick-icon">{icon}</span><span><b>{title}</b><small>{desc}</small></span><i>→</i></button>;
}
function AttendanceTable({rows,onApprove}:{rows:AnyRecord[];onApprove?:(id:string)=>void}) {
  if (!rows?.length) return <Empty text="Tanlangan sana uchun davomat ma’lumoti yo‘q." />;
  return <div className="table-wrap"><table><thead><tr><th>XODIM</th><th>KELDI</th><th>KETDI</th><th>ISH VAQTI</th><th>HOLAT</th><th>AMAL</th></tr></thead><tbody>{rows.map((row:AnyRecord)=>{const state=row.status||"—";return <tr key={row.session_id}><td><div className="table-person"><span>{row.employee?.full_name?.slice(0,1)||"X"}</span><div><b>{row.employee?.full_name||"Xodim"}</b><small>{row.employee?.employee_code||row.session_id?.slice(0,8)||""}</small></div></div></td><td>{formatTime(row.clock_in_at)}</td><td>{formatTime(row.clock_out_at)}</td><td>{duration(row.elapsed_seconds||0)}</td><td><span className={`state-tag ${state==="approved"?"active":state==="pending_approval"?"pending":"off"}`}>{statusLabel(state)}</span></td><td>{state==="pending_approval"&&onApprove?<button className="approve-button" onClick={()=>onApprove(row.session_id)}>Tasdiqlash</button>:<span className="muted">—</span>}</td></tr>})}</tbody></table></div>;
}