// Essais hors navigateur de l'application web des rovers : fonctions pures (NMEA, distances, GGA de
// secours, reprise, moyenne d'un point, exports) et liaisons avec le récepteur sur de faux appareils
// (USB : CDC-ACM, CP210x, CH34x, FTDI ; Bluetooth LE ; Web Serial).
// Usage : node scripts/rover-pwa-check.mjs [--vigie]
//   --vigie : les copies de la page /rover du hub C (c/rtkc-hub/vigie/rover-liaisons.js et
//   rover.js), au lieu de crates/hub/static/rover-links.js et rover-app.js. Mêmes essais.
import { readFileSync } from "node:fs";
import { createRequire } from "node:module";
import vm from "node:vm";
import assert from "node:assert/strict";

// Fichiers servis par le hub : crates/hub/static, puis c/rtkc-hub/static (scripts/hub-statique.cjs).
const statique = createRequire(import.meta.url)("./hub-statique.cjs");
const VIGIE = process.argv.includes("--vigie");
const load = (f) => readFileSync(VIGIE ? new URL("../c/rtkc-hub/vigie/" + f, import.meta.url) : statique(f), "utf8");
const ctx = { console, setTimeout, clearTimeout };
vm.createContext(ctx);
vm.runInContext(load(VIGIE ? "rover-liaisons.js" : "rover-links.js"), ctx);
vm.runInContext(load(VIGIE ? "rover.js" : "rover-app.js"), ctx);
const R = ctx.RoverCore;
const K = ctx.RoverLinks;
let n = 0;
const ok = (m) => { n++; console.log("  ok  " + m); };
const arr = (x) => Array.from(x);
const tick = () => new Promise((r) => setTimeout(r, 0));

// ------------------------------------------------------------------ NMEA et fonctions pures

// Somme de contrôle et GGA d'un vrai récepteur (exemple de la norme NMEA 0183).
const gga = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47";
const p = R.parseNmea(gga);
assert.equal(p.type, "GGA");
const g = R.parseGga(p);
assert.ok(Math.abs(g.lat - (48 + 7.038 / 60)) < 1e-9 && Math.abs(g.lon - (11 + 31 / 60)) < 1e-9);
assert.equal(g.quality, 1); assert.equal(g.sats, 8); assert.equal(g.alt, 545.4);
ok("GGA lue (position, qualité, satellites, altitude)");
assert.equal(R.parseNmea(gga.replace("*47", "*48")), null);
assert.equal(R.parseNmea("GPGGA,123519*47"), null);
ok("somme de contrôle fausse ou phrase sans « $ » refusées");
// RTK fixe, hémisphères sud et ouest, âge des corrections.
const body = "GNGGA,101010.00,3345.1234567,S,07030.7654321,W,4,24,0.6,712.300,M,25.1,M,1.0,0001";
const fix = R.parseGga(R.parseNmea("$" + body + "*" + R.nmeaChecksum(body)));
assert.equal(fix.label, "RTK fixe"); assert.ok(fix.lat < 0 && fix.lon < 0); assert.equal(fix.age, 1.0);
ok("RTK fixe, hémisphères sud et ouest, âge des corrections");
const gstBody = "GNGST,101010.00,0.5,0.010,0.008,30.0,0.009,0.008,0.015";
const gst = R.parseGst(R.parseNmea("$" + gstBody + "*" + R.nmeaChecksum(gstBody)));
assert.deepEqual([gst.sLat, gst.sLon, gst.sAlt], [0.009, 0.008, 0.015]);
ok("GST : écarts-types");

// Flux mêlé : RTCM binaire, phrase coupée en deux morceaux.
const sp = new R.LineSplitter();
const enc = (s) => Array.from(s, (c) => c.charCodeAt(0));
let out = sp.push([0xd3, 0x00, 0x13, 0x3e, 0xd7, ...enc(gga.slice(0, 20))]);
assert.equal(out.length, 0);
out = sp.push([...enc(gga.slice(20)), 13, 10, 0xd3, 0x01]);
assert.equal(out.length, 1); assert.equal(out[0], gga);
ok("phrases extraites d'un flux mêlé de RTCM, coupées entre deux lectures");

// GGA de secours (position du navigateur) : relue par le même analyseur.
const fb = R.ggaFromPosition(45.123456, -3.5, 120, new Date(Date.UTC(2026, 10, 3, 9, 5, 7)));
const fg = R.parseGga(R.parseNmea(fb));
assert.ok(Math.abs(fg.lat - 45.123456) < 1e-6 && Math.abs(fg.lon + 3.5) < 1e-6 && fg.time === "090507.00");
ok("GGA tirée de la position du navigateur, valide");

// Distances et tri des bases (une base sans position est écartée).
assert.ok(Math.abs(R.distanceKm(45, 3, 45.09, 3) - 10.0) < 0.1);
const sorted = R.sortBases([
  { mountpoint: "LOIN", approx: { lat: 46, lon: 3 } },
  { mountpoint: "PRES", approx: { lat: 45.01, lon: 3 } },
  { mountpoint: "SANS" },
], 45, 3);
assert.deepEqual(sorted.map((b) => b.mountpoint), ["PRES", "LOIN"]);
ok("bases triées par distance");

