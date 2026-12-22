// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Bases › Banc » (/vigie/banc.html) de l'interface Vigie, dans Chromium, contre le vrai hub C
// lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute
// autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise, aucune
// erreur de script. Sert aussi de preuve à l'audit c/rtkc-hub/vigie/audit/banc.md (noms « A… »).
//
// Les bases sont créées par l'API du hub ; le banc est créé et complété par le formulaire de la page,
// relu par l'API. Ce que seul gnss-qc écrit (comparaison du banc dans settings « bench:<nom> »,
// instantanés du ciel stream_sky, fenêtres de contrôle qualité stream_qc) est écrit par psql, sous la
// forme exacte où gnss-qc l'écrit (src/qc_main.c) : gnss-qc a besoin de vrais flux RTCM de plusieurs
// récepteurs sur une même antenne, qu'il n'y a pas ici. Le calcul de la comparaison est prouvé à part
// (tests/test_qc.c, parité avec l'oracle Rust). Chaque chiffre affiché est comparé à la réponse de l'API.
//
// Usage : node scripts/test-hub-vigie-banc.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         --psql CHEMIN_DE_PSQL --pg-hote 127.0.0.1 --pg-port P --pg-user U --pg-base B
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const { execFileSync } = require('child_process');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  for (const k of ['hub', 'mdp', 'psql', 'pg-hote', 'pg-port', 'pg-user', 'pg-base']) {
    if (!a[k]) { console.error('usage : node scripts/test-hub-vigie-banc.cjs --hub URL --mdp MDP --psql PSQL --pg-hote H --pg-port P --pg-user U --pg-base B'); process.exit(2); }
  }
  if (new URL(a.hub).hostname !== '127.0.0.1' || a['pg-hote'] !== '127.0.0.1') { console.error('127.0.0.1 seulement'); process.exit(2); }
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
// Nombres comme la page (VB.nb) : espace entre les milliers, virgule en français.
function nb(v, dec, lg) {
  const t = Math.abs(v).toFixed(dec || 0).split('.');
  const e = t[0].replace(/\B(?=(\d{3})+(?!\d))/g, ' ');
  return (v < 0 && Number(t.join('.')) !== 0 ? '-' : '') + e + (t[1] ? (lg === 'en' ? '.' : ',') + t[1] : '');
}

