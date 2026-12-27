// SPDX-License-Identifier: AGPL-3.0-or-later
// Les écritures sont interceptées dans la page et ne quittent pas le navigateur.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async ({ page, ouvrir, bloc, api }) => {
  const erreurs = [];
  let essais = 0;
  const garde = '/api/v1/stats/retention', envois = '/api/v1/alert-deliveries/settings';
  const ecritures = [];
  await page.route('**/api/v1/**', async r => {
    const req = r.request(), url = new URL(req.url());
    if (url.origin !== new URL(page.url()).origin || req.method() !== 'PUT' ||
        ![garde, envois].includes(url.pathname)) return r.fallback();
    const corps = req.postDataJSON();
    ecritures.push([url.pathname, corps]);
    const d = api[url.pathname];
    d.days = d.setting_days = corps.days;
    d.origin = 'reglage';
    await r.fulfill({ json: d });
  });
  const chiffres = {
    journal_jours: 90, degrade_pct: 50, sains_min: 1, cycles_retrait: 3,
    cycles_retour: 2, intervalle_s: 30, ttl_s: 60, echeance_s: 10
  };
  const serveur = { nom: 'nord', adresse: '192.0.2.1', role: 'principal', poids: 1, sonde: 'nord' };
  const groupe = { ...chiffres, id: 'public', nom: 'test.invalid', serveurs: [serveur],
    mode_repartition: 'liste_simple', si_tous: 'garder' };
  const dns = '/api/v1/dns/repartition/';
  api[dns + 'settings'] = {
    settings: { ...chiffres, allume: true, mode: 'actif', groupes: [groupe] },
    defaults: chiffres, bounds: Object.fromEntries(Object.keys(chiffres).map(k => [k, [1, 180]]))
  };
  api[dns + 'journal'] = { journal: [] };
  api['/api/v1/conservation'] = { days: 90, max_days: 182, identifiers_days: 182, open_alerts_days: 90,
    series_purged: true, series_days: 30, long_days: 90, startup_retention_days: 30 };
  api['/api/v1/rover-access/journal'] = { days: 7 };
  api['/api/v1/rover-access/usage-daily'] = { enabled: false };
  api['/api/v1/me/sessions'] = { sessions: [] };
  api['/api/v1/auth/totp'] = { available: true, enabled: true, remaining_codes: 6 };
  api['/api/v1/users'] = [api['/api/v1/me']];
  api['/api/v1/account-invitations'] = { items: [] };
  const caster = { domain: 'nord.invalid', plain_port: 2101, mountpoint_count: 2,
    observed_state: 'serving', desired_state: 'enabled', revision: 1, applied_revision: 1 };
  const bilan = bloc.locator('main .bilan-page');
  async function verifierEtat(nom, attendu) {
    await ouvrir(nom + '.html');
    await bilan.waitFor();
    assert.equal(await bilan.getAttribute('data-etat'), attendu, await bilan.innerText());
  }
  async function enregistrer(id, chemin) {
    api[garde] = { days: 30, min_days: 7, max_days: 182, environment_days: 30 };
    api[envois] = { days: 90, min_days: 1, max_days: 182 };
    ecritures.length = 0;
    await ouvrir('systeme-donnees.html');
    await bloc.locator('#f990657').fill('87');
    await bloc.locator('#conservation > summary').click();
    const champ = bloc.locator('#' + id);
    await champ.waitFor();
    const attendues = [];
    for (const days of [43, 46]) {
      await champ.fill(String(days));
      await bloc.locator('#' + id + '-ok').click();
      await bloc.locator('#st-garde-carte .msg').filter({ hasText: String(days) }).waitFor();
      await page.waitForLoadState('networkidle');
      attendues.push([chemin, { days }]);
      assert.deepEqual(ecritures, attendues);
      assert.equal(await champ.inputValue(), String(days));
      assert.equal(await bloc.locator('#f990657').inputValue(), '87');
    }
  }

  await ouvrir('systeme-donnees.html');
  for (const langue of ['fr', 'en']) for (const width of [390, 1440]) {
    await page.setViewportSize({ width, height: 900 });
    await page.evaluate(l => localStorage.setItem('rtkc.lang', l), langue);
    async function cas(nom, verifier) {
      const libelle = langue + ' ' + width + ' ' + nom;
      essais++;
      try {
        await verifier();
        assert.equal(await bloc.getAttribute('data-lang'), langue);
        console.log('ok   ', libelle);
      } catch (e) {
        erreurs.push(libelle);
        console.error('ÉCHEC', libelle, e.message);
      }
    }
    await cas('durée des statistiques, un seul envoi à chaque clic', () => enregistrer('st-garde', garde));
    await cas('historique des envois, un seul envoi à chaque clic', () => enregistrer('st-envois', envois));
    await cas('description des collectes et des durées', async () => {
      await ouvrir('systeme-donnees.html');
      const texte = await bloc.locator('main .ph p').first().innerText();
      assert.match(texte, langue === 'fr' ? /collectes facultatives et les durées de conservation/ : /optional data collection and retention periods/);
    });
    await cas('plafond de conservation neutre', () => verifierEtat('systeme-donnees', null));
    await cas('nombre et unité de durée sur la même ligne', async () => {
      await ouvrir('systeme-donnees.html');
      const valeur = bloc.locator('.duree-conservee').filter({ hasText: langue === 'fr' ? '182 jours' : '182 days' }).first();
      assert(await valeur.evaluate(el => el.getClientRects().length === 1 &&
        el.getBoundingClientRect().right <= innerWidth && el.closest('.p').scrollWidth <= el.closest('.p').clientWidth));
    });

    for (const [nom, etat, mesure, attendu] of [
      ['service allumé', {}, {}, null],
      ['groupe suspendu', { suspendu: true }, {}, 'warn'],
      ['écriture à relire', { a_relire: true }, {}, 'warn'],
      ['serveur en panne encore publié', {}, { mesure: 'panne' }, 'warn'],
      ['serveur en panne de présence inconnue', {}, { mesure: 'panne', publie: false, presence: 'inconnu' }, 'warn'],
      ['serveur en panne retiré', {}, { mesure: 'panne', publie: false, presence: 'absent' }, null]
    ]) await cas('DNS, ' + nom, async () => {
      api[dns + 'status'] = { allume: true, mode: 'actif', groupes: [
        { id: groupe.id, mode_repartition: groupe.mode_repartition, ...etat,
          serveurs: [{ ...serveur, mesure: 'ok', presence: 'present', publie: true, ...mesure }] }
      ] };
      await verifierEtat('dns-repartition', attendu);
      const texte = await bilan.innerText();
      if (etat.suspendu) assert.match(texte, /Suspendu|Suspended/);
      if (etat.a_relire) assert.match(texte, /Écriture à relire|Write needs checking/);
      if (mesure.presence === 'inconnu') assert.match(texte, /nord.+présence dans le DNS inconnue|nord.+presence in DNS unknown/);
      else if (mesure.mesure === 'panne' && attendu) assert.match(texte, /nord.+encore dans le DNS|nord.+still in DNS/);
    });
    await cas('DNS, icônes des cartes vides', async () => {
      api[dns + 'settings'].settings.groupes = [];
      api[dns + 'status'] = { allume: true, mode: 'actif', groupes: [] };
      await ouvrir('dns-repartition.html');
      const icones = bloc.locator('section.p:has(> .vide) > div:has(> h3) > span:first-child');
      assert.equal(await icones.count(), 2);
      assert(await icones.evaluateAll(elements => elements.every(el => {
        const s = getComputedStyle(el);
        return el.clientWidth === 28 && el.clientHeight === 28 && s.backgroundColor !== 'rgba(0, 0, 0, 0)';
      })));
      api[dns + 'settings'].settings.groupes = [groupe];
    });
    for (const [nom, actif, copie, attendu] of [
      ['bascule coupée, copie récente', false, {}, 'warn'],
      ['copie ancienne', true, { state: 'stale' }, 'warn'],
      ['retard inconnu', true, { lag_seconds: null }, 'warn'],
      ['machine injoignable', true, { peer_healthy: false }, 'warn'],
      ['copie à jour et bascule active', true, {}, 'ok']
    ]) await cas('Secours, ' + nom, async () => {
      api['/api/v1/bascule/assistant'] = { current_step: 1, automatic_failover: actif,
        copy: { state: 'recent', peer_healthy: true, lag_seconds: 1, ...copie }, answers: {}, steps: [] };
      await verifierEtat('secours', attendu);
      const texte = await bilan.innerText();
      if (copie.state === 'stale') assert.match(texte, /état trop ancien|state too old/);
      if (copie.lag_seconds === null) assert.match(texte, /retard de la copie inconnu|copy delay unknown/);
      if (copie.peer_healthy === false) assert.match(texte, /pas joignable|not reachable/);
    });
    for (const heures of [0, 4]) await cas('Statistiques, ' + heures + ' h servies', async () => {
      api['/api/v1/stats/rovers/distinct'] = { enabled: true, distinct_rovers: heures ? 1 : 0, served_hours: heures };
      await verifierEtat('statistiques', heures ? 'ok' : null);
    });
    await cas('nombre de comptes neutre', () => verifierEtat('comptes', null));
    await cas('double authentification activée neutre', () => verifierEtat('compte', null));
    await cas('état partiel des casters publics', async () => {
      api['/api/v1/public-casters'] = { casters: [caster, { ...caster, domain: 'sud.invalid', observed_state: 'checking' }] };
      await verifierEtat('casters-publics', null);
    });
  }
  console.log(essais, 'contrôles,', erreurs.length, 'échecs');
  assert.deepEqual(erreurs, []);
}).catch(e => { console.error(e); process.exitCode = 1; });
