// SPDX-License-Identifier: AGPL-3.0-or-later
// Réseau › Transformations, aller-retour : un interrupteur ne change que ses propres types, GLONASS et
// MSM7 se coupent l'un sans l'autre, un simple changement de nom rend les règles telles quelles, et la
// page prévient quand le flux publié n'aurait plus d'observations. Réponses fabriquées, 127.0.0.1 seulement.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

const MSM7 = [1077, 1097, 1107, 1117, 1127, 1137];
const GLONASS = [1009, 1010, 1011, 1012, 1020, 1081, 1082, 1083, 1084, 1085, 1086, 1087, 1230];
// Forme rendue par le hub (mh_rules_text) : tous les champs, listes triées.
const hub = (r) => ({ rewrite_position: null, position_from_reference: false, min_interval_s: {}, ...r,
  keep_types: [...(r.keep_types || [])].sort((a, b) => a - b), drop_types: [...(r.drop_types || [])].sort((a, b) => a - b) });

essai(async ({ page, bloc, api, ouvrir }) => {
  await page.routeWebSocket('**/*', () => {});
  const tr = api['/api/v1/transforms'][0];
  await page.route('**/api/v1/transforms/1', async (r) => {
    assert.equal(r.request().method(), 'PATCH');
    const c = r.request().postDataJSON();
    tr.name = c.name; tr.rules = hub(c.rules);
    await r.fulfill({ json: { ok: true } });
  });
  const partir = async (regles) => { tr.rules = hub(regles); await ouvrir('transformations.html'); await page.locator('#tr-ok').waitFor(); };
  const enregistrer = async () => {
    const recu = page.waitForResponse((r) => r.request().method() === 'PATCH');
    await page.locator('#tr-ok').click(); await recu;
    await bloc.getByText(/^(Transformation modifiée|Transformation changed)/).waitFor();
  };
  const etats = async () => [await page.getAttribute('#tr-msm7', 'data-on'), await page.getAttribute('#tr-glo', 'data-on')].map((v) => v === 'true');
  const bloque = (t) => (tr.rules.keep_types.length > 0 && !tr.rules.keep_types.includes(t)) || tr.rules.drop_types.includes(t);

  // Couper GLONASS seul, enregistrer, relire, enregistrer encore : MSM7 reste.
  await partir({});
  await page.locator('#tr-glo').click();
  assert.deepEqual(await etats(), [true, false], 'GLONASS coupé seul');
  await enregistrer();
  await ouvrir('transformations.html');
  assert.deepEqual(await etats(), [true, false], 'relu : MSM7 gardé, GLONASS coupé');
  await page.fill('#tr-nom', 'Sans GLONASS');
  await enregistrer();
  assert.deepEqual(tr.rules.drop_types, GLONASS, 'second enregistrement : seuls les types GLONASS sont coupés');
  assert.equal(await page.locator('#tr-avis').count(), 0, 'aucun avertissement');
  console.log('ok GLONASS coupé seul, deux enregistrements');

  // Couper MSM7 seul : 1087 suit GLONASS. Puis tout rallumer.
  await partir({});
  await page.locator('#tr-msm7').click();
  await enregistrer();
  assert.deepEqual(tr.rules.drop_types, MSM7, 'MSM7 coupé seul : 1087 reste');
  await ouvrir('transformations.html');
  assert.deepEqual(await etats(), [false, true], 'relu : MSM7 coupé, GLONASS gardé');
  assert.match(await page.locator('#tr-avis').textContent(), /n’émet que du MSM7/);
  await page.locator('#tr-glo').click();
  await page.locator('#tr-msm7').click();
  assert.deepEqual(await etats(), [true, false]);
  await page.locator('#tr-glo').click();
  await enregistrer();
  assert.deepEqual(tr.rules.drop_types, [], 'tout rallumé');
  console.log('ok MSM7 coupé seul, puis tout rallumé');

  // Règles avancées : un changement de nom ne touche rien ; un interrupteur ne touche que ses types.
  for (const regles of [
    { drop_types: [1077, 1230], min_interval_s: { 1019: 60, 1033: 30 }, rewrite_position: [4627851.765, 119640.071, 4372993.526] },
    { drop_types: [1077, 1087, 1097, 1107, 1117, 1127, 1137], position_from_reference: true },
    { keep_types: [1005, 1077, 1097] },
    { keep_types: [1005, 1019], min_interval_s: { 1019: 10 } }
  ]) {
    await partir(regles);
    await page.fill('#tr-nom', 'Autre nom');
    await enregistrer();
    assert.equal(tr.name, 'Autre nom');
    assert.deepEqual(tr.rules, hub(regles), 'nom seul changé : règles intactes');
  }
  await partir({ drop_types: [1077, 1230], position_from_reference: true, min_interval_s: { 1033: 30 } });
  await page.locator('#tr-glo').click();
  await enregistrer();
  assert.deepEqual(tr.rules, hub({ drop_types: [1077, ...GLONASS], position_from_reference: true, min_interval_s: { 1033: 30 } }), 'GLONASS touché : le reste intact');
  await partir({ keep_types: [1005, 1077, 1087] });
  await page.locator('#tr-glo').click();
  await enregistrer();
  assert.deepEqual(tr.rules.keep_types, [1005, 1077], 'keep_types : seul 1087 est retiré');
  console.log('ok règles avancées intactes');

  // Plus aucune observation : dit simplement. Une liste keep_types vide laisserait tout passer : refusée.
  await partir({ keep_types: [1005, 1077] });
  assert.equal(await page.locator('#tr-avis').count(), 0);
  await page.locator('#tr-msm7').click();
  assert.match(await page.locator('#tr-avis').textContent(), /aucune observation : un rover/);
  await enregistrer();
  assert(bloque(1077) && bloque(1074) && !bloque(1005));
  await partir({ keep_types: [1077] });
  await page.locator('#tr-msm7').click();
  await bloc.getByText(/^Refusé/).waitFor();
  assert.deepEqual(await etats(), [true, false], 'interrupteur inchangé après le refus');
  await enregistrer();
  assert.deepEqual(tr.rules.keep_types, [1077], 'keep_types inchangé après le refus');
  console.log('ok avertissement et refus');

  // Principaux MSM7 coupés, les plus rares gardés : l'interrupteur reste activé, la page prévient.
  await partir({ drop_types: [1077, 1097, 1127] });
  assert.deepEqual(await etats(), [true, true]);
  assert.match(await page.locator('#tr-avis').textContent(), /n’émet que du MSM7.*GLONASS \(1087\) passe encore/);
  // Les sept MSM7 coupés : rallumer MSM7 laisse 1087 coupé, la page le dit et indique le geste qui le répare.
  await partir({ drop_types: [...MSM7, 1087] });
  await page.locator('#tr-msm7').click();
  await enregistrer();
  assert.deepEqual(tr.rules.drop_types, [1087]);
  assert.deepEqual(await etats(), [true, true]);
  assert.match(await page.locator('#tr-avis').textContent(), /^Le MSM7 de GLONASS \(1087\) est coupé par les règles/);
  await page.locator('#tr-glo').click();
  assert.equal(await page.locator('#tr-avis').count(), 0, 'GLONASS coupé par son interrupteur : rien à signaler');
  await page.locator('#tr-glo').click();
  await enregistrer();
  assert.deepEqual(tr.rules.drop_types, [], '1087 rallumé');
  assert.equal(await page.locator('#tr-avis').count(), 0);
  console.log('ok MSM7 coupés en partie');

  // Téléphone : le refus et les avertissements se lisent près de l'interrupteur touché.
  const visible = () => page.locator('#tr-avis').evaluate((e) => {
    const b = e.getBoundingClientRect(), x = b.left + b.width / 2;
    return b.top >= 0 && b.bottom <= innerHeight && [b.top + 2, b.bottom - 2].every((y) => e.contains(document.elementFromPoint(x, y)));
  });
  // La page glisse de quelques pixels à son ouverture : mesurer une fois ce mouvement fini.
  const posee = () => page.evaluate(() => Promise.allSettled(document.getAnimations().filter((a) => Number.isFinite(a.effect.getComputedTiming().endTime)).map((a) => a.finished)));
  await page.setViewportSize({ width: 390, height: 844 });
  for (const [lang, refus] of [['fr', /^Refusé/], ['en', /^Refused/]]) {
    await page.evaluate((l) => localStorage.setItem('rtkc.lang', l), lang);
    for (const [regles, attendu] of [[{ keep_types: [1077] }, refus], [{}, /1077, 1097, 1127/]]) {
      await partir(regles);
      await posee();
      // Pire cas : l'interrupteur touché est tout en bas de l'écran.
      await page.locator('#tr-msm7').evaluate((e) => { e.scrollIntoView({ block: 'end' }); e.focus({ preventScroll: true }); });
      await page.keyboard.press('Space');
      assert.match(await page.locator('#tr-avis').textContent(), attendu);
      await posee();
      assert(await visible(), lang + ' : message dans la zone visible');
      if (process.env.CAPTURE390 && regles.keep_types) await page.screenshot({ path: process.env.CAPTURE390 + lang + '.png' });
    }
  }
  console.log('ok messages visibles sur téléphone');

  // Anglais, téléphone.
  await page.evaluate(() => localStorage.setItem('rtkc.lang', 'en'));
  await page.setViewportSize({ width: 360, height: 800 });
  await partir({ drop_types: MSM7 });
  assert.match(await page.locator('#tr-avis').textContent(), /only sends MSM7/);
  assert(await page.evaluate(() => document.documentElement.scrollWidth <= 360), 'téléphone : rien ne dépasse');
  if (process.env.CAPTURE) { await page.locator('#tr-avis').scrollIntoViewIfNeeded(); await page.screenshot({ path: process.env.CAPTURE }); }
  await partir({ keep_types: [1005] });
  assert.match(await page.locator('#tr-avis').textContent(), /no observations/);
  console.log('ok anglais, téléphone');
}).catch(e => { console.error(e); process.exitCode = 1; });
