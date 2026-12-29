// SPDX-License-Identifier: AGPL-3.0-or-later
// Pilote Chromium de vbs_plus_e2e.py. API et pages servies par le Hub C.
"use strict";
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
// Playwright complet, ou « playwright-core » seul avec le Chrome de la machine (CSP_CHROME : CI).
let chromium;
try { ({ chromium } = require("playwright")); } catch { ({ chromium } = require("playwright-core")); }
const { execFileSync } = require("node:child_process");
const [phase, port, input, output, psql, pgPort, db, conflit] = process.argv.slice(2);
assert(["avant", "avertissement", "apres"].includes(phase) && /^\d+$/.test(port));
const local = "http://127.0.0.1:" + port;
const secret = process.env.BANC_VBSP_MDP;
assert(secret && fs.readdirSync(input).length===0);
delete process.env.BANC_VBSP_MDP;
const erreurs = [];
const api = "/api/v1/";
const vp = api + "vbs-plus/";
const ctrl = (page, selector) => page.locator("[data-lang]:not([hidden]) " + selector).first();
const log = message => console.log("OK    " + phase + " — " + message);

async function requete(page, url, method = "GET", data, attendu = [200]) {
  const reponse = await page.evaluate(async ({url, method, data}) => {
    const resultat = await fetch(url, {
      method, credentials: "same-origin", cache: "no-store",
      headers: {"Content-Type": "application/json"}, body: JSON.stringify(data)
    });
    return {code: resultat.status, corps: await resultat.json()};
  }, {url, method, data});
  assert(attendu.includes(reponse.code), method + " " + url + " HTTP " + reponse.code);
  return reponse.corps;
}

async function connexion(browser, role, theme = "dark", lang = "fr", cb = false, livre = false) {
  const context = await browser.newContext({
    baseURL:local, viewport: {width: 1440, height: 980}, deviceScaleFactor: 2,
    serviceWorkers: "block", locale: lang === "fr" ? "fr-FR" : "en-GB", timezoneId:"UTC"
  });
  await context.route("**/*", route => {
    if (new URL(route.request().url()).origin === local) return route.continue();
    erreurs.push("requête hors du Hub local bloquée");
    return route.abort();
  });
  // VBS+ est retiré de l'interface livrée. Son tableau de bord, gardé en réserve, reste essayé : on le rallume
  // ici dans le navigateur, avec le même interrupteur que le code. livre=true : l'interface telle que livrée.
  if (!livre) await context.route(local+"/vigie/pages.js", async route => {
    const reponse = await route.fetch(), code = await reponse.text();
    assert.equal(code.split("var VBS_PLUS = false;").length,2,"interrupteur VBS_PLUS");
    return route.fulfill({response:reponse,body:code.replace("var VBS_PLUS = false;","var VBS_PLUS = true;")});
  });
  await context.addInitScript(({theme, lang, cb}) => {
    localStorage.setItem("rtkc.theme", theme);
    localStorage.setItem("rtkc.lang", lang);
    localStorage.setItem("rtkc.animations", "off");
    localStorage.setItem("rtkc.daltonien", cb ? "1" : "0");
  }, {theme, lang, cb});
  const page = await context.newPage();
  page.setDefaultTimeout(30000);
  page.on("pageerror", e => erreurs.push(e.message));
  await page.goto("/vigie/connexion.html");
  await ctrl(page,"#login-id").fill(role);
  await ctrl(page,"#login-mdp").fill(secret);
  await ctrl(page,"#login-mdp").press("Enter");
  await page.waitForURL("**/vigie/accueil.html");
  assert.equal((await requete(page, api+"me")).role,role);
  return page;
}

async function capture(page, vue, theme) {
  await page.evaluate(() => document.fonts.ready);
  await page.evaluate(() => window.scrollTo(0,0));
  const metriques = await page.evaluate(() => ({
    lang: document.documentElement.lang,
    light: document.querySelector("[data-lang]:not([hidden]) .app").classList.contains("light"),
    debord: document.documentElement.scrollWidth > window.innerWidth + 1
  }));
  assert.equal(metriques.lang, "fr");
  assert.equal(metriques.light, theme === "light");
  assert.equal(metriques.debord, false, "débordement horizontal sur " + vue);
  const fichier = [phase,vue,theme === "light" ? "clair":"sombre","2x"].join("-") + ".png";
  const png = await page.screenshot({path:path.join(output,fichier), fullPage:true, animations:"disabled", scale:"device"});
  assert.equal(png.readUInt32BE(16),2*page.viewportSize().width);
  log(fichier + " (" + png.readUInt32BE(16) + " × " + png.readUInt32BE(20) + ")");
}

async function telephone(page,vue,theme) {
  const ancien = page.viewportSize();
  await page.setViewportSize({width:390,height:844});
  try {
    await capture(page,vue+"-telephone",theme);
    const verifier = async () => {
      const erreurs = await page.evaluate(() => {
        const scope=document.querySelector("[data-lang]:not([hidden]) main");
        const nodes = scope.querySelectorAll(".mot-carte,.mot-fiche dd,.mot-validation,.mot-avertissement,.mot-limite-carte,.mot-portee-budget,.mot-champ");
        const visibles = [...nodes].filter(n=>n.getClientRects().length);
        const hors = visibles.filter(n=>{
          const rect=n.getBoundingClientRect();
          return rect.left < -1 || rect.right > innerWidth+1 || n.scrollWidth > n.clientWidth+2 && n.clientWidth>0;
        });
        return {largeur:document.documentElement.scrollWidth-innerWidth,hors:hors.map(n=>n.className||n.tagName)};
      });
      assert(erreurs.largeur<=1,vue+" largeur");
      assert.deepEqual(erreurs.hors,[],vue);
    };
    await verifier();
    // Agrandir réellement le texte de la zone de contenu, y compris les tailles fixes.
    if (vue==="moteurs-allume" || vue==="vbs-plus") {
      const cible = ctrl(page,"main");
      const facteur = await cible.evaluate(el=>{
        const nodes=[el,...el.querySelectorAll("*:not(svg):not(svg *)")];
        const tailles=nodes.map(n=>parseFloat(getComputedStyle(n).fontSize));
        const modifiees=nodes.map((n,i)=>[n,n.getAttribute("style"),tailles[i]]);
        window.__bancPolices=modifiees;
        for(const [n,,t] of modifiees) n.style.setProperty("font-size",1.5*t+"px","important");
        return parseFloat(getComputedStyle(el).fontSize)/tailles[0];
      });
      assert(facteur>1.49);
      await verifier();
      await capture(page,vue+"-telephone-150",theme);
      await page.evaluate(()=>{
        for(const [n,old] of window.__bancPolices) {
          if(old===null) n.removeAttribute("style"); else n.setAttribute("style",old);
        }
        delete window.__bancPolices;
      });
    }
  } finally { await page.setViewportSize(ancien); }
}

