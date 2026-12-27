// SPDX-License-Identifier: AGPL-3.0-or-later
const { test } = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const script = new vm.Script(fs.readFileSync(path.join(__dirname, '../c/rtkc-hub/vigie/continuite-station.js'), 'utf8'));
const at = seconds => new Date(Date.UTC(2026, 11, 20, 10, 0, seconds)).toISOString();
const live = { caster_up: true, items: [{ mountpoint: 'A', live: true }] };

function exemple() {
  const voie = { at: at(-3), etat: 'ok', stable: 65, recues: 50, comparees: 50, pertes: 0 };
  return { mountpoint: 'A', operator: true, at: at(0), busy: false, confirmed: at(-600),
    pairing: { state: 'done', created_at: at(-1000), updated_at: at(-990) },
    first_telemetry: at(-970), first_rover: at(-960), first_source: at(-965), last_use: at(-30),
    samples: [0, 1, 2, 3].map(i => ({ at: at(-i * 60), temp: 55, disk: 10, frame: 1, uptime: 600 - i * 60,
      crc: 0, errors: 0, refus: 0, retries: 0, dropped: 0 })),
    witness: { principal: voie, secours: { ...voie } },
    history: [{ at: at(-50), canal: 'acces', code: 'station_token_rotated' }],
    months: [{ periode: '2026-12-01', observe: 100, bon: 95, total: 200, comparees: 75, pertes: 2, recues: 120 }] };
}
function environnement() {
  const nodes = [], timers = new Map(), window = { addEventListener() {}, removeEventListener() {} };
  function element(tag) {
    const obj = { tag, style: {}, isConnected: true, events: {}, appendChild() {}, replaceChildren() {},
      setAttribute() {}, closest: () => document.body, addEventListener(n, f) { this.events[n] = f; },
      showModal() { this.open = true; }, close() { this.open = false; this.events.close(); },
      remove() { this.isConnected = false; } };
    nodes.push(obj);
    return obj;
  }
  const document = { body: element('body'), createElement: element };
  const location = { href: 'file:///local#A' };
  let instant = 0;
  class Horloge extends Date { static now() { return instant; } }
  script.runInNewContext({ window, document, location, Date: Horloge,
    setTimeout(f, ms) { timers.set(f, ms); return f; }, clearTimeout(f) { timers.delete(f); } });
  const v = window.VigieContinuite;
  const texte = () => nodes.map(n => n.textContent || '').join(' ');
  const cliquer = api => {
    const b = element('trajet');
    v.brancher({ querySelector: () => b }, 'A', api, 'fr', true, live);
  };
  function avancer(ms) {
    instant += ms;
    for (const [f, delai] of [...timers]) {
      if (ms < delai) { timers.set(f, delai - ms); continue; }
      timers.delete(f);
      f();
    }
  }
  return { v, timers, nodes, texte, cliquer, document, location, avancer };
}

