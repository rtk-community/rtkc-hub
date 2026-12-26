// SPDX-License-Identifier: AGPL-3.0-or-later
// Vigie, Réseau › VBS : carte de couverture lue avec la lecture du hub (GET /api/v1/vbs/coverage/assessment,
// src/vbs_couverture.c), sans navigateur (Node, vm), en français et en anglais. Un calcul périmé, un vbsd
// absent ou éteint sont dits au-dessus de la carte ; le statut affiché d'une tuile est celui du hub.
"use strict";
const assert = require("node:assert/strict");
const vm = require("node:vm");
const fs = require("node:fs");
let page;
const join = (...a) => a.filter((x) => typeof x === "string").join(" ");
const rendu = {
  point: (c, t) => "[" + c + "] " + t, tete: (i, titre, droite) => "<h2>" + titre + "</h2><b>" + droite + "</b>", ph: join, vide: join,
  message: (s, t) => "[" + s + "] " + t, inconnu: join, nombre: (x) => String(x), esc: (s) => String(s).replaceAll("<", "&lt;").replaceAll('"', "&quot;"),
  bouton: (t, o) => "<button" + ((o && o.attrs) || "") + ">" + t + "</button>", eteinte: (d) => d.phrases.join(" "), moment: (x) => "@" + x, tel: () => false, MONO: "",
  duree: (s) => (s >= 86400 ? Math.floor(s / 86400) + " j" : Math.floor(s / 3600) + " h")
};
const VigieFond = { mercator: (la) => Math.log(Math.tan(Math.PI / 4 + la * Math.PI / 360)), mercatorInverse: (m) => (2 * Math.atan(Math.exp(m)) - Math.PI / 2) * 180 / Math.PI,
  actif: () => fondReel, place: () => "", surFond: () => "" };
let fondReel = false;
// Le menu, ses états et ses lectures sont ceux de Vigie. Seul le rendu est simplifié.
const ctx = vm.createContext({
  window: {innerWidth:1440, addEventListener() {}},
  Vigie: { page: (p) => { page = p; }, esc: rendu.esc, fictif: () => " (fictif)", zoomBoutons: () => "" }, VigieFond
});
vm.runInContext(fs.readFileSync(__dirname + "/../vigie/reseau-commun.js", "utf8"), ctx);
Object.assign(ctx.VR, rendu);
vm.runInContext(["vbs-trace.js", "vbs-zones.js", "vbs.js"].map((f) => fs.readFileSync(__dirname + "/../vigie/" + f, "utf8")).join("\n"), ctx);
const vbs = { enabled: true, decide_available: true, mountpoint: "VBS", tiles: "hex", frame: "ETRF2000",
  files: { base_cache: { present: true }, coordinates: { present: true } }, bases: {}, sessions: { vbsd_feeds: 1 }, runtime: { state: "unknown" } };
const T = (html) => html.replace(/<[^>]+>/g, " ").replace(/\s+/g, " ");
const cov = { computed_at: "2026-11-23T08:00:00+00:00", tiles: [
  { tile: "A", clat: 45.0, clon: 4.0, served: true, rule: "R2", reason: "R2 SERVE", nearest_km: 5, master: "B1", naux: 1, longest_km: 9 },
  { tile: "B", clat: 45.1, clon: 4.1, served: false, rule: "R1", reason: "R1 404: already covered", nearest_km: 3 },
  { tile: "C", clat: 46.0, clon: 5.0, served: false, rule: "R1", reason: "R1 404: no bases in range", nearest_km: 0 }] };
const draw = (ev, lg = "fr") => page.contenu(lg, { vbs, reg: null, me: { role: "admin" }, cov, eval: ev, sondes: [], bases: [] });
const classes = (h) => [...h.matchAll(/data-classe="(\w+)"/g)].map((m) => m[1]).join(",");

