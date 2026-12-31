// SPDX-License-Identifier: AGPL-3.0-or-later
// Ce que Vigie affiche quand une donnée manque ou cloche, en français et en anglais, vraies données et
// mode démonstration : « Rien à surveiller » seulement quand c'est vrai, étiquette lisible sur le fond de
// carte, pic de la veille dit « hier », pas de « 0 h » servie quand des données sont sorties, colonne
// « Distance » entière, et pas d'« Aucune base » sous un en-tête qui en compte douze.
//   node scripts/test-vigie-affichages-vrais.cjs [vigie] [build/gen/vigie]
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
essai(async ({ page, bloc, api, ouvrir }) => {
  const H = 3600000, maintenant = Date.UTC(2026, 11, 22, 12, 0), il = (ms) => new Date(maintenant - ms).toISOString();
  await page.routeWebSocket('**/*', () => {});
  await page.clock.setFixedTime(maintenant);
  await page.addInitScript(() => localStorage.setItem('rtkc.animations', 'off'));
  const net = (s) => s.replace(/\s+/g, ' ');
  const texte = async (l) => net(await l.innerText());
  const section = (titre) => bloc.locator('main section', { has: page.getByRole('heading', { name: titre, exact: true }) });

  const base = (mp, lat, lon) => ({ mountpoint: mp, identifier: 'Essai', state: 'active', lat, lon, country: mp[0] === 'E' ? 'ESP' : 'FRA', clients_now: 1 });
  api['/api/v1/bases'] = { items: [base('FR1', 47.2, 2.5), base('FR2', 45.8, 4.8), base('ES1', 40.4, -3.7)] };
  const live = (muettes) => ({ caster_up: true, bases_total: 3, bases_live: 3 - muettes, bases_silent: muettes,
    items: ['FR1', 'FR2', 'ES1'].map((mountpoint, i) => ({ mountpoint, live: i >= muettes, silent_s: i < muettes ? 900 : null, last_seen_at: il(5000) })) });
  const bilan = (alertes) => ({ bases: { own: 12 }, bases_by_state: { active: 3 }, sessions_open: { client: 3 }, alerts_open: alertes, alerts_unacked: {} });
  api['/api/v1/alerts'] = [];

  for (const lg of ['fr', 'en']) {
    const en = lg === 'en';
    await page.addInitScript((l) => localStorage.setItem('rtkc.lang', l), lg);
    await page.setViewportSize({ width: 1440, height: 900 });

    // ---- Accueil : pastille d'état
    const pic = (ms) => ({ at: il(ms), clients: 20 });
    const VERT = en ? 'Nothing to watch' : 'Rien à surveiller', INCONNU = en ? 'Unknown state' : 'État inconnu';
    const points = (n) => (en ? n + (n > 1 ? ' things to watch' : ' thing to watch') : n + (n > 1 ? ' points à surveiller' : ' point à surveiller'));
    const cas = [['tout va bien', live(0), bilan({}), VERT, '--ok'], ['toutes muettes', live(3), bilan({}), points(3), '--warn'],
      ['aucune base', { caster_up: true, bases_total: 0, bases_live: 0, bases_silent: 0, items: [] }, bilan({}), en ? 'No base linked' : 'Aucune base reliée', '--mut'], ['une base muette sans alerte', live(1), bilan({}), points(1), '--warn'],
      ['deux bases muettes sans alerte', live(2), bilan({}), points(2), '--warn'], ['alertes ouvertes', live(1), bilan({ warning: 1, critical: 2 }), points(3), '--err'],
      ['caster qui ne répond pas', { caster_up: false, bases_total: 3, bases_live: null, bases_silent: null, items: [] }, bilan({}), INCONNU, '--mut'],
      ['alertes illisibles', live(0), (r) => r.fulfill({ status: 500, json: { error: 'panne' } }), INCONNU, '--mut']];
    api['/api/v1/stats/network/concurrent'] = { step_min: 1, clients_by_minute: [pic(23 * H), pic(0)], peak: pic(23 * H), peak_today: pic(2 * H) };
    for (const [quoi, l, b, attendu, couleur] of cas) {
      api['/api/v1/bases-live'] = l;
      api['/api/v1/overview'] = b;
      await ouvrir('accueil.html');
      const bandeau = bloc.locator('main section').first(), puce = bandeau.locator('span').first();
      assert.equal(net(await puce.innerText()).trim(), attendu, `${lg}, accueil, ${quoi}`);
      assert((await puce.getAttribute('style')).includes(couleur), `${lg}, accueil, ${quoi} : couleur ${couleur}`);
      assert((await bandeau.getAttribute('style')).includes(couleur), `${lg}, accueil, ${quoi} : bordure ${couleur}`);
      if (l.bases_live) {
        // L'accord suit les bases qui diffusent, pas le total : jamais « 1 bases sur 3 ».
        const une = l.bases_live === 1;
        assert((await texte(bandeau)).includes(en ? `${l.bases_live} ${une ? 'base' : 'bases'} out of 3.` : `${l.bases_live} ${une ? 'base' : 'bases'} sur 3.`), `${lg}, accueil, ${quoi} : accord`);
      }
    }

    // Hub sans nom de réseau : la pastille du nombre de bases commence là où commence la ligne.
    const nomme = api['/api/v1/branding/name'];
    api['/api/v1/branding/name'] = { name: '' };
    await ouvrir('accueil.html');
    const bords = await bloc.locator('.top .code').evaluate((e) => [e.getBoundingClientRect().left, e.parentElement.getBoundingClientRect().left, e.offsetWidth]);
    assert(bords[2] > 0 && Math.abs(bords[0] - bords[1]) < 1, `${lg}, hub sans nom : pastille à ${bords[0]} px, ligne à ${bords[1]} px`);
    api['/api/v1/branding/name'] = nomme;

    // Bases muettes que le hub n'attend pas (il n'en fait pas d'alerte non plus) : dites à part, pas à surveiller.
    const bandeau = bloc.locator('main section').first(), puce = async () => net(await bandeau.locator('span').first().innerText()).trim();
    const toutes = api['/api/v1/bases'];
    api['/api/v1/overview'] = bilan({});
    for (const [quoi, ecart] of [['en quarantaine', { state: 'quarantine' }], ['en validation', { state: 'validation' }], ['relayée', { origin: 'proxy' }]]) {
      api['/api/v1/bases'] = { items: toutes.items.map((x, i) => (i ? x : { ...x, ...ecart })) };
      api['/api/v1/bases-live'] = live(1);
      await ouvrir('accueil.html');
      assert.equal(await puce(), VERT, `${lg}, accueil, base muette ${quoi}`);
      assert((await texte(bandeau)).includes(en ? '1 silent base is not counted' : '1 base muette n’est pas comptée'), `${lg}, accueil, base muette ${quoi} : dite à part`);
      assert(!(await bandeau.getByRole('button').first().getAttribute('style')).includes('background:var(--warn)'), `${lg}, accueil, base muette ${quoi} : bouton sans couleur d'alerte`);
      api['/api/v1/bases-live'] = live(2);
      await ouvrir('accueil.html');
      assert.equal(await puce(), points(1), `${lg}, accueil, base muette ${quoi} et une autre en service`);
    }
    api['/api/v1/bases'] = toutes;
    // Alerte d'une base muette et alerte d'autre chose : la base n'est comptée qu'une fois, l'autre base muette s'ajoute.
    api['/api/v1/overview'] = bilan({ critical: 1, warning: 1 });
    api['/api/v1/alerts'] = [{ id: 1, level: 'critical', source: 'base', mountpoint: 'FR1', message: 'x', opened_at: il(H) }, { id: 2, level: 'warning', source: 'hub', message: 'y', opened_at: il(H) }];
    api['/api/v1/bases-live'] = live(2);
    await ouvrir('accueil.html');
    assert.equal(await puce(), points(3), lg + ', accueil : alertes et base muette sans alerte');
    api['/api/v1/alerts'] = [];
    for (const [client, fr, anglais] of [[1, '1 session rover ouverte.', '1 open rover session.'],
      [1234, '1 234 sessions rover ouvertes.', '1 234 open rover sessions.']]) {
      api['/api/v1/overview'] = { ...bilan({}), sessions_open: { client } };
      await ouvrir('accueil.html');
      assert((await texte(bandeau)).includes(en ? anglais : fr), lg + ', accueil : sessions ouvertes ' + client);
    }
    // Vue d'ensemble refusée : le nombre de sessions rover est inconnu, pas zéro.
    api['/api/v1/overview'] = (r) => r.fulfill({ status: 500, json: { error: 'panne' } });
    await ouvrir('accueil.html');
    assert((await texte(bandeau)).includes(en ? 'The number of rover sessions is unknown.' : 'Le nombre de sessions rover est inconnu.'), lg + ', accueil : sessions inconnues ; lu : ' + await texte(bandeau));

    // ---- Accueil : heure du pic, de la veille ou du jour ; demande d'appairage de la veille
    const heure = (ms) => page.evaluate((t) => { const d = new Date(t); return String(d.getHours()).padStart(2, '0') + ':' + String(d.getMinutes()).padStart(2, '0'); }, maintenant - ms);
    api['/api/v1/bases-live'] = live(1);
    api['/api/v1/overview'] = bilan({});
    api['/api/v1/pairing'] = { requests: [{ state: 'pending', proposed: ['NOUV'], name: 'Station', created_at: il(23 * H) }] };
    await ouvrir('accueil.html');
    let t = await texte(section(en ? 'Connected rovers' : 'Rovers connectés').last());
    assert(t.includes((en ? 'Peak 20, yesterday at ' : 'Pic 20, hier à ') + await heure(23 * H)), lg + ' : pic de la veille ; lu : ' + t);
    t = await texte(bloc.locator('main section').first());
    assert(t.includes((en ? 'today\'s peak: 20 at ' : 'pic du jour : 20 à ') + await heure(2 * H)), lg + ' : pic du jour ; lu : ' + t);
    t = await texte(section(en ? 'Pending pairings' : 'Appairages en attente'));
    assert(t.includes((en ? 'received yesterday ' : 'reçue hier ') + await heure(23 * H)), lg + ' : appairage de la veille ; lu : ' + t);
    api['/api/v1/stats/network/concurrent'].peak = pic(H);
    await ouvrir('accueil.html');
    t = await texte(section(en ? 'Connected rovers' : 'Rovers connectés').last());
    assert(t.includes((en ? 'Peak 20 at ' : 'Pic 20 à ') + await heure(H)), lg + ' : pic du jour même ; lu : ' + t);

    // ---- Accueil : étiquette d'un groupe sur le fond de carte, qui écrit le nom des pays au même endroit.
    // Un cadre rayé sous la carte tient lieu de ces noms : rien ne doit en paraître entre les lettres.
    await page.evaluate(() => { VigieFond.actif = () => true; Vigie.rendre(); });
    const etiq = bloc.locator('svg[data-amas] [data-amas-etiq]').first();
    assert.equal(await etiq.textContent(), en ? 'Europe · 1 silent' : 'Europe · 1 muette');
    const b = await etiq.evaluate((e) => {
      e.scrollIntoView({ block: 'center' });
      const svg = e.ownerSVGElement;
      svg.querySelector('rect').style.fill = 'none';
      const m = e.getScreenCTM(), g = e.getBBox(), p = new DOMPoint(g.x, g.y).matrixTransform(m), q = new DOMPoint(g.x + g.width, g.y + g.height).matrixTransform(m);
      return { x: Math.ceil(p.x), y: Math.ceil(p.y) + 1, width: Math.floor(q.x - p.x) - 3, height: Math.floor(q.y - p.y) - 3 };
    });
    const sur = async (couleur) => {
      await etiq.evaluate((e, c) => { e.ownerSVGElement.parentNode.style.background = c; }, couleur);
      return page.screenshot({ clip: b, animations: 'disabled' });
    };
    assert((await sur('#ff0000')).equals(await sur('#0000ff')), lg + ' : le fond ne traverse pas l’étiquette');

    // ---- Statistiques : des données sont sorties, mais ni session, ni rover, ni pic enregistrés
    api['/api/v1/stats/retention'] = { days: 30 };
    const trafic = (tx) => ({ traffic: [{ hour: il(2 * H), tx_bytes: tx, rx_bytes: 5e6 }], sessions: [] });
    const distincts = (h, s, n) => ({ enabled: true, distinct_rovers: n, served_hours: h, sessions: s });
    api['/api/v1/stats/network/peaks'] = { peaks: [] };
    const chiffre = (nom) => bloc.locator('main section').first().locator('div', { has: page.locator('span', { hasText: new RegExp('^' + nom + '$') }) }).last();
    const [HEURES, ROVERS] = en ? ['Hours of corrections served', 'Distinct rovers'] : ['Heures de corrections servies', 'Rovers différents'];
    const lireStats = async (tx, d) => {
      api['/api/v1/stats/network'] = trafic(tx);
      api['/api/v1/stats/rovers/distinct'] = d;
      await ouvrir('statistiques.html');
      return [(await texte(chiffre(HEURES))).replace(HEURES, '').trim(), (await texte(chiffre(ROVERS))).replace(ROVERS, '').trim(), await texte(section('Rovers'))];
    };
    const jours = en ? '30 days' : '30 jours', nd = en ? '— data unknown' : '— donnée inconnue';
    let [h, r, c] = await lireStats(4e8, distincts(0, 0, 0));
    assert.deepEqual([h, r], [nd, nd], lg + ' : trafic sans session, valeurs inconnues');
    assert(c.includes(en ? 'the hub has no rover reading' : 'le hub n’a aucun relevé de rovers'), lg + ' : courbe des rovers inconnue ; lu : ' + c);
    // Juste après 0 h UTC, le trafic de la veille ne rend pas inconnu un vrai zéro du jour.
    [h, r] = await lireStats(4e8, { ...distincts(0, 0, 0), from: il(H) });
    assert.deepEqual([h, r], ['0 h ' + jours, '0 ' + jours], lg + ' : trafic d’avant le début du compte, le zéro est vrai');
    [h, r] = await lireStats(4e8, { ...distincts(0, 0, 0), from: il(12 * H) });
    assert.deepEqual([h, r], [nd, nd], lg + ' : trafic depuis le début du compte, valeurs inconnues');
    [h, r, c] = await lireStats(0, distincts(0, 0, 0));
    assert.deepEqual([h, r], ['0 h ' + jours, '0 ' + jours], lg + ' : rien n’est sorti, le zéro est vrai');
    assert(c.includes(en ? 'Nothing recorded yet' : 'Rien encore enregistré'), lg + ' : aucun relevé et aucun trafic ; lu : ' + c);
    [h, r] = await lireStats(4e8, distincts(12.5, 3, 2));
    assert.deepEqual([h, r], ['12' + (en ? '.' : ',') + '5 h ' + jours, '2 ' + jours], lg + ' : valeurs mesurées gardées');

    // ---- Rovers : toutes les colonnes tiennent à 1 440 et 1 366 px, avec des noms longs
    const noms = ['NTRIP RTKLIB/2.4.3-b34-demo5-explorateur', 'Lefebure NTRIP Client Android 2024.10.06', 'SansCoupureNtripClientDeChantier/12.4.18'];
    api['/api/v1/rovers'] = noms.map((software, i) => ({ session_id: i + 1, software, lat: 43.1, lon: -4.2 - i, quality: 4, mountpoint: 'BASELONG0' + i, distance_km: 118.4, duration_s: 60 }));
    api['/api/v1/rovers/motion'] = { enabled: true, agl_enabled: true, rovers: noms.map((n, i) => ({ session_id: i + 1, speed_kmh: 239.3, heading_deg: 205, alt_m: 2622, agl_m: 2372, medium: 'mer',
      kind: 'agricole', kind_label: 'Engin agricole', sea: { name: 'golfe de Gascogne et plateau continental', name_en: 'Bay of Biscay and continental shelf' } })) };
    for (const width of [1440, 1366]) {
      await page.setViewportSize({ width, height: 900 });
      await ouvrir('rovers.html');
      const cadre = bloc.locator('.tbl', { has: page.locator('th', { hasText: 'Distance' }) }).first();
      const m = await cadre.evaluate((e) => ({ contenu: e.scrollWidth, cadre: e.clientWidth, bout: e.querySelector('tbody td:last-child').textContent }));
      assert.match(m.bout, /118.* km/);
      assert(m.contenu <= m.cadre, `${lg}, rovers à ${width} px : tableau de ${m.contenu} px dans ${m.cadre} px`);
    }
    await page.setViewportSize({ width: 1440, height: 900 });

    // ---- Signal des bases : en démonstration, ni « aucune base », ni zéro ; hub vraiment vide, comme avant
    api['/api/v1/monitoring'] = [];
    api['/api/v1/stats/flows'] = { minutes: 60, total: { rx_bytes: 0 }, sky: null };
    const vide = en ? 'No base on this hub' : 'Aucune base sur ce hub', demo = en ? 'No measurements in demo mode' : 'Pas de mesures en mode démonstration';
    for (const actif of [true, false]) {
      api['/api/v1/demo/settings'] = { enabled: true, active: actif };
      await ouvrir('signal.html');
      t = await texte(bloc.locator('main'));
      assert.equal(t.includes(vide), !actif, `${lg}, signal, démonstration ${actif} ; lu : ` + t.slice(0, 500));
      assert.equal(t.includes(demo), actif, `${lg}, signal, démonstration ${actif} : explication`);
      const reseau = await texte(section(en ? 'Network streams' : 'Flux du réseau'));
      assert.equal(reseau.includes(en ? '0 of 0' : '0 sur 0'), !actif, `${lg}, signal, démonstration ${actif} : bases suivies ; lu : ` + reseau);
      const debit = en ? 'Incoming rate' : 'Débit entrant';
      assert(reseau.includes(debit + (actif ? ' —' : en ? ' 0 B/s' : ' 0 o/s')), `${lg}, signal, démonstration ${actif} : débit entrant ; lu : ` + reseau);
    }
    // ---- Modération des bases : même règle que Signal des bases
    // Toutes les lectures de la page répondent : sinon elle dit « Lecture incomplète », pas « aucune base ».
    Object.assign(api, { '/api/v1/bases-extras': { items: [] }, '/api/v1/watch': { config: { enabled: true } }, '/api/v1/watch/bases': [],
      '/api/v1/network': { stations: [] }, '/api/v1/bases-settings': { notify_owner: false }, '/api/v1/watch/uncertainty': { enabled: false },
      '/api/v1/moderation/base-rules': { rules: ['muette', 'deplacee', 'mobile', 'altitude', 'hors_plaque', 'mer'].map((code) => ({ code, enabled: false })), moved_action: 'notify', thresholds: {}, findings: [], history: [] } });
    for (const actif of [true, false]) {
      api['/api/v1/demo/settings'] = { enabled: true, active: actif };
      // Comme le hub : en démonstration, la liste porte les bases fictives et le total les compte.
      api['/api/v1/bases'] = actif ? { total: 2, items: [{ mountpoint: 'DEMO01', state: 'active', demo: true }, { mountpoint: 'DEMO02', state: 'active', demo: true }] } : { total: 0, items: [] };
      await ouvrir('bases-moderation.html');
      t = await texte(bloc.locator('main'));
      assert.equal(t.includes(en ? 'No bases yet' : 'Aucune base pour l’instant'), !actif, `${lg}, modération, démonstration ${actif} ; lu : ` + t.slice(0, 400));
      assert.equal(t.includes(en ? 'Nothing to moderate in demo mode' : 'Rien à modérer en mode démonstration'), actif, `${lg}, modération, démonstration ${actif} : explication`);
    }
    api['/api/v1/bases'] = toutes;
    api['/api/v1/demo/settings'] = { enabled: false };
    console.log(lg + ' : accueil, statistiques, rovers, signal et modération disent ce que le hub sait, OK');
  }
}).catch((e) => { console.error(e); process.exitCode = 1; });
