// SPDX-License-Identifier: AGPL-3.0-or-later
// Boutons des pages Vigie reliés par systeme-commun.js (S.relier) : un clic sur un bouton doit
// déclencher SA propre action, jamais celle d'un autre bouton, quel que soit l'état de la page (demande
// en attente, casters publics, listes non vides, hub muet avec son bandeau « Réessayer »…).
// Lancé par c/rtkc-hub/tools/essai_vigie_ui.py (groupe « boutons ») contre le vrai hub C sur une
// base jetable (127.0.0.1 seulement). Toute écriture de la page (POST, PUT, PATCH, DELETE sous /api/)
// est interceptée, notée (méthode, route, corps) et refusée sans atteindre le hub : l'état du hub ne
// change pas d'un clic à l'autre, et aucune demande réelle n'est jamais enregistrée.
// Pour chaque bouton visible de <main> : page rechargée, clic, puis relevé de ce qui s'est passé
// (écriture interceptée, fenêtre ouverte et son titre) ; si une fenêtre s'ouvre, son bouton principal
// (le dernier) est cliqué et l'écriture qu'il demande est relevée aussi. Le relevé est comparé à
// l'action attendue pour le libellé du bouton (ATTENDU).
// Usage : node scripts/test-hub-vigie-boutons.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         --jeton-agent JETON [--explorer 1] (relevé seul, sans comparaison) [--sauvegarde-seule 1]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a['jeton-agent'] || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-boutons.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --jeton-agent JETON');
    process.exit(2);
  }
  return a;
}

const ECHECS = [];
let n = 0;
function ok(cond, quoi) {
  n++;
  if (cond) { console.log('ok    ' + quoi); } else { console.log('ÉCHEC ' + quoi); ECHECS.push(quoi); }
}

const PAGES = ['mises-a-jour.html', 'sauvegarde.html', 'serveur.html', 'pages-publiques.html', 'appairages.html', 'appairages.html#auto', 'appairages.html#decisions', 'appairages.html#liees', 'appairages.html#invitations', 'casters-publics.html', 'comptes.html', 'comptes.html#roles', 'agents.html#exterieures', 'comptes.html#appareils', 'decipede.html', 'disques.html',
  'dns-repartition.html', 'ginan.html', 'secours.html', 'secours.html#etat', 'systeme-donnees.html', 'textes-legaux.html', 'meteo.html'];

