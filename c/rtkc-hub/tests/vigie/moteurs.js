// SPDX-License-Identifier: AGPL-3.0-or-later
// node tests/vigie/moteurs.js — contrats et contrôles sans réseau ni dépendance npm.
"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const root = path.join(__dirname, "../../vigie");
const settings = {enabled:false, mode:"simple", radius_m:300, margin_m:300, gga_timeout_s:60, witness_hold_s:60,
  excluded_bases:[], witnesses:[], revision:0};
const schema = Object.keys(settings).filter(k => k !== "revision").map(key => ({
  key, type: key === "enabled" ? "boolean" : key === "mode" ? "enum" : Array.isArray(settings[key]) ? "identifiers" : "integer",
  default: settings[key], roles:["operator","admin"], min:["radius_m","margin_m","gga_timeout_s"].includes(key)?1:0,
  max:key==="gga_timeout_s"?600:key==="witness_hold_s"?3600:Array.isArray(settings[key])?128:1000, apply:"restart",
  choices:["simple","cluster","reserve","hybrid"]
}));
const resources={memory_mib:1024,cpu_milli:1500,estimated:true};
function control(percent=50,status="ok") {
  return {allowed:status!=="refused",conflicts:[],budget:{status,overridden:false,estimated:true,
    memory_mib:1040,cpu_milli:1520,memory_limit_mib:2080,cpu_limit_milli:4000,memory_percent:percent,cpu_percent:38}};
}
const engine = {resources,preflight:control(),id:"vbs-plus", name:"VBS+", usage:"rtk_network", connected:true, enabled:false, epoch:1768870782, state:"serving",
  validation:"unvalidated", proof:"REF-TEST", mountpoints:["VBSP"], capabilities:["status","settings","map","journal","witnesses"],
  indicators:{rovers:3, correction_age_s:2.5, availability:null}, settings_schema:schema,
  status_url:"/api/v1/vbs-plus/status", settings_url:"/api/v1/vbs-plus/settings"};
const catalog = [engine,{id:"near",name:"NEAR",usage:"rtk_near",connected:true,default_enabled:true,enabled:null,recommended:true,
    validation:"base_relay",state:"unavailable",cause:"near_no_base",mountpoints:["NEAR"]},
  {id:"mrtklib",name:"MRTKLIB",usage:"ppp_ssr",connected:false,validation:"unvalidated",planned_version:"v0.7.21",license:"BSD-2-Clause",role:"ppp_rtk",output:"corrections"},
  {id:"rtklib-ex",name:"RTKLIB-EX",usage:"base_control",connected:false,validation:"unvalidated",planned_version:"v2.5.1",license:"BSD-2-Clause",role:"position_control",output:"positions_and_checks"},
  {id:"vbs",name:"VBS",usage:"rtk_network",connected:false,role:"virtual_station",output:"corrections"},
  {id:"ppp",name:"PPP",usage:"ppp_ssr",connected:false,role:"precise_positioning",output:"corrections"},
  {id:"ssr",name:"SSR",usage:"ppp_ssr",connected:false,role:"state_space",output:"corrections"},
  {id:"incomplete",connected:true}, null];
const cell = {tile:0,lon:3,lat:45,status:"ok",reason:0,mode:5,served:4,samples:6,nearest:"NEAREST",edge_m:312};
const status = {engine, direct:{state:"ok",active:1,tiles:3,workers:3,down:1},
  workers:{state:"ok",late_epochs:7,worker_deaths:2,clock_resets:1},
  vigie:{state:"ok",service:"serving",radius_m:240,margin_m:320,cluster:true,reserve:"off",hybrid:false,
    anchors:[{tile:0,base:"ACTIVE"}],witnesses:[{id:"W1",status:"veto",tiles:[{tile:1,distance_m:16}]}],
    incidents:[{tile:0,epoch:1768870782,kind:"clock",reason:null}]},
  cells:{state:"ok",items:[cell, {...cell,tile:1,lon:3.2,status:"witness"}, {...cell,tile:2,lon:3.4,status:"missing",reason:5},
    {...cell,tile:3,lat:45.1,status:"missing",reason:1}]},
  witness:{state:"ok",allowed:[0],quarantined:[1]},
  events:{state:"ok",items:[{epoch:1768870779,tile:1,mode:0,status:"missing",reason:5}]}};

