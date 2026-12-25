// SPDX-License-Identifier: AGPL-3.0-or-later
// Banc de vitesse du changement de page de Vigie (protocole docs/hub-c/vigie-vitesse-criteres.md), dans
// Chromium, contre le hub C lancé par c/rtkc-hub/tools/banc_vigie_vitesse.py (127.0.0.1 seulement).
// Processeur ralenti 4 × (CDP), un tour de chauffe puis N tours de 21 clics ; pour chaque clic : temps
// jusqu'à la page complète, premier rendu avec données, requêtes au serveur, octets, requêtes en série,
// attente serveur de chaque requête. N'échoue pas sur un seuil (c'est une mesure) : écrit du JSON.
// Aucune interception des requêtes (elle couperait le cache HTTP) ; toute autre adresse que 127.0.0.1
// est rendue introuvable par le navigateur (--host-resolver-rules).
// Usage : node scripts/banc-vigie-vitesse.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE
//           --sortie FICHIER.json [--tours 5] [--ralenti 4] [--utilisateur admin] [--pages accueil.html,bases.html]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const fs = require('fs');

// Ordre du protocole (§ 1.1) : chaque page est atteinte par un clic depuis la précédente.
const PAGES_BANC = ['accueil.html', 'bases.html', 'rovers.html', 'alertes.html', 'statistiques.html', 'caster.html', 'flux.html',
  'sessions.html', 'transformations.html', 'vbs.html', 'ssr.html', 'serveur.html', 'secours.html', 'mises-a-jour.html',
  'casters-publics.html', 'pages-publiques.html', 'ressources.html', 'disques.html', 'textes-legaux.html', 'comptes.html', 'systeme-donnees.html',
  'dns-repartition.html'];
const CALME_MS = 1000;
const PLAFOND_MS = 30000;

function args() {
  const a = { tours: '5', ralenti: '4', utilisateur: 'admin' };
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.sortie || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/banc-vigie-vitesse.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --sortie FICHIER.json [--tours 5] [--ralenti 4]');
    process.exit(2);
  }
  return a;
}

// Posé dans chaque document avant ses scripts : signale chaque rendu de la coquille (heure murale, contenu présent).
function observateur() {
  document.addEventListener('vigie:rendu', () => {
    const m = document.querySelector('[data-lang]:not([hidden]) main');
    window.__vvRendu(performance.timeOrigin + performance.now(), !!(m && m.children.length > 0), location.pathname);
  });
}

function calibrer() {
  const t = performance.now();
  let x = 0;
  for (let i = 0; i < 3e7; i++) { x += i % 7; }
  return { ms: performance.now() - t, x };
}

function mediane(v) {
  const s = v.slice().sort((a, b) => a - b);
  return s.length ? (s.length % 2 ? s[(s.length - 1) / 2] : (s[s.length / 2 - 1] + s[s.length / 2]) / 2) : null;
}

