// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Météo et ionosphère » de l'interface Vigie (/vigie/meteo.html), dans Chromium, contre un FAUX hub
// sur 127.0.0.1 : les fichiers de la page sont les vrais, les réponses de l'API sont fabriquées ici, pour
// jouer ce qu'un vrai hub ne montre pas sur commande (chaque état de la source, une pause de 7 heures,
// un autre module dans la liste). Aucune requête ne sort de 127.0.0.1 : toute autre adresse est coupée et
// comptée comme une faute. Aucun appel à un service météo. L'essai contre le vrai hub C est
// scripts/audit-vigie-meteo.cjs (lancé par c/rtkc-hub/tools/essai_vigie_ui.py).
// Usage : node scripts/test-hub-vigie-meteo.cjs [dossier vigie] [dossier build/gen/vigie] [--captures DOSSIER]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const faux = require('./vigie-bases-faux-hub.cjs');
const attribution = require('./vigie-attribution-meteo.cjs');
const { URL_HUB, locale, mention } = require('./vigie-meteo-inclus.cjs');

const libres = process.argv.slice(2).filter((a, i, v) => !a.startsWith('--') && !(i > 0 && v[i - 1] === '--captures'));
const iCap = process.argv.indexOf('--captures');
const CAPTURES = iCap > 0 ? path.resolve(process.argv[iCap + 1]) : null;
const DIR = path.resolve(libres[0] || 'c/rtkc-hub/vigie');
const GEN = path.resolve(libres[1] || 'c/rtkc-hub/build/gen/vigie');
const SRC_C = path.resolve(DIR, '..', 'src', 'routes_meteo_sources.c');

const R = {
  src: '/api/v1/meteo/sources/settings', etat: '/api/v1/meteo/sources/status', essai: '/api/v1/meteo/sources/open-meteo/essai',
  iono: '/api/v1/meteo/iono/settings', kp: '/api/v1/meteo/kp', reseau: '/api/v1/meteo/iono/bases', tro: '/api/v1/meteo/sinex-tro/settings', epn: '/api/v1/meteo/epn/settings',
};
const OM_URL = 'https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&current=surface_pressure,temperature_2m,relative_humidity_2m&models=dwd_icon_seamless';
const BRUT = 'Cannot initialize WeatherVariable from invalid String value brut_de_la_source';

let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }

// ---- faux hub : l'état d'un hub neuf (tout éteint, adresse du serveur inclus déjà remplie), puis ce que l'essai y
// change. `allume` : météo allumée avec le serveur inclus.
function hubNeuf(o) {
  o = o || {};
  const h = {
    role: o.role || 'admin',
    src: { enabled: !!o.allume, active_modules: o.allume ? ['open-meteo'] : [], url: URL_HUB, rate_per_min: 1, daily_quota: 24, grid_deg: 0.1, refresh_s: 3600, max_age_s: 10800, retention_days: 30, illisible: false },
    etat: null,            // état forcé de la source : { state, … }
    appels: 0,
    essai: null,           // réponse forcée de l'essai : { status, json }
    autres: o.autres || [], // modules en plus dans modules[] (jamais montrés)
    iono: { enabled: false, elevation_mask_deg: 15, default_elevation_mask_deg: 15, kp_enabled: false, kp_url: '', setting_unreadable: false },
    kp: { enabled: true, source: 'NOAA SWPC', unit: 'Kp', latest: { t: '2026-12-23T03:06:40Z', kp: 3.33, g_scale: 0 }, fetched_at: '2026-12-23T03:08:20Z', error: null, series: [], note: '' },
    roti: { enabled: true, mask_deg: 15, unit: 'TECU/min', window_s: 3600, bases: [], network: { median: null, max: null, worst: null }, note: '' },
    tro: { enabled: false, agency: 'MLP', default_agency: 'MLP', setting_unreadable: false },
    epn: { enabled: false, url: '', setting_unreadable: false, placeholders: ['{YYYY}', '{DOY}', '{SITE}'] },
    ecritures: [], lectures: [], sorties: [],
    refuser: null,         // texte d'un refus forcé de toute écriture (400)
  };
  const module = (id, nom) => ({ id, name: nom, license: 'x', kind: 'analyse', address_help: 'x', active: h.src.enabled && h.src.active_modules[0] === id, included_server: id === 'open-meteo' && locale(h.src.url),
    settings: { url: id === 'open-meteo' ? h.src.url : 'https://exemple.invalid/{lat}/{lon}', key_file: '', key_name: '', key_mode: 'none', key_field: '', key_prefix: '',
      rate_per_min: h.src.rate_per_min, daily_quota: h.src.daily_quota, local_run_check: false, max_run_age_s: 0 }, key_present: false, run_check_available: true });
  const inclus = () => locale(h.src.url) && h.src.active_modules[0] === 'open-meteo';
  const reglages = () => ({ enabled: h.src.enabled, local: inclus(), consent_required: !inclus(), attribution: h.src.active_modules[0] === 'open-meteo' ? mention(h.src.url) : null, active_modules: h.src.active_modules, max_active_modules: 1, grid_deg: h.src.grid_deg, min_grid_deg: 0.01, max_grid_deg: 1,
    refresh_s: h.src.refresh_s, max_age_s: h.src.max_age_s, retention_days: h.src.retention_days, timeout_s: 10, quota_alert_pct: 80, setting_unreadable: h.src.illisible,
    modules: [module('open-meteo', 'Open-Meteo')].concat(h.autres.map((m) => module(m[0], m[1]))), defaults: { rate_per_min: 1, daily_quota: 24 },
    altitude_correction: { ecart_max_m: 300, methode: 'x', max_ceiling_m: 1000, unreadable: false } });
  const etatSource = () => {
    const actif = h.src.enabled && h.src.active_modules[0] === 'open-meteo';
    const e = Object.assign({ id: 'open-meteo', name: 'Open-Meteo', active: actif, state: !h.src.enabled ? 'eteint' : actif ? 'en_attente' : 'inactif', calls_today: h.appels, refusals_today: 0,
      daily_quota: h.src.daily_quota, quota_remaining: h.src.daily_quota - h.appels, quota_alert: false, quota_reset_in_s: 3600, last_data_age_s: null, consecutive_failures: 0,
      rejected_responses: 0, responses_without_data: 0, source_rejections: 0, last_http_status: 0, last_error: BRUT, next_call_in_s: 0, limit_until: 0, suspended: false, key_present: false },
    h.etat || {});
    return { enabled: h.src.enabled, local: inclus(), consent_required: !inclus(), modules: [e].concat(h.autres.map((m) => ({ id: m[0], name: m[1], active: h.src.active_modules[0] === m[0], state: 'ok', last_error: m[1] + ' en service' }))),
      stored_observations: 0, note: '', module: h.src.active_modules[0] || '' };
  };
  const refus = (texte) => ({ status: 400, json: { error: texte, code: 'bad_request' } });
  h.repondre = (methode, p, corps) => {
    if (methode === 'GET') {
      h.lectures.push(p);
      if (p === '/api/v1/me') return { json: { id: 1, username: 'essai', role: h.role, auth: 'session' } };
      if (p === '/api/v1/branding/name') return { json: { name: 'Hub d\'essai' } };
      if (p === '/api/v1/branding') return { json: { tagline: '' } };
      if (p === '/api/v1/demo/settings') return { json: { enabled: false, active: false } };
      if (p === '/api/v1/overview') return { json: { bases: {}, alerts_open: {}, alerts_unacked: {} } };
      if (p === R.src) return { json: reglages() };
      if (p === R.etat) return { json: etatSource() };
      if (p === R.iono) return { json: h.iono };
      if (p === R.kp) return { json: h.kp };
      if (p === R.reseau) return { json: Object.assign({}, h.roti, { enabled: h.iono.enabled }) };
      if (p === R.tro) return { json: h.tro };
      if (p === R.epn) return { json: h.epn };
      return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
    }
    h.ecritures.push({ methode, chemin: p, corps });
    if (h.role !== 'admin') return { status: 403, json: { error: 'réservé à un administrateur', code: 'forbidden' } };
    if (h.refuser) return refus(h.refuser);
    if (methode === 'PUT' && p === R.src) {
      if (corps.resume_module) { h.etat = null; return { json: reglages() }; }
      const m = (corps.modules || {})['open-meteo'] || {};
      const url = (m.url !== undefined ? m.url : h.src.url) || URL_HUB; // vide : le serveur inclus, comme le vrai hub
      const actif = corps.enabled !== undefined ? corps.enabled : h.src.enabled;
      const modules = corps.active_modules || h.src.active_modules;
      Object.assign(h.src, { enabled: actif, active_modules: modules, url, illisible: false });
      for (const [k, c] of [['rate_per_min', m], ['daily_quota', m], ['grid_deg', corps], ['refresh_s', corps], ['max_age_s', corps], ['retention_days', corps]]) if (c[k] !== undefined) h.src[k] = c[k];
      return { json: reglages() };
    }
    if (methode === 'PUT' && p === R.iono) {
      if (typeof corps.enabled !== 'boolean') return refus('enabled : attendu');
      if (corps.enabled && corps.kp_enabled && !corps.kp_url) return refus('kp_url : à donner avant d\'allumer l\'indice Kp');
      Object.assign(h.iono, corps);
      return { json: h.iono };
    }
    if (methode === 'PUT' && p === R.tro) { if (typeof corps.enabled !== 'boolean') return refus('enabled : attendu'); Object.assign(h.tro, corps); return { json: h.tro }; }
    if (methode === 'PUT' && p === R.epn) {
      if (typeof corps.enabled !== 'boolean') return refus('enabled : attendu');
      if (corps.enabled && !(corps.url !== undefined ? corps.url : h.epn.url)) return refus('url : à donner avant d\'allumer le contrôle EPN');
      Object.assign(h.epn, corps);
      return { json: h.epn };
    }
    if (methode === 'POST' && p === R.essai) {
      h.appels++;
      return h.essai || { json: { module: 'open-meteo', result: 'ok', cell: { lat: corps.lat, lon: corps.lon },
        observation: { t_valid: 1798020000, p_hpa: 1013.2, t_c: 7.4, rh_pct: 81, h_ref_m: 38 }, message: '', retry_in_s: 0, http_status: 200 } };
    }
    return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
  };
  return h;
}