// Reprise : repli exponentiel borné à 60 s (± 25 %), raisons de fermeture en clair.
if (VIGIE) {
  assert.equal(R.backoffSeconds(0, 0.5), 2); assert.equal(R.backoffSeconds(3, 0.5), 6);
  assert.equal(R.backoffSeconds(20, 0.5), 45); assert.equal(R.backoffSeconds(20, 1), 60);
  assert.equal(R.backoffSeconds(1, 0, "unauthorized"), 600);
  assert.equal(R.backoffSeconds(1, 0, "token_revoked"), 600);
  assert.equal(R.backoffSeconds(1, 0, "mountpoint_unknown"), 300);
  assert.equal(R.backoffSeconds(1, 0, "caster_refused"), 2);
} else {
  assert.equal(R.backoffSeconds(0, 0.5), 1);
  assert.equal(R.backoffSeconds(3, 0.5), 8);
  assert.equal(R.backoffSeconds(20, 0.5), 60);
  assert.ok(R.backoffSeconds(20, 1) <= 75);
}
assert.equal(R.closeReason('{"code":"ticket_invalid"}'), "ticket refusé ou expiré");
assert.equal(R.closeReason("autre"), "autre");
ok("reprise bornée et raisons de fermeture");

// ------------------------------------------------------------------ relevé de points et exports

// Dix époques fixées autour d'un point (± 1 cm en est), une flottante : hauteur d'instrument 1,8 m.
const base = { lat: 45.5, lon: 3.25, alt: 400.0, geoid: 50.0, quality: 4, sats: 20, age: 1.0, sLat: 0.01, sLon: 0.01, sAlt: 0.02 };
const mPerDegLon = (Math.PI / 180) * 6378137 * Math.cos(45.5 * Math.PI / 180);
const samples = [];
for (let i = 0; i < 10; i++) samples.push({ ...base, lon: base.lon + (i % 2 ? 0.01 : -0.01) / mPerDegLon, age: 1 + i / 10 });
samples.push({ ...base, quality: 5, alt: 400.2 });
const pt = R.averagePoint(samples, 1.8);
assert.equal(pt.n, 11);
assert.equal(pt.quality, "RTK flottant");
assert.ok(Math.abs(pt.fixed_ratio - 10 / 11) < 1e-12);
assert.ok(Math.abs(pt.h_ell - (450 + 0.2 / 11 - 1.8)) < 1e-9 && Math.abs(pt.alt - (400 + 0.2 / 11 - 1.8)) < 1e-9);
assert.ok(Math.abs(pt.sd_e - 0.01 * Math.sqrt(10 / 10)) < 1e-4, "écart-type en est " + pt.sd_e);
assert.ok(pt.sd_n < 1e-6);
assert.ok(Math.abs(pt.sigma_h - Math.hypot(0.01, 0.01)) < 1e-12 && Math.abs(pt.sigma_v - 0.02) < 1e-12);
assert.ok(Math.abs(pt.age_max - 1.9) < 1e-12);
assert.equal(R.averagePoint([], 1), null);
const one = R.averagePoint([base], 0);
assert.equal(one.sd_e, null); assert.equal(one.quality, "RTK fixe");
ok("point moyenné : hauteur d'instrument retranchée, dispersion, qualité la plus faible, part fixée");

pt.name = "=CMD()"; pt.code = "borne;A"; pt.time = "2026-11-03T12:00:00Z"; pt.base = "SIM0";
const csv = R.pointsCsv([pt]);
const lines = csv.split("\r\n");
assert.equal(lines.length, 3); assert.equal(lines[2], "");
assert.ok(lines[0].startsWith("nom;code;date_utc;latitude;longitude;h_ellipsoide_m"));
const cells = lines[1].split(";");
assert.equal(cells[0], "'=CMD()"); // formule neutralisée
assert.ok(lines[1].includes('"borne;A"')); // séparateur protégé
assert.ok(lines[1].includes(";45.500000000;3.250000000;"));
ok("export CSV : séparateur « ; », formules neutralisées, coordonnées à 9 décimales");
const gj = JSON.parse(R.pointsGeoJson([pt]));
assert.equal(gj.type, "FeatureCollection");
const c = gj.features[0].geometry.coordinates;
assert.deepEqual([c[0], c[1]], [3.25, 45.5]); assert.ok(Math.abs(c[2] - 448.218) < 1e-9);
assert.equal(gj.features[0].properties.qualite, "RTK flottant");
assert.equal(gj.features[0].properties.fixe_pct, 91);
ok("export GeoJSON : longitude, latitude, hauteur ellipsoïdale du point au sol");

