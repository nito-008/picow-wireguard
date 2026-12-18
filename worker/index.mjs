// Optional DDNS endpoint. WireGuard traffic never passes through this Worker.
const marker = "picow-wireguard";
const empty = status => new Response(null, {status, headers: {"Cache-Control": "no-store"}});
const bytes = text => new TextEncoder().encode(text);

function ipv6(address) {
  if (!/^[23][0-9a-f]{3}:[0-9a-f:]+$/i.test(address)) return null;
  try {
    return new URL(`https://[${address}]/`).hostname.slice(1, -1);
  } catch {
    return null;
  }
}

async function update(env, address) {
  const base = `https://api.cloudflare.com/client/v4/zones/${env.ZONE_ID}/dns_records`;
  async function api(suffix, method = "GET", body) {
    const reply = await fetch(base + suffix, {
      method, redirect: "error", body: JSON.stringify(body),
      headers: {Authorization: `Bearer ${env.CF_DNS_TOKEN}`, "Content-Type": "application/json"}
    });
    if (!reply.ok) throw Error("Cloudflare request failed");
    const data = await reply.json();
    if (!data.success) throw Error("DNS error");
    return data;
  }
  const name = env.RECORD_NAME;
  const data = await api("?name=" + encodeURIComponent(name));
  if (!Array.isArray(data.result) || data.result_info?.total_pages > 1) return 409;
  const records = data.result;
  if (!records.length) {
    await api("", "POST", {name, type: "AAAA", content: address, proxied: false, ttl: 120, comment: marker});
    return 204;
  }
  // Refuse to adopt an existing name, overwrite a proxied record, or change other record types.
  const [record] = records;
  if (records.length !== 1 || record.name !== name || record.type !== "AAAA" ||
      record.comment !== marker || record.proxied !== false || !/^[a-f0-9]{32}$/.test(record.id)) return 409;
  if (ipv6(record.content) !== address) {
    await api("/" + record.id, "PATCH", {content: address});
  }
  return 204;
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    if (url.protocol !== "https:" || url.pathname !== "/update" || request.method !== "POST") return empty(404);
    if (!/^[0-9a-f]{64}$/.test(env.UPDATE_KEY) || !/^[0-9a-f]{32}$/.test(env.ZONE_ID) ||
        !env.CF_DNS_TOKEN || !env.RECORD_NAME || !/^[a-z0-9.-]+\.[a-z]+$/.test(env.RECORD_NAME)) return empty(503);
    const sent = bytes(request.headers.get("Authorization") ?? "");
    const expected = bytes("Bearer " + env.UPDATE_KEY);
    if (sent.length !== expected.length || !crypto.subtle.timingSafeEqual(sent, expected)) return empty(403);
    const address = ipv6(request.headers.get("CF-Connecting-IP"));
    if (!address || address === "2a06:98c0:3600::103") return empty(400);
    try {
      return empty(await update(env, address));
    } catch {
      return empty(502);
    }
  }
};
