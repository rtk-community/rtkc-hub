// SPDX-License-Identifier: AGPL-3.0-or-later
// Pages « Alertes », « Rapports », « Assistant IA » et « Statistiques » de l'interface Vigie, dans
// Chromium, contre le vrai hub C lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base
// jetable (127.0.0.1 seulement ; toute autre adresse est refusée). Politique de sécurité en mode
// bloquant : aucune violation permise, aucune erreur de script.
// Données réelles : les alertes sont posées dans la base par essai_vigie_ui.py (le hub n'a pas de
// route pour en créer) ; les rapports arrivent par POST /api/v1/reports (sans jeton, comme une
// application) ; le compte IA est créé par l'API et ses propositions envoyées avec son jeton.
// Chaque fonction est vérifiée de bout en bout : affichée depuis le hub, enregistrée puis relue.
// Usage : node scripts/test-hub-vigie-alertes.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
    console.error('usage : node scripts/test-hub-vigie-alertes.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) {
  n++;
  assert.strictEqual(obtenu, attendu, quoi + ' : « ' + obtenu + ' »');
  console.log('ok    ' + quoi);
}
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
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
  async function api(methode, chemin, corps, jeton) {
    return p.evaluate(async ({ methode, chemin, corps, jeton }) => {
      const h = { 'content-type': 'application/json' };
      if (jeton) { h.authorization = 'Bearer ' + jeton; }
      const r = await fetch(chemin, { method: methode, credentials: jeton ? 'omit' : 'same-origin', headers: h, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps, jeton });
  }
  async function ouvrir(page) {
    await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
    await vis().locator('h1').waitFor();
  }
  const dlg = () => p.locator('.dlg[role=dialog]');

  try {
    // 0. Connexion (la page de connexion pose le témoin de session).
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const cx = await api('POST', '/api/v1/auth/login', { username: 'admin', password: a.mdp });
    ok(cx.s === 200, 'connexion de l\'administrateur (' + cx.s + ')');

    // 1. Alertes : liste du hub, familles, acquittement relu, vues, filtres absents (moins de 11).
    await ouvrir('alertes.html');
    eq(await vis().locator('h1').innerText(), 'Alertes', 'alertes : titre');
    eq(await p.title(), 'RTKC Hub — Alertes', 'alertes : titre de l\'onglet (nom du hub)');
    const ligneSilence = vis().locator('section.c8 > div', { hasText: 'base:silent:ESSA' });
    ok(await ligneSilence.count() === 1, 'alertes : alerte du hub affichée (clé base:silent:ESSA)');
    ok(/Base muette/.test(await ligneSilence.innerText()), 'alertes : famille « Base muette »');
    ok(/ESSA · depuis 03:12/.test(await ligneSilence.innerText()), 'alertes : base et message du hub');
    ok(/Prévenu par : courriel, webhook \(échec\)/.test(await ligneSilence.innerText()), 'alertes : « Prévenu par » du hub, échec du webhook marqué');
    const envois = await api('GET', '/api/v1/alert-deliveries');
    ok(envois.s === 200 && envois.j.length === 2 && envois.j.every((x) => Object.keys(x).sort().join() === 'alert_id,at,channel,ok,owner,resolution'),
      'historique des envois du hub : deux envois, seulement le nom du canal');
    const disque = vis().locator('section.c8 > div', { hasText: 'essai:vigie:disque' });
    ok(/Disque à 81 %/.test(await disque.innerText()) && /serveur du hub/.test(await disque.innerText()), 'alertes : famille inconnue, message pour titre, « serveur du hub »');
    ok(/Prévenu par : —/.test(await disque.innerText()), 'alertes : « Prévenu par : — » sans envoi (état vide de la maquette)');
    const avant = await api('GET', '/api/v1/alerts?open=true&limit=2000');
    const nEnCours = avant.j.filter((x) => !x.acked_at).length;
    eq(await vis().locator('section.c8 h2 + span').innerText(), String(nEnCours), 'alertes : nombre en cours = hub');
    await ligneSilence.locator('button', { hasText: 'Acquitter' }).click();
    await vis().locator('.msg').waitFor();
    ok(/acquittée/i.test(await vis().locator('.msg').innerText()), 'acquitter : message');
    const apres = await api('GET', '/api/v1/alerts?open=true&limit=2000');
    const al = apres.j.find((x) => x.key === 'base:silent:ESSA');
    ok(al && al.acked_at && al.acked_by === 'admin', 'acquitter : relu dans le hub (acked_by admin)');
    ok(await vis().locator('section.c8 > div', { hasText: 'base:silent:ESSA' }).count() === 0, 'acquitter : l\'alerte quitte « En cours »');
    await vis().locator('.ph + div > a', { hasText: 'Acquittées' }).click();
    eq(await vis().locator('.ph + div > a[aria-current]').innerText().then((s) => s.replace(/\d+$/, '').trim()), 'Acquittées', 'vue « Acquittées » choisie');
    ok(/Acquittée par admin/.test(await vis().locator('section.c8 > div', { hasText: 'base:silent:ESSA' }).innerText()), 'vue « Acquittées » : acquittée par admin');
    await vis().locator('.ph + div > a', { hasText: 'Résolues' }).click();
    ok(await vis().locator('section.c8 > div', { hasText: 'fleet:signal_faible' }).count() === 1, 'vue « Résolues, 7 jours » : alerte résolue du hub');
    ok(await vis().locator('#al-niveau').count() === 0, 'filtres absents sous 11 alertes (comme la maquette)');

    // 2. Canaux de notification : fenêtre, enregistrement, relecture ; Échap ferme.
    await vis().locator('.ph button', { hasText: 'Réglages des notifications' }).click();
    await dlg().waitFor();
    eq(await p.evaluate(() => document.activeElement.id), 'al-courriel', 'canaux : curseur dans le premier champ');
    await p.keyboard.press('Escape');
    ok(await dlg().count() === 0, 'canaux : Échap ferme la fenêtre');
    // Telegram et webhook seuls : aucun mot de passe demandé (le courriel du compte ne change pas).
    const canauxHub = async () => (await api('GET', '/api/v1/me/channels')).j;
    const enregistrer = async () => {
      const rep = p.waitForResponse((r) => r.request().method() === 'PATCH' && new URL(r.url()).pathname === '/api/v1/me/channels');
      await dlg().locator('.pied button', { hasText: 'Enregistrer' }).click();
      return rep;
    };
    await vis().locator('.ph button', { hasText: 'Réglages des notifications' }).click();
    await dlg().waitFor();
    eq(await p.locator('input[type=password]').count(), 0, 'canaux : aucun champ de mot de passe à l\'ouverture');
    await p.fill('#al-telegram', 'groupe-avant');
    await p.fill('#al-webhook', 'http://127.0.0.1:9/avant');
    eq(await p.locator('input[type=password]').count(), 0, 'canaux : Telegram et webhook changés, toujours aucun champ de mot de passe');
    const rSeul = await enregistrer();
    ok(rSeul.status() === 200 && !('current_password' in rSeul.request().postDataJSON()), 'canaux : Telegram et webhook enregistrés sans mot de passe (' + rSeul.status() + ')');
    await dlg().waitFor({ state: 'detached' });
    let ch0 = await canauxHub();
    ok(ch0.email === null && ch0.telegram_chat_id === 'groupe-avant' && ch0.webhook_url === 'http://127.0.0.1:9/avant', 'canaux : Telegram et webhook relus dans le hub, courriel inchangé');
    // Courriel changé : le mot de passe actuel est demandé dans la fenêtre, seulement dans ce cas.
    await vis().locator('.ph button', { hasText: 'Réglages des notifications' }).click();
    await dlg().waitFor();
    await p.fill('#al-courriel', 'essai@exemple.invalid');
    await dlg().locator('#al-mdp').waitFor();
    eq(await dlg().locator('#al-mdp').evaluate((e) => [e.type, e.autocomplete, e.labels.length, e.labels[0].textContent, !!document.getElementById(e.getAttribute('aria-describedby'))].join('|')),
      'password|current-password|1|Mot de passe actuel|true', 'canaux : courriel changé, champ « Mot de passe actuel » (étiquette liée, aide reliée)');
    await p.fill('#al-courriel', '');
    eq(await dlg().locator('#al-mdp').count(), 0, 'canaux : courriel remis comme avant, le champ de mot de passe disparaît');
    await p.fill('#al-courriel', 'essai@exemple.invalid');
    await p.fill('#al-telegram', 'groupe-essai');
    await p.fill('#al-webhook', 'http://127.0.0.1:9/essai');
    await dlg().locator('.pied button', { hasText: 'Enregistrer' }).click();
    await dlg().locator('.msg').waitFor();
    ok(/Entrez votre mot de passe actuel/.test(await dlg().locator('.msg').innerText()), 'canaux : mot de passe vide, demandé dans la fenêtre');
    eq((await canauxHub()).email, null, 'canaux : sans mot de passe, courriel inchangé');
    await p.fill('#al-mdp', 'mauvais-mot-de-passe-1');
    const rFaux = await enregistrer();
    await dlg().locator('.msg', { hasText: 'Mot de passe incorrect.' }).waitFor();
    ch0 = await canauxHub();
    ok(rFaux.status() === 400 && ch0.email === null && ch0.telegram_chat_id === 'groupe-avant', 'canaux : mauvais mot de passe refusé par le hub (' + rFaux.status() + '), rien de changé');
    ok(await dlg().count() === 1 && await dlg().locator('#al-mdp').inputValue() === '', 'canaux : mauvais mot de passe, la fenêtre reste ouverte et le champ est vidé');
    const sansMdp = await api('PATCH', '/api/v1/me/channels', { email: 'voleur@exemple.invalid' });
    eq(sansMdp.s + ' ' + (await canauxHub()).email, '400 null', 'canaux : le hub refuse le courriel sans mot de passe (session seule)');
    await p.fill('#al-mdp', a.mdp);
    const rBon = await enregistrer();
    eq(rBon.status(), 200, 'canaux : courriel enregistré avec le bon mot de passe');
    await dlg().waitFor({ state: 'detached' });
    ok(await p.locator('input[type=password]').count() === 0 && !(await p.content()).includes(a.mdp), 'canaux : fenêtre fermée, plus de champ ni de mot de passe dans la page');
    await vis().locator('.msg').waitFor();
    const ch = await api('GET', '/api/v1/me/channels');
    ok(ch.j.email === 'essai@exemple.invalid' && ch.j.telegram_chat_id === 'groupe-essai' && ch.j.webhook_url === 'http://127.0.0.1:9/essai', 'canaux : relus dans le hub');
    const carte = await vis().locator('section.c4').innerText();
    ok(/essai@exemple\.invalid/.test(carte) && /groupe-essai/.test(carte) && /127\.0\.0\.1:9/.test(carte), 'canaux : carte relue');
    await vis().locator('.ph button', { hasText: 'Réglages des notifications' }).click();
    await dlg().waitFor();
    eq(await p.locator('input[type=password]').count(), 0, 'canaux : courriel déjà enregistré, aucun mot de passe redemandé');
    await p.fill('#al-webhook', 'ftp://faux');
    await dlg().locator('.pied button', { hasText: 'Enregistrer' }).click();
    await dlg().locator('.msg').waitFor();
    ok(/webhook/i.test(await dlg().locator('.msg').innerText()), 'canaux : refus du hub affiché dans la fenêtre');
    await dlg().locator('.pied button', { hasText: 'Annuler' }).click();
    ok(await dlg().count() === 0, 'canaux : Annuler ferme');

    // 3. Rapports : reçus sans jeton, regroupés, suivi enregistré et relu, export.
    for (let i = 0; i < 2; i++) {
      const r = await api('POST', '/api/v1/reports', { software: 'Essai Vigie', version: '1.0.' + i, level: 'error', code: 'E42', message: 'capteur absent', context: { essai: i } });
      ok(r.s === 200 || r.s === 201 || r.s === 202, 'rapport ' + (i + 1) + ' reçu par le hub (' + r.s + ')');
    }
    await ouvrir('rapports.html');
    eq(await vis().locator('h1').innerText(), 'Rapports d’erreur', 'rapports : titre');
    const tr = vis().locator('section.c12 tbody tr', { hasText: 'capteur absent' });
    ok(await tr.count() === 1, 'rapports : deux rapports, un groupe');
    const cel = await tr.locator('td').allInnerTexts();
    // Même émetteur dans la même heure : une ligne, compteur à 2, dernière version gardée (hub).
    eq(cel[0], 'Essai Vigie 1.0.1 : capteur absent', 'rapports : titre du groupe (logiciel, version, message)');
    eq(cel[1], 'Applications', 'rapports : origine (rapport sans jeton : application)');
    eq(cel[2], '2', 'rapports : nombre');
    await tr.locator('button', { hasText: 'Ouvrir' }).click();
    await dlg().waitFor();
    ok(/Versions\s*1\.0\.1/.test(await dlg().innerText()) && /E42/.test(await dlg().innerText()), 'rapports : version et code dans la fenêtre');
    await p.selectOption('#rp-dlg-suivi', 'acknowledged');
    await p.fill('#rp-dlg-note', 'vu en essai');
    const [tele] = await Promise.all([p.waitForEvent('download'), dlg().locator('.pied button', { hasText: 'Exporter' }).click()]);
    ok(/^rapports-hub-\d{12}\.json$/.test(tele.suggestedFilename()), 'export : nom du fichier (' + tele.suggestedFilename() + ')');
    const lot = JSON.parse(fs.readFileSync(await tele.path(), 'utf8'));
    ok(lot && typeof lot === 'object', 'export : JSON du hub');
    await dlg().locator('.pied button', { hasText: 'Enregistrer' }).click();
    await vis().locator('.msg').waitFor();
    const rp = await api('GET', '/api/v1/reports?since_h=168');
    const gr = rp.j.groups.find((g) => g.message === 'capteur absent');
    ok(gr && gr.status === 'acknowledged' && gr.note === 'vu en essai', 'suivi : relu dans le hub');
    await tr.locator('button').click();
    eq(await p.inputValue('#rp-dlg-suivi'), 'acknowledged', 'suivi : relu dans la fenêtre');
    eq(await p.inputValue('#rp-dlg-note'), 'vu en essai', 'note : relue dans la fenêtre');
    await p.keyboard.press('Escape');

    // 4. Assistant IA (Système) : compte IA créé, propositions envoyées avec son jeton, lues et refusées.
    const ag = await api('POST', '/api/v1/agents', { name: 'Agent d’essai', missions: 'veille du réseau', expires_days: 30 });
    ok(ag.s === 200 && /^ai1\./.test(ag.j.token), 'compte IA créé (jeton ai1)');
    for (const t of ['Vérifier ESSA', 'Relire la latence']) {
      const r = await api('POST', '/api/v1/agent/proposals', { kind: 'note', title: t, rationale: 'proposition d’essai' }, ag.j.token);
      ok(r.s === 200 || r.s === 201, 'proposition « ' + t + ' » reçue (' + r.s + ')');
    }
    // Comptes et propositions : dans le pli « Avancé : IA extérieures » de la page, ouvert par l'ancre.
    await ouvrir('agents.html#exterieures');
    eq(await vis().locator('h1').innerText(), 'Assistant IA', 'assistant : titre');
    const comptes = vis().locator('#exterieures');
    ok(/Agent d’essai\s*clé ai1\.\S+ · propose · ne décide pas/.test(await comptes.innerText()), 'agents : compte IA du hub');
    ok(/Propositions en attente\s*2/.test(await comptes.innerText()), 'agents : 2 propositions en attente');
    const interne = await vis().locator('section', { hasText: 'Surveillance automatique du hub' }).innerText();
    // Aucune base suivie sur ce hub : la page le dit ; « Aucun mode commun » demande au moins une base suivie (réponse remplacée).
    const flotte = (await api('GET', '/api/v1/fleet/agents')).j;
    eq(flotte.watched, 0, 'agent interne : aucune base suivie sur ce hub');
    ok(/Aucune base suivie : il n’y a rien à rapprocher/.test(interne) && !/Aucun mode commun/.test(interne), 'agent interne : sans base suivie, ne dit pas « Aucun mode commun »');
    await p.route('**/api/v1/fleet/agents', (q) => q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify({ ...flotte, watched: 3 }) }));
    await ouvrir('agents.html');
    ok(/Aucun mode commun\./.test(await vis().locator('section', { hasText: 'Surveillance automatique du hub' }).innerText()), 'agent interne : aucun mode commun en cours (3 bases suivies)');
    await p.unroute('**/api/v1/fleet/agents');
    await ouvrir('alertes.html');
    await ouvrir('agents.html#exterieures');
    ok(/mode commun sur le réseau : signal faible/.test(interne), 'agent interne : mode commun des 7 derniers jours (alerte fleet:)');
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) #ag-props [data-id]').length === 2, null, { timeout: 10000 }).catch(() => null);
    ok(await comptes.locator('[data-id]').count() === 2, 'propositions : 2 en attente dans la page');
    await comptes.locator('[data-id]', { hasText: 'Vérifier ESSA' }).getByRole('button', { name: 'Marquer comme lue' }).click();
    await comptes.locator('.msg').waitFor();
    await comptes.locator('[data-id]', { hasText: 'Relire la latence' }).getByRole('button', { name: 'Refuser' }).click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) #ag-props [data-id]').length === 0);
    const pr = await api('GET', '/api/v1/agent/proposals?limit=500');
    const st = Object.fromEntries(pr.j.proposals.map((x) => [x.title, x.status]));
    ok(st['Vérifier ESSA'] === 'noted' && st['Relire la latence'] === 'rejected', 'propositions : décisions relues dans le hub');
    await p.selectOption('#ag-filtre', '');
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) #ag-props [data-id]').length === 2);
    ok(/lue par admin/.test(await comptes.innerText()) && /refusée par admin/.test(await comptes.innerText()), 'propositions : décision et décideur affichés');
    await comptes.filter({ hasText: /Propositions en attente\s*0/ }).waitFor();
    ok(/Acceptées cette semaine\s*1/.test(await comptes.innerText()) && /Refusées cette semaine\s*1/.test(await comptes.innerText()),
      'agents : compteurs de la semaine relus');
    ok(await vis().locator('#ag-question').count() === 0, '« Demander à l’assistant » absent sans budget réglé ni demande');

    // 5. Statistiques : collectes éteintes puis allumées, périodes, export CSV.
    let co = await api('GET', '/api/v1/collectes');
    const dispo = co.j.collectes.find((c) => c.name === 'disponibilite');
    await ouvrir('statistiques.html');
    eq(await vis().locator('h1').innerText(), 'Statistiques', 'statistiques : titre');
    const pays = vis().locator('section.c5');
    if (!dispo.enabled) {
      ok(/Désactivé : historiques de disponibilité/.test(await pays.innerText()), 'disponibilité éteinte : état « Désactivé » de la maquette');
      eq(await pays.locator('a.va').getAttribute('href'), 'systeme-donnees.html', 'disponibilité éteinte : lien vers Système › Données');
      const r = await api('PUT', '/api/v1/collectes/disponibilite', { enabled: true });
      ok(r.s === 200, 'collecte « disponibilite » allumée par l\'API (' + r.s + ')');
    }
    co = await api('GET', '/api/v1/collectes');
    ok(co.j.collectes.find((c) => c.name === 'disponibilite').enabled === true, 'collecte relue allumée');
    await ouvrir('statistiques.html');
    ok(!/Désactivé/.test(await vis().locator('section.c5').innerText()), 'disponibilité allumée : plus d\'état « Désactivé »');
    ok(/Rien encore enregistré|%/.test(await vis().locator('section.c5').innerText()), 'disponibilité allumée : vide ou mesures');
    const kpis = await vis().locator('section.c12').first().innerText();
    ok(/Disponibilité du réseau/.test(kpis) && /Rovers différents/.test(kpis) && /Heures de corrections servies/.test(kpis) && /Données sorties/.test(kpis), 'chiffres clés : quatre');
    const pastilles = async () => (await vis().locator('.ph + div > a').allInnerTexts()).map((x) => x.trim());
    eq(await vis().locator('.ph + div > a[aria-current]').innerText(), '30 jours', 'période par défaut : 30 jours');
    let garde = await api('GET', '/api/v1/stats/retention');
    ok(garde.s === 200 && garde.j.days === 30 && garde.j.origin === 'environnement', 'durée gardée relue : 30 jours (RETENTION_DAYS)');
    eq((await pastilles()).join(' | '), '24 heures | 7 jours | 30 jours', 'périodes bornées par la durée gardée (30 jours) : pas de « 12 mois »');
    await vis().locator('.ph + div > a', { hasText: '24 heures' }).click();
    await vis().locator('.ph + div > a[aria-current]', { hasText: '24 heures' }).waitFor();
    ok(/pic de chaque heure/.test(await vis().locator('section.c7').innerText()), '24 heures : pic de chaque heure');
    ok(/24 heures/.test(await vis().locator('section.c12').first().innerText()), '24 heures : chiffres clés sur 24 heures');
    ok(/par heure/.test(await vis().locator('#st-trafic').innerText()), '24 heures : trafic par heure');
    await vis().locator('.ph + div > a', { hasText: '30 jours' }).click();
    await vis().locator('.ph + div > a[aria-current]', { hasText: '30 jours' }).waitFor();

    // 5 bis. Panneaux de l'ancienne page (écart voulu), avec les relevés posés dans la base.
    const reseau = await api('GET', '/api/v1/stats/network?hours=720');
    const tx = reseau.j.traffic.reduce((x, y) => x + Number(y.tx_bytes), 0);
    eq(tx, 6200000, 'trafic du hub : 6,2 Mo envoyés (relevés de l\'essai)');
    ok(/6,2\s*Mo/.test(await vis().locator('section.c12').first().innerText()), 'chiffres clés : données sorties = trafic du hub (6,2 Mo)');
    const trafic = vis().locator('#st-trafic');
    ok(await trafic.locator('svg[role=img] rect').count() >= 2, 'trafic par heure : colonnes envoyé et reçu dessinées');
    ok(/Envoyé aux clients/.test(await trafic.innerText()) && /Reçu des sources/.test(await trafic.innerText()), 'trafic par heure : légende');
    await trafic.locator('summary').click();
    ok(/2,6\s*Mo/.test(await trafic.locator('table').innerText()), 'trafic par heure : données horaires du hub dans le tableau');
    const top = vis().locator('#st-top');
    const rangs = await top.locator('tbody tr').allInnerTexts();
    ok(rangs.length === reseau.j.top_mountpoints.length && /ESSA/.test(rangs[0]) && /ESSB/.test(rangs[1]), 'points de montage les plus servis : ordre du hub (ESSA, ESSB)');
    ok(/80,6\s*%/.test(rangs[0]) && /5\s*Mo/.test(rangs[0]), 'points de montage les plus servis : 5 Mo, 80,6 % pour ESSA');
    const rs = await api('GET', '/api/v1/rovers/stats?days=30');
    const sess = vis().locator('#st-sessions');
    ok(rs.j.sessions === 4 && new RegExp('Sessions\\s*' + rs.j.sessions).test(await sess.innerText()), 'sessions des rovers : nombre du hub (4)');
    ok(/RTK fixe/.test(await sess.innerText()) && /Autonome/.test(await sess.innerText()), 'sessions des rovers : temps par qualité');
    const vbs = await api('GET', '/api/v1/vbs/stats?days=30');
    ok(new RegExp('VBS : ' + vbs.j.sessions + ' session').test(await sess.innerText()), 'ligne VBS : sessions du hub (' + vbs.j.sessions + ')');
    ok(/Statique \(levé, piquetage\)/.test(await vis().locator('#st-usage').innerText()) && /2 sessions/.test(await vis().locator('#st-usage').innerText()), 'répartition par usage : 2 sessions statiques');
    ok(/Essai-GNSS 1\.0/.test(await vis().locator('#st-logiciel').innerText()), 'répartition par logiciel : logiciel du hub');
    ok(/ESSA/.test(await vis().locator('#st-bases').innerText()) && /ESSB/.test(await vis().locator('#st-bases').innerText()), 'par base servie : ESSA et ESSB');
    ok(await vis().locator('#st-distance svg[role=img] rect').count() === 3, 'histogramme des distances : trois tranches non vides (3,2, 12,5 et 27 km)');
    ok(await vis().locator('#st-heures svg[role=img] rect').count() >= 1, 'histogramme des heures de début : dessiné');
    eq(rs.j.heatmap.length, 1, 'densité : une maille de 0,1° vue par 3 sessions dans le hub');
    const dens = vis().locator('#st-densite');
    // Carte de chaleur lue après le reste de la page (rovers/stats?part=heatmap) : attendue avant d'être comptée.
    await dens.locator('svg[role=img]').waitFor();
    eq(await dens.locator('svg[role=img] rect').count(), 1, 'grille de densité : une maille dessinée');
    ok(/1 mailles/.test(await dens.locator('svg[role=img]').getAttribute('aria-label')), 'grille de densité : nom accessible');
    await dens.locator('summary').click();
    ok(/48,1°/.test(await dens.locator('table').innerText()) && !/48,11/.test(await dens.innerText()), 'grille de densité : maille de 0,1°, jamais une position fine');

    // 5 ter. Durée gardée des statistiques (administrateur) : refus au-delà de 182, réglage relu.
    const carteG = vis().locator('#st-garde-carte');
    ok(/30 jours/.test(await carteG.innerText()) && /RETENTION_DAYS = 30/.test(await carteG.innerText()), 'durée gardée : 30 jours, venue du démarrage du hub');
    await p.fill('#st-garde', '183');
    await vis().locator('#st-garde-ok').click();
    ok(/de 7 à 182 jours/.test(await carteG.locator('.msg').innerText()), 'durée gardée : 183 refusé clairement');
    garde = await api('GET', '/api/v1/stats/retention');
    ok(garde.j.days === 30 && garde.j.setting_days === null, 'durée gardée : rien d\'enregistré après le refus');
    const refus = await api('PUT', '/api/v1/stats/retention', { days: 183 });
    ok(refus.s === 400 && /182/.test(refus.j.error), 'hub : 183 refusé (400)');
    await p.fill('#st-garde', '182');
    await vis().locator('#st-garde-ok').click();
    await vis().locator('#st-garde-carte .msg', { hasText: '182 jours' }).waitFor();
    garde = await api('GET', '/api/v1/stats/retention');
    ok(garde.j.days === 182 && garde.j.setting_days === 182 && garde.j.origin === 'reglage', 'durée gardée : 182 relu dans le hub');
    await vis().locator('.ph + div > a', { hasText: '6 mois' }).waitFor();
    eq((await pastilles()).join(' | '), '24 heures | 7 jours | 30 jours | 6 mois', 'périodes : « 6 mois » pour 182 jours');
    await vis().locator('.ph + div > a', { hasText: '6 mois' }).click();
    await vis().locator('.ph + div > a[aria-current]', { hasText: '6 mois' }).waitFor();
    ok(/6 mois/.test(await vis().locator('section.c12').first().innerText()), '6 mois : chiffres clés sur 6 mois');
    ok(/6,2\s*Mo/.test(await vis().locator('section.c12').first().innerText()), '6 mois : données sorties lues dans l\'export du hub');
    ok(/par tranche de 7 jours/.test(await vis().locator('#st-trafic').innerText()), '6 mois : trafic par tranche de 7 jours');
    ok(/ESSA/.test(await vis().locator('#st-top').innerText()), '6 mois : points de montage lus dans l\'export du hub');
    await p.fill('#st-garde', '90');
    await vis().locator('#st-garde-ok').click();
    await vis().locator('#st-garde-carte .msg', { hasText: '90 jours' }).waitFor();
    await vis().locator('.ph + div > a', { hasText: '90 jours' }).waitFor();
    eq((await pastilles()).join(' | '), '24 heures | 7 jours | 30 jours | 90 jours', 'périodes : nombre de jours réel (90 jours)');
    // Historique des envois d'alerte : 90 jours par défaut, refus au-delà de 182, réglage relu.
    let env = await api('GET', '/api/v1/alert-deliveries/settings');
    ok(env.s === 200 && env.j.days === 90 && env.j.origin === 'defaut', 'historique des envois : 90 jours par défaut');
    ok(/90 jours/.test(await carteG.innerText()) && /jamais l’adresse ni le contenu/.test(await carteG.innerText()), 'historique des envois : durée et RGPD dits');
    await p.fill('#st-envois', '200');
    await vis().locator('#st-envois-ok').click();
    ok(/de 1 à 182 jours/.test(await vis().locator('#st-garde-carte').innerText()), 'historique des envois : 200 refusé clairement');
    env = await api('GET', '/api/v1/alert-deliveries/settings');
    ok(env.j.setting_days === null, 'historique des envois : rien d\'enregistré après le refus');
    await p.fill('#st-envois', '45');
    await vis().locator('#st-envois-ok').click();
    await vis().locator('#st-garde-carte .msg', { hasText: '45 jours' }).waitFor();
    env = await api('GET', '/api/v1/alert-deliveries/settings');
    ok(env.j.days === 45 && env.j.origin === 'reglage', 'historique des envois : 45 jours relus dans le hub');
    await vis().locator('.ph + div > a', { hasText: '7 jours' }).click();
    const [csv] = await Promise.all([p.waitForEvent('download'), vis().locator('.ph button', { hasText: 'Exporter en CSV' }).click()]);
    eq(csv.suggestedFilename(), 'trafic.csv', 'export CSV : fichier du hub');
    ok(fs.readFileSync(await csv.path(), 'utf8').length > 0, 'export CSV : contenu');

    // 6. Anglais, puis téléphone (360 px) : ligne de rapport ouverte au clavier.
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await ouvrir('statistiques.html');
    eq(await vis().locator('h1').innerText(), 'Statistics', 'anglais : statistiques');
    ok(/Most served mountpoints/.test(await vis().locator('#st-top').innerText()) && /Retention periods/.test(await vis().locator('#st-garde-carte').innerText()) && /Alert delivery history/.test(await vis().locator('#st-garde-carte').innerText()),
      'anglais : panneaux ajoutés et réglage traduits');
    ok(/90 days/.test(await vis().locator('.ph + div').innerText()), 'anglais : période « 90 days »');
    await ouvrir('alertes.html');
    eq(await vis().locator('h1').innerText(), 'Alerts', 'anglais : alertes');
    ok(/Alert messages stay in French/.test(await vis().locator('section.c4').innerText()), 'anglais : messages des alertes en français, dit');
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
    await p.setViewportSize({ width: 360, height: 800 });
    await ouvrir('rapports.html');
    const ligne = vis().locator('section.c12 > div[role=button]', { hasText: 'capteur absent' });
    ok(await ligne.count() === 1, 'téléphone : liste de la maquette');
    await ligne.focus();
    await p.keyboard.press('Enter');
    await dlg().waitFor();
    ok(/capteur absent/.test(await dlg().locator('h2').innerText()), 'téléphone : groupe ouvert au clavier');
    await p.keyboard.press('Escape');
    await p.setViewportSize({ width: 1440, height: 900 });

    // 7. Opérateur (pas administrateur) : la page Statistiques s'affiche sans « Durées gardées ».
    const op = await api('POST', '/api/v1/users', { username: 'operateur.vigie', password: 'Essai-operateur-vigie-2026', role: 'operator' });
    ok(op.s === 200, 'opérateur : compte créé (' + op.s + ')');
    const cxo = await api('POST', '/api/v1/auth/login', { username: 'operateur.vigie', password: 'Essai-operateur-vigie-2026' });
    ok(cxo.s === 200, 'opérateur : connexion (' + cxo.s + ')');
    await ouvrir('statistiques.html');
    await vis().locator('#st-trafic').waitFor();
    ok(await vis().locator('#st-garde-carte').count() === 0 && await vis().locator('#st-garde').count() === 0 && await vis().locator('#st-envois').count() === 0,
      'opérateur : formulaire « Durées gardées » absent');
    ok(/90 jours/.test(await vis().locator('.ph + div').innerText()), 'opérateur : périodes lues (90 jours gardés)');
    const refusOp = await api('PUT', '/api/v1/stats/retention', { days: 30 });
    ok(refusOp.s === 403, 'opérateur : réglage refusé par le hub (' + refusOp.s + ')');

    ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.join(' | ') : ''));
    console.log('test-hub-vigie-alertes : ' + n + ' vérifications, OK');
  } catch (e) {
    console.error('ÉCHEC ' + (e && e.message ? e.message : e));
    if (violations.length) console.error('violations : ' + violations.join(' | '));
    process.exitCode = 1;
  } finally {
    await nav.close();
  }
})();
