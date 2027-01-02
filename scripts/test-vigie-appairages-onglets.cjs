// SPDX-License-Identifier: AGPL-3.0-or-later
// Bases › Appairages : un onglet montre seulement son contenu, reste choisi pendant les relectures, suit
// l'adresse (lien direct, ancienne adresse, Retour, Suivant, Actualiser) et le clavier (flèches, Début, Fin) ;
// rôles donnés au lecteur d'écran ; les demandes à accepter s'ouvrent d'origine et leur nombre reste sur
// l'onglet ; les saisies en cours survivent au changement d'onglet et ne cachent pas une demande qui arrive ;
// la réponse du hub se lit dans l'onglet ouvert ; textes des Stations écrits tels quels.
// Données en mémoire, écritures interceptées.
// Usage : node scripts/test-vigie-appairages-onglets.cjs <dossier vigie> <dossier de pages.js>
//         [CAPTURES=dossier : une image par onglet, par langue et par largeur]
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const essai = require('./vigie-ergonomie.cjs');

const ONGLETS = ['demandes', 'auto', 'decisions', 'liees', 'invitations'];
const TITRES = {
  fr: {
    demandes: ['Demandes en attente : détails', 'OBS', 'PRETE'], auto: ['Validation automatique', 'Limites de la validation automatique', 'Inscription sans compte'],
    decisions: ['Décisions des dernières 24 h'], liees: ['Stations reliées'], invitations: ['Invitations du parc'],
    noms: ['Demandes', 'Validation automatique', 'Décisions des dernières 24 h', 'Stations reliées', 'Invitations du parc']
  },
  en: {
    demandes: ['Pending requests: details', 'OBS', 'PRETE'], auto: ['Automatic approval', 'Automatic approval limits', 'Registration without an account'],
    decisions: ['Decisions of the last 24 h'], liees: ['Linked Stations'], invitations: ['Fleet invitations'],
    noms: ['Requests', 'Automatic approval', 'Decisions of the last 24 h', 'Linked Stations', 'Fleet invitations']
  }
};
const P = '/api/v1/pairing';

