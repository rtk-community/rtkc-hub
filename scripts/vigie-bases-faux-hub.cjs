// SPDX-License-Identifier: AGPL-3.0-or-later
// Faux hub pour les essais de la page Vigie « Bases › Liste et carte » (bases.html) dans Chromium :
// sert les fichiers de vigie/ (et pages.js construit), le fond de carte du hub (/geo/monde.json) et
// des réponses d'API fabriquées : 1 502 bases muettes, dont 769 en France (métropole, Corse,
// Guadeloupe, La Réunion) et les autres sur cinq continents. Positions tirées par un générateur
// fixe : les mêmes à chaque essai. Aucune donnée réelle.
//   const faux = require('./vigie-bases-faux-hub.cjs'); const srv = await faux.demarrer(dirVigie, dirGen);
//   srv.url, srv.bases (liste fabriquée), srv.requetes (nombre de lectures d'API), srv.fermer()
'use strict';
const path = require('path');
const http = require('http');
const fs = require('fs');
const statique = require('./hub-statique.cjs');
const POLICES = path.resolve(__dirname, '../c_port/vigie/polices');

// Générateur fixe (Park et Miller) : mêmes positions à chaque essai.
function generateur(graine) {
  let s = graine;
  return () => { s = (s * 48271) % 2147483647; return s / 2147483647; };
}

// [pays, nom, nombre, latitude min, max, longitude min, max, régions]
const ZONES = [
  ['FRA', 'France', 760, 43.4, 50.6, -1.2, 7.4, [['FR-IDF', 'Île-de-France'], ['FR-ARA', 'Auvergne-Rhône-Alpes'], ['FR-NAQ', 'Nouvelle-Aquitaine'], ['FR-OCC', 'Occitanie']]],
  ['FRA', 'France', 3, 41.6, 42.8, 8.7, 9.4, [['FR-COR', 'Corse']]],
  ['FRA', 'France', 3, 16.0, 16.4, -61.7, -61.2, [['FR-GUA', 'Guadeloupe']]],
  ['FRA', 'France', 3, -21.3, -20.95, 55.3, 55.75, [['FR-LRE', 'La Réunion']]],
  ['DEU', 'Allemagne', 200, 48.2, 53.8, 7.0, 13.8, [['DE-BY', 'Bayern'], ['DE-NW', 'Nordrhein-Westfalen']]],
  ['ESP', 'Espagne', 150, 37.5, 43.0, -6.5, 2.5, [['ES-CT', 'Cataluña'], ['ES-AN', 'Andalucía']]],
  ['BEL', 'Belgique', 50, 50.0, 51.2, 3.0, 5.8, [['BE-VLG', 'Vlaanderen']]],
  ['CHE', 'Suisse', 40, 46.2, 47.6, 6.2, 9.8, [['CH-BE', 'Bern']]],
  ['HUN', 'Hongrie', 20, 46.2, 48.0, 17.0, 21.5, [['HU-BU', 'Budapest']]],
  ['GBR', 'Royaume-Uni', 30, 51.0, 54.5, -3.0, 0.5, [['GB-ENG', 'England']]],
  ['USA', 'États-Unis', 150, 32.0, 45.0, -120.0, -76.0, [['US-CA', 'California'], ['US-TX', 'Texas']]],
  ['CAN', 'Canada', 30, 45.0, 52.0, -110.0, -72.0, [['CA-QC', 'Québec']]],
  ['AUS', 'Australie', 30, -37.0, -28.0, 115.0, 152.0, [['AU-NSW', 'New South Wales']]],
  ['JPN', 'Japon', 20, 33.0, 38.0, 132.0, 140.0, [['JP-13', 'Tokyo']]],
  ['ZAF', 'Afrique du Sud', 13, -34.0, -26.0, 18.5, 30.0, [['ZA-GP', 'Gauteng']]],
];

function fabriquer() {
  const r = generateur(20261220), bases = [];
  let n = 0;
  for (const [pays, nom, combien, la0, la1, lo0, lo1, regions] of ZONES) {
    for (let i = 0; i < combien; i++) {
      n++;
      const reg = regions[i % regions.length];
      bases.push({ mp: `${pays}${String(n).padStart(4, '0')}`, pays: { id: pays, name: nom }, region: { id: reg[0], name: reg[1] },
        lat: +(la0 + r() * (la1 - la0)).toFixed(4), lon: +(lo0 + r() * (lo1 - lo0)).toFixed(4), silent: 3600 + Math.floor(r() * 86400 * 30) });
    }
  }
  return bases;
}

