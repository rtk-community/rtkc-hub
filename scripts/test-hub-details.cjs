// SPDX-License-Identifier: AGPL-3.0-or-later
// Détails du design (docs/design/revue-details.md, lignes C5 et C8), dans un vrai navigateur.
// Le hub est simulé : la page et ses fichiers sont lus dans crates/hub/static, l'API répond avec
// des données d'essai. On coupe ensuite le hub (toute requête échoue) : le bandeau « Le hub ne
// répond plus » doit paraître une seule fois, donner l'heure des dernières valeurs, griser la
// page, puis s'effacer seul au retour du hub. Le cas « hub Rust » (GET /api/v1/caster/virtual en
// 404) doit montrer la carte « Disponible avec le hub C ». Toute requête vers un autre serveur
// fait échouer l'essai.
// Usage : node scripts/test-hub-details.cjs [dossier des captures]   (Playwright et Chromium installés)
const fs = require('fs'), path = require('path'), assert = require('assert');
const { chromium } = require('playwright');
const STATIC = path.join(__dirname, '../crates/hub/static');
const OUT = path.resolve(process.argv[2] || 'captures-details');
const ORIGIN = 'http://hub.essai';
fs.mkdirSync(OUT, { recursive: true });
const MIME = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript; charset=utf-8', '.json': 'application/json; charset=utf-8', '.css': 'text/css; charset=utf-8', '.png': 'image/png' };

async function open(browser, { lang = 'fr', theme = 'light', width = 1280, height = 900, hash = '#/caster/virtuels' } = {}) {
  const ctx = await browser.newContext({ viewport: { width, height }, locale: lang === 'en' ? 'en-GB' : 'fr-FR' });
  const page = await ctx.newPage();
  const errors = [], foreign = [], net = { down: false };
  page.on('pageerror', (e) => errors.push(String(e.stack || e)));
  page.on('console', (m) => { if (m.type() === 'error' && !/WebSocket|ws:\/\/|Failed to load resource|ERR_FAILED|net::/.test(m.text())) errors.push(m.text()); });
  await page.addInitScript(([th, lg]) => { try { localStorage.setItem('rtkc.lang', lg); localStorage.setItem('rtkc.theme', th); } catch { /* ignoré */ } }, [theme, lang]);
  await page.route('**/*', async (route) => {
    const u = new URL(route.request().url());
    if (u.origin !== ORIGIN) { foreign.push(u.href); return route.abort(); }
    const p = u.pathname;
    if (net.down && (p === '/health' || p.startsWith('/api/'))) return route.abort('connectionrefused');
    const file = (rel) => route.fulfill({ status: 200, contentType: MIME[path.extname(rel)] || 'application/octet-stream', body: fs.readFileSync(path.join(STATIC, rel)) });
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
      if (k === '/me') return route.fulfill({ json: { id: 1, username: 'essai', role: 'admin', auth: 'off' } });
      if (k === '/caster/status') return route.fulfill({ json: { up: true, mem: {}, nodes: {}, livesources: {} } });
      if (k === '/bases') return route.fulfill({ json: { items: [], total: 0 } });
      if (k === '/caster/virtual') return route.fulfill({ status: 404, json: { error: 'not found', code: 'not_found' } }); // hub Rust
      return route.fulfill({ json: k.endsWith('s') ? [] : {} });
    }
    return route.fulfill({ status: 404, body: '' });
  });
  await page.goto(ORIGIN + '/' + hash);
  return { ctx, page, errors, foreign, net };
}
const text = (page, sel) => page.$eval(sel, (e) => e.textContent.replace(/\s+/g, ' ').trim());
const noHScroll = (page) => page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth + 1);
const critToasts = (page) => page.$$eval('.toasts > *', (ts) => ts.map((t) => t.textContent.trim()).filter((t) => /injoignable|unreachable/.test(t)).length);
// Contraste WCAG du texte d'un élément avec le fond opaque le plus proche.
const contrast = (page, sel) => page.$eval(sel, (el) => {
  const rgb = (c) => { const m = c.match(/[\d.]+/g).map(Number); return { r: m[0], g: m[1], b: m[2], a: m.length > 3 ? m[3] : 1 }; };
  const lum = ({ r, g, b }) => { const f = (v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; }; return 0.2126 * f(r) + 0.7152 * f(g) + 0.0722 * f(b); };
  // color-mix() est rendu par le navigateur : on lit la couleur calculée par un canevas.
  const cv = document.createElement('canvas').getContext('2d');
  const solid = (c) => { cv.clearRect(0, 0, 1, 1); cv.fillStyle = '#000'; cv.fillStyle = c; cv.fillRect(0, 0, 1, 1); const d = cv.getImageData(0, 0, 1, 1).data; return { r: d[0], g: d[1], b: d[2], a: d[3] / 255 }; };
  const layers = [];
  for (let e = el; e; e = e.parentElement) { const c = solid(getComputedStyle(e).backgroundColor); if (c.a > 0) layers.push(c); if (c.a >= 0.999) break; }
  let bg = { r: 255, g: 255, b: 255 };
  for (const c of layers.reverse()) bg = { r: c.r * c.a + bg.r * (1 - c.a), g: c.g * c.a + bg.g * (1 - c.a), b: c.b * c.a + bg.b * (1 - c.a) };
  const fg = rgb(getComputedStyle(el).color), a = lum(fg), b = lum(bg);
  return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
});

