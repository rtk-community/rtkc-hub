// SPDX-License-Identifier: AGPL-3.0-or-later
// Audit du groupe « Système » de l'interface Vigie (c/rtkc-hub/vigie/audit/systeme.md) : les
// éléments que l'essai de la page (scripts/test-hub-vigie-systeme.cjs) ne touchait pas encore sont
// cliqués ou remplis ici, dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/essai_vigie_ui.py (base jetable, 127.0.0.1 seulement), et leur effet est relu
// au hub (API), pas seulement dans le message affiché. Chaque chiffre vérifié est comparé à la
// réponse de l'API.
// Aucune action réelle : les demandes à la machine sont enregistrées puis annulées (aucun agent ne
// les lit) ; le contrôle local de bascule n'a pas de contrôleur ici (aucune commande possible) ; la
// vérification d'un accès DNS (appel au fournisseur) n'est pas cliquée.
// Usage : node scripts/audit-vigie-systeme.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         --jeton-agent JETON --essais-bascule FICHIER (FAILOVER_TRANSITIONS_FILE du hub)
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const crypto = require('crypto');
const fs = require('fs');
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a['jeton-agent'] || !a['essais-bascule'] || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/audit-vigie-systeme.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --jeton-agent JETON --essais-bascule FICHIER');
    process.exit(2);
  }
  return a;
}

// Code TOTP (RFC 6238 : SHA-1, 30 s, 6 chiffres) d'un secret en base32.
function totp(b32) {
  const al = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567';
  let bits = '';
  for (const c of b32.replace(/=+$/, '').toUpperCase()) bits += al.indexOf(c).toString(2).padStart(5, '0');
  const cle = Buffer.from(bits.match(/.{8}/g).map((b) => parseInt(b, 2)));
  const t = Buffer.alloc(8);
  t.writeBigUInt64BE(BigInt(Math.floor(Date.now() / 30000)));
  const h = crypto.createHmac('sha1', cle).update(t).digest();
  const o = h[h.length - 1] & 15;
  return String(((h.readUInt32BE(o) & 0x7fffffff) % 1000000)).padStart(6, '0');
}

