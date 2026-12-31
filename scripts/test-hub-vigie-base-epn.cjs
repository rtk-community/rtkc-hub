// SPDX-License-Identifier: AGPL-3.0-or-later
// Fiche d'une base (/vigie/base.html#CODE/acces), bloc « Comparaison avec une station EPN », dans
// Chromium. Le bloc lit et écrit par GET et PUT /api/v1/bases/{mp}/tropo/epn et POST …/tropo/epn/check
// (routes propres au hub C). Contrôlé ici :
//   - comparaison éteinte (état d'origine) : le bloc dit où l'allumer, avec un lien, et n'a aucun bouton ;
//   - allumée : station de référence affichée, choisie par un seul PUT, code mal formé jamais envoyé ;
//   - « Contrôler » envoie un POST et pas deux, même cliqué deux fois ; le résultat est affiché, sans
//     le mot « bon » ni « mauvais » ; il est encore là à la réouverture de la fiche, et tient dans un
//     écran de téléphone ;
//   - lancer un levé pendant un contrôle relit la carte : le contrôle reste « en cours », aucun second
//     POST ne part, la station ne peut pas être changée, et une lecture en retard n'efface pas le résultat ;
//   - un refus du hub est dit en clair, et le bouton redevient utilisable ;
//   - opérateur : il voit, sans rien pouvoir changer ; propriétaire : rien n'est lu ni montré ;
//   - données RINEX : un téléchargement refusé montre la raison donnée par le hub ;
//   - hub sans ces routes (404) : le bloc n'est pas affiché, le reste de la fiche si.
// Les réponses des trois routes EPN sont fabriquées par l'essai (aucun fichier n'est téléchargé, aucun
// service n'est contacté, toute adresse autre que 127.0.0.1 est refusée).
// Deux façons de le lancer :
//   node scripts/test-hub-vigie-base-epn.cjs --hub http://127.0.0.1:PORT --mdp MDP --base CODE
//     contre le vrai hub C (lancé par c/rtkc-hub/tools/essai_vigie_ui.py) : la fiche, le compte et la
//     première lecture du bloc viennent du hub ; les rôles opérateur et propriétaire ne sont pas joués.
//   node scripts/test-hub-vigie-base-epn.cjs --faux c/rtkc-hub/vigie c/rtkc-hub/build/gen/vigie
//     sans hub : vrais fichiers de Vigie, données fabriquées.
// CAPTURE=DOSSIER : garde une image du bloc à 390 px et à 1440 px.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};

function args() {
  const v = process.argv.slice(2), a = {};
  if (v[0] === '--faux' && v.length === 3) return { faux: [path.resolve(v[1]), path.resolve(v[2])], base: 'TEST' };
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.base || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-base-epn.cjs --hub http://127.0.0.1:PORT --mdp MDP --base CODE\n' +
      '     ou : node scripts/test-hub-vigie-base-epn.cjs --faux DOSSIER_VIGIE DOSSIER_PAGES_JS');
    process.exit(2);
  }
  return a;
}

let n = 0;
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
}

// Résultat fabriqué, de la forme rendue par POST …/tropo/epn/check et gardée dans « last ».
const RESULTAT = {
  date: '2026-12-01', station: 'ZIMM00CHE', url: 'http://127.0.0.1:9/ZIMM00CHE.TRO.gz', fetched_at: '2026-12-02T08:15:00Z',
  file: { agency: 'ESS', sampling_s: 3600, time_system: 'GPS', rejected_rows: 0 }, window_half_s: 1800, base_epochs: 2800,
  height_reduction: true, distance_km: 42.37, height_diff_m: -118.4, hydrostatic_reduction_mm: 33.9, epochs: [],
  raw: { n: 24, mean_mm: 37.4, std_mm: 4.2, min_mm: 29.8, max_mm: 45.1, rms_mm: 37.6 },
  reduced: { n: 24, mean_mm: 3.5, std_mm: 4.2, min_mm: -4.1, max_mm: 11.2, rms_mm: 5.5 },
  without_base: 2, truncated: 0, threshold: null, verdict: null, note: 'Écarts bruts seulement.'
};
const MOTS_INTERDITS = /(^|[^\p{L}])(bons?|bonnes?|mauvais|mauvaises?|good|bad)([^\p{L}]|$)/iu;

