// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-statistiques-trafic.cjs vigie build/gen/vigie
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const essai = require('./vigie-ergonomie.cjs');
const jour = '2026-03-15T12:34:30Z', fin = Date.parse('2026-03-15T12:00:00Z');
const heure = h => new Date(fin - h * 3600000).toISOString();
const reseau = '/api/v1/stats/network';
const debit = (h, tx, rx) => ({ hour: heure(h), tx_bytes: tx, rx_bytes: rx });
const debut = (h, clients, ips) => ({ hour: heure(h), clients, distinct_ips: ips });

essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  await page.routeWebSocket('**/*', () => {});
  await page.clock.setFixedTime(new Date(jour));
  await page.addInitScript(() => {
    localStorage.setItem('rtkc.animations', 'off');
    localStorage.setItem('rtkc.theme', 'light');
  });
  const panneau = bloc.locator('#st-trafic');
  const volet = panneau.locator('details');
  const lignes = volet.locator('tbody tr');
  const chiffres = bloc.locator('section.c12').first();
  const montrer = async () => {
    if (!await volet.evaluate(e => e.open)) await volet.locator('summary').press('Enter');
    await lignes.first().waitFor();
  };
  const choisir = async texte => {
    await bloc.locator('.ph + div > a').filter({ hasText: texte }).click();
    await bloc.locator('.ph + div > a[aria-current]').filter({ hasText: texte }).waitFor();
  };
  const cases = i => lignes.nth(i).locator('td').allTextContents();
  const capture = async nom => {
    if (process.argv[4]) await panneau.screenshot({path: path.join(process.argv[4], nom + '.png'), animations:'disabled'});
  };
  api['/api/v1/stats/retention'] = { days: 30 };
  api['/api/v1/rovers/stats'] = { sessions: 0 };
  api[reseau] = {
    traffic: [debit(24, 1500, 330), debit(6, 250, 22), debit(5, 800, 10), debit(4, 100, 20),
      debit(3, 0, 0), debit(2, 20, 33), debit(0, 30, 0)],
    sessions: [debut(24, 3, 2), debut(3, 0, 0), debut(1, 7, 5)]
  };
  await ouvrir('statistiques.html');
  await choisir('24 heures');
  assert.equal(await lignes.count(), 0, 'données détaillées sur demande');
  const nb = lectures.length;
  await montrer();
  for (const width of [1440,390]) {
    await page.setViewportSize({ width, height: 900 });
    await page.evaluate(() => document.fonts.ready);
    await capture('trafic-' + width);
    assert(await panneau.evaluate(el => el.scrollWidth <= el.clientWidth + 1), 'panneau dans la largeur');
  }
  assert.equal(await lignes.count(), 25, 'les 24 heures glissantes peuvent couvrir 25 heures civiles');
  assert(await panneau.locator('.tbl').evaluate(el => el.scrollWidth <= el.clientWidth + 1), 'cinq colonnes visibles à 390 px');
  assert.match((await cases(24))[0], /2026-03-14 12:00/);
  assert.deepEqual((await cases(24)).slice(1), ['1,5 ko', '330 o', '3', '2']);
  assert.deepEqual((await cases(0)).slice(1), ['30 o','0 o','—','—']);
  assert.deepEqual((await cases(1)).slice(1), ['—','—','7','5']);
  assert.deepEqual((await cases(3)).slice(1), ['0 o','0 o','0','0']);
  assert.deepEqual((await cases(7)).slice(1), ['—','—','—','—']);
  assert.match(await panneau.innerText(), /UTC/);
  assert.match(await chiffres.innerText(), /2,7\s*ko/);
  assert.equal(await panneau.locator('svg[role=img] rect').count(), 11, 'volumes positifs y compris la première heure');
  assert.equal(lectures.length, nb, 'ouvrir le volet ne demande pas le réseau');
  console.log('ok    heure partielle, fuseau UTC, sessions indépendantes, trous et zéros, clavier, écrans 390 et 1440');

  api[reseau] = { traffic: [debit(0,0,0)], sessions: [] };
  await page.evaluate(() => Vigie.rafraichir());
  await montrer();
  assert.equal(await lignes.count(), 24, 'aucune heure fictive ajoutée');
  assert.equal((await cases(0))[1], '0 o');
  assert.match(await chiffres.innerText(), /0\s*o/);
  api[reseau] = { traffic: [], sessions: [debut(1, 2, 1)] };
  await page.evaluate(() => Vigie.rafraichir());
  await montrer();
  assert.deepEqual((await cases(1)).slice(1), ['—','—','2','1']);
  assert.doesNotMatch(await chiffres.innerText(), /0\s*o/);
  api[reseau] = { traffic: [debit(0,null,0), debit(1,'',4)], sessions: [debut(0, null, null)] };
  await page.evaluate(() => Vigie.rafraichir());
  await montrer();
  assert.deepEqual((await cases(0)).slice(1), ['—','0 o','—','—']);
  assert.deepEqual((await cases(1)).slice(1), ['—','4 o','—','—']);
  assert.doesNotMatch(await chiffres.innerText(), /0\s*o/);
  api[reseau] = { traffic: [], sessions: [] };
  await page.evaluate(() => Vigie.rafraichir());
  assert.equal(await lignes.count(), 0);
  assert.doesNotMatch(await chiffres.innerText(), /0\s*o/);
  console.log('ok    relevés nuls, tableaux vides, série de sessions seule, champs manquants et total inconnu');

  api[reseau] = { traffic: [debit(720,37,42), debit(0,800,400)], sessions: [] };
  await choisir('30 jours');
  await montrer();
  const avant = lectures.length;
  assert.equal(await lignes.count(), 100);
  await bloc.locator('#st-garde').fill('45');
  for(let i=1;i<=7;i++){
    await panneau.locator('[data-st-trafic="'+ i +'"]').click();
    await panneau.getByText('Lignes ' + (i*100+1) + ' à', { exact:false }).waitFor();
  }
  assert.equal(await lignes.count(),21);
  assert.deepEqual((await cases(20)).slice(1),['37 o','42 o','—','—']);
  assert.equal(await bloc.locator('#st-garde').inputValue(), '45');
  assert.equal(lectures.length, avant, 'aucune lecture en changeant de page');
  await page.evaluate(() => localStorage.setItem('rtkc.lang','en'));
  await ouvrir('statistiques.html');
  await montrer();
  assert.match(await panneau.innerText(), /UTC/);
  assert.match(await panneau.innerText(), /Rows 1 to 100 of 721/);
  console.log('ok    première heure sur 30 jours, pagination, saisie conservée et anglais');
}).catch(e => { console.error(e); process.exitCode = 1; });
