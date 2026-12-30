// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : sous-onglets ajoutés aux menus :
//   Rovers › Comptes NTRIP (rovers-comptes.html) ;
//   Bases › Accès des Stations (acces-stations.html), jetons qui relient une Station au hub ;
//   Bases › Rapports de qualité (bases-qualite.html), le verdict de chaque jour ;
//   Alertes › À faire (a-faire.html), les alertes rangées en dossiers ;
//   Alertes › Seuils et escalade (alertes-seuils.html) ;
//   Réseau › Moteurs de correction ;
//   Réseau › Météo et ionosphère (meteo.html), en dernier.
// Un sous-onglet retiré : Bases › Decipede, sauf si le hub le propose (champ « decipede » de /api/v1/me :
// HUB_DECIPEDE=on, ou jeton de réseau déjà créé).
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
    "alertes.html": { fr: [["a-faire.html", "À faire"], ["alertes-seuils.html", "Seuils et escalade"]],
      en: [["a-faire.html", "To do"], ["alertes-seuils.html", "Thresholds and escalation"]] }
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
  // VBS+ est à l'étude : retiré des menus, de l'index, des moteurs et des flux. Seule sa page, par son
  // adresse directe, dit qu'il n'est pas disponible. « true » remet toute son interface (exploitation).
  var VBS_PLUS = false;
  var groupes = {}, equipe = false, bases = {};
  function menuBases(me) {
    ["fr", "en"].forEach(function (lg) {
      var s = VIGIE_GABARITS[lg].sous["bases.html"];
      if (!s || !Array.isArray(s.liens)) { return; }
      bases[lg] = bases[lg] || s.liens;
      s.liens = bases[lg].filter(function (l) { return l[0] !== "decipede.html" || !!(me && me.decipede); });
    });
  }
  function famille(lg, page) {
    return (groupes[lg] || []).find(function (f) {
      return f.page === page || f.liens.some(function (l) { return l[0] === page; });
    });
  }
  function reseau(me) {
    equipe = !!me && (me.role === "admin" || me.role === "operator");
    menuBases(me);
    ["fr", "en"].forEach(function (lg) {
      var s = VIGIE_GABARITS[lg].sous["caster.html"], en = lg === "en";
      if (!s) { return; }
      groupes[lg] = [
        {page:"flux.html", nom:"Corrections", liens:[["flux.html", en ? "Path" : "Trajet"], ["sessions.html", en ? "Connections" : "Connexions"]]},
        {page:"moteurs.html", nom:en ? "NEAR and VBS" : "NEAR et VBS", liens:[["moteurs.html",equipe ? "NEAR" : en ? "Mountpoints" : "Points de montage"], ["vbs.html","VBS"]].concat(equipe && VBS_PLUS ? [["vbs-plus.html","VBS+"]] : [])},
        {page:"positions.html", nom:en ? "SSR and PPP" : "SSR et PPP", liens:[
          ["positions.html",en ? "Base positions" : "Position des bases"], ["ssr.html",en ? "SSR sources" : "Sources SSR"], ["ginan.html","Ginan"]]},
        {page:"caster.html", nom:"Caster", liens:[["caster.html","Caster"], ["transformations.html","Transformations"]]},
        {page:"meteo.html", nom:en ? "Weather and ionosphere" : "Météo et ionosphère", liens:[]}
      ];
      s.liens = groupes[lg].map(function (f) { return [f.page, f.nom]; });
    });
    return equipe;
  }
  reseau(null);
  return {vbsPlus:VBS_PLUS, reseau:reseau, famille:famille, equipe:function () { return equipe; }};
})();
