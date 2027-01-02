// SPDX-License-Identifier: AGPL-3.0-or-later
// À lancer pendant la démonstration, avec playwright-core et Chromium locaux.
const {chromium} = require("playwright-core");
const assert = require("node:assert/strict");
const path = require("node:path");
const fs = require("node:fs");
const origine = "http://127.0.0.1:18038";
const sortie = process.argv[2];
if (sortie) fs.mkdirSync(sortie, {recursive:true});

(async () => {
  const b = await chromium.launch({executablePath: process.env.CSP_CHROME,
    args:["--disable-background-networking", "--no-proxy-server", "--disable-component-update"]});
  try {
    for (const width of [1280, 390]) for (const theme of ["light", "dark"]) {
      const p = await b.newPage({viewport:{width, height:850}, colorScheme:theme});
      let panne = false;
      const erreurs = [];
      p.on("pageerror", e => erreurs.push(e.message));
      p.on("console", msg => {if (msg.type() === "error") erreurs.push(msg.text());});
      await p.route("**/*", r => {
        const url = new URL(r.request().url());
        if (url.origin !== origine) {
          erreurs.push(url.origin);
          return r.abort();
        }
        if (panne && url.pathname === "/etat") return r.fulfill({json:null});
        return r.continue();
      });
      await p.goto(origine);
      await p.waitForFunction(() => document.getElementById("rovers").textContent === "3", null, {timeout:60000});
      assert.equal(await p.locator("#sources tr").count(), 6);
      for (const page of ["caster", "banc"]) {
        if (page === "banc") {
          await p.locator("#comparaison").click();
          await p.locator("#banc").waitFor({state:"visible"});
          await p.waitForFunction(() => document.getElementById("maximum").textContent === "2,2 cm", null, {timeout:80000});
          assert.equal(await p.locator("#cible circle").count(), 6);
        }
        assert.equal(await p.locator("[aria-current=page]").getAttribute("href"), "#" + page);
        assert.equal(await p.evaluate(() => document.documentElement.scrollWidth), width);
        assert.ok(await p.getByText("Fictif", {exact:true}).isVisible());
        const nom = page + "-" + width + "-" + (theme === "light" ? "clair" : "sombre");
        if (sortie) await p.screenshot({path:path.join(sortie,nom+".png"), fullPage:true, animations:"disabled"});
        console.log(nom);
      }
      panne = true;
      await p.waitForFunction(() => document.getElementById("maximum").textContent === "—");
      assert.equal(await p.locator("#cible circle").count(), 0);
      await p.locator("#accueil").click();
      await p.locator("#caster").waitFor({state:"visible"});
      assert.equal(await p.locator("#nombre").textContent(), "—");
      assert.equal(await p.locator("#rovers").textContent(), "—");
      assert.deepEqual(erreurs, []);
      await p.close();
    }
  } finally {await b.close();}
})().catch(err => {console.error(err); process.exitCode = 1;});
