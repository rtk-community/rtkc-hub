// SPDX-License-Identifier: AGPL-3.0-or-later
// Accord du propriétaire pour la météo (Open-Meteo), dans Chromium, aux deux endroits où il passe :
//   - page Bases (/vigie/bases.html) : bandeau « La météo est proposée pour vos N bases. », puis le dialogue
//     qui montre les cases rendues par le hub, puis un PUT …/meteo/accord par base ;
//   - fiche d'une base (/vigie/base.html#CODE/acces), rangée « Météo de cette base ».
// Contrôlé ici :
//   - bandeau absent si la source est éteinte, si tout est accordé, si la source n'est pas Open-Meteo, si le
//     compte n'a aucune base (la route n'est alors pas lue) ou si le hub n'a pas la route (404) ;
//   - « Annuler » n'envoie rien ; N bases = N PUT, un par base ; un refus au milieu arrête l'envoi et le dit ;
//     fermer le dialogue pendant l'envoi arrête la suite ;
//   - fiche : le propriétaire donne et retire ; l'administrateur peut retirer, pas donner ; l'opérateur voit ;
//     base sans propriétaire, sans position, distante, hub sans la route, source éteinte ;
//   - pour l'accord, aucune valeur météo montrée, donc aucune mention d'origine ; aucune lecture de
//     GET …/bases/{mp}/meteo (elle ferait un appel sortant) ni d'aucune route des rovers ; français, anglais,
//     téléphone, Verdana ;
//   - fiche, onglet « Qualité », équipe seulement : dernière analyse, âge, courbes de sept jours, pression ramenée
//     à l'antenne ou raison du refus, mention d'origine ; une phrase et aucun chiffre sans accord ou sans valeur ;
//     rien si la source est éteinte ; l'âge avance et une valeur périmée est dite telle sur une fiche inchangée ;
//     une lecture par heure au plus sans valeur courante (horloge simulée) ; lecture en échec dite ; une seule lecture par ouverture ; un propriétaire ne lit jamais les valeurs.
// Aucun service n'est contacté : toute adresse autre que 127.0.0.1 est refusée.
// Deux façons de le lancer :
//   node scripts/test-hub-vigie-base-meteo.cjs --faux c/rtkc-hub/vigie c/rtkc-hub/build/gen/vigie
//     sans hub : vrais fichiers de Vigie, données fabriquées, tous les cas ;
//   node scripts/test-hub-vigie-base-meteo.cjs --hub http://127.0.0.1:PORT --utilisateur NOM --mdp MDP --bases A,B,C
//     contre le vrai hub C (lancé par c/rtkc-hub/tools/essai_vigie_ui.py) : le compte possède exactement ces
//     bases, sans accord, et la source est allumée ; il donne l'accord aux N bases, puis en retire et redonne un.
//   node scripts/test-hub-vigie-base-meteo.cjs --hub http://127.0.0.1:PORT --utilisateur NOM --mdp MDP --bases A,B --valeurs oui
//     contre le vrai hub C, compte de l'équipe : A a un accord et une valeur (991,0 hPa, 7,3 °C), B n'a pas d'accord.
// CAPTURE=DOSSIER : garde des images à 390 px et à 1440 px.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const attribution = require('./vigie-attribution-meteo.cjs');
const { URL_HUB, mention } = require('./vigie-meteo-inclus.cjs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};

function args() {
  const v = process.argv.slice(2), a = {};
  if (v[0] === '--faux' && v.length === 3) return { faux: [path.resolve(v[1]), path.resolve(v[2])] };
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.utilisateur || !a.bases || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-base-meteo.cjs --hub http://127.0.0.1:PORT --utilisateur NOM --mdp MDP --bases A,B,C\n' +
      '     ou : node scripts/test-hub-vigie-base-meteo.cjs --faux DOSSIER_VIGIE DOSSIER_PAGES_JS');
    process.exit(2);
  }
  return a;
}

let n = 0;
function ok(cond, quoi) { n++; assert(cond, quoi); console.log('ok    ' + quoi); }
function eq(vu, voulu, quoi) { n++; assert.deepEqual(vu, voulu, quoi); console.log('ok    ' + quoi); }

const SUITE = 'Jamais la position exacte, jamais la hauteur, jamais votre nom ni celui de la base. Open-Meteo voit l’adresse du hub et garde ses journaux 90 jours. ' +
  'Vous pouvez retirer l’accord à tout moment : les valeurs gardées pour cette case sont alors effacées, sauf si une autre base de la même case a donné son accord.';

