// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : sous-onglets ajoutés aux menus :
//   Rovers › Comptes NTRIP (rovers-comptes.html) ;
//   Bases › Accès des Stations (acces-stations.html), jetons qui relient une Station au hub.
// La coquille lit les sous-onglets dans VIGIE_GABARITS à chaque rendu (gabarits.js, produit par
// tools/vigie_gabarits.py, ne se modifie pas à la main) : ce fichier, chargé après gabarits.js par les
// pages des groupes Rovers et Bases, y ajoute ces deux liens, une seule fois chacun (rien si la coquille
// les a déjà, par exemple dans sa liste SOUS_AJOUTES). Les droits restent ceux de la coquille : un
// propriétaire de bases ne voit pas ces pages.
/* global VIGIE_GABARITS */
(function () {
  "use strict";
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
})();
