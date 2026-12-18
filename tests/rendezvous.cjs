const {Miniflare} = require("miniflare");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const pin = "a".repeat(64), pico = "b".repeat(64);
const mf = new Miniflare({cf:false,
  modules:true, script:fs.readFileSync("build/worker/index.js","utf8"),
  compatibilityDate: "2025-11-01", bindings:{PHONE_KEY:pin, PICO_KEY:pico},
  durableObjects:{INBOX:{className:"Inbox",useSQLite:true}}
});
const origin = "https://test.example";
const post = (path, key, ip="2001:db8::42",id="") => mf.dispatchFetch(origin+path,
  {method:"POST",headers:{Authorization:"Bearer "+key, Origin:origin,"CF-Connecting-IP":ip,"X-Invite":id}});
(async () => {
  try {
    const page = await mf.dispatchFetch(origin);
    assert.equal(page.status,200);
    assert.match(await page.text(),/10\.77\.0\.1/);
    assert.equal((await post("/invite",pico)).status,403);
    assert.equal((await post("/poll",pin)).status,403);
    assert.equal((await post("/invite",pin,"192.0.2.1")).status,422);
    assert.equal((await post("/poll",pico)).status,204);
    const invite = await post("/invite",pin);
    assert.equal(invite.status,200);
    const id = await invite.text();
    assert.equal(await (await post("/status",pin,undefined,id)).text(),"waiting");
    const replies=await Promise.all([post("/poll",pico),post("/poll",pico)]);
    assert.deepEqual(replies.map(r=>r.status).sort(),[200,204]);
    assert.equal(replies.find(r=>r.status===200).headers.get("X-Pico-Peer"),"2001:db8::42");
    assert.equal(await (await post("/status",pin,undefined,id)).text(),"taken");
    console.log("PASS Worker UI, isolated keys, IPv6 validation, invitation and atomic pickup");
  } finally { await mf.dispose(); }
})().catch(e=>{console.error(e);process.exitCode=1});
