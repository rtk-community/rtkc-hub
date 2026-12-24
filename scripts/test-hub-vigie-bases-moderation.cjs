// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Bases › Modération » (/vigie/bases-moderation.html) de l'interface Vigie, dans Chromium, contre le
// vrai hub C lancé par c/rtkc-hub/tools/essai_vigie_ui.py (groupe « moderation_bases ») sur une base
// jetable (127.0.0.1 seulement ; toute autre adresse est refusée). Politique de sécurité en mode bloquant :
// aucune violation permise, aucune erreur de script.
// Bases BMQ1 (quarantaine, déplacée), BMM1 (dégradée par la règle « muette »), BMA1 (altitude), BMV1 (en
// mer non déclarée), BMH1 (bouge autrement que sa plaque), BMOK (alerte ouverte), BMR1 (accès internet),
// BMAR (archivée), posées par essai_vigie_ui.py comme les écrivent mh-poller et la surveillance. Chaque
// chiffre affiché est comparé à la réponse de l'API ; chaque fonction est essayée et relue par l'API :
// filtres (motif, situation, zone), rétablir, archiver, refus « en mer », interrupteurs des règles (souris
// et clavier), changement d'état au clavier, surveillance automatique, adoption d'une référence réseau,
// anglais, téléphone, droits d'un lecteur et d'un propriétaire de base.
// Usage : node scripts/test-hub-vigie-bases-moderation.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-bases-moderation.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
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
const fr = (v, d) => {
  const t = Math.abs(v).toFixed(d || 0).split('.');
  return (v < 0 ? '-' : '') + t[0].replace(/\B(?=(\d{3})+(?!\d))/g, ' ') + (t[1] ? ',' + t[1] : '');
};

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function session(utilisateur, mdp, largeur) {
    const ctx = await nav.newContext({ viewport: { width: largeur || 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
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
    eq((await api('POST', '/api/v1/auth/login', { username: utilisateur, password: mdp })).s, 200, `connexion de ${utilisateur}`);
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const main = () => vis().locator('main');
    const attendre = (t) => p.waitForFunction((x) => { const m = document.querySelector('[data-lang]:not([hidden]) main'); return m && m.innerText.includes(x); }, t, { timeout: 15000 });
    return { ctx, p, api, vis, main, attendre };
  }
  try {
    const A = await session('admin', a.mdp);
    const { p, api, vis, main, attendre } = A;
    const voile = () => vis().locator('.voile');
    const fermeVoile = () => p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) .voile'), null, { timeout: 15000 });
    const bases = (await api('GET', '/api/v1/bases?limit=2000')).j.items;
    const regles = (await api('GET', '/api/v1/moderation/base-rules')).j;
    const extras = (await api('GET', '/api/v1/bases-extras')).j;
    const watch = (await api('GET', '/api/v1/watch')).j;
    eq(bases.length, 8, 'API : huit bases d\'essai');

    await p.goto(HUB + '/vigie/bases-moderation.html', { waitUntil: 'networkidle' });
    await attendre('BMQ1');
    eq(await main().locator('h1').innerText(), 'Modération des bases', 'titre de la page');
    // Cycle de vie : nombre de bases par état (API /bases).
    const cycle = main().locator('.g > section').nth(0);
    const parEtat = (s) => bases.filter((b) => b.state === s).length;
    const blocs = await cycle.locator(':scope > div:nth-child(2) > span:not([aria-hidden])').allInnerTexts();
    eq(blocs.map((x) => x.replace(/\s+/g, ' ').trim()), ['En validation ' + parEtat('validation'), 'Active ' + parEtat('active'), 'Dégradée ' + parEtat('degraded'),
      'Quarantaine ' + parEtat('quarantine'), 'Archivée ' + parEtat('archived')], 'cycle de vie : bases par état (API /bases)');
    ok((await cycle.innerText()).includes((bases.length - parEtat('archived')) + ' bases non archivées'), 'cycle de vie : bases non archivées');
    // Filtres.
    const filtre = main().locator('.g > section').nth(1);
    const groupe = (nom) => filtre.locator(`[role=group][aria-label="${nom}"] > a`);
    eq((await groupe('Motif').allInnerTexts()).map((x) => x.replace(/\s+/g, ' ').trim()),
      ['Tous 7', 'Muette 1', 'Position déplacée 1', 'Bouge autrement 1', 'Altitude incohérente 1', 'En mer 1', 'Réseau 1'], 'puces « Motif » : une base par motif');
    const sits = { roof: 'Toit', ground_mast: 'Mât au sol', pylon: 'Pylône', coast: 'Littoral ou port', mountain: 'Montagne', offshore: 'En mer', mobile: 'Mobile (navire)' };
    eq((await groupe('Situation').allInnerTexts()).map((x) => x.replace(/\s+/g, ' ').trim()),
      Object.keys(sits).filter((k) => extras.by_situation[k] > 0).map((k) => sits[k] + ' ' + extras.by_situation[k]), 'puces « Situation » : situations déclarées (API bases-extras)');
    // À traiter.
    const liste = main().locator('.g > section').nth(2);
    const lignes = liste.locator('tbody tr');
    const cellules = async () => (await lignes.evaluateAll((tr) => tr.map((r) => [...r.children].map((c) => c.innerText.trim()))));
    let c = await cellules();
    eq(c.map((r) => r[0]), ['BMQ1', 'BMM1', 'BMA1', 'BMV1', 'BMH1', 'BMOK', 'BMR1'], 'À traiter : quarantaine, dégradée, en validation, puis à regarder');
    eq(c.map((r) => r[3]), ['quarantaine', 'dégradée', 'en validation', 'en validation', 'à regarder', 'à regarder', 'à regarder'], 'À traiter : états');
    eq(c.map((r) => r[2]), ['Montagne', 'Mât au sol', 'Toit', '—', 'Montagne', '—', 'Littoral'], 'À traiter : situations déclarées');
    const hp = regles.findings.find((f) => f.code === 'hors_plaque');
    eq(c.map((r) => r[4]), ['position déplacée de 41 cm', 'muette depuis 7 h', 'altitude déclarée 1 560 m, mesurée 156 m (erreur de saisie ?)',
      'en mer : dire si la base est fixe (plateforme) ou mobile (navire)', 'bouge de ' + fr(hp.deviation_mm_yr, 1) + ' mm/an autrement que sa plaque (glissement ?)',
      'Essai : 2 reconnexions en 1 h', 'accès internet instable'], 'À traiter : motifs (surveillance, constats des règles, alerte ouverte)');
    eq(c[3][1], 'Essai en mer · Mer', 'À traiter : base en mer, hors de tout pays');
    ok(c[0][5].startsWith('automatique, ') && c[1][5].startsWith('automatique, ') && regles.decisions.BMQ1.by === 'watch' && regles.decisions.BMM1.by === 'regles',
      'À traiter : décidé par la surveillance et par la règle (API decisions)');
    eq(c[4][5], '—', 'À traiter : constat sans décision');
    eq(await liste.locator('tbody tr').nth(4).locator('button').first().isDisabled(), true, 'À traiter : « Rétablir » sans objet pour une base active');
    eq(await liste.locator('tbody tr').nth(4).locator('button').first().getAttribute('title'), 'Déjà active : rien à rétablir.', 'À traiter : « Rétablir » éteint, raison dite');
    // Règles automatiques.
    const rg = main().locator('.g > section').nth(3);
    eq(await rg.locator('button[role=switch]').evaluateAll((x) => x.map((e) => e.getAttribute('aria-label'))),
      ['Muette 30 min : activé', 'Position déplacée de plus de ' + fr(watch.config.move_warn_m * 100, 0) + ' cm : activé',
        'Bouge autrement plus de 5 mm/an, mesuré sur 120 jours : activé', 'Altitude annoncée et mesurée à plus de 50 m d’écart : activé',
        'Base mobile (navire) : activé', 'Base en mer non déclarée : activé'], 'règles : six interrupteurs allumés, seuil réel de la surveillance (API /watch)');
    ok((await rg.innerText()).includes('→ dégradée (quarantaine automatique éteinte)'), 'règles : action réelle de « position déplacée » (quarantaine automatique éteinte)');
    // Historique.
    const hist = main().locator('.g > section').nth(4);
    eq((await hist.innerText()).match(/BM..\s?: [^.]*\./g), ['BMQ1 : active → quarantaine (position déplacée).', 'BMM1 : active → dégradée (muette 30 min).'],
      'historique : changements d\'état et leur raison (API history)');

    // Filtres : motif, situation, zone.
    await groupe('Motif').filter({ hasText: 'Muette' }).click();
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main .g > section:nth-child(3)').querySelectorAll('tbody tr').length === 1);
    eq((await cellules()).map((r) => r[0]), ['BMM1'], 'puce « Muette » : BMM1 seule');
    await groupe('Motif').filter({ hasText: 'Tous' }).click();
    await groupe('Situation').filter({ hasText: 'Montagne' }).click();
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main .g > section:nth-child(3)').querySelectorAll('tbody tr').length === 2);
    eq((await cellules()).map((r) => r[0]), ['BMQ1', 'BMH1'], 'puce « Montagne » : BMQ1 et BMH1');
    await groupe('Situation').filter({ hasText: 'Montagne' }).click();
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main .g > section:nth-child(3)').querySelectorAll('tbody tr').length === 7);
    ok(true, 'puce « Montagne » à nouveau : filtre levé');
    const pays = await p.locator('#bm-zone option').evaluateAll((o) => o.map((x) => [x.value, x.textContent]));
    const fra = pays.find((x) => x[1] === 'France');
    ok(!!fra, 'zone : la France proposée');
    await p.selectOption('#bm-zone', fra[0]);
    await p.waitForFunction(() => /Monde\s*›\s*France/.test(document.querySelector('[data-lang]:not([hidden]) main .g > section:nth-child(2)').innerText));
    const dansFr = bases.filter((b) => b.state !== 'archived' && (b.country === fra[0] || ((extras.items.find((e) => e.mountpoint === b.mountpoint) || {}).country || {}).id === fra[0]));
    eq((await cellules()).length, dansFr.length, 'zone France : bases de France seulement (fil « Monde › France »)');
    await filtre.locator('nav a', { hasText: 'Monde' }).click();
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) main .g > section:nth-child(3)').querySelectorAll('tbody tr').length === 7);
    ok(true, 'fil « Monde » : retour au monde entier');

    // Rétablir BMM1 (dégradée par la règle).
    await lignes.nth(1).getByRole('button', { name: 'Rétablir' }).click();
    await voile().waitFor();
    eq(await voile().locator('h2').innerText(), 'Rétablir BMM1 ?', 'rétablir : confirmation demandée');
    await voile().getByRole('button', { name: 'Rétablir' }).click();
    await fermeVoile();
    eq((await api('GET', '/api/v1/bases/BMM1')).j.state, 'active', 'rétablir : BMM1 active, relue par l\'API');
    await p.waitForFunction(() => /BMM1 : dégradée → active/.test(document.querySelector('[data-lang]:not([hidden]) main').innerText), null, { timeout: 15000 });
    ok(true, 'historique : BMM1 dégradée → active');
    const hrest = (await api('GET', '/api/v1/moderation/base-rules')).j.history.find((e) => e.mountpoint === 'BMM1' && e.to === 'active');
    eq(hrest && hrest.by, 'operator', 'API history : rétablie par l\'équipe');
    // Refus « en mer » : BMV1 ne se valide pas.
    const lv = lignes.filter({ hasText: 'BMV1' });
    await lv.getByRole('button', { name: 'Rétablir' }).click();
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Rétablir' }).click();
    await voile().locator('[role=alert]').waitFor();
    ok((await voile().innerText()).includes('base en mer non déclarée'), 'base en mer : validation refusée par le hub, raison affichée');
    await p.keyboard.press('Escape');
    await fermeVoile();
    eq((await api('GET', '/api/v1/bases/BMV1')).j.state, 'validation', 'base en mer : reste en validation');
    // Archiver BMR1.
    await lignes.filter({ hasText: 'BMR1' }).getByRole('button', { name: 'Archiver' }).click();
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Archiver' }).click();
    await fermeVoile();
    eq((await api('GET', '/api/v1/bases/BMR1')).j.state, 'archived', 'archiver : BMR1 archivée, relue par l\'API');

    // Interrupteur « Muette 30 min » à la souris, puis rallumé au clavier.
    await rg.locator('button[role=switch]').first().click();
    await voile().waitFor();
    eq(await voile().locator('h2').innerText(), 'Couper la règle « Muette 30 min » ?', 'interrupteur : confirmation demandée');
    await voile().getByRole('button', { name: 'Couper' }).click();
    await fermeVoile();
    eq((await api('GET', '/api/v1/moderation/base-rules')).j.rules.find((r) => r.code === 'muette').enabled, false, 'interrupteur : règle « muette » coupée, relue par l\'API');
    await p.waitForFunction(() => !!document.querySelector('[data-lang]:not([hidden]) main button[role=switch][aria-checked="false"][aria-label="Muette 30 min : coupé"]'), null, { timeout: 15000 });
    ok(true, 'interrupteur : affiché coupé');
    await p.selectOption('#bm-regle', 'muette');
    await p.click('#bm-regle-btn');
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Rallumer' }).click();
    await fermeVoile();
    eq((await api('GET', '/api/v1/moderation/base-rules')).j.rules.find((r) => r.code === 'muette').enabled, true, 'clavier : règle « muette » rallumée, relue par l\'API');

    // Changement d'état au clavier : BMOK dégradée, puis en quarantaine.
    await p.selectOption('#bm-base', 'BMOK');
    await p.selectOption('#bm-etat', 'degraded');
    await p.click('#bm-appliquer');
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Confirmer' }).click();
    await fermeVoile();
    eq((await api('GET', '/api/v1/bases/BMOK')).j.state, 'degraded', 'clavier : BMOK dégradée, relue par l\'API');
    await p.selectOption('#bm-base', 'BMOK');
    await p.selectOption('#bm-etat', 'quarantine');
    await p.click('#bm-appliquer');
    await voile().waitFor();
    eq(await voile().locator('h2').innerText(), 'Mettre BMOK en quarantaine ?', 'clavier : quarantaine confirmée à part');
    await voile().getByRole('button', { name: 'Quarantaine' }).click();
    await fermeVoile();
    eq((await api('GET', '/api/v1/bases/BMOK')).j.state, 'quarantine', 'clavier : BMOK en quarantaine, relue par l\'API');

    // Surveillance automatique : seuils refusés, puis persistance enregistrée.
    await p.fill('#bw-move_crit_m', '0.01');
    await p.click('#bw-enregistrer');
    await p.locator('#vb-annonce').waitFor();
    ok((await p.locator('#vb-annonce').innerText()).includes('seuil de quarantaine'), 'surveillance : seuils incohérents refusés avant l\'envoi');
    eq((await api('GET', '/api/v1/watch')).j.config.move_crit_m, watch.config.move_crit_m, 'surveillance : rien d\'enregistré');
    await p.goto(HUB + '/vigie/bases-moderation.html', { waitUntil: 'networkidle' });
    await attendre('BMQ1');
    await p.fill('#bw-sustain_min', '15');
    await p.click('#bw-enregistrer');
    await p.waitForFunction(() => /Surveillance automatique enregistrée/.test((document.getElementById('vb-annonce') || {}).innerText || ''), null, { timeout: 15000 });
    eq((await api('GET', '/api/v1/watch')).j.config.sustain_min, 15, 'surveillance : persistance 15 min, relue par l\'API');
    // Anomalies.
    const ano = main().locator('section', { hasText: 'Anomalies détectées' });
    const wb = (await api('GET', '/api/v1/watch/bases')).j.filter((w) => w.verdict !== 'ok');
    eq(await ano.locator('tbody tr').count(), wb.length, 'anomalies : une ligne par diagnostic non conforme (API watch/bases)');
    ok((await ano.innerText()).includes('ppp : 40 sol., 0,410 m (H)') && (await ano.innerText()).includes('confiance 90 %'), 'anomalies : indices et confiance');
    // Réseau de lignes de base : adopter BMQ1.
    const res = main().locator('section', { hasText: 'Réseau de lignes de base' });
    eq(await res.locator('tbody tr').count(), 2, 'réseau : deux stations (API /network)');
    // Référence au repère au sol : la solution du réseau ne la remplace pas, et la page le dit.
    eq((await api('PATCH', '/api/v1/bases/BMQ1', { ref_point: 'marker' })).s, 200, 'réseau : BMQ1 déclarée au repère au sol');
    await res.getByRole('button', { name: 'Adopter' }).click();
    await voile().getByRole('button', { name: 'Adopter' }).click();
    await p.waitForFunction(() => /repère au sol.*BMQ1/.test((document.querySelector('[data-lang]:not([hidden]) #bm-err') || {}).innerText || ''), null, { timeout: 15000 });
    ok(true, 'réseau : BMQ1 seule, refus dit dans la fenêtre');
    await voile().getByRole('button', { name: 'Annuler' }).click();
    await fermeVoile();
    const q1 = (await api('GET', '/api/v1/bases/BMQ1')).j;
    eq((await api('PATCH', '/api/v1/bases/BMQ1', { ref_point: 'arp', ref_x: q1.ref_x, ref_y: q1.ref_y, ref_z: q1.ref_z })).s, 200, 'réseau : BMQ1 remise à l\'ARP avec ses coordonnées');
    await res.getByRole('button', { name: 'Adopter' }).click();
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Adopter' }).click();
    await p.waitForFunction(() => /1 référence alignée/.test((document.getElementById('vb-annonce') || {}).innerText || ''), null, { timeout: 15000 });
    eq((await api('GET', '/api/v1/bases/BMQ1')).j.ref_source, 'réseau', 'réseau : référence de BMQ1 adoptée, relue par l\'API');
    await res.getByRole('button', { name: 'Aligner les références sur le réseau' }).click();
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Annuler' }).click();
    await fermeVoile();
    ok(true, 'réseau : alignement de toutes les références annulable');
    // Tout aligner avec une base au repère au sol : elle reste de côté, et la page le dit.
    eq((await api('PATCH', '/api/v1/bases/BMQ1', { ref_point: 'marker' })).s, 200, 'réseau : BMQ1 remise au repère au sol');
    await res.getByRole('button', { name: 'Aligner les références sur le réseau' }).click();
    await voile().getByRole('button', { name: /^Aligner/ }).click();
    await p.waitForFunction(() => /1 référence alignée.*repère au sol : BMQ1/.test((document.getElementById('vb-annonce') || {}).innerText || ''), null, { timeout: 15000 });
    ok(true, 'réseau : tout aligner, BMQ1 laissée de côté et nommée');
    await fermeVoile();

    // Anglais.
    await vis().locator('button.dispb').click();
    await vis().locator('[data-act="en"]').click();
    await attendre('Automatic rules');
    ok((await main().innerText()).includes('Base moderation') && (await main().innerText()).includes('To handle'), 'anglais : page traduite');
    // Téléphone.
    await p.setViewportSize({ width: 360, height: 800 });
    await p.goto(HUB + '/vigie/bases-moderation.html', { waitUntil: 'networkidle' });
    await attendre('BMQ1');
    ok(await main().locator('.g > section').nth(2).locator('table').count() === 0, 'téléphone : liste « À traiter » sans tableau');
    ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : aucun défilement de côté');
    await A.ctx.close();

    // Lecteur et propriétaire de base.
    const B = await session('admin', a.mdp);
    for (const [u, r] of [['lecteur.moder', 'viewer'], ['proprio.moder', 'owner']]) {
      eq((await B.api('POST', '/api/v1/users', { username: u, password: 'MotDePasseFactice-0012', role: r })).s, 200, `compte ${u} (${r}) créé par l'API`);
    }
    await B.ctx.close();
    const L = await session('lecteur.moder', 'MotDePasseFactice-0012');
    await L.p.goto(HUB + '/vigie/bases-moderation.html', { waitUntil: 'networkidle' });
    await L.attendre('BMQ1');
    eq(await L.main().getByRole('button', { name: 'Rétablir' }).count(), 0, 'lecteur : pas de « Rétablir »');
    eq(await L.p.locator('#bw-enregistrer, #bm-appliquer, #bm-regle-btn').count(), 0, 'lecteur : ni réglage, ni changement d\'état, ni règle');
    ok((await L.main().innerText()).includes('Lecture seule'), 'lecteur : lecture seule annoncée');
    await L.main().locator('span[role=img]').first().click();
    await L.p.waitForTimeout(300);
    eq(await L.vis().locator('.voile').count(), 0, 'lecteur : l\'interrupteur ne fait rien');
    await L.ctx.close();
    const P = await session('proprio.moder', 'MotDePasseFactice-0012');
    eq((await P.api('GET', '/api/v1/moderation/base-rules')).s, 403, 'propriétaire : règles refusées par l\'API');
    await P.p.goto(HUB + '/vigie/bases-moderation.html', { waitUntil: 'networkidle' });
    await P.attendre('Réservé à l’équipe du réseau');
    ok(!(await P.main().innerText()).includes('BMQ1'), 'propriétaire : aucune base du réseau montrée');
    eq(await P.vis().locator('a[href="bases-moderation.html"]').count(), 0, 'propriétaire : pas de lien vers la modération');
    await P.ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-bases-moderation : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
