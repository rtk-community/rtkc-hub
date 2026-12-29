// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Météo et ionosphère : panneau « Ionosphère ».
//   GET/PUT /api/v1/meteo/iono/settings   interrupteur ROTI, masque d'élévation, indice Kp et son adresse ;
//   GET     /api/v1/meteo/iono/bases      agitation du réseau, lue seulement quand la mesure est allumée
//                                         (lecture pure, propre au hub C ; 404 : rien n'est affiché) ;
//   GET     /api/v1/meteo/kp              dernier indice Kp reçu et série de 72 h ; lu seulement quand le Kp est allumé
//                                         (cette lecture peut faire télécharger l'indice par le hub).
// Le ROTI vient des bases du réseau, pas d'un service. Le Kp est un fichier public, sans position.
// Aucun seuil sur le ROTI : valeurs brutes. Pour le Kp, seule l'échelle G publiée par la NOAA est dite, et
// seulement si la valeur est récente (KP_ANCIEN_S) : une valeur ancienne ne dit rien de l'activité du moment.
// Sur le hub, le Kp ne fonctionne que si la mesure de l'ionosphère est allumée : la page le dit.
/* global Vigie, VR, Systeme */
var VigieMeteoIono = (function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc;
  var ROUTE = "/api/v1/meteo/iono/settings";
  // Au-delà de cet âge, la page dit que la valeur du Kp est ancienne et ne conclut plus. L'heure d'une valeur
  // est le début de son créneau de 3 h : une valeur à jour a déjà jusqu'à 6 h, plus le délai de publication.
  // Neuf heures, soit trois créneaux : valeur provisoire, à confirmer par le responsable.
  var KP_ANCIEN_S = 9 * 3600;
  var T = {
    fr: {
      titre: "Ionosphère", active: "allumé", coupe: "éteint",
      roti: "Agitation mesurée par vos bases (ROTI)",
      rotiX: "Agitation de l’ionosphère, tirée des signaux de vos propres bases. Aucun service extérieur, aucune position envoyée.",
      kp: "Indice Kp de la NOAA",
      kpX: "Activité géomagnétique de la planète : un fichier public, le même pour tous. Aucune position n’est envoyée.",
      kpSansRoti: "L’indice Kp suit la mesure de l’ionosphère : allumez-la d’abord.",
      kpPasPret: "L’indice Kp n’est pas prêt : donnez d’abord son adresse (Avancé).",
      kpAttente: "Réglé : il reprendra avec la mesure de l’ionosphère, si vous le choisissez en l’allumant.",
      allumerQ: "Allumer la mesure de l’ionosphère ?",
      allumerX: ["L’indice Kp est déjà réglé sur ce hub. Avec lui, le hub téléchargera de nouveau son fichier à l’adresse réglée (Avancé). Aucune position n’est envoyée.",
        "Sans lui, seule la mesure par vos propres bases est allumée : le hub ne contacte aucun service."],
      avecKp: "Avec l’indice Kp", sansKp: "Sans l’indice Kp",
      reseau: "médiane du réseau", agitee: "la plus agitée :", unite: "TECU/min",
      reseauN: function (n) { return n > 1 ? n + " bases mesurées depuis moins d’une heure. Valeurs brutes, sans seuil." : "1 base mesurée depuis moins d’une heure. Valeurs brutes, sans seuil."; },
      sansMesure: "Aucune mesure encore : il faut des bases bifréquences en ligne.",
      mesureAncienne: function (q) { return "Aucune base mesurée depuis moins d’une heure. Dernière mesure : " + q + "."; },
      kpAncien: function (a) { return "valeur ancienne (il y a " + a + ") : elle ne dit pas s’il y a un orage magnétique en ce moment"; },
      calme: "pas d’orage magnétique", orage: function (g) { return "orage magnétique G" + g + " (échelle de la NOAA)"; },
      kpReleve: function (a) { return "Heure de la valeur : " + a + "."; },
      kpNonRecu: "Indice Kp non reçu.", kpTentative: function (a) { return "Dernière tentative il y a " + a + "."; },
      kpGarde: function (a) { return "Fichier non relu à la dernière tentative" + (a ? ", il y a " + a : "") + " : la dernière valeur reçue est gardée."; },
      kpCourbe: function (max) { return "Indice Kp sur 72 heures, plus haute valeur " + max; }, kpG1: "Trait en pointillé : Kp 5, début des orages magnétiques (G1) sur l’échelle de la NOAA.",
      rien: "Open-Meteo ne donne rien sur l’ionosphère.",
      sources: "Sources : vos bases · NOAA SWPC",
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
      roti: "Activity measured by your bases (ROTI)",
      rotiX: "Ionosphere activity, taken from the signals of your own bases. No outside service, no position sent.",
      kp: "NOAA Kp index",
      kpX: "Geomagnetic activity of the planet: a public file, the same for everyone. No position is sent.",
      kpSansRoti: "The Kp index follows the ionosphere measurement: turn that on first.",
      kpPasPret: "The Kp index is not ready: give its address first (Advanced).",
      kpAttente: "Set: it resumes with the ionosphere measurement, if you choose so when turning it on.",
      allumerQ: "Turn the ionosphere measurement on?",
      allumerX: ["The Kp index is already set on this hub. With it, the hub will download its file again from the set address (Advanced). No position is sent.",
        "Without it, only the measurement by your own bases is on: the hub contacts no service."],
      avecKp: "With the Kp index", sansKp: "Without the Kp index",
      reseau: "network median", agitee: "most active:", unite: "TECU/min",
      reseauN: function (n) { return n > 1 ? n + " bases measured within the last hour. Raw values, no threshold." : "1 base measured within the last hour. Raw values, no threshold."; },
      sansMesure: "No measurement yet: dual-frequency bases must be online.",
      mesureAncienne: function (q) { return "No base measured within the last hour. Last measurement: " + q + "."; },
      kpAncien: function (a) { return "old value (" + a + " ago): it does not tell whether there is a geomagnetic storm right now"; },
      calme: "no geomagnetic storm", orage: function (g) { return "geomagnetic storm G" + g + " (NOAA scale)"; },
      kpReleve: function (a) { return "Time of the value: " + a + "."; },
      kpNonRecu: "Kp index not received.", kpTentative: function (a) { return "Last attempt " + a + " ago."; },
      kpGarde: function (a) { return "File not read at the last attempt" + (a ? ", " + a + " ago" : "") + ": the last value received is kept."; },
      kpCourbe: function (max) { return "Kp index over 72 hours, highest value " + max; }, kpG1: "Dashed line: Kp 5, start of geomagnetic storms (G1) on the NOAA scale.",
      rien: "Open-Meteo gives nothing about the ionosphere.",
      sources: "Sources: your bases · NOAA SWPC",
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

  var PETIT = "font-size:13px;line-height:1.55;color:var(--ink2)";

  // Agitation du réseau : médiane, base la plus agitée (lien vers sa fiche), nombre de bases mesurées.
  function agitation(lg, d) {
    var x = T[lg], r = d.roti;
    if (!d.iono.enabled || !r || !r.enabled) { return ""; }
    var bs = Array.isArray(r.bases) ? r.bases : [], n = r.network || {};
    if (!bs.length && r.last_measured_utc) {
      return '<div data-mt-roti="ancien" style="margin-top:6px;' + PETIT + '">' + esc(x.mesureAncienne(VR.moment(r.last_measured_utc, lg))) + "</div>";
    }
    if (!bs.length || typeof n.median !== "number") { return '<div data-mt-roti="vide" style="margin-top:6px;' + PETIT + '">' + esc(x.sansMesure) + "</div>"; }
    var pire = bs.filter(function (b) { return b.mountpoint === n.worst; })[0];
    return '<div data-mt-roti="recu" style="margin-top:6px;font-size:14px;line-height:1.6;color:var(--ink)"><div>' + esc(x.reseau) + " <b>" + esc(VR.nombre(n.median, lg, 2)) + "</b> " + x.unite + "</div>" +
      (pire ? "<div>" + esc(x.agitee) + ' <a href="base.html#' + encodeURIComponent(pire.mountpoint) + '" style="color:var(--ink);font-weight:600;text-decoration:underline">' + esc(pire.mountpoint) + "</a> <b>" + esc(VR.nombre(pire.median, lg, 2)) + "</b></div>" : "") +
      '<div style="' + PETIT + '">' + esc(x.reseauN(bs.length)) + "</div></div>";
  }

  // Série de 72 h, en paliers, de 0 à 9 ; le seul repère est le début de l'échelle G de la NOAA (Kp 5).
  function courbeKp(lg, serie) {
    var x = T[lg], pts = serie.map(function (p) { return [Date.parse(p.t), p.kp]; }).filter(function (p) { return isFinite(p[0]) && typeof p[1] === "number"; });
    if (pts.length < 2) { return ""; }
    var fin = pts[pts.length - 1][0], debut = fin - 72 * 36e5;
    var y = function (v) { return (4 + (9 - Math.max(0, Math.min(9, v))) / 9 * 72).toFixed(1); }, xx = function (t) { return ((t - debut) / (fin - debut) * 1000).toFixed(1); };
    var dd = "", prec = null, max = 0;
    pts.forEach(function (p) {
      if (p[0] < debut) { return; }
      // Trou de plus de 6 h : la courbe s'interrompt, rien n'est inventé entre les deux.
      dd += prec === null || p[0] - prec[0] > 216e5 ? "M" + xx(p[0]) + " " + y(p[1]) : "H" + xx(p[0]) + "V" + y(p[1]);
      prec = p; max = Math.max(max, p[1]);
    });
    var trait = function (v, tirets) { return '<path d="M0 ' + y(v) + 'H1000" fill="none" vector-effect="non-scaling-stroke"' + (tirets ? ' stroke-dasharray="4 4"' : "") + ' style="stroke:var(--' + (tirets ? "mut" : "line") + ')"/>'; };
    return '<div style="display:flex;gap:8px;margin-top:8px;max-width:560px"><div aria-hidden="true" style="position:relative;width:12px;height:80px;font-size:11px;color:var(--mut)"><span style="position:absolute;top:-4px">9</span><span style="position:absolute;top:29px">5</span><span style="position:absolute;bottom:-3px">0</span></div>' +
      '<svg data-mt-kp-courbe role="img" aria-label="' + esc(x.kpCourbe(ecritKp(max, lg))) + '" viewBox="0 0 1000 80" preserveAspectRatio="none" style="flex:1;min-width:0;height:80px;display:block">' +
      trait(9) + trait(5, true) + trait(0) + '<path d="' + dd + '" fill="none" stroke-width="2.2" vector-effect="non-scaling-stroke" style="stroke:var(--G)"/></svg></div>' +
      '<div style="display:flex;justify-content:space-between;max-width:560px;font-size:12px;color:var(--mut);padding-left:20px"><span>' + esc(VR.moment(new Date(debut).toISOString(), lg)) + "</span><span>" + esc(VR.moment(new Date(fin).toISOString(), lg)) + "</span></div>" +
      '<div style="font-size:12px;line-height:1.5;color:var(--mut)">' + esc(x.kpG1) + "</div>";
  }

  function ecritKp(v, lg) { return VR.nombre(v, lg, v % 1 ? 2 : 0); } // « 3 », « 3,33 »

  // Indice Kp : valeur, échelle G de la NOAA (ou « valeur ancienne », sans conclure), heure de la valeur,
  // 72 h ; ou « non reçu » avec l'âge de la dernière tentative.
  function indiceKp(lg, d, duree) {
    var x = T[lg], k = d.kp || {}, l = k.latest, essai = k.fetched_at ? (Date.now() - Date.parse(k.fetched_at)) / 1000 : NaN, age = isFinite(essai) ? duree(Math.max(0, essai), lg) : "";
    if (!l || typeof l.kp !== "number") {
      return '<div data-mt-kp="absent" style="margin-top:6px;font-size:14px;color:var(--ink)">' + esc(x.kpNonRecu + (age ? " " + x.kpTentative(age) : "")) + "</div>";
    }
    var g = Number(l.g_scale) || 0, vieux = (Date.now() - Date.parse(l.t)) / 1000;
    var verdict = vieux > KP_ANCIEN_S ? '<span data-mt-kp-ancien style="color:var(--warnt)">' + esc(x.kpAncien(duree(vieux, lg))) + "</span>" :
      g > 0 ? '<span data-mt-orage="' + g + '" style="font-weight:600;color:var(--warnt)"><span aria-hidden="true">▲ </span>' + esc(x.orage(g)) + "</span>" : esc(x.calme);
    return '<div data-mt-kp="recu" style="margin-top:6px"><div style="font-size:14px;color:var(--ink)"><b>' + esc("Kp " + ecritKp(l.kp, lg)) + "</b> · " + verdict + "</div>" +
      (l.t ? '<div style="' + PETIT + '">' + esc(x.kpReleve(VR.moment(l.t, lg))) + "</div>" : "") +
      (k.error ? '<div data-mt-kp-garde style="' + PETIT + '">' + esc(x.kpGarde(age)) + "</div>" : "") + courbeKp(lg, Array.isArray(k.series) ? k.series : []) + "</div>";
  }

  return {
    id: "ionosphere", icone: "caster", classe: "c6",
    titre: function (lg) { return T[lg].titre; },
    lire: function (api, d) {
      return VR.lire(api, ROUTE).then(function (i) {
        d.iono = i;
        d.kp = null; d.roti = null;
        if (!i || !i.enabled) { return null; }
        return Promise.all([VR.lire(api, "/api/v1/meteo/iono/bases").then(function (r) { d.roti = r; }),
          i.kp_enabled ? VR.lire(api, "/api/v1/meteo/kp").then(function (k) { d.kp = k; }) : null]);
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
        kp = indiceKp(lg, d, M.duree);
      } else if (!i.enabled && i.kp_enabled) {
        kp = '<div data-mt-kp="attente" style="margin-top:6px;font-size:13px;color:var(--mut)">' + esc(x.kpAttente) + "</div>";
      }
      return (i.setting_unreadable ? '<div data-mt-illisible>' + S.message("err", esc(x.illisible)) + "</div>" : "") +
        M.rangee(b[0], esc(x.rotiX), agitation(lg, d)) + M.rangee(b[1], esc(x.kpX), kp) +
        M.note(esc(x.rien)) + M.note(esc(x.sources)) +
        M.volet("iono-avance", esc(x.avance), '<div class="fg">' + champs(lg, d).map(function (c) { return M.champ(c); }).join("") + "</div>", false);
    },
    ecritures: function (lg, d, M) {
      var cs = champs(lg, d).filter(function (c) { return M.modifie(c); });
      return cs.length ? [{ route: ROUTE, corps: corps(lg, d, M, {}), ids: cs.map(function (c) { return c.id; }) }] : [];
    }
  };
})();
