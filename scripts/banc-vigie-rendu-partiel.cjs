// SPDX-License-Identifier: AGPL-3.0-or-later
// Banc du rendu partiel de Vigie (protocole docs/hub-c/rendu-partiel.md), dans Chromium, contre le hub C
// lancé par c/rtkc-hub/tools/banc_rendu_partiel.py (127.0.0.1 seulement). Pour chaque page :
// premier affichage utile et temps total à l'ouverture, puis 3 minutes ouverte (tous les onglets en même
// temps) : redessins complets, nœuds remplacés, sauts de défilement, focus, saisie, volets.
// N'échoue pas sur un seuil (c'est une mesure) : écrit les chiffres en JSON.
// Usage : node scripts/banc-vigie-rendu-partiel.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE
//           --sortie FICHIER.json [--duree 180] [--pages accueil.html,…]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const fs = require('fs');

const PAGES = [['accueil', 'accueil.html'], ['bases', 'bases.html'], ['fiche-base', 'base.html#DEMO03'], ['rovers', 'rovers.html'],
  ['carte', 'rovers-carte.html'], ['sessions', 'sessions.html'], ['statistiques', 'statistiques.html'], ['caster', 'caster.html'],
  ['flux', 'flux.html'], ['vbs', 'vbs.html'], ['systeme', 'serveur.html']];

function args() {
  const a = { duree: '180' };
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.sortie || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/banc-vigie-rendu-partiel.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --sortie FICHIER.json [--duree 180]');
    process.exit(2);
  }
  return a;
}
const DELAI = 120000;

