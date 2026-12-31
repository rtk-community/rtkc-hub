// SPDX-License-Identifier: AGPL-3.0-or-later
// Une base simulée, un navigateur sans accès hors de l'origine éphémère.
const assert = require('node:assert/strict');
const fs = require('node:fs');
let chromium;
try { ({ chromium } = require('playwright')); } catch { ({ chromium } = require('playwright-core')); }

async function verifier() {
  const origine = 'http://127.0.0.1:' + Number(process.argv[2]);
  const demo = process.argv[3] === '1';
  const navigateur = await chromium.launch({executablePath:process.env.CSP_CHROME});
  try {
    const ctx = await navigateur.newContext({locale:'fr-FR', serviceWorkers:'block'});
    await ctx.route('**/*', route => new URL(route.request().url()).origin === origine ?
      route.continue() : route.abort());
    const p = await ctx.newPage(), erreurs = [];
    let lectures = 0, sources = 0;
    p.setDefaultTimeout(7500);
    p.on('pageerror', e => erreurs.push(e.message));
    p.on('response', r => {
      if (r.url().includes('continuity=true')) lectures++;
      if (r.url().endsWith('/ia-interne/causes?mountpoint=PARC140') && r.status() === 200) sources++;
      if (r.status() >= 500) erreurs.push(r.status() + ' ' + new URL(r.url()).pathname);
    });
    p.on('console', m => {
      if (/Content Security Policy|Refused to/.test(m.text())) erreurs.push(m.text());
    });
    const connexion = await ctx.request.post(origine + '/api/v1/auth/login',
      {data:{username:'admin',password:fs.readFileSync(0,'utf8')}});
    assert.equal(connexion.status(),200);
    const suivi = p.locator('[data-trajet]:visible');
    if (demo) {
      await p.goto(origine + '/vigie/base.html#DEMO01/qualite');
      await p.locator('.base-onglets:visible').waitFor();
      assert.equal(await suivi.count(),0);
      assert.equal(lectures,0);
    } else {
      await p.goto(origine + '/vigie/signal.html');
      const lien = p.locator('[data-trajet-base]:visible[href*="PARC140"]');
      await lien.waitFor();
      assert.match(await lien.locator('..').innerText(),/flux figé/i);
      const ligne = lien.locator('xpath=ancestor::tr');
      assert.match(await ligne.locator('td').nth(1).innerText(),/muette/i);
      assert.equal(await ligne.locator('td').count(),9);
      // La présence et la mesure sont écrites dans la base jetable par essai_continuite.py.
      // La date est légèrement avancée pour couvrir la navigation. Le hub calcule la cause.
      await lien.click();
      await suivi.getByText(/répète les mêmes corrections/).waitFor();
      assert.ok(await suivi.evaluate(e => e.compareDocumentPosition(
        e.parentNode.querySelector('.base-onglets')) & Node.DOCUMENT_POSITION_FOLLOWING));
      await suivi.locator('summary').filter({hasText:'Détail de la réception'}).click();
      assert.ok(await suivi.locator('details > div > div').count() <= 10);
      assert.doesNotMatch(await suivi.innerText(),/principal|secours|témoin externe/i);
      const n = lectures, m = sources;
      await Promise.all(['receivers?continuity=true', 'ia-interne/causes?mountpoint=PARC140'].map(
        suffixe => p.waitForResponse(r => r.url().endsWith(suffixe),{timeout:17000})));
      assert.ok(lectures > n && sources > m);
      assert.equal(await suivi.locator('details[open] summary:focus').count(),1);
      await p.setViewportSize({width:390,height:844});
      await p.goto(origine + '/vigie/base.html#PARC140/recepteurs');
      await p.reload();
      await suivi.locator('summary').filter({hasText:'Détail de la réception'}).waitFor();
      assert.ok(await suivi.evaluate(e => e.scrollWidth <= e.clientWidth + 1));
      await p.goto(origine + '/vigie/signal.html');
      await lien.waitFor();
      assert.equal(await p.getByRole('button',{name:'Rovers témoins'}).count(),0);
    }
    assert.deepEqual(erreurs,[]);
    console.log(demo ? 'Fiche virtuelle sans lecture réelle' : 'Signal, fiche, volet, focus et téléphone OK');
  } finally { await navigateur.close(); }
}
verifier().catch(e => { console.error(e.stack); process.exitCode = 1; });
