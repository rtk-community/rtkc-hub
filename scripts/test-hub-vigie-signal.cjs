// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Bases › Signal des bases » (/vigie/signal.html) de l'interface Vigie, dans Chromium, contre le vrai
// hub C lancé par c/rtkc-hub/tools/essai_vigie_ui.py (groupe « signal ») sur une base jetable
// (127.0.0.1 seulement ; toute autre adresse est refusée). Politique de sécurité en mode bloquant : aucune
// violation permise, aucune erreur de script.
// Les bases SIG1, SIG2 (locales) et SIG3 (distante, non suivie) sont créées par l'API du hub ; ce que seul
// mh-qc écrit (ciel par minute stream_sky, messages RTCM par type) et la table de trafic de mh-poller sont
// posés en base par essai_vigie_ui.py. Chaque chiffre affiché est comparé à la réponse de l'API ; chaque
// fonction est essayée : puces de filtre, clic sur une ligne (ciel et courbes de la base), choix de la base
// et de la période au clavier, recherche, « Suivre une base » (relu par l'API), flux du réseau, partie
// ajoutée (dernière minute, C/N0 selon l'élévation, résumé, flux RTCM du réseau), téléphone, anglais,
// droits d'un lecteur et d'un propriétaire de base.
// Usage : node scripts/test-hub-vigie-signal.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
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
    console.error('usage : node scripts/test-hub-vigie-signal.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE');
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
const fr = (v, d) => {
  const t = Math.abs(v).toFixed(d || 0).split('.');
  return (v < 0 ? '-' : '') + t[0].replace(/\B(?=(\d{3})+(?!\d))/g, ' ') + (t[1] ? ',' + t[1] : '');
};

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function session(utilisateur, mdp, largeur) {
    const ctx = await nav.newContext({ viewport: { width: largeur || 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR' });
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
    eq((await api('POST', '/api/v1/auth/login', { username: utilisateur, password: mdp })).s, 200, `connexion de ${utilisateur}`);
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const main = () => vis().locator('main');
    const attendre = (t) => p.waitForFunction((x) => { const m = document.querySelector('[data-lang]:not([hidden]) main'); return m && m.innerText.includes(x); }, t, { timeout: 15000 });
    return { ctx, p, api, vis, main, attendre };
  }
  try {
    const A = await session('admin', a.mdp);
    const { p, api, vis, main, attendre } = A;
    const mon = (await api('GET', '/api/v1/monitoring')).j;
    eq(mon.map((b) => [b.mountpoint, b.followed]), [['SIG1', true], ['SIG2', true], ['SIG3', false]], 'API : trois bases, SIG3 non suivie');
    const m1 = mon.find((b) => b.mountpoint === 'SIG1');
    const qc = (await api('GET', '/api/v1/bases/SIG1/qc?signal=true')).j;
    eq(qc.points.map((x) => x.epochs), [...Array(9).fill(60), 10, 10, 10], 'douze minutes brutes dans le bon ordre');
    eq((await api('GET', '/api/v1/bases/SIG1/qc?hours=1')).j.bucket_s, 10, 'agrégation ordinaire inchangée');

    await p.goto(HUB + '/vigie/signal.html', { waitUntil: 'networkidle' });
    await attendre('SIG1');
    eq(await main().locator('h1').innerText(), 'Signal des bases', 'titre de la page');
    await attendre('Plus reçu : GPS L2');
    await attendre('Beaucoup moins de mesures');
    // Puces : nombres relus contre /monitoring.
    const puces = await main().locator(':scope > div:nth-child(2) > a').allInnerTexts();
    eq(puces.map((x) => x.replace(/\s+/g, ' ').trim()), ['Toutes 3', 'Suivies 2', 'Non suivies 1', 'À regarder 2'], 'puces : nombres de bases (API /monitoring)');
    eq(await main().locator('a[aria-current="true"]').innerText().then((x) => x.split('\n')[0].trim()), 'À regarder', 'puce active par défaut : « À regarder »');
    // Tableau « À regarder ».
    const lignes = main().locator('.signal-liste tbody tr');
    eq(await lignes.count(), 2, 'À regarder : SIG1 (pertes) et SIG2 (muette)');
    const c1 = await lignes.nth(0).locator('td').allInnerTexts();
    eq(c1[0], 'SIG1', 'ligne SIG1 : base');
    eq(c1[1].trim(), 'pertes de verrouillage', 'ligne SIG1 : verdict tiré des pertes (API slips = ' + m1.slips + ')');
    eq(c1[2], ['G', 'E', 'R', 'C'].map((k) => m1.by_sys[k] || 0).join(' · '), 'ligne SIG1 : satellites par constellation (API by_sys)');
    eq(c1[3], fr(Number(m1.cnr_avg), 0), 'ligne SIG1 : C/N0 (API cnr_avg)');
    eq(c1[4], m1.slips + ' / min', 'ligne SIG1 : pertes par minute (API slips)');
    eq(c1[5], '1 s · gigue 20 ms', 'ligne SIG1 : cadence et gigue (API cadence_s, jitter_s)');
    eq(c1[6], fr(m1.pattern_share * 100, 0) + ' %', 'ligne SIG1 : salves conformes (API pattern_share)');
    eq(c1[7], m1.health_score === null ? '—' : fr(m1.health_score, 0), 'ligne SIG1 : score (API health_score)');
    eq((await lignes.nth(1).locator('td').allInnerTexts())[1].trim(), 'muette', 'ligne SIG2 : muette (dernière analyse il y a 3 h)');

    // Ciel de la base choisie par défaut (SIG1, première ligne avec une analyse).
    const sky = (await api('GET', '/api/v1/bases/SIG1/sky?hours=24')).j;
    const ciel = main().locator('.g > section.c5');
    eq(await ciel.locator('h2').innerText(), 'Ciel de SIG1', 'ciel : base choisie par défaut');
    const places = sky.sats.filter((s) => s.el !== null && s.az !== null).map((s) => s.sat).sort();
    eq((await ciel.locator('svg text[font-size="7"]').allTextContents()).sort(), places, 'ciel : un repère par satellite placé (API sky.sats)');
    ok(/sans position sur le ciel/.test(await ciel.innerText()), 'ciel : satellite sans position signalé');
    ok(/Pertes de verrouillage sur 1 satellite/.test(await ciel.innerText()), 'ciel : pertes de la dernière minute (API sats[].slips)');
    const courbes = main().locator('.g > section.c7');
    eq(await courbes.locator('h2').innerText(), 'SIG1 sur 24 heures', 'courbes : base et période');
    ok(sky.series.length >= 2 && await courbes.locator('svg[role=img] path').count() >= 5, 'courbes : grille, C/N0 et pertes tracées (API sky.series)');

    // Flux du réseau.
    const flows = (await api('GET', '/api/v1/stats/flows?minutes=60')).j;
    const cpt = (await api('GET', '/api/v1/stats/rtcm/counts?hours=1')).j;
    const res = await main().locator('section', { hasText: 'Flux du réseau' }).innerText();
    ok(res.includes('2 sur 3'), 'flux du réseau : bases suivies');
    ok(res.includes(fr(cpt.messages, 0)) && cpt.messages === 1234, 'flux du réseau : messages RTCM (API rtcm/counts)');
    eq(flows.sky.conform_pct, 95, 'API stats/flows : salves conformes');
    ok(res.includes('95,0 %'), 'flux du réseau : salves conformes (API stats/flows sky)');
    ok(res.includes(fr(flows.total.rx_bytes / 3600 / 1000, 1) + ' ko/s'), 'flux du réseau : débit entrant (API stats/flows total)');
    ok(/1 · placées grâce aux autres/.test(res), 'flux du réseau : bases sans éphémérides (API eph_in_stream)');

    // Partie ajoutée : dernière minute, C/N0 selon l'élévation, résumé, flux RTCM du réseau.
    const det = await main().locator('section', { hasText: 'Dernière minute de SIG1' }).innerText();
    ok(det.includes('1005 1077') && det.includes('position de la station') && det.includes('MSM7 GPS'), 'dernière minute : suite et types de messages (API sky.suite)');
    ok(det.includes(`${m1.n_geo} / ${m1.n_sats}`), 'dernière minute : satellites placés sur le ciel (API n_geo / n_sats)');
    eq(await main().locator('section', { hasText: 'C/N0 selon l’élévation' }).locator('svg[role=img] circle').count(), sky.sats.filter((s) => s.el !== null && Object.keys(s.cnr).length).length,
      'C/N0 selon l’élévation : un point par satellite avec C/N0 et élévation');
    const resume = await main().locator('section', { hasText: 'Résumé de la dernière minute' }).innerText();
    ok(/Données récentes \(5 min\)\s*1/.test(resume) && /1 base n’est pas suivie/.test(resume), 'résumé : données récentes et base non suivie');
    const rt = (await api('GET', '/api/v1/stats/rtcm')).j;
    await main().locator('summary', { hasText: 'Flux RTCM du réseau' }).click();
    ok((await main().locator('section', { hasText: 'Flux RTCM du réseau' }).innerText()).includes(`(${rt.bases} base`), 'flux RTCM du réseau (API /stats/rtcm)');

    // Clic sur une ligne : ciel et courbes de SIG2.
    await lignes.nth(1).click();
    await p.waitForFunction(() => /Ciel de SIG2/.test(document.querySelector('[data-lang]:not([hidden]) main').innerText), null, { timeout: 15000 });
    ok((await main().innerText()).includes('Mesures incomplètes ou anciennes'), 'SIG2 sans mesures récentes');
    ok(!(await main().innerText()).includes('Plus reçu'), 'pas de report du diagnostic de SIG1 sur SIG2');
    eq(await p.evaluate(() => location.hash), '#SIG2', 'clic sur une ligne : base choisie, gardée dans l\'adresse');
    // Clavier : choix de la base et de la période.
    await p.selectOption('#sg-base', 'SIG1');
    await attendre('Ciel de SIG1');
    ok(true, 'choix de la base au clavier : ciel de SIG1');
    const req = p.waitForRequest((r) => r.url().includes('/api/v1/bases/SIG1/sky?hours=6'));
    await p.selectOption('#sg-h', '6');
    await req;
    await attendre('SIG1 sur 6 heures');
    ok(true, 'période des courbes : 6 heures demandées au hub');
    async function heuresResumees(langue) {
      eq(await main().locator('[data-heures-resumees]').count(), 0, langue + ' : pas de résumé sur les heures récentes');
      const semaine = (await api('GET', '/api/v1/bases/SIG1/sky?hours=168')).j;
      eq(semaine.series.filter((x) => x.summarized).reduce((n, x) => n + x.slips, 0), 60, 'les pertes de l’heure résumée');
      const ancien = semaine.series.filter((x) => x.summarized);
      ok(ancien.length > 190 && ancien.some((x) => x.cnr_avg === 36) && ancien.some((x) => x.cnr_avg === 41),
        'le creux et le niveau habituel restent visibles dans les jours résumés');
      await p.selectOption('#sg-h', '168');
      const indication = main().locator('[data-heures-resumees]');
      await indication.first().waitFor({ timeout: 15000 });
      eq(await indication.count(), 2, langue + ' : résumé signalé sous les deux graphiques');
      ok((await indication.first().innerText()).includes(langue === 'fr' ? 'heures sont résumées' : 'hours are summarized'),
        langue + ' : contenu résumé traduit');
      for (const largeur of [390, 1440]) {
        await p.setViewportSize({ width: largeur, height: largeur === 390 ? 844 : 950 });
        await p.evaluate(() => document.fonts.ready);
        ok(await p.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), 'graphiques sans débordement');
        ok(await indication.evaluateAll((els) => els.every((el) => {
          const axe = el.previousElementSibling;
          const labels = [...axe.children].filter((s) => s.clientHeight);
          const rectangles = labels.map((x) => x.getBoundingClientRect());
          return rectangles.length >= 3 && rectangles.every((r, i) =>
            r.height <= 21 && (!i || r.left > rectangles[i - 1].right));
        })), 'les dates des jours résumés restent lisibles sur une ligne');
        if (largeur === 390) {
          if (langue === 'en') { ok(await main().locator('.signal-liste a.signal-base').count() > 0, 'liste mobile présente'); }
          ok(await main().locator('.signal-liste a.signal-base').evaluateAll((liens) => liens.every((a) => {
            const range = document.createRange();
            range.selectNodeContents(a);
            return range.getClientRects().length === 1;
          })), 'les identifiants courts se lisent horizontalement');
        }
      }
    }
    await heuresResumees('fr');
    await p.selectOption('#sg-h', '6');
    await attendre('SIG1 sur 6 heures');
    // Recherche.
    await p.fill('#sg-q', 'sig2');
    await p.waitForTimeout(300);
    eq(await lignes.count(), 1, 'recherche : seule SIG2 reste');
    eq(await p.evaluate(() => document.activeElement && document.activeElement.id), 'sg-q', 'recherche : curseur gardé');
    await p.fill('#sg-q', '');
    await p.waitForTimeout(300);
    // Puce « Non suivies ».
    await main().locator(':scope > div:nth-child(2) > a', { hasText: 'Non suivies' }).click();
    await attendre('non suivie');
    eq((await lignes.allInnerTexts()).map((x) => x.split('\t')[0]), ['SIG3'], 'puce « Non suivies » : SIG3');
    // Suivre une base.
    await vis().getByRole('button', { name: 'Suivre une base' }).click();
    await vis().locator('.voile').waitFor();
    eq(await p.locator('#sg-suivre option').allInnerTexts(), ['SIG3 — Essai signal trois'], 'suivre : seules les bases non suivies proposées');
    await vis().locator('.voile').getByRole('button', { name: 'Suivre', exact: true }).click();
    await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) .voile'), null, { timeout: 15000 });
    eq((await api('GET', '/api/v1/bases/SIG3')).j.qc_enabled, true, 'suivre : suivi activé, relu par l\'API');
    eq((await api('GET', '/api/v1/monitoring')).j.find((b) => b.mountpoint === 'SIG3').followed, true, 'suivre : SIG3 suivie selon /monitoring');
    await attendre('Ciel de SIG3');
    ok(true, 'suivre : la base suivie est choisie');

    // Anglais.
    await vis().locator('button.dispb').click();
    await vis().locator('[data-act="en"]').click();
    await attendre('Network streams');
    ok((await main().innerText()).includes('Insufficient or old readings'), 'anglais, SIG3 sans douze fenêtres');
    ok((await main().innerText()).includes('Base signal'), 'anglais : page traduite');

    // Téléphone (la page reste en anglais, choix gardé sur l'appareil).
    await p.setViewportSize({ width: 360, height: 800 });
    await p.goto(HUB + '/vigie/signal.html', { waitUntil: 'networkidle' });
    await attendre('SIG1');
    ok(await main().locator('.signal-liste table').count() === 0, 'téléphone : liste sans tableau');
    ok(await p.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : aucun défilement de côté');
    await heuresResumees('en');
    await A.ctx.close();

    // Lecteur et propriétaire de base, chacun dans sa session.
    const B = await session('admin', a.mdp);
    for (const [u, r] of [['lecteur.signal', 'viewer'], ['proprio.signal', 'owner']]) {
      eq((await B.api('POST', '/api/v1/users', { username: u, password: 'MotDePasseFactice-0011', role: r })).s, 200, `compte ${u} (${r}) créé par l'API`);
    }
    const id = (await B.api('GET', '/api/v1/users')).j.find((x) => x.username === 'proprio.signal').id;
    eq((await B.api('PATCH', '/api/v1/bases/SIG2', { owner_id: id })).s, 200, 'SIG2 confiée au propriétaire par l\'API');
    await B.ctx.close();
    const L = await session('lecteur.signal', 'MotDePasseFactice-0011');
    await L.p.goto(HUB + '/vigie/signal.html', { waitUntil: 'networkidle' });
    await L.attendre('Flux du réseau');
    eq(await L.vis().getByRole('button', { name: 'Suivre une base' }).count(), 0, 'lecteur : pas de « Suivre une base »');
    ok((await L.main().innerText()).includes('Flux RTCM du réseau'), 'lecteur : flux du réseau visibles');
    await L.ctx.close();
    const P = await session('proprio.signal', 'MotDePasseFactice-0011');
    eq((await P.api('GET', '/api/v1/monitoring')).j.map((b) => b.mountpoint), ['SIG2'], 'propriétaire : /monitoring ne rend que sa base');
    await P.p.goto(HUB + '/vigie/signal.html', { waitUntil: 'networkidle' });
    await P.attendre('Flux du réseau');
    await P.main().locator(':scope > div:nth-child(2) > a', { hasText: 'Toutes' }).click();
    await P.attendre('SIG2');
    eq((await P.api('GET', '/api/v1/bases/SIG2/qc?signal=true')).s, 200, 'série de la base du propriétaire');
    const refuse = await P.api('GET', '/api/v1/bases/SIG1/qc?signal=true');
    ok([403, 404].includes(refuse.s), 'aucune série d’une autre base');
    const t = await P.main().innerText();
    ok(!t.includes('SIG1') && !t.includes('SIG3'), 'propriétaire : seule sa base');
    ok(t.includes('réservé à l’équipe du réseau') && !t.includes('Flux RTCM du réseau'), 'propriétaire : chiffres du réseau réservés à l\'équipe');
    eq(await P.vis().getByRole('button', { name: 'Suivre une base' }).count(), 0, 'propriétaire : pas de « Suivre une base »');
    await P.ctx.close();
  } finally {
    await nav.close();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-signal : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
