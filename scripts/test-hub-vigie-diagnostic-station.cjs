// SPDX-License-Identifier: AGPL-3.0-or-later
// node --test scripts/test-hub-vigie-diagnostic-station.cjs
// Exerce la page et son gestionnaire de clic sans serveur, réseau, jeton réel ni dépendance.
const test = require('node:test');
const assert = require('node:assert/strict');
const vm = require('node:vm');
const fs = require('node:fs');
const path = require('node:path');
const script = new vm.Script(fs.readFileSync(path.join(__dirname, '../c/rtkc-hub/vigie/acces-stations.js'), 'utf8'));
const now = Date.parse('2026-01-02T00:00:00Z');
const at = s => new Date(now + 1000 * s).toISOString();
const mp = 'BASE_TEST', prefix = '/api/v1/bases/' + mp;
const token = (values = {}) => ({ token_id: 'ID_PRIVE', expires_at: null, revoked_at: null,
  rotated_to: null, last_used_at: at(-60), scopes: ['telemetry:write'], ...values });
const receiver = (values = {}) => ({ mountpoint: mp, serial: 'SERIE_PRIVEE', telemetry_at: at(-20),
  switches_last_hour: 2, last_byte_age_s: 0.1, ...values });

async function page(options = {}) {
  const calls = [], zone = {}, dlg = { isConnected: true, querySelector: () => zone };
  const location = { hash: '#' + mp, hostname: 'hote.local' };
  let definition, click, popup;
  const VR = {
    L: (lg, fr, en) => lg === 'en' ? en : fr, esc: s => String(s).replace(/</g, '&lt;'),
    ouvrir: h => { popup = h; return dlg; }, dernierSeul: f => f,
    card: (i, t, m, c) => t + c, btn: (t, i, p, a) => t + a, kv: (k, v) => k + v,
    msg: (k, v) => v, pill: (k, v) => v, pageHead: t => t, vide: (i, t) => t, videInconnu: t => t,
    depuis: () => '', recent: () => '', champ: () => '', rattacher() {}, surFermeture() {}
  };
  const lg = options.lang || 'fr';
  script.runInNewContext({ VR, Vigie: { page: p => { definition = p; }, Muet: class {} },
    location, window: { addEventListener() {} }, Date: class extends Date { static now() { return now; } } });
  const replies = {
    '/api/v1/me': { role: options.role || 'operator' },
    '/api/v1/bases?limit=2000': { items: [] }, '/api/v1/vpn': {}, '/api/v1/meta': {},
    '/api/v1/station-ca': { enabled: true, server_not_after: at(60 * 86400), ca_pem: 'PEM_PRIVE' },
    [prefix + '/station-tokens']: { mountpoint: mp, tokens: options.tokens || [token()] },
    [prefix + '/receivers']: { mountpoint: mp, grouped_by: 'pairing', receivers: options.receivers || [receiver()] },
    '/api/v1/bases-live': { caster_up: true, items: [{ mountpoint: mp, live: true }] }
  };
  async function api(url, opts) {
    calls.push([url, opts]);
    const r = replies[url];
    if (r instanceof Error) throw r;
    return r;
  }
  const data = await definition.charger(api);
  const html = definition.contenu(lg, data);
  const main = { querySelectorAll: () => [], querySelector: () => null, contains: () => true,
    addEventListener: (name, f) => { if (name === 'click') click = f; } };
  definition.brancher(main, data, { langue: () => lg, api });
  const initial = calls.splice(0);
  Object.assign(replies, options.overrides);
  async function run(afterClick) {
    const el = { getAttribute: name => name === 'data-as' ? 'diagnostic' : null };
    click({ target: { closest: () => el }, preventDefault() {} });
    if (afterClick) afterClick(location, dlg);
    await new Promise(resolve => setImmediate(resolve));
    assert.ok(calls.every(([, opts]) => opts === undefined));
    const report = zone.innerHTML && JSON.parse(zone.innerHTML.match(/<pre[^>]*>([^<]*)<\/pre>/)[1]);
    return { report, body: zone.innerHTML || zone.textContent, popup, urls: calls.map(c => c[0]) };
  }
  return { initial, html, run };
}
async function inspect(opts) { return (await page(opts)).run(); }

