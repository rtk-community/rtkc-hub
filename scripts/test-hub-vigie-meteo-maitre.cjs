// SPDX-License-Identifier: AGPL-3.0-or-later
// Interrupteur d'ensemble (le « maître ») de la page « Météo et ionosphère » de l'interface Vigie
// (/vigie/meteo.html), dans Chromium, contre un FAUX hub sur 127.0.0.1 : les fichiers de la page sont les
// vrais, les réponses de l'API sont fabriquées ici. Le faux hub note chaque requête, peut refuser la
// N-ième écriture (échec au milieu) et garde, comme le vrai hub, la pause demandée par la source quand on
// éteint puis rallume. Aucune requête ne sort de 127.0.0.1 : toute autre adresse est coupée et comptée
// comme une faute. Aucun appel à un service météo ni à la NOAA.
// Ce que l'essai exige : un clic ouvre la fenêtre et n'écrit rien ; « Annuler » n'écrit rien ; « Allumer »
// envoie les PUT attendus, dans l'ordre, et pas un de plus ; jamais de requête vers l'accord d'une base ;
// une adresse déjà réglée n'est pas remplacée ; une partie pas prête reste coupée et dit pourquoi ; un
// réglage changé par quelqu'un d'autre depuis l'ouverture de la fenêtre n'est jamais écrasé ; un
// refus au milieu arrête tout, la page montre l'état rendu par le hub et propose « Réessayer ce qui
// reste » ; « Éteindre » éteint tout et dit ce qui est gardé ; un lecteur voit une image, pas un bouton.
// Usage : node scripts/test-hub-vigie-meteo-maitre.cjs [dossier vigie] [dossier build/gen/vigie]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const faux = require('./vigie-bases-faux-hub.cjs');
const { URL_HUB, locale } = require('./vigie-meteo-inclus.cjs');

const libres = process.argv.slice(2).filter((a) => !a.startsWith('--'));
const DIR = path.resolve(libres[0] || 'c/rtkc-hub/vigie');
const GEN = path.resolve(libres[1] || 'c/rtkc-hub/build/gen/vigie');

const R = {
  src: '/api/v1/meteo/sources/settings', etat: '/api/v1/meteo/sources/status',
  essai: '/api/v1/meteo/sources/open-meteo/essai',
  iono: '/api/v1/meteo/iono/settings', kp: '/api/v1/meteo/kp', tro: '/api/v1/meteo/sinex-tro/settings', epn: '/api/v1/meteo/epn/settings',
};
// Offre en ligne, réglée à la main par un administrateur : la page ne la pose jamais elle-même.
const ADRESSE_EN_LIGNE = 'https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&hourly=surface_pressure,temperature_2m,relative_humidity_2m' +
  '&past_hours=3&forecast_hours=6&wind_speed_unit=ms&timezone=GMT&models=dwd_icon_seamless';
// Un serveur Open-Meteo installé ailleurs : ce n'est pas celui du hub, les règles d'un service extérieur valent.
const ADRESSE_AILLEURS = 'http://127.0.0.1:9/v1/forecast?latitude={lat}&longitude={lon}&hourly=surface_pressure&models=ecmwf_ifs025';
const KP_URL = 'http://127.0.0.1:9/kp.json', EPN_URL = 'http://127.0.0.1:9/epn/{YYYY}/{DOY}/{SITE}.tro';

let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }

// ---- faux hub, avec les mêmes réponses et refus que le vrai. Sans option, un hub neuf : tout éteint, adresse du
// serveur inclus déjà remplie. `allume` : météo allumée avec lui. `enLigne` : l'administrateur a réglé l'offre en ligne.
const choisi = (h) => h.src.active_modules[0] === 'open-meteo';
function hubNeuf(o) {
  o = o || {};
  const h = {
    role: o.role || 'admin',
    src: { enabled: !!o.allume, active_modules: o.allume ? ['open-meteo'] : [], url: o.enLigne ? ADRESSE_EN_LIGNE : URL_HUB, rate_per_min: 1, daily_quota: 24, grid_deg: 0.1, refresh_s: 3600, max_age_s: 10800, retention_days: 30 },
    etat: null,   // état forcé de la source quand elle est allumée ; gardé d'une extinction à l'autre
    iono: { enabled: false, elevation_mask_deg: 30, default_elevation_mask_deg: 30, kp_enabled: false, kp_url: '', setting_unreadable: false },
    kp: { enabled: true, source: 'NOAA SWPC', unit: 'Kp', latest: { t: 1798000000, kp: 3.33, g_scale: 'G0' }, fetched_at: 1798000100, error: null, series: [], note: '' },
    tro: { enabled: false, agency: 'MLP', default_agency: 'MLP', setting_unreadable: false },
    epn: { enabled: false, url: '', setting_unreadable: false, placeholders: ['{YYYY}', '{DOY}', '{SITE}'] },
    ecritures: [], essais: [], essaiReussit: true, requetes: [], sorties: [],
    srcIllisible: false, // le réglage gardé d'Open-Meteo ne se relit pas
    muet: null,          // (méthode, chemin) => 'avant' (rien n'arrive au hub) ou 'apres' (appliqué, réponse perdue)
    lectureCassee: '',   // chemin d'un réglage que le hub ne sait plus rendre (500)
    lenteur: 0,          // attente avant chaque réponse, en millisecondes
    refuserLaNieme: 0,   // refuse la N-ième écriture comptée depuis la remise à zéro de `ecritures`
  };
  const reglages = () => ({ enabled: h.src.enabled, local: choisi(h) && locale(h.src.url), consent_required: !(choisi(h) && locale(h.src.url)), active_modules: h.src.active_modules, max_active_modules: 1, grid_deg: h.src.grid_deg, min_grid_deg: 0.01, max_grid_deg: 1,
    refresh_s: h.src.refresh_s, max_age_s: h.src.max_age_s, retention_days: h.src.retention_days, timeout_s: 10, quota_alert_pct: 80, setting_unreadable: !!h.srcIllisible,
    modules: [{ id: 'open-meteo', name: 'Open-Meteo', license: 'x', kind: 'analyse', address_help: 'x', active: h.src.enabled && h.src.active_modules[0] === 'open-meteo', included_server: locale(h.src.url),
      settings: { url: h.src.url, key_file: '', key_name: '', key_mode: 'none', key_field: '', key_prefix: '', rate_per_min: h.src.rate_per_min, daily_quota: h.src.daily_quota,
        local_run_check: false, max_run_age_s: 0 }, key_present: false, run_check_available: true }],
    defaults: { rate_per_min: 1, daily_quota: 24 }, altitude_correction: { ecart_max_m: 0, methode: 'x', max_ceiling_m: 1000, unreadable: false } });
  const etatSource = () => {
    const actif = h.src.enabled && h.src.active_modules[0] === 'open-meteo';
    const e = Object.assign({ id: 'open-meteo', name: 'Open-Meteo', active: actif, state: 'en_attente', calls_today: 12, refusals_today: 0, daily_quota: h.src.daily_quota,
      quota_remaining: h.src.daily_quota - 12, quota_alert: false, quota_reset_in_s: 3600, last_data_age_s: null, consecutive_failures: 0, rejected_responses: 0,
      responses_without_data: 0, source_rejections: 0, last_http_status: 0, last_error: '', next_call_in_s: 0, limit_until: 0, suspended: false, key_present: false },
    actif ? h.etat || {} : { state: 'eteint' });
    return { enabled: h.src.enabled, local: choisi(h) && locale(h.src.url), consent_required: !(choisi(h) && locale(h.src.url)), modules: [e], stored_observations: 0, note: '', module: h.src.active_modules[0] || '' };
  };
  const refus = (texte) => ({ status: 400, json: { error: texte, code: 'bad_request' } });
  h.repondre = (methode, p, corps) => {
    if (methode === 'GET') {
      if (p === h.lectureCassee) return { status: 500, json: { error: 'erreur interne', code: 'internal' } };
      if (p === '/api/v1/me') return { json: { id: 1, username: 'essai', role: h.role, auth: 'session' } };
      if (p === '/api/v1/branding/name') return { json: { name: 'Hub d\'essai' } };
      if (p === '/api/v1/branding') return { json: { tagline: '' } };
      if (p === '/api/v1/demo/settings') return { json: { enabled: false, active: false } };
      if (p === '/api/v1/overview') return { json: { bases: {}, alerts_open: {}, alerts_unacked: {} } };
      if (p === R.src) return { json: reglages() };
      if (p === R.etat) return { json: etatSource() };
      if (p === R.iono) return { json: h.iono };
      if (p === R.kp) return { json: h.kp };
      if (p === R.tro) return { json: h.tro };
      if (p === R.epn) return { json: h.epn };
      return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
    }
    // L'essai que la page lance elle-même n'écrit aucun réglage : compté à part.
    (p === R.essai ? h.essais : h.ecritures).push({ methode, chemin: p, corps });
    if (h.role !== 'admin') return { status: 403, json: { error: 'réservé à un administrateur', code: 'forbidden' } };
    if (h.refuserLaNieme && h.ecritures.length === h.refuserLaNieme) return refus('refus d\'essai du faux hub');
    if (methode === 'PUT' && p === R.src) {
      const m = (corps.modules || {})['open-meteo'] || {};
      const url = (m.url !== undefined ? m.url : h.src.url) || URL_HUB; // vide : le serveur inclus, comme le vrai hub
      const actif = corps.enabled !== undefined ? corps.enabled : h.src.enabled;
      const modules = corps.active_modules || h.src.active_modules;
      Object.assign(h.src, { enabled: actif, active_modules: modules, url });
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
      if (h.essaiReussit) h.etat = { state: 'ok', last_data_age_s: 0, last_http_status: 200 };
      return { json: { module: 'open-meteo', result: h.essaiReussit ? 'ok' : 'echec', observation: null, message: '', retry_in_s: 0, http_status: null } };
    }
    return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
  };
  return h;
}