async function vbs(page,theme) {
  await page.goto("/vigie/vbs.html");
  await ctrl(page, "main .offcard").waitFor();
  assert.equal((await requete(page,api+"vbs")).enabled,false);
  if (phase==="apres") {
    await ctrl(page,".r2 a[href='vbs-plus.html']").waitFor();
    assert.equal(await page.locator("[data-lang]:not([hidden]) .r2 a[href='vbs-plus.html']").count(),1);
  }
  await capture(page,"vbs",theme);
  await telephone(page,"vbs",theme);
}

async function jouer() {
  const browser = await chromium.launch({headless:true,executablePath:process.env.CHROMIUM || process.env.CSP_CHROME || undefined,args:[
    "--disable-background-networking", "--disable-component-update", "--disable-sync",
    "--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1"
  ]});
  try {
    log("Chromium " + browser.version());
    if (phase==="avertissement") await verifierAvertissement(browser);
    else for (const theme of ["dark","light"]) {
      const page = await connexion(browser,"admin",theme);
      await vbs(page,theme);
      await page.context().close();
    }
    if (phase==="apres") await testCandidat(browser);
    assert.deepEqual(erreurs,[]);
  } finally { await browser.close(); }
}


// Données de test synthétiques. Seul le scénario de conflit ajoute une déclaration fictive.
const maintenant = () => Math.floor(Date.now()/1000);
function publier(nom, donnees) {
  const cible = path.join(input,nom), temporaire = cible+".tmp";
  fs.writeFileSync(temporaire, JSON.stringify(donnees)+"\n", {mode:0o640,flag:"wx"});
  fs.chmodSync(temporaire,0o640);
  fs.renameSync(temporaire,cible);
}

function observations(etat, revision, debut) {
  // Le hub déclare périmé un état de plus de 3 s. L'état publié porte donc l'heure de son écriture : avec une
  // seconde de moins, son âge montait à 2,7 s entre deux écritures (toutes les 0,7 s), et le moindre retard de la
  // machine faisait disparaître VBSP un instant. « stale » reste publié avec 300 s de retard.
  const epoch = maintenant() - (etat === "stale" ? 300 : 0);
  const arret = etat === "stopped", reprise = etat === "recovering";
  const service = etat === "stale" ? "serving" : etat;
  const actifs = arret ? 0 : 2;
  const rovers = arret ? 0 : 17;
  const points = [
    [-4.47,48.40,"B01","ok",0,6150],
    [-3.88,48.57,"B02","ok",0,3700],
    [-4.10,47.99,"B03","witness",2,8920],
    [-3.32,47.76,"B04","missing",7,10420],
    [-2.79,47.66,"B05","missing",5,30800]
  ];
  const features = points.map(([lon,lat,nearest,status,reason,edge_m],tile) => {
    if (arret) {status="missing"; reason=1;}
    const second = edge_m+11200;
    return {
      type:"Feature",geometry:{type:"Point",coordinates:[lon,lat]},
      properties:{
        tile,status,mode:status==="ok"?5:0,reason,nearest,samples:60,served:status==="ok"?59:0,
        edge_m,edge_without_nearest_m:second,second_within_28km:second<28000,second_within_50km:second<=50000
      }
    };
  });
  const changes = features.filter(f => f.properties.tile !== 1).map(({properties:{tile,status,mode,reason}}) => ({tile,status,mode,reason}));
  publier("state.json.workers.json", {
    schema:"rtkc.vbsplus.workers/1",epoch,late_epochs:4,worker_deaths:1,worker_timeouts:0,
    restarts:1,clock_resets:1
  });
  publier("state.json.cells.geojson",{type:"FeatureCollection",epoch,failovers:1,features});
  publier("state.json.events.jsonl",{epoch:debut-20,gap:0,changes});
  publier("witness.json",{
    schema:"rtkc.witness/1",config:"a".repeat(64),epoch,allowed:[0],quarantined:[2]
  });
  publier("state.json.vigie.json",{
    schema:"rtkc.vbsplus.vigie/1",epoch,service,cluster:true,hybrid:false,reserve:"off",
    late_workers:reprise?1:0,correction_age_s:arret?null:0.72,
    anchors:features.slice(0,actifs).map(({properties:p}) => ({tile:p.tile,base:p.nearest,bases:[p.nearest]})),
    witnesses:[
      {id:"T01",status:"ok",tiles:[{tile:0,distance_m:215}]},
      {id:"T02",status:"veto",tiles:[{tile:2,distance_m:184}]}
    ],
    incidents:[
      {epoch:debut-180,kind:"clock",tile:null,base:null,reason:null},
      {epoch:debut-90,kind:"restart",tile:0,base:null,reason:9},
      {epoch:debut-70,kind:"anchor",tile:0,base:"B01",reason:4},
      {epoch:debut-19,kind:"quarantine",tile:2,base:"B03",reason:2}
    ],
    radius_m:300,margin_m:300,served_rovers:rovers,revision:String(revision)
  });
  publier("state.json",{
    schema:"rtkc.vbsplus.direct/2",generated_at:epoch,epoch,bases:7,usable:arret?0:6,
    quarantines:1,tiles:features.length,active:actifs,physical:actifs,triangle:0,
    clients:rovers,slow:0,stale:0,workers:3,down:arret?3:reprise?1:0,
    restarts:1,handovers:1,blocked:features.length-actifs,kriging:0,ppp:0
  });
}

const config = page => requete(page,vp+"settings");
const pointage = api+"engines/mountpoints";
const conseils = api+"engines/recommendations";
const conseilVP = {usage:"rtk_network",id:"vbs-plus",revision:0};
const etats = {absent:/Absent/, stopped:/Arrêté/, serving:/En service/, recovering:/En reprise/, stale:/Données périmées/};

async function verifierEtat(page,etat) {
  const statut = await requete(page,vp+"status");
  assert.equal(statut.engine.state,etat);
  if(etat==="serving") {
    for(const nom of ["direct","workers","cells","events","witness","vigie"]) {
      assert.equal(statut[nom].state,"ok",nom);
    }
    assert.equal(statut.engine.indicators.rovers,17);
    assert.equal(statut.engine.indicators.correction_age_s,0.72);
    assert.equal(statut.engine.indicators.availability,null);
  }
  await page.goto("/vigie/vbs-plus.html");
  const carte = ctrl(page,"#vbsp-status");
  await carte.waitFor();
  assert.match(await carte.innerText(),etats[etat]);
  if (etat==="absent" || etat==="stale") {
    assert.match(await carte.innerText(),/Non disponible/i);
    assert.doesNotMatch(await carte.innerText(),/En service/);
  }
  log("état observé par le Hub et affiché par Vigie — " + etat);
}

