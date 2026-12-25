// SPDX-License-Identifier: AGPL-3.0-or-later
// Les rappels de la page sont exécutés avec une horloge et une liaison en mémoire.
const vm = require("node:vm");
const fs = require("node:fs");
const path = require("node:path");
const source = fs.readFileSync(path.join(__dirname, "../vigie/rover.js"), "utf8");
const tickets = [], sockets = [], messages = [], base = {value: "A"};
let maintenant = 100000, panneau, delai, ecrits = 0;
const ctx = {
  document: {documentElement: {}, getElementById: () => base},
  location: {protocol: "https:", host: "example.invalid"},
  Date: {now: () => maintenant},
  WebSocket: class {
    constructor(url) { this.url = url; this.readyState = 1; sockets.push(this); }
    close() { this.readyState = 3; }
    send(s) { messages.push(s); }
  },
  setTimeout: (_, ms) => { delai = ms; }, clearTimeout() {}, setInterval() {}, clearInterval() {},
  ticket: () => new Promise(resolve => tickets.push(resolve)),
  montrer: (ton, texte) => { panneau = [ton, texte]; },
};
vm.runInNewContext(source.replace(/  if \(document.readyState[\s\S]*?\n}\)/, `
  api = ticket;
  bandeau = montrer;
  save = log = pastille = renderFix = renderBytes = keepAwake = renderCorrButton = renderBases = () => {};
  loadAdvice = async () => {};
  global.page = {S, startCorrections, stopCorrections, onNmea, sendGga, position, renderBandeau};
  ${source.match(/    \$\("rv-base"\)\.onchange = .*;/)?.[0] || ""}
})`), ctx);
const p = ctx.page;
function verifier(ok, nom) {
  console.log(ok ? "OK" : "ÉCART", nom);
  if (!ok) process.exitCode = 1;
}
function phrase(corps) { return "$" + corps + "*" + ctx.RoverCore.nmeaChecksum(corps); }
(async () => {
  const ancien = p.startCorrections();
  p.stopCorrections();
  const actuel = p.startCorrections();
  tickets[1]({ticket:"b"}); await actuel;
  const ws = sockets[0];
  tickets[0]({ticket:"a"}); await ancien;
  verifier(sockets.length === 1 && p.S.ws === ws, "une seule liaison");
  p.S.lastRtcm = maintenant; ws.onopen();
  verifier(panneau[0] === "warn" && /attente/.test(panneau[1]), "ouverture sans données");
  ws.onmessage({data: new Uint8Array([1])}); p.renderBandeau();
  verifier(panneau[0] === "ok", "premiers octets");
  p.onNmea(phrase("GNGGA,120000,,,,,0,00,99.9,,,,,,"));
  verifier(p.S.ggaAt === maintenant && !p.S.positionAt, "GGA vide récente");
  p.sendGga(); verifier(!messages.length, "aucune position vide");
  const ligne = phrase("GNGGA,120000,4707.40736,N,00133.25890,W,4,18,0.6,52.310,M,48.100,M,1.0,0001");
  p.onNmea(ligne); p.sendGga();
  verifier(messages.at(-1) === ligne, "première position");
  maintenant += 30000;
  p.sendGga(); const n = messages.length;
  maintenant += 1; p.sendGga(); p.renderBandeau();
  verifier(panneau[0] === "warn" && messages.length === n, "silence de plus de 30 secondes");
  p.S.browserPos = {lat: 42, lon: 1, alt: 50};
  verifier(p.position()?.lat === 42, "position récente du navigateur");
  p.onNmea(ligne); p.sendGga();
  verifier(messages.length === n + 1, "reprise");
  p.S.link = {write: async () => { ecrits++; return true; }};
  base.value = "B"; base.onchange?.();
  verifier(ws.readyState === 3 && tickets.length === 3 && p.S.mount === "B", "changement de base");
  p.stopCorrections(); ws.onmessage({data: new Uint8Array([2])});
  verifier(!ecrits, "aucune écriture après arrêt");
  p.S.wanted = true;
  for (const [code, sec] of Object.entries({caster_closed:2, caster_unavailable:2, caster_refused:2,
    invalid_message:2, unauthorized:600, token_revoked:600, mountpoint_unknown:300})) {
    const suite = p.startCorrections();
    tickets.at(-1)({ticket:"suivant"});
    await suite;
    delai = 0;
    sockets.at(-1).onclose({reason:JSON.stringify({code})});
    if (sec >= 300) verifier(panneau[1].includes((sec / 60) + " min"), "attente " + code);
    verifier(ctx.RoverCore.closeReason(code) !== code && delai === sec * 1000, code);
  }
})().catch(e => { console.error(e); process.exitCode = 1; });
