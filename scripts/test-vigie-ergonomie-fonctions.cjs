// SPDX-License-Identifier: AGPL-3.0-or-later
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

async function grandsComptes({ page, bloc, api, ouvrir, lectures }) {
  const bases = Array.from({ length: 2501 }, (_, i) => ({
    mountpoint: 'B' + String(i + 1).padStart(4, '0'), state: i === 1 ? 'archived' : 'active',
    owner_id: [1, 2, 2500].includes(i) ? 2 : 3, demo: i === 2
  }));
  const ancienne = api['/api/v1/bases'], anciensComptes = api['/api/v1/rover-accounts'];
  const comptes = bases.map((b, i) => ({
    id: i + 1, username: 'test-' + b.mountpoint, state: i === 2500 ? 'suspended' : 'active',
    mounts: [b.mountpoint], max_sessions: 1
  }));
  api['/api/v1/rover-accounts'] = (r, url) => {
    const q = url.searchParams.get('q') || '', etat = url.searchParams.get('state');
    const n = Number(url.searchParams.get('limit')), offset = Number(url.searchParams.get('offset'));
    if (q === 'erreur') return r.fulfill({ status: 500, json: {} });
    const liste = comptes.filter(a => a.username.includes(q) && (!etat || a.state === etat));
    return r.fulfill({ json: {
      summary: { total: comptes.length, active: 2500, suspended: 1, expired: 0 },
      matched: liste.length, accounts: liste.slice(offset, offset + n), reserved: [], reserve_all: false
    } });
  };
  api['/api/v1/users'] = [{ id: 2, username: 'test-proprietaire', role: 'owner' }, { id: 3, username: 'test-liste', role: 'owner' }];
  let suite, panne = false;
  const attente = new Promise(resolve => { suite = resolve; });
  api['/api/v1/bases'] = async (r, url) => {
    const q = url.searchParams.get('q') || '', offset = Number(url.searchParams.get('offset'));
    const rights = url.searchParams.get('rights'), id = Number(url.searchParams.get('owner_id'));
    const n = Math.min(100, Number(url.searchParams.get('limit')) || 20);
    if (rights === 'owners') {
      await attente;
      if (panne === 'http') return r.fulfill({ status: 500, json: {} });
      const owners = [2, 3].map(owner_id => {
        const noms = bases.filter(b => !b.demo && b.owner_id === owner_id).map(b => b.mountpoint);
        return { owner_id, total: noms.length, items: noms.slice(0, 10) };
      });
      if (panne === 'partiel') owners[0].items.pop();
      return r.fulfill({ json: { rights, owners } });
    }
    if (q === 'erreur') return r.fulfill({ status: 500, json: {} });
    const choix = bases.filter(b => !b.demo && (rights === 'owner' ? b.owner_id === id : b.state !== 'archived') &&
      b.mountpoint.includes(q.toUpperCase()));
    if (q === 'autre') choix.push(bases[2500]);
    return r.fulfill({ json: { rights, total: choix.length, items: choix.slice(offset, offset + n) } });
  };
  const depart = lectures.length;
  await ouvrir('comptes.html');
  const ligne = bloc.locator('tr').filter({ hasText: 'test-proprietaire' });
  await ligne.waitFor();
  assert.match(await ligne.innerText(), /Chargement/, 'comptes visibles avant la fin des lectures, droits encore inconnus');
  suite();
  await ligne.getByText('B0002, B2501', { exact: true }).waitFor();
  await bloc.getByText(/régler les bases B0002, B2501/).waitFor();
  const grand = bloc.locator('tr').filter({ hasText: 'test-liste' }).locator('details');
  const nb = lectures.length;
  assert.deepEqual(lectures.slice(depart).filter(p => p.startsWith('/api/v1/bases?')), ['/api/v1/bases?rights=owners']);
  await grand.locator('summary').click();
  assert.match(await grand.innerText(), /B0001/);
  assert.doesNotMatch(await grand.innerText(), /B2500/);
  assert.equal(lectures.length, nb, 'la première page est déjà dans l’aperçu');
  await grand.getByRole('button', { name: 'Suivante' }).click();
  await grand.getByText(/11–20 \/ 2498/).waitFor();
  assert.doesNotMatch(await grand.innerText(), /B0001/);
  await grand.getByRole('searchbox').fill('b2500');
  await grand.getByText(/1–1 \/ 1 · B2500/).waitFor();
  assert.match(await grand.innerText(), /B2500/);
  await grand.getByRole('searchbox').fill('B2501');
  await grand.getByText('aucune', { exact: true }).waitFor();
  assert.doesNotMatch(await grand.innerText(), /B2501/, 'pas de base d’un autre propriétaire');
  assert.deepEqual(lectures.slice(nb).filter(p => p.startsWith('/api/v1/bases?')), [
    '/api/v1/bases?rights=owner&owner_id=3&q=&limit=10&offset=10',
    '/api/v1/bases?rights=owner&owner_id=3&q=b2500&limit=10&offset=0',
    '/api/v1/bases?rights=owner&owner_id=3&q=B2501&limit=10&offset=0'
  ], 'le serveur limite chaque recherche à un seul propriétaire et dix noms');
  for (const q of ['autre', 'erreur']) {
    await grand.getByRole('searchbox').fill(q);
    await grand.getByText(/Bases indisponibles/).waitFor();
    assert.doesNotMatch(await grand.innerText(), /B2501|aucune/);
  }
  for (panne of ['http', 'partiel']) {
    await ouvrir('comptes.html');
    await ligne.getByText(/Bases indisponibles/).waitFor();
    assert.doesNotMatch(await ligne.innerText(), /aucune|B0002/);
    assert.equal(await bloc.getByText(/régler la base B0002/).count(), 0, 'pas de rappel fondé sur une liste partielle');
  }
  panne = false;
  const debut = lectures.length;
  await ouvrir('rovers-comptes.html');
  const saisie = bloc.locator('#rc-reserves');
  await saisie.fill('B0001');
  assert(!lectures.slice(debut).some(p => /^\/api\/v1\/bases\?/.test(p)), 'aucun catalogue chargé à l’ouverture');
  const liste = bloc.locator('#rc-liste');
  assert.equal(await liste.locator('[data-rc="ouvrir"]').count(), 50);
  await liste.getByRole('button', { name: 'Suivante' }).click();
  await liste.getByText('test-B0051', { exact: true }).waitFor();
  await liste.getByRole('button', { name: 'Précédente' }).click();
  await liste.getByText('test-B0001', { exact: true }).waitFor();
  await bloc.locator('#rc-q').fill('erreur');
  await liste.getByText(/Recherche indisponible/).waitFor();
  assert.equal(await liste.locator('[data-rc="ouvrir"]').count(), 0);
  await bloc.locator('#rc-q').fill('test-B2501');
  await liste.getByText('test-B2501', { exact: true }).waitFor();
  await bloc.locator('#rc-etat').selectOption('active');
  await liste.getByText('Aucun compte ne correspond', { exact: true }).waitFor();
  await bloc.locator('#rc-etat').selectOption('suspended');
  await liste.getByText('test-B2501', { exact: true }).waitFor();
  assert.equal(await liste.locator('[data-rc="ouvrir"]').count(), 1);
  assert(lectures.includes('/api/v1/rover-accounts?limit=50&offset=0&q=test-B2501&state=suspended'));
  assert.equal(await saisie.inputValue(), 'B0001');
  const choix = bloc.locator('#rc-reserves-aide');
  await choix.locator('summary').click();
  await choix.getByRole('button', { name: 'B0004' }).waitFor();
  assert.equal(await choix.getByText(/^B000[23]$/).count(), 0, 'ni archives ni démonstration dans les propositions');
  await choix.getByRole('button', { name: 'B0021' }).waitFor();
  await choix.getByRole('button', { name: 'Suivante' }).click();
  await choix.getByRole('button', { name: 'B0023' }).waitFor();
  assert.equal(await choix.getByRole('button', { name: 'B0021' }).count(), 0, 'les archives et la démonstration sont écartées avant la pagination');
  await choix.getByRole('button', { name: 'Précédente' }).click();
  await choix.getByRole('button', { name: 'B0004' }).waitFor();
  await choix.getByRole('searchbox').fill('erreur');
  await choix.getByText(/Recherche indisponible/).waitFor();
  assert.equal(await saisie.inputValue(), 'B0001');
  await choix.getByRole('searchbox').fill('B2501');
  await choix.getByRole('button', { name: 'B2501' }).click();
  await choix.getByRole('button', { name: 'B2501' }).click();
  await choix.getByText(/déjà dans la liste/).waitFor();
  assert.equal(await saisie.inputValue(), 'B0001, B2501');
  await bloc.locator('[data-rc="nouveau"]').click();
  const dlg = page.getByRole('dialog').filter({ hasText: 'Nouveau compte NTRIP' });
  await dlg.locator('summary').click();
  await dlg.getByRole('searchbox').fill('B2501');
  await dlg.getByRole('button', { name: 'B2501' }).click();
  assert.equal(await dlg.locator('#rcf-bases').inputValue(), 'B2501');
  await dlg.getByRole('searchbox').fill('erreur');
  await dlg.getByText(/Recherche indisponible/).waitFor();
  assert.equal(await dlg.locator('#rcf-bases').inputValue(), 'B2501');
  await page.keyboard.press('Escape');
  assert.equal(await saisie.inputValue(), 'B0001, B2501', 'la réservation reste dans le brouillon');
  assert(lectures.includes('/api/v1/bases?rights=rover&q=B2501&limit=20&offset=0'));
  api['/api/v1/rover-accounts'] = anciensComptes;
  api['/api/v1/bases'] = ancienne;
  console.log('ok    2 501 bases, propriétaires et comptes NTRIP, pagination, erreurs et brouillons');
}