(async () => {
  assert.ok(fs.existsSync(path.join(GEN, 'pages.js')), 'liste des pages absente : construire d\'abord build/gen/vigie/pages.js (make build/gen/vigie/pages.js)');
  const srv = await faux.demarrer(DIR, GEN);
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [];
  // Une session de navigateur sur un faux hub `h`. `o` : largeur, hauteur, dpr, theme, daltonien, langue.
  async function ouvrir(h, o) {
    o = o || {};
    const ctx = await nav.newContext({ locale: 'fr-FR', viewport: { width: o.largeur || 1440, height: o.hauteur || 900 }, deviceScaleFactor: o.dpr || 1, serviceWorkers: 'block' });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', c.theme || 'dark'); localStorage.setItem('rtkc.daltonien', c.daltonien ? '1' : '0'); localStorage.setItem('rtkc.lang', c.langue || 'fr');
    }, { theme: o.theme, daltonien: o.daltonien, langue: o.langue });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url()), p = url.pathname;
      if (url.origin !== srv.url) { h.sorties.push(req.method() + ' ' + req.url()); return r.abort(); }
      if (p.startsWith('/vigie/') || p === '/geo/monde.json') return r.continue();
      let corps = null;
      try { corps = req.postData() ? JSON.parse(req.postData()) : null; } catch (e) { corps = req.postData(); }
      h.requetes = (h.requetes || []).concat(req.method() + ' ' + p + url.search);
      const rep = h.repondre(req.method(), p, corps);
      return r.fulfill({ status: rep.status || 200, json: rep.json });
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(8000);
    page.on('pageerror', (e) => erreurs.push(e.message));
    page.on('console', (m) => { if (m.type() === 'error' && !/Failed to load resource/.test(m.text())) erreurs.push('console : ' + m.text()); });
    const bloc = page.locator('[data-lang]:not([hidden])');
    await page.goto(srv.url + '/vigie/meteo.html' + (o.ancre || ''));
    await bloc.locator('[data-mt="bandeau"]').waitFor();
    const inter = (cle) => bloc.locator('[data-partie="' + cle + '"] .interrupteur');
    return { ctx, page, bloc, inter, bandeau: bloc.locator('[data-mt="bandeau"]'),
      texte: async () => (await bloc.locator('main').innerText()).replace(/\s+/g, ' '),
      fermer: () => ctx.close() };
  }
  const attendreEcritures = async (h, nb) => { for (let i = 0; i < 100 && h.ecritures.length < nb; i++) await new Promise((f) => setTimeout(f, 30)); };
  // Clic sur un interrupteur, puis attente de son nouvel état affiché.
  async function basculer(s, cle, attendu) {
    await s.inter(cle).click();
    await s.bloc.locator('[data-partie="' + cle + '"] .interrupteur[data-on="' + attendu + '"]').waitFor();
  }
  const confirmer = async (s, libelle) => { const d = s.bloc.locator('.dlg'); await d.waitFor(); await d.getByRole('button', { name: libelle, exact: true }).click(); };

  try {
    // ------------------------------------------------------------ 1. hub neuf : tout est éteint
    {
      const h = hubNeuf(), s = await ouvrir(h);
      eq(await s.bloc.locator('#mt-etat').innerText(), 'Météo et ionosphère : éteint', 'hub neuf : le bandeau dit « Météo et ionosphère : éteint »');
      eq(await s.bandeau.getAttribute('data-etat'), 'coupe', 'hub neuf : bandeau à l\'état coupé');
      const t = await s.texte();
      for (const phrase of ['Éteint d’origine', 'Tout est éteint : le hub ne contacte aucun service météo.', 'Ce que vous pouvez allumer aujourd’hui :',
        'l’agitation de l’ionosphère mesurée par vos propres bases (ROTI) et l’indice Kp, affichés sur cette page', 'l’export des retards troposphériques (SINEX-TRO), à télécharger dans la fiche de chaque base',
        'la comparaison de ces retards avec une station du réseau EPN, à lire dans la fiche de chaque base',
        'un essai d’Open-Meteo sur un lieu public, avec la valeur reçue',
        'Aucune position n’est envoyée.', 'chez Amazon, aux États-Unis', 'une bande de latitude d’environ 90 km ou plus',
        'Ce que le temps et l’ionosphère changent pour vos bases. Rien ne remplace vos mesures GNSS.']) {
        ok(t.includes(phrase), 'page éteinte : « ' + phrase + ' »');
      }
      // Le bandeau ne promet que ce que la page tient : aucune annonce « à venir », ni rien sur l'avis d'antenne.
      const jour = (await s.bandeau.locator('[data-mt-liste="aujourdhui"]').innerText()).replace(/\s+/g, ' ');
      eq(await s.bandeau.locator('[data-mt-liste="a-venir"]').count(), 0, 'page éteinte : aucune liste « à venir »');
      ok(!/À venir|pas encore dans cette version/i.test(t), 'page éteinte : aucune fonction absente n\'est annoncée');
      for (const mot of ['neige', 'orage', 'avis']) {
        ok(!t.includes(mot), 'page éteinte : « ' + mot + ' » n\'est promis nulle part');
      }
      // La météo du modèle se lit dans la fiche d'une base.
      ok(jour.includes('la météo du modèle pour chaque base qui a une position, à lire dans la fiche de la base') && !/accord/.test(t), 'page éteinte : la météo du modèle est promise pour chaque base, dans la fiche, sans accord à demander (serveur inclus)');
      // Les mesures ROTI se lisent dans cette page.
      ok(jour.includes('ROTI'), 'page éteinte : les mesures ROTI sont promises pour aujourd\'hui');
      // Le résultat de la comparaison EPN se lit dans la fiche d'une base.
      ok(jour.includes('EPN'), 'page éteinte : la comparaison avec l\'EPN est promise pour aujourd\'hui');
      ok(!/Ce que vous verriez en allumant/.test(t), 'page éteinte : plus de promesse générale « ce que vous verriez en allumant »');
      eq(await s.bandeau.locator('.interrupteur, [role=switch], button').evaluateAll((es) => es.map((e) => [e.id, e.getAttribute('role'), e.getAttribute('aria-checked'), e.getAttribute('data-on'), e.getAttribute('aria-label')])),
        [['maitre', 'switch', 'false', 'false', 'Météo et ionosphère : éteint']], 'le bandeau n\'a qu\'un interrupteur, celui d\'ensemble, coupé, et aucun autre bouton');
      const cles = await s.bloc.locator('button[role=switch]').evaluateAll((bs) => bs.map((b) => [b.getAttribute('data-ms'), b.getAttribute('aria-checked'), b.getAttribute('data-on'), b.getAttribute('aria-label')]));
      eq(cles, [[null, 'false', 'false', 'Météo et ionosphère : éteint'], ['source', 'false', 'false', 'Open-Meteo : éteint'], ['roti', 'false', 'false', 'Agitation mesurée par vos bases (ROTI) : éteint'], ['kp', 'false', 'false', 'Indice Kp de la NOAA : éteint'],
        ['sinex-tro', 'false', 'false', 'Export SINEX-TRO : éteint'], ['epn', 'false', 'false', 'Comparaison avec l’EPN : éteint']], 'l\'interrupteur d\'ensemble puis cinq interrupteurs de détail, tous coupés, chacun avec son nom et son état en mots');
      eq(await s.bloc.locator('button[role=switch]').evaluateAll((bs) => bs.every((b) => { const r = b.getBoundingClientRect(); return r.width > 0 && r.height > 0; })), true,
        'à 1440 px, l\'interrupteur d\'ensemble et les cinq de détail sont visibles sans rien ouvrir (un geste pour allumer)');
      eq(h.ecritures, [], 'ouverture de la page : aucune écriture (ni PUT ni POST)');
      eq(h.sorties, [], 'ouverture de la page : aucune requête ne sort du hub');
      eq((h.requetes || []).filter((r) => /rovers/.test(r)), [], 'ouverture de la page : aucune requête ne contient « rovers »');
      ok(!h.lectures.includes(R.reseau), 'ionosphère éteinte : la page ne lit pas l\'agitation du réseau');
      ok(!h.lectures.includes(R.kp), 'indice Kp éteint : la page ne lit pas /api/v1/meteo/kp (cette lecture ferait télécharger l\'indice)');
      await attribution.absente(s.bloc, 'page éteinte');
      // Une relecture périodique n'écrit rien non plus.
      await s.page.evaluate(() => window.Vigie.relire());
      await s.page.waitForTimeout(300);
      eq(h.ecritures, [], 'relecture de la page : toujours aucune écriture');
      await s.fermer();
    }

    // ------------------------------------------------------------ 2. chaque interrupteur envoie son PUT, et pas un de plus
    {
      const h = hubNeuf(), s = await ouvrir(h);
      const eteint = await s.inter('sinex-tro').evaluate((e) => getComputedStyle(e).backgroundColor);
      await basculer(s, 'sinex-tro', 'true');
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.tro, corps: { enabled: true } }], 'interrupteur SINEX-TRO : un seul PUT, sur son réglage');
      eq(await s.bloc.locator('#mt-etat').innerText(), 'Météo et ionosphère : allumé', 'une partie allumée : le bandeau dit « allumé »');
      ok((await s.bandeau.innerText()).includes('1 partie sur 4'), 'bandeau : « 1 partie sur 4 »');
      const lireCouleurs = () => s.inter('sinex-tro').evaluate((e) => {
        const t = document.createElement('span'); t.style.background = 'var(--ok)'; e.parentNode.appendChild(t);
        const r = [getComputedStyle(e).backgroundColor, getComputedStyle(t).backgroundColor]; t.remove(); return r;
      });
      let couleurs = await lireCouleurs();
      // Le changement de couleur est progressif : on attend sa fin (2 s au plus).
      for (let i = 0; i < 40 && couleurs[0] !== couleurs[1]; i++) { await s.page.waitForTimeout(50); couleurs = await lireCouleurs(); }
      ok(couleurs[0] === couleurs[1] && couleurs[0] !== eteint, 'interrupteur allumé : il change de couleur (' + eteint + ' → ' + couleurs[0] + ')');
      eq(await s.inter('sinex-tro').getAttribute('aria-checked'), 'true', 'interrupteur allumé : aria-checked à vrai');

      h.ecritures.length = 0;
      await basculer(s, 'roti', 'true');
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.iono, corps: { enabled: true, elevation_mask_deg: 15, kp_enabled: false, kp_url: '' } }], 'interrupteur ROTI : un seul PUT, sur le réglage de l\'ionosphère');
      ok((await s.bandeau.innerText()).includes('2 parties sur 4'), 'bandeau : « 2 parties sur 4 »');

      // Kp sans adresse : pas prêt, rien n'est envoyé, la page mène au champ.
      h.ecritures.length = 0;
      await s.inter('kp').click();
      await s.bloc.locator('[data-partie="kp"] .msg').waitFor();
      ok((await s.bloc.locator('[data-partie="kp"]').innerText()).includes('L’indice Kp n’est pas prêt : donnez d’abord son adresse (Avancé).'), 'Kp sans adresse : la page dit « pas prêt »');
      eq(h.ecritures, [], 'Kp sans adresse : aucune écriture');
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.id), 'mt-kp-url', 'Kp sans adresse : le champ de l\'adresse est ouvert et prend le focus');
      await s.bloc.locator('#mt-kp-url').fill('http://127.0.0.1:9/kp.json');
      await basculer(s, 'kp', 'true');
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.iono, corps: { enabled: true, elevation_mask_deg: 15, kp_enabled: true, kp_url: 'http://127.0.0.1:9/kp.json' } }],
        'interrupteur Kp avec son adresse : un seul PUT, adresse comprise');
      ok((await s.bandeau.innerText()).includes('2 parties sur 4'), 'le Kp fait partie de l\'ionosphère : le bandeau reste à 2 parties sur 4');
      await s.bloc.locator('[data-mt-kp="recu"]').waitFor();
      ok((await s.bloc.locator('[data-mt-kp]').innerText()).startsWith('Kp 3,33'), 'Kp allumé : la dernière valeur reçue est montrée');
      ok((await s.texte()).includes('Open-Meteo ne donne rien sur l’ionosphère.'), 'ionosphère : « Open-Meteo ne donne rien sur l’ionosphère. »');

      // EPN sans adresse : pas prête.
      h.ecritures.length = 0;
      await s.inter('epn').click();
      await s.bloc.locator('[data-partie="epn"] .msg').waitFor();
      ok((await s.bloc.locator('[data-partie="epn"]').innerText()).includes('La comparaison EPN n’est pas prête'), 'EPN sans adresse : la page dit « pas prête »');
      eq(h.ecritures, [], 'EPN sans adresse : aucune écriture');
      await s.bloc.locator('#mt-epn-url').fill('http://127.0.0.1:9/epn/{YYYY}/{DOY}/{SITE}.tro');
      await basculer(s, 'epn', 'true');
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.epn, corps: { enabled: true, url: 'http://127.0.0.1:9/epn/{YYYY}/{DOY}/{SITE}.tro' } }], 'interrupteur EPN avec son adresse : un seul PUT');
      ok((await s.bandeau.innerText()).includes('3 parties sur 4'), 'bandeau : « 3 parties sur 4 »');

      // Open-Meteo avec le serveur inclus : une confirmation, sans adresse.
      h.ecritures.length = 0;
      ok((await s.bloc.locator('[data-mt="open-meteo"]').innerText()).includes('Source : serveur météo inclus dans le hub'), 'Open-Meteo éteint : la source est le serveur inclus');
      await s.inter('source').click();
      await confirmer(s, 'Allumer');
      await s.bloc.locator('[data-partie="source"] .interrupteur[data-on="true"]').waitFor();
      eq(h.ecritures.filter((e) => e.methode === 'PUT'), [{ methode: 'PUT', chemin: R.src, corps: { enabled: true, active_modules: ['open-meteo'] } }], 'Open-Meteo, serveur inclus : une confirmation, un PUT, pas d\'adresse');
      await s.bloc.locator('details[data-mv="om-essai"] > summary').click();
      await s.bloc.locator('[data-mt="open-meteo"]').getByRole('button', { name: 'Essayer', exact: true }).click();
      await s.bloc.locator('[data-mt-essai="ok"]').waitFor();
      await attribution.presente(s.bloc, 'essai avec le serveur inclus', null, true);
      eq(await s.bloc.locator('[data-mt-appels]').count(), 0, 'serveur inclus : ni compteur d\'appels ni budget à surveiller');
      eq(await s.bloc.locator('details[data-mv="open-meteo"]').evaluate((e) => e.open), true, 'Open-Meteo allumé depuis son panneau : le panneau reste ouvert');
      await s.inter('source').click();
      await s.bloc.locator('.dlg').waitFor();
      const tl = await s.bloc.locator('.dlg').innerText();
      ok(!/accord|pause/.test(tl), 'éteindre le serveur inclus : la fenêtre ne parle ni d\'accord ni de pause');
      ok(tl.includes('toutes les 10 secondes') && tl.includes('docker compose --profile meteo-inclus restart open-meteo'), 'éteindre le serveur inclus : la fenêtre dit le contact qui reste et comment l\'arrêter');
      await confirmer(s, 'Éteindre');
      await s.bloc.locator('[data-partie="source"] .interrupteur[data-on="false"]').waitFor();
      // Une autre adresse : le choix est dans « Avancé », et dit d'abord ce qu'il entraîne.
      h.ecritures.length = 0;
      await s.bloc.locator('details[data-mv="om-avance"] > summary').click();
      eq(await s.bloc.locator('[data-mt-sort]').evaluate((e) => !!e.closest('[data-mv="om-avance"]')), false, 'serveur inclus : ce que voit l\'hébergeur des données n\'est pas caché dans « Avancé »');
      eq(await s.bloc.locator('#mt-om-url, #mt-om-debit, #mt-om-quota').count(), 0, 'Avancé, serveur inclus : ni adresse, ni débit, ni quota');
      eq(await s.bloc.locator('#mt-om-choix option').allInnerTexts(), ['Serveur du hub (d’origine)', 'Autre adresse, dont l’offre en ligne'], 'Avancé : deux choix de serveur');
      await s.bloc.locator('#mt-om-choix').selectOption('autre');
      const avant = (await s.bloc.locator('[data-mt-autre-avant]').innerText()).replace(/\s+/g, ' ');
      ok(avant.includes('une position arrondie') && avant.includes('l’accord de chaque propriétaire est alors exigé') && avant.includes('usage non commercial') && avant.includes('politique de confidentialité'),
        'autre adresse : avant toute validation, la page dit la position envoyée, l\'accord exigé et l\'usage non commercial');
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.id), 'mt-om-choix', 'autre adresse : le focus reste sur le choix');
      await s.bloc.locator('.save').getByRole('button', { name: 'Enregistrer' }).click();
      eq(h.ecritures, [], 'autre adresse sans adresse : « Enregistrer » n\'envoie rien');
      ok((await s.bloc.locator('.fd:has(#mt-om-url) .hint').innerText()).includes('Adresse complète (http ou https), avec {lat} et {lon}.'), 'autre adresse vide : la page dit ce qui est attendu');
      await s.bloc.locator('#mt-om-url').fill(OM_URL);
      await s.inter('source').click();
      const dlg = s.bloc.locator('.dlg');
      await dlg.waitFor();
      const td = (await dlg.innerText()).replace(/\s+/g, ' ');
      ok(td.includes('Allumer Open-Meteo ?') && td.includes('le centre d’une case de 0,1° (environ 11 km)') && td.includes('Jamais la position exacte.') &&
        td.includes('gratuit pour un usage non commercial') && td.includes('politique de confidentialité'), 'allumer Open-Meteo : le dialogue dit ce qui sort, la condition d\'usage et le rappel de confidentialité');
      eq(h.ecritures, [], 'allumer Open-Meteo : rien n\'est envoyé avant la confirmation');
      await confirmer(s, 'Allumer');
      await s.bloc.locator('[data-partie="source"] .interrupteur[data-on="true"]').waitFor();
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.src, corps: { enabled: true, active_modules: ['open-meteo'], modules: { 'open-meteo': { url: OM_URL } } } }],
        'interrupteur Open-Meteo confirmé : un seul PUT (allumé, module open-meteo, adresse)');
      ok((await s.bandeau.innerText()).includes('4 parties sur 4'), 'bandeau : « 4 parties sur 4 »');
      eq(await s.bandeau.locator('a[data-mt-vers]').evaluateAll((as) => as.map((a) => a.textContent.trim())),
        ['Open-Meteo : allumé', 'Ionosphère : allumé', 'Export SINEX-TRO : allumé', 'Comparaison avec l’EPN : allumé'], 'bandeau : une ligne par partie, avec son état');
      ok((await s.texte()).includes('Source : Open-Meteo en ligne — gratuit, réservé à l’usage non commercial'), 'Open-Meteo allumé : la source et sa condition d\'usage sont dites');
      ok(await s.bloc.locator('[data-mt-conclusion]').count() === 0, 'offre en ligne : pas de conclusion « serveur du hub » dans le bandeau');
      ok((await s.texte()).includes('Budget : 24 appels par jour au plus, 1 par minute au plus.'), 'Open-Meteo allumé : le budget d\'appels est dit');
      eq(await s.bloc.locator('[data-mt-appels]').innerText(), h.appels + ' / 24', 'Open-Meteo allumé : compteur d\'appels du jour');
      await attribution.absente(s.bloc, 'Open-Meteo allumé, aucune valeur encore');
      eq(h.sorties, [], 'tout allumé : aucune requête ne sort du hub');
      eq((h.requetes || []).filter((r) => /rovers/.test(r)), [], 'tout allumé : aucune requête ne contient « rovers »');

      // Retour au serveur du hub : un choix, « Enregistrer ». Puis de nouveau l'offre en ligne pour la suite.
      h.ecritures.length = 0;
      await s.bloc.locator('#mt-om-choix').selectOption('hub');
      eq(await s.bloc.locator('#mt-om-url').count(), 0, 'serveur du hub choisi : le champ d\'adresse disparaît');
      await s.bloc.locator('.save').getByRole('button', { name: 'Enregistrer' }).click();
      await s.bloc.locator('[data-mt-source]').filter({ hasText: 'serveur météo inclus dans le hub' }).waitFor();
      eq(h.ecritures.filter((e) => e.methode === 'PUT'), [{ methode: 'PUT', chemin: R.src, corps: { modules: { 'open-meteo': { url: '' } } } }], 'retour au serveur du hub : un PUT, adresse vide ; le hub remet la sienne');
      eq(h.src.url, URL_HUB, 'retour au serveur du hub : c\'est bien lui');
      h.src.url = OM_URL;
      await s.page.evaluate(() => window.Vigie.rafraichir());
      await s.bloc.locator('[data-mt-appels]').waitFor();

      // Éteindre : confirmation pour ce qui efface des données, annulation sans écriture.
      h.ecritures.length = 0;
      await s.inter('source').click();
      await dlg.waitFor();
      const te = (await dlg.innerText()).replace(/\s+/g, ' ');
      ok(te.includes('Éteindre Open-Meteo ?') && te.includes('Effacé : les valeurs météo gardées.') && te.includes('Gardé : les accords des propriétaires ; le compteur d’appels du jour ; une pause demandée par Open-Meteo.'),
        'éteindre Open-Meteo : le dialogue dit ce qui est effacé et ce qui est gardé');
      await dlg.getByRole('button', { name: /Annuler|Fermer/ }).first().click();
      await dlg.waitFor({ state: 'detached' });
      eq(h.ecritures, [], 'éteindre Open-Meteo puis annuler : aucune écriture');
      await s.inter('source').click();
      await confirmer(s, 'Éteindre');
      await s.bloc.locator('[data-partie="source"] .interrupteur[data-on="false"]').waitFor();
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.src, corps: { enabled: false } }], 'éteindre Open-Meteo confirmé : un seul PUT');
      h.ecritures.length = 0;
      await s.inter('roti').click();
      await dlg.waitFor();
      ok((await dlg.innerText()).includes('Effacé : les mesures ROTI gardées et le dernier indice Kp reçu.'), 'éteindre l\'ionosphère : le dialogue dit ce qui est effacé');
      await confirmer(s, 'Éteindre');
      await s.bloc.locator('[data-partie="roti"] .interrupteur[data-on="false"]').waitFor();
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.iono, corps: { enabled: false, elevation_mask_deg: 15, kp_enabled: true, kp_url: 'http://127.0.0.1:9/kp.json' } }], 'éteindre l\'ionosphère : un seul PUT');
      eq(await s.inter('kp').getAttribute('data-on'), 'false', 'ionosphère éteinte : l\'indice Kp est montré coupé (il en dépend)');
      ok((await s.bloc.locator('[data-mt-kp="attente"]').innerText()).includes('Réglé : il reprendra avec la mesure de l’ionosphère, si vous le choisissez en l’allumant.'), 'ionosphère éteinte, Kp réglé : la page le dit');
      h.ecritures.length = 0;
      await s.inter('kp').click();
      await s.bloc.locator('[data-partie="kp"] .msg').waitFor();
      ok((await s.bloc.locator('[data-partie="kp"]').innerText()).includes('allumez-la d’abord'), 'Kp sans l\'ionosphère : la page dit quoi allumer d\'abord');
      eq(h.ecritures, [], 'Kp sans l\'ionosphère : aucune écriture');

      // Rallumer le ROTI alors qu'un indice Kp est resté réglé : cela ferait reprendre un téléchargement.
      // La page le dit avant, n'envoie rien sans choix, et laisse allumer sans le Kp.
      h.lectures.length = 0;
      await s.inter('roti').click();
      await dlg.waitFor();
      const tr = (await dlg.innerText()).replace(/\s+/g, ' ');
      ok(tr.includes('Allumer la mesure de l’ionosphère ?') && tr.includes('L’indice Kp est déjà réglé sur ce hub.') && tr.includes('le hub téléchargera de nouveau son fichier') &&
        tr.includes('Aucune position n’est envoyée.') && tr.includes('le hub ne contacte aucun service'), 'rallumer le ROTI, Kp resté réglé : la fenêtre dit que le Kp reprendrait, et ce qui sortirait');
      eq(await dlg.locator('.pied button').evaluateAll((bs) => bs.map((b) => b.textContent.trim())), ['Annuler', 'Sans l’indice Kp', 'Avec l’indice Kp'], 'rallumer le ROTI, Kp resté réglé : trois choix');
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.textContent.trim()), 'Annuler', 'rallumer le ROTI : la fenêtre s\'ouvre sur « Annuler »');
      eq(h.ecritures, [], 'rallumer le ROTI, Kp resté réglé : rien n\'est envoyé avant le choix');
      await dlg.getByRole('button', { name: 'Annuler', exact: true }).click();
      await dlg.waitFor({ state: 'detached' });
      eq(h.ecritures, [], 'rallumer le ROTI puis annuler : aucune écriture');
      eq(await s.inter('roti').getAttribute('data-on'), 'false', 'rallumer le ROTI puis annuler : il reste coupé');
      await s.inter('roti').click();
      await confirmer(s, 'Sans l’indice Kp');
      await s.bloc.locator('[data-partie="roti"] .interrupteur[data-on="true"]').waitFor();
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.iono, corps: { enabled: true, elevation_mask_deg: 15, kp_enabled: false, kp_url: 'http://127.0.0.1:9/kp.json' } }],
        'rallumer le ROTI « sans l\'indice Kp » : un seul PUT, Kp éteint, son adresse gardée');
      eq(await s.inter('kp').getAttribute('data-on'), 'false', 'rallumer le ROTI « sans l\'indice Kp » : le Kp reste coupé');
      await s.page.evaluate(() => window.Vigie.relire());
      await s.page.waitForTimeout(300);
      ok(!h.lectures.includes(R.kp), 'rallumer le ROTI « sans l\'indice Kp » : la page ne lit pas l\'indice (aucun téléchargement déclenché)');
      // Même départ, autre choix : « Avec l'indice Kp ».
      h.iono.enabled = false; h.iono.kp_enabled = true;
      await s.page.evaluate(() => window.Vigie.rafraichir());
      await s.bloc.locator('[data-mt-kp="attente"]').waitFor();
      h.ecritures.length = 0; h.lectures.length = 0;
      await s.inter('roti').click();
      await confirmer(s, 'Avec l’indice Kp');
      await s.bloc.locator('[data-partie="kp"] .interrupteur[data-on="true"]').waitFor();
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.iono, corps: { enabled: true, elevation_mask_deg: 15, kp_enabled: true, kp_url: 'http://127.0.0.1:9/kp.json' } }],
        'rallumer le ROTI « avec l\'indice Kp » : un seul PUT, Kp allumé');
      ok(h.lectures.includes(R.kp), 'rallumer le ROTI « avec l\'indice Kp » : l\'indice est lu, après le choix seulement');

      // Refus du hub depuis une fenêtre : elle se ferme, la page dit le refus, l'état montré reste le vrai.
      h.ecritures.length = 0; h.refuser = 'refus d\'essai du faux hub';
      await s.inter('roti').click();
      await confirmer(s, 'Éteindre');
      await dlg.waitFor({ state: 'detached' });
      // Le message de l'allumage qui précède est encore à l'écran : on attend celui du refus, pas « un message ».
      await s.bloc.locator('[data-partie="roti"] .msg').filter({ hasText: 'Le hub a refusé' }).waitFor();
      ok((await s.bloc.locator('[data-partie="roti"]').innerText()).includes('Le hub a refusé : refus d’essai du faux hub') || (await s.bloc.locator('[data-partie="roti"]').innerText()).includes('Le hub a refusé : refus d\'essai du faux hub'),
        'refus du hub après une fenêtre : la fenêtre se ferme et la page dit le refus');
      eq(await s.inter('roti').getAttribute('data-on'), 'true', 'refus du hub : l\'interrupteur montre l\'état vrai (toujours allumé)');
      h.refuser = null;
      await s.fermer();
    }

    // ------------------------------------------------------------ 3. lecteur : il voit, il ne change rien
    for (const role of ['viewer', 'operator']) {
      const h = hubNeuf({ role }), s = await ouvrir(h);
      eq(await s.bloc.locator('[role=switch]').count(), 0, role + ' : aucun interrupteur actionnable');
      eq(await s.bloc.locator('.interrupteur[role=img]').evaluateAll((es) => es.map((e) => e.getAttribute('aria-label'))),
        ['Météo et ionosphère : éteint', 'Open-Meteo : éteint', 'Agitation mesurée par vos bases (ROTI) : éteint', 'Indice Kp de la NOAA : éteint', 'Export SINEX-TRO : éteint', 'Comparaison avec l’EPN : éteint'], role + ' : l\'interrupteur d\'ensemble et les cinq de détail sont des images qui disent l\'état');
      eq(await s.bloc.locator('.save').count(), 0, role + ' : pas de barre « Enregistrer »');
      eq(await s.bloc.locator('main input:not([disabled]), main select:not([disabled])').count(), 0, role + ' : aucun champ modifiable');
      ok((await s.texte()).includes('Seul un administrateur peut changer ces réglages.'), role + ' : la page dit qui peut changer');
      eq(h.ecritures, [], role + ' : aucune écriture');
      await s.fermer();
    }

    // ------------------------------------------------------------ 4. une phrase par état, liste lue dans le serveur
    {
      const c = fs.readFileSync(SRC_C, 'utf8');
      const corps = c.slice(c.indexOf('static const char *etat_nom('), c.indexOf('static const char *exec_statut_nom('));
      const duServeur = Array.from(new Set((corps.match(/return[^;]*;/g) || []).join(' ').match(/"[a-z_]+"/g).map((x) => x.slice(1, -1))));
      ok(/"illisible"/.test(c), 'le serveur rend aussi l\'état « illisible »');
      duServeur.push('illisible');
      const h = hubNeuf();
      Object.assign(h.src, { enabled: true, active_modules: ['open-meteo'], url: OM_URL });
      const s = await ouvrir(h);
      const dePage = await s.page.evaluate(() => window.VigieMeteoSource.ETATS);
      eq(dePage.slice().sort(), duServeur.slice().sort(), 'la page connaît exactement les états que le serveur rend (' + duServeur.length + ')');
      const vues = {};
      for (const etat of duServeur.filter((e) => e !== 'eteint' && e !== 'inactif')) {
        h.etat = { state: etat, next_call_in_s: 25988, consecutive_failures: 3, last_data_age_s: 15000, last_http_status: etat === 'rejet_source' ? 400 : 429, last_error: BRUT };
        await s.page.evaluate(() => window.Vigie.rafraichir());
        const z = s.bloc.locator('[data-mt-etat="' + etat + '"]');
        await z.waitFor();
        const phrase = (await z.locator('.msg').innerText()).trim();
        ok(phrase.length >= 10 && phrase !== etat && !/[a-z]_[a-z]/.test(phrase) && !/undefined|NaN|\[object/.test(phrase), 'état « ' + etat + ' » : une phrase (« ' + phrase.slice(0, 60) + '… »)');
        ok(!vues[phrase], 'état « ' + etat + ' » : sa phrase n\'est celle d\'aucun autre état');
        vues[phrase] = etat;
        const t = await s.texte();
        ok(!t.includes('brut_de_la_source') && !t.includes('WeatherVariable'), 'état « ' + etat + ' » : le texte brut de l\'erreur de la source n\'est pas montré');
        if (etat === 'limite') {
          ok(phrase.includes('Reprise dans 7 h 13.'), 'pause de 25 988 s demandée par la source : la page dit « Reprise dans 7 h 13 »');
          ok(phrase.includes('Éteindre et rallumer n’y change rien.'), 'pause demandée par la source : la page dit qu\'éteindre et rallumer n\'y change rien');
        }
        if (etat === 'panne') ok(phrase.includes('3 échecs') && phrase.includes('7 h 13'), 'panne : nombre d\'échecs et délai avant le nouvel essai');
        const reprendre = await z.getByRole('button', { name: 'Reprendre', exact: true }).count();
        eq(reprendre, etat === 'suspendue' || etat === 'illisible' ? 1 : 0, 'état « ' + etat + ' » : bouton « Reprendre » ' + (etat === 'suspendue' || etat === 'illisible' ? 'présent' : 'absent'));
        if (reprendre) {
          h.ecritures.length = 0;
          await z.getByRole('button', { name: 'Reprendre', exact: true }).click();
          await attendreEcritures(h, 1);
          eq(h.ecritures, [{ methode: 'PUT', chemin: R.src, corps: { resume_module: 'open-meteo' } }], 'état « ' + etat + ' » : « Reprendre » envoie un seul PUT de reprise');
          await s.bloc.locator('[data-mt-etat="en_attente"]').waitFor();
        }
      }
      // Sans délai restant connu, la fin de la pause sert de repère.
      h.etat = { state: 'limite', next_call_in_s: 0, limit_until: Math.floor(Date.now() / 1000) + 25988 };
      await s.page.evaluate(() => window.Vigie.rafraichir());
      await s.bloc.locator('[data-mt-etat="limite"]').waitFor();
      ok(/Reprise dans 7 h 1[23]\./.test(await s.bloc.locator('[data-mt-etat="limite"] .msg').innerText()), 'pause de 25 988 s, donnée par sa fin : la page dit encore les heures');
      // Hub éteint ou sans source choisie : pas de bloc d'état.
      h.etat = null;
      await s.fermer();
    }

    // ------------------------------------------------------------ 5. liste blanche : un autre module n'est jamais montré
    for (const actif of [false, true]) {
      const h = hubNeuf({ autres: [['meteo-france', 'Météo-France'], ['essai', 'Module d\'essai']] });
      if (actif) Object.assign(h.src, { enabled: true, active_modules: ['meteo-france'], url: '' });
      const s = await ouvrir(h);
      const html = await s.page.evaluate(() => document.documentElement.outerHTML);
      const quoi = actif ? 'hub réglé à la main sur un autre module' : 'autre module dans la liste du hub';
      ok(!/m[ée]t[ée]o[\s_-]*france/i.test(html), quoi + ' : la chaîne « Météo-France » n\'est nulle part dans la page');
      ok(!/Module d'essai|Module d’essai/.test(html), quoi + ' : le module d\'essai n\'est pas montré non plus');
      eq(await s.bloc.locator('[data-partie="source"]').count(), 1, quoi + ' : un seul panneau de source');
      if (actif) {
        eq(await s.bloc.locator('[data-partie="source"] [role=switch]').count(), 0, quoi + ' : pas d\'interrupteur actionnable (la page ne change pas ce réglage)');
        ok((await s.texte()).includes('Ce hub est réglé à la main sur une autre source. Cette page ne la montre pas et ne la change pas.'), quoi + ' : la page le dit, sans la nommer');
        ok((await s.bandeau.innerText()).includes('Autre source météo : allumé'), quoi + ' : le bandeau compte la partie comme allumée');
        eq(await s.bloc.locator('#mt-om-url').count(), 0, quoi + ' : pas de champ d\'adresse');
      }
      eq(h.ecritures, [], quoi + ' : aucune écriture');
      await s.fermer();
    }

    // ------------------------------------------------------------ 6. essai : cinq lieux publics, un appel, mention d'origine
    {
      const h = hubNeuf();
      Object.assign(h.src, { enabled: true, active_modules: ['open-meteo'], url: OM_URL });
      h.etat = { state: 'ok', last_data_age_s: 1200 };
      const s = await ouvrir(h), source = s.bloc.locator('[data-mt="open-meteo"]');
      eq(await s.bloc.locator('#mt-om-lieu option').evaluateAll((os) => os.map((o) => o.textContent)), ['Paris', 'Bruxelles', 'Madrid', 'Berlin', 'Rome'], 'essai : cinq lieux publics, dans une liste');
      eq(await source.locator('.reg:has(#mt-om-lieu) input').count(), 0, 'essai : aucun champ libre (ni latitude, ni longitude, ni adresse)');
      ok((await s.texte()).includes('Dernier relevé réussi il y a 20 min'), 'source en service : âge du dernier relevé réussi');
      await attribution.absente(s.bloc, 'avant l\'essai');
      await s.bloc.locator('#mt-om-lieu').selectOption('Madrid');
      await source.getByRole('button', { name: 'Essayer', exact: true }).click();
      await s.bloc.locator('[data-mt-essai="ok"]').waitFor();
      eq(h.ecritures, [{ methode: 'POST', chemin: R.essai, corps: { lat: 40.4168, lon: -3.7038 } }], 'essai : un seul POST, avec les coordonnées publiques du lieu choisi');
      const v = (await s.bloc.locator('[data-mt-valeurs]').innerText()).replace(/\s+/g, ' ');
      ok(v.includes('pression 1 013,2 hPa') && v.includes('température 7,4 °C') && v.includes('humidité 81 %') && /Dernière analyse : \d\d\/\d\d \d\d:\d\d UTC/.test(v), 'essai réussi : pression, température, humidité et heure de l\'analyse (« ' + v + ' »)');
      ok((await s.texte()).includes('Réponse reçue pour Madrid.'), 'essai réussi : la page le dit, avec le lieu');
      await attribution.presente(source, 'essai réussi', null);
      await s.bloc.locator('[data-mt-appels]').filter({ hasText: '1 / 24' }).waitFor();
      ok(true, 'essai : l\'appel est compté (1 / 24)');
      // Valeur absente du modèle : « non fourni par ce modèle », jamais un zéro.
      h.essai = { json: { module: 'open-meteo', result: 'ok', observation: { t_valid: 1798020000, p_hpa: 990.5, t_c: null, rh_pct: null, h_ref_m: 38 }, message: '', retry_in_s: 0, http_status: 200 } };
      await source.getByRole('button', { name: 'Essayer', exact: true }).click();
      await s.bloc.locator('[data-mt-valeurs]').filter({ hasText: '990,5' }).waitFor();
      ok((await s.bloc.locator('[data-mt-valeurs]').innerText()).includes('température non fourni par ce modèle'), 'essai : une valeur absente est dite « non fourni par ce modèle »');
      // Chaque résultat a sa phrase ; le message brut du hub ou de la source n'est jamais montré.
      const phrases = {};
      for (const res of ['sans_donnee', 'rejetee', 'refus', 'echec', 'debit', 'attente', 'quota', 'suspendue', 'occupe', 'cle_illisible', 'erreur', 'rejet_source', 'resultat_inconnu']) {
        h.essai = { json: { module: 'open-meteo', result: res, observation: null, message: BRUT, retry_in_s: 25988, http_status: 400 } };
        await source.getByRole('button', { name: 'Essayer', exact: true }).click();
        const z = s.bloc.locator('[data-mt-essai="' + res + '"]');
        await z.waitFor();
        const phrase = (await z.innerText()).trim();
        ok(phrase.length >= 10 && phrase !== res && !/[a-z]_[a-z]/.test(phrase) && !phrase.includes('brut_de_la_source') && !/undefined|NaN/.test(phrase), 'essai « ' + res + ' » : une phrase, sans le texte brut (« ' + phrase.slice(0, 50) + '… »)');
        if (res === 'debit' || res === 'attente') ok(phrase.includes('7 h 13'), 'essai « ' + res + ' » : le délai est dit en heures');
        phrases[res] = phrase;
        await attribution.absente(s.bloc, 'essai « ' + res + ' » (aucune valeur montrée)');
      }
      h.essai = { status: 409, json: { error: 'essai refusé : cette case contient une base qui n\'a pas donné son accord ; rien n\'est envoyé', code: 'conflict' } };
      await source.getByRole('button', { name: 'Essayer', exact: true }).click();
      await s.bloc.locator('[data-mt-essai="sansAccord"]').waitFor();
      ok((await s.bloc.locator('[data-mt-essai]').innerText()).includes('Ce lieu est dans la case d’une base sans accord : essai refusé.'), 'essai dans la case d\'une base sans accord : la page dit le refus');
      // Le refus n'est pas reconnu à un mot du message : un autre texte donne la même phrase tant que la
      // source est allumée (le hub ne refuse alors que pour l'accord).
      h.essai = { status: 409, json: { error: 'refus, autre formulation', code: 'conflict' } };
      await source.getByRole('button', { name: 'Essayer', exact: true }).click();
      await s.page.waitForTimeout(400);
      eq(await s.bloc.locator('[data-mt-essai]').getAttribute('data-mt-essai'), 'sansAccord', 'essai refusé (409), message écrit autrement : toujours la phrase de l\'accord');
      ok(!(await s.texte()).includes('autre formulation'), 'essai refusé : le texte du refus du hub n\'est pas montré tel quel');
      // Source éteinte entre-temps (par une autre personne) : le hub refuse aussi par 409. La page relit le
      // hub, montre « éteint » et ne parle pas d'accord.
      h.src.enabled = false;
      h.essai = { status: 409, json: { error: 'essai refusé : allumez les sources météo et choisissez ce module, avec son adresse', code: 'conflict' } };
      await source.getByRole('button', { name: 'Essayer', exact: true }).click();
      await s.bloc.locator('[data-partie="source"] .interrupteur[data-on="false"]').waitFor();
      eq(await s.bloc.locator('[data-mt-essai]').count(), 0, 'essai refusé parce que la source a été éteinte ailleurs : pas de résultat d\'essai affiché');
      ok(!(await s.texte()).includes('base sans accord'), 'source éteinte ailleurs : la page ne parle pas d\'accord');
      ok((await s.bloc.locator('[data-mt="open-meteo"] [data-mt-resume]').innerText()).includes('éteint'), 'source éteinte ailleurs : le panneau dit « éteint »');
      eq(h.sorties, [], 'essai : aucune requête ne sort du hub (les deux liens de la mention ne sont pas suivis)');
      await s.fermer();
    }

    // ------------------------------------------------------------ 7. champs : « Enregistrer » n'envoie que ce qui change
    {
      const h = hubNeuf();
      Object.assign(h.src, { url: OM_URL });
      const s = await ouvrir(h);
      const barre = s.bloc.locator('.save');
      eq(await barre.isVisible(), false, 'barre « Enregistrer » : cachée tant qu\'aucun champ n\'a changé (les interrupteurs s\'appliquent au clic)');
      await s.bloc.locator('details[data-mv="om-avance"] > summary').click();
      await s.bloc.locator('#mt-om-quota').fill('20000');
      ok((await s.bloc.locator('.fd:has(#mt-om-quota) .hint').innerText()).includes('9 600 au plus avec Open-Meteo en ligne'), 'quota au-dessus de 9 600 avec Open-Meteo en ligne : refusé, avec la raison');
      await barre.getByRole('button', { name: 'Enregistrer' }).click();
      await s.page.waitForTimeout(200);
      eq(h.ecritures, [], 'quota refusé : « Enregistrer » n\'envoie rien');
      await s.bloc.locator('#mt-om-quota').fill('500');
      await s.bloc.locator('#mt-om-grille').fill('0,25');
      await s.bloc.locator('details[data-mv="tropo-avance"] > summary').click();
      await s.bloc.locator('#mt-tro-agence').fill('ABC');
      ok((await barre.innerText()).includes('3 changements à enregistrer.'), 'barre : compte des changements');
      await barre.getByRole('button', { name: 'Enregistrer' }).click();
      await attendreEcritures(h, 2);
      await s.bloc.locator('.save').waitFor({ state: 'hidden' });
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.src, corps: { grid_deg: 0.25, modules: { 'open-meteo': { daily_quota: 500 } } } },
        { methode: 'PUT', chemin: R.tro, corps: { enabled: false, agency: 'ABC' } }], '« Enregistrer » : un PUT par réglage touché, avec les seuls champs changés, sans rien allumer');
      eq(await s.inter('source').getAttribute('data-on'), 'false', 'enregistrer des champs n\'allume rien');
      // Adresse : modèle refusé, modèle à nommer.
      await s.bloc.locator('#mt-om-url').fill('https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}');
      ok((await s.bloc.locator('.fd:has(#mt-om-url) .hint').innerText()).includes('nommez un modèle'), 'adresse en ligne sans « models= » : refusée, avec la raison');
      await s.bloc.locator('#mt-om-url').fill('https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&models=arome_france');
      ok((await s.bloc.locator('.fd:has(#mt-om-url) .hint').innerText()).includes('Ce modèle n’est pas accepté sur ce hub.'), 'adresse nommant un modèle écarté : refusée');
      await barre.getByRole('button', { name: 'Annuler' }).click();
      await barre.waitFor({ state: 'hidden' });
      eq(await s.bloc.locator('#mt-om-url').inputValue(), OM_URL, '« Annuler » remet l\'adresse gardée par le hub');
      await s.fermer();
    }
    // Adresse réglée à la main (ce n'est pas Open-Meteo en ligne) ; réglage gardé illisible.
    {
      const h = hubNeuf();
      Object.assign(h.src, { enabled: true, active_modules: ['open-meteo'], url: 'http://127.0.0.1:9/v1/forecast?latitude={lat}&longitude={lon}' });
      const s = await ouvrir(h);
      eq(await s.bloc.locator('[data-mt-source]').innerText(), 'Source : adresse réglée à la main', 'hub réglé sur une autre adresse : « adresse réglée à la main »');
      ok(!/Serveur local|Local server/.test(await s.texte()), 'le choix « Serveur local » n\'est pas proposé dans ce lot');
      await s.fermer();
      const h2 = hubNeuf();
      h2.src.illisible = true; h2.iono.setting_unreadable = true;
      const s2 = await ouvrir(h2);
      eq(await s2.bloc.locator('[data-mt-illisible]').count(), 2, 'réglage gardé illisible : la page le dit dans chaque panneau concerné');
      ok((await s2.texte()).includes('Réglage gardé illisible : tout reste éteint.'), 'réglage gardé illisible : « tout reste éteint »');
      eq(await s2.bloc.locator('[data-partie="source"] [role=switch], [data-partie="roti"] [role=switch]').count(), 0, 'réglage gardé illisible : pas d\'interrupteur actionnable sur ce réglage');
      await s2.bloc.getByRole('button', { name: 'Enregistrer les réglages d’origine' }).click();
      await attendreEcritures(h2, 1);
      eq(h2.ecritures, [{ methode: 'PUT', chemin: R.src, corps: { enabled: false } }], 'réglage gardé illisible : un geste réécrit les réglages d\'origine, éteints');
      await s2.fermer();
    }

    // ------------------------------------------------------------ 8. clavier
    {
      const h = hubNeuf(), s = await ouvrir(h);
      await s.inter('sinex-tro').focus();
      await s.page.keyboard.press('Space');
      await s.bloc.locator('[data-partie="sinex-tro"] .interrupteur[data-on="true"]').waitFor();
      eq(h.ecritures.length, 1, 'clavier : Espace sur un interrupteur l\'allume (un PUT)');
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.getAttribute('data-ms')), 'sinex-tro', 'clavier : le focus reste sur l\'interrupteur après le rendu');
      await s.page.keyboard.press('Enter');
      await s.bloc.locator('[data-partie="sinex-tro"] .interrupteur[data-on="false"]').waitFor();
      eq(h.ecritures.length, 2, 'clavier : Entrée l\'éteint (un PUT de plus)');
      // Tabulation : chaque interrupteur s'atteint au clavier, dans l'ordre de la page.
      await s.bloc.locator('main').evaluate((m) => { m.tabIndex = -1; m.focus(); });
      const ordre = [];
      for (let i = 0; i < 40 && ordre.length < 5; i++) {
        await s.page.keyboard.press('Tab');
        const c = await s.page.evaluate(() => document.activeElement && document.activeElement.getAttribute('data-ms'));
        if (c) ordre.push(c);
      }
      eq(ordre, ['source', 'roti', 'kp', 'sinex-tro', 'epn'], 'clavier : la tabulation passe par les cinq interrupteurs, dans l\'ordre');
      const contour = await s.inter('epn').evaluate((e) => { const c = getComputedStyle(e); return c.outlineStyle !== 'none' || c.boxShadow !== 'none'; });
      ok(contour, 'clavier : l\'interrupteur qui a le focus se voit');
      await s.fermer();
    }

    // ------------------------------------------------------------ 9. quatre palettes, 390 et 1440 px, anglais
    for (const pal of [['dark', false], ['light', false], ['dark', true], ['light', true]]) {
      for (const largeur of [1440, 390]) {
        const h = hubNeuf();
        Object.assign(h.tro, { enabled: true });
        const s = await ouvrir(h, { theme: pal[0], daltonien: pal[1], largeur, hauteur: largeur === 390 ? 844 : 900 });
        const quoi = (pal[0] === 'dark' ? 'sombre' : 'clair') + (pal[1] ? ' daltonien' : '') + ', ' + largeur + ' px';
        const c = await s.page.evaluate(() => {
          const lire = (cle) => { const e = document.querySelector('[data-lang]:not([hidden]) [data-partie="' + cle + '"] .interrupteur'); const st = getComputedStyle(e); return [st.backgroundColor, st.boxShadow + '|' + st.outlineStyle]; };
          const lum = (rgb) => { const m = rgb.match(/[\d.]+/g).map(Number).slice(0, 3).map((v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4); }); return 0.2126 * m[0] + 0.7152 * m[1] + 0.0722 * m[2]; };
          const on = lire('sinex-tro'), off = lire('epn');
          const fond = getComputedStyle(document.querySelector('[data-lang]:not([hidden]) [data-mt="troposphere"]')).backgroundColor;
          const l1 = lum(on[0]), l2 = lum(fond);
          return { on: on[0], off: off[0], contraste: (Math.max(l1, l2) + 0.05) / (Math.min(l1, l2) + 0.05), deborde: document.documentElement.scrollWidth - window.innerWidth };
        });
        ok(c.on !== c.off, quoi + ' : l\'interrupteur allumé n\'a pas la couleur de l\'interrupteur coupé (' + c.off + ' → ' + c.on + ')');
        ok(c.contraste >= 3, quoi + ' : l\'interrupteur allumé se détache du panneau (contraste ' + c.contraste.toFixed(1) + ')');
        ok(c.deborde <= 0, quoi + ' : la page ne déborde pas en largeur');
        if (largeur === 390) {
          eq(await s.bloc.locator('section[data-mt] > details').evaluateAll((ds) => ds.map((d) => d.getAttribute('data-mv') + '=' + d.open)),
            ['open-meteo=true', 'ionosphere=true', 'troposphere=true'], quoi + ' : les trois volets sont ouverts d\'origine, sans rien toucher');
          // Les six interrupteurs se voient sans rien ouvrir, et chacun a une zone de toucher d'au moins
          // 44 × 44 px : un doigt posé 10 px au-dessus, au-dessous ou sur le bord l'atteint encore.
          // Les panneaux glissent vers le haut à l'arrivée (« rise ») : mesurés une fois en place, sinon l'arrondi du
          // mouvement donne 21,9999 px pour un interrupteur de 22 px.
          await s.page.evaluate(() => Promise.all(document.getAnimations().filter((a) => a.animationName === 'rise').map((a) => a.finished)));
          const cibles = await s.bloc.locator('button[role=switch]').evaluateAll((bs) => bs.map((b) => {
            b.scrollIntoView({ block: 'center' });
            const r = b.getBoundingClientRect(), cx = r.left + r.width / 2, cy = r.top + r.height / 2;
            const touche = (x, y) => { const e = document.elementFromPoint(x, y); return !!e && (e === b || b.contains(e)); };
            return { cle: b.getAttribute('data-ms') || b.id, vu: r.width >= 38 && r.height >= 22 && r.top >= 0 && r.bottom <= window.innerHeight,
              zone: touche(cx, cy) && touche(cx, cy - 21) && touche(cx, cy + 21) && touche(cx - 21, cy) && touche(cx + 21, cy) && touche(cx - 21, cy - 21) && touche(cx + 21, cy + 21) };
          }));
          eq(cibles.map((c) => c.cle + (c.vu ? '' : ' caché')), ['maitre', 'source', 'roti', 'kp', 'sinex-tro', 'epn'], quoi + ' : l\'interrupteur d\'ensemble et les cinq de détail sont visibles sans rien ouvrir');
          eq(cibles.filter((c) => !c.zone).map((c) => c.cle), [], quoi + ' : chaque interrupteur a une zone de toucher d\'au moins 44 × 44 px');
        }
        eq(h.sorties, [], quoi + ' : aucune requête ne sort du hub');
        await s.fermer();
      }
    }
    {
      const h = hubNeuf(), s = await ouvrir(h, { langue: 'en' });
      eq(await s.bloc.locator('#mt-etat').innerText(), 'Weather and ionosphere: off', 'anglais : « Weather and ionosphere: off »');
      const t = await s.texte();
      ok(t.includes('What weather and the ionosphere change for your bases. Nothing replaces your GNSS measurements.') && t.includes('Everything is off: the hub contacts no weather service.') && t.includes('No position is sent.') && t.includes('at Amazon, in the United States'), 'anglais : phrase de tête et page éteinte');
      eq(await s.inter('kp').getAttribute('aria-label'), 'NOAA Kp index: off', 'anglais : nom et état de l\'interrupteur');
      ok(!/[A-ZÀ-Ý]{2,}\s+[A-ZÀ-Ý]{4,}/.test(t.replace(/SINEX-TRO|EPN|ROTI|NOAA SWPC|UTC|CC BY|GNSS|RTKC|NTRIP|VBS/g, '')), 'aucun libellé tout en majuscules');
      await s.fermer();
    }

    // ------------------------------------------------------------ 10. menu, Index et raccourcis
    {
      const h = hubNeuf(), s = await ouvrir(h, { ancre: '#troposphere' });
      const sous = await s.bloc.locator('.subs a').evaluateAll((as) => as.map((a) => [a.getAttribute('href'), a.textContent.trim()]));
      eq(sous[sous.length - 1], ['meteo.html', 'Météo et ionosphère'], 'menu Réseau : « Météo et ionosphère » est la dernière sous-rubrique');
      eq(await s.bloc.locator('.subs a[aria-current]').evaluateAll((as) => as.map((a) => a.getAttribute('href'))), ['meteo.html'], 'menu Réseau : la sous-rubrique ouverte est marquée');
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.id), 'troposphere', 'raccourci meteo.html#troposphere : le panneau « Troposphère » prend le focus');
      const index = await s.page.evaluate(() => {
        const b = Array.from(document.querySelectorAll('[data-lang]:not([hidden]) button')).filter((x) => /Index/.test(x.textContent))[0];
        if (!b) { return null; }
        b.click();
        return Array.from(document.querySelectorAll('dialog.index-fonctions a')).map((a) => [a.getAttribute('href'), a.textContent.trim()]).filter((l) => l[0].indexOf('meteo.html') === 0);
      });
      eq(index, [['meteo.html', 'Météo et ionosphère'], ['meteo.html#maitre', 'Tout allumer ou tout éteindre'], ['meteo.html#open-meteo', 'Open-Meteo'], ['meteo.html#bases', 'Bases couvertes par la météo'], ['meteo.html#ionosphere', 'Ionosphère · ROTI et indice Kp'], ['meteo.html#troposphere', 'Troposphère · SINEX-TRO et EPN']],
        'Index : la page et ses cinq raccourcis (un clic pour ouvrir l\'Index, un clic pour arriver)');
      await s.fermer();
    }

    // ------------------------------------------------------------ captures (à la demande)
    if (CAPTURES) {
      // Page entière : la fenêtre prend la hauteur du contenu (pas de barre collante au milieu), animations finies.
      const photo = async (s, fichier) => {
        await s.page.waitForTimeout(900);
        const t = await s.page.evaluate(() => [window.innerWidth, document.documentElement.scrollHeight]);
        await s.page.setViewportSize({ width: t[0], height: Math.max(t[1], 600) });
        await s.page.waitForTimeout(200);
        await s.page.screenshot({ path: fichier });
      };
      fs.mkdirSync(CAPTURES, { recursive: true });
      for (const largeur of [1440, 390]) {
        const h = hubNeuf();
        let s = await ouvrir(h, { largeur, hauteur: largeur === 390 ? 844 : 900, dpr: 2 });
        await photo(s, path.join(CAPTURES, 'meteo-eteinte-' + largeur + '.png'));
        await s.fermer();
        Object.assign(h.src, { enabled: true, active_modules: ['open-meteo'], url: OM_URL });
        h.etat = { state: 'ok', last_data_age_s: 1200 }; h.appels = 6;
        Object.assign(h.iono, { enabled: true, kp_enabled: true, kp_url: 'http://127.0.0.1:9/kp.json' });
        Object.assign(h.tro, { enabled: true });
        Object.assign(h.epn, { enabled: true, url: 'http://127.0.0.1:9/epn/{YYYY}/{DOY}/{SITE}.tro' });
        // Hub neuf, éteint, en anglais ; puis météo allumée avec le serveur inclus, son panneau ouvert, puis en panne.
        const sn = await ouvrir(hubNeuf(), { largeur, hauteur: largeur === 390 ? 844 : 900, dpr: 2, langue: 'en' });
        await photo(sn, path.join(CAPTURES, 'meteo-eteinte-' + largeur + '-anglais.png'));
        await sn.fermer();
        const h0 = hubNeuf({ allume: true });
        h0.etat = { state: 'ok', last_data_age_s: 780, last_http_status: 200 };
        for (const [nom, langue] of [['', 'fr'], ['-anglais', 'en']]) {
          const s0 = await ouvrir(h0, { largeur, hauteur: largeur === 390 ? 844 : 900, dpr: 2, langue });
          await photo(s0, path.join(CAPTURES, 'meteo-incluse-' + largeur + nom + '.png'));
          if (!nom) {
            await s0.page.setViewportSize({ width: largeur, height: 900 });
            await s0.bloc.locator('details[data-mv="open-meteo"] > summary').click();
            await s0.bloc.locator('details[data-mv="om-avance"] > summary').click();
            await photo(s0, path.join(CAPTURES, 'meteo-incluse-avance-' + largeur + '.png'));
            await s0.bloc.locator('#mt-om-choix').selectOption('autre');
            await photo(s0, path.join(CAPTURES, 'meteo-autre-adresse-' + largeur + '.png'));
          }
          await s0.fermer();
        }
        h0.etat = { state: 'panne', last_http_status: 200, next_call_in_s: 60, last_data_age_s: 9000 };
        // Serveur inclus, en clair : un essai avec sa mention, puis la fenêtre d'arrêt.
        const hc = hubNeuf({ allume: true });
        hc.etat = { state: 'ok', last_data_age_s: 780, last_http_status: 200 };
        const sc = await ouvrir(hc, { largeur, hauteur: largeur === 390 ? 844 : 900, dpr: 2, theme: 'light' });
        await sc.bloc.locator('details[data-mv="open-meteo"] > summary').click();
        await sc.bloc.locator('details[data-mv="om-essai"] > summary').click();
        await sc.bloc.locator('[data-mt="open-meteo"]').getByRole('button', { name: 'Essayer', exact: true }).click();
        await sc.bloc.locator('[data-mt-essai="ok"]').waitFor();
        await photo(sc, path.join(CAPTURES, 'meteo-incluse-' + largeur + '-clair.png'));
        await sc.page.setViewportSize({ width: largeur, height: largeur === 390 ? 844 : 900 });
        await sc.inter('source').click();
        await sc.bloc.locator('.dlg').waitFor();
        await sc.page.waitForTimeout(500);
        await sc.page.screenshot({ path: path.join(CAPTURES, 'meteo-incluse-eteindre-' + largeur + '-clair.png') });
        await confirmer(sc, 'Éteindre');
        await sc.bloc.locator('[data-partie="source"] .interrupteur[data-on="false"]').waitFor();
        await sc.inter('source').click();
        await sc.bloc.locator('.dlg').waitFor();
        await sc.page.screenshot({ path: path.join(CAPTURES, 'meteo-incluse-allumer-' + largeur + '-clair.png') });
        await sc.fermer();
        const s1 = await ouvrir(h0, { largeur, hauteur: largeur === 390 ? 844 : 900, dpr: 2 });
        await photo(s1, path.join(CAPTURES, 'meteo-incluse-sans-internet-' + largeur + '.png'));
        await s1.fermer();
        s = await ouvrir(h, { largeur, hauteur: largeur === 390 ? 844 : 900, dpr: 2 });
        await s.bloc.locator('[data-mt="open-meteo"]').getByRole('button', { name: 'Essayer', exact: true }).click();
        await s.bloc.locator('[data-mt-essai="ok"]').waitFor();
        await photo(s, path.join(CAPTURES, 'meteo-allumee-' + largeur + '.png'));
        h.etat = { state: 'limite', next_call_in_s: 25988 };
        await s.page.evaluate(() => window.Vigie.rafraichir());
        await s.bloc.locator('[data-mt-etat="limite"]').waitFor();
        await photo(s, path.join(CAPTURES, 'meteo-pause-' + largeur + '.png'));
        await s.fermer();
        // Fenêtre « rallumer la mesure de l'ionosphère » quand un indice Kp est resté réglé.
        const h3 = hubNeuf();
        Object.assign(h3.iono, { enabled: false, kp_enabled: true, kp_url: 'http://127.0.0.1:9/kp.json' });
        s = await ouvrir(h3, { largeur, hauteur: largeur === 390 ? 844 : 900, dpr: 2 });
        await s.inter('roti').click();
        await s.bloc.locator('.dlg').waitFor();
        await s.page.waitForTimeout(500);
        await s.page.screenshot({ path: path.join(CAPTURES, 'meteo-rallumer-roti-' + largeur + '.png') });
        await s.fermer();
      }
      for (const largeur of [1440, 390]) {
        const h = hubNeuf(), s = await ouvrir(h, { largeur, hauteur: largeur === 390 ? 844 : 900, theme: 'light', dpr: 2 });
        await photo(s, path.join(CAPTURES, 'meteo-eteinte-' + largeur + '-clair.png'));
        await s.fermer();
      }
      console.log('captures écrites dans ' + CAPTURES);
    }

    eq(erreurs, [], 'aucune erreur de script dans la page');
    console.log('page « Météo et ionosphère » (faux hub) : ' + n + ' vérifications, OK');
  } finally {
    await nav.close();
    await srv.fermer();
  }
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
