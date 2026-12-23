// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Météo et ionosphère : panneau « Ionosphère ».
//   GET/PUT /api/v1/meteo/iono/settings   interrupteur ROTI, masque d'élévation, indice Kp et son adresse ;
//   GET     /api/v1/meteo/kp              dernier indice Kp reçu ; lu seulement quand le Kp est allumé
//                                         (cette lecture peut faire télécharger l'indice par le hub).
// Le ROTI vient des bases du réseau, pas d'un service. Le Kp est un fichier public, sans position.
// Sur le hub, le Kp ne fonctionne que si la mesure de l'ionosphère est allumée : la page le dit.
/* global Vigie, VR, Systeme */
var VigieMeteoIono = (function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc;
  var ROUTE = "/api/v1/meteo/iono/settings";
  var T = {
    fr: {
      titre: "Ionosphère", active: "activé", coupe: "coupé",
      roti: "Agitation de l’ionosphère (ROTI)",
      rotiX: "Mesurée par vos propres bases, à partir de leurs signaux. Aucun service extérieur, aucune position envoyée.",
      kp: "Indice Kp",
      kpX: "Activité géomagnétique de la planète : un fichier public, le même pour tous. Aucune position n’est envoyée.",
      kpSansRoti: "L’indice Kp suit la mesure de l’ionosphère : allumez-la d’abord.",
      kpPasPret: "L’indice Kp n’est pas prêt : donnez d’abord son adresse (Avancé).",
      kpAttente: "Réglé : il reprendra avec la mesure de l’ionosphère, si vous le choisissez en l’allumant.",
      allumerQ: "Allumer la mesure de l’ionosphère ?",
      allumerX: ["L’indice Kp est déjà réglé sur ce hub. Avec lui, le hub téléchargera de nouveau son fichier à l’adresse réglée (Avancé). Aucune position n’est envoyée.",
        "Sans lui, seule la mesure par vos propres bases est allumée : le hub ne contacte aucun service."],
      avecKp: "Avec l’indice Kp", sansKp: "Sans l’indice Kp",
      kpValeur: function (v, a) { return "Kp " + v + (a ? " (relevé " + a + ")" : ""); },
      kpNonRecu: "Indice Kp non reçu.",
      rien: "Open-Meteo ne donne rien sur l’ionosphère.",
      sources: "Sources : vos bases pour le ROTI ; NOAA SWPC pour l’indice Kp.",
      illisible: "Réglage gardé illisible : tout reste éteint.",
      avance: "Avancé (adresse du Kp, masque d’élévation)",
      kpUrl: "Adresse de l’indice Kp", kpUrlAide: "Adresse complète (http ou https) du fichier de l’indice Kp. Aucune adresse d’origine.",
      kpUrlForme: "Adresse complète (http ou https).",
      masque: "Masque d’élévation (degrés)", masqueAide: function (d) { return "De 0 à 60. Les satellites plus bas ne comptent pas. Valeur d’origine : " + d + "."; },
      eteindreQ: "Éteindre la mesure de l’ionosphère ?",
      eteindreX: ["Effacé : les mesures ROTI gardées et le dernier indice Kp reçu.", "Gardé : les réglages (adresse du Kp, masque d’élévation)."],
      eteindre: "Éteindre"
    },
    en: {
      titre: "Ionosphere", active: "on", coupe: "off",
      roti: "Ionosphere activity (ROTI)",
      rotiX: "Measured by your own bases, from their signals. No outside service, no position sent.",
      kp: "Kp index",
      kpX: "Geomagnetic activity of the planet: a public file, the same for everyone. No position is sent.",
      kpSansRoti: "The Kp index follows the ionosphere measurement: turn that on first.",
      kpPasPret: "The Kp index is not ready: give its address first (Advanced).",
      kpAttente: "Set: it resumes with the ionosphere measurement, if you choose so when turning it on.",
      allumerQ: "Turn the ionosphere measurement on?",
      allumerX: ["The Kp index is already set on this hub. With it, the hub will download its file again from the set address (Advanced). No position is sent.",
        "Without it, only the measurement by your own bases is on: the hub contacts no service."],
      avecKp: "With the Kp index", sansKp: "Without the Kp index",
      kpValeur: function (v, a) { return "Kp " + v + (a ? " (read " + a + ")" : ""); },
      kpNonRecu: "Kp index not received.",
      rien: "Open-Meteo gives nothing about the ionosphere.",
      sources: "Sources: your bases for ROTI; NOAA SWPC for the Kp index.",
      illisible: "Stored setting unreadable: everything stays off.",
      avance: "Advanced (Kp address, elevation mask)",
      kpUrl: "Kp index address", kpUrlAide: "Full address (http or https) of the Kp index file. No default address.",
      kpUrlForme: "Full address (http or https).",
      masque: "Elevation mask (degrees)", masqueAide: function (d) { return "From 0 to 60. Lower satellites do not count. Default value: " + d + "."; },
      eteindreQ: "Turn the ionosphere measurement off?",
      eteindreX: ["Erased: the stored ROTI measurements and the last Kp index received.", "Kept: the settings (Kp address, elevation mask)."],
      eteindre: "Turn off"
    }
  };

  function champs(lg, d) {
    var x = T[lg], i = d.iono;
    return [
      { id: "mt-kp-url", libelle: x.kpUrl, hub: i.kp_url || "", aide: x.kpUrlAide, attrs: ' spellcheck="false" autocomplete="off"', volet: "iono-avance",
        verif: function (v) { return !v || /^https?:\/\/[^\s/]+[^\s]*$/.test(v) ? null : x.kpUrlForme; } },
      { id: "mt-iono-masque", libelle: x.masque, hub: String(i.elevation_mask_deg), aide: x.masqueAide(VR.nombre(Number(i.default_elevation_mask_deg), lg, 0)), attrs: ' inputmode="decimal"', volet: "iono-avance",
        verif: function (v) { var n = Number(v.replace(",", ".")); return v !== "" && isFinite(n) && n >= 0 && n <= 60 ? null : x.masqueAide(VR.nombre(Number(i.default_elevation_mask_deg), lg, 0)); } }
    ];
  }
  // Le hub attend le réglage entier : ce qui n'est pas changé repart tel qu'il est gardé.
  function corps(lg, d, M, change) {
    var i = d.iono, cs = champs(lg, d), b = { enabled: !!i.enabled, elevation_mask_deg: Number(i.elevation_mask_deg), kp_enabled: !!i.kp_enabled, kp_url: i.kp_url || "" };
    if (M.modifie(cs[0])) { b.kp_url = String(M.valeur(cs[0])).trim(); }
    if (M.modifie(cs[1])) { b.elevation_mask_deg = Number(String(M.valeur(cs[1])).trim().replace(",", ".")); }
    Object.keys(change || {}).forEach(function (k) { b[k] = change[k]; });
    return b;
  }
  function bascules(lg, d, M) {
    var x = T[lg], i = d.iono, cs = champs(lg, d), fige = !!i.setting_unreadable;
    return [
      { cle: "roti", titre: x.roti, on: !!i.enabled, fige: fige, route: ROUTE, champs: cs,
        corps: function (voulu) { return corps(lg, d, M, { enabled: voulu }); },
        // Rallumer la mesure rallumerait aussi un indice Kp resté réglé, donc un téléchargement : la page le
        // dit avant, et laisse choisir. Sans Kp réglé, un clic suffit (rien ne sort du hub).
        confirmer: function (voulu) {
          if (!voulu) { return { titre: x.eteindreQ, texte: x.eteindreX.map(function (p) { return esc(p); }).join("</p><p>"), bouton: x.eteindre }; }
          if (!i.kp_enabled || !String(corps(lg, d, M, {}).kp_url)) { return null; }
          return { titre: x.allumerQ, texte: x.allumerX.map(function (p) { return esc(p); }).join("</p><p>"), bouton: x.avecKp,
            autre: { bouton: x.sansKp, corps: corps(lg, d, M, { enabled: true, kp_enabled: false }) } };
        } },
      { cle: "kp", titre: x.kp, on: !!i.enabled && !!i.kp_enabled, fige: fige, route: ROUTE, champs: cs,
        corps: function (voulu) { return corps(lg, d, M, { kp_enabled: voulu }); },
        pret: function () {
          if (!i.enabled) { return { texte: x.kpSansRoti }; }
          return String(M.valeur(cs[0])).trim() ? null : { texte: x.kpPasPret, volet: "iono-avance", champ: "mt-kp-url" };
        } }
    ];
  }

  return {
    id: "ionosphere", icone: "caster", classe: "c6",
    titre: function (lg) { return T[lg].titre; },
    lire: function (api, d) {
      return VR.lire(api, ROUTE).then(function (i) {
        d.iono = i;
        d.kp = null;
        if (i && i.enabled && i.kp_enabled) { return VR.lire(api, "/api/v1/meteo/kp").then(function (k) { d.kp = k; }); }
      });
    },
    disponible: function (d) { return !!d.iono; },
    parties: function (lg, d) { return [{ nom: T[lg].titre, on: !!d.iono.enabled }]; },
    resume: function (lg, d) { return d.iono.enabled ? T[lg].active : T[lg].coupe; },
    champs: champs,
    bascules: bascules,
    corps: function (lg, d, M) {
      var x = T[lg], i = d.iono, b = bascules(lg, d, M), kp = "";
      if (i.enabled && i.kp_enabled) {
        var l = d.kp && d.kp.latest;
        kp = '<div data-mt-kp="' + (l ? "recu" : "absent") + '" style="margin-top:6px;font-size:14px;color:var(--ink)">' +
          esc(l && typeof l.kp === "number" ? x.kpValeur(VR.nombre(l.kp, lg, 2), l.t ? VR.moment(l.t, lg) : "") : x.kpNonRecu) + "</div>";
      } else if (!i.enabled && i.kp_enabled) {
        kp = '<div data-mt-kp="attente" style="margin-top:6px;font-size:13px;color:var(--mut)">' + esc(x.kpAttente) + "</div>";
      }
      return (i.setting_unreadable ? '<div data-mt-illisible>' + S.message("err", esc(x.illisible)) + "</div>" : "") +
        M.rangee(b[0], esc(x.rotiX)) + M.rangee(b[1], esc(x.kpX), kp) +
        M.note(esc(x.rien)) + M.note(esc(x.sources)) +
        M.volet("iono-avance", esc(x.avance), '<div class="fg">' + champs(lg, d).map(function (c) { return M.champ(c); }).join("") + "</div>", false);
    },
    ecritures: function (lg, d, M) {
      var cs = champs(lg, d).filter(function (c) { return M.modifie(c); });
      return cs.length ? [{ route: ROUTE, corps: corps(lg, d, M, {}), ids: cs.map(function (c) { return c.id; }) }] : [];
    }
  };
})();
