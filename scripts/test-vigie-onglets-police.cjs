// SPDX-License-Identifier: AGPL-3.0-or-later
// Depuis c/rtkc-hub : node ../../scripts/test-vigie-onglets-police.cjs vigie build/gen/vigie
// 1. Onglets de la fiche d'une base (Qualité, Réglages et accès, Historique, Mises à jour, Récepteurs) :
//    bien lisibles dans les quatre palettes (sombre, clair, chacune pour daltoniens) : texte à la couleur
//    d'encre en gras, onglet affiché plein, cible de 44 px, noms accessibles inchangés.
// 2. Police : le texte courant de Vigie est en Verdana (titres en Bricolage Grotesque, chiffres en
//    IBM Plex Mono) ; plus aucun texte en IBM Plex Sans ; rien ne dépasse à 360 px de large.
// Données fabriquées, aucun hub.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
const NOMS = ['Qualité', 'Réglages et accès', 'Historique', 'Mises à jour', 'Récepteurs'];

essai(async ({ page, bloc, api, ouvrir }) => {
  await page.routeWebSocket('**/*', () => {});
  const base = api['/api/v1/bases'].items[0];
  Object.assign(base, { identifier: 'Essai de la station du château d’eau', created_at: '2025-03-01T10:00:00Z', owner_id: null, origin: 'local' });
  api['/api/v1/bases/TEST'] = base;
  api['/api/v1/bases/TEST/receivers'] = { receivers: [{ slot: 1, mountpoint: 'TEST', pipeline: 'principal', model: 'Récepteur', satellites: 30, cn0_mean_dbhz: 44, firmware: '1.0', state: 'active' }] };
  api['/api/v1/bases-extras'] = { items: [] };
  api['/api/v1/users'] = [];

  // ---- 1. Onglets de la fiche
  const lum = c => { const v = c.map(x => { x /= 255; return x <= 0.03928 ? x / 12.92 : Math.pow((x + 0.055) / 1.055, 2.4); }); return 0.2126 * v[0] + 0.7152 * v[1] + 0.0722 * v[2]; };
  const contraste = (a, b) => { const x = lum(a), y = lum(b); return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05); };
  for (const [theme, cb] of [['dark', '0'], ['light', '0'], ['dark', '1'], ['light', '1']]) {
    for (const largeur of [1280, 360]) {
      await page.setViewportSize({ width: largeur, height: 800 });
      await page.goto('about:blank');
      await ouvrir('base.html#TEST');
      await page.evaluate(([t, c]) => { localStorage.setItem('rtkc.theme', t); localStorage.setItem('rtkc.daltonien', c); localStorage.setItem('rtkc.animations', 'off'); }, [theme, cb]);
      await page.goto('about:blank');
      await ouvrir('base.html#TEST/historique');
      const nav = bloc.getByRole('navigation', { name: 'Parties de la fiche' });
      await nav.waitFor();
      const liens = nav.getByRole('link');
      assert.deepEqual(await liens.allInnerTexts(), NOMS, 'noms accessibles des onglets');
      assert.equal(await nav.locator('a[aria-current="page"]').innerText(), 'Historique', 'onglet affiché marqué');
      const mesures = await nav.locator('a').evaluateAll(l => l.map(a => {
        const rgb = v => (v.match(/[\d.]+/g) || []).slice(0, 3).map(Number);
        const s = getComputedStyle(a), fond = getComputedStyle(a.closest('.app')), r = a.getBoundingClientRect();
        return { actif: a.getAttribute('aria-current') === 'page', texte: rgb(s.color), fond: rgb(s.backgroundColor), bord: rgb(s.borderTopColor), page: rgb(fond.backgroundColor),
          graisse: Number(s.fontWeight), taille: parseFloat(s.fontSize), h: r.height, droite: r.right, gauche: r.left };
      }));
      for (const m of mesures) {
        const ou = theme + (cb === '1' ? ' daltoniens' : '') + ' ' + largeur + ' px';
        assert(m.h >= 44, 'onglet de 44 px de haut au moins (' + ou + ')');
        assert(m.taille >= 15 && m.graisse >= 600, 'onglet en gras, 15 px au moins (' + ou + ')');
        assert(contraste(m.texte, m.fond) >= 7, 'texte de l’onglet lisible sur son fond (' + ou + ', ' + contraste(m.texte, m.fond).toFixed(1) + ')');
        assert(contraste(m.bord, m.page) >= 3, 'contour de l’onglet visible sur la page (' + ou + ', ' + contraste(m.bord, m.page).toFixed(1) + ')');
        assert(m.gauche >= 0 && m.droite <= largeur + 0.5, 'onglet dans la page (' + ou + ')');
      }
      const on = mesures.find(m => m.actif), off = mesures.find(m => !m.actif);
      assert(contraste(on.fond, off.fond) >= 7, 'onglet affiché nettement différent des autres (' + contraste(on.fond, off.fond).toFixed(1) + ')');
      assert(on.graisse > off.graisse, 'onglet affiché plus gras');
      // Le clic change d'onglet et de marque.
      await nav.getByRole('link', { name: 'Récepteurs' }).click();
      assert.equal(await nav.locator('a[aria-current="page"]').innerText(), 'Récepteurs');
      assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), true, 'la fiche ne dépasse pas à ' + largeur + ' px');
    }
    console.log('ok    onglets de la fiche lisibles :', theme, cb === '1' ? 'daltoniens' : '');
  }

  // ---- 2. Police du texte courant et débordements à 360 px
  await page.evaluate(() => { localStorage.setItem('rtkc.theme', 'light'); localStorage.setItem('rtkc.daltonien', '0'); });
  const pages = ['accueil.html', 'bases.html', 'base.html#TEST', 'base.html#TEST/acces', 'alertes.html', 'rovers.html', 'ginan.html', 'pages-publiques.html', 'caster.html', 'compte.html', 'serveur.html', 'sessions.html'];
  for (const largeur of [360, 1280]) {
    await page.setViewportSize({ width: largeur, height: 800 });
    for (const nom of pages) {
      await page.goto('about:blank');
      await ouvrir(nom);
      await bloc.locator('main > *').first().waitFor();
      await page.waitForLoadState('networkidle');
      const r = await page.evaluate(() => {
        const app = document.querySelector('[data-lang]:not([hidden]) .app'), premieres = {}, plex = [];
        const famille = el => getComputedStyle(el).fontFamily.split(',')[0].trim().replace(/["']/g, '');
        app.querySelectorAll('*').forEach(el => {
          if (el.closest('svg') && el.tagName !== 'text') return;
          const direct = [...el.childNodes].some(n => n.nodeType === 3 && n.nodeValue.trim());
          if (!direct && !/^(INPUT|SELECT|TEXTAREA)$/.test(el.tagName)) return;
          const f = famille(el);
          premieres[f] = (premieres[f] || 0) + 1;
          if (f !== 'Verdana' && f !== 'Bricolage Grotesque' && f !== 'IBM Plex Mono') plex.push(f + ' : ' + el.tagName + ' ' + (el.className || '') + ' ' + (el.textContent || '').trim().slice(0, 30));
        });
        const p = app.querySelector('main p, main td, main span'), h = app.querySelector('main h1, main h2');
        return { premieres, plex, courant: getComputedStyle(app).fontFamily, texte: p ? famille(p) : null, titre: h ? famille(h) : null,
          large: document.documentElement.scrollWidth, vue: window.innerWidth,
          depasse: [...app.querySelectorAll('main *')].filter(el => { const b = el.getBoundingClientRect(); return b.width > 0 && b.right > window.innerWidth + 1 && !el.closest('.tbl, .rx, nav, svg, [style*="overflow"]'); })
            .slice(0, 5).map(el => el.tagName + ' ' + (el.textContent || '').trim().slice(0, 40)) };
      });
      assert.match(r.courant, /^Verdana, Geneva, "DejaVu Sans", sans-serif$/, nom + ' : texte courant en Verdana (' + r.courant + ')');
      assert.deepEqual(r.plex, [], nom + ' : aucun texte dans une autre police (IBM Plex Sans, police d’office du navigateur)');
      if (r.titre) assert.equal(r.titre, 'Bricolage Grotesque', nom + ' : titres en Bricolage Grotesque');
      assert(r.large <= r.vue, nom + ' : la page ne dépasse pas à ' + largeur + ' px (' + r.large + ')');
      assert.deepEqual(r.depasse, [], nom + ' : aucun bloc ne dépasse à ' + largeur + ' px');
    }
    console.log('ok    police Verdana et aucun débordement,', largeur, 'px,', pages.length, 'pages');
  }
}).catch(e => { console.error(e); process.exitCode = 1; });
