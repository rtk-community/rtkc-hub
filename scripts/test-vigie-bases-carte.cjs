#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
// Essai de la page Vigie « Bases › Liste et carte » (bases.html) et de la carte de l'Accueil, dans
// Chromium, avec un faux hub (scripts/vigie-bases-faux-hub.cjs : 1 502 bases muettes, dont 769 en
// France, 6 d'entre elles outre-mer, en Guadeloupe et à La Réunion). Défauts vus par le propriétaire
// le 20/12/2026 :
//   1. cadre : zone France, la carte montre la France (métropole et Corse), pas l'Atlantique ; les bases
//      d'outre-mer sont dites « hors de la carte » (français et anglais) et restent dans la liste ;
//   2. zones : Monde › Europe › France, puis retour à Europe et à Monde : chaque niveau montre de nouveau
//      ses bases et les zones du niveau en dessous ;
//   3. lenteur : un filtre ne refait pas la carte ni ne rejoue l'entrée des panneaux (éléments gardés) ;
//   4. relecture : données inchangées = aucun rendu ; onglet caché = aucune requête ; « mis à jour il y a » ;
//   5. lisibilité : aucun texte de la page sous 13 px (valeurs : 14 px), contraste 4,5:1 au moins ;
//   6. zoom : la molette seule zoome la carte (décision du 21/12/2026), Ctrl + molette aussi, jamais la
//      page, sans nouveau rendu ; carte entièrement dézoomée, la molette vers le bas fait défiler la page ;
//      hors de la carte, la molette fait défiler la page ; boutons « + » et « recadrer » ; les repères
//      gardent leur taille à l'écran ;
//   7. Accueil : la carte zoomée sur la France est cadrée sur la métropole (outre-mer dit sous la carte).
// Usage : node scripts/test-vigie-bases-carte.cjs <dossier vigie> <dossier gen/vigie (pages.js)>
//         [--captures <dossier> [--prefixe avant|apres]] (captures PNG, deviceScaleFactor 2)
'use strict';
const path = require('path');
const fs = require('fs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const faux = require('./vigie-bases-faux-hub.cjs');

const dir = path.resolve(process.argv[2] || 'c/rtkc-hub/vigie');
const gen = process.argv[3] && !process.argv[3].startsWith('--') ? path.resolve(process.argv[3]) : null;
const iCap = process.argv.indexOf('--captures');
const captures = iCap > 0 ? path.resolve(process.argv[iCap + 1]) : null;
if (captures) fs.mkdirSync(captures, { recursive: true });
const iPre = process.argv.indexOf('--prefixe');
const prefixe = iPre > 0 ? process.argv[iPre + 1] : 'apres';

let echecs = 0, n = 0;
const ok = (c, t) => { n++; if (!c) echecs++; console.log(`${c ? 'ok   ' : 'ÉCHEC'} ${t}`); };
const MAIN = '[data-lang]:not([hidden]) main';

(async () => {
  let decalage = 0;
  const srv = await faux.demarrer(dir, gen, { horloge: () => decalage });
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const ouvrir = async (page, opts = {}) => {
    const viewport = opts.tel ? { width: 390, height: 844 } : { width: 1440, height: 1000 };
    const p = await nav.newPage({ viewport, deviceScaleFactor: captures ? 2 : 1 });
    p.on('pageerror', (e) => ok(false, `erreur JavaScript : ${e.message}`));
    if (opts.horloge) await p.clock.install();
    if (opts.en) await p.addInitScript(() => localStorage.setItem('rtkc.lang', 'en'));
    await p.goto(`${srv.url}/vigie/${page}`);
    return p;
  };
  const attendreCarte = (p) => p.waitForSelector(`${MAIN} svg[role=img]`);
  const disposition = async (p, langue, mobile) => {
    const r = await p.evaluate(async (m) => {
      const main = document.querySelector(m);
      await document.fonts.ready;
      await Promise.all([...main.querySelectorAll('section.p')].flatMap(s => s.getAnimations())
        .filter(a => a.animationName === 'rise').map(a => a.finished));
      const choix = [...main.querySelectorAll('section.p')].find(s =>
        /Base choisie sur la carte|Base picked on the map/.test(s.querySelector('h2')?.textContent));
      const carte = main.querySelector('svg[data-zoom]').closest('section.p');
      const panneaux = [main.querySelector('.base-filtres'), carte, choix, main.querySelector('.nr-lot'), main.querySelector('.base-liste')];
      return { rects: panneaux.map(s => s.getBoundingClientRect().toJSON()),
        gap: parseFloat(getComputedStyle(main.querySelector('.base-reseau')).rowGap), largeur: innerWidth };
    }, MAIN);
    const [filtres, carte, choix, actions, liste] = r.rects;
    if (mobile) {
      ok(r.rects.every((s, i) => s.left >= 0 && s.right <= r.largeur + 1 && (!i || s.top >= r.rects[i - 1].bottom)),
        `disposition ${langue} 390 : filtres, carte, choix, actions et liste dans l'ordre, sans débordement`);
      const coche = p.locator(`${MAIN} .base-liste [data-coche]`).first();
      const masquee = !await coche.isVisible();
      await p.locator(`${MAIN} #b-groupe summary`).click();
      ok(masquee && await coche.isVisible(), `disposition ${langue} 390 : le volet des actions montre les cases de la liste`);
    } else {
      ok(choix.right < carte.left && choix.top < carte.bottom && Math.abs(choix.top - filtres.bottom - r.gap) < 1,
        `disposition ${langue} 1440 : choix sous les filtres à gauche de la carte`);
      const ancienHaut = Math.max(filtres.bottom, carte.bottom) + Math.max(choix.height, actions.height) + 2 * r.gap;
      ok(Math.abs(liste.top - Math.max(choix.bottom, actions.bottom) - r.gap) < 1 && liste.top < ancienHaut,
        `disposition ${langue} 1440 : liste juste après les deux colonnes (${Math.round(ancienHaut - liste.top)} px gagnés)`);
    }
  };
  const fil = (p) => p.evaluate((m) => document.querySelector(`${m} nav[aria-label]`).textContent.replace(/\s+/g, ' ').trim(), MAIN);
  // Nombre de bases de la liste (à droite du titre « Liste des bases ») et zones proposées pour descendre.
  const etatZone = (p) => p.evaluate((m) => {
    const main = document.querySelector(m);
    const liste = [...main.querySelectorAll('section.p')].find((s) => /^(Liste des bases|Bases list|List of bases)/.test(s.querySelector('h2').textContent));
    const n = Number(liste.querySelector('h2 + span').textContent.replace(/\D/g, ''));
    const g = main.querySelector('section.p [role=group][aria-label="Zone"]');
    const zones = g ? [...g.querySelectorAll('a')].map((a) => a.firstChild.textContent.trim()) : [];
    return { n, zones, fil: main.querySelector('nav[aria-label]').textContent.replace(/\s+/g, ' ').trim() };
  }, MAIN);
  const cliquer = async (p, quoi, texte) => {
    await p.evaluate(([m, quoi, texte]) => {
      const sel = quoi === 'fil' ? 'nav[aria-label] a' : 'section.p [role=group][aria-label="Zone"] a';
      const a = [...document.querySelectorAll(`${m} ${sel}`)].find((x) => (x.firstChild ? x.firstChild.textContent : x.textContent).trim() === texte);
      if (!a) throw new Error(`${quoi} « ${texte} » introuvable`);
      a.click();
    }, [MAIN, quoi, texte]);
    await p.waitForTimeout(50);
  };

  const fra = srv.bases.filter((b) => b.pays.id === 'FRA');
  const outremer = fra.filter((b) => b.region.id === 'FR-GUA' || b.region.id === 'FR-LRE');
  const corse = fra.filter((b) => b.region.id === 'FR-COR');
  const p = await ouvrir('bases.html');
  try {
    // ---------------------------------------------------------------- 1. cadre de la France
    await attendreCarte(p);
    ok((await fil(p)) === 'Monde › Europe › France', `zone d'office : Monde › Europe › France (${await fil(p)})`);
    const carte = await p.evaluate((m) => {
      const svg = document.querySelector(`${m} svg[role=img]`);
      const pos = {};
      svg.querySelectorAll('[tabindex]').forEach((el) => { const b = el.getBBox(); pos[el.getAttribute('aria-label').split(' · ')[0]] = [b.x + b.width / 2, b.y + b.height / 2]; });
      return { vb: svg.getAttribute('viewBox').split(' ').map(Number), pos, hors: (document.querySelector(`${m} [data-hors]`) || {}).textContent || '' };
    }, MAIN);
    // Largeur du cadre en degrés, d'après la place des deux bases de France les plus à l'ouest et à l'est.
    const dessinees = fra.filter((b) => carte.pos[b.mp]);
    const metro = dessinees.filter((b) => b.lon > -10 && b.lon < 20);
    const o = metro.reduce((a, b) => (b.lon < a.lon ? b : a)), e = metro.reduce((a, b) => (b.lon > a.lon ? b : a));
    const degres = carte.vb[2] / ((carte.pos[e.mp][0] - carte.pos[o.mp][0]) / (e.lon - o.lon));
    ok(degres > 10 && degres < 25, `cadre-france : la carte couvre ${degres.toFixed(1)}° de longitude (France métropolitaine et Corse : entre 10 et 25)`);
    ok(carte.vb[3] / carte.vb[2] > 0.7, `cadre-france : carte en hauteur (${carte.vb[2]} × ${carte.vb[3]})`);
    ok(outremer.every((b) => !carte.pos[b.mp]), `cadre-outremer : les ${outremer.length} bases de Guadeloupe et de La Réunion ne sont pas dessinées`);
    ok(corse.every((b) => carte.pos[b.mp]), `cadre-corse : les ${corse.length} bases de Corse sont sur la carte`);
    ok(dessinees.length === fra.length - outremer.length, `cadre : ${dessinees.length} repères en France (${fra.length} - ${outremer.length})`);
    ok(carte.hors.includes(`Dont ${outremer.length} hors de la carte (outre-mer)`), `cadre-texte : « Dont ${outremer.length} hors de la carte (outre-mer) » (${carte.hors})`);
    const z0 = await etatZone(p);
    ok(z0.n === fra.length, `cadre-liste : les ${fra.length} bases de France restent dans la liste (${z0.n})`);
    await disposition(p, 'fr', false);
    if (captures) {
      await p.waitForTimeout(1200);
      await p.screenshot({ path: path.join(captures, prefixe + '-bases-france-page.png'), fullPage: true });
      await ((await p.$(`${MAIN} [data-zoom-cadre]`)) || (await p.$(`${MAIN} svg[role=img]`))).screenshot({ path: path.join(captures, prefixe + '-bases-france-carte.png') });
    }

    } catch (e) { ok(false, `essai interrompu : ${e.message}`); }
    try {
    // ---------------------------------------------------------------- 5. lisibilité (tailles, contraste)
    await p.waitForTimeout(1200); // fin des animations d'entrée
    const lis = await p.evaluate((m) => {
      const lire = (c) => {
        let x = c.match(/^rgba?\(([^)]+)\)$/);
        if (x) { const v = x[1].split(/[\s,/]+/).filter(Boolean).map(Number); return [v[0], v[1], v[2], v[3] === undefined ? 1 : v[3]]; }
        x = c.match(/^color\(srgb ([^)]+)\)$/);
        if (x) { const v = x[1].split(/[\s/]+/).filter(Boolean).map(Number); return [v[0] * 255, v[1] * 255, v[2] * 255, v[3] === undefined ? 1 : v[3]]; }
        return null;
      };
      const sur = (h, b) => [h[0] * h[3] + b[0] * (1 - h[3]), h[1] * h[3] + b[1] * (1 - h[3]), h[2] * h[3] + b[2] * (1 - h[3]), 1];
      const lum = (c) => { const f = (v) => { v /= 255; return v <= 0.03928 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4; }; return 0.2126 * f(c[0]) + 0.7152 * f(c[1]) + 0.0722 * f(c[2]); };
      const fond = (el) => {
        const pile = [];
        for (let x = el; x && x.nodeType === 1; x = x.parentElement) { const c = lire(getComputedStyle(x).backgroundColor); if (c && c[3] > 0) pile.push(c); }
        let b = lire(getComputedStyle(document.body).backgroundColor) || [11, 15, 20, 1];
        if (b[3] < 1) b = sur(b, [11, 15, 20, 1]);
        for (let i = pile.length - 1; i >= 0; i--) b = sur(pile[i], b);
        return b;
      };
      const petits = [], faibles = [], valeurs = [];
      let vus = 0, nonLus = 0;
      const main = document.querySelector(m);
      const w = document.createTreeWalker(main, NodeFilter.SHOW_TEXT);
      for (let t = w.nextNode(); t; t = w.nextNode()) {
        if (!t.nodeValue.trim()) continue;
        const el = t.parentElement;
        if (!el || !el.getClientRects().length || el.closest('[aria-hidden="true"]:not([data-zoom-x]), option, select, script, style')) continue;
        const cs = getComputedStyle(el);
        if (cs.visibility === 'hidden') continue;
        vus++;
        const taille = parseFloat(cs.fontSize);
        // Texte d'un SVG : taille à l'écran (le SVG est mis à l'échelle).
        let ecran = taille;
        if (el.closest('svg')) { const r = el.getBoundingClientRect(); ecran = r.height; }
        if (ecran < 13 - 0.01) petits.push(`${t.nodeValue.trim().slice(0, 30)} (${ecran.toFixed(1)} px)`);
        let op = 1;
        for (let x = el; x && x.nodeType === 1; x = x.parentElement) op *= Number(getComputedStyle(x).opacity);
        const c = lire(cs.color);
        if (!c) { nonLus++; continue; }
        const b = fond(el), f = sur([c[0], c[1], c[2], c[3] * op], b);
        const l1 = lum(f), l2 = lum(b), r = (Math.max(l1, l2) + 0.05) / (Math.min(l1, l2) + 0.05);
        if (r < 4.5) faibles.push(`${t.nodeValue.trim().slice(0, 30)} (${r.toFixed(2)}:1)`);
      }
      // Valeurs de la fiche de la base choisie (lignes clé-valeur) : 14 px au moins.
      main.querySelectorAll('section.p div[style*="justify-content:space-between"][style*="align-items:baseline"] > span:last-child').forEach((s) => {
        if (s.textContent.trim() && parseFloat(getComputedStyle(s).fontSize) < 14) valeurs.push(`${s.textContent.trim().slice(0, 30)} (${getComputedStyle(s).fontSize})`);
      });
      return { vus, nonLus, petits, faibles, valeurs };
    }, MAIN);
    ok(lis.vus > 100, `lisibilité : ${lis.vus} textes regardés (${lis.nonLus} couleurs non lues)`);
    ok(!lis.petits.length, `lisibilité-taille : aucun texte sous 13 px${lis.petits.length ? ` — ${lis.petits.length} : ${lis.petits.slice(0, 6).join(' ; ')}` : ''}`);
    ok(!lis.valeurs.length, `lisibilité-valeurs : valeurs de la fiche à 14 px au moins${lis.valeurs.length ? ` — ${lis.valeurs.slice(0, 4).join(' ; ')}` : ''}`);
    ok(!lis.faibles.length, `lisibilité-contraste : 4,5:1 au moins partout${lis.faibles.length ? ` — ${lis.faibles.length} : ${lis.faibles.slice(0, 6).join(' ; ')}` : ''}`);
    const etiq = await p.evaluate((m) => {
      const s = document.querySelector(`${m} [data-zoom-cadre] [data-zoom-x]`) || [...document.querySelectorAll(`${m} svg[role=img] text`)].pop();
      return s ? s.getBoundingClientRect().height : 0;
    }, MAIN);
    ok(etiq >= 16, `lisibilité-étiquette : nom de la base choisie lisible sur la carte (${etiq.toFixed(1)} px de haut)`);

    } catch (e) { ok(false, `essai interrompu : ${e.message}`); }
    try {
    // ---------------------------------------------------------------- 3. un filtre garde la carte et les panneaux
    const avantFiltre = await p.evaluate((m) => { window.__svg = document.querySelector(`${m} svg[role=img]`); window.__sections = [...document.querySelectorAll(`${m} section.p`)]; return window.__sections.length; }, MAIN);
    const t0 = Date.now();
    await p.evaluate((m) => [...document.querySelectorAll(`${m} section.p [role=group] a`)].find((a) => /^Muettes/.test(a.textContent.trim())).click(), MAIN);
    const duree = Date.now() - t0;
    const apres = await p.evaluate((m) => {
      const s = [...document.querySelectorAll(`${m} section.p`)];
      return { carte: document.querySelector(`${m} svg[role=img]`) === window.__svg, gardes: s.filter((x) => window.__sections.includes(x)).length, n: s.length,
        rejouees: s.filter((x) => x.getAnimations().some((a) => a.playState === 'running')).length };
    }, MAIN);
    ok(apres.carte, 'filtre : la carte n\'est pas redessinée (même élément SVG)');
    ok(apres.gardes === avantFiltre && apres.rejouees === 0, `filtre : panneaux gardés (${apres.gardes}/${avantFiltre}), aucune entrée rejouée (${apres.rejouees})`);
    ok(duree < 1500, `filtre : ${duree} ms (borne 1 500 ms)`);
    const nSvg = await p.evaluate((m) => document.querySelector(`${m} svg[role=img]`).querySelectorAll('*').length, MAIN);
    ok(nSvg < 2 * fra.length, `carte : ${nSvg} éléments SVG en France (borne ${2 * fra.length})`);
    await p.evaluate((m) => [...document.querySelectorAll(`${m} section.p [role=group] a`)].find((a) => /^Toutes/.test(a.textContent.trim())).click(), MAIN);

    } catch (e) { ok(false, `essai interrompu : ${e.message}`); }
    try {
    // ---------------------------------------------------------------- 6. zoom
    await p.evaluate((m) => { document.querySelector(`${m} svg[role=img]`).scrollIntoView({ block: 'start' }); window.scrollBy(0, -60); }, MAIN);
    const bb = await (await p.$(`${MAIN} svg[role=img]`)).boundingBox();
    const vb = () => p.evaluate((m) => document.querySelector(`${m} svg[role=img]`).getAttribute('viewBox'), MAIN);
    const repere = () => p.evaluate((m) => document.querySelector(`${m} svg[role=img] [tabindex]`).getBoundingClientRect().width, MAIN);
    // Molette : attendre son effet (10 s au plus) avant de relire ; une attente fixe ne suffit pas sur une
    // machine chargée. Sans effet, la vérification qui suit échoue comme avant.
    const effet = async (vu) => { for (let i = 0; i < 200 && !(await vu()); i++) await p.waitForTimeout(50); };
    const vb0 = await vb(), taille0 = await repere(), y0 = await p.evaluate(() => window.scrollY);
    await p.evaluate((m) => {
      window.__wheel = []; window.addEventListener('wheel', (e) => window.__wheel.push(e.defaultPrevented));
      window.__rendus = 0; document.addEventListener('vigie:rendu', () => { window.__rendus++; });
      window.__svgZoom = document.querySelector(`${m} svg[role=img]`);
    }, MAIN);
    await p.mouse.move(bb.x + bb.width / 2, bb.y + bb.height / 2);
    await p.keyboard.down('Control');
    await p.mouse.wheel(0, -400);
    await p.keyboard.up('Control');
    await effet(async () => (await vb()) !== vb0);
    await p.waitForTimeout(100);
    const vb1 = await vb(), taille1 = await repere();
    const w = await p.evaluate(() => window.__wheel);
    ok(vb1 !== vb0 && Number(vb1.split(' ')[2]) < Number(vb0.split(' ')[2]), `zoom : Ctrl + molette zoome la carte (viewBox ${vb0} → ${vb1})`);
    ok(w.length > 0 && w.every(Boolean), 'zoom : Ctrl + molette sur la carte ne zoome pas la page (événement retenu)');
    ok(Math.abs(taille1 - taille0) / taille0 < 0.2, `zoom : les repères gardent leur taille à l'écran (${taille0.toFixed(1)} → ${taille1.toFixed(1)} px)`);
    // Règle du 21/12/2026 (remplace « la molette seule ne change pas la carte, elle fait défiler la page ») :
    // la molette seule zoome la carte sous le pointeur, l'événement est retenu, la page ne défile pas.
    await p.evaluate(() => { window.__wheel = []; });
    const y1 = await p.evaluate(() => window.scrollY);
    await p.mouse.wheel(0, -300);
    await effet(async () => (await vb()) !== vb1);
    await p.waitForTimeout(200);
    const vb1b = await vb(), wSeule = await p.evaluate(() => window.__wheel);
    ok(Number(vb1b.split(' ')[2]) < Number(vb1.split(' ')[2]), `zoom : la molette seule zoome la carte (viewBox ${vb1} → ${vb1b})`);
    ok(wSeule.length > 0 && wSeule.every(Boolean) && (await p.evaluate(() => window.scrollY)) === y1, 'zoom : la molette seule sur la carte ne fait pas défiler la page (événement retenu)');
    await p.evaluate(() => { window.__wheel = []; });
    await p.mouse.wheel(0, 150);
    await effet(async () => (await vb()) !== vb1b);
    await p.waitForTimeout(200);
    const vb1c = await vb();
    ok(Number(vb1c.split(' ')[2]) > Number(vb1b.split(' ')[2]) && (await p.evaluate(() => window.__wheel)).every(Boolean) && (await p.evaluate(() => window.scrollY)) === y1,
      `zoom : carte zoomée, la molette vers le bas dézoome sans faire défiler la page (${vb1b} → ${vb1c})`);
    const sansRendu = await p.evaluate((m) => ({ rendus: window.__rendus, meme: document.querySelector(`${m} svg[role=img]`) === window.__svgZoom }), MAIN);
    ok(sansRendu.rendus === 0 && sansRendu.meme, `zoom : aucun nouveau rendu de la page (${sansRendu.rendus} rendu, même élément SVG : ${sansRendu.meme})`);
    // Glisser déplace la carte zoomée, sans choisir de base.
    const bb2 = await (await p.$(`${MAIN} svg[role=img]`)).boundingBox();
    const choisie0 = await p.evaluate((m) => document.querySelector(`${m} [data-zoom-x]`) && document.querySelector(`${m} [data-zoom-x]`).textContent, MAIN);
    await p.mouse.move(bb2.x + bb2.width / 2, bb2.y + bb2.height / 2);
    await p.mouse.down(); await p.mouse.move(bb2.x + bb2.width / 2 + 120, bb2.y + bb2.height / 2 + 40, { steps: 6 }); await p.mouse.up();
    const vb2 = await vb();
    ok(vb2 !== vb1c && Number(vb2.split(' ')[0]) < Number(vb1c.split(' ')[0]), `zoom : glisser déplace la carte (${vb1c} → ${vb2})`);
    ok((await p.evaluate((m) => document.querySelector(`${m} [data-zoom-x]`) && document.querySelector(`${m} [data-zoom-x]`).textContent, MAIN)) === choisie0, 'zoom : un glissé ne choisit pas de base');
    await p.evaluate((m) => document.querySelector(`${m} [data-zoom-action="recadrer"]`).click(), MAIN);
    ok((await vb()) === vb0, 'zoom : « Recadrer la carte » remet le cadre entier');
    await p.focus(`${MAIN} [data-zoom-action="plus"]`);
    await p.keyboard.press('Enter');
    ok((await vb()) !== vb0, 'zoom : « Zoomer » au clavier (Entrée)');
    await p.evaluate((m) => document.querySelector(`${m} [data-zoom-action="recadrer"]`).click(), MAIN);
    // Garde-fou : carte entièrement dézoomée, la molette vers le bas n'est pas retenue, la page défile.
    const bb3 = await (await p.$(`${MAIN} svg[role=img]`)).boundingBox();
    await p.mouse.move(bb3.x + bb3.width / 2, bb3.y + bb3.height / 2);
    await p.evaluate(() => { window.__wheel = []; });
    const y2 = await p.evaluate(() => window.scrollY);
    await p.mouse.wheel(0, 300);
    await effet(() => p.evaluate((y) => window.scrollY > y, y2));
    await p.waitForTimeout(200);
    const wMin = await p.evaluate(() => window.__wheel), y3 = await p.evaluate(() => window.scrollY);
    ok((await vb()) === vb0 && wMin.length > 0 && wMin.every((x) => !x) && y3 > y2,
      `zoom : au zoom minimal, la molette vers le bas fait défiler la page (scrollY ${y2} → ${y3}, carte inchangée)`);
    // Hors de la carte, la molette fait défiler la page.
    await p.mouse.move(5, 500);
    const y4 = await p.evaluate(() => window.scrollY);
    await p.mouse.wheel(0, -200);
    await effet(() => p.evaluate((y) => window.scrollY < y, y4));
    await p.waitForTimeout(200);
    ok((await p.evaluate(() => window.scrollY)) < y4 && (await vb()) === vb0, 'zoom : hors de la carte, la molette fait défiler la page');

    } catch (e) { ok(false, `essai interrompu : ${e.message}`); }
    try {
    // ---------------------------------------------------------------- 2. Monde › Europe › France et retour
    const europe = srv.bases.filter((b) => ['FRA', 'DEU', 'ESP', 'BEL', 'CHE', 'HUN', 'GBR'].includes(b.pays.id)).length;
    const pasEurope = ['Allemagne', 'Belgique', 'Espagne', 'France', 'Hongrie', 'Royaume-Uni', 'Suisse'];
    const continents = ['Afrique', 'Amérique du Nord', 'Asie', 'Europe', 'Océanie'];
    const regionsFr = [...new Set(fra.map((b) => b.region.name))].sort((a, b) => a.localeCompare(b, 'fr'));
    const attendu = (z, fil2, nb, zones, t) => ok(z.fil === fil2 && z.n === nb && JSON.stringify(z.zones) === JSON.stringify(zones),
      `${t} : ${fil2}, ${nb} bases, zones ${zones.join(', ')} (vu : ${z.fil}, ${z.n}, ${z.zones.join(', ')})`);
    await cliquer(p, 'fil', 'Monde');
    attendu(await etatZone(p), 'Monde', srv.bases.length, continents, 'zones-monde');
    await cliquer(p, 'zone', 'Europe');
    attendu(await etatZone(p), 'Monde › Europe', europe, pasEurope, 'zones-europe');
    await cliquer(p, 'zone', 'France');
    attendu(await etatZone(p), 'Monde › Europe › France', fra.length, regionsFr, 'zones-france');
    await cliquer(p, 'fil', 'Europe');
    attendu(await etatZone(p), 'Monde › Europe', europe, pasEurope, 'zones-retour-europe');
    if (captures) { await p.waitForTimeout(1200); await p.screenshot({ path: path.join(captures, prefixe + '-bases-europe-page.png'), fullPage: true }); }
    const horsEurope = await p.evaluate((m) => (document.querySelector(`${m} [data-hors]`) || {}).textContent || '', MAIN);
    ok(horsEurope.includes(`Dont ${outremer.length} hors de la carte`), `zones-retour-europe : l'outre-mer dit hors de la carte (${horsEurope})`);
    await cliquer(p, 'fil', 'Monde');
    attendu(await etatZone(p), 'Monde', srv.bases.length, continents, 'zones-retour-monde');
    // Toutes les bases ont leur repère ; chacune se voit, seule ou comptée dans une pastille (regroupement).
    // Au-delà de 1 500 bases placées (CARTE_MAX de bases.js, grand réseau), la page réunit d'abord des bases
    // en cases (g[data-cellule], data-amas-n : leurs bases) : une base y est alors comptée par sa case, et
    // une case se voit seule ou comptée dans une pastille, comme un repère. Le faux hub en a 1 502 : chaque
    // base doit être comptée exactement une fois, par son repère ou par sa case.
    const marquesMonde = await p.evaluate((m) => {
      const svg = document.querySelector(`${m} svg[data-zoom]`), mk = [...svg.querySelectorAll('[data-mp]')];
      const cases = [...svg.querySelectorAll('g[data-cellule]')], nCase = (g) => Number(g.getAttribute('data-amas-n'));
      const vu = (x) => getComputedStyle(x).visibility !== 'hidden';
      const seules = mk.filter(vu).length, casesVues = cases.filter(vu).reduce((s, g) => s + nCase(g), 0);
      const pastilles = [...svg.querySelectorAll('g.amas')].reduce((s, g) => s + Number(g.getAttribute('data-amas-n')), 0);
      const dansCases = cases.reduce((s, g) => s + nCase(g), 0);
      return { n: mk.length + dansCases, reperes: mk.length, nbCases: cases.length, dansCases, vues: seules + casesVues + pastilles, seules, casesVues,
        nbPastilles: svg.querySelectorAll('g.amas').length };
    }, MAIN);
    ok(marquesMonde.n === srv.bases.length && marquesMonde.vues === srv.bases.length,
      `zones-retour-monde : toutes les bases sur la carte (${marquesMonde.reperes} repères + ${marquesMonde.dansCases} bases en ${marquesMonde.nbCases} cases = ${marquesMonde.n} ; ` +
      `${marquesMonde.seules} seules + ${marquesMonde.casesVues} en cases seules + ${marquesMonde.nbPastilles} pastilles = ${marquesMonde.vues})`);
    if (captures) { await p.waitForTimeout(1200); await p.screenshot({ path: path.join(captures, prefixe + '-bases-monde-page.png'), fullPage: true }); }

    // Anglais (langue choisie dans « Affichage », gardée sur l'appareil) : le même texte « hors de la carte ».
    const en = await ouvrir('bases.html', { en: true });
    await attendreCarte(en);
    const horsEn = await en.evaluate((m) => (document.querySelector(`${m} [data-hors]`) || {}).textContent || '', MAIN);
    ok(horsEn.includes(`Including ${outremer.length} off the map (overseas)`), `cadre-texte-en : « Including ${outremer.length} off the map (overseas) » (${horsEn})`);
    await disposition(en, 'en', false);
    if (captures) await en.screenshot({ path: path.join(captures, prefixe + '-bases-france-page-en.png'), fullPage: true });
    await en.close();

    for (const langue of ['fr', 'en']) {
      const tel = await ouvrir('bases.html', { en: langue === 'en', tel: true });
      await tel.waitForSelector(`${MAIN} #b-groupe`);
      if (captures) await tel.screenshot({ path: path.join(captures, prefixe + '-bases-390-' + langue + '.png'), fullPage: true, animations: 'disabled' });
      await disposition(tel, langue, true);
      await tel.close();
    }

    } catch (e) { ok(false, `essai interrompu : ${e.message}`); }
    try {
    // ---------------------------------------------------------------- 4. relecture périodique
    const q = await ouvrir('bases.html', { horloge: true });
    await q.clock.runFor(2000);
    await attendreCarte(q);
    await q.clock.runFor(2000);
    const lu = await q.evaluate(() => (document.querySelector('[data-lang]:not([hidden]) [data-lu]') || {}).textContent || '');
    ok(/mis à jour/.test(lu), `relecture : « mis à jour … » dans l'en-tête (${lu.trim()})`);
    const r0 = await q.evaluate(() => Vigie.rendus.faits), req0 = srv.etat.parChemin['/api/v1/bases'] || 0;
    await q.evaluate((m) => { window.__mut = 0; new MutationObserver((l) => { window.__mut += l.length; }).observe(document.querySelector(m), { subtree: true, childList: true, attributes: true, characterData: true }); }, MAIN);
    await q.clock.runFor(120000);
    const r1 = await q.evaluate(() => Vigie.rendus.faits), req1 = srv.etat.parChemin['/api/v1/bases'] || 0, mut = await q.evaluate(() => window.__mut);
    ok(req1 - req0 >= 1 && req1 - req0 <= 2, `relecture : ${req1 - req0} lectures en 2 minutes (une par minute au plus)`);
    ok(r1 === r0 && mut === 0, `relecture : données inchangées, aucun rendu (${r1 - r0}) ni changement de la page (${mut})`);
    // Données changées (les bases muettes le sont depuis plus longtemps) : rendu partiel, carte gardée.
    await q.evaluate((m) => { window.__svg = document.querySelector(`${m} svg[role=img]`); window.__sections = [...document.querySelectorAll(`${m} section.p`)]; }, MAIN);
    decalage = 7 * 86400;
    await q.clock.runFor(61000);
    // La minuterie a lancé la relecture ; sa réponse arrive en temps réel, parfois après runFor sur une
    // machine chargée (CI) : on l'attend (5 s au plus, horloge de Node, pas celle de la page).
    for (let i = 0; i < 50 && (await q.evaluate(() => Vigie.rendus.faits)) === r1; i++) { await new Promise((ok_) => setTimeout(ok_, 100)); }
    const ch = await q.evaluate((m) => ({ rendus: Vigie.rendus.faits, carte: document.querySelector(`${m} svg[role=img]`) === window.__svg,
      gardes: [...document.querySelectorAll(`${m} section.p`)].filter((x) => window.__sections.includes(x)).length, n: window.__sections.length }), MAIN);
    ok(ch.rendus === r1 + 1 && ch.carte && ch.gardes === ch.n, `relecture : données changées, un rendu partiel (${ch.rendus - r1} rendu, carte ${ch.carte ? 'gardée' : 'remplacée'}, ${ch.gardes}/${ch.n} panneaux gardés)`);
    decalage = 0;
    // Onglet caché : aucune requête ; de retour : relecture tout de suite.
    await q.evaluate(() => { Object.defineProperty(document, 'hidden', { configurable: true, get: () => true }); document.dispatchEvent(new Event('visibilitychange')); });
    const req2 = srv.etat.requetes;
    await q.clock.runFor(180000);
    ok(srv.etat.requetes === req2, `relecture : onglet caché, aucune requête en 3 minutes (${srv.etat.requetes - req2})`);
    await q.evaluate(() => { Object.defineProperty(document, 'hidden', { configurable: true, get: () => false }); document.dispatchEvent(new Event('visibilitychange')); });
    await q.clock.runFor(500);
    await q.waitForTimeout(300);
    ok(srv.etat.requetes > req2, 'relecture : onglet de nouveau affiché, relu tout de suite');
    await q.close();

    } catch (e) { ok(false, `essai interrompu : ${e.message}`); }
    try {
    // ---------------------------------------------------------------- 7. Accueil, carte zoomée sur la France
    const a = await ouvrir('accueil.html');
    await a.waitForSelector(`${MAIN} section.p nav a`);
    await a.evaluate((m) => { const l = [...document.querySelectorAll(`${m} section.p nav a`)].find((x) => x.textContent.trim() === 'France'); l.click(); }, MAIN);
    await a.waitForTimeout(200);
    if (captures) { await a.waitForTimeout(1200); await ((await a.$(`${MAIN} [data-zoom-cadre]`)) || (await a.$(`${MAIN} section.p nav + svg`))).screenshot({ path: path.join(captures, prefixe + '-accueil-france-carte.png') }); }
    const ac = await a.evaluate((m) => {
      const svg = [...document.querySelectorAll(`${m} svg[data-zoom]`)][0];
      return svg ? { vb: svg.getAttribute('viewBox').split(' ').map(Number), aria: svg.getAttribute('aria-label'), hors: (document.querySelector(`${m} [data-hors]`) || {}).textContent || '' } : null;
    }, MAIN);
    // Cadre de l'Accueil : 8° de large au moins, aux proportions de la carte ; sur la métropole, environ 12 à 25°.
    ok(ac && ac.vb[3] / ac.vb[2] > 0.3, `accueil-cadre : carte de la France zoomable (${ac ? ac.vb.join(' ') : 'absente'})`);
    ok(ac && ac.hors.includes(`Dont ${outremer.length} bases hors de la carte (outre-mer)`), `accueil-cadre : outre-mer dit sous la carte (${ac ? ac.hors : ''})`);
    const acPos = await a.evaluate((m) => {
      const svg = document.querySelector(`${m} svg[data-zoom]`) || document.querySelector(`${m} section.p nav + svg`), r = svg.viewBox.baseVal, pos = {};
      svg.querySelectorAll('[data-groupe], [data-base]').forEach((g) => { const b = g.getBBox(); pos[g.getAttribute('data-groupe') || g.getAttribute('data-base')] = [b.x + b.width / 2, b.y + b.height / 2]; });
      return { w: r.width, h: r.height, pos };
    }, MAIN);
    const dehors = Object.values(acPos.pos).filter(([x, y]) => x < 0 || y < 0 || x > acPos.w || y > acPos.h).length;
    ok(Object.keys(acPos.pos).length > 0 && dehors === 0, `accueil-cadre : ${Object.keys(acPos.pos).length} groupes sur la carte, ${dehors} hors du cadre`);
    // Étiquettes des groupes (texte de 13) : aucune ne chevauche une autre (avant : quatre régions l'une sur l'autre).
    const chev = await a.evaluate((m) => {
      // Étiquettes écrites (une étiquette cachée parce qu'elle chevaucherait n'est pas écrite).
      const r = [...document.querySelectorAll(`${m} svg[role=img] text[font-size="13"]`)].filter((x) => getComputedStyle(x).visibility !== 'hidden').map((x) => x.getBoundingClientRect());
      let n = 0;
      for (let i = 0; i < r.length; i++) for (let j = i + 1; j < r.length; j++) if (r[i].left < r[j].right && r[j].left < r[i].right && r[i].top < r[j].bottom && r[j].top < r[i].bottom) n++;
      return { n, t: r.length };
    }, MAIN);
    ok(chev.t > 0 && chev.n === 0, `accueil-étiquettes : ${chev.t} étiquettes, ${chev.n} chevauchement(s)`);
    await a.close();
    } catch (e) { ok(false, `essai interrompu : ${e.message}`); }
    try {
    // ---------------------------------------------------------------- 8. Accueil : les clics de la souris répondent
    // Vrais clics de souris (pas el.click()) : rond du monde, groupe, liste « Bases par zone » (Europe puis
    // Hongrie), base une à une. Chaque clic doit changer la carte en moins de 1 s.
    const a = await ouvrir('accueil.html');
    await a.waitForSelector(`${MAIN} section.p nav a`);
    const etat = () => a.evaluate((m) => {
      const s = [...document.querySelectorAll(`${m} .g > section.p`)].find((x) => x.querySelector('nav a'));
      return { nav: [...s.querySelectorAll('nav a')].filter((x) => x.getAttribute('aria-current')).map((x) => x.textContent.trim()).join('|'),
        fil: [...s.querySelectorAll('nav a')].map((x) => x.textContent.trim()).join('|'), url: location.pathname + location.hash };
    }, MAIN);
    const clicSur = async (h) => { await h.scrollIntoViewIfNeeded(); const bx = await h.boundingBox(); const t0 = Date.now(); await a.mouse.click(bx.x + bx.width / 2, bx.y + bx.height / 2); return t0; };
    const attendre = async (t0, pred) => { for (;;) { const e = await etat(); if (pred(e)) return { e, ms: Date.now() - t0 }; if (Date.now() - t0 > 4000) return { e, ms: Infinity }; await a.waitForTimeout(50); } };
    const lienZone = (re) => a.evaluateHandle(([m, src]) => {
      const r = new RegExp(src); const s = [...document.querySelectorAll(`${m} .g > section.p`)].find((x) => /Bases par zone|Bases by area|Bases by zone/.test((x.querySelector('h2') || {}).textContent || ''));
      return s ? [...s.querySelectorAll('a')].find((x) => r.test(x.textContent)) || null : null;
    }, [MAIN, re.source]);
    // Rond de l'Europe sur la carte du monde → la carte passe à l'Europe et la liste l'ouvre.
    const rondEurope = await a.evaluateHandle((m) => [...document.querySelectorAll(`${m} svg[role=img] g.mk`)].find((g) => /Europe/.test(g.textContent) && g.querySelector('circle[style="fill:var(--p);stroke:var(--ok)"]')) || null, MAIN);
    let r = rondEurope.asElement() ? await attendre(await clicSur(rondEurope.asElement()), (e) => e.nav === 'Europe') : { e: await etat(), ms: Infinity };
    ok(r.ms < 1000, `accueil-clic : rond « Europe » de la carte du monde → ${r.e.nav} (${r.ms} ms)`);
    // Liste « Bases par zone » : Hongrie, puis Europe (déjà ouverte : la referme et revient au monde).
    let h = await lienZone(/Hongrie|Hungary/);
    r = h.asElement() ? await attendre(await clicSur(h.asElement()), (e) => /Hongrie|Hungary/.test(e.nav)) : { e: await etat(), ms: Infinity };
    ok(r.ms < 1000, `accueil-clic : « Hongrie » dans Bases par zone → ${r.e.nav} (${r.ms} ms)`);
    h = await lienZone(/Europe/);
    r = h.asElement() ? await attendre(await clicSur(h.asElement()), (e) => e.nav === 'Monde') : { e: await etat(), ms: Infinity };
    ok(r.ms < 1000, `accueil-clic : « Europe » dans Bases par zone (ouverte) → ${r.e.nav} (${r.ms} ms)`);
    h = await lienZone(/Europe/);
    r = h.asElement() ? await attendre(await clicSur(h.asElement()), (e) => e.nav === 'Europe') : { e: await etat(), ms: Infinity };
    ok(r.ms < 1000, `accueil-clic : « Europe » dans Bases par zone (fermée) → ${r.e.nav} (${r.ms} ms)`);
    // Groupe d'un pays sur la carte de l'Europe → ce pays.
    const g0 = await a.$(`${MAIN} svg[role=img] [data-groupe]`);
    r = g0 ? await attendre(await clicSur(g0), (e) => e.nav !== 'Europe') : { e: await etat(), ms: Infinity };
    ok(r.ms < 1000, `accueil-clic : groupe de la carte de l'Europe → ${r.e.nav} (${r.ms} ms)`);
    // « Bases une à une », puis une base : un clic ouvre sa fiche.
    const une = await a.evaluateHandle((m) => [...document.querySelectorAll(`${m} section.p nav a`)].find((x) => /une à une|one by one/.test(x.textContent)) || null, MAIN);
    if (une.asElement()) { await clicSur(une.asElement()); await a.waitForTimeout(600); }
    // Bases proches réunies en pastilles : un clic sur une pastille zoome dessus, jusqu'à voir une base seule.
    let b0 = null;
    for (let i = 0; i < 12 && !b0; i++) {
      b0 = await a.evaluateHandle((m) => [...document.querySelectorAll(`${m} svg[role=img] [data-base]`)].find((x) => getComputedStyle(x).visibility !== 'hidden') || null, MAIN);
      b0 = b0.asElement();
      if (!b0) { const pa = await a.$(`${MAIN} svg[role=img] g.amas`); if (!pa) break; await clicSur(pa); await a.waitForTimeout(150); }
    }
    if (b0) { await clicSur(b0); await a.waitForTimeout(800); }
    const u = await a.evaluate(() => location.pathname + location.hash);
    ok(!!b0 && /base\.html#/.test(u), `accueil-clic : base de la carte → ${u}`);
    await a.close();
  } catch (e) {
    ok(false, `essai interrompu : ${e.message}`);
  }
  // ---------------------------------------------------------------- 9. Cartes sobres (retour du propriétaire, 21/12)
  // « l'animation est dérangeante, elle se déplace, la carte est trop petite, on ne peut pas isoler une base
  // pour cliquer » ; « trop chargé » ; fond invisible en sombre sur une région. Faux hub avec trois bases
  // au même endroit (Budapest).
  const srv2 = await faux.demarrer(dir, gen, { memePlace: true });
  try {
    const ouvrir2 = async (page, sombre) => {
      const q = await nav.newPage({ viewport: { width: 1440, height: 1000 } });
      q.on('pageerror', (e) => ok(false, `erreur JavaScript : ${e.message}`));
      if (sombre) await q.addInitScript(() => localStorage.setItem('rtkc.theme', 'dark'));
      await q.goto(`${srv2.url}/vigie/${page}`);
      await q.waitForSelector(`${MAIN} svg[data-zoom]`);
      await q.waitForTimeout(300);
      return q;
    };
    // Repères vus (seuls ou pastilles) : aucun ne chevauche un autre, aucune animation sur la carte.
    const vus = (q) => q.evaluate((m) => {
      const svg = document.querySelector(`${m} svg[data-zoom]`);
      const els = [...svg.querySelectorAll('.mk[data-amas-x], g.amas')].filter((x) => getComputedStyle(x).visibility !== 'hidden' && !x.closest('[style*="visibility: hidden"]'));
      const c = els.map((x) => { const r = (x.matches('g.amas') ? x.querySelector('circle') : x.querySelector('circle, rect, path') || x).getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2, Math.min(r.width, r.height) / 2]; });
      let chev = 0;
      for (let i = 0; i < c.length; i++) for (let j = i + 1; j < c.length; j++) if (Math.hypot(c[i][0] - c[j][0], c[i][1] - c[j][1]) < c[i][2] + c[j][2] - 0.5) chev++;
      return { n: els.length, pastilles: svg.querySelectorAll('g.amas').length, chev, anim: svg.getAnimations({ subtree: true }).length, ping: svg.querySelectorAll('.ping').length,
        largeur: svg.getBoundingClientRect().width, vb: svg.getAttribute('viewBox') };
    }, MAIN);
    const q = await ouvrir2('bases.html', true);
    let v = await vus(q);
    ok(v.anim === 0 && v.ping === 0, `sobre : aucune animation sur la carte des bases (${v.anim} animation(s), ${v.ping} anneau(x))`);
    ok(v.chev === 0, `sobre : France, aucun repère n'en chevauche un autre (${v.chev} chevauchement(s))`);
    ok(v.pastilles > 0 && v.n < 763, `sobre : France, 763 bases montrées en ${v.n} repères dont ${v.pastilles} pastilles`);
    // Fond visible en sombre : la mer et les terres de la zone ne sont pas de la couleur de la carte.
    const fondSombre = await q.evaluate((m) => {
      const svg = document.querySelector(`${m} svg[data-zoom]`), carte = svg.closest('section.p');
      const terre = [...svg.querySelectorAll('path[vector-effect]')].map((x) => getComputedStyle(x).fill);
      return { mer: getComputedStyle(svg.querySelector('rect')).fill, carte: getComputedStyle(carte).backgroundColor, terre: terre[0] || '', dark: !document.querySelector('.app.light') };
    }, MAIN);
    ok(fondSombre.dark && fondSombre.mer !== fondSombre.carte && fondSombre.terre && fondSombre.terre !== fondSombre.carte && fondSombre.terre !== fondSombre.mer,
      `sobre : fond de carte visible en sombre (mer ${fondSombre.mer}, terre ${fondSombre.terre}, carte ${fondSombre.carte})`);
    // Un clic sur une pastille zoome sur ses bases ; le regroupement suit le zoom.
    const pa = await q.$(`${MAIN} svg[data-zoom] g.amas`);
    const avant = v.vb;
    if (pa) { await pa.scrollIntoViewIfNeeded(); const bx = await pa.boundingBox(); await q.mouse.click(bx.x + bx.width / 2, bx.y + bx.height / 2); await q.waitForTimeout(200); }
    v = await vus(q);
    ok(!!pa && v.vb !== avant && Number(v.vb.split(' ')[2]) < Number(avant.split(' ')[2]), `sobre : clic sur une pastille → zoom (${avant} → ${v.vb})`);
    ok(v.chev === 0, `sobre : après le zoom, aucun chevauchement (${v.chev})`);
    // Trois bases au même endroit : le zoom ne les sépare pas, une liste laisse choisir.
    await cliquer(q, 'fil', 'Europe');
    await cliquer(q, 'zone', 'Hongrie');
    await q.waitForTimeout(300);
    let liste = null;
    for (let i = 0; i < 15 && !liste; i++) {
      liste = await q.evaluate((m) => { const l = document.querySelector(`${m} [data-amas-liste]`); return l ? [...l.querySelectorAll('button')].map((x) => x.textContent.trim()) : null; }, MAIN);
      if (liste) break;
      const cible = await q.evaluateHandle((m) => {
        const svg = document.querySelector(`${m} svg[data-zoom]`), b = svg.querySelector('[data-mp="HUN9001"]'), r = svg.getBoundingClientRect(), v = svg.viewBox.baseVal;
        const x = r.left + (Number(b.getAttribute('data-amas-x')) - v.x) / v.width * r.width, y = r.top + (Number(b.getAttribute('data-amas-y')) - v.y) / v.height * r.height;
        let best = null, d = Infinity;
        svg.querySelectorAll('g.amas').forEach((g) => { const c = g.querySelector('circle').getBoundingClientRect(), e = Math.hypot(c.left + c.width / 2 - x, c.top + c.height / 2 - y); if (e < d) { d = e; best = g; } });
        return best;
      }, MAIN);
      if (!cible.asElement()) break;
      await cible.asElement().scrollIntoViewIfNeeded();
      const bx = await cible.asElement().boundingBox();
      await q.mouse.click(bx.x + bx.width / 2, bx.y + bx.height / 2);
      await q.waitForTimeout(150);
    }
    ok(!!liste && ['HUN9001', 'HUN9002', 'HUN9003'].every((mp) => liste.includes(mp)), `sobre : trois bases au même endroit → liste de choix (${liste ? liste.join(', ') : 'aucune'})`);
    if (liste) {
      const bouton = await q.evaluateHandle((m) => [...document.querySelectorAll(`${m} [data-amas-liste] button`)].find((x) => x.textContent.trim() === 'HUN9002'), MAIN);
      await bouton.asElement().scrollIntoViewIfNeeded();
      const bx = await bouton.asElement().boundingBox();
      await q.mouse.click(bx.x + bx.width / 2, bx.y + bx.height / 2);
      await q.waitForTimeout(300);
    }
    const choisie = await q.evaluate((m) => { const s = [...document.querySelectorAll(`${m} section.p`)].find((x) => /Base choisie/.test((x.querySelector('h2') || {}).textContent || '')); return s ? s.textContent : ''; }, MAIN);
    ok(/HUN9002/.test(choisie), 'sobre : choix dans la liste → la base est choisie (HUN9002)');
    await q.close();
    // Accueil : ronds de taille bornée (30 au plus), aucune animation, aucun chevauchement à l'échelle d'un pays.
    const a = await ouvrir2('accueil.html');
    const monde = await a.evaluate((m) => {
      const svg = document.querySelector(`${m} svg[data-zoom]`);
      return Math.max(...[...svg.querySelectorAll('g.mk circle')].map((c) => Number(c.getAttribute('r'))));
    }, MAIN);
    ok(monde <= 30, `sobre : Accueil, rond le plus grand du monde ${monde} (30 au plus, 1 259 bases en Europe)`);
    await a.evaluate((m) => { [...document.querySelectorAll(`${m} section.p nav a`)].find((x) => /une à une/.test(x.textContent)).click(); }, MAIN);
    await a.waitForTimeout(400);
    v = await vus(a);
    ok(v.anim === 0 && v.ping === 0, `sobre : Accueil, aucune animation sur la carte (${v.anim}, ${v.ping})`);
    ok(v.chev === 0 && v.pastilles > 0, `sobre : Accueil, bases une à une sans chevauchement (${v.n} repères, ${v.pastilles} pastilles, ${v.chev} chevauchement(s))`);
    await a.close();
  } catch (e) {
    ok(false, `essai interrompu : ${e.message}`);
  }
  // ---------------------------------------------------------------- petit réseau : toutes les bases dans un seul pays
  const srv3 = await faux.demarrer(dir, gen, { unPays: true });
  try {
    const u = await nav.newPage({ viewport: { width: 1440, height: 1000 } });
    u.on('pageerror', (e) => ok(false, `erreur JavaScript : ${e.message}`));
    await u.goto(`${srv3.url}/vigie/bases.html`);
    await attendreCarte(u);
    const geo = () => u.evaluate((m) => { // longitudes du bord gauche et du bord droit de la carte
      const s = document.querySelector(`${m} svg[data-geo]`), g = s.getAttribute('data-geo').split(',').map(Number), w = Number(s.getAttribute('viewBox').split(' ')[2]);
      return [g[0], g[0] + w / g[2] * 180 / Math.PI];
    }, MAIN);
    for (const [nom, o, e] of [['Monde', -179, 179], ['Europe', -5, 8], ['France', -5, 8]]) {
      await cliquer(u, 'fil', nom).catch(() => {});
      if (nom === 'France') await cliquer(u, 'fil', 'Europe').catch(() => {}).then(() => cliquer(u, 'fil', 'France'));
      const g = await geo(), ici = await u.evaluate((m) => document.querySelector(`${m} nav [aria-current=page]`).textContent, MAIN);
      ok(await fil(u) === 'Monde › Europe › France' && ici === nom, `un seul pays, zone ${nom} : le fil reste « Monde › Europe › France » (${await fil(u)}, ici ${ici})`);
      ok(g[0] <= o && g[1] >= e, `un seul pays, zone ${nom} : la carte va de ${g[0].toFixed(1)}° à ${g[1].toFixed(1)}° de longitude`);
    }
    await u.goto(`${srv3.url}/vigie/accueil.html`);
    await attendreCarte(u);
    await u.waitForFunction((m) => document.querySelector(`${m} svg[data-geo]`), MAIN, { timeout: 10000 });
    const g = await geo(), niveau = await u.evaluate((m) => document.querySelector(`${m} section.p nav [aria-current=true]`).textContent.trim(), MAIN);
    ok(g[0] <= -4.5 && g[1] >= 8 && /une à une/.test(niveau), `un seul pays, Accueil : ouvert sur la France entière (${g.map((x) => x.toFixed(1)).join('° à ')}°, ${niveau})`);
    await u.close();
  } catch (e) {
    ok(false, `essai interrompu : ${e.message}`);
  } finally {
    await srv3.fermer();
    await nav.close();
    await srv.fermer();
    await srv2.fermer();
  }
  console.log(`${n - echecs}/${n} vérifications passées`);
  process.exit(echecs ? 1 : 0);
})();
