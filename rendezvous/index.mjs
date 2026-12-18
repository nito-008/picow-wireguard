import { DurableObject } from "cloudflare:workers";
import { page } from "./page.mjs";
import { handle } from "./service.mjs";

// A single mailbox per deployment. SQLite lets an invitation survive hibernation.
// Keep no history. The alarm also clears an unclaimed address.
export class Inbox extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.db = ctx.storage.sql;
    this.db.exec("CREATE TABLE IF NOT EXISTS invite (slot INTEGER PRIMARY KEY, id TEXT, addr TEXT, expires INTEGER)");
  }

  async publish(addr) {
    const id = crypto.randomUUID();
    const expires = Date.now() + 45000;
    this.db.exec("INSERT OR REPLACE INTO invite VALUES (1, ?, ?, ?)", id, addr, expires);
    await this.ctx.storage.setAlarm(expires);
    return id;
  }

  take() {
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
