// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-hub-vigie-leve-adoption.cjs vigie build/gen/vigie
// Fiche d'une base, « Autres données » : adoption d'un levé absolu selon l'avis du hub (adoption_checks),
// en français et en anglais. Accepté : un accord. À confirmer : la raison, un second accord, « confirm »
// envoyé. Refusé : la raison et un bouton éteint. Refus reçu à l'envoi : dit dans la langue de la page,
// bloc relu. Données fabriquées, aucun hub.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const faux = require('./vigie-bases-faux-hub.cjs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }

const B = '/api/v1/bases/TEST';
const point = [4343000.1, -117000.2, 4655000.3], llh = [47.2, -1.55, 87.3];
const repere = { arp: point, arp_llh: llh, marker: point, marker_llh: llh, l1_pc: null, l1_pc_llh: null };
const leve = { id: 7, mountpoint: 'TEST', status: 'done', computed_at: '2026-12-01T10:00:00.123456+00:00', result: { solution: 'fixée (moyenne des solutions fixées)', solutions: 2880, fixed: 107, hours: 24,
  products: 'IGS', products_kind: 'final', sigma_enu: [0.001, 0.001, 0.003], warnings: [], etrf2000: repere, itrf2020: repere } };
const AVIS = {
  ok: { verdict: 'ok', reasons: [], fr: '', en: '' },
  confirm: { verdict: 'confirm', reasons: ['solutions_differ'], fr: 'raison douteuse d’essai', en: 'doubtful test reason' },
  autre: { verdict: 'confirm', reasons: ['no_second_opinion'], fr: 'autre raison d’essai', en: 'another test reason' },
  essai: { verdict: 'refused', reasons: ['too_short'], fr: 'raison trop court', en: 'too short reason' },
  antenne: { verdict: 'refused', reasons: ['antenna_missing'], fr: 'antenne absente d’essai', en: 'missing antenna test', advice_fr: 'Déclarer l’antenne d’essai', advice_en: 'Declare the test antenna' },
  repere: { verdict: 'confirm', reasons: ['antenna_height_changed'], fr: 'hauteur changée d’essai', en: 'changed height test',
    points: { marker: { verdict: 'refused', reasons: ['marker_height_changed'], fr: 'repère faux d’essai', en: 'wrong marker test', advice_fr: 'Adopter l’ARP', advice_en: 'Adopt the ARP' } } },
  refused: { verdict: 'refused', reasons: ['solutions_disagree'], fr: 'raison de refus d’essai', en: 'refusal test reason' }
};
const REFUS = { error: 'ce levé doit être confirmé : raison du hub', error_en: 'this survey must be confirmed: hub reason', code: 'survey_confirm_required', reasons: ['no_second_opinion'] };
const CHANGE = { error: 'ce levé a changé depuis son affichage : autre raison', error_en: 'this survey has changed since it was displayed: another reason',
  code: 'survey_changed', reasons: ['no_second_opinion'] };
const TEXTES = {
  fr: { autres: 'Données RINEX', adopter: 'Adopter', confirmer: 'Adopter après confirmation', refuse: 'Adoption refusée', refusX: 'Ce levé ne peut pas devenir la position de la base : raison de refus d’essai.',
    douteux: 'Levé à confirmer : raison douteuse d’essai.', quand: 'L’adopter quand même ?', hub: 'raison du hub', change: 'a changé depuis son affichage', fixees: '107 sur 2',
    lancer: 'Lancer un levé absolu', durees: ['24 h (conseillé)', '48 h', '6 h (essai, non adoptable)', '1 h (essai, non adoptable)'], avant: 'il ne peut pas être adopté comme position de la base',
    lance: 'C’est un essai : il ne pourra pas être adopté.', essai: 'Ce levé ne peut pas être adopté.', court: 'ce n’est pas la durée demandée par Centipède' },
  en: { autres: 'RINEX data', adopter: 'Adopt', confirmer: 'Adopt after confirmation', refuse: 'Adoption refused', refusX: 'This survey cannot become the position of the base: refusal test reason.',
    douteux: 'Survey to confirm: doubtful test reason.', quand: 'Adopt it anyway?', hub: 'hub reason', change: 'has changed since it was displayed', fixees: '107 of 2',
    lancer: 'Start an absolute survey', durees: ['24 h (recommended)', '48 h', '6 h (test, not adoptable)', '1 h (test, not adoptable)'], avant: 'it cannot be adopted as the position of the base',
    lance: 'This is a test: it cannot be adopted.', essai: 'This survey cannot be adopted.', court: 'this is not the length Centipède asks for' }
};

