// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const faux = require('./vigie-bases-faux-hub.cjs');
let chromium;
try { ({chromium}=require('playwright')); } catch { ({chromium}=require('playwright-core')); }
const texte = "RAPPORT TECHNIQUE RTKC\nformat : 1\nproduit : hub\nversion : 1.0.0-rc.2\n"+
  "établi le : 2026-12-26 04:32 UTC\npériode lue : inconnu\n\n== Signes ==\n[GRAVE] mémoire\n[RIEN VU] files\n"+
  "[GRAVE] ZYXWV\n\n== Machine ==\nmodèle : Raspberry Pi 5 / architecture : aarch64\n<em>ZYXWV</em>\nFIN DU RAPPORT\n";
let n=0;
function egal(a,b) { assert.deepEqual(a,b); n++; }
(async()=>{
  const yaml=fs.readFileSync(path.join(__dirname,'../.github/ISSUE_TEMPLATE/probleme.yml'),'utf8');
  egal([...yaml.matchAll(/^\s+id: (\w+)$/gm)].map(x=>x[1]),['version','machine','etapes','observe','attendu','journal']);
  const srv=await faux.demarrer(path.resolve(process.argv[2]),path.resolve(process.argv[3]));
  const nav=await chromium.launch(process.env.CSP_CHROME ? {executablePath:process.env.CSP_CHROME,args:['--no-sandbox']}:{});
  const erreurs=[], sorties=[];
  try {
    for(const langue of ['fr','en']) for(const etat of ['vide','muet','maj','lecteur']) {
      const largeur=langue==='fr'?390:1440;
      const ctx=await nav.newContext({viewport:{width:largeur,height:880},serviceWorkers:'block'});
      let lectures=0, statut=200;
      await ctx.addInitScript(lg=>{ localStorage.setItem('rtkc.lang',lg);localStorage.setItem('rtkc.animations','off'); },langue);
      await ctx.route('**/*',r=>{
        const url=new URL(r.request().url()), p=url.pathname;
        if(url.origin!==srv.url){sorties.push(url.origin);return r.abort();}
        if(p.startsWith('/vigie/')||p==='/geo/monde.json') return r.continue();
        if(p==='/api/v1/host/technical-report'){
          lectures++;
          egal(r.request().method(),'GET');
          return r.fulfill({status:statut,contentType:'text/plain; charset=utf-8',body:statut===200?texte:'{}'});
        }
        const api={
          '/api/v1/me':{id:1,username:'ZYXWV',role:etat==='lecteur'?'viewer':'admin',auth:'session'},
          '/api/v1/branding/name':{name:'ZYXWV'},'/api/v1/demo/settings':{enabled:false,active:false},
          '/api/v1/host':{state:{inventory:{hostname:'ZYXWV'},request:etat==='maj'?'hub-update':null},
            stale:etat==='muet',last:etat==='vide'?null:{at:new Date().toISOString(),data:{containers:[]}}},
          '/api/v1/host/history':[], '/api/v1/overview':{sessions_open:{source:0,client:0}}
        };
        return r.fulfill({json:api[p]||{}});
      });
      const p=await ctx.newPage();
      p.setDefaultTimeout(5000);
      p.on('pageerror',e=>erreurs.push(e.message));
      await p.clock.install();
      await p.goto(srv.url+'/vigie/serveur.html#rapport');
      const main=p.locator('[data-lang]:not([hidden]) main');
      await main.locator('.srv').waitFor();
      const boutons=main.locator('#rapport button');
      if(etat==='lecteur'){egal(await boutons.count(),0);await ctx.close();continue;}
      egal(await boutons.count(),2);
      egal(await boutons.first().isEnabled(),true);
      egal(lectures,0);
      await boutons.first().click();
      const dlg=p.getByRole('dialog'),pre=dlg.locator('pre');
      await pre.waitFor();
      egal(await pre.textContent(),texte);
      if(process.argv[4] && etat==="vide"){
        fs.mkdirSync(process.argv[4],{recursive:true});
        await p.screenshot({path:path.join(process.argv[4],"rapport-"+langue+"-"+largeur+".png")});
      }
      egal(await pre.locator('em').count(),0);
      egal(await p.evaluate(()=>document.activeElement.textContent),langue==='fr'?'Fermer':'Close');
      await p.keyboard.press('Tab');
      egal(await p.evaluate(()=>document.activeElement.textContent),langue==='fr'?'Télécharger':'Download');
      egal(await dlg.evaluate(el=>el.getBoundingClientRect().right<=innerWidth),true);
      await p.clock.fastForward(31000);
      egal(await pre.textContent(),texte);
      const telecharge=p.waitForEvent('download');
      await dlg.locator('button').last().click();
      const fichier=await telecharge;
      egal(fichier.suggestedFilename(),'rapport-technique-hub-20261226-0432.txt');
      egal(fs.readFileSync(await fichier.path()),Buffer.from(texte,'utf8'));
      egal(lectures,1);
      await boutons.last().click();
      const lien=dlg.getByRole('link');
      await lien.waitFor();
      const url=new URL(await lien.getAttribute('href'));
      egal(url.origin+url.pathname,'https://github.com/rtk-community/rtkc-hub/issues/new');
      egal([...url.searchParams.keys()],['template','version','machine','observe']);
      egal(url.searchParams.get('observe'),'RAM = GRAVE');
      egal(url.searchParams.get('version'),'1.0.0-rc.2');
      egal(url.searchParams.get('machine'),'Raspberry Pi (64 bits / 64-bit)');
      egal(url.searchParams.get('template'),'probleme.yml');
      egal(url.href.includes('ZYXWV')||url.href.length>=2000,false);
      egal(await lien.getAttribute('rel'),'noopener noreferrer');
      egal(await lien.getAttribute('target'),'_blank');
      egal(ctx.pages().length,1);
      await p.keyboard.press('Escape');
      await dlg.waitFor({state:'detached'});
      for(statut of [409,500]) {
        await boutons.first().click();
        await dlg.locator('[role=alert]').waitFor();
        egal(await dlg.locator('button').count(),1);
        await p.keyboard.press('Escape');
      }
      await ctx.close();
    }
    egal(erreurs,[]);egal(sorties,[]);
    console.log(n+' contrôles du rapport dans Chromium, 0 écart');
  } finally {await nav.close();await srv.fermer();}
})().catch(e=>{console.error(e);process.exitCode=1;});
