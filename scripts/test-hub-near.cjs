// Écran Caster › Points virtuels (NEAR, NEAR4, VBS), dans un vrai navigateur.
// Le hub est simulé : la page et ses fichiers sont lus dans crates/hub/static, l'API répond avec des
// données d'essai (réseau fictif). GET /api/v1/caster/virtual est une route du hub C seulement : le cas
// « hub Rust » la fait répondre 404 (JSON, comme axum) et la page doit le dire sans erreur.
// Toute requête vers un autre serveur fait échouer l'essai. Captures dans le dossier donné
// (par défaut : captures-near/).
// Usage : node scripts/test-hub-near.cjs [dossier des captures]   (Playwright et Chromium installés)
// HUB_C=http://127.0.0.1:PORT : la page (/, /i18n, /charte.css) ET /api/v1/caster/virtual viennent d'un
// vrai hub C lancé à cette adresse (jeton dans HUB_C_TOKEN) ; le reste de l'API reste simulé.
const fs = require('fs'), path = require('path'), assert = require('assert');
const { chromium } = require('playwright');
const STATIC = path.join(__dirname, '../crates/hub/static');
const OUT = path.resolve(process.argv[2] || 'captures-near');
const ORIGIN = 'http://hub.essai';
const HUB_C = process.env.HUB_C || '', HUB_C_TOKEN = process.env.HUB_C_TOKEN || '';
fs.mkdirSync(OUT, { recursive: true });
const MIME = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.json': 'application/json; charset=utf-8', '.css': 'text/css; charset=utf-8', '.png': 'image/png' };

const at = new Date(Date.now() - 3000).toISOString();
const ago = (s) => new Date(Date.now() - s * 1000).toISOString();
// Relevé tel que le hub C le sert (forme du contrat du caster, § 6.2, plus state/at/checked_at).
const RELEVE = {
  state: 'ok', at, checked_at: at, error: null, error_at: null,
  mountpoints: [
    { name: 'NEAR', type: 'near', in_sourcetable: true, rtcm_filter: null, rovers: 3 },
    { name: 'NEAR4', type: 'near', in_sourcetable: true, rtcm_filter: { pass: [1005, 1006, 1033], convert: [{ types: [1077, 1087, 1097, 1127], conversion: 'msm7_4' }] }, rovers: 1 },
    { name: 'VBS', type: 'vbs', in_sourcetable: false, rtcm_filter: null, rovers: 2 },
  ],
  mountpoints_total: 3,
  rovers: [
    { id: 16, mountpoint: 'NEAR', served_by: 'base', base: 'LYON1', distance_km: 12.4, choice_time: ago(3725), switches: 0, last_reason: null, user: 'geometre1' },
    { id: 17, mountpoint: 'NEAR', served_by: 'base', base: 'VIENNE', distance_km: 8.1, choice_time: ago(340), switches: 2, last_reason: 'base_plus_proche', user: null },
    { id: 19, mountpoint: 'NEAR4', served_by: 'base', base: 'BOURGOIN', distance_km: 31.7, choice_time: ago(65), switches: 1, last_reason: 'base_ecartee', user: 'tracteur-07' },
    { id: 21, mountpoint: 'VBS', served_by: 'vbs', base: null, distance_km: null, choice_time: ago(1800), switches: 1, last_reason: 'vbs', user: null },
    { id: 22, mountpoint: 'VBS', served_by: 'base', base: 'LYON1', distance_km: 26.7, choice_time: ago(90), switches: 3, last_reason: 'vbs_repli', user: null },
    { id: 25, mountpoint: 'NEAR', served_by: 'none', base: null, distance_km: null, choice_time: null, switches: 0, last_reason: null, user: 'jérôme' },
  ],
  rovers_total: 6,
  bases: [
    { mountpoint: 'BOURGOIN', near_candidate: true, exclusion: null, rovers: 1, virtual_rovers: 1 },
    { mountpoint: 'CAMPAGNE', near_candidate: false, exclusion: 'not_in_sourcetable', rovers: 0, virtual_rovers: 0 },
    { mountpoint: 'LYON1', near_candidate: true, exclusion: null, rovers: 4, virtual_rovers: 2 },
    { mountpoint: 'NOPOS', near_candidate: false, exclusion: 'no_position', rovers: 0, virtual_rovers: 0 },
    { mountpoint: 'PRIVEE', near_candidate: false, exclusion: 'no_near', rovers: 2, virtual_rovers: 0 },
    { mountpoint: 'SSR1', near_candidate: false, exclusion: 'ssr', rovers: 1, virtual_rovers: 0 },
    { mountpoint: 'VIENNE', near_candidate: true, exclusion: null, rovers: 1, virtual_rovers: 1 },
    { mountpoint: 'VIRT2', near_candidate: false, exclusion: 'virtual_line', rovers: 0, virtual_rovers: 0 },
  ],
  bases_total: 8,
  truncated: false,
};
const STATUS = { up: true, mem: {}, nodes: {}, livesources: { LOCAL: { hostname: 'caster', livesources: { LYON1: { mountpoint: 'LYON1', state: 'RUNNING', type: 'NTRIP', nsubscribers: 4, npackets: 1200 } } } }, metrics: '' };