// Une altitude seule ne définit pas la hauteur ellipsoïdale.
const sansGeoide = R.averagePoint([{ ...base, geoid: null }], 1.8);
assert.equal(sansGeoide.alt, 398.2);
assert.equal(sansGeoide.h_ell, null);
assert.equal(sansGeoide.sd_u, null);
assert.equal(R.pointsCsv([sansGeoide]).split("\r\n")[1].split(";")[5], "");
const plat = JSON.parse(R.pointsGeoJson([sansGeoide])).features[0];
assert.deepEqual(plat.geometry.coordinates, [3.25, 45.5]);
assert.equal(plat.properties.h_ellipsoide_m, null);
assert.equal(plat.properties.altitude_m, 398.2);
const sansAltitude = R.averagePoint([{ ...base, alt: null }], 1.8);
assert.equal(sansAltitude.alt, null);
assert.equal(sansAltitude.h_ell, null);
assert.ok(R.pointsKml([sansAltitude]).includes("<coordinates>3.25,45.5</coordinates>"));
assert.ok(R.pointsKml([{ ...sansAltitude, alt: 0 }]).includes("<coordinates>3.25,45.5,0</coordinates>"));
assert.ok(R.pointsKml([sansGeoide]).includes("<coordinates>3.25,45.5,398.2</coordinates>"));
const partiel = R.averagePoint([base, { ...base, alt: null }, { ...base, geoid: null, alt: 402 }], 1.8);
assert.equal(partiel.n, 3);
assert.equal(partiel.alt, 399.2);
assert.equal(partiel.h_ell, 448.2);
assert.equal(partiel.sd_u, null);
assert.equal(R.averagePoint([{ ...base, geoid: 0 }], 1.8).h_ell, 398.2);
const mixte = R.averagePoint([base, { ...base, geoid: null }, { ...base, alt: 402 }], 0);
assert.ok(Math.abs(mixte.sd_u - Math.SQRT2) < 1e-9);
ok("hauteurs manquantes, géoïde nul et séries partielles en CSV, GeoJSON et KML");

// ------------------------------------------------------------------ USB : calculs des pilotes

assert.deepEqual(arr(K.cdcLineCoding(115200)), [0x00, 0xc2, 0x01, 0x00, 0, 0, 8]);
assert.deepEqual(arr(K.cdcLineCoding(921600)), [0x00, 0x10, 0x0e, 0x00, 0, 0, 8]);
ok("CDC-ACM : codage de ligne (débit, 8N1)");

// CH34x : le registre 0x1312 doit valoir ce que calcule le pilote Linux actuel (algorithme
// indépendant, prescaler et diviseur), bit 7 compris, pour tous les débits proposés.
function linuxCh341(speed) {
  const CLK = 48000000;
  const clkDiv = (ps, fact) => 1 << (12 - 3 * ps - fact);
  const minRate = (ps) => CLK / (clkDiv(ps, 1) * 512);
  let fact = 1, ps;
  for (ps = 3; ps >= 0; ps--) if (speed > minRate(ps)) break;
  let cd = clkDiv(ps, fact);
  let div = Math.floor(CLK / (cd * speed));
  if (div < 9 || div > 255) { div = Math.floor(div / 2); cd *= 2; fact = 0; }
  if (Math.floor(16 * CLK / (cd * div)) - 16 * speed >= 16 * speed - Math.floor(16 * CLK / (cd * (div + 1)))) div++;
  if (fact === 1 && div % 2 === 0) { div /= 2; fact = 0; }
  return (((0x100 - div) << 8) | (fact << 2) | ps) | 0x80;
}
for (const b of [9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600]) {
  assert.equal(K.ch34xBaud(b).r1312, linuxCh341(b), "CH34x à " + b);
}
assert.deepEqual({ ...K.ch34xBaud(115200) }, { r1312: 0xcc83, r0f2c: 0x08 });
assert.deepEqual({ ...K.ch34xBaud(9600) }, { r1312: 0xb282, r0f2c: 0x0c });
ok("CH34x : registres de débit identiques au pilote Linux de 9 600 à 921 600 bauds");

// FTDI : valeurs connues de la note d'application FTDI, et débit effectif à moins de 3 %.
const FR = [0, 0.5, 0.25, 0.125, 0.375, 0.625, 0.75, 0.875];
function ftdiEffective(v) {
  const div = v.value & 0x3fff;
  const code = (v.value >> 14) | ((v.index >> 0) & 1) << 2;
  const d = div + FR[code];
  return d === 0 ? 3000000 : d === 1 ? 2000000 : 3000000 / d;
}
assert.deepEqual({ ...K.ftdiBaud(115200, false) }, { value: 0x001a, index: 0 });
assert.deepEqual({ ...K.ftdiBaud(9600, false) }, { value: 0x4138, index: 0 });
assert.deepEqual({ ...K.ftdiBaud(38400, false) }, { value: 0xc04e, index: 0 });
assert.deepEqual({ ...K.ftdiBaud(921600, false) }, { value: 0x8003, index: 0 });
for (const b of [9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600]) {
  assert.ok(Math.abs(ftdiEffective(K.ftdiBaud(b, false)) / b - 1) < 0.03, "FTDI à " + b);
}
// 0,375 : huitième codé sur le bit 16, placé dans l'index ; port A dans l'octet bas pour les puces H.
const b3 = K.ftdiBaud(Math.round(3000000 / 100.375), true);
assert.equal(b3.value, 100); assert.equal(b3.index, 0x0101);
ok("FTDI : diviseurs de débit (fractions codées), port des puces H");

// Un transfert : paquets pleins de 64 octets puis un paquet court, chacun précédé de 2 octets d'état.
const raw = [0x01, 0x60, ...Array.from({ length: 62 }, (_, i) => i), 0x01, 0x60, 0xaa, 0xbb];
assert.deepEqual(arr(K.ftdiStrip(Uint8Array.from(raw), 64)), [...Array.from({ length: 62 }, (_, i) => i), 0xaa, 0xbb]);
assert.equal(K.ftdiStrip(Uint8Array.from([0x01, 0x60]), 64).length, 0);
ok("FTDI : octets d'état retirés en tête de chaque paquet");

