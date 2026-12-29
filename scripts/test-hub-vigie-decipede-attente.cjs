// SPDX-License-Identifier: AGPL-3.0-or-later
// Bases › Decipede, selon ce que le hub propose (HUB_DECIPEDE, jeton de réseau déjà créé), dans Chromium contre le
// vrai hub C lancé par c/rtkc-hub/tools/essai_decipede_attente.py (127.0.0.1 seulement).
//   neuf     : ni menu, ni Index, ni recherche ; l'adresse directe dit comment brancher une Decipede ;
//   allume   : la page est au menu et le jeton peut être créé ;
//   existant : la page est au menu, le jeton se renouvelle ; le retrait prévient avant qu'un autre ne pourra pas être
//              créé, puis la page quitte le menu.
// Usage : node scripts/test-hub-vigie-decipede-attente.cjs --hub http://127.0.0.1:PORT --mdp MDP --etat neuf|allume|existant
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }

const a = {};
for (let v = process.argv.slice(2), i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
if (!a.hub || !a.mdp || !['neuf', 'allume', 'existant'].includes(a.etat) || new URL(a.hub).hostname !== '127.0.0.1') {
  console.error('usage : --hub http://127.0.0.1:PORT --mdp MDP --etat neuf|allume|existant');
  process.exit(2);
}
const propose = a.etat !== 'neuf';
const TXT = {
  fr: { attente: 'La configuration et la télémétrie des Decipede par le hub ne sont pas encore proposées.',
    comme: ['Comme une base NTRIP ordinaire', 'Comme un rover NTRIP ordinaire', 'configuration signée de son propre réseau'], creer: 'Créer ou renouveler le jeton de réseau' },
  en: { attente: 'Configuration and telemetry of Decipede units by the hub are not offered yet.',
    comme: ['Like any NTRIP base', 'Like any NTRIP rover', 'signed configuration of its own network'], creer: 'Create or renew the network token' }
};

(async () => {
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [], sessions = {}; // une seule connexion par compte : le hub en limite le nombre par minute
  async function ouvrir(nom, lang, largeur) {
    const ctx = await nav.newContext({ viewport: { width: largeur, height: 900 }, locale: 'fr-FR', serviceWorkers: 'block', storageState: sessions[nom] });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    await ctx.addInitScript((lg) => localStorage.setItem('rtkc.lang', lg), lang);
    const p = await ctx.newPage();
    p.on('pageerror', (e) => erreurs.push(e.message));
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) erreurs.push(m.text()); });
    if (sessions[nom]) return { ctx, p, vis: p.locator('[data-lang]:not([hidden])') };
    await p.goto(a.hub + '/vigie/connexion.html');
    const s = await p.evaluate(async ([username, password]) => (await fetch('/api/v1/auth/login', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username, password }) })).status, [nom, a.mdp]);
    assert.equal(s, 200, 'connexion ' + nom);
    sessions[nom] = { cookies: (await ctx.storageState()).cookies, origins: [] };
    return { ctx, p, vis: p.locator('[data-lang]:not([hidden])') };
  }
  const aller = async (s, page) => { await s.p.goto(a.hub + '/vigie/' + page); await s.vis.locator('main h1').waitFor(); };
  const auMenu = (s) => s.vis.locator('nav.subs a[href="decipede.html"], .subs a[href="decipede.html"]').count();
  const capture = async (s, nom) => { if (process.env.VIGIE_CAPTURES) await s.p.screenshot({ path: path.join(process.env.VIGIE_CAPTURES, ['attente', a.etat, nom].join('-') + '.png'), fullPage: true }); };

  try {
    for (const lang of ['fr', 'en']) for (const role of ['admin', 'operateur']) for (const largeur of [1280, 390]) {
      const s = await ouvrir(role, lang, largeur), quoi = [a.etat, lang, role, largeur].join(' ');
      await aller(s, 'bases.html');
      assert.equal(await auMenu(s), Number(propose), quoi + ' : menu Bases');
      await s.vis.locator('button.fonctions').click();
      const index = s.p.locator('dialog.index-fonctions[open]');
      await index.waitFor();
      assert.equal(await index.locator('a[href^="decipede"]').count(), Number(propose), quoi + ' : Index');
      await index.getByRole('searchbox').fill('decipede');
      assert.equal(await index.locator('section a[href^="decipede"]:visible').count(), Number(propose), quoi + ' : recherche');
      await s.p.keyboard.press('Escape');
      await aller(s, 'decipede.html');
      const main = s.vis.locator('main'), texte = await main.innerText(), t = TXT[lang];
      assert.equal(await auMenu(s), Number(propose), quoi + ' : menu sur la page');
      assert.equal(texte.includes(t.attente), !propose, quoi + ' : « pas encore proposées »');
      assert.equal(await main.getByRole('button', { name: t.creer }).count(), Number(propose && role === 'admin'), quoi + ' : bouton du jeton');
      assert.doesNotMatch(texte, /UM980/, quoi + ' : aucun récepteur annoncé');
      if (!propose) {
        for (const c of t.comme) assert(texte.includes(c), quoi + ' : ' + c);
        assert.equal(await main.locator('button,input,select').count(), 0, quoi + ' : rien à régler');
        assert.equal(await main.locator('a[href="bases.html"]').count(), 1);
      }
      assert.equal(await s.p.evaluate(() => document.documentElement.scrollWidth > innerWidth + 1), false, quoi + ' : pas de défilement de côté');
      await capture(s, [lang, role, largeur].join('-'));
      await s.ctx.close();
    }
    console.log('ok    ' + a.etat + ' : menu, Index, recherche et page, français et anglais, ordinateur et téléphone');

    if (a.etat === 'existant') {
      const DIT = { fr: [/^Retirer le jeton de réseau$/, /ne pourrez pas créer d’autre jeton/, /HUB_DECIPEDE=on/, 'Annuler', /S’il est retiré, le hub n’en créera pas d’autre/, 'Jeton de réseau retiré.'],
        en: [/^Remove the network token$/, /will not be able to create another token/, /HUB_DECIPEDE=on/, 'Cancel', /If it is removed, the hub will not create another one/] };
      for (const lang of ['en', 'fr']) {
        const s = await ouvrir('admin', lang, 1280), dit = DIT[lang];
        const retraits = [];
        s.p.on('request', (r) => { if (r.method() === 'DELETE') retraits.push(r.url()); });
        await aller(s, 'decipede.html');
        assert.match(await s.vis.locator('main').innerText(), dit[4], 'la page dit d’avance qu’un jeton retiré ne revient pas');
        await s.vis.locator('main').getByRole('button', { name: dit[0] }).click();
        const dlg = s.vis.locator('.voile .dlg');
        await dlg.waitFor();
        const avant = await dlg.innerText();
        assert.match(avant, dit[1]);
        assert.match(avant, dit[2]);
        await capture(s, 'retirer-' + lang);
        await dlg.getByRole('button', { name: dit[3] }).click();
        await dlg.waitFor({ state: 'detached' });
        assert.deepEqual(retraits, [], 'annuler : rien n’est retiré');
        if (lang === 'fr') {
          await s.vis.locator('main').getByRole('button', { name: dit[0] }).click();
          await dlg.getByRole('button', { name: dit[0] }).click();
          await s.vis.locator('main').getByText(dit[5]).waitFor();
          await s.vis.locator('main').getByText(TXT.fr.attente).waitFor();
          assert.equal(retraits.length, 1, 'un seul retrait');
          assert.equal(await auMenu(s), 0, 'la page quitte le menu aussitôt');
          await capture(s, 'retire');
        }
        await s.ctx.close();
      }
      console.log('ok    existant : la page prévient avant le retrait, annuler ne retire rien, puis elle quitte le menu');
    }
    assert.deepEqual(erreurs, [], 'aucune erreur de script ni violation de la politique');
  } finally { await nav.close(); }
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
