// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier=require('./vigie-ergonomie.cjs');
const assert=require('node:assert/strict');
verifier(async ({api,page,bloc,ouvrir})=>{
  const racine='/api/v1/', ecritures=[];
  api[racine+'bases-extras']={items:[]};
  api[racine+'alerts']=[];
  api[racine+'network']={stations:[]};
  api[racine+'bases-settings']={notify_owner:false};
  api[racine+'watch/bases']=[];
  api[racine+'watch/uncertainty']={enabled:false,min_solutions:3,min_share:0.8};
  api[racine+'watch']={config:{enabled:true,move_warn_m:0.03,move_crit_m:0.1,sustain_min:30,correct_after_h:24}};
  api[racine+'moderation/base-rules']={rules:[],history:[],moved_action:'custom',findings:[]};
  await page.route('**/api/v1/**',async route=>{
    const req=route.request(),u=new URL(req.url());
    if(req.method()==='GET'||u.origin!==new URL(page.url()).origin)return route.fallback();
    const corps=req.postDataJSON();
    ecritures.push([req.method(),u.pathname,corps]);
    if(u.pathname===racine+'watch')Object.assign(api[u.pathname].config,corps);
    if (u.pathname.endsWith('/notify-owner')) return route.fulfill({json:{status:'sent'}});
    if (u.pathname.endsWith('/network/adopt')) return route.fulfill({status:409,json:{error:'écart changé'}});
    if (u.pathname.endsWith('/moved-action') && corps.action==='notify') return route.fulfill({status:409,json:{error:'refus'}});
    await route.fulfill({json:{ok:true}});
  });
  const lien=bloc.locator('[data-op=seuils]');
  for(const role of ['viewer','operator']){
    api[racine+'me'].role=role;
    await ouvrir('bases-moderation.html');
    await bloc.locator('#bm-avance summary').click();
    assert.equal(await lien.count(),role==='operator'?1:0);
    assert.equal(await bloc.locator('#bw-move_warn_m').isDisabled(),role==='viewer');
  }
  assert.deepEqual(await bloc.locator('input[data-seuil]').evaluateAll(ls=>ls.map(e=>e.value)),['3','10','30','24']);
  await lien.click();
  assert.equal(ecritures.length,0);
  assert.equal(await bloc.locator('#bm-question').count(),0);
  const saisir=(id,val)=>bloc.locator('#bw-'+id).fill(val);
  await saisir('move_warn_m','20');
  await lien.click();
  assert.match(await bloc.innerText(),/doit dépasser/);
  await saisir('sustain_min','2000');
  await lien.click();
  assert.match(await bloc.innerText(),/De 1 à 1440/);
  assert.match(await bloc.locator('#bm-avance #vb-annonce[role=alert]').innerText(),/De 1 à 1440/);
  assert(await bloc.locator('#bw-sustain_min').evaluate(e=>e===document.activeElement && e.getAttribute('aria-invalid')==='true'));
  for(const [id,val] of [['move_warn_m','0,4'],['move_warn_m','501'],['move_crit_m','5001'],
      ['move_crit_m','0,9'],['sustain_min','2.1'],['correct_after_h','721'],['correct_after_h','0.49']]){
    await saisir('move_warn_m','3');await saisir('move_crit_m','10');await saisir('sustain_min','30');
    await saisir(id,val);await lien.click();
    assert.match(await bloc.innerText(),/De [0-9.]+ à/);
    assert.equal(await bloc.locator('#bm-question').count(),0);
  }
  await saisir('correct_after_h','24');await saisir('sustain_min','60');await saisir('move_warn_m','5,0');
  await lien.click();
  await bloc.locator('#bm-question').waitFor();
  await page.keyboard.press('Escape');
  assert.equal(ecritures.length,0);
  assert(await lien.evaluate(b=>b===document.activeElement));
  await lien.click();
  const termine=page.waitForResponse(r=>r.request().method()==='PATCH');
  await bloc.locator('[data-op=oui]').click();
  await termine;
  assert.deepEqual(ecritures,[['PATCH','/api/v1/watch',{move_warn_m:0.05,sustain_min:60}]]);
  await bloc.locator('[data-op=action-cut]').click();
  await bloc.locator('#bm-question').waitFor();
  assert.equal(ecritures.length,1);
  const fait=page.waitForResponse(r=>r.request().method()==='PUT');
  await bloc.locator('[data-op=oui]').click();
  await fait;
  assert.deepEqual(ecritures.slice(1),[['PUT','/api/v1/moderation/moved-action',{action:'cut'}]]);
  console.log('Seuils, rôles, unités, bornes, annulation et décision atomique vérifiés');
  const regles=api[racine+'moderation/base-rules'];
  regles.moved_action='cut';
  regles.rules=['muette','deplacee','mobile','altitude','hors_plaque','mer'].map(code=>({code,enabled:true}));
  api[racine+'bases-settings'].notify_owner=true;
  const items=api[racine+'bases'].items;
  const suivi=api[racine+'watch/bases'];
  for(const [i,n] of [undefined,0,40].entries()){
    items.push({mountpoint:'POS'+i,state:'active',clients_now:0});
    suivi.push({mountpoint:'POS'+i,verdict:'ok',evidence:{ppp_n:n}});
  }
  items.push({mountpoint:'SANS',state:'degraded',owner_id:null,last_seen_at:new Date().toISOString()});
  suivi.push({mountpoint:'SANS',verdict:'ok',owner:'Ancien contact'});
  items.push({mountpoint:'SIL',state:'degraded',owner_id:7,last_seen_at:new Date(Date.now()-41*86400000).toISOString()});
  suivi.push({mountpoint:'SIL',verdict:'silent'});
  items.push({mountpoint:'RETOUR',state:'quarantine'});
  api[racine+'bases/RETOUR/events']={resume_state:'validation'};
  await ouvrir('bases-moderation.html');
  const cherche=bloc.locator('#bm-recherche');
  const champ=bloc.locator('[data-op=action-cut]');
  assert(await champ.isChecked());
  const refus=page.waitForResponse(r=>r.status()===409);
  await bloc.locator('[data-op=action-notify]').click();
  await refus;
  assert(await champ.isChecked());
  console.log('Le choix du hub reste coché après refus');
  for(const i of [0,1,2]){
    await cherche.fill('POS'+i);
    const ligne=bloc.locator('.mdt-liste .at li').first();
    await ligne.locator('[data-op=detail]').click();
    for(const lieu of ['.mo','.dt']) assert.equal((await ligne.locator(lieu).innerText()).includes('Position non contrôlée'),i!==2,lieu+' POS'+i);
  }
  console.log('Position sans mesure, zéro et quarante mesures');
  await cherche.fill('SANS');
  const sans=bloc.locator('.mdt-liste .at li').filter({has:page.locator('[data-mp=SANS]')}).first();
  assert.equal(await sans.locator('.bt > :first-child').innerText(),'Ouvrir la fiche');
  await sans.locator('[data-op=detail]').click();
  assert.equal(await sans.locator('[data-op=prevenir]').count(),0);
  console.log('Autre · fiche en premier et aucun envoi à un ancien propriétaire');
  await cherche.fill('RETOUR');
  await bloc.locator('[data-op=detail][data-mp=RETOUR]').click();
  const retour=bloc.locator('.dt [data-op=retour][data-mp=RETOUR]');
  await retour.waitFor();
  assert.equal(await bloc.locator('[data-mp=RETOUR][data-op=remettre]').count(),0);
  await cherche.fill('SIL');
  await bloc.locator('[data-op=prevenir][data-mp=SIL]').click();
  assert.equal(await bloc.locator('#bm-message').count(),1);
  await bloc.locator('#bm-message').fill('Prévenir sur le simulateur');
  const nouveau=page.waitForResponse(r=>r.url().includes('watch/bases') && r.request().method()==='GET');
  await bloc.locator('[data-op=oui]').click();
  await nouveau;
  assert.deepEqual(ecritures.at(-1),['POST','/api/v1/bases/SIL/notify-owner',{message:'Prévenir sur le simulateur'}]);
  await bloc.locator('#bm-question').waitFor({state:'detached'});
  await cherche.fill('RETOUR');
  await retour.waitFor();
  assert.equal(await bloc.locator('[data-mp=RETOUR][data-op=remettre]').count(),0);
  console.log('Un seul message simulé et choix de reprise conservé après relecture');
  assert.equal(await bloc.locator('.mdt-liste #vb-annonce[role=status]').count(),1);
  // Une base adoptée depuis les voisines : l'écart montré part avec la demande ; un refus 409 est dit
  // dans la question, et la page relue propose le nouvel écart.
  api[racine+'network'].stations=[{mountpoint:'POS2',identifiable:true,verdict:'moved',de:0.1,dn:-0.04,du:0.02,updated_at:new Date().toISOString()}];
  await ouvrir('bases-moderation.html');
  const voisines=bloc.locator('#bm-reseau');
  await voisines.locator('summary').click();
  await voisines.locator('[data-op=adopter]').click();
  const adopte=page.waitForResponse(r=>r.url().endsWith('/network/adopt'));
  const relue=adopte.then(()=>page.waitForResponse(r=>r.url().endsWith('/api/v1/network')));
  api[racine+'network'].stations[0].de=0.2;
  await bloc.locator('[data-op=oui]').click();
  await adopte;
  assert.deepEqual(ecritures.at(-1),['POST','/api/v1/network/adopt',{mountpoints:['POS2'],expected_de:0.1,expected_dn:-0.04,expected_du:0.02}]);
  await page.locator('.ap [role=alert]').getByText('écart changé').waitFor();
  await relue;
  await bloc.locator('.ap').getByRole('button',{name:'Annuler'}).click();
  await bloc.locator('#bm-question').waitFor({state:'detached'});
  await voisines.locator('[data-op=adopter]').click();
  await bloc.locator('[data-op=oui]').click();
  await page.locator('.ap [role=alert]').getByText('écart changé').waitFor();
  assert.equal(ecritures.at(-1)[2].expected_de,0.2);
  api[racine+'network'].stations=[];
  console.log('Écart des voisines envoyé avec la demande, refus dit');
  const erreurs={
    'bases':'Les bases','bases-extras':'Les fiches','alerts':'Les alertes','watch':'La surveillance',
    'watch/bases':'La surveillance des bases','network':'Le contrôle entre voisines','moderation/base-rules':'Les règles',
    'watch/uncertainty':'Les incertitudes','overview':'Le bilan','bases-settings':'Les réglages des bases'
  };
  for (const [cle,texte] of Object.entries(erreurs)) {
    const avant=api[racine+cle];
    api[racine+cle]=r=>r.fulfill({status:503,json:{code:'indisponible'}});
    await ouvrir('bases-moderation.html');
    const avis=bloc.locator('.avis[role=alert]').first();
    assert((await avis.innerText()).includes(texte),cle);
    assert(await avis.locator('[data-op=relire]').isVisible());
    assert.equal(await bloc.locator('.mdt-liste .fini').count(),0);
    if(cle==='network')assert.match(await bloc.locator('#bm-reseau summary').innerText(),/inconnu/);
    if(cle==='moderation/base-rules')assert.match(await bloc.locator('#bm-historique').innerText(),/Donnée inconnue/);
    if(cle==='bases-settings')assert.equal(await bloc.locator('.mdt-liste .cou').count(),0);
    api[racine+cle]=avant;
    console.log('Lecture manquante signalée : '+cle);
  }
  for(const cle of Object.keys(erreurs))api[racine+cle]=r=>r.fulfill({status:503,json:{}});
  await ouvrir('bases-moderation.html');
  assert.match(await bloc.locator('main').innerText(),/Aucun relevé reçu/);
  assert.equal(await bloc.locator('.mdt-liste, #bm-regles').count(),0);
  console.log('Toutes les lectures de Modération muettes dès l’ouverture, aucun chiffre ni réglage');
}).catch(e=>{console.error(e);process.exitCode=1;});