// ------------------------------------------------------------------ USB : faux appareils

function iface(number, cls, eps) {
  return { interfaceNumber: number, alternate: { interfaceClass: cls, endpoints: eps } };
}
const bulk = (inN, outN, size) => [
  { endpointNumber: inN, direction: "in", type: "bulk", packetSize: size || 64 },
  { endpointNumber: outN, direction: "out", type: "bulk", packetSize: size || 64 },
];

/** Faux appareil WebUSB : journal des commandes, paquets à lire, écritures relevées. */
function fakeUsb(o) {
  const log = [];
  const inbox = [];
  let waiting = null;
  const dev = {
    vendorId: o.vid, productId: o.pid, productName: o.name, serialNumber: o.serial || "",
    deviceVersionMajor: o.major || 0, configuration: null, configurations: [{ interfaces: o.interfaces }],
    log, written: [], closed: false,
    async open() { log.push("open"); },
    async selectConfiguration(v) { log.push("config " + v); dev.configuration = dev.configurations[0]; },
    async claimInterface(i) { log.push("claim " + i); },
    async releaseInterface(i) { log.push("release " + i); },
    async controlTransferOut(s, data) {
      log.push(["out", s.requestType, s.recipient, s.request, s.value, s.index, data ? arr(new Uint8Array(data.buffer || data)) : null]);
      return { status: o.stall && o.stall === s.request ? "stall" : "ok", bytesWritten: data ? data.byteLength : 0 };
    },
    async controlTransferIn(s, len) {
      log.push(["in", s.requestType, s.recipient, s.request, s.value, s.index, len]);
      return { status: "ok", data: new DataView(new Uint8Array(len).buffer) };
    },
    transferIn(ep, len) {
      if (dev.closed) return Promise.reject(new Error("appareil fermé"));
      if (inbox.length) return Promise.resolve(inbox.shift());
      return new Promise((res, rej) => { waiting = { res, rej }; });
    },
    async transferOut(ep, data) { dev.written.push([ep, arr(data)]); return { status: "ok", bytesWritten: data.length }; },
    async clearHalt() {},
    async close() {
      log.push("close");
      dev.closed = true;
      if (waiting) { waiting.rej(new Error("transfert interrompu")); waiting = null; }
    },
    feed(bytes) {
      const u = Uint8Array.from(bytes);
      const r = { status: "ok", data: new DataView(u.buffer) };
      if (waiting) { const w = waiting; waiting = null; w.res(r); } else inbox.push(r);
    },
    unplug() {
      if (waiting) { const w = waiting; waiting = null; w.rej(new Error("NetworkError: device unavailable")); }
    },
  };
  return dev;
}

const outs = (dev) => dev.log.filter((x) => Array.isArray(x) && x[0] === "out").map((x) => x.slice(1));

// u-blox F9P en USB natif : CDC-ACM (interface de commande 0, données 1).
{
  const dev = fakeUsb({
    vid: 0x1546, pid: 0x01a9, name: "u-blox GNSS receiver",
    interfaces: [iface(0, 0x02, [{ endpointNumber: 3, direction: "in", type: "interrupt", packetSize: 8 }]), iface(1, 0x0a, bulk(1, 2))],
  });
  assert.equal(K.usbDriver(dev), "cdc");
  const link = new K.UsbSerial(dev);
  const got = [];
  let closed = null;
  link.onData = (b) => got.push(...arr(b));
  link.onClose = (r) => { closed = r; };
  await link.open(115200);
  assert.deepEqual(dev.log.slice(0, 4), ["open", "config 1", "claim 0", "claim 1"]);
  assert.deepEqual(outs(dev), [
    ["class", "interface", 0x20, 0, 0, [0x00, 0xc2, 0x01, 0x00, 0, 0, 8]],
    ["class", "interface", 0x22, 3, 0, null],
  ]);
  dev.feed(enc("$GNGGA,1*00\r\n"));
  await tick(); await tick();
  assert.deepEqual(got, enc("$GNGGA,1*00\r\n"));
  assert.equal(await link.write(Uint8Array.from([0xd3, 0, 1, 2])), true);
  assert.deepEqual(dev.written, [[2, [0xd3, 0, 1, 2]]]);
  assert.equal(link.label, "u-blox GNSS receiver (CDC-ACM)");
  await link.close("détaché");
  assert.equal(closed, "détaché");
  assert.ok(dev.log.includes("release 0") && dev.log.includes("release 1") && dev.log.at(-1) === "close");
  assert.deepEqual({ ...link.ref() }, { vendorId: 0x1546, productId: 0x01a9, serialNumber: "" });
  ok("USB CDC-ACM (F9P natif) : interfaces, codage de ligne, lecture, écriture, fermeture");
}

// CH9102 (WCH, mais CDC) : pilote CDC malgré le fabricant WCH.
assert.equal(K.usbDriver({ vendorId: 0x1a86, productId: 0x55d4, configurations: [{ interfaces: [iface(0, 2, []), iface(1, 0x0a, bulk(2, 2))] }] }), "cdc");
assert.equal(K.usbDriver({ vendorId: 0x1a86, productId: 0x7523, configurations: [{ interfaces: [iface(0, 0xff, bulk(2, 2))] }] }), "ch34x");
assert.equal(K.usbDriver({ vendorId: 0x067b, productId: 0x2303, configurations: [{ interfaces: [iface(0, 0xff, [])] }] }), "pl2303");
assert.equal(K.usbDriver({ vendorId: 0x1234, productId: 1, configurations: [{ interfaces: [iface(0, 0xff, [])] }] }), null);
ok("USB : pilote choisi par la classe CDC d'abord, puis par le fabricant");

