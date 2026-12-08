// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Connexion » de l'interface Vigie (/vigie/connexion.html), dans Chromium, contre le vrai hub C
// lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute
// autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise.
// Vérifie les fonctions de l'ancienne page et les états des maquettes : champs vides, mot de passe
// refusé, changement de langue, connexion réussie (session par témoin), double authentification
// (code demandé, code faux, bon code), hub injoignable puis nouvel essai automatique au bout de
// 5 secondes, trop d'essais, session finie (#expiree), nom du hub réglable, mot de passe oublié
// sans courriel (#oubli), lien de remplacement invalide (#reinitialiser=…), touche Entrée ; et que
// le mot de passe n'est jamais écrit dans le balisage.
// Usage : node scripts/test-hub-vigie-connexion.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
    console.error('usage : node scripts/test-hub-vigie-connexion.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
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
  const PAGE = HUB + '/vigie/connexion.html';
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function contexte() {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  async function ouvrir(ctx, url) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    const rep = await p.goto(url || PAGE, { waitUntil: 'networkidle' });
    return { p, rep };
  }
  const visible = (p) => p.locator('[data-lang]:not([hidden])');
  const section = (p) => visible(p).locator('.login > section');
  const msg = (p) => section(p).locator('.msg');
  async function api(p, methode, chemin, corps) {
    return p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
  }

  try {
    // 1. Page servie par le hub C, politique bloquante, rien d'extérieur.
    let ctx = await contexte();
    let { p, rep } = await ouvrir(ctx);
    const ent = rep.headers();
    ok(rep.status() === 200 && /^text\/html/.test(ent['content-type']), 'page servie (200, text/html)');
    ok(ent['content-security-policy'] && /script-src 'self'/.test(ent['content-security-policy']) && !/report-only/i.test(Object.keys(ent).join(' ')),
      'politique de sécurité bloquante');
    ok(await p.title() === 'RTKC Hub — Connexion', 'titre de l\'onglet : nom par défaut du hub');
    eq(await visible(p).locator('.bar > div > div').first().textContent(), 'RTKC Hub', 'en-tête : « RTKC Hub »');
    eq(await section(p).locator('h1').textContent(), 'Connexion', 'formulaire français affiché');
    ok(await p.locator('[data-lang="en"] .login > section').innerHTML() === '', 'formulaire absent du bloc caché (un seul champ par nom)');
    ok(await p.locator('#login-id').count() === 1 && await p.locator('#login-mdp').count() === 1, 'identifiants de champ uniques');
    ok(await p.evaluate(() => document.activeElement === document.body), 'aucun champ choisi d\'office (comme la maquette)');

    // 2. Champs vides.
    await section(p).locator('button').first().click();
    eq(await msg(p).textContent(), 'Entrez l’identifiant et le mot de passe.', 'champs vides : message');
    ok(await section(p).locator('.fd.bad').count() === 2, 'champs vides : les deux champs signalés');
    ok(await p.evaluate(() => document.activeElement && document.activeElement.id) === 'login-id', 'champs vides : curseur dans l\'identifiant');

    // 3. Mot de passe refusé (touche Entrée).
    await p.fill('#login-id', 'admin');
    await p.fill('#login-mdp', 'mauvais-mot-de-passe');
    await p.press('#login-mdp', 'Enter');
    await p.waitForFunction(() => /incorrect/.test((document.querySelector('[data-lang]:not([hidden]) .msg') || {}).textContent || ''));
    eq(await msg(p).textContent(), 'Identifiant ou mot de passe incorrect. Vérifiez les majuscules, puis réessayez.', 'refus : texte de la maquette');
    ok(await msg(p).getAttribute('role') === 'alert', 'refus : annoncé (role=alert)');
    ok(await section(p).locator('.fd.bad input[aria-invalid="true"]').count() === 2, 'refus : deux champs en erreur, aria-invalid');
    ok(await p.inputValue('#login-id') === 'admin' && await p.getAttribute('#login-id', 'value') === 'admin', 'refus : identifiant gardé');
    ok(await p.inputValue('#login-mdp') === '', 'refus : mot de passe effacé');
    ok(await p.evaluate(() => document.activeElement.id) === 'login-mdp', 'refus : curseur dans le mot de passe');

    // 4. Le mot de passe tapé n'est jamais dans le balisage, même après un changement de langue.
    await p.fill('#login-mdp', 'secret-tape-0042');
    await visible(p).locator('.dispb').click();
    await visible(p).locator('[data-act=en]').click();
    await p.keyboard.press('Escape');
    eq(await section(p).locator('h1').textContent(), 'Sign in', 'anglais : formulaire dans le bloc anglais');
    eq(await msg(p).textContent(), 'Wrong username or password. Check capital letters, then try again.', 'anglais : message traduit (maquette)');
    ok(await p.locator('[data-lang="fr"] .login > section').innerHTML() === '', 'anglais : bloc français vidé');
    ok(await p.inputValue('#login-mdp') === 'secret-tape-0042' && await p.inputValue('#login-id') === 'admin', 'anglais : valeurs tapées gardées');
    ok(!(await p.content()).includes('secret-tape-0042'), 'mot de passe absent du balisage');
    await visible(p).locator('.dispb').click();
    await visible(p).locator('[data-act=fr]').click();
    await p.keyboard.press('Escape');

    // 5. Trop d'essais (réponse 429 du hub, simulée) et hub injoignable puis nouvel essai automatique.
    await p.clock.install();
    await p.route('**/api/v1/auth/login', (r) => r.fulfill({ status: 429, contentType: 'application/json', headers: { 'retry-after': '37' },
      body: JSON.stringify({ error: 'quota de requêtes atteint : réessayer dans 37 s', code: 'quota_exceeded', retryable: true, retry_after_s: 37 }) }));
    await section(p).locator('button').first().click();
    await p.waitForFunction(() => /Trop/.test((document.querySelector('[data-lang]:not([hidden]) .msg') || {}).textContent || ''));
    eq(await msg(p).textContent(), 'Trop d’essais. Réessayez dans 37 s.', '429 : délai du hub affiché');
    await p.unroute('**/api/v1/auth/login');
    await p.route('**/api/v1/auth/login', (r) => r.abort('connectionrefused'));
    await p.fill('#login-mdp', a.mdp);
    await section(p).locator('button').first().click();
    await p.waitForFunction(() => /ne répond pas/.test((document.querySelector('[data-lang]:not([hidden]) .msg') || {}).textContent || ''));
    eq(await msg(p).textContent(), 'Le hub ne répond pas pour le moment. Nouvel essai automatique dans 5 secondes.', 'injoignable : texte de la maquette');
    await p.unroute('**/api/v1/auth/login');
    const vers = p.waitForURL(HUB + '/vigie/accueil.html', { timeout: 15000 });
    await p.clock.runFor(5100);
    await vers;
    ok(new URL(p.url()).pathname === '/vigie/accueil.html', 'injoignable : nouvel essai au bout de 5 s, connexion, accueil Vigie');
    const me = await api(p, 'GET', '/api/v1/me');
    ok(me.s === 200 && me.j && (me.j.username === 'admin' || (me.j.user && me.j.user.username === 'admin')), 'session ouverte par témoin (/api/v1/me)');

    // 6. Nom du hub réglable : affiché en tête et dans le titre.
    const r1 = await api(p, 'PUT', '/api/v1/branding/name', { name: 'Hub du Bocage' });
    ok(r1.s === 200, 'nom du hub réglé par l\'administrateur');
    await ctx.close();
    ctx = await contexte();
    ({ p } = await ouvrir(ctx));
    await p.waitForFunction(() => document.title === 'Hub du Bocage — Connexion');
    eq(await visible(p).locator('.bar > div > div').first().textContent(), 'Hub du Bocage', 'nom réglé : en-tête');

    // 7. Double authentification : activée pour admin, puis code demandé, code faux, bon code.
    await p.fill('#login-id', 'admin');
    await p.fill('#login-mdp', a.mdp);
    await p.press('#login-mdp', 'Enter');
    await p.waitForURL(HUB + '/vigie/accueil.html');
    const su = await api(p, 'POST', '/api/v1/auth/totp/setup', { password: a.mdp });
    ok(su.s === 200 && su.j && su.j.secret, 'double authentification : secret obtenu');
    const en = await api(p, 'POST', '/api/v1/auth/totp/enable', { code: totp(su.j.secret) });
    ok(en.s === 200, 'double authentification : activée (' + en.s + ')');
    await ctx.close();
    ctx = await contexte();
    ({ p } = await ouvrir(ctx));
    await p.fill('#login-id', 'admin');
    await p.fill('#login-mdp', a.mdp);
    await p.press('#login-mdp', 'Enter');
    await p.locator('#login-code').waitFor();
    eq(await msg(p).textContent(), 'Votre compte demande aussi le code de double authentification.', 'code demandé : message');
    ok(await p.evaluate(() => document.activeElement.id) === 'login-code', 'code demandé : curseur dans le code');
    ok(await p.getAttribute('#login-code', 'autocomplete') === 'one-time-code' && await p.getAttribute('#login-code', 'inputmode') === 'numeric', 'code : clavier chiffré, remplissage du système');
    ok(await p.inputValue('#login-mdp') === a.mdp, 'code demandé : mot de passe gardé dans le champ');
    await p.fill('#login-code', totp(su.j.secret) === '000000' ? '111111' : '000000');
    await p.press('#login-code', 'Enter');
    await p.waitForFunction(() => /incorrect/.test((document.querySelector('[data-lang]:not([hidden]) .msg') || {}).textContent || ''));
    eq(await msg(p).textContent(), 'Code de double authentification incorrect ou déjà utilisé.', 'code faux : message');
    ok(await section(p).locator('.fd.bad #login-code').count() === 1, 'code faux : champ du code en erreur');
    await p.fill('#login-code', totp(su.j.secret, 1));
    const vers2 = p.waitForURL(HUB + '/vigie/accueil.html');
    await section(p).locator('button').first().click();
    await vers2;
    ok(true, 'bon code : connexion');
    await ctx.close();

    // 8. Session finie : message de la maquette, identifiant repris une fois puis oublié.
    ctx = await contexte();
    ({ p } = await ouvrir(ctx));
    await p.evaluate(() => sessionStorage.setItem('rtkc.compte', 'camille'));
    await p.goto(PAGE + '#expiree');
    await p.reload({ waitUntil: 'networkidle' });
    eq(await msg(p).textContent(), 'Votre session est finie. Reconnectez-vous pour continuer. Ce que vous aviez déjà enregistré est gardé.', 'session finie : texte de la maquette');
    ok(await msg(p).getAttribute('role') === 'status', 'session finie : role=status');
    ok(await p.getAttribute('#login-id', 'value') === 'camille', 'session finie : identifiant repris');
    ok(await p.evaluate(() => sessionStorage.getItem('rtkc.compte')) === null, 'session finie : identifiant effacé du navigateur');

    // 9. Mot de passe oublié sans courriel réglé : pas de bouton courriel, la commande de la machine.
    await p.goto(PAGE, { waitUntil: 'networkidle' });
    ok(await section(p).locator('button').count() === 1, 'sans courriel : un seul bouton (pas de lien par courriel)');
    await p.goto(PAGE + '#oubli');
    await p.reload({ waitUntil: 'networkidle' });
    eq(await section(p).locator('h1').textContent(), 'Mot de passe oublié', 'oubli : page');
    ok(/hubctl reset-password/.test(await section(p).textContent()), 'oubli : commande de la machine du hub');
    await section(p).locator('button').first().click();
    eq(await section(p).locator('h1').textContent(), 'Connexion', 'oubli : retour à la connexion');

    // 10. Lien de remplacement : contrôles de la page, puis lien refusé par le hub.
    await p.goto(PAGE + '#reinitialiser=jeton-invalide');
    await p.reload({ waitUntil: 'networkidle' });
    eq(await section(p).locator('h1').textContent(), 'Nouveau mot de passe', 'lien : page « Nouveau mot de passe »');
    await p.fill('#reinit-mdp', 'court');
    await section(p).locator('button').first().click();
    eq(await msg(p).textContent(), '10 caractères au moins.', 'lien : 10 caractères au moins');
    await p.fill('#reinit-mdp', 'NouveauMotDePasse-01');
    await p.fill('#reinit-encore', 'NouveauMotDePasse-02');
    await section(p).locator('button').first().click();
    eq(await msg(p).textContent(), 'Les deux mots de passe ne sont pas les mêmes.', 'lien : confirmation différente');
    await p.fill('#reinit-encore', 'NouveauMotDePasse-01');
    await p.press('#reinit-encore', 'Enter');
    await p.waitForFunction(() => /lien/.test((document.querySelector('[data-lang]:not([hidden]) .msg') || {}).textContent || ''));
    eq(await msg(p).textContent(), 'Ce lien ne sert plus : il est invalide, expiré ou déjà utilisé. Demandez-en un nouveau.', 'lien : refusé par le hub');
    ok(!(await p.content()).includes('NouveauMotDePasse'), 'lien : mots de passe absents du balisage');
    await ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-connexion : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
