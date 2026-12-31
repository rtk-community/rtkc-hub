// SPDX-License-Identifier: AGPL-3.0-or-later
"use strict";
const assert = require("node:assert/strict");
const vm = require("node:vm");
const fs = require("node:fs");
const path = require("node:path");
const test = require("node:test");
const source = fs.readFileSync(path.join(__dirname, "../c/rtkc-hub/vigie/base.js"), "utf8");
const ctx = vm.createContext({ location: {hash:"#TEST"}, Vigie: {page() {}},
  document: {documentElement: {lang:"fr"}}, window:{},
  VB: {esc:String, card:(icon,title,date,body)=>[title,date,body].join(" "), msg:(k,v)=>v,
    nb:(v,n,l)=>v.toLocaleString(l,{minimumFractionDigits:n})},
  Date: class extends Date {
    constructor(...args) { super(...(args.length ? args : [Date.UTC(2026,1,1,12)])); }
  }
});
vm.runInContext(source.replace("  lireOnglet();\n\n  Vigie.page", "  Object.assign(globalThis, { jours, disponibilite });\n  Vigie.page"), ctx);

test("Jour de création, seulement le temps écoulé jusqu’à midi UTC", () => {
  const d = {b:{created_at:"2026-02-01T11:00:00Z"},
    stats:{daily:[{day:"2026-02-01",minutes_with_data:48}]}};
  const j = ctx.jours(d);
  assert.equal(j.length,1);
  assert.equal(j[0].minutes,60);
  assert.equal(j[0].pct,80);
  assert.equal(j[0].manque,12);
});
for (const lg of ["fr","en"]) {
  test("Présence, couverture, zéro, absence et collecte arrêtée · " + lg, () => {
    const d = {b:{}, lu:{fenetres:true}, fenetres:{until:"2026-01-01T01:00:00+01:00",enabled:false,
      windows:[{hours:168,polls:50,covered:30,pct:72.5},{hours:24,polls:7,covered:4,pct:0},
        {hours:720,polls:0,covered:0,pct:null}]}};
    const h = ctx.disponibilite(d,lg);
    assert.match(h,/2026-01-01 00:00 UTC/);
    assert.match(h,/24 h.*0[,.]00 %.*4 \/ 96.*72[,.]50 %.*30 \/ 672.*30 [jd].*—/);
    assert.match(h,lg==="fr"?/désactivée/:/disabled/);
    d.fenetres = null;
    assert.doesNotMatch(ctx.disponibilite(d,lg),/%/);
    d.b.demo=true;
    assert.equal(ctx.disponibilite(d,lg),"");
  });
}
