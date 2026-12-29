// SPDX-License-Identifier: AGPL-3.0-or-later
// Score de qualité d'une base muette (docs/hub-c/score-base-muette.md) dans les pages Vigie, dans Chromium,
// contre le vrai hub C lancé par c/rtkc-hub/tools/essai_score_base.py sur une base jetable (127.0.0.1
// seulement ; toute autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation
// permise, aucune erreur de script. En français puis en anglais.
//
// --phase muette : MUET1 (83) et MUET2 (100) se sont tues ; aucune page ne leur montre un score actuel :
//   « sans objet », « muette depuis … », date de la dernière donnée, « dernier score connu N, au JJ/MM HH:MM »
//   (Signal des bases, fiche de la base, Modération, Carte), moyenne du réseau sans elles (Accueil).
//   Les bases qui diffusent (VIVE 91, JUSTE 100 : silence de 4 minutes) gardent leur nombre.
// --phase revenue : MUET1 est revenue ; son score (88) redevient un nombre partout.
// Usage : node scripts/test-hub-vigie-score-muette.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE
//   --phase muette|revenue [--vu1 JJ/MM HH:MM --qc1 JJ/MM HH:MM --vu2 JJ/MM HH:MM --qc2 JJ/MM HH:MM --moyenne N]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !/^(muette|revenue)$/.test(a.phase || '') || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-score-muette.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --phase muette|revenue');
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

