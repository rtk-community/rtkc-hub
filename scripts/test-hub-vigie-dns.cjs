// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « DNS dynamique » de l'interface Vigie (/vigie/dns-repartition.html), dans Chromium, contre le vrai
// hub C lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ;
// toute autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise.
// Aucun fournisseur DNS n'est contacté : le mode reste « à blanc », aucun accès n'est créé.
// Usage : node scripts/test-hub-vigie-dns.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-dns.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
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

  const BASE = '/api/v1/dns/repartition';
  try {
    const ctx = await contexte();
    const p = await page(ctx);
    await connecter(p, 'admin', a.mdp);

    // ---------- Page vide : fonction éteinte, aucun groupe ----------
    await aller(p, 'dns-repartition.html');
    eq((await V(p).locator('main h1').first().textContent()).trim(), 'DNS dynamique', 'page : titre');
    ok((await V(p).locator('nav a[href="dns-repartition.html"]').count()) > 0, 'navigation : lien « DNS dynamique » dans les onglets de Serveur');
    let txt = await V(p).locator('main').textContent();
    ok(txt.includes('Fonction éteinte'), 'état vide : la fonction est annoncée éteinte');
    ok(txt.includes('Aucun groupe réglé'), 'état vide : message « aucun groupe »');
    ok(txt.includes('Rien n’a encore été enregistré'), 'état vide : journal vide annoncé');

    // ---------- Réglages généraux ----------
    await p.selectOption('#dns-allume', 'true');
    await p.fill('#dns-journal', '30');
    await cliquerPuis(p, bouton(section(p, 'Réglages généraux'), 'Enregistrer'), 'PUT', /\/dns\/repartition\/settings$/);
    let s = (await api(p, 'GET', BASE + '/settings')).j.settings;
    eq([s.allume, s.mode, s.journal_jours], [true, 'blanc', 30], 'réglages : allumé, à blanc, 30 jours, relus au hub');
    await aller(p, 'dns-repartition.html');
    txt = await V(p).locator('main').textContent();
    ok(txt.includes('À blanc : rien n’est écrit'), 'réglages : badge « à blanc » après rechargement');

    // Valeur refusée par le hub : message affiché, rien changé.
    await p.fill('#dns-journal', '99999');
    const refus = p.waitForResponse((r) => r.request().method() === 'PUT' && /\/settings$/.test(r.url()));
    await bouton(section(p, 'Réglages généraux'), 'Enregistrer').click();
    eq((await refus).status(), 400, 'réglages : durée du journal hors bornes refusée par le hub (400)');
    eq((await api(p, 'GET', BASE + '/settings')).j.settings.journal_jours, 30, 'réglages : valeur inchangée au hub');

    // ---------- Groupe : ajout par la page ----------
    await aller(p, 'dns-repartition.html');
    await bouton(V(p).locator('main'), 'Ajouter un groupe').first().click();
    await p.fill('#dns-ng-id', 'essai');
    await p.fill('#dns-ng-nom', 'caster.essai.invalid');
    await cliquerPuis(p, bouton(dlg(p), 'Ajouter'), 'PUT', /\/settings$/);
    s = (await api(p, 'GET', BASE + '/settings')).j.settings;
    eq(s.groupes.map((g) => g.id + ':' + g.nom), ['essai:caster.essai.invalid'], 'groupe : ajouté par la page, relu au hub');
    eq(s.groupes[0].mode_repartition, 'liste_simple', 'groupe : façon de répartir « liste simple » par défaut');

    // Deux serveurs, par la page.
    for (const [nom, adr, sonde] of [['alpha', '192.0.2.10', 'rover-a'], ['beta', '192.0.2.11', 'rover-b']]) {
      await aller(p, 'dns-repartition.html');
      await bouton(section(p, 'essai'), 'Ajouter un serveur').click();
      await p.fill('#dns-ns-nom', nom);
      await p.fill('#dns-ns-adr', adr);
      await p.fill('#dns-ns-sonde', sonde);
      const rep = await cliquerPuis(p, bouton(dlg(p), 'Ajouter'), 'PUT', /\/settings$/);
      if (rep.status() !== 200) { console.log('PUT serveur : ' + rep.status() + ' ' + (await rep.text())); }
    }
    s = (await api(p, 'GET', BASE + '/settings')).j.settings;
    eq(s.groupes[0].serveurs.map((x) => x.nom), ['alpha', 'beta'], 'serveurs : deux serveurs ajoutés par la page');

    // ---------- Choix de la façon de répartir ----------
    await aller(p, 'dns-repartition.html');
    const choix = p.locator('#dg-essai-mode_repartition');
    eq(await choix.locator('option').allTextContents(), ['Liste simple', 'Partage pondéré'], 'répartition : les deux façons sont proposées');
    await choix.selectOption('pondere');
    ok((await V(p).locator('main').textContent()).includes('part précise du trafic'), 'répartition : explication du partage pondéré affichée');
    await cliquerPuis(p, bouton(section(p, 'essai'), 'Enregistrer le groupe'), 'PUT', /\/settings$/);
    eq((await api(p, 'GET', BASE + '/settings')).j.settings.groupes[0].mode_repartition, 'pondere', 'répartition : partage pondéré enregistré, relu au hub');
    await aller(p, 'dns-repartition.html');
    eq(await p.locator('#dg-essai-mode_repartition').inputValue(), 'pondere', 'répartition : choix conservé après rechargement');

    // ---------- Cycle à blanc ----------
    const cyc = await cliquerPuis(p, bouton(section(p, 'essai'), 'Lancer un cycle à blanc'), 'POST', /\/cycle$/);
    eq(cyc.status(), 200, 'cycle à blanc : accepté par le hub');
    const rc = await cyc.json();
    eq(rc.groupes[0].ecrit, false, 'cycle à blanc : rien n’est écrit');
    txt = await V(p).locator('main').textContent();
    ok(txt.includes('Façon de répartir') && txt.includes('Serveurs'), 'état du groupe : répartition et serveurs affichés');

    // ---------- Journal ----------
    const j = (await api(p, 'GET', BASE + '/journal?limit=50')).j;
    ok(Array.isArray(j.journal) && j.journal.length > 0, 'journal : des entrées au hub (réglages, cycle)');
    await aller(p, 'dns-repartition.html');
    const lignes = await section(p, 'Journal').locator('tbody tr').count();
    ok(lignes > 0, 'journal : lignes affichées dans la page (' + lignes + ')');

    // ---------- Retour d'état d'origine : rien sauvegardé, bouton absent ----------
    eq(await bouton(section(p, 'essai'), 'Revenir à l’état d’origine').count(), 0, 'retour : pas de bouton tant que rien n’a été sauvegardé');

    // ---------- Mode actif : la page dit que rien n'est automatique et montre un serveur en panne encore publié ----------
    // Réponses du hub modifiées dans le navigateur seulement : le hub reste « à blanc », aucun fournisseur n'est contacté.
    ok((await V(p).locator('main').textContent()).includes('Rien n’est automatique'), 'page : « Rien n’est automatique » dans la présentation');
    eq(await V(p).locator('main').getByText('Aucune bascule automatique.').count(), 0, 'à blanc : pas d’avertissement du mode actif');
    let etatS = { publie: true, mesure: 'panne' }, etatG = {};
    const modifier = (motif, f) => p.route(motif, async (r) => {
      if (r.request().method() !== 'GET') { return r.continue(); }
      const rep = await r.fetch();
      const j = await rep.json();
      f(j);
      return r.fulfill({ response: rep, json: j });
    });
    await modifier('**' + BASE + '/settings', (j) => { j.settings.mode = 'actif'; });
    await modifier('**' + BASE + '/status', (j) => {
      j.mode = 'actif';
      Object.assign(j.groupes[0], etatG);
      Object.assign(j.groupes[0].serveurs[1], etatS);
    });
    await aller(p, 'dns-repartition.html');
    txt = await V(p).locator('main').textContent();
    ok(txt.includes('Aucune bascule automatique.') && txt.includes('reste dans le DNS tant que vous ne lancez pas le cycle'), 'actif : avertissement « aucune bascule automatique »');
    ok(txt.includes('Actif : écrit seulement quand vous lancez le cycle'), 'actif : badge');
    const rouge = V(p).locator('main p.msg[role="alert"]').filter({ hasText: 'encore présent dans le DNS' });
    eq(await rouge.count(), 1, 'actif : serveur en panne encore dans le DNS, message d’alerte');
    ok(/beta/.test(await rouge.textContent()) && !/alpha/.test(await rouge.textContent()), 'actif : le serveur en panne est nommé, lui seul');
    etatG = { a_relire: true, suspendu: true };
    await aller(p, 'dns-repartition.html');
    txt = await V(p).locator('main').textContent();
    ok(txt.includes('En panne et présent dans le DNS : beta') && !txt.includes('Lancez le cycle : il faut'), 'suspendu : la page ne demande pas de lancer le cycle');
    ok(txt.includes('Le prochain cycle relit le fournisseur'), 'écriture coupée : liste publiée annoncée non sûre');
    // Mode actif, aucun cycle encore lancé (ou écriture coupée) : le hub ne sait pas si le serveur en panne est dans le DNS.
    const inconnu = V(p).locator('main p.msg[role="alert"]').filter({ hasText: 'peut-être encore dans le DNS' });
    for (const publie of [false, true]) {
      etatG = {};
      etatS = { publie, mesure: 'panne', presence: 'inconnu' };
      await aller(p, 'dns-repartition.html');
      eq(await inconnu.count(), 1, `actif, présence inconnue (publié noté ${publie}) : message d’alerte`);
      ok(/beta/.test(await inconnu.textContent()) && /Lancez le cycle/.test(await inconnu.textContent()), 'présence inconnue : serveur nommé, lancer le cycle');
      eq(await rouge.count(), 0, 'présence inconnue : la page n’affirme pas « encore présent »');
    }
    etatS = { publie: false, mesure: 'panne', presence: 'absent' };
    await aller(p, 'dns-repartition.html');
    eq(await inconnu.count() + await rouge.count(), 0, 'en panne et absent du DNS : pas de message rouge');
    etatS = { publie: true, mesure: 'ok' };
    await aller(p, 'dns-repartition.html');
    eq(await rouge.count(), 0, 'actif : serveur sain, pas d’alerte');
    await p.unrouteAll({ behavior: 'wait' });
    await aller(p, 'dns-repartition.html');

    // ---------- Retrait du groupe ----------
    await bouton(section(p, 'essai'), 'Retirer le groupe').click();
    await cliquerPuis(p, bouton(dlg(p), 'Retirer'), 'PUT', /\/settings$/);
    eq((await api(p, 'GET', BASE + '/settings')).j.settings.groupes.length, 0, 'groupe : retiré par la page');

    // Remise à l'état de départ pour les essais suivants.
    await api(p, 'PUT', BASE + '/settings', { allume: false });
    await ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-dns : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
