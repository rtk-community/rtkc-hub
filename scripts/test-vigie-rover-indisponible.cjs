// SPDX-License-Identifier: AGPL-3.0-or-later
// Le rendu rappelle brancher, y compris si la fiche vient de répondre en erreur.
'use strict';
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');
const test = require('node:test');
const { setImmediate: tour } = require('node:timers/promises');
const vm = require('node:vm');

const source = readFileSync(join(__dirname, '../c/rtkc-hub/vigie/rovers.js'), 'utf8');

test('Une première fiche indisponible attend la prochaine actualisation avant de réessayer', async () => {
  class Muet extends Error {}
  const location = { hash: '#7' };
  let page, maintenant = 10000;
  vm.runInNewContext(source, {
    location, window: { addEventListener() {} }, Date: { now: () => maintenant },
    Vigie: { Muet, page(def) { page = def; } },
    VR: { dernierSeul: f => f, rattacher() {}, surFermeture() {}, lier() {} }
  });
  const main = { querySelector: () => null, querySelectorAll: () => [] };
  const lectures = [];
  const options = {
    langue: () => 'fr',
    async api(url) {
      lectures.push(url);
      if (maintenant < 19000) throw new Muet();
      return { session: {} };
    },
    rendre() {
      // Borner les rappels pour que la régression échoue sans bloquer le test.
      if (lectures.length < 5) page.brancher(main, {}, options);
    }
  };
  options.rendre();
  await tour();
  assert.deepEqual(lectures, ['/api/v1/rovers/7']);
  maintenant += 8999;
  options.rendre();
  await tour();
  assert.equal(lectures.length, 1);
  location.hash = '#8';
  options.rendre();
  await tour();
  assert.deepEqual(lectures, ['/api/v1/rovers/7', '/api/v1/rovers/8']);
  maintenant += 10000;
  options.rendre();
  await tour();
  assert.deepEqual(lectures.slice(1), ['/api/v1/rovers/8', '/api/v1/rovers/8']);
});
