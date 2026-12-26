// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert=require('node:assert/strict');
require('./vigie-ergonomie.cjs')(async ({bloc,ouvrir,api,erreurs})=>{
  const main=bloc.locator('main');
  api['/api/v1/caster/status']={};
  api['/api/v1/caster/settings']={settings:[],to_apply:[]};
  api['/api/v1/public-status/consent']={bases:[{mountpoint:'TEMOIN',enabled:true}]};
  for(const erreur of [500,503,0]){
    api['/api/v1/public-status/settings']=erreur?r=>r.fulfill({status:erreur,json:{code:'unavailable'}}):{setting_unreadable:true,enabled:false};
    await ouvrir('caster.html');
    await main.getByRole('link',{name:'Accès et sécurité'}).click();
    await main.getByText('TEMOIN',{exact:false}).first().waitFor();
    assert.deepEqual(erreurs,[]);
    const txt=await main.innerText();
    assert.match(txt,/TEMOIN/);
    assert.ok(await main.locator('a[href="pages-publiques.html"]').count());
    assert.equal(await main.locator('a[href="/points-de-montage"]').count(),0);
    const resume=main.locator('fieldset').filter({hasText:'TEMOIN'});
    assert.doesNotMatch(await resume.innerText(),/éteinte/i);
    if(!erreur)assert.match(txt,/réglage illisible/i);
  }
  console.log('Caster · accords conservés sur lecture absente et réglage illisible');
}).catch(e=>{console.error(e);process.exitCode=1;});
