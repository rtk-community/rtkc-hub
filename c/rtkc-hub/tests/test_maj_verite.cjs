// SPDX-License-Identifier: AGPL-3.0-or-later
// Pages « Système › Mises à jour » et « Système › Serveur » de Vigie : « à jour » n'est écrit que si
// la machine a pu le vérifier ; sinon « non vérifiable ». Sans réseau ni navigateur.
//   node tests/test_maj_verite.cjs [DOSSIER_VIGIE]
"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const racine = path.resolve(process.argv[2] || path.join(__dirname, "../vigie"));

function page(fichier) {
  let def;
  const ctx = vm.createContext({
    document: { addEventListener() {}, documentElement: { lang: "fr" } }, window: { addEventListener() {} }, location: { search: "" }, URLSearchParams,
    Vigie: { page: (p) => { def = p; }, Muet: Error, esc: (s) => String(s ?? "").replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/"/g, "&quot;") },
  });
  for (const f of ["systeme-commun.js", fichier]) { vm.runInContext(fs.readFileSync(path.join(racine, f), "utf8"), ctx, { filename: f }); }
  return (lg, updates, action) => def.contenu(lg, { me: { role: "admin" }, host: { state: { updates, last_action: action || null }, last: null, suggestions: [] } })
    .replace(/<[^>]+>/g, " ").replace(/\s+/g, " ");
}
// Paquets en attente dans chaque relevé : « à jour » ne peut venir que du hub.
const base = { at: "2026-12-06T09:00:00Z", apt_count: 3, reboot_required: false, hub_branch: "main" };
const cas = [
  ["dépôt illisible (agent actuel)", { ...base, hub_rev: "", hub_behind: null }, "inconnu"],
  ["dépôt illisible (agent d'avant, retard 0)", { ...base, hub_rev: "", hub_behind: 0 }, "inconnu"],
  ["dépôt distant injoignable", { ...base, hub_rev: "abc1234", hub_behind: null }, "inconnu"],
  ["vérifié, rien de nouveau", { ...base, hub_rev: "abc1234", hub_behind: 0 }, "a-jour"],
  ["vérifié, deux nouveautés", { ...base, hub_rev: "abc1234", hub_behind: 2, hub_upcoming: [] }, "retard"],
];
const mots = {
  fr: { aJour: /à jour(?!\w)|Aucune nouveauté/, inconnu: /non vérifiable/, retard: /2 (disponibles|commits de retard)/ },
  en: { aJour: /up to date|Nothing new/, inconnu: /cannot be checked/, retard: /2 (available|commits behind)/ },
};
// Seuls les textes du hub : « mettre à jour », « mise(s) à jour » (titres, boutons) mis à part.
const net = (s) => s.replace(/(mettre|mises?) à jour/gi, "");
let n = 0, echecs = 0;
for (const fichier of ["mises-a-jour.js", "serveur.js"]) {
  const rendre = page(fichier);
  for (const lg of ["fr", "en"]) {
    for (const [nom, updates, attendu] of cas) {
      n++;
      const texte = net(rendre(lg, updates)), m = mots[lg];
      try {
        assert.equal(m.aJour.test(texte), attendu === "a-jour", "« à jour »");
        assert.equal(m.inconnu.test(texte), attendu === "inconnu", "« non vérifiable »");
        assert.equal(m.retard.test(texte), attendu === "retard", "retard");
      } catch (e) { echecs++; console.error(`ÉCHEC ${fichier} ${lg}, ${nom} : ${e.message.split("\n")[0]}`); }
    }
    // Aucun relevé de la machine : rien n'est affirmé.
    n++;
    if (mots[lg].aJour.test(net(rendre(lg, undefined)))) { echecs++; console.error(`ÉCHEC ${fichier} ${lg}, aucun relevé : dit à jour`); }
    // Paquets du système : « à jour » seulement si leur nombre a été vérifié (null sinon).
    for (const [apt, aJour] of [[0, true], [null, false]]) {
      n++;
      const m = /(?:Paquets(?: du système| Debian)?|(?:System|Debian) packages|Packages)\s*:?\s*(à jour|up to date|non vérifiable|cannot be checked|liste inconnue|list unknown)/i
        .exec(rendre(lg, { ...base, hub_rev: "abc1234", hub_behind: 2, hub_upcoming: [], apt_count: apt }));
      if (!m || /à jour|up to date/.test(m[1]) !== aJour) { echecs++; console.error(`ÉCHEC ${fichier} ${lg}, paquets apt_count=${apt} : ${m ? m[1] : "rien n'est dit"}`); }
    }
    // Résultat de la dernière action : celui du compte rendu.
    n++;
    const rate = rendre(lg, base, { action: "hub-update", ok: false, finished_at: "2026-12-06T09:00:00Z", output: "" });
    if (!(lg === "fr" ? /échec/ : /fail/).test(rate) || (lg === "fr" ? /réussie/ : /succe/).test(rate)) { echecs++; console.error(`ÉCHEC ${fichier} ${lg} : mise à jour ratée mal dite`); }
  }
}
console.log(`mises à jour, état dit par Vigie : ${n} vérifications, ${echecs} échec(s)`);
process.exit(echecs ? 1 : 0);