// Données du faux hub (mode --faux) : le strict nécessaire à la fiche et à son onglet « Accès et droits ».
function donneesFausses(etat) {
  const B = '/api/v1/bases/TEST';
  return {
    '/api/v1/me': () => ({ id: etat.role === 'owner' ? 2 : 1, username: 'essai', role: etat.role, auth: 'session' }),
    '/api/v1/branding/name': { name: 'Essai' }, '/api/v1/branding': { tagline: '' }, '/api/v1/demo/settings': { enabled: false },
    '/api/v1/overview': { bases: {}, alerts_open: {}, alerts_unacked: {} }, '/api/v1/bases': { items: [{ mountpoint: 'TEST', state: 'active' }] },
    [B]: { mountpoint: 'TEST', identifier: 'Essai Nantes', state: 'active', origin: 'local', owner_id: 2, created_at: '2025-03-01T10:00:00Z', clients_now: 0,
      qc_enabled: true, lat: 47.2, lon: -1.55, ref_x: 4343000.1, ref_y: -117000.2, ref_z: 4655000.3, arp_height_m: 1.5 },
    [B + '/receivers']: { receivers: [{ slot: 1, mountpoint: 'TEST', pipeline: 'principal', model: 'Récepteur A', state: 'active' }] },
    [B + '/events']: { events: [], journal_enabled: true }, [B + '/receiver']: { orders: [] }, [B + '/update-offers']: { offers: [] },
    '/api/v1/bases-live': { caster_up: true, items: [{ mountpoint: 'TEST', live: true }] },
    '/api/v1/bases-extras': { geoid_enabled: false, items: [{ mountpoint: 'TEST', country: { id: 'FRA', name: 'France' }, situation: 'roof' }] },
    '/api/v1/users': [{ id: 1, username: 'essai' }, { id: 2, username: 'dupont' }], '/api/v1/sessions': [], '/api/v1/updates/releases': { releases: [] },
    [B + '/surveys']: { surveys: [] }, [B + '/tropo']: { enabled: false }, '/api/v1/ppp/bases/TEST/adoption': { adoptions: [], generation: 1, min_n_serveur: 3 }
  };
}

