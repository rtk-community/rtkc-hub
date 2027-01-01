// SPDX-License-Identifier: AGPL-3.0-or-later
// Mise à jour du hub suivie dans l'interface Vigie, dans Chromium, contre un FAUX hub sur 127.0.0.1 : bandeau
// de toutes les pages (chaque étape, silence, échec, interruption, réussite ; français, anglais ; 1440 et
// 390 px ; clair, sombre, daltonien ; clavier), hub muet puis revenu sans recharger la page, saisie gardée,
// boutons refusés grisés, « Reprendre », un seul bouton principal, compte rendu daté et signé.
// Les pages sont les vraies, les réponses viennent des jeux tests/vigie/*.json. Rien n'est installé. Toute
// adresse hors de 127.0.0.1 est coupée et comptée comme une faute.
// Usage : node scripts/test-hub-vigie-maj.cjs [dossier vigie] [dossier build/gen/vigie] [--captures DOSSIER]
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
const JEUX = path.resolve(DIR, '..', 'tests', 'vigie');
const SUIVI = '/api/v1/host/update-progress', RELEASE = '/api/v1/host/release', T0 = Date.parse('2027-01-10T09:00:00Z');
let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(a, b, quoi) { n++; assert.deepStrictEqual(a, b, quoi + ' : ' + JSON.stringify(a)); console.log('ok    ' + quoi); }

const jeu = (nom) => JSON.parse(fs.readFileSync(path.join(JEUX, nom), 'utf8'));
const copie = (o) => JSON.parse(JSON.stringify(o));
const suivi = (o) => Object.assign({ etat: 'en_cours', etape: 'construction', cause: null, debut: '2027-01-10T08:48:00Z', fin: null, duree_s: 720, duree_precedente_s: 1860,
  limite_s: 10800, action: 'hub-update@v1.0.1', rev: '39f5c25bdedf', caster: null, images: {}, silence_s: 3, sans_avance_s: 20, demande: null }, o);
const fini = (etat, o) => suivi(Object.assign({ etat, fin: '2027-01-10T08:50:00Z', duree_s: 2280, silence_s: null, sans_avance_s: null }, o));
const AUCUN = { etat: 'aucun', demande: null };
const VIDE = { reason: null, checked_at: '2027-01-10T08:55:00Z', tried_at: '2027-01-10T08:55:00Z', last_ok: true, unfinished: false, installed_tag: 'v1.0.0', installed_suspended: false,
  hidden_candidates: 0, version: null, manual: null, banner: null, search: { state: 'none', at: null }, candidates: false };
const V = { tag: 'v1.0.1', published_at: '2027-01-10T07:00:00Z', severity: 'normale', announced: true, due_at: null, fr: 'Corrige la carte.', en: 'Fixes the map.' };
const DISPO = Object.assign({}, VIDE, { state: 'disponible', version: V, banner: { tag: 'v1.0.1', severity: 'normale', fr: V.fr, en: V.en } });
const V2 = Object.assign({}, DISPO, { version: Object.assign({}, V, { tag: 'v1.0.2' }), banner: Object.assign({}, DISPO.banner, { tag: 'v1.0.2' }) });
const LONGUE = { backoffice: ['compilation', 5, 12], caster: ['assemblage', 2, 2], frontal: ['assemblage', 1, 3], 'autre-image': ['assemblage', 1, 2] };

