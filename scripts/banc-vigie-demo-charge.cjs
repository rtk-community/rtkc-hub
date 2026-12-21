// SPDX-License-Identifier: AGPL-3.0-or-later
// Banc de charge du mode démonstration (protocole docs/hub-c/banc-demo-charge.md), dans Chromium, contre
// le hub C lancé par c/rtkc-hub/tools/banc_demo_charge.py (127.0.0.1 seulement). Pour chaque vue :
// poids et temps serveur des réponses de l'API, temps jusqu'à l'affichage, éléments de la page, capture.
// N'échoue pas sur un seuil (c'est une mesure) : écrit les chiffres en JSON.
// Usage : node scripts/banc-vigie-demo-charge.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE
//           --sortie FICHIER.json [--captures DOSSIER] [--dsf 1] [--vues accueil,bases-france,…]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const fs = require('fs');
const path = require('path');

function args() {
  const a = { dsf: '1' };
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.sortie || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/banc-vigie-demo-charge.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --sortie FICHIER.json [--captures DOSSIER] [--dsf 1]');
    process.exit(2);
  }
  return a;
}
const DELAI = 180000;

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: Number(a.dsf), locale: 'fr-FR' });
  await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
  const cx = await ctx.request.post(HUB + '/api/v1/auth/login', { data: { username: 'admin', password: a.mdp } });
  if (!cx.ok()) { throw new Error('connexion refusée (' + cx.status() + ')'); }
  const page = await ctx.newPage();
  page.setDefaultTimeout(DELAI);
  const erreurs = [];
  page.on('pageerror', (e) => erreurs.push(e.message));
  // Réponses de l'API depuis le début de la vue en cours.
  let reponses = [];
  page.on('response', (r) => {
    const u = new URL(r.url());
    if (!u.pathname.startsWith('/api/')) { return; }
    reponses.push(r);
  });
  const main = () => page.locator('[data-lang]:not([hidden]) main');
  async function calme() {
    try { await page.waitForLoadState('networkidle', { timeout: DELAI }); } catch (e) { /* mesuré tel quel */ }
  }
  async function mesurer(nom, aller, pret) {
    reponses = [];
    const t0 = Date.now();
    let delai = false;
    try {
      await aller();
      await calme();
      if (pret) { await pret(); }
      await page.evaluate(() => new Promise((ok) => requestAnimationFrame(() => requestAnimationFrame(ok))));
    } catch (e) { delai = String(e.message || e).split('\n')[0]; }
    const ms = Date.now() - t0;
    const api = [];
    for (const r of reponses) {
      let n = null;
      try { n = (await r.body()).length; } catch (e) { n = null; }
      if (n === null) {
        // Grosse réponse dont Chromium n'a pas gardé le corps : taille annoncée par le hub, sinon
        // taille relevée par Playwright (en-têtes compris, à peine plus grande).
        try { const h = await r.allHeaders(); if (h['content-length']) { n = Number(h['content-length']); } } catch (e) { n = null; }
        if (n === null) { try { const z = await r.request().sizes(); n = z.responseBodySize || null; } catch (e) { n = null; } }
      }
      const tm = r.request().timing();
      api.push({ url: new URL(r.url()).pathname + new URL(r.url()).search, octets: n, serveur_ms: tm && tm.responseStart >= 0 ? Math.round(tm.responseStart - Math.max(tm.requestStart, 0)) : null, statut: r.status() });
    }
    const el = await page.evaluate(() => {
      const m = document.querySelector('[data-lang]:not([hidden]) main');
      const svgs = m ? Array.from(m.querySelectorAll('svg')) : [];
      const plus = svgs.reduce((x, s) => Math.max(x, s.querySelectorAll('*').length), 0);
      return {
        dom: document.querySelectorAll('*').length,
        svg: m ? m.querySelectorAll('svg *').length : 0,
        svg_carte_max: plus,
        lignes: m ? m.querySelectorAll('tbody tr').length : 0,
        reperes: m ? m.querySelectorAll('svg .mk').length : 0,
        reperes_vus: m ? Array.from(m.querySelectorAll('svg .mk')).filter((x) => x.style.visibility !== 'hidden').length : 0,
        pastilles: m ? m.querySelectorAll('svg g.amas').length : 0,
        tas_mo: performance.memory ? Math.round(performance.memory.usedJSHeapSize / 1e5) / 10 : null,
        texte: m ? m.innerText.slice(0, 600) : '',
      };
    }).catch((e) => ({ erreur: String(e.message || e) }));
    if (a.captures) {
      fs.mkdirSync(a.captures, { recursive: true });
      try { await page.screenshot({ path: path.join(a.captures, nom + '.png'), fullPage: true, timeout: DELAI }); } catch (e) { el.capture = String(e.message || e).split('\n')[0]; }
    }
    const somme = api.reduce((s, x) => s + (x.octets || 0), 0);
    const r = { vue: nom, affichage_ms: ms, delai, api_octets: somme, api_max: api.reduce((s, x) => Math.max(s, x.octets || 0), 0),
      serveur_max_ms: api.reduce((s, x) => Math.max(s, x.serveur_ms || 0), 0), api, elements: el };
    console.log(nom + ' : ' + ms + ' ms, API ' + somme + ' o, DOM ' + el.dom + ', SVG ' + el.svg + ', lignes ' + el.lignes + (delai ? ' — ' + delai : ''));
    return r;
  }
  const lien = (texte) => main().locator('nav a', { hasText: texte }).first();
  const puce = (texte) => main().locator('[role="group"] a', { hasText: texte }).first();
  const courant = (texte) => page.waitForFunction((t) => {
    const s = document.querySelector('[data-lang]:not([hidden]) main nav [aria-current="page"]');
    return s && s.textContent.trim() === t;
  }, texte, { timeout: DELAI });
  const vues = a.vues ? a.vues.split(',') : null;
  const veut = (n) => !vues || vues.includes(n);
  const res = [];
  const go = (f) => () => page.goto(HUB + '/vigie/' + f, { waitUntil: 'load', timeout: DELAI });
  if (veut('accueil')) { res.push(await mesurer('accueil', go('accueil.html'), () => main().locator('h1').first().waitFor())); }
  if (veut('bases-france')) {
    res.push(await mesurer('bases-france', go('bases.html'), () => main().locator('svg[data-zoom]').first().waitFor()));
    res.push(await mesurer('bases-monde', () => lien('Monde').click(), () => courant('Monde')));
    res.push(await mesurer('bases-europe', () => puce('Europe').click(), () => courant('Europe')));
    let region = null;
    res.push(await mesurer('bases-region', async () => {
      await puce('France').click();
      await courant('France');
      const g = main().locator('[role="group"]').first();
      region = (await g.locator('a').first().innerText()).replace(/[\d\s\u202f\u00a0]+$/, '').trim();
      await g.locator('a').first().click();
    }, () => courant(region)));
  }
  if (veut('fiche')) { res.push(await mesurer('fiche-base', go('base.html#DEMO03'), () => main().locator('h1').first().waitFor())); }
  if (veut('rovers')) { res.push(await mesurer('rovers-connectes', go('rovers.html'), () => main().locator('.tbl tbody tr').first().waitFor())); }
  if (veut('carte')) {
    res.push(await mesurer('rovers-carte', go('rovers-carte.html'), () => main().locator('svg').first().waitFor()));
    res.push(await mesurer('rovers-carte-europe', () => lien('Europe').click(), () => courant('Europe')));
  }
  if (veut('sessions')) { res.push(await mesurer('sessions', go('sessions.html'), () => main().locator('h1').first().waitFor())); }
  if (veut('statistiques')) { res.push(await mesurer('statistiques', go('statistiques.html'), () => main().locator('h1').first().waitFor())); }
  fs.writeFileSync(a.sortie, JSON.stringify({ vues: res, erreurs }, null, 1));
  if (erreurs.length) { console.log('erreurs de script : ' + erreurs.join(' | ')); }
  await nav.close();
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
