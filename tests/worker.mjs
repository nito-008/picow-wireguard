import assert from "node:assert/strict";
import {timingSafeEqual} from "node:crypto";
import worker from "../worker/index.mjs";

crypto.subtle.timingSafeEqual = timingSafeEqual;
const env = {UPDATE_KEY: "b".repeat(64), CF_DNS_TOKEN: "test", ZONE_ID: "a".repeat(32), RECORD_NAME: "wake.example.com"};
const send = async (ip, key = env.UPDATE_KEY) => (await worker.fetch(new Request("https://example.com/update", {
  method: "POST", headers: {"CF-Connecting-IP": ip, Authorization: "Bearer " + key}
}), env)).status;
const source = "2001:db8::1";
const id = "1".repeat(32);
const calls = [];
let records = [];
globalThis.fetch = async (url, {method, body, headers}) => {
  assert.equal(headers.Authorization, "Bearer test");
  assert.equal(url, "https://api.cloudflare.com/client/v4/zones/" + env.ZONE_ID + "/dns_records" +
    ({GET: "?name=wake.example.com", PATCH: "/" + id, POST: ""})[method]);
  calls.push(method);
  if (method === "POST") records = [{id, ...JSON.parse(body)}];
  if (method === "PATCH") Object.assign(records[0], JSON.parse(body));
  return Response.json({success: true, result: records});
};
assert.equal(await send(source, "a".repeat(64)), 403);
for (const addr of ["192.0.2.1", "fe80::1", "fd00::1", "2001:", "2a06:98c0:3600::103"]) {
  assert.equal(await send(addr), 400);
}
assert.deepEqual(calls, []);
assert.equal(await send(source), 204);
assert.deepEqual(records, [{id, name: env.RECORD_NAME, type: "AAAA", content: source,
                            proxied: false, ttl: 120, comment: "picow-wireguard"}]);
assert.equal(await send("2001:db8:0::1"), 204);
assert.equal(await send("2001:db8::2"), 204);
assert.equal(records[0].content, "2001:db8::2");
assert.deepEqual(calls, ["GET", "POST", "GET", "GET", "PATCH"]);
const [owned] = records;
for (const conflict of [[owned, owned], [{...owned, comment: ""}], [{...owned, proxied:true}], [{...owned, type: "A"}]]) {
  records = conflict;
  assert.equal(await send(source), 409);
  assert.equal(calls.at(-1), "GET");
}
globalThis.fetch = async () => new Response(null, {status: 401});
assert.equal(await send(source), 502);
console.log("PASS DDNS authentication, IPv6 filtering, create, no-op, change, conflicts and API errors");