essai(async ({ page, bloc, api, ouvrir, lectures }) => {
  const bouton = bloc.locator('.tabs button.fonctions');
  const menu = page.locator('dialog.index-fonctions[open]');
  const chercher = menu.getByRole('searchbox');
  const lien = href => menu.locator('a[href="' + href + '"]');
  async function index() {
    await bouton.click();
    await menu.waitFor();
    assert(await page.evaluate(() => Vigie.occupe()), 'une relecture ne peut pas effacer le dialogue');
    assert(await chercher.evaluate(e => e === document.activeElement));
  }
  // Bases › Decipede : proposée seulement si le hub le dit (HUB_DECIPEDE=on ou jeton de réseau déjà créé).
  await ouvrir('bases.html');
  await index();
  assert.equal(await lien('decipede.html').count(), 0, 'Decipede : pas dans l’Index d’origine');
  assert.equal(await bloc.locator('.subs a[href="decipede.html"]').count(), 0, 'Decipede : pas au menu d’origine');
  await page.keyboard.press('Escape');
  for (const creation of [false, true]) {
    api['/api/v1/me'].decipede = { creation };
    await ouvrir('bases.html');
    assert.equal(await bloc.locator('.subs a[href="decipede.html"]').count(), 1, 'Decipede : au menu quand le hub la propose');
  }
  await ouvrir('transformations.html');
  assert.equal(await bouton.count(), 1, 'bouton Index');
  const nb = lectures.length;
  await index();
  const attendues = await page.evaluate(() => VIGIE_PAGES.filter(x => !['connexion.html', 'invitation.html', 'base.html', 'vbs-plus.html'].includes(x)));
  const pages = await menu.locator('a').evaluateAll(as => as.map(a => a.getAttribute('href')));
  for (const nom of attendues) {
    if (nom === 'ressources.html') {
      assert(!pages.includes(nom));
      for (const cible of ['serveur.html#services','ginan.html#gn-budget','secours.html#etat']) assert(pages.includes(cible),cible);
    } else assert(pages.includes(nom), nom);
  }
  for (const href of ['positions.html#ppp-bases', 'positions.html#ppp-voisines', 'ssr.html#ssr-combinaison',
    'vbs.html#couverture', 'vbs.html#zones', 'vbs.html#decision', 'ssr.html#ssr-form',
    'transformations.html#tr-json', 'caster.html#sourcetable']) assert(pages.includes(href), href);
  // VBS+ est à l'étude : sorti de l'Index (il y avait cinq entrées), même en le cherchant.
  assert.equal(pages.filter(x => x.startsWith('vbs-plus')).length, 0, 'Index : aucune entrée VBS+');
  await chercher.fill('vbs+');
  assert.equal(await menu.locator('a:visible').count(), 0, 'recherche « vbs+ » : rien');
  assert.equal(new Set(pages).size, pages.length, 'aucune destination répétée');
  await chercher.fill('reseau rtcM');
  assert(await lien('transformations.html').isVisible());
  assert(!await lien('accueil.html').isVisible());
  await chercher.fill('TEST-A_1');
  for (const partie of ['qualite', 'acces', 'historique', 'maj', 'recepteurs']) {
    assert(await lien('base.html#TEST-A_1/' + partie).isVisible());
  }
  await chercher.fill('123');
  assert(await lien('rovers.html#123').isVisible());
  await chercher.fill('../x?<b>');
  assert.equal(await menu.locator('a[href^="base.html#"]').count(), 0);
  assert.equal(lectures.length, nb, 'recherche locale');
  await page.keyboard.press('Escape');
  assert(await bouton.evaluate(e => e === document.activeElement));
  await index();
  await lien('transformations.html#tr-json').click();
  await bloc.locator('details[open] #tr-json').waitFor();
  await index();
  await lien('caster.html#limites').click();
  await bloc.locator('main nav a[aria-current=page]').filter({ hasText: 'Limites' }).waitFor();
  await index();
  await lien('caster.html#journal').click();
  await bloc.locator('main nav a[aria-current=page]').filter({ hasText: 'Journal' }).waitFor();
  api['/api/v1/rover-accounts'] = { summary: { total: 0 }, matched: 0, accounts: [], reserved: [], reserve_all: false };
  api['/api/v1/benches'] = [];
  api['/api/v1/ssr'] = { sources: [], settings: {}, status: {} };
  api['/api/v1/ppp'] = { bases: [] };
  api['/api/v1/demo/ginan'] = { active:false };
  api['/api/v1/positions'] = {items:[],items_total:0,points:[],watch:{enabled:true},
    totals:{all:1,in_place:0,pending:0,moved:0,unchecked:1,stopped:0},
    methods:{neighbours:{requested:0,observed:0},satellite:{requested:0,observed:0}}};
  await index();
  await lien('rovers-comptes.html#nouveau').click();
  await page.getByRole('dialog').filter({ hasText: /Nouveau compte NTRIP/ }).waitFor();
  await page.keyboard.press('Escape');
  await index();
  await lien('bases.html#relier').click();
  await page.locator('[data-creer]').waitFor();
  await page.keyboard.press('Escape');
  await index();
  await lien('transformations.html#nouvelle').click();
  await bloc.locator('#f443187:focus').waitFor();
  // PRIDE PPP-AR n'est ni installé ni lancé par le hub : plus d'entrée dans l'Index, plus de panneau ;
  // un ancien lien (signet) ouvre simplement la page Ginan, en haut.
  await index();
  assert.equal(await menu.locator('a').filter({ hasText: /PRIDE/i }).count(), 0, 'Index : aucune entrée PRIDE');
  assert.equal(await lien('ginan.html#pride').count(), 0, 'Index : aucun lien #pride');
  await page.keyboard.press('Escape');
  await ouvrir('ginan.html#pride');
  // Le guide est dans le pli « Installer ou mettre à jour », fermé à l'ouverture.
  const guide = bloc.locator('#gn-install a', { hasText: 'Guide complet' });
  await guide.waitFor({ state: 'attached' });
  assert.equal(await bloc.locator('#pride').count(), 0, 'ancien lien : pas de panneau PRIDE');
  assert.doesNotMatch(await bloc.locator('main').textContent(), /PRIDE/i, 'page Ginan : aucune mention de PRIDE');
  assert.equal(await page.evaluate(() => window.scrollY), 0, 'ancien lien : la page Ginan s’ouvre en haut');
  await bloc.locator('#gn-install > summary').click();
  await guide.waitFor();
  await index();
  await lien('positions.html#ppp-bases').click();
  await bloc.locator('#ppp-bases[open] > summary:focus').waitFor();
  api['/api/v1/vbs'] = { enabled: true };
  api['/api/v1/vbs/zones/settings'] = { enabled: false, zones: [], limits: { zones_max: 3 } };
  await index();
  await lien('vbs.html#zones').click();
  await bloc.locator('section[data-vbs="zones"]:focus').waitFor();
  console.log('ok    ' + attendues.length + ' pages fixes et fiche de base, raccourcis, clavier, filtres');
  await grandsComptes({ page, bloc, api, ouvrir, lectures });
  for (const role of ['operator', 'viewer', 'owner']) {
    api['/api/v1/me'].role = role;
    await ouvrir('bases.html');
    await index();
    assert.equal(await lien('vbs-plus.html').count(), 0);
    assert.equal(await lien('rovers-comptes.html#nouveau').count(), 0);
    assert.equal(await lien('bases.html#relier').count(), Number(role === 'operator'));
    assert.equal(await lien('ssr.html#ssr-form').count(), Number(role === 'operator'));
    if (role === 'owner') {
      const droits = ['accueil.html', 'bases.html', 'bases.html#rinex', 'signal.html', 'bases-qualite.html', 'alertes.html', 'a-faire.html', 'comptes.html', 'compte.html'];
      assert.deepEqual((await menu.locator('a').evaluateAll(as => as.map(a => a.getAttribute('href')))).sort(), droits.sort());
      await chercher.fill('893');
      assert.equal(await menu.locator('a[href^="rovers"], a[href^="acces-stations"]').count(), 0);
    }
    await page.keyboard.press('Escape');
  }
  await page.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
  await ouvrir('bases.html');
  await index();
  assert.equal(await bouton.innerText(), 'Index');
  assert.equal(await lien('compte.html').innerText(), 'My account');
  console.log('ok    anglais et droits des quatre profils');
}).catch(e => { console.error(e); process.exitCode = 1; });
