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
    const voile = () => vis().locator('.ap[aria-labelledby=bm-question]');
    const fermeVoile = () => p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) .ap[aria-labelledby=bm-question]'), null, { timeout: 15000 });
    const bases = (await api('GET', '/api/v1/bases?limit=2000')).j.items;
    const regles = (await api('GET', '/api/v1/moderation/base-rules')).j;
    const extras = (await api('GET', '/api/v1/bases-extras')).j;
    const watch = (await api('GET', '/api/v1/watch')).j;
    eq(bases.length, 8, 'API : huit bases d\'essai');

    await p.goto(HUB + '/vigie/bases-moderation.html', { waitUntil: 'networkidle' });
    await attendre('BMQ1');
    eq(await main().locator('h1').innerText(), 'Modération des bases', 'titre de la page');
    // Cycle de vie : nombre de bases par état (API /bases).
    const cycle = main().locator('#bm-ensemble');
    const parEtat = s => bases.filter(b => b.state === s).length;
    for (const k of ['active', 'validation', 'degraded', 'quarantine', 'archived']) {
      eq(await cycle.locator('.rl li:has(i.' + k + ') b').innerText(), String(parEtat(k)), 'répartition réelle, ' + k);
    }
    ok((await cycle.innerText()).includes(String(bases.length - parEtat('archived'))), 'bases non archivées');
    const filtre = main().locator('.mdt-liste'), lignes = main().locator('.at > li');
    const ligne = mp => lignes.filter({ has: p.locator('.qui a', { hasText: new RegExp('^' + mp + '$') }) });
    const noms = () => lignes.locator('.qui a').allTextContents();
    const ouvrir = async mp => {
      const l = ligne(mp);
      if (await l.locator('.dt').count() === 0) await l.locator('[data-op=detail]').click();
      await l.locator('.dt').waitFor();
      return l.locator('.dt');
    };
    const action = async (mp, k) => (await ouvrir(mp)).locator('[data-op=' + k + ']');
    const oui = () => voile().locator('[data-op=oui]').click();
    const confirmer = async () => { await oui(); await fermeVoile(); };
    eq(await noms(), ['BMQ1', 'BMV1', 'BMA1', 'BMR1', 'BMH1', 'BMOK', 'BMM1'], 'ordre des urgences puis base muette');
    eq(await filtre.locator('.pmot button b').allTextContents(), ['6','1','1','1','1','1','1'], 'tous les motifs de la liste comptés');
    eq(await main().locator('.mut3 li').count(), 1, 'muette seule, dans sa liste');
    const hp = regles.findings.find(f => f.code === 'hors_plaque');
    const motifs = {
      BMQ1: ['Coupée','Montagne','41 cm','confiance 90 %','ppp : 40 sol., 0,410 m (H)'],
      BMM1: ['Dégradée','Mât au sol','Muette depuis 7 h'],
      BMA1: ['Diffuse déjà','Toit','1 560 m','156 m','erreur de saisie'],
      BMV1: ['Diffuse déjà','Essai en mer','en mer','sur un navire'],
      BMH1: ['En service','Montagne',fr(hp.deviation_mm_yr, 1) + ' mm par an','glissement'],
      BMOK: ['En service','Essai : 2 reconnexions en 1 h'], BMR1: ['En service','Littoral','accès internet instable']
    };
    for (const [mp, faits] of Object.entries(motifs)) {
      const det = await ouvrir(mp);
      const texte = (await ligne(mp).innerText()).replace(/\s+/g,' ');
      for (const fait of faits) ok(texte.includes(fait), mp + ' : ' + fait + ' dans ' + texte);
      const decision = await det.locator('div:has(> dt:text-is("Décidé par")) dd').innerText();
      if (mp === 'BMQ1' || mp === 'BMM1') {
        eq(regles.decisions[mp].by, mp === 'BMQ1' ? 'watch' : 'regles', 'origine de la décision');
        ok(decision.startsWith('automatique'), 'décision automatique dite');
      } else if (mp === 'BMH1') eq(decision, '—', 'aucune décision sur le mouvement');
      if (bases.find(b => b.mountpoint === mp).state === 'active') {
        eq(await det.locator('[data-op=remettre]').count(), 0, 'pas de remise en service sur une base active');
      }
    }
    const rg = main().locator('#bm-regles');
    for (const k of ['muette','enabled','mobile','altitude','hors_plaque','mer']) {
      eq(await rg.locator('#bw-' + k).getAttribute('aria-checked'), 'true', 'règle active ' + k);
    }
    ok((await rg.innerText()).includes('30 min') && (await rg.innerText()).includes('50 m'), 'seuils de silence et altitude');
    eq(await rg.locator('input[name=bm-action]:checked').getAttribute('data-op'), 'action-' + regles.moved_action, 'effet réel à la détection');
    const hist = main().locator('#bm-historique');
    for (const texte of ['BMQ1 active → quarantaine · position déplacée','BMM1 active → dégradée · muette 30 min']) {
      ok((await hist.innerText()).includes(texte), 'historique : ' + texte);
    }
    for (const [k, mp] of [['dep','BMQ1'],['mer','BMV1'],['alt','BMA1'],['res','BMR1'],['mvt','BMH1'],['autre','BMOK']]) {
      await filtre.locator('[data-op=filtre-' + k + ']').click();
      eq(await filtre.locator('.qui a').allTextContents(), [mp], 'motif ' + k);
    }
    await filtre.locator('[data-op=filtre-]').click();
    const recherche = filtre.locator('#bm-recherche');
    await recherche.fill('BMM1');
    eq(await noms(), ['BMM1'], 'la recherche inclut la muette une seule fois');
    await recherche.fill('introuvable');
    ok((await filtre.innerText()).includes('Aucune base ne correspond.'), 'pas de faux bilan rassurant');
    await recherche.fill('');
    await filtre.locator('.bm-filtres summary').click();
    const choisir = async (k, v) => {
      const details = filtre.locator('.bm-filtres');
      if (!await details.evaluate(e => e.open)) await details.locator('summary').click();
      await filtre.locator('#bm-' + k).selectOption(v);
    };
    const situations = {roof:'Toit',ground_mast:'Mât au sol',pylon:'Pylône',coast:'Littoral ou port',mountain:'Montagne',offshore:'En mer',mobile:'Mobile (navire)'};
    for (const [k, label] of Object.entries(situations)) {
      if (!extras.by_situation[k]) continue;
      eq(await filtre.locator('#bm-situation option[value=' + k + ']').textContent(), label, 'situation traduite');
      await choisir('situation', k);
      eq((await noms()).sort(), extras.items.filter(e => e.situation === k).map(e => e.mountpoint).sort(), 'situation ' + label);
    }
    await choisir('situation','');
    eq((await noms()).length, 7, 'situation levée');
    const pays = await filtre.locator('#bm-pays option').allTextContents();
    ok(pays.includes('France'), 'zone France proposée');
    await choisir('pays','France');
    const france = extras.items.filter(e => e.country?.name === 'France' && bases.some(b => b.mountpoint === e.mountpoint && b.state !== 'archived'));
    eq((await noms()).sort(), france.map(e => e.mountpoint).sort(), 'zone France seule');
    await choisir('pays','');
    eq((await noms()).length, 7, 'retour au monde entier');

    await (await action('BMM1','remettre')).click();
    eq(await voile().locator('#bm-question').innerText(), 'Remettre BMM1 en service ?', 'remise en service confirmée');
    await confirmer();
    eq((await api('GET','/api/v1/bases/BMM1')).j.state,'active','état rétabli relu par API');
    await attendre('BMM1 dégradée → active');
    const hrest = (await api('GET','/api/v1/moderation/base-rules')).j.history.find(e => e.mountpoint === 'BMM1' && e.to === 'active');
    eq(hrest?.by, 'operator', 'remise en service par l’équipe');
    await (await action('BMV1','valider')).click();
    await oui();
    await voile().locator('[role=alert]').waitFor();
    ok((await voile().innerText()).includes('base en mer non déclarée'), 'base en mer : refus expliqué');
    ok(await voile().locator('#bm-question').evaluate(e=>e===document.activeElement), 'refus : le clavier reste dans la confirmation');
    await p.keyboard.press('Escape');
    await fermeVoile();
    eq((await api('GET','/api/v1/bases/BMV1')).j.state, 'validation', 'base en mer : reste en validation');
    await (await action('BMR1','archiver')).click();
    await confirmer();
    eq((await api('GET','/api/v1/bases/BMR1')).j.state,'archived','archivage relu par API');

    const muette = rg.locator('#bw-muette');
    for (const on of [false,true]) {
      if (on) await muette.press('Space'); else await muette.click();
      await rg.locator('#bw-muette[aria-checked="' + on + '"]').waitFor();
      eq((await api('GET','/api/v1/moderation/base-rules')).j.rules.find(r => r.code === 'muette').enabled, on, 'règle relue après clic ou clavier');
    }
    for (const [k, etat] of [['degrader','degraded'],['quarantaine','quarantine']]) {
      await (await action('BMOK', k)).press('Enter');
      if (etat === 'quarantine') eq(await voile().locator('#bm-question').innerText(), 'Mettre BMOK en quarantaine ?', 'quarantaine confirmée');
      await confirmer();
      eq((await api('GET','/api/v1/bases/BMOK')).j.state,etat, 'clavier : ' + etat);
    }

    await rg.locator('#bm-avance summary').click();
    const seuil = rg.locator('#bw-move_crit_m');
    await seuil.fill(String(watch.config.move_warn_m * 100));
    await rg.locator('[data-op=seuils]').click();
    await attendre('Le seuil pour couper doit dépasser celui pour avertir.');
    eq((await api('GET','/api/v1/watch')).j.config.move_crit_m,watch.config.move_crit_m,'aucun seuil incohérent enregistré');
    await seuil.fill(String(watch.config.move_crit_m * 100));
    await rg.locator('#bw-sustain_min').fill('15');
    await rg.locator('[data-op=seuils]').click();
    await confirmer();
    eq((await api('GET','/api/v1/watch')).j.config.sustain_min,15,'persistance de 15 minutes relue');
    const wb = (await api('GET','/api/v1/watch/bases')).j.filter(w => w.verdict !== 'ok');
    for (const w of wb) {
      // Même une base archivée garde son diagnostic côté API jusqu'à la prochaine lecture.
      const etat = (await api('GET','/api/v1/bases/' + w.mountpoint)).j.state;
      eq(await ligne(w.mountpoint).count(), etat === 'archived' ? 0 : 1, 'diagnostic ' + w.mountpoint);
    }
    const res = main().locator('#bm-reseau');
    await res.locator('summary').click();
    eq(await res.locator('[data-station]').count(), 2, 'deux stations du réseau');
    const adopter = () => ligne('BMQ1').locator('.lg1 [data-op=adopter]').click();
    const aligner = () => res.locator('[data-op=aligner]').click();
    // Référence au repère au sol : la solution du réseau ne la remplace pas, et la page le dit.
    eq((await api('PATCH', '/api/v1/bases/BMQ1', { ref_point: 'marker' })).s, 200, 'réseau : BMQ1 déclarée au repère au sol');
    await adopter();
    await oui();
    await p.waitForFunction(() => /repère au sol.*BMQ1/.test((document.querySelector('[data-lang]:not([hidden]) .ap [role=alert]') || {}).innerText || ''), null, { timeout: 15000 });
    ok(true, 'réseau : BMQ1 seule, refus dit dans la fenêtre');
    await voile().getByRole('button', { name: 'Annuler' }).click();
    await fermeVoile();
    const q1 = (await api('GET', '/api/v1/bases/BMQ1')).j;
    eq((await api('PATCH', '/api/v1/bases/BMQ1', { ref_point: 'arp', ref_x: q1.ref_x, ref_y: q1.ref_y, ref_z: q1.ref_z })).s, 200, 'réseau : BMQ1 remise à l\'ARP avec ses coordonnées');
    await adopter();
    await voile().waitFor();
    await oui();
    await p.waitForFunction(() => /Positions adoptées 1/.test((document.getElementById('vb-annonce') || {}).innerText || ''), null, { timeout: 15000 });
    eq((await api('GET', '/api/v1/bases/BMQ1')).j.ref_source, 'réseau', 'réseau : référence de BMQ1 adoptée, relue par l\'API');
    await aligner();
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Annuler' }).click();
    await fermeVoile();
    ok(true, 'réseau : alignement de toutes les références annulable');
    // Tout aligner avec une base au repère au sol : elle reste de côté, et la page le dit.
    eq((await api('PATCH', '/api/v1/bases/BMQ1', { ref_point: 'marker' })).s, 200, 'réseau : BMQ1 remise au repère au sol');
    await aligner();
    await oui();
    await p.waitForFunction(() => /Positions adoptées 1.*repère au sol : BMQ1/.test((document.getElementById('vb-annonce') || {}).innerText || ''), null, { timeout: 15000 });
    ok(true, 'réseau : tout aligner, BMQ1 laissée de côté et nommée');
    await fermeVoile();

    // Anglais.
    await vis().locator('button.dispb').click();
    await vis().locator('[data-act="en"]').click();
    await attendre('What the hub does on its own');
    ok((await main().innerText()).includes('Base moderation') && (await main().innerText()).includes('to handle'), 'anglais : page traduite');
    // Téléphone.
    await p.setViewportSize({ width: 360, height: 800 });
    await p.goto(HUB + '/vigie/bases-moderation.html', { waitUntil: 'networkidle' });
    await attendre('BMQ1');
    ok(await main().locator('.mdt-liste').locator('table').count() === 0, 'téléphone : liste « À traiter » sans tableau');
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
    eq(await L.main().getByRole('button', { name: 'Remettre en service' }).count(), 0, 'lecteur : pas de « Rétablir »');
    eq(await L.p.locator('[data-op=seuils], [data-op=quarantaine], [data-op=regle]').count(), 0, 'lecteur : ni réglage, ni changement d\'état, ni règle');
    ok((await L.main().innerText()).includes('Lecture seule'), 'lecteur : lecture seule annoncée');
    await L.main().locator('span[role=img]').first().click();
    await L.p.waitForTimeout(300);
    eq(await L.vis().locator('.ap[aria-labelledby=bm-question]').count(), 0, 'lecteur : l\'interrupteur ne fait rien');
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
