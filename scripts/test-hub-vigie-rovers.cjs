// SPDX-License-Identifier: AGPL-3.0-or-later
// Onglet « Rovers » de l'interface Vigie (/vigie/rovers.html, rovers-carte.html,
// rovers-moderation.html, appareils.html), dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute autre
// adresse est refusée). Politique de sécurité en mode bloquant : aucune violation, aucune erreur de
// script. Données réelles : trois sessions de rovers (dont une en mer) et un signalement semés en base par
// essai_vigie_ui.py, le reste créé par l'API du hub (réglages, appareils, applications, messages,
// blocages). Chaque fonction et chaque formulaire de l'ancienne interface est exercé.
// Usage : node scripts/test-hub-vigie-rovers.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-rovers.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}
let n = 0;
// Choisit dans un <select> l'option dont le texte correspond (le changement est envoyé à la page).
async function choisir(p, sel, re) {
  const i = await p.locator('[data-lang]:not([hidden]) ' + sel + ' option').evaluateAll((l, s) => l.findIndex((o) => new RegExp(s).test(o.textContent)), re.source);
  assert(i > 0, 'option ' + re + ' dans ' + sel);
  await p.selectOption('[data-lang]:not([hidden]) ' + sel, { index: i });
}
function ok(cond, quoi, detail) {
  n++;
  assert(cond, quoi + (detail ? ' : ' + detail : ''));
  console.log('ok    ' + quoi);
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', acceptDownloads: true });
  await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
  const connexion = await ctx.request.post(HUB + '/api/v1/auth/login', { data: { username: 'admin', password: a.mdp } });
  ok(connexion.ok(), 'connexion de l\'administrateur (' + connexion.status() + ')');
  async function api(methode, chemin, corps) {
    const r = await ctx.request.fetch(HUB + chemin, { method: methode, data: corps });
    let j = null;
    try { j = await r.json(); } catch (e) { j = null; }
    return { s: r.status(), j };
  }
  async function ouvrir(page, largeur) {
    const p = await ctx.newPage();
    if (largeur) await p.setViewportSize({ width: largeur, height: 800 });
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(page + ' : ' + m.text()); });
    p.on('pageerror', (e) => violations.push(page + ' : erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
    await p.locator('[data-lang]:not([hidden]) main h1').waitFor();
    return p;
  }
  const main = (p) => p.locator('[data-lang]:not([hidden]) main');
  const dlg = (p) => p.locator('.voile [role="dialog"]');
  async function sansMarques(p, quoi) {
    const reste = await p.evaluate(() => document.querySelectorAll('main [data-rv],main [data-md],main [data-ap],main [data-ack],main [data-i]').length);
    ok(reste === 0, quoi + ' : aucune marque d\'action laissée dans le balisage');
  }

  // ---- réglages éteints par défaut : la page le dit (maquette fonction-eteinte).
  let p = await ouvrir('rovers.html');
  let t = await main(p).textContent();
  ok(/3 rovers connectés/.test(t), 'Connectés : les trois sessions semées sont comptées');
  ok(/rover-essai-a/.test(t) && /rover-essai-b/.test(t), 'Connectés : les rovers sont listés (logiciel ou user-agent)');
  ok(/Désactivé : deviner le type des rovers/.test(t), 'Connectés : réglage du mouvement éteint, dit comme la maquette');
  await sansMarques(p, 'Connectés');
  await p.close();

  // ---- réglages allumés par l'API (propres au hub C) : milieu, type, hauteur.
  ok((await api('PUT', '/api/v1/rovers/motion/settings', { enabled: true })).s === 200, 'réglage « deviner le type des rovers » allumé');
  const agl = await api('PUT', '/api/v1/rovers/agl/settings', { enabled: true });
  ok(agl.s === 200 || agl.s === 409, 'réglage de la hauteur au-dessus du sol demandé (' + agl.s + ')');
  p = await ouvrir('rovers.html');
  t = await main(p).textContent();
  ok(/Comment le type est choisi/.test(t) && /Bateau/.test(t) && /À pied/.test(t), 'Connectés : règles du type lues du hub (règles par défaut)');
  ok(/France/.test(t), 'Connectés : zone calculée avec les fonds de carte du hub (France)');
  // Filtres : milieu, tri, plage.
  const lignes = () => main(p).locator('.tbl tbody tr');
  ok(await lignes().count() === 3, 'Connectés : trois lignes au tableau');
  ok(/rover-essai-mer.*Mer · Manche/.test(await main(p).locator('.tbl tbody').textContent()), 'Connectés : nom de la mer (fond Natural Earth embarqué) : « Mer · Manche »');
  await main(p).locator('[role="group"]').first().locator('a').nth(1).click(); // Terre
  await p.waitForTimeout(150);
  ok(await main(p).locator('[role="group"]').first().locator('a[aria-current="true"]').textContent().then((x) => /Terre/.test(x)), 'Connectés : pastille « Terre » choisie');
  await main(p).locator('[role="group"]').first().locator('a').nth(0).click();
  await p.selectOption('#tri', { index: 5 });
  await p.waitForTimeout(150);
  ok(/par durée/.test(await main(p).textContent()), 'Connectés : tri par durée de session');
  await p.fill('#vitb', '0');
  await p.locator('#vitb').dispatchEvent('change');
  await p.waitForTimeout(150);
  ok(await lignes().count() <= 3, 'Connectés : plage de vitesse appliquée');
  await p.fill('#vitb', '300');
  await p.locator('#vitb').dispatchEvent('change');
  // Fiche d'un rover, signalement acquitté, coupure (le caster est absent : le hub le dit).
  ok(await main(p).locator('#rv-liste .tbl a[href^="#"]').count() === 3, 'Connectés : un lien vers la fiche par ligne du tableau');
  await choisir(p, '#rv-fiche', /rover-essai-a/);
  await main(p).locator('#fiche').waitFor();
  await p.waitForFunction(() => /Adresse IP/.test(document.querySelector('[data-lang]:not([hidden]) #fiche').textContent));
  t = await main(p).textContent();
  ok(/Trace, 24 heures/.test(t) && /198\.51\.100\.21/.test(t), 'fiche : résumé de la session et trace');
  ok(/GGA figée ou position saisie/.test(t), 'fiche : signalement de la session');
  await main(p).getByRole('button', { name: 'Acquitter' }).first().click();
  await p.waitForFunction(() => /Signalement acquitté/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  ok(true, 'fiche : signalement acquitté');
  await main(p).getByRole('button', { name: 'Couper la session' }).click();
  await dlg(p).waitFor();
  ok(await p.evaluate(() => document.activeElement && document.activeElement.id) === 'rv-motif', 'coupure : fenêtre ouverte, curseur dans le motif');
  await dlg(p).getByRole('button', { name: 'Couper la session' }).click();
  ok(/Motif requis/.test(await dlg(p).textContent()), 'coupure : motif exigé');
  await p.fill('#rv-motif', 'essai de coupure');
  await dlg(p).getByRole('button', { name: 'Couper la session' }).click();
  await p.locator('.voile .res').waitFor();
  ok(true, 'coupure : réponse du hub affichée (' + (await p.locator('.voile .res h2').textContent()) + ')');
  await p.keyboard.press('Escape');
  ok(await p.locator('.voile').count() === 0, 'coupure : fenêtre fermée par Échap');
  // Export CSV (réglage allumé).
  const [dl] = await Promise.all([p.waitForEvent('download'), main(p).getByRole('button', { name: 'Exporter en CSV' }).click()]);
  ok(dl.suggestedFilename() === 'rovers.csv', 'export CSV téléchargé');
  await sansMarques(p, 'Connectés après actions');
  await p.close();

  // ---- téléphone : liste au lieu du tableau.
  p = await ouvrir('rovers.html', 360);
  ok(await main(p).locator('.tbl').count() === 0 && /rover-essai-b/.test(await main(p).textContent()), 'Connectés, téléphone : liste des rovers sans tableau');
  ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'Connectés, téléphone : pas de défilement horizontal');
  await p.close();

  // ---- Carte.
  p = await ouvrir('rovers-carte.html');
  const carte = main(p).locator('svg[role="img"],svg[data-rv-local]').first();
  ok(await carte.count() === 1, 'Carte : carte SVG faite main');
  const symboles = async () => carte.locator('title:not(g.amas title)').evaluateAll((l) => l.filter((x) => !/^Base/.test(x.textContent)).length);
  const avant = await symboles();
  ok(avant >= 1, 'Carte : rovers placés (' + avant + ')');
  ok(/Par région|Par zone/.test(await main(p).textContent()), 'Carte : compte par zone');
  const cases = main(p).locator('section.c4 input[type="checkbox"]');
  for (let i = 0; i < 3; i++) await cases.nth(i).uncheck();
  await p.waitForTimeout(150);
  ok(await symboles() <= avant, 'Carte : milieux décochés, symboles retirés');
  await p.selectOption('#ccol', { index: 1 });
  await p.waitForTimeout(150);
  ok(/Vert : fixé/.test(await main(p).textContent()), 'Carte : couleur selon la solution');
  ok(await p.evaluate(() => [...document.querySelectorAll('img,image,link[href^="http"],script[src^="http"]')].length === 0), 'Carte : ni image ni adresse extérieure');
  await p.close();

  // ---- Modération.
  p = await ouvrir('rovers-moderation.html');
  t = await main(p).textContent();
  ok(/GGA figée ou position saisie/.test(t), 'Modération : signalement listé');
  ok(/Saut de position impossible/.test(t) && /Reconnexions en boucle/.test(t), 'Modération : contrôles automatiques du hub');
  await p.selectOption('#md-vue', { index: 1 }); // Tous
  await p.waitForTimeout(300);
  await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) #md-vue').selectedIndex === 1);
  ok(true, 'Modération : « Tous, fermés compris »');
  await main(p).getByRole('button', { name: 'Bloquer', exact: true }).first().click();
  await dlg(p).waitFor();
  ok(await p.inputValue('#md-pre') === '198.51.100.0/24', 'Modération : blocage prérempli avec le /24 de la session');
  await dlg(p).getByRole('button', { name: 'Valider' }).click();
  ok(/Motif requis/.test(await dlg(p).textContent()), 'Modération : motif exigé');
  await p.fill('#md-pre', '198.51.100.0/8');
  await p.fill('#md-motif', 'essai');
  await dlg(p).getByRole('button', { name: 'Valider' }).click();
  await p.waitForFunction(() => /trop large/.test(document.querySelector('.voile').textContent));
  ok(true, 'Modération : préfixe trop large refusé par le hub, message affiché');
  // Sans caster (cet essai n'en lance pas), le hub enregistre et journalise le blocage et le dit
  // (« caster_pending ») : la page montre « enregistré et journalisé, caster pas encore à jour ».
  const resultat = async () => {
    await p.waitForFunction(() => document.querySelector('.voile .res') || (!document.querySelector('.voile .err').hidden && !/trop large|Motif/.test(document.querySelector('.voile .err').textContent)));
    const r = (await p.locator('.voile .res').count()) ? await p.locator('.voile .res').textContent() : await p.locator('.voile .err').textContent();
    await p.keyboard.press('Escape');
    return r;
  };
  const dansPage = (re) => p.waitForFunction((s) => new RegExp(s).test(document.querySelector('[data-lang]:not([hidden]) main').textContent), re.source);
  await p.fill('#md-pre', '198.51.100.0/24');
  await dlg(p).getByRole('button', { name: 'Valider' }).click();
  let r = await resultat();
  ok(/Adresses bloquées/.test(r) && /Enregistré et journalisé.*pas encore à jour/.test(r), 'Modération : blocage enregistré, caster pas encore à jour (' + r.slice(0, 90) + ')');
  await dansPage(/198\.51\.100\.0\/24/);
  ok(true, 'Modération : blocage listé');
  await main(p).getByRole('button', { name: 'Bloquer des adresses' }).click();
  await p.fill('#md-pre', '203.0.113.7');
  await p.fill('#md-quota', '2');
  await p.fill('#md-h', '24');
  await p.fill('#md-motif', 'essai de limite');
  await dlg(p).getByRole('button', { name: 'Valider' }).click();
  r = await resultat();
  ok(/limitées/.test(r) && /pas encore à jour/.test(r), 'Modération : limitation d\'une adresse seule, avec durée');
  await dansPage(/limité à 2 sessions/);
  ok(true, 'Modération : limitation listée');
  await main(p).getByRole('button', { name: 'Lever', exact: true }).click();
  await dansPage(/Choisissez d’abord le blocage/);
  await choisir(p, '#md-lever', /203\.0\.113\.7/);
  await main(p).getByRole('button', { name: 'Lever', exact: true }).click();
  await dlg(p).getByRole('button', { name: 'Lever' }).click();
  await dansPage(/Blocage levé.*pas encore à jour/);
  await dansPage(/levé /);
  ok(true, 'Modération : blocage levé après confirmation');
  t = await main(p).textContent();
  ok(/Signalement acquitté/.test(t) && /admin/.test(t), 'Modération : journal tenu (acquittement, compte)');
  ok(/Mouvement des rovers allumé/.test(t) && !/rovers_agl_on/.test(t), 'Modération : réglages au journal en clair', t.slice(t.indexOf('Journal')));
  ok(/198\.51\.100\.0\/24 bloqué/.test(t) && /203\.0\.113\.7 limité/.test(t) && /Blocage de \S+ levé/.test(t) && /Caster pas encore à jour/.test(t), 'Modération : blocage, limitation et levée au journal malgré le caster injoignable', t.slice(t.indexOf('Journal')));
  await sansMarques(p, 'Modération');
  await p.close();

  // Bannissements en cours : liste donnée par le caster (ici, réponses posées par l'essai), levée.
  ok(/Le caster n’a pas donné la liste des bannissements/.test(t), 'Modération : caster injoignable, liste des bannissements inconnue et non vide');
  p = await ctx.newPage();
  const leves = [];
  let bans = [{ id: 4, kind: 'account', ip: '198.51.100.40', role: 'rover', account: 'alice<b>', seconds: 125, count: 2 },
    { id: 4, kind: 'address', ip: '203.0.113.40', role: null, account: null, seconds: 30, count: 1 }];
  await p.route('**/api/v1/moderation/bans', (r) => r.fulfill({ json: { total: 900, bans } }));
  await p.route('**/api/v1/moderation/bans/*/lift', (r) => {
    leves.push([new URL(r.request().url()).pathname, r.request().postDataJSON()]);
    bans = bans.slice(1);
    return r.fulfill({ json: { id: 4, lifted: true, ip: '198.51.100.40' } });
  });
  await p.goto(HUB + '/vigie/rovers-moderation.html');
  await main(p).waitFor();
  await dansPage(/198\.51\.100\.40 · rover alice<b>/);
  await dansPage(/203\.0\.113\.40 \(adresse entière\)/);
  ok(/encore 2 min · 2e fois/.test(await main(p).textContent()), 'Modération : comptes et adresses écartés, temps restant');
  ok(/2 montrés sur 900 : les adresses et les comptes les plus récents/.test(await main(p).textContent()), 'Modération : liste partielle annoncée');
  await main(p).getByRole('button', { name: 'Lever le bannissement' }).click();
  await dansPage(/Choisissez d’abord la ligne/);
  await choisir(p, '#md-ban', /alice/);
  await main(p).getByRole('button', { name: 'Lever le bannissement' }).click();
  await dansPage(/Bannissement levé : 198\.51\.100\.40/);
  ok(JSON.stringify(leves) === '[["/api/v1/moderation/bans/4/lift",{"kind":"account"}]]', 'Modération : seul le bannissement choisi est levé (' + JSON.stringify(leves) + ')');
  await main(p).getByRole('button', { name: 'Bloquer des adresses' }).click();
  await p.fill('#md-pre', '203.0.113.99');
  await p.fill('#md-quota', '-1');
  await p.fill('#md-motif', 'essai sans limite');
  await dlg(p).getByRole('button', { name: 'Valider' }).click();
  await resultat();
  await dansPage(/sans limite, jamais bannie/);
  // Le caster répond mais a refusé la liste : ne pas le dire injoignable.
  await p.route('**/api/v1/moderation/blocks', (q) => q.request().method() !== 'POST' ? q.continue()
    : q.fulfill({ json: { id: 9, prefix: '203.0.113.0/24', quota: 0, reloaded: false, dropped_sessions: [], caster_pending: true, caster_refused: true } }));
  await main(p).getByRole('button', { name: 'Bloquer des adresses' }).click();
  await p.fill('#md-pre', '203.0.113.77/24');
  await p.fill('#md-motif', 'essai de refus');
  await dlg(p).getByRole('button', { name: 'Valider' }).click();
  const refus = await resultat();
  ok(/203\.0\.113\.0\/24/.test(refus) && /a refusé la liste/.test(refus) && !/ne répond pas/.test(refus), 'Modération : refus du caster annoncé comme un refus (' + refus.slice(0, 120) + ')');
  ok(/203\.0\.113\.99 sans limite/.test(await main(p).textContent()), 'Modération : adresse sans limite, listée et au journal');
  await sansMarques(p, 'Modération');
  await p.close();

  // ---- Appareils et applications.
  ok((await api('PUT', '/api/v1/rover-messages/settings', { enabled: true })).s === 200, 'réglage « retrait des messages aux rovers » allumé');
  p = await ouvrir('appareils.html');
  await main(p).getByRole('button', { name: 'Ajouter un appareil' }).click();
  await p.fill('#ap-nom', 'Tracteur d\'essai');
  // Propriétaire (compte du hub, administrateur seulement ; propre au hub C).
  await p.fill('#ap-proprio', 'compte-inexistant');
  await dlg(p).getByRole('button', { name: 'Ajouter' }).click();
  await p.waitForFunction(() => /compte inconnu/.test(document.querySelector('.voile [role="dialog"]').textContent));
  ok(true, 'Appareils : propriétaire inconnu refusé par le hub');
  await p.fill('#ap-proprio', 'admin');
  await dlg(p).getByRole('button', { name: 'Ajouter' }).click();
  await p.locator('#ap-s0').waitFor();
  ok(/^rv1\./.test(await p.inputValue('#ap-s0')) && (await p.inputValue('#ap-s2')).length > 0, 'Appareils : jeton rv1 et identifiants NTRIP affichés une fois');
  await dlg(p).getByRole('button', { name: /J’ai noté/ }).click();
  await p.waitForFunction(() => /Tracteur d'essai/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  ok(await p.evaluate(() => !/rv1\.[0-9a-z]{12}\.[^•]/.test(document.body.innerHTML)), 'Appareils : le jeton n\'est plus dans la page');
  ok(await main(p).locator('.tbl tbody tr', { hasText: 'Tracteur d\'essai' }).locator('td').nth(2).textContent() === 'admin', 'Appareils : propriétaire montré (compte du hub)');
  {
    // Téléphone : pas de bouton dans les lignes (maquette) ; l'appareil se choisit sous les panneaux.
    const t = await ouvrir('appareils.html', 360);
    ok(await main(t).locator('section', { hasText: 'Appareils reconnus' }).getByRole('button', { name: 'Révoquer' }).count() === 0, 'Appareils, téléphone : aucun bouton dans les lignes');
    await t.selectOption('#ap-dev', { label: 'Tracteur d\'essai' });
    await main(t).locator('section', { hasText: 'Révoquer un appareil' }).getByRole('button', { name: 'Révoquer' }).click();
    ok(/Révoquer l’appareil « Tracteur d'essai »/.test(await dlg(t).textContent()), 'Appareils, téléphone : l\'appareil choisi est celui à révoquer');
    await dlg(t).getByRole('button', { name: 'Annuler' }).click();
    ok(await t.evaluate(() => document.documentElement.scrollWidth <= 360), 'Appareils, téléphone : pas de défilement horizontal');
    await t.close();
  }
  await main(p).getByRole('button', { name: 'Révoquer' }).first().click();
  await dlg(p).getByRole('button', { name: 'Révoquer' }).click();
  await p.waitForFunction(() => /Appareil révoqué/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  ok(/révoqué/.test(await main(p).locator('.tbl').textContent()), 'Appareils : appareil révoqué');
  await main(p).getByRole('button', { name: 'Nouvelle application' }).click();
  await p.fill('#ap-anom', 'Flotte d\'essai');
  await p.fill('#ap-quota', '0');
  await dlg(p).getByRole('button', { name: 'Créer' }).click();
  ok(/Quota de 1 à 600/.test(await dlg(p).textContent()), 'Applications : quota vérifié');
  await p.fill('#ap-quota', '60');
  await p.fill('#ap-desc', 'x'.repeat(121));
  await dlg(p).getByRole('button', { name: 'Créer' }).click();
  ok(/120 caractères au plus/.test(await dlg(p).textContent()), 'Applications : description bornée à 120 caractères');
  await p.fill('#ap-desc', '<b>Tracteurs</b> & semoirs');
  await dlg(p).getByRole('button', { name: 'Créer' }).click();
  await p.locator('#ap-s0').waitFor();
  ok(/^ra1\./.test(await p.inputValue('#ap-s0')), 'Applications : jeton ra1 affiché une fois');
  await p.keyboard.press('Escape');
  await p.waitForFunction(() => /Flotte d'essai/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  t = await main(p).textContent();
  ok(/Flotte d'essai · <b>Tracteurs<\/b> & semoirs/.test(t) && await main(p).locator('b').count() === 0, 'Applications : description montrée, balisage échappé');
  const gerer = main(p).locator('section', { hasText: 'Gérer les applications' });
  await gerer.getByRole('button', { name: 'Décrire' }).click();
  ok(/Choisissez d’abord l’application à décrire/.test(await main(p).textContent()), 'Applications : décrire sans choix, avertissement');
  await choisir(p, '#ap-app', /Flotte d'essai/);
  await gerer.getByRole('button', { name: 'Décrire' }).click();
  await dlg(p).waitFor();
  ok(await p.inputValue('#ap-ddesc') === '<b>Tracteurs</b> & semoirs', 'Applications : description actuelle dans le champ');
  await p.fill('#ap-ddesc', 'Semoirs du nord');
  await dlg(p).getByRole('button', { name: 'Enregistrer' }).click();
  await p.waitForFunction(() => /Description enregistrée/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  ok(/Flotte d'essai · Semoirs du nord/.test(await main(p).textContent()), 'Applications : description modifiée');
  await choisir(p, '#ap-app', /Flotte d'essai/);
  await main(p).locator('section', { hasText: 'Gérer les applications' }).getByRole('button', { name: 'Révoquer' }).click();
  await dlg(p).getByRole('button', { name: 'Révoquer' }).click();
  await p.waitForFunction(() => /Application révoquée/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  ok(true, 'Applications : application révoquée');
  await main(p).getByRole('button', { name: 'Publier le message' }).click();
  ok(/Écrivez d’abord le message/.test(await main(p).textContent()), 'Message : texte exigé');
  await p.fill('#msgr', 'Maintenance du caster ce soir.');
  await main(p).getByRole('button', { name: 'Publier le message' }).click();
  await dlg(p).waitFor();
  await p.selectOption('#ap-cible', { index: 1 });
  await dlg(p).getByRole('button', { name: 'Envoyer' }).click();
  ok(/au moins une base/.test(await dlg(p).textContent()), 'Message : cible « par bases » sans base refusée');
  await p.selectOption('#ap-cible', { index: 0 });
  await p.selectOption('#ap-grav', { index: 1 });
  await dlg(p).getByRole('button', { name: 'Envoyer' }).click();
  await p.locator('.voile .res').waitFor();
  ok(/Message publié/.test(await p.locator('.voile .res').textContent()), 'Message : publié à tous les appareils');
  await p.keyboard.press('Escape');
  await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) #msgr').value === 'Maintenance du caster ce soir.');
  ok(true, 'Message : message en cours affiché dans le champ (historique du hub)');
  // Nouvel envoi, historique retenu jusqu'à la lecture du champ : à la fermeture du résultat, le champ
  // montre le message envoyé, pas l'ancien (lu tout de suite, sans attente).
  let lacher;
  const retenu = new Promise((r) => { lacher = r; });
  await p.route('**/api/v1/rover-messages/history', async (r) => { await retenu; await r.continue(); });
  await p.fill('#msgr', 'Coupure prévue demain matin.');
  await main(p).getByRole('button', { name: 'Publier le message' }).click();
  await dlg(p).getByRole('button', { name: 'Envoyer' }).click();
  await p.locator('.voile .res').waitFor();
  await p.keyboard.press('Escape');
  const vu = await p.inputValue('[data-lang]:not([hidden]) #msgr');
  ok(vu === 'Coupure prévue demain matin.', 'Message : juste après l\'envoi, le champ montre le message envoyé', vu);
  // Le champ rendu avant la relecture est marqué : le suivant (après l'historique) ne l'est plus.
  await p.evaluate(() => { document.querySelector('[data-lang]:not([hidden]) #msgr').dataset.avant = '1'; });
  lacher();
  await p.waitForFunction(() => { const c = document.querySelector('[data-lang]:not([hidden]) #msgr'); return c && !c.dataset.avant; });
  await p.unroute('**/api/v1/rover-messages/history');
  ok(await p.inputValue('[data-lang]:not([hidden]) #msgr') === 'Coupure prévue demain matin.', 'Message : historique relu, le message envoyé reste dans le champ');
  await main(p).getByRole('button', { name: 'Retirer' }).click();
  ok(/Coupure prévue demain matin/.test(await dlg(p).textContent()), 'Message : « Retirer » vise le message envoyé en dernier');
  await dlg(p).getByRole('button', { name: 'Retirer' }).click();
  await p.waitForFunction(() => /Message retiré/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  ok(true, 'Message : retiré');
  await sansMarques(p, 'Appareils');
  await p.close();

  // ---- anglais (choix gardé sur l'appareil, comme le menu « Affichage »).
  p = await ouvrir('rovers-moderation.html');
  const vis = (sel) => p.locator(sel).locator('visible=true').first();
  await vis('[data-act=menu]').click();
  await vis('[data-act=en]').click();
  await p.waitForFunction(() => /Rover moderation/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  ok(/Automatic rules/.test(await main(p).textContent()), 'anglais : page traduite');
  await vis('[data-act=fr]').click();
  await p.close();

  ok(violations.length === 0, 'aucune violation de la politique, aucune erreur de script' + (violations.length ? ' : ' + violations.join(' | ') : ''));
  await nav.close();
  console.log(`test-hub-vigie-rovers : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
