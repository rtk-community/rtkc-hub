// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : éléments communs des pages de l'onglet « Système » (serveur, comptes,
// données…). Chaque élément reprend le balisage commun des pages du hub : en-tête de page, panneau et son titre,
// ligne clé-valeur, tuile chiffrée, suggestion, champ, bouton, état sans donnée
// (systeme-etats-vides.html), fenêtre de dialogue (base-qvnt-prevenir.html), message. Aucune valeur
// fictive : les pages y mettent les données du hub.
/* global Vigie */
var Systeme = (function () {
  "use strict";
  var MONO = "'IBM Plex Mono',ui-monospace,monospace";
  var DISP = "'Bricolage Grotesque','IBM Plex Sans',sans-serif";
  var BTN = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;" +
    "font:600 14px Verdana,Geneva,'DejaVu Sans',sans-serif;cursor:pointer;";
  var IC = {
    relancer: '<path d="M20 12a8 8 0 1 1-2.600-5.900"/><path d="M20 4v5h-5"/>',
    pouls: '<path d="M3 12h4l2.5-7 5 14 2.5-7h4"/>',
    ok: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>',
    attention: '<path d="M12 3.5 22 20H2z"/><path d="M12 10v4.5M12 17.2v.3"/>',
    puce: '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9.5 2.5v3.5M14.5 2.5v3.5M9.5 18v3.5M14.5 18v3.5M2.5 9.5H6M2.5 14.5H6M18 9.5h3.5M18 14.5h3.5"/>',
    maison: '<path d="M3 11.5 12 4l9 7.5"/><path d="M5.5 10v9.5h13V10"/><path d="M10 19.5v-5h4v5"/>',
    plus: '<path d="M12 5v14M5 12h14"/>',
    personne: '<circle cx="12" cy="8.500" r="3.500"/><path d="M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500"/>',
    reglages: '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/>',
    oeil: '<path d="M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z"/><circle cx="12" cy="12" r="3"/>',
    croix: '<path d="M6 6l12 12M18 6 6 18"/>',
    caster: '<path d="M12 20V12"/><path d="M8.500 15.500a5 5 0 1 1 7 0M5.500 18.500a9 9 0 1 1 13 0"/>',
    boitier: '<rect x="3" y="7" width="18" height="10" rx="2"/><path d="M7 12h.01M10.500 12h.01M15 12h3"/>',
    lien: '<path d="M10 14a4 4 0 0 0 5.700 0l3-3a4 4 0 0 0-5.700-5.700l-1 1"/><path d="M14 10a4 4 0 0 0-5.700 0l-3 3a4 4 0 0 0 5.700 5.700l1-1"/>',
    disque: '<ellipse cx="12" cy="6" rx="7.5" ry="3"/><path d="M4.5 6v12c0 1.7 3.4 3 7.5 3s7.5-1.3 7.5-3V6"/><path d="M4.5 12c0 1.7 3.4 3 7.5 3s7.5-1.3 7.5-3"/>',
    fleche: '<path d="M5 12h14M13.500 6.500 19 12l-5.500 5.500"/>',
    horloge: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.500 2"/>',
    arret: '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>',
    telecharger: '<path d="M12 4v11M7.500 11 12 15.500 16.500 11"/><path d="M4.500 20h15"/>',
    loupe: '<circle cx="10.5" cy="10.5" r="6.5"/><path d="m15.500 15.500 5 5"/>',
    eteint: '<path d="M12 3v8"/><path d="M6.300 6.800a8 8 0 1 0 11.400 0"/>',
    inconnu: '<circle cx="12" cy="12" r="9"/><path d="M9.500 9.500a2.500 2.500 0 1 1 3.500 2.300c-.700.300-1 .900-1 1.600v.600"/><path d="M12 17.200v.3"/>'
  };
  function esc(s) { return Vigie.esc(s); }
  function ico(nom, taille, trait, epaisseur) {
    return '<svg aria-hidden="true" width="' + taille + '" height="' + taille + '" viewBox="0 0 24 24" fill="none" stroke="' + (trait || "currentColor") +
      '" stroke-width="' + epaisseur + '" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + IC[nom] + "</svg>";
  }
  // Bouton : contour (par défaut) ou plein ; icône de 16 px facultative. L'action (o.act, o.donnee)
  // est notée dans le registre ; le bouton porte son propre numéro (data-vr="rendu:numéro"), lu puis
  // retiré par relier : la liaison se fait par identifiant, jamais par la position du bouton dans la
  // page (un bouton de plus dans <main>, comme « Réessayer » du bandeau « hub muet », décalait
  var registre = [], rendu = 0;
  function marque(o) {
    return registre.push(o && o.act ? { act: o.act, donnee: o.donnee } : null) - 1;
  }
  function bouton(libelle, o) {
    o = o || {};
    // Refusé par le hub et par la machine pendant une mise à jour du hub, ou qui effacerait celle qui est demandée
    // (o.maj) : grisé, raison écrite par gele(). « Annuler la demande » de mise à jour (o.maj: "annuler") reste actif avant le début.
    if (o.desactive || (o.maj && gelee() && !(o.maj === "annuler" && gelee() === "demande"))) { return '<button type="button" disabled style="' + BTN + 'background:transparent;color:var(--mut);border:1px solid var(--line);cursor:not-allowed">' + (o.icone ? ico(o.icone, 16, null, 2) : "") + libelle + "</button>"; }
    var st = BTN + (o.plein ? "background:var(--ink);color:var(--onacc);border:1px solid var(--ink)"
      : o.danger ? "background:var(--warn);color:var(--onacc);border:1px solid var(--warn)"
        : "background:transparent;color:var(--ink);border:1px solid var(--line)");
    var id = o.horsPage ? "" : ' data-vr="' + rendu + ":" + marque(o) + '"';
    return '<button type="button" style="' + st + '"' + (o.attrs || "") + id + ">" + (o.icone ? ico(o.icone, 16, null, 2) : "") + libelle + "</button>";
  }
  var GEL = { fr: { en_cours: "Boutons grisés : refusés pendant la mise à jour du hub.", sans_nouvelles: "Boutons grisés : la mise à jour du hub continue peut-être.",
      demande: "Boutons grisés : une mise à jour du hub va commencer. Pour autre chose, annuler d’abord la demande." },
    en: { en_cours: "Greyed out: refused while the hub is updating.", sans_nouvelles: "Greyed out: the hub update may still be running.",
      demande: "Greyed out: a hub update is about to start. For anything else, cancel the request first." } };
  function gelee() { return Vigie.majGel ? Vigie.majGel() : ""; }
  function gele(lg) {
    return gelee() ? '<p data-gele style="margin:10px 0 0;font-size:13px;line-height:1.5;color:var(--ink2)">' + GEL[lg === "en" ? "en" : "fr"][gelee()] + "</p>" : "";
  }
  // Interrupteur : vert quand c'est allumé. Avec o.act, un vrai bouton (role=switch : clic, Espace, Entrée) relié
  // comme les autres ; sans action (droits insuffisants), une image qui montre seulement l'état.
  function interrupteur(on, aria, o) {
    var actif = !!(o && o.act), grand = o && o.grand;
    var attr = ' class="interrupteur' + (grand ? ' gd' : '') + '" data-on="' + !!on + '" aria-label="' + esc(aria) + '"';
    return actif ? '<button type="button" role="switch" tabindex="0"' + attr +
      (o.cle ? ' data-cle="' + esc(o.cle) + '"' : '') + ' aria-checked="' + !!on + '" data-vr="' + rendu + ":" + marque(o) + '"><span></span></button>'
      : '<span role="img"' + attr + '><span></span></span>';
  }
  // Bouton icône (.ib) des tableaux, avec son nom pour les lecteurs d'écran.
  function boutonIcone(nom, icone, act, donnee) {
    var id = ' data-vr="' + rendu + ":" + marque({ act: act, donnee: donnee }) + '"';
    return '<button type="button" class="ib" aria-label="' + nom + '"' + id + ">" + ico(icone, 16, null, 1.7) + "</button>";
  }
  function debut() { registre = []; rendu++; }
  // Relie chaque bouton marqué de la page à SON action : actions[act](bouton, donnee). Un bouton sans
  // marque (bandeau de la coquille, bouton d'un autre script) n'est jamais relié ici ; une marque d'un
  // autre rendu, inconnue ou sans action connue n'est pas reliée et est signalée dans la console.
  // Rend vrai si chaque action notée a été reliée à son bouton.
  function relier(main, actions) {
    var reg = registre.slice(), vu = {}, bon = true;
    main.querySelectorAll("button[data-vr]").forEach(function (b) {
      var m = /^(\d+):(\d+)$/.exec(b.getAttribute("data-vr") || "");
      b.removeAttribute("data-vr");
      var r = m && Number(m[1]) === rendu ? reg[Number(m[2])] : undefined;
      if (r === undefined) { bon = false; console.error("Vigie : bouton sans action connue (rendu " + (m ? m[1] : "?") + "), non relié :", b.textContent || b.getAttribute("aria-label")); return; }
      vu[m[2]] = true;
      if (r === null) { return; }  // bouton sans action (ex. désactivé)
      if (!actions[r.act]) { bon = false; console.error("Vigie : action « " + r.act + " » inconnue de la page, bouton non relié :", b.textContent || b.getAttribute("aria-label")); return; }
      b.addEventListener("click", function () { actions[r.act](b, r.donnee); });
    });
    reg.forEach(function (r, i) { if (r && !vu[i]) { bon = false; console.error("Vigie : action « " + r.act + " » notée mais son bouton n'est pas dans la page"); } });
    main.querySelectorAll("a.va").forEach(function (a) {
      a.addEventListener("click", function (ev) { ev.preventDefault(); if (actions.reessayer) { actions.reessayer(a); } });
    });
    return bon;
  }
  // Partie ajoutée (fonctions ajoutées) : après tous les panneaux de base, derrière un seul commentaire, enfant direct de main (protocole de comparaison v2, C5).
  function ajouts(panneaux) {
    return panneaux ? '<!-- vigie:ajouts --><div class="g" style="margin-top:22px">' + panneaux + "</div>" : "";
  }
  function enTete(titre, texte, boutons) {
    return '<div class="ph"><div><h1>' + titre + "</h1><p>" + texte + '</p></div><div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">' +
      (boutons || "") + "</div></div>";
  }
  function tete(icone, titre, droite) {
    return '<div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex">' + ico(icone, 18, null, 1.7) +
      '</span><h2 style="margin:0;font-family:' + DISP + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' + titre + "</h2>" +
      (droite !== undefined && droite !== null && droite !== "" ? '<span style="margin-left:auto;font-family:' + MONO + ';font-size:12px;color:var(--mut);text-align:right">' + droite + "</span>" : "") + "</div>";
  }
  function panneau(classe, icone, titre, droite, corps) {
    return '<section class="p ' + classe + '">' + tete(icone, titre, droite) + corps + "</section>";
  }
  // Un mot du libellé n'est pas coupé au milieu (« Coupure »), sauf un mot très long.
  function cle(k, v, couleur) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid var(--line)"><span style="font-size:13px;color:var(--mut)' + (/\S{20}/.test(k) ? "" : ";min-width:min-content;overflow-wrap:break-word") + '">' +
      k + '</span><span style="font-family:' + MONO + ";font-size:13.500px;color:" + (couleur || "var(--ink)") + ';text-align:right">' + v + "</span></div>";
  }
  function tuile(libelle, valeur, unite, sous, couleur) {
    return '<div style="display:flex;flex-direction:column;gap:6px;padding:14px 16px;border-radius:12px;background:var(--p2);min-width:0">' +
      '<span style="font-size:12.5px;color:var(--mut)">' + libelle + '</span><div style="display:flex;align-items:baseline;gap:6px;flex-wrap:wrap">' +
      '<span class="kpi" style="font-family:' + MONO + ";font-weight:500;letter-spacing:-.02em;color:" + (couleur || "var(--ink)") + ';line-height:1">' + valeur + "</span>" +
      '<span style="font-size:13px;color:var(--ink2)">' + unite + '</span></div><span style="font-size:12px;color:var(--mut)">' + sous + "</span></div>";
  }
  // Suggestion (.chk) : niveau du hub (crit, warn, info, good) → icône et couleur.
  var NIVEAUX = {
    warn: ["var(--warnt)", "attention", "var(--warn)"], crit: ["var(--errt)", "attention", "var(--err)"],
    good: ["var(--okt)", "ok", "var(--ok)"], err: ["var(--errt)", "arret", "var(--err)"], ok: ["var(--okt)", "ok", "var(--ok)"], info: ["var(--mut)", "inconnu", "var(--mut)"]
  };
  function suggestion(niveau, titre, detail) {
    var n = NIVEAUX[niveau] || NIVEAUX.info;
    return '<div class="chk"><span style="color:' + n[0] + ';display:flex;padding-top:1px">' + ico(n[1], 20, n[2], 1.9) +
      '</span><div style="flex:1;min-width:0"><div style="font-size:14.5px;font-weight:600">' + titre +
      '</div><div style="font-size:13.5px;color:var(--ink2);line-height:1.5">' + detail + "</div></div></div>";
  }
  function rangee(boutons) { return '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + boutons + "</div>"; }
  // Champ (.fd) : saisie, liste (o.choix : [[valeur, libellé]…]) ; o.aide : texte d'aide (aria-describedby).
  // o.etat : "mod" (modifié, pas encore enregistré) ou "bad" (refusé).
  function champ(id, libelle, valeur, o) {
    o = o || {};
    var aide = o.aide !== undefined && o.aide !== null;
    var attrs = ' id="' + id + '"' + (o.attrs || "");
    var saisie;
    if (o.choix) {
      saisie = "<select" + attrs + (aide ? ' aria-describedby="' + id + 'h"' : "") + ">" + o.choix.map(function (c) {
        return "<option" + (String(c[0]) === String(valeur) ? " selected" : "") + (o.valeurs ? ' value="' + esc(c[0]) + '"' : "") + ">" + c[1] + "</option>";
      }).join("") + "</select>";
    } else {
      saisie = "<input" + attrs + ' value="' + esc(valeur) + '"' + (aide ? ' aria-describedby="' + id + 'h"' : "") + ">";
    }
    return '<div class="fd ' + (o.etat || "") + '"><label for="' + id + '">' + libelle + "</label>" + saisie +
      (aide ? '<span class="hint" id="' + id + 'h">' + o.aide + "</span>" : "") + "</div>";
  }
  // État sans donnée (systeme-etats-vides.html) : sorte « vide », « eteint » ou « inconnu ».
  var VIDES = {
    fr: { vide: ["horloge", "Vide", "Rien encore enregistré"], eteint: ["eteint", "Désactivé", "Désactivé"], inconnu: ["inconnu", "Inconnu", "Donnée inconnue"], reessayer: "Réessayer" },
    en: { vide: ["horloge", "Empty", "Nothing recorded yet"], eteint: ["eteint", "Off", "Turned off"], inconnu: ["inconnu", "Unknown", "Unknown data"], reessayer: "Try again" }
  };
  function vide(lg, classe, icone, titre, sorte, texte, titreVide) {
    var v = VIDES[lg][sorte];
    return '<section class="p' + (classe ? " " + classe : "") + '"><div style="display:flex;align-items:center;gap:10px;margin-bottom:14px;min-width:0"><span style="color:var(--mut);display:flex">' +
      ico(icone, 18, null, 1.7) + '</span><h3 style="margin:0;font-family:' + DISP + ';font-size:17px;font-weight:600;letter-spacing:-.01em;min-width:0">' + titre +
      '</h3><span class="etq" style="margin-left:auto">' + ico(v[0], 13, null, 2) + "<span>" + v[1] + '</span></span></div><div class="vide" role="status"><span class="vi">' +
      ico(v[0], 20, null, 1.7) + '</span><div style="min-width:0"><p class="vt">' + (titreVide || v[2]) + '</p><p class="vx">' + texte + "</p>" +
      (sorte === "inconnu" ? '<a class="va" href="#">' + ico("relancer", 16, null, 1.7) + "<span>" + VIDES[lg].reessayer + "</span></a>" : "") +
      "</div></div></section>";
  }
  // Message (.msg des pages de connexion) : sorte « ok », « warn » ou « err ».
  function message(sorte, texte, id) {
    if (sorte === "mut") {
      return '<p class="msg" role="status"' + (id ? ' id="' + id + '"' : "") +
        ' style="padding:12px 14px;border:1px solid var(--line);border-radius:12px;background:var(--p2);color:var(--ink2)">' + texte + "</p>";
    }
    var c = sorte === "err" ? "err" : sorte === "warn" ? "warn" : "ok";
    return '<p class="msg"' + (id ? ' id="' + id + '"' : "") + ' role="' + (c === "err" ? "alert" : "status") + '" style="margin:12px 0 0;display:flex;gap:10px;align-items:flex-start;padding:12px 14px;border-radius:12px;font-size:14px;line-height:1.45;border:1px solid color-mix(in srgb,var(--' +
      c + ") 45%,transparent);background:color-mix(in srgb,var(--" + c + ') 10%,transparent);color:var(--ink)">' + texte + "</p>";
  }
  // Pastille d'état (tableau des comptes) : sorte « ok », « warn », « err » ou « mut ».
  function etat(sorte, texte) {
    if (sorte === "mut") { return '<span style="font-size:13px;color:var(--mut)">' + texte + "</span>"; }
    var forme = sorte === "ok" ? ['', "50%", "var(--ok)"] : sorte === "warn" ? ["hw", "2px", "var(--warn)"] : ["he", "2px", "var(--err)"];
    return '<span style="display:inline-flex;align-items:center;white-space:nowrap;gap:7px;font-size:13px;color:var(--ink)"><span class="' + forme[0] +
      '" aria-hidden="true" style="flex:none;width:10px;height:10px;border-radius:' + forme[1] + ";background:" + forme[2] + '"></span>' + texte + "</span>";
  }

  // ---- fenêtre de dialogue (.voile .dlg de base-qvnt-prevenir.html), posée dans le bloc .app visible.
  // corps : balisage entre le titre et le pied ; boutons : [[libellé, {plein, danger, icone}, action]] ;
  // l'action reçoit la fenêtre et rend une promesse (fermée au succès) ou false (rester ouverte).
  // relire : relecture de la page (outils.rafraichir de la coquille, donné par suivre). La coquille ne
  // réécrit pas la page tant qu'un dialogue est ouvert : à la fermeture, la page est relue tout de suite
  // (sinon ce qu'une action vient de changer n'apparaîtrait qu'à la relecture suivante).
  var ouverte = null, relire = null;
  function fermer(sansRelire) {
    if (!ouverte) { return; }
    var o = ouverte; ouverte = null;
    o.voile.remove();
    document.removeEventListener("keydown", o.echap, true);
    if (o.retour && o.retour.isConnected) { o.retour.focus(); }
    if (relire && sansRelire !== true) { relire(); }
  }
  function dialogue(titre, corps, boutons, retour) {
    fermer(true);
    var app = document.querySelector("[data-lang]:not([hidden]) > .app");
    if (!app) { return null; }
    var v = document.createElement("div");
    v.className = "voile";
    v.innerHTML = '<div class="dlg" role="dialog" aria-modal="true" aria-labelledby="dlgT"><h2 id="dlgT">' + titre + "</h2>" + corps +
      '<div class="pied">' + boutons.map(function (b) { return bouton(b[0], { plein: b[1] && b[1].plein, danger: b[1] && b[1].danger, icone: b[1] && b[1].icone, attrs: b[1] && b[1].danger ? ' class="validation-coupure"' : '', horsPage: true }); }).join("") +
      "</div></div>";
    app.appendChild(v);
    var echap = function (ev) {
      if (ev.key === "Escape") { ev.stopPropagation(); fermer(); }
      if (ev.key === "Tab") {  // le focus reste dans la fenêtre
        var f = v.querySelectorAll("button,input,select,textarea,a[href],pre[tabindex]");
        if (!f.length) { return; }
        if (ev.shiftKey && document.activeElement === f[0]) { ev.preventDefault(); f[f.length - 1].focus(); }
        else if (!ev.shiftKey && document.activeElement === f[f.length - 1]) { ev.preventDefault(); f[0].focus(); }
      }
    };
    ouverte = { voile: v, echap: echap, retour: retour || document.activeElement };
    document.addEventListener("keydown", echap, true);
    v.addEventListener("click", function (ev) { if (ev.target === v) { fermer(); } });
    v.querySelectorAll(".pied button").forEach(function (b, i) {
      b.addEventListener("click", function () {
        var act = boutons[i][2];
        if (!act) { fermer(); return; }
        var r = act(v);
        if (r === false) { return; }
        b.disabled = true;
        Promise.resolve(r).then(function (garder) { b.disabled = false; if (garder !== false) { fermer(); } }, function (e) {
          b.disabled = false;
          var vieux = v.querySelector(".msg"); if (vieux) { vieux.remove(); }
          v.querySelector(".pied").insertAdjacentHTML("beforebegin", message("err", esc(e && e.message ? e.message : String(e))));
        });
      });
    });
    var premier = v.querySelector("input,select,textarea") || v.querySelector(".pied button:last-child");
    if (premier) { premier.focus(); }
    return v;
  }
  function confirmer(titre, texte, libelle, o, action, retour) {
    var lg = Vigie.esc && document.documentElement.lang === "en" ? "en" : "fr";
    var v = dialogue(titre, "<p>" + texte + "</p>", [[lg === "en" ? "Cancel" : "Annuler", null, null], [libelle, o || { plein: true }, action]], retour);
    // Une confirmation s'ouvre sur « Annuler » : Entrée ou Espace juste après le clic ne confirme rien ;
    // confirmer demande de viser le bouton de l'action.
    var annuler = v && v.querySelector(".pied button");
    if (annuler) { annuler.focus(); }
    return v;
  }
  // Dernière action de la machine : une action refusée n'est pas un échec.
  var BILAN = { fr: { ok: "réussie", ko: "échec", refus: "refusée, le hub se mettait à jour", date: "Date", action: "Action", bilan: "Résultat", par: "Demandée par", inconnu: "inconnu" },
    en: { ok: "succeeded", ko: "failed", refus: "refused, the hub was updating", date: "Date", action: "Action", bilan: "Result", par: "Requested by", inconnu: "unknown" } };
  function bilan(la, lg) { return la.refus ? BILAN[lg].refus : la.ok ? BILAN[lg].ok : BILAN[lg].ko; }
  function bilanCouleur(la) { return la.refus ? "var(--warnt)" : la.ok ? "var(--okt)" : "var(--errt)"; }
  // Compte rendu : date, action, résultat et auteur, puis le texte. L'auteur est celui de la dernière demande,
  // seulement si c'est bien elle qui a été faite : pas d'autre en attente, demandée moins de 10 minutes avant.
  function compteRendu(titre, st, action, lg, fermerT, retour) {
    var la = st.last_action, x = BILAN[lg], avant = Date.parse(la.started_at) - Date.parse(st.requested_at);
    var par = !st.request && avant >= -1000 && avant <= 600000 ? st.requested_by : null;
    return dialogue(titre, '<div data-compte-rendu style="margin-top:12px">' + cle(x.date, dateHeure(la.started_at || la.finished_at, lg)) + cle(x.action, esc(action)) + cle(x.bilan, bilan(la, lg), bilanCouleur(la)) +
      cle(x.par, par ? esc(par) : x.inconnu) + '</div><pre style="margin:12px 0 0;max-height:50vh;overflow:auto;font:12.5px ' + MONO + ';white-space:pre-wrap;color:var(--ink2)">' + esc(la.output) + "</pre>", [[fermerT, null, null]], retour);
  }
  function dialogueOuvert() { return !!ouverte; }

  // ---- brouillons : ce qu'une personne a tapé et pas encore enregistré survit aux relectures (la page
  // est réécrite toutes les 30 s) ; le champ est marqué « modifié » (.fd.mod).
  var brouillons = {};
  function brouillon(id, valeurHub) {
    return Object.prototype.hasOwnProperty.call(brouillons, id) && String(brouillons[id]) !== String(valeurHub) ? brouillons[id] : valeurHub;
  }
  function modifie(id, valeurHub) { return Object.prototype.hasOwnProperty.call(brouillons, id) && String(brouillons[id]) !== String(valeurHub) ? "mod" : ""; }
  // Après chaque rendu de la page : champs suivis, fenêtre de dialogue ouverte remise dans la page
  // (la relecture réécrit le bloc .app).
  function suivre(main, outils) {
    if (outils && outils.rafraichir) { relire = outils.rafraichir; }
    // Barre « Enregistrer » collée en bas de l'écran : un réglage atteint au clavier, ou amené à
    // l'écran, s'arrête au-dessus d'elle au lieu d'être caché dessous (WCAG 2.4.11).
    var barre = main.querySelector(".save");
    document.documentElement.style.scrollPaddingBottom = barre ? (barre.offsetHeight + 24) + "px" : "";
    if (ouverte && !ouverte.voile.isConnected) {
      var app = main.closest(".app");
      if (app) { app.appendChild(ouverte.voile); } else { ouverte = null; }
    }
    main.querySelectorAll(".fd input, .fd select, .fd textarea").forEach(function (el) {
      var ev = el.tagName === "SELECT" || el.type === "checkbox" ? "change" : "input";
      var fd = el.closest(".fd"), deja = fd && fd.classList.contains("mod");
      el.addEventListener(ev, function () {
        brouillons[el.id] = el.type === "checkbox" ? el.checked : el.value;
        // « · modifié » tout de suite (la relecture suivante le recalcule d'après le hub).
        if (fd && !fd.classList.contains("bad")) {
          var change = el.tagName === "SELECT" ? !el.options[el.selectedIndex] || !el.options[el.selectedIndex].defaultSelected
            : el.type === "checkbox" ? el.checked !== el.defaultChecked : el.value !== el.defaultValue;
          fd.classList.toggle("mod", deja || change);
        }
      });
    });
  }
  function oublier(ids) { ids.forEach(function (i) { delete brouillons[i]; }); }

  // ---- message après une action, montré 20 s près du bouton qui l'a demandée (clé de la partie).
  var flash = null;
  function annoncer(cle, sorte, texte) { flash = { cle: cle, sorte: sorte, texte: texte, t: Date.now() }; }
  function annonce(cle) {
    return flash && flash.cle === cle && Date.now() - flash.t < 20000 ? message(flash.sorte, esc(flash.texte)) : "";
  }

  // ---- nombres et dates
  function nb(v, lg, dec) {
    if (typeof v !== "number" || !isFinite(v)) { return "—"; }
    return v.toLocaleString(lg === "en" ? "en-GB" : "fr-FR", { maximumFractionDigits: dec || 0, minimumFractionDigits: 0 });
  }
  // Octets en unités décimales (Go, To) : « 13 Go sur 32 », « 1,6 To sur 2 ».
  var UNITES = { fr: ["o", "ko", "Mo", "Go", "To", "Po"], en: ["B", "kB", "MB", "GB", "TB", "PB"] };
  function rangUnite(o) { var k = 0; while (o >= 1000 && k < 5) { o /= 1000; k++; } return k; }
  function enUnite(o, k, lg) { var v = o / Math.pow(1000, k); return nb(v, lg, v < 10 ? 1 : 0); }
  function octets(o, lg) {
    if (typeof o !== "number" || !isFinite(o)) { return "—"; }
    var k = rangUnite(o);
    return enUnite(o, k, lg) + " " + UNITES[lg][k];
  }
  function partSur(utilise, total, lg) {
    var k = rangUnite(total);
    return enUnite(utilise, k, lg) + " " + UNITES[lg][k] + (lg === "en" ? " of " : " sur ") + enUnite(total, k, lg);
  }
  var MOIS = { fr: ["janv.", "févr.", "mars", "avr.", "mai", "juin", "juil.", "août", "sept.", "oct.", "nov.", "déc."],
    en: ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"] };
  function jourMois(d, lg) { return lg === "en" ? MOIS.en[d.getMonth()] + " " + d.getDate() : d.getDate() + " " + MOIS.fr[d.getMonth()]; }
  function hm(d) { return String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0"); }
  // Moment relatif, à la façon : « maintenant », « il y a 2 h », « hier », « 3 déc. ».
  function quand(iso, lg) {
    var t = Date.parse(iso);
    if (!isFinite(t)) { return "—"; }
    var d = new Date(t), now = new Date(), s = (now - d) / 1000;
    var hier = new Date(now.getFullYear(), now.getMonth(), now.getDate() - 1);
    if (s < 0) { return jourMois(d, lg) + " " + hm(d); }
    if (s < 600) { return lg === "en" ? "now" : "maintenant"; }
    if (s < 3600) { return lg === "en" ? Math.floor(s / 60) + " min ago" : "il y a " + Math.floor(s / 60) + " min"; }
    if (d.toDateString() === now.toDateString()) { return lg === "en" ? Math.floor(s / 3600) + " h ago" : "il y a " + Math.floor(s / 3600) + " h"; }
    if (d >= hier) { return lg === "en" ? "yesterday" : "hier"; }
    return jourMois(d, lg) + (d.getFullYear() !== now.getFullYear() ? " " + d.getFullYear() : "");
  }
  function dateHeure(iso, lg) {
    var t = Date.parse(iso);
    if (!isFinite(t)) { return "—"; }
    var d = new Date(t);
    return jourMois(d, lg) + " " + d.getFullYear() + " " + hm(d);
  }

  // Lecture facultative : null si la route manque (404), est refusée (403) ou échoue ; le hub muet
  // remonte à la coquille (bandeau « le hub ne répond plus »).
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return null; });
  }
  // Lecture qui distingue « pas de route » (null) de « erreur » ({erreur}).
  function lireEtat(api, chemin) {
    return api(chemin).catch(function (e) {
      if (e instanceof Vigie.Muet) { throw e; }
      return e && (e.statut === 404 || e.statut === 405) ? null : { erreur: e && e.message ? e.message : String(e), statut: e && e.statut };
    });
  }

  // Même formulaire dans Données et au pied des graphiques. Chaque durée a sa
  // propre validation et sa propre écriture, sans envoyer les autres réglages.
  var DUREES = {
    fr: {
      garde: "Durées gardées", gardeMeta: "administrateur", gardeStats: "Statistiques", gardeEnvois: "Historique des envois d’alerte",
      gardeTexte: function (j, origine, env) {
        return "Le hub garde ses relevés (trafic, sessions, contrôle qualité) " + j + " jours, puis la purge horaire efface ce qui dépasse. " +
          (origine === "reglage" ? "Durée réglée ici." : "Durée du démarrage du hub (RETENTION_DAYS = " + env + ").");
      },
      gardePlafond: function (p) { return "Le plafond de conservation (Système › Données) la limite à " + p + " jours."; },
      gardeChamp: "Durée gardée (jours)", gardeAide: "De 7 à 182 jours (6 mois au plus). La réduire efface ce qui dépasse à la purge suivante, dans l’heure.",
      enregistrer: "Enregistrer", gardeBorne: "La durée gardée va de 7 à 182 jours (6 mois au plus) : rien n’a été changé.",
      gardeOk: function (j) { return "Durée gardée réglée à " + j + " jours."; }, echec: function (m) { return "Le hub a refusé : " + m; },
      envoisTexte: function (j, origine) {
        return "Le hub note par quels canaux (courriel, Telegram, webhook) chaque alerte a été envoyée, jamais l’adresse ni le contenu, et l’efface après " + j + " jours" +
          (origine === "reglage" ? " (durée réglée ici)." : " (90 jours par défaut).");
      },
      envoisChamp: "Historique gardé (jours)", envoisAide: "De 1 à 182 jours (6 mois au plus). Le réduire efface ce qui dépasse à la purge suivante, dans l’heure.",
      envoisBorne: "L’historique des envois va de 1 à 182 jours (6 mois au plus) : rien n’a été changé.",
      envoisOk: function (j) { return "Historique des envois gardé " + j + " jours."; }
    },
    en: {
      garde: "Retention periods", gardeMeta: "administrator", gardeStats: "Statistics", gardeEnvois: "Alert delivery history",
      gardeTexte: function (j, origine, env) {
        return "The hub keeps its records (traffic, sessions, quality control) for " + j + " days, then the hourly purge deletes what is older. " +
          (origine === "reglage" ? "Duration set here." : "Duration from the hub start-up (RETENTION_DAYS = " + env + ").");
      },
      gardePlafond: function (p) { return "The retention cap (System › Data) limits it to " + p + " days."; },
      gardeChamp: "Retention (days)", gardeAide: "From 7 to 182 days (6 months at most). Lowering it deletes what is older at the next purge, within the hour.",
      enregistrer: "Save", gardeBorne: "Retention ranges from 7 to 182 days (6 months at most): nothing was changed.",
      gardeOk: function (j) { return "Retention set to " + j + " days."; }, echec: function (m) { return "The hub refused: " + m; },
      envoisTexte: function (j, origine) {
        return "The hub records through which channels (email, Telegram, webhook) each alert was sent, never the address nor the content, and deletes it after " + j + " days" +
          (origine === "reglage" ? " (duration set here)." : " (90 days by default).");
      },
      envoisChamp: "History kept (days)", envoisAide: "From 1 to 182 days (6 months at most). Lowering it deletes what is older at the next purge, within the hour.",
      envoisBorne: "The delivery history ranges from 1 to 182 days (6 months at most): nothing was changed.",
      envoisOk: function (j) { return "Delivery history kept for " + j + " days."; }
    }
  };
  function durees(lg, d) {
    if (!d.me || d.me.role !== "admin") { return ""; }
    var t = DUREES[lg];
    function champJours(r, id, titre, libelle, aide, texte) {
      if (!r || r.erreur || typeof r.days !== "number") {
        return '<p role="status">' + titre + (lg === "en" ? " · Could not read retention" : " · Durée non lue") + "</p>";
      }
      var v = r.setting_days || r.days, retour = annonce(id);
      var refuse = retour && flash.sorte === "err";
      return '<div><h3>' + titre + "</h3>" + retour + "<p>" + texte + "</p>" +
        (r.capped ? "<p>" + t.gardePlafond(nb(r.cap_days, lg)) + "</p>" : "") +
        '<div class="fg">' + champ(id, libelle, brouillon(id, v), { aide: aide, etat: refuse ? "bad" : modifie(id, v),
          attrs: ' type="number" step="1" min="' + esc(r.min_days) + '" max="' + esc(r.max_days) + '"' }) +
        "</div>" + rangee(bouton(t.enregistrer, { horsPage: true, attrs: ' id="' + id + '-ok"' })) + "</div>";
    }
    var g = d.garde || {}, e = d.envoisReglage || {};
    return '<section class="p c12" id="st-garde-carte">' + tete("horloge", t.garde, t.gardeMeta) +
      '<div class="periodes-garde">' +
      champJours(g, "st-garde", t.gardeStats, t.gardeChamp, t.gardeAide, t.gardeTexte(nb(g.days, lg), g.origin, esc(String(g.environment_days)))) +
      champJours(e, "st-envois", t.gardeEnvois, t.envoisChamp, t.envoisAide, t.envoisTexte(nb(e.days, lg), e.origin)) +
      "</div></section>";
  }
  function relierDurees(main, outils) {
    var t = DUREES[outils.langue()];
    function relierJours(id, chemin, min, borne, fait) {
      var c = main.querySelector("#" + id), ok = main.querySelector("#" + id + "-ok");
      if (!c || !ok) { return; }
      ok.addEventListener("click", function () {
        var v = c.value.trim(), n = Number(v);
        if (!/^[0-9]+$/.test(v) || n < min || n > 182) {
          annoncer(id, "err", borne);
          outils.rendre();
          return;
        }
        ok.disabled = true;
        outils.api(chemin, { methode: "PUT", corps: { days: n } }).then(function (r) {
          if (brouillon(id, c.value).trim() === v) { oublier([id]); }
          annoncer(id, "ok", fait(nb(r && r.days, outils.langue())));
          outils.rafraichir();
        }, function (e) {
          ok.disabled = false;
          if (!(e instanceof Vigie.Muet)) { annoncer(id, "err", t.echec(e.message)); outils.rendre(); }
        });
      });
    }
    relierJours("st-garde", "/api/v1/stats/retention", 7, t.gardeBorne, t.gardeOk);
    relierJours("st-envois", "/api/v1/alert-deliveries/settings", 1, t.envoisBorne, t.envoisOk);
  }
  function bilanPage(texte, etat) {
    return '<p class="bilan-page" role="status"' + (etat ? ' data-etat="' + etat + '"' : "") + '>' + esc(texte) + "</p>";
  }


  // Barre de progression commune. Seul un succès confirmé ouvre le dernier point.
  function valeurProgression(o) {
    return o.etat === "succes" ? 100 : Math.max(0, Math.min(99, Math.floor(o.pourcent || 0)));
  }
  function progression(id, o) {
    var n = valeurProgression(o);
    return '<div class="suivi-operation" id="' + esc(id) + '" data-suivi="' + esc(o.etat) +
      '" role="progressbar" aria-label="' + esc(o.titre) + '" aria-valuemin="0" aria-valuemax="100" aria-valuenow="' +
      n + '" aria-valuetext="' + esc(o.etape) + ' · ' + n + ' %">' +
      '<strong>' + esc(o.titre) + '</strong><span class="suivi-valeur" aria-hidden="true">' + n + ' %</span>' +
      '<div class="suivi-piste"><div style="width:' + n + '%"></div></div><span class="suivi-etape">' + esc(o.etape) + "</span></div>";
  }
  function avancer(barre, o) {
    var n = valeurProgression(o);
    function texte(classe, valeur) {
      var element = barre.querySelector(classe);
      if (element.textContent !== valeur) { element.textContent = valeur; }
    }
    barre.setAttribute("data-suivi", o.etat);
    barre.setAttribute("aria-label", o.titre);
    barre.setAttribute("aria-valuenow", n);
    barre.setAttribute("aria-valuetext", o.etape + " · " + n + " %");
    texte("strong", o.titre);
    texte(".suivi-valeur", n + " %");
    texte(".suivi-etape", o.etape);
    barre.querySelector(".suivi-piste > div").style.width = n + "%";
  }

  return { MONO: MONO, progression: progression, avancer: avancer, bilanPage: bilanPage, durees: durees, relierDurees: relierDurees, DISP: DISP, ajouts: ajouts, ico: ico, bouton: bouton, gele: gele, bilan: bilan, bilanCouleur: bilanCouleur, compteRendu: compteRendu, boutonIcone: boutonIcone, debut: debut, relier: relier, enTete: enTete, tete: tete, panneau: panneau, cle: cle, tuile: tuile,
    suggestion: suggestion, rangee: rangee, champ: champ, vide: vide, message: message, etat: etat, dialogue: dialogue, confirmer: confirmer,
    interrupteur: interrupteur, fermer: fermer, dialogueOuvert: dialogueOuvert, annoncer: annoncer, annonce: annonce, brouillon: brouillon, modifie: modifie, suivre: suivre, oublier: oublier,
    nb: nb, octets: octets, partSur: partSur, jourMois: jourMois, hm: hm, quand: quand, dateHeure: dateHeure, lire: lire, lireEtat: lireEtat };
})();
