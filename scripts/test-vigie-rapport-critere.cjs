// SPDX-License-Identifier: AGPL-3.0-or-later
// Le critère porte sur toutes les bases du jour, avant pagination, sans relire le Hub.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

let page;
const largeur = { matches: false, addEventListener() {} };
const contexte = vm.createContext({
  document: { addEventListener() {} }, window: { matchMedia: () => largeur },
  Vigie: { page: p => { page = p; } }
});
for (const nom of ['bases-commun.js', 'bases-qualite.js']) {
  const fichier = path.join(__dirname, '../c/rtkc-hub/vigie', nom);
  vm.runInContext(fs.readFileSync(fichier, 'utf8'), contexte, { filename: nom });
}

const day = '2026-03-15';
const items = Array.from({ length: 100 }, (_, i) => ({
  mountpoint: 'TEST' + i, verdict: 'passed', results: { latency: 'passed', computed_position: 'not_checked' }
}));
items.push(
  { mountpoint: 'AUTRE', verdict: 'failed', results: { stream: 'failed', latency: 'passed' } },
  { mountpoint: 'LENTE', verdict: 'failed', results: { latency: 'failed' } },
  { mountpoint: 'INCONNUE', verdict: 'unknown', results: { latency: 'unknown' } }
);
const donnees = { l: { day, days: [{ day, passed: 100, failed: 2, unknown: 1 }], rules: {}, items } };
let html, filtrer, langue = 'fr';
const champ = {};
const main = {
  querySelector: s => s === '#bq-critere' ? champ : null,
  querySelectorAll: s => s === '[data-filtre]' ? [{
    getAttribute: () => 'failed', addEventListener: (_, f) => { filtrer = f; }
  }] : []
};
function rendre() { html = page.contenu(langue, donnees); }
function choisir(id) { champ.value = id; champ.onchange(); }
function lignes() { return Array.from(html.matchAll(/data-ligne="([^"]+)"/g), m => m[1]); }

rendre();
page.brancher(main, donnees, { langue: () => langue, rendre });
assert.equal(lignes().length, 100);
assert.ok(html.includes('id="bq-critere"'));
choisir('latency');
assert.deepEqual(lignes(), ['LENTE', 'INCONNUE']);
assert.ok(html.includes('Toutes <span>2</span>'));
assert.ok(html.includes('échoué <span>1</span>'));
assert.ok(html.includes('ne peut pas juger <span>1</span>'));
assert.ok(!html.includes('data-plus'));
assert.ok(html.includes('quality-reports.csv?day=' + day));
choisir('computed_position');
assert.deepEqual(lignes(), [], 'le PPP non contrôlé ne constitue pas un échec');
choisir('latency');
filtrer();
assert.deepEqual(lignes(), ['LENTE']);
largeur.matches = true;
langue = 'en';
rendre();
assert.ok(html.includes('selected>Latency</option>'));
assert.deepEqual(lignes(), ['LENTE']);
choisir('computed_position');
assert.deepEqual(lignes(), []);
assert.ok(html.includes('No bases match these filters'));
choisir('');
assert.deepEqual(lignes(), ['AUTRE', 'LENTE']);
