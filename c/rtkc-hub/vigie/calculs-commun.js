// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Calculs GNSS : éléments communs aux pages « Sources SSR »
// (ssr.html) et « Ginan, SSR régional » (ginan.html). Composants (balisage exact) : onglets de la
// page, pastille d'état, rangée de chiffres, ligne « clé : valeur », constat, choix à cocher, mot
// d'état ; et les règles de lecture des réponses du hub (GET /api/v1/ssr, GET /api/v1/ppp).
// Aucune donnée ici : chaque page remplit ces composants avec les réponses du hub. Mode démonstration :
// marquage « fictif » et désactivation des commandes de la partie fictive d'une page.
/* global Vigie, VR */
var VC = (function () {
  "use strict";
  var esc = Vigie.esc;
  var MONO = VR.MONO;
  var MP_RE = /^[A-Za-z0-9_.-]{1,100}$/;
  var STOP = '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>';

  // Écarts d'une source observatrice (observerVerdict et observerDays) : seuils sur
  // le RMS après alignement (radial 5 cm, tangentiel, normal et horloge 10 cm) ; un jour UTC compte s'il
  // a au moins 6 h de relevés (un par minute) et 90 % de minutes sous les seuils ; conseil : mêler
  // après 3 jours d'affilée.
  var SEUILS = [0.05, 0.10, 0.10, 0.10];
  var JOUR_MIN = 360, JOUR_OK = 0.9, JOURS_MELER = 3;

  var TXT = {
    fr: {
      onglets: ["Sources SSR", "Ginan, SSR régional", "PPP des bases", "Contrôle par les voisines"], ongletsAria: "Parties des calculs GNSS",
      il: function (t) { return "il y a " + t; }, jamais: "jamais", recommande: "Recommandé",
      fxBouton: "Ne s’applique pas aux calculs fictifs du mode démonstration."
    },
    en: {
      onglets: ["SSR sources", "Ginan, regional SSR", "Base PPP", "Check by neighbours"], ongletsAria: "Parts of GNSS processing",
      il: function (t) { return t + " ago"; }, jamais: "never", recommande: "Recommended",
      fxBouton: "Does not apply to the demo mode's made-up computations."
    }
  };

  // Onglets de la page. « PPP des bases » et « Contrôle par les voisines » n'ont
  // pas de page propre : ils mènent aux panneaux ajoutés de ginan.html (PPP des bases, et ses réglages du
  // contrôle par les voisines).
  function onglets(lg, actif) {
    return VR.rang2(lg, ["ssr.html", "ginan.html", "positions.html"][actif]);
  }
  function verdict(type, titre, note) {
    return '<div class="ver ' + type + '" role="' + (type === "err" ? "alert" : "status") + '">' +
      VR.ico(type === "ok" ? VR.I.coche : type === "mut" ? VR.I.horloge : type === "err" ? STOP : VR.I.alerte, {taille:26}) +
      "<p><b>" + titre + "</b><span>" + note + "</span></p></div>";
  }
  // Pastille d'état : ok, warn, err, mut.
  function pastille(sorte, texte) {
    var col = sorte === "mut" ? "ink2" : sorte;
    var txt = sorte === "ok" ? "var(--okt)" : sorte === "warn" ? "var(--warnt)" : sorte === "err" ? "var(--errt)" : "var(--ink2)";
    var ic = sorte === "ok" ? VR.I.coche : sorte === "warn" ? VR.I.alerte : sorte === "err" ? STOP : VR.I.horloge;
    return '<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid color-mix(in srgb,var(--' + col +
      ') 33%,transparent);background:color-mix(in srgb,var(--' + col + ") 10%,transparent);color:" + txt + ';font-size:12.500px;font-weight:600;white-space:nowrap">' +
      VR.ico(ic, { taille: 14, trait: "2", couleur: "var(--" + col + ")" }) + texte + "</span>";
  }
  // Rangée de chiffres : [[clé, valeur]].
  function chiffres(items) {
    return '<div style="display:flex;gap:14px 28px;flex-wrap:wrap">' + items.map(function (x) {
      return '<span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:12px;color:var(--mut)">' + x[0] + '</span><span style="' + MONO +
        ';font-size:14.5px;color:var(--ink)">' + x[1] + "</span></span>";
    }).join("") + "</div>";
  }
  // Ligne « clé : valeur ».
  function kv(k, v) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid var(--line)"><span style="font-size:13px;color:var(--mut);overflow-wrap:break-word;min-width:min-content">' +
      k + '</span><span style="' + MONO + ';font-size:13.500px;color:var(--ink);text-align:right">' + v + "</span></div>";
  }
  // Constat : ok, warn, err.
  function constat(sorte, titre, texte) {
    var ic = sorte === "ok" ? VR.I.coche : sorte === "warn" ? VR.I.alerte : STOP;
    return '<div class="chk"><span style="color:var(--' + sorte + 't);display:flex;padding-top:1px">' + VR.ico(ic, { taille: 20, trait: "1.9", couleur: "var(--" + sorte + ")" }) +
      '</span><div style="flex:1;min-width:0"><div style="font-size:14.5px;font-weight:600">' + titre + '</div><div style="font-size:13.5px;color:var(--ink2);line-height:1.5">' +
      texte + "</div></div></div>";
  }
  // Choix à cocher, valeur dans data-valeur.
  function option(nom, valeur, titre, texte, conseille, on, lg, desactive) {
    var rond = '<span aria-hidden="true" style="width:20px;height:20px;border-radius:50%;flex:none;border:2px solid var(--' + (on ? "ink" : "line") +
      ');display:flex;align-items:center;justify-content:center;margin-top:1px">' + (on ? '<span style="width:10px;height:10px;border-radius:50%;background:var(--ink)"></span>' : "") + "</span>";
    var badge = conseille ? '<span style="display:inline-flex;align-items:center;gap:5px;padding:2px 9px 2px 6px;border-radius:999px;font-size:11.5px;font-weight:600;color:var(--okt);border:1px solid color-mix(in srgb,var(--ok) 40%,transparent);background:color-mix(in srgb,var(--ok) 10%,transparent)">' +
      VR.ico(VR.I.coche, { taille: 12, trait: "2.4", couleur: "var(--ok)" }) + TXT[lg].recommande + "</span>" : "";
    return '<label style="display:flex;gap:12px;padding:12px 14px;border-radius:12px;cursor:pointer;border:1px solid var(--' + (on ? "ink2" : "line") + ");background:" + (on ? "var(--p2)" : "transparent") +
      '"><input type="radio" name="' + nom + '" value="' + valeur + '"' + (on ? " checked" : "") + (desactive ? " disabled" : "") + ' style="position:absolute;opacity:0;width:1px;height:1px">' + rond +
      '<span style="flex:1;min-width:0;display:flex;flex-direction:column;gap:3px"><span style="display:flex;align-items:center;gap:8px;flex-wrap:wrap;font-size:14.5px;font-weight:600;color:var(--ink)">' +
      titre + badge + '</span><span style="font-size:13px;line-height:1.5;color:var(--ink2)">' + texte + "</span></span></label>";
  }
  // Paragraphe gris sous un panneau.
  function note(texte, o) {
    o = o || {};
    return '<p style="margin:' + (o.marge || "10px 0 0") + ";font-size:" + (o.taille || "13px") + ";" + (o.ligne ? "line-height:" + o.ligne + ";" : "") + "color:var(--" + (o.couleur || "mut") + ')">' + texte + "</p>";
  }

  // ---- formats
  function cm(m, lg) { return typeof m === "number" && isFinite(m) ? VR.nombre(m * 100, lg, 1) : "—"; }
  function secondes(iso) { var d = iso ? new Date(iso) : null; return d && !isNaN(d.getTime()) ? Math.max(0, Math.round((Date.now() - d.getTime()) / 1000)) : null; }
  // « il y a 6 s », « il y a 3 min », « il y a 2 h », « il y a 4 j ».
  function ilya(iso, lg) {
    var s = secondes(iso);
    if (s === null) { return TXT[lg].jamais; }
    var t = s < 60 ? s + " s" : s < 3600 ? Math.floor(s / 60) + " min" : s < 86400 ? Math.floor(s / 3600) + " h" : Math.floor(s / 86400) + (lg === "en" ? " d" : " j");
    return TXT[lg].il(t);
  }
  // « 6 déc. » ; « Dec 6 » (jour UTC « AAAA-MM-JJ »).
  function jour(j, lg) {
    var d = new Date(String(j).slice(0, 10) + "T12:00:00Z");
    if (isNaN(d.getTime())) { return esc(j); }
    if (lg === "en") { return d.toLocaleDateString("en-GB", { month: "short", timeZone: "UTC" }).slice(0, 3) + " " + d.getUTCDate(); }
    return d.getUTCDate() + " " + d.toLocaleDateString("fr-FR", { month: "short", timeZone: "UTC" });
  }

  // ---- règles
  function role(me) { return me && me.role; }
  function operateur(me) { var r = role(me); return r === "admin" || r === "operator"; }
  // Jours relevés d'une source (GET /ssr : sources[].daily, du plus récent au plus ancien).
  function jourBon(d) { return Number(d.samples) >= JOUR_MIN && Number(d.ok_samples) / Number(d.samples) >= JOUR_OK; }
  function affilee(daily) {
    var days = Array.isArray(daily) ? daily : [], n = 0;
    for (var i = 0; i < days.length; i++) {
      if (jourBon(days[i])) { n++; continue; }
      // Le jour en cours ne casse pas la série tant qu'il n'a pas assez de relevés.
      if (i === 0 && Number(days[i].samples) < JOUR_MIN) { continue; }
      break;
    }
    return n;
  }
  function aujourdhui() { return new Date().toISOString().slice(0, 10); }
  // Source Ginan (déclarée par le hub sous le nom « ginan », genre SSR).
  function sourceGinan(ssr) {
    var l = ssr && Array.isArray(ssr.sources) ? ssr.sources : [];
    return l.find(function (x) { return x.name === "ginan" && x.kind === "ssr"; }) || null;
  }
  // Mode des orbites de départ de Ginan : null → sortie combinée, "" → éphémérides seules, sinon un flux.
  function modeOrbites(cfg) {
    var v = cfg ? cfg.ginan_orbit_mountpoint : null;
    return v === null || v === undefined ? "combined" : v === "" ? "none" : "mp";
  }

  // ---- mode démonstration (GET /api/v1/demo/ssr, /api/v1/demo/ginan : calculs fictifs du hub)
  // Réponse d'une route fictive : vraie si le mode se montre (sinon {"active": false}, ou null).
  function lireDemo(api,nom) {
    return VR.lire(api,"/api/v1/demo/"+nom).catch(function(e) {
      if (e instanceof Vigie.Muet) { return null; }
      throw e;
    });
  }
  function avisLecture(lg) {
    return '<p class="avis" data-demo-illisible role="alert">' +
      (lg==="en" ? "Demo status unavailable. Showing hub data." : "État de la démonstration indisponible. Données du hub affichées.") + "</p>";
  }
  function demoActif(x) { return !!(x && x.active === true && x.demo === true); }
  // Partie fictive d'une page : chaque titre de panneau marqué « fictif », chaque bouton, case et
  // champ désactivé (rien ne peut agir sur un objet fictif, ni sur le vrai SSR ou le vrai Ginan).
  function fictif(html, lg) {
    var tag = Vigie.fictif(lg), titre = esc(TXT[lg].fxBouton);
    return html.replace(/<\/h2>/g, tag + "</h2>")
      .replace(/<button type="button"(?![^>]*\bdisabled\b)/g, '<button type="button" disabled aria-disabled="true" data-fictif-bouton title="' + titre + '"')
      .replace(/cursor:pointer;/g, "cursor:not-allowed;opacity:.5;")
      .replace(/<input(?![^>]*\bdisabled\b)/g, "<input disabled").replace(/<select(?![^>]*\bdisabled\b)/g, "<select disabled");
  }
  // Carte « … fictif (mode démonstration) » en tête de page, bordure pointillée.
  function avisFictif(lg, titre, pastilleTxt, texte, apres) {
    return '<section class="p c12" data-calculs="fictif" style="border-style:dashed">' + VR.tete("courbe", titre + Vigie.fictif(lg), pastille("ok", pastilleTxt)) +
      '<p style="margin:0;font-size:14px;line-height:1.55;color:var(--ink2);max-width:90ch">' + texte + "</p>" + (apres || "") + "</section>";
  }

  // Lecture tolérante : null si la route ne répond pas (404, droits), l'erreur « hub muet » remonte.
  function lire(api, chemin) { return VR.lire(api, chemin); }

  var STOP = '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>';
  var IC = { stop: STOP, vide: '<circle cx="12" cy="12" r="9" stroke-dasharray="3 3.500"/>',
    sat: '<path d="m9.500 9.500 5 5M8 5 5 8l4 4 3-3zM16 12l-3 3 4 4 3-3z"/><path d="M4 15a6 6 0 0 0 5 5M4 19v1h1"/>',
    vois: '<circle cx="5" cy="18" r="2.300"/><circle cx="19" cy="18" r="2.300"/><circle cx="12" cy="5" r="2.300"/><path d="M6.200 16 10.800 7M17.800 16 13.200 7M7.300 18h9.400"/>',
    ssr: '<circle cx="12" cy="12" r="3.500"/><path d="M12 3.500V6M12 18v2.500M3.500 12H6M18 12h2.500M6 6l1.800 1.800M16.200 16.200 18 18M18 6l-1.800 1.800M7.800 16.200 6 18"/>',
    copie: '<rect x="9" y="9" width="11" height="11" rx="2"/><path d="M15 9V6a2 2 0 0 0-2-2H6a2 2 0 0 0-2 2v7a2 2 0 0 0 2 2h3"/>' };
  function inter(id, on, t, o) { o = o || {}; return '<input type="checkbox" role="switch" class="interrupteur" id="' + id + '" data-sw="' + id + '"' + (on ? " checked" : "") + (o.gris ? " disabled" : "") + ' aria-label="' + VR.esc(t) + '">'; }
  function sw(id, on, nom, T, o) { return '<label class="sw"><b>' + (on ? T("Allumé", "On") : T("Éteint", "Off")) + "</b>" + inter(id, on, nom, o) + "</label>"; }
  function dem(T, d, o, k, dit) {
    return '<dl class="dem ' + k + '"><div><dt>' + T("Demandé", "Requested") + "</dt><dd>" + d + '</dd></div><span class="fli">' + VR.ico(VR.I.fleche, { taille: 20, trait: "2" }) + '</span><div class="ob"><dt>' + T("Observé", "Observed") + "</dt><dd>" + o + "</dd>" + (dit ? "<dd class=dit>" + dit + "</dd>" : "") + "</div></dl>";
  }

  function chiffre(x,lg) { return Number.isFinite(x) ? VR.nombre(x,lg) : lg === "en" ? "unknown" : "inconnu"; }
  var demande = null;
  function confirmer(bt,lg,texte,action) {
    if (demande) { return Promise.resolve(false); }
    var en = lg === "en", parent = bt.closest("li,.moy,.p") || bt.parentNode;
    return new Promise(function (resolve) {
      var zone = document.createElement("div");
      zone.innerHTML = conf(action,texte,'<button type="button" class="garder secondaire">' + (en ? "Keep" : "Garder") +
        '</button><button type="button" class="danger">' + VR.esc(action) + '</button>');
      var boite = zone.firstElementChild;
      boite.classList.add("conf");
      function fin(ok) {
        if (demande !== boite) { return; }
        demande = null;
        surveiller.disconnect();
        boite.remove();
        if (!ok) { bt.focus(); }
        resolve(ok && bt.isConnected);
      }
      var surveiller = new MutationObserver(function () { if (!bt.isConnected) { fin(false); } });
      demande = boite;
      parent.appendChild(boite);
      surveiller.observe(document.body,{subtree:true,childList:true});
      boite.querySelector(".garder").onclick = function () { fin(false); };
      boite.querySelector(".danger").onclick = function () { fin(true); };
      boite.onkeydown = function (e) { if (e.key === "Escape") { e.preventDefault(); fin(false); } };
      boite.querySelector(".garder").focus();
    });
  }
  var ouverts = Object.create(null);
  if (typeof document !== "undefined" && document.addEventListener) {
    document.addEventListener("toggle", function (e) {
      var k = e.target.getAttribute && e.target.getAttribute("data-pli");
      if (k) { ouverts[k] = e.target.open; }
    }, true);
  }
  function pli(id,titre,note,corps) {
    var ouvert = ouverts[id] ?? (location.hash === "#" + id);
    return '<details class="plus" id="' + id + '" data-pli="' + id + '"' + (ouvert ? ' open' : '') + '><summary><div>' +
      VR.esc(titre) + (note ? '<span>' + VR.esc(note) + '</span>' : '') + '</div></summary><div class="pc">' + corps + '</div></details>';
  }
  function champ(id, libelle, valeur, o) {
    o = typeof o === "string" ? {attrs:o} : o || {};
    return '<div class="fd"><label for="' + id + '">' + libelle + '</label><input id="' + id + '" value="' + Vigie.esc(valeur === null || valeur === undefined ? "" : valeur) + '"' + (o.attrs || "") + ">" +
      (o.aide ? '<span class="hint">' + o.aide + "</span>" : "") + "</div>";
  }
  function rg(icone,titre,texte,action) {
    return '<div class="rg"><span class="ri n">' + VR.ico(icone) + '</span><div><b>' + VR.esc(titre) +
      '</b><p class="nt">' + VR.esc(texte) + '</p></div>' + action + '</div>';
  }
  function acts(html) { return '<div class="act">' + html + '</div>'; }
  function conf(titre,texte,actions) {
    return '<section role="alertdialog" aria-label="' + VR.esc(titre) + '" class="ap"><h3>' + VR.esc(titre) +
      '</h3><p>' + VR.esc(texte) + '</p>' + acts(actions) + '</section>';
  }
  return {
    chiffre:chiffre, confirmer:confirmer, IC:IC, inter:inter, sw:sw, dem:dem, pli:pli, champ:champ, rg:rg, acts:acts, conf:conf,
    TXT: TXT, MP_RE: MP_RE, SEUILS: SEUILS, JOUR_MIN: JOUR_MIN, JOURS_MELER: JOURS_MELER,
    onglets: onglets, verdict: verdict, pastille: pastille, chiffres: chiffres, kv: kv, constat: constat, option: option, note: note,
    cm: cm, secondes: secondes, ilya: ilya, jour: jour, operateur: operateur, jourBon: jourBon, affilee: affilee, aujourdhui: aujourdhui,
    sourceGinan: sourceGinan, modeOrbites: modeOrbites, lire: lire, lireDemo:lireDemo, avisLecture:avisLecture, demoActif: demoActif, fictif: fictif, avisFictif: avisFictif
  };
})();
