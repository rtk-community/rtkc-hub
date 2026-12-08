// SPDX-License-Identifier: AGPL-3.0-or-later
// Pages du groupe « Réseau » de l'interface Vigie (/vigie/caster.html, flux.html, sessions.html,
// transformations.html, vbs.html), dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute autre
// adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise.
// Données réelles créées par l'API du hub : deux bases, un compte propriétaire qui donne son accord
// pour la page d'état publique, des transformations créées, modifiées, arrêtées, redémarrées et
// supprimées depuis la page, avec relecture par l'API. Le banc n'a pas de caster : les sessions
// ouvertes et la coupure d'une session sont simulées (réponses du hub remplacées, et dit comme tel) ;
// « Régénérer et recharger » et l'inspecteur RTCM doivent alors dire l'échec du hub.
// Usage : node scripts/test-hub-vigie-reseau.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
    console.error('usage : node scripts/test-hub-vigie-reseau.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}

// Code TOTP (RFC 6238 : SHA-1, 6 chiffres, 30 s) d'un secret en base 32, comme scripts/test-hub-vigie-compte.cjs.
function totp(b32) {
  const al = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567';
  let bits = '';
  for (const c of b32.replace(/=+$/, '').toUpperCase()) bits += al.indexOf(c).toString(2).padStart(5, '0');
  const cle = Buffer.from(bits.match(/.{8}/g).map((b) => parseInt(b, 2)));
  const t = Buffer.alloc(8);
  t.writeBigUInt64BE(BigInt(Math.floor(Date.now() / 30000)));
  const h = require('crypto').createHmac('sha1', cle).update(t).digest();
  const o = h[h.length - 1] & 15;
  return String((h.readUInt32BE(o) & 0x7fffffff) % 1000000).padStart(6, '0');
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

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function contexte(largeur) {
    const ctx = await nav.newContext({ viewport: { width: largeur || 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  async function page(ctx) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    // Boîtes de confirmation : réponse réglée par l'essai, texte gardé.
    p.dialogues = [];
    p.reponse = true;
    p.on('dialog', (d) => { p.dialogues.push(d.message()); return p.reponse ? d.accept() : d.dismiss(); });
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
  async function connecter(p, nom, mdp) {
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const r = await api(p, 'POST', '/api/v1/auth/login', { username: nom, password: mdp });
    ok(r.s === 200, `connexion de ${nom} par l'API (${r.s})`);
  }
  const vis = (p) => p.locator('[data-lang]:not([hidden])');
  const main = (p) => vis(p).locator('main');
  async function ouvrir(p, chemin) {
    await p.goto(HUB + '/vigie/' + chemin, { waitUntil: 'networkidle' });
    await p.waitForFunction(() => { const m = document.querySelector('[data-lang]:not([hidden]) main h1'); return m && m.textContent.length > 0; });
  }
  // Attend que le message de la page contienne le motif ; rend son texte.
  async function message(p, motif) {
    await p.waitForFunction((src) => {
      const m = document.querySelector('[data-lang]:not([hidden]) main .msg');
      return m && new RegExp(src).test(m.textContent);
    }, motif.source, { timeout: 20000 });
    return (await main(p).locator('.msg').first().textContent()).trim();
  }
  async function sousEteint(p, quoi) {
    const vbs = vis(p).locator('.subs a[href="vbs.html"]');
    ok(await vbs.count() === 1 && /éteinte sur ce hub/.test(await vbs.textContent()) && await vbs.locator('svg rect').count() === 1,
      quoi + ' : sous-onglet VBS au cadenas (VBS éteint sur ce hub), raison lue par les lecteurs d\'écran');
  }

  try {
    let ctx = await contexte();
    let p = await page(ctx);
    await connecter(p, 'admin', a.mdp);

    // 0. Données réelles par l'API : deux bases, un propriétaire qui donne son accord pour la page publique.
    const mdpProprio = 'MotDePasseProprioFactice-0002';
    let r = await api(p, 'POST', '/api/v1/users', { username: 'essai-reseau-proprio', password: mdpProprio, role: 'owner' });
    ok(r.s === 200 || r.s === 201, `compte propriétaire créé (${r.s})`);
    const idProprio = r.j && r.j.id;
    r = await api(p, 'POST', '/api/v1/bases', { mountpoint: 'RESO_A', lat: 47.2, lon: -1.55 });
    ok(r.s === 200 || r.s === 201, `base RESO_A créée (${r.s})`);
    r = await api(p, 'POST', '/api/v1/bases', { mountpoint: 'RESO_B', lat: 47.3, lon: -1.6, owner_id: idProprio });
    ok(r.s === 200 || r.s === 201, `base RESO_B créée, au propriétaire (${r.s})`);
    {
      const c2 = await contexte();
      const q = await page(c2);
      await connecter(q, 'essai-reseau-proprio', mdpProprio);
      r = await api(q, 'PUT', '/api/v1/public-status/consent', { mountpoint: 'RESO_B', enabled: true });
      ok(r.s === 200, `accord du propriétaire pour RESO_B (${r.s})`);
      await c2.close();
    }

    // 1. Sessions : le banc n'a pas de caster, la liste est vide.
    await ouvrir(p, 'sessions.html');
    eq(await p.title(), 'RTKC Hub — Sessions', 'sessions : titre de l\'onglet');
    eq(await main(p).locator('h1').textContent(), 'Sessions', 'sessions : titre');
    ok(await vis(p).locator('.tabs a[aria-current="page"]').count() === 1, 'sessions : onglet Réseau actif');
    eq(await vis(p).locator('.subs a.on').getAttribute('href'), 'sessions.html', 'sessions : sous-onglet actif');
    await sousEteint(p, 'sessions');
    eq(await main(p).locator('.vide .vt').textContent(), 'Rien encore enregistré', 'sessions : état vide (aucune session sur le hub)');
    const puces = main(p).locator(':scope > div:not(.ph):not(.g) > a');
    eq(await puces.count(), 4, 'sessions : quatre puces');
    await puces.nth(1).click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main > div:not(.ph):not(.g) > a')[1].getAttribute('aria-current') === 'true');
    eq(await main(p).locator('.vide .vx').textContent(), 'Aucune session ouverte de ce genre en ce moment.', 'sessions : puce « Rovers », filtre appliqué');
    await puces.nth(0).click();

    // 1 b. Sessions ouvertes simulées (pas de caster sur le banc) : tableau, « Couper » avec confirmation.
    const fausses = [
      { caster_id: 7, kind: 'client', user_agent: 'NTRIP essai-rover/1.0', mountpoint: 'RESO_A', ip: '192.0.2.10', duration_s: 4320, sent_bytes: 4100000 },
      { caster_id: 8, kind: 'source', user_agent: 'NTRIP essai-base', mountpoint: 'RESO_A', ip: '192.0.2.20', duration_s: 90000, received_bytes: 1400000000 },
      { caster_id: 9, kind: 'hub', user_agent: 'NTRIP RtkcHub-internal/gnss-qc', mountpoint: 'RESO_A', ip: '127.0.0.1', duration_s: 600, sent_bytes: 1500 }
    ];
    const coupes = [];
    await p.route('**/api/v1/sessions?active=true*', (q) => q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(fausses) }));
    await p.route('**/api/v1/sessions/*', (q) => {
      if (q.request().method() !== 'DELETE') return q.continue();
      coupes.push(q.request().url());
      return q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify({ result: { result: 1 } }) });
    });
    await ouvrir(p, 'sessions.html');
    const rangs = main(p).locator('.g > section:first-child tbody tr');
    eq(await rangs.count(), 3, 'sessions simulées : trois lignes');
    eq(await rangs.nth(0).locator('td').allTextContents(), ['rover', 'essai-rover/1.0', 'RESO_A', '192.0.2.10', '1 h 12', '4,1 Mo', 'Couper'], 'sessions simulées : ligne du rover');
    eq(await rangs.nth(1).locator('td').allTextContents(), ['source', 'RESO_A', '—', '192.0.2.20', '1 j', '1,4 Go', 'Couper'], 'sessions simulées : ligne de la source');
    eq(await rangs.nth(2).locator('td').allTextContents(), ['interne', 'gnss-qc', 'RESO_A', 'local', '0 h 10', '1,5 ko', ''], 'sessions simulées : interne, sans « Couper »');
    eq(await main(p).locator('.g > section:first-child h2 + span').textContent(), '3 sur 3', 'sessions simulées : compte');
    p.reponse = false;
    await rangs.nth(0).locator('button').click();
    await p.waitForTimeout(300);
    ok(p.dialogues.length === 1 && /Couper la session rover essai-rover\/1\.0 \(192\.0\.2\.10\)/.test(p.dialogues[0]) && coupes.length === 0, 'sessions : « Couper » refusé à la confirmation, rien envoyé');
    p.reponse = true;
    await rangs.nth(0).locator('button').click();
    eq(await message(p, /coupée/), 'Session coupée.', 'sessions : « Couper » confirmé, message');
    ok(coupes.length === 1 && /\/api\/v1\/sessions\/7$/.test(coupes[0]), 'sessions : DELETE /api/v1/sessions/7 envoyé');
    // Téléphone : liste au lieu du tableau.
    await p.setViewportSize({ width: 360, height: 800 });
    await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) main table'));
    ok(await main(p).locator('.g > section:first-child > div[style*="border-top"]').count() === 3, 'sessions au téléphone : liste de trois lignes, sans tableau');
    await p.setViewportSize({ width: 1440, height: 900 });
    // Liste illisible : état « inconnu » et « Réessayer ».
    await p.unroute('**/api/v1/sessions?active=true*');
    await p.route('**/api/v1/sessions?active=true*', (q) => q.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"panne simulée"}' }));
    await ouvrir(p, 'sessions.html');
    eq(await main(p).locator('.vide .vt').textContent(), 'Donnée inconnue', 'sessions : liste illisible, état « inconnu »');
    await p.unroute('**/api/v1/sessions?active=true*');
    await main(p).locator('.vide a.va').click();
    await p.waitForFunction(() => /Rien encore/.test((document.querySelector('[data-lang]:not([hidden]) main .vide .vt') || {}).textContent || ''));
    ok(true, 'sessions : « Réessayer » relit le hub');
    await p.unroute('**/api/v1/sessions/*');

    // 2. Flux de corrections : cartes remplies par le hub.
    const ov = (await api(p, 'GET', '/api/v1/overview')).j;
    const vbs = (await api(p, 'GET', '/api/v1/vbs')).j;
    const ssr = (await api(p, 'GET', '/api/v1/ssr')).j;
    await ouvrir(p, 'flux.html');
    eq(await main(p).locator('h1').textContent(), 'Flux de corrections', 'flux : titre');
    await sousEteint(p, 'flux');
    const cartes = main(p).locator('.g > a.p');
    eq(await cartes.count(), 4, 'flux : quatre cartes');
    const actives = Number(ov.bases_by_state && ov.bases_by_state.active) || 0;
    eq(await cartes.nth(0).locator(':scope > span').nth(1).textContent(), actives + (actives > 1 ? ' points de montage' : ' point de montage'), 'flux : bases en service (overview du hub)');
    eq(await cartes.nth(1).locator(':scope > span').nth(1).textContent(), vbs.mountpoint, 'flux : point de montage du VBS (hub)');
    ok(/éteint/.test(await cartes.nth(1).locator(':scope > span').nth(3).textContent()), 'flux : VBS éteint sur ce hub');
    eq(await cartes.nth(2).locator(':scope > span').nth(1).textContent(), ssr.config.output_mountpoint, 'flux : point de montage du SSR combiné (hub)');
    eq(await cartes.nth(3).locator(':scope > span').nth(1).textContent(), ssr.config.ginan_mountpoint, 'flux : point de montage de Ginan (hub)');
    ok(await main(p).locator('svg[role="img"] path').count() === 8 && await main(p).locator('svg[role="img"] rect').count() === 7, 'flux : schéma (7 nœuds, 8 liaisons)');
    await cartes.nth(1).click();
    await p.waitForURL(/\/vigie\/vbs\.html$/);
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main .offcard'));
    // 3. VBS éteint : page « fonction éteinte » avec le moyen de l'allumer.
    eq(await main(p).locator('h1').textContent(), 'VBS (station virtuelle)', 'vbs : carte du flux → page VBS');
    eq(await main(p).locator('.offcard h2').textContent(), 'Cette fonction est éteinte sur ce hub.', 'vbs : fonction éteinte');
    ok(/VBS_ENABLE=1/.test(await main(p).locator('.offcard').textContent()), 'vbs : dit comment l\'allumer (VBS_ENABLE=1)');
    eq(await vis(p).locator('.subs a.on').getAttribute('href'), 'vbs.html', 'vbs : sous-onglet actif, au cadenas');
    await main(p).locator('.offcard button').click();
    // Manuel des opérateurs à /manuel (propre au hub C) : il reste là quand la page publique Aide est éteinte.
    await p.waitForURL(/\/manuel$/);
    ok(/id="securite-des-pages"/.test(await p.content()) && !/est éteinte sur ce hub/.test(await p.content()), 'vbs : « En savoir plus dans le manuel » ouvre le manuel des opérateurs (/manuel)');
    await ouvrir(p, 'flux.html');
    const ssrVigie = await p.evaluate(() => Vigie.faite('ssr.html'));
    await main(p).locator('.g > a.p').nth(2).click();
    await p.waitForURL(ssrVigie ? /\/vigie\/ssr\.html$/ : /\/#\/moteur\/ssr$/);
    ok(true, 'flux : carte SSR → page SSR ' + (ssrVigie ? 'de Vigie (ssr.html)' : 'de l\'ancienne interface (page Vigie pas encore faite)'));

    // 4. Caster : bandeau, onglets, réglages lus et écrits par le hub, états éteints du banc.
    await ouvrir(p, 'caster.html');
    eq(await main(p).locator('h1').textContent(), 'Réglages du caster', 'caster : titre');
    await sousEteint(p, 'caster');
    const bande = await main(p).locator('section.p.c12').first().textContent();
    ok(/Caster injoignable/.test(bande), 'caster : pastille « Caster injoignable » (pas de caster sur le banc)');
    ok(/Sessions/.test(bande) && /Débit sortant/.test(bande) && /Sourcetable/.test(bande) && /Dernier rechargement/.test(bande), 'caster : bandeau (sessions, débit, sourcetable, dernier rechargement)');
    const onglets = main(p).locator('nav[aria-label] a');
    eq(await onglets.count(), 5, 'caster : cinq onglets');
    eq(await main(p).locator('nav[aria-label] a[aria-current="page"]').textContent(), 'Ports et chiffrement', 'caster : onglet par défaut');
    let reglages = (await api(p, 'GET', '/api/v1/caster/settings')).j;
    const reg = (cle) => reglages.settings.find((s) => s.key === cle);
    const fs = (titre) => main(p).locator('fieldset.fs').filter({ hasText: titre });
    // Double authentification du compte admin (aucune sur le banc) : « demandée aux opérateurs » ne lui est
    // pas permise (il s'enfermerait dehors) ; « Prendre les choix recommandés » ne la prend pas.
    const totpAdmin = (await api(p, 'GET', '/api/v1/auth/totp')).j;
    eq(totpAdmin.enabled, false, 'caster : compte admin du banc sans double authentification');
    const prenables = reglages.to_apply.filter((x) => !(x.key === 'mfa' && x.recommended === 'staff'));
    // Ports : le banc ne règle pas HUB_CASTER_YAML → fonction éteinte, raison vraie en français simple,
    // détail technique dans l'infobulle seulement.
    eq(reg('ports').reason, 'caster_yaml_unset', 'caster : ports, raison du hub (HUB_CASTER_YAML absent)');
    let t = await fs('Ports d’écoute').textContent();
    ok(/Fonction éteinte/.test(t) && /mise à jour du hub/.test(t) && !/HUB_CASTER_YAML/.test(t), 'caster : ports en « Fonction éteinte », dit quoi faire sans nom de variable');
    ok(await fs('Ports d’écoute').locator('.cs-tech[title*="HUB_CASTER_YAML"]').count() >= 1, 'caster : ports, variable HUB_CASTER_YAML dans l\'infobulle technique');
    eq(await fs('Ports d’écoute').locator('input[type=radio]:not([disabled])').count(), 0, 'caster : ports, aucun choix cliquable');
    t = await fs('Certificat du port chiffré').textContent();
    ok(/Éteint/.test(t) && /certificat automatique n’est pas permis/.test(t), 'caster : certificat automatique éteint (non permis par le propriétaire)');
    // Certificat : sans fichier installé, aucun choix n'est coché (avant : « Fichier fourni par vous » coché).
    eq(await fs('Certificat du port chiffré').locator('input[type=radio]:checked').count(), 0, 'caster : certificat absent, aucun choix coché');
    ok(/aucun certificat n’est installé/.test(t), 'caster : certificat absent, dit simplement');
    t = await fs('Versions NTRIP acceptées').textContent();
    ok(/Fonction éteinte/.test(t) && /NTRIP 1\.0 et 2\.0/.test(t), 'caster : versions NTRIP éteintes, raison vraie');
    eq((t.match(/accepte toujours NTRIP 1\.0 et 2\.0/g) || []).length, 1, 'caster : versions NTRIP, raison dite une seule fois');
    // Aucun nom technique dans les textes visibles des onglets de réglages (infobulles à part).
    const techniques = /HUB_[A-Z_]+|CASTER_AUTH_HASH|ALERT_SILENT|fullchain|privkey|\.pem\b|caster\.yaml|source\.auth|SHA-512|géré par le hub/;
    for (const k of [0, 1, 3]) {
      await onglets.nth(k).click();
      await p.waitForFunction((n) => document.querySelectorAll('[data-lang]:not([hidden]) main nav[aria-label] a')[n].getAttribute('aria-current') === 'page', k);
      const vu = await main(p).locator('.g').last().innerText();
      ok(!techniques.test(vu), 'caster : onglet ' + k + ', aucun nom technique visible (' + ((vu.match(techniques) || [])[0] || '') + ')');
      // Textes d'au moins 13 px dans les cartes des réglages et le panneau de droite.
      const petit = await main(p).locator('.g').last().evaluate((g) => {
        let min = 99, quoi = '';
        g.querySelectorAll('*').forEach((e) => {
          if (![...e.childNodes].some((n) => n.nodeType === 3 && n.nodeValue.trim())) return;
          const f = parseFloat(getComputedStyle(e).fontSize);
          if (f < min) { min = f; quoi = e.textContent.trim().slice(0, 30); }
        });
        return [min, quoi];
      });
      ok(petit[0] >= 13, 'caster : onglet ' + k + ', textes ≥ 13 px (plus petit : ' + petit[0] + ' px, « ' + petit[1] + ' »)');
      // Compteur « N réglages » sur une seule ligne, à côté du long titre du panneau de droite.
      if (k !== 2) {
        const h = await main(p).locator('.g > section.c4 h2 + span').evaluate((e) => [e.getClientRects().length, e.getBoundingClientRect().height, parseFloat(getComputedStyle(e).lineHeight) || 20]);
        ok(h[1] <= h[2] * 1.5, 'caster : onglet ' + k + ', compteur du panneau « Ce que changera » sur une ligne (' + h[1] + ' px)');
      }
    }
    await onglets.nth(1).click();
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main nav[aria-label] a')[1].getAttribute('aria-current') === 'page');
    ok(/Ce que changera/.test(await main(p).locator('.g > section.c4 h2').textContent()), 'caster : panneau « Ce que changera »');
    eq(await main(p).locator('.g > section.c4 s').count(), prenables.length, 'caster : « Ce que changera » = réglages à changer selon le hub, que ce compte peut prendre');
    ok(/pas changé : activez d’abord votre double authentification/.test(await main(p).locator('.g > section.c4').textContent()), 'caster : « Ce que changera » dit pourquoi la double authentification ne sera pas changée');
    // Chaque clic a une réponse visible près du choix : choix éteint → raison et quoi faire, sans requête.
    const ecritures = [];
    p.on('request', (rq) => { if (rq.method() === 'PUT' && /caster\/settings/.test(rq.url())) ecritures.push(rq.postData()); });
    const retour = (cle) => main(p).locator('[data-retour="' + cle + '"]');
    const visible = async (loc) => { const b = await loc.boundingBox(); const v = p.viewportSize(); return !!b && b.height > 0 && b.y >= 0 && b.y + b.height <= v.height; };
    await fs('Ports d’écoute').locator('label').nth(1).click({ force: true });
    await p.waitForFunction(() => /aucun certificat/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="ports"]') || {}).textContent || ''));
    ok(await visible(retour('ports')), 'caster : clic sur « 443 chiffré » éteint → raison affichée dans la carte, à l\'écran');
    await fs('Versions NTRIP acceptées').locator('label').nth(1).click({ force: true });
    await p.waitForFunction(() => /ne se règle pas/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="ntrip_versions"]') || {}).textContent || ''));
    ok(true, 'caster : clic sur « 2.0 seulement » éteint → raison affichée');

    eq(ecritures.length, 0, 'caster : clics sur des choix éteints ou déjà pris, aucune écriture');
    // Régénérer, puis recharger sans couper : deux boutons, confirmation, réponse du hub (échec sans caster).
    // Confirmations : fenêtre de la page (#cs-demande), jamais window.confirm (qu'un navigateur peut bloquer).
    const natives = p.dialogues.length;
    const fenetre = () => p.locator('#cs-demande');
    const repondre = async (oui) => {
      await fenetre().waitFor();
      const txt = await fenetre().innerText();
      await fenetre().locator(oui ? '[data-oui]' : '[data-non]').click();
      await fenetre().waitFor({ state: 'detached' });
      return txt;
    };
    const boutons = main(p).locator('section.p.c12 > span > button');
    eq(await boutons.count(), 2, 'caster : deux boutons (régénérer, recharger)');
    await boutons.nth(0).click();
    ok(/Réécrire la configuration du caster/.test(await repondre(true)), 'caster : « Régénérer la sourcetable » demande confirmation');
    let rep = await message(p, /^(Échec : |Configuration)/);
    ok(/injoignable/.test(rep) || /^Configuration/.test(rep), 'caster : réponse du hub affichée (' + rep + ')');
    await main(p).locator('section.p.c12 > span > button').nth(1).click();
    ok(/Recharger le caster/.test(await repondre(true)), 'caster : « Recharger sans couper » demande confirmation');
    await p.waitForFunction(() => { const b = document.querySelectorAll('[data-lang]:not([hidden]) main section.p.c12 > span > button')[1]; return b && !b.disabled; });
    await p.waitForLoadState('networkidle');
    rep = await message(p, /^(Échec : |Caster rechargé)/);
    ok(/injoignable/.test(rep), 'caster : rechargement, réponse du hub (' + rep + ')');
    // « Prendre les choix recommandés » : la confirmation liste les changements ; refusée, rien ne change.
    await main(p).locator('.ph a[href="#"]').click();
    const q = await repondre(false);
    ok(prenables.length > 0 && prenables.every((x) => q.includes(({ wrong_passwords: 'Mots de passe faux', mfa: 'Comptes sans 2e facteur', silent_source_s: 'Source muette' })[x.key] || x.key)),
      'caster : « Prendre les choix recommandés » liste les ' + prenables.length + ' changement(s)');
    ok(!/Comptes sans 2e facteur/.test(q), 'caster : « Prendre les choix recommandés » ne prend pas la double authentification (compte sans elle)');
    await p.waitForTimeout(300);
    eq((await api(p, 'GET', '/api/v1/caster/settings')).j.to_apply, reglages.to_apply, 'caster : confirmation refusée, rien ne change');
    // Accès et sécurité : mots de passe des sources (variable), mots de passe faux (écrit), double authentification.
    await onglets.nth(0).click();
    await p.waitForFunction(() => document.querySelector('#cs-pub'));
    t = await fs('Mots de passe des sources').textContent();
    ok(/configuration du serveur/.test(t) && !/CASTER_AUTH_HASH|SHA-512|source\.auth/.test(t) && await fs('Mots de passe des sources').locator('input[type=radio]:not([disabled])').count() === 0, 'caster : mots de passe des sources, fixés par la configuration du serveur (dit simplement)');
    ok(await fs('Mots de passe des sources').locator('.cs-tech[title*="CASTER_AUTH_HASH"]').count() === 1, 'caster : mots de passe des sources, variable dans l\'infobulle technique');
    await fs('Mots de passe des sources').locator('label').nth(1).click({ force: true });
    await p.waitForFunction(() => /configuration du serveur/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="auth_hash"]') || {}).textContent || ''));
    ok(await visible(retour('auth_hash')), 'caster : clic sur « En clair » (fixé par le serveur) → raison affichée à l\'écran');
    const mdp = reg('wrong_passwords'), avant = mdp.current;
    const jamais = mdp.choices.findIndex((c) => c.value === 'never');
    await fs('Mots de passe faux').locator('label').nth(mdp.choices.findIndex((c) => c.value === avant)).click();
    await p.waitForFunction(() => /déjà le réglage en service/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="wrong_passwords"]') || {}).textContent || ''));
    eq(ecritures.length, 0, 'caster : clic sur le choix déjà en service → « déjà le réglage en service », sans écriture');
    // Clic réel à la souris sur un choix permis : enregistré (PUT), résultat dans la carte, à l'écran.
    {
      const lab = fs('Mots de passe faux').locator('label').nth(jamais);
      await lab.scrollIntoViewIfNeeded();
      const b = await lab.boundingBox();
      await p.mouse.click(b.x + b.width / 2, b.y + b.height / 2);
    }
    await p.waitForFunction(() => /Enregistré/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="wrong_passwords"]') || {}).textContent || ''));
    eq((await retour('wrong_passwords').textContent()).replace(/\u00a0/g, ' ').trim(), 'Enregistré : « Jamais bloquer ». S’applique tout de suite.', 'caster : mots de passe faux → « Jamais », depuis la page, résultat dans la carte');
    ok(await visible(retour('wrong_passwords')), 'caster : résultat de l\'enregistrement à l\'écran (pas en haut de la page)');
    eq(ecritures[ecritures.length - 1], JSON.stringify({ wrong_passwords: 'never' }), 'caster : clic → PUT {wrong_passwords: never}');
    reglages = (await api(p, 'GET', '/api/v1/caster/settings')).j;
    eq(reg('wrong_passwords').current, 'never', 'caster : relu dans le hub (never)');
    await p.waitForFunction((j) => { const l = document.querySelectorAll('[data-lang]:not([hidden]) fieldset[data-cle="wrong_passwords"] input[type=radio]'); return l[j] && l[j].checked; }, jamais);
    ok(true, 'caster : choix coché = réglage du hub');
    // Données qui changent pendant que la page est ouverte : le réglage change dans le hub (comme par un
    // autre administrateur) ; la relecture des 30 s refait la page et le montre ; un clic juste après
    // répond encore et enregistre (PUT).
    const prog = mdp.choices.findIndex((c) => c.value === 'progressive');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: 'progressive' })).s, 200, 'caster : le réglage change dans le hub pendant que la page est ouverte');
    await p.waitForFunction((k) => { const x = document.querySelector('[data-lang]:not([hidden]) fieldset[data-cle="wrong_passwords"] label[data-i="' + k + '"] input'); return !!x && x.checked; }, prog, { timeout: 40000 });
    ok(true, 'caster : la relecture des 30 s montre le changement fait ailleurs');
    const avantClic = ecritures.length;
    await fs('Mots de passe faux').locator('label').nth(jamais).click();
    await p.waitForFunction(() => /Enregistré/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="wrong_passwords"]') || {}).textContent || ''));
    ok(ecritures.length === avantClic + 1 && await fs('Mots de passe faux').locator('input[type=radio]').nth(jamais).isChecked(), 'caster : clic juste après la relecture → enregistré, réponse dans la carte, choix coché');
    await fs('Mots de passe faux').locator('label').nth(mdp.choices.findIndex((c) => c.value === avant)).click();
    await p.waitForFunction(() => /Enregistré/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="wrong_passwords"]') || {}).textContent || ''));
    reglages = (await api(p, 'GET', '/api/v1/caster/settings')).j;
    eq(reg('wrong_passwords').current, avant, 'caster : réglage remis (' + avant + ')');
    // Double authentification « demandée aux opérateurs » : refusée tant que le compte qui clique ne l'a pas,
    // avec la raison dans la carte, sans confirmation ni écriture (le hub refuse aussi : mfa_self_required).
    const nE = ecritures.length, nD = p.dialogues.length;
    const staff = reg('mfa').choices.findIndex((c) => c.value === 'staff');
    await fs('Comptes sans 2e facteur').locator('label').nth(staff).click({ force: true });
    await p.waitForFunction(() => /propre compte/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="mfa"]') || {}).textContent || ''));
    ok(await visible(retour('mfa')), 'caster : double authentification sans la sienne → raison à l\'écran');
    ok(ecritures.length === nE && p.dialogues.length === nD, 'caster : double authentification sans la sienne → ni confirmation ni écriture');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { mfa: 'staff' })).j.code, 'mfa_self_required', 'caster : le hub refuse aussi (mfa_self_required)');
    // Le compte active sa double authentification : le choix devient permis et demande confirmation.
    const setup = (await api(p, 'POST', '/api/v1/auth/totp/setup', { password: a.mdp })).j;
    eq((await api(p, 'POST', '/api/v1/auth/totp/enable', { code: totp(setup.secret) })).s, 200, 'caster : double authentification du compte admin activée');
    const fenetreTotp = Math.floor(Date.now() / 30000);
    await p.reload({ waitUntil: 'networkidle' });
    await onglets.nth(0).click();
    await fs('Comptes sans 2e facteur').waitFor();
    await fs('Comptes sans 2e facteur').locator('label').nth(staff).click();
    await fenetre().waitFor();
    ok(/double authentification/.test(await fenetre().innerText()), 'caster : double authentification demandée → avertissement dans la fenêtre de la page');
    // La fenêtre reste ouverte alors que les données changent dans le hub.
    const mdpAvantFen = (await api(p, 'GET', '/api/v1/caster/settings')).j.settings.find((s) => s.key === 'wrong_passwords').current;
    const autreMdp = mdp.choices.find((c) => c.value !== mdpAvantFen).value;
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: autreMdp })).s, 200, 'caster : un réglage change dans le hub, fenêtre ouverte');
    // La coquille ne relit pas pendant qu'une fenêtre est ouverte (occupe()) : après plus de 30 s, la fenêtre
    // est toujours là ; fermée, la relecture reprend et montre le changement fait ailleurs.
    await p.waitForTimeout(32000);
    ok(await fenetre().isVisible(), 'caster : fenêtre de confirmation toujours ouverte après plus de 30 s');
    await repondre(false);
    await p.waitForFunction((k) => { const x = document.querySelector('[data-lang]:not([hidden]) fieldset[data-cle="wrong_passwords"] label[data-i="' + k + '"] input'); return !!x && x.checked; }, mdp.choices.findIndex((c) => c.value === autreMdp), { timeout: 40000 });
    ok(true, 'caster : fenêtre fermée, la relecture reprend et montre le changement fait ailleurs');
    await p.waitForFunction(() => /Rien n’a changé/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="mfa"]') || {}).textContent || ''));
    eq((await api(p, 'GET', '/api/v1/caster/settings')).j.settings.find((s) => s.key === 'mfa').current, 'optional', 'caster : avertissement refusé, rien ne change (dit dans la carte)');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: mdpAvantFen })).s, 200, 'caster : réglage des mots de passe faux remis');
    // Retour à l'état du banc (compte admin sans double authentification), pour la suite des essais.
    while (Math.floor(Date.now() / 30000) === fenetreTotp) await p.waitForTimeout(1000); // un code ne sert qu'une fois
    eq((await api(p, 'POST', '/api/v1/auth/totp/disable', { password: a.mdp, code: totp(setup.secret) })).s, 200, 'caster : double authentification du compte admin retirée (état du banc)');
    // Page d'état publique et accords.
    ok(!(await p.locator('#cs-pub').isChecked()), 'caster : page publique éteinte au départ (hub)');
    await p.locator('#cs-pub').check();
    ok(/Pas encore enregistré/.test(await retour('publique').textContent()), 'caster : case cochée → « Pas encore enregistré : cliquez Enregistrer »');
    // La page se refait (ici après un clic sur un choix éteint) : la case cochée reste cochée jusqu'à « Enregistrer ».
    await fs('Mots de passe des sources').locator('label').nth(1).click({ force: true });
    await p.waitForFunction(() => /configuration du serveur/.test((document.querySelector('[data-lang]:not([hidden]) [data-retour="auth_hash"]') || {}).textContent || ''));
    ok(await p.locator('#cs-pub').isChecked(), 'caster : case « Publier » toujours cochée après un nouveau rendu de la page (brouillon gardé)');
    await p.locator('#cs-pub-ok').click();
    eq(await message(p, /enregistré/), 'Réglage enregistré.', 'caster : page publique publiée');
    eq((await api(p, 'GET', '/api/v1/public-status/settings')).j.enabled, true, 'caster : relu dans le hub (enabled)');
    await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main a[target="_blank"]').length > 0, null, { timeout: 5000 }).catch(() => null);
    eq(await main(p).locator('a[target="_blank"]').count(), 1, 'caster : lien « Ouvrir la page publique »');
    ok(/1 base\(s\) sur 2/.test(await main(p).locator('fieldset').last().textContent()), 'caster : accords des propriétaires (1 sur 2)');
    await p.locator('#cs-retirer-0').click();
    ok(/Retirer RESO_B/.test(await repondre(true)), 'caster : « Retirer l\'accord » demande confirmation');
    await p.waitForFunction(() => !document.querySelector('#cs-retirer-0'));
    eq(p.dialogues.length, natives, 'caster : aucune fenêtre window.confirm du navigateur');
    eq((await api(p, 'GET', '/api/v1/public-status/consent')).j.bases.find((b) => b.mountpoint === 'RESO_B').enabled, false, 'caster : accord retiré, relu dans le hub');
    await p.locator('#cs-pub').uncheck();
    await p.locator('#cs-pub-ok').click();
    await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) main a[target="_blank"]'));
    eq((await api(p, 'GET', '/api/v1/public-status/settings')).j.enabled, false, 'caster : page publique éteinte, relue dans le hub');
    // Limites : source muette, écrite depuis la page, lue par la collecte.
    await onglets.nth(3).click();
    await p.waitForFunction(() => /Source muette/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
    const muette = reg('silent_source_s');
    ok(/signalée/.test(await fs('Source muette').first().textContent()) && /ne coupe rien/.test(await fs('Source muette').first().textContent()), 'caster : source muette, dit que le hub signale sans couper');
    t = await fs('Source muette : que faire').textContent();
    ok(/Éteint/.test(t) && /accord du propriétaire/.test(t) && !/HUB_CASTER_COUPURE_AUTO/.test(t), 'caster : « Couper » éteint, raison vraie (accord du propriétaire), sans nom de variable');
    ok(await fs('Source muette : que faire').locator('.cs-tech[title*="HUB_CASTER_COUPURE_AUTO=1"]').count() === 1, 'caster : « Couper », variable dans l\'infobulle technique');
    eq(await fs('Source muette : que faire').locator('input[type=radio]:not([disabled])').count(), 1, 'caster : seul « Signaler » est cliquable');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { silent_source_action: 'cut' })).s, 403, 'caster : « Couper » refusé par le hub (403)');
    await fs('Source muette').first().locator('label').nth(muette.choices.findIndex((c) => c.value === 30)).click();
    await p.waitForFunction(() => /Enregistré : « Signalée après 30 s ». S’applique dans la minute\./.test(((document.querySelector('[data-lang]:not([hidden]) [data-retour="silent_source_s"]') || {}).textContent || '').replace(/\u00a0/g, ' ')));
    reglages = (await api(p, 'GET', '/api/v1/caster/settings')).j;
    eq(reg('silent_source_s').current, 30, 'caster : source muette → 30 s, relue dans le hub');
    // Sourcetable : fichiers écrits par le hub, sources, points virtuels, inspecteur, détails.
    await onglets.nth(2).click();
    await p.waitForFunction(() => document.querySelector('#cs-mp'));
    const fichiers = await main(p).locator('section').filter({ hasText: 'Fichiers écrits par le hub' }).locator('tbody td.m').allTextContents();
    eq(fichiers, reglages.files.map((f) => f.name), 'caster : fichiers écrits par le hub');
    ok(await main(p).locator('.vide').count() >= 1, 'caster : sources locales inconnues (caster injoignable)');
    await p.fill('#cs-mp', 'pas bon');
    await p.locator('#cs-ecouter').click();
    eq(await message(p, /invalide/), 'Point de montage invalide.', 'caster : inspecteur, point de montage refusé');
    await p.fill('#cs-mp', 'RESO_A');
    await p.fill('#cs-s', '1');
    await p.locator('#cs-ecouter').click();
    ok(/injoignable/.test(await message(p, /injoignable|Trames/)), 'caster : inspecteur, réponse du hub (caster injoignable)');
    ok(await main(p).locator('details summary').count() >= 1, 'caster : détails techniques');
    // Journal : les changements faits ci-dessus, du plus récent au plus ancien, avec leur auteur.
    await onglets.nth(4).click();
    await p.waitForFunction(() => /Journal/.test(document.querySelector('[data-lang]:not([hidden]) main nav a[aria-current]').textContent));
    const lignes = await main(p).locator('tbody tr').allTextContents();
    // 7 changements : « Jamais » (page), « progressif » (API, comme un autre administrateur), « Jamais »
    // (page, après la relecture), retour au réglage d'origine (page), aller-retour par l'API pendant la
    // fenêtre de confirmation, source muette (page).
    ok(lignes.length === 7 && /Source muette/.test(lignes[0]) && lignes.slice(1).every((l) => /Mots de passe faux/.test(l)) && lignes.every((l) => /admin/.test(l)), 'caster : journal des 7 changements, auteur admin');

    // 5. Transformations : création, modification, arrêt, démarrage, suppression.
    await ouvrir(p, 'transformations.html');
    eq(await main(p).locator('h1').textContent(), 'Transformations', 'transformations : titre');
    await sousEteint(p, 'transformations');
    eq(await main(p).locator('.vide .vt').textContent(), 'Rien encore enregistré', 'transformations : aucune au départ');
    ok(await p.locator('#tr-nom').count() === 1 && await p.locator('#tr-ok').textContent() === 'Créer la transformation', 'transformations : formulaire de création ouvert');
    ok(await p.locator('#tr-mps option[value="RESO_A"]').count() === 1, 'transformations : points de montage du hub proposés');
    await p.fill('#tr-nom', 'position de référence');
    await p.fill('#f443187', 'RESO_A');
    await p.fill('#f641586', 'RESO_A');
    await p.locator('#tr-ok').click();
    eq(await message(p, /différer/), 'Le point publié doit différer de la source.', 'transformations : cible = source refusée');
    await p.fill('#f641586', 'RESO_A_C');
    await p.locator('#tr-ok').click();
    eq(await message(p, /créée/), 'Transformation créée.', 'transformations : créée');
    let liste = (await api(p, 'GET', '/api/v1/transforms')).j;
    ok(liste.length === 1 && liste[0].name === 'position de référence' && liste[0].source_mount === 'RESO_A' && liste[0].target_mount === 'RESO_A_C' &&
      liste[0].enabled === true && liste[0].rules.position_from_reference === true, 'transformations : relue dans le hub');
    const tr = main(p).locator('.g > section:first-child tbody tr');
    eq(await tr.count(), 1, 'transformations : une ligne');
    eq(await tr.first().locator('td').first().textContent(), 'RESO_A → RESO_A_C', 'transformations : flux');
    // Interrupteurs : MSM7 coupé, éphémérides espacées, nom changé.
    await tr.first().locator('button').first().click();
    await p.waitForFunction(() => document.querySelector('#tr-ok') && document.querySelector('#tr-ok').textContent === 'Enregistrer');
    // Interrupteurs de la maquette (nom qui dit l'état), annoncés comme interrupteurs pour un opérateur
    // (rôle « switch », aria-checked ; décision du 16/12/2026), maniables à la souris et au clavier.
    eq(await p.getAttribute('#tr-msm7', 'data-on'), 'true', 'transformations : MSM7 gardé au départ');
    eq(await p.getAttribute('#tr-msm7', 'role'), 'switch', 'transformations : interrupteur de rôle « switch »');
    eq(await p.getAttribute('#tr-msm7', 'aria-checked'), 'true', 'transformations : aria-checked « true » au départ');
    eq(await p.getAttribute('#tr-glo', 'aria-checked'), await p.getAttribute('#tr-glo', 'data-on'), 'transformations : aria-checked = état (GLONASS)');
    eq(await p.getAttribute('#tr-msm7', 'aria-label'), 'Garder les messages MSM7 : activé', 'transformations : nom de l\'interrupteur avec son état');
    await p.locator('#tr-msm7').click();
    await p.waitForFunction(() => document.querySelector('#tr-msm7').getAttribute('data-on') === 'false');
    eq(await p.getAttribute('#tr-msm7', 'aria-label'), 'Garder les messages MSM7 : coupé', 'transformations : nom de l\'interrupteur suit l\'état');
    eq(await p.getAttribute('#tr-msm7', 'aria-checked'), 'false', 'transformations : aria-checked suit l\'état (clic)');
    eq(await p.getAttribute('#tr-msm7', 'role'), 'switch', 'transformations : rôle « switch » gardé après le clic');
    ok(await p.evaluate(() => document.activeElement.id) === 'tr-msm7', 'transformations : interrupteur, focus gardé');
    await p.keyboard.press('Shift+Tab');
    await p.keyboard.press('Tab');
    ok(await p.evaluate(() => document.activeElement.id) === 'tr-msm7', 'transformations : interrupteur atteint par Tab');
    await p.locator('#tr-eph').focus();
    await p.keyboard.press('Space');
    await p.waitForFunction(() => document.querySelector('#tr-eph').getAttribute('data-on') === 'true');
    ok(true, 'transformations : interrupteur au clavier (Espace)');
    eq(await p.getAttribute('#tr-eph', 'aria-checked'), 'true', 'transformations : aria-checked suit l\'état (clavier)');
    await p.fill('#tr-nom', 'référence, sans MSM7');
    await p.locator('#tr-ok').click();
    eq(await message(p, /modifiée/), 'Transformation modifiée ; elle redémarre avec les nouvelles règles.', 'transformations : enregistrée');
    liste = (await api(p, 'GET', '/api/v1/transforms')).j;
    ok(liste[0].name === 'référence, sans MSM7' && liste[0].rules.drop_types.includes(1077) && Number(liste[0].rules.min_interval_s['1019']) === 60,
      'transformations : nom et règles relus dans le hub (MSM7 retirés, éphémérides à 60 s)');
    // Règles (JSON) invalides.
    await p.locator('details summary').click();
    await p.fill('#tr-json', '{"inconnue": 1}');
    await p.locator('#tr-json').dispatchEvent('change');
    ok(/invalides/.test(await message(p, /invalides/)), 'transformations : règles JSON invalides refusées');
    await p.locator('#tr-annuler').click();
    // Arrêter, puis supprimer (proposé seulement pour une transformation arrêtée).
    ok(await p.locator('#tr-suppr').count() === 0, 'transformations : « Supprimer » absent tant qu\'elle tourne');
    await tr.first().locator('button').nth(1).click();
    eq(await message(p, /arrêtée/), 'Transformation arrêtée.', 'transformations : arrêtée');
    eq((await api(p, 'GET', '/api/v1/transforms')).j[0].enabled, false, 'transformations : arrêt relu dans le hub');
    ok(/arrêtée/.test(await tr.first().locator('td').nth(2).textContent()), 'transformations : état « arrêtée »');
    await tr.first().locator('button').nth(1).click();
    eq(await message(p, /démarrée/), 'Transformation démarrée.', 'transformations : démarrée');
    eq((await api(p, 'GET', '/api/v1/transforms')).j[0].enabled, true, 'transformations : démarrage relu dans le hub');
    // Téléphone : la liste de la maquette n'a pas de boutons ; choix et marche dans la partie ajoutée.
    await p.setViewportSize({ width: 360, height: 800 });
    await ouvrir(p, 'transformations.html');
    eq(await main(p).locator('.g > section:first-child').first().locator('button').count(), 0, 'transformations (téléphone) : liste sans boutons, comme la maquette');
    eq(await p.locator('#tr-choix option:checked').textContent(), 'RESO_A → RESO_A_C', 'transformations (téléphone) : transformation choisie');
    await p.locator('#tr-marche').click();
    eq(await message(p, /arrêtée/), 'Transformation arrêtée.', 'transformations (téléphone) : arrêtée');
    eq((await api(p, 'GET', '/api/v1/transforms')).j[0].enabled, false, 'transformations (téléphone) : arrêt relu dans le hub');
    ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'transformations (téléphone) : rien ne dépasse en largeur');
    await p.setViewportSize({ width: 1440, height: 900 });
    await ouvrir(p, 'transformations.html');
    p.reponse = false;
    await p.locator('#tr-suppr').click();
    await p.waitForTimeout(300);
    eq((await api(p, 'GET', '/api/v1/transforms')).j.length, 1, 'transformations : suppression refusée à la confirmation');
    p.reponse = true;
    await p.locator('#tr-suppr').click();
    eq(await message(p, /supprimée/), 'Transformation supprimée.', 'transformations : supprimée');
    eq((await api(p, 'GET', '/api/v1/transforms')).j.length, 0, 'transformations : suppression relue dans le hub');

    // 6. Anglais et téléphone : une page du groupe.
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await p.setViewportSize({ width: 360, height: 800 });
    await ouvrir(p, 'caster.html');
    eq(await main(p).locator('h1').textContent(), 'Caster settings', 'anglais : caster');
    ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : rien ne dépasse en largeur (caster)');
    // Au téléphone, la réponse à un clic s'écrit dans la carte cliquée et reste à l'écran (avant : en haut
    // de la page, hors de l'écran).
    {
      const vue = async (sel) => { const b = await p.locator(sel).boundingBox(); return !!b && b.height > 0 && b.y >= 0 && b.y + b.height <= 800; };
      const clicSouris = async (sel) => { const l = p.locator(sel); await l.scrollIntoViewIfNeeded(); const b = await l.boundingBox(); await p.mouse.click(b.x + b.width / 2, b.y + b.height / 2); };
      const R = (cle) => '[data-lang]:not([hidden]) [data-retour="' + cle + '"]';
      await clicSouris('[data-lang]:not([hidden]) fieldset[data-cle="ports"] label[data-i="1"]');
      await p.waitForFunction((sel) => (document.querySelector(sel) || {}).textContent, R('ports'));
      await p.waitForTimeout(300);
      ok(await vue(R('ports')), 'téléphone : clic sur un port éteint → raison dans la carte, à l\'écran');
      await main(p).locator('nav[aria-label] a').nth(0).click();
      const mp = (await api(p, 'GET', '/api/v1/caster/settings')).j.settings.find((x) => x.key === 'wrong_passwords');
      const k = mp.choices.findIndex((c) => c.value !== mp.current);
      await clicSouris('[data-lang]:not([hidden]) fieldset[data-cle="wrong_passwords"] label[data-i="' + k + '"]');
      await p.waitForFunction((sel) => /Saved/.test((document.querySelector(sel) || {}).textContent || ''), R('wrong_passwords'));
      await p.waitForTimeout(300);
      ok(await vue(R('wrong_passwords')), 'téléphone : choix enregistré → résultat dans la carte, à l\'écran');
      eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: mp.current })).s, 200, 'téléphone : réglage remis');
    }
    await ouvrir(p, 'vbs.html');
    eq(await main(p).locator('.offcard h2').textContent(), 'This feature is off on this hub.', 'anglais : VBS éteint');
    await ctx.close();

    // 7. Lecteur : pas de « Couper », pas de boutons de transformation, pas de réglages de page publique.
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'admin', a.mdp);
    r = await api(p, 'POST', '/api/v1/users', { username: 'essai-reseau-lecteur', password: 'MotDePasseLecteurFactice-03', role: 'viewer' });
    ok(r.s === 200 || r.s === 201, `compte lecteur créé (${r.s})`);
    await ctx.close();
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'essai-reseau-lecteur', 'MotDePasseLecteurFactice-03');
    await ouvrir(p, 'transformations.html');
    ok(await main(p).locator('.ph button').count() === 0, 'lecteur : pas de « Nouvelle transformation »');
    await ouvrir(p, 'caster.html');
    ok(await main(p).locator('section.p.c12 > span > button').count() === 0 && await main(p).locator('.ph a[href="#"]').count() === 0, 'lecteur : ni « Régénérer », ni « Recharger », ni « Prendre les choix recommandés »');
    ok(await main(p).locator('fieldset.fs input[type=radio]:not([disabled])').count() === 0, 'lecteur : réglages montrés, non modifiables');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: 'never' })).s, 403, 'lecteur : PUT des réglages refusé (403)');
    eq((await api(p, 'POST', '/api/v1/caster/hot-reload')).s, 403, 'lecteur : rechargement refusé (403)');
    await main(p).locator('nav[aria-label] a').nth(2).click();
    await p.waitForFunction(() => /Fichiers/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
    ok(await p.locator('#cs-mp').count() === 0, 'lecteur : pas d\'inspecteur');
    await ctx.close();
    // Opérateur : régénère et recharge, mais ne change pas les réglages (administrateur seulement).
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'admin', a.mdp);
    r = await api(p, 'POST', '/api/v1/users', { username: 'essai-reseau-operateur', password: 'MotDePasseOperateurFactice-4', role: 'operator' });
    ok(r.s === 200 || r.s === 201, `compte opérateur créé (${r.s})`);
    await ctx.close();
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'essai-reseau-operateur', 'MotDePasseOperateurFactice-4');
    await ouvrir(p, 'caster.html');
    eq(await main(p).locator('section.p.c12 > span > button').count(), 2, 'opérateur : « Régénérer » et « Recharger sans couper »');
    ok(await main(p).locator('.ph a[href="#"]').count() === 0 && await main(p).locator('fieldset.fs input[type=radio]:not([disabled])').count() === 0, 'opérateur : réglages non modifiables');
    eq((await api(p, 'PUT', '/api/v1/caster/settings', { wrong_passwords: 'never' })).s, 403, 'opérateur : PUT des réglages refusé (403)');
    eq((await api(p, 'POST', '/api/v1/caster/hot-reload')).s, 502, 'opérateur : rechargement permis, caster injoignable (502)');
    await ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-reseau : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
