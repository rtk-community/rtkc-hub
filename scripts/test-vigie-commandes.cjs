// SPDX-License-Identifier: AGPL-3.0-or-later
// Vrais écrans Vigie, données en mémoire. Les demandes d'écriture s'arrêtent dans Chromium.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({ page, bloc, api, ouvrir, erreurs }) => {
  const essais = [], demandes = [], questions = [];
  let accepter = false, refuser = false;
  await page.routeWebSocket('**/*', () => {});
  page.on('dialog', async d => {
    questions.push(d.message());
    if (accepter) await d.accept(); else await d.dismiss();
  });
  const locale = '/api/v1/';
  const get = (cle, json) => { api[locale + cle] = json; };
  get('users', []);
  get('roles', []);
  get('vbs', {enabled:false});

  get('ssr', {sources:[], settings:{}, status:{}, config:{enabled:false}});
  get('ppp', {bases:[]});
  get('conservation', {days:30, max_days:182});
  get('transforms', [
    {id:1, name:'Essai A', source_mount:'TEST', target_mount:'COPIE', rules:{}, enabled:true},
    {id:2, name:'Essai B', source_mount:'TEST', target_mount:'BIS', rules:{}, enabled:true}
  ]);
  await page.route('**/api/**', async r => {
    const req = r.request(), url = new URL(req.url());
    if (req.method() === 'GET') return r.fallback();
    if (url.hostname !== '127.0.0.1' || url.origin !== new URL(page.url()).origin) return r.fallback();
    demandes.push([req.method(),url.pathname,req.postDataJSON()]);
    return r.fulfill(refuser ? {status:409,json:{error:'Conflit'}} : {status:200,json:{}});
  });
  const finir = () => page.evaluate(() => new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve))));
  const scenario = async (nom, fn) => {
    demandes.length = 0; questions.length = 0; accepter = false; refuser = false;
    try {
      await fn();
      console.log('ok',nom);
    } catch (e) {
      console.error('ÉCHEC',nom,e.message.slice(0,200));
      essais.push(nom);
    }
  };
  const button = name => bloc.getByRole('button', {name,exact:true});
  const principale = bloc.locator('main');
  const uniquement = async (methode, chemin, corps) => {
    await finir();
    assert.deepEqual(demandes,[[methode,locale+chemin,corps]]);
  };
  page.setDefaultTimeout(2600);
  for (const width of [390,1440]) {
    await page.setViewportSize({width,height:900});
    await scenario(width+' arrêt ciblé, annulation puis confirmation', async () => {
      await ouvrir('transformations.html');
      if (width === 390) await bloc.locator('#tr-choix').selectOption({label:'TEST → BIS'});
      const arret = button('Arrêter').last();
      await arret.click();
      await finir();
      assert.equal(questions.length,1,'demande de confirmation');
      assert.match(questions[0],/Essai B/); assert.match(questions[0],/TEST → BIS/);
      assert.deepEqual(demandes,[]);
      assert(await arret.isEnabled());
      accepter = true;
      refuser = true;
      await arret.press('Enter');
      await uniquement('PATCH','transforms/2',{enabled:false});
      assert.equal(questions.length,2);
      assert(await arret.isEnabled(),'réessai possible après refus');
    });
    const moi = { id:'actuelle',current:true };
    const quitter = button('Déconnecter les autres appareils');
    for (const adresse of ['comptes.html','comptes.html#appareils']) {
    const lieu=adresse.endsWith('appareils')?' (onglet Appareils connectés)':' (Votre compte)';
    for (const [etat,reponse] of [
      ['vide',{sessions:[]}],['courante',{sessions:[moi]}],
      ['erreur',route=>route.fulfill({status:500,json:{}})],
      ['incomplète',{sessions:[{id:'sans-etat'}]}]
    ]) await scenario(width+' appareils '+etat+lieu,async () => {
      get('me/sessions',reponse);
      await page.goto('about:blank');
      await ouvrir(adresse);
      await quitter.waitFor();
      assert(await quitter.isDisabled(),'aucune révocation possible');
      const texte = await principale.innerText();
      assert.match(texte,/vide|courante/.test(etat)?/Aucun autre appareil connecté/:/Liste des appareils indisponible/);
      assert.doesNotMatch(texte,/Les autres appareils sont déconnectés/);
      assert.deepEqual(demandes,[]);
    });
    await scenario(width+' révocation des seules autres sessions'+lieu,async()=>{
      get('me/sessions',{sessions:[moi,{id:'autre',current:false}]});
      await page.goto('about:blank');
      await ouvrir(adresse);
      await quitter.click();
      await uniquement('DELETE','me/sessions/autre',null);
      await principale.getByText('Les autres appareils sont déconnectés.',{exact:true}).waitFor();
    });
    }
    await scenario(width+' SSR, accès au formulaire distinct de sa lecture',async()=>{
      await ouvrir('ssr.html');
      assert.equal(await bloc.locator('[data-demo-illisible]').count(),1);
      assert.equal(await bloc.locator('#ssr-lire-st, #ssr-form').count(),0);
      const ouvrirFormulaire=bloc.locator('#ssr-ajouter');
      assert.equal((await ouvrirFormulaire.innerText()).trim(),'Ajouter une source');
      await ouvrirFormulaire.click();
      assert.equal(await bloc.locator('#ssr-f-genre:focus').count(),1);
      assert.equal(await bloc.locator('#ssr-f-hote').inputValue(),'');
      assert.deepEqual(demandes,[]);
      await button('Lire la sourcetable').click();
      await principale.getByText(/Indiquez d’abord l’hôte/).waitFor();
      assert.equal(await bloc.locator('#ssr-f-hote:focus').count(),1);
      assert.deepEqual(demandes,[]);
    });
    await scenario(width+' données, activation et retour à la valeur de départ',async()=>{
      await ouvrir('systeme-donnees.html');
      const sauver=bloc.locator('.save button'), jours=bloc.locator('#f990657');
      await sauver.waitFor();
      assert(await sauver.isDisabled(),'aucune modification');
      await jours.fill('45');
      assert(await sauver.isEnabled());
      await jours.fill('30');
      assert(await sauver.isDisabled(),'choix initial rétabli');
      await jours.fill('400');
      await sauver.click();
      assert(await bloc.locator('#f990657:focus').count());
      assert.deepEqual(demandes,[]);
      await jours.fill('45');
      await sauver.click();
      await uniquement('PUT','conservation',{days:45});
    });
  }
  assert.deepEqual(erreurs,[]);
  assert.deepEqual(essais,[]);
}).catch(e=>{ console.error(e); process.exitCode=1; });
