// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('4-moderation','bases-moderation.html',['probleme','neuf','normal','grand','controle','stable','volume','detail','lecture','partiel','muet','proprietaire'],(api,etat)=>{
  api['/api/v1/me'].role=etat==='proprietaire'?'owner':etat==='lecture'?'viewer':'admin';
  if (['probleme','normal','grand','partiel'].includes(etat)) return reseau(api,etat);
  const total=etat==='volume'?2431:etat==='neuf'?0:10;
  const items=Array.from({length:total},(_,i)=>({mountpoint:'TEST'+i,state:i===1?'quarantine':etat==='controle'&&i===5?'validation':'active',
    country:'FRA',identifier:'Site '+i,clients_now:2,last_seen_at:new Date().toISOString()}));
  const ok=etat==='neuf'||etat==='stable';
  api['/api/v1/bases']=(r,url)=>{
    const start=Number(url.searchParams.get('offset'));
    return r.fulfill({json:{total,items:items.slice(start,start+2000)}});
  };
  if(ok)items.forEach(b=>b.state='active');
  api['/api/v1/bases-extras']={items:[]};
  api['/api/v1/alerts']=ok?[]:[{key:'base:exemple',id:1,mountpoint:'TEST4',message:'Signal'}];
  api['/api/v1/watch']={config:{enabled:true,move_warn_m:0.05,move_crit_m:0.2,sustain_min:10,correct_after_h:6,
    auto_restore:true,auto_correct:false,notify_owner:false}};
  api['/api/v1/watch/bases']=ok?[]:[{mountpoint:'TEST0',verdict:'moved',confidence:0.9,
    evidence:{pos_source:'rtk',ppp_n:9,ppp_dh_med:0.31,ppp_du_med:0.03}},
    // Surveillance bonne mais sans solution PPP : la vraie raison doit rester écrite sur la ligne.
    ...(etat==='controle'?['TEST4','TEST6'].map(mountpoint=>({mountpoint,verdict:'ok',evidence:{ppp_n:0}})):[]),
    {mountpoint:'TEST2',verdict:'silent'},{mountpoint:'TEST3',verdict:'equipment',summary:'CRC'}];
  api['/api/v1/network']=etat==='controle'?{window_min:30,stations:[
    {mountpoint:'TEST9',verdict:'ambiguous',identifiable:true,de:0.03,dn:0.02,du:-0.01,n_links:3},
    {mountpoint:'TEST8',verdict:'stable',identifiable:true,n_links:1}]}:{stations:[]};
  api['/api/v1/bases-settings']={notify_owner:false};
  api['/api/v1/watch/uncertainty']={enabled:false,min_solutions:3,min_share:0.8};
  const parEtat={archived:etat==='controle'?2:0};
  for (const b of items) parEtat[b.state]=(parEtat[b.state]||0)+1;
  api['/api/v1/overview']={bases_by_state:parEtat};
  api['/api/v1/moderation/base-rules']=etat==='muet'?r=>r.fulfill({status:503,json:{}}):
    etat==='partiel'?r=>r.fulfill({status:503,json:{code:'indisponible'}}):
    {rules:['muette','deplacee','mobile','altitude','hors_plaque','mer'].map(code=>({code,enabled:!ok,updated_at:null})),
      moved_action:ok?'notify':'custom',thresholds:{silent_min:30,altitude_m:50},findings:ok?[]:[
        {mountpoint:'TEST7',code:'hors_plaque',deviation_mm_yr:9,seen_at:null},
        {mountpoint:'TEST6',code:'altitude',measured_m:42,declared_m:820,source:'ppp'}],history:etat==='controle'?Array.from({length:7},(_,i)=>({
          mountpoint:'EXEMPLE'+i,from:'active',to:'degraded',by:'watch',reason:i===1?'future_code':'silent',
          at:new Date(Date.now()-(i+1)*3600000).toISOString()
        })):[]};
},async ({main,page,etat,appels,photo})=>{
  if(etat==='proprietaire') {assert(!appels.some(p=>p.startsWith('/api/v1/watch')||p.startsWith('/api/v1/bases?')));return;}
  assert(appels.includes('/api/v1/watch/bases?codes=1&limit=5000'));
  if(etat==='muet'){
    await main.locator('.avis[role=alert]').waitFor();
    assert.match(await main.innerText(),/Les règles|Rules/);
    assert.equal(await main.locator('#bw-muette').count(),0);
    assert.equal(await main.locator('[data-op=filtre-mer] b').innerText(),'?');
  }
  assert.equal(await main.locator('#bm-regles').count(),1);
  if(etat==='neuf') {
    assert(await main.locator('.neuf a.gros').isVisible());
    assert.equal((await main.locator('.neuf svg').first().boundingBox()).width,56);
    assert.match(await main.locator('.neuf p').innerText(),/à valider|for approval/);
  }
  if(etat==='normal') {
    assert.equal(await main.locator('.mut3 .lg1, .mut3 .ok').count(),0);
    assert.match(await main.locator('.mut3 + .pied').innerText(),/Les plus anciennes|Oldest first/);
  }
  if(etat==='partiel') {
    assert.equal(await main.locator('#bw-muette').count(),0);
    assert.equal(await main.locator('input[name=bm-action]').count(),0);
    assert.match(await main.locator('.avis[role=alert]').first().innerText(),/surveillance|monitoring/i);
    assert.match(await main.locator('.avis[role=alert]').first().innerText(),/règles|rules/i);
    const validations=await main.locator('.m-val').allInnerTexts();
    for(const [nom,score] of [['VITRE',94],['REDON',79]]) {
      const ligne=validations.find(s=>s.includes(nom));
      assert.ok(ligne && ligne.includes(score+' / 100'),nom);
    }
  }
  if(etat==='lecture')assert.equal(await main.locator('[role="switch"]').count(),0);
  if (await page.evaluate(()=>innerWidth===1440)) {
    const gauche=await main.locator('#bm-regles').boundingBox(), droite=await main.locator('#bm-historique').boundingBox();
    assert(gauche.x+gauche.width<=droite.x && Math.abs(gauche.y-droite.y)<3);
  }
  for(const taille of await main.locator('.at .lg1 .mi').evaluateAll(l=>l.map(el=>[el.offsetWidth,el.offsetHeight]))) {
    assert.deepEqual(taille,[44,44]);
  }
  const attendus={normal:[3,2],probleme:[9,5],grand:[48,83],partiel:[2,null]}[etat];
  if(attendus) {
    const titres=await main.locator('section.p h2').allInnerTexts();
    assert.match(titres[0],new RegExp('(^| )'+attendus[0]+' (bases|bases à traiter)'));
    if(attendus[1]) assert.match(titres[1],new RegExp('^'+attendus[1]+' (bases muettes|silent bases)'));
    if(etat==='normal'||etat==='probleme') {
      const journal=main.locator('#bm-historique .hi li');
      assert.deepEqual(await journal.locator('b').allTextContents(),etat==='normal'?
        ['GORRON','JUVIG','ANCEN']:['LAVAL','MAYEN','GORRON','JUVIG','PONTI','ANCEN']);
      assert.ok(new Set(await journal.locator('svg').evaluateAll(l=>l.map(e=>e.innerHTML))).size>=3);
    }
    if(etat==='probleme') assert.match(await main.locator('.m-dep .ef').first().innerText(),/6 rovers (la reçoivent|receive it)/);
  }
  if(etat==='controle') {
    const historique=main.locator('#bm-historique'), ensemble=main.locator('#bm-ensemble');
    assert.equal(await historique.locator('.hi li').count(),6);
    assert.doesNotMatch(await historique.innerText(),/future_code/);
    assert.match(await historique.locator('.hi li').nth(1).innerText(),/Motif inconnu|Unknown reason/);
    assert(await main.locator('.mdt-liste .cou a').isVisible());
    assert(await main.locator('.m-res .bt a[href="base.html#TEST3"]').isVisible());
    assert.equal(await main.locator('.ru .sw b').count(),await main.locator('.ru .sw input').count());
    assert.equal(await main.locator('details.plus > summary span').count(),2);
    assert(await main.locator('.bm-cols').evaluate(e=>e.firstElementChild.offsetTop<e.lastElementChild.offsetTop));
    // La phrase sous les trois choix tient dans la largeur du panneau (pas dans la colonne de l'icône).
    assert((await main.locator('#bm-regles p').filter({hasText:/NEAR/}).boundingBox()).width>200);
    assert(await main.locator('.chx label').evaluateAll(l=>l.length===3&&l.every(e=>e.scrollWidth<=e.clientWidth+1)));
    assert.match(await main.locator('.m-dep .ef').first().innerText(),/2 rovers (la reçoivent|receive it)/);
    if(await main.evaluate(m=>m.closest('[data-lang]').dataset.lang)==='fr') {
      assert.doesNotMatch(await historique.innerText(),/silent/);
      assert.match(await ensemble.innerText(),/hors du total/);
    }
    await historique.locator('[data-op=suite-h]').click();
    assert.equal(await historique.locator('.hi li').count(),7);
    assert.equal(await ensemble.locator('.rep i').evaluateAll(l=>l.reduce((s,i)=>s+Number(i.style.flexGrow),0)),10);
    assert.equal(await main.locator('meter').count(),0);
    assert.equal(await main.locator('.chx input[type=radio]').count(),3);
    assert.equal(await main.locator('.chx input:checked').count(),0);
    assert.equal(await main.locator('.chx input + span small').count(),3);
    assert.match(await main.locator('#bw-enabled').evaluate(e=>e.closest('.ru').innerText),/5[,.]0 cm.*10 min/);
    const anglais=await main.evaluate(m=>m.closest('[data-lang]').dataset.lang)==='en';
    if(anglais) for(const texte of ['It acts','It flags in the list','It notifies','What the hub does by itself',
      'Latest changes','Watch antennas and links','Check between neighbours','waiting for a decision from you'])
      assert((await main.textContent()).includes(texte),texte);
    const suite=main.locator('[data-op=suite]');
    if (await suite.isVisible()) await suite.click();
    assert.equal(await main.locator('.mo .jg').count(),3,await main.locator('.at .mo').allTextContents().then(l=>l.join(' / ')));
    assert.match(await main.locator('.m-dep .mo').first().innerText(),/31 cm/);
    if(anglais) for(const texte of ['Fix on its page','See the movement']) assert((await main.textContent()).includes(texte),texte);
    for(const [nom,motifs] of [['TEST6',[/42/,/820/]],['TEST4',[/Signal/]]]) {
      const ligne=main.locator('.at li').filter({has:page.locator('[data-mp='+nom+']')}).first();
      const dit=(await ligne.locator('.mo').innerText())+' '+(await ligne.locator('.ef').innerText().catch(()=>''));
      for(const motif of motifs) assert.match(await ligne.innerText(),motif,nom+' : '+dit);
    }
    const reseau=main.locator('#bm-reseau');
    await reseau.locator('summary').click();
    assert.match(await reseau.innerText(),/30 min/);
    assert.match(await reseau.innerText(),/TEST9 ambigu/);
    assert.equal(await reseau.locator('[data-op=adopter]').count(),1);
    await reseau.locator('[data-op=adopter]').click();
    assert.equal(await main.locator('#bm-question').count(),1);
    assert.match(await reseau.locator('#bm-question').innerText(),/TEST9/);
    await page.keyboard.press('Escape');
    assert(await reseau.locator('[data-op=adopter]').evaluate(e=>e===document.activeElement));
    await main.locator('#bm-recherche').fill('INTROUVABLE');
    await main.getByText(/Aucune base ne correspond|No base matches/).waitFor();
  }
  if(etat==='volume') {
    assert(appels.includes('/api/v1/bases?limit=2000&offset=2000'));
    await main.locator('#bm-recherche').fill('TEST2430');
    await main.locator('a[href="base.html#TEST2430"]').waitFor();
  }
  if(etat==='detail') {
    await main.locator('[data-op=detail][data-mp=TEST0]').click();
    await main.locator('[data-op=quarantaine][data-mp=TEST0]').first().click();
    await main.locator('#bm-question').waitFor();
    const dt=main.locator('.dt'), fr=await main.evaluate(m=>m.closest('[data-lang]').dataset.lang)==='fr';
    const titres=await dt.locator('dt').allTextContents();
    for(const nom of fr?['Depuis','Décidé par','Score de santé','Propriétaire','Indices','Alertes ouvertes','Dernière donnée']:
        ['Since','Decided by','Health score','Owner','Evidence','Open alerts','Last data']) assert(titres.includes(nom),nom);
    assert.equal(await dt.locator('.aa > a:first-child').getAttribute('href'),'base.html#TEST0');
    assert.equal(await main.locator('.ap + .dt').count(),1);
    assert.equal(await main.locator('.ap .faits .mal b').innerText(),'2');
    assert(await main.locator('.ap').evaluate(e=>{
      const s=getComputedStyle(e);
      return parseFloat(s.borderWidth)>0 && s.backgroundColor!=='rgba(0, 0, 0, 0)';
    }));
    assert.equal(await main.locator('.ap .p1.dg').count(),1);
    await photo('-confirmation');
    await page.keyboard.press('Escape');
    assert.equal(await main.locator('#bm-question').count(),0);
  }
  const styles=await main.evaluate(m=>{
    const erreurs=[];
    for(const el of m.querySelectorAll('.lg1 .bt > :first-child, .mi:not(.nul), .ap .p1')) {
      const c=getComputedStyle(el), estBouton=!el.matches('.mi');
      const variable=estBouton?(el.matches('.dg')?'--errt':'--ink'):'--n';
      const ref=document.createElement('span');
      ref.style.backgroundColor='var('+variable+')';
      el.append(ref);
      if(!c.getPropertyValue(variable) || c.backgroundColor!==getComputedStyle(ref).backgroundColor ||
         estBouton&&!el.matches('.lb.p1')) erreurs.push(el.outerHTML.slice(0,128));
      ref.remove();
    }
    return erreurs;
  });
  assert.deepEqual(styles,[]);
  // Aucun bouton de danger en rouge au repos : le rouge seulement dans la confirmation.
  assert.deepEqual(await main.evaluate(m=>{
    const ref=document.createElement('span'); m.append(ref);
    const rouges=['--err','--errt'].map(v=>{ref.style.color='var('+v+')';return getComputedStyle(ref).color;});
    ref.remove();
    return [...m.querySelectorAll('button')].filter(b=>!b.closest('.ap')).filter(b=>{
      const c=getComputedStyle(b);
      return b.matches('.dg') || [c.color,c.backgroundColor,c.borderTopColor].some(v=>rouges.includes(v));
    }).map(b=>b.textContent.trim());
  }),[]);
  assert.doesNotMatch(await main.innerText(),/NaN|undefined/);
});

