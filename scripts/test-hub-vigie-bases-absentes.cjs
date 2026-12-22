// SPDX-License-Identifier: AGPL-3.0-or-later
// Entrées absentes de la table des sources (propres au hub C) dans l'interface Vigie, dans Chromium,
// contre le vrai hub C lancé par c/rtkc-hub/tools/essai_bases_absentes.py sur une base jetable
// (127.0.0.1 seulement ; toute autre adresse est refusée). Politique de sécurité en mode bloquant :
// aucune violation permise, aucune erreur de script.
// État attendu en entrée (préparé par l'essai) : 4 bases du réseau (LOC1, LOC2, LOC3, R002) et
// 49 entrées absentes (R001, R003 à R050), toutes actives.
//   Accueil : « N bases sur 4 », ligne à part « 49 entrées absentes de la table des sources », lien
//   vers la liste ; aucune absente dans la liste des bases muettes.
//   Bases : aucune absente dans la liste ; carte « Absentes de la table des sources » (49 entrées,
//   25 par page, dernière présence) ; « Archiver » R001 (relu par l'API), puis « Rétablir ».
//   Anglais : mêmes vérifications, textes anglais.
// Usage : node scripts/test-hub-vigie-bases-absentes.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
    console.error('usage : node scripts/test-hub-vigie-bases-absentes.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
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
  assert.ok(cond, quoi);
  console.log('ok    ' + quoi);
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function session(lg) {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: lg === 'en' ? 'en-GB' : 'fr-FR' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    if (lg === 'en') await ctx.addInitScript(() => localStorage.setItem('rtkc.lang', 'en'));
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const api = (methode, chemin, corps) => p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json', accept: 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
    eq((await api('POST', '/api/v1/auth/login', { username: 'admin', password: a.mdp })).s, 200, `connexion de l'administrateur (${lg})`);
    const texteMain = () => p.evaluate(() => { const m = document.querySelector('[data-lang]:not([hidden]) main'); return m ? m.innerText : ''; });
    const attendre = (t) => p.waitForFunction((x) => { const m = document.querySelector('[data-lang]:not([hidden]) main'); return m && m.innerText.includes(x); }, t, { timeout: 20000 });
    return { ctx, p, api, texteMain, attendre };
  }
  const T = {
    fr: { ligne: '49 entrées absentes de la table des sources, hors des comptes.', voir: 'Les voir', titre: 'Absentes de la table des sources',
      droite: '49 entrées', archiver: 'Archiver', retablir: 'Rétablir', archivee: 'archivée', absente: 'absente', sur: 'bases sur 4' },
    en: { ligne: '49 entries missing from the source table, left out of the counts.', voir: 'See them', titre: 'Missing from the source table',
      droite: '49 entries', archiver: 'Archive', retablir: 'Restore', archivee: 'archived', absente: 'missing', sur: 'bases out of 4' },
  };
  try {
    for (const lg of ['fr', 'en']) {
      const t = T[lg];
      const { ctx, p, api, texteMain, attendre } = await session(lg);
      const live = (await api('GET', '/api/v1/bases-live')).j;
      eq([live.bases_total, live.absentes], [4, 49], `API (${lg}) : 4 bases, 49 absentes`);

      // Accueil.
      await p.goto(HUB + '/vigie/accueil.html', { waitUntil: 'networkidle' });
      await attendre(t.ligne);
      const acc = await texteMain();
      ok(acc.includes(t.sur), `accueil (${lg}) : « … ${t.sur} » (absentes hors du compte)`);
      ok(acc.includes(t.ligne), `accueil (${lg}) : « ${t.ligne} »`);
      ok(!/\bR0(0[13-9]|[1-4]\d|50)\b/.test(acc), `accueil (${lg}) : aucune entrée absente montrée`);
      const lien = p.locator('[data-lang]:not([hidden]) main a[href="bases.html#absentes"]');
      eq(await lien.innerText(), t.voir, `accueil (${lg}) : lien vers la liste des absentes`);

      // Bases.
      await p.goto(HUB + '/vigie/bases.html', { waitUntil: 'networkidle' });
      await attendre(t.titre);
      const carte = p.locator('[data-lang]:not([hidden]) main #absentes section');
      const tc = await carte.innerText();
      ok(tc.includes(t.droite), `bases (${lg}) : carte « ${t.titre} », ${t.droite}`);
      const lignes = carte.locator('tbody tr');
      eq(await lignes.count(), 25, `bases (${lg}) : 25 entrées par page`);
      const c0 = await lignes.nth(0).evaluate((tr) => [...tr.children].map((c) => c.innerText.trim()));
      eq([c0[0], c0[2], c0[5], c0[6]], ['R001', 'BEL', t.absente, t.archiver], `bases (${lg}) : R001, pays, état « ${t.absente} », bouton « ${t.archiver} »`);
      ok(c0[3] !== '—' && c0[4] !== '—', `bases (${lg}) : dernière présence et date d'absence affichées (${c0[3]} ; ${c0[4]})`);
      const autres = await p.evaluate(() => [...document.querySelectorAll('[data-lang]:not([hidden]) main section')]
        .filter((s) => !s.closest('#absentes')).map((s) => s.innerText).join('\n'));
      ok(!/\bR001\b/.test(autres) && /\bLOC1\b/.test(autres), `bases (${lg}) : absentes hors de la liste du réseau, LOC1 dedans`);

      // Archiver puis rétablir R001 d'un clic.
      await lignes.nth(0).locator('button').click();
      await p.waitForFunction((x) => {
        const tr = document.querySelector('[data-lang]:not([hidden]) main #absentes tbody tr');
        return tr && tr.innerText.includes(x);
      }, t.archivee, { timeout: 20000 });
      let r = (await api('GET', '/api/v1/bases/R001')).j;
      eq(r && r.state, 'archived', `bases (${lg}) : « ${t.archiver} » archive R001 (API)`);
      eq(await lignes.nth(0).locator('button').innerText(), t.retablir, `bases (${lg}) : R001 archivée, bouton « ${t.retablir} »`);
      await lignes.nth(0).locator('button').click();
      await p.waitForFunction((x) => {
        const tr = document.querySelector('[data-lang]:not([hidden]) main #absentes tbody tr');
        return tr && tr.innerText.includes(x);
      }, t.absente, { timeout: 20000 });
      r = (await api('GET', '/api/v1/bases/R001')).j;
      eq(r && r.state, 'active', `bases (${lg}) : « ${t.retablir} » remet R001 en service (API)`);
      await ctx.close();
    }
    eq(violations, [], 'aucune violation de la politique de sécurité, aucune erreur de script');
    console.log(`test-hub-vigie-bases-absentes : ${n} contrôles, 0 échec`);
  } catch (e) {
    console.error('ÉCHEC ' + (e && e.message ? e.message : e));
    if (violations.length) console.error(violations.join('\n'));
    process.exitCode = 1;
  } finally {
    await nav.close();
  }
})();