// Après chaque changement du relevé, lire un document neuf. Revenir au même
// fragment peut laisser le navigateur sur le dessin du relevé précédent.
async function ouvrirConseil(page) {
  const reponse = await page.goto("/vigie/moteurs.html#conseil") || await page.reload();
  assert.equal(reponse.status(), 200);
}

async function verifierClient(page, visible, near = false, recommande = false) {
  const attendus = [...(near ? ["NEAR"] : []), ...(visible ? ["VBSP"] : [])];
  const acces = await requete(page,pointage);
  assert.deepEqual(acces.mountpoints.sort(),attendus);
  assert.deepEqual(acces.choices.map(c=>c.mountpoint).sort(),attendus);
  if (!visible) assert.doesNotMatch(JSON.stringify(acces),/VBSP|vbs-plus|VBS\+/);
  if (!near) assert.doesNotMatch(JSON.stringify(acces),/NEAR|rtk_near/);
  if (visible) {
    const vbsp = acces.choices.find(c=>c.mountpoint==="VBSP");
    assert.equal(vbsp.id,"vbs-plus");
    assert.equal(vbsp.usage,"rtk_network");
    assert.equal(vbsp.recommended,recommande);
  }
  await ouvrirConseil(page);
  const liste = ctrl(page,"#engine-mountpoints");
  await liste.waitFor().catch(e => {
    throw new Error("vue client absente, erreurs JS " + JSON.stringify(erreurs),{cause:e});
  });
  assert.equal((await liste.innerText()).includes("VBSP"),visible);
  assert.equal((await liste.innerText()).includes("NEAR"),near);
  assert.equal(await ctrl(page,".r2 a[aria-current=page]").innerText(),"Points de montage");
  assert.equal(await liste.locator("[data-mountpoint=VBSP] [data-recommended=true]").count(),recommande?1:0);
  assert.equal(await ctrl(page,"#vbsp-toggle").count(),0);
  assert.equal(await ctrl(page,"main").locator("[data-engine]").count(),0);
  const texte = await ctrl(page,"main").innerText();
  assert.doesNotMatch(texte,/MRTKLIB|RTKLIB-EX|\bPPP\b|\bSSR\b/);
  if (!visible) assert.doesNotMatch(texte,/VBSP|VBS\+/);
  if (!near) assert.doesNotMatch(texte,/\bNEAR\b/);
}

// Exclusivement la base sans coordonnées créée pour cet essai par le pilote Python.
function sessionNear(sql) {
  assert(/^banc_vbsp_[0-9a-f]{16}$/.test(db));
  assert(/^\d+$/.test(pgPort));
  execFileSync(psql, ["-X","-h","127.0.0.1","-p",pgPort,"-U","postgres","-d",db,
    "-v","ON_ERROR_STOP=1","-Atqc",sql],{timeout:10000,env:{PGGSSENCMODE:"disable"}});
}

// Le poller écrit un instant d'observation distinct de l'heure d'écriture.
// Les lignes du relevé restent synthétiques, sans identité de client.
function releveNear({active=true, liste=true, base=true, rovers=0, perime=false, erreur=false}={}) {
  const mountpoints = active ? [{name:"NEAR",type:"near",in_sourcetable:liste,rtcm_filter:null,rovers}] : [];
  const bases = base ? [{mountpoint:"B001",near_candidate:true,exclusion:null,rovers,virtual_rovers:rovers}] : [];
  const clients = rovers ? [{id:7821,mountpoint:"NEAR",served_by:"base",base:"B001",distance_km:1,
    choice_time:new Date().toISOString(),switches:0,last_reason:null,user:null}] : [];
  const releve = {state:erreur?"error":"ok",mountpoints,mountpoints_total:mountpoints.length,
    bases,bases_total:bases.length,rovers:clients,rovers_total:rovers,truncated:false};
  const date = perime ? "now() - interval '31 seconds'" : "now()";
  sessionNear("INSERT INTO settings (key,value,updated_at) VALUES ('caster:virtual'," +
    "'" + JSON.stringify(releve).replaceAll("'","''") + "'::jsonb || jsonb_build_object('at'," +
    "to_char((" + date + ") AT TIME ZONE 'UTC','YYYY-MM-DD\"T\"HH24:MI:SS.MS\"Z\"')),now()) " +
    "ON CONFLICT (key) DO UPDATE SET value=excluded.value,updated_at=now()");
}

async function verifierNear(page, viewer) {
  const etat = async () => (await requete(page,api+"engines")).engines.find(e=>e.id==="near");
  const motifs = {
    near_unknown:/Relevé du caster indisponible ou incomplet/,
    near_disabled:/NEAR désactivé dans le caster/,
    near_not_listed:/Point absent de la table des sources/,
    near_no_base:/Aucune base active admissible/,
    near_stale:/Relevé du caster périmé/
  };
  async function verifier(cause, rovers=0) {
    const actif = cause === null, moteur = await etat();
    assert.equal(moteur.state,actif?"serving":cause==="near_stale"?"stale":"unavailable");
    assert.equal(moteur.cause,cause);
    assert.equal(moteur.validation,"base_relay");
    assert.equal(moteur.recommended,actif);
    if (actif) assert.equal(moteur.indicators.rovers,rovers);
    await ouvrirConseil(page);
    const fiche = ctrl(page,'[data-engine="near"]');
    await fiche.waitFor();
    const texte = await fiche.innerText();
    assert.match(texte,/Service de base \(relais d’une vraie base\)/);
    assert.match(texte,actif?/En service/:motifs[cause]);
    assert.equal(await fiche.locator("[data-recommended=true]").count(),actif?1:0);
    await verifierClient(viewer,false,actif);
    const liste = ctrl(viewer,"#engine-mountpoints");
    assert.equal(await liste.locator("[data-mountpoint=NEAR] [data-recommended=true]").count(),actif?1:0);
  }
  try {
    await verifier("near_unknown");
    releveNear();
    await verifier(null);
    await capture(page,"admin-near-sans-rover","dark");
    await capture(viewer,"near-sans-rover","dark");
    await telephone(viewer,"near-sans-rover","dark");
    sessionNear("INSERT INTO sessions (caster_id,kind,mountpoint,started_at,last_seen_at) " +
                "VALUES (7821,'client','NEAR',now()-interval '2 minutes',now())");
    releveNear({rovers:1});
    await verifier(null,1);
    // Une session récente ne suffit jamais à rendre un relevé périmé exploitable.
    releveNear({perime:true});
    await verifier("near_stale");
    sessionNear("UPDATE sessions SET last_seen_at=now()-interval '31 seconds' WHERE caster_id=7821");
    releveNear();
    await verifier(null);
    sessionNear("UPDATE sessions SET last_seen_at=now(),ended_at=now() WHERE caster_id=7821");
    releveNear();
    await verifier(null);
    releveNear({liste:false});
    await verifier("near_not_listed");
    releveNear({active:false});
    await verifier("near_disabled");
    releveNear({base:false});
    await verifier("near_no_base");
    releveNear({erreur:true});
    await verifier("near_unknown");
  } finally {
    sessionNear("DELETE FROM settings WHERE key='caster:virtual'");
  }
  await verifier("near_unknown");
  log("NEAR découvert sans rover, disponibilité indépendante des sessions, motifs et conseil vérifiés");
}

