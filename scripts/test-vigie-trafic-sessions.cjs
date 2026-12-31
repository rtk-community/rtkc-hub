// SPDX-License-Identifier: AGPL-3.0-or-later
"use strict";
const assert = require("node:assert/strict");
const test = require("node:test");
const vm = require("node:vm");
const fs = require("node:fs");
const path = require("node:path");

test("Le trafic dépend des octets et du sens, même sur téléphone", async () => {
  let page, tel = false, now = 1800000000000;
  const VR = new Proxy({ lire: async () => null, tel: () => tel, ligneTel: (a,b,c) => c },
    { get: (o,k) => o[k] || (() => "") });
  vm.runInNewContext(fs.readFileSync(path.join(__dirname, "../c/rtkc-hub/vigie/sessions.js"), "utf8"),
    { Vigie: { page: p => { page = p; } }, VR, Date: class extends Date { static now() { return now; } } });
  async function lire(tx, rx, id = 1, at = now, lg = "fr") {
    const s = { id, kind: "client", sent_bytes: tx, received_bytes: rx, last_seen_at: new Date(at).toISOString() };
    const d = await page.charger(async url => url.includes("active=true") ? [s, { ...s, id: 8, kind: "source" }] : null);
    return page.contenu(lg, d, {esc: String});
  }
  assert.match(await lire(10,10), /Premier relevé/);
  now += 10000;
  assert.match(await lire(12,10), /Hausse il y a 0 s.*Stable ≥ 10 s/);
  tel = true;
  now += 10000;
  assert.match(await lire(12,13), /Hausse il y a 10 s.*Hausse il y a 0 s/);
  now += 40000;
  assert.match(await lire(12,13,1,now-40000), /Relevé ancien · 40 s/);
  assert.match(await lire(0,0), /Premier relevé/);
  now += 10000;
  assert.match(await lire(21,3,2,now,"en"), /First sample.*Increase 0 s ago/);
  assert.doesNotMatch(await lire(null,null), /Hausse|Stable ≥|Premier relevé/);
});
