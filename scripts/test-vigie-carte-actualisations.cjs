// SPDX-License-Identifier: AGPL-3.0-or-later
// node scripts/test-vigie-carte-actualisations.cjs
// VIGIE_CARTE_JS peut désigner une révision locale de rovers-carte.js.
// Les observations sont imprimées avant les assertions, identiques pour les deux versions.
'use strict';
const assert = require('node:assert/strict');
const local = require('./vigie-cartes-local.cjs');

const mailles = [[-4, 46, 777], ...Array.from({ length: 240 }, (_, i) =>
  [5 + (i % 20) / 3, 42 + Math.floor(i / 20) / 2, 20 + i % 30])];
const places = mailles.reduce((n, m) => n + m[2], 0);
const base = { properties: { kind: 'base', mountpoint: 'TEST', score: 91 }, geometry: { coordinates: [1, 45] } };
let grand = true, lectures = 0;
function lire(cle) {
  if (cle === 'rovers/browse') {
    if (!grand) return { grand: false };
    // Changer le compteur sans position force le vrai rendu de la page, carte inchangée.
    const sans = ++lectures;
    return { grand, total: places + sans, sans_position: sans, visibles: places, proches: places, en_mer: 0,
      par_pays: [['FRA', 'France', 'France', places]], types: [['voiture', 'Voiture', places]],
      milieux: { terre: places }, zone: ['', '', ''], emprise: [-10, 36, 16, 56], mailles };
  }
  if (cle === 'rovers/map') return { features: [base] };
  if (cle === 'rovers') return [];
  if (cle === 'rovers/motion') return { enabled: false, rovers: [] };
}

local(lire, async ({ ouvrir, url, requetes, version }) => {
  const p = await ouvrir(390, 'fr');
  await p.clock.setFixedTime(new Date('2026-12-23T12:00:00Z')); // Heure d'en-tête stable, chronomètre monotone actif.
  await p.addInitScript(() => {
    window.ecoutes = 0;
    const ajouter = EventTarget.prototype.addEventListener;
    EventTarget.prototype.addEventListener = function (type, f, o) {
      if (this instanceof SVGElement && this.hasAttribute('data-cellule')) window.ecoutes++;
      return ajouter.call(this, type, f, o);
    };
  });
  await p.goto(url + '/vigie/rovers-carte.html');
  const svg = p.locator('main svg[data-rv-grand]');
  const cible = svg.locator('g[data-cellule][data-amas-n="777"]');
  await cible.waitFor();
  await cible.focus();
  const resultat = await svg.evaluate(async s => {
    const cible = document.activeElement;
    window.carte = s;
    let projections = 0, symboles = 0;
    const projection = VigieFond.projection, rond = Vigie.rond;
    VigieFond.projection = (...a) => { projections++; return projection(...a); };
    Vigie.rond = (...a) => { symboles++; return rond(...a); };
    const observateur = new MutationObserver(l => { changements += l.length; });
    let changements = 0;
    observateur.observe(s, { attributes: true, childList: true, subtree: true, characterData: true });
    const debut = performance.now(), init = Vigie.rendus.sautes;
    for (let i = 0; i < 100; i++) Vigie.rendre();
    const apres = performance.now(), sautes = Vigie.rendus.sautes - init, faits = Vigie.rendus.faits;
    for (let i = 0; i < 100; i++) await Vigie.rafraichir();
    const fin = performance.now();
    observateur.disconnect();
    return { rendusIdentiquesMs: apres - debut, actualisationsMs: fin - apres, sautes, rendus: Vigie.rendus.faits - faits,
      projections, symboles, ecoutes: window.ecoutes, changements, conserve: s.isConnected && document.activeElement === cible,
      places: [...s.querySelectorAll('g[data-cellule]')].reduce((n, c) => n + Number(c.dataset.amasN), 0),
      largeur: document.documentElement.scrollWidth };
  });
  console.log(JSON.stringify({ version, ...resultat }));
  assert.equal(lectures, 101);
  assert.equal(resultat.rendus, 100);
  assert.equal(resultat.sautes, 100);
  assert.equal(resultat.projections, 0);
  assert.equal(resultat.symboles, 0);
  assert.equal(resultat.ecoutes, 0);
  assert.equal(resultat.changements, 0);
  assert.equal(resultat.places, places);
  assert(resultat.conserve && resultat.largeur <= 390);
  assert(requetes.filter(u => u.pathname.endsWith('/rovers/map')).every(u => u.search === '?kind=base&max=1500'));

  // La maille visée reste sous le doigt ou sous le focus. Un seul zoom et une seule lecture plus fine.
  await p.evaluate(() => {
    window.zooms = 0;
    document.addEventListener('vigie:zoom', () => window.zooms++);
  });
  async function zoom(agir) {
    const avant = lectures;
    const relu = p.waitForResponse(r => r.url().includes('/rovers/browse?') && new URL(r.url()).searchParams.has('fin'));
    await agir();
    await relu;
    await p.waitForTimeout(500); // inclut un second délai de regroupement de 350 ms
    assert.equal(lectures, avant + 1);
    assert.equal(await p.evaluate(() => window.zooms), 1);
    assert(await cible.evaluate(c => {
      const vb = c.ownerSVGElement.viewBox.baseVal;
      return c.ownerSVGElement === window.carte && Math.abs(vb.width - 200) < 0.1 &&
        Number(c.dataset.amasX) >= vb.x && Number(c.dataset.amasX) <= vb.x + vb.width;
    }));
  }
  await zoom(() => p.keyboard.press('Enter'));
  await p.locator('[data-zoom-action="recadrer"]').tap();
  await p.waitForTimeout(500);
  await p.evaluate(() => { window.zooms = 0; });
  await zoom(() => cible.tap());

  const x = await cible.getAttribute('data-amas-x');
  mailles[0][0] += 1;
  base.properties.mountpoint = 'RENOMMEE';
  await p.evaluate(() => Vigie.rafraichir());
  assert.notEqual(await cible.getAttribute('data-amas-x'), x);
  assert.equal(await svg.locator('circle[data-etiq="RENOMMEE"]').count(), 1);
  assert(await svg.evaluate(s => s === window.carte && Math.abs(s.viewBox.baseVal.width - 200) < 0.1));

  grand = false;
  await p.evaluate(() => Vigie.rafraichir());
  assert.equal(requetes.filter(u => u.pathname.endsWith('/rovers/map')).at(-1).search, '?kind=base');
  assert.match(await p.locator('main circle[data-etiq="RENOMMEE"] title').textContent(), /score 91/);
  assert.equal(await svg.count(), 0);
  console.log('Carte des rovers, 100 rendus identiques et 100 actualisations, clavier et tactile à 390 px, OK');
}).catch(e => { console.error(e); process.exitCode = 1; });
