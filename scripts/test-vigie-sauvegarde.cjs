#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-sauvegarde.cjs vigie build/gen/vigie
// L’agent et les réponses HTTP sont simulés. Aucune sauvegarde de la machine.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const dir = path.resolve(process.argv[2] || 'c/rtkc-hub/vigie');
const essai = require(path.resolve(dir, '../../../scripts/vigie-ergonomie.cjs'));

const piece = {chemin:'/api/v1/host/backups/'+'a'.repeat(32), nom:'Hub-20261118-v1.7.3.tar.gz', contenu:'copie fictive'};
essai(async function ({ page, bloc, api, ouvrir, erreurs }) {
  const route = '/api/v1/host/backups', id = 'a'.repeat(32), suivant = 'b'.repeat(32);
  const tranche = 2 * 1024 * 1024, ancre = '20261118-0315';
  const date = '2026-11-18T03:15:00Z', metadata = { date, version: 'v1.7.3', bases: 17, comptes: 23 };
  const apres = seconds => Math.floor(Date.now() / 1000) + seconds;
  const archive = (action, opts = {}) => ({ action, state: 'done', step: 'ready', percent: 100,
    expires: apres(600), id, metadata, ...opts });
  const initial = () => ({
    free: 8e9, needed: 2e9, available: true, max: 9663676416, task: null,
    nightly: [{ id: ancre, date, size: 2e6 }, { id: '20261117-0300', date: '2026-11-17T03:00:00Z', size: 1e6 }]
  });
  const main = bloc.locator('main'), barre = main.locator('[role="progressbar"]');
  const message = main.locator('[role="alert"]');
  const copie = main.locator('.sauvegarde .p.c6 button');
  const lignes = main.locator('.sauv-nuits li'), fichier = main.locator('#sauv-fichier');
  const lien = main.locator('a[download]'), valider = main.locator('.sauv-suivi button');
  let etat, envois, segments, lectures, unePanne, refus, telechargements, sortie;
  let nombre = 0;
  const echecs = [];
  async function cas(nom, action) {
    nombre++;
    etat = initial(); envois = []; segments = []; lectures = 0; unePanne = false; refus = 0;
    telechargements = []; sortie = false;
    api['/api/v1/me'].role = 'admin';
    try { await action(); }
    catch (e) { echecs.push(nom + ' — ' + e.message); }
  }
  await page.addInitScript(() => {
    const langue = new URLSearchParams(location.search).get('lg');
    if (langue) localStorage.setItem('rtkc.lang', langue);
  });
  page.on('download', fichier => telechargements.push(new URL(fichier.url()).pathname));
  await page.route('**/api/v1/host/backups**', async r => {
    const req = r.request(), url = new URL(req.url());
    if (url.origin !== new URL(page.url()).origin) return r.fallback();
    if (req.method() === 'GET' && url.pathname === route) {
      lectures++;
      if (etat.mfa) return r.fulfill({status:403,json:{code:'mfa_enrolment_required'}});
      if (sortie && etat.task?.action === 'restore') {
        sortie = false;
        return r.fulfill({ status: 401, json:{code:'unauthorized'} });
      }
      if (unePanne) { unePanne = false; return r.fulfill({ status: 502, body: '' }); }
      return r.fulfill({ json: etat });
    }
    if (req.method() === 'GET' && url.pathname === piece.chemin) return r.continue();
    if (req.method() === 'POST' && url.pathname === route) {
      const obj = req.postDataJSON();
      envois.push(obj);
      if (refus) return r.fulfill({ status: refus, json: { code: 'test' } });
      if (obj.action === 'restore') etat.task = archive('restore', { id: suivant, step: 'restart', metadata: null, expires: 0 });
      else if (obj.action !== 'upload') etat.task = archive(obj.action);
      return r.fulfill({ status: 202, json: { id: obj.action === 'restore' ? suivant : id } });
    }
    if (req.method() === 'POST' && url.pathname === route + '/' + id) {
      const offset = Number(url.searchParams.get('offset')), headers = req.headers();
      const octets = req.postDataBuffer()?.length || Number(headers['content-length']);
      segments.push([offset, octets, headers['content-type']]);
      if (offset + octets === envois.at(-1).size) etat.task = archive('preview');
      return r.fulfill({ json: { id } });
    }
    erreurs.push(req.method() + ' ' + url.pathname);
    return r.abort();
  });
  await page.route('**/api/v1/auth/login', async r => {
    if (r.request().method() !== 'POST' || new URL(r.request().url()).origin !== new URL(page.url()).origin) return r.fallback();
    return r.fulfill({json:{ok:true}});
  });
  async function ouvrirPage(lg, nom = 'sauvegarde') {
    await ouvrir(nom + '.html?lg=' + lg);
    assert.equal(await page.locator('html').getAttribute('lang'), lg);
    if (nom === 'sauvegarde' && api['/api/v1/me'].role === 'admin') await fichier.waitFor({ state: 'attached' });
  }
  async function largeur() {
    assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth + 1), true,
      'aucun débordement horizontal');
  }
  for (const lg of ['fr','en']) for (const width of [390,1440]) {
    const vue = lg + ' ' + width + ' px · ', fr = lg === 'fr';
    await page.setViewportSize({ width, height: 900 });
    await cas(vue + 'navigation et espace', async () => {
      await ouvrirPage(lg);
      await bloc.locator('nav a[href="mises-a-jour.html"] + a[href="sauvegarde.html"][aria-current="page"]').waitFor();
      assert.equal(await copie.innerText(), fr ? 'Sauvegarder sur mon ordinateur' : 'Back up to my computer');
      assert.match(await main.innerText(), fr ? /mots de passe et les clés du hub/ : /passwords and keys/);
      assert.match(await main.innerText(), fr ? /3 Mo/ : /3 MB/);
      assert.equal(await lignes.count(), 2);
      assert.match(await lignes.first().innerText(), /2026/);
      await largeur();
    });
    await cas(vue + 'contenu de la copie et choix du détail', async () => {
      etat.nightly[0].measurements = false;
      etat.nightly[1].measurements = true;
      await ouvrirPage(lg);
      const option = main.locator('#sauv-mesures');
      assert.equal(await option.count(), 1);
      assert.match(await main.locator('#sauv-effet').innerText(), fr ? /résumés horaires/ : /hourly summaries/);
      assert.match(await main.innerText(), fr ? /rapports quotidiens/ : /daily reports/);
      assert.equal(await option.isChecked(), false);
      assert.match(await lignes.first().innerText(), fr ? /Sans mesures détaillées/ : /Without detailed measurements/);
      assert.match(await lignes.last().innerText(), fr ? /Avec mesures détaillées/ : /With detailed measurements/);
      await largeur();
      await option.check();
      await Promise.all([page.waitForEvent('download', {timeout:4500}), copie.click()]);
      await lien.waitFor();
      assert.deepEqual(envois, [{action:'backup', measurements:true}]);
      assert.equal(await option.isChecked(), false, 'choix limité à cette copie');
      await largeur();
    });
    await cas(vue + 'restauration sans mesures', async () => {
      etat.task = archive('preview', {metadata:{...metadata, measurements:false}});
      await ouvrirPage(lg);
      const absence = fr ? /Sans mesures détaillées/ : /Without detailed measurements/;
      assert.match(await main.locator('.sauv-contenu').innerText(), absence);
      assert.match(await lignes.first().innerText(), fr ? /Détail inconnu/ : /Details unknown/);
      await valider.click();
      const confirmation = page.getByRole('dialog');
      assert.match(await confirmation.innerText(), absence);
      assert.match(await confirmation.innerText(), fr ? /résumés horaires/ : /hourly summaries/);
      await confirmation.locator('.pied button').first().click();
      await confirmation.waitFor({state:'detached'});
      assert.deepEqual(envois, []);
      await largeur();
    });
    await cas(vue + 'reprises du banc isolé', async () => {
      await ouvrirPage(lg);
      const bilans = main.locator('#sauv-bilans'), res = main.locator('#sauv-resultats');
      const avant = {format:'rtkc-exercice-1', copie:'hub-20261117-0300.sql.gz', sha256:'a'.repeat(64),
        version:'1.0.0', donnees_s:1794884400, exercice_s:1794990000, integrite:true, restauration_s:32.6, corrections_s:51};
      const apres = {...avant, copie:'hub-20261118-0315.sql.gz', sha256:'b'.repeat(64),
        donnees_s:1794971700, corrections_s:null};
      const fichier = x => ({name:'bilan.json', mimeType:'application/json', buffer:Buffer.from(JSON.stringify(x))});
      await bilans.setInputFiles([fichier(apres), fichier(avant)]);
      await res.locator('li').nth(1).waitFor();
      assert.match(await res.locator('p strong').innerText(), /hub-20261117/);
      assert.match(await res.locator('li').first().innerText(), /5 h 5 min/);
      assert.match(await res.locator('li').first().innerText(), fr ? /Reprise partielle/ : /Partial recovery/);
      assert.doesNotMatch(await res.locator('li').first().innerText(), /51 s/);
      assert.match(await res.locator('li').last().innerText(), fr ? /1 j 5 h[\s\S]*32,6 s.*51 s/ : /1 d 5 h[\s\S]*32\.6 s.*51 s/);
      await largeur();
      await bilans.setInputFiles([fichier({...apres,integrite:false,restauration_s:null})]);
      await res.getByText(fr ? /Aucune reprise/ : /No complete recovery/).waitFor();
      assert.doesNotMatch(await res.innerText(), /20261117/);
      await bilans.setInputFiles([fichier(avant), fichier({...apres,sha256:avant.sha256})]);
      await res.locator('li').nth(1).waitFor();
      assert.match(await res.locator('p strong').innerText(), /hub-20261117/);
      for (const lot of [[avant,apres,avant],[{...avant,integrite:false}],[{...avant,integrite:'false'}],[{...avant,corrections_s:2}]]) {
        await bilans.setInputFiles(lot.map(fichier));
        await res.getByText(fr ? /Sélection invalide/ : /Invalid or ambiguous/).waitFor();
        assert.equal(await res.locator('li').count(),0);
      }
      assert.deepEqual(envois, []);
    });
    await cas(vue + 'place insuffisante', async () => {
      etat.free = 1e9;
      await ouvrirPage(lg);
      assert.ok(await copie.isDisabled());
      assert.ok(await fichier.isDisabled());
      assert.match(await message.innerText(), fr ? /1 Go.*2 Go/ : /1 GB.*2 GB/);
      assert.equal(envois.length, 0);
    });
    await cas(vue + 'volume PostgreSQL insuffisant à la restauration', async () => {
      etat.task = archive('preview', { free: 1e9, needed: 4e9 });
      await ouvrirPage(lg);
      assert.ok(await valider.isDisabled());
      assert.match(await message.innerText(), fr ? /1 Go.*4 Go/ : /1 GB.*4 GB/);
      assert.equal(envois.length, 0);
    });
    await cas(vue + 'agent absent', async () => {
      etat.available = false;
      etat.at = apres(-600);
      await ouvrirPage(lg);
      assert.match(await main.innerText(), fr ? /service de la machine ne répond pas.*5 minutes/ : /service on the machine is not responding.*5 minutes/);
      assert.ok(await copie.isDisabled());
      assert.ok(await lignes.first().locator('button').first().isDisabled());
    });
    await cas(vue + 'sauvegarde immédiate', async () => {
      await ouvrirPage(lg);
      const [copieLocale] = await Promise.all([page.waitForEvent('download',{timeout:4500}),copie.click()]);
      await lien.waitFor();
      assert.equal(copieLocale.suggestedFilename(),piece.nom);
      assert.equal(await require('node:fs/promises').readFile(await copieLocale.path(),'utf8'),piece.contenu);
      assert.ok(await lien.evaluate(a => document.activeElement === a), 'lien de secours au clavier');
      if (fr && width === 390) {
        assert.match(await main.innerText(), /Aucun téléchargement complet/);
        etat.last_download_utc = '2024-07-26T14:00:00Z';
        await main.getByText(/Dernière sauvegarde téléchargée.*2024/).first().waitFor();
        assert.equal(await lien.count(),1);
      }
      await page.reload();
      await lien.waitFor();
      assert.deepEqual(telechargements, [route + '/' + id], 'un seul envoi, aucun nouvel envoi au rechargement');
      assert.deepEqual(envois, [{ action: 'backup' }]);
      assert.equal(await lien.getAttribute('href'), route + '/' + id);
      assert.equal(await barre.getAttribute('aria-valuenow'), '100');
      await largeur();
    });
    await cas(vue + 'téléchargement de nuit', async () => {
      await ouvrirPage(lg);
      await Promise.all([page.waitForEvent('download',{timeout:4500}),lignes.first().locator('button').first().click()]);
      await lien.waitFor();
      assert.deepEqual(telechargements,[piece.chemin]);
      assert.ok(await lien.evaluate(a => document.activeElement === a));
      assert.deepEqual(envois, [{ action: 'download', source: ancre }]);
      assert.equal(await lien.getAttribute('href'), route + '/' + id);
      assert.equal(await valider.count(), 0);
    });
    await cas(vue + 'aperçu, annulation et restauration', async () => {
      await ouvrirPage(lg);
      await lignes.first().locator('button').last().click();
      await valider.waitFor();
      const detail = await main.locator('.sauv-contenu').innerText();
      for (const texte of ['2026','v1.7.3','17','23']) assert.ok(detail.includes(texte), texte);
      await largeur();
      const dialog = page.getByRole('dialog');
      await valider.click();
      assert.match(await dialog.innerText(), fr ? /reconnecter avec un compte de cette sauvegarde/ : /sign in again with an account from this backup/);
      await dialog.locator('.pied button').first().click();
      await dialog.waitFor({ state: 'detached' });
      assert.deepEqual(envois, [{ action: 'preview', source: ancre }]);
      await valider.click();
      await dialog.locator('.pied button').last().click();
      await main.getByText(fr ? 'Restauration terminée.' : 'Restore complete.', { exact: true }).waitFor();
      assert.deepEqual(envois.at(-1), { action: 'restore', source: id, confirm: true });
      assert.equal(envois.length, 2);
    });
    await cas(vue + 'chargement et découpe', async () => {
      await ouvrirPage(lg);
      const size = tranche + 103;
      await fichier.setInputFiles({ name: 'hub.tar.gz', mimeType: 'application/gzip', buffer: Buffer.alloc(size, 65) });
      await valider.waitFor();
      assert.deepEqual(envois, [{ action: 'upload', size }]);
      assert.deepEqual(segments, [[0, tranche, 'application/octet-stream'], [tranche, 103, 'application/octet-stream']]);
      assert.equal(await lien.count(), 0);
    });
    await cas(vue + 'refus avant envoi', async () => {
      etat.max = 32;
      await ouvrirPage(lg);
      await fichier.setInputFiles({ name: 'hub.tar.gz', mimeType: 'application/gzip', buffer: Buffer.alloc(33) });
      assert.match(await message.innerText(), fr ? /trop volumineux/ : /too large/);
      assert.deepEqual(envois, []);
    });
    await cas(vue + 'expiration', async () => {
      etat.task = archive('backup', { expires: apres(-1) });
      await ouvrirPage(lg);
      assert.equal(await lien.count(), 0);
      assert.match(await main.innerText(), fr ? /expiré/ : /expired/);
      // Réponses du vrai hub, puis de l’agent : une copie réussie n’est jamais montrée en échec.
      for (const expires of [apres(-1), 0]) for (const action of ['backup', 'preview']) {
        etat.task = archive(action, { state: 'failed', error: 'expired', expires });
        await ouvrirPage(lg);
        assert.match(await main.innerText(), fr ? /expiré/ : /expired/);
        assert.equal(await main.locator('#sauv-progression').count(), 0);
        assert.equal(await message.count(), 0);
      }
      // Une demande refusée avant de commencer reste un échec.
      etat.task = archive('backup', { state: 'failed', step: 'wait', error: 'expired', expires: 0, metadata: null });
      await ouvrirPage(lg);
      assert.equal(await main.locator('#sauv-progression').count(), 1);
    });
    for (const [error, texte] of [['invalid', fr ? /endommagé/ : /damaged/],
      ['incomplete',fr ? /incomplète/ : /incomplete/], ['newer',fr ? /plus récente/ : /newer version/]]) {
      await cas(vue + error, async () => {
        etat.task = archive('preview', { state: 'failed', step: 'check', error, metadata: null, percent: 73 });
        await ouvrirPage(lg);
        assert.match(await message.innerText(), texte);
        assert.equal(await valider.count(), 0);
        assert.equal(await barre.getAttribute('aria-valuenow'), '73');
      });
    }
    await cas(vue + 'conflit de demande', async () => {
      refus = 409;
      await ouvrirPage(lg);
      await copie.click();
      assert.match(await message.innerText(), fr ? /déjà en cours/ : /in progress/);
      assert.equal(envois.length, 1);
    });
    for (const role of ['owner','operator','viewer']) {
      await cas(vue + role, async () => {
        api['/api/v1/me'].role = role;
        await ouvrirPage(lg);
        await main.getByText(fr ? /réservée à l’administrateur/ : /administrators only/).waitFor();
        assert.equal(await bloc.locator('a[href="sauvegarde.html"]').count(), 0);
        assert.equal(await main.locator('button,input').count(), 0);
        assert.equal(lectures, 0);
      });
    }
  }
  await cas('réserver aussi la place de la copie de travail', async () => {
    etat.needed = 1024;
    etat.free = 1200;
    await ouvrirPage('fr');
    await fichier.setInputFiles({ name: 'hub.tar.gz', mimeType: 'application/gzip', buffer: Buffer.alloc(100) });
    assert.match(await message.innerText(), /Place insuffisante/);
    assert.deepEqual(envois, []);
  });
  await cas('préparation par un autre administrateur', async () => {
    etat.task = archive('preview', { actor: 2 });
    await ouvrirPage('fr');
    assert.match(await main.innerText(), /autre administrateur/);
    assert.equal(await valider.count(), 0);
  });
  await cas('métadonnées partielles', async () => {
    etat.task = archive('preview', { metadata: { version: 'v1.7.3', date } });
    await ouvrirPage('fr');
    assert.match(await message.innerText(), /incomplète/);
    assert.equal(await valider.count(), 0);
  });
  await cas('rechargement et coupure pendant le redémarrage', async () => {
    etat.task = archive('restore', { state: 'running', step: 'restart', percent: 85, metadata: null });
    await ouvrirPage('fr');
    assert.equal(await barre.getAttribute('aria-valuenow'), '85');
    await page.reload();
    await barre.waitFor();
    assert.equal(await barre.getAttribute('aria-valuenow'), '85');
    unePanne = true;
    await main.getByText(/Le hub redémarre/).waitFor();
    etat.task = archive('restore', { expires: 0 });
    await main.getByText('Restauration terminée.', { exact: true }).waitFor();
    assert.deepEqual(envois, []);
  });
  for (const lg of ['fr','en']) {
    const fr = lg === 'fr';
    await page.setViewportSize({width:390,height:780});
    await cas(lg+' · premier démarrage et double authentification', async () => {
      etat.available = false;
      await ouvrirPage(lg);
      assert.match(await main.innerText(),fr ? /service de sauvegarde se prépare/ : /backup service is starting/);
      assert.ok(await copie.isDisabled());
      etat.mfa = true;
      await ouvrir('sauvegarde.html?lg='+lg);
      await main.locator('a[href="compte.html"]').waitFor({timeout:2000});
      assert.match(await main.innerText(),fr ? /double authentification/ : /two-factor authentication/);
      assert.equal(await main.locator('button,input').count(),0);
      assert.deepEqual(envois,[]);
    });
    await cas(lg+' · noms des copies, place, aide et dernier téléchargement', async () => {
      Object.assign(etat.nightly[0],{kind:'before_update',id:'avant-maj-20261118-031500'});
      Object.assign(etat.nightly[1],{kind:'before_restore',id:'avant-restauration-20261117-030000',settings:true});
      etat.last_download_utc = '2024-07-26T14:00:00Z';
      etat.task = archive('preview',{upgrade:true,skipped:['antenne (1).atx','<test>.txt']});
      await ouvrirPage(lg);
      assert.match(await main.innerText(),fr ? /Il reste 8 Go. Une sauvegarde demande 2 Go/ : /8 GB free. A backup needs 2 GB/);
      assert.match(await lignes.first().innerText(),fr ? /avant la mise à jour/i : /before the update/i);
      assert.match(await lignes.last().innerText(),fr ? /avant la restauration.*réglages de cette date/i : /before the restore.*settings saved at that time/i);
      assert.match(await lignes.first().innerText(),fr ? /Restaurer cette copie/ : /Restore this copy/);
      const texte = await main.innerText();
      for (const mot of ['2024','antenne (1).atx','<test>.txt',fr ? 'mise à niveau' : 'upgraded']) assert.ok(texte.includes(mot),mot);
      assert.equal(await main.locator('test').count(),0);
      assert.ok(await main.locator('a[href*="exploitation.md#"]').count());
      await largeur();
    });
    for (const action of ['preview','download']) {
      await cas(lg+' · dixième copie · '+action,async () => {
        etat.nightly = Array.from({length:14},(_,i) => ({...etat.nightly[0],id:'202611'+(30-i)+'-0315'}));
        await ouvrirPage(lg);
        const cible = action === 'preview' ? valider : lien;
        const visible = el => el === document.activeElement && el.getBoundingClientRect().top >= 0 &&
          el.getBoundingClientRect().bottom <= innerHeight;
        await lignes.nth(9).locator('button').nth(action === 'preview' ? 1 : 0).click();
        await barre.waitFor();
        assert.ok(await main.locator('.sauv-suivi').evaluate(visible), 'suivi visible et actif');
        await cible.waitFor();
        assert.ok(await cible.evaluate(visible),'suite visible et active');
        assert.equal(envois[0].source, etat.nightly[9].id);
        await largeur();
      });
    }
    await cas(lg+' · progression douce bornée et opération longue',async () => {
      etat.task = archive('backup',{state:'running',step:'database',percent:10});
      await ouvrirPage(lg);
      assert.equal(await barre.getAttribute('aria-valuenow'),'10');
      await page.evaluate(() => {const t = Date.now; Date.now = () => t() + 180000;});
      await main.getByText(fr ? /Toujours en cours/ : /Still in progress/).waitFor({timeout:2600});
      const n = Number(await barre.getAttribute('aria-valuenow'));
      assert.ok(n > 10 && n < 50, String(n));
      etat.task = archive('backup',{state:'running',step:'files',percent:50});
      await main.getByText(fr ? /Fichiers et réglages/ : /Files and settings/).waitFor();
      assert.ok(Number(await barre.getAttribute('aria-valuenow')) >= 50);
    });
    await cas(lg+' · compte de la sauvegarde après restauration',async () => {
      etat.task = archive('preview'); sortie = true;
      await ouvrirPage(lg);
      await valider.click();
      await page.getByRole('dialog').locator('.pied button').last().click();
      await page.waitForURL(/connexion\.html/);
      await bloc.locator('#login-id').waitFor();
      assert.match(await bloc.innerText(),fr ? /mot de passe de la sauvegarde/ : /password from the backup/);
      await bloc.locator('#login-id').fill('administrateur');
      await bloc.locator('#login-mdp').fill('simule-uniquement');
      await bloc.locator('#login-mdp').press('Enter');
      await page.waitForURL(/sauvegarde\.html/);
      await main.getByText(fr ? 'Restauration terminée.' : 'Restore complete.',{exact:true}).waitFor();
      assert.equal(envois.length,1);
      await page.goto(new URL('connexion.html#expiree',page.url()).href);
      await bloc.locator('#login-id').waitFor();
      assert.doesNotMatch(await bloc.innerText(),fr ? /mot de passe de la sauvegarde/ : /password from the backup/);
    });
    await cas(lg+' · erreurs de restauration et services annexes',async () => {
      for (const [error,mot] of [['rolled_back',fr ? /état précédent/ : /previous state/],
        ['setting',/SMTP_URL/],['restart',/5 minutes/],['tunnel',/VPN/]]) {
        etat.task = archive('restore',{state:'failed',error,setting:'SMTP_URL',metadata:null});
        await ouvrirPage(lg);
        assert.match(await message.innerText(),mot);
      }
      etat.task = archive('restore',{services:['ginan','vbsd']});
      await ouvrirPage(lg);
      assert.match(await main.innerText(),/ginan.*vbsd/);
    });
  }
  api['/api/v1/host'] = { agent_configured: true, last: { at: new Date().toISOString(), data: {} },
    state: { inventory: { backup: { configured: true, ok: false } } } };
  for (const nom of ['serveur','accueil']) {
    await cas('liens depuis ' + nom, async () => {
      await ouvrirPage('fr', nom);
      const liens = main.locator('a[href="sauvegarde.html"]');
      await liens.first().waitFor();
      if (nom === 'serveur') {
        await main.locator('.aut a[href="sauvegarde.html"]').waitFor();
        assert.doesNotMatch(await main.innerText(), /systemctl start rtkc-hub-backup/);
      }
      api['/api/v1/me'].role = 'viewer';
      await ouvrirPage('en', nom);
      assert.equal(await liens.count(), 0);
    });
  }
  await cas('copie de nuit en échec, cause et date',async () => {
    const b = api['/api/v1/host'].state.inventory.backup;
    // Textes écrits par deploy/host/rtkc-hub-backup.sh.
    for (const error of ["rien n'est monté sur /mnt/nuit (clé USB ou partage débranché ?)",
      'archive impossible à écrire dans /mnt/nuit (support en lecture seule ou plein ?)']) {
      Object.assign(b,{at_utc:'2025-11-27T05:30:00Z',error});
      await ouvrirPage('fr');
      assert.match(await main.innerText(),/Vérifiez que le dossier de sauvegarde est accessible/,error);
      assert.ok(!(await main.innerText()).includes('/mnt/nuit'));
      await ouvrirPage('en');
      assert.match(await main.innerText(),/Check that the backup folder is accessible/,error);
    }
    b.error = "plus d'espace sur le disque";
    await ouvrirPage('fr');
    const texte = await main.innerText();
    assert.match(texte,/2025/);
    assert.match(texte,/copie de nuit.*échoué/i);
    assert.match(texte,/place insuffisante/i);
    assert.match(texte,/Téléchargez une sauvegarde et rangez-la sur un autre appareil/);
  });
  await cas('seuls les téléchargements entiers de moins de trente jours comptent',async () => {
    const b = api['/api/v1/host'].state.inventory.backup;
    Object.assign(b,{configured:true,ok:true,remote:false});
    const alerte = /Vos sauvegardes sont seulement sur cette machine/;
    etat.task = archive('backup');
    await ouvrirPage('fr','serveur');
    await main.locator('.aut').waitFor();
    assert.match(await main.innerText(),alerte);
    etat.last_download_utc = new Date(Date.now() - 29*86400000).toISOString();
    await ouvrirPage('fr','serveur');
    await main.locator('.aut').waitFor();
    assert.doesNotMatch(await main.innerText(),alerte);
    b.ok = false;
    await ouvrirPage('fr','serveur');
    await main.locator('.aut').waitFor();
    assert.match(await main.innerText(),/dernière sauvegarde a échoué/);
    b.ok = true;
    etat.last_download_utc = new Date(Date.now() - 30*86400000).toISOString();
    await ouvrirPage('fr','serveur');
    await main.locator('.aut').waitFor();
    assert.match(await main.innerText(),alerte);
    await main.locator('a[href="sauvegarde.html#sauv-ordinateur"]').first().click();
    await copie.waitFor();
    assert.ok(await copie.evaluate(b => b === document.activeElement));
    assert.deepEqual(telechargements,[]);
  });
  assert.equal(echecs.length, 0, echecs.join('\n'));
  console.log(nombre + ' scénarios de sauvegarde et restauration vérifiés.');
},{telechargement:piece}).catch(e => { console.error(e); process.exitCode = 1; });
