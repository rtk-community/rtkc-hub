// SPDX-License-Identifier: AGPL-3.0-or-later
// Banc local de rendu, avec les fichiers statiques et les données de démonstration du dépôt.
// Depuis c/rtkc-hub, node ../../scripts/test-vigie-temps-cartes.cjs [rapide|mesure|controle]
'use strict';
const fs = require('node:fs');
const http = require('node:http');
const path = require('node:path');
const assert = require('node:assert/strict');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const faux = require('./vigie-bases-faux-hub.cjs');
const statique = require('./hub-statique.cjs');
const { setTimeout: attendre } = require('node:timers/promises');
const mode = process.argv[2] || 'controle';
const tours = mode === 'mesure' ? 5 : 1;
const simu = Array.from({length: 240}, (_, i) => ({
  session_id: i + 1, lat: 46 + (i % 15) / 8, lon: 1 + Math.floor(i / 15) / 7,
  quality: 4, software: 'Simulation', mountpoint: 'ESSAI'
}));
const mediane = a => a.slice().sort((x, y) => x - y)[Math.floor(a.length / 2)];
const adresse = '/api/v1/';
const envoi = (r, valeur, type = 'application/json', code = 200) => {
  r.writeHead(code, { 'Content-Type': type });
  r.end(Buffer.isBuffer(valeur) ? valeur : JSON.stringify(valeur));
};
let dossier = '.';
async function jeu(fond, lent) {
  const origine = await faux.demarrer(path.resolve(dossier,'vigie'), path.resolve(dossier,'build/gen/vigie'));
  const demandes = [], erreurs = [];
  const srv = http.createServer(async (q, r) => {
    const u = q.url.split('?')[0];
    demandes.push(u);
    if (q.method !== 'GET') { erreurs.push(q.method); return envoi(r, {}, 'application/json', 405); }
    // Une ouverture à froid, sans cache ni accès au fournisseur cartographique.
    if (/^\/vigie\/(bases|accueil|rovers-carte)\.js$/.test(u) && lent) await attendre(125);
    if (u === '/geo/monde.json' && lent) await attendre(230);
    if (u === '/geo/pays/FRA.json') {
      if (lent) await attendre(55);
      return envoi(r, fs.readFileSync(statique('geo', 'pays', 'FRA.json')));
    }
    if (u === adresse + 'fond-carte/settings') return envoi(r, {enabled: fond});
    if (u === adresse + 'demo/settings') return envoi(r, {active: false});
    if (u === adresse + 'bases-compact') return envoi(r, {grand: false, total: origine.bases.length});
    if (u === adresse + 'rovers/browse') {
      if (lent) await attendre(90);
      return envoi(r, {grand: false});
    }
    if (u === adresse + 'rovers') {
      if (lent) await attendre(80);
      return envoi(r, simu);
    }
    if (u === adresse + 'rovers/map') return envoi(r, {features: []});
    if (u === adresse + 'rovers/motion') return envoi(r, {enabled: false, rovers: []});
    if (u === adresse + 'overview' && fond) await attendre(380);
    if (/^\/vendor\/maplibre\/maplibre-gl(-worker)?\.(mjs|css)$/.test(u)) {
      return envoi(r, fs.readFileSync(statique('vendor', 'maplibre', path.basename(u))),u.endsWith('.mjs')?'text/javascript':'text/css');
    }
    if (u.startsWith('/carte-fond/styles/')) {
      await attendre(155);
      return envoi(r, {
        version: 8, sources: { essai: { type:'vector', url:'/carte-fond/metadata' } },
        layers: [
          {id:'fond',type:'background',paint:{'background-color':u.endsWith('/dark')?'#122233':'#ccddee'}},
          {id:'traits',type:'line',source:'essai','source-layer':'essai'}
        ]
      });
    }
    if (u === '/carte-fond/metadata') {
      await attendre(100);
      return envoi(r, { minzoom:0, maxzoom:1, tiles:['/carte-fond/tuile/{z}/{x}/{y}'] });
    }
    // Tuile MVT minimale, sans objet géographique. Les marqueurs proviennent des données du faux hub.
    if (u.startsWith('/carte-fond/tuile/')) return envoi(r, Buffer.from('1a0c0a0565737361692880207802','hex'), 'application/x-protobuf');
    http.get(origine.url + q.url, x=>{ r.writeHead(x.statusCode,x.headers); x.pipe(r); })
      .on('error',e=>{ erreurs.push(e.message); r.destroy(); });
  });
  await new Promise(f=>srv.listen(0,'127.0.0.1', f));
  const url = 'http://127.0.0.1:' + srv.address().port;
  return {url,demandes,erreurs,fermer:async()=>{srv.closeAllConnections();await new Promise(f=>srv.close(f)); await origine.fermer();}};
}
async function mesurer(browser, nom, fond, largeur, lent, theme="light") {
  const jeuLocal=await jeu(fond,lent), {url,demandes,erreurs}=jeuLocal;
  const ctx=await browser.newContext({locale:'fr-FR',viewport:{width:largeur,height:900},serviceWorkers:'block'});
  try {
    const p=await ctx.newPage();
    p.on('request',req=>{ if(/^https?:/.test(req.url()) && new URL(req.url()).origin!==url) erreurs.push('origine extérieure'); });
    p.on('pageerror',err=>erreurs.push(err.message));
    p.on('console',m=>{ if(m.type()==='error' && !m.text().includes('404')) erreurs.push(m.text().slice(0,200)); });
    await p.routeWebSocket('**/*',()=>{});
    await p.addInitScript(([flag,palette])=>{
      localStorage.setItem('rtkc.theme',palette);
      const sel='[data-lang]:not([hidden]) main svg[data-geo], [data-lang]:not([hidden]) main svg[data-zoom^="accueil"]';
      let debut=false;
      window.temps={};
      const obs=new MutationObserver(()=>{
        const svg=document.querySelector(sel);
        if (!svg || !svg.getBoundingClientRect().width) return;
        if(!temps.svg) temps.svg=performance.now();
        if(!flag && location.pathname.endsWith('/bases.html') && !svg.querySelector('path[stroke-opacity=".38"]')) return;
        const div=document.querySelector('[data-fond-pret]');
        if(debut || (flag && !div)) return;
        debut=true;
        const map=div && div.vigieCarte;
        requestAnimationFrame(async()=>{
          await document.fonts.ready;
          if(map && !map.loaded()) await new Promise(f=>map.once('idle',f));
          requestAnimationFrame(()=>requestAnimationFrame(()=>{
            temps.fin=performance.now(); obs.disconnect();
          }));
        });
      });
      obs.observe(document,{subtree:true,childList:true,attributes:true});
    },[fond,theme]);
    await p.goto(url+'/vigie/'+nom+'.html');
    try {
      await p.waitForFunction(()=>window.temps.fin, null, {timeout:8000});
    } catch(e) {
      console.log(nom, demandes, erreurs, await p.evaluate(()=>[window.temps,document.body.innerText.slice(0,350),!!document.querySelector('[data-fond-reel]')]));
      throw e;
    }
    const mesure=await p.evaluate(()=>{
      const svg=document.querySelector('[data-lang]:not([hidden]) main svg[data-geo], [data-lang]:not([hidden]) main svg[data-zoom^="accueil"]');
      const entrees=performance.getEntriesByType('resource').filter(x=>x.name.startsWith(location.origin));
      const lire=n=>entrees.find(x=>x.name.endsWith(n))||{};
      return {...temps,geo:lire('/geo/monde.json').startTime,js:lire(location.pathname.split('/').pop().replace('.html','.js')).responseEnd,
        rep:svg.querySelectorAll('circle,use,g[role=button],path').length,
        formes:svg.querySelectorAll('path[stroke-opacity=".38"]').length, cadre:svg.getAttribute('viewBox'),titre:svg.getAttribute('aria-label'),taille:svg.outerHTML.length,
        fond:!!document.querySelector('[data-fond-pret] canvas'),etat:document.body.innerText.includes('France')};
    });
    const styles=demandes.filter(x=>x.startsWith('/carte-fond/styles/')).map(x=>x.split('/').pop());
    const nb=x=>demandes.filter(y=>y===x).length;
    assert.deepEqual(erreurs,[]);
    assert.equal(nb('/geo/monde.json'),1,'monde lu une fois');
    assert(mesure.rep>0);
    if(nom==='rovers-carte') {assert(mesure.etat);assert.equal(nb('/geo/pays/FRA.json'),1);}
    if (fond) {
      assert(mesure.fond);assert(demandes.some(x=>x.startsWith('/carte-fond/tuile/')));
      if(mode==='controle') assert.deepEqual(styles,[theme === 'light' ? 'liberty' : 'dark'],'un seul style, celui du thème');
    } else assert(!demandes.some(x=>/^\/(carte-fond|vendor\/maplibre)/.test(x)));
    if(mode==='controle' && lent && !fond) assert(mesure.geo < mesure.js,'lecture du fond pendant les scripts');
    return {...mesure,styles,nb:demandes.length};
  }finally{await ctx.close();await jeuLocal.fermer();}
}
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CSP_CHROME,args:['--enable-unsafe-swiftshader','--use-angle=swiftshader']});
  try {
    const cas=[['rovers-carte',false,390,true],['bases',false,1440,true],['accueil',false,1440,true],['bases',true,1440,false]];
    if(mode==='controle') cas.push(['bases',true,1440,false,'dark']);
    if(mode==='alternance') {
      const base = path.resolve('../../..');
      const contextes = [['rovers-carte',false,390,false],['bases',false,1440,false],['accueil',false,1440,false],...cas];
      for(const args of contextes){
        const resultats = {avant:[],apres:[]};
        for(let i=0;i<6;i++) for(const version of (i%2===0 ? ['avant','apres'] : ['apres','avant'])){
          dossier=path.join(base,version,'c/rtkc-hub');
          const val=await mesurer(browser,...args);
          resultats[version].push(val);
        }
        // Les contours et les repères doivent rester identiques même si leur dessin commence plus tôt.
        const binome = {};
        for(const [v,vals] of Object.entries(resultats)){
          const t=vals.map(x=>Math.round(x.fin)).sort((a,b)=>a-b);
          binome[v]={t,mediane:(t[2]+t[3])/2,req:vals[0].nb,styles:vals[0].styles};
          for(const x of vals) for(const k of ['rep','formes','cadre','titre','taille']) {
            assert.equal(x[k],resultats.avant[0][k],k+' '+args);
          }
        }
        console.log(JSON.stringify({args,...binome}));
      }
      return;
    }
    if(mode==='mesure') cas.push(['rovers-carte',false,390,false],['bases',false,1440,false],['accueil',false,1440,false]);
    for(const args of cas) {
      const r=[];
      for(let i=0;i<tours;i++) r.push(await mesurer(browser,...args));
      const med=k=>Math.round(mediane(r.map(x=>x[k])));
      console.log(JSON.stringify({cas:args,ms:med('fin'),svg:med('svg'),geo:med('geo'),js:med('js'),tours:r.map(x=>Math.round(x.fin)),rep:r[0].rep,formes:r[0].formes,taille:r[0].taille,styles:r[0].styles,requetes:r[0].nb,cadre:r[0].cadre,titre:r[0].titre}));
    }
  }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
