// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Rovers › Connectés. Données du hub :
//   GET /api/v1/rovers                 sessions de rovers en cours (position arrondie à 0,001°)
//   GET /api/v1/rovers/motion          vitesse, cap, altitude, hauteur au-dessus du sol, milieu et
//                                      type deviné (réglage « Deviner le type des rovers », éteint
//                                      par défaut ; propre au hub C)
//   GET /api/v1/rovers/kinds/rules     règles du type deviné
//   GET /api/v1/rovers/{id}            fiche d'une session (résumé, trace de 24 h, signalements)
//   POST /api/v1/rovers/{id}/drop      couper la session (opérateur)
//   POST /api/v1/moderation/flags/{id}/ack   acquitter un signalement (opérateur)
//   GET /api/v1/rovers/export.csv      export CSV (opérateur ; réglage allumé seulement)
// Fonctions reprises (vue « rovers ») : liste, fiche d'un rover (ajout :
// faite avec le panneau, les lignes clé-valeur et le tableau), couper une
// session avec un motif, acquitter un signalement, trace de 24 h et routage du caster.
(function () {
  "use strict";
  var L = VR.L, esc = VR.esc;
  var st = { milieu: "", type: "", alt: ["-50", "3000"], vit: ["0", "300"], tri: 0, zone: ["", "", ""], sel: null, fiche: null, ficheAt: 0,
    charge: false, max: 100, debut: 0, grand: false, ordreMil: [], ordreType: [], chemins: [], sous: [], message: null, role: "" };
  var TRIS = [
    ["Vitesse, la plus rapide d’abord", "Speed, fastest first", "par vitesse", "by speed"],
    ["Altitude, la plus haute d’abord", "Altitude, highest first", "par altitude", "by altitude"],
    ["Hauteur au-dessus du sol", "Height above ground", "par hauteur", "by height"],
    ["Distance à la base", "Distance to base", "par distance", "by distance"],
    ["Solution, la moins bonne d’abord", "Solution, worst first", "par solution", "by solution"],
    ["Durée de session", "Session length", "par durée", "by duration"]
  ];
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e }; });
  }
  var nombre = VR.nombre;
  function selId() { var h = location.hash.replace(/^#/, ""); return /^\d{1,18}$/.test(h) ? h : null; }

  // Grand réseau (GET /api/v1/rovers/browse, propre au hub C) : filtres, tri et page envoyés au hub.
  // Sous son seuil, ou sur un hub qui ne connaît pas la route, la page lit tout comme avant.
  function demandeGrand() {
    var p = ["vue=liste", "connexion=true", "zone=" + encodeURIComponent(st.zone.join(",")), "tri=" + st.tri, "limit=100", "offset=" + st.debut];
    var a0 = nombre(st.alt[0]), a1 = nombre(st.alt[1]), v0 = nombre(st.vit[0]), v1 = nombre(st.vit[1]);
    if (st.milieu) { p.push("milieu=" + encodeURIComponent(st.milieu)); }
    if (st.type) { p.push("type=" + encodeURIComponent(st.type)); }
    if (!(a0 === -50 && a1 === 3000)) { p.push("alt=" + (a0 === null ? "" : a0) + "," + (a1 === null ? "" : a1)); }
    if (!(v0 === 0 && v1 === 300)) { p.push("vit=" + (v0 === null ? "" : v0) + "," + (v1 === null ? "" : v1)); }
    return "/api/v1/rovers/browse?" + p.join("&");
  }
  function charger(api) {
    return lire(api, demandeGrand()).then(function (g) {
      if (!g || g.erreur || g.grand !== true) { return chargerTout(api, g && !g.erreur ? g.connection : null); }
      return Promise.all([lire(api, "/api/v1/rovers/kinds/rules"), lire(api, "/api/v1/me")]).then(function (r) {
        st.role = r[1] && r[1].role ? r[1].role : "";
        return { grand: g, liste: null, refuse: false, mouv: g.mouvement, regles: r[0] && !r[0].erreur ? r[0] : null };
      });
    });
  }
  function chargerTout(api, connexion) {
    return Promise.all([lire(api, "/api/v1/rovers"), lire(api, "/api/v1/rovers/motion"), lire(api, "/api/v1/rovers/kinds/rules"), lire(api, "/api/v1/me")])
      .then(function (r) {
        var liste = Array.isArray(r[0]) ? r[0] : null;
        var pts = (liste || []).filter(function (s) { return typeof s.lat === "number" && typeof s.lon === "number"; }).map(function (s) { return [s.lat, s.lon]; });
        st.role = r[3] && r[3].role ? r[3].role : "";
        return (pts.length ? VR.chargerZones(pts) : Promise.resolve()).then(function () {
          return { liste: liste, connexion: connexion, refuse: VR.refuse(r[0] && r[0].erreur), mouv: r[1] && !r[1].erreur ? r[1] : null, regles: r[2] && !r[2].erreur ? r[2] : null };
        });
      });
  }

  function filtrer(rows) {
    var a0 = nombre(st.alt[0]), a1 = nombre(st.alt[1]), v0 = nombre(st.vit[0]), v1 = nombre(st.vit[1]);
    var altDefaut = a0 === -50 && a1 === 3000, vitDefaut = v0 === 0 && v1 === 300;
    return rows.filter(function (r) {
      if (!VR.dansZone(r, st.zone)) { return false; }
      if (st.milieu && r.milieu !== st.milieu) { return false; }
      if (st.type && r.kind !== st.type) { return false; }
      if (!altDefaut && (r.alt === null || (a0 !== null && r.alt < a0) || (a1 !== null && r.alt > a1))) { return false; }
      if (!vitDefaut && (r.vitesse === null || (v0 !== null && r.vitesse < v0) || (v1 !== null && r.vitesse > v1))) { return false; }
      return true;
    });
  }
  function trier(rows) {
    var k = [function (r) { return r.vitesse; }, function (r) { return r.alt; }, function (r) { return r.sol; },
      function (r) { return typeof r.s.distance_km === "number" ? -r.s.distance_km : null; }, function (r) { return r.q === null ? null : -VR.rangSolution(r.q); },
      function (r) { return r.s.duration_s; }][st.tri];
    return rows.slice().sort(function (a, b) {
      var x = k(a), y = k(b);
      if (st.tri === 4) { x = -VR.rangSolution(a.q); y = -VR.rangSolution(b.q); }
      if (x === null || x === undefined) { return y === null || y === undefined ? a.id - b.id : 1; }
      if (y === null || y === undefined) { return -1; }
      return y - x || a.id - b.id;
    });
  }
  function mediane(v) {
    v = v.filter(function (x) { return typeof x === "number" && isFinite(x); }).sort(function (a, b) { return a - b; });
    if (!v.length) { return null; }
    var m = v.length >> 1;
    return v.length % 2 ? v[m] : (v[m - 1] + v[m]) / 2;
  }
  function comment(r, lg) {
    if (r.kind === "inconnu" || !r.m) { return null; }
    return L(lg, "deviné", "guessed");
  }
  function base(r, lg) {
    var s = r.s;
    if (s.requested && s.served && s.requested !== s.served) { return esc(s.requested) + L(lg, " → repli ", " → fallback ") + esc(s.served); }
    return esc(s.served || s.requested || "—");
  }
  function km(v, lg) { return typeof v === "number" ? VR.nb(v, lg, 0) + " km" : "—"; }
  function nomRover(r, lg) {
    return r.nom ? esc(r.nom) : L(lg, "session n° ", "session no. ") + r.id;
  }
  function lienFiche(r, lg) {
    var nom = nomRover(r, lg);
    return /^\d{1,18}$/.test(r.id) ? '<a href="#' + r.id + '" aria-label="' + nom + L(lg, ' — Ouvrir la fiche', ' — Open rover details') + '">' + nom + '</a>' : nom;
  }

  // ---- nuage vitesse × hauteur au-dessus du sol
  function nuage(rows, D, lg) {
    var W = D ? 1000 : 600, H = 420, Lg = 56, B = 44, T = 16, R = 14;
    var X = function (v) { return Lg + Math.sqrt(Math.min(Math.max(v, 0), 300) / 300) * (W - Lg - R); };
    var Y = function (h) { return H - B - Math.log10(1 + Math.min(Math.max(h, 0), 1600)) / Math.log10(1601) * (H - B - T); };
    var f1 = VR.f1, fs = D ? 13 : 15;
    var o = ['<svg role="img" aria-label="' + L(lg, "Rovers selon leur vitesse et leur hauteur au-dessus du sol : chaque type forme un groupe", "Rovers by speed and height above ground: each type forms a group") +
      '" viewBox="0 0 ' + W + " " + H + '" style="width:100%;height:auto;display:block">'];
    [["au sol, lents", "on the ground, slow", 0, 20, 0, 6, "G"], ["routes", "roads", 30, 140, 0, 6, "G"], ["drones", "drones", 5, 70, 20, 160, "R"], ["aviation", "aviation", 80, 300, 150, 1600, "R"]].forEach(function (z) {
      o.push('<rect x="' + f1(X(z[2])) + '" y="' + f1(Y(z[5])) + '" width="' + f1(X(z[3]) - X(z[2])) + '" height="' + f1(Y(z[4]) - Y(z[5]) + 6) + '" rx="8" fill-opacity=".06" stroke-opacity=".35" stroke-dasharray="4 4" style="fill:var(--' + z[6] + ");stroke:var(--" + z[6] + ')"/>' +
        '<text x="' + f1(X(z[2]) + 8) + '" y="' + f1(Y(z[5]) + fs + 5) + '" font-size="' + fs + '" font-family="Verdana,Geneva,DejaVu Sans,sans-serif" style="fill:var(--ink2)">' + L(lg, z[0], z[1]) + "</text>");
    });
    [0, 5, 20, 50, 100, 200, 300].forEach(function (v) {
      o.push('<line x1="' + f1(X(v)) + '" x2="' + f1(X(v)) + '" y1="' + T + '" y2="' + (H - B) + '" stroke="var(--line)"/><text x="' + f1(X(v)) + '" y="' + (H - B + 20) + '" text-anchor="middle" font-size="' + fs + '" font-family="IBM Plex Mono" style="fill:var(--mut)">' + v + "</text>");
    });
    [0, 2, 10, 50, 200, 1000].forEach(function (h) {
      o.push('<line x1="' + Lg + '" x2="' + (W - R) + '" y1="' + f1(Y(h)) + '" y2="' + f1(Y(h)) + '" stroke="var(--line)"/><text x="' + (Lg - 8) + '" y="' + f1(Y(h) + 4) + '" text-anchor="end" font-size="' + fs + '" font-family="IBM Plex Mono" style="fill:var(--mut)">' + h + "</text>");
    });
    o.push('<text x="' + (W - R) + '" y="' + (H - 6) + '" text-anchor="end" font-size="' + fs + '" font-family="Verdana,Geneva,DejaVu Sans,sans-serif" style="fill:var(--mut)">' + L(lg, "vitesse, km/h", "speed, km/h") + "</text>" +
      '<text x="' + (Lg + 6) + '" y="' + (T + fs) + '" font-size="' + fs + '" font-family="Verdana,Geneva,DejaVu Sans,sans-serif" style="fill:var(--mut)">' + L(lg, "hauteur au-dessus du sol, m", "height above ground, m") + "</text>");
    var s = D ? 6.5 : 8.5;
    rows.forEach(function (r) {
      var air = r.kind === "avion" || r.kind === "aviation";
      o.push(VR.glyph(r.kind, r.milieu, X(r.vitesse), Y(r.sol), s * (air ? 1.5 : 1), r.cap === null ? 90 : Math.round(r.cap), 0.9));
    });
    o.push("</svg>");
    return o.join("");
  }

  // Rovers placés, avec une vitesse, dont la hauteur au-dessus du sol n'est pas connue, et pourquoi.
  var RAISONS_SOL = { dossier_absent: ["modèle de terrain ou du géoïde absent sur le hub", "terrain or geoid model missing on the hub"],
    tuile_absente: ["tuile du modèle de terrain absente", "terrain model tile missing"], tuile_illisible: ["tuile du modèle de terrain illisible", "terrain model tile unreadable"],
    point_vide: ["pas de valeur du terrain à cet endroit", "no terrain value at this place"], grille_absente: ["grille du géoïde absente", "geoid grid missing"],
    grille_illisible: ["grille du géoïde illisible", "geoid grid unreadable"], hors_grille: ["hors de la grille du géoïde", "outside the geoid grid"],
    cote_incertaine: ["près d’une côte incertaine", "near an uncertain coast"], pas_d_altitude: ["altitude non transmise", "altitude not sent"],
    pas_de_position: ["position non transmise", "position not sent"], position: ["position hors des modèles", "position outside the models"] };
  function sansSol(rows) { return rows.filter(function (r) { return r.pos && r.vitesse !== null && r.sol === null && r.m; }); }
  function raisonsSol(rows, lg) {
    var vus = {};
    rows.forEach(function (r) { var k = r.m.agl_reason || "inconnue"; vus[k] = RAISONS_SOL[k] ? L(lg, RAISONS_SOL[k][0], RAISONS_SOL[k][1]) : k; });
    return Object.keys(vus).map(function (k) { return vus[k]; }).join(", ");
  }

  // ---- fiche d'un rover (ajout : panneau, lignes clé-valeur, tableau et pastilles)
  var TROU_TRACE_MS = 5 * 60000;
  function trace(track, lg) {
    var pts = (track || []).filter(function (p) { return typeof p.lat === "number" && typeof p.lon === "number"; });
    if (!pts.length) { return VR.videVide(L(lg, "La trace du rover", "The rover track"), L(lg, "dès sa première position", "from its first position"), lg); }
    var lat0 = pts.reduce(function (a, p) { return a + p.lat; }, 0) / pts.length, kx = 111320 * Math.cos(lat0 * Math.PI / 180), ky = 110540;
    var lonMin = Math.min.apply(null, pts.map(function (p) { return p.lon; })), latMax = Math.max.apply(null, pts.map(function (p) { return p.lat; }));
    pts = pts.map(function (p) { return { mx: (p.lon - lonMin) * kx, my: (latMax - p.lat) * ky, q: p.quality, t: Date.parse(p.at) }; });
    var wx = Math.max.apply(null, pts.map(function (p) { return p.mx; })), wy = Math.max.apply(null, pts.map(function (p) { return p.my; }));
    var W = 600, H = 300, pad = 18, pw = W - 2 * pad, ph = H - 2 * pad - 16;
    var sc = Math.min(pw / Math.max(wx, 1), ph / Math.max(wy, 1), Math.min(pw, ph) / 200);
    var ox = pad + (pw - wx * sc) / 2, oy = pad + (ph - wy * sc) / 2, f1 = VR.f1;
    var col = function (q) { var k = VR.solution(q, lg)[0]; return k === "ok" ? "var(--ok)" : k === "warn" ? "var(--warn)" : k === "err" ? "var(--err)" : "var(--mut)"; };
    var o = '<svg role="img" aria-label="' + L(lg, "Trace du rover sur 24 heures, ", "Rover track over 24 hours, ") + pts.length + L(lg, " points", " points") + '" viewBox="0 0 ' + W + " " + H + '" style="width:100%;height:auto;display:block">' +
      '<rect width="' + W + '" height="' + H + '" rx="10" style="fill:var(--p2)"/>';
    for (var i = 1; i < pts.length; i++) {
      var a = pts[i - 1], b = pts[i], trou = !(b.t - a.t <= TROU_TRACE_MS);
      o += '<line x1="' + f1(ox + a.mx * sc) + '" y1="' + f1(oy + a.my * sc) + '" x2="' + f1(ox + b.mx * sc) + '" y2="' + f1(oy + b.my * sc) + '" stroke-width="2"' +
        (trou ? ' stroke-dasharray="3 4" style="stroke:var(--mut)"' : ' style="stroke:' + col(b.q) + '"') + "/>";
    }
    pts.forEach(function (p) { o += '<circle cx="' + f1(ox + p.mx * sc) + '" cy="' + f1(oy + p.my * sc) + '" r="2.5" style="fill:' + col(p.q) + '"/>'; });
    var l = pts[pts.length - 1], d0 = pts[0];
    o += '<circle cx="' + f1(ox + d0.mx * sc) + '" cy="' + f1(oy + d0.my * sc) + '" r="5" fill="none" stroke-width="2" style="stroke:var(--ink2)"/>' +
      '<circle cx="' + f1(ox + l.mx * sc) + '" cy="' + f1(oy + l.my * sc) + '" r="5.5" stroke-width="2" style="fill:' + col(l.q) + ';stroke:var(--bg)"/>';
    var cible = pw / sc / 4, mag = Math.pow(10, Math.floor(Math.log10(cible))), len = [5, 2, 1].map(function (k) { return k * mag; }).filter(function (v) { return v <= cible; })[0] || mag;
    o += '<path d="M' + pad + " " + (H - 16) + "V" + (H - 12) + "H" + f1(pad + len * sc) + "V" + (H - 16) + '" fill="none" stroke-width="1.5" style="stroke:var(--ink2)"/>' +
      '<text x="' + f1(pad + len * sc + 6) + '" y="' + (H - 11) + '" font-size="12" font-family="IBM Plex Mono" style="fill:var(--mut)">' + (len >= 1000 ? VR.nb(len / 1000, lg) + " km" : VR.nb(len, lg) + " m") + "</text>" +
      '<text x="' + (W - pad) + '" y="' + (pad + 4) + '" text-anchor="end" font-size="12" font-family="IBM Plex Mono" style="fill:var(--mut)">N ↑</text></svg>';
    return o + VR.note(L(lg, "Un point par minute, position arrondie à 0,0001° (une dizaine de mètres) ; pointillés : interruption de plus de 5 min ; cercle creux : début.",
      "One point per minute, position rounded to 0.0001° (about ten metres); dotted: gap of more than 5 min; hollow circle: start."));
  }
  var RAISONS_CHOIX = {
    base_plus_proche: ["Une base suffisamment plus proche est devenue préférable.", "A sufficiently closer base became preferable."],
    base_ecartee: ["La base précédente n’était plus admissible.", "The previous base was no longer eligible."],
    vbs: ["La distance à la base la plus proche permettait de passer au VBS.", "The distance to the nearest base allowed a switch to VBS."],
    vbs_repli: ["VBS indisponible. Le caster s’est replié sur une base.", "VBS unavailable. The caster fell back to a base."],
    vbs_sortie: ["La distance est sortie de la fenêtre du VBS.", "The distance moved outside the VBS range."]
  };
  function instantChoix(v, lg) {
    var d = VR.date(v);
    return d ? VR.jourMois(d, lg) + " · " + VR.hm(d) : "—";
  }
  function raisonChoix(c, lg) {
    if (Object.hasOwn(RAISONS_CHOIX, c.last_reason)) { return L(lg, RAISONS_CHOIX[c.last_reason][0], RAISONS_CHOIX[c.last_reason][1]); }
    if (!c.choice_time && c.served_by === "none" && !c.last_reason) {
      return L(lg, "Le caster n’a encore annoncé aucune source pour cette session.", "The caster has yet to report a source for this session.");
    }
    if (!c.last_reason && c.switches === 0 && c.choice_time) {
      if (c.served_by === "base") {
        return L(lg, "Premier choix. La base admissible la plus proche lors de la sélection.", "First selection. The nearest eligible base at the time.");
      }
      if (c.served_by === "vbs") {
        return L(lg, "Premier choix. Le caster a engagé une liaison VBS.", "First selection. The caster initiated a VBS connection.");
      }
    }
    return L(lg, "Motif non renseigné par le caster.", "The caster did not report a reason.");
  }
  function cheminVbs(montage) {
    // Le montage virtuel VBS de /net incorpore les coordonnées exactes du rover.
    return typeof montage === "string" && /^[+-]?\d+\.\d+\/[+-]?\d+\.\d+\//.test(montage);
  }
  function sourceTrace(p, virtuel, demande) {
    var mp = p.mountpoint;
    if (cheminVbs(mp)) { return { type: "vbs", montage: null }; }
    if (typeof mp !== "string" || !mp || (virtuel && mp === demande)) { return { type: "inconnue", montage: null }; }
    return { type: "base", montage: mp };
  }
  function historiqueSources(points, virtuel, demande, lg) {
    var mesures = (Array.isArray(points) ? points : []).filter(function (p) { return p && VR.date(p.at); })
      .map(function (p) { return { at: p.at, ms: +VR.date(p.at), source: sourceTrace(p, virtuel, demande) }; })
      .sort(function (a, b) { return a.ms - b.ms; });
    function memeSource(a, b) { return a.type === b.type && a.montage === b.montage; }
    var lignes = [], precedent = null, reprise = false;
    for (var i = 0; i < mesures.length;) {
      var m = mesures[i++], source = m.source;
      // Deux montages au même instant ne donnent pas un ordre de bascule utilisable.
      while (i < mesures.length && mesures[i].ms === m.ms) {
        if (!memeSource(source, mesures[i].source)) { source = { type: "inconnue", montage: null }; }
        i++;
      }
      if (source.type === "inconnue") {
        reprise = reprise || precedent !== null;
        precedent = null;
        continue;
      }
      var trou = reprise || (precedent !== null && m.ms - precedent.ms > TROU_TRACE_MS);
      if (trou || !precedent || !memeSource(source, precedent.source)) {
        var nom = source.type === "vbs" ? "VBS" : esc(source.montage);
        var libelle = trou ? L(lg, " · après une période sans observation", " · after a gap in observations") : "";
        lignes.push(VR.kv(instantChoix(m.at, lg), nom + libelle));
      }
      precedent = { source: source, ms: m.ms };
      reprise = false;
    }
    var titre = L(lg, "Sources observées, 24 heures", "Observed sources, 24 hours");
    if (!lignes.length) { return VR.note(L(lg, "Aucune source exploitable dans la trace de cette session.", "No usable source in this session’s track.")); }
    return '<details class="rv-filtres"><summary>' + titre + "</summary>" + lignes.slice(-20).reverse().join("") +
      VR.note(L(lg, "La trace garde au plus un relevé par minute. Les heures sont celles des relevés. Jusqu’à 20 observations d’une nouvelle source ou d’une reprise sont affichées. Des changements entre deux relevés peuvent manquer.",
        "The track stores at most one sample per minute. Times are sample times. Up to 20 observations of a new source or a resumed track are shown. Changes between samples may be missing.")) + "</details>";
  }
  function estVirtuel(s, c) {
    return !!c || /^(NEAR4?|VBS)$/i.test(s.requested || "") || !!(s.served && s.requested && s.served !== s.requested);
  }
  function choixRover(f, lg) {
    var s = f.session || {}, c = f.virtual_choice;
    var virtuel = estVirtuel(s, c);
    if (s.demo || (!virtuel && s.kind !== "client")) { return ""; }
    var historique = historiqueSources(f.track, virtuel, s.requested, lg);
    if (!virtuel) { return historique; }
    var titre = L(lg, "Routage du caster", "Caster routing");
    if (!c) {
      return VR.kv(titre, L(lg, "Relevé de la session indisponible.", "No routing snapshot for this session.")) + historique;
    }
    var raison = raisonChoix(c, lg);
    var moment = c.served_by === "none" ? c.at : c.choice_time;
    return VR.kv(titre, raison) +
      (moment ? VR.kv(c.served_by === "none" ? L(lg, "Relevé du caster", "Caster snapshot") : L(lg, "Dernier choix", "Last selection"), instantChoix(moment, lg)) : "") +
      (Number.isSafeInteger(c.switches) && c.switches >= 0 ? VR.kv(L(lg, "Bascules comptées par le caster", "Switches counted by the caster"), VR.nb(c.switches, lg)) : "") +
      historique;
  }
  function sourceFiche(s, c, lg) {
    if (c && c.served_by === "none") { return L(lg, "Aucune source", "No source"); }
    var base = (c && c.served_by === "base" && c.base) || s.served;
    if ((c && c.served_by === "vbs") || cheminVbs(base)) { return L(lg, "Liaison VBS", "VBS link"); }
    if (!c && base === s.requested && estVirtuel(s, c)) {
      return L(lg, "Source inconnue", "Unknown source");
    }
    return esc(base || "—");
  }
  var NIVEAU = { info: ["mut", "info", "info"], warning: ["warn", "avertissement", "warning"], critical: ["err", "critique", "critical"] };
  function fiche(lg, D) {
    var f = st.fiche;
    if (!st.sel) { return ""; }
    var titre = L(lg, "Rover, session n° ", "Rover, session no. ") + esc(st.sel);
    var attrs = ' id="fiche" tabindex="-1" aria-label="' + titre + '"';
    var fermer = VR.btn(L(lg, "Fermer", "Close"), null, false, ' data-rv="fermer"');
    if (!f) { return VR.card("user", titre, "", VR.vide("vide", L(lg, "Chargement…", "Loading…"), "", null, lg) + '<div style="margin-top:14px">' + fermer + "</div>", "c12", attrs); }
    if (f.erreur) {
      return VR.card("user", titre, "", VR.vide("inconnu", f.erreur.statut === 404 ? L(lg, "Session introuvable", "Session not found") : L(lg, "Donnée inconnue", "Unknown data"),
        f.erreur.statut === 404 ? L(lg, "Cette session n’existe plus.", "This session no longer exists.") : VR.erreur(f.erreur, lg), null, lg) + '<div style="margin-top:14px">' + fermer + "</div>", "c12", attrs);
    }
    var s = f.session || {}, vivant = !s.ended_at, sol = VR.solution(s.quality, lg), op = st.role === "admin" || st.role === "operator";
    // Rover fictif du mode démonstration : étiquette, et aucune écriture (bouton désactivé).
    if (s.demo === true) { titre += Vigie.fictif(lg); }
    var kvs = [
      [L(lg, "État", "State"), vivant ? L(lg, "connecté", "connected") : L(lg, "session terminée", "session ended")],
      [L(lg, "Logiciel", "Software"), esc(s.software || s.user_agent || "—")],
      [L(lg, "Adresse IP", "IP address"), esc(s.ip || "—")],
      [L(lg, "Base servie", "Base served"), sourceFiche(s, f.virtual_choice, lg) + (s.requested && estVirtuel(s, f.virtual_choice) ? L(lg, " (demandé : ", " (requested: ") + esc(s.requested) + ")" : "")],
      [L(lg, "Solution", "Solution"), sol[1] + (typeof s.nsats === "number" ? " · " + s.nsats + L(lg, " satellites", " satellites") : "") + (typeof s.hdop === "number" ? " · HDOP " + VR.nb(s.hdop, lg, 1) : "")],
      [L(lg, "Âge des corrections", "Correction age"), typeof s.diff_age === "number" ? VR.nb(s.diff_age, lg, 0) + " s" : "—"],
      [L(lg, "Durée", "Duration"), VR.duree(s.duration_s, lg)],
      [L(lg, "Temps en RTK fixé", "Time in RTK fix"), typeof s.fix_pct === "number" ? VR.nb(s.fix_pct, lg, 1) + " %" : "—"],
      [L(lg, "Temps pour fixer", "Time to fix"), VR.duree(s.ttff_s, lg)],
      [L(lg, "Distance à la base", "Distance to base"), km(s.distance_km, lg) + (typeof s.distance_max_km === "number" ? L(lg, " (au plus ", " (at most ") + km(s.distance_max_km, lg) + ")" : "")],
      [L(lg, "Vitesse", "Speed"), typeof s.speed_ms === "number" ? VR.nb1(s.speed_ms * 3.6, lg) + " km/h" + (typeof s.max_speed_ms === "number" ? L(lg, " (au plus ", " (at most ") + VR.nb1(s.max_speed_ms * 3.6, lg) + " km/h)" : "") : "—"],
      [L(lg, "Altitude", "Altitude"), typeof s.alt === "number" ? VR.nb(s.alt, lg, 1) + " m" : "—"],
      [L(lg, "GGA reçues", "GGA received"), VR.nb(s.gga_count, lg) + (s.gga_bad_count ? L(lg, " dont ", " including ") + VR.nb(s.gga_bad_count, lg) + L(lg, " invalides", " invalid") : "")],
      [L(lg, "Pertes de fix", "Fix losses"), VR.nb(s.fix_losses, lg)],
      [L(lg, "Sauts de position", "Position jumps"), VR.nb(s.jumps, lg)],
      [L(lg, "Distance parcourue", "Distance travelled"), typeof s.travelled_m === "number" ? (s.travelled_m >= 1000 ? VR.nb(s.travelled_m / 1000, lg, 1) + " km" : VR.nb(s.travelled_m, lg) + " m") : "—"],
      [L(lg, "Envoyé au rover", "Sent to the rover"), typeof s.sent_bytes === "number" ? VR.nb(s.sent_bytes / 1024, lg) + L(lg, " Kio", " KiB") : "—"]
    ];
    var mesures = kvs.map(function (x) { return VR.kv(x[0], x[1]); });
    var corps = mesures.slice(0, 4).join("") + '<details class="rv-filtres"><summary>' +
      L(lg, "Détails de la session", "Session details") + "</summary>" + mesures.slice(4).join("") + "</details>" + choixRover(f, lg);
    var actions = [fermer];
    if (op && vivant) { actions.unshift(VR.btn(L(lg, "Couper la session", "Cut the session"), null, true, ' data-rv="couper"' + (s.demo === true ? " disabled" : ""))); }
    corps += '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + actions.join("") + "</div>";
    if (op && vivant) { corps += VR.note(L(lg, "Le rover peut se reconnecter aussitôt ; pour l’en empêcher, bloquez son adresse (Rovers › Modération).", "The rover can reconnect at once; to prevent it, block its address (Rovers › Moderation).")); }
    var fl = f.flags || [];
    var lignes = fl.map(function (x) {
      var n = NIVEAU[x.level] || NIVEAU.info, suivi = x.closed_at ? L(lg, "fermé ", "closed ") + VR.depuis(x.closed_at, lg) : x.acked_at ? L(lg, "acquitté", "acknowledged") + (x.acked_by ? L(lg, " par ", " by ") + esc(x.acked_by) : "") : L(lg, "non acquitté", "not acknowledged");
      var b = op && !x.acked_at && !x.closed_at ? VR.btn(L(lg, "Acquitter", "Acknowledge"), null, false, ' data-ack="' + Number(x.id) + '"') : "";
      return D ? '<tr><td style="white-space:normal">' + VR.pill(n[0], esc(x.message), true) + "</td><td>" + L(lg, n[1], n[2]) + '</td><td class="m">' + VR.depuis(x.opened_at, lg) + "</td><td>" + suivi + "</td><td>" + b + "</td></tr>"
        : VR.prow(VR.pill(n[0], esc(x.message), true), b, L(lg, n[1], n[2]) + " · " + VR.depuis(x.opened_at, lg) + " · " + suivi);
    });
    var sig = fl.length ? (D ? VR.tbl([L(lg, "Signalement", "Flag"), L(lg, "Niveau", "Level"), L(lg, "Ouvert", "Opened"), L(lg, "Suivi", "Follow-up"), ""], lignes, 760) : lignes.join(""))
      : VR.videVide(L(lg, "Les signalements de ce rover", "This rover’s flags"), L(lg, "si le hub en lève un", "if the hub raises one"), lg);
    return VR.card("user", titre, vivant ? L(lg, "connecté", "connected") : L(lg, "terminée", "ended"), corps, D ? "c6" : "c12", attrs) +
      VR.card("pin", L(lg, "Trace, 24 heures", "Track, 24 hours"), "", trace(f.track, lg), D ? "c6" : "c12") +
      VR.card("warn", L(lg, "Signalements de ce rover", "Flags of this rover"), String(fl.length), sig, "c12");
  }

  // ---- règles du type deviné (GET /api/v1/rovers/kinds/rules)
  var CLASSES = { inconnu: ["pas encore évalué", "not yet assessed"], statique: ["statique", "static"], pieton: ["à pied", "on foot"], agricole: ["agricole", "farming"],
    vehicule: ["véhicule", "vehicle"], drone: ["drone", "drone"], position_fixe: ["position fixe", "fixed position"], mobile: ["mobile", "mobile"] };
  function condition(w, lg) {
    w = w || {};
    var p = [], cl = function (a) { return a.map(function (c) { return CLASSES[c] ? L(lg, CLASSES[c][0], CLASSES[c][1]) : c; }).join(L(lg, " ou ", " or ")); };
    if (w.medium && w.medium.length) { p.push(w.medium.length === 1 && w.medium[0] === "mer" ? L(lg, "Position en mer", "Position at sea") : L(lg, "Milieu : ", "Setting: ") + w.medium.map(function (m) { return VR.MILIEU[m] ? L(lg, VR.MILIEU[m][0], VR.MILIEU[m][1]).toLowerCase() : m; }).join(L(lg, " ou ", " or "))); }
    if (w.class && w.class.length) { p.push(L(lg, "Mouvement : ", "Movement: ") + cl(w.class)); }
    if (w.dominant_class && w.dominant_class.length) { p.push(L(lg, "Surtout : ", "Mostly: ") + cl(w.dominant_class)); }
    if (w.quality && w.quality.length) { p.push(L(lg, "Solution : ", "Solution: ") + w.quality.map(function (q) { return VR.solution(q, lg)[1]; }).join(L(lg, " ou ", " or "))); }
    var a = typeof w.speed_min_kmh === "number", b = typeof w.speed_max_kmh === "number";
    if (a && b) { p.push(VR.nb1(w.speed_min_kmh, lg) + L(lg, " à ", " to ") + VR.nb1(w.speed_max_kmh, lg) + " km/h"); }
    else if (a) { p.push(L(lg, "plus de ", "over ") + VR.nb1(w.speed_min_kmh, lg) + " km/h"); }
    else if (b) { p.push(L(lg, "moins de ", "under ") + VR.nb1(w.speed_max_kmh, lg) + " km/h"); }
    return p.length ? p.join(", ") : L(lg, "Tous les autres", "All others");
  }

  // Modèle de la page : tiré des listes complètes (chemin d'origine), ou des comptes du hub (grand réseau).
  function modeleTout(lg, d) {
    var tous = d.liste ? VR.reunir(d.liste, d.mouv) : [];
    var zoneRows = tous.filter(function (r) { return VR.dansZone(r, st.zone); });
    var vus = trier(filtrer(tous));
    var pts = vus.filter(function (r) { return r.vitesse !== null && r.sol !== null; }), ss = sansSol(vus);
    return { n: tous.length, cm: VR.compte(tous, function (r) { return r.milieu; }), fixes: tous.filter(function (r) { return r.q === 4; }).length,
      med: mediane(tous.map(function (r) { return r.s.ttff_s; })), fz: VR.filZone(st.zone, tous, lg), sous: VR.sousZones(st.zone, tous, lg),
      zoneN: zoneRows.length, czm: VR.compte(zoneRows, function (r) { return r.milieu; }), types: VR.typesPresents(zoneRows), ct: VR.compte(zoneRows, function (r) { return r.kind; }),
      vusN: vus.length, montres: vus.slice(0, st.max), debut: 0, grand: false, pts: pts, ptsN: pts.length, sansSolN: ss.length, sansSolTxt: ss.length ? raisonsSol(ss, lg) : "",
      legende: VR.typesPresents(tous),
      mouvOn: !!(d.mouv && (d.mouv.enabled || d.mouv.demo)), aglOn: !!(d.mouv && (d.mouv.agl_enabled || d.mouv.demo)) };
  }
  function modeleGrand(lg, d) {
    var g = d.grand, tz = VR.typesGrand(g.zone_types), mv = g.mouvement || {};
    var pts = (g.nuage || []).map(function (p) { return { vitesse: p[0], sol: p[1], kind: p[2], milieu: p[3], cap: p[4] }; });
    var ss = g.sans_sol || { n: 0, raisons: [] };
    return { n: g.total, cm: g.milieux || {}, fixes: g.fixes, med: g.ttff_mediane, fz: VR.filZoneGrand(st.zone, g.fil, lg), sous: VR.sousGrand(st.zone, g.sous, lg),
      zoneN: g.zone_total, czm: g.zone_milieux || {}, types: tz.types, ct: tz.ct, vusN: g.filtres_total, montres: VR.reunirGrand(g.lignes), debut: g.offset || 0, grand: true,
      pts: pts, ptsN: g.nuage_total, sansSolN: ss.n, sansSolTxt: (ss.raisons || []).map(function (k) { return RAISONS_SOL[k] ? L(lg, RAISONS_SOL[k][0], RAISONS_SOL[k][1]) : k; }).join(", "),
      legende: VR.typesGrand(g.types).types, mouvOn: !!(mv.enabled || mv.demo), aglOn: !!(mv.agl_enabled || mv.demo) };
  }

  // L’adresse du navigateur peut être celle d’un tunnel d’administration.
  // Seul le serveur connaît le port publié, le point de montage et ses droits.
  function reglages(lg, c) {
    if (!c || !Number.isInteger(c.port) || c.port < 1 || c.port > 65535 || typeof c.tls !== "boolean") { return []; }
    var lignes = [
      [L(lg, "Adresse", "Address"), c.host || L(lg, "Adresse locale du serveur indiquée à l’installation", "Server LAN address shown during setup")],
      ["Port", String(c.port)],
      [L(lg, "Protocole", "Protocol"), c.tls ? "NTRIP + TLS" : "NTRIP"]
    ];
    if (c.mount && typeof c.account === "boolean") {
      lignes.push([L(lg, "Point de montage", "Mountpoint"), c.mount]);
      lignes.push([L(lg, "Accès", "Access"), c.account ? L(lg, "Compte NTRIP requis", "NTRIP account required") : L(lg, "Aucun identifiant", "No credentials")]);
      if (c.mount === "NEAR") { lignes.push([L(lg, "Position", "Position"), L(lg, "Activer l’envoi GGA", "Enable GGA output")]); }
    }
    return lignes;
  }

  function premier(lg, c) {
    var local = !!(c && c.local_only), lignes = local ? [] : reglages(lg, c), html = "";
    if (local) {
      html = "<p>" + L(lg, "Le caster n’est joignable que depuis cette machine (CASTER_BIND). Un rover ne peut pas s’y connecter.",
        "The caster can be reached only from this machine (CASTER_BIND). A rover cannot connect to it.") + "</p>";
    } else if (lignes.length) {
      html = '<dl>' + lignes.map(function (p) { return "<dt>" + p[0] + "</dt><dd>" + esc(p[1]) + "</dd>"; }).join("") + "</dl>";
    }
    if (local) {
      // Rien à copier ni à saisir.
    } else if (!lignes.length || (c.mount && typeof c.account !== "boolean")) {
      html += "<p>" + L(lg, "Réglages NTRIP indisponibles. Vérifiez la configuration du serveur.", "NTRIP settings unavailable. Check the server configuration.") + "</p>";
    } else if (!c.mount) {
      html += "<p>" + L(lg, "Aucun point de montage disponible. Activez NEAR ou ajoutez une base.", "No mountpoint available. Enable NEAR or add a base.") + "</p>";
    } else {
      if (c.host) {
        html += VR.btn(L(lg, "Copier les réglages", "Copy settings"), null, true, ' id="rv-copier"') + ' <span role="status"></span>';
      }
      html += "<p>" + L(lg, "Dans le client NTRIP du rover, saisissez ces réglages puis connectez-vous. ",
        "Enter these settings in the rover’s NTRIP client and connect. ");
      if (c.mount === "NEAR") {
        html += L(lg, "NEAR choisit une base proche qui émet. Vous pouvez aussi saisir le nom d’une base.", "NEAR selects a nearby transmitting base. You can also enter a base name.");
      }
      html += "</p>";
      if (!c.account) {
        html += "<p>" + L(lg, "Par défaut, toute personne qui atteint le caster peut se connecter. Réservez l’accès avant d’ouvrir le port NTRIP (2101 par défaut) à Internet.",
          "By default anyone who can reach the caster can connect. Restrict access before opening the NTRIP port (2101 by default) to the Internet.") + "</p>";
      }
    }
    html += '<a href="rovers-comptes.html">' + L(lg, "Comptes NTRIP", "NTRIP accounts") + "</a> · " +
      L(lg, "Réserver l’accès ou gérer les identifiants", "Restrict access or manage credentials");
    return VR.card("user", L(lg, "Connecter le premier rover", "Connect the first rover"), "", html, "c12", ' id="rv-premier"');
  }

  function contenu(lg, d) {
    var D = VR.bureau(), op = st.role === "admin" || st.role === "operator";
    // Mode démonstration : les rangées fictives sont calculées par le hub même quand ces réglages sont coupés.
    st.grand = !!d.grand;
    var M = d.grand ? modeleGrand(lg, d) : modeleTout(lg, d), mouvOn = M.mouvOn, aglOn = M.aglOn;
    var head = VR.pageHead(L(lg, "Rovers connectés", "Connected rovers"),
      L(lg, "Chaque rover est situé (zone, terre, mer ou air) et rangé par type d’usage, d’après ce que le hub devine de sa vitesse, de son altitude et du lieu.",
        "Each rover is located (zone, land, sea or air) and sorted by type of use, from what the hub guesses from its speed, altitude and place."),
      op ? VR.btn(L(lg, "Exporter en CSV", "Export as CSV"), "down", false, ' data-rv="csv"') : "");
    if (!d.liste && !d.grand) {
      return head + VR.recent(st) + '<div class="g">' + VR.card("user", "Rovers", "", d.refuse ? VR.videReserve(L(lg, "Les rovers", "Rovers"), lg) : VR.videInconnu(L(lg, "La liste des rovers n’a pas pu être lue.", "The list of rovers could not be read."), lg), "c12") + "</div>";
    }
    var n = M.n, cm = M.cm;
    var fixes = M.fixes, med = M.med;
    var b = VR.band(n ? VR.chipc("ok", VR.nb(n, lg) + L(lg, n > 1 ? " rovers connectés" : " rover connecté", n > 1 ? " rovers connected" : " rover connected")) : VR.chipc("mut", L(lg, "aucun rover connecté", "no rover connected")), [
      [L(lg, "Terre", "Land"), mouvOn ? VR.nb(cm.terre || 0, lg) : "—"], [L(lg, "Mer", "Sea"), mouvOn ? VR.nb(cm.mer || 0, lg) : "—"], [L(lg, "Air", "Air"), mouvOn ? VR.nb(cm.air || 0, lg) : "—"],
      [L(lg, "En RTK fixé", "In RTK fix"), n ? VR.nb(fixes, lg) + " · " + VR.nb(fixes / n * 100, lg, 1) + " %" : "—", "var(--okt)"],
      [L(lg, "Temps médian pour fixer", "Median time to fix"), med === null || med === undefined ? "—" : VR.duree(med, lg)]]);
    // Filtres : pastilles comptées dans la zone choisie.
    var fz = M.fz;
    st.chemins = fz.chemins;
    st.sous = M.sous;
    var zoneHtml = fz.html;
    var czm = M.czm;
    st.ordreMil = ["", "terre", "mer", "air", "inconnu"];
    var mil = VR.chiprow(st.ordreMil.map(function (m) {
      return ["", m ? L(lg, VR.MILIEU[m][0], VR.MILIEU[m][1]) : L(lg, "Tous", "All"), VR.nb(m ? czm[m] || 0 : M.zoneN, lg), st.milieu === m];
    }), L(lg, "Milieu", "Setting"), D);
    var types = M.types, ct = M.ct;
    st.ordreType = types.map(function (t) { return t[0]; });
    var typ = VR.chiprow(types.map(function (t) { return [VR.gicon(t[0], t[2]), esc(VR.libelle(t[0], t[1], lg)), VR.nb(ct[t[0]] || 0, lg), st.type === t[0]]; }), L(lg, "Type d’usage", "Type of use"), D);
    var autresFiltres = VR.frow(L(lg, "Zone", "Zone"), zoneHtml, D) + VR.frow(L(lg, "Milieu", "Setting"), mil, D) + VR.frow(L(lg, "Type", "Type"), typ, D) +
      VR.frow(L(lg, "Altitude", "Altitude"), VR.rng("alt", L(lg, "Altitude", "Altitude"), -50, 3000, st.alt[0], st.alt[1], "m", lg), D) +
      VR.frow(L(lg, "Vitesse", "Speed"), VR.rng("vit", L(lg, "Vitesse", "Speed"), 0, 300, st.vit[0], st.vit[1], "km/h", lg), D);
    var actifs = [st.zone[0], st.milieu, st.type].filter(Boolean).length;
    var filtres = VR.frow(L(lg, "Trier par", "Sort by"), VR.sel("tri", L(lg, "Trier par", "Sort by"), TRIS.map(function (t) { return L(lg, t[0], t[1]); }), st.tri), D) + VR.filtres(lg, autresFiltres, st.alt, st.vit, actifs);
    var f = VR.card("search", L(lg, "Filtrer et trier", "Filter and sort"), VR.newBadge(lg), filtres, "c12");
    // Tableau (ordinateur) ou liste (téléphone).
    var montres = M.montres;
    st.montres = montres.map(function (r) { return r.id; });
    var lignes = montres.map(function (r) {
      var sol = VR.solution(r.q, lg), how = comment(r, lg);
      var alt = r.alt === null ? "—" : VR.nb(r.alt, lg), hs = r.sol === null ? "—" : VR.nb(r.sol, lg), v = r.vitesse === null ? "—" : VR.nb1(r.vitesse, lg);
      var lien = lienFiche(r, lg), demo = r.demo ? Vigie.fictif(lg) : "";
      if (D) {
        // Nom et zone, les deux textes longs, passent à la ligne : toutes les colonnes tiennent, « Distance » comprise.
        return '<tr><td class="m" style="white-space:normal;min-width:150px">' + lien + demo + "</td><td>" + VR.tword(r.kind, r.milieu, r.label, how, lg) + '</td><td style="white-space:normal;min-width:150px">' + VR.texteZone(r, lg) + "</td>" +
          '<td class="m" style="text-align:right">' + alt + '</td><td class="m" style="text-align:right">' + hs + '</td><td class="m" style="text-align:right">' + v + "</td>" +
          '<td class="m">' + (r.cap === null ? "—" : Math.round(r.cap) + "°") + "</td><td>" + VR.pill(sol[0], sol[1]) + '</td><td class="m">' + base(r, lg) + '</td><td class="m">' + km(r.s.distance_km, lg) + "</td></tr>";
      }
      return VR.prow('<span style="display:flex;align-items:center;gap:8px">' + VR.gicon(r.kind) + '<span style="font-family:\'IBM Plex Mono\',ui-monospace,monospace">' + lien + "</span>" + demo + "</span>", VR.pill(sol[0], sol[1]),
        esc(VR.libelle(r.kind, r.label, lg)) + (how ? " (" + how + ")" : "") + " · " + VR.texteZone(r, lg) + " · " + alt + " m · " + v + " km/h · " + base(r, lg));
    });
    var corpsT;
    // Grand réseau : pages de 100 lignes lues au hub (« Précédents », « Suivants »).
    var pages = M.grand ? '<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center;margin-top:12px">' +
      (M.debut > 0 ? VR.btn(L(lg, "Précédents", "Previous"), null, false, ' data-rv="prec"') : "") +
      (M.debut + montres.length < M.vusN ? VR.btn(L(lg, "Suivants", "Next"), null, false, ' data-rv="suiv"') : "") +
      '<span style="font-size:13px;color:var(--mut)">' + L(lg, "Lignes ", "Rows ") + VR.nb(M.debut + 1, lg) + L(lg, " à ", " to ") + VR.nb(M.debut + montres.length, lg) + L(lg, " sur ", " of ") + VR.nb(M.vusN, lg) + "</span></div>" : "";
    if (!n) { corpsT = VR.videVide(L(lg, "Chaque rover connecté", "Each connected rover"), L(lg, "dès que le premier rover se connectera", "as soon as the first rover connects"), lg); }
    else if (!M.vusN) { corpsT = VR.vide("vide", L(lg, "Aucun rover ne correspond", "No rover matches"), L(lg, "Élargissez la zone, le milieu, le type, l’altitude ou la vitesse.", "Widen the zone, setting, type, altitude or speed."), null, lg); }
    else {
      corpsT = (D ? VR.tbl([L(lg, "Rover", "Rover"), L(lg, "Type", "Type"), L(lg, "Zone", "Zone"), L(lg, "Altitude (m)", "Altitude (m)"), L(lg, "Sol + (m)", "Ground + (m)"), L(lg, "Vitesse (km/h)", "Speed (km/h)"),
        L(lg, "Cap", "Heading"), L(lg, "Solution", "Solution"), L(lg, "Base servie", "Base served"), L(lg, "Distance", "Distance")], lignes, 1100) : lignes.join("")) +
        (M.grand ? pages : M.vusN > montres.length ? '<div style="margin-top:12px">' + VR.btn(L(lg, "Afficher les suivants", "Show more"), null, false, ' data-rv="plus"') + "</div>" : "") +
        VR.note(L(lg, "Altitude au-dessus du niveau de la mer, donnée par le rover. « Sol + » : hauteur au-dessus du terrain, tirée d’un modèle de terrain (± 10 m). Positions arrondies à 100 m dans les listes et la carte.",
          "Altitude above sea level, given by the rover. “Ground +”: height above terrain, from a terrain model (± 10 m). Positions rounded to 100 m in lists and the map.") +
          (M.grand ? L(lg, " Grand réseau : le hub trie et compte lui-même ; la zone de chaque rover est celle de sa maille d’un kilomètre.", " Large network: the hub sorts and counts by itself; each rover’s zone is that of its one-kilometre cell.") : ""));
    }
    var t = VR.card("user", "Rovers", n ? (M.grand ? VR.nb(M.debut + 1, lg) + "–" + VR.nb(M.debut + montres.length, lg) : VR.nb(montres.length, lg)) + L(lg, " sur ", " of ") + VR.nb(M.grand ? M.vusN : n, lg) + " · " + L(lg, TRIS[st.tri][2], TRIS[st.tri][3]) : "", corpsT, "c12", ' id="rv-liste"');
    // Nuage vitesse × hauteur.
    var pts = M.pts;
    var corpsN;
    if (!mouvOn) { corpsN = VR.videDesactive(L(lg, "deviner le type des rovers", "guess the rover type"), L(lg, "Rien n’est calculé tant que ce réglage est coupé.", "Nothing is computed while this setting is off."), lg); }
    else if (!aglOn) { corpsN = VR.videDesactive(L(lg, "hauteur des rovers au-dessus du sol", "rover height above ground"), L(lg, "Rien n’est calculé tant que ce réglage est coupé.", "Nothing is computed while this setting is off."), lg); }
    else if (!pts.length && M.sansSolN) {
      // Des rovers ont une position et une vitesse, mais le hub ne connaît pas leur hauteur : il le dit
      // (agl_reason de /rovers/motion), ce n'est pas « rien encore reçu ».
      corpsN = VR.videInconnu(L(lg, "Hauteur au-dessus du sol inconnue pour ", "Height above ground unknown for ") + VR.nb(M.sansSolN, lg) + L(lg, " rover(s) : ", " rover(s): ") +
        esc(M.sansSolTxt) + ".", lg);
    }
    else if (!pts.length) { corpsN = VR.videVide(L(lg, "Les rovers selon leur vitesse et leur hauteur", "Rovers by speed and height"), L(lg, "dès qu’un rover enverra sa position", "as soon as a rover sends its position"), lg); }
    else {
      corpsN = nuage(pts, D, lg) + VR.legende(M.legende, lg) +
        (M.ptsN > pts.length ? VR.note(L(lg, "Grand réseau : un rover sur ", "Large network: one rover in ") + Math.ceil(M.ptsN / pts.length) + L(lg, " est dessiné (", " is drawn (") + VR.nb(pts.length, lg) + L(lg, " sur ", " of ") + VR.nb(M.ptsN, lg) + ").") : "");
    }
    var sc = VR.card("flux", L(lg, "Vitesse et hauteur au-dessus du sol", "Speed and height above ground"), mouvOn && aglOn ? VR.nb(n, lg) + " rovers" : "", corpsN, "c8");
    // Règles du type.
    var rg = d.regles && Array.isArray(d.regles.rules) ? d.regles.rules : null, corpsR;
    if (!mouvOn) { corpsR = VR.videDesactive(L(lg, "deviner le type des rovers", "guess the rover type"), L(lg, "Rien n’est calculé tant que ce réglage est coupé.", "Nothing is computed while this setting is off."), lg); }
    else if (!rg) { corpsR = VR.videInconnu(L(lg, "Les règles du type n’ont pas pu être lues.", "The type rules could not be read."), lg); }
    else {
      corpsR = '<p style="margin:0 0 10px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + L(lg, "Le hub devine le type d’après le mouvement et le lieu du rover : la première règle qui convient, dans cet ordre :", "The hub guesses the type from the rover’s movement and place: the first rule that fits, in this order:") + "</p>" +
        rg.map(function (x) { return VR.kv(condition(x.when, lg), esc(VR.libelle(x.kind, x.label, lg))); }).join("") +
        VR.note(L(lg, "La vitesse vient de la position du rover, une par minute. Les règles se règlent par un administrateur (PUT /api/v1/rovers/kinds/rules).", "Speed comes from the rover’s position, once a minute. Rules are set by an administrator (PUT /api/v1/rovers/kinds/rules)."));
    }
    var rules = VR.card("check", L(lg, "Comment le type est choisi", "How the type is chosen"), "", corpsR, "c4");
    // Fonctions ajoutées : sous ses panneaux.
    var plus = VR.zoneSelect(st.sous, lg) + (montres.length ? VR.champ("rv-fiche", L(lg, "Ouvrir la fiche d’un rover (détails, trace, coupure)", "Open a rover’s card (details, track, cut)"),
      VR.choix("rv-fiche", [L(lg, "Choisir un rover…", "Choose a rover…")].concat(montres.map(function (r) { return nomRover(r, lg) + " · " + esc(VR.libelle(r.kind, r.label, lg)); })))) : "");
    var cp = plus ? VR.card("sliders", L(lg, "Aller plus loin", "Go further"), "", '<div class="fg">' + plus + "</div>", "c12") : "";
    return head + VR.recent(st) + '<div class="g">' + b + (d.liste && !d.liste.length ? premier(lg, d.connexion) : "") + f + t + sc + rules + "</div>" + VR.ajouts(cp + fiche(lg, D));
  }

  // ---- actions
  function telecharger(o, lg) {
    fetch("/api/v1/rovers/export.csv", { credentials: "same-origin", cache: "no-store" }).then(function (r) {
      if (r.status === 409) { throw new Error(L(lg, "l’export demande le réglage « Deviner le type des rovers » (Système › Données).", "export needs the “Guess the rover type” setting (System › Data).")); }
      if (!r.ok) { throw new Error("HTTP " + r.status); }
      return r.blob();
    }).then(function (b) {
      var a = document.createElement("a");
      a.href = URL.createObjectURL(b); a.download = "rovers.csv";
      document.body.appendChild(a); a.click(); a.remove();
      setTimeout(function () { URL.revokeObjectURL(a.href); }, 5000);
      st.message = VR.msg("ok", L(lg, "Export CSV téléchargé (sans adresse IP ni logiciel ; position à 0,1°).", "CSV export downloaded (no IP address or software; position to 0.1°).")); o.rendre();
    }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
  }
  function couper(o, lg) {
    var id = st.sel;
    VR.ouvrir('<h2 id="dlgT">' + L(lg, "Couper la session n° ", "Cut session no. ") + esc(id) + " ?</h2><p>" +
      L(lg, "Le rover peut se reconnecter aussitôt. Pour l’en empêcher, bloquez son adresse dans Rovers › Modération.", "The rover can reconnect at once. To prevent it, block its address in Rovers › Moderation.") + '</p><div class="fg" style="margin-top:14px">' +
      VR.champ("rv-motif", L(lg, "Motif (inscrit au journal de modération)", "Reason (written to the moderation log)"), '<input id="rv-motif" maxlength="300" required>') +
      '</div><p class="err" hidden style="color:var(--errt)"></p><div class="pied">' + VR.btn(L(lg, "Annuler", "Cancel"), null, false, " data-fermer") + VR.btn(L(lg, "Couper la session", "Cut the session"), null, true, ' data-ok class="rv-coupure"') + "</div>", function (dlg) {
      dlg.querySelector("[data-ok]").addEventListener("click", function () {
        var motif = dlg.querySelector("#rv-motif").value.trim(), err = dlg.querySelector(".err");
        if (!motif) { err.hidden = false; err.textContent = L(lg, "Motif requis.", "Reason required."); return; }
        this.disabled = true;
        o.api("/api/v1/rovers/" + encodeURIComponent(id) + "/drop", { methode: "POST", corps: { reason: motif } }).then(function (r) {
          var res = r && r.result && typeof r.result === "object" ? r.result.result : r && r.result;
          VR.ouvrir(VR.resultat(Number(res) > 0, Number(res) > 0 ? L(lg, "Session coupée", "Session cut") : L(lg, "Session introuvable au caster", "Session not found by the caster"),
            Number(res) > 0 ? L(lg, "La coupure est inscrite au journal de modération.", "The cut is written to the moderation log.") : L(lg, "Le caster n’a pas trouvé cette session (déjà terminée ?).", "The caster did not find this session (already ended?)."), lg));
          st.ficheAt = 0; o.rafraichir();
        }, function (e) { VR.ouvrir(VR.resultat(false, L(lg, "La session n’est pas coupée", "The session is not cut"), VR.erreur(e, lg), lg)); });
      });
    });
  }
  function lireFiche(o) {
    var id = st.sel;
    if (!id || st.charge || (st.fiche && st.fiche.id === id && Date.now() - st.ficheAt < 9000)) { return; }
    st.charge = true;
    o.api("/api/v1/rovers/" + encodeURIComponent(id)).then(function (f) { f.id = id; return f; }, function (e) {
      if (e instanceof Vigie.Muet && st.fiche && st.fiche.id === id) { return st.fiche; }
      return { id: id, erreur: e };
    }).then(function (f) {
      st.charge = false;
      if (st.sel !== id) { lireFiche(o); return; }
      st.fiche = f; st.ficheAt = Date.now(); o.rendre();
    });
  }

  // Un filtre change : grand réseau, le hub relit (première page) ; sinon, nouveau rendu.
  function relire(o) {
    if (st.grand) { st.debut = 0; o.rafraichir(); } else { o.rendre(); }
  }
  function brancher(main, d, o) {
    VR.rattacher();
    VR.surFermeture(o.rendre);
    var lg = o.langue();
    var copier = main.querySelector("#rv-copier");
    if (copier) {
      copier.addEventListener("click", function () {
        var retour = main.querySelector("#rv-premier [role=status]");
        var texte = reglages(lg, d.connexion).map(function (p) { return p.join(" : "); }).join("\n");
        retour.textContent = "";
        Promise.resolve().then(function () { return navigator.clipboard.writeText(texte); }).then(function () {
          retour.textContent = L(lg, "Réglages copiés", "Settings copied");
        }, function () {
          retour.textContent = L(lg, "Copiez les réglages manuellement.", "Copy the settings manually.");
        });
      });
    }
    var selection = selId();
    if (selection !== st.sel) { st.aMontrer = selection; }
    st.sel = selection;
    if (st.sel && (!st.fiche || st.fiche.id !== st.sel)) { st.fiche = null; }
    lireFiche(o);
    var panneau = main.querySelector("#fiche");
    if (st.aMontrer && st.fiche && panneau) {
      st.aMontrer = null;
      // La coquille restaure d’abord le focus qu’avait le sélecteur avant le rendu.
      queueMicrotask(function () {
        if (!panneau.isConnected || st.sel !== selection) { return; }
        panneau.focus({ preventScroll: true });
        panneau.scrollIntoView({ block: "start" });
      });
    }
    var groupes = main.querySelectorAll('[role="group"]');
    if (groupes[0]) { groupes[0].querySelectorAll("a").forEach(function (a, i) { a.addEventListener("click", function (ev) { ev.preventDefault(); st.milieu = st.ordreMil[i] === st.milieu ? "" : st.ordreMil[i]; relire(o); }); }); }
    if (groupes[1]) { groupes[1].querySelectorAll("a").forEach(function (a, i) { a.addEventListener("click", function (ev) { ev.preventDefault(); st.type = st.ordreType[i] === st.type ? "" : st.ordreType[i]; relire(o); }); }); }
    var nav = main.querySelector("nav[aria-label]");
    if (nav) { nav.querySelectorAll("a").forEach(function (a, i) { a.addEventListener("click", function (ev) { ev.preventDefault(); st.zone = st.chemins[i].slice(); st.milieu = ""; st.type = ""; relire(o); }); }); }
    var fs = main.querySelector("#rv-fiche");
    if (fs) { fs.addEventListener("change", function () {
      var id = st.montres[fs.selectedIndex - 1];
      if (id) { st.depuisChoix = String(id); location.hash = "#" + id; }
    }); }
    main.querySelectorAll("#rv-liste .tbl tbody tr").forEach(function (tb, i) {
      tb.addEventListener("click", function (ev) {
        if (ev.target.closest("a")) { return; }
        var id = st.montres[i]; if (id) { location.hash = "#" + id; }
      });
    });
    var zs = main.querySelector("#zone-sous");
    if (zs) { zs.addEventListener("change", function () { var z = st.sous[zs.selectedIndex - 1]; if (z) { st.zone = z[0]; relire(o); } }); }
    [["alta", "alt", 0], ["altb", "alt", 1], ["vita", "vit", 0], ["vitb", "vit", 1]].forEach(function (x) {
      var el = main.querySelector("#" + x[0]);
      if (!el) { return; }
      el.addEventListener("input", function () { st[x[1]][x[2]] = el.value; });
      el.addEventListener("change", function () { st[x[1]][x[2]] = el.value; relire(o); });
    });
    var tri = main.querySelector("#tri");
    if (tri) { tri.addEventListener("change", function () { st.tri = tri.selectedIndex; relire(o); }); }
    VR.lier(main, "data-rv", function (a) {
      (function () {
        if (a === "csv") { telecharger(o, lg); }
        if (a === "plus") { st.max += 100; o.rendre(); }
        if (a === "prec") { st.debut = Math.max(0, st.debut - 100); o.rafraichir(); }
        if (a === "suiv") { st.debut += 100; o.rafraichir(); }
        if (a === "fermer") {
          var id = st.sel;
          var depuisChoix = st.depuisChoix === id;
          history.replaceState(null, "", location.pathname + location.search);
          st.sel = null; st.fiche = null; st.aMontrer = null; st.depuisChoix = null;
          o.rendre();
          var lien = main.querySelector('#rv-liste a[href="#' + id + '"]');
          var choix = main.querySelector("#rv-fiche");
          var cible = depuisChoix ? choix || lien : lien || choix;
          if (cible) { cible.focus(); }
        }
        if (a === "couper") { couper(o, lg); }
      })();
    });
    VR.lier(main, "data-ack", function (id, i, bt) {
      (function () {
        bt.disabled = true;
        o.api("/api/v1/moderation/flags/" + Number(id) + "/ack", { methode: "POST" }).then(function () {
          st.ficheAt = 0; st.message = VR.msg("ok", L(lg, "Signalement acquitté.", "Flag acknowledged.")); lireFiche(o);
        }, function (e) { st.message = VR.msg("err", VR.erreur(e, lg)); o.rendre(); });
      })();
    });
  }
  window.addEventListener("hashchange", function () { st.sel = selId(); st.aMontrer = st.sel; st.fiche = null; if (rendreIci) { rendreIci(); } });
  window.addEventListener("resize", (function () { var D = null, t = 0; return function () { clearTimeout(t); t = setTimeout(function () { var n = VR.bureau(); if (D !== null && n !== D && rendreIci) { rendreIci(); } D = n; }, 150); }; })());
  var rendreIci = null;

  Vigie.page({ demo: true,
    onglet: "rovers.html", sous: "rovers.html", titre: { fr: "Rovers connectés", en: "Connected rovers" }, intervalle: 10000,
    charger: VR.dernierSeul(charger),
    contenu: function (lg, d, o) { rendreIci = o.rendre; return contenu(lg, d); },
    brancher: brancher
  });
})();
