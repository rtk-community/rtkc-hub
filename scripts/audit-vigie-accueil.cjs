// SPDX-License-Identifier: AGPL-3.0-or-later
// Audit de la page « Accueil » de l'interface Vigie (/vigie/accueil.html) : chaque chiffre, lien,
// bouton et champ de la page, relu contre le vrai hub C (lancé par c/rtkc-hub/tools/essai_vigie_ui.py
// après scripts/test-hub-vigie-accueil.cjs, sur la même base jetable). Tableau des résultats :
// c/rtkc-hub/vigie/audit/accueil.md.
//
// Données : celles de l'essai de l'accueil (bases, inscription, agent du serveur, demandes d'appairage),
// plus ce qu'écrit mh-poller d'après le caster et qu'aucune route ne permet d'écrire : sessions ouvertes
// et fermées (sessions, rover_sessions), trafic à la minute (traffic), relevés de disponibilité
// (base_activity_15min) et une mesure en direct (pg_notify sur hub_events, comme mh_notify_event).
// Ces lignes sont écrites par psql, 127.0.0.1 seulement ; la page les relit par les routes du hub.
// Usage : node scripts/audit-vigie-accueil.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         --psql CHEMIN_DE_PSQL --pg-hote H --pg-port P --pg-user U --pg-base B
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const { execFileSync } = require('child_process');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  for (const k of ['hub', 'mdp', 'psql', 'pg-hote', 'pg-port', 'pg-user', 'pg-base']) {
    if (!a[k]) { console.error('usage : voir l\'en-tête du script (--' + k + ' manque)'); process.exit(2); }
  }
  if (new URL(a.hub).hostname !== '127.0.0.1' || a['pg-hote'] !== '127.0.0.1') { console.error('127.0.0.1 seulement'); process.exit(2); }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }
