#!/usr/bin/env node
// SPDX-License-Identifier: AGPL-3.0-or-later
// Page Alertes : la carte des canaux dit qui prévient quand le hub ou sa base s'arrêtent
// (« watch » de GET /api/v1/me/channels), en français et en anglais. Faux hub, 127.0.0.1 seulement.
'use strict';
const assert = require('node:assert/strict');
const essai = require('./vigie-ergonomie.cjs');

essai(async function ({ page, bloc, api, ouvrir }) {
  await page.addInitScript(() => localStorage.setItem('rtkc.lang', new URLSearchParams(location.search).get('lg') || 'fr'));
  Object.assign(api, { '/api/v1/alerts': [], '/api/v1/alert-deliveries': [] });
  const vide = { canaux: [], envoi_ok: null, envoi_at: null };
  const actif = { etat: 'active', canaux: ['webhook', 'telegram'], envoi_ok: true, envoi_at: 1799990000 };
  const cas = [
    [actif, [/la machine prévient par webhook, Telegram/, /veilleur extérieur/], [/the machine warns by webhook, Telegram/, /outside watcher/]],
    [{ ...actif, envoi_ok: false }, [/prévient par/, /n’est pas parti/, /essai réussi efface/], [/warns by/, /was not sent/, /test clears/]],
    [{ ...vide, etat: 'eteinte' }, [/personne n’est prévenu/, /ALERT_WEBHOOK_URL/], [/nobody is warned/, /ALERT_WEBHOOK_URL/]],
    [{ ...vide, etat: 'absente' }, [/personne n’est prévenu/, /update\.sh/, /Sous Windows, elle n’existe pas/], [/nobody is warned/, /update\.sh/, /does not exist on Windows/]],
    [{ ...vide, etat: 'muette' }, [/personne n’est prévenu/, /signe de vie/], [/nobody is warned/, /no longer reports/]],
    [{ ...vide, etat: 'illisible' }, [/personne n’est prévenu/, /illisible/], [/nobody is warned/, /cannot be read/]],
    [undefined, [/inconnu/], [/unknown/]],
    [{ etat: '<b>x</b>' }, [/inconnu/], [/unknown/]]
  ];
  for (const [vue, fr, en] of cas) {
    api['/api/v1/me/channels'] = vue ? { watch: vue } : {};
    for (const [lg, attendus] of [['fr', fr], ['en', en]]) {
      await ouvrir('alertes.html?lg=' + lg);
      const texte = await bloc.locator('#al-veille').innerText();
      for (const a of attendus) assert.match(texte, a, JSON.stringify(vue) + ' ' + lg);
    }
  }
  // Un propriétaire n'administre pas la machine : la ligne ne lui est pas montrée.
  api['/api/v1/me'] = { id: 2, username: 'proprio', role: 'owner', auth: 'session' };
  await ouvrir('alertes.html?lg=fr');
  await bloc.locator('section.c4').first().waitFor();
  assert.equal(await bloc.locator('#al-veille').count(), 0);
  console.log('test-vigie-veille : ' + cas.length + ' états, deux langues, propriétaire');
}).catch(e => { console.error(e); process.exit(1); });
