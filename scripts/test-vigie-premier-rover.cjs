// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');

verifier('premier-rover', 'rovers.html',
  ['maison', 'reserve', 'base', 'sans-base', 'inconnu', 'lecture-seule', 'boucle', 'erreur'],
  (api, etat) => {
    const guide = {host:'hub.example.org', port:2210, tls:false, mount:'NEAR', account:false};
    if (etat === 'reserve') Object.assign(guide, {host:'ntrip.example.org', port:443, tls:true, account:true});
    if (etat === 'base') Object.assign(guide, {mount:'BOCAGE01', account:true});
    if (etat === 'sans-base') Object.assign(guide, {mount:null, account:null});
    if (etat === 'lecture-seule') guide.host = 'sous-domaine-de-demonstration-particulierement-long.example.org';
    if (etat === 'boucle') Object.assign(guide, {host:null, port:2101, local_only:true});
    api['/api/v1/me'].role = 'admin';
    api['/api/v1/rovers/browse'] = {grand:false, total:0};
    if (etat !== 'inconnu') api['/api/v1/rovers/browse'].connection = guide;
    api['/api/v1/rovers'] = etat === 'erreur' ? {} : [];
    api['/api/v1/rovers/motion'] = {enabled:false, rovers:[]};
    api['/api/v1/rovers/kinds/rules'] = [];
  }, async ({main, page, etat, lg, api}) => {
    const panneau = main.locator('#rv-premier'), guide = api['/api/v1/rovers/browse'].connection;
    const bouton = panneau.getByRole('button', {name:lg === 'fr' ? 'Copier les réglages' : 'Copy settings'});
    if (etat === 'erreur') {
      assert.equal(await panneau.count(), 0, 'une erreur de lecture ne vaut pas une liste vide');
      return;
    }
    assert.equal(await panneau.count(), 1);
    const texte = await panneau.innerText();
    assert.match(texte, /Comptes NTRIP|NTRIP accounts/);
    assert.equal(await panneau.locator('a[href="rovers-comptes.html"]').count(), 1);
    assert.ok(await panneau.evaluate(e => e.scrollWidth <= e.clientWidth + 1));
    assert.doesNotMatch(texte, /reste fermé|stays closed/, 'rien d’affirmé sur Internet');
    if (etat === 'boucle') {
      assert.equal(await bouton.count(), 0, 'aucune adresse inutilisable à copier');
      assert.match(texte, /que depuis cette machine|only from this machine/);
      assert.doesNotMatch(texte, /Adresse|Address|GGA|Aucun identifiant|No credentials/);
      return;
    }
    if (etat === 'inconnu' || etat === 'sans-base') {
      assert.equal(await bouton.count(), 0);
      assert.doesNotMatch(texte, /Aucun identifiant|No credentials|GGA/);
      return;
    }
    assert.ok(texte.includes(guide.host) && texte.includes(String(guide.port)));
    assert.ok(texte.includes(guide.mount));
    assert.equal(texte.includes('GGA'), guide.mount === 'NEAR');
    if (guide.tls) assert.match(texte, /TLS/);
    if (guide.account) {
      assert.match(texte, /Compte NTRIP requis|NTRIP account required/);
      assert.doesNotMatch(texte, /Aucun identifiant|No credentials/);
    } else {
      assert.match(texte, /Aucun identifiant|No credentials/);
      assert.match(texte, /[Ii]nternet/);
      assert.match(texte, /2101 par défaut|2101 by default/);
    }
    await page.evaluate(bloque => {
      Object.defineProperty(navigator, 'clipboard', {configurable:true, value:{
        writeText:async t => { if (bloque) throw new Error('refus'); window.copieRover = t; }
      }});
    }, etat === 'lecture-seule');
    await bouton.click();
    if (etat === 'lecture-seule') {
      assert.match(await panneau.innerText(), /manuellement|manually/);
      assert.doesNotMatch(await panneau.innerText(), /Réglages copiés|Settings copied/);
    } else {
      const copie = await page.evaluate(() => window.copieRover);
      assert.ok(copie.includes(guide.host) && copie.includes(String(guide.port)) && copie.includes(guide.mount));
      assert.match(copie, guide.account ? /Compte NTRIP requis|NTRIP account required/ : /Aucun identifiant|No credentials/);
      assert.match(await panneau.innerText(), /Réglages copiés|Settings copied/);
    }
  });
