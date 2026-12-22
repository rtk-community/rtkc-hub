// SPDX-License-Identifier: AGPL-3.0-or-later
// Ce qui part chez le fournisseur d'IA (docs/hub-c/assistant-ia.md) dans la page Vigie « Agents IA », dans
// Chromium, contre le vrai hub C lancé par c/rtkc-hub/tools/essai_ia_apercu.py sur une base jetable (127.0.0.1
// seulement ; toute autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation
// permise, aucune erreur de script. En français puis en anglais :
//   - l'avertissement est affiché à côté de l'assistant : fournisseur, ce qui part, ce qui est retiré ;
//   - « Voir ce qui sera envoyé » montre l'aperçu (adresse, modèle, message avec le résumé et la question
//     protégés), sans aucune donnée personnelle de la base PRIV1 ; « Fermer l'aperçu » le retire ;
//   - aucune demande n'est envoyée (le journal des demandes ne change pas ; le faux fournisseur est
//     contrôlé par l'essai Python).
// Usage : node scripts/test-hub-vigie-ia-apercu.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE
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
    console.error('usage : node scripts/test-hub-vigie-ia-apercu.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}

let n = 0;
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
}

const INTERDITS = ['203.0.113.9', '10.8.0.5', '198.51.100.23', '192.0.2.44', '192.168.0.12', 'jean.dupont@exemple.fr',
  'paul@exemple.net', '47.123456', '-1.654321', '4300000.12', 'cpu-0123abcd', 'STR;PRIV1', 'cle-essai-factice'];

