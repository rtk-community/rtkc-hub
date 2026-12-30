// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
const essai = require('./vigie-ergonomie.cjs');
const url = '/api/v1/corrections';
function trajet(cas) {
  const grand = cas === 'grand' || cas === 'volume', panne = cas === 'panne', neuf = cas === 'neuf', muet = ['muet','silence-ssr','silence-sans-date'].includes(cas);
  const n = neuf ? 0 : cas === 'volume' ? 10000 : grand ? 2431 : cas === 'petit' ? 3 : 42;
  const silent = grand ? 12 : panne ? 1 : 0;
  const lignes = [];
  function ligne(kind, mp, fixed, flot, other, unknown) {
    const mesures = ({
      grand:{near:[1041,96,21,46,1.2],dir:[960,88,12,82,1.1],vbs:[31,4,0,2,1.6],tr:[71,9,0,6,1.4],ssr:[0,0,2,3,null]},
      panne:{near:[51,9,2,12,1.2],dir:[19,3,0,6,1.1],vbs:[7,3,0,1,1.6],ssr:[0,0,1,4,null]},
      petit:{near:[5,1,0,1,1.2],dir:[4,0,0,0,1]}
    })[cas]?.[kind];
    let age = 1.2;
    if (mesures) [fixed,flot,other,unknown,age] = mesures;
    const total = fixed + flot + other + unknown;
    const entrees = kind==='ssr' ? 3 : kind==='tr' ? 4 : kind==='near' ? n-(grand?30:panne?3:0) :
      kind==='vbs' ? (grand?1980:panne?6:n) : n;
    const contenu = cas==='grand' ? (kind==='near'?[2102,287,5]:[2114,293,7]) :
      panne ? [kind==='near'?36:38,3,0] : [n,0,0];
    const broken = ['panne','double','silence-ssr','silence-sans-date'].includes(cas) && kind === 'ssr';
    const erreur = cas === 'double' && kind === 'vbs';
    const ssr = kind === 'ssr';
    const calme = silent && kind === 'dir';
    const coupe = ['partiel','regle','arret'].includes(cas) && kind === 'tr';
    lignes.push({kind, state:calme ? 'warn' : broken || erreur || coupe ? 'broken' : muet ? 'unknown' : 'ok',
      cause:calme ? 'bases_some_silent' : coupe ? (cas==='partiel'?'tr_no_output':'tr_error') : broken ? 'ssr_no_computation' : erreur ? 'vbs_missing_program' : null,
      step:calme ? 'from' : coupe ? (cas==='partiel'?'out':'hub') : broken || erreur ? 'hub' : null, since_s:broken ? 720 : null,
      from:muet&&!ssr ? null : {count:entrees,ok:['near','vbs'].includes(kind)?null:entrees-(kind==='dir'?silent:0),
        names:n===3&&['near','dir'].includes(kind)?['FERME','GORRON','LASSAY']:null},
      out:kind==='tr'?{count:4,ok:cas==='arret'?0:coupe?3:4,mountpoints:null}:
        {mountpoints:mp?[mp]:null,count:mp?1:muet?null:grand?728:panne?19:2,ok:null},
      rovers:muet ? null : {total,fixed,float:flot,other,unknown,fallback:kind === 'vbs' ? (panne?0:3) : null,age_median_s:age},
      detail:{...(ssr?{last_computed_at:broken?'2026-01-03T11:48:00Z':'2026-01-03T11:59:49Z',ppp_bases:2}:{}),
        content:!muet&&entrees&&['near','dir'].includes(kind)?{measured:entrees,msm7:contenu[0],msm4:contenu[1],
          neither:entrees-contenu[0]-contenu[1],no_position:contenu[2]}:null,
        cuts:ssr ? {covered_s:86400,count:1,seconds:720} : null}});
  }
  ligne('near','NEAR',neuf ? 0 : grand ? 7850 : 6,neuf ? 0 : 2,0,0);
  ligne('dir',null,neuf ? 0 : 3,0,0,neuf ? 0 : 1);
  if (!neuf && cas !== 'petit') {
    ligne('vbs','VBS',9,2,1,1);
    if (['partiel','regle','arret'].includes(cas) || grand) ligne('tr',null,2,1,1,0);
    ligne('ssr','SSRA00RTK0',0,0,1,4);
  }
  if(neuf) {
    Object.assign(lignes[0],{state:'broken',step:'from',cause:'near_no_base'});
    lignes[1].state='unknown';
    lignes[1].out.count=0;
  }
  const rovers = muet ? null : lignes.reduce((a,l) => ({total:a.total+l.rovers.total,
    fixed:a.fixed+l.rovers.fixed,other:0}),{total:0,fixed:0});
  return {schema:'rtkc.corrections/1',demo:cas === 'demo',at:'2026-01-03T12:00:00Z',observed:{at:cas==='silence-sans-date'?null:muet?'2026-01-03T11:59:20Z':'2026-01-03T11:59:50Z',state:cas==='silence-sans-date'?'unknown':muet?'stale':'ok',age_s:cas==='silence-sans-date'?null:muet?40:10},
    bases:muet ? null : {total:n,received:n-silent,silent,names:n===3?['FERME','GORRON','LASSAY']:null},rovers,lines:lignes,
    off:lignes.length === 2 ? ['vbs','ssr','tr'] : lignes.some(l=>l.kind==='tr') ? [] : ['tr']};
}