async function enregistrer(page,id) {
  const [reponse] = await Promise.all([
    page.waitForResponse(r => r.url()===local+vp+"settings" && r.request().method()==="PUT"),
    ctrl(page,id).click()
  ]);
  assert.equal(reponse.status(),200);
  return reponse.json();
}

async function reseau(page, cible, operateur) {
  await ctrl(page,"nav.tabs a[href='flux.html']").click();
  await ctrl(page,".subs a[href='moteurs.html']").waitFor();
  assert.equal(await ctrl(page,".subs a[href='vbs-plus.html']").count(),0);
  await ctrl(page,".subs a[href='moteurs.html']").click();
  await ctrl(page,".r2 a[href='vbs.html']").waitFor();
  const onglets = await ctrl(page,".r2").locator("a").evaluateAll(
    liens => liens.map(a => a.getAttribute("href")));
  const vbs = onglets.indexOf("vbs.html");
  assert(vbs >= 0);
  if (operateur) {
    assert.equal(onglets[vbs+1],"vbs-plus.html");
  } else {
    assert(!onglets.includes("vbs-plus.html"));
  }
  if (cible !== "moteurs.html") await ctrl(page,".r2 a[href='"+cible+"']").click();
  await page.waitForURL("**/vigie/"+cible);
  if (cible === "moteurs.html") await ctrl(page,"#conseil > summary").click();
}

// Sans moteur qui publie, le Hub refuse d'allumer ou de conseiller VBS+, même avec tous les accords, et n'écrit rien.
async function refusSansMoteur(page,attendu) {
  const accords = {...attendu,enabled:true,confirm_unvalidated:true,override_budget:true};
  for (const [url,corps] of [[vp+"settings",accords],[conseils,conseilVP]]) {
    const refus = await requete(page,url,"PUT",corps,[422]);
    assert.equal(refus.code,"vbs_plus_unavailable");
    assert.match(refus.error,/^VBS\+ est à l’étude, éteint et non disponible/);
  }
  assert.deepEqual(await config(page),attendu);
  const doc = await requete(page,api+"engines");
  assert.equal(doc.engines.find(e=>e.id==="vbs-plus").enabled,false);
  assert.equal(doc.recommendations.rtk_network,null);
  assert.equal(doc.control.budget.memory_mib,16);
  assert.doesNotMatch(JSON.stringify(await requete(page,api+"corrections")),/vbsp/);
  log("sans moteur, demande « allumé » et conseil refusés avec un message clair, rien d’enregistré");
}

// Interface telle que livrée : VBS+ nulle part, sauf la phrase à son adresse directe.
async function verifierRetrait(browser,quand) {
  for (const lang of ["fr","en"]) {
    const page = await connexion(browser,"admin","light",lang,false,true), en = lang==="en";
    try {
      for (const taille of [{width:1280,height:900},{width:390,height:844}]) {
        await page.setViewportSize(taille);
        for (const nom of ["flux","moteurs","vbs","vbs-plus"]) {
          await page.goto("/vigie/"+nom+".html"+(nom==="moteurs" ? "#conseil" : ""));
          await ctrl(page,nom==="moteurs" ? "#engines" : nom==="vbs-plus" ? "main a.mot-lien[href='vbs.html']" : "main h1").waitFor();
          const app = await ctrl(page,".app").innerText();
          if (nom==="vbs-plus") {
            assert(app.includes(en?"VBS+ is under study. It is off and not available.":"VBS+ est à l’étude. Il est éteint et non disponible."));
            assert.equal(await ctrl(page,"main").locator("input,select,button").count(),0);
          } else assert.doesNotMatch(app,/VBS\+|VBSP/,nom);
          assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth+1),false,nom);
          await page.evaluate(()=>document.fonts.ready);
          await page.screenshot({path:path.join(output,["retrait",quand,nom,lang,taille.width].join("-")+".png"),fullPage:true,animations:"disabled",scale:"device"});
        }
      }
      await page.setViewportSize({width:1280,height:900});
      await ctrl(page,"button.fonctions").click();
      const index = page.locator("dialog.index-fonctions[open]");
      assert.equal(await index.locator("a[href^='vbs-plus']").count(),0);
      await index.getByRole("searchbox").fill("vbs");
      assert((await index.locator("a:visible").count())>0);
      assert.doesNotMatch(await index.innerText(),/VBS\+/);
      await page.screenshot({path:path.join(output,["retrait",quand,"recherche",lang,1280].join("-")+".png"),animations:"disabled",scale:"device"});
      await page.keyboard.press("Escape");
      await ctrl(page,"main a.mot-lien[href='vbs.html']").click();
      await page.waitForURL("**/vigie/vbs.html");
    } finally { await page.context().close(); }
  }
  log("interface livrée : ni menu, ni recherche, ni moteur, ni flux VBS+ ; phrase et lien VBS — " + quand);
}

