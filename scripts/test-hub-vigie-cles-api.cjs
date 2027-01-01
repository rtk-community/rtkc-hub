// SPDX-License-Identifier: AGPL-3.0-or-later
// Accès d'un logiciel sur le Hub et la grappe jetables de l'essai Vigie.
// Les captures s'arrêtent avant l'affichage unique de la clé.
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1' || !a.psql || !a['pg-hote'] || !a['pg-port'] || !a['pg-user'] || !a['pg-base']) {
    console.error('usage : node scripts/test-hub-vigie-cles-api.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --psql P --pg-hote H --pg-port P --pg-user U --pg-base B [--captures DOSSIER]');
    process.exit(2);
  }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) {
  n++;
  assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »');
  console.log('ok    ' + quoi);
}
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const sql = (q) => execFileSync(a.psql, ['-X', '-h', a['pg-hote'], '-p', a['pg-port'], '-U', a['pg-user'], '-d', a['pg-base'], '-v', 'ON_ERROR_STOP=1', '-Atqc', q], { encoding: 'utf8' }).trim();
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function contexte(largeur) {
    const ctx = await nav.newContext({ viewport: { width: largeur || 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', acceptDownloads: true });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  async function page(ctx) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    return p;
  }
  async function api(p, methode, chemin, corps) {
    return p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
  }
  async function connecter(p, compte, mdp) {
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const r = await api(p, 'POST', '/api/v1/auth/login', { username: compte, password: mdp });
    ok(r.s === 200, 'connexion de « ' + compte + ' » (' + r.s + ')');
  }
  const chemin = '/api/v1/api-keys', etat = '/api/v1/integrations/status', comptes = '/api/v1/rover-accounts';
  async function appel(cle, url, method = 'GET', data) {
    const rep = await fetch(HUB + url,{method,headers:{authorization:'Bearer '+cle,'content-type':'application/json'},
      redirect:'error', body:data===undefined ? undefined : JSON.stringify(data)});
    const j = await rep.json().catch(()=>null);
    return {s:rep.status,j,cache:rep.headers.get('cache-control')};
  }
  try {
    const ctx = await contexte(), p = await page(ctx);
    await connecter(p,'admin',a.mdp);
    const liste = () => api(p,'GET',chemin);
    const debut = await liste();
    eq(debut.s,200,'liste accessible à l’administration');
    eq(debut.j.keys,[],'aucune clé à l’installation');
    const modele = {name:'Annuaire',days:30,scope:'status:read'};
    for (const corps of [{...modele,scope:'admin'},{...modele,days:366},{...modele,days:0},{...modele,name:''}])
      eq((await api(p,'POST',chemin,corps)).s,400,'paramètres hors contrat refusés');
    const dialog = p.getByRole('dialog'), ouvrir = p.locator('[data-cles-api]').first();
    for (const [lang,width] of [['fr',390],['en',390],['en',1440],['fr',1440]]) {
      await p.setViewportSize({width,height:width===390?844:960});
      await p.evaluate(l=>localStorage.setItem('rtkc.lang',l),lang);
      await p.goto(HUB+'/vigie/comptes.html',{waitUntil:'networkidle'});
      await ouvrir.click();
      await dialog.locator('#cle-nom').fill(modele.name);
      eq(await dialog.locator('#cle-scope').inputValue(),modele.scope,'lecture proposée');
      eq(await dialog.locator('#cle-jours').inputValue(),'30','durée proposée');
      await p.evaluate(()=>document.fonts.ready);
      ok(await dialog.evaluate(el=>el.scrollWidth<=el.clientWidth+1&&el.getBoundingClientRect().right<=innerWidth),'fenêtre à '+width+' px');
      eq((await dialog.locator('h2').textContent()).trim(),lang==='fr'?'Clés d’API':'API keys','titre traduit');
      if (a.captures) {
        fs.mkdirSync(a.captures,{recursive:true});
        await p.screenshot({path:path.join(a.captures,'cles-'+lang+'-'+width+'.png'),animations:'disabled'});
      }
      if (lang!=='fr'||width!==1440) await p.keyboard.press('Escape');
    }
    const reponse = p.waitForResponse(r=>r.request().method()==='POST'&&new URL(r.url()).pathname===chemin);
    await dialog.getByRole('button',{name:'Créer une clé'}).click();
    const res = await reponse;
    eq(res.status(),201,'création par un administrateur');
    ok((res.headers()['cache-control']||'').includes('no-store'),'aucune mise en cache');
    const secret = dialog.locator('#cle-unique');
    await secret.waitFor();
    const cle = await secret.inputValue();
    ok(cle.length>48,'affichage initial');
    await dialog.getByRole('button',{name:'Fermer'}).click();
    eq(await secret.count(),0,'champ retiré après fermeture');
    const keys = (await liste()).j.keys;
    eq([keys.length,keys[0].scope,keys[0].active],[1,modele.scope,true],'date et droit relus');
    ok(!JSON.stringify(keys).includes(cle)&&!JSON.stringify(keys).includes('"hash"'),'liste sans secret ni empreinte');
    const row = sql("SELECT value::text FROM settings WHERE key LIKE 'api-key:%'");
    ok(!row.includes(cle)&&JSON.parse(row).hash.length===64,'seule l’empreinte est conservée');
    const lecture = await appel(cle,etat);
    eq(lecture.s,200,'état accessible en lecture');
    eq(Object.keys(lecture.j).sort(),['at','bases','online'],'état limité aux compteurs');
    const client = {username:'annuaire.demo',all_mounts:true,max_sessions:1};
    for (const [method,suffix] of [['POST',''],['PATCH','/1'],['DELETE','/1']])
      eq((await appel(cle,comptes+suffix,method,method==='POST'?client:undefined)).s,403,'lecture seule, refus de '+method);
    const seconde = await api(p,'POST',chemin,{...modele,name:'Inscriptions',scope:'rovers:manage'});
    eq(seconde.s,201,'gestion distincte');
    const gestion = seconde.j.key;
    eq((await appel(gestion,etat)).s,403,'portées indépendantes');
    for (const k of [cle,gestion]) {
      for (const url of ['/api/v1/users','/api/v1/receivers/updates',chemin])
        ok([401,403].includes((await appel(k,url)).s),'hors du périmètre : '+url);
    }
    eq((await appel(gestion,comptes,'POST',{...client,request_id:'demande'})).s,403,'décision humaine requise');
    const cree = await appel(gestion,comptes,'POST',client);
    eq(cree.s,201,'création du compte rover');
    const nom = comptes+'/'+cree.j.account.id;
    eq((await appel(gestion,comptes)).s,200,'liste des comptes');
    eq((await appel(gestion,nom,'PATCH',{suspended:true})).s,200,'suspension');
    eq((await appel(gestion,nom,'DELETE')).s,200,'retrait du compte');
    await ouvrir.click();
    const retirer = dialog.locator('.cle-ligne').filter({hasText:modele.name}).getByRole('button');
    await retirer.click();
    await dialog.getByRole('button',{name:'Annuler'}).click();
    eq((await appel(cle,etat)).s,200,'annulation sans effet');
    await ouvrir.click();
    await retirer.click();
    await dialog.getByRole('button',{name:'Retirer',exact:true}).click();
    await dialog.getByText('Clé retirée.',{exact:false}).waitFor();
    eq((await appel(cle,etat)).s,401,'retrait effectif au prochain appel');
    eq((await liste()).j.keys.length,1,'seule la clé choisie a été retirée');
    sql("UPDATE settings SET value=value||jsonb_build_object('expires_at',now()-interval '1 second') WHERE key LIKE 'api-key:%'");
    eq((await appel(gestion,comptes)).s,401,'expiration effective au prochain appel');
    const journal = sql("SELECT json_agg(row_to_json(m)) FROM moderation_log m WHERE action LIKE 'api_key_%'");
    ok(!journal.includes(cle)&&!journal.includes(gestion)&&!journal.includes(JSON.parse(row).hash),'journal sans clé ni empreinte');
    eq(JSON.parse(journal).filter(x=>x.action==='api_key_use'&&x.details.operation==='status').length,2,'les deux lectures sont journalisées');
    eq(violations,[],'aucune erreur de script ni de politique de contenu');
    await ctx.close();
    console.log(n+' vérifications des clés, OK');
  } finally { await nav.close(); }
})().catch(err=>{console.error('ÉCHEC',err.message);process.exitCode=1;});
