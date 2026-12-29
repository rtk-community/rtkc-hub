// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Météo et ionosphère : panneau « Troposphère ».
//   GET/PUT /api/v1/meteo/sinex-tro/settings   export SINEX-TRO et code d'agence ;
//   GET/PUT /api/v1/meteo/epn/settings         comparaison avec l'EPN et modèle d'adresse.
// Les deux sont éteints d'origine. La comparaison EPN n'a aucune adresse d'origine : sans adresse,
// elle n'est pas prête, et rien n'est envoyé.
/* global Vigie, Systeme */
var VigieMeteoTropo = (function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc;
  var R_TRO = "/api/v1/meteo/sinex-tro/settings", R_EPN = "/api/v1/meteo/epn/settings";
  var T = {
    fr: {
      titre: "Troposphère", active: "allumé", coupe: "éteint",
      resume: function (n) { return n + " sur 2"; },
      tro: "Export SINEX-TRO",
      troX: "Fichier du retard troposphérique calculé par le hub pour vos bases, à télécharger depuis le hub. Rien n’est envoyé ailleurs.",
      epn: "Comparaison avec l’EPN",
      epnX: "Compare le retard calculé par le hub à celui que publie le réseau européen EPN, pour les bases qui en font partie.",
      epnPasPret: "La comparaison EPN n’est pas prête : donnez d’abord son adresse (Avancé).",
      illisible: "Réglage gardé illisible : tout reste éteint.",
      avance: "Avancé (code d’agence, adresse EPN)",
      agence: "Code d’agence", agenceAide: function (d) { return "3 lettres capitales ou chiffres. Valeur d’origine : " + d + "."; },
      epnUrl: "Adresse des fichiers EPN",
      epnUrlAide: function (p) { return "Modèle d’adresse (http ou https). Accolades permises : " + p + ". Aucune adresse d’origine."; },
      epnUrlForme: "Adresse complète (http ou https), de 512 caractères au plus.",
      eteindreQ: "Éteindre la comparaison avec l’EPN ?",
      eteindreX: ["Effacé : les comparaisons gardées.", "Gardé : l’adresse réglée."],
      eteindre: "Éteindre"
    },
    en: {
      titre: "Troposphere", active: "on", coupe: "off",
      resume: function (n) { return n + " out of 2"; },
      tro: "SINEX-TRO export",
      troX: "File of the tropospheric delay computed by the hub for your bases, to download from the hub. Nothing is sent elsewhere.",
      epn: "Comparison with EPN",
      epnX: "Compares the delay computed by the hub with the one published by the European EPN network, for bases that belong to it.",
      epnPasPret: "The EPN comparison is not ready: give its address first (Advanced).",
      illisible: "Stored setting unreadable: everything stays off.",
      avance: "Advanced (agency code, EPN address)",
      agence: "Agency code", agenceAide: function (d) { return "3 capital letters or digits. Default value: " + d + "."; },
      epnUrl: "EPN files address",
      epnUrlAide: function (p) { return "Address template (http or https). Allowed braces: " + p + ". No default address."; },
      epnUrlForme: "Full address (http or https), 512 characters at most.",
      eteindreQ: "Turn the EPN comparison off?",
      eteindreX: ["Erased: the stored comparisons.", "Kept: the address set."],
      eteindre: "Turn off"
    }
  };

  function champs(lg, d) {
    var x = T[lg], cs = [];
    if (d.tro) {
      var a = x.agenceAide(d.tro.default_agency || "MLP");
      cs.push({ id: "mt-tro-agence", reglage: "tro", libelle: x.agence, hub: d.tro.agency || "", aide: a, attrs: ' maxlength="3" spellcheck="false" autocomplete="off"', volet: "tropo-avance",
        verif: function (v) { return /^[A-Z0-9]{3}$/.test(v) ? null : a; } });
    }
    if (d.epn) {
      var p = Array.isArray(d.epn.placeholders) ? d.epn.placeholders.join(" ") : "";
      cs.push({ id: "mt-epn-url", reglage: "epn", libelle: x.epnUrl, hub: d.epn.url || "", aide: x.epnUrlAide(p), attrs: ' spellcheck="false" autocomplete="off"', volet: "tropo-avance",
        verif: function (v) { return !v || (/^https?:\/\/[^\s/]+[^\s]*$/.test(v) && v.length <= 512) ? null : x.epnUrlForme; } });
    }
    return cs;
  }
  function un(lg, d, id) { return champs(lg, d).filter(function (c) { return c.id === id; })[0]; }
  function corpsTro(lg, d, M, on) {
    var c = un(lg, d, "mt-tro-agence"), b = { enabled: on };
    if (M.modifie(c)) { b.agency = String(M.valeur(c)).trim(); }
    return b;
  }
  function corpsEpn(lg, d, M, on) {
    var c = un(lg, d, "mt-epn-url"), b = { enabled: on };
    if (M.modifie(c)) { b.url = String(M.valeur(c)).trim(); }
    return b;
  }
  function bascules(lg, d, M) {
    var x = T[lg], bs = [];
    if (d.tro) {
      bs.push({ cle: "sinex-tro", titre: x.tro, on: !!d.tro.enabled, fige: !!d.tro.setting_unreadable, route: R_TRO, champs: [un(lg, d, "mt-tro-agence")],
        corps: function (voulu) { return corpsTro(lg, d, M, voulu); } });
    }
    if (d.epn) {
      var c = un(lg, d, "mt-epn-url");
      bs.push({ cle: "epn", titre: x.epn, on: !!d.epn.enabled, fige: !!d.epn.setting_unreadable, route: R_EPN, champs: [c],
        corps: function (voulu) { return corpsEpn(lg, d, M, voulu); },
        pret: function () { return String(M.valeur(c)).trim() ? null : { texte: x.epnPasPret, volet: "tropo-avance", champ: "mt-epn-url" }; },
        confirmer: function (voulu) {
          return voulu ? null : { titre: x.eteindreQ, texte: x.eteindreX.map(function (p) { return esc(p); }).join("</p><p>"), bouton: x.eteindre };
        } });
    }
    return bs;
  }

  return {
    id: "troposphere", icone: "base", classe: "c6",
    titre: function (lg) { return T[lg].titre; },
    // Un réglage que le hub ne propose pas (404) n'empêche pas de montrer l'autre.
    lire: function (api, d) {
      var doux = function (route, cle) { return api(route).then(function (r) { d[cle] = r; }, function (e) { if (e instanceof Vigie.Muet) { throw e; } d[cle] = null; }); };
      return Promise.all([doux(R_TRO, "tro"), doux(R_EPN, "epn")]);
    },
    disponible: function (d) { return !!(d.tro || d.epn); },
    parties: function (lg, d) {
      var x = T[lg], r = [];
      if (d.tro) { r.push({ nom: x.tro, on: !!d.tro.enabled }); }
      if (d.epn) { r.push({ nom: x.epn, on: !!d.epn.enabled }); }
      return r;
    },
    resume: function (lg, d) {
      var x = T[lg], n = (d.tro && d.tro.enabled ? 1 : 0) + (d.epn && d.epn.enabled ? 1 : 0);
      return d.tro && d.epn ? (n ? x.resume(n) : x.coupe) : (n ? x.active : x.coupe);
    },
    champs: champs,
    bascules: bascules,
    corps: function (lg, d, M) {
      var x = T[lg], bs = bascules(lg, d, M), textes = { "sinex-tro": x.troX, epn: x.epnX };
      var illisible = (d.tro && d.tro.setting_unreadable) || (d.epn && d.epn.setting_unreadable);
      return (illisible ? '<div data-mt-illisible>' + S.message("err", esc(x.illisible)) + "</div>" : "") +
        bs.map(function (b) { return M.rangee(b, esc(textes[b.cle])); }).join("") +
        M.volet("tropo-avance", esc(x.avance), '<div class="fg">' + champs(lg, d).map(function (c) { return M.champ(c); }).join("") + "</div>", false);
    },
    // Enregistrer un champ ne change pas l'interrupteur : il repart tel que le hub le garde.
    ecritures: function (lg, d, M) {
      var r = [], a = d.tro && un(lg, d, "mt-tro-agence"), u = d.epn && un(lg, d, "mt-epn-url");
      if (a && M.modifie(a)) { r.push({ route: R_TRO, corps: corpsTro(lg, d, M, !!d.tro.enabled), ids: [a.id] }); }
      if (u && M.modifie(u)) { r.push({ route: R_EPN, corps: corpsEpn(lg, d, M, !!d.epn.enabled), ids: [u.id] }); }
      return r;
    }
  };
})();
