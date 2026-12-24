// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Alertes › Seuils et escalade » de l'interface Vigie (/vigie/alertes-seuils.html), dans Chromium,
// contre un FAUX hub sur 127.0.0.1 : les fichiers de la page sont les vrais, les réponses de l'API sont
// fabriquées ici avec la forme des vraies routes. La liste des seuils vient des sources du hub
// (src/alertes_seuils.c), pour qu'un seuil ajouté sans texte dans la page fasse échouer l'essai.
// Aucune requête ne sort de 127.0.0.1 : toute autre adresse est coupée et comptée comme une faute.
// Usage : node scripts/test-hub-vigie-alertes-seuils.cjs [dossier vigie] [dossier build/gen/vigie] [--captures DOSSIER]
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const faux = require('./vigie-bases-faux-hub.cjs');

const libres = process.argv.slice(2).filter((a, i, v) => !a.startsWith('--') && !(i > 0 && v[i - 1] === '--captures'));
const iCap = process.argv.indexOf('--captures');
const CAPTURES = iCap > 0 ? path.resolve(process.argv[iCap + 1]) : null;
const DIR = path.resolve(libres[0] || 'c/rtkc-hub/vigie');
const GEN = path.resolve(libres[1] || 'c/rtkc-hub/build/gen/vigie');
const TABLE = fs.readFileSync(path.resolve(DIR, '..', 'src', 'alertes_seuils.c'), 'utf8');
const ESC = '/api/v1/alert-escalation';