(async () => {
  const browser = await chromium.launch();
  let checks = 0;
  try {
    for (const [lang, theme, width] of [['fr', 'light', 1280], ['en', 'dark', 360]]) {
      const { ctx, page, errors, foreign, net } = await open(browser, { lang, theme, width });
      // C8 : carte « Disponible avec le hub C », qui dit pourquoi.
      await page.waitForSelector('#near-rust', { timeout: 30000 });
      assert.equal(await page.$eval('#near-rust', (e) => e.classList.contains('hubc')), true); checks++;
      assert.match(await text(page, '#near-rust .hubc-tag'), lang === 'fr' ? /^Disponible avec le hub C$/ : /^Available with the C hub$/); checks++;
      assert.match(await text(page, '#near-rust p'), lang === 'fr' ? /Rien n’est en panne/ : /Nothing is broken/); checks++;
      assert.equal(await page.$eval('#near-rust', (e) => getComputedStyle(e).borderTopStyle), 'dashed'); checks++;
      assert(await contrast(page, '#near-rust .hubc-tag') >= 4.5, 'contraste de l’étiquette'); checks++;
      assert(await contrast(page, '#near-rust p') >= 4.5, 'contraste de la phrase'); checks++;
      assert.equal(await noHScroll(page), true); checks++; // la page tient dans l'écran, 360 px compris
      // Bouton principal : texte blanc lisible (4,5:1) au repos et au survol, en clair comme en sombre.
      await page.evaluate(() => document.querySelector('#view').insertAdjacentHTML('beforeend', '<p><button type="button" class="btn primary" id="essai-bp">Essai</button></p>'));
      assert(await contrast(page, '#essai-bp') >= 4.5, 'contraste du bouton principal'); checks++;
      await page.hover('#essai-bp'); await page.waitForTimeout(250);
      assert(await contrast(page, '#essai-bp') >= 4.5, 'contraste du bouton principal au survol'); checks++;
      await page.$eval('#essai-bp', (e) => e.parentElement.remove());
      await page.mouse.move(0, 0);
      // Animations (décision du 08/12/2026). Un grand chiffre qui change s'éclaire ; le même chiffre, non.
      const chg = await page.evaluate(() => {
        const box = document.createElement('div'); document.querySelector('#view').append(box);
        const tile = (v) => html`<div class="tile"><div class="val">${v}</div></div><p><input></p>`;
        setHTML(box, tile(12)); const first = box.querySelectorAll('.chg').length;
        setHTML(box, tile(12)); const same = box.querySelectorAll('.chg').length;
        setHTML(box, tile(13)); const changed = box.querySelectorAll('.chg').length;
        const anim = getComputedStyle(box.querySelector('.val')).animationName;
        box.remove();
        return { first, same, changed, anim };
      });
      assert.deepEqual(chg, { first: 0, same: 0, changed: 1, anim: 'chg' }); checks++;
      // Le trait de chargement existe, reste invisible au repos, et ne compte pas pour un lecteur d'écran.
      assert.equal(await page.$eval('#loadbar', (e) => e.getAttribute('aria-hidden') + '/' + getComputedStyle(e).opacity), 'true/0'); checks++;
      assert.equal(await page.evaluate(async () => { await api('/bases'); return document.body.classList.contains('busy'); }), false); checks++;
      assert.equal(await page.evaluate(() => { apiMark(1); const on = document.body.classList.contains('busy'); apiMark(-1); return on && !document.body.classList.contains('busy'); }), true); checks++;
      assert.equal(await page.$eval('#offline-banner', (e) => e.hidden), true); checks++;
      assert.equal(await page.$eval('#view', (e) => e.classList.contains('stale')), false); checks++;
      // Le hub tombe : trois appels échouent, un seul bandeau, un seul message fugitif.
      net.down = true;
      await page.evaluate(async () => { for (let i = 0; i < 3; i++) { try { await api('/bases'); } catch { /* attendu */ } } });
      assert.equal(await page.$eval('#offline-banner', (e) => e.hidden), false); checks++;
      assert.equal(await page.$eval('#offline-banner', (e) => e.getAttribute('role')), 'alert'); checks++;
      const banner = await text(page, '#offline-banner');
      assert.match(banner, lang === 'fr' ? /^Le hub ne répond plus\. Les valeurs à l’écran sont les dernières reçues, à \d\d:\d\d\. Nouvel essai automatique toutes les 5 secondes\. ?Réessayer$/
        : /^The hub is no longer answering\. The values on screen are the last ones received, at \d\d:\d\d\. Automatic retry every 5 seconds\. ?Try again$/); checks++;
      assert.equal(await page.$eval('#view', (e) => e.classList.contains('stale')), true); checks++;
      assert.equal(await critToasts(page), 1); checks++;
      // Le bandeau glisse du haut et la page passe au gris en fondu ; « réduire les animations » coupe les deux.
      assert.equal(await page.$eval('#offline-banner', (e) => getComputedStyle(e).animationName), 'drop'); checks++;
      assert.match(await page.$eval('#view', (e) => getComputedStyle(e).transitionProperty), /filter/); checks++;
      await page.emulateMedia({ reducedMotion: 'reduce' });
      assert(await page.$eval('#offline-banner', (e) => parseFloat(getComputedStyle(e).animationDuration)) < 0.001, 'animation coupée'); checks++;
      assert(await page.$eval('#view', (e) => parseFloat(getComputedStyle(e).transitionDuration)) < 0.001, 'fondu coupé'); checks++;
      await page.emulateMedia({ reducedMotion: 'no-preference' });
      // Bouton « animations » de la barre du haut : même effet, gardé dans le navigateur, et réversible.
      const motion = () => page.evaluate(() => ({ attr: document.documentElement.dataset.motion || '', pressed: document.querySelector('#motion-btn').getAttribute('aria-pressed'),
        kept: localStorage.getItem('rtkc.animations'), named: !!document.querySelector('#motion-btn').getAttribute('aria-label'),
        label: document.querySelector('#motion-btn').getAttribute('aria-label'), tip: document.querySelector('#motion-btn').title,
        cut: parseFloat(getComputedStyle(document.querySelector('#offline-banner')).animationDuration) < 0.001 || getComputedStyle(document.querySelector('#offline-banner')).animationName === 'none' }));
      const lab = (off) => lang === 'en' ? (off ? 'Animations: off' : 'Animations: on') : (off ? 'Animations : arrêtées' : 'Animations : activées');
      assert.deepEqual(await motion(), { attr: '', pressed: 'false', kept: null, named: true, label: lab(false), tip: lab(false), cut: false }); checks++;
      await page.click('#motion-btn');
      assert.deepEqual(await motion(), { attr: 'off', pressed: 'true', kept: 'off', named: true, label: lab(true), tip: lab(true), cut: true }); checks++;
      assert.equal(await page.$eval('#motion-btn', (e) => [e.textContent.trim(), getComputedStyle(e).textDecorationLine].join(' ')), '∿ line-through'); checks++;
      await page.click('#motion-btn');
      assert.deepEqual(await motion(), { attr: '', pressed: 'false', kept: 'on', named: true, label: lab(false), tip: lab(false), cut: false }); checks++;
      assert.equal(await page.$eval('#motion-btn', (e) => [e.textContent.trim(), getComputedStyle(e).textDecorationLine].join(' ')), '∿ none'); checks++;
      assert.equal(await noHScroll(page), true); checks++; // le bouton de plus tient dans l'en-tête, 360 px compris
      assert(await contrast(page, '#offline-banner span') >= 4.5, 'contraste du bandeau'); checks++;
      assert.equal(await noHScroll(page), true); checks++;
      await page.screenshot({ path: path.join(OUT, `hors-ligne-${lang}-${width}.png`) });
      // « Réessayer » pendant la panne : le bandeau reste.
      await page.click('#offline-banner [data-act=offline-retry]');
      await page.waitForTimeout(300);
      assert.equal(await page.$eval('#offline-banner', (e) => e.hidden), false); checks++;
      // Le hub revient : le bandeau s'efface seul (essai toutes les 5 s) et la page est relue.
      net.down = false;
      await page.waitForFunction(() => document.querySelector('#offline-banner').hidden, null, { timeout: 12000 });
      assert.equal(await page.$eval('#view', (e) => e.classList.contains('stale')), false); checks++;
      await page.waitForSelector('#near-rust', { timeout: 30000 }); checks++;
      // Déconnecté, une panne ne montre pas le bandeau (la page de connexion a son propre message).
      await page.evaluate(() => { S.user = null; setOffline(true); });
      assert.equal(await page.$eval('#offline-banner', (e) => e.hidden), true); checks++;
      assert.deepEqual(errors, [], errors.join('\n')); checks++;
      assert.deepEqual(foreign, [], 'requêtes vers un autre serveur'); checks++;
      await ctx.close();
    }
    console.log(`PASS ${checks} vérifications des détails du design dans Chromium (hub simulé) : bandeau « Le hub ne répond plus » et carte « Disponible avec le hub C », français et anglais, clair et sombre, 1280 et 360 px ; captures dans ${OUT}`);
  } finally { await browser.close(); }
})().catch((e) => { console.error(e); process.exit(1); });