async function open(browser, { virtual = RELEVE, rust = false, theme, lang = 'fr', width = 1280, height = 1000, mobile = false } = {}) {
  const ctx = await browser.newContext({ viewport: { width, height }, deviceScaleFactor: mobile ? 2 : 1, isMobile: mobile, hasTouch: mobile, locale: lang === 'en' ? 'en-GB' : 'fr-FR' });
  const page = await ctx.newPage();
  const errors = [], foreign = [], calls = [];
  page.on('pageerror', (e) => errors.push(String(e.stack || e)));
  page.on('console', (m) => { if (m.type() === 'error' && !/WebSocket|ws:\/\/|Failed to load resource/.test(m.text())) errors.push(m.text()); });
  await page.addInitScript(([th, lg]) => { try { localStorage.setItem('rtkc.lang', lg); if (th) localStorage.setItem('rtkc.theme', th); } catch { /* ignoré */ } }, [theme, lang]);
  await page.route('**/*', async (route) => {
    const u = new URL(route.request().url());
    if (u.origin !== ORIGIN) { foreign.push(u.href); return route.abort(); }
    const p = u.pathname;
    const file = (rel) => route.fulfill({ status: 200, contentType: MIME[path.extname(rel)] || 'application/octet-stream', body: fs.readFileSync(path.join(STATIC, rel)) });
    if (HUB_C && !rust && (p === '/' || p.startsWith('/i18n/') || p === '/api/v1/caster/virtual')) {
      const headers = p.startsWith('/api/') && HUB_C_TOKEN ? { authorization: 'Bearer ' + HUB_C_TOKEN } : {};
      const resp = await route.fetch({ url: HUB_C + p + u.search, headers });
      if (p.startsWith('/api/')) calls.push(p);
      return route.fulfill({ response: resp });
    }
    if (p === '/') return file('index.html');
    if (p === '/charte.css') return route.fulfill({ status: 200, contentType: MIME['.css'], body: fs.readFileSync(path.join(__dirname, '../crates/charte/charte.css')) });
    if (p === '/health') return route.fulfill({ json: { auth: 'off', status: 'ok' } });
    if (p.startsWith('/i18n/') || p.startsWith('/vendor/')) {
      const rel = decodeURIComponent(p.slice(1));
      if (rel.includes('..') || !fs.existsSync(path.join(STATIC, rel))) return route.fulfill({ status: 404, body: '' });
      return file(rel);
    }
    if (p.startsWith('/api/v1/')) {
      const k = p.slice(7);
      calls.push(k);
      if (k === '/me') return route.fulfill({ json: { id: 1, username: 'essai', role: 'admin', auth: 'off' } });
      if (k === '/caster/status') return route.fulfill({ json: STATUS });
      if (k === '/bases') return route.fulfill({ json: { items: [{ mountpoint: 'LYON1' }], total: 1 } });
      // Hub Rust : route inconnue de l'API (json_not_found d'axum).
      if (k === '/caster/virtual') return rust ? route.fulfill({ status: 404, json: { error: 'not found', code: 'not_found' } }) : route.fulfill({ json: virtual });
      return route.fulfill({ json: k.endsWith('s') ? [] : {} });
    }
    return route.fulfill({ status: 404, body: '' });
  });
  await page.goto(ORIGIN + '/#/caster/virtuels');
  return { ctx, page, errors, foreign, calls };
}
const ready = (page) => page.waitForFunction(() => { const e = document.querySelector('#cs-near'); return e && !e.querySelector('.skel') && e.textContent.trim().length > 0; }, null, { timeout: 30000 });
const rows = (page, sel) => page.$$eval(`${sel} tbody tr`, (trs) => trs.map((tr) => [...tr.children].map((td) => td.textContent.replace(/\s+/g, ' ').trim())));
const noHScroll = (page) => page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth + 1);
const toasts = (page) => page.$$eval('.toasts > *', (ts) => ts.map((t) => t.textContent.trim()));
async function shot(page, name, full = false) {
  // En-têtes collants remis à leur place, messages fugitifs masqués.
  await page.addStyleTag({ content: '.top, .tabs { position: static !important; } .toasts { display: none !important; }' });
  await page.waitForTimeout(200);
  if (full) await page.screenshot({ path: path.join(OUT, name), fullPage: true });
  else await (await page.$('#cs-near')).screenshot({ path: path.join(OUT, name) });
}