let n = 0;
function ok(cond, quoi) { n++; assert.ok(cond, quoi); console.log('ok    ' + quoi); }
function eq(obtenu, attendu, quoi) { n++; assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »'); console.log('ok    ' + quoi); }

// {"groupe", "id", "VARIABLE", "unité", origine, borné, min, max},
const SEUILS = Array.from(TABLE.matchAll(/\{"(\w+)", "(\w+)", "(\w*)", "([^"]*)", ([0-9.]+), (?:true|false), /g))
  .map((m) => ({ group: m[1], id: m[2], variable: m[3] || null, unit: m[4], default: Number(m[5]), value: Number(m[5]), state: m[3] ? 'default' : 'fixed' }));

function hubNeuf(role) {
  const h = {
    role: role || 'admin', seuils: JSON.parse(JSON.stringify(SEUILS)), panne: {}, ecritures: [], lectures: [], sorties: [],
    esc: { enabled: false, delay_min: 30, critical_only: true, email: '', webhook: '' }, smtp: true, illisible: false, recents: [],
    watch: { enabled: true, move_warn_m: 0.03, move_crit_m: 0.1, sustain_min: 30, correct_after_h: 24, auto_degrade: false, auto_quarantine: false },
    ppp: { offset_warn_m: 0.1 }, muette: { current: 60, source: 'env' },
  };
  const lecture = () => Object.assign({ enabled: h.esc.enabled, default_enabled: false, delay_min: h.esc.delay_min, default_delay_min: 30, min_delay_min: 5, max_delay_min: 1440,
    critical_only: h.esc.critical_only, email_set: !!h.esc.email, webhook_set: !!h.esc.webhook, mail_ready: h.smtp, setting_unreadable: h.illisible, recent: h.recents },
  h.role === 'admin' ? { email: h.esc.email, webhook: h.esc.webhook } : {});
  h.repondre = (methode, p, corps) => {
    if (h.panne[p]) return { status: 500, json: { error: 'panne', code: 'internal' } };
    if (methode === 'GET') {
      h.lectures.push(p);
      switch (p) {
        case '/api/v1/me': return { json: { id: 1, username: 'essai', role: h.role, auth: 'session' } };
        case '/api/v1/branding/name': return { json: { name: 'Hub d\'essai' } };
        case '/api/v1/branding': return { json: { tagline: '' } };
        case '/api/v1/demo/settings': return { json: { enabled: false, active: false } };
        case '/api/v1/overview': return { json: { bases: {}, alerts_open: {}, alerts_unacked: {} } };
        case '/api/v1/alert-thresholds': return { json: { items: h.seuils } };
        case ESC: return { json: lecture() };
        case '/api/v1/watch': return { json: { config: h.watch, counts: {} } };
        case '/api/v1/ppp': return { json: { settings: h.ppp } };
        case '/api/v1/caster/settings': return { json: { settings: [Object.assign({ key: 'silent_source_s' }, h.muette)] } };
        default: return { status: 404, json: { error: 'route inconnue', code: 'not_found' } };
      }
    }
    h.ecritures.push([methode, p, corps]);
    if (methode === 'PUT' && p === ESC && h.role === 'admin') {
      if (/refus/.test(corps.webhook)) return { status: 400, json: { error: 'escalade des alertes : webhook invalide', code: 'bad_request' } };
      Object.assign(h.esc, corps); h.illisible = false; return { json: lecture() };
    }
    if (methode === 'PATCH' && p === '/api/v1/watch' && h.role !== 'viewer') { Object.assign(h.watch, corps); return { json: { config: h.watch } }; }
    if (methode === 'PATCH' && p === '/api/v1/ppp' && h.role !== 'viewer') { h.ppp.offset_warn_m = corps.ppp_offset_warn_m; return { json: { settings: h.ppp } }; }
    return { status: 403, json: { error: 'interdit', code: 'forbidden' } };
  };
  return h;
}

(async () => {
  assert.ok(fs.existsSync(path.join(GEN, 'pages.js')), 'liste des pages absente : make build/gen/vigie/pages.js');
  eq(SEUILS.length, 29, 'les 29 seuils de src/alertes_seuils.c sont lus');
  const srv = await faux.demarrer(DIR, GEN);
  const nav = await chromium.launch(process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {});
  const erreurs = [];
  async function ouvrir(h, o) {
    o = o || {};
    const ctx = await nav.newContext({ locale: 'fr-FR', viewport: { width: o.largeur || 1440, height: o.hauteur || 900 }, deviceScaleFactor: o.dpr || 1, serviceWorkers: 'block' });
    await ctx.addInitScript((c) => {
      localStorage.setItem('rtkc.theme', c.theme || 'dark'); localStorage.setItem('rtkc.daltonien', '0'); localStorage.setItem('rtkc.lang', c.langue || 'fr'); localStorage.setItem('rtkc.animations', 'off');
    }, { theme: o.theme, langue: o.langue });
    await ctx.route('**/*', async (r) => {
      const req = r.request(), url = new URL(req.url()), p = url.pathname;
      if (url.origin !== srv.url) { h.sorties.push(req.method() + ' ' + req.url()); return r.abort(); }
      if (p.startsWith('/vigie/') || p === '/geo/monde.json') return r.continue();
      const rep = h.repondre(req.method(), p, req.postData() ? JSON.parse(req.postData()) : null);
      return r.fulfill({ status: rep.status || 200, json: rep.json });
    });
    const page = await ctx.newPage();
    page.setDefaultTimeout(8000);
    page.on('pageerror', (e) => erreurs.push(e.message));
    page.on('console', (m) => { if (m.type() === 'error' && !/Failed to load resource/.test(m.text())) erreurs.push('console : ' + m.text()); });
    await page.goto(srv.url + '/vigie/' + (o.page || 'alertes-seuils.html'));
    const bloc = page.locator('[data-lang]:not([hidden])');
    await bloc.locator('main section.p').first().waitFor();
    return { page, bloc, inter: bloc.locator('#escalade .interrupteur'), msg: bloc.locator('main [data-msg]'),
      enr: (c) => bloc.locator('[data-enr="' + c + '"]'),
      texte: async (sel) => (await bloc.locator(sel || 'main').innerText()).replace(/\s+/g, ' '), fermer: () => ctx.close() };
  }
  const attendre = async (h, nb) => { for (let i = 0; i < 200 && h.ecritures.length < nb; i++) await new Promise((f) => setTimeout(f, 25)); };

  try {
    { // 1. hub neuf
      const h = hubNeuf(), s = await ouvrir(h);
      eq([await s.inter.getAttribute('role'), await s.inter.getAttribute('aria-checked'), await s.inter.getAttribute('aria-label')], ['switch', 'false', 'Prévenir une deuxième personne : coupé'], 'hub neuf : l\'escalade est coupée');
      const gris = await s.inter.evaluate((e) => getComputedStyle(e).backgroundColor);
      const vus = await s.bloc.locator('[data-seuil]').evaluateAll((es) => es.map((e) => e.getAttribute('data-seuil')));
      eq(vus.slice().sort(), SEUILS.map((x) => x.group + '.' + x.id).sort(), 'chaque seuil de la table du hub est montré une fois');
      for (const x of vus) ok(!(await s.texte('[data-seuil="' + x + '"]')).includes(x), 'seuil ' + x + ' : nommé en français');
      ok(/Base muette après.*ALERT_SILENT_AFTER_S.*valeur d’origine.*60 s/.test(await s.texte('[data-seuil="flux.silent_after_s"]')), 'variable, état et valeur d\'un seuil réglé dans .env');
      ok(/Trames rejetées.*valeur fixe.*1 %/.test(await s.texte('[data-seuil="flux.crc_ratio_warn"]')), 'une valeur fixe est dite fixe, en pour cent');
      eq(await s.bloc.locator('main input').evaluateAll((es) => es.map((e) => [e.id, e.value])), [['as-delai', '30'], ['as-courriel', ''], ['as-webhook', ''],
        ['as-move_warn_m', '0.03'], ['as-move_crit_m', '0.1'], ['as-sustain_min', '30'], ['as-ppp', '0.1']], 'seuils réglables : valeurs du hub');
      ok(!/Position corrigée/.test(await s.texte()), 'la correction automatique n\'est pas un seuil d\'alerte : absente de la page');
      const entier = await s.texte();
      ok(/Les principaux seuils/.test(entier) && !/Tout ce qui décide|tous les seuils/i.test(entier), 'la page ne prétend pas tout montrer');
      ok(/Pas montrés ici : .*muette 30 min.*OSNMA.*météo/.test(await s.texte('#serveur')), 'et dit ce qui n\'y est pas');
      ok(/Caster injoignable après.*valeur fixe.*2 échecs/.test(await s.texte('[data-seuil="serveur.caster_failures"]')), 'caster injoignable : 2 échecs de suite');
      const copie = await s.texte('[data-seuil="serveur.offsite_backup_h"]');
      ok(/valeur d’origine, se règle dans la sauvegarde.*72 h/.test(copie) && !/fixe/.test(copie), 'copie hors machine : pas dite fixe, elle se règle ailleurs');
      ok(/Webhook.*Adresse https/.test(await s.texte('#escalade')), 'webhook : adresse https demandée');
      ok(!(await s.texte('#flux')).includes('Source muette (page Caster)'), '« Source muette » pas réglée : pas montrée');
      ok(/Verdana/.test(await s.bloc.locator('#escalade .rgx').evaluate((e) => getComputedStyle(e).fontFamily)), 'texte en Verdana');
      eq(h.ecritures, [], 'ouvrir la page n\'écrit rien');

      // 2. allumer sans destinataire : refusé sur place ; puis allumer, régler, couper.
      await s.inter.click();
      await s.msg.waitFor();
      ok(/Donnez d’abord un courriel ou un webhook/.test(await s.msg.innerText()), 'allumer sans destinataire : la page le demande');
      eq(await s.page.evaluate(() => document.activeElement.id), 'as-courriel', 'le champ à remplir prend le focus');
      eq(h.ecritures, [], 'et rien n\'est envoyé');
      await s.bloc.locator('#as-courriel').fill('astreinte@exemple.invalid');
      await s.bloc.locator('#as-delai').fill('4');
      await s.inter.click();
      ok(/entier de 5 à 1440 minutes/.test(await s.msg.innerText()), 'délai hors bornes refusé sur place');
      eq(h.ecritures, [], 'et rien n\'est envoyé');
      await s.bloc.locator('#as-delai').fill('45');
      await s.inter.click();
      await s.bloc.locator('#escalade .interrupteur[data-on="true"]').waitFor();
      eq(h.ecritures, [['PUT', ESC, { enabled: true, delay_min: 45, critical_only: true, email: 'astreinte@exemple.invalid', webhook: '' }]], 'allumer envoie le réglage entier');
      ok(/Escalade activée/.test(await s.msg.innerText()), 'message « Escalade activée. »');
      ok(await s.inter.evaluate((e) => getComputedStyle(e).backgroundColor) !== gris, 'l\'interrupteur allumé change de couleur');
      await s.bloc.locator('#as-webhook').fill('https://refus.invalid/x');
      await s.bloc.locator('#as-quelles').selectOption('toutes');
      await s.enr('escalade').click();
      await attendre(h, 2);
      await s.bloc.locator('main [data-msg] [role="alert"]').waitFor();
      ok(/Refusé par le hub : escalade des alertes : webhook invalide/.test(await s.msg.innerText()), 'refus du hub montré tel quel');
      eq([await s.bloc.locator('#as-webhook').inputValue(), await s.bloc.locator('#as-quelles').inputValue()], ['https://refus.invalid/x', 'toutes'], 'après un refus, la saisie est gardée');
      // Couper marche malgré la saisie refusée, et renvoie ce que le hub garde.
      await s.inter.click();
      await s.bloc.locator('#escalade .interrupteur[data-on="false"]').waitFor();
      eq(h.ecritures[2], ['PUT', ESC, { enabled: false, delay_min: 45, critical_only: true, email: 'astreinte@exemple.invalid', webhook: '' }], 'couper marche même avec une saisie refusée en cours');

      // 3. surveillance : seulement les champs changés, bornes, quarantaine > avertissement.
      await s.enr('surveillance').click();
      ok(/Rien à enregistrer/.test(await s.msg.innerText()), 'surveillance : rien de changé, rien d\'envoyé');
      await s.bloc.locator('#as-move_warn_m').fill('0.2');
      await s.enr('surveillance').click();
      ok(/doit dépasser le seuil d’avertissement/.test(await s.msg.innerText()), 'surveillance : quarantaine sous l\'avertissement refusée');
      await s.bloc.locator('#as-sustain_min').fill('2000');
      await s.enr('surveillance').click();
      ok(/Persistance \(min\) : de 1 à 1 440/.test(await s.msg.innerText()), 'surveillance : hors bornes refusé');
      eq(h.ecritures.length, 3, 'surveillance : aucun envoi refusé sur place');
      await s.bloc.locator('#as-move_warn_m').fill('0.05');
      await s.bloc.locator('#as-sustain_min').fill('60');
      await s.enr('surveillance').click();
      await attendre(h, 4);
      eq(h.ecritures[3], ['PATCH', '/api/v1/watch', { move_warn_m: 0.05, sustain_min: 60 }], 'surveillance : seuls les seuils changés partent, jamais les actions automatiques');
      // 4. PPP
      await s.bloc.locator('#as-ppp').fill('11');
      await s.enr('ppp').click();
      ok(/de 0,001 à 10/.test(await s.msg.innerText()), 'PPP : hors bornes refusé');
      await s.bloc.locator('#as-ppp').fill('0.15');
      await s.enr('ppp').click();
      await attendre(h, 5);
      eq(h.ecritures.slice(4), [['PATCH', '/api/v1/ppp', { ppp_offset_warn_m: 0.15 }]], 'PPP : seul l\'écart part');
      eq(h.sorties, [], 'aucune requête vers l\'extérieur');
      await s.fermer();
    }
    { // 5. états particuliers
      const h = hubNeuf();
      Object.assign(h.seuils.find((x) => x.id === 'min_sats'), { value: 200, state: 'clamped' });
      Object.assign(h.seuils.find((x) => x.id === 'raise_after'), { value: null, state: 'unreadable' });
      Object.assign(h.seuils.find((x) => x.id === 'silent_after_s'), { value: 120, state: 'set' });
      h.muette = { current: 30, source: 'setting' }; h.watch.enabled = false; h.smtp = false; h.illisible = true;
      h.recents = [{ alert_id: 42, at: '2026-12-01T10:00:00Z', email: false, webhook: true }]; h.esc.email = 'a@exemple.invalid';
      const s = await ouvrir(h);
      ok(/hors bornes, ramené à la borne · origine 8.*200/.test(await s.texte('[data-seuil="controle.min_sats"]')), 'variable hors bornes : valeur en vigueur et origine');
      ok(/illisible.*—/.test(await s.texte('[data-seuil="controle.raise_after"]')), 'variable illisible : dite illisible, aucune valeur inventée');
      ok(/réglé · origine 60 s.*120 s/.test(await s.texte('[data-seuil="flux.silent_after_s"]')), 'variable réglée : valeur et origine');
      ok(/Source muette \(page Caster\) 30 s/.test(await s.texte('#flux')), '« Source muette » réglée page Caster : montrée');
      const e = await s.texte('#escalade');
      ok(/illisible : l’escalade est coupée/.test(e) && /aucun courriel ne partira/.test(e) && /alerte n° 42 webhook/.test(e), 'escalade : réglage illisible, serveur de courriel absent, dernière alerte signalée');
      ok(/surveillance automatique est coupée/.test(await s.texte('#surveillance')), 'surveillance coupée : dite');
      await s.fermer();
      h.panne['/api/v1/alert-thresholds'] = 1; h.panne[ESC] = 1;
      const p = await ouvrir(h);
      eq(await p.bloc.locator('[data-seuil]').count(), 0, 'seuils illisibles : aucune valeur montrée');
      ok(/Donnée inconnue/.test(await p.texte('#escalade')) && await p.bloc.locator('#as-ppp').count() === 1, 'panne d\'une lecture : dite, le reste de la page marche');
      await p.fermer();
    }
    for (const role of ['operator', 'viewer']) { // 6. droits
      const h = hubNeuf(role); h.esc.email = 'secret@exemple.invalid';
      const s = await ouvrir(h);
      eq([await s.inter.getAttribute('role'), await s.bloc.locator('#as-courriel').count(), await s.bloc.locator('#as-ppp').count(), await s.bloc.locator('#as-move_warn_m').count()],
        role === 'operator' ? ['img', 0, 1, 1] : ['img', 0, 0, 0], role + ' : escalade en lecture, seuils selon les droits');
      const t = await s.texte();
      ok(/réservé à l’administrateur/.test(t) && !/secret@/.test(t), role + ' : aucune adresse montrée');
      await s.fermer();
    }
    { // 7. menu, Index, raccourci, deux clics
      const s = await ouvrir(hubNeuf(), { page: 'alertes.html' });
      const sous = await s.bloc.locator('.subs a').evaluateAll((as) => as.map((a) => [a.getAttribute('href'), a.textContent.trim()]));
      ok(sous.some((l) => l[0] === 'alertes-seuils.html' && l[1] === 'Seuils et escalade'), 'menu Alertes : « Seuils et escalade » (deux clics)');
      await s.bloc.locator('button.fonctions').click();
      await s.bloc.locator('dialog.index-fonctions a[href="alertes-seuils.html#escalade"]').click();
      await s.page.waitForFunction(() => document.activeElement && document.activeElement.id === 'escalade');
      ok(true, 'Index : le raccourci mène à la carte de l\'escalade, qui prend le focus');
      await s.fermer();
      const o = await ouvrir(hubNeuf('owner'), { page: 'alertes.html' });
      await o.bloc.locator('button.fonctions').click();
      eq(await o.bloc.locator('a[href^="alertes-seuils.html"]').count(), 0, 'propriétaire de base : la page n\'est proposée nulle part');
      await o.fermer();
    }
    { // 8. anglais
      const s = await ouvrir(hubNeuf(), { langue: 'en' });
      eq(await s.inter.getAttribute('aria-label'), 'Warn a second person: off', 'anglais : interrupteur');
      ok(!/[«»]|seuil|alerte |undefined|jours/i.test(await s.texte()), 'anglais : aucun texte français ni « undefined »');
      for (const x of SEUILS) ok(!(await s.texte('[data-seuil="' + x.group + '.' + x.id + '"]')).includes(x.group + '.' + x.id), 'anglais : ' + x.group + '.' + x.id + ' nommé');
      await s.fermer();
    }
    { // 9. téléphone : rien ne dépasse
      const s = await ouvrir(hubNeuf(), { largeur: 390, hauteur: 844 });
      ok(await s.page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth), 'téléphone (390 px) : pas de défilement en travers');
      await s.fermer();
    }
    if (CAPTURES) {
      fs.mkdirSync(CAPTURES, { recursive: true });
      for (const largeur of [1440, 390]) {
        const h = hubNeuf(); Object.assign(h.esc, { enabled: true, email: 'astreinte@exemple.invalid' });
        const s = await ouvrir(h, { largeur, theme: largeur === 390 ? 'light' : 'dark' });
        await s.page.waitForTimeout(500);
        await s.page.screenshot({ path: path.join(CAPTURES, 'seuils-' + largeur + '.png'), fullPage: true });
        await s.fermer();
      }
    }
    eq(erreurs, [], 'aucune erreur dans la page');
  } finally {
    await nav.close();
    await srv.fermer();
  }
  console.log('test-hub-vigie-alertes-seuils : ' + n + ' contrôles, tout est bon');
})().catch((e) => { console.error('ÉCHEC ' + e.message); process.exit(1); });
