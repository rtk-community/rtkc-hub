// SPDX-License-Identifier: AGPL-3.0-or-later
// Parcours Accueil → Bases avec les vrais rendus, sans navigateur ni serveur.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { test } = require('node:test');
const vm = require('node:vm');

const vigie = path.join(__dirname, '../c/rtkc-hub/vigie');
const monde = { features: ['FRA', 'CAN'].map((id, i) => ({
  properties: { id, nom: i ? 'Canada' : 'France', cont: i ? 'North America' : 'Europe' }
})) };
const FR = { id: 'FRA', name: 'France' };
const CA = { id: 'CAN', name: 'Canada' };
const base = (mountpoint, state, live, country, owner_id = 7) =>
  ({ mountpoint, state, live, country, owner_id, origin: 'local' });

function donnees(role, caster = true) {
  const muettes = Array.from({ length: 49 }, (_, i) =>
    base('FR' + String(i).padStart(2, '0'), 'active', false, FR));
  muettes.push(base('VALIDATION', 'validation', false, CA), base('QUARANTAINE', 'quarantine', false, null));
  const autres = [base('DIFFUSE', 'active', true, FR), base('INCONNUE', 'active', null, FR),
    base('ARCHIVEE', 'archived', false, FR), base('ABSENTE', 'active', false, FR),
    base('AUTRE-COMPTE', 'active', true, CA, 8)];
  const visibles = muettes.concat(autres).filter(b => role !== 'owner' || b.owner_id === 7);
  const items = visibles.filter(b => b.state !== 'archived' && b.mountpoint !== 'ABSENTE')
    .map(b => ({ mountpoint: b.mountpoint, live: caster ? b.live : null, silent_s: 900 }));
  return {
    muettes: muettes.map(b => b.mountpoint).sort(),
    reponses: {
      '/api/v1/bases?limit=2000': { items: visibles.map(({ live, country, ...b }) => b) },
      '/api/v1/bases-extras': { items: visibles.map(b => ({ mountpoint: b.mountpoint, country: b.country })) },
      '/api/v1/bases-live': { items, bases_total: items.length, absentes_mp: ['ABSENTE'], caster_up: caster,
        bases_live: caster ? items.filter(b => b.live === true).length : null,
        bases_silent: caster ? muettes.length : null },
      '/api/v1/me': { role, id: 7 }, '/api/v1/alerts?open=true&limit=200&codes=1': []
    }
  };
}

async function ouvrir(adresse, lg, largeur, reponses) {
  const location = new URL(adresse, 'https://hub.example/vigie/');
  const nom = path.basename(location.pathname, '.html');
  const rien = () => {};
  const page = {};
  const ctx = vm.createContext({
    URLSearchParams, location,
    document: { documentElement: { lang: lg }, addEventListener: rien },
    fetch: async url => ({ ok: url === '/geo/monde.json', json: async () => monde }),
    Vigie: { esc: s => String(s ?? '').replaceAll('&', '&amp;'), page: def => Object.assign(page, def),
      Muet: class extends Error {}, faite: () => true, rayon: () => 10, rond: () => '', zoomBoutons: () => '' }
  });
  ctx.window = ctx;
  ctx.innerWidth = largeur;
  ctx.addEventListener = rien;
  ctx.matchMedia = media => ({ matches: media.includes('max-width') ? largeur < 900 : largeur >= 900, addEventListener: rien });
  for (const script of ['fond-carte', ...(nom === 'bases' ? ['bases-commun', 'near-commun'] : ['causes']), nom]) {
    vm.runInContext(fs.readFileSync(path.join(vigie, script + '.js'), 'utf8'), ctx, { filename: script + '.js' });
  }
  const d = await page.charger(async url => {
    if (Object.hasOwn(reponses, url)) {
      const reponse = reponses[url];
      return typeof reponse === 'function' ? reponse(ctx.Vigie) : reponse;
    }
    throw new Error('Route indisponible : ' + url);
  }, { rendre: rien });
  const rendre = () => page.contenu(lg, d);
  // Le faux contrôle appelle le branchement normal pour afficher toute la liste sur une page.
  const agrandirListe = () => {
    const parPage = { value: '100' };
    const main = { querySelector: s => s === '#bpar' ? parPage : null, querySelectorAll: () => [] };
    page.brancher(main, d, { rendre: rien });
    parPage.onchange();
    return rendre();
  };
  return { rendre, agrandirListe };
}

const section = (html, titre) => [...html.matchAll(/<section\b[^>]*>[\s\S]*?<\/section>/g)]
  .map(m => m[0]).find(s => s.includes(titre));
const fiches = html => [...html.matchAll(/href="base\.html#([^"]+)"/g)].map(m => m[1]).sort();

