// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : projection des cartes (Mercator, la même que les fonds de carte en ligne)
// et fond de carte OpenFreeMap sous les cartes en SVG (Bases › Liste et carte, Accueil, Rovers › Carte,
// Réseau › VBS). Réglage de l'administrateur, allumé d'origine (Système › Données) :
//   GET /api/v1/fond-carte/settings      réglage (le hub C seulement ; 404 ailleurs : rien ne change)
//   GET /vendor/maplibre/…               MapLibre GL JS 6.23.0 (BSD-3-Clause), servi par le hub
//   GET /carte-fond/…                    style, tuiles, polices et pictogrammes, par le cache du hub
// Le navigateur ne contacte que le hub : c'est le hub qui va chercher les morceaux de carte chez
// OpenFreeMap. La carte de la page reste la même (repères, regroupements, couleurs d'état, clics,
// zoom de la coquille) ; le fond est une carte MapLibre posée dessous, sans interaction, recalée sur
// le cadre vu du SVG à chaque zoom et chaque rendu. Sans réglage, sans WebGL ou si MapLibre manque,
// la page garde le fond qu'elle dessine elle-même.
/* global Vigie */
var VigieFond = (function () {
  "use strict";
  var MAPLIBRE_VERSION = "6.23.0";
  var etat = { lu: false, actif: false, echec: false, raison: "", ml: null, styles: {}, cartes: [] };

  // ---- projection de Mercator (celle des tuiles : x proportionnel à la longitude, y = ln tan(π/4 + φ/2))
  var LAT_MAX = 85.05;
  function M(lat) { var f = Math.max(-LAT_MAX, Math.min(LAT_MAX, lat)) * Math.PI / 180; return Math.log(Math.tan(Math.PI / 4 + f / 2)); }
  function invM(m) { return (2 * Math.atan(Math.exp(m)) - Math.PI / 2) * 180 / Math.PI; }
  // Cadre [ouest, sud, est, nord] dessiné sur W unités de large. rmax : hauteur au plus rmax × W (le cadre
  // s'élargit alors en longitude) ; rmin : hauteur au moins rmin × W (le cadre grandit en latitude).
  function projection(b, W, rmin, rmax) {
    var w = b[0], s = Math.max(-LAT_MAX, b[1]), e = b[2], n = Math.min(LAT_MAX, b[3]);
    if (!(e > w)) { e = w + 1; }
    if (!(n > s)) { n = s + 1; }
    var R = W / ((e - w) * Math.PI / 180), H = R * (M(n) - M(s));
    if (rmax && H > W * rmax) {
      R = W * rmax / (M(n) - M(s));
      var dl = W / (R * Math.PI / 180), ml = (w + e) / 2;
      w = ml - dl / 2; e = ml + dl / 2; H = W * rmax;
    }
    if (rmin && H < W * rmin) {
      var dm = W * rmin / R, mm = (M(n) + M(s)) / 2;
      n = invM(mm + dm / 2); s = invM(mm - dm / 2); H = W * rmin;
    }
    var m0 = M(n), kx = R * Math.PI / 180;
    return {
      W: W, H: Math.round(H), R: R, b: [w, s, e, n],
      X: function (lon) { return (lon - w) * kx; },
      Y: function (lat) { return (m0 - M(lat)) * R; },
      lon: function (x) { return w + x / kx; },
      lat: function (y) { return invM(m0 - y / R); },
      // Attribut du SVG : ce qu'il faut pour recaler le fond (longitude du bord gauche, y de Mercator du
      // bord haut, unités du dessin par radian).
      geo: ' data-geo="' + w.toFixed(6) + "," + m0.toFixed(9) + "," + R.toFixed(6) + '"'
    };
  }

  // ---- réglage, bibliothèque et style (une fois par visite)
  function theme(el) { var a = el && el.closest ? el.closest(".app") : null; return a && a.classList.contains("light") ? "liberty" : "dark"; }
  // Adresses du style relatives au hub (« /carte-fond/… ») rendues absolues pour MapLibre ; le TileJSON
  // est lu ici et ses tuiles mises dans la source (MapLibre ne le relit pas).
  function absolu(u) { return typeof u === "string" && u.charAt(0) === "/" ? location.origin + u : u; }
  function lireJson(u) {
    return fetch(u, { credentials: "same-origin" }).then(function (r) { if (!r.ok) { throw new Error("HTTP " + r.status + " " + u); } return r.json(); });
  }
  // Couleurs du thème sombre : le style « dark » d'OpenFreeMap est presque noir sur noir. Terre, mer, forêts,
  // routes et noms reçoivent ici des couleurs distinctes, dans les tons de Vigie. Une couche absente du
  // style (changement chez le fournisseur) est laissée comme elle est.
  var SOMBRE = [
    [/^background$/, { "background-color": "#2a3442" }],
    [/^water$/, { "fill-color": "#17405f" }],
    [/^waterway$/, { "line-color": "#2b6088" }],
    [/^landcover_(ice_shelf|glacier)$/, { "fill-color": "#55657a" }],
    [/^landuse_residential$/, { "fill-color": "#364253", "fill-opacity": 0.8 }],
    [/^(landcover_wood|landuse_park)$/, { "fill-color": "#29493c" }],
    [/^building$/, { "fill-color": "#3b485a", "fill-outline-color": "#4a596e" }],
    [/^(aeroway-area|road_area_pier)$/, { "fill-color": "#364253" }],
    [/^(aeroway-taxiway|aeroway-runway|aeroway-runway-casing|road_pier)$/, { "line-color": "#5b6a80" }],
    [/^(highway_path|highway_minor)$/, { "line-color": "#53627a" }],
    [/^highway_(major|motorway)_casing$/, { "line-color": "#1d2633" }],
    [/^highway_major_(inner|subtle)$/, { "line-color": "#7587a1" }],
    [/^highway_motorway_(inner|subtle)$/, { "line-color": "#8f7c58" }],
    [/^railway(_transit|_minor)?$/, { "line-color": "#66758b" }],
    [/^railway(_transit|_minor)?_dashline$/, { "line-color": "#2a3442" }],
    [/^boundary_state$/, { "line-color": "#7c8ba3" }],
    [/^boundary_country/, { "line-color": "#b9c5d6" }],
    [/^water_name$/, { "text-color": "#a9cdea", "text-halo-color": "#12304a" }],
    [/^highway_name_/, { "text-color": "#cbd5e3", "text-halo-color": "#1a222e" }],
    [/^place_(country|city)/, { "text-color": "#ffffff", "text-halo-color": "#1a222e", "text-halo-width": 1.6, "text-halo-blur": 0 }],
    [/^place_/, { "text-color": "#d3dce8", "text-halo-color": "#1a222e", "text-halo-width": 1.4, "text-halo-blur": 0 }]
  ];
  function eclaircir(s) {
    (s.layers || []).forEach(function (c) {
      var r = SOMBRE.filter(function (x) { return x[0].test(c.id); })[0];
      if (r) { c.paint = Object.assign({}, c.paint, r[1]); }
    });
  }
  // Noms des lieux en français dans la page française : le style demande le nom anglais (« name_en »), les
  // tuiles portent aussi « name:fr ». Sans nom français, l'ordre du fournisseur reste.
  function enFrancais(v) {
    if (!Array.isArray(v)) { return v; }
    // Pays au nom écrit aussi dans une autre écriture (« Russia / Россия ») : le nom français d'abord.
    if (v[0] === "case" && JSON.stringify(v[1]) === '["has","name:nonlatin"]') { return ["coalesce", ["get", "name:fr"], v]; }
    if (v[0] === "coalesce" && JSON.stringify(v[1]) === '["get","name_en"]') { return ["coalesce", ["get", "name:fr"]].concat(v.slice(1)); }
    return v.map(enFrancais);
  }
  // Un style par thème et par langue (« dark fr », « liberty en »…).
  function voulu(el) { return theme(el) + (document.documentElement.lang === "en" ? " en" : " fr"); }
  function style(nom) {
    if (etat.styles[nom]) { return etat.styles[nom]; }
    var fond = nom.split(" ")[0];
    etat.styles[nom] = lireJson("/carte-fond/styles/" + fond).then(function (s) {
      if (fond === "dark") { eclaircir(s); }
      if (/ fr$/.test(nom)) { (s.layers || []).forEach(function (c) { if (c.layout && c.layout["text-field"]) { c.layout["text-field"] = enFrancais(c.layout["text-field"]); } }); }
      var attente = [];
      if (typeof s.sprite === "string") { s.sprite = absolu(s.sprite); }
      if (typeof s.glyphs === "string") { s.glyphs = absolu(s.glyphs); }
      Object.keys(s.sources || {}).forEach(function (k) {
        var src = s.sources[k];
        if (Array.isArray(src.tiles)) { src.tiles = src.tiles.map(absolu); }
        if (typeof src.url === "string") {
          var u = src.url;
          delete src.url;
          attente.push(lireJson(u).then(function (tj) {
            src.tiles = (tj.tiles || []).map(absolu);
            if (typeof tj.minzoom === "number") { src.minzoom = tj.minzoom; }
            if (typeof tj.maxzoom === "number") { src.maxzoom = tj.maxzoom; }
          }));
        }
        delete src.attribution;
      });
      return Promise.all(attente).then(function () { return s; });
    });
    etat.styles[nom].catch(function () { delete etat.styles[nom]; });
    return etat.styles[nom];
  }
  function webgl() {
    try { var c = document.createElement("canvas"); return !!(c.getContext("webgl2") || c.getContext("webgl")); } catch (e) { return false; }
  }
  // Fond allumé mais impossible à montrer : la raison est écrite sous la carte, pas seulement dans la
  // console du navigateur ; la page garde le fond qu'elle dessine elle-même.
  function echouer(e) {
    etat.echec = true; etat.actif = false;
    etat.raison = e === "webgl" ? "webgl" : String(e && e.message ? e.message : e);
    if (Vigie.rendre && document.querySelector("[data-lang]:not([hidden]) main")) { Vigie.rendre(); }
    direEchec();
  }
  function direEchec() {
    if (!etat.echec) { return; }
    var en = document.documentElement.lang === "en";
    var texte = etat.raison === "webgl"
      ? (en ? "Background map on, but this browser cannot draw it (WebGL is off or missing)." : "Fond de carte allumé, mais ce navigateur ne peut pas le dessiner (WebGL coupé ou absent).")
      : (en ? "Background map on, but the hub could not supply it: " : "Fond de carte allumé, mais le hub n’a pas pu le fournir : ") + etat.raison;
    document.querySelectorAll("[data-zoom-cadre]").forEach(function (cadre) {
      var suivant = cadre.nextElementSibling;
      if (!cadre.querySelector("svg[data-geo]")) { return; }
      if (!suivant || !suivant.hasAttribute("data-fond-echec")) {
        suivant = document.createElement("p");
        suivant.setAttribute("data-fond-echec", "");
        suivant.setAttribute("role", "status");
        suivant.style.cssText = "margin:8px 0 0;font-size:13px;line-height:1.5;color:var(--warnt)";
        cadre.insertAdjacentElement("afterend", suivant);
      }
      if (suivant.textContent !== texte) { suivant.textContent = texte; }
    });
  }
  function demarrer() {
    fetch("/api/v1/fond-carte/settings", { credentials: "same-origin", cache: "no-store", headers: { accept: "application/json" } })
      .then(function (r) { return r.ok ? r.json() : null; })
      .then(function (j) {
        etat.lu = true;
        if (!j || j.enabled !== true) { return null; }
        if (!webgl()) { echouer("webgl"); return null; }
        var css = document.createElement("link");
        css.rel = "stylesheet"; css.href = "/vendor/maplibre/maplibre-gl.css?v=" + MAPLIBRE_VERSION;
        document.head.appendChild(css);
        return Promise.all([import("/vendor/maplibre/maplibre-gl.mjs?v=" + MAPLIBRE_VERSION), style(voulu(document.querySelector("[data-lang]:not([hidden]) > .app")))]).then(function (r) {
          etat.ml = r[0];
          etat.actif = true;
          // Le premier rendu utilisera le fond si les données arrivent après le style.
          // Inutile de dessiner une page vide pendant le chargement du compte.
          if (Vigie.rendre && document.querySelector("[data-lang]:not([hidden]) main")) { Vigie.rendre(); }
          caler();
        });
      })
      .catch(function (e) {
        console.error("Vigie : fond de carte OpenFreeMap indisponible, la carte garde son fond :", e && e.message ? e.message : e);
        echouer(e);
      });
  }

  // ---- cartes MapLibre sous les SVG ([data-fond-reel], premier enfant d'un [data-zoom-cadre])
  var ATTRIBUTION = "© OpenFreeMap · © OpenMapTiles · Données © contributeurs OpenStreetMap";
  var ATTRIBUTION_EN = "© OpenFreeMap · © OpenMapTiles · Data © OpenStreetMap contributors";
  function creer(div) {
    var nom = voulu(div);
    div.vigieTheme = nom;
    div.vigieCarte = "attente";
    style(nom).then(function (s) {
      if (!div.isConnected) { return; }
      var carte;
      try {
        carte = new etat.ml.Map({ container: div, style: s, interactive: false, attributionControl: false, fadeDuration: 0, renderWorldCopies: false,
          minZoom: -2, maxZoom: 22, center: [0, 0], zoom: 0, trackResize: false });
      } catch (e) {
        console.error("Vigie : fond de carte impossible (WebGL ?) :", e && e.message ? e.message : e);
        echouer("webgl");
        return;
      }
      div.vigieCarte = carte;
      etat.cartes.push(div);
      var a = document.createElement("span");
      a.setAttribute("data-fond-attribution", "");
      a.textContent = document.documentElement.lang === "en" ? ATTRIBUTION_EN : ATTRIBUTION;
      a.style.cssText = "position:absolute;right:6px;bottom:6px;z-index:2;max-width:calc(100% - 12px);padding:2px 7px;border-radius:6px;font:500 13px Verdana,Geneva,'DejaVu Sans',sans-serif;" +
        "color:var(--ink2);background:color-mix(in srgb,var(--p) 80%,transparent);white-space:nowrap;overflow:hidden;text-overflow:ellipsis;pointer-events:none";
      div.appendChild(a);
      carte.on("load", function () { div.setAttribute("data-fond-pret", ""); });
      caler1(div);
    }, function (e) {
      console.error("Vigie : style du fond de carte illisible :", e && e.message ? e.message : e);
      echouer(e);
    });
  }
  // Recale la carte d'un cadre sur la partie vue du SVG : même centre, même échelle.
  function caler1(div) {
    var carte = div.vigieCarte, cadre = div.parentNode, svg = cadre && cadre.querySelector("svg[data-geo]");
    if (!carte || carte === "attente" || !svg) { return; }
    var g = (svg.getAttribute("data-geo") || "").split(",").map(Number), v = (svg.getAttribute("viewBox") || "").split(/[\s,]+/).map(Number);
    var r = svg.getBoundingClientRect(), rc = cadre.getBoundingClientRect();
    if (g.length !== 3 || v.length !== 4 || !r.width || !r.height || !(g[2] > 0)) { return; }
    var l = Math.round(r.left - rc.left), t = Math.round(r.top - rc.top), w = Math.round(r.width), h = Math.round(r.height);
    if (div.vigieTaille !== [l, t, w, h].join(",")) {
      div.vigieTaille = [l, t, w, h].join(",");
      div.style.left = l + "px"; div.style.top = t + "px"; div.style.width = w + "px"; div.style.height = h + "px";
      carte.resize();
    }
    var s = r.width / v[2], kx = g[2] * Math.PI / 180;
    var zoom = Math.log2(kx * s * 360 / 512);
    var lon = g[0] + (v[0] + v[2] / 2) / kx, lat = invM(g[1] - (v[1] + v[3] / 2) / g[2]);
    carte.jumpTo({ center: [lon, lat], zoom: zoom });
    var nom = voulu(div);
    if (nom !== div.vigieTheme) {
      div.vigieTheme = nom;
      style(nom).then(function (st) { carte.setStyle(st); });
    }
  }
  function caler() {
    if (!etat.actif) { return; }
    etat.cartes = etat.cartes.filter(function (d) {
      if (d.isConnected) { return true; }
      if (d.vigieCarte && d.vigieCarte.remove) { d.vigieCarte.remove(); }
      return false;
    });
    document.querySelectorAll("[data-fond-reel]").forEach(function (div) {
      if (!div.vigieCarte) { creer(div); } else { caler1(div); }
    });
  }
  document.addEventListener("vigie:rendu", function () { caler(); direEchec(); });
  document.addEventListener("vigie:zoom", function (ev) {
    var cadre = ev.target && ev.target.closest ? ev.target.closest("[data-zoom-cadre]") : null, div = cadre && cadre.querySelector(":scope > [data-fond-reel]");
    if (div && div.vigieCarte) { caler1(div); }
  });
  window.addEventListener("resize", function () { setTimeout(caler, 50); });

  // ---- morceaux de balisage pour les pages
  // Le fond est-il posé ? (réglage allumé, MapLibre et le style chargés, WebGL présent.)
  function actif() { return etat.actif && !etat.echec; }
  // Place du fond, premier enfant du cadre [data-zoom-cadre] (gardée telle quelle par les rendus).
  function place() {
    return actif() ? '<div data-fond-reel aria-hidden="true" style="position:absolute;left:0;top:0;width:100%;height:100%;border-radius:10px;overflow:hidden;pointer-events:none"></div>' : "";
  }
  // Style du SVG posé sur le fond (au-dessus de lui, fond transparent).
  function surFond() { return actif() ? "position:relative;" : ""; }
  // Zoom (facteur de la coquille) à partir duquel les noms des bases sont écrits : quand la partie vue
  // couvre au plus `deg` degrés de longitude (8 par défaut, une grande région) ; la coquille n'écrit
  // ensuite que les noms qui ne chevauchent rien.
  function zoomNoms(P, deg) { var l = P.b[2] - P.b[0]; return Math.max(1, l / (deg || 8)); }

  demarrer();
  return { projection: projection, actif: actif, place: place, surFond: surFond, zoomNoms: zoomNoms, mercator: M, mercatorInverse: invM, version: MAPLIBRE_VERSION,
    lu: function () { return etat.lu; } };
})();