(async () => {
  const a = args();
  const PAGES = a.pages ? a.pages.split(',') : PAGES_BANC;
  // Page ouverte avant le premier clic : la dernière du tour ; avec --pages, l'accueil, que tout compte peut voir.
  const DEPART = a.pages ? 'accueil.html' : 'dns-repartition.html';
  const HUB = a.hub.replace(/\/$/, '');
  const ORIGINE = new URL(HUB).origin;
  // Même recherche du navigateur que les autres essais Chromium : CSP_CHROME (posé par la CI) sinon celui de Playwright.
  const RESOLUTION = '--host-resolver-rules=MAP * ~NOTFOUND , EXCLUDE 127.0.0.1';
  const nav = await chromium.launch(process.env.CSP_CHROME
    ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox', RESOLUTION] }
    : { args: [RESOLUTION] });
  const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, locale: 'fr-FR' });
  const cx = await ctx.request.post(HUB + '/api/v1/auth/login', { data: { username: a.utilisateur, password: a.mdp } });
  if (!cx.ok()) { throw new Error('connexion refusée (' + cx.status() + ')'); }
  const page = await ctx.newPage();
  page.setDefaultTimeout(60000);
  const erreurs = [];
  page.on('pageerror', (e) => erreurs.push(e.message));

  // Rendus de la coquille, heure murale (ms depuis 1970).
  let rendus = [];
  let pageAttendue = null;
  await page.exposeBinding('__vvRendu', (_s, t, plein, chemin) => { if (!pageAttendue || chemin.endsWith('/' + pageAttendue)) { rendus.push({ t, plein }); } });
  await page.addInitScript(observateur);

  // Requêtes vues par Chromium (CDP), horloge murale.
  const cdp = await ctx.newCDPSession(page);
  await cdp.send('Network.enable');
  let decalage = null; // heure murale (ms) − horloge monotone de CDP (ms)
  const req = new Map();
  const mur = (ts) => ts * 1000 + decalage;
  cdp.on('Network.requestWillBeSent', (e) => {
    if (decalage === null && e.wallTime) { decalage = e.wallTime * 1000 - e.timestamp * 1000; }
    if (!e.request.url.startsWith(ORIGINE) || e.type === 'WebSocket') { return; }
    // Redirection : même identifiant, nouvelle requête ; l'ancienne est close et gardée à part.
    const vieille = req.get(e.requestId);
    if (vieille && e.redirectResponse) { vieille.fin = mur(e.timestamp); vieille.statut = e.redirectResponse.status; req.set(e.requestId + '#' + req.size, vieille); }
    req.set(e.requestId, { url: e.request.url.slice(ORIGINE.length), type: e.type, debut: mur(e.timestamp), fin: null, statut: null,
      cache: false, octets: 0, attente: null, echec: false });
  });
  cdp.on('Network.requestServedFromCache', (e) => { const r = req.get(e.requestId); if (r) { r.cache = true; } });
  cdp.on('Network.responseReceived', (e) => {
    const r = req.get(e.requestId);
    if (!r) { return; }
    r.statut = e.response.status;
    if (e.response.fromDiskCache || e.response.fromPrefetchCache || e.response.fromServiceWorker) { r.cache = true; }
    const t = e.response.timing;
    if (t && !r.cache) {
      const h = t.receiveHeadersEnd; // en-têtes courts : fin des en-têtes ≈ début de la réponse
      if (h >= 0 && t.sendEnd >= 0) { r.attente = Math.round((h - t.sendEnd) * 100) / 100; }
    }
  });
  cdp.on('Network.loadingFinished', (e) => { const r = req.get(e.requestId); if (r) { r.fin = mur(e.timestamp); r.octets = e.encodedDataLength; } });
  cdp.on('Network.loadingFailed', (e) => { const r = req.get(e.requestId); if (r) { r.fin = mur(e.timestamp); r.echec = true; } });

  // Calibrage sans ralenti, puis ralenti pour toute la suite.
  await page.goto(HUB + '/vigie/' + DEPART, { waitUntil: 'load' });
  const calibBase = mediane([(await page.evaluate(calibrer)).ms, (await page.evaluate(calibrer)).ms, (await page.evaluate(calibrer)).ms]);
  await cdp.send('Emulation.setCPUThrottlingRate', { rate: Number(a.ralenti) });

  // Attend la page complète : 1 s de calme (aucune requête en cours, aucun rendu), au plus 30 s.
  async function attendreComplet(t0) {
    for (;;) {
      await new Promise((r) => setTimeout(r, 100));
      const maintenant = Date.now();
      const fen = [...req.values()].filter((r) => r.debut >= t0);
      const enCours = fen.some((r) => r.fin === null);
      const actif = Math.max(t0, ...fen.map((r) => r.fin || r.debut), ...rendus.map((x) => x.t));
      const plein = rendus.some((x) => x.plein);
      if ((!enCours && plein && maintenant - actif >= CALME_MS) || maintenant - t0 > PLAFOND_MS) {
        return { fen, plafond: maintenant - t0 > PLAFOND_MS };
      }
    }
  }

  async function cliquer(cible) {
    rendus = []; pageAttendue = cible;
    const r = await page.evaluate((c) => {
      const vis = document.querySelector('[data-lang]:not([hidden])');
      const liens = vis ? Array.from(vis.querySelectorAll('a[href="' + c + '"]')).filter((x) => !x.closest('main')) : [];
      const t = Date.now();
      if (liens.length) { liens[0].click(); return { t, via: 'clic' }; }
      location.assign(c);
      return { t, via: 'location.assign' };
    }, cible);
    await page.waitForURL((u) => u.pathname.endsWith('/' + cible));
    const { fen, plafond } = await attendreComplet(r.t);
    const reseau = fen.filter((x) => !x.cache);
    const finRendu = Math.max(...rendus.map((x) => x.t), r.t);
    const finRep = Math.max(...fen.map((x) => x.fin || x.debut), r.t);
    const premier = rendus.find((x) => x.plein);
    // Plus longue chaîne : chaque requête part après la fin de la précédente.
    const tri = reseau.filter((x) => x.fin !== null).sort((p, q) => p.debut - q.debut);
    const lg = tri.map(() => 1);
    for (let i = 0; i < tri.length; i++) { for (let j = 0; j < i; j++) { if (tri[j].fin <= tri[i].debut) { lg[i] = Math.max(lg[i], lg[j] + 1); } } }
    const calib = (await page.evaluate(calibrer)).ms;
    return {
      page: cible, via: r.via, plafond,
      t_complet: Math.round(Math.max(finRendu, finRep) - r.t),
      t_premier: premier ? Math.round(premier.t - r.t) : null,
      requetes: reseau.length, en_cache: fen.length - reseau.length,
      octets: reseau.reduce((s, x) => s + (x.octets || 0), 0),
      serie: lg.length ? Math.max(...lg) : 0,
      contenu: rendus.some((x) => x.plein),
      calib_ms: Math.round(calib * 10) / 10,
      detail: fen.map((x) => ({ url: x.url, type: x.type, statut: x.statut, cache: x.cache, echec: x.echec,
        debut: Math.round(x.debut - r.t), fin: x.fin === null ? null : Math.round(x.fin - r.t), attente: x.attente, octets: x.octets }))
    };
  }

  // Départ : page de départ (DNS dynamique, sauf --pages) ouverte et complète, ralentie.
  rendus = [];
  const t0 = Date.now();
  await page.goto(HUB + '/vigie/' + DEPART);
  await attendreComplet(t0);

  const clics = [];
  const tours = Number(a.tours);
  for (let tour = 0; tour <= tours; tour++) {
    for (const p of PAGES) {
      const m = await cliquer(p);
      m.tour = tour; // 0 : chauffe, non comptée
      if (tour > 0) { clics.push(m); }
      process.stdout.write(`tour ${tour} ${p} : ${m.t_complet} ms, ${m.requetes} requêtes, ${m.serie} en série\n`);
    }
  }
  await nav.close();
  fs.writeFileSync(a.sortie, JSON.stringify({ ralenti: Number(a.ralenti), tours, calib_base_ms: Math.round(calibBase * 10) / 10,
    erreurs, clics }, null, 1));
})().catch((e) => { console.error(e); process.exit(1); });
