// SPDX-License-Identifier: AGPL-3.0-or-later
// Compteurs de la page Bases. Les motifs NEAR peuvent se cumuler sur une même base.
'use strict';
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');
const test = require('node:test');
const vm = require('node:vm');

async function afficher(lg, pays, bases) {
  const page = {};
  const ctx = vm.createContext({
    URLSearchParams, location: { hash: '', search: '' }, innerWidth: 1440,
    document: { documentElement: { lang: lg }, addEventListener() {} },
    addEventListener() {}, matchMedia: () => ({ matches: false, addEventListener() {} }),
    fetch: async () => ({ ok: true, json: async () => ({ features: [] }) }),
    Vigie: { esc: x => String(x ?? ''), page: def => Object.assign(page, def), Muet: class extends Error {},
      faite: () => true, rayon: () => 10, rond: () => '', zoomBoutons: () => '' }
  });
  ctx.window = ctx;
  for (const nom of ['fond-carte', 'bases-commun', 'near-commun', 'bases']) {
    vm.runInContext(readFileSync(join(__dirname, '../c/rtkc-hub/vigie', nom + '.js'), 'utf8'), ctx);
  }
  const reponses = {
    '/api/v1/bases?limit=2000': { items: bases },
    '/api/v1/bases-extras': { items: bases.map((b, i) => ({
      mountpoint: b.mountpoint, country: pays ? pays[i] : null, situation: i === 1 ? null : 'roof'
    })) },
    '/api/v1/me': { role: 'viewer' }
  };
  const d = await page.charger(async url => reponses[url] || {}, { rendre() {} });
  const html = page.contenu(lg, d);
  const bloc = html.match(/<section[^>]*base-filtres[^>]*>.*?<\/section>/s)[0];
  return Object.fromEntries([...bloc.matchAll(/>([^<>]+)<span style="font-family:[^>]+>(\d+)<\/span><\/a>/g)]
    .map(m => [m[1], Number(m[2])]));
}

const fr = { id: 'FRA', name: 'France' }, ca = { id: 'CAN', name: 'Canada' };
const bases = [
  { mountpoint: 'A', origin: 'local', near: { reserved: true, excluded: true, moved_at: 10 } },
  { mountpoint: 'B', origin: 'proxy' },
  { mountpoint: 'C', origin: 'local' }
];
test('La zone majoritaire exclut les autres pays et garde tous les motifs NEAR', async () => {
  const c = await afficher('fr', [fr, fr, ca], bases);
  assert.equal(c.Locales, 1);
  assert.equal(c.Proxy, 1);
  assert.equal(c.Toit, 1);
  assert.equal(c['Non renseignée'], 1);
  assert.equal(c['Réservées'], 1);
  assert.equal(c['Retirées de NEAR'], 1);
  assert.equal(c['Antenne déplacée'], 1);
  assert.equal(c['Servies par NEAR'], 0);
});
test('Monde sans géographie et origines absentes', async () => {
  const c = await afficher('en', null, bases);
  assert.equal(c.Local, 2);
  assert.equal(c.Remote, 0);
  assert.equal(c.Roof, 2);
  assert.equal(c['Served by NEAR'], 1);
});
test('Zone vide', async () => {
  const c = await afficher('fr', null, []);
  assert.equal(c.Locales, 0);
  assert.equal(c.Toit, 0);
  assert.equal(c['Servies par NEAR'], 0);
  assert.equal(c['Réservées'], undefined);
});
