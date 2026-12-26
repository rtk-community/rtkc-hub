// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('3-pages','pages-publiques.html',['neuf','partiel','lecture'],(api,etat)=>{
  api['/api/v1/me'].role = etat==='lecture'?'viewer':'admin';
  api['/api/v1/public-pages/settings']={settings:['etat','couverture','recepteurs','bilan','aide','vie_privee','rover','cache_s']
    .map((k,i)=>({key:'pages_publiques.'+k,switch:i<7,title_fr:k+' (/etat)',title_en:k+' (/etat)',reason_fr:'Recommandé',value:etat!=='neuf'&&i<2?1:0}))};
  api['/api/v1/public-status/settings']={enabled:false,setting_unreadable:etat==='partiel'};
  api['/api/v1/public-pages/operator']={name:'Club'};
  // Clé d'un hub plus récent, inconnue de la page : seul le titre court avant la parenthèse sert de nom.
  api['/api/v1/public-pages/settings'].settings.push({key:'pages_publiques.future',switch:true,title_fr:'Page future',title_en:'Future page',value:0});
  api['/api/v1/security/csp']={mode:etat==='partiel'?'bloquant':'rapport',reports:[],retention_days:182,oldest_day:'2026-11-25'};
},async ({main,etat,lg})=>{
  const tailles=await main.locator('.srv > section').evaluateAll(l=>l.map(el=>el.offsetWidth));
  assert.equal(tailles.length,3);
  assert.equal(new Set(tailles).size,1,'trois cartes de même largeur');
  // Sécurité des pages : ce que veut dire l'interrupteur, une date lisible, un seul modèle d'interrupteur.
  const pli=main.locator('#pp-avance');
  assert.equal(await pli.count(),1);
  if(!await pli.evaluate(d=>d.open)) await pli.locator('summary').click();
  const dit=await pli.innerText();
  assert.match(dit,etat==='partiel'?/Allumé : le navigateur refuse ce que le hub n’a pas prévu|On: the browser refuses/:
    /Éteint : le hub signale seulement ce qu’il bloquerait\. À allumer après deux semaines|Off: the hub only reports what it would block/);
  assert.match(dit,lg==='fr'?/25 nov\. 2026/:/Nov 25 2026/);
  assert.doesNotMatch(dit,/2026-11-25/);
  assert.deepEqual(await pli.locator('.interrupteur').evaluateAll(l=>l.map(e=>[e.offsetWidth,e.offsetHeight])),[[52,30]]);
  assert.match(await main.innerText(),/nom par défaut du serveur|server default/);
  const taillesBoutons=await main.locator('#pp-pages .sw [role]').evaluateAll(l=>l.map(el=>{
    const rect=el.getBoundingClientRect(), rond=el.firstElementChild.getBoundingClientRect();
    return [rect.width,rect.height,rond.width,rond.height,rond.top-rect.top,rond.left-rect.left];
  }));
  assert.equal(taillesBoutons.length,etat==='partiel'?8:9);
  for(const [i,t] of taillesBoutons.entries()) {
    assert.deepEqual(t,[52,30,22,22,4,etat!=='neuf'&&i<2?26:4]);
  }
  for(const bouton of await main.locator('#pp-pages button[role=switch]').all()) {
    assert.equal(await bouton.getAttribute('data-cle'),await bouton.evaluate(b=>{
      const k=b.closest('li').dataset.cle;
      return k==='points'?k:'pages_publiques.'+k;
    }));
    assert.ok((await bouton.getAttribute('aria-label')).endsWith(await bouton.locator('..').locator(':scope > span').first().innerText()));
    // Le nom court de la ligne, jamais le titre technique ; aussi pour une clé inconnue.
    assert.equal((await bouton.getAttribute('aria-label')).split(/ ?: /)[0],await bouton.evaluate(b=>b.closest('li').querySelector('b').textContent));
    assert.equal(await bouton.evaluate(b=>b.tabIndex),0);
  }
  assert.equal(await main.locator('#pp-pages .pp li [role="switch"]').count(),etat==='lecture'?0:etat==='partiel'?8:9);
  assert.equal(await main.locator('a[href="/etat"]').count(),etat==='neuf'?0:1);
  assert.equal(await main.locator('.pp li .nic').count(),9);
  assert.equal(await main.locator('.fg.n3').count(),1);
  assert.doesNotMatch(await main.innerText(),/cache_s|Recommandé|\(\/etat\)/);
});
