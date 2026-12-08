// SPDX-License-Identifier: AGPL-3.0-or-later
// Météo GNSS, sources météo (routes /api/v1/meteo/sources/* propres au hub C) : carte Système › Serveur ›
// Météo GNSS. Éteint par défaut, formulaire pour l'administrateur seul, repli « Disponible avec le hub C »
// (404 du hub Rust), liste des modules venue du serveur, réglages montrés pour le seul module choisi,
// mention de source et d'attribution, compteur d'appels et âge de la dernière valeur, jamais de clé à
// l'écran ; les corps envoyés par les formulaires sont vérifiés.
const fs = require('fs'), assert = require('assert'), path = require('path'), vm = require('vm');
const root = path.join(__dirname, '..');
const source = fs.readFileSync(path.join(root, 'crates/hub/static/index.html'), 'utf8');

const debut = source.indexOf('/* ----- Météo GNSS › sources météo');
assert(debut >= 0, 'bloc sources météo absent');
const fin = source.indexOf('/* ----- Météo GNSS › ionosphère', debut);
assert(fin > debut, 'fin du bloc');
const bloc = source.slice(debut, fin);
assert(source.includes('<section class="card" id="hs-meteo-sources"'), 'carte dans l’onglet Météo GNSS');
assert(/loadIonoSetting\(g\);\n\s*loadMeteoSources\(g\);/.test(source), 'carte chargée avec la page');
assert(!/FAUSSE|apikey=/.test(bloc), 'aucune clé ni adresse dans la page');

const esc = (v) => String(v).replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c]);
class Raw { constructor(s) { this.s = s; } toString() { return this.s; } }
const conv = (v) => v instanceof Raw ? v.s : Array.isArray(v) ? v.map(conv).join('') : v == null || v === false ? '' : esc(v);
const html = (st, ...vals) => new Raw(st.reduce((a, s, i) => a + s + (i < vals.length ? conv(vals[i]) : ''), ''));
const raw = (s) => new Raw(String(s));
const attr = (c, t) => raw(c ? ' ' + t : '');
const badge = (t, tone = 'mut') => html`<span class="b b-${tone}">${t}</span>`;
const options = (list, cur) => html`${list.map(([v, t]) => html`<option value="${v}"${attr(v === cur, 'selected')}>${t}</option>`)}`;

