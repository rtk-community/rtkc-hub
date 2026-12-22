// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : sous-onglets ajoutés aux menus :
//   Rovers › Comptes NTRIP (rovers-comptes.html) ;
//   Bases › Accès des Stations (acces-stations.html), jetons qui relient une Station au hub ;
//   Réseau › Moteurs de correction et VBS+ (exploitation uniquement pour ce dernier).
// La coquille lit les sous-onglets dans VIGIE_GABARITS à chaque rendu (gabarits.js, produit par
// tools/vigie_gabarits.py, ne se modifie pas à la main). vigie.mk intègre les ajouts à pages.js.
// Les pages Rovers et Bases ont aussi une balise pour ce fichier. Ne rien installer deux fois.
/* global VIGIE_GABARITS, Vigie */
var VigieMenus = (function () {
  "use strict";
  if (typeof VigieMenus !== "undefined") { return VigieMenus; }
  var AJOUTS = {
    "rovers.html": { fr: [["rovers-comptes.html", "Comptes NTRIP"]], en: [["rovers-comptes.html", "NTRIP accounts"]] },
    "bases.html": { fr: [["acces-stations.html", "Accès des Stations"]], en: [["acces-stations.html", "Station access"]] }
  };
  if (typeof VIGIE_GABARITS === "undefined") { return; }
  Object.keys(AJOUTS).forEach(function (onglet) {
    ["fr", "en"].forEach(function (lg) {
      var g = VIGIE_GABARITS[lg], s = g && g.sous && g.sous[onglet];
      if (!s || !Array.isArray(s.liens)) { return; }
      AJOUTS[onglet][lg].forEach(function (l) {
        if (!s.liens.some(function (x) { return x[0] === l[0]; })) { s.liens.push(l); }
      });
    });
  });
  var connu = false;
  function reseau(me) {
    connu = !!me;
    var permis = me && (me.role === "admin" || me.role === "operator");
    ["fr", "en"].forEach(function (lg) {
      var g = VIGIE_GABARITS[lg], s = g && g.sous && g.sous["caster.html"];
      if (!s || !Array.isArray(s.liens)) { return; }
      var liens = s.liens.filter(function (l) { return l[0] !== "moteurs.html" && l[0] !== "vbs-plus.html"; });
      var i = liens.findIndex(function (l) { return l[0] === "vbs.html"; });
      if (i < 0) { return; }
      liens.splice(i, 0, ["moteurs.html", lg === "en" ? "Correction engines" : "Moteurs de correction"]);
      if (permis) { liens.splice(i + 2, 0, ["vbs-plus.html", "VBS+"]); }
      s.liens = liens;
    });
    return permis;
  }
  reseau(null);
  // Les deux nouvelles pages fournissent déjà leur compte. La coquille ne l'expose pas
  // aux menus des autres pages. Sur celles du Réseau, demander le rôle au premier rendu.
  if (typeof document !== "undefined" && typeof document.addEventListener === "function") {
    document.addEventListener("vigie:rendu", function () {
      if (connu || typeof document.querySelector !== "function" ||
          !document.querySelector('.tabs a[href="caster.html"][aria-current="page"]')) { return; }
      Vigie.api("/api/v1/me").then(function (me) {
        if (!reseau(me)) { return; }
        // Le prochain rendu lira le gabarit mis à jour. Pour le menu déjà affiché,
        // ajouter seulement le lien, sans réinitialiser les choix en cours dans la page.
        var vbs = document.querySelector('.subs a[href="vbs.html"]');
        if (!vbs || document.querySelector('.subs a[href="vbs-plus.html"]')) { return; }
        var lien = document.createElement("a");
        lien.href = "vbs-plus.html";
        lien.className = "";
        lien.textContent = "VBS+";
        vbs.after(lien);
      }, function () { /* Garder le menu sans le lien réservé. */ });
    }, {once:true});
  }
  return {reseau:reseau};
})();