const BANC = 'BANC-ESSAI';
const MEMBRES = ['BNC1', 'BNC2', 'BNC3'];

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const sql = (q) => execFileSync(a.psql, ['-X', '-h', a['pg-hote'], '-p', a['pg-port'], '-U', a['pg-user'], '-d', a['pg-base'], '-v', 'ON_ERROR_STOP=1', '-Atqc', q], { encoding: 'utf8' }).trim();
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  const ouvrir = async (o) => {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', ...(o || {}) });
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
    return { ctx, p, api };
  };
  try {
    const { p, api } = await ouvrir();
    eq((await api('POST', '/api/v1/auth/login', { username: 'admin', password: a.mdp })).s, 200, 'connexion de l\'administrateur');
    for (const mp of MEMBRES) {
      const r = await api('POST', '/api/v1/bases', { mountpoint: mp, origin: 'local', identifier: 'Essai banc ' + mp });
      ok(r.s === 200 && r.j && r.j.mountpoint === mp, `base ${mp} créée par l'API (${r.s})`);
    }
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const main = () => vis().locator('main');
    const attendreTexte = (t) => p.waitForFunction((x) => { const m = document.querySelector('[data-lang]:not([hidden]) .app'); return m && m.innerText.includes(x); }, t, { timeout: 15000 });
    const annonce = async (re) => { await p.waitForFunction((s) => new RegExp(s).test((document.getElementById('vb-annonce') || {}).innerText || ''), re.source, { timeout: 10000 }); return p.locator('#vb-annonce').innerText(); };
    const recharger = async (t) => { await p.goto(HUB + '/vigie/banc.html', { waitUntil: 'networkidle' }); await attendreTexte(t); };

    // ---- A1 : la page Vigie est servie à la place de l'ancienne (sous-onglet « Banc » des Bases).
    await recharger('Aucun banc défini');
    eq(await vis().locator('.subs a[aria-current="page"]').innerText(), 'Banc', 'A1 navigation : sous-onglet « Banc » actif');
    eq(await vis().locator('.subs a[href="banc.html"]').count(), 1, 'A1 navigation : lien vers la page Vigie banc.html');
    eq(await p.title(), 'RTKC Hub — Banc', 'A1 titre de la page');
    // ---- A2 : état vide honnête (GET /api/v1/benches?detail=true répond [] : aucun banc).
    eq((await api('GET', '/api/v1/benches?detail=true')).j, [], 'A2 API : aucun banc');
    ok(/Aucun banc défini/.test(await main().locator('.vide').first().innerText()), 'A2 état vide : « Aucun banc défini »');

    // ---- A3 : formulaire, nom refusé avant envoi.
    await p.fill('#bc-nom', 'mauvais nom!');
    await main().getByRole('button', { name: 'Enregistrer le banc' }).click();
    ok(/Nom invalide/.test(await annonce(/Nom invalide/)), 'A3 formulaire : nom invalide refusé avant envoi');
    eq((await api('GET', '/api/v1/benches')).j, [], 'A3 rien d\'envoyé au hub');
    // ---- A4 : création d'un banc par la page, relu par l'API.
    await p.fill('#bc-nom', BANC);
    await p.fill('#bc-desc', 'Antenne d\'essai, trois récepteurs');
    await p.fill('#bc-mps', 'BNC1, BNC2 BNC3');
    eq(await p.locator('[data-lang]:not([hidden]) #bc-liste option').count(), 3, 'A4 formulaire : points de montage proposés (GET /api/v1/bases)');
    await main().getByRole('button', { name: 'Enregistrer le banc' }).click();
    ok(new RegExp('Banc ' + BANC + ' enregistré').test(await annonce(/enregistré/)), 'A4 formulaire : banc enregistré');
    let bancs = (await api('GET', '/api/v1/benches')).j;
    eq(bancs.map((b) => [b.name, b.description, b.mountpoints]), [[BANC, 'Antenne d\'essai, trois récepteurs', MEMBRES]], 'A4 banc relu par l\'API (nom, description, membres)');
    for (const mp of MEMBRES) {
      const b = (await api('GET', '/api/v1/bases/' + mp)).j;
      ok(b.bench === BANC && b.qc_enabled === true, `A4 ${mp} rattachée au banc et sous contrôle qualité (relu par l'API)`);
    }
    // ---- A5 : membres sans mesure (gnss-qc n'a pas encore comparé).
    await recharger('en attente de mesure');
    let t = await main().locator('.g').first().locator('table').innerText();
    ok(MEMBRES.every((mp) => t.includes(mp)) && (t.match(/en attente de mesure/g) || []).length === 3, 'A5 tableau : trois membres en attente de mesure');
    ok(/3 récepteurs, une antenne/.test(await main().locator('section.p.c12').first().innerText()), 'A5 en-tête : nombre de récepteurs du hub');
    ok(/Aucune position 1005/.test(await main().locator('section.p.c5').innerText()), 'A5 cible : aucune position 1005 (honnête)');
    ok(/Aucun instantané du ciel/.test(await main().locator('section.p.c7').innerText()), 'A5 satellites : aucun instantané (honnête)');
    ok(/pas encore de comparaison/.test(await main().locator(`[data-banc="${BANC}"]`).innerText()), 'A5 état : pas encore de comparaison');

    // ---- Ce que gnss-qc écrit (forme exacte de src/qc_main.c : benches, stream_sky, stream_qc).
    const comparaison = (at) => JSON.stringify({ at, max_arp_spread_m: 0.059160797830996, members: [
      { mountpoint: 'BNC1', score: 95, sats: 30, east_m: 0.002, north_m: 0.001, up_m: 0.003, antenna_height_m: 1.5, receiver: 'Septentrio essai' },
      { mountpoint: 'BNC2', score: 70, sats: 26, east_m: -0.004, north_m: -0.002, up_m: 0.001, antenna_height_m: null, receiver: 'Unicore essai' },
      { mountpoint: 'BNC3', score: 40, sats: 18, east_m: 0.05, north_m: 0.03, up_m: 0.01, antenna_height_m: null, receiver: 'Quectel essai' }] });
    const at = new Date(Date.now() - 20000).toISOString();
    sql(`INSERT INTO settings (key, value, updated_at) VALUES ('bench:${BANC}', '${comparaison(at)}'::jsonb, now())
         ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()`);
    const ciel = (s) => JSON.stringify(s).replace(/'/g, "''");
    sql(`INSERT INTO stream_sky (mountpoint, at, window_s, sats, suite) VALUES
      ('BNC1', now() - interval '5 minutes', 60, '${ciel([{ sat: 'G01', sys: 'G', cnr: { '1C': 45 }, slips: 3 }, { sat: 'E05', sys: 'E', cnr: { '1C': 41 }, slips: 0 }])}', '{}'),
      ('BNC1', now() - interval '2 minutes', 60, '${ciel([{ sat: 'G01', sys: 'G', cnr: { '1C': 46 }, slips: 4 }, { sat: 'G03', sys: 'G', cnr: { '1C': 44 }, slips: 0 }, { sat: 'E05', sys: 'E', cnr: { '1C': 40 }, slips: 0 }, { sat: 'C11', sys: 'C', cnr: { '2I': 39 }, slips: 0 }])}', '{}'),
      ('BNC2', now() - interval '2 hours', 60, '${ciel([{ sat: 'G01', sys: 'G', cnr: { '1C': 30 }, slips: 50 }])}', '{}'),
      ('BNC2', now() - interval '10 minutes', 60, '${ciel([{ sat: 'G01', sys: 'G', cnr: { '1C': 38 }, slips: 1 }, { sat: 'R07', sys: 'R', cnr: { '1C': 36 }, slips: 0 }])}', '{}')`);
    sql(`INSERT INTO stream_qc (mountpoint, at, window_s, bytes, frames, crc_errors, epochs, latency_ms_avg, latency_ms_max, msg_counts, sats, bands,
           has_1005, has_1033, has_1230, has_eph, score) VALUES
      ('BNC1', now() - interval '20 minutes', 10, 1000, 10, 0, 10, 300, 340, '{}', '{"G":8,"E":6}', '{}', true, false, false, true, 95),
      ('BNC1', now() - interval '1 minute', 10, 1000, 10, 0, 10, 250, 290, '{}', '{"G":9,"E":6}', '{}', true, false, false, true, 95),
      ('BNC2', now() - interval '3 minutes', 10, 1000, 10, 0, 10, 500, 560, '{}', '{"G":7}', '{}', true, false, false, true, 70)`);

    // ---- A6 à A12 : chaque chiffre de la page, relu par les routes du hub.
    await recharger('Septentrio essai');
    const det = (await api('GET', '/api/v1/benches?detail=true')).j.find((b) => b.name === BANC);
    const mon = {};
    for (const b of (await api('GET', '/api/v1/monitoring')).j) mon[b.mountpoint] = b;
    const lat = {};
    for (const mp of MEMBRES) {
      const pts = ((await api('GET', '/api/v1/bases/' + mp + '/qc?hours=1')).j.points || []).filter((x) => x.latency_ms !== null);
      lat[mp] = pts.length ? pts[pts.length - 1].latency_ms : null;
    }
    eq(det.sky_1h, { BNC1: { slips: 7, snapshots: 2, seconds: 120 }, BNC2: { slips: 1, snapshots: 1, seconds: 60 }, BNC3: { slips: 0, snapshots: 0, seconds: 0 } },
      'A6 API ?detail=true : sauts de la dernière heure (l\'instantané de 2 h exclu), instantanés, secondes');
    eq(det.rules, { spread_max_m: 0.05, compare_every_s: 30, sky_window_s: 60 }, 'A6 API ?detail=true : règles de gnss-qc (banc.h)');
    const lignes = await main().locator('.g').first().locator('tbody tr').evaluateAll((trs) => trs.map((tr) => [...tr.cells].map((c) => c.innerText.trim())));
    const cmp = det.comparison.members;
    const attendu = MEMBRES.map((mp) => {
      const m = cmp.find((x) => x.mountpoint === mp), o = mon[mp], s = det.sky_1h[mp];
      return [mp, m.receiver, o.n_sats === null ? '—' : nb(o.n_sats, 0), o.cnr_avg === null ? '—' : nb(Number(o.cnr_avg), 0), s.snapshots > 0 ? nb(s.slips, 0) : '—',
        lat[mp] === null ? '—' : nb(lat[mp] / 1000, 2) + ' s', nb(Math.hypot(m.east_m, m.north_m, m.up_m) * 100, 1) + ' cm', nb(m.score, 0)];
    });
    eq(lignes, attendu, 'A6 tableau : récepteur, satellites, C/N0, sauts / h, latence, écart et score relus par l\'API');
    eq(lignes.map((l) => l[4]), ['7', '1', '—'], 'A7 sauts / h : 7 et 1 (dernière heure), « — » sans instantané');
    eq(lignes.map((l) => l[5]), ['0,25 s', '0,50 s', '—'], 'A8 latence : dernière fenêtre de l\'heure, « — » sans mesure');
    const pastilles = await main().locator('.g').first().locator('tbody tr td:last-child span > span').evaluateAll((s) => s.map((x) => x.getAttribute('style').match(/background:([^;]+)/)[1]));
    eq(pastilles, ['var(--ok)', 'var(--warn)', 'var(--err)'], 'A9 score : vert ≥ 80, orange ≥ 50, rouge sinon (règle de l\'ancienne page)');
    // Cible : une marque par position 1005, cercle de la règle du hub.
    const c5 = main().locator('section.p.c5');
    eq(await c5.locator('svg[role=img]').getAttribute('aria-label'), 'Positions des 3 récepteurs, cercle de 5 cm', 'A10 cible : nom accessible, règle de 5 cm du hub');
    eq(await c5.locator('svg[role=img] > circle[r="9"], svg[role=img] > path[stroke-width="1.5"], svg[role=img] > rect').count(), 3, 'A10 cible : trois marques');
    const rond = await c5.locator('svg[role=img] > circle[r="9"]');
    eq([await rond.getAttribute('cx'), await rond.getAttribute('cy')], [(150 + 0.002 * 2800).toFixed(1), (150 - 0.001 * 2800).toFixed(1)], 'A10 cible : BNC1 à sa position est/nord (140 unités = 5 cm)');
    // Satellites par constellation : dernier instantané de chaque base (GET /api/v1/monitoring).
    const barres = await main().locator('section.p.c7 > div:not(:first-child)').evaluateAll((d) => d.map((x) => [x.children[0].innerText, x.children[2].innerText]));
    const att = [];
    for (const [k, nom] of [['G', 'GPS'], ['R', 'GLONASS'], ['E', 'Galileo'], ['C', 'BeiDou']]) {
      for (const mp of MEMBRES) if (mon[mp].by_sys && mon[mp].by_sys[k] !== undefined) att.push([mp + ' · ' + nom, String(mon[mp].by_sys[k])]);
    }
    eq(barres, att, 'A11 satellites par constellation relus par l\'API (dernier instantané)');
    eq(barres, [['BNC1 · GPS', '2'], ['BNC2 · GPS', '1'], ['BNC2 · GLONASS', '1'], ['BNC1 · Galileo', '1'], ['BNC1 · BeiDou', '1']], 'A11 valeurs attendues du jeu écrit');

    // ---- A12 : état, règle et résultats (partie ajoutée), honnêteté de la mesure.
    const etat = main().locator(`[data-banc="${BANC}"]`);
    const te = await etat.innerText();
    ok(/au-delà de la règle/.test(te) && /Écart maximal\s+59,2 mm/.test(te), 'A12 état : au-delà de la règle, écart maximal du hub (59,2 mm)');
    ok(/au-delà de 5 cm, alerte « banc »/.test(te) && /toutes les 30 s, par gnss-qc/.test(te) && /instantanés de 60 s/.test(te), 'A12 règle, cadence et ciel rendus par le hub');
    ok(/pas une épreuve/.test(te) && /§ 4 ter/.test(te), 'A12 la page dit que c\'est une observation, pas une épreuve');
    ok(/Antenne d'essai, trois récepteurs/.test(te), 'A12 description du banc');
    ok(!/Comparaison ancienne/.test(te), 'A12 comparaison récente : pas d\'avertissement');
    const detail = await main().locator('section', { has: p.locator('th', { hasText: 'Écart 3D (mm)' }) }).locator('tbody tr').evaluateAll((trs) => trs.map((tr) => [...tr.cells].map((c) => c.innerText.trim())));
    const ETAT = { active: 'actif', validation: 'à valider', quarantine: 'quarantaine' };
    const flux = (mp) => (ETAT[mon[mp].state] || mon[mp].state) + ' · ' + (mon[mp].followed ? 'suivi' : 'non suivi');
    eq(detail[0], ['BNC1', flux('BNC1'), '2,0', '1,0', '3,0', nb(Math.hypot(0.002, 0.001, 0.003) * 1000, 1), '1,5000 m', nb(Number(mon.BNC1.cnr_avg), 1), String(mon.BNC1.slips), '7', '2 min'],
      'A13 détail BNC1 : flux, est, nord, haut, 3D, hauteur, C/N0, sauts (minute, heure), ciel couvert, relus par l\'API');
    eq([mon.BNC1.cnr_avg, mon.BNC1.slips], [42.3, 4], 'A13 C/N0 moyen et sauts de la minute : dernier instantané de BNC1');
    eq(detail[2], ['BNC3', flux('BNC3'), '50,0', '30,0', '10,0', '59,2', '—', '—', '—', '—', '—'], 'A13 détail BNC3 : écart au-delà de la règle, « — » sans instantané du ciel');
    ok(/errt/.test(await main().locator('section', { has: p.locator('th', { hasText: 'Écart 3D (mm)' }) }).locator('tbody tr').nth(2).locator('td').nth(5).getAttribute('style')), 'A13 détail : écart au-delà de la règle en rouge');
    eq(await main().locator('svg[aria-label="Latence de chaque récepteur sur une heure, en millisecondes"] path[stroke-width="2"]').count(), 2, 'A14 courbe de latence : une ligne par récepteur mesuré (BNC1, BNC2)');
    eq(await main().locator('svg[aria-label="Satellites suivis par chaque récepteur sur une heure"] path[stroke-width="2"]').count(), 2, 'A14 courbe des satellites : une ligne par récepteur mesuré');
    // ---- A15 : lien vers la fiche d'une base.
    await main().getByRole('link', { name: 'BNC1', exact: true }).click();
    await p.waitForURL(/base\.html#BNC1$/);
    await attendreTexte('BNC1');
    ok(true, 'A15 lien vers la fiche Vigie de la base (base.html#BNC1)');

    // ---- A16 : comparaison ancienne (gnss-qc arrêté ?).
    sql(`UPDATE settings SET value = '${comparaison(new Date(Date.now() - 600000).toISOString())}'::jsonb WHERE key = 'bench:${BANC}'`);
    await recharger('Comparaison ancienne');
    ok(true, 'A16 comparaison de plus de 2 min : avertissement « Comparaison ancienne »');

    // ---- A17 : nom existant : description mise à jour, membres gardés (relu par l'API).
    await p.fill('#bc-nom', BANC);
    await p.fill('#bc-desc', 'Antenne d\'essai, description changée');
    await main().getByRole('button', { name: 'Enregistrer le banc' }).click();
    await annonce(/enregistré/);
    bancs = (await api('GET', '/api/v1/benches')).j;
    eq(bancs.map((b) => [b.name, b.description, b.mountpoints]), [[BANC, 'Antenne d\'essai, description changée', MEMBRES]], 'A17 description mise à jour, membres gardés');
    await attendreTexte('description changée');
    ok(true, 'A17 page relue après l\'enregistrement');
    // Réponse du hub Rust sans le paramètre : pas de champ propre au C.
    ok(!('sky_1h' in bancs[0]) && !('rules' in bancs[0]), 'A18 sans ?detail=true : réponse du hub Rust (ni sky_1h ni rules)');

    // ---- A23, A24 : données absentes, montrées « non disponible » ou « inconnue », jamais comme zéro.
    // Réponses du hub changées dans le navigateur seulement (le hub C donne toujours la règle et le ciel).
    await p.route((u) => u.pathname === '/api/v1/monitoring', (r) => r.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"essai","code":"internal"}' }));
    await recharger('Ciel non disponible');
    t = await main().locator('.g').first().locator('tbody tr').first().innerText();
    ok(/Septentrio essai/.test(t) && t.split('\t')[2] === '—' && t.split('\t')[3] === '—', 'A23 suivi des flux muet : « Ciel non disponible », satellites et C/N0 « — »');
    await p.unroute((u) => u.pathname === '/api/v1/monitoring');
    await p.route((u) => u.pathname === '/api/v1/benches' && u.search === '?detail=true', async (r) => {
      const rep = await r.fetch();
      const j = await rep.json();
      for (const b of j) delete b.rules;
      await r.fulfill({ response: rep, json: j });
    });
    await recharger('Règle inconnue');
    const sansRegle = await main().locator(`[data-banc="${BANC}"]`).innerText();
    ok(/Règle\s+inconnue/.test(sansRegle) && /Cadence\s+inconnue/.test(sansRegle) && /État\s+inconnue/.test(sansRegle), 'A24 règle absente : « Règle inconnue » dans la cible, règle, cadence et état « inconnue »');
    await p.unrouteAll();

    // ---- A25 : base dont le suivi est coupé, puis retirée du banc ; base archivée. Aucune ancienne mesure n'est
    // montrée comme si elle était en direct (la comparaison et le ciel gardés en base les citent encore).
    sql("UPDATE bases SET origin = 'proxy', qc_enabled = false WHERE mountpoint = 'BNC2'");
    await recharger('Base du banc que le hub ne lit plus');
    const premier = main().locator('section.p.c12').first();
    eq(await premier.locator('tbody tr td:first-child').allInnerTexts(), ['BNC1', 'BNC3'], 'A25 suivi coupé : BNC2 sort du tableau');
    ok(/2 récepteurs, une antenne/.test(await premier.innerText()), 'A25 suivi coupé : deux récepteurs comptés');
    eq(await main().locator('section.p.c5 svg[role=img]').getAttribute('aria-label'), 'Positions des 2 récepteurs, cercle de 5 cm', 'A25 suivi coupé : plus dans la cible');
    ok(!/BNC2/.test(await main().locator('section.p.c7').innerText()), 'A25 suivi coupé : ses anciens satellites ne sont plus montrés');
    eq(await premier.locator('[data-banc-arretes] a').allInnerTexts(), ['BNC2'], 'A25 suivi coupé : base nommée à part');
    await premier.getByRole('button', { name: 'Retirer BNC2 du banc' }).click();
    await annonce(/BNC2 n’est plus dans le banc/);
    const b2 = (await api('GET', '/api/v1/bases/BNC2')).j;
    ok(!b2.bench && b2.qc_enabled === false && b2.state !== 'archived', 'A25 « Retirer » : sortie du banc, rien d\'autre changé (API)');
    await p.waitForFunction(() => !/BNC2/.test(document.querySelector('[data-lang]:not([hidden]) main .g').innerText), null, { timeout: 15000 });
    ok(true, 'A25 « Retirer » : BNC2 n\'est plus sur la page');
    eq((await api('DELETE', '/api/v1/bases/BNC3')).s, 200, 'A25 BNC3 archivée par l\'API');
    await recharger('Septentrio essai');
    ok(!/BNC3/.test(await main().locator('.g').first().innerText()), 'A25 base archivée : absente de la page');
    sql(`UPDATE bases SET origin = 'local', qc_enabled = true, bench = '${BANC}', state = 'validation' WHERE mountpoint IN ('BNC2', 'BNC3')`);

    // ---- A19 : anglais.
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await p.goto(HUB + '/vigie/banc.html', { waitUntil: 'networkidle' });
    await attendreTexte('Slips / h');
    const ten = await main().innerText();
    ok(/Bench/.test(ten) && /Live observation, not a trial/.test(ten) && /0\.25 s/.test(ten) && /3 receivers, one antenna/.test(ten), 'A19 anglais : textes et nombres anglais');
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));

    // ---- A20 : téléphone (360 px), forme de la maquette, aucun défilement de côté.
    await p.setViewportSize({ width: 360, height: 800 });
    await p.goto(HUB + '/vigie/banc.html', { waitUntil: 'networkidle' });
    await attendreTexte('Septentrio essai');
    const tel = await main().locator('section.p.c12').first().innerText();
    ok(/4 sat\. · 42 dB-Hz · écart 0,4 cm/.test(tel), 'A20 téléphone : satellites, C/N0 et écart de BNC1');
    eq(await main().locator('section.p.c12').first().locator('table').count(), 0, 'A20 téléphone : lignes de la maquette, pas de tableau');
    const large = await p.evaluate(() => [document.documentElement.scrollWidth, [...document.querySelectorAll('[data-lang]:not([hidden]) *')].filter((e) => e.getBoundingClientRect().right > 361 && !e.closest('.tbl') && !e.closest('nav')).slice(0, 5).map((e) => e.tagName + ' ' + Math.round(e.getBoundingClientRect().right) + ' ' + e.outerHTML.slice(0, 150))]);
    ok(large[0] <= 360, 'A20 téléphone : aucun défilement de côté ' + JSON.stringify(large));
    await p.setViewportSize({ width: 1440, height: 900 });

    // ---- A21 : droits. Lecteur : la page, sans le formulaire ; écriture refusée par le hub.
    eq((await api('POST', '/api/v1/users', { username: 'lecteur.banc', password: 'Essai-lecteur-banc-2026', role: 'viewer' })).s, 200, 'compte lecteur créé par l\'API');
    eq((await api('POST', '/api/v1/users', { username: 'proprio.banc', password: 'Essai-proprio-banc-2026', role: 'owner' })).s, 200, 'compte propriétaire créé par l\'API');
    const L = await ouvrir();
    eq((await L.api('POST', '/api/v1/auth/login', { username: 'lecteur.banc', password: 'Essai-lecteur-banc-2026' })).s, 200, 'connexion du lecteur');
    await L.p.goto(HUB + '/vigie/banc.html', { waitUntil: 'networkidle' });
    await L.p.waitForFunction(() => /demande le rôle opérateur/.test((document.querySelector('[data-lang]:not([hidden]) main') || {}).innerText || ''), null, { timeout: 15000 });
    eq(await L.p.locator('[data-lang]:not([hidden]) #bc-nom').count(), 0, 'A21 lecteur : banc visible, pas de formulaire');
    eq((await L.api('POST', '/api/v1/benches', { name: 'INTRUS' })).s, 403, 'A21 lecteur : écriture refusée par le hub (403)');
    // Propriétaire de bases : pas d'onglet Banc, et le hub refuse la liste.
    const P = await ouvrir();
    eq((await P.api('POST', '/api/v1/auth/login', { username: 'proprio.banc', password: 'Essai-proprio-banc-2026' })).s, 200, 'connexion du propriétaire');
    eq((await P.api('GET', '/api/v1/benches?detail=true')).s, 403, 'A22 propriétaire : liste des bancs refusée par le hub (403)');
    await P.p.goto(HUB + '/vigie/bases.html', { waitUntil: 'networkidle' });
    await P.p.waitForSelector('[data-lang]:not([hidden]) .subs, [data-lang]:not([hidden]) main');
    eq(await P.p.locator('[data-lang]:not([hidden]) a[href="banc.html"]').count(), 0, 'A22 propriétaire : aucun lien vers le banc');
    await P.p.goto(HUB + '/vigie/banc.html', { waitUntil: 'networkidle' });
    await P.p.waitForFunction(() => /n’ont pas pu être lus/.test((document.querySelector('[data-lang]:not([hidden]) main') || {}).innerText || ''), null, { timeout: 15000 });
    ok(true, 'A22 propriétaire sur l\'adresse directe : « Les bancs n\'ont pas pu être lus » (inconnu, pas zéro)');

    eq(violations, [], 'aucune violation de la politique de sécurité, aucune erreur de script');
    console.log(`page « Banc » : ${n} vérifications`);
  } finally {
    await nav.close();
  }
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
