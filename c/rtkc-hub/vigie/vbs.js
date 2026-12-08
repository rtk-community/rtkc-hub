// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › VBS. VBS éteint : l'état « fonction éteinte »
// (pastille au cadenas, phrase, moyen de l'allumer), quand
// GET /api/v1/vbs dit « enabled » faux. VBS allumé : les chiffres réels de GET /api/v1/vbs (point de
// montage, bases retenues, rovers servis, fichiers de vbsd), au design des panneaux Vigie. La vue
// détaillée (carte de couverture, décisions, sondes) n'est pas encore écrite :
// la page le dit (« non disponible »).
// Texte propre au hub C : le hub Rust disait « Disponible avec le hub C » ; ici la
// fonction existe et s'allume par un réglage du hub.
/* global Vigie, VR */
(function () {
  "use strict";
  var TXT = {
    fr: {
      titre: "VBS (station virtuelle)", phrase: "Une base virtuelle calculée près de chaque rover, à partir des bases voisines.",
      pastille: "Éteinte sur ce hub", h2: "Cette fonction est éteinte sur ce hub.",
      p1: "Les bases virtuelles sont calculées par le service vbsd, que le hub ne lance que si la variable VBS_ENABLE vaut 1.",
      p2: "Pour l’allumer : réglez VBS_ENABLE=1 dans la configuration du hub, puis redémarrez le hub. Vos bases, vos comptes et vos réglages ne changent pas.",
      manuel: "En savoir plus dans le manuel", inconnu: "L’état du VBS n’a pas pu être lu.",
      allume: "Allumé sur ce hub", etat: "État du service", pm: "Point de montage", tuiles: "Tuiles", repere: "Repère",
      decide: "Programme vbsd", decideOk: "présent", decideNon: "absent", bases: "Bases du VBS",
      total: "Bases connues", incluses: "Retenues", fiables: "Fiables", direct: "En direct", rovers: "Rovers",
      roversVbs: "Rovers servis par le VBS", roversPm: "Rovers sur le point de montage", flux: "Flux des bases vers vbsd",
      fichiers: "Fichiers de vbsd", present: "présent", absent: "absent",
      detailT: "Vue détaillée non disponible", detailX: "La carte de couverture, les décisions et les sondes ne sont pas encore affichées : seuls les chiffres ci-dessus sont montrés."
    },
    en: {
      titre: "VBS (virtual station)", phrase: "A virtual base computed near each rover, from the neighbouring bases.",
      pastille: "Off on this hub", h2: "This feature is off on this hub.",
      p1: "Virtual bases are computed by the vbsd service, which the hub only starts when the VBS_ENABLE variable is 1.",
      p2: "To turn it on: set VBS_ENABLE=1 in the hub configuration, then restart the hub. Your bases, accounts and settings do not change.",
      manuel: "Read more in the manual", inconnu: "The VBS state could not be read.",
      allume: "On on this hub", etat: "Service state", pm: "Mountpoint", tuiles: "Tiles", repere: "Frame",
      decide: "vbsd program", decideOk: "present", decideNon: "missing", bases: "VBS bases",
      total: "Known bases", incluses: "Kept", fiables: "Trusted", direct: "Live", rovers: "Rovers",
      roversVbs: "Rovers served by the VBS", roversPm: "Rovers on the mountpoint", flux: "Base feeds to vbsd",
      fichiers: "vbsd files", present: "present", absent: "missing",
      detailT: "Detailed view not available", detailX: "The coverage map, decisions and probes are not available yet: only the figures above are shown."
    }
  };
  function kv(k, v) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;padding:9px 0;border-top:1px solid var(--line);font-size:14px"><span style="color:var(--ink2)">' +
      k + '</span><span style="font-family:\'IBM Plex Mono\',monospace;text-align:right">' + v + "</span></div>";
  }
  function n(x, lg) { return typeof x === "number" ? VR.nombre(x, lg) : "—"; }
  // VBS allumé : chiffres réels de GET /api/v1/vbs.
  function allume(lg, t, v) {
    var b = v.bases || {}, s = v.sessions || {}, f = v.files || {};
    var fic = function (x) { return x && x.present ? t.present : t.absent; };
    return VR.ph(t.titre, t.phrase, "") + '<div class="g">' +
      '<section class="p c6">' + VR.tete("caster", t.etat, VR.point("ok", t.allume)) +
        kv(t.pm, VR.esc(v.mountpoint || "—")) + kv(t.tuiles, VR.esc(v.tiles || "—")) + kv(t.repere, VR.esc(v.frame || "—")) +
        kv(t.decide, v.decide_available ? t.decideOk : t.decideNon) + "</section>" +
      '<section class="p c6">' + VR.tete("caster", t.bases, "") + kv(t.total, n(b.total, lg)) + kv(t.incluses, n(b.included, lg)) +
        kv(t.fiables, n(b.trusted, lg)) + kv(t.direct, n(b.live, lg)) + "</section>" +
      '<section class="p c6">' + VR.tete("caster", t.rovers, "") + kv(t.roversVbs, n(s.rovers_vbs, lg)) + kv(t.roversPm, n(s.rovers_on_mountpoint, lg)) +
        kv(t.flux, n(s.vbsd_feeds, lg)) + "</section>" +
      '<section class="p c6">' + VR.tete("caster", t.fichiers, VR.esc(f.dir || "")) + kv("base_cache.json", fic(f.base_cache)) +
        kv("coordinates.json", fic(f.coordinates)) + "</section>" +
      '<section class="p c12">' + VR.vide("inconnu", t.detailT, t.detailX) + "</section></div>";
  }
  Vigie.page({
    onglet: "caster.html", sous: "vbs.html",
    titre: { fr: "VBS (station virtuelle)", en: "VBS (virtual station)" },
    intervalle: 30000,
    eteints: function (d) { return d ? VR.eteints(d.vbs) : null; },
    charger: function (api) {
      return VR.lireVbs(api).then(function (v) {
        return { vbs: v };
      });
    },
    contenu: function (lg, d) {
      var t = TXT[lg];
      if (!d.vbs) { return VR.ph(t.titre, t.phrase, "") + '<div class="g"><section class="p c12">' + VR.inconnu(lg, t.inconnu) + "</section></div>"; }
      if (d.vbs.enabled) { return allume(lg, t, d.vbs); }
      return VR.ph(t.titre, t.phrase, "") + '<div class="g">' + VR.eteinte({ pastille: t.pastille, titre: t.h2, phrases: [t.p1, t.p2],
        actions: VR.bouton(t.manuel, { icone: "fleche" }) }) + "</div>";
    },
    brancher: function (main, d, o) {
      VR.suivre(o);
      VR.brancherReessayer(main, o);
      var b = main.querySelector(".offcard button");
      if (b) { b.addEventListener("click", function () { location.assign("/manuel"); }); }
    }
  });
})();
