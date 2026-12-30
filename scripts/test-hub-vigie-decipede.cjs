// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Decipede » de l'interface Vigie (/vigie/decipede.html), dans Chromium, contre le vrai hub C
// lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute
// autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise.
// Les stations vues et les configurations servies sont posées en base par essai_vigie_ui.py (seule
// une vraie station Decipede, en HTTPS avec le jeton de réseau, les crée) ; les bases et tout le
// reste passent par l'API du hub, et chaque effet est relu par l'API :
//   réseau (sans jeton, création : adresse de configuration montrée une seule fois, renouvellement :
//   ancien jeton valable 48 h, caster annoncé, manifeste de firmware) ; stations vues (associer à une
//   base, oublier) ; bases Decipede (dernière configuration servie, dissocier, fiche) ; droits
//   (opérateur : pas de jeton ; lecteur : réservé) ; anglais ; téléphone (360 px, associer et
//   dissocier).
// Usage : node scripts/test-hub-vigie-decipede.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
let chromium, devices;
try { ({ chromium, devices } = require('playwright')); } catch { ({ chromium, devices } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-decipede.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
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

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const PAGE = HUB + '/vigie/decipede.html';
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
  const capt = async (p, nom) => { if (process.env.VIGIE_CAPTURES) await p.screenshot({ path: require('path').join(process.env.VIGIE_CAPTURES, 'decipede-' + nom + '.png'), fullPage: true }); };
  const vis = (p) => p.locator('[data-lang]:not([hidden])');
  const main = (p) => vis(p).locator('main');
  const dlg = (p) => vis(p).locator('.voile .dlg');
  const valeur = (loc, lib) => loc.locator('div', { has: loc.page().locator(`span:text-is("${lib}")`) }).locator('span').nth(1).textContent();
  async function ouvrir(p) {
    await p.goto(PAGE, { waitUntil: 'networkidle' });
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
    const reseau = () => main(p).locator('section.p.c5');
    const vues = () => main(p).locator('section', { has: p.locator('h2', { hasText: /^Stations vues, non associées$/ }) });
    const bases = () => main(p).locator('section', { has: p.locator('h2', { hasText: /^Bases Decipede$/ }) });
    // Une base Decipede déjà associée par l'API (sa configuration servie est posée en base par l'essai).
    eq((await api(p, 'PATCH', '/api/v1/bases/DCB2', { decipede_id: 'FFEEDDCCBBAA9988' })).s, 200, 'base DCB2 associée par l\'API');

    // 1. Réseau sans jeton.
    const rep = await p.goto(PAGE, { waitUntil: 'networkidle' });
    ok(rep.status() === 200 && /script-src 'self'/.test(rep.headers()['content-security-policy'] || ''), 'page servie (200, politique bloquante)');
    await main(p).locator('.ph h1').waitFor();
    eq(await main(p).locator('.ph h1').textContent(), 'Decipede', 'titre de la page');
    let net = (await api(p, 'GET', '/api/v1/decipede/network')).j;
    eq(net.configured, false, 'réseau : pas encore de jeton (API)');
    eq(await valeur(reseau(), 'Jeton de réseau'), 'aucun : à créer', 'réseau : « aucun : à créer »');
    eq(await valeur(reseau(), 'Caster annoncé'), net.ntrip_server + ':' + net.ntrip_port, 'réseau : caster annoncé (HUB_PUBLIC_CASTER_HOST, port)');
    eq(net.ntrip_server + ':' + net.ntrip_port, 'caster.essai.invalid:2101', 'réseau : caster annoncé, réglage du hub d\'essai');
    const fw = main(p).locator('section', { has: p.locator('h2', { hasText: /^Firmware et configuration$/ }) });
    eq(await valeur(fw, 'Manifeste de firmware'), 'sans objet : aucun jeton de réseau', 'firmware : sans objet sans jeton');

    // 2. Créer le jeton : adresse montrée une seule fois.
    await main(p).getByRole('button', { name: 'Créer ou renouveler le jeton de réseau' }).click();
    await dlg(p).waitFor();
    eq(await dlg(p).locator('h2').textContent(), 'Créer ou renouveler le jeton de réseau Decipede ?', 'créer : confirmation');
    await dlg(p).getByRole('button', { name: 'Créer ou renouveler' }).click();
    await dlg(p).locator('#dc-url').waitFor();
    const url = await dlg(p).locator('#dc-url').inputValue();
    ok(/\/api\/v1\/decipede\/[A-Za-z0-9_-]{20,}\/config\.json$/.test(url), 'créer : adresse de configuration montrée (' + url.replace(/decipede\/[^/]+\//, 'decipede/…/') + ')');
    await dlg(p).getByRole('button', { name: 'Fermer' }).click();
    ok(await attendreTexte(p, 'Jeton créé. L’adresse de configuration n’a été montrée qu’une fois.'), 'créer : message');
    ok(!(await p.content()).includes(url), 'créer : l\'adresse n\'est plus dans la page');
    net = (await api(p, 'GET', '/api/v1/decipede/network')).j;
    eq(net.configured, true, 'créer : jeton enregistré (API)');
    ok(!JSON.stringify(net).includes(url.split('/').slice(-2)[0]), 'créer : le hub ne redonne jamais le jeton');
    ok((await valeur(reseau(), 'Jeton de réseau')).startsWith('créé le '), 'réseau : « créé le … »');
    eq(await valeur(fw, 'Manifeste de firmware'), 'publié (dossier HUB_DECIPEDE_DIR)', 'firmware : manifeste publié (firmware.json du dossier du hub)');

    // 3. Renouveler : l'ancien jeton reste valable 48 h.
    await main(p).getByRole('button', { name: 'Créer ou renouveler le jeton de réseau' }).click();
    await dlg(p).getByRole('button', { name: 'Créer ou renouveler' }).click();
    await dlg(p).locator('#dc-url').waitFor();
    const url2 = await dlg(p).locator('#dc-url').inputValue();
    ok(url2 !== url, 'renouveler : nouvelle adresse');
    await dlg(p).getByRole('button', { name: 'Fermer' }).click();
    ok(await attendreTexte(p, 'Jeton renouvelé : l’ancien reste valable 48 h.'), 'renouveler : message');
    net = (await api(p, 'GET', '/api/v1/decipede/network')).j;
    const h = Math.ceil((Date.parse(net.previous_valid_until) - Date.now()) / 3600000);
    eq(await valeur(reseau(), 'Ancien jeton'), 'valable encore ' + h + ' h', 'renouveler : ancien jeton valable encore ' + h + ' h (previous_valid_until)');
    ok(h === 48, 'renouveler : délai de 48 h');
    ok((await valeur(reseau(), 'Jeton de réseau')).includes(', renouvelé le '), 'réseau : « renouvelé le … »');

    // 4. Stations vues : associer, oublier.
    let seen = (await api(p, 'GET', '/api/v1/decipede/seen')).j;
    eq(await vues().locator('tbody tr').count(), seen.length, 'stations vues : une ligne par station (API)');
    eq(await vues().locator('h2 + span').textContent(), String(seen.length), 'stations vues : nombre');
    const lA = vues().locator('tbody tr', { hasText: 'a1b2c3d4e5f60708' });
    eq(await lA.locator('td').nth(3).textContent(), '198.51.100.88', 'station vue : adresse (last_ip)');
    eq(await lA.locator('td').nth(4).textContent(), '14', 'station vue : tentatives (hits)');
    eq(await lA.locator('select option').allTextContents(), ['DCB1'], 'associer : seules les bases locales libres sont proposées');
    await lA.getByRole('button', { name: 'Associer' }).click();
    ok(await attendreTexte(p, 'Station a1b2c3d4e5f60708 associée à DCB1.'), 'associer : message');
    eq((await api(p, 'GET', '/api/v1/bases/DCB1')).j.decipede_id, 'a1b2c3d4e5f60708', 'associer : relu par l\'API');
    eq(await bases().locator('tbody tr').count(), 2, 'associer : la base passe dans « Bases Decipede »');
    await main(p).getByRole('button', { name: 'Oublier' }).click();
    ok(await attendreTexte(p, 'Station 0011223344556677 oubliée.'), 'oublier : message');
    eq((await api(p, 'GET', '/api/v1/decipede/seen')).j.length, 0, 'oublier : relu par l\'API');
    ok(await attendreTexte(p, 'Aucune station en attente.'), 'stations vues : état vide');

    // 5. Bases Decipede : configuration servie, fiche, dissocier.
    const l2 = bases().locator('tbody tr', { hasText: 'DCB2' });
    eq(await l2.locator('td').nth(1).textContent(), 'ffeeddccbbaa9988', 'base Decipede : identifiant (decipede_id)');
    ok((await l2.locator('td').nth(3).textContent()).endsWith(' · référence n° 7 · mode fixed'), 'base Decipede : dernière configuration servie (decipede_served)');
    const etatDCB2 = (await api(p, 'GET', '/api/v1/bases/DCB2')).j.state;
    const libEtat = { validation: 'en validation', active: 'active', degraded: 'dégradée', quarantine: 'quarantaine', archived: 'archivée' }[etatDCB2];
    ok(!!libEtat, 'base Decipede : état connu de l\'API (' + etatDCB2 + ')');
    eq((await l2.locator('td').nth(2).textContent()), libEtat, 'base Decipede : état de la base (relu par l\'API)');
    eq(await main(p).locator('a[href="base.html#DCB2"]').count(), 1, 'base Decipede : lien vers la fiche');
    // Position : provisoire tant qu'elle n'est pas contrôlée, avec la raison ; la dernière configuration servie était « fixed ».
    const pos2 = l2.locator('td').nth(4);
    ok(/^position provisoire.*pas encore de position.*Pas encore reçu par la station/.test(await pos2.textContent()), 'position : provisoire, sans position, pas encore reçue par la station');
    const rr = { ref_x: 4511611.5189, ref_y: 236443.5407, ref_z: 4487560.5409, ref_point: 'marker', arp_height_m: -1 };
    eq((await api(p, 'PATCH', '/api/v1/bases/DCB2', rr)).s, 200, 'position : saisie au repère au sol, sans hauteur (API)');
    await ouvrir(p);
    ok(/^position provisoire.*hauteur d’antenne manque/.test(await pos2.textContent()), 'position : provisoire, hauteur d\'antenne inconnue');
    eq((await api(p, 'PATCH', '/api/v1/bases/DCB2', { arp_height_m: 1.5 })).s, 200, 'position : hauteur donnée (API)');
    await ouvrir(p);
    eq(await pos2.textContent(), 'position contrôlée', 'position : contrôlée');
    await capt(p, 'position');
    await bases().locator('tbody tr', { hasText: 'DCB1' }).getByRole('button', { name: 'Dissocier' }).click();
    await dlg(p).waitFor();
    await dlg(p).getByRole('button', { name: 'Dissocier' }).click();
    ok(await attendreTexte(p, 'Station dissociée de DCB1.'), 'dissocier : message');
    eq((await api(p, 'GET', '/api/v1/bases/DCB1')).j.decipede_id, null, 'dissocier : relu par l\'API');
    // Relecture toutes les 20 s : un changement fait ailleurs apparaît sans recharger la page.
    eq((await api(p, 'PATCH', '/api/v1/bases/DCB1', { decipede_id: '0123456789abcdef' })).s, 200, 'relecture : DCB1 associée ailleurs (API)');
    const relu = await p.waitForFunction(() => { const m = document.querySelector('[data-lang]:not([hidden]) main'); return m && m.textContent.includes('0123456789abcdef'); }, null, { timeout: 26000 }).then(() => true, () => false);
    ok(relu, 'relecture : la nouvelle association apparaît en moins de 26 s, sans recharger');
    eq((await api(p, 'PATCH', '/api/v1/bases/DCB1', { decipede_id: '' })).s, 200, 'relecture : DCB1 dissociée de nouveau (API)');

    // 6. Lectures en échec : « inconnu », jamais une liste vide.
    const ko = await connecter({}, 'admin', a.mdp);
    await ko.ctx.route('**/api/v1/decipede/seen', (r) => r.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"panne simulée"}' }));
    await ko.ctx.route('**/api/v1/decipede/network', (r) => r.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"panne simulée"}' }));
    await ko.ctx.route('**/api/v1/bases?*', (r) => r.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"panne simulée"}' }));
    await ouvrir(ko.p);
    ok(await attendreTexte(ko.p, 'Bases Decipede n’ont pas pu être lues : la valeur n’est pas connue. (panne simulée)'), 'bases illisibles : inconnu');
    ok(await attendreTexte(ko.p, 'Stations vues, non associées n’ont pas pu être lues : la valeur n’est pas connue. (panne simulée)'), 'stations vues illisibles : inconnu');
    ok(await attendreTexte(ko.p, 'L’état du réseau Decipede n’a pas pu être lu. (panne simulée)'), 'réseau illisible : inconnu');
    await ko.ctx.close();

    // 7. Anglais.
    await vis(p).locator('.dispb').click();
    await vis(p).locator('[data-act=en]').click();
    await p.keyboard.press('Escape');
    await main(p).locator('h2', { hasText: 'Decipede network' }).waitFor();
    ok((await main(p).textContent()).includes('Create or renew the network token'), 'anglais : bouton traduit');
    ok((await main(p).textContent()).includes('checked position'), 'anglais : position traduite');
    ok((await p.locator('[data-lang="fr"] .app').innerHTML()) === '', 'anglais : bloc français vidé');
    await vis(p).locator('.dispb').click();
    await vis(p).locator('[data-act=fr]').click();
    await p.keyboard.press('Escape');

    // 8. Droits.
    for (const [nom, role] of [['essai-operateur', 'operator'], ['essai-lecteur', 'viewer']]) {
      const c = await api(p, 'POST', '/api/v1/users', { username: nom, password: 'MotDePasseEssai-0001', role });
      ok(c.s === 200 || c.s === 201, 'compte ' + role + ' créé (' + c.s + ')');
    }
    const op = await connecter({}, 'essai-operateur', 'MotDePasseEssai-0001');
    await ouvrir(op.p);
    eq(await main(op.p).getByRole('button', { name: 'Créer ou renouveler le jeton de réseau' }).count(), 0, 'opérateur : pas de bouton du jeton (administrateur)');
    eq((await api(op.p, 'POST', '/api/v1/decipede/network', {})).s, 403, 'opérateur : le hub refuse aussi le jeton');
    eq(await main(op.p).getByRole('button', { name: 'Dissocier' }).count(), 1, 'opérateur : dissocier permis');
    const lec = await connecter({}, 'essai-lecteur', 'MotDePasseEssai-0001');
    await ouvrir(lec.p);
    ok(await attendreTexte(lec.p, 'Réservé aux opérateurs et administrateurs'), 'lecteur : réservé (403 du hub)');
    eq(await main(lec.p).locator('button').count(), 0, 'lecteur : aucun bouton');
    await op.ctx.close();
    await lec.ctx.close();

    // 9. Téléphone (360 px) : lignes de la maquette, associer par une fenêtre, dissocier dans la partie ajoutée.
    const tel = await connecter(Object.assign({}, devices['Pixel 5'], { viewport: { width: 360, height: 780 }, locale: 'fr-FR' }), 'admin', a.mdp);
    await ouvrir(tel.p);
    ok(await tel.p.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : aucun défilement de côté à 360 px');
    eq(await main(tel.p).locator('table').count(), 0, 'téléphone : lignes, pas de tableau (maquette téléphone)');
    const bt = main(tel.p).locator('section', { has: tel.p.locator('h2', { hasText: /^Bases Decipede : fiches$/ }) });
    await bt.getByRole('button', { name: 'Dissocier' }).click();
    await dlg(tel.p).getByRole('button', { name: 'Dissocier' }).click();
    ok(await attendreTexte(tel.p, 'Station dissociée de DCB2.'), 'téléphone : dissocier');
    eq((await api(tel.p, 'GET', '/api/v1/bases/DCB2')).j.decipede_id, null, 'téléphone : dissocier relu par l\'API');
    await capt(tel.p, 'telephone');
    await tel.ctx.close();
    await adm.ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-decipede : ${n} vérifications, OK`);
})().catch((e) => {
  console.error('ÉCHEC ' + (e && e.message ? e.message : e));
  if (violations.length) console.error('erreurs de la page : ' + violations.slice(0, 5).join(' | '));
  process.exit(1);
});
