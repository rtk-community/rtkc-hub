// SPDX-License-Identifier: AGPL-3.0-or-later
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

const fichier = path.join(__dirname, "../c/rtkc-hub/vigie/near.js");
const code = fs.readFileSync(fichier, "utf8");
const catalogue = "/api/v1/bases?limit=2000";
const compact = "/api/v1/bases-compact";
const capture = "/api/v1/caster/virtual";
const at = "2026-01-01T10:00:00Z";
const base = (mountpoint, lat, lon) => ({mountpoint, state:"active", lat, lon});
const admissible = mountpoint => ({mountpoint, near_candidate:true});
const esc = x => String(x).replaceAll("&", "&amp;").replaceAll("<", "&lt;").replaceAll('"', "&quot;");

function page(hash = "#bases-near") {
  let definition;
  const vide = () => "";
  const contexte = {
    Vigie: {
      page(d) { definition = d; },
      basesCompactes(doc) { return {bases:{items:doc.lignes, total:doc.lignes.length}}; }
    },
    VR: {
      esc, I:{}, ico:vide, tete:vide, ph:vide, rang2:vide, eteints:vide,
      bouton:(texte, o) => '<button' + o.attrs + '>' + texte + '</button>',
      message:(_ton, texte) => texte, point:(_ton, texte) => texte,
      lire:(api, url) => api(url), lireVbs:async () => ({}), nombre:(n, _lg, d = 0) => n.toFixed(d)
    },
    location:{hash}, window:{addEventListener() {}}
  };
  vm.createContext(contexte);
  vm.runInContext(code, contexte);
  contexte.Near.page(async () => null, vide, vide);
  return definition;
}

function monter(def, d, lg = "fr") {
  const elements = {"#near-repere":{}, "#near-filtre-bases":{}, "#near-bases-suite":{}};
  const main = {querySelector:id => elements[id], querySelectorAll:() => []};
  let html;
  const rendre = () => { html = def.contenu(lg, d); };
  def.brancher(main, d, {rendre});
  rendre();
  function changer(id, valeur) {
    elements[id].value = valeur;
    elements[id].onchange();
  }
  return {
    selectionner:nom => changer("#near-repere", nom),
    filtrer:statut => changer("#near-filtre-bases", statut),
    agrandir:() => elements["#near-bases-suite"].onclick(),
    html:() => html
  };
}

