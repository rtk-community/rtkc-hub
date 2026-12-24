// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : sous-onglets ajoutés aux menus :
//   Rovers › Comptes NTRIP (rovers-comptes.html) ;
//   Bases › Accès des Stations (acces-stations.html), jetons qui relient une Station au hub ;
//   Bases › Rapports de qualité (bases-qualite.html), le verdict de chaque jour ;
//   Alertes › Seuils et escalade (alertes-seuils.html) ;
//   Réseau › Moteurs de correction et VBS+ (exploitation uniquement pour ce dernier) ;
//   Réseau › Météo et ionosphère (meteo.html), en dernier.
// La coquille lit les sous-onglets dans VIGIE_GABARITS à chaque rendu (gabarits.js, produit par
// tools/vigie_gabarits.py, ne se modifie pas à la main). vigie.mk intègre les ajouts à pages.js.
// Les pages Rovers et Bases ont aussi une balise pour ce fichier. Ne rien installer deux fois.
/* global VIGIE_GABARITS */
var VigieMenus = (function () {
  "use strict";
  if (typeof VigieMenus !== "undefined") { return VigieMenus; }
  var AJOUTS = {
    "rovers.html": { fr: [["rovers-comptes.html", "Comptes NTRIP"]], en: [["rovers-comptes.html", "NTRIP accounts"]] },
    "bases.html": { fr: [["acces-stations.html", "Accès des Stations"], ["bases-qualite.html", "Rapports de qualité"]],
      en: [["acces-stations.html", "Station access"], ["bases-qualite.html", "Quality reports"]] },
    "alertes.html": { fr: [["alertes-seuils.html", "Seuils et escalade"]], en: [["alertes-seuils.html", "Thresholds and escalation"]] }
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
  function reseau(me) {
    var permis = me && (me.role === "admin" || me.role === "operator");
    ["fr", "en"].forEach(function (lg) {
      var g = VIGIE_GABARITS[lg], s = g && g.sous && g.sous["caster.html"];
      if (!s || !Array.isArray(s.liens)) { return; }
      var liens = s.liens.filter(function (l) { return l[0] !== "moteurs.html" && l[0] !== "vbs-plus.html" && l[0] !== "meteo.html"; });
      var i = liens.findIndex(function (l) { return l[0] === "vbs.html"; });
      if (i >= 0) {
        liens.splice(i, 0, ["moteurs.html", lg === "en" ? "Correction engines" : "Moteurs de correction"]);
        if (permis) { liens.splice(i + 2, 0, ["vbs-plus.html", "VBS+"]); }
      }
      // Toujours visible, même éteinte : c'est là qu'on l'allume. Visible de tous ceux qui voient Réseau.
      liens.push(["meteo.html", lg === "en" ? "Weather and ionosphere" : "Météo et ionosphère"]);
      s.liens = liens;
    });
    return permis;
  }
  reseau(null);
  // La coquille donne le compte qu'elle a déjà lu, avant le premier rendu (coquille.js, charger) :
  // aucune requête de plus, et le menu est complet dès le premier dessin.
  return {reseau:reseau};
})();
