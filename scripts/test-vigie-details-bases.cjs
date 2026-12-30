// SPDX-License-Identifier: AGPL-3.0-or-later
// Vues Accueil et Bases du Hub local. Les lectures sont simulées, aucune écriture.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');
const dans = jours => new Date(Date.now() + jours * 86400000).toISOString();
const mp = '/api/v1/bases/TEST';
const live = '/api/v1/bases-live';
const stats = '/api/v1/stats/bases/TEST';
const controle = '/api/v1/monitoring';
const vues = '/api/v1/decipede/seen';
const demandes = '/api/v1/pairing';

function exemple() {
  const base = { mountpoint: 'TEST', identifier: 'Essai', origin: 'local', state: 'active', created_at: dans(-40), qc_enabled: true };
  return {
    [mp]: base, '/api/v1/bases': { items: [base] },
    [live]: { caster_up: true, bases_total: 1, bases_live: 1, bases_silent: 0, items: [{ mountpoint: 'TEST', live: true }] },
    '/api/v1/alerts': [], '/api/v1/bases-motion': { items: [] }, '/api/v1/bases-extras': { items: [] },
    [mp + '/receivers']: { receivers: [] }, [mp + '/events']: { events: [] }, [mp + '/receiver']: { orders: [] },
    [stats]: { daily: [] }, [controle]: [], [demandes]: { requests: [] },
    '/api/v1/pairing/auto': { policy: { enabled: false } }, '/api/v1/station-invitations': { invitations: [] },
    '/api/v1/decipede/network': { configured: false }, [vues]: []
  };
}

