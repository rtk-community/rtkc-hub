// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Accueil » de l'interface Vigie (/vigie/accueil.html), dans Chromium, contre le vrai hub C
// lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable, avec un faux caster dont
// l'essai écrit la liste des sources qui diffusent (127.0.0.1 seulement ; toute autre adresse est
// refusée). Politique de sécurité en mode bloquant : aucune violation ni erreur de script permise.
// Vérifie : la connexion ouvre l'accueil ; hub vide (états vides des maquettes) ; bases, inscription
// (alerte), rapport de l'agent du serveur et collecte de disponibilité créés par l'API du hub, puis
// relus par la page à son rechargement automatique (30 s) ; chaque bloc comparé aux réponses de
// l'API ; recherche (clavier), zoom de la carte, liste par zone, boutons vers les pages de travail ;
// hub injoignable (bandeau de la coquille, puis retour) ; anglais ; téléphone (360 px).
// Usage : node scripts/test-hub-vigie-accueil.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         --caster DOSSIER_DU_FAUX_CASTER --jeton-agent JETON_DE_L_AGENT_SERVEUR
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const fs = require('fs');
const path = require('path');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.caster || !a['jeton-agent'] || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-accueil.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --caster DOSSIER --jeton-agent JETON');
    process.exit(2);
  }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) {
  n++;
  assert.strictEqual(obtenu, attendu, quoi + ' : « ' + obtenu + ' »');
  console.log('ok    ' + quoi);
}
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
}
const nb = (x) => x.toLocaleString('fr-FR').replace(/\u202f/g, ' ');
// Octets comme la page : o, ko, Mo… en français, B, kB, MB… en anglais (une décimale au-delà de l'octet).
function octets(o, lg) {
  const u = lg === 'en' ? ['B', 'kB', 'MB', 'GB', 'TB'] : ['o', 'ko', 'Mo', 'Go', 'To'];
  let i = 0;
  while (o >= 1e3 && i < u.length - 1) { o /= 1e3; i++; }
  const s = i ? o.toFixed(1) : String(Math.round(o));
  return (lg === 'en' ? s : s.replace('.', ',')) + ' ' + u[i];
}

