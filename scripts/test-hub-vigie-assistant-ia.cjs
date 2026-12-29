// SPDX-License-Identifier: AGPL-3.0-or-later
// Page Vigie « Système › Assistant IA » (docs/hub-c/assistant-ia.md) dans Chromium, contre le vrai hub C
// lancé par c/rtkc-hub/tools/essai_ia_reglages.py sur une base jetable, avec de faux serveurs d'IA
// (127.0.0.1 seulement ; toute autre adresse est refusée). Politique de sécurité bloquante : aucune
// violation permise, aucune erreur de script. Tout se fait à la souris et au clavier, comme une personne :
//   - rien de choisi ni d'allumé d'origine, « Clé » jamais préremplie ;
//   - clé refusée, clé acceptée, allumage, question, limite ; clé absente de la page après envoi ;
//   - changer de fournisseur : la perte de la clé est dite avant ; IA du réseau sans clé, sans coût, mais
//     avec une limite de demandes par mois, réglable et appliquée ;
//   - comptes des IA extérieures, propositions, ancienne adresse comptes.html#ia ;
//   - ce qui est gardé : durée dite et réglée par l'administrateur seul, empreinte du résumé envoyé ;
//     le lecteur ne voit ni question ni réponse, et la page le lui dit ;
//   - dire qu'une IA a écrit : « Texte produit par une IA, à vérifier » sous chaque réponse, ancienne ou
//     nouvelle ; rappel, près de la question, des pannes que le hub ne voit pas ; un message à une
//     Station proposé par une IA part avec la mention que la page annonce, un message écrit à la main sans ;
//   - rôles : opérateur (lit, demande, ne règle pas), lecteur, propriétaire ; français et anglais ;
//   - aucun débordement à 1440 et 390 px.
// Avec --sans-2fa 1 (hub où HUB_MFA=required, administrateur sans double authentification) : allumer,
// essayer et créer un compte IA sont refusés, et la page dit quoi faire, en français et en anglais.
// Usage : node scripts/test-hub-vigie-assistant-ia.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE
//         --local http://127.0.0.1:PORT_IA --base NOM_D_UNE_BASE [--captures DOSSIER] [--sans-2fa 1]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const path = require('path');

const a = {};
const v = process.argv.slice(2);
for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
if (!a.hub || !a.mdp || !a.local || !a.base || [a.hub, a.local].some((u) => new URL(u).hostname !== '127.0.0.1')) {
  console.error('usage : --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --local http://127.0.0.1:PORT --base BASE [--captures DOSSIER]');
  process.exit(2);
}
const HUB = a.hub.replace(/\/$/, '');
const BONNE = 'cle-factice-bonne-0123456789-AB12', MAUVAISE = 'cle-factice-perimee-0123456789-EF56';
const MDP2 = 'MotDePasseCompteFactice-0002';
let n = 0;
function ok(cond, quoi) { n++; assert(cond, quoi); console.log('ok    ' + quoi); }

