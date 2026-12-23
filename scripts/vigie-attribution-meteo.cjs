// SPDX-License-Identifier: AGPL-3.0-or-later
// Contrôle commun de la mention d'origine des valeurs Open-Meteo dans l'interface Vigie, employé par
// chaque essai d'une page qui peut montrer une valeur météo :
//   - là où une valeur est montrée : les DEUX liens (Open-Meteo et la licence CC BY 4.0), le texte exact
//     « Weather data by Open-Meteo.com », et la mention de modification quand elle s'applique ;
//   - là où aucune valeur n'est montrée : aucun bloc de mention, aucun lien vers ces deux adresses.
// `zone` est un localisateur Playwright (la page, un panneau, une fiche).
'use strict';
const assert = require('assert');

const SOURCE = 'https://open-meteo.com/';
const LICENCE = 'https://creativecommons.org/licenses/by/4.0/';
const TEXTE = 'Weather data by Open-Meteo.com';

async function liens(zone) {
  return zone.locator('a').evaluateAll((as) => as.map((a) => ({ href: a.getAttribute('href'), texte: a.textContent.trim(), rel: a.getAttribute('rel') || '',
    bloc: !!a.closest('[data-attribution-meteo]') })));
}

// Une valeur est montrée dans `zone` : le bloc est là, complet. `modification` : mention attendue
// (« pression modifiée par le hub… »), ou null quand la valeur est brute.
async function presente(zone, quoi, modification) {
  const blocs = zone.locator('[data-attribution-meteo]');
  assert.equal(await blocs.count(), 1, quoi + ' : un bloc de mention, un seul');
  const texte = (await blocs.first().innerText()).replace(/\s+/g, ' ');
  const ls = (await liens(zone)).filter((l) => l.bloc);
  const source = ls.filter((l) => l.href === SOURCE), licence = ls.filter((l) => l.href === LICENCE);
  assert.equal(source.length, 1, quoi + ' : un lien vers ' + SOURCE);
  assert.equal(licence.length, 1, quoi + ' : un lien vers ' + LICENCE);
  assert.equal(source[0].texte, TEXTE, quoi + ' : texte du lien de la source');
  assert.equal(licence[0].texte, 'CC BY 4.0', quoi + ' : texte du lien de la licence');
  for (const l of ls) assert.match(l.rel, /noopener/, quoi + ' : lien ouvert sans donner la main à l\'autre site');
  assert.match(texte, /11 km/, quoi + ' : la mention dit que la valeur vaut pour une case d\'environ 11 km');
  if (modification) assert.ok(texte.includes(modification), quoi + ' : mention de modification « ' + modification + ' »');
  else assert.doesNotMatch(texte, /modifiée par le hub|calculé par le hub|modified by the hub|computed by the hub/, quoi + ' : aucune mention de modification pour une valeur brute');
}

// Aucune valeur n'est montrée dans `zone` : pas de bloc, pas de lien vers la source ni vers la licence.
async function absente(zone, quoi) {
  assert.equal(await zone.locator('[data-attribution-meteo]').count(), 0, quoi + ' : aucun bloc de mention sans valeur montrée');
  const ls = (await liens(zone)).filter((l) => l.href === SOURCE || l.href === LICENCE);
  assert.deepEqual(ls, [], quoi + ' : aucun lien vers la source ni vers la licence sans valeur montrée');
}

module.exports = { presente, absente, SOURCE, LICENCE, TEXTE };
