// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, groupe « Rovers » : briques communes aux pages Connectés, Carte,
// Modération et Appareils. Le balisage de chaque brique est commun aux
// quatre pages, au caractère près ; les données viennent du hub.
//
// Zone d'un rover (continent, pays, région) : déduite dans le navigateur de sa position, déjà
// arrondie par le hub (0,001°, environ 100 m), et des fonds de carte que le hub sert lui-même
// (/geo/monde.json, /geo/pays/<pays>.json ; Natural Earth, domaine public, et IGN ADMIN EXPRESS,
// Licence Ouverte 2.0). Rien n'est gardé : la zone est recalculée à chaque lecture.
/* exported VR */
var VR = (function () {
  "use strict";
  var MONO = "'IBM Plex Mono',ui-monospace,monospace";
  var DISP = "'Bricolage Grotesque','IBM Plex Sans',sans-serif";

  function esc(s) {
    return String(s === null || s === undefined ? "" : s).replace(/&/g, "&amp;").replace(/</g, "&lt;")
      .replace(/>/g, "&gt;").replace(/"/g, "&quot;");
  }
  function L(lg, fr, en) { return lg === "en" ? en : fr; }
  // Largeur : forme ordinateur à partir de 900 px (requêtes de conteneur de hub.css), forme
  // téléphone en dessous.
  function bureau() {
    var app = document.querySelector("[data-lang]:not([hidden]) > .app");
    var w = app && app.clientWidth ? app.clientWidth : window.innerWidth;
    return w >= 900;
  }

  // ---- nombres et dates, écrits (espace ordinaire entre les milliers)
  function nb(n, lg, dec) {
    if (typeof n !== "number" || !isFinite(n)) { return "—"; }
    var s = (dec ? n.toFixed(dec) : String(Math.round(n))).split(".");
    var e = s[0].replace(/^-/, ""), neg = s[0].charAt(0) === "-";
    e = e.replace(/\B(?=(\d{3})+(?!\d))/g, " ");
    return (neg ? "-" : "") + e + (s[1] ? (lg === "en" ? "." : ",") + s[1] : "");
  }
  // 0 décimale si entier, sinon 1 (vitesses : « 9,4 », « 92 »).
  function nb1(n, lg) {
    if (typeof n !== "number" || !isFinite(n)) { return "—"; }
    var r = Math.round(n * 10) / 10;
    return nb(r, lg, r === Math.round(r) ? 0 : 1);
  }
  var MOIS = { fr: ["janv.", "févr.", "mars", "avr.", "mai", "juin", "juil.", "août", "sept.", "oct.", "nov.", "déc."],
    en: ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"] };
  function date(v) { var d = v ? new Date(v) : null; return d && !isNaN(d.getTime()) ? d : null; }
  function jourMois(d, lg) {
    var j = d.getDate();
    return (lg === "fr" && j === 1 ? "1er" : String(j)) + " " + MOIS[lg][d.getMonth()];
  }
  function hm(d) { return String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0"); }
  function memeJour(a, b) { return a.getFullYear() === b.getFullYear() && a.getMonth() === b.getMonth() && a.getDate() === b.getDate(); }
  // « il y a 3 min », « hier », « 2 oct. » (dernière venue d'un appareil).
  function depuis(v, lg) {
    var d = date(v);
    if (!d) { return "—"; }
    var now = new Date(), min = Math.floor((now - d) / 60000);
    if (min < 1) { return L(lg, "à l’instant", "just now"); }
    if (min < 60) { return L(lg, "il y a " + min + " min", min + " min ago"); }
    if (memeJour(d, now)) { return L(lg, "il y a " + Math.floor(min / 60) + " h", Math.floor(min / 60) + " h ago"); }
    var hier = new Date(now.getFullYear(), now.getMonth(), now.getDate() - 1);
    if (memeJour(d, hier)) { return L(lg, "hier", "yesterday"); }
    return jourMois(d, lg);
  }
  // « 10:02 » aujourd'hui, sinon « 4 déc. » (journal, blocages).
  function quand(v, lg) {
    var d = date(v);
    if (!d) { return "—"; }
    return memeJour(d, new Date()) ? hm(d) : jourMois(d, lg);
  }
  function duree(s, lg) {
    if (typeof s !== "number" || !isFinite(s)) { return "—"; }
    if (s < 60) { return Math.round(s) + " s"; }
    if (s < 3600) { return Math.floor(s / 60) + " min"; }
    var h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
    return h + " h" + (m ? " " + String(m).padStart(2, "0") : "") + (lg === "en" ? "" : "");
  }

  // ---- pictogrammes (balisage exact)
  var SVG = '<svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" style="flex:none">';
  var ICO = {
    search: '<circle cx="11" cy="11" r="6.500"/><path d="m20 20-4.200-4.200"/>',
    user: '<circle cx="12" cy="8.500" r="3.500"/><path d="M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500"/>',
    flux: '<path d="M3 12h4l2.5-7 5 14 2.5-7h4"/>',
    check: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>',
    pin: '<circle cx="12" cy="12" r="3"/><path d="M12 2v4M12 18v4M2 12h4M18 12h4"/>',
    sliders: '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/>',
    warn: '<path d="M12 3.5 22 20H2z"/><path d="M12 10v4.5M12 17.2v.3"/>',
    stop: '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>',
    clock: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.500 2"/>',
    chip: '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9.5 2.5v3.5M14.5 2.5v3.5M9.5 18v3.5M14.5 18v3.5M2.5 9.5H6M2.5 14.5H6M18 9.5h3.5M18 14.5h3.5"/>',
    bell: '<path d="M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15z"/><path d="M10 21h4"/>',
    down: '<path d="M12 4v11M7.500 11 12 15.500 16.500 11"/><path d="M4.500 20h15"/>',
    plus: '<path d="M12 5v14M5 12h14"/>',
    retry: '<path d="M20 12a8 8 0 1 1-2.600-5.900"/><path d="M20 4v5h-5"/>',
    power: '<path d="M12 3v8"/><path d="M6.300 6.800a8 8 0 1 0 11.400 0"/>',
    question: '<circle cx="12" cy="12" r="9"/><path d="M9.500 9.500a2.500 2.500 0 1 1 3.500 2.300c-.700.300-1 .900-1 1.600v.600"/><path d="M12 17.200v.3"/>',
    lock: '<rect x="5" y="10.500" width="14" height="10" rx="2"/><path d="M8 10.500V8a4 4 0 0 1 8 0v2.500"/>',
    arrow: '<path d="M5 12h14M13.500 6.500 19 12l-5.500 5.500"/>'
  };
  function ico(n, taille, trait, couleur) {
    var s = SVG;
    if (taille) { s = s.replace('width="18" height="18"', 'width="' + taille + '" height="' + taille + '"'); }
    if (trait) { s = s.replace('stroke-width="1.7"', 'stroke-width="' + trait + '"'); }
    if (couleur) { s = s.replace('stroke="currentColor"', 'stroke="' + couleur + '"'); }
    return s + ICO[n] + "</svg>";
  }

  // ---- briques
  function pageHead(titre, texte, droite) {
    return '<div class="ph"><div><h1>' + titre + "</h1><p>" + texte + '</p></div><div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">' + (droite || "") + "</div></div>";
  }
  function panelHead(icone, titre, meta) {
    var m = meta ? '<span style="margin-left:auto;font-family:' + MONO + ';font-size:12px;color:var(--mut);text-align:right">' + meta + "</span>" : "";
    return '<div class="rv-entete"><span>' + ico(icone) +
      '</span><h2>' + titre + "</h2>" + m + "</div>";
  }
  function card(icone, titre, meta, corps, cls, attrs) {
    return '<section class="p rv-carte ' + (cls || "") + '"' + (attrs || "") + ">" + panelHead(icone, titre, meta) + corps + "</section>";
  }
  var BTN = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font:600 14px Verdana,Geneva,'DejaVu Sans',sans-serif;cursor:pointer;";
  // Bouton : `attrs` ajoute les attributs propres à la vraie page (data-…, disabled).
  function btn(texte, icone, plein, attrs) {
    var st = plein ? "background:var(--ink);color:var(--onacc);border:1px solid var(--ink)" : "background:transparent;color:var(--ink);border:1px solid var(--line)";
    return '<button type="button"' + (attrs || "") + ' style="' + BTN + st + '">' + (icone ? ico(icone, 16, 2) : "") + texte + "</button>";
  }
  var CHIPC = { ok: ["var(--ok)", "var(--okt)", "check"], warn: ["var(--warn)", "var(--warnt)", "warn"], err: ["var(--err)", "var(--errt)", "stop"], mut: ["var(--ink2)", "var(--ink2)", "clock"] };
  function chipc(kind, texte) {
    var c = CHIPC[kind];
    return '<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid color-mix(in srgb,' + c[0] + " 33%,transparent);background:color-mix(in srgb," + c[0] +
      " 10%,transparent);color:" + c[1] + ';font-size:12.500px;font-weight:600;white-space:nowrap">' + ico(c[2], 14, 2, c[0]) + texte + "</span>";
  }
  function band(chip, items, etat) {
    return '<section class="bilan-page c12 rv-chiffres"' + (etat ? ' data-etat="' + etat + '"' : "") + '>' + chip + '<div>' +
      items.map(function (x) {
        return '<span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:12px;color:var(--mut)">' + x[0] + '</span><span style="font-family:' + MONO +
          ";font-size:14.5px;color:" + (x[2] || "var(--ink)") + '">' + x[1] + "</span></span>";
      }).join("") + "</div></section>";
  }
  function bilan(texte, etat) {
    return '<div class="bilan-page"' + (etat ? ' data-etat="' + etat + '"' : "") + '>' + texte + "</div>";
  }
  function nombre(s) { var v = parseFloat(String(s).replace(",", ".").replace(/\s/g, "")); return isFinite(v) ? v : null; }
  function filtres(lg, champs, alt, vit, autres) {
    // Une plage compte pour un seul filtre, même quand les deux bornes changent.
    var actifs = autres || 0;
    if (nombre(alt[0]) !== -50 || nombre(alt[1]) !== 3000) { actifs++; }
    if (nombre(vit[0]) !== 0 || nombre(vit[1]) !== 300) { actifs++; }
    var titre = L(lg, "Autres filtres", "Other filters");
    if (actifs) { titre += " · " + actifs + L(lg, actifs === 1 ? " actif" : " actifs", " active"); }
    return '<details class="rv-filtres"' + (bureau() ? " open" : "") + '><summary>' +
      titre + "</summary>" + champs + "</details>";
  }
  function newBadge(lg) {
    return '<span style="display:inline-flex;align-items:center;padding:2px 9px;border-radius:999px;font-size:11.5px;font-weight:600;color:var(--Et);border:1px solid color-mix(in srgb,var(--E) 45%,transparent);background:color-mix(in srgb,var(--E) 10%,transparent)">' + L(lg, "nouveau", "new") + "</span>";
  }
  function frow(label, corps, D) {
    return '<div style="display:flex;gap:8px 16px;align-items:' + (D ? "center" : "stretch") + ";flex-direction:" + (D ? "row" : "column") + ';padding:10px 0;border-top:1px solid var(--line)">' +
      '<span style="flex:' + (D ? "0 0 120px" : "none") + ';font-size:13px;font-weight:600;color:var(--ink2)">' + label + '</span><div style="flex:1;min-width:0">' + corps + "</div></div>";
  }
  // Fil d'Ariane : parts = [[texte, attributs du lien ou null pour la dernière]].
  function crumb(parts, lg) {
    return '<nav aria-label="' + L(lg, "Fil d’Ariane", "Breadcrumb") + '" style="font-size:13.5px;display:flex;gap:6px;flex-wrap:wrap;align-items:center">' +
      parts.map(function (p) {
        return p[1] !== null ? '<a href="#"' + p[1] + ' style="color:var(--ink2)">' + p[0] + "</a>" : '<span aria-current="page" style="color:var(--ink)">' + p[0] + "</span>";
      }).join(' <span aria-hidden="true" style="color:var(--mut)">›</span> ') + "</nav>";
  }
  // Pastilles de filtre : items = [[pictogramme, texte, nombre, actif, attributs]].
  function chiprow(items, label, D) {
    var wrap = "flex-wrap:wrap";
    return '<div role="group" aria-label="' + label + '" style="display:flex;gap:8px;' + wrap + '">' + items.map(function (x) {
      var on = x[3];
      return '<a href="#"' + (on ? ' aria-current="true"' : "") + (x[4] || "") + ' style="flex:none;display:inline-flex;align-items:center;gap:8px;min-height:40px;padding:0 14px;border-radius:999px;font-size:13.5px;font-weight:500;' +
        "border:1px solid " + (on ? "var(--ink)" : "var(--line)") + ";background:" + (on ? "var(--ink)" : "transparent") + ";color:" + (on ? "var(--bg)" : "var(--ink2)") + '">' + x[0] + x[1] +
        '<span style="font-family:' + MONO + ';font-size:12px;opacity:.8">' + x[2] + "</span></a>";
    }).join("") + "</div>";
  }
  function fmt0(p) { return (Math.round(p * 10) / 10).toFixed(1); }
  // Plage de deux valeurs (de … à …) et sa réglette (décorative, aria-hidden).
  function rng(idn, label, lo, hi, a, b, unite, lg) {
    var pa = Math.max(0, Math.min(100, (Number(a) - lo) / (hi - lo) * 100)), pb = Math.max(0, Math.min(100, (Number(b) - lo) / (hi - lo) * 100));
    if (!isFinite(pa)) { pa = 0; }
    if (!isFinite(pb)) { pb = 100; }
    var inp = function (i, v, t) {
      return '<label for="' + idn + i + '" style="position:absolute;left:-9999px">' + label + " " + t + '</label><input id="' + idn + i + '" inputmode="numeric" value="' + esc(v) +
        '" style="width:76px;height:40px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:14px ' + MONO + ';text-align:center">';
    };
    var petit = '<span style="font-size:13px;color:var(--mut)">';
    return '<div style="display:flex;align-items:center;gap:12px;flex-wrap:wrap">' + petit + L(lg, "de", "from") + "</span>" + inp("a", a, L(lg, "minimum", "minimum")) +
      petit + L(lg, "à", "to") + "</span>" + inp("b", b, L(lg, "maximum", "maximum")) + petit + unite + "</span>" +
      '<span aria-hidden="true" style="position:relative;flex:1 1 160px;min-width:120px;height:6px;border-radius:3px;background:var(--line)">' +
      '<span style="position:absolute;left:' + Math.round(pa) + "%;width:" + Math.round(pb - pa) + '%;top:0;height:6px;border-radius:3px;background:var(--ink2)"></span>' +
      [pa, pb].map(function (p) {
        return '<span style="position:absolute;left:calc(' + fmt0(p) + '% - 9px);top:-6px;width:18px;height:18px;border-radius:50%;background:var(--ink);border:3px solid var(--bg)"></span>';
      }).join("") + "</span></div>";
  }
  // Liste déroulante : opts = [[valeur, texte]] ; la valeur ne s'écrit pas (option sans attribut,) : l'ordre des options porte le choix.
  function sel(idn, label, opts, choisi) {
    return '<label for="' + idn + '" style="position:absolute;left:-9999px">' + label + '</label><select id="' + idn +
      '" style="height:44px;min-width:220px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);padding:0 12px;font:14px Verdana,Geneva,\'DejaVu Sans\',sans-serif">' +
      opts.map(function (o, i) { return "<option" + (i === choisi && i ? " selected" : "") + ">" + o + "</option>"; }).join("") + "</select>";
  }
  function pill(kind, texte, wrap) {
    var col = { ok: "var(--ok)", warn: "var(--warn)", err: "var(--err)", mut: "var(--mut)" }[kind] || "var(--mut)", cls = { warn: "hw", err: "he" }[kind] || "";
    var flow = wrap ? "display:flex;align-items:flex-start;line-height:1.4" : "display:inline-flex;align-items:center;white-space:nowrap";
    return '<span style="' + flow + ';gap:7px;font-size:13px;color:var(--ink)"><span class="' + cls + '" aria-hidden="true" style="flex:none;' + (wrap ? "margin-top:4px;" : "") +
      "width:10px;height:10px;border-radius:" + (kind === "ok" ? "50%" : "2px") + ";background:" + col + '"></span>' + texte + "</span>";
  }
  function tbl(tete, lignes, minw) {
    return '<div class="tbl"><table style="min-width:' + minw + 'px"><thead><tr>' + tete.map(function (h) { return "<th>" + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  function prow(titre, droite, sous, attrs) {
    return '<div class="rv-ligne"' + (attrs || "") + ' style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center">' +
      '<span style="font-weight:600;min-width:0">' + titre + "</span>" + droite + '</span><span style="font-size:12.5px;color:var(--mut);line-height:1.45">' + sous + "</span></div>";
  }
  function note(t) { return '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t + "</p>"; }
  function kv(k, v, col) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid var(--line)">' +
      '<span style="font-size:13px;color:var(--mut)">' + k + '</span><span style="font-family:' + MONO + ";font-size:13.500px;color:" + (col || "var(--ink)") + ';text-align:right">' + v + "</span></div>";
  }
  function smallBtns(b) { return '<span style="display:flex;gap:8px;flex-wrap:nowrap">' + b.join("") + "</span>"; }
  function evrow(t, txt, kind, qui) {
    var col = { ok: "var(--ok)", warn: "var(--warn)", err: "var(--err)", mut: "var(--mut)" }[kind], icn = { ok: "check", warn: "warn", err: "stop", mut: "clock" }[kind];
    var w = qui ? '<span style="font-size:12px;color:var(--mut)">' + qui + "</span>" : "";
    return '<div style="display:flex;gap:14px;padding:12px 0;border-top:1px solid var(--line)"><span style="font-family:' + MONO + ';font-size:12.5px;color:var(--mut);flex:0 0 52px;padding-top:2px">' + t + "</span>" +
      '<span style="color:' + { ok: "var(--okt)", warn: "var(--warnt)", err: "var(--errt)", mut: "var(--mut)" }[kind] + ';display:flex;padding-top:1px">' + ico(icn, 18, 1.9, col) + '</span><div style="flex:1;min-width:0;display:flex;flex-direction:column;gap:2px"><span style="font-size:14px;line-height:1.5;color:var(--ink)">' + txt + "</span>" + w + "</div></div>";
  }
  // Avec attrs (droit d'agir) : un vrai bouton (role=switch), relié par VR.lier ; sinon une image de l'état.
  function interrupteur(on, label, lg, attrs) {
    var nom = label + L(lg, " : ", ": ") + (on ? L(lg, "activé", "on") : L(lg, "coupé", "off"));
    var etat = '<span class="rv-etat"><span aria-hidden="true">' + (on ? L(lg, "Allumé", "On") : L(lg, "Éteint", "Off")) + "</span>";
    var st = ' class="interrupteur gd" data-on="' + !!on + '" aria-label="' + nom + '"';
    return etat + (attrs ? '<button type="button" role="switch" aria-checked="' + !!on + '"' + attrs + st + "><span></span></button>"
      : '<span role="img"' + st + "><span></span></span>") + "</span>";
  }
  function bars(rows) {
    var mx = Math.max.apply(null, rows.map(function (r) { return r[1]; }).concat([1]));
    return rows.map(function (r) {
      return '<div style="display:flex;align-items:center;gap:12px;padding:7px 0"><span style="flex:0 0 38%;font-size:13.5px;color:var(--ink2);min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">' + r[0] + "</span>" +
        '<span aria-hidden="true" style="flex:1;height:8px;border-radius:4px;background:var(--line)"><span class="grow" style="display:block;height:8px;border-radius:4px;width:' + Math.round(r[1] / mx * 100) + "%;background:" + (r[2] || "var(--G)") + '"></span></span>' +
        '<span style="font-family:' + MONO + ';font-size:13px;min-width:56px;text-align:right">' + r[3] + "</span></div>";
    }).join("");
  }
  // Champ de formulaire (.fd).
  function champ(id, label, controle, aide) {
    return '<div class="fd"><label for="' + id + '">' + label + "</label>" + controle + (aide ? '<span class="hint" id="' + id + 'h">' + aide + "</span>" : "") + "</div>";
  }

  // ---- états sans donnée
  // etat : "vide" | "desactive" | "inconnu" ; lien : [href, texte] facultatif.
  function vide(etat, titre, texte, lien, lg) {
    var icn = { vide: "clock", desactive: "power", inconnu: "question" }[etat];
    var a = "";
    if (lien) { a = '<a class="va" href="' + lien[0] + '"' + (lien[2] || "") + ">" + ico(lien[3] || "retry", 16) + "<span>" + lien[1] + "</span></a>"; }
    return '<div class="vide" role="status"><span class="vi">' + ico(icn, 20) + '</span><div style="min-width:0"><p class="vt">' + titre + '</p><p class="vx">' + texte + "</p>" + a + "</div></div>";
  }
  function videVide(quoi, quand, lg) { return vide("vide", L(lg, "Rien encore enregistré", "Nothing recorded yet"), quoi + L(lg, " apparaîtra ici ", " will appear here ") + quand + ".", null, lg); }
  function videInconnu(raison, lg, href) {
    return vide("inconnu", L(lg, "Donnée inconnue", "Unknown data"), raison + L(lg, " La valeur n'est pas zéro : elle n'est pas connue.", " The value is not zero: it is not known."),
      [href || location.pathname.split("/").pop() || "#", L(lg, "Réessayer", "Try again")], lg);
  }
  // Page des réglages de données (page Vigie Système › Données).
  function reglages() {
    return "systeme-donnees.html";
  }
  // Route refusée à ce compte (403 : un propriétaire de bases n'a pas accès aux rovers du réseau).
  function videReserve(quoi, lg) {
    return vide("inconnu", L(lg, "Réservé à l’équipe du hub", "Reserved to the hub team"), quoi +
      L(lg, " se voient avec un compte lecteur, opérateur ou administrateur ; un compte propriétaire voit ses bases et ses appareils.",
        " are visible with a viewer, operator or administrator account; an owner account sees its bases and its devices."), null, lg);
  }
  function refuse(e) { return !!(e && e.statut === 403); }
  // Réglage coupé : lien vers Système › Données (page Vigie).
  function videDesactive(fonction, texte, lg) {
    return vide("desactive", L(lg, "Désactivé : ", "Off: ") + fonction, texte,
      [reglages(), L(lg, "Activer dans Système › Données", "Turn on in System › Data"), "", "sliders"], lg);
  }

  // ---- types d'usage : la forme dit le type, la couleur dit le milieu
  var MILIEU = { terre: ["Terre", "Land", "var(--G)"], mer: ["Mer", "Sea", "var(--B)"], air: ["Air", "Air", "var(--R)"], inconnu: ["Inconnu", "Unknown", "var(--ink2)"] };
  // Types connus du hub (règles par défaut, rover_type.c) et aviation (règle qu'un administrateur
  // peut ajouter) : forme et traduction anglaise du libellé par défaut.
  var FORMES = { geometre: "plus", agricole: "square", travaux_publics: "hex", voiture: "circle", a_pied: "tri", position_fixe: "ring",
    bateau: "boat", drone: "x", avion: "plane", aviation: "plane", inconnu: "dash" };
  var EN = { "Géomètre": "Surveyor", "Engin agricole": "Farm machine", "Travaux publics": "Public works", "Voiture": "Car", "Voiture, camion": "Car, truck",
    "À pied": "On foot", "Position fixe": "Fixed position", "Bateau": "Boat", "Drone": "Drone", "Aviation": "Aviation", "Inconnu": "Unknown" };
  var ORDRE = ["geometre", "agricole", "travaux_publics", "voiture", "a_pied", "position_fixe", "bateau", "drone", "avion", "aviation"];
  function libelle(kind, label, lg) {
    var l = label || (kind === "inconnu" ? "Inconnu" : kind);
    return lg === "en" && EN[l] ? EN[l] : l;
  }
  // Une décimale, arrondie (« {:.1f} » de Python : valeur binaire
  // exacte, égalité vers le chiffre pair).
  function f1(v) {
    var q = v * 4;
    if (Number.isInteger(q) && Math.abs(q) % 2 === 1) { var b = Math.floor(v * 10); return ((b % 2 === 0 ? b : b + 1) / 10).toFixed(1); }
    return v.toFixed(1);
  }
  function glyph(kind, milieu, x, y, s, rot, op) {
    // milieu : terre | mer | air | inconnu, ou une couleur « var(--…) » (carte : selon la solution ou l'altitude).
    var sh = FORMES[kind] || "circle", col = String(milieu).indexOf("var(") === 0 ? milieu : (MILIEU[milieu] || MILIEU.inconnu)[2];
    var f = 'fill-opacity="' + op + '" stroke-width="' + f1(Math.max(s * 0.18, 0.8)) + '" style="fill:' + col + ';stroke:var(--bg)"';
    if (sh === "plus") { return '<path d="M' + f1(x - s * 0.32) + " " + f1(y - s) + "h" + f1(s * 0.64) + "v" + f1(s * 0.68) + "h" + f1(s * 0.68) + "v" + f1(s * 0.64) + "h" + f1(-s * 0.68) + "v" + f1(s * 0.68) + "h" + f1(-s * 0.64) + "v" + f1(-s * 0.68) + "h" + f1(-s * 0.68) + "v" + f1(-s * 0.64) + "h" + f1(s * 0.68) + 'z" ' + f + "/>"; }
    if (sh === "square") { return '<rect x="' + f1(x - s * 0.8) + '" y="' + f1(y - s * 0.8) + '" width="' + f1(s * 1.6) + '" height="' + f1(s * 1.6) + '" ' + f + "/>"; }
    if (sh === "hex") { return '<path d="M' + f1(x) + " " + f1(y - s * 1.1) + "l" + f1(s * 1.1) + " " + f1(s * 1.1) + "l" + f1(-s * 1.1) + " " + f1(s * 1.1) + "l" + f1(-s * 1.1) + " " + f1(-s * 1.1) + 'z" ' + f + "/>"; }
    if (sh === "circle") { return '<circle cx="' + f1(x) + '" cy="' + f1(y) + '" r="' + f1(s * 0.85) + '" ' + f + "/>"; }
    if (sh === "tri") { return '<path d="M' + f1(x) + " " + f1(y - s) + "l" + f1(s * 0.95) + " " + f1(s * 1.7) + "h" + f1(-s * 1.9) + 'z" ' + f + "/>"; }
    if (sh === "ring") { return '<circle cx="' + f1(x) + '" cy="' + f1(y) + '" r="' + f1(s * 0.7) + '" fill="none" stroke-width="' + f1(s * 0.35) + '" stroke-opacity="' + op + '" style="stroke:' + col + '"/>'; }
    if (sh === "boat") { return '<path d="M' + f1(x - s) + " " + f1(y - s * 0.3) + "h" + f1(s * 2) + "l" + f1(-s * 0.55) + " " + f1(s) + "h" + f1(-s * 0.9) + 'z" ' + f + "/>"; }
    if (sh === "x") { return '<path d="M' + f1(x - s * 0.8) + " " + f1(y - s * 0.8) + "L" + f1(x + s * 0.8) + " " + f1(y + s * 0.8) + "M" + f1(x + s * 0.8) + " " + f1(y - s * 0.8) + "L" + f1(x - s * 0.8) + " " + f1(y + s * 0.8) + '" stroke-opacity="' + op + '" stroke-width="' + f1(s * 0.42) + '" stroke-linecap="round" style="stroke:' + col + '"/>'; }
    if (sh === "plane") { return '<path transform="rotate(' + (rot || 0) + " " + f1(x) + " " + f1(y) + ')" d="M' + f1(x) + " " + f1(y - s * 1.15) + "l" + f1(s * 0.9) + " " + f1(s * 2) + "l" + f1(-s * 0.9) + " " + f1(-s * 0.55) + "l" + f1(-s * 0.9) + " " + f1(s * 0.55) + 'z" ' + f + "/>"; }
    return '<path d="M' + f1(x - s * 0.8) + " " + f1(y) + "h" + f1(s * 1.6) + '" stroke-opacity="' + op + '" stroke-width="' + f1(s * 0.4) + '" stroke-linecap="round" style="stroke:' + col + '"/>';
  }
  // Milieu par défaut d'un type (légendes, filtres) quand le hub ne le donne pas.
  var MIL_TYPE = { bateau: "mer", drone: "air", avion: "air", aviation: "air", inconnu: "inconnu" };
  function gicon(kind, milieu, taille) {
    taille = taille || 18;
    return '<svg aria-hidden="true" width="' + taille + '" height="' + taille + '" viewBox="-9 -9 18 18" style="flex:none">' + glyph(kind, milieu || MIL_TYPE[kind] || "terre", 0, 0, 6.5, 0, 1) + "</svg>";
  }
  // Symbole d'un type dans les listes et les filtres : la forme et la couleur du type (milieu habituel
  // du type) ; le milieu réel se lit dans la colonne « Zone » et sur la carte.
  function tword(kind, milieu, label, comment, lg) {
    var h = comment ? '<span style="font-size:11.5px;color:var(--mut)">' + comment + "</span>" : "";
    return '<span style="display:inline-flex;align-items:center;gap:7px;white-space:nowrap">' + gicon(kind) + esc(libelle(kind, label, lg)) + h + "</span>";
  }
  // Légende des types présents et des couleurs de milieu.
  function legende(types, lg) {
    var it = function (t) { return '<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:var(--ink2)">' + gicon(t[0], t[2], 14) + esc(libelle(t[0], t[1], lg)) + "</span>"; };
    var mil = ["terre", "mer", "air"].map(function (m) {
      return '<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:var(--ink2)"><span aria-hidden="true" style="width:12px;height:12px;border-radius:3px;background:' + MILIEU[m][2] + '"></span>' + L(lg, MILIEU[m][0], MILIEU[m][1]) + "</span>";
    }).join("");
    return '<div style="display:flex;gap:6px 16px;flex-wrap:wrap;margin-top:12px">' + types.map(it).join("") + "</div>" +
      '<div style="display:flex;gap:6px 16px;flex-wrap:wrap;margin-top:8px;font-size:13px;color:var(--mut)"><span>' + L(lg, "Couleur du milieu :", "Setting colour:") + "</span>" + mil + "</div>";
  }

  // ---- zones (continent › pays › région) d'après les fonds de carte du hub
  var CONT = { "Europe": ["Europe", "Europe"], "Africa": ["Afrique", "Africa"], "Asia": ["Asie", "Asia"], "North America": ["Amérique du Nord", "North America"],
    "South America": ["Amérique du Sud", "South America"], "Oceania": ["Océanie", "Oceania"], "Antarctica": ["Antarctique", "Antarctica"],
    "Seven seas (open ocean)": ["Îles du large", "Open ocean islands"] };
  var geo = { monde: null, pays: {}, attente: {}, etat: "" };
  function lireGeo(nom) {
    return fetch("/geo/" + nom, { credentials: "same-origin", cache: "default" }).then(function (r) { return r.ok ? r.json() : null; }).catch(function () { return null; });
  }
  function boite(g) {
    var b = [180, 90, -180, -90];
    var pts = function (a) { a.forEach(function (p) { if (p[0] < b[0]) { b[0] = p[0]; } if (p[1] < b[1]) { b[1] = p[1]; } if (p[0] > b[2]) { b[2] = p[0]; } if (p[1] > b[3]) { b[3] = p[1]; } }); };
    if (g.type === "Polygon") { g.coordinates.forEach(pts); } else if (g.type === "MultiPolygon") { g.coordinates.forEach(function (p) { p.forEach(pts); }); }
    return b;
  }
  function preparer(fc) {
    if (!fc || !Array.isArray(fc.features)) { return null; }
    fc.features.forEach(function (f) { if (f.geometry) { f.b = boite(f.geometry); } });
    return fc;
  }
  function dansAnneau(a, x, y) {
    var c = false;
    for (var i = 0, j = a.length - 1; i < a.length; j = i++) {
      var xi = a[i][0], yi = a[i][1], xj = a[j][0], yj = a[j][1];
      if (((yi > y) !== (yj > y)) && (x < (xj - xi) * (y - yi) / (yj - yi) + xi)) { c = !c; }
    }
    return c;
  }
  function dedans(g, x, y) {
    var polys = g.type === "Polygon" ? [g.coordinates] : g.type === "MultiPolygon" ? g.coordinates : [];
    return polys.some(function (p) { var c = false; p.forEach(function (a) { if (dansAnneau(a, x, y)) { c = !c; } }); return c; });
  }
  function trouver(fc, lon, lat) {
    if (!fc) { return null; }
    for (var i = 0; i < fc.features.length; i++) {
      var f = fc.features[i], b = f.b;
      if (b && lon >= b[0] && lon <= b[2] && lat >= b[1] && lat <= b[3] && dedans(f.geometry, lon, lat)) { return f.properties || {}; }
    }
    return null;
  }
  // Charge le fond du monde, puis ceux des pays où sont les points (une fois chacun).
  function chargerZones(points) {
    var monde = geo.monde ? Promise.resolve(geo.monde) : lireGeo("monde.json").then(function (fc) { geo.monde = preparer(fc); geo.etat = geo.monde ? "ok" : "absent"; return geo.monde; });
    return monde.then(function (m) {
      if (!m) { return null; }
      var ids = {};
      points.forEach(function (p) { var z = trouver(m, p[1], p[0]); if (z && z.id && !(z.id in geo.pays)) { ids[z.id] = true; } });
      return Promise.all(Object.keys(ids).map(function (id) {
        if (!/^[A-Z]{3}$/.test(id)) { geo.pays[id] = null; return null; }
        if (!geo.attente[id]) { geo.attente[id] = lireGeo("pays/" + id + ".json").then(function (fc) { geo.pays[id] = preparer(fc); }); }
        return geo.attente[id];
      }));
    });
  }
  var cacheZone = {};
  // {cont, pays: {id, nom, en}, region: {id, nom, en}} ou null.
  function zone(lat, lon) {
    if (typeof lat !== "number" || typeof lon !== "number" || !geo.monde) { return null; }
    var k = lat.toFixed(3) + "," + lon.toFixed(3);
    if (cacheZone[k] !== undefined) { return cacheZone[k]; }
    var p = trouver(geo.monde, lon, lat), z = null;
    if (p) {
      var r = geo.pays[p.id] ? trouver(geo.pays[p.id], lon, lat) : null;
      // Belgique : le fond donne les provinces ; on montre la région (ISO 3166-2:BE, BE-W… Wallonie, BE-V… Flandre).
      if (r && p.id === "BEL" && /^BE-[WV]/.test(r.id)) { r = r.id.charAt(3) === "W" ? { id: "BE-WAL", nom: "Wallonie", en: "Wallonia" } : { id: "BE-VLG", nom: "Flandre", en: "Flanders" }; }
      z = { cont: p.cont || "", pays: { id: p.id, nom: p.nom || p.id, en: p.en || p.nom || p.id }, region: r ? { id: r.id, nom: r.nom || r.id, en: r.en || r.nom || r.id } : null };
    }
    if (geo.pays[p ? p.id : ""] !== undefined || !p) { cacheZone[k] = z; }
    return z;
  }
  function nomCont(c, lg) { var t = CONT[c]; return t ? L(lg, t[0], t[1]) : c; }
  function nomLieu(x, lg) { return x ? (lg === "en" ? x.en : x.nom) : ""; }
  // Texte de la colonne « Zone » : « France · Bretagne », « Mer », « sans position ».
  function texteZone(r, lg) {
    if (!r.pos) { return L(lg, "sans position", "no position"); }
    // Nom de la mer : champ « sea » de /rovers/motion (fond geo/mers.json, propre au hub C).
    // Noms de Natural Earth tels quels (« mer du Nord », « golfe de Gascogne ») : majuscule au début.
    if (r.milieu === "mer" && r.mer && r.mer.name) {
      var nm = String(L(lg, r.mer.name, r.mer.name_en || r.mer.name));
      return L(lg, "Mer · ", "Sea · ") + esc(nm.charAt(0).toUpperCase() + nm.slice(1));
    }
    if (r.milieu === "mer" && !r.zone) { return L(lg, "Mer", "Sea"); }
    if (!r.zone) { return "—"; }
    return esc(nomLieu(r.zone.pays, lg)) + (r.zone.region ? " · " + esc(nomLieu(r.zone.region, lg)) : "");
  }
  // Filtre de zone : chemin [continent, pays, région] (chaînes vides au-delà du niveau choisi).
  function dansZone(r, f) {
    if (!f[0]) { return true; }
    if (!r.zone || r.zone.cont !== f[0]) { return false; }
    if (f[1] && r.zone.pays.id !== f[1]) { return false; }
    if (f[2] && (!r.zone.region || r.zone.region.id !== f[2])) { return false; }
    return true;
  }
  // Fil d'Ariane de la zone choisie : html et, pour chaque lien dans l'ordre, le chemin qu'il choisit.
  function filZone(f, rovers, lg) {
    var parts = [[L(lg, "Monde", "World"), f[0] ? "" : null]], chemins = [];
    if (f[0]) { chemins.push(["", "", ""]); }
    var un = rovers.filter(function (r) { return r.zone && (!f[0] || r.zone.cont === f[0]); });
    if (f[0]) { parts.push([esc(nomCont(f[0], lg)), f[1] ? "" : null]); if (f[1]) { chemins.push([f[0], "", ""]); } }
    if (f[1]) {
      var p = un.filter(function (r) { return r.zone.pays.id === f[1]; })[0];
      parts.push([esc(p ? nomLieu(p.zone.pays, lg) : f[1]), f[2] ? "" : null]);
      if (f[2]) { chemins.push([f[0], f[1], ""]); }
    }
    if (f[2]) {
      var q = un.filter(function (r) { return r.zone.region && r.zone.region.id === f[2]; })[0];
      parts.push([esc(q ? nomLieu(q.zone.region, lg) : f[2]), null]);
    }
    return { html: crumb(parts, lg), chemins: chemins };
  }
  function sousZones(f, rovers, lg) {
    var out = {}, n = {};
    rovers.forEach(function (r) {
      if (!r.zone || !dansZone(r, f)) { return; }
      var k, t;
      if (!f[0]) { k = r.zone.cont; t = nomCont(k, lg); } else if (!f[1]) { k = f[0] + "|" + r.zone.pays.id; t = nomLieu(r.zone.pays, lg); } else if (!f[2] && r.zone.region) { k = f[0] + "|" + f[1] + "|" + r.zone.region.id; t = nomLieu(r.zone.region, lg); } else { return; }
      out[k] = t; n[k] = (n[k] || 0) + 1;
    });
    return Object.keys(out).sort(function (a, b) { return n[b] - n[a] || out[a].localeCompare(out[b]); }).map(function (k) { return [k.split("|").concat(["", ""]).slice(0, 3), out[k], n[k]]; });
  }

  // Fil d'Ariane de la zone et, à côté, la liste des zones du niveau suivant (ajout : fait
  // avec la liste déroulante, en plus petit).
  // Choix d'une sous-zone (pays, région) : sous les panneaux de base, dans un champ .fd.
  function zoneSelect(sous, lg) {
    if (!sous || !sous.length) { return ""; }
    return champ("zone-sous", L(lg, "Aller à une zone", "Go to a zone"), choix("zone-sous", [L(lg, "Choisir une zone…", "Choose a zone…")].concat(sous.map(function (z) { return esc(z[1]) + " (" + z[2] + ")"; }))));
  }
  // <select> simple pour un champ .fd ; options déjà échappées.
  function choix(id, opts) {
    return '<select id="' + id + '">' + opts.map(function (o) { return "<option>" + o + "</option>"; }).join("") + "</select>";
  }

  // ---- rovers : liste du hub, mouvement et zone réunis
  // liste : GET /api/v1/rovers ; mouv : GET /api/v1/rovers/motion (réglage allumé) ou null.
  function reunir(liste, mouv) {
    var m = {};
    // Rangées fictives du mode démonstration (demo: true) : prises même quand le calcul est coupé.
    ((mouv && mouv.rovers) || []).forEach(function (x) { if (mouv.enabled || x.demo === true) { m[x.session_id] = x; } });
    return (liste || []).map(function (s) {
      var x = m[s.session_id] || null;
      var pos = typeof s.lat === "number" && typeof s.lon === "number";
      var v = x && typeof x.speed_kmh === "number" ? x.speed_kmh : (typeof s.speed_ms === "number" ? s.speed_ms * 3.6 : null);
      return {
        id: s.session_id, s: s, m: x, pos: pos, lat: pos ? s.lat : null, lon: pos ? s.lon : null,
        nom: s.software || s.user_agent || "", vitesse: v,
        alt: x && typeof x.alt_m === "number" ? x.alt_m : null, sol: x && typeof x.agl_m === "number" ? x.agl_m : null,
        cap: x && typeof x.heading_deg === "number" ? x.heading_deg : null,
        milieu: x ? x.medium : (pos ? "inconnu" : "inconnu"),
        kind: x ? x.kind : "inconnu", label: x ? x.kind_label : "Inconnu", mer: x && x.sea ? x.sea : null,
        q: typeof s.quality === "number" ? s.quality : null, zone: pos ? zone(s.lat, s.lon) : null, demo: s.demo === true
      };
    });
  }
  // ---- grand réseau (GET /api/v1/rovers/browse, propre au hub C) : au-delà de quelques milliers de
  // rovers, le hub trie, compte et regroupe lui-même ; la page ne reçoit qu'une page de lignes, les
  // comptes et les mailles de la carte. Sous le seuil (ou sur un hub qui ne connaît pas la route),
  // les pages gardent leur chemin d'origine, inchangé.
  function zoneGrand(z) {
    if (!z || !z.pays) { return null; }
    return { cont: z.cont || "", pays: { id: z.pays.id, nom: z.pays.nom || z.pays.id, en: z.pays.en || z.pays.nom || z.pays.id },
      region: z.region ? { id: z.region.id, nom: z.region.nom || z.region.id, en: z.region.en || z.region.nom || z.region.id } : null };
  }
  // Lignes {s, m, zone} du hub : mêmes rangées que reunir (zone donnée par le hub, à 1 km près).
  function reunirGrand(lignes) {
    return (lignes || []).map(function (l) {
      var s = l.s || {}, x = l.m || null;
      var pos = typeof s.lat === "number" && typeof s.lon === "number";
      var v = x && typeof x.speed_kmh === "number" ? x.speed_kmh : (typeof s.speed_ms === "number" ? s.speed_ms * 3.6 : null);
      return {
        id: s.session_id, s: s, m: x, pos: pos, lat: pos ? s.lat : null, lon: pos ? s.lon : null,
        nom: s.software || s.user_agent || "", vitesse: v,
        alt: x && typeof x.alt_m === "number" ? x.alt_m : null, sol: x && typeof x.agl_m === "number" ? x.agl_m : null,
        cap: x && typeof x.heading_deg === "number" ? x.heading_deg : null,
        milieu: x ? x.medium : "inconnu", kind: x ? x.kind : "inconnu", label: x ? x.kind_label : "Inconnu", mer: x && x.sea ? x.sea : null,
        q: typeof s.quality === "number" ? s.quality : null, zone: pos ? zoneGrand(l.zone) : null, demo: s.demo === true
      };
    });
  }
  // Types comptés par le hub ([[type, libellé, n]…]) : dans l'ordre de typesPresents, et leurs comptes.
  function typesGrand(liste) {
    var ct = {};
    var rows = (liste || []).map(function (t) { ct[t[0]] = t[2]; return { kind: t[0], label: t[1] }; });
    return { types: typesPresents(rows), ct: ct };
  }
  // Fil d'Ariane de la zone choisie, d'après les noms donnés par le hub.
  function filZoneGrand(f, fil, lg) {
    var parts = [[L(lg, "Monde", "World"), f[0] ? "" : null]], chemins = [];
    if (f[0]) { chemins.push(["", "", ""]); parts.push([esc(nomCont(f[0], lg)), f[1] ? "" : null]); if (f[1]) { chemins.push([f[0], "", ""]); } }
    if (f[1]) { parts.push([esc(fil && fil.pays ? nomLieu(fil.pays, lg) : f[1]), f[2] ? "" : null]); if (f[2]) { chemins.push([f[0], f[1], ""]); } }
    if (f[2]) { parts.push([esc(fil && fil.region ? nomLieu(fil.region, lg) : f[2]), null]); }
    return { html: crumb(parts, lg), chemins: chemins };
  }
  // Sous-zones comptées par le hub ([[chemin], nom, en, n]…), rangées comme sousZones.
  function sousGrand(f, sous, lg) {
    return (sous || []).map(function (z) {
      var t = !f[0] ? nomCont(z[0][0], lg) : L(lg, z[1], z[2]);
      return [z[0], t, z[3]];
    }).sort(function (a, b) { return b[2] - a[2] || a[1].localeCompare(b[1]); });
  }
  // Fond d'un pays (régions), sans point à localiser.
  function chargerPays(id) {
    if (!/^[A-Z]{3}$/.test(id || "")) { return Promise.resolve(null); }
    if (geo.pays[id] !== undefined) { return Promise.resolve(geo.pays[id]); }
    if (!geo.attente[id]) { geo.attente[id] = lireGeo("pays/" + id + ".json").then(function (fc) { geo.pays[id] = preparer(fc); }); }
    return geo.attente[id];
  }
  // Solution de la GGA (champ 6) : texte et nuance de la pastille.
  function solution(q, lg) {
    if (q === 4) { return ["ok", L(lg, "fixé", "fixed")]; }
    if (q === 5) { return ["warn", L(lg, "flottant", "float")]; }
    if (q === 2) { return ["warn", "DGNSS"]; }
    if (q === 1) { return ["err", L(lg, "autonome", "standalone")]; }
    if (q === 0) { return ["err", L(lg, "sans position", "no fix")]; }
    if (typeof q === "number") { return ["mut", L(lg, "qualité ", "quality ") + q]; }
    return ["mut", L(lg, "sans GGA", "no GGA")];
  }
  // Rang pour « la moins bonne d'abord » : sans position, autonome, DGNSS, flottant, fixé.
  function rangSolution(q) { return q === 4 ? 4 : q === 5 ? 3 : q === 2 ? 2 : q === 1 ? 1 : 0; }
  function compte(list, f) { var o = {}; list.forEach(function (x) { var k = f(x); o[k] = (o[k] || 0) + 1; }); return o; }
  // Types présents, dans l'ordre, chacun avec son libellé et son milieu.
  function typesPresents(list) {
    var vus = {};
    list.forEach(function (r) { if (!vus[r.kind]) { vus[r.kind] = [r.kind, r.label, MIL_TYPE[r.kind] || "terre"]; } });
    var k = Object.keys(vus).sort(function (a, b) {
      var ia = ORDRE.indexOf(a), ib = ORDRE.indexOf(b);
      if (a === "inconnu") { return 1; }
      if (b === "inconnu") { return -1; }
      return (ia < 0 ? 99 : ia) - (ib < 0 ? 99 : ib) || a.localeCompare(b);
    });
    return k.map(function (x) { return vus[x]; });
  }

  // ---- fenêtre (.voile, .dlg, .pied) ; gardée d'un rendu à
  // l'autre (la coquille récrit la page à chaque relecture).
  // Lectures qui se chevauchent (relecture périodique partie avant une action, puis relecture
  // demandée après l'action) : une réponse plus ancienne que la dernière demandée ne doit pas
  // remplacer la plus récente. Chaque lecture rend les données de la dernière lecture lancée.
  function dernierSeul(charger) {
    var n = 0, derniere = null;
    return function (api) {
      var k = ++n, p = charger(api);
      derniere = p;
      return p.then(function (d) { return k === n ? d : derniere; });
    };
  }
  var fenetre = null, retour = null, apresFermeture = null;
  // La coquille ne récrit pas la page tant qu'une fenêtre est ouverte (Vigie.occupe) : à la fermeture,
  // la page se récrit tout de suite avec les dernières données lues (fonction donnée par la page).
  function surFermeture(f) { apresFermeture = f; }
  function ouvrir(html, apres) {
    fermer(true);
    retour = document.activeElement;
    var d = document.createElement("div");
    d.className = "voile";
    d.innerHTML = '<div class="dlg" role="dialog" aria-modal="true" aria-labelledby="dlgT">' + html + "</div>";
    fenetre = d;
    rattacher();
    d.addEventListener("keydown", function (ev) {
      if (ev.key === "Escape") { ev.preventDefault(); fermer(); return; }
      if (ev.key !== "Tab") { return; }
      var f = d.querySelectorAll("button,input,select,textarea,a[href]");
      if (!f.length) { return; }
      if (ev.shiftKey && document.activeElement === f[0]) { ev.preventDefault(); f[f.length - 1].focus(); }
      else if (!ev.shiftKey && document.activeElement === f[f.length - 1]) { ev.preventDefault(); f[0].focus(); }
    });
    d.addEventListener("click", function (ev) { if (ev.target === d) { fermer(); } });
    d.querySelectorAll("[data-fermer]").forEach(function (b) { b.addEventListener("click", fermer); });
    if (apres) { apres(d); }
    var premier = d.querySelector("input,select,textarea") || d.querySelector("[data-ok]") || d.querySelector("button");
    if (premier) { premier.focus(); }
    return d;
  }
  // Échap ferme la fenêtre même si le curseur l'a quittée.
  document.addEventListener("keydown", function (ev) {
    if (ev.key === "Escape" && fenetre && !fenetre.contains(document.activeElement)) { ev.preventDefault(); fermer(); }
  });
  function rattacher() {
    if (!fenetre) { return; }
    var app = document.querySelector("[data-lang]:not([hidden]) > .app");
    if (app && fenetre.parentNode !== app) {
      // Déplacée (page récrite) : le curseur reste dans la fenêtre.
      var actif = document.activeElement, dedansF = fenetre.contains(actif);
      app.appendChild(fenetre);
      if (dedansF && actif.isConnected) { actif.focus(); }
      else { var f = fenetre.querySelector("input,select,textarea,button"); if (f) { f.focus(); } }
    }
  }
  function fermer(enchaine) {
    var ouverte = !!fenetre;
    if (fenetre && fenetre.parentNode) { fenetre.parentNode.removeChild(fenetre); }
    fenetre = null;
    if (retour && retour.isConnected) { retour.focus(); }
    retour = null;
    if (ouverte && enchaine !== true && apresFermeture) { apresFermeture(); }
  }
  // ok : true (réussi), false (refusé) ou "warn" (enregistré, avec une réserve).
  function resultat(ok, titre, texte, lg) {
    var c = ok === "warn" ? ["var(--warn)", "var(--warnt)", "warn"] : ok ? ["var(--ok)", "var(--okt)", "check"] : ["var(--err)", "var(--errt)", "stop"];
    return '<div class="res"><span class="ri" style="background:color-mix(in srgb,' + c[0] + " 16%,transparent);color:" + c[1] + '">' + ico(c[2], 22) +
      '</span><div style="min-width:0"><h2 id="dlgT">' + titre + '</h2><p style="margin-top:6px">' + texte + "</p></div></div>" +
      '<div class="pied">' + btn(L(lg, "Fermer", "Close"), null, true, " data-fermer") + "</div>";
  }
  // Confirmation : promesse vraie si l'utilisateur confirme.
  function confirmer(titre, texte, ok, lg, coupure) {
    return new Promise(function (res) {
      var fait = false;
      ouvrir('<h2 id="dlgT">' + titre + "</h2><p>" + texte + '</p><div class="pied">' + btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") +
        btn(ok, null, true, coupure ? ' data-ok class="rv-coupure"' : " data-ok") + "</div>", function (d) {
        d.querySelector("[data-ok]").addEventListener("click", function () { fait = true; fermer(); res(true); });
        d.querySelectorAll("[data-fermer]").forEach(function (b) { b.addEventListener("click", function () { if (!fait) { res(false); } }); });
        d.addEventListener("keydown", function (ev) { if (ev.key === "Escape" && !fait) { res(false); } });
      });
    });
  }
  // Boutons d'action : marqués à l'écriture (attribut « attr » et « data-i »), reliés ici, et la
  // marque retirée aussitôt : le balisage affiché reste celui.
  function lier(main, attr, fn) {
    main.querySelectorAll("[" + attr + "]").forEach(function (el) {
      var v = el.getAttribute(attr), i = el.getAttribute("data-i");
      el.removeAttribute(attr);
      el.removeAttribute("data-i");
      el.addEventListener("click", function (ev) { ev.preventDefault(); fn(v, i === null ? null : Number(i), el); });
    });
  }
  // Action enregistrée et journalisée par le hub, caster pas encore à jour (réponse « caster_pending »).
  function attenteCaster(lg, r) {
    if (r && r.caster_refused) {
      return L(lg, "Enregistré et journalisé par le hub, mais pas encore appliqué : le caster répond et a refusé la liste, il garde l’ancienne. L’alerte « Fichier refusé par le caster » dit quoi faire ; le hub réessaie toutes les minutes.",
        "Recorded and logged by the hub, but not applied yet: the caster answers and refused the list, it keeps the previous one. The “File refused by the caster” alert says what to do; the hub retries every minute.");
    }
    return L(lg, "Enregistré et journalisé par le hub ; le caster n’est pas encore à jour (il ne répond pas), le hub réessaie toutes les minutes.",
      "Recorded and logged by the hub; the caster is not up to date yet (it does not answer), the hub retries every minute.");
  }
  function erreur(e, lg) {
    if (typeof Vigie !== "undefined" && e instanceof Vigie.Muet) { return L(lg, "Le hub ou le caster ne répond pas (code " + e.statut + "). Réessayez dans un moment.", "The hub or the caster does not answer (code " + e.statut + "). Try again in a moment."); }
    var t = e && e.message ? e.message : String(e);
    // Réponse du hub « caster_unavailable » (502) : c'est le caster qui ne répond pas, rien n'est fait.
    if (e && e.code === "caster_unavailable") { return L(lg, "Le caster ne répond pas : rien n’est fait. Réessayez dans un moment. (", "The caster does not answer: nothing is done. Try again in a moment. (") + esc(t) + ")"; }
    return L(lg, "Le hub a refusé : ", "The hub refused: ") + esc(t);
  }
  // Message d'une action : montré 20 s, puis retiré aux relectures suivantes.
  // Partie ajoutée : le commentaire puis une grille .g de panneaux, hors de la grille de base.
  function ajouts(html) { return html ? "<!-- vigie:ajouts -->" + '<div class="g">' + html + "</div>" : ""; }
  function recent(st) {
    if (!st.message) { return ""; }
    if (st.message !== st.vuMessage) { st.vuMessage = st.message; st.tMessage = Date.now(); }
    if (Date.now() - st.tMessage > 20000) { st.message = null; return ""; }
    return st.message;
  }
  // Message dans la page (.msg) : kind ok | warn | err.
  function msg(kind, texte) {
    var c = { ok: ["var(--ok)", "var(--okt)", "check"], warn: ["var(--warn)", "var(--warnt)", "warn"], err: ["var(--err)", "var(--errt)", "stop"] }[kind];
    return '<div class="msg" role="status" style="display:flex;gap:10px;align-items:flex-start;padding:12px 14px;border-radius:12px;font-size:14px;line-height:1.45;margin-top:12px;border:1px solid color-mix(in srgb,' + c[0] +
      " 40%,transparent);background:color-mix(in srgb," + c[0] + " 10%,transparent);color:var(--ink)\"><span style=\"color:" + c[1] + ';display:flex">' + ico(c[2], 18) + "</span><span>" + texte + "</span></div>";
  }

  return { esc: esc, L: L, bureau: bureau, nb: nb, nb1: nb1, depuis: depuis, quand: quand, duree: duree, jourMois: jourMois, hm: hm, date: date,
    ico: ico, pageHead: pageHead, card: card, btn: btn, chipc: chipc, band: band, bilan: bilan, nombre: nombre, filtres: filtres, newBadge: newBadge, frow: frow, crumb: crumb, chiprow: chiprow,
    rng: rng, sel: sel, pill: pill, tbl: tbl, prow: prow, note: note, kv: kv, smallBtns: smallBtns, evrow: evrow, interrupteur: interrupteur, bars: bars,
    champ: champ, vide: vide, videVide: videVide, videInconnu: videInconnu, videDesactive: videDesactive, videReserve: videReserve, refuse: refuse, reglages: reglages,
    MILIEU: MILIEU, glyph: glyph, gicon: gicon, tword: tword, legende: legende, libelle: libelle, f1: f1,
    chargerZones: chargerZones, zone: zone, nomCont: nomCont, nomLieu: nomLieu, texteZone: texteZone, dansZone: dansZone, filZone: filZone, sousZones: sousZones, zoneSelect: zoneSelect, choix: choix,
    geo: geo, reunir: reunir, reunirGrand: reunirGrand, typesGrand: typesGrand, filZoneGrand: filZoneGrand, sousGrand: sousGrand, chargerPays: chargerPays,
    solution: solution, rangSolution: rangSolution, compte: compte, typesPresents: typesPresents,
    // Protocole de comparaison, version 2 : ce qui suit ce commentaire dans main est la partie ajoutée
    // (fonctions ajoutées), placée après tous les panneaux de base.
    // Enfant direct de main, après la grille des panneaux de base : une seconde grille .g.
    AJOUTS: "<!-- vigie:ajouts -->", ajouts: ajouts,
    dernierSeul: dernierSeul, ouvrir: ouvrir, rattacher: rattacher, surFermeture: surFermeture, fermer: fermer, resultat: resultat, confirmer: confirmer, lier: lier, erreur: erreur, attenteCaster: attenteCaster, msg: msg, recent: recent };
})();
