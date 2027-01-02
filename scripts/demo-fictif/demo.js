// SPDX-License-Identifier: AGPL-3.0-or-later
"use strict";
const id = nom => document.getElementById(nom);
const noms = ["R1", "R2", "R3", "A", "B", "C"].map(n => "FICTIF-" + n);
const couleurs = ["point", "ok", "warn"];
const theme = matchMedia("(prefers-color-scheme: light)");
function apparence() {
  document.body.classList.toggle("light", theme.matches);
}
function rubrique() {
  const banc = location.hash === "#banc";
  id("caster").hidden = banc;
  id("banc").hidden = !banc;
  id(banc ? "comparaison" : "accueil").setAttribute("aria-current", "page");
  id(banc ? "accueil" : "comparaison").removeAttribute("aria-current");
  id("titre").textContent = banc ? "Banc fictif" : "Caster de démonstration";
  id("intro").textContent = banc ? "Trois récepteurs sur une même antenne simulée."
                                : "Suivi des flux fictifs reçus et redistribués en local.";
  document.title = (banc ? "Banc" : "Caster") + " fictif · RTKC Hub";
  window.scrollTo(0, 0);
}

function ligne(table, valeurs, styles) {
  const tr = id(table).insertRow();
  valeurs.forEach((v, i) => {
    const td = tr.insertCell();
    td.textContent = v;
    td.className = styles[i] || "";
  });
}

function vue(d) {
  id("sources").replaceChildren();
  let actifs = 0;
  noms.forEach(mp => {
    const age = d?.ages[mp];
    const connu = Number.isFinite(age);
    const actif = connu && age < 6;
    if (actif) actifs++;
    const quand = !connu ? "—" : age === 0 ? "À l’instant" : "Il y a " + age + " s";
    const etat = !connu ? "En attente" : actif ? "✓ Reçu" : "× Coupé";
    const style = !connu ? "" : actif ? "ok" : "bad";
    ligne("sources", [mp, quand, etat], ["num", "", style]);
    if (mp === "FICTIF-A") {
      id("panne").textContent = !connu ? "En attente" : actif ? "Reçu" : "Coupure";
      id("panne").className = "statut " + style;
      id("coupure").classList.toggle("f", connu && !actif);
    }
  });
  id("nombre").textContent = d ? actifs : "—";
  id("rovers").textContent = d && d.rovers.some(v => v !== null)
    ? d.rovers.filter(v => v > 0).length : "—";
}

function tracer(type, attributs, texte) {
  const el = document.createElementNS("http://www.w3.org/2000/svg", type);
  for (const [k, valeur] of Object.entries(attributs)) el.setAttribute(k, valeur);
  if (texte) el.textContent = texte;
  id("cible").append(el);
}
function cm(m, signe = false) {
  return (Math.abs(m) < 0.0005 ? 0 : m * 100).toLocaleString("fr-FR", {
    minimumFractionDigits: 1, maximumFractionDigits: 1, signDisplay: signe ? "exceptZero" : "auto"
  }) + " cm";
}
function banc(d) {
  id("recepteurs").replaceChildren();
  id("cible").replaceChildren();
  const membres = noms.slice(0, 3);
  const pts = membres.map(mp => d?.ages[mp] != null && d.ages[mp] < 6 && d.banc[mp]);
  pts.forEach((p, i) => ligne("recepteurs", [membres[i], p ? cm(p[0], true) : "—",
    p ? cm(p[1], true) : "—"], [couleurs[i]]));
  if (!pts.every(Boolean)) {
    id("maximum").textContent = "—";
    id("paire").textContent = "";
    id("echelle").textContent = "En attente de trois positions récentes. Le Hub compare les récepteurs toutes les 30 s.";
    return;
  }
  const paires = [[0, 1], [0, 2], [1, 2]].map(([i, j]) => ({
    noms: "R" + (i + 1) + " et R" + (j + 1),
    distance: Math.hypot(pts[i][0] - pts[j][0], pts[i][1] - pts[j][1])
  }));
  const max = cm(Math.max(...paires.map(p => p.distance)));
  id("maximum").textContent = max;
  id("paire").textContent = "À 1 mm près, entre " +
    paires.filter(p => cm(p.distance) === max).map(p => p.noms).join(", et entre ") + ".";
  const pas = Math.max(1, Math.ceil(100 * Math.max(...pts.map(p => Math.hypot(...p))) / 3));
  id("echelle").textContent = "Écarts horizontaux · " + pas + " cm par cercle";
  for (const r of [33, 66, 99]) tracer("circle", {cx: 135, cy: 130, r, stroke: "var(--line)", fill: "none"});
  tracer("path", {d: "M36 130H234 M135 25V235", stroke: "var(--mut)"});
  for (const [x, y, nom] of [[135, 17, "Nord"], [253, 134, "Est"], [135, 253, "Sud"], [9, 134, "Ouest"]]) {
    tracer("text", {x, y, fill: "var(--ink2)", "text-anchor": "middle"}, nom);
  }
  pts.forEach(([e, n], i) => {
    const x = 135 + e * 3300 / pas, y = 130 - n * 3300 / pas;
    const fill = ["var(--G)", "var(--okt)", "var(--warnt)"][i];
    tracer("circle", {cx: x, cy: y, r: 5, fill});
    tracer("text", {x: x + (i ? 9 : -25), y: y - 9, fill}, "R" + (i + 1));
  });
}

async function lire() {
  let d = null;
  try {
    const r = await fetch("/etat", {signal: AbortSignal.timeout(3500)});
    if (r.ok) d = await r.json();
  } catch {
    // Une page restée ouverte après l’arrêt ne doit pas montrer les anciennes mesures.
  }
  id("alerte").textContent = d ? "" : "Relevé fictif indisponible. Vérifiez que la démonstration est démarrée.";
  id("alerte").hidden = !!d;
  vue(d);
  banc(d);
  setTimeout(lire, 2000);
}
theme.addEventListener("change", apparence);
window.addEventListener("hashchange", rubrique);
apparence();
rubrique();
lire();
