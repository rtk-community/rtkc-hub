// SPDX-License-Identifier: AGPL-3.0-or-later
// Grand réseau dans Vigie (mode démonstration à taille réglée, MH_MODE_DEMO_TAILLE=2500,20000), dans
// Chromium, contre le vrai hub C lancé par c/rtkc-hub/tools/essai_vigie_ui.py (groupe
// « grand-reseau » ; 127.0.0.1 seulement, toute autre adresse est refusée). Aucune erreur de script,
// aucune violation de la politique de sécurité.
// Vérifie, au-delà du seuil de 2 000 bases et de 2 000 rovers (docs/hub-c/banc-demo-charge.md) :
//   - Rovers › Connectés : comptes exacts (total, milieux, types), pages de 100 lignes lues au hub
//     (« Suivants », « Précédents »), tri par vitesse sur tout le réseau ;
//   - Rovers › Carte : rovers regroupés en mailles puis en pastilles, aucun rover perdu (somme des
//     mailles = réponse du hub), carte de moins de 3 000 éléments ;
//   - Bases : comptes exacts, carte du monde en pastilles qui totalisent toutes les bases, moins de
//     3 000 éléments ; fiche d'une base lue pour elle seule (?mountpoints=) ;
//   - Accueil : bases muettes comptées toutes, 50 listées au plus ;
//   - Sessions : pages de 100 lignes ; Statistiques : au plus 200 mailles dans le tableau (écrit à
//     l'ouverture de son volet).
// Usage : node scripts/test-hub-vigie-grand-reseau.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
    console.error('usage : node scripts/test-hub-vigie-grand-reseau.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
    process.exit(2);
  }
  return a;
}
let n = 0;
function ok(cond, quoi, detail) {
  n++;
  assert(cond, quoi + (detail !== undefined ? ' : ' + detail : ''));
  console.log('ok    ' + quoi);
}
// « 20 000 » → 20000 ; null s'il n'y a pas de nombre.
function nombre(s) {
  const t = String(s).replace(/[\s\u202f\u00a0]/g, '').replace(',', '.');
  return /^-?\d+(\.\d+)?$/.test(t) ? Number(t) : null;
}
const NB = '(\\d[\\d\\s\\u202f\\u00a0]*)';
function lu(re, t) { const m = new RegExp(re).exec(t); return m ? nombre(m[1]) : null; }

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
  await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
  const cx = await ctx.request.post(HUB + '/api/v1/auth/login', { data: { username: 'admin', password: a.mdp } });
  ok(cx.ok(), 'connexion de l\'administrateur (' + cx.status() + ')');
  async function api(chemin) {
    const r = await ctx.request.get(HUB + chemin);
    return { s: r.status(), j: await r.json().catch(() => null) };
  }
  const urls = [];
  // Réponses de la carte des rovers reçues par la page : le nombre de rovers fictifs du mode
  // démonstration suit l'heure, une relecture après le rendu peut différer de ce qui est affiché.
  const cartes = [];
  async function ouvrir(page) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(page + ' : ' + m.text()); });
    p.on('pageerror', (e) => violations.push(page + ' : erreur de script : ' + e.message));
    p.on('request', (q) => { const u = new URL(q.url()); if (u.pathname.startsWith('/api/')) urls.push(u.pathname + u.search); });
    if (page === 'rovers-carte.html') {
      p.on('response', (r) => {
        const u = new URL(r.url());
        if (u.origin === HUB && u.pathname === '/api/v1/rovers/browse' && u.searchParams.get('vue') === 'carte') {
          cartes.push(r);
        }
      });
    }
    await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
    await p.locator('[data-lang]:not([hidden]) main').waitFor();
    return p;
  }
  const main = (p) => p.locator('[data-lang]:not([hidden]) main');
  // Somme des repères d'une carte (une maille ou une case compte data-amas-n, un repère seul 1) et
  // nombre d'éléments de la carte.
  const carte = (svg) => svg.evaluate((s) => ({
    total: Array.from(s.querySelectorAll('.mk[data-amas-x]')).reduce((x, e) => x + (Number(e.getAttribute('data-amas-n')) || 1), 0),
    pastilles: s.querySelectorAll('g.amas').length, elements: s.querySelectorAll('*').length
  }));

  // ---- le jeu : taille réglée.
  let r = await api('/api/v1/demo/settings');
  ok(r.s === 200 && r.j.active === true && r.j.bases === 2500 && r.j.rovers === 20000, 'mode démonstration : 2 500 bases et 20 000 rovers', JSON.stringify(r.j));
  const vue = await api('/api/v1/rovers/browse');
  ok(vue.s === 200 && vue.j.grand === true && vue.j.total === 20000, 'GET /rovers/browse : grand réseau, 20 000 rovers', vue.j && vue.j.total);
  const compact = await api('/api/v1/bases-compact');
  ok(compact.s === 200 && compact.j.grand === true && compact.j.total === 2500 && compact.j.lignes.length === 2500, 'GET /bases-compact : 2 500 bases en colonnes');
  ok(compact.j.bases_live + compact.j.bases_silent === 2500 && compact.j.bases_silent > 50, 'GET /bases-compact : diffusent + muettes = 2 500', compact.j.bases_live + ' + ' + compact.j.bases_silent);

  // ---- Rovers › Connectés : comptes exacts, pages de 100 lignes, tri sur tout le réseau.
  let p = await ouvrir('rovers.html');
  await main(p).locator('.tbl tbody tr').first().waitFor();
  let t = await main(p).innerText();
  ok(lu(NB + ' rovers connectés', t) === 20000, 'Rovers : 20 000 rovers connectés', lu(NB + ' rovers connectés', t));
  const mil = ['Terre', 'Mer', 'Air'].map((m) => vue.j.milieux[{ Terre: 'terre', Mer: 'mer', Air: 'air' }[m]]);
  ok(mil.reduce((x, y) => x + y, 0) + vue.j.milieux.inconnu === 20000, 'Rovers : terre + mer + air + inconnu = 20 000', mil.join(' + '));
  ok(vue.j.types.reduce((x, y) => x + y[2], 0) === 20000, 'Rovers : la somme des types fait 20 000');
  for (const m of ['Terre', 'Mer', 'Air']) {
    const v = vue.j.milieux[{ Terre: 'terre', Mer: 'mer', Air: 'air' }[m]];
    ok(new RegExp(m + '\\s*\\n\\s*' + v.toLocaleString('fr-FR').replace(/\s/g, '[\\s\\u202f\\u00a0]')).test(t), 'Rovers : « ' + m + ' » affiche ' + v);
  }
  const lignes = main(p).locator('.tbl tbody tr');
  ok(await lignes.count() === 100, 'Rovers : 100 lignes affichées', await lignes.count());
  ok(await main(p).locator('.tbl tbody tr [data-fictif]').count() === 100, 'Rovers : chaque rover fictif est marqué');
  ok(/Lignes 1 à 100 sur 20[\s\u202f\u00a0]000/.test(t), 'Rovers : « Lignes 1 à 100 sur 20 000 »');
  const vitesses = async () => (await lignes.evaluateAll((l) => l.map((tr) => tr.children[5].textContent))).map(nombre);
  const v1 = await vitesses();
  ok(v1.every((x, i) => i === 0 || x <= v1[i - 1]), 'Rovers : page 1 triée par vitesse');
  await main(p).locator(':is(a,button)', { hasText: 'Suivants' }).click();
  await p.waitForFunction(() => /Lignes 101 à 200/.test(document.querySelector('[data-lang]:not([hidden]) main').innerText));
  ok(await lignes.count() === 100, 'Rovers : « Suivants », 100 autres lignes');
  const v2 = await vitesses();
  ok(v2[0] <= v1[99] && v2.every((x, i) => i === 0 || x <= v2[i - 1]), 'Rovers : la page 2 continue le tri du réseau entier', v1[99] + ' puis ' + v2[0]);
  ok(await main(p).locator(':is(a,button)', { hasText: 'Précédents' }).count() === 1, 'Rovers : « Précédents » sur la page 2');
  await main(p).locator(':is(a,button)', { hasText: 'Précédents' }).click();
  await p.waitForFunction(() => /Lignes 1 à 100 sur/.test(document.querySelector('[data-lang]:not([hidden]) main').innerText));
  ok(true, 'Rovers : « Précédents » revient à la page 1');
  ok(await p.evaluate(() => document.querySelectorAll('*').length) < 15000, 'Rovers : moins de 15 000 éléments dans la page');
  await p.close();

  // ---- Rovers › Carte : mailles puis pastilles, aucun rover perdu.
  urls.length = 0;
  p = await ouvrir('rovers-carte.html');
  const svgR = main(p).locator('svg[data-rv-grand]');
  await svgR.waitFor();
  await p.waitForTimeout(300);
  const uc = urls.filter((u) => /\/rovers\/browse\?.*vue=carte/.test(u)).pop();
  ok(!!uc, 'Rovers › Carte : la carte est lue par GET /rovers/browse?vue=carte', uc);
  // Les rovers simulés se déplacent. Une seconde requête peut déjà couvrir
  // un autre ensemble de rovers. Compter strictement la réponse qui a servi
  // au rendu, puis contrôler la nouvelle lecture de l'API séparément.
  const recu = cartes.at(-1);
  ok(recu && recu.status() === 200, 'Rovers › Carte : réponse de la carte reçue par la page', cartes.length);
  const adresse = new URL(recu.url());
  assert.strictEqual(adresse.pathname + adresse.search, uc);
  const somme = (j) => {
    assert(Array.isArray(j.mailles) && j.mailles.length > 0, 'liste non vide des mailles');
    return j.mailles.reduce((x, m) => {
      const n = Array.isArray(m) ? m[2] : 1;
      assert(Number.isSafeInteger(n) && n > 0, 'effectif de maille entier et positif');
      return x + n;
    }, 0);
  };
  const attendu = somme(await recu.json());
  const cr = await carte(svgR);
  ok(cartes.at(-1) === recu, 'Rovers › Carte : aucune nouvelle réponse de la carte pendant le comptage', cartes.length);
  const rc = await api(uc);
  ok(rc.s === 200 && somme(rc.j) > 0, 'Rovers › Carte : seconde lecture des mailles valide');
  ok(cr.total === attendu && attendu > 0, 'Rovers › Carte : les repères totalisent les rovers des mailles du hub', cr.total + ' / ' + attendu);
  ok(cr.pastilles > 0, 'Rovers › Carte : rovers proches réunis en pastilles', cr.pastilles);
  ok(cr.elements <= 3000, 'Rovers › Carte : au plus 3 000 éléments', cr.elements);
  t = await main(p).innerText();
  ok(/20[\s\u202f\u00a0]000/.test(t), 'Rovers › Carte : total du réseau affiché');
  await p.close();

  // ---- Bases : comptes exacts, carte du monde en pastilles.
  urls.length = 0;
  p = await ouvrir('bases.html');
  await main(p).locator('svg[data-zoom]').first().waitFor();
  ok(urls.some((u) => u.startsWith('/api/v1/bases-compact')) && !urls.some((u) => u.startsWith('/api/v1/bases?')), 'Bases : lecture compacte, sans relire toute la liste');
  t = await main(p).innerText();
  const nfr = lu(NB + ' bases en France', t);
  ok(lu('sur ' + NB + ' dans tout le réseau', t) === 2500 && nfr > 0, 'Bases : « … bases en France, sur 2 500 dans tout le réseau »', nfr);
  ok(lu('Toutes\\s*' + NB, t) === nfr && lu('Diffusent\\s*' + NB, t) + lu('Muettes\\s*' + NB, t) + lu('À valider\\s*' + NB, t) === nfr, 'Bases › France : Toutes = Diffusent + Muettes + À valider');
  await main(p).locator('nav a', { hasText: 'Monde' }).first().click();
  await p.waitForFunction(() => { const s = document.querySelector('[data-lang]:not([hidden]) main nav [aria-current="page"]'); return s && s.textContent.trim() === 'Monde'; });
  await p.waitForTimeout(300);
  t = await main(p).innerText();
  ok(lu(NB + ' bases dans tout le réseau', t) === 2500, 'Bases › Monde : « 2 500 bases dans tout le réseau »');
  ok(lu('Diffusent\\s*' + NB, t) === compact.j.bases_live && lu('Muettes\\s*' + NB, t) === compact.j.bases_silent, 'Bases › Monde : diffusent et muettes, comptes exacts');
  const cb = await carte(main(p).locator('svg[data-zoom]').first());
  ok(cb.total === 2500, 'Bases › Monde : les repères et cases de la carte totalisent les 2 500 bases', cb.total);
  ok(cb.pastilles > 0 && cb.elements <= 3000, 'Bases › Monde : pastilles, au plus 3 000 éléments', cb.pastilles + ' pastilles, ' + cb.elements + ' éléments');
  ok(/2[\s\u202f\u00a0]?500 bases placées/.test(await main(p).innerText()), 'Bases › Monde : « 2 500 bases placées »');
  // Zoom sur la plus grosse pastille : la partie vue est redessinée plus finement, rien n'est perdu.
  const svgB = main(p).locator('svg[data-zoom]').first();
  const vb0 = await svgB.getAttribute('viewBox');
  const cases0 = await svgB.locator('[data-cellule]').count();
  await svgB.evaluate((s) => {
    const g = Array.from(s.querySelectorAll('g.amas')).sort((x, y) => Number(y.getAttribute('data-amas-n')) - Number(x.getAttribute('data-amas-n')))[0];
    g.dispatchEvent(new MouseEvent('click', { bubbles: true, cancelable: true }));
  });
  await p.waitForTimeout(1200);
  const svgB2 = main(p).locator('svg[data-zoom]').first();
  const cz = await carte(svgB2);
  ok(await svgB2.getAttribute('viewBox') !== vb0, 'Bases › Monde : un clic sur une pastille zoome', vb0 + ' → ' + await svgB2.getAttribute('viewBox'));
  ok(cz.total === 2500 && cz.elements <= 3000, 'Bases › Monde : après le zoom, toujours 2 500 bases sur la carte, au plus 3 000 éléments', cz.total + ', ' + cz.elements);
  ok(await svgB2.locator('[data-cellule]').count() !== cases0, 'Bases › Monde : après le zoom, la partie vue est regroupée autrement', cases0 + ' → ' + await svgB2.locator('[data-cellule]').count());
  await p.close();

  // ---- Fiche d'une base : lue pour elle seule.
  urls.length = 0;
  p = await ouvrir('base.html#DEMO02000');
  await main(p).locator('h1').waitFor();
  ok(/DEMO02000|Démo/.test(await main(p).locator('h1').innerText()), 'Fiche DEMO02000 : ouverte');
  ok(urls.some((u) => u === '/api/v1/bases-live?mountpoints=DEMO02000') && urls.some((u) => u === '/api/v1/bases-extras?mountpoints=DEMO02000'), 'Fiche DEMO02000 : état et extras lus pour elle seule');
  r = await api('/api/v1/bases-live?mountpoints=DEMO02000');
  ok(r.s === 200 && r.j.items.length === 1 && r.j.items[0].mountpoint === 'DEMO02000' && r.j.bases_total === 2500, 'GET /bases-live?mountpoints= : une ligne, comptes du réseau entier');
  await p.close();

  // ---- Accueil : toutes les muettes comptées, 50 listées.
  p = await ouvrir('accueil.html');
  await main(p).locator('h1').first().waitFor();
  t = await main(p).innerText();
  ok(lu('Bases muettes\\s*' + NB, t) === compact.j.bases_silent, 'Accueil : nombre de bases muettes exact', lu('Bases muettes\\s*' + NB, t) + ' / ' + compact.j.bases_silent);
  const tm = main(p).locator('section', { hasText: 'Bases muettes' }).locator('tbody tr');
  ok(await tm.count() === 50, 'Accueil : 50 bases muettes listées, la suite dans Bases', await tm.count());
  ok(/Les 50 premières sur/.test(t), 'Accueil : la note dit où est la suite');
  await p.close();

  // ---- Sessions : pages de 100 lignes.
  p = await ouvrir('sessions.html');
  await main(p).locator('tbody tr').first().waitFor();
  const ts = main(p).locator('.g > section:first-child tbody tr');
  ok(await ts.count() === 100, 'Sessions : 100 lignes affichées', await ts.count());
  await main(p).locator('[data-ss="suiv"]').click();
  await p.waitForFunction(() => /Lignes 101 à 200/.test(document.querySelector('[data-lang]:not([hidden]) main').innerText));
  ok(await ts.count() === 100, 'Sessions : « Suivantes », lignes 101 à 200');
  await p.close();

  // ---- Statistiques : densité en mailles, au plus 200 lignes.
  p = await ouvrir('statistiques.html');
  await main(p).locator('#st-densite').waitFor();
  const td = main(p).locator('#st-densite tbody tr');
  // Tableau des mailles écrit seulement à l'ouverture de son volet (docs/hub-c/rendu-partiel.md).
  ok(await td.count() === 0, 'Statistiques : tableau des mailles pas écrit tant que son volet est fermé', await td.count());
  await main(p).locator('#st-densite details summary').first().click();
  await td.first().waitFor();
  ok(await td.count() <= 200 && await td.count() > 0, 'Statistiques : au plus 200 mailles dans le tableau', await td.count());
  ok(await main(p).locator('#st-densite svg *').count() <= 3000, 'Statistiques : carte de densité de moins de 3 000 éléments');
  await p.close();

  ok(violations.length === 0, 'aucune erreur de script ni violation de la politique de sécurité', violations.join(' | '));
  await nav.close();
  console.log('test-hub-vigie-grand-reseau : ' + n + ' vérifications, OK');
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