function lancer(reponses, admin) {
  const boites = { '#hs-meteo-sources': { html: '' } };
  const envois = [], toasts = [];
  const ctx = {
    html, raw, attr, badge, options, S: { gen: 1 }, SUBMIT: {}, CHANGE: {}, ACT: {}, alive: () => true,
    can: (r) => r === 'admin' && admin, enc: encodeURIComponent, num: (n) => String(n), dur: (s) => s + ' s',
    $: (sel) => boites[sel] || null,
    setHTML: (el, frag) => { el.html = String(frag); },
    api: async (url, o = {}) => {
      if (o.method) { envois.push({ url, method: o.method, body: o.body }); return {}; }
      const r = reponses[url.split('?')[0]];
      if (r instanceof Error) throw r;
      return r;
    },
    busy: async (_b, fn) => fn(), toast: (m, t) => toasts.push([m, t]),
  };
  vm.createContext(ctx);
  vm.runInContext(`${bloc}\nthis.loadMeteoSources = loadMeteoSources;`, ctx);
  return { ctx, boites, envois, toasts };
}
const champ = (vals) => ({ querySelector: (q) => q === 'button' ? {} : vals[(q.match(/name="?([\w-]+)/) || [])[1]] });
const sj = (v) => JSON.parse(JSON.stringify(v));

(async () => {
  const mod = (id, nom, actif, url = '') => ({
    id, name: nom, license: 'Weather data by ' + nom + ' (CC BY 4.0)', kind: 'analyse', address_help: 'https://hôte/?latitude={lat}&longitude={lon}',
    active: actif, key_present: false,
    settings: { url, key_file: '', key_name: '', key_mode: 'none', key_field: '', key_prefix: '', rate_per_min: 1, daily_quota: 24 },
  });
  const reglage = {
    enabled: false, active_modules: [], max_active_modules: 1, grid_deg: 0.1, min_grid_deg: 0.01, max_grid_deg: 5, refresh_s: 3600,
    max_age_s: 10800, retention_days: 31, timeout_s: 20, quota_alert_pct: 80, setting_unreadable: false,
    modules: [mod('open-meteo', 'Open-Meteo', false), mod('autre', 'Autre module', false)],
    altitude_correction: { ecart_max_m: 0, methode: 'auto', max_ceiling_m: 5000, unreadable: false },
    defaults: { grid_deg: 0.1, refresh_s: 3600, max_age_s: 10800, retention_days: 31, timeout_s: 20, quota_alert_pct: 80, rate_per_min: 1, daily_quota: 24 },
  };
  // Éteint par défaut : liste des modules du serveur, aucun choisi, tout caché, case décochée.
  let { ctx, boites, envois, toasts } = lancer({ '/meteo/sources/settings': reglage, '/meteo/sources/status': { enabled: false, module: null, modules: [] } }, true);
  await ctx.loadMeteoSources(1);
  let h = boites['#hs-meteo-sources'].html;
  assert.match(h, /data-form="ms-set"/);
  assert(!/name="enabled" checked/.test(h), 'éteint par défaut');
  assert(/<option value="" selected>aucun/.test(h), 'aucun module choisi par défaut');
  assert(/<option value="open-meteo">Open-Meteo<\/option>/.test(h) && /<option value="autre">Autre module<\/option>/.test(h), 'liste venue du serveur');
  assert((h.match(/<fieldset data-mod="[^"]+" hidden>/g) || []).length === 2, 'réglages de chaque module cachés tant qu’aucun n’est choisi');
  assert.match(h, /Ce qui est vérifié \(ou non\) par un appel réel est indiqué pour chaque source/);
  assert(/name="alt_ecart_max_m"[^>]*value="0"/.test(h) && /<option value="auto" selected>/.test(h), 'correction d’altitude : plafond 0 et méthode auto par défaut');
  assert(!/id="ms-attrib"/.test(h), 'pas de mention sans module');
  // Refus côté page : allumer sans module, sans adresse, nombre illisible : rien n'est envoyé.
  const vals = {
    enabled: { checked: true }, module: { value: '' }, grid_deg: { value: '0.1' }, refresh_s: { value: '3600' }, max_age_s: { value: '10800' },
    retention_days: { value: '31' }, timeout_s: { value: '20' }, quota_alert_pct: { value: '80' },
    alt_ecart_max_m: { value: '120' }, alt_methode: { value: 'standard' },
    'url-open-meteo': { value: '' }, 'key_file-open-meteo': { value: '' }, 'key_name-open-meteo': { value: '' }, 'key_mode-open-meteo': { value: 'none' },
    'key_field-open-meteo': { value: '' }, 'key_prefix-open-meteo': { value: '' }, 'rate_per_min-open-meteo': { value: '1' }, 'daily_quota-open-meteo': { value: '24' },
  };
  await ctx.SUBMIT['ms-set'](champ(vals));
  vals.module.value = 'open-meteo';
  await ctx.SUBMIT['ms-set'](champ(vals));
  vals['url-open-meteo'].value = 'https://exemple.invalid/v1?latitude={lat}&longitude={lon}';
  vals.grid_deg.value = 'x';
  await ctx.SUBMIT['ms-set'](champ(vals));
  vals.alt_ecart_max_m.value = '6000';
  await ctx.SUBMIT['ms-set'](champ(vals));
  vals.alt_ecart_max_m.value = '120';
  assert.strictEqual(envois.length, 0, 'refus côté page : rien envoyé');
  assert.strictEqual(toasts.length, 4);
  // Envoi valide : un seul module, ses réglages, corps exact.
  vals.grid_deg.value = '0.1';
  vals['url-open-meteo'].value = ' https://exemple.invalid/v1?latitude={lat}&longitude={lon} ';
  await ctx.SUBMIT['ms-set'](champ(vals));
  assert.deepStrictEqual(sj(envois), [{ url: '/meteo/sources/settings', method: 'PUT', body: {
    enabled: true, active_modules: ['open-meteo'], grid_deg: 0.1, refresh_s: 3600, max_age_s: 10800, retention_days: 31, timeout_s: 20, quota_alert_pct: 80,
    altitude_correction: { ecart_max_m: 120, methode: 'standard' },
    modules: { 'open-meteo': { url: 'https://exemple.invalid/v1?latitude={lat}&longitude={lon}', key_file: '', key_name: '', key_mode: 'none', key_field: '', key_prefix: '', rate_per_min: 1, daily_quota: 24 } } } }]);
  // Module choisi : seuls ses réglages sont visibles ; compteur, âge, mention de source ; la clé n'apparaît pas.
  const choisi = { ...reglage, enabled: true, active_modules: ['open-meteo'], modules: [{ ...mod('open-meteo', 'Open-Meteo', true, 'https://exemple.invalid/v1'), key_present: true, published_limits: 'offre gratuite : 600 par minute', verification: 'Vérifié le 16/12/2026 par 3 appels réels : forme hourly. Non vérifié : 429.' }, mod('autre', 'Autre module', false)] };
  const etat = { enabled: true, module: 'open-meteo', modules: [{
    id: 'open-meteo', name: 'Open-Meteo', active: true, state: 'ok', calls_today: 7, refusals_today: 0, daily_quota: 24, quota_remaining: 17, quota_alert: false,
    quota_alert_pct: 80, last_data_age_s: 640, suspended: false, last_error: null, source_limit: 600, source_remaining: 598, source_reset_in_s: 40 }, { id: 'autre', name: 'Autre module', active: false, state: 'inactif' }] };
  ({ ctx, boites, envois } = lancer({ '/meteo/sources/settings': choisi, '/meteo/sources/status': etat }, true));
  await ctx.loadMeteoSources(1);
  h = boites['#hs-meteo-sources'].html;
  assert(/<fieldset data-mod="open-meteo">/.test(h) && /<fieldset data-mod="autre" hidden>/.test(h), 'seul le module choisi montre ses réglages');
  assert.match(h, /<b id="ms-appels">7<\/b> sur 24/);
  assert.match(h, /<b id="ms-age">640 s<\/b>/);
  assert.match(h, /data-ms-limites="open-meteo">Limites publiées par la source : offre gratuite : 600 par minute/);
  assert.match(h, /data-ms-verif="open-meteo">Vérifié le 16\/12\/2026 par 3 appels réels[^<]*Non vérifié : 429/);
  assert.match(h, /<b id="ms-source">598 restants sur 600<\/b>/);
  assert(!/data-ms-limites="autre"/.test(h), 'rien d\'inventé pour un module sans limites publiées');
  assert.match(h, /1 par défaut, prudent/);
  assert.match(h, /id="ms-attrib">Mention à afficher avec chaque valeur : Weather data by Open-Meteo \(CC BY 4\.0\)/);
  assert.match(h, /data-ms-source="open-meteo">Source : Open-Meteo/);
  assert.match(h, /Clé lisible dans le fichier : offre payante utilisée\. La clé n’est jamais affichée/);
  assert(/name="enabled" checked/.test(h), 'allumé');
  // Changement de module côté page : les réglages suivent la liste.
  const fsets = [{ dataset: { mod: 'open-meteo' }, hidden: false }, { dataset: { mod: 'autre' }, hidden: true }];
  ctx.CHANGE['ms-module']({ value: 'autre', form: { querySelectorAll: () => fsets } });
  assert(fsets[0].hidden === true && fsets[1].hidden === false);
  // Suspendu : bouton de reprise ; la reprise envoie resume_module.
  const susp = { ...etat, modules: [{ ...etat.modules[0], state: 'suspendu', suspended: true, last_error: 'refus (401)' }, etat.modules[1]] };
  ({ ctx, boites, envois } = lancer({ '/meteo/sources/settings': choisi, '/meteo/sources/status': susp }, true));
  await ctx.loadMeteoSources(1);
  assert.match(boites['#hs-meteo-sources'].html, /data-act="ms-resume" data-mod="open-meteo">Reprendre/);
  await ctx.ACT['ms-resume']({ dataset: { mod: 'open-meteo' } });
  assert.deepStrictEqual(sj(envois), [{ url: '/meteo/sources/settings', method: 'PUT', body: { resume_module: 'open-meteo' } }]);
  // Accord d'une base.
  await ctx.SUBMIT['ms-accord'](champ({ mp: { value: ' MP01 ' }, enabled: { checked: true } }));
  await ctx.SUBMIT['ms-accord'](champ({ mp: { value: '' }, enabled: { checked: true } }));
  assert.deepStrictEqual(sj(envois[1]), { url: '/bases/MP01/meteo/accord', method: 'PUT', body: { enabled: true } });
  assert.strictEqual(envois.length, 2);
  // Réponse 400 : « réponse rejetée par la source », pas une panne ; nombre de refus affiché.
  const rej = { ...etat, modules: [{ ...etat.modules[0], state: 'rejet_source', source_rejections: 3, last_error: 'réponse rejetée par la source (400) : modèle, variable ou position refusés' }, etat.modules[1]] };
  ({ ctx, boites } = lancer({ '/meteo/sources/settings': choisi, '/meteo/sources/status': rej }, true));
  await ctx.loadMeteoSources(1);
  assert.match(boites['#hs-meteo-sources'].html, /État : réponse rejetée par la source/);
  assert.match(boites['#hs-meteo-sources'].html, /demandes refusées \(400\) : <b id="ms-rejets">3<\/b>/);
  assert(!/ms-rejets/.test(h), 'aucun refus : rien d\'affiché');
  // Exécution du modèle (serveur local, éteint par défaut) : case et seuil pour le module qui la propose.
  assert(!/local_run_check/.test(h), 'pas de case pour un module qui ne la propose pas');
  const avecExec = { ...choisi, modules: [{ ...choisi.modules[0], run_check_available: true, settings: { ...choisi.modules[0].settings, local_run_check: false, max_run_age_s: 0 } }, choisi.modules[1]] };
  const run = { model: 'meteofrance_arome_france0025', run_time: 1797606000, available_time: 1797628461, age_s: 900, update_interval_s: 10800, max_age_s: 21600, checked_age_s: 5, http_status: null, status: 'ok', automatic_max_age: true, alert: false };
  const avecRun = { ...etat, modules: [{ ...etat.modules[0], model_run: run }, etat.modules[1]] };
  ({ ctx, boites, envois, toasts } = lancer({ '/meteo/sources/settings': avecExec, '/meteo/sources/status': avecRun }, true));
  await ctx.loadMeteoSources(1);
  h = boites['#hs-meteo-sources'].html;
  assert(/<input type="checkbox" name="local_run_check-open-meteo">Serveur local seulement/.test(h), 'case décochée par défaut');
  assert(/name="max_run_age_s-open-meteo"[^>]*value="0"/.test(h), 'seuil automatique par défaut');
  assert.match(h, /exécution du modèle meteofrance_arome_france0025 de <b>2026-12-18 15:00 UTC<\/b>, disponible depuis 900 s/);
  assert(!/alerte :/.test(h), 'pas d’alerte');
  vals['url-open-meteo'].value = 'http://open-meteo:8080/v1/forecast?latitude={lat}&longitude={lon}&models=meteofrance_arome_france0025';
  vals.grid_deg.value = '0.1';
  vals['local_run_check-open-meteo'] = { checked: true };
  vals['max_run_age_s-open-meteo'] = { value: '600' };
  await ctx.SUBMIT['ms-set'](champ(vals));
  assert(envois.length === 0 && /Âge de l’exécution/.test(toasts[toasts.length - 1][0]), 'seuil hors bornes refusé côté page');
  vals['max_run_age_s-open-meteo'].value = '0';
  await ctx.SUBMIT['ms-set'](champ(vals));
  assert.deepStrictEqual(sj(envois[0].body.modules['open-meteo']), { url: vals['url-open-meteo'].value, key_file: '', key_name: '', key_mode: 'none', key_field: '', key_prefix: '', rate_per_min: 1, daily_quota: 24, local_run_check: true, max_run_age_s: 0 });
  delete vals['local_run_check-open-meteo'];
  delete vals['max_run_age_s-open-meteo'];
  // Exécution trop vieille : état et alerte ; lecture en échec sans exécution connue : dit tel quel.
  const vieux = { ...etat, modules: [{ ...etat.modules[0], state: 'execution_ancienne', model_run: { ...run, age_s: 30000, alert: true } }, etat.modules[1]] };
  ({ ctx, boites } = lancer({ '/meteo/sources/settings': avecExec, '/meteo/sources/status': vieux }, true));
  await ctx.loadMeteoSources(1);
  h = boites['#hs-meteo-sources'].html;
  assert.match(h, /État : exécution du modèle trop ancienne/);
  assert.match(h, /disponible depuis 30000 s<span class="b b-warn">alerte : plus de 21600 s<\/span>/);
  const injoignable = { ...etat, modules: [{ ...etat.modules[0], model_run: { ...run, run_time: null, available_time: null, age_s: null, max_age_s: null, status: 'injoignable', alert: true } }, etat.modules[1]] };
  ({ ctx, boites } = lancer({ '/meteo/sources/settings': avecExec, '/meteo/sources/status': injoignable }, true));
  await ctx.loadMeteoSources(1);
  assert.match(boites['#hs-meteo-sources'].html, /exécution du modèle meteofrance_arome_france0025 : serveur injoignable<span class="b b-warn">alerte<\/span>/);
  // Autre rôle : état seul. Hub Rust : 404. Réglage illisible : signalé.
  ({ ctx, boites } = lancer({ '/meteo/sources/settings': { ...choisi, setting_unreadable: true }, '/meteo/sources/status': etat }, false));
  await ctx.loadMeteoSources(1);
  assert(!/data-form/.test(boites['#hs-meteo-sources'].html) && /id="ms-state"/.test(boites['#hs-meteo-sources'].html) && /illisible/.test(boites['#hs-meteo-sources'].html));
  const e = new Error('absent'); e.status = 404;
  ({ ctx, boites } = lancer({ '/meteo/sources/settings': e }, true));
  await ctx.loadMeteoSources(1);
  assert.match(boites['#hs-meteo-sources'].html, /Disponible avec le hub C/);
  console.log('test-hub-meteo-sources-ui : OK');
})().catch((e) => { console.error(e); process.exit(1); });
