// SPDX-License-Identifier: AGPL-3.0-or-later
// Scénarios de la fiche rover, sans navigateur ni réponse réseau.
'use strict';
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');
const { test } = require('node:test');
const vm = require('node:vm');

const dossier = process.argv[2] || join(__dirname, '../c/rtkc-hub/vigie');
const debut = Date.parse('2026-12-01T10:00:00Z');
const at = m => new Date(debut + m * 60000).toISOString();
const point = (m, mountpoint) => ({ at: at(m), mountpoint });

async function fiche(lg, choix, track, session = {}) {
  const reponse = {
    session: { kind: 'client', requested: 'NEAR4', served: 'BASE_B', ...session },
    track,
    virtual_choice: choix
  };
  let page;
  const vide = () => null;
  const doc = { addEventListener() {}, querySelector: vide, querySelectorAll: () => [] };
  const ctx = vm.createContext({
    document: doc, window: { addEventListener() {}, innerWidth: lg === 'fr' ? 390 : 1440 },
    Vigie: { page: p => { page = p; } },
    location: { hash: '#9' }
  });
  for (const nom of ['rovers-commun.js', 'rovers.js']) {
    vm.runInContext(readFileSync(join(dossier, nom), 'utf8'), ctx, { filename: nom });
  }
  const opts = { langue: () => lg, rendre() {}, api: async url => {
    assert.equal(url, '/api/v1/rovers/9');
    return reponse;
  } };
  page.brancher(doc, {}, opts);
  await new Promise(resolve => setImmediate(resolve));
  return page.contenu(lg, { liste: [], mouv: null, regles: null }, opts)
    .split('id="fiche"')[1].split('</section>')[0];
}

test('premier choix et bascule avec motif dans les deux langues', async () => {
  const premier = { base: 'BASE_C', served_by: 'base', switches: 0, choice_time: at(1), last_reason: null };
  const bascule = { ...premier, switches: 2, choice_time: at(3), last_reason: 'base_plus_proche' };
  const fr = await fiche('fr', premier, []);
  assert.match(fr, /Premier choix\. La base admissible la plus proche.*Bascules comptées par le caster.*>0<\/span>/s);
  assert.match(fr, /BASE_C/);
  const en = await fiche('en', bascule, []);
  assert.match(en, /A sufficiently closer base became preferable.*Switches counted by the caster.*>2<\/span>/s);
  assert.doesNotMatch(en, /First selection/);
});

test('sans liaison et sans motif connu, la fiche conserve l’incertitude', async () => {
  const aucune = await fiche('fr', { served_by: 'none', switches: 0, at: at(2), choice_time: null, last_reason: null }, []);
  assert.match(aucune, /Aucune source.*n’a encore annoncé aucune source.*Relevé du caster/s);
  assert.doesNotMatch(aucune, /Base servie.*BASE_B/s);
  const inconnu = await fiche('en', { served_by: 'base', base: 'BASE_B', switches: 1, choice_time: at(2), last_reason: 'future_reason' }, []);
  assert.match(inconnu, /The caster did not report a reason/);
  assert.doesNotMatch(inconnu, /future_reason/);
  const manquant = await fiche('fr', null, [], { served: 'NEAR4' });
  assert.match(manquant, /Source inconnue.*Relevé de la session indisponible.*Aucune source exploitable/s);
});

test('trace triée, retour A après B, trous, observations contradictoires au même instant', async () => {
  const html = await fiche('en', null, [
    point(3, 'A'), point(12, 'A'), point(1, 'A'), point(2, 'B'), point(4, 'A'),
    point(5, 'DUP1'), point(5, 'DUP2'), point(6, 'A'), point(13, null),
    point(14, 'NEAR4'), point(15, 'C<&'), { at: 'invalid', mountpoint: 'DATE_INVALIDE' }
  ]);
  assert.match(html, /Observed sources, 24 hours/);
  const trace = html.slice(html.indexOf('Observed sources, 24 hours'));
  assert.doesNotMatch(trace, /DUP1|DUP2|DATE_INVALIDE|NEAR4|C<&/);
  assert.match(trace, /C&lt;&amp; · after a gap.*A · after a gap.*A · after a gap.*>A<\/span>.*>B<\/span>.*>A<\/span>/s);
  assert.match(trace, /Changes between samples may be missing/);
});

test('les chemins du VBS ne sont pas publiés dans la fiche et la trace', async () => {
  const mv = '46.000000/4.840000/147.0?c=3.1';
  const html = await fiche('fr', { served_by: 'vbs', switches: 1, choice_time: at(1), last_reason: 'vbs' },
    [point(1, mv), point(2, '46.600000/4.100000/147.0?c=3.1')], { served: mv });
  assert.match(html, /Liaison VBS.*permettait de passer au VBS/s);
  assert.equal((html.match(/>VBS<\/span>/g) || []).length, 1);
  assert.doesNotMatch(html, /46\.000000|46\.600000|4\.840000/);
});
