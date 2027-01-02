// SPDX-License-Identifier: AGPL-3.0-or-later
// Hub qu'on vient d'installer : mode démonstration éteint, aucune base, aucun rover. Toutes les pages du
// menu de l'interface Vigie, dans Chromium, contre le vrai hub C lancé par
// c/rtkc-hub/tools/essai_vigie_ui.py (groupe_hub_vide) sur une base jetable (127.0.0.1 seulement ; toute
// autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise.
// La liste des pages est lue dans le menu lui-même, onglets internes des pages compris (Ginan) : une page
// ajoutée est parcourue sans rien changer ici.
// Sur chaque page, en français à 1440 px puis en anglais à 390 px :
//   - servie, titrée, sans erreur de script, sans réponse d'erreur imprévue du hub ;
//   - rien ne reste en chargement, aucun « undefined », « NaN » ou « null » à l'écran ;
//   - aucune phrase qui dit que tout va bien alors qu'il n'y a rien à juger ;
//   - aucun panneau sans contenu, aucun débordement de la page en largeur.
// Puis les phrases propres au hub vide : premier geste sur l'accueil, bases, signal, modération, agents,
// sources SSR, moteurs, flux, VBS sans son programme ; enfin un hub à une base muette, vu par l'équipe et par
// un propriétaire qui n'en a aucune.
// VIGIE_CAPTURES=dossier : une image de chaque page.
// Usage : node scripts/test-hub-vigie-hub-vide.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const path = require('path');

const a = {};
const v = process.argv.slice(2);
for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
  console.error('usage : node scripts/test-hub-vigie-hub-vide.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
  process.exit(2);
}
const HUB = a.hub.replace(/\/$/, '');
const CAPTURES = process.env.VIGIE_CAPTURES;

// Un écart n'arrête pas le parcours : toutes les pages sont vues, puis l'essai échoue.
let n = 0, echecs = 0;
function ok(cond, quoi) { n++; if (!cond) echecs++; console.log((cond ? 'ok    ' : 'ÉCHEC ') + quoi); }
function eq(vu, voulu, quoi) { const s = JSON.stringify(vu), bon = s === JSON.stringify(voulu); ok(bon, quoi + (bon ? '' : ' : ' + s)); }

// Refus attendus d'un hub neuf : fonctions que l'installation ouvre une à une ; la page le dit.
const REFUS = ['403 GET /api/v1/maintenance/windows', '403 GET /api/v1/bascule/controle', '403 GET /api/v1/bascule/caster', '409 POST /api/v1/host/storage'];
// Phrases qui rassurent sans donnée.
const RASSURE = {
  fr: /tout va bien|toutes les bases (de la zone )?diffusent|toutes les bases sont actives|rien à surveiller|aucun mode commun|toutes les sources activées|bases en bonne santé/i,
  en: /all is well|everything is fine|every base (in the zone )?is (broadcasting|active)|nothing to watch|no common mode|every enabled source/i
};
const ATTENTE = { fr: /(^|[^a-zà-ÿ])chargement|lecture en cours/i, en: /\bloading\b|reading in progress/i };

