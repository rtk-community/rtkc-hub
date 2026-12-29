// SPDX-License-Identifier: AGPL-3.0-or-later
// Enregistrement des mesures des bases, dans Chromium : « Système › Données » (réglage, place prise,
// effacement), la fiche d'une base (interrupteur, carte « Données RINEX ») et l'Index (« rinex »).
// Aucune adresse hors de 127.0.0.1 ; aucune violation de la politique de sécurité ni erreur de script.
//   node scripts/test-hub-vigie-enregistrement.cjs --hub URL --mdp MDP --base CODE --equipe NOM --mdpequipe MDP
//     contre le vrai hub C, enregistrement allumé à 2 jours, mesures gardées pour CODE
//     (lancé par c/rtkc-hub/tools/essai_enregistrement_bases.py) ;
//   node scripts/test-hub-vigie-enregistrement.cjs --faux DOSSIER_VIGIE DOSSIER_PAGES_JS
//     sans hub : vrais fichiers de Vigie, réponses fabriquées (rôles, hub sans ces routes).
// CAPTURE=DOSSIER : garde des images des deux pages, à l'ordinateur et au téléphone.
'use strict';
const assert = require('node:assert/strict');
const path = require('node:path');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const R = '/api/v1/bases-recording';
let n = 0;
function ok(cond, quoi) { n++; assert(cond, quoi); console.log('ok    ' + quoi); }

function args() {
  const v = process.argv.slice(2), a = {};
  if (v[0] === '--faux' && v.length === 3) return { faux: v.slice(1).map((d) => path.resolve(d)), base: 'TEST' };
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.base || !a.equipe || new URL(a.hub).hostname !== '127.0.0.1') { console.error('usage : voir l\'en-tête'); process.exit(2); }
  return a;
}

// ---- sans hub : réponses fabriquées
const JOURS = [['2026-12-26', 70e6], ['2026-12-27', 71e6], ['2026-12-28', 40e6]];
const REFUS_MFA = { statut: 403, json: { error: 'action sensible : activer d\'abord la double authentification (Compte)', code: 'mfa_enrolment_required' } };
function fausses(e) {
  const B = '/api/v1/bases/TEST', usage = (mp) => ({ mountpoint: mp, bytes: 181e6 + (e.leves || 0), survey_bytes: e.leves || 0, bytes_per_day: 70.5e6, days: 3, first_day: '2026-12-26', last_day: '2026-12-28' });
  const base = () => (e.absent ? undefined : { mountpoint: 'TEST', enabled: e.base, hub_enabled: e.hub, kept_days: e.garde, surveys_running: e.cours ? [{ id: 1, mountpoint: 'TEST' }] : [], usage: e.fichiers ? usage('TEST') : { bytes: e.leves || 0, survey_bytes: e.leves || 0 }, suspended: e.suspendu || null,
    days: e.fichiers ? JOURS.map(([day, bytes]) => ({ day, bytes })) : [] });
  const reglage = () => (e.absent ? undefined : { enabled: e.hub, days: e.hub ? e.garde : 0, kept_days: e.garde, origin: e.origine, setting_unreadable: false, environment_days: 0, proposed_days: 7, max_days: 3650,
    suspended: e.suspendu ? [{ reason: e.suspendu, bases: e.suspendu === 'write_error' ? ['TEST'] : null }] : [], disk: { free_bytes: e.libre || 32e8, total_bytes: 250e9, reserve_bytes: 5e9, per_day_bytes: 71e6, per_day_estimated: !e.fichiers, days_left: e.reste === undefined ? null : e.reste },
    stopped_bases: e.base ? [] : ['TEST'], surveys_running: e.cours ? [{ id: 1, mountpoint: 'TEST' }] : [], usage: { bytes: (e.fichiers ? 181e6 : 0) + (e.leves || 0), survey_bytes: e.leves || 0, first_day: e.fichiers ? '2026-12-26' : null, bases: e.fichiers ? [usage('TEST')] : e.leves ? [{ mountpoint: 'TEST', bytes: e.leves, survey_bytes: e.leves, bytes_per_day: null, days: 0, first_day: null, last_day: null }] : [] } });
  return {
    '/api/v1/me': () => ({ id: e.role === 'owner' ? 2 : 1, username: 'essai', role: e.role, auth: 'session' }),
    '/api/v1/branding/name': { name: 'Essai' }, '/api/v1/branding': { tagline: '' }, '/api/v1/demo/settings': { enabled: false },
    '/api/v1/overview': { bases: {}, alerts_open: {}, alerts_unacked: {} }, '/api/v1/bases': { items: [{ mountpoint: 'TEST', state: 'active' }] },
    [B]: { mountpoint: 'TEST', identifier: 'Essai Nantes', state: 'active', origin: 'local', owner_id: 2, created_at: '2025-03-01T10:00:00Z', clients_now: 0, qc_enabled: true, lat: 47.2, lon: -1.55 },
    [B + '/receivers']: { receivers: [] }, [B + '/events']: { events: [], journal_enabled: true }, [B + '/receiver']: { orders: [] }, [B + '/update-offers']: { offers: [] },
    '/api/v1/bases-live': { caster_up: true, items: [] }, '/api/v1/bases-extras': { geoid_enabled: false, items: [] }, '/api/v1/users': [], '/api/v1/sessions': [], '/api/v1/updates/releases': { releases: [] },
    [B + '/surveys']: () => ({ surveys: e.cours ? [{ id: 1, status: 'recording', detail: e.suspendu ? 'enregistrement suspendu, disque presque plein : les mesures déjà prises sont gardées' : null }] : [] }), [B + '/tropo']: { enabled: false }, '/api/v1/ppp/bases/TEST/adoption': { adoptions: [], generation: 1, min_n_serveur: 3 },
    [B + '/recording']: base, [R]: (u, methode) => (methode === 'PUT' ? { statut: 409, json: { error: 'confirmer avec erase_older', code: 'confirmation_required' } } : reglage()),
    [R + '/erase']: REFUS_MFA, '/api/v1/conservation': (u) => ({ days: 182, max_days: 182, ...(u.searchParams.get('recording') === 'true' ? { bases_recording: reglage() } : {}) }),
  };
}

