// SPDX-License-Identifier: AGPL-3.0-or-later
// Une seule cause : la même panne, dite avec les mêmes mots sur « À faire », sur l'Accueil et sur la fiche de la base,
// dans Chromium, contre un vrai hub C sur 127.0.0.1. Lancé par c/rtkc-hub/tools/essai_interne_a_faire.py, qui prépare
// les bases et donne ce que le hub doit répondre. Aucune requête ne sort de 127.0.0.1.
//
// Usage : node scripts/test-hub-vigie-une-cause.cjs --hub http://127.0.0.1:PORT --compte NOM --mdp MOT_DE_PASSE
//           --bases '{"CAUSE1": "sortie_ntrip", …}' [--captures DOSSIER]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const path = require('path');
const o = {};
for (let i = 2; i + 1 < process.argv.length; i += 2) o[process.argv[i].replace(/^--/, '')] = process.argv[i + 1];
const HUB = o.hub, BASES = JSON.parse(o.bases);
assert.equal(new URL(HUB).hostname, '127.0.0.1');
let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
const net = (s) => s.replace(/\s+/g, ' ').trim();

(async () => {
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [];
  try {
    for (const lg of ['fr', 'en']) {
      const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, locale: lg === 'en' ? 'en-GB' : 'fr-FR', timezoneId: 'Europe/Paris', serviceWorkers: 'block' });
      await ctx.addInitScript((l) => { localStorage.setItem('rtkc.lang', l); localStorage.setItem('rtkc.theme', 'light'); localStorage.setItem('rtkc.animations', 'off'); }, lg);
      await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
      // L'essai n'a pas de caster : la vraie réponse du hub est relue en chemin, et chaque base dite muette ou non d'après
      // ce que la base de données sait. Les causes, elles, viennent du hub telles quelles.
      await ctx.route('**/api/v1/bases-live*', async (r) => {
        const rep = await r.fetch(), j = await rep.json();
        (j.items || []).forEach((x) => { x.live = !(x.mountpoint in BASES); x.silent_s = x.live ? null : 500; });
        j.caster_up = true; j.bases_total = (j.items || []).length; j.bases_silent = (j.items || []).filter((x) => !x.live).length; j.bases_live = j.bases_total - j.bases_silent;
        await r.fulfill({ response: rep, json: j });
      });
      const p = await ctx.newPage();
      p.setDefaultTimeout(20000);
      p.on('pageerror', (e) => erreurs.push(e.message));
      p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) erreurs.push(m.text()); });
      assert.equal((await ctx.request.post(HUB + '/api/v1/auth/login', { data: { username: o.compte, password: o.mdp } })).status(), 200);
      const vis = p.locator('[data-lang]:not([hidden]) main');
      const dites = {};

      await p.goto(HUB + '/vigie/a-faire.html');
      await vis.locator('.af-dossier').first().waitFor();
      for (const d of await vis.locator('.af-dossier').all()) {
        const titre = net(await d.locator('h3').innerText()), base = Object.keys(BASES).find((b) => titre.endsWith(b));
        if (base) dites[base] = net(await d.locator('.af-cause > div').first().innerText());
      }
      // Aucune cause chez la Station (base d'un autre caster, ou en quarantaine) : on n'envoie personne la voir.
      for (const b of Object.keys(BASES).filter((x) => BASES[x] === 'hors_table')) {
        const dossier = net(await vis.locator('.af-dossier').filter({ has: p.locator('h3', { hasText: b }) }).innerText());
        ok(!/sous tension|has power|télémétrie|facultatif|optional/.test(dossier) && /autre caster|another caster|Modération|Moderation/.test(dossier), lg + ' : ' + b + ' : le premier geste n\'est pas chez la Station');
      }
      ok(Object.keys(BASES).every((b) => dites[b]), lg + ' : « À faire » dit une cause, ou son doute, pour chaque base (' + JSON.stringify(dites) + ')');

      // Ajouter une cause secondaire à la réponse réelle, sans changer la première.
      await p.route('**/ia-interne/causes*', async r => {
        const rep = await r.fetch(), json = await rep.json();
        for (const x of json.items) if (x.mountpoint === 'CAUSE2') {
          x.causes.push({ cause: 'position', certitude: 'possible', preuves: [], manque: [] });
        }
        await r.fulfill({ response: rep, json });
      });
      await p.goto(HUB + '/vigie/accueil.html');
      const carte = vis.locator('section.p').filter({ has: p.locator('h2', { hasText: lg === 'fr' ? 'Bases muettes' : 'Silent bases' }) }).first();
      await carte.locator('tbody tr').first().waitFor();
      for (const b of Object.keys(BASES)) {
        const cell = carte.locator('tbody tr').filter({ hasText: b }).locator('td').nth(4), dit = net(await cell.locator('div').first().innerText());
        // « Cause (très probable) : X » d'un côté, « Très probable : X » de l'autre : le même X, la même certitude.
        const m = /^Cause(?: \((.*?)\))? ?: (.*)$/.exec(dites[b]), attendu = (m[1] ? m[1].charAt(0).toUpperCase() + m[1].slice(1) + (lg === 'fr' ? ' : ' : ': ') + m[2] : m[2].charAt(0).toUpperCase() + m[2].slice(1));
        ok(dit === attendu, lg + ' : Accueil, ' + b + ' : la même cause (« ' + dit + ' »)');
      }
      ok((await carte.innerText()).includes(lg === 'fr' ? 'Aussi (possible)' : 'Also (possible)'), lg + ' : certitude de la deuxième cause');
      await p.unroute('**/ia-interne/causes*');
      const lien = vis.locator('section.p a[href="a-faire.html"]');
      ok(await lien.count() === 1 && (await lien.boundingBox()).height >= 40, lg + ' : l\'Accueil mène à « À faire »');
      if (o.captures) await p.screenshot({ path: path.join(o.captures, 'accueil-causes-' + lg + '.png'), fullPage: true });
      if (lg === 'fr') { await lien.click(); await p.waitForURL('**/a-faire.html'); ok(true, 'et le lien s\'ouvre'); }

      for (const b of Object.keys(BASES).filter((x) => BASES[x] !== 'hors_table')) { // la fiche ne montre pas leur trajet
        await p.goto(HUB + '/vigie/a-faire.html'); // d'une base à l'autre, la fiche se recharge elle-même
        await p.goto(HUB + '/vigie/base.html#' + b);
        const zone = vis.locator('[data-trajet] [data-causes] > div').first();
        await zone.waitFor();
        const message = await p.evaluate(l => VigieContinuite.diagnostic({ samples: [] }, null, l).constat, lg);
        ok(message.includes(lg === 'fr' ? 'réessayez dans une minute' : 'try again in a minute'), lg + ' : lecture impossible sans panne supposée');
        ok(net(await zone.locator('div').first().innerText()) === dites[b], lg + ' : fiche de ' + b + ' : la même cause');
        if (o.captures && lg === 'fr') await vis.locator('[data-trajet]').screenshot({ path: path.join(o.captures, 'fiche-' + BASES[b] + '.png') });
      }
      if (lg === 'fr') {
        await p.setViewportSize({ width: 390, height: 844 });
        ok(await p.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), 'téléphone : la fiche ne déborde pas');
        await p.goto(HUB + '/vigie/accueil.html');
        await vis.locator('.vers-a-faire').first().waitFor();
        ok(await p.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), 'téléphone : l\'Accueil ne déborde pas');
      }
      await ctx.close();
    }
    assert.deepEqual(erreurs, []);
  } finally { await nav.close(); }
  console.log('test-hub-vigie-une-cause : ' + n + ' contrôles, tout est bon');
})().catch((e) => { console.error('ÉCHEC ' + e.message); process.exit(1); });
