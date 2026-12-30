// SPDX-License-Identifier: AGPL-3.0-or-later
// Une relecture du rapport doit rester liée à la sélection qui l'a déclenchée.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const { setImmediate: tour } = require('node:timers/promises');

let page;
const contexte = vm.createContext({
  document: { addEventListener() {}, querySelector: () => null },
  window: { matchMedia: () => ({ matches: false, addEventListener() {} }) },
  Vigie: { page: p => { page = p; } }
});
for (const nom of ['bases-commun.js', 'bases-qualite.js']) {
  const fichier = path.join(__dirname, '../c/rtkc-hub/vigie', nom);
  vm.runInContext(fs.readFileSync(fichier, 'utf8'), contexte, { filename: nom });
}

const day = '2026-03-15';
const liste = { day, days: [{ day, failed: 2, passed: 0, unknown: 0 }], rules: {},
  items: ['A', 'B'].map(mountpoint => ({ mountpoint, verdict: 'failed' })) };
const rapport = id => ({ items: [{ day, verdict: 'failed', criteria: [{ id, result: 'failed' }] }] });
let selection, clic, fermer;
const main = {
  querySelector: () => null,
  querySelectorAll: s => s === '[data-base]' ? [{
    getAttribute: () => selection, addEventListener: (_, f) => { clic = f; }
  }] : s === '[data-fermer]' ? [{ addEventListener: (_, f) => { fermer = f; } }] : []
};
const outils = {
  langue: () => 'fr', rendre() {},
  api: async chemin => rapport(chemin.includes('/A/') ? 'latency' : 'score')
};

(async () => {
  const initial = { l: liste };
  page.brancher(main, initial, outils);
  selection = 'A';
  clic();
  await tour();
  assert.ok(page.contenu('fr', initial).includes('data-critere="latency"'));
  let repondre;
  const relecture = page.charger(async chemin => {
    if (chemin.includes('/A/')) return new Promise(fin => { repondre = fin; });
    return chemin === '/api/v1/me' ? {} : liste;
  });
  selection = 'B';
  clic();
  await tour();
  assert.ok(page.contenu('fr', initial).includes('data-critere="score"'));
  repondre(rapport('latency'));
  const html = page.contenu('fr', await relecture);
  assert.ok(html.includes('Rapport de B'));
  assert.ok(html.includes('data-critere="score"'), 'B conserve son propre diagnostic');
  assert.ok(!html.includes('data-critere="latency"'), 'la relecture de A est périmée');

  // Même nom de base après fermeture et réouverture, mais nouvelle lecture.
  outils.api = () => new Promise(fin => { repondre = fin; });
  clic();
  fermer();
  assert.ok(!page.contenu('fr', initial).includes('id="detail"'));
  outils.api = async () => rapport('stream');
  clic();
  await tour();
  repondre(rapport('score'));
  await tour();
  assert.ok(page.contenu('fr', initial).includes('data-critere="stream"'));

  const actuel = await page.charger(async chemin => chemin.includes('/B/') ? rapport('signal') : liste);
  assert.ok(page.contenu('fr', actuel).includes('data-critere="signal"'), 'une relecture à jour est affichée');

  // La coquille ne redessine le panneau que si les données sérialisées changent.
  // Une relecture peut devancer le clic qui rouvre le même rapport.
  let visible, signature = JSON.stringify(actuel);
  outils.rendre = () => { visible = page.contenu('fr', actuel); };
  fermer();
  outils.api = () => new Promise(fin => { repondre = fin; });
  clic();
  const relire = async () => {
    const donnees = await page.charger(async chemin => chemin.includes('/B/') ? rapport('signal') : liste);
    const suivante = JSON.stringify(donnees);
    if (signature !== suivante) outils.rendre();
    signature = suivante;
  };
  await relire();
  repondre(rapport('score'));
  await tour();
  assert.ok(visible.includes('data-critere="signal"'), 'la réouverture ne reste pas en chargement');
  const avant = signature;
  await relire();
  assert.equal(signature, avant, 'aucun rendu supplémentaire pour la même sélection');
})().catch(e => { console.error(e); process.exitCode = 1; });
