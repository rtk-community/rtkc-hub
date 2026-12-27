// SPDX-License-Identifier: AGPL-3.0-or-later
// Audit des pages Vigie « Bases » (bases.html) et « fiche d'une base » (base.html#CODE), dans Chromium,
// contre le vrai hub C lancé par c/rtkc-hub/tools/audit_vigie_bases.py (faux caster et faux
// serveur de courriel locaux, 127.0.0.1 seulement). Chaque élément affiché est comparé à la réponse de
// l'API du hub ; chaque élément cliquable est essayé et son effet relu par l'API. Tableau des résultats :
// c/rtkc-hub/vigie/audit/bases.md (les noms des essais ci-dessous y sont cités).
// Politique de sécurité en mode bloquant : aucune violation permise, aucune erreur de script.
// Usage : node scripts/audit-vigie-bases.cjs --hub http://127.0.0.1:PORT --mdp MDP_ADMIN --mdp-comptes MDP --phase caster|panne
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a['mdp-comptes'] || !/^(caster|panne)$/.test(a.phase || '') || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/audit-vigie-bases.cjs --hub http://127.0.0.1:PORT --mdp MDP --mdp-comptes MDP --phase caster|panne');
    process.exit(2);
  }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) {
  n++;
  assert.deepStrictEqual(obtenu, attendu, quoi + ' : obtenu « ' + JSON.stringify(obtenu) + ' », attendu « ' + JSON.stringify(attendu) + ' »');
  console.log('ok    ' + quoi);
}
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
}

