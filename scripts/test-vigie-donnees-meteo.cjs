// SPDX-License-Identifier: AGPL-3.0-or-later
// Un seul endroit pour les réglages météo (Open-Meteo, SINEX-TRO, EPN, ROTI, indice Kp) : la page
// Réseau › Météo et ionosphère. Système › Données n'a plus aucun de ces interrupteurs ni de ces champs, ne
// lit plus leurs routes et garde une ligne qui mène à la page. Faux hub sur 127.0.0.1, aucune écriture.
// Usage : node scripts/test-vigie-donnees-meteo.cjs [dossier vigie] [dossier build/gen/vigie]
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({ page, ouvrir, bloc, api, lectures }) => {
  const ALLUME = { enabled: true, setting_unreadable: false };
  // Un hub qui a les routes météo, tout allumé : l'ancien groupe serait affiché s'il existait encore.
  Object.assign(api, {
    '/api/v1/meteo/sinex-tro/settings': { ...ALLUME, agency: 'MLP', default_agency: 'MLP' },
    '/api/v1/meteo/epn/settings': { ...ALLUME, url: 'http://127.0.0.1:9/{DOY}.tro', placeholders: ['{DOY}'] },
    '/api/v1/meteo/iono/settings': { ...ALLUME, elevation_mask_deg: 30, default_elevation_mask_deg: 30, kp_enabled: true, kp_url: 'http://127.0.0.1:9/kp.json' },
    '/api/v1/meteo/sources/settings': { enabled: false, active_modules: [], grid_deg: 0.1, refresh_s: 3600, max_age_s: 10800, retention_days: 31, setting_unreadable: false,
      modules: [{ id: 'open-meteo', name: 'Open-Meteo', active: false, settings: { url: '', rate_per_min: 1, daily_quota: 24 } }] },
    '/api/v1/meteo/sources/status': { enabled: false, modules: [{ id: 'open-meteo', state: 'eteint' }] },
    // Les autres réglages de la page restent là.
    '/api/v1/bases-settings': { journal: false, notify_owner: false, setting_unreadable: false },
    '/api/v1/rovers/motion/settings': { enabled: false, setting_unreadable: false },
    '/api/v1/conservation': { days: 182, max_days: 182, identifiers_days: 182, open_alerts_days: 182, series_days: 30, long_days: 120, startup_retention_days: 30, series_purged: true, origin: 'defaut' }
  });
  const METEO = /SINEX|EPN|ROTI|\bKp\b|Open-Meteo|troposph|Météo GNSS|GNSS weather/i;
  const PHRASE = { fr: 'Météo et ionosphère : réglages dans Réseau', en: 'Weather and ionosphere: settings under Network' };

  for (const role of ['admin', 'viewer']) for (const lg of ['fr', 'en']) {
    api['/api/v1/me'].role = role;
    await ouvrir('systeme-donnees.html');
    await page.evaluate((l) => localStorage.setItem('rtkc.lang', l), lg);
    lectures.length = 0;
    await ouvrir('systeme-donnees.html');
    const main = bloc.locator('main'), qui = role + ', ' + lg;
    const noms = await main.locator('[role=switch], .reg [role=img]').evaluateAll((l) => l.map((e) => e.getAttribute('aria-label')));
    assert.equal(noms.length, 4, qui + ' : les autres interrupteurs restent (' + noms.join(' | ') + ')');
    assert.deepEqual(noms.filter((x) => METEO.test(x)), [], qui + ' : aucun interrupteur SINEX-TRO, EPN, ROTI, Kp ni Open-Meteo');
    assert.equal(await main.locator('#sd-tro, #sd-epn, #sd-masque, #sd-kp').count(), 0, qui + ' : aucun champ de réglage météo');
    assert(!METEO.test(await main.innerText()), qui + ' : aucun ancien texte météo');
    assert.deepEqual(lectures.filter((c) => c.startsWith('/api/v1/meteo/')), [], qui + ' : aucune route météo lue par cette page');
    const lien = main.locator('a[href^="meteo.html"]');
    assert.deepEqual(await lien.allInnerTexts(), [PHRASE[lg]], qui + ' : une seule ligne mène à la page');
    // Tout ce que la page règle est coupé, alors que le ROTI et l'EPN gardent des mesures : elle ne dit pas
    // que « rien n'est gardé », elle ne parle que de ses propres réglages.
    const tete = await main.locator('section[data-collectes] h2 + span').innerText();
    assert.equal(tete, lg === 'fr' ? 'aucun réglage allumé ici' : 'no setting is on here', qui + ' : le compte ne parle que de cette page');
    console.log('ok    données, ' + qui + ' : aucun réglage météo, une ligne vers la page, autres réglages en place');
  }

  api['/api/v1/me'].role = 'admin';
  await page.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
  for (const largeur of [1440, 390]) {
    await page.setViewportSize({ width: largeur, height: 900 });
    await ouvrir('systeme-donnees.html');
    const lien = bloc.locator('main a[href="meteo.html"]');
    // L'entrée de la page glisse vers le haut : la ligne est mesurée une fois en place, sinon la position en
    // cours de glissement fausse la hauteur au dix-millième de pixel (43,9999 au lieu de 44).
    await lien.evaluate((e) => Promise.all(document.getAnimations().filter((a) => a.effect && a.effect.target && a.effect.target.contains(e)).map((a) => a.finished)));
    const boite = await lien.boundingBox();
    assert(boite.height >= 44 && boite.x >= 0 && boite.x + boite.width <= largeur, largeur + ' px : ligne entière, 44 px de haut (' + JSON.stringify(boite) + ')');
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), true, largeur + ' px : rien ne dépasse en largeur');
    if (process.env.CAPTURES) { await page.screenshot({ path: process.env.CAPTURES + '/donnees-' + largeur + '.png', fullPage: true }); }
    await lien.click();
    await bloc.locator('#maitre').waitFor();
    assert.equal(new URL(page.url()).pathname, '/vigie/meteo.html', 'un clic mène à la page');
    assert.deepEqual(await bloc.locator('main button[role=switch][data-ms]').evaluateAll((l) => l.map((e) => e.getAttribute('data-ms'))), ['source', 'roti', 'kp', 'sinex-tro', 'epn'],
      'les réglages retirés de Système › Données sont bien là');
    console.log('ok    ' + largeur + ' px : la ligne mène en un clic à Réseau › Météo et ionosphère, qui a les cinq réglages');
  }

  // Fiche d'une base, export éteint : elle nomme l'endroit où il s'allume.
  Object.assign(api, {
    '/api/v1/bases/TEST': { mountpoint: 'TEST', state: 'active', origin: 'local' },
    '/api/v1/bases/TEST/tropo': { enabled: false, site: 'TEST', days: [] }
  });
  await page.setViewportSize({ width: 1280, height: 900 });
  for (const [lg, phrase] of [['fr', 'Export éteint (réglage de l’administrateur : Réseau › Météo et ionosphère).'], ['en', 'Export off (administrator setting: Network › Weather and ionosphere).']]) {
    await page.evaluate((l) => localStorage.setItem('rtkc.lang', l), lg);
    await ouvrir('base.html?' + lg + '#TEST/acces');
    await bloc.getByText(phrase, { exact: true }).waitFor().catch(async () => assert.fail('fiche, ' + lg + ' : phrase absente : ' + (await bloc.locator('main').innerText()).slice(0, 3000)));
    console.log('ok    fiche d’une base, ' + lg + ' : l’export éteint renvoie au bon endroit');
  }
}).catch((e) => { console.error(e); process.exitCode = 1; });