(async () => {
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  const ouvrirContexte = async (user, mdp, lg, largeur) => {
    const ctx = await nav.newContext({ viewport: { width: largeur || 1440, height: 900 }, locale: lg === 'en' ? 'en-GB' : 'fr-FR', timezoneId: 'UTC' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    await ctx.addInitScript((l) => { try { localStorage.setItem('rtkc.lang', l); } catch (e) { /* stockage refusé */ } }, lg);
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to|Vigie :/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const st = await p.evaluate(async ([u, m]) => (await fetch('/api/v1/auth/login', { method: 'POST', credentials: 'same-origin',
      headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username: u, password: m }) })).status, [user, mdp]);
    assert.equal(st, 200, 'connexion de ' + user);
    return { ctx, p, m: p.locator('[data-lang]:not([hidden]) main') };
  };
  const api = (p, methode, chemin, corps, jeton) => p.evaluate(async ([me, c, co, j]) => {
    const r = await fetch(c, { method: me, credentials: j ? 'omit' : 'same-origin', headers: { 'content-type': 'application/json', ...(j ? { authorization: 'Bearer ' + j } : {}) }, body: co ? JSON.stringify(co) : undefined });
    return { s: r.status, j: await r.json().catch(() => null) };
  }, [methode, chemin, corps, jeton]);
  const attendre = (loc, texte) => loc.filter({ hasText: texte }).first().waitFor({ state: 'visible', timeout: 15000 });
  const debord = (p) => p.evaluate(() => document.documentElement.scrollWidth - document.documentElement.clientWidth);
  const capture = async (p, nom) => {
    const m = p.locator('[data-lang]:not([hidden]) main');
    for (const l of [1440, 390]) {
      await p.setViewportSize({ width: l, height: 900 });
      await p.waitForTimeout(150);
      assert((await debord(p)) <= 0, `${nom} : débordement horizontal à ${l} px`);
      // Champs, boutons et textes : rien ne sort de la page non plus.
      const hors = await m.evaluate((x, w) => [...x.querySelectorAll('button,input,select,textarea,p,h1,h2,h3,summary')].filter((e) => { const r = e.getBoundingClientRect(); return r.width && (r.right > w + 1 || r.left < -1); }).map((e) => e.id || e.textContent.slice(0, 40)), l);
      assert.deepEqual(hors, [], `${nom} : hors de la page à ${l} px`);
      if (a.captures) { await p.screenshot({ path: path.join(a.captures, `${nom}-${l}.png`), fullPage: true }); }
    }
    await p.setViewportSize({ width: 1440, height: 900 });
    ok(true, `${nom} : rien ne déborde à 1440 et 390 px`);
  };
  // Sous chaque réponse, et nulle part ailleurs : la mention, visible, juste après le texte de l'IA.
  const mentions = async (loc, texte) => {
    const rep = await loc.locator('[data-ia-reponse]').count(), men = await loc.locator('[data-ia-mention]').allTextContents();
    const suit = await loc.locator('[data-ia-reponse] + [data-ia-mention]').count();
    return rep > 0 && men.length === rep && suit === rep && men.every((x) => x === texte);
  };
  const MENTION_FR = 'Texte produit par une IA, à vérifier.', MENTION_EN = 'Text produced by an AI, to be checked.';
  // Le rappel est dans la carte de la question, entre le champ et le bouton ; son lien mène à la liste du manuel.
  const rappel = async (p, m, texte, lien) => {
    const r = m.locator('#ia-question #ia-rappel'), ou = async (s) => (await m.locator(s).boundingBox()).y;
    const l = await r.locator('a').getAttribute('href');
    const page = await p.evaluate(async (u) => { const x = await fetch(u); return { s: x.status, t: await x.text() }; }, l.split('#')[0]);
    return (await r.isVisible()) && (await r.innerText()).startsWith(texte) && (await ou('#ag-question')) < (await ou('#ia-rappel'))
      && (await ou('#ia-rappel')) < (await ou('#ag-demander')) && l === lien && page.s === 200 && page.t.includes(`id="${l.split('#')[1]}"`);
  };
  const saisirCle = async (m, cle) => { await m.locator('#ia-cle').fill(cle); await m.locator('#ia-essayer').click(); };
  // Administrateur sans double authentification, sur un hub qui l'exige : rien ne se fait, et c'est dit.
  const sansDeuxFacteurs = async () => {
    for (const [lg, dit, lien, creer, nouveau] of [
      ['fr', 'Rien n’a été fait : cette action demande la double authentification. Activez-la dans votre compte, puis recommencez.', 'Ouvrir mon compte', 'Créer', 'Nouveau compte IA'],
      ['en', 'Nothing was done: this action requires two-factor authentication. Enable it in your account, then try again.', 'Open my account', 'Create', 'New AI account']]) {
      const { ctx, p, m } = await ouvrirContexte('admin', a.mdp, lg);
      await p.goto(HUB + '/vigie/agents.html', { waitUntil: 'networkidle' });
      const inter = m.locator('#ia-inter .interrupteur');
      await inter.waitFor();
      for (const [quoi, bouton, zone] of [['allumer', inter, '#ia-msg-etat'], ['essayer', m.locator('#ia-essayer'), '#ia-msg-votre']]) {
        await bouton.click();
        await attendre(m.locator(zone), dit);
        ok((await m.locator(zone + ' a').innerText()) === lien && (await m.locator(zone + ' a').getAttribute('href')) === 'compte.html',
          `sans double authentification (${lg}) : ${quoi} refusé, la page dit quoi faire et mène au compte`);
      }
      ok((await inter.getAttribute('data-on')) === 'false', `sans double authentification (${lg}) : l’assistant reste éteint`);
      await m.locator('#exterieures summary').first().click();
      await m.getByRole('button', { name: nouveau }).click();
      const dlg = p.locator('.dlg');
      await dlg.locator('#ia-nom').fill('Agent refusé');
      await dlg.getByRole('button', { name: creer }).click();
      await attendre(dlg.locator('.msg'), dit);
      ok((await dlg.locator('#ia-nom').inputValue()) === 'Agent refusé' && !/ai1\./.test(await dlg.innerText()),
        `sans double authentification (${lg}) : créer un compte IA refusé, aucun jeton, la saisie reste`);
      await p.keyboard.press('Escape');
      await dlg.waitFor({ state: 'detached' });
      await capture(p, 'sans-2fa-' + lg);
      await ctx.close();
    }
    ok(violations.length === 0, `aucune violation de la politique de sécurité ni erreur de script (${violations.join(' | ')})`);
  };
  try {
    if (a['sans-2fa']) {
      await sansDeuxFacteurs();
      await nav.close();
      console.log(`test-hub-vigie-assistant-ia (sans double authentification) : ${n} vérifications, 0 échec`);
      return;
    }
    // ---- administrateur
    const { ctx, p, m } = await ouvrirContexte('admin', a.mdp, 'fr');
    const inter = m.locator('#ia-inter .interrupteur');
    await p.goto(HUB + '/vigie/agents.html', { waitUntil: 'networkidle' });
    await m.locator('#ia-etat').waitFor();
    ok((await m.locator('h1').innerText()) === 'Assistant IA', 'titre « Assistant IA »');
    ok((await m.locator('#ia-phrase').innerText()) === 'L’assistant est éteint. Rien ne part vers une IA.', 'd’origine : éteint, dit en une phrase');
    ok((await inter.count()) === 1 && (await inter.getAttribute('role')) === 'img' && (await inter.getAttribute('data-on')) === 'false', 'un seul interrupteur, sans effet tant que rien n’est choisi');
    ok((await m.locator('#ia-sous').innerText()) === 'Pour l’allumer, réglez d’abord votre IA ci-dessous.', 'ce qu’il faut faire est dit');
    ok((await m.locator('#ia-four').inputValue()) === '' && (await m.locator('#ia-four option:checked').innerText()) === 'Choisissez…', 'hub neuf : aucun fournisseur présélectionné, « Choisissez… »');
    ok((await m.locator('#ia-origine').innerText()).endsWith('Aucun n’est choisi d’avance.') && (await m.locator('#ia-limite, #ia-mois').count()) === 0, 'hub neuf : « Aucun n’est choisi d’avance », ni limite ni dépense');
    ok((await m.locator('.bilan-page').innerText()) === 'Propositions en attente · 0' && await m.locator('.bilan-page').evaluate((x) => { const r = x.parentElement.getBoundingClientRect(); return r.width <= 1 && r.height <= 1; }),
      'aucune proposition : pas de barre à l’écran, le texte reste pour les lecteurs d’écran');
    // éteint, sur ordinateur : « Ce qui est gardé » est sous « Votre IA » ; sur téléphone et au clavier, l'ordre ne change pas
    const place = () => m.evaluate((x) => ['ia-votre', 'ia-part', 'ia-garde-carte'].map((id) => { const r = x.querySelector('#' + id).getBoundingClientRect(); return [Math.round(r.left), Math.round(r.top), Math.round(r.bottom)]; }));
    const [v1, p1, g1] = await place();
    ok(g1[0] === v1[0] && p1[0] > v1[0] && g1[1] >= v1[2] && g1[1] - v1[2] <= 24, 'ordinateur : « Ce qui est gardé » juste sous « Votre IA »');
    await p.setViewportSize({ width: 390, height: 900 });
    await p.waitForTimeout(150);
    const [v2, p2, g2] = await place();
    ok(v2[2] <= p2[1] && p2[2] <= g2[1], 'téléphone : Votre IA, Ce qui part, Ce qui est gardé, dans cet ordre');
    await p.setViewportSize({ width: 1440, height: 900 });
    ok(await m.evaluate((x) => { const l = ['ia-votre', 'ia-part', 'ia-garde-carte'].map((id) => x.querySelector('#' + id)); return l.every((e, i) => !i || !!(l[i - 1].compareDocumentPosition(e) & Node.DOCUMENT_POSITION_FOLLOWING)); }),
      'clavier et lecteur d’écran : même ordre qu’avant');
    ok(JSON.stringify(await m.locator('#ia-four option').allTextContents()) === JSON.stringify(['Choisissez…', 'Anthropic', 'Mistral AI', 'OpenAI', 'Une IA sur mon réseau', 'Un autre fournisseur compatible OpenAI']), 'fournisseurs par ordre alphabétique, puis réseau, puis autre');
    ok((await m.locator('#ia-cle').count()) === 0 && (await m.locator('#ag-question').count()) === 0, 'ni clé ni question avant d’avoir choisi');
    const rub = p.locator('[data-lang]:not([hidden]) a[href="agents.html"]');
    ok((await rub.count()) > 0 && (await rub.first().textContent()).trim() === 'Assistant IA', 'menu : « Assistant IA »');
    await capture(p, 'choix-fournisseur');

    await m.locator('#ia-four').selectOption('openai');
    await m.locator('#ia-cle').waitFor();
    ok((await m.locator('#ia-cle').getAttribute('type')) === 'password' && (await m.locator('#ia-cle').inputValue()) === '', 'champ « Clé » masqué et vide');
    const lien = m.locator('#ia-votre a[target=_blank]');
    ok(/^https:\/\/platform\.openai\.com\//.test(await lien.getAttribute('href')) && /noreferrer/.test(await lien.getAttribute('rel')), 'lien vers la page des clés du fournisseur choisi');
    await m.locator('#ia-essayer').click();
    await attendre(m.locator('#ia-msg-votre'), 'Collez la clé');
    ok(true, 'sans clé : la page le dit, rien n’est envoyé');
    await saisirCle(m, MAUVAISE);
    await attendre(m.locator('#ia-msg-votre'), 'La clé est refusée par OpenAI. Rien n’a été enregistré.');
    ok((await m.locator('#ia-cle').inputValue()) === '', 'clé refusée : dit, champ vidé');
    await capture(p, 'cle-refusee');
    await saisirCle(m, BONNE);
    await attendre(m.locator('#ia-msg-votre'), 'La clé marche.');
    ok((await m.locator('#ia-cle-etat').innerText()).startsWith('Clé enregistrée, finit par …AB12, saisie ici le '), 'clé acceptée : 4 derniers caractères et date');
    ok(!(await p.content()).includes(BONNE) && (await p.evaluate((k) => JSON.stringify({ ...localStorage, ...sessionStorage }).includes(k), BONNE)) === false, 'la clé n’est plus nulle part dans la page');
    ok((await m.locator('#ia-modele').inputValue()) === 'gpt-4.1-mini', 'modèle proposé dans la liste du fournisseur');
    ok((await inter.getAttribute('data-on')) === 'false', 'clé acceptée : l’assistant reste éteint');
    await inter.click();
    await attendre(m.locator('#ia-phrase'), 'L’assistant est allumé : vos questions partent chez OpenAI, modèle gpt-4.1-mini.');
    ok((await inter.getAttribute('aria-checked')) === 'true', 'un clic allume');
    ok((await m.locator('#ia-mois').innerText()) === '0 demande sur 100 · 0 jetons', 'prix inconnu : demandes et jetons, jamais un prix');
    ok(/Prix inconnu du hub/.test(await m.locator('#ia-limite').innerText()), 'prix inconnu : dit');
    await m.locator('#ia-lim').fill('50');
    await m.locator('#ia-lim-ok').click();
    await attendre(m.locator('#ia-msg-limite'), 'Limite enregistrée.');
    ok((await m.locator('#ia-mois').innerText()).includes('sur 50'), 'limite de demandes réglée');
    await m.locator('#ag-question').fill('Quelle base surveiller en premier ?');
    await m.locator('#ag-demander').click();
    await attendre(m.locator('#ag-assistant-msg'), 'Réponse reçue');
    ok((await m.locator('#ia-question').innerText()).includes('Avis fictif.') && (await m.locator('#ia-mois').innerText()) === '1 demande sur 50 · 1 100 jetons', 'réponse sur la même page, dépense à jour');
    ok((await m.locator('#ag-question').inputValue()) === '', 'question envoyée : champ vidé');
    ok(await mentions(m.locator('#ia-question'), MENTION_FR) && (await m.locator('[data-ia-mention]').first().isVisible()),
      'sous la réponse : « Texte produit par une IA, à vérifier. »');
    ok(await rappel(p, m, 'Le hub ne voit pas toutes les pannes, et l’IA ne sait que ce que le hub lui envoie.', '/manuel#pannes-non-vues'),
      'près de la question : rappel des pannes que le hub ne voit pas, lien vers la liste du manuel');
    // ce qui est gardé : dit sur la page, réglé par l'administrateur
    const garde = m.locator('#ia-garde-carte');
    ok((await garde.locator('#ia-garde-txt').innerText()).endsWith('Ce texte est effacé après 30 jours.') && (await garde.innerText()).includes('restent 31 jours')
      && (await garde.innerText()).includes('Seuls les opérateurs et les administrateurs lisent ce texte.') && (await m.locator('#ia-garde').inputValue()) === '30',
      'ce qui est gardé : 30 jours d’origine, chiffres 31 jours, texte réservé, dit sur la page');
    ok((await garde.innerText()).includes('Garder plus de 30 jours est un choix de l’administrateur : indiquez-le dans la politique de confidentialité de votre service.'),
      'ce qui est gardé : rappel de la politique de confidentialité au-delà de 30 jours');
    ok(/Empreinte du résumé envoyé \(SHA-256\) : [0-9a-f]{64}/.test(await m.locator('#ia-question').innerText()) && (await m.locator('#ia-texte-reserve').count()) === 0,
      'administrateur : question, réponse et empreinte du résumé envoyé');
    await m.locator('#ia-garde').fill('0');
    await m.locator('#ia-garde-ok').click();
    await attendre(m.locator('#ia-msg-garde'), 'Donnez un nombre de jours, de 1 à 182.');
    await m.locator('#ia-garde').fill('7');
    await m.locator('#ia-garde-ok').click();
    await attendre(m.locator('#ia-msg-garde'), 'Durée enregistrée : 7 jours.');
    ok((await garde.locator('#ia-garde-txt').innerText()).endsWith('Ce texte est effacé après 7 jours.') && (await m.locator('#ia-garde').inputValue()) === '7',
      'durée gardée réglée à 7 jours, dite aussitôt');
    await capture(p, 'allume');
    // la page Données, qui réunit toutes les durées, dit aussi celle-là et mène à son réglage
    await p.goto(HUB + '/vigie/systeme-donnees.html', { waitUntil: 'networkidle' });
    await m.locator('#conservation > summary').click();
    const versIa = m.locator('.liens-garde a[href="agents.html#ia-garde-carte"]');
    await attendre(versIa, 'Demandes à l’assistant IA');
    ok((await versIa.innerText()) === 'Demandes à l’assistant IA · 7 jours', 'page Données : durée gardée des demandes à l’assistant');
    await versIa.click();
    await m.locator('#ia-garde-carte').waitFor();
    ok(/agents\.html#ia-garde-carte$/.test(p.url()) && (await m.locator('#ia-garde').inputValue()) === '7', 'page Données : le lien mène au réglage');

    // changer de fournisseur : dit avant
    ok(await m.locator('#ia-perdue').isHidden(), 'même fournisseur : pas d’avertissement');
    await m.locator('#ia-four').selectOption('mistral');
    ok((await m.locator('#ia-perdue').innerText()) === 'La clé enregistrée sera retirée : elle ne sert que pour api.openai.com.', 'autre fournisseur : la perte de la clé est dite avant');
    await m.locator('#ia-four').selectOption('reseau');
    await m.locator('#ia-adr').fill('http://8.8.8.8/v1');
    await m.locator('#ia-essayer').click();
    await attendre(m.locator('#ia-msg-votre'), 'Adresse refusée : sans HTTPS, seule une adresse de votre réseau local est permise. Rien n’a été enregistré.');
    ok(true, 'adresse publique refusée pour une IA du réseau');
    await m.locator('#ia-adr').fill(a.local);
    await m.locator('#ia-essayer').click();
    await attendre(m.locator('#ia-msg-votre'), 'Votre IA répond.');
    ok((await m.locator('#ia-phrase').innerText()).startsWith('L’assistant est éteint.') && (await m.locator('#ia-modele').inputValue()) === '', 'IA du réseau : sans clé, éteinte, modèle à choisir');
    ok((await m.locator('#ia-question, #ia-rappel').count()) === 0 && await mentions(m.locator('[data-pli="anciennes"]'), MENTION_FR),
      'assistant éteint : les anciennes réponses portent la même mention');
    await m.locator('#ia-modele').selectOption('llama3.2:3b');
    await attendre(m.locator('#ia-msg-votre'), 'Modèle : llama3.2:3b.');
    await inter.click();
    await attendre(m.locator('#ia-phrase'), 'Le hub n’envoie rien hors de votre réseau.');
    ok((await m.locator('#ia-limite').innerText()).includes('Aucun coût chez un fournisseur') && !/Prix inconnu/.test(await m.locator('#ia-limite').innerText()), 'IA du réseau : aucun coût, dit');
    ok((await m.locator('#ia-mois').innerText()) === '0 demande sur 50 · 1 100 jetons' && (await m.locator('#ia-lim').inputValue()) === '50', 'IA du réseau : limite de demandes par mois, montrée et réglable ; celle faite à l’autre IA n’y compte pas');
    ok((await m.locator('#ia-toutes').innerText()) === 'La limite compte les demandes à l’IA choisie ici. Ce mois, à toutes les IA : 1.', 'IA du réseau : le total à toutes les IA est dit');
    await m.locator('#ia-lim').fill('1');
    await m.locator('#ia-lim-ok').click();
    await attendre(m.locator('#ia-mois'), '0 demande sur 1 ·');
    await m.locator('#ag-question').fill('Quelle base surveiller ensuite ?');
    await m.locator('#ag-demander').click();
    await attendre(m.locator('#ia-mois'), '1 demande sur 1 ·');
    await m.locator('#ag-question').fill('Et ensuite ?');
    await m.locator('#ag-demander').click();
    await attendre(m.locator('#ag-assistant-msg'), 'limite du mois atteinte : 1 demandes sur 1');
    ok((await m.locator('#ia-mois').innerText()).startsWith('1 demande sur 1 ·'), 'IA du réseau : à la limite, la question est refusée et la page le dit');
    await m.locator('#ag-question').fill('');
    await m.locator('#ia-lim').fill('50');
    await m.locator('#ia-lim-ok').click();
    await attendre(m.locator('#ia-mois'), '1 demande sur 50 ·');
    await capture(p, 'ia-locale');
    // demande partie sans réponse lisible (réponse du hub simulée) : la page dit qu'elle compte
    await p.route('**/api/v1/ai/ask', (r) => r.fulfill({ json: { id: 1, status: 'failed', error: 'la machine ne répond pas', counted: true } }), { times: 1 });
    await m.locator('#ag-question').fill('Question sans réponse ?');
    await m.locator('#ag-demander').click();
    await attendre(m.locator('#ag-assistant-msg'), 'la machine ne répond pas. Demande partie sans réponse lisible : l’IA a pu la traiter, elle compte dans la limite du mois.');
    ok(true, 'demande partie sans réponse lisible : la page dit qu’elle compte dans la limite');
    await m.locator('#ag-question').fill('');

    // prix connu
    await m.locator('#ia-four').selectOption('anthropic');
    await saisirCle(m, BONNE);
    await attendre(m.locator('#ia-msg-votre'), 'La clé marche.');
    ok((await m.locator('#ia-origine').innerText()).endsWith('Choix enregistré sur cette page\u00a0: Anthropic.'), 'hub déjà réglé : la page dit d’où vient le choix');
    ok(/\$ sur 20 \$/.test(await m.locator('#ia-mois').innerText()), 'prix connu : dépense du mois sur le plafond');
    await m.locator('#ia-retirer').click();
    await p.locator('.dlg').getByRole('button', { name: 'Retirer la clé' }).click();
    await attendre(m.locator('#ia-msg-votre'), 'Clé retirée.');
    ok((await m.locator('#ia-cle-etat').count()) === 0 && (await inter.getAttribute('role')) === 'img', 'clé retirée : l’interrupteur attend une nouvelle clé');

    // ---- IA extérieures, ancienne adresse
    await p.goto(HUB + '/vigie/comptes.html#ia', { waitUntil: 'networkidle' });
    await p.waitForURL(/agents\.html#exterieures$/);
    const ext = m.locator('#exterieures');
    await ext.waitFor();
    ok((await ext.getAttribute('open')) !== null, 'comptes.html#ia mène au pli ouvert « IA extérieures »');
    ok((await p.evaluate(() => document.querySelector('[data-lang]:not([hidden]) main #exterieures').getBoundingClientRect().top)) < 500, 'la page est descendue jusqu’au pli');
    await m.getByRole('button', { name: 'Nouveau compte IA' }).click();
    await p.locator('#ia-nom').fill('Agent d’essai');
    await p.locator('.dlg').getByRole('button', { name: 'Créer' }).click();
    const dlg = p.locator('.dlg').filter({ hasText: 'Jeton du compte IA' });
    await dlg.waitFor();
    const jeton = (await dlg.innerText()).match(/ai1\.\S+/)[0];
    await dlg.getByRole('button', { name: 'Fermer' }).click();
    for (const t of ['Note à lire', 'Note à refuser']) {
      const r = await api(p, 'POST', '/api/v1/agent/proposals', { kind: 'note', title: t, rationale: 'Raison de l’essai.' }, jeton);
      assert.equal(r.s, 200, JSON.stringify(r));
    }
    await p.reload({ waitUntil: 'networkidle' });
    await attendre(ext, 'Note à lire');
    ok((await ext.locator('summary').first().innerText()).includes('2'), 'pastille : 2 propositions en attente');
    {
      // La barre mène à la première proposition : au clavier, pli refermé, et une seconde fois de suite.
      const barre = m.locator('.bilan-page'), lien = barre.getByRole('link', { name: 'Voir les propositions', exact: true });
      ok((await barre.innerText()).includes('Propositions en attente · 2') && await barre.getAttribute('data-etat') === 'warn', 'barre : 2 propositions en attente, avec un lien');
      for (const fois of ['une fois', 'deux fois']) {
        await ext.evaluate((x) => { x.open = false; });
        await p.evaluate(() => window.scrollTo(0, 0));
        await lien.focus();
        await p.keyboard.press('Enter');
        await p.waitForFunction(() => document.activeElement && document.activeElement.hasAttribute('data-en-attente'));
        const vu = await p.evaluate(() => { const e = document.activeElement, r = e.getBoundingClientRect(); return e === document.querySelector('[data-lang]:not([hidden]) main [data-en-attente]') && r.top >= 0 && r.top < innerHeight; });
        ok(vu && await ext.evaluate((x) => x.open), 'lien de la barre suivi ' + fois + ' au clavier : le pli s’ouvre, la première proposition est à l’écran et a le focus');
      }
    }
    ok((await m.locator('#ia-etat').innerText()).includes('éteint'), 'les IA extérieures ne dépendent pas de l’interrupteur');
    // Ce qui est dit des IA extérieures : ce qui existe, et « non essayé » pour chaque famille.
    const familles = async (loc, nonEssaye, pasPossible) => {
      const lignes = await loc.locator('#ia-familles tbody tr').allInnerTexts();
      return lignes.length === 5 && lignes.every((l) => l.includes(nonEssaye)) && lignes.filter((l) => l.includes(pasPossible)).length === 4;
    };
    const texteExt = await ext.innerText();
    ok(!/quelle que soit sa marque|compatible MCP/.test(texteExt), 'IA extérieures : plus de promesse « quelle que soit sa marque »');
    ok(texteExt.includes('le programme rtkc-mcp') && texteExt.includes('Il n’y a pas d’accès par le web') && texteExt.includes('Aucune IA n’a encore été essayée pour de vrai avec ce hub.'),
      'IA extérieures : ce qui existe et ce qui n’a pas été essayé sont dits');
    ok(await familles(ext, 'non essayé', 'pas encore possible'), 'IA extérieures : cinq familles, toutes « non essayé », aucune en ligne');
    ok(!/\bessayé le\b|\bmarche\b|\bcompatible avec\b/.test((await ext.locator('#ia-familles').innerText())), 'IA extérieures : le tableau ne promet rien');
    await p.setViewportSize({ width: 390, height: 900 });
    await p.waitForTimeout(150);
    ok(await p.evaluate(() => { const x = document.querySelector('[data-lang]:not([hidden]) main #ia-familles'); return x.scrollWidth <= x.clientWidth; }),
      'IA extérieures : à 390 px, les trois colonnes du tableau tiennent sans défilement');
    await p.setViewportSize({ width: 1440, height: 900 });
    await capture(p, 'ia-exterieures');
    const prop = (t) => ext.locator('#ag-props [data-id]').filter({ hasText: t });
    await prop('Note à lire').getByRole('button', { name: 'Marquer comme lue' }).click();
    await attendre(ext, 'Proposition traitée.');
    await prop('Note à refuser').getByRole('button', { name: 'Refuser' }).click();
    await attendre(ext, 'Proposition refusée.');
    await attendre(ext, 'Aucune proposition en attente.');
    await ext.locator('#ag-filtre').selectOption('');
    await attendre(prop('Note à refuser'), 'refusée');
    ok((await prop('').count()) === 2, 'propositions acceptée et refusée, relues avec « toutes »');
    ok((await ext.locator('[data-ia-ajout]').count()) === 0, 'une note n’est pas un message : aucune mention annoncée');
    // Alerte à acquitter : niveau, base et texte viennent du hub, quel que soit le titre de la proposition.
    const alerte = (await api(p, 'GET', '/api/v1/alerts?open=true&limit=2000')).j.find((x) => x.key === 'essai:acquitter');
    assert.equal((await api(p, 'POST', '/api/v1/agent/proposals', { kind: 'ack_alert', title: 'Un autre titre', rationale: 'Raison de l’essai.', params: { alert_id: alerte.id } }, jeton)).s, 200);
    await p.reload({ waitUntil: 'networkidle' });
    await attendre(prop('Un autre titre'), `Action proposée : acquitter une alerte n° ${alerte.id} · critique · ${a.base} : « ${alerte.message} »`);
    ok(true, 'alerte à acquitter : la page montre son niveau, sa base et son texte');
    await capture(p, 'alerte-a-acquitter');
    await prop('Un autre titre').getByRole('button', { name: 'Approuver et exécuter' }).click();
    await attendre(ext, 'Proposition traitée.');
    ok((await api(p, 'GET', '/api/v1/alerts?open=true&limit=2000')).j.find((x) => x.id === alerte.id).acked_by !== null, 'approuvé : l’alerte est acquittée');
    // Message à une Station : proposé par une IA, il part avec la mention annoncée ; écrit à la main, sans.
    const TEXTE = 'Vérifiez le câble de l’antenne.';
    assert.equal((await api(p, 'POST', '/api/v1/agent/proposals', { kind: 'station_message', mountpoint: a.base, title: 'Message à la Station',
      rationale: 'Raison de l’essai.', params: { message: TEXTE } }, jeton)).s, 200);
    await p.reload({ waitUntil: 'networkidle' });
    await attendre(prop('Message à la Station'), TEXTE);
    const ajout = await prop('Message à la Station').locator('[data-ia-ajout]').innerText();
    ok(/^Le hub ajoute à la fin du message : « \(rédigé avec une IA, .+\) »\. Le nom de votre compte n’est pas envoyé à la Station\.$/.test(ajout), 'message proposé par une IA : la page dit ce que le hub ajoutera');
    await capture(p, 'message-propose');
    await prop('Message à la Station').getByRole('button', { name: 'Approuver et exécuter' }).click();
    await attendre(ext, 'Proposition traitée.');
    const partis = async () => (await api(p, 'GET', `/api/v1/bases/${a.base}/events?limit=20`)).j.events.filter((x) => x.type === 'operator_message').map((x) => x.message);
    const mention = ajout.match(/« (\(.+\)) »/)[1];
    ok(JSON.stringify(await partis()) === JSON.stringify([`${TEXTE} ${mention}`]), 'approuvé : le message parti finit par la mention annoncée, mot pour mot');
    await p.goto(HUB + '/vigie/base.html?mp=' + encodeURIComponent(a.base), { waitUntil: 'networkidle' });
    await m.getByRole('button', { name: 'Écrire au propriétaire' }).first().click();
    await p.locator('#ec-texte').fill(TEXTE);
    await p.locator('[data-ok]').click();
    await p.locator('#ec-texte').waitFor({ state: 'detached' });
    ok(JSON.stringify((await partis())[0]) === JSON.stringify(TEXTE) && (await partis()).length === 2, 'écrit à la main sur la fiche de la base : le même texte part sans mention');
    await p.goto(HUB + '/vigie/agents.html#exterieures', { waitUntil: 'networkidle' });
    await ext.waitFor();
    assert.equal((await api(p, 'POST', '/api/v1/agent/proposals', { kind: 'note', title: 'Note laissée en attente', rationale: 'Raison de l’essai.' }, jeton)).s, 200);
    await m.getByRole('button', { name: 'Révoquer un compte IA' }).click();
    await p.locator('.dlg').getByRole('button', { name: 'Révoquer' }).click();
    await attendre(ext, 'Compte IA révoqué.');
    await attendre(ext, 'Aucun compte IA.');
    // Proposition périmée : la date et la raison, sans « par » personne, dans les deux langues.
    const perimee = async (lg, filtre) => {
      const l = p.locator('[data-lang]:not([hidden]) main #exterieures');
      if (await l.locator('#ag-filtre').inputValue() !== '') await l.locator('#ag-filtre').selectOption('');
      const x = l.locator('#ag-props [data-id]').filter({ hasText: 'Note laissée en attente' });
      await attendre(x, filtre);
      return !/ par —| by —/.test(await x.innerText());
    };
    ok(await perimee('fr', ' : compte IA échu ou retiré'), 'proposition périmée avec son compte : la date et la raison');
    await p.route('**/api/v1/agent/proposals*', async (rt) => {
      const rep = await rt.fetch(), j = await rep.json();
      j.proposals.forEach((x) => { if (x.status === 'expired') x.decision_note = null; });
      await rt.fulfill({ response: rep, json: j });
    });
    await p.reload({ waitUntil: 'networkidle' });
    await ext.waitFor();
    ok(await perimee('fr', ' : plus de 7 jours sans réponse'), 'proposition périmée après 7 jours : la date et la raison');
    await p.unroute('**/api/v1/agent/proposals*');
    ok((await api(p, 'GET', '/api/v1/agent/proposals', null, jeton)).s === 401, 'compte IA créé puis révoqué ; son jeton ne sert plus');
    ok((await m.innerText()).includes('Toujours en marche, sans IA, sans clé et sans coût : ce sont des règles fixes du hub. Rien à activer.'), 'surveillance interne : montrée pour ce qu’elle est');
    ok((await m.locator('section', { hasText: 'Surveillance automatique du hub (sans IA)' }).count()) >= 1 && !(await m.innerText()).includes('sans IA extérieure'), 'surveillance interne : le titre dit « sans IA »');

    // ---- opérateur, lecteur, propriétaire
    for (const [u, role] of [['op.page', 'operator'], ['lec.page', 'viewer'], ['prop.page', 'owner']]) {
      const r = await api(p, 'POST', '/api/v1/users', { username: u, password: MDP2, role });
      assert.equal(r.s, 200, JSON.stringify(r));
    }
    await p.goto(HUB + '/vigie/agents.html', { waitUntil: 'networkidle' });
    await saisirCle(m, BONNE);
    await attendre(m.locator('#ia-msg-votre'), 'La clé marche.');
    await inter.click();
    await attendre(m.locator('#ia-phrase'), 'L’assistant est allumé');
    await ctx.close();

    const op = await ouvrirContexte('op.page', MDP2, 'en');
    await op.p.goto(HUB + '/vigie/agents.html', { waitUntil: 'networkidle' });
    await op.m.locator('#ia-etat').waitFor();
    ok((await op.m.locator('#ia-phrase').innerText()) === 'The assistant is on: your questions go to Anthropic, model claude-sonnet-5-6.', 'opérateur, en anglais : état lisible');
    ok((await op.m.locator('#ia-inter .interrupteur').getAttribute('role')) === 'img' && (await op.m.locator('#ia-votre').count()) === 0 && (await op.m.locator('#ia-lim').count()) === 0, 'opérateur : ni interrupteur actif, ni clé, ni limite');
    await op.m.locator('#ag-question').fill('Which base first?');
    await op.m.locator('#ag-demander').click();
    await attendre(op.m.locator('#ag-assistant-msg'), 'Answer received ($0.003)');
    ok(true, 'opérateur : pose une question, coût dit');
    const texte = await op.m.innerText();
    ok(!/[éèàùç]|\bIA\b/.test(texte.replace(/Avis fictif\.|admin/g, '')), 'anglais : aucun texte français');
    await op.m.locator('#exterieures summary').first().click();
    const extEn = await op.m.locator('#exterieures').innerText();
    ok(!/whatever its brand/.test(extEn) && !/[éèàùç]|\bIA\b/.test(await op.m.locator('#ia-familles').innerText()) && extEn.includes('No AI has been tried for real with this hub yet.')
      && (await op.m.locator('#ia-familles tbody tr').allInnerTexts()).filter((l) => l.includes('not tried')).length === 5
      && (await op.m.innerText()).includes('The hub’s automatic monitoring (no AI)'), 'anglais : même tableau « not tried », surveillance « no AI »');
    await op.m.locator('#ag-filtre').selectOption('');
    const enPerimee = op.m.locator('#ag-props [data-id]').filter({ hasText: 'Note laissée en attente' });
    await attendre(enPerimee, ': AI account expired or revoked');
    ok(!/ by —|échu/.test(await enPerimee.innerText()), 'anglais : proposition périmée, raison traduite');
    ok((await op.m.locator('#ia-garde-txt').innerText()).endsWith('This text is erased after 7 days.') && (await op.m.locator('#ia-garde, #ia-garde-ok').count()) === 0
      && /Fingerprint of the summary sent \(SHA-256\): [0-9a-f]{64}/.test(await op.m.locator('#ia-question').innerText()),
      'opérateur, en anglais : durée gardée lue, non réglable ; empreinte du résumé envoyé');
    ok(await mentions(op.m.locator('#ia-question'), MENTION_EN) && (await op.m.locator('[data-ia-mention]').count()) >= 2,
      'anglais : « Text produced by an AI, to be checked. » sous chaque réponse');
    ok(await rappel(op.p, op.m, 'The hub does not see every failure, and the AI only knows what the hub sends it.', '/help#unseen-failures'),
      'anglais : rappel des pannes que le hub ne voit pas, lien vers la liste du manuel anglais');
    await capture(op.p, 'operateur-en');
    await op.ctx.close();

    const lec = await ouvrirContexte('lec.page', MDP2, 'fr');
    await lec.p.goto(HUB + '/vigie/agents.html', { waitUntil: 'networkidle' });
    await attendre(lec.m, 'Surveillance automatique du hub');
    ok((await lec.m.locator('#ia-votre, #ag-question, #ag-demander, #ia-lim').count()) === 0 && (await lec.m.locator('#ia-inter .interrupteur').getAttribute('role')) === 'img', 'lecteur : lit l’état, ne règle rien et ne demande rien');
    const vuLecteur = await lec.m.innerText();
    ok((await lec.m.locator('#ia-texte-reserve').innerText()) === 'Le texte des questions et des réponses est réservé aux opérateurs et aux administrateurs.'
      && !/Avis fictif|Which base first|Quelle base surveiller|Empreinte du résumé/.test(vuLecteur) && vuLecteur.includes('répondue'),
      'lecteur : ni question, ni réponse, ni empreinte ; la page dit que ce texte est réservé');
    ok((await lec.m.locator('[data-ia-mention], #ia-rappel').count()) === 0, 'lecteur : aucune réponse montrée, donc aucune mention');
    ok((await lec.m.locator('#ia-garde-txt').innerText()).endsWith('Ce texte est effacé après 7 jours.') && (await lec.m.locator('#ia-garde, #ia-garde-ok').count()) === 0,
      'lecteur : durée gardée lue, non réglable');
    await capture(lec.p, 'lecteur');
    await lec.m.locator('#exterieures summary').first().click();
    ok((await lec.m.locator('#exterieures').getByRole('button').count()) === 0, 'lecteur : aucun bouton sur les IA extérieures');
    await lec.ctx.close();

    const pr = await ouvrirContexte('prop.page', MDP2, 'fr');
    await pr.p.goto(HUB + '/vigie/comptes.html#ia', { waitUntil: 'networkidle' });
    await attendre(pr.m, 'Votre compte');
    ok(/comptes\.html/.test(pr.p.url()) && (await pr.p.locator('[data-lang]:not([hidden]) a[href="agents.html"]').count()) === 0, 'propriétaire : reste sur son compte, pas d’entrée « Assistant IA »');
    await pr.ctx.close();
    ok(violations.length === 0, `aucune violation de la politique de sécurité ni erreur de script (${violations.join(' | ')})`);
  } finally {
    await nav.close();
  }
  console.log(`test-hub-vigie-assistant-ia : ${n} vérifications, 0 échec`);
})().catch((e) => {
  console.error('ÉCHEC ' + (e && e.stack ? e.stack.slice(0, 1500) : e));
  process.exit(1);
});
