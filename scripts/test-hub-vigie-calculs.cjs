// SPDX-License-Identifier: AGPL-3.0-or-later
// Pages « Calculs GNSS » de l'interface Vigie (/vigie/ssr.html, ginan.html), dans Chromium, contre le vrai hub C
// lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base jetable (127.0.0.1 seulement ; toute
// autre adresse est refusée). Politique de sécurité en mode bloquant : aucune violation permise. Sert
// aussi de preuve aux audits c/rtkc-hub/vigie/audit/ssr.md et ginan.md (libellés entre crochets).
//
// Données : sources SSR créées par la page et par l'API du hub. Ce qu'écrit le service gnss-ssr
// (état de chaque source, état du combiné, jours relevés) et la collecte « ssr_ecarts » (écarts par
// minute), le service Ginan (ginan_state, source « ginan ») et gnss-ppp (base_ppp_state) n'ont pas
// de route d'écriture : ces lignes sont posées par psql (127.0.0.1), comme le service
// les écrirait, et dites comme telles ; la page les relit par les routes du hub. Aucun vrai caster SSR,
// aucun Ginan : « Lire la sourcetable » interroge un faux caster local (sourcetable fixe, 127.0.0.1).
// Usage : node scripts/test-hub-vigie-calculs.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN
//         --psql CHEMIN_DE_PSQL --pg-hote H --pg-port P --pg-user U --pg-base B --jeton-agent JETON
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const net = require('net');
const { execFileSync } = require('child_process');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  for (const k of ['hub', 'mdp', 'psql', 'pg-hote', 'pg-port', 'pg-user', 'pg-base', 'jeton-agent']) {
    if (!a[k]) { console.error('usage : voir l\'en-tête du script (--' + k + ' manque)'); process.exit(2); }
  }
  if (new URL(a.hub).hostname !== '127.0.0.1' || a['pg-hote'] !== '127.0.0.1') { console.error('127.0.0.1 seulement'); process.exit(2); }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }
function ok(cond, quoi) { n++; assert(cond, quoi); console.log('ok    ' + quoi); }
// Nombre comme la page (fr) : virgule décimale.
const fr = (v, d) => v.toFixed(d).replace('.', ',');
const cm = (m) => (typeof m === 'number' ? fr(m * 100, 1) : '—');

