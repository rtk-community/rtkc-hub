// SPDX-License-Identifier: AGPL-3.0-or-later
// « Programmes utilisés » (Système › Mises à jour), dans Chromium, contre un FAUX hub sur 127.0.0.1 : un
// programme par ligne, français et anglais, 1280 et 390 px, clair et sombre, compte lecteur, relevé absent,
// incomplet ou ancien, Debian qui installe ou non ses correctifs. Toute adresse hors de 127.0.0.1 est coupée
// et comptée comme une faute.
// Usage : node scripts/test-vigie-programmes.cjs [dossier vigie] [dossier build/gen/vigie] [--captures DOSSIER]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const faux = require('./vigie-bases-faux-hub.cjs');

const iCap = process.argv.indexOf('--captures');
const CAPTURES = iCap > 0 ? path.resolve(process.argv[iCap + 1]) : null;
const libres = process.argv.slice(2).filter((a, i, v) => !a.startsWith('--') && v[i - 1] !== '--captures');
const DIR = path.resolve(libres[0] || 'c/rtkc-hub/vigie');
const GEN = path.resolve(libres[1] || 'c/rtkc-hub/build/gen/vigie');
const JEU = JSON.parse(fs.readFileSync(path.resolve(DIR, '..', 'tests', 'vigie', 'mises-a-jour.json'), 'utf8')).api;
const T0 = Date.parse('2027-01-10T09:00:00Z');
let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(a, b, quoi) { n++; assert.deepStrictEqual(a, b, quoi + ' : ' + JSON.stringify(a)); console.log('ok    ' + quoi); }

const I = (id, state, version, source, by) => ({ id, state, version, source, by: by === undefined ? 'hub' : by });
const ITEMS = [I('postgresql', 'on', '19.0', 'running'), I('mongodb', 'on', '7.0.50', 'running'), I('ginan', 'idle', '4.1.4', 'running', 'setting'),
  I('open-meteo', 'off', '1.9.0', 'planned'), I('nginx', 'on', '1.30.9', 'running'), I('certbot', 'on', '5.12.0', 'running'),
  I('vbsd', 'on', '081071364d6a', 'planned'), I('mrtklib', 'on', '0.7.20', 'planned')];
const BON = { at: '2027-01-10T08:55:00Z', apt_count: 0, reboot_required: false, programs: { debian_auto: true, stale: false, items: ITEMS } };
const maj = (programs, o) => Object.assign({}, BON, { programs: programs && Object.assign({}, BON.programs, programs) }, o);
const RELEASE = { state: 'a_jour', reason: null, checked_at: '2027-01-10T08:55:00Z', tried_at: '2027-01-10T08:55:00Z', last_ok: true, unfinished: false, installed_tag: 'v1.0.0',
  installed_suspended: false, hidden_candidates: 0, version: null, manual: null, banner: null, search: { state: 'none', at: null }, candidates: false };