// 0. Sans lecture du hub (hub plus ancien, route absente) : la décision de vbsd telle quelle, aucun bandeau.
vbs.coverage_error = {reason:"storage", at:"2026-10-31T12:15:00Z"};
assert.match(T(draw(null)), /\[warn\].*31.*carte.*enregistr/i);
assert.match(T(draw(null, "en")), /\[warn\].*31.*map.*saved/i);
delete vbs.coverage_error;
assert.doesNotMatch(T(draw(null)), /Dernier échec/);
let h = draw(null);
assert.equal(classes(h), "vbs,near,hors");
assert.doesNotMatch(h, /data-vbs="(perime|moteur-absent|moteur-eteint|moteur-muet)"/);

// 1. Âge : date et âge dans l'en-tête ; bandeau « calcul périmé » au-delà du seuil.
const ev = (o) => Object.assign({ computed_at: cov.computed_at, age_s: 600, stale_after_s: 43200, stale: false, engine: "running", historical: false,
  tiles: [{ tile: "A", status: "vbs" }, { tile: "B", status: "near" }, { tile: "C", status: "out" }] }, o);
h = draw(ev());
assert.match(T(h), /calculée @2026-11-23T08:00:00\+00:00 \(il y a 0 h\)/);
assert.doesNotMatch(h, /data-vbs="perime"/);
assert.doesNotMatch(h, /data-ancien/);
h = draw(ev({ age_s: 2505600, stale: true, historical: true }));
assert.match(T(h), /\(il y a 29 j\)/);
assert.match(h, /data-vbs="perime"/);
assert.match(T(h), /\[warn\] Calcul périmé : il date de 29 j, au-delà de 12 h \(VBS_COVERAGE_STALE_H\)/);
assert.equal((h.match(/data-ancien="1"/g) || []).length, 3, "tuiles d'un ancien calcul marquées");
assert.match(h, /<title>Ancien calcul : pas l’état actuel du service\./);
assert.match(T(draw(ev({ age_s: 2505600, stale: true, historical: true }), "en")), /Stale computation: it is 29 j old, beyond 12 h/);

// 2. vbsd absent, éteint, pas vu en marche : dit au-dessus de la carte.
h = draw(ev({ engine: "missing", historical: true }));
assert.match(T(h), /\[err\] vbsd est absent de ce conteneur : cette carte est un ancien calcul \(@2026-11-23T08:00:00\+00:00\)/);
assert.match(h, /data-ancien="1"/);
h = draw(ev({ engine: "disabled", historical: true }));
assert.match(T(h), /\[warn\] Le VBS est éteint : cette carte est un ancien calcul/);
h = draw(ev({ engine: "not_observed" }));
assert.match(T(h), /vbsd n’est pas vu en marche/);
assert.doesNotMatch(h, /data-ancien/);
assert.match(T(draw(ev({ engine: "missing", historical: true }), "en")), /vbsd is missing from this container/);

// 3. Statut d'une tuile : celui du hub, par le nom de la tuile (ordre indifférent).
h = draw(ev({ tiles: [{ tile: "C", status: "out" }, { tile: "A", status: "near", why: "bases_silent" }, { tile: "B", status: "near" }] }));
assert.equal(classes(h), "near,near,hors");
assert.match(T(h), /Station virtuelle 0/);
// Statut inconnu ou tuile absente de la lecture : la décision de vbsd.
h = draw(ev({ tiles: [{ tile: "A", status: "???" }] }));
assert.equal(classes(h), "vbs,near,hors");

// 4. Bases du calcul : dessinées avec leur état ; une tuile qui n'a plus de base active le dit.
h = draw(ev({
  tiles: [{ tile: "A", status: "near", engine_status: "vbs", why: "bases_inactive", used: ["MUE", "ARC"] }, { tile: "B", status: "near" }, { tile: "C", status: "out" }],
  bases: [{ mp: "MUE", lat: 45.02, lon: 4.02, state: "silent", tiles: 1 }, { mp: "ARC", lat: 45.05, lon: 4.05, state: "archived", tiles: 1 },
    { mp: "ACT", lat: 45.08, lon: 4.08, state: "active", tiles: 3 }, { mp: "PARTIE", lat: null, lon: null, state: "unknown", tiles: 2 }] }));