// L’état du réseau est construit à partir des mêmes constats que ceux affichés.
function reseau(api,etat) {
  const partiel=etat==='partiel', grand=etat==='grand', probleme=etat==='probleme';
  const instant=Date.parse('2026-12-25T10:30:00Z');
  const date=m=>new Date(instant-m*60000).toISOString();
  const items=[],suivi=[],findings=[];
  const total=grand?2431:42;
  function base(mountpoint,identifier,state='active',clients_now=0,minutes=0) {
    const health_score=({VITRE:94,REDON:79})[mountpoint];
    items.push({mountpoint,identifier,country:'FRA',state,clients_now,last_seen_at:date(minutes),health_score});
  }
  function verdict(mountpoint,verdict,detail={}) {suivi.push({mountpoint,verdict,...detail});}
  if (grand||probleme) {
    const deplacees=grand?['LAVAL','MAYEN','GUERE','TROYE','NEVER','ALBI']:['LAVAL','MAYEN'];
    for(const [i,mp] of deplacees.entries()) {
      base(mp,['Laval, Mayenne','Mayenne','Guéret, Creuse','Troyes, Aube','Nevers, Nièvre','Albi, Tarn'][i],
        i===1||grand&&!i?'quarantine':'degraded',i===0&&!grand?6:0);
      verdict(mp,'moved',{confidence:0.9,evidence:{pos_source:'rtk',ppp_n:9,ppp_dh_med:i?0.28:0.41,ppp_du_med:0.03}});
    }
    base('PONTI','Pontivy, Morbihan','quarantine');
    if(grand) {base('SETE','Sète','quarantine');base('BRIVE','Brive','quarantine');}
    for(const mp of grand?['ILOTE','OUESS']:['ILOTE']) {
      base(mp,'Mer, au large de Lorient','validation');
      findings.push({mountpoint:mp,code:'mer'});
    }
  }
  base('VITRE','Vitré, Ille-et-Vilaine','validation');
  if(etat!=='normal') base('REDON','Redon, Ille-et-Vilaine','validation',1);
  if(grand) for(let i=0;i<12;i++)base('VAL'+i,'Bretagne','validation');
  if(!partiel) {
    for(const mp of grand?['ERNEE','MENDE','DIGNE']:['ERNEE']) {
      base(mp,mp==='ERNEE'?'Ernée, Mayenne':mp,'active',2);
      findings.push({mountpoint:mp,code:'altitude',measured_m:42,declared_m:1446,source:'ppp'});
    }
    for(let i=0;i<(grand?11:1);i++){
      const mp=i?'RES'+i:'CRAON';
      base(mp,i?'Bretagne':'Craon, Mayenne','active',1);
      verdict(mp,'network',{summary:'7 coupures'});
    }
    if(probleme||grand) for(let i=0;i<(grand?9:1);i++){
      const mp=i?'PLAQUE'+i:'BREST';
      base(mp,i?'Finistère':'Brest, Finistère','active',5);
      findings.push({mountpoint:mp,code:'hors_plaque',deviation_mm_yr:8.2,seen_at:null});
    }
  }
  const muettes=grand?83:probleme?5:partiel?0:2;
  for(let i=0;i<muettes;i++) {
    const [nom,lieu,duree]= (grand?[['DOMFR','Domfront, Orne',41],['TULLE','Tulle, Corrèze',38],['AUBAG','Aubagne, Bouches-du-Rhône',33]]:
      probleme?[['DOMFR','Domfront, Orne',41],['CHATO','Châteaubriant, Loire-Atlantique',12],['JUVIG','Juvigny, Orne',2]]:
      [['SEGRE','Segré, Maine-et-Loire',430/1440],['JUVIG','Juvigny, Orne',2]])[i]||['MUET'+i,'Bretagne',grand&&i<12?32:1];
    base(nom,lieu,'degraded',0,duree*1440);items.at(-1).owner_id=100+i;verdict(nom,'silent');
  }
  if(partiel) for (let i=0;i<3;i++) base('INCONNUE'+i,'Bocage','degraded');
  while(items.length<total)base('BOCAGE'+items.length,'Bocage');
  api['/api/v1/bases']=(r,u)=>{const i=Number(u.searchParams.get('offset'));return r.fulfill({json:{total,items:items.slice(i,i+2000)}});};
  api['/api/v1/bases-extras']={items:[]};
  // Trois bases dégradées dont les alertes ont déjà été prises en compte.
  api['/api/v1/alerts']=partiel?items.filter(b=>b.state==='degraded').map((b,i)=>({
    id:i+1,key:'watch:network:'+b.mountpoint,mountpoint:b.mountpoint,acked_at:date(30)
  })):[];
  api['/api/v1/watch']={config:{enabled:true,move_warn_m:0.05,move_crit_m:0.2,sustain_min:10,correct_after_h:6,auto_degrade:true,auto_restore:true,auto_correct:false,notify_owner:probleme||grand}};
  api['/api/v1/watch/bases']=suivi;
  api['/api/v1/network']={stations:suivi.filter(b=>b.verdict==='moved').map(b=>({
    mountpoint:b.mountpoint,identifiable:true,verdict:'moved',de:b.evidence.ppp_dh_med,dn:0,du:0.03,updated_at:date(1)
  }))};
  api['/api/v1/bases-settings']={notify_owner:probleme||grand};
  api['/api/v1/watch/uncertainty']={enabled:false,min_solutions:3,min_share:0.8};
  const compte={archived:grand?118:5};
  for (const b of items) compte[b.state]=(compte[b.state]||0)+1;
  api['/api/v1/overview']={bases_by_state:compte,bases:{active:total}};
  const journal = [
    ['LAVAL','active','degraded','moved',42],
    ['MAYEN','degraded','quarantine','manual',1030],
    ['GORRON','degraded','active','restored',1347],
    ['JUVIG','active','degraded','silent',2929],
    ['PONTI','active','quarantine','manual',4105],
    ['ANCEN','degraded','archived','archive',8648]
  ];
  const history=journal.filter((ligne,i)=>probleme||grand&&i!==0||[2,3,5].includes(i))
    .map(([mountpoint,from,to,reason,minutes])=>({mountpoint,from,to,reason,at:date(minutes),by:['manual','archive'].includes(reason)?'operator':'watch'}));
  api['/api/v1/moderation/base-rules']=partiel?r=>r.fulfill({status:503,json:{code:'indisponible'}}):
    {rules:['muette','deplacee','mobile','altitude','hors_plaque','mer'].map(code=>({code,enabled:true,updated_at:null})),
      moved_action:'degrade',thresholds:{silent_min:30,altitude_m:50},findings,
      history};
  if(partiel) {
    // La surveillance est indisponible en même temps que les règles.
    // Les données des bases restent lisibles, sans en déduire une action automatique.
    api['/api/v1/watch']=api['/api/v1/moderation/base-rules'];
    api['/api/v1/watch/bases']=api['/api/v1/moderation/base-rules'];
    api['/api/v1/bases-settings']=api['/api/v1/moderation/base-rules'];
  }
  return {instant,preparer:async main=>{
    if (probleme) {
      await main.locator('.m-dep [data-op=quarantaine][data-mp=LAVAL]').first().click();
      await main.locator('#bm-question').waitFor();
    }
  }};
}