function testPage(file, lg, options={}) {
  let page, donnees, refresh=0, confirm=false;
  const recommendationWrites=[],prompts=[], calls=[], writes=[], visible={}, menu=file === "moteurs.html";
  // Le tableau de bord de VBS+ est gardé en réserve : ses essais le rallument, comme VBS_PLUS dans menus-ajoutes.js.
  // La version livrée, VBS+ retiré, est essayée par retrait().
  const run = vm.createContext({
    VIGIE_GABARITS:{fr:{sous:{"caster.html":{}}},en:{sous:{"caster.html":{}}}},
    location:{search:options.search || "",hash:menu && !options.search ? "#conseil" : ""}, URLSearchParams,
    document:{addEventListener() {}}, window:{addEventListener() {},confirm(message) {prompts.push(message); return options.answers ? options.answers.shift() : confirm;}},
    fetch: async url => {
      assert.equal(url, "/geo/monde.json");
      return {ok:true, json:async () => ({features:[{geometry:{type:"Polygon",coordinates:[[[2,45],[3,45.1],[4,45],[2,45]]]}}]})};
    },
    Vigie:{page:def=>{page=def;}, Muet:Error, zoomBoutons:()=>"", esc:s=>String(s??"").replaceAll("&","&amp;").replaceAll("<","&lt;").replaceAll(">","&gt;").replaceAll('"',"&quot;")}
  });
  const menus=fs.readFileSync(path.join(root,"menus-ajoutes.js"),"utf8"), livre="var VBS_PLUS = false;";
  assert.equal(menus.split(livre).length,2,"livré éteint");
  vm.runInContext(options.livre ? menus : menus.replace(livre,"var VBS_PLUS = true;"),run,{filename:"menus-ajoutes.js"});
  const html = fs.readFileSync(path.join(root,file),"utf8");
  for (const [,script] of html.matchAll(/<script src="([a-z-]+\.js)"/g)) {
    if (!["affichage.js","coquille.js","gabarits.js","pages.js"].includes(script)) {
      vm.runInContext(fs.readFileSync(path.join(root,script),"utf8"),run,{filename:script});
    }
  }
  assert.equal(page.onglet, "caster.html");
  assert.equal(page.sous,options.livre && file==="vbs-plus.html" ? "vbs.html" : file);
  const api=async (url, opts={}) => {
    calls.push(url);
    if (url === "/api/v1/near") return {state:"unknown", enabled:true, editable:options.role==="admin",
      choices:{alert_km:[20,50,100],hysteresis_m:[500,1000,2000,5000]},defaults:{alert_km:50},
      hysteresis_m:500,alert_km:50,hysteresis_adjustable:true};
    if (url === "/api/v1/me") return {role:options.role||"operator"};
    if (url === "/api/v1/vbs") return {enabled:true};
    if (url === "/api/v1/engines/mountpoints") return options.mounts || {mountpoints:["NEAR"]};
    if (url === "/api/v1/engines/recommendations") {
      assert.equal(opts.methode,"PUT");
      recommendationWrites.push(opts.corps);
      return {recommendation_revision:2};
    }
    if (url === "/api/v1/engines") return {schema:"rtkc.engines/1",engines:options.catalog || catalog,
      recommendation_revision:1,recommendations:{rtk_near:"near",rtk_network:null,...options.recommendations},control:control()};
    if (url === engine.settings_url) {
      if (opts.methode==="PUT") {
        writes.push(opts.corps);
        if (options.refuse) throw Object.assign(new Error("PUT"),{statut:options.refuse,corps:options.error});
      }
      return Object.assign({},settings);
    }
    if (url.startsWith(engine.status_url)) return options.status || status;
    throw new Error("Route inattendue " + url);
  };
  return {
    calls,writes,prompts,visible,recommendationWrites, get refresh() {return refresh;}, get donnees() {return donnees;},
    enableConsent() {confirm=true;},
    async render() {
      const data=donnees=await page.charger(api);
      const html=page.contenu(lg,data);
      const ids=Array.from(html.matchAll(/ id="([a-zA-Z0-9_-]+)"/g),x=>x[1]);
      assert.equal(new Set(ids).size,ids.length);
      for (const id of ids) { visible[id]={}; }
      for (const [,anchor] of html.matchAll(/ href="#([a-zA-Z0-9_-]+)"/g)) { assert.ok(ids.includes(anchor),anchor); }
      if (page.brancher) page.brancher({ownerDocument:{getElementById:id=>visible[id]},querySelector:s=>visible[s.replace(/^#/,"")]||null,querySelectorAll:()=>[]},data,
        {langue:()=>lg,api,rendre() {},rafraichir() {refresh++;}});
      assert.doesNotMatch(html,/undefined|NaN|\[object Object\]/);
      if (!menu && data.config) {
        for (const field of schema) {
          const value=settings[field.key];
          Object.assign(visible["vbsp-"+field.key],{value:String(value),checked:value===true});
        }
      }
      return html;
    }
  };
}
// Version livrée : aucun mot sur VBS+ dans les moteurs, une phrase et le lien vers VBS à son adresse directe.
async function retrait(lg) {
  const en=lg==="en";
  for (const moteur of [engine,{...engine,enabled:true,recommended:true}]) {
    const p=testPage("moteurs.html",lg,{livre:true,catalog:[moteur,...catalog.slice(1)],recommendations:{rtk_network:"vbs-plus"}});
    const html=await p.render();
    assert.doesNotMatch(html,/VBS\+|VBSP|vbs-plus|vbsp-toggle/);
    for (const id of ["near","vbs","ppp","ssr"]) assert.ok(html.includes('data-engine="'+id+'"'),id);
  }
  const directe=testPage("vbs-plus.html",lg,{livre:true}), page=await directe.render();
  assert.ok(page.includes(en?"VBS+ is under study. It is off and not available.":"VBS+ est à l’étude. Il est éteint et non disponible."));
  assert.match(page,/<a class="mot-lien" href="vbs\.html">/);
  assert.doesNotMatch(page,/vbsp-|role="switch"|<input|<button/);
  assert.deepEqual(directe.calls,["/api/v1/me"]);
  // La coquille n'écrit la page que si « charger » rend des données : c'est vérifié pour chaque compte.
  for (const role of ["admin","operator","viewer","owner"]) {
    const compte=testPage("vbs-plus.html",lg,{livre:true,role}), html=await compte.render();
    assert.ok(compte.donnees && typeof compte.donnees==="object",role+" : données de la page");
    assert.ok(html.includes(en?"VBS+ is under study.":"VBS+ est à l’étude."),role);
    assert.equal(html.includes('href="vbs.html"'),role!=="owner",role+" : lien VBS");
  }
}
// Les liens sont obtenus avec le gabarit et la coquille réels, sans réécriture.
async function navigation(lg, role, file="caster.html") {
  const reseau=!["rovers.html","bases.html"].includes(file);
  const chargeCompte=file==="moteurs.html" || file==="vbs-plus.html";
  const block={hidden:false,querySelectorAll:()=>[],querySelector:()=>null};
  const app={parentNode:block,innerHTML:"",querySelectorAll:()=>[]};
  const handlers=[],ajouts=[];
  let comptes=0;
  const doc={documentElement:{lang:lg},
    addEventListener(type,fn,opts) { if (type==="vigie:rendu" && opts && opts.once) handlers.push(fn); },
    dispatchEvent(evt) { if (evt.type==="vigie:rendu") handlers.splice(0).forEach(fn=>fn()); },
    createElement:tag=>({tag}),
    querySelector(sel) {
      if (sel==='.tabs a[href="caster.html"][aria-current="page"]') return app.innerHTML.includes('href="caster.html" class="on" aria-current="page"');
      if (sel==='.subs a[href="vbs.html"]' && app.innerHTML.includes('href="vbs.html"')) return {after:lien=>ajouts.push(lien)};
      if (sel==='.subs a[href="vbs-plus.html"]') return app.innerHTML.includes('href="vbs-plus.html"') || ajouts.length>0;
      return null;
    },
    querySelectorAll:query=>query==="[data-lang]"?[block]:query==="[data-lang] > .app"?[app]:[]};
  const run=vm.createContext({
    VIGIE_PAGES:fs.readdirSync(root).filter(f=>f.endsWith(".html")),
    document:doc,window:{addEventListener() {}},location:{hash:""},clearTimeout,setTimeout:()=>0,setInterval:()=>0,
    MutationObserver:class {observe() {}}, CustomEvent:class {constructor(type) {this.type=type;}},
    fetch:async url=>{
      if (url==="/api/v1/me") comptes++;
      return {ok:true,status:200,text:async()=>JSON.stringify(url==="/api/v1/me"?{role,username:"test"}:{})};
    }
  });
  const page=fs.readFileSync(path.join(root,file),"utf8");
  assert.match(page,/src="gabarits\.js"[^]*src="pages\.js"[^]*src="coquille\.js"/);
  const mk=fs.readFileSync(path.join(root,"../vigie.mk"),"utf8");
  assert.match(mk,/gen\/vigie\/pages\.js:.*vigie\/menus-ajoutes\.js[^]*cat vigie\/menus-ajoutes\.js >> \$@\.tmp/);
  // Suivre l'ordre des balises, y compris les pages qui chargent encore le script en double.
  for (const [,src] of page.matchAll(/<script src="(gabarits|pages|menus-ajoutes|coquille)\.js"/g)) {
    const script=(src==="pages"?"menus-ajoutes":src)+".js";
    vm.runInContext(fs.readFileSync(path.join(root,script),"utf8"),run,{filename:script});
  }
  run.Vigie.page({onglet:reseau?"caster.html":file,sous:file,titre:{fr:"Test",en:"Test"},charger:async api=>{
    if (chargeCompte) run.VigieMenus.reseau(await api("/api/v1/me"));
    return {};
  },contenu:()=>""});
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal(run.Vigie.rendus.faits,1);
  assert.equal(comptes,1);
  // Le menu est juste dès le premier rendu, selon le rôle, sans lien ajouté après coup.
  assert.equal(/href="vbs-plus\.html"/.test(app.innerHTML),false);
  assert.deepEqual(ajouts,[]);
  run.Vigie.rendre();
  assert.equal(comptes,1);
  if (!reseau) {
    assert.doesNotMatch(app.innerHTML,/href="(moteurs|vbs-plus)\.html"/);
    const attendu=file==="bases.html"?/href="acces-stations\.html"/g:/href="rovers-comptes\.html"/g;
    assert.equal((app.innerHTML.match(attendu)||[]).length,1);
    return;
  }
  const tabs=app.innerHTML.match(/<nav class="subs"[^>]*>(.*?)<\/nav>/s);
  assert.ok(tabs);
  assert.deepEqual([...tabs[1].matchAll(/href="([^"]+)"/g)].map(m=>m[1]),
    ["flux.html","moteurs.html","positions.html","caster.html","meteo.html"]);
  assert.ok(tabs[1].includes(lg==="en"?"NEAR and VBS":"NEAR et VBS"));
  assert.equal((tabs[1].match(/href="moteurs\.html"/g)||[]).length,1);
  vm.runInContext(fs.readFileSync(path.join(root,"reseau-commun.js"),"utf8"),run);
  const rang=run.VR.rang2(lg,"moteurs.html");
  assert.match(rang,/class="r2"/);
  // VBS+ est à l'étude, donc sorti du menu pour tous les rôles (il y était pour l'exploitation).
  assert.doesNotMatch(rang,/vbs-plus|VBS\+/);
  assert.match(rang,/href="vbs\.html"[^>]*>VBS<\/a>/);
}
async function libelles(lg) {
  const en=lg==="en";
  const reasons=en?
    ["No rejection","Missing observations","Witness veto","Invalid epoch","Anchor unavailable","Distance limit","Open triangle",
     "Insufficient satellites","Atmosphere","Recovery in progress","Code only","Not available"]:
    ["Aucun refus","Observations absentes","Veto d’un témoin","Époque invalide","Ancre indisponible","Limite de distance",
     "Triangle non fermé","Satellites insuffisants","Atmosphère","Reprise en cours","Code seul","Non disponible"];
  const modes={0:en?"No transmission":"Aucune diffusion",1:"Triangle",2:en?"Plane with kriging":"Plan avec krigeage",
    5:en?"Physical relay":"Relais physique",7:"PPP-RTK"};
  const entries=reasons.map((text,reason)=>({tile:reason,epoch:1768870800-reason,status:reason?"missing":"ok",mode:reason?0:1,reason}));
  for (const mode of [2,5,7]) entries.push({tile:13+mode,epoch:1768870700-mode,status:"ok",mode,reason:0});
  const p=testPage("vbs-plus.html",lg,{status:{engine,events:{state:"ok",items:entries}}});
  const journal=(await p.render()).split('id="vbsp-events"')[1].split("</section>")[0];
  const lines=Array.from(journal.matchAll(/<tr>(.*?)<\/tr>/g), m=>Array.from(m[1].matchAll(/<td>(.*?)<\/td>/g), cell=>cell[1])).slice(1);
  assert.equal(lines.length,entries.length);
  for (const [i,row] of lines.entries()) {
    assert.equal(row[3], reasons[entries[i].reason]);
    assert.equal(row[5], modes[entries[i].mode]);
  }
}
async function controles(lg) {
  const en=lg==="en", both=en?"Each engine keeps its own mountpoint":"Chaque moteur garde son point de montage";
  const first={...engine,enabled:true,recommended:true};
  const second={id:"another",usage:"rtk_network",enabled:true,name:"Other",mountpoints:["ALT"],connected:true,state:"recovering"};
  const m=testPage("moteurs.html",lg,{catalog:[first,second,catalog[4]],recommendations:{rtk_network:"vbs-plus"}});
  const html=await m.render();
  assert.ok(html.includes(both));
  assert.match(html,/data-engine="vbs-plus".*?data-recommended="true"/);
  assert.match(html,/<option value="vbs-plus" selected>/);
  assert.doesNotMatch(html,/<option value="vbs"/);
  const rec=m.visible["engine-recommend-rtk_network"], save=m.visible["engine-recommend-save-rtk_network"];
  for (const id of ["another",""]) {
    rec.value=id; save.onclick();
    await new Promise(resolve=>setImmediate(resolve));
    assert.deepEqual({...m.recommendationWrites.at(-1)},{usage:"rtk_network",id:id||null,revision:1});
    assert.equal(save.disabled,true,"conseil déjà enregistré pendant la relecture du catalogue");
    const nb=m.recommendationWrites.length;
    save.onclick();
    await new Promise(resolve=>setImmediate(resolve));
    assert.equal(m.recommendationWrites.length,nb,"aucun second envoi du même conseil");
  }
  assert.equal(m.writes.length,0);
  assert.equal(m.prompts.length,0);
  const client=testPage("moteurs.html",lg,{role:"viewer",mounts:{mountpoints:["VBSP","ALT"],choices:[
    {mountpoint:"VBSP",id:"vbs-plus",name:"VBS+",usage:"rtk_network",recommended:true},
    {mountpoint:"ALT",id:"another",name:"Other",usage:"rtk_network",recommended:false},
    {mountpoint:"HIDDEN",id:"secret",name:"Secret",usage:"ppp_ssr",recommended:true}
  ]}});
  const mounts=await client.render();
  assert.ok(mounts.includes(en ? "Nearest base relay" : "Relais de proximité"));
  assert.doesNotMatch(mounts,/>NEAR</);
  assert.ok(mounts.includes(both)); assert.match(mounts,/data-mountpoint="VBSP".*?data-recommended="true"/);
  assert.equal((mounts.match(/data-recommended="true"/g)||[]).length,1);
  assert.match(mounts,/id="sw-near"[^>]+disabled/);
  assert.doesNotMatch(mounts.slice(mounts.indexOf('id="conseil"')),/HIDDEN|Secret|data-engine|engine-recommend-|engine-budget|role="switch"/);
  const costs=(preflight,opts={})=>testPage("vbs-plus.html",lg,{status:{engine:{...engine,preflight}},...opts});
  for (const [percent,state] of [[70,"ok"],[70.1,"warning"],[90,"warning"],[90.1,"refused"],[null,"unknown"]]) {
    const p=costs(control(percent,state));
    const page=await p.render();
    assert.ok(page.includes(en?"Estimate":"Estimation"));
    assert.match(page,new RegExp('id="vbsp-preflight"[^>]*data-budget="'+state+'"'));
    if (state==="unknown") assert.ok(page.includes(en?"unavailable or incomplete":"non disponible ou incomplète"));
    if (state==="refused") assert.ok(page.includes(en?"Refused above 90 %":"Refus au-delà de 90 %"));
    p.enableConsent(); p.visible["vbsp-enabled"].checked=true; p.visible["vbsp-save"].onclick();
    assert.equal(p.writes[0].confirm_unvalidated,true);
    assert.equal(p.writes[0].override_budget,state==="refused"?true:undefined);
    assert.equal(p.prompts.length,state==="refused"?2:1);
  }
  const overloaded=control(15,"refused"); overloaded.budget.cpu_percent=95;
  const no=costs(overloaded,{answers:[true,false]});
  await no.render(); no.visible["vbsp-enabled"].checked=true; no.visible["vbsp-save"].onclick();
  assert.equal(no.prompts.length,2); assert.match(no.prompts[1],/90\s*%/); assert.equal(no.writes.length,0);
  assert.equal(no.visible["vbsp-enabled"].checked,false);
  const yes=testPage("moteurs.html",lg,{catalog:[{...engine,preflight:overloaded}],answers:[true,true]});
  assert.match(await yes.render(),/id="vbsp-preflight"[^>]*data-budget="refused"/);
  yes.visible["vbsp-toggle"].checked=true; yes.visible["vbsp-toggle"].onchange();
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal(yes.writes[0].override_budget,true); assert.equal(yes.writes[0].confirm_unvalidated,true);
  for (const [kind,resource,word] of [["mountpoint","VBSP",en?"Mountpoint already":"Point de montage déjà"],
    ["port",22102,en?"Port already":"Port déjà"],["file","state.json",en?"File already":"Fichier déjà"],
    ["dependency","source",en?"Required engine":"Moteur requis"]]) {
    const conflict={...overloaded,conflicts:[{kind,resource,engine:"vbs-plus",other:"second"}]};
    const p=costs(conflict);
    const page=await p.render();
    assert.ok(page.includes(word)); assert.ok(page.includes(String(resource)));
    p.enableConsent(); p.visible["vbsp-enabled"].checked=true; p.visible["vbsp-save"].onclick();
    assert.equal(p.writes.length,0); assert.equal(p.prompts.length,0);
    assert.ok(p.visible["vbsp-result"].innerHTML.includes(word));
    // Une réservation peut changer pendant la confirmation. Le refus du Hub prime.
    const race=costs(control(),{refuse:409,error:{code:"resource_conflict",control:conflict}});
    await race.render();
    race.enableConsent(); race.visible["vbsp-enabled"].checked=true; race.visible["vbsp-save"].onclick();
    await new Promise(resolve=>setImmediate(resolve));
    assert.ok(race.visible["vbsp-result"].innerHTML.includes(word));
  }
}
async function fiches(lg) {
  const en=lg==="en", relais=en?"Basic service (relay of a physical base)":"Service de base (relais d’une vraie base)";
  const near=catalog[1];
  for (const [cause,fr,anglais] of [
    ["near_no_base","Aucune base active admissible","No eligible active base"],
    ["near_disabled","NEAR désactivé dans le caster","NEAR disabled in the caster"],
    ["near_not_listed","Point absent de la table des sources","Mountpoint missing from the sourcetable"],
    ["near_stale","Relevé du caster périmé","Stale caster report"],
    ["near_unknown","Relevé du caster indisponible ou incomplet","Caster report unavailable or incomplete"]
  ]) {
    const item={...near,cause,state:cause==="near_stale"?"stale":"unavailable"};
    for (const search of ["","?engine=near"]) {
      const page=await testPage("moteurs.html",lg,{catalog:[item],search}).render();
      assert.ok(page.includes(en?anglais:fr),cause);
      assert.ok(page.includes(relais));
      assert.doesNotMatch(page,/data-recommended="true"/);
    }
  }
  const accessible={...near,cause:null,state:"serving",indicators:{rovers:0}};
  const disponible=await testPage("moteurs.html",lg,{catalog:[accessible]}).render();
  assert.match(disponible,/data-engine="near".*data-recommended="true"/);
  assert.ok(disponible.includes(relais));
  assert.match(disponible,/<code>NEAR<\/code>/);
  const carte=async e=>testPage("moteurs.html",lg,{catalog:[e]}).render();
  const simple=await carte({...engine,state:"absent",enabled:false});
  const allume=await carte({...engine,enabled:true});
  const alerte=en?"Enabled without validation":"Allumé sans validation";
  assert.doesNotMatch(simple,/data-unvalidated-on/);
  assert.ok(!simple.includes(alerte));
  assert.match(allume,/data-unvalidated-on="true"/);
  assert.ok(allume.includes(alerte));
  const badge=html=>html.match(/<span class="mot-validation">(.+?<\/span>)<\/span>/)[1];
  assert.match(badge(simple),/var\(--warn\)/);
  assert.equal(badge(simple),badge(allume));
  // Moteurs dont le programme n'est pas dans le hub : aucune fiche, même seuls au catalogue.
  for (const e of catalog.slice(2,4)) {
    const texte=await carte(e);
    assert.ok(!texte.includes('data-engine="'+e.id+'"'),e.id);
    assert.ok(!texte.includes(e.name),e.name);
  }
  // VBS, PPP, SSR : une phrase vraie et le lien vers la page où ils se règlent, ni rôle ni sortie « prévus ».
  for (const e of catalog.slice(4,7)) {
    const texte=await carte(e);
    assert.ok(texte.includes(en?"Set on its own page":"Réglé dans sa propre page"));
    assert.doesNotMatch(texte,/Rôle envisagé|Planned role|Sortie prévue|Planned output|Ginan,|Calculé par Ginan|Computed by Ginan/);
    assert.doesNotMatch(texte,/<dd>(Non disponible|Not available)<\/dd>/);
  }
  assert.ok(simple.includes(en?"Hub container":"conteneur du Hub"));
  const p=testPage("vbs-plus.html",lg);
  const html=await p.render();
  assert.match(html,/class="mot-limite-carte">[^<]*28 km/);
  assert.ok(html.includes(en?"The circles show tile radii":"Les cercles indiquent le rayon des tuiles"));
  assert.ok(html.includes(en?"YYYY-MM-DD HH:MM:SS":"JJ/MM/AAAA HH:MM:SS"));
  for (const id of ["from","to"]) assert.ok(html.includes('id="vbsp-'+id+'" type="text" lang="'+lg+'"'));
  const h=p.visible;
  h["vbsp-tile"].value="";
  h["vbsp-to"].value="";
  for (const bad of [en?"2026-02-29 12:00":"29/02/2026 12:00","2026-01-20T24:00","2026-01-20","not a date"]) {
    h["vbsp-from"].value=bad;
    h["vbsp-filter"].onclick();
    assert.equal(p.refresh,0);
    assert.match(h["vbsp-filter-error"].innerHTML,/role="alert"/);
  }
  h["vbsp-from"].value=en?"2026-01-20 01:00:02":"20/01/2026 01:00:02";
  h["vbsp-to"].value=en?"2026-01-20 01:10":"20/01/2026 01:10";
  h["vbsp-filter"].onclick();
  const maj=await p.render();
  assert.equal(p.refresh,1);
  assert.ok(maj.includes(en?"2026-01-20 01:00:02":"20/01/2026 01:00:02"));
  assert.ok(p.calls.includes(engine.status_url+"?from=1768870802&to=1768871400"));
}
async function verifier(lg) {
  for (const role of ["operator","admin","viewer"]) {
    for (const file of ["caster.html","vbs.html","moteurs.html","vbs-plus.html","bases.html","rovers.html"]) {
      await navigation(lg,role,file);
    }
  }
  await retrait(lg);
  await libelles(lg);
  await controles(lg);
  await fiches(lg);
  const en=lg==="en", manque=en?"Not available":"Non disponible";
  const m=testPage("moteurs.html",lg);
  const cards=await m.render();
  for (const texte of [manque, "NEAR", "VBS+", "VBSP", en?"Set on its own page":"Réglé dans sa propre page", en?"Unvalidated":"Non validé"]) {
    assert.ok(cards.includes(texte),texte);
  }
  assert.equal((cards.match(/role="switch"/g)||[]).length,2);
  assert.equal((cards.slice(cards.indexOf('id="conseil"')).match(/role="switch"/g)||[]).length,1);
  assert.deepEqual(Array.from(cards.matchAll(/data-usage="(.*?)"/g),x=>x[1]),["rtk_near","rtk_network","ppp_ssr","other_usage"]);
  const multi=await testPage("moteurs.html",lg,{catalog:[engine,{id:"second",name:"Second",usage:"rtk_network",connected:true,
    state:"serving",mountpoints:["OTHER"]}]}).render();
  const advice=en?"Each engine keeps its own mountpoint":"Chaque moteur garde son point de montage";
  assert.ok(multi.includes(advice)); assert.ok(!cards.includes(advice));
  for (const mount of ["VBSP","OTHER"]) assert.ok(multi.includes(mount));
  // Programmes absents du hub : ni fiche, ni nom, ni promesse ; les moteurs présents mènent à leur page.
  for (const text of ["MRTKLIB","RTKLIB-EX","v0.7.21","v2.5.1","BSD-2-Clause","Pas encore branché","Not connected yet","Rôle envisagé","Planned role",
    "Sortie prévue","Planned output","Calculé par Ginan","Computed by Ginan"]) assert.ok(!cards.includes(text),text);
  for (const [id,page] of [["vbs","vbs.html"],["ppp","positions.html#ppp-bases"],["ssr","ssr.html"]]) {
    const carte=cards.slice(cards.indexOf('data-engine="'+id+'"')).split("</section>")[0];
    assert.ok(carte.includes('href="'+page+'"'),id);
    const seule=await testPage("moteurs.html",lg,{search:"?engine="+id}).render();
    assert.ok(seule.includes('href="'+page+'"'),id+" seul");
  }
  assert.ok(!(await testPage("moteurs.html",lg,{search:"?engine=mrtklib"}).render()).includes("MRTKLIB"));
  assert.match(cards,/moteurs\.html\?engine=near/);
  assert.match(cards,/id="vbsp-toggle">/);
  const toggle=m.visible["vbsp-toggle"];
  toggle.checked=true; toggle.onchange();
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal(m.prompts.length,1); assert.equal(m.writes.length,0); assert.equal(toggle.checked,false);
  m.enableConsent(); toggle.checked=true; toggle.onchange();
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal(m.writes[0].confirm_unvalidated,true);
  assert.equal(m.writes[0].revision,0);
  assert.equal(m.refresh,1);
  const near=testPage("moteurs.html",lg,{search:"?engine=near"});
  const sub=await near.render();
  assert.ok(sub.includes("NEAR")); assert.doesNotMatch(sub,/VBSP|vbsp-save|role="switch"/);
  assert.deepEqual(near.calls,["/api/v1/me","/api/v1/vbs","/api/v1/engines"]);

  const full=testPage("vbs-plus.html",lg);
  const view=await full.render();
  for (const text of [en?"In service":"En service",en?"Cluster":"Grappe",en?"Out of coverage":"Hors couverture",
    en?"Quarantine":"Quarantaine", en?"Active veto":"Veto en cours",en?"Clock jump":"Saut d’horloge","ACTIVE","NEAREST","W1",
    en?"Default":"Par défaut","28 km","REF-TEST", "vbsp-gga_timeout_s","data-zoom-cadre"]) assert.ok(view.includes(text), text);
  assert.ok(view.includes(en?"<td>Refused</td>":"<td>Refusée</td>"));
  assert.ok(view.includes(en?"</svg>Refused</span>":"</svg>Refusée</span>"));
  assert.match(view,/id="vbsp-enabled">/);
  assert.ok(view.includes(en?"takes effect at the next start of VBS+":"prend effet au prochain démarrage de VBS+"));
  const h=full.visible;
  h["vbsp-enabled"].checked=true; h["vbsp-save"].onclick();
  assert.equal(full.prompts.length,1); assert.equal(full.writes.length,0); assert.equal(h["vbsp-enabled"].checked,false);
  for (const invalid of ["","0","601","1.5"]) {
    h["vbsp-gga_timeout_s"].value=invalid; h["vbsp-save"].onclick();
    assert.equal(full.writes.length,0);
  }
  h["vbsp-gga_timeout_s"].value="60";
  h["vbsp-margin_m"].value="100"; h["vbsp-save"].onclick();
  assert.equal(full.writes.length,0);
  h["vbsp-margin_m"].value="300"; h["vbsp-excluded_bases"].value="A,B";
  h["vbsp-witnesses"].value="W1,W2";
  full.enableConsent(); h["vbsp-enabled"].checked=true; h["vbsp-save"].onclick();
  assert.equal(full.writes[0].confirm_unvalidated,true);
  assert.deepEqual(Array.from(full.writes[0].witnesses),["W1","W2"]);
  assert.deepEqual(Array.from(full.writes[0].excluded_bases),["A","B"]);
  h["vbsp-from"].value="2026-01-20T01:00"; h["vbsp-to"].value="2026-01-20T01:10"; h["vbsp-tile"].value="0";
  const before=full.refresh;
  h["vbsp-tile"].value="1024"; h["vbsp-filter"].onclick();
  h["vbsp-tile"].value="0"; h["vbsp-to"].value="2026-01-19T23:59"; h["vbsp-filter"].onclick();
  assert.equal(full.refresh,before);
  h["vbsp-to"].value="2026-01-20T01:10"; h["vbsp-filter"].onclick(); await full.render();
  assert.ok(full.calls.includes(engine.status_url+"?tile=0&from=1768870800&to=1768871400"));

  for (const state of ["absent","stopped","recovering","stale","unavailable"]) {
    const p=testPage("vbs-plus.html",lg,{status:{engine:{...engine,state,indicators:null},cells:{state}}});
    const v=await p.render();
    assert.ok(v.includes(manque)); assert.ok(!v.includes("NEAREST"));
    if (state==="stopped") {
      assert.ok(v.includes(en?"Stopped":"Arrêté")); assert.ok(!v.includes(en?"In service":"En service"));
    }
    if (state==="absent" || state==="unavailable") assert.ok(!v.includes(en?"Stopped":"Arrêté"));
    if (state==="stale") { assert.ok(v.includes(en?"Stale data":"Données périmées")); assert.ok(!v.includes(en?"Stopped":"Arrêté")); }
  }
  const restricted={...engine,settings_schema:schema.map(s=>({...s,roles:["admin"]}))};
  const op=testPage("vbs-plus.html",lg,{catalog:[restricted],status:{engine:restricted}});
  assert.doesNotMatch(await op.render(),/vbsp-save|role="switch"/);
  assert.ok(!op.calls.includes(engine.settings_url));
  for (const refuse of [400,403,409,503]) {
    const p=testPage("vbs-plus.html",lg,{role:"admin",refuse});
    await p.render();
    p.visible["vbsp-gga_timeout_s"].value="80";
    p.visible["vbsp-save"].onclick();
    await new Promise(resolve=>setImmediate(resolve));
    assert.equal(p.writes.length,1); assert.equal(p.refresh,0);
    assert.equal(p.visible["vbsp-save"].disabled,false);
    assert.match(p.visible["vbsp-result"].innerHTML,/role="alert"/);
    if (refuse===409) assert.ok(p.visible["vbsp-result"].innerHTML.includes(en?"changed elsewhere":"changé ailleurs"));
  }
  const viewer=testPage("moteurs.html",lg,{role:"viewer"});
  const mounts=await viewer.render();
  assert.ok(mounts.includes("NEAR")); assert.match(mounts,/id="sw-near"[^>]+disabled/);
  assert.doesNotMatch(mounts.slice(mounts.indexOf('id="conseil"')),/VBSP|VBS\+|role="switch"/);
  assert.deepEqual(viewer.calls,["/api/v1/me","/api/v1/vbs","/api/v1/near","/api/v1/engines/mountpoints"]);
  const denied=testPage("vbs-plus.html",lg,{role:"viewer"});
  assert.doesNotMatch(await denied.render(),/vbsp-save|VBSP/);
  assert.deepEqual(denied.calls,["/api/v1/me","/api/v1/vbs"]);
  const absent=testPage("vbs-plus.html",lg,{catalog:[]});
  assert.ok((await absent.render()).includes(manque));
  const unknown=testPage("moteurs.html",lg,{search:"?engine=new",catalog:[{...engine,id:"new",name:"<svg onload=1>",status_url:"https://invalid.invalid",settings_url:null}]});
  assert.doesNotMatch(await unknown.render(),/<svg onload|vbsp-save/);
  assert.deepEqual(unknown.calls,["/api/v1/me","/api/v1/vbs","/api/v1/engines"]);
}
(async () => {
  for (const lg of ["fr","en"]) { await verifier(lg); console.log("OK Vigie moteurs",lg); }
})().catch(err=>{console.error(err); process.exitCode=1;});