// CP2102 : séquence de mise en route, débit sur 4 octets, arrêt de l'UART à la fermeture.
{
  const dev = fakeUsb({ vid: 0x10c4, pid: 0xea60, name: "CP2102 USB to UART", interfaces: [iface(0, 0xff, bulk(1, 1))] });
  const link = new K.UsbSerial(dev);
  await link.open(115200);
  assert.deepEqual(outs(dev), [
    ["vendor", "interface", 0x00, 0x0001, 0, null],
    ["vendor", "interface", 0x07, 0x0303, 0, null],
    ["vendor", "interface", 0x1e, 0, 0, [0x00, 0xc2, 0x01, 0x00]],
    ["vendor", "interface", 0x03, 0x0800, 0, null],
  ]);
  await link.close();
  assert.deepEqual(outs(dev).at(-1), ["vendor", "interface", 0x00, 0x0000, 0, null]);
  ok("USB CP210x : activation, DTR/RTS, débit, 8N1, désactivation");
}

// CH340 : séquence du pilote, registres de débit à 115 200 bauds, DTR/RTS actifs à zéro.
{
  const dev = fakeUsb({ vid: 0x1a86, pid: 0x7523, name: "USB Serial", interfaces: [iface(0, 0xff, [...bulk(2, 2, 32), { endpointNumber: 1, direction: "in", type: "interrupt", packetSize: 8 }])] });
  const link = new K.UsbSerial(dev);
  await link.open(115200);
  const seq = dev.log.filter(Array.isArray).map((x) => [x[0], x[3], x[4], x[5]]);
  assert.deepEqual(seq, [
    ["in", 0x5f, 0, 0], ["out", 0xa1, 0, 0], ["out", 0x9a, 0x1312, 0xcc83], ["out", 0x9a, 0x0f2c, 0x08],
    ["in", 0x95, 0x2518, 0], ["out", 0x9a, 0x2518, 0xc3], ["in", 0x95, 0x0706, 0], ["out", 0xa1, 0x501f, 0xd90a],
    ["out", 0x9a, 0x1312, 0xcc83], ["out", 0x9a, 0x0f2c, 0x08], ["out", 0xa4, 0xff9f, 0], ["in", 0x95, 0x0706, 0],
  ]);
  assert.ok(dev.log.filter(Array.isArray).every((x) => x[1] === "vendor" && x[2] === "device"));
  assert.equal(link.ep.in, 2); assert.equal(link.ep.out, 2); assert.equal(link.ep.packet, 32);
  await link.close();
  ok("USB CH340 : séquence de mise en route du pilote Linux, débit, lignes de contrôle");
}

// FTDI FT232R : remise à zéro, lignes, débit, 8N1 ; octets d'état retirés à la lecture.
{
  const dev = fakeUsb({ vid: 0x0403, pid: 0x6001, name: "FT232R USB UART", major: 6, interfaces: [iface(0, 0xff, bulk(1, 2))] });
  const link = new K.UsbSerial(dev);
  const got = [];
  link.onData = (b) => got.push(...arr(b));
  await link.open(115200);
  assert.deepEqual(outs(dev), [
    ["vendor", "device", 0x00, 0, 1, null], ["vendor", "device", 0x01, 0x0303, 1, null],
    ["vendor", "device", 0x03, 0x001a, 0, null], ["vendor", "device", 0x04, 0x0008, 1, null],
  ]);
  dev.feed([0x01, 0x60]); // paquet d'état seul
  dev.feed([0x01, 0x60, ...enc("$GP")]);
  await tick(); await tick(); await tick();
  assert.deepEqual(got, enc("$GP"));
  await link.close();
  ok("USB FTDI : séquence, débit, lecture sans les octets d'état");
}

// FT2232H (puce H, deux ports) : port A dans l'index du débit.
{
  const dev = fakeUsb({ vid: 0x0403, pid: 0x6010, name: "Dual RS232-HS", major: 7, interfaces: [iface(0, 0xff, bulk(1, 2, 512)), iface(1, 0xff, bulk(3, 4, 512))] });
  const link = new K.UsbSerial(dev);
  await link.open(115200);
  assert.deepEqual(outs(dev)[2], ["vendor", "device", 0x03, 0x001a, 0x0001, null]);
  await link.close();
  ok("USB FTDI H : port A dans l'index du débit");
}

// Prolific, appareil inconnu : refus clair avant toute commande.
await assert.rejects(new K.UsbSerial(fakeUsb({ vid: 0x067b, pid: 0x2303, interfaces: [iface(0, 0xff, bulk(1, 2))] })).open(9600),
  // Copie de Vigie : dit ce qui marche, sans promettre une application qui refuse aussi cet adaptateur.
  VIGIE ? /^Error: adaptateur Prolific PL2303 : pas pris en charge ; utilisez un adaptateur FTDI, CP210x ou CH340\/CH341$/ : /PL2303/);
