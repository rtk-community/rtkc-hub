// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-statistiques-pics.cjs vigie build/gen/vigie
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const essai = require('./vigie-ergonomie.cjs');
const heure = Date.parse('2026-03-15T12:34:30Z');
const jour = i => new Date(heure - (29-i)*86400000).toISOString().slice(0,10);
const valeurs = [12,16,20,19,21,14,0,8,7,17,14,23,20,18,26,17,null,null,42,null,null,24,28,14,20,23,18,16,22,11];
const pics = valeurs.flatMap((n,i) => n === null ? [] :
  [{ day: jour(i), rovers_max: n, at: jour(i) + 'T09:18:00Z' }]);

essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  await page.routeWebSocket('**/*', () => {});
  await page.clock.setFixedTime(new Date(heure));
  await page.addInitScript(() => {
    localStorage.setItem('rtkc.animations', 'off');
    localStorage.setItem('rtkc.theme', 'light');
  });
  api['/api/v1/stats/retention'] = { days: 30 };
  api['/api/v1/stats/network/peaks'] = { peaks: pics };
  api['/api/v1/stats/network/concurrent'] = { hours: 24, step_min: 1, clients_by_minute: [
    { at: '2026-03-14T12:36:00Z', clients: 46 },
    { at: '2026-03-15T08:25:00Z', clients: 0 },
    { at: '2026-03-15T08:55:00Z', clients: null },
    { at: '2026-03-15T10:52:00Z', clients: 12 },
    { at: '2026-03-15T11:25:00Z', clients: 18 },
    { at: '2026-03-15T11:28:00Z', clients: 18 }
  ] };
  api['/api/v1/rovers/stats'] = { sessions: 0 };
  const panneau = bloc.locator('section.c7');
  const tracer = panneau.locator('svg.draw path[stroke-width="2.2"]');
  const table = panneau.locator('tbody tr');
  const voir = panneau.locator('details summary');
  const capture = async nom => {
    if (process.argv[4]) await panneau.screenshot({path: path.join(process.argv[4], nom + '.png'), animations:'disabled'});
  };
  await ouvrir('statistiques.html');
  for (const width of [1440,390]) {
    await page.setViewportSize({ width, height: 900 });
    await page.evaluate(() => document.fonts.ready);
    await capture('pics-' + width);
    assert(await panneau.evaluate(el => el.scrollWidth <= el.clientWidth + 1));
  }
  assert.equal((await tracer.getAttribute('d')).match(/M/g).length, 3, 'trois segments séparés');
  assert.equal(await panneau.locator('[data-pic-isole]').count(), 1, 'mesure isolée visible');
  assert.match(await panneau.innerText(), /42\b/);
  assert.match(await panneau.innerText(), /09:18 UTC/);
  assert.match(await panneau.innerText(), /26\s*\/\s*30/);
  assert.equal(await table.count(), 0, 'détail seulement sur demande');
  const n = lectures.length;
  await voir.focus();
  await voir.press('Enter');
  await table.first().waitFor();
  assert.equal(await table.count(), 30);
  assert.equal(await table.filter({ hasText: /Sans relevé/ }).count(), 4);
  assert.match(await table.filter({ hasText: jour(6) }).innerText(), /\b0\b/);
  assert.match(await table.filter({ hasText: jour(18) }).innerText(), /42.*09:18/);
  assert.equal(lectures.length, n, 'aucune lecture en ouvrant les valeurs');
  assert(await panneau.evaluate(el => el.scrollWidth <= el.clientWidth + 1));
  await capture('pics-valeurs-390');
  console.log('ok    30 jours, absence, zéro, maximum isolé, détail au clavier sans requête');

  await bloc.locator('.ph + div > a').filter({ hasText: '24 heures' }).click();
  await bloc.locator('.ph + div > a[aria-current]').filter({hasText: '24 heures'}).waitFor();
  assert.match(await panneau.innerText(), /46\b/);
  assert.match(await panneau.innerText(), /12:36 UTC/);
  if (await panneau.locator('details[open]').count()) await voir.click();
  await capture('pics-horaires-390');
  await voir.click();
  await table.first().waitFor();
  assert.equal(await table.count(), 24, '24 tranches glissantes');
  assert.equal(await table.filter({ hasText: /Sans relevé/ }).count(), 21);
  assert.equal(await table.filter({ hasText: /18.*11:25/ }).count(), 1, 'première minute au maximum');
  assert.equal(await table.filter({ hasText: '08:25' }).locator('td').nth(1).textContent(), '0');
  assert(await panneau.locator('.tbl').evaluate(el => el.scrollWidth <= el.clientWidth + 1), 'valeurs horaires lisibles sans défilement horizontal');
  assert.equal(lectures.filter(x => x.includes('/stats/network/concurrent?')).length, 1);
  console.log('ok    24 heures, première minute de la fenêtre, groupes incomplets et ex æquo');

  api['/api/v1/stats/network/peaks'] = { peaks: [{ day: jour(1), rovers_max: null },
    { day: jour(2), rovers_max: -1 }, { day: jour(3), rovers_max: '' }] };
  await ouvrir('statistiques.html');
  assert.equal(await panneau.locator('svg.draw').count(), 0, 'aucun zéro de substitution');
  api['/api/v1/stats/network/peaks'] = { peaks: [{ day: jour(2), rovers_max: 0 }] };
  await page.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
  await ouvrir('statistiques.html');
  assert.equal(await panneau.locator('[data-pic-isole]').count(), 1);
  assert.match(await panneau.innerText(), /1\s*\/\s*30/);
  assert(!/00:00/.test(await panneau.innerText()), 'pas de minuit inventé');
  console.log('ok    valeurs invalides écartées et zéro unique visible en anglais');
}).catch(e => { console.error(e); process.exitCode = 1; });
