// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Appairages » de l'interface Vigie (/vigie/appairages.html), dans Chromium, contre le vrai hub C
// lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute
// autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise.
// Les demandes d'appairage sont posées en base par essai_vigie_ui.py (une vraie Station les ouvre en
// HTTPS avec des requêtes signées, jamais simulées ici) ; tout le reste passe par l'API du hub, et
// chaque effet est relu par l'API :
//   cartes des demandes (nom, base proposée, récepteurs, position approchée, adresse, logiciel), code
//   jamais montré ; accepter (code vide, code faux refusé par le hub, bon code, un nom par récepteur,
//   base créée) ; refuser avec un motif ; décisions des 24 h et annulation d'une validation
//   automatique ; réglage de la validation automatique (zone incomplète refusée, enregistrement
//   relu) ; invitations du parc (lot invalide refusé avant envoi, import, pages, révocation) ;
//   droits (opérateur : réglage en lecture seule ; lecteur : réservé) ; anglais ; téléphone (360 px).
// Usage : node scripts/test-hub-vigie-appairages.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
let chromium, devices;
try { ({ chromium, devices } = require('playwright')); } catch { ({ chromium, devices } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const crypto = require('crypto');
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-appairages.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}

let n = 0;
let violations = [];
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

// Lot public d'invitations, tel que l'attend POST /api/v1/station-invitations (id, entries[id, station_id, mountpoint, secret_sha256, scopes, expires_at]).
function lotInvitations(id, nb, debut) {
  const exp = new Date(Date.now() + 3 * 86400000).toISOString();
  const entries = [];
  for (let i = 0; i < nb; i++) {
    const k = String(debut + i).padStart(3, '0');
    entries.push({ id: 'inv-' + id + '-' + k, station_id: 'st-' + id + '-' + k, mountpoint: 'ESSC1', secret_sha256: crypto.createHash('sha256').update('secret-' + id + k).digest('hex'),
      scopes: ['status:read', 'telemetry:write'], expires_at: exp });
  }
  return { id, entries };
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const PAGE = HUB + '/vigie/appairages.html';
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  async function contexte(o = {}) {
    const ctx = await nav.newContext(Object.assign({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' }, o));
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  async function page(ctx) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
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
  async function connecter(o, nom, mdp) {
    const ctx = await contexte(o);
    const p = await page(ctx);
    const r = await api(p, 'POST', '/api/v1/auth/login', { username: nom, password: mdp });
    return { ctx, p, r };
  }
  const capt = async (p, nom) => { if (process.env.VIGIE_CAPTURES) await p.screenshot({ path: require('path').join(process.env.VIGIE_CAPTURES, 'appairages-' + nom + '.png'), fullPage: true, animations: 'disabled', scale: 'css' }); };
  const vis = (p) => p.locator('[data-lang]:not([hidden])');
  const main = (p) => vis(p).locator('main');
  const dlg = (p) => vis(p).locator('.voile .dlg');
  const carte = (p, nom) => main(p).locator('.g').first().locator('section.demande-station', { hasText: nom });
  // Ligne qui porte elle-même le libellé, pas un bloc qui contient plusieurs lignes.
  const valeur = (loc, lib) => loc.locator(`div:has(> span:text-is("${lib}"))`).locator('span').nth(1).textContent();
  const demande = async (p, id) => ((await api(p, 'GET', '/api/v1/pairing')).j.requests || []).find((r) => r.id === id);
  // Un onglet montre seulement son contenu : l'essai ouvre celui de la partie vérifiée.
  const onglet = async (p, cle) => {
    await main(p).locator(`nav a[href="#${cle}"]`).click();
    await main(p).locator(`nav a[href="#${cle}"][aria-current="page"]`).waitFor();
  };
  async function ouvrir(p, cle) {
    await p.goto('about:blank');
    await p.goto(PAGE + (cle ? '#' + cle : ''), { waitUntil: 'networkidle' });
    await main(p).locator('.ph h1').waitFor();
  }
  async function attendreTexte(p, texte) {
    await p.waitForFunction((t) => { const m = document.querySelector('[data-lang]:not([hidden]) main'); return m && m.textContent.includes(t); }, texte, { timeout: 15000 }).catch(() => null);
    const vu = (await main(p).textContent()).includes(texte);
    if (!vu) console.error('messages de la page : ' + (await main(p).locator('.msg').allTextContents()).join(' | '));
    return vu;
  }

  try {
    const adm = await connecter({}, 'admin', a.mdp);
    ok(adm.r.s === 200, 'administrateur connecté (' + adm.r.s + ')');
    const p = adm.p;

    // 1. Page servie ; cartes des demandes en attente, lues dans GET /api/v1/pairing.
    const rep = await p.goto(PAGE, { waitUntil: 'networkidle' });
    ok(rep.status() === 200 && /script-src 'self'/.test(rep.headers()['content-security-policy'] || ''), 'page servie (200, politique bloquante)');
    await main(p).locator('.ph h1').waitFor();
    eq(await main(p).locator('.ph h1').textContent(), 'Appairages', 'titre de la page');
    let liste = (await api(p, 'GET', '/api/v1/pairing')).j.requests;
    const attente = liste.filter((r) => r.state === 'pending');
    eq(await main(p).locator('.g').first().locator('section.demande-station').count(), attente.length, 'une carte par demande en attente (' + attente.length + ')');
    eq((await main(p).locator('nav a').first().locator('span').textContent()), String(attente.length), 'onglet « Demandes » : nombre de demandes en attente');
    const A = carte(p, 'Station essai A');
    eq(await A.locator('span').filter({ hasText: 'en attente' }).count(), 1, 'carte A : pastille « en attente »');
    eq(await valeur(A, 'Base proposée'), 'ESSA1 · nouvelle base', 'carte A : base proposée (proposed, existing_base)');
    eq(await valeur(A, 'Récepteur'), 'UM980', 'carte A : récepteur (receivers)');
    eq(await valeur(A, 'Position approchée'), '48,11°, -1,68° · ≈ 1 km', 'carte A : position arrondie au centième (lat, lon)');
    eq(await valeur(A, 'Adresse'), '203.0.113.x', 'carte A : adresse abrégée (peer_ip)');
    eq(await valeur(A, 'Logiciel'), 'station 2.8.3', 'carte A : logiciel (edition, version)');
    eq(await valeur(carte(p, 'Station essai C'), 'Base proposée'), 'ESSC1 · base existante', 'carte C : base existante (existing_base)');
    const B = carte(p, 'Station essai B');
    eq(await valeur(B, 'Bases proposées'), 'ESSB1, ESSB2 · 2 récepteurs', 'carte B : deux récepteurs sans code (pipelines)');
    eq(await valeur(B, 'Récepteurs'), 'F9P, UM980', 'carte B : récepteurs');
    ok(!(await p.content()).includes('K7Q2') && !(await p.content()).includes('P0QZ'), 'code des demandes jamais dans la page (contrat 20, § 20.5)');
    eq(await A.locator('[data-pa-code]').count(), 0, 'pas de code pour une nouvelle base');
    eq(await A.locator('[data-pa-mp]').inputValue(), 'ESSA1', 'nom proposé directement dans la carte');
    eq(await A.locator('[data-pa-mp][readonly]').count(), 1, 'le nom vient de la Station : non modifiable dans le hub');
    const det = main(p).locator('section', { has: p.locator('h2', { hasText: /^Demandes en attente : détails$/ }) });
    eq(await det.locator('tbody tr').count(), attente.length, 'détails : une ligne par demande en attente');
    ok((await det.locator('tbody tr', { hasText: 'Station essai A' }).textContent()).includes('non : validation automatique désactivée'), 'détails : raison de la validation automatique (auto_checks)');
    await capt(p, 'ordinateur');

    // 2. Une ancienne Station peut aussi remplacer une base déjà connue.
    const C = carte(p, 'Station essai C');
    eq(await C.locator('[data-pa-code]').count(), 0, 'pas de remplacement implicite');
    const accC = C.getByRole('button', { name: 'Accepter' });
    ok(await accC.isDisabled(), 'nom pris : accord impossible sans choix');
    ok((await C.locator('[data-pa-pris]').textContent()).includes('Nom déjà pris dans le Hub : ESSC1.'), 'nom pris : dit dans la carte');
    ok(!(await C.textContent()).includes('ESSC1-2'), 'nom pris : aucun nom inventé');
    await capt(p, 'nom-pris');
    await C.locator('[data-pa-remplacer]').check();
    await C.getByRole('button', { name: 'Accepter' }).click();
    ok(await attendreTexte(p, 'Tapez le code affiché sur la Station.'), 'remplacement ancien : code vide signalé');
    eq((await demande(p, 'pr1.essaiC')).state, 'pending', 'code vide : état inchangé');
    await C.locator('[data-pa-code]').fill('AAAA-BBBB');
    await C.getByRole('button', { name: 'Accepter' }).click();
    ok(await attendreTexte(p, "le code saisi n'est pas celui de cette demande"), 'code faux signalé');
    eq((await demande(p, 'pr1.essaiC')).state, 'pending', 'code faux : état inchangé');
    await C.locator('[data-pa-remplacer]').uncheck();
    await C.locator('[data-pa-remplacer]').check();
    eq(await C.locator('[data-pa-code]').inputValue(), 'AAAA-BBBB', 'code conservé après un nouveau dessin');
    await C.locator('[data-pa-remplacer]').uncheck();
    await A.getByRole('button', { name: 'Accepter' }).click();
    ok(await attendreTexte(p, 'Nouvelle base reliée : ESSA1. Aucun rover ne la reçoit encore.'), 'un clic, sans code');
    eq(await dlg(p).count(), 0, 'aucune deuxième confirmation');
    ok(await attendreTexte(p, 'Pas encore de position reçue'), 'motif de l’observation');
    ok(await attendreTexte(p, 'RTCM 1005 ou 1006'), 'les deux messages de position sont indiqués');
    ok(await main(p).getByRole('button', {name:'Mettre en service'}).isDisabled(), 'mise en service indisponible');
    let d = await demande(p, 'pr1.essaiA');
    eq([d.state, d.decided_how, d.mountpoint, d.created_base], ['accepted', 'admin', 'ESSA1', true], 'accepter : relu par l\'API (état, décision, base, créée)');
    eq((await api(p, 'GET', '/api/v1/bases/ESSA1')).s, 200, 'accepter : base ESSA1 créée dans le hub');
    eq(await carte(p, 'Station essai A').count(), 0, 'accepter : la carte disparaît');

    // 3. Deux récepteurs : les deux noms de la Station repris tels quels.
    const noms = B.locator('[data-pa-mp]');
    eq([await noms.nth(0).inputValue(), await noms.nth(1).inputValue()], ['ESSB1', 'ESSB2'], 'deux noms pré-remplis');
    eq(await B.getByLabel('Récepteur r2 → nom de la base').count(), 1, 'récepteur identifiable');
    eq(await B.locator('[data-pa-mp][readonly]').count(), 2, 'deux noms non modifiables');
    await B.getByRole('button', { name: 'Accepter' }).click();
    ok(await attendreTexte(p, 'Nouvelle base reliée : ESSB1, ESSB2.'), 'deux récepteurs acceptés en un clic');
    eq((await api(p, 'GET', '/api/v1/bases/ESSB2')).s, 200, 'deux récepteurs : base ESSB2 créée');

    // 3 bis. Mélange d'une base existante et d'un nouveau nom : message, aucun doublon créé.
    const F = carte(p, 'Station essai F');
    eq(await valeur(F, 'Bases proposées'), 'ESSE1 (base existante), ESSF2 · 2 récepteurs', 'mélange : base existante signalée');
    eq(await F.locator('[data-pa-remplacer]').count(), 0, 'mélange : pas de remplacement');
    ok(/Déjà dans le Hub : ESSE1\./.test(await F.locator('[data-pa-melange]').textContent()), 'mélange : expliqué avant l’accord');
    ok(await F.getByRole('button', { name: 'Accepter' }).isDisabled(), 'mélange : accord impossible');
    eq([(await demande(p, 'pr1.essaiF')).state, (await api(p, 'GET', '/api/v1/bases/ESSE1-2')).s], ['pending', 404], 'mélange : aucun doublon');
    await F.getByRole('button', { name: 'Refuser' }).click();
    await dlg(p).waitFor();
    await dlg(p).getByRole('button', { name: 'Refuser' }).click();
    ok(await attendreTexte(p, 'Demande refusée.'), 'mélange : demande refusée, la Station reprend la main');

    // 3 ter. Deux récepteurs dont toutes les bases existent : une seule case les remplace.
    const E = carte(p, 'Station essai E');
    eq(await valeur(E, 'Bases proposées'), 'ESSE1 (base existante), ESSE2 (base existante) · 2 récepteurs', 'carte E : état de chaque base');
    eq(await E.getByLabel('Remplacer les bases existantes').count(), 1, 'une seule case');
    ok((await E.locator('[data-pa-pris]').textContent()).includes('ESSE1, ESSE2') && await E.getByRole('button', { name: 'Accepter' }).isDisabled(), 'sans remplacement : expliqué, accord impossible');
    await capt(p, 'remplacer');
    await E.getByLabel('Remplacer les bases existantes').check();
    eq(await E.locator('[data-pa-mp][readonly]').evaluateAll((l) => l.map((x) => x.value)), ['ESSE1', 'ESSE2'], 'noms des bases existantes');
    await E.getByRole('button', { name: 'Accepter' }).click();
    ok(await attendreTexte(p, 'Appairage accepté.'), 'remplacement accepté');
    d = await demande(p, 'pr1.essaiE');
    eq([d.state, d.mountpoint, d.created_base], ['accepted', 'ESSE1', false], 'remplacement : relu par l\'API');
    eq([(await api(p, 'GET', '/api/v1/bases/ESSE1-2')).s, (await api(p, 'GET', '/api/v1/bases/ESSE2-2')).s], [404, 404], 'remplacement : aucun doublon');

    // 4. Refuser avec un motif.
    await carte(p, 'Station essai C').getByRole('button', { name: 'Refuser' }).click();
    await dlg(p).waitFor();
    await dlg(p).locator('#pa-motif').fill('station inconnue du réseau');
    await dlg(p).getByRole('button', { name: 'Refuser' }).click();
    ok(await attendreTexte(p, 'Demande refusée.'), 'refuser : message');
    d = await demande(p, 'pr1.essaiC');
    eq([d.state, d.reason], ['refused', 'station inconnue du réseau'], 'refuser : état et motif relus par l\'API');
    eq(await main(p).locator('.g').first().locator('section.demande-station').count(), 0, 'plus aucune demande : aucune carte');
    ok(await attendreTexte(p, 'Aucune demande. Vérifiez l’adresse du Hub et le port saisis sur la Station.'), 'plus aucune demande : état vide');

    // 5. Décisions des dernières 24 h, annulation d'une validation automatique.
    await onglet(p, 'decisions');
    const dec = main(p).locator('section', { has: p.locator('h2', { hasText: /^Décisions des dernières 24 h$/ }) });
    liste = (await api(p, 'GET', '/api/v1/pairing')).j.requests;
    eq(await dec.locator('tbody tr').count(), liste.filter((r) => r.state !== 'pending').length, 'décisions : une ligne par décision des 24 h (API)');
    ok((await dec.locator('tbody tr', { hasText: 'Station essai C' }).textContent()).includes('station inconnue du réseau'), 'décisions : motif du refus');
    ok((await dec.locator('tbody tr', { hasText: 'Station essai A' }).textContent()).includes('ESSA1 (créée)'), 'décisions : base créée');
    const D = dec.locator('tbody tr', { hasText: 'Station essai D' });
    ok((await D.textContent()).includes('validée automatiquement'), 'décisions : validation automatique signalée');
    eq(await dec.getByRole('button', { name: 'Annuler la validation' }).count(), 1, 'décisions : « Annuler la validation » sur la seule validation automatique');
    await D.getByRole('button', { name: 'Annuler la validation' }).click();
    await dlg(p).waitFor();
    await dlg(p).getByRole('button', { name: 'Annuler la validation' }).click();
    ok(await attendreTexte(p, 'Validation annulée : accès révoqué.'), 'annuler la validation : message');
    d = await demande(p, 'pr1.essaiD');
    ok(d.state !== 'done' && /annulée/.test(d.reason || ''), 'annuler la validation : relu par l\'API (' + d.state + ', ' + d.reason + ')');

    // 6. Onglets : chacun montre seulement son contenu.
    await onglet(p, 'auto');
    eq(await main(p).locator('nav a').nth(1).getAttribute('aria-current'), 'page', 'parties : « Validation automatique » choisie');
    eq(await dec.count(), 0, 'parties : les décisions restent dans leur onglet');

    // 7. Réglage de la validation automatique.
    await p.fill('#pa-lat', '48.1');
    await main(p).getByRole('button', { name: 'Enregistrer' }).click();
    ok(await attendreTexte(p, 'Zone : latitude, longitude et rayon, ou les trois vides.'), 'zone incomplète : refusée par la page');
    eq((await api(p, 'GET', '/api/v1/pairing/auto')).j.policy.zone, null, 'zone incomplète : rien enregistré (API)');
    await p.fill('#pa-max', '5');
    await p.fill('#pa-ip', '2');
    eq([await p.inputValue('#pa-att'), await p.inputValue('#pa-attip'), await p.inputValue('#pa-obs')], ['100', '3', '10'], 'nombre de places : valeurs d\'origine');
    await p.fill('#pa-att', '300');
    await p.fill('#pa-attip', '8');
    await p.fill('#pa-obs', '25');
    await p.fill('#pa-lon', '-1.6');
    await p.fill('#pa-r', '100');
    await p.fill('#pa-excl', '203.0.113.\nferme');
    await main(p).getByRole('button', { name: 'Enregistrer' }).click();
    ok(await attendreTexte(p, 'Limites enregistrées.'), 'réglage : message');
    eq((await api(p, 'GET', '/api/v1/pairing/auto')).j.policy.enabled, false, 'réglage : enregistrer les limites n\'allume rien (API)');
    // Interrupteur : un clic ouvre la confirmation ; « Annuler » ne change rien ; « Allumer » agit tout de suite.
    const inter = main(p).getByRole('switch', { name: /^Validation automatique/ });
    eq([await inter.getAttribute('aria-checked'), await inter.getAttribute('aria-label')], ['false', 'Validation automatique : coupé'], 'interrupteur : coupé');
    async function aspect(allume) {
      const valeurs = await inter.evaluate(async (e,on)=>{
        // La couleur est interpolée pendant la transition du thème.
        await Promise.all(e.getAnimations().filter(a=>a.transitionProperty==='background-color').map(a=>a.finished));
        const temoin = document.createElement('span');
        temoin.style.backgroundColor = on ? 'var(--ok)' : 'var(--line)';
        e.parentElement.append(temoin);
        const attendu = getComputedStyle(temoin).backgroundColor;
        temoin.remove();
        return [e.dataset.on,e.getAttribute('aria-checked'),getComputedStyle(e).backgroundColor,
          getComputedStyle(e.querySelector('span')).left,attendu];
      }, allume);
      const attendu = valeurs[4];
      ok(attendu !== 'rgba(0, 0, 0, 0)', 'couleur du thème définie');
      eq(valeurs.slice(0,4),[String(allume),String(allume),attendu,allume?'19px':'3px'],
        allume?'interrupteur allumé : vert':'interrupteur coupé : fond neutre et curseur à gauche');
      return attendu;
    }
    const neutre = await aspect(false);
    await inter.click();
    ok(/au plus 5 par jour/.test(await dlg(p).textContent()), 'interrupteur : la confirmation dit la limite');
    await dlg(p).getByRole('button', { name: 'Annuler' }).click();
    eq((await api(p, 'GET', '/api/v1/pairing/auto')).j.policy.enabled, false, 'interrupteur : annulé, rien ne change (API)');
    await inter.focus();
    await p.keyboard.press('Space');
    await dlg(p).getByRole('button', { name: 'Allumer' }).click();
    ok(await attendreTexte(p, 'Validation automatique active.'), 'interrupteur au clavier : allumé, message');
    const pol = (await api(p, 'GET', '/api/v1/pairing/auto')).j.policy;
    eq([pol.enabled, pol.max_per_day, pol.max_per_ip_per_day, pol.zone, pol.exclusions], [true, 5, 2, { lat: 48.1, lon: -1.6, radius_km: 100 }, ['203.0.113.', 'ferme']], 'réglage : relu par l\'API');
    eq([pol.max_pending, pol.max_pending_per_ip, pol.max_observed], [300, 8, 25], 'nombre de places : enregistré, gardé en allumant (API)');
    const auto = main(p).locator('.g').first().locator('section.p.c12', { has: p.locator('h2', { hasText: /^Validation automatique$/ }) });
    eq(await auto.locator('h2 + span').textContent(), 'active', 'panneau de la maquette : « active »');
    ok((await auto.textContent()).includes('100 km autour de 48,1°, -1,6°') && (await auto.textContent()).includes('au plus 5 bases par jour et 2 par adresse'), 'panneau de la maquette : critères réels');
    eq([await inter.getAttribute('aria-label'), await inter.getAttribute('aria-checked')], ['Validation automatique : activé', 'true'], 'interrupteur : activé');
    ok(await aspect(true) !== neutre, 'les états ont des couleurs distinctes');
    // Couper est immédiat et garde les limites ; puis rallumé pour la suite.
    await inter.click();
    ok(await attendreTexte(p, 'Validation automatique désactivée.'), 'interrupteur : coupé en un clic');
    await aspect(false);
    const pol2 = (await api(p, 'GET', '/api/v1/pairing/auto')).j.policy;
    eq([pol2.enabled, pol2.max_per_day, pol2.max_per_ip_per_day, pol2.zone, pol2.exclusions], [false, 5, 2, { lat: 48.1, lon: -1.6, radius_km: 100 }, ['203.0.113.', 'ferme']], 'interrupteur : coupé, limites gardées (API)');
    await inter.click();
    await dlg(p).getByRole('button', { name: 'Allumer' }).click();
    ok(await attendreTexte(p, 'Validation automatique active.'), 'interrupteur : rallumé');

    // 8. Invitations du parc : lot invalide, import (101 invitations, deux pages), révocation.
    await onglet(p, 'invitations');
    const fichiers = [{ name: 'batch-a.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(lotInvitations('a', 100, 0))) },
      { name: 'batch-b.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(lotInvitations('b', 1, 100))) }];
    const mauvais = lotInvitations('c', 1, 200);
    mauvais.entries[0].secret = 'privé';
    await p.setInputFiles('#pa-lots', [{ name: 'batch-c.json', mimeType: 'application/json', buffer: Buffer.from(JSON.stringify(mauvais)) }]);
    await main(p).getByRole('button', { name: 'Importer les lots' }).click();
    ok(await attendreTexte(p, 'Lot public invalide.'), 'lot avec une clé privée : refusé avant tout envoi');
    eq((await api(p, 'GET', '/api/v1/station-invitations')).j.invitations.length, 0, 'lot refusé : aucune invitation enregistrée (API)');
    await p.setInputFiles('#pa-lots', fichiers);
    await main(p).getByRole('button', { name: 'Importer les lots' }).click();
    ok(await attendreTexte(p, 'Lots enregistrés : 2 / 2.'), 'import : deux lots enregistrés');
    const inv = main(p).locator('section', { has: p.locator('h2', { hasText: /^Invitations du parc$/ }) });
    eq(await inv.locator('tbody tr').count(), 100, 'invitations : première page de 100 (GET /api/v1/station-invitations)');
    ok(await inv.getByRole('button', { name: 'Première page' }).isDisabled(), 'invitations : « Première page » inactive sur la première page');
    await inv.getByRole('button', { name: 'Suivante' }).click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main tbody tr td.m').length < 10);
    eq(await inv.locator('tbody tr').count(), 1, 'invitations : page suivante (curseur next)');
    eq(await inv.locator('tbody tr td').first().textContent(), 'st-b-100', 'invitations : la 101e invitation');
    ok(await inv.getByRole('button', { name: 'Suivante' }).isDisabled(), 'invitations : plus de page suivante');
    eq(await inv.locator('tbody a').first().getAttribute('href'), 'base.html#ESSC1', 'invitations : « Gérer les accès de la base » mène à la fiche de la base');
    await inv.getByRole('button', { name: 'Révoquer l’invitation' }).click();
    await dlg(p).waitFor();
    await dlg(p).getByRole('button', { name: 'Révoquer l’invitation' }).click();
    ok(await attendreTexte(p, 'Invitation révoquée.'), 'révoquer : message');
    const r101 = (await api(p, 'GET', '/api/v1/station-invitations?after=inv-a-099')).j.invitations[0];
    eq([r101.id, r101.state], ['inv-b-100', 'revoked'], 'révoquer : relu par l\'API');
    await inv.getByRole('button', { name: 'Première page' }).click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main tbody tr').length > 50);
    ok(true, 'invitations : retour à la première page');

    // 9. Relecture toutes les 10 s : un réglage changé ailleurs (API) apparaît sans recharger la page.
    await onglet(p, 'auto');
    eq((await api(p, 'PUT', '/api/v1/pairing/auto', { enabled: false, max_per_day: 5, max_per_ip_per_day: 2, zone: null, exclusions: [] })).s, 200, 'réglage changé par l\'API');
    await p.waitForFunction(() => {
      const titres = document.querySelectorAll('[data-lang]:not([hidden]) main .g section.c12 h2');
      const titre = Array.from(titres).find((h) => h.textContent.trim() === 'Validation automatique');
      return titre && titre.nextElementSibling && titre.nextElementSibling.textContent === 'désactivée';
    }, null, { timeout: 15000 });
    ok(true, 'relecture : « désactivée » affiché en moins de 15 s, sans recharger');

    // 9 bis. Inscription sans compte : éteinte d'origine, interrupteur et délai, relus par l'API ; journal.
    await ouvrir(p, 'auto');
    const insc = main(p).locator('section', { has: p.locator('h2', { hasText: /^Inscription sans compte$/ }) });
    eq(await insc.count(), 1, 'inscription sans compte : une partie dans l’onglet « Validation automatique »');
    const sw = insc.getByRole('switch', { name: /^Inscription sans compte/ });
    eq(await sw.getAttribute('aria-checked'), 'false', 'inscription : éteinte d’origine');
    ok((await insc.textContent()).includes('Une demande dont aucun flux n’est venu est effacée après le délai.'), 'inscription : effet et effacement dits');
    eq(await insc.locator('#pa-insc-jours').inputValue(), '7', 'inscription : délai d’origine');
    await capt(p, 'inscription-eteinte');
    await sw.click();
    ok(await attendreTexte(p, 'Inscription sans compte ouverte.'), 'inscription : allumée, message');
    let reg = (await api(p, 'GET', '/api/v1/register/settings')).j;
    eq([reg.enabled, reg.delai_jours], [true, 7], 'inscription : ouverte (API)');
    await insc.locator('#pa-insc-jours').fill('12');
    await insc.getByRole('button', { name: 'Changer le délai' }).click();
    ok(await attendreTexte(p, 'Délai enregistré.'), 'inscription : délai enregistré, message');
    reg = (await api(p, 'GET', '/api/v1/register/settings')).j;
    eq([reg.enabled, reg.delai_jours], [true, 12], 'inscription : délai relu (API), toujours ouverte');
    await capt(p, 'inscription-allumee');
    const telIns = await connecter(Object.assign({}, devices['Pixel 5'], { viewport: { width: 360, height: 780 }, locale: 'fr-FR' }), 'admin', a.mdp);
    await ouvrir(telIns.p, 'auto');
    ok(await telIns.p.evaluate(() => document.documentElement.scrollWidth <= 360), 'inscription au téléphone : aucun défilement de côté');
    await capt(telIns.p, 'inscription-allumee-telephone');
    await insc.locator('#pa-insc-jours').fill('91');
    await insc.getByRole('button', { name: 'Changer le délai' }).click();
    ok(await attendreTexte(p, 'délai : de 1 à 90 jours'), 'inscription : délai hors bornes refusé, dit');
    await sw.click();
    ok(await attendreTexte(p, 'Inscription sans compte fermée.'), 'inscription : coupée, message');
    reg = (await api(p, 'GET', '/api/v1/register/settings')).j;
    eq([reg.enabled, reg.delai_jours], [false, 12], 'inscription : fermée, délai gardé (API)');
    await ouvrir(telIns.p, 'auto');
    await capt(telIns.p, 'inscription-eteinte-telephone');
    await telIns.ctx.close();
    // Journal de modération : des mots, pas les codes.
    await p.goto(HUB + '/vigie/rovers-moderation.html', { waitUntil: 'networkidle' });
    ok(await attendreTexte(p, 'Inscription sans compte fermée.'), 'journal : fermeture en mots');
    const journal = await main(p).textContent();
    ok(journal.includes('Inscription sans compte ouverte.'), 'journal : ouverture en mots');
    ok(!/register_(open|closed)/.test(journal), 'journal : aucun code');
    await capt(p, 'journal');
    await ouvrir(p, 'auto');

    // 10. Lectures en échec (réponse 500 simulée par le navigateur) : « inconnu », jamais une liste vide.
    const ko = await connecter({}, 'admin', a.mdp);
    await ko.ctx.route('**/api/v1/pairing', (r) => r.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"panne simulée"}' }));
    await ouvrir(ko.p);
    ok(await attendreTexte(ko.p, 'Les demandes n’ont pas pu être lues. La liste n’est pas vide : elle n’est pas connue. (panne simulée)'), 'demandes illisibles : inconnu, avec la raison du hub');
    await ko.ctx.unroute('**/api/v1/pairing');
    await ko.ctx.route('**/api/v1/pairing/auto', (r) => r.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"panne simulée"}' }));
    await ouvrir(ko.p, 'auto');
    ok(await attendreTexte(ko.p, 'Le réglage de la validation automatique n’a pas pu être lu : son état n’est pas connu.'), 'réglage illisible : inconnu');
    eq(await main(ko.p).locator('#pa-max').count(), 0, 'réglage illisible : pas de formulaire rempli au hasard');
    await ko.ctx.close();

    // 11. Anglais.
    await vis(p).locator('.dispb').click();
    await vis(p).locator('[data-act=en]').click();
    await p.keyboard.press('Escape');
    await main(p).locator('.ph h1', { hasText: 'Pairings' }).waitFor();
    eq(await main(p).locator('nav a').nth(2).textContent(), 'Decisions of the last 24 h', 'anglais : parties traduites');
    ok((await main(p).textContent()).includes('Automatic approval limits'), 'anglais : réglage traduit');
    ok((await p.locator('[data-lang="fr"] .app').innerHTML()) === '', 'anglais : bloc français vidé');
    await vis(p).locator('.dispb').click();
    await vis(p).locator('[data-act=fr]').click();
    await p.keyboard.press('Escape');

    // 12. Droits : opérateur (réglage en lecture seule, pas d'import), lecteur (réservé).
    for (const [nom, role] of [['essai-operateur', 'operator'], ['essai-lecteur', 'viewer']]) {
      const c = await api(p, 'POST', '/api/v1/users', { username: nom, password: 'MotDePasseEssai-0001', role });
      ok(c.s === 200 || c.s === 201, 'compte ' + role + ' créé (' + c.s + ')');
    }
    const op = await connecter({}, 'essai-operateur', 'MotDePasseEssai-0001');
    await ouvrir(op.p, 'auto');
    ok(await main(op.p).locator('#pa-max').isDisabled(), 'opérateur : réglage en lecture seule');
    ok((await main(op.p).textContent()).includes('Réglage réservé aux administrateurs.'), 'opérateur : réglage réservé, dit');
    eq(await main(op.p).getByRole('switch', { name: /^Inscription sans compte/ }).count(), 0, 'opérateur : inscription en lecture seule (pas d’interrupteur actif)');
    eq(await main(op.p).locator('[role=img][aria-label^="Inscription sans compte"]').count(), 1, 'opérateur : état de l’inscription lu');
    ok(await main(op.p).locator('#pa-insc-jours').isDisabled(), 'opérateur : délai en lecture seule');
    await onglet(op.p, 'invitations');
    ok(await attendreTexte(op.p, 'Une invitation par Station.'), 'opérateur : invitations lisibles');
    eq(await main(op.p).locator('#pa-lots').count(), 0, 'opérateur : pas d\'import de lots (administrateur)');
    eq(await main(op.p).getByRole('button', { name: 'Révoquer l’invitation' }).count(), 0, 'opérateur : pas de révocation (administrateur)');
    eq((await api(op.p, 'PUT', '/api/v1/pairing/auto', { enabled: false })).s, 403, 'opérateur : le hub refuse aussi le réglage');
    const lec = await connecter({}, 'essai-lecteur', 'MotDePasseEssai-0001');
    await ouvrir(lec.p);
    ok(await attendreTexte(lec.p, 'Réservé aux opérateurs et administrateurs'), 'lecteur : demandes réservées (403 du hub)');
    eq(await main(lec.p).locator('button').count(), 0, 'lecteur : aucun bouton');
    await op.ctx.close();
    await lec.ctx.close();

    // 13. Téléphone (360 px).
    const tel = await connecter(Object.assign({}, devices['Pixel 5'], { viewport: { width: 360, height: 780 }, locale: 'fr-FR' }), 'admin', a.mdp);
    await ouvrir(tel.p);
    ok(await tel.p.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : aucun défilement de côté à 360 px');
    await capt(tel.p, 'telephone');
    await tel.ctx.close();
    await adm.ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-appairages : ${n} vérifications, OK`);
})().catch((e) => {
  console.error('ÉCHEC ' + (e && e.message ? e.message : e));
  if (violations.length) console.error('erreurs de la page : ' + violations.slice(0, 5).join(' | '));
  process.exit(1);
});
