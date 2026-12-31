// SPDX-License-Identifier: AGPL-3.0-or-later
"use strict";
const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const fichier = path.join(__dirname, "../c/rtkc-hub/vigie/continuite-station.js");
const window = {};
vm.runInNewContext(fs.readFileSync(fichier, "utf8").replace("window.VigieContinuite = {",
  "window.VigieContinuite = { lireReleve,"), {window});
const v = window.VigieContinuite;
const now = 1760000000123;
const base = {mountpoint: "MONT", at: new Date(now).toISOString()};
const r = {format: "rtkc-path-1", at_ms: now, mountpoint: "MONT", type: 1077,
  input_ms: now - 3, produced_ms: now - 2, written_ms: now - 1, state: "sent", reason: null};
const lire = (x, age = 0, d = base) => v.lireReleve(JSON.stringify({...r, ...x}), d, age);
test("Instantané de même base, horloge cohérente, moins de deux minutes", () => {
  assert.equal(lire({}, 119999).releve.type, 1077);
  assert.equal(lire({}, 120000).erreur, "ancien");
  assert.equal(lire({mountpoint: "mont"}).erreur, "base");
  assert.equal(lire({at_ms: now + 5001}).erreur, "horloge");
  assert.equal(lire({}, 0, {...base, clock_shift: true}).erreur, "horloge");
});
test("Rejet du format inconnu, des champs invalides et des relevés incomplets", () => {
  for (const x of [{type: 0}, {type: 4096}, {format: "futur"}, {state: "__proto__"}, {reason: "constructor"},
    {input_ms: "1"}, {produced_ms: -1}, {written_ms: null}, {written_ms: now + 5001}, {at_ms: Number.MAX_SAFE_INTEGER}]) {
    assert.equal(lire(x).erreur, "format");
  }
  for (const s of ["{", "x".repeat(701), "null"]) assert.equal(v.lireReleve(s, base, 0).erreur, "format");
  assert.equal(lire({state: "excluded", reason: "drop", written_ms: null}).releve.reason, "drop");
});
test("La dernière étape désigne le témoin et non un rover de terrain", () => {
  for (const [lg, mot] of [["fr", "Témoin Hub"], ["en", "Hub monitor"]]) {
    assert.equal(v.diagnostic(base, null, lg, 0).points[3].texte, mot);
  }
});