essai(async ({ page, bloc, api, ouvrir, lectures, dir, erreurs }) => {
  const jeu = JSON.parse(fs.readFileSync(path.join(dir, '..', 'tests', 'vigie', 'appairages.json'), 'utf8')).api;
  const heure = n => new Date(Date.now() + n * 3600000).toISOString();
  const suivi = structuredClone(jeu[P]);
  api[P] = suivi;
  api[P + '/auto'] = structuredClone(jeu[P + '/auto']);
  api['/api/v1/register/settings'] = { enabled: false, default_enabled: false, delai_jours: 7, places: 10, places_par_adresse: 3 };
  api['/api/v1/auth/totp'] = { enabled: false, policy: 'optional' };
  suivi.requests.forEach(r => { r.expires_at = heure(0.2); });
  suivi.requests.push(
    { id: 'pr1.auto', state: 'done', name: 'Moulin', peer_ip: '192.0.2.x', mountpoint: 'MOUL', created_base: true, decided_how: 'auto', decided_at: heure(-2) },
    { id: 'pr1.refus', state: 'refused', name: 'Inconnue', peer_ip: '192.0.2.x', decided_how: 'admin', decided_by: 'admin', decided_at: heure(-3), reason: 'station inconnue du réseau' });
  suivi.observations = [{ mountpoint: 'OBS', lat: 48, lon: 7, distance_km: 0.1, ppp_m: 0.016, neighbours_m: 0.09 }];
  suivi.in_service = ['PRETE'];
  api[P + '/linked'] = { stations: [
    { station_id: 'a'.repeat(64), name: 'Ferme du Nord', mountpoints: ['NORD1', 'NORD2'] },
    { station_id: 'b'.repeat(64), name: 'SUD', kind: 'password', mountpoints: ['SUD'] }] };
  api['/api/v1/station-invitations'] = { invitations: [
    { id: 'inv-1', station_id: 'st-1', mountpoint: 'NORD1', state: 'issued', expires_at: heure(72) }], next: null };
  await page.emulateMedia({ reducedMotion: 'reduce' });
  await page.routeWebSocket('**/*', () => {});
  const demandes = [];
  let repondre = null;  // réponse d'une écriture, à la place de la réponse d'origine
  await page.route('**/api/**', async r => {
    const q = r.request(), u = new URL(q.url());
    if (q.method() === 'GET') return r.fallback();
    demandes.push(q.method() + ' ' + u.pathname);
    if (repondre) return repondre(r);
    const m = /\/pairing\/([^/]+)\/accept$/.exec(u.pathname);
    if (m) suivi.requests = suivi.requests.filter(x => x.id !== decodeURIComponent(m[1]));
    return r.fulfill({ json: { mountpoints: ['SABL'], created_base: true } });
  });
  const main = bloc.locator('main'), nav = main.locator('nav.base-onglets');
  const onglet = k => nav.locator('a[href="#' + k + '"]');
  const nombre = () => onglet('demandes').locator('span').allTextContents();
  const choisi = () => nav.locator('a[aria-current="page"]').evaluateAll(l => l.map(a => a.getAttribute('href').slice(1)));
  const attribut = nom => nav.locator('a').evaluateAll((l, n) => l.map(a => a.getAttribute(n)), nom);
  const verifier = async (cle, attendus = TITRES.fr[cle]) => {
    await page.waitForFunction(k => { const a = document.querySelector('[data-lang]:not([hidden]) .base-onglets a[aria-current="page"]'); return a && a.getAttribute('href') === '#' + k; }, cle);
    assert.deepEqual(await choisi(), [cle], 'un seul onglet choisi');
    // Lecteur d'écran : une barre d'onglets, un onglet choisi, seul arrêt de tabulation, et son contenu relié.
    const cles = (await attribut('href')).map(h => h.slice(1)), panneau = main.getByRole('tabpanel');
    assert.equal(await main.getByRole('tablist').getByRole('tab').count(), cles.length);
    assert.deepEqual(await attribut('aria-selected'), cles.map(k => String(k === cle)), 'onglet choisi annoncé');
    assert.deepEqual(await attribut('tabindex'), cles.map(k => k === cle ? '0' : '-1'), 'un seul arrêt de tabulation');
    assert.deepEqual([await panneau.count(), await panneau.getAttribute('aria-labelledby')], [1, await onglet(cle).getAttribute('id')], 'contenu nommé par son onglet');
    assert((await attribut('aria-controls')).every(i => i === 'pa-contenu') && await panneau.getAttribute('id') === 'pa-contenu', 'onglets reliés au contenu');
    assert.deepEqual((await main.locator('section h2, section h3').allTextContents()).map(t => t.trim()).sort(), [...attendus].sort(), cle + ' : seulement son contenu');
    assert.equal(await main.locator('.demande-station').count() > 0, cle === 'demandes' && suivi.requests.some(r => r.state === 'pending'), cle + ' : demandes dans leur onglet');
  };
  const aller = async adresse => { await page.goto('about:blank'); await ouvrir(adresse); };
  const ok = t => console.log('ok    ' + t);
  // Un mot tient sur une ligne : un seul rectangle par mot, dans toute la page.
  const coupes = () => main.evaluate(t => {
    const mauvais = [], w = document.createTreeWalker(t, NodeFilter.SHOW_TEXT);
    while (w.nextNode()) for (const m of w.currentNode.data.matchAll(/[\p{L}\p{N}]+/gu)) {
      const r = document.createRange();
      r.setStart(w.currentNode, m.index); r.setEnd(w.currentNode, m.index + m[0].length);
      if (new Set([...r.getClientRects()].filter(b => b.width > 0).map(b => Math.round(b.top))).size > 1) mauvais.push(m[0]);
    }
    return mauvais;
  });

  for (const lang of ['fr', 'en']) for (const largeur of [1726, 390]) {
    const t = TITRES[lang], ici = lang + ' ' + largeur + ' px';
    await page.setViewportSize({ width: largeur, height: 950 });
    await ouvrir('appairages.html');
    await page.evaluate(l => localStorage.setItem('rtkc.lang', l), lang);
    await aller('appairages.html');
    await verifier('demandes', t.demandes);
    assert.deepEqual(await nav.locator('a').evaluateAll(l => l.map(a => a.firstChild.textContent)), t.noms);
    // L'essentiel d'abord : la première demande et son bouton avant tout le reste.
    assert.equal(await main.locator('.g > section').first().getByRole('button', { name: lang === 'fr' ? 'Accepter' : 'Accept', exact: true }).count(), 1);
    // Les onglets ne bougent pas quand on passe de l'un à l'autre.
    const haut = (await nav.boundingBox()).y;
    for (const k of [...ONGLETS.slice(1), 'demandes']) {
      await onglet(k).click();
      await verifier(k, t[k]);
      assert.equal(new URL(page.url()).hash, '#' + k);
      assert.deepEqual(await nombre(), ['3'], k + ' : demandes en attente toujours signalées');
      assert(await onglet(k).evaluate(a => a === document.activeElement), 'le focus reste sur l’onglet');
      assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), k + ' : aucun défilement de côté');
      assert(await nav.locator('a').evaluateAll(l => l.every(a => { const b = a.getBoundingClientRect(); return b.left >= 0 && b.right <= innerWidth && b.height >= 44; })), k + ' : onglets tous visibles');
      assert.deepEqual(await coupes(), [], ici + ' ' + k + ' : aucun mot coupé');
      assert.equal((await nav.boundingBox()).y + await page.evaluate(() => scrollY), haut, k + ' : barre d’onglets à la même place');
      if (process.env.CAPTURES) {
        fs.mkdirSync(process.env.CAPTURES, { recursive: true });
        await page.screenshot({ path: path.join(process.env.CAPTURES, k + '-' + lang + '-' + largeur + '.png'), fullPage: true });
      }
    }
    ok(ici + ' : cinq onglets, chacun son contenu');

    await page.goBack(); await verifier('invitations', t.invitations);
    await page.goBack(); await verifier('liees', t.liees);
    await page.goForward(); await verifier('invitations', t.invitations);
    await page.reload(); await verifier('invitations', t.invitations);
    // Clavier : flèches en boucle, Début, Fin ; Tab quitte la barre pour le contenu et Maj+Tab revient à l'onglet.
    await onglet('demandes').focus();
    for (const [touche, k] of [['Space', 'demandes'], ['ArrowRight', 'auto'], ['ArrowRight', 'decisions'], ['ArrowLeft', 'auto'], ['Home', 'demandes'],
      ['ArrowLeft', 'invitations'], ['ArrowRight', 'demandes'], ['End', 'invitations']]) {
      await page.keyboard.press(touche);
      await verifier(k, t[k]);
      assert(await onglet(k).evaluate(a => a === document.activeElement), touche + ' : le focus suit l’onglet');
    }
    await page.keyboard.press('Tab');
    assert.equal(await page.evaluate(() => document.activeElement.id), 'pa-lots', 'Tab : premier réglage de l’onglet');
    await page.keyboard.press('Shift+Tab');
    assert(await onglet('invitations').evaluate(a => a === document.activeElement), 'Maj+Tab : retour à l’onglet');
    await onglet('demandes').focus();
    await page.keyboard.press('Enter');
    await verifier('demandes', t.demandes);
    assert.equal(await main.getByRole('tab', { name: lang === 'fr' ? 'Demandes 3 en attente' : 'Requests 3 pending', exact: true }).count(), 1, 'nombre de demandes lu avec l’onglet');
    ok(ici + ' : Retour, Suivant, Actualiser et clavier');
  }
  await page.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));

  // Aucun grand vide : chaque ligne de cartes va d'un bord à l'autre, quel que soit leur nombre.
  await page.setViewportSize({ width: 1726, height: 950 });
  const modele = suivi.requests[1], decidees = suivi.requests.filter(r => r.state !== 'pending'), attente = suivi.requests.filter(r => r.state === 'pending');
  for (let n = 1; n <= 8; n++) {
    suivi.requests = [...Array.from({ length: n }, (_, i) => ({ ...modele, id: 'n' + i, name: 'Station ' + i })), ...decidees];
    await aller('appairages.html');
    await verifier('demandes');
    assert.equal(await main.locator('.demande-station').count(), n);
    const vides = await main.locator('.g').first().evaluate(g => {
      const lignes = {}, l = g.getBoundingClientRect().width;
      g.querySelectorAll('.demande-station').forEach(s => { const b = s.getBoundingClientRect(); (lignes[Math.round(b.top)] ||= []).push(b.width); });
      return Object.values(lignes).map(x => Math.round(l - x.reduce((a, b) => a + b) - 20 * (x.length - 1)));
    });
    assert(vides.every(v => Math.abs(v) <= 2), n + ' demandes : lignes pleines (' + vides + ')');
    if (process.env.CAPTURES && n < 3) await page.screenshot({ path: path.join(process.env.CAPTURES, 'demandes-' + n + '-fr-1726.png'), fullPage: true });
  }
  suivi.requests = [...attente, ...decidees];
  ok('lignes de demandes pleines, de 1 à 8');

  // Saisies en cours : gardées d'un onglet à l'autre, à la relecture et si une lecture échoue. Horloge pilotée.
  await page.clock.install();
  await aller('appairages.html');
  await verifier('demandes');
  const nomBase = main.locator('.demande-station').nth(1).locator('[data-pa-mp]');
  // Le point de montage vient de la Station : il ne se change pas ici.
  const nomDonne = await nomBase.inputValue();
  assert(nomDonne && !(await nomBase.isEditable()), 'nom de la base en lecture seule');
  await onglet('auto').click(); await verifier('auto');
  await main.locator('#pa-max').fill('7');
  await onglet('invitations').click(); await verifier('invitations');
  await main.locator('#pa-lots').setInputFiles([{ name: 'batch-a.json', mimeType: 'application/json', buffer: Buffer.from('{}') }]);
  await onglet('auto').click(); await verifier('auto');
  assert.equal(await main.locator('#pa-max').inputValue(), '7');
  const relire = async () => {
    const n = lectures.filter(l => l === P).length;
    await page.clock.runFor(11000);
    for (let i = 0; i < 100 && lectures.filter(l => l === P).length === n; i++) await new Promise(r => setTimeout(r, 30));
    assert(lectures.filter(l => l === P).length > n, 'relecture faite');
  };
  // Champ qui a encore le focus : ni la relecture ni « Retour » ne l'effacent, et son texte ne passe pas dans
  // un champ de l'autre onglet.
  await main.locator('#pa-ip').fill('2');
  await relire();
  assert.equal(await main.locator('#pa-ip').inputValue(), '2', 'champ en cours gardé à la relecture');
  await onglet('demandes').click(); await verifier('demandes');
  const noms = () => main.locator('[data-pa-mp]').evaluateAll(l => l.map(e => e.value));
  const avant = await noms();
  await onglet('auto').click(); await verifier('auto');
  await main.locator('#pa-max').fill('8');
  await page.goBack(); await verifier('demandes');
  assert.deepEqual(await noms(), avant, 'aucun nom de base changé');
  await page.goForward(); await verifier('auto');
  assert.deepEqual(await main.locator('#pa-max, #pa-ip').evaluateAll(l => l.map(e => e.value)), ['8', '2']);
  await main.locator('#pa-max').fill('7');
  await onglet('decisions').click(); await verifier('decisions');
  await onglet('auto').click(); await verifier('auto');
  suivi.requests.unshift({ ...modele, id: 'nouvelle', name: 'Nouvelle' });
  await relire();
  await page.waitForFunction(() => /4/.test(document.querySelector('[data-lang]:not([hidden]) .base-onglets a').textContent));
  await verifier('auto');
  assert.equal(await main.locator('#pa-max').inputValue(), '7', 'saisie gardée à la relecture');
  // Demandes illisibles : l'onglet reste, son contenu aussi, et le nombre est dit inconnu.
  api[P] = r => r.fulfill({ status: 500, json: {} });
  await relire();
  await page.waitForFunction(() => /\?/.test(document.querySelector('[data-lang]:not([hidden]) .base-onglets a').textContent));
  await verifier('auto');
  assert.equal(await main.locator('#pa-max').inputValue(), '7');
  await onglet('decisions').click(); await verifier('decisions');
  await main.getByText(/Les décisions n’ont pas pu être lues/).waitFor();
  api[P] = suivi;
  suivi.requests.shift();
  const reprise = lectures.filter(l => l === P).length;
  await main.getByRole('link', { name: 'Réessayer' }).click();
  await main.getByText('station inconnue du réseau').waitFor();
  assert(lectures.filter(l => l === P).length > reprise);
  await verifier('decisions');
  // Une autre lecture en échec : son onglet reste et le dit.
  const invitations = api['/api/v1/station-invitations'];
  api['/api/v1/station-invitations'] = r => r.fulfill({ status: 500, json: {} });
  await onglet('invitations').click(); await verifier('invitations');
  assert.equal(await main.locator('#pa-lots').evaluate(e => e.files.length && e.files[0].name), 'batch-a.json', 'fichiers choisis gardés');
  await relire();
  await main.getByText(/Les invitations n’ont pas pu être lues/).waitFor();
  await verifier('invitations');
  assert.equal(await main.locator('#pa-lots').evaluate(e => e.files.length), 1, 'fichiers gardés à la relecture');
  api['/api/v1/station-invitations'] = invitations;
  await onglet('demandes').click(); await verifier('demandes');
  assert.equal(await nomBase.inputValue(), nomDonne);
  ok('saisies gardées, onglet gardé pendant les relectures et les échecs');

  // Champ modifié puis quitté, sans enregistrer : la page suit toujours le hub. Une demande qui arrive se voit,
  // dans un autre onglet comme dans celui des demandes, et la saisie reste marquée « modifié ».
  const marque = champ => champ.evaluate(e => e.closest('.fd').classList.contains('mod'));
  const arrive = async (champ, texte, total) => {
    await champ.click(); await page.keyboard.press('Control+A'); await page.keyboard.type(texte); await page.keyboard.press('Tab');
    await page.evaluate(() => document.activeElement.blur());
    suivi.requests.push({ ...modele, id: 'arrivee' + total, name: 'Arrivée ' + total });
    await relire();
    await page.waitForFunction(n => new RegExp(n).test(document.querySelector('[data-lang]:not([hidden]) .base-onglets a').textContent), String(total));
    assert.deepEqual([await champ.inputValue(), await marque(champ)], [texte, true], 'saisie quittée gardée et marquée');
  };
  suivi.requests.push({ ...modele, id: 'arrivee4', name: 'Arrivée 4' });
  await relire();
  await page.waitForFunction(() => /4/.test(document.querySelector('[data-lang]:not([hidden]) .base-onglets a').textContent));
  assert.equal(await main.locator('.demande-station').count(), 4, 'demande arrivée affichée');
  await onglet('auto').click(); await verifier('auto');
  await arrive(main.locator('#pa-max'), '6', 5);
  await onglet('demandes').click(); await verifier('demandes');
  await onglet('auto').click(); await verifier('auto');
  const max = main.locator('#pa-max');
  assert.deepEqual([await max.inputValue(), await marque(max)], ['6', true], 'marque « modifié » gardée d’un onglet à l’autre');
  await onglet('demandes').click(); await verifier('demandes');
  suivi.requests = suivi.requests.filter(r => !/^arrivee/.test(r.id));
  await relire();
  await page.waitForFunction(() => /3/.test(document.querySelector('[data-lang]:not([hidden]) .base-onglets a').textContent));
  ok('une saisie en cours ne cache pas une demande qui arrive');

  // Réponse du hub après un changement d'onglet : lue dans l'onglet ouvert, et une seule fois.
  let finir;
  const lente = (statut, erreur) => { repondre = r => new Promise(f => { finir = () => f(r.fulfill({ status: statut, json: { error: erreur } })); }); };
  const accepter = main.locator('.demande-station').nth(1).getByRole('button', { name: 'Accepter', exact: true });
  const refus = main.locator('.msg').filter({ hasText: 'refus de l’essai' });
  lente(409, 'refus de l’essai');
  await accepter.click();
  await onglet('liees').click(); await verifier('liees');
  await onglet('demandes').click(); await verifier('demandes');
  assert(await accepter.isDisabled(), 'accord en cours d’envoi : pas de second envoi possible');
  await onglet('liees').click(); await verifier('liees');
  finir(); await refus.waitFor();
  await verifier('liees');
  await onglet('demandes').click(); await verifier('demandes');
  assert.deepEqual([await refus.count(), await accepter.isEnabled()], [1, true], 'refus lu une fois, accord de nouveau possible');
  // « Retour » pendant l'envoi : la fenêtre attend la réponse et la montre.
  lente(500, 'refus de l’essai');
  await main.locator('.demande-station').nth(1).getByRole('button', { name: 'Refuser', exact: true }).click();
  const fenetre = bloc.locator('.dlg');
  await fenetre.getByRole('button', { name: 'Refuser', exact: true }).click();
  await page.goBack(); await verifier('liees');
  finir(); await fenetre.locator('.msg').filter({ hasText: 'refus de l’essai' }).waitFor();
  await fenetre.getByRole('button', { name: 'Annuler', exact: true }).click();
  assert.equal(await fenetre.count(), 0);
  await onglet('demandes').click(); await verifier('demandes');
  assert.deepEqual(demandes.splice(0), ['POST ' + P + '/pr1.maquette2/accept', 'POST ' + P + '/pr1.maquette2/refuse']);
  repondre = null;
  ok('réponse du hub lue dans l’onglet ouvert');

  // Accepter : une seule demande envoyée, le nombre suit.
  await main.locator('.demande-station').nth(1).getByRole('button', { name: 'Accepter', exact: true }).click();
  await main.getByText(/Nouvelle base reliée : SABL/).waitFor();
  assert.deepEqual(demandes, ['POST ' + P + '/pr1.maquette2/accept']);
  assert.deepEqual(await nombre(), ['2']);

  // Lien vers les décisions depuis la validation automatique ; « Retour » ferme la fenêtre ouverte.
  await onglet('auto').click(); await verifier('auto');
  await main.getByRole('link', { name: '« Décisions des dernières 24 h »' }).click();
  await verifier('decisions');
  await main.getByRole('button', { name: 'Annuler la validation', exact: true }).click();
  await bloc.locator('.dlg').waitFor();
  await page.goBack(); await verifier('auto');
  assert.equal(await bloc.locator('.dlg').count(), 0);
  assert.equal(demandes.length, 1, 'rien envoyé');
  ok('accord, lien entre onglets et fenêtre fermée au retour');

  // Téléphone, liste longue : le lien suivi depuis le bas de l'onglet mène au début des décisions.
  await page.setViewportSize({ width: 390, height: 700 });
  const auto1 = suivi.requests.find(r => r.id === 'pr1.auto'), courtes = suivi.requests;
  suivi.requests = [...courtes, ...Array.from({ length: 60 }, (_, i) => ({ ...auto1, id: 'longue' + i }))];
  await aller('appairages.html#auto'); await verifier('auto');
  const versDecisions = main.getByRole('link', { name: '« Décisions des dernières 24 h »' });
  assert.match(await versDecisions.evaluate(a => getComputedStyle(a).textDecorationLine), /underline/, 'lien reconnaissable sans la couleur');
  await versDecisions.evaluate(a => a.scrollIntoView({ block: 'start' }));
  await versDecisions.click(); await verifier('decisions');
  const debut = (await main.locator('h2').first().boundingBox()).y;
  assert(debut >= 0 && debut < 700, 'décisions montrées depuis le haut (' + Math.round(debut) + ' px)');
  suivi.requests = courtes;
  await page.setViewportSize({ width: 1726, height: 950 });
  ok('téléphone : le lien mène au début des décisions');

  // Liens directs, adresse inconnue, ancienne adresse du back-office, bouton de l'Accueil.
  for (const k of ONGLETS) { await aller('appairages.html#' + k); await verifier(k); }
  await aller('appairages.html#inconnu'); await verifier('demandes');
  await aller('appairages.html#pa-liees'); await verifier('liees');
  await page.evaluate(() => { location.hash = 'inconnu'; }); await verifier('demandes');
  await aller('accueil.html#/bases/appairages');
  await page.waitForURL(/\/vigie\/appairages\.html$/);
  await verifier('demandes');
  // Onglets de l'ancien back-office : chacun a son onglet ici.
  for (const k of ['demandes', 'auto', 'invitations']) {
    await aller('accueil.html#/bases/appairages/' + k);
    await page.waitForURL(new RegExp('/vigie/appairages\\.html#' + k + '$'));
    await verifier(k);
  }
  await aller('accueil.html');
  await main.locator('a[href^="appairages.html"], button').filter({ hasText: 'Voir les demandes' }).first().click();
  await page.waitForURL(/\/vigie\/appairages\.html$/);
  await verifier('demandes');
  ok('liens directs et liens des autres pages');

  // Textes venus des Stations : écrits tels quels dans chaque onglet, jamais lus comme du balisage.
  const piege = '<img src=x>"\'&';
  const propres = [structuredClone(suivi.requests), structuredClone(api[P + '/linked']), structuredClone(invitations)];
  suivi.requests.forEach(r => { r.name = r.peer_ip = r.version = piege; if (r.reason) r.reason = piege; if (r.receivers) r.receivers = [piege]; if (r.proposed) r.proposed = [piege]; });
  api[P + '/linked'].stations.forEach(s => { s.name = piege; });
  invitations.invitations.forEach(i => { i.station_id = i.mountpoint = i.token_id = piege; });
  for (const k of ONGLETS) {
    await aller('appairages.html#' + k); await verifier(k);
    assert.equal(await main.locator('img').count(), 0, k + ' : aucun balisage venu d’une Station');
    if (k !== 'auto') assert((await main.locator('.g').textContent()).includes(piege), k + ' : texte écrit tel quel');
  }
  suivi.requests = propres[0]; api[P + '/linked'] = propres[1]; api['/api/v1/station-invitations'] = propres[2];
  ok('textes échappés dans chaque onglet');

  // Administrateur sans double authentification, même exigée : aucun onglet n’ajoute de bandeau ni de lien.
  api['/api/v1/auth/totp'].policy = 'required';
  for (const k of ONGLETS) {
    await aller('appairages.html#' + k); await verifier(k);
    assert.doesNotMatch(await main.innerText(), /double authentification/i, k);
    assert.equal(await main.getByRole('link', { name: 'L’activer', exact: true }).count(), 0, k);
    assert.equal(await main.getByRole('link', { name: 'La rendre facultative', exact: true }).count(), 0, k);
  }
  api['/api/v1/auth/totp'].policy = 'optional';

  // Rôles : opérateur, tous les onglets ; propriétaire et lecteur, la page dit à qui elle est réservée.
  for (const role of ['operator', 'owner', 'viewer']) {
    api['/api/v1/me'].role = role;
    const equipe = role === 'operator';
    api[P] = equipe ? suivi : r => r.fulfill({ status: 403, json: {} });
    await aller('appairages.html#invitations');
    await page.waitForFunction(n => document.querySelectorAll('[data-lang]:not([hidden]) .base-onglets a').length === n, equipe ? 5 : 1);
    if (equipe) {
      await verifier('invitations');
      assert.equal(await main.locator('#pa-lots').count(), 0, 'import réservé aux administrateurs');
    } else {
      assert.deepEqual(await choisi(), ['demandes']);
      assert.match(await main.innerText(), /Réservé aux opérateurs et administrateurs/);
      assert.deepEqual(await nombre(), []);
      assert.equal(await main.locator('button').count(), 0);
    }
  }
  ok('onglets de chaque rôle');
  assert.deepEqual(erreurs, []);
}).catch(e => { console.error(e); process.exitCode = 1; });
