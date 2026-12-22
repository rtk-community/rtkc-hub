// SPDX-License-Identifier: AGPL-3.0-or-later
// Charger ce fichier après rovers-commun.js et avant reseau-commun.js, qui
// emploient le même nom global VR. Seul le fond géographique local est partagé.
// Aucune requête au service des rovers, aucune position de client.
 /* global Vigie, VR */
var CarteMoteurs = (function (fond) {
  "use strict";
  var esc = Vigie.esc;
  function valide(p) {
    return p && Number.isFinite(p.lat) && Number.isFinite(p.lon) &&
      Math.abs(p.lat) <= 90 && Math.abs(p.lon) <= 180 && Number.isInteger(p.tile);
  }
  function charger(cells) {
    var points = cells.filter(valide).map(function (p) { return [p.lat, p.lon]; });
    return points.length ? fond.chargerZones(points).catch(function () { return null; }) : Promise.resolve();
  }
  function arr(n) { return +n.toFixed(2); }
  function projection(cells) {
    // Même projection locale que les cartes Vigie, cadrée sur les centres.
    var x0 = 180, x1 = -180, y0 = 90, y1 = -90, ref = cells[0].lon;
    function longitude(x) { return ref + ((x - ref + 540) % 360) - 180; }
    cells.forEach(function (p) {
      var x = longitude(p.lon);
      x0 = Math.min(x, x0); x1 = Math.max(x, x1); y0 = Math.min(p.lat, y0); y1 = Math.max(p.lat, y1);
    });
    var mx = (x0 + x1) / 2, my = (y0 + y1) / 2, cos = Math.max(.02, Math.cos(my * Math.PI / 180));
    var k = Math.min(780 / Math.max((x1 - x0) * cos, .035), 378 / Math.max(y1 - y0, .035));
    return {
      x: function (n) { return arr(480 + (longitude(n) - mx) * k * cos); },
      y: function (n) { return arr(240 - (n - my) * k); }, metre: k / 111195,
      xmin: mx - 480 / k / cos, xmax: mx + 480 / k / cos, ymin: my - 240 / k, ymax: my + 240 / k
    };
  }
  function contours(fc, p, monde) {
    if (!fc || !Array.isArray(fc.features)) { return ""; }
    var paths = [];
    fc.features.forEach(function (f) {
      var b = f.b, g = f.geometry;
      if (!b || !g || b[3] < p.ymin || b[1] > p.ymax ||
          ![-360, 0, 360].some(function (i) { return b[0] + i <= p.xmax && b[2] + i >= p.xmin; })) { return; }
      var polys = g.type === "Polygon" ? [g.coordinates] : g.type === "MultiPolygon" ? g.coordinates : [];
      polys.forEach(function (poly) {
        var path = [];
        poly.forEach(function (ring) {
          var last;
          ring.forEach(function (xy) {
            var n = p.x(xy[0]) + "," + p.y(xy[1]);
            if (n !== last) { path.push((last === undefined ? "M" : "L") + n); last = n; }
          });
          path.push("Z");
        });
        paths.push('<path d="' + path.join("") + '"/>');
      });
    });
    return '<g fill-rule="evenodd" stroke="var(--ink2)" stroke-width="1.3" stroke-opacity="' +
      (monde ? '.48" fill="var(--p)' : '.25" fill="none') + '">' + paths.join("") + "</g>";
  }
  function glyphe(k) {
    var g = {
      served: '<circle r="9" fill="var(--ok)"/>',
      quarantine: '<path d="M0 -12L12 0 0 12 -12 0Z" fill="var(--warn)"/>',
      refused: '<rect x="-9" y="-9" width="18" height="18" rx="2" fill="var(--err)"/>',
      outside: '<path d="M-9 -9L9 9M-9 9L9 -9" stroke="var(--mut)" stroke-width="6"/>',
      unknown: '<circle r="9" fill="none" stroke="var(--ink2)"/>'
    };
    return g[k] || g.unknown;
  }
  function dessiner(lg, cells, rayon, categorie, titre, legendes) {
    var pts = cells.filter(valide);
    if (!pts.length) { return ""; }
    var p = projection(pts), geo = fond.geo;
    var svg = contours(geo.monde, p, true);
    Object.keys(geo.pays).forEach(function (id) { svg += contours(geo.pays[id], p, false); });
    var points = [], zones = [], categories = ["served", "quarantine", "refused", "outside"];
    pts.forEach(function (c) {
      var x = p.x(c.lon), y = p.y(c.lat), cat = categorie(c), label = esc(titre(c));
      if (cat === "unknown" && categories.indexOf(cat) < 0) { categories.push(cat); }
      if (Number.isFinite(rayon) && rayon > 0) {
        zones.push('<circle cx="' + x + '" cy="' + y + '" r="' + arr(rayon * p.metre) +
          '" fill="var(--ink)" fill-opacity=".06" stroke="var(--mut)" stroke-dasharray="4 4"/>');
      }
      points.push('<g transform="translate(' + x + ' ' + y + ')"><g class="mk" role="button" tabindex="0" data-mot-tile="' +
        c.tile + '" stroke="var(--p)" stroke-width="2" aria-label="' + label + '"><title>' + label +
        '</title><circle r="17" stroke="none" fill="transparent"/>' + glyphe(cat) + "</g></g>");
    });
    var legende = categories.map(function (k) {
      return '<span><svg width="20" height="20" viewBox="-15 -15 30 30" aria-hidden="true">' + glyphe(k) + "</svg>" + legendes[k] + "</span>";
    }).join("");
    return '<div class="mot-fond" data-zoom-cadre><svg data-zoom="moteurs" viewBox="0 0 960 480" role="group" aria-label="' +
      legendes.map + '">' + svg + zones.join("") + points.join("") + "</svg>" + Vigie.zoomBoutons(lg) +
      '</div><div class="mot-legende">' + legende + "</div>" +
      (geo.monde ? "" : '<p class="mot-note">' + legendes.noBackground + "</p>");
  }
  return { charger: charger, dessiner: dessiner };
})(VR);
