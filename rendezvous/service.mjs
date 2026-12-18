const bytes = s => new TextEncoder().encode(s);

function authorized(req, key) {
  if (!/^[0-9a-f]{64}$/.test(key)) return false;
  const actual = bytes(req.headers.get("Authorization") || "");
  const expected = bytes("Bearer " + key);
  return actual.length === expected.length && crypto.subtle.timingSafeEqual(actual, expected);
}

function source(req) {
  const addr = req.headers.get("CF-Connecting-IP");
  if (!/^[23][a-f0-9]{3}:[0-9a-f:]+$/i.test(addr)) return null;
  try {
    const ip = new URL("https://[" + addr + "]/").hostname.slice(1, -1);
    // Cloudflare's synthetic source for cross-zone subrequests.
    return ip === "2a06:98c0:3600::103" ? null : ip;
  } catch {
    return null;
  }
}

export async function handle(req, env, page) {
  const url = new URL(req.url);
  const reply = (status, body = null, headers = {}) => new Response(body, {
    status, headers: { "Cache-Control": "private, no-store", "Referrer-Policy": "no-referrer",
      "X-Content-Type-Options": "nosniff", "X-Frame-Options": "DENY", ...headers }
  });
  if (url.protocol !== "https:" || url.search) return reply(400);
  if (req.method === "GET" && url.pathname === "/") {
    const nonce = crypto.randomUUID();
    return reply(200, page(nonce), {
      "Content-Type": "text/html; charset=utf-8",
      "Content-Security-Policy": `default-src 'none'; frame-ancestors 'none'; base-uri 'none'; connect-src 'self'; script-src 'nonce-${nonce}'; style-src 'nonce-${nonce}'`
    });
  }
  if (req.method === "GET" && url.pathname === "/ws") {
    if (!authorized(req, env.PICO_KEY)) return reply(403);
    if (req.headers.get("Upgrade")?.toLowerCase() !== "websocket") return reply(426);
    return env.INBOX.getByName("paired-phone").fetch(url.href, {headers:{Upgrade:"websocket"}});
  }
  if (req.method !== "POST" || !["/invite", "/status", "/poll"].includes(url.pathname)) return reply(404);
  if (!authorized(req, url.pathname === "/poll" ? env.PICO_KEY : env.PHONE_KEY)) return reply(403);
  const inbox = env.INBOX.getByName("paired-phone");
  if (url.pathname === "/poll") {
    const ip = await inbox.take();
    return ip ? reply(200, "ok", {"X-Pico-Peer": ip}) : reply(204);
  }
  if (req.headers.get("Origin") !== url.origin) return reply(403);
  if (url.pathname === "/status") {
    const id = req.headers.get("X-Invite");
    if (!/^[a-f0-9-]{36}$/.test(id)) return reply(400);
    return reply(200, await inbox.state(id));
  }
  // Ignore the body. A caller can invite only its own IPv6, on the fixed peer port.
  const addr = source(req);
  if (!addr) return reply(422);
  return reply(200, await inbox.publish(addr));
}
