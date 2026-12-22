// SPDX-License-Identifier: AGPL-3.0-or-later
// Tracé de chaque pays pour une zone de tuiles VBS (vigie/vbs-trace.js) : polygone simple, 256 sommets au
// plus, aucune terre laissée dehors, voisins lointains dehors. --zones FICHIER : écrit les tracés au format
// de vbsd, pour les faire relire par le contrôle C du hub.
"use strict";
const fs = require("fs"), vm = require("vm"), assert = require("assert");
const lire = (f) => fs.readFileSync(__dirname + "/../" + f, "utf8"), GEO = "../../crates/hub/static/geo/";
const vbs = lire("vigie/vbs.js"), a = vbs.indexOf("  function anneaux(f)"), b = vbs.indexOf("  // Pays (fond du monde) qui contient");
assert(a > 0 && b > a, "anneaux et boitePays de vbs.js");
const c = { console };
vm.runInNewContext(lire("vigie/vbs-trace.js") + "\n" + vbs.slice(a, b) + "\nthis.T = VigieVbsTrace; this.anneaux = anneaux; this.boite = boitePays;", c);
const dedans = (p, lat, lon) => {
  let r = false;
  for (let i = 0, j = p.length - 1; i < p.length; j = i++) {
    if ((p[i][0] > lat) !== (p[j][0] > lat) && lon < (p[j][1] - p[i][1]) * (lat - p[i][0]) / (p[j][0] - p[i][0]) + p[i][1]) { r = !r; }
  }
  return r;
};
const sans = [], larges = [], lignes = [], tr = {};
let n = 0;
for (const f of JSON.parse(lire(GEO + "monde.json")).features) {
  const q = c.boite(f), id = f.properties.id;
  if (!q || q[1] < -80 || q[3] > 80) { continue; }
  const bo = [q[0] - 0.5, q[1] - 0.5, q[2] + 0.5, q[3] + 0.5], doc = JSON.parse(lire(GEO + "pays/" + id + ".json")), t = c.T.tracerPays(doc, bo);
  n++;
  if (!t) { sans.push(id); continue; }
  tr[id] = t.points;
  if (t.marge > 10) { larges.push(id); }
  assert(t.points.length >= 3 && t.points.length <= 256 && c.T.simple(t.points), id + " : polygone simple de 256 sommets au plus");
  const terres = doc.features.flatMap((x) => [...c.anneaux(x)]).filter((r) => r.some((p) => p[0] >= bo[0] && p[0] <= bo[2] && p[1] >= bo[1] && p[1] <= bo[3])).flat();
  assert.strictEqual(terres.filter((p) => !dedans(t.points, p[1], p[0])).length, 0, id + " : terre laissée hors du tracé");
  lignes.push("zone " + id + " hex 225 polygon " + t.points.map((p) => p.join(" ")).join(" "));
}
assert(n > 200, "pays essayés : " + n);
assert.deepStrictEqual(sans, ["FJI"], "sans tracé : les Fidji seulement (ligne de changement de date), qui gardent un rectangle");
assert.deepStrictEqual(larges.sort(), ["ARG", "CHL", "COD", "IDN", "PHL"], "marge de plus de 10 km");
for (const [quoi, lat, lon, attendu] of [["Paris", 48.85, 2.35, true], ["Ouessant", 48.46, -5.1, true], ["Corse", 42.1, 9.1, true], ["Turin", 45.07, 7.69, false], ["Bruxelles", 50.85, 4.35, false], ["Barcelone", 41.39, 2.17, false], ["Guyane", 4.9, -52.3, false]]) {
  assert.strictEqual(dedans(tr.FRA, lat, lon), attendu, "France : " + quoi);
}
// Formes simples : pas de terre, papillon refusé.
assert.strictEqual(c.T.tracerPays({ features: [] }, [0, 0, 1, 1]), null);
assert.strictEqual(c.T.tracerPays(null, [0, 0, 1, 1]), null);
assert(!c.T.simple([[0, 0], [1, 1], [0, 1], [1, 0]]), "papillon");
assert(c.T.simple([[0, 0], [0, 1], [1, 1], [1, 0]]), "carré");
const k = process.argv.indexOf("--zones");
if (k > 0) { fs.writeFileSync(process.argv[k + 1], lignes.join("\n") + "\n"); }
console.log("test_vbs_trace.cjs : " + n + " pays, ok");
