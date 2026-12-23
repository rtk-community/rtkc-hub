// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › VBS : taille et forme des tuiles, zone par zone.
//   GET /api/v1/vbs/zones/settings   réglage, zones, état dit par le conteneur de vbsd (personnel)
//   PUT /api/v1/vbs/zones/settings   {enabled, zones} (administrateur)
// vbsd ne lit les zones qu'à son démarrage : la page dit ce qui est enregistré et ce qui est vraiment
// appliqué, jamais « appliqué » sur la seule foi de l'interrupteur. Hors des zones : la grille unique.
// Un pays est envoyé au hub comme un polygone : son tracé élargi, calculé par vbs-trace.js.
/* global VR, VigieFond, VigieVbsTrace */
var VigieVbsZones = (function () {
  "use strict";
  var TXT = {
    fr: {
      titre: "Taille et forme des tuiles", inter: "Régler les tuiles par zone",
      aide: "Une tuile est la surface servie par une même station virtuelle. Choisissez un pays ou un rectangle, puis la forme et la surface de ses tuiles. Ailleurs, la grille habituelle reste en place.",
      ordre: "Si deux zones se recouvrent, la première de la liste l’emporte.",
      grille: "Grille habituelle", applique: "Appliqué par vbsd", attente: "Pas encore appliqué", refuse: "Refusé par vbsd", nonGere: "Non géré par ce vbsd", inconnuE: "Application inconnue",
      redemarrer: "Enregistré, mais pas encore appliqué : vbsd lit les zones seulement à son démarrage. Le hub ne le redémarre pas lui-même. Sur le serveur : docker compose restart vbsd. Les rovers du VBS sont coupés pendant ce redémarrage.",
      refuseX: "vbsd a refusé les zones à son dernier démarrage et garde la grille habituelle partout. Sa réponse : ",
      nonGereX: "Le vbsd installé ne sait pas régler les tuiles par zone : la grille habituelle reste partout. Il faut une version de vbsd qui connaît l’option --zones.",
      ecritureX: "Le conteneur de vbsd n’a pas pu copier les zones : la grille habituelle reste partout.",
      illisible: "Le réglage enregistré est illisible : il reste éteint. Enregistrer de nouvelles zones le remplace.",
      inconnu: "Le réglage des tuiles n’a pas pu être lu.", lecteur: "Seul un administrateur peut changer ce réglage.",
      aucune: "Aucune zone : la grille habituelle est utilisée partout.",
      nom: "Nom", forme: "Forme", hexa: "Hexagones", carre: "Carrés", surface: "Surface d’une tuile (km²)", ou: "Où", rect: "Rectangle (coordonnées)", contour: "Contour enregistré", tracePays: function (km) { return "Suit le tracé du pays, avec " + km + " km de marge autour pour garder les côtes et les îles proches."; },
      traceEnCours: "Calcul du tracé du pays…", traceEchec: "Le tracé de ce pays n’a pas pu être calculé : un rectangle l’entoure.", traceRect: "Rectangle autour du pays.", suivre: "Suivre le tracé du pays",
      cote: function (x) { return "≈ " + x + " km de côté"; }, large: function (x) { return "≈ " + x + " km de large"; },
      sud: "Sud", ouest: "Ouest", nord: "Nord", est: "Est", cadre: "Prendre le cadre de la carte", points: function (n) { return n + " points, gardés tels quels"; },
      ajouter: "Ajouter une zone", retirer: "Retirer", monter: "Monter", enregistrer: "Enregistrer", activer: "Enregistrer et activer", annuler: "Annuler les changements",
      zone: "Zone", modifie: "Changements pas encore enregistrés.", premiere: "Vérifiez cette zone, puis cliquez sur « Enregistrer et activer ».",
      okOn: "Zones enregistrées.", okOff: "Tuiles par zone éteintes : les zones restent enregistrées.", okVide: "Zones retirées : la grille habituelle est utilisée partout.",
      echec: "Rien n’a été changé : ",
      eNom: function (i) { return "Zone " + i + " : le nom doit avoir 1 à 16 lettres sans accent, chiffres ou « _ »."; },
      eDouble: function (n) { return "Deux zones s’appellent « " + n + " »."; },
      eSurface: function (n, a, b) { return "Zone " + n + " : la surface doit être un nombre entier de " + a + " à " + b + " km²."; },
      eCadre: function (n) { return "Zone " + n + " : coordonnées incomplètes. Il faut Sud < Nord et Ouest < Est, latitudes de -80 à 80, longitudes de -180 à 180, moins de 180° de large."; },
      surCarte: "Zone "
    },
    en: {
      titre: "Tile size and shape", inter: "Set tiles by zone",
      aide: "A tile is the area served by one virtual station. Choose a country or a rectangle, then the shape and area of its tiles. Elsewhere, the usual grid stays in place.",
      ordre: "If two zones overlap, the first one in the list wins.",
      grille: "Usual grid", applique: "Applied by vbsd", attente: "Not applied yet", refuse: "Refused by vbsd", nonGere: "Not supported by this vbsd", inconnuE: "Not known if applied",
      redemarrer: "Saved, but not applied yet: vbsd reads zones only when it starts. The hub does not restart it. On the server: docker compose restart vbsd. VBS rovers are disconnected during that restart.",
      refuseX: "vbsd refused the zones when it last started and keeps the usual grid everywhere. Its answer: ",
      nonGereX: "The installed vbsd cannot set tiles by zone: the usual grid stays everywhere. A vbsd version with the --zones option is needed.",
      ecritureX: "The vbsd container could not copy the zones: the usual grid stays everywhere.",
      illisible: "The saved setting cannot be read: it stays off. Saving new zones replaces it.",
      inconnu: "The tile setting could not be read.", lecteur: "Only an administrator can change this setting.",
      aucune: "No zone: the usual grid is used everywhere.",
      nom: "Name", forme: "Shape", hexa: "Hexagons", carre: "Squares", surface: "Tile area (km²)", ou: "Where", rect: "Rectangle (coordinates)", contour: "Saved outline", tracePays: function (km) { return "Follows the country outline, with a " + km + " km margin to keep coasts and nearby islands."; },
      traceEnCours: "Working out the country outline…", traceEchec: "The outline of this country could not be worked out: a rectangle surrounds it.", traceRect: "Rectangle around the country.", suivre: "Follow the country outline",
      cote: function (x) { return "≈ " + x + " km per side"; }, large: function (x) { return "≈ " + x + " km wide"; },
      sud: "South", ouest: "West", nord: "North", est: "East", cadre: "Use the map frame", points: function (n) { return n + " points, kept as they are"; },
      ajouter: "Add a zone", retirer: "Remove", monter: "Move up", enregistrer: "Save", activer: "Save and turn on", annuler: "Discard changes",
      zone: "Zone", modifie: "Changes not saved yet.", premiere: "Check this zone, then click “Save and turn on”.",
      okOn: "Zones saved.", okOff: "Tiles by zone are off: the zones stay saved.", okVide: "Zones removed: the usual grid is used everywhere.",
      echec: "Nothing was changed: ",
      eNom: function (i) { return "Zone " + i + ": the name needs 1 to 16 unaccented letters, digits or “_”."; },
      eDouble: function (n) { return "Two zones are called “" + n + "”."; },
      eSurface: function (n, a, b) { return "Zone " + n + ": the area must be a whole number from " + a + " to " + b + " km²."; },
      eCadre: function (n) { return "Zone " + n + ": incomplete coordinates. South < North and West < East are needed, latitudes from -80 to 80, longitudes from -180 to 180, less than 180° wide."; },
      surCarte: "Zone "
    }
  };
  var CHAMP = "min-height:44px;padding:0 12px;border-radius:10px;border:1px solid var(--line);background:var(--p);color:var(--ink);font-size:15px;box-sizing:border-box;max-width:100%;";
  // Zones en cours de changement (null : celles du hub), gardées d'une relecture de la page à l'autre.
  var brouillon = null, message = null, envoi = false, revision = 0;
  function reinitialiser() {
    revision++;
    brouillon = message = null;
    envoi = false;
  }

  function copie(x) { return JSON.parse(JSON.stringify(x)); }
  function nombre(x) { var s = String(x === null || x === undefined ? "" : x).trim().replace(",", "."); return s !== "" && isFinite(Number(s)) ? Number(s) : null; }
  // Boîte [ouest, sud, est, nord] d'un pays → zone [sud, ouest, nord, est], avec 0,5° de marge : le contour du
  // fond est simplifié et oublie des pointes et des îles (Ouessant pour la France).
  function arrondi(b) {
    return [Math.max(-80, b[1] - 0.5), Math.max(-180, b[0] - 0.5), Math.min(80, b[3] + 0.5), Math.min(180, b[2] + 0.5)].map(function (x) { return Math.round(x * 100) / 100; });
  }
  // Pays proposés : ceux dont la boîte tient dans une zone (voir boitePays de vbs.js), [{id, nom, box}].
  var pays = { monde: null, liste: [] };
  function listePays(monde, boiteDe) {
    if (pays.monde !== monde) {
      pays.monde = monde;
      pays.liste = (monde || []).map(function (f) {
        var b = f && f.properties && f.geometry ? boiteDe(f) : null;
        return b && b[1] >= -80 && b[3] <= 80 ? { id: f.properties.id, fr: f.properties.nom || f.properties.id, en: f.properties.en || f.properties.nom || f.properties.id, box: arrondi(b) } : null;
      }).filter(Boolean);
    }
    return pays.liste;
  }
  // Tracés déjà demandés : {pays: {fini, trace: {points, marge} ou null, promesse}}, gardés pendant la visite.
  var traces = {};
  function traceDe(p) {
    if (!traces[p.id]) {
      var x = traces[p.id] = { fini: false, trace: null };
      x.promesse = fetch("/geo/pays/" + encodeURIComponent(p.id) + ".json", { credentials: "same-origin" }).then(function (r) { return r.ok ? r.json() : null; })
        .then(function (j) { return j ? VigieVbsTrace.tracerPays(j, [p.box[1], p.box[0], p.box[3], p.box[2]]) : null; })
        .then(null, function (e) { console.error("Vigie : tracé de pays", p.id, e); return null; })
        .then(function (v) { x.fini = true; x.trace = v; return v; });
    }
    return traces[p.id].promesse;
  }
  // Pays d'une zone : son tracé, ou son rectangle ; null pour une zone libre.
  function paysDe(z) {
    var proche = function (a, b, tol) { return Math.abs(Number(a) - Number(b)) < tol; };
    return pays.liste.filter(function (p) {
      var x = traces[p.id] && traces[p.id].trace;
      if (z.polygon) { return !!x && x.points.length === z.polygon.length && x.points.every(function (c, i) { return proche(c[0], z.polygon[i][0], 0.002) && proche(c[1], z.polygon[i][1], 0.002); }); }
      return !!z.box && p.box.every(function (v, i) { return proche(v, z.box[i], 1e-6); });
    })[0] || null;
  }
  // Contour enregistré : le hub ne garde pas le nom du pays. Les pays de même étendue (trois au plus) sont
  // retracés et comparés ; fini() si l'un d'eux est le bon.
  function reconnaitre(zones, fini) {
    zones.forEach(function (z) {
      if (!z.polygon || paysDe(z)) { return; }
      var b = [90, 180, -90, -180];
      z.polygon.forEach(function (c) { b = [Math.min(b[0], c[0]), Math.min(b[1], c[1]), Math.max(b[2], c[0]), Math.max(b[3], c[1])]; });
      pays.liste.map(function (p) { return { p: p, e: Math.max.apply(null, p.box.map(function (v, i) { return Math.abs(v - b[i]); })) }; })
        .filter(function (k) { return k.e < 1 && !traces[k.p.id]; }).sort(function (x, y) { return x.e - y.e; }).slice(0, 3)
        .forEach(function (k) { traceDe(k.p).then(function () { var q = paysDe(z); if (q && q.id === k.p.id) { fini(); } }); });
    });
  }
  // Nom de zone proposé : lettres sans accent, chiffres et « _ », 16 au plus, pas encore pris.
  function nomLibre(texte, zones) {
    var base = texte.normalize("NFD").replace(/[\u0300-\u036f]/g, "").replace(/[^A-Za-z0-9]+/g, "_").replace(/^_+|_+$/g, "").toUpperCase().slice(0, 13) || "ZONE";
    var pris = zones.map(function (z) { return String(z.name).toUpperCase(); }), n = base;
    for (var i = 2; pris.indexOf(n) >= 0; i++) { n = base + "_" + i; }
    return n;
  }
  function taille(t, z, lg) {
    var a = nombre(z.area_km2);
    if (a === null || a <= 0) { return "—"; }
    return z.shape === "square" ? t.cote(VR.nombre(Math.sqrt(a), lg, 1)) : t.large(VR.nombre(Math.sqrt(2 * a / Math.sqrt(3)), lg, 1));
  }
  function etat(t, r) {
    var s = r.in_service || {}, c = s.container || {};
    if (r.enabled && c.state === "refused") { return { p: VR.point("err", t.refuse), m: VR.message("err", t.refuseX + (c.vbsd_line || "—")) + (r.restart_needed ? VR.message("warn", t.redemarrer) : "") }; }
    if (r.enabled && c.state === "unsupported") { return { p: VR.point("err", t.nonGere), m: VR.message("err", t.nonGereX) }; }
    if (r.enabled && c.state === "unwritable") { return { p: VR.point("err", t.inconnuE), m: VR.message("err", t.ecritureX) }; }
    if (r.restart_needed === true) { return { p: VR.point("warn", t.attente), m: VR.message("warn", t.redemarrer) }; }
    if (r.restart_needed === false) { return { p: VR.point("ok", r.enabled ? t.applique : t.grille), m: "" }; }
    return { p: VR.point("warn", t.inconnuE), m: "" };
  }
  function glyphe(carre) {
    return '<svg aria-hidden="true" width="16" height="16" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linejoin="round">' +
      (carre ? '<rect x="4" y="4" width="16" height="16"/>' : '<path d="M12 2.5 20.2 7.200v9.600L12 21.500 3.800 16.800V7.200z"/>') + "</svg>";
  }
  function etiquette(texte, champ, style) {
    return '<label style="display:flex;flex-direction:column;gap:6px;font-size:13px;color:var(--ink2);min-width:0;' + (style || "") + '">' + texte + champ + "</label>";
  }
  function ligne(lg, t, z, i, L) {
    var p = z.libre ? null : paysDe(z), ou = p ? p.id : z.polygon ? "contour" : "rect", b = z.box || ["", "", "", ""];
    var att = ' data-i="' + i + '" autocomplete="off"', nomZ = t.zone + " " + (i + 1);
    var op = (ou === "contour" ? '<option value="contour" selected>' + t.contour + "</option>" : "") + '<option value="rect"' + (ou === "rect" ? " selected" : "") + ">" + t.rect + "</option>" +
      pays.liste.slice().sort(function (x, y) { return x[lg].localeCompare(y[lg], lg); }).map(function (x) { return '<option value="' + VR.esc(x.id) + '"' + (ou === x.id ? " selected" : "") + ">" + VR.esc(x[lg]) + "</option>"; }).join("");
    var forme = function (v, texte) {
      return '<button type="button" data-zone="forme" data-i="' + i + '" data-forme="' + v + '" aria-pressed="' + (z.shape === v) + '" style="padding:0 14px">' + glyphe(v === "square") + texte + "</button>";
    };
    var coord = [t.sud, t.ouest, t.nord, t.est].map(function (c, k) {
      return etiquette(c, '<input data-zone="coord" data-k="' + k + '"' + att + ' inputmode="decimal" value="' + VR.esc(String(b[k])) + '" style="' + CHAMP + VR.MONO + ';width:110px">');
    }).join("");
    return '<fieldset data-zone="ligne" style="margin:0 0 12px;padding:14px;border:1px solid var(--line);border-radius:12px;min-width:0"><legend style="padding:0 6px;font-size:13px;font-weight:600;color:var(--ink)">' + nomZ + "</legend>" +
      '<div style="display:flex;gap:14px;flex-wrap:wrap;align-items:flex-start">' +
      etiquette(t.ou, '<select data-zone="ou"' + att + ' style="' + CHAMP + 'width:230px">' + op + "</select>") +
      etiquette(t.nom, '<input data-zone="nom"' + att + ' maxlength="16" value="' + VR.esc(z.name) + '" style="' + CHAMP + VR.MONO + ';width:170px">') +
      '<div role="group" aria-label="' + t.forme + ", " + nomZ + '" style="display:flex;flex-direction:column;gap:6px;font-size:13px;color:var(--ink2)">' + t.forme + '<div class="seg">' + forme("hex", t.hexa) + forme("square", t.carre) + "</div></div>" +
      etiquette(t.surface, '<input type="number" data-zone="surface"' + att + ' min="' + L.area_km2_min + '" max="' + L.area_km2_max + '" step="1" value="' + VR.esc(String(z.area_km2)) + '" style="' + CHAMP + VR.MONO + ';width:130px">' +
        '<span data-zone="taille" style="font-size:12.5px;color:var(--mut)">' + taille(t, z, lg) + "</span>") + "</div>" +
      (ou !== "rect" ? suiviTrace(t, z, p, i) :
        '<div style="display:flex;gap:12px;flex-wrap:wrap;align-items:flex-end;margin-top:12px">' + coord + VR.bouton(t.cadre, { attrs: ' data-zone="cadre" data-i="' + i + '"' }) + "</div>" ) +
      '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:12px">' + VR.bouton(t.retirer, { attrs: ' data-zone="retirer" data-i="' + i + '" aria-label="' + t.retirer + ", " + nomZ + '"' }) +
      (i ? VR.bouton(t.monter, { attrs: ' data-zone="monter" data-i="' + i + '" aria-label="' + t.monter + ", " + nomZ + '"' }) : "") + "</div></fieldset>";
  }
  // Ce que suit une zone de pays : son tracé, ou un rectangle et pourquoi.
  function suiviTrace(t, z, p, i) {
    var x = p && traces[p.id], dit = !p ? t.points(z.polygon.length) : z.polygon ? t.tracePays(x.trace.marge) : !x ? t.traceRect : x.fini && !x.trace ? t.traceEchec : t.traceEnCours;
    return '<p data-zone="trace" role="status" style="margin:12px 0 0;font-size:13px;color:var(--mut)">' + dit + "</p>" +
      (p && !z.polygon && (!x || x.trace) ? '<div style="margin-top:10px">' + VR.bouton(t.suivre, { attrs: ' data-zone="suivre" data-i="' + i + '"' }) + "</div>" : "");
  }
  function lecture(lg, t, z) {
    var p = paysDe(z), ou = p ? VR.esc(p[lg]) : z.polygon ? t.points(z.polygon.length) : z.box.map(function (v) { return VR.nombre(v, lg, 2); }).join(" · ");
    return '<div data-zone="lecture" style="display:flex;justify-content:space-between;gap:12px;flex-wrap:wrap;padding:9px 0;border-top:1px solid var(--line);font-size:14px"><span><b>' + VR.esc(z.name) + "</b> · " + ou + "</span><span>" +
      (z.shape === "square" ? t.carre : t.hexa) + ", " + VR.nombre(z.area_km2, lg) + " km² (" + taille(t, z, lg) + ")</span></div>";
  }
  // Carte de la page. r : réponse du hub (null : illisible) ; ad : administrateur.
  function panneau(lg, r, ad, monde, boiteDe, capaciteZones) {
    var t = TXT[lg], debut = '<div class="g"><section class="p c12" data-vbs="zones">';
    listePays(monde, boiteDe);
    if (!r || !Array.isArray(r.zones) || !r.limits) { return debut + VR.tete("reglages", t.titre, "") + VR.inconnu(lg, t.inconnu) + "</section></div>"; }
    var zs = brouillon || r.zones, e = etat(t, r), on = r.enabled === true;
    var st = "position:relative;display:inline-block;width:38px;height:22px;border-radius:11px;flex:none;border:0;padding:0;background:" + (on ? "var(--ok)" : "var(--line)");
    var rond = '<span style="position:absolute;top:3px;left:' + (on ? 19 : 3) + "px;width:16px;height:16px;border-radius:50%;background:" + (on ? "var(--bg)" : "var(--mut)") + '"></span>';
    var h = debut + VR.tete("reglages", t.titre, e.p) +
      (capaciteZones === false ? VR.message("warn", lg === "fr" ?
        "Le moteur en service ne prend pas en charge les zones personnalisées. Vous pouvez préparer ce réglage, mais ce moteur ne l’appliquera pas." :
        "The running engine does not support custom zones. You can prepare this setting, but this engine will not apply it.") : "") +
      '<div style="display:flex;align-items:center;gap:12px">' + (ad ? '<button type="button" role="switch" data-zone="inter" aria-checked="' + on + '" aria-label="' + t.inter + '" style="' + st + ';cursor:pointer">' + rond + "</button>" :
        '<span role="img" aria-label="' + t.inter + '" style="' + st + '">' + rond + "</span>") + '<span style="font-size:15px;font-weight:600">' + t.inter + "</span></div>" +
      '<p style="margin:10px 0 14px;font-size:13.5px;line-height:1.5;color:var(--ink2);max-width:90ch">' + t.aide + "</p>" +
      (r.setting_unreadable ? VR.message("warn", t.illisible) : "") + e.m + (message ? VR.message(message.sorte, message.texte) : "");
    if (!ad) { return h + (zs.length ? zs.map(function (z) { return lecture(lg, t, z); }).join("") : "") + '<p style="margin:12px 0 0;font-size:13px;color:var(--mut)">' + t.lecteur + "</p></section></div>"; }
    h += '<div style="margin-top:14px">' + (zs.length ? zs.map(function (z, i) { return ligne(lg, t, z, i, r.limits); }).join("") :
      '<p data-zone="aucune" style="margin:0 0 12px;font-size:13.5px;color:var(--mut)">' + t.aucune + "</p>") + "</div>" +
      (zs.length > 1 ? '<p style="margin:0 0 12px;font-size:13px;color:var(--mut)">' + t.ordre + "</p>" : "") +
      '<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">' +
      (zs.length < r.limits.zones_max ? VR.bouton(t.ajouter, { icone: "plus", attrs: ' data-zone="ajouter"' }) : "") +
      (brouillon ? VR.bouton(on || !zs.length ? t.enregistrer : t.activer, { primaire: true, icone: "coche", attrs: ' data-zone="enregistrer"' }) + VR.bouton(t.annuler, { attrs: ' data-zone="annuler"' }) +
        '<span data-zone="modifie" role="status" style="font-size:13px;color:var(--mut)">' + t.modifie + "</span>" : "") + "</div>";
    return h + "</section></div>";
  }
  // Zones prêtes à envoyer, ou {erreur}. Mêmes règles que le hub, dites avec les mots de la page.
  function pret(t, zs, L) {
    var vus = {}, out = [];
    for (var i = 0; i < zs.length; i++) {
      var z = zs[i], nom = String(z.name).trim(), a = nombre(z.area_km2);
      if (!/^[A-Za-z0-9_]{1,16}$/.test(nom)) { return { erreur: t.eNom(i + 1) }; }
      if (vus["$" + nom.toUpperCase()]) { return { erreur: t.eDouble(nom) }; }
      vus["$" + nom.toUpperCase()] = true;
      if (a === null || a !== Math.floor(a) || a < L.area_km2_min || a > L.area_km2_max) { return { erreur: t.eSurface(nom, L.area_km2_min, L.area_km2_max) }; }
      var o = { name: nom, shape: z.shape, area_km2: a };
      if (z.polygon) { o.polygon = z.polygon; } else {
        var b = (z.box || []).map(nombre);
        if (b.length !== 4 || b.indexOf(null) >= 0 || b[0] >= b[2] || b[1] >= b[3] || b[0] < -80 || b[2] > 80 || b[1] < -180 || b[3] > 180 || b[3] - b[1] >= 180) { return { erreur: t.eCadre(nom) }; }
        o.box = b;
      }
      out.push(o);
    }
    return { zones: out };
  }
  // Cadre [sud, ouest, nord, est] vu sur la carte de couverture (zoom compris), null sans carte.
  function cadreCarte(main) {
    var s = main.querySelector('svg[data-vbs="carte"]');
    if (!s) { return null; }
    var g = s.getAttribute("data-geo").split(",").map(Number), v = s.getAttribute("viewBox").split(/[\s,]+/).map(Number), d = 180 / Math.PI;
    var lat = function (y) { return VigieFond.mercatorInverse(g[1] - y / g[2]); }, lon = function (x) { return g[0] + x / g[2] * d; };
    return [Math.max(-80, lat(v[1] + v[3])), Math.max(-180, lon(v[0])), Math.min(80, lat(v[1])), Math.min(180, lon(v[0] + v[2]))].map(function (x) { return Math.round(x * 100) / 100; });
  }
  // ici : [lon, lat] du centre de la couverture (pays proposé pour une nouvelle zone), ou null.
  function brancher(main, r, o, ici) {
    var sec = main.querySelector('[data-vbs="zones"]');
    if (!sec || !r || !Array.isArray(r.zones) || !r.limits) { return; }
    var lg = o.langue(), t = TXT[lg];
    function figer() {
      sec.querySelectorAll("button, input, select").forEach(function (c) { c.disabled = true; });
    }
    if (envoi) { figer(); return; }
    var zones = function () { if (!brouillon) { brouillon = copie(r.zones); } return brouillon; };
    var dessiner = function () { if (brouillon && JSON.stringify(brouillon) === JSON.stringify(r.zones)) { brouillon = null; } o.rendre(); };
    var envoyer = function (corps, texte, fini) {
      if (envoi || Vigie.demo()) { return; }
      var numero = ++revision;
      envoi = true;
      figer();
      o.api("/api/v1/vbs/zones/settings", { methode: "PUT", corps: corps }).then(function () {
        if (numero !== revision) { return; }
        envoi = false;
        if (fini) { brouillon = null; }
        message = { sorte: "ok", texte: texte };
        o.rafraichir();
      }, function (e) {
        if (numero !== revision) { return; }
        envoi = false;
        message = { sorte: "err", texte: t.echec + VR.raison(e, lg) };
        o.rendre();
      });
    };
    // Rectangle du pays remplacé par son tracé dès qu'il est prêt, si la zone n'a pas changé entre-temps.
    var suivrePays = function (z, p) {
      traceDe(p).then(function (x) {
        if (!brouillon || brouillon.indexOf(z) < 0 || z.libre || z.polygon || paysDe(z) !== p) { return; }
        if (x) { delete z.box; z.polygon = copie(x.points); }
        dessiner();
      });
    };
    reconnaitre(r.zones, function () { o.rendre(); });
    var enregistrer = function () {
      if (!brouillon || envoi || Vigie.demo()) { return; }
      var numero = revision;
      var attente = brouillon.map(function (z) { var q = !z.polygon && !z.libre && paysDe(z), x = q && traces[q.id]; return x && !x.fini ? x.promesse : null; }).filter(Boolean);
      // Tant que le tracé arrive, annuler ou modifier invalide la sauvegarde.
      // Ne jamais recréer un brouillon à partir des zones déjà enregistrées.
      if (attente.length) {
        Promise.all(attente).then(function () { if (numero === revision) { enregistrer(); } });
        return;
      }
      var p = pret(t, brouillon, r.limits);
      if (p.erreur) { message = { sorte: "err", texte: p.erreur }; o.rendre(); return; }
      envoyer({ enabled: p.zones.length > 0, zones: p.zones }, p.zones.length ? t.okOn : t.okVide, true);
    };
    var ajouter = function () {
      var zs = zones(), pris = zs.map(function (z) { var p = paysDe(z); return p && p.id; });
      var p = ici && pays.liste.filter(function (x) { return x.id === ici && pris.indexOf(x.id) < 0; })[0];
      zs.push({ name: nomLibre(p ? p[lg] : t.zone, zs), shape: "hex", area_km2: 225, box: p ? p.box.slice() : ["", "", "", ""] });
      if (p) { suivrePays(zs[zs.length - 1], p); }
    };
    var actions = {
      inter: function () {
        if (r.enabled) { envoyer({ enabled: false }, t.okOff, false); return; }
        if (brouillon && brouillon.length) { enregistrer(); return; }
        if (r.zones.length) { envoyer({ enabled: true }, t.okOn, false); return; }
        ajouter();
        message = { sorte: "warn", texte: t.premiere };
        dessiner();
      },
      ajouter: function () { ajouter(); message = null; dessiner(); },
      retirer: function (i) { zones().splice(i, 1); message = null; dessiner(); },
      monter: function (i) { var z = zones(), x = z.splice(i, 1)[0]; z.splice(i - 1, 0, x); dessiner(); },
      forme: function (i, b) { zones()[i].shape = b.getAttribute("data-forme"); dessiner(); },
      cadre: function (i) { var c = cadreCarte(main); if (c) { zones()[i].box = c; zones()[i].libre = true; } dessiner(); },
      suivre: function (i) { var z = zones()[i], p = paysDe(z); if (p) { suivrePays(z, p); } o.rendre(); },
      annuler: function () { brouillon = null; message = null; o.rendre(); },
      enregistrer: enregistrer
    };
    sec.querySelectorAll("button[data-zone]").forEach(function (b) {
      var a = actions[b.getAttribute("data-zone")];
      if (b.getAttribute("data-zone") === "cadre" && !main.querySelector('svg[data-vbs="carte"]')) { b.hidden = true; }
      if (a) { b.addEventListener("click", function () {
        if (envoi || Vigie.demo()) { return; }
        revision++;
        a(Number(b.getAttribute("data-i")), b);
      }); }
    });
    // Frappe : gardée tout de suite ; page redessinée quand le champ est quitté.
    var champ = function (genre, garder) {
      sec.querySelectorAll('[data-zone="' + genre + '"]').forEach(function (c) {
        c.addEventListener("input", function () {
          if (envoi || Vigie.demo()) { return; }
          revision++;
          garder(zones()[Number(c.getAttribute("data-i"))], c);
        });
        c.addEventListener("change", dessiner);
      });
    };
    champ("nom", function (z, c) { z.name = c.value; });
    champ("surface", function (z, c) {
      var a = nombre(c.value);
      z.area_km2 = a === null ? c.value : a;
      c.parentNode.querySelector('[data-zone="taille"]').textContent = taille(t, z, lg);
    });
    champ("coord", function (z, c) {
      var a = nombre(c.value);
      z.box = z.box || ["", "", "", ""];
      z.box[Number(c.getAttribute("data-k"))] = a === null ? c.value : a;
      z.libre = true;
    });
    champ("ou", function (z, c) {
      var zs = zones(), avant = paysDe(z), p = pays.liste.filter(function (x) { return x.id === c.value; })[0];
      if (c.value === "contour") { return; }
      delete z.polygon;
      if (!p) { z.box = z.box || ["", "", "", ""]; z.libre = true; return; }
      z.box = p.box.slice();
      delete z.libre;
      suivrePays(z, p);
      // Nom proposé par la page : il suit le pays ; un nom écrit à la main est gardé.
      if (/^ZONE(_\d+)?$/.test(z.name) || z.name === "" || (avant && nomLibre(avant[lg], []) === z.name.replace(/_\d+$/, ""))) { z.name = nomLibre(p[lg], zs.filter(function (y) { return y !== z; })); }
    });
  }
  // Contours des zones (brouillon compris) pour la carte : [{nom, points: [[lat, lon], …]}].
  function contours(r) {
    return (brouillon || (r && Array.isArray(r.zones) ? r.zones : [])).map(function (z) {
      var b = z.box && z.box.map(nombre);
      var pts = z.polygon || (b && b.indexOf(null) < 0 && b[0] < b[2] && b[1] < b[3] ? [[b[2], b[1]], [b[2], b[3]], [b[0], b[3]], [b[0], b[1]]] : null);
      return pts ? { nom: String(z.name), points: pts } : null;
    }).filter(Boolean);
  }
  // Tuile de zone, d'après son nom (« NOM-H225-12C34 », « NOM-T100-… ») : {carre, km2}, ou null (grille unique).
  function tuile(nom) {
    var m = /^[A-Za-z0-9_]{1,16}-([HT])([1-9]\d{1,3})-\d+C\d+$/.exec(nom || "");
    return m ? { carre: m[1] === "T", km2: Number(m[2]) } : null;
  }
  return { panneau: panneau, brancher: brancher, reinitialiser: reinitialiser, contours: contours, tuile: tuile, surCarte: function (lg) { return TXT[lg].surCarte; } };
})();
