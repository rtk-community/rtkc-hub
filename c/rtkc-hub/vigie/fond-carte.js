// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : projection des cartes (Mercator, la même que les fonds de carte en ligne)
// et fond de carte OpenFreeMap sous les cartes en SVG (Bases › Liste et carte, Accueil, Rovers › Carte,
// Réseau › VBS). Réglage de l'administrateur, éteint par défaut (Système › Données) :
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
  var etat = { lu: false, actif: false, echec: false, ml: null, styles: {}, cartes: [] };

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
  function style(nom) {
    if (etat.styles[nom]) { return etat.styles[nom]; }
    etat.styles[nom] = lireJson("/carte-fond/styles/" + nom).then(function (s) {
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
  function demarrer() {
    fetch("/api/v1/fond-carte/settings", { credentials: "same-origin", cache: "no-store", headers: { accept: "application/json" } })
      .then(function (r) { return r.ok ? r.json() : null; })
      .then(function (j) {
        etat.lu = true;
        if (!j || j.enabled !== true || !webgl()) { return null; }
        var css = document.createElement("link");
        css.rel = "stylesheet"; css.href = "/vendor/maplibre/maplibre-gl.css?v=" + MAPLIBRE_VERSION;
        document.head.appendChild(css);
        return Promise.all([import("/vendor/maplibre/maplibre-gl.mjs?v=" + MAPLIBRE_VERSION), style(theme(document.querySelector(".app:not(:empty)")))]).then(function (r) {
          etat.ml = r[0];
          etat.actif = true;
          if (Vigie.rendre) { Vigie.rendre(); }
          caler();
        });
      })
      .catch(function (e) {
        etat.echec = true; etat.actif = false;
        console.error("Vigie : fond de carte OpenFreeMap indisponible, la carte garde son fond :", e && e.message ? e.message : e);
      });
  }

  // ---- cartes MapLibre sous les SVG ([data-fond-reel], premier enfant d'un [data-zoom-cadre])
  var ATTRIBUTION = "© OpenFreeMap · © OpenMapTiles · Données © contributeurs OpenStreetMap";
  var ATTRIBUTION_EN = "© OpenFreeMap · © OpenMapTiles · Data © OpenStreetMap contributors";
  function creer(div) {
    var nom = theme(div);
    div.vigieTheme = nom;
    div.vigieCarte = "attente";
    style(nom).then(function (s) {
      if (!div.isConnected) { return; }
      var carte;
      try {
        carte = new etat.ml.Map({ container: div, style: s, interactive: false, attributionControl: false, fadeDuration: 0, renderWorldCopies: false,
          minZoom: -2, maxZoom: 22, center: [0, 0], zoom: 0, trackResize: false });
      } catch (e) {
        etat.echec = true; etat.actif = false;
        console.error("Vigie : fond de carte impossible (WebGL ?) :", e && e.message ? e.message : e);
        if (Vigie.rendre) { Vigie.rendre(); }
        return;
      }
      div.vigieCarte = carte;
      etat.cartes.push(div);
      var a = document.createElement("span");
      a.setAttribute("data-fond-attribution", "");
      a.textContent = document.documentElement.lang === "en" ? ATTRIBUTION_EN : ATTRIBUTION;
      a.style.cssText = "position:absolute;right:6px;bottom:6px;z-index:2;max-width:calc(100% - 12px);padding:2px 7px;border-radius:6px;font:500 13px 'IBM Plex Sans',sans-serif;" +
        "color:var(--ink2);background:color-mix(in srgb,var(--p) 80%,transparent);white-space:nowrap;overflow:hidden;text-overflow:ellipsis;pointer-events:none";
      div.appendChild(a);
      carte.on("load", function () { div.setAttribute("data-fond-pret", ""); });
      caler1(div);
    }, function (e) {
      etat.echec = true; etat.actif = false;
      console.error("Vigie : style du fond de carte illisible :", e && e.message ? e.message : e);
      if (Vigie.rendre) { Vigie.rendre(); }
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
    var nom = theme(div);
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
  document.addEventListener("vigie:rendu", caler);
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
