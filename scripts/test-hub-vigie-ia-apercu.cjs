// SPDX-License-Identifier: AGPL-3.0-or-later
// Ce qui part chez le fournisseur d'IA (docs/hub-c/assistant-ia.md) dans la page Vigie « Assistant IA », dans
// Chromium, contre le vrai hub C lancé par c/rtkc-hub/tools/essai_ia_apercu.py sur une base jetable (127.0.0.1
// seulement ; toute autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation
// permise, aucune erreur de script. En français puis en anglais :
//   - l'avertissement est affiché à côté de l'assistant : fournisseur, ce qui part, ce qui est retiré ;
//   - « Voir ce qui sera envoyé » montre l'aperçu (adresse, modèle, message avec le résumé et la question
//     protégés), sans aucune donnée personnelle de la base PRIV1 ; « Fermer l'aperçu » le retire ;
//   - l'aperçu n'envoie rien (le journal des demandes ne change pas ; le faux fournisseur est
//     contrôlé par l'essai Python) ;
//   - envoyer : le corps affiché part tel quel, au clavier aussi ; question changée, aperçu périmé ou réglage
//     changé : rien ne part, la page dit pourquoi et montre un nouvel aperçu ; sans aperçu affiché, la page en
//     demande un et donne son numéro ; rien ne déborde à 390 px.
// Chaque corps affiché puis envoyé est écrit dans --montres : l'essai Python le compare, octet pour octet, à ce
// que le faux fournisseur a reçu. --avance : fichier qui avance l'heure des aperçus (binaire d'essai).
// Usage : node scripts/test-hub-vigie-ia-apercu.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE
//         --montres FICHIER --avance FICHIER
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const fs = require('fs');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.montres || !a.avance || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-ia-apercu.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --montres FICHIER --avance FICHIER');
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
    rapports: 'code et nombre des rapports d’erreur', exterieur: 'rangés sous la clé « texte_exterieur » et coupés à 300 caractères',
    pasGaranti: 'Rien ne garantit', envoyer: 'Envoyer ce texte', recue: 'Réponse reçue', suite: 'Rien n’est parti. Voici le nouvel aperçu',
    autre: 'La question ou la base a changé depuis l’aperçu.', perime: 'Cet aperçu avait plus de 5 minutes.', inconnu: 'Cet aperçu n’est plus disponible',
    origine: 'Anthropic est déjà choisi : une clé posée sur le serveur (ANTHROPIC_API_KEY)', change: 'cet aperçu n’est plus le bon', sansEnvoi: 'Cet aperçu ne peut pas être envoyé', distances: 'la distance à ses bases voisines, à 10 km près, et ses écarts en mètres à sa position de référence',
  },
  en: {
    titre: 'Before sending: what goes to an outside provider', fournisseur: 'Provider: Anthropic (Messages API)',
    part: 'Sent: your question', retire: 'Removed before sending: IP addresses, e-mail addresses, owners',
    arrondi: 'rounded to 0.1°', bouton: 'Show what will be sent', apercu: 'What would be sent (nothing is sent)',
    retraits: 'removed before sending', fermer: 'Close the preview', message: 'Message sent (situation summary and question)',
    rapports: 'code and count of error reports', exterieur: 'placed under the “texte_exterieur” key and cut to 300 characters',
    pasGaranti: 'Nothing guarantees', envoyer: 'Send this text', recue: 'Answer received', suite: 'Nothing was sent. Here is the new preview',
    autre: 'The question or the base changed since the preview.', perime: 'This preview was more than 5 minutes old.', inconnu: 'This preview is no longer available',
    origine: 'Anthropic is already chosen: a key set on the server (ANTHROPIC_API_KEY)', change: 'this preview is no longer the right one', sansEnvoi: 'This preview cannot be sent', distances: 'the distance to its neighbouring bases, to the nearest 10 km, and its offsets in metres from its reference position',
  },
};

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [], montres = [];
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
      p.on('request', (r) => { if (/\/api\/v1\/ai\/ask/.test(r.url())) asks.push(JSON.parse(r.postData())); });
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
      ok((await main.locator('#ia-origine').innerText()).includes(t.origine) && (await main.locator('#ia-four').inputValue()) === 'anthropic', `${lg} : clé du serveur : la page dit d’où vient le fournisseur déjà choisi`);
      ok(tav.includes(t.fournisseur), `${lg} : avertissement, fournisseur nommé`);
      ok(tav.includes(t.part), `${lg} : avertissement, ce qui part`);
      ok(tav.includes(t.rapports), `${lg} : avertissement, des rapports d’erreur seuls le code et le nombre partent`);
      // le détail (replié) dit où sont rangés les textes venus de l'extérieur, sans promettre qu'une IA leur résiste
      const tdet = await av.evaluate((n) => n.textContent);
      ok(tdet.includes(t.exterieur) && tdet.includes(t.pasGaranti), `${lg} : avertissement, textes venus de l’extérieur rangés et coupés, sans garantie`);
      ok(tav.includes(t.retire) && tav.includes(t.arrondi), `${lg} : avertissement, ce qui est retiré et arrondi`);
      ok(tav.includes(t.distances), `${lg} : avertissement, distances et écarts dits`);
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
      ok(msg.includes('"texte_exterieur":{"message":"Source refusée depuis [adresse IP] ; prévenir [courriel]"}') && !msg.includes('"source":"caster","message"'),
        `${lg} : aperçu, le message de l’alerte est sous la clé « texte_exterieur »`);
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

      // ---- envoyer ce qui est montré
      const msgq = main.locator('#ag-assistant-msg'), corpsVu = () => main.locator('#ag-apercu-corps').evaluate((x) => x.textContent);
      const dit = (x) => msgq.filter({ hasText: x }).waitFor({ state: 'visible', timeout: 20000 });
      const question = async (q) => { await main.locator('#ag-question').fill(q); await main.locator('#ag-base').fill('PRIV1'); };
      const ouvrir = async () => { await bouton.click(); await main.locator('#ag-apercu-corps').waitFor({ state: 'attached' }); };
      // l'écran montre le nouvel aperçu, sa raison, et rien n'est parti ; ensuite il s'envoie
      const refaitPuisEnvoye = async (quoi, raison, ancien) => {
        await dit(raison);
        ok((await msgq.innerText()).includes(t.suite) && (await corpsVu()) !== ancien, `${lg} : ${quoi} : nouvel aperçu montré, raison dite`);
        const nb = montres.length;
        montres.push(await corpsVu());
        await main.locator('#ag-apercu-envoyer').click();
        await dit(t.recue);
        ok(montres.length === nb + 1 && (await main.locator('#ag-apercu-contenu').count()) === 0, `${lg} : ${quoi} : le nouvel aperçu part`);
      };
      await bouton.click();
      await ap.waitFor();
      await main.locator('#ag-question').fill('');
      ok((await main.locator('#ag-apercu-change').innerText()).includes(t.change), `${lg} : question modifiée sous l’aperçu : la page le dit`);
      await bouton.click();
      await ap.filter({ hasText: t.sansEnvoi }).waitFor();
      ok((await main.locator('#ag-apercu-envoyer').count()) === 0, `${lg} : sans question, l’aperçu se lit mais ne s’envoie pas`);
      await main.locator('#ag-apercu-fermer').click();

      await question('Que vaut PRIV1, vue en 47.123456, -1.654321 ? « é »');
      await ouvrir();
      ok(await p.evaluate(() => document.activeElement && document.activeElement.id === 'ag-apercu-titre'), `${lg} : l’aperçu ouvert reçoit le focus`);
      const c1 = await corpsVu(), m1 = await main.locator('#ag-apercu-message').evaluate((x) => x.textContent);
      ok(JSON.parse(c1).messages[0].content === m1 && m1.includes('[position]') && !m1.includes('47.123456'), `${lg} : message affiché = message du corps, position remplacée`);
      await p.setViewportSize({ width: 390, height: 844 });
      await p.waitForTimeout(150);
      const large = await p.evaluate(() => [document.documentElement.scrollWidth, document.documentElement.clientWidth]);
      ok(large[0] <= large[1], `${lg} : aperçu ouvert à 390 px, rien ne déborde (${large})`);
      await p.setViewportSize({ width: 1440, height: 900 });
      // au clavier seulement, du titre de l'aperçu jusqu'au bouton
      await main.locator('#ag-apercu-titre').focus();
      for (let i = 0; i < 12 && (await p.evaluate(() => document.activeElement.id)) !== 'ag-apercu-envoyer'; i++) await p.keyboard.press('Tab');
      montres.push(c1);
      await p.keyboard.press('Enter');
      await dit(t.recue);
      ok(asks.length === 1 && Object.keys(asks[0]).sort().join() === 'apercu,mountpoint,question' && asks[0].apercu.length === 32,
        `${lg} : envoi au clavier : question, base et numéro de l’aperçu, rien d’autre`);

      await question('Première question ?');
      await ouvrir();
      let c = await corpsVu();
      await main.locator('#ag-question').fill('Seconde question ?');
      await main.locator('#ag-demander').click();
      await refaitPuisEnvoye('question changée', t.autre, c);
      ok(asks.length === 2, `${lg} : question changée : rien n’était parti avant le nouvel aperçu`);

      await question('Question qui attend ?');
      await ouvrir();
      c = await corpsVu();
      fs.writeFileSync(a.avance, '301');
      await main.locator('#ag-apercu-envoyer').click();
      await dit(t.perime);
      await refaitPuisEnvoye('aperçu périmé', t.perime, c);
      fs.writeFileSync(a.avance, '0');

      await question('Question et réglage ?');
      await ouvrir();
      c = await corpsVu();
      const regle = await p.evaluate(async () => {
        const r = await (await fetch('/api/v1/ai/reglages', { credentials: 'same-origin' })).json();
        return (await fetch('/api/v1/ai/reglages', { method: 'PATCH', credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ limite_demandes: 90, revision: r.revision }) })).status;
      });
      ok(regle === 200, `${lg} : réglage changé pendant que l’aperçu est affiché`);
      await main.locator('#ag-demander').click();
      await refaitPuisEnvoye('réglage changé', t.inconnu, c);

      // sans aperçu affiché : la page en demande un et en donne le numéro
      await question('Question directe ?');
      const rep = p.waitForResponse((r) => /\/api\/v1\/ai\/apercu/.test(r.url()));
      await main.locator('#ag-demander').click();
      const direct = await (await rep).json();
      montres.push(direct.corps_texte);
      await dit(t.recue);
      ok(asks[asks.length - 1].apercu === direct.numero && asks.every((x) => x.apercu && x.apercu.length === 32), `${lg} : aucun envoi sans numéro d’aperçu (${asks.length} envois)`);
      await ctx.close();
    }
    fs.writeFileSync(a.montres, JSON.stringify(montres));
    ok(violations.length === 0, `aucune violation de la politique de sécurité ni erreur de script (${violations.join(' | ')})`);
  } finally {
    await nav.close();
  }
  console.log(`test-hub-vigie-ia-apercu : ${n} vérifications, 0 échec`);
})().catch((e) => {
  console.error('ÉCHEC ' + (e && e.message ? e.message : e));
  process.exit(1);
});
