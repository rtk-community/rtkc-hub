// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, onglet « Réseau » : éléments communs aux pages du groupe (caster, flux,
// sessions, transformations, VBS, calculs GNSS). Composants (balisage exact) :
// en-tête de page, tête de panneau,
// boutons, points d'état, listes du téléphone, états sans donnée, gabarit « fonction éteinte ».
// Aucune donnée ici : chaque page remplit ces composants avec les réponses du hub.
//
// Téléphone : le contenu change (listes au lieu des tableaux) ; la
// page choisit la forme selon la largeur de la fenêtre et se réécrit quand on passe la limite.
/* global Vigie */
var VR = (function () {
  "use strict";
  var esc = Vigie.esc;
  var LIMITE_TEL = 700;
  var rendre = null;
  var dernier = null;

  function tel() { return window.innerWidth < LIMITE_TEL; }
  window.addEventListener("resize", function () {
    var t = tel();
    if (dernier !== null && t !== dernier && rendre) { rendre(); }
    dernier = t;
  });
  // Appelé par chaque page dans brancher() : pour se réécrire au passage de la limite.
  function suivre(outils) { rendre = outils.rendre; dernier = tel(); }

  // ---- icônes (traits)
  function ico(chemins, o) {
    o = o || {};
    var t = o.taille || 18;
    return '<svg aria-hidden="true" width="' + t + '" height="' + t + '" viewBox="0 0 24 24" fill="none" stroke="' +
      (o.couleur || "currentColor") + '" stroke-width="' + (o.trait || "1.7") +
      '" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + chemins + "</svg>";
  }
  var I = {
    caster: '<path d="M12 20V12"/><path d="M8.500 15.500a5 5 0 1 1 7 0M5.500 18.500a9 9 0 1 1 13 0"/>',
    base: '<path d="M12 21V11"/><circle cx="12" cy="9" r="2"/><path d="M7.5 13a6 6 0 0 1 0-8M16.500 5a6 6 0 0 1 0 8M4.500 15.500a10 10 0 0 1 0-13M19.500 2.500a10 10 0 0 1 0 13"/><path d="M8 21h8"/>',
    vbs: '<circle cx="12" cy="12" r="3"/><circle cx="4.500" cy="5" r="1.800"/><circle cx="19.500" cy="5" r="1.800"/><circle cx="4.500" cy="19" r="1.800"/><circle cx="19.500" cy="19" r="1.800"/><path d="m6 6.300 3.700 3.500M18 6.300l-3.700 3.500M6 17.700l3.700-3.500M18 17.700l-3.700-3.500"/>',
    puce: '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9.5 2.5v3.5M14.5 2.5v3.5M9.5 18v3.5M14.5 18v3.5M2.5 9.5H6M2.5 14.5H6M18 9.5h3.5M18 14.5h3.5"/>',
    courbe: '<path d="M3 12h4l2.5-7 5 14 2.5-7h4"/>',
    reglages: '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/>',
    recharger: '<path d="M20 12a8 8 0 1 1-2.600-5.900"/><path d="M20 4v5h-5"/>',
    fleche: '<path d="M5 12h14M13.500 6.500 19 12l-5.500 5.500"/>',
    plus: '<path d="M12 5v14M5 12h14"/>',
    coche: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>',
    alerte: '<path d="M12 3.5 22 20H2z"/><path d="M12 10v4.5M12 17.2v.3"/>',
    horloge: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.500 2"/>',
    inconnu: '<circle cx="12" cy="12" r="9"/><path d="M9.500 9.500a2.500 2.500 0 1 1 3.500 2.300c-.700.300-1 .900-1 1.600v.600"/><path d="M12 17.200v.3"/>',
    coupe: '<path d="M12 3v8"/><path d="M6.300 6.800a8 8 0 1 0 11.400 0"/>',
    cadenas: '<rect x="5" y="10.500" width="14" height="10" rx="2"/><path d="M8 10.500V8a4 4 0 0 1 8 0v2.500"/>',
    enregistrer: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>'
  };

  var POLICE_TITRE = "font-family:'Bricolage Grotesque','IBM Plex Sans',sans-serif";
  var MONO = "font-family:'IBM Plex Mono',ui-monospace,monospace";
  var BOUTON = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font:600 14px Verdana,Geneva,'DejaVu Sans',sans-serif;cursor:pointer;";

  // En-tête de page : titre, phrase, actions à droite.
  function ph(titre, texte, actions) {
    return '<div class="ph"><div><h1>' + titre + "</h1><p>" + texte + '</p></div><div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">' +
      (actions || "") + "</div></div>";
  }
  // Tête de panneau : icône, titre, texte à droite (facultatif).
  function tete(icone, titre, droite) {
    return '<div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex">' +
      ico(I[icone] || icone) + '</span><h2 style="margin:0;' + POLICE_TITRE + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' +
      titre + "</h2>" + (droite === undefined || droite === null ? "" :
      // Compteur à droite : jamais coupé (« 3 réglages » restait cassé en « 3 / réglag / es » à côté d'un long titre).
      '<span style="margin-left:auto;flex:none;white-space:nowrap;' + MONO + ';font-size:13px;color:var(--mut);text-align:right">' + droite + "</span>") + "</div>";
  }
  // Bouton : o.primaire (fond encre), o.icone (nom de I ou chemins), o.attrs (attributs en plus).
  function bouton(texte, o) {
    o = o || {};
    var fond = o.primaire ? "background:var(--ink);color:var(--onacc);border:1px solid var(--ink)" :
      "background:transparent;color:var(--ink);border:1px solid var(--line)";
    return '<button type="button"' + (o.attrs || "") + ' style="' + BOUTON + fond + '">' +
      (o.icone ? ico(I[o.icone] || o.icone, { taille: 16, trait: "2" }) : "") + texte + "</button>";
  }
  // Point d'état : ok (rond vert), warn (carré, hachuré pour les daltoniens), err.
  function point(etat, texte) {
    var forme = etat === "ok" ? '<span class="" aria-hidden="true" style="flex:none;width:10px;height:10px;border-radius:50%;background:var(--ok)"></span>' :
      // Éteint, ou rien à dire : un état normal, en gris (cercle vide), jamais la couleur d'une anomalie.
      etat === "mut" ? '<span aria-hidden="true" style="flex:none;width:10px;height:10px;border-radius:50%;border:2px solid var(--mut)"></span>' :
      '<span class="' + (etat === "err" ? "he" : "hw") + '" aria-hidden="true" style="flex:none;width:10px;height:10px;border-radius:2px;background:var(--' +
      (etat === "err" ? "err" : "warn") + ')"></span>';
    return '<span style="display:inline-flex;align-items:center;white-space:nowrap;gap:7px;font-size:13px;color:var(--ink)">' + forme + texte + "</span>";
  }
  // Ligne d'une liste du téléphone : nom (chasse fixe), élément à droite, ligne de détail.
  function ligneTel(nom, droite, detail, o) {
    o = o || {};
    return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center"><span style="font-weight:600;min-width:0"><span style="' +
      MONO + '">' + nom + "</span></span>" + droite + '</span><span style="font-size:12.5px;color:var(--mut);line-height:1.45">' + detail + "</span>" + (o.apres || "") + "</div>";
  }
  function petitMut(t) { return '<span style="font-size:12.5px;color:var(--mut)">' + t + "</span>"; }

  // Puce de filtre.
  function puce(texte, nombre, actif, attrs) {
    return '<a href="#"' + (actif ? ' aria-current="true"' : "") + (attrs || "") +
      ' style="display:inline-flex;align-items:center;gap:8px;min-height:40px;padding:0 14px;border-radius:999px;font-size:13.5px;font-weight:500;' +
      (actif ? "border:1px solid var(--ink);background:var(--ink);color:var(--bg)" : "border:1px solid var(--line);background:transparent;color:var(--ink2)") +
      '">' + texte + '<span style="' + MONO + ';font-size:12px;opacity:.8">' + nombre + "</span></a>";
  }

  // États sans donnée : « vide », « inconnu », « coupe » ; action
  // facultative {texte, href, icone}.
  function vide(sorte, titre, texte, action) {
    var ic = sorte === "inconnu" ? I.inconnu : sorte === "coupe" ? I.coupe : I.horloge;
    return '<div class="vide" role="status"><span class="vi">' + ico(ic, { taille: 20 }) + '</span><div style="min-width:0"><p class="vt">' + titre +
      '</p><p class="vx">' + texte + "</p>" + (action ? '<a class="va" href="' + action.href + '"' + (action.attrs || "") + ">" +
      ico(I[action.icone || "recharger"], { taille: 16 }) + "<span>" + action.texte + "</span></a>" : "") + "</div></div>";
  }
  var VIDE_TXT = {
    fr: { rien: "Rien encore enregistré", inconnue: "Donnée inconnue", pasZero: " La valeur n'est pas zéro : elle n'est pas connue.", reessayer: "Réessayer" },
    en: { rien: "Nothing recorded yet", inconnue: "Unknown data", pasZero: " The value is not zero: it is not known.", reessayer: "Try again" }
  };
  function inconnu(lg, raison) {
    var t = VIDE_TXT[lg];
    return vide("inconnu", t.inconnue, raison + t.pasZero, { texte: t.reessayer, href: "#" });
  }
  // « Réessayer » des états inconnus : relit les données de la page.
  function brancherReessayer(main, outils) {
    main.querySelectorAll(".vide a.va[href='#']").forEach(function (a) {
      a.addEventListener("click", function (ev) { ev.preventDefault(); outils.rafraichir(); });
    });
  }

  // Gabarit « fonction éteinte » : pastille cadenas, titre, phrases, actions.
  function eteinte(o) {
    var grand = o.grand !== false;
    return '<section class="p offcard c' + (o.colonnes || 12) + '"><span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid var(--ink2);color:var(--ink);font-size:12.500px;font-weight:600;white-space:nowrap">' +
      ico(I.cadenas, { taille: 14, trait: "2", couleur: "var(--ink2)" }) + o.pastille + '</span><h2 style="margin:0;' + POLICE_TITRE + ";font-weight:600;font-size:" +
      (grand ? "26" : "18") + 'px;letter-spacing:-.01em">' + o.titre + "</h2>" + o.phrases.map(function (p, i) {
        return '<p style="margin:0;font-size:' + (grand ? (i === 0 ? "15" : "14") : "14") + 'px;line-height:1.55;color:var(--ink2);max-width:62ch">' + p + "</p>";
      }).join("") + (o.actions ? '<div style="display:flex;gap:10px;flex-wrap:wrap">' + o.actions + "</div>" : "") + "</section>";
  }

  // Message : ok, warn ou err.
  function message(sorte, texte) {
    var c = sorte === "err" ? "err" : sorte === "ok" ? "ok" : "warn";
    var ic = sorte === "err" ? '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>' : sorte === "ok" ? I.coche : I.horloge;
    return '<div class="msg" role="' + (sorte === "err" ? "alert" : "status") + '" style="display:flex;gap:10px;align-items:flex-start;margin:12px 0;padding:12px 14px;border-radius:12px;font-size:14px;line-height:1.45;border:1px solid color-mix(in srgb,var(--' + c +
      ') 45%,transparent);background:color-mix(in srgb,var(--' + c + ') 10%,transparent);color:var(--ink)">' +
      ico(ic, { taille: 18, trait: "2", couleur: "var(--" + c + ")" }) + "<span>" + esc(texte) + "</span></div>";
  }

  // ---- formats
  function nombre(n, lg, dec) {
    if (typeof n !== "number" || !isFinite(n)) { return "—"; }
    return n.toLocaleString(lg === "en" ? "en-GB" : "fr-FR", { minimumFractionDigits: dec || 0, maximumFractionDigits: dec || 0 });
  }
  // Octets : « 4,1 Mo », « 212 Mo », « 1,4 Go » ; une décimale sous 10.
  function octets(b, lg) {
    if (typeof b !== "number" || !isFinite(b) || b < 0) { return "—"; }
    var u = lg === "en" ? ["B", "kB", "MB", "GB", "TB"] : ["o", "ko", "Mo", "Go", "To"], i = 0;
    while (b >= 1000 && i < u.length - 1) { b /= 1000; i++; }
    var d = i > 0 && b < 10 ? 1 : 0;
    return nombre(Math.round(b * (d ? 10 : 1)) / (d ? 10 : 1), lg, d) + " " + u[i];
  }
  // Débit : « 3,1 Mo/s ».
  function debit(bps, lg) { var o = octets(bps, lg); return o === "—" ? o : o + "/s"; }
  // Durée : « 0 h 22 », « 7 h 11 » ; un jour ou plus : « 3 j » (« 3 d »).
  function duree(s, lg) {
    if (typeof s !== "number" || !isFinite(s) || s < 0) { return "—"; }
    if (s >= 86400) { return Math.floor(s / 86400) + (lg === "en" ? " d" : " j"); }
    var h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
    return h + " h " + String(m).padStart(2, "0");
  }
  // Heure locale « 10:21 » ; « hier 18:40 » ; sinon date courte.
  function moment(iso, lg) {
    var d = iso ? new Date(iso) : null;
    if (!d || isNaN(d.getTime())) { return "—"; }
    var hm = String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0");
    var auj = new Date(), hier = new Date(auj.getTime() - 86400000);
    var meme = function (a, b) { return a.getFullYear() === b.getFullYear() && a.getMonth() === b.getMonth() && a.getDate() === b.getDate(); };
    if (meme(d, auj)) { return hm; }
    if (meme(d, hier)) { return (lg === "en" ? "yesterday " : "hier ") + hm; }
    return d.toLocaleDateString(lg === "en" ? "en-GB" : "fr-FR", { day: "numeric", month: "short" }) + " " + hm;
  }

  // Lecture tolérante : null si la route ne répond pas (404, droits), l'erreur « hub muet » remonte.
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return null; });
  }
  // Fonctions éteintes de l'onglet (gabarit « fonction éteinte » : sous-onglet au cadenas,
  // avec la raison pour les lecteurs d'écran). Le VBS est éteint quand le hub tourne sans
  // VBS_ENABLE=1 (GET /api/v1/vbs : « enabled » faux). Rien d'éteint si l'état n'est pas connu.
  var RAISON = { fr: " : éteinte sur ce hub", en: " : off on this hub" };
  function lireVbs(api) { return lire(api, "/api/v1/vbs"); }
  function eteints(vbs) {
    return vbs && vbs.enabled === false ? { "vbs.html": RAISON } : null;
  }
  // Raison d'un échec d'action, pour le message : texte d'erreur du hub, ou « pas de réponse » (502,
  // 503, 504 ou réseau : le hub, ou le service qu'il joint, comme le caster, ne répond pas).
  function raison(e, lg) {
    if (e instanceof Vigie.Muet) {
      return (lg === "en" ? "no usable answer" : "pas de réponse utilisable") + (e.statut ? " (HTTP " + e.statut + ")" : "") +
        (lg === "en" ? ": the hub, or the service it reaches (such as the caster), is unreachable." : " : le hub, ou le service qu’il joint (comme le caster), est injoignable.");
    }
    if (e && e.code === "caster_refused" && lg === "en") { return "the caster refused a file and keeps the previous one (" + e.message + ")"; }
    return e && e.message ? e.message : "?";
  }
  // Confirmation : la boîte du navigateur.
  function confirmer(texte) { return window.confirm(texte); }

  function rang2(lg, page, arrets) {
    var f = typeof VigieMenus !== "undefined" && VigieMenus.famille(lg, page);
    if (!f || !f.liens.length) { return ""; }
    return '<nav class="r2" aria-label="' + esc(f.nom) + '">' + f.liens.map(function (l) {
      var stop = arrets && arrets[l[0]], label = stop ? l[1] + stop[lg] : l[1];
      return '<a href="' + l[0] + '"' + (page === l[0] ? ' aria-current="page"' : "") +
        (stop ? ' aria-label="' + esc(label) + '" title="' + esc(label) + '"' : "") + ">" +
        (stop ? ico('<rect x="5" y="10" width="14" height="11" rx="2"/><path d="M8 10V7a4 4 0 0 1 8 0v3"/>',{taille:16}) : "") +
        esc(l[1]) + (stop ? '<span style="position:absolute;width:1px;height:1px;overflow:hidden">' + esc(stop[lg]) + "</span>" : "") + "</a>";
    }).join("") + "</nav>";
  }

  return {
    rang2: rang2, tel: tel, suivre: suivre, ico: ico, I: I, ph: ph, tete: tete, bouton: bouton, point: point, ligneTel: ligneTel,
    petitMut: petitMut, puce: puce, vide: vide, inconnu: inconnu, brancherReessayer: brancherReessayer, VIDE_TXT: VIDE_TXT, eteinte: eteinte, message: message,
    lireVbs: lireVbs, eteints: eteints, nombre: nombre, octets: octets, debit: debit, duree: duree, moment: moment, lire: lire, confirmer: confirmer, raison: raison,
    MONO: MONO, POLICE_TITRE: POLICE_TITRE, BOUTON: BOUTON, esc: esc
  };
})();
