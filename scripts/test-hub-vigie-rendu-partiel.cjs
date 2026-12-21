// SPDX-License-Identifier: AGPL-3.0-or-later
// Rendu partiel de Vigie (docs/hub-c/rendu-partiel.md), dans Chromium, contre le vrai hub C en mode
// démonstration lancé par c/rtkc-hub/tools/essai_vigie_ui.py (groupe « rendu_partiel » ; 127.0.0.1
// seulement). Les réponses de l'API sont figées après leur première lecture (puis changées à la main par
// l'essai), et les relectures sont lancées par Vigie.relire() au lieu d'attendre la minuterie. Vérifie :
//   - une relecture sans changement ne touche aucun nœud du contenu ;
//   - une relecture dont les données changent sans changer l'affichage ne touche aucun nœud ;
//   - un changement ne remplace que son bloc : le reste garde ses nœuds (mêmes objets) ;
//   - défilement, focus, texte tapé et volets ouverts gardés après une relecture et un rendu demandé ;
//   - un bouton gardé d'un rendu à l'autre n'agit qu'une fois (pas d'écouteur en double) ;
//   - Carte des bases : zoom et carte gardés après relecture ;
//   - Statistiques : le contenu d'un volet « Voir les données » n'est écrit qu'à son ouverture ; le
//     tableau du trafic heure par heure va par pages de 100 lignes.
// Aucune erreur de script, aucune violation de la politique de sécurité.
// Usage : node scripts/test-hub-vigie-rendu-partiel.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-rendu-partiel.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}
function ok(cond, quoi, detail) {
  assert(cond, quoi + (detail !== undefined ? ' : ' + detail : ''));
  console.log('ok    ' + quoi);
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, locale: 'fr-FR' });
  const cx = await ctx.request.post(HUB + '/api/v1/auth/login', { data: { username: 'admin', password: a.mdp } });
  ok(cx.ok(), 'connexion de l\'administrateur (' + cx.status() + ')');
  // Réponses figées : la première lecture de chaque adresse est gardée et rejouée ; `changer` la modifie.
  const figees = new Map();
  const changer = new Map();
  await ctx.route('**/*', async (r) => {
    const u = new URL(r.request().url());
    if (u.hostname !== '127.0.0.1') { return r.abort(); }
    if (!u.pathname.startsWith('/api/') || r.request().method() !== 'GET') { return r.continue(); }
    const cle = u.pathname + u.search;
    if (!figees.has(cle)) {
      const rep = await r.fetch();
      figees.set(cle, { status: rep.status(), headers: rep.headers(), body: await rep.text() });
    }
    const f = figees.get(cle);
    let body = f.body;
    for (const [motif, fn] of changer) { if (cle.startsWith(motif)) { body = JSON.stringify(fn(JSON.parse(body))); } }
    return r.fulfill({ status: f.status, headers: f.headers, body });
  });
  async function ouvrir(page) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(page + ' : ' + m.text()); });
    p.on('pageerror', (e) => violations.push(page + ' : erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
    await p.locator('[data-lang]:not([hidden]) main h1').first().waitFor();
    // Tous les éléments du contenu reçoivent une marque ; les changements du contenu sont comptés.
    await p.evaluate(() => {
      const m = document.querySelector('[data-lang]:not([hidden]) main');
      window.__essai = { m, mut: [] };
      m.querySelectorAll('*').forEach((e) => { e.__marque = true; });
      new MutationObserver((l) => { l.forEach((x) => window.__essai.mut.push(x)); })
        .observe(m, { childList: true, subtree: true, attributes: true, characterData: true });
    });
    return p;
  }
  // Relecture périodique lancée tout de suite ; attend qu'elle ait rendu ou sauté le rendu.
  async function relire(p, demandee) {
    await p.evaluate((dem) => {
      const r = Vigie.rendus, avant = r.faits + r.sautes + r.reportes;
      window.__essai.mut = [];
      return new Promise((ok) => {
        (dem ? Vigie.rafraichir() : Vigie.relire());
        const t = setInterval(() => { if (r.faits + r.sautes + r.reportes > avant) { clearInterval(t); setTimeout(ok, 50); } }, 20);
      });
    }, !!demandee);
  }
  const etat = (p) => p.evaluate(() => ({ faits: Vigie.rendus.faits, sautes: Vigie.rendus.sautes, mut: window.__essai.mut.length,
    main: document.querySelector('[data-lang]:not([hidden]) main') === window.__essai.m }));

  // ---- Sessions (relue toutes les 10 s).
  let p = await ouvrir('sessions.html');
  let e0 = await etat(p);
  await relire(p);
  let e1 = await etat(p);
  ok(e1.sautes === e0.sautes + 1 && e1.faits === e0.faits && e1.mut === 0, 'Sessions : une relecture sans changement ne touche aucun nœud', JSON.stringify(e1));
  // Données changées sans effet sur l'affichage (champ que la page ne montre pas).
  changer.set('/api/v1/sessions?active=true', (j) => j.map((s) => Object.assign({}, s, { essai_invisible: 1 })));
  await relire(p);
  e1 = await etat(p);
  ok(e1.mut === 0 && e1.main, 'Sessions : des données changées sans effet sur l\'affichage ne touchent aucun nœud', JSON.stringify(e1));
  // Une session change de durée : seule sa ligne change, le reste (en-tête, puces, autres lignes) garde ses nœuds.
  changer.set('/api/v1/sessions?active=true', (j) => j.map((s, i) => (i === 0 ? Object.assign({}, s, { duration_s: (Number(s.duration_s) || 0) + 7200 }) : s)));
  await relire(p);
  const apres = await p.evaluate(() => {
    const m = document.querySelector('[data-lang]:not([hidden]) main'), lignes = Array.from(m.querySelectorAll('tbody tr'));
    const garde = (x) => x.__marque === true && Array.from(x.querySelectorAll('*')).every((e) => e.__marque === true);
    const t = window.__essai.mut.map((r) => r.target.closest ? r.target.closest('tr') : r.target.parentNode.closest('tr'));
    const tr = t[0];
    return { n: window.__essai.mut.length, une: !!tr && t.every((x) => x === tr), autres: lignes.filter((l) => l !== tr).every(garde), lignes: lignes.length,
      tete: garde(m.querySelector('.ph')), main: m === window.__essai.m, ref: Vigie.rendus.remplaces };
  });
  ok(apres.n > 0 && apres.une && apres.autres && apres.tete && apres.main && apres.lignes > 1, 'Sessions : un changement ne touche que sa ligne, les autres gardent leurs nœuds', JSON.stringify(apres));
  ok(apres.ref <= 2, 'Sessions : au plus deux nœuds remplacés (texte de la durée)', String(apres.ref));
  // Bouton gardé d'un rendu à l'autre : un clic sur la puce « Rovers » agit une seule fois (filtre appliqué).
  const nb = await p.evaluate(() => Vigie.rendus.faits);
  await p.locator('[data-lang]:not([hidden]) main a', { hasText: 'Rovers' }).first().click();
  await p.waitForTimeout(150);
  const nb2 = await p.evaluate(() => Vigie.rendus.faits);
  ok(nb2 === nb + 1, 'Sessions : un clic sur une puce gardée ne rend qu\'une fois (pas d\'écouteur en double)', nb + ' → ' + nb2);
  await p.close();

  // ---- Statistiques : volets, défilement, focus, saisie.
  changer.clear();
  p = await ouvrir('statistiques.html');
  const v0 = await p.evaluate(() => {
    const m = document.querySelector('[data-lang]:not([hidden]) main'), d = m.querySelector('#st-trafic details[data-volet]');
    return { volet: !!d, corps: d ? d.querySelector('[data-volet-corps]').childNodes.length : -1, lignes: m.querySelectorAll('tbody tr').length };
  });
  ok(v0.volet && v0.corps === 0, 'Statistiques : le tableau du trafic n\'est pas écrit tant que son volet est fermé', JSON.stringify(v0));
  await p.locator('#st-trafic details summary').first().click();
  await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main #st-trafic details[data-volet] tbody tr').length > 0, null, { timeout: 5000 }).catch(() => {});
  const v1 = await p.evaluate(() => {
    const d = document.querySelector('[data-lang]:not([hidden]) main #st-trafic details[data-volet]');
    return { ouvert: d.open, lignes: d.querySelectorAll('tbody tr').length, pages: d.querySelectorAll('[data-st-trafic]').length };
  });
  ok(v1.ouvert && v1.lignes === 100 && v1.pages === 2, 'Statistiques : à l\'ouverture du volet, 100 lignes et les boutons de pages', JSON.stringify(v1));
  await p.locator('#st-trafic [data-st-trafic]:not([disabled])').first().click();
  const v2 = await p.evaluate(() => {
    const d = document.querySelector('[data-lang]:not([hidden]) main #st-trafic details[data-volet]');
    return { ouvert: d.open, lignes: d.querySelectorAll('tbody tr').length, texte: d.innerText.match(/Lignes [^\n]*/) ? d.innerText.match(/Lignes [^\n]*/)[0] : '' };
  });
  ok(v2.ouvert && v2.lignes === 100 && /^Lignes 101 à 200 sur/.test(v2.texte.replace(/[\u202f\u00a0]/g, ' ')), 'Statistiques : « Plus anciennes » montre les lignes 101 à 200, volet ouvert', JSON.stringify(v2));
  // Texte tapé dans la durée gardée, focus sur « Exporter en CSV », page défilée.
  const champ = p.locator('#st-garde');
  ok(await champ.count() === 1, 'Statistiques : champ de la durée gardée (administrateur)');
  await champ.fill('45');
  await p.evaluate(() => {
    const m = document.querySelector('[data-lang]:not([hidden]) main');
    m.querySelector('.ph button').focus({ preventScroll: true });
    window.scrollTo(0, 400);
    m.querySelectorAll('*').forEach((e) => { e.__marque = true; });
  });
  // Les chiffres changent (disponibilité) : relecture demandée (un rendu périodique attendrait la fin de la saisie).
  changer.set('/api/v1/stats/availability', (j) => Object.assign({}, j, { pct: typeof j.pct === 'number' ? (j.pct > 50 ? j.pct - 10 : j.pct + 10) : 87.5, enabled: true }));
  const y0 = await p.evaluate(() => window.scrollY);
  await relire(p, true);
  const s1 = await p.evaluate(() => {
    const m = document.querySelector('[data-lang]:not([hidden]) main'), d = m.querySelector('#st-trafic details[data-volet]');
    const garde = (x) => x && x.__marque === true && Array.from(x.querySelectorAll('*')).every((e) => e.__marque === true);
    return { y: window.scrollY, focus: document.activeElement === m.querySelector('.ph button'), champ: m.querySelector('#st-garde').value,
      volet: d.open && d.querySelectorAll('tbody tr').length === 100, trafic: garde(m.querySelector('#st-trafic')), n: window.__essai.mut.length };
  });
  ok(s1.n > 0, 'Statistiques : la relecture demandée a changé les chiffres', JSON.stringify(s1));
  ok(s1.y === y0 && y0 > 0, 'Statistiques : défilement gardé', s1.y + ' / ' + y0);
  ok(s1.focus, 'Statistiques : focus gardé sur « Exporter en CSV »');
  ok(s1.champ === '45', 'Statistiques : texte tapé gardé', s1.champ);
  ok(s1.volet, 'Statistiques : volet du trafic gardé ouvert, à la même page');
  ok(s1.trafic, 'Statistiques : le bloc du trafic (inchangé) garde tous ses nœuds');
  // Relecture périodique pendant la saisie non enregistrée : rien n'est réécrit.
  changer.set('/api/v1/stats/availability', (j) => Object.assign({}, j, { pct: 12.5, enabled: true }));
  await relire(p);
  const s2 = await p.evaluate(() => ({ champ: document.querySelector('[data-lang]:not([hidden]) main #st-garde').value }));
  ok(s2.champ === '45', 'Statistiques : saisie gardée pendant une relecture périodique', s2.champ);
  await p.close();

  // ---- Carte des bases : zoom gardé d'un rendu à l'autre, carte gardée (même objet) sans changement.
  changer.clear();
  p = await ouvrir('bases.html');
  const z0 = await p.evaluate(() => {
    const svg = document.querySelector('[data-lang]:not([hidden]) main svg[data-zoom]');
    if (!svg) { return null; }
    window.__carte = svg;
    Vigie.zoomer(svg, 3);
    return svg.getAttribute('viewBox');
  });
  ok(z0 !== null, 'Carte des bases : carte zoomable');
  await relire(p);
  await relire(p, true);
  const z1 = await p.evaluate(() => {
    const svg = document.querySelector('[data-lang]:not([hidden]) main svg[data-zoom]');
    return { meme: svg === window.__carte, vb: svg.getAttribute('viewBox'), n: window.__essai.mut.filter((r) => r.type === 'childList').length };
  });
  ok(z1.meme && z1.vb === z0, 'Carte des bases : zoom et carte gardés après une relecture et un rendu demandé', JSON.stringify({ z0, z1 }));
  await p.close();

  ok(violations.length === 0, 'aucune erreur de script ni violation de la politique de sécurité', violations.join(' | '));
  await nav.close();
  console.log('rendu partiel : OK');
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
