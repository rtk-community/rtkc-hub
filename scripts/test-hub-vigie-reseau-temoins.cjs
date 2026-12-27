// SPDX-License-Identifier: AGPL-3.0-or-later
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const window = {};
for (const fichier of ['reseau-temoins.js', 'continuite-station.js']) {
  vm.runInNewContext(fs.readFileSync(path.join(__dirname, '../c/rtkc-hub/vigie', fichier), 'utf8'), { window });
}
const r = window.VigieReseau, v = window.VigieContinuite;
const at = s => new Date(Date.UTC(2026, 11, 20, 10, 0, s)).toISOString();
const item = (mp, etat, age = 1) => ({ mp, live: true,
  hub: { at: at(-age), etat, lacunes: 3, pas: 100 }, externe: { at: at(0), etat: 'ok' } });

test('un témoin externe ne masque jamais le gel ni une mesure du Hub périmée', () => {
  const d = { at: at(0), items: [item('A', 'ok'), item('B', 'fige'), item('C', 'ok', 26), item('D', 'ok', -2)] };
  const b = r.bilan(d);
  assert.deepEqual([...b.items.map(x => x.x.mp)], ['B', 'C', 'D', 'A']);
  assert.deepEqual({ ...b.n }, { ok: 1, incident: 1, absent: 2, muettes: 0, lacunes: 6, comptees: 2 });
  assert.equal(r.bilan(d, 26000).n.absent, 4);
  assert.equal(r.filtrer(b.items, ' b ', 'fige').length, 1);
  assert.equal(r.filtrer(b.items, '', 'incident').length, 1);
});
test('500 lignes, tri, filtre et compte séparé des sources absentes', () => {
  const items = Array.from({ length: 500 }, (_, i) => item('B' + i, i % 2 ? 'pertes' : 'ok'));
  items[4].live = false;
  items[5].live = null;
  const b = r.bilan({ at: at(0), items });
  assert.equal(b.n.muettes, 1);
  assert.equal(b.n.incident, 250);
  assert.equal(r.filtrer(b.items, 'B4', 'ok').length, 56);
  assert.equal(r.bilan({ at: at(0), items: [] }).items.length, 0);
});
function diagnostic(etat, source, m, lg = 'fr') {
  const d = { at: at(0), mountpoint: 'A', samples: m ? [{ at: at(-1), ...m }] : [],
    witness: etat ? { hub: { at: at(-17), etat, depuis: Date.parse(at(-40)) / 1000 } } : {} };
  const live = { caster_up: source !== null, items: [{ mountpoint: 'A', live: source }] };
  return v.diagnostic(v.analyser(d, live, false), d, lg);
}
test('source absente et sortie connectée, vérifier la destination sans l’inventer', () => {
  const a = diagnostic(null, false, { frame: 1, output: true });
  assert.match(a.message, /Vérifier le caster/);
  assert.deepEqual([...a.points.map(x => x.etat)], ['ok', 'ok', 'arret', 'inconnu']);
  assert.match(diagnostic(null, false, null).message, /non observable/);
  assert.match(diagnostic(null, false, { frame: 1, output: false }).message, /sans y diffuser/);
});
test('témoin sain, gel, retard, absence de télémétrie et traduction', () => {
  assert.match(diagnostic('ok', true, { frame: 1 }).message, /quatre étapes/);
  assert.match(diagnostic('fige', true, null).message, /même époque depuis/);
  assert.match(diagnostic('retard', true, null).message, /retard/);
  assert.match(diagnostic('ok', true, null).message, /télémétrie/);
  assert.match(diagnostic('ok', true, { frame: 1 }, 'en').message, /operational/);
  assert.equal(diagnostic(null, null, null).points.every(x => x.etat === 'inconnu'), true);
});