// Bases créées par l'essai : point de montage, pays, latitude, longitude, diffuse (faux caster).
const BASES = [
  ['ESS1', 'FRA', 48.11, -1.68, true],
  ['ESS2', 'FRA', 45.76, 4.84, true],
  ['ESS3', 'BEL', 50.85, 4.35, true],
  ['ESS4', 'CAN', 46.81, -71.21, true],
  ['ESS5', 'SEN', 14.72, -17.47, false],
];

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const ACCUEIL = HUB + '/vigie/accueil.html';
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  function caster(enDirect) {
    const src = {};
    enDirect.forEach((mp, i) => { src['s' + i] = { mountpoint: mp, state: 'RUNNING', type: 'source' }; });
    fs.writeFileSync(path.join(a.caster, 'livesources.json'), JSON.stringify({ LOCAL: { hostname: 'caster', livesources: src } }));
  }
  async function contexte(largeur, etat) {
    const ctx = await nav.newContext({ viewport: { width: largeur, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', storageState: etat });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  async function page(ctx) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    return p;
  }
  const vis = (p) => p.locator('[data-lang]:not([hidden])');
  const main = (p) => vis(p).locator('main');
  const carte = (p, titre) => main(p).locator('section.p').filter({ has: p.locator('h2', { hasText: titre }) }).first();
  const texte = async (loc) => (await loc.innerText()).replace(/\s+/g, ' ').trim();
  async function api(p, methode, chemin, corps, entetes) {
    return p.evaluate(async ({ methode, chemin, corps, entetes }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: Object.assign({ 'content-type': 'application/json' }, entetes || {}), body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps, entetes });
  }
  async function attendreTexte(p, re) {
    await p.waitForFunction((src) => new RegExp(src).test((document.querySelector('[data-lang]:not([hidden]) main') || {}).textContent || ''), re.source, { timeout: 20000 });
  }

  caster([]);
  // 1. Connexion : la page de connexion ouvre l'accueil Vigie.
  let ctx = await contexte(1440);
  let p = await page(ctx);
  await p.clock.install();
  await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
  await p.fill('#login-id', 'admin');
  await p.fill('#login-mdp', a.mdp);
  const vers = p.waitForURL(ACCUEIL, { timeout: 15000 });
  await p.press('#login-mdp', 'Enter');
  await vers;
  eq(new URL(p.url()).pathname, '/vigie/accueil.html', 'connexion : l\'accueil Vigie s\'ouvre');
  await main(p).locator('section.p').first().waitFor();
  eq(await p.title(), 'RTKC Hub — Accueil', 'titre de l\'onglet');
  ok(await vis(p).locator('nav a[aria-current="page"], .tabs a[aria-current="page"]').count() >= 1, 'onglet « Accueil » marqué');

  // 2. Hub vide : états vides des maquettes, jamais un zéro inventé.
  let t = await texte(main(p));
  ok(/Rien encore enregistré/.test(t), 'hub vide : « Rien encore enregistré »');
  ok(/Le nombre de bases qui diffusent apparaîtra ici/.test(t), 'hub vide : bandeau (maquette des états vides)');
  // Lien « Activer dans Système › Données » seulement si cette page Vigie est dans le programme
  // (l'ancienne interface n'a pas ce réglage : sinon le lien mènerait à une page absente).
  const sysDonnees = await p.evaluate(() => Vigie.faite('systeme-donnees.html'));
  eq(await main(p).locator('a[href="systeme-donnees.html"]').count() >= 1, sysDonnees, 'disponibilité : désactivée par défaut, lien vers Système › Données seulement si la page existe');
  ok(/Désactivé/.test(t), 'disponibilité : « Désactivé »');
  ok(/Aucune alerte en cours/.test(t), 'hub vide : aucune alerte');
  ok(/Station d.essai Nord/.test(t), 'appairages écrits par l\'essai déjà affichés');
  ok(!/NaN|undefined|null|Infinity/.test(t), 'hub vide : aucun « NaN », « undefined » ni « null »');

  // 3. Données créées par l'API du hub : bases, inscription (alerte), agent du serveur, collecte.
  for (const [mp, pays, lat, lon] of BASES) {
    const r = await api(p, 'POST', '/api/v1/bases', { mountpoint: mp, identifier: 'Lieu ' + mp, country: pays, lat, lon, origin: 'local', state: 'active' });
    ok(r.s === 200 || r.s === 201, `base ${mp} créée (${r.s})`);
  }
  const ouvre = await api(p, 'PUT', '/api/v1/register/settings', { enabled: true });
  ok(ouvre.s === 200, `inscription sans compte ouverte par l'administrateur (${ouvre.s})`);
  const ins = await api(p, 'POST', '/api/v1/register', { mountpoint: 'ESS6', identifier: 'Lieu ESS6', lat: 47.2, lon: -1.55, country: 'FRA' });
  ok(ins.s === 200 && ins.j && ins.j.state === 'validation', 'inscription publique : base en validation');
  caster(BASES.filter((b) => b[4]).map((b) => b[0]));
  // Sauvegarde d'il y a une heure, bornée au début du jour UTC (fuseau de l'essai, TZ=UTC : voir HORLOGE
  // dans tools/essai_vigie_ui.py) : elle reste dans la journée du lancement, à toute heure.
  const nuit = new Date(Math.max(Date.now() - 3600e3, Math.floor(Date.now() / 864e5) * 864e5 + 60e3)).toISOString();
  const rap = await api(p, 'POST', '/api/v1/host/report', { cpu_pct: 23, mem_used_pct: 41, disk_used_pct: 81, inventory: { backup: { configured: true, ok: true, at_utc: nuit } } }, { 'x-host-token': a['jeton-agent'] });
  ok(rap.s === 200, `rapport de l'agent du serveur reçu (${rap.s})`);
  const col = await api(p, 'PUT', '/api/v1/collectes/disponibilite', { enabled: true });
  ok(col.s === 200, `collecte de disponibilité allumée (${col.s})`);

  // 4. Rechargement automatique (30 s) : la page relit le hub sans être rechargée.
  await p.clock.runFor(30500);
  await attendreTexte(p, /Le réseau diffuse : 4 bases sur 6\./);
  ok(true, 'rechargement automatique au bout de 30 s : « Le réseau diffuse : 4 bases sur 6. »');
  eq(new URL(p.url()).pathname, '/vigie/accueil.html', 'même page (pas de rechargement complet)');

  // 5. Chaque bloc comparé aux réponses du hub.
  const live = (await api(p, 'GET', '/api/v1/bases-live')).j;
  const ov = (await api(p, 'GET', '/api/v1/overview')).j;
  const alertes = (await api(p, 'GET', '/api/v1/alerts?open=true&limit=200')).j;
  const reglages = (await api(p, 'GET', '/api/v1/caster/settings')).j;
  const appair = (await api(p, 'GET', '/api/v1/pairing')).j;
  eq(live.bases_live, 4, 'hub : 4 bases diffusent');
  eq(live.bases_total, 6, 'hub : 6 bases');
  const hero = main(p).locator('section').first();
  eq(await texte(hero.locator('h1')), `Le réseau diffuse : ${live.bases_live} bases sur ${live.bases_total}.`, 'bandeau : titre d\'après /api/v1/bases-live');
  const muettes = live.items.filter((x) => x.live === false).map((x) => x.mountpoint);
  t = await texte(hero);
  ok(t.includes(`${muettes.length} bases sont muettes`), `bandeau : ${muettes.length} bases muettes`);
  const enValidation = (ov.bases_by_state && ov.bases_by_state.validation) || 0;
  eq(enValidation, 1, 'hub : 1 base en validation');
  ok(t.includes('1 attend votre validation') || t.includes('1 base à valider'), 'bandeau : base à valider');
  ok(/en direct · \d\d:\d\d:\d\d/.test(t), 'bandeau : « en direct » et heure de lecture');
  ok(t.includes('Bases actives') && t.includes(`${live.bases_live} sur ${live.bases_total}`), 'indicateur « Bases actives »');
  ok(!/Désactivé : disponibilité/.test(await texte(main(p))), 'disponibilité allumée : plus l\'état « Désactivé »');

  const zones = carte(p, 'Bases par zone');
  t = await texte(zones);
  ok(/Europe ■ 1 ▲ 1 4/.test(t) || /Europe.*4/.test(t), 'bases par zone : Europe, 4 bases');
  ok(/France.*3/.test(t) && /Belgique.*1/.test(t), 'bases par zone : France 3, Belgique 1 (pays du hub)');
  ok(t.includes('Total, 3 continents, 4 pays') && /6$/.test(t.replace(/ ■ muettes.*$/, '')), 'bases par zone : total, 3 continents, 4 pays, 6 bases');

  const al = carte(p, 'Alertes');
  t = await texte(al);
  const aIns = alertes.find((x) => x.mountpoint === 'ESS6');
  ok(aIns && t.includes(aIns.message) && t.includes('Inscription · ESS6'), 'alertes : message et source du hub (« ' + (aIns && aIns.message) + ' »)');
  ok(t.includes(alertes.length + ' en cours'), `alertes : ${alertes.length} en cours`);
  // Ordre : par importance (critique, avertissement, information), puis la plus récente d'abord.
  const RANG = { critical: 0, warning: 1, info: 2 }, rang = (x) => (x.level in RANG ? RANG[x.level] : 3);
  const tri = alertes.slice().sort((x, y) => rang(x) - rang(y) || Date.parse(y.opened_at) - Date.parse(x.opened_at)).slice(0, 3);
  const pos = tri.map((x) => t.indexOf(x.message));
  ok(pos.every((x, i) => x >= 0 && (i === 0 || x > pos[i - 1])), 'alertes : ordre par importance puis date (' + tri.map((x) => x.level).join(', ') + ')');
  // Codes des messages, propres au hub C : seulement avec ?codes=1 ; sans, la réponse reste celle du hub Rust.
  ok(alertes.every((x) => !('msg_code' in x) && !('params' in x)), 'alertes sans ?codes=1 : aucun champ ajouté (parité avec le Rust)');
  const alertesC = (await api(p, 'GET', '/api/v1/alerts?open=true&limit=200&codes=1')).j;
  const cIns = alertesC.find((x) => x.mountpoint === 'ESS6');
  ok(cIns && cIns.msg_code === 'base.inscription' && Array.isArray(cIns.params) && cIns.message === aIns.message, 'alertes avec ?codes=1 : code « base.inscription », texte du hub gardé');
  const veilleC = await api(p, 'GET', '/api/v1/watch/bases?codes=1');
  ok(veilleC.s === 200 && Array.isArray(veilleC.j) && veilleC.j.every((w) => !w.summary_code || typeof w.summary_code === 'string'), 'surveillance avec ?codes=1 : réponse lue');

  const mu = carte(p, 'Bases muettes');
  t = await texte(mu);
  ok(muettes.every((m) => t.includes(m)) && t.includes('ESS5') && !t.includes('ESS1'), 'bases muettes : celles du hub, sans les bases qui diffusent');
  ok(t.includes('Sénégal'), 'bases muettes : pays de la base');

  const ap = carte(p, 'Appairages en attente');
  t = await texte(ap);
  const enAttente = appair.requests.filter((r) => r.state === 'pending');
  ok(enAttente.length === 2 && enAttente.every((r) => t.includes(r.name) && t.includes(r.proposed[0])), 'appairages : demandes en attente du hub');
  ok(t.includes('Unicore UM980') && t.includes('récepteur non indiqué'), 'appairages : récepteurs annoncés');
  ok(!/[A-Z0-9]{4}-[A-Z0-9]{4}/.test(t) && !t.includes('••••-••••') && t.includes('Voir les demandes'), 'appairages sans code ni faux champ');

  const ca = carte(p, 'Caster');
  t = await texte(ca);
  // Ports ouverts aux rovers et aux sources (rôles « ntrip » et « public »), sans doublon.
  const ports = [...new Set(reglages.ports.filter((x) => x.role === 'ntrip' || x.role === 'public').map((x) => x.port + (x.tls ? ' (TLS)' : '')))].join(' · ');
  ok(ports && t.includes('Ports ' + ports), 'caster : ports d\'après /api/v1/caster/settings (' + ports + ')');
  ok(t.includes('Refus depuis 1 h non disponible'), 'caster : refus non disponibles (aucune donnée dans le hub)');
  const sessions = ov.sessions_open || {};
  ok(t.includes(`${sessions.client || 0} rovers · ${sessions.source || 0} sources`), 'caster : sessions ouvertes d\'après /api/v1/overview');

  const se = carte(p, 'Serveur et secours');
  t = await texte(se);
  ok(t.includes('Processeur 23 %') && t.includes('Mémoire 41 %') && t.includes('Disque 81 %'), 'serveur : processeur, mémoire, disque de l\'agent');
  ok(/Dernière sauvegarde (cette nuit )?\d\d:\d\d/.test(t), 'serveur : dernière sauvegarde de l\'agent');
  ok(t.includes('Machine de secours non configurée'), 'serveur : machine de secours non configurée');
  ok(!/NaN|undefined|null/.test(await texte(main(p))), 'aucun « NaN », « undefined » ni « null »');

  // Sous les panneaux de la maquette : débits en direct, contrôle qualité, trafic, transformations.
  t = await texte(carte(p, 'Débits en direct'));
  ok(t.includes('Débit entrant') && t.includes('Débit sortant') && t.includes('En attente des mesures en direct'), 'débits en direct : en attente tant que le WebSocket n\'a rien envoyé');
  t = await texte(carte(p, 'Contrôle qualité'));
  ok(t.includes(nb(ov.qc_monitored) + ' base') && t.includes('score moyen, 5 dernières minutes : ' + (ov.qc_score_avg === null ? '—' : nb(ov.qc_score_avg))), 'contrôle qualité d\'après /api/v1/overview');
  t = await texte(carte(p, 'Trafic sur 24 heures'));
  const tr = ov.traffic_24h || {};
  ok(t.includes(octets(tr.tx_bytes, 'fr')) && t.includes('reçu des sources : ' + octets(tr.rx_bytes, 'fr')), 'trafic sur 24 h d\'après /api/v1/overview (' + octets(tr.tx_bytes, 'fr') + ')');
  t = await texte(carte(p, 'Transformations actives'));
  ok(t.includes(nb(ov.transforms)), 'transformations actives d\'après /api/v1/overview');
  // Page Vigie si elle est intégrée au hub (pages.js, Vigie.faite), sinon la page de l'ancienne interface.
  const faite = (nom) => p.evaluate((n) => Vigie.faite(n), nom);
  for (const [titre, page, ad] of [['Contrôle qualité', 'signal.html', '/#/monitoring'], ['Trafic sur 24 heures', 'statistiques.html', '/#/stats'],
    ['Transformations actives', 'transformations.html', '/#/relais']]) {
    const attendu = await faite(page) ? page : ad;
    eq(await carte(p, titre).locator('a').last().getAttribute('href'), attendu, `« ${titre} » mène à sa page (${attendu})`);
  }

  // 6. Recherche au clavier : le curseur reste dans le champ, la base trouvée ouvre sa fiche.
  await p.focus('#zq');
  await p.keyboard.type('ess5');
  eq(await p.evaluate(() => document.activeElement && document.activeElement.id), 'zq', 'recherche : le curseur reste dans le champ');
  eq(await p.inputValue('#zq'), 'ess5', 'recherche : texte gardé');
  t = await texte(carte(p, 'Bases par zone'));
  ok(t.includes('1 base trouvée') && t.includes('ESS5'), 'recherche : 1 base trouvée');
  await p.fill('#zq', 'Sénégal');
  t = await texte(carte(p, 'Bases par zone'));
  ok(t.includes('1 base trouvée'), 'recherche par pays');
  const ficheEss5 = await faite('base.html') ? '/vigie/base.html#ESS5' : '/#/bases/ESS5';
  let v = p.waitForURL(HUB + ficheEss5);
  await carte(p, 'Bases par zone').locator('a', { hasText: 'ESS5' }).click();
  await v;
  ok(true, `base trouvée : sa fiche (${ficheEss5})`);

  // L'accueil interroge le hub en continu. Vérifier la réponse visible
  // des six bases avant le prochain geste, y compris avant de couper le lien.
  async function revenirAccueil() {
    await p.goto(ACCUEIL);
    await attendreTexte(p, /Le réseau diffuse : 4 bases sur 6\./);
  }
  // 7. Carte : zoom sur un continent, puis sur un pays ; chemin pour revenir.
  await revenirAccueil();
  const cm = () => carte(p, 'Carte du réseau');
  await cm().locator('svg').first().waitFor();
  ok((await texte(cm())).includes('vue Monde'), 'carte : vue Monde');
  // Le nombre au centre du cercle reçoit le clic, comme le cercle (groupe entier).
  await cm().locator('svg circle[style="fill:var(--p);stroke:var(--ok)"]').first().click({ force: true });
  await attendreTexte(p, /vue (Europe|Amérique du Nord|Afrique)/);
  ok(true, 'carte : un clic sur un groupe zoome sur le continent');
  await cm().locator('nav a').first().click();
  await attendreTexte(p, /vue Monde/);
  ok(true, 'carte : retour au monde par le chemin');
  await carte(p, 'Bases par zone').locator('a', { hasText: 'France' }).first().click();
  await attendreTexte(p, /vue France/);
  ok(true, 'bases par zone : un pays zoome la carte sur ce pays');

  // 8. Boutons vers les pages de travail (ancienne interface tant que la page Vigie manque).
  for (const [quoi, ou, page, ancienne] of [['1 base à valider', 0, 'bases-moderation.html', '/#/bases/moderation'],
    ['Toutes les alertes', 'Alertes', 'alertes.html', '/#/alertes'], ['Voir les demandes', 'Appairages en attente', 'appairages.html', '/#/bases/appairages']]) {
    await revenirAccueil();
    const zone = ou === 0 ? main(p).locator('section').first() : carte(p, ou);
    const ad = await faite(page) ? '/vigie/' + page : ancienne;
    v = p.waitForURL(HUB + ad);
    await zone.locator('button', { hasText: quoi }).click();
    await v;
    ok(true, `« ${quoi} » → ${ad}`);
  }

  // 9. Hub injoignable : bandeau de la coquille, chiffres gardés et grisés, puis retour.
  await revenirAccueil();
  await p.route('**/api/v1/**', (r) => r.abort('connectionrefused'));
  await p.clock.runFor(30500);
  await vis(p).locator('.offbar').waitFor({ timeout: 20000 });
  t = await texte(vis(p));
  ok(/Le réseau diffuse : 4 bases sur 6\./.test(t), 'injoignable : dernières valeurs gardées');
  ok(!/en direct ·/.test(t), 'injoignable : plus « en direct »');
  ok(await vis(p).locator('.stale').count() === 1, 'injoignable : contenu grisé (maquette accueil-injoignable)');
  await p.unroute('**/api/v1/**');
  await p.clock.runFor(5500);
  await vis(p).locator('.offbar').waitFor({ state: 'detached', timeout: 20000 });
  ok(/en direct ·/.test(await texte(vis(p))), 'hub revenu : bandeau retiré, « en direct »');
  const etat = await ctx.storageState();
  await ctx.close();

  // 10. Anglais.
  ctx = await contexte(1440, etat);
  await ctx.addInitScript(() => localStorage.setItem('rtkc.lang', 'en'));
  p = await page(ctx);
  // Une mesure en direct du WebSocket (l'essai n'a pas de poller) : 80 kbit/s reçus, 640 envoyés.
  await p.routeWebSocket('**/api/v1/ws', (ws) => {
    ws.send(JSON.stringify({ type: 'live', caster_up: true, kbps_in: 80, kbps_out: 640, sources: 4, clients: 2 }));
  });
  await p.goto(ACCUEIL);
  await main(p).locator('h1').waitFor();
  eq(await texte(main(p).locator('h1')), 'The network is broadcasting: 4 bases out of 6.', 'anglais : titre');
  t = await texte(main(p));
  ok(t.includes('Bases by area') && t.includes('Silent bases') && t.includes('Registration · ESS6'), 'anglais : blocs et source traduits');
  ok(t.includes('new base awaiting approval') && !t.includes('nouvelle base en validation'), 'anglais : message du hub traduit (code base.inscription)');
  await carte(p, 'Live data rates').locator('svg[role="img"]').waitFor();
  t = await texte(carte(p, 'Live data rates'));
  ok(t.includes('Incoming rate 10.0 kB/s') && t.includes('Outgoing rate 80.0 kB/s'), 'anglais : débits en direct en unités anglaises (kB/s)');
  ok((await texte(carte(p, 'Caster'))).includes('Outgoing rate 80.0 kB/s'), 'anglais : débit sortant du caster en kB/s');
  ok((await texte(carte(p, 'Traffic over 24 hours'))).includes(octets(ov.traffic_24h.tx_bytes, 'en')), 'anglais : trafic en octets anglais (B, kB, MB)');
  await ctx.close();

  // 11. Téléphone (360 px) : rien ne déborde, bases muettes en liste.
  ctx = await contexte(360, etat);
  p = await page(ctx);
  await revenirAccueil();
  await main(p).locator('h1').waitFor();
  ok(await p.evaluate(() => document.documentElement.scrollWidth) <= 360, 'téléphone : rien ne déborde à 360 px');
  ok(await carte(p, 'Bases muettes').locator('table').count() === 0, 'téléphone : bases muettes en liste (maquette téléphone)');
  // Appairages : la colonne du nom (Station) garde une largeur lisible (recette du 17/12 : écrasée).
  const largeurs = await carte(p, 'Appairages en attente').evaluate((c) =>
    [...c.querySelectorAll('div[style*="border-top"] > div')].map((d) => Math.round(d.getBoundingClientRect().width)));
  ok(largeurs.length === 2 && largeurs.every((w) => w >= 100), 'téléphone : colonne du nom des appairages lisible (' + largeurs.join(', ') + ' px, 100 au moins : largeur de la maquette téléphone)');
  // Partie ajoutée (protocole v2) : un seul commentaire vigie:ajouts, enfant direct de main, suivi
  // d'une grille des fonctions de l'ancien accueil ; les panneaux de la maquette restent avant.
  const struct = await p.evaluate(() => {
    const m = document.querySelector('[data-lang]:not([hidden]) main');
    const com = [...m.childNodes].filter((x) => x.nodeType === 8 && x.nodeValue.trim() === 'vigie:ajouts');
    const tous = document.createTreeWalker(document.body, NodeFilter.SHOW_COMMENT);
    let n = 0;
    for (let x = tous.nextNode(); x; x = tous.nextNode()) if (x.nodeValue.trim() === 'vigie:ajouts' && x.parentNode.closest('[data-lang]:not([hidden])')) n++;
    const apres = com.length ? com[0].nextElementSibling : null;
    const h2 = (g) => (g ? [...g.querySelectorAll(':scope > section.p h2')].map((h) => h.textContent.trim()) : []);
    return { n, direct: com.length, avant: h2(m.querySelector(':scope > .g')), apres: apres && apres.classList.contains('g') ? h2(apres) : null };
  });
  eq(struct.n, 1, 'partie ajoutée : un seul commentaire vigie:ajouts');
  eq(struct.direct, 1, 'partie ajoutée : commentaire enfant direct de main');
  eq(JSON.stringify(struct.apres), JSON.stringify(['Débits en direct', 'Contrôle qualité', 'Trafic sur 24 heures', 'Transformations actives']), 'partie ajoutée : débits, contrôle qualité, trafic, transformations après le commentaire');
  ok(!struct.avant.includes('Débits en direct') && struct.avant.includes('Serveur et secours'), 'partie ajoutée : aucun bloc ajouté parmi les panneaux de la maquette');
  // Passage téléphone → ordinateur : la page est réécrite (bases muettes en tableau) une fois la largeur posée.
  await p.setViewportSize({ width: 1440, height: 900 });
  await carte(p, 'Bases muettes').locator('table').waitFor({ timeout: 5000 });
  ok(true, 'téléphone → ordinateur : bases muettes en tableau après le changement de largeur');
  await ctx.close();

  await nav.close();
  eq(violations.length, 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.join(' | ') : ''));
  console.log(`test-hub-vigie-accueil : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
