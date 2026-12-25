// SPDX-License-Identifier: AGPL-3.0-or-later
// Scénarios locaux, lecture seule. Le faux Hub refuse toute écriture et toute sortie.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({page, bloc, api, ouvrir, lectures}) => {
  await page.routeWebSocket('**/*', () => {});
  const res = '/api/v1/host/resources', moteurs = '/api/v1/engines';
  const observation = {
    at: new Date().toISOString(), fresh: true,
    capacity: {memory_bytes: 8e9, online_cpu_ids: [0, 1, 2, 3]},
    services: [
      {service:'backoffice', cpu_limit:2, cpu_pct:75, mem_bytes:2e9, state:'running'},
      {service:'qc', cpu_limit:null, cpu_pct:6, mem_bytes:1e9, state:'running'},
      {service:'db', cpu_pct:0, mem_bytes:0, state:'running'}
    ]
  };
  api[res] = {observation, application_available:false, policy:{revision:1, desired:{cpus:1, memory_mib:1024}}};
  const lignes = bloc.locator('main tbody tr');
  let choix = {lg:'fr', theme:'light'};
  await page.addInitScript(() => localStorage.setItem('rtkc.animations','off'));
  await ouvrir('ressources.html');
  for (const [largeur, theme, lg] of [[1280,'light','fr'],[390,'dark','fr'],[390,'light','en'],[1280,'dark','en']]) {
    choix = {theme, lg};
    await page.evaluate(({lg,theme}) => {
      localStorage.setItem('rtkc.lang',lg);
      localStorage.setItem('rtkc.theme',theme);
    },choix);
    await page.setViewportSize({width:largeur,height:900});
    await page.reload();
    await lignes.first().waitFor();
    assert.equal(await lignes.count(),3);
    const plafond = i => lignes.nth(i).locator('td').nth(3).textContent();
    assert.equal(await plafond(0),'2');
    assert.equal(await plafond(1),lg === 'fr' ? 'sans plafond' : 'unlimited');
    assert.equal(await plafond(2),lg === 'fr' ? 'inconnue' : 'unknown');
    assert.match(await lignes.nth(2).innerText(),/0 %/);
    assert.equal(await lignes.first().evaluate(e => getComputedStyle(e).display),largeur === 390 ? 'block' : 'table-row');
    assert(await lignes.first().evaluate(e => e.closest('.tbl').scrollWidth <= e.closest('.tbl').clientWidth + 1));
    assert(!lectures.includes(moteurs));
    assert.match(await bloc.locator('main').innerText(),lg === 'fr' ? /Agent de la machine/ : /Host agent/);
    assert.equal(await bloc.locator('main .g').first().locator('.grow').first().evaluate(e => e.style.width),'25%');
    assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth + 1));
  }
  await page.setViewportSize({width:390,height:900});
  assert.equal(await lignes.first().evaluate(e => getComputedStyle(e).display),'block');
  await page.setViewportSize({width:1280,height:900});
  assert.equal(await lignes.first().evaluate(e => getComputedStyle(e).display),'table-row');
  // L'interface de lecture du budget ne change ni les bornes, ni la confirmation.
  const coeurs = bloc.locator('main input').first();
  const sauver = bloc.locator('main').getByRole('button',{name:'Save budget'});
  const dialogue = page.getByRole('dialog');
  const initial = await coeurs.inputValue();
  await coeurs.fill('4');
  await sauver.click();
  await bloc.getByText('A number of cores, from 0.1 to 3.',{exact:true}).waitFor();
  assert.equal(await dialogue.count(),0);
  await coeurs.fill('2');
  await sauver.click();
  await dialogue.getByRole('button',{name:'Cancel'}).click();
  assert.equal(await coeurs.inputValue(),'2');
  await coeurs.fill(initial);
  assert.equal(await coeurs.inputValue(),initial);
  api['/api/v1/me'].role = 'viewer';
  const debut = lectures.length;
  await page.reload();
  await lignes.first().waitFor();
  assert(!lectures.slice(debut).includes(moteurs));
  assert.equal(await bloc.locator('main input:enabled').count(),0);
  api['/api/v1/me'].role = 'operator';
  observation.services = [];
  await page.reload();
  await bloc.locator('main input').first().waitFor();
  assert(!lectures.includes(moteurs));
  assert.equal(await lignes.count(),0);
  assert.equal(await bloc.locator('main input:enabled').count(),0);
  console.log('Capacité : sources, proportions, rôles, plafonds et absence vérifiés en français et anglais');
}).catch(e => {console.error(e); process.exitCode = 1;});