(async () => {
  assert.ok(fs.existsSync(path.join(GEN, 'pages.js')), 'liste des pages absente : construire d\'abord build/gen/vigie/pages.js (make build/gen/vigie/pages.js)');
  const srv = await faux.demarrer(DIR, GEN);
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [], tous = [];
  async function ouvrir(h, o) {
    o = o || {};
    tous.push(h);
    const ctx = await nav.newContext({ locale: 'fr-FR', viewport: { width: o.largeur || 1440, height: o.hauteur || 900 }, serviceWorkers: 'block' });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', 'dark'); localStorage.setItem('rtkc.daltonien', '0'); localStorage.setItem('rtkc.lang', c.langue || 'fr'); localStorage.setItem('rtkc.animations', 'off');
    }, { langue: o.langue });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url()), p = url.pathname;
      if (url.origin !== srv.url) { h.sorties.push(req.method() + ' ' + req.url()); return r.abort(); }
      if (p.startsWith('/vigie/') || p === '/geo/monde.json') return r.continue();
      let corps = null;
      try { corps = req.postData() ? JSON.parse(req.postData()) : null; } catch (e) { corps = req.postData(); }
      h.requetes.push(req.method() + ' ' + p + url.search);
      const muet = h.muet && h.muet(req.method(), p);
      if (h.lenteur) await new Promise((f) => setTimeout(f, h.lenteur));
      if (muet === 'avant') return r.abort();
      const rep = h.repondre(req.method(), p, corps);
      if (muet) return r.abort();
      return r.fulfill({ status: rep.status || 200, json: rep.json });
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(8000);
    page.on('pageerror', (e) => erreurs.push(e.message));
    page.on('console', (m) => { if (m.type() === 'error' && !/Failed to load resource/.test(m.text())) erreurs.push('console : ' + m.text()); });
    const bloc = page.locator('[data-lang]:not([hidden])');
    await page.goto(srv.url + '/vigie/meteo.html' + (o.ancre || ''));
    await bloc.locator('[data-mt="bandeau"]').waitFor();
    const bandeau = bloc.locator('[data-mt="bandeau"]');
    return { ctx, page, bloc, bandeau, maitre: bandeau.locator('[data-mt-maitre]'), dlg: bloc.locator('.dlg'),
      inter: (cle) => bloc.locator('[data-partie="' + cle + '"] .interrupteur'),
      texteBandeau: async () => (await bandeau.innerText()).replace(/\s+/g, ' '),
      etats: () => bloc.locator('[data-partie] .interrupteur').evaluateAll((es) => es.map((e) => e.closest('[data-partie]').getAttribute('data-partie') + '=' + e.getAttribute('data-on'))),
      fermer: () => ctx.close() };
  }
  // Ouvre la fenêtre du maître et rend son texte (espaces réduits).
  async function fenetre(s) {
    await s.maitre.click();
    await s.dlg.waitFor();
    return (await s.dlg.innerText()).replace(/\s+/g, ' ');
  }
  // Clic sur un bouton de la fenêtre, puis attente de sa fermeture et de l'état annoncé du bandeau.
  async function valider(s, libelle, etat) {
    await s.dlg.getByRole('button', { name: libelle, exact: true }).click();
    await s.dlg.waitFor({ state: 'detached' });
    if (etat) { await s.bloc.locator('[data-mt="bandeau"][data-etat="' + etat + '"]').waitFor(); }
  }
  const calme = (s) => s.page.waitForTimeout(350);

  try {
    // ------------------------------------------------------------ 0. hub neuf : tout est éteint, rien ne part ; la météo s'allume d'un geste, avec le serveur inclus
    const SORT = 'Allumé, ce serveur lit les données publiques du modèle chez Amazon, aux États-Unis. Aucune position n’est envoyée. Cet hébergeur voit l’adresse IP du hub et le morceau de fichier demandé, donc une bande de latitude d’environ 90 km ou plus autour de vos bases.';
    const SUITE = 'docker compose --profile meteo-inclus restart open-meteo';
    { // Serveur inclus et adresse du Kp déjà réglée : la NOAA est un service extérieur, le rappel reste dû.
      const h = hubNeuf();
      h.iono.kp_url = KP_URL;
      const s = await ouvrir(h), t = await fenetre(s);
      ok(t.includes('la NOAA (indice Kp') && t.includes('Indiquez ce service dans votre politique de confidentialité.'), 'serveur inclus et indice Kp prêt : le rappel de la politique de confidentialité');
      await valider(s, 'Annuler', 'coupe');
    }
    {
      const h = hubNeuf(), s = await ouvrir(h);
      await calme(s);
      eq([await s.bloc.locator('#mt-etat').innerText(), h.essais, h.ecritures], ['Météo et ionosphère : éteint', [], []], 'hub neuf : éteint ; la page ne lance aucune lecture et n\'écrit rien');
      await s.page.evaluate(() => window.Vigie.relire());
      await calme(s);
      eq([h.essais, h.ecritures], [[], []], 'hub neuf, page relue : toujours aucune lecture lancée');
      eq(await s.bloc.locator('[data-mt="open-meteo"] [data-mt-sort]').evaluate((e) => !e.closest('details:not([open])')), true, 'hub neuf : ce qui sort est écrit hors des volets fermés, avant d\'allumer');
      const avant = (await s.bloc.locator('[data-mt="open-meteo"] [data-mt-sort]').innerText()).replace(/\s+/g, ' ');
      ok(avant.includes(SORT), 'hub neuf : hébergeur, pays, adresse IP et bande de latitude sont dits avant d\'allumer');
      const ETAT_APRES = 'L’état du serveur s’affiche une fois la météo allumée.';
      ok(avant.includes(ETAT_APRES), 'météo éteinte : la page dit quand l\'état du serveur s\'affiche');
      ok(avant.includes(SUITE), 'météo éteinte : la commande qui arrête aussi le contact du serveur météo est donnée');
      // La fenêtre d'ensemble le dit aussi, et nomme ce qui n'est pas prêt.
      const td = await fenetre(s);
      ok(td.includes('La météo vient du serveur inclus dans le hub. ' + SORT) && !td.includes('Open-Meteo (le centre'), 'fenêtre d\'allumage, serveur inclus : ce que voit l\'hébergeur est dit');
      ok(!/non commercial|politique de confidentialité|propriétaire a donné/.test(td), 'fenêtre d\'allumage, serveur inclus : ni condition d\'usage, ni politique de confidentialité, ni accord');
      ok(!td.includes('la NOAA (indice Kp'), 'Kp sans adresse : la fenêtre n\'annonce pas que le hub contactera la NOAA');
      eq(await s.dlg.locator('[data-mt-dlg-liste] li').allInnerTexts(), ['Indice Kp de la NOAA : éteint. Indice Kp pas prêt : donnez l’adresse du fichier de la NOAA (Avancé).',
        'Comparaison avec l’EPN : éteint. Donnez l’adresse du fichier pour allumer.'], 'fenêtre d\'allumage : les deux parties pas prêtes, chacune avec sa raison');
      await valider(s, 'Annuler', 'coupe');
      eq([h.ecritures, h.essais], [[], []], '« Annuler » : rien n\'est écrit, rien n\'est lu');
      // L'interrupteur d'Open-Meteo : une confirmation, comme pour le VBS, puis un PUT sans adresse et UNE première lecture.
      await s.bloc.locator('button[data-ms="source"]').click();
      await s.dlg.waitFor();
      ok((await s.dlg.innerText()).replace(/\s+/g, ' ').includes('Allumer Open-Meteo ? Le hub lira la météo sur le serveur inclus') && (await s.dlg.innerText()).includes(SORT), 'allumer Open-Meteo : la fenêtre dit ce qui change et ce que voit l\'hébergeur');
      eq(h.ecritures, [], 'allumer Open-Meteo : rien n\'est écrit avant « Allumer »');
      await s.dlg.getByRole('button', { name: 'Annuler', exact: true }).click();
      await s.dlg.waitFor({ state: 'detached' });
      eq([h.ecritures, h.essais], [[], []], 'allumer Open-Meteo puis « Annuler » : rien n\'est écrit, rien n\'est lu');
      await s.bloc.locator('button[data-ms="source"]').click();
      await s.dlg.getByRole('button', { name: 'Allumer', exact: true }).click();
      await s.bloc.locator('[data-mt-conclusion="ok"]').waitFor();
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.src, corps: { enabled: true, active_modules: ['open-meteo'] } }], 'Open-Meteo confirmé : un seul PUT, sans adresse');
      eq(await s.bloc.locator('#mt-etat').innerText(), 'Météo : en service', 'météo allumée : le bandeau dit « Météo : en service »');
      ok(!(await s.bloc.locator('main').textContent()).includes(ETAT_APRES), 'météo allumée : l\'état est là, la phrase d\'attente non');
      ok((await s.texteBandeau()).includes('Dernière mise à jour il y a 1 min.'), 'météo allumée : dernière mise à jour dans le bandeau');
      eq(h.essais, [{ methode: 'POST', chemin: R.essai, corps: { lat: 48.8566, lon: 2.3522 } }], 'une fois allumée : la page fait partir UNE première lecture, sur un lieu public');
      await s.page.evaluate(() => window.Vigie.relire());
      await calme(s);
      eq(h.essais.length, 1, 'relecture de la page : pas de seconde lecture');
      ok((await s.texteBandeau()).includes('1 partie sur 4') && (await s.texteBandeau()).includes('Aucune position n’est envoyée.'), 'bandeau : « 1 partie sur 4 », « Aucune position n’est envoyée. »');
      ok(!/Rien ne sort|ne sort du hub/.test(await s.bloc.locator('main').innerText()), 'la page ne prétend jamais que rien ne sort');
      // Le reste s'allume d'un geste ; le Kp et l'EPN sans adresse restent coupés.
      h.ecritures.length = 0;
      await s.bandeau.getByRole('button', { name: 'Allumer aussi : Ionosphère, Export SINEX-TRO', exact: true }).click();
      await s.dlg.waitFor();
      eq(h.ecritures, [], 'tout allumer : rien n\'est écrit avant « Allumer »');
      await valider(s, 'Allumer', 'active');
      await s.bandeau.locator('.msg').filter({ hasText: '2 parties allumées.' }).waitFor();
      await calme(s);
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.iono, corps: { enabled: true, elevation_mask_deg: 30, kp_enabled: false, kp_url: '' } }, { methode: 'PUT', chemin: R.tro, corps: { enabled: true } }],
        'tout allumer : ionosphère SANS l\'indice Kp, puis SINEX-TRO ; la météo déjà en service n\'est pas réécrite');
      ok((await s.texteBandeau()).includes('3 parties sur 4') && !(await s.texteBandeau()).includes('Allumer aussi'), '« 3 parties sur 4 », le bouton disparaît');
      eq(await s.bandeau.locator('[data-mt-pas-pret]').evaluateAll((ls) => ls.map((l) => l.getAttribute('data-mt-pas-pret'))), ['kp', 'epn'], 'bandeau : les deux parties pas prêtes sont nommées');
      // Éteindre, puis rallumer : aucune adresse n'est posée ; la suite de l'arrêt est dite.
      h.ecritures.length = 0;
      const te = await fenetre(s);
      ok(te.includes('Gardé : les réglages.') && !/accords/.test(te), 'éteindre, serveur inclus : la fenêtre ne parle pas d\'accord');
      ok(te.includes('toutes les 10 secondes') && te.includes(SUITE), 'éteindre, serveur inclus : le contact qui reste, et la commande qui l\'arrête, sont dits');
      await valider(s, 'Éteindre', 'coupe');
      ok((await s.texteBandeau()).includes('Tout est éteint : le hub ne contacte aucun service météo.'), 'éteint : la page le dit');
      const lus = h.essais.length;
      h.etat = null;
      await s.page.evaluate(() => window.Vigie.rafraichir());
      await calme(s);
      eq(h.essais.length, lus, 'éteint : la page ne lance plus aucune lecture');
      h.ecritures.length = 0;
      await fenetre(s);
      await valider(s, 'Allumer', 'active');
      await calme(s);
      eq(h.ecritures[0], { methode: 'PUT', chemin: R.src, corps: { enabled: true, active_modules: ['open-meteo'] } }, 'rallumer : la page n\'envoie aucune adresse, le hub garde celle de son serveur');
      eq(h.src.url, URL_HUB, 'rallumer : toujours le serveur inclus');
      // Pannes : une phrase simple, sans code d'erreur.
      for (const [etat, phrase] of [[{ state: 'panne', last_http_status: null, next_call_in_s: 60 }, 'Le serveur météo ne répond pas. Nouvel essai automatique. Il n’est pas lancé d’office sur toutes les machines : voyez HUB_METEO dans le guide « Open-Meteo, la météo du hub ».'],
        [{ state: 'panne', last_http_status: 200, next_call_in_s: 60 }, 'Le serveur météo n’arrive pas à lire ses données sur internet. Nouvel essai automatique.']]) {
        h.etat = etat;
        await s.page.evaluate(() => window.Vigie.rafraichir());
        await s.bandeau.locator('[data-mt-conclusion="panne"]').filter({ hasText: phrase }).waitFor();
        eq(await s.bloc.locator('#mt-etat').innerText(), 'Météo : ne répond pas', 'panne (statut ' + etat.last_http_status + ') : « ' + phrase + ' »');
      }
      eq(h.sorties, [], 'hub neuf : aucune requête de la page ne sort du hub');
      await s.fermer();
      // Première lecture encore en cours, puis en panne : la page le dit, et ne recommence pas en boucle.
      const h2 = hubNeuf({ allume: true });
      h2.essaiReussit = false;
      const s2 = await ouvrir(h2);
      await calme(s2);
      eq([await s2.bloc.locator('#mt-etat').innerText(), h2.essais.length], ['Météo : première lecture en cours', 1], 'aucune valeur encore : « première lecture en cours », un seul essai');
      ok((await s2.texteBandeau()).includes(SORT), 'météo allumée : ce que voit l\'hébergeur reste écrit dans le bandeau');
      await s2.fermer();
      const h3 = hubNeuf({ allume: true, role: 'viewer' }), s3 = await ouvrir(h3);
      await calme(s3);
      eq([h3.essais, h3.ecritures], [[], []], 'lecteur : la page ne lance aucune lecture');
      ok((await s3.texteBandeau()).includes('La première est lue à l’ouverture de la fiche d’une base.'), 'lecteur : la page dit quand la première valeur arrivera');
      await s3.fermer();
      const h4 = hubNeuf({ enLigne: true });
      Object.assign(h4.src, { enabled: true, active_modules: ['open-meteo'] });
      const s4 = await ouvrir(h4);
      await calme(s4);
      eq(h4.essais, [], 'offre en ligne : la page ne lance JAMAIS de lecture d\'elle-même (la position partirait dehors)');
      await s4.fermer();
      // Adresses qui ressemblent au serveur inclus : le hub les dit extérieures, la page aussi, même éteinte.
      for (const url of ['http://open-meteo:9090/v1/forecast?latitude={lat}&longitude={lon}&models=ecmwf_ifs025', 'https://open-meteo/v1/forecast?latitude={lat}&longitude={lon}&models=ecmwf_ifs025',
        URL_HUB.replace('&elevation=nan', '&past_days=1')]) {
        const h5 = hubNeuf();
        h5.src.url = url;
        const s5 = await ouvrir(h5);
        const t5 = (await s5.bloc.locator('[data-mt="open-meteo"]').innerText()).replace(/\s+/g, ' ');
        ok(t5.includes('Source : adresse réglée à la main') && !t5.includes('Aucune position') && await s5.bloc.locator('[data-mt-sort]').count() === 0, url.slice(0, 32) + '… : jamais montrée comme le serveur inclus');
        await s5.bloc.locator('button[data-ms="source"]').click();
        await s5.dlg.waitFor();
        eq(h5.ecritures, [], url.slice(0, 32) + '… : allumer demande d\'abord une confirmation');
        await s5.fermer();
      }
    }

    // ------------------------------------------------------------ 1. offre en ligne réglée à la main, éteinte : un clic ouvre la fenêtre, rien n'est écrit
    {
      const h = hubNeuf({ enLigne: true }), s = await ouvrir(h);
      eq(await s.bandeau.locator('[role=switch]').count(), 1, 'hub neuf : le bandeau porte un interrupteur, et un seul');
      eq([await s.maitre.getAttribute('role'), await s.maitre.getAttribute('aria-checked'), await s.maitre.getAttribute('data-on'), await s.maitre.getAttribute('aria-label')],
        ['switch', 'false', 'false', 'Météo et ionosphère : éteint'], 'hub neuf : le maître est un interrupteur, coupé, nommé « Météo et ionosphère : éteint »');
      ok(await s.maitre.evaluate((e) => e.classList.contains('interrupteur')), 'le maître a la forme des interrupteurs de Vigie (classe « interrupteur »)');
      ok((await s.texteBandeau()).includes('Un geste pour tout allumer ou tout éteindre.'), 'sous le maître : « Un geste pour tout allumer ou tout éteindre. »');
      ok((await s.texteBandeau()).includes('Tout est éteint : le hub ne contacte aucun service météo.'), 'tout éteint : la page le dit');
      eq(h.ecritures, [], 'ouverture de la page : aucune écriture');
      // Zone de toucher : un doigt posé 10 px au-dessus ou au-dessous du maître l'atteint encore.
      eq(await s.maitre.evaluate((e) => { const r = e.getBoundingClientRect(), x = r.left + r.width / 2;
        return [document.elementFromPoint(x, r.top - 10) === e, document.elementFromPoint(x, r.bottom + 10) === e]; }), [true, true], 'le maître a une zone de toucher de 44 px de haut');

      const t = await fenetre(s);
      eq((await s.dlg.locator('h2').innerText()).trim(), 'Allumer « Météo et ionosphère » ?', 'un clic sur le maître ouvre la fenêtre « Allumer « Météo et ionosphère » ? »');
      ok(t.includes('Le hub contactera : Open-Meteo (le centre d’une case d’environ 11 km, pour les seules bases dont le propriétaire a donné son accord)'),
        'fenêtre d\'allumage : ce que le hub enverra à Open-Meteo, et pour quelles bases');
      ok(t.includes('Open-Meteo en ligne est gratuit pour un usage non commercial. Si votre réseau vend un abonnement ou montre de la publicité, n’allumez pas la source en ligne.'),
        'fenêtre d\'allumage : la condition d\'usage non commercial');
      ok(t.includes('Indiquez ce service dans votre politique de confidentialité.'), 'fenêtre d\'allumage : le rappel de la politique de confidentialité');
      ok(t.includes('L’adresse déjà réglée est gardée telle quelle, avec son budget.') && !t.includes('la page pose'), 'fenêtre d\'allumage : l\'adresse réglée est gardée, la page n\'en pose aucune');
      ok(!t.includes('NOAA') || t.includes('donnez l’adresse du fichier de la NOAA'), 'Kp sans adresse : la fenêtre n\'annonce pas que le hub contactera la NOAA');
      ok(!t.includes('la NOAA (indice Kp'), 'Kp sans adresse : pas de ligne « la NOAA (indice Kp : rien n\'est envoyé) »');
      eq(await s.dlg.locator('[data-mt-dlg-liste] li').allInnerTexts(), ['Indice Kp de la NOAA : éteint. Indice Kp pas prêt : donnez l’adresse du fichier de la NOAA (Avancé).',
        'Comparaison avec l’EPN : éteint. Donnez l’adresse du fichier pour allumer.'], 'fenêtre d\'allumage : les deux parties pas prêtes, chacune avec sa raison');
      eq(await s.dlg.locator('.pied button').evaluateAll((bs) => bs.map((b) => b.textContent.trim())), ['Annuler', 'Allumer'], 'fenêtre d\'allumage : « Annuler » et « Allumer »');
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.textContent.trim()), 'Annuler', 'la fenêtre s\'ouvre sur « Annuler »');
      eq(h.ecritures, [], 'fenêtre ouverte : toujours aucune écriture');

      // ---- « Annuler » n'envoie rien
      await valider(s, 'Annuler', 'coupe');
      await calme(s);
      eq(h.ecritures, [], '« Annuler » : aucune écriture');
      eq(await s.maitre.getAttribute('aria-checked'), 'false', '« Annuler » : le maître reste coupé');
      eq(await s.etats(), ['source=false', 'roti=false', 'kp=false', 'sinex-tro=false', 'epn=false'], '« Annuler » : les cinq interrupteurs de détail restent coupés');

      // ---- au clavier : Espace ouvre la fenêtre, Entrée tombe sur « Annuler »
      await s.maitre.focus();
      await s.page.keyboard.press(' ');
      await s.dlg.waitFor();
      await s.page.keyboard.press('Enter');
      await s.dlg.waitFor({ state: 'detached' });
      await calme(s);
      eq(h.ecritures, [], 'clavier : Espace puis Entrée n\'allument rien (la fenêtre s\'ouvre sur « Annuler »)');

      // ---- « Allumer » : les PUT attendus, dans l'ordre, et pas un de plus
      await fenetre(s);
      await valider(s, 'Allumer', 'active');
      await calme(s);
      eq(h.ecritures, [
        { methode: 'PUT', chemin: R.src, corps: { enabled: true, active_modules: ['open-meteo'] } },
        { methode: 'PUT', chemin: R.iono, corps: { enabled: true, elevation_mask_deg: 30, kp_enabled: false, kp_url: '' } },
        { methode: 'PUT', chemin: R.tro, corps: { enabled: true } },
      ], '« Allumer » : trois PUT, dans l\'ordre (Open-Meteo, ionosphère, SINEX-TRO), et pas un de plus');
      eq([await s.maitre.getAttribute('aria-checked'), await s.maitre.getAttribute('aria-label')], ['true', 'Météo et ionosphère : allumé'], 'après « Allumer » : le maître est allumé');
      eq(await s.bloc.locator('#mt-etat').innerText(), 'Météo et ionosphère : allumé', 'après « Allumer » : le bandeau dit « allumé »');
      ok((await s.texteBandeau()).includes('3 parties sur 4'), 'après « Allumer » : « 3 parties sur 4 » (la comparaison EPN n\'est pas prête)');
      eq(await s.etats(), ['source=true', 'roti=true', 'kp=false', 'sinex-tro=true', 'epn=false'], 'après « Allumer » : Open-Meteo, ROTI et SINEX-TRO allumés ; Kp et EPN restent coupés');
      eq(await s.bandeau.locator('[data-mt-pas-pret]').evaluateAll((ls) => ls.map((l) => l.getAttribute('data-mt-pas-pret'))), ['kp', 'epn'], 'bandeau : les deux parties pas prêtes sont nommées');
      const tb = await s.texteBandeau();
      ok(tb.includes('Indice Kp de la NOAA : éteint. Indice Kp pas prêt : donnez l’adresse du fichier de la NOAA (Avancé).'), 'bandeau : « Indice Kp pas prêt : donnez l\'adresse du fichier de la NOAA (Avancé). »');
      ok(tb.includes('Comparaison avec l’EPN : éteint. Donnez l’adresse du fichier pour allumer.'), 'bandeau : l\'EPN reste coupée et dit pourquoi');
      ok(!h.requetes.includes('GET ' + R.kp), 'Kp resté coupé : la page ne lit pas l\'indice (aucun téléchargement déclenché)');
      eq(await s.bloc.locator('[data-mt-source]').innerText(), 'Source : Open-Meteo en ligne — gratuit, réservé à l’usage non commercial', 'panneau Open-Meteo : la source est dite « en ligne »');
      // Le lien « Ouvrir le champ » mène au champ à remplir.
      await s.bandeau.locator('[data-mt-pas-pret="kp"] a').click();
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.id), 'mt-kp-url', 'partie pas prête : le lien ouvre « Avancé » et pose le focus sur le champ de l\'adresse du Kp');

      // ---- la source demande d'attendre (429) ; éteindre puis rallumer : la page affiche toujours la pause
      h.etat = { state: 'limite', next_call_in_s: 25988, limit_until: 0, last_http_status: 429 };
      await s.page.evaluate(() => { document.activeElement.blur(); return window.Vigie.rafraichir(); });
      await s.bloc.locator('[data-mt-etat="limite"]').waitFor();
      ok((await s.bloc.locator('[data-mt-etat]').innerText()).includes('Reprise dans 7 h 13'), 'pause demandée par la source : « Reprise dans 7 h 13 »');
      h.ecritures.length = 0;
      const te = await fenetre(s);
      eq((await s.dlg.locator('h2').innerText()).trim(), 'Éteindre « Météo et ionosphère » ?', 'maître allumé : un clic ouvre la fenêtre « Éteindre « Météo et ionosphère » ? »');
      ok(te.includes('Effacé : les valeurs météo gardées, les mesures ROTI, l’indice Kp gardé.'), 'fenêtre d\'extinction : ce qui est effacé');
      ok(te.includes('Gardé : les accords des propriétaires ; le compteur d’appels du jour ; une pause demandée par Open-Meteo.'), 'fenêtre d\'extinction : ce qui est gardé (accords, compteur du jour, pause)');
      ok(te.includes('Éteindre puis rallumer ne remet rien à zéro chez Open-Meteo.'), 'fenêtre d\'extinction : éteindre puis rallumer ne remet rien à zéro');
      eq(h.ecritures, [], 'fenêtre d\'extinction ouverte : aucune écriture');
      await valider(s, 'Éteindre', 'coupe');
      await calme(s);
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.src, corps: { enabled: false } },
        { methode: 'PUT', chemin: R.iono, corps: { enabled: false, elevation_mask_deg: 30, kp_enabled: false, kp_url: '' } },
        { methode: 'PUT', chemin: R.tro, corps: { enabled: false } }], '« Éteindre » : un PUT par partie allumée, dans l\'ordre, et pas un de plus');
      eq(await s.etats(), ['source=false', 'roti=false', 'kp=false', 'sinex-tro=false', 'epn=false'], '« Éteindre » : tout est coupé');
      eq(await s.bloc.locator('#mt-etat').innerText(), 'Météo et ionosphère : éteint', '« Éteindre » : le bandeau dit « éteint »');
      h.ecritures.length = 0;
      const tr = await fenetre(s);
      ok(tr.includes('L’adresse déjà réglée est gardée telle quelle, avec son budget.') && !tr.includes('la page pose'), 'rallumer : la fenêtre dit que l\'adresse déjà réglée est gardée');
      await valider(s, 'Allumer', 'active');
      await calme(s);
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.src, corps: { enabled: true, active_modules: ['open-meteo'] } },
        { methode: 'PUT', chemin: R.iono, corps: { enabled: true, elevation_mask_deg: 30, kp_enabled: false, kp_url: '' } },
        { methode: 'PUT', chemin: R.tro, corps: { enabled: true } }], 'rallumer : trois PUT ; l\'adresse, le débit, le quota et l\'âge ne sont pas réécrits');
      await s.bloc.locator('[data-mt-etat="limite"]').waitFor();
      const pause = await s.bloc.locator('[data-mt-etat]').innerText();
      ok(pause.includes('Reprise dans 7 h 13') && pause.includes('Éteindre et rallumer n’y change rien.'), 'après « 429, éteindre, rallumer » : la page affiche toujours la pause');
      eq(h.sorties, [], 'scénario de l\'offre en ligne : aucune requête ne sort du hub');
      await s.fermer();
    }

    // ------------------------------------------------------------ 2. une adresse déjà réglée n'est pas remplacée
    {
      const h = hubNeuf();
      Object.assign(h.src, { url: ADRESSE_AILLEURS, rate_per_min: 3, daily_quota: 50, max_age_s: 7200 });
      const s = await ouvrir(h);
      const t = await fenetre(s);
      ok(t.includes('L’adresse déjà réglée est gardée telle quelle, avec son budget.'), 'adresse déjà réglée : la fenêtre dit qu\'elle est gardée');
      ok(!t.includes('gratuit pour un usage non commercial'), 'adresse réglée sur une autre machine que le service en ligne : pas de rappel sur le service en ligne');
      await valider(s, 'Allumer', 'active');
      await calme(s);
      eq(h.ecritures[0], { methode: 'PUT', chemin: R.src, corps: { enabled: true, active_modules: ['open-meteo'] } }, 'adresse déjà réglée : le PUT d\'Open-Meteo ne porte ni adresse ni budget');
      eq([h.src.url, h.src.rate_per_min, h.src.daily_quota, h.src.max_age_s], [ADRESSE_AILLEURS, 3, 50, 7200], 'adresse déjà réglée : l\'adresse, le débit, le quota et l\'âge du hub sont inchangés');
      eq(await s.bloc.locator('[data-mt-source]').innerText(), 'Source : adresse réglée à la main', 'adresse déjà réglée : montrée telle qu\'elle est');
      await s.fermer();
    }

    // ------------------------------------------------------------ 3. Kp et EPN prêts (adresses déjà réglées) : le maître les allume aussi
    {
      const h = hubNeuf({ enLigne: true });
      h.iono.kp_url = KP_URL; h.epn.url = EPN_URL;
      const s = await ouvrir(h);
      const t = await fenetre(s);
      ok(t.includes('la NOAA (indice Kp : rien n’est envoyé)'), 'Kp prêt : la fenêtre annonce « la NOAA (indice Kp : rien n\'est envoyé) »');
      eq(await s.dlg.locator('[data-mt-dlg-liste]').count(), 0, 'tout est prêt : la fenêtre n\'annonce aucune partie laissée coupée');
      ok(!h.requetes.includes('GET ' + R.kp), 'avant « Allumer » : l\'indice Kp n\'est pas lu');
      await valider(s, 'Allumer', 'active');
      await calme(s);
      eq(h.ecritures, [
        { methode: 'PUT', chemin: R.src, corps: { enabled: true, active_modules: ['open-meteo'] } },
        { methode: 'PUT', chemin: R.iono, corps: { enabled: true, elevation_mask_deg: 30, kp_enabled: true, kp_url: KP_URL } },
        { methode: 'PUT', chemin: R.tro, corps: { enabled: true } },
        { methode: 'PUT', chemin: R.epn, corps: { enabled: true } },
      ], 'Kp et EPN prêts : quatre PUT, dans l\'ordre ; leurs adresses ne sont pas réécrites par le maître');
      eq([h.iono.kp_url, h.epn.url], [KP_URL, EPN_URL], 'Kp et EPN prêts : les adresses gardées par le hub sont inchangées');
      ok((await s.texteBandeau()).includes('4 parties sur 4'), 'tout est prêt : « 4 parties sur 4 »');
      eq(await s.etats(), ['source=true', 'roti=true', 'kp=true', 'sinex-tro=true', 'epn=true'], 'tout est prêt : les cinq interrupteurs de détail sont allumés');
      eq(await s.bandeau.locator('[data-mt-pas-pret]').count(), 0, 'tout est prêt : le bandeau ne nomme aucune partie pas prête');
      // Éteindre : la fenêtre cite aussi les comparaisons EPN ; quatre PUT.
      h.ecritures.length = 0;
      const te = await fenetre(s);
      ok(te.includes('Effacé aussi : les comparaisons avec l’EPN gardées.'), 'EPN allumée : la fenêtre d\'extinction dit que ses comparaisons sont effacées');
      await valider(s, 'Éteindre', 'coupe');
      await calme(s);
      eq(h.ecritures.map((e) => e.methode + ' ' + e.chemin + ' ' + e.corps.enabled), ['PUT ' + R.src + ' false', 'PUT ' + R.iono + ' false', 'PUT ' + R.tro + ' false', 'PUT ' + R.epn + ' false'],
        '« Éteindre », tout allumé : quatre PUT d\'extinction, dans l\'ordre');
      eq([h.src.url, h.iono.kp_url, h.epn.url], [ADRESSE_EN_LIGNE, KP_URL, EPN_URL], '« Éteindre » : les adresses réglées sont gardées');
      await s.fermer();
    }

    // ------------------------------------------------------------ 4. échec au milieu : arrêt, état vrai, « Réessayer ce qui reste »
    {
      const h = hubNeuf({ enLigne: true }), s = await ouvrir(h);
      h.refuserLaNieme = 2;
      await fenetre(s);
      await valider(s, 'Allumer', 'active');
      await s.bandeau.locator('[data-mt-arret]').waitFor();
      await calme(s);
      eq(h.ecritures.map((e) => e.methode + ' ' + e.chemin), ['PUT ' + R.src, 'PUT ' + R.iono], 'le hub refuse le deuxième PUT : la page s\'arrête là, le troisième n\'est pas envoyé');
      eq(await s.etats(), ['source=true', 'roti=false', 'kp=false', 'sinex-tro=false', 'epn=false'], 'après le refus : la page montre l\'état rendu par le hub (Open-Meteo allumé, le reste coupé)');
      ok((await s.texteBandeau()).includes('1 partie sur 4'), 'après le refus : « 1 partie sur 4 », rien n\'est annoncé allumé sans l\'être');
      const ta = (await s.bandeau.locator('[data-mt-arret]').innerText()).replace(/\s+/g, ' ');
      ok(ta.includes('le hub a refusé « Agitation mesurée par vos bases (ROTI) »') && ta.includes('refus d\'essai du faux hub') && ta.includes('Rien d’autre n’a été envoyé.'),
        'après le refus : la page dit quelle partie le hub a refusée, pourquoi, et que rien d\'autre n\'est parti');
      eq(await s.bandeau.locator('[data-mt-arret] button').evaluateAll((bs) => bs.map((b) => b.textContent.trim())), ['Réessayer ce qui reste'], 'après le refus : le bouton « Réessayer ce qui reste »');
      // Une relecture périodique garde le message et son bouton tant qu'il reste quelque chose à faire.
      await s.page.evaluate(() => window.Vigie.relire());
      await calme(s);
      eq(await s.bandeau.locator('[data-mt-arret] button').count(), 1, 'après une relecture : « Réessayer ce qui reste » est toujours proposé');
      h.refuserLaNieme = 0; h.ecritures.length = 0;
      await s.bandeau.locator('[data-mt-arret] button').click();
      await s.bloc.locator('[data-partie="sinex-tro"] .interrupteur[data-on="true"]').waitFor();
      await calme(s);
      eq(h.ecritures, [{ methode: 'PUT', chemin: R.iono, corps: { enabled: true, elevation_mask_deg: 30, kp_enabled: false, kp_url: '' } }, { methode: 'PUT', chemin: R.tro, corps: { enabled: true } }],
        '« Réessayer ce qui reste » : seulement les deux PUT qui manquaient, Open-Meteo n\'est pas réécrit');
      eq(await s.bandeau.locator('[data-mt-arret]').count(), 0, 'tout ce qui est prêt est allumé : le message d\'arrêt et son bouton ont disparu');
      ok((await s.texteBandeau()).includes('3 parties sur 4'), 'après « Réessayer ce qui reste » : « 3 parties sur 4 »');
      await s.fermer();
    }

    // ------------------------------------------------------------ 4 bis. ionosphère déjà allumée, Kp prêt : c'est l'indice Kp que le hub refuse, la page le nomme
    {
      const h = hubNeuf();
      h.iono.kp_url = KP_URL;
      const s = await ouvrir(h);
      h.refuserLaNieme = 2;
      await fenetre(s);
      await valider(s, 'Allumer', 'active');
      await s.bandeau.locator('[data-mt-arret]').waitFor();
      Object.assign(h.iono, { enabled: true });   // la mesure est allumée ailleurs entre-temps ; il ne manque que le Kp
      await s.page.evaluate(() => window.Vigie.relire());
      await s.bloc.locator('[data-partie="roti"] .interrupteur[data-on="true"]').waitFor();
      h.ecritures.length = 0; h.refuserLaNieme = 1;
      await s.bandeau.locator('[data-mt-arret] button').click();
      await s.bandeau.locator('[data-mt-arret]').filter({ hasText: 'Indice Kp de la NOAA' }).waitFor();
      ok((await s.bandeau.locator('[data-mt-arret]').innerText()).includes('le hub a refusé « Indice Kp de la NOAA »'), 'ionosphère déjà allumée : le refus nomme l\'indice Kp, pas la mesure ROTI');
      eq(h.ecritures.length, 1, 'ionosphère déjà allumée : arrêt au premier refus');
      await s.fermer();
    }

    // ------------------------------------------------------------ 4 ter. un message de réussite tout frais ne reste pas à côté d'un arrêt
    {
      const h = hubNeuf(), s = await ouvrir(h);
      Object.assign(h.tro, { enabled: true });
      await s.page.evaluate(() => window.Vigie.relire());
      await s.bloc.locator('[data-mt="bandeau"][data-etat="active"]').waitFor();
      await fenetre(s);
      await valider(s, 'Éteindre', 'coupe');
      ok((await s.texteBandeau()).includes('Tout est éteint.'), 'après « Éteindre » : « Tout est éteint. »');
      h.ecritures.length = 0; h.refuserLaNieme = 2;
      await fenetre(s);
      await valider(s, 'Allumer', 'active');
      await s.bandeau.locator('[data-mt-arret]').waitFor();
      ok(!(await s.texteBandeau()).includes('Tout est éteint.'), 'arrêt en cours de route : « Tout est éteint. » a disparu');
      await s.fermer();
    }

    // ------------------------------------------------------------ 5. lecteur : le maître est une image
    {
      const h = hubNeuf({ role: 'viewer' });
      Object.assign(h.tro, { enabled: true });
      const s = await ouvrir(h);
      eq([await s.maitre.getAttribute('role'), await s.maitre.getAttribute('data-on'), await s.maitre.getAttribute('aria-label')], ['img', 'true', 'Météo et ionosphère : allumé'],
        'lecteur : le maître est une image qui montre l\'état');
      eq(await s.bloc.locator('main [role=switch]').count(), 0, 'lecteur : aucun interrupteur actionnable dans la page');
      eq(await s.bandeau.locator('button').count(), 0, 'lecteur : aucun bouton dans le bandeau');
      await s.maitre.click({ force: true });
      await calme(s);
      eq([await s.dlg.count(), h.ecritures.length], [0, 0], 'lecteur : un clic sur l\'image n\'ouvre rien et n\'écrit rien');
      ok((await s.texteBandeau()).includes('Seul un administrateur peut changer ces réglages.'), 'lecteur : « Seul un administrateur peut changer ces réglages. »');
      ok(!(await s.texteBandeau()).includes('Un geste pour tout allumer'), 'lecteur : la phrase du geste unique n\'est pas montrée');
      await s.fermer();
    }

    // ------------------------------------------------------------ 6. raccourci de l'Index, téléphone, anglais
    {
      const h = hubNeuf(), s = await ouvrir(h, { ancre: '#maitre', largeur: 390, hauteur: 844 });
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.id), 'maitre', 'raccourci meteo.html#maitre : le maître prend le focus');
      eq(await s.page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), true, '390 px : la page ne déborde pas en largeur');
      await fenetre(s);
      eq(await s.page.evaluate(() => { const r = document.querySelector('[data-lang]:not([hidden]) .dlg').getBoundingClientRect(); return r.left >= 0 && r.right <= window.innerWidth; }), true,
        '390 px : la fenêtre du maître tient dans la largeur de l\'écran');
      await valider(s, 'Annuler', 'coupe');
      const index = await s.page.evaluate(() => {
        const b = Array.from(document.querySelectorAll('[data-lang]:not([hidden]) button')).filter((x) => /Index/.test(x.textContent))[0];
        if (!b) { return null; }
        b.click();
        return Array.from(document.querySelectorAll('dialog.index-fonctions a')).map((a) => [a.getAttribute('href'), a.textContent.trim()]).filter((l) => l[0] === 'meteo.html#maitre');
      });
      eq(index, [['meteo.html#maitre', 'Tout allumer ou tout éteindre']], 'Index : le raccourci « Tout allumer ou tout éteindre » mène au maître');
      eq(h.ecritures, [], 'raccourci, téléphone : aucune écriture');
      await s.fermer();

      const h2 = hubNeuf(), e = await ouvrir(h2, { langue: 'en' });
      eq(await e.maitre.getAttribute('aria-label'), 'Weather and ionosphere: off', 'anglais : nom et état du maître');
      ok((await e.texteBandeau()).includes('One switch turns everything on or off.'), 'anglais : « One switch turns everything on or off. »');
      await fenetre(e);
      eq((await e.dlg.locator('h2').innerText()).trim(), 'Turn “Weather and ionosphere” on?', 'anglais : titre de la fenêtre d\'allumage');
      eq(await e.dlg.locator('.pied button').evaluateAll((bs) => bs.map((b) => b.textContent.trim())), ['Cancel', 'Turn on'], 'anglais : « Cancel » et « Turn on »');
      await e.fermer();
    }

    // ------------------------------------------------------------ 7. réglages changés par quelqu'un d'autre depuis l'ouverture de la fenêtre
    {
      const h = hubNeuf(), s = await ouvrir(h);
      await fenetre(s);
      Object.assign(h.src, { url: ADRESSE_AILLEURS, rate_per_min: 3, daily_quota: 50 });
      h.iono.kp_url = KP_URL;
      await s.dlg.getByRole('button', { name: 'Allumer', exact: true }).click();
      await s.dlg.locator('[data-mt-change]').waitFor();
      const t = (await s.dlg.innerText()).replace(/\s+/g, ' ');
      eq(h.ecritures, [], 'adresse réglée entre-temps : « Allumer » n\'envoie rien');
      ok(t.includes('Les réglages du hub ont changé entre-temps : rien n’a été envoyé.'), 'adresse réglée entre-temps : la fenêtre le dit');
      ok(t.includes('L’adresse déjà réglée est gardée telle quelle') && !t.includes('la page pose') && t.includes('la NOAA (indice Kp'), 'adresse réglée entre-temps : la fenêtre est montrée de nouveau, à jour');
      eq(await s.page.evaluate(() => document.activeElement && document.activeElement.textContent.trim()), 'Annuler', 'fenêtre mise à jour : elle s\'ouvre sur « Annuler »');
      await valider(s, 'Allumer', 'active');
      await calme(s);
      eq([h.src.url, h.src.rate_per_min, h.src.daily_quota, h.iono.kp_url, h.iono.kp_enabled], [ADRESSE_AILLEURS, 3, 50, KP_URL, true], 'second « Allumer » : l\'adresse, le débit, le quota et l\'adresse du Kp réglés entre-temps sont gardés');
      eq(h.ecritures.length, 3, 'second « Allumer » : trois PUT');
      await s.fermer();
    }
    {
      // Réglée juste avant le clic sur le maître : la page montre encore l'ancien relevé.
      const h = hubNeuf(), s = await ouvrir(h);
      h.src.url = ADRESSE_AILLEURS;
      await fenetre(s);
      await s.dlg.getByRole('button', { name: 'Allumer', exact: true }).click();
      await s.dlg.locator('[data-mt-change]').waitFor();
      eq([h.ecritures.length, h.src.url], [0, ADRESSE_AILLEURS], 'adresse réglée juste avant le clic sur le maître : rien n\'est envoyé, elle est intacte');
      await valider(s, 'Annuler', 'coupe');
      eq(h.ecritures, [], 'fenêtre mise à jour, « Annuler » : aucune écriture');
      // Tout a été éteint ailleurs : il ne reste rien à faire, et la page le dit.
      Object.assign(h.tro, { enabled: true });
      await s.page.evaluate(() => window.Vigie.relire());
      await s.bloc.locator('[data-mt="bandeau"][data-etat="active"]').waitFor();
      await fenetre(s);
      Object.assign(h.tro, { enabled: false });
      await valider(s, 'Éteindre', 'coupe');
      eq(h.ecritures, [], 'déjà éteint par quelqu\'un d\'autre : aucune écriture');
      ok((await s.texteBandeau()).includes('il ne reste rien à faire'), 'déjà éteint par quelqu\'un d\'autre : la page le dit');
      // Le hub ne rend plus un réglage : on ne devine pas, la fenêtre reste ouverte et le dit.
      h.lectureCassee = R.src;
      await fenetre(s);
      await s.dlg.getByRole('button', { name: 'Allumer', exact: true }).click();
      await s.dlg.locator('.msg').filter({ hasText: 'Le hub n’a pas rendu ses réglages' }).waitFor();
      eq(h.ecritures, [], 'relecture impossible : rien n\'est envoyé, la fenêtre le dit');
      h.lectureCassee = '';
      // « Annuler » pendant la relecture : rien ne part.
      h.lenteur = 400;
      await s.dlg.getByRole('button', { name: 'Allumer', exact: true }).click();
      await s.dlg.getByRole('button', { name: 'Annuler', exact: true }).click();
      await s.page.waitForTimeout(1800);
      eq([h.ecritures.length, await s.dlg.count()], [0, 0], '« Annuler » pendant la relecture : rien n\'est envoyé');
      await s.fermer();
    }

    // ------------------------------------------------------------ 8. la fenêtre cite aussi le serveur de l'EPN
    {
      const h = hubNeuf({ enLigne: true }), s = await ouvrir(h);
      h.epn.url = EPN_URL;
      await s.page.evaluate(() => window.Vigie.rafraichir());
      let t = await fenetre(s);
      ok(/Le hub contactera : Open-Meteo .* ; le serveur des fichiers de l’EPN, à l’adresse réglée/.test(t), 'EPN prêt : la fenêtre dit que le hub contactera le serveur de l\'EPN');
      await valider(s, 'Annuler', 'coupe');
      // Open-Meteo illisible et Kp sans adresse : l'EPN est le seul service, il est cité, et la confidentialité rappelée.
      h.srcIllisible = true;
      await s.page.evaluate(() => window.Vigie.rafraichir());
      t = await fenetre(s);
      ok(t.includes('Le hub contactera : le serveur des fichiers de l’EPN') && !t.includes('ne contactera aucun service extérieur'), 'EPN seul prêt : la fenêtre ne dit pas « aucun service extérieur »');
      ok(t.includes('Indiquez ce service dans votre politique de confidentialité.'), 'EPN seul prêt : le rappel de la politique de confidentialité');
      await valider(s, 'Annuler', 'coupe');
      h.epn.url = '';
      await s.page.evaluate(() => window.Vigie.rafraichir());
      t = await fenetre(s);
      ok(t.includes('Le hub ne contactera aucun service extérieur.'), 'ni Open-Meteo, ni Kp, ni EPN prêts : « aucun service extérieur »');
      await s.fermer();
    }

    // ------------------------------------------------------------ 9. autre source météo réglée à la main : « Éteindre » ne prétend pas l'éteindre
    {
      const h = hubNeuf();
      Object.assign(h.src, { enabled: true, active_modules: ['autre-module'] });
      Object.assign(h.tro, { enabled: true });
      const s = await ouvrir(h);
      const t = await fenetre(s);
      ok(t.includes('Effacé : les mesures ROTI, l’indice Kp gardé.') && !t.includes('les valeurs météo gardées'), 'autre source allumée : la fenêtre n\'annonce pas que les valeurs météo sont effacées');
      ok(t.includes('Une autre source météo est réglée à la main : cette page ne la change pas.'), 'autre source allumée : la fenêtre dit qu\'elle n\'est pas changée');
      await valider(s, 'Éteindre', 'active');
      await s.bandeau.locator('.msg').filter({ hasText: 'Éteint, sauf l’autre source météo' }).waitFor();
      const b = await s.texteBandeau();
      ok(!b.includes('Tout est éteint.') && b.includes('1 partie sur 4'), 'autre source allumée : « Tout est éteint. » n\'est pas affiché');
      eq([h.ecritures.map((e) => e.chemin), h.src.enabled], [[R.tro], true], 'autre source allumée : un seul PUT, la source n\'est pas touchée');
      await s.fermer();
    }

    // ------------------------------------------------------------ 10. liaison coupée pendant un envoi : ce n'est pas un refus
    {
      const h = hubNeuf(), s = await ouvrir(h);
      let coupe = true;
      h.muet = (m, p) => (coupe && m === 'PUT' && p === R.iono ? 'apres' : null);   // appliqué par le hub, réponse perdue
      await fenetre(s);
      await valider(s, 'Allumer', 'active');
      await s.bandeau.locator('[data-mt-arret]').waitFor();
      await calme(s);
      const t = (await s.bandeau.locator('[data-mt-arret]').innerText()).replace(/\s+/g, ' ');
      ok(t.includes('pas de réponse du hub pendant l’envoi de « Agitation mesurée par vos bases (ROTI) »') && t.includes('Ce réglage a peut-être été appliqué.'), 'liaison coupée au deuxième PUT : la page dit que le hub n\'a pas répondu et que le réglage a peut-être été appliqué');
      ok(!/refusé|object Object/.test(t), 'liaison coupée : ni « refusé », ni « [object Object] »');
      eq(await s.etats(), ['source=true', 'roti=true', 'kp=false', 'sinex-tro=false', 'epn=false'], 'liaison coupée : la page relit le hub et montre le réglage qu\'il avait bien appliqué');
      coupe = false; h.ecritures.length = 0;
      await s.bandeau.locator('[data-mt-arret] button').click();
      await s.bloc.locator('[data-partie="sinex-tro"] .interrupteur[data-on="true"]').waitFor();
      eq(h.ecritures.map((e) => e.chemin), [R.tro], 'liaison revenue, « Réessayer ce qui reste » : seulement le PUT qui manquait');
      // Même coupure sur un interrupteur de détail, puis sur « Enregistrer ».
      h.muet = (m) => (m === 'PUT' ? 'avant' : null);
      await s.inter('sinex-tro').click();
      const ligne = s.bloc.locator('[data-partie="sinex-tro"]');
      await ligne.locator('.msg').filter({ hasText: 'Pas de réponse du hub.' }).waitFor();
      ok(!/refusé|object Object/.test(await ligne.innerText()), 'interrupteur de détail, liaison coupée : ni « refusé », ni « [object Object] »');
      eq(await s.inter('sinex-tro').getAttribute('data-on'), 'true', 'interrupteur de détail, liaison coupée : l\'état montré reste celui du hub');
      await s.bloc.locator('details[data-mv="tropo-avance"] > summary').click();
      await s.bloc.locator('#mt-tro-agence').fill('ABC');
      await s.bloc.locator('[data-mt-barre] button').last().click();
      await s.bloc.locator('main .msg').filter({ hasText: 'Pas de réponse du hub.' }).waitFor();
      ok(!/object Object/.test(await s.bloc.locator('main').innerText()), '« Enregistrer », liaison coupée : pas de « [object Object] »');
      await s.fermer();
    }

    // ------------------------------------------------------------ 11. une adresse tapée et pas enregistrée : la page demande d'abord d'enregistrer ou d'annuler
    {
      const h = hubNeuf(), s = await ouvrir(h);
      await s.bloc.locator('details[data-mv="om-avance"] > summary').click();
      eq(await s.bloc.locator('#mt-om-url').count(), 0, 'serveur du hub choisi : pas de champ d\'adresse');
      await s.bloc.locator('#mt-om-choix').selectOption('autre');
      await s.bloc.locator('[data-mt-autre-avant]').waitFor();
      await s.bloc.locator('#mt-om-url').fill(ADRESSE_AILLEURS);
      await s.maitre.click();
      await s.bandeau.locator('.msg').waitFor();
      const t = await s.texteBandeau();
      ok(t.includes('une saisie n’est pas enregistrée (Serveur météo, Adresse d’Open-Meteo)') && t.includes('« Enregistrer » ou « Annuler »'), 'adresse tapée, pas enregistrée : la page le dit et demande d\'enregistrer ou d\'annuler');
      eq([await s.dlg.count(), h.ecritures.length], [0, 0], 'adresse tapée, pas enregistrée : aucune fenêtre, aucune écriture');
      eq(await s.bloc.locator('#mt-om-url').inputValue(), ADRESSE_AILLEURS, 'adresse tapée, pas enregistrée : la saisie est gardée');
      await s.bloc.locator('[data-mt-barre] button').last().click();
      await s.page.waitForFunction(() => { const b = document.querySelector('[data-lang]:not([hidden]) [data-mt-barre]'); return b && b.style.display === 'none'; });
      eq(h.src.url, ADRESSE_AILLEURS, '« Enregistrer » : l\'adresse tapée est dans le hub');
      await fenetre(s);
      await valider(s, 'Allumer', 'active');
      await calme(s);
      eq([h.src.enabled, h.src.url], [true, ADRESSE_AILLEURS], 'puis l\'interrupteur d\'ensemble : l\'adresse enregistrée est allumée, pas celle du service en ligne');
      // Éteindre n'utilise aucun champ : une saisie en cours ne l'empêche pas.
      await s.bloc.locator('#mt-om-debit').fill('7');
      await fenetre(s);
      await valider(s, 'Éteindre', 'coupe');
      eq(h.src.enabled, false, 'saisie en cours : « Éteindre » reste possible');
      await s.fermer();
    }

    // ------------------------------------------------------------ 12. adresse déjà gardée, service en ligne sans « models= » ou modèle écarté : jamais allumée
    for (const [url, phrase] of [[ADRESSE_EN_LIGNE.replace('&models=dwd_icon_seamless', ''), 'L’adresse réglée ne nomme pas de modèle'],
      [ADRESSE_AILLEURS.replace('ecmwf_ifs025', 'arome_france'), 'Le modèle de l’adresse réglée n’est pas accepté sur ce hub']]) {
      const h = hubNeuf();
      h.src.url = url;
      const s = await ouvrir(h), quoi = '« ' + phrase + ' »';
      ok((await s.bloc.locator('[data-mt-modele]').innerText()).includes(phrase), quoi + ' : dit dans le panneau Open-Meteo');
      const t = await fenetre(s);
      ok(t.includes('Open-Meteo : éteint. ' + phrase) && !t.includes('Le hub contactera : Open-Meteo') && !t.includes('L’adresse déjà réglée est gardée'), quoi + ' : la fenêtre range Open-Meteo parmi ce qui reste coupé');
      await valider(s, 'Allumer', 'active');
      await calme(s);
      eq([h.ecritures.map((e) => e.chemin), h.src.enabled, h.src.url], [[R.iono, R.tro], false, url], quoi + ' : Open-Meteo reste coupé, son adresse n\'est pas remplacée');
      // L'interrupteur de détail suit la même règle, et mène au champ.
      h.ecritures.length = 0;
      await s.inter('source').click();
      await s.bloc.locator('[data-partie="source"] .msg').filter({ hasText: phrase }).waitFor();
      eq([await s.dlg.count(), h.ecritures.length, await s.page.evaluate(() => document.activeElement && document.activeElement.id)], [0, 0, 'mt-om-url'], quoi + ' : l\'interrupteur de détail n\'envoie rien et mène à l\'adresse');
      await s.fermer();
    }

    // ------------------------------------------------------------ tout le scénario : jamais l'accord, jamais les rovers, rien ne sort
    const toutes = tous.reduce((r, h) => r.concat(h.requetes), []);
    ok(toutes.filter((r) => !r.startsWith('GET ')).length >= 20, 'le scénario a bien envoyé des écritures (' + toutes.filter((r) => !r.startsWith('GET ')).length + ')');
    eq(toutes.filter((r) => /accord/.test(r)), [], 'dans tout le scénario : aucune requête vers l\'accord d\'une base (ni PUT …/meteo/accord, ni lecture)');
    eq(toutes.filter((r) => /rovers/.test(r)), [], 'dans tout le scénario : aucune requête ne contient « rovers »');
    eq(toutes.filter((r) => !r.startsWith('GET ') && !/^PUT \/api\/v1\/meteo\/(sources|iono|sinex-tro|epn)\/settings$/.test(r) && r !== 'POST ' + R.essai), [], 'dans tout le scénario : aucune écriture hors des quatre réglages de la page (et de la première lecture au serveur inclus)');
    eq(tous.reduce((r, h) => r.concat(h.sorties), []), [], 'dans tout le scénario : aucune requête ne sort de 127.0.0.1');
    eq(erreurs, [], 'aucune erreur de script dans la page');
    console.log('interrupteur d\'ensemble « Météo et ionosphère » (faux hub) : ' + n + ' vérifications, OK');
  } finally {
    await nav.close();
    await srv.fermer();
  }
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
