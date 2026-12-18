import { DurableObject } from "cloudflare:workers";
import { page } from "./page.mjs";
import { handle } from "./service.mjs";

// A single mailbox per deployment. SQLite lets an invitation survive hibernation.
// Keep no history. The alarm also clears an unclaimed address.
export class Inbox extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair("PING", "PONG"));
    this.db = ctx.storage.sql;
    this.db.exec("CREATE TABLE IF NOT EXISTS invite (slot INTEGER PRIMARY KEY, id TEXT, addr TEXT, expires INTEGER)");
  }

  fetch() {
    const [client, server] = Object.values(new WebSocketPair());
    for (const old of this.ctx.getWebSockets()) {
      if (old.readyState === 1) old.close(4000, "Replaced");
    }
    this.ctx.acceptWebSocket(server);
    this.deliver(server);
    return new Response(null, {status: 101, webSocket: client});
  }

  deliver(socket) {
    if (socket.readyState !== 1) return;
    const row = this.db.exec("SELECT id, addr FROM invite WHERE expires > ?", Date.now()).toArray()[0];
    if (row?.addr) socket.send(`INVITE ${row.id} ${row.addr}`);
  }

  webSocketMessage(socket, message) {
    if (socket.readyState !== 1) return;
    if (typeof message !== "string" || !/^ACK [a-f0-9-]{36}$/.test(message)) {
      socket.close(1008, "Invalid acknowledgement");
      return;
    }
    this.db.exec("UPDATE invite SET addr=NULL WHERE id=? AND expires>?", message.slice(4), Date.now());
  }

  webSocketClose(socket) { socket.close(1000); }
  webSocketError(socket) { socket.close(1011); }

  async publish(addr) {
    const id = crypto.randomUUID();
    const expires = Date.now() + 45000;
    this.db.exec("INSERT OR REPLACE INTO invite VALUES (1, ?, ?, ?)", id, addr, expires);
    await this.ctx.storage.setAlarm(expires);
    for (const socket of this.ctx.getWebSockets()) this.deliver(socket);
    return id;
  }

  // Older firmware can still poll while upgrading or rolling back.
  take() {
    if (this.ctx.getWebSockets().some(s => s.readyState === 1)) return null;
    const row = this.db.exec("SELECT addr FROM invite WHERE expires > ?", Date.now()).toArray()[0];
    if (!row?.addr) return null;
    this.db.exec("UPDATE invite SET addr = NULL WHERE slot=1");
    return row.addr;
  }

  state(id) {
    const row = this.db.exec("SELECT addr FROM invite WHERE id = ? AND expires > ?", id, Date.now()).toArray()[0];
    return !row ? "expired" : row.addr ? "waiting" : "taken";
  }

  async alarm() {
    this.db.exec("DELETE FROM invite WHERE expires <= ?", Date.now());
    const pending = this.db.exec("SELECT expires FROM invite").toArray()[0];
    if (pending) await this.ctx.storage.setAlarm(pending.expires);
  }
}

export default {
  fetch(request, env) {
    return handle(request, env, page);
  }
};