if (VIGIE) { assert.doesNotMatch(load("rover-liaisons.js"), /application Android à venir|Android app to come/); }
await assert.rejects(new K.UsbSerial(fakeUsb({ vid: 0x1234, pid: 0x0001, interfaces: [iface(0, 0xff, bulk(1, 2))] })).open(9600), /non reconnu/);
// Commande refusée (STALL) : interfaces libérées, appareil refermé, erreur rendue.
{
  const dev = fakeUsb({ vid: 0x10c4, pid: 0xea60, stall: 0x1e, interfaces: [iface(0, 0xff, bulk(1, 1))] });
  await assert.rejects(new K.UsbSerial(dev).open(115200), /0x1e refusée/);
  assert.ok(dev.log.includes("release 0") && dev.log.at(-1) === "close");
}
ok("USB : PL2303 et appareil inconnu refusés, commande refusée sans laisser l'appareil ouvert");

// Débranchement : lecture interrompue → onClose avec la raison.
{
  const dev = fakeUsb({ vid: 0x1546, pid: 0x01a9, interfaces: [iface(0, 0x02, []), iface(1, 0x0a, bulk(1, 2))] });
  const link = new K.UsbSerial(dev);
  let closed = null;
  link.onClose = (r) => { closed = r; };
  await link.open(115200);
  await tick();
  dev.unplug();
  for (let i = 0; i < 5 && !closed; i++) await tick();
  assert.match(closed, /liaison USB perdue/);
  assert.equal(link.isOpen, false);
  await assert.rejects(link.write(Uint8Array.from([1])), /fermée/);
  ok("USB : débranchement signalé, écriture ensuite refusée");
}

// File d'envoi bornée : dans l'ordre, et abandon des messages au-delà de MAX_PENDING.
{
  const dev = fakeUsb({ vid: 0x1546, pid: 0x01a9, interfaces: [iface(0, 0x02, []), iface(1, 0x0a, bulk(1, 2))] });
  let release;
  const gate = new Promise((r) => { release = r; });
  const order = [];
  dev.transferOut = async (ep, data) => { await gate; order.push(data.length); return { status: "ok", bytesWritten: data.length }; };
  const link = new K.UsbSerial(dev);
  await link.open(115200);
  const big = new Uint8Array(K.MAX_PENDING - 100);
  const r1 = link.write(big);
  const r2 = link.write(new Uint8Array(50));
  const r3 = link.write(new Uint8Array(200)); // dépasse : abandonné
  release();
  assert.deepEqual([await r1, await r2, await r3], [true, true, false]);
  assert.deepEqual(order, [K.MAX_PENDING - 100, 50]);
  assert.equal(link.dropped, 200); assert.equal(link.pending, 0);
  await link.close();
  ok("file d'envoi : ordre gardé, corrections en retard abandonnées par message entier");
}

// ------------------------------------------------------------------ Bluetooth LE : faux appareil

class Emitter {
  constructor() { this.h = {}; }
  addEventListener(t, f) { (this.h[t] = this.h[t] || []).push(f); }
  removeEventListener(t, f) { this.h[t] = (this.h[t] || []).filter((x) => x !== f); }
  emit(t, ev) { for (const f of this.h[t] || []) f(ev); }
}

function fakeBle(profile, opts) {
  const o = opts || {};
  const dev = new Emitter();
  dev.name = o.name || "ESP32 rover";
  const writes = [];
  const mkChar = (uuid, props) => {
    const ch = new Emitter();
    ch.uuid = uuid;
    ch.properties = props;
    ch.notifying = false;
    ch.startNotifications = async () => { ch.notifying = true; return ch; };
    ch.stopNotifications = async () => { ch.notifying = false; return ch; };
    ch.writeValueWithoutResponse = async (d) => { writes.push(["sans", arr(d)]); };
    ch.writeValueWithResponse = async (d) => { writes.push(["avec", arr(d)]); };
    ch.notify = (bytes) => {
      const u = Uint8Array.from(bytes);
      ch.value = new DataView(u.buffer);
      ch.emit("characteristicvaluechanged", { target: ch });
    };
    return ch;
  };
  const chars = {};
  chars[profile.notify] = mkChar(profile.notify, { notify: true, write: profile.notify === profile.write, writeWithoutResponse: !!o.noResp && profile.notify === profile.write });
  if (profile.write !== profile.notify) chars[profile.write] = mkChar(profile.write, { write: true, writeWithoutResponse: !!o.noResp });
  const service = { getCharacteristic: async (u) => { if (!chars[u]) throw new Error("absente"); return chars[u]; } };
  dev.gatt = {
    connected: false,
    async connect() { dev.gatt.connected = true; return { getPrimaryService: async (u) => { if (u !== profile.service) throw new Error("NotFoundError"); return service; } }; },
    disconnect() { dev.gatt.connected = false; },
  };
  dev.chars = chars;
  dev.writes = writes;
  dev.drop = () => { dev.gatt.connected = false; dev.emit("gattserverdisconnected", {}); };
  return dev;
}