const T = {
  fr: {
    titre: 'Avant d’envoyer : ce qui part chez un fournisseur extérieur', fournisseur: 'Fournisseur : Anthropic (API Messages)',
    part: 'Partent : votre question', retire: 'Retirés avant l’envoi : adresses IP, courriels, propriétaires',
    arrondi: 'arrondies à 0,1°', bouton: 'Voir ce qui sera envoyé', apercu: 'Ce qui partirait (rien n’est envoyé)',
    retraits: 'retirés avant l’envoi', fermer: 'Fermer l’aperçu', message: 'Message envoyé (résumé de situation et question)',
  },
  en: {
    titre: 'Before sending: what goes to an outside provider', fournisseur: 'Provider: Anthropic (Messages API)',
    part: 'Sent: your question', retire: 'Removed before sending: IP addresses, e-mail addresses, owners',
    arrondi: 'rounded to 0.1°', bouton: 'Show what will be sent', apercu: 'What would be sent (nothing is sent)',
    retraits: 'removed before sending', fermer: 'Close the preview', message: 'Message sent (situation summary and question)',
  },
};

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  try {
    for (const lg of ['fr', 'en']) {
      const t = T[lg];
      const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: lg === 'en' ? 'en-GB' : 'fr-FR', timezoneId: 'UTC' });
      await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
      await ctx.addInitScript((l) => { try { localStorage.setItem('rtkc.lang', l); } catch (e) { /* stockage refusé */ } }, lg);
      const p = await ctx.newPage();
      p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
      p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
      const asks = [];
      p.on('request', (r) => { if (/\/api\/v1\/ai\/ask/.test(r.url())) asks.push(r.url()); });
      await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
      const r = await p.evaluate(async (mdp) => (await fetch('/api/v1/auth/login', { method: 'POST', credentials: 'same-origin',
        headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: 'admin', password: mdp }) })).status, a.mdp);
      ok(r === 200, `${lg} : connexion de admin`);
      const avant = await p.evaluate(async () => ((await (await fetch('/api/v1/ai/requests', { credentials: 'same-origin' })).json()).requests || []).length);

      await p.goto(HUB + '/vigie/agents.html', { waitUntil: 'networkidle' });
      const main = p.locator('[data-lang]:not([hidden]) main');
      const av = main.locator('#ag-avertissement');
      await av.waitFor({ state: 'visible', timeout: 20000 });
      const tav = await av.innerText();
      ok(tav.includes(t.titre), `${lg} : avertissement, titre`);
      ok(tav.includes(t.fournisseur), `${lg} : avertissement, fournisseur nommé`);
      ok(tav.includes(t.part), `${lg} : avertissement, ce qui part`);
      ok(tav.includes(t.retire) && tav.includes(t.arrondi), `${lg} : avertissement, ce qui est retiré et arrondi`);
      ok((await av.getAttribute('role')) === 'note', `${lg} : avertissement lisible par les lecteurs d’écran (role=note)`);
      // l'avertissement est dans la carte de l'assistant, avant le bouton d'envoi
      const ordre = await p.evaluate(() => {
        const m = document.querySelector('[data-lang]:not([hidden]) main');
        const x = m.querySelector('#ag-avertissement'), y = m.querySelector('#ag-demander');
        return !!(x && y && x.closest('section') === y.closest('section') && (x.compareDocumentPosition(y) & Node.DOCUMENT_POSITION_FOLLOWING));
      });
      ok(ordre, `${lg} : avertissement dans la carte de l’assistant, avant « Demander »`);

      await main.locator('#ag-question').fill('Pourquoi PRIV1 coupe-t-elle ? Relais 192.0.2.44, écrire à paul@exemple.net');
      await main.locator('#ag-base').fill('PRIV1');
      const bouton = main.locator('#ag-apercu');
      ok((await bouton.innerText()).trim() === t.bouton, `${lg} : bouton « ${t.bouton} »`);
      await bouton.click();
      const ap = main.locator('#ag-apercu-contenu');
      await ap.waitFor({ state: 'visible', timeout: 20000 });
      const tap = await ap.innerText();
      ok(tap.includes(t.apercu), `${lg} : aperçu, titre`);
      ok(/Anthropic \(API Messages\) · http:\/\/127\.0\.0\.1:\d+\/v1\/messages/.test(tap), `${lg} : aperçu, fournisseur et adresse`);
      ok(tap.includes(t.retraits), `${lg} : aperçu, retraits comptés`);
      ok(tap.includes(t.message), `${lg} : aperçu, message envoyé`);
      const msg = await ap.locator('details[open] pre').first().innerText();
      ok(msg.startsWith('Résumé de situation du hub (JSON) :'), `${lg} : aperçu, le message commence par le résumé`);
      ok(msg.includes('"mountpoint":"PRIV1"') && msg.includes('"lat":47.1') && msg.includes('"lon":-1.7'), `${lg} : aperçu, base PRIV1, position arrondie`);
      ok(msg.includes('Relais [adresse IP], écrire à [courriel]'), `${lg} : aperçu, question protégée`);
      const tout = await main.innerText() + (await ap.innerHTML());
      const vus = INTERDITS.filter((x) => tout.includes(x) && !(x === '192.0.2.44' || x === 'paul@exemple.net'));
      ok(vus.length === 0, `${lg} : aucune donnée personnelle de PRIV1 dans l’aperçu (${vus})`);
      ok(!msg.includes('192.0.2.44') && !msg.includes('paul@exemple.net'), `${lg} : la question tapée n’est pas envoyée telle quelle`);
      ok((await ap.locator('pre').allInnerTexts()).every((x) => !x.includes('cle-essai-factice')), `${lg} : clé d’API jamais montrée`);

      // l'aperçu survit à la relecture automatique de la page, puis se ferme
      await p.waitForTimeout(500);
      await main.locator('#ag-apercu-fermer').click();
      await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) main #ag-apercu-contenu'), null, { timeout: 10000 });
      ok(true, `${lg} : « ${t.fermer} » retire l’aperçu`);

      const apres = await p.evaluate(async () => ((await (await fetch('/api/v1/ai/requests', { credentials: 'same-origin' })).json()).requests || []).length);
      ok(apres === avant && asks.length === 0, `${lg} : aucune demande envoyée par l’aperçu (${avant} → ${apres}, ${asks.length} appel(s) à /ai/ask)`);
      await ctx.close();
    }
    ok(violations.length === 0, `aucune violation de la politique de sécurité ni erreur de script (${violations.join(' | ')})`);
  } finally {
    await nav.close();
  }
  console.log(`test-hub-vigie-ia-apercu : ${n} vérifications, 0 échec`);
})().catch((e) => {
  console.error('ÉCHEC ' + (e && e.message ? e.message : e));
  process.exit(1);
});