let n = 0;
function eq(obtenu, attendu, quoi) {
  n++;
  assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »');
  console.log('ok    audit ' + quoi);
}
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    audit ' + quoi);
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
  async function aller(p, nom) {
    await p.goto(HUB + '/vigie/' + nom, { waitUntil: 'networkidle' });
    await p.locator('[data-lang]:not([hidden]) main h1').first().waitFor();
  }
  const V = (p) => p.locator('[data-lang]:not([hidden])');
  const M = (p) => V(p).locator('main');
  const dlg = (p) => V(p).locator('.dlg');
  const bouton = (loc, nom) => loc.getByRole('button', { name: nom, exact: true });
  const section = (p, titre) => M(p).locator('section').filter({ has: p.locator('h2', { hasText: titre }) });
  async function cliquerPuis(p, loc, methode, motif) {
    const rep = p.waitForResponse((r) => r.request().method() === methode && motif.test(new URL(r.url()).pathname));
    await loc.click();
    const r = await rep;
    await p.waitForResponse((x) => x.request().method() === 'GET' && new URL(x.url()).pathname === '/api/v1/me', { timeout: 3000 }).catch(() => null);
    await p.waitForTimeout(300);
    return r;
  }
  // Toutes les écritures que la page envoie (méthode et chemin), pour prouver qu'un bouton n'envoie rien.
  function ecritures(p) {
    const l = [];
    p.on('request', (r) => { if (r.method() !== 'GET' && new URL(r.url()).hostname === '127.0.0.1') l.push(r.method() + ' ' + new URL(r.url()).pathname); });
    return l;
  }

  try {
    const ctx = await contexte();
    const p = await page(ctx);
    const envois = ecritures(p);
    await connecter(p, 'admin', a.mdp);

    // ================= Serveur =================
    const releve = {
      cpu_pct: 12.5, load_1: 0.4, temp_c: 48.2, mem_used_pct: 37, swap_used_pct: 1, disk_used_pct: 55, net_rx_bps: 12000, net_tx_bps: 34000, throttled: false,
      data: { disks: [{ mount: '/', device: '/dev/sda1', fs: 'ext4', total_bytes: 500000000000, free_bytes: 225000000000, used_pct: 55 }],
        ifaces: [{ name: 'eth0', state: 'up', rx_bytes: 1000, tx_bytes: 2000, rx_errors: 0, tx_errors: 0, rx_dropped: 0 }],
        containers: [{ name: 'hub-essai-1', service: 'service-essai', image: 'image-essai', state: 'running', health: 'healthy', cpu_pct: 3.2, mem_bytes: 120000000, restarts: 0, image_version: null }],
        uptime_s: 200000, clock: { synchronized: true, state: 'ok', maxerror_ms: 12, esterror_ms: 0.25, offset_ms: 0.1, reason: 'kernel_ntp_status' } },
      inventory: { hostname: 'essai', os: 'Debian 12', kernel: '6.1', model: 'Machine d’essai', cpus: 4, mem_total_bytes: 8000000000, docker: '27.1', hub_version: '0.1.0', arch: 'aarch64' },
      updates: { apt_count: 3, reboot_required: false, hub_rev: 'abc1234', hub_branch: 'main', hub_behind: 0 },
      last_action: { action: 'upgrade', started_at: '2026-01-01T10:00:50Z', finished_at: '2026-01-01T10:02:30Z', ok: true, output: 'sortie-audit: 3 paquets mis à jour' }
    };
    const r0 = await fetch(HUB + '/api/v1/host/report', { method: 'POST', headers: { 'content-type': 'application/json', 'x-host-token': a['jeton-agent'] }, body: JSON.stringify(releve) });
    ok(r0.status === 200 || r0.status === 204, 'serveur : relevé de la machine accepté (' + r0.status + ')');
    await aller(p, 'serveur.html');
    const host = (await api(p, 'GET', '/api/v1/host')).j;
    // Tuiles : chaque chiffre comparé au relevé gardé par le hub.
    const tuile = async (nom) => M(p).locator('.mes .me').filter({ has: p.locator('.mh', { hasText: nom }) }).textContent();
    const l = host.last;
    ok((await tuile('Processeur')).includes(String(Math.round(l.cpu_pct))) && (await tuile('Processeur')).includes('4 cœurs'), 'serveur : tuile Processeur = relevé (' + l.cpu_pct + ' %, ' + host.state.inventory.cpus + ' cœurs)');
    ok((await tuile('Mémoire')).includes(String(Math.round(l.mem_used_pct))), 'serveur : tuile Mémoire = relevé (' + l.mem_used_pct + ' %)');
    ok((await tuile('Disque')).includes(String(Math.round(l.disk_used_pct))) && (await tuile('Disque')).includes('libre : 225 Go'), 'serveur : tuile Disque = relevé (' + l.disk_used_pct + ' %, 275 Go utilisés sur 500)');
    ok((await tuile('Température')).includes(String(Math.round(l.temp_c))) && (await tuile('Température')).includes('pas de ralentissement'), 'serveur : tuile Température = relevé (' + l.temp_c + ' °C, sans bridage)');
    ok((await M(p).textContent()).includes('Allumée depuis 2 jours'), 'serveur : tuile Allumé depuis = relevé (' + l.data.uptime_s + ' s = 2 jours)');
    ok((await M(p).locator('.fic').textContent()).includes('à l’heure · 0,25 ms'), 'serveur : erreur de l’horloge écrite à la française (0,25)');
    // Courbe sur 24 h : une valeur du processeur et de la mémoire, tracée à la hauteur de l'API.
    const hist = (await api(p, 'GET', '/api/v1/host/history?hours=24')).j;
    for (const [mesure, cle] of [['cpu', 'cpu_pct'], ['mem', 'mem_used_pct']]) {
      const dernier = hist.points.filter((q) => typeof q[cle] === 'number').at(-1);
      const y = (149 - dernier[cle] / 100 * 146).toFixed(1);
      const tuileMesure = M(p).locator('.me.m-' + mesure);
      await tuileMesure.click();
      const courbe = M(p).locator('.med.m-' + mesure + ' svg[role="img"] path.li2');
      ok(await courbe.count() === 1 && (await courbe.getAttribute('d')).endsWith(' ' + y),
        'serveur : courbe 24 h ' + mesure + ' tracée depuis l’historique du hub (y = ' + y + ')');
      await tuileMesure.click();
    }
    await M(p).locator('.me.m-disk').click();
    ok((await M(p).locator('.med.m-disk').textContent()).includes('225 Go sur 500'), 'serveur : 275 Go utilisés sur 500');
    // Base de données : la plus grosse table et sa taille viennent de /api/v1/host.
    const t0 = host.db && host.db.tables && host.db.tables[0];
    ok(t0 && (await M(p).locator('.med.m-disk').textContent()).includes(t0.table), 'serveur : tables de la base = réponse du hub (première : ' + (t0 && t0.table) + ')');
    // Sécurité des pages : violations signalées = /api/v1/security/csp.
    const csp = (await api(p, 'GET', '/api/v1/security/csp')).j;
    await aller(p, 'pages-publiques.html');
    eq(await p.locator('#pp-avance [role=switch]').getAttribute('aria-checked'), String(csp.mode === 'bloquant'), 'serveur : mode de la sécurité des pages = réponse du hub');
    // Violations signalées : un rapport de navigateur envoyé au hub, puis le tableau relu.
    await fetch(HUB + '/api/v1/security/csp-reports', { method: 'POST', headers: { 'content-type': 'application/csp-report' },
      body: JSON.stringify({ 'csp-report': { 'document-uri': HUB + '/vigie/serveur.html', 'violated-directive': 'img-src', 'effective-directive': 'img-src',
        'blocked-uri': 'https://exemple.invalid/x.png', disposition: 'enforce', 'original-policy': "img-src 'self'" } }) });
    const csp2 = (await api(p, 'GET', '/api/v1/security/csp')).j;
    await aller(p, 'pages-publiques.html');
    await p.locator('#pp-avance summary').click();
    const lignesCsp = await p.locator('#pp-avance').locator('tbody tr').count();
    ok(csp2.reports.length >= 1 && lignesCsp === csp2.reports.length, 'serveur : violations signalées = relevé du hub (' + csp2.reports.length + ' ligne(s), ' + csp2.reports_total + ' rapport(s))');
    await aller(p, 'secours.html#etat');
    // Redondance : état lu au hub.
    const red = (await api(p, 'GET', '/api/v1/host/redundancy')).j;
    ok(red.state === 'unconfigured' && (await section(p, 'Redondance').textContent()).includes('Non configurée'), 'serveur : redondance « Non configurée » = état du hub (' + red.state + ')');
    // Mettre à jour le système : demande enregistrée, puis annulée par « Annuler la demande ».
    await aller(p, 'mises-a-jour.html');
    await bouton(M(p), 'Mettre à jour le système').click();
    ok((await dlg(p).textContent()).includes('apt-get upgrade'), 'serveur : « Mettre à jour le système » demande confirmation');
    eq(await dlg(p).locator('h2').textContent(), 'Installer les mises à jour du système maintenant ?', 'serveur : confirmation explicite de l\'installation');
    ok(await bouton(dlg(p), 'Annuler').evaluate((b) => b === document.activeElement), 'serveur : la confirmation s\'ouvre sur « Annuler » (Entrée ne confirme rien)');
    await cliquerPuis(p, bouton(dlg(p), 'Installer maintenant'), 'POST', /\/host\/request$/);
    eq((await api(p, 'GET', '/api/v1/host')).j.state.request, 'upgrade', 'serveur : mise à jour du système demandée, relue au hub');
    ok((await M(p).textContent()).includes('Demande en attente'), 'serveur : demande en attente affichée');
    await cliquerPuis(p, bouton(M(p), 'Annuler la demande'), 'DELETE', /\/host\/request$/);
    ok(!(await api(p, 'GET', '/api/v1/host')).j.state.request, 'serveur : « Annuler la demande » retire la demande au hub');
    await aller(p, 'serveur.html');
    eq(await bouton(M(p), 'Mettre à jour le hub').count(), 0, 'serveur : le hub se met à jour depuis sa page, un seul endroit');
    eq(await M(p).locator('.aut a[href="mises-a-jour.html"]').count(), 1, 'serveur : lien vers Système › Mises à jour');
    // Voir la sortie : texte de la dernière action relevée par l'agent.
    await bouton(M(p), 'Voir le compte rendu').click();
    eq((await dlg(p).locator('pre').textContent()), host.state.last_action.output, 'serveur : « Voir la sortie » montre la sortie gardée par le hub');
    await bouton(dlg(p), 'Fermer').click();
    // Contrôle local de bascule : sans contrôleur, rien n'est envoyé.
    await aller(p, 'secours.html#etat');
    const avant = envois.length;
    const ctl = (await api(p, 'GET', '/api/v1/host/redundancy/control')).j;
    await bouton(section(p, 'Redondance'), 'Contrôle local de bascule…').click();
    await section(p, 'Redondance').locator('.msg').waitFor({ timeout: 3000 });
    ok(!ctl.available && (await section(p, 'Redondance').textContent()).includes('aucune commande envoyée') && envois.slice(avant).every((e) => !/redundancy\/control/.test(e)),
      'serveur : contrôle local de bascule indisponible = réponse du hub (available ' + ctl.available + '), aucune commande envoyée');
    // Remettre les choix recommandés, puis enregistrer : relu au hub.
    const bc0 = (await api(p, 'GET', '/api/v1/bascule/controle')).j;
    const autre = { actif: true, facteur_docker: 7, facteur_sauvegardes: 3, reserve_mo: 100, seuil_disque_pct: 80, conservation_jours: 10, lignes_max_empreinte: 5, tables_prevues: ['_sqlx_migrations', 'sessions'] };
    eq((await api(p, 'PUT', '/api/v1/bascule/controle', autre)).s, 200, 'serveur : contrôle de bascule mis hors des choix recommandés (API)');
    eq((await api(p, 'GET', '/api/v1/bascule/controle')).j.settings.facteur_docker, 7, 'secours : valeur enregistrée avant rechargement');
    await p.reload({ waitUntil: 'networkidle' });
    eq(await p.inputValue('#bc-facteur_docker'), '7', 'serveur : réglage du contrôle de bascule relu dans la page');
    await bouton(section(p, 'Contrôle de bascule'), 'Remettre les choix recommandés').click();
    eq([await p.inputValue('#bc-facteur_docker'), await p.inputValue('#bc-reserve_mo'), await p.inputValue('#bc-tables'), await p.inputValue('#bc-actif')], ['5', '9000', '_sqlx_migrations', 'non'],
      'serveur : « Remettre les choix recommandés » remplit les valeurs recommandées');
    await cliquerPuis(p, bouton(section(p, 'Contrôle de bascule'), 'Enregistrer'), 'PUT', /\/bascule\/controle$/);
    const bc1 = (await api(p, 'GET', '/api/v1/bascule/controle')).j;
    const reg = bc1.reglages || bc1;
    ok(JSON.stringify(reg).includes('"facteur_docker":5') && JSON.stringify(reg).includes('"reserve_mo":9000') && JSON.stringify(reg).includes('"actif":false'),
      'serveur : choix recommandés enregistrés, relus au hub' + (bc0 ? '' : ''));

    // ================= Comptes et droits =================
    // Compte d'essai « aud » avec double vérification (activée par l'API, comme par la personne).
    const mdpAud = 'MotDePasseAudit-0001';
    eq((await api(p, 'POST', '/api/v1/users', { username: 'aud', role: 'viewer', password: mdpAud })).s >= 200, true, 'comptes : compte « aud » créé (API)');
    const ctxA = await contexte();
    const pa = await page(ctxA);
    await connecter(pa, 'aud', mdpAud);
    // Deuxième appareil de « aud », connecté avant la double vérification.
    const ctxA2 = await contexte();
    const pa2 = await page(ctxA2);
    await connecter(pa2, 'aud', mdpAud);
    const su = (await api(pa, 'POST', '/api/v1/auth/totp/setup', { password: mdpAud })).j;
    const en = await api(pa, 'POST', '/api/v1/auth/totp/enable', { code: totp(su.secret) });
    ok(en.s === 200 && en.j.recovery_codes.length === 10, 'comptes : double vérification de « aud » activée (API)');
    // Votre compte (aud) : nouveaux codes de secours, puis désactivation, par la page.
    await aller(pa, 'comptes.html');
    await bouton(M(pa), 'Double vérification…').click();
    await pa.fill('#dv-mdp', mdpAud);
    // Un code de secours (le code de l'application vient de servir : le hub refuse de le rejouer).
    await pa.fill('#dv-code', en.j.recovery_codes[0]);
    await cliquerPuis(pa, bouton(dlg(pa), 'Nouveaux codes de secours'), 'POST', /\/totp\/recovery$/);
    const nouveaux = (await dlg(pa).locator('span').allTextContents()).map((t) => t.trim()).filter((t) => /^[A-Za-z0-9-]{6,}$/.test(t) && !/^Code/.test(t));
    ok((await dlg(pa).textContent()).includes('Code 10') && nouveaux.length === 10 && !en.j.recovery_codes.some((c) => nouveaux.includes(c)), 'comptes : « Nouveaux codes de secours » montre 10 codes neufs');
    await bouton(dlg(pa), 'Fermer').click();
    const codeNeuf = (await api(pa, 'GET', '/api/v1/auth/totp')).j;
    eq(codeNeuf.recovery_left, 10, 'comptes : nouveaux codes relus au hub (10 restants)');
    // Appareils connectés : l'onglet liste les sessions du hub ; déconnexion d'une autre session.
    await aller(pa, 'comptes.html');
    const ss = (await api(pa, 'GET', '/api/v1/me/sessions')).j.sessions;
    await M(pa).locator('nav a', { hasText: 'Appareils connectés' }).click();
    const seuls = M(pa).locator('#cpt-appareils').getByRole('button', { name: /^Déconnecter : / });
    await M(pa).locator('#cpt-appareils').waitFor();
    eq(await M(pa).locator('#cpt-appareils tbody tr').count(), ss.length, 'comptes : une ligne par session du hub');
    eq(await seuls.count(), ss.filter((s) => !s.current).length, 'comptes : « Appareils connectés » liste les sessions du hub (' + ss.length + ')');
    ok(ss.length === 2, 'comptes : deux appareils de « aud » au hub');
    {
      await cliquerPuis(pa, seuls.first(), 'DELETE', /\/me\/sessions\//);
      eq((await api(pa, 'GET', '/api/v1/me/sessions')).j.sessions.length, ss.length - 1, 'comptes : session déconnectée depuis l’onglet, relue au hub');
    }
    await M(pa).locator('.sections-comptes a[href="#personnes"]').click();
    // Désactivation de la double vérification par la page.
    await bouton(M(pa), 'Double vérification…').click();
    await pa.fill('#dv-mdp', mdpAud);
    await pa.fill('#dv-code', nouveaux[0]);
    await cliquerPuis(pa, bouton(dlg(pa), 'Désactiver'), 'POST', /\/totp\/disable$/);
    ok(!(await api(pa, 'GET', '/api/v1/auth/totp')).j.enabled, 'comptes : double vérification désactivée par la page, relue au hub');
    // Réactivée par l'API pour essayer « Retirer la double vérification » (administrateur).
    const su2 = (await api(pa, 'POST', '/api/v1/auth/totp/setup', { password: mdpAud })).j;
    eq((await api(pa, 'POST', '/api/v1/auth/totp/enable', { code: totp(su2.secret) })).s, 200, 'comptes : double vérification de « aud » réactivée (API)');
    await ctxA.close();
    await ctxA2.close();
    await aller(p, 'comptes.html');
    // Onglets : seule la partie choisie est affichée, le focus reste sur l'onglet.
    await M(p).locator('nav a', { hasText: 'Rôles et droits' }).click();
    await p.waitForTimeout(300);
    eq([await p.evaluate(() => document.activeElement.getAttribute('href')), await M(p).locator('section h2').allTextContents()], ['#roles', ['Ce que permet chaque rôle']], 'comptes : onglet « Rôles et droits », sa partie seule');
    // Les comptes IA sont sur la page « Assistant IA » : un lien simple reste ici.
    eq([await M(p).locator('nav a', { hasText: 'Comptes IA' }).count(), await M(p).getByRole('link', { name: 'Comptes des IA extérieures' }).getAttribute('href')], [0, 'agents.html#exterieures'], 'comptes : plus d’onglet « Comptes IA », un lien vers « Assistant IA »');
    await M(p).locator('nav a', { hasText: 'Personnes' }).click();
    const audId = (await api(p, 'GET', '/api/v1/users')).j.find((u) => u.username === 'aud').id;
    await section(p, 'Personnes').getByRole('button', { name: 'Modifier aud' }).click();
    await bouton(dlg(p), 'Retirer la double vérification').click();
    await cliquerPuis(p, bouton(dlg(p), 'Retirer la double vérification'), 'POST', /\/totp\/reset$/);
    ok(!(await api(p, 'GET', '/api/v1/users')).j.find((u) => u.id === audId).totp, 'comptes : « Retirer la double vérification » relu au hub');
    // État « désactivé » puis « actif » : relu au hub, et le compte désactivé ne peut plus entrer.
    await section(p, 'Personnes').getByRole('button', { name: 'Modifier aud' }).click();
    await p.selectOption('#cpt-etat', 'off');
    await cliquerPuis(p, bouton(dlg(p), 'Enregistrer'), 'PATCH', /\/api\/v1\/users\/\d+$/);
    ok((await api(p, 'GET', '/api/v1/users')).j.find((u) => u.id === audId).disabled === true, 'comptes : compte désactivé par la page, relu au hub');
    const ctxB = await contexte();
    const pb = await page(ctxB);
    await pb.goto(HUB + '/vigie/connexion.html');
    ok((await api(pb, 'POST', '/api/v1/auth/login', { username: 'aud', password: mdpAud })).s !== 200, 'comptes : un compte désactivé ne peut plus se connecter');
    await ctxB.close();
    await section(p, 'Personnes').getByRole('button', { name: 'Modifier aud' }).click();
    await p.selectOption('#cpt-etat', 'on');
    await cliquerPuis(p, bouton(dlg(p), 'Enregistrer'), 'PATCH', /\/api\/v1\/users\/\d+$/);
    ok((await api(p, 'GET', '/api/v1/users')).j.find((u) => u.id === audId).disabled === false, 'comptes : compte réactivé par la page, relu au hub');
    // Refuser une proposition d'un compte IA.
    await aller(p, 'comptes.html#ia');
    await p.waitForURL(/\/agents\.html#exterieures$/);
    await bouton(M(p), 'Nouveau compte IA').click();
    await p.fill('#ia-nom', 'audit');
    await p.fill('#ia-missions', 'relire');
    await cliquerPuis(p, bouton(dlg(p), 'Créer'), 'POST', /\/api\/v1\/agents$/);
    const jeton = (await dlg(p).textContent()).match(/ai1\.[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+/)[0];
    await bouton(dlg(p), 'Fermer').click();
    const pr = await fetch(HUB + '/api/v1/agent/proposals', { method: 'POST', headers: { 'content-type': 'application/json', authorization: 'Bearer ' + jeton },
      body: JSON.stringify({ kind: 'note', title: 'Proposition à refuser', rationale: 'audit' }) });
    ok(pr.status === 200 || pr.status === 201, 'comptes : proposition déposée par le compte IA (' + pr.status + ')');
    await p.reload({ waitUntil: 'networkidle' });
    const prop = M(p).locator('#ag-props [data-id]').filter({ hasText: 'Proposition à refuser' });
    await cliquerPuis(p, bouton(prop, 'Refuser'), 'POST', /\/reject$/);
    const pend = (await api(p, 'GET', '/api/v1/agent/proposals?status=pending')).j.proposals;
    const rej = (await api(p, 'GET', '/api/v1/agent/proposals?status=rejected')).j;
    ok(pend.length === 0 && JSON.stringify(rej).includes('Proposition à refuser'), 'comptes : « Refuser » relu au hub (proposition refusée)');

    // ================= Données =================
    // Chaque interrupteur allumé d'un clic, puis relu dans la page rechargée (qui lit
    // chaque route de réglage du hub) ; puis tout coupé (confirmation), relu de même.
    await aller(p, 'systeme-donnees.html');
    const coupes = await M(p).getByRole('switch', { name: / : coupé$/ }).evaluateAll((e) => e.map((x) => x.getAttribute('aria-label')));
    // Aucun réglage météo ici : une ligne mène à Réseau › Météo et ionosphère (audit-vigie-meteo.cjs les essaie).
    eq(coupes.filter((c) => /SINEX|EPN|ROTI|Kp|Open-Meteo/.test(c)), [], 'données : aucun interrupteur SINEX-TRO, EPN, ROTI, Kp ni Open-Meteo');
    eq(await M(p).locator('#sd-tro, #sd-epn, #sd-masque, #sd-kp').count(), 0, 'données : aucun champ de réglage météo');
    eq(await M(p).locator('a[href="meteo.html"]').textContent(), 'Météo et ionosphère : réglages dans Réseau', 'données : une ligne mène à la page Météo et ionosphère');
    const meteoAvant = JSON.stringify([(await api(p, 'GET', '/api/v1/meteo/sinex-tro/settings')).j, (await api(p, 'GET', '/api/v1/meteo/epn/settings')).j, (await api(p, 'GET', '/api/v1/meteo/iono/settings')).j]);
    const envoisDonnees = [];
    const ecoute = (r) => { if (r.request().method() === 'PUT') envoisDonnees.push(new URL(r.url()).pathname + ' ' + r.status()); };
    p.on('response', ecoute);
    for (const nom of coupes) {
      await M(p).getByRole('switch', { name: nom, exact: true }).click();
      await M(p).getByRole('switch', { name: nom.replace(/coupé$/, 'activé'), exact: true }).waitFor({ timeout: 20000 }).catch(() => null);
    }
    p.off('response', ecoute);
    const msgDonnees = (await M(p).locator('.msg').allTextContents()).join(' | ') + ' ; champs refusés : ' +
      (await M(p).locator('.fd.bad').evaluateAll((e) => e.map((x) => x.textContent.trim().replace(/\s+/g, ' ')))).join(' | ') + ' ; focus : ' + await p.evaluate(() => document.activeElement && document.activeElement.id);
    await aller(p, 'systeme-donnees.html');
    const restent = await M(p).getByRole('switch', { name: / : coupé$/ }).evaluateAll((e) => e.map((x) => x.getAttribute('aria-label')));
    console.log('      données : envois ' + envoisDonnees.join(', ') + (restent.length ? ' ; restent coupés : ' + restent.join(', ') + ' ; message : ' + msgDonnees : ''));
    ok(coupes.length >= 11 && envoisDonnees.length === coupes.length && envoisDonnees.every((e) => / 200$/.test(e)), 'données : ' + coupes.length + ' interrupteurs envoyés au hub, chaque route répond 200 (' + envoisDonnees.length + ' routes)');
    eq(restent, [], 'données : chaque interrupteur allumé est relu allumé dans la page rechargée');
    const bs = (await api(p, 'GET', '/api/v1/bases-settings')).j;
    const vj = (await api(p, 'GET', '/api/v1/vbs/journal/settings')).j;
    ok(bs.journal === true && JSON.stringify(vj).includes('true'), 'données : relu aux routes (journal des bases, journal de vbsd)');
    eq(JSON.stringify([(await api(p, 'GET', '/api/v1/meteo/sinex-tro/settings')).j, (await api(p, 'GET', '/api/v1/meteo/epn/settings')).j, (await api(p, 'GET', '/api/v1/meteo/iono/settings')).j]), meteoAvant,
      'données : tout allumer ici ne touche aucun réglage météo');
    const allumes = await M(p).getByRole('switch', { name: / : activé$/ }).evaluateAll((e) => e.map((x) => x.getAttribute('aria-label')));
    let confirmes = 0;
    for (const nom of allumes) {
      await M(p).getByRole('switch', { name: nom, exact: true }).click();
      if (await dlg(p).count()) { confirmes++; await dlg(p).getByRole('button', { name: /^(Couper et effacer|Arrêter l’enregistrement)$/ }).click(); }
      await M(p).getByRole('switch', { name: nom.replace(/activé$/, 'coupé'), exact: true }).waitFor({ timeout: 20000 }).catch(() => null);
    }
    ok(confirmes >= 10, 'données : couper ce qui efface des données demande confirmation (' + confirmes + ' sur ' + allumes.length + ')');
    await aller(p, 'systeme-donnees.html');
    eq(await M(p).getByRole('switch', { name: / : activé$/ }).count(), 0, 'données : chaque interrupteur coupé est relu coupé');

    // ================= Mises à jour =================
    await aller(p, 'mises-a-jour.html');
    const hubSec = section(p, 'Hub');
    ok((await hubSec.textContent()).includes('3') && (await hubSec.textContent()).includes('Paquets du système'), 'mises à jour : paquets à mettre à jour = relevé (' + releve.updates.apt_count + ')');
    await bouton(hubSec, 'Compte rendu').click();
    ok((await dlg(p).textContent()).includes(releve.last_action.output), 'mises à jour : « Compte rendu » montre la sortie gardée par le hub');
    await bouton(dlg(p), 'Fermer').click();
    await bouton(hubSec, 'Mettre à jour le système').click();
    eq(await dlg(p).locator('h2').textContent(), 'Installer les mises à jour du système maintenant ?', 'mises à jour : confirmation explicite de l\'installation');
    ok(await bouton(dlg(p), 'Annuler').evaluate((b) => b === document.activeElement), 'mises à jour : la confirmation s\'ouvre sur « Annuler »');
    await cliquerPuis(p, bouton(dlg(p), 'Installer maintenant'), 'POST', /\/host\/request$/);
    eq((await api(p, 'GET', '/api/v1/host')).j.state.request, 'upgrade', 'mises à jour : mise à jour du système demandée, relue au hub');
    await cliquerPuis(p, bouton(section(p, 'Hub'), 'Annuler la demande'), 'DELETE', /\/host\/request$/);
    ok(!(await api(p, 'GET', '/api/v1/host')).j.state.request, 'mises à jour : demande annulée, relue au hub');
    await section(p, 'Hub').locator('details[data-avance] summary').click();
    await bouton(section(p, 'Hub'), 'Mettre à jour le hub').click();
    await cliquerPuis(p, bouton(dlg(p), 'Mettre à jour le hub'), 'POST', /\/host\/request$/);
    eq((await api(p, 'GET', '/api/v1/host')).j.state.request, 'hub-update', 'mises à jour : mise à jour du hub demandée, relue au hub');
    await cliquerPuis(p, bouton(section(p, 'Hub'), 'Annuler la demande'), 'DELETE', /\/host\/request$/);
    ok(!(await api(p, 'GET', '/api/v1/host')).j.state.request, 'mises à jour : demande de mise à jour du hub annulée (aucune action réelle)');

    // ================= Secours : essais de bascule enregistrés par le contrôleur =================
    await aller(p, 'secours.html');
    let as = (await api(p, 'GET', '/api/v1/bascule/assistant')).j;
    ok(as.tests.state === 'unavailable' && (await M(p).textContent()).includes('inconnu : aucun relevé des essais du contrôleur'), 'secours : sans relevé du contrôleur, dernier essai « inconnu », raison donnée (' + as.tests.state + ')');
    // Fichier transitions.json tel que l'écrit deploy/failover/reporting.py (privé, 0600).
    const essais = { schema: 1, node: 'secours-b', transitions: [
      { kind: 'promote', origin: 'operator', started_unix_ms: Date.UTC(2026, 11, 10, 9, 0, 0), ended_unix_ms: Date.UTC(2026, 11, 10, 9, 0, 35) + 590, result: 'ok', generation: 3 }] };
    fs.writeFileSync(a['essais-bascule'], JSON.stringify(essais), { mode: 0o600 });
    fs.chmodSync(a['essais-bascule'], 0o600);
    await aller(p, 'secours.html');
    as = (await api(p, 'GET', '/api/v1/bascule/assistant')).j;
    const pe = as.tests.last_promote;
    ok(as.tests.state === 'recorded' && pe.duration_seconds === 35.59 && pe.started_at === '2026-12-10T09:00:00Z', 'secours : essai relu par le hub (début, 35,59 s, réussi)');
    const dej = await section(p, 'Déjà réglé').textContent();
    ok(dej.includes('réussi le 10 déc.') && dej.includes('durée 35,6 s') && dej.includes('demandé sur la machine'), 'secours : « Dernier essai de bascule » = relevé du contrôleur (« ' + dej.slice(dej.indexOf('Dernier essai')).slice(0, 90) + ' »)');
    const etape5 = (await section(p, 'Les étapes').locator('li').nth(4).textContent());
    ok(etape5.startsWith('fait :') && etape5.includes('réussi'), 'secours : étape « Essai de bascule » faite après un essai réussi');
    eq(as.automatic_failover, false, 'secours : bascule automatique toujours coupée');
    // Relevé refusé (format inattendu) : rien n'est montré, la raison est dite.
    fs.writeFileSync(a['essais-bascule'], JSON.stringify({ schema: 1, node: 'b', transitions: [{ kind: 'promote' }] }), { mode: 0o600 });
    await aller(p, 'secours.html');
    ok((await section(p, 'Déjà réglé').textContent()).includes('inconnu : le relevé des essais du contrôleur est refusé'), 'secours : relevé du contrôleur mal formé refusé, raison donnée');
    fs.unlinkSync(a['essais-bascule']);
    // « Reprendre la relecture » : la relecture notée est effacée au hub.
    await api(p, 'PUT', '/api/v1/bascule/assistant', { standby_host: 'secours.audit.example', location: 'autre_pays', isolation: 'aucun', failure_seconds: 60 });
    eq((await api(p, 'PUT', '/api/v1/bascule/assistant', { reviewed: true })).s, 200, 'secours : réponses complètes et relues (API)');
    await aller(p, 'secours.html');
    await cliquerPuis(p, bouton(M(p), 'Reprendre la relecture'), 'PUT', /\/bascule\/assistant$/);
    ok((await api(p, 'GET', '/api/v1/bascule/assistant')).j.reviewed_at === null, 'secours : « Reprendre la relecture » efface la relecture au hub');

    // ================= Casters publics : suspendre, renouveler, accès DNS, retirer =================
    await aller(p, 'casters-publics.html');
    let pcs = (await api(p, 'GET', '/api/v1/public-casters')).j.casters;
    if (!pcs.length) {
      const cc = await api(p, 'POST', '/api/v1/public-casters', { domain: 'audit.essai.example', plain_port: 2112, tls_port: 2443, contact_email: 'certificat@essai.example' });
      ok(cc.s === 200 || cc.s === 201, 'casters publics : caster d’essai créé (API, ' + cc.s + ' ' + JSON.stringify(cc.j) + ')');
      pcs = (await api(p, 'GET', '/api/v1/public-casters')).j.casters;
      await aller(p, 'casters-publics.html');
    }
    const pc = pcs[0];
    const ligne = M(p).locator('tr', { hasText: pc.domain });
    for (const [act, etat] of [['Suspendre', 'suspended'], ['Renouveler le certificat', null]]) {
      const rev0 = (await api(p, 'GET', '/api/v1/public-casters')).j.casters[0].revision;
      await bouton(ligne, 'Gérer').click();
      await dlg(p).waitFor();
      await Promise.all([p.waitForResponse((r) => /\/actions$/.test(r.url())), bouton(dlg(p), act).click()]);
      await p.waitForTimeout(500);
      const c = (await api(p, 'GET', '/api/v1/public-casters')).j.casters[0];
      ok(c.revision > rev0 && (etat === null || c.desired_state === etat), 'casters publics : « ' + act + ' » enregistré, relu au hub (révision ' + rev0 + ' → ' + c.revision + (etat ? ', ' + c.desired_state : '') + ')');
    }
    // Accès DNS associé au caster depuis sa fenêtre.
    const cr = await api(p, 'POST', '/api/v1/dns-credentials', { provider: 'cloudflare', zone: 'essai.example', credentials: { api_token: 'jeton-factice-audit' } });
    ok(cr.s === 200 || cr.s === 201, 'casters publics : accès DNS factice enregistré (API, ' + cr.s + ')');
    await aller(p, 'casters-publics.html');
    await bouton(M(p).locator('tr', { hasText: pc.domain }), 'Gérer').click();
    await dlg(p).waitFor();
    const credId = (await api(p, 'GET', '/api/v1/dns-credentials')).j.credentials[0].id;
    await p.selectOption('#pc-dns', credId);
    await Promise.all([p.waitForResponse((r) => /\/dns-access$/.test(r.url())), dlg(p).getByRole('button', { name: /^Associer/ }).click()]);
    await p.waitForTimeout(500);
    eq((await api(p, 'GET', '/api/v1/public-casters')).j.casters[0].dns_credential_id, credId, 'casters publics : accès DNS associé au caster, relu au hub');
    // Bases du caster : une base du hub ajoutée par la page, relue au hub, puis contrôlée.
    const nb = await api(p, 'POST', '/api/v1/bases', { mountpoint: 'AUDIT01' });
    ok(nb.s === 200 || nb.s === 201, 'casters publics : base AUDIT01 créée (API, ' + nb.s + ')');
    await aller(p, 'casters-publics.html');
    await bouton(M(p).locator('tr', { hasText: pc.domain }), 'Gérer').click();
    await dlg(p).waitFor();
    await p.fill('#pc-bases', 'AUDIT01');
    await Promise.all([p.waitForResponse((r) => /\/members$/.test(r.url()) && r.request().method() === 'POST'), bouton(dlg(p), 'Enregistrer les bases').click()]);
    await p.waitForTimeout(500);
    const mem1 = (await api(p, 'GET', '/api/v1/public-casters/' + encodeURIComponent(pc.id) + '/members')).j;
    ok(JSON.stringify(mem1).includes('AUDIT01'), 'casters publics : base ajoutée par la page, relue au hub');
    await aller(p, 'casters-publics.html');
    await bouton(M(p).locator('tr', { hasText: pc.domain }), 'Gérer').click();
    await dlg(p).waitFor();
    eq(await p.inputValue('#pc-bases'), 'AUDIT01', 'casters publics : bases du caster relues dans la fenêtre');
    const rd = (await api(p, 'GET', '/api/v1/public-casters/' + encodeURIComponent(pc.id) + '/readiness')).j;
    await bouton(dlg(p), 'Vérifier les bases').click();
    await p.waitForTimeout(400);
    ok((await dlg(p).locator('.msg').textContent()).includes(rd.members + ' base'), 'casters publics : « Vérifier les bases » = contrôle du hub (' + rd.members + ' base(s), admissible ' + rd.eligible + ')');
    await bouton(dlg(p), 'Fermer').click();
    // Bases du caster : un point de montage inconnu est refusé par le hub, la raison est montrée.
    await aller(p, 'casters-publics.html');
    await bouton(M(p).locator('tr', { hasText: pc.domain }), 'Gérer').click();
    await dlg(p).waitFor();
    await p.fill('#pc-bases', 'INCONNUE0');
    await Promise.all([p.waitForResponse((r) => /\/members$/.test(r.url()) && r.request().method() === 'POST'), bouton(dlg(p), 'Enregistrer les bases').click()]);
    await p.waitForTimeout(400);
    const mem = (await api(p, 'GET', '/api/v1/public-casters/' + encodeURIComponent(pc.id) + '/members')).j;
    ok(!JSON.stringify(mem).includes('INCONNUE0') && (await dlg(p).locator('.msg').count()) === 1, 'casters publics : base inconnue refusée par le hub, raison affichée, rien d’enregistré');
    await bouton(dlg(p), 'Fermer').click();
    // Retirer : confirmation, puis demande « absent » relue.
    await bouton(M(p).locator('tr', { hasText: pc.domain }), 'Gérer').click();
    await dlg(p).waitFor();
    await bouton(dlg(p), 'Retirer').click();
    await cliquerPuis(p, bouton(dlg(p), 'Retirer'), 'POST', /\/actions$/);
    eq((await api(p, 'GET', '/api/v1/public-casters')).j.casters[0].desired_state, 'absent', 'casters publics : « Retirer » confirmé, relu au hub');
    await api(p, 'POST', '/api/v1/dns-credentials/' + encodeURIComponent(credId) + '/remove', { expected_revision: (await api(p, 'GET', '/api/v1/dns-credentials')).j.credentials[0].revision });

    // ================= Toutes les pages : téléphone (360 px) en anglais =================
    // Mêmes éléments interactifs qu'à l'ordinateur en français, rien qui dépasse sur le côté, et
    // aucun texte français dans la page anglaise (mots courants qui n'existent pas en anglais).
    const PAGES = ['serveur', 'comptes', 'systeme-donnees', 'textes-legaux', 'pages-publiques', 'ginan', 'disques', 'mises-a-jour', 'secours', 'casters-publics'];
    const inventaire = (q) => q.evaluate(() => {
      const m = document.querySelector('[data-lang]:not([hidden]) main');
      return { n: m.querySelectorAll('button, a[href], input, select, textarea, [role=switch]').length, large: document.documentElement.scrollWidth, texte: m.innerText };
    });
    const ctxT = await contexte(360);
    await ctxT.addInitScript(() => { try { localStorage.setItem('rtkc.lang', 'en'); } catch (e) { /* rien */ } });
    const pt = await page(ctxT);
    await connecter(pt, 'admin', a.mdp);
    const FR = /(?:^|[\s(«“])(?:le|la|les|des|du|une|aucun|aucune|est|sont|pas|avec|pour|dans|sur|réglage|données|jours|grille|selon|continentale|ouverte|domaine|celle|celui|puis)(?=[\s,.;:!?)»”]|$)/i;
    // Valeurs venues des données (saisies ou réglées, montrées telles quelles dans les deux langues) :
    // nom de la machine du relevé d'essai, nom du réseau par défaut du hub, motifs des fenêtres de
    // maintenance saisis et cases libres des textes légaux remplies par les essais (pas les cases à
    // choix, dont le libellé est traduit).
    const fenetres = ((await api(p, 'GET', '/api/v1/maintenance/windows')).j.windows || []).map((w) => w.reason);
    const cases = ((await api(p, 'GET', '/api/v1/legal')).j.fields || []).filter((c) => !(c.options || []).length).map((c) => c.value);
    const DONNEES = [releve.inventory.model, (await api(p, 'GET', '/api/v1/branding')).j.tagline, ...fenetres, ...cases]
      .filter((v) => typeof v === 'string' && v.length >= 3).sort((x, y) => y.length - x.length);
    const francais = [];
    for (const nom of PAGES) {
      await aller(p, nom + '.html');
      await aller(pt, nom + '.html');
      await pt.waitForTimeout(300);
      const fr = await inventaire(p), en = await inventaire(pt);
      const lang = await pt.evaluate(() => document.documentElement.lang);
      const texteEn = DONNEES.reduce((t, v) => t.split(v).join(' '), en.texte);
      const mots = (texteEn.match(new RegExp(FR.source, 'gi')) || []).map((x) => x.trim());
      const lignesFr = texteEn.split('\n').filter((x) => FR.test(x)).slice(0, 4);
      console.log('      ' + nom + ' : ' + fr.n + ' éléments (ordinateur, fr), ' + en.n + ' (téléphone, en), largeur ' + en.large + (lignesFr.length ? ' ; français dans la page anglaise : ' + lignesFr.join(' ¦ ') : ''));
      ok(lang === 'en' && en.large <= 360, nom + ' : téléphone en anglais, rien ne dépasse (' + en.large + ' px)');
      eq(en.n, fr.n, nom + ' : mêmes éléments interactifs au téléphone en anglais qu’à l’ordinateur en français');
      if (mots.length) { francais.push(nom + ' : ' + lignesFr.join(' ¦ ')); }
    }
    // Page d'invitation (sans compte) au téléphone en anglais : lien incomplet expliqué en anglais.
    const ctxI = await contexte(360);
    await ctxI.addInitScript(() => { try { localStorage.setItem('rtkc.lang', 'en'); } catch (e) { /* rien */ } });
    const pi = await page(ctxI);
    await pi.goto(HUB + '/vigie/invitation.html', { waitUntil: 'networkidle' });
    const ti = await pi.locator('[data-lang]:not([hidden]) main').innerText();
    ok(ti.includes('This invitation link is incomplete') && !FR.test(ti) && await pi.evaluate(() => document.documentElement.scrollWidth) <= 360,
      'invitation : téléphone en anglais, lien incomplet expliqué en anglais, rien ne dépasse');
    await ctxI.close();
    eq(francais, [], 'aucun texte français dans les pages anglaises');
    await ctxT.close();

    await ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`audit-vigie-systeme : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
