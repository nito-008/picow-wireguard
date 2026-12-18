export const page = nonce => `<!doctype html>
<html lang="ja"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Pico W に接続</title>
<style nonce="${nonce}">
*{box-sizing:border-box}body{margin:0;background:#101b25;color:#f1f6f9;font:17px/1.7 system-ui,sans-serif}
main{margin:10vh auto;padding:24px;max-width:460px}h1{font-size:27px;letter-spacing:-.03em}
small{letter-spacing:.16em;color:#74dfc9}a,button{width:100%;display:block;background:#75e3c7;border:0;text-align:center;font:inherit;font-weight:700;color:#0d2731;padding:15px;border-radius:12px;text-decoration:none}
button:disabled{opacity:.55}[hidden]{display:none}#msg{color:#c8d8e4;min-height:56px}a{margin-top:16px}
</style>
<main><small>PICO W / WIREGUARD</small><h1>自宅のPCを起動</h1>
<p>スマホのWireGuardをオンにしてから、接続をリクエストしてください。</p>
<button id="go" disabled>Pico W に接続</button>
<p id="msg" role="status">設定用QRコードから開いてください。</p>
<a hidden id="open" href="http://10.77.0.1/" rel="noreferrer">起動ページを開く</a></main>
<script nonce="${nonce}">
const go=document.getElementById("go"), msg=document.getElementById("msg"), link=document.getElementById("open");
const fresh=location.hash.slice(1);
if (fresh) history.replaceState(null, "", "/");
let key=fresh;
try {
  if (/^[a-f0-9]{64}$/.test(key)) localStorage.setItem("phone", key);
  else key=localStorage.getItem("phone") || "";
} catch {}
if (/^[a-f0-9]{64}$/.test(key)) {go.disabled=false;msg.textContent="起動信号は次のページで送ります。";}
async function post(path, extra={}) {
  const r=await fetch(path,{method:"POST",headers:{Authorization:"Bearer "+key,...extra},credentials:"omit",redirect:"error",signal:AbortSignal.timeout(8000)});
  if(r.status===422) throw Error("スマホのIPv6が確認できません。回線とリレー設定を確認してください。");
  if(r.status===403) throw Error("接続キーを確認してください。");
  if(!r.ok) throw Error("通信に失敗しました。もう一度お試しください。");
  return r.text();
}
go.onclick=async()=>{
  go.disabled=true;link.hidden=true;
  try {
    msg.textContent="Pico Wの応答を待っています…";
    const start=performance.now();
    const id=await post("/invite");
    for(let i=0;performance.now()-start<45000;i++) {
      await new Promise(resolve=>setTimeout(resolve,i<8?350:2000));
      const status=await post("/status",{"X-Invite":id});
      if(status==="taken") {
        msg.textContent="Pico Wがリクエストを受け取りました。起動ページに進んでください。";
        link.hidden=false;return;
      }
      if(status!=="waiting") break;
    }
    msg.textContent="応答がありません。Pico Wの電源とWi-Fiを確認してください。";
  } catch(e){msg.textContent=e.message;}finally{go.disabled=false;}
};
</script></html>`;