// Le lecteur et le propriétaire de base lisent la même phrase. Le lien n'est là que si la page VBS leur est ouverte.
async function verifierAdresseDirecte(browser) {
  const admin = await connexion(browser,"admin","light","fr",false,true);
  try {
    for (const role of ["viewer","owner"]) {
      await requete(admin,api+"users","POST",{username:role,password:secret,role},[200,201]);
    }
  } finally { await admin.context().close(); }
  for (const [role,droit] of [["viewer",true],["owner",false]]) for (const lang of ["fr","en"]) {
    const page = await connexion(browser,role,"light",lang,false,true);
    try {
      await requete(page,api+"vbs","GET",undefined,[droit ? 200 : 403]);
      const phrase = lang==="en" ? "VBS+ is under study. It is off and not available." : "VBS+ est à l’étude. Il est éteint et non disponible.";
      for (const width of [1280,390]) {
        await page.setViewportSize({width,height:900});
        for (const adresse of ["vbs-plus.html","moteurs.html?engine=vbs-plus"]) {
          await page.goto("/vigie/"+adresse);
          await page.waitForURL("**/vigie/vbs-plus.html");
          await ctrl(page,"main").getByText(phrase).waitFor();
          assert.equal(await ctrl(page,"main h1").innerText(),"VBS+");
          assert.equal(await ctrl(page,"main").locator("input,select,button").count(),0);
          assert.equal(await page.locator("[data-lang]:not([hidden]) main a").count(),droit ? 1 : 0,role+" : lien");
          assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth+1),false,role);
        }
        await page.evaluate(()=>document.fonts.ready);
        await page.screenshot({path:path.join(output,["retrait",role,"vbs-plus",lang,width].join("-")+".png"),fullPage:true,animations:"disabled",scale:"device"});
      }
      if (droit) {
        await ctrl(page,"main a.mot-lien[href='vbs.html']").click();
        await page.waitForURL("**/vigie/vbs.html");
        await ctrl(page,"main .offcard").waitFor();
      }
    } finally { await page.context().close(); }
    log("adresse directe, "+role+", "+lang+" : phrase lue, "+(droit ? "lien VBS suivi" : "aucun lien vers une page interdite"));
  }
}

async function testCandidat(browser) {
  const page = await connexion(browser,"admin");
  for (const role of ["operator","viewer"]) {
    await requete(page,api+"users","POST",{username:role,password:secret,role},[200,201]);
  }
  const viewer = await connexion(browser,"viewer");
  await reseau(page,"vbs-plus.html",true);
  await ctrl(page,"#vbsp-status").waitFor();
  assert.equal(await ctrl(page,"#vbsp-preflight").getAttribute("data-budget"),"refused");
  await reseau(viewer,"moteurs.html",false);
  await ctrl(viewer,"#engine-mountpoints").waitFor();
  log("navigation Réseau en deux clics, VBS+ voisin de VBS et masqué pour le lecteur");
  const depart = await config(page);
  assert.equal(depart.enabled,false);
  assert.equal(depart.gga_timeout_s,60);
  await requete(viewer,api+"engines","GET",undefined,[403]);
  await requete(viewer,vp+"status","GET",undefined,[403]);
  await requete(viewer,conseils,"PUT",conseilVP,[403]);
  await requete(viewer,vp+"settings","GET",undefined,[403]);
  await requete(viewer,vp+"settings","PUT",depart,[403]);
  await verifierClient(viewer,false);
  await viewer.goto("/vigie/vbs-plus.html");
  await ctrl(viewer,"main").getByText(/Accès réservé/).waitFor();
  assert.equal(await ctrl(viewer,"#vbsp-save").count(),0);
  log("viewer interdit en lecture et en écriture des réglages, aucun montage VBS+");
  await verifierNear(page,viewer);
  await verifierEtat(page,"absent");
  await ctrl(page,".subs a[href='moteurs.html']").click();
  await ctrl(page,"#conseil > summary").click();
  await ctrl(page,"#engines").waitFor();
  // VBS, PPP et SSR existent dans le hub : leur fiche mène à leur page. MRTKLIB et RTKLIB-EX n'y sont pas : aucune fiche.
  for (const [id,cible] of [["vbs","vbs.html"],["ppp","positions.html#ppp-bases"],["ssr","ssr.html"]]) {
    const fiche = ctrl(page,'[data-engine="'+id+'"]');
    assert.match(await fiche.innerText(),/Réglé dans sa propre page/);
    assert.equal(await fiche.locator('a[href="'+cible+'"]').count(),1);
    assert.equal(await fiche.locator("input").count(),0);
  }
  for (const id of ["mrtklib","rtklib-ex"]) assert.equal(await ctrl(page,'[data-engine="'+id+'"]').count(),0);
  assert.doesNotMatch(await ctrl(page,"#engines").innerText(),/Pas encore branché|Rôle envisagé|Sortie prévue|MRTKLIB|RTKLIB/);
  assert.match(await ctrl(page,'[data-engine="near"]').innerText(),/Lecture seule/);
  assert.match(await ctrl(page,'[data-engine="vbs-plus"]').innerText(),/Non validé/i);
  assert.equal(await ctrl(page,"#vbsp-toggle").isChecked(),false);
  log("NEAR en lecture, VBS+ non validé ; VBS, PPP et SSR mènent à leur page ; aucun moteur absent montré");
  await verifierCatalogue(page,"refused");
  const tag = ctrl(page,"[data-engine=vbs-plus] .mot-validation");
  assert.match(await tag.innerText(),/Non validé/i);
  assert.match(await ctrl(page,"#engine-budget .mot-portee-budget").innerText(),/conteneur/i);
  await capture(page,"budget-refus","dark");
  await refusSansMoteur(page,depart);
  // La suite (confirmation, budget) n'est atteinte que si un moteur publie : il faut donc en simuler un.
  let timer;
  function simuler(etat, revision) {
    clearInterval(timer);
    const debut = maintenant() - (etat==="stale" ? 300 : 1);
    const ecrire = () => observations(etat,revision,debut);
    ecrire();
    timer = setInterval(ecrire,700);
    return debut;
  }
  try {
  simuler("stopped",depart.revision);
  await requete(page,conseils,"PUT",conseilVP,[400]);
  assert.equal((await requete(page,vp+"settings","PUT",{...depart,enabled:true},[422])).code,"confirm_unvalidated");
  const refus = await requete(page,vp+"settings","PUT",
    {...depart,enabled:true,confirm_unvalidated:true},[409]);
  assert.equal(refus.code,"budget_refused");
  assert.equal(refus.control.allowed,false);
  assert.equal(refus.control.budget.overridden,false);
  assert.deepEqual(await config(page),depart);
  log("dépassement de 90 % bloqué par le Hub même après confirmation du moteur non validé");
  const annulation = page.waitForEvent("dialog");
  const clic = ctrl(page,"#vbsp-toggle").click();
  const question = await annulation;
  assert.match(question.message(),/VBS\+.*non validé/i);
  await question.dismiss();
  await clic;
  assert.deepEqual(await config(page),depart);
  log("allumage sans accord refusé par le Hub, annulation confirmée dans Vigie");
    await verifierEtat(page,"stopped");
    assert.equal(await ctrl(page,"#vbsp-gga_timeout_s").inputValue(),"60");
    await ctrl(page,"#vbsp-mode").selectOption("cluster");
    await ctrl(page,"#vbsp-gga_timeout_s").fill("75");
    await ctrl(page,"#vbsp-witnesses").fill("T01, T02");
    const reglage = await enregistrer(page,"#vbsp-save");
    assert.equal(reglage.enabled,false);
    assert.equal(reglage.gga_timeout_s,75);
    assert.deepEqual(reglage.witnesses,["T01","T02"]);
    assert.equal(reglage.mode,"cluster");
    assert.deepEqual(await config(page),reglage);
    log("réglage saisi, enregistré et relu");
    simuler("serving",reglage.revision);
    await verifierEtat(page,"serving");
    await verifierClient(viewer,false);
    await ctrl(page,".subs a[href='moteurs.html']").click();
    await ctrl(page,"#conseil > summary").click();
    await confirmer(page,false);
    assert.deepEqual(await config(page),reglage);
    const allume = await confirmer(page,true);
    assert.equal(allume.enabled,true);
    assert.deepEqual(await config(page),allume);
    await verifierClient(viewer,false);
    log("activation confirmée, ancienne révision encore masquée pour le client");
    for (const etat of ["recovering","stale"]) {
      simuler(etat,allume.revision);
      await verifierEtat(page,etat);
      await verifierClient(viewer,false);
    }
    const debut = simuler("serving",allume.revision);
    await verifierEtat(page,"serving");
    await verifierClient(viewer,true);
    log("VBSP visible pour le client uniquement après service observé et révision concordante");
    await recommander(page,viewer,allume);
    await detail(browser,page,debut,allume);
    await ouvrirConseil(page);
    assert.equal(await ctrl(page,"#vbsp-toggle").isChecked(),true);
    const eteint = await enregistrer(page,"#vbsp-toggle");
    assert.equal(eteint.enabled,false);
    await verifierClient(viewer,false);
    log("VBSP masqué pour le client dès la demande d’arrêt");
    await conseilSuspendu(page,eteint);
  } finally { clearInterval(timer); }
}

