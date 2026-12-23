// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Mon compte » de l'interface Vigie (/vigie/compte.html), dans Chromium, contre le vrai hub C
// lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute
// autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise.
// Un compte « propriétaire » et sa base sont créés par l'API du hub (compte administrateur), puis chaque
// fonction de la page est actionnée et son effet relu par l'API :
//   identité et rôle ; lien « Mon compte » de la coquille ; appareils connectés (liste, fermer une
//   session, déconnecter les autres) ; mot de passe (contrôles de la page, refus du hub, changement,
//   autres appareils déconnectés) ; notifications (refus du hub, enregistrement) ; accord pour la page
//   d'état publique ; double authentification (activation avec QR code et premier code, codes de
//   secours, nouveaux codes, désactivation) ; anglais ; téléphone (360 px) ; tout déconnecter ;
//   « Se déconnecter » ; aucun mot de passe ni code dans le balisage.
// Usage : node scripts/test-hub-vigie-compte.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
    console.error('usage : node scripts/test-hub-vigie-compte.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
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

const NOM = 'essai-compte';
const MDP1 = 'MotDePasseCompte-0001';
const MDP2 = 'MotDePasseCompte-0002';
const BASE = 'CPTE1';
const UA_TEL = 'Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Mobile/15E148 Safari/604.1';
const UA_PC = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64; rv:128.0) Gecko/20100101 Firefox/128.0';

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const PAGE = HUB + '/vigie/compte.html';
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  violations = [];
  const tapes = [MDP1, MDP2, 'mauvais-mot-de-passe-1'];
  async function contexte(o = {}) {
    const ctx = await nav.newContext(Object.assign({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' }, o));
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  async function page(ctx, url) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    await p.goto(url || HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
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
  // VIGIE_CAPTURES=dossier : copies d'écran pour la relecture (rien sinon).
  const capt = async (p, nom) => { if (process.env.VIGIE_CAPTURES) await p.screenshot({ path: require('path').join(process.env.VIGIE_CAPTURES, nom + '.png'), fullPage: true }); };
  const vis = (p) => p.locator('[data-lang]:not([hidden])');
  const main = (p) => vis(p).locator('main');
  const msg = (p, zone) => main(p).locator(`.msg[data-zone="${zone}"]`);
  const dlg = (p) => vis(p).locator('.voile .dlg');
  // Message d'un panneau : attend qu'il dise le texte attendu (15 s au plus), puis le rend.
  async function attendreMsg(p, zone, attendu) {
    await p.waitForFunction(({ zone, attendu }) => {
      const m = document.querySelector(`[data-lang]:not([hidden]) main .msg[data-zone="${zone}"]`);
      return m && m.textContent.trim() === attendu;
    }, { zone, attendu }, { timeout: 15000 }).catch(() => null);
    return msg(p, zone).count().then((k) => (k ? msg(p, zone).textContent() : '')).then((t) => t.trim());
  }
  async function ouvrir(p) {
    await p.goto(PAGE, { waitUntil: 'networkidle' });
    await main(p).locator('#cpt-compte').waitFor();
  }
  const valeur = (p, sel, lib) => main(p).locator(sel).locator('div', { has: p.locator(`span:text-is("${lib}")`) }).locator('span').nth(1).textContent();

  try {
    // 0. Données réelles par l'API : compte « propriétaire », sa base.
    const adm = await connecter({}, 'admin', a.mdp);
    ok(adm.r.s === 200, 'administrateur connecté (' + adm.r.s + ')');
    const cu = await api(adm.p, 'POST', '/api/v1/users', { username: NOM, password: MDP1, role: 'owner' });
    ok(cu.s === 200 || cu.s === 201, 'compte « ' + NOM + ' » créé (' + cu.s + ')');
    const id = cu.j.id;
    const cb = await api(adm.p, 'POST', '/api/v1/bases', { mountpoint: BASE, owner_id: id });
    ok(cb.s === 200 || cb.s === 201, 'base ' + BASE + ' créée pour ce compte (' + cb.s + ' ' + JSON.stringify(cb.j && cb.j.error) + ')');
    await adm.ctx.close();

    // Trois appareils : celui de l'essai, un téléphone, un autre ordinateur.
    const A = await connecter({}, NOM, MDP1);
    const tel = await connecter({ userAgent: UA_TEL }, NOM, MDP1);
    const pc = await connecter({ userAgent: UA_PC }, NOM, MDP1);
    ok(A.r.s === 200 && tel.r.s === 200 && pc.r.s === 200, 'trois sessions ouvertes (navigateur, téléphone, Firefox)');
    const p = A.p;

    // 1. Page servie, identité et rôle du hub.
    const rep = await p.goto(PAGE, { waitUntil: 'networkidle' });
    ok(rep.status() === 200 && /script-src 'self'/.test(rep.headers()['content-security-policy'] || ''), 'page servie (200, politique bloquante)');
    await main(p).locator('#cpt-compte').waitFor();
    eq((await main(p).locator('.ph h1').textContent()), 'Mon compte', 'titre de la page');
    ok(/Mon compte$/.test(await p.title()), 'titre de l\'onglet');
    eq(await valeur(p, '#cpt-compte', 'Identifiant'), NOM, 'identifiant : celui de /api/v1/me');
    eq(await valeur(p, '#cpt-compte', 'Rôle'), 'propriétaire', 'rôle : « owner » de /api/v1/me');
    eq(await valeur(p, '#cpt-compte', 'Double authentification'), 'désactivée', '2FA : désactivée (GET /api/v1/auth/totp)');
    eq(await valeur(p, '#cpt-compte', 'Appareils connectés'), '3 · 2 ordinateurs, téléphone', 'appareils : 3 sessions de /api/v1/me/sessions');
    ok(/^connecté depuis \d+ \S+ \d{4} · \d\d:\d\d$/.test(await valeur(p, '#cpt-compte', 'Cet appareil')), 'cet appareil : date de la session en cours');
    ok(await p.locator('[data-lang="en"] main').count() === 0 || (await p.locator('[data-lang="en"] .app').innerHTML()) === '', 'contenu absent du bloc caché');
    let s = await api(p, 'GET', '/api/v1/me/sessions');
    eq(await main(p).locator('#cpt-appareils tbody tr').count(), s.j.sessions.length, 'tableau des appareils : une ligne par session du hub');
    ok(await main(p).locator('#cpt-appareils tbody tr', { hasText: 'cet appareil' }).locator('button').count() === 0, 'cet appareil : pas de bouton pour se fermer soi-même');
    ok(await main(p).locator('#cpt-appareils tbody tr', { hasText: 'Firefox · Windows' }).count() === 1, 'appareil lisible : « Firefox · Windows »');
    ok(await main(p).locator('#cpt-appareils tbody tr', { hasText: 'Safari · iOS' }).count() === 1, 'appareil lisible : « Safari · iOS »');
    await capt(p, 'ordinateur');
    ok(await main(p).locator('#cpt-public').count() === 1, 'page d\'état publique : panneau présent (une base à soi)');

    // 2. Lien « Mon compte » du panneau du compte (coquille).
    await vis(p).locator('.bar > div:last-child > button').nth(2).click();
    eq(await p.locator('#compte-panneau a').getAttribute('href'), 'compte.html', 'coquille : « Mon compte » mène à compte.html');
    await p.keyboard.press('Escape');

    // 3. Fermer une session (Firefox) : le hub la révoque.
    await main(p).locator('#cpt-appareils tbody tr', { hasText: 'Firefox · Windows' }).locator('button.ib').click();
    eq(await attendreMsg(p, 'appareils', 'Appareil déconnecté.'), 'Appareil déconnecté.', 'fermer une session : message');
    s = await api(p, 'GET', '/api/v1/me/sessions');
    eq(s.j.sessions.length, 2, 'fermer une session : 2 sessions restent (API)');
    eq((await api(pc.p, 'GET', '/api/v1/me')).s, 401, 'fermer une session : l\'appareil fermé n\'a plus accès');
    eq(await main(p).locator('#cpt-appareils tbody tr').count(), 2, 'fermer une session : tableau relu');

    // 4. Mot de passe : contrôles de la page, refus du hub, changement.
    await main(p).locator('[data-a="aller-mdp"]').click();
    ok(await p.evaluate(() => document.activeElement.id) === 'cpt-actuel', '« Changer le mot de passe » : curseur dans le mot de passe actuel');
    await main(p).locator('#cpt-mdp [data-envoi]').click();
    eq((await main(p).locator('#cpt-mdp .fd.bad .hint').textContent()), 'Entrez le mot de passe actuel.', 'mot de passe : actuel demandé');
    await p.fill('#cpt-actuel', 'mauvais-mot-de-passe-1');
    await p.fill('#cpt-nouveau', 'court');
    await main(p).locator('#cpt-mdp [data-envoi]').click();
    eq((await main(p).locator('#cpt-mdp .fd.bad .hint').textContent()), '10 caractères au moins.', 'mot de passe : 10 caractères au moins');
    await p.fill('#cpt-nouveau', MDP2);
    await p.fill('#cpt-encore', MDP2 + 'x');
    await main(p).locator('#cpt-mdp [data-envoi]').click();
    eq((await main(p).locator('#cpt-mdp .fd.bad .hint').textContent()), 'Les deux mots de passe ne sont pas les mêmes.', 'mot de passe : confirmation différente');
    await p.fill('#cpt-encore', MDP2);
    await p.press('#cpt-encore', 'Enter');
    await main(p).locator('#cpt-mdp .fd.bad #cpt-actuel').waitFor();
    eq((await main(p).locator('#cpt-mdp .fd.bad .hint').textContent()), 'Mot de passe actuel incorrect.', 'mot de passe : refus du hub (actuel faux)');
    ok((await api(p, 'GET', '/api/v1/me')).s === 200, 'refus : la session continue');
    ok(!(await p.content()).includes(MDP2), 'mot de passe tapé absent du balisage');
    await p.fill('#cpt-actuel', MDP1);
    await main(p).locator('#cpt-mdp [data-envoi]').click();
    eq(await attendreMsg(p, 'mdp', 'Mot de passe changé : vos autres appareils sont déconnectés.'), 'Mot de passe changé : vos autres appareils sont déconnectés.', 'mot de passe changé : message');
    eq((await api(p, 'GET', '/api/v1/me')).s, 200, 'mot de passe changé : cet appareil reste connecté');
    eq((await api(tel.p, 'GET', '/api/v1/me')).s, 401, 'mot de passe changé : le téléphone est déconnecté');
    const essai = await connecter({}, NOM, MDP1);
    ok(essai.r.s === 401 || essai.r.s === 400, 'ancien mot de passe refusé (' + essai.r.s + ')');
    await essai.ctx.close();
    const neuf = await connecter({}, NOM, MDP2);
    eq(neuf.r.s, 200, 'nouveau mot de passe accepté');
    ok(await main(p).locator('#cpt-actuel').inputValue() === '', 'formulaire vidé après le changement');

    // 5. Notifications : refus du hub, puis enregistrement relu.
    await ouvrir(p);
    // Changer le courriel du compte demande le mot de passe actuel, dans un dialogue (le hub le
    // refuse sinon) ; Telegram et le webhook seuls ne demandent rien.
    ok(/demande votre mot de passe actuel/.test(await main(p).locator('#cpt-notif').textContent()), 'notifications : la page annonce que changer le courriel demande le mot de passe');
    const dlgCourriel = p.locator('.voile .dlg');
    await p.fill('#cpt-telegram', '42');
    await main(p).locator('#cpt-notif [data-envoi]').click();
    eq(await attendreMsg(p, 'notif', 'Canaux de notification enregistrés.'), 'Canaux de notification enregistrés.', 'notifications : Telegram seul enregistré sans mot de passe');
    eq(await p.locator('.voile').count(), 0, 'notifications : aucun dialogue quand le courriel ne change pas');
    await p.fill('#cpt-courriel', 'voleur@exemple.invalid');
    await main(p).locator('#cpt-notif [data-envoi]').click();
    await dlgCourriel.waitFor();
    eq(await dlgCourriel.locator('h2').textContent(), 'Changer l’adresse de courriel', 'notifications : courriel changé, le mot de passe actuel est demandé');
    await p.keyboard.press('Escape');
    await p.locator('.voile').waitFor({ state: 'detached' });
    eq((await api(p, 'GET', '/api/v1/me/channels')).j.email, null, 'notifications : dialogue abandonné, courriel inchangé');
    await main(p).locator('#cpt-notif [data-envoi]').click();
    await dlgCourriel.waitFor();
    await p.fill('#cpt-dlg-mdp', 'mauvais-mot-de-passe-1');
    await p.press('#cpt-dlg-mdp', 'Enter');
    await dlgCourriel.locator('.fd.bad .hint').waitFor();
    eq(await dlgCourriel.locator('.fd.bad .hint').textContent(), 'Mot de passe incorrect.', 'notifications : mauvais mot de passe refusé dans le dialogue');
    eq((await api(p, 'GET', '/api/v1/me/channels')).j.email, null, 'notifications : mauvais mot de passe, courriel inchangé');
    await p.keyboard.press('Escape');
    await p.locator('.voile').waitFor({ state: 'detached' });
    const sansMdp = await api(p, 'PATCH', '/api/v1/me/channels', { email: 'voleur@exemple.invalid' });
    eq([sansMdp.s, (await api(p, 'GET', '/api/v1/me/channels')).j.email], [400, null], 'notifications : le hub refuse le courriel sans mot de passe (session seule)');
    await p.fill('#cpt-courriel', 'pas-une-adresse');
    await main(p).locator('#cpt-notif [data-envoi]').click();
    await dlgCourriel.waitFor();
    await p.fill('#cpt-dlg-mdp', MDP2);
    await p.press('#cpt-dlg-mdp', 'Enter');
    await main(p).locator('#cpt-notif .fd.bad #cpt-courriel').waitFor();
    eq(await main(p).locator('#cpt-notif .fd.bad .hint').textContent(), 'Adresse de courriel invalide.', 'notifications : courriel refusé par le hub');
    await p.fill('#cpt-courriel', 'essai@exemple.invalid');
    await p.fill('#cpt-webhook', 'ftp://exemple.invalid/x');
    await main(p).locator('#cpt-notif [data-envoi]').click();
    await dlgCourriel.waitFor();
    await p.fill('#cpt-dlg-mdp', MDP2);
    await p.press('#cpt-dlg-mdp', 'Enter');
    await main(p).locator('#cpt-notif .fd.bad #cpt-webhook').waitFor();
    eq(await main(p).locator('#cpt-notif .fd.bad .hint').textContent(), 'Webhook : une adresse http(s) est attendue.', 'notifications : webhook refusé par le hub');
    ok(/Aucun serveur de courriel/.test(await main(p).locator('#cpt-notif').textContent()), 'notifications : hub sans serveur de courriel signalé');
    await p.fill('#cpt-webhook', 'https://exemple.invalid/alerte');
    await p.fill('#cpt-telegram', '123456789');
    await main(p).locator('#cpt-notif #cpt-courriel[data-actuel="essai@exemple.invalid"]').waitFor();
    await main(p).locator('#cpt-notif [data-envoi]').click();
    eq(await attendreMsg(p, 'notif', 'Canaux de notification enregistrés.'), 'Canaux de notification enregistrés.', 'notifications : enregistrées');
    eq(await p.locator('.voile').count(), 0, 'notifications : courriel déjà enregistré, le mot de passe n\'est pas redemandé');
    ok(!(await p.content()).includes(MDP2), 'notifications : mot de passe tapé absent du balisage');
    const c = await api(p, 'GET', '/api/v1/me/channels');
    eq([c.j.email, c.j.telegram_chat_id, c.j.webhook_url], ['essai@exemple.invalid', '123456789', 'https://exemple.invalid/alerte'], 'notifications : relues par l\'API');
    eq(await main(p).locator('#cpt-webhook').inputValue(), 'https://exemple.invalid/alerte', 'notifications : page relue');

    // 6. Page d'état publique : accord donné puis retiré.
    const tg = main(p).locator(`#cpt-public [data-mp="${BASE}"]`);
    eq(await tg.getAttribute('aria-pressed'), 'false', 'page publique : pas d\'accord par défaut');
    await tg.click();
    eq(await attendreMsg(p, 'public', `Accord donné : ${BASE} peut paraître sur la page publique.`), `Accord donné : ${BASE} peut paraître sur la page publique.`, 'page publique : accord donné');
    let pc2 = await api(p, 'GET', '/api/v1/public-status/consent');
    ok(pc2.j.bases.some((b) => b.mountpoint === BASE && b.enabled), 'page publique : accord relu par l\'API');
    eq(await main(p).locator(`#cpt-public [data-mp="${BASE}"]`).getAttribute('aria-pressed'), 'true', 'page publique : interrupteur relu');
    await main(p).locator(`#cpt-public [data-mp="${BASE}"]`).click();
    eq(await attendreMsg(p, 'public', `Accord retiré : ${BASE} ne paraît plus sur la page publique.`), `Accord retiré : ${BASE} ne paraît plus sur la page publique.`, 'page publique : accord retiré');
    pc2 = await api(p, 'GET', '/api/v1/public-status/consent');
    ok(pc2.j.bases.some((b) => b.mountpoint === BASE && !b.enabled), 'page publique : retrait relu par l\'API');

    // 7. Double authentification : activation.
    await main(p).locator('[data-a="totp-on"]').click();
    await dlg(p).waitFor();
    eq(await dlg(p).locator('h2').textContent(), 'Activer la double authentification', 'activation : dialogue');
    ok(await p.evaluate(() => Vigie.occupe()), 'dialogue ouvert : la relecture ne réécrit pas la page');
    await p.fill('#cpt-dlg-mdp', 'mauvais-mot-de-passe-1');
    await dlg(p).locator('[data-envoi]').click();
    await dlg(p).locator('.fd.bad').waitFor();
    eq(await dlg(p).locator('.fd.bad .hint').textContent(), 'Mot de passe incorrect.', 'activation : mot de passe refusé par le hub');
    await p.fill('#cpt-dlg-mdp', MDP2);
    await p.press('#cpt-dlg-mdp', 'Enter');
    await dlg(p).locator('[data-qr] svg').waitFor();
    eq(await dlg(p).locator('h2').textContent(), 'Scanner avec l’application', 'activation : QR code du hub');
    await capt(p, 'qr');
    const secret = (await dlg(p).locator('code').textContent()).trim();
    ok(/^[A-Z2-7]{16,}$/.test(secret), 'activation : clé affichée (base32)');
    ok(/TOTP, 6 chiffres, 30 s/.test(await dlg(p).textContent()), 'activation : paramètres TOTP du hub');
    await p.fill('#cpt-dlg-code', totp(secret) === '000000' ? '111111' : '000000');
    await dlg(p).locator('[data-envoi]').click();
    await dlg(p).locator('.fd.bad').waitFor();
    eq(await dlg(p).locator('.fd.bad .hint').textContent(), 'Code incorrect : vérifiez l’heure du téléphone et recommencez.', 'activation : code faux refusé');
    await p.fill('#cpt-dlg-code', totp(secret));
    await dlg(p).locator('[data-envoi]').click();
    await dlg(p).locator('[data-codes]').waitFor();
    await capt(p, 'codes');
    const codes = (await dlg(p).locator('[data-codes] li').allTextContents()).map((x) => x.trim());
    let st = await api(p, 'GET', '/api/v1/auth/totp');
    ok(st.j.enabled === true && st.j.recovery_left === codes.length && codes.length >= 8, `activation : relue par l'API (${codes.length} codes de secours)`);
    await p.keyboard.press('Escape');
    ok(await dlg(p).count() === 1, 'codes de secours : Échap ne ferme pas (il faut les avoir notés)');
    await dlg(p).locator('[data-a="annuler"]').click();
    await p.waitForFunction(() => !document.querySelector('.voile'));
    await main(p).locator('#cpt-totp [data-a="totp-off"]').waitFor({ timeout: 15000 });
    eq(await attendreMsg(p, 'totp', 'Double authentification activée.'), 'Double authentification activée.', 'activation : message');
    eq(await valeur(p, '#cpt-compte', 'Double authentification'), 'activée', 'activation : panneau du compte');
    eq(await valeur(p, '#cpt-compte', 'Codes de secours'), codes.length + ' restants', 'activation : codes restants');
    ok(!(await p.content()).includes(codes[0]), 'codes de secours absents de la page une fois le dialogue fermé');

    // 8. Nouveaux codes de secours (avec un code de secours), puis les anciens ne valent plus.
    await main(p).locator('[data-a="totp-codes"]').click();
    await p.fill('#cpt-dlg-mdp', MDP2);
    await p.fill('#cpt-dlg-code', codes[0]);
    await dlg(p).locator('[data-envoi]').click();
    await dlg(p).locator('[data-codes]').waitFor();
    const codes2 = (await dlg(p).locator('[data-codes] li').allTextContents()).map((x) => x.trim());
    ok(codes2.length === codes.length && !codes2.includes(codes[1]), 'nouveaux codes : une nouvelle série');
    await dlg(p).locator('[data-a="annuler"]').click();
    eq(await attendreMsg(p, 'totp', 'Nouveaux codes de secours créés : les anciens ne valent plus.'), 'Nouveaux codes de secours créés : les anciens ne valent plus.', 'nouveaux codes : message');
    st = await api(p, 'GET', '/api/v1/auth/totp');
    eq(st.j.recovery_left, codes2.length, 'nouveaux codes : relus par l\'API');

    // 9. Désactivation : ancien code refusé, nouveau code accepté.
    await main(p).locator('[data-a="totp-off"]').click();
    await p.fill('#cpt-dlg-mdp', MDP2);
    await p.fill('#cpt-dlg-code', codes[1]);
    await dlg(p).locator('[data-envoi]').click();
    await dlg(p).locator('.fd.bad').waitFor();
    eq(await dlg(p).locator('.fd.bad .hint').textContent(), 'Code incorrect ou déjà utilisé.', 'désactivation : ancien code de secours refusé');
    await p.fill('#cpt-dlg-code', codes2[0]);
    await dlg(p).locator('[data-envoi]').click();
    eq(await attendreMsg(p, 'totp', 'Double authentification désactivée.'), 'Double authentification désactivée.', 'désactivation : message');
    st = await api(p, 'GET', '/api/v1/auth/totp');
    eq(st.j.enabled, false, 'désactivation : relue par l\'API');
    ok(await main(p).locator('[data-a="totp-on"]').count() === 1, 'désactivation : bouton « Activer » de retour');
    ok(!(await p.content()).includes(MDP2), 'mots de passe absents du balisage');

    // 10. Anglais : textes et message traduits ; page relue dans le bloc anglais.
    await vis(p).locator('.dispb').click();
    await vis(p).locator('[data-act=en]').click();
    await p.keyboard.press('Escape');
    await vis(p).locator('#cpt-compte').waitFor();
    eq(await main(p).locator('.ph h1').textContent(), 'My account', 'anglais : titre');
    eq(await valeur(p, '#cpt-compte', 'Role'), 'owner', 'anglais : rôle');
    eq((await msg(p, 'totp').textContent()).trim(), 'Two-factor authentication turned off.', 'anglais : message traduit');
    ok((await p.locator('[data-lang="fr"] .app').innerHTML()) === '', 'anglais : bloc français vidé');
    await p.fill('#cpt-actuel', 'mauvais-mot-de-passe-1');
    await p.fill('#cpt-nouveau', MDP1);
    await p.fill('#cpt-encore', MDP1);
    await main(p).locator('#cpt-mdp [data-envoi]').click();
    await main(p).locator('#cpt-mdp .fd.bad #cpt-actuel').waitFor();
    eq(await main(p).locator('#cpt-mdp .fd.bad .hint').textContent(), 'Current password is wrong.', 'anglais : refus du hub traduit');
    await capt(p, 'anglais');
    await vis(p).locator('.dispb').click();
    await vis(p).locator('[data-act=fr]').click();
    await p.keyboard.press('Escape');

    // 11. Téléphone (360 px) : rien ne dépasse de côté, panneaux les uns sous les autres.
    const ctxT = await contexte(Object.assign({}, devices['Pixel 5'], { viewport: { width: 360, height: 780 }, locale: 'fr-FR' }));
    const pt = await page(ctxT);
    eq((await api(pt, 'POST', '/api/v1/auth/login', { username: NOM, password: MDP2 })).s, 200, 'téléphone : connexion');
    await ouvrir(pt);
    await capt(pt, 'telephone');
    ok(await pt.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : aucun défilement de côté à 360 px');
    const xs = await pt.evaluate(() => [...document.querySelectorAll('[data-lang]:not([hidden]) main .g > section')].map((e) => Math.round(e.getBoundingClientRect().left)));
    ok(xs.length >= 5 && xs.every((x) => x === xs[0]), 'téléphone : panneaux en une colonne');

    // 12. Déconnecter les autres appareils (le téléphone et la connexion « neuf »).
    await ouvrir(p);
    s = await api(p, 'GET', '/api/v1/me/sessions');
    ok(s.j.sessions.length >= 3, 'autres appareils : plusieurs sessions (' + s.j.sessions.length + ')');
    await main(p).locator('[data-a="autres"]').click();
    await dlg(p).waitFor();
    eq(await dlg(p).locator('h2').textContent(), 'Déconnecter les autres appareils ?', 'autres appareils : confirmation');
    await dlg(p).locator('[data-a="ok"]').click();
    eq(await attendreMsg(p, 'compte', (s.j.sessions.length - 1) + ' appareils déconnectés.'), (s.j.sessions.length - 1) + ' appareils déconnectés.', 'autres appareils : message');
    s = await api(p, 'GET', '/api/v1/me/sessions');
    ok(s.j.sessions.length === 1 && s.j.sessions[0].current, 'autres appareils : seule cette session reste (API)');
    eq((await api(pt, 'GET', '/api/v1/me')).s, 401, 'autres appareils : le téléphone n\'a plus accès');
    eq((await api(neuf.p, 'GET', '/api/v1/me')).s, 401, 'autres appareils : l\'autre navigateur n\'a plus accès');

    // 13. Tout déconnecter : retour à la connexion, plus aucune session.
    await main(p).locator('[data-a="tout"]').click();
    await dlg(p).locator('[data-a="annuler"]').click();
    ok(await dlg(p).count() === 0 && (await api(p, 'GET', '/api/v1/me')).s === 200, 'tout déconnecter : « Annuler » ne fait rien');
    await main(p).locator('[data-a="tout"]').click();
    await Promise.all([p.waitForURL(/connexion\.html/), dlg(p).locator('[data-a="ok"]').click()]);
    eq((await api(p, 'GET', '/api/v1/me')).s, 401, 'tout déconnecter : cet appareil aussi');

    // 14. « Se déconnecter ».
    eq((await api(p, 'POST', '/api/v1/auth/login', { username: NOM, password: MDP2 })).s, 200, 'reconnexion');
    await ouvrir(p);
    await Promise.all([p.waitForURL(/connexion\.html/), main(p).locator('[data-a="sortir"]').click()]);
    eq((await api(p, 'GET', '/api/v1/me')).s, 401, '« Se déconnecter » : session fermée');

    // 15. Sans session : la page renvoie à la connexion.
    await p.goto(PAGE);
    await p.waitForURL(/connexion\.html/);
    ok(true, 'sans session : renvoi à la connexion');
    for (const x of tapes) ok(!(await p.content()).includes(x), 'balisage sans mot de passe tapé');
    for (const k of [A, tel, pc, neuf]) await k.ctx.close();
    await ctxT.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-compte : ${n} vérifications, OK`);
})().catch((e) => {
  console.error('ÉCHEC ' + (e && e.message ? e.message : e));
  if (violations.length) console.error('erreurs de la page : ' + violations.slice(0, 5).join(' | '));
  process.exit(1);
});
