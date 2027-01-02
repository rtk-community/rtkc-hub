// SPDX-License-Identifier: AGPL-3.0-or-later
// Pages « Bases › Liste et carte » (/vigie/bases.html) et fiche d'une base (/vigie/base.html#CODE) de
// l'interface Vigie, dans Chromium, contre le vrai hub C lancé par c/rtkc-hub/tools/essai_vigie_ui.py
// sur une base jetable (127.0.0.1 seulement ; toute autre adresse est refusée). Politique de sécurité
// en mode bloquant : aucune violation permise, aucune erreur de script.
// Les données sont créées par l'API du hub ; chaque fonction est essayée dans la page, et ce qu'elle
// enregistre est relu par l'API : liste et recherche, carte (choix d'une base), relier une base
// (identifiants montrés une fois), actions groupées, export, fiche (en-tête, onglets), situation de
// l'antenne, prévenir le propriétaire (réglage coupé, puis sans propriétaire), écrire au propriétaire
// (message à la station, relu dans l'historique), pause et remise en service, réglages (interrupteur,
// nom et antenne, position ECEF juste et fausse, propriétaire, identifiants, archivage), base
// inconnue, téléphone et anglais ; « Proposer au propriétaire » une mise à jour de la Station (propre au
// hub C) : proposition par l'équipe, acceptation par le propriétaire dans sa propre session (plan de
// mise à jour créé pour cette base seule, relu par l'API), refus et retrait.
// Usage : node scripts/test-hub-vigie-bases.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
  if (!a.hub || !a.mdp || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-bases.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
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

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  try {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', acceptDownloads: true });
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
    eq((await api('POST', '/api/v1/auth/login', { username: 'admin', password: a.mdp })).s, 200, 'connexion de l\'administrateur');

    // Données : deux bases réelles créées par l'API du hub.
    for (const [mp, nom, lat, lon] of [['VGB1', 'Essai Vigie un', 47.2184, -1.5536], ['VGB2', 'Essai Vigie deux', 48.1173, -1.6778]]) {
      const r = await api('POST', '/api/v1/bases', { mountpoint: mp, origin: 'local', identifier: nom, lat, lon });
      ok(r.s === 200 && r.j && r.j.mountpoint === mp, `base ${mp} créée par l'API (${r.s})`);
    }

    const vis = () => p.locator('[data-lang]:not([hidden])');
    const main = () => vis().locator('main');
    const voile = () => vis().locator('.voile');
    const bouton = (texte) => vis().getByRole('button', { name: texte, exact: true });
    const lien = (texte) => main().getByRole('link', { name: texte, exact: true });
    const attendreTexte = (texte) => p.waitForFunction((t) => {
      const m = document.querySelector('[data-lang]:not([hidden]) .app');
      return m && m.innerText.includes(t);
    }, texte, { timeout: 10000 });
    // Action qui écrit : attend la réponse du hub à cet appel (et non une pause fixe, trop courte sur une
    // machine chargée), puis la relecture complète de la page qui suit (« rafraichir » : la coquille relit
    // /api/v1/branding/name puis les données de la page, et ne redessine qu'une fois toutes les réponses
    // reçues). On attend donc que plus aucun appel /api/ ne soit en cours : sinon l'action suivante (choix
    // dans une liste) pourrait être effacée par ce dessin tardif.
    const apresReponse = async (methode, motif, agir) => {
      let ecrit = null, relu;
      const enCours = new Set();
      const relue = new Promise((ok) => { relu = ok; });
      const estApi = (r) => new URL(r.url()).pathname.startsWith('/api/');
      const part = (r) => { if (estApi(r)) enCours.add(r); };
      const fini = (r) => { enCours.delete(r); };
      const suivre = (x) => {
        const chemin = new URL(x.url()).pathname;
        if (!ecrit && x.request().method() === methode && motif.test(chemin)) { ecrit = x; if (!x.ok()) relu(); }
        else if (ecrit && x.request().method() === 'GET' && chemin === '/api/v1/branding/name') relu();
      };
      p.on('request', part); p.on('requestfinished', fini); p.on('requestfailed', fini);
      p.on('response', suivre);
      let minuterie;
      try {
        await agir();
        const limite = new Promise((_, ko) => { minuterie = setTimeout(() => ko(new Error('pas de réponse ni de relecture après ' + methode)), 30000); });
        await Promise.race([relue, limite]);
        // Fin de la relecture : aucun appel /api/ en cours pendant 300 ms d'affilée.
        await Promise.race([limite, (async () => {
          let calme = 0;
          while (calme < 3) { await p.waitForTimeout(100); calme = enCours.size === 0 ? calme + 1 : 0; }
        })()]);
      } finally {
        clearTimeout(minuterie);
        p.off('response', suivre); p.off('request', part); p.off('requestfinished', fini); p.off('requestfailed', fini);
      }
      await p.waitForTimeout(600);
    };

    // ---- Liste et carte
    await p.goto(HUB + '/vigie/bases.html', { waitUntil: 'networkidle' });
    await attendreTexte('VGB1');
    const texte = await main().innerText();
    ok(texte.includes('VGB1') && texte.includes('VGB2'), 'liste : les deux bases du hub');
    ok(texte.includes('Essai Vigie un'), 'liste : nom du lieu donné par le hub');
    ok(await main().locator('svg [tabindex]').count() >= 2, 'carte : un repère par base placée');
    await main().locator('svg [tabindex]').first().click();
    await p.waitForTimeout(200);
    ok(/Ouvrir la fiche/.test(await main().innerText()), 'carte : base choisie, lien vers sa fiche');
    await p.fill('#bq', 'VGB2');
    await p.waitForTimeout(300);
    const tb = await main().locator('table').last().innerText();
    ok(tb.includes('VGB2') && !tb.includes('VGB1'), 'recherche : seule VGB2 reste dans la liste');
    eq(await p.evaluate(() => document.activeElement && document.activeElement.id), 'bq', 'recherche : curseur gardé dans le champ');
    await p.fill('#bq', '');
    await p.waitForTimeout(300);

    // Export CSV
    const [dl] = await Promise.all([p.waitForEvent('download'), bouton('Exporter la liste').click()]);
    const flux = await dl.createReadStream();
    let csv = '';
    for await (const c of flux) csv += c;
    ok(csv.startsWith('point_de_montage,') && csv.includes('VGB1') && csv.includes('VGB2'), 'export : fichier CSV des bases filtrées');

    // Actions groupées : PPP sur la base cochée
    await main().getByRole('checkbox', { name: 'Choisir VGB1' }).check();
    await p.waitForTimeout(200);
    await p.selectOption('#bact', { label: 'activer le suivi PPP' });
    await bouton('Appliquer à la sélection (1)').click();
    await voile().waitFor();
    await apresReponse('POST', /\/api\/v1\/bases\/bulk$/, () => voile().getByRole('button', { name: 'Appliquer', exact: true }).click());
    eq((await api('GET', '/api/v1/bases/VGB1')).j.ppp_enabled, true, 'actions groupées : PPP activé, relu par l\'API');
    eq((await api('GET', '/api/v1/bases/VGB2')).j.ppp_enabled, false, 'actions groupées : base non cochée inchangée');

    // Relier une base
    await bouton('Relier une base').click();
    await voile().waitFor();
    await p.fill('#nv-mp', 'mauvais code!');
    await voile().getByRole('button', { name: 'Créer la base' }).click();
    ok(/invalide/i.test(await voile().innerText()), 'relier : code refusé avant envoi');
    await p.fill('#nv-mp', 'VGB3');
    await p.fill('#nv-id', 'Essai Vigie trois');
    await voile().getByRole('button', { name: 'Créer la base' }).click();
    await p.waitForFunction(() => /Identifiants de la source/.test((document.querySelector('[data-lang]:not([hidden]) .voile') || {}).innerText || ''));
    ok(/VGB3/.test(await voile().innerText()), 'relier : identifiants de source montrés une fois');
    const b3 = await api('GET', '/api/v1/bases/VGB3');
    ok(b3.s === 200 && b3.j.identifier === 'Essai Vigie trois', 'relier : base créée, relue par l\'API');
    await voile().getByRole('button', { name: 'Fermer' }).click();

    // ---- Fiche d'une base
    await p.goto(HUB + '/vigie/base.html#VGB1', { waitUntil: 'networkidle' });
    await attendreTexte('Essai Vigie un');
    eq(await main().locator('h1').innerText(), 'Essai Vigie un', 'fiche : nom du lieu en titre');
    ok(/Base VGB1, 1 récepteur, sans propriétaire\./.test(await main().innerText()), 'fiche : phrase de présentation tirée du hub');
    for (const o of ['Qualité', 'Réglages et accès', 'Historique', 'Mises à jour', 'Récepteurs']) ok(await lien(o).count() === 1, `fiche : partie « ${o} »`);
    ok(/Aucun trafic noté|Disponibilité/.test(await main().innerText()), 'fiche : disponibilité (ou état vide)');

    // Situation de l'antenne
    await bouton('Saisir la situation de l’antenne').click();
    await voile().waitFor();
    await p.selectOption('#si-sur', 'roof');
    await p.fill('#si-h', '1,5');
    await voile().getByRole('button', { name: 'Enregistrer' }).click();
    await p.waitForFunction(() => /Situation enregistrée/.test((document.querySelector('[data-lang]:not([hidden]) .voile') || {}).innerText || ''));
    ok(true, 'situation : enregistrée');
    const ex = (await api('GET', '/api/v1/bases-extras')).j.items.find((x) => x.mountpoint === 'VGB1');
    eq(ex.situation, 'roof', 'situation : relue par l\'API (toit)');
    eq((await api('GET', '/api/v1/bases/VGB1')).j.arp_height_m, 1.5, 'situation : hauteur de l\'ARP relue par l\'API');
    await voile().getByRole('button', { name: 'Fermer' }).click();
    await attendreTexte('toit, 1,5 m au-dessus du repère');
    ok(true, 'situation : affichée dans « Position de référence »');

    // Prévenir le propriétaire : réglage coupé, puis base sans propriétaire
    await api('PUT', '/api/v1/bases-settings', { notify_owner: false });
    await bouton('Prévenir le propriétaire').click();
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Prévenir', exact: true }).click();
    await p.waitForFunction(() => /désactivé/.test((document.querySelector('[data-lang]:not([hidden]) .voile') || {}).innerText || ''));
    ok(/Rien n’a été envoyé/.test(await voile().innerText()), 'prévenir : réglage coupé, rien envoyé');
    await voile().getByRole('button', { name: 'Fermer' }).click();
    eq((await api('PUT', '/api/v1/bases-settings', { notify_owner: true })).s, 200, 'prévenir : réglage allumé par l\'API');
    await bouton('Prévenir le propriétaire').click();
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Prévenir', exact: true }).click();
    await p.waitForFunction(() => /Impossible de prévenir/.test((document.querySelector('[data-lang]:not([hidden]) .voile') || {}).innerText || ''));
    ok(true, 'prévenir : base sans propriétaire, refus du hub affiché');
    await voile().getByRole('button', { name: 'Fermer' }).click();

    // Écrire au propriétaire (message à la station)
    await bouton('Écrire au propriétaire').click();
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Envoyer' }).click();
    ok(/1 à 500 caractères/.test(await voile().innerText()), 'écrire : message vide refusé avant envoi');
    await p.fill('#ec-texte', 'Bonjour, essai de la Vigie.');
    await voile().getByRole('button', { name: 'Envoyer' }).click();
    await attendreTexte('Message envoyé à la station.');
    const evs = (await api('GET', '/api/v1/bases/VGB1/events?limit=100')).j.events;
    ok(evs.some((e) => e.message === 'Bonjour, essai de la Vigie.'), 'écrire : message noté par le hub');
    await lien('Historique').click();
    await attendreTexte('Bonjour, essai de la Vigie.');
    ok(true, 'historique : le message relu par la page');

    // Pause et remise en service
    await bouton('Mettre en pause').click();
    await voile().getByRole('button', { name: 'Mettre en pause' }).click();
    await attendreTexte('Remettre en service');
    eq((await api('GET', '/api/v1/bases/VGB1')).j.state, 'quarantine', 'pause : base en quarantaine, relue par l\'API');
    await bouton('Remettre en service').click();
    await voile().getByRole('button', { name: 'Remettre en service' }).click();
    await attendreTexte('Mettre en pause');
    eq((await api('GET', '/api/v1/bases/VGB1')).j.state, 'active', 'reprise : base active, relue par l\'API');

    // Réglages et accès (deuxième partie, comme l'onglet « Réglages » de l'ancien back-office)
    await lien('Réglages et accès').click();
    await p.waitForSelector('#rg-vbs');
    // Chaque carte par un champ qu'elle contient : une carte ajoutée ne décale rien.
    const carte = (champ) => main().locator('section', { has: p.locator(champ) });
    await apresReponse('PATCH', /\/api\/v1\/bases\/VGB1$/, async () => { ok(await p.isChecked('#rg-vbs'), 'réglages : « Utilisée par le VBS » allumé d\'origine'); await p.uncheck('#rg-vbs'); });
    eq((await api('GET', '/api/v1/bases/VGB1')).j.vbs_excluded, true, 'réglages : « Utilisée par le VBS » coupé, exclusion relue par l\'API');
    await p.fill('#rg-nom', 'Essai Vigie renommé');
    await p.fill('#rg-ant', 'TRM59800.00 NONE');
    await apresReponse('PATCH', /\/api\/v1\/bases\/VGB1$/, () => carte('#rg-nom').getByRole('button', { name: 'Enregistrer' }).click());
    let b1 = (await api('GET', '/api/v1/bases/VGB1')).j;
    eq([b1.identifier, b1.antenna_real], ['Essai Vigie renommé', 'TRM59800.00 NONE'], 'réglages : nom et antenne réelle relus par l\'API');
    await bouton('Modifier le nom').click();
    ok(/se connectent toujours avec « VGB1 »/.test(await voile().innerText()), 'nom : le nom de connexion ne change pas, et le dialogue le dit');
    await p.fill('#nm-nom', 'x'.repeat(101));
    await voile().getByRole('button', { name: 'Enregistrer' }).click();
    ok(/100 caractères au plus/.test(await voile().innerText()), 'nom : 101 caractères refusés dans le dialogue');
    await p.fill('#nm-nom', '');
    await apresReponse('PATCH', /\/api\/v1\/bases\/VGB1$/, () => voile().getByRole('button', { name: 'Enregistrer' }).click());
    await p.waitForFunction(() => document.querySelector('.base-entete h1').textContent.trim() === 'VGB1');
    await bouton('Modifier le nom').click();
    await p.fill('#nm-nom', 'Base du <toit>');
    await apresReponse('PATCH', /\/api\/v1\/bases\/VGB1$/, () => voile().getByRole('button', { name: 'Enregistrer' }).click());
    await p.waitForFunction(() => document.querySelector('.base-entete h1').textContent.trim() === 'Base du <toit>');
    b1 = (await api('GET', '/api/v1/bases/VGB1')).j;
    eq([b1.mountpoint, b1.identifier, b1.antenna_real], ['VGB1', 'Base du <toit>', 'TRM59800.00 NONE'], 'nom : titre changé, point de montage et antenne gardés');
    await p.fill('#rg-nom', 'Essai Vigie renommé'); // nom attendu par la suite de l'essai
    await apresReponse('PATCH', /\/api\/v1\/bases\/VGB1$/, () => carte('#rg-nom').getByRole('button', { name: 'Enregistrer' }).click());
    await p.waitForFunction(() => document.querySelector('.base-entete h1').textContent.trim() === 'Essai Vigie renommé');
    await p.fill('#rg-x', '1');
    await p.fill('#rg-y', '2');
    await p.fill('#rg-z', '3');
    await carte('#rg-x').getByRole('button', { name: 'Enregistrer' }).click();
    await attendreTexte('Position ECEF invalide');
    ok((await api('GET', '/api/v1/bases/VGB1')).j.ref_x === null, 'position ECEF fausse : refusée, rien enregistré');
    await p.fill('#rg-x', '4331297.351');
    await p.fill('#rg-y', '-94561.892');
    await p.fill('#rg-z', '4672432.115');
    await apresReponse('PATCH', /\/api\/v1\/bases\/VGB1$/, () => carte('#rg-x').getByRole('button', { name: 'Enregistrer' }).click());
    eq((await api('GET', '/api/v1/bases/VGB1')).j.ref_x, 4331297.351, 'position ECEF : relue par l\'API');
    // Repère, date et vitesse de la position. Nouvelle position en Europe : rien n'est proposé.
    const ecef = () => carte('#rg-x');
    const poserEcef = async (x, y, z) => { await p.fill('#rg-x', x); await p.fill('#rg-y', y); await p.fill('#rg-z', z); };
    const garderEcef = () => apresReponse('PATCH', /\/api\/v1\/bases\/VGB1$/, () => ecef().getByRole('button', { name: 'Enregistrer' }).click());
    const datee = async () => { const b = (await api('GET', '/api/v1/bases/VGB1')).j; return [b.ref_frame, b.ref_epoch, b.ref_vx, b.ref_vy, b.ref_vz]; };
    ok(!(await p.isVisible('#rg-hors')), 'repère : rien de proposé pour une base en Europe');
    ok(/Repère : ETRF2000/.test(await ecef().innerText()), 'repère : celui de la position est affiché');
    await p.fill('#rg-ep', '2019,5');
    await p.fill('#rg-vit', '−0,012 0,017');
    await ecef().getByRole('button', { name: 'Enregistrer' }).click();
    await attendreTexte('trois nombres en mètres par an');
    eq((await datee())[1], null, 'vitesse incomplète : refusée, rien enregistré');
    await p.fill('#rg-vit', '−0,012 0,017 0,011');
    await garderEcef();
    eq(await datee(), ['ETRF2000', 2019.5, -0.012, 0.017, 0.011], 'date et vitesse : relues par l\'API');
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) #rg-ep').defaultValue === '2019.5');
    ok(/Changer la position ou le repère efface la date et la vitesse/.test(await ecef().innerText()), 'date : la page dit ce qui l\'efface');
    ok(/Changer le repère efface la date/.test(await carte('#rg-nom').innerText()), 'date : dit aussi à côté du repère');
    // Position hors d'Europe : proposée, jamais changée d'office ; l'ancienne date quitte les champs.
    await poserEcef('-4646000', '2553000', '-3534000');
    ok(await p.isVisible('#rg-hors') && !(await p.isChecked('#rg-itrf')), 'hors d\'Europe : ITRF2020 proposé, non coché');
    eq([await p.inputValue('#rg-ep'), await p.inputValue('#rg-vit')], ['', ''], 'position changée : ancienne date et ancienne vitesse retirées des champs');
    await garderEcef();
    eq(await datee(), ['ETRF2000', null, null, null, null], 'hors d\'Europe, sans cocher : repère inchangé, date effacée');
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) #rg-x').defaultValue === '-4646000');
    ok(await p.isVisible('#rg-hors'), 'hors d\'Europe : toujours proposé à la réouverture');
    await p.check('#rg-itrf');
    await p.fill('#rg-ep', '2020');
    await garderEcef();
    eq(await datee(), ['ITRF2020', 2020, null, null, null], 'hors d\'Europe, coché : ITRF2020 et date enregistrés ensemble');
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) #rg-hors').hidden);
    ok(!(await p.isVisible('#rg-hors')), 'déjà en ITRF2020 : plus rien de proposé');
    await p.selectOption('#rg-proprio', { label: 'admin' });
    await apresReponse('PATCH', /\/api\/v1\/bases\/VGB1$/, () => carte('#rg-proprio').getByRole('button', { name: 'Enregistrer' }).click());
    b1 = (await api('GET', '/api/v1/bases/VGB1')).j;
    ok(typeof b1.owner_id === 'number' && b1.owner_id > 0, 'propriétaire : choisi dans la page, relu par l\'API');
    await bouton('Régénérer les identifiants').click();
    await voile().getByRole('button', { name: 'Régénérer' }).click();
    await p.waitForFunction(() => /Nouveaux identifiants|refusé/.test((document.querySelector('[data-lang]:not([hidden]) .app') || {}).innerText || ''));
    const cred = await vis().locator('.app').innerText();
    // Sans caster dans cet essai : identifiants montrés quand même, avec l'avertissement du hub.
    ok(/Nouveaux identifiants de source[\s\S]*caster n’est pas encore à jour[\s\S]*Mot de passe/.test(cred),
      'identifiants : nouveau mot de passe montré une fois, caster pas encore à jour signalé');
    if (await voile().count()) await voile().getByRole('button', { name: 'Fermer' }).click();

    // Archivage d'une autre base depuis sa fiche
    await p.goto(HUB + '/vigie/base.html#VGB2/acces', { waitUntil: 'networkidle' });
    await attendreTexte('Essai Vigie deux');
    ok(!(await main().innerText()).includes('Essai Vigie renommé'), 'autre base : rien de la base précédente affiché');
    await bouton('Archiver').click();
    await voile().getByRole('button', { name: 'Archiver' }).click();
    await p.waitForSelector('#vb-annonce');
    const an = await p.locator('#vb-annonce').innerText();
    const etat2 = (await api('GET', '/api/v1/bases/VGB2')).j.state;
    // Sans caster dans cet essai, le hub peut répondre 502 après avoir écrit : la page le dit en clair.
    ok((/VGB2 archivée\./.test(an) && etat2 === 'archived') || /n’a pas répondu \(HTTP 502\)/.test(an),
      `archiver : annonce « ${an.trim()} », état relu par l'API : ${etat2}`);

    // ---- « Proposer au propriétaire » une mise à jour de la Station (base OFFR créée par l'API du hub
    // dans tools/essai_vigie_ui.py, version de sa Station 2.8.3). Version publiée par l'API.
    const up = await p.evaluate(async (preuve) => {
      const r = await fetch('/api/v1/updates/releases/upload', { method: 'POST', credentials: 'same-origin',
        headers: { 'content-type': 'application/octet-stream', 'x-version': '2.9.0', 'x-project-manifest': preuve, 'x-edition': 'station', 'x-arch': 'aarch64-musl',
          'x-notes': 'Reprise plus rapide apres une coupure Internet.' }, body: new Uint8Array([0x7f, 0x45, 0x4c, 0x46, 2, 1, 1, 0]) });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, a.preuve);
    ok(up.s === 200 && up.j && typeof up.j.id === 'number', `proposer : version 2.9.0 publiée par l'API (${up.s})`);
    const cpt = await api('POST', '/api/v1/users', { username: 'proprio-offre', password: 'MotDePasseFactice-0007', role: 'owner' });
    ok(cpt.s === 200, `proposer : compte propriétaire créé par l'API (${cpt.s})`);
    const idProprio = (await api('GET', '/api/v1/users')).j.find((u) => u.username === 'proprio-offre').id;
    eq((await api('PATCH', '/api/v1/bases/OFFR', { owner_id: idProprio })).s, 200, 'proposer : propriétaire de OFFR posé par l\'API');
    await p.goto(HUB + '/vigie/base.html#OFFR/maj', { waitUntil: 'networkidle' });
    await attendreTexte('RTKC Station 2.9.0');
    ok(/Installée : 2\.8\.3\. Reprise plus rapide/.test(await main().innerText()), 'proposer : version installée et version publiée lues du hub');
    await bouton('Proposer au propriétaire').click();
    await voile().waitFor();
    ok(/Rien n’est envoyé à la Station avant son accord/.test(await voile().innerText()), 'proposer : fenêtre de confirmation');
    await p.fill('#of-note', 'Correctif de sécurité.');
    await voile().getByRole('button', { name: 'Proposer au propriétaire', exact: true }).click();
    await attendreTexte('Proposée au propriétaire');
    let of = (await api('GET', '/api/v1/bases/OFFR/update-offers')).j.offers;
    ok(of.length === 1 && of[0].state === 'pending' && of[0].note === 'Correctif de sécurité.' && of[0].release.id === up.j.id && of[0].proposed_by === 'admin',
      'proposer : proposition en attente, relue par l\'API (version, mot, auteur)');
    ok(await bouton('Retirer la proposition').count() === 1 && await bouton('Proposer au propriétaire').count() === 0, 'proposer : « Retirer la proposition » à la place');
    eq((await api('GET', '/api/v1/updates/rollouts')).j.length, 0, 'proposer : aucun plan de mise à jour avant l\'accord');

    // Le propriétaire, dans sa propre session : accepter.
    const ctx2 = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
    await ctx2.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    const p2 = await ctx2.newPage();
    p2.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p2.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    await p2.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const api2 = (methode, chemin, corps) => p2.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json', accept: 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
    eq((await api2('POST', '/api/v1/auth/login', { username: 'proprio-offre', password: 'MotDePasseFactice-0007' })).s, 200, 'propriétaire : connexion');
    eq((await api2('GET', '/api/v1/update-offers')).j.offers.map((x) => x.mountpoint), ['OFFR'], 'propriétaire : la proposition en attente pour son accueil (API)');
    const vis2 = () => p2.locator('[data-lang]:not([hidden])');
    const attendre2 = (t) => p2.waitForFunction((x) => { const m = document.querySelector('[data-lang]:not([hidden]) .app'); return m && m.innerText.includes(x); }, t, { timeout: 10000 });
    // Accueil du propriétaire : la proposition en attente, lien vers la fiche de la base où il répond.
    await p2.goto(HUB + '/vigie/accueil.html', { waitUntil: 'networkidle' });
    await attendre2('Mises à jour proposées');
    const pOffres = vis2().locator('main section').filter({ has: p2.locator('h2', { hasText: 'Mises à jour proposées' }) });
    const tOffres = await pOffres.innerText();
    ok(tOffres.includes('1 en attente') && tOffres.includes('OFFR : version 2.9.0 de la Station') && tOffres.includes('proposée par admin') && tOffres.includes('Correctif de sécurité.'),
      'propriétaire : accueil, proposition en attente lue au hub');
    eq(await pOffres.locator('a.va').getAttribute('href'), 'base.html#OFFR/maj', 'propriétaire : accueil, lien vers la fiche de la base');
    await pOffres.locator('a.va').click();
    await attendre2('Accepter la mise à jour');
    ok(p2.url().endsWith('/vigie/base.html#OFFR/maj'), 'propriétaire : accueil, le lien ouvre la fiche (Mises à jour)');
    await p2.goto(HUB + '/vigie/base.html#OFFR/maj', { waitUntil: 'networkidle' });
    await attendre2('Accepter la mise à jour');
    const t2 = await vis2().locator('main').innerText();
    ok(/RTKC Station 2\.9\.0/.test(t2) && /Proposée par admin/.test(t2) && /Mot de l’équipe : Correctif de sécurité\./.test(t2),
      'propriétaire : version proposée, auteur et mot de l\'équipe sur la fiche');
    ok(await vis2().getByRole('button', { name: 'Proposer au propriétaire', exact: true }).count() === 0, 'propriétaire : ne peut pas proposer');
    await vis2().getByRole('button', { name: 'Accepter la mise à jour', exact: true }).click();
    await vis2().locator('.voile').waitFor();
    ok(/s’installe dans les deux heures/.test(await vis2().locator('.voile').innerText()), 'propriétaire : fenêtre de confirmation de l\'acceptation');
    await vis2().locator('.voile').getByRole('button', { name: 'Accepter la mise à jour', exact: true }).click();
    await attendre2('Mise à jour acceptée');
    await attendre2('Dernière proposition');
    of = (await api('GET', '/api/v1/bases/OFFR/update-offers')).j.offers;
    ok(of[0].state === 'accepted' && of[0].decided_by === 'proprio-offre' && typeof of[0].rollout_id === 'number', 'accepter : proposition acceptée, relue par l\'API');
    const plan = (await api('GET', '/api/v1/updates/rollouts/' + of[0].rollout_id)).j;
    ok(plan.state === 'planned' && plan.release.version === '2.9.0' && plan.stations.length === 1 && plan.stations[0].mountpoint === 'OFFR' && plan.stations[0].state === 'planned',
      'accepter : plan de mise à jour créé pour OFFR seule, relu par l\'API');
    const evo = (await api('GET', '/api/v1/bases/OFFR/events?limit=100')).j.events.map((e) => e.type);
    ok(evo.includes('update_offer_created') && evo.includes('update_offer_accepted') && evo.includes('update_planned'), 'accepter : proposition, acceptation et plan dans l\'historique de la base');

    // Équipe : la version acceptée n'est plus à proposer ; « Planifier une mise à jour » renvoie à
    // Système › Mises à jour.
    await p.reload({ waitUntil: 'networkidle' });
    await attendreTexte('Dernière proposition');
    ok(/2\.9\.0 acceptée le/.test(await main().innerText()) && await bouton('Proposer au propriétaire').count() === 0, 'équipe : proposition acceptée affichée, rien à reproposer');
    await bouton('Planifier une mise à jour').click();
    await p.waitForURL(/\/vigie\/mises-a-jour\.html$/);
    ok(true, 'planifier : ouvre Système › Mises à jour');

    // Refus par le propriétaire, puis retrait par l'équipe.
    eq((await api('POST', '/api/v1/bases/OFFR/update-offers', { release_id: up.j.id })).s, 200, 'refuser : nouvelle proposition par l\'API');
    await p2.reload({ waitUntil: 'networkidle' });
    await attendre2('Accepter la mise à jour');
    await vis2().getByRole('button', { name: 'Refuser', exact: true }).click();
    await vis2().locator('.voile').waitFor();
    await p2.fill('#of-note', 'Pas avant la fin du chantier.');
    await vis2().locator('.voile').getByRole('button', { name: 'Refuser', exact: true }).click();
    await attendre2('Mise à jour refusée');
    of = (await api('GET', '/api/v1/bases/OFFR/update-offers')).j.offers;
    ok(of[0].state === 'refused' && of[0].decision_note === 'Pas avant la fin du chantier.' && of[0].rollout_id === null, 'refuser : refus et mot relus par l\'API, aucun plan');
    eq((await api('GET', '/api/v1/updates/rollouts')).j.length, 1, 'refuser : toujours un seul plan');
    // Système › Mises à jour : barre « Refusée par le propriétaire » lue au hub (update-offers/summary).
    const bilan = (await api('GET', '/api/v1/update-offers/summary')).j.versions.find((v) => v.release_id === up.j.id);
    eq(bilan && bilan.refused, 1, 'refuser : décompte des refus par version (API)');
    await p.goto(HUB + '/vigie/mises-a-jour.html', { waitUntil: 'networkidle' });
    await attendreTexte('Refusée par le propriétaire (2.9.0)');
    const barreRefus = main().locator('section.p.c7 > div').filter({ hasText: 'Refusée par le propriétaire (2.9.0)' });
    eq((await barreRefus.locator('span').last().textContent()).trim(), '1', 'mises à jour : barre « Refusée par le propriétaire » = 1 Station, comme le hub');
    eq(await barreRefus.locator('.grow').evaluate((e) => e.style.background), 'var(--mut)', 'mises à jour : barre des refus en couleur de la maquette');
    await ctx2.close();
    eq((await api('POST', '/api/v1/bases/OFFR/update-offers', { release_id: up.j.id })).s, 200, 'retirer : nouvelle proposition par l\'API');
    await p.goto(HUB + '/vigie/base.html#OFFR/maj', { waitUntil: 'networkidle' });
    await attendreTexte('Retirer la proposition');
    await bouton('Retirer la proposition').click();
    await voile().waitFor();
    await voile().getByRole('button', { name: 'Retirer la proposition', exact: true }).click();
    await attendreTexte('Proposition retirée.');
    eq((await api('GET', '/api/v1/bases/OFFR/update-offers')).j.offers[0].state, 'cancelled', 'retirer : proposition retirée, relue par l\'API');

    // Base inconnue
    await p.goto(HUB + '/vigie/base.html#NOPE', { waitUntil: 'networkidle' });
    await attendreTexte('Base inconnue');
    ok(true, 'base inconnue : état vide de la maquette');

    // Téléphone et anglais
    await p.setViewportSize({ width: 390, height: 844 });
    await p.goto(HUB + '/vigie/base.html#VGB1/recepteurs', { waitUntil: 'networkidle' });
    await attendreTexte('Essai Vigie renommé');
    ok(await main().locator('table').count() === 0, 'téléphone : récepteurs en liste, sans tableau');
    await p.goto(HUB + '/vigie/bases.html', { waitUntil: 'networkidle' });
    await attendreTexte('VGB1');
    ok(await main().locator('svg [tabindex]').count() >= 1, 'téléphone : carte des bases');
    await p.setViewportSize({ width: 1440, height: 900 });
    await p.goto(HUB + '/vigie/base.html#VGB1', { waitUntil: 'networkidle' });
    await attendreTexte('Essai Vigie renommé');
    await vis().locator('button.dispb').click();
    await vis().locator('[data-act="en"]').click();
    await attendreTexte('Settings and access');
    ok(/Quality/.test(await main().innerText()), 'anglais : fiche traduite');
    await ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-bases : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
