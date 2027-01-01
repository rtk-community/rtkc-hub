// SPDX-License-Identifier: AGPL-3.0-or-later
// Pages Vigie remises le 20/12/2026 (fonctions de l'ancienne interface perdues par Vigie) : « Rovers ›
// Comptes NTRIP » (/vigie/rovers-comptes.html) et « Bases › Accès des Stations »
// (/vigie/acces-stations.html), dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute autre adresse
// est refusée). Politique de sécurité en mode bloquant : aucune violation permise.
// Chaque action est cliquée dans la page ; l'essai vérifie la requête envoyée (méthode, adresse, corps)
// ET le résultat relu dans le hub par son API. Il vérifie aussi que la saisie n'est pas effacée par la
// relecture périodique de la page (30 s), et que les confirmations qui coupent ou effacent ont
// « Annuler » pour bouton par défaut.
// Une connexion d'un compte est écrite par psql (seul le relevé du caster l'écrit ; aucun caster ici).
// Usage : node scripts/test-hub-vigie-comptes-jetons.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         --psql CHEMIN --pg-hote H --pg-port P --pg-user U --pg-base B [--captures DOSSIER]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1' || !a.psql || !a['pg-hote'] || !a['pg-port'] || !a['pg-user'] || !a['pg-base']) {
    console.error('usage : node scripts/test-hub-vigie-comptes-jetons.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --psql P --pg-hote H --pg-port P --pg-user U --pg-base B [--captures DOSSIER]');
    process.exit(2);
  }
  return a;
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
  const sql = (q) => execFileSync(a.psql, ['-X', '-h', a['pg-hote'], '-p', a['pg-port'], '-U', a['pg-user'], '-d', a['pg-base'], '-v', 'ON_ERROR_STOP=1', '-Atqc', q], { encoding: 'utf8' }).trim();
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function contexte(largeur) {
    const ctx = await nav.newContext({ viewport: { width: largeur || 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', acceptDownloads: true });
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
    const r = await p.goto(HUB + '/vigie/' + nom, { waitUntil: 'networkidle' });
    if (captures && (!r || r.status() !== 200)) {
      // Hub sans la page (essai « avant ») : on garde ce que voit l'utilisateur.
      await capture(p, 'avant-' + nom.split('#')[0].replace('.html', ''));
      for (const q of ['rovers.html', 'bases.html']) {
        await p.goto(HUB + '/vigie/' + q, { waitUntil: 'networkidle' });
        await capture(p, 'avant-menu-' + q.replace('.html', ''));
      }
      await p.goto(HUB + '/#/rovers/comptes', { waitUntil: 'networkidle' });
      await capture(p, 'avant-ancienne-adresse-rovers-comptes');
    }
    ok(r && r.status() === 200, 'page /vigie/' + nom.split('#')[0] + ' servie par le hub (' + (r ? r.status() : '?') + ')');
    await p.locator('[data-lang]:not([hidden]) main h1').first().waitFor();
  }
  const V = (p) => p.locator('[data-lang]:not([hidden])');
  const main = (p) => V(p).locator('main');
  const dlg = (p) => V(p).locator('.dlg');
  const bouton = (loc, nom) => loc.getByRole('button', { name: nom, exact: true });
  const captures = a.captures || null;
  if (captures) { fs.mkdirSync(captures, { recursive: true }); }
  async function capture(p, nom) { if (captures) { await p.screenshot({ path: path.join(captures, nom + '.png'), fullPage: true }); } }
  // Clique et rend la requête envoyée (méthode, adresse) et sa réponse ; attend ensuite la relecture de la page.
  async function cliquerPuis(p, loc, methode, motif) {
    const rep = p.waitForResponse((r) => r.request().method() === methode && motif.test(new URL(r.url()).pathname + new URL(r.url()).search));
    await loc.click();
    const r = await rep;
    await p.waitForResponse((x) => x.request().method() === 'GET' && new URL(x.url()).pathname === '/api/v1/me', { timeout: 3000 }).catch(() => null);
    await p.waitForTimeout(400);
    return r;
  }
  const corps = (r) => JSON.parse(r.request().postData() || 'null');
  // Compte des requêtes d'écriture (pour prouver qu'« Annuler » n'envoie rien).
  const ecritures = [];
  function suivre(p) { p.on('request', (q) => { if (q.method() !== 'GET' && new URL(q.url()).pathname.startsWith('/api/v1/')) ecritures.push(q.method() + ' ' + new URL(q.url()).pathname); }); }
  // Relecture périodique : attend une nouvelle lecture de `chemin`, puis que la coquille l'ait traitée.
  // Depuis le rendu économe de la coquille (#433), une relecture ne redessine plus la page quand rien n'a
  // changé, ni quand une saisie n'est pas enregistrée (brouillon) : la saisie est alors gardée parce que la
  // page n'est pas récrite. On attend donc la lecture, puis un rendu fait ou sauté, ou à défaut 1,5 s (cas
  // du brouillon, où la coquille garde les données et ne compte rien) ; les essais vérifient ensuite la saisie.
  async function attendreRelecture(p, chemin) {
    const avant = await p.evaluate(() => (window.Vigie && Vigie.rendus ? Vigie.rendus.faits + Vigie.rendus.sautes : -1));
    await p.waitForResponse((x) => x.request().method() === 'GET' && new URL(x.url()).pathname === chemin, { timeout: 45000 });
    await p.waitForFunction((n) => window.Vigie && Vigie.rendus && Vigie.rendus.faits + Vigie.rendus.sautes !== n, avant, { timeout: 1500 }).catch(() => null);
    await p.waitForTimeout(200);
  }
  async function focusTexte(p) { return p.evaluate(() => (document.activeElement ? document.activeElement.textContent.trim() : '')); }

  try {
    const ctx = await contexte();
    const p = await page(ctx);
    suivre(p);
    await connecter(p, 'admin', a.mdp);
    for (const mp of ['ESC1', 'ESC2']) {
      eq((await api(p, 'POST', '/api/v1/bases', { mountpoint: mp, origin: 'local', identifier: 'Essai comptes ' + mp })).s, 200, `base ${mp} créée par l'API`);
    }

    // ================= Rovers › Comptes NTRIP =================
    await aller(p, 'rovers-comptes.html');
    eq((await main(p).locator('h1').first().textContent()).trim(), 'Comptes NTRIP', 'comptes : titre de la page');
    eq(await V(p).locator('.subs a[aria-current="page"]').innerText(), 'Comptes NTRIP', 'comptes : sous-onglet « Comptes NTRIP » actif dans le menu Rovers');
    await capture(p, 'apres-comptes-ntrip');
    ok((await main(p).locator('#rc-mode').textContent()).includes('ouvert à tous'), 'accès : « ouvert à tous » par défaut');

    // Accès : une base réservée.
    await p.fill('#rc-reserves', 'ESC1');
    let r = await cliquerPuis(p, main(p).locator('[data-rc="acces"]'), 'PUT', /^\/api\/v1\/rover-access$/);
    eq(corps(r), { reserve_all: false, reserved: ['ESC1'] }, 'accès : requête PUT /rover-access envoyée');
    let li = (await api(p, 'GET', '/api/v1/rover-accounts')).j;
    eq([li.reserve_all, li.reserved], [false, ['ESC1']], 'accès : ESC1 réservée, relu au hub');
    ok((await main(p).locator('#rc-mode').textContent()).includes('1 base réservée'), 'accès : page relue (« 1 base réservée »)');

    // Tout le réseau : confirmation, « Annuler » par défaut.
    let avant = ecritures.length;
    await p.locator('#rc-tout').click();
    await dlg(p).waitFor();
    eq(await focusTexte(p), 'Annuler', 'tout réserver : la confirmation a « Annuler » pour bouton par défaut');
    await p.keyboard.press('Enter');
    await dlg(p).waitFor({ state: 'detached' });
    eq(ecritures.length, avant, 'tout réserver : Entrée sur la confirmation = Annuler, rien envoyé');
    eq((await api(p, 'GET', '/api/v1/rover-accounts')).j.reserve_all, false, 'tout réserver : rien changé au hub');
    ok(!await p.isChecked('#rc-tout'), 'tout réserver : Annuler rétablit le réglage lu');
    await p.locator('#rc-tout').click();
    r = await cliquerPuis(p, bouton(dlg(p), 'Tout réserver'), 'PUT', /^\/api\/v1\/rover-access$/);
    eq(corps(r), { reserve_all: true, reserved: ['ESC1'] }, 'tout réserver : requête envoyée après confirmation');
    eq((await api(p, 'GET', '/api/v1/rover-accounts')).j.reserve_all, true, 'tout réserver : relu au hub');
    ok((await main(p).locator('#rc-mode').textContent()).includes('tout réservé'), 'tout réserver : page relue');
    r = await cliquerPuis(p, main(p).locator('#rc-tout'), 'PUT', /^\/api\/v1\/rover-access$/);
    eq(corps(r).reserve_all, false, 'accès : retour à « bases réservées » sans confirmation');
    eq((await api(p, 'GET', '/api/v1/rover-accounts')).j.reserve_all, false, 'accès : relu au hub');

    // Espace « Mon compte » (sert ensuite à prouver les mots de passe affichés).
    await p.check('#rc-l-ouvert');
    r = await cliquerPuis(p, main(p).locator('[data-rc="libre"]'), 'PUT', /^\/api\/v1\/rover-access\/self-service$/);
    eq(corps(r), { enabled: true }, 'libre-service : requête PUT envoyée');
    eq((await api(p, 'GET', '/api/v1/rover-access/self-service')).j.enabled, true, 'libre-service : ouvert, relu au hub');
    ok((await main(p).locator('#rc-libre-etat').textContent()).includes('ouvert'), 'libre-service : page relue');

    // Créer un compte, mot de passe tiré par le hub et affiché une fois.
    const finJour = new Date(Date.now() + 40 * 86400e3);
    const finChamp = finJour.getFullYear() + '-' + String(finJour.getMonth() + 1).padStart(2, '0') + '-' + String(finJour.getDate()).padStart(2, '0');
    await main(p).locator('[data-rc="nouveau"]').click();
    await p.fill('#rcf-nom', 'geometre.essai');
    await p.fill('#rcf-bases', 'ESC1');
    await p.fill('#rcf-max', '2');
    await p.fill('#rcf-fin', finChamp);
    r = await cliquerPuis(p, bouton(dlg(p), 'Créer'), 'POST', /^\/api\/v1\/rover-accounts$/);
    let c = corps(r);
    eq([c.username, c.all_mounts, c.mounts, c.max_sessions, c.password], ['geometre.essai', false, ['ESC1'], 2, undefined], 'créer : requête POST /rover-accounts (sans mot de passe : tiré par le hub)');
    ok(/^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$/.test(c.expires_at), 'créer : date de fin envoyée en UTC (' + c.expires_at + ')');
    const mdp1 = await p.inputValue('#rc-s1');
    ok(mdp1.length >= 12, 'créer : mot de passe tiré affiché une fois');
    ok((await dlg(p).textContent()).includes('Affiché une seule fois'), 'créer : la fenêtre dit qu’il ne sera plus affiché');
    await capture(p, 'apres-comptes-ntrip-mot-de-passe');
    await bouton(dlg(p), 'J’ai noté, fermer').click();
    li = (await api(p, 'GET', '/api/v1/rover-accounts')).j;
    const compte = li.accounts.find((x) => x.username === 'geometre.essai');
    ok(compte && compte.all_mounts === false && compte.mounts.join() === 'ESC1' && compte.max_sessions === 2 && compte.state === 'active', 'créer : compte relu au hub (ESC1, 2 connexions, actif)');
    eq((await api(p, 'POST', '/api/v1/rover-self/account', { username: 'geometre.essai', password: mdp1 })).s, 200, 'créer : le mot de passe affiché ouvre bien le compte (espace « Mon compte »)');
    ok((await main(p).locator('#rc-liste').textContent()).includes('geometre.essai'), 'créer : la liste relue montre le compte');
    ok(!(await main(p).textContent()).includes(mdp1), 'créer : le mot de passe n’est plus dans la page');

    // Second compte, mot de passe choisi, toutes les bases.
    await main(p).locator('[data-rc="nouveau"]').click();
    await p.fill('#rcf-nom', 'flotte.essai');
    await p.fill('#rcf-mdp', 'MotDePasseFlotte-0001');
    await p.check('#rcf-tout');
    r = await cliquerPuis(p, bouton(dlg(p), 'Créer'), 'POST', /^\/api\/v1\/rover-accounts$/);
    c = corps(r);
    eq([c.username, c.password, c.all_mounts, c.max_sessions], ['flotte.essai', 'MotDePasseFlotte-0001', true, 1], 'créer (2) : mot de passe choisi et toutes les bases envoyés');
    eq(await dlg(p).count(), 0, 'créer (2) : aucun secret affiché (mot de passe choisi)');
    li = (await api(p, 'GET', '/api/v1/rover-accounts')).j;
    const flotte = li.accounts.find((x) => x.username === 'flotte.essai');
    ok(flotte && flotte.all_mounts === true, 'créer (2) : relu au hub (toutes les bases)');
    eq(li.summary.total, 2, 'créer : deux comptes au hub');
    const pageComptes = await api(p, 'GET', '/api/v1/rover-accounts?limit=1&offset=1');
    eq([pageComptes.s, pageComptes.j.matched, pageComptes.j.accounts.map(a => a.id)], [200, 2, [compte.id]],
      'la deuxième page conserve le total des comptes');
    const filtreComptes = await api(p, 'GET', '/api/v1/rover-accounts?limit=1&offset=0&state=active&q=FLOT');
    eq([filtreComptes.s, filtreComptes.j.matched, filtreComptes.j.summary.total, filtreComptes.j.accounts.map(a => a.id)],
      [200, 1, 2, [flotte.id]], 'le filtre et la pagination préservent les totaux du réseau');
    eq((await api(p, 'GET', '/api/v1/rover-accounts?limit=abc')).s, 400, 'taille de page illisible refusée');

    // Recherche et filtre d'état : la liste seule change.
    await p.fill('#rc-q', 'geometre');
    eq(await main(p).locator('#rc-liste [data-rc="ouvrir"]').count(), 1, 'recherche : un seul compte affiché');
    await p.selectOption('#rc-etat', 'suspended');
    ok((await main(p).locator('#rc-liste').textContent()).includes('Aucun compte ne correspond'), 'filtre : aucun compte suspendu');
    await p.selectOption('#rc-etat', '');
    await p.fill('#rc-q', '');
    eq(await main(p).locator('#rc-liste [data-rc="ouvrir"]').count(), 2, 'recherche vidée : deux comptes');

    // Une connexion du compte, écrite comme le relevé du caster.
    sql(`INSERT INTO rover_account_connections (session_id, account_id, mountpoint, started_at, last_seen_at, sent_bytes) VALUES (777001, ${compte.id}, 'ESC1', now() - interval '6 minutes', now() - interval '1 minute', 123456)`);

    // Ouvrir le compte, le modifier.
    const fiche = main(p).locator('#rc-fiche');
    const ouvrir = async (id) => {
      if (await fiche.isVisible()) await fiche.locator('[data-rc="fermer"]').click();
      await main(p).locator('[data-rc="ouvrir"][data-id="' + id + '"]').click();
      await fiche.waitFor();
      eq(new URL(p.url()).searchParams.get("compte"),String(id),"fiche : identifiant dans le lien");
      if (!await fiche.locator("details.plus").evaluate(el=>el.open)) await fiche.locator("details.plus > summary").click();
    };
    await ouvrir(compte.id);
    let t = await fiche.textContent();
    ok(t.includes('geometre.essai') && t.includes('1 connexion(s)') && t.includes('ESC1'), 'ouvrir : fiche du compte avec sa connexion');
    ok(t.includes('créé'), 'ouvrir : journal des changements (« créé »)');
    await capture(p, 'apres-comptes-ntrip-fiche');
    await p.fill('#rcf-bases', 'ESC1, ESC2');
    await p.fill('#rcf-max', '5');
    r = await cliquerPuis(p, fiche.locator('[data-rcd="enregistrer"]'), 'PATCH', new RegExp('^/api/v1/rover-accounts/' + compte.id + '$'));
    c = corps(r);
    eq([c.all_mounts, c.mounts, c.max_sessions, typeof c.expires_at], [false, ['ESC1', 'ESC2'], 5, 'string'], 'modifier : requête PATCH envoyée');
    let ac = (await api(p, 'GET', '/api/v1/rover-accounts/' + compte.id)).j.account;
    eq([ac.mounts, ac.max_sessions], [['ESC1', 'ESC2'], 5], 'modifier : relu au hub');

    // Suspendre : confirmation (Annuler par défaut), puis reprendre.
    await ouvrir(compte.id);
    await fiche.locator('[data-rcd="suspendre"]').click();
    await dlg(p).locator('h2', { hasText: 'Suspendre' }).waitFor();
    eq(await focusTexte(p), 'Annuler', 'suspendre : « Annuler » est le bouton par défaut');
    r = await cliquerPuis(p, bouton(dlg(p), 'Suspendre'), 'PATCH', new RegExp('^/api/v1/rover-accounts/' + compte.id + '$'));
    eq(corps(r), { suspended: true }, 'suspendre : requête envoyée');
    eq((await api(p, 'GET', '/api/v1/rover-accounts/' + compte.id)).j.account.state, 'suspended', 'suspendre : compte suspendu au hub');
    ok((await main(p).locator('#rc-liste').textContent()).includes('suspendu'), 'suspendre : liste relue');
    await ouvrir(compte.id);
    r = await cliquerPuis(p, fiche.locator('[data-rcd="reprendre"]'), 'PATCH', new RegExp('^/api/v1/rover-accounts/' + compte.id + '$'));
    eq(corps(r), { suspended: false }, 'reprendre : requête envoyée');
    eq((await api(p, 'GET', '/api/v1/rover-accounts/' + compte.id)).j.account.state, 'active', 'reprendre : compte actif au hub');

    // Nouveau mot de passe : affiché une fois, l'ancien refusé.
    await ouvrir(compte.id);
    await fiche.locator('[data-rcd="mdp"]').click();
    await dlg(p).locator('h2', { hasText: 'nouveau mot de passe' }).waitFor();
    eq(await focusTexte(p), 'Annuler', 'nouveau mot de passe : « Annuler » est le bouton par défaut');
    r = await cliquerPuis(p, bouton(dlg(p), 'Nouveau mot de passe'), 'PATCH', new RegExp('^/api/v1/rover-accounts/' + compte.id + '$'));
    eq(corps(r), { generate_password: true }, 'nouveau mot de passe : requête envoyée');
    const mdp2 = await p.inputValue('#rc-s1');
    ok(mdp2.length >= 12 && mdp2 !== mdp1, 'nouveau mot de passe : affiché, différent de l’ancien');
    await bouton(dlg(p), 'J’ai noté, fermer').click();
    eq((await api(p, 'POST', '/api/v1/rover-self/account', { username: 'geometre.essai', password: mdp2 })).s, 200, 'nouveau mot de passe : il ouvre le compte au hub');
    eq((await api(p, 'POST', '/api/v1/rover-self/account', { username: 'geometre.essai', password: mdp1 })).s, 401, 'nouveau mot de passe : l’ancien est refusé');

    // Journal des connexions : allongé, puis retour à 7 jours (confirmation).
    await p.check('#rc-j-etendu');
    await p.fill('#rc-j-jours', '30');
    r = await cliquerPuis(p, main(p).locator('[data-rc="journal"]'), 'PUT', /^\/api\/v1\/rover-access\/journal$/);
    eq(corps(r), { extended: true, days: 30 }, 'journal : requête envoyée');
    let j = (await api(p, 'GET', '/api/v1/rover-access/journal')).j;
    eq([j.extended, j.days], [true, 30], 'journal : 30 jours, relu au hub');
    await p.uncheck('#rc-j-etendu');
    await main(p).locator('[data-rc="journal"]').click();
    await dlg(p).waitFor();
    eq(await focusTexte(p), 'Annuler', 'journal : retour à 7 jours, « Annuler » par défaut');
    r = await cliquerPuis(p, bouton(dlg(p), 'Revenir à 7 jours'), 'PUT', /^\/api\/v1\/rover-access\/journal$/);
    eq(corps(r), { extended: false }, 'journal : retour à 7 jours envoyé');
    eq((await api(p, 'GET', '/api/v1/rover-access/journal')).j.extended, false, 'journal : relu au hub');

    // Totaux par jour, export CSV.
    await p.check('#rc-t-actif');
    await p.fill('#rc-t-jours', '60');
    r = await cliquerPuis(p, main(p).locator('[data-rc="totaux"]'), 'PUT', /^\/api\/v1\/rover-access\/usage-daily$/);
    eq(corps(r), { enabled: true, days: 60 }, 'totaux : requête envoyée');
    j = (await api(p, 'GET', '/api/v1/rover-access/usage-daily')).j;
    eq([j.enabled, j.days], [true, 60], 'totaux : allumés pour 60 jours, relu au hub');
    const tel = p.waitForEvent('download');
    const reqCsv = p.waitForRequest((q) => new URL(q.url()).pathname === '/api/v1/rover-access/usage.csv');
    await main(p).locator('#rc-totaux [data-rc="csv"]').click();
    eq(new URL((await reqCsv).url()).search, '?days=60', 'CSV : demandé pour 60 jours');
    const fic = await tel;
    const csv = fs.readFileSync(await fic.path(), 'utf8');
    ok(/^usage-comptes-rovers-60j-\d{4}-\d\d-\d\d\.csv$/.test(fic.suggestedFilename()), 'CSV : nom du fichier (' + fic.suggestedFilename() + ')');
    eq(csv.split('\n')[0], 'jour,compte,base,sessions,duree_s,octets_envoyes', 'CSV : en-tête');
    eq(csv.split('\n').slice(1).filter(Boolean).map((l) => l.split(',').slice(1).join(',')), ['"geometre.essai","ESC1",1,300,123456'], 'CSV : la connexion du compte (compte et base entre guillemets, sessions, durée, octets)');
    await p.uncheck('#rc-t-actif');
    await main(p).locator('[data-rc="totaux"]').click();
    await dlg(p).waitFor();
    eq(await focusTexte(p), 'Annuler', 'totaux : éteindre, « Annuler » par défaut');
    r = await cliquerPuis(p, bouton(dlg(p), 'Éteindre et effacer'), 'PUT', /^\/api\/v1\/rover-access\/usage-daily$/);
    eq(corps(r), { enabled: false }, 'totaux : extinction envoyée');
    eq((await api(p, 'GET', '/api/v1/rover-access/usage-daily')).j.enabled, false, 'totaux : éteints, relu au hub');

    // Supprimer : « Annuler » par défaut (Entrée et Échap n'envoient rien), puis supprimer.
    await ouvrir(flotte.id);
    await fiche.locator('[data-rcd="supprimer"]').click();
    await dlg(p).locator('h2', { hasText: 'Supprimer' }).waitFor();
    eq(await focusTexte(p), 'Annuler', 'supprimer : « Annuler » est le bouton par défaut');
    avant = ecritures.length;
    await p.keyboard.press('Enter');
    await dlg(p).waitFor({ state: 'detached' });
    await ouvrir(flotte.id);
    await fiche.locator('[data-rcd="supprimer"]').click();
    await dlg(p).locator('h2', { hasText: 'Supprimer' }).waitFor();
    await p.keyboard.press('Escape');
    await dlg(p).waitFor({ state: 'detached' });
    eq(ecritures.length, avant, 'supprimer : Entrée (Annuler) et Échap n’envoient rien');
    eq((await api(p, 'GET', '/api/v1/rover-accounts/' + flotte.id)).s, 200, 'supprimer : compte toujours là après Annuler');
    await ouvrir(flotte.id);
    await fiche.locator('[data-rcd="supprimer"]').click();
    await dlg(p).locator('h2', { hasText: 'Supprimer' }).waitFor();
    r = await cliquerPuis(p, bouton(dlg(p), 'Supprimer'), 'DELETE', new RegExp('^/api/v1/rover-accounts/' + flotte.id + '$'));
    eq(r.status(), 200, 'supprimer : requête DELETE acceptée');
    eq((await api(p, 'GET', '/api/v1/rover-accounts/' + flotte.id)).s, 404, 'supprimer : compte effacé au hub');
    ok(!(await main(p).locator('#rc-liste').textContent()).includes('flotte.essai'), 'supprimer : liste relue sans le compte');

    // La demande publique ne crée rien, même lorsque le libre-service est ouvert.
    const demandes = '/api/v1/rover-access/requests', depot = '/api/v1/rover-self/request';
    const usager = {username:'essai.demande',email:'exemple@example.invalid',consent:true};
    const inscrits = () => sql("SELECT count(*) FROM rover_accounts WHERE username='essai.demande'");
    const listeDemandes = async () => (await api(p,'GET',demandes)).j;
    const anonyme = await contexte(390);
    const visiteur = await page(anonyme);
    eq((await visiteur.goto(HUB+'/rover?lang=fr')).status(),404,'demande : application Rover éteinte au départ');
    eq(await visiteur.locator('#rv-demande').count(),0,'demande : formulaire éteint au départ');
    eq((await api(visiteur,'POST',depot,usager)).s,404,'demande : dépôt fermé au départ');
    eq((await listeDemandes()).enabled,false,'demande : indépendante du libre-service');
    await main(p).locator('#rc-recevoir').check();
    await cliquerPuis(p,main(p).locator('[data-rc="recevoir"]'),'PUT',/^\/api\/v1\/rover-access\/requests$/);
    eq((await listeDemandes()).enabled,true,'demande : réception ouverte après confirmation');
    const ouvrirRover = (on) => api(p,'PUT','/api/v1/public-pages/settings',{'pages_publiques.rover':on});
    eq((await api(visiteur,'POST',depot,usager)).s,404,'demande : application Rover encore éteinte');
    eq((await listeDemandes()).pending.length,0,'demande : aucun dossier sans la page publique');
    eq((await ouvrirRover(true)).s,200,'demande : application Rover activée séparément');
    eq((await api(visiteur,'POST',depot,{...usager,consent:false})).s,400,'demande : accord nécessaire');
    const tailles = [['fr',390],['en',390],['en',1440],['fr',1440]];
    for (const [lang,width] of tailles) {
      await visiteur.setViewportSize({width,height:900});
      const reponse = await visiteur.goto(HUB+'/rover?lang='+lang);
      eq(reponse.status(),200,'demande : écran accessible sans connexion');
      const bloc = visiteur.locator('#rv-demande');
      await bloc.waitFor();
      const boutonEnvoi = bloc.locator('#rv-demande-envoyer');
      await visiteur.waitForFunction(()=>document.querySelector('#rv-demande-envoyer').disabled);
      eq((await bloc.locator('#rv-h-demande').innerText()).trim(),lang==='fr'?'Demander un compte':'Request an account','demande : titre traduit');
      ok(await bloc.evaluate(el=>el.scrollWidth<=el.clientWidth && el.getBoundingClientRect().right<=innerWidth),'demande : largeur du formulaire');
      if (captures) await bloc.screenshot({path:path.join(captures,'demande-publique-'+lang+'-'+width+'.png')});
      await bloc.locator('#rv-demande-nom').fill(usager.username);
      await bloc.locator('#rv-demande-contact').fill(usager.email);
      ok(await boutonEnvoi.isDisabled(),'demande : consentement non coché');
    }
    await visiteur.check('#rv-demande-accord');
    const [transmission] = await Promise.all([visiteur.waitForResponse(x=>new URL(x.url()).pathname===depot),
      visiteur.click('#rv-demande-envoyer')]);
    eq(transmission.status(),202,'demande : acceptée pour examen');
    await visiteur.getByText('Demande reçue.', {exact:false}).waitFor();
    eq(inscrits(),'0','demande : aucun accès automatique');
    eq((await api(visiteur,'POST',depot,usager)).s,202,'demande : second envoi sans révéler le registre');
    eq((await listeDemandes()).pending.length,1,'demande : pas de doublon');
    await anonyme.close();
    for (const [lang,width] of tailles) {
      await p.setViewportSize({width,height:900});
      await p.evaluate(l=>localStorage.setItem('rtkc.lang',l),lang);
      await aller(p,'rovers-comptes.html');
      const bloc = main(p).locator('#rc-demandes');
      await bloc.locator('[data-rc="examiner"]').waitFor();
      ok(await bloc.evaluate(el=>el.scrollWidth<=el.clientWidth && el.getBoundingClientRect().right<=innerWidth),'demande : largeur administration');
      if (captures) await bloc.screenshot({path:path.join(captures,'demande-admin-'+lang+'-'+width+'.png')});
    }
    await main(p).locator('[data-rc="refuser"]').click();
    await bouton(dlg(p),'Annuler').click();
    const [demande] = (await listeDemandes()).pending;
    eq(demande.username,usager.username,'demande : annulation conserve la demande');
    await main(p).locator('[data-rc="examiner"]').click();
    eq(await p.inputValue('#rcf-nom'),usager.username,'demande : identité reprise');
    ok(await p.locator('#rcf-nom').evaluate(el=>el.readOnly),'demande : nom lié à la demande');
    await p.fill('#rcf-bases','ESC1');
    const creer = await cliquerPuis(p,bouton(dlg(p),'Créer'),'POST',/^\/api\/v1\/rover-accounts$/);
    eq([creer.status(),corps(creer).request_id,inscrits()],[201,demande.id,'1'],'demande : création sur validation humaine');
    await bouton(dlg(p),'J’ai noté, fermer').click();
    eq((await listeDemandes()).pending.length,0,'demande : coordonnées retirées après décision');
    eq((await api(p,'POST','/api/v1/rover-accounts',corps(creer))).s,409,'demande : une seule création');
    const autre = {...usager,username:'essai.refus'};
    eq((await api(p,'POST',depot,autre)).s,202,'demande : deuxième dossier');
    const refus = (await listeDemandes()).pending[0].id;
    eq((await api(p,'POST',demandes+'/reject',{request_id:refus})).s,200,'demande : refus de l’administration');
    eq((await listeDemandes()).pending.length,0,'demande : aucune adresse après refus');
    eq(sql("SELECT count(*) FROM rover_accounts WHERE username='essai.refus'"),'0','demande : aucun compte après refus');
    eq((await api(p,'PUT',demandes,{enabled:false})).s,200,'demande : fermeture de la réception');
    eq((await api(p,'POST',depot,autre)).s,404,'demande : fermeture immédiate');
    eq((await ouvrirRover(false)).s,200,'demande : application à nouveau fermée');

    // Saisie non effacée par la relecture périodique (30 s) : champs tapés puis quittés, cases.
    await aller(p, 'rovers-comptes.html');
    await p.fill('#rc-reserves', 'ESC1, ESC2');
    await p.check('#rc-j-etendu');
    await p.fill('#rc-j-jours', '45');
    await p.uncheck('#rc-l-ouvert');
    await p.fill('#rc-q', 'geo');
    await main(p).locator('h1').click();
    await attendreRelecture(p, '/api/v1/rover-accounts');
    eq([await p.inputValue('#rc-reserves'), await p.isChecked('#rc-j-etendu'), await p.inputValue('#rc-j-jours'), await p.isChecked('#rc-l-ouvert'), await p.inputValue('#rc-q')],
      ['ESC1, ESC2', true, '45', false, 'geo'], 'relecture : saisie gardée après la relecture périodique (champs et cases)');
    eq(await main(p).locator('#rc-liste [data-rc="ouvrir"]').count(), 1, 'relecture : filtre de recherche gardé');
    r = await cliquerPuis(p, main(p).locator('[data-rc="acces"]'), 'PUT', /^\/api\/v1\/rover-access$/);
    eq(corps(r).reserved, ['ESC1', 'ESC2'], 'relecture : « Enregistrer » envoie la saisie gardée');
    eq((await api(p, 'GET', '/api/v1/rover-accounts')).j.reserved, ['ESC1', 'ESC2'], 'relecture : relu au hub');

    // Téléphone : rien ne déborde.
    const ctxT = await contexte(360);
    const pt = await page(ctxT);
    await connecter(pt, 'admin', a.mdp);
    await aller(pt, 'rovers-comptes.html');
    ok(await pt.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : aucun défilement de côté (comptes)');
    await capture(pt, 'apres-comptes-ntrip-telephone');
    await aller(pt, 'acces-stations.html#ESC1');
    ok(await pt.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : aucun défilement de côté (accès des Stations)');
    await ctxT.close();

    // Anglais.
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await aller(p, 'rovers-comptes.html');
    eq((await main(p).locator('h1').first().textContent()).trim(), 'NTRIP accounts', 'anglais : titre traduit');
    eq(await V(p).locator('.subs a[aria-current="page"]').innerText(), 'NTRIP accounts', 'anglais : sous-onglet traduit');
    await aller(p, 'acces-stations.html');
    eq((await main(p).locator('h1').first().textContent()).trim(), 'Station access to the hub', 'anglais : accès des Stations traduit');
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));

    // ================= Bases › Accès des Stations =================
    await aller(p, 'bases.html');
    ok(await V(p).locator('.subs a[href="acces-stations.html"]').count() === 1, 'menu Bases : lien « Accès des Stations »');
    await aller(p, 'rovers.html');
    ok(await V(p).locator('.subs a[href="rovers-comptes.html"]').count() === 1, 'menu Rovers : lien « Comptes NTRIP »');
    await aller(p, 'acces-stations.html');
    eq(await V(p).locator('.subs a[aria-current="page"]').innerText(), 'Accès des Stations', 'accès : sous-onglet actif dans le menu Bases');
    ok((await main(p).textContent()).includes('Aucune base choisie'), 'accès : aucune base choisie au départ');
    await p.selectOption('#as-base', 'ESC1');
    await main(p).locator('#as-jetons').waitFor();
    eq(new URL(p.url()).hash, '#ESC1', 'accès : la base choisie est dans l’adresse');
    ok((await main(p).locator('#as-jetons').textContent()).includes('Aucun jeton'), 'accès : ESC1 sans jeton');

    // Certificat du hub.
    const caHub = (await api(p, 'GET', '/api/v1/station-ca')).j;
    ok(caHub.enabled === true && /^-----BEGIN CERTIFICATE-----/.test(caHub.ca_pem), 'AC : HTTPS des Stations activé sur ce hub d’essai');
    ok((await main(p).locator('#as-ca').textContent()).includes(caHub.ca_fingerprint_sha256), 'AC : empreinte affichée');
    if (await main(p).locator('[data-as="ca"]').isHidden()) await main(p).locator('#as-ca summary').click();
    ok(await main(p).locator('[data-as="ca"]').isVisible(), 'AC : téléchargement accessible');
    const telCa = p.waitForEvent('download');
    const reqCa = p.waitForResponse((x) => new URL(x.url()).pathname === '/api/v1/station-ca');
    await main(p).locator('[data-as="ca"]').click();
    eq((await reqCa).status(), 200, 'AC : GET /api/v1/station-ca envoyé');
    const ficCa = await telCa;
    eq(ficCa.suggestedFilename(), 'hub-ca.pem', 'AC : fichier hub-ca.pem');
    eq(fs.readFileSync(await ficCa.path(), 'utf8'), caHub.ca_pem, 'AC : contenu identique au certificat du hub');

    // Saisie gardée pendant la relecture, puis création d'un jeton.
    await p.uncheck('#as-p-operations-read');
    await p.check('#as-p-receiver-update');
    await p.fill('#as-jours', '90');
    await main(p).locator('h1').click();
    await capture(p, 'apres-acces-stations');
    await attendreRelecture(p, '/api/v1/bases/ESC1/station-tokens');
    eq([await p.isChecked('#as-p-operations-read'), await p.isChecked('#as-p-receiver-update'), await p.inputValue('#as-jours')], [false, true, '90'], 'jeton : relecture, saisie gardée');
    r = await cliquerPuis(p, main(p).locator('[data-as="creer"]'), 'POST', /^\/api\/v1\/bases\/ESC1\/station-tokens$/);
    eq(corps(r), { scopes: ['status:read', 'telemetry:write', 'metadata:write', 'receiver:update'], expires_days: 90 }, 'jeton : requête POST envoyée (portées choisies, 90 jours)');
    const jeton1 = await p.inputValue('#as-jeton');
    ok(/^st1\.[A-Za-z0-9]{12}\./.test(jeton1), 'jeton : affiché une fois (st1.…)');
    const bloc = await p.inputValue('#as-bloc');
    const portHttps = String(caHub.listen).split(':').pop();
    ok(bloc.startsWith('[hub]\n') && bloc.includes(':' + portHttps + '"') && bloc.includes('receiver_updates = true'), 'jeton : bloc [hub] de station.toml (port ' + portHttps + ', receiver_updates)');
    eq(bloc.split('\n')[1], 'url = "https://' + new URL(p.url()).hostname + ':' + portHttps + '"', 'jeton : adresse HTTPS exacte du hub dans le bloc [hub]');
    await capture(p, 'apres-acces-stations-jeton');
    await bouton(dlg(p), 'J’ai noté, fermer').click();
    let tk = (await api(p, 'GET', '/api/v1/bases/ESC1/station-tokens')).j.tokens;
    eq(tk.length, 1, 'jeton : relu au hub');
    const id1 = tk[0].token_id;
    ok(jeton1.startsWith('st1.' + id1 + '.'), 'jeton : le secret affiché est celui du jeton ' + id1);
    eq(tk[0].scopes, ['status:read', 'telemetry:write', 'metadata:write', 'receiver:update'], 'jeton : portées relues au hub');
    const jours = (new Date(tk[0].expires_at) - Date.now()) / 86400e3;
    ok(jours > 89 && jours <= 90.01, 'jeton : échéance dans 90 jours au hub');
    ok((await main(p).locator('#as-jetons').textContent()).includes(id1), 'jeton : liste relue');
    eq(await p.isChecked('#as-p-operations-read'), true, 'jeton : formulaire remis aux portées par défaut après création');

    // Remplacer : confirmation (Annuler par défaut).
    avant = ecritures.length;
    await main(p).locator(`[data-as="remplacer"][data-id="${id1}"]`).click();
    await dlg(p).waitFor();
    eq(await focusTexte(p), 'Annuler', 'remplacer : « Annuler » est le bouton par défaut');
    await bouton(dlg(p), 'Annuler').click();
    eq(ecritures.length, avant, 'remplacer : Annuler n’envoie rien');
    await main(p).locator(`[data-as="remplacer"][data-id="${id1}"]`).click();
    r = await cliquerPuis(p, bouton(dlg(p), 'Remplacer'), 'POST', new RegExp('^/api/v1/station-tokens/' + id1 + '/rotate$'));
    eq(r.status(), 200, 'remplacer : requête POST …/rotate acceptée');
    const nouveau = await r.json();
    eq(await p.inputValue('#as-jeton'), nouveau.token, 'remplacer : nouveau jeton affiché une fois');
    ok((await dlg(p).textContent()).includes('L’ancien jeton cesse de fonctionner'), 'remplacer : échéance de l’ancien jeton dite');
    await bouton(dlg(p), 'J’ai noté, fermer').click();
    tk = (await api(p, 'GET', '/api/v1/bases/ESC1/station-tokens')).j.tokens;
    const ancien = tk.find((x) => x.token_id === id1), neuf = tk.find((x) => x.token_id === nouveau.token_id);
    ok(ancien && ancien.rotated_to === nouveau.token_id && neuf && !neuf.revoked_at, 'remplacer : relu au hub (ancien remplacé, nouveau actif)');
    await main(p).locator('#as-anciens > summary').click();
    ok((await main(p).locator('#as-anciens').innerText()).includes('remplacé'), 'remplacer : ancien jeton et état visibles dans le pli');
    ok((await main(p).locator('#as-jetons').textContent()).includes('remplacé'), 'remplacer : liste relue');

    // Révoquer : Échap n'envoie rien, puis révoquer.
    avant = ecritures.length;
    await main(p).locator(`[data-as="revoquer"][data-id="${nouveau.token_id}"]`).click();
    await dlg(p).waitFor();
    eq(await focusTexte(p), 'Annuler', 'révoquer : « Annuler » est le bouton par défaut');
    await p.keyboard.press('Escape');
    await dlg(p).waitFor({ state: 'detached' });
    eq(ecritures.length, avant, 'révoquer : Échap n’envoie rien');
    await main(p).locator(`[data-as="revoquer"][data-id="${nouveau.token_id}"]`).click();
    r = await cliquerPuis(p, bouton(dlg(p), 'Révoquer'), 'DELETE', new RegExp('^/api/v1/station-tokens/' + nouveau.token_id + '$'));
    eq(r.status(), 200, 'révoquer : requête DELETE acceptée');
    tk = (await api(p, 'GET', '/api/v1/bases/ESC1/station-tokens')).j.tokens;
    ok(!!tk.find((x) => x.token_id === nouveau.token_id).revoked_at, 'révoquer : jeton révoqué au hub');
    ok((await main(p).locator('#as-jetons').textContent()).includes('révoqué'), 'révoquer : liste relue');
    eq(await main(p).locator(`[data-as="revoquer"][data-id="${nouveau.token_id}"]`).count(), 0, 'révoquer : plus de bouton pour un jeton révoqué');

    // Fiche de la base : lien vers ses accès.
    await aller(p, 'base.html#ESC1/recepteurs');
    const lien = main(p).locator('a[href="acces-stations.html#ESC1"]');
    eq(await lien.count(), 1, 'fiche › Récepteurs : lien vers les accès de la Station');
    await lien.click();
    await p.waitForURL(/acces-stations\.html#ESC1$/);
    await main(p).locator('#as-jetons').waitFor();
    ok((await main(p).locator('#as-jetons').textContent()).includes(id1), 'fiche › lien : page des accès de ESC1');
    await ctx.close();

    // ================= Droits =================
    const ca = await contexte();
    const pa = await page(ca);
    await connecter(pa, 'admin', a.mdp);
    for (const [u, role] of [['lecteur.comptes', 'viewer'], ['operateur.comptes', 'operator']]) {
      eq((await api(pa, 'POST', '/api/v1/users', { username: u, password: 'Essai-' + role + '-comptes-2026', role })).s, 200, `compte ${u} (${role}) créé par l'API`);
    }
    // Un autre administrateur modifie les bases entre deux lectures de la même recherche.
    eq((await api(pa, 'POST', '/api/v1/users', { username: 'proprio.pages', password: 'Essai-pages-comptes-2026', role: 'owner' })).s, 200,
      'pagination : propriétaire créé');
    for (let i = 1; i <= 21; i++) {
      const mp = 'PAGN' + String(i).padStart(2, '0');
      assert.strictEqual((await api(pa, 'POST', '/api/v1/bases', { mountpoint: mp, origin: 'local', identifier: 'EssaiPagination' })).s, 200, mp);
    }
    await aller(pa, 'rovers-comptes.html');
    const aide = main(pa).locator('#rc-reserves-aide');
    await aide.locator('summary').click();
    await aide.locator('input').fill('EssaiPagination');
    await aide.locator('[data-ajouter="PAGN20"]').waitFor();
    sql("UPDATE bases SET identifier = 'Autre' WHERE mountpoint IN ('PAGN01', 'PAGN02')");
    await bouton(aide, 'Suivante').click();
    await aide.locator('[data-ajouter="PAGN21"]').waitFor();
    eq([await aide.locator('[data-ajouter]').count(), await aide.locator('input').inputValue(), await pa.inputValue('#rc-reserves')],
      [19, 'EssaiPagination', 'ESC1, ESC2'], 'recherche NTRIP : de 21 à 19 bases, retour à la première page sans perdre le filtre ni les réservations');

    sql("UPDATE bases SET owner_id = (SELECT id FROM users WHERE username = 'proprio.pages') WHERE mountpoint BETWEEN 'PAGN01' AND 'PAGN11'");
    await aller(pa, 'comptes.html');
    const volet = main(pa).locator('[data-bases-de]').filter({ hasText: '11 bases' });
    await volet.locator('summary').click();
    sql("UPDATE bases SET owner_id = NULL WHERE mountpoint = 'PAGN01'");
    await volet.locator('[data-suite]').click();
    const actuel = main(pa).locator('[data-bases-de]').filter({ hasText: 'PAGN11' });
    await actuel.locator('[role=status]').waitFor();
    eq([await actuel.locator('summary').textContent(), await actuel.locator('[data-suite]').isDisabled(),
      (await actuel.locator('[role=status]').textContent()).includes('PAGN01')], ['10 bases', true, false],
      'propriétaire : de 11 à 10 bases, première page relue sans la base réattribuée');
    await ca.close();
    for (const [u, role] of [['lecteur.comptes', 'viewer'], ['operateur.comptes', 'operator']]) {
      const cx = await contexte();
      const px = await page(cx);
      await connecter(px, u, 'Essai-' + role + '-comptes-2026');
      await aller(px, 'rovers-comptes.html');
      ok((await main(px).locator('#rc-liste').textContent()).includes('geometre.essai'), `${role} : voit la liste des comptes`);
      eq((await api(px,'GET',demandes)).s,403,'demande : file réservée à l’administration');
      eq((await api(px,'PUT',demandes,{enabled:true})).s,403,'demande : réglage réservé à l’administration');
      eq((await api(px,'POST',demandes+'/reject',{request_id:refus})).s,403,'demande : refus réservé à l’administration');
      eq(await main(px).locator('#rc-demandes').count(),0,'demande : aucun contact hors administration');
      eq(await main(px).locator('[data-rc="nouveau"], [data-rc="acces"], [data-rc="journal"], [data-rc="totaux"], [data-rc="libre"]').count(), 0, `${role} : aucun bouton d'écriture (administrateur seulement, comme l'ancienne interface)`);
      eq((await api(px, 'PUT', '/api/v1/rover-access', { reserve_all: true })).s, 403, `${role} : le hub refuse aussi l'écriture`);
      await aller(px, 'acces-stations.html#ESC1');
      if (role === 'viewer') {
        ok((await main(px).textContent()).includes('Réservé aux opérateurs'), 'lecteur : accès des Stations réservé aux opérateurs');
      } else {
        ok((await main(px).locator('#as-jetons').textContent()).includes(id1), 'opérateur : voit les jetons (comme l’ancienne interface)');
        eq(await main(px).locator('[data-as="creer"]').count(), 1, 'opérateur : peut créer un jeton');
      }
      await cx.close();
    }
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-comptes-jetons : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
