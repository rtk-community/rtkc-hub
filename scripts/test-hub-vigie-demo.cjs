// SPDX-License-Identifier: AGPL-3.0-or-later
// Mode démonstration de Vigie (décision du propriétaire du 21/12/2026), dans Chromium, contre le vrai
// hub C lancé par c/rtkc-hub/tools/essai_vigie_ui.py sur une base neuve, mode démonstration
// allumé (MH_MODE_DEMO=1 ; 127.0.0.1 seulement, toute autre adresse est refusée). Politique de
// sécurité en mode bloquant : aucune violation, aucune erreur de script.
// Vérifie :
//   - le bandeau « Mode démonstration » en tête des pages, avec « Éteindre » pour l'administrateur
//     seulement (un lecteur voit le bandeau sans le bouton) ;
//   - les bases et rovers fictifs visibles et marqués « fictif » (Bases, fiche d'une base, Rovers,
//     carte, sessions), leurs boutons d'écriture désactivés ;
//   - le tri des rovers par altitude et par vitesse ;
//   - rien de fictif dans la sourcetable ni dans les fichiers du caster, ni dans l'export CSV des
//     rovers, ni dans les pages qui ne montrent pas le mode (modération des bases) ;
//   - le réglage dans Système › Données (allumé par défaut) ;
//   - « Éteindre » (administrateur) : le mode s'éteint (la ligne du journal de modération est relue
//     par essai_vigie_ui.py) ; rallumé par l'API, il revient ;
//   - le mode disparaît dès qu'une vraie base existe, sans toucher au réglage ;
//   - Réseau › VBS : un VBS fictif « allumé » (tuiles par classe, sondes, bases retenues, rovers servis,
//     décision inventée), marqué « fictif », « Recalculer » et l'interrupteur désactivés ; vbsd jamais
//     demandé (aucun appel des vraies routes du VBS), rien d'écrit dans les fichiers de vbsd ni du
//     caster ; VBS réel inchangé ; mode éteint, la page VBS d'avant revient. VIGIE_CAPTURES : captures
//     (deviceScaleFactor 2) en sombre et en clair ;
//   - Réseau › Calculs GNSS › Sources SSR et Ginan : SSR, Ginan et PPP fictifs (sources, flux, écarts,
//     alertes de trou et de retard ; Ginan en marche, convergence PPP, position PPP et position déclarée),
//     marqués « fictif », tous les boutons et champs désactivés ; aucune vraie route du SSR, de Ginan ou du
//     PPP demandée, aucune écriture ; configuration SSR réelle et fichiers du caster inchangés ; mode éteint
//     ou vraie base, les pages d'avant reviennent. VIGIE_CAPTURES : captures en sombre et en clair.
// Usage : node scripts/test-hub-vigie-demo.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE_ADMIN --caster DOSSIER_DU_CASTER
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
// CI : « playwright-core » seul, avec le Chrome de la machine (CSP_CHROME), comme scripts/test-hub-csp.cjs.
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