// Faux hub : mêmes règles que le serveur (propriétaire donne et retire, administrateur retire).
const COMPTES = { owner: { id: 2, username: 'dupont' }, admin: { id: 1, username: 'essai' }, operator: { id: 3, username: 'oper' } };
function etatNeuf() {
  return { role: 'owner', source: 'open-meteo', allume: true, absent: false, grille: 0.1, refus: null, porte: null, porteLecture: null,
    bases: {
      AAA1: { owner: 2, lat: 48.8566, lon: 2.3522, cell: { lat: 48.9, lon: 2.4 }, consent: false },
      AAA2: { owner: 2, lat: 43.2965, lon: 5.3698, cell: { lat: 43.3, lon: 5.4 }, consent: false },
      AAA3: { owner: 2, lat: 45.0, lon: -0.31, cell: { lat: 45, lon: -0.3 }, consent: false },
      AUTR: { owner: 9, lat: 50.1, lon: 3.1, cell: { lat: 50.1, lon: 3.1 }, consent: false },
      SANS: { owner: null, lat: 50.1, lon: 3.1, cell: { lat: 50.1, lon: 3.1 }, consent: false },
      DIST: { owner: 2, lat: 50.1, lon: 3.1, origin: 'remote', cell: null, consent: false }
    } };
}
function reponse(etat, m, chemin, corps) {
  const moi = COMPTES[etat.role], c = /^\/api\/v1\/bases\/([^/]+)(\/.*)?$/.exec(chemin);
  const fiche = (mp) => { const b = etat.bases[mp]; return { mountpoint: mp, identifier: 'Essai ' + mp, state: b.state || 'active', origin: b.origin || 'local', owner_id: b.owner, created_at: '2025-03-01T10:00:00Z',
    clients_now: 0, qc_enabled: true, lat: b.lat, lon: b.lon, ref_x: null, ref_y: null, ref_z: null }; };
  if (c && c[2] === '/meteo' && m === 'GET') {
    if (etat.role === 'owner') return { status: 403, json: { error: 'forbidden', code: 'forbidden' } };
    if (etat.valeursEchec) return { status: 500, json: { error: 'erreur interne', code: 'internal' } };
    return etat.valeurs ? { json: etat.valeurs } : { status: 404, json: { error: 'not found', code: 'not_found' } };
  }
  if (chemin === '/api/v1/meteo/sources/status' && m === 'GET' && etat.etatSource) return { json: { enabled: true, module: 'open-meteo', modules: [{ id: 'autre', state: 'inactif' }, { id: 'open-meteo', active: true, state: etat.etatSource }] } };
  const visibles = Object.keys(etat.bases).filter((mp) => etat.role !== 'owner' || etat.bases[mp].owner === moi.id);
  if (c && c[2] === '/meteo/accord') {
    const b = etat.bases[c[1]], mienne = b && b.owner === moi.id;
    if (etat.absent || !b || b.origin === 'remote') return { status: 404, json: { error: 'not found', code: 'not_found' } };
    if (m === 'GET') {
      if (!mienne && etat.role === 'owner') return { status: 403, json: { error: 'forbidden', code: 'forbidden' } };
      return { json: { mountpoint: c[1], enabled: b.consent, local: !!etat.local, consent_required: !etat.local, available: etat.allume, reason: null, can_give: mienne && !b.consent,
        can_withdraw: b.consent && (mienne || etat.role === 'admin'), has_owner: b.owner !== null, cell: b.cell, grid_deg: etat.grille, source: etat.source, attribution: null } };
    }
    if (etat.refus === c[1] || !(mienne || (!corps.enabled && etat.role === 'admin'))) return { status: 403, json: { error: 'accès refusé', code: 'forbidden' } };
    b.consent = corps.enabled;
    return { json: { mountpoint: c[1], enabled: corps.enabled } };
  }
  if (m !== 'GET') return null;
  if (chemin === '/api/v1/meteo/accord/mes-bases') {
    if (etat.absent) return { status: 404, json: {} };
    const miennes = Object.keys(etat.bases).filter((mp) => etat.bases[mp].owner === moi.id && etat.bases[mp].origin !== 'remote');
    return { json: { enabled: etat.allume, local: !!etat.local, consent_required: !etat.local, bases: miennes.map((mp) => ({ mountpoint: mp, consent: etat.bases[mp].consent, cell: etat.bases[mp].cell })),
      without_consent: miennes.filter((mp) => !etat.bases[mp].consent).length, grid_deg: etat.grille, source: etat.source } };
  }
  if (c && !c[2]) return visibles.includes(c[1]) ? { json: fiche(c[1]) } : { status: 404, json: {} };
  if (c && c[2] === '/receivers') return { json: { receivers: [] } };
  const FIXES = { '/api/v1/me': { ...moi, role: etat.role, auth: 'session' }, '/api/v1/branding/name': { name: 'Essai' }, '/api/v1/branding': { tagline: '' },
    '/api/v1/demo/settings': { enabled: false }, '/api/v1/overview': { bases: {}, alerts_open: {}, alerts_unacked: {} },
    '/api/v1/bases': { items: visibles.map(fiche) }, '/api/v1/bases-live': { caster_up: true, items: visibles.map((mp) => ({ mountpoint: mp, live: true })) },
    '/api/v1/bases-extras': { items: visibles.map((mp) => ({ mountpoint: mp, country: { id: 'FRA', name: 'France' } })) },
    '/api/v1/users': [{ id: 1, username: 'essai' }, { id: 2, username: 'dupont' }], '/api/v1/monitoring': [], '/api/v1/sessions': [] };
  return FIXES[chemin] === undefined ? { status: 404, json: {} } : { json: FIXES[chemin] };
}

