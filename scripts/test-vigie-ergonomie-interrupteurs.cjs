// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const { readFileSync } = require('node:fs');
const { join } = require('node:path');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({ page, ouvrir, bloc, api, dir }) => {
  for (const nom of ['connexion.html', 'invitation.html']) {
    const cibles = await page.evaluate(html => {
      const doc = new DOMParser().parseFromString(html, 'text/html');
      return [...doc.querySelectorAll('header [data-act=menu][aria-controls]')].map(b => {
        const panneau = doc.getElementById(b.getAttribute('aria-controls'));
        return panneau && panneau.closest('[data-lang]') === b.closest('[data-lang]');
      });
    }, readFileSync(join(dir, nom), 'utf8'));
    assert.deepEqual(cibles, [true, true], nom + ' : panneau dans la bonne langue');
  }
  const couleur = el => el.evaluate(e => getComputedStyle(e).backgroundColor);
  const piste = bloc.locator('[data-p=still] .k');
  const bouton = bloc.locator('#tr-msm7');
  for (const clair of [false, true]) for (const bleu of [false, true]) {
    await ouvrir('transformations.html');
    await page.evaluate(([l, b]) => {
      localStorage.setItem('rtkc.theme', l ? 'light' : 'dark');
      localStorage.setItem('rtkc.daltonien', b ? '1' : '0');
      localStorage.setItem('rtkc.animations', 'off');
    }, [clair, bleu]);
    await page.reload();
    await bloc.locator('[data-act=menu]').first().click();
    const actif = clair ? (bleu ? 'rgb(0, 114, 178)' : 'rgb(21, 128, 61)') :
      (bleu ? 'rgb(86, 180, 233)' : 'rgb(74, 222, 128)');
    assert.equal(await couleur(piste), actif, 'palette active du menu Affichage');
    assert.notEqual(await piste.evaluate(e => getComputedStyle(e, '::after').transform), 'none');
    const ouvrirMenu = bloc.locator('header [data-act=menu][aria-controls]');
    const fermerMenu = bloc.locator('[data-menu] [data-act=menu]');
    const actifAuClavier = el => el === document.activeElement;
    assert(await fermerMenu.evaluate(actifAuClavier));
    await bloc.locator('[data-menu] [data-act=still]').press('Escape');
    assert(await ouvrirMenu.evaluate(actifAuClavier));
    assert.equal(await ouvrirMenu.getAttribute('aria-expanded'), 'false');
    await ouvrirMenu.press('Enter');
    for (const lg of ['en', 'fr']) {
      const langue = bloc.locator('[data-menu] [data-act=' + lg + ']');
      await langue.press('Enter');
      await page.locator('[data-lang=' + lg + ']:not([hidden]) main').waitFor();
      assert(await langue.evaluate(actifAuClavier), 'focus sur la langue choisie');
    }
    await fermerMenu.press('Enter');
    assert(await ouvrirMenu.evaluate(actifAuClavier));
    assert.equal(await bouton.getAttribute('aria-checked'), 'true');
    assert.equal(await couleur(bouton), actif);
    const avant = await bouton.locator('span').first().evaluate(e => e.getBoundingClientRect().left);
    await bouton.press('Space');
    assert.equal(await bouton.getAttribute('aria-checked'), 'false');
    assert.notEqual(await couleur(bouton), actif);
    assert(await bouton.locator('span').first().evaluate(e => e.getBoundingClientRect().left) < avant);
    await bouton.press('Enter');
    assert.equal(await couleur(bouton), actif);
    console.log('ok    interrupteurs', clair ? 'clair' : 'sombre', bleu ? 'bleu' : 'vert');
  }
  for (const [nom, chemin, selecteur] of [
    ['bases', 'base-rules', '#bm-regle'], ['rovers', 'controls', '#md-regle']
  ]) {
    for (const valeur of [{}, r => r.fulfill({ status: 500, json: {} })]) {
      api['/api/v1/moderation/' + chemin] = valeur;
      await ouvrir(nom + '-moderation.html');
      assert(await bloc.locator('[data-regle-inconnue]').count() > 0, 'règle illisible signalée ' + nom);
      assert.equal(await bloc.locator(selecteur).count(), 0, 'aucune modification sans règle lisible');
    }
  }
  api['/api/v1/moderation/base-rules'] = { rules: [{ code: 'altitude', enabled: false }] };
  await ouvrir('bases-moderation.html');
  const regle = bloc.getByRole('switch', { name: /^Altitude/ });
  assert.equal(await bloc.getByRole('switch').count(), 1);
  assert.equal(await regle.getAttribute('aria-checked'), 'false');
  assert(await bloc.locator('[data-regle-inconnue]').count() > 0);
  // L’allumage simple est immédiat. Seul le faux Hub reçoit la requête.
  const changements = [];
  await page.route('**/api/v1/moderation/base-rules/altitude', async r => {
    changements.push([r.request().method(), r.request().postDataJSON()]);
    await r.fulfill({ json: { code:'altitude', enabled:true } });
  });
  // Attendre l’envoi lui-même : la page est déjà chargée, son état ne dit rien de la requête.
  await Promise.all([page.waitForResponse('**/api/v1/moderation/base-rules/altitude'), regle.press('Enter')]);
  assert.deepEqual(changements,[['PUT',{enabled:true}]]);
  assert.equal(await page.getByRole('dialog').count(),0);
  api['/api/v1/watch'] = {config:{enabled:true}};
  await ouvrir('bases-moderation.html');
  await bloc.locator('#bw-enabled').press('Space');
  await bloc.locator('#bm-question').waitFor();
  await page.keyboard.press('Escape');
  assert.equal(await bloc.locator('#bm-question').count(),0);
  assert.equal(await bloc.locator('#bw-enabled').getAttribute('aria-checked'),'true');
  api['/api/v1/moderation/controls'] = { controls: [{ code: 'reconnexions', enabled: false }] };
  await ouvrir('rovers-moderation.html');
  await bloc.getByRole('switch', { name: /^Reconnexions en boucle/ }).press('Space');
  await page.getByRole('dialog').filter({ hasText: /Rallumer la règle « Reconnexions en boucle »/ }).waitFor();
  await page.keyboard.press('Escape');
  assert.equal(await page.getByRole('dialog').count(), 0);
  api['/api/v1/me'].role = 'viewer';
  await ouvrir('bases-moderation.html');
  assert.equal(await bloc.getByRole('switch').count(), 0);
  assert.equal(await bloc.locator('span[role=img][aria-label^=Altitude][aria-label$="coupé"]').count(), 1);
  console.log('ok    états illisibles ou partiels, confirmation au clavier et accès en lecture seule');

  // Réseau › Météo et ionosphère : l'interrupteur d'ensemble (allumé dès qu'une partie l'est), puis cinq
  // interrupteurs de détail, éteints d'origine ; celui qui est allumé
  // prend la couleur active de la palette ; un lecteur voit des images, pas des boutons.
  const meteo = {
    '/api/v1/meteo/sources/settings': { enabled: false, active_modules: [], grid_deg: 0.1, refresh_s: 3600, max_age_s: 10800, retention_days: 30, setting_unreadable: false,
      modules: [{ id: 'open-meteo', name: 'Open-Meteo', active: false, settings: { url: '', rate_per_min: 1, daily_quota: 24 } }] },
    '/api/v1/meteo/sources/status': { enabled: false, modules: [{ id: 'open-meteo', state: 'eteint' }] },
    '/api/v1/meteo/iono/settings': { enabled: false, elevation_mask_deg: 15, default_elevation_mask_deg: 15, kp_enabled: false, kp_url: '', setting_unreadable: false },
    '/api/v1/meteo/sinex-tro/settings': { enabled: true, agency: 'MLP', default_agency: 'MLP', setting_unreadable: false },
    '/api/v1/meteo/epn/settings': { enabled: false, url: '', setting_unreadable: false, placeholders: [] }
  };
  Object.assign(api, meteo);
  const ALLUMES = ['Météo et ionosphère', 'Export SINEX-TRO'];
  const NOMS = ['Météo et ionosphère', 'Open-Meteo', 'Agitation mesurée par vos bases (ROTI)', 'Indice Kp de la NOAA', 'Export SINEX-TRO', 'Comparaison avec l’EPN'];
  for (const role of ['admin', 'viewer']) {
    api['/api/v1/me'].role = role;
    for (const clair of [false, true]) for (const bleu of [false, true]) {
      await ouvrir('meteo.html');
      await page.evaluate(([l, b]) => {
        localStorage.setItem('rtkc.theme', l ? 'light' : 'dark');
        localStorage.setItem('rtkc.daltonien', b ? '1' : '0');
        localStorage.setItem('rtkc.animations', 'off');
      }, [clair, bleu]);
      await page.reload();
      await bloc.locator('[data-mt="bandeau"]').waitFor();
      const actif = clair ? (bleu ? 'rgb(0, 114, 178)' : 'rgb(21, 128, 61)') :
        (bleu ? 'rgb(86, 180, 233)' : 'rgb(74, 222, 128)');
      const tous = bloc.locator('main .interrupteur');
      assert.deepEqual(await tous.evaluateAll(es => es.map(e => e.getAttribute('aria-label'))),
        NOMS.map(n => n + ' : ' + (ALLUMES.includes(n) ? 'allumé' : 'éteint')), 'météo : nom et état de chaque interrupteur');
      assert.deepEqual(await tous.evaluateAll(es => es.map(e => e.getAttribute('role'))), NOMS.map(() => role === 'admin' ? 'switch' : 'img'),
        'météo : boutons pour un administrateur, images pour un lecteur');
      const couleurs = await tous.evaluateAll(es => es.map(e => getComputedStyle(e).backgroundColor));
      for (const i of [0, 4]) assert.equal(couleurs[i], actif, 'météo : un interrupteur allumé prend la couleur active de la palette');
      for (const i of [1, 2, 3, 5]) assert.notEqual(couleurs[i], actif, 'météo : un interrupteur éteint n’a pas la couleur active');
      if (role === 'admin') {
        assert.deepEqual(await bloc.getByRole('switch').evaluateAll(es => es.map(e => e.getAttribute('aria-checked'))), ['true', 'false', 'false', 'false', 'true', 'false']);
      } else {
        assert.equal(await bloc.getByRole('switch').count(), 0, 'météo : aucun interrupteur actionnable pour un lecteur');
      }
    }
    console.log('ok    météo et ionosphère : interrupteur d’ensemble et cinq de détail, quatre palettes,', role === 'admin' ? 'administrateur' : 'lecteur');
  }
}).catch(e => { console.error(e); process.exitCode = 1; });
