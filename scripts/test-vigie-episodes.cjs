// SPDX-License-Identifier: AGPL-3.0-or-later
"use strict";
const assert = require("node:assert/strict");
const vm = require("node:vm");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");

test("Chronologie et récurrences par clé, source et montage", () => {
  let page, changer;
  const VA = new Proxy({
    esc: String, date: v => isNaN(Date.parse(v)) ? null : new Date(v),
    jourHeure: String, bouton: v => "<button>" + v + "</button>",
    carte: (ico, titre, n, html) => html
  }, { get: (o,k) => o[k] || (() => "") });
  vm.runInNewContext(fs.readFileSync(path.join(__dirname, "../c/rtkc-hub/vigie/alertes.js"), "utf8"),
    { VA, window: { VigieCauses: { sansCause: String } }, Vigie: { page: p => { page = p; } } });
  const date = min => new Date(Date.now() - 60000 * min).toISOString();
  const a = { id: 8, key: "flux:A", source: "caster", mountpoint: "A", message: "active", opened_at: date(2) };
  const b = { ...a, id: 7, message: "ancienne", opened_at: date(22), resolved_at: date(12) };
  const d = { me: {role:"operator"}, canaux: {}, noms: {}, ouvertes: [a], resolues: [
    b, { ...b, id: 6, message: "récente", resolved_at: date(5) },
    { ...b, id: 5, source: "autre", message: "autre" }, { ...b, id: 4, mountpoint: "B", message: "autre" },
    { ...b, id: 3, key: "A", message: "autre" }, { ...b, id: 2, resolved_at: date(13000), message: "expirée" }
  ] };
  const h = page.contenu("fr", d);
  assert.match(h, /active.*Résolutions précédentes.*· 2.*récente.*ancienne.*10 min/);
  assert.doesNotMatch(h, /autre|expirée/);
  assert.equal(h.match(/<button>/g).length, 1);
  page.brancher({querySelector: () => null, querySelectorAll: () => Array.from({length:3},
    () => ({addEventListener: (k, f) => { changer = f; }}))}, d, {langue: () => "en", rendre() {}});
  changer({preventDefault() {}});
  const resolues = page.contenu("en", d);
  assert.match(resolues, /récente.*Previous resolutions.*· 1.*ancienne/);
  assert.equal(resolues.match(/autre/g).length, 3);
  assert.doesNotMatch(resolues, /expirée|<button>/);
});