essai(async ({ page, bloc, api, ouvrir }) => {
  api['/api/v1/me'].decipede = { creation: true };
  const echecs = [];
  let essais = 0, visite = 0;
  await page.routeWebSocket('**/*', () => {}); // Pas de connexion pour les débits de l'accueil.
  await page.addInitScript(() => {
    localStorage.setItem('rtkc.lang', new URL(location.href).searchParams.get('lang'));
    localStorage.setItem('rtkc.animations', 'off');
  });
  const principal = bloc.locator('main');
  for (const langue of ['fr', 'en']) for (const largeur of [390, 1440]) {
    const fr = langue === 'fr';
    await page.setViewportSize({ width: largeur, height: largeur === 390 ? 844 : 900 });

    async function cas(nom, verifier) {
      essais++;
      Object.assign(api, exemple());
      try {
        await verifier();
      } catch (e) {
        echecs.push(langue + ' ' + largeur + ' · ' + nom + ' · ' + e.message);
      }
    }
    async function lire(nom, selecteur) {
      const [fichier, ancre] = nom.split('#');
      await ouvrir(fichier + '.html?lang=' + langue + '&v=' + (++visite) + (ancre ? '#' + ancre : ''));
      const cible = principal.locator(selecteur);
      await cible.first().waitFor();
      assert.equal(await bloc.getAttribute('data-lang'), langue);
      return cible;
    }

    if (largeur === 1440) await cas('carte · le liseré couvre aussi le haut du texte', async () => {
      const positions = [['FR1', 47.2, 2.5], ['FR2', 45.8, 4.8], ['ES1', 40.4, -3.7]];
      api['/api/v1/bases'].items = positions.map(([mountpoint, lat, lon]) => ({
        mountpoint, lat, lon, state: 'active', country: mountpoint.startsWith('ES') ? 'ESP' : 'FRA'
      }));
      api[live] = { caster_up: true, bases_total: 3, bases_live: 2, bases_silent: 1,
        items: positions.map(([mountpoint], i) => ({ mountpoint, live: i > 0, silent_s: i ? null : 900 })) };
      await lire('accueil', 'svg[data-amas]');
      await page.evaluate(() => { VigieFond.actif = () => true; Vigie.rendre(); });
      const etiquette = principal.locator('svg[data-amas] [data-amas-etiq]').first();
      assert.equal(await etiquette.textContent(), fr ? 'Europe · 1 muette' : 'Europe · 1 silent');
      const clip = await etiquette.evaluate(e => {
        e.scrollIntoView({ block: 'center' });
        e.ownerSVGElement.querySelector('rect').style.fill = 'none';
        const m = e.getScreenCTM(), g = e.getBBox();
        const p = new DOMPoint(g.x, g.y).matrixTransform(m);
        return { x: Math.ceil(p.x), y: Math.ceil(p.y), width: Math.floor(g.width * m.a) - 3,
          height: Math.floor(g.height * m.d) - 2 };
      });
      async function sur(couleur) {
        await etiquette.evaluate((e, fond) => { e.ownerSVGElement.parentNode.style.background = fond; }, couleur);
        return page.screenshot({ clip, animations: 'disabled' });
      }
      assert.ok((await sur('#ff0000')).equals(await sur('#0000ff')), 'le fond traverse le haut de l’étiquette');
    });

    await cas('fiche · encadrés avec une marge intérieure', async () => {
      // Deux liaisons pour une base : la fiche dit qu’elle ne peut pas vérifier, sous les boutons.
      api['/api/v1/pairing/linked'] = { stations: [{}, {}] };
      const encadre = (await lire('base#TEST/acces', 'div.msg:visible')).filter({ hasText: fr ? 'la liaison' : 'link' });
      const marges = e => { const s = getComputedStyle(e); return [s.display, s.paddingTop, s.paddingLeft, s.columnGap]; };
      assert.deepEqual(await encadre.first().evaluate(marges), ['flex', '12px', '14px', '10px']);
      assert.equal(await encadre.first().evaluate(e => getComputedStyle(e).marginTop), '12px', 'sous un bouton : ' + await encadre.first().evaluate(e => e.previousElementSibling?.outerHTML.slice(0, 200)));
      assert.deepEqual(await principal.locator('#rg-hors div.msg').evaluate(marges), ['flex', '12px', '14px', '10px']);
      delete api['/api/v1/pairing/linked'];
    });
    await cas('onglets des appairages et de la fiche', async () => {
      for (const nom of ['appairages', 'base#TEST']) {
        const nav = await lire(nom, '.base-onglets');
        const etat = await nav.evaluate(barre => {
          const style = getComputedStyle(barre);
          const liens = [...barre.querySelectorAll('a')].map(a => a.getBoundingClientRect());
          return {
            lignes: new Set(liens.map(r => Math.round(r.top))).size,
            liens: liens.length, espaces: parseFloat(style.columnGap), trait: parseFloat(style.borderBottomWidth),
            visibles: liens.every(r => r.width > 0 && r.left >= 0 && r.right <= innerWidth + 1)
          };
        });
        assert.ok(etat.visibles && etat.espaces > 0 && etat.trait > 0, nom + ' : liens lisibles, espacés et soulignés');
        assert.ok(largeur === 1440 ? etat.lignes === 1 : etat.lignes < etat.liens, nom + ' : plusieurs onglets par ligne');
      }
    });

    for (const nom of ['base#TEST', 'bases']) {
      await cas(nom + ' · avertissement du caster réservé aux bases réelles', async () => {
        api[live].caster_up = false;
        for (const demo of [true, false]) {
          api[mp].demo = demo;
          api[live].items[0].live = demo ? true : null;
          const ligne = await lire(nom, nom === 'bases' ? '.base-liste' : '.base-entete');
          await ligne.getByText(demo ? (fr ? /^Diffuse$/ : /^Broadcasting$/) : (fr ? /État inconnu/ : /Unknown status/)).first().waitFor();
          const avertissement = principal.locator('.msg').filter({ hasText: fr ? /Le caster ne répond pas/ : /The caster does not answer/ });
          assert.equal(await avertissement.count(), demo ? 0 : 1);
        }
      });
    }

    await cas('disponibilité sans relevé puis relevé à zéro', async () => {
      for (const mesure of [false, true]) {
        api[stats].daily = mesure ? [{ day: dans(-1), minutes_with_data: 0 }] : [];
        const chiffre = await lire('base#TEST', '.base-mesure:first-child');
        const valeur = chiffre.locator('.kpi').filter({ hasNotText: '…' });
        await valeur.waitFor();
        assert.equal(await valeur.innerText(), mesure ? (fr ? '0,00' : '0.00') : '—');
        if (!mesure) {
          assert.doesNotMatch(await chiffre.innerText(), /%/);
          assert.match(await chiffre.innerText(), fr ? /sans donnée/ : /no data/);
        }
      }
    });

    await cas('filtres actifs après fermeture', async () => {
      const titre = await lire('bases', '#b-filtres > summary');
      const cache = principal.locator('#bqc');
      assert.doesNotMatch(await titre.innerText(), /\d+ acti/);
      await titre.click();
      await cache.check();
      await titre.click();
      assert.ok(await cache.isHidden());
      assert.match(await titre.innerText(), fr ? /1 actif\b/ : /1 active\b/);
      await titre.click();
      for (const [id, valeur] of [['balta', '10'], ['baltb', '200'], ['bpar', '50']]) {
        const champ = principal.locator('#' + id);
        if (id === 'bpar') await champ.selectOption(valeur);
        else { await champ.fill(valeur); await champ.dispatchEvent('change'); }
      }
      await titre.click();
      assert.match(await titre.innerText(), fr ? /2 actifs\b/ : /2 active\b/);
    });

    for (const delai of [-1, 7, null, 90]) {
      await cas('certificat · échéance en jours ' + delai, async () => {
        api['/api/v1/station-ca'] = {
          enabled: true, ca_pem: 'test', server_sans: ['127.0.0.1'], server_not_after: delai === null ? null : dans(delai)
        };
        const pli = await lire('acces-stations', '#as-ca details');
        assert.equal(await pli.evaluate(d => d.open), delai !== 90);
        if (delai === 90) await pli.locator('summary').click();
        assert.ok(await pli.locator('[data-as="ca"]').isVisible());
      });
    }

    await cas('un seul titre par courbe', async () => {
      const pli = await lire('base#TEST', '.base-courbes');
      const texte = await pli.locator('summary').innerText();
      const cartes = await pli.locator('h2').allTextContents();
      assert.equal(cartes.length, 2);
      assert.ok(texte.trim() && cartes.every(t => !texte.includes(t)));
    });
    await cas('libellé du mouvement mesuré', async () => {
      const titre = fr ? 'Mouvement mesuré' : 'Measured movement';
      const panneau = principal.locator('section.p').filter({ has: page.locator('h2').filter({ hasText: fr ? /^Mouvement de la base$/ : /^Base movement$/ }) });
      await lire('base#TEST', '.base-entete');
      await panneau.locator('summary').waitFor();
      assert.equal((await panneau.textContent()).split(titre).length - 1, 1);
    });

    for (const nom of ['appairages', 'decipede']) {
      await cas(nom + ' · compteur neutre', async () => {
        api[demandes].requests.push({ id: 1, name: 'Essai', state: 'pending', expires_at: dans(1), proposed: ['ESSAI'] });
        api[vues].push({ hardware_id: 'ESSAI', hits: 1, first_seen_at: dans(-1), last_seen_at: dans(0) });
        const bilan = await lire(nom, '.bilan-page');
        assert.match(await bilan.innerText(), /1/);
        assert.equal(await bilan.getAttribute('data-etat') || '', '');
      });
    }
    await cas('accueil · diffusion inconnue puis vérifiée', async () => {
      for (const connu of [false, true]) {
        api[live].bases_live = connu ? 1 : null;
        const bilan = await lire('accueil', '.accueil-apercu .bilan-page');
        assert.equal(await bilan.getAttribute('data-etat'), connu ? 'ok' : '');
      }
    });
    await cas('signal · mesures incomplètes puis vérifiées', async () => {
      const base = { mountpoint: 'TEST', followed: true, n_geo: 7, n_sats: 9, at: dans(0), slips: 0, jitter_s: 0.02 };
      api[controle] = [base];
      for (const complet of [false, true]) {
        base.pattern_share = complet ? 1 : null;
        const bilan = await lire('signal', '.bilan-page');
        assert.equal(await bilan.getAttribute('data-etat'), complet ? 'ok' : '');
      }
    });
    await cas('banc · comparaison sans date, ancienne puis vérifiée', async () => {
      const mountpoints = ['TEST', 'BIS'];
      const members = mountpoints.map((mountpoint, i) => ({ mountpoint, east_m: i / 1000, north_m: 0, up_m: 0 }));
      const comparison = { members, max_arp_spread_m: 0.001 };
      api[controle] = mountpoints.map(mountpoint => ({ mountpoint, followed: true }));
      api['/api/v1/benches'] = [{ name: 'Essai', mountpoints, rules: { spread_max_m: 0.01 }, comparison }];
      for (const [at, couleur] of [[null, ''], [dans(-1), 'warn'], [dans(0), 'ok']]) {
        comparison.at = at;
        const bilan = await lire('banc', '.bilan-page');
        assert.equal(await bilan.getAttribute('data-etat'), couleur);
      }
    });
  }
  console.log((essais - echecs.length) + ' / ' + essais + ' parcours Accueil et Bases réussis');
  if (echecs.length) throw new Error(echecs.join('\n'));
}).catch(e => { console.error(e); process.exitCode = 1; });
