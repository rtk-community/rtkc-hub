// SPDX-License-Identifier: AGPL-3.0-or-later
// À lancer pendant la démonstration, avec playwright-core et Chromium locaux.
const {chromium} = require("playwright-core");
const assert = require("node:assert/strict");
const path = require("node:path");
const fs = require("node:fs");
const origine = "http://127.0.0.1:18038";
const reglages = process.argv[2] === "--reglages";
const sortie = process.argv[reglages ? 3 : 2];
if (sortie) fs.mkdirSync(sortie, {recursive:true});

async function capture(p, nom) {
  assert.equal(await p.evaluate(() => document.documentElement.scrollWidth), p.viewportSize().width);
  assert.ok(await p.getByText("Fictif", {exact:true}).isVisible());
  if (sortie) await p.screenshot({path:path.join(sortie,nom+".png"), fullPage:true, animations:"disabled"});
  console.log(nom);
}

async function verifier(p, bases, rovers) {
  await p.waitForFunction(([n, r]) => {
    const texte = id => document.getElementById(id).textContent;
    return texte("sur-bases") === "sur " + n && texte("sur-rovers") === "sur " + r &&
           texte("nombre") === String(n) && texte("rovers") === String(r);
  }, [bases, rovers], {timeout:110000});
  assert.equal(await p.locator("#bases-fictives").inputValue(), String(bases));
  assert.equal(await p.locator("#rovers-fictifs").inputValue(), String(rovers));
}

async function appliquer(p, bases, rovers) {
  await p.getByLabel("Bases fictives", {exact:true}).fill(String(bases));
  await p.getByLabel("Rovers fictifs", {exact:true}).fill(String(rovers));
  const reponse = p.waitForResponse(r => r.url() === origine + "/reglages");
  const bouton = p.getByRole("button", {name:"Appliquer"});
  await bouton.click();
  const r = await reponse;
  assert.equal(r.status(), 202);
  assert.deepEqual(r.request().postDataJSON(), {bases, rovers});
  assert.equal(await p.locator("#alerte").textContent(), "Mise à jour de la démonstration…");
  assert.ok(await bouton.isDisabled());
  for (const nom of ["#nombre", "#rovers", "#maximum", "#panne"]) {
    assert.equal(await p.locator(nom).textContent(), "—");
  }
  assert.equal(await p.locator("#sources tr, #cible circle").count(), 0);
  assert.equal(await p.locator("#sur-bases").textContent(), "");
  assert.equal(await p.locator("#sur-rovers").textContent(), "");
  await capture(p, "changement-" + bases + "-" + rovers);
  await verifier(p, bases, rovers);
}

async function tailles(b) {
  const erreurs = [];
  const p = await b.newPage({viewport:{width:390, height:850}, colorScheme:"light"});
  p.on("pageerror", e => erreurs.push(e.message));
  p.on("console", m => {if (m.type() === "error") erreurs.push(m.text());});
  await p.route("**/*", r => {
    if (new URL(r.request().url()).origin === origine) return r.continue();
    erreurs.push("Requête hors démonstration");
    return r.abort();
  });
  await p.goto(origine);
  await verifier(p, 6, 0);
  await capture(p, "minimum-390-clair");
  for (const [selecteur, valeur] of [["#bases-fictives", "5"], ["#bases-fictives", "51"],
                                    ["#rovers-fictifs", "-1"], ["#rovers-fictifs", "201"],
                                    ["#rovers-fictifs", "2.5"]]) {
    const champ = p.locator(selecteur);
    const avant = await champ.inputValue();
    await champ.fill(valeur);
    assert.equal(await champ.evaluate(el => el.checkValidity()), false);
    await champ.fill(avant);
  }
  await appliquer(p, 50, 200);
  const attendus = ["R1", "R2", "R3", "A", "B", "C",
    ...Array.from({length:44}, (_, i) => String(i + 7).padStart(2, "0"))].map(n => "FICTIF-" + n);
  for (const width of [390, 1280]) for (const theme of ["light", "dark"]) {
    await p.setViewportSize({width, height:850});
    await p.emulateMedia({colorScheme:theme});
    const suffixe = width + "-" + (theme === "light" ? "clair" : "sombre");
    const vus = [];
    for (let i = 1; i <= 5; i++) {
      await p.getByRole("button", {name:"Page " + i + " des flux"}).click();
      assert.equal(await p.locator("#pages [aria-current=page]").textContent(), String(i));
      assert.equal(await p.locator(".tabs [aria-current=page]").getAttribute("href"), "#caster");
      const lignes = p.locator("#sources tr");
      assert.equal(await lignes.count(), 10);
      vus.push(...await p.locator("#sources .num").allTextContents());
      assert.ok(await p.locator("#sources td, .card, #reglages").evaluateAll(cellules =>
        cellules.every(el => el.scrollWidth <= el.clientWidth)));
      if (i === 1 || i === 5) await capture(p, "maximum-" + suffixe + "-page-" + i);
    }
    assert.deepEqual(vus, attendus);
  }
  await p.waitForFunction(() => document.getElementById("maximum").textContent === "2,2 cm", null, {timeout:80000});
  await appliquer(p, 6, 3);
  assert.ok(await p.locator("#pagination").isHidden());
  assert.equal(await p.locator("#pages button").count(), 0);
  assert.equal(await p.locator("#sources tr").count(), 6);
  assert.deepEqual(erreurs, []);
  await p.close();
}

(async () => {
  const b = await chromium.launch({executablePath: process.env.CSP_CHROME,
    args:["--disable-background-networking", "--no-proxy-server", "--disable-component-update"]});
  try {
    if (reglages) await tailles(b);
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
        const nom = page + "-" + width + "-" + (theme === "light" ? "clair" : "sombre");
        await capture(p, nom);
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
