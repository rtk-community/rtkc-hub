// SPDX-License-Identifier: AGPL-3.0-or-later
// Fond de carte de Vigie dans Chromium, contre le vrai hub C en mode démonstration (lancé par
// c/rtkc-hub/tools/essai_fond_carte.py, 127.0.0.1 seulement). Politique de sécurité en mode bloquant :
// aucune violation, aucune erreur de script. Toute requête du navigateur vers un autre hôte que le hub
// est notée (et coupée) : il ne doit y en avoir aucune, réglage éteint comme allumé.
// Vérifie :
//   - réglage éteint par défaut : Bases, Accueil, Rovers › Carte et VBS sans fond OpenFreeMap, ni
//     MapLibre ni /carte-fond/ demandés ; la carte des bases dessine les régions du pays ;
//   - noms des bases : aucun au cadre entier, écrits au zoom, sans chevauchement, à 13 px au moins ;
//     cliquer un repère choisit toujours sa base ;
//   - Système › Données : interrupteur « Fond de carte OpenFreeMap » décoché, texte qui nomme l'hôte ;
//   - allumé (par l'API) : Bases et Accueil (France) posent la carte MapLibre sous les repères (canevas
//     WebGL, morceaux lus sur /carte-fond/ du hub seulement), attribution OpenFreeMap / OpenStreetMap
//     visible ; zoom de la coquille : la carte suit ; repères, regroupement et clic inchangés ;
//   - éteint de nouveau : le fond disparaît.
// Usage : node scripts/test-hub-fond-carte.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         [--captures DOSSIER] (captures PNG, deviceScaleFactor 2, avant et après, clair et sombre)
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const path = require('path');
const fs = require('fs');
// WebGL sans carte graphique (SwiftShader) : nécessaire au fond MapLibre dans un Chromium sans écran.
const OPTIONS_NAVIGATEUR = {
  args: ['--enable-unsafe-swiftshader', '--use-angle=swiftshader', ...(process.env.CSP_CHROME ? ['--no-sandbox'] : [])],
  ...(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME } : {}),
};

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-fond-carte.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE [--captures DOSSIER]');
    process.exit(2);
  }
  return a;
}
let n = 0, echecs = 0;
const ok = (c, t, d) => { n++; if (!c) echecs++; console.log(`${c ? 'ok   ' : 'ÉCHEC'} ${t}${!c && d !== undefined ? ' : ' + d : ''}`); };
const MAIN = '[data-lang]:not([hidden]) main';

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const captures = a.captures ? path.resolve(a.captures) : null;
  if (captures) fs.mkdirSync(captures, { recursive: true });
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const dehors = [], violations = [], demandes = [];
  const ctx = await nav.newContext({ viewport: { width: 1440, height: 1000 }, deviceScaleFactor: captures ? 2 : 1, locale: 'fr-FR' });
  await ctx.route('**/*', (r) => {
    const u = new URL(r.request().url());
    if (u.hostname === '127.0.0.1' || u.protocol === 'data:' || u.protocol === 'blob:') return r.continue();
    dehors.push(r.request().url());
    return r.abort();
  });
  ctx.on('request', (r) => demandes.push(r.url()));
  const connexion = await ctx.request.post(HUB + '/api/v1/auth/login', { data: { username: 'admin', password: a.mdp } });
  ok(connexion.ok(), `connexion de l'administrateur (${connexion.status()})`);
  const api = async (methode, chemin, corps) => {
    const r = await ctx.request.fetch(HUB + chemin, { method: methode, data: corps });
    let j = null;
    try { j = await r.json(); } catch { j = null; }
    return { s: r.status(), j };
  };
  const ouvrir = async (page, opts = {}) => {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(page + ' : ' + m.text()); });
    p.on('pageerror', (e) => violations.push(page + ' : erreur de script : ' + e.message));
    if (opts.clair) await p.addInitScript(() => localStorage.setItem('rtkc.theme', 'light'));
    await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
    await p.locator(MAIN).waitFor();
    return p;
  };
  const capture = async (p, nom, sel) => {
    if (!captures) return;
    await p.waitForTimeout(800);
    const el = sel ? await p.$(sel) : null;
    await (el || p).screenshot({ path: path.join(captures, nom + '.png') });
  };
  const carte = `${MAIN} svg[data-zoom][data-geo]`;
  const cadre = `${MAIN} [data-zoom-cadre]:has(svg[data-geo])`;
  // Noms écrits : nombre, plus petite hauteur à l'écran, chevauchements entre eux.
  const nomsVus = (p) => p.evaluate((sel) => {
    const svg = document.querySelector(sel), t = svg ? [...svg.querySelectorAll('g[data-etiq-couche] text')] : [];
    const r = t.map((x) => x.getBoundingClientRect());
    let chev = 0;
    for (let i = 0; i < r.length; i++) for (let j = i + 1; j < r.length; j++) if (r[i].left < r[j].right && r[j].left < r[i].right && r[i].top < r[j].bottom && r[j].top < r[i].bottom) chev++;
    return { n: t.length, min: r.length ? Math.min(...r.map((x) => x.height)) : 0, chev, noms: t.slice(0, 5).map((x) => x.textContent) };
  }, carte);
  // Molette sur une base vue (pas la base choisie) : la carte zoome autour d'elle (coquille.js).
  const zoomer = async (p, fois) => {
    const c = await p.evaluate((sel) => {
      document.querySelector(sel).scrollIntoView({ block: 'center' });
      const m = [...document.querySelectorAll(`${sel} .mk[data-mp]:not([data-amas-seul])`)].find((x) => getComputedStyle(x).visibility !== 'hidden');
      if (!m) return null;
      const r = m.getBoundingClientRect();
      return [r.left + r.width / 2, r.top + r.height / 2];
    }, carte);
    if (!c) return;
    await p.mouse.move(c[0], c[1]);
    for (let i = 0; i < fois; i++) { await p.mouse.wheel(0, -240); await p.waitForTimeout(150); }
  };
  try {
    // ------------------------------------------------------------ 1. éteint par défaut
    const reg = await api('GET', '/api/v1/fond-carte/settings');
    ok(reg.s === 200 && reg.j.enabled === false && reg.j.default_enabled === false, 'réglage éteint par défaut', JSON.stringify(reg.j));
    let p = await ouvrir('bases.html');
    await p.waitForSelector(carte);
    ok(await p.$(`${MAIN} [data-fond-reel]`) === null, 'Bases, éteint : pas de fond OpenFreeMap');
    const regions = await p.evaluate((sel) => document.querySelectorAll(`${sel} path[fill="none"][vector-effect]`).length, carte);
    ok(regions > 0, `Bases, éteint : contours des régions dessinés sans contact extérieur (${regions})`);
    let v = await nomsVus(p);
    ok(v.n === 0, `Bases, cadre entier : aucun nom écrit (${v.n})`);
    await capture(p, 'avant-bases-france', cadre);
    await zoomer(p, 5);
    v = await nomsVus(p);
    ok(v.n > 0 && v.chev === 0 && v.min >= 13, `Bases, zoom : ${v.n} noms écrits, ${v.chev} chevauchement(s), ${v.min.toFixed(1)} px au moins`, JSON.stringify(v));
    await capture(p, 'avant-bases-zoom', cadre);
    // Une région française : ses départements en traits fins (fichiers geo/fr du hub).
    const region = await p.evaluate((m) => {
      const a = [...document.querySelectorAll(`${m} section.p [role=group][aria-label="Zone"] a`)].find((x) => /Bretagne|Pays de la Loire|Occitanie|Grand Est/.test(x.textContent));
      if (!a) return null;
      a.click();
      return a.firstChild ? a.firstChild.textContent.trim() : a.textContent.trim();
    }, MAIN);
    await p.waitForTimeout(1500);
    const deps = await p.evaluate((sel) => document.querySelectorAll(`${sel} path[fill="none"][stroke-dasharray]`).length, carte);
    ok(!!region && deps > 0, `Bases, région ${region} : ${deps} contours de départements, sans contact extérieur`);
    await capture(p, 'avant-bases-region', cadre);
    // Un repère vu reste cliquable : sa base est choisie.
    const mp = await p.evaluate((sel) => {
      const m = [...document.querySelectorAll(`${sel} .mk[data-mp]`)].find((x) => getComputedStyle(x).visibility !== 'hidden' && (() => { const r = x.getBoundingClientRect(), s = x.ownerSVGElement.getBoundingClientRect(); return r.left > s.left && r.right < s.right && r.top > s.top && r.bottom < s.bottom; })());
      return m ? m.getAttribute('data-mp') : null;
    }, carte);
    if (mp) { await p.click(`${carte} .mk[data-mp="${mp}"]`); await p.waitForTimeout(300); }
    const choisie = !!mp && await p.evaluate(([m, b]) => [...document.querySelectorAll(`${m} section.p`)]
      .some((s) => /Base choisie/.test((s.querySelector('h2') || {}).textContent || '') && s.textContent.includes(b)), [MAIN, mp]);
    ok(choisie, `Bases, zoom : un clic sur un repère choisit sa base (${mp})`);
    await p.close();
    for (const page of ['accueil.html', 'rovers-carte.html', 'vbs.html']) {
      p = await ouvrir(page);
      await p.waitForTimeout(500);
      ok(await p.$(`${MAIN} [data-fond-reel]`) === null, `${page}, éteint : pas de fond OpenFreeMap`);
      await p.close();
    }
    ok(!demandes.some((u) => /\/carte-fond\/|\/vendor\/maplibre\//.test(u)), 'éteint : ni MapLibre ni /carte-fond/ demandés',
      demandes.filter((u) => /\/carte-fond\/|\/vendor\/maplibre\//.test(u)).slice(0, 3).join(' '));
    // Système › Données : l'interrupteur, décoché, avec le nom de l'hôte.
    p = await ouvrir('systeme-donnees.html').catch(() => null);
    if (p) {
      const sys = await p.evaluate((m) => {
        const t = document.querySelector(m).textContent;
        return { titre: /Fond de carte OpenFreeMap/.test(t), hote: /tiles\.openfreemap\.org/.test(t) };
      }, MAIN);
      ok(sys.titre && sys.hote, 'Système › Données : réglage « Fond de carte OpenFreeMap » qui nomme tiles.openfreemap.org', JSON.stringify(sys));
      await capture(p, 'reglage-eteint', null);
      await p.close();
    }

    // ------------------------------------------------------------ 2. allumé
    // Par la page : un clic suffit, et le choix tient après un changement de page.
    p = await ouvrir('systeme-donnees.html');
    const inter = p.locator(MAIN).getByRole('switch', { name: /^Fond de carte OpenFreeMap/ });
    await inter.click();
    await p.locator(MAIN).getByRole('switch', { name: 'Fond de carte OpenFreeMap : activé' }).waitFor({ timeout: 15000 }).catch(() => null);
    const dit = await p.locator(MAIN).locator('.reg .msg').allTextContents();
    ok(dit.length === 1 && /Fond de carte OpenFreeMap : allumé\./.test(dit[0]) && !/n’arrive pas/.test(dit[0]), 'un clic allume le fond, la page le dit', dit.join(' | '));
    await p.goto(HUB + '/vigie/accueil.html', { waitUntil: 'networkidle' });
    await p.goto(HUB + '/vigie/systeme-donnees.html', { waitUntil: 'networkidle' });
    ok(await inter.getAttribute('aria-checked') === 'true', 'toujours allumé après un changement de page');
    await p.close();
    let r = await api('GET', '/api/v1/fond-carte/settings');
    ok(r.s === 200 && r.j.enabled === true, 'réglage allumé dans le hub', JSON.stringify(r.j));
    // Fournisseur injoignable (réponse 502 simulée dans le navigateur) : la raison est écrite sous la carte.
    await ctx.route('**/carte-fond/styles/**', (x) => x.fulfill({ status: 502, contentType: 'application/json', body: '{"error":"essai"}' }));
    p = await ouvrir('bases.html');
    const raison = await p.waitForSelector(`${MAIN} [data-fond-echec]`, { timeout: 15000 }).then((x) => x.textContent()).catch(() => '');
    ok(/le hub n’a pas pu le fournir : HTTP 502/.test(raison) && await p.$(`${MAIN} svg[data-geo]`) !== null, 'fond impossible : raison écrite sous la carte, carte du hub gardée', raison);
    await p.close();
    await ctx.unroute('**/carte-fond/styles/**');
    for (const clair of [false, true]) {
      const nom = clair ? 'clair' : 'sombre';
      p = await ouvrir('bases.html', { clair });
      await p.waitForSelector(`${MAIN} [data-fond-reel] canvas`, { timeout: 30000 }).catch(() => null);
      const pret = await p.waitForSelector(`${MAIN} [data-fond-reel][data-fond-pret]`, { timeout: 30000 }).then(() => true).catch(() => false);
      ok(pret, `Bases (${nom}), allumé : carte MapLibre chargée sous les repères`);
      const etat = await p.evaluate((m) => {
        const div = document.querySelector(`${m} [data-fond-reel]`), svg = document.querySelector(`${m} svg[data-geo]`);
        const a = div && div.querySelector('[data-fond-attribution]');
        // Au point d'un repère vu, c'est le repère qui est sous le pointeur, pas la carte MapLibre.
        if (svg) svg.scrollIntoView({ block: 'center' });
        const dans = (x) => { const r = x.getBoundingClientRect(), c = [r.left + r.width / 2, r.top + r.height / 2]; return c[0] > 0 && c[1] > 0 && c[0] < innerWidth && c[1] < innerHeight; };
        const vus = svg ? [...svg.querySelectorAll('.mk[data-mp]')].filter((x) => getComputedStyle(x).visibility !== 'hidden' && dans(x)) : [];
        const dessus = vus.filter((x) => { const r = x.getBoundingClientRect(), e = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2); return e === x || (e && x.contains(e)); }).length;
        return { canvas: !!(div && div.querySelector('canvas')), attribution: a ? a.textContent : '', repères: vus.length, dessus };
      }, MAIN);
      ok(etat.canvas && /OpenFreeMap/.test(etat.attribution) && /OpenStreetMap/.test(etat.attribution), `Bases (${nom}) : canevas WebGL et attribution « ${etat.attribution} »`);
      ok(etat.repères > 0 && etat.dessus === etat.repères, `Bases (${nom}) : repères posés au-dessus du fond (${etat.dessus}/${etat.repères} sous le pointeur)`);
      await capture(p, `apres-bases-france-${nom}`, cadre);
      if (!clair) {
        const avantZoom = await p.evaluate((m) => document.querySelector(`${m} [data-fond-reel]`).vigieCarte.getZoom(), MAIN);
        await zoomer(p, 5);
        await p.waitForTimeout(1500);
        const apres = await p.evaluate((m) => document.querySelector(`${m} [data-fond-reel]`).vigieCarte.getZoom(), MAIN);
        ok(apres > avantZoom + 2, `Bases : la carte suit le zoom de la coquille (zoom ${avantZoom.toFixed(2)} → ${apres.toFixed(2)})`);
        v = await nomsVus(p);
        ok(v.n > 0 && v.chev === 0 && v.min >= 13, `Bases, allumé et zoomé : ${v.n} noms, ${v.chev} chevauchement(s)`, JSON.stringify(v));
        await capture(p, 'apres-bases-zoom', cadre);
      }
      await p.close();
    }
    p = await ouvrir('accueil.html');
    await p.evaluate((m) => { const l = [...document.querySelectorAll(`${m} section.p nav a`)].find((x) => x.textContent.trim() === 'Europe'); if (l) l.click(); }, MAIN);
    await p.waitForTimeout(400);
    const g = await p.$(`${MAIN} svg[role=img] [data-groupe]`);
    if (g) { await g.click(); await p.waitForTimeout(400); }
    const accueil = await p.waitForSelector(`${MAIN} [data-fond-reel][data-fond-pret]`, { timeout: 30000 }).then(() => true).catch(() => false);
    ok(accueil, 'Accueil, carte zoomée sur un pays : fond OpenFreeMap posé');
    await capture(p, 'apres-accueil-pays', cadre);
    await p.close();
    // Vue du monde : même fond sous les groupes de bases.
    p = await ouvrir('accueil.html');
    await p.evaluate((m) => { [...document.querySelectorAll(`${m} section.p nav a`)].find((x) => x.textContent.trim() === 'Monde').click(); }, MAIN);
    ok(await p.waitForSelector(`${MAIN} [data-fond-reel][data-fond-pret]`, { timeout: 30000 }).then(() => true).catch(() => false), 'Accueil, vue du monde : fond OpenFreeMap posé');
    await p.close();
    for (const page of ['rovers-carte.html', 'vbs.html']) {
      p = await ouvrir(page);
      const pose = await p.waitForSelector(`${MAIN} [data-fond-reel][data-fond-pret]`, { timeout: 30000 }).then(() => true).catch(() => false);
      const geo = await p.evaluate((m) => { const d = document.querySelector(`${m} [data-fond-reel]`); return !!(d && d.parentNode.querySelector('svg[data-geo]')); }, MAIN);
      ok(pose && geo, `${page}, allumé : fond OpenFreeMap posé sous la carte`);
      if (page === 'vbs.html') {
        // Tuiles de la couverture : voile léger sur le fond réel (rues, villes, côtes lisibles dessous) ; la
        // légende porte exactement les mêmes opacités.
        const r = await p.evaluate((m) => {
          const t = {}, l = {};
          document.querySelectorAll(`${m} svg[data-vbs="carte"] [data-classe]`).forEach((e) => { t[e.getAttribute('data-classe')] = e.getAttribute('fill-opacity'); });
          document.querySelectorAll(`${m} [data-classe-cle]`).forEach((e) => { l[e.getAttribute('data-classe-cle')] = e.getAttribute('data-opacite'); });
          const tv = document.querySelector(`${m} [data-vbs="tout-voir"]`);
          return { t, l, toutVoir: tv ? tv.style.top : null };
        }, MAIN);
        const n = Object.keys(r.t).length;
        ok(n > 0 && Object.entries(r.t).every(([k, v]) => Number(v) <= 0.45 && r.l[k] === v), `vbs.html, allumé : tuiles en voile léger, légende identique (${JSON.stringify(r)})`);
        ok(r.toutVoir === '10px', 'vbs.html, allumé : « Tout voir » en haut, hors de l\'attribution');
      }
      await capture(p, 'apres-' + page.replace('.html', ''), `${MAIN} [data-fond-reel]`);
      await p.close();
    }
    ok(demandes.some((u) => /\/carte-fond\/styles\//.test(u)) && demandes.some((u) => /\/vendor\/maplibre\/maplibre-gl-worker\.mjs/.test(u)),
      'allumé : style et MapLibre lus sur le hub');
    p = await ouvrir('systeme-donnees.html').catch(() => null);
    if (p) { await capture(p, 'reglage-allume', null); await p.close(); }

    // ------------------------------------------------------------ 3. éteint de nouveau
    r = await api('PUT', '/api/v1/fond-carte/settings', { enabled: false });
    ok(r.s === 200 && r.j.enabled === false, 'réglage éteint de nouveau');
    p = await ouvrir('bases.html');
    await p.waitForSelector(carte);
    ok(await p.$(`${MAIN} [data-fond-reel]`) === null, 'éteint de nouveau : plus de fond OpenFreeMap');
    await p.close();
  } catch (e) {
    ok(false, `essai interrompu : ${e.message}`);
  } finally {
    ok(dehors.length === 0, `aucune requête du navigateur hors du hub (${dehors.length})`, dehors.slice(0, 5).join(' '));
    ok(violations.length === 0, `aucune violation de la politique de sécurité ni erreur de script (${violations.length})`, violations.slice(0, 5).join(' | '));
    await nav.close();
  }
  console.log(`${n - echecs}/${n} vérifications passées`);
  process.exit(echecs ? 1 : 0);
})();