{
  const nus = K.BLE_PROFILES.find((x) => x.name === "Nordic UART");
  const dev = fakeBle(nus, { noResp: true });
  const link = new K.BleSerial(dev, 20);
  const got = [];
  let closed = null;
  link.onData = (b) => got.push(...arr(b));
  link.onClose = (r) => { closed = r; };
  await link.open();
  assert.equal(link.label, "ESP32 rover (Nordic UART)");
  assert.ok(dev.chars[nus.notify].notifying);
  dev.chars[nus.notify].notify(enc("$GNGGA"));
  assert.deepEqual(got, enc("$GNGGA"));
  const msg = Uint8Array.from({ length: 50 }, (_, i) => i);
  assert.equal(await link.write(msg), true);
  assert.deepEqual(dev.writes.map((w) => [w[0], w[1].length]), [["sans", 20], ["sans", 20], ["sans", 10]]);
  assert.deepEqual(dev.writes.flatMap((w) => w[1]), arr(msg));
  dev.drop();
  assert.equal(closed, "Bluetooth LE déconnecté");
  assert.equal(link.isOpen, false);
  assert.equal(link.ref().device, dev);
  ok("BLE Nordic UART : notifications lues, écritures découpées en 20 octets sans réponse, perte signalée");
}
{
  const hm = K.BLE_PROFILES.find((x) => x.name.startsWith("HM-10"));
  const dev = fakeBle(hm, { name: "HC-08" });
  const link = new K.BleSerial(dev, 120);
  await link.open();
  assert.equal(link.profile.name, "HM-10 / CC254x");
  await link.write(new Uint8Array(130));
  assert.deepEqual(dev.writes.map((w) => [w[0], w[1].length]), [["avec", 120], ["avec", 10]]);
  await link.close("détaché");
  assert.equal(dev.gatt.connected, false);
  ok("BLE HM-10 : caractéristique unique, écriture avec réponse, paquets de 120 octets, fermeture");
}
await assert.rejects(new K.BleSerial(fakeBle({ service: "0000abcd-0000-1000-8000-00805f9b34fb", notify: "x", write: "x" })).open(), /aucun service série connu/);
ok("BLE : appareil sans profil série connu refusé");

// ------------------------------------------------------------------ Web Serial : faux port

function fakePort(info) {
  const written = [];
  let ctrl;
  const port = {
    opened: null,
    getInfo: () => info,
    async open(o) {
      port.opened = o;
      port.readable = new ReadableStream({ start(c) { ctrl = c; } });
      port.writable = new WritableStream({ write(chunk) { written.push(arr(chunk)); } });
    },
    async close() {
      if (port.readable && port.readable.locked) throw new Error("flux verrouillé");
      port.readable = null;
      port.closed = true;
    },
    push: (b) => ctrl.enqueue(Uint8Array.from(b)),
    fail: () => { ctrl.error(new Error("NetworkError")); port.readable = null; },
    written,
  };
  return port;
}

{
  const port = fakePort({ bluetoothServiceClassId: K.SPP });
  const link = new K.SerialLink(port, "bt");
  const got = [];
  link.onData = (b) => got.push(...arr(b));
  await link.open(115200);
  assert.equal(port.opened.baudRate, 115200);
  assert.equal(link.label, "Bluetooth classique (SPP)");
  port.push(enc("$GN"));
  await tick(); await tick();
  assert.deepEqual(got, enc("$GN"));
  assert.equal(await link.write(Uint8Array.from([0xd3, 1])), true);
  assert.deepEqual(port.written, [[0xd3, 1]]);
  await link.close();
  assert.equal(port.closed, true);
  ok("Web Serial (Bluetooth classique) : lecture, écriture, fermeture sans flux verrouillé");
}
{
  const port = fakePort({ usbVendorId: 0x1546, usbProductId: 0x01a9 });
  const link = new K.SerialLink(port, "serial");
  let closed = null;
  link.onClose = (r) => { closed = r; };
  await link.open(9600);
  assert.equal(link.label, "port série USB 1546:01a9");
  port.fail();
  for (let i = 0; i < 5 && !closed; i++) await tick();
  assert.equal(closed, "liaison série perdue");
  ok("Web Serial : perte du port signalée");
}

// ------------------------------------------------------------------ choix et demande des liaisons

const kinds = (pf) => K.linkKinds(pf).map((k) => k.id + (k.ok ? "+" : "-")).join(" ");
assert.equal(kinds(K.platform({ userAgent: "Mozilla/5.0 (Linux; Android 15) Chrome/150", usb: {}, serial: {}, bluetooth: {} }, true)), "usb+ bt+ ble+");
assert.equal(kinds(K.platform({ userAgent: "Mozilla/5.0 (Linux; Android 14) Chrome/130", usb: {}, bluetooth: {} }, true)), "usb+ bt- ble+");
assert.equal(kinds(K.platform({ userAgent: "Mozilla/5.0 (X11; Linux x86_64) Chrome/150", usb: {}, serial: {}, bluetooth: {} }, true)), "serial+ bt+ ble+");
assert.equal(kinds(K.platform({ userAgent: "Mozilla/5.0 (Macintosh) Firefox/140" }, true)), "serial- bt- ble-");
const insecure = K.linkKinds(K.platform({ userAgent: "Android", usb: {}, serial: {}, bluetooth: {} }, false));
assert.ok(insecure.every((k) => !k.ok && /HTTPS/.test(k.why)));
ok("liaisons proposées selon le navigateur (Android : USB par WebUSB ; ordinateur : Web Serial ; HTTPS exigé)");

