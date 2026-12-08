// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : coquille commune des pages du back-office. Écrit l'en-tête, les onglets,
// les sous-onglets et le bandeau « le hub ne répond plus » (gabarits.js, produit par
// tools/vigie_gabarits.py), remplis avec les données du hub : nom du hub (réglable),
// sous-titre du hub, nombre de bases, heure de l'appareil, alertes ouvertes, compte connecté. Chaque
// page donne ses données et son contenu (Vigie.page) ; la coquille les relit à intervalle régulier.
//
// Règle (décision D6 du 16/12/2026) : le gabarit donne le design, les données sont celles du hub.
// Aucune valeur fictive n'est écrite ici.
//
// Le contenu n'est écrit que dans le bloc de la langue affichée (un seul élément par identifiant) ;
// au changement de langue (menu « Affichage »), il passe dans l'autre bloc.
// Session : sans session, la page de connexion ; session finie pendant la visite, la page de
// connexion avec « #expiree » et l'identifiant gardé le temps de l'onglet (sessionStorage).
/* global VIGIE_GABARITS, VIGIE_PAGES */
var Vigie = (function () {
  "use strict";
  var G = VIGIE_GABARITS;
  var RELANCE_MS = 5000;

  // Pages Vigie intégrées au programme (pages.js, écrit à la construction) : toutes les pages des
  // menus sont des pages Vigie ; aucun lien ne sort des pages Vigie.
  var FAITES = {};
  (typeof VIGIE_PAGES !== "undefined" ? VIGIE_PAGES : []).forEach(function (n) { FAITES[n] = true; });
  // Ancienne adresse reçue (signet, lien d'un courriel d'alerte : « / » du hub mène ici en gardant son
  // ancre « #/… ») : la page Vigie correspondante la remplace dans l'historique. Ce n'est jamais un
  // lien sortant : seule l'ancre déjà reçue est lue.
  var REPRISES = {
    "apercu": "accueil.html", "bases": "bases.html", "monitoring": "signal.html", "bases/moderation": "bases-moderation.html",
    "bases/appairages": "appairages.html", "banc": "banc.html", "bases/decipede": "decipede.html", "rovers": "rovers.html",
    "carte": "rovers-carte.html", "rovers/moderation": "rovers-moderation.html", "rovers/appareils": "appareils.html",
    "alertes": "alertes.html", "rapports": "rapports.html", "ia": "agents.html", "stats": "statistiques.html",
    "caster": "caster.html", "monitoring/flux": "flux.html", "sessions": "sessions.html", "relais": "transformations.html",
    "vbs": "vbs.html", "moteur/ssr": "ssr.html", "moteur/sources": "ssr.html", "moteur/ginan": "ginan.html", "moteur/ppp": "ginan.html",
    "serveur": "serveur.html", "serveur/bascule": "secours.html", "bases/maj": "mises-a-jour.html",
    "serveur/casters": "casters-publics.html", "serveur/resources": "ressources.html", "serveur/storage": "disques.html",
    "comptes": "comptes.html", "serveur/conservation": "systeme-donnees.html", "connexion": "compte.html"
  };
  (function () {
    var h = location.hash;
    if (h.indexOf("#/") !== 0) { return; }
    var cle = decodeURIComponent(h.slice(2)).replace(/\/+$/, ""), cible = REPRISES[cle];
    var m = /^bases\/([^/]+)(\/.*)?$/.exec(cle);
    if (!cible && m) { cible = "base.html#" + encodeURIComponent(m[1]); }
    if (cible && FAITES[cible.split("#")[0]]) { location.replace(cible); }
  })();

  var ROLES = {
    fr: { admin: "administrateur", operator: "opérateur", owner: "propriétaire", viewer: "lecteur" },
    en: { admin: "administrator", operator: "operator", owner: "owner", viewer: "viewer" }
  };
  var TXT = {
    fr: {
      compte: function (n, r) { return "Compte : " + n + " (" + r + ")"; },
      alertes: function (n) { return n ? "Alertes : " + n + " en cours" : "Alertes : aucune en cours"; },
      bases: function (n) { return nombre(n, "fr") + (n > 1 ? " bases" : " base"); },
      recu: function (h, min) { return "à " + h + (min < 1 ? " (il y a moins d’une minute)" : " (il y a " + min + " min)"); },
      lu: function (s) { return "mis à jour " + (s < 5 ? "à l’instant" : "il y a " + (s < 60 ? s + " s" : Math.floor(s / 60) + " min")); },
      luAide: function (n) { return "Données de la page relues toutes les " + n + " (seulement quand l’onglet est affiché) ; la page n’est redessinée que si elles ont changé."; },
      monCompte: "Mon compte", sortir: "Se déconnecter", fermer: "Fermer"
    },
    en: {
      compte: function (n, r) { return "Account: " + n + " (" + r + ")"; },
      alertes: function (n) { return n ? "Alerts: " + n + " active" : "Alerts: none active"; },
      bases: function (n) { return nombre(n, "en") + (n === 1 ? " base" : " bases"); },
      recu: function (h, min) { return "at " + h + (min < 1 ? " (less than a minute ago)" : " (" + min + " min ago)"); },
      lu: function (s) { return "updated " + (s < 5 ? "just now" : (s < 60 ? s + " s" : Math.floor(s / 60) + " min") + " ago"); },
      luAide: function (n) { return "Page data re-read every " + n + " (only while the tab is shown); the page is redrawn only when it has changed."; },
      monCompte: "My account", sortir: "Sign out", fermer: "Close"
    }
  };

  function esc(s) {
    return String(s === null || s === undefined ? "" : s).replace(/&/g, "&amp;").replace(/</g, "&lt;")
      .replace(/>/g, "&gt;").replace(/"/g, "&quot;");
  }
  function nombre(n, lg) {
    return typeof n === "number" && isFinite(n) ? n.toLocaleString(lg === "en" ? "en-GB" : "fr-FR") : "—";
  }
  function remplir(g, v) {
    return g.replace(/\{\{([A-Z_]+)\}\}/g, function (m, k) { return Object.prototype.hasOwnProperty.call(v, k) ? v[k] : m; });
  }
  function langue() { return document.documentElement.lang === "en" ? "en" : "fr"; }
  function heureMinute(d) { return String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0"); }
  // « dim. 6 déc. 2026 · 10:29 » ; « Sun 6 Dec 2026 · 10:29 » (heure de l'appareil).
  function horloge(d, lg) {
    var p = {};
    new Intl.DateTimeFormat(lg === "en" ? "en-GB" : "fr-FR", { weekday: "short", day: "numeric", month: "short", year: "numeric" })
      .formatToParts(d).forEach(function (x) { p[x.type] = x.value; });
    // Mois anglais sur trois lettres, comme dans les pages (« Sep », jamais « Sept » d'en-GB).
    var mois = lg === "en" ? String(p.month).slice(0, 3) : p.month;
    return p.weekday + " " + p.day + " " + mois + " " + p.year + " · " + heureMinute(d);
  }

  // ---- appels au hub
  var etat = { me: null, nom: "RTKC Hub", reseau: "", bases: null, alertes: 0, critiques: 0, donnees: null,
    recu: null, muet: false, def: null, minuterie: 0, compteOuvert: false };
  function Muet(statut) { this.statut = statut; }
  function sessionFinie() {
    try { if (etat.me && etat.me.username) { sessionStorage.setItem("rtkc.compte", etat.me.username); } } catch (e) { /* rien */ }
    location.assign("connexion.html" + (etat.me ? "#expiree" : ""));
    return new Promise(function () { /* la page s'en va */ });
  }
  function api(chemin, o) {
    o = o || {};
    var init = { method: o.methode || "GET", credentials: "same-origin", cache: "no-store", headers: { accept: "application/json" } };
    if (o.corps !== undefined) { init.headers["content-type"] = "application/json"; init.body = JSON.stringify(o.corps); }
    if (!o.lecture && init.method !== "GET" && init.method !== "HEAD") { return ecriture(function () { return appeler(chemin, init); }); }
    return appeler(chemin, init);
  }
  function appeler(chemin, init) {
    return fetch(chemin, init).then(function (r) {
      if (r.status === 401) { return sessionFinie(); }
      return r.text().then(function (t) {
        var j = null;
        try { j = t ? JSON.parse(t) : null; } catch (e) { j = null; }
        // 502, 503, 504 sans réponse JSON du hub : c'est le frontal qui répond, le hub est muet. Avec
        // une réponse d'erreur du hub (champ « code », ex. caster injoignable), c'est une vraie erreur
        // de la route : la page la montre, le hub n'est pas muet.
        if ((r.status === 0 || r.status === 502 || r.status === 503 || r.status === 504) && !(j && typeof j.code === "string")) { throw new Muet(r.status); }
        if (!r.ok) {
          var err = new Error((j && j.error) || ("HTTP " + r.status));
          err.statut = r.status; err.code = j && j.code; err.corps = j;
          throw err;
        }
        return j;
      });
    }, function () { throw new Muet(0); });
  }
  function lire(chemin) { return api(chemin).catch(function (e) { if (e instanceof Muet) { throw e; } return null; }); }

  // ---- balisage
  // Un propriétaire de bases ne voit que ses bases, leur signal, ses alertes et son compte : les autres
  // pages répondent 403 pour lui (comme le menu de navigation des groupes).
  var PROPRIETAIRE = { "accueil.html": 1, "bases.html": 1, "signal.html": 1, "alertes.html": 1, "comptes.html": 1 };
  function permise(page) { return !(etat.me && etat.me.role === "owner") || PROPRIETAIRE[page] === 1; }
  // Sous-onglets propres au hub C, ajoutés après ceux des gabarits (gabarits.js ne se modifie pas à la main).
  var SOUS_AJOUTES = { "serveur.html": { fr: [["dns-repartition.html", "DNS dynamique"]], en: [["dns-repartition.html", "Dynamic DNS"]] } };
  function liensPermis(lg, onglet) {
    var s = G[lg].sous[onglet];
    if (!s) { return permise(onglet) ? [[onglet, ""]] : []; }
    var en_plus = (SOUS_AJOUTES[onglet] || {})[lg] || [];
    return s.liens.concat(en_plus).filter(function (l) { return permise(l[0]); });
  }
  function onglets(lg, actif) {
    var t = G[lg];
    return '<nav class="tabs" aria-label="' + t.onglets_aria + '">' + t.onglets.filter(function (o) {
      return liensPermis(lg, o[0]).length > 0;
    }).map(function (o) {
      var on = o[0] === actif, l = liensPermis(lg, o[0]);
      return '<a href="' + l[0][0] + '" class="' + (on ? "on" : "") + '"' + (on ? ' aria-current="page"' : "") + ">" +
        G.icones[o[0]] + "<span>" + o[1] + "</span></a>";
    }).join("") + "</nav>";
  }
  function sousOnglets(lg, onglet, actif, eteints) {
    var t = G[lg], s = t.sous[onglet];
    if (!s) { return ""; }
    return t.sous_debut + s.aria + '"' + t.sous_style + ">" + liensPermis(lg, onglet).map(function (l) {
      var on = l[0] === actif;
      if (eteints && eteints[l[0]]) {
        return remplir(t.sous_eteint, { HREF: l[0], ON: on ? ' class="on" aria-current="page"' : ' class=""', LIBELLE: l[1], RAISON: esc(eteints[l[0]][lg]) });
      }
      return '<a href="' + l[0] + '" class="' + (on ? "on" : "") + '"' + (on ? ' aria-current="page"' : "") + ">" + l[1] + "</a>";
    }).join("") + "</nav>\n</div>\n";
  }
  // « mis à jour il y a 12 s » : âge de la dernière relecture réussie (etat.lu), à côté de l’horloge de l’en-tête,
  // recalculé toutes les 5 s sans redessiner la page ; l'infobulle dit à quoi sert la relecture.
  function luTexte(lg) { return etat.lu ? TXT[lg].lu(Math.max(0, Math.round((Date.now() - etat.lu) / 1000))) : ""; }
  function periode(lg) {
    var ms = etat.def && etat.def.intervalle, s = Math.round((ms || 0) / 1000);
    return s >= 60 && s % 60 === 0 ? s / 60 + " min" : s + " s";
  }
  function entete(lg) {
    var t = G[lg], x = TXT[lg];
    var role = etat.me ? (ROLES[lg][etat.me.role] || etat.me.role) : "";
    var pastille = etat.alertes ? remplir(t.pastille, { N: esc(nombre(etat.alertes, lg)) }) : "";
    if (pastille && etat.critiques) { pastille = pastille.replace("background:var(--warn)", "background:var(--err)"); }
    return remplir(t.entete, {
      NOM: esc(etat.nom), RESEAU: esc(etat.reseau), BASES: esc(etat.bases === null ? "—" : x.bases(etat.bases)),
      HEURE: esc(horloge(new Date(), lg)), ALERTES_ARIA: esc(x.alertes(etat.alertes)), PASTILLE: pastille,
      COMPTE_ARIA: esc(etat.me ? x.compte(etat.me.username, role) : "")
    }).replace(/(<div class="clock"[^>]*>[\s\S]*?)(<\/div>)/, function (m, a, b) {
      if (!etat.def || !etat.def.intervalle) { return m; }
      // À côté de l'horloge, pas dedans : l'horloge reste la date et l'heure seules.
      return a + b + '<span data-lu title="' + esc(x.luAide(periode(lg))) + '" style="color:var(--mut);font-size:13px;align-self:center">' + esc(luTexte(lg)) + "</span>";
    });
  }
  function bandeau(lg) {
    var t = G[lg], h = heureMinute(etat.recu || new Date());
    var min = etat.recu ? Math.floor((Date.now() - etat.recu.getTime()) / 60000) : 0;
    return remplir(t.injoignable, { RECU: esc(TXT[lg].recu(h, min)), ESSAI: esc(t.essai) }) + remplir(t.perime, { HEURE_RECU: h });
  }

  function blocVisible() {
    var b = document.querySelectorAll("[data-lang]");
    for (var i = 0; i < b.length; i++) { if (!b[i].hidden) { return b[i]; } }
    return null;
  }
  var outils = { esc: esc, nombre: nombre, api: api, langue: langue, horloge: horloge, heureMinute: heureMinute,
    rafraichir: function () { charger(); }, rendre: function () { rendre(); } };

  var rendus = { faits: 0, sautes: 0 }; // compteurs lus par les essais (Vigie.rendus)
  function rendre() {
    var d = etat.def, lg = langue(), vis = blocVisible();
    if (!d || !vis) { return; }
    var actif = document.activeElement && document.activeElement.id, pareil = false;
    document.querySelectorAll("[data-lang] > .app").forEach(function (app) {
      if (app.parentNode !== vis) { app.innerHTML = ""; app.vigieHtml = null; return; }
      var contenu = etat.donnees ? d.contenu(lg, etat.donnees, outils) : "";
      var html = entete(lg) + onglets(lg, d.onglet) + G[lg].menu + "\n" +
        sousOnglets(lg, d.onglet, d.sous, d.eteints ? d.eteints(etat.donnees) : null) +
        '<main class="main wrap">\n' + (etat.muet ? bandeau(lg) + contenu + "</div>" : contenu) + "\n</main>";
      // Rendu partiel (pages qui le demandent, Vigie.page({ partiel: true })) : rien n'est touché si rien n'a
      // changé ; sinon seuls les éléments changés sont remplacés (pas de clignotement, ni d'animation
      // d'entrée rejouée, défilement, saisie et focus gardés). Ces pages se branchent avec des propriétés
      // on… (un nouveau branchement remplace l'ancien).
      if (d.partiel && app.vigieHtml === html) { pareil = true; return; }
      if (d.partiel && app.firstChild) { remplacer(app, html); } else { app.innerHTML = html; }
      app.vigieHtml = d.partiel ? html : null;
    });
    if (pareil) { rendus.sautes++; return; }
    rendus.faits++;
    document.title = etat.nom + " — " + (d.titre[lg] || d.titre.fr);
    brancher(vis, lg);
    if (d.brancher && etat.donnees) { d.brancher(vis.querySelector("main"), etat.donnees, outils); }
    var el = actif && vis.querySelector("#" + CSS.escape(actif));
    if (el) { el.focus(); }
    document.dispatchEvent(new CustomEvent("vigie:rendu"));
  }

  // Remplacement partiel : l'arbre affiché est accordé au nouveau balisage, nœud par nœud ; un nœud égal
  // est gardé tel quel, un nœud d'un autre genre est remplacé, une liste d'enfants de longueur différente
  // est remplacée en entier.
  function remplacer(vieux, html) {
    var t = document.createElement("template"), reste = [], foc = document.activeElement;
    t.innerHTML = html;
    // Ce qui est posé après <main> par la page (dialogue ouvert, annonce, panneau du compte) est gardé.
    while (vieux.childNodes.length > t.content.childNodes.length && vieux.lastChild && vieux.lastChild.nodeType === 1 && vieux.lastChild.nodeName !== "MAIN") {
      reste.unshift(vieux.removeChild(vieux.lastChild));
    }
    accorder(vieux, t.content);
    reste.forEach(function (x) { vieux.appendChild(x); });
    if (foc && foc !== document.activeElement && vieux.contains(foc)) { foc.focus(); }
  }
  function accorder(a, b) {
    var an = Array.prototype.slice.call(a.childNodes), bn = Array.prototype.slice.call(b.childNodes), j;
    if (an.length !== bn.length) { a.replaceChildren.apply(a, bn); return; }
    for (var i = 0; i < an.length; i++) {
      var x = an[i], y = bn[i];
      if (x.isEqualNode(y)) { continue; }
      if (x.nodeType !== y.nodeType || x.nodeName !== y.nodeName) { a.replaceChild(y, x); continue; }
      if (x.nodeType !== 1) { x.nodeValue = y.nodeValue; continue; }
      for (j = x.attributes.length - 1; j >= 0; j--) { if (!y.hasAttribute(x.attributes[j].name)) { x.removeAttribute(x.attributes[j].name); } }
      for (j = 0; j < y.attributes.length; j++) {
        var at = y.attributes[j];
        if (x.getAttribute(at.name) !== at.value) { if (at.namespaceURI) { x.setAttributeNS(at.namespaceURI, at.name, at.value); } else { x.setAttribute(at.name, at.value); } }
      }
      if (x.nodeName === "INPUT") {
        if (x.type === "checkbox" || x.type === "radio") { x.checked = y.hasAttribute("checked"); } else if (x !== document.activeElement) { x.value = y.getAttribute("value") || ""; }
      }
      accorder(x, y);
      if (x.nodeName === "SELECT") {
        var k = 0;
        for (j = 0; j < x.options.length; j++) { if (x.options[j].hasAttribute("selected")) { k = j; } }
        x.selectedIndex = k;
      }
    }
  }

  // Bouton des alertes, compte, « Réessayer ».
  function brancher(vis, lg) {
    var boutons = vis.querySelectorAll(".bar > div:last-child > button");
    if (boutons[1]) { boutons[1].onclick = function () { location.assign("alertes.html"); }; }
    if (boutons[2]) {
      boutons[2].onclick = function (ev) { ev.stopPropagation(); compte(boutons[2], lg); };
    }
    var reessayer = vis.querySelector(".offbar button");
    if (reessayer) { reessayer.onclick = function () { charger(); }; }
  }

  // Panneau du compte (ajout : fait avec le panneau « Affichage »), écrit seulement quand il
  // est ouvert : rien de plus dans la page sinon.
  function compte(bouton, lg) {
    var vieux = document.getElementById("compte-panneau");
    if (vieux) { vieux.parentNode.remove(); bouton.setAttribute("aria-expanded", "false"); return; }
    var x = TXT[lg], role = ROLES[lg][etat.me.role] || etat.me.role;
    var b = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;" +
      "font:600 14px 'IBM Plex Sans',sans-serif;cursor:pointer;background:transparent;color:var(--ink);border:1px solid var(--line)";
    var div = document.createElement("div");
    div.innerHTML = '<div id="compte-panneau" class="menu" role="dialog" aria-label="' + esc(x.compte(etat.me.username, role)) + '">' +
      '<div style="display:flex;align-items:center;justify-content:space-between;gap:12px"><span style="font-family:\'Bricolage Grotesque\',\'IBM Plex Sans\',sans-serif;font-size:17px;font-weight:600">' +
      esc(etat.me.username) + '</span><button type="button" class="x" aria-label="' + x.fermer + '">' +
      '<svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" style="flex:none"><path d="M6 6l12 12M18 6 6 18"/></svg></button></div>' +
      '<p style="margin:0;font-size:13px;color:var(--mut)">' + esc(role) + "</p>" +
      '<a href="' + "compte.html" + '" style="' + b + ';text-decoration:none">' + x.monCompte + "</a>" +
      '<button type="button" style="' + b + '">' + x.sortir + "</button></div>";
    bouton.closest("header").appendChild(div);
    bouton.setAttribute("aria-expanded", "true");
    var fermer = function () { div.remove(); bouton.setAttribute("aria-expanded", "false"); bouton.focus(); document.removeEventListener("keydown", echap); };
    var echap = function (ev) { if (ev.key === "Escape") { fermer(); } };
    document.addEventListener("keydown", echap);
    div.querySelector(".x").addEventListener("click", fermer);
    div.querySelector("#compte-panneau > button").addEventListener("click", function () {
      fetch("/api/v1/auth/logout", { method: "POST", credentials: "same-origin" }).finally(function () { location.assign("connexion.html"); });
    });
    div.querySelector("a").focus();
  }

  // ---- données et relectures
  // Vrai quand la page a un dialogue ouvert (dans main ou après, comme le voile) ou
  // qu'un champ de saisie du bloc de langue visible a le focus.
  function occupe() {
    var m = blocVisible();
    if (!m) { return false; }
    // Seuls les dialogues affichés comptent : le panneau « Affichage » (role=dialog) est toujours dans
    // la page, caché tant qu'il est fermé.
    var d = m.querySelectorAll("dialog[open], [role=dialog], [role=alertdialog]");
    for (var i = 0; i < d.length; i++) { if (!d[i].closest("[hidden]") && d[i].getClientRects().length > 0) { return true; } }
    var a = document.activeElement;
    return !!(a && m.contains(a) && /^(INPUT|TEXTAREA|SELECT)$/.test(a.tagName) && a.type !== "radio" && a.type !== "checkbox");
  }
  // Saisie pas encore enregistrée (brouillon) : une case cochée ou décochée, un bouton radio, un champ
  // tapé puis quitté, un choix de liste qui diffère de ce que la page a écrit (valeur par défaut du
  // balisage). La relecture périodique ne réécrit jamais une page qui en a un : sinon elle remettait
  // l'ancienne valeur et « Enregistrer » envoyait l'ancienne valeur au hub (case « atmosphère » de
  // Calculs GNSS, « Publier la page d'état » du Caster). Une page qui reprend aussitôt une saisie (filtre,
  // recherche) la réécrit dans son balisage au rendu suivant : ce n'est plus un brouillon.
  function brouillon(m) {
    if (!m) { return false; }
    var c = m.querySelectorAll("input, textarea, select");
    for (var i = 0; i < c.length; i++) {
      var x = c[i];
      if (x.disabled) { continue; }
      if (x.tagName === "SELECT") {
        // Liste simple : choix par défaut = dernière option marquée « selected », sinon la première.
        var k = x.options.length ? 0 : -1, j;
        if (x.multiple) { for (j = 0; j < x.options.length; j++) { if (x.options[j].selected !== x.options[j].defaultSelected) { return true; } } continue; }
        for (j = 0; j < x.options.length; j++) { if (x.options[j].defaultSelected) { k = j; } }
        if (x.selectedIndex !== k) { return true; }
        continue;
      }
      if (x.type === "checkbox" || x.type === "radio") { if (x.checked !== x.defaultChecked) { return true; } continue; }
      if (/^(button|submit|reset|hidden|file|image)$/.test(x.type)) { continue; }
      if (x.value !== x.defaultValue) { return true; }
    }
    return false;
  }
  // Plusieurs relectures peuvent être en vol (relecture périodique, rafraichir() après un
  // enregistrement, « Réessayer ») : seule la dernière lancée écrit l'état, rend la page et planifie la
  // suivante. Une réponse plus ancienne (succès ou erreur) est ignorée : elle a pu lire le hub avant
  // un enregistrement et remettrait l'ancien état à l'écran (case décochée après « activé »).
  // Une écriture (POST, PATCH, PUT, DELETE) rend aussi périmée toute relecture partie avant elle ou
  // pendant elle : celle-ci a pu lire le hub avant l'écriture, même si elle est la dernière lancée
  // (la relecture de rafraichir() ne part qu'au retour de l'écriture). Elle est ignorée, et une
  // relecture repart dès la fin des écritures en cours (la page en lance souvent une elle-même :
  // rafraichir() l'annule et la remplace), pour qu'aucune écriture ne laisse la page sans relecture.
  var generation = 0, enVol = false, ecritures = 0, aRelire = false;
  function perimer() { if (enVol) { ++generation; enVol = false; aRelire = true; } }
  function ecriture(faire) {
    ecritures++; perimer();
    var fin = function () {
      ecritures--; perimer();
      if (aRelire && ecritures === 0 && etat.def) { aRelire = false; clearTimeout(etat.minuterie); etat.minuterie = setTimeout(charger, 0); }
    };
    return faire().then(function (j) { fin(); return j; }, function (e) { fin(); throw e; });
  }
  // Appels de la relecture d'une page (d.charger) : toujours des lectures, même en POST (ex. état des
  // disques, POST /api/v1/host/storage {command: status}) ; sinon la relecture se rendrait elle-même
  // périmée et repartirait sans fin.
  function apiLecture(chemin, o) { return api(chemin, Object.assign({}, o || {}, { lecture: true })); }
  // Réponse d'une relecture : vrai si elle peut s'appliquer.
  function aJour(moi) {
    if (moi !== generation) { return false; }
    enVol = false;
    if (ecritures > 0) { aRelire = true; return false; }
    return true;
  }
  // Relecture périodique (minuterie, retour sur l'onglet) : elle seule saute le rendu quand rien n'a
  // changé ou quand une saisie est en cours. Une relecture demandée (ouverture, rafraichir() après un
  // enregistrement, « Réessayer ») rend toujours la page : son message (« enregistré ») doit paraître.
  function relire() { charger(true); }
  function charger(periodique) {
    clearTimeout(etat.minuterie);
    // Onglet caché : aucune relecture (rien à montrer) ; elle repart dès que l'onglet est de nouveau affiché.
    if (document.hidden && etat.donnees) { etat.enAttente = true; return Promise.resolve(); }
    var d = etat.def, moi = ++generation;
    enVol = true;
    return Promise.all([lire("/api/v1/branding/name"), lire("/api/v1/branding"), lire("/api/v1/overview?unacked=true"), d.charger(apiLecture, outils)])
      .then(function (r) {
        if (!aJour(moi)) { return; }
        if (r[0] && typeof r[0].name === "string") { etat.nom = r[0].name; }
        if (r[1] && typeof r[1].tagline === "string") { etat.reseau = r[1].tagline; }
        if (r[2]) {
          var somme = function (o) { return Object.keys(o || {}).reduce(function (s, k) { return s + (Number(o[k]) || 0); }, 0); };
          etat.bases = somme(r[2].bases);
          // « en cours » : ouvertes et pas encore acquittées, comme l'onglet « En cours » de la page
          // Alertes (alerts_unacked, propre au hub C ; alerts_open si le hub ne le donne pas).
          var enCours = r[2].alerts_unacked !== undefined ? r[2].alerts_unacked : r[2].alerts_open;
          etat.alertes = somme(enCours);
          etat.critiques = Number((enCours || {}).critical) || 0;
        }
        // Rien de changé (nom, bandeau, compteurs, données de la page) : la page n'est pas redessinée.
        var sig = null;
        try { sig = JSON.stringify(r); } catch (e) { sig = null; }
        var pareil = periodique === true && sig !== null && sig === etat.sig && !etat.muet && etat.donnees !== null;
        etat.sig = sig; etat.lu = Date.now();
        etat.donnees = r[3]; etat.recu = new Date(); etat.muet = false;
        if (pareil) { rendus.sautes++; tic(); if (d.intervalle) { etat.minuterie = setTimeout(relire, d.intervalle); } return; }
        // Relecture périodique pendant qu'on écrit ou qu'un dialogue est ouvert : les données sont
        // gardées, le rendu attend la relecture suivante (sinon la saisie et le dialogue seraient effacés).
        // Le rendu attendu est gardé pour la relecture suivante (signature oubliée : elle rendra la page).
        if (occupe() || (periodique === true && brouillon(blocVisible()))) { etat.sig = null; etat.minuterie = setTimeout(relire, Math.min(d.intervalle || RELANCE_MS, RELANCE_MS)); return; }
        rendre();
        if (d.intervalle) { etat.minuterie = setTimeout(relire, d.intervalle); }
      }, function (e) {
        if (!aJour(moi)) { return; }
        if (!(e instanceof Muet)) { throw e; }
        etat.muet = !!etat.donnees;
        rendre();
        etat.minuterie = setTimeout(charger, RELANCE_MS);
      });
  }

  function page(def) {
    etat.def = def;
    api("/api/v1/me").then(function (me) {
      etat.me = me;
      return charger();
    }, function (e) {
      // Hub muet dès l'ouverture : rien à montrer, nouvel essai.
      if (e instanceof Muet) { setTimeout(function () { page(def); }, RELANCE_MS); return; }
      throw e;
    });
    // Changement de langue : seul l'attribut « hidden » des deux blocs est suivi (pas celui du panneau
    // « Affichage », que affichage.js règle après chaque rendu).
    var dernier = null;
    var obs = new MutationObserver(function () { var v = blocVisible(); if (v !== dernier) { dernier = v; rendre(); } });
    document.querySelectorAll("[data-lang]").forEach(function (b) { obs.observe(b, { attributes: true, attributeFilter: ["hidden"] }); });
    dernier = blocVisible();
    setInterval(tic, 5000);
    document.addEventListener("visibilitychange", function () {
      if (!document.hidden && etat.enAttente) { etat.enAttente = false; relire(); }
    });
    document.addEventListener("click", function (ev) {
      var p = document.getElementById("compte-panneau");
      if (p && !p.contains(ev.target)) { p.parentNode.remove(); }
    });
  }
  // Horloge de l'en-tête et « mis à jour il y a … », toutes les 5 s, sans redessiner la page.
  function tic() {
    var c = document.querySelector("[data-lang]:not([hidden]) .clock");
    if (!c) { return; }
    var h = horloge(new Date(), langue()), lu = document.querySelector("[data-lang]:not([hidden]) [data-lu]");
    for (var i = 0; i < c.childNodes.length; i++) {
      var n = c.childNodes[i];
      if (n.nodeType === 3 && n.nodeValue.trim()) { if (n.nodeValue !== h) { n.nodeValue = h; } break; }
    }
    if (lu && etat.lu) { var x = luTexte(langue()); if (lu.textContent !== x) { lu.textContent = x; } }
  }

  // ---- Zoom des cartes (svg[data-zoom], dans un cadre [data-zoom-cadre]) : Ctrl + molette et pincement
  // autour du pointeur, glisser pour déplacer une fois zoomée, boutons « + », « − » et « recadrer »
  // (zoomBoutons, au clavier aussi). La molette seule fait défiler la page ; Ctrl + molette hors d'une carte
  // zoome la page comme d'habitude. Les repères (classe « mk ») gardent leur taille à l'écran
  // (appliquerZoom). Le zoom d'une carte est gardé d'un rendu à l'autre tant que sa clé (data-zoom) est la même.
  var ZOOM = {}, BASE = new WeakMap(), ZOOM_MAX = 40;
  function vb(svg) { return svg.getAttribute("viewBox").split(/[\s,]+/).map(Number); }
  function base(svg) { if (!BASE.has(svg)) { BASE.set(svg, vb(svg)); } return BASE.get(svg); }
  function appliquerZoom(svg, v) {
    var b = base(svg), w = Math.min(b[2], Math.max(b[2] / ZOOM_MAX, v[2])), h = w * b[3] / b[2];
    var x = Math.min(b[0] + b[2] - w, Math.max(b[0], v[0])), y = Math.min(b[1] + b[3] - h, Math.max(b[1], v[1]));
    var plein = w >= b[2] - 1e-6, n = [x, y, w, h];
    svg.setAttribute("viewBox", n.map(function (z) { return +z.toFixed(2); }).join(" "));
    // Les repères (classe mk) gardent leur taille à l'écran : réduits d'autant que la carte est
    // agrandie. Écrit ici plutôt que dans hub.css, dont le bloc final n'admet que des règles cursor.
    var k = (w / b[2]).toFixed(4);
    svg.querySelectorAll(".mk").forEach(function (m) {
      m.style.transform = plein ? "" : "scale(" + k + ")";
      m.style.transformBox = plein ? "" : "fill-box";
      m.style.transformOrigin = plein ? "" : "center";
    });
    svg.style.touchAction = plein ? "pan-x pan-y" : "none";
    if (plein) { delete ZOOM[svg.getAttribute("data-zoom")]; } else { ZOOM[svg.getAttribute("data-zoom")] = n; }
    var cadre = svg.closest("[data-zoom-cadre]");
    if (cadre) {
      cadre.querySelectorAll("[data-zoom-x]").forEach(function (el) {
        var px = (Number(el.getAttribute("data-zoom-x")) - x) / w, py = (Number(el.getAttribute("data-zoom-y")) - y) / h;
        el.style.left = (px * 100).toFixed(2) + "%"; el.style.top = (py * 100).toFixed(2) + "%";
        el.style.visibility = px < 0 || px > 1 || py < 0 || py > 1 ? "hidden" : "";
      });
    }
  }
  // Zoom d'un facteur f autour du point (cx, cy) de l'écran (le centre de la carte sans point).
  function zoomer(svg, f, cx, cy) {
    var r = svg.getBoundingClientRect(), v = vb(svg);
    if (!r.width) { return; }
    var fx = cx === undefined ? 0.5 : (cx - r.left) / r.width, fy = cy === undefined ? 0.5 : (cy - r.top) / r.height;
    var w = Math.min(base(svg)[2], Math.max(base(svg)[2] / ZOOM_MAX, v[2] / f)), h = w * v[3] / v[2];
    appliquerZoom(svg, [v[0] + fx * v[2] - fx * w, v[1] + fy * v[3] - fy * h, w, h]);
  }
  function zoomBoutons(lg) {
    var x = lg === "en" ? ["Zoom in", "Zoom out", "Reset the map"] : ["Zoomer", "Dézoomer", "Recadrer la carte"];
    var b = function (action, aria, ico) {
      return '<span role="button" tabindex="0" data-zoom-action="' + action + '" aria-label="' + aria + '" title="' + aria + '" style="display:flex;align-items:center;justify-content:center;width:40px;height:40px;' +
        'border-radius:10px;border:1px solid var(--line);background:var(--p);color:var(--ink);cursor:pointer"><svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round">' + ico + "</svg></span>";
    };
    return '<div style="position:absolute;top:10px;right:10px;display:flex;flex-direction:column;gap:6px">' + b("plus", x[0], '<path d="M12 5v14M5 12h14"/>') + b("moins", x[1], '<path d="M5 12h14"/>') +
      b("recadrer", x[2], '<path d="M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5"/>') + "</div>";
  }
  function carteDe(ev) { return ev.target && ev.target.closest ? ev.target.closest("svg[data-zoom]") : null; }
  var doigts = {}, geste = null, glisse = false;
  document.addEventListener("wheel", function (ev) {
    if (!ev.ctrlKey) { return; }
    var svg = carteDe(ev);
    if (!svg) { return; }
    ev.preventDefault();
    zoomer(svg, Math.exp(-ev.deltaY * 0.0025), ev.clientX, ev.clientY);
  }, { passive: false });
  document.addEventListener("pointerdown", function (ev) {
    var svg = carteDe(ev);
    if (!svg) { return; }
    doigts[ev.pointerId] = [ev.clientX, ev.clientY];
    var ids = Object.keys(doigts);
    glisse = false;
    geste = { svg: svg, depart: [ev.clientX, ev.clientY], d: ids.length === 2 ? Math.hypot(doigts[ids[0]][0] - doigts[ids[1]][0], doigts[ids[0]][1] - doigts[ids[1]][1]) : 0 };
  });
  document.addEventListener("pointermove", function (ev) {
    if (!geste || !doigts[ev.pointerId]) { return; }
    var avant = doigts[ev.pointerId], svg = geste.svg;
    doigts[ev.pointerId] = [ev.clientX, ev.clientY];
    var ids = Object.keys(doigts);
    if (ids.length === 2 && geste.d) {
      var a = doigts[ids[0]], b = doigts[ids[1]], d = Math.hypot(a[0] - b[0], a[1] - b[1]);
      zoomer(svg, d / geste.d, (a[0] + b[0]) / 2, (a[1] + b[1]) / 2);
      geste.d = d; glisse = true;
      return;
    }
    if (Math.hypot(ev.clientX - geste.depart[0], ev.clientY - geste.depart[1]) > 4) { glisse = true; }
    var v = vb(svg);
    if (!glisse || v[2] >= base(svg)[2] - 1e-6) { return; }
    var r = svg.getBoundingClientRect();
    appliquerZoom(svg, [v[0] - (ev.clientX - avant[0]) * v[2] / r.width, v[1] - (ev.clientY - avant[1]) * v[3] / r.height, v[2], v[3]]);
  });
  var lever = function (ev) { delete doigts[ev.pointerId]; if (!Object.keys(doigts).length) { geste = null; } };
  document.addEventListener("pointerup", lever);
  document.addEventListener("pointercancel", lever);
  // Un glissé sur la carte n'est pas un clic sur un repère.
  document.addEventListener("click", function (ev) {
    if (glisse && carteDe(ev)) { ev.stopPropagation(); ev.preventDefault(); }
    glisse = false;
    var bouton = ev.target && ev.target.closest ? ev.target.closest("[data-zoom-action]") : null;
    if (bouton) { actionZoom(bouton); }
  }, true);
  document.addEventListener("keydown", function (ev) {
    var bouton = ev.target && ev.target.closest ? ev.target.closest("[data-zoom-action]") : null;
    if (bouton && (ev.key === "Enter" || ev.key === " ")) { ev.preventDefault(); actionZoom(bouton); }
  });
  function actionZoom(bouton) {
    var cadre = bouton.closest("[data-zoom-cadre]"), svg = cadre && cadre.querySelector("svg[data-zoom]");
    if (!svg) { return; }
    var a = bouton.getAttribute("data-zoom-action");
    if (a === "recadrer") { appliquerZoom(svg, base(svg)); } else { zoomer(svg, a === "plus" ? 1.6 : 1 / 1.6); }
  }
  // Après chaque rendu : le viewBox écrit par la page est le cadre entier ; le zoom gardé y est remis.
  document.addEventListener("vigie:rendu", function () {
    document.querySelectorAll("svg[data-zoom]").forEach(function (svg) {
      BASE.set(svg, vb(svg));
      var z = ZOOM[svg.getAttribute("data-zoom")];
      if (z) { appliquerZoom(svg, z); } else { svg.style.touchAction = "pan-x pan-y"; }
    });
  });

  return { rendus: rendus, zoomBoutons: zoomBoutons, page: page, api: api, ecriture: ecriture, esc: esc, nombre: nombre, Muet: Muet, occupe: occupe, faite: function (n) { return !!FAITES[n]; } };
})();