// Textes attendus, par langue.
const T = {
  fr: {
    sansObjet: 'sans objet', depuis: (d) => 'muette depuis ' + d, donnee: (q) => 'dernière donnée le ' + q,
    dernier: (s, q) => 'dernier score connu ' + s + ', au ' + q, carteMuette: 'muette, score sans objet', carteScore: (s) => 'score ' + s,
    qualite: 'Qualité du flux', moyenne: 'score moyen, 5 dernières minutes',
  },
  en: {
    sansObjet: 'not applicable', depuis: (d) => 'silent for ' + d, donnee: (q) => 'last data on ' + q,
    dernier: (s, q) => 'last known score ' + s + ', on ' + q, carteMuette: 'silent, score not applicable', carteScore: (s) => 'score ' + s,
    qualite: 'Stream quality', moyenne: 'average score, last 5 minutes',
  },
};

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const muette = a.phase === 'muette';
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function session(lg) {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: lg === 'en' ? 'en-GB' : 'fr-FR', timezoneId: 'UTC' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    await ctx.addInitScript((l) => { try { localStorage.setItem('rtkc.lang', l); } catch (e) { /* stockage refusé */ } }, lg);
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const r = await p.evaluate(async (mdp) => (await fetch('/api/v1/auth/login', { method: 'POST', credentials: 'same-origin',
      headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: 'admin', password: mdp }) })).status, a.mdp);
    ok(r === 200, `${lg} : connexion de admin`);
    const main = () => p.locator('[data-lang]:not([hidden]) main');
    const attendre = (x) => p.waitForFunction((t) => { const m = document.querySelector('[data-lang]:not([hidden]) main'); return m && m.innerText.includes(t); }, x, { timeout: 20000 });
    return { ctx, p, main, attendre };
  }

  try {
    for (const lg of ['fr', 'en']) {
      const t = T[lg];
      const { ctx, p, main, attendre } = await session(lg);

      // ---- Signal des bases : la colonne « Score ».
      await p.goto(HUB + '/vigie/signal.html', { waitUntil: 'networkidle' });
      await attendre('MUET2');
      // Toutes les bases (la page s'ouvre sur « À regarder »).
      await main().locator(':scope > div:nth-child(2) > a', { hasText: lg === 'en' ? /^All/ : /^Toutes/ }).first().click();
      await attendre('VIVE');
      const ligne = async (mp) => (await main().locator('tr', { has: p.locator('td.m', { hasText: new RegExp('^' + mp + '$') }) }).first().innerText());
      // Cellule sous l'en-tête « Score », trouvée par son titre : la colonne « Corrections » s'ajoute à droite
      // dès que l'état du trajet est lu. En-tête et cellule lus d'un coup : la page se redessine entre-temps.
      const cellule = async (mp) => p.evaluate((nom) => {
        const l = [...document.querySelectorAll('[data-lang]:not([hidden]) main .signal-liste tr')];
        const tetes = [...l[0].querySelectorAll('th')].map((x) => x.textContent.trim());
        const lignes = l.filter((tr) => tr.cells[0].matches('td.m') && tr.cells[0].textContent.trim() === nom);
        if (tetes.filter((x) => x === 'Score').length !== 1) throw new Error('colonne « Score » attendue une fois : ' + tetes.join(' | '));
        if (lignes.length !== 1 || lignes[0].cells.length !== tetes.length) throw new Error('ligne ' + nom + ' : une seule attendue, autant de cellules que de titres');
        return lignes[0].cells[tetes.indexOf('Score')].innerText.trim();
      }, mp);
      ok((await cellule('VIVE')) === '91', `${lg} · Signal : VIVE garde son score (91)`);
      ok((await cellule('JUSTE')) === '100', `${lg} · Signal : JUSTE (4 minutes de silence, sous le seuil) garde son score (100)`);
      if (muette) {
        for (const [mp, s, vu, qc] of [['MUET1', '83', a.vu1, a.qc1], ['MUET2', '100', a.vu2, a.qc2]]) {
          const c = await cellule(mp);
          ok(c.startsWith(t.sansObjet), `${lg} · Signal : ${mp} « ${t.sansObjet} » (${c.replace(/\n/g, ' / ')})`);
          ok(!/^\d/.test(c), `${lg} · Signal : ${mp} sans nombre en guise de score`);
          ok(c.includes(t.donnee(vu)), `${lg} · Signal : ${mp} date de la dernière donnée (${vu})`);
          ok(c.includes(t.dernier(s, qc)), `${lg} · Signal : ${mp} « ${t.dernier(s, qc)} »`);
        }
        ok((await cellule('MUET1')).includes(t.depuis('3 h 12 min')), `${lg} · Signal : MUET1 « ${t.depuis('3 h 12 min')} »`);
        ok((await cellule('MUET2')).includes(t.depuis('7 h')), `${lg} · Signal : MUET2 « ${t.depuis('7 h')} »`);
        const c3 = await cellule('APRES');
        ok(c3.startsWith(t.sansObjet) && c3.includes(t.depuis('6 min')), `${lg} · Signal : APRES (6 minutes) « ${t.sansObjet} », ${t.depuis('6 min')}`);
      } else {
        ok((await cellule('MUET1')) === '88', `${lg} · Signal : MUET1 revenue, score 88`);
        ok(!(await ligne('MUET1')).includes(t.sansObjet), `${lg} · Signal : MUET1 revenue, plus de « ${t.sansObjet} »`);
      }

      // ---- Fiche de la base : « Qualité du flux ».
      await p.goto(HUB + '/vigie/base.html#MUET1', { waitUntil: 'networkidle' });
      await attendre(t.qualite);
      const kpi = main().locator('span', { hasText: new RegExp('^' + t.qualite + '$') }).first().locator('xpath=..');
      const k = (await kpi.innerText()).replace(/\s+/g, ' ');
      if (muette) {
        ok(await kpi.locator('[data-score="sans-objet"]').count() === 1, `${lg} · fiche MUET1 : qualité « ${t.sansObjet} » (${k})`);
        ok(!/\/ 100/.test(k), `${lg} · fiche MUET1 : pas de « / 100 »`);
        ok(k.includes(t.depuis('3 h 12 min')) && k.includes(t.donnee(a.vu1)), `${lg} · fiche MUET1 : silence et dernière donnée`);
        ok(k.includes(t.dernier('83', a.qc1)), `${lg} · fiche MUET1 : « ${t.dernier('83', a.qc1)} »`);
      } else {
        ok(await kpi.locator('[data-score="sans-objet"]').count() === 0 && k.includes('/ 100'), `${lg} · fiche MUET1 revenue : qualité en nombre (${k})`);
      }
      await p.goto(HUB + '/vigie/base.html#VIVE', { waitUntil: 'networkidle' });
      await attendre(t.qualite);
      ok(await main().locator('[data-score="sans-objet"]').count() === 0, `${lg} · fiche VIVE : pas de « ${t.sansObjet} »`);

      // ---- Modération : détail des bases à traiter (MUET1 a une alerte ouverte).
      await p.goto(HUB + '/vigie/bases-moderation.html', { waitUntil: 'networkidle' });
      await attendre('MUET1');
      const ligneModeration = main().locator('.at > li', { has: p.locator('a', { hasText: /^MUET1$/ }) });
      ok(await ligneModeration.count() === 1, 'Modération : MUET1 a une seule ligne');
      await ligneModeration.locator('[data-op=detail]').click();
      const det = ligneModeration.locator('.dt');
      await det.waitFor();
      const dt = (await det.innerText()).replace(/\s+/g, ' ');
      if (muette) {
        ok(await det.locator('[data-score="sans-objet"]').count() === 1 && !/\t83\t/.test(await det.innerText()), `${lg} · Modération : MUET1 « ${t.sansObjet} » (${dt})`);
        ok(dt.includes(t.dernier('83', a.qc1)), `${lg} · Modération : MUET1 dernier score connu daté`);
      } else {
        ok(await det.locator('[data-score="sans-objet"]').count() === 0 && /\b88\b/.test(dt), `${lg} · Modération : MUET1 revenue, 88 (${dt})`);
      }

      // ---- Carte des rovers : infobulle des bases.
      await p.goto(HUB + '/vigie/rovers-carte.html', { waitUntil: 'networkidle' });
      await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) circle[data-etiq] title').length >= 3, null, { timeout: 20000 });
      const titre = async (mp) => p.locator(`[data-lang]:not([hidden]) circle[data-etiq="${mp}"] title`).first().textContent();
      ok((await titre('VIVE')).includes(t.carteScore(91)), `${lg} · Carte : VIVE « ${t.carteScore(91)} »`);
      if (muette) {
        const m1 = await titre('MUET1');
        ok(m1.includes(t.carteMuette) && !/score \d/.test(m1), `${lg} · Carte : MUET1 « ${t.carteMuette} » (${m1})`);
      } else {
        ok((await titre('MUET1')).includes(t.carteScore(88)), `${lg} · Carte : MUET1 revenue « ${t.carteScore(88)} »`);
      }

      // ---- Accueil : moyenne du réseau sans les bases muettes.
      await p.goto(HUB + '/vigie/accueil.html', { waitUntil: 'networkidle' });
      await attendre(t.moyenne);
      const txt = (await main().innerText()).replace(/\s+/g, ' ');
      ok(txt.includes(t.moyenne + ' : ' + a.moyenne) || txt.includes(t.moyenne + ': ' + a.moyenne), `${lg} · Accueil : ${t.moyenne} ${a.moyenne}`);
      await ctx.close();
    }
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-score-muette (${a.phase}) : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