async function detail(browser,page,debut,allume) {
  const etat = await ctrl(page,"#vbsp-status").innerText();
  assert.match(etat,/Grappe/i);
  assert.match(etat,/Non validé/i);
  const cellules = ctrl(page,"#vbsp-map");
  assert.equal(await cellules.locator("svg [data-mot-tile]").count(),5);
  for (const libelle of ["Servie","Refusée","Hors couverture","Quarantaine","B01","28 km"]) {
    assert((await cellules.innerText()).includes(libelle),libelle);
  }
  const historique = await ctrl(page,"#vbsp-events").innerText();
  for (const libelle of ["Saut d’horloge","Changement d’ancre","Reprise","Quarantaine","Veto en cours"]) {
    assert(historique.includes(libelle),libelle);
  }
  const temoins = await ctrl(page,"#vbsp-witness-state").innerText();
  for (const libelle of ["T01","T02","Veto en cours","184"]) assert(temoins.includes(libelle),libelle);
  const reglages = await ctrl(page,"#vbsp-settings").innerText();
  assert.match(reglages,/prend effet au prochain démarrage de VBS\+/);
  log("cinq tuiles, quatre classes, ancre, témoins, veto, distance et consigne de redémarrage");
  for (const theme of ["dark","light"]) {
    const courant = theme==="dark" ? page : await connexion(browser,"admin",theme);
    releveNear();
    await ouvrirConseil(courant);
    assert.match(await ctrl(courant,'[data-engine="near"]').innerText(),/En service/);
    await ctrl(courant,'[data-engine="near"] [data-recommended=true]').waitFor();
    assert.equal(await ctrl(courant,"#vbsp-toggle").isChecked(),true);
    await ctrl(courant,"[data-engine=vbs-plus] [data-recommended=true]").waitFor();
    const actif = ctrl(courant,'[data-engine="vbs-plus"][data-unvalidated-on="true"]');
    assert.match(await actif.locator(".mot-avertissement").innerText(),/allumé sans validation/i);
    assert(await actif.evaluate(e=>parseFloat(getComputedStyle(e).borderInlineStartWidth)>=3));
    await capture(courant,"moteurs",theme);
    await telephone(courant,"moteurs-allume",theme);
    await ctrl(courant,".r2 a[href='vbs-plus.html']").click();
    await ctrl(courant,"#vbsp-map svg [data-mot-tile]").waitFor();
    assert.match(await ctrl(courant,"#vbsp-status").innerText(),/En service/);
    await capture(courant,"vbs-plus",theme);
    await telephone(courant,"vbs-plus",theme);
    await courant.setViewportSize({width:390,height:844});
    const note = ctrl(courant,".mot-limite-carte");
    assert(await note.isVisible());
    assert.match(await note.innerText(),/28 km/);
    await courant.setViewportSize({width:1440,height:980});
    const lecteur = await connexion(browser,"viewer",theme);
    try {
      releveNear();
      await verifierClient(lecteur,true,true,true);
      await capture(lecteur,"viewer",theme);
      await telephone(lecteur,"viewer",theme);
    } finally { await lecteur.context().close(); }
    sessionNear("DELETE FROM settings WHERE key='caster:virtual'");
    if(courant!==page) await courant.context().close();
  }
  const utc = n => {
    const iso = new Date(n*1000).toISOString();
    return iso.slice(8,10)+"/"+iso.slice(5,7)+"/"+iso.slice(0,4)+" "+iso.slice(11,19);
  };
  assert.equal(await ctrl(page,"#vbsp-from").getAttribute("lang"),"fr");
  const tableau = ctrl(page,"#vbsp-events");
  await ctrl(page,'#vbsp-map svg [data-mot-tile="2"]').press("Enter");
  await tableau.locator("tbody tr").nth(2).waitFor({state:"detached"});
  assert.equal(await ctrl(page,"#vbsp-tile").inputValue(),"2");
  assert.match(await tableau.innerText(),/Veto en cours/);
  assert.doesNotMatch(await tableau.innerText(),/Changement d’ancre/);
  log("navigation clavier d’une tuile de la carte au journal correspondant");
  await ctrl(page,"#vbsp-from").fill(utc(debut-80));
  await ctrl(page,"#vbsp-to").fill(utc(debut-30));
  await ctrl(page,"#vbsp-tile").fill("0");
  const [reponse] = await Promise.all([
    page.waitForResponse(r => r.url().startsWith(local+vp+"status?")),
    ctrl(page,"#vbsp-filter").click()
  ]);
  assert.equal(reponse.status(),200);
  const journal = await reponse.json();
  assert.equal(journal.events.items.length,0);
  assert.deepEqual(journal.vigie.incidents.map(i=>i.kind),["anchor"]);
  await tableau.locator("tbody tr").first().waitFor();
  await tableau.locator("tbody tr").nth(1).waitFor({state:"detached"});
  assert.match(await tableau.innerText(),/Changement d’ancre/);
  assert.doesNotMatch(await tableau.innerText(),/Quarantaine/);
  log("filtrage réel du journal par tuile et par période UTC");
  const op = await connexion(browser,"operator","light","en",true);
  assert.deepEqual(await config(op),allume);
  await op.goto("/vigie/vbs-plus.html");
  await ctrl(op,"#vbsp-save").waitFor();
  assert.match(await ctrl(op,"#vbsp-status").innerText(),/In service/);
  assert.equal(await ctrl(op,"#vbsp-gga_timeout_s").inputValue(),"75");
  assert.equal(await ctrl(op,"#vbsp-mode").inputValue(),"cluster");
  assert.equal(await ctrl(op,"#vbsp-enabled").isChecked(),true);
  assert.equal(await ctrl(op,".app.cb").count(),1);
  await op.setViewportSize({width:390,height:844});
  assert.equal(await op.evaluate(()=>document.documentElement.scrollWidth>window.innerWidth+1),false);
  await ctrl(op,"#vbsp-witness_hold_s").fill("90");
  const modifie = await enregistrer(op,"#vbsp-save");
  assert.equal(modifie.witness_hold_s,90);
  assert.deepEqual(await config(page),modifie);
  log("operator, anglais, mode daltonien, relecture des réglages et écran étroit");
}