(async () => {
  const srv = await faux.demarrer(DIR, GEN);
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [], sorties = [];
  // o : page, suivi, release, role, largeur, theme, daltonien, langue, host (state fusionné)
  async function ouvrir(o) {
    const h = { ecritures: [], lues: 0, pages: 0, suivi: o.suivi, muet: false, release: o.release || Object.assign({}, VIDE, { state: 'a_jour' }) };
    const api = copie(jeu((o.page === 'pages-publiques.html' ? 'serveur.html' : o.page).replace('.html', '.json')).api);
    for (const k of Object.keys(api)) { if (/^\/api\/v1\/host(\?|$)/.test(k)) { Object.assign(api[k].state, { updated_at: '2027-01-10T08:59:00Z' }, o.host); } }
    const ctx = await nav.newContext({ locale: 'fr-FR', timezoneId: 'Europe/Paris', viewport: { width: o.largeur || 1440, height: 900 }, serviceWorkers: 'block' });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', c.theme || 'dark'); localStorage.setItem('rtkc.daltonien', c.daltonien ? '1' : '0');
      localStorage.setItem('rtkc.lang', c.langue || 'fr'); localStorage.setItem('rtkc.animations', 'off');
    }, { theme: o.theme, langue: o.langue, daltonien: o.daltonien });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url()), p = url.pathname;
      if (url.origin !== srv.url) { if (!/^(data|blob):/.test(req.url())) { sorties.push(req.url()); } return r.abort(); }
      if (!p.startsWith('/api/')) { if (/\.html$/.test(p)) { h.pages++; } return r.continue(); }
      if (h.muet) { return h.muet === 'coupe' ? r.abort('connectionrefused') : r.fulfill({ status: 502, body: '' }); }
      if (req.method() !== 'GET') {
        h.ecritures.push([req.method(), p, req.postData() ? JSON.parse(req.postData()) : null]);
        if (o.refus) { return r.fulfill({ status: 409, json: { error: o.refus, code: 'conflict' } }); }
        if (p === '/api/v1/host/request' && req.method() === 'DELETE') {
          for (const [k,v] of Object.entries(api)) {
            if (/^\/api\/v1\/host(\?|$)/.test(k)) Object.assign(v.state,{request:null,request_sent_at:null});
          }
        }
        return r.fulfill({ json: Object.assign({ ok: true }, o.reponse) });
      }
      if (p === SUIVI) { h.lues++; return h.suivi ? r.fulfill({ json: h.suivi }) : r.fulfill({ status: 404, json: { error: 'route inconnue' } }); }
      if (p === '/api/v1/updates/releases' && o.catalogue) { return r.fulfill({ json: o.catalogue }); }
      if (p === RELEASE) { return r.fulfill({ json: h.release }); }
      if (p === '/api/v1/me' && o.role) { return r.fulfill({ json: { id: 1, username: 'essai', role: o.role, auth: 'session' } }); }
      if (p === '/api/v1/demo/settings') { return r.fulfill({ json: { enabled: false, active: false } }); }
      const v = api[p + url.search] !== undefined ? api[p + url.search] : api[p];
      return v === undefined ? r.fulfill({ status: 404, json: { error: 'route inconnue' } }) : r.fulfill({ json: v });
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(10000);
    page.on('pageerror', (e) => erreurs.push(o.page + ' : ' + e.message));
    await page.clock.install({ time: new Date(T0) });
    await page.goto(srv.url + '/vigie/' + o.page);
    const bloc = page.locator('[data-lang]:not([hidden])');
    await bloc.locator('main.main h1').first().waitFor({ state: 'attached' });
    return { h, page, bloc, api, b: bloc.locator('[data-maj-bandeau]'), fermer: () => ctx.close(), dlg: page.locator('.voile .dlg'),
      bouton: (t) => bloc.locator('main button').filter({ hasText: t }),
      texte: async (sel) => (await bloc.locator(sel || '[data-maj-bandeau]').first().innerText()).replace(/\s+/g, ' ').trim(),
      etat: (e) => bloc.locator('[data-maj-bandeau="' + e + '"]').waitFor() };
  }
  const pose = (s) => s.page.evaluate(() => Promise.all(document.getAnimations().map((a) => a.finished.catch(() => null))).then(() => document.fonts.ready).then(() => true));
  async function capture(s, nom, entiere) {
    if (!CAPTURES) { return; }
    fs.mkdirSync(CAPTURES, { recursive: true });
    await pose(s);
    await s.page.screenshot({ path: path.join(CAPTURES, nom + '.png'), fullPage: !!entiere });
  }
  const mesure = (s) => s.b.evaluate((e) => {
    const nb = (c) => { const m = c.match(/[\d.]+/g).map(Number); return /^color\(/.test(c) ? [m[0], m[1], m[2], m.length > 3 ? m[3] : 1] : [m[0] / 255, m[1] / 255, m[2] / 255, m.length > 3 ? m[3] : 1]; };
    const lum = (c) => { const f = c.slice(0, 3).map((v) => (v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4))); return 0.2126 * f[0] + 0.7152 * f[1] + 0.0722 * f[2]; };
    const sous = nb(getComputedStyle(e.closest('.app')).backgroundColor), f = nb(getComputedStyle(e).backgroundColor), fond = [0, 1, 2].map((i) => f[i] * f[3] + sous[i] * (1 - f[3])), b = lum(fond);
    const contrastes = [...e.querySelectorAll('strong,li,a,button,[role=status],[data-maj-detail]')].map((x) => { const a = lum(nb(getComputedStyle(x).color)); return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05); });
    const r = e.getBoundingClientRect();
    return { contraste: Math.min(...contrastes), police: /Verdana/.test(getComputedStyle(e).fontFamily), dedans: r.left >= 0 && r.right <= innerWidth && document.documentElement.scrollWidth <= innerWidth,
      cibles: [...e.querySelectorAll('a,button')].every((x) => x.getBoundingClientRect().height >= 44) };
  });

  try {
    for (const langue of ['fr', 'en']) {
      const s = await ouvrir({ page: 'mises-a-jour.html', role: 'admin', langue, catalogue: { releases: [] } });
      await s.bouton(/Changer de clé|Change key/).click();
      ok((await s.dlg.innerText()).includes('1.0.0-rc.1'), 'rotation suivie depuis la première version publique');
      eq(s.h.ecritures, [], 'lire les conditions ne change aucune clé');
      await s.fermer();
    }
    // Contrat 17. Versions publiées et moyens de livraison réellement observés.
    for (const [largeur, langue, actif] of [[1440, 'fr', false], [390, 'fr', true], [390, 'en', false]]) {
      const catalogue = { receiver_firmware: actif,
        releases: [{ id: 8, version: '2.0.0', official: false }, { id: 7, version: '1.2.0', official: true, edition: 'station', arch: 'aarch64-musl' }],
        preview: { release_id: 7, stations: [
          { mountpoint: 'ALPES', path: 'https', reason: 'ready', eligible: true },
          { mountpoint: 'VALLON', path: 'outside', reason: 'vpn_required', eligible: false },
          { mountpoint: 'COTEAU', path: 'tunnel', reason: 'current', eligible: false },
          { mountpoint: 'RIVAGE', path: 'https', reason: 'architecture', arch: 'armv7-musl', eligible: false }
        ] } };
      const s = await ouvrir({ page: 'mises-a-jour.html', role: 'admin', catalogue, largeur, langue, theme: actif ? 'dark' : 'light' });
      const texte = await s.texte('main');
      ok(texte.includes('HUB_RECEIVER_FIRMWARE=' + (actif ? 'on' : 'off')), 'réglage du micrologiciel visible');
      for (const mot of ['ALPES', 'VALLON', 'COTEAU', 'RIVAGE', 'WireGuard', 'HTTPS'].concat(langue === 'fr'
        ? ['Tunnel requis', 'Déjà à jour', 'Autre architecture', '1 Station sur 4'] : ['Tunnel required', 'Up to date', 'Different architecture'])) {
        ok(texte.includes(mot), 'avant le plan : ' + mot);
      }
      eq(s.h.ecritures, [], 'aucun envoi pour afficher la liste');
      eq(await s.bouton(/2\.0\.0/).filter({ hasText: /Proposer|Offer/ }).count(), 0, 'ancien dépôt exclu');
      const bloc = s.bloc.locator('.mj-livraison');
      ok(await bloc.evaluate(e => e.scrollWidth <= e.clientWidth + 1), 'liste lisible sans défilement horizontal');
      if (CAPTURES) {
        fs.mkdirSync(CAPTURES, { recursive: true });
        await pose(s);
        await bloc.screenshot({path: path.join(CAPTURES, 'programme-' + langue + '-' + largeur + '.png')});
      }
      await s.bouton(/Préparer le plan pour 1 Station|Prepare a plan for 1 Station/).click();
      eq(s.h.ecritures, [], 'la préparation du plan ne programme rien');
      await Promise.all([s.page.waitForResponse(r => r.url().endsWith('/updates/rollouts') && r.request().method() === 'POST'),
        s.dlg.getByRole('button', { name: langue === 'fr' ? 'Planifier' : 'Schedule' }).click()]);
      eq(s.h.ecritures.map(([m, route, corps]) => [m, route, corps.select]), [
        ['POST', '/api/v1/updates/rollouts', { mountpoints: ['ALPES'], network: null, all: false }]
      ], 'seule la Station annoncée comme prête est visée');
      await s.fermer();
    }
    // ---- 1. textes de chaque moment, dans les deux langues, sur l'Accueil
    const RED = (caster) => suivi({ etape: 'redemarrage', caster });
    const cas = [
      ['demandee', { etat: 'aucun', demande: { action: 'hub-update', requested_at: '2027-01-10T08:58:00Z' } }, /^Mise à jour du hub demandée à 09:58\. Elle commence dans 5 minutes au plus\. Ouvrir/, /^Hub update requested at 09:58\. It starts within 5 minutes\. Open/],
      ['tardive', { etat: 'aucun', demande: { action: 'hub-update', requested_at: '2027-01-10T08:53:00Z' } }, /^Mise à jour du hub demandée à 09:53, pas commencée : la machine n’a pas pris la demande\. Sur la machine : systemctl status rtkc-hub-host\.timer/, /^Hub update requested at 09:53, not started: the machine did not take the request\. On the machine: systemctl status rtkc-hub-host\.timer/],
      ['copie', suivi({ etape: 'copie' }), /^Mise à jour du hub en cours\. N’éteignez pas et ne redémarrez pas la machine\. Copie de la base\. ▸ Copie de la base ○ Récupération/, /^Hub update in progress\. Do not power off or restart the machine\. Copying the database\./],
      ['recuperation', suivi({ etape: 'recuperation' }), /Récupération du nouveau code\. ✓ Copie de la base ▸ Récupération ○ Préparation/, /Fetching the new code\./],
      ['preparation', suivi({ etape: 'preparation' }), / Préparation\. ✓/, / Preparing\. ✓/],
      ['construction', suivi({ images: LONGUE }), /Le hub continue de fonctionner pendant la construction\. Ne rechargez pas cette page\..*autre-image : assemblage 1 sur 2\. Hub : compilation 5 sur 12\. Caster : assemblage 2 sur 2\. Page d’entrée : assemblage 1 sur 3\. Depuis 12 min\. La dernière avait pris 31 min\./, /The hub keeps working during the build\. Do not reload this page\..*Hub: compiling 5 of 12\. Caster: assembling 2 of 2\..*Running for 12 min\. The last one took 31 min\./],
      ['immobile', suivi({ sans_avance_s: 840 }), /Aucune avancée visible depuis 14 min : une longue compilation peut l’expliquer\. Arrêt automatique après 3 h de construction\./, /No visible progress for 14 min: a long compilation can explain it\. Building stops automatically after 3 h\./],
      ['redemarrage-reste', RED('reste'), /Vigie va se couper un court instant\. Les rovers du caster restent connectés\./, /Vigie will drop out briefly\. Rovers on the caster stay connected\./],
      ['redemarrage-remplace', RED('remplace'), /Vigie et le caster vont se couper un court instant\. Les rovers seront déconnectés, puis pourront se reconnecter\./, /Rovers will be disconnected and can then reconnect\./],
      ['redemarrage-inconnu', RED('inconnu'), /Les rovers seront peut-être déconnectés\./, /Rovers may be disconnected\./],
      ['verification', suivi({ etape: 'verification' }), /La nouvelle version démarre\. Vérification\./, /The new version is starting\. Checking\./],
      ['sans-nouvelles', suivi({ etat: 'sans_nouvelles', silence_s: 245 }), /ne redémarrez pas la machine\. Pas de nouvelles depuis 4 min : la mise à jour continue peut-être\. Pour voir où elle en est, sur la machine : sudo tail \/run\/rtkc-hub-maj\/journal/, /No news for 4 min: the update may still be running\. To see how far it is, on the machine: sudo tail \/run\/rtkc-hub-maj\/journal/],
      ['reussie', fini('reussie', { etape: 'verification' }), /^Mise à jour du hub terminée à 09:50, en 38 min\. Révision en service : 39f5c25\. Ouvrir .* Recharger la page Fermer$/, /^Hub update finished at 09:50, in 38 min\. Revision in service: 39f5c25\. Open .* Reload the page Close$/],
      ['reussie-veille', fini('reussie', { etape: 'verification', fin: '2027-01-09T14:00:00Z' }), /^Mise à jour du hub terminée le 9 janv\. 2027 à 15:00, en 38 min\./, /^Hub update finished on 9 Jan 2027 at 15:00, in 38 min\./],
      ['echec-ancien', fini('echec', { fin: '2026-12-20T14:00:00Z' }), /^Mise à jour du hub : échec le 20 déc\. 2026 à 15:00, étape « Construction »\./, /^Hub update failed on 20 Dec 2026 at 15:00, step “Building”\./],
      ['deja', fini('deja_a_jour', { etape: 'recuperation' }), /^Le hub est déjà à jour\. Rien n’a été installé, rien n’a été coupé\./, /^The hub is already up to date\. Nothing was installed, nothing was interrupted\./],
      ['echec-construction', fini('echec'), /^Mise à jour du hub : échec à 09:50, étape « Construction »\. L’ancienne version n’a pas été remplacée\. La cause est dans le compte rendu, ou dans le terminal où elle a été lancée\./, /^Hub update failed at 09:50, step “Building”\. The previous version was not replaced\. The cause is in the report, or in the terminal it was started from\./],
      ['echec-redemarrage', fini('echec', { etape: 'redemarrage' }), /échec à 09:50, étape « Redémarrage »\. Des services ont pu être remplacés et d’autres non\./, /Some services may have been replaced and others not\./],
      ['echec-verification', fini('echec', { etape: 'verification' }), /La nouvelle version est installée, mais le caster ou Vigie n’a pas répondu en 3 minutes\. Le compte rendu, ou le terminal, dit lequel\. Ouvrir/, /The new version is installed, but the caster or Vigie did not answer within 3 minutes\. The report, or the terminal, says which\. Open/],
      ['interrompue', fini('interrompue', { cause: 'redemarrage', fin: null, duree_s: null }), /^Mise à jour du hub commencée à 09:48, interrompue à l’étape « Construction »\. La machine a redémarré\. L’ancienne version n’a pas été remplacée\./, /^Hub update started at 09:48, interrupted at “Building”\. The machine restarted\./],
      ['illisible', { etat: 'illisible', demande: null }, /^Suivi de la mise à jour du hub illisible\. Voir le compte rendu\./, /tracking unreadable\. See the report\./],
    ];
    for (const [nom, vue, fr, en] of cas) {
      for (const langue of ['fr', 'en']) {
        const s = await ouvrir({ page: 'accueil.html', suivi: vue, langue, largeur: langue === 'fr' ? 1440 : 390, theme: langue === 'fr' ? 'dark' : 'light' });
        await s.b.waitFor();
        const t = await s.texte();
        ok((langue === 'fr' ? fr : en).test(t), nom + ' ' + langue + ' : ' + t.slice(0, 110));
        const m = await mesure(s);
        ok(m.contraste >= 4.5 && m.police && m.dedans && m.cibles, nom + ' ' + langue + ' : lisible, dans la page, boutons assez hauts ' + JSON.stringify(m));
        if (langue === 'fr') {
          await capture(s, nom + '-1440');
          if (CAPTURES) { await s.page.setViewportSize({ width: 390, height: 844 }); await capture(s, nom + '-390'); }
        }
        await s.fermer();
      }
    }
    for (const [theme, daltonien] of [['dark', true], ['light', true], ['light', false]]) {
      for (const [nom, vue] of [['en cours', suivi({ images: LONGUE })], ['échec', fini('echec')], ['réussie', fini('reussie')]]) {
        const s = await ouvrir({ page: 'accueil.html', suivi: vue, theme, daltonien });
        await s.b.waitFor();
        const m = await mesure(s);
        ok(m.contraste >= 4.5, nom + ', ' + theme + (daltonien ? ' daltonien' : '') + ' : contraste ' + m.contraste.toFixed(1));
        if (nom === 'en cours') { await capture(s, 'theme-' + theme + (daltonien ? '-daltonien' : '')); }
        await s.fermer();
      }
    }

    // ---- 2. toutes les pages, et qui ne voit rien
    const pages = fs.readdirSync(JEUX).filter((f) => f.endsWith('.json')).map(jeu).filter((j) => j.page && !j.page.includes('#') && fs.existsSync(path.join(DIR, j.page)) && fs.existsSync(path.join(JEUX, j.page.replace('.html', '.json'))) &&
      /src="coquille\.js"/.test(fs.readFileSync(path.join(DIR, j.page), 'utf8')) && j.api && j.api['/api/v1/me']).map((j) => j.page);
    ok(pages.length >= 20, pages.length + ' pages à en-tête');
    for (const page of pages) {
      const s = await ouvrir({ page, role: 'admin', suivi: suivi(), release: DISPO });
      await s.b.waitFor();
      eq([await s.b.count(), await s.b.evaluate((e) => !e.closest('main')), await s.bloc.locator('[data-version-bandeau]').count(), await s.b.locator('a').count()], [1, true, 0, page === 'mises-a-jour.html' ? 0 : 1], page + ' : un seul bandeau, hors du contenu, sans lien vers elle-même');
      await s.fermer();
    }
    for (const [role, vue, quoi] of [['operator', suivi(), 'opérateur'], ['viewer', suivi(), 'lecteur'], ['admin', AUCUN, 'aucune mise à jour'], ['admin', null, 'hub sans cette route'],
      ['admin', fini('reussie', { fin: '2027-01-09T08:00:00Z' }), 'réussite de plus d’un jour']]) {
      const s = await ouvrir({ page: 'accueil.html', role, suivi: vue });
      await s.page.clock.runFor(1000);
      eq([await s.b.count(), s.h.lues], [0, role === 'admin' ? 1 : 0], quoi + ' : pas de bandeau' + (role === 'admin' ? '' : ', rien de demandé au hub'));
      await s.fermer();
    }

    // ---- 3. la page survit au redémarrage du hub
    for (const muet of ['502', 'coupe']) {
      const s = await ouvrir({ page: 'pages-publiques.html', suivi: suivi({ images: { backoffice: ['compilation', 5, 12] } }) });
      await s.b.waitFor();
      const champ = s.bloc.locator('main input[type="text"]:visible, main input:not([type]):visible').first();
      await champ.fill('Saisie en cours');
      s.h.suivi = RED('reste');
      await s.page.clock.runFor(5500);
      await s.bloc.locator('[data-maj-bandeau]', { hasText: 'Les rovers du caster restent connectés' }).waitFor();
      ok(/Depuis 12 min\./.test(await s.texte()), 'l’étape change sans recharger, toutes les 5 s');
      s.h.muet = muet;
      await s.page.clock.runFor(6000);
      await s.bloc.locator('[data-maj-bandeau]', { hasText: 'Le hub redémarre. Restez sur cette page, elle se reconnecte seule.' }).waitFor();
      ok(await s.bloc.locator('main h1').count() === 1, 'hub muet (' + muet + ') : la page reste, le bandeau le dit');
      if (muet === 'coupe') { await capture(s, 'hub-muet-1440'); await s.page.setViewportSize({ width: 390, height: 844 }); await capture(s, 'hub-muet-390'); }
      for (let k = 0; k < 13; k++) { await s.page.clock.runFor(30000); }
      await s.bloc.locator('[data-maj-bandeau]', { hasText: 'Le hub n’est pas revenu depuis 6 min. Dans le dossier du hub, sur la machine : docker compose ps, puis docker compose logs --tail 50 backoffice.' }).waitFor();
      ok(true, 'muet depuis plus de 5 minutes : que faire sur la machine');
      s.h.muet = false; s.h.suivi = fini('reussie', { fin: '2027-01-10T09:06:00Z' });
      await s.page.clock.runFor(6000);
      await s.etat('reussie');
      eq([s.h.pages, await champ.inputValue()], [1, 'Saisie en cours'], 'hub revenu : résultat montré, page jamais rechargée, saisie gardée');
      await s.bloc.locator('[data-maj-recharger]').click();
      await s.page.waitForFunction(() => document.readyState === 'complete');
      await s.bloc.locator('main h1').first().waitFor();
      await s.page.clock.runFor(1000);
      eq([s.h.pages, await s.b.count()], [2, 0], '« Recharger la page » la recharge, et le bandeau ne revient pas');
      await s.fermer();
    }
    { // hub muet sans qu'on l'attende ; page suivante ouverte : dernier état montré tout de suite
      const s = await ouvrir({ page: 'accueil.html', suivi: suivi() });
      await s.b.waitFor();
      s.h.muet = '502';
      await s.page.clock.runFor(6000);
      await s.bloc.locator('[data-maj-bandeau]', { hasText: 'Le hub ne répond pas pour l’instant.' }).waitFor();
      ok(true, 'muet pendant la construction : ne prétend pas qu’il redémarre');
      for (let k = 0; k < 13; k++) { await s.page.clock.runFor(30000); }
      await s.bloc.locator('[data-maj-bandeau]', { hasText: 'Vigie ne joint plus le hub depuis 6 min. Vérifiez d’abord la connexion de cet appareil. Si elle est bonne, dans le dossier du hub, sur la machine : docker compose ps' }).waitFor();
      ok(true, 'muet plus de 5 minutes pendant la construction : d’abord la connexion de l’appareil');
      s.h.muet = false; s.h.suivi = AUCUN;
      // Horloge arrêtée dès la lecture qui dit « rien en cours » : les 29 s qui suivent sont exactes, et une
      // machine lente n'y ajoute rien. Marge de 20 s : l'horloge tourne encore entre l'heure lue et l'arrêt.
      await s.page.clock.pauseAt(await s.page.evaluate(() => Date.now() + 20000));
      await s.b.waitFor({ state: 'detached' });
      const lues = s.h.lues;
      await s.page.clock.runFor(29000);
      eq(s.h.lues, lues, 'rien en cours : une lecture toutes les 30 s seulement');
      await s.page.goto(srv.url + '/vigie/accueil.html');
      await s.bloc.locator('main h1').first().waitFor();
      eq(s.h.lues, lues, 'autre page dans les 30 s : aucune requête de plus');
      await s.page.clock.runFor(31000);
      ok(s.h.lues > lues, 'puis la lecture reprend');
      await s.fermer();
    }

    // ---- 4. « Fermer » au clavier : retenu pour cette mise à jour seulement
    {
      const s = await ouvrir({ page: 'accueil.html', suivi: fini('echec'), release: DISPO });
      await s.etat('echec');
      await s.bloc.locator('[data-maj-fermer]').focus();
      await s.page.keyboard.press('Enter');
      await s.b.waitFor({ state: 'detached' });
      await s.bloc.locator('[data-version-bandeau]').waitFor();
      eq(await s.page.evaluate(() => document.activeElement.nodeName), 'H1', 'fermé : le clavier va au titre, l’annonce de version revient');
      await s.page.reload();
      await s.bloc.locator('main h1').first().waitFor();
      await s.page.clock.runFor(1000);
      eq(await s.b.count(), 0, 'reste fermé après rechargement');
      s.h.suivi = fini('echec', { debut: '2027-01-10T09:30:00Z' });
      await s.page.clock.runFor(31000);
      await s.etat('echec');
      ok(true, 'un échec suivant est montré');
      await s.fermer();
    }

    { // illisible : rien ne distingue deux suivis illisibles, fermé pour cet onglet seulement
      const s = await ouvrir({ page: 'accueil.html', suivi: { etat: 'illisible', demande: null } });
      await s.etat('illisible');
      await s.bloc.locator('[data-maj-fermer]').click();
      await s.b.waitFor({ state: 'detached' });
      eq(await s.page.evaluate(() => [localStorage.getItem('rtkc.maj.fermee'), sessionStorage.getItem('rtkc.maj.fermee')]), [null, 'illisible'], 'suivi illisible fermé : dans cet onglet, pas pour toujours');
      await s.fermer();
    }
    for (const annulee of [false, true]) { // demande que la machine ne prend jamais
      const s = await ouvrir({ page: 'accueil.html', suivi: { etat: 'aucun', demande: { action: 'hub-update', requested_at: new Date(T0).toISOString().replace('.000', '') } } });
      await s.etat('demandee');
      if (!annulee) { for (let k = 0; k < 20; k++) { await s.page.clock.runFor(30000); } }
      s.h.suivi = AUCUN;
      await s.page.clock.runFor(6000);
      if (annulee) {
        await s.b.waitFor({ state: 'detached' });
        ok(true, 'demande annulée : le bandeau s’en va, rien d’inventé');
      } else {
        await s.etat('perdue');
        ok(/^Mise à jour du hub demandée à 10:00, pas commencée : la machine n’a pas pris la demande\. .* La demande est abandonnée : à refaire\./.test(await s.texte()), 'demande jamais prise : dite abandonnée, que faire');
        await capture(s, 'demande-abandonnee-1440');
        await s.page.clock.runFor(31000);
        eq(await s.b.count(), 1, '... et cela reste affiché');
        await s.bloc.locator('[data-maj-fermer]').click();
        await s.b.waitFor({ state: 'detached' });
        await s.page.clock.runFor(31000);
        eq(await s.b.count(), 0, '... jusqu’à « Fermer »');
      }
      await s.fermer();
    }

    // ---- 5. boutons refusés : grisés, avec la raison ; rendus à la fin
    for (const [page, noms, libre] of [['mises-a-jour.html', ['Mettre à jour le système', 'Mettre à jour'], 'Rechercher'], ['serveur.html', ['Redémarrer…', 'Nettoyer…'], null]]) {
      const s = await ouvrir({ page, suivi: suivi(), release: DISPO, host: { updates: { apt_count: 3, reboot_required: false } } });
      await s.etat('en_cours');
      for (const nom of noms) { await s.bloc.locator('main button:disabled', { hasText: nom }).first().waitFor(); }
      ok(/Boutons grisés : refusés pendant la mise à jour du hub\./.test(await s.texte('main [data-gele]')), page + ' : boutons grisés et raison écrite');
      if (libre) { ok(await s.bouton(libre).isEnabled(), '« ' + libre + ' » reste permis'); }
      await capture(s, page.replace('.html', '') + '-en-cours-1440', true);
      s.h.suivi = fini('reussie');
      await s.page.clock.runFor(6000);
      await s.bloc.locator('main button:enabled', { hasText: noms[0] }).first().waitFor();
      eq(await s.bloc.locator('main [data-gele]').count(), 0, page + ' : boutons rendus à la fin');
      await s.fermer();
    }
    for (const [quoi, vue, raison, annuler] of [
      ['mise à jour demandée', { etat: 'aucun', demande: { action: 'hub-update@v1.0.1', requested_at: '2027-01-10T08:59:00Z' } }, /une mise à jour du hub va commencer\. Pour autre chose, annuler d’abord la demande\./, true],
      ['sans nouvelles', suivi({ etat: 'sans_nouvelles', silence_s: 245 }), /la mise à jour du hub continue peut-être\./, false]]) {
      const s = await ouvrir({ page: 'serveur.html', suivi: vue, release: DISPO, host: { request: 'hub-update@v1.0.1', requested_by: 'Camille', requested_at: '2027-01-10T08:59:00Z', updates: { apt_count: 3, reboot_required: false } } });
      await s.b.waitFor();
      for (const nom of ['Redémarrer…', 'Nettoyer…']) { await s.bloc.locator('main button:disabled', { hasText: nom }).first().waitFor(); }
      ok(raison.test(await s.texte('main [data-gele]')), quoi + ' : redémarrer et nettoyer grisés, raison écrite');
      eq(await s.bouton('Annuler').isEnabled(), annuler, quoi + ' : « Annuler la demande » ' + (annuler ? 'actif' : 'grisé'));
      await capture(s, 'serveur-' + (annuler ? 'demandee' : 'sans-nouvelles') + '-1440', true);
      if (annuler) {
        await s.bouton('Annuler').click();
        s.h.suivi = AUCUN;
        await s.page.clock.runFor(6000);
        await s.bloc.locator('main button:enabled', { hasText: 'Redémarrer…' }).first().waitFor();
        eq(s.h.ecritures, [['DELETE', '/api/v1/host/request', null]], 'demande annulée : les boutons reviennent');
      }
      await s.fermer();
    }
    for (const page of ['serveur.html', 'mises-a-jour.html']) { // une autre action attend : elle s'annule encore
      const s = await ouvrir({ page, suivi: suivi(), release: DISPO, host: { request: 'reboot', requested_by: 'Camille', requested_at: '2027-01-10T08:59:00Z', updates: { apt_count: 3, reboot_required: false } } });
      await s.etat('en_cours');
      // Sur Serveur, la demande est nommée dans le bloc Entretien ; sur Mises à jour, dans « Demande en attente ».
      ok((page === 'serveur.html' ? /En attente : Redémarrer/ : /Demande en attente Redémarrer/).test(await s.texte('main')), page + ' : la demande est nommée en français');
      await s.bouton(page === 'serveur.html' ? 'Annuler' : 'Annuler la demande').click();
      await s.page.getByText('Demande annulée.').first().waitFor();
      eq(s.h.ecritures, [['DELETE', '/api/v1/host/request', null]], page + ' : pendant la mise à jour, un redémarrage en attente s’annule');
      await s.fermer();
    }
    for (const [reponse, dit] of [[{ remplace: 'reboot' }, 'Demande transmise à la machine. Elle remplace la demande qui attendait.'], [{}, 'Demande transmise à la machine.']]) {
      const s = await ouvrir({ page: 'mises-a-jour.html', suivi: AUCUN, release: DISPO, reponse });
      await s.bloc.locator('main button', { hasText: /^Mettre à jour$/ }).click();
      await s.dlg.locator('.pied button').last().click();
      await s.page.getByText(dit, { exact: true }).first().waitFor();
      ok(true, 'mise à jour demandée : « ' + dit + ' »');
      await s.fermer();
    }
    { // demandée d'un onglet resté en arrière : refus du hub montré tel quel
      const s = await ouvrir({ page: 'serveur.html', suivi: AUCUN, refus: 'refusé : le hub se met à jour. À redemander quand le bandeau dira « terminée ».' });
      await s.bloc.locator('#entretien').getByRole('button',{name:'Nettoyer…'}).click();
      await s.dlg.locator('.pied button').last().click();
      await s.page.getByText('refusé : le hub se met à jour. À redemander quand le bandeau dira « terminée ».').first().waitFor();
      ok(true, 'refus 409 du hub montré');
      await s.fermer();
    }

    // ---- 6. « Reprendre » et un seul bouton principal
    const pleins = (s) => s.bloc.locator('main section', { hasText: 'Paquets du système' }).first().locator('button:visible').evaluateAll((l) => l.filter((b) => !/rgba\(0, 0, 0, 0\)|transparent/.test(getComputedStyle(b).backgroundColor) && b.getAttribute('role') !== 'switch').map((b) => b.textContent.trim()));
    const dev = (s) => s.bloc.locator('main button', { hasText: 'Mettre à jour le hub' });
    for (const [quoi, vue, release, attendu, devVisible] of [
      ['version à installer', AUCUN, DISPO, ['Mettre à jour'], false],
      ['à jour', AUCUN, null, [], false],
      ['aucune version publiée', AUCUN, Object.assign({}, VIDE, { state: 'aucune_publiee', installed_tag: null }), ['Mettre à jour le hub'], true],
      ['échec de la version montrée', fini('echec'), DISPO, ['Reprendre la mise à jour'], false],
      ['échec du code en développement', fini('echec', { action: 'hub-update' }), DISPO, ['Reprendre la mise à jour'], false],
      ['échec, version suivante parue', fini('echec'), V2, ['Mettre à jour'], false],
      ['échec, version suspendue depuis', fini('echec'), Object.assign({}, VIDE, { state: 'aucune_proposee' }), [], false],
      ['échec, code récupéré', fini('echec'), Object.assign({}, DISPO, { unfinished: true }), ['Reprendre la mise à jour'], false],
      ['échec du code en développement, code récupéré', fini('echec', { action: 'hub-update' }), Object.assign({}, VIDE, { state: 'non_verifiable', reason: 'unfinished', unfinished: true }), ['Reprendre la mise à jour'], false],
      ['échec, version suspendue, code récupéré', fini('echec'), Object.assign({}, VIDE, { state: 'non_verifiable', reason: 'unfinished', unfinished: true }), ['Mettre à jour le hub'], true],
      ['échec à la vérification : rien à reprendre', fini('echec', { etape: 'verification' }), DISPO, ['Mettre à jour'], false],
      ['action inconnue : rien à reprendre', fini('interrompue', { action: null }), DISPO, ['Mettre à jour'], false],
    ]) {
      const s = await ouvrir({ page: 'mises-a-jour.html', suivi: vue, release });
      if (vue !== AUCUN) { await s.b.waitFor(); }
      if (/^Reprendre/.test(attendu[0] || '')) { await s.bloc.locator('[data-reprendre]').waitFor(); }
      eq(await pleins(s), attendu, quoi + ' : bouton principal');
      if (!/^Reprendre/.test(attendu[0] || '')) { eq(await s.bloc.locator('[data-reprendre]').count(), 0, quoi + ' : pas de « Reprendre »'); }
      else { ok(!/La relancer avec/.test(await s.bloc.locator('main').innerText()), quoi + ' : ne renvoie pas à un bouton absent'); }
      eq(await dev(s).isVisible(), devVisible, quoi + ' : code en développement ' + (devVisible ? 'visible' : 'rangé dans « Avancé »'));
      eq(await s.bloc.locator('main a[href="mises-a-jour.html"], .main:not(main) a[href="mises-a-jour.html"]').count(), 0, quoi + ' : pas de lien vers la page où l’on est');
      if (vue !== AUCUN || devVisible) { await capture(s, 'page-' + (devVisible ? 'aucune-version' : quoi.normalize('NFD').replace(/[^a-z ]/gi, '').replace(/ +/g, '-').toLowerCase()), true); }
      await s.fermer();
    }
    // Quand la page dit « La relancer avec « X » », le bouton X est visible, quel que soit l'état lu ; un
    // compte sans ce bouton lit qui peut relancer. Tous les états où une mise à jour est restée inachevée.
    const INACHEVE = { unfinished: true };
    const nonVerif = { state: 'non_verifiable', reason: 'unfinished' };
    for (const [quoi, release] of [
      ['version proposée', Object.assign({}, DISPO, INACHEVE)],
      ['inachevée, rien d’autre à dire', Object.assign({}, VIDE, nonVerif, INACHEVE)],
      ['inachevée, version connue', Object.assign({}, DISPO, nonVerif, INACHEVE)],
      ['raison seule, sans l’indicateur', Object.assign({}, VIDE, nonVerif)],
      ['lecture ratée', Object.assign({}, VIDE, { state: 'non_verifiable', reason: 'failed' }, INACHEVE)],
      ['code modifié sur place', Object.assign({}, VIDE, { state: 'divergente' }, INACHEVE)],
      ['aucune version proposée', Object.assign({}, VIDE, { state: 'aucune_proposee' }, INACHEVE)],
      ['aucune version publiée', Object.assign({}, VIDE, { state: 'aucune_publiee', installed_tag: null }, INACHEVE)],
    ]) {
      for (const [suite, vue] of [['', AUCUN], [', échec de la version', fini('echec')], [', échec du code en développement', fini('echec', { action: 'hub-update' })]]) {
        for (const role of ['admin', 'operator']) {
          const s = await ouvrir({ page: 'mises-a-jour.html', suivi: vue, release, role });
          await s.bloc.locator('[data-version-etat]').waitFor();
          if (role === 'admin' && vue !== AUCUN) { await s.b.waitFor(); }
          const t = (await s.bloc.locator('main').innerText()).replace(/\s+/g, ' '), nommes = Array.from(t.matchAll(/La relancer avec « ([^»]+) »/g), (m) => m[1].trim());
          for (const nom of nommes) { ok(await s.bloc.locator('main').getByRole('button', { name: nom, exact: true }).isVisible(), quoi + suite + ' : le bouton « ' + nom + ' » nommé est visible'); }
          const reprendre = await s.bloc.locator('[data-reprendre]').count();
          if (role === 'admin') { eq(nommes.length, reprendre ? 0 : 1, quoi + suite + ' : une seule façon de relancer'); }
          else { eq([nommes.length, reprendre, /Un administrateur du hub doit la relancer/.test(t)], [0, 0, true], quoi + suite + ' : opérateur, renvoyé à un administrateur'); }
          await s.fermer();
        }
      }
    }
    // Un seul numéro de version, en titre ; « aucune exactement » quand le code vient de la branche.
    for (const [tag, titre, ligne] of [['v1.0.0', 'Hub 1.0.0', 0], ['v1.0.0-rc.3', 'Hub 1.0.0-rc.3', 0], [null, 'Hub 1.0.0', 1]]) {
      const s = await ouvrir({ page: 'mises-a-jour.html', suivi: AUCUN, release: Object.assign({}, VIDE, { state: 'a_jour', installed_tag: tag }) });
      await s.bloc.locator('[data-version-etat]').waitFor();
      eq([await s.bloc.locator('main').getByText(titre, { exact: true }).count(), await s.bloc.locator('main').getByText('Version publiée installée').count()], [1, ligne], 'version installée ' + tag + ' : dite une fois, en titre');
      await s.fermer();
    }
    for (const [action, titre, corps] of [['hub-update@v1.0.1', /Installer la version 1\.0\.1 du hub \?/, 'hub-update@v1.0.1'], ['hub-update', /Mettre à jour le hub \?/, 'hub-update']]) {
      const s = await ouvrir({ page: 'mises-a-jour.html', suivi: fini('echec', { action }), release: DISPO, largeur: 390 });
      const b = s.bouton('Reprendre la mise à jour');
      await b.focus();
      await s.page.keyboard.press('Enter');
      ok(titre.test(await s.dlg.innerText()), 'Reprendre (' + action + ') : même confirmation');
      eq(await s.dlg.locator('.pied button:focus').innerText(), 'Annuler', 'ouverte sur « Annuler »');
      await s.page.keyboard.press('Enter');
      await s.dlg.waitFor({ state: 'hidden' });
      eq(s.h.ecritures, [], 'Entrée ne relance rien');
      if (action !== 'hub-update') { await capture(s, 'page-reprendre-390', true); }
      await b.click();
      s.h.suivi = fini('echec', { action, demande: { action, requested_at: '2027-01-10T09:00:00Z' } });
      await s.dlg.locator('.pied button').last().click();
      await s.etat('demandee');
      eq(s.h.ecritures, [['POST', '/api/v1/host/request', { action: corps }]], 'même demande qu’à l’origine, une fois');
      await s.fermer();
    }

    // ---- 7. compte rendu : date, action, résultat et auteur au-dessus du texte
    const la = { action: 'hub-update@v1.0.1', started_at: '2027-01-10T08:10:00Z', finished_at: '2027-01-10T08:50:00Z', ok: false, output: 'sortie <b>brute</b>' };
    for (const [quoi, host, attendu] of [
      ['demandée par Camille', { last_action: la, requested_by: 'Camille', requested_at: '2027-01-10T08:08:00Z' }, /Action.*(Mettre à jour · 1\.0\.1|Installer la version 1\.0\.1 du hub).*Résultat.*échec.*Demandée par.*Camille/],
      ['autre demande depuis', { last_action: la, requested_by: 'Camille', requested_at: '2027-01-10T08:30:00Z' }, /Demandée par.*inconnu/],
      ['demande trop ancienne', { last_action: la, requested_by: 'Camille', requested_at: '2027-01-10T07:30:00Z' }, /Demandée par.*inconnu/],
      ['refusée par la machine', { last_action: Object.assign({}, la, { action: 'upgrade', refus: 'maj_en_cours' }), requested_by: null, requested_at: null }, /Résultat.*refusée, le hub se mettait à jour/],
    ]) {
      for (const [page, nom] of [['mises-a-jour.html', 'Compte rendu'], ['serveur.html', 'Voir le compte rendu']]) {
        const s = await ouvrir({ page, suivi: AUCUN, host: Object.assign({ updates: { apt_count: 3 } }, host) });
        await s.bouton(nom).first().click();
        const t = (await s.dlg.innerText()).replace(/\s+/g, ' ');
        ok(attendu.test(t) && /Date.*10/.test(t), page + ', ' + quoi + ' : ' + t.slice(0, 150));
        eq([await s.dlg.locator('pre').innerText(), await s.dlg.evaluate((d) => !!(d.querySelector('[data-compte-rendu]').compareDocumentPosition(d.querySelector('pre')) & 4))], [la.output, true], 'texte tel quel, sous l’en-tête');
        if (quoi === 'demandée par Camille') { await capture(s, 'compte-rendu-' + page.replace('.html', '')); }
        await s.fermer();
      }
    }
    { // « Coupure » entier, jamais coupé au milieu du mot ; « HEAD » n'est pas une branche
      const s = await ouvrir({ page: 'mises-a-jour.html', suivi: AUCUN, release: DISPO, largeur: 390 });
      const coupes = await s.bloc.locator('main span').evaluateAll((l) => l.filter((e) => /^(Coupure|Downtime)/.test(e.textContent)).map((e) => {
        const r = document.createRange(), t = document.createTreeWalker(e, 4).nextNode();
        r.setStart(t, 0); r.setEnd(t, t.data.split(' ')[0].length);
        return r.getClientRects().length;
      }));
      ok(coupes.length > 0 && coupes.every((c) => c === 1), '« Coupure » tient sur une ligne ' + JSON.stringify(coupes));
      await s.fermer();
      const api = jeu('mises-a-jour.json').api['/api/v1/host'].state.updates;
      const t = await ouvrir({ page: 'mises-a-jour.html', suivi: AUCUN, release: DISPO, host: { updates: Object.assign({}, api, { hub_branch: 'HEAD' }) } });
      ok(!/HEAD/.test(await t.bloc.locator('main').textContent()), '« HEAD » jamais montré comme une branche');
      await t.fermer();
    }

    eq(erreurs, [], 'aucune erreur de script');
    eq(sorties, [], 'aucune adresse hors de 127.0.0.1');
    console.log('test-hub-vigie-maj : ' + n + ' vérifications');
  } finally {
    await nav.close();
    await srv.fermer();
  }
})().catch((e) => { console.error(e); process.exitCode = 1; });
