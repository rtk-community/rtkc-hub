// Écran VBS : carte de couverture sur fonds administratifs (ECharts embarqué), dans un vrai navigateur.
// Le hub est simulé : la page et ses fichiers sont lus dans crates/hub/static, l'API répond avec les
// données d'essai de scripts/vbs-carte-essai.cjs (réseau fictif). Toute requête vers un autre serveur
// fait échouer l'essai. Captures d'écran dans le dossier donné (par défaut : captures-vbs-carte/).
// Usage : node scripts/test-hub-vbs-carte.cjs [dossier des captures]   (Playwright et Chromium installés)
// HUB_C=http://127.0.0.1:PORT : la page et ses fichiers (/, /vendor, /geo, /i18n, /charte.css) viennent
// d'un vrai hub C lancé à cette adresse (routes /vendor/echarts et /geo propres au C) ; l'API reste simulée.
// Le cas « sans ECharts » simule toujours le hub Rust, qui n'a pas ces routes (404 sans corps).
const fs = require('fs'), path = require('path'), assert = require('assert');
const { chromium } = require('playwright');
const essai = require('./vbs-carte-essai.cjs');
const STATIC = path.join(__dirname, '../crates/hub/static');
const OUT = path.resolve(process.argv[2] || 'captures-vbs-carte');
const ORIGIN = 'http://hub.essai';
const HUB_C = process.env.HUB_C || '';
let servisParLeHubC = 0;
const parLeHubC = new Set();
fs.mkdirSync(OUT, { recursive: true });
const MIME = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.json': 'application/json; charset=utf-8', '.css': 'text/css; charset=utf-8', '.png': 'image/png' };

