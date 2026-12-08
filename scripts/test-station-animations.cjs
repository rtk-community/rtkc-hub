// Bouton « animations » de la Station (common.js), dans Chromium, API simulée (rien ne sort de la machine) :
// signe ∿, barré quand les animations sont arrêtées, infobulle et libellé pour les lecteurs d'écran
// « Animations : activées » / « Animations : arrêtées » (en anglais « Animations: on » / « Animations: off »),
// choix gardé dans le navigateur, bouton qui tient dans la barre à 360 px.
const { chromium } = require('playwright');
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const UI = path.join(__dirname, '../crates/station-core/src/ui');
const CHARTE = path.join(__dirname, '../crates/charte/charte.css');

(async () => {
  const browser = await chromium.launch();
  let checks = 0;
  try {
    for (const [lang, width] of [['fr', 1280], ['en', 360]]) {
      const ctx = await browser.newContext({ viewport: { width, height: 800 } });
      const page = await ctx.newPage();
      const errors = [];
      page.on('pageerror', (e) => errors.push(String(e)));
      await page.addInitScript((lg) => { try { localStorage.setItem('rtkc.lang', lg); } catch { /* ignoré */ } }, lang);
      await page.route('**/*', (route) => {
        const u = new URL(route.request().url());
        if (u.hostname !== 'station.test') return route.abort();
        if (u.pathname === '/') return route.fulfill({ contentType: 'text/html', body: fs.readFileSync(path.join(UI, 'station.html')) });
        if (u.pathname.startsWith('/ui/')) {
          const f = u.pathname === '/ui/charte.css' ? CHARTE : path.join(UI, path.basename(u.pathname));
          if (!fs.existsSync(f)) return route.fulfill({ status: 404, body: '' });
          return route.fulfill({ contentType: f.endsWith('.js') ? 'text/javascript' : f.endsWith('.css') ? 'text/css' : 'application/json', body: fs.readFileSync(f) });
        }
        if (u.pathname === '/api/status') return route.fulfill({ json: {} });
        return route.fulfill({ status: 404, body: '' });
      });
      await page.goto('http://station.test/');
      await page.waitForSelector('#motion-btn');
      const lab = (off) => lang === 'en' ? (off ? 'Animations: off' : 'Animations: on') : (off ? 'Animations : arrêtées' : 'Animations : activées');
      const state = () => page.$eval('#motion-btn', (e) => ({
        sign: e.textContent.trim(), tip: e.title, label: e.getAttribute('aria-label'), pressed: e.getAttribute('aria-pressed'),
        strike: getComputedStyle(e).textDecorationLine, attr: document.documentElement.getAttribute('data-motion'), kept: localStorage.getItem('rtkc.animations') }));
      assert.deepEqual(await state(), { sign: '∿', tip: lab(false), label: lab(false), pressed: 'false', strike: 'none', attr: null, kept: null }); checks++;
      await page.click('#motion-btn');
      assert.deepEqual(await state(), { sign: '∿', tip: lab(true), label: lab(true), pressed: 'true', strike: 'line-through', attr: 'off', kept: 'off' }); checks++;
      // Le choix tient après rechargement.
      await page.reload();
      await page.waitForSelector('#motion-btn');
      assert.deepEqual(await state(), { sign: '∿', tip: lab(true), label: lab(true), pressed: 'true', strike: 'line-through', attr: 'off', kept: 'off' }); checks++;
      await page.click('#motion-btn');
      assert.deepEqual(await state(), { sign: '∿', tip: lab(false), label: lab(false), pressed: 'false', strike: 'none', attr: null, kept: 'on' }); checks++;
      assert.equal(await page.evaluate(() => document.documentElement.scrollWidth - window.innerWidth), 0, 'pas de défilement de côté'); checks++;
      assert.deepEqual(errors, []); checks++;
      await ctx.close();
    }
  } finally {
    await browser.close();
  }
  console.log(`test-station-animations : ${checks} vérifications`);
})().catch((e) => { console.error(e); process.exit(1); });
