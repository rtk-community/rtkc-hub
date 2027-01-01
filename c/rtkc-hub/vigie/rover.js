// SPDX-License-Identifier: AGPL-3.0-or-later
// Rover web (page /rover du hub, design Vigie) : choix de la base, corrections par la passerelle
// WebSocket du hub, récepteur relié par USB (câble OTG), Bluetooth classique ou Bluetooth basse
// consommation (rover-liaisons.js), hauteur d'instrument, relevé de points moyennés et exports.
//
// Les fonctions pures (RoverCore) sont celles de crates/hub/static/rover-app.js, à l'identique :
// scripts/rover-pwa-check.mjs les essaie sur les deux copies. L'interface, elle, écrit dans la page
// Vigie rendue par le hub C (identifiants « rv-… »), en français ou en anglais selon <html lang>.
//
// Vie privée : la position du récepteur reste dans le navigateur (affichage, points gardés dans
// localStorage). Elle ne sort que vers le caster du hub, pendant les corrections (phrase GGA), et,
// arrondie à 1e-4°, dans le corps de la demande de conseil (jamais dans l'adresse).
"use strict";

(function (global) {
  // ------------------------------------------------------------------------- fonctions pures

  /** Somme de contrôle NMEA (XOR des caractères entre « $ » et « * »), en hexadécimal. */
  function nmeaChecksum(body) {
    let c = 0;
    for (let i = 0; i < body.length; i++) c ^= body.charCodeAt(i);
    return c.toString(16).toUpperCase().padStart(2, "0");
  }

  /** Phrase NMEA vérifiée : { talker, type, fields } ou null. */
  function parseNmea(line) {
    const l = line.trim();
    if (!l.startsWith("$")) return null;
    const star = l.lastIndexOf("*");
    if (star < 0 || star + 3 > l.length) return null;
    const body = l.slice(1, star);
    if (nmeaChecksum(body) !== l.slice(star + 1, star + 3).toUpperCase()) return null;
    const fields = body.split(",");
    const head = fields[0];
    if (head.length < 5) return null;
    return { talker: head.slice(0, 2), type: head.slice(2), fields };
  }

  function degMin(v, hemi, degDigits) {
    if (!v) return null;
    const d = parseFloat(v.slice(0, degDigits));
    const m = parseFloat(v.slice(degDigits));
    if (!isFinite(d) || !isFinite(m)) return null;
    const x = d + m / 60;
    return hemi === "S" || hemi === "W" ? -x : x;
  }

  const QUALITY = {
    0: "aucune", 1: "autonome", 2: "différentielle", 3: "PPS", 4: "RTK fixe",
    5: "RTK flottant", 6: "estimée", 7: "manuelle", 8: "simulation",
  };

  /** GGA → position, qualité, satellites, HDOP, altitude, âge des corrections. */
  function parseGga(p) {
    const f = p.fields;
    if (f.length < 15) return null;
    const q = parseInt(f[6], 10);
    return {
      time: f[1],
      lat: degMin(f[2], f[3], 2),
      lon: degMin(f[4], f[5], 3),
      quality: isFinite(q) ? q : 0,
      label: QUALITY[q] || "inconnue",
      sats: parseInt(f[7], 10) || 0,
      hdop: parseFloat(f[8]) || null,
      alt: f[9] !== "" ? parseFloat(f[9]) : null,
      geoid: f[11] !== "" ? parseFloat(f[11]) : null,
      age: f[13] !== "" ? parseFloat(f[13]) : null,
    };
  }

  /** GST → écarts-types (m) en latitude, longitude, altitude. */
  function parseGst(p) {
    const f = p.fields;
    if (f.length < 9) return null;
    const n = (x) => (x !== "" && isFinite(parseFloat(x)) ? parseFloat(x) : null);
    return { sLat: n(f[6]), sLon: n(f[7]), sAlt: n(f[8]) };
  }

  /** Découpe un flux mêlé (NMEA, RTCM, UBX) en phrases NMEA complètes. */
  class LineSplitter {
    constructor() { this.buf = ""; }
    push(bytes) {
      // Octets non ASCII remplacés : ils ne peuvent appartenir à une phrase NMEA.
      let s = "";
      for (const b of bytes) s += b >= 0x20 && b < 0x7f ? String.fromCharCode(b) : b === 10 ? "\n" : "\u0000";
      this.buf += s;
      const out = [];
      let i;
      while ((i = this.buf.indexOf("\n")) >= 0) {
        const line = this.buf.slice(0, i);
        this.buf = this.buf.slice(i + 1);
        const d = line.lastIndexOf("$");
        if (d >= 0) out.push(line.slice(d).replace(/\u0000/g, ""));
      }
      if (this.buf.length > 4096) this.buf = this.buf.slice(-1024);
      return out;
    }
  }

  /** Distance (km) sur la sphère. */
  function distanceKm(lat1, lon1, lat2, lon2) {
    const r = Math.PI / 180;
    const a = Math.sin(((lat2 - lat1) * r) / 2) ** 2 +
      Math.cos(lat1 * r) * Math.cos(lat2 * r) * Math.sin(((lon2 - lon1) * r) / 2) ** 2;
    return 2 * 6371 * Math.asin(Math.min(1, Math.sqrt(a)));
  }

  /** Bases utilisables triées par distance (approximative : position publique à 0,01°). */
  function sortBases(bases, lat, lon) {
    return bases
      .filter((b) => b.approx && isFinite(b.approx.lat) && isFinite(b.approx.lon))
      .map((b) => ({ ...b, km: lat == null ? null : distanceKm(lat, lon, b.approx.lat, b.approx.lon) }))
      .sort((a, b) => (a.km == null ? 0 : a.km) - (b.km == null ? 0 : b.km) || a.mountpoint.localeCompare(b.mountpoint));
  }

  function pad(n, w) { return String(n).padStart(w, "0"); }

  /**
   * GGA tirée d'une position du navigateur, pour l'aiguillage NEAR ou VBS quand aucun récepteur
   * n'est relié : qualité 1, sans satellites.
   */
  function ggaFromPosition(lat, lon, alt, date) {
    const d = date || new Date();
    const t = pad(d.getUTCHours(), 2) + pad(d.getUTCMinutes(), 2) + pad(d.getUTCSeconds(), 2) + ".00";
    const la = Math.abs(lat), lo = Math.abs(lon);
    const laD = Math.floor(la), loD = Math.floor(lo);
    const laM = ((la - laD) * 60).toFixed(5).padStart(8, "0");
    const loM = ((lo - loD) * 60).toFixed(5).padStart(8, "0");
    const body = "GPGGA," + t + "," + pad(laD, 2) + laM + "," + (lat < 0 ? "S" : "N") + "," +
      pad(loD, 3) + loM + "," + (lon < 0 ? "W" : "E") + ",1,00,9.9," + (alt || 0).toFixed(1) + ",M,0.0,M,,";
    return "$" + body + "*" + nmeaChecksum(body);
  }

  /** Attente avant la reconnexion n (contrat R11 : repli exponentiel borné, avec aléa). */
  function backoffSeconds(n, rnd, code) {
    if (code === "mountpoint_unknown") return 300;
    if (code === "unauthorized" || code === "token_revoked") return 600;
    const base = Math.min(60, 2 ** Math.min(n, 6));
    return Math.max(2, Math.ceil(base * (0.5 + (rnd == null ? Math.random() : rnd) / 2)));
  }

  /** Raison de fermeture de la passerelle (texte JSON {code}) en clair. */
  function closeCode(reason) {
    let code = "";
    try { code = JSON.parse(reason || "{}").code || ""; } catch (e) { code = reason || ""; }
    return code;
  }

  function closeReason(reason, en) {
    const code = closeCode(reason);
    const text = {
      caster_closed: "flux fermé par la base",
      caster_silent: "aucune donnée depuis 30 s",
      caster_unavailable: "source indisponible",
      caster_refused: en ? "unexpected answer from the source" : "réponse inattendue de la source",
      invalid_message: "message invalide",
      unauthorized: "accès refusé",
      token_revoked: "autorisation retirée",
      ticket_invalid: "ticket refusé ou expiré",
      mountpoint_unknown: "point de montage inconnu",
      quota_exceeded: "passerelle saturée",
      upstream_closed: "flux de la base interrompu",
      gga_required: "position (GGA) attendue par le hub",
      idle: "aucune donnée depuis 30 s",
    }[code];
    return text || code || "fermeture";
  }

  function ellipsoidHeight(g) {
    return Number.isFinite(g.alt) && Number.isFinite(g.geoid) ? g.alt + g.geoid : null;
  }

  /** Rang d'une qualité GGA, du meilleur au pire : fixe, flottant, différentielle, autonome. */
  function qualityRank(q) {
    return { 4: 5, 5: 4, 2: 3, 1: 2 }[q] || 1;
  }

  /**
   * Point relevé : moyenne des époques (une époque = une GGA, avec la GST la plus récente),
   * ramenée au sol par la hauteur d'instrument (du point au sol au centre de phase de l'antenne,
   * canne verticale). Écarts-types empiriques en est, nord, haut (m), qualité la plus faible
   * rencontrée et part des époques fixées.
   */
  function averagePoint(samples, hi) {
    const n = samples.length;
    if (!n) return null;
    const h0 = isFinite(hi) ? hi : 0;
    const mean = (f) => samples.reduce((s, x) => s + f(x), 0) / n;
    const lat = mean((x) => x.lat);
    const lon = mean((x) => x.lon);
    // Une séparation du géoïde absente ne vaut pas zéro.
    const alts = samples.map((x) => x.alt).filter(Number.isFinite);
    const heights = samples.map(ellipsoidHeight).filter(Number.isFinite);
    const average = (values) => values.length ? values.reduce((a, b) => a + b, 0) / values.length : null;
    const hEll = average(heights), alt = average(alts);
    const r = Math.PI / 180, R = 6378137;
    const sd = (f) => (n < 2 ? null : Math.sqrt(samples.reduce((s, x) => s + f(x) ** 2, 0) / (n - 1)));
    const worst = samples.reduce((w, x) => (qualityRank(x.quality) < qualityRank(w) ? x.quality : w), samples[0].quality);
    const gst = samples.filter((x) => x.sLat != null && x.sLon != null);
    const gstV = samples.filter((x) => x.sAlt != null);
    const ages = samples.filter((x) => x.age != null).map((x) => x.age);
    return {
      lat, lon, h_ell: hEll == null ? null : hEll - h0, alt: alt == null ? null : alt - h0, hi: h0, n,
      fixed_ratio: samples.filter((x) => x.quality === 4).length / n,
      quality: QUALITY[worst] || "inconnue",
      sd_e: sd((x) => (x.lon - lon) * r * R * Math.cos(lat * r)),
      sd_n: sd((x) => (x.lat - lat) * r * R),
      sd_u: heights.length < 2 ? null
        : Math.sqrt(heights.reduce((s, h) => s + (h - hEll) ** 2, 0) / (heights.length - 1)),
      sigma_h: gst.length ? gst.reduce((s, x) => s + Math.hypot(x.sLat, x.sLon), 0) / gst.length : null,
      sigma_v: gstV.length ? gstV.reduce((s, x) => s + x.sAlt, 0) / gstV.length : null,
      sats: mean((x) => x.sats || 0),
      age_max: ages.length ? Math.max(...ages) : null,
    };
  }

  function num(v, d) {
    return v == null || !isFinite(v) ? "" : Number(v).toFixed(d);
  }

  /** Cellule CSV (séparateur « ; ») ; un texte commençant par = + - @ est neutralisé pour les tableurs. */
  function csvCell(v, text) {
    let s = v == null ? "" : String(v);
    if (text && /^[=+\-@]/.test(s)) s = "'" + s;
    return /[;"\r\n]/.test(s) ? '"' + s.replace(/"/g, '""') + '"' : s;
  }

  const CSV_HEAD = [
    "nom", "code", "date_utc", "latitude", "longitude", "h_ellipsoide_m", "altitude_m",
    "hauteur_instrument_m", "epoques", "fixe_pct", "qualite", "ecart_type_e_m", "ecart_type_n_m",
    "ecart_type_u_m", "sigma_plan_m", "sigma_haut_m", "satellites", "age_corrections_max_s", "base",
  ];

  /** Points relevés en CSV (UTF-8, « ; », fins de ligne CRLF), lisible par un tableur ou QGIS. */
  function pointsCsv(points) {
    const rows = points.map((p) => [
      csvCell(p.name, true), csvCell(p.code, true), csvCell(p.time), num(p.lat, 9), num(p.lon, 9),
      num(p.h_ell, 3), num(p.alt, 3), num(p.hi, 3), p.n, num(100 * p.fixed_ratio, 0), csvCell(p.quality),
      num(p.sd_e, 3), num(p.sd_n, 3), num(p.sd_u, 3), num(p.sigma_h, 3), num(p.sigma_v, 3), num(p.sats, 1),
      num(p.age_max, 1), csvCell(p.base, true),
    ].join(";"));
    return [CSV_HEAD.join(";"), ...rows].join("\r\n") + "\r\n";
  }

  /** Points relevés en GeoJSON (longitude, latitude, hauteur ellipsoïdale du point au sol). */
  function pointsGeoJson(points) {
    const round = (v, d) => (v == null || !isFinite(v) ? null : Number(Number(v).toFixed(d)));
    return JSON.stringify({
      type: "FeatureCollection",
      features: points.map((p) => ({
        type: "Feature",
        geometry: {
          type: "Point",
          coordinates: [round(p.lon, 9), round(p.lat, 9), ...(Number.isFinite(p.h_ell) ? [round(p.h_ell, 3)] : [])],
        },
        properties: {
          nom: p.name || "", code: p.code || "", date_utc: p.time, h_ellipsoide_m: round(p.h_ell, 3),
          altitude_m: round(p.alt, 3), hauteur_instrument_m: round(p.hi, 3), epoques: p.n,
          fixe_pct: Math.round(100 * p.fixed_ratio), qualite: p.quality, ecart_type_e_m: round(p.sd_e, 3),
          ecart_type_n_m: round(p.sd_n, 3), ecart_type_u_m: round(p.sd_u, 3), sigma_plan_m: round(p.sigma_h, 3),
          sigma_haut_m: round(p.sigma_v, 3), satellites: round(p.sats, 1), age_corrections_max_s: round(p.age_max, 1),
          base: p.base || "",
        },
      })),
    }, null, 1) + "\n";
  }

  /** Nombre affiché à la française, sans espace insécable (les essais comparent le texte). */
  function frNombre(v, d) {
    return Number(v).toFixed(d).replace(".", ",");
  }

  /**
   * Texte d'implantation, mêmes mots que l'écran Android : distance, gisement,
   * écarts nord et est, remblai ou déblai. `quality` autre que `fixed` ajoute l'avertissement.
   */
  function texteImplantation(distance, gisement, de, dn, dalt, quality) {
    const decimals = distance < 10 ? 3 : 2;
    const nord = dn >= 0 ? "au nord" : "au sud";
    const est = de >= 0 ? "à l'est" : "à l'ouest";
    let sol = "";
    if (dalt != null && isFinite(dalt)) {
      sol = dalt >= 0 ? ", remblai " + frNombre(dalt, 2) + " m" : ", déblai " + frNombre(-dalt, 2) + " m";
    }
    const alerte = quality && quality !== "fixed" ? " Attention : la position n'est pas fixe." : "";
    return frNombre(distance, decimals) + " m, gisement " + frNombre(gisement, 1) + "°, "
      + frNombre(Math.abs(dn), 2) + " m " + nord + ", "
      + frNombre(Math.abs(de), 2) + " m " + est + sol + "." + alerte;
  }

  /** Gisement (degrés, nord puis est) et distance entre deux points d'une grille, en mètres. */
  function gisementDistance(e1, n1, e2, n2) {
    const de = e2 - e1;
    const dn = n2 - n1;
    let gisement = Math.atan2(de, dn) * 180 / Math.PI;
    if (gisement < 0) gisement += 360;
    return { distance: Math.hypot(de, dn), gisement, de, dn };
  }

  /**
   * Intersection de deux droites. `null` si une droite est un point ou si elles sont parallèles.
   * L'altitude, quand les deux extrémités de la première droite en ont une, est interpolée le long d'elle.
   */
  function intersection(a1, a2, b1, b2) {
    const dxa = a2.e - a1.e, dna = a2.n - a1.n;
    const dxb = b2.e - b1.e, dnb = b2.n - b1.n;
    const la = Math.hypot(dxa, dna), lb = Math.hypot(dxb, dnb);
    const det = dxa * dnb - dna * dxb;
    // Seuil angulaire : |sin| = |det| / (la·lb). Une droite longue ne change pas le seuil.
    if (la < 1e-6 || lb < 1e-6 || Math.abs(det) < 1e-3 * la * lb) return null;
    const t = ((b1.e - a1.e) * dnb - (b1.n - a1.n) * dxb) / det;
    const s = ((b1.e - a1.e) * dna - (b1.n - a1.n) * dxa) / det;
    const p = { e: a1.e + dxa * t, n: a1.n + dna * t, t, s };
    p.angle = Math.abs(Math.atan2(det, dxa * dxb + dna * dnb)) * 180 / Math.PI;
    if (a1.alt != null && a2.alt != null && isFinite(a1.alt) && isFinite(a2.alt)) {
      p.alt = a1.alt + (a2.alt - a1.alt) * t;
    }
    return p;
  }

  /** Première ligne = noms de colonnes. Séparateur `;` s'il apparaît, sinon `,`. */
  function importCsv(texte, colonneE, colonneN, colonneNom, colonneAlt) {
    const lignes = String(texte).replace(/^\uFEFF/, "").split(/\r?\n/).filter((l) => l.trim());
    if (lignes.length < 2) return [];
    const sep = lignes[0].includes(";") ? ";" : ",";
    const entete = lignes[0].split(sep).map((c) => c.trim().toLowerCase());
    const ie = entete.indexOf(colonneE.toLowerCase());
    const inn = entete.indexOf(colonneN.toLowerCase());
    const inom = colonneNom ? entete.indexOf(colonneNom.toLowerCase()) : -1;
    const ialt = colonneAlt ? entete.indexOf(colonneAlt.toLowerCase()) : -1;
    if (ie < 0 || inn < 0) return [];
    const points = [];
    for (const ligne of lignes.slice(1)) {
      const c = ligne.split(sep);
      const e = Number(String(c[ie] || "").trim().replace(",", "."));
      const n = Number(String(c[inn] || "").trim().replace(",", "."));
      if (!isFinite(e) || !isFinite(n)) continue;
      const p = { e, n, name: inom >= 0 ? (c[inom] || "").trim() : "" };
      if (ialt >= 0 && c[ialt] && c[ialt].trim()) {
        const a = Number(c[ialt].trim().replace(",", "."));
        if (isFinite(a)) p.alt = a;
      }
      points.push(p);
    }
    return points;
  }

  function xmlTexte(s) {
    return String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
  }

  /** KML 2.2 des points qui ont une latitude et une longitude. Les photos restent dans `pieces`. */
  function pointsKml(points) {
    const marks = points.filter((p) => isFinite(p.lat) && isFinite(p.lon)).map((p) => {
      const alt = Number.isFinite(p.alt) ? "," + p.alt : "";
      return "  <Placemark><name>" + xmlTexte(p.name || "") + "</name><Point><coordinates>"
        + p.lon + "," + p.lat + alt + "</coordinates></Point></Placemark>";
    }).join("\n");
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document>\n"
      + marks + "\n</Document></kml>\n";
  }

  /**
   * DXF ASCII R12 dans un plan local autour du premier point (mètres), pas en Lambert-93 :
   * le navigateur n'embarque pas la projection de l'IGN. L'application Android, elle, exporte le Lambert.
   */
  function pointsDxf(points) {
    const utiles = points.filter((p) => isFinite(p.lat) && isFinite(p.lon));
    if (!utiles.length) return "";
    const lat0 = utiles[0].lat * Math.PI / 180;
    const mLon = 111320 * Math.cos(lat0);
    const corps = utiles.map((p) => {
      const e = ((p.lon - utiles[0].lon) * mLon).toFixed(3);
      const n = ((p.lat - utiles[0].lat) * 111320).toFixed(3);
      return "0\nPOINT\n8\nPOINTS\n10\n" + e + "\n20\n" + n + "\n";
    }).join("");
    return "0\nSECTION\n2\nENTITIES\n" + corps + "0\nENDSEC\n0\nEOF\n";
  }

  /** Photos jointes, renvoyées à part pour ne pas les perdre à l'export. */
  function pointsPieces(points) {
    return points.filter((p) => p.photo && p.photo.nom && p.photo.contenu_base64).map((p) => ({
      nom: p.photo.nom, contenu_base64: p.photo.contenu_base64,
    }));
  }

  global.RoverCore = {
    nmeaChecksum, parseNmea, parseGga, parseGst, LineSplitter, distanceKm, sortBases,
    ggaFromPosition, backoffSeconds, closeReason, QUALITY, qualityRank, averagePoint,
    pointsCsv, pointsGeoJson, csvCell,
    texteImplantation, gisementDistance, intersection, importCsv, pointsKml, pointsDxf, pointsPieces,
  };


  // ------------------------------------------------------------------------- interface Vigie
  if (typeof document === "undefined") return;

  const $ = (id) => document.getElementById(id);
  const API = "/api/v1/rover";
  const L = global.RoverLinks;
  const EN = (document.documentElement.lang || "").slice(0, 2) === "en";
  const t = (fr, en) => (EN ? en : fr);
  const LOCALE = EN ? "en-GB" : "fr-FR";
  /** Qualités GGA affichées (RoverCore.QUALITY reste en français : c'est ce que gardent les points). */
  const QUALITY_EN = {
    "aucune": "none", "autonome": "standalone", "différentielle": "differential", "PPS": "PPS",
    "RTK fixe": "RTK fixed", "RTK flottant": "RTK float", "estimée": "estimated", "manuelle": "manual",
    "simulation": "simulation", "inconnue": "unknown",
  };
  const qual = (fr) => (EN ? QUALITY_EN[fr] || fr : fr);
  const nbr = (v, d) => (EN ? Number(v).toFixed(d) : frNombre(v, d));

  const S = {
    kinds: [], link: null, linkKind: null, linkRef: null, linkWanted: false, relinkTimer: null,
    relinkAttempts: 0, opening: false, splitter: new LineSplitter(), rxBytes: 0,
    ws: null, wsTour: 0, ouvert: 0, mount: null, wanted: false, attempts: 0, retryTimer: null, ggaTimer: null,
    bytesIn: 0, bytesOut: 0, dropped: 0, lastRtcm: 0, writeErrAt: 0,
    gga: null, ggaAt: 0, positionAt: 0, repriseAt: 0, ggaLine: null, gst: null, bases: [], advice: null, browserPos: null,
    survey: null, points: [], wakeLock: null, clearArmed: null,
  };

  // --- briques du gabarit Vigie (même balisage que publiques_vigie.c)
  const TONS = {
    ok: ["var(--ok)", "var(--okt)", '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>'],
    warn: ["var(--warn)", "var(--warnt)", '<path d="M12 3.5 22 20H2z"/><path d="M12 10v4.5M12 17.2v.3"/>'],
    err: ["var(--err)", "var(--errt)",
      '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>'],
    mut: ["var(--ink2)", "var(--ink2)", '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.500 2"/>'],
  };
  const esc = (s) => String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/"/g, "&quot;");

  /** Pastille d'état (mh_pubv_pastille) dans le conteneur `id`, sans rien redessiner si rien ne change. */
  function pastille(id, ton, texte) {
    const el = $(id);
    const k = TONS[ton] ? ton : "mut";
    const cle = k + "\u0000" + texte;
    if (el.dataset.etat === cle) return;
    el.dataset.etat = cle;
    const [col, txt, ico] = TONS[k];
    el.innerHTML = '<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;' +
      "border:1px solid color-mix(in srgb," + col + " 33%,transparent);background:color-mix(in srgb," + col +
      " 10%,transparent);color:" + txt + ';font-size:12.500px;font-weight:600;white-space:nowrap">' +
      '<svg aria-hidden="true" width="14" height="14" viewBox="0 0 24 24" fill="none" stroke="' + col +
      '" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + ico + "</svg>" +
      esc(texte) + "</span>";
  }

  /** Bandeau d'état (role=status) : ton et phrase. */
  function bandeau(ton, texte) {
    const b = $("rv-bandeau");
    const k = TONS[ton] ? ton : "warn";
    // Ton de départ écrit par le hub : avertissement. Le style n'est réécrit qu'à un changement de ton.
    if ((b.dataset.ton || "warn") !== k) {
      const [col, , ico] = TONS[k];
      b.dataset.ton = k;
      b.style.borderColor = "color-mix(in srgb," + col + " 45%,transparent)";
      b.style.background = "color-mix(in srgb," + col + " 10%,transparent)";
      const svg = b.querySelector("svg");
      svg.setAttribute("stroke", col);
      svg.innerHTML = ico;
    }
    if ($("rv-bandeau-texte").textContent !== texte) $("rv-bandeau-texte").textContent = texte;
  }

  /** Bouton actif ou non (aria-disabled : il reste lisible et atteignable au clavier). */
  function actif(id, oui) {
    const el = $(id);
    if (oui) el.removeAttribute("aria-disabled");
    else el.setAttribute("aria-disabled", "true");
  }
  const inactif = (id) => $(id).getAttribute("aria-disabled") === "true";
  /** Clic sur un bouton, ignoré quand il est inactif. */
  function clic(id, fn) {
    $(id).addEventListener("click", (e) => {
      if (inactif(id)) { e.preventDefault(); return; }
      fn(e);
    });
  }

  function load(key, def) {
    try {
      const v = localStorage.getItem(key);
      return v == null ? def : v;
    } catch (e) {
      return def;
    }
  }

  function save(key, v) {
    try { localStorage.setItem(key, v); } catch (e) { /* stockage refusé : réglage non gardé */ }
  }

  function log(msg) {
    const li = document.createElement("li");
    li.style.padding = "4px 0";
    li.textContent = new Date().toLocaleTimeString(LOCALE) + " — " + msg;
    const ul = $("rv-journal");
    ul.prepend(li);
    while (ul.children.length > 40) ul.lastChild.remove();
  }

  const errText = (e) => (e && e.message) || String(e);

  function token() { return load("rover_token", "").trim(); }

  async function api(path, opts) {
    const h = { Accept: "application/json" };
    if (token()) h.Authorization = "Bearer " + token();
    const r = await fetch(API + path, { ...(opts || {}), headers: { ...h, ...((opts || {}).headers || {}) } });
    const j = await r.json().catch(() => ({}));
    if (!r.ok) throw new Error((j.error && (j.error.message || j.error.code)) || "HTTP " + r.status);
    return j;
  }

  // --- Mon compte NTRIP : identifiants envoyés dans le corps, jamais gardés.
  async function moiAppel(path, body) {
    const r = await fetch("/api/v1" + path, {
      method: "POST", headers: { Accept: "application/json", "Content-Type": "application/json" },
      body: JSON.stringify(body), cache: "no-store",
    });
    const j = await r.json().catch(() => ({}));
    if (r.status === 404) throw new Error(t("l'espace « Mon compte » n'est pas ouvert sur ce service", "the “My account” space is not open on this service"));
    if (r.status === 401) throw new Error(t("identifiant ou mot de passe incorrect", "wrong username or password"));
    if (r.status === 403) throw new Error(t("compte suspendu ou expiré : voyez avec le service", "account suspended or expired: ask the service"));
    if (r.status === 429) throw new Error(t("trop d'essais : réessayez dans ", "too many attempts: try again in ") + (j.retry_after_s || 60) + " s");
    if (!r.ok) throw new Error((typeof j.error === "string" ? j.error : j.error && (j.error.message || j.error.code)) || "HTTP " + r.status);
    return j;
  }

  function moiIdents() {
    return { username: $("rv-moi-nom").value.trim(), password: $("rv-moi-mdp").value };
  }

  async function moiVoir() {
    const ul = $("rv-moi-cx");
    ul.replaceChildren();
    try {
      const j = await moiAppel("/rover-self/account", moiIdents());
      const a = j.account || {};
      const etat = (EN ? { active: "active", suspended: "suspended", expired: "expired" }
        : { active: "actif", suspended: "suspendu", expired: "expiré" })[a.state] || a.state;
      $("rv-moi-etat").textContent = t("Compte ", "Account ") + a.username + " : " + etat
        + t(" · bases : ", " · bases: ") + (a.all_mounts ? t("toutes", "all") : (a.mounts || []).join(", ") || t("aucune", "none"))
        + t(" · fin : ", " · ends: ") + (a.expires_at ? new Date(a.expires_at).toLocaleDateString(LOCALE) : t("aucune", "never"))
        + t(" · connexions gardées ", " · connections kept ") + j.retention_days + t(" jours", " days");
      for (const c of j.connections || []) {
        const li = document.createElement("li");
        li.textContent = new Date(c.started_at).toLocaleString(LOCALE) + " — " + (c.mountpoint || "?")
          + ", " + Math.round(c.duration_s / 60) + " min, " + Math.round(c.sent_bytes / 1024) + t(" Kio", " KiB");
        ul.append(li);
      }
    } catch (e) {
      $("rv-moi-etat").textContent = errText(e);
    }
  }

  async function moiChanger() {
    const neuf = $("rv-moi-neuf").value;
    if (neuf.length < 8 || neuf.length > 128) {
      $("rv-moi-etat").textContent = t("nouveau mot de passe : 8 à 128 caractères", "new password: 8 to 128 characters");
      return;
    }
    try {
      const j = await moiAppel("/rover-self/password", { ...moiIdents(), new_password: neuf });
      $("rv-moi-mdp").value = "";
      $("rv-moi-neuf").value = "";
      $("rv-moi-etat").textContent = j.caster_reloaded
        ? t("Mot de passe changé : mettez-le à jour dans vos réglages NTRIP.", "Password changed: update it in your NTRIP settings.")
        : t("Mot de passe enregistré ; le caster le prendra sous peu.", "Password saved; the caster will take it shortly.");
    } catch (e) {
      $("rv-moi-etat").textContent = errText(e);
    }
  }

  function position() {
    if (S.gga && S.gga.lat != null && Date.now() - S.positionAt <= 30000) return { lat: S.gga.lat, lon: S.gga.lon, alt: S.gga.alt };
    if (S.browserPos) return { ...S.browserPos };
    return null;
  }

  // --- Bases et conseil
  async function loadBases() {
    try {
      const [j, meta] = await Promise.all([api("/bases"), fetch("/api/v1/meta").then(r => r.ok ? r.json() : null).catch(() => null)]);
      if (meta && meta.rover && meta.rover.ntrip) S.nearOff = meta.rover.ntrip.near_mountpoint === null;
      S.bases = j.bases || [];
      await loadAdvice();
    } catch (e) {
      log(t("bases : ", "bases: ") + errText(e));
    }
    renderBases();
  }

  /** Conseil du hub : position arrondie à 1e-4° (une dizaine de mètres), dans le corps (POST). */
  async function loadAdvice() {
    const p = position();
    if (!p) return;
    try {
      S.advice = await api("/advice", {
        method: "POST", headers: { "Content-Type": "application/json" },
        body: JSON.stringify({ lat: Number(p.lat.toFixed(4)), lon: Number(p.lon.toFixed(4)) }),
      });
    } catch (e) {
      S.advice = null;
      log(t("conseil : ", "advice: ") + errText(e));
    }
  }

  function renderBases() {
    const p = position();
    const sel = $("rv-base");
    const keep = sel.value || load("rover_base", "");
    sel.replaceChildren();
    const add = (value, text) => {
      const o = document.createElement("option");
      o.value = value;
      o.textContent = text;
      sel.appendChild(o);
    };
    const rec = S.advice && S.advice.recommended;
    if (rec && (!S.nearOff || rec.mountpoint !== "NEAR")) {
      add(rec.mountpoint, t("Conseillée : ", "Recommended: ") + rec.mountpoint +
        (rec.resolves_to && rec.resolves_to !== rec.mountpoint ? " (" + rec.resolves_to + ")" : "") +
        (rec.baseline_km != null ? ", " + rec.baseline_km + " km" : ""));
    }
    if (!S.nearOff) add("NEAR", t("Base la plus proche (NEAR, choisie par le caster)", "Nearest base (NEAR, chosen by the caster)"));
    for (const a of (S.advice && S.advice.alternatives) || []) {
      if (a.kind === "virtual" && (!S.nearOff || a.mountpoint !== "NEAR")) add(a.mountpoint, t("Base virtuelle (", "Virtual base (") + a.mountpoint + ")");
    }
    for (const b of sortBases(S.bases, p && p.lat, p && p.lon)) {
      const state = b.state === "active" && b.fresh ? "" : " — " + (b.fresh ? b.state : t("muette", "silent"));
      add(b.mountpoint, b.mountpoint + (b.km != null ? " — " + b.km.toFixed(1) + " km" : "") + state);
    }
    if (S.nearOff && keep === "NEAR") {
      add("", t("Choisissez une base", "Choose a base"));
      sel.value = "";
      $("rv-conseil").textContent = t("NEAR est éteint sur ce hub. Choisissez une base.", "NEAR is off on this hub. Choose a base.");
      return;
    }
    if (keep && [...sel.options].some((o) => o.value === keep)) sel.value = keep;
    const w = (S.advice && S.advice.warnings) || [];
    $("rv-conseil").textContent = w.includes("out_of_coverage") ? t("Hors de la zone couverte par le réseau.", "Outside the area covered by the network.") :
      w.includes("long_baseline") ? t("Base éloignée : précision RTK réduite.", "Distant base: reduced RTK precision.") : "";
  }

  // --- Récepteur : liaison choisie comme dans GNSS Master (USB, Bluetooth classique, BLE)
  function setupLinkKinds() {
    const pf = L.platform(navigator, window.isSecureContext);
    const sel = $("rv-type");
    sel.replaceChildren();
    S.kinds = L.linkKinds(pf);
    for (const k of S.kinds) {
      const o = document.createElement("option");
      o.value = k.id;
      o.textContent = k.label + (k.ok ? "" : t(" (indisponible ici)", " (not available here)"));
      o.disabled = !k.ok;
      sel.appendChild(o);
    }
    const saved = load("rover_link", "");
    const first = S.kinds.find((k) => k.ok);
    if (saved && S.kinds.some((k) => k.id === saved && k.ok)) sel.value = saved;
    else if (first) sel.value = first.id;
    if (!pf.secure) {
      $("rv-non-sur").hidden = false;
      $("rv-origine").textContent = location.origin;
    }
    const off = S.kinds.filter((k) => !k.ok);
    $("rv-liaison-note").textContent = pf.secure && off.length ? off.map((k) => k.label + " : " + k.why).join(" ; ") + "." : "";
    onKindChange();
  }

  function currentKind() {
    return S.kinds.find((k) => k.id === $("rv-type").value) || null;
  }

  function onKindChange() {
    const k = currentKind();
    $("rv-ble-opts").hidden = !k || k.id !== "ble";
    $("rv-debit").parentElement.hidden = !!k && k.id === "ble";
    if (k) save("rover_link", k.id);
    renderLink();
  }

  function renderLink() {
    if (S.link) pastille("rv-rx-etat", "ok", t("relié", "linked"));
    else if (S.linkWanted) {
      if (!S.relinkTimer) pastille("rv-rx-etat", "warn", t("reprise…", "resuming…"));
    } else pastille("rv-rx-etat", "mut", t("non relié", "not linked"));
    $("rv-rx-nom").textContent = S.link ? S.link.label : "";
    const k = currentKind();
    actif("rv-relier", !S.link && !S.opening && !!k && k.ok);
    actif("rv-detacher", !!S.link || S.linkWanted);
    $("rv-type").disabled = !!S.link || S.linkWanted;
    renderBandeau();
  }

  async function connectReceiver() {
    const k = currentKind();
    if (!k || !k.ok) return;
    // Le navigateur ouvre sa propre fenêtre de choix (port série, Bluetooth) : le dire, la page ne
    // pouvant pas la montrer elle-même.
    log(t("choisissez le récepteur dans la fenêtre du navigateur…", "choose the receiver in the browser window…"));
    let link;
    try {
      link = await L.requestLink(k.id, { all: $("rv-ble-tous").checked, chunk: parseInt($("rv-ble-paquet").value, 10) });
    } catch (e) {
      // NotFoundError : choix annulé par l'utilisateur.
      if (!e || e.name !== "NotFoundError") log(t("récepteur : ", "receiver: ") + errText(e));
      return;
    }
    S.linkKind = k.id;
    S.linkWanted = true;
    S.relinkAttempts = 0;
    if (!(await openLink(link))) {
      S.linkWanted = false;
      renderLink();
    }
  }

  async function openLink(link) {
    const baud = parseInt($("rv-debit").value, 10);
    S.opening = true;
    renderLink();
    try {
      await link.open(baud);
    } catch (e) {
      log(t("récepteur : ", "receiver: ") + errText(e));
      return false;
    } finally {
      S.opening = false;
    }
    if (!S.linkWanted) {
      await link.close(t("détaché", "detached"));
      return false;
    }
    S.link = link;
    S.linkRef = link.ref();
    S.relinkAttempts = 0;
    S.splitter = new LineSplitter();
    link.onData = (bytes) => {
      S.rxBytes += bytes.length;
      for (const line of S.splitter.push(bytes)) onNmea(line);
    };
    link.onClose = (reason) => {
      if (S.link === link) S.link = null;
      log(t("récepteur : ", "receiver: ") + reason);
      if (S.linkWanted) scheduleRelink();
      renderLink();
      keepAwake();
    };
    log(t("récepteur relié : ", "receiver linked: ") + link.label + (link.kind === "ble" ? "" : ", " + baud + t(" bauds", " baud")));
    renderLink();
    keepAwake();
    return true;
  }

  /** Reprise de la liaison perdue, sans nouvelle demande à l'utilisateur (appareil déjà autorisé). */
  function scheduleRelink(now) {
    clearTimeout(S.relinkTimer);
    S.relinkTimer = null;
    if (!S.linkWanted || S.link || S.opening) return;
    const s = now ? 0 : Math.min(30, 2 + 2 * S.relinkAttempts++);
    pastille("rv-rx-etat", "warn", s ? t("reprise dans ", "resuming in ") + s + " s" : t("reprise…", "resuming…"));
    S.relinkTimer = setTimeout(async () => {
      S.relinkTimer = null;
      if (!S.linkWanted || S.link || S.opening) return;
      let link = null;
      try { link = await L.findGranted(S.linkKind, S.linkRef); } catch (e) { link = null; }
      if (!link || !(await openLink(link))) scheduleRelink();
    }, s * 1000);
  }

  async function disconnectReceiver() {
    const wasWanted = S.linkWanted;
    S.linkWanted = false;
    clearTimeout(S.relinkTimer);
    S.relinkTimer = null;
    const l = S.link;
    S.link = null;
    if (l) await l.close(t("détaché", "detached"));
    else if (wasWanted) log(t("récepteur : reprise abandonnée", "receiver: resume abandoned"));
    renderLink();
    keepAwake();
  }

  function onNmea(line) {
    const p = parseNmea(line);
    if (!p) return;
    if (p.type === "GGA") {
      const g = parseGga(p);
      if (!g) return;
      const first = !S.gga || S.gga.lat == null;
      S.gga = g;
      S.ggaLine = g.lat != null && g.lon != null ? line.trim() : null;
      S.ggaAt = Date.now();
      S.positionAt = S.ggaLine ? S.ggaAt : 0;
      if (first && g.lat != null) loadAdvice().then(renderBases);
      if (S.survey && g.lat != null) surveyEpoch(g);
      renderFix();
    } else if (p.type === "GST") {
      S.gst = parseGst(p);
    }
  }

  function fmt(v, d) { return v == null || !isFinite(v) ? "—" : nbr(v, d); }

  /** Hauteur d'instrument (m) : du point au sol au centre de phase de l'antenne. */
  function instrumentHeight() {
    const v = parseFloat(String($("rv-hi").value).replace(",", "."));
    return isFinite(v) ? v : 0;
  }

  /** Distance approchée à la base choisie (position publique arrondie à 0,01°). */
  function baseDistance() {
    const g = S.gga;
    if (!g || g.lat == null || !S.wanted || !S.mount) return null;
    if (S.mount === "NEAR") {
      if (S.nearOff) return null;
      const near = sortBases(S.bases.filter((b) => b.state === "active" && b.fresh), g.lat, g.lon)[0];
      return near ? { mp: t("NEAR, sans doute ", "NEAR, probably ") + near.mountpoint, km: near.km } : null;
    }
    const b = S.bases.find((x) => x.mountpoint === S.mount);
    if (!b || !b.approx) return null;
    return { mp: S.mount, km: distanceKm(g.lat, g.lon, b.approx.lat, b.approx.lon) };
  }

  const NON = t("non renseigné", "not given");

  function renderFix() {
    const g = S.gga;
    const stale = !!g && Date.now() - S.ggaAt > 5000;
    if (!g) pastille("rv-fix", "mut", t("aucune position", "no position"));
    else if (stale) pastille("rv-fix", "err", t("muet", "silent"));
    else pastille("rv-fix", g.quality === 4 ? "ok" : g.quality === 5 || g.quality === 2 || g.quality === 1 ? "warn" : "err", qual(g.label));
    $("rv-lat").textContent = g && g.lat != null ? fmt(g.lat, 8) + "°" : NON;
    $("rv-lon").textContent = g && g.lon != null ? fmt(g.lon, 8) + "°" : NON;
    $("rv-sats").textContent = g ? g.sats + (g.hdop ? " (HDOP " + fmt(g.hdop, 1) + ")" : "") : NON;
    const hi = instrumentHeight();
    const ell = t(" m (ellipsoïde), ", " m (ellipsoid), "), alti = t(" m (altitude)", " m (altitude)");
    const hEll = g && ellipsoidHeight(g);
    function heights(offset) {
      if (!g || !Number.isFinite(g.alt)) return "—";
      return (hEll == null ? "" : fmt(hEll - offset, 3) + ell) + fmt(g.alt - offset, 3) + alti;
    }
    $("rv-alt").textContent = heights(0);
    $("rv-sol").textContent = heights(hi);
    const s = S.gst;
    $("rv-sigma").textContent = s && s.sLat != null
      ? t("plan ", "horizontal ") + fmt(Math.hypot(s.sLat, s.sLon), 3) + t(" m, haut ", " m, vertical ") + fmt(s.sAlt, 3) + " m" : "—";
    $("rv-age").textContent = g && g.age != null ? fmt(g.age, 1) + " s"
      : S.lastRtcm ? Math.round((Date.now() - S.lastRtcm) / 1000) + t(" s (reçues)", " s (received)") : "—";
    const d = baseDistance();
    $("rv-dist").textContent = d && d.km != null ? "≈ " + fmt(d.km, 1) + " km (" + d.mp + ")" : "—";
    $("rv-rx-octets").textContent = S.link ? S.rxBytes + t(" o reçus du récepteur", " B received from the receiver") : "";
    $("rv-base-nom").textContent = S.wanted && S.mount ? S.mount : t("aucune", "none");
    renderBandeau();
  }

  /** Phrase du bandeau : l'état réel de l'ensemble, dans l'ordre où l'utilisateur agit. */
  function renderBandeau() {
    const g = S.gga, fresh = !!g && Date.now() - S.ggaAt <= 5000;
    if (S.wanted && S.ws && S.ws.readyState === 1 && (!S.lastRtcm || Date.now() - S.lastRtcm >= 30000)) {
      bandeau("warn", t("En attente de données de ", "Waiting for data from ") + S.mount + ".");
    } else if (S.wanted && S.ws && S.ws.readyState === 1 && fresh && g.quality === 4) {
      bandeau("ok", t("Position RTK fixe, corrections de ", "RTK fixed position, corrections from ") + S.mount + ".");
    } else if (S.wanted && S.ws && S.ws.readyState === 1) {
      bandeau("ok", t("Corrections reçues de ", "Corrections received from ") + S.mount +
        (S.link ? "." : t(" ; aucun récepteur relié pour les utiliser.", "; no receiver linked to use them.")));
    } else if (S.wanted && S.repriseAt > Date.now()) {
      bandeau("warn", t("Nouvel essai dans ", "Next attempt in ") + Math.ceil((S.repriseAt - Date.now()) / 60000) + " min");
    } else if (S.wanted) {
      bandeau("warn", t("Corrections demandées à ", "Corrections requested from ") + S.mount + t(" : connexion en cours.", ": connecting."));
    } else if (S.link) {
      bandeau("warn", t("Récepteur relié ; corrections arrêtées : choisissez une base et recevez ses corrections.",
        "Receiver linked; corrections stopped: choose a base and get its corrections."));
    } else {
      bandeau("warn", t("Corrections arrêtées : reliez un récepteur, puis recevez les corrections d’une base. Vos points relevés restent dans ce téléphone.",
        "Corrections stopped: link a receiver, then get corrections from a base. The points you survey stay on this phone."));
    }
  }

  function renderBytes() {
    $("rv-octets").textContent = S.bytesIn + t(" o reçus, ", " B received, ") + S.bytesOut + t(" o transmis au récepteur", " B sent to the receiver") +
      (S.dropped ? ", " + S.dropped + t(" o abandonnés (liaison trop lente)", " B dropped (link too slow)") : "");
  }

  // --- Écran allumé pendant le travail (sinon Android met l'onglet en veille et coupe le flux)
  async function keepAwake() {
    const want = $("rv-eveil").checked && (!!S.link || S.wanted) && document.visibilityState === "visible";
    try {
      if (want && !S.wakeLock && navigator.wakeLock) {
        S.wakeLock = "demande";
        const lock = await navigator.wakeLock.request("screen");
        S.wakeLock = lock;
        lock.addEventListener("release", () => { if (S.wakeLock === lock) S.wakeLock = null; });
      } else if (!want && S.wakeLock && S.wakeLock !== "demande") {
        const lock = S.wakeLock;
        S.wakeLock = null;
        await lock.release();
      }
    } catch (e) {
      S.wakeLock = null; // refusé (économie d'énergie) : sans conséquence
    }
  }

  // --- Corrections (passerelle WebSocket)
  function renderCorrButton() {
    $("rv-corr").textContent = S.wanted ? t("Arrêter les corrections", "Stop corrections") : t("Recevoir les corrections", "Get corrections");
  }

  async function startCorrections() {
    if (!$("rv-base").value) return;
    S.wanted = true;
    S.attempts = 0;
    S.mount = $("rv-base").value;
    save("rover_base", S.mount);
    renderCorrButton();
    keepAwake();
    renderFix();
    await openWs();
  }

  function stopCorrections() {
    S.wsTour++;
    S.wanted = false;
    clearTimeout(S.retryTimer);
    clearInterval(S.ggaTimer);
    const ws = S.ws;
    S.ws = null;
    if (ws) ws.close(1000);
    renderCorrButton();
    pastille("rv-corr-etat", "mut", t("arrêtées", "stopped"));
    log(t("corrections arrêtées", "corrections stopped"));
    keepAwake();
    renderFix();
  }

  function sendGga() {
    if (!S.ws || S.ws.readyState !== 1) return;
    let line = Date.now() - S.positionAt <= 30000 ? S.ggaLine : null;
    if (!line && S.browserPos) line = ggaFromPosition(S.browserPos.lat, S.browserPos.lon, S.browserPos.alt);
    if (line) S.ws.send(line);
  }

  const CLOSE_EN = {
    "ticket refusé ou expiré": "ticket refused or expired", "point de montage inconnu": "unknown mountpoint",
    "passerelle saturée": "gateway full", "flux de la base interrompu": "base stream interrupted",
    "position (GGA) attendue par le hub": "position (GGA) expected by the hub", "aucune donnée depuis 30 s": "no data for 30 s",
    "fermeture": "closed", "flux fermé par la base": "base stream closed",
    "source indisponible": "source unavailable", "accès à la source refusé": "source access denied",
    "message invalide": "invalid message", "accès refusé": "access denied", "autorisation retirée": "authorization revoked",
  };

  async function openWs() {
    S.repriseAt = 0;
    if (!S.wanted) return;
    const tour = ++S.wsTour;
    let tk;
    try {
      tk = await api("/ws-ticket", { method: "POST" });
    } catch (e) {
      if (tour !== S.wsTour) return;
      log(t("ticket : ", "ticket: ") + errText(e));
      return retry();
    }
    if (!S.wanted || tour !== S.wsTour) return;
    // Adresse de la page, protocole « ws » au lieu de « http » (wss pour une page sécurisée)
    const proto = location.protocol.replace("http", "ws");
    const url = proto + "//" + location.host + API + "/ntrip/" + encodeURIComponent(S.mount) + "?ticket=" + encodeURIComponent(tk.ticket);
    // Sous-protocole donné par le hub avec le ticket (le hub C le donne toujours).
    const ws = tk.subprotocol ? new WebSocket(url, tk.subprotocol) : new WebSocket(url);
    ws.binaryType = "arraybuffer";
    S.ws = ws;
    pastille("rv-corr-etat", "warn", t("connexion…", "connecting…"));
    ws.onopen = () => {
      if (S.ws !== ws || tour !== S.wsTour) return ws.close(1000);
      S.lastRtcm = 0;
      S.ouvert = Date.now();
      pastille("rv-corr-etat", "warn", t("en attente de données", "waiting for data"));
      log(t("corrections : ", "corrections: ") + S.mount);
      sendGga();
      clearInterval(S.ggaTimer);
      S.ggaTimer = setInterval(sendGga, 5000);
      renderBandeau();
    };
    ws.onmessage = (ev) => {
      if (S.ws !== ws || tour !== S.wsTour) return ws.close(1000);
      if (typeof ev.data === "string") {
        // Événement du hub poussé dans la liaison : un constat, jamais un ordre.
        let e = null;
        try { e = JSON.parse(ev.data).event; } catch (_) { return; }
        if (!e || !e.type) return;
        log(t("hub : ", "hub: ") + (e.message || e.type));
        if (/^base_(degraded|quarantined)$|^out_of_coverage$/.test(e.type)) pastille("rv-corr-etat", "warn", e.message || e.type);
        else if (S.lastRtcm && /^base_(restored|switched)$/.test(e.type)) pastille("rv-corr-etat", "ok", S.mount || t("corrections", "corrections"));
        return;
      }
      const bytes = new Uint8Array(ev.data);
      if (!bytes.length) return;
      if (!S.lastRtcm) pastille("rv-corr-etat", "ok", t("en cours (", "running (") + S.mount + ")");
      S.bytesIn += bytes.length;
      if (Date.now() - S.ouvert >= 60000) S.attempts = 0;
      S.lastRtcm = Date.now();
      const link = S.link;
      if (link) {
        link.write(bytes).then(
          (sent) => {
            if (sent) S.bytesOut += bytes.length;
            else S.dropped += bytes.length;
          },
          (e) => {
            if (Date.now() - S.writeErrAt > 10000) {
              S.writeErrAt = Date.now();
              log(t("écriture vers le récepteur : ", "write to the receiver: ") + errText(e));
            }
          },
        );
      }
      renderBytes();
    };
    ws.onclose = (ev) => {
      if (S.ws !== ws || tour !== S.wsTour) return;
      clearInterval(S.ggaTimer);
      S.ws = null;
      if (!S.wanted) return;
      const r = closeReason(ev.reason, EN);
      log(t("passerelle fermée : ", "gateway closed: ") + (EN ? CLOSE_EN[r] || r : r));
      retry(closeCode(ev.reason));
    };
  }

  function retry(code) {
    if (!S.wanted) return;
    const s = backoffSeconds(++S.attempts, null, code);
    S.repriseAt = s >= 300 ? Date.now() + s * 1000 : 0;
    pastille("rv-corr-etat", "warn", t("reprise dans ", "retry in ") + s + " s");
    renderBandeau();
    clearTimeout(S.retryTimer);
    S.retryTimer = setTimeout(openWs, s * 1000);
  }

  // --- Tout reconnecter, tout arrêter (comme « Reconnect All » et « Shutdown » de GNSS Master)
  async function reconnectAll() {
    const tour = ++S.wsTour;
    log(t("tout reconnecter", "reconnect all"));
    if (S.linkKind && S.linkRef) {
      S.linkWanted = false;
      const l = S.link;
      S.link = null;
      if (l) await l.close(t("reconnexion demandée", "reconnection requested"));
      S.linkWanted = true;
      S.relinkAttempts = 0;
      scheduleRelink(true);
    }
    if (S.wanted && tour === S.wsTour) {
      clearTimeout(S.retryTimer);
      clearInterval(S.ggaTimer);
      const ws = S.ws;
      S.ws = null;
      if (ws) ws.close(1000);
      S.attempts = 0;
      openWs();
    }
  }

  async function stopAll() {
    if (S.survey) cancelSurvey();
    await disconnectReceiver();
    if (S.wanted) stopCorrections();
  }

  // --- Relevé de points (gardés dans ce navigateur seulement)
  function loadPoints() {
    try {
      const v = JSON.parse(load("rover_points", "[]"));
      S.points = Array.isArray(v) ? v : [];
    } catch (e) {
      S.points = [];
    }
  }

  function savePoints() {
    save("rover_points", JSON.stringify(S.points));
  }

  function startSurvey() {
    if (S.survey) return;
    if (!S.gga || S.gga.lat == null || Date.now() - S.ggaAt > 5000) {
      $("rv-releve-etat").textContent = t("relevé impossible : aucune position récente du récepteur", "survey impossible: no recent position from the receiver");
      return;
    }
    const secs = parseInt($("rv-duree").value, 10) || 0;
    S.survey = {
      secs, start: Date.now(), until: Date.now() + secs * 1000, samples: [],
      fixedOnly: $("rv-fixe-seul").checked, name: $("rv-pt-nom").value.trim(), code: $("rv-pt-code").value.trim(),
    };
    actif("rv-relever", false);
    actif("rv-annuler", true);
    $("rv-releve-etat").textContent = t("relevé en cours…", "survey running…");
  }

  function surveyEpoch(g) {
    const sv = S.survey;
    if (!sv.fixedOnly || g.quality === 4) {
      sv.samples.push({ ...g, sLat: S.gst && S.gst.sLat, sLon: S.gst && S.gst.sLon, sAlt: S.gst && S.gst.sAlt });
    }
    const now = Date.now();
    const left = Math.max(0, Math.ceil((sv.until - now) / 1000));
    $("rv-releve-etat").textContent = t("relevé : ", "survey: ") + sv.samples.length + t(" époque(s)", " epoch(s)") +
      (sv.fixedOnly ? t(" fixe(s)", " fixed") : "") + (left ? t(", encore ", ", ") + left + t(" s", " s left") : "");
    const done = sv.secs === 0 ? sv.samples.length >= 1 : now >= sv.until;
    // Sans époque utile 30 s après la durée prévue (pas de fixe), le relevé s'arrête.
    if (done || now > sv.until + 30000) finishSurvey();
  }

  function cancelSurvey() {
    S.survey = null;
    actif("rv-relever", true);
    actif("rv-annuler", false);
    $("rv-releve-etat").textContent = t("relevé annulé", "survey cancelled");
  }

  function finishSurvey() {
    const sv = S.survey;
    S.survey = null;
    actif("rv-relever", true);
    actif("rv-annuler", false);
    const pt = averagePoint(sv.samples, instrumentHeight());
    if (!pt) {
      $("rv-releve-etat").textContent = t("relevé abandonné : aucune époque ", "survey abandoned: no ") +
        (sv.fixedOnly ? t("fixe", "fixed epoch") : t("valable", "valid epoch"));
      return;
    }
    pt.name = sv.name || "P" + (S.points.length + 1);
    pt.code = sv.code;
    pt.time = new Date().toISOString().replace(/\.\d+Z$/, "Z");
    pt.base = S.wanted ? S.mount : "";
    S.points.push(pt);
    savePoints();
    renderPoints();
    $("rv-releve-etat").textContent = t("point « ", "point “") + pt.name + t(" » : ", "”: ") + pt.n + t(" époque(s), ", " epoch(s), ") +
      qual(pt.quality) + (pt.sd_e != null ? t(", dispersion ", ", spread ") + fmt(Math.hypot(pt.sd_e, pt.sd_n), 3) + t(" m en plan", " m horizontal") : "");
    // Nom suivant proposé : P12 → P13, B007 → B008.
    const m = /^(.*?)(\d+)$/.exec(pt.name);
    $("rv-pt-nom").value = m ? m[1] + String(parseInt(m[2], 10) + 1).padStart(m[2].length, "0") : "";
  }

  function renderPoints() {
    const tb = $("rv-points");
    tb.replaceChildren();
    for (const p of S.points.slice(-10).reverse()) {
      const tr = document.createElement("tr");
      const cells = [
        p.name, p.code || "", qual(p.quality) + (p.fixed_ratio > 0 && p.fixed_ratio < 1 ? " (" + Math.round(100 * p.fixed_ratio) + t(" % fixe)", " % fixed)") : ""),
        p.n, p.sd_e != null ? fmt(Math.hypot(p.sd_e, p.sd_n), 3) : "—", p.sigma_h != null ? fmt(p.sigma_h, 3) : "—",
      ];
      for (const v of cells) {
        const td = document.createElement("td");
        td.textContent = v;
        tr.appendChild(td);
      }
      tb.appendChild(tr);
    }
    const n = S.points.length;
    $("rv-points-compte").textContent = n ? n + t(" point(s) gardés dans ce navigateur", " point(s) kept in this browser") : t("aucun point relevé", "no point surveyed");
    // Méta du panneau « Relevé de points ».
    const tete = $("rv-relever").closest("section").firstElementChild;
    const meta = tete && tete.lastElementChild;
    if (meta && meta.tagName === "SPAN") meta.textContent = n + (EN ? (n === 1 ? " point" : " points") : (n > 1 ? " points" : " point"));
    for (const id of ["rv-csv", "rv-geojson", "rv-kml", "rv-dxf", "rv-effacer"]) actif(id, n > 0);
  }

  function download(name, text, mime) {
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([text], { type: mime }));
    a.download = name;
    a.hidden = true;
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 10000);
  }

  function stamp() {
    return new Date().toISOString().slice(0, 19).replace(/[-:]/g, "").replace("T", "-");
  }

  /** Effacement en deux temps (pas de fenêtre de confirmation) : second appui dans les 5 s. */
  function clearPoints() {
    const b = $("rv-effacer");
    const repos = t("Tout effacer", "Erase all");
    if (!S.clearArmed) {
      b.textContent = t("Confirmer l'effacement", "Confirm erasing");
      S.clearArmed = setTimeout(() => {
        S.clearArmed = null;
        b.textContent = repos;
      }, 5000);
      return;
    }
    clearTimeout(S.clearArmed);
    S.clearArmed = null;
    b.textContent = repos;
    S.points = [];
    savePoints();
    renderPoints();
    log(t("points effacés", "points erased"));
  }

  // Réunir chaque réglage avec sa mesure une seule fois, avant le branchement des
  // commandes. Le HTML sans script reste lisible et les mises à jour gardent les champs.
  function rangerPanneaux() {
    function joindre(titre, repere, ouvert) {
      const nom = $(titre), carte = $(repere).closest("section");
      if (!nom || !carte) return;
      const bloc = nom.closest("section");
      const pli = document.createElement("details");
      const resume = document.createElement("summary");
      resume.append(nom);
      bloc.querySelector("h2").remove();
      pli.open = ouvert;
      pli.append(resume, ...bloc.childNodes);
      carte.append(pli);
      bloc.remove();
    }
    joindre("rv-h-liaison", "rv-relier", true);
    joindre("rv-h-base", "rv-corr", false);
    joindre("rv-h-detail", "rv-fix", true);
    joindre("rv-h-releve", "rv-relever", true);
    // Visibles même lorsque les choix de liaison et de base sont repliés.
    for (const id of ["rv-non-sur", "rv-rx-nom", "rv-rx-octets", "rv-trace"]) {
      const ligne = $(id);
      const pli = ligne && ligne.closest("details");
      if (pli) pli.before(ligne);
    }
  }

  // --- Démarrage
  function init() {
    rangerPanneaux();
    setupLinkKinds();
    $("rv-type").onchange = onKindChange;
    $("rv-debit").value = load("rover_baud", "115200");
    $("rv-debit").onchange = () => save("rover_baud", $("rv-debit").value);
    $("rv-ble-paquet").value = load("rover_ble_chunk", "20");
    $("rv-ble-paquet").onchange = () => save("rover_ble_chunk", $("rv-ble-paquet").value);
    clic("rv-relier", connectReceiver);
    clic("rv-detacher", disconnectReceiver);
    clic("rv-corr", () => (S.wanted ? stopCorrections() : startCorrections()));
    $("rv-base").onchange = () => { if (S.wanted && S.mount !== $("rv-base").value) { stopCorrections(); startCorrections(); } };
    clic("rv-changer", () => {
      const sel = $("rv-base");
      const pli = sel.closest("details");
      if (pli) pli.open = true;
      sel.scrollIntoView({ block: "center" });
      sel.focus();
    });
    clic("rv-bases-relire", loadBases);
    clic("rv-tout-relier", reconnectAll);
    clic("rv-tout-arreter", stopAll);
    $("rv-hi").value = load("rover_hi", "");
    $("rv-hi").onchange = () => {
      save("rover_hi", $("rv-hi").value);
      renderFix();
    };
    $("rv-eveil").checked = load("rover_awake", "1") === "1";
    $("rv-eveil").onchange = () => {
      save("rover_awake", $("rv-eveil").checked ? "1" : "0");
      keepAwake();
    };
    clic("rv-relever", startSurvey);
    clic("rv-annuler", cancelSurvey);
    actif("rv-annuler", false);
    clic("rv-csv", () => download("points-" + stamp() + ".csv", "﻿" + pointsCsv(S.points), "text/csv;charset=utf-8"));
    clic("rv-geojson", () => download("points-" + stamp() + ".geojson", pointsGeoJson(S.points), "application/geo+json"));
    clic("rv-kml", () => download("points-" + stamp() + ".kml", pointsKml(S.points), "application/vnd.google-earth.kml+xml"));
    clic("rv-dxf", () => download("plan-local-" + stamp() + ".dxf", pointsDxf(S.points), "application/dxf"));
    const nb = (id) => Number(String($(id).value).replace(",", "."));
    clic("rv-gisement", () => {
      const e1 = nb("rv-e1"), n1 = nb("rv-n1"), e2 = nb("rv-e2"), n2 = nb("rv-n2");
      if (![e1, n1, e2, n2].every(isFinite)) { $("rv-calc-sortie").textContent = t("Quatre nombres attendus.", "Four numbers expected."); return; }
      const v = gisementDistance(e1, n1, e2, n2);
      $("rv-calc-sortie").textContent = EN
        ? v.distance.toFixed(v.distance < 10 ? 3 : 2) + " m, bearing " + v.gisement.toFixed(1) + "°, " +
          Math.abs(v.dn).toFixed(2) + " m " + (v.dn >= 0 ? "north" : "south") + ", " + Math.abs(v.de).toFixed(2) + " m " +
          (v.de >= 0 ? "east" : "west") + ". These two points are typed: this is not the receiver position."
        : texteImplantation(v.distance, v.gisement, v.de, v.dn, null, "fixed") +
          " Ces deux nombres sont saisis : ce n'est pas la position du récepteur.";
    });
    clic("rv-intersection", () => {
      const a = { e: nb("rv-e1"), n: nb("rv-n1") }, b = { e: nb("rv-e2"), n: nb("rv-n2") };
      const c = { e: nb("rv-e3"), n: nb("rv-n3") }, d = { e: nb("rv-e4"), n: nb("rv-n4") };
      if (![a.e, a.n, b.e, b.n, c.e, c.n, d.e, d.n].every(isFinite)) {
        $("rv-calc-sortie").textContent = t("Huit nombres attendus (deux droites).", "Eight numbers expected (two lines).");
        return;
      }
      const q = intersection(a, b, c, d);
      $("rv-calc-sortie").textContent = q
        ? t("Intersection : E ", "Intersection: E ") + nbr(q.e, 3) + " m, N " + nbr(q.n, 3) + t(" m, angle ", " m, angle ") + nbr(q.angle, 1) + "°."
        : t("Droites parallèles ou trop courtes.", "Parallel or too short lines.");
    });
    clic("rv-calc-lire", () => {
      const pts = importCsv($("rv-calc-csv").value, "e", "n", "nom", "alt");
      if (!pts.length) {
        $("rv-calc-sortie").textContent = t("CSV vide ou colonnes e et n absentes (séparateur ; ou ,).", "Empty CSV or no e and n columns (separator ; or ,).");
        return;
      }
      $("rv-calc-sortie").textContent = pts.map((p) =>
        (p.name || "point") + " : E " + nbr(p.e, 3) + ", N " + nbr(p.n, 3) + (p.alt != null ? ", alt " + nbr(p.alt, 3) : ""),
      ).join(" · ");
    });
    clic("rv-pieces", () => {
      const pieces = pointsPieces(S.points);
      if (!pieces.length) {
        $("rv-calc-sortie").textContent = t("Aucune photo jointe aux points relevés.", "No photo attached to the surveyed points.");
        return;
      }
      download("pieces-" + stamp() + ".json", JSON.stringify(pieces), "application/json");
    });
    clic("rv-effacer", clearPoints);
    if ($("rv-demande-envoyer")) {
      const bouton = $("rv-demande-envoyer"), nom = $("rv-demande-nom"), adresse = $("rv-demande-contact");
      const accord = $("rv-demande-accord"), etat = $("rv-demande-etat");
      let enCours = false;
      function verifier() {
        bouton.disabled = enCours || !accord.checked || !adresse.validity.valid ||
          !/^[A-Za-z0-9._@+-]{1,64}$/.test(nom.value.trim());
      }
      for (const champ of [nom, adresse, accord]) champ.addEventListener("input", verifier);
      verifier();
      clic("rv-demande-envoyer", async () => {
        if (bouton.disabled) return;
        enCours = true;
        verifier();
        etat.textContent = t("Envoi en cours…", "Sending…");
        try {
          const r = await moiAppel("/rover-self/request", { username:nom.value.trim(), email:adresse.value.trim(), consent:accord.checked });
          if (r.pending !== true) throw new Error();
          nom.value = ""; adresse.value = ""; accord.checked = false;
          etat.textContent = t("Demande reçue. Le compte attend une décision de l’administration.",
            "Request received. Your account is waiting for an administrator’s decision.");
        } catch {
          etat.textContent = t("Demande non confirmée. Vérifiez vos coordonnées ou réessayez plus tard.",
            "Request not confirmed. Check your details or try again later.");
        } finally { enCours = false; verifier(); }
      });
    }
    clic("rv-moi-voir", moiVoir);
    clic("rv-moi-changer", moiChanger);
    $("rv-jeton").value = token();
    $("rv-jeton").onchange = () => save("rover_token", $("rv-jeton").value.trim());
    clic("rv-ma-position", () => {
      if (!navigator.geolocation) return log(t("géolocalisation indisponible", "geolocation not available"));
      navigator.geolocation.getCurrentPosition(
        (p) => {
          S.browserPos = { lat: p.coords.latitude, lon: p.coords.longitude, alt: p.coords.altitude || 0 };
          log(t("position du navigateur à ", "browser position within ") + Math.round(p.coords.accuracy) + t(" m près", " m"));
          loadAdvice().then(renderBases);
        },
        (e) => log(t("géolocalisation : ", "geolocation: ") + e.message),
        { enableHighAccuracy: true, timeout: 10000 },
      );
    });
    // Appareil rebranché ou revenu à portée : reprise immédiate si la liaison était voulue.
    if (navigator.usb) {
      navigator.usb.addEventListener("connect", () => {
        if (S.linkKind === "usb") {
          S.relinkAttempts = 0;
          scheduleRelink(true);
        }
      });
    }
    if (navigator.serial && navigator.serial.addEventListener) {
      navigator.serial.addEventListener("connect", () => {
        if (S.linkKind === "bt" || S.linkKind === "serial") {
          S.relinkAttempts = 0;
          scheduleRelink(true);
        }
      });
    }
    document.addEventListener("visibilitychange", keepAwake);
    loadPoints();
    renderPoints();
    renderLink();
    renderCorrButton();
    renderFix();
    setInterval(renderFix, 1000);
    loadBases();
    if ("serviceWorker" in navigator) navigator.serviceWorker.register("/rover-vigie-sw.js", { scope: "/rover" }).catch(() => {});
  }

  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", init);
  else init();
})(typeof globalThis !== "undefined" ? globalThis : this);
