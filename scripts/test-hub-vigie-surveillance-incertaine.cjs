// SPDX-License-Identifier: AGPL-3.0-or-later
// Page « Bases › Modération » (/vigie/bases-moderation.html), réglage « ne peut pas juger » de la
// surveillance, dans Chromium, contre un vrai hub C sur 127.0.0.1 (lancé par
// c/rtkc-hub/tools/essai_watch_incertain.py, qui prépare les bases SANSP, PEU2, STAB5 et DEPL5).
//
//   --phase allumer  réglage éteint : interrupteur gris, bloc des bases « ne peut pas juger »
//                    absent ; un clic demande confirmation ; confirmé, le réglage est allumé (relu
//                    par l'API) et l'interrupteur change de couleur ; un lecteur n'a pas le bouton ;
//                    un opérateur non plus, avec la mention « réservé à l'administrateur » ;
//   --phase allume   après un passage de la surveillance : bloc « Bases que le hub ne peut pas
//                    juger » (SANSP et PEU2, avec la raison), absentes des anomalies ; en anglais,
//                    raisons traduites ; sur l'accueil, « ne peut pas juger » n'est pas donné pour
//                    cause d'une base muette.
//
// Usage : node scripts/test-hub-vigie-surveillance-incertaine.cjs --hub http://127.0.0.1:PORT
//           --mdp MOT_DE_PASSE_ADMIN --lecteur NOM --mdp-lecteur MOT_DE_PASSE [--operateur NOM, même mot de passe que le lecteur]
//           --phase allumer|allume
'use strict';
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }
const OPTIONS_NAVIGATEUR = process.env.CSP_CHROME ? { executablePath: process.env.CSP_CHROME, args: ['--no-sandbox'] } : {};
const assert = require('assert');

function args() {
  const a = {};
  const v = process.argv.slice(2);
  for (let i = 0; i + 1 < v.length; i += 2) a[v[i].replace(/^--/, '')] = v[i + 1];
  if (!a.hub || !a.mdp || !a.lecteur || !a['mdp-lecteur'] || !['allumer', 'allume'].includes(a.phase) || new URL(a.hub).hostname !== '127.0.0.1') {
    console.error('usage : node scripts/test-hub-vigie-surveillance-incertaine.cjs --hub http://127.0.0.1:PORT --mdp MOT_DE_PASSE --lecteur NOM --mdp-lecteur MOT_DE_PASSE --phase allumer|allume');
    process.exit(2);
  }
  return a;
}

let n = 0;
function eq(obtenu, attendu, quoi) {
  n++;
  assert.deepStrictEqual(obtenu, attendu, quoi + ' : « ' + JSON.stringify(obtenu) + ' »');
  console.log('ok    ' + quoi);
}
function ok(cond, quoi) {
  n++;
  assert(cond, quoi);
  console.log('ok    ' + quoi);
}
const T = {
  fr: { regle: 'Dire « ne peut pas juger » au lieu de « conforme » quand les positions ne suffisent pas', coupe: ' : coupé', active: ' : activé',
    bloc: 'Bases que le hub ne peut pas juger', anomalies: 'Anomalies détectées', verdict: 'ne peut pas juger 2',
    admin: 'Ce réglage est réservé à l’administrateur.',
    sansp: 'ne peut pas juger : flux régulier, mais aucune position assez précise n\'a été calculée (PPP, RTK ou réseau)',
    peu: 'ne peut pas juger : 2 solution(s) PPP seulement, il en faut 3 au moins (écart 5.000 m (horizontal) / -1.250 m (vertical))' },
  en: { regle: 'Say “cannot judge” instead of “compliant” when positions are not enough', coupe: ': off', active: ': on',
    bloc: 'Bases the hub cannot judge', anomalies: 'Detected anomalies', verdict: 'cannot judge 2',
    admin: 'This setting is reserved for the administrator.',
    sansp: 'cannot judge: steady stream, but no position accurate enough has been computed (PPP, RTK or network)',
    peu: 'cannot judge: only 2 PPP solution(s), at least 3 needed (offset 5.000 m (horizontal) / -1.250 m (vertical))' }
};