{
  const calls = [];
  const port = fakePort({ bluetoothServiceClassId: K.SPP });
  const nav = {
    serial: {
      async requestPort(o) {
        calls.push(o ? JSON.parse(JSON.stringify(o)) : null);
        if (o && o.filters && calls.length === 1) { const e = new Error("filtre inconnu"); e.name = "TypeError"; throw e; }
        return port;
      },
      async getPorts() { return [port]; },
    },
    usb: {
      async requestDevice(o) { calls.push(JSON.parse(JSON.stringify(o))); return fakeUsb({ vid: 0x10c4, pid: 0xea60, interfaces: [iface(0, 0xff, bulk(1, 1))] }); },
      async getDevices() { return [fakeUsb({ vid: 0x10c4, pid: 0xea60, serial: "A1", interfaces: [] }), fakeUsb({ vid: 0x10c4, pid: 0xea60, serial: "B2", interfaces: [] })]; },
    },
    bluetooth: {
      async requestDevice(o) { calls.push(JSON.parse(JSON.stringify(o))); return fakeBle(K.BLE_PROFILES[0]); },
    },
  };
  const bt = await K.requestLink("bt", {}, nav);
  assert.equal(bt.kind, "bt");
  assert.deepEqual(calls[0], { filters: [{ bluetoothServiceClassId: K.SPP }], allowedBluetoothServiceClassIds: [K.SPP] });
  assert.equal(calls[1], null); // repli sans filtre
  const usb = await K.requestLink("usb", {}, nav);
  assert.equal(usb.driver, "cp210x");
  assert.ok(calls[2].filters.some((f) => f.classCode === 2) && calls[2].filters.some((f) => f.vendorId === 0x1a86));
  const ble = await K.requestLink("ble", { chunk: 60 }, nav);
  assert.equal(ble.chunk, 60);
  assert.equal(calls[3].filters.length, K.BLE_PROFILES.length);
  await K.requestLink("ble", { all: true }, nav);
  assert.equal(calls[4].acceptAllDevices, true); assert.equal(calls[4].optionalServices.length, K.BLE_PROFILES.length);
  // Reprise sans nouvelle demande : même port, même appareil USB (numéro de série), même appareil BLE.
  const again = await K.findGranted("bt", { port, info: port.getInfo() }, nav);
  assert.equal(again.port, port);
  const u = await K.findGranted("usb", { vendorId: 0x10c4, productId: 0xea60, serialNumber: "B2" }, nav);
  assert.equal(u.dev.serialNumber, "B2");
  assert.equal(await K.findGranted("usb", { vendorId: 0x10c4, productId: 0xea60, serialNumber: "C3" }, nav), null);
  const bdev = fakeBle(K.BLE_PROFILES[0]);
  assert.equal((await K.findGranted("ble", { device: bdev, chunk: 20 }, nav)).dev, bdev);
  ok("demande des liaisons (filtres SPP, WebUSB, BLE) et reprise d'un appareil déjà autorisé");
}

// ------------------------------------------------------------------ implantation, import, KML, DXF

{
  const t = R.texteImplantation(5, 36.86989764584402, 3, 4, -0.75, "fixed");
  assert.equal(t, "5,000 m, gisement 36,9°, 4,00 m au nord, 3,00 m à l'est, déblai 0,75 m.");
  const loin = R.texteImplantation(12, 180, 0, -12, 0.2, "float");
  assert.ok(loin.startsWith("12,00 m") && loin.includes("au sud") && loin.includes("remblai") && loin.includes("pas fixe"));
  const v = R.gisementDistance(0, 0, 3, 4);
  assert.ok(Math.abs(v.distance - 5) < 1e-12);
  const x = R.intersection({ e: 0, n: 0, alt: 100 }, { e: 2, n: 2, alt: 108 }, { e: 0, n: 2 }, { e: 2, n: 0 });
  assert.ok(Math.abs(x.e - 1) < 1e-9 && Math.abs(x.n - 1) < 1e-9 && Math.abs(x.alt - 104) < 1e-9);
  assert.equal(R.intersection({ e: 0, n: 0 }, { e: 1, n: 0 }, { e: 0, n: 1 }, { e: 1, n: 1 }), null);
  const csv = R.importCsv("nom;e;n;alt\nP;652469,023;6862035,259;35\n", "e", "n", "nom", "alt");
  assert.equal(csv.length, 1);
  assert.ok(Math.abs(csv[0].e - 652469.023) < 1e-6 && csv[0].name === "P" && csv[0].alt === 35);
  const kml = R.pointsKml([{ name: "A&B", lat: 48.8566, lon: 2.3522, alt: 35 }]);
  assert.ok(kml.includes("<Point>") && kml.includes("A&amp;B") && kml.includes("48.8566"));
  const dxf = R.pointsDxf([{ lat: 48, lon: 2 }, { lat: 48, lon: 2.001 }]);
  assert.ok(dxf.includes("POINT") && dxf.includes("EOF"));
  const pieces = R.pointsPieces([{ photo: { nom: "vue.txt", contenu_base64: "YQ==" } }]);
  assert.equal(pieces[0].contenu_base64, "YQ==");
  ok("implantation, gisement, intersection, CSV, KML, DXF et photo conservée");
}

console.log(n + " essais réussis");