const etats = [...h.matchAll(/data-vbs="base-calcul" data-etat="(\w+)"/g)].map((m) => m[1]).join(",");
assert.equal(etats, "silent,archived,active", "bases du calcul dessinées, sauf celle sans position");
assert.match(h, /stroke-dasharray="2.5 2"/, "base muette tiretée");
assert.equal((h.match(/data-vbs="base-barre"/g) || []).length, 1, "base archivée barrée");
assert.match(h, /<title>Base MUE · a servi au calcul de 1 tuile · muette<\/title>/);
assert.match(h, /<title>Base ACT · a servi au calcul de 3 tuiles · active<\/title>/);
const leg = T((/data-vbs="legende-bases"[^]*?<\/div>/.exec(h) || [""])[0]);
assert.match(leg, /Base du calcul, active 1/);
assert.match(leg, /Base du calcul, muette 1/);
assert.match(leg, /Base du calcul, archivée 1/);
assert.match(leg, /Base du calcul, inconnue \(plus dans la table des bases\) 1/);
assert.match(leg, /1 base du calcul sans position connue : pas dessinée\./);
assert.doesNotMatch(leg, /quarantaine/, "état absent : pas dans la légende");
assert.match(h, /Plus couverte par le VBS : aucune base de son calcul n’est active/);
assert.match(h, /Bases du calcul : MUE \(muette\), ARC \(archivée\)/);
// Une base du calcul qui est aussi sur la carte des rovers n'est dessinée qu'une fois.
h = page.contenu("fr", { vbs, reg: null, me: { role: "admin" }, cov, sondes: [], bases: [{ mp: "ACT", lat: 45.08, lon: 4.08 }, { mp: "AUTRE", lat: 45.09, lon: 4.09 }],
  eval: ev({ bases: [{ mp: "ACT", lat: 45.08, lon: 4.08, state: "active", tiles: 3 }] }) });
assert.equal((h.match(/data-vbs="base-calcul"/g) || []).length, 1);
assert.equal((h.match(/data-vbs="base"/g) || []).length, 1, "l'autre base reste un repère simple");
const MUE = { mp: "MUE", lat: 45.02, lon: 4.02, state: "silent", tiles: 1 };
assert.match(T(draw(ev({ bases: [MUE, { mp: "ACT", lat: 45.08, lon: 4.08, state: "active", tiles: 3 }] }), "en")), /Base of the computation, silent 1/);
// Plus aucune base du calcul n'est active : ni tuile, ni base, ni compte ; c'est dit, avec un bouton pour les montrer.
for (const [lg, motif] of [["fr", /Couverture à recalculer : la seule base/], ["en", /Coverage needs recomputing: the only base/]]) {
  h = draw(ev({ bases: [MUE] }), lg);
  assert.match(h, /data-vbs="calcul-perdu"/);
  assert.match(h, /data-vbs="voir-ancien" aria-pressed="false"/);
  assert.match(T(h), motif);
  assert.match(h, /data-vbs="carte"/, "la carte reste, vide");
  assert.doesNotMatch(h, /data-classe=|data-vbs="(base-calcul|resume|legende|legende-bases)"/);
}
assert.doesNotMatch(draw(ev({ bases: [] })), /data-vbs="calcul-perdu"/, "bases du calcul inconnues : rien de caché");

// 5. Portée : une tuile trop loin de toute base active est hors couverture, la distance est dite.
h = draw(ev({ max_km: 28, tiles: [{ tile: "A", status: "out", engine_status: "vbs", why: "too_far", active_km: 41.3 }, { tile: "B", status: "near", active_km: 12.4 },
  { tile: "C", status: "out", why: "no_active_base", active_km: null }] }));
assert.equal(classes(h), "hors,near,hors");
assert.match(h, /Hors couverture : trop loin de toute base active\.\nH?/);
assert.match(h, /base active la plus proche 41(\.3)? km \(portée 28 km\)/);
assert.match(h, /base active la plus proche 12(\.4)? km \(portée 28 km\)/);
assert.match(h, /Hors couverture : aucune base active de position connue\.[^]*base active la plus proche — \(portée 28 km\)/);
assert.match(T(h), /Hors couverture : aucune base autour, ou plus de 28 km de toute base active \(VBS_COVERAGE_MAX_KM\)\./);
assert.match(T(draw(ev({ max_km: 28 }), "en")), /more than 28 km from any active base/);