// Posé dans chaque page avant ses scripts : compte les nœuds retirés et les redessins complets du contenu.
function observateur() {
  const c = { remplaces: 0, complets: 0, actif: false };
  window.__banc = c;
  const taille = (n) => (n.nodeType === 1 ? 1 + n.getElementsByTagName('*').length : 0);
  let main = null, enfants = null;
  const obs = new MutationObserver((recs) => {
    if (!c.actif) { return; }
    recs.forEach((r) => {
      if (r.target.closest && r.target.closest('.clock, [data-lu]')) { return; }
      r.removedNodes.forEach((n) => { c.remplaces += taille(n); });
    });
    const m = document.querySelector('[data-lang]:not([hidden]) main');
    if (!m) { return; }
    const e = Array.from(m.children);
    if (main && m !== main) { c.complets++; } else if (enfants && enfants.length && e.length && enfants.every((x) => !x.isConnected)) { c.complets++; }
    main = m; enfants = e;
  });
  c.demarrer = () => {
    main = document.querySelector('[data-lang]:not([hidden]) main');
    enfants = main ? Array.from(main.children) : null;
    c.remplaces = 0; c.complets = 0; c.actif = true;
  };
  const go = () => obs.observe(document.documentElement, { childList: true, subtree: true });
  if (document.documentElement) { go(); } else { document.addEventListener('DOMContentLoaded', go); }
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const duree = Number(a.duree) * 1000;
  const choix = a.pages ? a.pages.split(',') : null;
  const pages = PAGES.filter((p) => !choix || choix.includes(p[0]) || choix.includes(p[1]));
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const erreurs = [];
  const contexte = async () => {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, locale: 'fr-FR' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    const cx = await ctx.request.post(HUB + '/api/v1/auth/login', { data: { username: 'admin', password: a.mdp } });
    if (!cx.ok()) { throw new Error('connexion refusée (' + cx.status() + ')'); }
    await ctx.addInitScript(observateur);
    const page = await ctx.newPage();
    page.setDefaultTimeout(DELAI);
    page.on('pageerror', (e) => erreurs.push(e.message));
    return { ctx, page };
  };
  const main = (page) => page.locator('[data-lang]:not([hidden]) main');
  // 1. Ouverture, une page après l'autre (rien d'autre ouvert) ; chaque page est gardée ouverte ensuite.
  const res = [];
  const ouvertes = [];
  for (const [nom, f] of pages) {
    const { ctx, page } = await contexte();
    const t0 = Date.now();
    let premier = null, total = null, delai = false;
    try {
      await page.goto(HUB + '/vigie/' + f, { waitUntil: 'commit', timeout: DELAI });
      await main(page).locator('h1').first().waitFor({ timeout: DELAI });
      premier = Date.now() - t0;
      try { await page.waitForLoadState('networkidle', { timeout: DELAI }); } catch (e) { /* mesuré tel quel */ }
      await page.evaluate(() => new Promise((ok) => requestAnimationFrame(() => requestAnimationFrame(ok))));
      total = Date.now() - t0;
    } catch (e) { delai = String(e.message || e).split('\n')[0]; }
    console.log(nom + ' : premier affichage ' + premier + ' ms, total ' + total + ' ms' + (delai ? ' — ' + delai : ''));
    res.push({ page: nom, premier_ms: premier, total_ms: total, delai });
    ouvertes.push({ ctx, page, r: res[res.length - 1] });
  }
  // 2. Trois minutes ouvertes, toutes en même temps.
  for (const o of ouvertes) {
    await o.page.bringToFront();
    o.r.depart = await o.page.evaluate(() => {
      const m = document.querySelector('[data-lang]:not([hidden]) main');
      const haut = Math.min(300, Math.max(0, document.documentElement.scrollHeight - innerHeight));
      window.scrollTo(0, haut);
      const volets = m ? Array.from(m.querySelectorAll('details:not([open])')).slice(0, 3) : [];
      volets.forEach((d) => { d.open = true; });
      window.__banc.volets = volets;
      const f = m && m.querySelector('a[href], button:not([disabled])');
      if (f) { f.focus({ preventScroll: true }); }
      window.__banc.focus = f;
      window.__banc.sauts = 0; window.__banc.scroll = window.scrollY;
      window.__banc.minuterie = setInterval(() => {
        if (window.scrollY !== window.__banc.scroll) { window.__banc.sauts++; window.__banc.scroll = window.scrollY; }
      }, 500);
      window.__banc.demarrer();
      return { defile: window.scrollY, volets: volets.length, focus: !!f, visible: document.visibilityState };
    });
  }
  const debut = Date.now();
  await new Promise((ok) => setTimeout(ok, Math.max(0, duree - 30000)));
  // À 150 s : saisie dans le premier champ texte ou nombre, sans enregistrer.
  for (const o of ouvertes) {
    o.r.champ = await o.page.evaluate(() => {
      const m = document.querySelector('[data-lang]:not([hidden]) main');
      const c = m && Array.from(m.querySelectorAll('input[type=text], input[type=number], input:not([type]), input[type=search], textarea'))
        .find((x) => !x.disabled && !x.readOnly && x.getClientRects().length);
      if (!c) { return false; }
      window.__banc.champ = c;
      window.__banc.champId = c.id || c.name || '';
      window.__banc.avant = c.value;
      c.focus({ preventScroll: true });
      c.setSelectionRange && c.type !== 'number' && c.setSelectionRange(c.value.length, c.value.length);
      return true;
    });
    if (o.r.champ) {
      await o.page.keyboard.type('42');
      o.r.tape = await o.page.evaluate(() => {
        const b = window.__banc, m = document.querySelector('[data-lang]:not([hidden]) main');
        // Le champ peut avoir été réécrit pendant la frappe (page qui filtre en direct) : celui de la page.
        let c = b.champ.isConnected ? b.champ : (b.champId && m ? m.querySelector('#' + CSS.escape(b.champId) + ', [name="' + b.champId + '"]') : null);
        if (c) { b.champ = c; }
        const v = c ? c.value : null;
        const f = window.__banc.focus;
        if (f) { f.focus({ preventScroll: true }); } else if (document.activeElement) { document.activeElement.blur(); }
        window.__banc.scroll = window.scrollY;
        return v;
      });
    }
  }
  await new Promise((ok) => setTimeout(ok, Math.max(0, duree - (Date.now() - debut))));
  for (const o of ouvertes) {
    const fin = await o.page.evaluate((tape) => {
      const b = window.__banc;
      clearInterval(b.minuterie);
      const f = b.focus && b.focus.isConnected ? b.focus : null;
      let c = b.champ && b.champ.isConnected ? b.champ : null;
      if (!c && b.champId) { const m = document.querySelector('[data-lang]:not([hidden]) main'); c = m && m.querySelector('#' + CSS.escape(b.champId) + ', [name="' + b.champId + '"]'); }
      let ouverts = 0;
      (b.volets || []).forEach((d) => { if (d.isConnected && d.open) { ouverts++; } });
      return { complets: b.complets, remplaces: b.remplaces, sauts: b.sauts, focus_perdu: f ? (document.activeElement === f ? 0 : 1) : 1,
        saisie_perdue: tape === undefined ? null : (c && c.value === tape && tape !== b.avant ? 0 : 1), volets_ouverts_fin: ouverts,
        rendus: window.Vigie && Vigie.rendus ? Object.assign({}, Vigie.rendus) : null };
    }, o.r.tape);
    if (!o.r.depart.focus) { fin.focus_perdu = null; }
    fin.volets_refermes = o.r.depart.volets - fin.volets_ouverts_fin;
    Object.assign(o.r, fin);
    console.log(o.r.page + ' : ' + JSON.stringify(fin));
    await o.ctx.close();
  }
  fs.writeFileSync(a.sortie, JSON.stringify({ pages: res, erreurs }, null, 1));
  if (erreurs.length) { console.log('erreurs de script : ' + erreurs.join(' | ')); }
  await nav.close();
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
