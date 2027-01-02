// SPDX-License-Identifier: AGPL-3.0-or-later
"use strict";
const id = nom => document.getElementById(nom);
const formulaire = id("reglages");
const bases = id("bases-fictives"), rovers = id("rovers-fictifs");
const parPage = 10;
let page = 0, dernier = null, attente = false, taille = "";
let minuterie, lecture;
const couleurs = ["point", "ok", "warn"];
const theme = matchMedia("(prefers-color-scheme: light)");
function apparence() {
  document.body.classList.toggle("light", theme.matches);
}
function rubrique() {
  const banc = location.hash === "#banc";
  id("caster").hidden = attente || banc;
  id("banc").hidden = attente || !banc;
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

function pagination(total) {
  const nombre = Math.ceil(total / parPage);
  if (page >= nombre) page = 0;
  const pages = id("pages");
  id("pagination").hidden = nombre < 2;
  if (nombre < 2) {
    pages.replaceChildren();
    id("tranche").textContent = "";
    return;
  }
  id("tranche").textContent = (1 + page * parPage) + " à " +
    Math.min(total, (page + 1) * parPage) + " sur " + total;
  if (pages.childElementCount !== nombre) {
    pages.replaceChildren();
    for (let i = 0; i < nombre; i++) {
      const bouton = document.createElement("button");
      bouton.type = "button";
      bouton.textContent = i + 1;
      bouton.setAttribute("aria-label", "Page " + (i + 1) + " des flux");
      bouton.addEventListener("click", () => { page = i; vue(dernier); });
      pages.append(bouton);
    }
  }
  Array.from(pages.children).forEach((bouton, i) => {
    if (i === page) bouton.setAttribute("aria-current", "page");
    else bouton.removeAttribute("aria-current");
  });
}

function vue(d) {
  dernier = d;
  const noms = d ? Object.keys(d.ages) : [];
  pagination(noms.length);
  id("sources").replaceChildren();
  let actifs = 0;
  noms.forEach((mp, i) => {
    const age = d?.ages[mp];
    const connu = Number.isFinite(age);
    const actif = connu && age < 6;
    if (actif) actifs++;
    const quand = !connu ? "—" : age === 0 ? "À l’instant" : "Il y a " + age + " s";
    const etat = !connu ? "En attente" : actif ? "✓ Reçu" : "× Coupé";
    const style = !connu ? "" : actif ? "ok" : "bad";
    if (Math.floor(i / parPage) === page) ligne("sources", [mp, quand, etat], ["num", "", style]);
    if (mp === "FICTIF-A") {
      id("panne").textContent = !connu ? "En attente" : actif ? "Reçu" : "Coupure";
      id("panne").className = "statut " + style;
      id("coupure").classList.toggle("f", connu && !actif);
    }
  });
  if (!d) {
    id("panne").textContent = "—";
    id("panne").className = "statut";
    id("coupure").classList.remove("f");
  }
  id("nombre").textContent = d && noms.some(mp => d.ages[mp] !== null) ? actifs : "—";
  id("rovers").textContent = d && (!d.rovers.length || d.rovers.some(v => v !== null))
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
  const membres = ["FICTIF-R1", "FICTIF-R2", "FICTIF-R3"];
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

function afficher(etat) {
  const changer = !!etat?.actualisation;
  const releve = changer ? null : etat?.releve;
  if (etat) {
    const cle = etat.bases + "/" + etat.rovers;
    // Le rafraîchissement ne doit pas écraser une saisie en cours.
    if (cle !== taille || changer) {
      taille = cle;
      bases.value = etat.bases;
      rovers.value = etat.rovers;
      page = 0;
    }
  }
  for (const champ of formulaire.elements) champ.disabled = changer || !etat;
  id("sur-bases").textContent = etat && !changer ? "sur " + etat.bases : "";
  id("sur-rovers").textContent = etat && !changer ? "sur " + etat.rovers : "";
  id("alerte").textContent = changer ? "Mise à jour de la démonstration…" :
    releve ? "" : etat ? "Démarrage du réseau fictif…" : "Relevé fictif indisponible. Vérifiez le lanceur.";
  id("alerte").hidden = !!releve;
  vue(releve);
  banc(releve);
  if (attente !== changer) {
    attente = changer;
    rubrique();
  }
}

async function lire() {
  const controle = new AbortController();
  lecture = controle;
  let etat = null;
  try {
    const r = await fetch("/etat", {signal: AbortSignal.any([controle.signal, AbortSignal.timeout(3500)])});
    if (r.ok) etat = await r.json();
  } catch {
    // Une page restée ouverte après l’arrêt ne doit pas montrer les anciennes mesures.
  }
  if (controle.signal.aborted) return;
  afficher(etat);
  minuterie = setTimeout(lire, attente ? 800 : 2000);
}

formulaire.addEventListener("submit", async evenement => {
  evenement.preventDefault();
  if (attente || !formulaire.reportValidity()) return;
  clearTimeout(minuterie);
  lecture?.abort();
  const valeurs = {bases: bases.valueAsNumber, rovers: rovers.valueAsNumber};
  id("erreur").hidden = true;
  afficher({...valeurs, actualisation: true});
  try {
    const r = await fetch("/reglages", {
      method: "POST",
      headers: {"Content-Type": "application/json", "X-Session": document.querySelector('meta[name="session"]').content},
      body: JSON.stringify(valeurs), signal: AbortSignal.timeout(5000)
    });
    if (!r.ok && r.status !== 409) throw new Error();
  } catch {
    id("erreur").textContent = "Changement non confirmé. Vérifiez les nombres ou rechargez la page.";
    id("erreur").hidden = false;
  }
  lire();
});
theme.addEventListener("change", apparence);
window.addEventListener("hashchange", rubrique);
apparence();
rubrique();
lire();
