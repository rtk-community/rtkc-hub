// SPDX-License-Identifier: AGPL-3.0-or-later
// Audit des pages Vigie « Rovers » (rovers.html, rovers-carte.html, rovers-moderation.html,
// appareils.html), dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/audit_vigie_rovers.py (faux caster local, 127.0.0.1 seulement). Chaque
// élément affiché est comparé à la réponse de l'API du hub ; chaque élément cliquable est essayé et
// son effet relu par l'API. Tableau des résultats : c/rtkc-hub/vigie/audit/rovers.md (les noms
// des essais ci-dessous, entre crochets, y sont cités).
// Politique de sécurité en mode bloquant : aucune violation permise, aucune erreur de script.
// Usage : node scripts/audit-vigie-rovers.cjs --hub http://127.0.0.1:PORT --mdp MDP_ADMIN --mdp-comptes MDP
//         --jetons FICHIER.json --phase caster|panne
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const fs = require('fs');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a['mdp-comptes'] || !a.jetons || !/^(caster|panne)$/.test(a.phase || '') || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/audit-vigie-rovers.cjs --hub http://127.0.0.1:PORT --mdp MDP --mdp-comptes MDP --jetons F --phase caster|panne');
    process.exit(2);
  }
  return a;
}

let n = 0;
// AUDIT_CONTRE=1 (contre-épreuve sur une version antérieure des pages) : un échec est écrit et
// l'audit continue, pour lister tout ce qui échoue.
const CONTRE = !!process.env.AUDIT_CONTRE;
let echecs = 0;
function garde(f, quoi) {
  try { f(); } catch (e) { if (!CONTRE) throw e; echecs++; console.log('ÉCHEC [' + quoi + ']'); return; }
  console.log('ok    [' + quoi + ']');
}
function eq(obtenu, attendu, quoi) {
  n++;
  garde(() => assert.deepStrictEqual(obtenu, attendu, quoi + ' : obtenu « ' + JSON.stringify(obtenu) + ' », attendu « ' + JSON.stringify(attendu) + ' »'), quoi);
}
function ok(cond, quoi, detail) {
  n++;
  garde(() => assert(cond, quoi + (detail ? ' : ' + detail : '')), quoi);
}
// Nombres comme la page : espace entre les milliers, virgule (fr) ou point (en).
function nb(v, dec, lg) {
  const t = Math.abs(v).toFixed(dec || 0).split('.');
  return (v < 0 && Number(t.join('.')) !== 0 ? '-' : '') + t[0].replace(/\B(?=(\d{3})+(?!\d))/g, ' ') + (t[1] ? (lg === 'en' ? '.' : ',') + t[1] : '');
}
function nb1(v, lg) { const r = Math.round(v * 10) / 10; return nb(r, r === Math.round(r) ? 0 : 1, lg); }
function solution(q) { return q === 4 ? 'fixé' : q === 5 ? 'flottant' : q === 2 ? 'DGNSS' : q === 1 ? 'autonome' : q === 0 ? 'sans position' : typeof q === 'number' ? 'qualité ' + q : 'sans GGA'; }
const propre = (s) => s.replace(/\s+/g, ' ').trim();

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const J = JSON.parse(fs.readFileSync(a.jetons, 'utf8'));
  const PANNE = a.phase === 'panne';
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function session(user, mdp, opts) {
    const o = opts || {};
    const ctx = await nav.newContext({ viewport: o.vp || { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', acceptDownloads: true });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    if (o.en) await ctx.addInitScript(() => { try { localStorage.setItem('rtkc.lang', 'en'); } catch (e) { /* rien */ } });
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    // Appel de l'API avec le témoin de la session, ou avec un jeton (appareil, application).
    const api = (methode, chemin, corps, jeton) => p.evaluate(async ({ methode, chemin, corps, jeton }) => {
      const h = { 'content-type': 'application/json', accept: 'application/json' };
      if (jeton) h.authorization = 'Bearer ' + jeton;
      const r = await fetch(chemin, { method: methode, credentials: jeton ? 'omit' : 'same-origin', headers: h, body: corps ? JSON.stringify(corps) : undefined });
      const t = await r.text();
      let j = null;
      try { j = JSON.parse(t); } catch (e) { j = null; }
      return { s: r.status, j, t };
    }, { methode, chemin, corps, jeton });
    eq((await api('POST', '/api/v1/auth/login', { username: user, password: mdp })).s, 200, `connexion de « ${user} »`);
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const main = () => vis().locator('main');
    const texte = async () => propre(await main().textContent());
    const aller = async (page) => {
      await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
      await main().locator('h1').waitFor();
      await p.waitForTimeout(250);
    };
    const attendre = (re) => p.waitForFunction((s) => new RegExp(s).test(document.querySelector('[data-lang]:not([hidden]) main').textContent.replace(/\s+/g, ' ')), re.source, { timeout: 15000 });
    const dlg = () => p.locator('.voile [role="dialog"]');
    const choisir = async (sel, re) => {
      const i = await vis().locator(sel + ' option').evaluateAll((l, s) => l.findIndex((x) => new RegExp(s).test(x.textContent)), re.source);
      assert(i > 0, 'option ' + re + ' dans ' + sel);
      await vis().locator(sel).selectOption({ index: i });
    };
    return { ctx, p, api, vis, main, texte, aller, attendre, dlg, choisir };
  }

  const ad = await session('admin', a.mdp);
  const { p, api, main, texte, aller, attendre, dlg, choisir } = ad;
  const tetes = async () => main().locator('.tbl thead th').allTextContents();
  // Ligne du tableau (ordinateur) contenant un texte : cellules.
  const ligne = async (txt) => (await main().locator('.tbl tbody tr', { hasText: txt }).first().locator('td').allTextContents()).map(propre);

  if (!PANNE) {
    // =========================================================== Connectés, réglage éteint
    await aller('rovers.html');
    let rov = (await api('GET', '/api/v1/rovers')).j;
    let t = await texte();
    eq(rov.length, 5, 'connectes-api : cinq sessions en cours rendues par l\'API');
    ok(t.includes(rov.length + ' rovers connectés'), 'connectes-bandeau-nombre', t.slice(0, 300));
    const fixes = rov.filter((s) => s.quality === 4).length;
    ok(t.includes('En RTK fixé' + fixes + ' · ' + nb(fixes / rov.length * 100, 1) + ' %'), 'connectes-bandeau-fixe');
    const tt = rov.map((s) => s.ttff_s).filter((x) => typeof x === 'number').sort((x, y) => x - y);
    const med = tt.length % 2 ? tt[tt.length >> 1] : (tt[tt.length / 2 - 1] + tt[tt.length / 2]) / 2;
    ok(t.includes('Temps médian pour fixer' + (med < 60 ? Math.round(med) + ' s' : Math.floor(med / 60) + ' min')), 'connectes-bandeau-ttff', 'médiane ' + med);
    ok(/Terre—Mer—Air—/.test(t), 'connectes-milieu-eteint : Terre, Mer, Air « — » (réglage coupé)');
    ok(/Désactivé : deviner le type des rovers/.test(t), 'connectes-nuage-eteint');
    const lien = await main().locator('a.va', { hasText: 'Activer dans Système › Données' }).first().getAttribute('href');
    ok(lien === 'systeme-donnees.html' || lien === '/#/serveur/conservation', 'connectes-lien-reglage : mène à la page du réglage', lien);
    // Chaque ligne du tableau = l'API (réglage coupé : type inconnu, altitude « — »).
    for (const s of rov) {
      const c = await ligne(s.user_agent);
      eq(c[0], s.user_agent, 'connectes-ligne ' + s.user_agent + ' : nom');
      eq(c[7], solution(s.quality), 'connectes-ligne ' + s.user_agent + ' : solution');
      eq(c[8], s.served || s.requested || '—', 'connectes-ligne ' + s.user_agent + ' : base servie');
      eq(c[9], typeof s.distance_km === 'number' ? nb(s.distance_km, 0) + ' km' : '—', 'connectes-ligne ' + s.user_agent + ' : distance');
      eq(c[5], typeof s.speed_ms === 'number' ? nb1(s.speed_ms * 3.6) : '—', 'connectes-ligne ' + s.user_agent + ' : vitesse (résumé du rover)');
    }
    eq((await ligne('rover-aud-sanspos'))[2], 'sans position', 'connectes-zone-sans-position');
    eq((await ligne('rover-aud-a'))[2], 'France · Bretagne', 'connectes-zone : pays et région tirés des fonds du hub');

    // =========================================================== réglage allumé
    eq((await api('PUT', '/api/v1/rovers/motion/settings', { enabled: true })).s, 200, 'reglage-mouvement allumé par l\'API');
    await aller('rovers.html');
    let mv = (await api('GET', '/api/v1/rovers/motion')).j;
    ok(mv.enabled && mv.rovers.length === 5, 'connectes-mouvement-api');
    const parId = {};
    mv.rovers.forEach((x) => { parId[x.session_id] = x; });
    t = await texte();
    const cnt = (m) => mv.rovers.filter((x) => x.medium === m).length;
    ok(t.includes('Terre' + cnt('terre') + 'Mer' + cnt('mer') + 'Air' + cnt('air')), 'connectes-bandeau-milieux', t.slice(0, 400));
    for (const s of rov) {
      const x = parId[s.session_id], c = await ligne(s.user_agent);
      ok(c[1].startsWith(x.kind_label === 'Inconnu' ? 'Inconnu' : x.kind_label), 'connectes-type ' + s.user_agent + ' (' + c[1] + ' / ' + x.kind_label + ')');
      eq(c[3], typeof x.alt_m === 'number' ? nb(x.alt_m, 0) : '—', 'connectes-altitude ' + s.user_agent);
      eq(c[5], typeof x.speed_kmh === 'number' ? nb1(x.speed_kmh) : (typeof s.speed_ms === 'number' ? nb1(s.speed_ms * 3.6) : '—'), 'connectes-vitesse ' + s.user_agent);
      eq(c[6], typeof x.heading_deg === 'number' ? Math.round(x.heading_deg) + '°' : '—', 'connectes-cap ' + s.user_agent);
    }
    // Nom de la mer (fond Natural Earth du hub), dans les deux langues.
    const mer = rov.find((s) => s.user_agent === 'rover-aud-mer'), xm = parId[mer.session_id];
    ok(xm.medium === 'mer' && xm.sea && xm.sea.name, 'mer-api : milieu « mer » et nom de la mer rendus par l\'API', JSON.stringify(xm.sea));
    const cap = (s) => s.charAt(0).toUpperCase() + s.slice(1);
    eq((await ligne('rover-aud-mer'))[2], 'Mer · ' + cap(xm.sea.name), 'mer-nom : « Mer · nom » de l\'API');
    // Type deviné seulement (aucun type déclaré par l'application du rover).
    const dr = rov.find((s) => s.user_agent === 'rover-aud-drone');
    ok(/deviné/.test((await ligne('rover-aud-drone'))[1]) && !('kind_declared' in parId[dr.session_id]), 'type-devine : type deviné, aucun champ de type déclaré (' + (await ligne('rover-aud-drone'))[1] + ')');
    const rv1 = J.device.token;
    eq((await api('GET', '/api/v1/rover/kind', null, rv1)).s, 404, 'type-declare-retire : plus de route /rover/kind');
    // Dernière venue de l'appareil (vérifiée plus bas, page Appareils) : une lecture avec son jeton. Le hub
    // n'écrit la dernière venue qu'une fois par minute (SQL_RV_DEVICE_AUTH) : elle peut dater d'au plus 60 s
    // avant cette lecture, si le jeton a servi juste avant.
    const declareA = Date.now();
    eq((await api('GET', '/api/v1/rover/events?after=0&wait_s=0', null, rv1)).s, 200, 'jeton-appareil : lecture des événements');
    // Pastilles Milieu et Type (nombres = API, filtre réel).
    const grp = (i) => main().locator('[role="group"]').nth(i);
    const pastille = async (i, txt) => propre(await grp(i).locator('a', { hasText: txt }).first().textContent());
    eq(await pastille(0, 'Mer'), 'Mer' + cnt('mer'), 'filtre-milieu-nombre (Mer)');
    await grp(0).locator('a', { hasText: 'Mer' }).first().click();
    await p.waitForTimeout(200);
    eq(await main().locator('.tbl tbody tr').count(), cnt('mer'), 'filtre-milieu : Mer seulement');
    await grp(0).locator('a', { hasText: 'Mer' }).first().click();
    await p.waitForTimeout(200);
    eq(await main().locator('.tbl tbody tr').count(), 5, 'filtre-milieu-second-clic : retour à tous');
    eq(await pastille(1, 'Drone'), 'Drone1', 'filtre-type-nombre (Drone)');
    await grp(1).locator('a', { hasText: 'Drone' }).first().click();
    await p.waitForTimeout(200);
    eq((await main().locator('.tbl tbody tr').allTextContents()).map((x) => /rover-aud-drone/.test(x)), [true], 'filtre-type : Drone seulement');
    await grp(1).locator('a', { hasText: 'Drone' }).first().click();
    await p.waitForTimeout(200);
    // Plages altitude et vitesse.
    await p.fill('#alta', '100');
    await p.locator('#alta').dispatchEvent('change');
    await p.waitForTimeout(200);
    const altHaut = mv.rovers.filter((x) => typeof x.alt_m === 'number' && x.alt_m >= 100).length;
    eq(await main().locator('.tbl tbody tr').count(), altHaut, 'filtre-altitude : 100 à 3000 m');
    await p.fill('#alta', '-50');
    await p.locator('#alta').dispatchEvent('change');
    await p.fill('#vita', '10');
    await p.locator('#vita').dispatchEvent('change');
    await p.waitForTimeout(200);
    const vitHaut = rov.filter((s) => { const x = parId[s.session_id]; const v = x && typeof x.speed_kmh === 'number' ? x.speed_kmh : typeof s.speed_ms === 'number' ? s.speed_ms * 3.6 : null; return v !== null && v >= 10; }).length;
    eq(await main().locator('.tbl tbody tr').count(), vitHaut, 'filtre-vitesse : 10 à 300 km/h');
    await p.fill('#vita', '0');
    await p.locator('#vita').dispatchEvent('change');
    await p.waitForTimeout(200);
    // Tri : vitesse, distance, durée (ordre = API).
    await p.selectOption('#tri', { index: 3 });
    await p.waitForTimeout(200);
    const noms = async () => (await main().locator('.tbl tbody tr td:first-child').allTextContents()).map(propre);
    const parDist = rov.filter((s) => typeof s.distance_km === 'number').sort((x, y) => x.distance_km - y.distance_km).map((s) => s.user_agent);
    eq((await noms()).slice(0, parDist.length), parDist, 'tri-distance : la plus proche d\'abord (API)');
    await p.selectOption('#tri', { index: 5 });
    await p.waitForTimeout(200);
    const parDuree = rov.slice().sort((x, y) => y.duration_s - x.duration_s).map((s) => s.user_agent);
    eq(await noms(), parDuree, 'tri-duree : la plus longue d\'abord (API)');
    await p.selectOption('#tri', { index: 0 });
    // Zone : fil d'Ariane et « Aller à une zone ».
    await choisir('#zone-sous', /Europe/);
    await p.waitForTimeout(200);
    await choisir('#zone-sous', /France/);
    await p.waitForTimeout(200);
    await choisir('#zone-sous', /Bretagne/);
    await p.waitForTimeout(200);
    eq(await noms(), ['rover-aud-a'], 'zone-region : Bretagne (Rennes)');
    await main().locator('nav[aria-label] a', { hasText: 'Monde' }).click();
    await p.waitForTimeout(200);
    eq(await main().locator('.tbl tbody tr').count(), 5, 'zone-monde : fil d\'Ariane, retour au monde');
    // Règles du type : celles de l'API.
    const rg = (await api('GET', '/api/v1/rovers/kinds/rules')).j;
    t = await texte();
    ok(rg.rules.every((r) => t.includes(r.label)), 'regles-type : chaque type des règles de l\'API');
    // Nuage vitesse × hauteur : hauteur au-dessus du sol.
    const agl = await api('PUT', '/api/v1/rovers/agl/settings', { enabled: true });
    await aller('rovers.html');
    t = await texte();
    eq(agl.s, 200, 'reglage-hauteur allumé par l\'API');
    const mva = (await api('GET', '/api/v1/rovers/motion')).j;
    const sansAgl = mva.rovers.filter((x) => x.agl_m === null && x.speed_kmh !== null && rov.find((s) => s.session_id === x.session_id).lat !== null);
    // Sans modèle de terrain sur ce hub d'essai : aucune hauteur ; la page le dit avec la raison de l'API.
    ok(mva.agl_enabled && sansAgl.length === 4 && sansAgl.every((x) => x.agl_reason), 'nuage-hauteur-api : hauteur inconnue et sa raison', JSON.stringify(sansAgl.map((x) => x.agl_reason)));
    ok(t.includes('Hauteur au-dessus du sol inconnue pour 4 rover(s)') && !/dès qu’un rover enverra sa position/.test(t), 'nuage-hauteur-inconnue : dit avec la raison', t.slice(t.indexOf('Vitesse et hauteur'), t.indexOf('Vitesse et hauteur') + 260));

    // ------------------------------------------------- fiche d'un rover
    const ra = rov.find((s) => s.user_agent === 'rover-aud-a');
    await choisir('#rv-fiche', /rover-aud-a/);
    await attendre(/Adresse IP/);
    const fiche = (await api('GET', '/api/v1/rovers/' + ra.session_id)).j;
    const kv = async (cle) => propre(await main().locator('#fiche div', { has: p.locator('span', { hasText: new RegExp('^' + cle + '$') }) }).last().locator('span').nth(1).textContent());
    eq(await kv('Adresse IP'), fiche.session.ip, 'fiche-ip');
    eq(await kv('Logiciel'), fiche.session.software || fiche.session.user_agent, 'fiche-logiciel');
    ok((await kv('Base servie')).startsWith(fiche.session.served), 'fiche-base');
    ok((await kv('Solution')).startsWith(solution(fiche.session.quality)), 'fiche-solution');
    eq(await kv('GGA reçues'), nb(fiche.session.gga_count, 0), 'fiche-gga');
    ok(await main().locator('svg[aria-label^="Trace du rover sur 24 heures, ' + fiche.track.length + ' points"]').count() === 1, 'fiche-trace : autant de points que l\'API (' + fiche.track.length + ')');
    eq(await main().locator('section', { hasText: 'Signalements de ce rover' }).locator('h2 + span').first().textContent(), String(fiche.flags.length), 'fiche-signalements-nombre');
    // Acquitter (relu par l'API).
    const fl = fiche.flags[0];
    await main().locator('section', { hasText: 'Signalements de ce rover' }).getByRole('button', { name: 'Acquitter' }).click();
    await attendre(/Signalement acquitté/);
    let flags = (await api('GET', '/api/v1/moderation/flags?limit=200')).j;
    ok(flags.find((f) => f.id === fl.id).acked_at, 'fiche-acquitter : signalement acquitté (API)');
    // Couper (caster joignable) : le faux caster coupe ; journal.
    await main().getByRole('button', { name: 'Couper la session' }).click();
    await p.fill('#rv-motif', 'audit : coupure');
    await dlg().getByRole('button', { name: 'Couper la session' }).click();
    await p.locator('.voile .res').waitFor();
    eq(propre(await p.locator('.voile .res h2').textContent()), 'Session coupée', 'fiche-couper : réponse du caster « coupée »');
    await p.keyboard.press('Escape');
    let jr = (await api('GET', '/api/v1/moderation/journal?limit=50')).j;
    ok(jr.some((x) => x.action === 'couper' && x.target === 'session ' + ra.session_id && x.reason === 'audit : coupure'), 'fiche-couper-journal (API)');
    // Session inconnue du caster : « introuvable ».
    const sp = rov.find((s) => s.user_agent === 'rover-aud-sanspos');
    await p.goto(HUB + '/vigie/rovers.html#' + sp.session_id, { waitUntil: 'networkidle' });
    await attendre(/Adresse IP/);
    await main().getByRole('button', { name: 'Couper la session' }).click();
    await p.fill('#rv-motif', 'audit : introuvable');
    await dlg().getByRole('button', { name: 'Couper la session' }).click();
    await p.locator('.voile .res').waitFor();
    eq(propre(await p.locator('.voile .res h2').textContent()), 'Session introuvable au caster', 'fiche-couper-introuvable : réponse du caster « 0 »');
    await p.keyboard.press('Escape');
    await main().getByRole('button', { name: 'Fermer' }).click();
    await p.waitForTimeout(200);
    ok(await main().locator('#fiche').count() === 0, 'fiche-fermer');
    // Clic sur une ligne du tableau : la fiche de ce rover.
    await main().locator('.tbl tbody tr', { hasText: 'rover-aud-b' }).click();
    await attendre(/Rover, session n° \d+/);
    // La fiche s'écrit d'abord « Chargement… », puis avec la réponse de l'API.
    await attendre(/Adresse IP/);
    ok((await texte()).includes('203.0.113.40'), 'tableau-clic-ligne : fiche du rover choisi');
    // Fiche d'une session finie ou inconnue.
    await p.goto(HUB + '/vigie/rovers.html#999999', { waitUntil: 'networkidle' });
    await attendre(/Session introuvable/);
    ok(true, 'fiche-introuvable : 404 de l\'API dit « Session introuvable »');
    // Export CSV : lignes = API, sans adresse IP ni logiciel.
    await aller('rovers.html');
    const [dl] = await Promise.all([p.waitForEvent('download'), main().getByRole('button', { name: 'Exporter en CSV' }).click()]);
    const csv = fs.readFileSync(await dl.path(), 'utf8').trim().split('\n');
    const csvApi = (await api('GET', '/api/v1/rovers/export.csv')).t.trim().split('\n');
    // Durée (6e colonne) : calculée à la lecture, peut avancer d'une seconde entre les deux lectures.
    const sansDuree = (l) => l.map((x) => x.split(',').filter((c, i) => i !== 5).join(','));
    eq(sansDuree(csv), sansDuree(csvApi), 'export-csv : fichier = réponse de l\'API (hors durée en cours)');
    ok(!/198\.51\.100|rover-aud/.test(csv.join('\n')), 'export-csv-rgpd : ni adresse IP ni logiciel');
    await attendre(/Export CSV téléchargé/);

    // =========================================================== Carte
    await aller('rovers-carte.html');
    // Carte avec des rovers : un groupe de repères à ouvrir ; sans rover : une image.
    const carte = main().locator('svg[data-amas-quoi="rovers"], svg[role="img"]').first();
    const titres = async () => (await carte.locator('title').allTextContents()).map(propre);
    let tt2 = await titres();
    const bases = (await api('GET', '/api/v1/rovers/map')).j.features.filter((f) => f.properties.kind === 'base');
    // Première vue : la France (pays qui a le plus de rovers) et ses côtes.
    t = await texte();
    ok(/Rovers · France et ses côtes/.test(t), 'carte-premiere-vue : pays le plus fourni');
    // France et ses côtes : les rovers placés en France (le rover au large d'Ouessant, hors de l'emprise, n'y est pas).
    const enFrance = ['rover-aud-a', 'rover-aud-b', 'rover-aud-drone'];
    eq(tt2.filter((x) => !/^Base /.test(x)).map((x) => x.split(' · ')[0]).sort(), enFrance, 'carte-symboles-france (API : trois rovers en France)');
    ok(/3 en France · 0 en mer/.test(t), 'carte-titre-nombres');
    const xr = tt2.find((x) => x.startsWith('rover-aud-b · '));
    eq(xr, 'rover-aud-b · ' + parId[rov.find((s) => s.user_agent === 'rover-aud-b').session_id].kind_label + ' · flottant · AUDB · ' + nb(12, 1) + ' km', 'carte-infobulle (API)');
    ok(bases.length === 1 && tt2.filter((x) => /^Base /.test(x)).length === 1 && tt2.some((x) => x.startsWith('Base AUDB')), 'carte-bases : la base de l\'API, cercle creux et infobulle', tt2.filter((x) => /^Base /.test(x)).join(' | '));
    ok(/Par région/.test(t) && /Bretagne1/.test(t) && /Pays de la Loire2/.test(t), 'carte-par-region (Bretagne 1, Pays de la Loire 2)', t.slice(t.indexOf('Par région'), t.indexOf('Par région') + 200));
    await main().locator('nav[aria-label] a', { hasText: 'Monde' }).click();
    await p.waitForTimeout(300);
    const places = rov.filter((s) => typeof s.lat === 'number');
    tt2 = await titres();
    eq(tt2.filter((x) => !/^Base /.test(x)).map((x) => x.split(' · ')[0]).sort(), places.map((s) => s.user_agent).sort(), 'carte-symboles-monde : chaque rover placé (API)');
    t = await texte();
    ok(/Par zone/.test(t) && /France3/.test(t) && /Mer \(au large\)1/.test(t), 'carte-par-zone-monde (France 3, mer 1)', t.slice(t.indexOf('Par zone'), t.indexOf('Par zone') + 200));
    ok(/1 rover sans position ne figure pas sur la carte/.test(t), 'carte-sans-position, vue « Monde » (API : une session sans position)');
    // « Aller à une zone » (carte) : Europe.
    await choisir('#zone-sous', /Europe/);
    await p.waitForTimeout(300);
    ok(/Rovers · Europe/.test(await texte()), 'carte-aller-zone : Europe');
    await main().locator('nav[aria-label] a', { hasText: 'Monde' }).click();
    await p.waitForTimeout(300);
    // Cases Milieu : Mer décochée → le rover en mer disparaît.
    const cases = main().locator('section.c4 input[type="checkbox"]');
    await cases.nth(1).uncheck();
    await p.waitForTimeout(200);
    ok(!(await titres()).some((x) => x.startsWith('rover-aud-mer')), 'carte-case-mer : rover en mer retiré');
    await cases.nth(1).check();
    await p.waitForTimeout(200);
    // Case de type Drone.
    const labels = await main().locator('section.c4 label').allTextContents();
    const iDrone = labels.findIndex((x) => /Drone/.test(x));
    await cases.nth(iDrone).uncheck();
    await p.waitForTimeout(200);
    ok(!(await titres()).some((x) => x.startsWith('rover-aud-drone')), 'carte-case-type : drone retiré');
    await cases.nth(iDrone).check();
    await p.fill('#calta', '100');
    await p.locator('#calta').dispatchEvent('change');
    await p.waitForTimeout(200);
    eq((await titres()).filter((x) => !/^Base /.test(x)).map((x) => x.split(' · ')[0]), places.filter((s) => mv.rovers.find((x) => x.session_id === s.session_id).alt_m >= 100).map((s) => s.user_agent), 'carte-altitude : 100 m et plus (API)');
    await p.fill('#calta', '-50');
    await p.locator('#calta').dispatchEvent('change');
    await p.fill('#cvita', '10');
    await p.locator('#cvita').dispatchEvent('change');
    await p.waitForTimeout(200);
    eq((await titres()).filter((x) => !/^Base /.test(x)).map((x) => x.split(' · ')[0]).sort(), places.filter((s) => mv.rovers.find((x) => x.session_id === s.session_id).speed_kmh >= 10).map((s) => s.user_agent).sort(), 'carte-vitesse : 10 km/h et plus (API)');
    await p.fill('#cvita', '0');
    await p.locator('#cvita').dispatchEvent('change');
    await p.selectOption('#ccol', { index: 2 });
    await p.waitForTimeout(200);
    ok(/Vert : moins de 200 m/.test(await texte()), 'carte-couleur-altitude');

    // =========================================================== Modération (caster joignable)
    await aller('rovers-moderation.html');
    flags = (await api('GET', '/api/v1/moderation/flags?open=true&limit=200')).j;
    eq(await main().locator('.tbl tbody tr').count(), flags.length, 'moderation-signalements : autant de lignes que l\'API (ouverts)');
    for (const f of flags) {
      const c = await ligne(f.message);
      ok(c[0].startsWith(f.message), 'moderation-ligne ' + f.code);
      eq(c[4], f.ip ? f.ip.replace(/\.\d+$/, '.0/24') : '—', 'moderation-adresses ' + f.code);
    }
    // Filtre Milieu : signalements des rovers sur terre (milieu de /rovers/motion).
    const mvm = (await api('GET', '/api/v1/rovers/motion')).j.rovers;
    const terre = flags.filter((f) => { const x = mvm.find((y) => y.session_id === f.session_id); return x && x.medium === 'terre'; }).length;
    await main().locator('[role="group"]').first().locator('a', { hasText: 'Terre' }).click();
    await p.waitForTimeout(200);
    eq(await main().locator('.tbl tbody tr').count(), terre, 'moderation-filtre-milieu (Terre, API)');
    await main().locator('[role="group"]').first().locator('a', { hasText: 'Terre' }).click();
    await p.waitForTimeout(200);
    // Filtre Type : Voiture (type de /rovers/motion).
    const voit = flags.filter((f) => { const x = mvm.find((y) => y.session_id === f.session_id); return x && x.kind === 'voiture'; }).length;
    await main().locator('[role="group"]').nth(1).locator('a', { hasText: 'Voiture' }).click();
    await p.waitForTimeout(200);
    eq(await main().locator('.tbl tbody tr').count(), voit, 'moderation-filtre-type (Voiture, API)');
    await main().locator('[role="group"]').nth(1).locator('a', { hasText: 'Voiture' }).click();
    await p.waitForTimeout(200);
    await p.selectOption('#md-vue', { index: 1 });
    await attendre(/signalement fermé/);
    const tous = (await api('GET', '/api/v1/moderation/flags?limit=200')).j;
    eq(await main().locator('.tbl tbody tr').count(), tous.length, 'moderation-tous : fermés compris (API)');
    await p.selectOption('#md-vue', { index: 0 });
    await p.waitForTimeout(400);
    // Acquitter par le choix « Acquitter un signalement ».
    const sm = flags.find((f) => f.code === 'sessions_multiples');
    await choisir('#md-ack', /12 sessions/);
    await main().getByRole('button', { name: 'Acquitter', exact: true }).click();
    await attendre(/Signalement acquitté/);
    ok((await api('GET', '/api/v1/moderation/flags?limit=200')).j.find((f) => f.id === sm.id).acked_at, 'moderation-acquitter (API)');
    // Couper depuis une ligne sans session : rien à couper.
    await main().locator('.tbl tbody tr', { hasText: '12 sessions' }).getByRole('button', { name: 'Couper' }).click();
    await attendre(/rien à couper/);
    ok(true, 'moderation-couper-sans-session : avertissement, rien envoyé');
    // Couper la session de rover-aud-b : caster appelé, journal.
    const rb = rov.find((s) => s.user_agent === 'rover-aud-b');
    await main().locator('.tbl tbody tr', { hasText: 'Saut de position' }).getByRole('button', { name: 'Couper' }).click();
    await dlg().waitFor();
    eq(await p.inputValue('#md-cmotif'), 'Saut de position impossible', 'moderation-couper-motif prérempli');
    await dlg().getByRole('button', { name: 'Couper la session' }).click();
    await p.locator('.voile .res').waitFor();
    eq(propre(await p.locator('.voile .res h2').textContent()), 'Session coupée', 'moderation-couper (faux caster)');
    await p.keyboard.press('Escape');
    jr = (await api('GET', '/api/v1/moderation/journal?limit=50')).j;
    ok(jr.some((x) => x.action === 'couper' && x.target === 'session ' + rb.session_id), 'moderation-couper-journal (API)');
    // Limiter : dialogue prérempli (/24, 2 sessions), relu par l'API ; caster rechargé.
    await main().locator('.tbl tbody tr', { hasText: 'Saut de position' }).getByRole('button', { name: 'Limiter' }).click();
    await dlg().waitFor();
    eq([await p.inputValue('#md-pre'), await p.inputValue('#md-quota')], ['203.0.113.0/24', '2'], 'moderation-limiter-prerempli');
    await p.fill('#md-motif', 'audit : limite');
    await p.fill('#md-h', '12');
    await dlg().getByRole('button', { name: 'Valider' }).click();
    await p.locator('.voile .res').waitFor();
    let res = propre(await p.locator('.voile .res').textContent());
    ok(/Adresses limitées/.test(res) && /liste du caster rechargée/.test(res), 'moderation-limiter : caster rechargé', res);
    await p.keyboard.press('Escape');
    let blocs = (await api('GET', '/api/v1/moderation/blocks')).j;
    let b = blocs.find((x) => x.prefix === '203.0.113.0/24' && x.active);
    ok(b && b.quota === 2 && b.expires_at && b.reason === 'audit : limite', 'moderation-limiter-api : préfixe, quota, durée, motif', JSON.stringify(b));
    await attendre(/203\.0\.113\.0\/24limité à 2 sessions/);
    ok(true, 'moderation-liste-blocages : limitation listée');
    // Lever la limitation.
    await choisir('#md-lever', /203\.0\.113\.0\/24/);
    await main().getByRole('button', { name: 'Lever', exact: true }).click();
    await dlg().getByRole('button', { name: 'Lever' }).click();
    await attendre(/Blocage levé : 203\.0\.113\.0\/24\./);
    blocs = (await api('GET', '/api/v1/moderation/blocks')).j;
    ok(!blocs.find((x) => x.id === b.id).active, 'moderation-lever (API)');
    ok(!/pas encore à jour/.test(await texte()), 'moderation-lever : caster à jour, pas d\'avertissement');
    // Bloquer en coupant les sessions de l'adresse : la session de 203.0.113.41 (rover en mer) est coupée par le caster.
    await main().locator('.tbl tbody tr', { hasText: 'Saut de position' }).getByRole('button', { name: 'Bloquer' }).click();
    await dlg().waitFor();
    await p.fill('#md-motif', 'audit : blocage');
    await dlg().getByRole('button', { name: 'Valider' }).click();
    await p.locator('.voile .res').waitFor();
    res = propre(await p.locator('.voile .res').textContent());
    ok(/Adresses bloquées/.test(res) && /sessions coupées : 2/.test(res), 'moderation-bloquer : deux sessions de la plage coupées', res);
    await p.keyboard.press('Escape');
    jr = (await api('GET', '/api/v1/moderation/journal?limit=50')).j;
    const jb = jr.find((x) => x.action === 'bloquer' && x.target === '203.0.113.0/24');
    ok(jb && jb.details.dropped_sessions.length === 2 && !jb.details.caster_pending, 'moderation-bloquer-journal (API)');
    // « Bloquer des adresses » libre : préfixe trop large, puis adresse seule.
    await main().getByRole('button', { name: 'Bloquer des adresses' }).click();
    await p.fill('#md-pre', '10.0.0.0/8');
    await p.fill('#md-motif', 'audit');
    await dlg().getByRole('button', { name: 'Valider' }).click();
    await p.waitForFunction(() => /trop large/.test(document.querySelector('.voile .err').textContent));
    ok(true, 'moderation-bloquer-libre-trop-large (refus du hub)');
    await p.fill('#md-pre', '127.0.0.0/16');
    await dlg().getByRole('button', { name: 'Valider' }).click();
    await p.waitForFunction(() => /hub lui-même/.test(document.querySelector('.voile .err').textContent));
    ok(true, 'moderation-bloquer-libre-hub : adresse du hub refusée');
    await p.keyboard.press('Escape');
    // Règles automatiques : interrupteurs = GET /moderation/controls ; couper puis rallumer une règle.
    await aller('rovers-moderation.html');
    const etatRegles = async () => (await main().locator('section', { hasText: 'Règles automatiques' }).first().locator('button[role=switch]').evaluateAll((l) => l.map((x) => x.getAttribute('aria-label'))));
    let ctl = (await api('GET', '/api/v1/moderation/controls')).j.controls;
    let vus = await etatRegles();
    ok(ctl.length === 8 && vus.length === 8 && ctl.every((c, i) => vus[i].endsWith(c.enabled ? ': activé' : ': coupé')) && ctl.every((c) => c.enabled), 'regles-auto : 8 interrupteurs, ceux de l\'API (tous activés par défaut)', vus.join(' | '));
    await choisir('#md-regle', /Reconnexions en boucle · activée/);
    await main().getByRole('button', { name: 'Couper ou rallumer' }).click();
    await dlg().getByRole('button', { name: 'Couper', exact: true }).click();
    await attendre(/Règle coupée : Reconnexions en boucle/);
    ctl = (await api('GET', '/api/v1/moderation/controls')).j.controls;
    vus = await etatRegles();
    ok(ctl.find((c) => c.code === 'reconnexions').enabled === false && ctl.filter((c) => !c.enabled).length === 1, 'regles-couper (API : reconnexions seule coupée)');
    eq(vus[7], 'Reconnexions en boucle : coupé', 'regles-couper : interrupteur « coupé » sur la page');
    // Rallumée par son interrupteur (un clic, même confirmation).
    await main().getByRole('switch', { name: 'Reconnexions en boucle : coupé' }).click();
    await dlg().getByRole('button', { name: 'Rallumer', exact: true }).click();
    await attendre(/Règle rallumée : Reconnexions en boucle/);
    ok((await api('GET', '/api/v1/moderation/controls')).j.controls.every((c) => c.enabled), 'regles-rallumer (API : tout allumé)');
    jr = (await api('GET', '/api/v1/moderation/journal?limit=50')).j;
    ok(jr.some((x) => x.action === 'controle_off' && x.target === 'reconnexions') && jr.some((x) => x.action === 'controle_on' && x.target === 'reconnexions'), 'regles-journal (API : coupée puis rallumée)');
    // Journal de la page = API (dernières entrées, dans l'ordre).
    await aller('rovers-moderation.html');
    jr = (await api('GET', '/api/v1/moderation/journal?limit=200')).j;
    const lignesJ = (await main().locator('section', { has: p.locator('h2', { hasText: /^Journal$/ }) }).locator(':scope > div').allTextContents()).map(propre).slice(1); // sans l'en-tête du panneau
    eq(lignesJ.length, jr.length, 'moderation-journal : autant d\'entrées que l\'API');
    ok(/Session de session \d+ coupée \(audit : coupure\)/.test(lignesJ.join(' | ')) && /203\.0\.113\.0\/24 bloqué \(audit : blocage\)/.test(lignesJ.join(' | ')), 'moderation-journal-textes', lignesJ.slice(0, 6).join(' | '));
    ok(!/\b(rover_app_description|rovers_mouvement_on)\b/.test(lignesJ.join(' ')), 'moderation-journal : actions en clair');
    ok(/Règle « Reconnexions en boucle » coupée/.test(lignesJ.join(' | ')) && /Règle « Reconnexions en boucle » rallumée/.test(lignesJ.join(' | ')) && !/controle_o/.test(lignesJ.join(' ')), 'regles-journal-textes : règle nommée en clair');

    // =========================================================== Appareils (administrateur)
    const appareilsA = Date.now(); // la page écrit « il y a … » à son rendu, entre ce moment et la vérification
    await aller('appareils.html');
    let dv = (await api('GET', '/api/v1/rover/devices')).j.devices;
    let det = (await api('GET', '/api/v1/rover/devices/details')).j.devices;
    let apps = (await api('GET', '/api/v1/rover-apps')).j.apps;
    eq(await main().locator('.tbl tbody tr').count(), dv.length, 'appareils-lignes (API)');
    for (const x of dv) {
      const c = await ligne(x.name);
      const e = det.find((y) => y.id === x.id);
      eq(c[1], 'rv1.••••' + x.id.slice(-3), 'appareils-jeton-masque ' + x.name);
      eq(c[2], x.app_id ? apps.find((y) => y.id === x.app_id).name : e.owner || 'compte du hub', 'appareils-proprietaire ' + x.name);
      ok(x.revoked_at_utc ? c[4] === 'révoqué' : c[4].startsWith('actif'), 'appareils-etat ' + x.name);
    }
    eq((await ligne('Drone d\'audit'))[2], 'proprio', 'appareils-proprietaire-autre-compte (enregistré par l\'administrateur)');
    // Dernière venue : l'appareil n'a plus servi depuis sa lecture des événements (API), et la page l'écrit à la
    // minute comme elle la voyait à son rendu (« à l'instant » sur une machine rapide, « il y a N min » sur
    // une machine chargée, où l'audit met plus d'une minute à venir ici).
    const drone = dv.find((x) => x.name === 'Drone d\'audit');
    const venueA = drone && drone.last_used_at_utc ? Date.parse(drone.last_used_at_utc) : NaN;
    const vuVenue = (await ligne('Drone d\'audit'))[3], finA = Date.now(), venues = [];
    for (let t = appareilsA; ; t = Math.min(t + 1000, finA)) {
      const m = Math.floor((t - venueA) / 60000), v = m < 1 ? 'à l’instant' : m < 60 ? 'il y a ' + m + ' min' : null;
      if (v && !venues.includes(v)) venues.push(v);
      if (t === finA) break;
    }
    ok(venueA >= declareA - 61000 && venues.includes(vuVenue), `appareils-derniere-venue : jeton utilisé (lecture des événements) : « ${vuVenue} », attendu « ${venues.join(' » ou « ')} »`);
    ok(/^actif · 1 session$/.test((await ligne('Drone d\'audit'))[4]), 'appareils-sessions-ouvertes (API : ' + dv.find((x) => x.name === 'Drone d\'audit').open_sessions + ')');
    // Droits : le propriétaire d'un appareil n'est jamais montré à une application.
    const vueApp = await api('GET', '/api/v1/rover/devices/details', null, J.app.token);
    ok(vueApp.s === 200 && vueApp.j.devices.length === 1 && vueApp.j.devices[0].owner === null && vueApp.j.devices[0].id === J.device_app.id, 'proprietaire-application : l\'application ne voit que son appareil, sans propriétaire', vueApp.t);
    const listeApp = await api('GET', '/api/v1/rover/devices', null, J.app.token);
    ok(listeApp.s === 200 && listeApp.j.devices.every((x) => x.app_id === J.app.id && !('owner' in x)), 'proprietaire-application-liste : rien du compte', listeApp.t);
    eq((await api('GET', '/api/v1/rover-apps/details', null, J.app.token)).s, 401, 'description-application : jeton d\'application refusé');
    eq((await api('POST', '/api/v1/rover/devices', { name: 'x', owner: 'admin' }, J.app.token)).s, 400, 'proprietaire-application-creer : « owner » refusé à une application');
    // Applications : nombre d'appareils = API.
    t = await texte();
    const ap0 = apps[0];
    ok(t.includes(ap0.name + 'ra1.••••' + ap0.id.slice(-3) + ' · ' + ap0.active_devices + ' rovers'), 'applications-ligne (API)');
    ok(t.includes(ap0.active_devices + '/' + ap0.max_devices + ' appareils · ' + ap0.quota_per_min + ' req./min'), 'applications-gestion-quota (API)');
    // Description : saisie, relue par l'API, effacée ; journal en clair.
    await choisir('#ap-app', /Flotte d'audit/);
    await main().locator('section', { hasText: 'Gérer les applications' }).getByRole('button', { name: 'Décrire' }).click();
    await p.fill('#ap-ddesc', 'Semoirs <i>du sud</i>');
    await dlg().getByRole('button', { name: 'Enregistrer' }).click();
    await attendre(/Description enregistrée/);
    let ad2 = (await api('GET', '/api/v1/rover-apps/details')).j.apps;
    eq(ad2.find((x) => x.id === ap0.id).description, 'Semoirs <i>du sud</i>', 'description-application-api');
    ok((await texte()).includes('Flotte d\'audit · Semoirs <i>du sud</i>') && await main().locator('i').count() === 0, 'description-application-page (échappée)');
    await choisir('#ap-app', /Flotte d'audit/);
    await main().locator('section', { hasText: 'Gérer les applications' }).getByRole('button', { name: 'Décrire' }).click();
    eq(await p.inputValue('#ap-ddesc'), 'Semoirs <i>du sud</i>', 'description-application-champ : valeur actuelle');
    await p.fill('#ap-ddesc', '');
    await dlg().getByRole('button', { name: 'Enregistrer' }).click();
    await attendre(/Description effacée/);
    ad2 = (await api('GET', '/api/v1/rover-apps/details')).j.apps;
    eq(ad2.find((x) => x.id === ap0.id).description, null, 'description-application-effacee (API)');
    await aller('rovers-moderation.html');
    t = await texte();
    ok(/Description d’application changée/.test(t) && !/rover_app_description/.test(t), 'description-application-journal en clair');

    // Message aux rovers : réglage du retrait coupé, puis allumé ; destinataires = API.
    await aller('appareils.html');
    await p.fill('#msgr', 'Audit : maintenance ce soir.');
    await main().getByRole('button', { name: 'Publier le message' }).click();
    await dlg().waitFor();
    await p.selectOption('#ap-cible', { index: 1 });
    await p.fill('#ap-bases', 'AUDB');
    await dlg().getByRole('button', { name: 'Envoyer' }).click();
    await p.locator('.voile .res').waitFor();
    eq(propre(await p.locator('.voile .res p').textContent()), 'Envoyé à 1 appareil.', 'message-bases : l\'appareil servi par AUDB (API)');
    await p.keyboard.press('Escape');
    const ev = await api('GET', '/api/v1/rover/events?after=0&wait_s=0', null, rv1);
    ok(ev.s === 200 && JSON.stringify(ev.j).includes('Audit : maintenance ce soir.'), 'message-recu : l\'appareil le lit avec son jeton', ev.t.slice(0, 300));
    await main().getByRole('button', { name: 'Retirer' }).click();
    await attendre(/allumez d’abord/);
    ok(true, 'message-retirer-eteint : la page dit quel réglage allumer');
    const lienR = await main().locator('.msg a').first().getAttribute('href').catch(() => null);
    ok(lienR === 'systeme-donnees.html' || lienR === '/#/serveur/conservation', 'message-retirer-lien : mène au réglage', String(lienR));
    eq((await api('PUT', '/api/v1/rover-messages/settings', { enabled: true })).s, 200, 'reglage-retrait allumé par l\'API');
    await aller('appareils.html');
    await p.fill('#msgr', 'Audit : second message.');
    await main().getByRole('button', { name: 'Publier le message' }).click();
    await p.selectOption('#ap-grav', { index: 2 });
    await dlg().getByRole('button', { name: 'Envoyer' }).click();
    await p.locator('.voile .res').waitFor();
    const actifs = dv.filter((x) => !x.revoked_at_utc).length;
    eq(propre(await p.locator('.voile .res p').textContent()), 'Envoyé à ' + actifs + ' appareil' + (actifs > 1 ? 's' : '') + '.', 'message-tous (API : appareils actifs)');
    await p.keyboard.press('Escape');
    let hi = (await api('GET', '/api/v1/rover-messages/history')).j;
    ok(hi.messages[0].message === 'Audit : second message.' && hi.messages[0].severity === 'critical', 'message-gravite : « critique » relu par l\'API');
    // Le champ se réécrit à la relecture qui suit l'envoi (o.rafraichir) : on l'attend.
    await p.waitForFunction((v) => { const c = document.querySelector('[data-lang]:not([hidden]) #msgr'); return c && c.value === v; }, 'Audit : second message.', { timeout: 15000 }).catch(() => null);
    eq(await p.inputValue('#msgr'), 'Audit : second message.', 'message-en-cours : champ = API');
    await main().getByRole('button', { name: 'Retirer' }).click();
    await dlg().getByRole('button', { name: 'Retirer' }).click();
    await attendre(/Message retiré/);
    hi = (await api('GET', '/api/v1/rover-messages/history')).j;
    ok(hi.messages[0].withdrawn_at_utc, 'message-retire (API)');
    // Ajouter un appareil (administrateur, au nom d'un autre compte) puis le révoquer.
    await main().getByRole('button', { name: 'Ajouter un appareil' }).click();
    await p.fill('#ap-nom', 'Rover ajouté par l\'audit');
    await p.fill('#ap-proprio', 'equipe');
    await dlg().getByRole('button', { name: 'Ajouter' }).click();
    await p.locator('#ap-s0').waitFor();
    const tok = await p.inputValue('#ap-s0');
    await dlg().getByRole('button', { name: /J’ai noté/ }).click();
    det = (await api('GET', '/api/v1/rover/devices/details')).j.devices;
    dv = (await api('GET', '/api/v1/rover/devices')).j.devices;
    const nouveau = dv.find((x) => x.name === 'Rover ajouté par l\'audit');
    ok(nouveau && det.find((x) => x.id === nouveau.id).owner === 'equipe' && tok.startsWith('rv1.' + nouveau.id + '.'), 'ajouter-appareil (API : propriétaire « equipe »)');
    eq((await api('GET', '/api/v1/rover/session', null, tok)).s, 200, 'ajouter-appareil-jeton : le jeton affiché est accepté');
    await attendre(/Rover ajouté par l'audit/);
    await main().locator('.tbl tbody tr', { hasText: 'Rover ajouté par l\'audit' }).getByRole('button', { name: 'Révoquer' }).click();
    await dlg().getByRole('button', { name: 'Révoquer' }).click();
    await attendre(/Appareil révoqué/);
    eq((await api('GET', '/api/v1/rover/session', null, tok)).s, 401, 'revoquer-appareil : jeton refusé ensuite');
    // Nouvelle application puis révocation avec ses appareils.
    await main().getByRole('button', { name: 'Nouvelle application' }).click();
    await p.fill('#ap-anom', 'Flotte jetable');
    await p.fill('#ap-quota', '30');
    await p.fill('#ap-max', '5');
    await dlg().getByRole('button', { name: 'Créer' }).click();
    await p.locator('#ap-s0').waitFor();
    const tokA = await p.inputValue('#ap-s0');
    await p.keyboard.press('Escape');
    const dA = await api('POST', '/api/v1/rover/devices', { name: 'appareil jetable' }, tokA);
    eq(dA.s, 201, 'nouvelle-application : son jeton crée un appareil');
    await aller('appareils.html');
    await choisir('#ap-app', /Flotte jetable/);
    await main().locator('section', { hasText: 'Gérer les applications' }).getByRole('button', { name: 'Révoquer' }).click();
    await dlg().getByRole('button', { name: 'Révoquer' }).click();
    await dlg().getByRole('button', { name: 'Révoquer les appareils' }).click();
    await attendre(/Application révoquée, et 1 appareil/);
    eq((await api('GET', '/api/v1/rover/session', null, dA.j.token)).s, 401, 'revoquer-application-avec-appareils : jeton de l\'appareil refusé');
    eq((await api('GET', '/api/v1/rover/devices', null, tokA)).s, 401, 'revoquer-application : jeton de l\'application refusé');

    // =========================================================== autres comptes
    // Propriétaire de bases : ses appareils, son nom ; rien des applications ; Rovers réservés à l'équipe.
    const pr = await session('proprio', a['mdp-comptes']);
    await pr.aller('appareils.html');
    t = await pr.texte();
    const dvp = (await pr.api('GET', '/api/v1/rover/devices')).j.devices;
    eq(await pr.main().locator('.tbl tbody tr').count(), dvp.length, 'proprio-appareils : les siens seulement (API)');
    eq(propre((await pr.main().locator('.tbl tbody tr').first().locator('td').allTextContents())[2]), 'proprio', 'proprio-appareils-nom : son propre nom');
    ok(/Réservé aux opérateurs/.test(t) && (await pr.main().getByRole('button', { name: 'Publier le message' }).count()) === 0, 'proprio-applications-et-message réservés');
    await pr.main().getByRole('button', { name: 'Ajouter un appareil' }).click();
    ok(await pr.p.locator('#ap-proprio').count() === 0, 'proprio-ajouter : pas de champ « Propriétaire »');
    await pr.p.fill('#ap-nom', 'Rover du propriétaire');
    await pr.dlg().getByRole('button', { name: 'Ajouter' }).click();
    await pr.p.locator('#ap-s0').waitFor();
    await pr.p.keyboard.press('Escape');
    const detp = (await pr.api('GET', '/api/v1/rover/devices/details')).j.devices;
    ok(detp.length === dvp.length + 1 && detp.every((x) => x.owner === 'proprio'), 'proprio-ajouter (API)');
    for (const pg of ['rovers.html', 'rovers-carte.html', 'rovers-moderation.html']) {
      await pr.aller(pg);
      t = await pr.texte();
      ok(/Réservé à l’équipe du hub/.test(t) && !/n’ont? pas pu être lue?s?/.test(t), 'proprio-' + pg + ' : réservé à l\'équipe (403), dit comme tel', t.slice(0, 300));
    }
    await pr.ctx.close();
    // Lecteur : voit, n'agit pas.
    const le = await session('lecteur', a['mdp-comptes']);
    await le.aller('rovers.html');
    ok(await le.main().getByRole('button', { name: 'Exporter en CSV' }).count() === 0, 'lecteur-connectes : pas d\'export');
    await le.p.goto(HUB + '/vigie/rovers.html#' + rov.find((s) => s.user_agent === 'rover-aud-drone').session_id, { waitUntil: 'networkidle' });
    await le.attendre(/Adresse IP/);
    ok(await le.main().getByRole('button', { name: 'Couper la session' }).count() === 0, 'lecteur-fiche : pas de coupure');
    await le.aller('rovers-moderation.html');
    ok(await le.main().getByRole('button', { name: /^(Couper|Limiter|Bloquer|Acquitter|Lever)$/ }).count() === 0 && await le.main().getByRole('button', { name: 'Bloquer des adresses' }).count() === 0, 'lecteur-moderation : aucune action');
    ok(await le.main().getByRole('button', { name: 'Couper ou rallumer' }).count() === 0 && await le.main().locator('#md-regle').count() === 0, 'lecteur-regles : ne coupe aucune règle');
    await le.aller('appareils.html');
    ok(await le.main().getByRole('button', { name: /Ajouter un appareil|Révoquer/ }).count() === 0, 'lecteur-appareils : ni ajout ni révocation');
    await le.ctx.close();
    // Opérateur : agit (blocage), mais pas « Propriétaire » à l'ajout.
    const op = await session('equipe', a['mdp-comptes']);
    await op.aller('appareils.html');
    await op.main().getByRole('button', { name: 'Ajouter un appareil' }).click();
    ok(await op.p.locator('#ap-proprio').count() === 0, 'operateur-ajouter : champ « Propriétaire » réservé à l\'administrateur');
    await op.p.keyboard.press('Escape');
    await op.ctx.close();

    // Anglais : mer et type deviné traduits.
    const en = await session('admin', a.mdp, { en: true });
    await en.aller('rovers.html');
    const cEn = (await en.main().locator('.tbl tbody tr', { hasText: 'rover-aud-mer' }).locator('td').allTextContents()).map(propre);
    eq(cEn[2], 'Sea · ' + cap(xm.sea.name_en || xm.sea.name), 'anglais-mer : nom anglais de l\'API');
    ok(/guessed/.test((await en.main().locator('.tbl tbody tr', { hasText: 'rover-aud-drone' }).locator('td').allTextContents())[1]), 'anglais-type-devine');
    await en.ctx.close();
    // Téléphone : la même liste.
    const tel = await session('admin', a.mdp, { vp: { width: 360, height: 800 } });
    await tel.aller('rovers.html');
    t = await tel.texte();
    ok(rov.every((s) => t.includes(s.user_agent)) && await tel.main().locator('.tbl').count() === 0, 'telephone-connectes : chaque rover listé');
    ok(await tel.p.evaluate(() => document.documentElement.scrollWidth <= 360), 'telephone-connectes : pas de défilement horizontal');
    await tel.aller('rovers-moderation.html');
    await tel.choisir('#md-sig', /Saut de position/);
    await tel.main().getByRole('button', { name: 'Limiter', exact: true }).click();
    await tel.dlg().waitFor();
    eq(await tel.p.inputValue('#md-pre'), '203.0.113.0/24', 'telephone-moderation : signalement choisi, dialogue prérempli');
    await tel.ctx.close();
  } else {
    // =========================================================== caster en panne
    // Connectés : plus de cent rovers → « Afficher les suivants ».
    await aller('rovers.html');
    const rov = (await api('GET', '/api/v1/rovers')).j;
    ok(rov.length > 100, 'plus-de-cent : ' + rov.length + ' sessions (API)');
    eq(await main().locator('.tbl tbody tr').count(), 100, 'plus-de-cent : 100 lignes d\'abord');
    ok((await texte()).includes('100 sur ' + nb(rov.length, 0)), 'plus-de-cent : « 100 sur N »');
    await main().getByRole('button', { name: 'Afficher les suivants' }).click();
    await p.waitForTimeout(300);
    eq(await main().locator('.tbl tbody tr').count(), rov.length, 'afficher-les-suivants');
    // Coupure : le caster ne répond pas, rien n'est journalisé, la page le dit.
    const ra = rov.find((s) => s.user_agent === 'rover-aud-drone');
    const avant = (await api('GET', '/api/v1/moderation/journal?limit=200')).j.length;
    await p.goto(HUB + '/vigie/rovers.html#' + ra.session_id, { waitUntil: 'networkidle' });
    await attendre(/Adresse IP/);
    await main().getByRole('button', { name: 'Couper la session' }).click();
    await p.fill('#rv-motif', 'audit : panne');
    await dlg().getByRole('button', { name: 'Couper la session' }).click();
    await p.locator('.voile .res').waitFor();
    const r = propre(await p.locator('.voile .res').textContent());
    ok(/La session n’est pas coupée/.test(r) && /caster ne répond pas/.test(r), 'panne-couper : « pas coupée, le caster ne répond pas »', r);
    await p.keyboard.press('Escape');
    eq((await api('GET', '/api/v1/moderation/journal?limit=200')).j.length, avant, 'panne-couper : rien au journal');
    // Blocage : enregistré, journalisé, « caster pas encore à jour ».
    await aller('rovers-moderation.html');
    await main().getByRole('button', { name: 'Bloquer des adresses' }).click();
    await p.fill('#md-pre', '198.51.100.0/24');
    await p.fill('#md-motif', 'audit : panne');
    await p.locator('#md-drop').uncheck();
    await dlg().getByRole('button', { name: 'Valider' }).click();
    await p.locator('.voile .res').waitFor();
    let res = propre(await p.locator('.voile .res').textContent());
    ok(/Adresses bloquées/.test(res) && /pas encore à jour/.test(res), 'panne-bloquer : enregistré, caster pas à jour', res);
    await p.keyboard.press('Escape');
    let blocs = (await api('GET', '/api/v1/moderation/blocks')).j;
    const b = blocs.find((x) => x.prefix === '198.51.100.0/24' && x.active);
    ok(b && b.quota === 0, 'panne-bloquer-api');
    await attendre(/198\.51\.100\.0\/24 bloqué \(audit : panne\)\. Caster pas encore à jour/);
    ok(true, 'panne-bloquer-journal (page)');
    await choisir('#md-lever', /198\.51\.100\.0\/24/);
    await main().getByRole('button', { name: 'Lever', exact: true }).click();
    await dlg().getByRole('button', { name: 'Lever' }).click();
    await attendre(/Blocage levé : 198\.51\.100\.0\/24\..*pas encore à jour/);
    blocs = (await api('GET', '/api/v1/moderation/blocks')).j;
    ok(!blocs.find((x) => x.id === b.id).active, 'panne-lever (API)');
    // Message aux rovers : ne passe pas par le caster.
    await aller('appareils.html');
    await p.fill('#msgr', 'Audit : pendant la panne.');
    await main().getByRole('button', { name: 'Publier le message' }).click();
    await dlg().getByRole('button', { name: 'Envoyer' }).click();
    await p.locator('.voile .res').waitFor();
    ok(/Message publié/.test(await p.locator('.voile .res').textContent()), 'panne-message : publié sans caster');
    await p.keyboard.press('Escape');
  }

  ok(violations.length === 0, 'aucune violation de la politique, aucune erreur de script' + (violations.length ? ' : ' + violations.join(' | ') : ''));
  await nav.close();
  console.log(`audit-vigie-rovers (${a.phase}) : ${n} vérifications, ${echecs ? echecs + ' échec(s)' : 'OK'}`);
  if (echecs) process.exit(1);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
