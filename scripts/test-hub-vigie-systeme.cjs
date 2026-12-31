// SPDX-License-Identifier: AGPL-3.0-or-later
// Groupe « Système » de l'interface Vigie (/vigie/serveur.html, comptes.html, systeme-donnees.html),
// dans Chromium, contre le vrai hub C lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base
// jetable (127.0.0.1 seulement ; toute autre adresse est refusée). Politique de sécurité en mode
// bloquant : aucune violation permise, aucune erreur de script.
// Chaque fonction est essayée par la page, puis la valeur est relue au hub (et dans la page rechargée).
// Aucune action réelle sur une machine : les demandes à l'agent de la machine (nettoyage, redémarrage)
// sont seulement enregistrées par le hub puis annulées ; aucun agent ne les lit ici.
// Usage : node scripts/test-hub-vigie-systeme.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         [--jeton-agent JETON] (HOST_AGENT_TOKEN du hub, pour envoyer un relevé de machine factice)
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const crypto = require('crypto');
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-systeme.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE [--jeton-agent JETON]');
    process.exit(2);
  }
  return a;
}

// Code TOTP (RFC 6238 : SHA-1, 30 s, 6 chiffres) d'un secret en base32.
function totp(b32, decalage = 0) {
  const al = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567';
  let bits = '';
  for (const c of b32.replace(/=+$/, '').toUpperCase()) bits += al.indexOf(c).toString(2).padStart(5, '0');
  const cle = Buffer.from(bits.match(/.{8}/g).map((b) => parseInt(b, 2)));
  const t = Buffer.alloc(8);
  t.writeBigUInt64BE(BigInt(Math.floor(Date.now() / 30000) + decalage));
  const h = crypto.createHmac('sha1', cle).update(t).digest();
  const o = h[h.length - 1] & 15;
  return String(((h.readUInt32BE(o) & 0x7fffffff) % 1000000)).padStart(6, '0');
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
  const dlg = (p) => V(p).locator('.dlg');
  const bouton = (loc, nom) => loc.getByRole('button', { name: nom, exact: true });
  const section = (p, titre) => V(p).locator('main section').filter({ has: p.locator('h2', { hasText: titre }) });
  // Clique, attend la réponse de l'appel donné, puis la page relue (chaque page relit /api/v1/me en
  // premier ; une action qui ne relit rien laisse passer l'attente au bout de 3 s).
  async function cliquerPuis(p, loc, methode, motif) {
    const rep = p.waitForResponse((r) => r.request().method() === methode && motif.test(new URL(r.url()).pathname));
    await loc.click();
    const r = await rep;
    const t0 = Date.now();
    await p.waitForResponse((x) => x.request().method() === 'GET' && new URL(x.url()).pathname === '/api/v1/me', { timeout: 3000 }).catch(() => null);
    if (Date.now() - t0 < 3000) { await p.waitForTimeout(400); }
    return r;
  }

  try {
    const ctx = await contexte();
    const p = await page(ctx);
    await connecter(p, 'admin', a.mdp);

    // ---------- Serveur ----------
    if (a['jeton-agent']) {
      const releve = {
        cpu_pct: 12.5, load_1: 0.4, temp_c: 48.2, mem_used_pct: 37, swap_used_pct: 1, disk_used_pct: 55, net_rx_bps: 12000, net_tx_bps: 34000, throttled: false,
        data: { disks: [{ mount: '/', device: '/dev/sda1', fs: 'ext4', total_bytes: 500000000000, free_bytes: 225000000000, used_pct: 55 }],
          ifaces: [{ name: 'eth0', state: 'up', rx_bytes: 1000, tx_bytes: 2000, rx_errors: 0, tx_errors: 0, rx_dropped: 0 }],
          containers: [{ name: 'hub-essai-1', service: 'service-essai', image: 'image-essai', state: 'running', health: 'healthy', cpu_pct: 3.2, mem_bytes: 120000000, restarts: 0, image_version: null },
            { name: 'hub-caster-1', service: 'caster', image: 'rtkc-hub/caster:local', state: 'running', health: 'healthy', cpu_pct: 1, mem_bytes: 9000000, restarts: 0, image_version: '1.4.2' }], uptime_s: 200000,
          clock: { synchronized: true, state: 'ok', maxerror_ms: 12, esterror_ms: 0.25, offset_ms: 0.1, reason: 'kernel_ntp_status' },
          capacity: { online_cpu_ids: [0, 1, 2, 3], memory_bytes: 8000000000 },
          storage: { available: true, boot_generation: 'essai', placement_scope: 'registered_paths_only', migration_available: false, placements: [],
            disks: [{ device: '/dev/mmcblk0', kind: 'SD', transport: 'usb', size_bytes: 32000000000, dev_major_minor: '179:0', diskseq: '1', smart: 'passed', smart_reason: '',
              volumes: [{ mount: '/', total_bytes: 32000000000, free_bytes: 20000000000, used_pct: 37.5, alert: 'ok', writable: true }] }] } },
        inventory: { hostname: 'essai', os: 'Debian 12', kernel: '6.1', model: 'Machine d’essai', cpus: 4, mem_total_bytes: 8000000000, docker: '27.1', hub_version: '0.1.0', arch: 'aarch64' },
        // Données propres au hub C (décision du 16/12) : notes de la version disponible (updates.json
        // de la machine) et dernière mise à jour du hub, trop ancienne pour avoir des relevés autour.
        updates: { apt_count: 0, reboot_required: false, hub_rev: 'abc1234', hub_branch: 'main', hub_behind: 2, hub_target_rev: 'def5678', hub_target_tag: 'v0.2.0',
          hub_upcoming: [{ rev: 'def5678', subject: 'Corrige la page Serveur' }, { rev: 'aaa1111', subject: 'Ajoute les invitations' }] },
        last_action: { action: 'hub-update', started_at: '2026-01-01T10:00:50Z', finished_at: '2026-01-01T10:02:30Z', ok: true, output: 'essai' }
      };
      const r = await fetch(HUB + '/api/v1/host/report', { method: 'POST', headers: { 'content-type': 'application/json', 'x-host-token': a['jeton-agent'] }, body: JSON.stringify(releve) });
      ok(r.status === 200 || r.status === 204, 'serveur : relevé factice de la machine accepté (' + r.status + ')');
    }
    await aller(p, 'serveur.html');
    const host = (await api(p, 'GET', '/api/v1/host?detail=c')).j;
    if (a['jeton-agent']) {
      const txt = await V(p).locator('main').textContent();
      ok(txt.includes('essai · Machine d’essai') && txt.includes('4 cœurs') && txt.includes('Debian 12'), 'serveur : machine et système lus du relevé');
      ok(txt.includes('service-essai') && txt.includes('eth0'), 'serveur : conteneurs et interfaces du relevé');
      ok(host.last && host.last.cpu_pct === 12.5, 'serveur : relevé gardé par le hub');
      ok(txt.includes('Casterversion 1.4.2'), 'serveur : version du caster lue de l’étiquette de son image');
      ok(txt.includes('à l’heure · 0,25 ms'), 'serveur : heure synchronisée (NTP) lue par l’agent');
      // Le retard de la branche est informatif. Il se consulte dans Mises à jour.
      const retard = host.suggestions.find(s => s.code === 'maj_hub');
      ok(retard?.level === 'info' && retard.detail.includes('2 commits en retard sur la branche main'), 'serveur : information de version du hub');
      await aller(p, 'mises-a-jour.html');
      const fr = await V(p).locator('main').textContent();
      ok(/Code installé\s*abc1234/.test(fr) && /Branche main\s*2 changements à récupérer/.test(fr), 'mises à jour : version, branche et retard en français');
      await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
      await aller(p, 'mises-a-jour.html');
      const ten = await V(p).locator('main').textContent();
      ok(/Installed code\s*abc1234/.test(ten) && /Branch main\s*2 changes to fetch/.test(ten), 'mises à jour : version, branche et retard en anglais');
      ok(!/en retard|Mise à jour du hub|à récupérer/.test(ten), 'mises à jour : pas de suggestion française en anglais');
      await aller(p, 'serveur.html');
      ok((await V(p).locator('.fic').textContent()).includes('in sync · 0.25 ms'), 'serveur : heure en anglais');
      await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
      await aller(p, 'serveur.html');
    }
    // Titre et nom du réseau : enregistrés, relus au hub et dans la page rechargée.
    await aller(p, 'pages-publiques.html');
    await p.fill('#pp-0', 'Hub d’essai Vigie');
    await p.fill('#pp-1', 'Réseau d’essai');
    ok(await V(p).locator('.fd.mod #pp-0').count() === 1, 'serveur : champ du titre marqué « modifié »');
    await cliquerPuis(p, bouton(section(p, 'Noms affichés'), 'Enregistrer'), 'PUT', /\/api\/v1\/branding$/);
    eq((await api(p, 'GET', '/api/v1/branding/name')).j.name, 'Hub d’essai Vigie', 'serveur : titre relu au hub');
    eq((await api(p, 'GET', '/api/v1/branding')).j.tagline, 'Réseau d’essai', 'serveur : nom du réseau relu au hub');
    await aller(p, 'pages-publiques.html');
    eq(await p.inputValue('#pp-0'), 'Hub d’essai Vigie', 'serveur : titre relu dans la page');
    ok((await V(p).locator('header').textContent()).includes('Hub d’essai Vigie'), 'serveur : titre affiché dans l’en-tête');
    await aller(p, 'serveur.html');
    // Nettoyage demandé à l'agent : enregistré, puis annulé par la page (rien n'est exécuté ici).
    await bouton(V(p).locator('#entretien'), 'Nettoyer…').click();
    ok(await dlg(p).getAttribute('role') === 'dialog' && await dlg(p).getAttribute('aria-modal') === 'true', 'serveur : fenêtre de confirmation (dialog modal)');
    await cliquerPuis(p, bouton(dlg(p), 'Nettoyer'), 'POST', /\/host\/request$/);
    eq((await api(p, 'GET', '/api/v1/host')).j.state.request, 'prune', 'serveur : nettoyage demandé et enregistré');
    await cliquerPuis(p, bouton(V(p).locator('main'), 'Annuler'), 'DELETE', /\/host\/request$/);
    eq((await api(p, 'GET', '/api/v1/host')).j.state.request, null, 'serveur : demande annulée par la page');
    // Redémarrage : Échap ferme la fenêtre sans rien demander ; puis demandé et annulé.
    await bouton(V(p).locator('main'), 'Redémarrer…').click();
    await p.keyboard.press('Escape');
    ok(await dlg(p).count() === 0, 'serveur : Échap ferme la fenêtre');
    eq((await api(p, 'GET', '/api/v1/host')).j.state.request, null, 'serveur : rien demandé après Échap');
    await bouton(V(p).locator('main'), 'Redémarrer…').click();
    await cliquerPuis(p, bouton(dlg(p), 'Redémarrer'), 'POST', /\/host\/request$/);
    eq((await api(p, 'GET', '/api/v1/host')).j.state.request, 'reboot', 'serveur : redémarrage demandé et enregistré');
    eq((await api(p, 'DELETE', '/api/v1/host/request')).s, 200, 'serveur : demande de redémarrage retirée (aucune action réelle)');
    await aller(p, 'secours.html#etat');
    // Fenêtre de maintenance : déclarée puis annulée.
    if ((await api(p, 'GET', '/api/v1/maintenance/windows')).s === 200) {
      const motif = 'essai de la page ' + Date.now();
      await p.fill('#mw-motif', motif);
      await cliquerPuis(p, bouton(V(p).locator('main'), 'Déclarer la fenêtre'), 'POST', /\/maintenance\/windows$/);
      const w = (await api(p, 'GET', '/api/v1/maintenance/windows')).j.windows.filter((f) => f.reason === motif);
      ok(w.length === 1, 'serveur : fenêtre de maintenance déclarée');
      const ligne = section(p, 'Fenêtres de maintenance').locator('tr', { hasText: motif });
      const fin = await ligne.getByRole('button').textContent();
      await ligne.getByRole('button').click();
      await cliquerPuis(p, bouton(dlg(p), fin.trim() === 'Annuler' ? 'Annuler la fenêtre' : 'Terminer maintenant'), 'POST', /\/cancel$/);
      const w2 = (await api(p, 'GET', '/api/v1/maintenance/windows')).j.windows.filter((f) => f.reason === motif);
      ok(w2.length === 1 && w2[0].state !== 'a_venir' && w2[0].state !== 'en_cours', 'serveur : fenêtre annulée (' + w2[0].state + ')');
    }
    // Contrôle de bascule : un réglage changé, relu.
    if ((await api(p, 'GET', '/api/v1/bascule/controle')).s === 200) {
      await p.fill('#bc-facteur_docker', '6');
      await cliquerPuis(p, bouton(section(p, 'Contrôle de bascule'), 'Enregistrer'), 'PUT', /\/bascule\/controle$/);
      eq((await api(p, 'GET', '/api/v1/bascule/controle')).j.settings.facteur_docker, 6, 'serveur : contrôle de bascule enregistré');
    }
    // Politique de sécurité : passe en rapport seulement, puis revient en bloquant par la page.
    await aller(p, 'pages-publiques.html');
    await p.locator('#pp-avance summary').click();
    const blocage = p.locator('#pp-avance [role=switch]');
    eq(await blocage.getAttribute('aria-checked'), 'true', 'pages : politique bloquante au départ');
    await cliquerPuis(p, blocage, 'PUT', /\/security\/csp$/);
    eq((await api(p, 'GET', '/api/v1/security/csp')).j.mode, 'rapport', 'serveur : mode de la politique enregistré');
    eq(await blocage.getAttribute('aria-checked'), 'false', 'pages : rapport seul après relecture');
    await blocage.click();
    await cliquerPuis(p, bouton(dlg(p), 'Bloquer'), 'PUT', /\/security\/csp$/);
    eq((await api(p, 'GET', '/api/v1/security/csp')).j.mode, 'bloquant', 'serveur : retour au mode bloquant');

    // ---------- Comptes et droits ----------
    await aller(p, 'comptes.html');
    const roles = (await api(p, 'GET', '/api/v1/roles')).j.rights;
    // Chaque onglet ne montre que son contenu (test-vigie-comptes-onglets.cjs) : les actions sont essayées dans le leur.
    const ongletComptes = async (cle) => {
      await V(p).locator('main .sections-comptes a[href="#' + cle + '"]').click();
      await V(p).locator('main .sections-comptes a[href="#' + cle + '"][aria-current="page"]').waitFor();
    };
    await ongletComptes('roles');
    eq(await section(p, 'Ce que permet chaque rôle').locator('tbody tr').count(), roles.length, 'comptes : une ligne par droit du hub');
    await ongletComptes('personnes');
    // « Mon compte » : la page compte.html depuis Comptes (le menu de l'en-tête : test-hub-vigie-compte.cjs).
    eq(await section(p, 'Sécurité et notifications').getByRole('link', { name: 'Ouvrir « Mon compte »' }).getAttribute('href'), 'compte.html', 'comptes : lien vers « Mon compte » (compte.html)');
    // Création d'un compte par « Inviter une personne ».
    await bouton(V(p).locator('main'), 'Inviter une personne').click();
    await p.fill('#cpt-id', 'lea');
    await p.selectOption('#cpt-role', 'owner');
    await p.fill('#cpt-mail', 'lea@example.org');
    await p.fill('#cpt-mdp', 'court');
    await bouton(dlg(p), 'Créer').click();
    eq(await dlg(p).locator('.msg').textContent(), '10 caractères au moins.', 'comptes : mot de passe trop court refusé dans la fenêtre');
    await p.fill('#cpt-mdp', 'MotDePasseLea-0001');
    await cliquerPuis(p, bouton(dlg(p), 'Créer'), 'POST', /\/api\/v1\/users$/);
    ok((await dlg(p).textContent()).includes('Compte « lea » créé'), 'comptes : compte créé, mot de passe montré une fois');
    await bouton(dlg(p), 'Fermer').click();
    let us = (await api(p, 'GET', '/api/v1/users')).j;
    let lea = us.find((u) => u.username === 'lea');
    ok(lea && lea.role === 'owner' && lea.email === 'lea@example.org', 'comptes : compte relu au hub');
    const rangLea = section(p, 'Personnes').locator('tr', { hasText: 'lea@example.org' });
    ok((await rangLea.textContent()).includes('Propriétaire') && (await rangLea.textContent()).includes('non activée'), 'comptes : compte affiché (rôle, double vérification)');
    // Modification : devient opératrice.
    await rangLea.getByRole('button', { name: 'Modifier lea' }).click();
    await p.selectOption('#cpt-role', 'operator');
    await cliquerPuis(p, bouton(dlg(p), 'Enregistrer'), 'PATCH', /\/api\/v1\/users\/\d+$/);
    lea = (await api(p, 'GET', '/api/v1/users')).j.find((u) => u.username === 'lea');
    eq(lea.role, 'operator', 'comptes : rôle changé et relu');
    // Rappel de la double vérification : la page montre la réponse du hub (sans serveur de courriel ici).
    const avert = section(p, 'Personnes').locator('.rappel-dv', { hasText: 'lea' });
    ok((await avert.textContent()).includes('régler tout le réseau'), 'comptes : avertissement pour un compte sans double vérification');
    const rr = await cliquerPuis(p, bouton(avert, 'Lui rappeler'), 'POST', /\/remind$/);
    const msgP = section(p, 'Personnes').locator('.msg');
    ok(await msgP.count() === 1, 'comptes : réponse du rappel affichée (' + rr.status() + ')');
    // Comptes IA : création, proposition, décision, révocation. Ils sont sur la page « Assistant IA » ;
    // l'ancienne adresse comptes.html#ia y mène.
    await p.goto('about:blank');
    await p.goto(HUB + '/vigie/comptes.html#ia', { waitUntil: 'networkidle' });
    await p.waitForURL(/\/agents\.html#exterieures$/);
    const ext = V(p).locator('#exterieures');
    await ext.waitFor();
    await bouton(V(p).locator('main'), 'Nouveau compte IA').click();
    await p.fill('#ia-nom', 'veille d’essai');
    await p.fill('#ia-missions', 'surveiller');
    await cliquerPuis(p, bouton(dlg(p), 'Créer'), 'POST', /\/api\/v1\/agents$/);
    const jeton = (await dlg(p).textContent()).match(/ai1\.[A-Za-z0-9_-]+\.[A-Za-z0-9_-]+/);
    ok(jeton, 'comptes : jeton du compte IA montré une fois');
    await bouton(dlg(p), 'Fermer').click();
    const pr = await fetch(HUB + '/api/v1/agent/proposals', { method: 'POST', headers: { 'content-type': 'application/json', authorization: 'Bearer ' + jeton[0] },
      body: JSON.stringify({ kind: 'note', title: 'Note d’essai', rationale: 'vérifier la page' }) });
    ok(pr.status === 200 || pr.status === 201, 'comptes : proposition déposée par le compte IA (' + pr.status + ')');
    await p.reload({ waitUntil: 'networkidle' });
    const prop = ext.locator('[data-id]').filter({ hasText: 'Note d’essai' });
    ok(/Propositions en attente\s*1/.test(await ext.innerText()), 'comptes : proposition à relire affichée');
    ok((await ext.locator('summary').first().textContent()).includes('1'), 'comptes : pastille du nombre de propositions');
    await cliquerPuis(p, bouton(prop, 'Marquer comme lue'), 'POST', /\/approve$/);
    eq((await api(p, 'GET', '/api/v1/agent/proposals?status=pending')).j.proposals.length, 0, 'comptes : proposition décidée');
    await bouton(V(p).locator('main'), 'Révoquer un compte IA…').click();
    await cliquerPuis(p, bouton(dlg(p), 'Révoquer'), 'DELETE', /\/api\/v1\/agents\//);
    ok((await api(p, 'GET', '/api/v1/agents')).j.agents.every((g) => g.revoked_at_utc), 'comptes : compte IA révoqué');
    // Mes notifications.
    await p.goto(HUB + '/vigie/comptes.html', { waitUntil: 'networkidle' });
    await bouton(V(p).locator('main'), 'Mes notifications…').click();
    eq(await p.locator('input[type=password]').count(), 0, 'comptes : notifications, aucun champ de mot de passe à l’ouverture');
    await p.fill('#nt-wh', 'https://exemple.invalid/alertes');
    await p.fill('#nt-tg', '4242');
    eq(await p.locator('input[type=password]').count(), 0, 'comptes : Telegram et webhook changés, toujours aucun champ de mot de passe');
    const rCanaux = await cliquerPuis(p, bouton(dlg(p), 'Enregistrer'), 'PATCH', /\/me\/channels$/);
    ok(rCanaux.status() === 200 && !('current_password' in rCanaux.request().postDataJSON()), 'comptes : Telegram et webhook enregistrés sans mot de passe (' + rCanaux.status() + ')');
    eq((await api(p, 'GET', '/api/v1/me/channels')).j.webhook_url, 'https://exemple.invalid/alertes', 'comptes : canal de notification enregistré');
    // Courriel changé : le mot de passe actuel est demandé dans la fenêtre, seulement dans ce cas.
    const canauxMoi = async () => { const j = (await api(p, 'GET', '/api/v1/me/channels')).j; return [j.email, j.telegram_chat_id]; };
    await bouton(V(p).locator('main'), 'Mes notifications…').click();
    await p.fill('#nt-mail', 'admin@exemple.invalid');
    await dlg(p).locator('#nt-mdp').waitFor();
    eq(await dlg(p).locator('#nt-mdp').evaluate((e) => [e.type, e.autocomplete, e.labels.length, e.labels[0].textContent, !!document.getElementById(e.getAttribute('aria-describedby'))].join('|')),
      'password|current-password|1|Mot de passe actuel|true', 'comptes : courriel changé, champ « Mot de passe actuel » (étiquette liée, aide reliée)');
    await p.fill('#nt-mail', '');
    eq(await dlg(p).locator('#nt-mdp').count(), 0, 'comptes : courriel remis comme avant, le champ de mot de passe disparaît');
    await p.fill('#nt-mail', 'admin@exemple.invalid');
    await p.fill('#nt-tg', '4343');
    await bouton(dlg(p), 'Enregistrer').click();
    await dlg(p).locator('.msg', { hasText: 'Entrez votre mot de passe actuel' }).waitFor();
    eq(await canauxMoi(), [null, '4242'], 'comptes : mot de passe vide, demandé dans la fenêtre, rien de changé');
    await p.fill('#nt-mdp', 'mauvais-mot-de-passe-1');
    const rFaux = await cliquerPuis(p, bouton(dlg(p), 'Enregistrer'), 'PATCH', /\/me\/channels$/);
    await dlg(p).locator('.msg', { hasText: 'Mot de passe incorrect.' }).waitFor();
    eq([rFaux.status(), ...(await canauxMoi())], [400, null, '4242'], 'comptes : mauvais mot de passe refusé par le hub, rien de changé');
    ok(await dlg(p).count() === 1 && await dlg(p).locator('#nt-mdp').inputValue() === '', 'comptes : mauvais mot de passe, la fenêtre reste ouverte et le champ est vidé');
    const sansMdp = await api(p, 'PATCH', '/api/v1/me/channels', { email: 'voleur@exemple.invalid' });
    eq([sansMdp.s, ...(await canauxMoi())], [400, null, '4242'], 'comptes : le hub refuse le courriel sans mot de passe (session seule)');
    await p.fill('#nt-mdp', a.mdp);
    const rBon = await cliquerPuis(p, bouton(dlg(p), 'Enregistrer'), 'PATCH', /\/me\/channels$/);
    eq([rBon.status(), ...(await canauxMoi())], [200, 'admin@exemple.invalid', '4343'], 'comptes : courriel enregistré avec le bon mot de passe');
    ok(await dlg(p).count() === 0 && await p.locator('input[type=password]').count() === 0 && !(await p.content()).includes(a.mdp), 'comptes : fenêtre fermée, plus de champ ni de mot de passe dans la page');
    // Retirer le courriel le change aussi : mot de passe demandé (et le compte retrouve son état d'avant).
    await bouton(V(p).locator('main'), 'Mes notifications…').click();
    eq(await p.locator('input[type=password]').count(), 0, 'comptes : courriel déjà enregistré, aucun mot de passe redemandé');
    await p.fill('#nt-mail', '');
    await p.fill('#nt-tg', '');
    await p.fill('#nt-mdp', a.mdp);
    await cliquerPuis(p, bouton(dlg(p), 'Enregistrer'), 'PATCH', /\/me\/channels$/);
    eq(await canauxMoi(), [null, null], 'comptes : courriel retiré avec le mot de passe');
    // Invitation par lien (hub C) : jeton montré une fois, la personne choisit son mot de passe.
    await bouton(V(p).locator('main'), 'Inviter une personne').click();
    await p.fill('#cpt-id', 'noe');
    await p.selectOption('#cpt-role', 'viewer');
    await p.fill('#cpt-jours', '45');
    await bouton(dlg(p), 'Envoyer un lien d’invitation').click();
    eq(await dlg(p).locator('.msg').textContent(), 'Validité : un nombre entier de 1 à 30.', 'invitations : validité hors bornes refusée dans la fenêtre');
    await p.fill('#cpt-jours', '3');
    await cliquerPuis(p, bouton(dlg(p), 'Envoyer un lien d’invitation'), 'POST', /\/api\/v1\/account-invitations$/);
    const lienInv = ((await dlg(p).textContent()).match(/https?:\/\/\S+#jeton=[A-Za-z0-9]{40}/) || [])[0];
    ok(lienInv && (await dlg(p).textContent()).includes('il ne sera plus affiché'), 'invitations : lien montré une fois');
    await bouton(dlg(p), 'Fermer').click();
    const invs = (await api(p, 'GET', '/api/v1/account-invitations')).j;
    ok(invs.items.length === 1 && invs.items[0].state === 'pending' && !JSON.stringify(invs).includes(lienInv.split('=')[1]), 'invitations : en attente, jeton absent de la liste');
    // La coquille ne réécrit pas la page sous un dialogue ouvert : la fermeture relit la page tout de
    // suite (moins de 2 s ; la relecture suivante ne viendrait qu'au bout de 5 s).
    // Invitation en attente : une ligne du tableau des personnes (« … · invitation »), comme la maquette.
    await section(p, 'Personnes').locator('tr', { hasText: 'noe' }).filter({ hasText: ' · invitation' }).waitFor({ timeout: 2000 }).catch(() => null);
    ok(await section(p, 'Personnes').locator('tr', { hasText: 'noe' }).filter({ hasText: ' · invitation' }).count() === 1, 'invitations : invitation affichée dès la fermeture du lien');
    const ctxI = await contexte(360);
    const pi = await page(ctxI);
    await pi.goto(lienInv, { waitUntil: 'networkidle' });
    ok(!(await pi.evaluate(() => location.href)).includes('jeton'), 'invitations : jeton retiré de l’adresse dès la lecture');
    await pi.fill('#inv-mdp', 'MotDePasseNoe-0001');
    await pi.fill('#inv-encore', 'MotDePasseNoe-0002');
    await bouton(V(pi), 'Créer mon compte').click();
    ok((await V(pi).locator('main').textContent()).includes('ne sont pas les mêmes'), 'invitations : mots de passe différents refusés');
    await pi.fill('#inv-encore', 'MotDePasseNoe-0001');
    await Promise.all([pi.waitForResponse((r) => /account-invitations\/accept$/.test(r.url())), bouton(V(pi), 'Créer mon compte').click()]);
    await V(pi).locator('main a', { hasText: 'Aller à la connexion' }).waitFor();
    ok((await V(pi).locator('main').textContent()).includes('Compte créé'), 'invitations : compte créé par la personne invitée');
    const ln = await api(pi, 'POST', '/api/v1/auth/login', { username: 'noe', password: 'MotDePasseNoe-0001' });
    eq(ln.s, 200, 'invitations : connexion avec le mot de passe choisi');
    await pi.goto('about:blank');
    await pi.goto(lienInv, { waitUntil: 'networkidle' });
    await pi.fill('#inv-mdp', 'MotDePasseNoe-0003');
    await pi.fill('#inv-encore', 'MotDePasseNoe-0003');
    await Promise.all([pi.waitForResponse((r) => /account-invitations\/accept$/.test(r.url())), bouton(V(pi), 'Créer mon compte').click()]);
    await pi.waitForTimeout(200);
    ok((await V(pi).locator('main').textContent()).includes('ne sert plus'), 'invitations : lien à usage unique');
    await ctxI.close();
    // Révocation d'une deuxième invitation.
    const inv2 = await api(p, 'POST', '/api/v1/account-invitations', { username: 'zoe', role: 'owner' });
    eq(inv2.s, 200, 'invitations : deuxième invitation créée');
    await aller(p, 'comptes.html');
    await bouton(section(p, 'Personnes'), 'Gérer l’invitation de zoe').click();
    ok((await dlg(p).textContent()).includes('Révoquer l’invitation de zoe'), 'invitations : révocation confirmée d’abord');
    await cliquerPuis(p, bouton(dlg(p), 'Révoquer'), 'POST', /\/revoke$/);
    ok((await api(p, 'GET', '/api/v1/account-invitations')).j.items.some((v) => v.username === 'zoe' && v.state === 'revoked'), 'invitations : révoquée par la page, relue au hub');
    // Dernière venue : jour UTC des sessions (admin connecté aujourd'hui).
    const vus = (await api(p, 'GET', '/api/v1/users/last-seen')).j;
    const moi = (await api(p, 'GET', '/api/v1/me')).j;
    ok(/^\d{4}-\d{2}-\d{2}$/.test(vus.days[String(moi.id)] || ''), 'dernière venue : arrondie au jour');
    const venueAdmin = (await section(p, 'Personnes').locator('tbody tr').filter({ hasText: moi.username }).first().locator('td').nth(4).textContent()).trim();
    ok(/^\d{1,2} \S+ \d{4}$/.test(venueAdmin), 'dernière venue : jour affiché pour un compte venu (« ' + venueAdmin + ' »)');
    // Suppression du compte.
    await section(p, 'Personnes').locator('tr', { hasText: 'lea@example.org' }).getByRole('button', { name: 'Modifier lea' }).click();
    await bouton(dlg(p), 'Supprimer').click();
    ok((await dlg(p).textContent()).includes('Supprimer le compte « lea »'), 'comptes : suppression confirmée d’abord');
    await cliquerPuis(p, bouton(dlg(p), 'Supprimer'), 'DELETE', /\/api\/v1\/users\/\d+$/);
    us = (await api(p, 'GET', '/api/v1/users')).j;
    ok(!us.some((u) => u.username === 'lea'), 'comptes : compte supprimé');

    // Votre compte, avec un compte sans droit d'administration : mot de passe, appareils, double vérification.
    const cr = await api(p, 'POST', '/api/v1/users', { username: 'paul', role: 'viewer', password: 'MotDePassePaul-0001' });
    ok(cr.s === 200 || cr.s === 201, 'comptes : compte lecteur créé pour l’essai');
    const ctxB = await contexte(360);
    const pb = await page(ctxB);
    await connecter(pb, 'paul', 'MotDePassePaul-0001');
    const ctxC = await contexte();
    const pc = await page(ctxC);
    await connecter(pc, 'paul', 'MotDePassePaul-0001');
    await aller(pb, 'comptes.html');
    ok(await section(pb, 'Personnes').count() === 0, 'votre compte : un lecteur ne voit pas les comptes des autres');
    ok((await section(pb, 'Votre compte').textContent()).includes('2 · '), 'votre compte : deux appareils connectés');
    await bouton(V(pb).locator('main'), 'Changer le mot de passe').click();
    await pb.fill('#mdp-actuel', 'mauvais-mot-de-passe');
    await pb.fill('#mdp-nouveau', 'NouveauMdpPaul-0002');
    await pb.fill('#mdp-confirm', 'NouveauMdpPaul-0002');
    await bouton(dlg(pb), 'Changer le mot de passe').click();
    await dlg(pb).locator('.msg').waitFor();
    eq(await dlg(pb).locator('.msg').textContent(), 'Mot de passe actuel refusé.', 'votre compte : mot de passe actuel faux refusé, sans perdre la page');
    await pb.fill('#mdp-actuel', 'MotDePassePaul-0001');
    await cliquerPuis(pb, bouton(dlg(pb), 'Changer le mot de passe'), 'POST', /\/me\/password$/);
    const essai = await api(pc, 'POST', '/api/v1/auth/login', { username: 'paul', password: 'NouveauMdpPaul-0002' });
    eq(essai.s, 200, 'votre compte : nouveau mot de passe accepté par le hub');
    await connecter(pb, 'paul', 'NouveauMdpPaul-0002');
    await aller(pb, 'comptes.html');
    await cliquerPuis(pb, bouton(V(pb).locator('main'), 'Déconnecter les autres appareils'), 'DELETE', /\/me\/sessions\//);
    eq((await api(pc, 'GET', '/api/v1/me')).s, 401, 'votre compte : l’autre appareil est déconnecté');
    eq((await api(pb, 'GET', '/api/v1/me')).s, 200, 'votre compte : cet appareil reste connecté');
    // Double vérification : activée par la page, codes de secours montrés.
    await bouton(V(pb).locator('main'), 'Double vérification…').click();
    await pb.fill('#dv-mdp', 'NouveauMdpPaul-0002');
    await cliquerPuis(pb, bouton(dlg(pb), 'Activer'), 'POST', /\/totp\/setup$/);
    const secret = (await dlg(pb).locator('span[style*="user-select"]').textContent()).trim();
    ok(/^[A-Z2-7]+=*$/.test(secret), 'double vérification : clé montrée');
    ok(await dlg(pb).locator('svg').count() >= 1, 'double vérification : code QR dessiné par le hub');
    await pb.fill('#dv-code', totp(secret));
    await cliquerPuis(pb, bouton(dlg(pb), 'Activer'), 'POST', /\/totp\/enable$/);
    ok((await dlg(pb).textContent()).includes('Code 10'), 'double vérification : dix codes de secours montrés');
    await bouton(dlg(pb), 'Fermer').click();
    const tv = (await api(pb, 'GET', '/api/v1/auth/totp')).j;
    ok(tv.enabled && tv.recovery_left === 10, 'double vérification : activée, relue au hub');
    await section(pb, 'Votre compte').filter({ hasText: '10 sur 10 restants' }).waitFor({ timeout: 2000 }).catch(() => null);
    ok((await section(pb, 'Votre compte').textContent()).includes('10 sur 10 restants'), 'double vérification : codes restants affichés');
    await ctxB.close();
    await ctxC.close();

    // ---------- Données ----------
    await aller(p, 'systeme-donnees.html');
    const barre = V(p).locator('.save > span');
    eq(await barre.textContent(), 'Les interrupteurs s’appliquent dès le clic. Aucune durée ni adresse à enregistrer.', 'données : la barre dit comment on enregistre');
    const journal = V(p).getByRole('switch', { name: 'Journal des bases : coupé' });
    eq(await journal.getAttribute('aria-checked'), 'false', 'données : journal des bases coupé par défaut');
    await cliquerPuis(p, journal, 'PUT', /\/bases-settings$/);
    const sw = V(p).getByRole('switch', { name: 'Journal des bases : activé' });
    await sw.waitFor();
    ok(await sw.evaluate((e) => e === document.activeElement), 'données : interrupteur gardé sous le curseur');
    eq((await api(p, 'GET', '/api/v1/bases-settings')).j.journal, true, 'données : journal des bases allumé en un clic, relu au hub');
    // Changer de page et revenir : le choix est gardé (il était perdu sans « Enregistrer »).
    await aller(p, 'bases.html');
    await aller(p, 'systeme-donnees.html');
    eq(await sw.getAttribute('aria-checked'), 'true', 'données : choix gardé après un changement de page');
    // Couper efface : confirmation d'abord.
    await V(p).getByRole('switch', { name: 'Journal des bases : activé' }).press('Space');
    ok((await dlg(p).textContent()).includes('Journal des bases'), 'données : au clavier (espace), couper demande confirmation');
    await bouton(dlg(p), 'Annuler').click();
    ok((await api(p, 'GET', '/api/v1/bases-settings')).j.journal === true && await sw.getAttribute('aria-checked') === 'true', 'données : coupure annulée, rien ne change');
    await sw.press('Space');
    await cliquerPuis(p, bouton(dlg(p), 'Couper et effacer'), 'PUT', /\/bases-settings$/);
    eq((await api(p, 'GET', '/api/v1/bases-settings')).j.journal, false, 'données : journal coupé, relu au hub');
    // Les durées partagées arrivent à la demande sans redessiner le formulaire en cours.
    const volet = V(p).locator('#conservation');
    eq(await volet.locator('#st-garde').count(), 0, 'données : durées détaillées différées');
    await p.fill('#f990657', '91');
    const saisie = await p.locator('#f990657').elementHandle();
    await volet.locator('summary').click();
    await volet.locator('#st-garde').waitFor();
    ok(await saisie.evaluate((el) => el.isConnected && el.value === '91'), 'données : autre durée et champ conservés pendant la lecture');
    for (const [id, route] of [['st-garde', 'stats/retention'], ['st-envois', 'alert-deliveries/settings']]) {
      const reglage = (await api(p, 'GET', '/api/v1/' + route)).j;
      eq(await volet.locator('#' + id).inputValue(), String(reglage.setting_days || reglage.days), 'données : durée du hub pour ' + id);
    }
    for (const cible of ['rovers-comptes.html#rc-journal', 'rovers-comptes.html#rc-totaux', 'dns-repartition.html#dns-journal']) {
      const lien = volet.locator('a[href="' + cible + '"]');
      ok(await lien.isVisible() && /[0-9]+ jours|Éteints/.test(await lien.innerText()), 'données : état et accès au réglage ' + cible);
    }
    await volet.locator('summary').click();
    // Durée de conservation : valeur trop grande refusée, puis 90 jours.
    const joursAvant = (await api(p, 'GET', '/api/v1/conservation')).j.days;
    await p.fill('#f990657', '400');
    ok(await V(p).locator('.fd.bad #f990657').count() === 1, 'données : durée trop grande marquée');
    eq(await V(p).locator('#f990657h').textContent(), '400 jours, c’est trop : 182 jours au plus.', 'données : message de la maquette');
    await bouton(V(p).locator('.save'), 'Enregistrer').click();
    eq((await api(p, 'GET', '/api/v1/conservation')).j.days, joursAvant, 'données : rien envoyé tant que la durée est refusée');
    const cible = joursAvant === 90 ? 60 : 90;
    await p.fill('#f990657', String(cible));
    await cliquerPuis(p, bouton(V(p).locator('.save'), 'Enregistrer'), 'PUT', /\/conservation$/);
    eq((await api(p, 'GET', '/api/v1/conservation')).j.days, cible, 'données : durée enregistrée, relue au hub');
    await aller(p, 'systeme-donnees.html');
    eq(await p.inputValue('#f990657'), String(cible), 'données : durée relue dans la page');
    // Une collecte, et la durée du journal de vbsd avec son interrupteur.
    const col = (await api(p, 'GET', '/api/v1/collectes')).j.collectes[0];
    await cliquerPuis(p, V(p).getByRole('switch', { name: col.title + ' : coupé' }), 'PUT', /\/collectes\/[^/]+$/);
    const vj = (await api(p, 'GET', '/api/v1/vbs/journal/settings')).j, vjJours = vj.days === 2 ? 3 : 2;
    await p.fill('#sd-vbsj', String(vjJours));
    eq(await V(p).locator('.save > span').textContent(), '1 changement à enregistrer.', 'données : champ modifié compté');
    await cliquerPuis(p, V(p).getByRole('switch', { name: 'Journal de vbsd : coupé' }), 'PUT', /vbs\/journal\/settings$/);
    ok((await api(p, 'GET', '/api/v1/collectes')).j.collectes.find((c) => c.name === col.name).enabled, 'données : collecte allumée, relue au hub');
    const vjApres = (await api(p, 'GET', '/api/v1/vbs/journal/settings')).j;
    ok(vjApres.enabled && vjApres.days === vjJours, 'données : champ envoyé avec son interrupteur (journal de vbsd), relu au hub');
    // Les réglages météo n'ont qu'un endroit : ici, une ligne qui y mène, aucun interrupteur ni champ.
    eq(await V(p).getByRole('switch', { name: /SINEX|EPN|ROTI|Kp|Open-Meteo/ }).count(), 0, 'données : aucun interrupteur météo');
    eq(await V(p).locator('#sd-tro, #sd-epn, #sd-masque, #sd-kp').count(), 0, 'données : aucun champ météo');
    await V(p).getByRole('link', { name: 'Météo et ionosphère : réglages dans Réseau' }).click();
    await V(p).locator('#maitre').waitFor();
    ok(/\/vigie\/meteo\.html$/.test(p.url()), 'données : la ligne mène à Réseau › Météo et ionosphère (' + p.url() + ')');
    // Positions journalières des bases (partie ajoutée) : réglage du hub, de 120 à 3650 jours.
    await aller(p, 'systeme-donnees.html');
    const posHub = (await api(p, 'GET', '/api/v1/conservation/base-positions')).j;
    eq([posHub.min_days, posHub.max_days, posHub.default_days], [120, 3650, 1095], 'données : bornes des positions des bases lues au hub');
    const mouv = section(p, 'Mouvement des bases');
    ok((await mouv.textContent()).includes('Positions journalières des bases'), 'données : ligne « Positions journalières des bases »');
    ok((await mouv.textContent()).includes('Une position par jour et par base (médiane), pour mesurer le mouvement des bases ; 120 jours au moins, car c’est la durée minimale pour mesurer un mouvement.'),
      'données : texte des positions journalières');
    eq(await p.inputValue('#sd-posb'), String(posHub.days), 'données : durée des positions affichée = hub');
    eq(await V(p).locator('#sd-posbh').textContent(), 'De 120 à 3650 jours (1095 par défaut).', 'données : bornes des positions dans l’aide');
    eq([await V(p).locator('#sd-posb').getAttribute('min'), await V(p).locator('#sd-posb').getAttribute('max')], ['120', '3650'], 'données : champ nombre de 120 à 3650');
    await p.fill('#sd-posb', '12.5');
    eq(await V(p).locator('#sd-posbh').textContent(), 'Un nombre entier de jours.', 'données : positions, nombre non entier refusé dans la page');
    // Trop court : la page envoie, le hub refuse (400) et la page montre son message.
    await p.fill('#sd-posb', '60');
    eq(await V(p).locator('.save > span').textContent(), '1 changement à enregistrer.', 'données : durée des positions comptée');
    const refus = await cliquerPuis(p, bouton(V(p).locator('.save'), 'Enregistrer'), 'PUT', /\/conservation\/base-positions$/);
    eq(refus.status(), 400, 'données : 60 jours refusés par le hub (400)');
    const msg400 = (await refus.json()).error;
    ok(/120 jours/.test(msg400), 'données : message du hub sur la durée minimale');
    ok((await V(p).locator('main .msg').allTextContents()).some((t) => t.includes(msg400)), 'données : message 400 du hub affiché');
    eq((await api(p, 'GET', '/api/v1/conservation/base-positions')).j.days, posHub.days, 'données : durée des positions inchangée après le refus');
    await p.fill('#sd-posb', '365');
    await cliquerPuis(p, bouton(V(p).locator('.save'), 'Enregistrer'), 'PUT', /\/conservation\/base-positions$/);
    const posApres = (await api(p, 'GET', '/api/v1/conservation/base-positions')).j;
    ok(posApres.days === 365 && posApres.origin === 'reglage', 'données : 365 jours enregistrés, relus au hub');
    await aller(p, 'systeme-donnees.html');
    eq(await p.inputValue('#sd-posb'), '365', 'données : durée des positions relue dans la page');
    ok((await section(p, 'Mouvement des bases').textContent()).includes('réglé ici'), 'données : origine du réglage des positions');

    // ---------- Textes légaux ----------
    await aller(p, 'textes-legaux.html');
    const docs = (await api(p, 'GET', '/api/v1/legal')).j.documents;
    eq(await V(p).locator('section.c3 > a').count(), docs.length, 'textes légaux : un lien par document du hub');
    eq(await V(p).locator('section.c3 > a[aria-current="page"] span').first().textContent(), 'Mentions légales', 'textes légaux : premier document ouvert');
    ok(await V(p).locator('.fd.bad').count() >= 1, 'textes légaux : cases à remplir marquées');
    ok(await bouton(V(p).locator('main .ph'), 'Publier').isDisabled(), 'textes légaux : publication interdite avec une case manquante');
    ok((await V(p).locator('main .msg').textContent()).startsWith('Publication possible quand'), 'textes légaux : publication refusée tant qu’une case manque');
    const valeurs = { organisation: 'Association d’essai', siege: '1 rue de l’Essai, 44000 Nantes', identification: 'aucun', responsable: 'Camille, présidente',
      contact: 'contact@exemple.invalid', hebergeur: 'Hébergeur d’essai, Paris' };
    const ids = { organisation: '#f172243', siege: '#f357827', identification: '#f799608', responsable: '#f506328', contact: '#f107364', hebergeur: '#f933557' };
    for (const k of Object.keys(ids)) { await p.fill(ids[k], valeurs[k]); }
    await p.selectOption('#f88005', { label: 'Association loi 1901' });
    await V(p).locator('#f172243').press('Tab');
    ok((await V(p).locator('main').textContent()).includes('Association d’essai'), 'textes légaux : aperçu mis à jour');
    // Délégué à la protection des données : case facultative, « Non désigné » par défaut.
    eq(await V(p).locator('#f739529').inputValue(), 'Non désigné', 'textes légaux : délégué non désigné par défaut');
    ok((await V(p).locator('main').textContent()).includes('Délégué à la protection des données : non désigné.'), 'textes légaux : aperçu sans délégué');
    eq(await V(p).locator('#tl-dpo').count(), 0, 'textes légaux : pas de saisie du délégué tant qu’il n’est pas désigné');
    await p.selectOption('#f739529', { label: 'Désigné' });
    await V(p).locator('#tl-dpo').waitFor();
    ok(await V(p).locator('#tl-dpo').evaluate((e) => e.closest('.fd').classList.contains('bad')), 'textes légaux : délégué désigné, nom à remplir');
    eq(await V(p).locator('#f172243').inputValue(), 'Association d’essai', 'textes légaux : saisie gardée quand la case du délégué change');
    await p.fill('#tl-dpo', 'Dominique, dpo@exemple.invalid');
    await V(p).locator('#tl-dpo').press('Tab');
    ok((await V(p).locator('main').textContent()).includes('Délégué à la protection des données : Dominique, dpo@exemple.invalid.'), 'textes légaux : aperçu avec le délégué');
    await cliquerPuis(p, bouton(V(p).locator('main'), 'Enregistrer le brouillon'), 'PUT', /\/legal\/fields$/);
    eq((await api(p, 'GET', '/api/v1/legal')).j.fields.find((f) => f.key === 'dpo').value, 'Dominique, dpo@exemple.invalid', 'textes légaux : délégué enregistré au hub');
    await p.waitForTimeout(300);
    eq(await V(p).locator('#f739529').inputValue(), 'Désigné', 'textes légaux : délégué relu comme désigné');
    await p.selectOption('#f739529', { label: 'Non désigné' });
    await p.waitForTimeout(200);
    eq(await V(p).locator('#tl-dpo').count(), 0, 'textes légaux : « Non désigné » retire la saisie');
    await cliquerPuis(p, bouton(V(p).locator('main'), 'Enregistrer le brouillon'), 'PUT', /\/legal\/fields$/);
    const champsL = (await api(p, 'GET', '/api/v1/legal')).j.fields;
    eq(champsL.find((f) => f.key === 'dpo').value, null, 'textes légaux : « Non désigné » efface le délégué au hub');
    ok(champsL.find((f) => f.key === 'organisation').value === 'Association d’essai' && champsL.find((f) => f.key === 'forme_juridique').value === 'association', 'textes légaux : cases relues au hub');
    eq(await V(p).locator('section.c3 > a[aria-current="page"] span').nth(1).textContent(), 'complet · pas encore publié', 'textes légaux : document complet');
    ok(await bouton(V(p).locator('main .ph'), 'Publier').isEnabled(), 'textes légaux : publication possible après enregistrement des champs requis');
    await cliquerPuis(p, bouton(V(p).locator('main .ph'), 'Publier'), 'POST', /\/publish$/);
    const pub = (await api(p, 'GET', '/api/v1/legal')).j.documents.find((k) => k.kind === 'mentions');
    ok(pub.fr.published_at && pub.en.published_at, 'textes légaux : publié dans les deux langues');
    const pubH = await fetch(HUB + '/api/v1/legal/mentions/public?lang=fr');
    eq(pubH.status, 200, 'textes légaux : version publique lisible sans compte');
    await bouton(V(p).locator('main .ph'), 'Voir comme un utilisateur').click();
    ok((await dlg(p).textContent()).includes('Association d’essai'), 'textes légaux : texte vu comme un utilisateur');
    await bouton(dlg(p), 'Fermer').click();
    await V(p).locator('section.c3 > a', { hasText: 'Conditions d’utilisation' }).click();
    await p.waitForResponse((r) => /\/legal\/conditions/.test(r.url()));
    await p.waitForTimeout(400);
    eq(await V(p).locator('main section h2').nth(1).textContent(), 'Conditions d’utilisation', 'textes légaux : autre document ouvert');
    await bouton(V(p).locator('main'), 'Modifier le texte…').click();
    await p.fill('#tl-md', '# Conditions\n\nTexte propre à {{organisation}}.\n');
    await cliquerPuis(p, bouton(dlg(p), 'Enregistrer le brouillon'), 'PUT', /\/legal\/conditions$/);
    eq((await api(p, 'GET', '/api/v1/legal/conditions?lang=fr')).j.draft_md, '# Conditions\n\nTexte propre à {{organisation}}.\n', 'textes légaux : texte modifié enregistré');
    ok((await V(p).locator('main').textContent()).includes('Texte propre à Association d’essai'), 'textes légaux : aperçu du texte modifié');
    await bouton(V(p).locator('main'), 'Modifier le texte…').click();
    await cliquerPuis(p, bouton(dlg(p), 'Revenir au modèle'), 'PUT', /\/legal\/conditions$/);
    eq((await api(p, 'GET', '/api/v1/legal/conditions?lang=fr')).j.draft_md, null, 'textes légaux : retour au modèle');

    // ---------- Ressources ----------
    await aller(p, 'serveur.html');
    if (a['jeton-agent']) {
      ok((await V(p).locator('main').textContent()).includes('service-essai'), 'ressources : mémoire des services lue du relevé');
      await aller(p, 'ginan.html');
      const controles=V(p).locator('#gn-avance');
      if(await controles.count() && !await controles.evaluate(e=>e.open)) await controles.locator(':scope > summary').click();
      const budget = V(p).locator('#gn-budget');
      await budget.locator('summary').click();
      await p.fill('#f175486', '2');
      await p.fill('#f520351', '4');
      await bouton(budget, 'Enregistrer').click();
      await cliquerPuis(p, bouton(dlg(p), 'Enregistrer'), 'POST', /\/host\/resources$/);
      const pol = (await api(p, 'GET', '/api/v1/host/resources')).j.policy;
      ok(pol.desired && pol.desired.cpus === 2 && pol.desired.memory_mib === Math.round(4e9 / 1048576), 'ressources : budget de Ginan relu au hub');
      ok((await V(p).locator('main').textContent()).includes('Budget enregistré, pas encore appliqué.'), 'ressources : enregistrement annoncé sans dire « appliqué »');
      eq(await p.inputValue('#f175486'), '2 sur 4', 'ressources : cœurs relus dans la page');
      await bouton(V(p).locator('main'), 'Appliquer à Ginan…').click();
      await p.waitForTimeout(300);
      ok((await V(p).locator('main').textContent()).includes('Contrôleur de maintenance indisponible'), 'ressources : sans contrôleur, aucune recréation tentée');
    }

    // ---------- Déplacement SSD ----------
    await aller(p, 'disques.html');
    if (a['jeton-agent']) {
      const td = await V(p).locator('main').textContent();
      ok(td.includes('Carte SD 32 Go') && td.includes('système seulement') && td.includes('38 %'), 'disques : disques lus du relevé');
      ok(td.includes('Le contrôleur de stockage n’est pas disponible'), 'disques : contrôleur absent annoncé, aucun déplacement proposé');
      ok(td.includes('Carte SD 32 Go · USB'), 'disques : disque USB signalé (transport relevé par l’agent)');
    }

    // ---------- Secours ----------
    await aller(p, 'secours.html');
    ok((await V(p).locator('main').textContent()).includes('QUESTION 1 SUR 6'), 'secours : assistant ouvert à la première question sans réponse');
    await p.fill('#sc-hote', 'secours.essai.example');
    await V(p).locator('label', { hasText: 'Chez un autre hébergeur, dans un autre pays' }).click();
    await cliquerPuis(p, bouton(V(p).locator('main'), 'Question suivante'), 'PUT', /\/bascule\/assistant$/);
    let rep = (await api(p, 'GET', '/api/v1/bascule/assistant')).j;
    ok(rep.answers.standby_host === 'secours.essai.example' && rep.answers.location === 'autre_pays', 'secours : machine et lieu relus au hub');
    ok((await V(p).locator('main').textContent()).includes('QUESTION 2 SUR 6'), 'secours : question suivante affichée');
    ok((await V(p).locator('main').textContent()).includes('FAILOVER_STATUS_FILE'), 'secours : copie non constatée, raison donnée');
    await bouton(V(p).locator('main'), 'Question suivante').click();
    await p.fill('#f777215', 'isolement.essai.example');
    await p.selectOption('#f169989', { label: 'Prise 2' });
    await cliquerPuis(p, bouton(V(p).locator('main'), 'Question suivante'), 'PUT', /\/bascule\/assistant$/);
    rep = (await api(p, 'GET', '/api/v1/bascule/assistant')).j;
    ok(rep.answers.isolation === 'boitier' && rep.answers.device_host === 'isolement.essai.example' && rep.answers.device_outlet === 2, 'secours : isolement par boîtier relu au hub');
    await p.fill('#sc-echec', '45');
    await cliquerPuis(p, bouton(V(p).locator('main'), 'Question suivante'), 'PUT', /\/bascule\/assistant$/);
    eq((await api(p, 'GET', '/api/v1/bascule/assistant')).j.answers.failure_seconds, 45, 'secours : règle de bascule relue au hub');
    await bouton(V(p).locator('main'), 'Question suivante').click();
    ok((await V(p).locator('main pre').textContent()).includes('"failure_seconds": 45'), 'secours : réglage proposé au contrôleur affiché');
    await cliquerPuis(p, bouton(V(p).locator('main'), 'J’ai tout relu'), 'PUT', /\/bascule\/assistant$/);
    rep = (await api(p, 'GET', '/api/v1/bascule/assistant')).j;
    ok(rep.reviewed_at && rep.automatic_failover === false, 'secours : relecture notée, bascule automatique toujours coupée');
    ok((await V(p).locator('main').textContent()).includes('MH_SECOURS_CASTER_ETAT'), 'secours : état de la bascule du caster fermé, dit comme tel');
    await V(p).locator('main').getByRole('button', { name: 'Question précédente' }).click();
    await V(p).locator('main').getByRole('button', { name: 'Question précédente' }).click();
    await V(p).locator('main').getByRole('button', { name: 'Question précédente' }).click();
    await V(p).locator('label', { hasText: 'Je n’ai pas encore de moyen' }).click();
    await p.waitForTimeout(200);
    eq(await p.evaluate(() => document.activeElement && document.activeElement.name), 'iso', 'secours : le focus reste sur le choix après réécriture');
    ok(await V(p).locator('#f777215').count() === 0, 'secours : réglages du boîtier masqués sans boîtier');

    // ---------- Casters publics (aucune vérification auprès d'un fournisseur DNS : pas de réseau) ----------
    await aller(p, 'casters-publics.html');
    ok((await V(p).locator('main').textContent()).includes('Aucun caster public configuré.'), 'casters publics : liste lue du hub (vide)');
    await bouton(V(p).locator('main .ph'), 'Ajouter un caster').click();
    await p.fill('#pc-dom', 'caster.essai.example');
    await p.fill('#pc-clair', '2111');
    await p.fill('#pc-mail', 'certificat@essai.example');
    await cliquerPuis(p, bouton(dlg(p), 'Créer en état suspendu'), 'POST', /\/public-casters$/);
    let pcs = (await api(p, 'GET', '/api/v1/public-casters')).j.casters;
    ok(pcs.length === 1 && pcs[0].domain === 'caster.essai.example' && pcs[0].plain_port === 2111 && pcs[0].desired_state === 'suspended', 'casters publics : caster créé suspendu, relu au hub');
    const ligne = V(p).locator('main tr', { hasText: 'caster.essai.example' });
    ok((await ligne.textContent()).includes('suspendu') && (await ligne.textContent()).includes('2111'), 'casters publics : caster affiché avec ses ports');
    await bouton(ligne, 'Gérer').click();
    await dlg(p).waitFor();
    await bouton(dlg(p), 'Vérifier les bases').click();
    await p.waitForTimeout(400);
    ok((await dlg(p).textContent()).includes('0 base(s)'), 'casters publics : contrôle des bases affiché');
    await Promise.all([p.waitForResponse((r) => /\/actions$/.test(r.url())), bouton(dlg(p), 'Activer').click()]);
    await p.waitForTimeout(500);
    pcs = (await api(p, 'GET', '/api/v1/public-casters')).j.casters;
    ok(pcs[0].desired_state === 'enabled' && pcs[0].revision > pcs[0].applied_revision, 'casters publics : demande d’activation enregistrée, pas encore appliquée');
    ok((await V(p).locator('main').textContent()).includes('demande pas encore appliquée'), 'casters publics : demande non appliquée montrée à part');
    await bouton(V(p).locator('main'), 'Ajouter un accès DNS…').click();
    await p.fill('#pc-zone', 'essai.example');
    await p.fill('#pc-s-api_token', 'jeton-factice-de-la-page');
    await cliquerPuis(p, bouton(dlg(p), 'Enregistrer l’accès'), 'POST', /\/dns-credentials$/);
    const creds = (await api(p, 'GET', '/api/v1/dns-credentials')).j.credentials;
    ok(creds.length === 1 && creds[0].zone === 'essai.example' && !JSON.stringify(creds).includes('jeton-factice'), 'casters publics : accès DNS enregistré, secret jamais relu');
    await bouton(V(p).locator('main'), 'Supprimer l’accès à essai.example').click();
    await cliquerPuis(p, bouton(dlg(p), 'Supprimer'), 'POST', /\/remove$/);
    eq((await api(p, 'GET', '/api/v1/dns-credentials')).j.credentials.length, 0, 'casters publics : accès DNS supprimé');

    // ---------- Mises à jour ----------
    await aller(p, 'mises-a-jour.html');
    const tm = await V(p).locator('main').textContent();
    if (a['jeton-agent']) {
      ok(tm.includes('révision def5678 (étiquette v0.2.0)') && tm.includes('Corrige la page Serveur') && tm.includes('Ajoute les invitations'), 'mises à jour : version disponible du hub et ses notes');
      ok(tm.includes('durée inconnue : pas de relevé de la machine autour de la dernière mise à jour'), 'mises à jour : coupure inconnue, raison donnée');
    }
    ok(tm.includes('Aucune version connue') && tm.includes('Aucune version publiée.'), 'mises à jour : flotte et versions lues du hub (vides)');
    await bouton(V(p).locator('main'), 'Publier une version…').click();
    await p.fill('#mj-v', '0.0.1');
    await p.selectOption('#mj-ar', 'x86_64-gnu');
    await p.fill('#mj-no', 'Version d’essai');
    await p.setInputFiles('#mj-fi', '/bin/true');
    await p.setInputFiles('#mj-projet', { name: 'station.manifest.json', mimeType: 'application/json', buffer: Buffer.from(a.preuve, 'base64') });
    await cliquerPuis(p, bouton(dlg(p), 'Publier'), 'POST', /\/releases\/upload$/);
    const rels = (await api(p, 'GET', '/api/v1/updates/releases')).j.releases;
    ok(rels.length === 1 && rels[0].version === '0.0.1' && rels[0].arch === 'x86_64-gnu' && rels[0].notes === 'Version d?essai', 'mises à jour : version publiée et signée, relue au hub');
    ok((await V(p).locator('main').textContent()).includes('Version publiée et signée.'), 'mises à jour : publication annoncée');
    const lien = await V(p).locator('main a', { hasText: 'Manifeste signé' }).getAttribute('href');
    eq((await api(p, 'GET', lien)).s, 200, 'mises à jour : manifeste signé téléchargeable');
    await bouton(V(p).locator('main'), 'Proposer 0.0.1').click();
    await Promise.all([p.waitForResponse((r) => /\/updates\/rollouts$/.test(r.url()) && r.request().method() === 'POST'), bouton(dlg(p), 'Planifier').click()]);
    await p.waitForTimeout(300);
    ok((await dlg(p).textContent()).includes('aucune station visée'), 'mises à jour : plan refusé par le hub sans Station, raison affichée');
    eq((await api(p, 'GET', '/api/v1/updates/rollouts')).j.length, 0, 'mises à jour : aucun plan créé');
    await bouton(dlg(p), 'Fermer').click();
    await bouton(V(p).locator('main'), 'Changer de clé…').click();
    await p.fill('#mj-motif', 'essai de la page');
    await cliquerPuis(p, bouton(dlg(p), 'Changer de clé'), 'POST', /\/signing-key\/rotate$/);
    eq((await api(p, 'GET', '/api/v1/updates/releases')).j.key_changes, 1, 'mises à jour : clé de publication changée, relue au hub');
    await bouton(V(p).locator('main'), 'Retirer la version 0.0.1').click();
    await cliquerPuis(p, bouton(dlg(p), 'Retirer'), 'DELETE', /\/releases\/\d+$/);
    eq((await api(p, 'GET', '/api/v1/updates/releases')).j.releases.length, 0, 'mises à jour : version retirée');

    // Remise des réglages partagés avec l'essai de connexion qui suit.
    await api(p, 'PUT', '/api/v1/branding/name', { name: '' });
    await api(p, 'PUT', '/api/v1/branding', { tagline: '' });
    await ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-systeme : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
