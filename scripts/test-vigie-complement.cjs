// SPDX-License-Identifier: AGPL-3.0-or-later
// Scénarios complémentaires des boutons grisés et sensibles du Hub.
// Données fictives. Les demandes sont capturées en mémoire avant envoi.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
essai(async ({page,bloc,api,ouvrir,erreurs})=>{
  const vues=[], demandes=[], questions=[];
  await page.routeWebSocket('**/*',()=>{});
  page.on('dialog',d=>{questions.push(d.message());return d.dismiss();});
  await page.route('**/api/**',r=>{
    const req=r.request(),url=new URL(req.url());
    if(req.method()==='GET') return r.fallback();
    if(url.origin!==new URL(page.url()).origin || url.hostname!=='127.0.0.1') return r.fallback();
    demandes.push([req.method(),url.pathname,req.postDataJSON()]);
    return r.fulfill({status:409,json:{error:'Interception du test'}});
  });
  const bases=Array.from({length:17},(_,i)=>({mountpoint:'TEST'+String(i).padStart(2,'0'),state:'active',origin:'local'}));
  const libre={mountpoint:'ESSAI',state:'active',followed:false};
  const ginan={id:8,name:'ginan',enabled:true,weight:0,kind:'ssr',daily:[]};
  Object.assign(api,{
    '/api/v1/bases':{items:bases}, '/api/v1/bases-extras':{items:[]}, '/api/v1/users':[],
    '/api/v1/monitoring':[libre,{mountpoint:'PAUSE',state:'quarantine',followed:false}],
    '/api/v1/vbs':{enabled:false}, '/api/v1/ssr':{sources:[ginan],config:{ginan_enabled:true,ginan_orbit_mountpoint:''}},
    '/api/v1/ppp':{bases:[]}, '/api/v1/host/resources':{application_available:true,policy:{revision:7,desired:{cpus:1,memory_mib:4096}},
      observation:{fresh:true,capacity:{memory_bytes:16000000000,online_cpu_ids:[0,1,2,3]},services:[{service:'ginan'}]}},
    '/api/v1/host':{state:{},last:{at:new Date().toISOString(),data:{containers:[]}}}, '/api/v1/host/history':[], '/api/v1/updates/releases':{items:[]}
  });
  const bouton=name=>bloc.getByRole('button',{name,exact:true});
  const verifier=async (nom,fn)=>{
    demandes.length=0; questions.length=0;
    try{await fn();console.log('ok',nom);}
    catch(e){vues.push(nom);console.error('ÉCHEC',nom,e.message.slice(0,200));}
  };
  page.setDefaultTimeout(2800);
  for(const width of [390,1440]){
    await page.setViewportSize({width,height:900});
    await verifier(width+' pagination Bases',async()=>{
      await ouvrir('bases.html');
      const avant=bouton('Précédentes'),apres=bouton('Suivantes');
      assert(await avant.isDisabled()); assert(await apres.isEnabled());
      await apres.click();
      assert(await avant.isEnabled());assert(await apres.isDisabled());
      assert.match(await bloc.locator('main').innerText(),/15 à 17 sur 17/);
      await avant.click();
      assert(await avant.isDisabled());assert(await apres.isEnabled());
      assert.match(await bloc.locator('main').innerText(),/1 à 14 sur 17/);
      assert.deepEqual(demandes,[]);
    });
    await verifier(width+' suivi sans abonnement',async()=>{
      await ouvrir('signal.html');
      await bouton('Suivre une base').click();
      await page.locator('#sg-suivre').waitFor();
      assert.deepEqual(await page.locator('#sg-suivre option').evaluateAll(l=>l.map(o=>o.value)),['ESSAI']);
      await page.locator('[data-annuler]:visible').click();
      assert.deepEqual(demandes,[]);
    });
    await verifier(width+' Ginan, éligibilité et annulation',async()=>{
      ginan.daily=[];
      await ouvrir('ginan.html');
      assert.equal(await bloc.locator('[data-demo-illisible]').count(),1);
      const meler=bouton('Mêler au combiné (poids 1)');
      assert(await meler.isDisabled());
      ginan.daily=Array.from({length:4},(_,k)=>({day:new Date(Date.now()-86400000*k).toISOString().slice(0,10),samples:500,ok_samples:490}));
      await page.evaluate(()=>Vigie.rafraichir());
      assert(await meler.isEnabled());
      await meler.click();
      const confirmation=bloc.getByRole('alertdialog');
      assert.equal(await confirmation.count(),1);
      assert.match(await confirmation.innerText(),/Ginan/i);
      await page.keyboard.press('Escape');
      assert.equal(await confirmation.count(),0);
      assert.deepEqual(demandes,[]);
    });
    for(const [nom,lib,question,action] of [
      ['mises-a-jour','Mettre à jour le hub',/Mettre à jour le hub/,'hub-update'],
      ['mises-a-jour','Mettre à jour le système',/Installer les mises à jour du système/,'upgrade'],
      ['serveur','Redémarrer…',/Redémarrer la machine/,'reboot'],
      ['serveur','Nettoyer…',/Nettoyer la machine/,'prune'],
      ['ginan','Appliquer au seul conteneur Ginan',/Ginan/,'ginan']
    ]) await verifier(width+' '+lib,async()=>{
      await ouvrir(nom+'.html'+(action==='ginan'?'#gn-budget':''));
      const b=bouton(lib), dlg=page.locator('.voile .dlg:visible');
      await b.click();
      assert.match(await dlg.locator('h2').innerText(),question);
      assert.equal(await dlg.locator('.pied button:focus').innerText(),'Annuler');
      await page.keyboard.press('Enter');
      await dlg.waitFor({state:'hidden'});
      assert.deepEqual(demandes,[]);
      await b.click();
      await dlg.locator('.pied button').last().click();
      await page.evaluate(()=>new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r))));
      assert.equal(demandes.length,1);
      const [m,chemin,corps]=demandes[0];
      assert.equal(m,'POST');
      if(action==='ginan'){
        assert.equal(chemin,'/api/v1/host/resources/apply');
        assert.equal(corps.expected_revision,7);assert.equal(corps.confirmed,true);
      }else{
        assert.equal(chemin,'/api/v1/host/request');assert.equal(corps.action,action);
      }
    });
  }
  assert.deepEqual(erreurs,[]);assert.deepEqual(vues,[]);
}).catch(e=>{console.error(e);process.exitCode=1;});