function ok(cond, quoi) { n++; assert(cond, quoi); console.log('ok    ' + quoi); }
// Nombres et dates comme la page (fr) : espace des milliers, virgule décimale, arrondi au pair.
function nbFr(v, d) {
  const m = Math.pow(10, d || 0), t = v * m;
  let s;
  if (Math.abs(t - Math.trunc(t)) === 0.5) { const b = Math.floor(t); s = ((b % 2 === 0 ? b : b + 1) / m).toFixed(d || 0); } else { s = v.toFixed(d || 0); }
  const p = s.split('.');
  return p[0].replace(/\B(?=(\d{3})+(?!\d))/g, ' ') + (p[1] ? ',' + p[1] : '');
}
// Heures dans le fuseau du navigateur de l'essai (Europe/Paris), comme la page.
const ZONE = 'Europe/Paris';
const hm = (d) => new Intl.DateTimeFormat('fr-FR', { timeZone: ZONE, hour: '2-digit', minute: '2-digit', hourCycle: 'h23' }).format(d);

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const ACCUEIL = HUB + '/vigie/accueil.html';
  const sql = (q) => execFileSync(a.psql, ['-X', '-h', a['pg-hote'], '-p', a['pg-port'], '-U', a['pg-user'], '-d', a['pg-base'], '-v', 'ON_ERROR_STOP=1', '-Atqc', q], { encoding: 'utf8' }).trim();
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', timezoneId: ZONE });
  await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
  const p = await ctx.newPage();
  p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
  p.on('pageerror', (e) => { if (new URL(p.url()).pathname.startsWith('/vigie/')) violations.push('erreur de script : ' + e.message); });
  const vis = () => p.locator('[data-lang]:not([hidden])');
  const main = () => vis().locator('main');
  const carte = (titre) => main().locator('section.p').filter({ has: p.locator('h2', { hasText: new RegExp('^' + titre + '$') }) }).first();
  const texte = async (loc) => (await loc.innerText()).replace(/\s+/g, ' ').trim();
  const api = (chemin) => p.evaluate(async (c) => { const r = await fetch(c, { credentials: 'same-origin' }); return r.json(); }, chemin);
  async function ouvrir() {
    await p.goto(ACCUEIL, { waitUntil: 'networkidle' });
    await main().locator('section.p').first().waitFor();
  }
  // Une adresse de l'ancienne interface : la vue attendue s'y ouvre bien (titre de la vue).
  async function ancienne(attendu, quoi) {
    await p.waitForFunction((h) => { const x = document.querySelector('#view h1'); return x && x.textContent.trim() === h; }, attendu, { timeout: 15000 });
    ok(true, quoi + ' : l\'ancienne interface ouvre « ' + attendu + ' »');
  }

  // 0. Connexion (page Vigie).
  await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
  await p.fill('#login-id', 'admin');
  await p.fill('#login-mdp', a.mdp);
  const vers = p.waitForURL(ACCUEIL, { timeout: 15000 });
  await p.press('#login-mdp', 'Enter');
  await vers;

  // 1. Ce qu'écrit mh-poller (aucune route d'écriture) : sessions, qualité des rovers, trafic, disponibilité.
  sql(`INSERT INTO sessions (caster_id, kind, mountpoint, ip, started_at, last_seen_at, ended_at) VALUES
    (91001, 'client', 'ESS1', '192.0.2.10', now() - interval '30 min', now(), NULL),
    (91002, 'client', 'ESS1', '192.0.2.11', now() - interval '20 min', now(), NULL),
    (91003, 'client', 'ESS4', '192.0.2.12', now() - interval '10 min', now(), NULL),
    (91004, 'client', 'ESS2', '192.0.2.13', now() - interval '3 min', now() - interval '1 min', now() - interval '1 min'),
    (92001, 'source', 'ESS1', '192.0.2.20', now() - interval '5 h', now(), NULL),
    (92002, 'source', 'ESS2', '192.0.2.21', now() - interval '5 h', now(), NULL),
    (92003, 'source', 'ESS3', '192.0.2.22', now() - interval '5 h', now(), NULL),
    (92004, 'source', 'ESS4', '192.0.2.23', now() - interval '5 h', now(), NULL)`);
  sql(`INSERT INTO rover_sessions (session_id, time_fix_s, time_float_s, time_dgnss_s, time_single_s)
    SELECT id, CASE caster_id WHEN 91001 THEN 900 WHEN 91002 THEN 300 ELSE 0 END,
               CASE caster_id WHEN 91001 THEN 100 WHEN 91002 THEN 300 ELSE 0 END, 0,
               CASE caster_id WHEN 91003 THEN 600 ELSE 0 END
      FROM sessions WHERE caster_id IN (91001, 91002, 91003)`);
  // Trafic : 3 heures, une minute de pointe (6 rovers) il y a 2 h, ou plus tôt dans la journée UTC si
  // l'essai tourne avant 02:01 UTC : le « pic du jour » du hub compte depuis 0 h UTC, la pointe reste
  // donc dans la journée du lancement (tools/essai_vigie_ui.py, HORLOGE : pas de lancement entre 23:45
  // et 00:15 UTC).
  sql(`INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes, clients_max)
    SELECT date_trunc('minute', now()) - make_interval(mins => g), mp, 6000, CASE mp WHEN 'ESS1' THEN 24000 ELSE 12000 END,
           CASE WHEN g = pic AND mp = 'ESS1' THEN 5 WHEN mp = 'ESS1' THEN 2 ELSE 1 END
      FROM generate_series(1, 180) g, (VALUES ('ESS1'), ('ESS4')) v(mp),
           (SELECT least(120, floor(extract(epoch FROM date_trunc('minute', now()) - (date_trunc('day', now() AT TIME ZONE 'UTC') AT TIME ZONE 'UTC')) / 60)::int - 1) AS pic) x`);
  // Disponibilité : 8 quarts d'heure ; ESS5 jamais présente, ESS2 et ESS3 absentes il y a 1 h.
  sql(`INSERT INTO base_activity_15min (slot, mountpoint, polls, up_polls)
    SELECT to_timestamp(floor(extract(epoch FROM now()) / 900) * 900) - make_interval(mins => 15 * g), mp, 180,
           CASE WHEN mp = 'ESS5' THEN 0 WHEN g = 4 AND mp IN ('ESS2', 'ESS3') THEN 0 ELSE 180 END
      FROM generate_series(1, 8) g, (VALUES ('ESS1'), ('ESS2'), ('ESS3'), ('ESS4'), ('ESS5')) v(mp)
    ON CONFLICT (slot, mountpoint) DO UPDATE SET polls = EXCLUDED.polls, up_polls = EXCLUDED.up_polls`);

  await ouvrir();
  const ov = await api('/api/v1/overview');
  const live = await api('/api/v1/bases-live');
  const bases = (await api('/api/v1/bases?limit=2000')).items;
  const extras = (await api('/api/v1/bases-extras')).items;
  const simult = await api('/api/v1/stats/network/concurrent?hours=24');
  const reseau = await api('/api/v1/stats/network?hours=24');
  const fixe = await api('/api/v1/rovers/stats?hours=1');
  const dispo = await api('/api/v1/stats/availability?hours=24');
  const reglages = await api('/api/v1/caster/settings');
  const alertes = await api('/api/v1/alerts?open=true&limit=200&codes=1');
  const secours = await api('/api/v1/host/redundancy');

  // 2. Bandeau et chiffres clés.
  const hero = main().locator('section').first();
  let t = await texte(hero);
  const nAl = Object.values(ov.alerts_open || {}).reduce((s, x) => s + Number(x), 0);
  // Alertes ouvertes, et bases locales en service qui ne diffusent pas sans avoir encore leur alerte.
  const sansAlerte = bases.filter((b) => b.origin === 'local' && ['active', 'degraded'].includes(b.state) &&
    live.items.some((x) => x.mountpoint === b.mountpoint && x.live === false) && !alertes.some((x) => x.mountpoint === b.mountpoint)).length;
  const nPts = nAl + sansAlerte;
  ok(t.includes(nPts + (nPts > 1 ? ' points à surveiller' : ' point à surveiller')), `bandeau : ${nPts} point(s) à surveiller = ${nAl} alerte(s) ouverte(s) de /api/v1/overview et ${sansAlerte} base(s) muette(s) sans alerte`);
  const clients = (ov.sessions_open || {}).client || 0;
  eq(clients, 3, 'hub : 3 sessions de rovers ouvertes');
  ok(t.includes(`${clients} ${clients > 1 ? 'sessions rover ouvertes' : 'session rover ouverte'}.`), 'bandeau : rovers d\'après sessions_open.client');
  const kpi = async (lib) => texte(hero.locator('div', { has: p.locator('span', { hasText: new RegExp('^' + lib + '$') }) }).last());
  t = await kpi('Bases actives');
  const valid = (ov.bases_by_state || {}).validation || 0;
  eq(t, `Bases actives ${live.bases_live} sur ${live.bases_total} ${live.bases_silent} muettes · ${valid} en validation`, 'chiffre « Bases actives » = /api/v1/bases-live et /overview');
  const minuit = new Date(await p.evaluate(() => { const m = new Date(); m.setHours(0, 0, 0, 0); return m.getTime(); }));
  t = await kpi('Rovers connectés');
  ok(simult.peak_today && simult.peak_today.clients === 6, 'hub : pic du jour de 6 rovers (trafic à la minute)');
  eq(t, `Rovers connectés ${clients} en ce moment pic du jour : ${simult.peak_today.clients}${new Date(simult.peak_today.at) < minuit ? ', hier' : ''} à ${hm(new Date(simult.peak_today.at))}`, 'chiffre « Rovers connectés » et pic du jour = /api/v1/stats/network/concurrent');
  t = await kpi('Sessions fixées');
  ok(typeof fixe.fix_pct === 'number', 'hub : part en RTK fixé sur 1 h connue (' + fixe.fix_pct + ' %)');
  eq(t, `Sessions fixées ${nbFr(fixe.fix_pct, 1)} % rovers en RTK fixé, 1 h`, 'chiffre « Sessions fixées » = /api/v1/rovers/stats?hours=1 (fix_pct)');
  t = await kpi('Disponibilité');
  ok(dispo.enabled && typeof dispo.pct === 'number', 'hub : disponibilité sur 24 h connue (' + dispo.pct + ' %)');
  eq(t, `Disponibilité ${nbFr(dispo.pct, 2)} % réseau, 24 heures`, 'chiffre « Disponibilité » = /api/v1/stats/availability (pct)');
  // Bande des quarts d'heure : 96 segments, couleur d'après active/total de chaque quart d'heure.
  const seg = await hero.locator('div[role="img"] > div').evaluateAll((l) => l.map((x) => x.className.trim().split(/\s+/)[0] || ''));
  eq(seg.length, 96, 'bande : 96 quarts d\'heure');
  const q0 = Math.floor(Date.now() / 9e5) * 9e5 - 95 * 9e5;
  const attendu = new Array(96).fill('');
  let creux = null;
  for (const s of dispo.slots) {
    const i = Math.round((Math.floor(Date.parse(s.at) / 9e5) * 9e5 - q0) / 9e5);
    if (i < 0 || i > 95) continue;
    attendu[i] = !s.total ? '' : s.active >= s.total ? '' : s.active * 2 >= s.total ? 'hw' : 'he';
    if (s.total && (creux === null || s.active / s.total < creux.r)) creux = { r: s.active / s.total, at: new Date(Date.parse(s.at)) };
  }
  eq(seg.map((x) => (x === 'now' ? '' : x)), attendu, 'bande : chaque quart d\'heure coloré d\'après les relevés du hub');
  ok(attendu.filter((x) => x).length >= 8, 'bande : les quarts d\'heure du hub sont bien dessinés (' + attendu.filter((x) => x).length + ' en défaut)');
  ok((await texte(hero)).includes('Creux à ' + hm(creux.at)), 'bande : « Creux à ' + hm(creux.at) + ' » = quart d\'heure le plus bas du hub');

  // 3. Carte : groupes par continent, rovers par zone, puis zoom jusqu'aux bases une à une.
  const cm = carte('Carte du réseau');
  const cont = { FRA: 'Europe', BEL: 'Europe', CAN: 'Amérique du Nord', SEN: 'Afrique' };
  const nonArch = bases.filter((b) => b.state !== 'archived');
  const parCont = {};
  for (const b of nonArch) { const c = cont[b.country]; parCont[c] = parCont[c] || { n: 0, cl: 0 }; parCont[c].n++; parCont[c].cl += b.clients_now || 0; }
  const nombres = await cm.locator('svg text[font-weight="600"]').evaluateAll((l) => l.map((x) => x.textContent));
  eq(nombres.map(Number).sort(), Object.values(parCont).map((x) => x.n).sort(), 'carte (monde) : un groupe par continent, nombre de bases de /api/v1/bases');
  t = await texte(cm);
  for (const [c, x] of Object.entries(parCont)) ok(new RegExp(c + ' ' + x.cl + '\\b').test(t.split('Rovers connectés par zone')[1]), `rovers par zone : ${c} ${x.cl} (clients_now de /api/v1/bases)`);
  const tot = Object.values(parCont).reduce((s, x) => s + x.cl, 0);
  ok(t.includes('· ' + tot + ' en tout'), `rovers par zone : ${tot} en tout`);
  // Europe : clic sur le groupe, puis la France, puis « Bases une à une ».
  await carte('Bases par zone').locator('a', { hasText: 'France' }).first().click();
  await p.waitForFunction(() => /vue France/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  const regions = await cm.locator('svg g[data-groupe]').count();
  ok(regions >= 1, 'carte (pays) : bases regroupées par région (' + regions + ' groupe(s), régions de /api/v1/bases-extras)');
  await cm.locator('nav a', { hasText: 'Bases une à une' }).click();
  await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main svg g[data-base]').length > 0);
  const fr = nonArch.filter((b) => b.country === 'FRA' && b.lat !== null);
  const pts = await cm.locator('svg g[data-base]').evaluateAll((l) => l.map((g) => [g.getAttribute('data-base'), g.firstElementChild.nextElementSibling.tagName.toLowerCase()]));
  const forme = (b) => { const l = live.items.find((x) => x.mountpoint === b.mountpoint); return l && l.live === false ? 'rect' : b.state === 'validation' ? 'path' : 'circle'; };
  eq(pts.sort(), fr.map((b) => [b.mountpoint, forme(b)]).sort(), 'carte (bases une à une) : chaque base française du hub, forme d\'après son état (diffuse, muette, en validation)');
  // Fiche de la base : page Vigie base.html si elle est intégrée au hub, sinon le volet de l'ancienne interface.
  const ficheVigie = await p.evaluate(() => Vigie.faite('base.html'));
  let v = p.waitForURL(HUB + (ficheVigie ? '/vigie/base.html#ESS1' : '/#/bases/ESS1'));
  await cm.locator('svg g[data-base="ESS1"]').click();
  await v;
  if (ficheVigie) {
    await p.waitForFunction(() => { const m = document.querySelector('[data-lang]:not([hidden]) main .ph'); return m && /ESS1/.test(m.textContent); }, null, { timeout: 15000 });
  } else {
    await p.waitForFunction(() => { const d = document.querySelector('#drawer'); return d && /ESS1/.test(d.textContent); }, null, { timeout: 15000 });
  }
  ok(true, 'carte : un clic sur une base ouvre sa fiche (' + (ficheVigie ? 'page Vigie base.html#ESS1' : 'volet ESS1 de l\'ancienne interface') + ')');

  // 4. Bases par zone : un continent se replie, l'autre s'ouvre ; le total.
  await ouvrir();
  const zs = carte('Bases par zone');
  t = await texte(zs);
  ok(t.includes(`Total, ${Object.keys(parCont).length} continents, ${new Set(nonArch.map((b) => b.country)).size} pays ${nonArch.length}`), 'bases par zone : total d\'après /api/v1/bases');
  await zs.locator('a[aria-expanded="true"]').click();
  await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) main a[aria-expanded="true"]'));
  ok(true, 'bases par zone : le continent ouvert se replie');
  await zs.locator('a[aria-expanded="false"]', { hasText: 'Amérique du Nord' }).click();
  await p.waitForFunction(() => /vue Amérique du Nord/.test(document.querySelector('[data-lang]:not([hidden]) main').textContent));
  ok(/Canada 1/.test(await texte(carte('Bases par zone'))), 'bases par zone : Amérique du Nord ouverte, Canada 1, carte zoomée sur le continent');

  // 5. Alertes : nombre, ordre déjà vérifiés par l'essai de l'accueil ; ici chaque ligne = une alerte du hub.
  t = await texte(carte('Alertes'));
  ok(t.includes(alertes.length + ' en cours'), `alertes : ${alertes.length} en cours (/api/v1/alerts?open=true)`);
  // 6. Bases muettes : chaque colonne relue.
  const lignes = await carte('Bases muettes').locator('tbody tr').evaluateAll((l) => l.map((r) => Array.from(r.cells).map((c) => c.textContent.trim())));
  const muettes = live.items.filter((x) => x.live === false);
  eq(lignes.map((r) => r[0]).sort(), muettes.map((x) => x.mountpoint).sort(), 'bases muettes : les bases muettes de /api/v1/bases-live');
  for (const r of lignes) {
    const l = live.items.find((x) => x.mountpoint === r[0]);
    const b = bases.find((x) => x.mountpoint === r[0]);
    ok(r[1].startsWith(b.identifier), `bases muettes, ${r[0]} : lieu « ${b.identifier} »`);
    ok(l.last_seen_at === null ? r[2] === 'jamais' : r[2] !== 'jamais', `bases muettes, ${r[0]} : dernier message « ${r[2]} » (last_seen_at ${l.last_seen_at})`);
    ok(l.silent_s === null ? r[3] === '—' : /\d/.test(r[3]), `bases muettes, ${r[0]} : muette depuis « ${r[3]} » (silent_s ${l.silent_s})`);
  }
  // « Voir les bases muettes » : le panneau « Bases muettes » de la page, qui les liste.
  await hero.locator('button', { hasText: /Voir les \d+ bases muettes|Voir la base muette/ }).click();
  eq(await p.evaluate(() => document.activeElement && document.activeElement.textContent), 'Bases muettes', '« Voir les bases muettes » mène au panneau « Bases muettes » de la page');
  ok(await carte('Bases muettes').evaluate((s) => { const r = s.getBoundingClientRect(); return r.top >= -1 && r.top < innerHeight; }), 'le panneau « Bases muettes » est à l\'écran');

  // 7. Rovers connectés (24 h) : courbe, maintenant, pic, sessions ouvertes aujourd'hui.
  t = await texte(carte('Rovers connectés'));
  const jour = reseau.sessions.reduce((s, x) => s + (new Date(x.hour) >= minuit ? Number(x.clients) : 0), 0);
  ok(t.includes(`Maintenant ${clients} Pic ${simult.peak.clients}${new Date(simult.peak.at) < minuit ? ', hier' : ''} à ${hm(new Date(simult.peak.at))} Sessions ouvertes aujourd’hui ${jour}`), `rovers : maintenant ${clients}, pic ${simult.peak.clients}, ${jour} sessions aujourd'hui (/overview, /stats/network/concurrent, /stats/network)`);
  const d = await carte('Rovers connectés').locator('svg[role="img"] path[fill="none"]').getAttribute('d');
  const ys = d.split(/[ML]/).filter(Boolean).map((x) => Number(x.trim().split(' ')[1]));
  // Autant de hauteurs que de valeurs relevées. Une minute sans relevé n'est pas un zéro : la courbe s'interrompt.
  const releves = simult.clients_by_minute, valeurs = new Set(releves.map((x) => Number(x.clients)));
  ok(valeurs.size >= 2 && new Set(ys).size === valeurs.size, `rovers : la courbe suit le trafic à la minute (${new Set(ys).size} hauteurs pour ${valeurs.size} valeurs relevées)`);
  const ruptures = releves.map((x) => new Date(x.at).getTime()).sort((a, b) => a - b).filter((x, i, a) => !i || x - a[i - 1] >= 600000).length;
  eq((d.match(/M/g) || []).length, ruptures, 'rovers : un tracé séparé après chaque absence de relevé');

  // 8. Caster : état, sessions, ports, sourcetable, refus.
  t = await texte(carte('Caster'));
  eq(await carte('Caster').locator('a[href="sessions.html"]').innerText(), 'Voir les connexions NTRIP', 'caster : accès aux connexions');
  ok(t.startsWith('Caster ' + (live.caster_up ? 'en service' : 'injoignable')), 'caster : « ' + (live.caster_up ? 'en service' : 'injoignable') + ' » = caster_up de /api/v1/bases-live');
  const so = ov.sessions_open || {};
  ok(t.includes(`Sessions ouvertes ${so.client} rovers · ${(so.source || 0) + (so.source_fetcher || 0)} sources`), 'caster : sessions ouvertes = /api/v1/overview');
  ok(reglages.sourcetable_at === null ? t.includes('Sourcetable —') : /Sourcetable régénérée/.test(t), 'caster : sourcetable d\'après /api/v1/caster/settings (' + reglages.sourcetable_at + ')');
  ok(t.includes('Refus depuis 1 h non disponible'), 'caster : refus « non disponible » (le hub ne les reçoit pas du caster)');
  // 9. Serveur et secours : machine de secours d'après /api/v1/host/redundancy.
  t = await texte(carte('Serveur et secours'));
  eq(await carte('Serveur et secours').locator('a[href="serveur.html#services"]').innerText(), 'Voir les services de la machine', 'serveur : accès aux services');
  eq(secours.state, 'unconfigured', 'hub : secours non configuré');
  ok(t.includes('Machine de secours non configurée'), 'serveur : machine de secours = /api/v1/host/redundancy');

  // 10. Mesure en direct : le hub la relaie par le WebSocket (aucune simulation dans le navigateur).
  ok(/En attente des mesures en direct/.test(await texte(carte('Débits en direct'))), 'débits en direct : en attente avant la première mesure');
  await p.waitForTimeout(1500); // WebSocket ouvert
  sql(`SELECT pg_notify('hub_events', '{"type":"live","caster_up":true,"sources":4,"clients":3,"kbps_in":96,"kbps_out":1200,"at":"' || to_char(now() AT TIME ZONE 'UTC', 'YYYY-MM-DD"T"HH24:MI:SS"Z"') || '"}')`);
  await p.waitForFunction(() => /Débit entrant\s*12,0\sko\/s/.test(document.querySelector('[data-lang]:not([hidden]) main').innerText), null, { timeout: 15000 });
  t = await texte(carte('Débits en direct'));
  ok(t.includes('Débit entrant 12,0 ko/s') && t.includes('Débit sortant 150,0 ko/s'), 'débits en direct : 96 et 1 200 kbit/s du hub → 12,0 et 150,0 ko/s');
  ok(await carte('Débits en direct').locator('svg[role="img"]').count() === 1, 'débits en direct : courbe des 10 minutes dessinée');
  ok((await texte(carte('Caster'))).includes('Débit sortant 150,0 ko/s'), 'caster : débit sortant en direct');

  // 11. Tuiles : chaque lien ouvre la bonne vue de l'ancienne interface.
  // Page Vigie si elle est intégrée au hub (pages.js, Vigie.faite) : elle s'ouvre et se remplit ;
  // sinon la vue attendue de l'ancienne interface.
  const faite = (nom) => p.evaluate((n) => Vigie.faite(n), nom);
  async function arrivee(page, h1, quoi, clic) {
    if (await faite(page)) {
      const v = p.waitForURL(HUB + '/vigie/' + page, { timeout: 15000 });
      await clic();
      await v;
      await main().locator('section.p').first().waitFor({ timeout: 15000 });
      ok(true, quoi + ' : la page Vigie « ' + page + ' » s\'ouvre et se remplit');
    } else {
      await clic();
      await ancienne(h1, quoi);
    }
  }
  for (const [titre, page, h1] of [['Contrôle qualité', 'signal.html', 'Signal des bases'], ['Trafic sur 24 heures', 'statistiques.html', 'Statistiques'],
    ['Transformations actives', 'transformations.html', 'Transformations']]) {
    await ouvrir();
    await arrivee(page, h1, `« ${titre} »`, () => carte(titre).locator('a').last().click());
  }
  for (const [quoi, ou, page, h1] of [['1 base à valider', 0, 'bases-moderation.html', 'Bases'], ['Toutes les alertes', 'Alertes', 'alertes.html', 'Alertes'],
    ['Voir les demandes', 'Appairages en attente', 'appairages.html', 'Appairages']]) {
    await ouvrir();
    const zone = ou === 0 ? main().locator('section').first() : carte(ou);
    await arrivee(page, h1, `« ${quoi} »`, () => zone.locator('button', { hasText: quoi }).click());
  }

  // 12. Donnée illisible : « Réessayer » relit la page.
  await p.route('**/api/v1/alerts?*', (r) => r.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"essai","code":"internal"}' }));
  await ouvrir();
  t = await texte(carte('Alertes'));
  ok(/Donnée inconnue/.test(t) && /Le hub n'a pas pu lire cette donnée/.test(t), 'alertes illisibles (500) : « Donnée inconnue », jamais zéro');
  await p.unroute('**/api/v1/alerts?*');
  const recharge = p.waitForEvent('load');
  await carte('Alertes').locator('a', { hasText: 'Réessayer' }).click();
  await recharge;
  await main().locator('section.p').first().waitFor();
  ok((await texte(carte('Alertes'))).includes(alertes.length + ' en cours'), '« Réessayer » : la page relit le hub, alertes revenues');

  // 12 bis. Creux pendant une fenêtre de maintenance déclarée : « (maintenance prévue) ».
  sql(`INSERT INTO base_activity_15min (slot, mountpoint, polls, up_polls)
    SELECT to_timestamp(floor(extract(epoch FROM now()) / 900) * 900), mp, 10, CASE mp WHEN 'ESS1' THEN 10 ELSE 0 END
      FROM (VALUES ('ESS1'), ('ESS2'), ('ESS3'), ('ESS4'), ('ESS5')) v(mp)
    ON CONFLICT (slot, mountpoint) DO UPDATE SET polls = EXCLUDED.polls, up_polls = EXCLUDED.up_polls`);
  const debut = new Date(Date.now() - 9 * 60e3).toISOString().replace(/\.\d+Z$/, 'Z');
  const fen = await p.evaluate(async (d) => (await fetch('/api/v1/maintenance/windows', { method: 'POST', credentials: 'same-origin', headers: { 'content-type': 'application/json' },
    body: JSON.stringify({ start: d, duration_min: 30, kind: 'autre', scope: 'deux', reason: 'essai audit accueil' }) })).status, debut);
  eq(fen, 201, 'fenêtre de maintenance déclarée par l\'API (début il y a 9 min)');
  await ouvrir();
  const q = new Date(Math.floor(Date.now() / 9e5) * 9e5);
  const couvre = Date.parse(debut) <= q.getTime();
  t = await texte(main().locator('section').first());
  ok(t.includes('Creux à ' + hm(q)), 'bande : creux au quart d\'heure en cours (1 base sur 5)');
  eq(t.includes('(maintenance prévue)'), couvre, 'bande : « (maintenance prévue) » si et seulement si une fenêtre du hub couvre le creux (' + (couvre ? 'couverte' : 'non couverte à cette minute') + ')');

  // 13. Collecte de disponibilité éteinte : état « Désactivé », aucun lien vers une page absente.
  const col = await p.evaluate(async () => (await fetch('/api/v1/collectes/disponibilite', { method: 'PUT', credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: '{"enabled":false}' })).status);
  eq(col, 200, 'collecte de disponibilité éteinte par l\'API');
  await ouvrir();
  t = await texte(main().locator('section').first());
  ok(t.includes('Désactivé : disponibilité des bases par quart d’heure') && t.includes('Disponibilité — % Désactivé'), 'disponibilité éteinte : bande et chiffre « Désactivé », sans valeur');
  const sysD = await p.evaluate(() => Vigie.faite('systeme-donnees.html'));
  for (const h of await main().locator('a.va').evaluateAll((l) => l.map((x) => x.getAttribute('href')))) {
    ok(h !== 'systeme-donnees.html' || sysD, 'lien « ' + h + ' » : sa page existe');
  }

  // 14. Coquille sur cette page : onglets (page Vigie si elle est faite, sinon l'ancienne interface),
  // alertes, compte, affichage.
  for (const [lib, h1] of [['Bases', 'Bases'], ['Rovers', 'Rovers'], ['Alertes', 'Alertes'], ['Statistiques', 'Statistiques'], ['Réseau', 'Caster'], ['Système', 'Serveur']]) {
    await ouvrir();
    const onglet = vis().locator('.tabs a', { hasText: lib });
    const page = await onglet.getAttribute('href');
    await arrivee(page, h1, `onglet « ${lib} »`, () => onglet.click());
  }
  await ouvrir();
  await arrivee('alertes.html', 'Alertes', 'bouton des alertes de l\'en-tête', () => vis().locator('.bar > div:last-child > button').nth(1).click());
  await ouvrir();
  const lgBtn = vis().locator('.bar > div:last-child > button').first();
  await lgBtn.click();
  await p.locator('#affichage:visible button[data-act="en"]').click();
  await p.waitForFunction(() => document.documentElement.lang === 'en');
  ok(/The network is broadcasting/.test(await texte(main())), 'affichage : English, la page passe en anglais');
  eq(await p.evaluate(() => localStorage.getItem('rtkc.lang')), 'en', 'affichage : langue gardée');
  await p.locator('#affichage:visible button[data-act="fr"]').click();
  await p.waitForFunction(() => document.documentElement.lang === 'fr');
  await p.keyboard.press('Escape');
  // Compte : « Mon compte » ouvre la page du compte ; « Se déconnecter » ferme vraiment la session.
  await ouvrir();
  await vis().locator('.bar > div:last-child > button').nth(2).click();
  if (await faite('compte.html')) {
    await arrivee('compte.html', '', 'panneau du compte, « Mon compte »', () => p.locator('#compte-panneau a', { hasText: 'Mon compte' }).click());
  } else {
    await p.locator('#compte-panneau a', { hasText: 'Mon compte' }).click();
    // CREUX (vigie/audit/accueil.md) sans la page Vigie compte.html : l'ancienne interface n'accepte
    // pas #/connexion à son ouverture et montre la vue d'ensemble.
    await p.waitForFunction(() => { const x = document.querySelector('#view h1'); return x && x.textContent.trim(); }, null, { timeout: 15000 });
    console.log('info  panneau du compte, « Mon compte » (' + new URL(p.url()).hash + ') : l\'ancienne interface montre « ' + (await p.locator('#view h1').first().innerText()).trim() + ' »');
  }
  await ouvrir();
  await vis().locator('.bar > div:last-child > button').nth(2).click();
  await p.locator('#compte-panneau button.x').click();
  eq(await p.locator('#compte-panneau').count(), 0, 'panneau du compte : la croix le ferme');
  eq(await p.evaluate(async () => (await fetch('/api/v1/me', { credentials: 'same-origin' })).status), 200, 'la croix ne déconnecte pas');
  await vis().locator('.bar > div:last-child > button').nth(2).click();
  const sortie = p.waitForURL(/\/vigie\/connexion\.html/);
  await p.locator('#compte-panneau button', { hasText: 'Se déconnecter' }).click();
  await sortie;
  eq(await p.evaluate(async () => (await fetch('/api/v1/me', { credentials: 'same-origin' })).status), 401, 'se déconnecter : /api/v1/me répond 401');

  await nav.close();
  eq(violations.length, 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.join(' | ') : ''));
  console.log(`audit-vigie-accueil : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
