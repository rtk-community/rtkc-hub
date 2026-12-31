// SPDX-License-Identifier: AGPL-3.0-or-later
// Tableau du signal RTCM du réseau avec les vrais scripts Vigie, sans réseau ni navigateur.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const test = require('node:test');

let page;
const document = { documentElement: {}, addEventListener() {} };
const contexte = vm.createContext({
  document,
  location: { hash: '' },
  window: { matchMedia: () => ({ matches: false }) },
  Vigie: { page: p => { page = p; }, demo: () => false, Muet: class extends Error {} }
});
for (const nom of ['bases-commun.js', 'signal.js']) {
  const fichier = path.join(__dirname, '../c/rtkc-hub/vigie', nom);
  vm.runInContext(fs.readFileSync(fichier, 'utf8'), contexte, { filename: nom });
}

async function afficher(lg, rtcm, role = 'operator') {
  document.documentElement.lang = lg;
  const appels = [];
  const donnees = await page.charger(async chemin => {
    appels.push(chemin);
    if (chemin === '/api/v1/me') return { role };
    if (chemin === '/api/v1/monitoring') return [];
    if (chemin === '/api/v1/stats/rtcm') {
      if (rtcm instanceof Error) throw rtcm;
      return rtcm;
    }
    return {};
  });
  return { appels, html: page.contenu(lg, donnees) };
}

function valeurs(html, type) {
  const ligne = html.match(new RegExp('<tr><th scope="row" class="m">' + type + '</th>(.*?)</tr>'));
  assert.ok(ligne, 'Ligne absente pour le type RTCM ' + type);
  return [...ligne[1].matchAll(/<td class="m">(.*?)<\/td>/g)].map(m => m[1]);
}

test('la part utilise le dernier relevé des bases non archivées sur dix minutes, en français et anglais', async () => {
  const rtcm = { bases: 3, types: { 1005: 1, 1077: 3, 1087: 0 } };
  const fr = await afficher('fr', rtcm);
  assert.match(fr.html, /Part des bases observées/);
  assert.match(fr.html, /base non archivée.*dernier relevé.*moins de 10 minutes \(3 bases observées\)/);
  assert.deepEqual(valeurs(fr.html, 1005), ['1', '33,3 %']);
  assert.deepEqual(valeurs(fr.html, 1077), ['3', '100 %']);
  assert.deepEqual(valeurs(fr.html, 1087), ['0', '0 %']);
  const en = await afficher('en', rtcm);
  assert.match(en.html, /Share of observed bases/);
  assert.match(en.html, /non-archived base.*latest.*less than 10 minutes old \(3 observed bases\)/);
  assert.deepEqual(valeurs(en.html, 1005), ['1', '33.3 %']);
  assert.deepEqual(en.appels, [
    '/api/v1/me', '/api/v1/monitoring', '/api/v1/stats/flows?minutes=60',
    '/api/v1/stats/rtcm/counts?hours=1', '/api/v1/stats/rtcm', '/api/v1/osnma'
  ]);
});

test('les cas proches des bornes ne se confondent pas avec zéro ou la totalité', async () => {
  const { html } = await afficher('fr', { bases: 10000, types: { 1005: 1, 1077: 9999 } });
  assert.deepEqual(valeurs(html, 1005), ['1', '&lt; 0,1 %']);
  assert.deepEqual(valeurs(html, 1077), ['9 999', '&gt; 99,9 %']);
});

test('des valeurs inconnues ou incohérentes ne deviennent pas des zéros', async () => {
  const { html } = await afficher('fr', { bases: 3, types: { 1005: null, 1077: 4, 1087: -1, 1097: '1', 1127: 1.5 } });
  for (const type of [1005, 1077, 1087, 1097, 1127]) {
    assert.deepEqual(valeurs(html, type), ['—', '—']);
  }
  for (const rtcm of [{ bases: 0, types: { 1005: 1 } }, { types: { 1005: 1 } }, { bases: 3 }]) {
    const { html } = await afficher('fr', rtcm);
    assert.doesNotMatch(html, /scope="row" class="m">1005/);
    assert.doesNotMatch(html, /(?:NaN|Infinity) %/);
  }
  assert.match((await afficher('fr', { bases: 0 })).html, /Aucun relevé de base non archivée/);
  assert.match((await afficher('fr', {})).html, /Analyse des flux RTCM indisponible/);
  assert.match((await afficher('fr', new Error('test'))).html, /Analyse des flux RTCM indisponible/);
});

test('le compte propriétaire ne demande pas les statistiques réseau', async () => {
  const { appels, html } = await afficher('fr', { bases: 3, types: { 1005: 1 } }, 'owner');
  assert.deepEqual(appels, ['/api/v1/me', '/api/v1/monitoring', '/api/v1/osnma']);
  assert.doesNotMatch(html, /Flux RTCM du réseau|Part des bases observées/);
});
