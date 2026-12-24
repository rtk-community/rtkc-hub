// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Météo et ionosphère » de l'interface Vigie (/vigie/meteo.html), dans Chromium, contre le VRAI
// hub C lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute
// autre adresse est coupée et comptée comme une faute). Politique de sécurité en mode bloquant : aucune
// violation permise. Aucun service météo n'est contacté : la source est un FAUX serveur lancé ici, sur
// 127.0.0.1, qui répond dans le format connu d'Open-Meteo ; l'adresse de l'indice Kp et celle de l'EPN
// pointent aussi sur lui (il répond 404 : rien n'est reçu, et la page le dit).
// Critère : sur un hub neuf la page dit « coupé » et ce que la fonction apporterait ; chaque interrupteur
// allume sa partie (relue dans le hub) ; le bandeau compte juste ; l'interrupteur d'ensemble allume puis
// éteint tout ce qui est prêt, sans toucher aux adresses réglées ni aux accords.
// Usage : node scripts/audit-vigie-meteo.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const http = require('http');
const attribution = require('./vigie-attribution-meteo.cjs');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/audit-vigie-meteo.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }
function ok(cond, quoi) { n++; assert(cond, quoi); console.log('ok    ' + quoi); }

// Faux serveur de la source : réponse INVENTÉE au format connu d'Open-Meteo (bloc « current »).
function fauxServeur() {
  const etat = { meteo: [], autres: [], reponse: null };
  const srv = http.createServer((q, r) => {
    const u = new URL(q.url, 'http://127.0.0.1');
    if (u.pathname !== '/v1/forecast') { etat.autres.push(u.pathname); r.writeHead(404, { 'content-type': 'application/json' }); return r.end('{}'); }
    etat.meteo.push({ lat: Number(u.searchParams.get('latitude')), lon: Number(u.searchParams.get('longitude')), brut: q.url });
    if (etat.reponse) { r.writeHead(etat.reponse.statut, Object.assign({ 'content-type': 'application/json' }, etat.reponse.entetes || {})); return r.end(etat.reponse.corps); }
    const quand = new Date(Date.now() - 600000).toISOString().slice(0, 16);
    r.writeHead(200, { 'content-type': 'application/json' });
    r.end(JSON.stringify({ latitude: 40.4, longitude: -3.7, utc_offset_seconds: 0, timezone: 'GMT', elevation: 650,
      current: { time: quand, interval: 900, surface_pressure: 941.6, temperature_2m: 12.3, relative_humidity_2m: 58 } }));
  });
  return new Promise((f) => srv.listen(0, '127.0.0.1', () => f({ etat, port: srv.address().port, fermer: () => new Promise((g) => srv.close(g)) })));
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const fs_ = await fauxServeur();
  const OM = `http://127.0.0.1:${fs_.port}/v1/forecast?latitude={lat}&longitude={lon}&current=surface_pressure,temperature_2m,relative_humidity_2m`;
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [], sorties = [], demandes = [];
  async function contexte(largeur) {
    const ctx = await nav.newContext({ viewport: { width: largeur || 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
    await ctx.route('**/*', (r) => {
      const u = new URL(r.request().url());
      if (u.hostname !== '127.0.0.1') { sorties.push(r.request().url()); return r.abort(); }
      return r.continue();
    });
    return ctx;
  }
  async function page(ctx) {
    const p = await ctx.newPage();
    p.setDefaultTimeout(10000);
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    p.on('request', (q) => { const u = new URL(q.url()); if (u.pathname.startsWith('/api/')) demandes.push(q.method() + ' ' + u.pathname); });
    return p;
  }
  async function api(p, methode, chemin, corps) {
    return p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
  }
  async function connecter(p, compte, mdp) {
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const r = await api(p, 'POST', '/api/v1/auth/login', { username: compte, password: mdp });
    ok(r.s === 200, 'connexion de « ' + compte + ' » (' + r.s + ')');
  }
  const V = (p) => p.locator('[data-lang]:not([hidden])');
  async function aller(p) {
    await p.goto(HUB + '/vigie/meteo.html', { waitUntil: 'networkidle' });
    await V(p).locator('[data-mt="bandeau"]').waitFor();
  }
  const inter = (p, cle) => V(p).locator('[data-partie="' + cle + '"] .interrupteur');
  const bandeau = async (p) => (await V(p).locator('[data-mt="bandeau"]').innerText()).replace(/\s+/g, ' ');
  const texte = async (p) => (await V(p).locator('main').innerText()).replace(/\s+/g, ' ');
  const ecritures = () => demandes.filter((d) => !d.startsWith('GET '));
  async function basculer(p, cle, attendu, confirmer) {
    await inter(p, cle).click();
    if (confirmer) { const d = V(p).locator('.dlg'); await d.waitFor(); await d.getByRole('button', { name: confirmer, exact: true }).click(); }
    await V(p).locator('[data-partie="' + cle + '"] .interrupteur[data-on="' + attendu + '"]').waitFor();
  }
  const R = { src: '/api/v1/meteo/sources/settings', etat: '/api/v1/meteo/sources/status', iono: '/api/v1/meteo/iono/settings', tro: '/api/v1/meteo/sinex-tro/settings', epn: '/api/v1/meteo/epn/settings' };
  const lus = async (p) => {
    const [s, i, t, e] = [await api(p, 'GET', R.src), await api(p, 'GET', R.iono), await api(p, 'GET', R.tro), await api(p, 'GET', R.epn)];
    return { source: s.j.enabled, modules: s.j.active_modules, roti: i.j.enabled, kp: i.j.kp_enabled, tro: t.j.enabled, epn: e.j.enabled };
  };

  try {
    const ctx = await contexte();
    const p = await page(ctx);
    await connecter(p, 'admin', a.mdp);

    // ---------- hub neuf : tout est éteint, la page le dit et dit ce que la fonction apporterait ----------
    demandes.length = 0;
    await aller(p);
    eq(await lus(p), { source: false, modules: [], roti: false, kp: false, tro: false, epn: false }, 'hub neuf : les quatre réglages sont éteints dans le hub');
    eq((await V(p).locator('main h1').first().textContent()).trim(), 'Météo et ionosphère', 'page : titre');
    eq(await V(p).locator('#mt-etat').innerText(), 'Météo et ionosphère : coupé', 'hub neuf : le bandeau dit « coupé »');
    let t = await texte(p);
    ok(t.includes('Le hub ne contacte aucun service météo. Rien ne sort.') && t.includes('Ce que vous pouvez allumer aujourd’hui :') && t.includes('À venir, pas encore dans cette version :') && t.includes('Une base n’est interrogée que si son propriétaire a donné son accord.'),
      'hub neuf : la page dit ce que la fonction apporterait, et la règle de l\'accord');
    eq(await V(p).locator('.subs a').evaluateAll((as) => as.map((x) => x.getAttribute('href')).filter((h) => h === 'meteo.html').length), 1, 'menu Réseau : la sous-rubrique « Météo et ionosphère » est là, fonction éteinte');
    eq(await V(p).locator('button[role=switch]').evaluateAll((bs) => bs.map((b) => (b.getAttribute('data-ms') || b.id) + '=' + b.getAttribute('aria-checked'))),
      ['maitre=false', 'source=false', 'roti=false', 'kp=false', 'sinex-tro=false', 'epn=false'], 'hub neuf : l\'interrupteur d\'ensemble et cinq de détail, tous coupés');
    eq(ecritures(), [], 'ouverture de la page : aucune écriture vers le hub');
    eq(demandes.filter((d) => /rovers/.test(d)), [], 'ouverture de la page : aucune demande ne lit les rovers');
    ok(!demandes.includes('GET /api/v1/meteo/kp'), 'indice Kp éteint : la page ne lit pas l\'indice');
    await attribution.absente(V(p), 'page éteinte');

    // ---------- chaque interrupteur allume sa partie ; le bandeau compte juste ----------
    await basculer(p, 'sinex-tro', 'true');
    eq(await lus(p), { source: false, modules: [], roti: false, kp: false, tro: true, epn: false }, 'interrupteur SINEX-TRO : seul l\'export est allumé dans le hub');
    ok((await bandeau(p)).includes('1 partie sur 4'), 'bandeau : « 1 partie sur 4 »');

    // Code d'agence de l'export : tapé dans la page, « Enregistrer », relu au hub ; l'export reste allumé.
    const agence = async () => { const r = (await api(p, 'GET', R.tro)).j; return { enabled: r.enabled, agency: r.agency }; };
    eq(await agence(), { enabled: true, agency: 'MLP' }, 'code d\'agence : celui d\'origine tant que rien n\'est tapé');
    await V(p).locator('details[data-mv="tropo-avance"]').evaluate((d) => { d.open = true; });
    await V(p).locator('#mt-tro-agence').fill('AUD');
    await V(p).locator('.save').getByRole('button', { name: 'Enregistrer', exact: true }).click();
    await V(p).locator('.save').waitFor({ state: 'hidden' });
    eq(await agence(), { enabled: true, agency: 'AUD' }, 'code d\'agence tapé puis « Enregistrer » : gardé par le hub, export toujours allumé');
    await aller(p);
    eq(await V(p).locator('#mt-tro-agence').inputValue(), 'AUD', 'page rouverte : le code d\'agence gardé par le hub est montré');

    await basculer(p, 'roti', 'true');
    eq(await lus(p), { source: false, modules: [], roti: true, kp: false, tro: true, epn: false }, 'interrupteur ROTI : la mesure de l\'ionosphère est allumée dans le hub, pas le Kp');
    ok((await bandeau(p)).includes('2 parties sur 4'), 'bandeau : « 2 parties sur 4 »');

    await inter(p, 'kp').click();
    await V(p).locator('[data-partie="kp"] .msg').waitFor();
    ok((await V(p).locator('[data-partie="kp"]').innerText()).includes('L’indice Kp n’est pas prêt'), 'Kp sans adresse : la page dit « pas prêt »');
    eq((await lus(p)).kp, false, 'Kp sans adresse : toujours éteint dans le hub');
    await V(p).locator('#mt-kp-url').fill(`http://127.0.0.1:${fs_.port}/kp.json`);
    await basculer(p, 'kp', 'true');
    eq((await lus(p)).kp, true, 'interrupteur Kp avec son adresse : allumé dans le hub');
    await V(p).locator('[data-mt-kp]').waitFor();
    ok(/^Indice Kp non reçu\. Dernière tentative il y a \d+ min\.$/.test(await V(p).locator('[data-mt-kp]').innerText()), 'Kp allumé, rien reçu (le faux serveur répond 404) : « Indice Kp non reçu. », avec l\'âge de la tentative');
    eq(await V(p).locator('[data-mt-roti]').innerText(), 'Aucune mesure encore : il faut des bases bifréquences en ligne.', 'ROTI allumé, aucune base : la page le dit');
    ok((await bandeau(p)).includes('2 parties sur 4'), 'le Kp fait partie de l\'ionosphère : le bandeau reste à 2 parties sur 4');

    await inter(p, 'epn').click();
    await V(p).locator('[data-partie="epn"] .msg').waitFor();
    ok((await V(p).locator('[data-partie="epn"]').innerText()).includes('La comparaison EPN n’est pas prête'), 'EPN sans adresse : la page dit « pas prête »');
    eq((await lus(p)).epn, false, 'EPN sans adresse : toujours éteinte dans le hub');
    await V(p).locator('#mt-epn-url').fill(`http://127.0.0.1:${fs_.port}/epn/{YYYY}/{DOY}/{SITE}.tro`);
    await basculer(p, 'epn', 'true');
    eq((await lus(p)).epn, true, 'interrupteur EPN avec son adresse : allumée dans le hub');
    ok((await bandeau(p)).includes('3 parties sur 4'), 'bandeau : « 3 parties sur 4 »');

    await inter(p, 'source').click();
    await V(p).locator('[data-partie="source"] .msg').waitFor();
    ok((await V(p).locator('[data-partie="source"]').innerText()).includes('Open-Meteo n’est pas prêt'), 'Open-Meteo sans adresse : la page dit « pas prêt »');
    eq((await lus(p)).source, false, 'Open-Meteo sans adresse : toujours éteint dans le hub');
    await V(p).locator('#mt-om-url').fill(OM);
    await basculer(p, 'source', 'true', 'Allumer');
    eq(await lus(p), { source: true, modules: ['open-meteo'], roti: true, kp: true, tro: true, epn: true }, 'interrupteur Open-Meteo confirmé : allumé dans le hub, module open-meteo ; tout est allumé');
    ok((await bandeau(p)).includes('Météo et ionosphère : activé') && (await bandeau(p)).includes('4 parties sur 4'), 'bandeau : « activé », « 4 parties sur 4 »');
    eq(await V(p).locator('[data-mt-source]').innerText(), 'Source : adresse réglée à la main', 'adresse du faux serveur : « adresse réglée à la main »');
    await V(p).locator('[data-mt-etat]').waitFor();
    eq(await V(p).locator('[data-mt-etat]').getAttribute('data-mt-etat'), 'en_attente', 'Open-Meteo allumé, aucun relevé : état « en attente »');
    eq(fs_.etat.meteo.length, 0, 'allumer Open-Meteo ne lance aucun appel à la source');
    await attribution.absente(V(p), 'Open-Meteo allumé, aucune valeur encore');

    // ---------- essai : un appel, compté, vers le centre de la case d'un lieu public ----------
    const source = V(p).locator('[data-mt="open-meteo"]');
    await V(p).locator('#mt-om-lieu').selectOption('Madrid');
    await source.getByRole('button', { name: 'Essayer', exact: true }).click();
    await V(p).locator('[data-mt-essai]').waitFor();
    eq(await V(p).locator('[data-mt-essai]').getAttribute('data-mt-essai'), 'ok', 'essai (Madrid) : réponse reçue du faux serveur');
    eq(fs_.etat.meteo.length, 1, 'essai : un seul appel à la source');
    ok(Math.abs(fs_.etat.meteo[0].lat - 40.4168) <= 0.051 && Math.abs(fs_.etat.meteo[0].lon + 3.7038) <= 0.051 && Math.round(fs_.etat.meteo[0].lat * 100) % 5 === 0,
      'essai : la position envoyée est le centre d\'une case (' + fs_.etat.meteo[0].lat + ' ; ' + fs_.etat.meteo[0].lon + '), pas un point exact');
    const v = (await V(p).locator('[data-mt-valeurs]').innerText()).replace(/\s+/g, ' ');
    ok(v.includes('pression 941,6 hPa') && v.includes('température 12,3 °C') && v.includes('humidité 58 %'), 'essai : valeurs du faux serveur montrées (« ' + v + ' »)');
    await attribution.presente(source, 'essai réussi', null);
    await V(p).locator('[data-mt-appels]').filter({ hasText: /^1 \/ / }).waitFor();
    ok(true, 'essai : l\'appel est compté (' + (await V(p).locator('[data-mt-appels]').innerText()) + ')');
    eq((await api(p, 'GET', R.etat)).j.stored_observations, 0, 'essai : rien n\'est gardé par le hub');

    // ---------- lecteur : il voit l'état, il ne change rien ----------
    const mdpLecteur = 'Lecteur-' + Date.now() + '-essai';
    ok((await api(p, 'POST', '/api/v1/users', { username: 'lecteur-meteo', role: 'viewer', password: mdpLecteur })).s < 300, 'compte « lecteur-meteo » créé (API)');
    const ctx2 = await contexte(390);
    const p2 = await page(ctx2);
    await connecter(p2, 'lecteur-meteo', mdpLecteur);
    const avant = ecritures().length;
    await aller(p2);
    eq(await V(p2).locator('[role=switch]').count(), 0, 'lecteur : aucun interrupteur actionnable');
    eq(await V(p2).locator('.interrupteur[role=img]').evaluateAll((es) => es.map((e) => e.getAttribute('data-on'))), ['true', 'true', 'true', 'true', 'true', 'true'], 'lecteur : l\'interrupteur d\'ensemble et les cinq de détail sont des images, allumées');
    ok((await bandeau(p2)).includes('4 parties sur 4') && (await texte(p2)).includes('Seul un administrateur peut changer ces réglages.'), 'lecteur : il voit le bandeau, et qui peut changer');
    eq(await V(p2).locator('.save').count(), 0, 'lecteur : pas de barre « Enregistrer »');
    eq(await p2.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), true, 'lecteur, 390 px : la page ne déborde pas en largeur');
    eq(ecritures().length, avant, 'lecteur : aucune écriture depuis la page');
    await ctx2.close();

    // ---------- éteindre : le hub est relu, la page rouverte montre le même état ----------
    await basculer(p, 'source', 'false', 'Éteindre');
    eq((await lus(p)).source, false, 'éteindre Open-Meteo, confirmé : éteint dans le hub');
    ok((await bandeau(p)).includes('3 parties sur 4'), 'bandeau : « 3 parties sur 4 »');
    await basculer(p, 'sinex-tro', 'false');
    await basculer(p, 'epn', 'false', 'Éteindre');
    await basculer(p, 'roti', 'false', 'Éteindre');
    eq(await lus(p), { source: false, modules: ['open-meteo'], roti: false, kp: true, tro: false, epn: false }, 'tout éteint depuis la page : éteint dans le hub (le réglage du Kp est gardé, il suit l\'ionosphère)');
    // Rallumer la mesure de l'ionosphère avec un Kp resté réglé : la page demande, et « Sans l'indice Kp »
    // allume la mesure seule dans le hub.
    const autresAvant = fs_.etat.autres.length;
    await basculer(p, 'roti', 'true', 'Sans l’indice Kp');
    eq(await lus(p), { source: false, modules: ['open-meteo'], roti: true, kp: false, tro: false, epn: false }, 'rallumer le ROTI « sans l\'indice Kp » : mesure allumée, Kp éteint dans le hub');
    await aller(p);
    eq(fs_.etat.autres.length, autresAvant, 'rallumer le ROTI « sans l\'indice Kp » : le hub ne retélécharge pas l\'indice');
    await basculer(p, 'roti', 'false', 'Éteindre');
    await aller(p);
    eq(await V(p).locator('#mt-etat').innerText(), 'Météo et ionosphère : coupé', 'page rouverte : le bandeau dit « coupé »');
    eq(await inter(p, 'kp').getAttribute('data-on'), 'false', 'page rouverte : l\'indice Kp est montré coupé');
    eq(await V(p).locator('#mt-om-url').inputValue(), OM, 'page rouverte : l\'adresse est gardée, prête pour rallumer d\'un geste');

    // ---------- interrupteur d'ensemble : deux gestes allument tout ce qui est prêt, deux gestes éteignent tout ----------
    const maitre = V(p).locator('[data-mt-maitre]');
    async function ensemble(bouton, etat) {
      await maitre.click();
      const d = V(p).locator('.dlg');
      await d.waitFor();
      const dit = (await d.innerText()).replace(/\s+/g, ' ');
      await d.getByRole('button', { name: bouton, exact: true }).click();
      await d.waitFor({ state: 'detached' });
      await V(p).locator('[data-mt="bandeau"][data-etat="' + etat + '"]').waitFor();
      return dit;
    }
    demandes.length = 0;
    const dit = await ensemble('Allumer', 'active');
    ok(dit.includes('L’adresse déjà réglée est gardée telle quelle'), 'interrupteur d\'ensemble : la fenêtre dit que l\'adresse déjà réglée est gardée');
    eq(ecritures(), ['PUT ' + R.src, 'PUT ' + R.iono, 'PUT ' + R.tro, 'PUT ' + R.epn], 'interrupteur d\'ensemble : quatre réglages envoyés au hub, dans l\'ordre, aucun accord');
    eq(await lus(p), { source: true, modules: ['open-meteo'], roti: true, kp: true, tro: true, epn: true }, 'interrupteur d\'ensemble : tout ce qui est prêt est allumé dans le hub');
    eq((await api(p, 'GET', R.src)).j.modules.filter((m) => m.id === 'open-meteo')[0].settings.url, OM, 'interrupteur d\'ensemble : l\'adresse gardée par le hub n\'a pas changé');
    ok((await bandeau(p)).includes('4 parties sur 4'), 'interrupteur d\'ensemble : « 4 parties sur 4 »');
    eq((await api(p, 'GET', R.etat)).j.modules.filter((m) => m.id === 'open-meteo')[0].calls_today, 1, 'éteindre puis rallumer : le compteur d\'appels du jour est gardé (1, celui de l\'essai)');
    demandes.length = 0;
    await ensemble('Éteindre', 'coupe');
    eq(ecritures(), ['PUT ' + R.src, 'PUT ' + R.iono, 'PUT ' + R.tro, 'PUT ' + R.epn], 'interrupteur d\'ensemble : quatre extinctions envoyées, dans l\'ordre');
    eq(await lus(p), { source: false, modules: ['open-meteo'], roti: false, kp: true, tro: false, epn: false }, 'interrupteur d\'ensemble : tout est éteint dans le hub');
    // Adresse que la page pose quand aucune n'est réglée : le vrai hub l'accepte avec son budget. Envoyée ici
    // source ÉTEINTE, sans base ni accord : le hub ne peut pas l'appeler.
    const js = await p.evaluate(async () => (await (await fetch('/vigie/meteo.js')).text()));
    const morceaux = /var ADRESSE_EN_LIGNE = "([^"]+)" \+\s*"([^"]+)";/.exec(js);
    ok(!!morceaux, 'adresse posée par l\'interrupteur d\'ensemble : lue dans le script servi par le hub');
    const pose = await api(p, 'PUT', R.src, { enabled: false, max_age_s: 16200, modules: { 'open-meteo': { url: morceaux[1] + morceaux[2], rate_per_min: 10, daily_quota: 8000 } } });
    eq([pose.s, pose.j && pose.j.enabled], [200, false], 'adresse, débit, quota et âge posés par l\'interrupteur d\'ensemble : acceptés par le vrai hub (source éteinte)');
    eq((await api(p, 'PUT', R.src, { enabled: false, modules: { 'open-meteo': { url: OM } } })).s, 200, 'adresse du faux serveur remise');

    eq(fs_.etat.meteo.length, 1, 'fin : un seul appel à la source en tout (celui de l\'essai)');
    eq(await agence(), { enabled: false, agency: 'AUD' }, 'fin : éteindre et rallumer l\'export n\'a pas changé le code d\'agence');
    eq(sorties, [], 'aucune demande n\'est sortie de 127.0.0.1');
    await ctx.close();
  } finally {
    await nav.close();
    await fs_.fermer();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`audit-vigie-meteo : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
