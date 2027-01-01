// SPDX-License-Identifier: AGPL-3.0-or-later
// Vrais fichiers Vigie, fiche fabriquée, sur la boucle locale.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const essai = require('./vigie-ergonomie.cjs');

essai(async function ({ page, bloc, api, ouvrir }) {
  const b = '/api/v1/bases/TEST';
  const base = { mountpoint: 'TEST', identifier: 'Jardin', state: 'active', origin: 'local', country: 'FRA',
    created_at: '2026-03-01T10:00:00Z', lat: 50.85, lon: 4.35, clients_now: 0, qc_enabled: true };
  const lieu = { mountpoint: 'TEST', country_suggestion: 'BEL', country: { id: 'BEL', name: 'Belgique' } };
  Object.assign(api, {
    [b]: base, [b + '/receivers']: { receivers: [] }, [b + '/receiver']: { orders: [] },
    [b + '/events']: { events: [] }, [b + '/update-offers']: { offers: [] }, [b + '/surveys']: { surveys: [] },
    [b + '/tropo']: { enabled: false }, '/api/v1/updates/releases': { releases: [] }, '/api/v1/users': [],
    '/api/v1/sessions': [], '/api/v1/bases-extras': { items: [lieu] }
  });
  const envois = [];
  await page.route(/\/api\/v1\/bases\/TEST$/, async r => {
    if (r.request().method() !== 'PATCH') return r.fallback();
    envois.push(r.request().postDataJSON());
    return r.fulfill({ json: { caster_reloaded: true } });
  });
  await page.addInitScript(() => {
    const langue = new URLSearchParams(location.search).get('essai');
    if (langue) localStorage.setItem('rtkc.lang', langue);
  });
  const champ = bloc.locator('#rg-pays');
  const proposer = bloc.locator('#rg-proposer-pays');
  for (const lg of ['fr', 'en']) for (const width of [390, 1440]) {
    const fiche = 'base.html?essai=' + lg + '#TEST/acces';
    async function nouvelleFiche() {
      // La même ancre ne recharge pas le document. Repartir d'une page vide
      // entre deux réponses et deux rôles plutôt que relire la fiche précédente.
      await page.goto('about:blank');
      await ouvrir(fiche);
    }
    const enregistrer = bloc.locator('#rg-pays-enregistrer');
    await page.setViewportSize({ width, height: 900 });
    api['/api/v1/me'].role = 'operator';
    lieu.country_suggestion = 'BEL';
    await nouvelleFiche();
    await proposer.waitFor();
    assert.equal(await page.locator('html').getAttribute('lang'), lg);
    assert.equal(await champ.inputValue(), 'FRA');
    assert.match(await proposer.innerText(), lg === 'fr' ? /Proposer|Utiliser/ : /Use/);
    assert.match(await proposer.innerText(), /BEL/);
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth + 1), true);
    if (process.env.CAPTURE) {
      await page.evaluate(() => document.fonts.ready);
      await champ.evaluate(el => el.scrollIntoView({block:'center'}));
      await page.waitForTimeout(300);
      await page.screenshot({path: path.join(process.env.CAPTURE, lg + '-' + width + '.png')});
    }
    await proposer.click();
    assert.equal(await champ.inputValue(), 'BEL');
    assert.deepEqual(envois, [], 'la proposition seule ne change pas la base');
    await Promise.all([page.waitForResponse(r => r.request().method() === 'PATCH'), enregistrer.click()]);
    assert.deepEqual(envois.splice(0), [{ country: 'BEL' }]);
    lieu.country_suggestion = null;
    await nouvelleFiche();
    await champ.waitFor();
    await bloc.getByText(lg === 'fr' ? 'La position ne suffit pas pour proposer un pays avec certitude.' :
      'The position is not conclusive enough to suggest a country.', { exact:true }).waitFor();
    assert.equal(await proposer.count(), 0, 'aucune proposition incertaine');
    await champ.fill('ZZ');
    await enregistrer.click();
    await page.getByText(lg === 'fr' ? /Saisissez trois lettres/ : /Enter three letters/).first().waitFor();
    assert.deepEqual(envois, []);
    await champ.fill('');
    await Promise.all([page.waitForResponse(r => r.request().method() === 'PATCH'), enregistrer.click()]);
    assert.deepEqual(envois.splice(0), [{ country: '' }]);
    api['/api/v1/me'].role = 'viewer';
    lieu.country_suggestion = 'BEL';
    await nouvelleFiche();
    await bloc.locator('#rg-nom').waitFor();
    assert.equal(await proposer.count() + await enregistrer.count(), 0, 'aucune écriture pour le lecteur');
    assert.deepEqual(envois, []);
    console.log(lg, width, 'pays proposé, conservé, saisi puis effacé sur demande, droits vérifiés');
  }
}).catch(e => { console.error(e); process.exitCode = 1; });
