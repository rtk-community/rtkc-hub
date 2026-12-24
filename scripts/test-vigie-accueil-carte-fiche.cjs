// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-accueil-carte-fiche.cjs vigie build/gen/vigie
// Accueil de Vigie : atteindre la fiche d'une base en deux clics au plus.
//  - une base sans position ne renvoie plus tout le réseau à la vue « Monde » ;
//  - un groupe d'une seule base ouvre sa fiche ;
//  - le repère d'un groupe est posé au centre de SES bases, aux trois niveaux (monde, continent, pays),
//    y compris de part et d'autre de l'antiméridien ;
//  - chaque nom de base (bases muettes, alertes, recherche) est un vrai lien vers sa fiche.
// Données fabriquées, aucun hub. MESURE=1 : seulement l'écart des repères (pour une ancienne version).
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
const MESURE = process.env.MESURE === '1';
const FR = { id: 'FRA', name: 'France' }, IDF = { id: 'FR-IDF', name: 'Île-de-France' };
const base = (mp, lat, lon) => ({ mountpoint: mp, identifier: 'Lieu ' + mp, state: 'active', lat, lon, clients_now: 0 });

essai(async ({ page, bloc, api, ouvrir }) => {
  await page.routeWebSocket('**/*', () => {});
  await page.addInitScript(() => { if (location.protocol.startsWith('http')) localStorage.setItem('rtkc.animations', 'off'); });
  const poser = (bases, extras) => {
    api['/api/v1/bases'] = { items: bases };
    api['/api/v1/bases-extras'] = { items: extras };
    api['/api/v1/bases-live'] = { caster_up: true, bases_total: bases.length, bases_live: 0, bases_silent: bases.length,
      items: bases.map(b => ({ mountpoint: b.mountpoint, live: false, silent_s: 7200, last_seen_at: new Date(Date.now() - 7200000).toISOString() })) };
  };
  api['/api/v1/alerts'] = [{ id: 1, level: 'warning', source: 'qc', mountpoint: 'SGB', message: 'Qualité du flux en baisse', opened_at: new Date(Date.now() - 600000).toISOString() }];
  const carte = bloc.locator('main section', { has: page.locator('svg[data-zoom^="accueil|"]') });
  const miette = nom => carte.locator('nav a', { hasText: nom });
  const svg = carte.locator('svg[data-zoom^="accueil|"]');
  const rouvrir = async () => { await page.goto('about:blank'); await ouvrir('accueil.html'); await svg.waitFor(); };
  // Position dessinée d'un repère, rendue en degrés (projection de la carte) et écart à une position vraie.
  const ecart = async (repere, lat, lon) => repere.evaluate((g, vrai) => {
    const s = g.ownerSVGElement, vb = s.viewBox.baseVal, geo = s.getAttribute('data-geo');
    const x = Number(g.getAttribute('data-amas-x')), y = Number(g.getAttribute('data-amas-y'));
    const M = la => Math.log(Math.tan(Math.PI / 4 + la * Math.PI / 360));
    let glon, glat, vx, vy;
    if (geo) {
      const [w, m0, R] = geo.split(',').map(Number), kx = R * Math.PI / 180;
      glon = w + x / kx; glat = (2 * Math.atan(Math.exp(m0 - y / R)) - Math.PI / 2) * 180 / Math.PI;
      vx = (vrai[1] - w) * kx; vy = (m0 - M(vrai[0])) * R;
    } else {
      const k = 1000 / 360;
      glon = x / k - 180; glat = 76 - y / k; vx = (vrai[1] + 180) * k; vy = (76 - vrai[0]) * k;
    }
    const px = s.getBoundingClientRect().width / vb.width;
    return { lon: glon, lat: glat, deg: Math.hypot(glon - vrai[1], glat - vrai[0]), px: Math.hypot(x - vx, y - vy) * px };
  }, [lat, lon]);
  const dire = (niveau, e) => console.log('mesure repère du groupe, vue', niveau, ': dessiné à', e.lat.toFixed(2) + '° N', e.lon.toFixed(2) + '° E',
    '· écart', e.deg.toFixed(2) + '°,', Math.round(e.px), 'px');

  // ---- 1. Trois bases, dont une sans position (deux près de Paris, 48,6° N 2,9° E).
  await page.setViewportSize({ width: 1440, height: 900 });
  poser([base('SGA', 48.6, 2.9), base('SGB', 48.62, 2.95), base('SGC', null, null)],
    [{ mountpoint: 'SGA', country: FR, region: IDF }, { mountpoint: 'SGB', country: FR, region: IDF }]);
  await rouvrir();
  if (!MESURE) {
    assert.equal(await carte.locator('nav a[aria-current]').innerText(), 'Bases une à une', 'la carte s’ouvre sur les bases, pas sur « Monde »');
    assert.equal(await svg.locator('g[data-base]').count(), 2, 'les deux bases placées sont sur la carte');
    // Deux bases à 4 km l'une de l'autre : une pastille « 2 » à l'échelle du pays ; un clic donne leurs
    // noms, le suivant ouvre la fiche : deux clics depuis l'accueil (avant : plusieurs zooms).
    await svg.locator('g.amas').click();
    const liste = carte.locator('[data-amas-liste]');
    assert.match(await liste.innerText(), /2 bases proches/);
    await liste.getByRole('button', { name: /^SGA/ }).click();
    await page.waitForURL(/\/vigie\/base\.html#SGA$/);
    console.log('ok    une base sans position ne compte pas : la fiche d’une base est à deux clics de l’accueil');
    await rouvrir();
  }
  // Écart du repère du groupe à la position vraie (centre des deux bases), aux trois niveaux.
  const vrai = [48.61, 2.925], ecarts = {};
  await miette('Monde').click();
  await svg.locator('g.mk[data-amas-x]').first().waitFor();
  ecarts.monde = await ecart(svg.locator('g.mk[data-amas-x]').first(), ...vrai);
  dire('Monde', ecarts.monde);
  await miette('Europe').click();
  await svg.locator('g[data-groupe="FRA"]').waitFor();
  ecarts.continent = await ecart(svg.locator('g[data-groupe="FRA"]'), ...vrai);
  dire('Europe', ecarts.continent);
  await miette('France').click();
  await svg.locator('g[data-groupe="Île-de-France"]').waitFor();
  ecarts.pays = await ecart(svg.locator('g[data-groupe="Île-de-France"]'), ...vrai);
  dire('France', ecarts.pays);
  if (MESURE) return;
  for (const [niveau, e] of Object.entries(ecarts)) {
    assert(e.deg < 0.05 && e.px < 3, 'vue ' + niveau + ' : le repère du groupe est au centre de ses bases (écart ' + e.deg.toFixed(2) + '°, ' + e.px.toFixed(1) + ' px)');
  }
  console.log('ok    repère du groupe au centre de ses bases : monde, continent, pays');

  // ---- 2. Noms de base : de vrais liens vers la fiche (bases muettes, alertes, recherche).
  const muettes = bloc.locator('main section', { has: page.getByRole('heading', { name: 'Bases muettes' }) });
  // Hauteurs mesurées une fois l'entrée des panneaux finie (voir test-hub-vigie-meteo.cjs).
  await page.evaluate(() => Promise.all(document.getAnimations().filter((a) => a.animationName === 'rise').map((a) => a.finished)));
  for (const mp of ['SGA', 'SGB', 'SGC']) {
    const a = muettes.getByRole('link', { name: mp, exact: true });
    assert.equal(await a.getAttribute('href'), 'base.html#' + mp, 'bases muettes : ' + mp + ' mène à sa fiche');
    assert((await a.boundingBox()).height >= 44, 'bases muettes : lien de 44 px de haut (' + mp + ')');
  }
  const alertes = bloc.locator('main section', { has: page.getByRole('heading', { name: 'Alertes', exact: true }) });
  assert.equal(await alertes.getByRole('link', { name: 'SGB', exact: true }).getAttribute('href'), 'base.html#SGB', 'alertes : la base citée mène à sa fiche');
  await muettes.getByRole('link', { name: 'SGC', exact: true }).focus();
  await page.keyboard.press('Enter');
  await page.waitForURL(/\/vigie\/base\.html#SGC$/);
  await rouvrir();
  await bloc.locator('#zq').fill('sgb');
  const trouve = bloc.locator('main a[href="base.html#SGB"]', { hasText: 'Lieu SGB' });
  await trouve.waitFor();
  await trouve.click();
  await page.waitForURL(/\/vigie\/base\.html#SGB$/);
  // Téléphone : même lien dans la liste des bases muettes.
  await page.setViewportSize({ width: 390, height: 844 });
  await rouvrir();
  assert.equal(await muettes.getByRole('link', { name: 'SGA', exact: true }).getAttribute('href'), 'base.html#SGA', 'téléphone : lien vers la fiche');
  await page.setViewportSize({ width: 1440, height: 900 });
  console.log('ok    noms de base cliquables : bases muettes, alertes, recherche, clavier, téléphone');

  // ---- 3. Groupe d'une seule base : sa fiche, tout de suite (vue Monde, puis vue d'un continent).
  poser([base('PAR1', 48.85, 2.35), base('NYC1', 40.7, -74.0)],
    [{ mountpoint: 'PAR1', country: FR, region: IDF }, { mountpoint: 'NYC1', country: { id: 'USA', name: 'États-Unis' } }]);
  await rouvrir();
  assert.equal(await carte.locator('nav a[aria-current]').innerText(), 'Monde', 'deux pays : vue Monde');
  const groupes = svg.locator('g.mk[data-amas-x]');
  assert.equal(await groupes.count(), 2);
  const e = await ecart(groupes.first(), 48.85, 2.35);
  assert(e.deg < 0.05, 'groupe Europe d’une base : posé sur la base');
  await groupes.first().locator('circle').first().click();
  await page.waitForURL(/\/vigie\/base\.html#PAR1$/);
  poser([base('PAR1', 48.85, 2.35), base('BER1', 52.5, 13.4), base('BER2', 52.4, 13.3)],
    [{ mountpoint: 'PAR1', country: FR, region: IDF }, { mountpoint: 'BER1', country: { id: 'DEU', name: 'Allemagne' } }, { mountpoint: 'BER2', country: { id: 'DEU', name: 'Allemagne' } }]);
  await rouvrir();
  await groupes.first().locator('circle').first().click();
  await svg.locator('g[data-groupe="DEU"]').waitFor();
  assert.equal(await page.url().includes('accueil.html'), true, 'groupe de trois bases : zoom sur le continent');
  await svg.locator('g[data-groupe="FRA"]').click();
  await page.waitForURL(/\/vigie\/base\.html#PAR1$/);
  console.log('ok    un groupe d’une seule base ouvre sa fiche (monde : un clic ; continent : deux clics)');

  // ---- 4. Antiméridien : deux bases à 179° E et 179° O ont leur repère à 180°, pas à 0°.
  poser([base('FJ1', -17.0, 179.0), base('FJ2', -17.2, -179.0), base('PAR1', 48.85, 2.35)],
    [{ mountpoint: 'FJ1', country: { id: 'FJI', name: 'Fidji' } }, { mountpoint: 'FJ2', country: { id: 'FJI', name: 'Fidji' } }, { mountpoint: 'PAR1', country: FR, region: IDF }]);
  await rouvrir();
  await groupes.first().waitFor();
  const lons = [];
  for (let i = 0; i < await groupes.count(); i++) lons.push((await ecart(groupes.nth(i), 0, 0)).lon);
  assert(lons.some(l => Math.abs(Math.abs(l) - 180) < 0.5), 'repère du groupe à l’antiméridien (' + lons.map(l => l.toFixed(1)).join(', ') + ')');
  assert(!lons.some(l => Math.abs(l) < 1), 'aucun repère à 0° de longitude');
  // Étiquettes écrites : aucune ne chevauche une autre ni un autre repère.
  const boites = await svg.locator('text[data-amas-etiq]').evaluateAll(l => l.filter(t => t.getBoundingClientRect().width > 0).map(t => { const r = t.getBoundingClientRect(); return [r.left, r.top, r.right, r.bottom]; }));
  for (let i = 0; i < boites.length; i++) for (let j = i + 1; j < boites.length; j++) {
    const a = boites[i], b = boites[j];
    assert(a[2] <= b[0] || b[2] <= a[0] || a[3] <= b[1] || b[3] <= a[1], 'étiquettes qui se chevauchent');
  }
  console.log('ok    antiméridien : repère à 180°, étiquettes sans chevauchement');
}).catch(e => { console.error(e); process.exitCode = 1; });
