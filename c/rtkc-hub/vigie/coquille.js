// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : coquille commune des pages du back-office. Écrit l'en-tête, les onglets,
// les sous-onglets et le bandeau « le hub ne répond plus » (gabarits.js, produit par
// tools/vigie_gabarits.py), remplis avec les données du hub : nom du hub (réglable),
// sous-titre du hub, nombre de bases, heure de l'appareil, alertes ouvertes, compte connecté. Chaque
// page donne ses données et son contenu (Vigie.page) ; la coquille les relit à intervalle régulier et ne
// redessine que ce qui a changé (rendu partiel, docs/hub-c/rendu-partiel.md).
//
// Règle (décision D6 du 16/12/2026) : le gabarit donne le design, les données sont celles du hub.
// Aucune valeur fictive n'est écrite ici. Mode démonstration (décision du propriétaire du 21/12/2026) :
// les bases et rovers fictifs viennent du hub (champ « demo »: true) ; la coquille n'écrit que le
// bandeau qui le dit, en tête de chaque page, tant que le hub en montre (/api/v1/demo/settings).
//
// Le contenu n'est écrit que dans le bloc de la langue affichée (un seul élément par identifiant) ;
// au changement de langue (menu « Affichage »), il passe dans l'autre bloc.
// Session : sans session, la page de connexion ; session finie pendant la visite, la page de
// connexion avec « #expiree » et l'identifiant gardé le temps de l'onglet (sessionStorage).
/* global VIGIE_GABARITS, VIGIE_PAGES, VigieMenus */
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
    "bases/appairages": "appairages.html", "bases/appairages/demandes": "appairages.html#demandes",
    "bases/appairages/auto": "appairages.html#auto", "bases/appairages/invitations": "appairages.html#invitations",
    "banc": "banc.html", "bases/decipede": "decipede.html", "rovers": "rovers.html",
    "carte": "rovers-carte.html", "rovers/moderation": "rovers-moderation.html", "rovers/appareils": "appareils.html",
    "alertes": "alertes.html", "rapports": "rapports.html", "ia": "agents.html", "stats": "statistiques.html",
    "caster": "caster.html", "monitoring/flux": "flux.html", "sessions": "sessions.html", "relais": "transformations.html",
    "vbs": "vbs.html", "moteur/ssr": "ssr.html", "moteur/sources": "ssr.html", "moteur/ginan": "ginan.html", "moteur/ppp": "positions.html",
    "serveur": "serveur.html", "serveur/bascule": "secours.html", "bases/maj": "mises-a-jour.html",
    "serveur/casters": "casters-publics.html", "serveur/resources": "serveur.html#services", "serveur/storage": "disques.html",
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
      bases: function (n) { return nombre(n, "fr") + (n > 1 ? " bases" : " base"); }, surHub: " sur le hub",
      recu: function (h, min) { return "à " + h + (min < 1 ? " (il y a moins d’une minute)" : " (il y a " + min + " min)"); },
      lu: function (s) { return "mis à jour " + (s < 5 ? "à l’instant" : "il y a " + (s < 60 ? s + " s" : Math.floor(s / 60) + " min")); },
      luAide: function (n) { return "Données de la page relues toutes les " + n + " (seulement quand l’onglet est affiché) ; seules les parties qui ont changé sont redessinées (graphiques et cartes au plus une fois par minute)."; },
      monCompte: "Mon compte", sortir: "Se déconnecter", fermer: "Fermer",
      premiereBase: "Ajouter une base réelle", pairer: "Appairer une RTKC Station", source: "Ajouter une source NTRIP", relayer: "Relayer une base distante",
      demo: "Mode démonstration : bases et rovers fictifs. Il s’éteint tout seul à la première vraie base.", eteindre: "Éteindre", fictif: "fictif",
      fictifAide: "Objet fictif du mode démonstration : il n’existe pas et ne se modifie pas.",
      annonce: { normale: function (v) { return "Nouvelle version du hub : " + v + "."; }, securite: function (v) { return "Mise à jour de sécurité du hub : " + v + ", à installer sans attendre."; },
        "defaut-grave": function (v) { return "Défaut grave corrigé dans le hub " + v + " : à installer sans attendre."; },
        main: { securite: function (v) { return "Mise à jour de sécurité du hub : " + v + ". Le code de ce hub a été modifié sur place : à reprendre à la main, sans attendre."; },
          "defaut-grave": function (v) { return "Défaut grave corrigé dans le hub " + v + ". Le code de ce hub a été modifié sur place : à reprendre à la main, sans attendre."; } } },
      annonceLien: "Ouvrir Système › Mises à jour",
      maj: {
        titre: "Mise à jour du hub en cours. N’éteignez pas et ne redémarrez pas la machine.",
        demandee: function (h) { return "Mise à jour du hub demandée à " + h + ". Elle commence dans 5 minutes au plus."; },
        tardive: function (h) { return "Mise à jour du hub demandée à " + h + ", pas commencée : la machine n’a pas pris la demande. Sur la machine : systemctl status rtkc-hub-host.timer"; }, perdue: "La demande est abandonnée : à refaire.",
        etapes: { copie: "Copie de la base", recuperation: "Récupération", preparation: "Préparation", construction: "Construction", redemarrage: "Redémarrage", verification: "Vérification" },
        dit: { copie: "Copie de la base.", recuperation: "Récupération du nouveau code.", preparation: "Préparation.", construction: "Le hub continue de fonctionner pendant la construction.", verification: "La nouvelle version démarre. Vérification." },
        garderPage: "Ne rechargez pas cette page. Elle se reconnecte toute seule.",
        caster: { reste: "Vigie va se couper un court instant. Les rovers du caster restent connectés.", remplace: "Vigie et le caster vont se couper un court instant. Les rovers seront déconnectés, puis pourront se reconnecter.", inconnu: "Vigie va se couper un court instant. Les rovers seront peut-être déconnectés." },
        images: { backoffice: "Hub", caster: "Caster", frontal: "Page d’entrée" }, image: function (n, g, a, b) { return n + " : " + g + " " + a + " sur " + b + "."; }, genres: { compilation: "compilation", assemblage: "assemblage" },
        depuis: function (t) { return "Depuis " + t + "."; }, derniere: function (t) { return " La dernière avait pris " + t + "."; }, courte: "moins d’une minute",
        immobile: function (t, l) { return "Aucune avancée visible depuis " + t + " : une longue compilation peut l’expliquer." + (l ? " Arrêt automatique après " + l + " de construction." : ""); },
        sansNouvelles: function (t) { return "Pas de nouvelles depuis " + t + " : la mise à jour continue peut-être. Pour voir où elle en est, sur la machine : sudo tail /run/rtkc-hub-maj/journal"; },
        redemarre: "Le hub redémarre. Restez sur cette page, elle se reconnecte seule.", muet: "Le hub ne répond pas pour l’instant. Restez sur cette page, elle se reconnecte seule.",
        parti: function (t, avant) { return (avant ? "Vigie ne joint plus le hub depuis " + t + ". Vérifiez d’abord la connexion de cet appareil. Si elle est bonne, dans" : "Le hub n’est pas revenu depuis " + t + ". Dans") + " le dossier du hub, sur la machine : docker compose ps, puis docker compose logs --tail 50 backoffice."; },
        reussie: function (h, t, r) { return "Mise à jour du hub terminée" + h + (t ? ", en " + t : "") + "." + (r ? " Révision en service : " + r + "." : ""); }, recharger: "Recharger la page",
        deja: "Le hub est déjà à jour. Rien n’a été installé, rien n’a été coupé.",
        le: function (j, h) { return (j ? " le " + j : "") + " à " + h; },
        echec: function (e, h) { return "Mise à jour du hub : échec" + h + (e ? ", étape «\u00a0" + e + "\u00a0»" : "") + "."; }, cause: " La cause est dans le compte rendu, ou dans le terminal où elle a été lancée.",
        interrompue: function (e, h) { return "Mise à jour du hub " + (h ? "commencée" + h + ", " : "") + "interrompue" + (e ? " à l’étape «\u00a0" + e + "\u00a0»" : "") + "."; },
        machine: "La machine a redémarré.", avant: "L’ancienne version n’a pas été remplacée.", pendant: "Des services ont pu être remplacés et d’autres non.", apres: "La nouvelle version est installée, mais le caster ou Vigie n’a pas répondu en 3 minutes. Le compte rendu, ou le terminal, dit lequel.",
        apresCoupure: "La nouvelle version est installée ; sa vérification n’a pas été terminée.", illisible: "Suivi de la mise à jour du hub illisible. Voir le compte rendu."
      }
    },
    en: {
      compte: function (n, r) { return "Account: " + n + " (" + r + ")"; },
      alertes: function (n) { return n ? "Alerts: " + n + " active" : "Alerts: none active"; },
      bases: function (n) { return nombre(n, "en") + (n === 1 ? " base" : " bases"); }, surHub: " on the hub",
      recu: function (h, min) { return "at " + h + (min < 1 ? " (less than a minute ago)" : " (" + min + " min ago)"); },
      lu: function (s) { return "updated " + (s < 5 ? "just now" : (s < 60 ? s + " s" : Math.floor(s / 60) + " min") + " ago"); },
      luAide: function (n) { return "Page data re-read every " + n + " (only while the tab is shown); only the parts that changed are redrawn (charts and maps at most once a minute)."; },
      monCompte: "My account", sortir: "Sign out", fermer: "Close",
      premiereBase: "Add a real base", pairer: "Pair an RTKC Station", source: "Add an NTRIP source", relayer: "Relay a remote base",
      demo: "Demo mode: made-up bases and rovers. It turns itself off at the first real base.", eteindre: "Turn off", fictif: "demo",
      fictifAide: "Made-up object of the demo mode: it does not exist and cannot be changed.",
      annonce: { normale: function (v) { return "New hub version: " + v + "."; }, securite: function (v) { return "Hub security update: " + v + ", to install without waiting."; },
        "defaut-grave": function (v) { return "Serious defect fixed in hub " + v + ": to install without waiting."; },
        main: { securite: function (v) { return "Hub security update: " + v + ". The code of this hub was changed locally: to merge by hand, without waiting."; },
          "defaut-grave": function (v) { return "Serious defect fixed in hub " + v + ". The code of this hub was changed locally: to merge by hand, without waiting."; } } },
      annonceLien: "Open System › Updates",
      maj: {
        titre: "Hub update in progress. Do not power off or restart the machine.",
        demandee: function (h) { return "Hub update requested at " + h + ". It starts within 5 minutes."; },
        tardive: function (h) { return "Hub update requested at " + h + ", not started: the machine did not take the request. On the machine: systemctl status rtkc-hub-host.timer"; }, perdue: "The request was dropped: ask again.",
        etapes: { copie: "Database copy", recuperation: "Fetching", preparation: "Preparing", construction: "Building", redemarrage: "Restart", verification: "Checking" },
        dit: { copie: "Copying the database.", recuperation: "Fetching the new code.", preparation: "Preparing.", construction: "The hub keeps working during the build.", verification: "The new version is starting. Checking." },
        garderPage: "Do not reload this page. It will reconnect automatically.",
        caster: { reste: "Vigie will drop out briefly. Rovers on the caster stay connected.", remplace: "Vigie and the caster will drop out briefly. Rovers will be disconnected and can then reconnect.", inconnu: "Vigie will drop out briefly. Rovers may be disconnected." },
        images: { backoffice: "Hub", caster: "Caster", frontal: "Front page" }, image: function (n, g, a, b) { return n + ": " + g + " " + a + " of " + b + "."; }, genres: { compilation: "compiling", assemblage: "assembling" },
        depuis: function (t) { return "Running for " + t + "."; }, derniere: function (t) { return " The last one took " + t + "."; }, courte: "less than a minute",
        immobile: function (t, l) { return "No visible progress for " + t + ": a long compilation can explain it." + (l ? " Building stops automatically after " + l + "." : ""); },
        sansNouvelles: function (t) { return "No news for " + t + ": the update may still be running. To see how far it is, on the machine: sudo tail /run/rtkc-hub-maj/journal"; },
        redemarre: "The hub is restarting. Stay on this page, it reconnects by itself.", muet: "The hub is not answering for now. Stay on this page, it reconnects by itself.",
        parti: function (t, avant) { return (avant ? "Vigie has not reached the hub for " + t + ". First check the connection of this device. If it works, in" : "The hub has not come back for " + t + ". In") + " the hub folder, on the machine: docker compose ps, then docker compose logs --tail 50 backoffice."; },
        reussie: function (h, t, r) { return "Hub update finished" + h + (t ? ", in " + t : "") + "." + (r ? " Revision in service: " + r + "." : ""); }, recharger: "Reload the page",
        deja: "The hub is already up to date. Nothing was installed, nothing was interrupted.",
        le: function (j, h) { return (j ? " on " + j : "") + " at " + h; },
        echec: function (e, h) { return "Hub update failed" + h + (e ? ", step “" + e + "”" : "") + "."; }, cause: " The cause is in the report, or in the terminal it was started from.",
        interrompue: function (e, h) { return "Hub update " + (h ? "started" + h + ", " : "") + "interrupted" + (e ? " at “" + e + "”" : "") + "."; },
        machine: "The machine restarted.", avant: "The previous version was not replaced.", pendant: "Some services may have been replaced and others not.", apres: "The new version is installed, but the caster or Vigie did not answer within 3 minutes. The report, or the terminal, says which.",
        apresCoupure: "The new version is installed; its check was not completed.", illisible: "Hub update tracking unreadable. See the report."
      }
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
    recu: null, muet: false, refuse: false, def: null, minuterie: 0, compteOuvert: false, demo: null };
  function Muet(statut, erreurJson) { this.statut = statut; this.erreurJson = erreurJson === true; }
  function sessionFinie() {
    try { if (etat.me && etat.me.username) { sessionStorage.setItem("rtkc.compte", etat.me.username); } } catch (e) { /* rien */ }
    location.assign("connexion.html" + (etat.me ? "#expiree" : ""));
    return new Promise(function () { /* la page s'en va */ });
  }
  function api(chemin, o) {
    o = o || {};
    var init = { method: o.methode || "GET", credentials: "same-origin", cache: "no-store", headers: { accept: "application/json" } };
    if (o.texte) { init.headers.accept = "text/plain"; }
    if (o.corps !== undefined) { init.headers["content-type"] = "application/json"; init.body = JSON.stringify(o.corps); }
    // En-têtes en plus (ex. Idempotency-Key de l'adoption PPP) ; jamais un identifiant.
    Object.keys(o.entetes || {}).forEach(function (k) { init.headers[k] = String(o.entetes[k]); });
    if (!o.lecture && init.method !== "GET" && init.method !== "HEAD") {
      if (etat.def && etat.def.sous === "vbs.html" && chemin.indexOf("/api/v1/vbs/") === 0) {
        init.headers["X-Vigie-VBS"] = "exploitation";
      }
      var p = ecriture(function () { return appeler(chemin, init, o.texte); });
      if (chemin === "/api/v1/host/request") { p.then(suivreMaj, suivreMaj); }
      return p;
    }
    return appeler(chemin, init, o.texte);
  }
  function appeler(chemin, init, texte) {
    return fetch(chemin, init).then(function (r) {
      if (r.status === 401) { return sessionFinie(); }
      return r.text().then(function (t) {
        if (texte && r.ok) { return t; }
        var j = null;
        try { j = t ? JSON.parse(t) : null; } catch (e) { j = null; }
        // 502, 503, 504 sans réponse JSON du hub : c'est le frontal qui répond, le hub est muet. Avec
        // une réponse d'erreur du hub (champ « code », ex. caster injoignable), c'est une vraie erreur
        // de la route : la page la montre, le hub n'est pas muet.
        if ((r.status === 0 || r.status === 502 || r.status === 503 || r.status === 504) && !(j && typeof j.code === "string")) {
          // Un panneau facultatif peut reconnaître une erreur JSON non codée.
          // Conserver le même signal de coupure pour toutes les autres lectures.
          throw new Muet(r.status, !!(j && typeof j.error === "string" && j.error.trim()));
        }
        if (!r.ok) {
          var err = new Error((j && (langue() === "en" && j.error_en || j.error)) || ("HTTP " + r.status));
          err.statut = r.status; err.code = j && j.code; err.corps = j;
          throw err;
        }
        return j;
      });
    }, function () { throw new Muet(0); });
  }
  function lire(chemin) { return api(chemin).catch(function (e) { if (e instanceof Muet) { throw e; } return null; }); }

  // ---- balisage
  // Un propriétaire de bases ne voit que ses bases, leur signal, leurs rapports de qualité, ses alertes et son compte : les autres
  // pages répondent 403 pour lui (comme le menu de navigation des groupes).
  var PROPRIETAIRE = { "accueil.html": 1, "bases.html": 1, "signal.html": 1, "bases-qualite.html": 1, "alertes.html": 1, "a-faire.html": 1, "comptes.html": 1 };
  function permise(page) { return !(etat.me && etat.me.role === "owner") || PROPRIETAIRE[page] === 1; }
  // Sous-onglets propres au hub C, ajoutés après ceux des gabarits (gabarits.js ne se modifie pas à la main).
  var SOUS_AJOUTES = { "serveur.html": { fr: [["dns-repartition.html", "DNS dynamique"], ["pages-publiques.html", "Pages publiques"]], en: [["dns-repartition.html", "Dynamic DNS"], ["pages-publiques.html", "Public pages"]] } };
  function liensPermis(lg, onglet) {
    var s = G[lg].sous[onglet];
    if (!s) { return permise(onglet) ? [[onglet, ""]] : []; }
    var en_plus = (SOUS_AJOUTES[onglet] || {})[lg] || [];
    var liens = s.liens.concat(en_plus);
    if (onglet === "serveur.html" && etat.me && etat.me.role === "admin") {
      var maj = liens.findIndex(function (l) { return l[0] === "mises-a-jour.html"; });
      liens.splice(maj + 1, 0, ["sauvegarde.html", lg === "en" ? "Backup and restore" : "Sauvegarde et restauration"]);
    }
    // Toute l'IA du hub est sur une seule page, rangée dans Système (les gabarits la mettaient dans Alertes).
    if (onglet === "alertes.html") { liens = liens.filter(function (l) { return l[0] !== "agents.html"; }); }
    if (onglet === "serveur.html") {
      var apres = liens.findIndex(function (l) { return l[0] === "comptes.html"; });
      liens.splice(apres + 1, 0, ["agents.html", lg === "en" ? "AI assistant" : "Assistant IA"]);
    }
    var place = liens.findIndex(function (l) { return l[0] === "casters-publics.html"; });
    var pages = liens.findIndex(function (l) { return l[0] === "pages-publiques.html"; });
    if (place >= 0 && pages > place) { liens.splice(place+1,0,liens.splice(pages,1)[0]); }
    return liens.filter(function (l) { return l[0]!=="ressources.html" && permise(l[0]); })
      .map(function(l){return l[0]==="disques.html"?[l[0],lg==="en"?"Disks":"Disques"]:l;});
  }
  // Le menu lit la même liste que la navigation. La recherche d'une fiche
  // produit uniquement des liens locaux et ne télécharge aucun annuaire.
  function fonctions(bouton, lg) {
    var fr = lg === "fr", role = etat.me.role, equipe = role === "admin" || role === "operator";
    var dlg = document.createElement("dialog"), titre = bouton.textContent;
    var aide = fr ? "Fonction, point de montage ou numéro de rover" : "Function, mountpoint or rover ID";
    dlg.className = "index-fonctions";
    dlg.setAttribute("aria-label", titre);
    dlg.innerHTML = '<div class="index-barre"><input type="search" autofocus autocomplete="off" placeholder="' +
      (fr ? "Rechercher…" : "Search…") + '" aria-label="' + aide + '"><button type="button">' + TXT[lg].fermer +
      '</button></div><p>' + aide + '</p><div class="index-groupes"></div><div class="index-fiches"></div>' +
      '<p role="status" hidden>' + (fr ? "Aucun résultat" : "No results") + '</p>';
    var champ = dlg.querySelector("input"), fiches = dlg.querySelector(".index-fiches"), groupes = dlg.querySelector(".index-groupes");
    function section(nom, items) {
      var liens = items.filter(function (l) { return FAITES[l[0].split("#")[0]]; }).map(function (l) {
        return '<a href="' + esc(l[0]) + '">' + esc(l[1]) + '</a>';
      });
      return liens.length ? '<section><h2>' + esc(nom) + '</h2>' + liens.join("") + '</section>' : "";
    }
    groupes.innerHTML = G[lg].onglets.map(function (g) {
      var items = liensPermis(lg, g[0]).flatMap(function (l) {
        var f = g[0] === "caster.html" && typeof VigieMenus !== "undefined" && VigieMenus.famille(lg, l[0]);
        return f ? [l].concat(f.liens.slice(1)) : [l];
      }).map(function (l) {
        return l[0] === "transformations.html" ? [l[0], l[1] + " RTCM"] : l;
      });
      if (permise("bases-moderation.html") && g[0] === "bases.html") {
        items.push(["bases-moderation.html#bm-regles",fr?"Seuils de déplacement":"Movement limits"]);
      }
      if (g[0] === "bases.html") {
        // Depuis une fiche, ses données RINEX ; ailleurs, la liste pour choisir la base.
        var fiche = /\/base\.html$/.test(location.pathname) && decodeURIComponent(location.hash.slice(1)).split("/")[0];
        items.push(fiche ? ["base.html#" + encodeURIComponent(fiche) + "/rinex", (fr ? "Données RINEX de " : "RINEX data of ") + fiche] :
          ["bases.html#rinex", fr ? "Données RINEX · choisir une base" : "RINEX data · choose a base"]);
      }
      if (g[0] === "serveur.html" && permise("systeme-donnees.html")) {
        items.push(["systeme-donnees.html#enregistrement", fr ? "Enregistrement des mesures des bases · RINEX" : "Recording of base measurements · RINEX"]);
      }
      if (equipe && g[0] === "bases.html") { items.push(["bases.html#relier", fr ? "Relier une base" : "Connect a base"]); }
      if (g[0] === "alertes.html" && permise("alertes-seuils.html")) { items.push(["alertes-seuils.html#escalade", fr ? "Escalade vers une deuxième personne" : "Escalation to a second person"]); }
      if (equipe && g[0] === "caster.html") { items.push(["transformations.html#nouvelle", fr ? "Nouvelle transformation RTCM" : "New RTCM transformation"]); }
      if (role === "admin" && g[0] === "rovers.html") { items.push(["rovers-comptes.html#nouveau", fr ? "Nouveau compte NTRIP" : "New NTRIP account"]); }
      if (g[0] === "serveur.html" && permise("serveur.html")) {
        items.push(["serveur.html#services","Services"],
          ["secours.html#etat",fr?"État et contrôles":"State and controls"]);
      }
      if (equipe && g[0] === "serveur.html") {
        items.push(["agents.html#ia-votre", fr ? "Clé de l’IA" : "AI key"], ["agents.html#exterieures", fr ? "Comptes IA · IA extérieures" : "AI accounts · outside AIs"]);
      }
      if (g[0] === "serveur.html" && role === "admin") {
        items.push(["serveur.html#rapport", fr ? "Rapport technique" : "Technical report"],
          ["serveur.html#nettoyer", fr ? "Nettoyer" : "Clean up"],
          ["serveur.html#redemarrer", fr ? "Redémarrer" : "Restart"]);
      }
      if (g[0] === "serveur.html") {
        if (permise("secours.html")) {
          items.push(["secours.html#bascule", fr ? "Contrôle de bascule" : "Failover checks"],
            ["secours.html#fenetres", fr ? "Fenêtres de maintenance" : "Maintenance windows"]);
        }
        items.push(["compte.html", TXT[lg].monCompte]);
      }
      return section(g[1], items);
    }).join("");
    if (permise("caster.html")) {
      var calculs = [["ssr.html#ssr-detail", fr ? "Sources SSR" : "SSR sources"],
        ["positions.html#ppp-bases", fr ? "PPP des bases" : "Base PPP"],
        ["positions.html#ppp-voisines", fr ? "Contrôle par les voisines" : "Neighbour checks"],
        ["ginan.html#gn-budget", fr ? "Mémoire et cœurs de Ginan" : "Memory and cores for Ginan"],
        ["ssr.html#ssr-combinaison", fr ? "Combinaison SSR" : "SSR combination"]];
      if (equipe) {
        calculs.push(["ssr.html#ssr-form", fr ? "Ajouter une source SSR" : "Add an SSR source"],
          ["ginan.html#gn-reglages", fr ? "Réglages Ginan" : "Ginan settings"]);
      }
      var vbs = [["vbs.html#couverture", fr ? "Couverture VBS" : "VBS coverage"],
        ["vbs.html#zones", fr ? "Taille et forme des tuiles VBS" : "VBS tile size and shape"],
        ["vbs.html#decision", fr ? "Décision VBS" : "VBS decision"]];
      if (equipe && typeof VigieMenus !== "undefined" && VigieMenus.vbsPlus) {
        vbs.push(["vbs-plus.html#vbsp-status", fr ? "État VBS+" : "VBS+ status"],
          ["vbs-plus.html#vbsp-map", fr ? "Carte VBS+" : "VBS+ map"],
          ["vbs-plus.html#vbsp-events", fr ? "Journal VBS+" : "VBS+ log"],
          ["vbs-plus.html#vbsp-settings", fr ? "Réglages VBS+" : "VBS+ settings"]);
      }
      groupes.insertAdjacentHTML("beforeend", section("Caster NTRIP", [
        ["caster.html#acces", fr ? "Accès et sécurité" : "Access and security"],
        ["caster.html#ports", fr ? "Ports et chiffrement" : "Ports and encryption"],
        ["caster.html#sourcetable", "Sourcetable · RTCM"], ["caster.html#limites", fr ? "Limites" : "Limits"],
        ["caster.html#journal", fr ? "Journal" : "Log"],
        ["transformations.html#tr-json", fr ? "Règles RTCM en JSON" : "RTCM rules in JSON"]
      ]) + section(fr ? "SSR et PPP" : "SSR and PPP", calculs) + section(fr ? "Bases virtuelles" : "Virtual bases", vbs) +
        section(fr ? "Météo et ionosphère" : "Weather and ionosphere", [
          ["meteo.html#maitre", fr ? "Tout allumer ou tout éteindre" : "Turn everything on or off"],
          ["meteo.html#open-meteo", "Open-Meteo"],
          ["meteo.html#bases", fr ? "Bases couvertes par la météo" : "Bases covered by weather"],
          ["meteo.html#ionosphere", fr ? "Ionosphère · ROTI et indice Kp" : "Ionosphere · ROTI and Kp index"],
          ["meteo.html#troposphere", fr ? "Troposphère · SINEX-TRO et EPN" : "Troposphere · SINEX-TRO and EPN"]
        ]));
    }
    function cle(s) { return s.toLowerCase().normalize("NFD").replace(/[\u0300-\u036f]/g, ""); }
    champ.addEventListener("input", function () {
      var terme = champ.value.trim(), mots = cle(terme).split(/\s+/);
      groupes.querySelectorAll("section").forEach(function (s) {
        var prefixe = s.querySelector("h2").textContent;
        s.querySelectorAll("a").forEach(function (a) {
          var texte = cle(prefixe + " " + a.textContent);
          a.hidden = !mots.every(function (m) { return texte.includes(m); });
        });
        s.hidden = !s.querySelector("a:not([hidden])");
      });
      var liens = [];
      // « CT01 rinex » mène à la base CT01.
      var rinex = /^(?:rinex\s+(\S+)|(\S+)\s+rinex)$/i.exec(terme);
      if (rinex) { terme = rinex[1] || rinex[2]; }
      if (/^[A-Za-z0-9_.-]{1,100}$/.test(terme) && terme !== "." && terme !== "..") {
        var base = "base.html#" + encodeURIComponent(terme) + "/";
        liens = [[base + "qualite", fr ? "Qualité" : "Quality"], [base + "acces", fr ? "Accès" : "Access"],
          [base + "historique", fr ? "Historique" : "History"], [base + "recepteurs", fr ? "Récepteurs" : "Receivers"],
          [base + "maj", fr ? "Mises à jour" : "Updates"], [base + "rinex", fr ? "Données RINEX" : "RINEX data"]];
        if (rinex) { liens = liens.slice(-1); }
        if (equipe) { liens.push(["acces-stations.html#" + terme, fr ? "Accès de la Station" : "Station access"]); }
      }
      fiches.innerHTML = (/^\d{1,18}$/.test(terme) && permise("rovers.html") ?
        section("Rover", [["rovers.html#" + terme, "Rover " + terme]]) : "") +
        section((fr ? "Ouvrir la base " : "Open base ") + terme, liens);
      dlg.querySelector("[role=status]").hidden = !!(fiches.firstChild || groupes.querySelector("section:not([hidden])"));
      dlg.scrollTop = 0;
    });
    dlg.addEventListener("keydown", function (ev) {
      if (ev.key === "Escape") { ev.preventDefault(); dlg.close(); }
    });
    dlg.addEventListener("click", function (ev) {
      var a = ev.target.closest("a");
      if (a || ev.target.closest("button")) { dlg.close(); }
      if (a && a.href === location.href && a.hash) {
        ev.preventDefault();
        window.dispatchEvent(new Event("hashchange"));
      }
    });
    dlg.addEventListener("close", function () { dlg.remove(); });
    // Le réglage est vérifié à l’ouverture du menu uniquement, sans ralentir la page.
    if (permise("caster.html") && (equipe || role === "viewer") && etat.demo && etat.demo.active === false) {
      lire("/api/v1/vbs/settings").then(function (r) {
        if (!dlg.open || !r || r.administration !== true || !etat.demo || etat.demo.active !== false) { return; }
        groupes.insertAdjacentHTML("beforeend", section(fr ? "Administration VBS" : "VBS administration", [
          ["vbs.html#vbs-bases", fr ? "Bases retenues et écartées du VBS" : "Included and excluded VBS bases"],
          ["vbs.html#vbs-coordinates", fr ? "Références et coordonnées VBS" : "VBS references and coordinates"],
          ["vbs.html#vbs-probes", fr ? "Sondes VBS" : "VBS probes"],
          ["vbs.html#vbs-rovers", fr ? "Rovers VBS" : "VBS rovers"]
        ]));
        if (champ.value) { champ.dispatchEvent(new Event("input")); }
      }).catch(function () { /* la navigation existante reste disponible */ });
    }
    bouton.closest(".app").appendChild(dlg);
    dlg.showModal();
  }

  // Les panneaux sont créés après les réponses du Hub. Positionner la vue
  // une seule fois, sans déplacer le lecteur lors des mises à jour suivantes.
  var viser = location.hash;
  function atteindre() {
    var id = viser.slice(1), vis = blocVisible(), main = vis && vis.querySelector("main");
    if (!main || !id || !etat.donnees) { return; }
    if ((id === "bascule" || id === "fenetres") && !main.querySelector("#"+id)) { return; }
    viser = "";
    if (etat.def.destination) { etat.def.destination(id, main, etat.donnees, outils); }
    if (!/^(?:services|bascule|fenetres|entretien|nettoyer|redemarrer|gn-budget|ppp-bases|ppp-voisines|ssr-combinaison|gn-reglages|ssr-detail|ssr-form|vbsp-(?:status|map|events|settings)|tr-json|couverture|zones|decision)$/.test(id)) { return; }
    var cible = main.querySelector("#" + id + ',section[data-vbs="' + id + '"]');
    if (!cible) { return; }
    var details = cible.closest("details");
    if (details) { details.open = true; cible = details.querySelector("summary"); }
    if (cible.tagName === "SECTION") { cible.tabIndex = -1; }
    cible.focus({ preventScroll: true });
    cible.scrollIntoView({ block: "start" });
  }
  window.addEventListener("hashchange", function () { viser = location.hash; atteindre(); });

  function onglets(lg, actif) {
    var t = G[lg];
    // Index des rubriques (appelé « Fonctions » avant ; « Index » dans les deux langues).
    var index = etat.me ? '<button type="button" class="fonctions" aria-haspopup="dialog">Index</button>' : "";
    return '<nav class="tabs" aria-label="' + t.onglets_aria + '">' + index + t.onglets.filter(function (o) {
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
    if (onglet === "caster.html" && typeof VigieMenus !== "undefined") {
      var famille = VigieMenus.famille(lg, actif);
      if (famille) { actif = famille.page; }
    }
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
      NOM: esc(etat.nom), RESEAU: esc(etat.reseau), // Un propriétaire ne voit que ses bases dans les pages : ce total-ci, de tout le hub, le dit.
      BASES: esc(etat.bases === null ? "—" : x.bases(etat.bases) + (etat.me && etat.me.role === "owner" ? x.surHub : "")),
      HEURE: esc(horloge(new Date(), lg)), ALERTES_ARIA: esc(x.alertes(etat.alertes)), PASTILLE: pastille,
      COMPTE_ARIA: esc(etat.me ? x.compte(etat.me.username, role) : "")
    }).replace(/(<div class="clock"[^>]*>[\s\S]*?)(<\/div>)/, function (m, a, b) {
      if (!etat.def || !etat.def.intervalle) { return m; }
      // À côté de l'horloge, pas dedans : l'horloge reste la date et l'heure seules.
      return a + b + '<span data-lu title="' + esc(x.luAide(periode(lg))) + '" style="color:var(--mut);font-size:13px;align-self:center">' + esc(luTexte(lg)) + "</span>";
    });
  }
  function bandeau(lg) {
    if (!etat.recu) {
      return remplir(G[lg].injoignable, { RECU: lg==="fr" ? "Aucun relevé reçu." : "No reading received.", ESSAI: esc(G[lg].essai) }) + "<div>";
    }
    var t = G[lg], h = heureMinute(etat.recu);
    var min = etat.recu ? Math.floor((Date.now() - etat.recu.getTime()) / 60000) : 0;
    return remplir(t.injoignable, { RECU: esc(TXT[lg].recu(h, min)), ESSAI: esc(t.essai) }) + remplir(t.perime, { HEURE_RECU: h });
  }

  // Bandeau du mode démonstration (discret, juste avant le contenu) ; « Éteindre » pour l'administrateur
  // seulement. Il est posé hors de <main> : les pages relient leurs boutons de <main> par leur place.
  function bandeauDemo(lg) {
    if (!etat.demo || etat.demo.active !== true) { return ""; }
    var x = TXT[lg], admin = etat.me && etat.me.role === "admin";
    var debut = "";
    if (etat.def.sous === "accueil.html" && (admin || (etat.me && etat.me.role === "operator"))) {
      var choix = [["appairages.html", x.pairer], ["bases.html#relier", x.source], ["bases.html#relayer", x.relayer]];
      debut = '<div data-premiere-base style="display:flex;flex-wrap:wrap;align-items:center;gap:0 18px;font-size:14px"><strong>' + esc(x.premiereBase) + "</strong>" +
        choix.map(function (c) {
          return '<a href="' + c[0] + '" style="display:inline-flex;align-items:center;min-height:44px;color:var(--ink);text-decoration:underline;text-underline-offset:3px">' + esc(c[1]) + "</a>";
        }).join("") + "</div>";
    }
    return '<div class="main wrap" style="padding-bottom:0"><div data-demo-bandeau role="status" style="display:flex;flex-wrap:wrap;gap:10px;align-items:center;justify-content:space-between;margin:0;padding:8px 14px;border-radius:10px;' +
      'font-size:13.5px;line-height:1.4;color:var(--ink2);border:1px dashed color-mix(in srgb,var(--warn) 55%,transparent);background:color-mix(in srgb,var(--warn) 8%,transparent)">' +
      "<span>" + esc(x.demo) + "</span>" + (admin ? '<button type="button" data-demo-eteindre style="flex:none;display:inline-flex;align-items:center;min-height:44px;padding:0 16px;border-radius:10px;font:inherit;font-weight:600;cursor:pointer;background:transparent;color:var(--ink);border:1px solid var(--line)">' + esc(x.eteindre) + "</button>" : "") + "</div>" + debut + "</div>";
  }
  // Annonce d'une version publiée du hub (GET /api/v1/host/release, propre au hub C) : administrateur
  // seulement, jaune, ou rouge pour une faille de sécurité ou un défaut grave ; la gravité est aussi écrite
  // dans la phrase. Fond jaune fixe : le ton d'avertissement du thème clair est un brun. Posée hors de <main>, comme le bandeau de démonstration.
  function bandeauVersion(lg) {
    var a = etat.annonce;
    if (!a || typeof a.tag !== "string" || !etat.me || etat.me.role !== "admin") { return ""; }
    var x = TXT[lg], grave = a.severity === "securite" || a.severity === "defaut-grave", c = grave ? "err" : "warn";
    var resume = lg === "en" ? a.en || a.fr : a.fr || a.en;
    return '<div class="main wrap" style="padding-bottom:0"><div data-version-bandeau="' + (grave ? "rouge" : "jaune") + '" role="status" style="display:flex;flex-wrap:wrap;gap:4px 16px;align-items:center;justify-content:space-between;margin:0;padding:8px 14px;border-radius:10px;' +
      "font-size:14px;line-height:1.45;color:var(--ink);border:1px solid var(--" + c + ");border-left-width:6px;background:color-mix(in srgb," + (grave ? "var(--err) 16%" : "#F5C518 32%") + ',transparent)">' +
      '<span style="flex:1 1 280px;min-width:0;overflow-wrap:anywhere"><strong style="font-weight:600">' + esc((grave && a.manual ? x.annonce.main : x.annonce)[grave ? a.severity : "normale"](a.tag.replace(/^v/, ""))) + "</strong>" + (resume ? " " + esc(resume) : "") + "</span>" +
      lienMaj(lg) + "</div></div>";
  }
  // Vers Système › Mises à jour, sauf quand on y est.
  function lienMaj(lg) {
    return etat.def.sous === "mises-a-jour.html" ? "" : '<a href="mises-a-jour.html" style="display:inline-flex;align-items:center;min-height:44px;color:var(--ink);font-weight:600;text-decoration:underline">' + esc(TXT[lg].annonceLien) + "</a>";
  }

  // ---- Mise à jour du hub en cours ou dernière faite (GET /api/v1/host/update-progress, propre au hub C) :
  // administrateur seulement, sur toutes les pages, avec sa propre lecture : toutes les 5 s pendant une mise à
  // jour, 30 s sinon, onglet affiché seulement. Le bandeau s'écrit dans sa zone, hors de <main>, sans toucher à
  // une saisie en cours. Hub muet pendant une mise à jour : le dernier état connu reste, et le silence est dit.
  var maj = { vue: null, recu: 0, muetDepuis: 0, minuterie: 0, html: "", dit: null, gel: "" };
  function majActive() { return !!maj.vue && (maj.vue.etat === "en_cours" || maj.vue.etat === "sans_nouvelles"); }
  // Pourquoi redémarrer, nettoyer… sont grisés : en_cours, sans_nouvelles, demande ; "" : ils ne le sont pas.
  function majGel() { return majActive() ? maj.vue.etat : maj.vue && maj.vue.demande ? "demande" : ""; }
  function garderMaj() {
    try { sessionStorage.setItem("rtkc.maj", JSON.stringify({ compte: etat.me.username, lu: maj.recu, vue: maj.vue })); } catch (e) { /* relu à la page suivante */ }
  }
  function duree(s, lg) {
    var m = Math.floor(s / 60);
    return m < 1 ? TXT[lg].maj.courte : m < 60 ? m + " min" : Math.floor(m / 60) + " h" + (m % 60 ? " " + String(m % 60).padStart(2, "0") + " min" : "");
  }
  function heureDe(iso) { var d = new Date(iso); return isNaN(d.getTime()) ? "" : heureMinute(d); }
  // « à 09:50 » aujourd'hui, sinon « le 20 déc. 2026 à 15:00 ».
  function leDe(iso, lg) {
    var d = new Date(iso || ""), h = heureDe(iso || "");
    return h && TXT[lg].maj.le(d.toDateString() === new Date().toDateString() ? "" : new Intl.DateTimeFormat(lg === "en" ? "en-GB" : "fr-FR", { day: "numeric", month: "short", year: "numeric" }).format(d), h);
  }
  // Résultat déjà fermé, ou réussite de plus d'un jour. Fermé dans ce navigateur si son heure de début permet de
  // le reconnaître, dans cet onglet sinon : le prochain suivi illisible sera montré.
  function majPassee(v) {
    if (/^(reussie|deja_a_jour)$/.test(v.etat) && Date.now() - Date.parse(v.fin) > 86400000) { return true; }
    try { return (v.debut ? localStorage : sessionStorage).getItem("rtkc.maj.fermee") === (v.debut || v.etat); } catch (e) { return false; }
  }
  function bandeauMaj(lg) {
    var v = maj.vue, x = TXT[lg].maj;
    if (!v || !etat.me || etat.me.role !== "admin") { return ""; }
    var plus = (Date.now() - maj.recu) / 1000, e = x.etapes[v.etape], c = "warn", titre, dit = "", detail = [], etapes = "", bouton = "", dem = v.demande || v.perdue;
    var b = function (attr, t) { return '<button type="button" ' + attr + ' style="flex:none;display:inline-flex;align-items:center;min-height:44px;padding:0 16px;border-radius:10px;font:inherit;font-weight:600;cursor:pointer;background:transparent;color:var(--ink);border:1px solid var(--ink)">' + esc(t) + "</button>"; };
    if (majActive()) {
      var muet = maj.muetDepuis ? (Date.now() - maj.muetDepuis) / 1000 : 0;
      titre = x.titre;
      dit = v.etat === "sans_nouvelles" ? x.sansNouvelles(duree(v.silence_s + plus, lg)) : v.etape === "redemarrage" ? x.caster[v.caster] || x.caster.inconnu : x.dit[v.etape] || "";
      if (maj.muetDepuis) { dit = muet >= 300 ? x.parti(duree(muet, lg), !/^(redemarrage|verification)$/.test(v.etape)) : /^(redemarrage|verification)$/.test(v.etape) ? x.redemarre : x.muet; }
      else if (v.etat === "en_cours" && v.etape === "construction") {
        Object.keys(v.images || {}).sort().forEach(function (k) { var i = v.images[k]; detail.push(x.image(x.images[k] || k, x.genres[i[0]] || "", i[1], i[2])); });
        if (v.sans_avance_s + plus >= 600) { detail.push(x.immobile(duree(v.sans_avance_s + plus, lg), v.limite_s ? duree(v.limite_s, lg) : "")); }
      }
      if (!etat.def.progressionMaj && !maj.muetDepuis && /^(construction|redemarrage)$/.test(v.etape)) { dit += " " + x.garderPage; }
      if (typeof v.duree_s === "number") { detail.push(x.depuis(duree(v.duree_s + plus, lg)) + (v.duree_precedente_s ? x.derniere(duree(v.duree_precedente_s, lg)) : "")); }
      var rang = Object.keys(x.etapes).indexOf(v.etape);
      etapes = '<ol data-maj-etapes style="list-style:none;display:flex;flex-wrap:wrap;gap:4px 14px;margin:0;padding:0;font-size:13px">' + Object.keys(x.etapes).map(function (k, i) {
        return "<li" + (i === rang ? ' aria-current="step" style="font-weight:700"' : i < rang ? "" : ' style="color:var(--ink2)"') + ">" + (i < rang ? "✓ " : i === rang ? "▸ " : "○ ") + esc(x.etapes[k]) + "</li>";
      }).join("") + "</ol>";
    } else if (dem) {
      // Relayée en 30 s, prise en 5 minutes : passé 6 minutes, la machine ne répond pas.
      titre = x[Date.now() - Date.parse(dem.requested_at) > 360000 ? "tardive" : "demandee"](heureDe(dem.requested_at));
      if (!v.demande) { dit = x.perdue; bouton = b("data-maj-fermer", TXT[lg].fermer); }
    }
    else if (v.etat === "aucun" || majPassee(v)) { return ""; }
    else {
      if (v.etat === "reussie") { c = "ok"; titre = x.reussie(leDe(v.fin, lg), typeof v.duree_s === "number" ? duree(v.duree_s, lg) : "", (v.rev || "").slice(0, 7)); bouton = b("data-maj-recharger", x.recharger); }
      else if (v.etat === "deja_a_jour") { c = "ok"; titre = x.deja; }
      else if (v.etat === "echec" || v.etat === "interrompue") {
        c = "err"; titre = x[v.etat](e, leDe(v.etat === "echec" ? v.fin : v.debut, lg));
        dit = (v.cause === "redemarrage" ? x.machine + " " : "") + (v.etape === "verification" ? v.etat === "echec" ? x.apres : x.apresCoupure : v.etape === "redemarrage" ? x.pendant : v.etape ? x.avant : "") + (v.etat === "echec" && v.etape !== "verification" ? x.cause : "");
      } else { titre = x.illisible; }
      bouton += b("data-maj-fermer", TXT[lg].fermer);
    }
    var progression = etat.def.progressionMaj ? etat.def.progressionMaj(lg, v, !!maj.muetDepuis) : "";
    return '<div class="main wrap" style="padding-bottom:0">' + progression + '<div data-maj-bandeau="' + (majActive() ? v.etat : dem ? v.demande ? "demandee" : "perdue" : esc(v.etat)) + '" style="display:flex;flex-wrap:wrap;gap:8px 16px;align-items:center;justify-content:space-between;margin:0;padding:12px 14px;border-radius:10px;' +
      "font-size:14px;line-height:1.5;color:var(--ink);border:1px solid var(--" + c + ");border-left-width:6px;background:color-mix(in srgb," + (c === "warn" ? "#F5C518 32%" : "var(--" + c + ") 16%") + ',transparent)">' +
      '<div style="flex:1 1 280px;min-width:0;overflow-wrap:anywhere;display:flex;flex-direction:column;gap:6px"><div role="status"><strong style="font-weight:600">' + esc(titre) + "</strong>" + (dit ? " " + esc(dit) : "") + "</div>" + etapes +
      (detail.length ? '<div data-maj-detail style="font-size:13px">' + esc(detail.join(" ")) + "</div>" : "") + "</div>" + lienMaj(lg) + bouton + "</div></div>";
  }
  // La zone et rien d'autre ; la page entière seulement quand le bandeau paraît ou s'en va.
  function poserMaj() {
    var vis = blocVisible(), z = vis && vis.querySelector("[data-maj-zone]");
    if (!z) { return; }
    var h = bandeauMaj(langue()), bascule = !h !== !maj.html;
    if (h === maj.html) { return; }
    var t = document.createElement("template");
    t.innerHTML = maj.html = h;
    accorder(z, t.content);
    z.closest(".app").vigieHtml = null;
    if (bascule && etat.donnees && !occupe() && !brouillon(vis)) { rendre(true); }
  }
  function suivreMaj() {
    clearTimeout(maj.minuterie);
    if (!etat.me || etat.me.role !== "admin" || document.hidden) { return; }
    var suite = function () { maj.minuterie = setTimeout(suivreMaj, majActive() || maj.vue && maj.vue.demande ? 5000 : 30000); };
    api("/api/v1/host/update-progress").then(function (v) {
      var a = maj.vue || {}, dem = a.demande || a.perdue;
      maj.vue = v && typeof v.etat === "string" ? v : null; maj.recu = Date.now(); maj.muetDepuis = 0;
      // Demande disparue au bout de ses 10 minutes (plus tôt : annulée) sans que rien n'ait commencé : c'est dit.
      if (dem && maj.vue && !majGel() && v.debut === a.debut && Date.now() - Date.parse(dem.requested_at) > 570000) { v.perdue = dem; }
      garderMaj();
    }, function (e) {
      if (e instanceof Muet || e.statut >= 500) { maj.muetDepuis = maj.muetDepuis || Date.now(); } else { maj.vue = null; }
    }).then(function () {
      var avant = maj.dit, gel = maj.gel;
      maj.dit = maj.vue && maj.vue.etat; maj.gel = majGel();
      if (avant === "en_cours" && avant !== maj.dit) { try { sessionStorage.removeItem("rtkc.annonce"); } catch (e) { /* relue dans 5 minutes */ } }
      poserMaj(); suite();
      // Boutons grisés ou rendus, version annoncée peut-être installée : la page est relue une fois.
      if (etat.donnees && (gel !== maj.gel || avant !== maj.dit && etat.def.sous === "mises-a-jour.html")) {
        etat.sig = null; relire();
      }
    });
  }
  // Ouverture d'une page : dernier état lu dans cet onglet montré tout de suite, et relu sauf s'il a moins de 30 s
  // et que rien n'est en cours (pas une requête de plus à chaque page).
  function demarrerMaj() {
    var g = null, age;
    try { g = JSON.parse(sessionStorage.getItem("rtkc.maj")); } catch (e) { /* rien de gardé */ }
    age = g ? Date.now() - g.lu : -1;
    if (g && g.compte === etat.me.username && g.vue && age >= 0 && age < 600000) {
      maj.vue = g.vue; maj.recu = g.lu; maj.dit = g.vue.etat; maj.gel = majGel();
      if (age < 30000 && !majActive() && !g.vue.demande) { maj.minuterie = setTimeout(suivreMaj, 30000 - age); return; }
    }
    suivreMaj();
  }
  // Dernière annonce lue par ce compte dans cet onglet, 5 minutes au plus ; null : à relire.
  function annonceGardee(compte) {
    try {
      var g = JSON.parse(sessionStorage.getItem("rtkc.annonce")), age = Date.now() - g.lu;
      return g.compte === compte && age >= 0 && age < 300000 ? { banner: g.banner } : null;
    } catch (e) { return null; }
  }
  function garderAnnonce(compte, banner) {
    try { sessionStorage.setItem("rtkc.annonce", JSON.stringify({ compte: compte, lu: Date.now(), banner: banner })); } catch (e) { /* relue à la page suivante */ }
    return banner;
  }
  // Mention d'origine des valeurs Open-Meteo (licence CC BY 4.0), la même sur toutes les pages qui montrent une
  // valeur : les deux liens, la taille de la case (`pas` en degrés, 0,1° d'origine) et, si le hub a modifié la
  // valeur, `mention` le dit. `origine` : l'attribution rendue par le hub ; quand le modèle vient du centre
  // européen ECMWF, ses conditions demandent sa propre phrase, avec un lien. Jamais posée sans valeur montrée.
  function attributionMeteo(lg, mention, pas, origine) {
    var en = lg === "en", km = (Number(pas) || 0.1) * 111, t = String(km < 10 ? Math.round(km * 10) / 10 : Math.round(km));
    var lien = function (h, x) { return '<a href="' + h + '" target="_blank" rel="noopener noreferrer" style="text-decoration:underline">' + x + "</a>"; };
    var m = origine && origine.model, modele = m && m.name === "ECMWF" && /^https\W+[a-z.]+\/$/.test(m.url)
      ? lien(esc(m.url), en ? esc(m.text) : "D’après des données et produits du Centre européen pour les prévisions météorologiques à moyen terme (ECMWF)") : "";
    return '<p data-attribution-meteo style="margin:12px 0 0;font-size:12.5px;line-height:1.55;color:var(--mut)">' + lien("https://open-meteo.com/", "Weather data by Open-Meteo.com") + " · licence " +
      lien("https://creativecommons.org/licenses/by/4.0/", "CC BY 4.0") + " · " + (en ? "model values, per cell of about " + t + " km" : "valeurs d’un modèle, par case d’environ " + t.replace(".", ",") + " km") +
      (mention ? " · " + esc(mention) : "") + (modele ? "<br>" + modele : "") + "</p>";
  }
  // Heure d'une analyse météo, « 24/12 10:00 UTC », la même sur toutes les pages (secondes Unix).
  function heureUtc(t) {
    var dt = new Date(Number(t) * 1000);
    if (isNaN(dt.getTime())) { return "—"; }
    var p = function (n) { return String(n).padStart(2, "0"); };
    return p(dt.getUTCDate()) + "/" + p(dt.getUTCMonth() + 1) + " " + p(dt.getUTCHours()) + ":" + p(dt.getUTCMinutes()) + " UTC";
  }
  // Étiquette « fictif » des objets du mode démonstration (pages : Vigie.fictif(lg)).
  function fictif(lg) {
    var x = TXT[lg === "en" ? "en" : "fr"];
    return ' <span class="etq" data-fictif title="' + esc(x.fictifAide) + '" style="font-size:11px;padding:1px 7px;border:1px dashed var(--mut);border-radius:8px;color:var(--mut);white-space:nowrap">' + esc(x.fictif) + "</span>";
  }

  function blocVisible() {
    var b = document.querySelectorAll("[data-lang]");
    for (var i = 0; i < b.length; i++) { if (!b[i].hidden) { return b[i]; } }
    return null;
  }
  var outils = { esc: esc, nombre: nombre, api: api, langue: langue, horloge: horloge, heureMinute: heureMinute,
    rafraichir: function () { charger(); }, rendre: function () { rendre(); }, volet: volet };

  // Licence et code source de la version servie, au bas de chaque page (AGPL-3.0, article 13). /source mène à
  // l'adresse réglée par l'exploitant (HUB_SOURCE_URL).
  function licence(lg) {
    return '<footer class="lic">' + (lg === "en" ? "Free software, AGPL-3.0 licence" : "Logiciel libre, licence AGPL-3.0") + ' · <a href="/source" target="_blank" rel="noopener noreferrer">' +
      (lg === "en" ? "Source code" : "Code source") + "</a></footer>";
  }

  // Compteurs lus par les essais (Vigie.rendus) : rendus faits, relectures sans rendu (rien de changé),
  // relectures dont le rendu attend (saisie ou dialogue en cours),
  // nœuds remplacés par le dernier rendu et en tout.
  var rendus = { faits: 0, sautes: 0, reportes: 0, remplaces: 0, total: 0 };
  // Rendu partiel, pour toutes les pages (plainte du propriétaire du 21/12/2026 : « un rafraîchissement de
  // la page entière alors que ça sert à rien ») : le balisage neuf est accordé à la page affichée, bloc par
  // bloc ; ce qui n'a pas changé n'est pas touché (défilement, focus, saisie, volets ouverts, survol et zoom
  // des cartes gardés). Une relecture périodique dont le balisage est le même ne touche rien du tout, pas
  // même les branchements de la page. Seul le premier rendu écrit tout.
  function rendre(periodique) {
    var d = etat.def, lg = langue(), vis = blocVisible();
    if (!d || !vis) { return; }
    var actif = document.activeElement && document.activeElement.id, pareil = false, n0 = rendus.total;
    document.querySelectorAll("[data-lang] > .app").forEach(function (app) {
      if (app.parentNode !== vis) { if (app.firstChild) { app.innerHTML = ""; } app.vigieHtml = null; return; }
      VOLETS = {}; voletN = 0;
      var contenu = etat.donnees ? d.contenu(lg, etat.donnees, outils) : "";
      if (etat.refuse) {
        contenu = '<div class="ph"><h1>' + esc(d.titre[lg] || d.titre.fr) + '</h1></div><p class="bilan-page" role="status">' +
          (lg === "en" ? "Insufficient permissions to view this page." : "Droits insuffisants pour consulter cette page.") + "</p>";
      }
      var zoneMaj = etat.me && etat.me.role === "admin" ? "<div data-maj-zone>" + (maj.html = bandeauMaj(lg)) + "</div>" : "";
      var html = entete(lg) + onglets(lg, d.onglet) + G[lg].menu + "\n" +
        sousOnglets(lg, d.onglet, d.sous, d.eteints ? d.eteints(etat.donnees) : null) +
        zoneMaj + (maj.html ? "" : bandeauVersion(lg)) + bandeauDemo(lg) + '<main class="main wrap">\n' + (etat.muet ? bandeau(lg) + contenu + "</div>" : contenu) + "\n</main>" + licence(lg);
      // Relecture périodique au même balisage : rien n'est touché. Les pages en rendu partiel d'origine
      // (accueil, bases : Vigie.page({ partiel: true })) sautent aussi un rendu demandé au même balisage.
      if (app.vigieHtml === html && (periodique === true || d.partiel)) { pareil = true; return; }
      accord.periodique = periodique === true; accord.differe = false;
      // Rendu demandé pendant un clic (zoom d'une carte) : les repères sur le chemin de ce clic sont refaits,
      // pas transformés sur place, pour que le clic, qui remonte encore, n'atteigne pas l'action de la vue suivante.
      var evt = window.event;
      accord.chemin = evt && evt.eventPhase > 0 && evt.composedPath ? evt.composedPath() : [];
      if (app.firstChild) { remplacer(app, html); if (!accord.periodique) { remettreChoix(app); } } else { app.innerHTML = html; marquerSvg(app); }
      // Un graphique gardé pour plus tard : la relecture suivante refera la comparaison.
      app.vigieHtml = accord.differe ? null : html;
      accord.chemin = [];
    });
    if (pareil) { rendus.sautes++; return; }
    rendus.faits++;
    rendus.remplaces = rendus.total - n0;
    document.title = etat.nom + " — " + (d.titre[lg] || d.titre.fr);
    remplirVolets(vis);
    brancher(vis, lg);
    if (d.brancher && etat.donnees) { brancherPage(vis.querySelector("main"), function (m) { d.brancher(m, etat.donnees, outils); }); }
    var el = actif && vis.querySelector("#" + CSS.escape(actif));
    if (el && el !== document.activeElement) { el.focus({ preventScroll: true }); }
    document.dispatchEvent(new CustomEvent("vigie:rendu"));
    if (viser) { atteindre(); }
  }

  // Branchements de la page sur une page gardée d'un rendu à l'autre : les écouteurs posés par le
  // branchement précédent sur les éléments du contenu (hors dialogues) sont retirés avant le nouveau, comme
  // si le contenu était neuf (sinon un bouton gardé aurait deux écouteurs, le second avec d'anciennes données).
  var ECOUTES = [];
  function brancherPage(main, faire) {
    ECOUTES.forEach(function (e) { e[0].removeEventListener(e[1], e[2], e[3]); });
    ECOUTES = [];
    if (!main) { return; }
    var proto = EventTarget.prototype, orig = proto.addEventListener;
    proto.addEventListener = function (type, f, o) {
      if (this && this.nodeType === 1 && main.contains(this) && !this.closest("dialog, [role=dialog], [role=alertdialog]")) { ECOUTES.push([this, type, f, o]); }
      return orig.call(this, type, f, o);
    };
    try { faire(main); } finally { proto.addEventListener = orig; }
  }

  // ---- Volets « Voir les données » construits seulement à l'ouverture (Vigie.volet) : le contenu d'un
  // volet fermé n'est pas écrit dans la page (des centaines de lignes de tableau en moins à l'ouverture) ;
  // il l'est à l'ouverture du volet, et réécrit seulement si ses données changent.
  var VOLETS = {}, voletN = 0;
  function signature(t) {
    var h = 2166136261;
    for (var i = 0; i < t.length; i++) { h ^= t.charCodeAt(i); h = Math.imul(h, 16777619); }
    return (h >>> 0).toString(36) + "." + t.length;
  }
  function volet(resume, corps, style) {
    var k = String(voletN++), sig = signature(corps);
    VOLETS[k] = corps;
    return '<details data-volet="' + k + '" data-volet-sig="' + sig + '"' + (style ? ' style="' + style + '"' : "") + ">" + resume + "<div data-volet-corps></div></details>";
  }
  function remplirVolet(d) {
    var c = d.querySelector(":scope > [data-volet-corps]"), sig = d.getAttribute("data-volet-sig");
    if (!c) { return; }
    if (!d.open) { if (c.vigieSig && c.vigieSig !== sig) { c.textContent = ""; c.vigieSig = null; } return; }
    if (c.vigieSig === sig) { return; }
    var html = VOLETS[d.getAttribute("data-volet")];
    if (html === undefined) { return; }
    c.innerHTML = html; c.vigieSig = sig; marquerSvg(c);
  }
  function remplirVolets(vis) { vis.querySelectorAll("details[data-volet]").forEach(remplirVolet); }
  document.addEventListener("toggle", function (ev) {
    var d = ev.target;
    if (d && d.nodeName === "DETAILS" && d.hasAttribute("data-volet")) { remplirVolet(d); if (d.open) { document.dispatchEvent(new CustomEvent("vigie:volet", { detail: d })); } }
  }, true);

  // Remplacement partiel : l'arbre affiché est accordé au nouveau balisage, nœud par nœud ; un nœud égal
  // est gardé tel quel, un nœud d'un autre genre est remplacé ; quand le nombre d'enfants change, les
  // enfants pareils du début et de la fin sont gardés et seul le milieu est remplacé. Une carte ou un
  // graphique (svg) est un bloc : gardé s'il est dessiné pareil (zoom, regroupements gardés), sinon
  // remplacé entier. Un volet garde son état ouvert ou fermé ; son contenu (Vigie.volet) est à part.
  function remplacer(vieux, html) {
    var t = document.createElement("template"), reste = [], foc = document.activeElement;
    t.innerHTML = html;
    // Ce qui est posé après le pied de page par la page (dialogue ouvert, annonce, panneau du compte) est gardé.
    while (vieux.childNodes.length > t.content.childNodes.length && vieux.lastChild && vieux.lastChild.nodeType === 1 && !/^(MAIN|FOOTER)$/.test(vieux.lastChild.nodeName)) {
      reste.unshift(vieux.removeChild(vieux.lastChild));
    }
    accorder(vieux, t.content);
    reste.forEach(function (x) { vieux.appendChild(x); });
    if (foc && foc !== document.activeElement && vieux.contains(foc)) { foc.focus({ preventScroll: true }); }
  }
  var GRAPHE_MS = 60000, accord = { periodique: false, differe: false, chemin: [] };
  function taille(n) { return n.nodeType === 1 ? 1 + n.getElementsByTagName("*").length : 0; }
  function marquerSvg(racine) {
    var l = racine.nodeName === "svg" ? [racine] : racine.querySelectorAll("svg");
    for (var i = 0; i < l.length; i++) { if (l[i].vigieSrc === undefined) { l[i].vigieSrc = l[i].outerHTML; l[i].vigieNeuve = true; l[i].vigiePose = Date.now(); } }
  }
  function mettre(a, y, x) {
    if (x) { rendus.total += taille(x); a.replaceChild(y, x); } else { a.appendChild(y); }
    if (y.nodeType === 1) { marquerSvg(y); }
  }
  function accorder(a, b) {
    var an = Array.prototype.slice.call(a.childNodes), bn = Array.prototype.slice.call(b.childNodes), i;
    if (an.length === bn.length) {
      for (i = 0; i < an.length; i++) { accorderNoeud(a, an[i], bn[i]); }
      return;
    }
    // Nombre d'enfants changé : les enfants du même genre au début et à la fin sont accordés un à un (une
    // ligne ajoutée ne réécrit pas les autres, un champ en cours de saisie reste le même), le milieu remplacé.
    var genre = function (x, y) { return x.nodeType === y.nodeType && x.nodeName === y.nodeName && (x.nodeType !== 1 || x.id === y.id); };
    var d0 = 0, f0 = 0;
    while (d0 < an.length && d0 < bn.length && genre(an[d0], bn[d0])) { d0++; }
    while (f0 < an.length - d0 && f0 < bn.length - d0 && genre(an[an.length - 1 - f0], bn[bn.length - 1 - f0])) { f0++; }
    var apres = f0 ? an[an.length - f0] : null;
    for (i = d0; i < an.length - f0; i++) { rendus.total += taille(an[i]); a.removeChild(an[i]); }
    for (i = d0; i < bn.length - f0; i++) { a.insertBefore(bn[i], apres); if (bn[i].nodeType === 1) { marquerSvg(bn[i]); } }
    for (i = 0; i < d0; i++) { accorderNoeud(a, an[i], bn[i]); }
    for (i = 1; i <= f0; i++) { accorderNoeud(a, an[an.length - i], bn[bn.length - i]); }
  }
  function accorderNoeud(a, x, y) {
    var j;
    if (x.nodeType === 1 && x.id !== y.id) { mettre(a, y, x); return; }
    if (pareilNoeud(x, y)) { return; }
    // Graphique ou carte redessiné au plus une fois par minute par les relectures périodiques (les chiffres
    // et les tableaux suivent chaque relecture) ; un rendu demandé (clic, zoom, enregistrement) le redessine.
    if (x.nodeName === "svg" && y.nodeName === "svg" && accord.periodique && Date.now() - (x.vigiePose || 0) < GRAPHE_MS) { accord.differe = true; return; }
    if (x.nodeType !== y.nodeType || x.nodeName !== y.nodeName) { mettre(a, y, x); return; }
    if (x.nodeName !== "svg" && x.ownerSVGElement && accord.chemin.indexOf(x) >= 0) { mettre(a, y, x); return; }
    // Carte ou graphique redessiné sur place : seuls ses éléments changés le sont (repères déplacés,
    // colonnes) ; les pastilles de regroupement sont refaites et le zoom remis (vigie:rendu).
    if (x.nodeName === "svg") {
      var src = y.outerHTML, couche = x.querySelector(":scope > g[data-amas-couche]"), cn = x.querySelector(":scope > g[data-etiq-couche]");
      if (couche) { x.removeChild(couche); }
      if (cn) { x.removeChild(cn); }
      accorderAttributs(x, y);
      accorder(x, y);
      x.vigieSrc = src; x.vigieNeuve = true; x.vigiePose = Date.now();
      return;
    }
    if (x.nodeType !== 1) { if (x.nodeValue !== y.nodeValue) { x.nodeValue = y.nodeValue; } return; }
    accorderAttributs(x, y);
    if (x.nodeName === "INPUT") {
      if (x.type === "checkbox" || x.type === "radio") { x.checked = y.hasAttribute("checked"); } else if (x !== document.activeElement && x.value !== (y.getAttribute("value") || "")) { x.value = y.getAttribute("value") || ""; }
    }
    if (x.hasAttribute("data-volet-corps")) { return; }
    accorder(x, y);
    if (x.nodeName === "SELECT") {
      var k = 0;
      for (j = 0; j < x.options.length; j++) { if (x.options[j].hasAttribute("selected")) { k = j; } }
      if (x.selectedIndex !== k) { x.selectedIndex = k; }
    }
    if (x.nodeName === "TEXTAREA" && x !== document.activeElement && x.value !== x.defaultValue) { x.value = x.defaultValue; }
  }
  // Rendu demandé (après un clic, un refus, un enregistrement) : les cases, boutons radio et listes gardés
  // reprennent le choix écrit par la page (un choix refusé revient) ; le texte tapé, lui, reste.
  function remettreChoix(app) {
    app.querySelectorAll("main input[type=checkbox], main input[type=radio]").forEach(function (x) {
      var c = x.hasAttribute("checked");
      if (x.checked !== c) { x.checked = c; }
    });
    app.querySelectorAll("main select").forEach(function (x) {
      var k = 0, j;
      for (j = 0; j < x.options.length; j++) { if (x.options[j].hasAttribute("selected")) { k = j; } }
      if (x.selectedIndex !== k) { x.selectedIndex = k; }
    });
  }
  function accorderAttributs(x, y) {
    var j;
    for (j = x.attributes.length - 1; j >= 0; j--) {
      var nom = x.attributes[j].name;
      if (!y.hasAttribute(nom) && !(nom === "open" && x.nodeName === "DETAILS")) { x.removeAttribute(nom); }
    }
    for (j = 0; j < y.attributes.length; j++) {
      var at = y.attributes[j];
      if (at.name === "open" && x.nodeName === "DETAILS") { continue; }
      if (x.getAttribute(at.name) !== at.value) { if (at.namespaceURI) { x.setAttributeNS(at.namespaceURI, at.name, at.value); } else { x.setAttribute(at.name, at.value); } }
    }
  }
  // Nœud affiché pareil au nœud neuf : égal, ou carte (svg) dessinée pareil, ou volet au même contenu
  // (ouvert ou fermé : c'est le choix du lecteur).
  function attrsPareils(x, y) {
    var v = x.nodeName === "DETAILS", nx = x.attributes.length - (v && x.hasAttribute("open") ? 1 : 0), ny = y.attributes.length - (v && y.hasAttribute("open") ? 1 : 0);
    if (nx !== ny) { return false; }
    for (var j = 0; j < y.attributes.length; j++) {
      var at = y.attributes[j];
      if (v && at.name === "open") { continue; }
      if (x.getAttribute(at.name) !== at.value) { return false; }
    }
    return true;
  }
  function pareilNoeud(x, y) {
    if (x.nodeType !== y.nodeType || x.nodeName !== y.nodeName) { return false; }
    if (x.nodeName === "svg") { return x.vigieSrc === y.outerHTML; }
    // Fond de carte (fond-carte.js) : la carte MapLibre posée dedans est gardée telle quelle.
    if (x.nodeType === 1 && x.hasAttribute("data-fond-reel") && y.hasAttribute("data-fond-reel")) { return true; }
    if (x.isEqualNode(y)) { return true; }
    // Sous-arbre qui contient une carte (zoomée, regroupée) ou un volet : comparé à ce qui a été écrit.
    if (x.nodeType !== 1 || (x.nodeName !== "DETAILS" && !x.querySelector("svg, details"))) { return false; }
    if (!attrsPareils(x, y)) { return false; }
    if (x.hasAttribute("data-volet-corps")) { return true; }
    var xc = x.childNodes, yc = y.childNodes;
    if (xc.length !== yc.length) { return false; }
    for (var i = 0; i < xc.length; i++) { if (!pareilNoeud(xc[i], yc[i])) { return false; } }
    return true;
  }


  // Bouton des alertes, compte, « Réessayer ».
  function brancher(vis, lg) {
    var index = vis.querySelector(".tabs .fonctions");
    if (index) { index.onclick = function () { fonctions(index, lg); }; }
    var boutons = vis.querySelectorAll(".bar > div:last-child > button");
    if (boutons[1]) { boutons[1].onclick = function () { location.assign("alertes.html"); }; }
    if (boutons[2]) {
      boutons[2].onclick = function (ev) { ev.stopPropagation(); compte(boutons[2], lg); };
    }
    var reessayer = vis.querySelector(".offbar button");
    if (reessayer) { reessayer.onclick = function () { charger(); }; }
    var demo = vis.querySelector("[data-demo-eteindre]");
    if (demo) {
      demo.onclick = function () {
        demo.disabled = true;
        api("/api/v1/demo/settings", { methode: "PUT", corps: { enabled: false } }).then(function () { charger(); }, function (e) {
          demo.disabled = false;
          console.error("Vigie : mode démonstration non éteint :", e && e.message ? e.message : e);
        });
      };
    }
  }

  // Panneau du compte (ajout : fait avec le panneau « Affichage »), écrit seulement quand il
  // est ouvert : rien de plus dans la page sinon.
  function compte(bouton, lg) {
    var vieux = document.getElementById("compte-panneau");
    if (vieux) { vieux.parentNode.remove(); bouton.setAttribute("aria-expanded", "false"); return; }
    var x = TXT[lg], role = ROLES[lg][etat.me.role] || etat.me.role;
    var b = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;" +
      "font:600 14px Verdana,Geneva,'DejaVu Sans',sans-serif;cursor:pointer;background:transparent;color:var(--ink);border:1px solid var(--line)";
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
  // Mode démonstration : seules les pages qui le demandent (Vigie.page({ demo: true }) : accueil, bases,
  // fiche de base, rovers, carte, sessions, statistiques) reçoivent les objets fictifs ; ailleurs (listes de
  // choix, modération, caster…) ils sont retirés des réponses, pour qu'aucune action ne vise un objet fictif.
  function sansFictif(j) {
    var garder = function (x) { return !(x && typeof x === "object" && x.demo === true); };
    if (Array.isArray(j)) { return j.filter(garder); }
    if (j && typeof j === "object") {
      var lus = Array.isArray(j.items) ? j.items.length : 0;
      Object.keys(j).forEach(function (k) { if (Array.isArray(j[k])) { j[k] = j[k].filter(garder); } });
      // Le total compte aussi les objets fictifs : sans eux, la liste ne doit pas paraître incomplète.
      if (lus && Number.isInteger(j.total)) { j.total -= lus - j.items.length; }
    }
    return j;
  }
  // Le partage se limite à une seule lecture de la page. Une copie permet notamment
  // de filtrer les données fictives sans modifier la réponse utilisée par la navigation.
  function copie(j) { return j && typeof j === "object" ? JSON.parse(JSON.stringify(j)) : j; }
  function apiLecture(partage, chemin, o) {
    var p = !o && partage[chemin] ? partage[chemin].then(copie) : api(chemin, Object.assign({}, o || {}, { lecture: true }));
    return etat.def && etat.def.demo === true ? p : p.then(sansFictif);
  }
  // En cas d'attente, seuls les liens autorisés sont disponibles. Aucun compteur
  // provisoire, aucune action sur le hub avant l'arrivée des données de la page.
  function navigationInitiale(moi, demo) {
    var vis = blocVisible(), app = vis && vis.querySelector(".app");
    if (moi !== generation || !enVol || !etat.me || !app || app.firstChild) { return; }
    var lg = langue(), fr = lg === "fr";
    var prefixe = demo && demo.active ? (fr ? "Démonstration" : "Demo") : "RTKC Hub";
    app.innerHTML = '<header class="top" data-attente><div class="wrap"><div class="bar" role="status">' +
      prefixe + (fr ? " · Chargement…" : " · Loading…") + "</div>\n" + onglets(lg, etat.def.onglet) + "</div></header>";
    if (etat.def.attente) {
      app.insertAdjacentHTML("beforeend", '<div class="main wrap" data-patience role="status">' + etat.def.attente(lg) + "</div>");
      document.dispatchEvent(new Event("vigie:attente"));
    }
    brancher(vis, lg);
  }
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
  // moiP (ouverture seulement) : lecture du compte (/api/v1/me) partie en même temps que les données de
  // la page, au lieu d'avant elles (une attente en série de moins à chaque changement de page) ; la page
  // n'est dessinée qu'avec le compte, comme avant.
  function charger(periodique, moiP) {
    clearTimeout(etat.minuterie);
    // Onglet caché : aucune relecture (rien à montrer) ; elle repart dès que l'onglet est de nouveau affiché.
    if (document.hidden && etat.donnees) { etat.enAttente = true; return Promise.resolve(); }
    var d = etat.def, moi = ++generation;
    enVol = true;
    var partage = Object.create(null);
    if (moiP) {
      partage["/api/v1/me"] = moiP;
      moiP = moiP.catch(function (e) { throw new CompteIllisible(e); }).then(function (me) {
        etat.me = me;
        if (me && me.role === "admin") { demarrerMaj(); }
        // Liens du menu réservés à un rôle (menus-ajoutes.js) : connus avant le premier rendu.
        if (typeof VigieMenus !== "undefined" && VigieMenus) { VigieMenus.reseau(me); }
        return me;
      });
    }
    // À chaque lecture, lancer les requêtes communes avant celles de la page.
    var lc = function (chemin) {
      var p = api(chemin);
      partage[chemin] = p;
      return p.catch(function (e) { if (e instanceof Muet) { throw e; } return null; });
    };
    var nom = lc("/api/v1/branding/name"), bandeau = lc("/api/v1/branding"), resume = lc("/api/v1/overview?unacked=true"), demo = lc("/api/v1/demo/settings");
    // Annonce d'une version du hub : lue pour l'administrateur seulement, et gardée 5 minutes dans l'onglet
    // (la machine ne relit le dépôt que toutes les 5 minutes) : pas une requête de plus à chaque page.
    // Mises à jour (annonceDirecte) et une relecture demandée la relisent toujours. Une erreur, même un hub muet, n'ôte que le bandeau ; une réponse lente
    // ne retarde pas la page : le bandeau est posé quand elle arrive (poserAnnonce).
    var version = null;
    function lireVersion() { if (!version) { version = api("/api/v1/host/release"); } return version; }
    var annonce = (moiP || Promise.resolve(etat.me)).then(function (me) {
      if (!me || me.role !== "admin") { return null; }
      var g = d.annonceDirecte || (!moiP && periodique !== true) ? null : annonceGardee(me.username);
      if (g) { return g.banner; }
      return lireVersion().then(function (j) { return garderAnnonce(me.username, j && j.banner || null); });
    }).catch(function () { return null; });
    // Le paramètre unacked ajoute uniquement le champ alerts_unacked au même bilan.
    partage["/api/v1/overview"] = partage["/api/v1/overview?unacked=true"];
    if (moiP) {
      // Ne pas faire clignoter une barre provisoire si tout est déjà arrivé.
      var delai = new Promise(function (fin) { setTimeout(fin, 80); });
      Promise.all([moiP, demo, delai]).then(function (r) { navigationInitiale(moi, r[1]); }, function () { /* traité ci-dessous */ });
    }
    function lirePage(chemin, o) { if (chemin === "/api/v1/host/release" && !o) { return lireVersion().then(copie); } return apiLecture(partage, chemin, o); }
    var TARD = {}, recue = TARD;
    annonce.then(function (b) { recue = b; });
    // Partage gardé jusqu'à la fin des lectures de la page : si le hub se tait avant, une page encore en
    // train de lire ne lui redemande pas le bilan déjà refusé.
    var lue = Promise.resolve(d.charger(lirePage, outils)), oublier = function () { partage = Object.create(null); };
    lue.then(oublier, oublier);
    return Promise.all([nom, bandeau, resume, lue, demo, moiP]).then(function (r) {
      // Pas encore reçue : la page garde l'annonce qu'elle avait, et la nouvelle est posée à son arrivée.
      if (recue === TARD) {
        var g = moiP && !d.annonceDirecte && etat.me ? annonceGardee(etat.me.username) : null;
        annonce.then(function (b) { poserAnnonce(moi, b); });
        r.splice(5, 0, g ? g.banner : etat.annonce);
      } else { r.splice(5, 0, recue); }
      return r;
    })
      .then(function (r) {
        if (!aJour(moi)) { return; }
        r.pop();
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
        etat.demo = r[4] && typeof r[4] === "object" ? r[4] : null;
        etat.annonce = r[5] && typeof r[5] === "object" ? r[5] : null;
        etat.donnees = r[3]; etat.recu = new Date(); etat.muet = false; etat.refuse = false;
        if (pareil) { rendus.sautes++; tic(); if (d.intervalle) { etat.minuterie = setTimeout(relire, d.intervalle); } return; }
        // Relecture périodique pendant qu'on écrit ou qu'un dialogue est ouvert : les données sont
        // gardées, le rendu attend la relecture suivante (sinon la saisie et le dialogue seraient effacés).
        // Le rendu attendu est gardé pour la relecture suivante (signature oubliée : elle rendra la page).
        // Si l'index a été ouvert pendant le chargement, le fermer rend la page
        // aussitôt avec les données reçues, sans relancer les lectures.
        if (moiP && attendreIndex(moi)) { return; }
        if (occupe() || (periodique === true && brouillon(blocVisible()))) { rendus.reportes++; etat.sig = null; etat.minuterie = setTimeout(relire, Math.min(d.intervalle || RELANCE_MS, RELANCE_MS)); return; }
        rendre(periodique === true);
        if (d.intervalle) { etat.minuterie = setTimeout(relire, d.intervalle); }
      }, function (e) {
        // À l'ouverture, une erreur des données attend le compte : la page est dessinée avec lui, comme
        // avant ; un compte illisible l'emporte (rien n'est dessiné, comme avant).
        if (moiP && !(e instanceof CompteIllisible)) { return moiP.then(function () { return echec(moi, e); }, function (f) { return echec(moi, f); }); }
        return echec(moi, e);
      });
  }
  // Annonce arrivée après la page : mêmes précautions qu'une relecture périodique (saisie en cours, dialogue).
  function poserAnnonce(moi, a) {
    a = a && typeof a === "object" ? a : null;
    if (moi !== generation || JSON.stringify(a) === JSON.stringify(etat.annonce || null)) { return; }
    etat.annonce = a; etat.sig = null;
    if (!etat.donnees) { return; }
    if (occupe() || brouillon(blocVisible())) {
      rendus.reportes++;
      clearTimeout(etat.minuterie);
      etat.minuterie = setTimeout(relire, RELANCE_MS);
      return;
    }
    rendre(true);
  }
  function attendreIndex(moi, erreur) {
    var vis = blocVisible(), dlg = vis && vis.querySelector("[data-attente] ~ dialog.index-fonctions[open]");
    if (!dlg) { return false; }
    rendus.reportes++;
    dlg.addEventListener("close", function () {
      if (moi !== generation) { return; }
      rendre();
      if (erreur) { etat.minuterie = setTimeout(charger, RELANCE_MS); }
      else if (etat.def.intervalle) { etat.minuterie = setTimeout(relire, etat.def.intervalle); }
    }, { once: true });
    return true;
  }
  function echec(moi, e) {
    if (!aJour(moi)) { return; }
    // Si le hub redémarre, la première erreur peut venir du compte ou d’une
    // lecture parallèle. Reprendre le chargement sans doubler les minuteries.
    if (!etat.me && (e instanceof Muet || (e instanceof CompteIllisible && e.cause instanceof Muet))) {
      var vis = blocVisible(), app = vis && vis.querySelector(".app");
      if (etat.def.progressionMaj && app && !app.firstChild) {
        var attente = etat.def.progressionMaj(langue(), null, true);
        if (attente) { app.innerHTML = '<div class="main wrap" role="status">' + attente + "</div>"; }
      }
      etat.minuterie = setTimeout(function () { charger(false, api("/api/v1/me")); }, RELANCE_MS);
      return;
    }
    if (e instanceof CompteIllisible) { throw e.cause; }
    // Une adresse ouverte directement peut ne pas être autorisée pour ce compte.
    var gestion = document.querySelector(".app.pages-hub");
    if (gestion && e.statut === 403 && !etat.donnees) {
      etat.refuse = true; etat.muet = false;
      if (!attendreIndex(moi)) { rendre(); }
      return;
    }
    if (!(e instanceof Muet)) { throw e; }
    etat.muet = !!etat.donnees || !!etat.def.attente || !!gestion;
    if (attendreIndex(moi, true)) { return; }
    rendre();
    etat.minuterie = setTimeout(charger, RELANCE_MS);
  }

  function CompteIllisible(cause) { this.cause = cause; }
  function page(def) {
    etat.def = def;
    // Compte et données de la page lus ensemble (voir charger) ; hub muet dès l'ouverture : rien à
    // montrer, nouvel essai.
    charger(false, api("/api/v1/me"));
    // Changement de langue : seul l'attribut « hidden » des deux blocs est suivi (pas celui du panneau
    // « Affichage », que affichage.js règle après chaque rendu).
    var dernier = null;
    var obs = new MutationObserver(function () { var v = blocVisible(); if (v !== dernier) { dernier = v; rendre(); } });
    document.querySelectorAll("[data-lang]").forEach(function (b) { obs.observe(b, { attributes: true, attributeFilter: ["hidden"] }); });
    dernier = blocVisible();
    setInterval(function () { tic(); poserMaj(); }, 5000);
    document.addEventListener("visibilitychange", function () {
      if (!document.hidden) { suivreMaj(); }
      if (!document.hidden && etat.enAttente) { etat.enAttente = false; relire(); }
    });
    document.addEventListener("click", function (ev) {
      var p = document.getElementById("compte-panneau");
      if (p && !p.contains(ev.target)) { p.parentNode.remove(); }
      var fermer = function () { try { (maj.vue.debut ? localStorage : sessionStorage).setItem("rtkc.maj.fermee", maj.vue.debut || maj.vue.etat); } catch (e) { maj.vue = null; } };
      // Recharger suffit : le résultat est lu, il ne revient pas sur la page rechargée.
      if (ev.target.closest && ev.target.closest("[data-maj-recharger]")) { fermer(); location.reload(); return; }
      if (ev.target.closest && ev.target.closest("[data-maj-fermer]")) {
        if (maj.vue.perdue) { maj.vue.perdue = null; garderMaj(); }
        else { fermer(); }
        poserMaj();
        var titre = blocVisible().querySelector("main h1");
        if (titre) { titre.tabIndex = -1; titre.focus({ preventScroll: true }); }
      }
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

  // ---- Zoom des cartes (svg[data-zoom], dans un cadre [data-zoom-cadre]) : molette (avec ou sans Ctrl)
  // et pincement autour du pointeur, glisser pour déplacer une fois zoomée, boutons « + », « − » et
  // « recadrer » (zoomBoutons, au clavier aussi). Décision du propriétaire du 21/12/2026 : la molette seule
  // zoome la carte sous le pointeur. Garde-fou : carte entièrement dézoomée, la molette vers le bas (sans
  // Ctrl) n'est pas retenue et la page défile, pour ne jamais piéger le défilement. Hors d'une carte, la
  // molette fait défiler la page et Ctrl + molette zoome la page comme d'habitude. Au doigt, un seul doigt
  // fait défiler la page tant que la carte n'est pas zoomée (touch-action), le pincement zoome. Les repères (classe « mk ») gardent leur taille à l'écran
  // (appliquerZoom). Le zoom d'une carte est gardé d'un rendu à l'autre tant que sa clé (data-zoom) est la même.
  var ZOOM = {}, BASE = new WeakMap(), ZOOM_MAX = 40;
  function cadreEcrit(svg) {
    var m = /^<svg[^>]*\sviewBox="([^"]*)"/.exec(svg.vigieSrc);
    return m ? m[1].split(/[\s,]+/).map(Number) : vb(svg);
  }
  function vb(svg) { return svg.getAttribute("viewBox").split(/[\s,]+/).map(Number); }
  function base(svg) { if (!BASE.has(svg)) { BASE.set(svg, vb(svg)); } return BASE.get(svg); }
  function appliquerZoom(svg, v) {
    var b = base(svg), w = Math.min(b[2], Math.max(b[2] / ZOOM_MAX, v[2])), h = w * b[3] / b[2];
    var x = Math.min(b[0] + b[2] - w, Math.max(b[0], v[0])), y = Math.min(b[1] + b[3] - h, Math.max(b[1], v[1]));
    var plein = w >= b[2] - 1e-6, n = [x, y, w, h];
    svg.setAttribute("viewBox", n.map(function (z) { return +z.toFixed(2); }).join(" "));
    // Les repères (classe mk) gardent leur taille à l'écran : réduits d'autant que la carte est
    // agrandie. Écrit ici plutôt que dans hub.css, dont le bloc final n'admet que des règles cursor.
    // Un repère qui donne son point d'ancrage (data-amas-x, data-amas-y) est réduit autour de ce point :
    // son étiquette ne le déplace plus (avant : centre de la boîte entière, étiquette comprise).
    var k = (w / b[2]).toFixed(4);
    svg.querySelectorAll(".mk").forEach(function (m) {
      var ax = m.getAttribute("data-amas-x"), ay = m.getAttribute("data-amas-y");
      if (ax !== null && ay !== null) {
        m.style.transform = plein ? "" : "translate(" + ax + "px," + ay + "px) scale(" + k + ") translate(" + (-ax) + "px," + (-ay) + "px)";
        m.style.transformBox = plein ? "" : "view-box";
        m.style.transformOrigin = plein ? "" : "0 0";
        return;
      }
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
    amas(svg);
    // Une page peut relire des données plus fines pour la partie vue (carte des rovers d'un grand réseau).
    svg.dispatchEvent(new CustomEvent("vigie:zoom", { bubbles: true, detail: { vb: n, base: b, plein: plein } }));
  }
  // Zoom d'un facteur f autour du point (cx, cy) de l'écran (le centre de la carte sans point).
  function zoomer(svg, f, cx, cy) {
    var r = svg.getBoundingClientRect(), v = vb(svg);
    if (!r.width) { return; }
    var fx = cx === undefined ? 0.5 : (cx - r.left) / r.width, fy = cy === undefined ? 0.5 : (cy - r.top) / r.height;
    var w = Math.min(base(svg)[2], Math.max(base(svg)[2] / ZOOM_MAX, v[2] / f)), h = w * v[3] / v[2];
    appliquerZoom(svg, [v[0] + fx * v[2] - fx * w, v[1] + fy * v[3] - fy * h, w, h]);
  }
  // ---- Regroupement des repères (carte peu chargée) : sur une carte svg[data-zoom][data-amas], les repères
  // qui se toucheraient à l'écran (classe « mk », data-amas-x/y : leur point, data-amas-r : leur rayon,
  // data-amas-n : leurs bases, data-amas-mu : leurs muettes) sont remplacés par une pastille qui les compte,
  // recalculée à chaque zoom et à chaque rendu. Un clic sur une pastille zoome sur ses repères ; s'ils sont
  // au même endroit (le zoom ne les séparerait pas), une petite liste laisse choisir. Aucune animation.
  // Les étiquettes (data-amas-etiq) ne sont écrites que là où elles ne chevauchent rien.
  function rayon(n) { return Math.min(30, 10 + 2.2 * Math.log2(Math.max(1, n))); }
  function f1(v) { return +v.toFixed(2); }
  // Rond d'un groupe : anneau vert, arc rouge pour la part des muettes, nombre au centre (u : unités de la
  // carte par pixel de dessin, 1 sans zoom).
  function rond(cx, cy, n, mu, R, u, cls) {
    var o = ['<circle' + (cls ? ' class="' + cls + '"' : "") + ' cx="' + f1(cx) + '" cy="' + f1(cy) + '" r="' + f1(R) + '" stroke-width="' + f1(3 * u) + '" style="fill:var(--p);stroke:var(--ok)' + (cls ? ";" : "") + '"/>'];
    if (mu) {
      var f = Math.max(mu / n, 0.08), sw = ' fill="none" stroke-width="' + f1(5 * u) + '" style="stroke:var(--err)"/>';
      if (f >= 0.999) {
        o.push('<path d="M' + f1(cx - R) + " " + f1(cy) + "a" + f1(R) + " " + f1(R) + " 0 1 0 " + f1(2 * R) + " 0a" + f1(R) + " " + f1(R) + " 0 1 0 " + f1(-2 * R) + ' 0"' + sw);
      } else {
        var a0 = -Math.PI / 2, a1 = a0 + f * 2 * Math.PI;
        o.push('<path d="M' + f1(cx + R * Math.cos(a0)) + " " + f1(cy + R * Math.sin(a0)) + "A" + f1(R) + " " + f1(R) + " 0 " + (f > 0.5 ? 1 : 0) + " 1 " + f1(cx + R * Math.cos(a1)) + " " + f1(cy + R * Math.sin(a1)) + '"' + sw);
      }
    }
    var fs = (n < 100 ? 14 : 12) * u;
    o.push('<text x="' + f1(cx) + '" y="' + f1(cy + fs * 0.36) + '" text-anchor="middle" font-family="IBM Plex Mono" font-weight="600" font-size="' + f1(fs) + '" style="fill:var(--ink);pointer-events:none">' + n + "</text>");
    return o.join("");
  }
  var AMAS = new WeakMap(), ECART = 22;
  function amas(svg) {
    if (!svg.hasAttribute("data-amas")) { return; }
    var r = svg.getBoundingClientRect(), v = vb(svg), b = base(svg);
    if (!r.width || !r.height) { return; }
    var kp = Number(svg.getAttribute("data-amas")) || 1, px = r.width / v[2], ech = r.width / b[2];
    var els = svg.querySelectorAll(".mk[data-amas-x]"), it = [];
    els.forEach(function (el) {
      var x = Number(el.getAttribute("data-amas-x")), y = Number(el.getAttribute("data-amas-y"));
      it.push({ el: el, x: x, y: y, sx: (x - v[0]) * px, sy: (y - v[1]) * px, r: (Number(el.getAttribute("data-amas-r")) || 6) * ech,
        n: Number(el.getAttribute("data-amas-n")) || 1, mu: Number(el.getAttribute("data-amas-mu")) || 0, seul: el.hasAttribute("data-amas-seul") });
    });
    // Groupes : chaque repère rejoint le premier groupe qu'il toucherait, les plus gros d'abord ; puis les
    // groupes qui se touchent encore sont réunis, jusqu'à ce qu'aucun ne touche un autre.
    var gs = [];
    var R = function (g) { return g.m.length > 1 ? rayon(g.n) * kp * ech : g.m[0].r; };
    var centre = function (g) {
      var sx = 0, sy = 0;
      g.m.forEach(function (q) { sx += q.sx; sy += q.sy; });
      g.sx = sx / g.m.length; g.sy = sy / g.m.length;
    };
    // Écart minimal entre deux repères vus : 22 px (carte aérée, chaque repère facile à viser).
    var touche = function (a, c) { return Math.hypot(a.sx - c.sx, a.sy - c.sy) < R(a) + R(c) + ECART; };
    it.slice().sort(function (a, c) { return c.n - a.n; }).forEach(function (q) {
      if (q.seul) { return; }
      var g = { m: [q], n: q.n, mu: q.mu, sx: q.sx, sy: q.sy };
      gs.push(g);
    });
    for (var tour = 0; tour < 8; tour++) {
      var cell = 2 * rayon(it.reduce(function (s, q) { return s + q.n; }, 0)) * kp * ech + ECART, grille = {}, fusion = false;
      gs.forEach(function (g) { if (g.mort) { return; } var c = Math.floor(g.sx / cell) + "," + Math.floor(g.sy / cell); (grille[c] = grille[c] || []).push(g); });
      gs.forEach(function (g) {
        if (g.mort) { return; }
        var cx = Math.floor(g.sx / cell), cy = Math.floor(g.sy / cell);
        for (var i = -1; i <= 1; i++) {
          for (var j = -1; j <= 1; j++) {
            (grille[(cx + i) + "," + (cy + j)] || []).forEach(function (h) {
              if (h === g || h.mort || g.mort || !touche(g, h)) { return; }
              g.m = g.m.concat(h.m); g.n += h.n; g.mu += h.mu; h.mort = true; fusion = true;
              centre(g);
            });
          }
        }
      });
      gs = gs.filter(function (g) { return !g.mort; });
      if (!fusion) { break; }
    }
    // Repères seuls visibles, repères groupés cachés (gardés pour la liste et le clic).
    var seuls = new Set();
    gs.forEach(function (g) { if (g.m.length === 1) { seuls.add(g.m[0]); } });
    it.forEach(function (q) {
      var vis = q.seul || seuls.has(q) ? "" : "hidden";
      if (q.el.style.visibility !== vis) { q.el.style.visibility = vis; }
    });
    var couche = svg.querySelector("g[data-amas-couche]");
    if (!couche) { svg.insertAdjacentHTML("beforeend", "<g data-amas-couche></g>"); couche = svg.lastElementChild; } else if (couche !== svg.lastElementChild) { svg.appendChild(couche); }
    var u = kp * v[2] / b[2], lg = langue(), o = [], liste = [], quoi = svg.getAttribute("data-amas-quoi");
    gs.forEach(function (g) {
      if (g.m.length < 2) { return; }
      liste.push(g);
      var cx = v[0] + g.sx / px, cy = v[1] + g.sy / px, nom;
      if (svg.hasAttribute("data-rv-local")) { nom = lg === "en" ? g.n + " rovers here, choose a session" : g.n + " rovers ici, choisir une session"; }
      else { nom = quoi === "rovers" ? (lg === "en" ? g.n + " rovers here: zoom in" : g.n + " rovers ici : zoomer") : lg === "en" ? g.n + " bases here: zoom in" : g.n + " bases ici : zoomer"; }
      o.push('<g class="amas" data-amas-i="' + (liste.length - 1) + '" data-amas-n="' + g.n + '" role="button" tabindex="0" aria-label="' + nom + '" style="cursor:pointer"><title>' + nom + "</title>" +
        rond(cx, cy, g.n, g.mu, rayon(g.n) * u, u, "amas-c") + "</g>");
    });
    couche.innerHTML = o.join("");
    AMAS.set(svg, liste);
    // Étiquettes : écrites si elles ne chevauchent ni une autre étiquette, ni un rond ou une pastille.
    var ronds = gs.map(function (g) { return { x: g.sx + r.left, y: g.sy + r.top, r: R(g), g: g }; });
    var places = [];
    gs.filter(function (g) { return g.m.length === 1; }).sort(function (a, c) { return c.n - a.n; }).forEach(function (g) {
      var et = g.m[0].el.querySelector("[data-amas-etiq]");
      if (!et) { return; }
      et.style.visibility = "";
      var e = et.getBoundingClientRect(), libre = e.width > 0;
      if (libre && (e.left < r.left || e.right > r.right || e.top < r.top || e.bottom > r.bottom)) { libre = false; }
      if (libre) { libre = !places.some(function (q) { return e.left < q.right && q.left < e.right && e.top < q.bottom && q.top < e.bottom; }); }
      if (libre) {
        libre = !ronds.some(function (c) {
          if (c.g === g) { return false; }
          var dx = Math.max(e.left - c.x, 0, c.x - e.right), dy = Math.max(e.top - c.y, 0, c.y - e.bottom);
          return dx * dx + dy * dy < c.r * c.r;
        });
      }
      if (libre) { places.push(e); } else { et.style.visibility = "hidden"; }
    });
    noms(svg, places, ronds);
  }
  // ---- Noms des repères (fond-carte.js) : un repère qui porte data-etiq (le nom d'une base) le voit écrit à
  // côté de lui, dans une couche à part (g[data-etiq-couche], hors du repère : son clic et sa boîte restent
  // les mêmes), sur une carte qui le demande (data-etiq-zoom : à partir de ce zoom), à 14 px à l'écran,
  // seulement s'il est vu (pas compté dans une pastille) et là où son nom ne chevauche ni un autre nom, ni
  // une étiquette, ni un rond ou une pastille. Rien n'est écrit tant que le zoom n'y est pas : le DOM d'une
  // grande carte reste petit.
  var NOMS_MAX = 400, NOM_PX = 14;
  function noms(svg, places, ronds) {
    var ez = Number(svg.getAttribute("data-etiq-zoom")) || 0, couche = svg.querySelector(":scope > g[data-etiq-couche]");
    var l = ez > 0 ? svg.querySelectorAll("[data-etiq]") : [];
    var r = svg.getBoundingClientRect(), v = vb(svg), b = svg.hasAttribute("data-zoom") ? base(svg) : v;
    var o = [];
    if (l.length && r.width && b[2] / v[2] >= ez - 1e-6) {
      var px = r.width / v[2], ech = r.width / b[2], pris = (places || []).slice(), autour = ronds || [], n = 0;
      for (var i = 0; i < l.length && n < NOMS_MAX; i++) {
        var el = l[i];
        if (el.style.visibility === "hidden") { continue; }
        var ax = Number(el.getAttribute("data-amas-x") || el.getAttribute("cx")), ay = Number(el.getAttribute("data-amas-y") || el.getAttribute("cy"));
        if (!(ax >= v[0] && ax <= v[0] + v[2] && ay >= v[1] && ay <= v[1] + v[3])) { continue; }
        var rr = el.hasAttribute("data-amas-r") ? Number(el.getAttribute("data-amas-r")) * ech : Number(el.getAttribute("r") || 3) * px;
        var nom = el.getAttribute("data-etiq"), sx = r.left + (ax - v[0]) * px, sy = r.top + (ay - v[1]) * px;
        var e = { left: sx + rr + 4, right: sx + rr + 6 + nom.length * NOM_PX * 0.64, top: sy - NOM_PX * 0.62, bottom: sy + NOM_PX * 0.62 };
        if (e.right > r.right || e.top < r.top || e.bottom > r.bottom) { continue; }
        if (pris.some(function (q) { return e.left < q.right && q.left < e.right && e.top < q.bottom && q.top < e.bottom; })) { continue; }
        if (autour.some(function (c) {
          var dx = Math.max(e.left - c.x, 0, c.x - e.right), dy = Math.max(e.top - c.y, 0, c.y - e.bottom);
          return dx * dx + dy * dy < c.r * c.r;
        })) { continue; }
        pris.push(e); n++;
        o.push('<text x="' + f1(ax + (rr + 5) / px) + '" y="' + f1(ay + NOM_PX * 0.35 / px) + '" font-size="' + f1(NOM_PX / px) + '" stroke-width="' + f1(3 / px) +
          '" font-family="Verdana,Geneva,DejaVu Sans,sans-serif" font-weight="600" stroke-linejoin="round" paint-order="stroke" style="fill:var(--ink);stroke:var(--p);pointer-events:none">' + esc(nom) + "</text>");
      }
    }
    if (!o.length) { if (couche) { couche.remove(); } return; }
    if (!couche) { svg.insertAdjacentHTML("beforeend", "<g data-etiq-couche></g>"); couche = svg.lastElementChild; } else if (couche !== svg.lastElementChild) { svg.appendChild(couche); }
    var h = o.join("");
    if (couche.vigieNoms !== h) { couche.innerHTML = h; couche.vigieNoms = h; }
  }
  function fermerListe(retour) {
    document.querySelectorAll("[data-amas-liste]").forEach(function (x) {
      var origine = retour && x.contains(document.activeElement) && x.vigieDeclencheur;
      x.remove();
      if (origine && origine.isConnected) { origine.focus(); }
    });
  }
  function ouvrirAmas(svg, el) {
    var g = (AMAS.get(svg) || [])[Number(el.getAttribute("data-amas-i"))];
    if (!g) { return; }
    fermerListe();
    var v = vb(svg), b = base(svg), r = svg.getBoundingClientRect();
    var xs = g.m.map(function (q) { return q.x; }), ys = g.m.map(function (q) { return q.y; });
    var x0 = Math.min.apply(null, xs), x1 = Math.max.apply(null, xs), y0 = Math.min.apply(null, ys), y1 = Math.max.apply(null, ys);
    var wmin = b[2] / ZOOM_MAX, ecart = Math.max(x1 - x0, (y1 - y0) * b[2] / b[3]);
    // Au zoom le plus fort, les repères seraient-ils séparés ? Sinon, une liste.
    var rq = Math.max.apply(null, g.m.map(function (q) { return q.r; }));
    // Une case déjà regroupée par la page (data-cellule, grand réseau) se sépare toujours au zoom.
    var cellule = g.m.some(function (q) { return q.el.hasAttribute("data-cellule"); });
    var separables = v[2] > wmin * 1.01 && (cellule || ecart * r.width / wmin > 2 * rq + ECART);
    // Carte des bases une à une de l'accueil (repères data-base) : une pastille d'au plus 8 bases donne
    // tout de suite leur liste, même si un zoom les séparerait (règle de Vigie : deux clics au
    // plus pour atteindre une base ; avant, il fallait zoomer deux ou trois fois sur des bases voisines).
    var peu = separables && g.m.length <= 8 && g.m.every(function (q) { return q.el.hasAttribute("data-base"); });
    // Les sessions déjà lues peuvent être choisies sans attendre de séparer leurs positions.
    var local = svg.hasAttribute("data-rv-local");
    if (separables && !peu && !local) {
      // Zoom de 2,5 à 4 fois par clic : assez pour séparer, sans perdre où l'on est.
      var w = Math.max(wmin, v[2] / 4, Math.min(v[2] / 2.5, ecart * 3)), h = w * b[3] / b[2];
      appliquerZoom(svg, [(x0 + x1) / 2 - w / 2, (y0 + y1) / 2 - h / 2, w, h]);
      return;
    }
    var lg = langue(), cadre = svg.closest("[data-zoom-cadre]"), e = el.getBoundingClientRect(), c = cadre.getBoundingClientRect();
    var d = document.createElement("div");
    d.setAttribute("data-amas-liste", "");
    d.setAttribute("role", "dialog");
    var rv = svg.getAttribute("data-amas-quoi") === "rovers";
    d.setAttribute("aria-label", rv ? (lg === "en" ? "Rovers at this place" : "Rovers à cet endroit") : lg === "en" ? "Bases at this place" : "Bases à cet endroit");
    var largeur = local ? Math.min(230, Math.max(0, c.width - 8)) : 200;
    d.style.cssText = "position:absolute;z-index:5;max-height:260px;overflow:auto;min-width:180px;padding:8px;border-radius:10px;border:1px solid var(--line);background:var(--p);box-shadow:0 6px 20px rgba(0,0,0,.18);" +
      (local ? "width:" + largeur + "px;min-width:0;box-sizing:border-box;" : "") +
      "left:" + Math.max(0, Math.min(c.width - largeur, e.right - c.left + 6)) + "px;top:" + Math.max(0, e.top - c.top) + "px";
    var titre = local ? (lg === "en" ? "Choose a session" : "Choisir une session") : (rv ? (lg === "en" ? g.n + " rovers at the same place" : g.n + " rovers au même endroit") : peu ? (lg === "en" ? g.n + " bases close together" : g.n + " bases proches") : lg === "en" ? g.n + " bases at the same place" : g.n + " bases au même endroit");
    var t = '<div style="font-size:12.5px;color:var(--mut);margin:0 4px 6px">' + titre + "</div>";
    g.m.forEach(function (q, i) {
      var nom = q.el.getAttribute("data-amas-nom") || q.el.getAttribute("data-base") || q.el.getAttribute("data-mp") || q.el.getAttribute("data-groupe") || "";
      if (local) {
        var lien = q.el.querySelector("a[href]");
        var href = lien && lien.getAttribute("href");
        var style = ' style="display:flex;align-items:center;min-height:44px;padding:0 8px;overflow-wrap:anywhere"';
        t += href ? '<a href="' + esc(href) + '"' + style + '>' + esc(nom) + "</a>" : "<span" + style + ">" + esc(nom) + "</span>";
        return;
      }
      t += '<button type="button" data-amas-choix="' + i + '" style="display:block;width:100%;text-align:left;min-height:36px;padding:0 8px;border:0;border-radius:8px;background:none;color:var(--ink);font:500 13px IBM Plex Mono;cursor:pointer">' + esc(nom) + "</button>";
    });
    if (local) {
      t += '<button type="button" data-amas-fermer style="display:block;width:100%;min-height:44px;margin-top:4px;padding:0 12px;border:1px solid var(--line);border-radius:8px;background:var(--p);color:var(--ink);font:inherit;cursor:pointer">' + (lg === "en" ? "Close" : "Fermer") + "</button>";
      d.vigieDeclencheur = el;
    }
    d.innerHTML = t;
    d.vigieAmas = g;
    cadre.appendChild(d);
    var p = d.querySelector("a[href],button");
    if (p) { p.focus(); }
  }
  // Pastilles et liste : au clic et au clavier (Entrée, Espace ; Échap ferme la liste).
  document.addEventListener("click", function (ev) {
    var t = ev.target && ev.target.closest ? ev.target : null;
    if (!t) { return; }
    if (t.closest("[data-amas-fermer]")) {
      fermerListe(true);
      return;
    }
    var choix = t.closest("[data-amas-choix]");
    if (choix) {
      var l = choix.closest("[data-amas-liste]"), q = l && l.vigieAmas && l.vigieAmas.m[Number(choix.getAttribute("data-amas-choix"))];
      ev.stopPropagation(); ev.preventDefault();
      fermerListe();
      if (q) { q.el.dispatchEvent(new MouseEvent("click", { bubbles: true, cancelable: true })); }
      return;
    }
    if (!t.closest("[data-amas-liste]")) { fermerListe(); }
    var a = t.closest("g.amas"), svg = a && a.closest("svg[data-zoom]");
    if (a && svg) { ev.stopPropagation(); ev.preventDefault(); ouvrirAmas(svg, a); }
  });
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape") { fermerListe(true); return; }
    var a = ev.target && ev.target.closest ? ev.target.closest("g.amas") : null, svg = a && a.closest("svg[data-zoom]");
    if (a && svg && (ev.key === "Enter" || ev.key === " ")) { ev.preventDefault(); ev.stopPropagation(); ouvrirAmas(svg, a); }
  });
  var amasAttente = 0;
  window.addEventListener("resize", function () {
    clearTimeout(amasAttente);
    amasAttente = setTimeout(function () { document.querySelectorAll("svg[data-zoom][data-amas]").forEach(amas); }, 150);
  });
  // Bases d'un grand réseau (GET /api/v1/bases-compact, propre au hub C) : toutes les bases en colonnes,
  // remises dans la forme de /bases, /bases-live et /bases-extras (les champs que lisent Accueil et Bases).
  function basesCompactes(doc) {
    var c = {}, mots = doc.mots || [], lieux = doc.lieux || [], t = Number(doc.maintenant) * 1000;
    (doc.champs || []).forEach(function (n, i) { c[n] = i; });
    // -1 : absent (colonnes d'indices et d'entiers).
    var A = function (x) { return x === -1 || x === undefined ? null : x; };
    var mot = function (i) { return A(i) === null ? null : mots[i]; };
    var lieu = function (i) { return A(i) === null || !lieux[i] ? null : { id: lieux[i][0], name: lieux[i][1] }; };
    var bases = [], live = [], extras = [];
    (doc.lignes || []).forEach(function (r) {
      var mp = r[c.mountpoint], vu = A(r[c.last_seen_s]), at = typeof vu === "number" ? new Date(t - vu * 1000).toISOString() : null, demo = r[c.demo] === 1;
      bases.push({ mountpoint: mp, identifier: r[c.identifier], state: mot(r[c.state]), origin: mot(r[c.origin]), lat: r[c.lat], lon: r[c.lon], clients_now: r[c.clients_now],
        qc_enabled: r[c.qc_enabled] === 1, owner_id: A(r[c.owner_id]), country: mot(r[c.country]), last_seen_at: at, demo: demo });
      if (doc.near && doc.near[mp]) { bases[bases.length - 1].near = doc.near[mp]; }
      live.push({ mountpoint: mp, live: A(r[c.live]) === null ? null : r[c.live] === 1, silent_s: A(r[c.silent_s]), last_seen_at: at, demo: demo });
      extras.push({ mountpoint: mp, situation: mot(r[c.situation]), ellipsoidal_height_m: r[c.ellipsoidal_height_m], orthometric_height_m: r[c.orthometric_height_m],
        country: lieu(r[c.pays]), region: lieu(r[c.region]), demo: demo });
    });
    return { bases: { items: bases, total: bases.length },
      live: { items: live, bases_total: doc.bases_total, bases_live: doc.bases_live, bases_silent: doc.bases_silent, caster_up: doc.caster_up, demo: doc.demo, absentes: doc.absentes },
      extras: { items: extras } };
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
    var svg = carteDe(ev);
    if (!svg) { return; }
    // Pas de mouvement vertical (défilement horizontal) : rien à zoomer, la page garde la main.
    if (!ev.deltaY && !ev.ctrlKey) { return; }
    // Garde-fou : déjà au zoom minimal et on dézoome encore, la page défile.
    if (!ev.ctrlKey && ev.deltaY > 0 && vb(svg)[2] >= base(svg)[2] - 1e-6) { return; }
    ev.preventDefault();
    // deltaMode : 0 pixels, 1 lignes (Firefox), 2 pages.
    var dy = ev.deltaY * (ev.deltaMode === 1 ? 16 : ev.deltaMode === 2 ? window.innerHeight : 1);
    zoomer(svg, Math.exp(-Math.max(-300, Math.min(300, dy)) * 0.0025), ev.clientX, ev.clientY);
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
      // Carte gardée telle quelle par le rendu partiel : rien à refaire (zoom et regroupements en place).
      // (Sauf des étiquettes posées sur la carte, [data-zoom-x], que le rendu a pu remettre à leur place écrite.)
      var cadre = svg.closest("[data-zoom-cadre]");
      if (svg.vigieNeuve === false && !(cadre && cadre.querySelector("[data-zoom-x]"))) { return; }
      svg.vigieNeuve = false;
      // Carte neuve : son cadre entier est son viewBox. Carte accordée sur place : son cadre est celui écrit
      // par la page (le viewBox affiché peut être le zoom).
      BASE.set(svg, svg.vigieSrc ? cadreEcrit(svg) : vb(svg));
      var z = ZOOM[svg.getAttribute("data-zoom")];
      if (z) { appliquerZoom(svg, z); } else { svg.style.touchAction = "pan-x pan-y"; amas(svg); }
    });
    // Cartes sans zoom qui portent des noms (carte des rovers d'un petit réseau).
    document.querySelectorAll("svg[data-etiq-zoom]:not([data-zoom])").forEach(function (svg) { noms(svg, [], []); });
  });

  // Vigie.relire() : relecture périodique tout de suite ; Vigie.rafraichir() : relecture demandée (essais).
  // Écart entre la moyenne PPP d'une base (GET /ppp/bases/{mp}) et sa position de référence, à plat et en
  // hauteur (m) ; null si l'un des deux manque. Montré avant toute adoption (Positions, fiche d'une base).
  function ecartPPP(sol) {
    if (!sol || ![sol.lat, sol.lon, sol.ref_x, sol.ref_y, sol.ref_z, sol.mean_x, sol.mean_y, sol.mean_z].every(Number.isFinite) ||
        Math.abs(sol.lat) > 90 || Math.abs(sol.lon) > 180) { return null; }
    var lat = sol.lat * Math.PI / 180, lon = sol.lon * Math.PI / 180;
    var x = sol.mean_x - sol.ref_x, y = sol.mean_y - sol.ref_y, z = sol.mean_z - sol.ref_z;
    var axe = x * Math.cos(lon) + y * Math.sin(lon), est = y * Math.cos(lon) - x * Math.sin(lon);
    return { plan: Math.hypot(est, z * Math.cos(lat) - axe * Math.sin(lat)), haut: z * Math.sin(lat) + axe * Math.cos(lat) };
  }
  return { ecartPPP: ecartPPP, rendus: rendus, volet: volet, relire: relire, rafraichir: function () { return charger(); }, zoomBoutons: zoomBoutons, zoomer: zoomer, rendre: function () { rendre(); }, basesCompactes: basesCompactes, rayon: rayon, rond: rond, page: page, api: api, ecriture: ecriture, esc: esc, nombre: nombre, Muet: Muet, occupe: occupe, faite: function (n) { return !!FAITES[n]; },
    maj: function () { return maj.vue; }, majGel: majGel,
    fictif: fictif, attributionMeteo: attributionMeteo, heureUtc: heureUtc, demo: function () { return !!(etat.demo && etat.demo.active === true); } };
})();
