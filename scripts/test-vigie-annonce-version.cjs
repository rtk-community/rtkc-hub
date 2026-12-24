// SPDX-License-Identifier: AGPL-3.0-or-later
// Annonce d'une version publiée du hub dans l'interface Vigie, dans Chromium, contre un FAUX hub sur
// 127.0.0.1 : bandeau de toutes les pages (administrateur seulement, jaune ou rouge, gravité en toutes
// lettres, français et anglais, 1440 et 390 px, thèmes clair, sombre et daltoniens) et panneau « Hub » de
// Système › Mises à jour (chaque état, recherche, installation de la version montrée, candidates).
// Les pages sont les vraies, les réponses viennent des jeux tests/vigie/*.json. Toute adresse hors de
// 127.0.0.1 est coupée et comptée comme une faute.
// Usage : node scripts/test-vigie-annonce-version.cjs [dossier vigie] [dossier build/gen/vigie] [--captures DOSSIER]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const faux = require('./vigie-bases-faux-hub.cjs');

const libres = process.argv.slice(2).filter((a, i, v) => !a.startsWith('--') && !(i > 0 && v[i - 1] === '--captures'));
const iCap = process.argv.indexOf('--captures');
const CAPTURES = iCap > 0 ? path.resolve(process.argv[iCap + 1]) : null;
const DIR = path.resolve(libres[0] || 'c/rtkc-hub/vigie');
const GEN = path.resolve(libres[1] || 'c/rtkc-hub/build/gen/vigie');
const JEUX = path.resolve(DIR, '..', 'tests', 'vigie');
const ROUTE = '/api/v1/host/release';
let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(a, b, quoi) { n++; assert.deepStrictEqual(a, b, quoi + ' : ' + JSON.stringify(a)); console.log('ok    ' + quoi); }

const RESUME = { fr: 'Corrige la lecture des sauvegardes chiffrées et la carte des bases.', en: 'Fixes reading of encrypted backups and the base map.' };
const VIDE = { reason: null, checked_at: '2027-01-10T08:55:00Z', tried_at: '2027-01-10T08:55:00Z', last_ok: true, unfinished: false, installed_tag: 'v1.0.0', installed_suspended: false,
  hidden_candidates: 0, version: null, manual: null, banner: null, search: { state: 'none', at: null }, candidates: false };
const etat = (state, o) => Object.assign({}, VIDE, { state }, o);
const version = (severity, o) => Object.assign({ tag: 'v1.0.1', published_at: '2027-01-10T07:00:00Z', severity, announced: true, due_at: null }, RESUME, o);
const bandeau = (severity) => Object.assign({ tag: 'v1.0.1', severity }, RESUME);
const MAIN = (g) => ({ manual: Object.assign({ tag: 'v1.0.9', published_at: '2027-01-10T07:00:00Z', severity: g }, RESUME), banner: Object.assign({ tag: 'v1.0.9', severity: g, manual: true }, RESUME) });
const dispo = (g, o) => etat('disponible', Object.assign({ version: version(g), banner: bandeau(g) }, o));
const jeu = (nom) => JSON.parse(fs.readFileSync(path.join(JEUX, nom), 'utf8'));
const serveur = jeu('serveur.json').api;