async function open(browser, { echarts = true, theme, lang = 'fr', width = 1280, height = 1000, mobile = false } = {}) {
  const ctx = await browser.newContext({ viewport: { width, height }, deviceScaleFactor: mobile ? 2 : 1, isMobile: mobile, hasTouch: mobile, locale: lang === 'en' ? 'en-GB' : 'fr-FR' });
  const page = await ctx.newPage();
  const errors = [], foreign = [];
  page.on('pageerror', (e) => errors.push(String(e)));
  page.on('console', (m) => { if (m.type() === 'error' && !/WebSocket|ws:\/\/|Failed to load resource/.test(m.text())) errors.push(m.text()); });
  await page.addInitScript(([th, lg]) => { try { localStorage.setItem('rtkc.lang', lg); if (th) localStorage.setItem('rtkc.theme', th); } catch { /* ignoré */ } }, [theme, lang]);
  await page.route('**/*', async (route) => {
    const u = new URL(route.request().url());
    if (u.origin !== ORIGIN) { foreign.push(u.href); return route.abort(); }
    const p = u.pathname;
    const file = (rel) => route.fulfill({ status: 200, contentType: MIME[path.extname(rel)] || 'application/octet-stream', body: fs.readFileSync(path.join(STATIC, rel)) });
    if (p === '/') return file('index.html');
    if (p === '/charte.css') return route.fulfill({ status: 200, contentType: MIME['.css'], body: fs.readFileSync(path.join(__dirname, '../crates/charte/charte.css')) });
    if (p === '/health') return route.fulfill({ json: { auth: 'off', status: 'ok' } });
    // Sans « echarts » : le hub Rust, qui n'a pas ces routes (404 sans corps, comme axum).
    if (!echarts && (p.startsWith('/vendor/echarts/') || p.startsWith('/geo/'))) return route.fulfill({ status: 404, body: '' });
    if (HUB_C && (p === '/' || p === '/charte.css' || p.startsWith('/i18n/') || p.startsWith('/geo/') || p.startsWith('/vendor/'))) {
      const resp = await route.fetch({ url: HUB_C + p + u.search });
      servisParLeHubC++;
      if (resp.status() === 200) parLeHubC.add(p.split('/').slice(0, 3).join('/'));
      return route.fulfill({ response: resp });
    }
    if (p.startsWith('/i18n/') || p.startsWith('/geo/') || p.startsWith('/vendor/')) {
      const rel = decodeURIComponent(p.slice(1));
      if (rel.includes('..') || !fs.existsSync(path.join(STATIC, rel))) return route.fulfill({ status: 404, body: '' });
      return file(rel);
    }
    if (p.startsWith('/api/v1/')) {
      const k = p.slice(7);
      if (k === '/vbs/decide') return route.fulfill({ json: { tile: 'H970C-60', served: true, rule: 'R2', reason: 'homogeneous UM980 cluster', nearest_km: 24, bases: [], raw: 'R2 SERVE: homogeneous UM980 cluster (nearest base 24.0 km)' } });
      if (k in essai.api) return route.fulfill({ json: essai.api[k] });
      return route.fulfill({ json: k.endsWith('s') ? [] : {} });
    }
    return route.fulfill({ status: 404, body: '' });
  });
  await page.goto(ORIGIN + '/#/vbs/couverture');
  return { ctx, page, errors, foreign };
}
const mapReady = (page) => page.waitForFunction(() => { const c = S.vbs.chart; return c && !c.isDisposed() && document.querySelector('#vbs-cov canvas') && document.querySelector('#vbs-terr .crumbs'); }, null, { timeout: 30000 });
const crumbs = (page) => page.$eval('#vbs-terr .crumbs', (e) => e.textContent.replace(/\s*›\s*/g, ' › ').replace(/\s+/g, ' ').trim());
const nums = (page) => page.$$eval('#vbs-terr-sum .vbs-nums > div', (ds) => Object.fromEntries(ds.map((d) => [d.querySelector('span').textContent.trim(), d.querySelector('b').textContent.trim()])));
const settle = (page) => page.waitForTimeout(400);
// Calcul indépendant de la page : tuiles dont le centre ou un sommet tombe dans un territoire.
const geo = (rel) => JSON.parse(fs.readFileSync(path.join(STATIC, 'geo', rel), 'utf8'));
function inside(geom, x, y) {
  const polys = geom.type === 'Polygon' ? [geom.coordinates] : geom.coordinates;
  const ring = (r) => { let c = false; for (let i = 0, j = r.length - 1; i < r.length; j = i++) { const [a, b] = r[i], [d, e] = r[j]; if ((b > y) !== (e > y) && x < ((d - a) * (y - b)) / (e - b) + a) c = !c; } return c; };
  return polys.some((p) => ring(p[0]) && !p.slice(1).some(ring));
}
function hexa(t) {
  const r = 15 / Math.SQRT2, out = [[t.clon, t.clat]];
  for (let k = 0; k < 6; k++) { const a = Math.PI / 6 + (k * Math.PI) / 3; out.push([t.clon + (r * Math.cos(a)) / (111.32 * Math.cos((t.clat * Math.PI) / 180)), t.clat - (r * Math.sin(a)) / 111.32]); }
  return out;
}
const countIn = (features, list) => list.filter((t) => hexa(t).some(([x, y]) => [].concat(features).some((f) => inside(f.geometry, x, y))));
async function shot(page, name, sel = '#vbs-cov') {
  // En-têtes collants remis à leur place, messages fugitifs masqués : la carte entière sur la capture.
  await page.addStyleTag({ content: '.top, .tabs { position: static !important; } .toasts { display: none !important; }' });
  const card = await page.$(`${sel}`);
  await (await card.evaluateHandle((e) => e.closest('section'))).asElement().screenshot({ path: path.join(OUT, name) });
}
// Pixel à l'écran d'une position (lon, lat) de la carte.
const pixel = (page, lon, lat) => page.evaluate(([x, y]) => { const r = document.querySelector('#vbs-cov').getBoundingClientRect(); const [px, py] = S.vbs.chart.convertToPixel({ geoIndex: 0 }, [x, y]); return [r.left + px, r.top + py]; }, [lon, lat]);

