// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({page, bloc, api, ouvrir}) => {
  await page.routeWebSocket('**/*', () => {});
  api['/api/v1/pairing'] = {requests: [
    ...['archived','quarantine','active'].map((state, i) => ({
      name:'Station '+i, id:'s'+i, proposed:['BASE'+i], existing_base:state, state:'pending'
    })),
    {name:'Automatique', id:'s3', state:'expired', decided_how:'auto'},
    {name:'Ordinaire', id:'s4', state:'expired'}
  ]};
  api['/api/v1/pairing/auto'] = {policy:{},can_edit:false};
  api['/api/v1/station-invitations'] = {invitations:[]};
  await ouvrir('appairages.html');
  const boutons = bloc.getByRole('button',{name:'Accepter',exact:true});
  await boutons.first().waitFor();
  assert.equal(await boutons.count(),3);
  assert.deepEqual(await boutons.evaluateAll(l => l.map(b => b.disabled)),[true,true,true]);
  assert.match(await bloc.locator('[data-pa-pris]').innerText(),/Nom déjà pris dans le Hub : BASE2/);
  assert.match(await bloc.locator('main').innerText(),/archivée/);
  assert.match(await bloc.locator('main').innerText(),/quarantaine/);
  // Décisions : dans leur onglet.
  const onglet = k => bloc.locator('main nav a[href="#' + k + '"]').click();
  const annuler = bloc.getByRole('button',{name:'Annuler la validation'});
  assert.equal(await annuler.count(),0);
  await onglet('decisions');
  await annuler.waitFor();
  assert.equal(await annuler.count(),1);
  assert.match(await annuler.locator('xpath=ancestor::tr').innerText(),/Automatique/);
  console.log('États des bases et décisions automatiques vérifiés');
  const suivi = api['/api/v1/pairing'];
  // La Station propose 8443 si le port est omis. HTTPS peut pourtant arriver sur 443.
  const demandes = suivi.requests;
  suivi.requests = [];
  for (const [url, adresse, lg] of [
    ['https://hub.example', 'hub.example:443', 'fr'],
    ['https://hub.example:443', 'hub.example:443', 'en'],
    ['https://[fd00::1]', '[fd00::1]:443', 'fr'],
    ['https://hub.local:9443', 'hub.local:9443', 'en']
  ]) {
    suivi.station_url = url;
    await page.evaluate(l => localStorage.setItem('rtkc.lang',l),lg);
    await ouvrir('appairages.html');
    await bloc.getByText(lg === 'fr' ? /Aucune demande/ : /No requests/).first().waitFor();
    assert.equal(await bloc.getByText(adresse,{exact:true}).count(),1);
    assert.doesNotMatch(await bloc.locator('main').innerText(),/8443/);
  }
  await page.evaluate(() => localStorage.setItem('rtkc.lang','fr'));
  suivi.requests = demandes;
  suivi.station_url = 'https://hub.example:8443';
  await ouvrir('appairages.html');
  await boutons.first().waitFor();
  assert.match(await bloc.locator('main').innerText(),/port 8443.*ouvert/);
  assert.match(await bloc.locator('main').innerText(),/réactivez|Réactivez/);
  async function grise(b) {
    assert.ok(await b.evaluate(el => Number(getComputedStyle(el).opacity) <= 0.6 &&
                                      getComputedStyle(el).cursor !== 'pointer'));
  }
  await grise(boutons.first());
  suivi.station_url = 'https://hub.local:8443';
  api['/api/v1/auth/totp'] = {enabled:false,policy:'required'};
  suivi.observations = [
    {mountpoint:'OBS', automatic_service:true, reason:'aucune position 1005 ou 1006 récente'},
    {mountpoint:'MES', lat:48, lon:7, distance_km:0.1, ppp_m:0.016, neighbours_m:0.09},
    {mountpoint:'LOIN', lat:48, lon:7, distance_km:6, reason:'position reçue à plus de 5 km de la position déclarée'}
  ];
  suivi.in_service = ['CONTROLER','PRETE'];
  suivi.near_pending = ['CONTROLER'];
  suivi.rover_access = false;
  suivi.requests[2].wait = true;
  suivi.requests.push({name:'Reprise', id:'s5', state:'done', created_base:false, decided_how:null, decided_by:'reconnexion'});
  await ouvrir('appairages.html');
  const service = bloc.getByRole('button',{name:'Mettre en service',exact:true});
  await service.first().waitFor();
  assert.deepEqual(await service.evaluateAll(l => l.map(b => b.disabled)),[true,false,true]);
  await grise(service.first());
  const avertissement = bloc.locator('[data-pa-acces]');
  assert.ok(await avertissement.evaluate(b => b.clientWidth > b.parentElement.clientWidth * 0.9));
  const textePage = await bloc.locator('main').innerText();
  for (const mot of ['hub.local:8443','Adresse locale','Position non contrôlée','Accord déjà donné',
                    'PPP','Voisines','plus de 5 km','Suspendre']) assert.ok(textePage.includes(mot),mot);
  await onglet('decisions');
  await annuler.waitFor();
  assert.equal(await annuler.count(),1);
  await onglet('demandes');
  await service.first().waitFor();
  assert.equal(await bloc.getByText('Pas encore dans NEAR : position à contrôler.').count(),1);
  assert.equal(await bloc.getByRole('link',{name:'Contrôler',exact:true}).getAttribute('href'),'base.html?mp=CONTROLER');
  // Administrateur sans double authentification, même exigée : ni bandeau ni lien, et les gestes
  // de la page partent du premier coup.
  const sansBandeau = async () => {
    assert.doesNotMatch(await bloc.locator('main').innerText(),/double authentification/i);
    assert.equal(await bloc.getByRole('link',{name:'L’activer',exact:true}).count(),0);
    assert.equal(await bloc.getByRole('link',{name:'La rendre facultative',exact:true}).count(),0);
  };
  await sansBandeau();
  const envois = [];
  const recevoir = json => async route => {
    const req = route.request();
    envois.push([req.method(), new URL(req.url()).pathname, req.postDataJSON()]);
    await route.fulfill({json});
  };
  await page.route('**/api/v1/pairing/s2/accept', recevoir({mountpoints:['BASE2']}));
  await page.route('**/api/v1/bases/MES/state', recevoir({}));
  assert.equal(await bloc.locator('[data-pa-accepter]:enabled').count(),0);
  await bloc.locator('[data-pa-remplacer]').check();
  await bloc.locator('[data-pa-accepter]:enabled').click();
  await bloc.getByText('Appairage accepté.').waitFor();
  await service.nth(1).click();
  await bloc.getByText('MES · État enregistré.').waitFor();
  assert.deepEqual(envois,[
    ['POST','/api/v1/pairing/s2/accept',{mountpoints:['BASE2'],create:false,exact_mountpoints:true,replace_existing:true}],
    ['POST','/api/v1/bases/MES/state',{state:'active'}]
  ]);
  assert.equal(await page.locator('[role="dialog"]:visible, dialog[open]').count(),0);
  await sansBandeau();
  assert.equal(await bloc.locator('[data-pa-code]').count(),0);
  await bloc.locator('[data-pa-remplacer]').check();
  assert.equal(await bloc.locator('[data-pa-code]').count(),0);
  assert.equal(await bloc.locator('[data-pa-mp][readonly]').count(),3);
  if (process.env.VIGIE_CAPTURES) {
    const taille = page.viewportSize();
    for (const width of [1440,390]) {
      await page.setViewportSize({width,height:900});
      assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth));
      await page.screenshot({path:require('path').join(process.env.VIGIE_CAPTURES, 'observation-' + width + '.png'),fullPage:true,animations:'disabled',scale:'css'});
    }
    await page.setViewportSize(taille);
  }
  console.log('Adresse, accord, observations, état des contrôles et remplacement sans code vérifiés');
  const observations = suivi.observations;
  suivi.observations = [
    observations[0],
    {mountpoint:'ERR', reason:'position illisible'},
    {mountpoint:'XYZ', reason:'position 1005 ou 1006 incohérente'},
    observations[2]
  ];
  for (const [lg, action, motifs] of [
    ['fr','Mettre en service',[/deux dernières minutes/,/pas pu lire la position/,/incohérente/,/plus de 5 km/]],
    ['en','Put into service',[/recent RTCM/,/could not read/,/inconsistent/,/exceeds 5 km/]]
  ]) {
    await page.evaluate(l => localStorage.setItem('rtkc.lang',l),lg);
    await ouvrir('appairages.html');
    const actions = bloc.getByRole('button',{name:action,exact:true});
    await actions.first().waitFor();
    assert.equal(await actions.count(),motifs.length);
    for (const [i, motif] of motifs.entries()) {
      const b = actions.nth(i);
      assert.ok(await b.isDisabled());
      assert.match(await b.locator('xpath=ancestor::section[1]').innerText(),motif);
    }
  }
  suivi.observations = observations;
  await page.evaluate(() => localStorage.setItem('rtkc.lang','fr'));
  // Plusieurs récepteurs : base déjà reliée à la même clé, puis base archivée parmi les noms.
  const connue = (mountpoint, state, linked) => ({mountpoint, state, available:state !== 'archived', linked});
  suivi.requests = [
    {name:'Ajout', id:'m1', state:'pending', wait:true, proposed:['TOIT1','TOIT2'], pipelines:['r1','r2'],
      existing_base:'active', existing_bases:[connue('TOIT1-2','active',true), null]},
    {name:'Mélange', id:'m2', state:'pending', wait:true, proposed:['TOIT1','TOIT3'], pipelines:['r1','r2'],
      existing_base:'active', existing_bases:[connue('TOIT1','active',false), connue('TOIT3','archived',false)]}
  ];
  await ouvrir('appairages.html');
  const cartes = bloc.locator('.demande-station');
  await cartes.first().waitFor();
  assert.match(await cartes.nth(0).innerText(), /TOIT1-2 \(déjà reliée\), TOIT2 · 2 récepteurs/);
  assert.equal(await cartes.nth(0).locator('[data-pa-mp]').first().inputValue(),'TOIT1-2');
  assert.match(await cartes.nth(1).locator('[data-pa-melange]').innerText(), /TOIT1, TOIT3.*archivée/s);
  assert.equal(await bloc.locator('[data-pa-remplacer]').count(),0);
  assert.equal(await bloc.locator('[data-pa-melange]').count(),1);
  console.log('Plusieurs récepteurs : base déjà reliée et base archivée vérifiées');
  // Réponse simulée, aucune écriture transmise au hub.
  let changements = 0;
  await page.route('**/api/v1/transforms/1', async route => {
    const req = route.request();
    if (req.method() !== 'PATCH') return route.fallback();
    assert.deepEqual(req.postDataJSON(), {enabled:true});
    changements++;
    await route.fulfill({json:{warning:'essai'}});
  });
  api['/api/v1/transforms'][0].enabled = false;
  for (const [lang, bouton, texte] of [
    ['fr','Démarrer','Modification enregistrée. La configuration du caster n’a pas été appliquée.'],
    ['en','Start','Change saved. The caster configuration was not applied.']
  ]) {
    await page.evaluate(l => localStorage.setItem('rtkc.lang',l), lang);
    await ouvrir('transformations.html');
    await bloc.getByRole('button',{name:bouton,exact:true}).first().click();
    const avis = bloc.locator('.msg[role="status"]').filter({hasText:texte});
    await avis.waitFor();
    assert.match(await avis.getAttribute('style'), /var\(--warn\)/);
    assert.equal(await avis.count(),1);
  }
  assert.equal(changements,2);
  console.log('Relais : avertissement après écriture en français et anglais');
}).catch(e => {console.error(e); process.exitCode = 1;});