test('lecture sur demande, bornée à quatre GET, rapport sans données brutes', async () => {
  const p = await page({ role: 'admin', receivers: [receiver({ active_kind: 'TEXTE_PRIVE', inputs: '192.0.2.3' })] });
  assert.match(p.html, /data-as="diagnostic"/);
  assert.ok(!p.initial.some(([u]) => /receivers|bases-live/.test(u)));
  const { report: r, body, urls } = await p.run();
  assert.deepEqual(urls, [prefix + '/station-tokens', prefix + '/receivers', '/api/v1/bases-live', '/api/v1/station-ca']);
  assert.deepEqual(r, { groupe: 'apparie', https: 'valide', acces: 'disponible', usage: 'recent', rotation: 'aucune',
    telemetrie_autorisee: 'oui', mise_a_jour: 'non', telemetrie: 'recent', entree: 'recente', changements: 'plusieurs',
    source: 'visible', rover: 'non_mesure' });
  assert.doesNotMatch(body, /BASE_TEST|PRIVE|192\.0\.2|hote\.local|2026-/);
  assert.doesNotMatch(body, /data-as=|data-coupure/);
});
test('aucune lecture supplémentaire pour un propriétaire', async () => {
  const p = await page({ role: 'owner' });
  assert.doesNotMatch(p.html, /data-as="diagnostic"/);
  assert.deepEqual(p.initial, [['/api/v1/me', undefined]]);
  assert.deepEqual((await p.run()).urls, []);
});
test('droits relus avant les récepteurs, erreur et changement de base sans divulgation', async () => {
  for (const val of [new Error('PRIVE'), { mountpoint: 'AUTRE', tokens: [] }]) {
    const a = await inspect({ overrides: { [prefix + '/station-tokens']: val } });
    assert.deepEqual(a.urls, [prefix + '/station-tokens']);
    assert.match(a.body, /indisponible/);
    assert.doesNotMatch(a.body, /PRIVE/);
  }
  for (const change of [(l) => { l.hash = '#AUTRE'; }, (_, d) => { d.isConnected = false; }]) {
    assert.equal((await (await page()).run(change)).report, undefined);
  }
});
test('aucune confusion avec un autre récepteur du groupe, doublons ambigus', async () => {
  const other = receiver({ mountpoint: 'AUTRE' });
  const a = await inspect({ receivers: [other, receiver({ telemetry_at: at(-181) })] });
  assert.equal(a.report.telemetrie, 'ancien');
  assert.equal(a.report.entree, 'inconnu');
  assert.equal(a.report.changements, 'inconnu');
  for (const receivers of [[other], [receiver(), receiver()]]) {
    assert.equal((await inspect({ receivers })).report.telemetrie, 'inconnu');
  }
});
test('horloges, âge limite et valeurs de capteur absentes ou invalides', async () => {
  for (const [t, result] of [[at(-180), 'recent'], [at(2), 'recent'], [at(3), 'horloge'], [null, 'absent'], ['x', 'inconnu']]) {
    const a = await inspect({ receivers: [receiver({ telemetry_at: t, last_byte_age_s: -1, switches_last_hour: '2' })] });
    assert.equal(a.report.telemetrie, result);
    assert.equal(a.report.entree, 'inconnu');
    assert.equal(a.report.changements, 'inconnu');
  }
});
test('source muette, causes à vérifier différentes selon la dernière trame', async () => {
  const overrides = { '/api/v1/bases-live': { caster_up: true, items: [{ mountpoint: mp, live: false }] } };
  assert.match((await inspect({ overrides })).body, /sortie NTRIP/);
  const a = await inspect({ receivers: [receiver({ last_byte_age_s: 30 })], overrides });
  assert.match(a.body, /alimentation/);
  assert.equal(a.report.source, 'muette');
});
test('caster indisponible ou réponse partielle, aucun faux silence', async () => {
  for (const v of [new Error('PRIVE'), { caster_up: false, items: [{ mountpoint: mp, live: false }] },
    { caster_up: true, items: [{ mountpoint: 'AUTRE', live: true }] }]) {
    const a = await inspect({ overrides: { '/api/v1/bases-live': v, [prefix + '/receivers']: new Error('PRIVE') } });
    assert.equal(a.report.source, 'inconnu');
    assert.equal(a.report.telemetrie, 'inconnu');
    assert.equal(a.report.acces, 'disponible');
    assert.doesNotMatch(a.body, /PRIVE/);
  }
});
test('expiration exacte, révocation, droits sensibles et certificat', async () => {
  const a = await inspect({ tokens: [token({ expires_at: at(0) }), token({ revoked_at: at(-10) })],
    overrides: { '/api/v1/station-ca': { enabled: true, server_not_after: at(0) } } });
  assert.equal(a.report.acces, 'aucun');
  assert.equal(a.report.telemetrie_autorisee, 'non');
  assert.equal(a.report.https, 'expire');
  assert.equal(a.report.usage, 'sans_objet');
  const b = await inspect({ lang: 'en', tokens: [token({ scopes: ['receiver:update'], expires_at: at(604800) })] });
  assert.equal(b.report.acces, 'proche');
  assert.equal(b.report.mise_a_jour, 'oui');
  assert.match(b.body, /≤ 7 days/);
  assert.equal((await inspect({ tokens: [token({ expires_at: 'malformé' })] })).report.acces, 'inconnu');
});
test('rotation, seul le successeur exact peut confirmer un usage récent', async () => {
  const old = token({ rotated_to: 'NOUVEAU', expires_at: at(300), scopes: ['receiver:update'] });
  const a = await inspect({ tokens: [old] });
  assert.equal(a.report.acces, 'sursis');
  assert.equal(a.report.mise_a_jour, 'oui');
  for (const [date, want] of [[null, 'a_verifier'], [at(-181), 'a_verifier'], [at(-60), 'observee']]) {
    const b = await inspect({ tokens: [old, token({ token_id: 'AUTRE' }), token({ token_id: 'NOUVEAU', last_used_at: date })] });
    assert.equal(b.report.rotation, want);
    assert.doesNotMatch(b.body, /NOUVEAU|AUTRE|ID_PRIVE/);
  }
});