async function tester() {
  const def = page();
  const items = [
    base("REF", 0, 179.9), base("LOIN", 0, 170), base("B-PROCHE", 0, -179.9),
    base("A-PROCHE", 0, -179.9), base("POSIT_ABSENTE", null, 2), base("LAT_INVALIDE", 91, 4),
    base("MUET", 0, 179.91), base('<MP"', 0, 179.95)
  ];
  const releve = {state:"ok", at, bases_total:8, bases:[
    ...["LOIN", "B-PROCHE", "A-PROCHE", "POSIT_ABSENTE", "LAT_INVALIDE"].map(admissible),
    {mountpoint:'<MP"', near_candidate:false, exclusion:"emergency_stop"},
    {mountpoint:"SSR", near_candidate:false, exclusion:"ssr"},
    {mountpoint:"AUTRE", near_candidate:false, exclusion:"constructor"}
  ], rovers:[{id:"ROVER_SECRET", position:{lat:88.123456}}]};
  let role = "operator", autreDate = at, compactGrand = false, lectureCatalogue = true;
  const appels = [];
  const api = async url => {
    appels.push(url);
    if (url === "/api/v1/me") return {role};
    if (url === "/api/v1/near") return {state:"ok", at:autreDate, enabled:true, choices:{hysteresis_m:[500], alert_km:[50]},
      defaults:{hysteresis_m:500, alert_km:50}, hysteresis_m:500, alert_km:50};
    if (url === compact) return compactGrand ? {grand:true, champs:[], lignes:items} : null;
    if (url === catalogue) return lectureCatalogue ? {items, total:10} : null;
    if (url === capture) return releve;
    assert.fail("Appel inattendu " + url);
  };
  const d = await def.charger(api);
  assert.deepEqual(appels.sort(), ["/api/v1/me", "/api/v1/near", compact, catalogue, capture].sort());
  assert.ok(!d.virtuel);
  assert.equal(d.diagnostic.releve.rovers, undefined);
  const a = monter(def, d);
  a.selectionner("REF");
  let html = a.html();
  const aProche = html.indexOf('<td class="m">A-PROCHE</td><td>1</td><td>22.2 km</td>');
  const bProche = html.indexOf('<td class="m">B-PROCHE</td><td>2</td><td>22.2 km</td>');
  const loin = html.indexOf('<td class="m">LOIN</td><td>3</td>');
  assert.ok(aProche >= 0 && aProche < bProche && bProche < loin);
  assert.doesNotMatch(html, /<td class="m">REF<\/td>|ROVER_SECRET|88\.123456|<MP"/);
  assert.match(html, /Catalogue des bases partiel/);
  assert.match(html, /&lt;MP&quot;.*Arrêt d’urgence/);
  assert.match(html, /SSR<\/td>.*Flux SSR/);
  assert.match(html, /AUTRE<\/td>.*Motif inconnu/);
  assert.match(html, /MUET<\/td><td>—<\/td><td>—<\/td><td>Inconnue/);
  assert.match(html, /POSIT_ABSENTE<\/td><td>—<\/td><td>—<\/td><td>Candidate.*Position indisponible/);
  assert.doesNotMatch(html, /value="LAT_INVALIDE"/);
  a.filtrer("oui");
  assert.doesNotMatch(a.html(), /<td class="m">MUET<\/td>|<td class="m">SSR<\/td>/);
  a.filtrer("non");
  assert.match(a.html(), /<td class="m">SSR<\/td>/);
  assert.doesNotMatch(a.html(), /<td class="m">LOIN<\/td>/);
  a.filtrer("toutes");
  assert.match(def.contenu("en", {...d, near:{...d.near, pending:true}}), /waiting to be applied/);
  assert.match(def.contenu("en", {...d, diagnostic:{...d.diagnostic, releve:{...releve, truncated:true}}}),
    /Partial caster snapshot/);

  autreDate = "2026-01-01T10:00:05Z";
  html = def.contenu("en", await def.charger(api));
  assert.match(html, /Eligibility unknown/);
  assert.doesNotMatch(html, /22\.2 km|Emergency stop/);
  autreDate = at;
  assert.match(def.contenu("en", {...d, near:{...d.near, state:"unknown", at}}), /Eligibility unknown/);
  lectureCatalogue = false;
  html = def.contenu("en", await def.charger(api));
  assert.match(html, /Base catalogue unavailable/);
  assert.match(html, /Emergency stop/);
  assert.match(html, /No usable coordinates/);
  compactGrand = true;
  appels.length = 0;
  html = def.contenu("en", await def.charger(api));
  assert.ok(appels.includes(compact));
  assert.ok(!appels.includes(catalogue));
  assert.match(html, /22\.2 km/);
  assert.doesNotMatch(html, /Partial base catalogue/);

  const plus = Array.from({length:60}, (_, i) => base("BASE_" + i, 0, i));
  const etendu = monter(def, {...d, diagnostic:{catalogue:{bases:plus}, releve:null}});
  assert.equal((etendu.html().match(/<td class="m">BASE_/g) || []).length, 50);
  etendu.agrandir();
  assert.equal((etendu.html().match(/<td class="m">BASE_/g) || []).length, 60);

  for (const [profil, ancre] of [["viewer", "#bases-near"], ["owner", "#bases-near"], ["operator", ""], ["admin", "#conseil"]]) {
    role = profil;
    appels.length = 0;
    await page(ancre).charger(api);
    assert.ok(!appels.includes(catalogue) && !appels.includes(compact) && !appels.includes(capture));
  }
  console.log("Classement NEAR de Vigie : distances, filtres, motifs, données manquantes et accès vérifiés.");
}

tester().catch(e => { console.error(e); process.exitCode = 1; });
