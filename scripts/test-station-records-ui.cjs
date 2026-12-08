// Logique de la page Archives dans un DOM minimal ; aucun navigateur ni serveur réel.
const fs = require('node:fs');
const vm = require('node:vm');
const assert = require('node:assert/strict');
const path = require('node:path');
const source = fs.readFileSync(path.join(__dirname, '../crates/station-core/src/ui/records.js'), 'utf8');

async function main() {
  let init, tick, reply;
  const root = { innerHTML: '', querySelectorAll: () => [], contains: () => false };
  const context = vm.createContext({
    document: { readyState: 'loading', activeElement: null,
      getElementById: () => root, createElement: () => ({}), head: {appendChild() {}},
      addEventListener: (_, fn) => { init = fn; } },
    window: {}, URLSearchParams, setInterval: (fn) => { tick = fn; },
    fetch: async url => url === 'api/status'
      ? { json: async () => ({action_auth: 'code'}) }
      : { ok: reply.status === 200, status: reply.status, json: async () => reply.body },
  });
  vm.runInContext(source, context);
  reply = {status: 500, body: {error: 'liste indisponible'}};
  init();
  await new Promise(setImmediate);
  assert.match(root.innerHTML, /liste indisponible/);
  assert.doesNotMatch(root.innerHTML, /Aucun enregistrement déclaré/);
  const recordings = [{pipeline: 'test', index: 0, kind: 'rinex', dir: 'archive', size: 1, keep_days: 7,
    days: [{day: '20261107', size: 1, files: [{name: 'sample_MO.rnx', size: 1}]}]}];
  reply = {status: 200, body: {recordings, partial: true}};
  await tick();
  assert.match(root.innerHTML, /Liste partielle/);
  assert.match(root.innerHTML, /<button class="danger" disabled data-del="test\|0\|20261107">/);
  reply = {status: 429, body: {error: 'une liste est déjà en cours'}};
  await tick();
  assert.match(root.innerHTML, /Dernière liste conservée/);
  assert.match(root.innerHTML, /2026-11-07/);
  assert.match(root.innerHTML, /<button class="danger" disabled/);
  reply = {status: 200, body: {recordings, partial: false}};
  await tick();
  assert.doesNotMatch(root.innerHTML, /Liste partielle|Dernière liste conservée|class="danger" disabled/);
  reply = {status: 200, body: {recordings: 'invalide'}};
  await tick();
  assert.match(root.innerHTML, /réponse d&#39;archives invalide/);
  assert.match(root.innerHTML, /2026-11-07/);
  // Heures manquantes d'un RINEX horaire : signalées entre la première et la dernière heure
  // enregistrées (le début et la fin d'un enregistrement ne sont pas des trous).
  const hourly = (doy, hours) => hours.map(h => ({name: `MABA00FRA_R_2026${doy}${String(h).padStart(2, '0')}00_01H_01S_MO.rnx.gz`, size: 1}));
  const all = [...Array(24).keys()];
  reply = {status: 200, body: {partial: false, recordings: [{pipeline: 'x5', index: 0, kind: 'rinex', dir: 'archive', size: 1, keep_days: 7,
    days: [{day: '20261112', size: 1, files: hourly('316', [0, 1, 2])},
           {day: '20261111', size: 1, files: hourly('315', all.filter(h => h < 4 || h > 6 && h !== 20))}]}]}};
  await tick();
  assert.match(root.innerHTML, /4 h manquantes : 04:00–07:00, 20:00–21:00 UTC/);
  assert.equal((root.innerHTML.match(/h manquante/g) || []).length, 1);
  // Sélection multiple : la case « Tout sélectionner » est là ; le bouton de suppression de la
  // sélection n'apparaît qu'une fois un jour coché.
  assert.match(root.innerHTML, /data-all="x5\|0"/);
  assert.match(root.innerHTML, /data-sel="x5\|0\|20261111"/);
  assert.doesNotMatch(root.innerHTML, /data-delsel/);
  console.log('PASS : erreur initiale, liste partielle, refus avec conservation, reprise complète, schéma invalide, heures manquantes, sélection');
  console.log('LIMIT : DOM minimal, pas de qualification visuelle navigateur');
}
main().catch(error => { console.error(error); process.exitCode = 1; });
