#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
// Licence et code source de la version servie (AGPL-3.0, article 13) dans l'interface Vigie, sans hub :
//   1. connexion et invitation : la licence et le lien /source sont dans le fichier même, en français et en
//      anglais, donc visibles sans compte et sans JavaScript ; lisibles à 360 px, rien ne dépasse ;
//   2. page avec session : une seule ligne, après <main>, dans la langue affichée, et toujours une seule quand un
//      bandeau disparaît (un panneau posé par la page reste ouvert) puis reparaît ;
//   3. le lien n'ajoute aucune lecture : /source n'est demandé que si l'on clique.
// Usage : node scripts/test-vigie-licence.cjs <dossier vigie> <dossier de pages.js>
'use strict';
const path = require('path');
const http = require('http');
const fs = require('fs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const dossiers = [process.argv[2] || 'c/rtkc-hub/vigie', process.argv[3]].filter(Boolean).map((d) => path.resolve(d));
const TEXTE = { fr: 'Logiciel libre, licence AGPL-3.0 · Code source', en: 'Free software, AGPL-3.0 licence · Source code' };
const PAGE = `<!doctype html><html lang="fr"><head><meta charset="utf-8"><link rel="stylesheet" href="hub.css">
<script src="affichage.js" defer></script><script src="gabarits.js" defer></script><script src="pages.js" defer></script>
<script src="coquille.js" defer></script><script src="essai.js" defer></script></head>
<body><div data-lang="fr"><div class="app"></div></div><div data-lang="en" hidden><div class="app" lang="en"></div></div></body></html>`;
const ESSAI = `Vigie.page({ onglet: "accueil.html", titre: { fr: "Essai", en: "Test" }, intervalle: 3600000,
  charger: function (api) { return api("/api/v1/essai"); }, contenu: function (lg, d) { return '<section class="p"><span id="val">' + d.n + "</span></section>"; },
  brancher: function (main, d, outils) { window.__outils = outils; } });`;
let lectures = 0, demo = false, sources = 0;
const srv = http.createServer((q, r) => {
  const u = q.url.split('?')[0], envoyer = (type, corps) => { r.writeHead(200, { 'content-type': type }); r.end(corps); };
  const api = { '/api/v1/me': { id: 1, username: 'essai', role: 'operator', auth: 'session' }, '/api/v1/branding/name': { name: 'Hub' },
    '/api/v1/branding': { tagline: '' }, '/api/v1/overview': { bases: {}, alerts_open: {}, alerts_unacked: {} }, '/api/v1/demo/settings': { active: demo } };
  if (u === '/source') { sources++; return envoyer('text/html', '<!doctype html><title>code</title>'); }
  if (u === '/api/v1/essai') return envoyer('application/json', JSON.stringify({ n: ++lectures }));
  if (api[u]) return envoyer('application/json', JSON.stringify(api[u]));
  if (u === '/vigie/essai.html') return envoyer('text/html', PAGE);
  if (u === '/vigie/essai.js') return envoyer('text/javascript', ESSAI);
  for (const d of dossiers) {
    const f = path.join(d, path.basename(u));
    if (u.startsWith('/vigie/') && fs.existsSync(f)) {
      return envoyer(f.endsWith('.css') ? 'text/css' : f.endsWith('.html') ? 'text/html' : 'text/javascript', fs.readFileSync(f));
    }
  }
  r.writeHead(404); r.end();
});

(async () => {
  await new Promise((ok) => srv.listen(0, '127.0.0.1', ok));
  const base = `http://127.0.0.1:${srv.address().port}/vigie/`;
  const b = await chromium.launch(OPTIONS_NAVIGATEUR);
  let echecs = 0;
  const ok = (c, t, vu) => { if (!c) echecs++; console.log(`${c ? 'ok   ' : 'ÉCHEC'} ${t}${c ? '' : ' : ' + JSON.stringify(vu)}`); };
  // Langue choisie dans « Affichage », gardée par le navigateur.
  const contexte = async (lg, o) => { const c = await b.newContext(o); await c.addInitScript((l) => localStorage.setItem('rtkc.lang', l), lg); return c; };
  // Ligne(s) de licence affichées : texte, lien, place après <main>, bord droit dans la fenêtre.
  const lignes = (p) => p.evaluate(() => Array.from(document.querySelectorAll('footer')).filter((f) => f.checkVisibility()).map((f) => {
    const a = f.querySelector('a'), r = f.getBoundingClientRect();
    return { texte: f.innerText.replace(/\s+/g, ' ').trim(), lien: a && a.getAttribute('href'), apres: !!f.previousElementSibling && f.previousElementSibling.nodeName === 'MAIN',
      dedans: r.left >= 0 && r.right <= innerWidth && document.documentElement.scrollWidth <= innerWidth, taille: parseFloat(getComputedStyle(f).fontSize) };
  }));
  const juste = (l, lg) => l.length === 1 && l[0].texte === TEXTE[lg] && l[0].lien === '/source' && l[0].apres && l[0].dedans && l[0].taille >= 12;
  try {
    for (const f of ['connexion.html', 'invitation.html']) {
      const sans = await b.newPage({ javaScriptEnabled: false, viewport: { width: 360, height: 740 } });
      await sans.goto(base + f);
      ok(await sans.getByText('licence AGPL-3.0').first().isVisible() && await sans.locator('a[href="/source"]').first().isVisible(), `${f} : licence et lien visibles sans JavaScript`);
      await sans.close();
      for (const lg of ['fr', 'en']) {
        const c = await contexte(lg, { viewport: { width: 360, height: 740 } }), p = await c.newPage();
        await p.goto(base + f);
        await p.waitForSelector(`[data-lang="${lg}"]:not([hidden]) .login h1`);
        const l = await lignes(p);
        ok(juste(l, lg), `${f} (${lg}, 360 px) : licence et code source, sans compte`, l);
        await c.close();
      }
    }
    for (const lg of ['fr', 'en']) {
      const c = await contexte(lg), p = await c.newPage();
      demo = true;
      await p.goto(base + 'essai.html');
      await p.waitForSelector(`[data-lang="${lg}"]:not([hidden]) #val`);
      let l = await lignes(p);
      ok(juste(l, lg), `page avec session (${lg}) : une ligne après le contenu`, l);
      // Un panneau posé par la page après le contenu, puis le bandeau de démonstration qui s'en va et revient.
      await p.evaluate(() => { const d = document.createElement('aside'); d.id = 'panneau'; d.textContent = 'panneau'; document.querySelector('[data-lang]:not([hidden]) > .app').appendChild(d); });
      for (const [voulu, quoi] of [[false, 'bandeau retiré, panneau gardé'], [true, 'bandeau revenu']]) {
        demo = voulu;
        const n = String(lectures + 1);
        await p.evaluate(() => window.__outils.rafraichir());
        await p.waitForFunction((x) => { const v = document.querySelector('[data-lang]:not([hidden]) #val'); return v && v.textContent === x; }, n);
        l = await lignes(p);
        const vu = await p.evaluate(() => [document.querySelectorAll('#panneau').length, !!document.querySelector('[data-demo-bandeau]')]);
        ok(juste(l, lg) && (voulu || vu[0] === 1) && vu[1] === voulu, `page avec session (${lg}) : ${quoi}, une seule ligne`, [l, vu]);
      }
      ok(sources === 0, `page avec session (${lg}) : aucune lecture de /source sans clic`, sources);
      const [ouverte] = await Promise.all([c.waitForEvent('page'), p.locator('footer a[href="/source"]:visible').click()]);
      await ouverte.waitForLoadState();
      ok(new URL(ouverte.url()).pathname === '/source' && sources === 1 && await p.locator('#val:visible').count() === 1, `page avec session (${lg}) : le lien s'ouvre à côté, la page reste`, ouverte.url());
      sources = 0;
      await c.close();
    }
  } catch (e) { echecs++; console.log('ÉCHEC ' + (e.stack || e)); } finally { await b.close(); srv.close(); }
  console.log(`licence et code source : ${echecs ? echecs + ' échec(s)' : 'OK'}`);
  process.exitCode = echecs ? 1 : 0;
})();
