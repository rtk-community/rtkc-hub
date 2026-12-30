// SPDX-License-Identifier: AGPL-3.0-or-later
// « Servie par NEAR » dans l'interface Vigie (docs/hub-c/near-bases.md), dans Chromium, contre un FAUX hub
// sur 127.0.0.1 : fiche d'une base (interrupteur, aperçu, « Annuler » 30 s, états), liste (pastilles, filtre,
// actions groupées) et avertissement des comptes NTRIP quand tout le réseau est réservé. Les pages sont les
// vraies ; les réponses de l'API sont fabriquées ici avec la forme des vraies routes (src/routes_near.c).
// Aucune requête ne sort de 127.0.0.1 : toute autre adresse est coupée et comptée comme une faute.
// Usage : node scripts/test-hub-vigie-near.cjs [dossier vigie] [dossier build/gen/vigie] [--captures DOSSIER]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const faux = require('./vigie-bases-faux-hub.cjs');

const libres = process.argv.slice(2).filter((a, i, v) => !a.startsWith('--') && !(i > 0 && v[i - 1] === '--captures'));
const iCap = process.argv.indexOf('--captures');
const CAPTURES = iCap > 0 ? path.resolve(process.argv[iCap + 1]) : null;
const DIR = path.resolve(libres[0] || 'c/rtkc-hub/vigie');
const GEN = path.resolve(libres[1] || 'c/rtkc-hub/build/gen/vigie');
const APERCU = '/api/v1/near/preview', LOT = '/api/v1/bases/bulk';

let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }

// Bases du faux hub : une par état possible dans NEAR.
const D = '2026-12-20T09:00:00Z';
function base(mp, plus) {
  return Object.assign({ mountpoint: mp, identifier: 'Base ' + mp, state: 'active', origin: 'local', lat: 47.2, lon: 0.1, clients_now: 0, owner_id: null, qc_enabled: true, ppp_enabled: true, rtk_enabled: false,
    ginan_enabled: false, vbs_excluded: false, vpn_required: false }, plus);
}
function hubNeuf(role) {
  const h = { role: role || 'admin', ecritures: [], apercus: [], tout: false, suit: true, seuls: 0, recharge: true, refusApercu: null, apercu: {}, retenir: null, attente: true, etats: 0 };
  h.bases = [base('NEUILL', { clients_now: 7 }), base('ANGERS'), base('LASSAY'), base('RETIR', { near: { excluded: true, reason: 'mât remplacé', excluded_at: D, moved_at: null, reserved: false } }),
    base('BOUGE', { near: { excluded: false, reason: null, excluded_at: null, moved_at: D, moved_state: 'moved', reserved: false } }),
    base('BOUGE2', { ppp_enabled: false, near: { excluded: false, reason: null, excluded_at: null, moved_at: D, moved_state: 'unknown', reserved: false } }),
    base('RESERV', { near: { excluded: false, reason: '', excluded_at: null, moved_at: null, reserved: true } }),
    base('AVALID', { state: 'validation' }), base('SANSCTL', { ppp_enabled: false }), base('QUARAN', { state: 'quarantine' }), base('LOIN', { origin: 'remote' })];
  h.reglage = {enabled:true,editable:h.role === "admin",state:"ok",hysteresis_m:500,alert_km:50,
    defaults:{alert_km:50,hysteresis_m:500},choices:{alert_km:[20,50,100],hysteresis_m:[500,1000,2000,5000]},
    hysteresis_adjustable:true,bases:{total:42,offered:39,offered_to_validate:1,outside:{reserved:2,moved:1},moved_mountpoint:"LAVAL"},
    rovers:{connected:74,served:74,median_km:9}};
  h.reserves = ["A","B"];
  h.lues = [];
  h.compte = { id: 7, username: 'client', label: '', enabled: true, status: 'active', all_mounts: false, mounts: ['NEAR', 'NEUILL'], max_sessions: 1, expires_at: null, created_at: D, updated_at: D };
  const trouver = (mp) => h.bases.find((b) => b.mountpoint === mp);
  // Règle du hub (mh_near_appliquer) : un retrait d'office n'est levé que seul, et par la fiche de la base.
  // Motifs réservés au hub (near.h) : la base attend un contrôle.
  const ATTENTES = { 'position donnée par le propriétaire, à confirmer': 'owner_position', 'mise en service automatique, position à contrôler': 'automatic_service' };
  const changer = (b, ex, motif, fiche) => {
    const x = b.near || { excluded: false, moved_at: null, reserved: false }, bouge = x.moved_at && !(fiche && !ex && !x.excluded) ? x.moved_at : null;
    if (ex || bouge || x.reserved) { b.near = { excluded: ex, reason: ex ? motif || null : null, pending: ex && ATTENTES[motif] || null, excluded_at: ex ? D : null, moved_at: bouge, moved_state: bouge ? x.moved_state : null, reserved: x.reserved }; } else { delete b.near; }
  };
  h.repondre = async (methode, p, corps) => {
    const m = /^\/api\/v1\/bases\/([^/]+)$/.exec(p), b = m && trouver(m[1]);
    h.lues.push(p);
    if (p === "/api/v1/near/settings/preview") { h.apercus.push(corps); return {json:{state:"ok",faithful:true,near4:true,rovers:{change:2,unknown:3}}}; }
    if (p === "/api/v1/near") {
      if (methode === "PUT") { h.ecritures.push([methode,p,corps]); Object.assign(h.reglage,corps); }
      return {json:h.reglage};
    }
    if (p === "/api/v1/rover-access" && methode === "PUT") {
      h.ecritures.push([methode,p,corps]); h.reserves = corps.reserved;
      if (typeof corps.reserve_all === "boolean") h.tout = corps.reserve_all;
      return {json:{caster_reloaded:true,reserved:h.reserves,reserve_all:h.tout}};
    }
    if (p === "/api/v1/caster/virtual") {
      return {json:{state:"ok",at:new Date(Date.now() - (h.age || 0)).toISOString(),mountpoints:[{name:"NEAR",type:"near",in_sourcetable:true,rovers:74}],
        mountpoints_total:1,rovers_total:10000,rovers:Array.from({length:10000},(_,i)=>({id:i,mountpoint:"NEAR",served_by:"base",base:"GORRON",user:"client",distance_km:9,switches:1}))}};
    }
    if (p === APERCU) {
      h.apercus.push(corps);
      if (h.retenir) { await h.retenir; }
      if (h.refusApercu) { return { status: h.refusApercu, json: { error: 'trop de demandes', code: 'rate_limited' } }; }
      if (corps.maintenance) {
        return { json: Object.assign({ state: 'ok', cause: null, at: D, calculated_at: '2026-12-20T09:00:02Z',
          direct: 1, fallback: 2, without_base: 3, unknown: 4, max_extra_km: 16.1, longest_km: 18.2,
          position_max_age_s: 30, alert_km: 50, beyond_alert: 0, faithful: true, truncated: false }, h.arret) };
      }
      const k = corps.mountpoints.length, locales = corps.mountpoints.map(trouver).filter((x) => x.origin === 'local');
      const change = locales.filter((x) => !!(x.near && x.near.excluded) !== corps.near_excluded).length;
      return { json: Object.assign({ state: 'ok', cause: null, at: D, selected: k, changed: change, skipped: k - locales.length, still_out: 0, candidates_before: 8, candidates_after: 8 - change,
        rovers: { total: 11, change: 6, without_base: 0, unknown: 1, not_reproduced: 0, beyond_alert: 1, longest_km: 31.4 }, faithful: true, truncated: false, hysteresis_m: 500, alert_km: 30 }, h.apercu) };
    }
    if (methode === 'GET') {
      if (b) { return { json: b }; }
      switch (p) {
        case '/api/v1/near/state': h.etats++; return { json: { caster_pending: h.attente } };
        case '/api/v1/me': return { json: { id: 1, username: 'essai', role: h.role, auth: 'session' } };
        case '/api/v1/branding/name': return { json: { name: 'Hub d\'essai' } };
        case '/api/v1/branding': return { json: { tagline: '' } };
        case '/api/v1/demo/settings': return { json: { enabled: false, active: false } };
        case '/api/v1/overview': return { json: { bases: {}, alerts_open: {}, alerts_unacked: {} } };
        case '/api/v1/bases': return { json: { total: h.bases.length, items: h.bases } };
        case '/api/v1/bases-live': return { json: { caster_up: true, items: h.bases.map((x) => ({ mountpoint: x.mountpoint, live: x.state !== 'quarantine', silent_s: null })) } };
        case '/api/v1/bases-extras': case '/api/v1/bases-motion': return { json: { items: [], thresholds: {} } };
        case '/api/v1/monitoring': case '/api/v1/users': return { json: [] };
        case '/api/v1/rover-accounts': return { json: { accounts: [h.compte], matched: 1, offset: 0, limit: 50, reserve_all: h.tout, near_respects_rights: h.suit, reserved: h.reserves, summary: { total: 1, active: 1, suspended: 0, expired: 0, near_only: h.seuls } } };
        case '/api/v1/rover-accounts/7': return { json: {account:h.compte,log:[]} };
        case '/api/v1/rover-accounts/7/connections': return { json: { items: [] } };
        default: return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
      }
    }
    h.ecritures.push([methode, p, corps]);
    if (h.role === 'viewer' || h.role === 'owner') { return { status: 403, json: { error: 'interdit', code: 'forbidden' } }; }
    const suite = h.recharge ? { caster_reloaded: true } : { caster_reloaded: false, caster_error: 'caster muet' };
    if (methode === 'PATCH' && b) {
      if ('near_excluded' in corps) { changer(b, corps.near_excluded, corps.near_reason, true); return { json: Object.assign({}, b, suite) }; }
      Object.assign(b, corps);
      return { json: h.recharge ? b : Object.assign({}, b, suite) };
    }
    if (methode === 'POST' && p === LOT) {
      const s = corps.mountpoints.map(trouver), v = corps.set.near_excluded, loc = s.filter((x) => x.origin === 'local'), ch = loc.filter((x) => !!(x.near && x.near.excluded) !== v);
      ch.forEach((x) => changer(x, v));
      return { json: Object.assign({ selected: s.length, changed: ch.length, near: { changed: ch.map((x) => x.mountpoint), skipped: s.length - loc.length } }, suite) };
    }
    return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
  };
  return h;
}