async function verifierCatalogue(page,seuil) {
  const d = await requete(page,api+"engines");
  assert.equal(d.recommendation_revision,0);
  assert.equal(d.recommendations.rtk_near,"near");
  assert.equal(d.recommendations.rtk_network,null);
  assert.equal(d.engines.length,7);
  const usages = {
    rtk_near:["near"],rtk_network:["vbs","vbs-plus"],
    ppp_ssr:["ppp","ssr","mrtklib"],base_control:["rtklib-ex"]
  };
  // Le catalogue de l'API garde sept moteurs ; la page ne montre pas ceux dont le hub n'a aucun programme.
  const absents = ["mrtklib","rtklib-ex"];
  const moteurs = ctrl(page,"#engines");
  for (const [usage,ids] of Object.entries(usages)) {
    const groupe = moteurs.locator(":scope > [data-usage='"+usage+"']");
    const montres = ids.filter(id=>!absents.includes(id));
    assert.equal(await groupe.count(),montres.length ? 1 : 0,usage);
    assert.equal(await groupe.locator("[data-engine]").count(),montres.length,usage);
    for(const id of ids) {
      const e = d.engines.find(x=>x.id===id);
      assert.equal(e.usage,usage,id);
      assert.equal(e.default_enabled,id==="near",id);
      assert.equal(e.resources.estimated,true,id);
      assert(e.resources.cpu_milli>=0 && e.resources.memory_mib>=0,id);
      assert.equal(await groupe.locator('[data-engine="'+id+'"]').count(),absents.includes(id) ? 0 : 1,id);
    }
  }
  const cout = d.control.budget;
  assert.equal(cout.memory_mib,16);
  assert.equal(cout.cpu_milli,20);
  assert.equal(cout.status,"ok");
  const controle = d.engines.find(e=>e.id==="vbs-plus").preflight;
  const budget = controle.budget;
  assert.equal(budget.estimated,true);
  assert.equal(budget.memory_mib,1040);
  assert.equal(budget.cpu_milli,1520);
  assert.equal(budget.status,seuil);
  assert.equal(controle.allowed,seuil==="warning");
  assert.equal(budget.memory_limit_mib,seuil==="warning"?1300:1100);
  assert.equal(budget.cpu_limit_milli,2000);
  assert(budget.memory_percent>70 && (budget.memory_percent>90)===(seuil==="refused"));
  assert.equal(await ctrl(page,"#engine-budget").getAttribute("data-budget"),"ok");
  const prevision = ctrl(page,"#vbsp-preflight");
  assert.equal(await prevision.getAttribute("data-budget"),seuil);
  assert.match(await prevision.innerText(),/estim/i);
  log("sept moteurs au catalogue, cinq montrés en trois usages, NEAR seul par défaut, budget estimé — "+seuil);
}

// Extension ponctuelle du catalogue réel dans un contexte Chromium distinct.
// Le calcul du conflit passe par mh_engine_assess, sans mode spécial dans le Hub.
async function verifierConflit(browser,theme) {
  const page = await connexion(browser,"admin",theme);
  try {
    const avant = await config(page);
    const reel = await requete(page,api+"engines");
    const vp = reel.engines.find(e=>e.id==="vbs-plus");
    const second = {id:"simulation",name:"Réseau de démonstration",usage:vp.usage,
      enabled:true,connected:true,default_enabled:false,state:"serving",validation:"unvalidated",
      output:"corrections",mountpoints:["VBSP"],epoch:maintenant(),ports:[],writes:[],requires:[],
      resources:{memory_mib:16,cpu_milli:20,estimated:true},settings_schema:[]};
    reel.engines.push(second);
    vp.preflight = JSON.parse(execFileSync(conflit,[],{
      input:JSON.stringify(reel),encoding:"utf8",timeout:10000
    }));
    assert.equal(vp.preflight.allowed,false);
    const c = vp.preflight.conflicts[0];
    assert.equal(c.kind,"mountpoint");
    assert.equal(c.resource,"VBSP");
    assert.deepEqual([c.engine,c.other].sort(),["simulation","vbs-plus"]);
    // NEAR et le second moteur sont les seuls à demander des ressources ici.
    Object.assign(reel.control.budget,{cpu_milli:40,memory_mib:32,cpu_percent:2,memory_percent:32/13});
    await page.route(local+api+"engines",route => route.fulfill({json:reel}));
    const writes = [], questions = [];
    page.on("request",r=>{if(r.method()==="PUT") writes.push(r.url());});
    page.on("dialog", async d=>{questions.push(d.message()); await d.dismiss();});
    await ouvrirConseil(page);
    const motif = /Point de montage déjà utilisé.*VBSP.*simulation/;
    const bilan = ctrl(page,"#vbsp-preflight");
    await bilan.waitFor();
    assert.match(await bilan.innerText(),motif);
    await ctrl(page,"#vbsp-toggle").click();
    await ctrl(page,"#vbsp-toggle:not(:checked):enabled").waitFor();
    assert.deepEqual(questions,[]);
    assert.deepEqual(writes,[]);
    assert.deepEqual(await config(page),avant);
    await capture(page,"conflit-montage",theme);
    await telephone(page,"conflit-montage",theme);
    log("second moteur simulé, contrôle C du montage partagé, aucune écriture ni dérogation");
  } finally { await page.context().close(); }
}

