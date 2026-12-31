#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async function ({ page, bloc, api, ouvrir }) {
  const erreurs = [];
  let essais = 0;
  await page.addInitScript(() => {
    localStorage.setItem('rtkc.lang', new URLSearchParams(location.search).get('lg') || 'fr');
  });
  async function cas(nom, verifier) {
    essais++;
    try { await verifier(); }
    catch (e) { erreurs.push(nom + ' — ' + e.message); }
  }
  async function voir(nom, lg) {
    await ouvrir(nom + '.html?lg=' + lg);
    assert.equal(await page.locator('html').getAttribute('lang'), lg);
  }
  async function etat(attendu) {
    const bilan = bloc.locator('main .bilan-page');
    await bilan.waitFor();
    assert.ok((await bilan.innerText()).trim());
    assert.equal(await bilan.getAttribute('data-etat') || '', attendu);
  }

  const rovers = [4, 5].map((quality, i) => ({
    session_id: i + 1, software: 'R' + i, mountpoint: 'TEST', lat: 46 + i, lon: 2 + i, quality, duration_s: 120
  }));
  api['/api/v1/rovers'] = rovers;
  api['/api/v1/rovers/motion'] = { enabled: true, rovers: rovers.map(r => ({
    session_id: r.session_id, medium: 'terre', kind: 'voiture', kind_label: 'Voiture', alt_m: 150, speed_kmh: 20
  })) };
  api['/api/v1/rovers/map'] = { features: [] };
  api['/api/v1/rovers/browse'] = { grand: false };
  for (const rover of rovers) {
    api['/api/v1/rovers/' + rover.session_id] = { session: rover, track: [], flags: [] };
  }
  api['/api/v1/moderation/flags'] = [];
  api['/api/v1/rover/devices'] = { devices: [{ id: 'test', name: 'TEST', open_sessions: 1 }] };
  api['/api/v1/rover-accounts'] = {
    accounts: [], summary: { total: 0, active: 0, suspended: 0 }, matched: 0, reserve_all: false, reserved: []
  };

  async function filtres(lg, carte) {
    await voir(carte ? 'rovers-carte' : 'rovers', lg);
    const prefixe = carte ? 'c' : '';
    const pli = bloc.locator('details.rv-filtres:has(#' + prefixe + 'alta)');
    const titre = pli.locator('summary');
    await titre.waitFor();
    async function ouvrirPli() {
      if (!await pli.evaluate(e => e.open)) await titre.click();
    }
    async function saisir(id, valeur) {
      await ouvrirPli();
      const champ = pli.locator('#' + prefixe + id);
      await champ.fill(valeur);
      await champ.blur();
    }
    async function verifier(n) {
      if (await pli.evaluate(e => e.open)) await titre.click();
      const texte = await titre.innerText();
      if (n) assert.ok(texte.includes(n + (lg === 'en' ? ' active' : n === 1 ? ' actif' : ' actifs')), texte);
      else assert.doesNotMatch(texte, /\d+ acti/);
      assert.equal(await pli.evaluate(e => e.open), false);
    }
    await verifier(0);
    await saisir('alta', '100');
    await verifier(1);
    await saisir('altb', '500');
    await verifier(1);
    await saisir('vitb', '50');
    await verifier(2);
    if (!carte) {
      await ouvrirPli();
      await pli.locator('[role="group"]').first().locator('a').nth(1).click();
      await verifier(3);
    }
    await saisir('alta', '-50');
    await saisir('altb', '3000');
    await saisir('vitb', '300');
    await verifier(carte ? 0 : 1);
  }

  async function fiche(lg, width) {
    await voir('rovers', lg);
    const anglais = lg === 'en';
    const liste = bloc.locator('#rv-liste');
    const lien = liste.getByRole('link', { name: anglais ? 'R0 — Open rover details' : 'R0 — Ouvrir la fiche' });
    const filtre = bloc.locator('#tri');
    const choix = bloc.locator('#rv-fiche');
    const panneau = bloc.locator('#fiche');
    await lien.waitFor();
    assert.equal(await lien.getAttribute('href'), '#1');
    assert.match(await lien.evaluate(e => getComputedStyle(e).textDecorationLine), /underline/);
    await filtre.selectOption({ index: 5 });
    const focalise = sel => page.waitForFunction(s => document.activeElement.matches(s), sel);
    async function verifier(id) {
      await page.waitForURL(url => url.hash === '#' + id);
      await panneau.getByRole('button', { name: anglais ? 'Cut the session' : 'Couper la session' }).waitFor();
      assert.equal(await panneau.getByRole('heading').innerText(), (anglais ? 'Rover, session no. ' : 'Rover, session n° ') + id);
      await focalise('#fiche');
    }
    async function fermer() {
      await panneau.getByRole('button', { name: anglais ? 'Close' : 'Fermer' }).press('Enter');
      await panneau.waitFor({ state: 'detached' });
      assert.equal(new URL(page.url()).hash, '');
      assert.equal(new URL(page.url()).searchParams.get('lg'), lg);
      assert.equal(await filtre.evaluate(e => e.selectedIndex), 5);
    }
    await lien.focus();
    await page.keyboard.press('Shift+Tab');
    await page.keyboard.press('Tab');
    await focalise('#rv-liste a[href="#1"]');
    await page.keyboard.press('Enter');
    await verifier(1);
    await fermer();
    await focalise('#rv-liste a[href="#1"]');

    const option = choix.locator('option', { hasText: /^R1 · / });
    await choix.selectOption({ index: await option.evaluate(e => e.index) });
    await verifier(2);
    await fermer();
    await focalise('#rv-fiche');

    if (width === 1440) {
      await liste.locator('tbody tr:has(a[href="#1"])').locator('td').nth(1).click();
      await verifier(1);
      await page.goBack();
      await panneau.waitFor({ state: 'detached' });
      await page.goForward();
      await verifier(1);
    }
  }

  for (const lg of ['fr','en']) for (const width of [390,1440]) {
    const vue = lg + ' ' + width + ' px · ';
    await page.setViewportSize({ width, height: 900 });
    await cas(vue + 'connexions et proportion fixée', async () => {
      await voir('rovers', lg);
      await etat('');
      const bilan = bloc.locator('.rv-chiffres');
      assert.match(await bilan.innerText(), /50[,.]0\s*%/);
      assert.equal(await bilan.locator(':scope > span').evaluate(e => e.style.color), 'var(--okt)');
    });
    await cas(vue + 'carte des sessions', async () => {
      await voir('rovers-carte', lg);
      await etat('');
    });
    await cas(vue + 'sessions superposées sur la carte locale', async () => {
      const origine = api['/api/v1/rovers'];
      const visites = [];
      const observer = (r) => { if (new URL(r.url()).pathname === '/api/v1/rovers/browse') visites.push(r.url()); };
      page.on('request', observer);
      api['/api/v1/rovers'] = origine.map(r => ({ ...r, lat: 46, lon: 2, software: 'Récepteur' }));
      try {
        await voir('rovers-carte', lg);
        const carte = bloc.locator('svg[data-rv-local]'), cadre = bloc.locator('[data-zoom-cadre]');
        const groupe = carte.getByRole('button', { name: /2 rovers/ });
        const liste = cadre.locator('[data-amas-liste]');
        await groupe.press('Enter');
        const liens = liste.getByRole('link');
        assert.equal(await liens.count(), 2);
        assert.equal(await liens.nth(0).getAttribute('href'), 'rovers.html#1');
        assert.equal(await liens.nth(1).getAttribute('href'), 'rovers.html#2');
        assert.notEqual(await liens.nth(0).innerText(), await liens.nth(1).innerText());
        assert.ok(await liens.first().evaluate(e => document.activeElement === e));
        assert.ok(await liste.evaluate(el => el.getBoundingClientRect().right <= el.parentElement.getBoundingClientRect().right + 1));
        await liens.first().press('Escape');
        await liste.waitFor({ state: 'detached' });
        assert.ok(await groupe.evaluate(e => document.activeElement === e));

        const demandes = visites.length;
        const zoom = cadre.locator('[data-zoom-action=plus]');
        const avant = await carte.getAttribute('viewBox');
        await zoom.press('Enter');
        assert.notEqual(await carte.getAttribute('viewBox'), avant);
        await page.waitForTimeout(450);
        assert.equal(visites.length, demandes, 'zoom local sans relecture des mailles');
        await groupe.press('Space');
        await liens.nth(1).press('Enter');
        await page.waitForURL(/rovers\.html#2$/);
      } finally {
        api['/api/v1/rovers'] = origine;
        page.off('request', observer);
      }
    });
    await cas(vue + 'carte agrégée', async () => {
      api['/api/v1/rovers/browse'] = {
        grand: true, total: 2000, visibles: 2000, en_mer: 0, proches: 2000, sans_position: 0,
        zone: ['', '', ''], mouvement: { enabled: true }, emprise: [1, 45, 4, 48], mailles: [[2,46,2000]],
        milieux: { terre: 2000 }, types: [['voiture', 'Voiture', 2000]], par_pays: [['FR', 'France', 'France', 2000]]
      };
      try {
        await voir('rovers-carte', lg);
        await etat('');
        await bloc.locator('[data-cellule]').first().waitFor({ state: 'attached' });
      } finally { api['/api/v1/rovers/browse'] = { grand: false }; }
    });
    await cas(vue + 'filtres de la liste', () => filtres(lg, false));
    await cas(vue + 'fiche depuis la liste au clavier', () => fiche(lg, width));
    await cas(vue + 'filtres de la carte', () => filtres(lg, true));
    await cas(vue + 'accès des rovers ouvert', async () => {
      await voir('rovers-comptes', lg);
      await etat('');
    });
    await cas(vue + 'aucun signalement', async () => {
      await voir('rovers-moderation', lg);
      await etat('');
    });
    await cas(vue + 'nombre d’appareils actifs', async () => {
      await voir('appareils', lg);
      await etat('');
    });
  }
  assert.equal(erreurs.length, 0, erreurs.join('\n'));
  console.log(essais + ' scénarios vérifiés.');
}).catch(e => { console.error(e); process.exitCode = 1; });