(async () => {
  const browser = await chromium.launch();
  let checks = 0;
  try {
    // 1. Ordinateur, thème clair : premier affichage sur le pays qui a le plus de tuiles (France).
    let { ctx, page, errors, foreign } = await open(browser, { theme: 'light' });
    await mapReady(page); await settle(page);
    assert.match(await crumbs(page), /Monde › Europe › France/); checks++;
    const n0 = await nums(page);
    const fr = countIn(geo('pays/FRA.json').features, essai.tiles); // la France : ses régions (IGN)
    assert.ok(fr.length > 200 && fr.length < essai.tiles.length, 'des tuiles d\'essai sont en mer'); checks++;
    assert.equal(n0['tuiles dans France'], String(fr.length)); checks++;
    assert.equal(n0['servies par VBS'], String(fr.filter((t) => t.served).length)); checks++;
    assert.equal(n0['RTK direct (base proche)'], String(fr.filter((t) => t.rule === 'R1').length)); checks++;
    assert.equal(n0['sans VBS'], String(fr.filter((t) => !t.served && t.rule !== 'R1').length)); checks++;
    assert.equal(n0.bases, String(essai.bases.length)); checks++;
    assert.equal(n0.sondes, '2'); checks++;
    const opt = await page.evaluate(() => { const o = S.vbs.chart.getOption(); return { tiles: o.series[0].data.length, map: o.geo[0].map, regions: o.geo[0].regions.length }; });
    assert.equal(opt.tiles, essai.tiles.length); checks++;
    assert.equal(opt.map, 'vbs:FRA:'); checks++;
    assert.match(await page.$eval('#vbs-cov-legend', (e) => e.textContent), /servie par VBS/); checks++;
    await shot(page, '1-france-clair.png');

    // 2. Liste « Région » : Bretagne → départements, chiffres du territoire.
    await page.selectOption('select[data-lvl=reg]', '53'); await mapReady(page);
    await page.waitForFunction(() => /Bretagne/.test(document.querySelector('#vbs-terr .crumbs').textContent)); await settle(page);
    const deps = await page.$$eval('select[data-lvl=dep] option', (os) => os.map((o) => o.value).filter(Boolean));
    assert.deepEqual(deps.sort(), ['22', '29', '35', '56']); checks++;
    const nb = await nums(page);
    assert.equal(nb['tuiles dans Bretagne'], String(countIn(geo('pays/FRA.json').features.find((f) => f.properties.id === '53'), essai.tiles).length)); checks++;
    await shot(page, '2-bretagne-clair.png');

    // 3. Clic sur un département de la carte (Finistère, à l'ouest de Brest, hors des tuiles ? non : une tuile) :
    //    le clic sur une tuile remplit le formulaire de décision.
    const t0 = essai.tiles.find((t) => t.served && t.clon < -3.9 && t.clat > 48.2);
    const [x0, y0] = await pixel(page, t0.clon, t0.clat);
    await page.mouse.move(x0, y0); await settle(page);
    assert.match(await page.evaluate(() => document.querySelector('#vbs-cov').textContent), new RegExp(t0.tile)); checks++; // infobulle
    await shot(page, '3-infobulle-tuile.png');
    await page.mouse.click(x0, y0);
    assert.equal(await page.inputValue('form[data-form=vbs-decide] input[name=lat]'), t0.clat.toFixed(5)); checks++;
    assert.equal(await page.inputValue('form[data-form=vbs-decide] input[name=lon]'), t0.clon.toFixed(5)); checks++;

    // 4. Département par la liste, puis remonter au monde par le fil d'Ariane.
    await page.selectOption('select[data-lvl=dep]', '22');
    await page.waitForFunction(() => /Côtes-d.Armor/.test(document.querySelector('#vbs-terr .crumbs').textContent)); await settle(page);
    assert.equal((await nums(page))["tuiles dans Côtes-d'Armor"], String(countIn(geo('fr/53.json').features.find((f) => f.properties.id === '22'), essai.tiles).length)); checks++;
    await shot(page, '4-departement-clair.png');
    await page.click('#vbs-terr .crumbs button[data-lvl=""]');
    await page.waitForFunction(() => /^Monde$/.test(document.querySelector('#vbs-terr .crumbs').textContent.trim())); await settle(page);
    await shot(page, '5-monde-clair.png');
    // Clic sur le Brésil (sans tuile) : on descend d'un niveau, au continent.
    const [bx, by] = await pixel(page, -50, -10);
    await page.mouse.click(bx, by);
    await page.waitForFunction(() => /Amérique du Sud/.test(document.querySelector('#vbs-terr .crumbs').textContent)); checks++;
    // Puis sur le Brésil encore : le pays.
    await settle(page);
    const [bx2, by2] = await pixel(page, -50, -10);
    await page.mouse.click(bx2, by2);
    await page.waitForFunction(() => /Brésil/.test(document.querySelector('#vbs-terr .crumbs').textContent)); checks++;
    assert.equal((await nums(page))['tuiles dans Brésil'], '0'); checks++;
    // Le choix est gardé dans le navigateur.
    assert.match(await page.evaluate(() => localStorage.getItem('rtkc.vbs.territoire')), /BRA/); checks++;
    assert.deepEqual(errors, [], errors.join('\n')); assert.deepEqual(foreign, [], foreign.join('\n')); checks += 2;
    await ctx.close();

    // 5. Thème sombre, puis passage au clair sans recharger : les couleurs suivent.
    ({ ctx, page, errors, foreign } = await open(browser, { theme: 'dark' }));
    await mapReady(page); await settle(page);
    const bgDark = await page.evaluate(() => S.vbs.chart.getOption().backgroundColor);
    assert.equal(bgDark, await page.evaluate(() => getComputedStyle(document.documentElement).getPropertyValue('--page').trim()), 'fond de la carte = couleur de la page en sombre'); checks++;
    await shot(page, '6-france-sombre.png');
    await page.selectOption('select[data-change=vbs-cov-mode]', 'precision'); await settle(page);
    assert.match(await page.$eval('#vbs-cov-legend', (e) => e.textContent), /1,5 à 2,5 cm/); checks++;
    await shot(page, '7-precision-sombre.png');
    await page.evaluate(() => { document.documentElement.dataset.theme = 'light'; });
    await page.waitForFunction((d) => S.vbs.chart.getOption().backgroundColor !== d, bgDark); checks++;
    assert.deepEqual(errors, [], errors.join('\n')); assert.deepEqual(foreign, [], foreign.join('\n')); checks += 2;
    await ctx.close();

    // 6. Téléphone : pas de défilement horizontal, filtres utilisables.
    ({ ctx, page, errors, foreign } = await open(browser, { theme: 'light', width: 390, height: 844, mobile: true }));
    await mapReady(page); await settle(page);
    assert.ok(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth + 1), 'défilement horizontal sur téléphone'); checks++;
    await shot(page, '8-telephone.png');
    assert.deepEqual(errors, [], errors.join('\n')); checks++;
    await ctx.close();

    // 7. Anglais.
    ({ ctx, page, errors, foreign } = await open(browser, { theme: 'light', lang: 'en' }));
    await mapReady(page); await settle(page);
    const legend = await page.$eval('#vbs-cov-legend', (e) => e.textContent);
    assert.match(legend, /served by VBS/); assert.doesNotMatch(legend, /servie par VBS|sans VBS|sonde/); checks++;
    const sumTxt = await page.$eval('#vbs-terr-sum', (e) => e.textContent);
    assert.match(sumTxt, /tiles in France/); assert.doesNotMatch(sumTxt, /tuiles|servies|sondes|bases proche/); checks++;
    assert.deepEqual(await page.$$eval('#vbs-terr label', (ls) => ls.map((l) => l.firstChild.textContent.trim())), ['Continent', 'Country', 'Region or state', 'Department']); checks++;
    assert.match(await crumbs(page), /^World › Europe › France$/); checks++;
    await shot(page, '9-anglais.png');
    assert.deepEqual(errors, [], errors.join('\n')); checks++;
    await ctx.close();

    // 8. Hub qui ne sert pas encore ECharts ni les fonds (route absente) : ancienne carte, sans erreur.
    ({ ctx, page, errors, foreign } = await open(browser, { theme: 'light', echarts: false }));
    await page.waitForSelector('#vbs-cov svg', { timeout: 30000 }); await settle(page);
    assert.match(await page.$eval('#vbs-terr', (e) => e.textContent), /Carte du monde indisponible/); checks++;
    assert.equal(await page.evaluate(() => S.vbs.chart), null); checks++;
    await shot(page, '10-sans-echarts.png');
    // Seuls messages admis : le refus par le navigateur des fichiers absents (empreinte non conforme).
    const other = errors.filter((e) => !/integrity|SRI's integrity checks failed/.test(e));
    assert.deepEqual(other, [], other.join('\n')); assert.deepEqual(foreign, [], foreign.join('\n')); checks += 2;
    await ctx.close();
  } finally {
    await browser.close();
  }
  if (HUB_C) for (const k of ['/vendor/echarts', '/geo/pays', '/geo/fr', '/geo/index.json', '/geo/monde.json']) assert.ok(parLeHubC.has(k), k + ' non servi par le hub C : ' + [...parLeHubC]);
  console.log(`PASS ${checks} vérifications de la carte VBS dans Chromium (${HUB_C ? 'page et fichiers servis par le hub C ' + HUB_C + ' (' + servisParLeHubC + ' requêtes), API simulée' : 'hub simulé'}, données d'essai) ; captures dans ${OUT}`);
})().catch((e) => { console.error(e); process.exitCode = 1; });
