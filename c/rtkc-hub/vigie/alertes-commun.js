// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : éléments communs des pages « Alertes », « Rapports », « Agents IA » et
// « Statistiques ». Composants (balisage exact) :
// en-tête de page, panneau, ligne clé-valeur, pastilles de choix, barres, chiffre clé, ligne de
// liste du téléphone, constat, états sans donnée (alertes-etats-vides.html, stats-etats-vides.html)
// et fenêtre de dialogue (base-qvnt-prevenir.html). Aucune donnée ici : les pages les remplissent
// avec les réponses du hub.
/* global Vigie */
var VA = (function () {
  "use strict";
  var MONO = "'IBM Plex Mono',ui-monospace,monospace";
  var DISP = "'Bricolage Grotesque','IBM Plex Sans',sans-serif";
  var BTN = "display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font:600 14px Verdana,Geneva,'DejaVu Sans',sans-serif;cursor:pointer;";
  var BTN_GHOST = BTN + "background:transparent;color:var(--ink);border:1px solid var(--line)";
  var BTN_SOLID = BTN + "background:var(--ink);color:var(--onacc);border:1px solid var(--ink)";

  function svg(w, sw, stroke, corps) {
    return '<svg aria-hidden="true" width="' + w + '" height="' + w + '" viewBox="0 0 24 24" fill="none" stroke="' + stroke +
      '" stroke-width="' + sw + '" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + corps + "</svg>";
  }
  // Tracés des icônes.
  var TRACES = {
    bell: '<path d="M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15z"/><path d="M10 21h4"/>',
    sliders: '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/>',
    stop: '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>',
    warn: '<path d="M12 3.5 22 20H2z"/><path d="M12 10v4.5M12 17.2v.3"/>',
    check: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>',
    box: '<rect x="3" y="7" width="18" height="10" rx="2"/><path d="M7 12h.01M10.500 12h.01M15 12h3"/>',
    list: '<path d="M9 6h11M9 12h11M9 18h11"/><path d="M4.500 6h.01M4.500 12h.01M4.500 18h.01"/>',
    cast: '<path d="M12 20V12"/><path d="M8.500 15.500a5 5 0 1 1 7 0M5.500 18.500a9 9 0 1 1 13 0"/>',
    chip: '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9.5 2.5v3.5M14.5 2.5v3.5M9.5 18v3.5M14.5 18v3.5M2.5 9.5H6M2.5 14.5H6M18 9.5h3.5M18 14.5h3.5"/>',
    arrow: '<path d="M5 12h14M13.500 6.500 19 12l-5.500 5.500"/>',
    down: '<path d="M12 4v11M7.500 11 12 15.500 16.500 11"/><path d="M4.500 20h15"/>',
    user: '<circle cx="12" cy="8.500" r="3.500"/><path d="M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500"/>',
    clock: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.500 2"/>',
    power: '<path d="M12 3v8"/><path d="M6.300 6.800a8 8 0 1 0 11.400 0"/>',
    question: '<circle cx="12" cy="12" r="9"/><path d="M9.500 9.500a2.500 2.500 0 1 1 3.500 2.300c-.700.300-1 .900-1 1.600v.600"/><path d="M12 17.200v.3"/>',
    retry: '<path d="M20 12a8 8 0 1 1-2.600-5.900"/><path d="M20 4v5h-5"/>',
    mail: '<rect x="3" y="5.500" width="18" height="13" rx="2"/><path d="m3.500 7 8.500 6.500L20.500 7"/>',
    x: '<path d="M6 6l12 12M18 6 6 18"/>'
  };
  function ico(nom, w, stroke, sw) { return svg(w, sw, stroke || "currentColor", TRACES[nom]); }

  function esc(s) { return Vigie.esc(s); }

  // ---- composants
  function bouton(texte, o) {
    o = o || {};
    return '<button type="button"' + (o.attrs || "") + ' style="' + (o.plein ? BTN_SOLID : BTN_GHOST) + '">' +
      (o.icone ? ico(o.icone, 16, "currentColor", 2) : "") + texte + "</button>";
  }
  function entetePage(titre, texte, droite) {
    return '<div class="ph"><div><h1>' + titre + "</h1><p>" + texte + '</p></div><div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">' +
      (droite || "") + "</div></div>";
  }
  function teteCarte(icone, titre, meta) {
    return '<div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex">' +
      ico(icone, 18, "currentColor", 1.7) + '</span><h2 style="margin:0;font-family:' + DISP +
      ';font-size:18px;font-weight:600;letter-spacing:-.01em">' + titre + "</h2>" +
      (meta !== undefined && meta !== null && meta !== "" ? '<span style="margin-left:auto;font-family:' + MONO +
        ';font-size:12px;color:var(--mut);text-align:right">' + meta + "</span>" : "") + "</div>";
  }
  function carte(icone, titre, meta, corps, cls, attrs) {
    return '<section class="p ' + cls + '"' + (attrs || "") + ">" + teteCarte(icone, titre, meta) + corps + "</section>";
  }
  function cv(cle, valeur, couleur) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid var(--line)">' +
      '<span style="font-size:13px;color:var(--mut)">' + cle + '</span><span style="font-family:' + MONO + ";font-size:13.500px;color:" +
      (couleur || "var(--ink)") + ';text-align:right">' + valeur + "</span></div>";
  }
  function note(t) { return '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t + "</p>"; }
  function para(t) { return '<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:var(--ink2)">' + t + "</p>"; }
  // Pastilles de choix : [texte, nombre, actif, attributs].
  function pastilles(items) {
    return '<div style="display:flex;gap:8px;flex-wrap:wrap">' + items.map(function (it) {
      var on = it[2];
      return '<a href="#"' + (on ? ' aria-current="true"' : "") + (it[3] || "") +
        ' style="display:inline-flex;align-items:center;gap:8px;min-height:40px;padding:0 14px;border-radius:999px;font-size:13.5px;font-weight:500;border:1px solid ' +
        (on ? "var(--ink)" : "var(--line)") + ";background:" + (on ? "var(--ink)" : "transparent") + ";color:" + (on ? "var(--bg)" : "var(--ink2)") +
        '">' + it[0] + '<span style="font-family:' + MONO + ';font-size:12px;opacity:.8">' + it[1] + "</span></a>";
    }).join("") + "</div>";
  }
  // Barres : [libellé, valeur, couleur, texte de la valeur] ; largeur rapportée à
  // la plus grande valeur.
  function barres(lignes) {
    var mx = Math.max.apply(null, lignes.map(function (l) { return l[1]; }));
    return lignes.map(function (l) {
      var w = mx > 0 ? Math.round(l[1] / mx * 100) : 0;
      return '<div style="display:flex;align-items:center;gap:12px;padding:7px 0"><span style="flex:0 0 38%;font-size:13.5px;color:var(--ink2);min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">' +
        l[0] + '</span><span aria-hidden="true" style="flex:1;height:8px;border-radius:4px;background:var(--line)"><span class="grow" style="display:block;height:8px;border-radius:4px;width:' +
        w + "%;background:" + l[2] + '"></span></span><span style="font-family:' + MONO + ';font-size:13px;min-width:56px;text-align:right">' + l[3] + "</span></div>";
    }).join("");
  }
  // Chiffre clé.
  function chiffre(libelle, valeur, unite, sous) {
    return '<div style="display:flex;flex-direction:column;gap:6px;padding:14px 16px;border-radius:12px;background:var(--p2);min-width:0">' +
      '<span style="font-size:12.5px;color:var(--mut)">' + libelle + '</span><div style="display:flex;align-items:baseline;gap:6px;flex-wrap:wrap">' +
      '<span class="kpi" style="font-family:' + MONO + ';font-weight:500;letter-spacing:-.02em;color:var(--ink);line-height:1">' + valeur + "</span>" +
      '<span style="font-size:13px;color:var(--ink2)">' + unite + '</span></div><span style="font-size:12px;color:var(--mut)">' + sous + "</span></div>";
  }
  // Ligne de liste du téléphone.
  function ligneTel(titre, droite, sous, attrs) {
    return '<div' + (attrs || "") + ' style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="display:flex;justify-content:space-between;gap:10px;align-items:center">' +
      '<span style="font-weight:600;min-width:0">' + titre + "</span>" + droite + '</span><span style="font-size:12.5px;color:var(--mut);line-height:1.45">' + sous + "</span></div>";
  }
  // Constat : genre ok, warn ou err.
  var GENRES = { ok: ["var(--okt)", "var(--ok)", "check"], warn: ["var(--warnt)", "var(--warn)", "warn"], err: ["var(--errt)", "var(--err)", "stop"] };
  function constat(genre, titre, texte) {
    var g = GENRES[genre] || GENRES.warn;
    return '<div class="chk"><span style="color:' + g[0] + ';display:flex;padding-top:1px">' + ico(g[2], 20, g[1], 1.9) +
      '</span><div style="flex:1;min-width:0"><div style="font-size:14.5px;font-weight:600">' + titre +
      '</div><div style="font-size:13.5px;color:var(--ink2);line-height:1.5">' + texte + "</div></div></div>";
  }
  // Tableau.
  function tableau(tetes, lignes, minw) {
    return '<div class="tbl"><table style="min-width:' + minw + 'px"><thead><tr>' + tetes.map(function (h) { return "<th>" + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  // État sans donnée : genre « vide », « eteint » ou « inconnu ».
  var ETATS = { vide: "clock", eteint: "power", inconnu: "question" };
  function etat(genre, titre, texte, lien) {
    return '<div class="vide" role="status"><span class="vi">' + ico(ETATS[genre], 20, "currentColor", 1.7) +
      '</span><div style="min-width:0"><p class="vt">' + titre + '</p><p class="vx">' + texte + "</p>" +
      (lien ? '<a class="va" href="' + lien.href + '"' + (lien.attrs || "") + ">" + ico(lien.icone || "retry", 16, "currentColor", 1.7) +
        "<span>" + lien.texte + "</span></a>" : "") + "</div></div>";
  }
  // Message (connexion.js, msg) : genre ok, warn, err ou mut.
  var COUL_MSG = { warn: "var(--warn)", err: "var(--err)", mut: "var(--ink2)", ok: "var(--ok)" };
  var ICO_MSG = { warn: "clock", err: "stop", mut: "clock", ok: "check" };
  function message(genre, texte) {
    var c = COUL_MSG[genre] || COUL_MSG.mut;
    return '<div class="msg" role="' + (genre === "err" ? "alert" : "status") + '" style="display:flex;gap:10px;align-items:flex-start;padding:12px 14px;border-radius:12px;font-size:14px;line-height:1.45;border:1px solid color-mix(in srgb,' +
      c + " 45%,transparent);background:color-mix(in srgb," + c + ' 10%,transparent);color:var(--ink)">' + ico(ICO_MSG[genre] || "clock", 18, c, 1.7) +
      "<span>" + esc(texte) + "</span></div>";
  }
  // Champ.
  var nChamp = 0;
  function champ(libelle, valeur, o) {
    o = o || {};
    var id = o.id || ("va-champ-" + (++nChamp));
    var aide = o.aide ? '<span class="hint" id="' + id + 'h">' + esc(o.aide) + "</span>" : "";
    var ctl;
    if (o.options) {
      ctl = '<select id="' + id + '"' + (o.nom ? ' name="' + o.nom + '"' : "") + (aide ? ' aria-describedby="' + id + 'h"' : "") + ">" +
        o.options.map(function (op) {
          return '<option value="' + esc(op[0]) + '"' + (String(op[0]) === String(valeur) ? " selected" : "") + ">" + esc(op[1]) + "</option>";
        }).join("") + "</select>";
    } else if (o.zone) {
      ctl = '<textarea id="' + id + '"' + (o.nom ? ' name="' + o.nom + '"' : "") + ' rows="' + (o.lignes || 3) + '"' +
        (o.max ? ' maxlength="' + o.max + '"' : "") + (aide ? ' aria-describedby="' + id + 'h"' : "") +
        ' style="padding:10px 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:400 14.5px Verdana,Geneva,\'DejaVu Sans\',sans-serif;width:100%;box-sizing:border-box;resize:vertical">' +
        esc(valeur) + "</textarea>";
    } else {
      ctl = '<input id="' + id + '"' + (o.nom ? ' name="' + o.nom + '"' : "") + (o.type ? ' type="' + o.type + '"' : "") +
        (o.max ? ' maxlength="' + o.max + '"' : "") + (o.min !== undefined ? ' min="' + o.min + '"' : "") +
        (o.maxv !== undefined ? ' max="' + o.maxv + '"' : "") + (o.pas ? ' step="' + o.pas + '"' : "") +
        (o.auto ? ' autocomplete="' + o.auto + '"' : ' autocomplete="off"') + (aide ? ' aria-describedby="' + id + 'h"' : "") +
        ' value="' + esc(valeur === null || valeur === undefined ? "" : valeur) + '">';
    }
    return '<div class="fd ' + (o.bad ? "bad" : "") + '"><label for="' + id + '">' + esc(libelle) + "</label>" + ctl + aide + "</div>";
  }

  // ---- nombres et dates (espace ordinaire entre les milliers, virgule en
  // français et point en anglais)
  function nb(v, lg, dec) {
    if (typeof v !== "number" || !isFinite(v)) { return "—"; }
    var d = dec === undefined ? 0 : dec;
    var s = String(Number(v.toFixed(d)));
    if (/e/.test(s)) { s = v.toFixed(d); }
    var neg = s.charAt(0) === "-";
    if (neg) { s = s.slice(1); }
    var p = s.split(".");
    var ent = p[0].replace(/\B(?=(\d{3})+(?!\d))/g, " ");
    return (neg ? "-" : "") + ent + (p[1] ? (lg === "en" ? "." : ",") + p[1] : "");
  }
  // Octets en unités décimales (« 2,4 To ») : [valeur, unité].
  var UNITES = ["o", "ko", "Mo", "Go", "To", "Po"];
  function octets(n, lg) {
    if (typeof n !== "number" || !isFinite(n)) { return ["—", ""]; }
    var i = 0;
    while (n >= 1000 && i < UNITES.length - 1) { n /= 1000; i++; }
    return [nb(n, lg, n < 10 && i > 0 ? 1 : 0), UNITES[i]];
  }
  var MOIS = {
    fr: ["janv.", "févr.", "mars", "avr.", "mai", "juin", "juil.", "août", "sept.", "oct.", "nov.", "déc."],
    en: ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]
  };
  function date(v) { var d = v instanceof Date ? v : new Date(v); return isNaN(d.getTime()) ? null : d; }
  function hm(d) { return String(d.getHours()).padStart(2, "0") + ":" + String(d.getMinutes()).padStart(2, "0"); }
  function jourCourt(d, lg) {
    var s = lg === "en" ? MOIS.en[d.getMonth()] + " " + d.getDate() : d.getDate() + " " + MOIS.fr[d.getMonth()];
    return d.getFullYear() !== new Date().getFullYear() ? s + " " + d.getFullYear() : s;
  }
  function ecartJours(d) {
    var a = new Date(d.getFullYear(), d.getMonth(), d.getDate()), n = new Date();
    var b = new Date(n.getFullYear(), n.getMonth(), n.getDate());
    return Math.round((b - a) / 86400000);
  }
  // « Dernier » d'une liste : l'heure dans les deux dernières heures, puis « aujourd'hui », « hier »,
  // puis la date.
  function quand(v, lg) {
    var d = date(v);
    if (!d) { return "—"; }
    var j = ecartJours(d);
    if (j === 0 && Date.now() - d.getTime() < 2 * 3600000) { return hm(d); }
    if (j === 0) { return lg === "en" ? "today" : "aujourd’hui"; }
    if (j === 1) { return lg === "en" ? "yesterday" : "hier"; }
    return jourCourt(d, lg);
  }
  // Jour et heure d'un événement : « Aujourd’hui 09:12 », « Hier 14:10 », « 4 déc. 14:10 ».
  function jourHeure(v, lg) {
    var d = date(v);
    if (!d) { return "—"; }
    var j = ecartJours(d);
    var jour = j === 0 ? (lg === "en" ? "Today" : "Aujourd’hui") : j === 1 ? (lg === "en" ? "Yesterday" : "Hier") : jourCourt(d, lg);
    return jour + " " + hm(d);
  }

  // ---- lecture : une erreur du hub (autre que « hub muet », traité par la coquille) devient
  // {erreur} pour que le bloc concerné dise « donnée inconnue ».
  function lire(api, chemin) {
    return api(chemin).catch(function (e) {
      if (e instanceof Vigie.Muet) { throw e; }
      return { erreur: e.message || String(e), statut: e.statut || 0 };
    });
  }
  // Refus du hub pour ce compte (403) : la donnée existe, mais elle est réservée à un autre rôle ;
  // le bloc le dit au lieu de « donnée inconnue ».
  function refuse(x) { return !!x && typeof x === "object" && x.statut === 403; }
  var RESERVE = {
    fr: { t: "Réservé", x: "Le hub réserve cette donnée aux opérateurs et aux administrateurs : votre compte ne peut pas la lire." },
    en: { t: "Restricted", x: "The hub keeps this data for operators and administrators: your account cannot read it." }
  };
  // État d'une donnée illisible : « Réservé » si le hub l'a refusée à ce compte, sinon « Donnée
  // inconnue » avec son texte et « Réessayer ».
  function etatIllisible(x, lg, titre, texte, lien) {
    if (refuse(x)) { var r = RESERVE[lg === "en" ? "en" : "fr"]; return etat("inconnu", r.t, r.x); }
    return etat("inconnu", titre, texte, lien);
  }
  function enErreur(x) { return !x || (typeof x === "object" && !Array.isArray(x) && Object.prototype.hasOwnProperty.call(x, "erreur")); }

  // « Réessayer » des états inconnus : relit le hub sans recharger la page.
  function reessayer(main, outils) {
    main.querySelectorAll("a.va[data-reessayer]").forEach(function (a) {
      a.addEventListener("click", function (ev) { ev.preventDefault(); outils.rafraichir(); });
    });
  }
  function telephone() { return window.matchMedia("(max-width: 639px)").matches; }
  var suivisLargeur = false;
  function suivreLargeur(outils) {
    if (suivisLargeur) { return; }
    suivisLargeur = true;
    window.matchMedia("(max-width: 639px)").addEventListener("change", function () { outils.rendre(); });
  }

  // ---- dialogue (base-qvnt-prevenir.html : .voile > .dlg), posé hors des pages réécrites par la
  // coquille, dans un .app à lui pour suivre le thème choisi.
  var ouvert = null;
  function fermer() {
    if (!ouvert) { return; }
    var o = ouvert;
    ouvert = null;
    document.removeEventListener("keydown", o.echap, true);
    o.hote.remove();
    if (o.retour && document.contains(o.retour)) { o.retour.focus(); }
  }
  // corps : balisage sous le titre ; pied : balisage des boutons ; brancher(dlg) : événements.
  function dialogue(titre, corps, pied, brancher) {
    fermer();
    var vis = document.querySelector("[data-lang]:not([hidden]) > .app");
    var hote = document.createElement("div");
    hote.className = "app" + (vis ? " " + Array.prototype.filter.call(vis.classList, function (c) { return c !== "app"; }).join(" ") : "");
    hote.setAttribute("lang", document.documentElement.lang === "en" ? "en" : "fr");
    hote.setAttribute("style", "min-height:0;background:transparent");
    hote.innerHTML = '<div class="voile"><div class="dlg" role="dialog" aria-modal="true" aria-labelledby="va-dlg-t"><h2 id="va-dlg-t">' + titre +
      "</h2>" + corps + '<div class="pied">' + pied + "</div></div></div>";
    document.body.appendChild(hote);
    var o = { hote: hote, retour: document.activeElement, echap: null };
    o.echap = function (ev) {
      if (ev.key === "Escape") { ev.stopPropagation(); fermer(); return; }
      if (ev.key === "Tab") {
        var f = hote.querySelectorAll("button:not([disabled]),input,select,textarea,a[href],summary");
        if (!f.length) { return; }
        var premier = f[0], dernier = f[f.length - 1];
        if (ev.shiftKey && document.activeElement === premier) { ev.preventDefault(); dernier.focus(); }
        else if (!ev.shiftKey && document.activeElement === dernier) { ev.preventDefault(); premier.focus(); }
      }
    };
    document.addEventListener("keydown", o.echap, true);
    ouvert = o;
    hote.querySelector(".voile").addEventListener("click", function (ev) { if (ev.target === ev.currentTarget) { fermer(); } });
    var dlg = hote.querySelector(".dlg");
    if (brancher) { brancher(dlg); }
    var f = dlg.querySelector("input,select,textarea,button");
    if (f) { f.focus(); }
    return dlg;
  }
  // Fichier à télécharger, fait dans la page (lien temporaire vers un objet « blob: »).
  function telecharger(nom, type, texte) {
    var url = URL.createObjectURL(new Blob([texte], { type: type }));
    var a = document.createElement("a");
    a.href = url; a.download = nom;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(function () { URL.revokeObjectURL(url); }, 10000);
  }

  return {
    MONO: MONO, BTN_GHOST: BTN_GHOST, BTN_SOLID: BTN_SOLID, ico: ico, esc: esc, bouton: bouton, entetePage: entetePage,
    teteCarte: teteCarte, carte: carte, cv: cv, note: note, para: para, pastilles: pastilles, barres: barres, chiffre: chiffre,
    ligneTel: ligneTel, constat: constat, tableau: tableau, etat: etat, message: message, champ: champ, nb: nb, octets: octets,
    date: date, hm: hm, jourCourt: jourCourt, quand: quand, jourHeure: jourHeure, lire: lire, enErreur: enErreur,
    refuse: refuse, etatIllisible: etatIllisible,
    reessayer: reessayer, telephone: telephone, suivreLargeur: suivreLargeur,
    dialogue: dialogue, fermer: fermer, telecharger: telecharger
  };
})();
