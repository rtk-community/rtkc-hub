// SPDX-License-Identifier: AGPL-3.0-or-later
// Résumé du signal avec les vrais composants de Vigie, sans navigateur ni réseau.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

let page;
const document = { documentElement: {}, addEventListener() {} };
const contexte = vm.createContext({
  document, window: { matchMedia: () => ({ matches: false }) },
  Vigie: { page: p => { page = p; }, demo: () => false }
});
for (const nom of ['bases-commun.js', 'signal.js']) {
  const fichier = path.join(__dirname, '../c/rtkc-hub/vigie', nom);
  vm.runInContext(fs.readFileSync(fichier, 'utf8'), contexte, { filename: nom });
}

function verifier(lg, valeurs, attendu) {
  document.documentElement.lang = lg;
  const base = (cadence_s, i) => ({ mountpoint: 'TEST' + i, followed: true, cadence_s, at: new Date().toISOString() });
  const liste = valeurs.map(base);
  liste.push({ ...base(99, 'ANCIENNE'), at: new Date(Date.now() - 600000).toISOString() });
  const texte = page.contenu(lg, { liste, heures: 1 }).replace(/<[^>]+>/g, ' ').replace(/\s+/g, ' ');
  const titre = lg === 'en' ? 'Median rate' : 'Cadence médiane';
  assert.ok(texte.includes(titre + ' ' + attendu), texte.slice(texte.indexOf(titre), texte.indexOf(titre) + 60));
}

verifier('fr', [5, 1, null], '3,00 s · 2 bases');
verifier('en', [10, 2, 1, 5], '3.50 s · 4 bases');
verifier('fr', [4, 1, 2], '2,00 s · 3 bases');
verifier('en', [0.5], '0.50 s · 1 base');
verifier('fr', [null, undefined], '—');