// 6. Mer : une station virtuelle en mer n'est plus proposée ; la note dit si le fond de carte a servi.
h = draw(ev({ sea_mask: true, tiles: [{ tile: "A", status: "near", engine_status: "vbs", why: "sea" }, { tile: "B", status: "near" }, { tile: "C", status: "out" }] }));
assert.equal(classes(h), "near,near,hors");
assert.match(h, /Centre de la tuile en mer : pas de station virtuelle proposée/);
assert.match(T(h), /Mer : d’après les fonds de carte du hub \(Natural Earth\)/);
assert.match(T(draw(ev({ sea_mask: false }))), /Mer : fond de carte absent, les tuiles en mer ne sont pas repérées\./);
assert.doesNotMatch(draw(null), /data-vbs="mer-note"/, "sans lecture du hub : rien de dit sur la mer");

// 7. Rendu des tuiles selon le fond, légende identique au rendu.
const opac = (html) => {
  const t = {}, l = {};
  for (const m of html.matchAll(/data-classe="(\w+)"[^>]*?fill-opacity="([\d.]+)" stroke-opacity="([\d.]+)"/g)) t[m[1]] = [Number(m[2]), Number(m[3])];
  for (const m of html.matchAll(/data-classe-cle="(\w+)" data-opacite="([\d.]+)"/g)) l[m[1]] = Number(m[2]);
  return { t, l };
};
const trois = ev({ tiles: [{ tile: "A", status: "vbs" }, { tile: "B", status: "near" }, { tile: "C", status: "out" }] });
for (const [reelX, ancienX, attendu] of [[false, false, { vbs: 0.72, near: 0.72, hors: 0.5 }], [false, true, { vbs: 0.3, near: 0.3, hors: 0.22 }],
  [true, false, { vbs: 0.45, near: 0.45, hors: 0.3 }], [true, true, { vbs: 0.2, near: 0.2, hors: 0.14 }]]) {
  fondReel = reelX;
  const o = opac(draw(ancienX ? Object.assign({}, trois, { historical: true }) : trois));
  const quoi = (reelX ? "fond réel" : "dessin du hub") + (ancienX ? ", ancien calcul" : "");
  assert.deepEqual(Object.fromEntries(Object.entries(o.t).map(([k, v]) => [k, v[0]])), attendu, "opacité des tuiles : " + quoi);
  assert.deepEqual(o.l, attendu, "légende = rendu : " + quoi);
  for (const k of ["tvbs", "tnear"]) assert.ok(draw(trois).includes("background:color-mix(in srgb,var(--" + k + ") "), "légende de la couleur des tuiles : " + k + ", " + quoi);
  if (reelX) {
    for (const k of Object.keys(o.t)) assert.ok(o.t[k][1] > o.t[k][0] && o.t[k][1] <= 1, "bord un peu plus marqué que le remplissage : " + quoi);
  }
}
fondReel = true;
let hr = draw(trois);
assert.match(hr, /data-classe="hors"[^>]*style="fill:var\(--mut\);stroke:var\(--ink2\)"/, "fond réel : hors couverture en gris moyen");
assert.match(hr, /data-classe="vbs"[^>]*stroke-width="\.5"[^>]*style="fill:var\(--tvbs\);stroke:var\(--tvbs\)"/, "fond réel : bord fin de la couleur de la tuile");
assert.match(hr, /data-classe-cle="hors"[^>]*background:color-mix\(in srgb,var\(--mut\) 30%,transparent\)/, "légende : même couleur et opacité");
assert.match(hr, /data-vbs="tout-voir" style="position:absolute;left:10px;top:10px/, "fond réel : « Tout voir » en haut, loin de l'attribution");
fondReel = false;
hr = draw(trois);
assert.match(hr, /data-vbs="tout-voir" style="position:absolute;left:10px;bottom:10px/, "dessin du hub : « Tout voir » en bas");
assert.match(hr, /data-classe="vbs"[^>]*style="fill:var\(--tvbs\);stroke:var\(--p\)"/, "dessin du hub : tuiles séparées par un trait du fond");

console.log("test_vbs_couverture.cjs : ok");
