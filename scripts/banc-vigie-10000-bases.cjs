// SPDX-License-Identifier: AGPL-3.0-or-later
// node scripts/banc-vigie-10000-bases.cjs [paires]   (30 par défaut, 1 pour vérifier le banc)
// Banc d'interface local, sans serveur métier. Même liste triée de 10 000 bases actives.
// Deux gestes : saisir le point recherché, puis cocher sa ligne, sans appliquer d'action groupée.
'use strict';
const assert = require('node:assert/strict');
const local = require('./vigie-cartes-local.cjs');

const paires = Number(process.argv[2] || 30);
assert(Number.isSafeInteger(paires) && paires > 0);
const code = i => 'BASE' + String(i).padStart(5, '0');
const cible = code(2501);
const compact = Buffer.from(JSON.stringify({
  grand: true, total: 10000, bases_total: 10000, bases_live: 10000, bases_silent: 0, caster_up: true,
  maintenant: 1798027200, mots: ['active', 'local'], lieux: [['FRA', 'France']],
  champs: ['mountpoint', 'identifier', 'state', 'origin', 'lat', 'lon', 'clients_now', 'live', 'pays'],
  lignes: Array.from({ length: 10000 }, (_, i) =>
    [code(i + 1), code(i + 1), 0, 1, 45 + Math.floor(i / 100) / 25, 0.5 + (i % 100) / 25, 0, 1, 0])
}));
const donnees = {
  'bases-compact': compact, monitoring: [], users: [], 'bases-motion': { items: [], thresholds: {} },
  'bases-absentes': { items: [] }
};

async function ouvrirEtChoisir(p, url, largeur, langue, cache) {
  const libelle = (langue === 'fr' ? 'Choisir ' : 'Pick ') + cible;
  const bouton = langue === 'fr' ? 'Appliquer à la sélection (1)' : 'Apply to the selection (1)';
  await p.goto(url + '/vigie/bases.html', { waitUntil: 'commit' });
  await p.locator('#bq').fill(cible);
  const choix = p.getByRole('checkbox', { name: libelle, exact: true });
  if (largeur === 390) await choix.tap(); else await choix.click();
  assert(await choix.isChecked());
  assert(await p.getByRole('button', { name: bouton, exact: true }).isVisible());
  const mesure = await p.evaluate(() => {
    const js = performance.getEntriesByName(location.origin + '/vigie/bases.js')[0];
    const svg = document.querySelector('main svg[data-zoom]');
    const points = [...svg.querySelectorAll('.mk[data-amas-x]')].reduce((n, e) => n + (Number(e.dataset.amasN) || 1), 0);
    return { ...window.temps, points, cacheJs: js.transferSize === 0 && js.decodedBodySize > 0 };
  });
  assert.equal(mesure.points, 10000);
  assert.equal(mesure.cacheJs, cache === 'chaud', 'état du cache du navigateur');
  assert.equal(mesure.changements, 1);
  assert(mesure.carteMs > 0 && mesure.actionMs >= mesure.carteMs);
  return mesure;
}

local(cle => donnees[cle], async ({ ouvrir, url, version, requetes }) => {
  console.log(JSON.stringify({ version, paires, bases: 10000, cible, octets: compact.length }));
  for (const largeur of [390, 1440]) for (const langue of ['fr', 'en']) {
    const series = { froid: [], chaud: [] };
    for (let i = 1; i <= paires; i++) {
      // Un profil vierge à chaque paire. La deuxième navigation réutilise le cache
      // HTTP du même profil. Les réponses d’API ne sont jamais mises en cache.
      const p = await ouvrir(largeur, langue);
      try {
        await p.addInitScript(mp => {
          window.temps = { changements: 0 };
          document.addEventListener('vigie:rendu', () => {
            if (!temps.carteMs && document.querySelector('main svg[data-zoom]')) temps.carteMs = performance.now();
          });
          document.addEventListener('change', ev => {
            if (ev.target.checked && ev.target.getAttribute('aria-label')?.endsWith(' ' + mp)) {
              temps.changements++;
              temps.actionMs = performance.now();
            }
          });
        }, cible);
        for (const cache of ['froid', 'chaud']) {
          const mesure = await ouvrirEtChoisir(p, url, largeur, langue, cache);
          series[cache].push(mesure.actionMs);
          console.log(JSON.stringify({ largeur, langue, cache, paire: i, ...mesure }));
          if (cache === 'froid') await p.goto('about:blank');
        }
      } finally { await p.close(); }
    }
    for (const [cache, valeurs] of Object.entries(series)) {
      const p95Ms = valeurs.sort((a, b) => a - b)[Math.ceil(0.95 * paires) - 1];
      console.log(JSON.stringify({ largeur, langue, cache, paires, p95Ms, cibleMs: 2000 }));
    }
  }
  assert.equal(requetes.filter(u => u.pathname.endsWith('/bases-compact')).length, paires * 8);
}).catch(e => { console.error(e); process.exitCode = 1; });