(async () => {
  const a = args();
  let etat = etatNeuf(), srv = null, nav = null;
  const erreurs = [], demandes = [];
  try {
    if (a.faux) srv = await require('./vigie-bases-faux-hub.cjs').demarrer(a.faux[0], a.faux[1]);
    const HUB = a.faux ? srv.url : a.hub.replace(/\/$/, '');
    nav = await chromium.launch(OPTIONS_NAVIGATEUR);
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', serviceWorkers: 'block' });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url()), m = req.method();
      if (url.hostname !== '127.0.0.1') { erreurs.push('sortie refusée : ' + url.hostname); return r.abort(); }
      const api = url.pathname.startsWith('/api/');
      if (api) demandes.push({ m, chemin: url.pathname, corps: req.postData() });
      if (!a.faux || !api) return r.continue();
      if (m === 'PUT' && etat.porte) await etat.porte.promesse;
      if (etat.porteLecture && url.pathname === '/api/v1/meteo/accord/mes-bases') await etat.porteLecture;
      const x = reponse(etat, m, url.pathname, req.postData() ? JSON.parse(req.postData()) : null);
      if (!x) { erreurs.push('écriture inattendue : ' + m + ' ' + url.pathname); return r.abort(); }
      return r.fulfill(x);
    });
    const p = await ctx.newPage();
    p.setDefaultTimeout(15000);
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) erreurs.push(m.text()); });
    p.on('pageerror', (e) => erreurs.push('erreur de script : ' + e.message));
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const bandeau = () => vis().locator('main [data-bandeau-meteo]'), dlg = () => vis().locator('.dlg'), bloc = () => vis().locator('main [data-meteo-base]');
    const texte = async (l) => (await l.innerText()).replace(/\s+/g, ' ').trim();
    const annonce = (t) => p.waitForFunction((x) => ((document.getElementById('vb-annonce') || {}).innerText || '').includes(x), t);
    const attendreBloc = (t) => p.waitForFunction((x) => {
      const b = document.querySelector('[data-lang]:not([hidden]) main [data-meteo-base]');
      return !!b && b.innerText.replace(/\s+/g, ' ').includes(x);
    }, t);
    const puts = (i) => demandes.slice(i).filter((d) => d.m !== 'GET').map((d) => `${d.m} ${d.chemin} ${d.corps}`);
    const put = (mp, on) => `PUT /api/v1/bases/${mp}/meteo/accord {"enabled":${on}}`;
    const ouvrirBases = async () => { await p.goto('about:blank'); await p.goto(HUB + '/vigie/bases.html', { waitUntil: 'networkidle' }); await vis().locator('main .ph h1').waitFor(); };
    const ouvrirFiche = async (mp) => { await p.goto('about:blank'); await p.goto(`${HUB}/vigie/base.html#${mp}/acces`, { waitUntil: 'networkidle' }); await vis().locator('main').getByText('Adresse VPN').first().waitFor(); };
    const image = async (l, nom) => { if (process.env.CAPTURE) await l.screenshot({ path: path.join(process.env.CAPTURE, nom + '.png') }); };
    const bouton = (l, nom) => l.getByRole('button', { name: nom, exact: true });
    const inter = () => bloc().getByRole('switch', { name: 'J’accepte que le hub demande la météo de la zone de cette base', exact: true });
    // Tous les accords donnés d'un coup, depuis la page Bases : deux clics. `cases` : lignes attendues.
    const donnerTout = async (mps, cases) => {
      await ouvrirBases();
      eq(await texte(bandeau().locator('p')), `La météo est proposée pour vos ${mps.length} bases.`, 'bandeau : « La météo est proposée pour vos N bases. »');
      let i0 = demandes.length;
      await bouton(bandeau(), 'Voir et décider').click();
      const t = await texte(dlg());
      eq((await dlg().locator('[data-points-meteo] li').allInnerTexts()).map((x) => x.replace(/\s+/g, ' ')), cases, 'dialogue : les cases rendues par le hub, base par base');
      ok(t.includes('le centre d’une case de 0,1° (environ 11 km), qui peut contenir plusieurs bases.') && t.includes(SUITE), 'dialogue : texte exact (case de 0,1°, ce qui n\'est jamais envoyé, 90 jours, retrait)');
      await bouton(dlg(), 'Annuler').click();
      eq([await dlg().count(), puts(i0)], [0, []], '« Annuler » : dialogue fermé, rien n\'est envoyé');
      i0 = demandes.length;
      await bouton(bandeau(), 'Voir et décider').click();
      await image(dlg(), 'accord-dialogue-1440');
      await bouton(dlg(), `Donner l’accord pour mes ${mps.length} bases`).click();
      await annonce(`Accord donné pour ${mps.length} bases.`);
      eq(puts(i0), mps.map((mp) => put(mp, true)), `accord donné : ${mps.length} PUT, un par base, et rien d'autre`);
      await bandeau().waitFor({ state: 'detached' });
      ok(true, 'tout est accordé : le bandeau disparaît sans recharger la page');
    };

    // ---- Fiche, onglet « Qualité » : valeurs du modèle.
    const carte = () => vis().locator('main [data-meteo-valeurs]');
    const lecturesValeurs = (i) => demandes.slice(i).filter((d) => /\/bases\/[^/]+\/meteo$/.test(d.chemin)).length;
    const qualite = async (mp) => { const i = demandes.length; await p.goto('about:blank'); await p.goto(`${HUB}/vigie/base.html#${mp}`, { waitUntil: 'networkidle' }); await vis().locator('main h1').waitFor(); return i; };
    const trace = (cle) => carte().locator(`path[data-serie="${cle}"]`).getAttribute('d');
    const MODIFIEE = 'pression modifiée par le hub : ramenée à l’altitude de l’antenne';
    const LIMITE = 'Valeurs réservées à l’équipe du hub : le propriétaire de la base voit son accord, pas les valeurs. Ouvrir cette fiche peut faire partir un appel vers Open-Meteo, compté dans les appels du jour.';
    async function valeursFaux() {
      const s0 = () => Math.floor(Date.now() / 1000);
      // Valeurs à `h` heures d'ici : pression, température, qualité donnée par le hub.
      const obs = (h, pr, tc, q = 0) => ({ source: 'open-meteo', kind: 'analyse', t_valid: s0() - Math.round(h * 3600), t_fetch: s0(), age_s: Math.round(h * 3600), p_hpa: pr, t_c: tc, rh_pct: 81, h_ref_m: 38, quality: q, pressure_derived: true });
      const doc = (series, plus) => ({ enabled: true, mountpoint: 'AAA1', consent: true, module: 'open-meteo', max_age_s: 10800, cell: { lat: 48.9, lon: 2.4, grid_deg: 0.1 }, latest: null, series, note: '', reason: null, ...plus });
      const refus = (etatP, plafond) => ({ status: 'refusee', pressure: { corrigee: false, etat: etatP }, setting: { ecart_max_m: plafond, methode: 'auto' } });
      const utc = (s) => { const x = new Date(s * 1000).toISOString(); return `${x.slice(8, 10)}/${x.slice(5, 7)} ${x.slice(11, 16)} UTC`; };
      const equipe = (v) => { etat = etatNeuf(); etat.role = 'operator'; etat.bases.AAA1.consent = true; etat.valeurs = v; };
      const suite = () => [obs(160, 1002.1, 1.5), obs(157, 1004, 2), obs(154, 1006.5, 3), obs(30, 1019.9, 12.4), obs(27, 990, 40, 2), obs(3, 1012, 8), obs(0.67, 1013.2, 7.4)];
      const serie = suite(), der = serie[6];

      equipe(doc(serie, { latest: { ...der, altitude: refus('ecart_trop_grand', 0) } }));
      let i0 = await qualite('AAA1');
      await carte().waitFor();
      let t = await texte(carte());
      ok(t.startsWith('Météo de cette base 7 jours') && t.includes(`Dernière analyse ${utc(der.t_valid)} (il y a 40 min)`), 'valeurs : dernière analyse en UTC, comme la page Météo, avec son âge');
      ok(t.includes('Pression du modèle 1 013,2 hPa') && t.includes('Température du modèle 7,4 °C') && t.includes('Humidité du modèle 81 %'), 'valeurs : pression, température, humidité du modèle');
      ok(t.includes('Pression non ramenée à l’antenne : le plafond d’écart d’altitude est à 0.') && !t.includes('à l’altitude de l’antenne'), 'plafond à 0 : valeur brute, et la raison');
      ok(t.includes(LIMITE), 'la limite est dite : valeurs pour l\'équipe, un appel possible à l\'ouverture');
      await attribution.presente(carte(), 'valeur brute', null);
      const noms = () => carte().locator('svg[role=img]').evaluateAll((l) => l.map((e) => e.getAttribute('aria-label')));
      const attendus = ['Pression du modèle sur 7 jours, de 1 002,1 à 1 019,9 hPa', 'Température du modèle sur 7 jours, de 1,5 à 12,4 °C'];
      const net = (l) => l.map((x) => x.replace(/\s/g, ' '));
      eq(net(await noms()), attendus, 'courbes : une par grandeur, bornes dites, valeur rejetée par le hub laissée de côté');
      const d1 = [await trace('p'), await trace('c')];
      eq([d1[0].match(/M/g).length, d1[0].match(/L/g).length], [3, 3], 'courbe : coupée quand plus de 6 heures séparent deux valeurs');
      eq((await carte().locator('path[data-points="p"]').getAttribute('d')).match(/M/g).length, 1, 'valeur isolée : un point visible');
      eq(await carte().locator('svg[role=img]').first().evaluate((e) => getComputedStyle(e).overflow), 'visible', 'valeur au bord du dessin : point entier, pas rogné');
      // Même fiche redessinée (autre onglet puis retour, puis relecture demandée) : même texte, même tracé, aucune lecture de plus.
      const onglet = (nom) => vis().locator('main nav').getByRole('link', { name: nom }).click();
      await onglet('Historique');
      eq(await carte().count(), 0, 'autre onglet : la carte n\'y est pas');
      await onglet('Qualité');
      await carte().waitFor();
      await p.evaluate(() => Vigie.rafraichir());
      await p.waitForLoadState('networkidle');
      eq([net(await noms()), [await trace('p'), await trace('c')]], [attendus, d1], 'courbe redessinée au même texte et au même tracé');
      eq(lecturesValeurs(i0), 1, 'une seule lecture des valeurs par ouverture, malgré le changement d\'onglet et la relecture');
      eq(demandes.slice(i0).filter((d) => d.m !== 'GET'), [], 'lire les valeurs n\'écrit rien');
      const tel = async (l) => { await p.setViewportSize({ width: l, height: 900 }); await p.waitForTimeout(400); await carte().waitFor();
        ok(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth) && /^Verdana/.test(await carte().locator('p').first().evaluate((e) => getComputedStyle(e).fontFamily)), `${l} px : rien ne dépasse, Verdana`);
        await image(carte(), 'valeurs-' + l); };
      await tel(1440); await tel(390);
      await p.setViewportSize({ width: 1440, height: 900 });

      // Pression ramenée à l'antenne : les deux valeurs, et la mention de modification.
      const corrige = { status: 'corrigee', pressure: { corrigee: true, etat: 'ok' }, setting: { ecart_max_m: 150 }, corrected: { p_hpa: 1007.6, t_c: 7.1, rh_pct: null, h_ref_m: 85 } };
      equipe(doc(suite(), { latest: { ...der, altitude: corrige }, cell: { lat: 48.86, lon: 2.35, grid_deg: 0.1 } }));
      await qualite('AAA1');
      await carte().waitFor();
      t = await texte(carte());
      ok(t.includes('Pression à l’altitude de l’antenne 1 007,6 hPa') && t.includes('Pression du modèle 1 013,2 hPa') && !t.includes('non ramenée'), 'correction réglée : pression à l\'antenne, et celle du modèle');
      await attribution.presente(carte(), 'pression ramenée à l\'antenne', MODIFIEE);
      await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
      await qualite('AAA1');
      await carte().waitFor();
      t = await texte(carte());
      ok(t.startsWith('Weather for this base 7 days') && /Latest analysis .*\(40 min ago\)/.test(t) && t.includes('pressure modified by the hub'), 'anglais : titre, âge, mention de modification');
      await p.evaluate(() => localStorage.clear());
      for (const [alt, phrase] of [[refus('ecart_trop_grand', 150), 'l’écart d’altitude dépasse le plafond réglé (150 m).'], [refus('geoide', 0), 'le géoïde est éteint ou indisponible pour cette base.'],
        [refus('relief_non_installe', 0), 'l’altitude du modèle n’est pas connue'], [{ status: 'hauteur_base_inconnue' }, 'la hauteur de la base n’est pas connue.']]) {
        equipe(doc(suite(), { latest: { ...der, altitude: alt } }));
        await qualite('AAA1');
        await carte().waitFor();
        ok((await texte(carte())).includes('Pression non ramenée à l’antenne : ' + phrase), 'pression non ramenée, raison : ' + phrase);
      }
      equipe(doc([obs(1, 1013.2, null)], { latest: { ...obs(1, 1013.2, null), altitude: refus('geoide', 0) }, cell: { lat: 48.86, lon: 2.35, grid_deg: 0.01 } }));
      await qualite('AAA1');
      await carte().waitFor();
      t = await texte(carte());
      ok(t.includes('Température du modèle non fourni par ce modèle') && await carte().locator('path[data-serie="c"]').count() === 0 && t.includes('par case d’environ 1,1 km'), 'grandeur absente : dite, sans courbe ; la mention dit la vraie taille de la case');

      // Sans valeur courante.
      equipe(doc([obs(20, 1009, 5), obs(5.17, 1010, 6)], { reason: 'valeur plus vieille que l\'âge maximal' }));
      await qualite('AAA1');
      await carte().waitFor();
      t = await texte(carte());
      ok(t.includes('Dernière analyse trop ancienne (5 h 10).') && !t.includes('Pression du modèle 1') && await carte().locator('path[data-serie="p"]').count() === 1, 'valeur trop ancienne : dite, aucune valeur courante, la courbe reste');
      await attribution.presente(carte(), 'valeur ancienne, courbe montrée', null);
      const phraseSeule = async (v, mp, phrase, quoi, source) => {
        equipe({ ...v, mountpoint: mp });
        etat.etatSource = source;
        const i = await qualite(mp);
        await carte().waitFor();
        const x = (await texte(carte())).replace('7 jours', '');
        ok(x.includes(phrase) && !/\d/.test(x) && await carte().locator('svg[role=img]').count() === 0, quoi);
        await attribution.absente(carte(), quoi);
        eq(lecturesValeurs(i), 1, quoi + ' : une lecture');
      };
      await phraseSeule(doc([], { reason: 'aucune valeur reçue' }), 'AAA1', 'Aucune valeur encore. La première arrive au prochain relevé.', 'série vide, source pas encore lue : la phrase, aucun chiffre', 'en_attente');
      for (const [source, phrase] of [['quota', ' : le quota d’appels du jour est atteint.'], ['limite', ' : Open-Meteo demande au hub d’attendre.'], ['panne', ' : Open-Meteo ne répond pas.'],
        ['suspendue', ' : Open-Meteo a refusé le hub, les appels sont arrêtés.'], ['rejet_source', ' : Open-Meteo refuse la demande (modèle, variable ou position).'], [undefined, '.']]) {
        await phraseSeule(doc([], { reason: 'aucune valeur reçue' }), 'AAA1', 'Aucune valeur encore' + phrase, `série vide, source « ${source || 'état non lu'} » : la raison, aucun chiffre`, source);
        ok(!(await texte(carte())).includes('prochain relevé'), `source « ${source || 'état non lu'} » : aucune promesse d'une valeur au prochain relevé`);
      }
      await phraseSeule(doc([], { consent: false, cell: null }), 'AAA1', 'Le propriétaire n’a pas donné son accord.', 'sans accord : la phrase, aucun chiffre');
      await phraseSeule(doc([], { consent: false, cell: null }), 'SANS', 'Cette base n’a pas de propriétaire : personne ne peut donner l’accord.', 'sans propriétaire : la phrase, aucun chiffre');
      await phraseSeule(doc([], { cell: null, reason: 'position de la base inconnue' }), 'AAA1', 'La base n’a pas de position enregistrée.', 'sans position : la phrase, aucun chiffre');
      await phraseSeule(doc([], { reason: 'adresse du module non réglée' }), 'AAA1', 'Aucune adresse réglée : Open-Meteo n’est pas prêt.', 'sans adresse : la phrase, aucun chiffre');

      // Rien du tout : source éteinte (état d'origine), autre source, hub sans la route.
      for (const [v, quoi] of [[doc([], { enabled: false, module: '' }), 'source éteinte (état d\'origine)'], [doc(suite(), { module: 'autre', latest: der }), 'autre source : la mention d\'origine serait fausse'], [null, 'hub sans la route (404)']]) {
        equipe(v);
        const i = await qualite('AAA1');
        eq([await carte().count(), lecturesValeurs(i)], [0, 1], 'aucune carte : ' + quoi);
      }
      equipe(doc(suite(), { latest: der }));
      i0 = await qualite('DIST');
      eq([await carte().count(), lecturesValeurs(i0)], [0, 0], 'base distante : valeurs ni lues ni montrées');
      equipe(doc(suite(), { latest: der }));
      etat.bases.AAA1.state = 'archived';
      i0 = await qualite('AAA1');
      eq([await carte().count(), lecturesValeurs(i0)], [0, 0], 'base archivée : valeurs ni lues ni montrées');
      // Analyse datée de 5 minutes en avance (le hub en tolère 10) : chiffres et point de la courbe.
      const futur = obs(-1 / 12, 1013.2, 7.4);
      equipe(doc([futur], { latest: futur }));
      await qualite('AAA1');
      await carte().waitFor();
      ok((await texte(carte())).includes('Pression du modèle 1 013,2 hPa') && /^M1000\.0 /.test(await trace('p')) && /^M1000\.0 /.test(await trace('c')), 'analyse datée de 5 minutes en avance : chiffres, et point au bord droit des deux courbes');
      // Lecture en échec : dite, sans chiffre ; onglet « Accès », puis retour : pas de lecture de plus avant 5 minutes.
      equipe(null);
      etat.valeursEchec = true;
      i0 = await qualite('AAA1');
      await carte().waitFor();
      const ECHEC = 'Valeurs non lues : le hub n’a pas pu répondre. Nouvel essai dans quelques minutes.';
      ok((await texte(carte())) === 'Météo de cette base ' + ECHEC, 'lecture en échec : la carte le dit, sans chiffre');
      await attribution.absente(carte(), 'lecture en échec');
      eq(lecturesValeurs(i0), 1, 'lecture en échec : une lecture, pas de nouvel essai immédiat');
      // Accord retiré depuis un autre poste, après l'ouverture : l'onglet « Accès », lu pour la première fois, le voit.
      const attendreCarte = (re) => p.waitForFunction((x) => new RegExp(x).test(((document.querySelector('[data-lang]:not([hidden]) main [data-meteo-valeurs]') || {}).innerText || '').replace(/\s+/g, ' ')), re);
      equipe(doc(suite(), { latest: der }));
      await qualite('AAA1');
      await carte().waitFor();
      etat.bases.AAA1.consent = false; etat.valeurs = doc([], { consent: false, cell: null });
      await onglet('Réglages et accès');
      await attendreBloc('Le propriétaire n’a pas donné son accord.');
      await onglet('Qualité');
      await attendreCarte('n’a pas donné son accord');
      ok(!(await texte(carte())).includes('hPa'), 'accord retiré depuis un autre poste : les deux onglets disent la même chose, plus aucune valeur');
      // Accord retiré dans la fiche : les valeurs déjà lues disparaissent, l'onglet « Qualité » relit le hub.
      equipe(doc(suite(), { latest: der }));
      etat.role = 'admin';
      await qualite('AAA1');
      await carte().waitFor();
      await onglet('Réglages et accès');
      await attendreBloc('Accord donné');
      etat.valeurs = doc([], { consent: false, cell: null });
      await bouton(bloc(), 'Retirer l’accord').click();
      await bouton(dlg(), 'Retirer l’accord').click();
      await attendreBloc('Le propriétaire n’a pas donné son accord.');
      await onglet('Qualité');
      await p.waitForFunction(() => /n’a pas donné son accord/.test((document.querySelector('[data-lang]:not([hidden]) main [data-meteo-valeurs]') || {}).innerText || ''));
      await attribution.absente(carte(), 'accord retiré : plus aucune valeur à l\'écran');
      // Propriétaire : il voit son accord, il est prévenu, et ses valeurs ne sont jamais demandées.
      etat = etatNeuf(); etat.bases.AAA1.consent = true; etat.valeurs = doc(suite(), { latest: der });
      i0 = await qualite('AAA1');
      const cartes = await carte().count();
      await onglet('Réglages et accès');
      await attendreBloc('Les valeurs reçues sont réservées à l’équipe du hub : vous voyez votre accord, pas les valeurs.');
      eq([cartes, lecturesValeurs(i0)], [0, 0], 'propriétaire : valeurs ni lues ni montrées, et la fiche le dit');

      // Serveur météo inclus dans le hub : les valeurs sont là sans accord ni démarche, et la fiche dit qu'aucune position n'est envoyée.
      const LOCALE = 'Valeurs réservées à l’équipe du hub. Elles viennent du serveur météo du hub : aucune position n’est envoyée.';
      equipe(doc(suite(), { consent: false, consent_required: false, latest: der, attribution: mention(URL_HUB) }));
      etat.local = true; etat.bases.AAA1.consent = false;
      await qualite('AAA1');
      await carte().waitFor();
      t = await texte(carte());
      ok(t.includes('Pression du modèle 1 013,2 hPa') && t.includes(LOCALE) && !/accord|appels du jour/.test(t), 'serveur inclus : valeurs montrées sans accord, sans appel compté, et ce qui sort est dit');
      await attribution.presente(carte(), 'serveur inclus', null, true);
      await image(carte(), 'valeurs-locales-1440');
      await onglet('Réglages et accès');
      await attendreBloc('La météo de cette base vient du serveur inclus dans le hub : aucune position n’est envoyée, aucun accord n’est demandé.');
      eq(await bloc().locator('button').count(), 0, 'serveur inclus, « Réglages et accès » : aucun interrupteur d\'accord');
      equipe(doc(suite(), { consent: false, latest: der }));
      etat.bases.AAA1.consent = false;
      await qualite('AAA1');
      await carte().waitFor();
      ok(!(await texte(carte())).includes('hPa'), 'contre-épreuve : même réponse avec un service extérieur (accord exigé), aucune valeur montrée');
      equipe(doc([], { consent: false, consent_required: false })); etat.local = true; etat.bases.AAA1.consent = false; etat.etatSource = 'panne';
      await qualite('AAA1');
      await attendreCarte('le serveur météo ne répond pas. Nouvel essai automatique.');
      ok(!/accord/.test(await texte(carte())), 'serveur inclus injoignable : dit en une phrase, sans parler d\'accord');
      etat = etatNeuf(); etat.local = true;
      await ouvrirBases();
      eq(await bandeau().count(), 0, 'serveur inclus, propriétaire : la page Bases ne propose aucun accord');

      // Horloge simulée, fiche dont aucune donnée ne change : la carte vit par sa propre minuterie.
      await p.clock.install();
      const passer = async (min) => { await p.clock.fastForward(min * 60000); await p.waitForLoadState('networkidle'); await p.waitForTimeout(60); };
      equipe(doc(suite(), { latest: der }));
      i0 = await qualite('AAA1');
      await attendreCarte('\\(il y a 40 min\\)');
      await passer(10);
      await attendreCarte('\\(il y a 5[01] min\\)');
      ok(true, 'fiche inchangée : l\'âge affiché avance');
      await passer(25);
      await attendreCarte('\\(il y a 1 h 1[56]\\)');
      eq(lecturesValeurs(i0), 1, 'valeur courante : l\'âge avance sans aucune lecture de plus');
      // Âge maximal dépassé : la valeur n'est plus courante, même si le hub ne répond pas ; la courbe reste.
      etat.valeursEchec = true;
      await passer(110);
      await attendreCarte('Dernière analyse trop ancienne \\(3 h 0[5-7]\\)\\.');
      t = await texte(carte());
      ok(!t.includes('Pression du modèle 1') && await carte().locator('path[data-serie="p"]').count() === 1, 'âge maximal dépassé : dit aussitôt, plus de valeur courante, la courbe reste');
      await attendreCarte('Valeurs non lues');
      ok(true, 'relecture en échec : dite, sans effacer la courbe déjà montrée');
      eq(lecturesValeurs(i0), 2, 'âge maximal dépassé : une lecture');
      etat.valeursEchec = false;
      await passer(3);
      eq(lecturesValeurs(i0), 2, 'après un échec : pas de nouvel essai avant 5 minutes');
      await passer(3);
      await attendreCarte('Pression du modèle 1 013,2 hPa');
      ok(lecturesValeurs(i0) === 3 && !(await texte(carte())).includes('Valeurs non lues'), 'après 5 minutes : nouvel essai, valeurs montrées, message retiré');
      // Aucune valeur courante, réponse réussie : une lecture par heure au plus (le quota du jour en dépend).
      equipe(doc([obs(5, 1010, 6)], { reason: 'valeur plus vieille que l\'âge maximal' }));
      i0 = await qualite('AAA1');
      await attendreCarte('trop ancienne');
      const vues = [];
      for (let k = 0; k < 14; k++) { await passer(9.5); vues.push(lecturesValeurs(i0)); }
      eq(vues, [1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 3], 'sans valeur courante : relue une fois par heure, jamais plus (133 minutes simulées)');
    }
    async function valeursVraies(mps) {
      let i = await qualite(mps[0]);
      await carte().waitFor();
      const t = await texte(carte());
      ok(/Dernière analyse .*\(il y a \d+ min\)/.test(t) && t.includes('Pression du modèle 991,0 hPa') && t.includes('Température du modèle 7,3 °C'), 'vrai hub : dernière analyse, âge et valeurs du modèle');
      ok(t.includes('Pression non ramenée à l’antenne : la hauteur de la base n’est pas connue.'), 'vrai hub : raison pour la pression non ramenée');
      eq([await carte().locator('svg[role=img]').count(), lecturesValeurs(i)], [2, 1], 'vrai hub : deux courbes, une seule lecture');
      await attribution.presente(carte(), 'vrai hub', null);
      await image(carte(), 'valeurs-vrai-hub');
      i = await qualite(mps[1]);
      await carte().waitFor();
      ok((await texte(carte())).includes('Le propriétaire n’a pas donné son accord.'), 'vrai hub, base sans accord dans la même case : la phrase');
      eq(await carte().locator('svg[role=img]').count(), 0, 'vrai hub, base sans accord : aucune courbe');
      await attribution.absente(carte(), 'vrai hub, base sans accord');
    }

    if (a.valeurs) {
      await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
      const s = await p.evaluate(async ({ nom, mdp }) => (await fetch('/api/v1/auth/login', { method: 'POST', credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: nom, password: mdp }) })).status, { nom: a.utilisateur, mdp: a.mdp });
      eq(s, 200, 'vrai hub : équipe connectée');
      await valeursVraies(a.bases.split(','));
    } else if (!a.faux) {
      await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
      const lu = await p.evaluate(async ({ nom, mdp }) => {
        const c = await fetch('/api/v1/auth/login', { method: 'POST', credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: nom, password: mdp }) });
        const r = await fetch('/api/v1/meteo/accord/mes-bases', { credentials: 'same-origin' });
        return { c: c.status, s: r.status, j: r.ok ? await r.json() : null };
      }, { nom: a.utilisateur, mdp: a.mdp });
      const mps = a.bases.split(',');
      ok(lu.c === 200 && lu.s === 200, `vrai hub : propriétaire connecté, ses bases lues (${lu.c}, ${lu.s})`);
      eq(lu.j.bases.map((b) => b.mountpoint), mps, 'vrai hub : ses bases, et elles seules');
      const f = (v) => v.toFixed(1).replace('.', ',');
      await donnerTout(mps, lu.j.bases.map((b) => `${b.mountpoint} : ${f(b.cell.lat)} ; ${f(b.cell.lon)}`));
      await ouvrirFiche(mps[0]);
      await attendreBloc('Point envoyé à Open-Meteo');
      ok(await inter().getAttribute('aria-checked') === 'true', 'vrai hub, fiche : l\'interrupteur du propriétaire est allumé');
      let i0 = demandes.length;
      await inter().click();
      await attendreBloc('Point qui serait envoyé');
      eq(puts(i0), [put(mps[0], false)], 'vrai hub, fiche : retiré par un seul PUT');
      i0 = demandes.length;
      await inter().click();
      await bouton(dlg(), 'Donner l’accord').click();
      await attendreBloc('Point envoyé à Open-Meteo');
      eq(puts(i0), [put(mps[0], true)], 'vrai hub, fiche : redonné par un seul PUT');
    } else {
      // ---- Page Bases, propriétaire de trois bases locales (et d'une distante, jamais comptée).
      await donnerTout(['AAA1', 'AAA2', 'AAA3'], ['AAA1 : 48,9 ; 2,4', 'AAA2 : 43,3 ; 5,4', 'AAA3 : 45,0 ; -0,3']);
      eq(Object.keys(etat.bases).filter((mp) => etat.bases[mp].consent), ['AAA1', 'AAA2', 'AAA3'], 'aucune autre base n\'a reçu d\'accord');
      await ouvrirBases();
      eq(await bandeau().count(), 0, 'tout est accordé : pas de bandeau à la réouverture');
      etat = etatNeuf(); etat.role = 'admin'; etat.bases.AAA1.owner = 1;
      await ouvrirBases();
      ok(await bandeau().count() === 1 && (await texte(bandeau())).startsWith('La météo est proposée pour votre base.'), 'administrateur propriétaire d\'une base : bandeau pour elle seule');
      await bouton(vis().locator('main'), 'Relier une base').first().click();
      ok(!(await texte(dlg())).includes('Open-Meteo'), 'page Bases avec bandeau : les autres boutons gardent leur action');
      const absent = async (change, quoi) => { etat = etatNeuf(); Object.assign(etat, change); const i0 = demandes.length; await ouvrirBases(); eq(await bandeau().count(), 0, 'bandeau absent : ' + quoi); return demandes.slice(i0); };
      await absent({ allume: false }, 'source éteinte (état d\'origine)');
      await absent({ source: 'autre' }, 'la source choisie n\'est pas Open-Meteo (le dialogue la nommerait à tort)');
      await absent({ absent: true }, 'hub sans la route (404)');
      const lus = await absent({ role: 'admin' }, 'administrateur sans base à lui');
      ok(!lus.some((d) => d.chemin.includes('/meteo/')), 'administrateur sans base à lui : aucune requête de plus');
      // La page n'attend pas la lecture des accords : elle est complète avant, et le bandeau la rejoint sans rien fermer.
      // Un propriétaire ne fait qu'UNE requête de plus qu'un compte sans base à lui.
      const LUS = '/api/v1/meteo/accord/mes-bases';
      const ouvrirSansAttendre = async () => {
        const j = demandes.length;
        let lacher;
        etat.porteLecture = new Promise((f) => { lacher = f; });
        await p.goto('about:blank');
        await p.goto(HUB + '/vigie/bases.html');
        await vis().locator('main').getByText('AAA1').first().waitFor();
        while (!demandes.slice(j).some((d) => d.chemin === LUS)) await p.waitForTimeout(20);
        eq(await bandeau().count(), 0, 'lecture des accords en attente : la page est déjà là, sans bandeau');
        return { j, lacher };
      };
      etat = etatNeuf();
      let x = await ouvrirSansAttendre();
      await vis().locator('main #bq').fill('AAA');
      x.lacher();
      await bandeau().waitFor();
      eq(await vis().locator('main #bq').inputValue(), 'AAA', 'réponse arrivée après coup : le bandeau paraît, la recherche tapée est gardée');
      const chemins = (l) => l.map((d) => d.chemin).sort();
      // Version du hub et mise à jour en cours : lues pour l'administrateur seulement (bandeaux de la coquille).
      const ADMIN = ['/api/v1/host/release', '/api/v1/host/update-progress'];
      eq(chemins(demandes.slice(x.j)), chemins(lus).filter((c) => !ADMIN.includes(c)).concat(LUS).sort(), 'propriétaire : une seule requête de plus que sans base à lui');
      etat = etatNeuf(); etat.role = 'admin'; etat.bases.AAA1.owner = 1;
      x = await ouvrirSansAttendre();
      await bouton(vis().locator('main'), 'Relier une base').first().click();
      await dlg().locator('#nv-mp').fill('ESSAI1');
      x.lacher();
      await bandeau().waitFor();
      eq(await dlg().locator('#nv-mp').inputValue(), 'ESSAI1', 'réponse arrivée pendant un dialogue : dialogue ouvert et saisie gardés');
      // Base sans position : pas proposée, et dite (sinon on la croirait déjà d'accord) ; avec un accord déjà donné, tue.
      const phrase = async () => { await ouvrirBases(); return texte(bandeau().locator('p')); };
      etat = etatNeuf(); etat.bases.AAA3.cell = null;
      eq(await phrase(), 'La météo est proposée pour 2 de vos 3 bases, encore sans accord. Une autre n’a pas de position enregistrée : elle n’est pas proposée.', 'bandeau : la base sans position est dite');
      etat.bases.AAA2.cell = null;
      eq(await phrase(), 'La météo est proposée pour 1 de vos 3 bases, encore sans accord. 2 autres n’ont pas de position enregistrée : elles ne sont pas proposées.', 'bandeau : deux bases sans position');
      await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
      eq(await phrase(), 'Weather is offered for 1 of your 3 bases, still without consent. 2 others have no recorded position: they are not offered.', 'anglais : bases sans position');
      etat.bases.AAA2.consent = true;
      ok((await phrase()).endsWith(' One other has no recorded position: it is not offered.'), 'anglais : une base sans position');
      await p.evaluate(() => localStorage.clear());
      etat = etatNeuf(); etat.bases.AAA2.consent = true; etat.bases.AAA3.consent = true; etat.bases.AAA3.cell = null;
      // Une seule base sans accord ; les deux autres ont dit oui.
      await ouvrirBases();
      eq(await texte(bandeau().locator('p')), 'La météo est proposée pour 1 de vos 3 bases, encore sans accord.', 'bandeau : une seule base reste à décider');
      await bouton(bandeau(), 'Voir et décider').click();
      ok((await texte(dlg())).startsWith('Donner l’accord pour la météo de la base AAA1 ?'), 'une base : le titre du dialogue dit laquelle');
      ok((await texte(dlg())).includes('Le hub enverra à Open-Meteo le point 48,9 ; 2,4 : le centre d’une case de 0,1° (environ 11 km), qui peut contenir plusieurs bases. ' + SUITE) &&
        await bouton(dlg(), 'Donner l’accord').count() === 1, 'une base : texte exact du dialogue, bouton « Donner l’accord »');
      // Grille plus fine : le dialogue dit la vraie taille de la case.
      etat = etatNeuf(); etat.grille = 0.01; etat.bases.AAA1.cell = { lat: 48.86, lon: 2.35 };
      await ouvrirBases();
      await bouton(bandeau(), 'Voir et décider').click();
      ok((await texte(dlg())).includes('une case de 0,01° (environ 1,1 km)') && (await texte(dlg())).includes('AAA1 : 48,86 ; 2,35'), 'grille de 0,01° : le dialogue dit la vraie taille et le vrai point');
      // Refus au milieu : arrêt, dit en clair, bandeau pour le reste.
      etat = etatNeuf(); etat.refus = 'AAA2';
      await ouvrirBases();
      let i0 = demandes.length;
      await bouton(bandeau(), 'Voir et décider').click();
      await bouton(dlg(), 'Donner l’accord pour mes 3 bases').click();
      await annonce('Accord donné pour 1 base sur 3. Arrêt sur AAA2. Le hub a refusé');
      eq(puts(i0), [put('AAA1', true), put('AAA2', true)], 'refus au milieu : l\'envoi s\'arrête, AAA3 n\'est pas envoyée');
      await p.waitForFunction(() => /pour 2 de vos 3 bases/.test((document.querySelector('[data-lang]:not([hidden]) main [data-bandeau-meteo]') || {}).innerText || ''));
      ok(true, 'refus au milieu : le bandeau reste, avec les 2 bases restantes');
      // Dialogue fermé (Échap) pendant l'envoi : la base en cours finit, la suite ne part pas ; un double clic n'envoie pas deux fois.
      etat = etatNeuf();
      await ouvrirBases();
      let liberer;
      etat.porte = { promesse: new Promise((f) => { liberer = f; }) };
      i0 = demandes.length;
      await bouton(bandeau(), 'Voir et décider').click();
      await dlg().locator('[data-donner]').evaluate((b) => { b.click(); b.click(); });
      while (!puts(i0).length) await p.waitForTimeout(20);
      await p.keyboard.press('Escape');
      await dlg().waitFor({ state: 'detached' });
      etat.porte = null; liberer();
      await annonce('Accord donné pour 1 base sur 3.');
      eq(puts(i0), [put('AAA1', true)], 'dialogue fermé pendant l\'envoi : une seule base envoyée, même après un double clic');
      // Téléphone.
      etat = etatNeuf();
      await p.setViewportSize({ width: 390, height: 844 });
      await ouvrirBases();
      await image(bandeau(), 'accord-bandeau-390');
      await bouton(bandeau(), 'Voir et décider').click();
      const tel = await dlg().evaluate((d) => ({ police: getComputedStyle(d.querySelector('p')).fontFamily, droite: d.getBoundingClientRect().right, page: document.documentElement.scrollWidth, ecran: innerWidth,
        h: Math.min(...[...d.querySelectorAll('button')].map((b) => b.getBoundingClientRect().height)) }));
      ok(/^Verdana/.test(tel.police) && tel.droite <= tel.ecran && tel.page <= tel.ecran && tel.h >= 44, `téléphone : Verdana, dialogue dans l'écran (${Math.round(tel.droite)} sur ${tel.ecran}), boutons de ${tel.h} px`);
      await image(dlg(), 'accord-dialogue-390');
      await p.setViewportSize({ width: 1440, height: 900 });
      await p.keyboard.press('Escape');
      // Anglais : bandeau, dialogue, fiche.
      await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
      await ouvrirBases();
      eq(await texte(bandeau().locator('p')), 'Weather is offered for your 3 bases.', 'anglais : bandeau');
      await bouton(bandeau(), 'See and decide').click();
      ok((await texte(dlg())).includes('for each base, the centre of a 0.1° cell (about 11 km), which may hold several bases.') && (await texte(dlg())).includes('AAA1: 48.9; 2.4') &&
        await bouton(dlg(), 'Give consent for my 3 bases').count() === 1, 'anglais : dialogue, points et bouton');
      await p.goto('about:blank');
      await p.goto(HUB + '/vigie/base.html#AAA1/acces', { waitUntil: 'networkidle' });
      await attendreBloc('Point that would be sent');
      ok((await texte(bloc())).startsWith('Weather for this base') && await bloc().getByRole('switch', { name: 'I agree that the hub requests weather for this base’s area', exact: true }).count() === 1, 'anglais : rangée de la fiche');
      await bloc().getByRole('switch').click();
      ok((await texte(dlg())).startsWith('Give consent for the weather of base AAA1?'), 'anglais, une base : le titre du dialogue dit laquelle');
      await p.evaluate(() => localStorage.clear());

      // ---- Fiche d'une base, propriétaire.
      etat = etatNeuf();
      await ouvrirFiche('AAA1');
      await attendreBloc('Point qui serait envoyé 48,9 ; 2,4');
      ok((await texte(bloc())).startsWith('Météo de cette base') && await inter().getAttribute('aria-checked') === 'false', 'fiche, propriétaire : interrupteur éteint d\'origine, la case est dite');
      await image(bloc(), 'accord-fiche-1440');
      i0 = demandes.length;
      await inter().click();
      ok((await texte(dlg())).includes('Le hub enverra à Open-Meteo le point 48,9 ; 2,4 : le centre d’une case de 0,1° (environ 11 km), qui peut contenir plusieurs bases. ' + SUITE) && (await texte(dlg())).startsWith('Donner l’accord pour la météo de la base AAA1 ?'),
        'fiche, propriétaire : l\'interrupteur ouvre le dialogue, texte exact, base nommée');
      await bouton(dlg(), 'Annuler').click();
      eq([puts(i0), await inter().getAttribute('aria-checked')], [[], 'false'], 'fiche, « Annuler » : rien n\'est envoyé, interrupteur toujours éteint');
      await inter().click();
      await bouton(dlg(), 'Donner l’accord').click();
      await attendreBloc('Point envoyé à Open-Meteo 48,9 ; 2,4');
      eq([puts(i0), await inter().getAttribute('aria-checked')], [[put('AAA1', true)], 'true'], 'fiche : accord donné par un seul PUT, interrupteur allumé');
      i0 = demandes.length;
      await inter().click();
      await annonce('Accord retiré.');
      await attendreBloc('Point qui serait envoyé');
      eq([puts(i0), await inter().getAttribute('aria-checked')], [[put('AAA1', false)], 'false'], 'fiche : le propriétaire retire en un clic, un seul PUT');
      await attribution.absente(bloc(), 'fiche : aucune valeur montrée');
      // Source éteinte : rien à donner ; un accord déjà donné reste retirable.
      etat = etatNeuf(); etat.allume = false; etat.bases.AAA2.consent = true;
      await ouvrirFiche('AAA1');
      await attendreBloc('Rien n');
      const eteinte = await texte(bloc());
      ok(eteinte.includes('Le hub ne contacte pas Open-Meteo. Rien ne lui est envoyé pour cette base.') && !eteinte.includes('aucun service'), 'source éteinte : la phrase ne parle que d\'Open-Meteo (le Kp et l\'EPN peuvent être allumés)');
      eq([await bloc().getByRole('switch').count(), await bloc().getByRole('button').count()], [0, 0], 'source éteinte, sans accord : aucun bouton sans effet');
      await ouvrirFiche('AAA2');
      await attendreBloc('Rien ne lui est envoyé pour cette base.');
      eq(await inter().getAttribute('aria-checked'), 'true', 'source éteinte, accord déjà donné : le propriétaire peut encore le retirer');
      etat = etatNeuf(); etat.source = 'autre';
      await ouvrirFiche('AAA1');
      await attendreBloc('La source météo choisie sur ce hub n’est pas Open-Meteo : l’accord n’est pas proposé ici.');
      eq(await bloc().getByRole('switch').count(), 0, 'autre source : pas d\'interrupteur, le dialogue nommerait Open-Meteo à tort');
      // Sans position.
      etat = etatNeuf(); etat.bases.AAA1.cell = null;
      await ouvrirFiche('AAA1');
      await attendreBloc('La base n’a pas de position enregistrée.');
      eq(await bloc().getByRole('switch').count(), 0, 'sans position : rien à montrer, donc rien à accorder');
      // Base distante : dite sans lire la route.
      i0 = demandes.length;
      await ouvrirFiche('DIST');
      await attendreBloc('Base lue sur un autre caster : non concernée.');
      ok(!demandes.slice(i0).some((d) => d.chemin.endsWith('/meteo/accord')), 'base distante : « non concernée », route non lue');

      // ---- Fiche, administrateur : il voit et retire, il ne donne pas.
      etat = etatNeuf(); etat.role = 'admin';
      await ouvrirFiche('AAA1');
      await attendreBloc('Le propriétaire n’a pas donné son accord.');
      eq([await bloc().getByRole('switch').count(), await bloc().getByRole('button').count(), await bloc().getByRole('img').getAttribute('data-on')], [0, 0, 'false'], 'administrateur, sans accord : état en image, aucun bouton pour donner');
      etat.bases.AAA1.consent = true;
      await ouvrirFiche('AAA1');
      await attendreBloc('Accord donné');
      await image(bloc(), 'accord-fiche-admin-1440');
      i0 = demandes.length;
      await bouton(bloc(), 'Retirer l’accord').click();
      await bouton(dlg(), 'Annuler').click();
      eq(puts(i0), [], 'administrateur, « Annuler » : rien n\'est envoyé');
      await bouton(bloc(), 'Retirer l’accord').click();
      await bouton(dlg(), 'Retirer l’accord').click();
      await attendreBloc('Le propriétaire n’a pas donné son accord.');
      eq([puts(i0), await bouton(bloc(), 'Retirer l’accord').count(), await dlg().count()], [[put('AAA1', false)], 0, 0], 'administrateur : accord retiré par un seul PUT, le bouton disparaît');
      await ouvrirFiche('SANS');
      await attendreBloc('Cette base n’a pas de propriétaire : personne ne peut donner l’accord.');
      eq([await bloc().getByRole('switch').count(), await bloc().getByRole('button').count()], [0, 0], 'base sans propriétaire : la phrase, aucun bouton');
      etat.role = 'operator'; etat.bases.AAA1.consent = true;
      await ouvrirFiche('AAA1');
      await attendreBloc('Accord donné');
      eq([await bloc().getByRole('switch').count(), await bloc().getByRole('button').count()], [0, 0], 'opérateur : il voit l\'état, sans rien pouvoir changer');
      etat = etatNeuf(); etat.absent = true;
      await ouvrirFiche('AAA1');
      await bloc().waitFor({ state: 'detached' });
      ok(true, 'hub sans la route : la rangée n\'est pas affichée');
      // Les autres boutons de la fiche gardent leur propre action (le bloc est posé au milieu de la page).
      etat = etatNeuf(); etat.role = 'admin'; etat.bases.AAA1.consent = true;
      await ouvrirFiche('AAA1');
      await attendreBloc('Accord donné');
      await bouton(vis().locator('main'), 'Archiver').click();
      ok((await texte(dlg())).includes('Archiver AAA1 ?'), 'les autres boutons de la fiche gardent leur action');
      await bouton(dlg(), 'Annuler').click();
    }

    if (!a.valeurs) {
      const interdites = demandes.filter((d) => /\/rovers|\/bases\/[^/]+\/meteo$/.test(d.chemin));
      eq(interdites, [], 'aucune lecture des valeurs (elle ferait un appel sortant) ni des rovers');
    }
    if (a.faux) await valeursFaux();
    eq(demandes.filter((d) => /\/rovers/.test(d.chemin)), [], 'aucune lecture des rovers');
    eq(erreurs, [], 'aucune erreur de script, sortie ou écriture inattendue');
    console.log(`accord du propriétaire pour la météo (${a.faux ? 'sans hub' : 'vrai hub'}) : OK (${n} contrôles)`);
  } finally {
    if (nav) await nav.close();
    if (srv) await srv.fermer();
  }
})().catch((e) => { console.error('ÉCHEC : ' + (e && e.message ? e.message : e)); process.exit(1); });
