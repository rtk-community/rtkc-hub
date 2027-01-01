// SPDX-License-Identifier: AGPL-3.0-or-later
// Pages publiques Vigie du hub C (/etat, /couverture, /recepteurs, /bilan, /aide, /vie-privee ; maquettes
// docs/maquettes/publiques/), dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute autre
// adresse est refusée). Socle commun à toutes les pages :
//   - éteintes par défaut : chaque page répond 404 avec la page Vigie « fonction éteinte » (le
//     GeoJSON : 404 sans corps), jamais l'ancienne interface ; le menu d'une page allumée ne montre
//     pas les autres ;
//   - back-office (/vigie/pages-publiques.html) : un interrupteur par page (role=switch), au clavier et à la
//     souris, et le nom de l'exploitant du badge des coûts de /bilan, relus par l'API et notés au
//     journal de modération ;
//   - verrou : une page publique lue en boucle pendant que la base est bloquée ne bloque pas l'API ;
//   - réglage de l'administrateur (GET/PUT /api/v1/public-pages/settings) : refusé sans compte, clé
//     inconnue refusée sans rien changer, chaque changement noté au journal de modération et relu ;
//   - page allumée : HTML écrit par le hub, aucun script, feuille /vigie/publiques.css et polices du
//     hub, politique de sécurité des pages Vigie (bloquante), aucune violation ni erreur, en-têtes
//     (cache public, Content-Language) ;
//   - français et anglais (lien de langue, ?lang=, Accept-Language), ordinateur (1440 px) et
//     téléphone (360 px, sans défilement de côté), thème clair et sombre selon l'appareil ;
//   - RGPD : ni l'adresse du visiteur, ni le nom d'un compte, ni le mot « RTK Community » dans la page ;
//   - éteinte de nouveau : 404.
// Page Couverture : stations avec l'accord de leur propriétaire seulement, positions arrondies selon
// le réglage, GeoJSON, accord retiré puis redonné (compte propriétaire « proprio-public »).
// Usage : node scripts/test-hub-vigie-publiques.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//   --proprio MOT_DE_PASSE_DU_PROPRIETAIRE
'use strict';
// playwright s'il est installé, sinon playwright-core (navigateur donné par CSP_CHROME).
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.proprio || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-publiques.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --proprio MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) {
  n++;
  assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »');
  console.log('ok    ' + quoi);
}
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
}