// Faux caster SSR : répond une sourcetable fixe (deux flux SSR, un flux d'éphémérides, un flux
// d'observations), puis ferme ; garde la trace des requêtes reçues.
function fauxCaster() {
  const recues = [];
  const corps = [
    'CAS;127.0.0.1;0;ESSAI;Essai;0;FRA;0.00;0.00;0.0.0.0;0;http://127.0.0.1/',
    'STR;SSRESSA0;Essai A;RTCM 3.3;1060(5),1059(5),1265(5),1243(5);0;GPS+GAL;ESS;FRA;0.00;0.00;0;0;essai;none;B;N;3000;',
    'STR;SSRESSB0;Essai B;RTCM 3.3;1060(5),1066(5);0;GPS+GLO;ESS;FRA;0.00;0.00;0;0;essai;none;N;N;2000;',
    'STR;BCEPESS0;Éphémérides;RTCM 3.3;1019(60),1046(60);0;GPS+GAL;ESS;FRA;0.00;0.00;0;0;essai;none;N;N;500;',
    'STR;OBSESS00;Base;RTCM 3.3;1077(1),1097(1),1005(10);2;GPS+GAL;ESS;FRA;45.00;5.00;0;0;essai;none;N;N;9000;',
    'ENDSOURCETABLE', ''].join('\r\n');
  const srv = net.createServer((s) => {
    let req = '';
    s.on('data', (b) => {
      req += b.toString('latin1');
      if (req.includes('\r\n\r\n')) {
        recues.push(req.split('\r\n')[0]);
        s.end('SOURCETABLE 200 OK\r\nServer: essai\r\nContent-Type: text/plain\r\nContent-Length: ' + Buffer.byteLength(corps) + '\r\n\r\n' + corps);
      }
    });
    s.on('error', () => {});
  });
  return new Promise((res) => srv.listen(0, '127.0.0.1', () => res({ port: srv.address().port, recues, fermer: () => srv.close() })));
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const sql = (q) => execFileSync(a.psql, ['-X', '-h', a['pg-hote'], '-p', a['pg-port'], '-U', a['pg-user'], '-d', a['pg-base'], '-v', 'ON_ERROR_STOP=1', '-Atqc', q], { encoding: 'utf8' }).trim();
  const fc = await fauxCaster();
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function contexte(largeur, langue) {
    const ctx = await nav.newContext({ viewport: { width: largeur || 1440, height: 900 }, deviceScaleFactor: 1, locale: langue || 'fr-FR', timezoneId: 'Europe/Paris' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  async function page(ctx) {
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => { if (new URL(p.url()).pathname.startsWith('/vigie/')) violations.push('erreur de script : ' + e.message); });
    p.dialogues = [];
    p.reponse = true;
    p.on('dialog', (d) => { p.dialogues.push(d.message()); return p.reponse ? d.accept() : d.dismiss(); });
    return p;
  }
  async function api(p, methode, chemin, corps) {
    return p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
  }
  async function connecter(p, nom, mdp) {
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const r = await api(p, 'POST', '/api/v1/auth/login', { username: nom, password: mdp });
    ok(r.s === 200, `connexion de ${nom} par l'API (${r.s})`);
  }
  const vis = (p) => p.locator('[data-lang]:not([hidden])');
  const main = (p) => vis(p).locator('main');
  const texte = async (loc) => (await loc.innerText()).replace(/\s+/g, ' ').trim();
  async function ouvrir(p, chemin) {
    await p.goto(HUB + '/vigie/' + chemin, { waitUntil: 'networkidle' });
    await p.waitForFunction(() => { const m = document.querySelector('[data-lang]:not([hidden]) main h1'); return m && m.textContent.length > 0 && document.querySelector('[data-lang]:not([hidden]) main section.p'); });
  }
  async function message(p, motif) {
    await p.waitForFunction((src) => {
      const m = document.querySelector('[data-lang]:not([hidden]) main .msg');
      return m && new RegExp(src).test(m.textContent);
    }, motif.source, { timeout: 40000 });
    return (await main(p).locator('.msg').first().textContent()).trim();
  }
  const panneau = (p, titre) => main(p).locator('section.p:not(.plis)').filter({ has: p.locator('h2', { hasText: titre }) }).first();
  const ligne = (p, nom) => main(p).locator('.reception .bs').filter({ has: p.locator('.bt > b', { hasText:new RegExp('^'+nom+'$') }) });
  async function deplier(p,nom) {
    const row=ligne(p,nom);
    const ouvrir=row.locator('.chb');
    if(await ouvrir.getAttribute('aria-expanded')==='false') await ouvrir.click();
    const tech=row.locator('details');
    if(!await tech.evaluate(e=>e.open)) await tech.locator('summary').click();
    return row;
  }
  async function cellules(p,nom) {
    const row=await deplier(p,nom);
    const champ = sel => row.locator(sel).innerText();
    const chiffres=(await row.locator('.ecs div b').allTextContents()).map(s=>s.replace(/ cm$/,''));
    return [await champ('.bt > b'),await champ('.src-hote'),await champ('.src-mp'),await champ('.src-groupe'),
      (await champ('.bh .mp')).replace(/^poids /,''),
      (await champ('.bt')).split('\n').pop().split(/ · (?:écarts|il y a)/)[0].trim(),...chiffres];
  }
  async function ouvrirPli(p,id) {
    const pli=main(p).locator('#'+id);
    if (!await pli.evaluate(x=>x.open)) await pli.locator(':scope > summary').click();
    return pli;
  }
  async function repondre(p,oui) {
    const dialogue=main(p).locator('[role=alertdialog]');
    await dialogue.waitFor();
    const texte=await dialogue.innerText();
    await dialogue.locator(oui?'.danger':'.garder').click();
    return texte;
  }
  const sansDefilement = (p) => p.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth);
  // État écrit par gnss-ssr pour une source (colonnes de ssr_source_state).
  // Ce que la page doit écrire pour un instant (VR.moment de reseau-commun.js), en heure de Paris comme le
  // navigateur de l'essai : « 10:21 » le jour même, « hier 23:29 » la veille. L'instant est relu en base, à la
  // minute : l'essai ne dépend pas de l'heure à laquelle il tourne. Deux valeurs sont admises seulement si
  // minuit (heure de Paris) est passé dans les deux dernières minutes, entre l'affichage et ce contrôle.
  const PARIS = new Intl.DateTimeFormat('fr-FR', { timeZone: 'Europe/Paris', year: 'numeric', month: '2-digit', day: '2-digit', hour: '2-digit', minute: '2-digit', hourCycle: 'h23' });
  const champs = (d) => Object.fromEntries(PARIS.formatToParts(d).map((x) => [x.type, x.value]));
  const jourParis = (d) => { const c = champs(d); return Date.UTC(Number(c.year), Number(c.month) - 1, Number(c.day)); };
  function momentsAttendus(requete, lg) {
    const d = new Date(sql(`SELECT to_char((${requete}) AT TIME ZONE 'UTC', 'YYYY-MM-DD"T"HH24:MI:SS"Z"')`));
    if (isNaN(d.getTime())) { throw new Error('instant illisible en base : ' + requete); }
    const c = champs(d), hm = c.hour + ':' + c.minute;
    return [...new Set([Date.now(), Date.now() - 120000].map((ref) => {
      const j = Math.round((jourParis(new Date(ref)) - jourParis(d)) / 864e5);
      if (j !== 0 && j !== 1) { throw new Error('instant posé par l\'essai ni du jour ni de la veille : ' + d.toISOString()); }
      return (j === 1 ? (lg === 'en' ? 'yesterday ' : 'hier ') : '') + hm;
    }))];
  }
  const contientUn = (texte, avant, moments, apres) => moments.some((m) => texte.includes(avant + m + apres));
  function etat(id, status, extra) {
    const x = Object.assign({ last_rx_at: "now() - interval '2 s'", bytes: 123456, messages: 4321, n_sats: 40, n_orbit: 40, n_clock: 40, n_code_bias: 38, n_phase_bias: 36, n_eph: 0,
      age_orbit_s: 3, age_clock_s: 2, provider_id: 'NULL', solution_id: 'NULL', auth_present: 'NULL', clock_offset: 'NULL', rms: 'NULL', n_used: 'NULL', n_rejected: 'NULL', active: 'true',
      since: "now() - interval '3 h'" }, extra || {});
    const k = Object.keys(x);
    sql(`INSERT INTO ssr_source_state (source_id, status, updated_at, ${k.join(', ')}) VALUES (${id}, '${status}', now(), ${k.map((c) => x[c]).join(', ')})
      ON CONFLICT (source_id) DO UPDATE SET status = EXCLUDED.status, updated_at = now(), ${k.map((c) => c + ' = EXCLUDED.' + c).join(', ')}`);
  }

  try {
    let ctx = await contexte();
    let p = await page(ctx);
    await connecter(p, 'admin', a.mdp);

    // 1. Hub sans source ni état : combinaison désactivée, liste vide, relevé éteint.
    await ouvrir(p, 'ssr.html');
    let t = await texte(main(p).locator('.neuf'));
    const vide = (await api(p, 'GET', '/api/v1/ssr')).j;
    eq(vide.config.enabled,false,'aucune combinaison demandée');
    eq(vide.config.output_mountpoint,'SSR00HUB0','nom initial du flux');
    eq(vide.sources,[],'aucune source à mêler');
    ok(t.includes('Aucune source SSR') && t.includes('éphémérides'),'liste vide et marche à suivre');
    const courbe = p.locator('#ssr-ecarts');
    await courbe.locator('summary').click();
    ok(/Relevé des écarts éteint/.test(await texte(courbe)),'collecte éteinte');
    eq(await courbe.locator('a[href="systeme-donnees.html"]').count(),1,'lien de collecte');
    eq(await main(p).locator('.r2 a[aria-current="page"]').textContent(),'Sources SSR','onglet actif');
    eq(await main(p).locator('.r2 a').evaluateAll(l=>l.map(a=>a.getAttribute('href'))),
      ['positions.html','ssr.html','ginan.html'],'positions, sources et Ginan');

    // 2. Ajout d'une source par la page (formulaire de la partie ajoutée), avec ses refus.
    await p.click('#ssr-ajouter');
    ok(await p.evaluate(() => document.activeElement && document.activeElement.id === 'ssr-f-genre'), '[« Ajouter une source »] le formulaire s\'ouvre, curseur sur le genre');
    eq(await p.locator('#ssr-form input:visible, #ssr-form select:visible').count(),7,'[source] sept champs usuels');
    await p.fill('#ssr-f-mp','SSRESSA0');
    eq(await p.inputValue('#ssr-f-nom'),'SSRESSA0','[source] le nom suit le point de montage');
    await p.click('#ssr-f-avance summary');
    await p.fill('#ssr-f-nom', 'ESSAI-A');
    await p.fill('#ssr-f-mp', 'SSRESSA0');
    await p.fill('#ssr-f-hote', '127.0.0.1');
    await p.fill('#ssr-f-port', '70000');
    await p.click('#ssr-f-ok');
    ok(/Port invalide/.test(await message(p, /Port/)), '[formulaire : refus] port hors de 1 à 65535');
    await p.fill('#ssr-f-port', String(fc.port));
    await p.fill('#ssr-f-env', 'MAUVAISE');
    await p.click('#ssr-f-ok');
    ok(/SSR_AUTH_/.test(await message(p, /variable/)), '[formulaire : refus] variable d\'identifiants hors « SSR_AUTH_… »');
    await p.fill('#ssr-f-env', '');
    await p.fill('#ssr-f-hote', '');
    await p.check('#ssr-f-tls');
    await p.click('#ssr-f-ok');
    ok(/TLS : seulement/.test(await message(p, /TLS/)), '[formulaire : refus] TLS sans hôte');
    await p.fill('#ssr-f-hote', '127.0.0.1');
    await p.uncheck('#ssr-f-tls');
    // Sourcetable : le faux caster local répond ; le hub la lit et la classe.
    await p.click('#ssr-f-st');
    await p.locator('#ssr-st tbody tr').first().waitFor({ timeout: 40000 });
    ok(fc.recues.length === 1 && /^GET \/ HTTP\/1\.[01]$/.test(fc.recues[0]), '[« Lire la sourcetable »] le faux caster a reçu « GET / » (' + fc.recues.join(' | ') + ')');
    t = await texte(p.locator('#ssr-st'));
    ok(t.startsWith('2 flux sur 4 dans la sourcetable de 127.0.0.1:' + fc.port), '[« Lire la sourcetable »] 2 flux SSR sur 4 (' + t.slice(0, 80) + ')');
    eq(await p.locator('#ssr-st tbody tr td:first-child').allTextContents(), ['SSRESSA0', 'SSRESSB0'], '[« Lire la sourcetable »] flux SSR de la sourcetable, triés');
    ok(/identifiants/.test(await texte(p.locator('#ssr-st tbody tr').first())) && /libre/.test(await texte(p.locator('#ssr-st tbody tr').nth(1))), '[« Lire la sourcetable »] accès : identifiants (B) / libre (N)');
    await p.locator('#ssr-st button[data-mp="SSRESSB0"]').click();
    ok(/« SSRESSB0 » choisi/.test(await message(p, /choisi/)), '[« Choisir »] message');
    eq(await p.inputValue('#ssr-f-mp'), 'SSRESSB0', '[« Choisir »] le point de montage passe dans le formulaire');
    eq(await p.inputValue('#ssr-f-nom'), 'ESSAI-A', '[brouillon] le nom saisi est gardé');
    await p.fill('#ssr-f-mp', 'SSRESSA0');
    await p.fill('#ssr-f-groupe', 'principal');
    await p.fill('#ssr-f-user', 'essai-a');
    await p.fill('#ssr-f-mdp', 'MotDePasseSourceFactice-1');
    eq(await p.inputValue('#ssr-f-poids'),'0','une source neuve reste observatrice');
    await p.fill('#ssr-f-poids','1');
    await p.fill('#ssr-f-notes', 'fournisseur d\'essai');
    await p.click('#ssr-f-ok');
    ok(/comptera dans les corrections/.test(await repondre(p,true)),'poids positif confirmé');
    ok(/Source « ESSAI-A » ajoutée/.test(await message(p, /ajoutée/)), '[« Ajouter la source »] message du hub');
    let ssr = (await api(p, 'GET', '/api/v1/ssr')).j;
    const A = ssr.sources.find((x) => x.name === 'ESSAI-A');
    ok(A && A.host === '127.0.0.1' && A.port === fc.port && A.mountpoint === 'SSRESSA0' && A.username === 'essai-a' && A.has_password === true && A.failover_group === 'principal' &&
      A.weight === 1 && A.enabled === true && A.tls === false && A.notes === 'fournisseur d\'essai', '[« Ajouter la source »] la source est dans le hub, mot de passe gardé (jamais relu)');
    ok(!JSON.stringify(ssr).includes('MotDePasseSourceFactice-1'), '[mot de passe] jamais renvoyé par le hub');
    // Sourcetable d'un caster qui ne répond pas : erreur du hub, dite.
    const libre = await new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const q = s.address().port; s.close(() => res(q)); }); });
    await p.click('#ssr-ajouter');
    await p.fill('#ssr-f-hote', '127.0.0.1');
    await p.fill('#ssr-f-port', String(libre));
    await p.click('#ssr-f-st');
    ok(/Échec : .*127\.0\.0\.1/.test(await message(p, /Échec/)), '[« Lire la sourcetable » : caster muet] l\'erreur du hub est affichée');
    await p.click('#ssr-ajouter');

    // 3. Autres sources par l'API ; compte réservé refusé (SSR_RESERVED_ACCOUNTS du hub d'essai).
    let r = await api(p, 'POST', '/api/v1/ssr/sources', { name: 'ESSAI-RESERVE', kind: 'ssr', host: '127.0.0.1', port: fc.port, mountpoint: 'SSRESSB0', username: 'partage', password: 'x' });
    ok(r.s === 400 && /réservé/.test(r.j && r.j.error && (r.j.error.message || r.j.error)), '[compte réservé] le hub refuse de créer une source sur un compte réservé (' + r.s + ')');
    await p.click('#ssr-f-avance summary');
    await p.fill('#ssr-f-nom', 'ESSAI-RESERVE');
    await p.fill('#ssr-f-mp', 'SSRESSB0');
    await p.fill('#ssr-f-user', 'partage');
    await p.click('#ssr-f-ok');
    ok(/Échec : .*réservé/.test(await message(p, /Échec/)), '[compte réservé] la page dit le refus du hub');
    await p.click('#ssr-ajouter');
    const cree = async (corps) => { const x = await api(p, 'POST', '/api/v1/ssr/sources', corps); ok(x.s === 201 || x.s === 200, `source ${corps.name} créée (${x.s})`); return x.j.id; };
    const B = await cree({ name: 'ESSAI-B', kind: 'ssr', host: '127.0.0.1', port: fc.port, mountpoint: 'SSRESSB0', auth_env: 'SSR_AUTH_ESSAI_B', failover_group: 'principal', priority: 2, tls: false });
    const O = await cree({ name: 'ESSAI-OBS', kind: 'ssr', mountpoint: 'SSRLOCAL0', weight: 0 });
    const E = await cree({ name: 'ESSAI-EPH', kind: 'eph', mountpoint: 'BCEPESS0', host: '127.0.0.1', port: fc.port, tls: false });
    const R = await cree({ name: 'ESSAI-COUPEE', kind: 'ssr', host: '127.0.0.1', port: fc.port, mountpoint: 'SSRESSC0', username: 'essai-c', password: 'y', tls: false });
    r = await api(p, 'PATCH', '/api/v1/ssr', { enabled: true, output_mountpoint: 'SSRESSAI0' });
    ok(r.s === 200, '[combinaison] allumée sur SSRESSAI0 (jamais le flux réel)');

    // 4. Ce qu'écrit gnss-ssr (aucune route) : états, combiné, jours relevés ; écarts par minute.
    etat(A.id, 'up', { detail: "'flux reçu, 40 satellites'", crs_announced: "'ITRF2014'", crs_check: "'different'", n_eph: 3, provider_id: 7, solution_id: 1, clock_offset: `'[{"m":0.012,"sys":"Gps"},{"m":-0.034,"sys":"Galileo"}]'`, rms: "'[0.011,0.021,0.017,0.009]'", n_used: 48, n_rejected: 2 });
    etat(B, 'up', { active: 'false', auth_present: 'false' });
    etat(O, 'up', { rms: "'[0.018,0.03,0.025,0.02]'", n_used: 44, n_rejected: 0 });
    etat(E, 'up', { n_sats: 0, n_orbit: 0, n_clock: 0, n_code_bias: 0, n_phase_bias: 0, n_eph: 61 });
    etat(R, 'reserved', { since: "now() - interval '47 min'" });
    sql(`UPDATE ssr_state SET status = 'publishing', updated_at = now(), since = now() - interval '2 h', last_combined_at = now() - interval '4 s', n_sats = 41, n_providers = 2, n_eph = 61,
      spread_orbit_m = 0.021, spread_clock_m = 0.017, messages_sent = 9000, bytes_sent = 4500000, iod_ssr = 3 WHERE id = 1`);
    // Observateur : 3 jours UTC bons d'affilée, le jour en cours trop court (ne casse pas la série).
    sql(`INSERT INTO ssr_source_daily (source_id, day, samples, ok_samples, rms_sum, rms_max) VALUES
      (${O}, (now() AT TIME ZONE 'UTC')::date, 100, 100, '{1.8,3,2.5,2}', '{0.03,0.05,0.04,0.03}'),
      (${O}, (now() AT TIME ZONE 'UTC')::date - 1, 1000, 990, '{18,30,25,20}', '{0.03,0.05,0.04,0.03}'),
      (${O}, (now() AT TIME ZONE 'UTC')::date - 2, 1000, 950, '{18,30,25,20}', '{0.03,0.05,0.04,0.03}'),
      (${O}, (now() AT TIME ZONE 'UTC')::date - 3, 1000, 920, '{18,30,25,20}', '{0.03,0.05,0.04,0.03}'),
      (${O}, (now() AT TIME ZONE 'UTC')::date - 4, 1000, 500, '{40,80,60,50}', '{0.1,0.2,0.1,0.1}'),
      (${A.id}, (now() AT TIME ZONE 'UTC')::date, 100, 100, '{1.1,2.1,1.7,0.9}', '{0.02,0.03,0.03,0.02}')`);
    await ouvrir(p, 'ssr.html');
    const sortie = main(p).locator('.moy.k-ssr');
    t = await texte(sortie);
    ok(t.includes('Combinaison publiée'), '[état du combiné] publication observée (' + t + ')');
    ok(t.includes('Flux combiné · SSRESSAI0'), '[flux publié] = config.output_mountpoint');
    const poids = await main(p).locator('.reception .bs').evaluateAll(l => l.map(row =>
      [row.querySelector('.bt b').textContent,row.querySelector('.bh .mp').textContent, row.querySelector('input').checked]));
    const fluxSSR = poids.filter(([nom]) => nom !== 'ESSAI-EPH');
    eq(fluxSSR.length,4,'quatre sources SSR');
    eq(fluxSSR.filter(([,poids,active]) => active && poids === 'poids 1').map(([nom]) => nom).sort(),
      ['ESSAI-A','ESSAI-B','ESSAI-COUPEE'],'trois sources SSR activées de poids positif');
    eq(fluxSSR.filter(([,poids,active]) => active && poids === 'poids 0').map(([nom]) => nom),['ESSAI-OBS'],'un observateur de poids nul');
    ok(/\b\d s\b/.test(t), '[âge] secondes depuis last_combined_at');
    eq(await sortie.locator('.qui li b').allTextContents(),['0','0'],'aucune base PPP et aucun rover');
    await ouvrirPli(p,'ssr-ecarts');
    // Courbe et colonnes d'écarts sans relevé par minute : moyenne du jour UTC.
    ok(/Relevé des écarts éteint/.test(await texte(p.locator('#ssr-ecarts'))), '[courbe] collecte éteinte : rien d\'inventé');
    let cells = await cellules(p, 'ESSAI-A');
    eq(cells.slice(6), ['1,1', '2,1', '1,7', '0,9'], '[écarts : moyenne du jour] ESSAI-A = rms_sum / samples du jour (cm)');
    ok(/moyenne du jour UTC \(le relevé par minute est éteint\)/.test(await texte(ligne(p, 'ESSAI-A'))), '[écarts : note] dit d\'où viennent les chiffres');

    // Collecte « ssr_ecarts » allumée, écarts par minute posés comme la collecte les écrit.
    r = await api(p, 'PUT', '/api/v1/collectes/ssr_ecarts', { enabled: true });
    ok(r.s === 200, '[collecte ssr_ecarts] allumée par l\'API du hub (' + r.s + ')');
    sql(`INSERT INTO ssr_deviation (minute, source_id, radial, along, cross_track, clock)
      SELECT date_trunc('minute', now()) - make_interval(mins => g), s, CASE s WHEN ${A.id} THEN 0.012 ELSE 0.03 END, CASE s WHEN ${A.id} THEN 0.024 + g * 0.0001 ELSE 0.05 END,
             CASE s WHEN ${A.id} THEN 0.019 ELSE 0.04 END, CASE s WHEN ${A.id} THEN 0.011 ELSE 0.02 END
        FROM generate_series(1, 180) g, (VALUES (${A.id}), (${O})) v(s)`);
    await ouvrir(p, 'ssr.html');
    const hist = (await api(p, 'GET', '/api/v1/ssr/history?hours=24')).j;
    ok(hist.enabled === true && hist.sources.length === 2, '[historique] le hub rend 2 sources sur 24 h');
    const moy = (sid) => {
      const h = hist.sources.find((s) => s.source_id === sid), lim = Date.now() - 3600000, som = [0, 0, 0, 0];
      let k = 0;
      h.points.forEach((q) => { if (new Date(q.at).getTime() >= lim && q.n) { ['radial', 'along', 'cross', 'clock'].forEach((c, i) => { som[i] += q[c] * q.n; }); k += q.n; } });
      return som.map((v) => cm(v / k));
    };
    cells = await cellules(p, 'ESSAI-A');
    eq(cells.slice(6), moy(A.id), '[écarts : dernière heure] ESSAI-A = moyenne pondérée de /ssr/history sur la dernière heure');
    eq(cells.slice(0, 6), ['ESSAI-A', '127.0.0.1:' + fc.port, 'SSRESSA0', 'principal · 1', '1', 'mêlée'], '[tableau] ESSAI-A : caster, point de montage, groupe · priorité, poids, « mêlée »');
    eq((await cellules(p, 'ESSAI-B')).slice(3, 10), ['principal · 2', '1', 'secours en attente', '—', '—', '—', '—'], '[tableau] ESSAI-B : secours en attente (active = false), écarts inconnus « — »');
    eq((await cellules(p, 'ESSAI-OBS')).slice(1, 6), ['hub local', 'SSRLOCAL0', '#' + O + ' · 1', '0', 'observateur · 3 j d’écarts faibles'],
      '[tableau] ESSAI-OBS : hub local, groupe par défaut « #id », observateur et sa série de 3 jours');
    eq((await cellules(p, 'ESSAI-EPH')).slice(3, 6), ['—', '1', 'éphémérides'], '[tableau] ESSAI-EPH : éphémérides');
    eq((await cellules(p, 'ESSAI-COUPEE'))[5], 'coupée · compte réservé', '[tableau] ESSAI-COUPEE : état « reserved » écrit par le service');
    ok(/moyenne de la dernière heure/.test(await texte(ligne(p, 'ESSAI-A'))), '[écarts : note] relevé par minute');
    const g = await ouvrirPli(p,'ssr-ecarts');
    eq(await g.locator('svg[role="img"] path[fill="none"]').count(), 2, '[courbe] une courbe par source relevée (2)');
    ok(/ESSAI-A/.test(await texte(g)) && /ESSAI-OBS/.test(await texte(g)) && /moyenne par pas de/.test(await texte(g)), '[courbe] légende (noms du hub) et pas de moyenne du hub');
    const haut = Number((await g.locator('div[style*="flex-direction:column"] > span').first().textContent()).trim());
    const maxAlong = Math.max(...hist.sources.flatMap((s) => s.points.map((q) => Math.abs(q.along) * 100)));
    eq(haut, Math.max(2, Math.ceil(maxAlong / 2) * 2), '[courbe] échelle = plus grand écart tangentiel relevé, arrondi à 2 cm');

    // 5. Panneau « Compte réservé » : la source coupée par le service.
    await ouvrirPli(p,'ssr-comptes');
    const c5 = main(p).locator('#ssr-comptes section');
    t = await texte(c5);
    const m5 = momentsAttendus(`SELECT since FROM ssr_source_state WHERE source_id = ${R}`, 'fr');
    ok(t.startsWith('Compte réservé : ESSAI-COUPEE') && m5.some((m) => new RegExp('depuis ' + m + '(?![\\d:])').test(t)), '[comptes : réservé] titre et « depuis » = état reserved et son since (' + t.slice(0, 60) + ')');
    await p.click('#ssr-autre-compte');
    ok(await p.evaluate(() => document.activeElement && document.activeElement.id === 'ssr-f-user'), '[« Saisir un autre compte »] formulaire de la source, sur l\'identifiant');
    ok(/Modifier la source « ESSAI-COUPEE »/.test(await texte(p.locator('#ssr-form'))) && await p.inputValue('#ssr-f-user') === 'essai-c', '[« Saisir un autre compte »] la source est chargée');
    eq(await p.getAttribute('#ssr-f-mdp', 'placeholder'), '(inchangé)', '[mot de passe] « (inchangé) » : jamais réaffiché');
    await p.fill('#ssr-f-user', 'essai-c2');
    await p.click('#ssr-f-ok');
    await message(p, /Source modifiée/);
    ssr = (await api(p, 'GET', '/api/v1/ssr')).j;
    let x = ssr.sources.find((y) => y.id === R);
    ok(x.username === 'essai-c2' && x.has_password === true, '[« Enregistrer »] nouvel identifiant dans le hub, mot de passe gardé (champ vide = inchangé)');
    await ouvrirPli(p,'ssr-comptes');
    await p.click('#ssr-desactiver');
    await repondre(p,true);
    await message(p, /Source désactivée/);
    ok((await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === R).enabled === false, '[« Désactiver la source »] enabled = false dans le hub');
    await ouvrirPli(p,'ssr-comptes');
    t = await texte(c5);
    ok(t.startsWith('Comptes des sources aucun compte réservé') && /Identifiants absents/.test(t) && /ESSAI-B/.test(t), '[comptes : aucun réservé] constat, et la variable absente de ESSAI-B (auth_present = false)');

    // 6. Détail des sources (partie ajoutée) et ses boutons.
    t = await texte(await deplier(p, 'ESSAI-A'));
    ok(t.includes('essai-a · mot de passe enregistré') && t.includes('4 321 messages') && t.includes('40 satellites · orbites 40 · horloges 40 · biais code 38 · phase 36') &&
      t.includes('fournisseur 7 · solution 1') && t.includes('Gps +0,012 m · Galileo -0,034 m') && t.includes('RMS R 1,1 · A 2,1 · C 1,7 · horloge 0,9 cm') && t.includes('48 satellites utilisés, 2 rejetés'),
    '[détail] ESSAI-A : identifiants, reçu, contenu, fournisseur, décalages, RMS, satellites (état du service) (' + t.slice(0, 120) + ')');
    ok((await texte(await deplier(p, 'ESSAI-B'))).includes('variable SSR_AUTH_ESSAI_B absente'), '[détail] ESSAI-B : variable d\'identifiants absente');
    t = await texte(await deplier(p, 'ESSAI-A'));
    ok(t.includes('flux reçu, 40 satellites') && t.includes('phase 36 · éph. 3') && t.includes('repère annoncé ITRF2014 · différent : le hub suppose IGS20 (ITRF2020)'),
      '[détail] ESSAI-A : détail de l\'état, éphémérides, repère annoncé et son contrôle (ancien écran)');
    t = await texte(await deplier(p, 'ESSAI-OBS'));
    ok(t.includes('3 jour(s) d’écarts faibles d’affilée · 3 sur 5 jour(s) relevé(s) · prête à mêler'), '[détail] ESSAI-OBS : série de jours et « prête à mêler » (' + t.slice(-120) + ')');
    ok(t.includes('RMS R 1,8 · A 3,0 · C 2,5 · horloge 2,0 cm') && t.includes('écarts faibles'), '[détail] ESSAI-OBS : RMS courant sous les seuils (5 / 10 / 10 / 10 cm) : « écarts faibles »');
    eq((await texte(await deplier(p, 'ESSAI-EPH'))).includes('61 éphémérides'), true, '[détail] ESSAI-EPH : éphémérides reçues');
    // Âges par constellation (GET /api/v1/ssr/ages, propre au hub C ; critère D4 de docs/hub-c/ssr-observe-criteres.md).
    // Éteint par défaut : seul l'âge le plus récent, nommé comme tel, avec la mise en garde.
    t = await texte(await deplier(p, 'ESSAI-A'));
    ok(t.includes('âge de la correction la plus récente : orbite 3 s · horloge 2 s') && !t.includes('exploitables'), '[âges] éteint : âge de la correction la plus récente seulement (' + t.slice(0, 80) + ')');
    ok(/Âges par constellation : éteints .*peut cacher des satellites périmés/.test(await texte(await ouvrirPli(p,'ssr-ages'))), '[âges] éteint : la note le dit');
    await p.click('#ssr-ages-basculer');
    await message(p, /Âges par constellation allumés/);
    ok((await api(p, 'GET', '/api/v1/ssr/ages/settings')).j.enabled === true, '[« Allumer les âges par constellation »] réglage allumé dans le hub');
    const AGES_A = { thresholds: { orbit_s: 120, clock_s: 60 }, total: { satellites: 18, usable: 14, orbit: { n: 18, median_s: 1.5, p95_s: 101.2, max_s: 101.2 }, clock: { n: 18, median_s: 1.2, p95_s: 81.2, max_s: 81.2 } },
      constellations: { G: { satellites: 12, usable: 8, orbit: { n: 12, median_s: 1.5, p95_s: 101.2, max_s: 101.2 }, clock: { n: 12, median_s: 1.2, p95_s: 81.2, max_s: 81.2 } },
        E: { satellites: 6, usable: 6, orbit: { n: 6, median_s: 1.5, p95_s: 1.5, max_s: 1.5 }, clock: { n: 6, median_s: 1.2, p95_s: 1.2, max_s: 1.2 } } } };
    sql(`INSERT INTO ssr_source_ages (source_id, ages, updated_at) VALUES (${A.id}, '${JSON.stringify(AGES_A)}', now())`);
    await ouvrir(p, 'ssr.html');
    t = await texte(await deplier(p, 'ESSAI-A'));
    ok(t.includes('satellites exploitables 14 sur 18') && t.includes('G 8/12 · horloge méd. 1,2 s · p95 81,2 s · max 81,2 s') &&
      t.includes('E 6/6 · horloge méd. 1,2 s · p95 1,2 s · max 1,2 s') && t.indexOf('G 8/12') < t.indexOf('E 6/6') && t.includes('exploitable : orbite ≤ 120 s et horloge ≤ 60 s') && t.includes('âge de la correction la plus récente'),
    '[âges] allumé : 14 sur 18, G 8 sur 12 avec médiane, p95 et max, seuils, et l\'âge le plus récent garde son nom, GPS avant Galileo (' + t.slice(0, 160) + ')');
    ok((await texte(await deplier(p, 'ESSAI-B'))).includes('pas encore relevés'), '[âges] source sans relevé : « pas encore relevés »');
    ok(/Âges par constellation : allumés/.test(await texte(await ouvrirPli(p,'ssr-ages'))), '[âges] allumé : la note le dit');
    // Mêler : refus de confirmation, puis accord.
    await (await deplier(p, 'ESSAI-OBS')).locator('button[data-ssr="meler"]').click();
    ok(/Mêler la source « ESSAI-OBS »/.test(await repondre(p,false)), '[« Mêler »] confirmation demandée');
    ok((await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === O).weight === 0, '[« Mêler » refusé] poids inchangé');
    await (await deplier(p, 'ESSAI-OBS')).locator('button[data-ssr="meler"]').click();
    await repondre(p,true);
    await message(p, /mêlée à la combinaison/);
    ok((await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === O).weight === 1, '[« Mêler »] poids 1 dans le hub');
    await (await deplier(p, 'ESSAI-B')).locator('button[data-ssr="activer"]').click();
    await repondre(p,true);
    await message(p, /Source désactivée/);
    ok((await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === B).enabled === false, '[« Désactiver » du détail] enabled = false');
    // Son poids est déjà réglé : l'activer la mêle au flux publié. Sans 3 jours bons, la page refuse et dit
    // comment les obtenir ; avec, elle demande l'accord.
    await (await deplier(p, 'ESSAI-B')).locator('button[data-ssr="activer"]').click();
    await message(p, /jours? manquants?.*poids à 0/);
    ok((await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === B).enabled === false, '[« Activer » sans 3 jours bons] reste désactivée');
    sql(`DELETE FROM ssr_source_daily WHERE source_id = ${B}`);
    sql(`INSERT INTO ssr_source_daily (source_id, day, samples, ok_samples, rms_sum, rms_max)
         SELECT ${B}, day, samples, ok_samples, rms_sum, rms_max FROM ssr_source_daily WHERE source_id = ${O}`);
    await ouvrir(p, 'ssr.html');
    await (await deplier(p, 'ESSAI-B')).locator('button[data-ssr="activer"]').click();
    await repondre(p,true);
    await message(p, /Source activée/);
    ok((await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === B).enabled === true, '[« Activer »] enabled = true');
    await (await deplier(p, 'ESSAI-B')).locator('button[data-ssr="modifier"]').click();
    await p.click('#ssr-f-avance summary');
    eq(await p.inputValue('#ssr-f-env'), 'SSR_AUTH_ESSAI_B', '[« Modifier »] la source est chargée');
    await p.fill('#ssr-f-poids', '0.5');
    await p.fill('#ssr-f-prio', '3');
    await p.click('#ssr-f-ok');
    await message(p, /Source modifiée/);
    x = (await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === B);
    ok(x.weight === 0.5 && x.priority === 3, '[« Modifier » puis « Enregistrer »] poids et priorité dans le hub');
    eq(Number((await cellules(p, 'ESSAI-B'))[4].replace(',','.')), 0.5, '[tableau] poids décimal affiché');
    await (await deplier(p, 'ESSAI-EPH')).locator('button[data-ssr="modifier"]').click();
    await p.click('#ssr-f-annuler');
    eq(await p.locator('#ssr-form').count(),0,'[Annuler] ferme le formulaire de modification');
    await p.click('#ssr-ajouter');
    ok(/Ajouter une source/.test(await texte(p.locator('#ssr-form h2'))), '[« Annuler »] retour au formulaire d\'ajout');
    await (await deplier(p, 'ESSAI-EPH')).locator('button[data-ssr="supprimer"]').click();
    ok(/Supprimer la source « ESSAI-EPH »/.test(await repondre(p,false)) && (await api(p, 'GET', '/api/v1/ssr')).j.sources.some((y) => y.id === E), '[« Supprimer » refusé] la source reste');
    await (await deplier(p, 'ESSAI-EPH')).locator('button[data-ssr="supprimer"]').click();
    await repondre(p,true);
    await message(p, /Source supprimée/);
    ok(!(await api(p, 'GET', '/api/v1/ssr')).j.sources.some((y) => y.id === E), '[« Supprimer »] la source n\'est plus dans le hub');
    // « Lire une sourcetable »  : champ et action dans le formulaire.
    await p.click('#ssr-ajouter');
    ok(await p.locator('#ssr-f-hote').isVisible() && await p.locator('#ssr-f-st').isEnabled(), '[« Lire une sourcetable »] champ hôte et bouton disponibles');
    // État ancien du service : dit.
    sql(`UPDATE ssr_source_state SET updated_at = now() - interval '10 min' WHERE source_id = ${A.id}`);
    await ouvrir(p, 'ssr.html');
    eq((await cellules(p, 'ESSAI-A'))[5], 'état ancien', '[état ancien] état de plus de 5 min : « état ancien »');
    sql(`UPDATE ssr_state SET updated_at = now() - interval '10 min' WHERE id = 1`);
    await ouvrir(p, 'ssr.html');
    ok(/État du combiné ancien/.test(await texte(sortie)), '[état ancien] combiné : « État du combiné ancien »');
    sql(`UPDATE ssr_state SET updated_at = now() WHERE id = 1; UPDATE ssr_source_state SET updated_at = now()`);

    // ==================== Ginan, SSR régional (ginan.html) ====================
    // Bases du hub (API) : GIN1 à GIN3 données à Ginan, GIN4 interrupteur coupé.
    for (const [mp, on] of [['GIN1', true], ['GIN2', true], ['GIN3', true], ['GIN4', false]]) {
      r = await api(p, 'POST', '/api/v1/bases', { mountpoint: mp, lat: 45.1, lon: 5.7 });
      ok(r.s === 200 || r.s === 201, `base ${mp} créée (${r.s})`);
      if (on) { r = await api(p, 'PATCH', '/api/v1/bases/' + mp, { ginan_enabled: true }); ok(r.s === 200, `base ${mp} donnée à Ginan (${r.s})`); }
    }
    const nBases = (await api(p, 'GET', '/api/v1/bases?limit=2000')).j.items.filter((b) => b.state !== 'archived').length;
    eq(nBases, 4, '[ginan] 4 bases hors archives dans le hub');
    await ouvrir(p, 'ginan.html');
    const etatG = () => texte(main(p).locator('#gn-etat'));
    t = await etatG();
    eq(await p.isChecked('#gn-en'),false,'[ginan] interrupteur éteint');
    eq(await p.locator('#gn-etat .ch4 b').allTextContents(),['Programme','Réglages écrits','Bases données','Flux'],'[ginan] étapes de la publication');
    ok(t.includes('Non reçu') && t.includes('GINAN0') && t.includes('0 sur 4') && (await main(p).innerText()).includes('Rien n’est publié sur GINAN0'),
      '[ginan : bandeau] éteint, rien de publié, 0 sur 4 (' + t + ')');
    const installation = await ouvrirPli(p,'gn-install');
    t = await texte(installation);
    ok(/Avant d’allumer\. Ginan, un programme à part, demande un serveur de 16 Go de mémoire \(mémoire de celui-ci inconnue\)\./.test(t), '[ginan : éteint] avant d\'allumer : une phrase, mémoire nécessaire et mémoire de ce serveur');
    {
      const pas = p.locator('[data-lang]:not([hidden]) #gn-installer');
      ok(await pas.evaluate((e) => !e.open) && await pas.locator('summary').textContent() === 'Comment l’installer' && !await pas.locator('ol').isVisible(), '[ginan : installer] pas à pas replié');
      await pas.locator('summary').click();
      ok(await pas.locator('ol').isVisible() && await pas.locator('li').count() === 3, '[ginan : installer] déplié : trois étapes');
      await p.waitForResponse((r) => /\/api\/v1\/ssr$/.test(r.url()), { timeout: 40000 });
      await p.waitForTimeout(300);
      ok(await pas.evaluate((e) => e.open), '[ginan : installer] reste déplié à la relecture suivante');
    }
    t = await texte(installation); // volet déplié : le pas à pas et les limites se lisent aussi
    // Ce qu'il faut prévoir est dit, avec les limites réelles de docker-compose.yml.
    const compose = require('fs').readFileSync(require('path').join(__dirname, '..', 'docker-compose.yml'), 'utf8');
    const memG = /GINAN_MEMORY:-(\d+)g/.exec(compose), cpuG = /GINAN_CPUS:-(\d+)/.exec(compose);
    const memM = /\n  ginan-mongo:\n[\s\S]*?mem_limit: "?(\d+)g/.exec(compose);
    ok(memG && cpuG && memM && t.includes(`jusqu’à ${memG[1]} Go de mémoire et ${cpuG[1]} cœurs`) && t.includes(`sa base de données ${memM[1]} Go de plus`) && /La place disque n’a pas été mesurée/.test(t),
      '[ginan : éteint] mémoire et cœurs = limites de docker-compose.yml, place disque dite non mesurée');
    ok(/Programme À vérifier Relevé absent/.test(await etatG()), '[ginan : éteint] programme : inconnu sans relevé du serveur');
    // La marche à suivre dite est celle qui agit : profil « ginan » de docker-compose.yml. L'installateur,
    // lui, ne lit --ginan qu'avec --vps : la page et les manuels ne le conseillent jamais seul.
    {
      const lireF = (f) => require('fs').readFileSync(require('path').join(__dirname, '..', f), 'utf8');
      const service = (nom) => new RegExp('\\n  ' + nom + ':\\n([\\s\\S]*?)(?=\\n  [a-z-]+:\\n|\\n[a-z])').exec(compose)[1];
      ok(['ginan', 'ginan-mongo'].every((s) => /profiles: \[ginan\]/.test(service(s))) && /ginan-mongo:/.test(service('ginan')), '[ginan : installer] docker-compose.yml : le profil « ginan » démarre Ginan et sa base');
      const inst = lireF('deploy/install.sh').split('\n');
      const debut = inst.findIndex((l, i) => l === 'if [ "$VPS" = 1 ]; then' && /PARE_FEU_SSH_PARTOUT/.test(inst.slice(i, i + 6).join(' ')));
      const fin = inst.findIndex((l, i) => i > debut && l === 'fi');
      const agit = inst.map((l, i) => [l, i]).filter(([l]) => /"\$GINAN" = 1/.test(l) && !/"\$VPS" = 1/.test(l) && !/^if \[ "\$VPS" = 0 \]/.test(l) && !/say "Mode/.test(l)).map(([, i]) => i);
      const seulVps = debut > 0 && agit.length > 0 && agit.every((i) => i > debut && i < fin);
      ok(seulVps, '[ginan : installer] install.sh : --ginan n\'agit que dans la partie --vps (lignes ' + agit.map((i) => i + 1) + ')');
      const seul = inst.findIndex((l) => l === 'if [ "$VPS" = 0 ] && [ "$GINAN" = 1 ]; then');
      ok(seul > 0 && /^ {2}warn "--ginan n'agit qu'avec --vps/.test(inst[seul + 1]) && inst[seul + 2] === 'fi', '[ginan : installer] install.sh : --ginan sans --vps, un avertissement et rien d\'autre');
      const juste = (x) => /ginan/.test(x) && /COMPOSE_PROFILES/.test(x) && /docker compose up -d ginan/.test(x) && /GINAN_IMAGE/.test(x) && /deploy\/ginan\/README\.md/.test(x) &&
        !/install\.sh(?! --vps)[^.;]{0,40}--ginan/.test(x);
      ok(juste(t) && !/install\.sh/.test(t) && /gardant les profils déjà présents/.test(t), '[ginan : installer] la page donne le profil, la commande, l\'image ARM64 et le guide');
      for (const f of ['docs/manuel/fr/manuel.md', 'docs/manuel/en/manual.md', 'c/rtkc-hub/vigie/ginan.js']) {
        ok(!/install\.sh(?! --vps)[^.;]{0,40}--ginan/.test(lireF(f)) && /docker compose up -d ginan/.test(lireF(f)), '[ginan : installer] ' + f + ' : même marche à suivre, jamais --ginan sans --vps');
      }
      ok(/docker compose up -d ginan/.test(lireF('deploy/ginan/README.md')) && /GINAN_IMAGE/.test(lireF('deploy/ginan/README.md')), '[ginan : installer] le guide cité donne la même commande');
    }
    await p.locator('[data-lang]:not([hidden]) #gn-installer > summary').click();
    ok(!/tourne sur le serveur|toutes les \d+ s/.test(await main(p).innerText()), '[ginan : éteint] à l\'écran, rien n\'affirme que Ginan tourne ni à quelle cadence il publie');
    const volet = main(p).locator('#gn-orbites');
    ok(await volet.evaluate(e=>!e.open) && !await p.locator('#gn-mp').isVisible() &&
      await main(p).locator('.r2 a[href="positions.html"]').isVisible() && await main(p).locator('.r2 a[href="ssr.html"]').isVisible(),
      '[ginan] réglages repliés, liens directs vers les positions et les sources');
    const chevron = () => volet.locator('summary').first().evaluate((e) => { const s = getComputedStyle(e, '::before'); return s.content !== 'none' && parseFloat(s.width) >= 8 && s.borderBottomWidth === '2px' ? s.transform : null; });
    const ferme = await chevron();
    ok(ferme, '[ginan : éteint] le volet fermé montre un chevron');
    await volet.locator('summary').first().click();
    ok(await p.locator('#gn-mp').isVisible(), '[ginan : éteint] le volet s\'ouvre d\'un geste');
    ok(await chevron() && await chevron() !== ferme, '[ginan : éteint] ouvert, le chevron se retourne');
    // Anciens favoris vers une partie maintenant repliée : le volet s'ouvre et la partie est à l'écran.
    for (const id of ['gn-observe', 'gn-ecartees', 'gn-reglages']) {
      await p.goto('about:blank');
      await ouvrir(p, 'ginan.html#' + id);
      const vu = await p.waitForFunction((x) => { const e = document.getElementById(x), r = e && e.getBoundingClientRect(); return e && e.checkVisibility() && r.top < innerHeight && r.bottom > 0; }, id, { timeout: 5000 }).then(() => true, () => false);
      ok(vu, '[ginan : éteint] ginan.html#' + id + ' ouvre le volet et montre la partie');
    }
    await p.goto('about:blank');
    await ouvrir(p, 'ginan.html');
    await ouvrirPli(p,'gn-orbites');
    await ouvrirPli(p,'gn-publication');
    t = await texte(panneau(p, 'Ce que Ginan publierait sur GINAN0'));
    ok(/Éteint : rien n’est publié\. Allumé, Ginan devrait publier ce qui suit/.test(t), '[ginan : éteint] « Ce que Ginan publierait », rien n\'est publié (' + t.slice(0, 120) + ')');
    ok((await main(p).locator('section.p > h2, section.p h2').allTextContents()).every((x) => !/^Ce que Ginan publie sur/.test(x)), '[ginan : éteint] aucun panneau « Ce que Ginan publie »');
    eq(await main(p).locator('.r2 a[aria-current="page"]').textContent(), 'Ginan', '[ginan : onglets] onglet courant');
    ok(await p.locator('#gn-meler').count() === 0 && /n’est pas déclarée/.test(await texte(panneau(p, 'Peut-il servir les rovers ?'))), '[ginan : prête à mêler] bouton éteint, raison vraie (source absente)');
    t = await texte(main(p).locator('section.p.c5').filter({has:p.locator('#gn-voir')}));
    ok(t.startsWith('1 base écartée sur 4') && /1 Interrupteur Ginan coupé/.test(t), '[ginan : bases écartées] sans génération : seule la base à l\'interrupteur coupé (bases du hub) (' + t.slice(0, 80) + ')');
    ok(/Ginan désactivé\./.test(await texte(panneau(p, 'Dernière génération'))), '[ginan : dernière génération] « Ginan désactivé. »');
    eq(await main(p).locator('input[name="orb"]:checked').getAttribute('value'), 'combined', '[ginan : orbites] réglage du hub par défaut (NULL) = sortie combinée');
    // Hub neuf : ce réglage ne vaut que si la combinaison est allumée ; éteinte, Ginan part des éphémérides
    // seules (src/ginan.c, mh_ginan_orbit_mountpoint). La page dit la valeur réellement utilisée.
    ok((await api(p, 'GET', '/api/v1/ssr')).j.config.enabled === true || /Ce que Ginan utiliserait éphémérides radiodiffusées seules/.test(await texte(p.locator('#gn-orb-utilise'))), '[ginan : orbites] combinaison éteinte : éphémérides seules dites');
    {
      const comb = (await api(p, 'GET', '/api/v1/ssr')).j.config;
      eq((await api(p, 'PATCH', '/api/v1/ssr', { enabled: false })).s, 200, '[ginan : orbites] combinaison éteinte par l\'API');
      await ouvrir(p, 'ginan.html');
      await volet.locator('summary').first().click();
      await ouvrirPli(p,'gn-orbites');
      t = await texte(p.locator('#gn-orb-utilise'));
      ok(/^Ce que Ginan utiliserait éphémérides radiodiffusées seules/.test(t) && /valeur d’origine/.test(t) && /choisissez « Éphémérides seules »/.test(t), '[ginan : orbites] combinaison éteinte, aucun choix : valeur réelle et conseil (' + t.slice(0, 140) + ')');
      eq((await api(p, 'PATCH', '/api/v1/ssr', { enabled: true })).s, 200, '[ginan : orbites] combinaison allumée par l\'API');
      await ouvrir(p, 'ginan.html');
      await volet.locator('summary').first().click();
      await ouvrirPli(p,'gn-orbites');
      t = await texte(p.locator('#gn-orb-utilise'));
      ok(t.startsWith('Ce que Ginan utiliserait la sortie combinée ' + comb.output_mountpoint), '[ginan : orbites] combinaison allumée : la sortie combinée est nommée (' + t.slice(0, 100) + ')');
      eq((await api(p, 'PATCH', '/api/v1/ssr', { enabled: comb.enabled })).s, 200, '[ginan : orbites] combinaison remise comme avant');
      eq((await api(p, 'GET', '/api/v1/ssr')).j.config.ginan_orbit_mountpoint, null, '[ginan : orbites] lire la page n\'enregistre aucun choix');
      await ouvrir(p, 'ginan.html');
    }
    await volet.locator('summary').first().click();
    // Réglages de Ginan (partie ajoutée) : refus, puis enregistrement.
    await ouvrirPli(p,'gn-orbites');
    await p.fill('#gn-mp', 'GINAN ESS');
    await p.click('#gn-ok');
    ok(/Point de montage invalide/.test(await message(p, /invalide/)), '[ginan : réglages] point de montage refusé avant envoi');
    // Interrupteur : s'applique au clic, après confirmation, et n'envoie rien tant qu'un champ changé n'est pas enregistré.
    const etatInter = (id) => p.locator(id).evaluate(e => e.nodeName === 'INPUT' ?
      [e.nodeName,e.getAttribute('role'),e.type,e.checked] : [e.nodeName,e.getAttribute('role'),e.getAttribute('aria-checked'),e.getAttribute('data-on')]);
    eq(await etatInter('#gn-en'), ['INPUT', 'switch', 'checkbox', false], '[ginan : interrupteur] un vrai interrupteur, éteint');
    await p.fill('#gn-mp', 'GINANESS0');
    await p.click('#gn-en');
    ok(/Enregistrez d’abord/.test(await message(p, /Enregistrez/)) && (await api(p, 'GET', '/api/v1/ssr')).j.config.ginan_enabled === false, '[ginan : interrupteur] point de montage pas enregistré : rien envoyé');
    await p.fill('#gn-mp', 'GINANESS0');
    await p.click('#gn-ok');
    eq((await api(p, 'GET', '/api/v1/ssr')).j.config.ginan_mountpoint,'GINAN0','nom conservé tant que la confirmation est ouverte');
    const questionNom = await repondre(p,true);
    ok(questionNom.includes('GINANESS0') && questionNom.includes('GINAN0'),'ancien et nouveau flux nommés avant renommage');
    await message(p, /Réglages de Ginan enregistrés|caster/);
    ok((await api(p, 'GET', '/api/v1/ssr')).j.config.ginan_enabled === false, '[ginan : réglages] enregistrer un point de montage n\'allume pas Ginan');
    await p.click('#gn-en');
    p.dialogues.push(await repondre(p,false));
    ok(/ne sait pas si le programme Ginan est installé/.test(p.dialogues.at(-1)) && /9 Go de mémoire/.test(p.dialogues.at(-1)) && (await api(p, 'GET', '/api/v1/ssr')).j.config.ginan_enabled === false,
      '[ginan : interrupteur] mémoire et programme dits avant d\'allumer ; refus : rien changé');
    await p.click('#gn-en');
    await repondre(p,true);
    await p.locator('#gn-en:checked').waitFor();
    eq(await etatInter('#gn-en'), ['INPUT', 'switch', 'checkbox', true], '[ginan : interrupteur] allumé');
    let cfg = (await api(p, 'GET', '/api/v1/ssr')).j.config;
    ok(cfg.ginan_enabled === true && cfg.ginan_mountpoint === 'GINANESS0' && cfg.ginan_orbit_mountpoint === null, '[ginan : réglages] activé, GINANESS0, orbites inchangées (hub)');
    t = await etatG();
    await ouvrirPli(p,'gn-config');
    t += ' '+await texte(p.locator('#gn-config'));
    ok(/Aucune génération/.test(await texte(panneau(p,'Dernière génération'))), '[ginan : bandeau] activé sans état du service : « Aucun état de Ginan » (rien d\'inventé)');
    ok(t.includes('Rôle source « ginan » absente') && t.includes('Mémoire inconnue') && t.includes('Flux reçu jamais'), '[ginan : bandeau] activé sans relevé : rôle, mémoire et flux dits absents, inconnue, jamais (' + t + ')');
    // Clavier : l'interrupteur garde le focus après une bascule réussie comme après un refus du serveur.
    const actif = () => p.evaluate(() => document.activeElement && document.activeElement.id);
    const etatLu = id => p.locator(id).evaluate(e=>e.nodeName==='INPUT'?String(e.checked):e.getAttribute('aria-checked'));
    async function actionClavier(id) {
      const avant=await etatLu(id);
      await p.locator(id).focus();
      await p.keyboard.press('Space');
      if (id==='#gn-en' || avant==='true') await repondre(p,true);
    }
    const bascule = async (id, etatVoulu) => {
      await actionClavier(id);
      await p.waitForFunction(([sel,v])=>{
        const el=document.querySelector(sel);
        return el && (el.nodeName==='INPUT'?el.checked===v:el.getAttribute('aria-checked')===String(v));
      },[id,etatVoulu]);
      await p.waitForLoadState('networkidle');
      return [await actif(), await p.locator(id).getAttribute('aria-busy')];
    };
    eq(await bascule('#gn-en', false), ['gn-en', null], '[ginan : clavier] éteint à la barre d\'espace : focus gardé');
    eq(await bascule('#gn-en', true), ['gn-en', null], '[ginan : clavier] allumé à la barre d\'espace : focus gardé');
    { // Relevé qui montre d'autres services sans Ginan : allumé, mais rien ne sera publié : orange, pas vert.
      const res = (await api(p, 'GET', '/api/v1/host/resources')).j;
      const observation = Object.assign({}, res.observation, { fresh: true, services: [{ service: 'caster', mem_bytes: 1000000 }] });
      await p.route('**/api/v1/host/resources', (q) => q.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify(Object.assign({}, res, { observation })) }));
      // Ce banc n'a pas de caster : son avertissement, qui passerait devant, est retiré de la réponse du hub.
      await p.route('**/api/v1/ssr', async (q) => {
        if (q.request().method() !== 'PATCH') { return q.continue(); }
        const rep = await q.fetch(), corps = await rep.json();
        delete corps.caster_warning;
        return q.fulfill({ response: rep, json: corps });
      });
      await ouvrir(p, 'ginan.html');
      const ton = async (motif) => [await message(p, motif), /--ok\)/.test(await main(p).locator('.msg').first().getAttribute('style')) ? 'vert' : 'orange'];
      await bascule('#gn-en', false);
      eq(await ton(/éteint/), ['Ginan éteint.', 'vert'], '[ginan : interrupteur] éteint : vert');
      await bascule('#gn-en', true);
      eq(await ton(/allumé/), ['Ginan allumé dans le hub, mais son programme n’est pas installé : rien n’est publié.', 'orange'], '[ginan : interrupteur] allumé sans programme : orange');
      await p.unroute('**/api/v1/ssr');
      await p.unroute('**/api/v1/host/resources');
      await ouvrir(p, 'ginan.html');
    }
    const panne = async (chemin, id) => {
      let envois = 0;
      await p.route('**' + chemin, (q) => { if (q.request().method() === 'GET') return q.continue(); envois++; return new Promise((f) => setTimeout(f, 400)).then(() => q.fulfill({ status: 500, contentType: 'application/json', body: '{"error":"panne"}' })); });
      const avant = await etatLu(id);
      await actionClavier(id);
      await p.keyboard.press('Space');
      await message(p, /Échec : panne/);
      eq([await actif(), await etatLu(id), envois, await p.locator(id).getAttribute('aria-busy')], [id.slice(1), avant, 1, null], '[ginan : clavier] ' + id + ', panne du serveur : focus gardé, état inchangé, un seul envoi malgré deux appuis');
      await p.unroute('**' + chemin);
      await ouvrir(p, 'ginan.html');
    };
    await panne('/api/v1/ssr', '#gn-en');
    await panne('/api/v1/ssr/ginan/observation/settings', '#gn-obs-basculer');
    eq(await bascule('#gn-obs-basculer', true), ['gn-obs-basculer', null], '[ginan : clavier] lecture du flux allumée : focus gardé');
    eq(await bascule('#gn-obs-basculer', false), ['gn-obs-basculer', null], '[ginan : clavier] lecture du flux éteinte : focus gardé');
    await ouvrirPli(p,'gn-orbites');
    ok(/Aucune génération/.test(await texte(panneau(p, 'Dernière génération'))), '[ginan : dernière génération] « Aucune génération : service gnss-ssr en marche ? »');
    // Orbites de départ : refus de confirmation, puis éphémérides seules, puis un autre flux SSR.
    await ouvrirPli(p,'gn-orbites');
    await main(p).locator('label:has(input[name="orb"][value="none"])').click();
    ok(/éphémérides radiodiffusées seules/.test(await repondre(p,false)), '[ginan : orbites] confirmation demandée');
    eq((await api(p, 'GET', '/api/v1/ssr')).j.config.ginan_orbit_mountpoint, null, '[ginan : orbites] refus : rien changé dans le hub');
    eq(await main(p).locator('input[name="orb"]:checked').getAttribute('value'), 'combined', '[ginan : orbites] refus : le choix affiché revient');
    await main(p).locator('label:has(input[name="orb"][value="none"])').click();
    await repondre(p,true);
    await message(p, /Orbites de départ enregistrées/);
    eq((await api(p, 'GET', '/api/v1/ssr')).j.config.ginan_orbit_mountpoint, '', '[ginan : orbites] « Éphémérides seules » : ginan_orbit_mountpoint = "" dans le hub');
    await main(p).locator('label:has(input[name="orb"][value="mp"])').click();
    ok(await p.evaluate(() => document.activeElement && document.activeElement.id === 'gn-orb-mp'), '[ginan : orbites] « Un autre flux SSR » mène au champ des réglages');
    await p.fill('#gn-orb-mp', 'SSRESSA0');
    await p.click('#gn-ok');
    eq(await main(p).locator('[role=alertdialog]').count(),0,'aucun renommage du flux en changeant les orbites');
    await message(p, /Réglages de Ginan enregistrés|caster/);
    eq((await api(p, 'GET', '/api/v1/ssr')).j.config.ginan_orbit_mountpoint, 'SSRESSA0', '[ginan : orbites] autre flux SSR enregistré');
    ok(/Un autre flux SSR : SSRESSA0/.test(await texte(panneau(p, 'Orbites de départ'))), '[ginan : orbites] le flux choisi est affiché');

    // Ce qu'écrit le service Ginan de gnss-ssr / mh-ssr (aucune route) : source « ginan » déclarée,
    // état de la génération, jours relevés. Relevé de la machine envoyé par l'agent (route du hub).
    const G = await cree({ name: 'ginan', kind: 'ssr', mountpoint: 'GINANESS0', weight: 0 });
    sql(`INSERT INTO ginan_state (id, status, detail, stations, skipped, stream, written_at, updated_at) VALUES (1, 'written', NULL,
      '[{"id":"G001","mountpoint":"GIN1","antenna_type":"TRM59800.00     NONE"}]',
      '[{"mountpoint":"GIN2","reason":"position de référence inconnue"},{"mountpoint":"GIN3","reason":"antenne réelle inconnue (antenne nulle annoncée) : la saisir dans la fiche"}]',
      jsonb_build_object('live', false, 'since', NULL, 'received_bytes', 0, 'last_seen', now() - interval '3 min'), now() - interval '1 h', now())
      ON CONFLICT (id) DO UPDATE SET status = EXCLUDED.status, stations = EXCLUDED.stations, skipped = EXCLUDED.skipped, stream = EXCLUDED.stream, written_at = EXCLUDED.written_at, updated_at = now()`);
    sql(`INSERT INTO ssr_source_daily (source_id, day, samples, ok_samples, rms_sum, rms_max) VALUES
      (${G}, (now() AT TIME ZONE 'UTC')::date, 100, 100, '{1,2,1,1}', '{0.02,0.03,0.02,0.02}'),
      (${G}, (now() AT TIME ZONE 'UTC')::date - 1, 1000, 990, '{10,20,10,10}', '{0.02,0.03,0.02,0.02}'),
      (${G}, (now() AT TIME ZONE 'UTC')::date - 2, 1000, 950, '{10,20,10,10}', '{0.02,0.03,0.02,0.02}'),
      (${G}, (now() AT TIME ZONE 'UTC')::date - 3, 1000, 500, '{40,80,60,50}', '{0.1,0.2,0.1,0.1}')`);
    let tSans = '', tVide = '';
    for (const avec of [null, false, true]) {
      const rep = await fetch(HUB + '/api/v1/host/report', { method: 'POST', headers: { 'content-type': 'application/json', 'x-host-token': a['jeton-agent'] }, body: JSON.stringify({
        cpu_pct: 12.5, load_1: 0.4, temp_c: 48.2, mem_used_pct: 37, swap_used_pct: 1, disk_used_pct: 55, net_rx_bps: 12000, net_tx_bps: 34000, throttled: false,
        data: { disks: [], ifaces: [], uptime_s: 200000, capacity: { online_cpu_ids: [0, 1, 2, 3], memory_bytes: 8000000000 },
          containers: avec === null ? [] : [{ name: avec ? 'hub-ginan-1' : 'hub-db-1', service: avec ? 'ginan' : 'db', image: 'essai:local', state: 'running', health: 'healthy', cpu_pct: 150, mem_bytes: 2500000000, restarts: 0, image_version: null }] },
        inventory: { hostname: 'essai', os: 'Debian 12', kernel: '6.1', model: 'Machine d’essai', cpus: 4, mem_total_bytes: 8000000000, docker: '27.1', hub_version: '0.1.0', arch: 'aarch64' } }) });
      ok(rep.status === 200 || rep.status === 204, '[ginan : mémoire] relevé factice de l\'agent de la machine accepté (' + rep.status + ')');
      if (!avec) {
        await ouvrir(p, 'ginan.html');
        const etat = await texte(main(p).locator('.ver').first()) + ' ' + await etatG();
        if (avec === null) tVide = etat;
        else tSans = etat + ' ' + await texte(p.locator('#gn-aide'));
      }
    }
    await ouvrir(p, 'ginan.html');
    t = await texte(main(p).locator('.ver').first()) + ' ' + await etatG() + ' ' + await texte(await ouvrirPli(p,'gn-config'));
    ok(/^Ginan est allumé, mais rien ne sort depuis 3 min/.test(t) && t.includes('Flux Non reçu GINANESS0') && t.includes('Bases données 1 sur 4 3 écartées') && t.includes('Rôle observateur (poids 0)') &&
      t.includes('Mémoire 2,5 Go sur 8') && /Flux reçu il y a 3 min/.test(t), '[ginan : bandeau] état du service, bases données, rôle, mémoire relevée, flux vu il y a 3 min (' + t + ')');
    const res = (await api(p, 'GET', '/api/v1/host/resources')).j;
    // Relevé frais sans conteneur « ginan » : la page dit que le programme manque.
    // Relevé frais mais vide (l'agent n'a pas pu lire Docker) : l'état du programme est inconnu, pas « absent ».
    ok(/état de son programme est inconnu/.test(tVide) && /Flux Non reçu/.test(tVide) && !/non installé/i.test(tVide), '[ginan : bandeau] relevé sans aucun service : rien n\'est dit absent (' + tVide.slice(0, 120) + ')');
    ok(/^Ginan est allumé, mais son programme n’est pas installé/.test(tSans) && tSans.includes('docker compose up -d ginan'), '[ginan : bandeau] relevé sans conteneur Ginan : « programme non installé » (' + tSans.slice(0, 120) + ')');
    ok(res.observation.services.some((s) => s.service === 'ginan' && s.mem_bytes === 2500000000) && res.observation.capacity.memory_bytes === 8000000000, '[ginan : mémoire] = /api/v1/host/resources (service ginan, capacité)');
    t = await texte(main(p).locator('section.p.c5').filter({has:p.locator('#gn-voir')}));
    ok(t.startsWith('3 bases écartées sur 4') && /1 Bases sans position de référence/.test(t) && /1 Antenne inconnue ou « NONE »/.test(t) && /1 Interrupteur Ginan coupé/.test(t),
      '[ginan : bases écartées] raisons du service regroupées, interrupteur d\'après les bases (' + t + ')');
    await p.click('#gn-voir');
    ok(await p.evaluate(() => document.activeElement && document.activeElement.getAttribute('href') === 'base.html#GIN2'), '[ginan : « Voir les 3 bases »] mène à la liste, première base');
    eq(await p.locator('#gn-ecartees tbody tr').allInnerTexts().then((l) => l.map((x) => x.split('\t')[0].trim())), ['GIN2', 'GIN3', 'GIN4'], '[ginan : liste des bases écartées] GIN2, GIN3 (service), GIN4 (interrupteur)');
    await ouvrirPli(p,'gn-orbites');
    t = await texte(panneau(p, 'Dernière génération'));
    ok(/fichiers écrits/.test(t) && /absent · vu il y a 3 min/.test(t) && /G001 GIN1 TRM59800\.00 NONE/.test(t), '[ginan : dernière génération] état, flux absent, récepteurs donnés (' + t.slice(0, 160) + ')');
    // Prête à mêler : 2 jours faibles, aujourd'hui en cours.
    t = await texte(panneau(p, 'Peut-il servir les rovers ?'));
    ok(t.startsWith('Peut-il servir les rovers ? 2 jours sur 3'), '[ginan : prête à mêler] série de 2 jours (ssr_source_daily) (' + t.slice(0, 40) + ')');
    eq(await panneau(p, 'Peut-il servir les rovers ?').locator('.jrs > li > span').allTextContents(), ['aucun relevé', 'aucun relevé', 'élevés', 'faibles', 'faibles', 'en cours · faibles'],
      '[ginan : prête à mêler] six jours UTC, du plus ancien à aujourd\'hui');
    ok(await p.locator('#gn-meler').count() === 0 && /Possible demain/.test(t), '[ginan : prête à mêler] bouton éteint, « Possible demain »');
    // Troisième jour : le bouton s'allume ; mêler, après confirmation.
    sql(`UPDATE ssr_source_daily SET ok_samples = 990 WHERE source_id = ${G} AND day = (now() AT TIME ZONE 'UTC')::date - 3`);
    await ouvrir(p, 'ginan.html');
    ok(/3 jours sur 3/.test(await texte(panneau(p, 'Peut-il servir les rovers ?'))) && await p.locator('#gn-meler').count() === 1, '[ginan : prête à mêler] 3 jours : bouton « Mêler » allumé');
    await p.click('#gn-meler');
    p.dialogues.push(await repondre(p,false));
    ok(/Mêler Ginan/.test(p.dialogues.at(-1)) && (await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === G).weight === 0, '[ginan : « Mêler »] refus de confirmation : poids 0');
    // Sortie combinée : le hub refuse (écho), la page le dit.
    r = await api(p, 'PATCH', '/api/v1/ssr', { ginan_orbit_mountpoint: null });
    ok(r.s === 200, '[ginan : orbites] sortie combinée par l\'API');
    eq((await api(p, 'PATCH', '/api/v1/ssr/sources/' + G, { weight: 1 })).s, 409, '[ginan : écho] le hub refuse de mêler Ginan parti des orbites combinées (409)');
    await ouvrir(p, 'ginan.html');
    ok(await p.locator('#gn-meler').count() === 0 && /Impossible : Ginan part de la sortie combinée/.test(await texte(panneau(p, 'Peut-il servir les rovers ?'))), '[ginan : écho] bouton éteint, raison dite');
    r = await api(p, 'PATCH', '/api/v1/ssr', { ginan_orbit_mountpoint: '' });
    await ouvrir(p, 'ginan.html');
    await p.click('#gn-meler');
    p.dialogues.push(await repondre(p,true));
    await message(p, /Ginan mêlé/);
    ok((await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === G).weight === 1, '[ginan : « Mêler »] poids 1 dans le hub');
    await ouvrirPli(p,'gn-config');
    ok(/Rôle mêlé \(poids 1\)/.test(await texte(p.locator('#gn-config'))) && /déjà mêlé/.test(await texte(panneau(p, 'Peut-il servir les rovers ?'))), '[ginan : rôle] mêlé (poids 1), bouton éteint « déjà mêlé »');
    // Flux reçu en direct.
    sql(`UPDATE ginan_state SET stream = jsonb_build_object('live', true, 'since', now() - interval '2 h', 'received_bytes', 1000, 'last_seen', now() - interval '6 s'), updated_at = now()`);
    await ouvrir(p, 'ginan.html');
    const fluxRecu = async () => /^Ginan tourne et son flux arrive/.test(await texte(main(p).locator('.ver').first())) &&
      /Flux Reçu GINANESS0/.test(await etatG());
    t = await texte(await ouvrirPli(p,'gn-config'));
    ok(await fluxRecu() && /Flux reçu il y a \d+ s/.test(t), '[ginan : bandeau] flux en direct : « Ginan en marche »');
    await ouvrirPli(p,'gn-orbites');
    ok(/en service depuis/.test(await texte(panneau(p, 'Dernière génération'))), '[ginan : dernière génération] « en service depuis »');
    await ouvrirPli(p,'gn-publication');
    t = await texte(panneau(p, 'Ce que Ginan publie sur GINANESS0'));
    ok(/Orbites et horloges toutes les 5 s/.test(t) && /Biais de code toutes les 30 s/.test(t) && /Biais de phase toutes les 30 s/.test(t) && /non demandée à Ginan par le hub/.test(t),
      '[ginan : ce que Ginan publie] cadences de la configuration écrite par le hub (src/ginan.c)');
    ok(!/PRIDE/i.test(await texte(main(p))) && await p.locator('#pride').count() === 0, '[ginan : PRIDE] aucun panneau ni mention d\'un programme que le hub ne lance pas');
    // Ginan demandé et observé (GET /api/v1/ssr/ginan/observation, propre au hub C ; critère C8 de
    // docs/hub-c/ssr-observe-criteres.md). Le bandeau ci-dessus garde ses libellés.
    const obsG = () => texte(p.locator('#gn-observe'));
    t = await obsG();
    ok(/Demandé Ginan allumé, flux attendu sur GINANESS0/.test(t) && /Observé non observé \(lecture éteinte\)/.test(t) && !/Divergence|concordent/.test(t),
      '[ginan : demandé et observé] lecture éteinte : demandé montré, « non observé (lecture éteinte) », rien d\'inventé (' + t.slice(0, 160) + ')');
    eq(await etatInter('#gn-obs-basculer'), ['BUTTON', 'switch', 'false', 'false'], '[ginan : lecture du flux] un vrai interrupteur, éteint');
    await p.click('#gn-obs-basculer');
    await message(p, /Lecture du flux de Ginan allumée/);
    await p.locator('#gn-obs-basculer[aria-checked="true"]').waitFor();
    eq(await etatInter('#gn-obs-basculer'), ['BUTTON', 'switch', 'true', 'true'], '[ginan : lecture du flux] allumé');
    ok((await api(p, 'GET', '/api/v1/ssr/ginan/observation/settings')).j.enabled === true, '[interrupteur « Lecture du flux »] réglage allumé dans le hub');
    ok(/Observé pas encore contrôlé/.test(await obsG()), '[ginan : observé] allumé, aucun contrôle encore : « pas encore contrôlé »');
    // Contrôle écrit par mh-poller (posé par psql, comme il l'écrirait) : flux absent, divergence datée.
    sql(`INSERT INTO ginan_observation (id, verifie_at, etat, cause, demande, observe, divergence, divergence_code, divergence_cause, divergence_depuis)
      VALUES (1, now() - interval '4 s', 'absent', 'point de montage GINANESS0 illisible sur le caster du hub : sourcetable', '{"ginan_enabled": true, "mountpoint": "GINANESS0"}',
      '{"bytes": 0, "ssr_messages": 0, "messages": {}, "ages": null, "newest_orbit_s": null, "newest_clock_s": null}', true, 'demande_absent',
      'Ginan demandé, mais son flux est absent : point de montage GINANESS0 illisible sur le caster du hub : sourcetable', now() - interval '3 min')`);
    await ouvrir(p, 'ginan.html');
    t = await obsG();
    ok(/Observé absent point de montage GINANESS0 illisible/.test(t) && /Contrôle il y a \d+,\d s/.test(t) &&
      contientUn(t, 'Divergence entre demandé et observé depuis ', momentsAttendus('SELECT divergence_depuis FROM ginan_observation WHERE id = 1', 'fr'), ' : Ginan demandé, mais son flux est absent : point de montage GINANESS0 illisible'),
    '[ginan : divergence] absent, cause du client, divergence datée (' + t.slice(0, 260) + ')');
    ok(await fluxRecu(), '[ginan : bandeau] inchangé : il dit toujours ce que dit la configuration écrite (« Ginan en marche »)');
    sql(`UPDATE ginan_observation SET etat = 'publie', cause = NULL, divergence = false, divergence_code = NULL, divergence_cause = NULL, divergence_depuis = NULL,
      observe = '{"bytes": 4096, "ssr_messages": 12, "messages": {"1057": 3, "1058": 3, "1240": 3, "1241": 3}, "ages": {"thresholds": {"orbit_s": 120, "clock_s": 60}, "total": {"satellites": 18, "usable": 18, "orbit": {"n": 18, "median_s": 3, "p95_s": 4, "max_s": 4}, "clock": {"n": 18, "median_s": 3, "p95_s": 4, "max_s": 4}}, "constellations": {}}, "newest_orbit_s": 2.5, "newest_clock_s": 2.5}'
      WHERE id = 1`);
    await ouvrir(p, 'ginan.html');
    t = await obsG();
    ok(/Observé publie · 18 satellites exploitables sur 18 · correction la plus récente il y a 2,5 s/.test(t) && /Demandé et observé concordent/.test(t) && !/Divergence/.test(t),
      '[ginan : observé] publie, exploitables, âge de la correction la plus récente, « concordent » (' + t.slice(0, 200) + ')');
    sql(`UPDATE ginan_observation SET etat = 'absent', cause = 'point de montage GINANESS0 illisible sur le caster du hub : sourcetable', divergence = true, divergence_code = 'demande_absent',
      divergence_cause = 'Ginan demandé, mais son flux est absent : point de montage GINANESS0 illisible sur le caster du hub : sourcetable', divergence_depuis = now() - interval '3 min' WHERE id = 1`);
    // Notes de mise en route : manuel du hub.
    await ouvrirPli(p,'gn-install');
    await p.locator('#gn-install a[href="/manuel#moteur"]').click();
    await p.waitForURL(/\/manuel#moteur$/);
    ok(true, '[ginan : « Notes de mise en route »] ouvre /manuel#moteur');
    await ouvrir(p, 'ginan.html');

    // PPP des bases et contrôle par les voisines (partie ajoutée).
    r = await api(p, 'PATCH', '/api/v1/bases/GIN1', { ppp_enabled: true, ref_x: 4500000.1, ref_y: 560000.2, ref_z: 4480000.3 });
    ok(r.s === 200, '[ppp] suivi PPP et référence de GIN1 par l\'API (' + r.s + ')');
    sql(`INSERT INTO base_ppp_state (mountpoint, status, updated_at, since, sigma_e, sigma_n, sigma_u, de, dn, du, n_sat, fixed, ratio, ssr_mountpoint, ssr_age_s)
      VALUES ('GIN1', 'fixed', now(), now() - interval '2 h', 0.004, 0.005, 0.011, 0.006, -0.004, 0.012, 24, true, 6.2, 'SSRESSAI0', 3)`);
    const pb = (await api(p, 'GET', '/api/v1/ppp')).j;
    eq(pb.bases.map((b) => [b.mountpoint, b.status]), [['GIN1', 'fixed']], '[ppp] le hub rend GIN1 suivie, état écrit par gnss-ppp');
    await ouvrir(p, 'ssr.html');
    await ouvrir(p, 'positions.html#ppp-bases');
    await p.waitForFunction(() => document.getElementById('ppp-bases') && document.getElementById('ppp-bases').getBoundingClientRect().top < 200);
    ok(true, '[ppp : onglet « PPP des bases »] positions.html#ppp-bases : panneau en haut de l\'écran');
    t = await texte(p.locator('#ppp-bases [data-ppp=bases]'));
    ok(/^PPP des bases fixé 1/.test(t) && /GIN1/.test(t) && /0,6 cm/.test(t) && /-0,4 cm/.test(t) && /1,2 cm/.test(t) && /fixée · ratio 6,2/.test(t) && /SSRESSAI0/.test(t) && /âge 3 s/.test(t),
      '[ppp : bases] ligne de GIN1 = /api/v1/ppp (écarts, fixation, corrections) (' + t + ')');
    t = await texte(await ouvrirPli(p,'ppp-reglages'));
    ok(/Corrections SSR lues sur SSRESSAI0 \(sortie combinée\)/.test(t), '[ppp : réglages] corrections effectivement lues (settings.ssr_mountpoint)');
    await p.fill('#pp-warn', '20');
    await p.click('#pp-ok');
    ok(/Seuil d’alerte/.test(await message(p, /Seuil/)), '[ppp : réglages] seuil hors bornes refusé');
    await p.fill('#pp-warn', '0.08');
    await p.fill('#pp-itv', '10');
    // Les trois interrupteurs PPP et les deux de la combinaison sont désormais sur deux pages.
    const releverInterrupteurs = async (rubrique) => rubrique.locator('input[type=checkbox]').evaluateAll((l) => l.map((e) => {
      const s = getComputedStyle(e), rond = getComputedStyle(e, '::after');
      return [e.id, e.getAttribute('role'), e.classList.contains('interrupteur'), s.appearance, s.width, s.height, rond.width, rond.left, e.checked];
    }));
    const sw = await releverInterrupteurs(p.locator('#ppp-reglages'));
    await p.uncheck('#pp-ar');
    await p.click('#pp-ok');
    await message(p, /Réglages PPP enregistrés/);
    let pp = (await api(p, 'GET', '/api/v1/ppp')).j.settings;
    ok(pp.interval_s === 10 && pp.offset_warn_m === 0.08 && pp.ar === false, '[ppp : réglages] cadence, seuil et PPP-AR dans le hub');
    await ouvrirPli(p,'ppp-voisines');
    await p.fill('#pv-n', '7');
    await p.click('#pv-ok');
    ok(/Voisines/.test(await message(p, /Voisines/)), '[voisines] 7 voisines refusées');
    await p.fill('#pv-n', '3');
    await p.fill('#pv-km', '80');
    await p.click('#pv-ok');
    await message(p, /Réglages PPP enregistrés/);
    pp = (await api(p, 'GET', '/api/v1/ppp')).j.settings;
    ok(pp.rtk_neighbours === 3 && pp.rtk_max_km === 80, '[voisines] rayon et nombre de voisines dans le hub');
    // Une requête groupée ne doit laisser aucun réglage partiel, même si le dernier champ échoue.
    const horodatage = () => sql('SELECT updated_at FROM ssr_config WHERE id = 1');
    const avantRefus = horodatage();
    const modifier = (n) => api(p, 'PATCH', '/api/v1/ppp', { ppp_interval_s: 12, rtk_max_km: 60, rtk_neighbours: n });
    eq((await modifier(7)).s, 400, '[ppp] le serveur refuse sept voisines');
    eq((await api(p, 'GET', '/api/v1/ppp')).j.settings, pp, '[ppp] réglages intacts après refus du dernier champ');
    eq(horodatage(), avantRefus, '[ppp] horodatage intact après refus du dernier champ');
    // La base jetable refuse la dernière écriture malgré des champs valides.
    sql('ALTER TABLE ssr_config ADD CONSTRAINT essai_ppp_refus CHECK (rtk_neighbours <> 4)');
    try {
      eq((await modifier(4)).s, 500, '[ppp] erreur de base signalée');
      eq((await api(p, 'GET', '/api/v1/ppp')).j.settings, pp, '[ppp] réglages intacts après erreur de base');
      eq(horodatage(), avantRefus, '[ppp] horodatage intact après erreur de base');
    } finally {
      sql('ALTER TABLE ssr_config DROP CONSTRAINT essai_ppp_refus');
    }
    eq((await modifier(4)).s, 200, '[ppp] enregistrement groupé après erreur');
    eq((await api(p, 'GET', '/api/v1/ppp')).j.settings, { ...pp, interval_s: 12, rtk_max_km: 60, rtk_neighbours: 4 },
      '[ppp] cadence, rayon et nombre de voisines enregistrés ensemble');
    eq((await api(p, 'PATCH', '/api/v1/ppp', { ppp_interval_s: pp.interval_s, rtk_max_km: pp.rtk_max_km, rtk_neighbours: pp.rtk_neighbours })).s,
      200, '[ppp] réglages du scénario rétablis');
    // Combinaison SSR (partie ajoutée).
    sql(`UPDATE ssr_state SET updated_at = now(), sats = '[{"sat":"G01","n":2,"spread_orbit":0.012,"spread_clock":0.009,"iode":45}]',
      atmo = '{"n_stations":3,"vtec_tecu":12.4,"sigma_tecu":0.31,"grad_lat_tecu_deg":0.12,"grad_lon_tecu_deg":-0.05,"zwd_m":0.142,"lat0":45.1,"lon0":5.7,"stations":["GIN1","GIN2","GIN3"],"station_bias":[]}' WHERE id = 1`);
    await ouvrir(p,'ssr.html');
    await ouvrirPli(p,'ssr-reglages');
    {
      sw.push(...await releverInterrupteurs(p.locator('.moy.k-ssr .sw')));
      sw.push(...await releverInterrupteurs(p.locator('#ssr-combinaison')));
      eq(await main(p).locator('#cs-en').count(),0,'[publication] aucune seconde commande dans les réglages');
      eq(sw.map(x=>x[0]), ['pp-ar','pp-atmo','pp-iono','ssr-publier','cs-eph'], '[interrupteurs] les cinq réglages');
      ok(sw.every(x=>x[1]==='switch' && x[2] && x[3]==='none' && (x[0]==='ssr-publier' ?
        x[4]==='52px' && x[5]==='30px' && x[6]==='22px' && x[7]===(x[8]?'26px':'4px') :
        x[4]==='38px' && x[5]==='22px' && x[6]==='16px' && x[7]===(x[8]?'19px':'3px'))),
        '[interrupteurs] rôle, forme et position de chaque bouton ' + JSON.stringify(sw));
      for (const nom of [/^Flux combiné$/, /^Flux d’éphémérides du réseau publié sur le caster/]) { eq(await main(p).getByRole('switch', { name: nom }).count(), 1, '[ginan : interrupteurs] nom accessible ' + nom); }
      const ecrits = [], noter = (r) => { if (r.method() !== 'GET') { ecrits.push(r.url()); } };
      p.on('request', noter);
      const avant = await p.isChecked('#cs-eph');
      await p.focus('#cs-eph');
      await p.keyboard.press('Space');
      ok(await p.isChecked('#cs-eph') !== avant, '[ginan : interrupteurs] basculé au clavier');
      await p.keyboard.press('Space');
      p.off('request', noter);
      eq(ecrits, [], '[ginan : interrupteurs] rien n\'est enregistré sans « Enregistrer »');
    }
    await ouvrirPli(p,'ssr-contenu');
    eq([await p.locator('#ssr-combinaison-etat h2').first().textContent(), await p.locator('#ssr-combinaison h2').first().textContent()], ['État de la combinaison SSR', 'Réglages de la combinaison SSR'], '[combinaison] deux cartes, deux titres');
    t = await texte(p.locator('#ssr-combinaison-etat'));
    ok(/publication/.test(t) && /Satellites 41/.test(t) && /Atmosphère régionale : 3 bases · VTEC au centre 12,4 TECU ± 0,31/.test(t) && /ZWD 142 mm/.test(t), '[combinaison : état] ssr_state du service (' + t.slice(0, 100) + ')');
    await p.locator('#ssr-combinaison-etat summary').click();
    ok(/G01 2 1,2 cm 0,9 cm 45/.test(await texte(p.locator('#ssr-combinaison-etat details'))), '[combinaison : satellites] tableau des satellites combinés');
    await p.fill('#cs-clk', '50');
    await p.click('#cs-ok');
    ok(/Écarts tolérés/.test(await message(p, /tolérés/)), '[combinaison : réglages] tolérance hors bornes refusée');
    await p.fill('#cs-clk', '0.25');
    await p.fill('#cs-min', '2');
    await p.selectOption('#cs-pb', 'ESSAI-A');
    const reglage=p.waitForRequest(r=>r.method()==='PATCH' && new URL(r.url()).pathname==='/api/v1/ssr');
    await p.click('#cs-ok');
    ok(!Object.hasOwn((await reglage).postDataJSON(),'enabled'),'[combinaison] les réglages ne changent pas la publication');
    await message(p, /Configuration SSR enregistrée|caster/);
    cfg = (await api(p, 'GET', '/api/v1/ssr')).j.config;
    ok(cfg.max_clock_dev_m === 0.25 && cfg.min_providers === 2 && cfg.phase_bias_from === 'ESSAI-A' && cfg.output_mountpoint === 'SSRESSAI0', '[combinaison : réglages] enregistrés dans le hub, sortie inchangée');
    ok(/Sessions sur SSRESSAI0 : 0 · bases suivies en PPP : 1/.test(await texte(p.locator('#ssr-combinaison'))), '[combinaison : consommateurs] consumers du hub');
    ok(await sansDefilement(p), '[ginan] rien ne dépasse (bureau)');

    // 7. Anglais, téléphone.
    await ctx.close();
    ctx = await contexte(1440, 'en-GB');
    p = await page(ctx);
    await connecter(p, 'admin', a.mdp);
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
    await ouvrir(p, 'ssr.html');
    ok(/^SSR stream is flowing\./.test(await texte(main(p).locator('.ver').first())), '[anglais] bandeau');
    ok(/What the hub receives/.test(await texte(main(p))) && /What it publishes/.test(await texte(main(p))) && /Technical details/.test(await texte(await deplier(p,'ESSAI-A'))) && /Reserved account|Source accounts/.test(await texte(main(p))), '[anglais] panneaux');
    t = await texte(await deplier(p, 'ESSAI-A'));
    ok(t.includes('usable satellites 14 of 18') && t.includes('G 8/12 · clock med. 1.2 s · p95 81.2 s · max 81.2 s') && t.includes('newest correction age: orbit'),
      '[âges : anglais] 14 of 18, G 8/12, médiane, p95, max, âge le plus récent nommé (' + t.slice(0, 120) + ')');
    await ouvrirPli(p,'ssr-ages');
    await p.click('#ssr-ages-basculer');
    ok(/Values already read/.test(await repondre(p,true)), '[âges : anglais] avertissement avant effacement');
    await message(p, /Ages per constellation turned off/);
    ok((await api(p, 'GET', '/api/v1/ssr/ages/settings')).j.enabled === false && sql('SELECT count(*) FROM ssr_source_ages') === '0', '[« Turn off ages per constellation »] éteint, relevés effacés');
    ok(!(await texte(await deplier(p, 'ESSAI-A'))).includes('usable satellites'), '[âges : anglais] éteint : plus de détail par constellation');
    await ouvrir(p, 'ginan.html');
    ok(/^Ginan is running and its stream arrives/.test(await texte(main(p).locator('.ver').first())) &&
      /Can it serve rovers\?/.test(await texte(main(p))) && /bases left out/.test(await texte(main(p))) &&
      await main(p).locator('.r2 a[href="positions.html"]').isVisible(), '[ginan : anglais] bandeau et panneaux');
    t = await texte(p.locator('#gn-observe'));
    ok(/Requested Ginan on, stream expected on GINANESS0/.test(t) && /Observed absent/.test(t) && contientUn(t, 'Requested and observed differ since ', momentsAttendus('SELECT divergence_depuis FROM ginan_observation WHERE id = 1', 'en'), ': Ginan requested, but its stream is absent'),
      '[ginan : anglais] demandé, observé, divergence datée et sa cause (' + t.slice(0, 220) + ')');
    await p.click('#gn-obs-basculer');
    ok(/Values already read/.test(await repondre(p,true)), '[ginan : anglais] avertissement avant effacement');
    await message(p, /Reading Ginan's stream turned off/);
    ok((await api(p, 'GET', '/api/v1/ssr/ginan/observation/settings')).j.enabled === false && sql('SELECT count(*) FROM ginan_observation') === '0',
      '[« Stream reading » switch] éteint, contrôle effacé');
    ok(/Observed not observed \(reading off\)/.test(await texte(p.locator('#gn-observe'))), '[ginan : anglais] éteint : « not observed (reading off) »');
    await p.evaluate(() => localStorage.setItem('rtkc.lang', 'fr'));
    await ctx.close();
    ctx = await contexte(390);
    p = await page(ctx);
    await connecter(p, 'admin', a.mdp);
    await ouvrir(p, 'ssr.html');
    const mobile = ligne(p,'ESSAI-A');
    eq(await mobile.locator('.bh .mp').innerText(),'poids 1','[téléphone] ESSAI-A, poids visible');
    eq(await mobile.locator('.src-mp').innerText(),'SSRESSA0','[téléphone] point de montage');
    await mobile.locator('.chb').click();
    eq(await mobile.locator('.ecs div span').allInnerTexts(), ['Radial','Tangentiel','Normal','Horloge'],
      '[téléphone] quatre composantes des écarts');
    eq((await mobile.locator('.ecs div b').allInnerTexts()).map(s=>s.replace(/ cm$/,'')),moy(A.id),
      '[téléphone] quatre écarts de la dernière heure');
    ok(await sansDefilement(p), '[téléphone] rien ne dépasse à 390 px');
    await ouvrir(p, 'ginan.html');
    ok(await sansDefilement(p), '[ginan : téléphone] rien ne dépasse à 390 px');
    // Un libellé court ne se coupe pas au milieu d'un mot, même face à une valeur longue.
    eq(await p.evaluate(() => { const d = document.createElement('div'), b = document.querySelector('#gn-etat');
      d.innerHTML = VC.kv('Depuis', '4 déc. 10:29 · mis à jour il y a 18 min'); b.append(d); const h = d.querySelector('span').offsetHeight; d.remove(); return h > 0 && h < 30; }), true, '[ginan : téléphone] « Depuis » d’un seul tenant');
    await ouvrir(p,'positions.html#ppp-bases');
    ok(/GIN1/.test(await texte(p.locator('#ppp-bases'))), '[ginan : téléphone] PPP des bases en liste');
    await ctx.close();
    ctx = await contexte(360);
    p = await page(ctx);
    await connecter(p, 'admin', a.mdp);
    await ouvrir(p, 'ssr.html');
    ok(await sansDefilement(p), '[téléphone] rien ne dépasse à 360 px');
    await ouvrir(p, 'ginan.html');
    ok(await sansDefilement(p), '[ginan : téléphone] rien ne dépasse à 360 px');
    await ctx.close();

    // 8. Rôles : lecteur (lecture seule), opérateur (sources).
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'admin', a.mdp);
    r = await api(p, 'POST', '/api/v1/users', { username: 'essai-calculs-lecteur', password: 'MotDePasseLecteurFactice-05', role: 'viewer' });
    ok(r.s === 200 || r.s === 201, `compte lecteur créé (${r.s})`);
    r = await api(p, 'POST', '/api/v1/users', { username: 'essai-calculs-operateur', password: 'MotDePasseOperateurFactice-6', role: 'operator' });
    ok(r.s === 200 || r.s === 201, `compte opérateur créé (${r.s})`);
    // Relevé éteint : la collecte coupée efface les écarts (Système › Données gardées).
    r = await api(p, 'PUT', '/api/v1/collectes/ssr_ecarts', { enabled: false });
    ok(r.s === 200, '[collecte ssr_ecarts] éteinte');
    await ctx.close();
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'essai-calculs-lecteur', 'MotDePasseLecteurFactice-05');
    await ouvrir(p, 'ssr.html');
    eq(await main(p).locator('#ssr-ajouter, #ssr-lire-st, #ssr-form, #ssr-autre-compte, #ssr-desactiver, button[data-ssr]').evaluateAll((l) => l.map((x) => x.id || x.getAttribute('data-ssr'))), [],
      '[lecteur] ni ajout, ni formulaire, ni bouton d\'action');
    ok(/Seuls les opérateurs et les administrateurs/.test(await texte(p.locator('#ssr-detail'))), '[lecteur] le détail dit pourquoi');
    eq(await p.locator('#ssr-ecarts').locator('a[href="systeme-donnees.html"]').count(), 0, '[lecteur] pas de lien vers les données gardées (administrateur)');
    eq((await api(p, 'PATCH', '/api/v1/ssr/sources/' + A.id, { enabled: false })).s, 403, '[lecteur] PATCH d\'une source refusé par le hub (403)');
    await ouvrir(p, 'ginan.html');
    eq(await main(p).locator('#gn-meler, #gn-ok').count(), 0, '[ginan : lecteur] aucun bouton d\'écriture');
    eq(await main(p).locator('input:not([disabled]), select:not([disabled])').count(), 0, '[ginan : lecteur] orbites et réglages montrés, non modifiables');
    ok(/Seuls les opérateurs/.test(await texte(panneau(p, 'Peut-il servir les rovers ?'))), '[ginan : lecteur] la raison est dite');
    eq((await api(p, 'PATCH', '/api/v1/ssr', { ginan_enabled: false })).s, 403, '[ginan : lecteur] PATCH /ssr refusé par le hub (403)');
    eq((await api(p, 'PATCH', '/api/v1/ppp', { rtk_neighbours: 2 })).s, 403, '[ginan : lecteur] PATCH /ppp refusé par le hub (403)');
    await ouvrir(p, 'positions.html#ppp-reglages');
    await p.locator('#ppp-reglages input').first().waitFor({state:'visible'});
    eq(await main(p).locator('#ppp-reglages input:not([disabled]), #ppp-voisines input:not([disabled])').count(),0,'[positions : lecteur] réglages présents et non modifiables');
    eq(await main(p).locator('#pp-ok, #pv-ok').count(), 0, '[positions : lecteur] aucun bouton d’écriture');
    await ouvrir(p, 'ssr.html');
    eq(await main(p).locator('#cs-ok').count(), 0, '[sources : lecteur] aucun bouton d’écriture');
    await ctx.close();
    ctx = await contexte();
    p = await page(ctx);
    await connecter(p, 'essai-calculs-operateur', 'MotDePasseOperateurFactice-6');
    await ouvrir(p, 'ssr.html');
    await p.click('#ssr-ajouter');
    ok(await p.locator('#ssr-ajouter').count() === 1 && await p.locator('#ssr-form').isVisible(), '[opérateur] ajout et formulaire');
    await (await deplier(p, 'ESSAI-A')).locator('button[data-ssr="activer"]').click();
    ok((await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === A.id).enabled === true,
      '[opérateur] aucun changement de la source avant confirmation');
    ok(/Fournisseurs restants .*minimum 2/.test(await repondre(p,true)),
      '[opérateur] confirme le nombre de fournisseurs restants et le minimum');
    await message(p, /Source désactivée/);
    ok((await api(p, 'GET', '/api/v1/ssr')).j.sources.find((y) => y.id === A.id).enabled === false, '[opérateur] désactive une source');
    await ouvrir(p, 'ginan.html');
    const memOp = (await api(p, 'GET', '/api/v1/host/resources')).s;
    const memoire = await texte(await ouvrirPli(p,'gn-config'));
    ok(memOp === 200 ? /Mémoire 2,5 Go sur 8/.test(memoire) : /Mémoire inconnue/.test(memoire),
      '[ginan : opérateur] mémoire : relevé si le hub le donne à l\'opérateur (' + memOp + '), sinon « inconnue »');
    await ouvrir(p,'positions.html');
    await ouvrirPli(p,'ppp-voisines');
    await p.fill('#pv-km', '90');
    await p.click('#pv-ok');
    await message(p, /Réglages PPP enregistrés/);
    eq((await api(p, 'GET', '/api/v1/ppp')).j.settings.rtk_max_km, 90, '[ginan : opérateur] change le rayon des voisines');
    await ctx.close();
  } finally {
    await nav.close();
    fc.fermer();
  }
  ok(violations.length === 0, 'aucune violation de la politique ni erreur de script' + (violations.length ? ' : ' + violations.slice(0, 3).join(' | ') : ''));
  console.log(`test-hub-vigie-calculs : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC ' + (e && e.stack ? e.stack : e)); process.exit(1); });
