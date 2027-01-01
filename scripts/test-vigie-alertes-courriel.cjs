// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');

verifier('alertes-courriel','alertes.html',['sans-canal','courriel','refus','cadence','operateur','ancien'],(api,etat)=>{
  api['/api/v1/me'].role=etat==='operateur'?'operator':'admin';
  api['/api/v1/alerts']=[];
  api['/api/v1/alert-deliveries']=[];
  const sans=etat==='sans-canal';
  const infos={email:sans?null:'admin@example.invalid',email_available:!sans,watch:{etat:'eteinte'}};
  if(etat!=='ancien')infos.network={email:!sans,other:false};
  api['/api/v1/me/channels']=infos;
},async ({main,page,etat,lg,photo})=>{
  const bouton=main.getByRole('button',{name:lg==='fr'?'Envoyer un courriel d’essai':'Send a test email'});
  const texte=await main.innerText();
  assert.match(await main.locator('#al-veille').innerText(),lg==='fr'?/base de données/:/database/);
  if(etat==='sans-canal')assert.match(texte,/Personne ne sera prévenu|No one will be notified/);
  else assert.doesNotMatch(texte,/Personne ne sera prévenu|No one will be notified/);
  if(!['courriel','refus','cadence'].includes(etat)) {
    assert.equal(await bouton.count(),0);
    return;
  }
  assert.equal(await bouton.count(),1);
  const chemin=new URL('/api/v1/alert-deliveries/test-email',page.url()).href;
  const refus=etat==='refus',cadence=etat==='cadence',envois=[];
  const simuler=async r=>{
    const q=r.request();
    envois.push([q.method(),q.postDataJSON()]);
    await r.fulfill(cadence?{status:429,json:{code:'rate_limited',retry_after_s:42}}:refus?{status:502,json:{code:'smtp_auth'}}:{json:{ok:true}});
  };
  await page.route(chemin,simuler);
  try {
    await bouton.click();
    const message=main.locator('#al-resultat-essai');
    await message.filter({hasText:cadence?/par minute|per minute/:refus?/identifiant|credentials/:/accepté|accepted/}).waitFor({timeout:3000});
    assert.deepEqual(envois,[['POST',{}]]);
    assert.equal(await bouton.isEnabled(),true);
    await photo('-reponse');
  } finally {await page.unroute(chemin,simuler);}
});
