// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const verifier = require('./vigie-vues.cjs');
const assert = require('node:assert/strict');
verifier('3-serveur','serveur.html',['normal','probleme','modele','controle','neuf','grand','ancien','incomplet','vide','sans-agent','lecture','demande','mise-a-jour','inconnu','illisible','partition','pare-feu','provisoire','conserve','externe','perime'],(api,etat)=>{
  api['/api/v1/me'].role=etat==='lecture'?'viewer':'admin';
  const instant=Date.parse('2026-12-23T10:30:00Z');
  const date = s=>new Date(instant-1000*s).toISOString();
  const probleme = etat==='controle';
  const containers = ['caster','db','backoffice','vbsd','ginan','futur'].map((service,i)=>({
    service,state:i===3||i===4?'exited':'running',health:probleme&&i===0||i===2&&['controle','incomplet'].includes(etat)?'unhealthy':'healthy',
    image:'image-'+service,cpu_pct:3*i,mem_bytes:8000000*(i+1),restarts:0,started_at:date(300)}));
  if (etat==='inconnu') containers.push(null, {service:'incertain'}, {service:'nom invalide',state:'exited'});
  const last = {at:date(etat==='ancien'?8280:12),cpu_pct:probleme?70:17,mem_used_pct:probleme?92:58,
    disk_used_pct:probleme?90:etat==='incomplet'?null:21,temp_c:probleme?80:47,
    data:{clock:{synchronized:true},containers,uptime_s:5000}};
  const inventory = {cpus:4,hostname:'Relais Bocage',model:'Serveur démo',mem_total_bytes:4000000000};
  if (etat!=='incomplet') inventory.backup = etat==='neuf'?null:{configured:true,ok:true,offsite_at_utc:date(60*3600)};
  api['/api/v1/host']={last:etat==='vide'?null:last,state:{inventory},stale:etat==='ancien',agent_configured:true,
    suggestions:probleme?[{level:'warn',title:'Conseil inédit',detail:'Une précision',code:'autre'}]:[]};
  // Tâches de fond du hub (surveillance, alertes) : absentes de la réponse si ce hub ne les lance pas.
  if(!['modele','vide'].includes(etat)) api['/api/v1/host'].background_tasks=probleme?
    {ok:false,last_sign_at:date(240),stops:3}:etat==='neuf'?{ok:true,last_sign_at:null,stops:0}:{ok:true,last_sign_at:date(4),stops:0};
  if(etat==='sans-agent')Object.assign(api['/api/v1/host'],{agent_configured:false,last:null});
  if(etat==='inconnu') {
    delete inventory.hostname;
    last.data.clock={reason:'adjtimex_denied',esterror_ms:7};
    last.data.ifaces=[{name:'tunnel',state:'unknown'}];
  }
  if (['demande','mise-a-jour'].includes(etat)) Object.assign(api['/api/v1/host'].state,{
    request:'hub-update',requested_at:date(30),request_sent_at:etat==='mise-a-jour'?date(10):null});
  if (probleme) {
    api['/api/v1/host'].suggestions.push(
      {code:'stockage_smart',level:'warn',title:'SMART',detail:'disque-test'},
      {code:'stockage_place',level:'warn',title:'Emplacement',detail:'support-test'},
      {code:'stockage_smart',level:'info',title:'SMART inconnu',detail:'support-absent'});
    last.data.disks=[{total_bytes:1000,free_bytes:100}];
    last.data.storage={disks:['a','b'].map((device,i)=>({device,volumes:[{total_bytes:1000+i}]}))};
    for (const device of ['a','b']) api['/api/v1/host'].suggestions.push({
      code:'stockage_plein',level:'warn',title:'Disque',detail:device+' : 90 %'});
  }
  api['/api/v1/vbs']={enabled:false};
  api['/api/v1/ssr']={config:{ginan_enabled:false}};
  api['/api/v1/host/redundancy']={state:'unconfigured'};
  api['/api/v1/host/history']={bucket_s:240,points:Array.from({length:etat==='neuf'?8:360},(_,i)=>({
    at:date((359-i)*240),cpu_pct:i%31===0?null:i%40,mem_used_pct:50+i%10,temp_c:47,disk_used_pct:21}))};
  api['/api/v1/overview']={sessions_open:etat==='grand'?{source:2000,client:10000}:null};
  if (['normal','probleme','grand','neuf','ancien','mise-a-jour','illisible','partition',
       'pare-feu','provisoire','conserve','externe','perime'].includes(etat)) {
    const grand=etat==='grand', neuf=etat==='neuf', panne=etat==='probleme';
    if (!neuf) api['/api/v1/host'].state.last_action={
      action:'prune',ok:true,finished_at:date(9*86400),output:'Total reclaimed space: 3.1GB'
    };
    const [cpu_pct,mem_used_pct,disk_used_pct,temp_c,swap_used_pct,load_1]=
      grand?[38,46,57,null,1,6.1]:neuf?[7,21,9,44,0,0.4]:panne?[31,58,91,61,4,1.5]:[23,41,34,52,2,0.9];
    Object.assign(last,{cpu_pct,mem_used_pct,disk_used_pct,temp_c,swap_used_pct,load_1});
    Object.assign(inventory,{hostname:grand?'hub-principal':'hub-bocage',model:grand?'x86_64':'Raspberry Pi 5 Model B Rev 1.0',
      os:'Debian GNU/Linux 13 (trixie)',mem_total_bytes:grand?64e9:8.32e9,cpus:grand?16:4,hub_version:'1.0.0'});
    // Étiquette installée : une candidate de cette version, celle d'une autre version, ou aucune. La même
    // candidate, relevée il y a deux heures, ou par une machine qui ne donne plus de nouvelles.
    api['/api/v1/host'].state.updates={hub_releases:{tried_at:date(etat==='partition'?7200:300),
      installed_tag:{normal:'v1.0.0-rc.1',partition:'v1.0.0-rc.1',ancien:'v1.0.0-rc.1',grand:'v1.0.1-rc.1'}[etat]||null}};
    const services=[
      ['caster',grand?12.4:neuf?0.3:2.1,96],['backoffice',grand?6.2:1.4,148],['db',grand?9.8:3.2,690],
      ['qc',grand?5.1:neuf?0.1:4.6,122],['ppp',neuf?0:5.2,210],['ssr',0.4,44],
      ['transform',0.2,26],['backup',0,9],['host',0.6,11]
    ];
    if(!neuf)services.push(['vbsd',grand?4.4:3.1,grand?4340:310]);
    if(grand)services.push(['ginan',21,9200],['ginan-mongo',1.1,1400],['frontal',0.9,38]);
    last.data.uptime_s=neuf?1500:(grand?131:47)*86400;
    last.data.containers=services.map(([service,cpu_pct,mo])=>{
      const arret=panne&&service==='vbsd';
      return {service,name:'hub-'+service+'-1',state:arret?'exited':'running',health:arret||panne&&service==='backup'?'unhealthy':'healthy',
        cpu_pct,mem_bytes:mo*1e6,restarts:arret?5:0,started_at:date(last.data.uptime_s)};
    });
    last.data.disks=[{total_bytes:grand?960e9:251e9,free_bytes:(grand?960e9:251e9)*(100-disk_used_pct)/100}];
    // Service dont l'état n'est pas lu, tout le reste bon ; petite partition pleine du disque du hub.
    if(etat==='illisible') delete last.data.containers.find(c=>c.service==='qc').state;
    if(etat==='partition') {
      last.data.storage={disks:[{device:'nvme0n1',volumes:[{total_bytes:251e9},{total_bytes:5e8}]}]};
      api['/api/v1/host'].suggestions=[{code:'stockage_plein',level:'warn',title:'Disque presque plein',detail:'nvme0n1 : 92.0 %'}];
    }
    api['/api/v1/vbs']={enabled:!neuf};
    api['/api/v1/ssr']={config:{ginan_enabled:grand}};
    api['/api/v1/overview']={bases:{active:grand?2431:neuf?0:42},sessions_open:{source:grand?2419:neuf?0:41,client:grand?2474:neuf?0:118}};
  }
  const etats={'pare-feu':'absent',provisoire:'temporary',conserve:'enabled',externe:'unmanaged',perime:'enabled'};
  if(etats[etat]) api['/api/v1/host'].state.updates={at:date(etat==='perime'?7200:40),firewall:etats[etat]};
  return {instant,preparer:async main=>{
    if(etat==='probleme') {
      const disque=main.locator('[data-m="disk"]');
      if(await disque.getAttribute('aria-expanded')!=='true') await disque.click();
      await main.locator('[data-m="disk"][aria-expanded="true"]').waitFor();
    }
  }};
},async ({main,etat,lg,appels,bloc,page,api,photo})=>{
  if(etat==='normal'||etat==='grand') {
    const nom=etat==='normal'?'hub-bocage · Raspberry Pi 5 Model B Rev 1.0':'hub-principal · x86_64';
    assert((await main.locator('details:has(.fic) summary').innerText()).includes(nom));
    if(etat==='normal')assert.match(await main.innerText(),/va bien|is fine/);
  }
  if(['normal','grand','neuf','partition','ancien'].includes(etat)) {
    // La fiche de la machine dit la version candidate installée ; sinon, le numéro du programme.
    const fiche=main.locator('details:has(.fic)');
    await fiche.locator('summary').click();
    assert.match(await fiche.locator('.fic').innerText(),etat==='normal'?/version 1\.0\.0-rc\.1(?!\d)/:/version 1\.0\.0(?![-.\d])/);
    await fiche.locator('summary').click();
  }
  const texte=await main.innerText();
  const attentes={'pare-feu':/non chargé|not loaded/,provisoire:/à confirmer|awaiting confirmation/,
    conserve:/chargé et confirmé|loaded and confirmed/,externe:/hors du hub|not managed by the hub/,perime:/inconnu|unknown/};
  if(attentes[etat]) {
    const ligne=main.locator('.aut > div').filter({hasText:/Pare-feu|Firewall/});
    assert.match(await ligne.innerText(),attentes[etat]);
    assert.doesNotMatch(texte,/^\s*\.(?:\s|$)/m,'point isolé après une commande');
    if(etat==='pare-feu')assert.match(texte,/sudo rtkc-pare-feu appliquer/);
    if(etat==='provisoire')assert.match(texte,/sudo rtkc-pare-feu confirmer/);
    if(etat==='externe'||etat==='perime')assert.doesNotMatch(texte,/sudo rtkc-pare-feu/);
  }
  if(etat==='normal'||etat==='grand') {
    const grand=etat==='grand';
    const commande=grand?main.locator('#entretien .ent button').nth(1):main.locator('[data-sortie]');
    await commande.click();
    const boite=page.locator('.dlg[role=dialog]:visible');
    await boite.waitFor();
    if(grand) {
      assert.match(await boite.innerText(),/Redémarrer la machine|Restart the machine/);
      assert.match((await boite.innerText()).replace(/[^0-9]/g,''),/24192474/);
      assert.match(await boite.locator('button:focus').innerText(),/Annuler|Cancel/);
    } else {
      assert.equal(await boite.locator('pre').innerText(),'Total reclaimed space: 3.1GB');
    }
    await photo(grand?'-confirmation':'-compte-rendu');
    await boite.getByRole('button',{name:grand?/Annuler|Cancel/:/Fermer|Close/}).click();
    await boite.waitFor({state:'hidden'});
  }
  if (etat==='modele' || etat==='lecture') {
    const ordre=await bloc.locator('a[href="casters-publics.html"]').first().evaluate(a=>
      a.nextElementSibling && a.nextElementSibling.getAttribute('href'));
    assert.equal(ordre,'pages-publiques.html');
    await bloc.locator('.fonctions:visible').first().click();
    const index=page.locator('dialog.index-fonctions[open]');
    await index.waitFor();
    assert.deepEqual(await index.locator('a[href="serveur.html#nettoyer"],a[href="serveur.html#redemarrer"]').allTextContents(),
      etat==='lecture'?[]:lg==='fr'?['Nettoyer','Redémarrer']:['Clean up','Restart']);
    assert.equal(await main.locator('#nettoyer,#redemarrer').count(),etat==='lecture'?0:2);
    const groupe=index.locator('section:has(a[href="serveur.html"])');
    assert.deepEqual(await groupe.locator('a[href="secours.html#bascule"],a[href="secours.html#fenetres"]').allTextContents(),
      lg==='fr'?['Contrôle de bascule','Fenêtres de maintenance']:['Failover checks','Maintenance windows']);
    await page.keyboard.press('Escape');
    await index.waitFor({state:'hidden'});
  }
  if (etat==='modele') {
    const fiche=main.locator('details:has(.fic)');
    assert.equal(await main.locator('.svs li.v-futur.ok').count(),1);
    // Les services éteints viennent après ceux qui tournent, même inconnus du catalogue.
    assert.deepEqual(await main.locator('.svs li').evaluateAll(l=>l.map(el=>el.classList[1]).slice(-3)),
      ['v-futur','v-vbsd','v-ginan']);
    const jauge=await main.locator('.v-futur .jau i').evaluate(e=>({
      teinte:getComputedStyle(e).backgroundColor,largeur:e.getBoundingClientRect().width
    }));
    assert.ok(jauge.largeur>0 && jauge.teinte!=='rgba(0, 0, 0, 0)');
    assert.match(await fiche.locator('summary').innerText(),/Relais Bocage · Serveur démo/);
    await fiche.locator('summary').click();
    assert.match(await fiche.locator('.fic').innerText(),/Relais Bocage/);
    assert.match(await fiche.locator('.fic').innerText(),/Serveur démo/);
    await fiche.locator('summary').click();
  }
  if (etat==='inconnu') {
    const motif=lg==='fr'?'lecture de l’état de l’horloge refusée':'reading the clock state refused';
    assert.ok((await main.locator('.aut [title]').getAttribute('title')).includes(motif));
    const fiche=main.locator('details:has(.fic)');
    assert.doesNotMatch(await fiche.locator('summary').innerText(),/·/);
    await fiche.locator('summary').click();
    assert.ok((await fiche.innerText()).includes(motif));
    assert.match(await fiche.innerText(),/7 ms/);
    assert.doesNotMatch(await fiche.innerText(),/—\/s/);
    assert.match(await fiche.locator('tbody td:nth-child(2)').innerText(),/inconnu|unknown/);
    assert.match(await main.locator('.v-incertain').innerText(),/inconnu|unknown/);
    // textContent : la marche à suivre est dans un volet fermé, que innerText ne lit pas.
    const commandes=await main.locator('code.cmd').allTextContents();
    assert.ok(!commandes.some(c=>c.includes('nom invalide')),commandes.join(' | '));
    assert.match(await main.locator('.cst').textContent(),/nom invalide/);
  }
  if (etat==='illisible') {
    assert.match(texte,/Rien d’anormal dans ce qui est mesuré\.|Nothing wrong in what is measured\./);
    assert.match(texte,/Non mesuré : Contrôle qualité\.|Not measured: Quality control\./);
    assert.doesNotMatch(texte,/La machine va bien|The machine is fine/);
  }
  if (etat==='partition') {
    assert.match(texte,/Une partition du disque nvme0n1 est presque pleine|A partition of disk nvme0n1 is nearly full/);
    assert.doesNotMatch(texte,/autre disque|Another disk/);
  }
  const fond=main.locator('.aut a').filter({hasText:/Tâches de fond|Background tasks/});
  if (['normal','neuf','controle','modele'].includes(etat)) assert.equal(await fond.count(),etat==='modele'?0:1);
  if (etat==='normal') {
    assert.match(await fond.innerText(),/en marche, dernier signe de vie|running, last sign of life/);
    assert.doesNotMatch(texte,/tâches de fond du hub sont arrêtées|background tasks are stopped/);
  }
  if (etat==='controle') {
    assert.match(await fond.innerText(),lg==='fr'?/arrêtées, dernier signe de vie .*4 min.*: 3/s:/stopped, last sign of life .*4 min.*: 3/s);
    const arret=main.locator('.cst li').filter({hasText:/Les tâches de fond du hub sont arrêtées|The hub’s background tasks are stopped/});
    assert.equal(await arret.count(),1);
    assert.equal(await arret.locator('a[href="alertes.html"]').count(),1);
  }
  // Sonde du back-office en défaut : une carte, sauf si « tâches de fond arrêtées » le dit déjà.
  if (['controle','incomplet'].includes(etat)) {
    const commandes=await main.locator('.cst code.cmd').allTextContents();
    assert.deepEqual(commandes.filter(c=>/ (caster|backoffice)$/.test(c)),etat==='controle'?
      ['docker compose logs --tail 50 caster','docker compose restart caster','docker compose logs --tail 50 backoffice']:
      ['docker compose logs --tail 50 backoffice','docker compose restart backoffice']);
  }
  if (etat==='probleme') {
    assert.match(texte,/La copie de nuit a échoué, ou manque depuis plus de 26 heures|The night copy failed, or has been missing for more than 26 hours/);
    const copie=main.locator('.cst li').filter({hasText:/La copie de nuit a échoué|The night copy failed/});
    const commandes=await copie.locator('code.cmd').allTextContents();
    assert.deepEqual(commandes,['docker compose logs --tail 50 backup','docker compose exec backup sh /usr/local/bin/hub-backup maintenant']);
    // Service arrêté : « up -d » ; en marche mais en défaut : « restart » (« controle »).
    assert.ok((await main.locator('.cst code.cmd').allTextContents()).includes('docker compose up -d vbsd'));
    const constat=main.locator('.cst li').filter({hasText:/Le disque est rempli|The disk is/});
    assert.equal(await constat.getByRole('button',{name:/Nettoyer…|Clean up…/}).count(),1);
  }
  if (etat==='controle') {
    assert.match(texte,/b ?: 90 %/);
    assert.match(texte,/Un autre disque est presque plein|Another disk is nearly full/);
    assert.match(texte,/Faire une copie, puis prévoir son remplacement|Make a copy, then plan its replacement/);
    assert.match(texte,/Important data is on the SD card|Des données importantes sont sur la carte SD/);
    assert.ok(texte.includes('(disque-test)') && texte.includes('(support-test)'));
    assert.match(texte,/Une précision/);
    assert.doesNotMatch(texte,/a ?: 90 %/);
  }
  if (['ancien','demande','mise-a-jour'].includes(etat)) {
    const d=main.locator('#entretien button:disabled');
    assert.equal(await d.count(),etat==='mise-a-jour'?3:2);
    for(const b of await d.all()) assert.equal(await b.evaluate(el=>getComputedStyle(el).cursor),'not-allowed');
  }
  if(etat==='sans-agent') {
    const couleur=await main.locator('.srv .msg').first().evaluate(e=>{
      const essai=document.createElement('span');
      e.append(essai);
      essai.style.color='var(--ok)';
      const vert=getComputedStyle(essai).color;
      essai.style.backgroundColor='var(--p2)';
      const neutre=getComputedStyle(essai).backgroundColor;
      essai.remove();
      return {vert,texte:getComputedStyle(e).color,neutre,fond:getComputedStyle(e).backgroundColor};
    });
    assert.notEqual(couleur.texte,couleur.vert);
    assert.equal(couleur.fond,couleur.neutre,'le fond du message doit être neutre');
  }
  assert.equal(await main.locator('button[data-m]').count(),['vide','sans-agent'].includes(etat)?0:4);
  if (etat==='modele') assert.match(texte,/va bien|is fine/);
  if (etat==='controle') assert.match(texte,/Conseil inédit/);
  if (etat==='lecture') assert.doesNotMatch(texte,/Redémarrer…|Restart…/);
  const arretsSimules=['modele','controle','incomplet','lecture','demande','inconnu'].includes(etat);
  assert.equal(appels.filter(x=>x==='/api/v1/vbs').length,Number(arretsSimules||etat==='probleme'));
  assert.equal(appels.filter(x=>x==='/api/v1/ssr').length,Number(arretsSimules));
  if (etat==='controle') {
    await main.locator('[data-m="disk"]').click();
    await main.locator('[data-m="disk"][aria-expanded="true"]').waitFor();
    assert.match(await main.innerText(),lg==='fr'?/SMART inconnu : support-absent/:/SMART unknown : support-absent/);
  }
  assert.doesNotMatch(await main.innerText(),/NaN|undefined/);
  if(etat==='demande'){
    const etape='/api/v1/host/update-progress';
    const avant=api[etape];
    try{
      assert.equal(await main.locator('#entretien .att button:enabled').count(),1);
      api[etape]={etat:'sans_nouvelles',etape:'verification',silence_s:100};
      await page.reload();
      await main.locator('#entretien .att button:disabled').waitFor();
      assert.equal(await main.locator('#entretien .att button:enabled').count(),0);
    } finally { api[etape]=avant; }
  }
});