(async () => {
  const a = args(), erreurs = [];
  const e = { role: 'admin', hub: false, base: true, garde: 0, fichiers: false, origine: 'environnement', absent: false };
  let srv = null;
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  try {
    if (a.faux) srv = await require('./vigie-bases-faux-hub.cjs').demarrer(a.faux[0], a.faux[1]);
    const HUB = a.faux ? srv.url : a.hub.replace(/\/$/, ''), rep = a.faux ? fausses(e) : null;
    const ouvrirSession = async (nom, mdp) => {
      const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 2, locale: 'fr-FR', serviceWorkers: 'block' });
      await ctx.route('**/*', (r) => {
        const u = new URL(r.request().url());
        if (u.hostname !== '127.0.0.1') return r.abort();
        if (!a.faux || u.pathname.startsWith('/vigie/') || u.pathname === '/geo/monde.json') return r.continue();
        const f = rep[u.pathname], v = typeof f === 'function' ? f(u, r.request().method()) : f;
        return r.fulfill(v === undefined ? { status: 404, json: {} } : v.statut ? { status: v.statut, json: v.json } : { json: v });
      });
      const p = await ctx.newPage();
      p.setDefaultTimeout(20000);
      p.on('console', (m) => { if (/Content Security Policy|Refused to|Vigie :/.test(m.text())) erreurs.push(m.text()); });
      p.on('pageerror', (x) => erreurs.push('erreur de script : ' + x.message));
      if (!a.faux) {
        await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
        const s = await p.evaluate(async ([username, password]) => (await fetch('/api/v1/auth/login', { method: 'POST', credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: JSON.stringify({ username, password }) })).status, [nom, mdp]);
        ok(s === 200, 'connexion de ' + nom);
      }
      return p;
    };
    let p = await ouvrirSession('admin', a.mdp);
    const V = () => p.locator('[data-lang]:not([hidden])');
    const donnees = () => V().locator('#enregistrement'), bloc = () => V().locator('main [data-rnx-bloc]');
    const texte = async (l) => (await l.innerText()).replace(/\s+/g, ' ');
    const attendre = async (loc, t) => { await loc.filter({ hasText: t }).first().waitFor(); };
    const aller = async (page, loc) => { await p.goto('about:blank'); await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' }); await loc().waitFor({ state: 'attached' }); };
    const pageDonnees = () => aller('systeme-donnees.html', donnees);
    const fiche = async () => { await aller('base.html#' + a.base + '/rinex', bloc); await p.waitForFunction(() => !!document.querySelector('[data-lang]:not([hidden]) [data-rnx-bloc] .nr-rg, [data-lang]:not([hidden]) [data-rnx-bloc] .msg')); };
    const formulaire = () => V().locator('[data-rnx]').count();
    const bouton = (l, nom) => l.getByRole('button', { name: nom, exact: true });
    const image = async (nom, loc) => {
      if (!process.env.CAPTURE) return;
      await loc().scrollIntoViewIfNeeded();
      await p.screenshot({ path: path.join(process.env.CAPTURE, nom + '-ordinateur.png') });
      await p.setViewportSize({ width: 390, height: 844 });
      await p.waitForTimeout(500);
      await loc().evaluate((x) => x.scrollIntoView({ block: 'start' }));
      await p.screenshot({ path: path.join(process.env.CAPTURE, nom + '-telephone.png') });
      await p.setViewportSize({ width: 1440, height: 900 });
      await p.waitForTimeout(500);
    };
    const telephone = async (quoi) => {
      await p.setViewportSize({ width: 390, height: 844 });
      await p.waitForTimeout(500);
      const l = await p.evaluate(() => [document.documentElement.scrollWidth, window.innerWidth]);
      ok(l[0] <= l[1], `${quoi} au téléphone : rien ne déborde (${l[0]} sur ${l[1]})`);
      await p.setViewportSize({ width: 1440, height: 900 });
    };
    const index = async (terme) => {
      await V().getByRole('button', { name: 'Index', exact: true }).click();
      const d = p.locator('dialog.index-fonctions');
      await d.locator('input').fill(terme);
      const l = await d.locator('a:visible').evaluateAll((x) => x.map((y) => [y.getAttribute('href'), y.textContent]));
      return { d, l };
    };
    const SERT = 'Sert au calcul après coup des rovers (levé, vol de drone), à calculer la position des bases sans RTKC Station (une Station calcule la sienne elle-même), et à vérifier une base après un incident.';

    if (a.faux) {
      // ---- état d'origine : arrêté, rien de gardé
      await pageDonnees();
      let t = await texte(donnees());
      ok(t.includes('Enregistrement des mesures des bases') && t.includes(SERT) && t.includes('environ 145 Mo par base et par jour') && !t.includes('Place par base'), 'réglage arrêté : à quoi il sert, place à prévoir');
      ok(await donnees().getByRole('switch').getAttribute('aria-checked') === 'false', 'interrupteur arrêté par défaut');
      await image('apres-donnees-arrete', donnees);
      await fiche();
      t = await texte(bloc());
      ok(t.includes('L’enregistrement des mesures est arrêté sur ce hub.') && await formulaire() === 0, 'fiche : « arrêté sur ce hub », pas de formulaire');
      ok(await bloc().getByRole('link', { name: 'Ouvrir le réglage' }).getAttribute('href') === 'systeme-donnees.html#enregistrement', 'fiche : lien vers le réglage pour l’administrateur');
      await image('apres-fiche-hub-arrete', bloc);
      // ---- autres rôles
      for (const role of ['operator', 'owner']) {
        e.role = role;
        await fiche();
        t = await texte(bloc());
        ok(t.includes('Demandez à l’administrateur du hub de l’allumer.') && await bloc().getByRole('link').count() === 0 && await bloc().getByRole('switch').isDisabled(), role + ' : demander à l’administrateur, interrupteur figé');
      }
      const io = await index('rinex');
      ok(io.l.some((x) => x[0] === 'base.html#TEST/rinex') && !io.l.some((x) => x[0].startsWith('systeme-donnees')), 'Index du propriétaire : la fiche, pas le réglage');
      // ---- hub arrêté, fichiers gardés ; puis base arrêtée
      Object.assign(e, { role: 'admin', fichiers: true, garde: 5 });
      await fiche();
      t = await texte(bloc());
      ok(t.includes('du 26 décembre 2026 au 28 décembre 2026, 181 Mo') && t.includes('restent téléchargeables') && t.includes('au bout de 5 jours') && await formulaire() === 1, 'hub arrêté, mesures gardées : téléchargeables jusqu’à leur date');
      Object.assign(e, { hub: true, base: false });
      await fiche();
      t = await texte(bloc());
      ok(t.includes('arrêté pour cette base : rien n’est remis') && !t.includes('arrêté sur ce hub') && await formulaire() === 0 && await bloc().getByRole('switch').isChecked() === false, 'base arrêtée seule : dit, sans formulaire, avec son interrupteur');
      await image('apres-fiche-base-arretee', bloc);
      e.base = true;
      await pageDonnees();
      ok((await texte(donnees())).includes('Place prise : 181 Mo pour 1 base, environ 71 Mo par base et par jour.') && !(await texte(donnees())).includes('145 Mo'), 'place mesurée affichée à la place de l’estimation');
      await image('apres-donnees-allume', donnees);
      await fiche();
      await image('apres-fiche-allume', bloc);
      // ---- levé absolu : dit avant de lancer, puis en cours
      const lev = () => V().locator('main [data-lev-mesures]');
      ok(/environ 150 Mo pour 24 h\.$/.test(await texte(lev())), 'avant un levé : il garde ses propres mesures');
      Object.assign(e, { base: false, leves: 12e6 });
      await fiche();
      ok((await texte(lev())).endsWith('environ 150 Mo pour 24 h, même si l’enregistrement est arrêté.'), 'avant un levé, base arrêtée : dit qu’il enregistre quand même');
      t = await texte(bloc());
      ok(t.includes('Plus rien n’est enregistré.') && t.includes('Fichiers de levés absolus : 12 Mo'), 'base arrêtée sans levé en cours : plus rien n’est enregistré, fichiers des levés comptés');
      e.cours = true;
      await fiche();
      t = await texte(bloc());
      ok(!t.includes('lus rien n’est enregistré') && t.includes('Seul le levé absolu en cours garde ses propres mesures.'), 'levé en cours : l’encadré ne dit plus « plus rien n’est enregistré »');
      const marge = await bloc().locator('.msg').first().evaluate((x) => { const s = getComputedStyle(x); return [parseFloat(s.paddingLeft), parseFloat(s.paddingTop), parseFloat(s.borderRadius)]; });
      ok(marge.every((m) => m >= 10), 'encadré : marges et coins arrondis (' + marge.join(', ') + ')');
      await bouton(bloc(), 'Effacer les mesures gardées').click();
      t = await texte(V().locator('.dlg'));
      ok(t.includes('levés absolus finis') && t.includes('déjà préparés pour les rovers') && t.includes('Le levé en cours est gardé.'), 'fiche, effacer : levés et fichiers des rovers annoncés');
      await image('apres-fiche-leve-en-cours', bloc);
      Object.assign(e, { fichiers: false, hub: false, base: true });
      await pageDonnees();
      t = await texte(donnees());
      ok(t.includes('Dont 12 Mo de levés absolus') && t.includes('Levé absolu en cours : TEST.') && !t.includes('les jours gardés s’effacent'), 'réglage : place des levés, levé en cours nommé');
      await bouton(donnees(), 'Tout effacer').click();
      t = await texte(V().locator('.dlg'));
      ok(t.includes('déjà préparés pour les rovers') && t.includes('Levé en cours, gardé : TEST.'), 'réglage, effacer : annonce complète');
      // ---- hub qui exige la double authentification, compte qui ne l'a pas
      const refuse = async (page, zone, nom, attendu, quoi) => {
        await page();
        await bouton(zone(), nom).click();
        await bouton(V().locator('.dlg'), nom).click();
        await V().getByText(attendu).first().waitFor();
        ok(await V().locator('.dlg').count() === 0, quoi);
      };
      Object.assign(e, { fichiers: true, hub: true, cours: false });
      await refuse(pageDonnees, donnees, 'Tout effacer', 'Activez la double authentification dans Compte avant d’effacer des mesures.', 'réglage : la double authentification est demandée avant d’effacer');
      await refuse(fiche, bloc, 'Effacer les mesures gardées', 'Activez la double authentification dans Compte avant d’effacer des mesures.', 'fiche : la double authentification est demandée avant d’effacer');
      // ---- durée raccourcie : la page dit les jours effacés et envoie la confirmation ; un refus du hub est expliqué
      const raccourcir = async (enregistrer, reduire, dit, attendu, quoi) => {
        await pageDonnees();
        await p.fill('#sd-rec', '1');
        await bouton(V().locator('.save'), enregistrer).click();
        const vu = await texte(V().locator('.dlg'));
        ok(dit.test(vu), quoi + ' : les jours effacés sont dits (' + vu.slice(0, 260) + ')');
        const envoi = p.waitForRequest((r) => r.method() === 'PUT' && new URL(r.url()).pathname === R);
        await bouton(V().locator('.dlg'), reduire).click();
        const corps = (await envoi).postDataJSON();
        ok(corps.enabled === true && corps.days === 1 && corps.erase_older === true, quoi + ' : confirmation envoyée');
        await V().getByText(attendu).first().waitFor();
        ok(await V().locator('.dlg').count() === 0, quoi + ' : refus du hub expliqué');
      };
      await raccourcir('Enregistrer', 'Raccourcir et enregistrer', /du 26 déc\S* 2026 au .+ sont effacées/, 'Cette durée efface des mesures déjà gardées : rien n’a été changé.', 'durée raccourcie');
      await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
      await raccourcir('Save', 'Shorten and save', /from .*Dec.* 2026 to .+ are erased/, 'This period erases measurements already kept: nothing was changed.', 'anglais, durée raccourcie');
      await refuse(pageDonnees, donnees, 'Erase all', 'Enable two-factor authentication in Account before erasing measurements.', 'anglais, réglage : double authentification demandée');
      await refuse(fiche, bloc, 'Erase the kept measurements', 'Enable two-factor authentication in Account before erasing measurements.', 'anglais, fiche : double authentification demandée');
      await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
      Object.assign(e, { fichiers: true, hub: true, cours: false, leves: 0 });
      // ---- réserve du disque et écriture refusée, français puis anglais
      const francais = await p.evaluate(() => localStorage.getItem('rtkc.lang'));
      for (const [lg, plein, reste, refus, leve] of [['fr', 'Enregistrement suspendu, disque presque plein', ['3,2 Go libres', '5 Go de réserve', 'Rien n’est effacé'], 'Mesures non écrites, le disque refuse l’écriture : TEST.', 'Levé suspendu, disque presque plein'],
        ['en', 'Recording suspended, disk almost full', ['3.2 GB free', '5 GB in reserve', 'Nothing is erased'], 'Measurements not written, the disk refuses writes: TEST.', 'Survey suspended, disk almost full']]) {
        await p.evaluate((l) => localStorage.setItem('rtkc.lang', l), lg);
        Object.assign(e, { suspendu: 'disk_reserve', cours: true });
        await pageDonnees();
        t = await texte(donnees());
        ok(t.includes(plein) && reste.every((x) => t.includes(x)), lg + ', réglage : ' + plein);
        await image('disque-reglage-' + lg, donnees);
        await fiche();
        ok((await texte(bloc())).includes(plein) && await formulaire() === 1, lg + ', fiche : suspendu, mesures gardées encore téléchargeables');
        ok((await texte(V().locator('main'))).includes(leve), lg + ', fiche : ' + leve);
        await image('disque-fiche-' + lg, bloc);
        Object.assign(e, { suspendu: 'write_error', cours: false });
        await pageDonnees();
        ok((await texte(donnees())).includes(refus), lg + ', réglage : ' + refus);
        await fiche();
        ok((await texte(bloc())).includes(lg === 'fr' ? 'Mesures non écrites' : 'Measurements not written'), lg + ', fiche : écriture refusée');
      }
      e.suspendu = 'disk_missing';
      await pageDonnees();
      t = await texte(donnees());
      ok(t.includes('Recording stopped, the recordings disk is missing. Nothing is written on the system disk.'), 'en, réglage : disque des enregistrements absent');
      await fiche();
      ok((await texte(bloc())).includes('Recording stopped: the hub’s recordings disk is missing.'), 'en, fiche : disque des enregistrements absent');
      e.suspendu = null;
      await p.evaluate((l) => (l ? localStorage.setItem('rtkc.lang', l) : localStorage.removeItem('rtkc.lang')), francais);
      await pageDonnees();
      ok(!(await texte(donnees())).includes('disque presque plein'), 'la place revenue : plus rien');
      // ---- place, jours restants, place nécessaire
      Object.assign(e, { libre: 6e9, reste: 14 });
      await pageDonnees();
      t = await texte(donnees());
      ok(t.includes('Disque : 6 Go libres, dont 5 Go gardés pour le système ; environ 71 Mo par jour pour toutes les bases.') && t.includes('l’enregistrement s’arrêtera dans 14 jours.'), 'réglage : place libre, réserve, poids par jour, jours restants');
      ok(/Place nécessaire : 355 Mo, disponible : 1,2 Go\./.test(t), 'réglage : place nécessaire pour les jours choisis');
      e.reste = undefined;
      await pageDonnees();
      ok((await texte(donnees())).includes('La durée réglée tient sur ce disque.'), 'réglage : la durée tient');
      Object.assign(e, { hub: false, garde: 30 });
      await pageDonnees();
      await donnees().getByRole('switch').click();
      t = await texte(V().locator('.dlg'));
      ok(t.includes('La place ne suffira pas') && t.includes('Cette durée demande environ 2,1 Go, le disque en a 1,2 Go de disponible'), 'allumer sans la place : averti avant');
      Object.assign(e, { hub: true, garde: 5, libre: undefined });
      // ---- hub plus ancien, sans ces routes
      e.absent = true;
      await p.goto(HUB + '/vigie/systeme-donnees.html', { waitUntil: 'networkidle' });
      ok(await donnees().count() === 0, 'hub sans ces routes : la rangée est absente');
      await aller('base.html#TEST/rinex', bloc);
      await V().locator('[data-rnx]').waitFor();
      ok(await bloc().getByRole('switch').count() === 0, 'hub sans ces routes : la carte RINEX reste comme avant');
    } else {
      const api = (methode, chemin, corps) => p.evaluate(async ([m, c, k]) => { const r = await fetch(c, { method: m, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: k ? JSON.stringify(k) : undefined }); return r.json(); }, [methode, chemin, corps]);
      const dlg = () => V().locator('.dlg');
      // ---- réglage
      await pageDonnees();
      let t = await texte(donnees());
      ok(t.includes(SERT) && t.includes('Place prise') && t.includes(a.base), 'réglage : à quoi il sert, place prise, bases');
      await p.fill('#sd-rec', '0');
      ok(await V().locator('#sd-rec').getAttribute('aria-invalid') === 'true', '0 jour refusé dans la page');
      await p.fill('#sd-rec', '4');
      await bouton(V().locator('.save'), 'Enregistrer').click();
      await attendre(V().locator('main'), 'Réglages enregistrés.');
      ok((await api('GET', R)).days === 4, 'hub : 4 jours gardés');
      await telephone('réglage');
      await donnees().getByRole('switch').click();
      t = await texte(dlg());
      ok(t.includes('En 30 secondes environ') && t.includes('ne sont pas effacés maintenant'), 'arrêter : ce qui se passe est annoncé');
      await bouton(dlg(), 'Arrêter l’enregistrement').click();
      await attendre(donnees(), 'les jours gardés s’effacent au bout de 4 jours');
      const s = await api('GET', R);
      ok(s.enabled === false && s.kept_days === 4 && s.usage.bytes > 0, 'hub : arrêté, fichiers gardés');
      // ---- Index, puis fiche
      let i = await index('rinex');
      ok(i.l.some((x) => x[0] === 'systeme-donnees.html#enregistrement') && i.l.some((x) => x[0] === 'bases.html#rinex' && /RINEX/.test(x[1])), 'Index « rinex » : le réglage et les bases');
      await i.d.locator('input').fill(a.base + ' rinex');
      await i.d.getByRole('link', { name: 'Données RINEX', exact: true }).click();
      await bloc().getByRole('switch').waitFor();
      await p.waitForFunction(() => document.activeElement && document.activeElement.hasAttribute('data-rnx-bloc'));
      ok(true, 'Index « ' + a.base + ' rinex » : la fiche s’ouvre sur les données RINEX');
      t = await texte(bloc());
      ok(t.includes('L’enregistrement des mesures est arrêté sur ce hub.') && t.includes('Mesures gardées : du') && await formulaire() === 1, 'fiche : arrêté sur ce hub, mesures gardées encore téléchargeables');
      await telephone('fiche');
      await bouton(bloc(), 'Effacer les mesures gardées').click();
      ok((await texte(dlg())).includes('définitivement'), 'effacer : confirmation');
      await bouton(dlg(), 'Effacer les mesures gardées').click();
      await attendre(bloc(), 'Aucune mesure gardée pour cette base');
      ok(await formulaire() === 0 && !(await api('GET', R)).usage.bases.some((b) => b.mountpoint === a.base), 'effacé, plus de formulaire');
      // ---- le lien mène au réglage ; rallumer
      await bloc().getByRole('link', { name: 'Ouvrir le réglage' }).click();
      await donnees().getByRole('switch').waitFor();
      await p.waitForFunction(() => document.activeElement && document.activeElement.id === 'enregistrement');
      ok(true, 'le lien de la fiche s’ouvre sur le réglage');
      await donnees().getByRole('switch').click();
      await attendre(donnees(), 'Enregistrement des mesures des bases : allumé.');
      ok((await api('GET', R)).days === 4, 'rallumé à la durée connue');
      // ---- base seule
      await fiche();
      ok(await formulaire() === 1 && !(await texte(bloc())).includes('arrêté'), 'fiche : enregistrement en marche');
      await bloc().getByRole('switch').click();
      await bouton(dlg(), 'Arrêter l’enregistrement').click();
      await attendre(bloc(), 'arrêté pour cette base');
      ok(await formulaire() === 0 && (await api('GET', '/api/v1/bases/' + a.base + '/recording')).enabled === false, 'base arrêtée depuis sa fiche');
      await pageDonnees();
      ok((await texte(donnees())).includes('Bases arrêtées : ' + a.base + '.'), 'réglage : la base arrêtée est nommée');
      await fiche();
      await bloc().getByRole('switch').click();
      await p.waitForFunction(async (b) => (await (await fetch('/api/v1/bases/' + b + '/recording')).json()).enabled === true, a.base);
      ok(true, 'base rallumée depuis sa fiche');
      // ---- anglais, puis équipe
      await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
      await pageDonnees();
      t = await texte(donnees());
      ok(t.includes('Used for post-processing by rovers (survey, drone flight), to compute the position of bases without RTKC Station (a Station computes its own), and to check a base after an incident.') && t.includes('Lowering the number of days erases'), 'anglais : réglage');
      if (await bouton(donnees(), 'Erase all').count()) {
        await bouton(donnees(), 'Erase all').click();
        await bouton(dlg(), 'Erase all').click();
        await attendre(donnees(), 'Measurements erased:');
        ok(true, 'anglais : tout effacer');
      }
      await fiche();
      t = await texte(bloc());
      ok(t.includes('RINEX data') && t.includes('Record this base’s measurements') && !/[éèàùêç]/.test(t), 'anglais : fiche');
      p = await ouvrirSession(a.equipe, a.mdpequipe);
      await pageDonnees();
      ok(await donnees().getByRole('switch').count() === 0 && await donnees().getByRole('button').count() === 0 && await V().locator('#sd-rec').isDisabled(), 'opérateur : réglage lu, rien à changer');
      await fiche();
      ok(await bloc().getByRole('switch').isDisabled() && (await texte(bloc())).includes('Seul un administrateur peut le changer.'), 'opérateur : interrupteur de la base figé');
    }
    ok(erreurs.length === 0, 'aucune erreur de script ni violation : ' + erreurs.join(' | '));
    console.log(`test-hub-vigie-enregistrement : ${n} vérifications, 0 échec`);
  } finally {
    await nav.close();
    if (srv) await srv.fermer();
  }
})().catch((x) => { console.error(x); process.exit(1); });
