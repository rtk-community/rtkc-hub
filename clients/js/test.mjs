// Essais du client JS : faux hub HTTP local, aucun réseau externe. Lancer : node test.mjs
import assert from "node:assert/strict";
import http from "node:http";
import "./test-annulation.mjs";
import { RoverClient, RtkcError, RtcmFramer, crc24q, msgType, ggaSentence } from "./rtkc-rover.mjs";
import "./test-rtcm.mjs";

const ENV = { api_version: "1.0", hub_instance_id: "11111111-1111-4111-8111-111111111111", time_scale: "UTC", observed_at_utc: "2026-11-03T10:00:00.000Z", stale_after_s: 60 };
const BASE = { mountpoint: "CT01", network: "local", kind: "real", approx: { lat: 45.12, lon: 3.45, precision_deg: 0.01 }, state: "active", health: "good", fresh: true, age_s: 0.4, systems: ["GPS"], signals: ["L1"], messages: [1005], reference_generation: 1, position_verdict: "stable", served_by_near: true };
const vus = [];
let appelsEvents = 0;

const srv = http.createServer((req, res) => {
  let corps = "";
  req.on("data", (d) => (corps += d));
  req.on("end", () => {
    vus.push({ m: req.method, u: req.url, h: req.headers, b: corps ? JSON.parse(corps) : null });
    const rep = (code, o, extra = {}) => { res.writeHead(code, { "Content-Type": "application/json", ...extra }); res.end(JSON.stringify(o)); };
    const chemin = req.url.split("?")[0];
    if (chemin === "/api/v1/rover/bases") return rep(200, { ...ENV, bases: [BASE], next: null });
    if (chemin === "/api/v1/rover/bases/INCONNUE") return rep(404, { error: "inconnue", code: "mountpoint_unknown", retryable: false, retry_after_s: null, request_id: "req-1" });
    if (chemin === "/api/v1/rover/advice") return rep(200, { ...ENV, recommended: { mountpoint: "NEAR", resolves_to: "CT01", baseline_km: 4.2, kind: "near" }, alternatives: [], reasons: ["nearest_healthy"], warnings: [] });
    if (chemin === "/api/v1/rover/events") {
      appelsEvents++;
      if (appelsEvents === 1) return rep(429, { error: "quota", code: "quota_exceeded", retryable: true, retry_after_s: 7, request_id: "req-2" }, { "Retry-After": "7" });
      const evs = [{ seq: 1, at_utc: "2026-11-03T10:00:00.000Z", type: "base_degraded", severity: "warning", session_id: "s-1", mountpoint: "CT01", message: "x" }];
      return rep(200, { ...ENV, device_id: "DEV", oldest_available_seq: 1, last_seq: 1, retention_days: 7, events: evs });
    }
    return rep(404, { error: "?", code: "not_found", retryable: false, retry_after_s: null, request_id: "r" });
  });
});
await new Promise((r) => srv.listen(0, "127.0.0.1", r));
const url = `http://127.0.0.1:${srv.address().port}`;
const dormi = [];
const hub = new RoverClient(url, { token: "rv1.abcdefghijkl.FAUX", sleep: async (ms) => { dormi.push(ms); } });

try {
  // bases + jeton en en-tête seulement
  const b = await hub.bases({ bbox: [2.5, 44.5, 4.0, 45.5] });
  assert.equal(b.bases[0].mountpoint, "CT01");
  assert.match(vus[0].u, /bbox=2\.5%2C44\.5%2C4%2C45\.5/);
  assert.equal(vus[0].h.authorization, "Bearer rv1.abcdefghijkl.FAUX");
  assert.ok(!vus[0].u.includes("rv1."));

  // advice
  assert.equal((await hub.advice(45.12, 3.45)).recommended.resolves_to, "CT01");

  // erreur JSON
  await assert.rejects(hub.base("INCONNUE"), (e) => e instanceof RtkcError && e.status === 404 && e.code === "mountpoint_unknown" && e.retryable === false && e.requestId === "req-1");

  // events : 429 puis succès, retry_after_s respecté
  const vu = [];
  const ctl = new AbortController();
  for await (const ev of hub.eventsIter({ signal: ctl.signal })) { vu.push(ev.seq); ctl.abort(); }
  assert.deepEqual(vu, [1]);
  assert.equal(dormi[0], 7000);

  // HTTP clair refusé hors boucle locale
  assert.throws(() => new RoverClient("http://hub.example.org"));

  // tramage : 2 trames valides + 1 corrompue, découpées au milieu
  const trame = (type, charge = [1, 2, 3, 4]) => {
    const c = [(type >> 4) & 255, (type & 15) << 4, ...charge];
    const t = Uint8Array.from([0xd3, (c.length >> 8) & 3, c.length & 255, ...c]);
    const crc = crc24q(t);
    return Uint8Array.from([...t, crc >> 16, (crc >> 8) & 255, crc & 255]);
  };
  assert.equal(crc24q(new TextEncoder().encode("123456789")), 0xcde703);
  const mauvaise = trame(1087); mauvaise[mauvaise.length - 1] ^= 0xff;
  const flux = Uint8Array.from([...trame(1005), ...mauvaise, ...trame(1077, new Array(30).fill(0xaa))]);
  const f = new RtcmFramer();
  const recues = [...f.push(flux.slice(0, 7)), ...f.push(flux.slice(7, 25)), ...f.push(flux.slice(25))];
  assert.deepEqual(recues.map(msgType), [1005, 1077]);

  // GGA : somme de contrôle
  const g = ggaSentence(45.12, -3.45, 420, 4, 18, new Date(Date.UTC(2026, 10, 3, 10, 0, 0)));
  const [corps, cs] = g.slice(1).split("*");
  let x = 0; for (const ch of corps) x ^= ch.charCodeAt(0);
  assert.equal(cs, x.toString(16).toUpperCase().padStart(2, "0"));
  assert.deepEqual(corps.split(",").slice(2, 8), ["4507.20000", "N", "00327.00000", "W", "4", "18"]);
  await import("./test-tramage.mjs");
  console.log("OK : tous les essais JS passent");
} finally {
  srv.close();
}
