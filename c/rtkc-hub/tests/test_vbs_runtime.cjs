// SPDX-License-Identifier: AGPL-3.0-or-later
// Vigie, Réseau › VBS : carte « État observé » et pastille de l'état du service, en français et en
// anglais, sans navigateur (Node, vm). La pastille ne dit jamais « en service » sur la seule foi de
// l'interrupteur : programme absent, fichiers non écrits, vbsd sans flux, rapport du moteur absent,
// périmé ou illisible sont dits. Un vbsd qui ne donne pas un champ : « non disponible avec ce moteur ».
"use strict";
const assert = require("node:assert/strict");
const vm = require("node:vm");
const fs = require("node:fs");
let page;
const join = (...a) => a.filter((x) => typeof x === "string").join(" ");
const rendu = {
  point: (c, t) => "[" + c + "] " + t, tete: (i, titre, droite) => "<h2>" + titre + "</h2><b>" + droite + "</b>", ph: join, vide: join, message: join, inconnu: join,
  nombre: (x) => String(x), esc: (s) => String(s).replaceAll("<", "&lt;"), bouton: join, eteinte: (d) => "[" + d.pastille + "] " + d.phrases.join(" "),
  moment: String, tel: () => false, MONO: ""
};
// Fond de carte (vigie/fond-carte.js, toujours chargé avant vbs.js) : sans fond réel ici.
const VigieFond = { mercator: (la) => Math.log(Math.tan(Math.PI / 4 + la * Math.PI / 360)), mercatorInverse: (m) => (2 * Math.atan(Math.exp(m)) - Math.PI / 2) * 180 / Math.PI,
  actif: () => false, place: () => "", surFond: () => "" };
// Le menu, ses états et ses lectures sont ceux de Vigie. Seul le rendu est simplifié.
const ctx = vm.createContext({
  window: {innerWidth:1440, addEventListener() {}},
  Vigie: { page: (p) => { page = p; }, esc: rendu.esc, fictif: () => " (fictif)", zoomBoutons: () => "" }, VigieFond
});
vm.runInContext(fs.readFileSync(__dirname + "/../vigie/reseau-commun.js", "utf8"), ctx);
Object.assign(ctx.VR, rendu);
vm.runInContext(["vbs-trace.js", "vbs-zones.js", "vbs.js"].map((f) => fs.readFileSync(__dirname + "/../vigie/" + f, "utf8")).join("\n"), ctx);
// Pastille de la carte « État du service » (section data-vbs="etat").
const etat = (html) => (/data-vbs="etat"><h2>[^<]*<\/h2><b>([^<]*)<\/b>/.exec(html) || [])[1] || "";
const base = {
  enabled: true, decide_available: true, mountpoint: "VBS", tiles: "hex", frame: "ETRF2000",
  files: { base_cache: { present: true }, coordinates: { present: true } }, bases: {}, sessions: { vbsd_feeds: 0 }
};
// Texte lu à l'écran : balises retirées, blancs réduits.
const T = (html) => html.replace(/<[^>]+>/g, " ").replace(/\s+/g, " ");
const draw = (v, lg = "fr") => page.contenu(lg, { vbs: Object.assign({}, base, v), reg: null, me: { role: "admin" } });

// 1. vbsd ancien (aucun rapport) : chaque fait observé séparément.
let h = draw({ decide_available: false, runtime: { state: "missing_binary" } });
assert.match(etat(h), /^\[err\] Programme vbsd absent/);
h = draw({ files: { base_cache: { present: false }, coordinates: { present: true } }, runtime: { state: "unknown" } });
assert.match(etat(h), /^\[err\] Fichiers de vbsd non écrits/);
assert.match(T(h), /synchronisation pas faite ou en échec/);
h = draw({ runtime: { state: "unknown" } });
assert.match(etat(h), /^\[warn\] vbsd ne tire aucun flux/);
assert.match(T(h), /aucun flux de base tiré/);
h = draw({ sessions: { vbsd_feeds: 3 }, runtime: { state: "unknown" } });
assert.match(etat(h), /^\[ok\] vbsd connecté au caster/);
assert.match(T(h), /Rapport du moteur non disponible avec ce moteur \(ou pas encore écrit\)/);
assert.match(T(h), /Qualité des positions non vérifiée/);
assert.doesNotMatch(h, /data-vbs="capacite"/, "aucune carte de capacité sans rapport");
assert.doesNotMatch(etat(h), /Allumé/);
// Réponse d'un hub antérieur (aucune clé runtime) : même chose, sans erreur.
assert.match(etat(draw({ sessions: { vbsd_feeds: 1 } })), /^\[ok\] vbsd connecté au caster/);

// 2. Rapport du moteur : son état l'emporte ; aucun champ manquant inventé.
for (const [state, couleur] of [["stale", "err"], ["invalid", "err"], ["degraded", "err"], ["configuration_pending", "warn"],
  ["passthrough", "warn"], ["mixed", "warn"], ["ready", "ok"], ["synthesizing", "ok"], ["etat-inconnu", "err"]]) {
  assert.match(etat(draw({ sessions: { vbsd_feeds: 2 }, runtime: { state } })), new RegExp("^\\[" + couleur + "\\] "), state);
}
const r = { state: "passthrough", age_s: 2, usage: { clients: 4, tiles: 1, feeds: 5 }, limits: { clients: 256, tiles: 64, feeds: 256 },
  modes: { synthesizing: 0, passthrough: 1, degraded: 0 }, clients_by_mode: { synthesizing: 0, passthrough: 4, degraded: 0 },
  requested_generation: "<script>", reference_generation: "ab".repeat(32), capabilities: { zones: null } };
