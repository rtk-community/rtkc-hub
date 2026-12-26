// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Rovers › Carte. Carte en SVG fait main, sans
// bibliothèque ni tuile ni adresse extérieure : contours du monde et des régions servis par le hub
// lui-même (/geo/…). Positions telles que le hub les donne (arrondies à 0,001°, une centaine de
// mètres) ; rien n'est gardé par la page. Données du hub :
//   GET /api/v1/rovers           sessions en cours et leur position arrondie
//   GET /api/v1/rovers/motion    milieu, type deviné, vitesse, cap, altitude (réglage éteint par défaut)
//   GET /api/v1/rovers/map?kind=base   bases en GeoJSON
// Vue « rovers/carte » (sans Leaflet ni tuiles OpenStreetMap) : bases et rovers sur
// la carte, infobulle de chaque point (ici : <title> du symbole), relecture toutes les 30 s.
(function () {
  "use strict";
  var L = VR.L, esc = VR.esc, f1 = VR.f1;
  var st = { zone: null, chemins: [], sous: [], mil: { terre: true, mer: true, air: true }, types: null, alt: ["-50", "3000"], vit: ["0", "300"], col: 0, ordreTypes: [], ordreMil: ["terre", "mer", "air"], fin: null, grand: false, P: null };

  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e }; });
  }
  function nombre(s) { var v = parseFloat(String(s).replace(",", ".").replace(/\s/g, "")); return isFinite(v) ? v : null; }
  // Les rovers sont déjà connus. Sur un ancien hub qui ignore kind=base, écarter
  // les autres points avant de les confier au dessin et au rendu partiel.
  function basesCarte(m) {
    var bases = [];
    if (m && Array.isArray(m.features)) {
      m.features.forEach(function (f) {
        var c = f && f.geometry && f.geometry.coordinates, p = f && f.properties;
        if (!p || p.kind !== "base" || !Array.isArray(c)) { return; }
        var lon = Number(c[0]), lat = Number(c[1]);
        if (isFinite(lon) && isFinite(lat)) { bases.push({ lon: lon, lat: lat, p: p }); }
      });
    }
    return bases;
  }

  // Grand réseau (GET /api/v1/rovers/browse?vue=carte, propre au hub C) : le hub regroupe les rovers par
  // mailles (plus fines dans la partie zoomée, « fin ») ; la coquille les réunit en pastilles comme sur la
  // carte des bases. Sous son seuil, ou sur un hub qui ne connaît pas la route, la page lit tout comme avant.
  function demandeGrand() {
    var p = ["vue=carte"], a0 = nombre(st.alt[0]), a1 = nombre(st.alt[1]), v0 = nombre(st.vit[0]), v1 = nombre(st.vit[1]);
    if (st.zone) { p.push("zone=" + encodeURIComponent(st.zone.join(","))); }
    var cm = st.ordreMil.filter(function (m) { return st.mil[m] === false; });
    if (cm.length) { p.push("cache_milieux=" + cm.join(",")); }
    var ct = Object.keys(st.types || {}).filter(function (k) { return st.types[k] === false; });
    if (ct.length) { p.push("cache_types=" + encodeURIComponent(ct.join(","))); }
    if (!(a0 === -50 && a1 === 3000)) { p.push("alt=" + (a0 === null ? "" : a0) + "," + (a1 === null ? "" : a1)); }
    if (!(v0 === 0 && v1 === 300)) { p.push("vit=" + (v0 === null ? "" : v0) + "," + (v1 === null ? "" : v1)); }
    if (st.fin) { p.push("fin=" + st.fin.map(function (x) { return x.toFixed(4); }).join(",")); }
    return "/api/v1/rovers/browse?" + p.join("&");
  }
  function charger(api) {
    return lire(api, demandeGrand()).then(function (g) {
      if (!g || g.erreur || g.grand !== true) { return chargerTout(api); }
      var mv = g.mouvement || {};
      // Premier passage : types inconnus cachés quand le hub devine le type (comme le chemin d'origine).
      if (!st.types) {
        st.types = mv.enabled || mv.demo ? { inconnu: false } : {};
        if ((mv.enabled || mv.demo) && (g.types || []).some(function (t) { return t[0] === "inconnu"; })) { return charger(api); }
      }
      if (!st.zone) { st.zone = (g.zone || ["", "", ""]).slice(); }
      return Promise.all([VR.chargerZones([]), VR.chargerPays(st.zone[1]), lire(api, "/api/v1/rovers/map?kind=base&max=1500")]).then(function (r) {
        var m = r[2] && !r[2].erreur ? r[2] : null;
        return { grand: g, liste: null, mouv: mv, bases: basesCarte(m), basesTrop: m && m.truncated ? m.bases_total : 0 };
      });
    });
  }
  function chargerTout(api) {
    return Promise.all([lire(api, "/api/v1/rovers"), lire(api, "/api/v1/rovers/motion"), lire(api, "/api/v1/rovers/map?kind=base")]).then(function (r) {
      var liste = Array.isArray(r[0]) ? r[0] : null;
      var pts = (liste || []).filter(function (s) { return typeof s.lat === "number" && typeof s.lon === "number"; }).map(function (s) { return [s.lat, s.lon]; });
      return VR.chargerZones(pts).then(function () {
        return { liste: liste, refuse: VR.refuse(r[0] && r[0].erreur), mouv: r[1] && !r[1].erreur ? r[1] : null, bases: basesCarte(r[2]) };
      });
    });
  }

  // ---- filtres du panneau « Afficher »
  function visible(r) {
    if (r.milieu !== "inconnu" && st.mil[r.milieu] === false) { return false; }
    if (st.types[r.kind] === false) { return false; }
    var a0 = nombre(st.alt[0]), a1 = nombre(st.alt[1]), v0 = nombre(st.vit[0]), v1 = nombre(st.vit[1]);
    if (!(a0 === -50 && a1 === 3000) && (r.alt === null || (a0 !== null && r.alt < a0) || (a1 !== null && r.alt > a1))) { return false; }
    if (!(v0 === 0 && v1 === 300) && (r.vitesse === null || (v0 !== null && r.vitesse < v0) || (v1 !== null && r.vitesse > v1))) { return false; }
    return true;
  }
  function couleur(r) {
    if (st.col === 1) { var k = VR.solution(r.q, "fr")[0]; return k === "ok" ? "var(--ok)" : k === "warn" ? "var(--warn)" : k === "err" ? "var(--err)" : "var(--ink2)"; }
    if (st.col === 2) { return r.alt === null ? "var(--ink2)" : r.alt < 200 ? "var(--G)" : r.alt < 1000 ? "var(--E)" : "var(--R)"; }
    return r.milieu;
  }

  // ---- emprise de la carte : les rovers de la zone choisie (et ceux en mer tout près)
  // Monde entier sans les pôles : vue par défaut quand aucun rover n'est placé.
  var MONDE = [-180, -58, 180, 84];
  function emprise(rows) {
    var p = rows.filter(function (r) { return r.pos; });
    if (!p.length) { return null; }
    var b = [Infinity, Infinity, -Infinity, -Infinity];
    p.forEach(function (r) { b[0] = Math.min(b[0], r.lon); b[1] = Math.min(b[1], r.lat); b[2] = Math.max(b[2], r.lon); b[3] = Math.max(b[3], r.lat); });
    var dx = Math.max(b[2] - b[0], 1), dy = Math.max(b[3] - b[1], 0.6), cx = (b[0] + b[2]) / 2, cy = (b[1] + b[3]) / 2;
    dx *= 1.25; dy *= 1.25;
    return [Math.max(cx - dx / 2, -180), Math.max(cy - dy / 2, -85), Math.min(cx + dx / 2, 180), Math.min(cy + dy / 2, 85)];
  }
  // Projection de Mercator (fond-carte.js), celle des fonds de carte en ligne : la carte peut se poser sur
  // le fond OpenFreeMap (réglage allumé). Hauteur entre 0,5 et 1,1 fois la largeur.
  // Noms des bases : écrits par la coquille (data-etiq) au zoom voulu, ou d'office sur une carte sans zoom
  // qui montre une petite zone (8° de large au plus).
  function projection(b, W) { return VigieFond.projection(b, W, 0.5, 1.1); }
  function coupe(fb, b) { return fb && !(fb[2] < b[0] || fb[0] > b[2] || fb[3] < b[1] || fb[1] > b[3]); }
  function trace(g, P) {
    var polys = g.type === "Polygon" ? [g.coordinates] : g.type === "MultiPolygon" ? g.coordinates : [];
    var d = [];
    polys.forEach(function (poly) {
      poly.forEach(function (ring) {
        var px = null, py = null, s = [];
        ring.forEach(function (c) {
          var x = P.X(c[0]), y = P.Y(c[1]);
          if (px === null || Math.abs(x - px) + Math.abs(y - py) >= 1.5) { s.push(f1(x) + " " + f1(y)); px = x; py = y; }
        });
        if (s.length >= 3) { d.push("M" + s.join("L") + "Z"); }
      });
    });
    return d.join("");
  }
  // Le lien mène à la même fiche de session que dans la liste des rovers.
  function lienSession(id, titre, symbole) {
    return /^[0-9]{1,18}$/.test(id) ? '<a href="rovers.html#' + id + '" aria-label="' + titre + '">' + symbole + "</a>" : symbole;
  }

  function carte(rows, bases, b, D, lg, regions) {
    var W = D ? 1000 : 600, k = D ? 1 : 1.5, P = projection(b, W), H = P.H, reel = VigieFond.actif();
    var o = ['<svg role="img" aria-label="' + L(lg, "Carte des rovers par type et par milieu, terre, mer et air ; positions arrondies par le hub", "Map of rovers by type and setting, land, sea and air; positions rounded by the hub") +
      '"' + P.geo + (P.b[2] - P.b[0] <= 8 ? ' data-etiq-zoom="1"' : "") + ' viewBox="0 0 ' + W + " " + H + '" style="' + VigieFond.surFond() + 'width:100%;height:auto;display:block">', '<rect width="' + W + '" height="' + H + '" rx="10" fill="' + (reel ? "none" : "color-mix(in srgb,var(--B) 8%,transparent)") + '"/>'];
    fond(o, P, regions);
    bases.forEach(function (x) {
      if (x.lon < P.b[0] || x.lon > P.b[2] || x.lat < P.b[1] || x.lat > P.b[3]) { return; }
      var p = x.p, t = esc(p.mountpoint || "") + (p.state ? " · " + esc(p.state) : "") + (p.score_etat === "muette" ? L(lg, " · muette, score sans objet", " · silent, score not applicable")
        : p.score_etat === "ancien" ? L(lg, " · score sans objet", " · score not applicable")
        : typeof p.score === "number" ? L(lg, " · score ", " · score ") + Math.round(p.score) : "") + (p.demo === true ? L(lg, " · fictif", " · demo") : "");
      o.push('<circle cx="' + f1(P.X(x.lon)) + '" cy="' + f1(P.Y(x.lat)) + '" r="' + f1(2.6 * k) + '"' + (x.p.mountpoint ? ' data-etiq="' + esc(x.p.mountpoint) + '"' : "") + ' fill="none" stroke-opacity=".7" stroke-width="1.1" style="stroke:var(--ink2)"><title>' + L(lg, "Base ", "Base ") + t + "</title></circle>");
    });

    var s = 6.4 * k;
    rows.forEach(function (r) {
      if (!r.pos) { return; }
      var x = P.X(r.lon), y = P.Y(r.lat), air = r.kind === "avion" || r.kind === "aviation", g;
      if (air && r.cap !== null) {
        var dx = Math.sin(r.cap * Math.PI / 180), dy = -Math.cos(r.cap * Math.PI / 180);
        o.push('<path d="M' + f1(x - dx * 40 * k) + " " + f1(y - dy * 40 * k) + "L" + f1(x) + " " + f1(y) + '" stroke-opacity=".6" stroke-width="' + f1(1.6 * k) + '" stroke-dasharray="3 4" style="stroke:var(--R)"/>');
      }
      g = VR.glyph(r.kind, couleur(r), x, y, air ? s * 1.7 : s, r.cap === null ? 0 : Math.round(r.cap), 1);
      var t = esc(r.nom || L(lg, "session n° ", "session no. ") + r.id) + " · " + esc(VR.libelle(r.kind, r.label, lg)) + " · " + VR.solution(r.q, lg)[1] + (r.s.served ? " · " + esc(r.s.served) : "") +
        (typeof r.s.distance_km === "number" ? " · " + VR.nb(r.s.distance_km, lg, 1) + " km" : "") + (r.demo ? L(lg, " · fictif", " · demo") : "");
      o.push(lienSession(r.id, t, g.replace(/\/>$/, "><title>" + t + "</title></" + (g.match(/^<(\w+)/) || ["", "path"])[1] + ">")));
    });
    o.push("</svg>");
    return '<div style="position:relative">' + VigieFond.place() + o.join("") + "</div>";
  }
  function checklist(items) {
    return items.map(function (x) {
      return '<label style="display:flex;align-items:center;gap:10px;min-height:40px;font-size:14px;cursor:pointer"><input type="checkbox"' + (x[3] ? " checked" : "") + ' style="width:18px;height:18px;accent-color:var(--ink)">' +
        x[0] + '<span style="flex:1">' + x[1] + '</span><span style="font-family:\'IBM Plex Mono\',ui-monospace,monospace;font-size:13px;color:var(--mut)">' + x[2] + "</span></label>";
    }).join("");
  }
  var TITRE = 'style="font-size:13px;font-weight:600;color:var(--ink2);margin:14px 0 ';

  // Les contours ne dépendent ni des positions ni des filtres. Garder uniquement
  // le dernier cadre. Les données géographiques sont chargées une fois par page.
  var contours = null;
  function fond(o, P, regions) {
    if (VigieFond.actif()) { return; }
    var m = VR.geo.monde, cadre = P.W + "|" + P.b.join(",");
    if (contours && contours.cadre === cadre && contours.monde === m && contours.regions === regions) {
      o.push(contours.html);
      return;
    }
    var debut = o.length;
    if (m) {
      m.features.forEach(function (f) {
        if (!f.geometry || !coupe(f.b, P.b)) { return; }
        var d = trace(f.geometry, P);
        if (d) { o.push('<path d="' + d + '" fill-rule="evenodd" stroke-opacity=".5" stroke-width="1.4" style="fill:var(--p);stroke:var(--ink2)"/>'); }
      });
    }
    if (regions) {
      regions.features.forEach(function (f) {
        if (!f.geometry || !coupe(f.b, P.b)) { return; }
        var d = trace(f.geometry, P);
        if (d) { o.push('<path d="' + d + '" fill="none" stroke-opacity=".3" stroke-width="1" style="stroke:var(--ink2)"/>'); }
      });
    }
    contours = { cadre: cadre, monde: m, regions: regions, html: o.slice(debut).join("") };
  }
  // ---- grand réseau : carte en mailles, comptes du hub
  function titreRover(r, lg) {
    return esc(r.nom || L(lg, "session n° ", "session no. ") + r.id) + " · " + esc(VR.libelle(r.kind, r.label, lg)) + " · " + VR.solution(r.q, lg)[1] + (r.served ? " · " + esc(r.served) : "") +
      (typeof r.dist === "number" ? " · " + VR.nb(r.dist, lg, 1) + " km" : "") + (r.demo ? L(lg, " · fictif", " · demo") : "");
  }
  // Une seule carte en mémoire, avec comparaison exacte des données du dessin.
  // Une variation des compteurs hors carte ne refait ni projection ni symboles.
  var dessin = null;
  function carteGrand(g, bases, b, D, lg, regions) {
    var cle = JSON.stringify([b, D, lg, st.zone, st.col, VigieFond.actif(), g.mailles, bases]);
    if (dessin && dessin.cle === cle && dessin.monde === VR.geo.monde && dessin.regions === regions) { return dessin.html; }
    var W = D ? 1000 : 600, k = D ? 1 : 1.5, P = projection(b, W), H = P.H;
    st.P = P;
    var o = ['<svg role="group" aria-label="' + L(lg, "Carte des rovers, regroupés en pastilles qui les comptent ; zoomer les sépare", "Map of rovers, grouped into counting dots; zooming separates them") +
      '" data-zoom="rovers|' + esc(st.zone.join(",")) + "|" + W + '" data-amas="' + k + '" data-amas-quoi="rovers" data-rv-grand' + P.geo + ' data-etiq-zoom="' + VigieFond.zoomNoms(P).toFixed(2) + '" viewBox="0 0 ' + W + " " + H +
      '" style="' + VigieFond.surFond() + 'width:100%;height:auto;display:block">',
      '<rect width="' + W + '" height="' + H + '" rx="10" fill="' + (VigieFond.actif() ? "none" : "color-mix(in srgb,var(--B) 8%,transparent)") + '"/>'];
    fond(o, P, regions);
    bases.forEach(function (x) {
      if (x.lon < P.b[0] || x.lon > P.b[2] || x.lat < P.b[1] || x.lat > P.b[3]) { return; }
      o.push('<circle cx="' + f1(P.X(x.lon)) + '" cy="' + f1(P.Y(x.lat)) + '" r="' + f1(2.6 * k) + '"' + (x.p.mountpoint ? ' data-etiq="' + esc(x.p.mountpoint) + '"' : "") + ' fill="none" stroke-opacity=".7" stroke-width="1.1" style="stroke:var(--ink2)"><title>' + L(lg, "Base ", "Base ") + esc(x.p.mountpoint || "") + "</title></circle>");
    });
    var s = 6.4 * k;
    (g.mailles || []).forEach(function (m) {
      if (m.r) {
        var r = m.r, x = P.X(r.lon), y = P.Y(r.lat), air = r.kind === "avion" || r.kind === "aviation", t = "";
        if (air && r.cap !== null) {
          var dx = Math.sin(r.cap * Math.PI / 180), dy = -Math.cos(r.cap * Math.PI / 180);
          t = '<path d="M' + f1(x - dx * 40 * k) + " " + f1(y - dy * 40 * k) + "L" + f1(x) + " " + f1(y) + '" stroke-opacity=".6" stroke-width="' + f1(1.6 * k) + '" stroke-dasharray="3 4" style="stroke:var(--R)"/>';
        }
        o.push('<g class="mk" data-amas-x="' + f1(x) + '" data-amas-y="' + f1(y) + '" data-amas-r="' + f1(air ? s * 1.2 : s * 0.8) + '" data-amas-n="1" data-amas-nom="' + esc(r.nom || String(r.id)) + '"><title>' + titreRover(r, lg) + "</title>" + t +
          lienSession(r.id, titreRover(r, lg), VR.glyph(r.kind, couleur(r), x, y, air ? s * 1.7 : s, r.cap === null ? 0 : Math.round(r.cap), 1)) + "</g>");
        return;
      }
      var cx = P.X(m[0]), cy = P.Y(m[1]), R = Vigie.rayon(m[2]) * k, nom = VR.nb(m[2], lg) + L(lg, " rovers ici : zoomer", " rovers here: zoom in");
      o.push('<g class="mk" data-cellule data-amas-x="' + f1(cx) + '" data-amas-y="' + f1(cy) + '" data-amas-r="' + f1(R) + '" data-amas-n="' + m[2] + '" role="button" tabindex="0" aria-label="' + nom + '" style="cursor:pointer">' +
        Vigie.rond(cx, cy, m[2], 0, R, k) + "</g>");
    });
    o.push("</svg>");
    dessin = { cle: cle, monde: VR.geo.monde, regions: regions,
      html: '<div data-zoom-cadre style="position:relative">' + VigieFond.place() + o.join("") + Vigie.zoomBoutons(lg) + "</div>" };
    return dessin.html;
  }
  function contenuGrand(lg, d) {
    var g = d.grand, D = VR.bureau(), mv = g.mouvement || {}, mouvOn = !!(mv.enabled || mv.demo);
    var head = VR.pageHead(L(lg, "Carte des rovers", "Rover map"),
      L(lg, "Où travaillent les rovers en ce moment, sur terre, en mer et dans les airs. La forme dit le type, la couleur dit le milieu. Positions arrondies à 100 m.",
        "Where rovers are working right now, on land, at sea and in the air. The shape tells the type, the colour tells the setting. Positions rounded to 100 m."), "");
    st.zone = (g.zone || st.zone || ["", "", ""]).slice();
    var fz = VR.filZoneGrand(st.zone, g.fil, lg);
    st.chemins = fz.chemins;
    st.sous = VR.sousGrand(st.zone, g.sous, lg);
    var nomZ = st.zone[2] || st.zone[1] ? fz.html.match(/aria-current="page"[^>]*>([^<]*)</) : null;
    var lieu = nomZ ? nomZ[1] : st.zone[0] ? esc(VR.nomCont(st.zone[0], lg)) : L(lg, "le monde", "the world");
    var meta = st.zone[0] ? VR.nb(g.proches - g.en_mer, lg) + L(lg, " en ", " in ") + lieu + " · " + VR.nb(g.en_mer, lg) + L(lg, " en mer", " at sea") : VR.nb(g.proches, lg) + L(lg, " placés", " placed") + " · " + VR.nb(g.en_mer, lg) + L(lg, " en mer", " at sea");
    var tg = VR.typesGrand(g.types), corpsMap;
    if (!g.emprise) {
      corpsMap = carte([], d.bases, MONDE, D, lg, null) + VR.note(L(lg, "Aucune position : les rovers connectés n’envoient pas encore leur position (GGA).", "No position: connected rovers do not send their position (GGA) yet."));
    } else {
      var reg = st.zone[1] && VR.geo.pays[st.zone[1]] ? VR.geo.pays[st.zone[1]] : null;
      corpsMap = carteGrand(g, d.bases, g.emprise, D, lg, reg) + VR.legende(tg.types, lg) +
        VR.note(L(lg, "Grand réseau : les rovers proches sont réunis en pastilles qui les comptent (" + VR.nb(g.visibles, lg) + " montrés). Zoomez (boutons, molette ou pincement) ou touchez une pastille : le hub les sépare jusqu’au symbole de chaque rover. ",
          "Large network: nearby rovers are grouped into dots that count them (" + VR.nb(g.visibles, lg) + " shown). Zoom in (buttons, mouse wheel or pinch) or tap a dot: the hub separates them down to each rover’s symbol. ") +
          (d.basesTrop ? L(lg, "Les " + VR.nb(d.basesTrop, lg) + " bases ne sont pas dessinées ici (voir la page Bases). ", "The " + VR.nb(d.basesTrop, lg) + " bases are not drawn here (see the Bases page). ") : L(lg, "Les cercles creux sont les bases. ", "Hollow circles are bases. ")) +
          (mouvOn ? L(lg, "Les traits pointillés montrent le cap de l’aviation.", "Dotted lines show the heading of aircraft.") : L(lg, "Type et milieu inconnus : le réglage « Deviner le type des rovers » est coupé (Système › Données).", "Type and setting unknown: the “Guess the rover type” setting is off (System › Data).")));
    }
    var mp = VR.card("pin", L(lg, "Rovers · ", "Rovers · ") + (st.zone[2] ? lieu : st.zone[1] ? lieu + L(lg, " et ses côtes", " and its coasts") : st.zone[0] ? lieu : L(lg, "monde", "world")), "", corpsMap, "c8");
    var cm = g.milieux || {}, types = tg.types, ct = tg.ct;
    st.ordreTypes = types.map(function (t) { return t[0]; });
    var side = '<div ' + TITRE.replace("margin:14px 0 ", "margin-bottom:4px") + '">' + L(lg, "Milieu", "Setting") + "</div>" +
      checklist(st.ordreMil.map(function (m) { return ['<span aria-hidden="true" style="width:12px;height:12px;border-radius:3px;background:' + VR.MILIEU[m][2] + '"></span>', L(lg, VR.MILIEU[m][0], VR.MILIEU[m][1]), VR.nb(cm[m] || 0, lg), st.mil[m] !== false]; })) +
      "<div " + TITRE + '4px">' + L(lg, "Type", "Type") + "</div>" +
      (types.length ? checklist(types.map(function (t) { return [VR.gicon(t[0], t[2]), esc(VR.libelle(t[0], t[1], lg)), VR.nb(ct[t[0]] || 0, lg), st.types[t[0]] !== false]; })) : '<p style="margin:0;font-size:13px;color:var(--mut)">' + L(lg, "Aucun rover connecté", "No rover connected") + "</p>") +
      VR.filtres(lg, "<div " + TITRE + '8px">' + L(lg, "Altitude", "Altitude") + "</div>" + VR.rng("calt", L(lg, "Altitude", "Altitude"), -50, 3000, st.alt[0], st.alt[1], "m", lg) +
      "<div " + TITRE + '8px">' + L(lg, "Vitesse", "Speed") + "</div>" + VR.rng("cvit", L(lg, "Vitesse", "Speed"), 0, 300, st.vit[0], st.vit[1], "km/h", lg) +
      "<div " + TITRE + '8px">' + L(lg, "Couleur", "Colour") + "</div>" + VR.sel("ccol", L(lg, "Couleur des symboles", "Symbol colour"),
        [L(lg, "Selon le milieu", "By setting"), L(lg, "Selon la solution (fixé, flottant…)", "By solution (fix, float…)"), L(lg, "Selon l’altitude", "By altitude")], st.col) +
      (st.col === 2 ? VR.note(L(lg, "Vert : moins de 200 m ; orange : 200 à 1 000 m ; rouge : plus de 1 000 m ; gris : inconnue.", "Green: under 200 m; orange: 200 to 1,000 m; red: over 1,000 m; grey: unknown.")) : "") +
      (st.col === 1 ? VR.note(L(lg, "Vert : fixé ; orange : flottant ou DGNSS ; rouge : autonome ; gris : sans GGA.", "Green: fixed; orange: float or DGNSS; red: standalone; grey: no GGA.")) : ""));
    var cside = VR.card("sliders", L(lg, "Afficher", "Show"), VR.newBadge(lg), side, "c4");
    // Par zone : pays comptés par le hub, mer au large, autres.
    var tri = function (l) { return l.slice().sort(function (a, c) { return c[3] - a[3] || L(lg, a[1], a[2]).localeCompare(L(lg, c[1], c[2])); }); };
    var pp = tri(g.par_pays || []), rowsB = pp.slice(0, 5).map(function (x) { return [esc(L(lg, x[1], x[2])), x[3], "var(--E)", VR.nb(x[3], lg)]; });
    var autres = pp.slice(5).reduce(function (t, x) { return t + x[3]; }, 0), placesPays = pp.reduce(function (t, x) { return t + x[3]; }, 0);
    var mer = g.total - g.sans_position - placesPays;
    if (mer) { rowsB.push([L(lg, "Mer (au large)", "Sea (offshore)"), mer, "var(--B)", VR.nb(mer, lg)]); }
    if (autres) { rowsB.push([L(lg, "Autres", "Others"), autres, "var(--E)", VR.nb(autres, lg)]); }
    var sansPos = g.sans_position;
    var cz = rowsB.length ? VR.bars(rowsB) : VR.videVide(L(lg, "Le compte par zone", "The count by zone"), L(lg, "dès qu’un rover enverra sa position", "as soon as a rover sends its position"), lg);
    cz += VR.note(L(lg, "Le fond de carte vient du hub lui-même, sans adresse extérieure. ", "The base map comes from the hub itself, with no outside address. ") +
      (sansPos ? VR.nb(sansPos, lg) + L(lg, " rover" + (sansPos > 1 ? "s" : "") + " sans position ne figure" + (sansPos > 1 ? "nt" : "") + " pas sur la carte.", " rover" + (sansPos > 1 ? "s" : "") + " without a position " + (sansPos > 1 ? "are" : "is") + " not on the map.") : ""));
    var cpz = VR.card("flux", L(lg, "Par zone", "By area"), VR.nb(g.total, lg) + L(lg, " en tout", " in all"), cz, "c12");
    var cplus = "";
    if (st.zone[1]) {
      var pr = tri(g.par_region || []), rr = pr.slice(0, 5).map(function (x) { return [x[0] ? esc(L(lg, x[1], x[2])) : L(lg, "Région inconnue", "Unknown region"), x[3], "var(--E)", VR.nb(x[3], lg)]; });
      var ar = pr.slice(5).reduce(function (t, x) { return t + x[3]; }, 0);
      if (ar) { rr.push([L(lg, "Autres", "Others"), ar, "var(--E)", VR.nb(ar, lg)]); }
      if (rr.length) { cplus += VR.card("flux", L(lg, "Par région", "By region"), VR.nb(g.zone_total, lg) + L(lg, " en tout", " in all"), VR.bars(rr), "c12"); }
    }
    var zsel = VR.zoneSelect(st.sous, lg);
    if (zsel) { cplus += VR.card("sliders", L(lg, "Aller plus loin", "Go further"), "", '<div class="fg">' + zsel + "</div>", "c12"); }
    return head + (g.total && g.emprise ? VR.bilan(meta, "ok") : "") + fz.html + '<div class="g">' + mp + cside + cpz + "</div>" + VR.ajouts(cplus);
  }

  function contenu(lg, d) {
    st.grand = !!d.grand;
    if (!d.grand || !d.grand.emprise) { dessin = null; st.P = null; st.fin = null; clearTimeout(attenteZoom); }
    if (d.grand) { return contenuGrand(lg, d); }
    // Mode démonstration : rangées fictives calculées par le hub même quand le réglage est coupé.
    var D = VR.bureau(), mouvOn = !!(d.mouv && (d.mouv.enabled || d.mouv.demo));
    if (!st.types) { st.types = mouvOn ? { inconnu: false } : {}; }
    var head = VR.pageHead(L(lg, "Carte des rovers", "Rover map"),
      L(lg, "Où travaillent les rovers en ce moment, sur terre, en mer et dans les airs. La forme dit le type, la couleur dit le milieu. Positions arrondies à 100 m.",
        "Where rovers are working right now, on land, at sea and in the air. The shape tells the type, the colour tells the setting. Positions rounded to 100 m."), "");
    if (!d.liste) {
      return head + '<div class="g">' + VR.card("pin", L(lg, "Rovers", "Rovers"), "", d.refuse ? VR.videReserve(L(lg, "Les rovers", "Rovers"), lg) : VR.videInconnu(L(lg, "La liste des rovers n’a pas pu être lue.", "The list of rovers could not be read."), lg), "c12") + "</div>";
    }
    var tous = VR.reunir(d.liste, d.mouv);
    // Première vue : le pays qui a le plus de rovers (la carte s'y cadre) ; « Monde » reste à un clic.
    if (!st.zone) {
      var nb = {}, haut = null;
      tous.forEach(function (r) { if (r.zone) { var k = r.zone.cont + "|" + r.zone.pays.id; nb[k] = (nb[k] || 0) + 1; if (!haut || nb[k] > nb[haut]) { haut = k; } } });
      st.zone = haut ? haut.split("|").concat([""]) : ["", "", ""];
    }
    var fz = VR.filZone(st.zone, tous, lg);
    st.chemins = fz.chemins;
    st.sous = VR.sousZones(st.zone, tous, lg);
    var zoneHtml = fz.html;
    var dansZ = tous.filter(function (r) { return VR.dansZone(r, st.zone); });
    var b = emprise(dansZ.length ? dansZ : tous);
    // Rovers dans l'emprise : ceux de la zone et ceux en mer (sans pays) tout près.
    var proches = b ? tous.filter(function (r) { return r.pos && (VR.dansZone(r, st.zone) || (!r.zone && r.lon >= b[0] && r.lon <= b[2] && r.lat >= b[1] && r.lat <= b[3])); }) : [];
    var vus = proches.filter(visible);
    var nomZ = st.zone[2] ? fz.html.match(/aria-current="page"[^>]*>([^<]*)</) : st.zone[1] ? fz.html.match(/aria-current="page"[^>]*>([^<]*)</) : null;
    var lieu = nomZ ? nomZ[1] : st.zone[0] ? esc(VR.nomCont(st.zone[0], lg)) : L(lg, "le monde", "the world");
    var enMer = proches.filter(function (r) { return r.milieu === "mer" || (!r.zone && r.pos); }).length, surZone = proches.length - enMer;
    var meta = st.zone[0] ? VR.nb(surZone, lg) + L(lg, " en ", " in ") + lieu + " · " + VR.nb(enMer, lg) + L(lg, " en mer", " at sea") : VR.nb(proches.length, lg) + L(lg, " placés", " placed") + " · " + VR.nb(enMer, lg) + L(lg, " en mer", " at sea");
    var corpsMap;
    // Sans rover placé, le fond du monde et les bases restent dessinés : la carte n'est jamais
    // une case vide (retour du propriétaire du 21/12/2026).
    if (!tous.length || !b) {
      corpsMap = carte([], d.bases, MONDE, D, lg, null) +
        VR.note(!tous.length ? L(lg, "Rien encore enregistré : chaque rover connecté apparaîtra ici dès que le premier rover se connectera. Les cercles creux sont les bases.", "Nothing recorded yet: each connected rover will appear here as soon as the first rover connects. Hollow circles are bases.")
          : L(lg, "Aucune position : les rovers connectés n’envoient pas encore leur position (GGA). Les cercles creux sont les bases.", "No position: connected rovers do not send their position (GGA) yet. Hollow circles are bases."));
    } else {
      var reg = st.zone[1] && VR.geo.pays[st.zone[1]] ? VR.geo.pays[st.zone[1]] : null;
      corpsMap = carte(vus, d.bases, b, D, lg, reg) + VR.legende(VR.typesPresents(tous), lg) +
        VR.note(mouvOn ? L(lg, "Les traits pointillés montrent le cap de l’aviation. Les cercles creux sont les bases. Survolez un symbole pour le voir en détail.", "Dotted lines show the heading of aircraft. Hollow circles are bases. Hover a symbol for details.")
          : L(lg, "Type et milieu inconnus : le réglage « Deviner le type des rovers » est coupé (Système › Données). Les cercles creux sont les bases.", "Type and setting unknown: the “Guess the rover type” setting is off (System › Data). Hollow circles are bases."));
    }
    var mp = VR.card("pin", L(lg, "Rovers · ", "Rovers · ") + (st.zone[2] ? lieu : st.zone[1] ? lieu + L(lg, " et ses côtes", " and its coasts") : st.zone[0] ? lieu : L(lg, "monde", "world")), "", corpsMap, "c8");
    // Afficher : comptes de tous les rovers connectés (les cases choisissent ce que
    // la carte montre de la zone).
    var cm = VR.compte(tous, function (r) { return r.milieu; });
    var types = VR.typesPresents(tous), ct = VR.compte(tous, function (r) { return r.kind; });
    st.ordreTypes = types.map(function (t) { return t[0]; });
    var side = '<div ' + TITRE.replace("margin:14px 0 ", "margin-bottom:4px") + '">' + L(lg, "Milieu", "Setting") + "</div>" +
      checklist(st.ordreMil.map(function (m) { return ['<span aria-hidden="true" style="width:12px;height:12px;border-radius:3px;background:' + VR.MILIEU[m][2] + '"></span>', L(lg, VR.MILIEU[m][0], VR.MILIEU[m][1]), VR.nb(cm[m] || 0, lg), st.mil[m] !== false]; })) +
      "<div " + TITRE + '4px">' + L(lg, "Type", "Type") + "</div>" +
      (types.length ? checklist(types.map(function (t) { return [VR.gicon(t[0], t[2]), esc(VR.libelle(t[0], t[1], lg)), VR.nb(ct[t[0]] || 0, lg), st.types[t[0]] !== false]; })) : '<p style="margin:0;font-size:13px;color:var(--mut)">' + L(lg, "Aucun rover connecté", "No rover connected") + "</p>") +
      VR.filtres(lg, "<div " + TITRE + '8px">' + L(lg, "Altitude", "Altitude") + "</div>" + VR.rng("calt", L(lg, "Altitude", "Altitude"), -50, 3000, st.alt[0], st.alt[1], "m", lg) +
      "<div " + TITRE + '8px">' + L(lg, "Vitesse", "Speed") + "</div>" + VR.rng("cvit", L(lg, "Vitesse", "Speed"), 0, 300, st.vit[0], st.vit[1], "km/h", lg) +
      "<div " + TITRE + '8px">' + L(lg, "Couleur", "Colour") + "</div>" + VR.sel("ccol", L(lg, "Couleur des symboles", "Symbol colour"),
        [L(lg, "Selon le milieu", "By setting"), L(lg, "Selon la solution (fixé, flottant…)", "By solution (fix, float…)"), L(lg, "Selon l’altitude", "By altitude")], st.col) +
      (st.col === 2 ? VR.note(L(lg, "Vert : moins de 200 m ; orange : 200 à 1 000 m ; rouge : plus de 1 000 m ; gris : inconnue.", "Green: under 200 m; orange: 200 to 1,000 m; red: over 1,000 m; grey: unknown.")) : "") +
      (st.col === 1 ? VR.note(L(lg, "Vert : fixé ; orange : flottant ou DGNSS ; rouge : autonome ; gris : sans GGA.", "Green: fixed; orange: float or DGNSS; red: standalone; grey: no GGA.")) : ""));
    var cside = VR.card("sliders", L(lg, "Afficher", "Show"), VR.newBadge(lg), side, "c4");
    // Par zone : pays de tous les rovers placés, mer au large, autres.
    var parZone = function (liste, cle, nom) {
      var groupe = {}, noms = {};
      liste.forEach(function (r) { if (!r.pos || !r.zone) { return; } var k = cle(r); noms[k] = nom(r); groupe[k] = (groupe[k] || 0) + 1; });
      var cles = Object.keys(groupe).sort(function (a, c) { return groupe[c] - groupe[a] || noms[a].localeCompare(noms[c]); });
      return { rows: cles.slice(0, 5).map(function (c) { return [esc(noms[c]), groupe[c], "var(--E)", VR.nb(groupe[c], lg)]; }), autres: cles.slice(5).reduce(function (t, c) { return t + groupe[c]; }, 0) };
    };
    var pz = parZone(tous, function (r) { return r.zone.pays.id; }, function (r) { return VR.nomLieu(r.zone.pays, lg); });
    var mer = tous.filter(function (r) { return r.pos && !r.zone; }).length, rowsB = pz.rows;
    if (mer) { rowsB.push([L(lg, "Mer (au large)", "Sea (offshore)"), mer, "var(--B)", VR.nb(mer, lg)]); }
    if (pz.autres) { rowsB.push([L(lg, "Autres", "Others"), pz.autres, "var(--E)", VR.nb(pz.autres, lg)]); }
    var sansPos = tous.filter(function (r) { return !r.pos; }).length;
    var cz = rowsB.length ? VR.bars(rowsB) : VR.videVide(L(lg, "Le compte par zone", "The count by zone"), L(lg, "dès qu’un rover enverra sa position", "as soon as a rover sends its position"), lg);
    cz += VR.note(L(lg, "Le fond de carte vient du hub lui-même, sans adresse extérieure. ", "The base map comes from the hub itself, with no outside address. ") +
      (sansPos ? VR.nb(sansPos, lg) + L(lg, " rover" + (sansPos > 1 ? "s" : "") + " sans position ne figure" + (sansPos > 1 ? "nt" : "") + " pas sur la carte.", " rover" + (sansPos > 1 ? "s" : "") + " without a position " + (sansPos > 1 ? "are" : "is") + " not on the map.") : ""));
    var cpz = VR.card("flux", L(lg, "Par zone", "By area"), VR.nb(tous.length, lg) + L(lg, " en tout", " in all"), cz, "c12");
    // Ajout, sous ses panneaux : le compte par région du pays choisi et le choix
    // d'une sous-zone.
    var cplus = "";
    if (st.zone[1]) {
      var pr = parZone(dansZ, function (r) { return r.zone.region ? r.zone.region.id : ""; }, function (r) { return r.zone.region ? VR.nomLieu(r.zone.region, lg) : L(lg, "Région inconnue", "Unknown region"); });
      if (pr.autres) { pr.rows.push([L(lg, "Autres", "Others"), pr.autres, "var(--E)", VR.nb(pr.autres, lg)]); }
      if (pr.rows.length) { cplus += VR.card("flux", L(lg, "Par région", "By region"), VR.nb(dansZ.length, lg) + L(lg, " en tout", " in all"), VR.bars(pr.rows), "c12"); }
    }
    var zsel = VR.zoneSelect(st.sous, lg);
    if (zsel) { cplus += VR.card("sliders", L(lg, "Aller plus loin", "Go further"), "", '<div class="fg">' + zsel + "</div>", "c12"); }
    return head + (tous.length && b ? VR.bilan(meta, "ok") : "") + zoneHtml + '<div class="g">' + mp + cside + cpz + "</div>" + VR.ajouts(cplus);
  }

  // Un réglage change : grand réseau, le hub relit (mailles du nouveau choix) ; sinon, nouveau rendu.
  function relire(o, zoneChangee) {
    if (!st.grand) { o.rendre(); return; }
    if (zoneChangee) { clearTimeout(attenteZoom); st.fin = null; }
    o.rafraichir();
  }
  // Zoom de la carte en mailles : la partie vue est relue plus finement (une fois le geste fini).
  var attenteZoom = 0, oZoom = null;
  document.addEventListener("vigie:zoom", function (ev) {
    var svg = ev.target;
    if (!svg || !svg.hasAttribute || !svg.hasAttribute("data-rv-grand") || !st.P || !oZoom) { return; }
    var v = ev.detail.vb, P = st.P, fin = ev.detail.plein ? null : [P.lon(v[0]), P.lat(v[1] + v[3]), P.lon(v[0] + v[2]), P.lat(v[1])];
    var proche = function (a, b) { return (!a && !b) || (a && b && Math.abs(a[0] - b[0]) + Math.abs(a[2] - b[2]) < (b[2] - b[0]) * 0.15 && Math.abs(a[1] - b[1]) + Math.abs(a[3] - b[3]) < (b[3] - b[1]) * 0.15); };
    clearTimeout(attenteZoom);
    if (proche(fin, st.fin)) { return; }
    attenteZoom = setTimeout(function () { st.fin = fin; oZoom.rafraichir(); }, 350);
  });
  // Deux écouteurs pour la page, y compris les mailles ajoutées après un zoom.
  // Au clavier, ancrer le zoom sur la pastille qui a le focus.
  function zoomCellule(ev) {
    if (ev.type === "keydown" && ev.key !== "Enter" && ev.key !== " ") { return; }
    var cellule = ev.target.closest && ev.target.closest("svg[data-rv-grand] g[data-cellule]");
    if (!cellule) { return; }
    ev.preventDefault();
    if (ev.repeat) { return; }
    var r = cellule.getBoundingClientRect();
    Vigie.zoomer(cellule.ownerSVGElement, 3, r.left + r.width / 2, r.top + r.height / 2);
  }
  document.addEventListener("click", zoomCellule);
  document.addEventListener("keydown", zoomCellule);
  function brancher(main, d, o) {
    VR.surFermeture(o.rendre);
    oZoom = o;
    var nav = main.querySelector("nav[aria-label]");
    if (nav) { nav.querySelectorAll("a").forEach(function (a, i) { a.addEventListener("click", function (ev) { ev.preventDefault(); st.zone = st.chemins[i].slice(); relire(o, true); }); }); }
    var zs = main.querySelector("#zone-sous");
    if (zs) { zs.addEventListener("change", function () { var z = st.sous[zs.selectedIndex - 1]; if (!z) { return; } st.zone = z[0]; if (st.grand) { relire(o, true); return; } VR.chargerZones([]).then(function () { o.rendre(); }); }); }
    var cases = main.querySelectorAll('section.c4 input[type="checkbox"]');
    cases.forEach(function (c, i) {
      c.addEventListener("change", function () {
        if (i < 3) { st.mil[st.ordreMil[i]] = c.checked; } else { st.types[st.ordreTypes[i - 3]] = c.checked; }
        relire(o);
      });
    });
    [["calta", "alt", 0], ["caltb", "alt", 1], ["cvita", "vit", 0], ["cvitb", "vit", 1]].forEach(function (x) {
      var el = main.querySelector("#" + x[0]);
      if (!el) { return; }
      el.addEventListener("input", function () { st[x[1]][x[2]] = el.value; });
      el.addEventListener("change", function () { st[x[1]][x[2]] = el.value; relire(o); });
    });
    var col = main.querySelector("#ccol");
    if (col) { col.addEventListener("change", function () { st.col = col.selectedIndex; o.rendre(); }); }
  }

  Vigie.page({ demo: true,
    onglet: "rovers.html", sous: "rovers-carte.html", titre: { fr: "Carte des rovers", en: "Rover map" }, intervalle: 30000, partiel: true,
    charger: VR.dernierSeul(charger), contenu: function (lg, d) { return contenu(lg, d); }, brancher: brancher
  });
})();
