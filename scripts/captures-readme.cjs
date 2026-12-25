// SPDX-License-Identifier: AGPL-3.0-or-later
// Captures du README, dans Chromium, contre un hub en mode démonstration sur 127.0.0.1. Lancé par
// c/rtkc-hub/tools/captures_readme.py (make captures-readme), qui allège ensuite les images.
// Chaque capture part du haut de la page et s'arrête sous le panneau `jusqua` (son titre), ou sous la
// dernière ligne de tableau entière au-dessus de `haut`. Tout ce qui
// rendrait l'image fausse arrête l'outil : panneau introuvable, bandeau « Mode démonstration » absent,
// fond de carte ou mention des auteurs de la carte absents, erreur de script.
// Usage : node scripts/captures-readme.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --sortie DOSSIER
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const path = require('path');

// Thème sombre (celui d'origine de Vigie), sauf la version claire de l'Accueil.
const PAGES = [
  { nom: 'accueil-sombre', page: 'accueil.html', jusqua: 'Carte du réseau', carte: true },
  { nom: 'accueil-clair', page: 'accueil.html', jusqua: 'Carte du réseau', carte: true, theme: 'light' },
  { nom: 'accueil-telephone', page: 'accueil.html', telephone: true },
  { nom: 'bases', page: 'bases.html', jusqua: 'Carte · France', carte: true },
  { nom: 'rovers', page: 'rovers.html', haut: 1500 },
  { nom: 'rovers-carte', page: 'rovers-carte.html', jusqua: 'Rovers · France et ses côtes', carte: true },
  { nom: 'statistiques', page: 'statistiques.html', clic: '24 heures', jusqua: 'Trafic' },
  { nom: 'sessions', page: 'sessions.html', haut: 1200 },
];
const TELEPHONE = { width: 390, height: 844 };

const a = {};
for (let i = 2; i + 1 < process.argv.length; i += 2) a[process.argv[i].replace(/^--/, '')] = process.argv[i + 1];
if (!a.hub || !a.mdp || !a.sortie || new URL(a.hub).hostname !== '127.0.0.1') {
  console.error('usage : node scripts/captures-readme.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --sortie DOSSIER');
  process.exit(2);
}

async function capturer(nav, c) {
  const taille = c.telephone ? TELEPHONE : { width: 1440, height: 1100 };
  const ctx = await nav.newContext({ viewport: taille, deviceScaleFactor: 2, isMobile: !!c.telephone, hasTouch: !!c.telephone,
    locale: 'fr-FR', timezoneId: 'Europe/Paris', reducedMotion: 'reduce' });
  await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
  await ctx.addInitScript((t) => { localStorage.setItem('rtkc.lang', 'fr'); localStorage.setItem('rtkc.theme', t); }, c.theme || 'dark');
  const r = await ctx.request.post(a.hub + '/api/v1/auth/login', { data: { username: 'admin', password: a.mdp } });
  if (!r.ok()) throw new Error('connexion refusée (' + r.status() + ')');
  const p = await ctx.newPage(), erreurs = [];
  p.on('pageerror', (e) => erreurs.push(e.message));
  await p.goto(a.hub + '/vigie/' + c.page, { waitUntil: 'networkidle' });
  const visible = p.locator('[data-lang]:not([hidden])');
  await visible.getByText('Mode démonstration', { exact: false }).first().waitFor();
  if (c.clic) {
    await visible.getByRole('button', { name: c.clic }).or(visible.getByRole('link', { name: c.clic })).first().click();
    await p.waitForLoadState('networkidle');
  }
  if (c.carte) {
    await visible.locator('.maplibregl-canvas, canvas').first().waitFor();
    await visible.getByText('contributeurs OpenStreetMap').first().waitFor();
    await p.waitForLoadState('networkidle');
  }
  await p.waitForTimeout(2500);  // dernier dessin de la carte et des courbes
  let haut = c.haut || taille.height;
  if (c.jusqua) {
    const b = await visible.locator('section.p').filter({ has: p.locator('h2, h3').filter({ hasText: c.jusqua }) }).first().boundingBox();
    if (!b) throw new Error('panneau introuvable : ' + c.jusqua);
    haut = Math.ceil(b.y + b.height + 10);
  }
  if (c.haut) {
    haut = await visible.locator('tbody tr').evaluateAll((l, h) => Math.max(...l.map((x) => Math.floor(x.getBoundingClientRect().bottom)).filter((y) => y <= h)), c.haut);
    if (!(haut > 0)) throw new Error('aucune ligne de tableau');
  }
  await p.screenshot({ path: path.join(a.sortie, 'hub-' + c.nom + '.png'), fullPage: true, clip: { x: 0, y: 0, width: taille.width, height: haut } });
  await ctx.close();
  if (erreurs.length) throw new Error('erreur de script : ' + erreurs.join(' | '));
}

(async () => {
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  try {
    for (const c of PAGES) {
      try { await capturer(nav, c); } catch (e) { throw new Error(c.nom + ' : ' + e.message); }
      console.log('ok    ' + c.nom);
    }
  } finally { await nav.close(); }
})().catch((e) => { console.error(e.message); process.exit(1); });
