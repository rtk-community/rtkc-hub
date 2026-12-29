// SPDX-License-Identifier: AGPL-3.0-or-later
// VBS+ est à l'étude : la page le dit et mène au VBS. Le tableau de bord reste dans moteurs-commun.js,
// prêt à revenir (voir VBS_PLUS dans menus-ajoutes.js).
/* global Moteurs, Vigie, VigieMenus, VR */
if (VigieMenus.vbsPlus) {
  Moteurs.page("vbs-plus", "vbs-plus.html");
} else {
  Vigie.page({
    onglet: "caster.html", sous: "vbs.html", titre: { fr: "VBS+", en: "VBS+" },
    // Toujours un objet : sans données, la coquille laisse la page vide.
    charger: function (api) { return api("/api/v1/me").then(function (me) { VigieMenus.reseau(me); return { me: me }; }); },
    contenu: function (lg, d) {
      // La page VBS est fermée aux propriétaires de bases : la phrase reste, sans le lien.
      var en = lg === "en", droit = !!d.me && d.me.role !== "owner";
      return VR.ph("VBS+", en ? "VBS+ is under study. It is off and not available." : "VBS+ est à l’étude. Il est éteint et non disponible.",
        droit ? '<a class="mot-lien" href="vbs.html">' + (en ? "Open the VBS page" : "Ouvrir la page VBS") + VR.ico(VR.I.fleche, { taille: 15 }) + "</a>" : "");
    }
  });
}
