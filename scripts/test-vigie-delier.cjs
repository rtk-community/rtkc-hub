// SPDX-License-Identifier: AGPL-3.0-or-later
// Vraies pages Vigie, Stations et écritures simulées dans le navigateur.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({page, bloc, api, ouvrir, lectures}) => {
  await page.routeWebSocket('**/*', () => {});
  const L = '/api/v1/pairing/linked', P = '/api/v1/pairing', B = '/api/v1/bases/';
  const nord = {station_id:'a'.repeat(64), name:'Nord <test>', mountpoints:['NORD1','NORD2']};
  const sud = {station_id:'b'.repeat(64), name:'Sud', mountpoints:['SUD']};
  let stations = [nord, sud], statut = 200;
  api[P] = {requests:[]};
  api[P + '/auto'] = {policy:{},can_edit:false};
  api['/api/v1/station-invitations'] = {invitations:[]};
  api[L] = (route, url) => {
    const mp = url.searchParams.get('mountpoint');
    return route.fulfill({json:{stations:stations.filter(s => !mp || s.mountpoints.includes(mp))}});
  };
  api[B+'NORD2'] = {mountpoint:'NORD2', identifier:'Nord 2', state:'active', origin:'local', created_at:'2025-01-01T00:00:00Z'};
  const ecritures = [];
  await page.route('**/api/v1/bases/*/unlink-station', async route => {
    const req = route.request();
    if (req.method() !== 'POST') return route.fallback();
    const corps = req.postDataJSON();
    ecritures.push([new URL(req.url()).pathname, corps]);
    if (statut !== 409) stations = stations.filter(s => s.station_id !== corps.station_id);
    await route.fulfill({status:statut, json:statut === 200 ? {ok:true} :
      {code:statut === 502 ? 'publication_pending' : 'station_changed'}});
  });
  const valider = async (fiche, lang, annuler = false) => {
    const fr = lang === 'fr', nom = fr ? 'Délier' : 'Unlink';
    const action = bloc.locator(fiche ? '[data-base-delier]' : '#pa-liees li:first-child [data-pa-delier]');
    await action.waitFor();
    assert.equal(await action.innerText(), nom);
    const avant = ecritures.length;
    await action.click();
    const dlg = bloc.getByRole('dialog');
    await dlg.waitFor();
    assert.equal(await dlg.count(),1);
    const texte = await dlg.innerText();
    for (const mot of [nord.name,...nord.mountpoints,...(fr ? ['accès','publication','nom','historique','nouvel appairage'] :
      ['access','publishing','name','history','pairing again'])]) assert.ok(texte.includes(mot),mot);
    assert.ok(!texte.includes('SUD'));
    assert.equal(ecritures.length,avant);
    await dlg.getByRole('button',{name:annuler ? (fr ? 'Annuler' : 'Cancel') : nom,exact:true}).click();
    await dlg.waitFor({state:'hidden'});
    assert.deepEqual(ecritures.slice(avant),annuler ? [] : [[B+(fiche ? 'NORD2' : 'NORD1')+'/unlink-station',{station_id:nord.station_id}]]);
  };
  const liste = bloc.locator('#pa-liees');
  const ligne = liste.locator('li').filter({hasText:nord.name});
  const actionFiche = bloc.locator('[data-base-delier]');
  // « Stations reliées » a son onglet ; page vide d'abord, pour recharger même si seule l'adresse #… change.
  const ouvrirListe = async () => { await page.goto('about:blank'); await ouvrir('appairages.html#liees'); };
  await ouvrir('appairages.html');
  for (const [lang, width, role] of [['fr',390,'admin'],['en',1440,'operator']]) {
    const fr = lang === 'fr';
    await page.setViewportSize({width,height:900});
    await page.evaluate(l => localStorage.setItem('rtkc.lang',l),lang);
    api['/api/v1/me'].role = role;
    stations = [nord,sud]; statut = 200;
    await ouvrirListe();
    await ligne.waitFor();
    assert.equal(await liste.locator('li').count(),2);
    assert.equal(await liste.getByRole('button').count(),2);
    assert.equal(await ligne.getByRole('button').count(),1);
    assert.equal(await ligne.getByRole('link',{name:'NORD2'}).getAttribute('href'),'base.html#NORD2/acces');
    assert.ok(await liste.evaluate(el => el.scrollWidth <= el.clientWidth + 1));
    await valider(false,lang,true);
    await valider(false,lang);
    await ligne.waitFor({state:'detached'});
    await liste.getByText('Sud',{exact:true}).waitFor();
    await liste.locator('.msg').filter({hasText:fr ? 'publication coupée' : 'publication stopped'}).waitFor();

    stations = [nord,sud]; statut = 409;
    await ouvrir('base.html#NORD2/acces');
    await actionFiche.waitFor();
    assert.ok(lectures.includes(L+'?mountpoint=NORD2'));
    assert.equal(await actionFiche.count(),1);
    assert.match(await actionFiche.locator('..').innerText(),fr ? /Archiver retire uniquement/ : /Archive removes just/);
    await valider(true,lang,true);
    await valider(true,lang);
    await bloc.locator('#vb-annonce [role=alert]').filter({hasText:fr ? 'liaison a changé' : 'link has changed'}).waitFor();
    await actionFiche.waitFor();

    // Le retrait des accès a abouti, mais le hub ne garantit pas encore la coupure.
    statut = 502;
    await valider(true,lang);
    const avertissement = fr ? 'Vérifiez que la publication' : 'Check that publication';
    const avis = bloc.locator('#vb-annonce .msg').filter({hasText:avertissement});
    await avis.waitFor();
    assert.match(await avis.getAttribute('style'), /var\(--warn\)/);
    await actionFiche.waitFor({state:'detached'});
    stations = [nord];
    await ouvrirListe();
    await valider(false,lang);
    const attente = liste.locator('.msg').filter({hasText:avertissement});
    await attente.waitFor();
    assert.match(await attente.getAttribute('style'), /var\(--warn\)/);
    assert.equal(await liste.getByRole('button').count(),0);
    assert.match(await liste.innerText(),fr ? /Aucune Station reliée/ : /No linked Stations/);
    console.log(lang, width, role, 'Stations, annulation, déliaison, liaison modifiée et publication à vérifier');
  }
  await page.evaluate(() => localStorage.setItem('rtkc.lang','fr'));
  // Après déliaison, une demande simple ou multiple reprend les noms sur accord manuel.
  const gardes = nord.mountpoints.map(mountpoint => ({mountpoint,state:'active',available:true,linked:true,unlinked:true}));
  api[P].requests = [1,2].map(n => ({
    id:'retour'+n, name:'Retour '+n, state:'pending', proposed:n===2?[]:['NORD'],
    pipelines:['r1','r2'].slice(0,n), existing_base:n === 1 ? 'archived' : 'active', existing_bases:gardes.slice(0,n), wait:true
  }));
  const accords = [];
  await page.route('**/api/v1/pairing/*/accept', async route => {
    const req = route.request();
    if (req.method() !== 'POST') return route.fallback();
    const chemin = new URL(req.url()).pathname;
    accords.push([chemin,req.postDataJSON()]);
    api[P].requests = api[P].requests.filter(r => chemin !== P+'/'+r.id+'/accept');
    await route.fulfill({json:{ok:true}});
  });
  await ouvrir('appairages.html');
  for (const n of [1,2]) {
    const carte = bloc.locator('.demande-station').filter({hasText:'Retour '+n});
    await carte.waitFor();
    assert.equal(await carte.locator('[data-pa-remplacer]').count(),0);
    assert.match(await carte.innerText(), /nom conservé/);
    assert.doesNotMatch(await carte.innerText(), /déjà reliée/);
    const mountpoints = nord.mountpoints.slice(0,n);
    assert.equal(await carte.locator('[data-pa-mp][readonly]').count(),0);
    assert.deepEqual(await carte.locator('[data-pa-mp]').evaluateAll(els => els.map(el => el.value)),mountpoints);
    await carte.getByRole('button',{name:'Accepter',exact:true}).click();
    await carte.waitFor({state:'detached'});
    assert.deepEqual(accords[n-1],[P+'/retour'+n+'/accept',{mountpoints,create:true,exact_mountpoints:true}]);
  }
  assert.equal(accords.length,2);
  // Le nom conservé est proposé, mais l'opérateur peut en donner un autre.
  api[P].requests = [{id:'ailleurs', name:'Ailleurs', state:'pending', proposed:['NORD1'], pipelines:['r1'],
    existing_base:'active', existing_bases:gardes.slice(0,1), wait:true}];
  await ouvrir('appairages.html');
  const ailleurs = bloc.locator('.demande-station').filter({hasText:'Ailleurs'});
  await ailleurs.locator('[data-pa-mp]').fill('MAST');
  await ailleurs.getByRole('button',{name:'Accepter',exact:true}).click();
  await ailleurs.waitFor({state:'detached'});
  assert.deepEqual(accords[2],[P+'/ailleurs/accept',{mountpoints:['MAST'],create:true,exact_mountpoints:true}]);
  const erreurs = [];
  function exiger(condition, message) { if (!condition) erreurs.push(message); }
  for (const [lang,width] of [['fr',390],['en',1440]]) {
    const fr = lang === 'fr';
    await page.setViewportSize({width,height:900});
    await page.evaluate(l => localStorage.setItem('rtkc.lang',l),lang);
    const ancien = {...nord, name:'NORD2', kind:'legacy', mountpoints:['NORD2']};
    const manuel = {...sud, name:'SUD', kind:'password'};
    api[B+'SUD'] = {...api[B+'NORD2'],mountpoint:'SUD',identifier:'Sud'};
    stations = [ancien,manuel]; statut = 200;
    const archive = {mountpoint:'NORD2',state:'archived',linked:true,available:false};
    api[P].requests = [
      {id:'archive', name:'Ancienne', proposed:['NORD2'], pipelines:['r1'], wait:true, state:'pending',
        existing_base:'archived',existing_bases:[archive]},
      {id:'plusieurs', name:'Multiple', proposed:['NORD1','NORD2'], pipelines:['r1','r2'], wait:true, state:'pending',
        existing_bases:[gardes[0],{...archive,unlinked:true}]},
      {id:'melange', name:'Mixte', proposed:['SUD','LIBRE'], pipelines:['r1','r2'], wait:true, state:'pending',
        existing_base:'active',existing_bases:[{mountpoint:'SUD',state:'active',linked:false,available:true},null],
        suggested_mountpoints:['SUD-2','LIBRE']},
      {id:'autre', name:'Homonyme', proposed:['NORD2'], pipelines:['r1'], wait:true, state:'pending',
        existing_base:'archived',existing_bases:[{...archive,linked:false}], suggested_mountpoints:['NORD2-3']}
    ];
    await ouvrirListe();
    await liste.locator('li').first().waitFor();
    const nouvelle = fr ? 'Accepter' : 'Accept';
    const ancienTexte = fr ? 'Station reliée avec l’ancien parcours' : 'Station linked using the previous method';
    const coupe = fr ? 'Couper la publication' : 'Stop publishing';
    const mdp = fr ? 'Aucune Station appairée. Cette base publie avec un mot de passe.' :
      'No paired Station. This base publishes with a password.';
    exiger((await liste.innerText()).includes(ancienTexte), lang+' ancien parcours dans la liste');
    exiger((await liste.innerText()).includes(coupe), lang+' publication seule dans la liste');
    await bloc.locator('main nav a[href="#demandes"]').click();
    await bloc.locator('.demande-station').first().waitFor();
    for (const nom of ['Ancienne','Multiple']) {
      const carte = bloc.locator('.demande-station').filter({hasText:nom});
      exiger(await carte.getByRole('button',{name:nouvelle,exact:true}).isDisabled(),nom+' accord bloqué');
      exiger(await carte.locator('a[href="base.html#NORD2/acces"]').count() === 1,nom+' lien vers la base archivée');
    }
    // Un autre nom valide débloque l'accord ; le nom de la base arrêtée le bloque de nouveau.
    const archivee = bloc.locator('.demande-station').filter({hasText:'Ancienne'});
    const nom = archivee.locator('[data-pa-mp]'), accord = archivee.getByRole('button',{name:nouvelle,exact:true});
    exiger(await nom.isEditable(),lang+' nom modifiable pour une base archivée');
    if (await nom.isEditable()) {
      for (const [saisie,permis] of [['NEUF',true],['nord2',false],['NEUF 1',false],['',false],['NORD2-3',true],[' NORD2 ',false],['NEUF',true]]) {
        await nom.fill(saisie);
        exiger(await accord.isEnabled() === permis,`${lang} accord ${permis ? 'permis' : 'bloqué'} pour « ${saisie} »`);
      }
    }
    // Deux récepteurs : la base arrêtée du second bloque son nom sur les deux champs.
    const multiple = bloc.locator('.demande-station').filter({hasText:'Multiple'});
    const accordMultiple = multiple.getByRole('button',{name:nouvelle,exact:true});
    await multiple.locator('[data-pa-mp]').nth(1).fill('AUTRE');
    exiger(await accordMultiple.isEnabled(),lang+' accord permis pour deux récepteurs');
    await multiple.locator('[data-pa-mp]').first().fill('NORD2');
    exiger(await accordMultiple.isDisabled(),lang+' nom archivé refusé sur l’autre récepteur');
    if (await accord.isEnabled()) {
      await accord.click();
      await archivee.waitFor({state:'detached'});
      assert.deepEqual(accords.at(-1),[P+'/archive/accept',{mountpoints:['NEUF'],create:true,exact_mountpoints:true}]);
      // La saisie de l'autre carte survit au nouveau dessin, avec le même état du bouton.
      exiger(await accordMultiple.isDisabled(),lang+' accord bloqué après un nouveau dessin');
      await multiple.locator('[data-pa-mp]').first().fill('NORD1');
      exiger(await accordMultiple.isEnabled(),lang+' accord permis après correction');
    }
    const mixte = bloc.locator('.demande-station').filter({hasText:'Mixte'});
    exiger((await mixte.innerText()).includes('SUD-2') && await mixte.locator('[data-pa-mp]').first().inputValue() === 'SUD',
      lang+' le nom libre est suggéré sans être choisi à la place de l’opérateur dans un lot mixte');
    const autre = bloc.locator('.demande-station').filter({hasText:'Homonyme'});
    exiger((await autre.innerText()).includes('NORD2-3') && await autre.locator('[data-pa-mp]').inputValue() === 'NORD2-3',
      lang+' le nom final est annoncé avant accord');
    const accepter = autre.getByRole('button',{name:nouvelle,exact:true});
    if (await accepter.isEnabled()) {
      await accepter.click();
      await autre.waitFor({state:'detached'});
      const corps = accords.at(-1)[1];
      exiger(corps.exact_mountpoints && corps.mountpoints[0] === 'NORD2-3',lang+' accord sur ce nom précis');
    } else erreurs.push(lang+' autre Station bloquée');
    await ouvrir('base.html#NORD2/acces');
    await actionFiche.waitFor();
    exiger((await actionFiche.locator('..').innerText()).includes(ancienTexte),lang+' ancien parcours sur la fiche');
    await ouvrir('appairages.html');
    await ouvrir('base.html#SUD/acces');
    await actionFiche.waitFor();
    exiger((await actionFiche.locator('..').innerText()).includes(mdp) && await actionFiche.innerText() === coupe,
      lang+' publication seule sur la fiche');
    await actionFiche.click();
    const dlg = bloc.getByRole('dialog');
    await dlg.waitFor();
    exiger((await dlg.innerText()).includes('SUD'),lang+' point annoncé dans la confirmation');
    const oui = dlg.getByRole('button',{name:coupe,exact:true});
    if (await oui.count()) {
      await oui.click();
      await actionFiche.waitFor({state:'detached'});
      assert.deepEqual(ecritures.at(-1), [B+'SUD/unlink-station',{station_id:manuel.station_id}]);
    } else erreurs.push(lang+' confirmation de la coupure');
  }
  assert.deepEqual(erreurs,[]);
  await page.evaluate(() => localStorage.setItem('rtkc.lang','fr'));
  stations = [nord]; api['/api/v1/me'].role = 'owner';
  lectures.length = 0;
  await ouvrir('appairages.html');
  await bloc.locator('main nav').waitFor();
  assert.equal(await liste.count(),0);
  await ouvrirListe();
  await bloc.locator('main nav').waitFor();
  assert.equal(await liste.count(),0);
  await ouvrir('base.html#NORD2/acces');
  await bloc.locator('#rg-etat').waitFor();
  assert.equal(await actionFiche.count(),0);
  assert.ok(!lectures.some(l => l.startsWith(L)));
  console.log('Noms conservés, reprise sur accord et droits du propriétaire');
}).catch(e => {console.error(e); process.exitCode = 1;});