async function verifierAvertissement(browser) {
  await verifierRetrait(browser,"neuf");
  await verifierAdresseDirecte(browser);
  for (const theme of ["light","dark"]) await verifierConflit(browser,theme);
  const sombre = await connexion(browser,"admin","dark");
  try {
    await ouvrirConseil(sombre);
    await ctrl(sombre,"#engines").waitFor();
    await verifierCatalogue(sombre,"warning");
    await capture(sombre,"budget","dark");
  } finally { await sombre.context().close(); }
  const page = await connexion(browser,"admin","light");
  await ouvrirConseil(page);
  await ctrl(page,"#engines").waitFor();
  await verifierCatalogue(page,"warning");
  await capture(page,"budget","light");
  const messages = [];
  page.on("dialog", async d => {messages.push(d.message()); await d.accept();});
  // Le Hub n'accepte « allumé » que si un moteur publie : on en simule un, à l'arrêt.
  const publie = () => observations("stopped",0,maintenant()-1);
  publie();
  const timer = setInterval(publie,700);
  let resultat;
  try {
    resultat = await enregistrer(page,"#vbsp-toggle");
    assert.equal(resultat.enabled,true);
    assert.equal(messages.length,1);
    assert.match(messages[0],/non validé/i);
    assert.equal((await requete(page,api+"engines")).control.budget.status,"warning");
  } finally { clearInterval(timer); }
  log("80 % de mémoire, avertissement sans blocage ni demande de dérogation");
  // Le moteur se tait : la demande « allumé » reste dans le fichier, mais n'a plus aucun effet.
  await page.waitForTimeout(4500);
  await refusSansMoteur(page,{...resultat,enabled:false});
  await verifierRetrait(browser,"ancienne-demande");
  const eteint = await requete(page,vp+"settings","PUT",{...resultat,enabled:false});
  assert.equal(eteint.enabled,false);
  assert.equal(eteint.revision,resultat.revision+1);
  log("ancienne demande « allumé » sans effet, puis effacée");
}

async function confirmer(page,accepter) {
  const messages = [];
  async function repondre(d) {
    messages.push(d.message());
    if(messages.length===1 || accepter) await d.accept();
    else await d.dismiss();
  }
  page.on("dialog",repondre);
  try {
    let reponse;
    if (accepter) reponse = await enregistrer(page,"#vbsp-toggle");
    else {
      await ctrl(page,"#vbsp-toggle").click();
      await ctrl(page,"#vbsp-toggle:not(:checked):enabled").waitFor();
    }
    assert.equal(messages.length,2);
    assert.match(messages[0],/VBS\+.*non validé/i);
    assert.match(messages[1],/90\s*%/);
    log("confirmation distincte de la dérogation — " + (accepter?"acceptée":"annulée"));
    return reponse;
  } finally { page.off("dialog",repondre); }
}

async function conseilSuspendu(page,eteint) {
  await ouvrirConseil(page);
  const choix = ctrl(page,"#engine-recommend-rtk_network");
  const sauver = ctrl(page,"#engine-recommend-save-rtk_network");
  assert.equal(await choix.inputValue(),"vbs-plus","conseil conservé après arrêt");
  assert.match(await choix.locator("option:checked").innerText(),/VBS\+.*indisponible/i);
  assert.equal(await choix.locator("option:checked").evaluate(o=>o.disabled && o.matches(":disabled")),true);
  assert.match(await ctrl(page,'[data-usage="rtk_network"]').innerText(),/Conseil mémorisé, indisponible/);
  const taille = page.viewportSize();
  await page.setViewportSize({width:390,height:844});
  assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth>window.innerWidth+1),false);
  await page.setViewportSize(taille);
  assert.equal(await sauver.isDisabled(),true);
  assert.equal(await ctrl(page,"[data-engine=vbs-plus] [data-recommended=true]").count(),0);
  const d = await requete(page,api+"engines");
  assert.equal(d.recommendations.rtk_network,"vbs-plus");
  assert.equal(d.recommendation_revision,1);

  await choix.selectOption("");
  assert.equal(await sauver.isEnabled(),true);
  assert.equal((await requete(page,api+"engines")).recommendations.rtk_network,"vbs-plus");
  const [reponse] = await Promise.all([
    page.waitForResponse(r=>r.url()===local+conseils && r.request().method()==="PUT"),
    sauver.click()
  ]);
  assert.equal(reponse.status(),200);
  assert.deepEqual(reponse.request().postDataJSON(),{usage:"rtk_network",id:null,revision:1});
  const apres = await requete(page,api+"engines");
  assert.equal(apres.recommendations.rtk_network,null);
  assert.equal(apres.recommendations.rtk_near,d.recommendations.rtk_near);
  assert.equal(apres.recommendation_revision,2);
  assert.deepEqual(await config(page),eteint);
  log("conseil mémorisé après arrêt, effacement explicite sans effet sur les autres usages");
}

async function recommander(page,viewer,allume) {
  await ouvrirConseil(page);
  const choix = ctrl(page,"#engine-recommend-rtk_network");
  assert.equal(await choix.inputValue(),"");
  await choix.selectOption("vbs-plus");
  const [reponse] = await Promise.all([
    page.waitForResponse(r=>r.url()===local+conseils && r.request().method()==="PUT"),
    ctrl(page,"#engine-recommend-save-rtk_network").click()
  ]);
  assert.equal(reponse.status(),200);
  assert.equal((await reponse.json()).recommendations.rtk_network,"vbs-plus");
  await requete(page,conseils,"PUT",conseilVP,[409]);
  const d = await requete(page,api+"engines");
  assert.equal(d.recommendation_revision,1);
  assert.equal(d.recommendations.rtk_network,"vbs-plus");
  assert.equal(d.engines.find(e=>e.id==="vbs-plus").recommended,true);
  assert.deepEqual(await config(page),allume);
  await page.reload();
  assert.equal(await choix.inputValue(),"vbs-plus");
  await ctrl(page,"[data-engine=vbs-plus] [data-recommended=true]").waitFor();
  assert.equal(await ctrl(page,"#engine-budget").getAttribute("data-budget"),"refused");
  await verifierClient(viewer,true,false,true);
  await page.goto("/vigie/vbs-plus.html");
  await ctrl(page,"#vbsp-status").waitFor();
  log("conseil RTK réseau modifié, relu et visible au lecteur, ancienne révision refusée");
}

jouer().catch(e => { console.error(e); process.exitCode = 1; });
