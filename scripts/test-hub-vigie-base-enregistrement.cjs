// SPDX-License-Identifier: AGPL-3.0-or-later
// Enregistrement de la Station sur la fiche du Hub, sans réseau extérieur.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};

function donneesFausses(etat) {
  const B = '/api/v1/bases/TEST';
  return {
    '/api/v1/me': () => ({ id: etat.role === 'owner' ? 2 : 1, username: 'essai', role: etat.role, auth: 'session' }),
    '/api/v1/branding/name': { name: 'Essai' }, '/api/v1/branding': { tagline: '' }, '/api/v1/demo/settings': { enabled: false },
    '/api/v1/overview': { bases: {}, alerts_open: {}, alerts_unacked: {} }, '/api/v1/bases': { items: [{ mountpoint: 'TEST', state: 'active' }] },
    [B]: { mountpoint: 'TEST', identifier: 'Essai Nantes', state: 'active', origin: 'local', owner_id: 2, created_at: '2025-03-01T10:00:00Z', clients_now: 0,
      qc_enabled: true, lat: 47.2, lon: -1.55, ref_x: 4343000.1, ref_y: -117000.2, ref_z: 4655000.3, arp_height_m: 1.5 },
    [B + '/receivers']: () => ({ mountpoint: 'TEST', operator: ['operator', 'admin'].includes(etat.role),
      at: new Date().toISOString(), samples: [], receivers: [{ slot: 1, mountpoint: 'TEST', pipeline: 'principal', model: 'Récepteur A', state: 'active' }] }),
    [B + '/events']: { events: [], journal_enabled: true }, [B + '/receiver']: { orders: [] }, [B + '/update-offers']: { offers: [] },
    '/api/v1/bases-live': { caster_up: true, items: [{ mountpoint: 'TEST', live: true }] },
    '/api/v1/bases-extras': { geoid_enabled: false, items: [{ mountpoint: 'TEST', country: { id: 'FRA', name: 'France' }, situation: 'roof' }] },
    '/api/v1/users': [{ id: 1, username: 'essai' }, { id: 2, username: 'dupont' }], '/api/v1/sessions': [], '/api/v1/updates/releases': { releases: [] },
    [B + '/surveys']: { surveys: [] }, [B + '/tropo']: { enabled: false }, '/api/v1/ppp/bases/TEST/adoption': { adoptions: [], generation: 1, min_n_serveur: 3 }
  };
}

(async () => {
  const a = { faux: process.argv.slice(2).map(d => path.resolve(d)) };
  assert.equal(a.faux.length, 2);
  const etat = { role: 'admin' };
  let srv = null, nav = null;
  const erreurs = [];
  try {
    srv = await require('./vigie-bases-faux-hub.cjs').demarrer(a.faux[0], a.faux[1]);
    const HUB = srv.url;
    nav = await chromium.launch(OPTIONS_NAVIGATEUR);
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', serviceWorkers: 'block' });
    const fausses = donneesFausses(etat);
    await ctx.route('**/*', (r) => {
      const req = r.request(), url = new URL(req.url());
      if (url.hostname !== '127.0.0.1') { erreurs.push('sortie refusée : ' + url.hostname); return r.abort(); }
      if (url.pathname.startsWith('/vigie/') || url.pathname === '/geo/monde.json') return r.continue();
      if (req.method() !== 'GET') { erreurs.push('écriture inattendue : ' + req.method() + ' ' + url.pathname); return r.abort(); }
      const f = fausses[url.pathname];
      return r.fulfill(f === undefined ? { status: 404, json: {} } : { json: typeof f === 'function' ? f() : f });
    });
    const p = await ctx.newPage();
    p.setDefaultTimeout(15000);
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) erreurs.push(m.text()); });
    p.on('pageerror', (e) => erreurs.push('erreur de script : ' + e.message));
    const base = fausses['/api/v1/bases/TEST'];
    async function lire(etape, etatRecu, largeur, role = 'admin') {
      etat.role = role;
      base.recording = etatRecu && { observed_at_utc: new Date().toISOString(), stale: false, ...etatRecu };
      await p.setViewportSize({ width: largeur, height: 900 });
      await p.goto('about:blank');
      await p.goto(HUB + '/vigie/base.html#TEST/qualite', { waitUntil: 'networkidle' });
      const bloc = p.locator('[data-enreg-station]');
      if (['reader', 'viewer'].includes(role)) {
        assert.equal(await bloc.count(), 0);
        return;
      }
      assert.equal(await bloc.count(), 1, etape);
      assert(await bloc.evaluate(el => el.scrollWidth <= el.clientWidth + 1 &&
        el.getBoundingClientRect().right <= innerWidth + 1), etape + ' tient en largeur');
      if (process.env.CAPTURE && etape === 'reserve') {
        await bloc.scrollIntoViewIfNeeded();
        await p.screenshot({ path: path.join(process.env.CAPTURE, 'reserve-' + largeur + '.png') });
      }
      return bloc.innerText();
    }

    const pause = { state: 'paused', reason: 'space', free_bytes: 0 };
    for (const largeur of [390, 1440]) {
      const t = await lire('reserve', pause, largeur);
      assert.match(t, /en pause/i);
      assert.match(t, /réserve/i);
      assert.match(t, /0\s+octet/);
    }
    const absent = await lire('absent', { state: 'paused', reason: 'missing' }, 390, 'owner');
    assert.match(absent, /disque absent/i);
    assert.doesNotMatch(absent, /0\s+octet/);
    assert.match(await lire('reprise', { state: 'writing', free_bytes: 2e9 }, 390, 'operator'), /en cours/i);
    assert.match(await lire('un octet', { state: 'writing', free_bytes: 1 }, 390), /1\s+octet\b/);
    assert.match(await lire('arrêt', { state: 'off' }, 390), /désactivé/i);
    assert.match(await lire('attente', { state: 'waiting' }, 390), /attente/i);
    assert.match(await lire('périmé', { state: 'writing', stale: true }, 390), /ancien relevé/i);
    assert.match(await lire('ancienne Station', undefined, 390), /non communiqué/i);
    await lire('lecture', pause, 390, 'reader');
    await lire('lecture seule', pause, 390, 'viewer');
    assert.deepEqual(erreurs, []);
    console.log('Fiche de base, enregistrement de la Station à 390 et 1440 px, OK');
  } finally {
    if (nav) await nav.close();
    if (srv) await srv.fermer();
  }
})().catch((e) => { console.error('ÉCHEC : ' + (e && e.message ? e.message : e)); process.exit(1); });
