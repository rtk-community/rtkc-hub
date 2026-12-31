// SPDX-License-Identifier: AGPL-3.0-or-later
// Accueil vu par un compte propriétaire : seulement ses bases. Aucune lecture réservée à l'équipe n'est
// demandée, rien n'est donné comme « inconnu » pour cette raison, aucun total de tout le hub n'est écrit et
// les débits du réseau ne sont pas suivis. Un lecteur ne demande pas les appairages (refusés à son rôle) ;
// l'équipe garde tout. Le faux hub répond 403 là où le vrai refuse (role OWNER ou VIEWER).
//   node scripts/test-vigie-accueil-proprietaire.cjs [vigie] [build/gen/vigie]
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
// Refusées à un propriétaire par le hub (sans point de montage pour les trois premières).
const EQUIPE = ['/api/v1/stats/network/concurrent', '/api/v1/stats/availability', '/api/v1/rovers/stats', '/api/v1/stats/network', '/api/v1/caster/settings',
  '/api/v1/host', '/api/v1/host/redundancy', '/api/v1/maintenance/windows', '/api/v1/pairing'];
essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  let ws = 0, role = 'owner';
  await page.routeWebSocket('**/*', () => { ws++; });
  const il = (s) => new Date(Date.now() - s * 1000).toISOString();
  const base = (mp, state, clients) => ({ mountpoint: mp, identifier: 'Essai', state, lat: 47.2, lon: -1.5, country: 'FRA', clients_now: clients, last_seen_at: il(5) });
  api['/api/v1/me'] = (r) => r.fulfill({ json: { id: 7, username: 'essai', role, auth: 'session' } });
  api['/api/v1/bases'] = { items: [base('MIEN1', 'active', 3), base('MIEN2', 'active', 1), base('MIEN3', 'validation', 0)] };
  api['/api/v1/bases-live'] = { caster_up: true, bases_total: 3, bases_live: 1, bases_silent: 2, items: [{ mountpoint: 'MIEN1', live: true, last_seen_at: il(2) },
    { mountpoint: 'MIEN2', live: false, silent_s: 900 }, { mountpoint: 'MIEN3', live: false, silent_s: 900 }] };
  api['/api/v1/bases-extras'] = { items: [] };
  api['/api/v1/alerts'] = [{ id: 1, level: 'warning', source: 'caster', mountpoint: 'MIEN2', message: 'aucune source connectée', opened_at: il(900) }];
  api['/api/v1/watch/bases'] = [];
  api['/api/v1/update-offers'] = { offers: [{ mountpoint: 'MIEN1', proposed_at: il(60), proposed_by: 'équipe', release: { version: '1.0.1' } }] };
  // Totaux de tout le hub : des nombres reconnaissables, qui ne doivent jamais paraître.
  api['/api/v1/overview'] = { bases: { own: 777 }, bases_by_state: { active: 777, validation: 555 }, sessions_open: { client: 888, source: 777 }, alerts_open: { critical: 99 }, alerts_unacked: { warning: 1 },
    qc_monitored: 666, qc_score_avg: 61, traffic_24h: { rx_bytes: 4e12, tx_bytes: 5e12 }, transforms: 444 };
  for (const c of EQUIPE) { api[c] = (r) => r.fulfill({ status: 403, json: { error: 'accès refusé' } }); }
  const texte = async () => (await bloc.locator('main').innerText()).replace(/\s+/g, ' ');
  const demandees = () => lectures.map((x) => x.split('?')[0]);

  for (const [lg, titre, rovers, valider] of [['fr', 'Vos bases qui diffusent : 1 sur 3.', '4 sessions rover ouvertes sur vos bases.', '1 attend la validation de l’équipe du hub.'],
    ['en', 'Your bases broadcasting: 1 out of 3.', '4 open rover sessions on your bases.', '1 is waiting for approval by the hub team.']]) {
    await page.addInitScript((l) => localStorage.setItem('rtkc.lang', l), lg);
    for (const w of [1440, 390]) {
      await page.setViewportSize({ width: w, height: 900 });
      lectures.length = 0;
      await ouvrir('accueil.html');
      await bloc.locator('h1').waitFor();
      const t = await texte(), quoi = lg + ' ' + w + ' px : ';
      assert.equal(await bloc.locator('h1').innerText(), titre, quoi + 'titre');
      if (w > 1000) { await bloc.locator('header').getByText(lg === 'fr' ? /^777 bases sur le hub$/ : /^777 bases on the hub$/).waitFor(); }
      assert(!/reçoivent les corrections|are receiving corrections/.test(t), quoi + 'la connexion ne prouve pas la réception');
      assert(t.includes(rovers) && t.includes(valider), quoi + 'rovers et validation de ses bases ; lu : ' + t.slice(0, 400));
      assert(!/Donnée inconnue|Réessayer|Unknown data|Try again|Retry/.test(t), quoi + 'rien d’« inconnu » faute de droits ; lu : ' + t);
      assert(!/777|555|888|666|444|\b99\b|\bTo\b|\bTB\b/.test(t), quoi + 'aucun total de tout le hub ; lu : ' + t);
      assert(t.includes('MIEN1') && t.includes('1.0.1') && t.includes('MIEN2'), quoi + 'ses offres et ses bases muettes');
      assert.deepEqual(demandees().filter((x) => EQUIPE.includes(x)), [], quoi + 'aucune lecture réservée à l’équipe');
      // Une seule lecture du bilan du hub : celle de la coquille (compteur d’alertes de l’en-tête), pas de la page.
      assert.deepEqual(lectures.filter((x) => x.startsWith('/api/v1/overview')), ['/api/v1/overview?unacked=true'], quoi + 'bilan du hub non lu par la page');
      assert.equal(await bloc.locator('main .g > section').count(), 6, quoi + 'bandeau, carte, zones, alertes, bases muettes, offres');
      assert.equal(await bloc.locator('main a[href="bases-moderation.html"], main [data-direct]').count(), 0, quoi + 'ni modération ni débits du réseau');
    }
  }
  assert.equal(ws, 0, 'les débits de tout le réseau ne sont pas suivis');
  await page.addInitScript(() => localStorage.setItem('rtkc.lang', 'fr'));
  // Le bouton du panneau Alertes mène toujours aux alertes.
  await page.setViewportSize({ width: 1440, height: 900 });
  await ouvrir('accueil.html');
  await bloc.getByRole('button', { name: /Toutes les alertes|Voir toutes/ }).click();
  await page.waitForURL(/alertes\.html/);

  // Lecteur : tout, sauf les appairages. Opérateur : tout.
  const permis = { '/api/v1/pairing': { requests: [{ state: 'pending', proposed: ['NOUV'], name: 'Station', created_at: il(60) }] } };
  for (const c of EQUIPE) { api[c] = permis[c] || {}; }
  for (role of ['viewer', 'operator']) {
    lectures.length = 0; ws = 0;
    await ouvrir('accueil.html');
    await bloc.locator('main .g > section').first().waitFor();
    assert.deepEqual(EQUIPE.filter((x) => !demandees().includes(x)), role === 'viewer' ? ['/api/v1/pairing'] : [], role + ' : lectures du réseau');
    assert.equal(/Station/.test(await texte()) && /NOUV/.test(await texte()), role === 'operator', role + ' : appairages à qui peut y répondre');
    assert.equal(ws, 1, role + ' : débits du réseau suivis');
    await bloc.locator('header').getByText(/^777 bases$/).waitFor();
  }
  // Panneau « Appairages » : son bouton mène aux appairages, même quand la liste des muettes a le sien.
  const beaucoup = Array.from({ length: 60 }, (_, i) => 'M' + i);
  api['/api/v1/bases'] = { items: beaucoup.map((mp) => base(mp, 'active', 0)) };
  api['/api/v1/bases-live'] = { caster_up: true, bases_total: 60, bases_live: 0, bases_silent: 60, items: beaucoup.map((mountpoint) => ({ mountpoint, live: false, silent_s: 900 })) };
  await ouvrir('accueil.html');
  await bloc.getByRole('button', { name: /^Voir les demandes/ }).click();
  await page.waitForURL(/appairages\.html/);
  await ouvrir('accueil.html');
  const suite = bloc.getByRole('link', { name: 'Voir les 60 bases muettes', exact: true });
  await suite.focus();
  await suite.press('Enter');
  await page.waitForURL(/bases\.html\?zone=monde&diffusion=muette$/);
  await bloc.locator('.base-filtres [aria-label="État"] [aria-current="true"]').getByText('60', { exact: true }).waitFor();
  await bloc.locator('.base-liste').getByRole('heading', { name: 'Liste des bases · Monde' }).waitFor();
  console.log('accueil d’un propriétaire (fr, en ; 1440 et 390 px), d’un lecteur et d’un opérateur : OK');
}).catch((e) => { console.error(e); process.exitCode = 1; });