(async () => {
  assert.ok(fs.existsSync(path.join(GEN, 'pages.js')), 'liste des pages absente : make build/gen/vigie/pages.js');
  const srv = await faux.demarrer(DIR, GEN);
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [], sorties = [];
  async function ouvrir(h, cible, o) {
    o = o || {};
    const ctx = await nav.newContext({ locale: 'fr-FR', viewport: { width: o.largeur || 1440, height: o.hauteur || 900 }, serviceWorkers: 'block' });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', c.theme || 'dark'); localStorage.setItem('rtkc.daltonien', '0'); localStorage.setItem('rtkc.lang', c.langue || 'fr'); localStorage.setItem('rtkc.animations', 'off');
    }, { theme: o.theme, langue: o.langue });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url()), p = decodeURIComponent(url.pathname);
      if (url.origin !== srv.url) { sorties.push(req.method() + ' ' + req.url()); return r.abort(); }
      if (p.startsWith('/vigie/') || p === '/geo/monde.json') return r.continue();
      const rep = await h.repondre(req.method(), p, req.postData() ? JSON.parse(req.postData()) : null);
      return r.fulfill({ status: rep.status || 200, json: rep.json }).catch(() => {});
    });
    const page = await ctx.newPage();
    if (o.horloge) { await page.clock.install(); }
    page.setDefaultTimeout(8000);
    page.on('pageerror', (e) => erreurs.push(e.message));
    page.on('console', (m) => { if (m.type() === 'error' && !/Failed to load resource/.test(m.text())) erreurs.push('console : ' + m.text()); });
    await page.goto(srv.url + '/vigie/' + cible);
    const bloc = page.locator('[data-lang]:not([hidden])'), l = (s) => bloc.locator(s);
    const texte = async (sel) => (await l(sel).first().innerText()).replace(/\s+/g, ' ').trim();
    const s = { page, bloc, l, texte, near: l('#rg-near'), aide: () => texte('#rg-near-x'), panneau: l('.nr-ap'), enregistrer: l('#nr-ok'), avis: l('[data-nr-avis]'),
      voir: (sel, re) => page.waitForFunction(([q, r]) => { const e = document.querySelector('[data-lang]:not([hidden]) ' + q); return !!e && new RegExp(r).test(e.textContent); }, [sel, re.source]),
      bouton: (nom) => bloc.getByRole('button', { name: nom, exact: true }), pret: () => l('.nr-ap #nr-ok:not([disabled])').waitFor(),
      choisir: async (action, mps) => { for (const mp of mps) { await l('input[data-coche="' + mp + '"]').check(); } await l('#bact').selectOption({ label: action }); },
      actif: () => page.evaluate(() => (document.activeElement ? document.activeElement.id : '')), deborde: () => page.evaluate(() => document.documentElement.scrollWidth - window.innerWidth),
      capture: async (nom, sel) => { if (CAPTURES) { await l(sel).first().scrollIntoViewIfNeeded(); await page.waitForTimeout(250); await page.screenshot({ path: path.join(CAPTURES, nom + '.png'), fullPage: true }); } }, fermer: () => ctx.close() };
    await l(o.attendre || '#rg-near').first().waitFor();
    return s;
  }
  const fiche = (h, mp, o) => ouvrir(h, 'base.html#' + mp + '/acces', o);
  const liste = (h, o) => ouvrir(h, 'bases.html', Object.assign({ attendre: '.nr-et' }, o));

  try {
    if (CAPTURES) { fs.mkdirSync(CAPTURES, { recursive: true }); }
    {
      const h = hubNeuf();
      h.reglage.alert_km_saved = false;
      const s = await ouvrir(h,"moteurs.html",{attendre:"#sw-near"});
      await s.l("#avance-near summary").click();
      await s.l('[data-cle="alert_km"][value="50"]').click();
      await s.l('[data-near="save"]:enabled').click();
      await s.l('[data-near="save"]').waitFor({state:"detached"});
      eq(h.ecritures,[["PUT","/api/v1/near",{alert_km:50}]],"la valeur de repli peut être enregistrée telle quelle");
      await s.fermer();
    }
    for (const [langue,dit] of [["fr","3 en attente : position à contrôler"],["en","3 waiting: position to be checked"]]) {
      const h = hubNeuf();
      h.reglage.bases.total += 3; h.reglage.bases.outside.pending = 3;
      const s = await ouvrir(h,"moteurs.html",{langue,attendre:"#sw-near"});
      ok((await s.texte("main")).includes(dit),"bases hors de NEAR : " + dit);
      await s.fermer();
    }
    for (const langue of ["fr","en"]) for (const theme of ["light","dark"]) for (const largeur of [1440,390]) {
      const o = {langue,theme,largeur,hauteur:largeur===390?844:970};
      const h = hubNeuf(), s = await ouvrir(h,"moteurs.html",{...o,attendre:"#sw-near"});
      eq(h.lues.filter(p=>/virtual|engines/.test(p)),[],"volets chargés à la demande");
      ok(await s.deborde()<=0,"NEAR sans débordement " + largeur);
      await s.l("#avance-near summary").focus();
      await s.page.keyboard.press("Enter");
      await s.l('[data-cle="hysteresis_m"][value="2000"]').waitFor();
      await s.capture("near-"+langue+"-"+theme+"-"+largeur,"main");
      await s.l('[data-cle="hysteresis_m"][value="2000"]').click();
      await s.l('[data-near="save"]:enabled').waitFor();
      const retour=await s.l("main").innerText();
      ok(retour.includes("NEAR4") && retour.includes(langue==="fr"?"3 rovers : effet inconnu":"3 rovers: unknown effect"),"effet incomplet et NEAR4");
      eq(h.apercus,[{hysteresis_m:2000}],"aperçu avant l'écriture");
      await s.l('[data-near="cancel"]').click();
      await s.l("#sw-near").click();
      await s.l('[data-near="cancel"]:enabled').click();
      eq(h.ecritures,[],"aucune écriture après annulation");
      ok((await s.l('main').innerText()).includes(langue === 'fr' ? 'zone couverte' : 'coverage area'),
         'effet du seuil dans l’application Rover');
      await s.l('[data-cle="alert_km"][value="20"]').click();
      await s.l('[data-near="save"]').click();
      await s.l('[data-near="save"]').waitFor({state:"detached"});
      eq(h.ecritures,[["PUT","/api/v1/near",{alert_km:20}]],"seule la distance change");
      if (largeur===1440 && langue==="fr" && theme==="light") {
        await s.l("#rovers-near summary").click();
        await s.l("#near-suite").waitFor();
        eq(await s.l("#rovers-near table").last().locator("tbody tr").count(),50,"10 000 rovers, première page");
        await s.l("#near-suite").click();
        eq(await s.l("#rovers-near table").last().locator("tbody tr").count(),100,"50 suivants");
      }
      await s.fermer();
      h.tout=true; h.suit=false;
      const interdit=await ouvrir(h,"rovers-comptes.html?compte=7",{...o,attendre:"#rc-fiche"});
      eq(await interdit.l("[data-copie]").count(),0,"base réservée hors liste, copie absente");
      ok((await interdit.l("#rc-fiche").innerText()).includes(langue==="fr"?"Ajoutez d’abord GORRON":"First add GORRON"),"droit requis indiqué");
      await interdit.fermer();
      h.compte.mounts.push("GORRON");
      const a=await ouvrir(h,"rovers-comptes.html?compte=7",{...o,attendre:"#rc-fiche"});
      ok(await a.deborde()<=0,"fiche sans débordement " + largeur);
      eq(await a.l("[data-copie]").count(),1,"une seule base distincte");
      eq(await a.l("#rcf-bases").inputValue(),"NEUILL, GORRON","NEAR séparé des noms");
      await a.capture("compte-"+langue+"-"+theme+"-"+largeur,"main");
      if (largeur===1440 && langue==="fr" && theme==="light") {
        await a.page.evaluate(() => {
          Object.defineProperty(navigator,"clipboard",{value:undefined});
          document.execCommand = () => false;
        });
        await a.l("[data-copie]").click();
        eq(await a.l('[aria-label="À copier"]').inputValue(),"GORRON","copie sans presse-papiers");
        await a.l("#rcf-permis").uncheck();
        await a.l("#rcf-bases").fill("NEAR4, NEAR");
        await a.page.keyboard.press("Tab");
        ok(await a.l("#rcf-permis").isChecked(),"NEAR saisi allume le droit");
        eq(await a.l("#rcf-bases").inputValue(),"NEAR4","NEAR4 reste distinct");
      }
      await a.fermer();
    }
    for (const role of ["operator","viewer"]) {
      const h=hubNeuf(role);
      h.reglage.state="unknown"; h.reglage.bases=null; h.reglage.rovers=null; h.reglage.pending=true;
      const s=await ouvrir(h,"moteurs.html",{attendre:"#sw-near"});
      ok(await s.l("#sw-near").isDisabled(),"lecture seule");
      eq(await s.l(".ch3 b").allTextContents(),["—","—","—"],"relevé absent");
      ok((await s.texte("main")).includes("pas encore appliqué"),"attente visible");
      await s.fermer();
    }
    {
      const h=hubNeuf(), s=await ouvrir(h,"rovers-comptes.html",{attendre:"#rc-near"});
      h.reserves.push("C");
      await s.l("#rc-near").click();
      await s.page.getByRole("button",{name:"Réserver NEAR",exact:true}).click();
      await s.voir("main",/n’a plus NEAR/);
      eq(h.reserves,["A","B","C","NEAR"],"la relecture conserve les autres noms");
      await s.l("#rc-reserves").fill("A, B, C, D");
      await s.l('[data-rc="acces"]').click();
      await s.voir("main",/4 bases réservées/);
      eq(h.reserves,["A","B","C","D","NEAR"],"les bases n’effacent pas le droit NEAR");
      await s.l("#rc-near").click();
      await s.l("#rc-near:not(:checked)").waitFor();
      await s.voir("main",/Tout rover peut utiliser NEAR/);
      eq(h.reserves,["A","B","C","D"],"désactiver conserve les noms");
      const cinqCents = Array.from({length:500},(_,i)=>"B"+i);
      h.reserves=cinqCents;
      await s.l("#rc-near").click();
      await s.page.getByRole("button",{name:"Réserver NEAR",exact:true}).click();
      await s.voir("main",/500 noms au maximum/);
      eq(h.reserves,cinqCents,"aucun nom perdu au plafond");
      await s.fermer();
    }
    {
      const h=hubNeuf(); h.age=31000;
      const s=await ouvrir(h,"rovers-comptes.html?compte=7",{attendre:"#rc-fiche"});
      await s.voir("main",/Base servie inconnue pour le moment/);
      eq(await s.l("[data-copie]").count(),0,"base périmée non proposée");
      await s.fermer();
    }
    for (const langue of ['fr', 'en']) {
      const h = hubNeuf('operator'), s = await fiche(h, 'NEUILL', { langue, largeur: langue === 'fr' ? 390 : 1440 });
      eq(h.apercus, [], 'maintenance : calcul uniquement sur demande');
      await s.l('#sim-arret').click();
      await s.voir('#impact-arret', /RTK/);
      eq(h.apercus, [{ mountpoints: ['NEUILL'], near_excluded: true, single: true, maintenance: true }], 'simulation de la seule base ouverte');
      eq(await s.l('#impact-arret .kpi').allTextContents(), ['1', '2', '3', '4'], 'quatre groupes distincts');
      const texte = await s.texte('#impact-arret');
      ok(texte.includes(langue === 'fr' ? '+16,1 km' : '+16.1 km') && texte.includes('30 s') && texte.includes('2 s') &&
        texte.includes(langue === 'fr' ? 'NEAR sans solution' : 'NEAR without fallback'), 'distance supplémentaire, ancienneté et langue');
      ok((await s.deborde()) <= 1, 'simulation lisible sans défilement horizontal');
      h.arret = { state: 'unknown', cause: 'stale', fallback: null, without_base: null, max_extra_km: null, unknown: 9 };
      await s.l('#sim-arret').click();
      await s.voir('#impact-arret', /trop vieux|too old/);
      eq(await s.l('#impact-arret .kpi').allTextContents(), ['1', '—', '—', '9'], 'relevé périmé : inconnu distinct de zéro');
      h.arret = { calculated_at: '2026-12-20T09:00:29.800Z' };
      await s.l('#sim-arret').click();
      await s.voir('#impact-arret', /Prévision périmée|estimate has expired/);
      eq(await s.l('#impact-arret .kpi').count(), 0, 'résultats expirés masqués');
      eq(h.apercus.length, 3, 'aucun recalcul automatique');
      ok(await s.near.isChecked() && !h.ecritures.length, 'aucune bascule ni écriture');
      await s.fermer();
    }
    {
      const s = await fiche(hubNeuf('viewer'), 'NEUILL');
      eq(await s.l('#sim-arret').count(), 0, 'simulation réservée aux opérateurs');
      await s.fermer();
    }
    { // 1. fiche : retirer, avec aperçu avant d'enregistrer
      const h = hubNeuf(); let lacher; h.retenir = new Promise((f) => { lacher = f; });
      const s = await fiche(h, 'NEUILL');
      eq([await s.near.isChecked(), await s.near.getAttribute('role'), await s.near.getAttribute('aria-label'), await s.aide()], [true, 'switch', 'Servie par NEAR', 'donnée aux rovers proches'], 'fiche : interrupteur « Servie par NEAR » allumé');
      eq([await s.l('#rg-vbs').isChecked(), await s.l('#rg-vbs').getAttribute('aria-label')], [true, 'Utilisée par le VBS'], '« Utilisée par le VBS » dans le même sens : allumé = utilisée');
      ok(/Verdana/.test(await s.l('#rg-near-x').evaluate((e) => getComputedStyle(e).fontFamily)), 'texte en Verdana');
      await s.near.focus(); await s.page.keyboard.press('Space');
      await s.panneau.waitFor();
      ok(/Calcul de l’aperçu/.test(await s.texte('.nr-ap')) && await s.enregistrer.isDisabled(), 'clavier (Espace) : l\'aperçu s\'ouvre, on n\'enregistre pas avant lui');
      lacher(); h.retenir = null; await s.pret();
      eq([h.ecritures, h.apercus], [[], [{ mountpoints: ['NEUILL'], near_excluded: true, single: true }]], 'aperçu demandé, rien d\'enregistré');
      const t = await s.texte('.nr-ap');
      ok(t.includes('Si vous enregistrez') && /6 rovers changeront de base/.test(t) && /31 km la plus longue distance ensuite/.test(t) && /1 rover à plus de 30 km de sa base/.test(t) && /1 rover : effet inconnu/.test(t), 'aperçu : nombres du hub, effet inconnu dit (« ' + t + ' »)');
      ok(t.includes('Un rover au travail peut perdre son fixe un instant, et sa position peut sauter. NEUILL continue d’émettre : on peut encore la demander par son nom.'), 'risque de saut de position écrit');
      await s.capture('fiche-apercu-1440-sombre', '.nr-ap');
      await s.l('#nr-motif').fill('déplacée <b> samedi'); await s.page.keyboard.press('Escape');
      await s.panneau.waitFor({ state: 'detached' });
      eq([h.ecritures, await s.near.isChecked(), await s.actif()], [[], true, 'rg-near'], 'Échap : rien d\'enregistré, interrupteur revenu, focus rendu');
      await s.near.click(); await s.pret(); await s.l('#nr-motif').fill('  mât <b> samedi ');
      await s.page.evaluate(() => window.Vigie.rafraichir()); await s.page.waitForTimeout(300);
      eq(await s.l('#nr-motif').inputValue(), '  mât <b> samedi ', 'relecture de la page : motif et panneau gardés');
      await s.enregistrer.click(); await s.avis.waitFor();
      eq(h.ecritures, [['PATCH', '/api/v1/bases/NEUILL', { near_excluded: true, near_reason: 'mât <b> samedi' }]], '« Retirer de NEAR » : une écriture, motif sans espaces autour');
      await s.voir('#rg-near-x', /mât <b> samedi/);
      ok(/^Retirée de NEAR le 20 décembre 2026 · motif : mât <b> samedi$/.test(await s.aide()) && !(await s.near.isChecked()), 'retirée : date et motif, montré comme du texte');
      ok((await s.texte('[data-nr-avis]')).startsWith('NEUILL retirée de NEAR.'), 'confirmation écrite');
      await s.capture('fiche-annuler-1440-sombre', '[data-nr-avis]');
      await s.l('#nr-defaire').focus(); await s.page.keyboard.press('Enter');
      await s.voir('[data-nr-avis]', /Changement annulé/);
      eq(await s.actif(), 'rg-near', 'annuler au clavier : le focus revient à l\'interrupteur');
      eq(h.ecritures[1], ['PATCH', '/api/v1/bases/NEUILL', { near_excluded: false }], '« Annuler ce changement » : la base revient');
      ok(await s.near.isChecked() && await s.l('#nr-defaire').count() === 0, 'et l\'interrupteur est rallumé');
      await s.l('#rg-vbs').click(); await s.page.locator('#vb-annonce').waitFor();
      eq([h.ecritures[2], (await s.page.locator('#vb-annonce').innerText()).trim()], [['PATCH', '/api/v1/bases/NEUILL', { vbs_excluded: true }], 'Utilisée par le VBS : non.'], 'VBS éteint : vbs_excluded = true');
      await s.fermer();
    }
    { // 2. « Annuler » : 30 s, pas plus ; motif d'avant rendu
      const h = hubNeuf(), s = await fiche(h, 'RETIR', { horloge: true });
      eq([await s.near.isChecked(), await s.aide()], [false, 'Retirée de NEAR le 20 décembre 2026 · motif : mât remplacé'], 'base retirée : date et motif');
      await s.near.click(); await s.pret();
      ok(await s.l('#nr-motif').count() === 0 && /Des rovers proches peuvent passer sur cette base/.test(await s.texte('.nr-ap')), 'remettre : pas de motif demandé, effet dit');
      await s.enregistrer.click(); await s.l('#nr-defaire').waitFor();
      await s.page.clock.runFor(28000); ok(await s.l('#nr-defaire').count() === 1, '« Annuler » encore là après 28 s');
      await s.page.clock.runFor(3000); ok(await s.avis.count() === 0, 'parti après 30 s');
      await s.near.click(); await s.pret(); await s.enregistrer.click(); await s.l('#nr-defaire').waitFor();
      await s.fermer();
      const h2 = hubNeuf(), s2 = await fiche(h2, 'RETIR');
      await s2.near.click(); await s2.pret(); await s2.enregistrer.click(); await s2.l('#nr-defaire').click();
      await s2.voir('#rg-near-x', /mât remplacé/);
      eq(h2.ecritures[1][2], { near_excluded: true, near_reason: 'mât remplacé' }, 'annuler une remise : motif d\'avant rendu');
      await s2.fermer();
    }
    { // 3. chaque état, et l'interrupteur gris quand il ne pourrait rien changer
      for (const [mp, gris, allume, phrase, etat] of [['BOUGE', false, false, /Antenne déplacée : retirée d’office le 20 décembre 2026\. Le hub la juge encore déplacée\. Elle revient seule après une heure de position stable ; remise à la main, elle ressort/],
        ['BOUGE', false, false, /Position redevenue stable : elle revient seule/, 'stable'], ['BOUGE', false, false, /Position non contrôlée pour l’instant : elle ne reviendra pas seule/, 'unknown'], ['BOUGE2', false, false, /elle ne reviendra pas seule/],
        ['RESERV', true, false, /Réservée aux comptes : NEAR ne la donne pas\. Voir l’accès/], ['AVALID', false, true, /Base à valider : NEAR la donne déjà\. Sa position n’est pas surveillée tant qu’elle est à valider/], ['SANSCTL', false, true, /Position non contrôlée/],
        ['QUARAN', true, false, /coupée pour tout le monde/], ['LOIN', true, false, /NEAR ne donne que les bases locales/]]) {
        const h = hubNeuf();
        if (etat) { h.bases.find((b) => b.mountpoint === mp).near.moved_state = etat; }
        const s = await fiche(h, mp), t = await s.aide();
        ok(phrase.test(t), mp + ' : « ' + t + ' »');
        eq([await s.near.isDisabled(), await s.near.isChecked()], [gris, allume], mp + ' : interrupteur ' + (gris ? 'gris' : 'actif') + ', ' + (allume ? 'allumé' : 'éteint'));
        await s.fermer();
      }
      { // base jugée encore déplacée : on peut la remettre, l'écran dit qu'elle ressortira ; annuler dit ce qu'il fait
        const h = hubNeuf(), s = await fiche(h, 'BOUGE');
        await s.near.click(); await s.pret();
        eq(h.apercus, [{ mountpoints: ['BOUGE'], near_excluded: false, single: true }], 'base déplacée : aperçu d\'une base seule');
        ok(/elle ressortirait en une minute environ/.test(await s.texte('.nr-ap')) && !/Elle resterait écartée/.test(await s.texte('.nr-ap')), 'base déplacée : l\'aperçu dit qu\'elle ressortirait');
        await s.capture('fiche-remettre-1440-sombre', '.nr-ap');
        await s.enregistrer.click(); await s.l('#nr-defaire').waitFor();
        ok((await s.texte('[data-nr-avis]')).startsWith('BOUGE servie par NEAR.') && await s.near.isChecked(), 'remise : servie');
        await s.l('#nr-defaire').click(); await s.voir('[data-nr-avis]', /Changement annulé\. BOUGE de nouveau hors de NEAR, retirée cette fois par l’équipe : elle ne reviendra pas seule\./);
        eq(h.ecritures[1][2], { near_excluded: true, near_reason: '' }, 'annuler une remise d\'office : retrait d\'équipe, et c\'est dit');
        await s.fermer();
      }
      { // retirée par l'équipe ET déplacée : seul le retrait de l'équipe est levé
        const h = hubNeuf(); h.bases.find((b) => b.mountpoint === 'BOUGE').near = { excluded: true, reason: 'mât', excluded_at: D, moved_at: D, moved_state: 'moved', reserved: false };
        h.apercu = { still_out: 1 };
        const s = await fiche(h, 'BOUGE');
        ok(/^Retirée de NEAR le .* motif : mât Le hub juge aussi son antenne déplacée\.$/.test(await s.aide()), 'retirée et déplacée : les deux sont dits');
        await s.near.click(); await s.pret(); ok(/Elle resterait écartée pour l’instant/.test(await s.texte('.nr-ap')), 'aperçu : elle resterait écartée');
        await s.enregistrer.click(); await s.avis.waitFor();
        ok(/^Retrait de BOUGE levé, mais NEAR ne la donne toujours pas/.test(await s.texte('[data-nr-avis]')) && !(await s.near.isChecked()), 'enregistré : pas annoncée servie');
        await s.fermer();
      }
      { // position donnée par le propriétaire, pas encore confirmée : dite dans les deux langues, et l'équipe la fait entrer d'un clic
        const hubAttente = (role) => {
          const h = hubNeuf(role);
          h.bases.push(base('ATTEND', { near: { excluded: true, reason: 'position donnée par le propriétaire, à confirmer', pending: 'owner_position', excluded_at: D, moved_at: null, reserved: false } }));
          return h;
        };
        for (const [langue, etat, suite, puce, refus] of [['fr', 'Pas encore dans NEAR : position à contrôler.', /message 1005 ou 1006.*à 500 m près.*un opérateur peut la faire entrer/, 'position à contrôler', 'Le hub a refusé : position à 600 km'],
          ['en', 'Not in NEAR yet: position to be checked.', /message 1005 or 1006.*within 500 m.*an operator can let it in/, 'position to check', 'The hub refused: this position is more than 500 m from the one the base sends']]) {
          const h = hubAttente(), s = await fiche(h, 'ATTEND', { langue }), t = await s.aide();
          ok(t.startsWith(etat) && suite.test(t) && !/position donnée par le propriétaire, à confirmer/.test(t), 'position à confirmer, ' + langue + ' : « ' + t + ' »');
          eq([await s.near.isDisabled(), await s.near.isChecked()], [false, false], 'ATTEND : interrupteur éteint, actif pour l\'équipe');
          ok((await s.page.evaluate((l) => VB.refus({ code: 'position_far', message: 'position à 600 km' }, l), langue)).startsWith(refus), 'position refusée : raison dite en ' + langue);
          await s.capture('fiche-attente-' + langue, '#rg-near');
          await s.near.click(); await s.pret(); await s.enregistrer.click(); await s.l('#nr-defaire').waitFor();
          eq([h.ecritures, await s.near.isChecked()], [[['PATCH', '/api/v1/bases/ATTEND', { near_excluded: false }]], true], 'un clic de l\'équipe la fait entrer dans NEAR');
          await s.l('#nr-defaire').click(); await s.voir('[data-nr-avis]', langue === 'fr' ? /Changement annulé/ : /Change undone/);
          eq(h.ecritures[1][2], { near_excluded: true, near_reason: 'position donnée par le propriétaire, à confirmer' }, 'annuler : elle attend de nouveau');
          await s.fermer();
          const li = await liste(hubAttente(), { langue });
          ok((await li.texte('main')).includes(puce), 'liste : pastille « ' + puce + ' »');
          await li.l('#b-filtres > summary').click();
          await li.bloc.locator('main a[href="#"]', { hasText: langue === 'fr' ? 'Position à contrôler' : 'Position to check' }).first().click();
          eq(await li.l('input[data-coche]').evaluateAll((e) => e.map((x) => x.getAttribute('data-coche'))), ['ATTEND'], 'liste : filtre de ces bases');
          await li.fermer();
        }
        { // mise en service automatique : la raison, puis un seul clic, sans aperçu ; refusé par le hub, c'est dit
          const etat = { excluded: true, reason: 'mise en service automatique, position à contrôler', pending: 'automatic_service', excluded_at: D, moved_at: null, reserved: false };
          // Référence à 100 m puis à 2 km de la position publiée (47,2 ; 0,1), à 150 m de hauteur (tools/liaison_observation.py, ecef).
          const PRES = { ref_x: 4341421.9, ref_y: 7577.2, ref_z: 4657078.3 }, A_2_KM = { ref_x: 4340027.8, ref_y: 7574.8, ref_z: 4658368.8 };
          for (const [langue, dit, suivi, bouton, loin] of [['fr', /^Pas encore dans NEAR : position à contrôler\..*demander par son nom\. .*après une heure de position stable, à 500 m au plus de sa référence/, 'Suivi PPP et contrôle RTK éteints', 'Position contrôlée : faire entrer dans NEAR', 'Elle est publiée à 2,0 km de sa référence'],
            ['en', /^Not in NEAR yet: position to be checked\..*requested by name\. .*after one hour of stable position, within 500 m of its reference/, 'PPP tracking and RTK check off', 'Position checked: let it into NEAR', 'It is published 2.0 km from its reference']]) {
            const h = hubNeuf();
            h.bases.push(base('AUTO', { near: { ...etat }, ppp_enabled: false, rtk_enabled: false, ...PRES }), base('SUIVIE', { near: { ...etat }, ppp_enabled: true, ...A_2_KM }));
            const s = await fiche(h, 'AUTO', { langue }), t = await s.aide();
            ok(dit.test(t) && t.includes(suivi) && !/ est publiée| is published/.test(t), 'mise en service automatique, ' + langue + ' : « ' + t + ' »');
            const b = s.bloc.getByRole('button', { name: bouton, exact: true });
            await s.capture('fiche-controle-' + langue, '#rg-near');
            await b.click(); await s.l('#nr-defaire').waitFor();
            eq([h.ecritures, await s.near.isChecked(), await b.count()], [[['PATCH', '/api/v1/bases/AUTO', { near_excluded: false }]], true, 0], 'un seul clic : elle est dans NEAR');
            await s.l('#nr-defaire').click(); await b.waitFor();
            eq(h.ecritures[1][2], { near_excluded: true, near_reason: etat.reason }, 'annuler : elle attend de nouveau');
            await s.fermer();
            const v = await fiche(h, 'SUIVIE', { langue });
            ok(!(await v.aide()).includes(suivi), 'suivi PPP allumé : rien à allumer');
            ok((await v.aide()).includes(loin), 'publiée trop loin de sa référence : écart dit, ' + langue + ' : « ' + loin + ' »');
            await v.capture('fiche-loin-' + langue, '#rg-near');
            await v.fermer();
          }
          // Antenne aussi jugée déplacée : un clic ne la ferait pas entrer. Pas de bouton qui le promet, et les deux retraits sont dits.
          for (const [langue, dit, reste] of [['fr', /^Pas encore dans NEAR.*Le hub juge aussi son antenne déplacée\. .*lève d’abord l’attente, puis ce retrait\.$/, /^Retrait de BOUGEE levé, mais NEAR ne la donne toujours pas/],
            ['en', /^Not in NEAR yet.*also considers its antenna moved\. .*first ends the wait, then this removal\.$/, /^Removal of BOUGEE lifted, but NEAR still does not give it/]]) {
            const h = hubNeuf(); h.bases.push(base('BOUGEE', { near: { ...etat, moved_at: D, moved_state: 'moved' }, ppp_enabled: true }));
            h.apercu = { still_out: 1 };
            const s = await fiche(h, 'BOUGEE', { langue }), t = await s.aide();
            eq([dit.test(t), await s.l('[data-nr-entrer]').count(), await s.near.isDisabled()], [true, 0, false], 'en attente et déplacée, ' + langue + ' : « ' + t + ' »');
            await s.capture('fiche-attente-deplacee-' + langue, '#rg-near');
            await s.near.click(); await s.pret(); await s.enregistrer.click(); await s.avis.waitFor();
            ok(reste.test(await s.texte('[data-nr-avis]')) && !(await s.near.isChecked()), 'attente levée : pas annoncée servie');
            await s.fermer();
          }
        }
        const p = await fiche(hubAttente('owner'), 'ATTEND');
        eq(await p.l('[data-nr-entrer]').count(), 0, 'propriétaire : pas de bouton');
        ok((await p.aide()).startsWith('Pas encore dans NEAR') && await p.near.isDisabled(), 'propriétaire : la raison est dite, rien à changer');
        await p.fermer();
      }
      { // réservée et retirée : les deux sont dits, et les filtres la comptent
        const h = hubNeuf(); h.bases.find((b) => b.mountpoint === 'RESERV').near = { excluded: true, reason: 'mât', excluded_at: D, moved_at: D, moved_state: 'unknown', reserved: true };
        const s = await fiche(h, 'RESERV');
        ok(/Réservée aux comptes.*Aussi retirée de NEAR le 20 décembre 2026 · motif : mât\. Le hub juge aussi son antenne déplacée\./.test(await s.aide()) && await s.near.isDisabled(), 'réservée et retirée : les deux sont dits');
        await s.capture('fiche-reservee-1440-sombre', '#rg-near');
        await s.fermer();
        const li = await liste(h), puce = (nom) => li.bloc.locator('main a[href="#"]', { hasText: nom }).first(), vues = () => li.l('input[data-coche]').evaluateAll((e) => e.map((x) => x.getAttribute('data-coche')).sort());
        await li.l('#b-filtres > summary').click();
        await puce('Retirées de NEAR').click(); eq(await vues(), ['RESERV', 'RETIR'], 'filtre « Retirées » : la réservée y est aussi');
        await puce('Antenne déplacée').click(); eq(await vues(), ['BOUGE', 'BOUGE2', 'RESERV'], 'filtre « Antenne déplacée » : idem');
        await puce('Réservées').click(); eq(await vues(), ['RESERV'], 'filtre « Réservées »');
        await li.fermer();
      }
      for (const role of ['owner', 'viewer']) {
        const h = hubNeuf(role), s = await fiche(h, 'RETIR');
        ok(await s.near.isDisabled() && await s.l('#rg-vbs').isDisabled() && /motif : mât remplacé/.test(await s.aide()) && /sans pouvoir les changer/.test(await s.texte('main')), 'compte ' + role + ' : état et motif lus, rien à changer');
        await s.fermer();
        const r = await fiche(h, 'RESERV');
        eq(await r.l('#rg-near-x a').count(), 0, 'compte ' + role + ' : pas de lien vers les comptes');
        await r.fermer();
        eq([h.ecritures, h.apercus], [[], []], 'compte ' + role + ' : aucune écriture, aucun aperçu');
      }
    }
    { // 4. aperçu inconnu, refusé, prudent ; NEAR vidé ; caster pas à jour ; refus du hub
      const h = hubNeuf();
      h.apercu = { state: 'unknown', cause: 'caster', rovers: null, faithful: null, candidates_before: null, candidates_after: null };
      const s = await fiche(h, 'NEUILL');
      await s.near.click(); await s.pret();
      let t = await s.texte('.nr-ap');
      ok(/Effet inconnu : le caster ne répond pas\./.test(t) && await s.l('.nr-faits').count() === 0 && !/ 0 /.test(t), 'aperçu inconnu : dit, aucun zéro inventé, on peut enregistrer');
      h.apercu.cause = 'pending'; await s.bouton('Réessayer l’aperçu').click(); await s.voir('.nr-ap', /n’a pas encore repris le dernier changement/);
      ok(await s.l('.nr-faits').count() === 0, 'aperçu trop tôt après un changement : inconnu, dit');
      h.apercu = { rovers: { total: 3, change: 0, without_base: 0, unknown: 3, not_reproduced: 0, beyond_alert: 0, longest_km: null } };
      await s.bouton('Réessayer l’aperçu').click(); await s.l('.nr-faits').waitFor();
      eq(await s.l('.nr-faits li').evaluateAll((e) => e.map((x) => x.textContent)), ['3 rovers : effet inconnu'], 'tous inconnus : « 0 rover changera » n\'est pas écrit');
      await s.l('#nr-annuler').click(); h.apercu.rovers.total = 5; await s.near.click(); await s.pret();
      eq(await s.l('.nr-faits li').evaluateAll((e) => e.map((x) => x.textContent)), ['2 rovers gardent leur base', '3 rovers : effet inconnu'], 'en partie inconnus : seuls les sûrs sont comptés');
      await s.l('#nr-annuler').click(); await s.near.click(); await s.pret(); h.apercu = { state: 'unknown', cause: 'caster', rovers: null }; await s.l('#nr-annuler').click(); await s.near.click(); await s.bouton('Réessayer l’aperçu').waitFor();
      h.refusApercu = 429; await s.bouton('Réessayer l’aperçu').click(); await s.voir('.nr-ap', /Aperçu indisponible/);
      ok(!(await s.enregistrer.isDisabled()), 'aperçu refusé (429) : dit, on peut enregistrer');
      h.refusApercu = null; h.apercu = { faithful: false, truncated: true }; await s.bouton('Réessayer l’aperçu').click(); await s.l('.nr-faits').waitFor();
      t = await s.texte('.nr-ap');
      ok(/lisez ces nombres avec prudence/.test(t) && /Relevé du caster incomplet/.test(t), 'nombres à lire avec prudence : dit');
      await s.l('#nr-annuler').click();
      h.apercu = { candidates_before: 1, candidates_after: 0, rovers: { total: 2, change: 2, without_base: 2, unknown: 0, not_reproduced: 0, beyond_alert: 0, longest_km: null } };
      await s.near.click(); await s.l('#nr-compris').waitFor();
      t = await s.texte('.nr-ap');
      ok(/2 rovers sans autre base/.test(t) && !/distance/.test(t) && /NEAR n’aura plus aucune base connectée/.test(t) && await s.enregistrer.isDisabled(), 'dernière base : avertissement, bouton bloqué');
      await s.l('#nr-compris').check(); await s.pret();
      h.recharge = false; await s.enregistrer.click(); await s.avis.waitFor();
      ok(/Enregistré, pas encore appliqué : .*réessaie chaque minute\. \(caster muet\)/.test(await s.texte('[data-nr-avis]')), 'case cochée : enregistré ; « pas encore appliqué » dit');
      await s.l('#rg-vbs').click(); await s.page.waitForFunction(() => /Utilisée par le VBS : non\. Pas encore appliqué/.test((document.getElementById('vb-annonce') || {}).textContent || ''));
      ok(true, 'un autre réglage enregistré mais pas appliqué : dit aussi');
      await s.page.evaluate(() => { location.hash = '#ANGERS/acces'; });
      await s.voir('h1', /ANGERS/);
      ok(await s.avis.count() === 0, 'autre base : l\'avis de la première ne suit pas');
      h.repondreAvant = h.repondre; h.repondre = async (m, p, c) => (m === 'PATCH' ? { status: 409, json: { error: 'base archivée entre-temps', code: 'conflict' } } : h.repondreAvant(m, p, c));
      h.apercu = {}; await s.near.click(); await s.pret(); await s.enregistrer.click();
      await s.voir('.nr-ap', /entre-temps/);
      ok(!(await s.enregistrer.isDisabled()), 'refus du hub : raison montrée dans le panneau, on peut réessayer');
      await s.fermer();
    }
    { // 4 bis. « pas encore appliqué » : reste après 30 s, s'efface quand le caster a repris sa table
      for (const lot of [false, true]) {
        const h = hubNeuf(); h.recharge = false;
        const s = lot ? await liste(h, { horloge: true }) : await fiche(h, 'NEUILL', { horloge: true }), ou = lot ? 'lot : ' : 'fiche : ';
        if (lot) { await s.choisir('retirer de NEAR', ['NEUILL', 'ANGERS']); } else { await s.near.click(); }
        await s.pret(); await s.enregistrer.click(); await s.l('#nr-defaire').waitFor(); await s.l('#nr-defaire').focus();
        await s.page.clock.runFor(31000); await s.page.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) #nr-defaire'));
        ok(/pas encore appliqué/.test(await s.texte('[data-nr-avis]')) && h.etats >= 1, ou + 'caster toujours muet : l\'avis reste, sans « Annuler »');
        eq(await s.actif(), lot ? 'bact' : 'rg-near', ou + '« Annuler » parti sous le clavier : focus rendu');
        h.attente = false;
        for (let i = 0; i < 4 && !/Appliqué depuis/.test(await s.texte('[data-nr-avis]')); i++) { await s.page.clock.runFor(15000); await s.page.waitForTimeout(200); }
        const a = await s.texte('[data-nr-avis]');
        ok(/Appliqué depuis : le caster a repris sa table\./.test(a) && !/pas encore/.test(a), ou + 'table reprise : dit (« ' + a + ' »)');
        const k = h.etats; await s.page.clock.runFor(31000); await s.page.waitForTimeout(200);
        eq([await s.avis.count(), h.etats], [0, k], ou + 'puis l\'avis s\'en va, et plus rien n\'est demandé');
        await s.fermer();
      }
    }
    { // 5. liste : pastilles, filtre, retirer en lot, annuler
      const h = hubNeuf(), s = await liste(h);
      const rang = (mp) => s.l('tr:has(a[href="base.html#' + mp + '"])').first();
      eq(await Promise.all(['NEUILL', 'RETIR', 'BOUGE', 'RESERV', 'AVALID', 'LOIN', 'QUARAN'].map(async (mp) => (await rang(mp).locator('td').nth(6).innerText()).trim())),
        ['par NEAR', 'retirée de NEAR', 'antenne déplacée', 'réservée', 'par NEAR', '—', '—'], 'liste : une pastille par base ; à valider reste donnée, distante et quarantaine sans pastille');
      const puce = (nom) => s.bloc.locator('main a[href="#"]', { hasText: nom }).first();
      await s.l('#b-filtres > summary').click();
      await puce('Retirées de NEAR').click();
      eq(await s.l('input[data-coche]').evaluateAll((e) => e.map((x) => x.getAttribute('data-coche'))), ['RETIR'], 'filtre « Retirées de NEAR »');
      await s.bloc.locator('main a[href="#"]', { hasText: 'Servies par NEAR' }).first().click();
      eq((await s.l('input[data-coche]').count()), 5, 'filtre « Servies par NEAR » : cinq bases, « à valider » comprise');
      await s.choisir('retirer de NEAR', ['NEUILL', 'ANGERS']); await s.pret();
      const t = await s.texte('.nr-ap');
      ok(t.includes('Retirer 2 bases de NEAR ?') && t.includes('Un rover au travail peut perdre son fixe un instant, et sa position peut sauter. Ces bases restent utilisables par leur nom. Une base ajoutée plus tard ne sera pas concernée. Estimation : le caster décide, en 10 s environ.') &&
        t.includes('NEUILL, ANGERS.') && t.includes('6 rovers changeront de base'), 'lot : aperçu ouvert dès le choix, bases nommées, risque écrit');
      eq([h.ecritures, await s.l('.voile').count()], [[], 0], 'rien d\'enregistré avant le bouton, pas de deuxième dialogue');
      await s.capture('bases-lot-1440-sombre', '.nr-ap');
      await s.l('input[data-coche="LASSAY"]').check(); await s.panneau.waitFor({ state: 'detached' });
      ok(true, 'sélection changée : l\'aperçu, périmé, se ferme');
      await s.l('input[data-coche="LASSAY"]').uncheck();
      await s.bouton('Appliquer à la sélection (2)').click(); await s.pret(); await s.page.keyboard.press('Tab'); await s.enregistrer.click(); await s.avis.waitFor();
      eq(h.ecritures, [['POST', LOT, { mountpoints: ['NEUILL', 'ANGERS'], set: { near_excluded: true } }]], '« Retirer 2 bases » : une seule écriture');
      ok((await s.texte('[data-nr-avis]')).startsWith('2 bases retirées de NEAR.'), 'compte rendu : bases vraiment changées');
      await s.l('#nr-defaire').focus(); await s.page.keyboard.press('Enter');
      await s.voir('[data-nr-avis]', /Changement annulé\.$/);
      eq(await s.actif(), 'bact', 'lot, annuler au clavier : le focus revient au choix de l\'action');
      eq(h.ecritures[1], ['POST', LOT, { mountpoints: ['NEUILL', 'ANGERS'], set: { near_excluded: false } }], 'annuler : exactement les bases changées');
      await s.fermer();
    }
    { // 6. lot : remettre (motif perdu dit), bases laissées de côté, filtre entier
      const h = hubNeuf(), s = await liste(h);
      h.apercu = { still_out: 1 };
      await s.choisir('servir par NEAR', ['RETIR', 'LOIN', 'NEUILL']); await s.pret();
      const t = await s.texte('.nr-ap');
      ok(/1 base est déjà servie\./.test(t) && /1 base laissée de côté : lue sur un autre caster ou archivée\./.test(t) && /1 base restera écartée pour l’instant/.test(t), 'lot : bases sans effet comptées à part');
      await s.enregistrer.click(); await s.avis.waitFor();
      ok(/^1 base servie par NEAR\. 1 base laissée de côté/.test(await s.texte('[data-nr-avis]')), 'compte rendu : une servie, une laissée de côté');
      await s.l('#nr-defaire').click();
      await s.voir('[data-nr-avis]', /Les motifs d’avant ne sont pas repris/);
      eq(h.ecritures[1][2], { mountpoints: ['RETIR'], set: { near_excluded: true } }, 'annuler : seulement la base changée, motif perdu dit');
      await s.bouton('Vider la sélection').click();
      await s.l('#bact').selectOption({ label: 'retirer de NEAR' }); await s.page.waitForTimeout(200);
      eq(await s.panneau.count(), 0, 'aucune base cochée : pas d\'aperçu');
      await s.bouton('Appliquer aux 11 bases filtrées').click(); await s.pret();
      eq(h.apercus[h.apercus.length - 1].mountpoints.length, 11, 'tout le filtre : la liste est celle du clic');
      ok(/et 3 autres\./.test(await s.texte('.nr-ap')), 'huit noms, puis « et 3 autres »');
      await s.enregistrer.focus(); await s.page.keyboard.press('Escape'); await s.panneau.waitFor({ state: 'detached' });
      eq([await s.actif(), h.ecritures.length], ['bact', 2], 'Échap : fermé, focus rendu, rien d\'enregistré');
      await s.fermer();
      const v = await liste(hubNeuf('owner'));
      eq([await v.l('input[data-coche]').count(), await v.l('#bact').count()], [0, 0], 'propriétaire : pastilles visibles, ni case ni action groupée');
      await v.fermer();
    }
    { // 7. comptes NTRIP : averti seulement quand tout le réseau est réservé
      const vieille = 'NEAR ne suit pas cette liste : il peut donner une autre base. Pour limiter vraiment ce compte, retirez-lui NEAR.';
      const phrase = 'NEAR ne donnera rien à ce compte : sa liste n’a aucune base. Ajoutez ses bases, ou cochez « Toutes les bases ».';
      const texteAv = async (av) => (await av.innerText()).replace(/\s+/g, ' ').trim();
      { // caster livré : NEAR suit la liste ; averti seulement si elle n'a aucune base
        const h = hubNeuf(); h.tout = true; h.seuls = 2;
        const s = await ouvrir(h, 'rovers-comptes.html', { attendre: '#rc-mode' });
        const t = await s.texte('main');
        ok(t.includes('NEAR ne donne à un compte que les bases de sa liste.') && !/NEAR ne suit pas/.test(t), 'comptes : NEAR suit la liste, dit');
        ok(/2 comptes actifs ont NEAR sans aucune base : par NEAR, ils ne reçoivent rien/.test(t), 'comptes à compléter : comptés');
        await s.bloc.getByRole('button', { name: 'Nouveau compte' }).first().click();
        const av = s.page.locator('#rcf-near'), ch = s.page.locator('#rcf-bases'); await ch.waitFor();
        for (const [v, vu] of [['', false], ['NEAR', true], ['NEAR4, VBS', true], ['NEAR, NEUILL', false], ['NEUILL', false], ['NEAR', true]]) {
          await ch.fill(v); eq(await av.isVisible(), vu, 'liste « ' + v + ' » : ' + (vu ? 'averti' : 'rien'));
        }
        eq(await texteAv(av), phrase, 'compte qui n\'a que NEAR : phrase');
        await s.capture('comptes-near-seul-1440-sombre', 'main');
        await s.page.locator('#rcf-tout').check(); ok(await av.isHidden(), 'toutes les bases : l\'avertissement disparaît');
        await s.fermer();
        const h1 = hubNeuf(); h1.tout = true; h1.seuls = 1;
        const e = await ouvrir(h1, 'rovers-comptes.html', { attendre: '#rc-mode', langue: 'en' });
        ok(/1 active account has NEAR but no base: through NEAR it gets nothing/.test(await e.texte('main')), 'anglais : un compte à compléter');
        await e.fermer();
        const h2 = hubNeuf(); h2.tout = true; h2.suit = null;
        const i = await ouvrir(h2, 'rovers-comptes.html', { attendre: '#rc-mode' });
        ok(/le hub ne sait pas si NEAR suit la liste/.test(await i.texte('main')), 'configuration illisible : dit, rien d\'affirmé');
        await i.fermer();
      }
      for (const tout of [false, true]) { // réglage éteint dans le caster
        const h = hubNeuf(); h.tout = tout; h.suit = false; h.seuls = 1;
        const s = await ouvrir(h, 'rovers-comptes.html', { attendre: '#rc-mode' });
        eq([(await s.texte('main')).includes('NEAR ne suit pas la liste de bases d’un compte'), await s.l('#rc-near-seul').count()], [tout, 0], 'comptes, ' + (tout ? 'tout réservé : averti' : 'réseau ouvert : aucun avertissement'));
        await s.bloc.getByRole('button', { name: 'Nouveau compte' }).first().click();
        const av = s.page.locator('#rcf-near'); await s.page.locator('#rcf-bases').waitFor();
        ok(await av.isHidden(), 'nouveau compte vide : pas d\'avertissement');
        await s.page.locator('#rcf-bases').fill('NEUILL, NEAR4');
        eq(await av.isVisible(), tout, 'NEAR4 ajouté : ' + (tout ? 'averti' : 'rien'));
        if (tout) {
          eq(await texteAv(av), vieille, 'réglage éteint : phrase');
          await s.page.locator('#rcf-tout').check(); ok(await av.isHidden(), 'toutes les bases : l\'avertissement disparaît');
          await s.page.locator('#rcf-tout').uncheck(); await s.page.locator('#rcf-bases').fill('NEUILL'); ok(await av.isHidden(), 'NEAR retiré : il disparaît');
          await s.page.locator('#rcf-bases').fill('NEAR'); await s.capture('comptes-1440-sombre', 'main');
        }
        await s.fermer();
      }
    }
    { // 8. anglais, clair et sombre, 390 px
      const h = hubNeuf(), e = await fiche(h, 'NEUILL', { langue: 'en', theme: 'light' });
      eq([await e.near.getAttribute('aria-label'), await e.aide()], ['Served by NEAR', 'given to nearby rovers'], 'anglais : fiche');
      await e.near.click(); await e.pret();
      ok(/6 rovers will change base/.test(await e.texte('.nr-ap')) && !/[éèà]/.test(await e.texte('.nr-ap')), 'anglais : aperçu sans mot français');
      await e.capture('fiche-apercu-1440-clair-en', '.nr-ap'); await e.fermer();
      const el = await liste(hubNeuf(), { langue: 'en' });
      await el.choisir('remove from NEAR', ['NEUILL']); await el.pret();
      ok(/Remove 1 base from NEAR\?/.test(await el.texte('.nr-ap')) && !/[éèà]/.test(await el.texte('.nr-ap')), 'anglais : lot'); await el.fermer();
      for (const theme of ['dark', 'light']) {
        const nom = theme === 'dark' ? 'sombre' : 'clair';
        const f = await fiche(hubNeuf(), 'NEUILL', { largeur: 390, hauteur: 844, theme });
        await f.near.click(); await f.pret();
        ok(await f.deborde() <= 0, 'fiche, 390 px, ' + nom + ' : aucun débordement');
        const cible = await f.l('.nr-sw').first().boundingBox();
        ok(cible.height >= 44, 'interrupteur : cible d\'au moins 44 px');
        await f.capture('fiche-apercu-390-' + nom, '.nr-ap'); await f.fermer();
        const l = await liste(hubNeuf(), { largeur: 390, hauteur: 844, theme });
        ok(await l.l('input[data-coche]').first().isHidden(), 'téléphone : cases masquées avant les actions groupées');
        await l.l('#b-groupe > summary').click();
        await l.choisir('retirer de NEAR', ['NEUILL', 'ANGERS']); await l.pret();
        ok(await l.deborde() <= 0, 'liste et lot, 390 px, ' + nom + ' : aucun débordement');
        await l.capture('bases-lot-390-' + nom, '.nr-ap'); await l.fermer();
        const c = hubNeuf(); c.tout = true; c.seuls = 2;
        const k = await ouvrir(c, 'rovers-comptes.html', { attendre: '#rc-mode', largeur: 390, hauteur: 844, theme });
        ok(await k.deborde() <= 0, 'comptes, 390 px, ' + nom + ' : aucun débordement'); await k.capture('comptes-390-' + nom, 'main'); await k.fermer();
        if (CAPTURES) {
          const r = await fiche(hubNeuf(), 'BOUGE', { theme }); await r.capture('fiche-deplacee-1440-' + nom, '#rg-near'); await r.fermer();
          const v = await fiche(hubNeuf(), 'AVALID', { theme }); await v.capture('fiche-a-valider-1440-' + nom, '#rg-near'); await v.fermer();
          const q = await liste(hubNeuf(), { theme }); await q.choisir('retirer de NEAR', ['NEUILL', 'ANGERS']); await q.pret(); await q.capture('bases-lot-1440-' + nom, '.nr-ap'); await q.fermer();
          const g = await fiche(hubNeuf(), 'NEUILL', { theme }); await g.near.click(); await g.pret(); await g.capture('fiche-apercu-1440-' + nom, '.nr-ap'); await g.fermer();
        }
      }
    }
    eq(erreurs, [], 'aucune erreur de page');
    eq(sorties, [], 'aucune requête hors de 127.0.0.1');
    console.log(n + ' vérifications, toutes bonnes');
  } finally { await nav.close(); await srv.fermer(); }
})().catch((e) => { console.error('ECHEC ' + (e && e.stack ? e.stack : e)); process.exit(1); });
