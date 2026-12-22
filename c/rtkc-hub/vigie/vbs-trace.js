// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › VBS : tracé d'un pays pour une zone de tuiles.
// vbsd accepte un seul polygone simple par zone, 256 sommets au plus. Un pays a des milliers de points, des
// régions et des îles : on dessine ses terres sur une grille, on les élargit d'une marge, on relie les îles
// proches par un couloir en mer, puis on suit le bord extérieur et on le simplifie.
// Calcul pur, sans page ni réseau (essayé par tests/test_vbs_trace.cjs).
var VigieVbsTrace = (function () {
  "use strict";
  // Marge : 10 km ; 20 ou 30 km si le bord est trop découpé pour tenir en 256 sommets.
  var MARGES = [10, 20, 30], KM = 111.195, PAS = 240, SOMMETS = 240;

  // Distance au carré (en cases) à la case marquée la plus proche : deux passes, lignes puis colonnes.
  function ligneDist(f, n, lire, ecrire) {
    var v = [0], z = [-Infinity, Infinity], k = 0, q, s;
    for (q = 0; q < n; q++) { f[q] = lire(q); }
    for (q = 1; q < n; q++) {
      do { s = ((f[q] + q * q) - (f[v[k]] + v[k] * v[k])) / (2 * q - 2 * v[k]); } while (s <= z[k] && --k >= 0);
      k++; v[k] = q; z[k] = s; z[k + 1] = Infinity;
    }
    var r = [];
    for (q = 0, k = 0; q < n; q++) { while (z[k + 1] < q) { k++; } r.push((q - v[k]) * (q - v[k]) + f[v[k]]); }
    r.forEach(function (x, i) { ecrire(i, x); });
  }
  function distances(terre, nx, ny) {
    var d = new Float64Array(nx * ny), f = [], i;
    for (i = 0; i < d.length; i++) { d[i] = terre[i] ? 0 : 1e9; }
    var passe = function (n, debut, saut) { ligneDist(f, n, function (q) { return d[debut + q * saut]; }, function (q, x) { d[debut + q * saut] = x; }); };
    for (i = 0; i < nx; i++) { passe(ny, i, nx); }
    for (i = 0; i < ny; i++) { passe(nx, i * nx, 1); }
    return d;
  }
  // Morceaux (cases voisines par un côté) de la terre élargie : numéro par case (0 : dehors), taille de chacun.
  function morceaux(d, seuil, nx, ny) {
    var m = new Int32Array(nx * ny), tailles = [0];
    for (var i = 0; i < m.length; i++) {
      if (m[i] || d[i] > seuil) { continue; }
      var n = tailles.length, pile = [i], t = 0;
      m[i] = n;
      while (pile.length) {
        var c = pile.pop(), x = c % nx;
        t++;
        [x > 0 ? c - 1 : -1, x < nx - 1 ? c + 1 : -1, c - nx, c + nx].forEach(function (v) { if (v >= 0 && v < m.length && !m[v] && d[v] <= seuil) { m[v] = n; pile.push(v); } });
      }
      tailles.push(t);
    }
    return { m: m, tailles: tailles };
  }
  // Relie chaque morceau à son voisin le plus proche par un couloir de terre : tous les morceaux avancent en
  // mer à la même vitesse, et l'on garde la première rencontre de chacun. false : un seul morceau.
  function relier(terre, d, seuil, nx, ny) {
    var o = morceaux(d, seuil, nx, ny), n = o.tailles.length, file = [], depart = new Int32Array(terre.length), tour = new Int32Array(terre.length), mieux = [], i;
    if (n <= 2) { return false; }
    for (i = 0; i < terre.length; i++) { if (o.m[i]) { file.push(i); depart[i] = i; } }
    for (i = 0; i < file.length; i++) {
      var c = file[i], x = c % nx;
      [x > 0 ? c - 1 : -1, x < nx - 1 ? c + 1 : -1, c - nx, c + nx].forEach(function (v) {
        if (v < 0 || v >= terre.length) { return; }
        if (!o.m[v]) { o.m[v] = o.m[c]; depart[v] = depart[c]; tour[v] = tour[c] + 1; file.push(v); return; }
        if (o.m[v] === o.m[c]) { return; }
        var l = tour[v] + tour[c];
        [o.m[v], o.m[c]].forEach(function (q) { if (!mieux[q] || l < mieux[q][0]) { mieux[q] = [l, depart[v], depart[c]]; } });
      });
    }
    mieux.forEach(function (q) { segment(terre, nx, ny, q[1] % nx, Math.floor(q[1] / nx), q[2] % nx, Math.floor(q[2] / nx)); });
    return true;
  }
  function segment(terre, nx, ny, x1, y1, x2, y2) {
    var n = Math.max(1, Math.ceil(Math.max(Math.abs(x2 - x1), Math.abs(y2 - y1)) * 2));
    for (var k = 0; k <= n; k++) {
      var x = Math.round(x1 + (x2 - x1) * k / n), y = Math.round(y1 + (y2 - y1) * k / n);
      if (x >= 0 && y >= 0 && x < nx && y < ny) { terre[y * nx + x] = 1; }
    }
  }
  function remplir(terre, nx, ny, a) {
    for (var y = 0; y < ny; y++) {
      var xs = [];
      for (var i = 0, j = a.length - 1; i < a.length; j = i++) {
        if ((a[i][1] > y) !== (a[j][1] > y)) { xs.push(a[i][0] + (y - a[i][1]) * (a[j][0] - a[i][0]) / (a[j][1] - a[i][1])); }
      }
      xs.sort(function (p, q) { return p - q; });
      for (var k = 0; k + 1 < xs.length; k += 2) { for (var x = Math.max(0, Math.ceil(xs[k])); x <= xs[k + 1] && x < nx; x++) { terre[y * nx + x] = 1; } }
    }
    for (var c = 0, p = a.length - 1; c < a.length; p = c++) { segment(terre, nx, ny, a[p][0], a[p][1], a[c][0], a[c][1]); }
  }
  // Bord extérieur de la région « distance <= r » (carrés de quatre cases, passage interpolé) : la plus longue boucle.
  function bord(d, r, nx, ny) {
    var v = function (x, y) { return Math.sqrt(d[y * nx + x]) - r; }, suite = {}, pts = {};
    var point = function (x1, y1, x2, y2) {
      var c = x1 + "," + y1 + "," + x2 + "," + y2, a = v(x1, y1), b = v(x2, y2), t = Math.min(0.98, Math.max(0.02, a / (a - b)));
      pts[c] = [x1 + (x2 - x1) * t, y1 + (y2 - y1) * t];
      return c;
    };
    for (var y = 0; y + 1 < ny; y++) {
      for (var x = 0; x + 1 < nx; x++) {
        var A = v(x, y) <= 0, B = v(x + 1, y) <= 0, C = v(x + 1, y + 1) <= 0, D = v(x, y + 1) <= 0, code = (A ? 1 : 0) + (B ? 2 : 0) + (C ? 4 : 0) + (D ? 8 : 0);
        if (code === 0 || code === 15) { continue; }
        var b = function () { return point(x, y, x + 1, y); }, dr = function () { return point(x + 1, y, x + 1, y + 1); }, h = function () { return point(x, y + 1, x + 1, y + 1); }, g = function () { return point(x, y, x, y + 1); };
        // Terre toujours du même côté du trait ; coins opposés : deux terres séparées (voisines par un côté seulement).
        var s = { 1: [b, g], 2: [dr, b], 3: [dr, g], 4: [h, dr], 5: [b, g, h, dr], 6: [h, b], 7: [h, g], 8: [g, h], 9: [b, h], 10: [dr, b, g, h], 11: [dr, h], 12: [g, dr], 13: [b, dr], 14: [g, b] }[code];
        for (var i = 0; i < s.length; i += 2) { suite[s[i]()] = s[i + 1](); }
      }
    }
    var best = [], vu = {};
    Object.keys(suite).forEach(function (c) {
      var l = [], a = 0;
      while (c && !vu[c]) { vu[c] = true; l.push(pts[c]); c = suite[c]; }
      for (var i = 0, j = l.length - 1; i < l.length; j = i++) { a += l[j][0] * l[i][1] - l[i][0] * l[j][1]; }
      if (Math.abs(a) > (best.aire || 0)) { best = l; best.aire = Math.abs(a); }
    });
    return best;
  }
  function ecart(p, a, b) {
    var x = b[0] - a[0], y = b[1] - a[1], l = x * x + y * y, t = l ? Math.max(0, Math.min(1, ((p[0] - a[0]) * x + (p[1] - a[1]) * y) / l)) : 0;
    return Math.hypot(p[0] - a[0] - t * x, p[1] - a[1] - t * y);
  }
  function simplifier(l, tol) {
    var garde = [], pile = [], loin = 0, i;
    for (i = 1; i < l.length; i++) { if (Math.hypot(l[i][0] - l[0][0], l[i][1] - l[0][1]) > Math.hypot(l[loin][0] - l[0][0], l[loin][1] - l[0][1])) { loin = i; } }
    var f = l.concat([l[0]]);
    garde[0] = garde[loin] = true;
    pile.push([0, loin], [loin, l.length]);
    while (pile.length) {
      var s = pile.pop(), m = tol, k = -1;
      for (i = s[0] + 1; i < s[1]; i++) { var e = ecart(f[i], f[s[0]], f[s[1]]); if (e > m) { m = e; k = i; } }
      if (k >= 0) { garde[k] = true; pile.push([s[0], k], [k, s[1]]); }
    }
    return l.filter(function (p, n) { return garde[n]; });
  }
  // Polygone simple : aucun côté n'en touche un autre (même règle que le hub et vbsd).
  function simple(l) {
    var c = function (a, b, p) { return Math.sign((b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])); }, n = l.length;
    for (var i = 0; i < n; i++) {
      for (var j = i + 1; j < n; j++) {
        var a = l[i], b = l[(i + 1) % n], p = l[j], q = l[(j + 1) % n];
        if (j === i + 1 || (j + 1) % n === i) {
          var s = j === i + 1 ? [a, b, q] : [p, a, b];
          if (c(s[0], s[1], s[2]) === 0 && (s[1][0] - s[0][0]) * (s[2][0] - s[1][0]) + (s[1][1] - s[0][1]) * (s[2][1] - s[1][1]) <= 0) { return false; }
          continue;
        }
        if (c(a, b, p) * c(a, b, q) <= 0 && c(p, q, a) * c(p, q, b) <= 0) { return false; }
      }
    }
    return n >= 3;
  }
  // anneaux : contours [[lon, lat], …] du pays ; boite : [ouest, sud, est, nord] des terres à prendre (les
  // territoires lointains restent dehors). Rend {points: [[lat, lon], …], marge: km}, ou null si aucun tracé valable n'est trouvé.
  function tracer(anneaux, boite) {
    var an = anneaux.filter(function (a) { return a.length > 2 && a.some(function (c) { return c[0] >= boite[0] && c[0] <= boite[2] && c[1] >= boite[1] && c[1] <= boite[3]; }); });
    if (!an.length) { return null; }
    var o = Infinity, s = Infinity, e = -Infinity, n = -Infinity;
    an.forEach(function (a) { a.forEach(function (c) { o = Math.min(o, c[0]); e = Math.max(e, c[0]); s = Math.min(s, c[1]); n = Math.max(n, c[1]); }); });
    var res = null;
    MARGES.some(function (m) { res = essai(an, o, s, e, n, m); return !!res; });
    return res;
  }
  function essai(an, o, s, e, n, marge) {
    var kx = KM * Math.cos((s + n) / 2 * Math.PI / 180), L = (e - o) * kx, H = (n - s) * KM, pas = (Math.max(L, H) + 2 * marge) / PAS;
    var bordCases = Math.ceil(marge / pas) + 3, nx = Math.ceil(L / pas) + 2 * bordCases + 1, ny = Math.ceil(H / pas) + 2 * bordCases + 1, r = marge / pas, terre = new Uint8Array(nx * ny);
    an.forEach(function (a) { remplir(terre, nx, ny, a.map(function (c) { return [(c[0] - o) * kx / pas + bordCases, (c[1] - s) * KM / pas + bordCases]; })); });
    var d = distances(terre, nx, ny);
    for (var k = 0; k < 400 && relier(terre, d, r * r, nx, ny); k++) { d = distances(terre, nx, ny); }
    var l = bord(d, r, nx, ny);
    for (var tol = Math.max(0.3, 1.5 / pas); tol * pas < marge * 0.7; tol *= 1.12) {
      var q = simplifier(l, tol);
      if (q.length > SOMMETS) { continue; }
      var g = q.map(function (p) { return [Math.round((s + (p[1] - bordCases) * pas / KM) * 1000) / 1000, Math.round((o + (p[0] - bordCases) * pas / kx) * 1000) / 1000]; });
      if (simple(g) && g.every(function (p) { return Math.abs(p[0]) <= 80 && Math.abs(p[1]) <= 180; })) { return { points: g, marge: marge }; }
    }
    return null;
  }
  // Même chose à partir du fichier d'un pays servi par le hub (/geo/pays/<pays>.json, ses régions).
  function tracerPays(doc, boite) {
    var an = [];
    ((doc && doc.features) || []).forEach(function (f) {
      var g = f && f.geometry;
      (!g ? [] : g.type === "Polygon" ? [g.coordinates] : g.type === "MultiPolygon" ? g.coordinates : []).forEach(function (p) { an.push(p[0]); });
    });
    return tracer(an, boite);
  }
  return { tracer: tracer, tracerPays: tracerPays, simple: simple };
})();