// Instantané d'un dossier (noms, tailles, dates, empreintes) : prouve que rien n'y a été écrit.
function instantane(dossier) {
  const o = {};
  const voir = (d) => {
    if (!fs.existsSync(d)) return;
    for (const n of fs.readdirSync(d).sort()) {
      const c = path.join(d, n), st = fs.statSync(c);
      if (st.isDirectory()) { o[c + '/'] = 'dossier'; voir(c); } else {
        o[c] = st.size + ' ' + st.mtimeMs + ' ' + crypto.createHash('sha256').update(fs.readFileSync(c)).digest('hex');
      }
    }
  };
  voir(dossier);
  return o;
}

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.caster || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-demo.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --caster DOSSIER');
    process.exit(2);
  }
  return a;
}
let n = 0;
function ok(cond, quoi, detail) {
  n++;
  assert(cond, quoi + (detail !== undefined ? ' : ' + detail : ''));
  console.log('ok    ' + quoi);
}
// Nombre affiché par Vigie (« 1 500 », « 12,5 », « — ») : null s'il n'y en a pas.
function nombre(s) {
  const t = String(s).replace(/[\s\u202f\u00a0]/g, '').replace(',', '.');
  return /^-?\d+(\.\d+)?$/.test(t) ? Number(t) : null;
}
function decroissant(l) {
  for (let i = 1; i < l.length; i++) if (l[i] > l[i - 1]) return false;
  return true;
}

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function contexte() {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: 'fr-FR', acceptDownloads: true });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    return ctx;
  }
  const ctx = await contexte();
  const connexion = await ctx.request.post(HUB + '/api/v1/auth/login', { data: { username: 'admin', password: a.mdp } });
  ok(connexion.ok(), 'connexion de l\'administrateur (' + connexion.status() + ')');
  async function api(c, methode, chemin, corps) {
    const r = await c.request.fetch(HUB + chemin, { method: methode, data: corps });
    let j = null;
    try { j = await r.json(); } catch (e) { j = null; }
    return { s: r.status(), j };
  }
  async function ouvrir(c, page) {
    const p = await c.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(page + ' : ' + m.text()); });
    p.on('pageerror', (e) => violations.push(page + ' : erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
    await p.locator('[data-lang]:not([hidden]) main').waitFor();
    return p;
  }
  const main = (p) => p.locator('[data-lang]:not([hidden]) main');
  // Dossiers écrits par le hub (essai_premier_mdp.Hub) : caster et vbsd, voisins.
  const DOSSIER_VBS = path.join(path.dirname(a.caster), 'vbs');
  async function vbsFictif() {
    const avantVbs = instantane(DOSSIER_VBS), avantCaster = instantane(a.caster);
    const vbsReel = (await api(ctx, 'GET', '/api/v1/vbs')).j, regReel = (await api(ctx, 'GET', '/api/v1/vbs/settings')).j;
    ok(vbsReel && vbsReel.enabled === false, 'VBS réel éteint au départ', JSON.stringify(vbsReel && vbsReel.enabled));
    // API : vue complète, vue légère, décision.
    let r = await api(ctx, 'GET', '/api/v1/demo/vbs');
    ok(r.s === 200 && r.j.active === true && r.j.demo === true && r.j.status.enabled === true && r.j.status.demo === true, 'API : VBS fictif allumé, marqué demo');
    const trajet = (await api(ctx, 'GET', '/api/v1/corrections')).j;
    const sortie = trajet.lines.filter(l=>l.kind==='vbs');
    ok(trajet.demo && !trajet.off.includes('vbs') && sortie.length===1 && sortie[0].state==='ok' &&
      sortie[0].out.mountpoints.includes(r.j.status.mountpoint) && sortie[0].from.count===r.j.bases.length,
      'Trajet de démonstration : VBS allumé, mêmes bases et même sortie');
    const tuiles = r.j.coverage.tiles;
    ok(Array.isArray(tuiles) && tuiles.length > 500 && tuiles.every((x) => x.demo === true), 'API : tuiles marquées demo', tuiles && tuiles.length);
    ok(r.j.probes.length === 4 && r.j.rovers.length === 5 && r.j.bases.length === 12 &&
      [...r.j.probes, ...r.j.rovers, ...r.j.bases].every((x) => x.demo === true), 'API : sondes, rovers, bases marqués demo');
    ok(r.j.rovers.every((x) => x.served === true), 'API : rovers servis par le VBS fictif');
    r = await api(ctx, 'GET', '/api/v1/demo/vbs?tiles=false');
    ok(r.s === 200 && r.j.coverage.tiles === null && r.j.rovers.length === 5, 'API : vue légère sans tuiles');
    r = await api(ctx, 'GET', '/api/v1/demo/vbs/decide?lat=46.56&lon=5.48');
    ok(r.s === 200 && r.j.demo === true && r.j.served === true && /FICTIF/.test(r.j.raw) && r.j.bases[0].role === 'MASTER', 'API : décision fictive (servie)', JSON.stringify(r.j));
    ok((await api(ctx, 'GET', '/api/v1/demo/vbs/decide?lat=95&lon=5')).s === 400, 'API : position invalide refusée (400)');

    // Page : tout ce que la page demande au hub est noté (aucune vraie route du VBS qui joindrait vbsd).
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push('vbs.html : ' + m.text()); });
    p.on('pageerror', (e) => violations.push('vbs.html : erreur de script : ' + e.message));
    const demandes = [];
    p.on('request', (q) => { const u = new URL(q.url()); if (u.pathname.startsWith('/api/')) demandes.push(q.method() + ' ' + u.pathname + u.search); });
    await p.goto(HUB + '/vigie/vbs.html', { waitUntil: 'networkidle' });
    await main(p).locator('svg[data-vbs="carte"]').waitFor();
    const avis = main(p).locator('[data-vbs="fictif"]');
    ok(await avis.count() === 1 && /VBS fictif \(mode démonstration\)/.test(await avis.innerText()) && /vbsd n’est pas appelé/.test(await avis.innerText()), 'VBS : carte « VBS fictif », vbsd pas appelé');
    ok(/VBS réel de ce hub\s*éteint/.test(await avis.innerText()), 'VBS : état du VBS réel dit (éteint)');
    ok(await bandeau(p).count() === 1, 'VBS : bandeau du mode démonstration');
    ok(await main(p).locator('h2 [data-fictif]').count() >= 6, 'VBS : chaque carte marquée « fictif »', await main(p).locator('h2 [data-fictif]').count());
    ok(await vis(p).locator('.subs a[href="vbs.html"] svg rect').count() === 0, 'VBS : sous-onglet sans cadenas (VBS fictif allumé)');
    const carte = main(p).locator('svg[data-vbs="carte"]');
    const cl = { vbs: await carte.locator('[data-classe="vbs"]').count(), near: await carte.locator('[data-classe="near"]').count(), hors: await carte.locator('[data-classe="hors"]').count() };
    ok(cl.vbs > 50 && cl.near > 50 && cl.hors > 50 && cl.vbs + cl.near + cl.hors === tuiles.length, 'VBS : tuiles fictives par classe', JSON.stringify(cl));
    ok(await carte.locator('[data-vbs="base"]').count() === 12 && await carte.locator('[data-vbs="sonde"]').count() === 4, 'VBS : 12 bases et 4 sondes fictives sur la carte');
    ok(await carte.locator('rect[data-vbs="mer"]').count() === 1 && await carte.locator('path[data-vbs="terre"]').count() > 0, 'VBS : fond du monde, mer et terres');
    ok(await main(p).locator('[data-vbs="rover"]').count() === 5, 'VBS : 5 rovers fictifs servis');
    ok(await main(p).locator('[data-vbs="base-retenue"]').count() === 12 && /muette/.test(await main(p).locator('[data-vbs="bases"]').innerText()), 'VBS : bases retenues (Reims muette)');
    // Boutons désactivés : « Recalculer » et l'interrupteur.
    const rc = main(p).locator('button[data-vbs="recalculer"]'), et = main(p).locator('button[data-vbs="eteindre"]');
    ok(await rc.count() === 1 && await rc.isDisabled(), 'VBS : « Recalculer » désactivé');
    ok(await et.count() === 1 && await et.isDisabled() && await main(p).locator('button[data-vbs="allumer"]').count() === 0, 'VBS : interrupteur désactivé');
    let dialogues = 0;
    p.on('dialog', (d) => { dialogues++; return d.dismiss(); });
    await et.click({ force: true });
    await rc.click({ force: true });
    await p.waitForTimeout(500);
    ok(dialogues === 0, 'VBS : clic forcé sur les boutons désactivés : rien ne se passe');
    // Zoom de la carte (même mécanisme que le VBS réel) : noms sans chevauchement, « + », clic sur une tuile
    // de la carte zoomée, zoom gardé quand la page est redessinée, « Tout voir ».
    const vbDemo = () => carte.getAttribute('viewBox');
    const nomsVus = () => p.evaluate(() => {
      const g = Array.from(document.querySelectorAll('[data-lang]:not([hidden]) main svg[data-vbs="carte"] g[data-vbs="nom"]')).filter((e) => e.getAttribute('visibility') !== 'hidden');
      const r = g.map((e) => e.querySelector('rect').getBoundingClientRect());
      let chev = 0;
      for (let i = 0; i < r.length; i++) for (let j = i + 1; j < r.length; j++) if (r[i].left < r[j].right && r[j].left < r[i].right && r[i].top < r[j].bottom && r[j].top < r[i].bottom) chev++;
      return { vus: g.length, chev, h: r.length ? Math.round(r[0].height) : 0 };
    });
    const vbD0 = await vbDemo(), n0 = await nomsVus(), rendus0 = await p.evaluate(() => Vigie.rendus.faits);
    ok(n0.chev === 0 && n0.vus >= 1 && n0.h >= 14 && n0.h <= 28, 'VBS : noms sur plaque, sans chevauchement au cadrage de départ', JSON.stringify(n0));
    await main(p).locator('[data-zoom-action="plus"]').click();
    await main(p).locator('[data-zoom-action="plus"]').click();
    const vbD1 = await vbDemo(), n1 = await nomsVus();
    ok(await p.evaluate(() => Vigie.rendus.faits) === rendus0, 'VBS : zoom sans nouveau rendu de la page (viewBox seul)');
    ok(Number(vbD1.split(' ')[2]) < Number(vbD0.split(' ')[2]) / 2, 'VBS : « + » deux fois rapproche la carte', vbD0 + ' → ' + vbD1);
    ok(n1.chev === 0 && n1.h === n0.h, 'VBS : noms de même taille à l\'écran après zoom, toujours sans chevauchement', JSON.stringify(n1));
    // Tuile la plus proche du centre de la carte zoomée : vrai clic (sans forcer), position remplie.
    await carte.scrollIntoViewIfNeeded();
    const pt = await p.evaluate(() => {
      const s = document.querySelector('[data-lang]:not([hidden]) main svg[data-vbs="carte"]'), r = s.getBoundingClientRect();
      let best = null;
      s.querySelectorAll('[data-classe]').forEach((e) => {
        const b = e.getBoundingClientRect(), x = b.left + b.width / 2, y = b.top + b.height / 2, d = Math.hypot(x - r.left - r.width / 2, y - r.top - r.height / 2);
        if (!best || d < best.d) best = { d, x, y, w: b.width };
      });
      return best;
    });
    ok(pt && pt.w > 20, 'VBS : tuile agrandie par le zoom', JSON.stringify(pt));
    await p.mouse.click(pt.x, pt.y);
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) form[data-vbs="decider"] input[name="lat"]').value !== '');
    ok(/Position remplie depuis la tuile/.test(await main(p).innerText()), 'VBS : clic sur une tuile de la carte zoomée : position remplie');
    ok(await vbDemo() === vbD1, 'VBS : zoom gardé quand la page est redessinée', await vbDemo());
    await main(p).locator('[data-vbs="tout-voir"]').click();
    ok(await vbDemo() === vbD0, 'VBS : « Tout voir » revient au cadrage de départ', await vbDemo());
    // Clic sur une tuile servie, puis décision fictive.
    await carte.locator('[data-classe="vbs"]').first().click({ force: true });
    const fo = main(p).locator('form[data-vbs="decider"]');
    await p.waitForFunction(() => document.querySelector('[data-lang]:not([hidden]) form[data-vbs="decider"] input[name="lat"]').value !== '');
    await fo.locator('button[type="submit"]').click();
    await main(p).locator('[data-vbs="reponse"]').waitFor();
    const rep = await main(p).locator('[data-vbs="reponse"]').innerText();
    ok(/Décision fictive/.test(rep) && /servie : station virtuelle \(fictive\)/.test(rep) && !/servie par vbsd/.test(rep) && /maître DEMO/.test(rep) && await main(p).locator('[data-vbs="reponse"] [data-fictif]').count() === 1, 'VBS : décision fictive affichée et marquée', rep.slice(0, 200));
    ok(await main(p).locator('[data-vbs="reponse"] tbody tr').count() >= 3, 'VBS : grappe fictive (au moins 3 bases)');
    await fo.locator('input[name="lat"]').fill('0');
    await fo.locator('input[name="lon"]').fill('0');
    await fo.locator('button[type="submit"]').click();
    // La réponse précédente disparaît dès l’envoi. Attendre la nouvelle avant de lire son texte.
    await main(p).locator('[data-vbs="reponse"]').filter({ hasText: 'Aucune base candidate' }).waitFor();
    await p.waitForFunction(() => /Aucune base candidate/.test(document.querySelector('[data-lang]:not([hidden]) main [data-vbs="reponse"]').textContent));
    ok(/refusée/.test(await main(p).locator('[data-vbs="reponse"]').innerText()), 'VBS : décision fictive hors couverture');
    // Aucune vraie route du VBS demandée par la page (vbsd, recalcul, interrupteur).
    const vraies = demandes.filter((x) => /\/api\/v1\/vbs\/(decide|coverage|probes)|PUT \/api\/v1\/vbs\/settings|\/coverage\/refresh/.test(x));
    ok(vraies.length === 0 && demandes.some((x) => /\/api\/v1\/demo\/vbs\/decide\?lat=/.test(x)), 'VBS : seules les routes fictives sont demandées', vraies.join(', '));
    // Captures.
    if (process.env.VIGIE_CAPTURES) {
      for (const theme of ['dark', 'light']) {
        const c2 = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 2, locale: 'fr-FR', storageState: await ctx.storageState() });
        await c2.route('**/*', (q) => (new URL(q.request().url()).hostname === '127.0.0.1' ? q.continue() : q.abort()));
        const p2 = await c2.newPage();
        await p2.goto(HUB + '/vigie/connexion.html');
        await p2.evaluate((t2) => localStorage.setItem('rtkc.theme', t2), theme);
        await p2.goto(HUB + '/vigie/vbs.html', { waitUntil: 'networkidle' });
        await main(p2).locator('svg[data-vbs="carte"]').waitFor();
        const f2 = main(p2).locator('form[data-vbs="decider"]');
        await f2.locator('input[name="lat"]').fill('46.56');
        await f2.locator('input[name="lon"]').fill('5.48');
        await f2.locator('button[type="submit"]').click();
        await main(p2).locator('[data-vbs="reponse"]').waitFor();
        await p2.screenshot({ path: path.join(process.env.VIGIE_CAPTURES, 'vbs-demo-' + (theme === 'dark' ? 'sombre' : 'clair') + '.png'), fullPage: true });
        // Carte de couverture seule, animations finies : cadrage de départ, puis zoomée (« + » deux fois).
        await p2.emulateMedia({ reducedMotion: 'reduce' });
        const fin = () => p2.evaluate(() => document.getAnimations().forEach((x) => { try { x.finish(); } catch (e) { /* animation sans fin */ } }));
        const couv2 = main(p2).locator('section[data-vbs="couverture"]'), th = theme === 'dark' ? 'sombre' : 'clair';
        await fin();
        await couv2.screenshot({ path: path.join(process.env.VIGIE_CAPTURES, 'vbs-zoom-depart-' + th + '.png') });
        await main(p2).locator('[data-zoom-action="plus"]').click();
        await main(p2).locator('[data-zoom-action="plus"]').click();
        await fin();
        await couv2.screenshot({ path: path.join(process.env.VIGIE_CAPTURES, 'vbs-zoom-zoome-' + th + '.png') });
        await c2.close();
      }
    }
    await p.close();
    // Rien d'écrit : fichiers de vbsd et du caster inchangés, VBS réel inchangé.
    ok(JSON.stringify(instantane(DOSSIER_VBS)) === JSON.stringify(avantVbs), 'VBS fictif : dossier de vbsd inchangé (' + Object.keys(avantVbs).length + ' entrées)');
    ok(JSON.stringify(instantane(a.caster)) === JSON.stringify(avantCaster), 'VBS fictif : fichiers du caster inchangés (' + Object.keys(avantCaster).length + ' entrées)');
    for (const f of Object.keys(avantCaster).filter((x) => !x.endsWith('/'))) {
      ok(!/DEMO|fictiv|Démo|VBS/.test(fs.readFileSync(f, 'utf8')), path.basename(f) + ' : ni base fictive ni point de montage VBS');
    }
    const apresReel = (await api(ctx, 'GET', '/api/v1/vbs/settings')).j;
    ok(apresReel.enabled === regReel.enabled && apresReel.origin === regReel.origin && (await api(ctx, 'GET', '/api/v1/vbs')).j.enabled === false, 'VBS réel inchangé (réglage et état)');
  }
  // Réseau › Calculs GNSS : SSR, Ginan et PPP fictifs.
  async function calculsFictifs() {
    const avantCaster = instantane(a.caster), ssrReel = (await api(ctx, 'GET', '/api/v1/ssr')).j, pppReel = (await api(ctx, 'GET', '/api/v1/ppp')).j;
    ok(ssrReel && Array.isArray(ssrReel.sources) && !ssrReel.sources.some((x) => x.demo), 'SSR réel : aucune source fictive dans GET /api/v1/ssr', ssrReel && ssrReel.sources.length);
    ok(ssrReel.ginan === null && !ssrReel.config.ginan_enabled, 'SSR réel : Ginan réel éteint, sans état');
    // API : SSR fictif.
    let r = await api(ctx, 'GET', '/api/v1/demo/ssr');
    ok(r.s === 200 && r.j.active === true && r.j.demo === true && r.j.ssr.demo === true, 'API : SSR fictif, marqué demo');
    const src = r.j.ssr.sources;
    const trajetSSR = (await api(ctx, 'GET', '/api/v1/corrections')).j;
    const lignesSSR = trajetSSR.lines.filter(l=>l.kind==='ssr');
    ok(trajetSSR.demo && r.j.ssr.config.enabled && !trajetSSR.off.includes('ssr') &&
      lignesSSR.length===1 && lignesSSR[0].state==='ok' && lignesSSR[0].from.count===src.length &&
      lignesSSR[0].out.mountpoints.includes(r.j.ssr.config.output_mountpoint),
      'Trajet de démonstration : SSR allumé, mêmes sources et même sortie');
    ok(src.length === 6 && src.every((x) => x.demo === true && x.state.demo === true) && src.some((x) => x.name === 'ginan'), 'API : 6 sources fictives (dont « ginan »), marquées demo');
    ok(src.every((x) => !x.host || x.host.endsWith('.example')) && src.every((x) => x.password === undefined), 'API : hôtes inventés (.example), aucun mot de passe');
    ok(r.j.history.step_s === 600 && r.j.history.sources.length === 5 && r.j.history.sources.every((x) => x.demo === true && x.points.length >= 100), 'API : écarts sur 24 h (pas de 10 min)');
    ok(r.j.streams.length === 6 && r.j.streams.every((x) => x.demo === true && x.sats_by_system), 'API : flux fictifs (satellites par constellation)');
    const genres = new Set(r.j.alerts.map((x) => x.kind));
    ok(r.j.alerts.length >= 20 && r.j.alerts.every((x) => x.demo === true) && genres.has('gap') && genres.has('late'), 'API : alertes de trou et de retard sur 24 h', r.j.alerts.length);
    r = await api(ctx, 'GET', '/api/v1/demo/ginan');
    ok(r.s === 200 && r.j.active === true && r.j.ppp.bases.length === 8 && r.j.ppp.bases.every((x) => x.demo === true), 'API : PPP fictif de 8 bases, marqué demo');
    ok(r.j.convergence.length === 8 && r.j.convergence.filter((x) => x.points.length === 121).length === 7 && r.j.bases.length === 12, 'API : convergence sur 2 h (7 bases qui diffusent)');
    ok(r.j.ssr.ginan.demo === true && r.j.ssr.ginan.stations.length === 9 && r.j.ssr.ginan.skipped.length === 2, 'API : Ginan fictif (9 bases données, 2 écartées)');

    // Pages : tout ce qu'elles demandent au hub est noté.
    const ouvrirCalc = async (page, attendre) => {
      const p = await ctx.newPage();
      p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(page + ' : ' + m.text()); });
      p.on('pageerror', (e) => violations.push(page + ' : erreur de script : ' + e.message));
      const dem = [];
      p.on('request', (q) => { const u = new URL(q.url()); if (u.pathname.startsWith('/api/')) dem.push(q.method() + ' ' + u.pathname + u.search); });
      await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
      await main(p).locator(attendre).first().waitFor();
      return { p, dem };
    };
    const actifs = (p) => main(p).locator('button:not([disabled]), input:not([disabled]), select:not([disabled])').evaluateAll((l) => l.map((x) => x.id || x.textContent.trim() || x.tagName));
    let dialogues = 0;
    // Sources SSR.
    let { p, dem } = await ouvrirCalc('ssr.html', '[data-calculs="fictif"]');
    p.on('dialog', (d) => { dialogues++; return d.dismiss(); });
    let txt = await main(p).innerText();
    ok(/SSR fictif \(mode démonstration\)/.test(txt) && /Aucun flux réel n’est lu/.test(txt) && await bandeau(p).count() === 1, 'SSR : carte « SSR fictif », aucun flux réel lu, bandeau');
    ok(/Combinaison publiée/.test(txt) && /DEMO_SSR0/.test(txt), 'SSR : combinaison fictive publiée sur DEMO_SSR0');
    ok(/Démo SSR A \(fictif\)/.test(txt) && /Démo SSR D \(fictif, secours\)/.test(txt) && /ginan/.test(txt), 'SSR : sources fictives listées');
    ok(await main(p).locator('h2 [data-fictif]').count() >= 7, 'SSR : chaque carte marquée « fictif »', await main(p).locator('h2 [data-fictif]').count());
    ok(await main(p).locator('svg[role="img"] path[stroke-width="2.2"]').count() === 5, 'SSR : courbe des écarts (5 sources)');
    ok(await main(p).locator('tr[data-calculs="flux"]').count() === 5 && /RTCM 1060/.test(await main(p).locator('section[data-calculs="flux"]').innerText()), 'SSR : flux SSR fictifs (messages, débit, satellites G · E · R · C)');
    ok(await main(p).locator('tr[data-calculs="alerte"][data-genre="gap"]').count() >= 10 && await main(p).locator('tr[data-calculs="alerte"][data-genre="late"]').count() >= 10, 'SSR : alertes de trou et de retard');
    const plis = main(p).locator('.reception .chb');
    const deplier = plis.first();
    ok(await plis.count() === 6, 'SSR : six détails de source consultables');
    await deplier.click();
    ok(await deplier.getAttribute('aria-expanded') === 'true', 'SSR : détail ouvert sans écriture');
    let restants = await actifs(p);
    ok(restants.length === await plis.count(), 'SSR : seuls les boutons de détail restent actifs');
    ok(await main(p).locator('button:not(.chb):not(:disabled),input:not(:disabled),select:not(:disabled)').count() === 0 && await main(p).locator('button[data-fictif-bouton]').count() >= 10, 'SSR : tous les boutons et champs désactivés', restants.join(', '));
    await main(p).locator('#ssr-ajouter').click({ force: true });
    await main(p).locator('button[data-ssr="supprimer"]').first().click({ force: true });
    ok(await main(p).locator('#ssr-f-ok').isDisabled(), 'SSR : aucune création de source fictive');
    await main(p).locator('#ssr-f-ok').click({ force: true });
    await main(p).locator('#ssr-reglages summary').first().click();
    ok(await main(p).locator('#cs-ok').isDisabled(), 'SSR : le réglage de la combinaison est en lecture seule');
    await main(p).locator('#cs-ok').click({ force: true });
    await p.waitForTimeout(500);
    ok(dialogues === 0 && !dem.some((x) => !x.startsWith('GET ')), 'SSR : clics forcés sur les boutons désactivés : rien n’est envoyé', dem.filter((x) => !x.startsWith('GET ')).join(', '));
    ok(!dem.some((x) => /GET \/api\/v1\/(ssr|ppp)(\/|\?|$)/.test(x)) && dem.some((x) => /\/api\/v1\/demo\/ssr$/.test(x)), 'SSR : seule la route fictive est demandée (ni /ssr ni /ssr/history)', dem.join(', '));
    await p.close();
    // Ginan.
    ({ p, dem } = await ouvrirCalc('ginan.html', '[data-calculs="convergence"]'));
    p.on('dialog', (d) => { dialogues++; return d.dismiss(); });
    txt = await main(p).innerText();
    ok(/Ginan et PPP fictifs \(mode démonstration\)/.test(txt) && /Ginan n’est pas appelé/.test(txt), 'Ginan : carte « Ginan et PPP fictifs », Ginan pas appelé');
    ok(/Ginan en marche/.test(txt) && /9 sur 12/.test(txt) && /DEMO_GINAN/.test(txt), 'Ginan : Ginan fictif en marche, 9 bases données sur 12');
    ok(await main(p).locator('h2 [data-fictif]').count() >= 10, 'Ginan : chaque carte marquée « fictif »', await main(p).locator('h2 [data-fictif]').count());
    ok(await main(p).locator('path[data-calculs="trait-convergence"]').count() === 7, 'Ginan : courbes de convergence (7 bases)');
    const comp = main(p).locator('tr[data-calculs="comparaison"]');
    ok(await comp.count() === 8, 'Ginan : position PPP et position déclarée (8 bases)');
    const lyon = await comp.filter({ hasText: 'DEMO05' }).innerText(), reims = await comp.filter({ hasText: 'DEMO08' }).innerText();
    ok(/flux absent/.test(reims) && /DEMO05/.test(lyon), 'Ginan : base muette sans calcul (flux absent)', reims);
    restants = await actifs(p);
    ok(restants.length === 0 && await main(p).locator('a[href="/manuel#moteur"]', { hasText: 'Notes de mise en route' }).count() === 1,
      'Ginan : notes de mise en route accessibles et aucune commande active', restants.join(', '));
    await main(p).locator('#gn-ok').click({ force: true });
    await p.waitForTimeout(500);
    ok(dialogues === 0 && !dem.some((x) => !x.startsWith('GET ')), 'Ginan : clics forcés sur les boutons désactivés : rien n’est envoyé');
    ok(!dem.some((x) => /GET \/api\/v1\/(ssr|ppp|bases|host\/resources)(\/|\?|$)/.test(x)) && dem.some((x) => /\/api\/v1\/demo\/ginan$/.test(x)), 'Ginan : seule la route fictive est demandée', dem.join(', '));
    // Anglais : la page se rend aussi.
    await p.evaluate(() => { localStorage.setItem('rtkc.lang', 'en'); });
    await p.reload({ waitUntil: 'networkidle' });
    await main(p).locator('[data-calculs="fictif"]').waitFor();
    const en = await main(p).innerText();
    ok(/Made-up Ginan and PPP \(demo mode\)/.test(en) && /Base PPP convergence/.test(en) && /PPP position and declared position/.test(en), 'Ginan : en anglais aussi (« Made-up Ginan and PPP »)');
    await p.evaluate(() => { localStorage.removeItem('rtkc.lang'); });
    await p.close();
    // Les positions PPP se consultent sur la page qui leur est consacrée.
    ({ p, dem } = await ouvrirCalc('positions.html', '#ppp-bases summary'));
    ok(await main(p).locator('.vue [data-etat]:disabled').count() === 5 &&
       await main(p).locator('.cib svg').count() > 0 && await main(p).locator('.bsl li.bs').count() === 8 &&
       /Positions virtuelles/.test(await main(p).innerText()) && /Convergence fictive/.test(await main(p).innerText()),
       'Positions : cible, cinq filtres, huit lignes et convergence virtuelles');
    await main(p).locator('#ppp-bases > summary').click();
    ok(await main(p).locator('#ppp-bases tbody tr:visible').count() === 8, 'Positions : PPP des huit bases de démonstration');
    ok(await main(p).locator('input:enabled, select:enabled, button:enabled').count() === 0, 'Positions : aucune commande active');
    ok(dem.some(x => x === 'GET /api/v1/demo/ginan') && dem.every(x => x.startsWith('GET ') && !/\/api\/v1\/(ssr|ppp|positions)(\/|\?|$)/.test(x)),
      'Positions : mesures virtuelles uniquement', dem.join(', '));
    await p.close();
    // Captures : pages entières et parties fictives, animations finies, sombre et clair.
    if (process.env.VIGIE_CAPTURES) {
      for (const theme of ['dark', 'light']) {
        const th = theme === 'dark' ? 'sombre' : 'clair';
        const c2 = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 2, locale: 'fr-FR', storageState: await ctx.storageState(), reducedMotion: 'reduce' });
        await c2.route('**/*', (q) => (new URL(q.request().url()).hostname === '127.0.0.1' ? q.continue() : q.abort()));
        const p2 = await c2.newPage();
        await p2.goto(HUB + '/vigie/connexion.html');
        await p2.evaluate((t2) => localStorage.setItem('rtkc.theme', t2), theme);
        const fin = () => p2.evaluate(() => document.getAnimations().forEach((x) => { try { x.finish(); } catch (e) { /* animation sans fin */ } }));
        for (const [page, attendre, parties] of [['ssr.html', '[data-calculs="alertes"]', [['flux', 'section[data-calculs="flux"]'], ['alertes', 'section[data-calculs="alertes"]']]],
          ['ginan.html', '[data-calculs="convergence"]', [['convergence', 'section[data-calculs="convergence"]'], ['comparaison', 'section[data-calculs="comparaison"]']]]]) {
          await p2.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
          await main(p2).locator(attendre).waitFor();
          await fin();
          const nom = page.replace('.html', '');
          await p2.screenshot({ path: path.join(process.env.VIGIE_CAPTURES, nom + '-demo-' + th + '.png'), fullPage: true });
          for (const [partie, sel] of parties) {
            await fin();
            await main(p2).locator(sel).screenshot({ path: path.join(process.env.VIGIE_CAPTURES, nom + '-demo-' + partie + '-' + th + '.png') });
          }
        }
        await c2.close();
      }
    }
    // Rien d'écrit : configuration SSR et PPP réelles, fichiers du caster.
    ok(JSON.stringify((await api(ctx, 'GET', '/api/v1/ssr')).j) === JSON.stringify(ssrReel), 'SSR réel inchangé (configuration, sources, état)');
    ok(JSON.stringify((await api(ctx, 'GET', '/api/v1/ppp')).j) === JSON.stringify(pppReel), 'PPP réel inchangé');
    ok(JSON.stringify(instantane(a.caster)) === JSON.stringify(avantCaster), 'calculs fictifs : fichiers du caster inchangés (' + Object.keys(avantCaster).length + ' entrées)');
  }
  // Mode éteint (ou vraie base) : les pages SSR et Ginan d'avant, sans rien de fictif.
  async function calculsSansDemo(quand) {
    for (const route of ['/api/v1/demo/ssr', '/api/v1/demo/ginan']) {
      const r = await api(ctx, 'GET', route);
      ok(r.s === 200 && r.j.active === false && r.j.ssr === undefined, quand + ' : ' + route + ' inactif', JSON.stringify(r.j));
    }
    for (const page of ['ssr.html', 'ginan.html']) {
      const p = await ctx.newPage();
      p.on('pageerror', (e) => violations.push(page + ' : erreur de script : ' + e.message));
      const dem = [];
      p.on('request', (q) => { const u = new URL(q.url()); if (u.pathname.startsWith('/api/')) dem.push(u.pathname); });
      await p.goto(HUB + '/vigie/' + page, { waitUntil: 'networkidle' });
      await main(p).locator('h1').waitFor();
      await p.waitForTimeout(300);
      ok(await main(p).locator('[data-calculs="fictif"], [data-fictif], [data-fictif-bouton]').count() === 0 && !/fictif|DEMO_/.test(await main(p).innerText()) && dem.includes('/api/v1/ssr'),
        quand + ' : ' + page + ' d\'avant (vraie route /api/v1/ssr lue), rien de fictif');
      await p.close();
    }
  }
  // Mode éteint (ou vraie base) : la page VBS d'avant, sans rien de fictif.
  async function vbsSansDemo(quand) {
    let r = await api(ctx, 'GET', '/api/v1/demo/vbs');
    ok(r.s === 200 && r.j.active === false && r.j.coverage === undefined, quand + ' : /api/v1/demo/vbs inactif', JSON.stringify(r.j));
    ok((await api(ctx, 'GET', '/api/v1/demo/vbs/decide?lat=46.56&lon=5.48')).s === 404, quand + ' : décision fictive refusée (404)');
    const p = await ouvrir(ctx, 'vbs.html');
    await main(p).locator('.offcard').waitFor();
    ok(await main(p).locator('[data-vbs="fictif"], [data-fictif]').count() === 0 && await main(p).locator('.offcard button[data-vbs="allumer"]').count() === 1,
      quand + ' : page VBS d\'avant (fonction éteinte, « Allumer le VBS »), rien de fictif');
    await p.close();
  }
  const bandeau = (p) => p.locator('[data-lang]:not([hidden]) [data-demo-bandeau]');
  const vis = (p) => p.locator('[data-lang]:not([hidden])');

  // ---- le hub : mode actif sur un hub neuf, réglage allumé par défaut.
  let r = await api(ctx, 'GET', '/api/v1/demo/settings');
  ok(r.s === 200 && r.j.enabled === true && r.j.default_enabled === true && r.j.origin === 'defaut', 'réglage du mode : allumé par défaut', JSON.stringify(r.j));
  ok(r.j.active === true && r.j.reason === null && r.j.bases === 12 && r.j.rovers === 20, 'mode actif sur un hub sans base ni caster public', JSON.stringify(r.j));

  // ---- Accueil : bandeau et bouton « Éteindre » (administrateur).
  let p = await ouvrir(ctx, 'accueil.html');
  await bandeau(p).waitFor();
  let t = await bandeau(p).innerText();
  ok(/Mode démonstration : bases et rovers fictifs\. Il s’éteint tout seul à la première vraie base\./.test(t), 'Accueil : bandeau du mode démonstration', t);
  ok(await bandeau(p).locator('button[data-demo-eteindre]').count() === 1, 'Accueil : « Éteindre » pour l\'administrateur');
  await p.close();

  // L'équipe peut ajouter une vraie base sans éteindre la démonstration.
  for (const [ancre, origine] of [['relier', 'local'], ['relayer', 'remote']]) {
    p = await ouvrir(ctx, 'accueil.html');
    const choix = vis(p).locator('[data-premiere-base] a[href="bases.html#' + ancre + '"]');
    ok(await vis(p).locator('[data-premiere-base] a[href="appairages.html"]').count() > 0, 'accès aux demandes des Stations');
    await choix.click();
    const champ = p.locator('[role="dialog"] #nv-or');
    await champ.waitFor();
    ok(await champ.inputValue() === origine, 'formulaire prérempli : ' + origine);
    ok(await p.locator('[role="dialog"] #nv-hote').isVisible() === (origine === 'remote'), 'champs du caster distant : ' + origine);
    await champ.selectOption(origine === 'remote' ? 'local' : 'remote');
    ok(await p.locator('[role="dialog"] #nv-hote').isVisible() === (origine === 'local'), 'origine modifiable : ' + origine);
    await p.close();
  }

  // ---- Bases : bases fictives listées, marquées, sans écriture possible.
  p = await ouvrir(ctx, 'bases.html');
  await main(p).locator('text=DEMO05').first().waitFor();
  t = await main(p).innerText();
  ok(await bandeau(p).count() === 1, 'Bases : bandeau présent');
  ok(/DEMO01/.test(t) && /DEMO05/.test(t), 'Bases : bases fictives listées');
  ok(await main(p).locator('[data-fictif]').count() >= 1, 'Bases : étiquette « fictif »');
  const cases = main(p).locator('input[data-coche]');
  const nc = await cases.count();
  ok(nc > 0, 'Bases : une case d\'action groupée par base de la liste');
  if (nc) {
    const actives = await cases.evaluateAll((l) => l.filter((x) => !x.disabled).length);
    ok(actives === 0, 'Bases : cases d\'action groupée désactivées pour les bases fictives (' + nc + ' cases)');
  }
  // Export CSV des bases (fait dans la page) : aucune base fictive.
  const exp = main(p).locator('button', { hasText: 'Exporter la liste' });
  ok(await exp.count() === 1, 'Bases : bouton « Exporter la liste »');
  {
    const [tel] = await Promise.all([p.waitForEvent('download'), exp.click()]);
    const csv = fs.readFileSync(await tel.path(), 'utf8');
    ok(!/DEMO\d\d/.test(csv) && !/fictive/.test(csv), 'Bases : export CSV sans base fictive');
  }
  await p.close();

  // ---- Fiche d'une base fictive : étiquette, aucun bouton d'écriture actif.
  p = await ouvrir(ctx, 'base.html#DEMO03');
  await main(p).locator('h1').waitFor();
  ok(/Bordeaux/.test(await main(p).locator('h1').innerText()) && await main(p).locator('h1 [data-fictif]').count() === 1, 'Fiche DEMO03 : nom et étiquette « fictif »');
  const boutons = await main(p).locator('button').evaluateAll((l) => l.filter((x) => !x.disabled).map((x) => x.textContent.trim()));
  ok(boutons.length === 0, 'Fiche DEMO03 : boutons d\'écriture désactivés', boutons.join(', '));
  await p.close();

  // ---- Rovers connectés : 20 rovers fictifs, marqués, triés par vitesse et par altitude.
  p = await ouvrir(ctx, 'rovers.html');
  await main(p).locator('text=Démo tracteur 1').first().waitFor();
  t = await main(p).innerText();
  ok(/Démo avion 2/.test(t) && /Démo bateau 1/.test(t) && /Démo drone 1/.test(t), 'Rovers : rovers fictifs listés (avion, bateau, drone…)');
  const lignes = main(p).locator('.tbl tbody tr');
  ok(await lignes.count() === 20, 'Rovers : 20 lignes', await lignes.count());
  ok(await main(p).locator('.tbl tbody tr [data-fictif]').count() === 20, 'Rovers : chaque rover fictif est marqué');
  async function colonne(i) { return (await lignes.evaluateAll((l, k) => l.map((tr) => tr.children[k].textContent), i)).map(nombre); }
  let vit = await colonne(5);
  ok(vit.every((x) => x !== null) && decroissant(vit), 'Rovers : tri par vitesse, le plus rapide d\'abord', vit.join(' '));
  ok(vit[0] >= 150, 'Rovers : un avion en tête du tri par vitesse', vit[0]);
  await p.selectOption('[data-lang]:not([hidden]) #tri', { index: 1 });
  await p.waitForFunction(() => /par altitude/.test(document.querySelector('[data-lang]:not([hidden]) main').innerText));
  let alt = await colonne(3);
  ok(alt.every((x) => x !== null) && decroissant(alt), 'Rovers : tri par altitude, le plus haut d\'abord', alt.join(' '));
  ok(alt[0] >= 1000 && alt[alt.length - 1] === 0, 'Rovers : avion en haut, bateau à 0 m en bas', alt[0] + ' … ' + alt[alt.length - 1]);
  // Filtre d'altitude : seuls les avions au-dessus de 1 000 m.
  await p.fill('[data-lang]:not([hidden]) #alta', '1000');
  await p.locator('[data-lang]:not([hidden]) #alta').dispatchEvent('change');
  await p.waitForFunction(() => document.querySelectorAll('[data-lang]:not([hidden]) main .tbl tbody tr').length === 2);
  ok(/Démo avion 1/.test(await main(p).innerText()), 'Rovers : filtre d\'altitude (au-dessus de 1 000 m : les deux avions)');
  await p.close();
  // Fiche d'un rover fictif : « Couper la session » désactivé.
  p = await ouvrir(ctx, 'rovers.html#9000000000000001');
  await main(p).locator('#fiche [data-fictif]').waitFor();
  const couper = main(p).locator('#fiche button', { hasText: 'Couper la session' });
  ok(await couper.count() === 1 && await couper.isDisabled(), 'Fiche d\'un rover fictif : « Couper la session » désactivé');
  await p.close();

  // ---- Carte des rovers : symboles fictifs (infobulle « fictif »).
  p = await ouvrir(ctx, 'rovers-carte.html');
  await main(p).locator('svg title').first().waitFor({ state: 'attached' });
  const titres = await main(p).locator('svg title').allTextContents();
  ok(titres.filter((x) => /fictif/.test(x)).length >= 10, 'Carte : bases et rovers fictifs marqués dans les infobulles', titres.length);
  await p.close();

  // ---- Sessions : sessions fictives marquées, « Couper » désactivé.
  p = await ouvrir(ctx, 'sessions.html');
  await main(p).locator('[data-fictif]').first().waitFor();
  const cb = await main(p).locator('.g > section:first-child tbody button').evaluateAll((l) => l.map((x) => x.disabled));
  ok(cb.length >= 1 && cb.every((x) => x), 'Sessions : « Couper » désactivé pour les sessions fictives', cb.length);
  await p.close();

  // ---- Page qui ne montre pas le mode (modération des bases) : aucune base fictive.
  p = await ouvrir(ctx, 'bases-moderation.html');
  await p.waitForTimeout(500);
  ok(!/DEMO\d\d/.test(await main(p).innerText()), 'Modération des bases : aucune base fictive');
  ok(await bandeau(p).count() === 1, 'Modération des bases : bandeau présent');
  await p.close();

  // ---- Statistiques : la page s'ouvre sans erreur avec les chiffres fictifs.
  p = await ouvrir(ctx, 'statistiques.html');
  ok(await bandeau(p).count() === 1, 'Statistiques : bandeau présent');
  {
    // Sur 7 et 30 jours, les pages se recoupent : mêmes rovers et mêmes heures d'une carte à l'autre.
    const pics = await api(ctx, 'GET', '/api/v1/stats/network/peaks?days=7'), dis = await api(ctx, 'GET', '/api/v1/stats/rovers/distinct?days=30');
    const ses = (await api(ctx, 'GET', '/api/v1/rovers/stats?days=30')).j;
    ok(pics.j.demo === true && pics.j.peaks.length === 7 && pics.j.peaks.every((x) => x.rovers_max > 0), 'statistiques fictives : un pic pour chacun des 7 jours', JSON.stringify(pics.j).slice(0, 300));
    ok(dis.j.demo === true && dis.j.served_hours > 0 && dis.j.served_hours === ses.hours && dis.j.distinct_rovers === ses.distinct_ips, 'statistiques fictives : heures servies = heures de connexion, mêmes rovers', JSON.stringify(dis.j));
    await main(p).getByRole('link', { name: '30 jours' }).click();
    await p.waitForFunction(() => /Heures de corrections servies\s+[\d\s\u202f\u00a0]+\s*h/.test(document.querySelector('[data-lang]:not([hidden]) main').innerText), null, { timeout: 15000 }).catch(() => {});
    const t30 = await main(p).innerText();
    ok(!/donnée inconnue|inconnu/i.test(t30.slice(0, t30.indexOf('Trafic'))), 'Statistiques : ni rovers, ni heures, ni courbe « inconnus » en démonstration', t30.slice(0, 700));
  }
  await p.close();

  // ---- Rien de fictif dehors : sourcetable, fichiers du caster, export CSV des rovers.
  r = await api(ctx, 'POST', '/api/v1/caster/reload');
  // Les fichiers sont écrits d'abord ; le caster, absent de cet essai, ne répond pas ensuite (502).
  ok(r.s === 200 || r.s === 502, 'fichiers du caster réécrits (' + r.s + ')');
  for (const f of ['sourcetable.dat', 'source.auth']) {
    const chemin = path.join(a.caster, f);
    ok(fs.existsSync(chemin), f + ' écrit par le hub');
    const contenu = fs.readFileSync(chemin, 'utf8');
    ok(!/DEMO|fictiv|Démo/i.test(contenu), f + ' : rien de fictif (' + contenu.length + ' octets)');
  }
  const csv = await ctx.request.get(HUB + '/api/v1/rovers/export.csv');
  ok(!/Démo|90000000000000\d\d/.test(await csv.text()), 'export CSV des rovers : rien de fictif (' + csv.status() + ')');

  // ---- Réseau › VBS : VBS fictif.
  await vbsFictif();

  // Une page d’exploitation restée ouverte ne doit plus enregistrer en démonstration.
  for (const [methode, chemin, data] of [
    ['PUT', 'settings', { enabled: true }],
    ['PUT', 'zones/settings', { enabled: false, zones: [] }],
    ['POST', 'probes', { name: 'temoin', lat: 45, lon: 2 }],
    ['PATCH', 'probes/1', { enabled: false }],
    ['DELETE', 'probes/1'],
    ['PUT', 'coordinates', { sources: {} }],
    ['DELETE', 'coordinates/ESSAI'],
    ['POST', 'reload'],
    ['POST', 'coverage/refresh']
  ]) {
    const rep = await ctx.request.fetch(HUB + '/api/v1/vbs/' + chemin, {
      method: methode, data, headers: { 'X-Vigie-VBS': 'exploitation' }
    });
    ok(rep.status() === 409, 'démonstration, écriture Vigie refusée pour ' + methode + ' ' + chemin, rep.status());
  }
  // ---- Réseau › Calculs GNSS : SSR, Ginan et PPP fictifs.
  await calculsFictifs();

  // ---- Système › Données : le réglage, allumé par défaut.
  p = await ouvrir(ctx, 'systeme-donnees.html');
  await main(p).locator('text=Montrer des bases et des rovers fictifs').waitFor();
  t = await main(p).innerText();
  ok(/Allumé par défaut/.test(t), 'Système › Données : réglage « Mode démonstration », allumé par défaut');
  await p.close();

  // ---- Lecteur : bandeau sans bouton.
  r = await api(ctx, 'POST', '/api/v1/users', { username: 'essai-demo-lecteur', password: 'MotDePasseLecteurFactice-07', role: 'viewer' });
  ok(r.s === 200, 'compte lecteur créé (' + r.s + ')');
  const ctxL = await contexte();
  ok((await ctxL.request.post(HUB + '/api/v1/auth/login', { data: { username: 'essai-demo-lecteur', password: 'MotDePasseLecteurFactice-07' } })).ok(), 'connexion du lecteur');
  p = await ouvrir(ctxL, 'rovers.html');
  await bandeau(p).waitFor();
  ok(await bandeau(p).locator('button').count() === 0, 'Lecteur : bandeau sans « Éteindre »');
  ok((await api(ctxL, 'PUT', '/api/v1/demo/settings', { enabled: false })).s === 403, 'Lecteur : éteindre refusé par le hub (403)');
  await p.close();
  p = await ouvrir(ctxL, 'accueil.html');
  await bandeau(p).waitFor();
  ok(await vis(p).locator('[data-premiere-base]').count() === 0, 'lecteur : aucune création de base proposée');
  await p.close();
  await ctxL.close();

  // ---- « Éteindre » (administrateur) : le mode s'éteint, les objets fictifs disparaissent.
  p = await ouvrir(ctx, 'bases.html');
  await bandeau(p).waitFor();
  await bandeau(p).locator('button[data-demo-eteindre]').click();
  await p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) [data-demo-bandeau]'), null, { timeout: 15000 });
  await p.waitForFunction(() => !/DEMO05/.test(document.querySelector('[data-lang]:not([hidden]) main').innerText), null, { timeout: 15000 });
  ok(true, 'Éteindre : bandeau et bases fictives disparus');
  await vbsSansDemo('mode éteint');
  await calculsSansDemo('mode éteint');
  r = await api(ctx, 'GET', '/api/v1/demo/settings');
  ok(r.j.enabled === false && r.j.active === false && r.j.reason === 'reglage_eteint' && r.j.origin === 'reglage', 'Éteindre : réglage enregistré, mode coupé', JSON.stringify(r.j));
  r = await api(ctx, 'GET', '/api/v1/rovers');
  ok(Array.isArray(r.j) && r.j.length === 0, 'Éteindre : plus aucun rover fictif dans l\'API');
  await p.close();
  // Rallumé par l'API (administrateur) : il revient.
  r = await api(ctx, 'PUT', '/api/v1/demo/settings', { enabled: true });
  ok(r.s === 200 && r.j.active === true, 'rallumé par l\'API : mode de nouveau actif');

  // ---- Une vraie base : le mode disparaît tout seul, le réglage reste allumé.
  r = await api(ctx, 'POST', '/api/v1/bases', { mountpoint: 'VRAIE1', origin: 'local', identifier: 'Vraie base d\'essai' });
  ok(r.s === 200, 'vraie base créée par l\'API (' + r.s + ')');
  r = await api(ctx, 'GET', '/api/v1/demo/settings');
  ok(r.j.enabled === true && r.j.active === false && r.j.reason === 'vraie_base', 'vraie base : mode éteint tout seul, réglage inchangé', JSON.stringify(r.j));
  p = await ouvrir(ctx, 'bases.html');
  await main(p).locator('text=VRAIE1').first().waitFor();
  t = await main(p).innerText();
  ok(!/DEMO\d\d/.test(t) && await bandeau(p).count() === 0 && await main(p).locator('[data-fictif]').count() === 0, 'vraie base : ni bandeau ni base fictive dans Bases');
  await p.close();
  p = await ouvrir(ctx, 'rovers.html');
  ok(!/Démo/.test(await main(p).innerText()), 'vraie base : aucun rover fictif dans Rovers');
  await p.close();
  r = await api(ctx, 'GET', '/api/v1/overview');
  ok(r.s === 200 && !r.j.demo && (r.j.bases || {}).local === 1, 'vraie base : vue d\'ensemble sans objet fictif', JSON.stringify(r.j.bases));
  await vbsSansDemo('vraie base');
  await calculsSansDemo('vraie base');

  ok(violations.length === 0, 'aucune violation de la politique de sécurité ni erreur de script', violations.join('\n'));
  await nav.close();
  console.log('test-hub-vigie-demo : ' + n + ' vérifications, 0 échec');
})().catch((e) => { console.error('ÉCHEC ' + (e && e.message ? e.message : e)); process.exit(1); });