(async () => {
  const a = args();
  const HUB = a.hub.replace(/\/$/, '');
  const nav = await chromium.launch(OPTIONS_NAVIGATEUR);
  const violations = [];
  async function session(utilisateur, mdp, lg) {
    const ctx = await nav.newContext({ viewport: { width: 1440, height: 900 }, deviceScaleFactor: 1, locale: lg === 'en' ? 'en-GB' : 'fr-FR', timezoneId: 'UTC' });
    await ctx.route('**/*', (r) => (new URL(r.request().url()).hostname === '127.0.0.1' ? r.continue() : r.abort()));
    await ctx.addInitScript((l) => { try { localStorage.setItem('rtkc.lang', l); localStorage.setItem('rtkc.animations', 'off'); } catch (e) { /* stockage refusé */ } }, lg);
    const p = await ctx.newPage();
    p.on('console', (m) => { if (/Content Security Policy|Refused to/.test(m.text())) violations.push(m.text()); });
    p.on('pageerror', (e) => violations.push('erreur de script : ' + e.message));
    await p.goto(HUB + '/vigie/connexion.html', { waitUntil: 'networkidle' });
    const api = (methode, chemin, corps) => p.evaluate(async ({ methode, chemin, corps }) => {
      const r = await fetch(chemin, { method: methode, credentials: 'same-origin', headers: { 'content-type': 'application/json', accept: 'application/json' }, body: corps ? JSON.stringify(corps) : undefined });
      let j = null;
      try { j = await r.json(); } catch (e) { j = null; }
      return { s: r.status, j };
    }, { methode, chemin, corps });
    eq((await api('POST', '/api/v1/auth/login', { username: utilisateur, password: mdp })).s, 200, `connexion de ${utilisateur} (${lg})`);
    const vis = () => p.locator('[data-lang]:not([hidden])');
    const main = () => vis().locator('main');
    const ouvrir = async () => {
      await p.goto(HUB + '/vigie/bases-moderation.html', { waitUntil: 'networkidle' });
      await main().locator('#bm-avance > summary').click();
      await p.waitForFunction((x) => { const m = document.querySelector('[data-lang]:not([hidden]) main'); return m && m.innerText.includes(x); }, T[lg].regle, { timeout: 20000 });
    };
    return { ctx, p, api, vis, main, ouvrir };
  }
  const fond = (el) => el.evaluate((e) => getComputedStyle(e).backgroundColor);
  try {
    if (a.phase === 'allumer') {
      const A = await session('admin', a.mdp, 'fr');
      await A.ouvrir();
      const bouton = A.main().locator('#bw-incertain');
      eq(await bouton.count(), 1, 'administrateur : un interrupteur « ne peut pas juger » dans la surveillance automatique');
      eq(await bouton.getAttribute('role'), 'switch', 'c\'est un interrupteur (role=switch)');
      eq(await bouton.getAttribute('aria-checked'), 'false', 'éteint par défaut');
      eq(await A.main().locator('#bw-incertain-admin').count(), 0, 'administrateur : pas de mention « réservé à l\'administrateur »');
      eq(await bouton.getAttribute('aria-label'), T.fr.regle + T.fr.coupe, 'nom lu par un lecteur d\'écran : « … : coupé »');
      const gris = await fond(bouton);
      // Couleur « allumé » du thème : celle de la variable --ok, lue là où l'interrupteur est posé.
      const vert = await bouton.evaluate((b) => { const s = document.createElement('span'); s.style.background = 'var(--ok)'; b.parentNode.appendChild(s); const c = getComputedStyle(s).backgroundColor; s.remove(); return c; });
      ok(/^rgb\(/.test(vert), `couleur « allumé » du thème lue (${vert})`);
      ok(gris !== vert, `éteint : fond ${gris}, pas la couleur « allumé » ${vert}`);
      eq(await A.main().locator('section', { hasText: T.fr.bloc }).count(), 0, 'éteint : pas de bloc « Bases que le hub ne peut pas juger »');
      // Un clic demande confirmation ; Échap annule sans rien écrire.
      await bouton.click();
      const voile = () => A.vis().locator('.ap[aria-labelledby=bm-question]');
      await voile().waitFor();
      eq(await voile().locator('#bm-question').innerText(), 'Activer « ne peut pas juger » ?', 'clic : confirmation demandée');
      await A.p.keyboard.press('Escape');
      await A.p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) .ap[aria-labelledby=bm-question]'), null, { timeout: 15000 });
      eq((await A.api('GET', '/api/v1/watch/uncertainty')).j.enabled, false, 'Échap : rien d\'écrit');
      // Au clavier, puis confirmé.
      await bouton.focus();
      await A.p.keyboard.press('Enter');
      await voile().waitFor();
      await voile().getByRole('button', { name: 'Activer' }).click();
      await A.p.waitForFunction(() => !document.querySelector('[data-lang]:not([hidden]) .ap[aria-labelledby=bm-question]'), null, { timeout: 15000 });
      await A.p.waitForFunction(() => /« Ne peut pas juger » activé\./.test((document.getElementById('vb-annonce') || {}).innerText || ''), null, { timeout: 15000 });
      ok(true, 'annonce : « Ne peut pas juger » activé.');
      eq((await A.api('GET', '/api/v1/watch/uncertainty')).j.enabled, true, 'confirmé : réglage allumé, relu par l\'API');
      await A.p.waitForFunction(() => !!document.querySelector('[data-lang]:not([hidden]) main #bw-incertain[aria-checked="true"]'), null, { timeout: 15000 });
      const allume = A.main().locator('#bw-incertain');
      eq(await allume.getAttribute('aria-label'), T.fr.regle + T.fr.active, 'affiché allumé : « … : activé »');
      eq(await fond(allume), vert, 'allumé : l\'interrupteur a changé de couleur');
      await A.ctx.close();
      // Lecteur : l'état est montré, sans bouton.
      const L = await session(a.lecteur, a['mdp-lecteur'], 'fr');
      await L.ouvrir();
      eq(await L.main().locator('#bw-incertain').count(), 0, 'lecteur : pas d\'interrupteur à actionner');
      eq(await L.main().locator('span[role=img][aria-label="' + T.fr.regle + T.fr.active + '"]').count(), 1, 'lecteur : état « activé » montré');
      eq((await L.main().locator('#bw-incertain-admin').innerText()).trim(), T.fr.admin, 'lecteur : mention « réservé à l\'administrateur »');
      await L.ctx.close();
      // Opérateur : il règle le reste de la surveillance, pas ce réglage ; la page le lui dit.
      if (a.operateur) {
        for (const lg of ['fr', 'en']) {
          const O = await session(a.operateur, a['mdp-lecteur'], lg);
          await O.ouvrir();
          eq(await O.main().locator('[data-op=seuils]').count(), 1, `opérateur (${lg}) : il peut régler le reste de la surveillance`);
          eq(await O.main().locator('#bw-incertain').count(), 0, `opérateur (${lg}) : pas d'interrupteur à actionner`);
          eq(await O.main().locator('span[role=img][aria-label="' + T[lg].regle + T[lg].active + '"]').count(), 1, `opérateur (${lg}) : état « activé » montré`);
          eq((await O.main().locator('#bw-incertain-admin').innerText()).trim(), T[lg].admin, `opérateur (${lg}) : mention « ${T[lg].admin} »`);
          await O.ctx.close();
        }
      }
    } else {
      for (const lg of ['fr', 'en']) {
        const A = await session('admin', a.mdp, lg);
        await A.ouvrir();
        const wb = (await A.api('GET', '/api/v1/watch/bases')).j;
        const inc = wb.filter((w) => w.verdict === 'uncertain');
        eq(inc.map((w) => w.mountpoint).sort(), ['PEU2', 'SANSP'], `${lg} : l'API rend SANSP et PEU2 « uncertain »`);
        await A.main().locator('#bm-reseau > summary').click();
        const bloc = A.main().locator('section[data-incertaines]', { hasText: T[lg].bloc });
        eq(await bloc.count(), 1, `${lg} : bloc « ${T[lg].bloc} »`);
        eq(await bloc.locator('tbody tr').count(), 2, `${lg} : une ligne par base`);
        const txt = await bloc.innerText();
        ok(txt.includes('SANSP') && txt.includes('PEU2'), `${lg} : SANSP et PEU2 nommées`);
        ok(txt.includes(T[lg].sansp), `${lg} : raison de SANSP dans la langue affichée (« ${T[lg].sansp} »)`);
        ok(txt.includes(T[lg].peu), `${lg} : raison de PEU2 dans la langue affichée (« ${T[lg].peu} »)`);
        if (lg === 'en') ok(!txt.includes('ne peut pas juger'), 'en : aucune raison restée en français');
        const ano = A.main().locator('.at > li[data-verdict]:not([data-verdict=""]):not([data-verdict=ok]):not([data-verdict=uncertain])');
        eq(await ano.count(), wb.filter((w) => w.verdict !== 'ok' && w.verdict !== 'uncertain').length, `${lg} : anomalies sans les « ne peut pas juger »`);
        ok(!((await ano.allInnerTexts()).join(' ')).includes('SANSP') && !((await ano.allInnerTexts()).join(' ')).includes('PEU2'), `${lg} : SANSP et PEU2 absentes des anomalies`);
        ok((await A.main().innerText()).includes(T[lg].verdict), `${lg} : compteur « ${T[lg].verdict} » dans l'en-tête de la surveillance`);
        eq(await A.main().locator('#bw-incertain').getAttribute('aria-label'), T[lg].regle + T[lg].active, `${lg} : interrupteur affiché allumé`);
        if (lg === 'fr') {
          // Accueil : « ne peut pas juger » n'est pas une cause de silence (comme « conforme »),
          // alors qu'une anomalie (DEPL5, antenne déplacée) reste donnée pour cause.
          // Le faux caster n'a aucune session : pour que la carte « Bases muettes » liste les bases, la
          // réponse de /api/v1/bases-live (la vraie, du hub) est relue en chemin et chaque base y est
          // dite muette depuis 2 min (moins que les 10 min de « hors ligne » de la surveillance).
          await A.ctx.route('**/api/v1/bases-live*', async (r) => {
            const rep = await r.fetch();
            const j = await rep.json();
            (j.items || []).forEach((x) => { x.live = false; x.silent_s = 120; });
            j.caster_up = true; j.bases_live = 0; j.bases_silent = (j.items || []).length; j.bases_total = (j.items || []).length;
            await r.fulfill({ response: rep, json: j });
          });
          await A.p.goto(HUB + '/vigie/accueil.html', { waitUntil: 'networkidle' });
          const mu = A.main().locator('section.p').filter({ has: A.p.locator('h2', { hasText: 'Bases muettes' }) }).first();
          await mu.waitFor({ timeout: 20000 });
          await A.p.waitForFunction(() => { const m = document.querySelector('[data-lang]:not([hidden]) main'); return m && m.innerText.includes('DEPL5'); }, null, { timeout: 20000 });
          const tm = (await mu.innerText()).replace(/\s+/g, ' ');
          ok(tm.includes('SANSP') && tm.includes('PEU2') && tm.includes('DEPL5'), 'accueil : SANSP, PEU2 et DEPL5 dans « Bases muettes » (« ' + tm.slice(0, 600) + ' »)');
          ok(!tm.includes('ne peut pas juger'), 'accueil : « ne peut pas juger » n\'est pas donné pour cause d\'une base muette');
          ok(tm.includes('antenne déplacée'), 'accueil : une anomalie (antenne déplacée) reste donnée pour cause');
        }
        await A.ctx.close();
      }
    }
    eq(violations, [], 'aucune violation de la politique de sécurité ni erreur de script');
  } finally {
    await nav.close();
  }
  console.log(`test-hub-vigie-surveillance-incertaine (${a.phase}) : ${n} vérifications, OK`);
})().catch((e) => { console.error('ÉCHEC', e && e.message ? e.message : e); process.exit(1); });
