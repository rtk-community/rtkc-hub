// SPDX-License-Identifier: AGPL-3.0-or-later
// Système › Comptes et droits : un onglet montre seulement son contenu, reste choisi pendant les
// relectures, suit l'adresse (lien direct, Retour, Actualiser) et le clavier ; droits lisibles sans mot
// coupé ; double vérification facultative en couleur neutre. Données en mémoire, écritures interceptées.
// Usage : node scripts/test-vigie-comptes-onglets.cjs <dossier vigie> <dossier de pages.js>
//         [CAPTURES=dossier : une image par onglet et par largeur]
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const essai = require('./vigie-ergonomie.cjs');

const PARTIES = {
  personnes: ['Personnes', 'Votre compte', 'Sécurité et notifications', 'Invitations'],
  roles: ['Ce que permet chaque rôle'],
  ia: ['Comptes IA', 'Jetons des agents IA'],
  appareils: ['Appareils connectés']
};

essai(async ({ page, bloc, api, ouvrir, lectures, dir, erreurs }) => {
  const jeu = JSON.parse(fs.readFileSync(path.join(dir, '..', 'tests', 'vigie', 'comptes.json'), 'utf8')).api;
  for (const cle of Object.keys(jeu)) {
    if (!/branding|overview|\/bases/.test(cle)) api[cle.split('?')[0]] = structuredClone(jeu[cle]);
  }
  api['/api/v1/me'].username = 'admin';
  // Libellés du hub, dont les mots longs qui étaient coupés.
  api['/api/v1/roles'].rights[0].label = 'Voir l’état du réseau (bases, alertes, statistiques)';
  api['/api/v1/roles'].rights[1].label = 'Voir le caster et les connexions ouvertes';
  api['/api/v1/auth/totp'].enabled = false;
  const sessions = api['/api/v1/me/sessions'].sessions;
  api['/api/v1/bases'] = (r, u) => r.fulfill({ json: u.searchParams.get('rights') === 'owners'
    ? { rights: 'owners', owners: [{ owner_id: 3, total: 3, items: ['QVNT', 'QVNS', 'QVNE'] }, { owner_id: 4, total: 1, items: ['MOUL'] }] } : { items: [] } });
  // Cartes à leur place dès l'affichage (réglage « réduire les animations » de l'appareil).
  await page.emulateMedia({ reducedMotion: 'reduce' });
  await page.routeWebSocket('**/*', () => {});
  const demandes = [];
  let statut = 200;
  await page.route('**/api/**', async r => {
    const q = r.request(), u = new URL(q.url());
    if (q.method() === 'GET') return r.fallback();
    demandes.push(q.method() + ' ' + u.pathname);
    if (statut !== 200) return r.fulfill({ status: statut, json: { error: 'Conflit' } });
    const s = /^\/api\/v1\/me\/sessions\/(.+)$/.exec(u.pathname);
    if (s) sessions.splice(sessions.findIndex(x => x.id === s[1]), 1);
    return r.fulfill({ json: {} });
  });
  const main = bloc.locator('main'), nav = main.locator('nav.sections-comptes');
  const titres = () => main.locator('section h2, section h3').allTextContents().then(l => l.map(t => t.trim()));
  const choisi = () => nav.locator('a[aria-current="page"]').evaluateAll(l => l.map(a => a.getAttribute('href').slice(1)));
  const verifier = async (cle, attendus = PARTIES[cle]) => {
    await page.waitForFunction(k => { const a = document.querySelector('[data-lang]:not([hidden]) .sections-comptes a[aria-current="page"]'); return a && a.getAttribute('href') === '#' + k; }, cle);
    assert.deepEqual(await choisi(), [cle], 'un seul onglet choisi');
    assert.deepEqual((await titres()).sort(), [...attendus].sort(), cle + ' : seulement son contenu');
  };
  const onglet = k => nav.locator('a[href="#' + k + '"]');
  const ok = t => console.log('ok    ' + t);

  for (const largeur of [1726, 390]) {
    await page.setViewportSize({ width: largeur, height: 950 });
    const parties = largeur === 390 ? { ...PARTIES, personnes: [...PARTIES.personnes, 'Modifier un compte'] } : PARTIES;
    await page.goto('about:blank');
    await ouvrir('comptes.html');
    await verifier('personnes', parties.personnes);
    for (const k of ['roles', 'ia', 'appareils', 'personnes']) {
      await onglet(k).click();
      await verifier(k, parties[k]);
      assert.equal(new URL(page.url()).hash, '#' + k);
      assert(await onglet(k).evaluate(a => a === document.activeElement), 'le focus reste sur l’onglet');
      assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), k + ' : aucun défilement de côté');
      // Tous les onglets sont à l'écran, assez hauts pour le doigt.
      assert(await nav.locator('a').evaluateAll(l => l.every(a => { const b = a.getBoundingClientRect(); return b.left >= 0 && b.right <= innerWidth && b.height >= 44; })), k + ' : onglets tous visibles');
      if (process.env.CAPTURES) {
        fs.mkdirSync(process.env.CAPTURES, { recursive: true });
        await page.screenshot({ path: path.join(process.env.CAPTURES, k + '-' + largeur + '.png'), fullPage: true });
      }
    }
    ok(largeur + ' px : quatre onglets, chacun son contenu');

    await page.goBack(); await verifier('appareils');
    await page.goBack(); await verifier('ia');
    await page.goForward(); await verifier('appareils');
    await page.reload(); await verifier('appareils');
    ok(largeur + ' px : Retour, Suivant et Actualiser gardent l’onglet');

    await onglet('personnes').focus();
    await page.keyboard.press('Tab');
    await page.keyboard.press('Enter');
    await verifier('roles');
    await page.keyboard.press('Tab');
    await page.keyboard.press('Enter');
    await verifier('ia');
    ok(largeur + ' px : onglets au clavier');

    // Un mot tient sur une ligne : un seul rectangle par mot, dans toutes les cellules du tableau.
    await onglet('roles').click();
    await verifier('roles');
    const droits = main.locator('.droits-roles');
    const coupes = await droits.evaluate(t => {
      const mauvais = [], w = document.createTreeWalker(t, NodeFilter.SHOW_TEXT);
      while (w.nextNode()) for (const m of w.currentNode.data.matchAll(/[\p{L}]+/gu)) {
        const r = document.createRange();
        r.setStart(w.currentNode, m.index); r.setEnd(w.currentNode, m.index + m[0].length);
        if (new Set([...r.getClientRects()].map(b => Math.round(b.top))).size > 1) mauvais.push(m[0]);
      }
      return mauvais;
    });
    assert.deepEqual(coupes, [], 'aucun mot coupé');
    assert(await droits.evaluate(t => t.querySelector('td').getBoundingClientRect().width >= 140), 'première colonne assez large');
    if (largeur === 390) {
      await droits.evaluate(t => { t.scrollLeft = 9999; });
      assert(await droits.evaluate(t => t.querySelector('td').getBoundingClientRect().left >= t.getBoundingClientRect().left - 1), 'le nom du droit reste visible quand on fait défiler les rôles');
    } else {
      const [t, n] = [await droits.boundingBox(), await nav.boundingBox()];
      assert(t.width > n.width * 0.9, 'tableau sur toute la largeur');
    }
    ok(largeur + ' px : droits sans mot coupé');
  }

  // Aucun grand vide à l'écran large : les deux colonnes de « Personnes » se suivent de près.
  await page.setViewportSize({ width: 1726, height: 950 });
  await ouvrir('comptes.html');
  await verifier('personnes');
  const trous = await main.locator('.pile').evaluateAll(l => l.map(c => {
    const s = [...c.children].map(e => e.getBoundingClientRect());
    return Math.max(...s.slice(1).map((b, i) => b.top - s[i].bottom), ...s.map(b => c.getBoundingClientRect().width - b.width));
  }));
  assert(trous.length === 2 && trous.every(t => t <= 30), 'pas de vide entre les cartes ni à côté : ' + trous);
  // Le bouton « Modifier » de chaque personne est à l'écran sans faire défiler le tableau.
  assert(await main.locator('.personnes-comptes').evaluate(t => t.scrollWidth <= t.clientWidth + 1), 'tableau des personnes entier');

  // Facultative : neutre. Demandée par la règle du hub : signalée.
  const cartes = main.locator('.rappel-dv, section:has(h2:text-is("Votre compte")), section:has(h2:text-is("Personnes")) td');
  const orange = () => cartes.evaluateAll(l => l.some(e => /--warnt?\b/.test(e.outerHTML)));
  assert.equal(await main.locator('.rappel-dv').count(), 1, 'rappel toujours proposé');
  assert.equal(await orange(), false, 'double vérification facultative : couleur neutre');
  api['/api/v1/auth/totp'].policy = 'required';
  await page.reload();
  await verifier('personnes');
  assert.equal(await orange(), true, 'double vérification exigée par le hub : signalée');
  api['/api/v1/auth/totp'].policy = 'optional';
  ok('double vérification neutre quand elle est facultative');

  // Lien direct, relectures périodiques et lecture en échec : l'onglet reste. Horloge pilotée.
  await page.clock.install();
  await page.goto('about:blank');
  await ouvrir('comptes.html#ia');
  await verifier('ia');
  for (const [cle, valeur] of [['agents', { agents: [] }], ['agents', r => r.fulfill({ status: 500, json: {} })]]) {
    api['/api/v1/' + cle] = valeur;
    const n = lectures.filter(l => l === '/api/v1/agents').length;
    await page.clock.runFor(61000);
    await assert.doesNotReject(async () => { for (let i = 0; i < 100 && lectures.filter(l => l === '/api/v1/agents').length === n; i++) await new Promise(r => setTimeout(r, 30)); });
    assert(lectures.filter(l => l === '/api/v1/agents').length > n, 'relecture faite');
    await main.getByText(typeof valeur === 'function' ? 'liste indisponible' : 'Aucun compte IA.', { exact: true }).waitFor();
    assert.deepEqual(await choisi(), ['ia']);
  }
  api['/api/v1/agents'] = structuredClone(jeu['/api/v1/agents']);
  api['/api/v1/roles'] = r => r.fulfill({ status: 500, json: {} });
  await page.goto('about:blank');
  await ouvrir('comptes.html#roles');
  await verifier('roles');
  await main.getByText('Les droits de chaque rôle n’ont pas pu être lus.', { exact: true }).waitFor();
  api['/api/v1/roles'] = structuredClone(jeu['/api/v1/roles']);
  ok('lien direct et relectures : onglet gardé');

  // Appareils : refus dit dans la page, puis un seul appareil déconnecté, puis tous les autres.
  sessions.push({ ...sessions[1], id: 'troisieme', ip: '203.0.113.9' });
  await page.goto('about:blank');
  await ouvrir('comptes.html#appareils');
  await verifier('appareils');
  assert.equal(await main.locator('.appareils-compte tbody tr').count(), 3);
  assert.equal(await main.locator('.appareils-compte button').count(), 2, 'pas de bouton pour cet appareil');
  assert.equal(await bloc.locator('.dlg').count(), 0, 'liste dans la page, sans fenêtre');
  const un = main.getByRole('button', { name: 'Déconnecter : téléphone (203.0.113.9)', exact: true });
  statut = 409;
  await un.click();
  await main.getByText('Conflit', { exact: true }).waitFor();
  assert(await un.isEnabled(), 'nouvel essai possible');
  statut = 200; demandes.length = 0;
  await un.click();
  await main.getByText('Appareil déconnecté.', { exact: true }).waitFor();
  assert.deepEqual(demandes, ['DELETE /api/v1/me/sessions/troisieme']);
  const tous = main.getByRole('button', { name: 'Déconnecter les autres appareils', exact: true });
  await tous.click();
  await main.getByText('Les autres appareils sont déconnectés.', { exact: true }).waitFor();
  assert.deepEqual(demandes.slice(1), ['DELETE /api/v1/me/sessions/Nog76MFHcfY7pQKv']);
  assert(await tous.isDisabled());
  assert.match(await main.innerText(), /Aucun autre appareil connecté/);
  await verifier('appareils');
  ok('appareils déconnectés depuis leur onglet');

  // Retour du navigateur sous une fenêtre ouverte : elle se ferme avec l'onglet qui l'a ouverte.
  await onglet('ia').click();
  await main.getByRole('button', { name: 'Nouveau compte IA', exact: true }).click();
  await bloc.locator('.dlg').waitFor();
  await page.goBack();
  await verifier('appareils');
  assert.equal(await bloc.locator('.dlg').count(), 0);

  // Depuis Agents : le lien et la fenêtre des propositions mènent à l'onglet des comptes IA.
  await ouvrir('agents.html');
  const relire = main.getByRole('link', { name: 'Relire les propositions' });
  assert.equal(await relire.getAttribute('href'), 'comptes.html#ia');
  await relire.click();
  await page.locator('.dlg').getByRole('link', { name: 'Ouvrir « Comptes IA »' }).click();
  await page.waitForURL(/\/vigie\/comptes\.html#ia$/);
  await verifier('ia');
  ok('lien direct depuis Agents');

  // Chaque rôle : seulement les onglets utiles ; une adresse d'un autre onglet montre le premier.
  for (const role of ['operator', 'viewer', 'owner']) {
    api['/api/v1/me'].role = role;
    await page.goto('about:blank');
    await ouvrir('comptes.html#ia');
    const op = role === 'operator';
    await verifier(op ? 'ia' : 'personnes', op ? ['Comptes IA'] : ['Votre compte', 'Sécurité et notifications']);
    assert.deepEqual(await nav.locator('a').evaluateAll(l => l.map(a => a.firstChild.textContent)),
      op ? ['Votre compte', 'Rôles et droits', 'Comptes IA', 'Appareils connectés'] : ['Votre compte', 'Rôles et droits', 'Appareils connectés']);
    if (op) {
      assert.equal(await main.getByRole('button', { name: 'Accepter', exact: true }).count(), 2, 'un opérateur relit les propositions');
      assert.doesNotMatch(await main.innerText(), /Aucun compte IA/, 'liste réservée : rien d’affirmé');
    }
  }
  api['/api/v1/me'].role = 'admin';
  await page.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
  await page.goto('about:blank');
  await ouvrir('comptes.html#appareils');
  await verifier('appareils', ['Signed-in devices']);
  assert.deepEqual(await nav.locator('a').evaluateAll(l => l.map(a => a.firstChild.textContent)), ['People', 'Roles and rights', 'AI accounts', 'Signed-in devices']);
  ok('onglets de chaque rôle, anglais');
  assert.deepEqual(erreurs, []);
}).catch(e => { console.error(e); process.exitCode = 1; });