(async () => {
  const srv = await faux.demarrer(path.resolve(process.argv[2] || 'c/rtkc-hub/vigie'), path.resolve(process.argv[3] || 'c/rtkc-hub/build/gen/vigie'));
  let nav, controles = 0;
  const ok = (v, quoi) => { controles++; assert.ok(v, quoi); };
  try {
    nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME } : {});
    for (const lg of ['fr', 'en']) {
      const t = TEXTES[lg], erreurs = [], envois = [], questions = [];
      let avis = 'ok', role = 'operator', reponse = { status: 200, json: { adopted: true } }, accords = [], lectures = 0, calcul = leve.computed_at, heures = 24, plusieurs = null, avantLancer = null, textes = null;
      const api = {
        '/api/v1/me': () => ({ id: 1, username: 'essai', role, auth: 'session' }),
        '/api/v1/branding/name': { name: 'Essai' }, '/api/v1/branding': { tagline: '' }, '/api/v1/demo/settings': { enabled: false },
        '/api/v1/overview': { bases: {}, alerts_open: {}, alerts_unacked: {} }, '/api/v1/bases': { items: [{ mountpoint: 'TEST', state: 'active' }] },
        [B]: { mountpoint: 'TEST', identifier: 'Essai', state: 'active', origin: 'local', owner_id: 2, qc_enabled: true, lat: 47.2, lon: -1.55 },
        [B + '/receivers']: { receivers: [] }, [B + '/events']: { events: [], journal_enabled: true }, [B + '/receiver']: { orders: [] },
        [B + '/update-offers']: { offers: [] }, '/api/v1/bases-live': { items: [] }, '/api/v1/users': [], '/api/v1/sessions': [],
        '/api/v1/updates/releases': { releases: [] }, [B + '/tropo']: { enabled: false },
        '/api/v1/ppp/bases/TEST/adoption': { adoptions: [], generation: 1, min_n_serveur: 720 },
        [B + '/surveys']: () => { lectures++; if (plusieurs) return plusieurs; return { ...(avantLancer ? { launch_checks: avantLancer } : {}), surveys: [{ ...leve, computed_at: calcul, result: { ...leve.result, hours: heures, step_s: 30, ...(textes || {}) } }], frame: 'ETRF2000', ...(avis ? { adoption_checks: { 7: AVIS[avis] } } : {}) }; }
      };
      const ctx = await nav.newContext({ locale: lg === 'en' ? 'en-GB' : 'fr-FR', viewport: { width: 1280, height: 900 }, serviceWorkers: 'block' });
      await ctx.addInitScript(l => { try { localStorage.setItem('rtkc.lang', l); } catch { /* page vide */ } }, lg);
      await ctx.route('**/*', r => {
        const req = r.request(), url = new URL(req.url()), f = api[url.pathname];
        if (url.origin !== srv.url) { erreurs.push('sortie ' + url.href); return r.abort(); }
        if (req.method() === 'POST' && url.pathname === '/api/v1/surveys/7/adopt') { envois.push(req.postDataJSON()); return r.fulfill(reponse); }
        if (req.method() === 'POST' && url.pathname === B + '/surveys') { envois.push(req.postDataJSON()); return r.fulfill({ status: 200, json: { id: 8 } }); }
        if (req.method() !== 'GET') { erreurs.push(req.method() + ' ' + url.pathname); return r.abort(); }
        if (url.pathname.startsWith('/vigie/') || url.pathname === '/geo/monde.json') return r.continue();
        return r.fulfill(f === undefined ? { status: 404, json: {} } : { json: typeof f === 'function' ? f() : f });
      });
      const page = await ctx.newPage();
      page.setDefaultTimeout(8000);
      page.on('pageerror', e => erreurs.push(e.message));
      page.on('dialog', d => { questions.push(d.message()); return accords.shift() ? d.accept() : d.dismiss(); });
      const main = page.locator('[data-lang]:not([hidden]) main');
      const ouvrir = async a => {
        avis = a; envois.length = questions.length = 0;
        await page.goto('about:blank');
        await page.goto(srv.url + '/vigie/base.html#TEST/acces');
        await main.getByText(t.autres).first().waitFor();
        await main.getByText('87', { exact: false }).first().waitFor();
      };
      const bouton = nom => main.getByRole('button', { name: nom, exact: true });
      const cliquer = async (nom, oui) => { accords = oui; await bouton(nom).first().click(); };
      const contient = x => main.getByText(x, { exact: false }).first().waitFor();

      await ouvrir('ok');
      await contient(t.fixees);
      ok(await bouton(t.adopter).count() === 2, lg + ' : levé accepté : un bouton par point');
      await cliquer(t.adopter, [true]);
      await page.waitForFunction(() => document.getElementById('vb-annonce'));
      ok(questions.length === 1, lg + ' : levé accepté : une seule question');
      assert.deepEqual(envois, [{ point: 'arp', expected_computed_at: leve.computed_at, expected_frame: 'ETRF2000', expected_reasons: [] }], lg + ' : levé accepté : envoi, avec le calcul montré');

      await ouvrir('confirm');
      await contient(t.douteux);
      ok(await bouton(t.adopter).count() === 0, lg + ' : levé douteux : le bouton dit la confirmation');
      await cliquer(t.confirmer, [true, false]);
      ok(questions.length === 2 && questions[1].includes(AVIS.confirm[lg]) && questions[1].includes(t.quand), lg + ' : la seconde question donne la raison : ' + questions);
      ok(envois.length === 0, lg + ' : second accord non donné : rien envoyé');
      await cliquer(t.confirmer, [true, true]);
      await page.waitForFunction(() => document.getElementById('vb-annonce'));
      assert.deepEqual(envois, [{ point: 'arp', expected_computed_at: leve.computed_at, expected_frame: 'ETRF2000', expected_reasons: ['solutions_differ'], confirm: true }], lg + ' : accord donné : « confirm » envoyé, avec le calcul et les raisons montrés');

      // Levé recalculé depuis l'affichage : le hub le dit, la page montre les nouvelles raisons, l'accord suivant porte sur elles.
      await ouvrir('confirm');
      reponse = { status: 409, json: CHANGE };
      avis = 'autre'; calcul = '2026-12-15T10:00:00+00:00';
      await cliquer(t.confirmer, [true, true]);
      await page.locator('#vb-annonce').getByText(t.change, { exact: false }).waitFor();
      await contient(AVIS.autre[lg]);
      ok(await main.getByText(AVIS.confirm[lg], { exact: false }).count() === 0, lg + ' : levé changé : les anciennes raisons ne sont plus là');
      reponse = { status: 200, json: { adopted: true } };
      envois.length = questions.length = 0;
      await cliquer(t.confirmer, [true, true]);
      await page.waitForFunction(() => document.getElementById('vb-annonce'));
      ok(questions.length === 2 && questions[1].includes(AVIS.autre[lg]), lg + ' : levé changé : la question donne les nouvelles raisons');
      assert.deepEqual(envois, [{ point: 'arp', expected_computed_at: calcul, expected_frame: 'ETRF2000', expected_reasons: ['no_second_opinion'], confirm: true }], lg + ' : levé changé : l’accord porte sur le nouveau calcul');
      calcul = leve.computed_at;

      await ouvrir('refused');
      await contient(t.refusX);
      ok(await bouton(t.refuse).count() === 2 && await bouton(t.refuse).first().isDisabled(), lg + ' : levé refusé : boutons éteints');
      ok(await main.locator('[data-lev-adopter]').count() === 0, lg + ' : levé refusé : aucun envoi possible');
      await page.setViewportSize({ width: 360, height: 800 });
      ok(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), lg + ' : rien ne dépasse à 360 px');
      await page.setViewportSize({ width: 1280, height: 900 });

      // Avis changé (ou absent) depuis l'affichage : le refus du hub est dit et le bloc relu.
      reponse = { status: 409, json: REFUS };
      await ouvrir(null);
      const avant = lectures;
      avis = 'refused';
      await cliquer(t.adopter, [true]);
      await page.locator('#vb-annonce').getByText(t.hub, { exact: false }).waitFor();
      await contient(t.refusX);
      ok(lectures === avant + 1, lg + ' : refus à l’envoi : bloc relu');

      // Durée : dite avant de lancer, à l'annonce, puis avec le résultat.
      reponse = { status: 200, json: { adopted: true } };
      await ouvrir('ok');
      assert.deepEqual(await main.locator('#au-lev-h option').allTextContents(), t.durees, lg + ' : durées proposées');
      ok(await main.locator('#au-lev-h').inputValue() === '24', lg + ' : 24 h d’origine');
      await contient(t.avant);
      for (const x of [t.essai, t.court]) ok(await main.getByText(x, { exact: false }).count() === 0, lg + ' : 24 h de mesures : rien à redire');
      await main.locator('#au-lev-h').selectOption('6');
      await bouton(t.lancer).click();
      await page.locator('#vb-annonce').getByText(t.lance, { exact: false }).waitFor();
      assert.deepEqual(envois, [{ hours: 6 }], lg + ' : essai de 6 h : une demande');
      for (const [h, a, oui, non] of [[6, 'essai', t.essai, t.court], [6, 'confirm', t.court, t.essai], [22.9, 'confirm', t.court, t.essai]]) {
        heures = h;
        await ouvrir(a);
        await contient(oui);
        ok(await main.getByText(non, { exact: false }).count() === 0, lg + ' : ' + h + ' h de mesures, ' + a + ' : un seul des deux messages');
      }
      heures = 24;

      // Refus : ce qu'il faut faire vient du hub, d'après la raison. Repère au sol jugé à part de l'ARP.
      await ouvrir('antenne');
      await contient(AVIS.antenne[lg]);
      await contient(AVIS.antenne['advice_' + lg]);
      ok(await main.getByText(lg === 'fr' ? 'Refaites un levé' : 'Run a new survey', { exact: false }).count() === 0, lg + ' : antenne manquante : pas de conseil de refaire 24 h');
      await ouvrir('repere');
      await contient(AVIS.repere.points.marker[lg]);
      ok(await bouton(t.confirmer).count() === 1 && await bouton(t.refuse).count() === 1, lg + ' : hauteur changée : l’ARP à confirmer, le repère refusé');

      // Avant de lancer : ce qui empêchera d'adopter, et un accord ; un doute se dit sans question.
      avantLancer = [{ code: 'antenna_missing', verdict: 'refused', fr: 'pas d’antenne d’essai', en: 'no test antenna' }];
      await ouvrir('ok');
      await contient(avantLancer[0][lg]);
      await cliquer(t.lancer, [false]);
      ok(questions.length === 1 && questions[0].includes(avantLancer[0][lg]) && envois.length === 0, lg + ' : antenne manquante : rien lancé sans accord');
      await main.locator('[data-lev-antenne]').click();
      ok(await page.evaluate(() => document.activeElement && document.activeElement.id === 'rg-ant'), lg + ' : le bouton mène au réglage de l’antenne');
      await cliquer(t.lancer, [true]);
      await page.waitForFunction(() => document.getElementById('vb-annonce'));
      assert.deepEqual(envois, [{ hours: 24 }], lg + ' : lancé avec accord');
      avantLancer = [{ code: 'radome_not_calibrated', verdict: 'confirm', fr: 'radôme d’essai', en: 'test radome' }];
      await ouvrir('ok');
      await contient(avantLancer[0][lg]);
      await bouton(t.lancer).click();
      await page.waitForFunction(() => document.getElementById('vb-annonce'));
      ok(questions.length === 0 && envois.length === 1, lg + ' : simple doute : dit, sans question');
      avantLancer = null;

      // Un essai court après un bon levé : les deux se voient, avec leurs dates, et le bon reste adoptable.
      const dates = { starts_at: '2026-11-29T10:00:00Z', ends_at: '2026-11-30T10:00:00Z' };
      const deux = (recent, ancien) => ({ frame: 'ETRF2000', surveys: [{ ...leve, ...dates, id: 9 }, { ...leve, ...dates, id: 8, status: 'failed', result: null }, { ...leve, ...dates, id: 7 }],
        adoption_checks: { 9: AVIS[recent], 7: AVIS[ancien] } });
      for (const [recent, ancien, vus] of [['essai', 'ok', 1], ['essai', 'confirm', 1], ['confirm', 'ok', 1], ['ok', 'ok', 0], ['essai', 'refused', 0]]) {
        plusieurs = deux(recent, ancien);
        await ouvrir('ok');
        ok(await main.locator('[data-lev-adopter="7"]').count() === 2 * vus, lg + ' : ' + recent + ' après ' + ancien + ' : ancien levé adoptable');
        ok(await main.getByText(lg === 'fr' ? /Mesures du .*29.* au .*30/ : /Measurements from .*29.* to .*30/).count() === 1 + vus, lg + ' : dates du levé');
      }
      plusieurs = deux('essai', 'ok');
      await ouvrir('ok');
      ok(await main.locator('.c12 div.msg + div.msg').evaluateAll(l => l.length > 0 && l.every(m => m.getBoundingClientRect().top - m.previousElementSibling.getBoundingClientRect().bottom >= 6)), lg + ' : deux encadrés qui se suivent ne se touchent pas');
      accords = [true];
      await main.locator('[data-lev-adopter="7"][data-point="arp"]').click();
      await page.waitForFunction(() => document.getElementById('vb-annonce'));
      ok(envois.length === 1 && envois[0].expected_reasons.length === 0, lg + ' : le bon levé est adopté');
      plusieurs = null;

      // Avertissements et solution dans la langue de la page ; un ancien levé garde ses phrases françaises.
      textes = { warnings: ['phrase de 1.0 h'], warnings_text: [{ code: 'essai', fr: 'phrase de 1,0 h', en: 'sentence of 1.0 h' }] };
      await ouvrir('ok');
      await contient(textes.warnings_text[0][lg]);
      ok(await main.getByText('phrase de 1.0 h').count() === 0, lg + ' : avertissement dans la langue de la page');
      await contient(lg === 'fr' ? 'fixée (moyenne des solutions fixées)' : 'fixed (mean of the fixed solutions)');
      textes = { warnings: ['ancienne phrase'] };
      await ouvrir('ok');
      await contient('ancienne phrase');
      textes = null;

      role = 'viewer';
      await ouvrir('refused');
      ok(await bouton(t.refuse).count() === 0, lg + ' : lecteur : la raison, aucun bouton');
      await contient(t.refusX);
      assert.deepEqual(erreurs, [], lg + ' : ni erreur de script, ni écriture imprévue, ni sortie');
      await ctx.close();
    }
    console.log('adoption d’un levé dans la fiche : ' + controles + ' contrôles et envois vérifiés, français et anglais');
  } finally {
    if (nav) await nav.close();
    await srv.fermer();
  }
})().catch(e => { console.error(e); process.exit(1); });
