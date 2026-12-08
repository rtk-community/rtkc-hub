// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Rovers › Carte. Carte en SVG fait main, sans
// bibliothèque ni tuile ni adresse extérieure : contours du monde et des régions servis par le hub
// lui-même (/geo/…). Positions telles que le hub les donne (arrondies à 0,001°, une centaine de
// mètres) ; rien n'est gardé par la page. Données du hub :
//   GET /api/v1/rovers           sessions en cours et leur position arrondie
//   GET /api/v1/rovers/motion    milieu, type deviné, vitesse, cap, altitude (réglage éteint par défaut)
//   GET /api/v1/rovers/map       bases (et rovers) en GeoJSON
// Vue « rovers/carte » (sans Leaflet ni tuiles OpenStreetMap) : bases et rovers sur
// la carte, infobulle de chaque point (ici : <title> du symbole), relecture toutes les 30 s.
(function () {
  "use strict";
  var L = VR.L, esc = VR.esc, f1 = VR.f1;
  var st = { zone: null, chemins: [], sous: [], mil: { terre: true, mer: true, air: true }, types: null, alt: ["-50", "3000"], vit: ["0", "300"], col: 0, ordreTypes: [], ordreMil: ["terre", "mer", "air"] };

  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e }; });
  }
  function nombre(s) { var v = parseFloat(String(s).replace(",", ".").replace(/\s/g, "")); return isFinite(v) ? v : null; }

  function charger(api) {
    return Promise.all([lire(api, "/api/v1/rovers"), lire(api, "/api/v1/rovers/motion"), lire(api, "/api/v1/rovers/map")]).then(function (r) {
      var liste = Array.isArray(r[0]) ? r[0] : null;
      var pts = (liste || []).filter(function (s) { return typeof s.lat === "number" && typeof s.lon === "number"; }).map(function (s) { return [s.lat, s.lon]; });
      return VR.chargerZones(pts).then(function () {
        var fc = r[2] && Array.isArray(r[2].features) ? r[2].features : [];
        var bases = fc.filter(function (f) { return f && f.properties && f.properties.kind === "base" && f.geometry && Array.isArray(f.geometry.coordinates); }).map(function (f) {
          return { lon: Number(f.geometry.coordinates[0]), lat: Number(f.geometry.coordinates[1]), p: f.properties };
        }).filter(function (b) { return isFinite(b.lat) && isFinite(b.lon); });
        return { liste: liste, refuse: VR.refuse(r[0] && r[0].erreur), mouv: r[1] && !r[1].erreur ? r[1] : null, bases: bases };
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
  function emprise(rows) {
    var p = rows.filter(function (r) { return r.pos; });
    if (!p.length) { return null; }
    var b = [Infinity, Infinity, -Infinity, -Infinity];
    p.forEach(function (r) { b[0] = Math.min(b[0], r.lon); b[1] = Math.min(b[1], r.lat); b[2] = Math.max(b[2], r.lon); b[3] = Math.max(b[3], r.lat); });
    var dx = Math.max(b[2] - b[0], 1), dy = Math.max(b[3] - b[1], 0.6), cx = (b[0] + b[2]) / 2, cy = (b[1] + b[3]) / 2;
    dx *= 1.25; dy *= 1.25;
    return [Math.max(cx - dx / 2, -180), Math.max(cy - dy / 2, -85), Math.min(cx + dx / 2, 180), Math.min(cy + dy / 2, 85)];
  }
  function projection(b, W) {
    var latm = (b[1] + b[3]) / 2, c = Math.max(Math.cos(latm * Math.PI / 180), 0.2);
    var lon0 = b[0], lon1 = b[2], lat0 = b[3], lat1 = b[1];
    var kx = W / (lon1 - lon0), ky = kx / c, H = (lat0 - lat1) * ky;
    if (H > W * 1.1) { var nl = (lat0 - lat1) / c / 1.1, m = (lon0 + lon1) / 2; lon0 = m - nl / 2; lon1 = m + nl / 2; kx = W / (lon1 - lon0); ky = kx / c; H = (lat0 - lat1) * ky; }
    if (H < W * 0.5) { var nh = W * 0.5 / ky, mm = (lat0 + lat1) / 2; lat0 = mm + nh / 2; lat1 = mm - nh / 2; H = W * 0.5; }
    return { W: W, H: Math.round(H), b: [lon0, lat1, lon1, lat0], X: function (lon) { return (lon - lon0) * kx; }, Y: function (lat) { return (lat0 - lat) * ky; } };
  }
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
  function carte(rows, bases, b, D, lg, regions) {
    var W = D ? 1000 : 600, k = D ? 1 : 1.5, P = projection(b, W), H = P.H;
    var o = ['<svg role="img" aria-label="' + L(lg, "Carte des rovers par type et par milieu, terre, mer et air ; positions arrondies par le hub", "Map of rovers by type and setting, land, sea and air; positions rounded by the hub") +
      '" viewBox="0 0 ' + W + " " + H + '" style="width:100%;height:auto;display:block">', '<rect width="' + W + '" height="' + H + '" rx="10" fill="color-mix(in srgb,var(--B) 8%,transparent)"/>'];
    var m = VR.geo.monde;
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
        if (d) { o.push('<path d="' + d + '" fill="none" stroke-opacity=".3" stroke-width="hub" style="stroke:var(--ink2)"/>'); }
      });
    }
    bases.forEach(function (x) {
      if (x.lon < P.b[0] || x.lon > P.b[2] || x.lat < P.b[1] || x.lat > P.b[3]) { return; }
      var p = x.p, t = esc(p.mountpoint || "") + (p.state ? " · " + esc(p.state) : "") + (typeof p.score === "number" ? L(lg, " · score ", " · score ") + Math.round(p.score) : "");
      o.push('<circle cx="' + f1(P.X(x.lon)) + '" cy="' + f1(P.Y(x.lat)) + '" r="' + f1(2.6 * k) + '" fill="none" stroke-opacity=".7" stroke-width="1.1" style="stroke:var(--ink2)"><title>' + L(lg, "Base ", "Base ") + t + "</title></circle>");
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
        (typeof r.s.distance_km === "number" ? " · " + VR.nb(r.s.distance_km, lg, 1) + " km" : "");
      o.push(g.replace(/\/>$/, "><title>" + t + "</title></" + (g.match(/^<(\w+)/) || ["", "path"])[1] + ">"));
    });
    o.push("</svg>");
    return o.join("");
  }
  function checklist(items) {
    return items.map(function (x) {
      return '<label style="display:flex;align-items:center;gap:10px;min-height:40px;font-size:14px;cursor:pointer"><input type="checkbox"' + (x[3] ? " checked" : "") + ' style="width:18px;height:18px;accent-color:var(--ink)">' +
        x[0] + '<span style="flex:1">' + x[1] + '</span><span style="font-family:\'IBM Plex Mono\',ui-monospace,monospace;font-size:13px;color:var(--mut)">' + x[2] + "</span></label>";
    }).join("");
  }
  var TITRE = 'style="font-size:13px;font-weight:600;color:var(--ink2);margin:14px 0 ';

  function contenu(lg, d) {
    var D = VR.bureau(), mouvOn = !!(d.mouv && d.mouv.enabled);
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
    if (!tous.length) { corpsMap = VR.videVide(L(lg, "Chaque rover connecté", "Each connected rover"), L(lg, "dès que le premier rover se connectera", "as soon as the first rover connects"), lg); }
    else if (!b) { corpsMap = VR.vide("vide", L(lg, "Aucune position", "No position"), L(lg, "Les rovers connectés n’envoient pas encore leur position (GGA).", "Connected rovers do not send their position (GGA) yet."), null, lg); }
    else {
      var reg = st.zone[1] && VR.geo.pays[st.zone[1]] ? VR.geo.pays[st.zone[1]] : null;
      corpsMap = carte(vus, d.bases, b, D, lg, reg) + VR.legende(VR.typesPresents(tous), lg) +
        VR.note(mouvOn ? L(lg, "Les traits pointillés montrent le cap de l’aviation. Les cercles creux sont les bases. Survolez un symbole pour le voir en détail.", "Dotted lines show the heading of aircraft. Hollow circles are bases. Hover a symbol for details.")
          : L(lg, "Type et milieu inconnus : le réglage « Deviner le type des rovers » est coupé (Système › Données). Les cercles creux sont les bases.", "Type and setting unknown: the “Guess the rover type” setting is off (System › Data). Hollow circles are bases."));
    }
    var mp = VR.card("pin", L(lg, "Rovers · ", "Rovers · ") + (st.zone[2] ? lieu : st.zone[1] ? lieu + L(lg, " et ses côtes", " and its coasts") : st.zone[0] ? lieu : L(lg, "monde", "world")), tous.length ? meta : "", corpsMap, "c8");
    // Afficher : comptes de tous les rovers connectés (les cases choisissent ce que
    // la carte montre de la zone).
    var cm = VR.compte(tous, function (r) { return r.milieu; });
    var types = VR.typesPresents(tous), ct = VR.compte(tous, function (r) { return r.kind; });
    st.ordreTypes = types.map(function (t) { return t[0]; });
    var side = '<div ' + TITRE.replace("margin:14px 0 ", "margin-bottom:4px") + '">' + L(lg, "Milieu", "Setting") + "</div>" +
      checklist(st.ordreMil.map(function (m) { return ['<span aria-hidden="true" style="width:12px;height:12px;border-radius:3px;background:' + VR.MILIEU[m][2] + '"></span>', L(lg, VR.MILIEU[m][0], VR.MILIEU[m][1]), VR.nb(cm[m] || 0, lg), st.mil[m] !== false]; })) +
      "<div " + TITRE + '4px">' + L(lg, "Type", "Type") + "</div>" +
      (types.length ? checklist(types.map(function (t) { return [VR.gicon(t[0], t[2]), esc(VR.libelle(t[0], t[1], lg)), VR.nb(ct[t[0]] || 0, lg), st.types[t[0]] !== false]; })) : '<p style="margin:0;font-size:13px;color:var(--mut)">—</p>') +
      "<div " + TITRE + '8px">' + L(lg, "Altitude", "Altitude") + "</div>" + VR.rng("calt", L(lg, "Altitude", "Altitude"), -50, 3000, st.alt[0], st.alt[1], "m", lg) +
      "<div " + TITRE + '8px">' + L(lg, "Vitesse", "Speed") + "</div>" + VR.rng("cvit", L(lg, "Vitesse", "Speed"), 0, 300, st.vit[0], st.vit[1], "km/h", lg) +
      "<div " + TITRE + '8px">' + L(lg, "Couleur", "Colour") + "</div>" + VR.sel("ccol", L(lg, "Couleur des symboles", "Symbol colour"),
        [L(lg, "Selon le milieu", "By setting"), L(lg, "Selon la solution (fixé, flottant…)", "By solution (fix, float…)"), L(lg, "Selon l’altitude", "By altitude")], st.col) +
      (st.col === 2 ? VR.note(L(lg, "Vert : moins de 200 m ; orange : 200 à 1 000 m ; rouge : plus de 1 000 m ; gris : inconnue.", "Green: under 200 m; orange: 200 to 1,000 m; red: over 1,000 m; grey: unknown.")) : "") +
      (st.col === 1 ? VR.note(L(lg, "Vert : fixé ; orange : flottant ou DGNSS ; rouge : autonome ; gris : sans GGA.", "Green: fixed; orange: float or DGNSS; red: standalone; grey: no GGA.")) : "");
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
    return head + zoneHtml + '<div class="g">' + mp + cside + cpz + "</div>" + VR.ajouts(cplus);
  }

  function brancher(main, d, o) {
    VR.surFermeture(o.rendre);
    var nav = main.querySelector("nav[aria-label]");
    if (nav) { nav.querySelectorAll("a").forEach(function (a, i) { a.addEventListener("click", function (ev) { ev.preventDefault(); st.zone = st.chemins[i].slice(); o.rendre(); }); }); }
    var zs = main.querySelector("#zone-sous");
    if (zs) { zs.addEventListener("change", function () { var z = st.sous[zs.selectedIndex - 1]; if (!z) { return; } st.zone = z[0]; VR.chargerZones([]).then(function () { o.rendre(); }); }); }
    var cases = main.querySelectorAll('section.c4 input[type="checkbox"]');
    cases.forEach(function (c, i) {
      c.addEventListener("change", function () {
        if (i < 3) { st.mil[st.ordreMil[i]] = c.checked; } else { st.types[st.ordreTypes[i - 3]] = c.checked; }
        o.rendre();
      });
    });
    [["calta", "alt", 0], ["caltb", "alt", 1], ["cvita", "vit", 0], ["cvitb", "vit", 1]].forEach(function (x) {
      var el = main.querySelector("#" + x[0]);
      if (!el) { return; }
      el.addEventListener("input", function () { st[x[1]][x[2]] = el.value; });
      el.addEventListener("change", function () { st[x[1]][x[2]] = el.value; o.rendre(); });
    });
    var col = main.querySelector("#ccol");
    if (col) { col.addEventListener("change", function () { st.col = col.selectedIndex; o.rendre(); }); }
  }

  Vigie.page({
    onglet: "rovers.html", sous: "rovers-carte.html", titre: { fr: "Carte des rovers", en: "Rover map" }, intervalle: 30000,
    charger: VR.dernierSeul(charger), contenu: function (lg, d) { return contenu(lg, d); }, brancher: brancher
  });
})();