function contrat(exemples,doc) {
  function forme(v,modele){
    assert.deepEqual(Object.keys(v).sort(),Object.keys(modele).sort());
  }
  const temoin=exemples[0];
  forme(doc,temoin);
  forme(doc.observed,temoin.observed);
  if(doc.bases)forme(doc.bases,temoin.bases);
  if(doc.rovers)forme(doc.rovers,temoin.rovers);
  for(const l of doc.lines){
    const refs=exemples.flatMap(x=>x.lines.filter(y=>y.kind===l.kind));
    const r=refs[0];
    forme(l,r);forme(l.detail,r.detail);forme(l.out,r.out);
    if(l.from)forme(l.from,temoin.lines.find(y=>y.kind==='dir').from);
    if(l.rovers)forme(l.rovers,r.rovers);
    if(l.detail.cuts)forme(l.detail.cuts,temoin.lines.find(y=>y.kind==='ssr').detail.cuts);
    if(l.detail.content)forme(l.detail.content,temoin.lines.find(y=>y.kind==='dir').detail.content);
    assert(refs.some(y=>y.state===l.state && y.step===l.step && y.cause===l.cause),
      [l.kind,l.state,l.step,l.cause].join(' · '));
  }
}

essai(async ({page,bloc,api,ouvrir,lectures,erreurs}) => {
  const capture = process.env.VIGIE_CAPTURES;
  const exemples=JSON.parse(require('node:child_process').execFileSync(
    process.argv[4]||path.resolve(process.argv[3]||'c/rtkc-hub/build/gen/vigie','../../test-corrections-san'),['--exemples'],{encoding:'utf8'}));
  const fausse=trajet('grand');
  delete fausse.lines[0].out.ok;
  assert.throws(()=>contrat(exemples,fausse),assert.AssertionError);
  const etat=trajet('grand');
  etat.lines[0].state='inventé';
  assert.throws(()=>contrat(exemples,etat),assert.AssertionError);
  await page.addInitScript(()=>{
    const {theme,langue,daltonien}=JSON.parse(window.name);
    localStorage.setItem('rtkc.animations','off');
    localStorage.setItem('rtkc.lang',langue);
    localStorage.setItem('rtkc.theme',theme);
    localStorage.setItem('rtkc.daltonien',daltonien?'1':'0');
  });
  async function ecran(cas, largeur, theme, langue = 'fr', daltonien = false) {
    await page.setViewportSize({width:largeur,height:900});
    await page.evaluate(v=>{window.name=JSON.stringify(v);},{theme,langue,daltonien});
    api['/api/v1/branding/name'] = {name:'Réseau Bocage'};
    api[url] = trajet(cas);
    contrat(exemples,api[url]);
    api['/api/v1/overview'].bases = {active:api[url].bases ? api[url].bases.total : 0};
    const avant = lectures.length;
    await ouvrir('flux.html');
    await require('./vigie-style.cjs')(bloc.locator('main'));
    assert.deepEqual(erreurs,[]);
    const main = bloc.locator('main');
    await main.locator(cas === 'neuf' ? '.neuf' : '.traj').waitFor();
    assert.equal(lectures.slice(avant).filter(x=>x === url).length,1);
    assert.equal(await bloc.getAttribute('data-lang'),langue);
    assert.equal(await main.locator('.r2 a[aria-current]').getAttribute('href'),'flux.html');
    if (cas === 'neuf') {
      assert.equal(await main.locator('.nat,.ver').count(),0);
      assert.equal(await main.locator('.neuf li').count(),4);
    } else {
      assert.equal(await main.locator('.nat').count(),api[url].lines.length);
      assert.equal(await main.locator('.ver[role=alert]').count(),Number(['panne','double','partiel','regle','arret'].includes(cas)));
      if (cas === 'grand' || cas === 'volume') {
        assert.match(await main.locator('.k-dir .de').innerText(),/12 (muettes|silent)/);
        assert.match(await main.locator('.k-dir .so').innerText(),/en service|in service/);
        assert.match(await main.locator('.k-near .de').innerText(),/30 (hors de|outside) NEAR/);
      }
      if (cas.startsWith('silence-')) {
        const alerte = await main.locator('.ver.warn').innerText();
        assert.match(alerte,/Le caster ne répond plus|The caster no longer answers/);
        assert.equal(/Dernier relevé à|Last reading at/.test(alerte),cas==='silence-ssr');
        assert.equal(await main.locator('.k-ssr.casse .det').isVisible(),true);
      }
      if (['partiel','regle','arret'].includes(cas)) {
        const ligne = main.locator('.k-tr');
        assert.equal(/\brupt-/.test(await ligne.getAttribute('class')),cas==='arret');
        assert.match(await main.locator('.ver.err').innerText(),cas==='arret'?/4 (flux ne sortent plus|streams stopped)/:/3 (flux sur 4|of 4 streams)/);
      }
      if (cas === 'partiel') assert.match(await main.locator('.k-tr .so').innerText(),/3 (flux sur 4|of 4 streams)/);
      if (cas === 'panne') assert.equal(await main.locator('.ver.err .gros').count(),1);
      if (cas === 'panne') assert.equal(await main.locator('.k-ssr .det').count(),1);
      if (cas === 'double') assert.equal(await main.locator('.k-vbs .det').count(),1);
      if (cas === 'muet') assert.equal(await main.locator('.cbar,.casse').count(),0);
      if (cas === 'petit') {
        const b = main.locator('[data-k=near]');
        await b.focus();
        await b.press('Enter');
        assert.equal(await b.getAttribute('aria-expanded'),'true');
        await page.evaluate(()=>Vigie.rafraichir());
        assert.equal(await b.getAttribute('aria-expanded'),'true');
        assert.ok(await b.evaluate(x=>x === document.activeElement));
      }
    }
    await page.evaluate(()=>document.fonts.ready);
    assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth <= innerWidth),cas+' '+largeur);
    if (!daltonien) await require('./vigie-fidelite.cjs').relever(main,
      '1-corrections-'+cas+(langue === 'en' ? '-en' : '')+'-'+largeur+'-'+(theme === 'light' ? 'clair' : 'sombre'));
    if (capture) await page.screenshot({animations:'disabled',fullPage:true,path:path.join(capture,
      '1-corrections-'+cas+(langue === 'en' ? '-en' : '')+'-'+largeur+'-'+(theme === 'light' ? 'clair' : 'sombre')+'.png')});
  }
  for (const cas of ['petit','grand','volume','neuf','panne','partiel','regle','arret','double','demo','muet','silence-ssr','silence-sans-date']) {
    await ecran(cas,1440,'light','en');
    await ecran(cas,390,'dark','en');
    for (const w of [390,1440]) for (const theme of ['light','dark']) await ecran(cas,w,theme);
  }
  await ecran('muet',360,'dark','en',true);
  await ecran('double',390,'light','fr',true);
  await ecran('demo',1440,'dark');
  const main=bloc.locator('main');
  // Liste des bases illisible : NEAR ne peut pas dire « toutes ».
  await page.evaluate(()=>{window.name=JSON.stringify({langue:'fr',theme:'light'});});
  api[url]={...trajet('grand'),bases:null};
  await ouvrir('flux.html');
  assert.match(await main.locator('.k-near .de').innerText(),/inconnu/);
  assert.doesNotMatch(await main.locator('.k-near .de').innerText(),/toutes/);
  assert.equal(await main.locator('.neuf li').count(),0);
  for(const langue of ['fr','en']){
    await page.evaluate(l=>{window.name=JSON.stringify({langue:l,theme:'light'});},langue);
    const actif=trajet('neuf');
    const vbs=trajet('grand').lines.find(l=>l.kind==='vbs');
    vbs.from.count=0;
    Object.assign(vbs.rovers,{total:0,fixed:0,float:0,unknown:0,other:0,fallback:0,age_median_s:null});
    actif.lines.push(vbs);
    actif.off=actif.off.filter(k=>k!=='vbs');
    contrat(exemples,actif);
    api[url]=actif;
    await ouvrir('flux.html');
    assert.equal(await bloc.getAttribute('data-lang'),langue);
    assert.equal(await main.locator('.ver').count(),0);
    assert.match(await main.locator('.neuf').innerText(),langue==='fr'?/Il attend une base/:/It waits for a base/);
    assert.equal(await main.locator('.neuf li:last-child svg path').getAttribute('d'),'M4 21v-2a8 7 0 0 1 16 0v2');
    for(const [secondes,texte] of [[59,'59 s'],[60,'1 min'],[3599,'59 min'],[3600,'1 h'],
      [4000,'1 h 06 min'],[86340,'23 h 59 min'],[90061,'25 h 01 min']]){
      const doc=trajet('panne');
      const ssr=doc.lines.find(l=>l.kind==='ssr');
      // Utiliser les coupures pour les durées courtes, le défaut de calcul au-delà de cinq minutes.
      if(secondes<=300){
        ssr.detail.cuts.seconds=secondes;
      } else {
        ssr.since_s=secondes;
        ssr.detail.last_computed_at=new Date(Date.parse(doc.at)-secondes*1000).toISOString();
      }
      api[url]=doc;
      await ouvrir('flux.html');
      const contenu=await main.locator(secondes<=300?'.k-ssr .det':'.ver.err').innerText();
      assert(contenu.includes(texte),langue+' '+secondes+' '+contenu);
      assert(!contenu.includes('1501 min'));
    }
    for(const total of [0,1,2]){
      const doc=trajet('petit');
      Object.assign(doc.lines[1].rovers,{total,fixed:total});
      doc.rovers.total=doc.lines[0].rovers.total+total;
      doc.rovers.fixed=doc.lines[0].rovers.fixed+total;
      api[url]=doc;
      await ouvrir('flux.html');
      const mot=total===1 || langue==='fr'&&!total?'rover':'rovers';
      assert.equal((await main.locator('.k-dir .ro .nb').innerText()).replace(/\s+/g,' '),total+' '+mot);
    }
    console.log(langue+' : hub vide avec VBS, silhouette, 7 durées, 0, 1 et 2 rovers');
  }
  await page.evaluate(()=>{window.name=JSON.stringify({langue:'fr',theme:'light'});});
  // VBS+ est à l'étude : même si le hub en parle, le schéma ne le montre à personne, ni en ligne ni dans « Éteint ».
  api['/api/v1/me'].role = 'admin';
  api[url] = trajet('petit');
  api[url].off.push('vbsp');
  api[url].lines.push({...api[url].lines[0],kind:'vbsp',state:'broken',cause:'vbsp_absent',step:'hub'});
  await ouvrir('flux.html');
  await bloc.locator('.traj').waitFor();
  assert.equal(await bloc.locator('main .k-vbsp,main a[href="vbs-plus.html"]').count(),0);
  assert.doesNotMatch(await bloc.locator('main').innerText(),/VBS\+/);
  api['/api/v1/me'].role = 'viewer';
  api[url] = trajet('petit');
  api[url].lines[0].out.mountpoints = ['<i id="interdit">x</i>'];
  api[url].lines[0].cause = 'inconnue';
  await ouvrir('flux.html');
  await bloc.locator('.traj').waitFor();
  assert.equal(await bloc.locator('#interdit,main a[href="vbs-plus.html"]').count(),0);
  assert.match(await bloc.locator('.k-near').innerText(),/état inconnu/i);
  api[url] = r=>r.fulfill({status:500,json:{}});
  await ouvrir('flux.html');
  await bloc.locator('main .vide a.va').waitFor();
  api[url] = trajet('neuf');
  await bloc.locator('main .vide a.va').click();
  await bloc.locator('.neuf').waitFor();
  assert.equal(await bloc.locator('main .neuf a').count(),0);
  console.log('Corrections · rôles, états, clavier, relecture et largeurs vérifiés');
}).catch(e=>{console.error(e);process.exitCode=1;});
