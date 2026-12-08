#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
// Essai de la coquille Vigie (coquille.js) sans hub : relectures en vol en même temps.
// Une relecture partie AVANT un enregistrement (relecture périodique) qui répond APRÈS celle lancée par
// l'enregistrement ne doit rien écrire ni rendre : la page garde l'état de la dernière relecture, et une
// seule relecture périodique reste planifiée. Les réponses sont retenues par le serveur d'essai et
// libérées dans l'ordre voulu par l'essai (aucune pause ni minuterie : déterministe).
//   1. succès périmé après le succès le plus récent : ignoré (case, valeur, minuterie) ;
//   2. hub muet (503) pour la relecture périmée : ignoré (pas de bandeau « injoignable ») ;
//   3. relecture partie avant le clic, encore la dernière lancée, qui répond après l'enregistrement
//      (PATCH) mais avant la relecture de rafraichir() : ignorée (l'écriture la rend périmée) ;
//   4. relecture partie pendant l'enregistrement (hub pas encore à jour), qui répond avant sa fin : ignorée ;
//   5. écriture d'une page qui ne relit pas ensuite, relecture en vol : une relecture repart quand même ;
//   6. dernière relecture pendant une saisie (occupe()) : pas de rendu, une relecture planifiée ;
//   7. brouillon : case cochée sans être enregistrée, deux relectures périodiques (données changées),
//      puis « Enregistrer » : la case est restée cochée et la valeur envoyée au hub est « cochée ».
// Usage : node scripts/test-vigie-coquille-relectures.cjs <dossier vigie> <dossier de pages.js>
'use strict';
const path = require('path');
const http = require('http');
const fs = require('fs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-vigie-coquille.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};

const dir = path.resolve(process.argv[2] || 'c/rtkc-hub/vigie');
const gen = process.argv[3] ? path.resolve(process.argv[3]) : null;
const PAGE = `<!doctype html><html lang="fr"><head><meta charset="utf-8"><link rel="stylesheet" href="hub.css">
<script src="espion.js"></script>
<script src="affichage.js" defer></script><script src="gabarits.js" defer></script><script src="pages.js" defer></script>
<script src="coquille.js" defer></script><script src="essai.js" defer></script></head>
<body><div data-lang="fr"><div class="app"></div></div><div data-lang="en" hidden><div class="app" lang="en"></div></div></body></html>`;
// Minuteries de la coquille : seules celles qui relancent « charger » sont suivies (planifiées, pas
// encore parties ni annulées). Rendus comptés par l'évènement « vigie:rendu ».
const ESPION = `(function () {
  var st = window.setTimeout, ct = window.clearTimeout, actives = new Set();
  window.__relectures = function () { return actives.size; };
  window.setTimeout = function (f, ms) {
    var id = st.call(window, function () { actives.delete(id); f(); }, ms);
    // « relire » : relecture périodique (coquille d'après le 20/12) ; la dernière planifiée est gardée
    // pour que l'essai la lance lui-même (window.__relirePeriodique).
    if (typeof f === "function" && (f.name === "charger" || f.name === "relire")) { actives.add(id); window.__relirePeriodique = f; }
    return id;
  };
  window.clearTimeout = function (id) { actives.delete(id); return ct.call(window, id); };
  window.__rendus = 0;
  document.addEventListener("vigie:rendu", function () { window.__rendus++; });
  window.__recues = [];
})();`;
// Page d'essai : une case (réglage du hub) et le numéro de la relecture affichée. Intervalle d'une heure :
// aucune relecture périodique ne part pendant l'essai, l'essai les lance lui-même (outils.rafraichir()).
const ESSAI = `Vigie.page({ onglet: "accueil.html", titre: { fr: "Essai", en: "Test" }, intervalle: 3600000,
  charger: function (api) {
    // Un POST de lecture dans la relecture (comme la page Disques) : pas une écriture.
    return api("/api/v1/statut", { methode: "POST", corps: {} }).then(function () { return api("/api/v1/reglage"); })
      .then(function (j) { window.__recues.push(j.n); return j; }, function (e) { window.__recues.push("erreur"); throw e; });
  },
  contenu: function (lg, d) { return '<section class="p"><input id="champ"><input id="case" type="checkbox"' + (d.coche ? " checked" : "") +
    '><span id="val">' + d.n + '</span><button id="sans" type="button">sans relecture</button>' +
    '<input id="brouillon" type="checkbox"><button id="enr" type="button">Enregistrer</button></section>'; },
  brancher: function (main, d, outils) {
    window.__outils = outils;
    var c = main.querySelector("#case");
    c.addEventListener("change", function () {
      var on = c.checked; c.disabled = true;
      outils.api("/api/v1/reglage", { methode: "PATCH", corps: { coche: on } }).then(function () { outils.rafraichir(); });
    });
    // Formulaire à enregistrer (comme Calculs GNSS) : la case n'est lue qu'au clic sur « Enregistrer ».
    main.querySelector("#enr").addEventListener("click", function () {
      outils.api("/api/v1/brouillon", { methode: "PATCH", corps: { on: main.querySelector("#brouillon").checked } }).then(function () { outils.rafraichir(); });
    });
    // Écriture sans relecture demandée par la page.
    main.querySelector("#sans").addEventListener("click", function () { outils.api("/api/v1/reglage", { methode: "PATCH", corps: { coche: true } }).then(function () { window.__ecrit = true; }); });
  } });`;
const JSON_API = { '/api/v1/me': { id: 1, username: 'essai', role: 'admin', auth: 'session' }, '/api/v1/branding/name': { name: 'Hub' },
  '/api/v1/branding': { tagline: '' }, '/api/v1/overview': { bases: {}, alerts_open: {}, alerts_unacked: {} } };

// Réglage du hub, lu au moment de la demande (comme le vrai hub lit sa base) ; réponses retenues tant
// que « libre » est faux, libérées une à une par l'essai. Écriture (PATCH) retenue si « retenirPatch » :
// le hub ne l'applique qu'à sa réponse (clé « patch »).
let brouillonRecu = null;
let coche = false, compteur = 0, libre = true, retenirPatch = false, statuts = 0;
const retenues = new Map();
let attentes = [];
const arrivee = () => { const a = attentes; attentes = []; a.forEach((f) => f()); };
const envoyer = (r, statut, corps) => { r.writeHead(statut, { 'content-type': 'application/json' }); r.end(corps); };
const srv = http.createServer((q, r) => {
  const u = q.url.split('?')[0];
  if (u === '/api/v1/reglage' && q.method === 'PATCH') {
    let t = '';
    q.on('data', (x) => { t += x; });
    q.on('end', () => {
      const appliquer = () => { coche = !!JSON.parse(t).coche; };
      if (!retenirPatch) { appliquer(); return envoyer(r, 200, JSON.stringify({ ok: true })); }
      retenues.set('patch', { r, corps: JSON.stringify({ ok: true }), appliquer });
      arrivee();
    });
    return;
  }
  if (u === '/api/v1/brouillon' && q.method === 'PATCH') {
    let t = '';
    q.on('data', (x) => { t += x; });
    q.on('end', () => { brouillonRecu = JSON.parse(t).on; envoyer(r, 200, JSON.stringify({ ok: true })); });
    return;
  }
  if (u === '/api/v1/statut' && q.method === 'POST') { statuts++; return envoyer(r, 200, '{}'); }
  if (u === '/api/v1/reglage') {
    const n = ++compteur, corps = JSON.stringify({ n, coche });
    if (libre) return envoyer(r, 200, corps);
    retenues.set(n, { r, corps });
    arrivee();
    return;
  }
  if (u === '/vigie/connexion.html') { r.writeHead(200, { 'content-type': 'text/html' }); return r.end('<!doctype html><title>connexion</title>'); }
  if (JSON_API[u]) return envoyer(r, 200, JSON.stringify(JSON_API[u]));
  if (u === '/vigie/essai.html') { r.writeHead(200, { 'content-type': 'text/html' }); return r.end(PAGE); }
  if (u === '/vigie/essai.js') { r.writeHead(200, { 'content-type': 'text/javascript' }); return r.end(ESSAI); }
  if (u === '/vigie/espion.js') { r.writeHead(200, { 'content-type': 'text/javascript' }); return r.end(ESPION); }
  const nom = path.basename(u);
  for (const d of [dir, gen].filter(Boolean)) {
    const f = path.join(d, nom);
    if (u.startsWith('/vigie/') && fs.existsSync(f)) {
      r.writeHead(200, { 'content-type': nom.endsWith('.css') ? 'text/css' : 'text/javascript' }); return r.end(fs.readFileSync(f));
    }
  }
  r.writeHead(404); r.end();
});
// Attend que la demande « cle » (n° de relecture ou « patch ») soit arrivée au serveur (retenue) ; faux
// si elle n'arrive pas dans le délai (seulement quand l'essai échoue).
const demandee = (cle, delai = 10000) => new Promise((ok) => {
  const t = setTimeout(() => ok(false), delai);
  const voir = () => { if (retenues.has(cle)) { clearTimeout(t); ok(true); } else attentes.push(voir); };
  voir();
});
const liberer = (n, statut) => {
  const x = retenues.get(n); retenues.delete(n);
  if (x.appliquer) x.appliquer();
  envoyer(x.r, statut || 200, statut ? '' : x.corps);
};

(async () => {
  await new Promise((ok) => srv.listen(0, '127.0.0.1', ok));
  const b = await chromium.launch(OPTIONS_NAVIGATEUR);
  let echecs = 0, n = 0;
  const ok = (c, t) => { n++; if (!c) echecs++; console.log(`${c ? 'ok   ' : 'ÉCHEC'} ${t}`); };
  try {
    const p = await b.newPage();
    const base = `http://127.0.0.1:${srv.address().port}/vigie/essai.html`;
    const etat = () => p.evaluate(() => {
      const c = document.querySelector('[data-lang="fr"] #case'), v = document.querySelector('[data-lang="fr"] #val');
      return { coche: c ? c.checked : null, val: v ? v.textContent : null, offbar: !!document.querySelector('[data-lang="fr"] .offbar'),
        relectures: window.__relectures(), rendus: window.__rendus };
    });
    // La réponse n° n est arrivée dans la page et toutes les suites (promesses) ont tourné.
    const traitee = async (num) => {
      await p.waitForFunction((x) => window.__recues.includes(x), num);
      await p.evaluate(() => new Promise((ok) => setTimeout(ok, 0)));
    };
    const scenario = async (titre, perimeeEnErreur) => {
      coche = false; compteur = 0; libre = true;
      await p.goto(base);
      await p.waitForSelector('[data-lang="fr"] #val');
      const e0 = await etat();
      ok(e0.coche === false && e0.val === '1' && e0.relectures === 1, `${titre} : premier rendu (case décochée, relecture 1, une relecture planifiée)`);
      libre = false;
      // A : relecture périodique, partie avant l'enregistrement.
      await p.evaluate(() => { window.__outils.rafraichir(); });
      await demandee(2);
      // Enregistrement (case cochée) puis B : relecture lancée par l'enregistrement.
      await p.locator('[data-lang="fr"] #case').click();
      await demandee(3);
      liberer(3);
      await traitee(3);
      const e1 = await etat();
      ok(e1.coche === true && e1.val === '3', `${titre} : la relecture d'après l'enregistrement est affichée (case ${e1.coche}, relecture ${e1.val})`);
      const rendus = e1.rendus;
      // La relecture A, périmée, répond maintenant.
      liberer(2, perimeeEnErreur);
      await traitee(perimeeEnErreur ? 'erreur' : 2);
      const e2 = await etat();
      ok(e2.coche === true && e2.val === '3', `${titre} : la relecture périmée n'écrase rien (case ${e2.coche}, relecture ${e2.val})`);
      ok(e2.rendus === rendus, `${titre} : la relecture périmée ne rend pas la page (${e2.rendus - rendus} rendu(s) en trop)`);
      ok(!e2.offbar, `${titre} : pas de bandeau « Le hub ne répond plus »`);
      ok(e2.relectures === 1, `${titre} : une seule relecture périodique planifiée (${e2.relectures})`);
    };
    statuts = 0;
    await p.goto(base);
    await p.waitForSelector('[data-lang="fr"] #val');
    const e00 = await etat();
    ok(statuts === 1 && e00.relectures === 1, `POST de lecture dans la relecture : pas une écriture, une seule relecture (${statuts} POST, ${e00.relectures} planifiée(s))`);
    await scenario('succès périmé', 0);
    await scenario('hub muet pour la relecture périmée', 503);

    // Relecture A partie avant le clic, encore la dernière lancée au moment du clic, qui répond après
    // l'enregistrement (lu avant lui) et avant la relecture de rafraichir().
    const depart = async () => {
      coche = false; compteur = 0; libre = true; retenirPatch = false;
      await p.goto(base);
      await p.waitForSelector('[data-lang="fr"] #val');
      libre = false;
    };
    await depart();
    retenirPatch = true;
    await p.evaluate(() => { window.__outils.rafraichir(); });
    await demandee(2);
    await p.locator('[data-lang="fr"] #case').click();
    await demandee('patch');
    let r1 = (await etat()).rendus;
    liberer(2);
    await traitee(2);
    let e = await etat();
    ok(e.coche === true && e.val === '1' && e.rendus === r1, `avant le clic : la relecture lue avant l'enregistrement est ignorée (case ${e.coche}, relecture ${e.val}, ${e.rendus - r1} rendu(s))`);
    liberer('patch');
    ok(await demandee(3), 'avant le clic : relecture après l\'enregistrement');
    liberer(3);
    await traitee(3);
    e = await etat();
    ok(e.coche === true && e.val === '3' && e.relectures === 1, `avant le clic : état relu après l'enregistrement (case ${e.coche}, relecture ${e.val}, ${e.relectures} relecture(s) planifiée(s))`);

    // Relecture C partie pendant l'enregistrement (le hub ne l'a pas encore appliqué) et revenue avant sa fin.
    await depart();
    retenirPatch = true;
    await p.locator('[data-lang="fr"] #case').click();
    await demandee('patch');
    await p.evaluate(() => { window.__outils.rafraichir(); });
    await demandee(2);
    r1 = (await etat()).rendus;
    liberer(2);
    await traitee(2);
    e = await etat();
    ok(e.coche === true && e.val === '1' && e.rendus === r1, `pendant l'enregistrement : la relecture partie pendant l'écriture est ignorée (case ${e.coche}, relecture ${e.val}, ${e.rendus - r1} rendu(s))`);
    liberer('patch');
    ok(await demandee(3), 'pendant l\'enregistrement : relecture après l\'enregistrement');
    liberer(3);
    await traitee(3);
    e = await etat();
    ok(e.coche === true && e.val === '3' && e.relectures === 1, `pendant l'enregistrement : état relu après (case ${e.coche}, relecture ${e.val}, ${e.relectures} relecture(s) planifiée(s))`);

    // Écriture d'une page qui ne relit pas ensuite, pendant une relecture en vol : la page n'est pas
    // laissée sans relecture (ni avec l'état d'avant l'écriture).
    await depart();
    await p.evaluate(() => { window.__outils.rafraichir(); });
    await demandee(2);
    await p.locator('[data-lang="fr"] #sans').click();
    await p.waitForFunction(() => window.__ecrit === true);
    liberer(2);
    await traitee(2);
    const relue = await demandee(3, 3000);
    ok(relue, 'sans relecture de la page : une relecture repart après l\'écriture');
    if (relue) { liberer(3); await traitee(3); }
    e = await etat();
    ok(e.coche === true && e.val === '3' && e.relectures === 1, `sans relecture de la page : état relu après l'écriture (case ${e.coche}, relecture ${e.val}, ${e.relectures} relecture(s) planifiée(s))`);

    // Cas « occupé » inchangé : la dernière relecture arrive pendant une saisie, elle garde les données
    // sans rendre la page et planifie une relecture (plus tôt).
    coche = false; compteur = 0; libre = true;
    await p.goto(base);
    await p.waitForSelector('[data-lang="fr"] #val');
    libre = false;
    await p.focus('[data-lang="fr"] #champ');
    coche = true;
    const r0 = (await etat()).rendus;
    await p.evaluate(() => { window.__outils.rafraichir(); });
    await demandee(2);
    liberer(2);
    await traitee(2);
    const e3 = await etat();
    ok(e3.rendus === r0 && e3.coche === false && e3.val === '1', `occupé : pas de rendu pendant la saisie (case ${e3.coche}, relecture ${e3.val})`);
    ok(e3.relectures === 1, `occupé : une relecture planifiée (${e3.relectures})`);

    // Brouillon : case cochée (pas de focus dans un champ de texte), deux relectures périodiques dont les
    // données changent, puis « Enregistrer ».
    coche = false; compteur = 0; libre = true; brouillonRecu = null;
    await p.goto(base);
    await p.waitForSelector('[data-lang="fr"] #val');
    await p.locator('[data-lang="fr"] #brouillon').click();
    for (let i = 0; i < 2; i++) {
      const avant = compteur;
      await p.evaluate(() => { window.__relirePeriodique(); });
      await traitee(avant + 1);
    }
    const coch = await p.evaluate(() => document.querySelector('[data-lang="fr"] #brouillon').checked);
    ok(coch, `brouillon : la case cochée le reste après deux relectures périodiques (${coch})`);
    await p.locator('[data-lang="fr"] #enr').click();
    await p.waitForFunction(() => true);
    for (let i = 0; i < 50 && brouillonRecu === null; i++) await new Promise((x) => setTimeout(x, 50));
    ok(brouillonRecu === true, `brouillon : « Enregistrer » envoie la case cochée (${brouillonRecu})`);
    await p.waitForFunction(() => document.querySelector('[data-lang="fr"] #val').textContent !== '3');
    const apres = await etat();
    ok(apres.val !== '3', `brouillon : après l'enregistrement, la page est relue et rendue (relecture ${apres.val})`);
  } finally { await b.close(); srv.close(); }
  console.log(`essai des relectures de la coquille : ${n} vérifications, ${echecs} échecs`);
  process.exit(echecs ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
