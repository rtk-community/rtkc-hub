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
  return { initial, html };
}
for (const role of ['admin','operator']) {
  test(role + ' : un seul trajet accessible depuis les accès Station', async () => {
    const d = await page({role});
    assert.match(d.html, /Voir où la chaîne est coupée/);
    assert.match(d.html, /base.html#BASE_TEST/);
    assert.doesNotMatch(d.html, /data-as="diagnostic"|Lire le diagnostic|ID_PRIVE.*PEM_PRIVE/);
    assert.ok(!d.initial.some(([url]) => /receivers|bases-live/.test(url)));
  });
}
test('aucune lecture supplémentaire pour la traduction anglaise',async () => {
  const d=await page({lang:'en'});
  assert.match(d.html,/View the correction path/);
  assert.doesNotMatch(d.html,/Read diagnostics/);
});