const CHEMINS = ['/etat', '/couverture', '/couverture.geojson', '/recepteurs', '/bilan'];
const CLES = { '/etat': 'pages_publiques.etat', '/couverture': 'pages_publiques.couverture', '/recepteurs': 'pages_publiques.recepteurs', '/bilan': 'pages_publiques.bilan' };

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME } : {});
  const violations = [];
  async function contexte(o = {}) {
    const ctx = await nav.newContext(Object.assign({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' }, o));
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  async function ouvrir(ctx, url) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    const r = await p.goto(url, { waitUntil: 'networkidle' });
    return { p, r };
  }
  async function api(p, methode, chemin, corps) {
    return p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
  }
  try {
    // ---- éteintes par défaut
    const brut = await contexte();
    // Page « fonction éteinte » : 404, page Vigie sans script, politique de sécurité, aucun lien vers
    // une page éteinte ni vers l'ancienne interface (/, /#…, /help, ancienne page de vie privée).
    const ETEINTES = ['/etat', '/couverture', '/recepteurs', '/bilan', '/aide', '/vie-privee'];
    async function eteinte(c, allumees, quoi) {
      const r = await brut.request.get(HUB + c, { failOnStatusCode: false });
      const t = await r.text();
      const csp = r.headers()['content-security-policy'] || '';
      ok(r.status() === 404 && r.headers()['content-type'] === 'text/html; charset=utf-8' && t.includes(c.includes('lang=en') ? 'This page is off on this hub.' : 'Cette page est éteinte sur ce hub.') &&
        t.includes('<link rel="stylesheet" href="/vigie/publiques.css">') && !/<script/i.test(t) && csp.includes("default-src 'none'") &&
        (r.headers()['cache-control'] || '').includes('no-store'), `${quoi} : 404, page « fonction éteinte » (Vigie, sans script, politique de sécurité, pas en cache)`);
      // Seule exception : cette même page éteinte (choix de la langue, et son nom dans le menu, marqué
      // aria-current) ; aucune autre page éteinte.
      const ici = c.split('?')[0];
      const liens = [...t.matchAll(/href="([^"]*)"/g)].map((x) => x[1]).filter((x) => !x.startsWith('/vigie/'));
      const soi = liens.filter((x) => x.split(/[?#]/)[0] === ici);
      ok(soi.length === 2 && soi.every((x) => /^\/[a-z-]+\?lang=(fr|en)$/.test(x)) && t.includes(`aria-current="page"`) &&
        new RegExp(`<a class="lang" href="${ici}\\?lang=(fr|en)"`).test(t), `${quoi} : seuls liens vers elle-même : le choix de la langue et son nom dans le menu`);
      const mauvais = liens.filter((x) => x === '/' || x.startsWith('/#') || x.startsWith('/help') || x.startsWith('/privacy') ||
        ETEINTES.some((e) => e !== ici && !allumees.includes(e) && (x === e || x.startsWith(e + '?') || x.startsWith(e + '#'))));
      eq(mauvais, [], `${quoi} : aucun lien vers une autre page éteinte ni vers l’ancienne interface`);
      ok(!/Millip[eè]de/i.test(t) && !t.includes('127.0.0.1') && !/\badmin\b/.test(t), `${quoi} : jamais « RTK Community », ni adresse ni compte`);
      return t;
    }
    for (const c of ETEINTES) await eteinte(c, [], `${c} éteinte par défaut`);
    {
      const r = await brut.request.get(HUB + '/couverture.geojson', { failOnStatusCode: false });
      eq([r.status(), (await r.body()).length], [404, 0], '/couverture.geojson éteinte par défaut : 404 sans corps');
    }
    eq((await eteinte('/etat?lang=en', [], '/etat?lang=en éteinte')).includes('<html lang="en">'), true, 'page éteinte : en anglais aussi');
    // ---- réglage : sans compte, puis administrateur
    const { p: anon } = await ouvrir(brut, HUB + '/vigie/connexion.html');
    eq((await api(anon, 'GET', '/api/v1/public-pages/settings')).s, 401, 'réglages : refusés sans compte (lecture)');
    eq((await api(anon, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.etat': true })).s, 401, 'réglages : refusés sans compte (écriture)');
    const adm = await contexte();
    const { p } = await ouvrir(adm, HUB + '/vigie/connexion.html');
    eq((await api(p, 'POST', '/api/v1/auth/login', { username: 'admin', password: a.mdp })).s, 200, 'connexion de l’administrateur');
    let g = await api(p, 'GET', '/api/v1/public-pages/settings');
    const val = (j, k) => (j.settings.find((x) => x.key === k) || {}).value;
    eq(g.s, 200, 'réglages lus par l’administrateur');
    for (const k of Object.values(CLES)) eq([val(g.j, k), g.j.settings.find((x) => x.key === k).default], [0, 0], `${k} : éteinte, défaut éteint`);
    ok(g.j.settings.every((x) => x.title_fr && x.title_en && x.reason_fr && x.reason_en), 'chaque réglage a son titre et sa raison, en français et en anglais');
    let r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.etat': true, 'pages_publiques.inconnue': true });
    eq(r.s, 400, 'clé inconnue : demande refusée en entier');
    eq(val((await api(p, 'GET', '/api/v1/public-pages/settings')).j, 'pages_publiques.etat'), 0, 'clé inconnue : rien n’a changé');
    eq((await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.arrondi_m': 10 })).s, 400, 'valeur hors bornes refusée');
    r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.etat': true });
    eq([r.s, val(r.j, 'pages_publiques.etat')], [200, 1], '/etat allumée par l’administrateur');
    let jr = await api(p, 'GET', '/api/v1/moderation/journal');
    const notes = (j) => (Array.isArray(j) ? j : []).filter((e) => e.action === 'public_pages_setting');
    ok(notes(jr.j).some((e) => e.target === 'pages_publiques.etat' && e.actor === 'admin' && e.details && e.details.from === 'off' && e.details.to === 'on'),
      'allumage noté au journal de modération (clé, avant, après)');

    // ---- page allumée : en-têtes, contenu, langues
    let h = await brut.request.get(HUB + '/etat', { failOnStatusCode: false });
    const corps = await h.text();
    eq(h.status(), 200, '/etat allumée : 200');
    eq(h.headers()['content-type'], 'text/html; charset=utf-8', '/etat : type HTML');
    ok(/public, max-age=\d+/.test(h.headers()['cache-control'] || ''), '/etat : cache public');
    eq(h.headers()['content-language'], 'fr', '/etat : français par défaut');
    const csp = h.headers()['content-security-policy'] || '';
    ok(csp.includes("default-src 'none'") && csp.includes("script-src 'self'") && csp.includes("font-src 'self'") && csp.includes("frame-ancestors 'none'"),
      '/etat : politique des pages Vigie, bloquante');
    ok(!/<script/i.test(corps) && !/\son[a-z]+=/i.test(corps) && !/<style/i.test(corps), '/etat : aucun script, aucun gestionnaire, aucun bloc de style');
    ok(corps.includes('<link rel="stylesheet" href="/vigie/publiques.css">'), '/etat : feuille /vigie/publiques.css du hub');
    ok(!/Millip[eè]de/i.test(corps), '/etat : jamais « RTK Community » (D2)');
    ok(!corps.includes('127.0.0.1') && !/\badmin\b/.test(corps), '/etat : ni adresse du visiteur ni nom de compte (RGPD)');
    ok(corps.includes('aria-current="page">État</a>') && !corps.includes('href="/couverture?') && !corps.includes('href="/bilan?'),
      '/etat : menu sans les pages éteintes');
    h = await brut.request.get(HUB + '/etat?lang=en');
    ok((await h.text()).includes('<html lang="en">') && h.headers()['content-language'] === 'en', '/etat?lang=en : anglais');
    h = await brut.request.get(HUB + '/etat', { headers: { 'accept-language': 'en-GB,en;q=0.9,fr;q=0.5' } });
    ok((await h.text()).includes('<html lang="en">'), '/etat : Accept-Language anglais suivi');
    for (const c of ['/couverture', '/recepteurs', '/bilan']) {
      const t = await eteinte(c, ['/etat'], `${c} : toujours éteinte`);
      ok(t.includes('href="/etat?lang=fr"') && !t.includes('Vie privée'), `${c} éteinte : mène à /etat, seule page allumée ; pas de lien Vie privée (éteinte)`);
    }

    // ---- page État : chaque chiffre et chaque état relus sur l'API du hub (données semées par
    // tools/essai_vigie_ui.py : bases, rover de contrôle, sonde VBS, envois de courriel)
    {
      const ctx = await contexte();
      const { p: q } = await ouvrir(ctx, HUB + '/etat');
      const lu = await q.evaluate(() => {
        const t = (e) => (e ? e.textContent.trim() : null);
        const kp = [...document.querySelectorAll('.kp > div')].map((d) => [...d.children].map((x) => t(x)));
        return {
          lignes: [...document.querySelectorAll('main table tbody tr')].map((tr) => [...tr.cells].map((c) => t(c))),
          kp, pastille: t(document.querySelector('main > section.p:first-child span')), titre: t(document.querySelector('main h1.h1')),
          phrase: t(document.querySelector('main > section.p:first-child p')), meta: t(document.querySelector('main > section.p:nth-of-type(2) h2 + span')),
        };
      });
      const maintenant = Date.now();
      const bases = (await api(p, 'GET', '/api/v1/bases?origin=local&limit=2000')).j.items
        .filter((b) => ['validation', 'active', 'degraded'].includes(b.state));
      const enLigne = bases.filter((b) => b.last_seen_at && maintenant - Date.parse(b.last_seen_at) < 120000).length;
      const longtemps = bases.filter((b) => b.last_seen_at && maintenant - Date.parse(b.last_seen_at) > 86400000).length;
      ok(bases.length === 4 && enLigne === 1 && longtemps === 1, 'quatre bases semées (une en ligne, une hors ligne depuis deux jours)');
      eq(lu.kp, [['En ligne', `${enLigne}sur ${bases.length}`, ''], ['Hors ligne', `${bases.length - enLigne}`, `dont ${longtemps} depuis plus d’un jour`]],
        'stations comptées comme GET /api/v1/bases (en ligne : reçue depuis moins de 2 min)');
      ok(lu.phrase.startsWith(`${enLigne} station sur ${bases.length} est en ligne.`), 'phrase du bandeau : mêmes nombres');
      // Services, dans l'ordre : caster (rovers de contrôle), inscription, VBS (offerte), Rover, courriels (SMTP_URL posé).
      const sp = (await api(p, 'GET', '/api/v1/service-probes')).j.probes.filter((x) => x.enabled);
      const frais = sp.filter((x) => x.last_at && maintenant - Date.parse(x.last_at) < 3000 * x.interval_s);
      const enDiff = frais.filter((x) => x.state === 'degraded' || x.state === 'down').length;
      ok(sp.length === 1 && frais.length === 1 && enDiff === 1, 'rover de contrôle semé : dégradé, mesure récente');
      eq(lu.lignes[0].slice(0, 2), ['Corrections RTK (caster)', 'dégradé'], 'caster : état du rover de contrôle (GET /api/v1/service-probes)');
      ok(new RegExp(`^${enDiff} rover de contrôle sur ${frais.length} en difficulté depuis \\d\\d:\\d\\d$`).test(lu.lignes[0][2]),
        `caster : remarque « ${lu.lignes[0][2]} »`);
      // L'heure elle-même : celle du changement d'état (state_since), en UTC comme le hub de l'essai
      // (TZ=UTC, tools/essai_vigie_ui.py, HORLOGE ; l'état est semé dans la journée du lancement).
      const depuis = new Date(Date.parse(sp[0].state_since)).toISOString().slice(11, 16);
      eq(lu.lignes[0][2].slice(-5), depuis, `caster : « depuis ${depuis} », heure du changement d’état (GET /api/v1/service-probes)`);
      eq(lu.lignes[1], ['Inscription des bases', 'en service', ''], 'inscription des bases : servie par ce hub');
      const vp = (await api(p, 'GET', '/api/v1/vbs/probes')).j;
      const sondes = (Array.isArray(vp) ? vp : vp.probes || []).filter((x) => x.enabled);
      ok(sondes.length === 1 && sondes[0].served_kind === 'synthesised', 'sonde VBS semée : station virtuelle servie');
      eq(lu.lignes[2], ['Station virtuelle (VBS)', 'en service', ''], 'VBS : état de la sonde (GET /api/v1/vbs/probes)');
      eq(lu.lignes[3], ['Application Rover', 'en service', ''], 'application Rover : servie par ce hub');
      const env = (await api(p, 'GET', '/api/v1/alert-deliveries')).j.filter((x) => x.channel === 'email' && maintenant - Date.parse(x.at) < 86400000);
      const rates = env.filter((x) => !x.ok).length;
      ok(env.length >= 3 && rates >= 1 && rates < env.length, `envois de courriel semés (${env.length}, dont ${rates} en échec)`);
      eq(lu.lignes[4], ['Courriels du réseau', 'dégradé', `${rates} envoi${rates > 1 ? 's' : ''} sur ${env.length} en échec en 24 h`],
        'courriels : envois des 24 dernières heures (GET /api/v1/alert-deliveries)');
      eq([lu.meta, lu.lignes.length], ['5', 5], 'tableau des services : 5 lignes, nombre en tête');
      eq(lu.pastille, '2 services dégradés', 'bandeau : pire état connu (deux services dégradés)');
      eq(lu.titre, 'Le réseau diffuse ses corrections.', 'bandeau : titre selon le service des corrections');
      ok(lu.phrase.endsWith('Corrections RTK (caster) : dégradé. Courriels du réseau : dégradé.'), 'bandeau : services en difficulté nommés');
      const corps = await q.content();
      ok(!/PUB[ABCD]|controle-public|sonde-publique|Essai public|proprio-public/.test(corps), 'aucune base, aucune sonde nommée (stations seulement comptées)');
      const nom = (await api(p, 'GET', '/api/v1/branding/name')).j.name;
      eq(await q.evaluate(() => [document.querySelector('.nm').textContent, document.querySelector('header svg[role=img]').getAttribute('aria-label')]),
        [nom, nom], `nom du hub en tête (GET /api/v1/branding/name : « ${nom} »)`);
      const hm = (d) => `${String(d.getHours()).padStart(2, '0')}:${String(d.getMinutes()).padStart(2, '0')}`;
      const releve = await q.evaluate(() => document.querySelector('main > section.p:first-child span[style*="Mono"]').textContent);
      ok([hm(new Date(maintenant)), hm(new Date(maintenant - 60000))].includes(releve.replace('relevé à ', '')), `heure du relevé : « ${releve} »`);
      // Anglais : unités et textes anglais, mêmes nombres.
      await q.goto(HUB + '/etat?lang=en');
      const en = await q.evaluate(() => [...document.querySelectorAll('main table tbody tr')].map((tr) => tr.cells[2].textContent.trim()));
      ok(/^1 of 1 control rovers in trouble since \d\d:\d\d$/.test(en[0]) && en[4] === `${rates} of ${env.length} sendings failed in 24 h`,
        'anglais : remarques traduites, mêmes nombres');
      await ctx.close();
    }

    // ---- dans Chromium : ordinateur et téléphone, clair et sombre, français et anglais
    for (const [nom, o] of [['ordinateur', { viewport: { width: 1440, height: 900 } }], ['téléphone', { viewport: { width: 360, height: 800 }, isMobile: true, hasTouch: true }]]) {
      for (const schema of ['light', 'dark']) {
        const ctx = await contexte({ ...o, colorScheme: schema });
        const { p: q, r: rr } = await ouvrir(ctx, HUB + '/etat');
        eq(rr.status(), 200, `${nom}, ${schema} : page chargée`);
        const m = await q.evaluate(async () => {
          await document.fonts.ready;
          const app = document.querySelector('.app');
          const cs = getComputedStyle(app);
          return {
            fond: cs.backgroundColor, scripts: document.scripts.length,
            police: getComputedStyle(document.querySelector('.nm')).fontFamily,
            bricolage: document.fonts.check('600 17px "Bricolage Grotesque"'), plex: document.fonts.check('15px "IBM Plex Sans"'),
            defile: document.documentElement.scrollWidth > document.documentElement.clientWidth,
            lang: document.documentElement.lang,
          };
        });
        eq(m.fond, schema === 'light' ? 'rgb(238, 241, 245)' : 'rgb(11, 15, 20)', `${nom}, ${schema} : thème de l’appareil (fond de la maquette)`);
        eq(m.scripts, 0, `${nom}, ${schema} : aucun script dans la page`);
        ok(/Bricolage Grotesque/.test(m.police) && m.bricolage && m.plex, `${nom}, ${schema} : polices servies par le hub`);
        eq(m.defile, false, `${nom}, ${schema} : aucun défilement de côté`);
        eq(m.lang, 'fr', `${nom}, ${schema} : français`);
        // Changement de langue par le lien de la maquette.
        await q.locator('a.lang').click();
        await q.waitForLoadState('networkidle');
        eq([await q.evaluate(() => document.documentElement.lang), new URL(q.url()).search], ['en', '?lang=en'], `${nom}, ${schema} : lien « English »`);
        ok(await q.locator('.pnav a[aria-current="page"]').textContent() === 'Status', `${nom}, ${schema} : menu en anglais`);
        // Clavier : le lien d'évitement mène au contenu.
        await q.keyboard.press('Tab');
        ok(await q.evaluate(() => document.activeElement && document.activeElement.classList.contains('skip')), `${nom}, ${schema} : lien d’évitement atteint au clavier`);
        await ctx.close();
      }
    }

    // ---- page Couverture : stations avec l'accord de leur propriétaire, positions arrondies
    {
      eq((await brut.request.get(HUB + '/couverture.geojson', { failOnStatusCode: false })).status(), 404, '/couverture.geojson éteinte avec la page');
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.couverture': true });
      eq([r.s, val(r.j, 'pages_publiques.couverture'), val(r.j, 'pages_publiques.arrondi_m')], [200, 1, 1000], '/couverture allumée (arrondi de 1 000 m)');
      const bases = (await api(p, 'GET', '/api/v1/bases?origin=local&limit=2000')).j.items
        .filter((b) => ['validation', 'active', 'degraded'].includes(b.state));
      const accords = new Set((await api(p, 'GET', '/api/v1/public-status/consent')).j.bases.filter((b) => b.enabled).map((b) => b.mountpoint));
      const montrees = bases.filter((b) => accords.has(b.mountpoint)).sort((x, y) => (x.mountpoint < y.mountpoint ? -1 : 1));
      eq([bases.length, montrees.map((b) => b.mountpoint)], [4, ['PUBA', 'PUBB', 'PUBD']], 'accords donnés par le propriétaire (GET /api/v1/public-status/consent)');
      const lire = async (q, lang) => {
        await q.goto(HUB + '/couverture?lang=' + lang);
        return q.evaluate(() => ({
          lignes: [...document.querySelectorAll('main table tbody tr')].map((tr) => [...tr.cells].map((c) => c.textContent.trim())),
          meta: document.querySelector('main section.c5 h2 + span').textContent,
          intro: document.querySelector('main .ph p').textContent,
          points: document.querySelectorAll('main svg[role=img] circle').length + document.querySelectorAll('main svg[role=img] rect').length,
          noms: [...document.querySelectorAll('main svg[role=img] text')].map((x) => x.textContent),
          geojson: document.querySelector('main .ph a.lang').getAttribute('href'),
        }));
      };
      const ctx = await contexte();
      const q = await ctx.newPage();
      let lu = await lire(q, 'fr');
      const maintenant = Date.now();
      const plan = q.locator('[data-couverture]');
      eq(await plan.count(),1,'plan : rayon réglable sans script');
      eq(await plan.locator('input:checked').getAttribute('id'),'distance-0','plan : cercles éteints au départ');
      eq(await plan.locator('ellipse').count(),1,'plan : cercle seulement pour la base active avec accord et position');
      const cercle = plan.locator('ellipse');
      ok(!await cercle.isVisible(),'plan : pas de cercle avant le choix');
      let diametre = 0;
      for (const km of [10,20,30,50]) {
        await plan.locator('label[for="distance-'+km+'"]').click();
        const d = await cercle.evaluate(el=>el.getBoundingClientRect().width);
        ok(d > 0 && (!diametre || Math.abs(d/diametre-km/10)<0.02),'plan : diamètre proportionnel pour '+km+' km');
        if (km===10) diametre=d;
      }
      eq(await plan.locator('input:checked').count(),1,'plan : un seul rayon à la fois');
      await plan.locator('label[for="distance-0"]').click();
      ok(!await cercle.isVisible(),'plan : retour sans cercle');

      const enLigne = (b) => (b.last_seen_at && maintenant - Date.parse(b.last_seen_at) < 120000 ? 'en ligne' : 'hors ligne');
      eq(lu.lignes.map((l) => [l[0], l[l.length - 1]]), montrees.map((b) => [b.mountpoint, enLigne(b)]), 'tableau : les stations avec accord, leur état (GET /api/v1/bases)');
      eq(lu.meta, `${bases.length} dans le réseau, dont ${montrees.length} affichées ici`, 'en-tête du tableau : stations comptées et montrées');
      for (const b of montrees.filter((x) => x.lat !== null)) {
        const l = lu.lignes.find((x) => x[0] === b.mountpoint);
        ok(Math.abs(Number(l[1]) - b.lat) < 0.01 && Math.abs(Number(l[2]) - b.lon) < 0.015 && /^-?\d+\.\d\d$/.test(l[1]) && /^-?\d+\.\d\d$/.test(l[2]),
          `${b.mountpoint} : position arrondie à deux décimales (${l[1]}, ${l[2]} pour ${b.lat}, ${b.lon})`);
      }
      eq(lu.lignes.find((x) => x[0] === 'PUBD').slice(1, 2), ['position non connue'], 'PUBD : sans position, dite « position non connue »');
      eq([lu.points, lu.noms.sort()], [2, ['PUBA', 'PUBB']], 'plan : un point par station montrée qui a une position');
      ok(lu.intro.includes('(environ 1 000 m)'), 'en-tête : précision de l’arrondi (réglage pages_publiques.arrondi_m)');
      let corps = await q.content();
      ok(!corps.includes('PUBC') && !corps.includes('46.67') && !/47\.2184|48\.1173|1\.5536|1\.6778/.test(corps) && !corps.includes('proprio-public'),
        'RGPD : ni la station sans accord, ni une position exacte, ni le propriétaire');
      const gj = await (await brut.request.get(HUB + lu.geojson)).json();
      eq(gj.features.map((f) => [f.properties.name, f.properties.online]).sort(), [['PUBA', true], ['PUBB', false]], 'GeoJSON : les stations montrées qui ont une position');
      ok(gj.features.every((f) => { const l = lu.lignes.find((x) => x[0] === f.properties.name); return Math.abs(f.geometry.coordinates[1] - Number(l[1])) < 0.006; }),
        'GeoJSON : mêmes positions arrondies que le tableau');
      // Réutiliser les deux pages déjà ouvertes pour rester dans le quota de visites par minute.
      const verifierPlan = async (lang) => {
        for (const width of [390,1440]) {
          await q.setViewportSize({width,height:width===390?844:960});
          await q.emulateMedia({colorScheme:width===390?'dark':'light'});
          await plan.locator('label[for="distance-30"]').click();
          await q.evaluate(()=>document.fonts.ready);
          ok(await plan.evaluate(el=>el.scrollWidth<=el.clientWidth+1 && el.getBoundingClientRect().right<=innerWidth),
            'plan : sans débordement à '+width+' px');
          ok((await plan.innerText()).includes(lang==='fr'?'Aucune précision garantie':'No accuracy guarantee'),
            'plan : portée indicative en '+lang);
          ok(await plan.locator('label').evaluateAll(l=>l.length===5&&l.every(x=>x.getBoundingClientRect().height>=44)),
            'plan : cibles tactiles de 44 px');
          ok(await q.locator('main .tbl').evaluate(el=>el.scrollWidth<=el.clientWidth+1),
            'plan : tableau lisible en entier à '+width+' px');
          if (process.env.CAPTURES_COUVERTURE) {
            await q.screenshot({path:require('node:path').join(process.env.CAPTURES_COUVERTURE,lang+'-'+width+'.png'),fullPage:true});
          }
        }
      };
      await verifierPlan('fr');
      lu = await lire(q, 'en');
      await verifierPlan('en');
      ok(lu.meta === `${bases.length} in the network, ${montrees.length} shown here` && lu.intro.includes('(about 1,000 m)') && lu.lignes[1][3] === 'offline',
        'anglais : textes et séparateur des milliers anglais');
      // Arrondi de 5 km : une décimale, effet immédiat.
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.arrondi_m': 5000 });
      lu = await lire(q, 'fr');
      ok(r.s === 200 && lu.intro.includes('(environ 5 000 m)') && /^-?\d+\.\d$/.test(lu.lignes[0][1]), `arrondi de 5 km : une décimale (${lu.lignes[0][1]})`);
      await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.arrondi_m': 1000 });
      // Accord retiré par l'administrateur : la station disparaît tout de suite (page et GeoJSON).
      r = await api(p, 'PUT', '/api/v1/public-status/consent', { mountpoint: 'PUBA', enabled: false });
      lu = await lire(q, 'fr');
      const gj2 = await (await brut.request.get(HUB + '/couverture.geojson')).json();
      eq(await plan.locator('ellipse').count(),0,'plan : plus de cercle après retrait de l’accord');
      ok(!(await q.content()).includes('PUBA'),'plan : aucune donnée de la base retirée dans la page');
      ok(r.s === 200 && !lu.lignes.some((l) => l[0] === 'PUBA') && !gj2.features.some((f) => f.properties.name === 'PUBA') && lu.meta === '4 dans le réseau, dont 2 affichées ici',
        'accord retiré : la station disparaît aussitôt de la page et du GeoJSON');
      // Le propriétaire le redonne.
      const pr = await contexte();
      const { p: pp } = await ouvrir(pr, HUB + '/vigie/connexion.html');
      eq((await api(pp, 'POST', '/api/v1/auth/login', { username: 'proprio-public', password: a.proprio })).s, 200, 'connexion du propriétaire');
      eq((await api(pp, 'PUT', '/api/v1/public-status/consent', { mountpoint: 'PUBA', enabled: true })).s, 200, 'accord redonné par le propriétaire');
      lu = await lire(q, 'fr');
      ok(lu.lignes.some((l) => l[0] === 'PUBA'), 'accord redonné : la station revient');
      eq(await plan.locator('ellipse').count(),1,'plan : retour avec accord');
      await pr.close();
      // Téléphone : rien ne déborde.
      await ctx.close();
      const tel = await contexte({ viewport: { width: 360, height: 800 }, isMobile: true, hasTouch: true });
      const { p: qt } = await ouvrir(tel, HUB + '/couverture');
      eq(await qt.evaluate(() => document.documentElement.scrollWidth > document.documentElement.clientWidth), false, 'téléphone : /couverture sans défilement de côté');
      await tel.close();
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.couverture': false });
      eq([(await brut.request.get(HUB + '/couverture', { failOnStatusCode: false })).status(), (await brut.request.get(HUB + '/couverture.geojson', { failOnStatusCode: false })).status()],
        [404, 404], '/couverture éteinte : page et GeoJSON en 404');
    }

    // ---- page Récepteurs compatibles : liste tenue par l'administrateur, historique sans nom
    {
      const MOIS = { fr: ['janv.', 'févr.', 'mars', 'avr.', 'mai', 'juin', 'juil.', 'août', 'sept.', 'oct.', 'nov.', 'déc.'],
        en: ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'] };
      const jour = (at, lang) => { const d = new Date(at * 1000); return `${d.getDate()} ${MOIS[lang][d.getMonth()]} ${d.getFullYear()}`; };
      const COMPAT = { fr: { compatible: 'compatible', partial: 'compatible en partie', none: 'non compatible' },
        en: { compatible: 'compatible', partial: 'partly compatible', none: 'not compatible' } };
      eq((await api(anon, 'GET', '/api/v1/public-pages/receivers')).s, 401, 'liste des récepteurs : refusée sans compte (lecture)');
      eq((await api(anon, 'PUT', '/api/v1/public-pages/receivers', { receivers: [] })).s, 401, 'liste des récepteurs : refusée sans compte (écriture)');
      const pr = await contexte();
      const { p: pp } = await ouvrir(pr, HUB + '/vigie/connexion.html');
      eq((await api(pp, 'POST', '/api/v1/auth/login', { username: 'proprio-public', password: a.proprio })).s, 200, 'connexion du propriétaire de station');
      eq([(await api(pp, 'GET', '/api/v1/public-pages/receivers')).s, (await api(pp, 'PUT', '/api/v1/public-pages/receivers', { receivers: [] })).s], [403, 403],
        'liste des récepteurs : refusée à un propriétaire de station (personnel seulement, écriture par l’administrateur)');
      await pr.close();
      let l = await api(p, 'GET', '/api/v1/public-pages/receivers');
      eq([l.s, l.j], [200, { receivers: [], history: [] }], 'liste des récepteurs vide au départ');
      eq((await brut.request.get(HUB + '/recepteurs', { failOnStatusCode: false })).status(), 404, '/recepteurs éteinte par défaut');
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.recepteurs': true });
      eq([r.s, val(r.j, 'pages_publiques.recepteurs')], [200, 1], '/recepteurs allumée par l’administrateur');
      const lire = async (q, lang) => {
        await q.goto(HUB + '/recepteurs?lang=' + lang);
        return q.evaluate(() => ({
          lignes: [...document.querySelectorAll('main section.c8 tbody tr')].map((tr) => [...tr.cells].map((c) => c.textContent.trim())),
          meta: (document.querySelector('main section.c8 h2 + span') || {}).textContent,
          histo: [...document.querySelectorAll('main section.c4 tbody tr')].map((tr) => [...tr.cells].map((c) => c.textContent.trim())),
          histoVide: (document.querySelector('main section.c4 > p') || {}).textContent,
          vide: (document.querySelector('main section.c12 p') || {}).textContent,
          tables: document.querySelectorAll('main table').length,
        }));
      };
      const ctx = await contexte();
      const q = await ctx.newPage();
      let lu = await lire(q, 'fr');
      eq([lu.vide, lu.tables, lu.lignes.length], ['La liste n’est pas encore renseignée.', 0, 0], 'liste vide : l’état vide seul, sans tableau');
      // Refus : rien ne change.
      for (const [corps, quoi] of [[{ receivers: [{ brand: 'A', model: 'B', compat: 'peut-être' }] }, 'compatibilité inconnue'],
        [{ receivers: [{ brand: 'A', model: 'B', compat: 'none' }, { brand: 'a', model: 'b', compat: 'none' }] }, 'même récepteur deux fois'],
        [{ receivers: [{ brand: 'A', model: 'B', compat: 'none', added_by: 'admin' }] }, 'champ inconnu'],
        [{ receivers: [{ brand: 'A'.repeat(81), model: 'B', compat: 'none' }] }, 'marque trop longue'],
        [{ list: [] }, 'forme inconnue']]) {
        r = await api(p, 'PUT', '/api/v1/public-pages/receivers', corps);
        ok(r.s === 400 && r.j && r.j.code === 'bad_request' && typeof r.j.error === 'string' && r.j.error.length > 0, `refusé (400, erreur JSON standard) : ${quoi}`);
      }
      eq((await api(p, 'GET', '/api/v1/public-pages/receivers')).j, { receivers: [], history: [] }, 'refus : rien n’a changé');
      const liste1 = [
        { brand: 'Septentrio', model: 'mosaic-X5', compat: 'compatible' },
        { brand: 'u-blox', model: 'ZED-F9P', compat: 'partial', note_fr: 'Galileo E6 non suivi', note_en: 'Galileo E6 not tracked' },
        { brand: 'u-blox', model: 'NEO-M8P', compat: 'none', note_fr: 'une seule fréquence', note_en: 'single frequency' },
      ];
      r = await api(p, 'PUT', '/api/v1/public-pages/receivers', { receivers: liste1 });
      eq([r.s, r.j.receivers, r.j.history.map((x) => x.text_fr)], [200, liste1, ['Première publication de la liste.']], 'liste publiée : gardée telle quelle, première ligne d’historique');
      lu = await lire(q, 'fr');
      eq(lu.lignes, liste1.map((x) => [x.brand, x.model, COMPAT.fr[x.compat], x.note_fr || '']), 'page : la liste de l’API, dans son ordre');
      eq([lu.meta, lu.vide, lu.histo], ['3', undefined, [[jour(r.j.history[0].at, 'fr'), 'Première publication de la liste.']]], 'page : nombre, historique daté, pas d’état vide');
      // Changements : ajout, changement de compatibilité, retrait.
      const liste2 = [
        { brand: 'Septentrio', model: 'mosaic-X5', compat: 'compatible' },
        { brand: 'u-blox', model: 'ZED-F9P', compat: 'compatible', note_fr: 'Galileo E6 non suivi', note_en: 'Galileo E6 not tracked' },
        { brand: 'Unicore', model: 'UM980', compat: 'compatible' },
      ];
      r = await api(p, 'PUT', '/api/v1/public-pages/receivers', { receivers: liste2 });
      eq([r.s, r.j.history.map((x) => x.text_fr)], [200, ['u-blox ZED-F9P : passe de « compatible en partie » à « compatible ».', 'Unicore UM980 ajouté.',
        'u-blox NEO-M8P retiré.', 'Première publication de la liste.']], 'changements notés, le plus récent en premier');
      ok(r.j.history.every((x) => Object.keys(x).sort().join() === 'at,text_en,text_fr'), 'historique : la date et le texte seulement, aucun nom de personne');
      lu = await lire(q, 'fr');
      eq(lu.histo.map((x) => x[1]), r.j.history.map((x) => x.text_fr), 'page : l’historique de l’API (effet immédiat, cache vidé)');
      let corps = await q.content();
      ok(!/\badmin\b/.test(corps.replace(/<footer[\s\S]*<\/footer>/, '')) && !corps.includes('proprio-public') && !/Millip[eè]de/i.test(corps), 'page : ni compte, ni nom de personne, jamais « RTK Community »');
      lu = await lire(q, 'en');
      eq(lu.lignes.map((x) => [x[2], x[3]]), liste2.map((x) => [COMPAT.en[x.compat], x.note_en || '']), 'anglais : compatibilité et remarques en anglais');
      eq(lu.histo.map((x) => x.join(' | ')), r.j.history.map((x) => `${jour(x.at, 'en')} | ${x.text_en}`), 'anglais : historique daté en anglais');
      jr = await api(p, 'GET', '/api/v1/moderation/journal');
      const nr = (Array.isArray(jr.j) ? jr.j : []).filter((e) => e.action === 'public_pages_receivers');
      ok(nr.length === 2 && nr.some((e) => e.actor === 'admin' && e.details && e.details.added === 1 && e.details.removed === 1 && e.details.changed === 1 && e.details.count === 3),
        'chaque changement noté au journal de modération (compte, nombres)');
      // Téléphone : rien ne déborde, le tableau défile dans son cadre.
      await ctx.close();
      const tel = await contexte({ viewport: { width: 360, height: 800 }, isMobile: true, hasTouch: true });
      for (const lang of ['fr', 'en']) {
        const { p: qt } = await ouvrir(tel, HUB + '/recepteurs?lang=' + lang);
        eq(await qt.evaluate(() => document.documentElement.scrollWidth > document.documentElement.clientWidth), false, `téléphone (${lang}) : /recepteurs sans défilement de côté`);
      }
      await tel.close();
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.recepteurs': false });
      eq([r.s, (await brut.request.get(HUB + '/recepteurs', { failOnStatusCode: false })).status()], [200, 404], '/recepteurs éteinte : 404 tout de suite');
      eq((await api(p, 'GET', '/api/v1/public-pages/receivers')).j.receivers, liste2, 'page éteinte : la liste reste gardée');
    }

    // ---- page Bilan : bilan relevé dans la base, relu et publié par l'administrateur
    {
      const annee = new Date().getUTCFullYear();
      eq((await api(anon, 'GET', '/api/v1/public-pages/reports')).s, 401, 'bilans : refusés sans compte (lecture)');
      eq((await api(anon, 'POST', `/api/v1/public-pages/reports/${annee}/draft`, {})).s, 401, 'bilans : relevé refusé sans compte');
      const pr = await contexte();
      const { p: pp } = await ouvrir(pr, HUB + '/vigie/connexion.html');
      eq((await api(pp, 'POST', '/api/v1/auth/login', { username: 'proprio-public', password: a.proprio })).s, 200, 'connexion du propriétaire de station (bilan)');
      eq([(await api(pp, 'GET', '/api/v1/public-pages/reports')).s, (await api(pp, 'POST', `/api/v1/public-pages/reports/${annee}/draft`, {})).s,
        (await api(pp, 'PUT', `/api/v1/public-pages/reports/${annee}`, { annee })).s, (await api(pp, 'DELETE', `/api/v1/public-pages/reports/${annee}`)).s],
      [403, 403, 403, 403], 'bilans : refusés à un propriétaire de station');
      await pr.close();
      eq((await api(p, 'GET', '/api/v1/public-pages/reports')).j, { reports: [] }, 'aucun bilan publié au départ');
      eq((await brut.request.get(HUB + '/bilan', { failOnStatusCode: false })).status(), 404, '/bilan éteinte par défaut');
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.bilan': true });
      eq([r.s, val(r.j, 'pages_publiques.bilan')], [200, 1], '/bilan allumée par l’administrateur');
      const lire = async (q, url) => {
        await q.goto(HUB + url);
        return q.evaluate(() => ({
          titre: document.querySelector('main h1').textContent,
          kpi: [...document.querySelectorAll('main .kp > div')].map((d) => [...d.querySelectorAll('span')].filter((x) => !x.querySelector('span')).map((x) => x.textContent.trim())),
          note: (document.querySelector('main section.c12 > p') || {}).textContent,
          libres: [...document.querySelectorAll('main section.c6')].map((x) => [x.querySelector('h2').textContent, x.querySelector('p').textContent]),
          annees: [...document.querySelectorAll('main nav[aria-label] a')].map((x) => [x.textContent, x.getAttribute('aria-current')]),
          vide: (document.querySelector('main section.c12 h2 + p, main section.c12 > p') || {}).textContent,
        }));
      };
      const ctx = await contexte();
      const q = await ctx.newPage();
      let lu = await lire(q, '/bilan');
      eq([lu.titre, lu.kpi.length, lu.vide], ['Bilan annuel', 0, 'Aucun bilan n’est publié pour le moment.'], 'aucun bilan publié : la page le dit, seule');
      // Relevé : la base, en lecture seule ; rien n'est publié.
      r = await api(p, 'POST', `/api/v1/public-pages/reports/${annee}/draft`, {});
      const rel = r.j && r.j.report;
      const bases = (await api(p, 'GET', '/api/v1/bases?origin=local&limit=2000')).j.items.filter((b) => ['active', 'degraded'].includes(b.state));
      ok(r.s === 200 && rel.annee === annee && rel.stations === bases.length && Number.isInteger(rel.comptes) && rel.comptes >= 2,
        `relevé : année, stations en service (${rel && rel.stations} pour ${bases.length} dans GET /api/v1/bases), comptes (${rel && rel.comptes})`);
      // Semé par tools/essai_vigie_ui.py : 1 234 567 890 octets servis, 3 cycles « ok » sur 4 du rover de contrôle.
      ok(rel.mesure_fin > rel.mesure_debut && rel.volume_octets === 1234567890 && rel.disponibilite_pct === 75,
        `relevé : volume (${rel.volume_octets} o) et disponibilité (${rel.disponibilite_pct} %) cumulés depuis la base, avec leur période`);
      eq((await api(p, 'GET', '/api/v1/public-pages/reports')).j, { reports: [] }, 'le relevé seul ne publie rien');
      eq((await brut.request.get(HUB + '/bilan?annee=' + annee, { failOnStatusCode: false })).status(), 404, 'année sans bilan publié : 404');
      // Refus : rien ne change.
      for (const [corps, an, quoi] of [[Object.assign({}, rel, { disponibilite_pct: 101 }), annee, 'disponibilité au-delà de 100 %'],
        [Object.assign({}, rel, { annee: annee - 1 }), annee, 'année du bilan différente de l’adresse'],
        [Object.assign({}, rel, { inconnu: 1 }), annee, 'clé inconnue'],
        [rel, 1999, 'année hors bornes']]) {
        r = await api(p, 'PUT', `/api/v1/public-pages/reports/${an}`, corps);
        ok(r.s === 400 && r.j && r.j.code === 'bad_request', `bilan refusé (400) : ${quoi}`);
      }
      eq((await api(p, 'GET', '/api/v1/public-pages/reports')).j, { reports: [] }, 'refus : rien n’a été publié');
      // Publication du bilan relu : l'administrateur efface les comptes et écrit les coûts.
      const relu = Object.assign({}, rel, { comptes: null, couts: { fr: 'Serveur : 412 €\nNom de domaine : 15 €', en: 'Server: €412\nDomain name: €15' } });
      r = await api(p, 'PUT', `/api/v1/public-pages/reports/${annee}`, relu);
      eq([r.s, r.j.report.couts, r.j.report.comptes], [200, relu.couts, null], 'bilan relu publié tel quel');
      const ancien = { annee: annee - 1, stations: 1234, comptes: 1204, couts: null, soutiens: { fr: 'Commune de Saint-Essai', en: null } };
      eq((await api(p, 'PUT', `/api/v1/public-pages/reports/${annee - 1}`, ancien)).s, 200, `bilan ${annee - 1} publié (écrit à la main)`);
      lu = await lire(q, '/bilan?lang=fr');
      const jour = (t) => { const d = new Date(t * 1000); return `${d.getDate()} ${['janv.', 'févr.', 'mars', 'avr.', 'mai', 'juin', 'juil.', 'août', 'sept.', 'oct.', 'nov.', 'déc.'][d.getMonth()]} ${d.getFullYear()}`; };
      eq(lu.titre, `Bilan de l’année ${annee}`, 'sans année demandée : le dernier bilan publié');
      eq(lu.kpi[0], ['Stations', String(rel.stations), '', `relevé du ${jour(rel.releve_le)}`], 'indicateur Stations : le chiffre relu, daté');
      eq(lu.kpi[1], ['Comptes', 'non renseigné', '', ''], 'indicateur Comptes effacé par l’administrateur : « non renseigné »');
      eq([lu.kpi[2].slice(1, 3), lu.kpi[3].slice(1, 3)], [['1,2', 'Go'], ['75,00', '%']], 'indicateurs Volume servi et Disponibilité : les chiffres relevés');
      ok(lu.note.startsWith('Volume et disponibilité mesurés du '), `période mesurée écrite (${lu.note})`);
      eq(lu.libres, [['Coûts', 'Serveur : 412 €Nom de domaine : 15 €'], ['Soutiens', 'non renseigné']], 'coûts (retours à la ligne gardés) et soutiens non renseignés');
      eq(lu.annees, [[String(annee - 1), null], [String(annee), 'page']], 'choix de l’année : les années publiées, la courante marquée');
      lu = await lire(q, `/bilan?annee=${annee - 1}&lang=en`);
      eq([lu.titre, lu.kpi[0][1], lu.kpi[1][1], lu.kpi[2][1], lu.libres[1][1]], [`Report for the year ${annee - 1}`, '1,234', '1,204', 'not given', 'Commune de Saint-Essai'],
        'anglais : autre année, séparateur des milliers anglais, « not given », texte français à défaut d’anglais');
      ok(lu.note.startsWith('Volume and availability not given'), 'anglais : période non mesurée dite');
      let corps = await q.content();
      ok(!corps.includes('proprio-public') && !/\badmin\b/.test(corps.replace(/<footer[\s\S]*<\/footer>/, '')) && !/Millip[eè]de/i.test(corps), 'bilan : ni compte, ni nom de personne, jamais « RTK Community »');
      jr = await api(p, 'GET', '/api/v1/moderation/journal');
      const nb = (Array.isArray(jr.j) ? jr.j : []).filter((e) => e.action === 'public_pages_report');
      ok(nb.length === 2 && nb.every((e) => e.actor === 'admin' && e.details && e.details.published === true), 'publications notées au journal de modération');

      // Exploitant : « écrit par l’administrateur » par défaut, puis le nom écrit dans le back-office
      // (/vigie/pages-publiques.html, panneau « Pages publiques »), relu par l'API, noté au journal, montré
      // sur /bilan tout de suite ; nom refusé : rien ne change ; vidé : retour au défaut.
      const badge = async (url) => {
        await q.goto(HUB + url);
        return q.evaluate(() => { const s = document.querySelector('main section.c6 > div:first-child > span:last-child'); return s ? s.textContent : null; });
      };
      eq([await badge('/bilan?lang=fr'), await badge('/bilan?lang=en')], ['écrit par l’administrateur', 'written by the administrator'], 'badge des coûts : l’administrateur par défaut');
      eq((await api(anon, 'GET', '/api/v1/public-pages/operator')).s, 401, 'exploitant : lecture refusée sans compte');
      eq((await api(anon, 'PUT', '/api/v1/public-pages/operator', { name: 'Intrus' })).s, 401, 'exploitant : écriture refusée sans compte');
      eq((await api(p, 'GET', '/api/v1/public-pages/operator')).j, { name: '', default_fr: 'l’administrateur', default_en: 'the administrator' }, 'exploitant : non réglé, défauts donnés');
      {
        const s = await adm.newPage();
        s.on('pageerror', (e) => violations.push('erreur de script (pages-publiques.html) : ' + e.message));
        await s.goto(HUB + '/vigie/pages-publiques.html', { waitUntil: 'networkidle' });
        const champ = s.locator('[data-lang]:not([hidden]) #pp-exploitant');
        await champ.waitFor();
        await champ.fill('  Association Essai Public  ');
        const rep = s.waitForResponse((x) => x.url().endsWith('/api/v1/public-pages/operator') && x.request().method() === 'PUT');
        await s.locator('[data-lang]:not([hidden]) main section').filter({ has: s.locator('#pp-exploitant') })
          .getByRole('button', { name: 'Enregistrer', exact: true }).click();
        eq((await rep).status(), 200, 'back-office : exploitant enregistré par le bouton « Enregistrer »');
        await s.locator('[data-lang]:not([hidden]) #pp-exploitant').waitFor();
        await s.waitForFunction(() => { const x = document.querySelector('[data-lang]:not([hidden]) #pp-exploitant'); return x && x.value === 'Association Essai Public'; });
        ok(true, 'back-office : le champ relu montre le nom nettoyé');
        await s.close();
      }
      eq((await api(p, 'GET', '/api/v1/public-pages/operator')).j.name, 'Association Essai Public', 'exploitant relu par l’API (blancs ôtés)');
      jr = await api(p, 'GET', '/api/v1/moderation/journal');
      ok((Array.isArray(jr.j) ? jr.j : []).some((e) => e.action === 'public_pages_operator' && e.actor === 'admin' && e.details && e.details.to === 'Association Essai Public'),
        'exploitant : changement noté au journal de modération');
      eq([await badge('/bilan?lang=fr'), await badge('/bilan?lang=en')], ['écrit par Association Essai Public', 'written by Association Essai Public'],
        'badge des coûts : le nom de l’exploitant, tout de suite, jamais traduit');
      r = await api(p, 'PUT', '/api/v1/public-pages/operator', { name: 'x'.repeat(61) });
      ok(r.s === 400 && r.j && r.j.code === 'bad_request', 'exploitant trop long : refusé (400)');
      eq((await api(p, 'PUT', '/api/v1/public-pages/operator', { name: 'A', autre: 1 })).s, 400, 'exploitant : clé inconnue refusée (400)');
      eq((await api(p, 'GET', '/api/v1/public-pages/operator')).j.name, 'Association Essai Public', 'refus : rien n’a changé');
      {
        const pr2 = await contexte();
        const { p: pp2 } = await ouvrir(pr2, HUB + '/vigie/connexion.html');
        eq((await api(pp2, 'POST', '/api/v1/auth/login', { username: 'proprio-public', password: a.proprio })).s, 200, 'connexion du propriétaire de station (exploitant)');
        eq((await api(pp2, 'PUT', '/api/v1/public-pages/operator', { name: 'Intrus' })).s, 403, 'exploitant : écriture refusée à un propriétaire de station');
        await pr2.close();
      }
      eq([(await api(p, 'PUT', '/api/v1/public-pages/operator', { name: '' })).s, await badge('/bilan?lang=fr')], [200, 'écrit par l’administrateur'], 'exploitant vidé : retour au défaut');
      corps = await q.content();
      ok(!/Millip[eè]de/i.test(corps), 'bilan : jamais « RTK Community » après les changements');
      // Téléphone : rien ne déborde.
      await ctx.close();
      const tel = await contexte({ viewport: { width: 360, height: 800 }, isMobile: true, hasTouch: true });
      for (const lang of ['fr', 'en']) {
        const { p: qt } = await ouvrir(tel, HUB + '/bilan?lang=' + lang);
        eq(await qt.evaluate(() => document.documentElement.scrollWidth > document.documentElement.clientWidth), false, `téléphone (${lang}) : /bilan sans défilement de côté`);
      }
      await tel.close();
      // Retrait : l'année disparaît du choix, son adresse répond 404.
      eq((await api(p, 'DELETE', `/api/v1/public-pages/reports/${annee - 1}`)).s, 200, `bilan ${annee - 1} retiré`);
      eq((await brut.request.get(HUB + `/bilan?annee=${annee - 1}`, { failOnStatusCode: false })).status(), 404, `/bilan?annee=${annee - 1} : 404 une fois retiré`);
      eq((await api(p, 'GET', '/api/v1/public-pages/reports')).j.reports.map((x) => x.year), [annee], 'il reste le bilan de l’année');
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.bilan': false });
      eq([r.s, (await brut.request.get(HUB + '/bilan', { failOnStatusCode: false })).status()], [200, 404], '/bilan éteinte : 404 tout de suite');
    }

    // ---- page Aide : manuel des utilisateurs, valeurs tirées de la configuration du hub
    // (HUB_PUBLIC_CASTER_HOST et _PORT posés par tools/essai_vigie_ui.py) et des mentions légales
    // (case « contact ») ; éteinte, /aide répond 404 avec la page « fonction éteinte ».
    {
      eq(val((await api(p, 'GET', '/api/v1/public-pages/settings')).j, 'pages_publiques.aide'), 0, 'pages_publiques.aide : éteinte par défaut');
      await eteinte('/aide', ['/etat'], '/aide éteinte');
      let h0, t0;
      eq((await api(anon, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.aide': true })).s, 401, '/aide : allumage refusé sans compte');
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.aide': true });
      eq([r.s, val(r.j, 'pages_publiques.aide')], [200, 1], '/aide allumée par l’administrateur');
      jr = await api(p, 'GET', '/api/v1/moderation/journal');
      ok(notes(jr.j).some((e) => e.target === 'pages_publiques.aide' && e.actor === 'admin' && e.details && e.details.to === 'on'), 'allumage de /aide noté au journal de modération');
      h0 = await brut.request.get(HUB + '/aide?chapitre=relier-un-rover', { failOnStatusCode: false });
      t0 = await h0.text();
      eq(h0.status(), 200, '/aide allumée : 200');
      ok(t0.includes('<link rel="stylesheet" href="/vigie/publiques.css">') && !/<script/i.test(t0) && !/Millip[eè]de/i.test(t0), '/aide : page Vigie, sans script, jamais « RTK Community »');
      const csp0 = h0.headers()['content-security-policy'] || '';
      ok(csp0.includes("default-src 'none'") && csp0.includes("frame-ancestors 'none'") && /public, max-age=\d+/.test(h0.headers()['cache-control'] || ''),
        '/aide : politique des pages Vigie et cache public');
      ok(!t0.includes('127.0.0.1') && !/\badmin\b/.test(t0) && !t0.includes('proprio-public'), '/aide : ni adresse du visiteur ni nom de compte');
      const lire = async (q, url) => {
        await q.goto(HUB + url);
        return q.evaluate(() => ({
          titre: document.querySelector('main h1').textContent,
          chapitres: [...document.querySelectorAll('main nav[aria-label] a')].map((x) => [x.textContent, x.getAttribute('aria-current')]),
          items: [...document.querySelectorAll('main article li')].map((x) => x.textContent),
          paras: [...document.querySelectorAll('main article > p')].map((x) => x.textContent),
          menu: [...document.querySelectorAll('nav.pnav a')].map((x) => x.textContent),
        }));
      };
      const ctx = await contexte();
      const { p: q } = await ouvrir(ctx, HUB + '/aide');
      let lu = await lire(q, '/aide?chapitre=relier-un-rover&lang=fr');
      eq(lu.titre, 'Relier un rover', 'chapitre « Relier un rover »');
      eq(lu.chapitres, [['Premiers pas', null], ['Relier un rover', 'page'], ['Installer une base', null], ['Questions fréquentes', null]], 'sommaire : le chapitre lu est marqué');
      eq(lu.items, ['Adresse du caster : caster.essai-public.test, port 2101.', 'Point de montage : NEAR pour la base la plus proche, ou le nom d’une base.',
        'Identifiant et mot de passe : ceux de votre compte.'], 'adresse et port du caster : ceux de la configuration du hub');
      ok(lu.menu.includes('Aide') && lu.menu.includes('État') && !lu.menu.includes('Bilan'), 'menu : les pages allumées seulement');
      eq(lu.paras, ['Regardez la page État : si un service est dégradé, il est nommé là-bas.'], '/etat allumée : l’aide y renvoie');
      // Sans contact dans les mentions légales : dit, jamais inventé ; puis le contact écrit par l'administrateur.
      lu = await lire(q, '/aide?chapitre=premiers-pas');
      ok(lu.items.some((x) => x.endsWith('demandez-le à l’opérateur (contact non renseigné par l’opérateur).')), 'contact absent : la page le dit');
      r = await api(p, 'PUT', '/api/v1/legal/fields', { contact: 'bureau@reseau-essai.test' });
      eq(r.s, 200, 'contact écrit dans les mentions légales par l’administrateur');
      lu = await lire(q, '/aide?chapitre=premiers-pas');
      ok(lu.items.some((x) => x.endsWith('demandez-le à l’opérateur (contact : bureau@reseau-essai.test).')), 'contact des mentions légales repris tout de suite');
      // Anglais : arrondi avec séparateur anglais ; la page Couverture éteinte n'est pas citée.
      lu = await lire(q, '/aide?chapitre=installer-une-base&lang=en');
      eq(lu.titre, 'Setting up a base', 'chapitre « Setting up a base » (anglais)');
      eq(lu.paras, ['This network does not publish the position of its bases.'], '/couverture éteinte : l’aide ne la cite pas');
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.couverture': true, 'pages_publiques.arrondi_m': 2500 });
      eq(r.s, 200, '/couverture allumée, arrondi 2 500 m');
      lu = await lire(q, '/aide?chapitre=installer-une-base&lang=en');
      eq(lu.paras, ['A base appears on the “Coverage” page only with its owner’s consent, at a rounded position (about 2,500 m).'], 'arrondi réglé, séparateur anglais');
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.couverture': false, 'pages_publiques.arrondi_m': 1000 });
      eq(r.s, 200, '/couverture éteinte de nouveau, arrondi 1 000 m');
      lu = await lire(q, '/aide?chapitre=inconnu');
      eq(lu.titre, 'Premiers pas', 'chapitre inconnu : le premier');
      await ctx.close();
      // Téléphone, deux langues : rien ne déborde.
      const tel = await contexte({ viewport: { width: 360, height: 800 }, isMobile: true, hasTouch: true });
      for (const lang of ['fr', 'en']) {
        const { p: qt } = await ouvrir(tel, HUB + '/aide?chapitre=relier-un-rover&lang=' + lang);
        eq(await qt.evaluate(() => document.documentElement.scrollWidth > document.documentElement.clientWidth), false, `téléphone (${lang}) : /aide sans défilement de côté`);
      }
      await tel.close();
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.aide': false });
      eq(r.s, 200, '/aide éteinte de nouveau par l’administrateur');
      await eteinte('/aide', ['/etat'], '/aide éteinte de nouveau, tout de suite');
    }

    // ---- page Vie privée : responsable du traitement et mentions légales écrits et publiés par
    // l'administrateur (textes légaux), durées de conservation en vigueur dans ce hub ; éteinte,
    // /vie-privee répond 404 avec la page « fonction éteinte ».
    {
      eq(val((await api(p, 'GET', '/api/v1/public-pages/settings')).j, 'pages_publiques.vie_privee'), 0, 'pages_publiques.vie_privee : éteinte par défaut');
      await eteinte('/vie-privee', ['/etat'], '/vie-privee éteinte');
      let h0, t0;
      eq((await api(anon, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.vie_privee': true })).s, 401, '/vie-privee : allumage refusé sans compte');
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.vie_privee': true });
      eq([r.s, val(r.j, 'pages_publiques.vie_privee')], [200, 1], '/vie-privee allumée par l’administrateur');
      jr = await api(p, 'GET', '/api/v1/moderation/journal');
      ok(notes(jr.j).some((e) => e.target === 'pages_publiques.vie_privee' && e.actor === 'admin' && e.details && e.details.to === 'on'), 'allumage de /vie-privee noté au journal de modération');
      h0 = await brut.request.get(HUB + '/vie-privee', { failOnStatusCode: false });
      t0 = await h0.text();
      ok(h0.status() === 200 && t0.includes('<link rel="stylesheet" href="/vigie/publiques.css">') && !/<script/i.test(t0) && !/Millip[eè]de/i.test(t0),
        '/vie-privee allumée : page Vigie, sans script, jamais « RTK Community »');
      const csp0 = h0.headers()['content-security-policy'] || '';
      ok(csp0.includes("default-src 'none'") && csp0.includes("frame-ancestors 'none'") && h0.headers()['content-language'] === 'fr', '/vie-privee : politique des pages Vigie, français');
      ok(!t0.includes('127.0.0.1') && !/\badmin\b/.test(t0) && !t0.includes('proprio-public'), '/vie-privee : ni adresse du visiteur ni nom de compte');
      const lire = async (q, url) => {
        await q.goto(HUB + url);
        return q.evaluate(() => ({
          titre: document.querySelector('main h1').textContent,
          responsable: (document.querySelector('main article.txt > p') || {}).textContent,
          lignes: [...document.querySelectorAll('main table tbody tr')].map((tr) => [...tr.children].map((x) => x.textContent)),
          droits: [...document.querySelectorAll('main article.txt:not(#mentions) > p')].slice(-1)[0].textContent,
          mentions: (document.getElementById('mentions') || {}).textContent,
          lienMentions: !!document.querySelector('footer a[href$="#mentions"]'),
        }));
      };
      const ctx = await contexte();
      const { p: q } = await ouvrir(ctx, HUB + '/vie-privee');
      // Cases des mentions légales : seul le contact est écrit (essai de la page Aide).
      let lu = await lire(q, '/vie-privee?lang=fr');
      eq(lu.titre, 'Vie privée des utilisateurs de rovers', '/vie-privee : titre de la maquette');
      eq(lu.responsable, 'Responsable du traitement : nom non disponible (pas encore écrit dans les mentions légales), bureau@reseau-essai.test.', 'organisation non écrite : dit, jamais inventée');
      eq(lu.mentions.trim(), 'Mentions légales' + 'Non disponibles : l’administrateur ne les a pas encore publiées.', 'mentions légales non publiées : dit');
      ok(lu.lienMentions, 'pied : lien « Mentions légales » vers l’ancre #mentions');
      const cons = (await api(p, 'GET', '/api/v1/conservation')).j;
      // Traces des rovers éteintes d'origine (réglage de Vigie, désactivé par défaut) : aucune trace dite.
      eq(lu.lignes, [['Trace des positions d’une session', 'aucune trace gardée : la position sert en direct, puis la session n’en garde qu’un arrondi à 0,1°'],
        ['Journal des connexions', `${cons.series_days} jours`],
        ['Compte et adresse de courriel', 'tant que le compte existe']], 'durées de conservation : celles du hub (traces éteintes par défaut, GET /api/v1/conservation)');
      // Toutes les cases, puis publication des mentions en français seulement.
      const CASES = { organisation: 'Association Essai Public', forme_juridique: 'association', siege: '1 rue de l’Essai, Nantes',
        identification: 'aucun', responsable: 'Camille Essai, présidente', contact: 'bureau@reseau-essai.test', hebergeur: 'Hébergeur Essai, Nantes',
        juridiction: 'tribunal judiciaire de Nantes', licence: 'ODbL 1.0', dpo: 'Délégué Essai, dpo@reseau-essai.test' };
      eq((await api(p, 'PUT', '/api/v1/legal/fields', CASES)).s, 200, 'cases des mentions légales écrites par l’administrateur');
      eq((await api(p, 'POST', '/api/v1/legal/mentions/publish?lang=fr')).s, 200, 'mentions légales publiées (français)');
      lu = await lire(q, '/vie-privee?lang=fr');
      eq(lu.responsable, 'Responsable du traitement : Association Essai Public, bureau@reseau-essai.test. Délégué à la protection des données : Délégué Essai, dpo@reseau-essai.test.',
        'responsable et délégué : ceux des mentions légales, tout de suite');
      ok(lu.mentions.includes('Mentions légales') && lu.mentions.includes('Association Essai Public') && lu.mentions.includes('Hébergeur Essai'), 'mentions légales publiées : montrées sous l’ancre #mentions');
      ok(lu.droits.endsWith('en écrivant à l’adresse ci-dessus.'), 'vos droits : l’adresse du contact');
      lu = await lire(q, '/vie-privee?lang=en');
      eq(lu.titre, 'Privacy of rover users', 'anglais : titre');
      eq(lu.mentions.trim(), 'Legal notice' + 'Not available: the administrator has not published them yet.', 'anglais : mentions non publiées en anglais, dit');
      eq((await api(p, 'POST', '/api/v1/legal/mentions/publish?lang=en')).s, 200, 'mentions légales publiées (anglais)');
      lu = await lire(q, '/vie-privee?lang=en');
      ok(lu.mentions.includes('Legal notice') && lu.mentions.includes('Association Essai Public'), 'anglais : mentions publiées montrées');
      // Durée gardée des statistiques changée : la page suit tout de suite.
      const avant = (await api(p, 'GET', '/api/v1/stats/retention')).j;
      eq((await api(p, 'PUT', '/api/v1/stats/retention', { days: 1000 })).s, 400, 'durée hors bornes refusée');
      eq((await api(p, 'PUT', '/api/v1/stats/retention', { days: 14 })).s, 200, 'durée gardée réglée à 14 jours');
      lu = await lire(q, '/vie-privee?lang=en');
      eq(lu.lignes[1], ['Connection log', `${Math.min(14, (await api(p, 'GET', '/api/v1/conservation')).j.days)} days`], 'journal des connexions : la nouvelle durée, tout de suite');
      const remise = avant.setting_days !== null ? avant.setting_days : Math.min(182, Math.max(7, avant.environment_days));
      eq((await api(p, 'PUT', '/api/v1/stats/retention', { days: remise })).s, 200, `durée gardée remise à ${remise} jours`);
      await ctx.close();
      const tel = await contexte({ viewport: { width: 360, height: 800 }, isMobile: true, hasTouch: true });
      for (const lang of ['fr', 'en']) {
        const { p: qt } = await ouvrir(tel, HUB + '/vie-privee?lang=' + lang);
        eq(await qt.evaluate(() => document.documentElement.scrollWidth > document.documentElement.clientWidth), false, `téléphone (${lang}) : /vie-privee sans défilement de côté`);
      }
      await tel.close();
      h0 = await brut.request.get(HUB + '/etat?lang=fr', { failOnStatusCode: false });
      t0 = await h0.text();
      ok(h0.status() === 200 && t0.includes('href="/vie-privee?lang=fr"') && t0.includes('#mentions'), 'Vie privée allumée : /etat y mène, mentions comprises');
      r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.vie_privee': false });
      eq(r.s, 200, '/vie-privee éteinte de nouveau par l’administrateur');
      await eteinte('/vie-privee', ['/etat'], '/vie-privee éteinte de nouveau, tout de suite');
      h0 = await brut.request.get(HUB + '/etat?lang=fr', { failOnStatusCode: false });
      t0 = await h0.text();
      ok(h0.status() === 200 && !t0.includes('#mentions') && !t0.includes('href="/vie-privee') && t0.includes('href="/vigie/connexion.html"'),
        'Vie privée éteinte : /etat n’y mène plus (pied : l’espace des opérateurs seul)');
    }

    // ---- interrupteurs du back-office (/vigie/pages-publiques.html, panneau « Pages publiques ») : un par
    // page, role=switch, au clavier (Espace) et à la souris ; même API journalisée que ci-dessus.
    {
      // Limite de visites par adresse (60 par minute par défaut) : l'essai lit beaucoup de pages depuis
      // 127.0.0.1 ; relevée le temps de ce bloc pour que la réponse dise l'interrupteur, pas la limite.
      eq((await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.visites_par_minute': 6000 })).s, 200, 'limite de visites relevée pour l’essai des interrupteurs');
      const s = await adm.newPage();
      s.on('pageerror', (e) => violations.push('erreur de script (pages-publiques.html) : ' + e.message));
      s.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
      await s.goto(HUB + '/vigie/pages-publiques.html', { waitUntil: 'networkidle' });
      const V = s.locator('[data-lang]:not([hidden])');
      await V.locator('#pp-pages').waitFor();
      const lus = await V.locator('#pp-pages [role="switch"]').evaluateAll((l) => l.map((x) => [x.getAttribute('data-cle'), x.getAttribute('aria-checked'), x.getAttribute('tabindex'), x.getAttribute('aria-label')]));
      // Le nom entendu est celui qui se lit sur la ligne, suivi de l'état.
      const noms = await V.locator('#pp-pages li b').allInnerTexts();
      ok(noms.length === lus.length && new Set(noms).size === noms.length && noms.every((n) => n.trim()), 'back-office : un nom visible et différent par page publique');
      g = await api(p, 'GET', '/api/v1/public-pages/settings');
      const attendus = g.j.settings.filter((x) => x.switch).map((x, i) => [x.key, x.value === 1 ? 'true' : 'false', '0', `${noms[i]} : ${x.value === 1 ? 'allumée' : 'éteinte'}`]);
      const points = await api(p, 'GET', '/api/v1/public-status/settings');
      eq(points.s, 200, 'état des points de montage');
      eq(typeof points.j.enabled, 'boolean', 'état connu des points de montage');
      attendus.push(['points', String(points.j.enabled), '0', 'Points de montage : ' + (points.j.enabled ? 'allumée' : 'éteinte')]);
      eq(lus, attendus, 'back-office : un interrupteur par page publique (role=switch, état relu, au clavier, nommé)');
      ok(lus.length >= 6 && ['etat', 'couverture', 'recepteurs', 'bilan', 'aide', 'vie_privee'].every((k) => lus.some((x) => x[0] === 'pages_publiques.' + k)) &&
        !lus.some((x) => x[0] === 'pages_publiques.arrondi_m'), `back-office : un interrupteur pour chacune des ${lus.length} pages, l’arrondi n’en est pas un`);
      const sw = () => V.locator('#pp-pages [role="switch"][data-cle="pages_publiques.recepteurs"]');
      eq(await sw().getAttribute('aria-checked'), 'false', 'interrupteur Récepteurs : éteint');
      let rep = s.waitForResponse((x) => x.url().endsWith('/api/v1/public-pages/settings') && x.request().method() === 'PUT');
      await sw().focus();
      await s.keyboard.press('Space');
      eq((await rep).status(), 200, 'interrupteur Récepteurs : Espace envoie le réglage');
      await s.waitForFunction(() => { const x = document.querySelector('[data-lang]:not([hidden]) #pp-pages [data-cle="pages_publiques.recepteurs"]'); return x && x.getAttribute('aria-checked') === 'true'; });
      ok(await s.evaluate(() => document.activeElement && document.activeElement.getAttribute('data-cle') === 'pages_publiques.recepteurs'), 'interrupteur Récepteurs : allumé, le clavier y reste');
      eq(val((await api(p, 'GET', '/api/v1/public-pages/settings')).j, 'pages_publiques.recepteurs'), 1, 'interrupteur : réglage relu par l’API (allumée)');
      jr = await api(p, 'GET', '/api/v1/moderation/journal');
      ok(notes(jr.j).some((e) => e.target === 'pages_publiques.recepteurs' && e.actor === 'admin' && e.details && e.details.from === 'off' && e.details.to === 'on'),
        'interrupteur : allumage noté au journal de modération');
      eq((await brut.request.get(HUB + '/recepteurs', { failOnStatusCode: false })).status(), 200, 'interrupteur : /recepteurs servie tout de suite');
      rep = s.waitForResponse((x) => x.url().endsWith('/api/v1/public-pages/settings') && x.request().method() === 'PUT');
      await sw().click();
      eq((await rep).status(), 200, 'interrupteur Récepteurs : un clic envoie le réglage');
      await s.waitForFunction(() => { const x = document.querySelector('[data-lang]:not([hidden]) #pp-pages [data-cle="pages_publiques.recepteurs"]'); return x && x.getAttribute('aria-checked') === 'false'; });
      eq(val((await api(p, 'GET', '/api/v1/public-pages/settings')).j, 'pages_publiques.recepteurs'), 0, 'interrupteur : réglage relu par l’API (éteinte)');
      jr = await api(p, 'GET', '/api/v1/moderation/journal');
      ok(notes(jr.j).some((e) => e.target === 'pages_publiques.recepteurs' && e.details && e.details.from === 'on' && e.details.to === 'off'), 'interrupteur : extinction notée au journal de modération');
      await eteinte('/recepteurs', ['/etat'], 'interrupteur : /recepteurs éteinte tout de suite');
      await s.close();
      // Nom du hub changé : les pages publiques (gardées en cache 60 s) le montrent tout de suite, la
      // page allumée comme la page « fonction éteinte ».
      const nomHub = async (url) => {
        const t = await (await brut.request.get(HUB + url, { failOnStatusCode: false })).text();
        const m = t.match(/<div class="nm"[^>]*>([^<]*)<\/div>/);
        return m ? m[1] : null;
      };
      const nomAvant = (await api(p, 'GET', '/api/v1/branding/name')).j;
      const montre = await nomHub('/etat');
      ok(montre !== null && (await nomHub('/etat')) === montre, `/etat en cache, nom du hub « ${montre} »`);
      eq((await api(p, 'PUT', '/api/v1/branding/name', { name: 'Réseau Essai Cache' })).s, 200, 'nom du hub changé par l’administrateur');
      eq([await nomHub('/etat'), await nomHub('/bilan')], ['Réseau Essai Cache', 'Réseau Essai Cache'], 'nouveau nom du hub sur /etat (cache vidé) et sur une page éteinte, tout de suite');
      eq((await api(p, 'PUT', '/api/v1/branding/name', { name: nomAvant && nomAvant.name !== nomAvant.default ? nomAvant.name : '' })).s, 200, 'nom du hub remis');
      eq(await nomHub('/etat'), montre, 'ancien nom du hub de retour sur /etat, tout de suite');
      eq((await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.visites_par_minute': 60 })).s, 200, 'limite de visites remise à 60 par minute');
      // Un propriétaire de station voit les interrupteurs sans pouvoir s'en servir.
      const pr3 = await contexte();
      const { p: pp3 } = await ouvrir(pr3, HUB + '/vigie/connexion.html');
      eq((await api(pp3, 'POST', '/api/v1/auth/login', { username: 'proprio-public', password: a.proprio })).s, 200, 'connexion du propriétaire de station (interrupteurs)');
      await pp3.goto(HUB + '/vigie/pages-publiques.html', { waitUntil: 'networkidle' });
      eq(await pp3.locator('[data-lang]:not([hidden]) #pp-pages [role="switch"]').count(), 0, 'propriétaire de station : aucun interrupteur actif');
      await pr3.close();
    }

    // ---- éteinte de nouveau
    r = await api(p, 'PUT', '/api/v1/public-pages/settings', { 'pages_publiques.etat': false });
    eq([r.s, val(r.j, 'pages_publiques.etat')], [200, 0], '/etat éteinte par l’administrateur');
    eq((await brut.request.get(HUB + '/etat', { failOnStatusCode: false })).status(), 404, '/etat éteinte : 404 tout de suite');
    jr = await api(p, 'GET', '/api/v1/moderation/journal');
    ok(notes(jr.j).some((e) => e.target === 'pages_publiques.etat' && e.details && e.details.from === 'on' && e.details.to === 'off'), 'extinction notée au journal de modération');
    eq(violations, [], 'aucune violation de la politique de sécurité ni erreur de script');
    console.log(`pages publiques (socle) : ${n} vérifications, OK`);
  } finally {
    await nav.close();
  }
})().catch((e) => { console.error('ÉCHEC ' + e.message); process.exit(1); });
