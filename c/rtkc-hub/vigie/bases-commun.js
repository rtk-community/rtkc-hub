// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, onglet « Bases » : composants communs des pages du groupe (liste et carte,
// fiche d'une base, signal, modération, appairages, banc, Decipede). Balisage commun : bouton, panneau, ligne clé-valeur, mot
// d'état, puce, ligne de filtre, tableau (et sa forme téléphone), barres, état sans donnée, dialogue.
// Aucune donnée ici : les pages remplissent ces composants avec les réponses du hub.
/* exported VB */
var VB = (function () {
  "use strict";
  var MONO = "'IBM Plex Mono',ui-monospace,monospace";
  var DISP = "'Bricolage Grotesque','IBM Plex Sans',sans-serif";
  var S_BTN = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;" +
    "font:600 14px Verdana,Geneva,'DejaVu Sans',sans-serif;cursor:pointer;";

  // Icônes (tracés exacts).
  var I = {
    down: '<path d="M12 4v11M7.500 11 12 15.500 16.500 11"/><path d="M4.500 20h15"/>',
    plus: '<path d="M12 5v14M5 12h14"/>',
    search: '<circle cx="11" cy="11" r="6.500"/><path d="m20 20-4.200-4.200"/>',
    pin: '<circle cx="12" cy="12" r="3"/><path d="M12 2v4M12 18v4M2 12h4M18 12h4"/>',
    antenna: '<path d="M12 21V11"/><circle cx="12" cy="9" r="2"/><path d="M7.5 13a6 6 0 0 1 0-8M16.500 5a6 6 0 0 1 0 8M4.500 15.500a10 10 0 0 1 0-13M19.500 2.500a10 10 0 0 1 0 13"/><path d="M8 21h8"/>',
    check: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>',
    arrow: '<path d="M5 12h14M13.500 6.500 19 12l-5.500 5.500"/>',
    flux: '<path d="M3 12h4l2.5-7 5 14 2.5-7h4"/>',
    eye: '<path d="M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z"/><circle cx="12" cy="12" r="3"/>',
    mail: '<rect x="3" y="5.500" width="18" height="13" rx="2"/><path d="m3.500 7 8.500 6.500L20.500 7"/>',
    pause: '<circle cx="12" cy="12" r="9"/><path d="M10 9v6M14 9v6"/>',
    clock: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.500 2"/>',
    warn: '<path d="M12 3.5 22 20H2z"/><path d="M12 10v4.5M12 17.2v.3"/>',
    sliders: '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/>',
    refresh: '<path d="M20 12a8 8 0 1 1-2.600-5.900"/><path d="M20 4v5h-5"/>',
    hub: '<circle cx="12" cy="12" r="3"/><circle cx="4.500" cy="5" r="1.800"/><circle cx="19.500" cy="5" r="1.800"/><circle cx="4.500" cy="19" r="1.800"/><circle cx="19.500" cy="19" r="1.800"/><path d="m6 6.300 3.700 3.500M18 6.300l-3.700 3.500M6 17.700l3.700-3.500M18 17.700l-3.700-3.500"/>',
    stop: '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>',
    cast: '<path d="M12 20V12"/><path d="M8.500 15.500a5 5 0 1 1 7 0M5.500 18.500a9 9 0 1 1 13 0"/>',
    list: '<path d="M9 6h11M9 12h11M9 18h11"/><path d="M4.500 6h.01M4.500 12h.01M4.500 18h.01"/>',
    power: '<path d="M12 3v8"/><path d="M6.300 6.800a8 8 0 1 0 11.400 0"/>',
    help: '<circle cx="12" cy="12" r="9"/><path d="M9.500 9.500a2.500 2.500 0 1 1 3.500 2.300c-.700.300-1 .900-1 1.600v.600"/><path d="M12 17.200v.3"/>',
    x: '<path d="M6 6l12 12M18 6 6 18"/>'
  };
  function ico(n, taille, trait, ep) {
    return '<svg aria-hidden="true" width="' + taille + '" height="' + taille + '" viewBox="0 0 24 24" fill="none" stroke="' + (trait || "currentColor") +
      '" stroke-width="' + (ep || "2") + '" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + I[n] + "</svg>";
  }
  function esc(s) {
    return String(s === null || s === undefined ? "" : s).replace(/&/g, "&amp;").replace(/</g, "&lt;")
      .replace(/>/g, "&gt;").replace(/"/g, "&quot;");
  }
  // Nombres : espace ordinaire entre les milliers, virgule (fr) ou point (en).
  function nb(v, dec, lg) {
    if (typeof v !== "number" || !isFinite(v)) { return "—"; }
    var t = Math.abs(v).toFixed(dec || 0).split(".");
    var e = t[0].replace(/\B(?=(\d{3})+(?!\d))/g, " ");
    return (v < 0 && Number(t.join(".")) !== 0 ? "-" : "") + e + (t[1] ? (lg === "en" ? "." : ",") + t[1] : "");
  }
  // Forme téléphone (balisage de la forme téléphone) sous 900 px, la largeur où la feuille de
  // style passe en colonnes.
  var MQ = window.matchMedia("(max-width: 899.98px)");
  function tel() { return MQ.matches; }
  // Redessin quand la forme change vraiment : un passage bref de l'autre côté des 900 px (capture
  // d'écran pleine page, fenêtre redimensionnée en continu) ne redessine pas la page.
  function suivreLargeur(rendre) {
    var forme = MQ.matches, attente = null;
    MQ.addEventListener("change", function () {
      if (attente !== null) { clearTimeout(attente); }
      attente = setTimeout(function () { attente = null; if (MQ.matches !== forme) { forme = MQ.matches; rendre(); } }, 150);
    });
  }

  function btn(texte, icone, plein, attrs) {
    return '<button type="button"' + (attrs || "") + ' style="' + S_BTN + (plein ? "background:var(--ink);color:var(--onacc);border:1px solid var(--ink)"
      : "background:transparent;color:var(--ink);border:1px solid var(--line)") + '">' + (icone ? ico(icone, 16) : "") + texte + "</button>";
  }
  function lienBtn(href, texte, icone) {
    return '<a href="' + href + '" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;background:var(--ink);color:var(--bg);font-weight:600;font-size:14px">' +
      (icone ? ico(icone, 16) : "") + texte + "</a>";
  }
  function ph(titre, texte, actions) {
    return '<div class="ph"><div><h1>' + titre + "</h1><p>" + texte + '</p></div><div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">' + (actions || "") + "</div></div>";
  }
  function tete(icone, titre, droite, mb) {
    return '<div style="display:flex;align-items:center;gap:10px;margin-bottom:' + (mb || 18) + 'px"><span style="color:var(--mut);display:flex">' + ico(icone, 18, "currentColor", "1.7") +
      '</span><h2 style="margin:0;font-family:' + DISP + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' + titre + "</h2>" +
      '<span style="margin-left:auto;font-family:' + MONO + ';font-size:13px;color:var(--ink2);text-align:right">' + (droite || "") + "</span></div>";
  }
  function card(icone, titre, droite, corps, cls, attrs) {
    return '<section class="p ' + cls + '"' + (attrs || "") + ">" + tete(icone, titre, droite) + corps + "</section>";
  }
  function nouveau(lg) {
    return '<span style="display:inline-flex;align-items:center;padding:2px 9px;border-radius:999px;font-size:13px;font-weight:600;color:var(--Et);border:1px solid color-mix(in srgb,var(--E) 45%,transparent);background:color-mix(in srgb,var(--E) 10%,transparent)">' +
      (lg === "en" ? "new" : "nouveau") + "</span>";
  }
  function frow(libelle, corps) {
    return tel()
      ? '<div style="display:flex;gap:8px 16px;align-items:stretch;flex-direction:column;padding:10px 0;border-top:1px solid var(--line)"><span style="flex:none;font-size:13px;font-weight:600;color:var(--ink2)">' + libelle + '</span><div style="flex:1;min-width:0">' + corps + "</div></div>"
      : '<div style="display:flex;gap:8px 16px;align-items:center;flex-direction:row;padding:10px 0;border-top:1px solid var(--line)"><span style="flex:0 0 120px;font-size:13px;font-weight:600;color:var(--ink2)">' + libelle + '</span><div style="flex:1;min-width:0">' + corps + "</div></div>";
  }
  // Puces de filtre : [cle, texte, nombre, actif].
  function puces(items, aria) {
    return '<div role="group" aria-label="' + aria + '" style="display:flex;gap:8px;' + (tel() ? "flex-wrap:nowrap;overflow-x:auto;scrollbar-width:none" : "flex-wrap:wrap") + '">' +
      items.map(function (x) {
        var on = x[3];
        return '<a href="#"' + (on ? ' aria-current="true"' : "") + ' style="flex:none;display:inline-flex;align-items:center;gap:8px;min-height:40px;padding:0 14px;border-radius:999px;font-size:13.5px;font-weight:500;border:1px solid ' +
          (on ? "var(--ink);background:var(--ink);color:var(--bg)" : "var(--line);background:transparent;color:var(--ink2)") + '">' + x[1] +
          '<span style="font-family:' + MONO + ';font-size:13px">' + x[2] + "</span></a>";
      }).join("") + "</div>";
  }
  // Fil d'Ariane : [texte, cle ou null pour l'élément courant].
  function fil(parts, aria) {
    return '<nav aria-label="' + aria + '" style="font-size:13.5px;display:flex;gap:6px;flex-wrap:wrap;align-items:center">' + parts.map(function (p) {
      return p[1] === null ? '<span aria-current="page" style="color:var(--ink)">' + p[0] + "</span>"
        : '<a href="' + (p[2] || "#") + '" style="color:var(--ink2)">' + p[0] + "</a>";
    }).join(' <span aria-hidden="true" style="color:var(--mut)">›</span> ') + "</nav>";
  }
  function sel(id, libelle, options, choisi) {
    return '<label for="' + id + '" style="position:absolute;left:-9999px">' + libelle + '</label><select id="' + id + '" style="height:44px;min-width:220px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);padding:0 12px;font:14px Verdana,Geneva,\'DejaVu Sans\',sans-serif">' +
      options.map(function (o) { return "<option" + (o[0] === choisi ? " selected" : "") + ">" + o[1] + "</option>"; }).join("") + "</select>";
  }
  var COUL = { ok: "var(--ok)", warn: "var(--warn)", err: "var(--err)", mut: "var(--mut)", info: "var(--E)" };
  var HACH = { warn: "hw", err: "he" };
  function pill(genre, texte, long) {
    var flux = long ? "display:flex;align-items:flex-start;line-height:1.4" : "display:inline-flex;align-items:center;white-space:nowrap";
    return '<span style="' + flux + ';gap:7px;font-size:13px;color:var(--ink)"><span class="' + (HACH[genre] || "") + '" aria-hidden="true" style="flex:none;' + (long ? "margin-top:4px;" : "") +
      "width:10px;height:10px;border-radius:" + (genre === "ok" ? "50%" : "2px") + ";background:" + COUL[genre] + '"></span>' + texte + "</span>";
  }
  var TEXTE_COUL = { ok: "var(--okt)", warn: "var(--warnt)", err: "var(--errt)", mut: "var(--ink2)", info: "var(--Et)" };
  var ICO_CHIP = { ok: "check", warn: "warn", err: "stop", mut: "clock", info: "clock" };
  function chipc(genre, texte) {
    var c = COUL[genre];
    return '<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid color-mix(in srgb,' + c + " 33%,transparent);background:color-mix(in srgb," + c +
      " 10%,transparent);color:" + TEXTE_COUL[genre] + ';font-size:13px;font-weight:600;white-space:nowrap">' + ico(ICO_CHIP[genre], 14, c) + texte + "</span>";
  }
  function kv(k, v, coul) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid var(--line)"><span style="font-size:13px;color:var(--mut)">' + k +
      '</span><span style="font-family:' + MONO + ";font-size:14px;color:" + (coul || "var(--ink)") + ';text-align:right">' + v + "</span></div>";
  }
  function barres(items, coul) {
    var max = items.reduce(function (m, x) { return Math.max(m, x[1]); }, 0) || 1;
    return items.map(function (x) {
      return '<div style="display:flex;align-items:center;gap:12px;padding:7px 0"><span style="flex:0 0 38%;font-size:13.5px;color:var(--ink2);min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">' + x[0] +
        '</span><span aria-hidden="true" style="flex:1;height:8px;border-radius:4px;background:var(--line)"><span class="grow" style="display:block;height:8px;border-radius:4px;width:' + Math.round(x[1] / max * 100) +
        "%;background:" + coul + '"></span></span><span style="font-family:' + MONO + ';font-size:13px;min-width:56px;text-align:right">' + (x[2] || x[1]) + "</span></div>";
    }).join("");
  }
  function tableau(tetes, lignes, minw) {
    return '<div class="tbl"><table style="min-width:' + minw + 'px"><thead><tr>' + tetes.map(function (t) { return "<th>" + t + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  // Ligne de liste au téléphone.
  function ligneTel(gauche, droite, dessous) {
    return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center"><span style="font-weight:600;min-width:0">' +
      gauche + "</span>" + droite + '</span><span style="font-size:13px;color:var(--mut);line-height:1.45">' + dessous + "</span></div>";
  }
  function pager(texte, precedent, suivant) {
    return '<div style="display:flex;justify-content:space-between;align-items:center;gap:10px;flex-wrap:wrap;margin-top:14px;font-size:13px;color:var(--mut)"><span>' + texte +
      '</span><div style="display:flex;gap:8px">' + precedent + suivant + "</div></div>";
  }
  // État sans donnée : genre « vide », « eteint » ou « inconnu ».
  var VIDE_ICO = { vide: "clock", eteint: "power", inconnu: "help" };
  function vide(genre, titre, texte, action) {
    return '<div class="vide" role="status"><span class="vi">' + ico(VIDE_ICO[genre], 20, "currentColor", "1.7") + '</span><div style="min-width:0"><p class="vt">' + titre +
      '</p><p class="vx">' + texte + "</p>" + (action || "") + "</div></div>";
  }
  function actionVide(href, icone, texte, attrs) {
    return '<a class="va" href="' + href + '"' + (attrs || "") + ">" + ico(icone, 16, "currentColor", "1.7") + "<span>" + texte + "</span></a>";
  }
  var MSG_ICO = { warn: "clock", err: "stop", ok: "check", mut: "clock" };
  var MSG_COUL = { warn: "var(--warn)", err: "var(--err)", ok: "var(--ok)", mut: "var(--ink2)" };
  function msg(genre, texte) {
    var c = MSG_COUL[genre];
    return '<div class="msg" role="' + (genre === "err" ? "alert" : "status") + '" style="border:1px solid color-mix(in srgb,' + c + " 45%,transparent);background:color-mix(in srgb," + c +
      ' 10%,transparent);color:var(--ink)">' + ico(MSG_ICO[genre], 18, c) + "<span>" + texte + "</span></div>";
  }
  // Champ de formulaire (.fd) ; o : {type, valeur, aide, bad, options:[[v, texte]], auto, mode}.
  function champ(id, libelle, o) {
    o = o || {};
    var aide = o.aide ? '<span class="hint" id="' + id + 'h">' + o.aide + "</span>" : "";
    var desc = o.aide ? ' aria-describedby="' + id + 'h"' : "";
    var c;
    if (o.options) {
      c = '<select id="' + id + '"' + desc + ">" + o.options.map(function (x) {
        return '<option value="' + esc(x[0]) + '"' + (String(x[0]) === String(o.valeur) ? " selected" : "") + ">" + x[1] + "</option>";
      }).join("") + "</select>";
    } else if (o.zone) {
      c = '<textarea id="' + id + '" rows="' + o.zone + '"' + desc + ' style="padding:10px 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:400 14.5px Verdana,Geneva,\'DejaVu Sans\',sans-serif;width:100%;box-sizing:border-box;resize:vertical">' + esc(o.valeur || "") + "</textarea>";
    } else {
      c = '<input id="' + id + '"' + (o.type ? ' type="' + o.type + '"' : "") + (o.mode ? ' inputmode="' + o.mode + '"' : "") + (o.auto ? ' autocomplete="' + o.auto + '"' : "") +
        ' value="' + esc(o.valeur === undefined || o.valeur === null ? "" : o.valeur) + '"' + (o.bad ? ' aria-invalid="true"' : "") + desc + ">";
    }
    return '<div class="fd ' + (o.bad ? "bad" : "") + '"><label for="' + id + '">' + libelle + "</label>" + c + aide + "</div>";
  }
  function caseACocher(id, libelle, coche) {
    return '<label for="' + id + '" style="display:flex;align-items:center;gap:10px;min-height:44px;font-size:14px;color:var(--ink);cursor:pointer"><input id="' + id + '" type="checkbox"' + (coche ? " checked" : "") +
      ' style="width:20px;height:20px;accent-color:var(--ink)"> ' + libelle + "</label>";
  }

  // Dialogue (.voile > .dlg), posé après <main> dans le bloc de la langue affichée ;
  // fermé par Échap, « Annuler » ou un clic sur le voile. Rend l'élément .dlg ; fermer() le retire.
  // La coquille réécrit le bloc .app à chaque rendu (données relues, largeur, thème) :
  // le dialogue ouvert et l'annonce en cours y sont remis tels quels (saisie et focus gardés) ; un
  // changement de langue ferme le dialogue.
  var ouvert = null, annonceEl = null;
  function appVisible() { return document.querySelector("[data-lang]:not([hidden]) > .app"); }
  document.addEventListener("vigie:rendu", function () {
    var app = appVisible();
    if (!app) { return; }
    if (ouvert && ouvert.bloc !== app.parentNode) { fermerDialogue(); }
    if (ouvert && !app.contains(ouvert.el)) {
      app.appendChild(ouvert.el);
      if (ouvert.foc && ouvert.el.contains(ouvert.foc)) { ouvert.foc.focus(); }
    }
    if (annonceEl && !app.contains(annonceEl)) { app.appendChild(annonceEl); }
  });
  function dialogue(main, titre, corps, pied) {
    fermerDialogue();
    var app = main && main.parentNode && document.contains(main) ? main.parentNode : appVisible();
    var v = document.createElement("div");
    v.className = "voile";
    v.innerHTML = '<div class="dlg" role="dialog" aria-modal="true" aria-labelledby="dlgT"><h2 id="dlgT">' + titre + "</h2>" + corps + '<div class="pied">' + pied + "</div></div>";
    app.appendChild(v);
    var avant = document.activeElement, avantId = avant && avant.id;
    var echap = function (ev) { if (ev.key === "Escape") { fermerDialogue(); } };
    ouvert = { el: v, bloc: app.parentNode, foc: null, fermer: function () {
      document.removeEventListener("keydown", echap); v.remove();
      if (avant && avant.focus && document.contains(avant)) { avant.focus(); return; }
      var a = appVisible(), el = avantId && a ? a.querySelector("#" + CSS.escape(avantId)) : null;
      if (el) { el.focus(); }
    } };
    v.addEventListener("focusin", function (ev) { if (ouvert && ouvert.el === v) { ouvert.foc = ev.target; } });
    document.addEventListener("keydown", echap);
    v.addEventListener("click", function (ev) { if (ev.target === v) { fermerDialogue(); } });
    var premier = v.querySelector("input,select,textarea,button");
    if (premier) { premier.focus(); }
    return v.querySelector(".dlg");
  }
  function fermerDialogue() { if (ouvert) { var o = ouvert; ouvert = null; o.fermer(); } }
  function dialogueOuvert() { return !!ouvert; }

  // Message bref en bas de page (réussite ou refus d'une action), annoncé aux lecteurs d'écran.
  function annonce(genre, texte) {
    var vieux = document.getElementById("vb-annonce");
    if (vieux) { vieux.remove(); }
    var d = document.createElement("div");
    d.id = "vb-annonce";
    d.setAttribute("style", "position:fixed;left:16px;right:16px;bottom:16px;z-index:60;max-width:560px;margin:0 auto");
    d.innerHTML = msg(genre, esc(texte));
    var app = appVisible();
    (app || document.body).appendChild(d);
    annonceEl = d;
    setTimeout(function () { if (annonceEl === d) { annonceEl = null; } d.remove(); }, 6000);
  }

  // Durée lisible : « 7 h 11 min », « 2 j », « 34 min ».
  function duree(s, lg) {
    if (typeof s !== "number" || !isFinite(s) || s < 0) { return "—"; }
    var j = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
    var d = lg === "en" ? "d" : "j";
    if (j >= 2) { return j + " " + d; }
    if (j >= 1) { return j + " " + d + " " + h + " h"; }
    if (h >= 1) { return h + " h" + (m ? " " + m + " min" : ""); }
    return m + " min";
  }
  var MOIS = { fr: ["janv.", "févr.", "mars", "avr.", "mai", "juin", "juil.", "août", "sept.", "oct.", "nov.", "déc."],
    en: ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"] };
  function hm(d) { return String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0"); }
  // Date d'un évènement : « 10:21 » aujourd'hui, « hier », « 3 déc. ».
  function quand(iso, lg, avecHeure) {
    if (!iso) { return "—"; }
    var d = new Date(iso);
    if (isNaN(d.getTime())) { return "—"; }
    var n = new Date(), hier = new Date(n.getFullYear(), n.getMonth(), n.getDate() - 1);
    if (d.toDateString() === n.toDateString()) { return hm(d); }
    if (d.toDateString() === hier.toDateString()) { return (lg === "en" ? "yesterday" : "hier") + (avecHeure ? " " + hm(d) : ""); }
    var j = lg === "en" ? MOIS.en[d.getMonth()] + " " + d.getDate() : d.getDate() + " " + MOIS.fr[d.getMonth()];
    return j + (d.getFullYear() !== n.getFullYear() ? " " + d.getFullYear() : "") + (avecHeure ? " " + hm(d) : "");
  }
  // « 22/12 14:05 » (JJ/MM HH:MM, heure locale), ou null.
  function jjmm(iso) {
    if (!iso) { return null; }
    var d = new Date(iso);
    if (isNaN(d.getTime())) { return null; }
    return String(d.getDate()).padStart(2, "0") + "/" + String(d.getMonth() + 1).padStart(2, "0") + " " + hm(d);
  }
  // Score d'une base muette (règle du hub, docs/hub-c/score-base-muette.md) : jamais un nombre
  // « actuel » pour une base muette. `b` : la base telle que le hub la rend (score_etat, silence_s,
  // derniere_donnee, dernier_score, dernier_score_at) ; `page` (facultatif) : la page affiche la base
  // muette par sa propre source ({ silence_s: … } ; le caster ou la dernière minute analysée), même si
  // le hub n'a pas encore vu passer les 5 minutes. Rend null si le score est actuel, sinon
  // { court, detail, dernier } (textes sûrs, déjà échappés ; dernier : null sans date connue).
  var SCORE_T = {
    fr: { court: "sans objet", depuis: function (d) { return "muette depuis " + d; }, jamais: "muette, aucune donnée reçue", muette: "muette",
      ancien: "score plus recalculé", donnee: function (q) { return "dernière donnée le " + q; },
      dernier: function (n, q) { return "dernier score connu " + n + ", au " + q; } },
    en: { court: "not applicable", depuis: function (d) { return "silent for " + d; }, jamais: "silent, no data ever received", muette: "silent",
      ancien: "score no longer updated", donnee: function (q) { return "last data on " + q; },
      dernier: function (n, q) { return "last known score " + n + ", on " + q; } }
  };
  function scoreSansObjet(b, lg, page) {
    var t = SCORE_T[lg === "en" ? "en" : "fr"], etat = b && b.score_etat;
    if (etat !== "muette" && etat !== "ancien" && !page) { return null; }
    var parts = [];
    if (etat === "ancien" && !page) {
      parts.push(t.ancien);
    } else {
      var s = etat === "muette" ? b.silence_s : page && typeof page.silence_s === "number" ? page.silence_s : null;
      var vu = etat === "muette" ? b.derniere_donnee : page ? page.derniere_donnee : null;
      parts.push(typeof s === "number" ? t.depuis(duree(s, lg)) : etat === "muette" && !vu ? t.jamais : t.muette);
      if (jjmm(vu)) { parts.push(t.donnee(jjmm(vu))); }
    }
    // Dernier score connu : celui que le hub a mis de côté, sinon (la page seule la dit muette) le
    // score rendu, daté par son dernier calcul quand la réponse le donne.
    var n = typeof b.dernier_score === "number" ? b.dernier_score : page && typeof b.health_score === "number" ? b.health_score : null;
    var q = jjmm(b.dernier_score_at || (page && typeof b.dernier_score !== "number" ? b.last_qc_at : null));
    return { court: esc(t.court), detail: esc(parts.join(" · ")), dernier: n !== null && q ? esc(t.dernier(nb(n, 0, lg), q)) : null };
  }
  // Refus dont le hub donne la cause (« code ») : en français, son message est montré tel quel.
  var REFUS_EN = {
    position_far: "this position is more than 500 m from the one the base sends (RTCM message 1005 or 1006). Check the latitude and longitude, or set the position in the Station; a hub operator can save another position.",
    position_incomplete: "latitude and longitude go together: give both.",
    position_invalid: "position outside the globe: latitude from -90 to 90 degrees, longitude from -180 to 180."
  };
  // Message d'erreur du hub, sans le détail technique.
  function refus(e, lg) {
    if (e instanceof Vigie.Muet) {
      return lg === "en" ? "The hub or its caster did not answer" + (e.statut ? " (HTTP " + e.statut + ")" : "") + ". Try again."
        : "Le hub ou son caster n’a pas répondu" + (e.statut ? " (HTTP " + e.statut + ")" : "") + ". Réessayez.";
    }
    var m = lg === "en" && e && Object.hasOwn(REFUS_EN, e.code) ? REFUS_EN[e.code] : e && e.message ? e.message : String(e);
    return (lg === "en" ? "The hub refused: " : "Le hub a refusé : ") + m;
  }
  // Fichier enregistré sur l'appareil (export), sans adresse extérieure.
  function telecharger(nom, type, texte) {
    var a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([texte], { type: type }));
    a.download = nom;
    document.body.appendChild(a);
    a.click();
    setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
  }

  // Dialogue de résultat (.res : pastille ronde, titre, texte), genre ok, warn ou err.
  var RES = { ok: ["var(--ok)", "var(--okt)", "check"], warn: ["var(--warn)", "var(--warnt)", "warn"], err: ["var(--err)", "var(--errt)", "stop"] };
  function resultat(main, genre, titre, texte, pied) {
    var r = RES[genre];
    var dlg = dialogue(main, "", "", pied || btn(lang() === "en" ? "Close" : "Fermer", "", true, " data-fermer"));
    var h = dlg.querySelector("#dlgT");
    h.remove();
    dlg.insertAdjacentHTML("afterbegin", '<div class="res"><span class="ri" style="background:color-mix(in srgb,' + r[0] + " 16%,transparent);color:" + r[1] + '">' + ico(r[2], 22, "currentColor", "1.7") +
      '</span><div style="min-width:0"><h2 id="dlgT">' + titre + '</h2><p style="margin-top:6px">' + texte + "</p></div></div>");
    var f = dlg.querySelector("[data-fermer]");
    if (f) { f.addEventListener("click", fermerDialogue); f.focus(); }
    return dlg;
  }
  function lang() { return document.documentElement.lang === "en" ? "en" : "fr"; }

  // « Prévenir le propriétaire » :
  // POST /api/v1/bases/{mp}/notify-owner {message}. Le motif choisi et le mot saisi forment le
  // message ; le hub n'envoie rien si le réglage est coupé (403 feature_disabled), s'il a déjà
  // prévenu dans l'heure (429), sans propriétaire, adresse ou courriel réglé (409).
  var PV = {
    fr: { titre: function (mp) { return "Prévenir le propriétaire de " + mp + " ?"; },
      intro: function (mp) { return "Un courriel part au propriétaire de " + mp + ", avec ce qui ne va pas. Il ne contient ni mot de passe ni position."; },
      motif: "Motif", mot: "Mot pour le propriétaire (facultatif)", note: "Un propriétaire est prévenu au plus une fois par heure, pour ne pas l’inonder.",
      motifs: ["Base muette", "Position de référence à revoir", "Mise à jour proposée", "Récepteur à vérifier", "Autre"],
      annuler: "Annuler", prevenir: "Prévenir", fermer: "Fermer", motifTexte: "Motif : ",
      coupeT: "Prévenir le propriétaire est désactivé", coupeX: "Ce hub n’envoie aucun message aux propriétaires tant que le réglage est coupé. Rien n’a été envoyé.",
      activer: "Activer dans Système › Données",
      refusT: "Déjà prévenu il y a moins d’une heure", refusX: function (h) { return "Ce propriétaire a déjà été prévenu dans l’heure. Rien n’a été envoyé. Prochain envoi possible à " + h + "."; },
      echecT: "Le courriel n’est pas parti", echecX: "Le serveur de courriel n’a pas accepté le message. Le propriétaire n’est pas prévenu. Réessayez plus tard, ou écrivez-lui directement.",
      reessayer: "Réessayer", impossibleT: "Impossible de prévenir le propriétaire",
      okT: "Propriétaire prévenu", okX: function (h) { return "Courriel envoyé à " + h + ". L’envoi est noté dans l’historique de la base."; } },
    en: { titre: function (mp) { return "Notify the owner of " + mp + "?"; },
      intro: function (mp) { return "An email goes to the owner of " + mp + ", with what is wrong. It contains neither password nor position."; },
      motif: "Reason", mot: "Note for the owner (optional)", note: "An owner is notified at most once an hour, so as not to flood them.",
      motifs: ["Silent base", "Reference position to review", "Update proposed", "Receiver to check", "Other"],
      annuler: "Cancel", prevenir: "Notify", fermer: "Close", motifTexte: "Reason: ",
      coupeT: "Notifying the owner is turned off", coupeX: "This hub sends no message to owners while the setting is off. Nothing was sent.",
      activer: "Turn on in System › Data",
      refusT: "Already notified less than an hour ago", refusX: function (h) { return "This owner was already notified within the hour. Nothing was sent. Next notice possible at " + h + "."; },
      echecT: "The email did not go out", echecX: "The mail server did not accept the message. The owner is not notified. Try again later, or write to them directly.",
      reessayer: "Try again", impossibleT: "The owner cannot be notified",
      okT: "Owner notified", okX: function (h) { return "Email sent at " + h + ". The notice is recorded in the base history."; } }
  };
  var pvMemo = { motif: 0, mot: "" };
  function prevenir(main, mp, outils, motifDefaut) {
    var t = PV[lang()];
    if (typeof motifDefaut === "number") { pvMemo.motif = motifDefaut; }
    var dlg = dialogue(main, esc(t.titre(mp)), "<p>" + esc(t.intro(mp)) + '</p><div class="fg" style="margin-top:14px">' +
      champ("pv-motif", t.motif, { options: t.motifs.map(function (m, i) { return [i, m]; }), valeur: pvMemo.motif }) +
      champ("pv-mot", t.mot, { valeur: pvMemo.mot, auto: "off" }) + '</div><p style="font-size:13px;color:var(--mut)">' + t.note + "</p>",
      btn(t.annuler, "", false, " data-fermer") + btn(t.prevenir, "mail", true, " data-envoyer"));
    dlg.querySelector("[data-fermer]").addEventListener("click", fermerDialogue);
    dlg.querySelector("[data-envoyer]").addEventListener("click", function (ev) {
      pvMemo.motif = Number(dlg.querySelector("#pv-motif").value) || 0;
      pvMemo.mot = dlg.querySelector("#pv-mot").value;
      var message = t.motifTexte + t.motifs[pvMemo.motif] + (pvMemo.mot.trim() ? "\n\n" + pvMemo.mot.trim() : "");
      ev.currentTarget.disabled = true;
      outils.api("/api/v1/bases/" + encodeURIComponent(mp) + "/notify-owner", { methode: "POST", corps: { message: message } }).then(function (r) {
        if (r && r.status === "sent") {
          pvMemo.mot = "";
          resultat(main, "ok", t.okT, esc(t.okX(hm(new Date(r.at || Date.now())))));
          if (outils.rafraichir) { outils.rafraichir(); }
        } else {
          var d = resultat(main, "err", t.echecT, t.echecX, btn(t.fermer, "", false, " data-fermer") + btn(t.reessayer, "refresh", true, " data-reessayer"));
          d.querySelector("[data-reessayer]").addEventListener("click", function () { prevenir(main, mp, outils); });
        }
      }, function (e) {
        if (e && e.code === "feature_disabled") {
          resultat(main, "warn", t.coupeT, t.coupeX, btn(t.fermer, "", false, " data-fermer") +
            '<a href="systeme-donnees.html" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font:600 14px Verdana,Geneva,\'DejaVu Sans\',sans-serif;background:var(--ink);color:var(--onacc);border:1px solid var(--ink)">' + ico("sliders", 16) + t.activer + "</a>");
        } else if (e && e.statut === 429) {
          var s = e.corps && typeof e.corps.retry_after_s === "number" ? e.corps.retry_after_s : 3600;
          resultat(main, "warn", t.refusT, esc(t.refusX(hm(new Date(Date.now() + s * 1000)))));
        } else {
          resultat(main, "err", t.impossibleT, esc(refus(e, lang())));
        }
      });
    });
  }

  // « Donner l'accord » pour la météo : page Bases (toutes les bases du propriétaire encore sans accord) et
  // fiche d'une base. Le dialogue montre ce qui partirait (le centre de chaque case, rendu par le hub), puis
  // la page appelle PUT /api/v1/bases/{mp}/meteo/accord base par base : la règle du serveur ne change pas.
  // Le texte nomme Open-Meteo : l'accord n'est proposé que si c'est la source choisie sur ce hub.
  var AM = {
    fr: { titre: function (n, mp) { return n > 1 ? "Donner l’accord pour la météo de vos " + n + " bases ?" : "Donner l’accord pour la météo de la base " + mp + " ?"; },
      point: function (p, deg, km) { return "Le hub enverra à Open-Meteo le point " + p + " : le centre d’une case de " + deg + "° (environ " + km + " km), qui peut contenir plusieurs bases."; },
      points: function (deg, km) { return "Le hub enverra à Open-Meteo les points ci-dessous : pour chaque base, le centre d’une case de " + deg + "° (environ " + km + " km), qui peut contenir plusieurs bases."; },
      suite: "Jamais la position exacte, jamais la hauteur, jamais votre nom ni celui de la base. Open-Meteo voit l’adresse du hub et garde ses journaux 90 jours. Vous pouvez retirer l’accord à tout moment : les valeurs gardées pour cette case sont alors effacées, sauf si une autre base de la même case a donné son accord.",
      liste: "Points envoyés, base par base", donner: function (n) { return n > 1 ? "Donner l’accord pour mes " + n + " bases" : "Donner l’accord"; }, annuler: "Annuler", enCours: "Envoi…",
      fait: function (n) { return n > 1 ? "Accord donné pour " + n + " bases." : "Accord donné."; },
      arret: function (k, n) { return "Accord donné pour " + k + " base" + (k > 1 ? "s" : "") + " sur " + n + "."; }, sur: " Arrêt sur " },
    en: { titre: function (n, mp) { return n > 1 ? "Give consent for the weather of your " + n + " bases?" : "Give consent for the weather of base " + mp + "?"; },
      point: function (p, deg, km) { return "The hub will send Open-Meteo the point " + p + ": the centre of a " + deg + "° cell (about " + km + " km), which may hold several bases."; },
      points: function (deg, km) { return "The hub will send Open-Meteo the points below: for each base, the centre of a " + deg + "° cell (about " + km + " km), which may hold several bases."; },
      suite: "Never the exact position, never the height, never your name or the name of the base. Open-Meteo sees the address of the hub and keeps its logs for 90 days. You can withdraw consent at any time: the values stored for that cell are then erased, unless another base in the same cell has given consent.",
      liste: "Points sent, base by base", donner: function (n) { return n > 1 ? "Give consent for my " + n + " bases" : "Give consent"; }, annuler: "Cancel", enCours: "Sending…",
      fait: function (n) { return n > 1 ? "Consent given for " + n + " bases." : "Consent given."; },
      arret: function (k, n) { return "Consent given for " + k + (k === 1 ? " base" : " bases") + " out of " + n + "."; }, sur: " Stopped at " }
  };
  // Centre d'une case, avec les décimales de la grille : « 48,9 ; 2,3 » (fr), « 48.9; 2.3 » (en).
  function pointMeteo(cel, grille, lg) {
    var dec = Math.round(grille * 100) % 10 ? 2 : 1;
    return nb(cel.lat, dec, lg) + (lg === "en" ? "; " : " ; ") + nb(cel.lon, dec, lg);
  }
  // bases : [{ mp, cell }] ; fini(n) : appelé après le dernier envoi, avec le nombre d'accords donnés.
  function accordMeteo(main, outils, bases, grille, fini) {
    var l = lang(), t = AM[l], n = bases.length, km = grille * 111, c = Math.round(grille * 100);
    var deg = nb(grille, c % 100 === 0 ? 0 : c % 10 ? 2 : 1, l), kmT = nb(km, km < 10 ? 1 : 0, l);
    var corps = n > 1 ? "<p>" + esc(t.points(deg, kmT)) + '</p><ul tabindex="0" aria-label="' + esc(t.liste) + '" data-points-meteo style="margin:10px 0 0;padding:10px 14px;list-style:none;max-height:220px;overflow:auto;border:1px solid var(--line);border-radius:10px;font-size:14px;line-height:1.7">' +
        bases.map(function (b) { return "<li>" + esc(b.mp) + (l === "en" ? ": " : " : ") + esc(pointMeteo(b.cell, grille, l)) + "</li>"; }).join("") + "</ul>"
      : "<p>" + esc(t.point(pointMeteo(bases[0].cell, grille, l), deg, kmT)) + "</p>";
    var dlg = dialogue(main, esc(t.titre(n, bases[0].mp)), corps + "<p>" + esc(t.suite) + "</p>", btn(esc(t.annuler), "", false, " data-fermer") + btn(esc(t.donner(n)), "check", true, " data-donner"));
    // Dialogue fermé pendant l'envoi (Échap, clic à côté) : plus aucune base n'est envoyée après celle en cours.
    var la = function () { return !!ouvert && ouvert.el.contains(dlg); };
    dlg.querySelector("[data-fermer]").addEventListener("click", fermerDialogue);
    dlg.querySelector("[data-donner]").addEventListener("click", function (ev) {
      if (ev.currentTarget.disabled) { return; }
      ev.currentTarget.disabled = true;
      ev.currentTarget.textContent = t.enCours;
      var k = 0;
      var suivante = function () {
        if (k === n || !la()) { return Promise.resolve(); }
        return outils.api("/api/v1/bases/" + encodeURIComponent(bases[k].mp) + "/meteo/accord", { methode: "PUT", corps: { enabled: true } }).then(function () { k++; return suivante(); });
      };
      suivante().then(function () {
        if (la()) { fermerDialogue(); }
        annonce(k === n ? "ok" : "warn", k === n ? t.fait(n) : t.arret(k, n));
        fini(k);
      }, function (e) {
        if (la()) { fermerDialogue(); }
        annonce("err", (n > 1 ? t.arret(k, n) + t.sur + bases[k].mp + (l === "en" ? ". " : ". ") : "") + refus(e, l));
        fini(k);
      });
    });
    return dlg;
  }

  // Actions des liens « # » et des boutons de <main>, dans l'ordre du balisage : ils n'ont
  // aucun attribut, la page n'en ajoute pas. reg() vide le registre ; on(f) note l'action du
  // prochain élément (null : aucune) ; brancherReg(main) les relie.
  var REG = [];
  function reg() { REG = []; }
  function on(f) { REG.push(f || null); return ""; }
  function brancherReg(main) {
    // Le bouton Réessayer du bandeau appartient à la coquille. Lors d'une panne, le
    // compter ici décalerait toutes les actions (Réessayer exporterait les bases).
    var contenu = main.querySelector(":scope > .stale") || main;
    var els = contenu.querySelectorAll('a[href="#"],button');
    // Propriété onclick : un nouveau branchement remplace l'ancien (rendu partiel de la coquille, où les
    // éléments inchangés sont gardés d'un rendu à l'autre).
    for (var i = 0; i < els.length; i++) {
      (function (el, f) { el.onclick = f ? function (ev) { ev.preventDefault(); f(el, ev); } : null; })(els[i], i < REG.length ? REG[i] : null);
    }
  }

  return { reg: reg, on: on, brancherReg: brancherReg, MONO: MONO, resultat: resultat, prevenir: prevenir, accordMeteo: accordMeteo, pointMeteo: pointMeteo, DISP: DISP, I: I, ico: ico, esc: esc, nb: nb, tel: tel, suivreLargeur: suivreLargeur, btn: btn, lienBtn: lienBtn, ph: ph,
    tete: tete, card: card, nouveau: nouveau, frow: frow, puces: puces, fil: fil, sel: sel, pill: pill, chipc: chipc, kv: kv, barres: barres,
    tableau: tableau, ligneTel: ligneTel, pager: pager, vide: vide, actionVide: actionVide, msg: msg, champ: champ, caseACocher: caseACocher,
    dialogue: dialogue, fermerDialogue: fermerDialogue, dialogueOuvert: dialogueOuvert, annonce: annonce, duree: duree, quand: quand, hm: hm, jjmm: jjmm, scoreSansObjet: scoreSansObjet,
    refus: refus, telecharger: telecharger, COUL: COUL };
})();