(async () => {
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  try {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, locale: 'fr-FR' });
    const dehors = [], incidents = [];
    await ctx.route('**/*', (r) => {
      if (new URL(r.request().url()).hostname === '127.0.0.1') return r.continue();
      dehors.push(r.request().url());
      return r.abort();
    });
    await ctx.addInitScript(() => {
      document.addEventListener('securitypolicyviolation', (e) => console.error('VIOLATION ' + e.violatedDirective + ' ' + e.blockedURI));
    });
    const p = await ctx.newPage();
    p.on('console', (m) => { if (m.text().startsWith('VIOLATION')) incidents.push(m.text()); });
    p.on('dialog', (d) => d.accept());
    p.on('pageerror', (e) => incidents.push('erreur de script : ' + e.message));
    p.on('response', (r) => {
      const quoi = r.status() + ' ' + r.request().method() + ' ' + new URL(r.url()).pathname;
      if (r.status() >= 400 && !REFUS.includes(quoi)) incidents.push(quoi);
    });
    await p.goto(HUB + '/vigie/connexion.html');
    incidents.length = 0;
    eq(await p.evaluate(async (m) => {
      localStorage.setItem('rtkc.animations', 'off');
      return (await fetch('/api/v1/auth/login', { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: 'admin', password: m }) })).status;
    }, a.mdp), 200, 'administrateur connecté');
    const lire = (u) => p.evaluate(async (x) => (await fetch(x)).json(), u);
    eq((await lire('/api/v1/bases?limit=10')).items.length, 0, 'le hub n\'a aucune base');

    const vue = () => p.locator('[data-lang]:not([hidden])');
    const main = () => vue().locator('main');
    const texte = async (l) => (await (l || main()).innerText()).replace(/\s+/g, ' ');
    async function ouvrir(nom) {
      await p.goto('about:blank');
      const r = await p.goto(HUB + '/vigie/' + nom, { waitUntil: 'networkidle' });
      await main().locator('section, .p, h1').first().waitFor();
      return r.status();
    }
    await ouvrir('accueil.html');
    const liens = (sel) => vue().locator(sel).evaluateAll((l) => l.map((x) => x.getAttribute('href').split('#')[0]));
    const pages = [];
    for (const onglet of await liens('.tabs a')) {
      await ouvrir(onglet);
      for (const s of [onglet, ...await liens('.subs a')]) if (!pages.includes(s)) pages.push(s);
    }
    for (const nom of [...pages]) {
      await ouvrir(nom);
      for (const s of await liens('main nav a[href]')) if (/^[a-z-]+\.html$/.test(s) && !pages.includes(s)) pages.push(s);
    }
    if (!pages.includes('compte.html')) pages.push('compte.html');
    ok(pages.includes('ginan.html'), 'la page Ginan, atteinte par les onglets de Calculs GNSS, est parcourue');
    ok(pages.length >= 40, pages.length + ' pages lues dans le menu');

    for (const [lg, largeur] of [['fr', 1440], ['en', 390]]) {
      await p.setViewportSize({ width: largeur, height: 900 });
      await p.evaluate((l) => localStorage.setItem('rtkc.lang', l), lg);
      for (const nom of pages) {
        incidents.length = 0;
        const statut = await ouvrir(nom), qui = nom + ' (' + lg + ', ' + largeur + ' px) : ';
        // Une page peut finir une lecture après le premier calme du réseau : on lui laisse 10 s, pas plus.
        const fini = await p.waitForFunction((src) => {
          const m = document.querySelector('[data-lang]:not([hidden]) main');
          return m && !new RegExp(src, 'i').test(m.innerText) && !m.querySelector('[data-attente], [aria-busy="true"]');
        }, ATTENTE[lg].source, { timeout: 10000 }).then(() => true, () => false);
        const t = await texte();
        eq(statut, 200, qui + 'servie');
        ok(fini, qui + 'rien ne reste en chargement');
        eq(incidents, [], qui + 'ni erreur, ni violation, ni refus imprévu');
        ok(t.length > 60 && !/\bundefined\b|\bNaN\b|\bnull\b|\[object /.test(t), qui + 'un texte lisible');
        if (nom === 'rovers.html') {
          const ancien = await lire('/api/v1/rovers/browse');
          ok(!('connection' in ancien), qui + 'réponse historique inchangée sans le paramètre');
          const param = await lire('/api/v1/rovers/browse?vue=liste&connexion=true');
          ok(param.connection && param.connection.mount === 'NEAR' && param.connection.account === false &&
             param.connection.port > 0, qui + 'NEAR ouvert sur une installation neuve');
          eq(await main().locator('#rv-premier').count(), 1, qui + 'réglages du premier rover');
          ok(/GGA/.test(t) && /Aucun identifiant|No credentials/.test(t), qui + 'position et accès du premier rover');
        }
        const faux = t.match(RASSURE[lg]);
        eq(faux && faux[0], null, qui + 'ne dit pas que tout va bien');
        // Panneau vide : un titre et rien dessous.
        eq(await main().locator('section.p').evaluateAll((l) => l.filter((s) => {
          if (!s.getClientRects().length) return false;
          const h = s.querySelector('h2, h3'), reste = s.innerText.replace(h ? h.innerText : '', '').trim();
          return !reste && !s.querySelector('svg:not(h2 svg):not(h3 svg) path, canvas, input, select, button');
        }).map((s) => s.innerText.trim())), [], qui + 'aucun panneau vide');
        const trop = await p.evaluate(() => document.documentElement.scrollWidth - document.documentElement.clientWidth);
        ok(trop <= 0, qui + 'pas de débordement (' + trop + ')');
        if (CAPTURES) await p.screenshot({ path: path.join(CAPTURES, 'hub-vide-' + nom.replace('.html', '') + '-' + largeur + '-' + lg + '.png'), fullPage: true });
      }
    }
    eq(dehors, [], 'aucune requête vers une autre adresse');

    // Les phrases propres au hub vide.
    await p.setViewportSize({ width: 1440, height: 900 });
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
    await ouvrir('accueil.html');
    let t = await texte();
    ok(t.includes('Aucune base reliée') && t.includes('Premier geste : relier une base.'), 'accueil : aucune base, premier geste dit');
    await main().locator('a.va[href="bases.html#relier"]').click();
    await vue().locator('h2', { hasText: /^Relier une base$/ }).or(p.locator('h2', { hasText: /^Relier une base$/ })).first().waitFor();
    ok(/bases\.html/.test(p.url()), 'accueil : le bouton ouvre « Relier une base »');
    for (const [nom, dit] of [
      ['bases.html', 'Aucune base dans cette zone'], ['bases-moderation.html', 'Aucune base pour l’instant'], ['signal.html', 'Aucune base sur ce hub'],
      ['agents.html', 'Aucune base suivie'], ['ssr.html', 'Aucune source SSR'], ['ssr.html', 'Combinaison désactivée'], ['ginan.html', 'Ginan est éteint.'], ['ginan.html', 'Rien n’est publié sur '],
      ['vbs.html', 'Le programme vbsd n’est pas installé sur ce serveur'], ['vbs-plus.html', 'VBS+ est à l’étude. Il est éteint et non disponible.'], ['casters-publics.html', 'Rien n’est appliqué d’ici'],
      ['flux.html', 'Reliez une première base']]) {
      await ouvrir(nom);
      for (let i = 0; i < 40; i++) {
        t = (await texte()).replace(/'/g, '’');
        if (t.includes(dit)) break;
        await p.waitForTimeout(250);
      }
      ok(t.includes(dit), nom + ' : « ' + dit + ' »' + (t.includes(dit) ? '' : ' ; lu : ' + t.slice(0, 700)));
    }
    // Aucune page n'annonce une fonction absente. VBS+, à l'étude, n'est dit qu'à son adresse directe.
    for (const nom of ['moteurs.html', 'flux.html', 'vbs.html', 'meteo.html', 'ginan.html']) {
      await ouvrir(nom);
      ok(!/Pas encore branché|Rôle envisagé|À venir|MRTKLIB|RTKLIB|PRIDE|VBS\+/i.test(await texte()), nom + ' : aucune fonction absente annoncée');
    }
    await ouvrir('flux.html');
    const depart = await lire('/api/v1/corrections');
    eq(depart.lines.map(l=>l.kind).sort(), ['dir','near'], 'flux : seuls NEAR et la base choisie au départ');
    eq(await main().locator('.neuf ol li b').allTextContents(), ['Une base','NEAR','Une sortie','Vos rovers'],
      'flux : le premier raccordement est expliqué dans l’ordre');
    eq(await main().locator('.neuf a[href="acces-stations.html"]').count(), 1, 'flux : lien de raccordement');
    eq(await main().locator('.tj').count(), 0, 'flux : aucun trajet actif inventé avant raccordement');
    eq(await main().locator('.tj .k-vbs, .tj .k-ssr').count(), 0, 'flux : ni VBS ni SSR dans les trajets actifs');
    // Allumer le VBS sans son programme : accepté, mais la page dit que rien n'est calculé.
    await ouvrir('vbs.html');
    await main().getByRole('button', { name: 'Allumer le VBS' }).click();
    const dit = await p.waitForFunction(() => /aucune base virtuelle n’est calculée/.test(document.body.innerText), null, { timeout: 15000 }).then(() => true, () => false);
    ok(dit, 'VBS allumé sans vbsd : la page dit qu\'aucune base virtuelle n\'est calculée');
    await ouvrir('flux.html');
    t = await texte();
    const vbsAbsent = main().locator('.tj .k-vbs');
    await vbsAbsent.waitFor();
    ok(/programme non installé/i.test(await vbsAbsent.innerText()) && !/en virtuel/.test(t), 'flux : VBS allumé, sans programme');
    const trajets = main().locator('.tj > li');
    eq(await trajets.count(), 3, 'flux : VBS ajouté aux deux trajets de départ');
    ok(await trajets.evaluateAll(l => l.every(x => {
      const r = x.querySelector('.so').getBoundingClientRect(), s = x.querySelector('.ro').getBoundingClientRect();
      return s.left >= r.right + 4 || s.top >= r.bottom - 1;
    })), 'flux : le nombre de rovers et la sortie ne se chevauchent pas');
    eq(await vbsAbsent.locator('.stop').count(), 1, 'flux : le trajet VBS ne prétend pas servir de corrections');

    // Le hub a maintenant une base, muette, qui n'est à personne : un propriétaire sans base n'a pas à lire que le
    // hub est vide, ni à relier une base (réservé à l'équipe) ; l'équipe voit la seule base déjà choisie dans Signal.
    const poster = (u, corps) => p.evaluate(async ([x, c]) => (await fetch(x, { method: 'POST', headers: { 'content-type': 'application/json' }, body: JSON.stringify(c) })).status, [u, corps]);
    eq(await poster('/api/v1/bases', { mountpoint: 'BASE1', identifier: 'Essai', lat: 47.2, lon: -1.5 }), 200, 'une base créée, jamais connectée');
    await ouvrir('signal.html');
    await p.waitForFunction(() => { const s = document.querySelector('[data-lang]:not([hidden]) #sg-base'); return s && s.value === 'BASE1'; });
    t = await texte();
    ok(!/Aucune base choisie/.test(t) && /Ciel de BASE1/.test(t), 'signal, une seule base muette : elle est choisie, ses panneaux ne demandent pas de choisir');
    const MDP2 = 'MotDePasseProprioFactice-0003';
    eq(await poster('/api/v1/users', { username: 'proprio-vide', password: MDP2, role: 'owner' }), 200, 'compte propriétaire sans base créé');
    await p.evaluate(() => fetch('/api/v1/auth/logout', { method: 'POST' }));
    eq(await poster('/api/v1/auth/login', { username: 'proprio-vide', password: MDP2 }), 200, 'propriétaire connecté');
    for (const [lg, dit, faux] of [['fr', 'Aucune base n’est rattachée à votre compte', /Aucune base sur ce hub|Reliez une première base|Aucune base reliée|Relier une base|Aucune base choisie|dans tout le réseau|première base sera reliée/],
      ['en', 'No base is attached to your account', /No base on this hub|Connect a first base|No base linked|Connect a base|No base chosen|in the whole network|first base is linked/]]) {
      await p.evaluate((l) => localStorage.setItem('rtkc.lang', l), lg);
      for (const nom of ['signal.html', 'accueil.html', 'bases.html']) {
        incidents.length = 0;
        await ouvrir(nom);
        if (nom === 'accueil.html') { eq(incidents, [], 'accueil (' + lg + '), propriétaire : aucune lecture refusée par le hub'); }
        t = await texte();
        ok(t.includes(dit) && !faux.test(t), nom + ' (' + lg + '), propriétaire sans base sur un hub qui en a une : « ' + dit + ' »' + (t.includes(dit) ? '' : ' ; lu : ' + t.slice(0, 500)));
      }
    }
    // Le même propriétaire, une fois BASE1 à lui : l'accueil parle de sa base, sans lecture refusée ni panneau du hub.
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
    await p.evaluate(() => fetch('/api/v1/auth/logout', { method: 'POST' }));
    eq(await poster('/api/v1/auth/login', { username: 'admin', password: a.mdp }), 200, 'administrateur reconnecté');
    const proprio = (await lire('/api/v1/users')).find((u) => u.username === 'proprio-vide');
    eq(await p.evaluate(async (id) => (await fetch('/api/v1/bases/BASE1', { method: 'PATCH', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ owner_id: id }) })).status, proprio.id), 200, 'BASE1 rattachée au propriétaire');
    await p.evaluate(() => fetch('/api/v1/auth/logout', { method: 'POST' }));
    eq(await poster('/api/v1/auth/login', { username: 'proprio-vide', password: MDP2 }), 200, 'propriétaire reconnecté');
    incidents.length = 0;
    await ouvrir('accueil.html');
    t = await texte();
    eq(incidents, [], 'accueil, propriétaire d\'une base : aucune lecture refusée par le hub');
    ok(/Vos bases qui diffusent : 0 sur 1\./.test(t) && t.includes('BASE1') && /0 session rover ouverte sur vos bases/.test(t), 'accueil, propriétaire d\'une base : sa base, ses rovers (' + t.slice(0, 200) + ')');
    ok(!/Donnée inconnue|Réessayer|Machine de secours|Trafic sur 24 heures|Transformations actives/.test(t), 'accueil, propriétaire d\'une base : rien d\'inconnu faute de droits, aucun panneau du hub');
    console.log('\nhub vide : ' + pages.length + ' pages, ' + n + ' vérifications, ' + (echecs ? echecs + ' ÉCHEC(S)' : 'OK'));
    if (echecs) process.exitCode = 1;
  } finally {
    await nav.close();
  }
})().catch((e) => { console.error(e); process.exit(1); });