(async () => {
  const srv = await faux.demarrer(DIR, GEN);
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [], sorties = [];
  // o : page, api (réponses), release (objet, ou fonction de la requête rendant une réponse), role, largeur, theme, daltonien, langue
  async function ouvrir(o) {
    const h = { ecritures: [], lues: 0, release: o.release, request: null };
    const ctx = await nav.newContext({ locale: 'fr-FR', timezoneId: 'Europe/Paris', viewport: { width: o.largeur || 1440, height: 900 }, serviceWorkers: 'block' });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', c.theme || 'dark'); localStorage.setItem('rtkc.daltonien', c.daltonien ? '1' : '0');
      localStorage.setItem('rtkc.lang', c.langue || 'fr'); localStorage.setItem('rtkc.animations', 'off');
    }, { theme: o.theme, langue: o.langue, daltonien: o.daltonien });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url()), p = url.pathname;
      if (url.origin !== srv.url) { if (!/^(data|blob):/.test(req.url())) { sorties.push(req.url()); } return r.abort(); }
      if (!p.startsWith('/api/')) { return r.continue(); }
      if (req.method() !== 'GET') {
        h.ecritures.push([req.method(), p, req.postData() ? JSON.parse(req.postData()) : null]);
        if (o.ecrire) { const x = o.ecrire(h, req.method(), p, JSON.parse(req.postData() || 'null')); if (x) { return r.fulfill(x); } }
        return r.fulfill({ json: { ok: true } });
      }
      if (p === ROUTE) {
        h.lues++;
        if (typeof h.release === 'function') { return h.release(r); }
        return h.release ? r.fulfill({ json: h.release }) : r.fulfill({ status: 404, json: { error: 'route inconnue' } });
      }
      if (p === '/api/v1/me' && o.role) { return r.fulfill({ json: { id: 1, username: 'essai', role: o.role, auth: 'session' } }); }
      if (p === '/api/v1/demo/settings') { return r.fulfill({ json: { enabled: !!o.demo, active: !!o.demo } }); }
      const v = o.api[p + url.search] !== undefined ? o.api[p + url.search] : o.api[p];
      if (p === '/api/v1/host' && v && h.request) { v.state.request = h.request; v.state.requested_at = '2027-01-10T09:00:00Z'; }
      return v === undefined ? r.fulfill({ status: 404, json: { error: 'route inconnue' } }) : r.fulfill({ json: v });
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(10000);
    page.on('pageerror', (e) => erreurs.push(o.page + ' : ' + e.message));
    await page.clock.setFixedTime(new Date('2027-01-10T09:00:00Z'));
    await page.goto(srv.url + '/vigie/' + o.page);
    const bloc = page.locator('[data-lang]:not([hidden])');
    await bloc.locator('main.main').waitFor({ state: 'attached' });
    return { h, page, bloc, b: bloc.locator('[data-version-bandeau]'), fermer: () => ctx.close(),
      texte: async (sel) => (await bloc.locator(sel).first().innerText()).replace(/\s+/g, ' ').trim() };
  }
  // Fin des animations avant toute mesure ou capture.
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
    const st = getComputedStyle(e), app = e.closest('.app'), sous = nb(getComputedStyle(app).backgroundColor), f = nb(st.backgroundColor), t = nb(st.color);
    const fond = [0, 1, 2].map((i) => f[i] * f[3] + sous[i] * (1 - f[3])), a = lum(t), b = lum(fond), r = e.getBoundingClientRect(), l = e.querySelector('a').getBoundingClientRect();
    return { contraste: (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05), bord: st.borderLeftColor, gauche: r.left, droite: r.right, lien: l.height, lienDroite: l.right, large: document.documentElement.scrollWidth, vue: innerWidth, police: st.fontFamily };
  });

  try {
    const accueil = jeu('accueil.json').api, maj = jeu('mises-a-jour.json').api;

    // ---- 1. toutes les pages à en-tête
    const pages = fs.readdirSync(JEUX).filter((f) => f.endsWith('.json')).map((f) => jeu(f)).filter((j) => j.page && fs.existsSync(path.join(DIR, j.page.split('#')[0])) &&
      /src="coquille\.js"/.test(fs.readFileSync(path.join(DIR, j.page.split('#')[0]), 'utf8')) && j.api && j.api['/api/v1/me']);
    ok(pages.length >= 20, pages.length + ' pages à en-tête essayées');
    for (const j of pages) {
      const s = await ouvrir({ page: j.page, api: j.api, role: 'admin', release: dispo('normale') });
      await s.b.waitFor();
      ok(await s.b.count() === 1 && await s.b.evaluate((e) => !e.closest('main') && !!(e.compareDocumentPosition(e.closest('.app').querySelector('main')) & 4)), j.page + ' : un bandeau, avant le contenu');
      await s.fermer();
    }

    // ---- 2. couleurs, gravité écrite, langues, largeurs, thèmes
    const phrases = {
      fr: { normale: /^Nouvelle version du hub : 1\.0\.1\. Corrige la lecture des sauvegardes chiffrées et la carte des bases\. Ouvrir Système › Mises à jour$/,
        securite: /^Mise à jour de sécurité du hub : 1\.0\.1, à installer sans attendre\. /, 'defaut-grave': /^Défaut grave corrigé dans le hub 1\.0\.1 : à installer sans attendre\. / },
      en: { normale: /^New hub version: 1\.0\.1\. Fixes reading of encrypted backups and the base map\. Open System › Updates$/,
        securite: /^Hub security update: 1\.0\.1, to install without waiting\. /, 'defaut-grave': /^Serious defect fixed in hub 1\.0\.1: to install without waiting\. / } };
    for (const langue of ['fr', 'en']) {
      for (const g of ['normale', 'securite', 'defaut-grave']) {
        const s = await ouvrir({ page: 'accueil.html', api: accueil, release: dispo(g), langue });
        await s.b.waitFor();
        ok(phrases[langue][g].test(await s.texte('[data-version-bandeau]')), langue + ', ' + g + ' : version, gravité en toutes lettres et résumé');
        eq([await s.b.getAttribute('data-version-bandeau'), await s.b.getAttribute('role')], [g === 'normale' ? 'jaune' : 'rouge', 'status'], langue + ', ' + g + ' : couleur et rôle');
        if (langue === 'fr' && g === 'securite') {
          await s.b.locator('a').click();
          await s.page.waitForURL(/\/vigie\/mises-a-jour\.html$/);
          ok(true, 'le lien ouvre Système › Mises à jour');
        }
        await s.fermer();
      }
    }
    for (const [langue, g, phrase] of [['fr', 'securite', /^Mise à jour de sécurité du hub : 1\.0\.9\. Le code de ce hub a été modifié sur place : à reprendre à la main, sans attendre\. /],
      ['fr', 'defaut-grave', /^Défaut grave corrigé dans le hub 1\.0\.9\. Le code de ce hub a été modifié/], ['en', 'securite', /^Hub security update: 1\.0\.9\. The code of this hub was changed locally: to merge by hand/],
      ['en', 'defaut-grave', /^Serious defect fixed in hub 1\.0\.9\. The code of this hub was changed locally/]]) {
      const s = await ouvrir({ page: 'accueil.html', api: accueil, release: etat('divergente', MAIN(g)), langue });
      await s.b.waitFor();
      ok(phrase.test(await s.texte('[data-version-bandeau]')) && await s.b.getAttribute('data-version-bandeau') === 'rouge', langue + ', ' + g + ', code local modifié : bandeau rouge, à reprendre à la main');
      await s.fermer();
    }
    { // résumé piégé : texte, jamais du balisage
      const mal = { fr: '<img src=x onerror="document.title=1"><b>a</b>', en: '<b>a</b>' };
      for (const page of ['accueil.html', 'mises-a-jour.html']) {
        const s = await ouvrir({ page, api: page === 'accueil.html' ? accueil : maj, release: etat('disponible', { version: Object.assign(version('normale'), mal), banner: Object.assign(bandeau('normale'), mal) }) });
        await s.b.waitFor();
        ok((await s.texte('[data-version-bandeau]')).includes(mal.fr) && await s.bloc.locator('[data-version-bandeau] img, [data-version-etat] img, [data-version-etat] b').count() === 0, page + ' : balises du résumé montrées telles quelles');
        await s.fermer();
      }
    }
    for (const g of ['critique', undefined]) {
      const s = await ouvrir({ page: 'accueil.html', api: accueil, release: dispo(g) });
      await s.b.waitFor();
      eq(await s.b.getAttribute('data-version-bandeau'), 'jaune', 'gravité ' + (g || 'absente') + ' : jaune, jamais devinée');
      await s.fermer();
    }
    for (const largeur of [1440, 390]) {
      for (const theme of ['light', 'dark']) {
        for (const daltonien of [false, true]) {
          const bords = [];
          for (const g of ['normale', 'securite']) {
            const s = await ouvrir({ page: 'accueil.html', api: accueil, release: dispo(g), largeur, theme, daltonien });
            await s.b.waitFor(); await pose(s);
            const m = await mesure(s);
            bords.push(m.bord);
            const quoi = `${largeur} px, ${theme}${daltonien ? ' daltonien' : ''}, ${g}`;
            ok(m.contraste >= 7 && m.lien >= 44 && m.gauche >= 0 && m.droite <= m.vue && m.lienDroite <= m.vue && m.large <= m.vue && /Verdana/.test(m.police), quoi + ' : lisible (' + m.contraste.toFixed(1) + '), lien de 44 px, rien ne déborde');
            if (!daltonien) { await capture(s, `accueil-${g === 'normale' ? 'jaune' : 'rouge'}-${largeur}-${theme === 'light' ? 'clair' : 'sombre'}`); }
            await s.fermer();
          }
          ok(bords[0] !== bords[1], `${largeur} px, ${theme}${daltonien ? ' daltonien' : ''} : deux couleurs`);
        }
      }
    }

    // ---- 3. pas de bandeau : autres comptes, rien à annoncer, hub plus ancien, erreurs
    for (const role of ['operator', 'viewer', 'owner']) {
      // Le hub ne rend le bandeau qu'à l'administrateur ; la page ne le montre pas non plus si on le lui donne.
      const s = await ouvrir({ page: 'accueil.html', api: accueil, role, release: dispo('securite') });
      eq(await s.b.count(), 0, role + ' : aucun bandeau');
      const avant = s.h.lues;
      const fait = await s.page.evaluate(() => { const v = Vigie.rendus.faits + Vigie.rendus.sautes; Vigie.rafraichir(); return v; });
      await s.page.waitForFunction((v) => Vigie.rendus.faits + Vigie.rendus.sautes > v, fait);
      ok(s.h.lues === 0 && avant === 0, role + ' : la version n\'est jamais demandée');
      await s.fermer();
    }
    const cas = { 'hub plus ancien (404)': null, 'rien à annoncer': etat('a_jour'), 'erreur 500': (r) => r.fulfill({ status: 500, json: { error: 'panne' } }),
      'réponse coupée': (r) => r.abort(), 'pas du JSON': (r) => r.fulfill({ body: '<html>' }), 'relais en panne (503)': (r) => r.fulfill({ status: 503, body: '' }) };
    for (const nom of Object.keys(cas)) {
      const s = await ouvrir({ page: 'accueil.html', api: accueil, release: cas[nom] });
      await s.bloc.locator('main h1, main section').first().waitFor();
      eq([await s.b.count(), await s.bloc.locator('.offbar').count()], [0, 0], nom + ' : pas de bandeau, la page marche');
      await s.fermer();
    }
    { // retirée ou annoncée entre deux relectures
      const s = await ouvrir({ page: 'accueil.html', api: accueil, release: dispo('normale') });
      await s.b.waitFor();
      s.h.release = etat('aucune_proposee');
      await s.page.evaluate(() => Vigie.rafraichir());
      await s.b.waitFor({ state: 'detached' });
      s.h.release = dispo('securite');
      await s.page.evaluate(() => Vigie.rafraichir());
      await s.bloc.locator('[data-version-bandeau="rouge"]').waitFor();
      ok(true, 'version suspendue : bandeau retiré à la relecture ; correction de sécurité : bandeau rouge à la relecture');
      await s.fermer();
      const d = await ouvrir({ page: 'accueil.html', api: accueil, release: dispo('normale'), demo: true, role: 'admin' });
      await d.b.waitFor();
      eq(await d.bloc.locator('[data-demo-bandeau]').count(), 1, 'le bandeau du mode démonstration reste à côté');
      await d.fermer();
    }

    // ---- 4. Système › Mises à jour
    const PANNEAU = '[data-version-etat]';
    const etats = [
      ['a-jour', etat('a_jour'), /À jour : aucune version publiée plus récente/, false],
      ['version-disponible', dispo('normale'), /Version 1\.0\.1 disponible.*Corrige la lecture.*Gravité déclarée ordinaire.*Publiée 10 janv?\.? 2027/i, true],
      ['securite', dispo('securite'), /Version 1\.0\.1 disponible.*Gravité déclarée faille de sécurité corrigée/, true],
      ['pas-encore-annoncee', etat('disponible', { version: version('normale', { announced: false, due_at: '2027-01-17T07:00:00Z' }), search: { state: 'done', at: '2027-01-10T08:50:00Z' } }), /Pas encore annoncée à ce hub.*peut être installée dès maintenant.*Recherche faite/, true],
      ['non-verifiable', etat('non_verifiable', { reason: 'failed', checked_at: '2027-01-08T06:12:00Z', search: { state: 'failed', at: '2027-01-10T08:50:00Z' } }), /Impossible à vérifier.*a échoué.*On ne sait pas si une version attend.*Dernière recherche réussie 8 janv?\.? 2027.*La dernière recherche a échoué/i, false],
      ['jamais-lue', etat('non_verifiable', { reason: 'no_report', checked_at: null }), /Impossible à vérifier.*Dernière recherche réussie aucune/, false],
      ['connue-mais-ancienne', etat('non_verifiable', { reason: 'stale', version: version('securite'), banner: bandeau('securite') }), /Version 1\.0\.1 disponible.*Impossible à vérifier\. La dernière lecture réussie est trop ancienne\. Cette version était proposée à la dernière recherche réussie/, true],
      ['connue-mais-ratee', etat('non_verifiable', { reason: 'failed', version: version('normale'), banner: bandeau('normale') }), /Version 1\.0\.1 disponible.*a échoué \(.*\)\. Cette version était proposée à la dernière recherche réussie/, true],
      ['inachevee', dispo('normale', { unfinished: true }), /Version 1\.0\.1 disponible.*La dernière mise à jour n’est pas allée au bout : le code est récupéré, mais il n’est pas en service\. La relancer avec « Mettre à jour »/, true],
      ['inachevee-et-ratee', etat('non_verifiable', { reason: 'failed', unfinished: true }), /Une mise à jour du hub n’est pas allée au bout.*a échoué/, false],
      ['a-reprendre', etat('divergente', MAIN('securite')), /Comparaison impossible.*Une faille de sécurité est corrigée dans la version 1\.0\.9\. Le code de ce hub a été modifié sur place.*à la main.*Corrige la lecture.*Gravité déclarée faille de sécurité corrigée/, false],
      ['aucune-publiee', etat('aucune_publiee', { installed_tag: null }), /Aucune version du hub n’est encore publiée/, false],
      ['a-venir', etat('non_annoncee'), /Une version publiée plus récente existe.*« Rechercher » la montre sans attendre son tour, en 5 minutes au plus/, false],
      ['suspendue', etat('aucune_proposee', { installed_suspended: true }), /Aucune version à proposer.*a été suspendue par ses auteurs/, false],
      ['divergente', etat('divergente'), /Comparaison impossible/, false],
      ['attente', etat('a_jour', { search: { state: 'pending', at: '2027-01-10T08:59:00Z' } }), /Recherche demandée : la machine répond dans les 5 minutes/, false],
    ];
    const CAPT = { 'a-jour': 1, 'version-disponible': 1, 'non-verifiable': 1, 'aucune-publiee': 1, inachevee: 1, 'a-reprendre': 1 };
    for (const [nom, release, attendu, installable] of etats) {
      for (const [largeur, theme] of CAPT[nom] ? [[1440, 'light'], [1440, 'dark'], [390, 'light'], [390, 'dark']] : [[390, 'light']]) {
        const s = await ouvrir({ page: 'mises-a-jour.html', api: maj, release, largeur, theme });
        await s.bloc.locator(PANNEAU).waitFor();
        const t = await s.texte(PANNEAU);
        ok(attendu.test(t), nom + ', ' + largeur + ' px, ' + theme + ' : ' + t.slice(0, 90));
        ok(/à jour/i.test(t.replace(/mettre à jour|mise à jour/gi, '')) === (nom === 'a-jour' || nom === 'attente'), nom + ' : « à jour » seulement si c\'est vérifié');
        eq([/On ne sait pas si une version attend/.test(t), /on ne sait pas si elle l’est encore/.test(t)], [release.state === 'non_verifiable' && !release.version, release.state === 'non_verifiable' && !!release.version], nom + ' : rien de contradictoire');
        eq([await s.bloc.locator('main', { hasText: 'Code récupéré, pas en service' }).count(), await s.bloc.locator('main', { hasText: 'Code installé' }).count()], release.unfinished ? [1, 0] : [0, 1], nom + ' : ligne du code nommée justement');
        eq([await s.bloc.locator(PANNEAU + ' button', { hasText: /^Mettre à jour$/ }).count(), await s.bloc.locator(PANNEAU + ' button', { hasText: 'Rechercher' }).count()], [installable ? 1 : 0, 1], nom + ' : boutons');
        await pose(s);
        const g = await s.bloc.locator(PANNEAU).evaluate((e) => ({ large: document.documentElement.scrollWidth, vue: innerWidth, h: Array.from(e.querySelectorAll('button:not([role=switch])')).map((b) => b.getBoundingClientRect().height),
          coupe: Array.from(e.querySelectorAll('*')).filter((x) => !x.closest('[role=switch]') && x.scrollWidth > x.clientWidth + 1 && x.clientWidth > 0 && getComputedStyle(x).display !== 'inline').map((x) => x.outerHTML.slice(0, 200)) }));
        ok(g.large <= g.vue && g.h.every((x) => x >= 44) && g.coupe.length === 0, nom + ', ' + largeur + ' px : rien ne déborde, boutons de 44 px' + (g.coupe[0] || ''));
        if (CAPT[nom]) { await capture(s, `mises-a-jour-${nom}-${largeur}-${theme === 'light' ? 'clair' : 'sombre'}`, true); }
        await s.fermer();
      }
    }
    { // anglais : aucun texte français dans le panneau
      for (const [nom, release] of etats) {
        const r = JSON.parse(JSON.stringify(release));
        const s = await ouvrir({ page: 'mises-a-jour.html', api: maj, release: r, langue: 'en' });
        await s.bloc.locator(PANNEAU).waitFor();
        const t = await s.texte(PANNEAU);
        ok(!/[éèàùêç]|undefined|Rechercher/.test(t) && /Last successful search/.test(t), nom + ' : anglais complet');
        eq([/Whether a version is waiting is not known/.test(t), /This version was offered at the last successful search/.test(t), /The last update did not complete: the code was fetched but is not in service/.test(t), /within 5 minutes\./.test(t) && /without waiting for its turn/.test(t), /security flaw is fixed in version 1\.0\.9.*by hand/.test(t)],
          [r.state === 'non_verifiable' && !r.version, r.state === 'non_verifiable' && !!r.version, nom === 'inachevee', nom === 'a-venir', nom === 'a-reprendre'], nom + ' : anglais, phrases justes');
        await s.fermer();
      }
    }
    { // lecteur : état sans action
      const s = await ouvrir({ page: 'mises-a-jour.html', api: maj, role: 'operator', release: etat('disponible', { version: version('normale') }) });
      await s.bloc.locator(PANNEAU).waitFor();
      eq(await s.bloc.locator(PANNEAU + ' button').count(), 0, 'opérateur : état lisible, aucun bouton');
      await s.fermer();
      const v = await ouvrir({ page: 'mises-a-jour.html', api: maj, release: null });
      await v.bloc.locator('main section').first().waitFor();
      eq([await v.bloc.locator(PANNEAU).count(), await v.bloc.locator('main button', { hasText: 'Mettre à jour le hub' }).count()], [0, 1], 'hub plus ancien : panneau d\'avant, bouton existant gardé');
      await v.fermer();
    }
    { // rechercher, refus, installer, candidates
      const s = await ouvrir({ page: 'mises-a-jour.html', api: maj, release: dispo('normale'),
        ecrire: (h, m, p, c) => {
          if (p === ROUTE + '/search') {
            if (h.refus) { return { status: 409, json: { error: 'une autre demande attend la machine <b>', code: 'conflict' } }; }
            h.release = dispo('normale', { search: { state: 'pending', at: '2027-01-10T09:00:00Z' } }); return { json: h.release };
          }
          if (p === ROUTE) { h.release = dispo('normale', { candidates: c.candidates }); return { json: h.release }; }
          if (p === '/api/v1/host/request') { h.request = c.action; }
          return null;
        } });
      const chercher = s.bloc.locator(PANNEAU + ' button', { hasText: 'Rechercher' });
      const place = () => s.page.evaluate(() => [document.activeElement.id, document.activeElement.getAttribute('aria-disabled')]);
      s.h.refus = true;
      await chercher.click();
      await s.bloc.locator(PANNEAU + ' [role="alert"]').waitFor();
      ok(/une autre demande attend la machine <b>/.test(await s.texte(PANNEAU + ' [role="alert"]')), 'refus du hub montré tel quel');
      eq(await place(), ['mj-chercher', null], 'après un refus, le clavier reste sur « Rechercher »');
      s.h.refus = false;
      // Second appui avant la réponse : sans effet.
      await chercher.evaluate((b) => { b.click(); b.click(); });
      await s.bloc.locator(PANNEAU, { hasText: 'Recherche demandée : la machine répond' }).waitFor();
      eq(await place(), ['mj-chercher', null], 'après la recherche, le clavier reste sur « Rechercher »');
      ok(/Rien ne sera installé/.test(await s.texte(PANNEAU)), 'recherche demandée, rien ne sera installé');
      eq(s.h.ecritures.map((e) => e[1]), [ROUTE + '/search', ROUTE + '/search'], 'rechercher ne demande aucune installation');
      const maj1 = s.bloc.locator(PANNEAU + ' button', { hasText: /^Mettre à jour$/ }), dlg = s.page.locator('.voile .dlg');
      await maj1.click();
      ok(/Installer la version 1\.0\.1 du hub \?.*Installe exactement la version 1\.0\.1/.test((await dlg.innerText()).replace(/\s+/g, ' ')), 'la confirmation dit la version exacte');
      eq(await dlg.locator('.pied button:focus').innerText(), 'Annuler', 'elle s\'ouvre sur « Annuler »');
      await s.page.keyboard.press('Enter');
      await dlg.waitFor({ state: 'hidden' });
      eq(s.h.ecritures.length, 2, 'Entrée n\'installe rien');
      await maj1.click();
      await dlg.locator('.pied button').last().click();
      await s.bloc.locator('main', { hasText: 'Mettre à jour · 1.0.1' }).waitFor();
      eq(s.h.ecritures[2], ['POST', '/api/v1/host/request', { action: 'hub-update@v1.0.1' }], 'installe la version montrée, nommée dans la demande en attente');
      const dev = s.bloc.locator('main button', { hasText: 'Mettre à jour le hub' }), avance = s.bloc.locator('main details[data-avance] summary');
      ok(!(await dev.isVisible()), 'version publiée : le code en développement est rangé dans « Avancé »');
      await avance.focus();
      await s.page.keyboard.press('Enter');
      await dev.click();
      ok(/dernier code de la branche suivie, y compris ce qui n’est pas encore publié/.test(await dlg.innerText()), 'le bouton existant dit ce qu\'il installe');
      await dlg.locator('.pied button').last().click();
      await dlg.waitFor({ state: 'hidden' });
      eq(s.h.ecritures[3], ['POST', '/api/v1/host/request', { action: 'hub-update' }], 'et garde son effet');
      const rc = s.bloc.locator('#mj-rc');
      eq([await rc.getAttribute('role'), await rc.getAttribute('aria-checked')], ['switch', 'false'], 'versions candidates : éteint d\'origine');
      await rc.focus();
      await s.page.keyboard.press('Space');
      await s.bloc.locator('#mj-rc[aria-checked="true"]').waitFor();
      eq(await place(), ['mj-rc', null], 'après l\'interrupteur, le clavier y reste');
      eq(s.h.ecritures[4], ['PUT', ROUTE, { candidates: true }], 'au clavier : le réglage part');
      ok(/versions candidates \(rc\) : activé/.test(await s.texte(PANNEAU)), 'l\'état du réglage est écrit');
      await s.fermer();
    }
    for (const [demande, texte] of [['hub-update@v1.0.1', 'Installer la version 1.0.1 du hub'], ['hub-check', 'Rechercher une version du hub'], ['hub-update', 'Mettre à jour le hub']]) { // page Serveur
      const api = JSON.parse(JSON.stringify(serveur));
      const st = api['/api/v1/host?detail=c'].state;
      Object.assign(st, { request: demande, requested_at: '2027-01-10T09:00:00Z', requested_by: 'essai' });
      const s = await ouvrir({ page: 'serveur.html', api, release: etat('a_jour') });
      ok((await s.bloc.locator('main').textContent()).includes(texte + ' · par essai'), 'Serveur : demande « ' + demande + ' » en toutes lettres');
      await s.fermer();
    }
    { // lecture de la version lente : la page n'attend pas, le bandeau est posé à l'arrivée
      let repondre = null;
      const s = await ouvrir({ page: 'accueil.html', api: accueil, release: (r) => { repondre = () => r.fulfill({ json: dispo('normale') }); } });
      await s.bloc.locator('main section').first().waitFor();
      eq([!!repondre, await s.b.count()], [true, 0], 'version pas encore reçue : la page est déjà affichée');
      await repondre();
      await s.b.waitFor();
      ok(await s.bloc.locator('main section').count() > 0, 'réponse arrivée : le bandeau est posé sur la page affichée');
      // Un dialogue ouvert n'est pas effacé par une réponse tardive.
      repondre = null;
      const lues = s.h.lues;
      s.h.release = (r) => { repondre = () => r.fulfill({ json: dispo('securite') }); };
      const faits = await s.page.evaluate(() => { const v = Vigie.rendus.faits + Vigie.rendus.sautes; Vigie.rafraichir(); return v; });
      await s.page.waitForFunction((v) => Vigie.rendus.faits + Vigie.rendus.sautes > v, faits);
      eq([s.h.lues, await s.b.getAttribute('data-version-bandeau')], [lues + 1, 'jaune'], 'relecture lente : l\'annonce d\'avant reste en attendant');
      const reportes = await s.page.evaluate(() => { const d = document.createElement('dialog'); d.id = 'essai'; document.querySelector('[data-lang]:not([hidden]) .app').appendChild(d); d.textContent = 'x'; d.show(); return Vigie.rendus.reportes; });
      await repondre();
      await s.page.waitForFunction((v) => Vigie.rendus.reportes > v, reportes);
      eq([await s.page.locator('#essai[open]').count(), await s.b.getAttribute('data-version-bandeau')], [1, 'jaune'], 'dialogue ouvert : rien n\'est redessiné');
      s.h.release = dispo('securite');
      await s.page.evaluate(() => document.getElementById('essai').remove());
      await s.bloc.locator('[data-version-bandeau="rouge"]').waitFor();
      ok(true, 'dialogue fermé : la nouvelle annonce est posée');
      await s.fermer();
    }
    { // annonce gardée 5 minutes dans l'onglet : pas une requête de plus à chaque page
      const s = await ouvrir({ page: 'accueil.html', api: accueil, release: dispo('normale') });
      await s.b.waitFor();
      eq(s.h.lues, 1, 'première page : version lue une fois');
      const rouvrir = async (page) => { await s.page.goto(srv.url + '/vigie/' + page); await s.bloc.locator('main.main').waitFor({ state: 'attached' }); };
      await rouvrir('accueil.html');
      await s.b.waitFor();
      eq(s.h.lues, 1, 'page suivante : bandeau montré sans nouvelle lecture');
      await s.page.evaluate(() => sessionStorage.setItem('rtkc.annonce', JSON.stringify(Object.assign(JSON.parse(sessionStorage.getItem('rtkc.annonce')), { compte: 'quelqu-un-d-autre' }))));
      await rouvrir('accueil.html');
      await s.b.waitFor();
      eq(s.h.lues, 2, 'annonce gardée pour un autre compte : relue');
      s.h.release = etat('a_jour');
      await s.page.clock.setFixedTime(new Date('2027-01-10T09:05:01Z'));
      await rouvrir('accueil.html');
      eq([s.h.lues, await s.b.count()], [3, 0], 'après 5 minutes : relue, le bandeau d\'une version suspendue ou installée disparaît');
      await s.fermer();
      const m = await ouvrir({ page: 'mises-a-jour.html', api: maj, release: dispo('normale') });
      await m.b.waitFor();
      m.h.release = etat('a_jour');
      await m.page.goto(srv.url + '/vigie/mises-a-jour.html');
      await m.bloc.locator('main', { hasText: 'aucune version publiée plus récente' }).waitFor();
      eq([m.h.lues, await m.b.count()], [2, 0], 'Mises à jour : relue à chaque ouverture, une seule fois, bandeau et panneau d\'accord');
      await m.fermer();
    }
    eq(erreurs, [], 'aucune erreur de script');
    eq(sorties, [], 'aucune requête hors de 127.0.0.1');
  } finally {
    await nav.close();
    await srv.fermer();
  }
  console.log('\ntest-vigie-annonce-version : ' + n + ' vérifications');
})().catch((e) => { console.error(e); process.exit(1); });