test('source visible et témoin absent ou périmé, aucune conclusion de réception', () => {
  const { v } = environnement(), d = exemple();
  for (const t of [-16, 3]) {
    d.witness.principal.at = at(t);
    const r = v.analyser(d, live, true);
    assert.equal(r.source, true);
    assert.equal(r.principal, null);
    assert.ok(r.freins.includes('principal'));
  }
  d.witness = null;
  assert.equal(v.analyser(d, live, true).principal, null);
});
test('flux figé et chronologie de mise en service visibles malgré une source vivante', () => {
  const { v, texte, document } = environnement(), d = exemple();
  d.witness.principal.etat = 'fige';
  v.afficher(document.body, d, live, 'fr', true);
  for (const label of ['Flux figé', 'Visible', 'Confirmation Station', 'Première correction', '95 %', '50 %', 'Rotation d’accès']) {
    assert.ok(texte().includes(label), label);
  }
});
test('pas de données d’intervention dans la synthèse propriétaire', () => {
  const { v, texte, document } = environnement();
  v.afficher(document.body, exemple(), live, 'fr', false);
  assert.doesNotMatch(texte(), /Rotation|secours|maintenance|abandonnés/);
  assert.match(texte(), /Première correction/);
});
test('séries croissantes, erreurs récentes et réinitialisation des compteurs', () => {
  const { v } = environnement(), d = exemple();
  d.samples.forEach((s, i) => Object.assign(s, { temp: 82 - i * 2, disk: 90 - i, load: 3 - i, crc: 5 - i, refus: 3 - i }));
  const r = v.analyser(d, live, true);
  assert.deepEqual([...r.evolution], ['temp', 'disk', 'load']);
  assert.equal(r.deltas.crc, 1);
  assert.equal(r.deltas.refus, 1);
  assert.ok(r.freins.includes('station'));
  d.samples[0].uptime = 1;
  const apres = v.analyser(d, live, true);
  assert.equal(apres.evolution.length, 0);
  assert.equal(apres.deltas.crc, undefined);
  d.samples[0].at = at(-181);
  assert.equal(v.analyser(d, live, true).mesure, null);
});
test('conditions de maintenance indépendantes et refus si un témoin manque', () => {
  const { v } = environnement(), d = exemple();
  assert.equal(v.analyser(d, live, true).freins.length, 0);
  d.witness.secours.stable = 59;
  d.confirmed = null;
  d.busy = true;
  const r = v.analyser(d, { caster_up: false }, true);
  assert.deepEqual([...r.freins], ['source', 'busy', 'version', 'secours']);
  assert.equal(r.source, null);
});
test('maintenance bloquée si la mesure native est en panne, périmée ou trop courte', () => {
  const { v } = environnement(), d = exemple();
  for (const cas of [{ etat: 'fige' }, { at: at(-26) }, { stable: 59 }, { recues: 0 }]) {
    d.witness.hub = { ...d.witness.principal, ...cas };
    assert.ok(v.analyser(d, live, true).freins.includes('principal'));
  }
});
test('maintenance à vérifier si les compteurs manquent ou si un refus survient', () => {
  const { v } = environnement(), d = exemple();
  for (const valeur of [null, 1]) {
    d.samples[0].refus = valeur;
    assert.ok(v.analyser(d, live, true).freins.includes('station'));
  }
});
test('une seule lecture du suivi, arrêt du rafraîchissement et détails fermés', async () => {
  const e = environnement(), urls = [];
  e.cliquer(async (...args) => { urls.push(args); return urls.length === 1 ? exemple() : live; });
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(urls, [['/api/v1/bases/A/receivers?continuity=true']]);
  assert.deepEqual([...e.timers.values()].sort(), [10000, 12000]);
  assert.equal(e.nodes.find(x => x.tag === 'details').open, false);
  e.nodes.find(x => x.tag === 'trajet').arreterSuivi();
  assert.equal(e.timers.size, 0);
});
test('aucun voyant vert prolongé par un rafraîchissement tardif', async () => {
  const e = environnement(), d = exemple();
  d.witness = { hub: { at: at(-24), etat: 'ok', recues: 100 } };
  e.cliquer(async () => d);
  await new Promise(resolve => setImmediate(resolve));
  assert.ok([...e.timers.values()].includes(1000));
  e.avancer(1000);
  assert.match(e.texte(), /Réception inconnue/);
  assert.equal(e.v.analyser(d, live, true, 1000).principal, null);
});
test('la source est relue sur une fiche qui reste ouverte', async () => {
  const e = environnement(), urls = [];
  e.cliquer(async url => {
    urls.push(url);
    return url.includes('bases-live') ? { caster_up: true, items: [{ mountpoint: 'A', live: false }] } : exemple();
  });
  await new Promise(resolve => setImmediate(resolve));
  e.avancer(10000);
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(urls[2], '/api/v1/bases-live?mountpoints=A');
  assert.match(e.texte(), /sans y diffuser/);
});
test('les deux bilans restent lisibles et distincts dans les deux langues', () => {
  for (const lg of ['fr', 'en']) {
    const { document, v, texte } = environnement(), d = exemple();
    d.origine_mois = 'hub';
    d.months_external = d.months;
    d.months = [{ ...d.months[0], recues: 987, lacunes: 7 }];
    d.witness.hub = { ...d.witness.principal, etat: 'ok' };
    d.witness.principal.etat = 'fige';
    v.afficher(document.body, d, live, lg, true);
    assert.match(texte(), /987 · 7/);
    assert.match(texte(), /120 · 2 \/ 75/);
    assert.match(texte(), lg === 'en' ? /external monitor link/ : /liaison du témoin externe/);
    assert.doesNotMatch(texte(), /quatre étapes sont opérationnelles|four stages are operational/);
  }
});
test('identité, rôle et extension facultative contrôlés avant la vue caster', async () => {
  for (const reply of [{ ...exemple(), mountpoint: 'B' }, { ...exemple(), operator: false }, { installed: false }]) {
    const e = environnement();
    let appels = 0;
    e.cliquer(async () => { appels++; return reply; });
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(appels, 1);
    assert.doesNotMatch(e.texte(), /Rotation|Première correction/);
  }
});
