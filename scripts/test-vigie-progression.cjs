// SPDX-License-Identifier: AGPL-3.0-or-later
// Vrais fichiers Vigie, horloge du navigateur et agent simulés. Aucune commande hôte.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({ page, ouvrir, bloc, api }) => {
  const suivi = '/api/v1/host/update-progress';
  const date = new Date('2030-01-05T12:00:00Z');
  await page.clock.install({ time: date });
  let coupe = false, numero = 0;
  await page.route('**/api/v1/**', r => coupe ? r.fulfill({ status: 502, body: '' }) : r.fallback());
  const barre = bloc.locator('#maj-progression[role=progressbar]');
  const etapes = [
    ['copie', 0, 10, /Copie de la base/, /Database copy/],
    ['recuperation', 10, 16, /Récupération/, /Fetching/],
    ['preparation', 16, 20, /Préparation/, /Preparing/],
    ['construction', 20, 85, /Construction/, /Building/],
    ['redemarrage', 85, 94, /Le hub redémarre/, /The hub is restarting/],
    ['verification', 94, 100, /Vérification/, /Verification/]
  ];
  function nouvelle(etape) {
    return { etat: 'en_cours', action: 'hub-update', etape, debut: new Date(+date + ++numero * 1000).toISOString(),
      duree_s: 6, limite_s: 10800, images: {}, sans_avance_s: 0, silence_s: 0 };
  }
  async function ouvrirSuivi(v) {
    api[suivi] = v;
    await page.evaluate(() => sessionStorage.removeItem('rtkc.maj'));
    await ouvrir('mises-a-jour.html');
    await barre.waitFor();
  }
  async function valeur() {
    const n = Number(await barre.getAttribute('aria-valuenow'));
    assert.equal(await barre.getAttribute('aria-valuemin'), '0');
    assert.equal(await barre.getAttribute('aria-valuemax'), '100');
    assert.equal(await barre.locator('.suivi-valeur').textContent(), n + ' %');
    assert((await barre.getAttribute('aria-valuetext')).includes(n + ' %'));
    return n;
  }
  async function avancer(ms = 5500) {
    const lecture = page.waitForResponse(r => r.url().endsWith(suivi));
    await page.clock.fastForward(ms);
    await lecture;
  }

  api[suivi] = { etat: 'aucun' };
  await ouvrir('mises-a-jour.html');
  assert.equal(await barre.count(), 0);
  for (const langue of ['fr', 'en']) for (const width of [390, 1440]) {
    const en = langue === 'en', reduit = width === 390;
    await page.setViewportSize({ width, height: 844 });
    await page.emulateMedia({ reducedMotion: reduit ? 'reduce' : 'no-preference' });
    await page.evaluate(l => localStorage.setItem('rtkc.lang', l), langue);
    await ouvrirSuivi({ etat: 'aucun', demande: { action: 'hub-update', requested_at: date.toISOString() } });
    assert.equal(await valeur(), 0);
    const v = nouvelle('copie');
    api[suivi] = v;
    let dernier = 0;
    for (const [etape, min, max, fr, anglais] of etapes) {
      v.etape = etape;
      await avancer();
      await barre.filter({ hasText: en ? anglais : fr }).waitFor();
      const n = await valeur();
      assert(n >= dernier && n >= min && n < max, etape + ' dans sa part : ' + n);
      dernier = n;
      if (etape === 'construction') {
        const transition = await barre.locator('.suivi-piste > div').evaluate(e => getComputedStyle(e).transitionDuration);
        assert.equal(transition === '0s', reduit);
        await avancer(7200000);
        await barre.filter({ hasText: en ? /Still in progress/ : /Toujours en cours/ }).waitFor();
        dernier = await valeur();
        assert(dernier > n && dernier < max, 'construction longue mais bornée');
        assert(await barre.evaluate(el => el.scrollWidth <= el.clientWidth && el.getBoundingClientRect().right <= innerWidth));
      }
      if (etape === 'redemarrage') {
        coupe = true;
        await avancer();
        await barre.filter({ hasText: en ? /Reconnecting/ : /Reconnexion/ }).waitFor();
        assert(await bloc.locator('main h1').isVisible(), 'la page reste affichée pendant la coupure');
        dernier = await valeur();
        await page.reload();
        await barre.filter({ hasText: en ? /restarting/ : /redémarre/ }).waitFor();
        assert(await valeur() >= dernier, 'le rechargement retrouve la progression');
        assert.equal(await bloc.locator('button').count(), 0, 'aucune action sans lecture du compte');
        coupe = false;
      }
      if (etape === 'verification') {
        await avancer(600000);
        await barre.filter({ hasText: en ? /Still in progress/ : /Toujours en cours/ }).waitFor();
        assert(await valeur() < 100, 'la vérification attend son résultat');
      }
    }
    v.etat = 'reussie';
    v.fin = await page.evaluate(() => new Date().toISOString());
    await avancer();
    await barre.filter({ hasText: en ? /Final check passed/ : /Vérification finale réussie/ }).waitFor();
    assert.equal(await valeur(), 100);
    console.log('ok   ', langue, width, 'progression, coupure, rechargement et succès');

    for (const [etape, min, max, fr, anglais] of etapes) {
      const echec = nouvelle(etape);
      await ouvrirSuivi(echec);
      echec.etat = 'echec';
      echec.fin = await page.evaluate(() => new Date().toISOString());
      await avancer();
      await barre.filter({ hasText: en ? /Failed/ : /Échec/ }).waitFor();
      assert.match(await barre.innerText(), etape === 'redemarrage' ? (en ? /Restart/ : /Redémarrage/) : (en ? anglais : fr));
      const n = await valeur();
      assert(n >= min && n < max);
      const reprendre = bloc.locator('[data-reprendre] button');
      if (etape !== 'verification') {
        await reprendre.waitFor();
        assert(await reprendre.isEnabled());
      } else {
        assert.equal(await reprendre.count(), 0, 'la version déjà installée ne se relance pas');
      }
      await avancer(61000);
      assert.equal(await valeur(), n, 'la barre reste arrêtée après échec');
      console.log('ok   ', langue, width, 'échec et arrêt', etape);
    }
  }
}).catch(e => { console.error(e); process.exitCode = 1; });
