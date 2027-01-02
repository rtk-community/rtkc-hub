// SPDX-License-Identifier: AGPL-3.0-or-later
// Carte « Position calculée par la Station » (contrat 24, propre au hub C), dans Chromium, contre le
// hub C lancé par c/rtkc-hub/tools/essai_position_calculee.py (127.0.0.1 seulement). La base a un
// envoi mesuré et une surveillance, sans fichier de seuils, dont le second calcul est sans avis.
// Usage : node scripts/test-hub-vigie-position-calculee.cjs http://127.0.0.1:PORT MOT_DE_PASSE CODE
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const OPTIONS = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const [hub, mdp, base] = process.argv.slice(2);
if (!hub || new URL(hub).hostname !== '127.0.0.1') { process.exit(2); }
const T = {
  fr: { titre: 'Position calculée par la Station', etat: 'écarts mesurés', sans: 'fait, sans avis', suivi: '7 jours suivis, sans avis', interdits: /concordant|en accord|vérifié|stable/i,
    jour: '26 déc.', phrase: 'Le hub montre ces écarts sans donner d’avis : ses essais ne sont pas terminés.' },
  en: { titre: 'Position computed by the Station', etat: 'differences measured', sans: 'done, no opinion', suivi: '7 days followed, no opinion', interdits: /\bagrees\b|agreement|verified|stable/i,
    jour: 'Dec 26', phrase: 'The hub shows these differences without giving an opinion: its trials are not finished.' }
};

(async () => {
  const nav = await chromium.launch(OPTIONS);
  const erreurs = [];
  try {
    for (const lg of ['fr', 'en']) {
      const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 } });
      await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
      await ctx.addInitScript((l) => { try { localStorage.setItem('rtkc.lang', l); } catch (e) { /* sans effet */ } }, lg);
      const p = await ctx.newPage();
      p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) erreurs.push(m.text()); });
      p.on('pageerror', (e) => erreurs.push(e.message));
      await p.goto(hub + '/vigie/connexion.html', { waitUntil: 'networkidle' });
      const s = await p.evaluate(async (m) => (await fetch('/api/v1/auth/login', { method: 'POST', credentials: 'same-origin',
        headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: 'admin', password: m }) })).status, mdp);
      assert.strictEqual(s, 200, 'connexion');
      await p.goto(hub + '/vigie/base.html#' + base, { waitUntil: 'networkidle' });
      const carte = p.locator('[data-lang]:not([hidden]) [data-position-calculee]').first();
      await carte.waitFor({ timeout: 30000 });
      const texte = await carte.innerText(), t = T[lg];
      for (const [quoi, bon] of [['titre', texte.includes(t.titre)], ['état écrit une seule fois', texte.split(t.etat).length === 2],
        ['second calcul sans avis', texte.includes(t.sans)], ['surveillance sans avis', texte.includes(t.suivi)], ['rien ne dit d’accord ni vérifié', !t.interdits.test(texte)],
        ['jour mesuré au format de Vigie', texte.includes(t.jour) && !texte.includes('2026-12-26')], ['phrase', texte.includes(t.phrase)]]) {
        console.log((bon ? 'ok    ' : 'ÉCHEC ') + 'carte (' + lg + ') : ' + quoi);
        if (!bon) process.exitCode = 1;
      }
      await ctx.close();
    }
    assert.deepStrictEqual(erreurs, []);
  } finally { await nav.close(); }
})().catch((e) => { console.error(e); process.exit(1); });