// Nombres comme la page : espace entre les milliers, virgule (fr) ou point (en).
function nb(v, dec, lg) {
  const t = Math.abs(v).toFixed(dec || 0).split('.');
  return (v < 0 && Number(t.join('.')) !== 0 ? '-' : '') + t[0].replace(/\B(?=(\d{3})+(?!\d))/g, ' ') + (t[1] ? (lg === 'en' ? '.' : ',') + t[1] : '');
}
function duree(s) {
  const j = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
  if (j >= 2) return j + ' j';
  if (j >= 1) return j + ' j ' + h + ' h';
  if (h >= 1) return h + ' h' + (m ? ' ' + m + ' min' : '');
  return m + ' min';
}
const MOIS = ['janvier', 'février', 'mars', 'avril', 'mai', 'juin', 'juillet', 'août', 'septembre', 'octobre', 'novembre', 'décembre'];
// État d'une base selon l'API (bases + bases-live), sens documenté des routes.
function etatApi(b, live) {
  if (b.state === 'validation') return 'À valider';
  if (b.state === 'quarantine') return 'Quarantaine';
  const l = live[b.mountpoint];
  if (!l || l.live === null || l.live === undefined) return 'État inconnu';
  return l.live ? 'Diffuse' : 'Muette';
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function session(user, mdp, opts) {
    const o = opts || {};
    const ctx = await nav.newContext({ viewport: o.vp || { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', acceptDownloads: true });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    if (o.en) await ctx.addInitScript(() => { try { localStorage.setItem('rtkc.lang', 'en'); } catch (e) { /* rien */ } });
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const api = (methode, chemin, corps) => p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json', accept: 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
    eq((await api('POST', '/api/v1/auth/login', { username: user, password: mdp })).s, 200, `connexion de « ${user} »`);
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const main = () => vis().locator('main');
    const s = {
      ctx, p, api, vis, main,
      voile: () => vis().locator('.voile'),
      bouton: (t) => main().getByRole('button', { name: t, exact: true }),
      boutonVoile: (t) => vis().locator('.voile').getByRole('button', { name: t, exact: true }),
      texte: () => main().innerText(),
      attendre: (t) => p.waitForFunction((x) => { const m = document.querySelector('[data-lang]:not([hidden]) .app'); return m && m.innerText.includes(x); }, t, { timeout: 10000 }),
      attendreVoile: (re) => p.waitForFunction((x) => new RegExp(x).test((document.querySelector('[data-lang]:not([hidden]) .voile') || {}).innerText || ''), re, { timeout: 10000 }),
      // Section (panneau .p) dont le titre h2 est donné.
      panneau: (titre) => main().locator('section.p').filter({ has: p.locator('h2', { hasText: titre }) }).first(),
      puce: (groupe, texte) => main().getByRole('group', { name: groupe, exact: true }).locator('a', { hasText: texte }).first(),
      lignes: async () => (await main().locator('table').first().locator('tbody tr').allInnerTexts()).map((l) => l.split('\t').map((x) => x.trim())),
      pause: (ms) => p.waitForTimeout(ms || 250),
      ouvrir: async (chemin, attendu) => { await p.goto(HUB + chemin, { waitUntil: 'networkidle' }); await s.attendre(attendu); }
    };
    return s;
  }

  const lecture = async (s) => {
    const bases = (await s.api('GET', '/api/v1/bases?limit=2000')).j.items.filter((b) => b.state !== 'archived');
    const lv = (await s.api('GET', '/api/v1/bases-live')).j;
    const live = {};
    lv.items.forEach((x) => { live[x.mountpoint] = x; });
    const ext = {};
    (await s.api('GET', '/api/v1/bases-extras')).j.items.forEach((x) => { ext[x.mountpoint] = x; });
    const mon = {};
    const m = await s.api('GET', '/api/v1/monitoring');
    (Array.isArray(m.j) ? m.j : []).forEach((x) => { mon[x.mountpoint] = x; });
    // Mouvement des bases (route propre au hub C, protocole docs/hub-c/mouvement-bases-protocole.md).
    const mvr = (await s.api('GET', '/api/v1/bases-motion')).j;
    const mv = {};
    mvr.items.forEach((x) => { mv[x.mountpoint] = x; });
    return { bases, live, lv, ext, mon, mv, mvr };
  };

  try {
    if (a.phase === 'panne') {
      // ---- Caster injoignable : rien n'est deviné, la raison est dite.
      const s = await session('admin', a.mdp);
      await s.ouvrir('/vigie/bases.html', 'AUD1');
      const d = await lecture(s);
      eq(d.lv.caster_up, false, 'panne : l\'API dit le caster injoignable');
      ok(/Le caster ne répond pas : le hub ne sait pas quelles bases diffusent/.test(await s.texte()), 'panne-liste : raison affichée (caster muet)');
      await s.main().getByRole('navigation', { name: 'Fil d’Ariane' }).getByRole('link', { name: 'Monde' }).click();
      await s.pause();
      const etats = (await s.lignes()).map((l) => l[5]);
      ok(etats.length > 0 && etats.every((e) => e === 'État inconnu' || e === 'À valider'), 'panne-liste : aucune base dite « Diffuse » ni « Muette »');
      await s.ouvrir('/vigie/base.html#AUD1', 'Audit');
      ok(/Le caster ne répond pas : le hub ne sait pas si cette base diffuse/.test(await s.texte()), 'panne-fiche : raison affichée');
      ok(/État inconnu/.test(await s.main().locator('.ph').innerText()), 'panne-fiche : état « inconnu » en tête');
      // Serveur de courriel qui refuse (réglé côté Python) : échec dit, « Réessayer » rouvre le dialogue.
      await s.ouvrir('/vigie/base.html#AUD2', 'Audit Rennes');
      await s.bouton('Prévenir le propriétaire').click();
      await s.voile().waitFor();
      await s.boutonVoile('Prévenir').click();
      await s.attendreVoile('Le courriel n’est pas parti');
      ok((await s.voile().innerText()).includes('Le propriétaire n’est pas prévenu.'), 'prevenir-echec : refus du serveur de courriel dit');
      await s.boutonVoile('Réessayer').click();
      await s.attendreVoile('Prévenir le propriétaire de AUD2');
      await s.boutonVoile('Prévenir').click();
      await s.attendreVoile('Le courriel n’est pas parti');
      ok(true, 'prevenir-reessayer : nouvel essai envoyé au hub, de nouveau refusé');
      await s.boutonVoile('Fermer').click();
      const ech = (await s.api('GET', '/api/v1/bases/AUD2/events?limit=100')).j.events.filter((e) => e.source === 'notice');
      eq(ech.length, 2, 'prevenir-echec : les deux échecs notés par le hub (API events)');
      await s.ctx.close();
    } else {
      await phaseCaster(a, session, lecture);
    }
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`audit-vigie-bases (${a.phase}) : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });

// Pastille NEAR attendue : NEAR ne donne que les bases locales, ni archivées ni en quarantaine ; la clé « near »
// ne paraît que si quelque chose écarte la base (docs/hub-c/near-bases.md).
function nearApi(b) {
  const x = b.near || {};
  if (b.origin !== 'local' || b.state === 'archived' || b.state === 'quarantine') return '—';
  return x.reserved ? 'réservée' : x.excluded ? 'retirée de NEAR' : x.moved_at ? 'antenne déplacée' : 'par NEAR';
}
// Case « Mouvement mesuré » attendue d'après /api/v1/bases-motion (mêmes mots que la page).
const CASES_MV = { aucune_position: '—', historique_court: 'à mesurer', trop_peu_de_jours: 'à mesurer', dates_egales: 'à mesurer', mobile: 'mobile', sans_reference: 'sans référence', imprecis: 'imprécis' };
function caseMv(m) {
  if (!m || m.status === 'non_mesure' || !m.result) return CASES_MV[m ? m.reason : 'aucune_position'];
  if (m.status === 'comme') return 'normal';
  return nb(m.result.deviation_mm_yr / 10, 1) + (m.comparison === 'voisines' ? ' cm/an hors voisines' : ' cm/an hors plaque');
}

async function phaseCaster(a, session, lecture) {
  const s = await session('admin', a.mdp);
  const { p, api, main } = s;
  await s.ouvrir('/vigie/bases.html', 'AUD1');
  let d = await lecture(s);
  const total = d.bases.length;
  const fra = d.bases.filter((b) => d.ext[b.mountpoint] && d.ext[b.mountpoint].country && d.ext[b.mountpoint].country.id === 'FRA');

  // ---- En-tête et zone choisie d'office (le pays qui a le plus de bases)
  eq(await main().locator('h1').innerText(), 'Bases', 'liste-titre');
  ok((await main().locator('.ph p').innerText()).startsWith(`${fra.length} bases en France, sur ${total} dans tout le réseau.`), `liste-intro : ${fra.length} en France sur ${total} (API)`);
  eq((await main().getByRole('navigation', { name: 'Fil d’Ariane' }).innerText()).replace(/\s+/g, ' '), 'Monde › Europe › France', 'liste-fil : Monde › Europe › France');
  ok((await s.panneau('Liste des bases').innerText()).includes('Liste des bases · France'), 'liste-zone : titre de la liste');
  eq((await s.lignes()).map((l) => l[0]).sort(), fra.map((b) => b.mountpoint).sort(), 'liste-zone : les bases de France selon l\'API');

  // ---- Mouvement : ce que l'essai a semé dans base_ppp (audit_vigie_bases.py), vu par l'API
  const mvv = (mp) => d.mv[mp] || {};
  eq([mvv('AUD1').status, mvv('AUD1').comparison, mvv('AUD1').neighbours >= 3], ['autrement', 'voisines', true], 'mouvement-api : AUD1 bouge autrement que ses voisines');
  ok(Math.abs(mvv('AUD1').result.deviation_mm_yr - 20) < 4, `mouvement-api : écart de AUD1 près des 20 mm/an semés (${mvv('AUD1').result.deviation_mm_yr})`);
  eq([mvv('AUD1').plate, mvv('AUD1').plate_result && mvv('AUD1').plate_result.status], ['EURA', 'comme'], 'mouvement-api : vue de la plaque seule, AUD1 reste dans l\'incertitude (180 jours)');
  for (const mp of ['AUD2', 'AUP01', 'AUP02', 'AUP03']) eq([mvv(mp).status, mvv(mp).comparison], ['comme', 'voisines'], `mouvement-api : ${mp} comme ses voisines`);
  eq([mvv('AUD3').status, mvv('AUD3').comparison, mvv('AUD3').plate], ['comme', 'plaque', 'EURA'], 'mouvement-api : AUD3 (Bruxelles, seule) comme la plaque');
  eq([mvv('AUD4').status, mvv('AUD4').reason], ['non_mesure', 'historique_court'], 'mouvement-api : AUD4, historique trop court');
  eq([mvv('AUD5').status, mvv('AUD5').reason], ['non_mesure', 'aucune_position'], 'mouvement-api : AUD5, aucune position');
  eq(d.mvr.model, 'ITRF2014-PMM', 'mouvement-api : modèle de plaque');

  // ---- Lignes du tableau = API (lieu, situation, altitude, mouvement, état, NEAR, rovers)
  const SIT = { roof: 'Toit', mountain: 'Montagne', pylon: 'Pylône' };
  for (const l of await s.lignes()) {
    const b = d.bases.find((x) => x.mountpoint === l[0]), e = d.ext[l[0]] || {};
    const alt = typeof e.orthometric_height_m === 'number' ? e.orthometric_height_m : e.ellipsoidal_height_m;
    eq(l.slice(1), [b.identifier, e.situation ? SIT[e.situation] : '—', typeof alt === 'number' ? nb(Math.round(alt), 0) : '—', caseMv(d.mv[l[0]]), etatApi(b, d.live), nearApi(b),
      String(b.clients_now)], `liste-ligne ${l[0]} : valeurs de l'API`);
  }

  // ---- Régions (sous-zones), fil d'Ariane
  const regions = {};
  fra.forEach((b) => { const r = d.ext[b.mountpoint].region; regions[r.name] = (regions[r.name] || 0) + 1; });
  for (const [nom, c] of Object.entries(regions)) {
    ok((await s.puce('Zone', nom).innerText()).replace(/\s+/g, ' ').trim() === `${nom} ${c}`, `zone-regions : ${nom} (${c}) selon l'API`);
  }
  await s.puce('Zone', 'Bretagne').click();
  await s.pause();
  eq((await s.lignes()).map((l) => l[0]), ['AUD2'], 'zone-region : Bretagne ne garde que AUD2');
  eq((await main().getByRole('navigation', { name: 'Fil d’Ariane' }).innerText()).replace(/\s+/g, ' '), 'Monde › Europe › France › Bretagne', 'zone-region : fil d\'Ariane');
  await main().getByRole('navigation', { name: 'Fil d’Ariane' }).getByRole('link', { name: 'France' }).click();
  await s.pause();
  eq((await s.lignes()).length, fra.length, 'zone-fil : retour à la France');
  await main().getByRole('navigation', { name: 'Fil d’Ariane' }).getByRole('link', { name: 'Monde' }).click();
  await s.pause();
  ok((await s.panneau('Liste des bases').innerText()).includes('Liste des bases · Monde'), 'zone-monde : liste du monde');
  ok((await main().locator('.ph p').innerText()).startsWith(`${total} bases dans tout le réseau.`), 'zone-monde : phrase d\'en-tête');
  const pays = {};
  d.bases.forEach((b) => { const e = d.ext[b.mountpoint]; if (e && e.country) pays[e.country.id] = (pays[e.country.id] || 0) + 1; });
  // Monde : les continents ; Europe : ses pays (zones du niveau en dessous, pour descendre).
  const neurope = Number((await s.puce('Zone', 'Europe').innerText()).replace(/\s+/g, ' ').trim().replace(/^Europe /, ''));
  ok(neurope >= (pays.FRA || 0) + (pays.BEL || 0), `zone-continent : Europe et son nombre (${neurope}, France et Belgique comprises selon l'API)`);
  await s.puce('Zone', 'Europe').click();
  await s.pause();
  eq((await main().getByRole('navigation', { name: 'Fil d’Ariane' }).innerText()).replace(/\s+/g, ' '), 'Monde › Europe', 'zone-continent : fil d\'Ariane');
  ok((await s.puce('Zone', 'Belgique').innerText()).replace(/\s+/g, ' ').trim() === `Belgique ${pays.BEL}`, 'zone-pays : Belgique et son nombre (API)');
  await s.puce('Zone', 'Belgique').click();
  await s.pause();
  eq((await s.lignes()).map((l) => l[0]), ['AUD3'], 'zone-pays : Belgique ne garde que AUD3');
  await main().getByRole('navigation', { name: 'Fil d’Ariane' }).getByRole('link', { name: 'Monde' }).click();
  await s.pause();

  // ---- Pagination et nombre par page (monde : plus de 14 bases)
  ok(/^1 à 14 sur 15/.test(await main().locator('section.p.c12').filter({ hasText: 'Liste des bases' }).locator('div', { hasText: /^1 à 14 sur/ }).last().innerText()) || (await s.texte()).includes(`1 à 14 sur ${total}`), `pages : « 1 à 14 sur ${total} »`);
  eq((await s.lignes()).length, 14, 'pages : 14 lignes (comme la maquette)');
  await s.bouton('Suivantes').click();
  await s.pause();
  ok((await s.texte()).includes(`15 à ${total} sur ${total}`), 'pages-suivantes : deuxième page');
  eq((await s.lignes()).length, total - 14, 'pages-suivantes : le reste des bases');
  await s.bouton('Précédentes').click();
  await s.pause();
  ok((await s.texte()).includes(`1 à 14 sur ${total}`), 'pages-precedentes : retour à la première page');
  await p.locator('#b-filtres > summary').click();
  await p.selectOption('#bpar', '50');
  await s.pause();
  eq((await s.lignes()).length, total, 'par-page : 50 lignes, toutes les bases');
  ok(await s.bouton('Suivantes').isDisabled(), 'par-page : « Suivantes » éteint');

  // ---- État : puces, nombres de l'API, filtre
  const cpt = {};
  d.bases.forEach((b) => { const e = etatApi(b, d.live); cpt[e] = (cpt[e] || 0) + 1; });
  for (const [lib, cle] of [['Toutes', null], ['Diffusent', 'Diffuse'], ['Muettes', 'Muette'], ['À valider', 'À valider']]) {
    const attendu = cle ? cpt[cle] || 0 : total;
    eq((await s.puce('État', lib).innerText()).replace(/\s+/g, ' ').trim(), `${lib} ${attendu}`, `etat-puce ${lib} : ${attendu} (API)`);
  }
  await s.puce('État', 'Muettes').click();
  await s.pause();
  const muettes = await s.lignes();
  ok(muettes.length === cpt.Muette && muettes.every((l) => l[5] === 'Muette'), 'etat-filtre : seulement les muettes');
  await s.puce('État', 'Diffusent').click();
  await s.pause();
  eq((await s.lignes()).map((l) => l[0]).sort(), d.bases.filter((b) => etatApi(b, d.live) === 'Diffuse').map((b) => b.mountpoint).sort(), 'etat-filtre : seulement celles qui diffusent');
  await s.puce('État', 'Toutes').click();
  await s.pause();

  // ---- Situation
  eq((await s.puce('Situation', 'Toit').innerText()).replace(/\s+/g, ' ').trim(), 'Toit 1', 'situation-puce : Toit 1 (API)');
  await s.puce('Situation', 'Toit').click();
  await s.pause();
  eq((await s.lignes()).map((l) => l[0]), ['AUD1'], 'situation-filtre : Toit');
  await s.puce('Situation', 'Toit').click();
  await s.pause();
  eq((await s.lignes()).length, total, 'situation-filtre : second clic, filtre retiré');
  await s.puce('Situation', 'Non renseignée').click();
  await s.pause();
  eq((await s.lignes()).length, d.bases.filter((b) => !(d.ext[b.mountpoint] || {}).situation).length, 'situation-filtre : non renseignée');
  await s.puce('Situation', 'Non renseignée').click();
  await s.pause();

  // ---- Altitude (hauteur calculée par le hub depuis la position de référence)
  const h1 = d.ext.AUD1.ellipsoidal_height_m;
  ok(typeof h1 === 'number', `altitude : AUD1 a une hauteur dans l'API (${h1})`);
  await p.fill('#balta', String(Math.floor(h1) - 1));
  await p.locator('#balta').dispatchEvent('change');
  await s.pause();
  await p.fill('#baltb', String(Math.floor(h1) + 1));
  await p.locator('#baltb').dispatchEvent('change');
  await s.pause();
  eq((await s.lignes()).map((l) => l[0]), ['AUD1'], 'altitude-filtre : seule la base dans la tranche');
  await p.fill('#balta', '-10');
  await p.locator('#balta').dispatchEvent('change');
  await p.fill('#baltb', '3000');
  await p.locator('#baltb').dispatchEvent('change');
  await s.pause();
  eq((await s.lignes()).length, total, 'altitude-filtre : bornes d\'origine, toutes les bases');
  const hist = await s.panneau('Altitude des bases').innerText();
  ok(hist.includes('Hauteur au-dessus de l’ellipsoïde') && hist.includes('Système › Données'), 'altitude-histogramme : hauteur ellipsoïdale dite, réglage au bon endroit');
  ok(/50 à 200 m\s*1\b/.test(hist), 'altitude-histogramme : la base placée dans sa tranche (52 m)');

  // ---- Tri
  const mps = () => s.lignes().then((l) => l.map((x) => x[0]));
  await p.selectOption('#btri', { label: 'Code' });
  await s.pause();
  const tous = await mps();
  eq(tous, tous.slice().sort(), 'tri-code : ordre alphabétique');
  await p.selectOption('#btri', { label: 'Altitude, la plus haute d’abord' });
  await s.pause();
  eq((await mps())[0], 'AUD1', 'tri-altitude : la seule base avec une hauteur en tête');
  await p.selectOption('#btri', { label: 'Rovers servis' });
  await s.pause();
  eq((await s.lignes())[0].slice(0, 1).concat((await s.lignes())[0][7]), ['AUD1', String(d.bases.find((b) => b.mountpoint === 'AUD1').clients_now)], 'tri-rovers : la base aux rovers en tête (API)');
  await p.selectOption('#btri', { label: 'Mouvement, le plus fort d’abord' });
  await s.pause();
  const parMv = (await s.lignes()).map((l) => l[0]);
  const ecartApi = (mp) => (d.mv[mp] && d.mv[mp].status !== 'non_mesure' && d.mv[mp].result ? d.mv[mp].result.deviation_mm_yr : -1);
  eq(parMv, parMv.slice().sort((x, y) => ecartApi(y) - ecartApi(x) || (x < y ? -1 : 1)), 'tri-mouvement : écart à la référence décroissant (API), non mesurées à la fin');
  eq(parMv[0], 'AUD1', 'tri-mouvement : AUD1 (bouge autrement) en tête');
  await p.selectOption('#btri', { label: 'État, les muettes d’abord' });
  await s.pause();
  eq((await s.lignes())[0][5], 'Muette', 'tri-etat : une muette en tête');

  // ---- Recherche, origine, contrôle qualité
  await p.fill('#bq', 'Rennes');
  await s.pause();
  eq(await mps(), ['AUD2'], 'recherche : par le lieu');
  await p.fill('#bq', '');
  await s.pause();
  eq((await s.puce('Origine', 'Distantes').innerText()).replace(/\s+/g, ' ').trim(), 'Distantes 1', 'origine-puce : Distantes 1 (API)');
  await s.puce('Origine', 'Distantes').click();
  await s.pause();
  eq(await mps(), ['AUD3'], 'origine-filtre : distantes');
  await s.puce('Origine', 'Toutes').click();
  await s.pause();
  await p.check('#bqc');
  await s.pause();
  eq((await mps()).sort(), d.bases.filter((b) => b.qc_enabled).map((b) => b.mountpoint).sort(), 'qc-filtre : bases suivies selon l\'API');
  await p.uncheck('#bqc');
  await s.pause();

  // ---- Carte (zone France), légende, base choisie
  await s.puce('Zone', 'Europe').click();
  await s.pause();
  await s.puce('Zone', 'France').click();
  await s.pause();
  const placees = fra.filter((b) => typeof b.lat === 'number');
  eq(await main().locator('svg [tabindex]').count(), placees.length, 'carte-reperes : un repère par base placée (API)');
  ok((await s.panneau('Carte · France').innerText()).includes(`${placees.length} bases placées`), 'carte-titre : nombre de bases placées');
  const leg = await s.panneau('Carte · France').innerText();
  const cf = {};
  fra.forEach((b) => { const e = etatApi(b, d.live); cf[e] = (cf[e] || 0) + 1; });
  ok(leg.includes(`Diffuse (${cf.Diffuse || 0})`) && leg.includes(`Muette (${cf.Muette || 0})`) && leg.includes(`À valider (${cf['À valider'] || 0})`), 'carte-legende : nombres par état (API)');
  await main().locator('svg [aria-label="AUD2 · Muette"]').click();
  await s.pause();
  let cote = await s.panneau('Base choisie sur la carte').innerText();
  ok(cote.includes('Audit Rennes') && /Zone\s*France · Bretagne/.test(cote) && /Situation\s*—/.test(cote) && /Rovers servis\s*0/.test(cote) && /Signal moyen\s*—/.test(cote),
    'carte-choix : AUD2 au clic, valeurs de l\'API');
  await main().locator('svg [aria-label="AUD1 · Diffuse"]').focus();
  await p.keyboard.press('Enter');
  await s.pause();
  cote = await s.panneau('Base choisie sur la carte').innerText();
  const cnr = d.mon.AUD1 ? Number(d.mon.AUD1.cnr_avg) : NaN;
  ok(isFinite(cnr), `monitoring : C/N0 moyen de AUD1 (${cnr})`);
  ok(cote.includes('Audit Nantes') && cote.includes('propriétaire : proprio') && /Situation\s*Toit/.test(cote) && new RegExp('Altitude\\s*' + nb(Math.round(h1), 0) + ' m').test(cote)
    && new RegExp('Rovers servis\\s*' + d.bases.find((b) => b.mountpoint === 'AUD1').clients_now).test(cote) && new RegExp('Signal moyen\\s*' + Math.round(cnr) + ' dB-Hz').test(cote),
  'carte-clavier : AUD1 par Entrée, propriétaire, situation, altitude, rovers et signal de l\'API');
  ok(cote.includes('Mouvement mesuré') && cote.includes(nb(d.mv.AUD1.result.deviation_mm_yr / 10, 1) + ' cm/an hors voisines'), 'carte-mouvement : écart de AUD1 à ses voisines (API)');
  ok(/AUD1\s*Audit Nantes\s*bouge autrement que ses voisines/.test(cote), 'a-regarder : AUD1 bouge autrement que ses voisines (API)');
  eq(await s.panneau('Base choisie sur la carte').getByRole('link', { name: 'Ouvrir la fiche' }).getAttribute('href'), 'base.html#AUD1', 'carte-fiche : lien vers la fiche');
  ok(/AUD2\s*Audit Rennes\s*muette 7 h/.test(cote) && /AUD4\s*Audit Paris\s*à valider/.test(cote), 'a-regarder : muette depuis 7 h et à valider (API last_seen_at, état)');
  const mv = (await s.panneau('Mouvement des bases').innerText()).replace(/\s+/g, ' ');
  const cmv = { plaque: 0, vois: 0, autre: [], mobile: 0, peu: 0 };
  fra.forEach((b) => {
    const m = d.mv[b.mountpoint];
    if (m && m.mobile) cmv.mobile++; else if (m && m.status === 'autrement') cmv.autre.push(b.mountpoint); else if (m && m.status === 'comme' && m.comparison === 'voisines') cmv.vois++; else if (m && m.status === 'comme') cmv.plaque++; else cmv.peu++;
  });
  ok(mv.includes('mesuré chaque jour') && mv.includes(`Comme la plaque ${cmv.plaque}`) && mv.includes(`Comme leurs voisines ${cmv.vois}`) && mv.includes(`Bouge autrement ${cmv.autre.length} · ${cmv.autre.join(', ')}`)
    && mv.includes(`Mobiles (navire) ${cmv.mobile} · hors mesure`) && mv.includes(`Pas assez de mesures ${cmv.peu}`), `mouvement : comptes de la zone France selon l'API (${JSON.stringify(cmv)})`);

  // ---- Export (bases filtrées : France)
  const [dl] = await Promise.all([p.waitForEvent('download'), s.bouton('Exporter la liste').click()]);
  let csv = '';
  for await (const c of await dl.createReadStream()) csv += c;
  const lignesCsv = csv.trim().split('\n');
  eq(lignesCsv.length - 1, fra.length, 'export : une ligne par base filtrée');
  const l1 = lignesCsv.find((l) => l.startsWith('AUD1,')).split(',');
  eq(l1, ['AUD1', 'Audit Nantes', 'Diffuse', 'Toit', h1.toFixed(1), String(d.bases.find((b) => b.mountpoint === 'AUD1').clients_now), String(cnr), 'France', 'Pays de la Loire',
    'autrement', 'voisines', String(d.mv.AUD1.speed_mm_yr), String(d.mv.AUD1.result.deviation_mm_yr)], 'export : valeurs de AUD1 (API)');

  // ---- Prévenir le propriétaire depuis la carte : réglage coupé, envoyé, une fois par heure
  await s.panneau('Base choisie sur la carte').getByRole('button', { name: 'Prévenir le propriétaire' }).click();
  await s.voile().waitFor();
  await s.boutonVoile('Prévenir').click();
  await s.attendreVoile('désactivé');
  eq(await s.voile().getByRole('link').getAttribute('href'), 'systeme-donnees.html', 'prevenir-coupe : lien vers le réglage réel (page Système › Données)');
  ok((await s.voile().innerText()).includes('Système › Données'), 'prevenir-coupe : chemin du réglage dit');
  await s.boutonVoile('Fermer').click();
  eq((await api('PUT', '/api/v1/bases-settings', { notify_owner: true })).s, 200, 'prevenir : réglage allumé par l\'API');
  await s.panneau('Base choisie sur la carte').getByRole('button', { name: 'Prévenir le propriétaire' }).click();
  await s.voile().waitFor();
  await p.selectOption('#pv-motif', { label: 'Récepteur à vérifier' });
  await p.fill('#pv-mot', 'Audit : message au propriétaire.');
  await s.boutonVoile('Prévenir').click();
  await s.attendreVoile('Propriétaire prévenu');
  ok(true, 'prevenir-envoye : courriel parti (relu par le faux serveur, côté Python)');
  await s.boutonVoile('Fermer').click();
  const evs = (await api('GET', '/api/v1/bases/AUD1/events?limit=100')).j.events;
  ok(evs.some((e) => e.source === 'notice'), 'prevenir-envoye : envoi noté dans les évènements de la base (API)');
  await s.panneau('Base choisie sur la carte').getByRole('button', { name: 'Prévenir le propriétaire' }).click();
  await s.voile().waitFor();
  ok((await p.inputValue('#pv-motif')) === '3', 'prevenir : motif précédent gardé');
  await s.boutonVoile('Prévenir').click();
  await s.attendreVoile('Déjà prévenu');
  ok(/Prochain envoi possible à \d\d:\d\d/.test(await s.voile().innerText()), 'prevenir-429 : refus du hub, heure du prochain envoi');
  await s.boutonVoile('Fermer').click();

  // ---- Actions groupées : chaque action sur une base cochée, relue par l'API
  await main().getByRole('navigation', { name: 'Fil d’Ariane' }).getByRole('link', { name: 'Monde' }).click();
  await s.pause();
  if (await p.locator('#bpar').isHidden()) await p.locator('#b-filtres > summary').click();
  await p.selectOption('#bpar', '50');
  await s.pause();
  await s.bouton('Appliquer à la sélection (0)').click();
  await p.waitForSelector('#vb-annonce');
  ok((await p.locator('#vb-annonce').innerText()).includes('Choisissez d’abord une action.'), 'groupe-sans-action : refusé avant envoi');
  await p.selectOption('#bact', { label: 'activer le suivi PPP' });
  await s.bouton('Appliquer à la sélection (0)').click();
  await s.pause(300);
  ok((await p.locator('#vb-annonce').innerText()).includes('Aucune base cochée.'), 'groupe-sans-base : refusé avant envoi');
  await main().getByRole('checkbox', { name: 'Choisir AUD5' }).check();
  await s.pause();
  const ACTIONS = [['activer le contrôle qualité (QC)', 'qc_enabled', true], ['désactiver le contrôle qualité (QC)', 'qc_enabled', false],
    ['activer le suivi PPP', 'ppp_enabled', true], ['désactiver le suivi PPP', 'ppp_enabled', false],
    ['donner à Ginan (SSR régional)', 'ginan_enabled', true], ['retirer de Ginan', 'ginan_enabled', false],
    ['activer le contrôle RTK (base voisine)', 'rtk_enabled', true], ['désactiver le contrôle RTK', 'rtk_enabled', false],
    ['exclure de la station virtuelle (VBS)', 'vbs_excluded', true], ['inclure dans la station virtuelle (VBS)', 'vbs_excluded', false],
    ['exiger le tunnel VPN', 'vpn_required', true], ['ne plus exiger le tunnel VPN', 'vpn_required', false]];
  for (const [lib, champ, val] of ACTIONS) {
    await p.selectOption('#bact', { label: lib });
    await s.bouton('Appliquer à la sélection (1)').click();
    await s.voile().waitFor();
    ok((await s.voile().locator('h2').innerText()).startsWith(lib.charAt(0).toUpperCase() + lib.slice(1) + ' pour 1 base'), `groupe « ${lib} » : confirmation`);
    await s.boutonVoile('Appliquer').click();
    await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) .voile'));
    await s.pause(300);
    eq((await api('GET', '/api/v1/bases/AUD5')).j[champ], val, `groupe « ${lib} » : ${champ} = ${val}, relu par l'API`);
  }
  // NEAR en lot : aperçu dans la page, puis enregistrement et « Annuler », relus par l'API.
  const nearDe = async (mp) => !!((await api('GET', '/api/v1/bases/' + mp)).j.near || {}).excluded;
  await p.selectOption('#bact', { label: 'retirer de NEAR' });
  const okNear = p.locator('[data-lang]:not([hidden]) #nr-ok:not([disabled])'), avisNear = p.locator('[data-lang]:not([hidden]) [data-nr-avis]');
  await okNear.waitFor();
  eq(await nearDe('AUD5'), false, 'groupe « retirer de NEAR » : aperçu montré, rien d\'enregistré (API)');
  if (await p.locator('[data-lang]:not([hidden]) #nr-compris').count()) await p.locator('[data-lang]:not([hidden]) #nr-compris').check();
  await okNear.click();
  await avisNear.filter({ hasText: '1 base retirée de NEAR.' }).waitFor();
  eq(await nearDe('AUD5'), true, 'groupe « retirer de NEAR » : relu par l\'API');
  await p.locator('[data-lang]:not([hidden]) #nr-defaire').click();
  await avisNear.filter({ hasText: 'Changement annulé.' }).waitFor();
  eq(await nearDe('AUD5'), false, 'groupe « retirer de NEAR » : annulé, relu par l\'API');
  await s.bouton('Vider la sélection').click();
  await s.pause();
  ok(await s.bouton('Appliquer à la sélection (0)').count() === 1, 'groupe-vider : sélection vide');
  await s.puce('Origine', 'Distantes').click();
  await s.pause();
  await p.selectOption('#bact', { label: 'activer le contrôle RTK (base voisine)' });
  await s.bouton('Appliquer aux 1 bases filtrées').click();
  await s.voile().waitFor();
  await s.boutonVoile('Appliquer').click();
  await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) .voile'));
  await s.pause(300);
  eq([(await api('GET', '/api/v1/bases/AUD3')).j.rtk_enabled, (await api('GET', '/api/v1/bases/AUD2')).j.rtk_enabled], [true, false], 'groupe-filtre : seule la base filtrée changée (API)');
  await s.puce('Origine', 'Toutes').click();
  await s.pause();

  // ---- Relier une base : contrôles avant envoi, refus du hub, base distante avec banc
  await s.bouton('Relier une base').click();
  await s.voile().waitFor();
  ok(await p.locator('#nv-banc option', { hasText: 'banc-audit' }).count() === 1, 'relier-banc : bancs du hub proposés (API /benches)');
  await p.fill('#nv-mp', 'AUD1');
  await s.boutonVoile('Créer la base').click();
  await s.attendreVoile('Le hub a refusé');
  ok(true, 'relier-doublon : refus du hub affiché');
  await p.fill('#nv-mp', 'AUDR');
  await p.fill('#nv-lat', '95');
  await s.boutonVoile('Créer la base').click();
  ok((await s.voile().innerText()).includes('Latitude invalide.'), 'relier-latitude : refusée avant envoi');
  await p.fill('#nv-lat', '45,5');
  await p.fill('#nv-lon', '5,25');
  await p.selectOption('#nv-or', 'remote');
  await s.boutonVoile('Créer la base').click();
  ok((await s.voile().innerText()).includes('Hôte du caster distant requis.'), 'relier-distante : hôte exigé avant envoi');
  await p.fill('#nv-hote', 'caster2.exemple.invalid');
  await p.fill('#nv-port', '70000');
  await s.boutonVoile('Créer la base').click();
  ok((await s.voile().innerText()).includes('Port invalide.'), 'relier-port : refusé avant envoi');
  await p.fill('#nv-port', '2102');
  await p.fill('#nv-user', 'lecteur-distant');
  await p.fill('#nv-mdp', 'secret-distant-factice');
  await p.selectOption('#nv-banc', 'banc-audit');
  await s.boutonVoile('Créer la base').click();
  await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) .voile'));
  await p.waitForSelector('#vb-annonce');
  ok((await p.locator('#vb-annonce').innerText()).includes('Base AUDR créée.'), 'relier-distante : annonce');
  const br = (await api('GET', '/api/v1/bases/AUDR')).j;
  eq([br.origin, br.remote_host, br.remote_port, br.bench, br.lat, br.lon], ['remote', 'caster2.exemple.invalid', 2102, 'banc-audit', 45.5, 5.25], 'relier-distante : base relue par l\'API');
  await s.ctx.close();

  // ================= Fiche d'une base
  const f = await session('admin', a.mdp);
  const ouverteA = Date.now(); // la page écrit « Diffuse depuis … » à son rendu, entre ouverteA et la vérification
  await f.ouvrir('/vigie/base.html#AUD1', 'Audit Nantes');
  const b1 = (await f.api('GET', '/api/v1/bases/AUD1')).j;
  const rc = (await f.api('GET', '/api/v1/bases/AUD1/receivers')).j.receivers;
  const st = (await f.api('GET', '/api/v1/stats/bases/AUD1?days=30')).j;
  const sess = (await f.api('GET', '/api/v1/sessions?active=true&kind=source&mountpoint=AUD1')).j;
  const ext1 = (await f.api('GET', '/api/v1/bases-extras')).j.items.find((x) => x.mountpoint === 'AUD1');
  const rx1 = (await f.api('GET', '/api/v1/bases/AUD1/receiver')).j;
  const rel = (await f.api('GET', '/api/v1/updates/releases')).j.releases;
  // Mouvement de la base (partie ajoutée de la fiche) = API
  const mv1 = (await f.api('GET', '/api/v1/bases-motion?mountpoint=AUD1')).j;
  eq(mv1.items.map((x) => x.mountpoint), ['AUD1'], 'fiche-mouvement : la route filtrée ne rend que AUD1');
  const m1 = mv1.items[0], pmv = (await f.panneau('Mouvement de la base').innerText()).replace(/\s+/g, ' ');
  const mm = (v) => nb(v, 1);
  ok(pmv.includes(`Mouvement mesuré ${nb(m1.result.deviation_mm_yr / 10, 1)} cm/an hors voisines`) && pmv.includes(`Comparée à ${m1.neighbours} voisines à moins de 150 km`)
    && pmv.includes(`Vitesse mesurée E ${mm(m1.ve_mm_yr)} ± ${mm(m1.sigma_e_mm_yr)} · N ${mm(m1.vn_mm_yr)} ± ${mm(m1.sigma_n_mm_yr)} mm/an`)
    && pmv.includes(`Écart à la référence ${mm(m1.result.deviation_mm_yr)} ± ${mm(m1.result.sigma_mm_yr)} mm/an`) && pmv.includes('Plaque comme la plaque EURA')
    && pmv.includes(`Historique ${m1.days} jours`) && pmv.includes(`(${Math.round(m1.span_days)} j)`) && pmv.includes(`Jours écartés (valeurs aberrantes) ${m1.rejected_days}`),
  `fiche-mouvement : lignes de la partie ajoutée = API (${pmv.slice(0, 200)}…)`);
  const cr = new Date(b1.created_at);
  eq(await f.main().locator('h1').innerText(), b1.identifier, 'fiche-titre : nom du lieu (API)');
  const filf = f.main().getByRole('navigation', { name: 'Fil d’Ariane' });
  eq([(await filf.innerText()).replace(/\s+/g, ' '), await filf.getByRole('link', { name: 'Bases' }).getAttribute('href'), await filf.getByRole('link', { name: 'France' }).getAttribute('href')],
    ['Bases › France › AUD1', 'bases.html', 'bases.html'], 'fiche-fil : Bases › pays (API extras) › code, liens vers la liste');
  ok((await f.main().locator('.ph p').innerText()) === `Base AUD1, ${rc.length} récepteur, propriétaire proprio. Créée le ${cr.getDate()} ${MOIS[cr.getMonth()]} ${cr.getFullYear()}.`,
    'fiche-phrase : récepteurs, propriétaire et date de création (API)');
  // Durée à la minute : la page l'a écrite à son dernier rendu, entre l'ouverture et maintenant ; les valeurs
  // possibles sont celles de cet intervalle (deux en général). Une page qui écrit autre chose échoue.
  const debut = new Date(sess[0].started_at).getTime();
  const phEtat = await f.main().locator('.ph').innerText();
  const maintenant = Date.now();
  const durees = [];
  for (let t = ouverteA; ; t = Math.min(t + 1000, maintenant)) {
    if (!durees.includes(duree((t - debut) / 1000))) durees.push(duree((t - debut) / 1000));
    if (t === maintenant) break;
  }
  ok(durees.some((x) => phEtat.includes('Diffuse depuis ' + x)), `fiche-etat : « Diffuse depuis ${durees.join(' » ou « ')} » (session de source, API)`);
  // Indicateurs
  const kpi = async (lib) => (await f.main().locator('section.p.c12').first().locator('div', { has: f.p.locator('span', { hasText: lib }) }).last().innerText()).replace(/\s+/g, ' ');
  // Disponibilité : recalculée ici depuis stats.daily (minutes avec données / minutes du jour).
  const dj = Date.UTC(new Date().getUTCFullYear(), new Date().getUTCMonth(), new Date().getUTCDate());
  const par = {};
  st.daily.forEach((x) => { par[Math.floor(new Date(x.day).getTime() / 864e5)] = x; });
  const js = [];
  for (let i = 29; i >= 0; i--) {
    const k = dj - i * 864e5;
    if (k + 864e5 <= cr.getTime()) continue;
    let dispo = i === 0 ? Math.max(1, Math.floor((Date.now() - k) / 6e4)) : 1440;
    if (k < cr.getTime()) dispo = Math.max(1, Math.floor((k + 864e5 - cr.getTime()) / 6e4));
    const x = par[Math.floor(k / 864e5)];
    const m = x ? Number(x.minutes_with_data) : 0;
    js.push({ k, pct: Math.min(100, Math.round(m / dispo * 1000) / 10), manque: Math.max(0, dispo - m), clients: x ? Number(x.clients_max) : 0 });
  }
  const moy = js.reduce((t, x) => t + x.pct, 0) / js.length;
  const k1 = await kpi('Disponibilité');
  ok(k1.includes(nb(moy, 2) + ' %') || k1.includes(nb(moy - 0.01, 2) + ' %') || k1.includes(nb(moy + 0.01, 2) + ' %'), `kpi-disponibilite : ${nb(moy, 2)} % (stats de l'API) — affiché « ${k1} »`);
  ok(/30 jours · [12] jours? incomplets?/.test(k1), 'kpi-disponibilite : 30 jours, jours incomplets comptés');
  const k2 = await kpi('Signal moyen');
  ok(k2.includes(String(Math.round(rc[0].cn0_mean_dbhz)) + ' dB-Hz') && k2.includes(rc[0].satellites + ' satellites suivis'), `kpi-signal : ${Math.round(rc[0].cn0_mean_dbhz)} dB-Hz, ${rc[0].satellites} satellites (API receivers)`);
  const pic = js.reduce((m, x) => (!m || x.clients > m.clients ? x : m), null);
  const k3 = await kpi('Rovers servis');
  ok(k3.includes(b1.clients_now + ' en ce moment') && k3.includes('pic : ' + pic.clients), `kpi-rovers : ${b1.clients_now} en ce moment, pic ${pic.clients} (API)`);
  const k4 = await kpi('Qualité du flux');
  ok(k4.includes(nb(Number(st.qc_avg), 0) + ' / 100'), `kpi-qualite : ${st.qc_avg} / 100 (API stats qc_avg)`);
  const k5 = await kpi('Latence des corrections');
  ok(k5.includes(nb(b1.last_qc.latency_ms_avg / 1000, 1) + ' s'), `kpi-latence : ${nb(b1.last_qc.latency_ms_avg / 1000, 1)} s (API last_qc)`);
  const pd = await f.panneau('Disponibilité, 30 derniers jours');
  eq(await pd.locator('[role="img"] > div').count(), js.length, 'dispo-batons : un bâton par jour');
  const pire = js.filter((x) => x.pct < 99.95).reduce((m, x) => (!m || x.pct < m.pct ? x : m), null);
  const jp = new Date(pire.k);
  ok((await pd.innerText()).includes(`Le ${jp.getDate()} ${MOIS[jp.getMonth()]} : `), `dispo-pire-jour : le ${jp.getDate()} ${MOIS[jp.getMonth()]} (API)`);
  const ps = await f.panneau('Signal moyen par récepteur');
  ok((await ps.innerText()).includes('Récepteur 1 · AUD1') && await ps.locator('svg[role="img"] path[fill="none"]').count() === 1, 'signal-courbe : une courbe, légende du récepteur');
  // Récepteurs (onglet Qualité)
  const pr = await f.panneau('Récepteurs');
  const lr = (await pr.locator('tbody tr').first().innerText()).split('\t').map((x) => x.trim());
  eq(lr, ['1', 'Récepteur 1', rc[0].model, 'AUD1', 'Diffuse', String(rc[0].satellites), String(Math.round(rc[0].cn0_mean_dbhz)), `${rc[0].firmware} → ${rx1.orders[0].version}`], 'recepteurs-ligne : valeurs de l\'API (receivers, receiver)');
  // Mises à jour
  const pm = await f.panneau('Mises à jour');
  const tm = await pm.innerText();
  ok(rel.length === 2 && tm.includes('RTKC Station 2.9.0') && tm.includes('Installée : ' + rx1.station.version + '. Reprise plus rapide.') && tm.includes('1 proposée'),
    'maj-station : version proposée (API releases) et installée (API receiver)');
  ok(/Micrologiciel du récepteur 1\s*4\.15\.0 prévu/.test(tm), 'maj-recepteur : ordre de micrologiciel prévu (API orders)');
  eq((await f.main().getByRole('navigation', { name: 'Parties de la fiche' }).getByRole('link', { name: /Mises à jour/ }).innerText()).replace(/\s+/g, ' ').trim(), 'Mises à jour 1', 'maj-pastille : une mise à jour proposée sur l\'onglet');
  await pm.getByRole('button', { name: 'Voir les notes de version' }).click();
  await f.voile().waitFor();
  ok((await f.voile().innerText()).includes('Notes de version · 2.9.0') && (await f.voile().innerText()).includes('Deuxième ligne des notes.'), 'maj-notes : notes de la version (API)');
  await f.boutonVoile('Fermer').click();
  // Historique (6 derniers)
  const ev1 = (await f.api('GET', '/api/v1/bases/AUD1/events?limit=100')).j;
  const ph = await f.panneau('Historique');
  ok(ev1.events.length > 0 && (await ph.innerText()).includes(ev1.events[0].message), 'historique-court : dernier évènement de l\'API');
  // Position de référence
  const pp = await f.panneau('Position de référence');
  const tp = (await pp.innerText()).replace(/\s+/g, ' ');
  ok(tp.includes(`Coordonnées ${nb(b1.lat, 4)}° N · ${nb(Math.abs(b1.lon), 4)}° O`), 'position-coordonnees : latitude et longitude (API)');
  ok(tp.includes(`Écart depuis ${nb(Math.round(b1.last_qc.pos_dev_m * 1000), 0)} mm`), 'position-ecart : écart du dernier contrôle (API last_qc)');
  ok(tp.includes('Situation de l’antenne toit'), 'position-situation : situation saisie (API extras)');
  ok(tp.includes(`Hauteur ellipsoïdale ${nb(ext1.ellipsoidal_height_m, 1)} m`), 'position-hauteur : hauteur ellipsoïdale (API extras)');
  // « Proposer au propriétaire » (base avec propriétaire et version plus récente) : fenêtre de
  // confirmation, puis « Annuler » ne crée rien (la proposition elle-même est essayée par
  // scripts/test-hub-vigie-bases.cjs et make essai-bases-vigie).
  await pm.getByRole('button', { name: 'Proposer au propriétaire' }).click();
  await f.voile().waitFor();
  ok((await f.voile().innerText()).includes('Proposer RTKC Station 2.9.0 au propriétaire de AUD1') && (await f.voile().innerText()).includes('Rien n’est envoyé à la Station avant son accord'),
    'maj-proposer : fenêtre de confirmation (version de l\'API releases)');
  await f.boutonVoile('Annuler').click();
  eq((await f.api('GET', '/api/v1/bases/AUD1/update-offers')).j.offers.length, 0, 'maj-proposer : « Annuler » ne propose rien (API)');

  // Onglets
  await f.ouvrir('/vigie/base.html#AUD1/maj', 'Mises à jour des récepteurs');
  const lo = (await f.panneau('Mises à jour des récepteurs').locator('tbody tr').first().innerText()).split('\t').map((x) => x.trim());
  eq([lo[0], lo[1], lo[2], lo[4]], ['AUD1', 'septentrio mosaic-X5 4.15.0', 'prévu', "essai de l'audit"], 'ordres-ligne : ordre de mise à jour (API orders)');
  await f.ouvrir('/vigie/base.html#AUD1/historique', 'évènements');
  const hh = await f.panneau('Historique').innerText();
  ok(hh.includes(`${ev1.events.length} évènements`), 'historique : nombre d\'évènements (API)');
  ok(hh.includes('Le journal des bases est coupé') && hh.includes('Système › Données'), 'historique : journal coupé, réglage au bon endroit');
  await f.ouvrir('/vigie/base.html#AUD1/recepteurs', 'Récepteurs');
  ok(await f.main().locator('table').count() === 1, 'onglet-recepteurs : tableau des récepteurs');

  // Écrire au propriétaire (importance « Urgent »)
  await f.bouton('Écrire au propriétaire').click();
  await f.voile().waitFor();
  await f.p.fill('#ec-texte', 'Audit : message urgent à la station.');
  await f.p.selectOption('#ec-grav', 'critical');
  await f.boutonVoile('Envoyer').click();
  await f.attendre('Message envoyé à la station.');
  const em = (await f.api('GET', '/api/v1/bases/AUD1/events?limit=100')).j.events.find((e) => e.message === 'Audit : message urgent à la station.');
  ok(em, 'ecrire : message noté par le hub (API events)');
  // Prévenir depuis la fiche : déjà prévenu dans l'heure (429)
  await f.bouton('Prévenir le propriétaire').click();
  await f.voile().waitFor();
  await f.boutonVoile('Prévenir').click();
  await f.attendreVoile('Déjà prévenu');
  ok(true, 'prevenir-fiche : limite d\'un envoi par heure dite');
  await f.boutonVoile('Fermer').click();

  // Accès et droits
  await f.ouvrir('/vigie/base.html#AUD1/acces', 'Réglages de la base');
  ok(await f.p.locator('[data-lang]:not([hidden]) #rg-qc_enabled').isDisabled(), 'reglage-qc : case éteinte pour une base locale (toujours suivie)');
  // « Utilisée par le VBS » a le sens inverse de la clé vbs_excluded : allumé, la base sert.
  for (const champ of ['ppp_enabled', 'rtk_enabled', 'ginan_enabled', 'vbs_excluded', 'vpn_required']) {
    const vbs = champ === 'vbs_excluded', id = vbs ? '#rg-vbs' : '#rg-' + champ;
    const avant = (await f.api('GET', '/api/v1/bases/AUD1')).j[champ];
    const anAvant = await f.p.locator('#vb-annonce').count() ? await f.p.locator('#vb-annonce').innerText() : null;
    await f.p.locator('[data-lang]:not([hidden]) ' + id).click();
    // Attend l'annonce de CETTE case (enregistrée ou refusée), pas celle de la case précédente : sur une
    // machine chargée, la réponse du hub peut arriver après une pause fixe.
    await f.p.waitForFunction((x) => { const e = document.getElementById('vb-annonce'); return e && e.innerText !== x; }, anAvant, { timeout: 15000 });
    await f.pause(500);
    const apres = (await f.api('GET', '/api/v1/bases/AUD1')).j[champ];
    const coche = (await f.p.locator('[data-lang]:not([hidden]) ' + id).isChecked()) !== vbs;
    const an = await f.p.locator('#vb-annonce').innerText();
    // Enregistré (relu) ou refusé par le hub, case remise comme avant : jamais un faux état affiché.
    ok((apres === !avant && coche === apres) || (/refusé/.test(an) && apres === avant && coche === avant), `reglage-${champ} : ${avant} → ${apres}, case ${coche} (« ${an.trim()} »)`);
  }
  // « Servie par NEAR » : aperçu, motif, retrait, retour (relus par l'API).
  const fv = (x) => f.p.locator('[data-lang]:not([hidden]) ' + x), near1 = async () => { const x = (await f.api('GET', '/api/v1/bases/AUD1')).j.near; return x ? [x.excluded, x.reason] : null; };
  await fv('#rg-near').click();
  await fv('#nr-ok:not([disabled])').waitFor();
  eq(await near1(), null, 'reglage-near : aperçu montré, rien d\'enregistré (API)');
  await fv('#nr-motif').fill('mât <remplacé>');
  if (await fv('#nr-compris').count()) await fv('#nr-compris').check();
  await fv('#nr-ok:not([disabled])').click();
  await fv('[data-nr-avis]').filter({ hasText: 'AUD1 retirée de NEAR.' }).waitFor();
  eq(await near1(), [true, 'mât <remplacé>'], 'reglage-near : retirée avec son motif, relue par l\'API');
  await fv('#nr-defaire').click();
  await fv('[data-nr-avis]').filter({ hasText: 'Changement annulé.' }).waitFor();
  eq([await near1(), await fv('#rg-near').isChecked()], [null, true], 'reglage-near : annulé, relu par l\'API');
  await f.p.fill('#rg-arp', '2,5');
  await f.p.selectOption('#rg-rep', 'ETRF2000');
  await f.panneau('Réglages de la base').getByRole('button', { name: 'Enregistrer' }).click();
  await f.pause(600);
  let bb = (await f.api('GET', '/api/v1/bases/AUD1')).j;
  eq([bb.arp_height_m, bb.ref_frame], [2.5, 'ETRF2000'], 'reglage-antenne : hauteur et repère relus par l\'API');
  await f.p.fill('#rg-arp', '150');
  await f.panneau('Réglages de la base').getByRole('button', { name: 'Enregistrer' }).click();
  await f.pause(300);
  ok((await f.p.locator('#vb-annonce').innerText()).includes('Hauteur invalide') && (await f.api('GET', '/api/v1/bases/AUD1')).j.arp_height_m === 2.5, 'reglage-antenne : hauteur fausse refusée, rien changé');
  await f.p.selectOption('#rg-etat', 'degraded');
  await f.bouton('Changer l’état').click();
  await f.attendre('état « Dégradée »');
  eq((await f.api('GET', '/api/v1/bases/AUD1')).j.state, 'degraded', 'etat-degradee : relu par l\'API');
  await f.p.waitForFunction(() => /Dégradée/.test((document.querySelector('[data-lang]:not([hidden]) main .ph') || {}).innerText || ''), null, { timeout: 10000 });
  ok(true, 'etat-degradee : affiché en tête (base qui diffuse, état dégradé)');
  await f.p.selectOption('#rg-etat', 'quarantine');
  await f.bouton('Changer l’état').click();
  await f.voile().waitFor();
  await f.boutonVoile('Changer l’état').click();
  await f.attendre('Remettre en service');
  eq((await f.api('GET', '/api/v1/bases/AUD1')).j.state, 'quarantine', 'etat-quarantaine : confirmé, relu par l\'API');
  await f.p.selectOption('#rg-etat', 'active');
  await f.bouton('Changer l’état').click();
  await f.attendre('Mettre en pause');
  eq((await f.api('GET', '/api/v1/bases/AUD1')).j.state, 'active', 'etat-active : relu par l\'API');
  const pa = (await f.panneau('Propriétaire et accès').innerText()).replace(/\s+/g, ' ');
  ok(pa.includes('Origine Locale (la station se connecte au hub)') && pa.includes('Adresse VPN aucune'), 'proprio-acces : origine et VPN (API)');
  eq(await f.p.locator('[data-lang]:not([hidden]) #rg-proprio option:checked').innerText(), 'proprio', 'proprio : propriétaire choisi (API owner_id)');
  const liensAutres = await f.panneau('Autres données').getByRole('link').evaluateAll((as) => as.map((x) => x.getAttribute('href')));
  ok(liensAutres.includes('signal.html') && liensAutres.includes('positions.html#ppp-bases') && !liensAutres.some((h) => /^\/#\//.test(h || '')),
    'autres : liens vers les pages Vigie (signal, PPP), aucun vers l\'ancienne interface (' + liensAutres.join(' ') + ')');
  // Base jamais validée (AUD4, « à valider ») : la pause ne contourne pas la validation (audit du 16/12).
  const etatsProposes = async () => f.p.locator('[data-lang]:not([hidden]) #rg-etat option').evaluateAll((os) => os.map((o) => o.value));
  await f.ouvrir('/vigie/base.html#AUD4/acces', 'Réglages de la base');
  eq(await etatsProposes(), ['validation', 'active', 'quarantine', 'archived'], 'validation-etats : à valider, « Dégradée » non proposée');
  await f.bouton('Mettre en pause').click();
  await f.voile().waitFor();
  await f.boutonVoile('Mettre en pause').click();
  await f.attendre('Remettre à valider');
  eq((await f.api('GET', '/api/v1/bases/AUD4')).j.state, 'quarantine', 'validation-pause : base à valider en pause, relu par l\'API');
  eq(await f.bouton('Remettre en service').count(), 0, 'validation-pause : pas de « Remettre en service » pour une base jamais validée');
  eq(await etatsProposes(), ['validation', 'quarantine', 'archived'], 'validation-etats : en pause jamais validée, ni « Active » ni « Dégradée »');
  eq((await f.api('POST', '/api/v1/bases/AUD4/state', { state: 'active' })).s, 409, 'validation-api : « active » directe refusée par le hub (409)');
  await f.bouton('Remettre à valider').click();
  await f.attendreVoile('jamais été validée');
  await f.boutonVoile('Remettre à valider').click();
  await f.attendre('Mettre en pause');
  eq((await f.api('GET', '/api/v1/bases/AUD4')).j.state, 'validation', 'validation-reprise : retour « à valider », relu par l\'API');
  await f.ctx.close();

  // ================= Rôles
  // Propriétaire : sa base seulement, situation sans la hauteur, aucun réglage d'équipe.
  const o = await session('proprio', a['mdp-comptes']);
  await o.ouvrir('/vigie/bases.html', 'AUD1');
  ok((await o.main().locator('.ph p').innerText()).startsWith('1 base en France, sur 1 dans tout le réseau.'), 'role-proprio : sa base seulement');
  ok(await o.bouton('Relier une base').count() === 0 && await o.panneau('Actions groupées').count() === 0, 'role-proprio : ni « Relier », ni actions groupées');
  await o.ouvrir('/vigie/base.html#AUD1', 'Audit Nantes');
  ok(await o.bouton('Écrire au propriétaire').count() === 0 && await o.bouton('Mettre en pause').count() === 0, 'role-proprio : ni message, ni pause');
  await o.bouton('Saisir la situation de l’antenne').click();
  await o.voile().waitFor();
  ok(await o.p.locator('#si-h').isDisabled() && (await o.voile().innerText()).includes('Seule l’équipe du hub peut la changer.'), 'role-proprio-situation : hauteur de l\'ARP non modifiable, raison dite');
  await o.p.selectOption('#si-sur', 'pylon');
  await o.boutonVoile('Enregistrer').click();
  await o.attendreVoile('Situation enregistrée');
  ok((await o.voile().innerText()).includes('Pylône, 2,5 m au-dessus du repère'), 'role-proprio-situation : message fidèle (hauteur inchangée)');
  eq([(await o.api('GET', '/api/v1/bases-extras')).j.items.find((x) => x.mountpoint === 'AUD1').situation, (await o.api('GET', '/api/v1/bases/AUD1')).j.arp_height_m], ['pylon', 2.5], 'role-proprio-situation : relue par l\'API');
  await o.boutonVoile('Fermer').click();
  await o.ouvrir('/vigie/base.html#AUD1/acces', 'Réglages de la base');
  ok((await o.texte()).includes('Votre compte voit ces réglages sans pouvoir les changer.') && await o.p.locator('[data-lang]:not([hidden]) #rg-ppp_enabled').isDisabled(), 'role-proprio-reglages : lecture seule');
  await o.ctx.close();
  // Propriétaire sans base : le hub en a, son compte n'en a pas.
  const sb = await session('sansbase', a['mdp-comptes']);
  await sb.ouvrir('/vigie/bases.html', 'Aucune base n’est rattachée à votre compte');
  ok((await sb.panneau('Liste des bases').innerText()).includes('Demandez à l’équipe de ce hub d’y rattacher la vôtre'), 'liste-vide : propriétaire sans base, alors que le hub en a (aucune dans l\'API)');
  await sb.ouvrir('/vigie/base.html', 'Aucune base choisie');
  eq(await sb.main().getByRole('link', { name: 'Revenir à la liste' }).getAttribute('href'), 'bases.html', 'fiche-sans-code : retour à la liste');
  await sb.ctx.close();
  // Lecteur : état « Diffuse depuis » (sessions permises), aucune action.
  const v = await session('lecteur', a['mdp-comptes']);
  await v.ouvrir('/vigie/base.html#AUD1', 'Audit');
  ok(/Diffuse depuis \d/.test(await v.main().locator('.ph').innerText()), 'role-lecteur : « Diffuse depuis » (API sessions permise au lecteur)');
  ok(await v.bouton('Saisir la situation de l’antenne').count() === 0 && await v.bouton('Prévenir le propriétaire').count() === 0, 'role-lecteur : aucune action');
  await v.ouvrir('/vigie/bases.html', 'AUD1');
  ok(await v.bouton('Relier une base').count() === 0 && await v.panneau('Actions groupées').count() === 0, 'role-lecteur-liste : ni « Relier », ni actions groupées');
  await v.ctx.close();
  // Opérateur : actions d'équipe, pas la liste des comptes.
  const e = await session('equipe', a['mdp-comptes']);
  await e.ouvrir('/vigie/bases.html', 'AUD1');
  ok(await e.bouton('Relier une base').count() === 1 && await e.panneau('Actions groupées').count() === 1, 'role-operateur : « Relier » et actions groupées');
  await e.ctx.close();

  // ================= Anglais et téléphone
  const en = await session('admin', a.mdp, { en: true });
  await en.ouvrir('/vigie/bases.html', 'AUD1');
  ok((await en.main().locator('.ph p').innerText()).includes('bases in France, of'), 'anglais-liste : phrase traduite');
  ok((await en.texte()).includes('Base list · France') && (await en.texte()).includes('Filter and sort'), 'anglais-liste : panneaux traduits');
  await en.ouvrir('/vigie/base.html#AUD1', 'Audit Nantes');
  const ten = await en.texte();
  ok(/Broadcasting for \d/.test(ten) && /Average signal/.test(ten) && new RegExp(nb(b1.last_qc.latency_ms_avg / 1000, 1, 'en').replace('.', '\\.') + '\\s*s').test(ten), 'anglais-fiche : état, indicateurs et nombres anglais');
  await en.ctx.close();
  const t = await session('admin', a.mdp, { vp: { width: 390, height: 844 } });
  await t.ouvrir('/vigie/bases.html', 'AUD1');
  ok(await t.main().locator('table').count() === 0 && /AUD1 Audit Nantes/.test((await t.texte()).replace(/\s+/g, ' ')), 'telephone-liste : lignes sans tableau');
  await t.ouvrir('/vigie/base.html#AUD1/recepteurs', 'Récepteurs');
  ok(await t.main().locator('table').count() === 0 && (await t.texte()).includes('mosaic-X5'), 'telephone-fiche : récepteurs en lignes');
  await t.ctx.close();
}
