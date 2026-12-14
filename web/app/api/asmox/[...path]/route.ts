import { NextRequest, NextResponse } from "next/server";
import { cookies } from "next/headers";

const COOKIE_NAME = "asmox_session";
const API_ORIGIN = (process.env.ASMOX_API_URL || "http://localhost:8080").replace(/\/$/, "");

type RouteContext = { params: Promise<{ path: string[] }> };

async function proxy(request: NextRequest, context: RouteContext) {
  const { path } = await context.params;
  const backendPath = `${API_ORIGIN}/api/${path.map(encodeURIComponent).join("/")}`;
  const cookieStore = await cookies();
  const session = cookieStore.get(COOKIE_NAME)?.value;
  const isLogin = ["v1/auth/login", "v1/auth/register-owner", "v1/auth/register-employee", "v1/auth/accept-role-invitation", "v1/auth/accept-employee-invitation"].includes(path.join("/"));
  const isLogout = path.join("/") === "v1/auth/logout";

  const headers = new Headers();
  headers.set("Accept", "application/json");
  const contentType = request.headers.get("content-type");
  if (contentType) headers.set("Content-Type", contentType);
  if (session && !isLogin) headers.set("Authorization", `Bearer ${session}`);

  const url = new URL(backendPath);
  request.nextUrl.searchParams.forEach((value, key) => url.searchParams.append(key, value));
  const body = ["GET", "HEAD"].includes(request.method) ? undefined : await request.text();

  try {
    const upstream = await fetch(url, {
      method: request.method,
      headers,
      body,
      cache: "no-store"
    });
    const raw = await upstream.text();
    let payload: unknown = {};
    try {
      payload = raw ? JSON.parse(raw) : {};
    } catch {
      const upstreamType = upstream.headers.get("content-type") || "content-type noma’lum";
      console.error(
        `[ASMOX proxy] Non-JSON backend response: ${request.method} /api/${path.join("/")}; status=${upstream.status}; content-type=${upstreamType}`
      );
      return NextResponse.json(
        {
          error: {
            code: "UPSTREAM_NON_JSON",
            message: `Backend JSON formatida javob bermadi (HTTP ${upstream.status}; ${upstreamType}). Server vaqtincha uxlayotgan yoki xatoga uchragan bo‘lishi mumkin. Birozdan keyin qayta urinib ko‘ring.`
          }
        },
        { status: 502 }
      );
    }

    const response = NextResponse.json(payload, { status: upstream.status });
    if (isLogin && upstream.ok && payload && typeof payload === "object" && "access_token" in payload) {
      const token = String((payload as { access_token: string }).access_token);
      response.cookies.set(COOKIE_NAME, token, {
        httpOnly: true,
        secure: process.env.NODE_ENV === "production",
        sameSite: "lax",
        path: "/",
        maxAge: 60 * 60 * 24
      });
      const safePayload = { ...(payload as Record<string, unknown>) };
      delete safePayload.access_token;
      return NextResponse.json(safePayload, { status: upstream.status, headers: response.headers });
    }
    if (isLogout) {
      response.cookies.set(COOKIE_NAME, "", { httpOnly: true, secure: process.env.NODE_ENV === "production", sameSite: "lax", path: "/", maxAge: 0 });
    }
    return response;
  } catch {
    return NextResponse.json(
      { error: { code: "BACKEND_UNAVAILABLE", message: "ASMOX serveriga ulanib bo‘lmadi. Backend manzilini tekshiring." } },
      { status: 502 }
    );
  }
}

export const GET = proxy;
export const POST = proxy;
export const PUT = proxy;
export const PATCH = proxy;
export const DELETE = proxy;
