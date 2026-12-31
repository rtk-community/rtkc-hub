// SPDX-License-Identifier: AGPL-3.0-or-later
// Contrôles RTCM du client rover, sans serveur ni WebSocket.
import assert from "node:assert/strict";
import { RtcmFramer, crc24q, msgType } from "./rtkc-rover.mjs";

function trame(charge) {
  const b = Uint8Array.from([0xd3, charge.length >> 8, charge.length & 255, ...charge]);
  const crc = crc24q(b);
  return Uint8Array.from([...b, crc >> 16, crc >> 8, crc]);
}

// Le contrôle de fin de trame ne fait pas partie des douze bits du type.
const vide = trame([]), courte = trame([0x43]);
assert.equal(msgType(vide), null);
assert.equal(msgType(courte), null);
for (const n of [2, 255, 256, 1023]) {
  const b = trame([0x43, 0x5f, ...new Array(n - 2).fill(0)]);
  assert.equal(msgType(b), 1077);
  for (let i = 0; i < b.length; i++) assert.equal(msgType(b.subarray(0, i)), null);
}

// Une trame sans type lisible reste transportable si son CRC est valide.
const bonne = trame([0x3e, 0xd0]), mauvaise = bonne.slice();
mauvaise[mauvaise.length - 1] ^= 1;
const flux = Uint8Array.from([0, ...vide, ...courte, ...mauvaise, ...bonne]);
for (let i = 0; i <= flux.length; i++) {
  const f = new RtcmFramer();
  const recues = [...f.push(flux.subarray(0, i)), ...f.push(flux.subarray(i))];
  assert.deepEqual(recues, [vide, courte, bonne]);
  assert.deepEqual(recues.map(msgType), [null, null, 1005]);
  assert.equal(f.rejetees, 1);
}
