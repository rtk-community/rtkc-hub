// SPDX-License-Identifier: AGPL-3.0-or-later
// Audit du groupe « Réseau » de l'interface Vigie (c/rtkc-hub/vigie/audit/reseau.md) : ce que
// l'essai scripts/test-hub-vigie-reseau.cjs ne pouvait pas prouver sans caster. Ici, le vrai hub C
// tourne avec sa collecte (mh-poller) et un faux caster (tools/faux_caster.c : API d'administration
// et NTRIP, sur 127.0.0.1), lancés par c/rtkc-hub/tools/essai_vigie_ui.py. Chaque chiffre de la
// page est comparé à la réponse du hub ; chaque bouton est cliqué et son effet relu dans le hub ou
// dans le journal du faux caster (requêtes reçues : « POST drop id=… », « POST reload »).
// Usage : node scripts/audit-vigie-reseau.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         --caster DOSSIER_DU_FAUX_CASTER --journal JOURNAL_DU_FAUX_CASTER --config CASTER_CONFIG_DIR_DU_HUB
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const fs = require('fs');
const path = require('path');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.caster || !a.journal || !a.config || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/audit-vigie-reseau.cjs --hub http://127.0.0.1:PORT --mdp MDP --caster DOSSIER --journal FICHIER --config DOSSIER');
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
const attendre = (ms) => new Promise((r) => setTimeout(r, ms));

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const journal = () => { try { return fs.readFileSync(a.journal, 'utf8').split('\n').filter(Boolean); } catch (e) { return []; } };
  const ecrireNet = (o) => { const t = path.join(a.caster, 'net.tmp'); fs.writeFileSync(t, JSON.stringify(o)); fs.renameSync(t, path.join(a.caster, 'net')); };
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  try {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    p.dialogues = [];
    p.on('dialog', (d) => { p.dialogues.push(d.message()); return d.accept(); });
    const api = (methode, chemin, corps) => p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const main = () => vis().locator('main');
    const ouvrir = async (chemin) => {
      await p.goto(HUB + '/vigie/' + chemin, { waitUntil: 'networkidle' });
      await p.waitForFunction(() => { const m = document.querySelector('[data-lang]:not([hidden]) main h1'); return m && m.textContent.length > 0; });
    };
    const message = async (motif) => {
      await p.waitForFunction((src) => { const m = document.querySelector('[data-lang]:not([hidden]) main .msg'); return m && new RegExp(src).test(m.textContent); }, motif.source, { timeout: 20000 });
      return (await main().locator('.msg').first().textContent()).trim();
    };
    // Mêmes formats que la page (reseau-commun.js), pour comparer un chiffre affiché à la réponse du hub.
    const fmt = (quoi, ...v) => p.evaluate(({ quoi, v }) => window.VR[quoi](...v), { quoi, v });

    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    let r = await api('POST', '/api/v1/auth/login', { username: 'admin', password: a.mdp });
    ok(r.s === 200, `connexion de l'administrateur (${r.s})`);
    r = await api('POST', '/api/v1/bases', { mountpoint: 'AUD_A', lat: 47.2, lon: -1.55 });
    ok(r.s === 200 || r.s === 201, `base AUD_A créée par l'API (${r.s})`);

    // La collecte (mh-poller, toutes les 5 s) lit /net du faux caster et ouvre les sessions en base.
    let actives = [];
    for (let i = 0; i < 60 && actives.length < 3; i++) {
      await attendre(500);
      const s = await api('GET', '/api/v1/sessions?active=true&limit=500');
      actives = Array.isArray(s.j) ? s.j : [];
    }
    ok(actives.length === 3, `collecte : trois sessions ouvertes en base, lues du faux caster (${actives.length})`);
    // Le rover reçoit 8,64 Mo : la collecte compte le volume envoyé (débit du bandeau du caster).
    {
      const net = JSON.parse(fs.readFileSync(path.join(a.caster, 'net'), 'utf8'));
      net['41'].sent_bytes += 8640000;
      ecrireNet(net);
      let tx = 0;
      for (let i = 0; i < 60 && !tx; i++) {
        await attendre(500);
        const o = (await api('GET', '/api/v1/overview')).j;
        tx = Number(o && o.traffic_24h && o.traffic_24h.tx_bytes) || 0;
      }
      ok(tx > 0, `collecte : volume envoyé compté par le hub (${tx} o)`);
      for (let i = 0; i < 20; i++) {
        await attendre(500);
        const s = await api('GET', '/api/v1/sessions?active=true&limit=500');
        actives = Array.isArray(s.j) ? s.j : [];
        if (actives.some((x) => x.kind === 'client' && x.sent_bytes === 4100000 + 8640000)) { break; }
      }
    }

    // ---- Sessions : la liste, les puces et « Couper » contre le hub réel.
    await ouvrir('sessions.html');
    const ov = (await api('GET', '/api/v1/overview')).j;
    const so = ov.sessions_open || {};
    const GENRES = { client: 'rovers', source: 'sources', source_fetcher: 'sources', vbs_upstream: 'sources', hub: 'internes', vbsd: 'internes' };
    const nb = { toutes: 0, rovers: 0, sources: 0, internes: 0 };
    Object.keys(so).forEach((k) => { nb.toutes += so[k]; nb[GENRES[k] || 'rovers'] += so[k]; });
    const puces = main().locator(':scope > div:not(.ph):not(.g) > a');
    eq(await puces.locator('span').allTextContents(), [nb.toutes, nb.rovers, nb.sources, nb.internes].map(String), 'sessions : chiffres des puces = sessions ouvertes du hub (overview)');
    const lignes = main().locator('.g > section:first-child tbody tr');
    eq(await lignes.count(), actives.length, 'sessions : une ligne par session ouverte du hub');
    const rover = actives.find((s) => s.kind === 'client');
    const source = actives.find((s) => s.kind === 'source');
    const interne = actives.find((s) => s.kind === 'hub');
    ok(rover && source && interne, 'sessions : la collecte classe rover, source et interne (' + actives.map((s) => s.kind).join(', ') + ')');
    const ligneDe = async (s) => {
      const all = await lignes.evaluateAll((trs) => trs.map((tr) => Array.from(tr.querySelectorAll('td')).map((td) => td.textContent)));
      return all.find((c) => c[3] === (s.kind === 'hub' ? 'local' : s.ip) && c[0] === ({ client: 'rover', source: 'source', hub: 'interne' })[s.kind]);
    };
    let c = await ligneDe(rover);
    eq(c, ['rover', 'essai-rover/2.0', 'AUD_A', rover.ip, await fmt('duree', rover.duration_s, 'fr'), await fmt('octets', rover.sent_bytes, 'fr'), 'Couper'], 'sessions : ligne du rover = réponse du hub');
    c = await ligneDe(source);
    eq(c.slice(0, 4).concat(c.slice(5)), ['source', 'AUD_A', '—', source.ip, await fmt('octets', source.received_bytes, 'fr'), 'Couper'], 'sessions : ligne de la source = réponse du hub (octets reçus)');
    c = await ligneDe(interne);
    eq([c[0], c[1], c[3], c[6]], ['interne', 'gnss-qc', 'local', ''], 'sessions : session interne du hub, sans « Couper »');
    // « Couper » : vraie requête au faux caster (POST drop id=41), réponse du caster relayée.
    const n0 = journal().length;
    const iRover = (await lignes.evaluateAll((trs) => trs.map((tr) => tr.querySelector('td').textContent))).indexOf('rover');
    await lignes.nth(iRover).locator('button').click();
    eq(await message(/coupée|trouvé/), 'Session coupée.', 'sessions : « Couper », le caster confirme ({"result":1})');
    ok(/Couper la session rover essai-rover\/2\.0/.test(p.dialogues[p.dialogues.length - 1]), 'sessions : « Couper » demandait confirmation');
    eq(journal().slice(n0).filter((l) => l.startsWith('POST drop')), ['POST drop id=41'], 'sessions : le caster a reçu « drop id=41 » (journal du faux caster)');
    // Le caster ferme la session (elle disparaît de /net) : la collecte la termine, l'historique la montre.
    const net = JSON.parse(fs.readFileSync(path.join(a.caster, 'net'), 'utf8'));
    delete net['41'];
    ecrireNet(net);
    let fin = [];
    for (let i = 0; i < 60 && !fin.length; i++) {
      await attendre(500);
      const s = await api('GET', '/api/v1/sessions?active=false&limit=100');
      fin = (Array.isArray(s.j) ? s.j : []).filter((x) => String(x.caster_id) === '41');
    }
    ok(fin.length === 1 && fin[0].ended_at, 'sessions : la session coupée est terminée en base par la collecte');
    await ouvrir('sessions.html');
    const hist = main().locator('.g > section').filter({ hasText: 'Historique' });
    eq(await hist.locator('h2 + span').textContent(), '1', 'sessions : historique, une session terminée (hub)');
    eq(await hist.locator('tbody tr td').allTextContents(), ['rover', 'essai-rover/2.0', 'AUD_A', rover.ip, await fmt('moment', fin[0].ended_at, 'fr'),
      await fmt('duree', fin[0].duration_s, 'fr'), await fmt('octets', fin[0].sent_bytes, 'fr')], 'sessions : ligne de l\'historique = réponse du hub');
    // Session déjà fermée côté caster : le hub répond 404, la page le dit (aucune fausse réussite).
    r = await api('DELETE', '/api/v1/sessions/41');
    eq(r.s, 404, 'sessions : couper une session terminée → 404 du hub');

    // ---- Flux : chiffres des cartes = overview, VBS et SSR du hub.
    const ov2 = (await api('GET', '/api/v1/overview')).j;
    const vbs = (await api('GET', '/api/v1/vbs')).j;
    const ssr = (await api('GET', '/api/v1/ssr')).j;
    await ouvrir('flux.html');
    const so2 = ov2.sessions_open || {};
    const diffusent = (so2.source || 0) + (so2.source_fetcher || 0);
    const cartes = main().locator('.g > a.p');
    const actifs = Number(ov2.bases_by_state && ov2.bases_by_state.active) || 0;
    eq(await cartes.nth(0).locator(':scope > span').nth(1).textContent(), actifs + (actifs > 1 ? ' points de montage' : ' point de montage'), 'flux : bases en service = overview');
    ok((await cartes.nth(0).locator(':scope > span').nth(3).textContent()).startsWith(diffusent + (diffusent > 1 ? ' diffusent' : ' diffuse')), 'flux : sources qui diffusent = sessions sources du hub (' + diffusent + ')');
    const surVbs = Number(vbs.sessions && vbs.sessions.rovers_on_mountpoint) || 0;
    const surSsr = Number(ssr.consumers && ssr.consumers.sessions) || 0;
    const reels = Math.max(0, (so2.client || 0) - surVbs - surSsr);
    ok((await cartes.nth(0).locator(':scope > span').nth(3).textContent()).endsWith(reels + (reels > 1 ? ' rovers' : ' rover')), 'flux : rovers sur les bases réelles = rovers du hub moins VBS et SSR (' + reels + ')');
    eq(await cartes.nth(2).locator(':scope > span').nth(3).locator('span').last().textContent(), surSsr + (surSsr > 1 ? ' rovers' : ' rover') + ' · ' +
      (Number(ssr.consumers && ssr.consumers.ppp_bases) || 0) + ((Number(ssr.consumers && ssr.consumers.ppp_bases) || 0) > 1 ? ' bases' : ' base'), 'flux : SSR, rovers et bases du hub');
    // Ginan : « en essai » seulement si le hub a écrit ses fichiers et si le caster reçoit son flux (ginan_state du hub).
    const gst = ssr.ginan && ssr.ginan.status, gflux = !!(ssr.ginan && ssr.ginan.stream && ssr.ginan.stream.live === true);
    const gAttendu = !ssr.config.ginan_enabled || gst === 'disabled' ? 'éteint' : gst === 'error' ? 'en erreur' : gst === 'written' || gst === 'unchanged' ? (gflux ? 'en essai' : 'allumé, flux absent') :
      gst === 'no_dir' ? 'dossier non défini' : !gst ? 'pas encore lancé' : 'inconnu';
    eq((await cartes.nth(3).locator(':scope > span').nth(3).textContent()).replace(/\d+ rovers?$|—$/, ''), gAttendu,
      'flux : état de Ginan = état du service dans le hub (' + JSON.stringify(gst) + ', activé : ' + ssr.config.ginan_enabled + ')');
    // Les autres états de Ginan, réponse du hub remplacée (le banc ne lance pas Ginan) : aucun « en essai » sans fichiers écrits ni flux reçu.
    for (const [etat, texte, direct] of [['no_dir', 'dossier non défini'], ['error', 'en erreur'], [null, 'pas encore lancé'], ['unchanged', 'allumé, flux absent', false], ['written', 'allumé, flux absent'], ['unchanged', 'en essai', true]]) {
      const corps = JSON.parse(JSON.stringify(ssr));
      corps.config.ginan_enabled = true;
      corps.ginan = etat === null ? null : { id: 1, status: etat, ...(direct === undefined ? {} : { stream: { live: direct } }) };
      await p.route('**/api/v1/ssr', (q) => q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(corps) }));
      await ouvrir('flux.html');
      eq((await main().locator('.g > a.p').nth(3).locator(':scope > span').nth(3).textContent()).replace(/\d+ rovers?$|—$/, ''), texte, 'flux : Ginan « ' + etat + ' », flux ' + (direct ? 'reçu' : 'absent') + ' → « ' + texte + ' » (réponse remplacée)');
      await p.unroute('**/api/v1/ssr');
    }
    await ouvrir('flux.html');
    // Page Vigie « Bases » si elle est intégrée au hub (Vigie.faite), sinon celle de l'ancienne interface.
    const basesVigie = await p.evaluate(() => Vigie.faite('bases.html'));
    await main().locator('.g > a.p').nth(0).click();
    await p.waitForURL(basesVigie ? /\/vigie\/bases\.html$/ : /\/#\/bases$/);
    ok(true, 'flux : carte « Bases réelles » → page Bases ' + (basesVigie ? 'de Vigie (bases.html)' : 'de l\'ancienne interface'));
    await ouvrir('flux.html');
    const ginanVigie = await p.evaluate(() => Vigie.faite('ginan.html'));
    await main().locator('.g > a.p').nth(3).click();
    await p.waitForURL(ginanVigie ? /\/vigie\/ginan\.html$/ : /\/#\/moteur\/ginan$/);
    ok(true, 'flux : carte Ginan → page Ginan ' + (ginanVigie ? 'de Vigie (ginan.html)' : 'de l\'ancienne interface'));

    // ---- Caster : bandeau, régénérer, recharger, onglet Sourcetable, inspecteur RTCM.
    await ouvrir('caster.html');
    const bande = main().locator('section.p.c12').first();
    ok(/Caster en service/.test(await bande.textContent()), 'caster : « Caster en service » (le faux caster répond à /mem)');
    const ov3 = (await api('GET', '/api/v1/overview')).j, so3 = ov3.sessions_open || {};
    ok((await bande.textContent()).includes((so3.client || 0) + ' rovers · ' + ((so3.source || 0) + (so3.source_fetcher || 0)) + ' sources'), 'caster : sessions du bandeau = overview du hub');
    const tx = Number(ov3.traffic_24h && ov3.traffic_24h.tx_bytes);
    ok(tx > 0 && (await bande.textContent()).includes(await fmt('debit', tx / 86400, 'fr')), 'caster : débit sortant = volume envoyé sur 24 h du hub / 86 400 s (' + tx + ' o)');
    let n1 = journal().length;
    // Confirmations : fenêtre de la page (#cs-demande), pas window.confirm.
    const confirmer = async () => {
      const f = p.locator('#cs-demande');
      await f.waitFor();
      const txt = await f.innerText();
      await f.locator('[data-oui]').click();
      await f.waitFor({ state: 'detached' });
      return txt;
    };
    await main().locator('section.p.c12 > span > button').nth(0).click();
    await confirmer();
    const rep = await message(/^(Échec : |Configuration)/);
    ok(/^Configuration (régénérée et rechargée|inchangée ; caster rechargé)\.$/.test(rep), 'caster : « Régénérer la sourcetable » réussit (' + rep + ')');
    ok(journal().slice(n1).includes('POST reload'), 'caster : le caster a reçu « reload » (journal du faux caster)');
    let set = (await api('GET', '/api/v1/caster/settings')).j;
    ok(set.sourcetable_at && set.reloaded_at, 'caster : heures de la sourcetable et du rechargement gardées par le hub');
    ok(fs.existsSync(path.join(a.config, 'sourcetable.dat')) && fs.existsSync(path.join(a.config, 'source.auth')),
      'caster : sourcetable.dat et source.auth écrits par le hub dans le dossier de configuration du caster');
    ok((await bande.textContent()).includes('régénérée à ' + await fmt('moment', set.sourcetable_at, 'fr')) &&
      (await bande.textContent()).includes(await fmt('moment', set.reloaded_at, 'fr')), 'caster : bandeau, heures de la sourcetable et du rechargement = hub');
    n1 = journal().length;
    await main().locator('section.p.c12 > span > button').nth(1).click();
    await confirmer();
    eq(await message(/^(Caster rechargé|Échec)/), 'Caster rechargé.', 'caster : « Recharger sans couper » réussit');
    eq(journal().slice(n1).filter((l) => l === 'POST reload').length, 1, 'caster : un « reload » de plus au caster');
    // Onglet Sourcetable : sources locales, casters amont, nœuds, mémoire, métriques, points virtuels.
    await main().locator('nav[aria-label] a').nth(2).click();
    await p.waitForFunction(() => document.querySelector('#cs-mp'));
    const status = (await api('GET', '/api/v1/caster/status')).j;
    const loc = Object.values(status.livesources.LOCAL.livesources);
    const srcs = main().locator('section').filter({ hasText: 'Sources locales' }).first();
    const attenduSrc = [];
    for (const l of loc) { attenduSrc.push([l.mountpoint, l.state, l.type, await fmt('nombre', l.nsubscribers, 'fr'), await fmt('nombre', l.npackets, 'fr')]); }
    eq(await srcs.locator('tbody tr').evaluateAll((trs) => trs.map((tr) => Array.from(tr.querySelectorAll('td')).map((td) => td.textContent))),
      attenduSrc, 'caster : sources locales = livesources du caster (' + loc.map((l) => l.npackets).join(', ') + ' paquets)');
    ok(/caster-amont\.example · 1 sources/.test(await main().locator('section').filter({ hasText: 'Casters amont' }).first().textContent()), 'caster : casters amont = livesources du caster');
    eq(await main().locator('section').filter({ hasText: 'Nœuds' }).first().locator('tbody td').first().textContent(), Object.keys(status.nodes)[0], 'caster : nœuds = caster');
    ok((await main().locator('details').filter({ hasText: 'Métriques' }).textContent()).includes('caster_clients 2'), 'caster : métriques Prometheus du caster');
    ok((await main().locator('details').filter({ hasText: 'mémoire' }).textContent()).includes('"heap": 1'), 'caster : statistiques mémoire du caster');
    let virt = (await api('GET', '/api/v1/caster/virtual')).j;
    for (let i = 0; i < 30 && virt.state !== 'ok'; i++) { await attendre(500); virt = (await api('GET', '/api/v1/caster/virtual')).j; }
    eq(virt.state, 'ok', 'caster : points virtuels relevés par la collecte (GET /virtual, Authorization: Basic)');
    await ouvrir('caster.html');
    await main().locator('nav[aria-label] a').nth(2).click();
    await p.waitForFunction(() => document.querySelector('#cs-mp'));
    const vsec = main().locator('section').filter({ hasText: 'Points de montage virtuels' }).first();
    eq(await vsec.locator('tbody tr').evaluateAll((trs) => trs.map((tr) => Array.from(tr.querySelectorAll('td')).map((td) => td.textContent))),
      [['NEAR', 'NEAR', 'publié', '2'], ['NEAR4', 'NEAR4', 'publié', '1'], ['VBS', 'VBS', 'non publié', '1']], 'caster : points virtuels = relevé du hub');
    eq(virt.mountpoints.map((m) => [m.name, m.rovers]), [['NEAR', 2], ['NEAR4', 1], ['VBS', 1]], 'caster : relevé du hub (contrôle)');
    const rsec = main().locator('section').filter({ hasText: 'Rovers sur les points virtuels' }).first();
    eq(await rsec.locator('tbody tr').count(), virt.rovers.length, 'caster : rovers des points virtuels = relevé du hub');
    eq(await rsec.locator('tbody tr').first().locator('td').allTextContents(), ['16', 'NEAR', 'base', 'BASE2', await fmt('nombre', 392.1, 'fr', 1) + ' km', '1', '—'], 'caster : premier rover virtuel = relevé du hub');
    // Inspecteur RTCM : écoute réelle (NTRIP v2 du faux caster), trames décodées par le hub.
    await p.fill('#cs-mp', 'AUD_A');
    await p.fill('#cs-s', '1');
    await p.locator('#cs-ecouter').click();
    await message(/./).catch(() => null);
    await p.waitForFunction(() => /Trames/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent) && /1005/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent), null, { timeout: 30000 });
    const insp = (await api('GET', '/api/v1/rtcm/inspect/AUD_A?seconds=1')).j;
    const types = main().locator('section').filter({ hasText: 'Inspecteur RTCM' }).locator('tbody tr');
    eq(await types.first().locator('td').allTextContents(), ['1005', insp.frames[0].family, String(insp.frames.length), insp.frames[0].len + ' o'], 'caster : inspecteur, trames du flux = décodage du hub');
    ok(insp.frames.length >= 1 && insp.frames.every((f) => f.type === 1005) && insp.crc_errors === 0, 'caster : inspecteur, le hub a lu des trames 1005 sans erreur CRC');
    ok(journal().some((l) => /^NTRIP GET \/AUD_A HTTP\/1\.1/.test(l)), 'caster : l\'inspecteur s\'est abonné au point de montage AUD_A (journal NTRIP)');
    // Journal : « Régénérer » et « Recharger » n'y sont pas (seuls les réglages le sont) ; rien de faux.
    await ouvrir('caster.html');
    await main().locator('nav[aria-label] a').nth(4).click();
    await p.waitForFunction(() => /Journal/.test(document.querySelector('[data-lang]:not([hidden]) main nav a[aria-current]').textContent));
    set = (await api('GET', '/api/v1/caster/settings')).j;
    eq(await main().locator('tbody tr').count(), set.journal.length, 'caster : journal = changements gardés par le hub (' + set.journal.length + ')');
    // « Prendre les choix recommandés », accepté (l'essai du groupe ne joue que le refus) : chaque
    // réglage à changer prend la valeur recommandée du hub, relue par l'API ; journal du hub.
    {
      const avant = (await api('GET', '/api/v1/caster/settings')).j;
      ok(avant.to_apply.length > 0, 'caster : des réglages diffèrent du choix recommandé au départ (' + avant.to_apply.map((x) => x.key).join(', ') + ')');
      // Le compte admin du banc n'a pas de double authentification : « demandée aux opérateurs » n'est pas
      // prise (il s'enfermerait dehors, 403 mfa_self_required) ; le reste l'est.
      const sansMfa = !(await api('GET', '/api/v1/auth/totp')).j.enabled;
      const ecarte = (x) => sansMfa && x.key === 'mfa' && x.recommended === 'staff';
      const pris = avant.to_apply.filter((x) => !ecarte(x));
      await ouvrir('caster.html');
      const nd = p.dialogues.length;
      await main().locator('.ph a[href="#"]').click();
      ok(/Changer ces réglages/.test(await confirmer()) && p.dialogues.length === nd, 'caster : « Prendre les choix recommandés » demande confirmation (fenêtre de la page)');
      await message(/enregistré|Échec/);
      const apres = (await api('GET', '/api/v1/caster/settings')).j;
      eq(apres.to_apply.map((x) => x.key), avant.to_apply.filter(ecarte).map((x) => x.key), 'caster : il ne reste à appliquer que ce que ce compte ne peut pas prendre');
      for (const x of pris) {
        const r2 = apres.settings.find((y) => y.key === x.key);
        eq(r2.current, r2.recommended, 'caster : ' + x.key + ' = valeur recommandée, relue dans le hub');
      }
      ok(pris.every((x) => apres.journal.some((j) => j.key === x.key && j.actor === 'admin')), 'caster : chaque changement au journal du hub, auteur admin');
      eq(await main().locator('.ph a[href="#"]').count(), 0, 'caster : le bouton disparaît (rien à prendre)');
    }

    // Anglais et téléphone : sessions, flux, transformations (données du hub, textes traduits).
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await ouvrir('sessions.html');
    eq(await main().locator(':scope > div:not(.ph):not(.g) > a').evaluateAll((as) => as.map((x) => x.firstChild.textContent)), ['All', 'Rovers', 'Sources', 'Internal'], 'anglais : puces des sessions');
    ok(await main().locator('.g > section:first-child tbody tr').count() === 2 && /History/.test(await main().textContent()), 'anglais : sessions ouvertes et historique du hub');
    await ouvrir('flux.html');
    eq(await main().locator('h1').textContent(), 'Correction streams', 'anglais : flux');
    await ouvrir('transformations.html');
    eq(await main().locator('h1').textContent(), 'Transformations', 'anglais : transformations');
    ok(/New transformation/.test(await main().locator('.ph').textContent()), 'anglais : « New transformation »');
    await p.setViewportSize({ width: 360, height: 800 });
    await ouvrir('flux.html');
    // Seulement les liaisons de ce qui publie : 2 quand VBS, combinaison et Ginan sont éteints, 8 quand tout publie.
    const enListe = async () => [await main().locator('svg[role="img"]').count(), await main().locator('section.p.c12 > div[style*="border-top"]').count()];
    eq(await enListe(), [0, 2], 'téléphone : schéma du flux en liste (2 liaisons, le reste éteint)');
    const vbsTel = (await api('GET', '/api/v1/vbs')).j, ssrTel = (await api('GET', '/api/v1/ssr')).j;
    await p.route('**/api/v1/vbs', (q) => q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify({ ...vbsTel, enabled: true, decide_available: true }) }));
    await p.route('**/api/v1/ssr', (q) => q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify({ ...ssrTel, config: { ...ssrTel.config, enabled: true, ginan_enabled: true }, state: { status: 'publishing' }, ginan: { id: 1, status: 'written', stream: { live: true } } }) }));
    await ouvrir('flux.html');
    eq(await enListe(), [0, 8], 'téléphone : schéma du flux en liste (8 liaisons, tout publie ; réponses remplacées)');
    await p.unroute('**/api/v1/vbs');
    await p.unroute('**/api/v1/ssr');
    ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : rien ne dépasse en largeur (flux)');
    await ouvrir('sessions.html');
    ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : rien ne dépasse en largeur (sessions)');
    await ouvrir('transformations.html');
    ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : rien ne dépasse en largeur (transformations)');
    await ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`audit-vigie-reseau : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