(async () => {
  const a = args();
  const etat = { role: 'admin' };
  // État simulé des trois routes EPN ; « demandes » garde chaque requête reçue.
  const epn = { absent: false, enabled: false, url_set: false, station: null, last: null, controle: { status: 200, json: RESULTAT }, porte: null, porteLecture: null, demandes: [] };
  let srv = null, nav = null;
  const erreurs = [];
  try {
    if (a.faux) srv = await require('./vigie-bases-faux-hub.cjs').demarrer(a.faux[0], a.faux[1]);
    const HUB = a.faux ? srv.url : a.hub.replace(/\/$/, '');
    nav = await chromium.launch(OPTIONS_NAVIGATEUR);
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', serviceWorkers: 'block' });
    const fausses = a.faux ? donneesFausses(etat) : null;
    await ctx.route('**/*', (r) => {
      const req = r.request(), url = new URL(req.url());
      if (url.hostname !== '127.0.0.1') { erreurs.push('sortie refusée : ' + url.hostname); return r.abort(); }
      if (!a.faux || url.pathname.startsWith('/vigie/') || url.pathname === '/geo/monde.json') return r.continue();
      if (req.method() !== 'GET') { erreurs.push('écriture inattendue : ' + req.method() + ' ' + url.pathname); return r.abort(); }
      const f = fausses[url.pathname];
      return r.fulfill(f === undefined ? { status: 404, json: {} } : { json: typeof f === 'function' ? f() : f });
    });
    const p = await ctx.newPage();
    p.setDefaultTimeout(15000);
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) erreurs.push(m.text()); });
    p.on('pageerror', (e) => erreurs.push('erreur de script : ' + e.message));
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const bloc = () => vis().locator('main [data-epn]');
    const bouton = (nom) => bloc().getByRole('button', { name: nom, exact: true });
    const texteBloc = async () => (await bloc().innerText()).replace(/\s+/g, ' ');
    const attendreBloc = (t) => p.waitForFunction((x) => {
      const b = document.querySelector('[data-lang]:not([hidden]) main [data-epn]');
      return !!b && b.innerText.replace(/\s+/g, ' ').includes(x);
    }, t);
    const FICHE = HUB + '/vigie/base.html#' + a.base + '/acces';
    const ouvrir = async () => {
      await p.goto('about:blank');
      await p.goto(FICHE, { waitUntil: 'networkidle' });
      await vis().locator('main').getByText('Données RINEX').waitFor();
    };

    if (!a.faux) {
      // Vrai hub : compte, fiche et première lecture du bloc viennent du hub.
      await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
      const lu = await p.evaluate(async ({ nom, mdp, base }) => {
        const j = (corps) => ({ method: corps ? 'POST' : 'GET', credentials: 'same-origin', headers: { 'content-type': 'application/json', accept: 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
        const c = await fetch('/api/v1/auth/login', j({ username: nom, password: mdp }));
        const r = await fetch('/api/v1/bases/' + encodeURIComponent(base) + '/tropo/epn', j());
        return { connexion: c.status, s: r.status, j: r.ok ? await r.json() : null };
      }, { nom: a.utilisateur || 'admin', mdp: a.mdp, base: a.base });
      ok(lu.connexion === 200, 'vrai hub : connexion de l\'administrateur');
      ok(lu.s === 200 && lu.j && typeof lu.j.enabled === 'boolean' && typeof lu.j.url_set === 'boolean' && 'station' in lu.j && 'last' in lu.j,
        `vrai hub : GET …/tropo/epn répond 200 avec enabled, url_set, station et last (${lu.s})`);
      await ouvrir();
      await attendreBloc('Comparaison avec une station EPN');
      const t0 = await texteBloc();
      ok(lu.j.enabled ? t0.includes('Station de référence') : t0.includes('Comparaison éteinte.') && await bloc().getByRole('button').count() === 0,
        'vrai hub : le bloc montre l\'état lu dans le hub (' + (lu.j.enabled ? 'allumé' : 'éteint, aucun bouton') + ')');
    }

    // À partir d'ici, les trois routes EPN sont tenues par l'essai (aucun téléchargement).
    await p.route(/\/api\/v1\/bases\/[^/]+\/tropo\/epn(\/check)?(\?.*)?$/, async (r) => {
      const req = r.request(), url = new URL(req.url()), m = req.method();
      const controle = url.pathname.endsWith('/check');
      epn.demandes.push({ m, chemin: url.pathname + url.search, corps: req.postData() });
      if (epn.absent) return r.fulfill({ status: 404, json: { error: 'not found', code: 'not_found' } });
      const vue = () => ({ enabled: epn.enabled, url_set: epn.url_set, mountpoint: a.base, station: epn.station, last: epn.enabled ? epn.last : null });
      if (m === 'GET' && !controle) {
        const lue = vue(), porte = epn.porteLecture;
        if (porte) { epn.porteLecture = null; await porte.promesse; }
        return r.fulfill({ json: lue });
      }
      if (m === 'PUT' && !controle) {
        const s = JSON.parse(req.postData() || '{}').station || null;
        if (s !== epn.station) epn.last = null;
        epn.station = s;
        return r.fulfill({ json: vue() });
      }
      if (m === 'POST' && controle) {
        if (epn.porte) await epn.porte.promesse;
        if (epn.controle.status === 200) epn.last = epn.controle.json;
        return r.fulfill(epn.controle);
      }
      erreurs.push('requête EPN inattendue : ' + m + ' ' + url.pathname);
      return r.abort();
    });
    const depuis = (i, m) => epn.demandes.slice(i).filter((d) => d.m === m);

    // ---- 1. Éteint (état d'origine, sans adresse) : le bloc dit où l'allumer.
    if (a.faux) {
      const liste = fausses['/api/v1/bases/TEST/surveys'].surveys;
      const avertissements = ["Produits provisoires", "Moins de 24 h de mesures"];
      liste.push({id: 98, status: "done", result: {solution: "flottante", hours: 24, solutions: 480, products: "EXEMPLE",
        sigma_enu: [0.01, 0.02, 0.03], warnings: [avertissements[0]], etrf2000: {arp_llh: [43, 2, 10]}}});
      await ouvrir();
      const bouton = vis().locator('[data-lev-adopter="98"]');
      const avant = await bouton.evaluate(b => {
        const plage = document.createRange();
        plage.setStart(b.closest('main'), 0);
        plage.setEndBefore(b);
        return plage.toString();
      });
      const resume = ['flottante', 'EXEMPLE', '4 h', '0,01', '0,02', '0,03', ...avertissements];
      ok(resume.every(t => avant.includes(t)), 'levé et avertissements avant les coordonnées');
      let confirmation = '';
      p.once('dialog', async d => { confirmation = d.message(); await d.dismiss(); });
      await bouton.click();
      ok(resume.every(t => confirmation.includes(t)), 'qualité du levé rappelée avant adoption');
      // Durée donnée par le hub (« step_s ») : affichée telle quelle, ou absente si la cadence est inconnue.
      const leve98 = liste[liste.length - 1].result;
      for (const [pas, heures, lu] of [[60, 24, 'Durée utile 24 h'], [null, null, 'Durée utile — h']]) {
        Object.assign(leve98, { step_s: pas, hours: heures, solutions: 1440, warnings: [] });
        await ouvrir();
        const page = await vis().locator('[data-lev-adopter="98"]').evaluate(b => b.closest('main').textContent);
        ok(page.includes(lu) && !page.includes('Moins de 24 h de mesures'), 'levé, pas de ' + pas + ' s : « ' + lu + ' »');
      }
      liste.pop();
    }
    await ouvrir();
    await attendreBloc('Comparaison éteinte.');
    let t = await texteBloc();
    ok(t.includes('Comparaison avec une station EPN'), 'éteint : titre « Comparaison avec une station EPN »');
    ok(t.includes('Un administrateur l’allume dans Réseau › Météo et ionosphère, partie Troposphère.') && t.includes('Donnez l’adresse du fichier pour allumer.'),
      'éteint : le bloc dit où l\'allumer et qu\'il manque l\'adresse du fichier');
    const lien = bloc().getByRole('link', { name: 'Ouvrir Météo et ionosphère', exact: true });
    ok(await lien.count() === 1 && await lien.getAttribute('href') === 'meteo.html#troposphere', 'éteint : un lien mène à Réseau › Météo et ionosphère, partie Troposphère');
    ok(await bloc().getByRole('button').count() === 0 && await bloc().locator('input').count() === 0, 'éteint : aucun bouton ni champ (rien sans effet)');
    ok(depuis(0, 'PUT').length === 0 && depuis(0, 'POST').length === 0, 'éteint : ouvrir la fiche n\'écrit rien');

    // ---- 2. Allumé, sans station : on la choisit, par un seul PUT.
    Object.assign(epn, { enabled: true, url_set: true });
    await ouvrir();
    await attendreBloc('Station de référence aucune');
    t = await texteBloc();
    ok(t.includes('Aucun contrôle fait pour cette base.') && t.includes('Choisissez une station de référence pour pouvoir contrôler.'),
      'allumé sans station : « aucune », aucun résultat, et le bloc dit quoi faire');
    ok(await bouton('Contrôler').count() === 0, 'allumé sans station : pas de bouton « Contrôler » (il serait sans effet)');
    let i0 = epn.demandes.length;
    await bloc().locator('#au-epn-st').fill('zimm!');
    await bouton('Choisir cette station').click();
    await p.waitForFunction(() => /Code de station : 4 ou 9 lettres capitales ou chiffres\./.test((document.getElementById('vb-annonce') || {}).innerText || ''));
    ok(depuis(i0, 'PUT').length === 0, 'code mal formé : refusé dans la page, rien envoyé');
    await bloc().locator('#au-epn-st').fill('zimm00che');
    await bouton('Choisir cette station').click();
    await attendreBloc('Station de référence ZIMM00CHE');
    const puts = depuis(i0, 'PUT');
    ok(puts.length === 1 && JSON.stringify(JSON.parse(puts[0].corps)) === '{"station":"ZIMM00CHE"}', 'station choisie : un seul PUT, corps {"station":"ZIMM00CHE"}');
    ok(await bouton('Contrôler').count() === 1 && await bouton('Contrôler').isEnabled(), 'station choisie : le bouton « Contrôler » paraît');

    // ---- 3. « Contrôler » : un POST, pas deux, même cliqué deux fois ; résultat affiché, sans verdict.
    // Hier en temps universel ; à minuit juste, la page a pu être écrite une minute plus tôt.
    const hier = [0, 60000].map((retard) => new Date(Date.now() - 864e5 - retard).toISOString().slice(0, 10));
    ok(hier.includes(await bloc().locator('#au-epn-d').inputValue()), 'jour proposé : hier en temps universel (' + hier[0] + ')');
    await bloc().locator('#au-epn-d').fill('2026-12-01');
    let liberer;
    epn.porte = { promesse: new Promise((f) => { liberer = f; }) };
    i0 = epn.demandes.length;
    // Deux clics dans le même instant sur le même bouton, puis un troisième sur le bouton réaffiché.
    await bouton('Contrôler').evaluate((b) => { b.click(); b.click(); });
    await attendreBloc('Contrôle en cours…');
    const occupe = bouton('Contrôle en cours…');
    ok(await occupe.count() === 1 && await occupe.isDisabled(), 'contrôle en cours : le bouton le dit et ne répond plus');
    await occupe.evaluate((b) => b.click());
    await p.waitForTimeout(300);
    epn.porte = null;
    liberer();
    await attendreBloc('Jour comparé (UTC) 2026-12-01');
    const posts = depuis(i0, 'POST');
    ok(posts.length === 1, `« Contrôler » : un POST, pas deux (${posts.length} reçu${posts.length > 1 ? 's' : ''} pour trois clics)`);
    ok(/\/tropo\/epn\/check\?date=2026-12-01$/.test(posts[0].chemin) && !posts[0].corps, '« Contrôler » : POST …/tropo/epn/check?date=2026-12-01, sans corps');
    const resultat = async (quoi) => {
      const x = await texteBloc();
      ok(x.includes('Station de référence ZIMM00CHE') && x.includes('Fichier téléchargé le 2026-12-02 08:15 UTC'), quoi + ' : station et date du fichier');
      ok(x.includes('42,4 km') && x.includes('-118,4 m') && x.includes('Époques comparées 24') && x.includes('Époques de la station sans mesure de la base 2'),
        quoi + ' : distance, écart d\'altitude, époques comparées et époques sans mesure');
      const lignes = (await bloc().locator('tbody tr').allInnerTexts()).map((l) => l.replace(/\s+/g, ' ').trim());
      assert.deepEqual(lignes, ['Écart brut (base − station) 37,4 4,2 29,8 45,1 37,6', 'Écart ramené à la même altitude 3,5 4,2 -4,1 11,2 5,5']);
      ok(true, quoi + ' : écarts en millimètres, tels que le hub les rend (' + lignes.join(' | ') + ')');
      ok(!MOTS_INTERDITS.test(x), quoi + ' : ni « bon » ni « mauvais » dans le bloc');
      ok(x.includes('Écarts bruts, sans seuil : le hub ne juge pas la base.'), quoi + ' : le bloc dit qu\'il n\'y a aucun seuil');
    };
    await resultat('résultat après le contrôle');
    ok(await bouton('Contrôler').isEnabled(), 'contrôle fini : le bouton est de nouveau utilisable');

    // ---- 4. Réouverture de la fiche : la station et le dernier résultat sont là.
    await ouvrir();
    await attendreBloc('Jour comparé (UTC) 2026-12-01');
    await resultat('fiche rouverte');
    // Téléphone (390 px) : police de Vigie, rien ne déborde de l'écran (le tableau défile dans son cadre).
    await p.setViewportSize({ width: 390, height: 844 });
    await attendreBloc('Jour comparé (UTC) 2026-12-01');
    const tel = await p.evaluate(() => {
      const b = document.querySelector('[data-lang]:not([hidden]) main [data-epn]'), r = b.getBoundingClientRect();
      return { police: getComputedStyle(b.querySelector('p')).fontFamily, page: document.documentElement.scrollWidth, ecran: window.innerWidth, gauche: r.left, droite: r.right,
        bouton: b.querySelector('[data-epn-controler]').getBoundingClientRect().height };
    });
    ok(/^Verdana/.test(tel.police) && tel.page <= tel.ecran && tel.gauche >= 0 && tel.droite <= tel.ecran && tel.bouton >= 44,
      `téléphone : police Verdana, bloc dans l'écran (${Math.round(tel.droite)} px sur ${tel.ecran}), bouton de ${Math.round(tel.bouton)} px de haut`);
    if (process.env.CAPTURE) await bloc().screenshot({ path: path.join(process.env.CAPTURE, 'base-epn-390.png') });
    await p.setViewportSize({ width: 1440, height: 900 });
    await attendreBloc('Jour comparé (UTC) 2026-12-01');
    if (process.env.CAPTURE) await bloc().screenshot({ path: path.join(process.env.CAPTURE, 'base-epn-1440.png') });

    // ---- 4 bis. Un levé lancé pendant un contrôle relit toute la carte : le contrôle reste en cours. Les
    // réponses des levés sont fabriquées aussi (aucun levé n'est lancé sur le hub).
    const LEVES = /\/api\/v1\/bases\/[^/]+\/surveys(\?.*)?$/;
    let leves = 0;
    await p.route(LEVES, (r) => {
      if (r.request().method() === 'POST') { leves++; return r.fulfill({ json: { id: 1 } }); }
      return r.fulfill({ json: { surveys: [] } });
    });
    await ouvrir();
    await attendreBloc('Jour comparé (UTC) 2026-12-01');
    await bloc().locator('#au-epn-d').fill('2026-12-03');
    const porte = () => { const o = {}; o.promesse = new Promise((f) => { o.ouvrir = f; }); return o; };
    const pControle = porte(), pLecture = porte();
    epn.porte = pControle;
    epn.controle = { status: 200, json: { ...RESULTAT, date: '2026-12-03' } };
    i0 = epn.demandes.length;
    await bouton('Contrôler').click();
    await attendreBloc('Contrôle en cours…');
    const lancerLeve = async () => {
      const lectures = depuis(i0, 'GET').length, avant = leves;
      await vis().locator('main [data-lev-lancer]').click();
      const fin = Date.now() + 15000;
      while ((leves === avant || depuis(i0, 'GET').length === lectures) && Date.now() < fin) await p.waitForTimeout(20);
      ok(leves === avant + 1 && depuis(i0, 'GET').length > lectures, 'levé lancé pendant le contrôle : la carte est relue');
    };
    // La page se redessine après la dernière des quatre lectures : on attend la fin du réseau, puis le rendu.
    const lue = p.waitForResponse((r) => r.request().method() === 'GET' && /\/tropo\/epn$/.test(new URL(r.url()).pathname));
    await lancerLeve();
    await lue;
    await p.waitForTimeout(500);
    ok(await bouton('Contrôle en cours…').count() === 1 && await bouton('Contrôle en cours…').isDisabled(), 'carte relue pendant un contrôle : il est toujours « en cours »');
    ok(await bloc().locator('#au-epn-d').inputValue() === '2026-12-03', 'carte relue pendant un contrôle : le jour choisi est gardé');
    ok(await bouton('Choisir cette station').isDisabled(), 'contrôle en cours : la station ne peut pas être changée');
    await bloc().locator('[data-epn-controler]').evaluate((b) => { b.disabled = false; b.click(); });
    await bloc().locator('[data-epn-station]').evaluate((b) => { b.disabled = false; b.click(); });
    await p.waitForTimeout(300);
    ok(depuis(i0, 'POST').length === 1 && depuis(i0, 'PUT').length === 0, `carte relue pendant un contrôle : un seul POST, aucun PUT (${depuis(i0, 'POST').length} et ${depuis(i0, 'PUT').length})`);
    // Une lecture partie avant la fin du contrôle et arrivée après : le résultat neuf reste à l'écran.
    epn.porteLecture = pLecture;
    await lancerLeve();
    epn.porte = null;
    pControle.ouvrir();
    await p.waitForFunction(() => /Contrôle fait : 24 époques comparées\./.test((document.getElementById('vb-annonce') || {}).innerText || ''));
    pLecture.ouvrir();
    await bloc().locator('[data-epn-controler]').waitFor();
    ok((await texteBloc()).includes('Jour comparé (UTC) 2026-12-03'), 'lecture en retard : elle n\'efface pas le résultat du contrôle');
    ok(await bouton('Contrôler').isEnabled() && await bouton('Choisir cette station').isEnabled(), 'contrôle fini après relecture : les deux boutons sont rendus');
    await p.unroute(LEVES);

    // ---- 5. Refus du hub : dit en clair, un seul POST, bouton rendu.
    epn.controle = { status: 502, json: { error: 'produit injoignable (délai, adresse, ou fichier de plus de 32 Mio)', code: 'upstream_unavailable', retryable: true } };
    i0 = epn.demandes.length;
    await bouton('Contrôler').click();
    await attendreBloc('Le hub a refusé : fichier injoignable (délai, adresse, ou fichier de plus de 32 Mio)');
    t = await texteBloc();
    ok(depuis(i0, 'POST').length === 1 && !/produit/.test(t), 'refus du hub : affiché dans le bloc, un seul POST, sans le mot « produit »');
    ok(await bouton('Contrôler').isEnabled() && t.includes('Jour comparé (UTC) 2026-12-03'), 'refus du hub : bouton rendu, dernier résultat gardé à l\'écran');

    if (a.faux) {
      // ---- 6. Opérateur : il voit, sans rien pouvoir changer. Propriétaire : rien n'est lu ni montré.
      etat.role = 'operator';
      i0 = epn.demandes.length;
      await ouvrir();
      await attendreBloc('Jour comparé (UTC) 2026-12-03');
      t = await texteBloc();
      ok(t.includes('Station de référence ZIMM00CHE') && t.includes('Seul un administrateur peut changer ces réglages.'), 'opérateur : station et résultat visibles, raison dite');
      ok(await bloc().getByRole('button').count() === 0 && await bloc().locator('input').count() === 0, 'opérateur : aucun bouton ni champ');
      ok(depuis(i0, 'PUT').length + depuis(i0, 'POST').length === 0, 'opérateur : aucune écriture');
      etat.role = 'owner';
      i0 = epn.demandes.length;
      await ouvrir();
      await vis().locator('main').getByText('Aucune adoption PPP.').waitFor();
      ok(await bloc().count() === 0 && epn.demandes.length === i0, 'propriétaire : bloc absent, aucune requête EPN');
      etat.role = 'admin';
    }

    if (a.faux) {
      // ---- Données RINEX : le refus d'un téléchargement montre la raison du hub ; sans elle, le code HTTP.
      const refus = { statut: 503, corps: { code: 'rinex_busy', error: 'un autre RINEX est en préparation : réessayer dans une minute' } };
      await p.route(/\/api\/v1\/bases\/[^/]+\/rinex\?/, (r) => {
        if (new URL(r.request().url()).searchParams.get('kind') === 'receipt') {
          return r.fulfill({ json: { epochs: 120, expected_epochs: 120, coverage_pct: 100, files: { obs: { name: 'essai_MO.rnx.gz' }, nav: { name: 'essai_MN.rnx.gz' } } } });
        }
        return r.fulfill(refus.corps ? { status: refus.statut, json: refus.corps } : { status: refus.statut, body: 'Bad Gateway' });
      });
      await ouvrir();
      await vis().locator('#au-rnx-d').fill('2026-12-01T10:00');
      await vis().locator('[data-rnx]').click();
      await vis().locator('[data-rnx-dl="obs"]').click();
      await p.getByText('Le hub a refusé : un autre RINEX est en préparation : réessayer dans une minute').first().waitFor();
      ok(true, 'RINEX : le refus d\'un téléchargement dit la raison donnée par le hub');
      Object.assign(refus, { statut: 502, corps: null });
      await vis().locator('[data-rnx-dl="nav"]').click();
      await p.getByText('HTTP 502').first().waitFor();
      ok(true, 'RINEX : sans raison du hub, le code HTTP est affiché');
    }

    // ---- 7. Hub sans ces routes (404) : le bloc n'est pas affiché, le reste de la fiche si.
    epn.absent = true;
    i0 = epn.demandes.length;
    await ouvrir();
    // Le bloc dit « … » tant que la réponse n'est pas là, puis disparaît.
    await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) main [data-epn]'));
    ok(depuis(i0, 'GET').length >= 1 && await vis().locator('main').getByText('Données RINEX').count() === 1, 'routes absentes : bloc non affiché une fois la réponse 404 lue, le reste de la fiche est là');

    assert.deepEqual(erreurs, [], 'aucune erreur de script, sortie ou écriture inattendue');
    console.log(`fiche de la base, comparaison EPN (${a.faux ? 'sans hub' : 'vrai hub'}) : OK (${n} contrôles)`);
  } finally {
    if (nav) await nav.close();
    if (srv) await srv.fermer();
  }
})().catch((e) => { console.error('ÉCHEC : ' + (e && e.message ? e.message : e)); process.exit(1); });