// Action attendue pour chaque bouton : scripts/test-hub-vigie-boutons-attendu.cjs.
const ATTENDU = require('./test-hub-vigie-boutons-attendu.cjs');
const INTERCEPTEE = /écriture interceptée par l'essai/;

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const explorer = !!a.explorer;
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', timezoneId: 'UTC', acceptDownloads: false });
  let ecrits = [], intercepter = false, muet = false;
  await ctx.route('**/*', async (r) => {
    const u = new URL(r.request().url()), m = r.request().method();
    if (u.hostname !== '127.0.0.1') { return r.abort(); }
    if (intercepter && u.pathname.startsWith('/api/') && m !== 'GET' && m !== 'HEAD') {
      let corps = null;
      try { corps = r.request().postDataJSON(); } catch (e) { corps = r.request().postData(); }
      ecrits.push({ m, chemin: u.pathname, corps });
      return r.fulfill({ status: 409, contentType: 'application/json', body: JSON.stringify({ error: 'écriture interceptée par l\'essai', code: 'essai' }) });
    }
    // Hub muet : le frontal répond 503 sans corps du hub (comme pendant un redémarrage du hub).
    if (muet && u.pathname.startsWith('/api/')) { return r.fulfill({ status: 503, body: '' }); }
    return r.continue();
  });
  const p = await ctx.newPage();
  // Horloge de la page pilotée par l'essai : la relecture périodique (et donc le passage en « hub muet »)
  // n'arrive que quand l'essai avance l'horloge.
  await p.clock.install();
  const erreurs = [];
  p.on('pageerror', (e) => erreurs.push(e.message));
  p.on('console', (m) => { if (m.type() === 'error' && !/409|503|Failed to load resource/.test(m.text())) erreurs.push(m.text()); });
  p.on('dialog', (d) => d.dismiss());
  async function api(methode, chemin, corps, entetes) {
    return p.evaluate(async ({ methode, chemin, corps, entetes }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: Object.assign({ 'content-type': 'application/json' }, entetes || {}), body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps, entetes });
  }

  await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
  let r = await api('POST', '/api/v1/auth/login', { username: 'admin', password: a.mdp });
  ok(r.s === 200, 'connexion de « admin » (' + r.s + ')');

  // ---- états réalistes, posés par l'API du hub (aucune action réelle : rien ne lit ces demandes) ----
  // Relevé de l'agent de la machine : paquets à mettre à jour, hub en retard, dernière action avec
  // son compte rendu (boutons « Mettre à jour le système », « Installer… », « Voir le compte rendu »).
  const seconde = () => new Date().toISOString().replace(/\.\d+Z$/, 'Z');
  const releve = {
    cpu_pct: 12.5, load_1: 0.4, temp_c: 48.2, mem_used_pct: 37, swap_used_pct: 1, disk_used_pct: 55, net_rx_bps: 12000, net_tx_bps: 34000, throttled: false,
    data: { disks: [{ mount: '/', device: '/dev/sda1', fs: 'ext4', total_bytes: 500000000000, free_bytes: 225000000000, used_pct: 55 }],
      ifaces: [{ name: 'eth0', state: 'up', rx_bytes: 1000, tx_bytes: 2000, rx_errors: 0, tx_errors: 0, rx_dropped: 0 }],
      containers: [{ name: 'hub-essai-1', service: 'service-essai', image: 'image-essai', state: 'running', health: 'healthy', cpu_pct: 3.2, mem_bytes: 120000000, restarts: 0, image_version: null }],
      uptime_s: 200000, clock: { synchronized: true, state: 'ok', maxerror_ms: 12, esterror_ms: 0.25, offset_ms: 0.1, reason: 'kernel_ntp_status' } },
    inventory: { hostname: 'essai', os: 'Debian 12', kernel: '6.1', model: 'Machine d’essai', cpus: 4, mem_total_bytes: 8000000000, docker: '27.1', hub_version: '0.1.0', arch: 'aarch64' },
    updates: { apt_count: 12, reboot_required: true, hub_rev: 'abc1234', hub_branch: 'main', hub_behind: 3,
      // Version publiée du hub, annoncée à tous (gravité déclarée) : bouton « Mettre à jour » et bandeau.
      hub_releases: { v: 1, tried_at: seconde(), checked_at: seconde(), ok: true, ignored: 0, unfinished: false, installed_tag: 'v9.0.0',
        items: [{ tag: 'v9.0.1', published_at: '2026-01-01T10:00:00Z', severity: 'securite', fr: 'Essai.', en: 'Test.', rollout: [[0, 100]], suspended: false, state: 'disponible' }] } },
    last_action: { action: 'upgrade', started_at: '2026-01-01T10:00:50Z', finished_at: '2026-01-01T10:02:30Z', ok: true, output: 'sortie-essai : 3 paquets mis à jour' }
  };
  // Le hub dit un relevé périmé après 120 s et retire alors « Nettoyer… » et « Redémarrer… » : l'essai
  // dure plus longtemps, il renvoie donc le relevé comme le fait l'agent de la machine.
  let releveA = 0;
  const envoyerReleve = () => {
    releveA = Date.now();
    return fetch(HUB + '/api/v1/host/report', { method: 'POST', headers: { 'content-type': 'application/json', 'x-host-token': a['jeton-agent'] }, body: JSON.stringify(releve) });
  };
  const r0 = await envoyerReleve();
  ok(r0.status === 200 || r0.status === 204, 'relevé de la machine accepté : paquets à mettre à jour, hub en retard, dernière action (' + r0.status + ')');
  // Caster public (fenêtre de ses bases, avec ses demandes) et accès DNS.
  r = await api('POST', '/api/v1/public-casters', { domain: 'caster.essai.invalid', plain_port: 2101, tls_port: 443, contact_email: 'essai@essai.invalid' });
  console.log('caster public : ' + r.s + ' ' + JSON.stringify(r.j));
  // Compte de plus (listes de comptes non vides, boutons par ligne).
  r = await api('POST', '/api/v1/users', { username: 'opessai', password: 'MotDePasseOperateurFactice-0001', role: 'operator' });
  console.log('compte opessai : ' + r.s + ' ' + JSON.stringify(r.j));
  // Deuxième session de « admin » : l'onglet « Appareils connectés » a un bouton par autre appareil.
  const autre = await fetch(HUB + '/api/v1/auth/login', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: 'admin', password: a.mdp }) });
  ok(autre.status === 200, 'deuxième appareil de « admin » (' + autre.status + ')');
  // Compte IA et sa proposition : révoquer, accepter et refuser sont essayés aussi.
  r = await api('POST', '/api/v1/agents', { name: 'iaessai', missions: '', expires_days: 2 });
  ok(r.s === 200 || r.s === 201, 'compte IA créé (' + r.s + ')');
  const depot = await fetch(HUB + '/api/v1/agent/proposals', { method: 'POST', headers: { 'content-type': 'application/json', authorization: 'Bearer ' + r.j.token }, body: JSON.stringify({ kind: 'note', title: 'Note d’essai', rationale: 'essai des boutons' }) });
  ok(depot.status === 200 || depot.status === 201, 'proposition du compte IA déposée (' + depot.status + ')');
  r = await api('POST', '/api/v1/dns-credentials', { provider: 'cloudflare', zone: 'essai.invalid', credentials: { api_token: 'jeton-factice-essai' } });
  console.log('accès DNS : ' + r.s + ' ' + JSON.stringify(r.j));

  const V = () => p.locator('[data-lang]:not([hidden])');
  async function ouvrir(page, enMuet) {
    muet = false;
    if (Date.now() - releveA > 30000) {
      const rr = await envoyerReleve();
      if (!rr.ok) { ok(false, 'relevé de la machine renvoyé (' + rr.status + ')'); }
    }
    // Seul « #etat » change après secours.html : sans page vide entre les deux, rien n'est rechargé et le
    // bandeau « hub muet » du passage précédent resterait affiché.
    if (page.includes('#')) { await p.goto('about:blank'); }
    await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
    await V().locator('main h1').first().waitFor({ timeout: 15000 });
    // Volet « Avancé » (code en développement) ouvert : ses boutons sont essayés comme les autres.
    for (const v of await V().locator('main details[data-avance]:not([open]) > summary').all()) { await v.click(); }
    if (page === 'pages-publiques.html' || page === 'ginan.html') {
      const volet = V().locator(page === 'ginan.html' ? '#gn-budget' : '#pp-avance');
      if (!await volet.evaluate((d) => d.open)) { await volet.locator('summary').click(); }
    }
    if (enMuet) {
      // Hub muet après un premier chargement : relecture suivante en 503 → bandeau « Réessayer ».
      muet = true;
      // Plus long que la plus longue période de relecture des pages (textes légaux : 600 s).
      await p.clock.runFor(601000);
      await V().locator('main .offbar').waitFor({ timeout: 15000 });
    }
  }
  async function boutons() {
    return V().locator('main button:visible').evaluateAll((bs) => bs.map((b) => (b.getAttribute('aria-label') || b.textContent || '').replace(/\s+/g, ' ').trim()));
  }
  async function relever(page, enMuet, i) {
    await ouvrir(page, enMuet);
    if (page === 'pages-publiques.html') { await p.fill('#pp-0', 'Titre de contrôle'); }
    const avant = await V().locator('main .msg').allTextContents();
    ecrits = [];
    intercepter = true;
    const b = V().locator('main button:visible').nth(i);
    const nom = ((await b.getAttribute('aria-label')) || (await b.textContent()) || '').replace(/\s+/g, ' ').trim();
    const mesure = await b.getAttribute('data-m'), cle = await b.getAttribute('data-cle');
    const on = await b.getAttribute('aria-checked');
    const inactif = await b.isDisabled();
    if (page === 'ginan.html' && nom === 'Enregistrer') {
      await p.fill('#f175486', '2');
      await p.fill('#f520351', '4');
    }
    if (!inactif) { await b.click({ timeout: 5000 }); }
    await p.clock.runFor(200);
    await p.waitForTimeout(400);
    const msg = (await V().locator('main .msg').allTextContents()).filter((t) => !avant.includes(t)).join(' | ').replace(/\s+/g, ' ').trim();
    const res = { nom, inactif, mesure, cle, on, ecrits: ecrits.slice(), dlg: null, ecritsDlg: [], msg, h2: ((await V().locator('main section h2').first().textContent().catch(() => '')) || '').trim() };
    const d = p.locator('.voile .dlg');
    if (await d.count()) {
      res.dlg = ((await d.locator('h2').first().textContent()) || '').trim();
      ecrits = [];
      const pied = d.locator('.pied button');
      const nb = await pied.count();
      if (nb > 1) { await pied.nth(nb - 1).click({ timeout: 3000 }).catch(() => null); await p.waitForTimeout(400); }
      res.ecritsDlg = ecrits.slice();
      res.dansDlg = (await d.locator('.msg').allTextContents()).join(' | ').replace(/\s+/g, ' ').trim();
    }
    intercepter = false;
    return res;
  }
  const decrire = (e) => e.m + ' ' + e.chemin + (e.corps && typeof e.corps === 'object' && e.corps.action ? ' {action:' + e.corps.action + '}' : '');

  async function passer(page, etat, enMuet) {
    let noms;
    try { await ouvrir(page, enMuet); noms = await boutons(); } catch (e) { ok(false, page + ' (' + etat + ') : page chargée (' + e.message + ')'); return; }
    if (page === 'sauvegarde.html') {
      for (const nom of Object.keys(ATTENDU[page])) {
        ok(noms.filter((n) => n === nom).length === 1, page + ' (' + etat + ') : bouton présent une fois « ' + nom + ' »');
      }
    }
    ok(await V().locator('[data-vr], [data-sw]').count() === 0, page + ' (' + etat + ') : aucune marque de liaison laissée dans la page (balisage des maquettes)');
    console.log('\n== ' + page + ' (' + etat + ') : ' + noms.length + ' boutons : ' + JSON.stringify(noms));
    for (let i = 0; i < noms.length; i++) {
      const res = await relever(page, enMuet, i);
      const vu = [res.dlg !== null ? 'fenêtre « ' + res.dlg + ' »' + (res.ecritsDlg.length ? ' → ' + res.ecritsDlg.map(decrire).join(', ') : '') + (res.dansDlg ? ', message « ' + res.dansDlg + ' »' : '') : '',
        res.ecrits.map(decrire).join(', '), res.msg ? 'message « ' + res.msg + ' »' : ''].filter(Boolean).join(' ; ') || 'rien';
      if (explorer) { console.log('  [' + i + '] « ' + res.nom + ' » → ' + vu + ' [h2 ' + res.h2 + ']'); continue; }
      // Le bandeau « hub muet » a son propre bouton (relire), sans action de la page.
      // Libellés répétés (« Enregistrer », « Accepter »…) : « libellé#rang » (1, 2…), dans l'ordre de la page.
      const rang = noms.slice(0, i).filter((x) => x === res.nom).length + 1;
      const A = ATTENDU[page] || {};
      let att = res.nom === 'Réessayer' && enMuet ? { rien: true } : A[res.nom + '#' + rang] || A[res.nom];
      if (page === 'textes-legaux.html' && res.nom === 'Publier') {
        // Le motif est visible dès l’ouverture. Aucun envoi, même si le hub reste muet.
        ok(res.inactif && !res.ecrits.length && !res.ecritsDlg.length, 'textes légaux : aucun envoi tant que des cases manquent');
        res.msg = await V().locator('#tl-raison .msg').innerText();
      }
      if (page === 'ginan.html' && res.nom === 'Mêler au combiné (poids 1)') {
        ok(res.inactif, 'Ginan : mélange interdit sans qualification');
        att = { rien: true };
      }
      if (page === 'ginan.html' && res.nom === 'Voir les 2 bases') {
        ok(await V().locator('#gn-ecartees').isVisible(), 'Ginan : ouverture de la liste des deux bases écartées');
        att = { rien: true };
      }
      if (page === 'serveur.html' && etat.startsWith('demande en attente') && ['Redémarrer…','Nettoyer…'].includes(res.nom)) {
        ok(res.inactif, 'serveur : demande en attente, ' + res.nom + ' indisponible');
        att = { rien: true };
      }
      if (page === 'serveur.html' && res.mesure && ['cpu', 'mem', 'disk', 'temp'].includes(res.mesure)) {
        const tuile = V().locator('.me.m-' + res.mesure);
        const detail = V().locator('.med.m-' + res.mesure);
        ok(await tuile.getAttribute('aria-expanded') === 'true' && await detail.isVisible() &&
          (await detail.getAttribute('aria-label')) === (await tuile.locator('.mh').innerText()).trim(),
        'serveur : la tuile ' + res.mesure + ' ouvre son détail');
        att = { rien: true };
      }
      if (page === 'pages-publiques.html' && res.cle) {
        const points = res.cle === 'points', cle = points ? 'enabled' : res.cle;
        att = { req: points ? /^PUT \/api\/v1\/public-status\/settings$/ : /^PUT \/api\/v1\/public-pages\/settings$/,
          corps: (c) => c && Object.keys(c).length === 1 && c[cle] === (res.on === 'false') };
        if (cle === 'pages_publiques.rover' && res.on === 'true') { att.dlg = /^Éteindre l’application des rovers \?$/; }
        ok(await V().locator('main button:visible').nth(i).getAttribute('aria-checked') === res.on, 'pages : valeur conservée après le refus pour ' + cle);
      }
      if (att && enMuet && att.muet) { att = att.muet; }
      if (!att) { ok(false, page + ' (' + etat + ') : « ' + res.nom + ' » a une action attendue connue (vu : ' + vu + ')'); continue; }
      const tous = res.ecrits.concat(res.ecritsDlg);
      let bon = true;
      if (att.dlg) { bon = res.dlg !== null && att.dlg.test(res.dlg); } else { bon = res.dlg === null; }
      if (page === 'sauvegarde.html' && att.req) { bon = bon && tous.length === 1; }
      if (att.req) { bon = bon && tous.length > 0 && tous.every((e) => att.req.test(e.m + ' ' + e.chemin) && (!att.corps || att.corps(e.corps))); } else { bon = bon && tous.length === 0; }
      if (att.msg) { bon = bon && att.msg.test(res.msg); } else if (att.rien) { bon = bon && !res.msg; }
      if (att.dansDlg) { bon = bon && att.dansDlg.test(res.dansDlg || ''); }
      if (att.inactif) { bon = bon && res.inactif; }
      if (att.h2) { bon = bon && att.h2.test(res.h2); }
      ok(bon, page + ' (' + etat + ') : « ' + res.nom + ' » → ' + vu);
    }
  }
  const sauvegardeSeule = a['sauvegarde-seule'] === '1';
  for (const page of (sauvegardeSeule ? ['sauvegarde.html'] : PAGES)) {
    await passer(page, 'normal', false);
    await passer(page, 'hub muet', true);
  }
  if (sauvegardeSeule) { return terminer(); }
  // Demande en attente à l'agent de la machine (bouton « Annuler la demande ») : posée par l'API, jamais lue
  // par un agent ici.
  muet = false;
  r = await api('POST', '/api/v1/host/request', { action: 'prune' });
  ok(r.s === 200, 'demande en attente posée (nettoyage, ' + r.s + ')');
  for (const page of ['mises-a-jour.html', 'serveur.html']) {
    await passer(page, 'demande en attente', false);
    await passer(page, 'demande en attente, hub muet', true);
  }
  muet = false;
  r = await api('DELETE', '/api/v1/host/request');
  ok(r.s === 200, 'demande en attente retirée (' + r.s + ')');

  // La confirmation d'une installation s'ouvre sur « Annuler » : Entrée, Espace ou un double clic juste
  // après le clic n'envoient rien ; la question dit ce qui va se passer.
  for (const page of ['mises-a-jour.html', 'serveur.html']) {
    for (const touche of ['Enter', ' ', 'dblclick']) {
      await ouvrir(page, false);
      ecrits = []; intercepter = true;
      if (page === 'serveur.html') {
        const lien = V().locator('.aut a[href="mises-a-jour.html"]');
        await lien.click();
        await p.waitForURL(/\/vigie\/mises-a-jour\.html$/);
      }
      const b = V().locator('main button:visible', { hasText: 'Mettre à jour le système' }).first();
      let titre = null;
      if (touche === 'dblclick') { await b.dblclick(); } else {
        await b.click();
        titre = ((await p.locator('.voile .dlg h2').first().textContent().catch(() => '')) || '');
        ok(await p.locator('.voile .dlg .pied button', { hasText: 'Annuler' }).evaluate((x) => x === document.activeElement).catch(() => false),
          page + ' : la confirmation s\'ouvre sur « Annuler »');
        await p.keyboard.press(touche);
      }
      await p.waitForTimeout(400);
      intercepter = false;
      ok(ecrits.length === 0, page + ' : « Mettre à jour le système » puis ' + (touche === 'dblclick' ? 'double clic' : touche === ' ' ? 'Espace' : 'Entrée') +
        ' n\'envoie rien (' + ecrits.map(decrire).join(', ') + ')');
      if (titre !== null) { ok(titre === 'Installer les mises à jour du système maintenant ?', page + ' : question de confirmation explicite (« ' + titre + ' »)'); }
    }
  }

  // Un bouton pour trois champs : vérifier chaque destinataire indépendamment.
  for (const [id, chemin, cle] of [['pp-0', 'branding/name', 'name'], ['pp-1', 'branding', 'tagline'], ['pp-exploitant', 'public-pages/operator', 'name']]) {
    await ouvrir('pages-publiques.html', false);
    await p.fill('#' + id, 'Essai ' + id);
    ecrits = []; intercepter = true;
    const fin = p.waitForResponse((r) => r.request().method() === 'PUT' && r.url().endsWith('/api/v1/' + chemin));
    await V().getByRole('button', { name: 'Enregistrer', exact: true }).click();
    await fin;
    ok(ecrits.length === 1 && ecrits[0].corps[cle] === 'Essai ' + id, 'pages : ' + id + ' seul réglage envoyé à ' + chemin);
    intercepter = false;
  }
  muet = false;
  // Interrupteurs de Système › Données : un clic envoie tout de suite UN réglage, le sien, avec la valeur
  // contraire. Écriture interceptée (refusée) : aucun interrupteur ne montre une valeur que le hub n'a pas.
  const envoyes = new Set();
  await ouvrir('systeme-donnees.html', false);
  const sw = V().locator('main [role="switch"]');
  const nsw = await sw.count();
  ok(nsw > 0, 'données : ' + nsw + ' interrupteurs');
  // Les réglages météo n'ont qu'un endroit : leurs interrupteurs sont essayés plus haut, dans meteo.html.
  ok(await sw.evaluateAll((l) => l.every((e) => !/SINEX|EPN|ROTI|Kp|Open-Meteo/.test(e.getAttribute('aria-label')))), 'données : aucun interrupteur météo');
  const etats = () => sw.evaluateAll((l) => l.map((e) => e.getAttribute('aria-label') + '=' + e.getAttribute('aria-checked')));
  for (let i = 0; i < nsw; i++) {
    await ouvrir('systeme-donnees.html', false);
    ecrits = []; intercepter = true;
    const e0 = await etats();
    await sw.nth(i).click();
    await p.clock.runFor(200);
    await p.waitForTimeout(200);
    // Garder le contrôle de l'envoi immédiat. La réponse 409 arrive indépendamment
    // du temps simulé : attendre son affichage sans accorder de délai au départ du PUT.
    const immediats = ecrits.length;
    if (immediats === 1) {
      await V().locator('main .reg .msg').filter({ hasText: INTERCEPTEE })
        .first().waitFor({ state: 'visible', timeout: 3000 }).catch(() => {});
    }
    const e1 = await etats();
    const changes = e0.map((v, k) => (v.split('=').pop() !== e1[k].split('=').pop() ? k : -1)).filter((k) => k >= 0);
    const msg = (await V().locator('main .reg .msg').allTextContents()).join(' | ');
    intercepter = false;
    const ec = ecrits[0] || { corps: {} }, cle = ec.chemin + ' ' + JSON.stringify(ec.corps);
    ok(immediats === 1 && ecrits.length === 1 && ec.m === 'PUT' && changes.length === 0 && INTERCEPTEE.test(msg) && !envoyes.has(cle),
      'données : clic sur l\'interrupteur ' + i + ' (' + e0[i] + ') : son réglage seul est envoyé tout de suite (' + ecrits.map(decrire).join(', ') + '), refus dit, valeur du hub gardée (' + changes.join(',') + ' ; ' + msg + ')');
    envoyes.add(cle);
  }
  return terminer();

  async function terminer() {
    ok(erreurs.length === 0, 'aucune erreur de script (' + erreurs.slice(0, 5).join(' | ') + ')');
    await nav.close();
    console.log('\n' + n + ' vérifications, ' + ECHECS.length + ' échec(s)');
    process.exit(ECHECS.length ? 1 : 0);
  }
})().catch((e) => { console.error(e); process.exit(1); });