h = draw({ runtime: r });
assert.match(etat(h), /^\[warn\] Relais d’une base physique/);
assert.match(T(h), /4 \/ 256/);
assert.match(T(h), /reçu il y a 2 s/);
assert.doesNotMatch(h, /<script/i);
assert.match(T(h), /Zones personnalisées non disponible avec ce moteur/);
assert.match(T(h), /Âge maximal admis des observations non disponible avec ce moteur/);
assert.match(T(h), /Processus en service non disponible avec ce moteur \/ non disponible avec ce moteur/);
assert.doesNotMatch(T(h), /NaN|undefined/);
assert.doesNotMatch(h, /data-vbs="fixation"/);
h = draw({ runtime: Object.assign({}, r, { metrics: { workers: 2, healthy_workers: 1, ewl_attempts: 3, ewl_fixed: 2, ewl_ratio_fail: 1 },
  capabilities: { zones: false }, max_observation_age_s: 3, inside_hull_required: true }) });
assert.match(T(h), /Processus en service 1 \/ 2/);
assert.match(T(h), /EWL 3 \/ 2 \/ 1/);
assert.match(T(h), /Zones personnalisées non/);
assert.match(T(h), /Centre dans l’enveloppe des bases exigé/);
assert.match(T(h), /Refus faute de capacité non disponible avec ce moteur/);

// 3. Anglais.
h = draw({ sessions: { vbsd_feeds: 0 }, runtime: { state: "unknown" } }, "en");
assert.match(T(h), /vbsd pulls no feed/);
assert.match(T(h), /Engine report not available with this engine/);
assert.match(T(h), /Position quality not verified/);
h = draw({ runtime: r }, "en");
assert.match(T(h), /Relaying a physical base/);
assert.match(T(h), /Custom zones not available with this engine/);
assert.doesNotMatch(T(h), /NaN|undefined/);

// 4. Interrupteur : il dit le réglage, pas l'état du service.
h = draw({ runtime: { state: "unknown" } });
assert.match(T(h), /\[mut\] Allumé \(réglage\)/);
assert.match(T(draw({ runtime: { state: "unknown" } }, "en")), /\[mut\] On \(setting\)/);
// 5. État dit par le lanceur du moteur : en marche sans rover, éteint, en panne et pourquoi, conteneur arrêté.
const moteur = (state, plus) => Object.assign({ state, age_s: 1, started_at: 1700000000, falls: 0, exit_code: null, cause: null,
  version: "081071364d6a9316c9919f8f0cae96cf8ee5a2e7", mrtklib: "49b28df4a7d2019eadb3ba56ee4dd2750612a2f1" }, plus);
const avec = (engine, plus, lg) => draw(Object.assign({ engine, runtime: { state: "unknown" } }, plus), lg);
h = avec(moteur("running"));
assert.match(etat(h), /^\[ok\] En marche, aucun rover/);
assert.match(T(h), /Moteur en marche, depuis /);
assert.match(T(h), /vbsd 0810713 · MRTKLIB 49b28df/);
assert.match(T(h), /vbsd n’en tire que pour un rover connecté/);
assert.doesNotMatch(T(h), /Arrêts imprévus/);
assert.match(etat(avec(moteur("running"), { sessions: { vbsd_feeds: 4, rovers_vbs: 1 } })), /^\[ok\] vbsd connecté au caster/);
assert.match(etat(avec(moteur("running"), { sessions: { vbsd_feeds: 0, rovers_vbs: 1 } })), /^\[warn\] vbsd ne tire aucun flux/);
for (const [state, couleur, texte] of [["off", "warn", "Consigne pas encore appliquée"], ["waiting", "warn", "Attend les références"], ["starting", "warn", "Démarrage"],
  ["silent", "err", "Conteneur du moteur arrêté"], ["failed", "err", "En panne, relancé"], ["invalid", "err", "État du moteur illisible"]]) {
  assert.ok(etat(avec(moteur(state))).startsWith("[" + couleur + "] " + texte), state);
}
h = avec(moteur("failed", { falls: 3, exit_code: 1, cause: "port_busy" }));
assert.match(T(h), /Le moteur s’est arrêté : son port est déjà pris \(code 1\)/);
assert.match(T(h), /Arrêts imprévus 3 \(son port est déjà pris\)/);
assert.doesNotMatch(T(h), /aucune base à lui donner/);
assert.match(T(avec(moteur("failed", { falls: 1, exit_code: 1, cause: "exited" }), { bases: { included: 0 } })), /aucune base à lui donner/);
assert.match(T(avec(moteur("silent"))), /--profile vbs-moteur up -d vbsd/);
assert.match(T(avec(moteur("silent"), {}, "en")), /engine container is stopped/);
assert.match(T(avec(moteur("failed", { cause: "<script>" }), {}, "en")), /The engine stopped: it stopped on its own/);
assert.doesNotMatch(avec(moteur("running", { version: "<script>" })), /<script/i);
// Lanceur qui n'écrit pas cet état : comme avant.
assert.match(etat(avec({ state: "unknown" })), /^\[warn\] vbsd ne tire aucun flux/);
// VBS éteint, conteneur du moteur arrêté : dit avant d'allumer. Moteur absent : comment l'installer.
const eteint = (v) => T(page.contenu("fr", { vbs: Object.assign({}, base, { enabled: false }, v), reg: null, me: { role: "admin" } }));
assert.match(eteint({ engine: moteur("silent") }), /ne calculerait rien une fois allumé/);
assert.doesNotMatch(eteint({ engine: moteur("off") }), /ne calculerait rien/);
assert.match(eteint({ decide_available: false }), /\[Moteur non installé\].*HUB_VBS=on/);
assert.match(eteint({}), /\[Éteinte sur ce hub\]/);
console.log("Vigie VBS, état observé FR/EN OK");
