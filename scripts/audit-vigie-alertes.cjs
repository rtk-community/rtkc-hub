// SPDX-License-Identifier: AGPL-3.0-or-later
// Audit des pages « Alertes », « Rapports », « Assistant IA » et « Statistiques » de l'interface Vigie
// (c/rtkc-hub/vigie/audit/alertes.md) : chaque élément affiché fait-il ce qu'il annonce ?
// Lancé par c/rtkc-hub/tools/essai_vigie_ui.py après scripts/test-hub-vigie-alertes.cjs, contre
// le vrai hub C sur une base jetable (127.0.0.1 seulement ; toute autre adresse est refusée), avec
// les relevés AUDIT_ESSAI de essai_vigie_ui.py (ce que le hub calcule et qu'aucune route ne crée).
// Chaque chiffre affiché est comparé à la réponse de l'API ; chaque action est relue dans le hub.
// Politique de sécurité en mode bloquant : aucune violation permise, aucune erreur de script.
// Usage : node scripts/audit-vigie-alertes.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/audit-vigie-alertes.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) {
  n++;
  assert.strictEqual(obtenu, attendu, quoi + ' : « ' + obtenu + ' » au lieu de « ' + attendu + ' »');
  console.log('ok    ' + quoi);
}
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
}
// Nombres comme les pages (alertes-commun.js, nb : espace entre les milliers, virgule en français,
// zéros de fin retirés).
function nbFr(v, dec) {
  const s = String(Number(Number(v).toFixed(dec || 0))).split('.');
  return s[0].replace(/\B(?=(\d{3})+(?!\d))/g, ' ') + (s[1] ? ',' + s[1] : '');
}
// Haut de l'échelle des courbes (statistiques.js, haut).
function haut(mx) {
  const demi = Math.max(1, mx / 2), k = Math.pow(10, Math.floor(Math.log10(demi)));
  return 2 * [1, 2, 3, 5, 10].map((m) => m * k).filter((x) => x >= demi)[0];
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', acceptDownloads: true });
  await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
  await ctx.addInitScript(() => { if (!localStorage.getItem('rtkc.lang')) { localStorage.setItem('rtkc.lang', 'fr'); } });
  const p = await ctx.newPage();
  p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
  p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
  const vis = () => p.locator('[data-lang]:not([hidden]) main');
  const dlg = () => p.locator('.dlg[role=dialog]');
  async function api(methode, chemin, corps, jeton) {
    return p.evaluate(async ({ methode, chemin, corps, jeton }) => {
      const h = { 'content-type': 'application/json' };
      if (jeton) { h.authorization = 'Bearer ' + jeton; }
      const r = await fetch(chemin, { method: methode, credentials: jeton ? 'omit' : 'same-origin', headers: h, body: corps ? JSON.stringify(corps) : undefined });
      const t = await r.text();
      let j = null;
      try { j = JSON.parse(t); } catch (e) { j = null; }
      return { s: r.status, j, t };
    }, { methode, chemin, corps, jeton });
  }
  async function ouvrir(page) {
    await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
    await vis().locator('h1').waitFor();
  }
  async function connexion(nom, mdp) {
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const r = await api('POST', '/api/v1/auth/login', { username: nom, password: mdp });
    ok(r.s === 200, 'connexion de « ' + nom + ' » (' + r.s + ')');
  }
  const pastille = async (texte) => (await vis().locator('.ph + div > a', { hasText: texte }).locator('span').innerText()).trim();

  try {
    await connexion('admin', a.mdp);

    // ---------------------------------------------------------------- 1. Alertes
    await ouvrir('alertes.html');
    const ouvertes = (await api('GET', '/api/v1/alerts?open=true&limit=2000')).j;
    const resolues = (await api('GET', '/api/v1/alerts?open=false&limit=500')).j;
    const enCours = ouvertes.filter((x) => !x.acked_at), acquittees = ouvertes.filter((x) => !!x.acked_at);
    const semaine = resolues.filter((x) => Date.now() - Date.parse(x.resolved_at) <= 7 * 86400000);
    eq(await pastille('En cours'), String(enCours.length), 'alertes : pastille « En cours » = hub');
    eq(await pastille('Acquittées'), String(acquittees.length), 'alertes : pastille « Acquittées » = hub');
    eq(await pastille('Résolues'), String(semaine.length), 'alertes : pastille « Résolues, 7 jours » = hub');
    eq(await vis().locator('section.c8 > div[style*="border-top"]').count(), enCours.length, 'alertes : une ligne par alerte en cours du hub');
    ok(enCours.length > 10, 'alertes : plus de 10 en cours (' + enCours.length + ')');
    // Filtres (plus de 10 alertes) : niveau, puis texte.
    // Filtres au-dessus de la liste (décision du propriétaire du 16/12/2026), dans le bloc vigie:ajouts-haut.
    ok(await p.evaluate((ids) => {
      const b = [...document.querySelectorAll('[data-lang]')].find((e) => !e.hidden);
      const f = b.querySelector(ids[0]), l = b.querySelector(ids[1]);
      const avant = f && f.previousSibling, apres = f && f.nextSibling;
      return !!(f && l && (f.compareDocumentPosition(l) & Node.DOCUMENT_POSITION_FOLLOWING) && avant && avant.nodeType === 8 &&
        avant.nodeValue.trim() === 'vigie:ajouts-haut' && apres && apres.nodeType === 8 && apres.nodeValue.trim() === '/vigie:ajouts-haut');
    }, ['#al-filtres', 'section.c8']), 'alertes : filtres au-dessus de la liste, dans le bloc vigie:ajouts-haut');
    await p.selectOption('[data-lang]:not([hidden]) #al-niveau', 'critical');
    const crit = enCours.filter((x) => x.level === 'critical');
    await p.waitForFunction((n) => document.querySelectorAll('[data-lang]:not([hidden]) section.c8 > div[style*="border-top"]').length === n, crit.length);
    ok(crit.length > 0, 'filtre niveau « critique » : ' + crit.length + ' alertes critiques en cours dans le hub');
    for (const x of crit) ok(await vis().locator('section.c8 > div', { hasText: new RegExp(x.key + '(?!\\d)') }).count() === 1, 'filtre niveau : ' + x.key + ' affichée');
    await p.selectOption('[data-lang]:not([hidden]) #al-niveau', '');
    await p.fill('[data-lang]:not([hidden]) #al-q', 'numéro 7');
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) section.c8 > div[style*="border-top"]').length === 1);
    ok(/essai:audit:7/.test(await vis().locator('section.c8 > div[style*="border-top"]').innerText()), 'filtre texte « numéro 7 » : la seule alerte essai:audit:7');
    await p.fill('[data-lang]:not([hidden]) #al-q', 'zzz-rien');
    await vis().locator('section.c8', { hasText: 'Aucune alerte ne correspond aux filtres.' }).waitFor();
    ok(true, 'filtre texte sans résultat : état « aucune alerte ne correspond »');
    await p.fill('[data-lang]:not([hidden]) #al-q', '');
    await p.waitForFunction((n) => document.querySelectorAll('[data-lang]:not([hidden]) section.c8 > div[style*="border-top"]').length === n, enCours.length);
    // Données jointes (alert.data du hub), dans la partie ajoutée (panneau #al-donnees, après ceux de la maquette).
    const l1 = vis().locator('#al-donnees details', { hasText: /essai:audit:1(?!\d)/ });
    await l1.locator('summary', { hasText: 'données jointes' }).click();
    ok(/"latence_ms": 850/.test(await l1.locator('pre').innerText()), 'données jointes : le JSON du hub (latence_ms 850)');
    ok(await vis().locator('#al-donnees details', { hasText: /essai:audit:2(?!\d)/ }).count() === 0 &&
      await vis().locator('section.c8 > div', { hasText: /essai:audit:2(?!\d)/ }).count() === 1, 'données jointes absentes quand le hub n\'en a pas');
    // Lieu : nom de la base (GET /api/v1/bases), sinon point de montage.
    await vis().locator('.ph + div > a', { hasText: 'Acquittées' }).click();
    ok(/Essai A · depuis 03:12/.test(await vis().locator('section.c8 > div', { hasText: 'base:silent:ESSA' }).innerText()), 'lieu : identifiant de la base du hub (« Essai A »)');
    await vis().locator('.ph + div > a', { hasText: 'En cours' }).click();
    // Réglages : l'aide dit que le hub n'a pas de serveur de courriel ni de Telegram (vrai ici).
    const canaux = (await api('GET', '/api/v1/me/channels')).j;
    await vis().locator('.ph button', { hasText: 'Réglages des notifications' }).click();
    await dlg().waitFor();
    ok(canaux.email_available === false && /Aucun serveur de courriel/.test(await dlg().innerText()), 'réglages : « aucun serveur de courriel » quand le hub n\'en a pas (email_available false)');
    ok(canaux.telegram_available === false && /Telegram n’est pas réglé/.test(await dlg().innerText()), 'réglages : « Telegram n\'est pas réglé » (telegram_available false)');
    await p.keyboard.press('Escape');
    // Hub en erreur sur une route : « Donnée inconnue », puis « Réessayer » relit vraiment le hub.
    let coupe = true;
    const enCoursUrl = (u) => u.pathname === '/api/v1/alerts' && u.searchParams.get('open') === 'true';
    await p.route(enCoursUrl, (r) => (coupe ? r.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"internal"}' }) : r.continue()));
    await ouvrir('alertes.html');
    ok(/Donnée inconnue/.test(await vis().locator('section.c8').innerText()) && await pastille('En cours') === '—', 'route en erreur : « Donnée inconnue » et « — », pas zéro');
    coupe = false;
    await vis().locator('section.c8 a.va', { hasText: 'Réessayer' }).click();
    await p.waitForFunction((n) => document.querySelectorAll('[data-lang]:not([hidden]) section.c8 > div[style*="border-top"]').length === n, enCours.length);
    ok(true, '« Réessayer » relit le hub : la liste revient');
    await p.unroute(enCoursUrl);

    // ---------------------------------------------------------------- 2. Rapports
    await ouvrir('rapports.html');
    const r7 = (await api('GET', '/api/v1/reports?since_h=168')).j.groups, r30 = (await api('GET', '/api/v1/reports?since_h=720')).j.groups;
    ok(r30.length > r7.length, 'rapports : le hub a plus de groupes sur 30 jours (' + r30.length + ') que sur 7 (' + r7.length + ')');
    eq(await vis().locator('section.c12 tbody tr').count(), r7.length, 'rapports : une ligne par groupe des 7 jours');
    ok(await vis().locator('#rp-heures').count() === 1, 'rapports : filtres affichés, car des groupes plus anciens existent (correction de l\'audit)');
    // Filtres au-dessus de la liste (décision du propriétaire du 16/12/2026), dans le bloc vigie:ajouts-haut.
    ok(await p.evaluate((ids) => {
      const b = [...document.querySelectorAll('[data-lang]')].find((e) => !e.hidden);
      const f = b.querySelector(ids[0]), l = b.querySelector(ids[1]);
      const avant = f && f.previousSibling, apres = f && f.nextSibling;
      return !!(f && l && (f.compareDocumentPosition(l) & Node.DOCUMENT_POSITION_FOLLOWING) && avant && avant.nodeType === 8 &&
        avant.nodeValue.trim() === 'vigie:ajouts-haut' && apres && apres.nodeType === 8 && apres.nodeValue.trim() === '/vigie:ajouts-haut');
    }, ['#rp-filtres', 'section.c12:not(#rp-filtres)']), 'rapports : filtres au-dessus de la liste, dans le bloc vigie:ajouts-haut');
    await p.selectOption('[data-lang]:not([hidden]) #rp-heures', '720');
    await p.waitForFunction((n) => document.querySelectorAll('[data-lang]:not([hidden]) section.c12 tbody tr').length === n, r30.length);
    ok(/Station 2\.0 : récepteur relancé/.test(await vis().locator('section.c12 tbody').innerText()), 'période 30 jours : le rapport de 10 jours du hub');
    eq(await vis().locator('section.c12 h2 + span').innerText(), String(r30.length), 'période 30 jours : nombre de groupes = hub');
    await p.selectOption('[data-lang]:not([hidden]) #rp-origine', 'station');
    const rSt = (await api('GET', '/api/v1/reports?since_h=720&origin=station')).j.groups;
    await p.waitForFunction((n) => document.querySelectorAll('[data-lang]:not([hidden]) section.c12 tbody tr').length === n, rSt.length);
    ok(rSt.length === 1 && /Stations/.test(await vis().locator('section.c12 tbody').innerText()), 'filtre origine « Stations » : le groupe de la Station seulement (= hub)');
    await p.selectOption('[data-lang]:not([hidden]) #rp-origine', '');
    await p.selectOption('[data-lang]:not([hidden]) #rp-suivi', 'acknowledged');
    const rVu = (await api('GET', '/api/v1/reports?since_h=720&status=acknowledged')).j.groups;
    await p.waitForFunction((n) => document.querySelectorAll('[data-lang]:not([hidden]) section.c12 tbody tr').length === n, rVu.length);
    ok(rVu.length === 1 && /capteur absent/.test(await vis().locator('section.c12 tbody').innerText()), 'filtre suivi « vu » : le groupe suivi dans l\'essai (= hub)');
    await p.selectOption('[data-lang]:not([hidden]) #rp-suivi', '');
    await p.waitForFunction((n) => document.querySelectorAll('[data-lang]:not([hidden]) section.c12 tbody tr').length === n, r30.length);
    // Fenêtre d'un groupe : chaque valeur = hub ; export du lot de la période relu.
    const gS = r30.find((g) => g.message === 'récepteur relancé');
    await vis().locator('section.c12 tbody tr', { hasText: 'récepteur relancé' }).locator('button').click();
    await dlg().waitFor();
    const fen = await dlg().innerText();
    ok(/Niveau\s*avertissement/.test(fen) && /Code\s*W7/.test(fen) && /Versions\s*2\.0/.test(fen) && new RegExp('Nombre\\s*' + gS.count).test(fen) &&
      new RegExp('Émetteurs\\s*' + gS.reporters + ' · station:ESSC').test(fen), 'fenêtre du groupe : niveau, code, version, nombre, émetteurs = hub');
    const [tele] = await Promise.all([p.waitForEvent('download'), dlg().locator('.pied button', { hasText: 'Exporter' }).click()]);
    const lot = JSON.parse(fs.readFileSync(await tele.path(), 'utf8'));
    const lotHub = (await api('GET', '/api/v1/reports/export?since_h=720')).j;
    ok(JSON.stringify(lot).includes('récepteur relancé') && lot.since_h === 720 && lotHub.since_h === 720, 'export : lot du hub pour la période choisie (30 jours), avec le groupe ancien');
    await p.keyboard.press('Escape');

    // ---------------------------------------------------------------- 3. Assistant IA (Système)
    // L'agent réseau garde son calcul 30 s (fleet_db.c, cache) : on attend le calcul qui voit les
    // verdicts posés par l'audit, puis on ouvre la page.
    let flotte = (await api('GET', '/api/v1/fleet/agents')).j;
    for (let i = 0; i < 25 && !flotte.watched; i++) {
      await p.waitForTimeout(2000);
      flotte = (await api('GET', '/api/v1/fleet/agents')).j;
    }
    await ouvrir('agents.html');
    // Toute l'IA est sur la page « Assistant IA » : les comptes et leurs propositions sont dans son pli
    // « Avancé : IA extérieures », ouvert par l'ancre ; plus de fenêtre à part.
    const interne = await vis().locator('section', { hasText: 'Surveillance automatique du hub' }).innerText();
    ok(new RegExp('au moins 2 bases et ' + Math.round(flotte.common_ratio * 100) + ' % des bases suivies').test(interne), 'agent interne : seuil du hub (' + flotte.common_ratio + ')');
    ok(flotte.events.length === 1 && flotte.events[0].label === 'bases muettes', 'hub : un mode commun « bases muettes » (' + JSON.stringify(flotte).slice(0, 600) + ')');
    const ev = flotte.events[0];
    ok(interne.includes('Mode commun « ' + ev.label + ' » sur ' + ev.count + ' bases sur ' + ev.total + ' : ' + ev.cause + '.'), 'agent interne : mode commun en cours, texte du hub (' + ev.count + ' sur ' + ev.total + ')');
    ok(!/Aucun mode commun/.test(interne), 'agent interne : plus « Aucun mode commun » quand le hub en voit un');
    const diag = vis().locator('section', { hasText: 'Diagnostics des Stations' });
    const ligneDiag = await diag.locator('tbody tr').allInnerTexts();
    const stC = flotte.stations.find((x) => x.mountpoint === 'ESSC');
    ok(ligneDiag.length === flotte.stations.length && /ESSC\s*Alimentation insuffisante\s*42 %/.test(ligneDiag[0]) && Math.round(stC.learning_ratio * 100) === 42,
      'diagnostics des Stations : ESSC, « Alimentation insuffisante », ciel appris 42 % (= hub)');
    const comptesHub = (await api('GET', '/api/v1/agents')).j.agents;
    await ouvrir('agents.html#exterieures');
    const ext = vis().locator('#exterieures');
    await ext.locator('summary').first().waitFor();
    eq(((await ext.innerText()).match(/clé ai1\./g) || []).length, comptesHub.filter((x) => !x.revoked_at_utc).length, 'comptes IA : nombre de comptes actifs = hub');
    // Propositions avec action : acquitter une alerte, changer l'état d'une base ; exécutées à l'approbation.
    const ag = await api('POST', '/api/v1/agents', { name: 'Agent d’audit', missions: 'audit', expires_days: 30 });
    ok(ag.s === 200, 'compte IA d\'audit créé');
    const cible = ouvertes.find((x) => x.key === 'essai:audit:2');
    const p1 = await api('POST', '/api/v1/agent/proposals', { kind: 'ack_alert', title: 'Acquitter audit 2', rationale: 'essai', params: { alert_id: cible.id } }, ag.j.token);
    const p2 = await api('POST', '/api/v1/agent/proposals', { kind: 'set_state', mountpoint: 'ESSC', title: 'Dégrader ESSC', rationale: 'essai', params: { state: 'degraded' } }, ag.j.token);
    ok((p1.s === 200 || p1.s === 201) && (p2.s === 200 || p2.s === 201), 'propositions « acquitter » et « état de la base » reçues (' + p1.s + ', ' + p2.s + ')');
    await ouvrir('alertes.html');
    await ouvrir('agents.html#exterieures');
    eq(await ext.innerText().then((s) => (/Propositions en attente\s*(\d+)/.exec(s) || [])[1]), '2', 'comptes IA : 2 propositions en attente (= hub)');
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) #ag-props [data-id]').length === 2);
    const bAck = ext.locator('[data-id]', { hasText: 'Acquitter audit 2' });
    ok(new RegExp('Action proposée : acquitter une alerte n° ' + cible.id).test(await bAck.innerText()), 'proposition : action « acquitter une alerte n° ' + cible.id + ' »');
    ok(/Action proposée : ESSC → « degraded »/.test(await ext.locator('[data-id]', { hasText: 'Dégrader ESSC' }).innerText()), 'proposition : action « ESSC → degraded »');
    await bAck.getByRole('button', { name: 'Approuver et exécuter' }).click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) #ag-props [data-id]').length === 1);
    await ext.locator('[data-id]', { hasText: 'Dégrader ESSC' }).getByRole('button', { name: 'Approuver et exécuter' }).click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) #ag-props [data-id]').length === 0);
    const acq = (await api('GET', '/api/v1/alerts?open=true&limit=2000')).j.find((x) => x.id === cible.id);
    ok(acq.acked_at && acq.acked_by === 'admin', 'approuver « acquitter » : alerte acquittée dans le hub, au nom de l\'opérateur');
    const bases = (await api('GET', '/api/v1/bases?limit=2000')).j.items;
    eq(bases.find((b) => b.mountpoint === 'ESSC').state, 'degraded', 'approuver « état de la base » : ESSC dégradée dans le hub');
    const props = (await api('GET', '/api/v1/agent/proposals?limit=500')).j.proposals;
    ok(props.filter((x) => x.agent === 'Agent d’audit').every((x) => x.status === 'approved'), 'propositions approuvées relues dans le hub');
    ok(await vis().locator('#ag-question').count() === 0 && (await api('GET', '/api/v1/ai/budget')).j.configured === false,
      '« Demander à l’assistant » caché : le hub n\'a pas de clé d\'API (configured false)');

    // ---------------------------------------------------------------- 4. Statistiques
    await ouvrir('statistiques.html');
    await vis().locator('.ph + div > a', { hasText: '7 jours' }).click();
    await vis().locator('.ph + div > a[aria-current]', { hasText: '7 jours' }).waitFor();
    // Tuile d'un chiffre clé (alertes-commun.js, chiffre) : libellé, valeur, unité, sous-titre.
    const kpi = async (lib) => (await vis().locator('section.c12').first().locator(':scope > div > div').filter({ hasText: lib }).innerText()).replace(/\s+/g, ' ').trim();
    const dispo = (await api('GET', '/api/v1/stats/availability?days=7')).j;
    eq(dispo.pct, 75, 'hub : disponibilité 75 % (9 relevés sur 12)');
    const kDispo = await kpi('Disponibilité du réseau');
    ok(kDispo.includes(' 75 %'), 'chiffre « Disponibilité du réseau » = hub (75 %) : « ' + kDispo + ' »');
    let dist = (await api('GET', '/api/v1/stats/rovers/distinct?days=7')).j;
    ok(dist.enabled === false && dist.distinct_rovers === null, 'hub : collecte « rovers différents » éteinte');
    ok(/Rovers différents — Désactivé : rovers différents/.test(await kpi('Rovers différents')), 'chiffre « Rovers différents » : « — » et « Désactivé » (correction de l\'audit)');
    const hs = dist.served_hours;
    ok((await kpi('Heures de corrections servies')).includes(nbFr(hs, hs >= 100 ? 0 : 1) + ' h'), 'chiffre « Heures de corrections servies » = hub (' + hs + ')');
    const r7j = (await api('GET', '/api/v1/stats/network?hours=168')).j;
    const tx = r7j.traffic.reduce((s, x) => s + Number(x.tx_bytes), 0);
    ok((await kpi('Données sorties')).includes(nbFr(tx / 1e6, 1) + ' Mo'), 'chiffre « Données sorties » = hub (' + tx + ' octets)');
    let r = await api('PUT', '/api/v1/collectes/rovers_distincts', { enabled: true });
    ok(r.s === 200, 'collecte « rovers différents » allumée par l\'API');
    await ouvrir('statistiques.html');
    dist = (await api('GET', '/api/v1/stats/rovers/distinct?days=30')).j;
    ok(dist.distinct_rovers === 3 && /Rovers différents 3 /.test(await kpi('Rovers différents')), 'chiffre « Rovers différents » = hub (3)');
    // Courbe des rovers au plus fort de chaque jour.
    const pics = (await api('GET', '/api/v1/stats/network/peaks?days=30')).j.peaks;
    const mx = Math.max(...pics.map((x) => Number(x.rovers_max)));
    const carteR = vis().locator('section.c7');
    ok(/M[\d.]+ [\d.]+/.test(await carteR.locator('svg[role=img] path[stroke-width="2.2"]').getAttribute('d')), 'courbe des rovers : tracée');
    eq((await carteR.locator('div[style*="justify-content:space-between"] > span').first().innerText()).trim(), String(haut(mx)), 'courbe des rovers : haut de l\'échelle d\'après le plus fort du hub (' + mx + ')');
    // Disponibilité par pays.
    const pays = await vis().locator('section.c5').innerText();
    const fra = dispo.by_country.find((c) => c.country === 'FRA'), bel = dispo.by_country.find((c) => c.country === 'BEL');
    ok(fra.pct === 87.5 && bel.pct === 50 && /France\s*87,5 %/.test(pays) && /Belgique\s*50 %/.test(pays), 'disponibilité par pays = hub (France 87,5 %, Belgique 50 %)');
    // RTCM : éteint (lien vers la vraie fonction), puis allumé.
    const rtcmOff = (await api('GET', '/api/v1/stats/rtcm/counts?hours=720')).j;
    const carteRtcm = vis().locator('section', { hasText: 'Messages RTCM du réseau' });
    ok(rtcmOff.enabled === false && /Désactivé : comptage des messages RTCM/.test(await carteRtcm.innerText()), 'RTCM : éteint dans le hub, « Désactivé »');
    await carteRtcm.locator('a.va', { hasText: 'Activer dans Système' }).click();
    await p.waitForLoadState('networkidle');
    if (/\/vigie\/systeme-donnees\.html$/.test(p.url())) {
      ok(true, 'lien « Activer » : page Vigie « Système › Données »');
    } else {
      ok(/#\/serveur\/conservation$/.test(p.url()), 'lien « Activer » : ancienne interface, Serveur › Conservation (' + p.url() + ')');
      await p.locator('#hs-collectes').getByText('Collectes de statistiques').waitFor({ timeout: 15000 });
      ok(await p.locator('#hs-collectes').isVisible(), 'lien « Activer » : le réglage des collectes est affiché (correction de l\'audit)');
    }
    r = await api('PUT', '/api/v1/collectes/rtcm', { enabled: true });
    ok(r.s === 200, 'collecte « rtcm » allumée par l\'API');
    await ouvrir('statistiques.html');
    const rtcm = (await api('GET', '/api/v1/stats/rtcm/counts?hours=720')).j;
    const pct = Object.fromEntries(rtcm.by_type.map((x) => [x.type, Number(x.bytes_pct)]));
    const txtRtcm = (await vis().locator('section', { hasText: 'Messages RTCM du réseau' }).innerText()).replace(/\s+/g, ' ');
    ok(pct[1077] === 60 && txtRtcm.includes('MSM7 GPS (1077) 60 %'), 'RTCM : MSM7 GPS 60 % (= hub)');
    ok(pct[1097] === 30 && txtRtcm.includes('MSM7 Galileo (1097) 30 %'), 'RTCM : MSM7 Galileo 30 % (= hub)');
    ok(pct[1005] === 2 && txtRtcm.includes('Position et antenne (1005) 2 %'), 'RTCM : position et antenne 2 % (= hub)');
    ok(pct[1019] === 0.6 && txtRtcm.includes('Éphémérides 0,6 %'), 'RTCM : éphémérides 0,6 % (= hub)');
    ok(pct[4072] === 7.4 && txtRtcm.includes('Message 4072 7 %'), 'RTCM : message 4072, 7,4 % arrondi à 7 % (= hub)');
    // Export CSV : le fichier téléchargé est celui du hub.
    const [csv] = await Promise.all([p.waitForEvent('download'), vis().locator('.ph button', { hasText: 'Exporter en CSV' }).click()]);
    const csvHub = await api('GET', '/api/v1/stats/export.csv?days=30');
    eq(fs.readFileSync(await csv.path(), 'utf8'), csvHub.t, 'export CSV : octet pour octet celui du hub (30 jours)');
    ok(/ESSA/.test(csvHub.t), 'export CSV : relevés du hub (ESSA)');
    eq(await vis().locator('#st-sessions a', { hasText: 'Détail dans l’onglet VBS' }).getAttribute('href'), 'vbs.html', 'ligne VBS : lien vers la page VBS de Vigie');

    // ---------------------------------------------------------------- 5. Anglais : en-tête (coquille, signalé seulement)
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await ouvrir('alertes.html');
    const horloge = (await p.locator('[data-lang]:not([hidden]) .clock').innerText()).trim();
    const sept = await p.evaluate(() => new Intl.DateTimeFormat('en-GB', { month: 'short' }).format(new Date(2026, 8, 15)));
    console.log('info  en-tête anglais (coquille.js, non modifiée) : « ' + horloge + ' » ; mois de septembre selon en-GB dans Chromium : « ' + sept + ' »');
    ok(/^[A-Z][a-z]{2} \d{1,2} [A-Z][a-z]{2,3} \d{4} · \d{2}:\d{2}$/.test(horloge), 'en-tête anglais : jour, quantième, mois, année (ordre britannique, comme la maquette)');
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));

    // ---------------------------------------------------------------- 6. Propriétaire de base (ni opérateur ni administrateur)
    const pr = await api('POST', '/api/v1/users', { username: 'proprio.vigie', password: 'Essai-proprietaire-vigie-2026', role: 'owner' });
    ok(pr.s === 200, 'propriétaire : compte créé (' + pr.s + ')');
    await connexion('proprio.vigie', 'Essai-proprietaire-vigie-2026');
    await ouvrir('alertes.html');
    ok(await vis().locator('section.c8 button', { hasText: 'Acquitter' }).count() === 0, 'propriétaire : aucun bouton « Acquitter » (le hub le refuserait : opérateur)');
    ok((await api('GET', '/api/v1/alert-deliveries')).s === 403 && !/Prévenu par/.test(await vis().locator('section.c8').innerText()),
      'propriétaire : « Prévenu par » absent, le hub ne lui donne pas l\'historique des envois (403)');
    await ouvrir('rapports.html');
    ok((await api('GET', '/api/v1/reports?since_h=168')).s === 403 && /Réservé/.test(await vis().locator('section.c12').innerText()) &&
      !/Donnée inconnue/.test(await vis().locator('section.c12').innerText()), 'propriétaire : rapports « Réservé » (403 du hub), pas « Donnée inconnue » (correction de l\'audit)');
    await ouvrir('agents.html');
    ok((await api('GET', '/api/v1/fleet/agents')).s === 403 && /Réservé/.test(await vis().locator('section', { hasText: 'Surveillance automatique du hub' }).innerText()), 'propriétaire : agent interne « Réservé » (403 du hub)');
    await ouvrir('statistiques.html');
    const tout = await vis().innerText();
    const refusees = [];
    for (const c of ['/api/v1/stats/network?hours=720', '/api/v1/rovers/stats?days=30', '/api/v1/stats/rtcm/counts?hours=720', '/api/v1/stats/availability?days=30']) {
      if ((await api('GET', c)).s === 403) refusees.push(c);
    }
    console.log('info  propriétaire : routes des statistiques refusées par le hub : ' + (refusees.join(', ') || 'aucune'));
    const blocsInconnus = await vis().locator('section', { hasText: 'Donnée inconnue' }).locator('h2').allInnerTexts();
    ok(!/Donnée inconnue/.test(tout), 'propriétaire : aucune « Donnée inconnue » sur Statistiques, un refus du hub se dit « Réservé » (' + blocsInconnus.join(', ') + ')');
    ok(refusees.length === 0 || /Réservé|réservé aux opérateurs/.test(tout), 'propriétaire : les blocs refusés par le hub disent « Réservé »');

    ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.join(' | ') : ''));
    console.log('audit-vigie-alertes : ' + n + ' vérifications, OK');
  } catch (e) {
    console.error('ÉCHEC ' + (e && e.message ? e.message : e));
    if (violations.length) console.error('violations : ' + violations.join(' | '));
    process.exitCode = 1;
  } finally {
    await nav.close();
  }
})();
