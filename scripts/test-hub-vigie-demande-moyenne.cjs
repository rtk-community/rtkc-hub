// SPDX-License-Identifier: AGPL-3.0-or-later
// Demande de nouvelle moyenne par la Station (contrat docs/contrat-api/23-demande-moyenne.md, propre au
// hub C), côté opérateur, dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/essai_demande_moyenne.py sur une base jetable (127.0.0.1 seulement ; toute autre
// adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise, aucune erreur
// de script.
//   --phase refuser : page Alertes (famille de l'alerte, lien vers la fiche), fiche de la base (carte de
//     la demande en attente, motif et mot de la Station), « Refuser » avec un motif : relu par l'API.
//   --phase accepter : fiche de la base, « Accepter et lancer le levé » : levé relu par l'API.
// Usage : node scripts/test-hub-vigie-demande-moyenne.cjs --hub http://127.0.0.1:PORT --utilisateur NOM
//         --mdp MOT_DE_PASSE --base CODE --phase refuser|accepter
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.utilisateur || !a.base || !/^(refuser|accepter)$/.test(a.phase || '') ||
      new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-demande-moyenne.cjs --hub http://127.0.0.1:PORT --utilisateur NOM --mdp MDP --base CODE --phase refuser|accepter');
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

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const MOTIF = 'Travaux sur le toit : attendre la repose définitive.';
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  try {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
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
    ok((await api('POST', '/api/v1/auth/login', { username: a.utilisateur, password: a.mdp })).s === 200, 'connexion de l\'opérateur');
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const texte = () => p.evaluate(() => { const m = document.querySelector('[data-lang]:not([hidden]) .app'); return m ? m.innerText : ''; });
    const attendreTexte = (t) => p.waitForFunction((x) => {
      const m = document.querySelector('[data-lang]:not([hidden]) .app');
      return m && m.innerText.includes(x);
    }, t, { timeout: 15000 });
    const demandes = async () => ((await api('GET', '/api/v1/bases/' + a.base + '/survey-requests')).j || {}).requests || [];
    const avant = (await demandes())[0];
    ok(avant && avant.state === 'pending', 'une demande attend l\'opérateur (API)');

    if (a.phase === 'refuser') {
      await p.goto(HUB + '/vigie/alertes.html', { waitUntil: 'networkidle' });
      await attendreTexte('Nouvelle moyenne demandée par la Station');
      ok(true, 'Alertes : la demande apparaît avec le titre de sa famille');
      const lien = vis().locator('main').getByRole('link', { name: 'Répondre sur la fiche de la base', exact: true });
      ok(await lien.count() === 1, 'Alertes : un lien « Répondre sur la fiche de la base »');
      await lien.click();
      await p.waitForURL(new RegExp('/vigie/base\\.html#' + a.base + '$'), { timeout: 10000 });
      ok(true, 'le lien mène à la fiche de la base');
    } else {
      await p.goto(HUB + '/vigie/base.html#' + a.base, { waitUntil: 'networkidle' });
    }
    await attendreTexte('Nouvelle moyenne demandée par la Station');
    const t = await texte();
    ok(/en attente/.test(t) && ['Antenne déplacée', 'Antenne changée', 'Récepteur changé', 'Autre motif'].some((x) => t.includes(x)),
      'fiche : carte de la demande, état et motif de la Station');
    if (avant.comment) { ok(t.includes(avant.comment), 'fiche : mot de la Station affiché'); }
    const carte = vis().locator('section', { hasText: 'Nouvelle moyenne demandée par la Station' });
    if (a.phase === 'refuser') {
      await carte.getByRole('button', { name: 'Refuser', exact: true }).click();
      const v = vis().locator('.voile');
      await v.waitFor({ state: 'visible', timeout: 5000 });
      ok((await v.innerText()).includes('Refuser la nouvelle moyenne de ' + a.base), 'fenêtre de refus ouverte');
      await v.locator('#dm-motif').fill('x'.repeat(501));
      await v.getByRole('button', { name: 'Refuser', exact: true }).click();
      await p.waitForFunction(() => /dépasse 500 caractères/.test(document.querySelector('#dm-msg') ? document.querySelector('#dm-msg').innerText : ''), null, { timeout: 5000 });
      ok((await demandes())[0].state === 'pending', 'motif trop long : refusé dans la page, rien envoyé');
      await v.locator('#dm-motif').fill(MOTIF);
      await v.getByRole('button', { name: 'Refuser', exact: true }).click();
      await attendreTexte('Demande refusée.');
      const apres = (await demandes())[0];
      ok(apres.id === avant.id && apres.state === 'refused' && apres.refusal_reason === MOTIF && apres.decided_by === a.utilisateur && !apres.survey_id,
        'refus fait dans la page, relu par l\'API (motif, auteur, aucun levé)');
      await attendreTexte('Motif du refus : ' + MOTIF);
      ok(/refusée, /.test(await texte()), 'fiche : refus, date, auteur et motif affichés');
      ok(await carte.getByRole('button', { name: 'Refuser', exact: true }).count() === 0, 'fiche : plus de bouton une fois la demande traitée');
    } else {
      await carte.getByRole('button', { name: 'Accepter et lancer le levé', exact: true }).click();
      const v = vis().locator('.voile');
      await v.waitFor({ state: 'visible', timeout: 5000 });
      ok((await v.innerText()).includes('Lancer le levé de 24 h de ' + a.base), 'fenêtre d\'acceptation ouverte');
      await v.getByRole('button', { name: 'Accepter et lancer le levé', exact: true }).click();
      await attendreTexte('Levé de 24 h de ' + a.base + ' lancé.');
      const apres = (await demandes())[0];
      ok(apres.id === avant.id && apres.state === 'accepted' && apres.survey_id > 0 && apres.decided_by === a.utilisateur,
        'acceptation faite dans la page, relue par l\'API (levé lancé, auteur)');
      const leves = ((await api('GET', '/api/v1/bases/' + a.base + '/surveys')).j || {}).surveys || [];
      ok(leves.length && leves[0].id === apres.survey_id, 'le levé lancé est dans la liste ordinaire des levés');
      await attendreTexte('levé de 24 h n° ' + apres.survey_id);
      ok(true, 'fiche : levé lancé affiché');
    }
    ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.join(' | ') : ''));
    console.log(`demande de nouvelle moyenne, côté opérateur (${a.phase}) : ${n} vérifications, OK`);
  } finally {
    await nav.close();
  }
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
