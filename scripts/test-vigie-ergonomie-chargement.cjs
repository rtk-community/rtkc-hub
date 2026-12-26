#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-ergonomie-chargement.cjs vigie build/gen/vigie
// Les délais simulent des lectures lentes ; le bilan attend en plus l'affichage. Les assertions portent sur l'ordre des
// lectures et des affichages, sans fixer de durée maximale pour la machine d'essai.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
const { setTimeout: attendre } = require('node:timers/promises');

const moi = '/api/v1/me', demo = '/api/v1/demo/settings';
const bilan = '/api/v1/overview', offres = '/api/v1/update-offers';
const mediane = valeurs => Math.round(valeurs.slice().sort((a, b) => a - b)[1]);

function verifierLectures(role, lectures) {
  const appels = chemin => lectures.filter(l => l.split('?')[0] === chemin);
  assert.deepEqual(appels(bilan), [bilan + '?unacked=true'], 'un seul bilan pour la page et la navigation');
  assert.deepEqual(appels(offres), role === 'owner' ? [offres + '?state=pending'] : [], 'offres réservées au propriétaire');
}

essai(async ({ page, ouvrir, bloc, api, lectures }) => {
  await page.routeWebSocket('**/*', () => {}); // Aucun raccordement à un serveur de mesures en direct.
  api['/api/v1/bases-live'] = { bases_total: 1, bases_live: 1, bases_silent: 0, items: [{ mountpoint: 'TEST', live: true }] };
  const resume = api[bilan];
  // Le bilan ne répond qu'une fois la navigation affichée et, pour le propriétaire, les offres demandées :
  // l'ordre ne dépend pas de la vitesse de la machine. Si la page attendait le bilan pour l'un des deux,
  // la garde rend la réponse après 4 s et les assertions d'ordre plus bas échouent.
  api[bilan] = async route => {
    const garde = attendre(4000, undefined, { ref: false });
    await Promise.all([
      attendre(300),
      page.waitForFunction(() => window.mesureAccueil && window.mesureAccueil.navigation !== undefined, null, { timeout: 4000 }).catch(() => {}),
      api[moi].role === 'owner' ? Promise.race([offresDemandees.promise, garde]) : undefined
    ]);
    return route.fulfill({ json: resume });
  };
  let offresDemandees = Promise.withResolvers();
  api[offres] = async route => {
    offresDemandees.resolve();
    await attendre(200);
    return route.fulfill({ json: { offers: [{ mountpoint: 'TEST', release: { version: '1' } }] } });
  };

  // Mesurer dans Chromium dès le début de la navigation, sans inclure le temps
  // entre deux interrogations de Playwright. Les liens doivent être rendus.
  await page.addInitScript(() => {
    const mesure = window.mesureAccueil = {};
    const visible = sel => {
      const el = document.querySelector('[data-lang]:not([hidden]) ' + sel);
      return el && el.getClientRects().length && getComputedStyle(el).visibility === 'visible';
    };
    const obs = new MutationObserver(() => {
      if (mesure.navigation === undefined && visible('nav.tabs a[href]')) mesure.navigation = performance.now();
      if (mesure.contenu === undefined && (visible('main h1') || visible('main .h1'))) mesure.contenu = performance.now();
      if (mesure.navigation !== undefined && mesure.contenu !== undefined) obs.disconnect();
    });
    obs.observe(document, { subtree: true, childList: true, attributes: true });
  });

  const tours = [];
  for (const role of ['owner', 'admin']) {
    api[moi].role = role;
    for (let i = 0; i < 3; i++) {
      const debut = lectures.length;
      offresDemandees = Promise.withResolvers();
      await ouvrir('accueil.html');
      await bloc.locator('main :is(h1, .h1)').first().waitFor();
      const mesure = await page.evaluate(() => {
        const requetes = performance.getEntriesByType('resource').filter(e => e.initiatorType === 'fetch')
          .map(e => ({ chemin: new URL(e.name).pathname, debut: e.startTime, fin: e.responseEnd }));
        return { ...window.mesureAccueil, requetes };
      });
      tours.push({ role, ...mesure, appels: lectures.slice(debut) });
      assert.equal(await bloc.locator('main a[href="base.html#TEST/maj"]').count(), role === 'owner' ? 1 : 0);
    }
    const serie = tours.filter(t => t.role === role);
    console.log(role, '· médianes de 3 ouvertures · navigation', mediane(serie.map(t => t.navigation)),
      'ms · titre', mediane(serie.map(t => t.contenu)), 'ms · lectures API', serie.map(t => t.appels.length).join('/'));
    for (const t of serie) {
      const ordre = t.requetes.filter(r => [moi, demo, bilan, offres].includes(r.chemin))
        .map(r => r.chemin.slice(8) + ' ' + Math.round(r.debut) + '–' + Math.round(r.fin) + ' ms');
      console.log('  ', ordre.join(', '));
    }
  }

  for (const t of tours) {
    verifierLectures(t.role, t.appels);
    const lecture = chemin => t.requetes.find(r => r.chemin === chemin);
    assert(lecture(moi).fin <= t.navigation, 'compte connu avant la navigation');
    assert(lecture(demo).fin <= t.navigation, 'état de démonstration connu avant la navigation');
    assert(t.navigation < lecture(bilan).fin, 'navigation visible pendant la lecture du bilan');
    assert(lecture(bilan).fin <= t.contenu, 'titre renseigné après le bilan');
    if (t.role === 'owner') {
      assert(lecture(moi).fin <= lecture(offres).debut, 'compte connu avant les offres');
      assert(lecture(offres).debut < lecture(bilan).fin, 'offres lancées sans attendre le bilan');
    }
  }
  // Sur une page déjà affichée, la relecture doit redemander les données une seule fois.
  const debut = lectures.length;
  await page.evaluate(() => Vigie.rafraichir());
  verifierLectures('admin', lectures.slice(debut));
  api[bilan] = resume;
  api['/api/v1/corrections'] = {schema:'rtkc.corrections/1',observed:{state:'ok'},bases:{total:0},
    rovers:{total:0,fixed:0,other:0},lines:[],off:['vbs','tr','ssr']};
  api['/api/v1/sessions'] = [];
  for (const nom of ['caster.html', 'sessions.html', 'flux.html']) {
    const n = lectures.length;
    await ouvrir(nom);
    verifierLectures('admin', lectures.slice(n));
    const k = lectures.length;
    await page.evaluate(() => Vigie.rafraichir());
    verifierLectures('admin', lectures.slice(k));
    console.log('ok    bilan partagé à chaque lecture', nom);
  }

  // Bloquer le bilan jusqu'à la saisie dans l'index. Le premier rendu ne doit
  // pas fermer l'index, perdre la recherche, ni attendre le prochain cycle.
  let debloquer;
  const attente = new Promise(fin => { debloquer = fin; });
  api[bilan] = async route => { await attente; return route.fulfill({ json: resume }); };
  api[moi].role = 'owner';
  api[demo] = { active: true };
  const n = lectures.length;
  try {
    await page.goto(new URL('accueil.html', page.url()).href);
    await bloc.locator('.tabs button.fonctions').click();
    assert.match(await bloc.locator('[data-attente] [role=status]').innerText(), /Démonstration/);
    assert.equal(await bloc.locator('main, .tabs a[href="serveur.html"], dialog a[href="vbs.html"]').count(), 0);
    await bloc.getByRole('searchbox').fill('signal');
  } finally { debloquer(); }
  await page.waitForFunction(() => Vigie.rendus.reportes > 0);
  assert.equal(await bloc.getByRole('searchbox').inputValue(), 'signal');
  await page.keyboard.press('Escape');
  await bloc.locator('main :is(h1, .h1)').first().waitFor();
  assert.equal(await bloc.locator('[data-attente]').count(), 0);
  assert(await bloc.locator('.tabs button.fonctions').evaluate(b => b === document.activeElement));
  verifierLectures('owner', lectures.slice(n));
  console.log('ok    accès pendant le chargement, droits, mode démonstration et maintien de la saisie');
}).catch(e => { console.error(e); process.exitCode = 1; });
