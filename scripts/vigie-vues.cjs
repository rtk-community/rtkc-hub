// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const essai = require('./vigie-ergonomie.cjs');
module.exports = function verifier(nom, fichier, cas, regler, verifier) {
  return essai(async env => {
    const {page,bloc,ouvrir,api,erreurs} = env;
    const main = bloc.locator('main');
    page.on('pageerror',e=>console.error(e.message));
    await page.addInitScript(()=>{
      const [langue,theme] = window.name.split('-');
      localStorage.setItem('rtkc.animations','off');
      localStorage.setItem('rtkc.lang',langue);
      localStorage.setItem('rtkc.theme',theme);
    });
    for (const etat of cas) {
      for (const [largeur,theme,lg] of [[1440,'light','fr'],[390,'dark','fr'],[1440,'dark','fr'],[390,'light','fr'],[390,'dark','en'],[1440,'light','en']]) {
        await page.setViewportSize({width:largeur,height:900});
        await page.evaluate(s=>{window.name=s;}, lg+'-'+theme);
        const debut = env.lectures.length;
        api['/api/v1/branding/name'] = {name:'Réseau Bocage'};
        const simulation = await regler(api,etat,lg);
        if(Number.isFinite(simulation?.instant)) await page.clock.setFixedTime(new Date(simulation.instant));
        const [vue,ancre] = fichier.split('#');
        await ouvrir(ancre ? vue+'?cas='+encodeURIComponent([etat,lg,theme,largeur].join('-'))+'#'+ancre : fichier);
        assert.equal(await bloc.getAttribute('data-lang'),lg);
        const photo = async (suite='') => {
          if (!process.env.VIGIE_CAPTURES) return;
          await page.evaluate(()=>document.fonts.ready);
          await page.screenshot({fullPage:true,animations:'disabled',
            path:path.join(process.env.VIGIE_CAPTURES,nom+'-'+etat+suite+(lg==='en'?'-en':'')+'-'+largeur+'-'+(theme==='light'?'clair':'sombre')+'.png')});
        };
        if (simulation?.preparer) await simulation.preparer(main);
        await require('./vigie-fidelite.cjs').relever(main,
          nom+'-'+etat+(lg==='en'?'-en':'')+'-'+largeur+'-'+(theme==='light'?'clair':'sombre'));
        await photo();
        await verifier({...env,main,etat,lg,photo,appels:env.lectures.slice(debut)});
        if (await page.locator('body.vues').count()) await require('./vigie-style.cjs')(main);
        assert.deepEqual(erreurs,[]);
        await page.evaluate(()=>document.fonts.ready);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth <= innerWidth),etat+' '+largeur);
      }
      console.log('ok',nom,etat);
    }
  }).catch(e=>{console.error(e);process.exitCode=1;});
};
