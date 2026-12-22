// SPDX-License-Identifier: AGPL-3.0-or-later
// Traces des rovers dans la page Vigie « Système › Données » (/vigie/systeme-donnees.html), dans
// Chromium, contre le vrai hub C lancé par c/rtkc-hub/tools/essai_traces_rovers.py sur une base
// jetable (127.0.0.1 seulement ; toute autre adresse est refusée). Politique de sécurité en mode
// bloquant : aucune violation permise, aucune erreur de script.
// L'essai Python a laissé le réglage coupé et posé 3 points récents en base : la page les compte,
// l'administrateur allume (6 h), raccourcit (2 h, confirmation), essaie une durée trop longue, puis
// coupe (confirmation) ; chaque valeur est relue au hub. Puis la même page en anglais.
// Usage : node scripts/test-hub-vigie-traces.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
    console.error('usage : node scripts/test-hub-vigie-traces.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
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
  const R = '/api/v1/rovers/tracks/settings';
  try {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    const api = (methode, chemin, corps) => p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
    const V = () => p.locator('[data-lang]:not([hidden])');
    const dlg = () => V().locator('.dlg');
    const bouton = (loc, nom) => loc.getByRole('button', { name: nom, exact: true });
    const aller = async () => {
      await p.goto(HUB + '/vigie/systeme-donnees.html', { waitUntil: 'networkidle' });
      await V().locator('main h1').first().waitFor();
    };
    const rovers = (titre) => V().locator('main section').filter({ has: p.locator('h2', { hasText: titre }) });
    // Clique, attend la réponse PUT des traces, puis la page relue.
    const enregistrerPuis = async (loc) => {
      const rep = p.waitForResponse((r) => r.request().method() === 'PUT' && new URL(r.url()).pathname === R);
      await loc.click();
      const r = await rep;
      await p.waitForResponse((x) => x.request().method() === 'GET' && new URL(x.url()).pathname === R, { timeout: 5000 }).catch(() => null);
      await p.waitForTimeout(300);
      return r;
    };

    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const c = await api('POST', '/api/v1/auth/login', { username: 'admin', password: a.mdp });
    ok(c.s === 200, 'connexion de l’administrateur (' + c.s + ')');

    // ---------- Français ----------
    await aller();
    const avant = (await api('GET', R)).j;
    ok(avant.enabled === false && avant.points_kept === 3, 'hub : coupé, 3 points posés par l’essai');
    const sec = rovers('Calculs sur les rovers');
    const txt = await sec.textContent();
    ok(txt.includes('Traces des rovers'), 'ligne « Traces des rovers » dans « Calculs sur les rovers »');
    ok(txt.includes('Coupé, la position ne sert qu’en direct et la session n’en garde qu’un arrondi à 0,1°.'), 'texte : ce qui se passe quand c’est coupé');
    ok(txt.includes('3 points gardés.'), 'texte : points gardés comptés');
    ok(txt.includes('indiquez-le dans votre politique de confidentialité'), 'texte : rappel de la politique de confidentialité');
    ok(txt.includes('Demande « Traces des rovers » : sans trace gardée, rien n’est mesuré.'), 'âge des corrections : dépend des traces');
    const sw = V().getByRole('switch', { name: 'Traces des rovers : coupé' });
    eq(await sw.getAttribute('aria-checked'), 'false', 'interrupteur coupé');
    eq(await p.inputValue('#sd-traces'), '24', 'champ : 24 heures proposées');
    ok(await V().locator('#sd-traces').isEnabled(), 'champ libre : la durée se choisit avant d’allumer');
    eq(await V().locator('#sd-tracesh').textContent(), '24 heures proposées, 8784 au plus (un an).', 'aide du champ');

    // Allumer à 6 h.
    await p.fill('#sd-traces', '9000');
    eq(await V().locator('#sd-tracesh').textContent(), '9000 heures, c’est trop : 8784 heures au plus.', 'durée trop longue refusée dans la page');
    await p.fill('#sd-traces', '2.5');
    eq(await V().locator('#sd-tracesh').textContent(), 'Un nombre entier d’heures, entre 1 et 8784.', 'nombre non entier refusé dans la page');
    await sw.click();
    await p.waitForTimeout(300);
    eq((await api('GET', R)).j.enabled, false, 'rien envoyé tant que la durée est refusée');
    ok((await sec.textContent()).includes('Traces des rovers n’a pas changé. Corrigez d’abord'), 'refus dit à côté de l’interrupteur');
    eq(await sw.getAttribute('aria-checked'), 'false', 'interrupteur resté coupé');
    await p.fill('#sd-traces', '6');
    const r1 = await enregistrerPuis(sw);
    eq(r1.status(), 200, 'allumage immédiat (200)');
    let h = (await api('GET', R)).j;
    ok(h.enabled === true && h.hours === 6 && h.origin === 'reglage' && h.points_kept === 3, 'hub : allumé à 6 h, points gardés');
    await aller();
    eq(await V().getByRole('switch', { name: /^Traces des rovers/ }).getAttribute('aria-checked'), 'true', 'interrupteur relu allumé');
    eq(await p.inputValue('#sd-traces'), '6', 'durée relue dans la page');

    // Raccourcir à 2 h : confirmation d'abord.
    await p.fill('#sd-traces', '2');
    await bouton(V().locator('.save'), 'Enregistrer').click();
    ok((await dlg().textContent()).includes('Raccourcir efface tout de suite ce qui dépasse la nouvelle durée : Traces des rovers.'), 'raccourcir demande confirmation');
    await enregistrerPuis(bouton(dlg(), 'Raccourcir et enregistrer'));
    h = (await api('GET', R)).j;
    ok(h.enabled === true && h.hours === 2, 'hub : raccourci à 2 h');

    // Couper : confirmation, puis tout est effacé et le nombre de lignes effacées est dit.
    await aller();
    await V().getByRole('switch', { name: 'Traces des rovers : activé' }).click();
    ok((await dlg().textContent()).includes('Couper efface ce qu’il a gardé : Traces des rovers.'), 'couper demande confirmation');
    const r2 = await enregistrerPuis(bouton(dlg(), 'Couper et effacer'));
    eq((await r2.json()).erased, 3, 'couper : 3 points effacés (réponse du hub)');
    h = (await api('GET', R)).j;
    ok(h.enabled === false && h.hours === 0 && h.points_kept === 0, 'hub : coupé, plus aucun point');
    ok((await V().locator('main').textContent()).includes('3 ligne(s) effacée(s).'), 'annonce : lignes effacées');

    // ---------- Anglais ----------
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await aller();
    const ten = await rovers('Rover calculations').textContent();
    ok(ten.includes('Rover tracks') && ten.includes('When off, the position is only used live and the session keeps only a value rounded to 0.1°.'), 'anglais : ligne et texte');
    ok(ten.includes('No point kept.') && ten.includes('say so in your privacy policy'), 'anglais : points et rappel');
    ok(ten.includes('Needs “Rover tracks”: with no track kept, nothing is measured.'), 'anglais : âge des corrections');
    eq(await V().getByRole('switch', { name: 'Rover tracks: off' }).getAttribute('aria-checked'), 'false', 'anglais : interrupteur coupé');
    eq(await V().locator('#sd-tracesh').textContent(), '24 hours suggested, 8784 at most (one year).', 'anglais : aide du champ');
    // Allumage lent (réponse retenue) : le champ est figé, aucune durée tapée ne peut se perdre.
    let laisser;
    const retenue = new Promise((r) => { laisser = r; });
    const lent = async (q) => { if (q.request().method() === 'PUT') { await retenue; } await q.continue(); };
    await p.route('**' + R, lent);
    await V().getByRole('switch', { name: 'Rover tracks: off' }).click();
    ok(await V().locator('#sd-traces').isDisabled(), 'anglais : champ figé pendant l’enregistrement');
    laisser();
    await V().getByRole('switch', { name: 'Rover tracks: on' }).waitFor();
    await p.unroute('**' + R, lent);
    h = (await api('GET', R)).j;
    ok(h.enabled === true && h.hours === 24, 'anglais : allumé au clic, à la durée proposée');
    ok(await V().locator('#sd-traces').isEnabled(), 'anglais : champ libre après l’enregistrement');
    await p.fill('#sd-traces', '9999');
    eq(await V().locator('#sd-tracesh').textContent(), '9999 hours is too long: 8784 hours at most.', 'anglais : durée trop longue');
    await p.fill('#sd-traces', '12');
    await bouton(V().locator('.save'), 'Save').click();
    ok((await dlg().textContent()).includes('Shortening erases at once what is older than the new period: Rover tracks.'), 'anglais : raccourcir demande confirmation');
    await enregistrerPuis(bouton(dlg(), 'Shorten and save'));
    h = (await api('GET', R)).j;
    ok(h.enabled === true && h.hours === 12, 'anglais : passé à 12 h, relu au hub');
    await aller();
    await V().getByRole('switch', { name: 'Rover tracks: on' }).click();
    ok((await dlg().textContent()).includes('Turning it off erases what it kept: Rover tracks.'), 'anglais : couper demande confirmation');
    await enregistrerPuis(bouton(dlg(), 'Turn off and erase'));
    h = (await api('GET', R)).j;
    ok(h.enabled === false && h.hours === 0, 'anglais : coupé, relu au hub');
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
    await ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-traces : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