(async () => {
  const srv = await faux.demarrer(DIR, GEN);
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [], sorties = [];
  async function ouvrir(o) {
    const api = JSON.parse(JSON.stringify(JEU));
    api['/api/v1/me'].role = o.role || 'admin';
    api['/api/v1/host/release'] = RELEASE;
    Object.assign(api['/api/v1/host'].state.updates, { programs: undefined }, o.updates);
    if (o.sansHote) { delete api['/api/v1/host']; }
    const ctx = await nav.newContext({ locale: 'fr-FR', timezoneId: 'Europe/Paris', viewport: { width: o.largeur || 1280, height: 900 }, deviceScaleFactor: 2, serviceWorkers: 'block' });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', c.theme || 'light'); localStorage.setItem('rtkc.lang', c.langue || 'fr'); localStorage.setItem('rtkc.animations', 'off');
    }, { theme: o.theme, langue: o.langue });
    await ctx.route('**/*', async (r) => {
      const url = new URL(r.request().url());
      if (url.origin !== srv.url) { if (!/^(data|blob):/.test(url.href)) { sorties.push(url.href); } return r.abort(); }
      if (!url.pathname.startsWith('/api/')) { return r.continue(); }
      const v = api[url.pathname + url.search] !== undefined ? api[url.pathname + url.search] : api[url.pathname];
      return v === undefined ? r.fulfill({ status: 404, json: { error: 'route inconnue' } }) : r.fulfill({ json: v });
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(10000);
    page.on('pageerror', (e) => erreurs.push(e.message));
    await page.clock.install({ time: new Date(T0) });
    await page.goto(srv.url + '/vigie/mises-a-jour.html');
    const bloc = page.locator('[data-lang]:not([hidden]) main section.programmes');
    await page.locator('[data-lang]:not([hidden]) main section').first().waitFor();
    return { page, bloc, fermer: () => ctx.close(),
      texte: async () => (await bloc.innerText()).replace(/\s+/g, ' ').trim(),
      ligne: async (id) => (await bloc.locator('tr[data-programme="' + id + '"] td').allInnerTexts()).map((t) => t.replace(/\s+/g, ' ').trim()) };
  }

  try {
    for (const largeur of [1280, 390]) {
      for (const langue of ['fr', 'en']) {
        for (const theme of ['light', 'dark']) {
          const quoi = largeur + ' px, ' + langue + ', ' + theme, en = langue === 'en';
          const s = await ouvrir({ largeur, langue, theme, updates: BON });
          eq(await s.bloc.locator('h2').innerText(), en ? 'Programs in use' : 'Programmes utilisés', quoi + ' : titre');
          eq(await s.bloc.locator('tbody tr').count(), 8, quoi + ' : une ligne par programme');
          eq(await s.ligne('postgresql'), en ? ['PostgreSQL', 'hub database', '19.0', 'On', 'a hub version']
            : ['PostgreSQL', 'base de données du hub', '19.0', 'Allumé', 'une version du hub'], quoi + ' : PostgreSQL');
          eq((await s.ligne('ginan')).slice(2), en ? ['4.1.4', 'Idle', 'your setting in .env'] : ['4.1.4', 'Au repos', 'votre réglage dans .env'], quoi + ' : Ginan au repos, image choisie');
          eq((await s.ligne('open-meteo')).slice(2, 4), en ? ['1.9.0 planned', 'Off'] : ['1.9.0 prévue', 'Éteint'], quoi + ' : Open-Meteo éteint');
          eq((await s.ligne('vbsd'))[2], en ? 'commit 081071364d6a planned' : 'commit 081071364d6a prévue', quoi + ' : vbsd suivi par commit');
          const t = await s.texte();
          ok(t.includes(en ? 'Debian installs its security fixes on its own. The last column shows how each program changes version. “Not automatic”: the machine keeps the version it already has.'
            : 'Debian installe seul ses correctifs de sécurité. La dernière colonne dit comment chaque programme change de version. « Pas automatique » : la machine garde la version qu’elle a déjà.'), quoi + ' : règle en tête');
          eq(await s.page.evaluate(() => document.documentElement.scrollWidth - document.documentElement.clientWidth), 0, quoi + ' : la page ne déborde pas');
          eq(await s.bloc.evaluate((b) => [...b.querySelectorAll('.tbl,td')].filter((e) => e.scrollWidth > e.clientWidth + 1)
            .map((e) => e.tagName + ' ' + e.className + ' ' + e.scrollWidth + '>' + e.clientWidth + ' ' + e.textContent.slice(0, 40))), [], quoi + ' : rien de coupé dans le bloc');
          if (largeur === 390) {
            const l = await s.bloc.locator('tr[data-programme="nginx"] td').nth(2).evaluate((e) => getComputedStyle(e, '::before').content);
            ok(l === '"Version · "', quoi + ' : libellé montré devant la version (' + l + ')');
          }
          if (CAPTURES) {
            fs.mkdirSync(CAPTURES, { recursive: true });
            await s.page.evaluate(() => document.fonts.ready.then(() => true));
            await s.bloc.screenshot({ path: path.join(CAPTURES, 'programmes-' + (largeur === 390 ? 'telephone' : 'ordinateur') + '-' + langue + '-' + (theme === 'light' ? 'clair' : 'sombre') + '.png') });
            if (theme === 'light' && !en) { await s.page.screenshot({ path: path.join(CAPTURES, 'page-entiere-' + (largeur === 390 ? 'telephone' : 'ordinateur') + '.png'), fullPage: true }); }
          }
          await s.fermer();
        }
      }
    }
    { // Liens des projets : nouvelle fenêtre, sans référent.
      const s = await ouvrir({ updates: BON });
      const liens = await s.bloc.locator('tbody a').evaluateAll((l) => l.map((a) => [new URL(a.href).protocol, a.target, a.rel]));
      eq(liens.length, 8, 'un lien par programme');
      ok(liens.every((l) => l.join() === 'https:,_blank,noopener noreferrer'), 'liens en HTTPS, sans référent');
      eq(await s.bloc.locator('tbody a').first().evaluate((a) => getComputedStyle(a).textDecorationLine), 'underline', 'liens soulignés, reconnaissables');
      eq(await s.bloc.getByRole('button').count(), 0, 'aucun bouton : rien ne se met à jour programme par programme');
      await s.fermer();
    }
    for (const role of ['viewer', 'operator']) {
      const s = await ouvrir({ role, updates: BON });
      eq(await s.bloc.locator('tbody tr').count(), 8, role + ' : lit le bloc');
      await s.fermer();
    }
    for (const [quoi, o] of [['relevé sans programmes', { updates: maj(null) }], ['serveur sans relevé', { sansHote: true }], ['forme inattendue', { updates: Object.assign({}, BON, { programs: { items: 'x' } }) }]]) {
      const s = await ouvrir(o), t = await s.texte();
      ok(t.includes('La machine n’a pas envoyé le relevé des programmes.') && !/Debian installe|Allumé|\d\.\d/.test(t), quoi + ' : dit, rien de deviné');
      eq(await s.bloc.locator('table').count(), 0, quoi + ' : pas de tableau');
      if (CAPTURES && quoi === 'relevé sans programmes') { await s.bloc.screenshot({ path: path.join(CAPTURES, 'programmes-releve-absent.png') }); }
      await s.fermer();
    }
    {
      const items = [I('mongodb', 'restarting', '7.0.9', 'container', 'image'), I('ginan', 'paused', '4.1.3', 'container')];
      const s = await ouvrir({ updates: maj({ items }) });
      eq((await s.ligne('mongodb')).slice(2), ['7.0.9', 'Redémarrage en cours', 'pas automatique'], 'redémarrage en cours, version gardée');
      eq((await s.ligne('ginan')).slice(2, 4), ['4.1.3', 'En pause'], 'pause et version conservée');
      await s.fermer();
    }
    { // Valeurs inconnues.
      const s = await ouvrir({ updates: maj({ debian_auto: null, items: ITEMS.map((i) => I(i.id, null, null, null, null)).concat([I('autre', 'on', '1', 'running')]) }) });
      eq((await s.ligne('nginx')).slice(2), ['inconnue', 'inconnu', 'inconnu'], 'valeurs manquantes : « inconnue »');
      eq(await s.bloc.locator('tbody tr').count(), 8, 'programme inconnu de la page : ignoré');
      ok((await s.texte()).includes('On ne sait pas si Debian installe seul'), 'Debian : inconnu, dit');
      await s.fermer();
    }
    { // Relevé ancien : les versions restent, daté ; l'état n'est plus affirmé.
      const s = await ouvrir({ updates: maj({ stale: true }, { at: '2027-01-08T07:30:00Z' }) }), t = await s.texte();
      ok(/Dernier relevé : .*2027 08:30\. Il est trop ancien/.test(t), 'relevé ancien : daté et dit');
      eq((await s.ligne('postgresql')).slice(2, 4), ['19.0', 'inconnu'], 'relevé ancien : allumé ou éteint, on ne sait plus');
      ok(!t.includes('Debian installe seul ses correctifs de sécurité. '), 'relevé ancien : Debian pas affirmé');
      if (CAPTURES) { await s.bloc.screenshot({ path: path.join(CAPTURES, 'programmes-releve-ancien.png') }); }
      await s.fermer();
    }
    { // Correctifs et redémarrage en attente, installation automatique éteinte.
      const s = await ouvrir({ updates: maj({ debian_auto: false }, { apt_count: 3, reboot_required: true }) }), t = await s.texte();
      ok(t.includes('Debian n’installe pas seul ses correctifs de sécurité'), 'Debian : installation automatique éteinte, dit');
      ok(t.includes('3 paquets de Debian à mettre à jour. La machine attend un redémarrage.'), 'paquets et redémarrage en attente, dits');
      if (CAPTURES) { await s.bloc.screenshot({ path: path.join(CAPTURES, 'programmes-correctifs-en-attente.png') }); }
      await s.fermer();
      const u = await ouvrir({ langue: 'en', updates: maj({}, { apt_count: 1 }) });
      ok((await u.texte()).includes('1 Debian package to update.'), 'un seul paquet, en anglais');
      await u.fermer();
    }
    eq(erreurs, [], 'aucune erreur de page');
    eq(sorties, [], 'aucun accès hors de 127.0.0.1');
    console.log('test-vigie-programmes : ' + n + ' vérifications passées');
  } finally {
    await nav.close();
    await srv.fermer();
  }
})().catch((e) => { console.error('ÉCHEC ' + e.message); process.exit(1); });