(async () => {
  const browser = await chromium.launch();
  let checks = 0;
  try {
    // 1. Ordinateur, thème clair : les trois tableaux, lus comme le propriétaire les lit.
    let { ctx, page, errors, foreign, calls } = await open(browser, { theme: 'light' });
    await ready(page);
    assert.equal(await page.$eval('#pt-virtuels', (a) => a.getAttribute('aria-selected')), 'true'); checks++;
    const mps = await rows(page, '#near-mps');
    if (!HUB_C) {
      assert.deepEqual(mps.map((r) => r[0]), ['NEAR', 'NEAR4', 'VBS']); checks++;
      assert.match(mps[0][1], /^NEAR base la plus proche$/); checks++;
      assert.match(mps[1][1], /^NEAR4 base la plus proche, en MSM4$/); checks++;
      assert.match(mps[1][3], /conversion MSM7 → MSM4 \(1077, 1087, 1097, 1127\)/); checks++;
      assert.match(mps[1][3], /transmis : 1005, 1006, 1033/); checks++;
      assert.match(mps[0][3], /tel quel/); checks++;
      assert.match(mps[2][1], /^VBS station virtuelle$/); checks++;
      assert.equal(mps[2][2], 'non publié'); checks++;
      assert.deepEqual(mps.map((r) => r[4]), ['3', '1', '2']); checks++;
      const rv = await rows(page, '#near-rovers');
      assert.equal(rv.length, 6); checks++;
      assert.deepEqual(rv.map((r) => r[2]), ['base', 'base', 'base', 'VBS', 'base', 'aucune']); checks++;
      assert.deepEqual(rv.map((r) => r[7]), ['—', 'base plus proche', 'base partie', 'VBS', 'repli VBS', '—']); checks++;
      assert.deepEqual(rv.map((r) => r[3]), ['LYON1', 'VIENNE', 'BOURGOIN', '—', 'LYON1', '—']); checks++;
      assert.equal(rv[2][4], '31,7 km'); checks++;
      assert.equal(rv[0][5], 'il y a 1 h'); assert.equal(rv[2][5], 'il y a 1 min'); assert.equal(rv[5][5], '—'); checks += 3;
      assert.deepEqual(rv.map((r) => r[6]), ['0', '2', '1', '1', '3', '0']); checks++;
      assert.equal(rv[5][8], 'jérôme'); checks++;
      // aucune position ni adresse : pas de colonne, rien de tel dans le texte
      assert.doesNotMatch(await page.$eval('#near-rovers thead', (e) => e.textContent), /Position|Adresse|IP|Latitude/); checks++;
      const bs = await rows(page, '#near-bases');
      assert.deepEqual(bs.map((r) => r[1]), ['oui', 'non hors sourcetable', 'oui', 'non sans position', 'non no-near', 'non SSR', 'oui', 'non ligne virtuelle']); checks++;
      assert.deepEqual(bs.map((r) => r[2]), ['1', '0', '4', '0', '2', '1', '1', '0']); checks++;
      assert.equal(await page.$eval('#near-bases tbody tr:nth-child(4) [title]', (e) => e.getAttribute('title')), 'position de la ligne STR illisible ou hors bornes'); checks++;
      assert.equal(await page.$eval('#near-bases tbody tr a', (a) => a.getAttribute('href')), '#/bases/BOURGOIN'); checks++;
      const tiles = await page.$$eval('#cs-near .tile', (ts) => ts.map((e) => [...e.querySelectorAll('.lbl, .val, .sub span')].map((x) => x.textContent.replace(/\s+/g, ' ').trim()).join(' | ')));
      assert.equal(tiles[1], 'Rovers sur un point virtuel | 6 | servis par une base 4 | par le VBS 1 | sans source 1'); checks++;
      assert.match(tiles[2], /^Bases candidates NEAR \| 3 sur 8 \| relevé il y a \d s$/); checks++;
    } else {
      // Relevé réel du hub C (faux caster de l'essai de bout en bout) : forme seulement.
      assert.ok(mps.length >= 1, 'au moins un point virtuel relevé par le hub C'); checks++;
    }
    assert.ok(await noHScroll(page), 'défilement horizontal'); checks++;
    await shot(page, '1-near-clair.png');
    await shot(page, '2-near-clair-page.png', true);
    assert.deepEqual(errors, [], errors.join('\n')); assert.deepEqual(foreign, [], foreign.join('\n')); checks += 2;
    // Relu toutes les 5 s quand l'onglet est ouvert.
    const n0 = calls.filter((c) => /caster\/virtual$/.test(c)).length;
    await page.waitForTimeout(5600);
    assert.ok(calls.filter((c) => /caster\/virtual$/.test(c)).length > n0, 'relecture à 5 s'); checks++;
    await ctx.close();
    if (HUB_C) { console.log(`PASS ${checks} vérifications (page et /api/v1/caster/virtual servis par le hub C ${HUB_C}) ; captures dans ${OUT}`); return; }

    // 2. Thème sombre.
    ({ ctx, page, errors, foreign } = await open(browser, { theme: 'dark' }));
    await ready(page);
    const bg = await page.evaluate(() => getComputedStyle(document.body).backgroundColor);
    assert.notEqual(bg, 'rgb(255, 255, 255)'); checks++;
    await shot(page, '3-near-sombre.png');
    assert.deepEqual(errors, [], errors.join('\n')); checks++;
    await ctx.close();

    // 3. Téléphone (clair et sombre) : pas de défilement horizontal de la page, tableaux défilants.
    for (const theme of ['light', 'dark']) {
      ({ ctx, page, errors, foreign } = await open(browser, { theme, width: 390, height: 844, mobile: true }));
      await ready(page);
      assert.ok(await noHScroll(page), 'défilement horizontal sur téléphone (' + theme + ')'); checks++;
      assert.equal(await page.$eval('#near-rovers .tbl-wrap', (e) => getComputedStyle(e).overflowX), 'auto'); checks++;
      await shot(page, `4-near-telephone-${theme === 'light' ? 'clair' : 'sombre'}.png`, true);
      assert.deepEqual(errors, [], errors.join('\n')); checks++;
      await ctx.close();
    }

    // 4. Anglais.
    ({ ctx, page, errors, foreign } = await open(browser, { theme: 'light', lang: 'en' }));
    await ready(page);
    const txt = await page.$eval('#cs-near', (e) => e.textContent.replace(/\s+/g, ' '));
    for (const w of ['Virtual mountpoints', 'Served by', 'Last reason', 'nearer base', 'base gone', 'VBS fallback', 'not in sourcetable', 'virtual line', 'no position', 'NEAR candidate', 'nearest base, in MSM4', 'virtual station', 'passed through', 'not published']) { assert.ok(txt.includes(w), w); checks++; }
    for (const w of ['base partie', 'repli VBS', 'hors sourcetable', 'Servi par', 'Bascules', 'Dernière raison', 'station virtuelle', 'non publié', 'il y a']) { assert.ok(!txt.includes(w), w); checks++; }
    assert.equal(await page.$eval('#pt-virtuels', (a) => a.textContent.trim()), 'Virtual mountpoints (NEAR)'); checks++;
    await shot(page, '5-near-anglais.png');
    assert.deepEqual(errors, [], errors.join('\n')); checks++;
    await ctx.close();

    // 5. Caster sans la fonction (404 du caster) : « non disponible avec ce caster ».
    ({ ctx, page, errors, foreign } = await open(browser, { theme: 'light', virtual: { state: 'absent', at, checked_at: at, error: null, error_at: null } }));
    await ready(page);
    assert.match(await page.$eval('#near-state', (e) => e.textContent), /Non disponible avec ce caster/); checks++;
    assert.equal(await page.$('#near-rovers'), null); checks++;
    await shot(page, '6-caster-sans-fonction.png');
    assert.deepEqual(errors, [], errors.join('\n')); assert.deepEqual(await toasts(page), []); checks += 2;
    await ctx.close();

    // 6. Hub Rust : la route n'existe pas (404) → « disponible avec le hub C », sans message d'erreur.
    ({ ctx, page, errors, foreign } = await open(browser, { theme: 'light', rust: true }));
    await ready(page);
    assert.match(await page.$eval('#near-rust', (e) => e.textContent), /Disponible avec le hub C/); checks++;
    assert.deepEqual(await toasts(page), []); checks++;
    assert.equal(await page.$('#cs-near .note.crit'), null); checks++;
    // Le reste de l'écran Caster fonctionne.
    await page.click('#pt-sources'); await page.waitForSelector('#cs-status .tiles');
    assert.match(await page.$eval('#cs-status', (e) => e.textContent), /joignable/); checks++;
    await page.click('#pt-virtuels'); await page.waitForTimeout(100);
    await shot(page, '7-hub-rust.png');
    assert.deepEqual(errors, [], errors.join('\n')); assert.deepEqual(foreign, [], foreign.join('\n')); checks += 2;
    await ctx.close();
    // Hub Rust en anglais.
    ({ ctx, page, errors } = await open(browser, { theme: 'dark', rust: true, lang: 'en' }));
    await ready(page);
    assert.match(await page.$eval('#near-rust', (e) => e.textContent), /Available with the C hub/); checks++;
    await ctx.close();

    // 7. Caster injoignable au dernier tour : le dernier relevé réussi reste, avec la raison et sa date.
    ({ ctx, page, errors } = await open(browser, { theme: 'light', virtual: { ...RELEVE, state: 'error', error: 'réponse HTTP 500 du caster', error_at: ago(4), at: ago(600) } }));
    await ready(page);
    const note = await page.$eval('#near-state', (e) => e.textContent.replace(/\s+/g, ' '));
    assert.match(note, /Relevé impossible il y a 4 s : réponse HTTP 500 du caster\. Données du dernier relevé réussi, il y a 10 min\./); checks++;
    assert.equal((await rows(page, '#near-rovers')).length, 6); checks++;
    await shot(page, '8-releve-en-erreur.png');
    await ctx.close();
    ({ ctx, page, errors } = await open(browser, { theme: 'light', lang: 'en', virtual: { state: 'error', error: 'accès refusé par le caster (HTTP 401) : vérifier le compte d\'administration', error_at: ago(4) } }));
    await ready(page);
    assert.match(await page.$eval('#near-state', (e) => e.textContent.replace(/\s+/g, ' ')), /Reading failed 4 s ago : access refused by the caster \(HTTP 401\): check the administration account\./); checks++;
    assert.ok(await page.$('#cs-near .note.crit')); checks++;
    await ctx.close();

    // 8. Premier relevé pas encore fait ; liste coupée par le caster.
    ({ ctx, page, errors } = await open(browser, { theme: 'light', virtual: { state: 'pending' } }));
    await ready(page);
    assert.match(await page.$eval('#near-state', (e) => e.textContent), /Premier relevé/); checks++;
    await ctx.close();
    ({ ctx, page, errors } = await open(browser, { theme: 'light', virtual: { ...RELEVE, truncated: true, rovers_total: 12000 } }));
    await ready(page);
    assert.match(await page.$eval('#cs-near', (e) => e.textContent.replace(/\s+/g, ' ')), /Liste coupée par le caster \(trop de lignes\) : 3 points sur 3, 6 rovers sur 12 000/); checks++;
    assert.deepEqual(errors, [], errors.join('\n')); checks++;
    await ctx.close();
  } finally {
    await browser.close();
  }
  console.log(`PASS ${checks} vérifications de l'écran Caster › Points virtuels dans Chromium (hub simulé, hub Rust simulé, données d'essai) ; captures dans ${OUT}`);
})().catch((e) => { console.error(e); process.exitCode = 1; });