// options.horloge() : secondes écoulées (les bases muettes le restent un peu plus à chaque lecture,
// comme sur un vrai hub).
function demarrer(dirVigie, dirGen, options = {}) {
  // options.unPays : deux bases seulement, au même endroit d'un seul pays (petit réseau).
  const bases = options.unPays ? fabriquer().filter((b) => b.region.id === 'FR-IDF').slice(0, 2).map((b) => ({ ...b, lat: 48.6, lon: 2.9 })) : fabriquer();
  // options.memePlace : trois bases de plus au même endroit (Budapest), pour la liste de choix de la carte.
  if (options.memePlace) {
    for (let i = 1; i <= 3; i++) bases.push({ mp: `HUN900${i}`, pays: { id: 'HUN', name: 'Hongrie' }, region: { id: 'HU-BU', name: 'Budapest' }, lat: 47.4979, lon: 19.0402, silent: 7200 });
  }
  const horloge = options.horloge || (() => 0);
  const API = {
    '/api/v1/me': () => ({ id: 1, username: 'essai', role: 'admin', auth: 'session' }),
    '/api/v1/branding/name': () => ({ name: 'Hub' }), '/api/v1/branding': () => ({ tagline: '' }),
    '/api/v1/overview': () => ({ bases: {}, alerts_open: {}, alerts_unacked: {} }),
    '/api/v1/bases': () => ({ items: bases.map((b) => ({ mountpoint: b.mp, identifier: b.mp, state: 'active', lat: b.lat, lon: b.lon, clients_now: 0,
      origin: 'local', qc_enabled: false, owner_id: null })) }),
    '/api/v1/bases-live': () => ({ caster_up: true, items: bases.map((b) => ({ mountpoint: b.mp, live: false, silent_s: b.silent + Math.floor(horloge()) })) }),
    '/api/v1/bases-extras': () => ({ items: bases.map((b) => ({ mountpoint: b.mp, situation: null, ellipsoidal_height_m: 120, orthometric_height_m: 70,
      country: b.pays, region: b.region })) }),
    '/api/v1/monitoring': () => [], '/api/v1/users': () => [], '/api/v1/bases-motion': () => ({ items: [], thresholds: {} }),
  };
  const monde = statique('geo', 'monde.json');
  const etat = { requetes: 0, parChemin: {} };
  const srv = http.createServer((q, r) => {
    const u = q.url.split('?')[0];
    // Une pièce jointe peut être demandée directement par le navigateur, hors du routage Playwright.
    const fichier = options.telechargement;
    if (fichier && q.method === 'GET' && u === fichier.chemin) {
      r.writeHead(200, { 'content-type': 'application/octet-stream',
        'content-disposition': 'attachment; filename="' + fichier.nom + '"' });
      return r.end(fichier.contenu);
    }
    if (API[u]) {
      etat.requetes++; etat.parChemin[u] = (etat.parChemin[u] || 0) + 1;
      r.writeHead(200, { 'content-type': 'application/json' }); return r.end(JSON.stringify(API[u]()));
    }
    if (u === '/geo/monde.json') { r.writeHead(200, { 'content-type': 'application/json' }); return r.end(fs.readFileSync(monde)); }
    const nom = path.basename(u);
    // Polices de la charte (c_port/vigie/polices, servies par le hub sous /vigie/polices/).
    if (u.startsWith('/vigie/polices/') && fs.existsSync(path.join(POLICES, nom))) {
      r.writeHead(200, { 'content-type': 'font/ttf' }); return r.end(fs.readFileSync(path.join(POLICES, nom)));
    }
    for (const d of [dirVigie, dirGen].filter(Boolean)) {
      const f = path.join(d, nom);
      if (u.startsWith('/vigie/') && fs.existsSync(f)) {
        const type = nom.endsWith('.css') ? 'text/css' : nom.endsWith('.html') ? 'text/html' : 'text/javascript';
        r.writeHead(200, { 'content-type': type }); return r.end(fs.readFileSync(f));
      }
    }
    r.writeHead(404); r.end();
  });
  return new Promise((ok) => srv.listen(0, '127.0.0.1', () => ok({
    url: `http://127.0.0.1:${srv.address().port}`, bases, etat, fermer: () => new Promise((f) => srv.close(f)),
  })));
}

module.exports = { demarrer, fabriquer };