for (const [lg, role, mots] of [
  ['fr', 'admin', ['Bases muettes', 'Voir les 51 bases muettes', 'Liste des bases · Monde', 'Diffusion muette', 'Muette · À valider', 'Muette · Quarantaine']],
  ['en', 'owner', ['Silent bases', 'See the 51 silent bases', 'Base list · World', 'Not broadcasting', 'Silent · To approve', 'Silent · Quarantine']]
]) for (const largeur of [390, 1440]) {
  test(lg + ' ' + largeur + ' · la suite affiche les 51 bases muettes, avec leurs états de modération', async () => {
    const [titreAccueil, libelle, titreListe, filtre, validation, quarantaine] = mots;
    const { reponses, muettes } = donnees(role);
    const accueil = await ouvrir('accueil.html', lg, largeur, reponses);
    const panneau = section(accueil.rendre(), titreAccueil);
    assert.equal(fiches(panneau).length, 50);
    const lien = panneau.match(/<a href="(bases\.html[^"]+)"[^>]*>.*?<\/svg>([^<]+)<\/a>/);
    assert.ok(lien, 'lien vers la liste complète');
    assert.equal(lien[2], libelle);
    assert.equal(lien[1], 'bases.html?zone=monde&amp;diffusion=muette');
    const bases = await ouvrir(lien[1].replace('&amp;', '&'), lg, largeur, reponses);
    const premier = bases.rendre();
    assert.match(premier, new RegExp('aria-current="true"[^>]+>' + filtre + '<span[^>]+>51</span>'));
    const premierePage = section(premier, titreListe);
    assert.ok(premierePage, titreListe);
    assert.equal(fiches(premierePage).length, 14);
    const liste = section(bases.agrandirListe(), titreListe);
    assert.deepEqual(fiches(liste), muettes);
    assert.ok(liste.includes(validation) && liste.includes(quarantaine));
    if (role === 'owner') assert.doesNotMatch(liste, /data-coche/);
  });
}

test('50 bases muettes : toutes les fiches sont accessibles depuis l’Accueil', async () => {
  const { reponses } = donnees('owner');
  const live = reponses['/api/v1/bases-live'];
  live.items.find(b => b.mountpoint === 'VALIDATION').live = true;
  live.bases_silent--;
  live.bases_live++;
  const { rendre } = await ouvrir('accueil.html', 'fr', 390, reponses);
  const panneau = section(rendre(), 'Bases muettes');
  assert.equal(fiches(panneau).length, 50);
  assert.doesNotMatch(panneau, /diffusion=muette/);
});

test('caster indisponible : aucun silence n’est déduit, même par lien direct', async () => {
  const { reponses } = donnees('owner', false);
  const accueil = await ouvrir('accueil.html', 'fr', 1440, reponses);
  assert.doesNotMatch(section(accueil.rendre(), 'Bases muettes'), /diffusion=muette/);
  const bases = await ouvrir('bases.html?zone=monde&diffusion=muette', 'fr', 1440, reponses);
  const html = bases.rendre();
  assert.match(html, /Le caster ne répond pas/);
  const liste = section(html, 'Liste des bases · Monde');
  assert.ok(liste, 'liste en portée mondiale');
  assert.match(liste, /État de diffusion inconnu/);
  assert.deepEqual(fiches(liste), []);
});

for (const [mode, reponse] of [
  ['réponse absente', () => null],
  ['réponse sans mesures', () => ({ caster_up: true })],
  ['erreur HTTP', () => { throw Object.assign(new Error('HTTP 500'), { statut: 500 }); }],
  ['passerelle indisponible', Vigie => { throw new Vigie.Muet('HTTP 503'); }],
  ['caster arrêté et valeurs périmées', (_Vigie, live) => ({ ...live, caster_up: false })]
]) test(mode + ' · la diffusion filtrée est inconnue en FR et EN', async () => {
  for (const [lg, titre, filtre, inconnu, vide] of [
    ['fr', 'Liste des bases · Monde', 'Diffusion muette', 'État de diffusion inconnu', 'Aucune base ne correspond aux filtres'],
    ['en', 'Base list · World', 'Not broadcasting', 'Unknown broadcast status', 'No base matches the filters']
  ]) {
    const { reponses } = donnees('admin');
    const live = reponses['/api/v1/bases-live'];
    reponses['/api/v1/bases?limit=2000'].items = reponses['/api/v1/bases?limit=2000'].items.filter(b => b.state === 'active');
    reponses['/api/v1/bases-live'] = Vigie => reponse(Vigie, live);
    const { rendre } = await ouvrir('bases.html?zone=monde&diffusion=muette', lg, 1440, reponses);
    const html = rendre();
    assert.match(html, new RegExp('aria-current="true"[^>]+>' + filtre + '<span[^>]+>—</span>'));
    const liste = section(html, titre);
    assert.ok(liste, titre);
    assert.match(liste, /<\/h2><span[^>]+>—<\/span>/);
    assert.ok(liste.includes(inconnu));
    assert.ok(!liste.includes(vide));
    assert.doesNotMatch(html, /Appliquer aux 0 bases filtrées|Apply to the 0 filtered bases/);
    assert.doesNotMatch(html, /toutes les bases de la zone diffusent|every base in the zone is broadcasting/);
    assert.deepEqual(fiches(liste), []);
  }
});

test('mesure disponible sans base muette · le filtre affiche zéro', async () => {
  const { reponses } = donnees('admin');
  const live = reponses['/api/v1/bases-live'];
  live.items.forEach(b => { b.live = true; });
  live.bases_silent = 0;
  live.bases_live = live.items.length;
  const { rendre } = await ouvrir('bases.html?zone=monde&diffusion=muette', 'fr', 390, reponses);
  const html = rendre();
  assert.match(html, /aria-current="true"[^>]+>Diffusion muette<span[^>]+>0<\/span>/);
  const liste = section(html, 'Liste des bases · Monde');
  assert.match(liste, /<\/h2><span[^>]+>0<\/span>/);
  assert.match(liste, /Aucune base ne correspond aux filtres/);
});

test('entrée ordinaire et anciens signets : pays automatique et état Toutes', async () => {
  const { reponses } = donnees('admin');
  for (const adresse of ['bases.html', 'bases.html#relier', 'bases.html#absentes', 'bases.html#rinex',
    'bases.html?zone=inconnue&diffusion=muette']) {
    const { rendre } = await ouvrir(adresse, 'fr', 1440, reponses);
    const html = rendre();
    assert.ok(section(html, 'Liste des bases · France'), adresse);
    assert.match(html, /aria-current="true"[^>]+>Toutes<span/);
  }
});
