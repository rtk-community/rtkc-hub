// SPDX-License-Identifier: AGPL-3.0-or-later
// Tramage sans réseau. Lancer aussi seul avec node test-tramage.mjs.
import assert from "node:assert/strict";
import { RoverClient, RtcmFramer, crc24q } from "./rtkc-rover.mjs";

function trame(taille, premier) {
  const b = new Uint8Array(taille + 6);
  b.set([0xd3, taille >> 8, taille & 255, premier]);
  b.fill(0x55, 4, b.length - 3);
  const crc = crc24q(b.subarray(0, -3));
  b.set([crc >> 16, (crc >> 8) & 255, crc & 255], b.length - 3);
  return b;
}

const courte = trame(4, 0x3e);
const longue = trame(1023, 0x43);
const mauvaise = courte.slice();
mauvaise[mauvaise.length - 1] ^= 0xff;
const flux = Uint8Array.from([0x54, ...courte, ...mauvaise, ...longue, ...courte]);

// Chaque limite possible, y compris au milieu d'un en-tête ou d'un CRC.
for (let coupe = 0; coupe <= flux.length; coupe++) {
  const f = new RtcmFramer();
  const recues = [...f.push(flux.subarray(0, coupe)), ...f.push(flux.subarray(coupe))];
  assert.deepEqual(recues, [courte, longue, courte], `coupure à ${coupe}`);
  assert.equal(f.rejetees, 1);
}

// Les appels peuvent réutiliser un même tampon et conserver les résultats.
// En particulier, Buffer.slice() produit une vue dans Node, pas une copie.
const entree = Buffer.alloc(1);
const f = new RtcmFramer();
const recues = [];
for (const b of flux) {
  entree[0] = b;
  recues.push(...f.push(entree));
}
assert.deepEqual(recues, [courte, longue, courte]);
assert.equal(f.rejetees, 1);
const entiere = Buffer.from(longue);
const [sortie] = f.push(entiere);
entiere.fill(0);
assert.deepEqual(sortie, longue);
assert.deepEqual(recues, [courte, longue, courte]);

// Une correction incomplète sur l'ancienne connexion ne suit pas le rover
// lorsqu'il ouvre une autre liaison. Les messages texte restent ignorés.
class FauxWebSocket {
  recevoir(data) { this.onmessage({ data }); }
  close(code) { this.onclose({ code, reason: "" }); }
}
const hub = new RoverClient("https://hub.example.org");
hub.wsTicket = async () => ({ ticket: "ticket-fictif" });
const reprises = [];
const options = { WebSocket: FauxWebSocket, onFrame: (t) => reprises.push(t) };
const avant = await hub.wsNtrip("CT01", options);
avant.socket.recevoir(longue.slice(0, 900).buffer);
avant.close();
assert.deepEqual(reprises, []);
const apres = await hub.wsNtrip("CT01", options);
apres.socket.recevoir('{"event":{}}');
apres.socket.recevoir(courte.slice().buffer);
apres.close();
assert.deepEqual(reprises, [courte]);
