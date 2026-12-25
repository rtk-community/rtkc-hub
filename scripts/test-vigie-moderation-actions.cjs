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
}).catch(e=>{console.error(e);process.exitCode=1;});
