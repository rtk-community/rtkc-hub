// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › VBS. VBS éteint : l'état « fonction éteinte »
// (pastille au cadenas, phrase, bouton « Allumer le VBS » pour l'administrateur), quand
// GET /api/v1/vbs dit « enabled » faux. VBS allumé : les chiffres réels de GET /api/v1/vbs (point de
// montage, bases retenues, rovers servis, fichiers de vbsd), au design des panneaux Vigie, et
// l'interrupteur (« Éteindre le VBS », administrateur) et la vue détaillée : carte de couverture en
// SVG fait main (tuiles colorées selon la décision de vbsd, bases en repère, sondes en losange, fond
// du monde servi par le hub, /geo/monde.json, sans adresse extérieure), légende, résumé chiffré,
// bouton « Recalculer » (opérateur et administrateur, POST /api/v1/vbs/coverage/refresh) et outil
// « Décision pour une position » (GET /api/v1/vbs/decide, vbsd --decide). Données : GET
// /api/v1/vbs/coverage, /api/v1/vbs/probes, /api/v1/rovers/map (bases).
// Interrupteur propre au hub C : GET et PUT /api/v1/vbs/settings {enabled} (routes_vbs_actif.c) ;
// le hub régénère la sourcetable et le marqueur de vbsd, sans redémarrage. Avant, il fallait écrire
// VBS_ENABLE=1 dans la configuration du serveur et redémarrer ; VBS_ENABLE n'est plus que la valeur
// de départ, tant que rien n'est réglé ici.
// Mode démonstration (hub sans vraie base ni caster public) : un VBS FICTIF « allumé » (GET
// /api/v1/demo/vbs, routes_demo_vbs.c) remplace la vue : couverture inventée autour des bases fictives,
// sondes, bases retenues, rovers servis, décision inventée (GET /api/v1/demo/vbs/decide). Tout est
// marqué « fictif » ; vbsd n'est jamais appelé, rien n'est écrit ; « Recalculer » et l'interrupteur sont
// désactivés (l'interrupteur réel ne peut pas être actionné sur le VBS fictif).
/* global Vigie, VR */
(function () {
  "use strict";
  var TXT = {
    fr: {
      titre: "VBS (station virtuelle)", phrase: "Une base virtuelle calculée près de chaque rover, à partir des bases voisines.",
      pastille: "Éteinte sur ce hub", h2: "Cette fonction est éteinte sur ce hub.",
      p1: "Les bases virtuelles sont calculées par le service vbsd, qui reste au repos tant que le VBS est éteint.",
      p2: "Pour l’allumer, cliquez sur « Allumer le VBS » : le hub ajoute le point de montage VBS à sa sourcetable et démarre vbsd, sans redémarrage. Vos bases, vos comptes et vos réglages ne changent pas.",
      p2Lecteur: "Seul un administrateur peut l’allumer : vous voyez cette page en lecture seule.",
      allumer: "Allumer le VBS", eteindre: "Éteindre le VBS", inter: "Interrupteur du VBS",
      reglage: "Réglage", regVigie: "réglé dans Vigie", regDepart: "valeur de départ du serveur (VBS_ENABLE)",
      programme: "Programme vbsd", demande: "demandé", repos: "au repos", inconnuM: "pas encore informé",
      interX: "L’éteindre retire le point de montage VBS de la sourcetable et met vbsd au repos, sans redémarrage. Les rovers qui y sont connectés n’ont plus de base virtuelle.",
      interLecteur: "Seul un administrateur peut éteindre le VBS.",
      confAllumer: "Allumer le VBS ?\n\nLe hub ajoute le point de montage VBS à sa sourcetable et démarre vbsd. Le changement est journalisé.",
      confEteindre: "Éteindre le VBS ?\n\nLe point de montage VBS est retiré de la sourcetable et vbsd est mis au repos : les rovers qui l’utilisent n’ont plus de base virtuelle. Le changement est journalisé.",
      okAllume: "VBS allumé. vbsd démarre dans quelques secondes ; tous les services du hub le voient en 10 s au plus.",
      okEteint: "VBS éteint. vbsd est mis au repos dans quelques secondes ; tous les services du hub le voient en 10 s au plus.",
      casterAttente: " Le caster n’a pas encore rechargé sa configuration : le hub réessaie tout seul.",
      echec: "Le changement n’a pas été fait : ",
      manuel: "En savoir plus dans le manuel", inconnu: "L’état du VBS n’a pas pu être lu.",
      allume: "Allumé sur ce hub", etat: "État du service", pm: "Point de montage", tuiles: "Tuiles", repere: "Repère",
      decide: "Programme vbsd", decideOk: "présent", decideNon: "absent", bases: "Bases du VBS",
      total: "Bases connues", incluses: "Retenues", fiables: "Fiables", direct: "En direct", rovers: "Rovers",
      roversVbs: "Rovers servis par le VBS", roversPm: "Rovers sur le point de montage", flux: "Flux des bases vers vbsd",
      fichiers: "Fichiers de vbsd", present: "présent", absent: "absent",
      couv: "Couverture", couvAria: "Carte de couverture du VBS : une tuile par décision de vbsd, bases en cercle, sondes en losange",
      cVbs: "Station virtuelle", cNear: "Base la plus proche", cHors: "Hors couverture", cBase: "Base", cSonde: "Sonde",
      cVbsX: "vbsd sert une base virtuelle", cNearX: "vbsd refuse : le caster sert la base la plus proche (NEAR)", cHorsX: "aucune base autour",
      tuilesN: "Tuiles calculées", sondesN: "Sondes actives", basesN: "Bases sur la carte", calculee: "calculée ",
      recalculer: "Recalculer", recalculOk: "Calcul demandé : vbsd décide chaque tuile en tâche de fond (quelques minutes pour un réseau national). La carte se met à jour toute seule.",
      recalculEchec: "Le calcul n’a pas été demandé : ", recalculLecteur: "Seuls un opérateur ou un administrateur peuvent relancer le calcul.",
      vide0: "Aucune couverture calculée", videDecide: "vbsd n’est pas disponible dans ce conteneur (VBSD_BIN).",
      videFichiers: "Les fichiers de vbsd ne sont pas encore écrits par le hub.", videConf: "Aucune base de confiance : importez le document de coordonnées.",
      videCalcul: "Le calcul se lance en tâche de fond quand les fichiers changent, ou avec « Recalculer ».",
      aideCarte: "Survolez une tuile pour lire la décision de vbsd ; cliquez une tuile, une base ou une sonde pour remplir la position ci-dessous. Zoom : boutons « + » et « − », molette ou pincement ; glisser pour se déplacer ; « Tout voir » pour revenir à toute la couverture.",
      toutVoir: "Tout voir",
      fond: "Fond de carte servi par le hub (Natural Earth, domaine public), sans adresse extérieure. Frontières indicatives.",
      servie: "servie", refusee: "refusée", centre: "centre", baseProche: "base la plus proche", maitre: "maître", aux: "auxiliaire(s)", ligneMax: "ligne de base max",
      horsEnv: "hors de l’enveloppe des bases", dansEnv: "dans l’enveloppe des bases",
      decT: "Décision pour une position", decSous: "vbsd --decide, sur les fichiers écrits par le hub", lat: "Latitude (°)", lon: "Longitude (°)",
      demander: "Demander à vbsd", decAide: "Saisissez une position, ou cliquez une tuile, une base ou une sonde sur la carte : vbsd donne la tuile, la règle, le motif et la grappe retenue.",
      decInvalide: "Position invalide : latitude entre −90 et 90, longitude entre −180 et 180.", decEchec: "vbsd n’a pas répondu : ",
      decServi: "servie par vbsd (station virtuelle)", decRefuse: "refusée : le caster sert la base la plus proche",
      tuile: "Tuile", station: "station n°", grappe: "Grappe", recette: "Recette", secours: "Secours", aucuneBase: "Aucune base candidate autour de cette position.",
      thBase: "Base", thRepere: "Repère", thRec: "Récepteur", thRole: "Rôle", brut: "Sortie brute de vbsd", rempli: "Position remplie depuis ",
      laTuile: "la tuile ", laBase: "la base ", laSonde: "la sonde ",
      regles: { R0: "densité insuffisante", R1: "déjà couvert : le RTK direct gagne", R2: "grappe homogène", R3: "grappe tout-F9P", R4: "grappe mixte", R5: "hors enveloppe" },
      fxPhrase: "Démonstration : un VBS fictif, calculé autour des bases fictives, pour montrer à quoi ressemble cette page.",
      fxT: "VBS fictif (mode démonstration)", fxPastille: "Allumé (fictif)",
      fxP1: "Tout ce qui suit est inventé : couverture, sondes, bases, rovers et décisions. vbsd n’est pas appelé et rien n’est écrit (ni fichiers de vbsd, ni configuration du caster, ni sourcetable).",
      fxReel: "VBS réel de ce hub", fxReelOn: "allumé", fxReelOff: "éteint", fxReelX: "Le mode démonstration s’éteint tout seul à la première vraie base ; la page montre alors le VBS réel.",
      fxFichiers: "aucun fichier : VBS fictif", fxRecalcul: "« Recalculer » ne s’applique pas au VBS fictif.",
      fxInter: "L’interrupteur ne s’applique pas au VBS fictif. Pour régler le VBS réel, éteignez d’abord le mode démonstration (bandeau en haut de la page, ou Système › Données).",
      fxRovers: "Rovers servis par le VBS", fxRoversVide: "Aucun rover fictif servi.", fxMaitre: "maître", fxBasesT: "Bases retenues", fxLieu: "Lieu",
      fxDirect: "en direct", fxMuette: "muette", fxDecSous: "décision inventée par le mode démonstration (vbsd n’est pas appelé)",
      fxDemander: "Demander (fictif)", fxServi: "servie : station virtuelle (fictive)", fxRefuse: "refusée : le caster servirait la base la plus proche (fictif)", fxDecEchec: "La décision fictive n’a pas été donnée : ", fxReponse: "Décision fictive"
    },
    en: {
      titre: "VBS (virtual station)", phrase: "A virtual base computed near each rover, from the neighbouring bases.",
      pastille: "Off on this hub", h2: "This feature is off on this hub.",
      p1: "Virtual bases are computed by the vbsd service, which stays idle while the VBS is off.",
      p2: "To turn it on, click “Turn the VBS on”: the hub adds the VBS mountpoint to its sourcetable and starts vbsd, without a restart. Your bases, accounts and settings do not change.",
      p2Lecteur: "Only an administrator can turn it on: you see this page read-only.",
      allumer: "Turn the VBS on", eteindre: "Turn the VBS off", inter: "VBS switch",
      reglage: "Setting", regVigie: "set in Vigie", regDepart: "server starting value (VBS_ENABLE)",
      programme: "vbsd program", demande: "requested", repos: "idle", inconnuM: "not told yet",
      interX: "Turning it off removes the VBS mountpoint from the sourcetable and puts vbsd to rest, without a restart. Rovers connected to it no longer get a virtual base.",
      interLecteur: "Only an administrator can turn the VBS off.",
      confAllumer: "Turn the VBS on?\n\nThe hub adds the VBS mountpoint to its sourcetable and starts vbsd. The change is logged.",
      confEteindre: "Turn the VBS off?\n\nThe VBS mountpoint is removed from the sourcetable and vbsd is put to rest: rovers using it no longer get a virtual base. The change is logged.",
      okAllume: "VBS on. vbsd starts within a few seconds; every hub service sees it within 10 s.",
      okEteint: "VBS off. vbsd goes to rest within a few seconds; every hub service sees it within 10 s.",
      casterAttente: " The caster has not reloaded its configuration yet: the hub retries on its own.",
      echec: "The change was not made: ",
      manuel: "Read more in the manual", inconnu: "The VBS state could not be read.",
      allume: "On on this hub", etat: "Service state", pm: "Mountpoint", tuiles: "Tiles", repere: "Frame",
      decide: "vbsd program", decideOk: "present", decideNon: "missing", bases: "VBS bases",
      total: "Known bases", incluses: "Kept", fiables: "Trusted", direct: "Live", rovers: "Rovers",
      roversVbs: "Rovers served by the VBS", roversPm: "Rovers on the mountpoint", flux: "Base feeds to vbsd",
      fichiers: "vbsd files", present: "present", absent: "missing",
      couv: "Coverage", couvAria: "VBS coverage map: one tile per vbsd decision, bases as circles, probes as diamonds",
      cVbs: "Virtual station", cNear: "Nearest base", cHors: "Out of coverage", cBase: "Base", cSonde: "Probe",
      cVbsX: "vbsd serves a virtual base", cNearX: "vbsd refuses: the caster serves the nearest base (NEAR)", cHorsX: "no base around",
      tuilesN: "Tiles computed", sondesN: "Active probes", basesN: "Bases on the map", calculee: "computed ",
      recalculer: "Recompute", recalculOk: "Computation requested: vbsd decides each tile in the background (a few minutes for a national network). The map updates on its own.",
      recalculEchec: "The computation was not requested: ", recalculLecteur: "Only an operator or an administrator can restart the computation.",
      vide0: "No coverage computed", videDecide: "vbsd is not available in this container (VBSD_BIN).",
      videFichiers: "The hub has not written the vbsd files yet.", videConf: "No trusted base: import the coordinates document.",
      videCalcul: "The computation runs in the background when the files change, or with “Recompute”.",
      aideCarte: "Hover a tile to read the vbsd decision; click a tile, a base or a probe to fill in the position below. Zoom: “+” and “−” buttons, mouse wheel or pinch; drag to move; “Show all” to go back to the whole coverage.",
      toutVoir: "Show all",
      fond: "Base map served by the hub (Natural Earth, public domain), with no outside address. Borders are indicative.",
      servie: "served", refusee: "refused", centre: "centre", baseProche: "nearest base", maitre: "master", aux: "auxiliary base(s)", ligneMax: "longest baseline",
      horsEnv: "outside the hull of the bases", dansEnv: "inside the hull of the bases",
      decT: "Decision for a position", decSous: "vbsd --decide, on the files written by the hub", lat: "Latitude (°)", lon: "Longitude (°)",
      demander: "Ask vbsd", decAide: "Enter a position, or click a tile, a base or a probe on the map: vbsd gives the tile, the rule, the reason and the chosen cluster.",
      decInvalide: "Invalid position: latitude between −90 and 90, longitude between −180 and 180.", decEchec: "vbsd did not answer: ",
      decServi: "served by vbsd (virtual station)", decRefuse: "refused: the caster serves the nearest base",
      tuile: "Tile", station: "station no.", grappe: "Cluster", recette: "Recipe", secours: "Backup", aucuneBase: "No candidate base around this position.",
      thBase: "Base", thRepere: "Frame", thRec: "Receiver", thRole: "Role", brut: "Raw vbsd output", rempli: "Position filled in from ",
      laTuile: "tile ", laBase: "base ", laSonde: "probe ",
      regles: { R0: "density too low", R1: "already covered: direct RTK wins", R2: "homogeneous cluster", R3: "all-F9P cluster", R4: "mixed cluster", R5: "outside the hull" },
      fxPhrase: "Demo: a made-up VBS, computed around the demo bases, to show what this page looks like.",
      fxT: "Made-up VBS (demo mode)", fxPastille: "On (made-up)",
      fxP1: "Everything below is made up: coverage, probes, bases, rovers and decisions. vbsd is not called and nothing is written (no vbsd files, no caster configuration, no sourcetable).",
      fxReel: "Real VBS of this hub", fxReelOn: "on", fxReelOff: "off", fxReelX: "The demo mode turns itself off at the first real base; the page then shows the real VBS.",
      fxFichiers: "no file: made-up VBS", fxRecalcul: "“Recompute” does not apply to the made-up VBS.",
      fxInter: "The switch does not apply to the made-up VBS. To set the real VBS, first turn the demo mode off (banner at the top of the page, or System › Data).",
      fxRovers: "Rovers served by the VBS", fxRoversVide: "No made-up rover served.", fxMaitre: "master", fxBasesT: "Kept bases", fxLieu: "Place",
      fxDirect: "live", fxMuette: "silent", fxDecSous: "decision made up by the demo mode (vbsd is not called)",
      fxDemander: "Ask (made-up)", fxServi: "served: virtual station (made-up)", fxRefuse: "refused: the caster would serve the nearest base (made-up)", fxDecEchec: "The made-up decision was not given: ", fxReponse: "Made-up decision"
    }
  };
  function kv(k, v) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;padding:9px 0;border-top:1px solid var(--line);font-size:14px"><span style="color:var(--ink2)">' +
      k + '</span><span style="font-family:\'IBM Plex Mono\',monospace;text-align:right">' + v + "</span></div>";
  }
  function n(x, lg) { return typeof x === "number" ? VR.nombre(x, lg) : "—"; }
  // Message du dernier changement (gardé jusqu'au changement suivant ou à la sortie de la page).
  var message = null;
  function admin(d) { return !!(d.me && d.me.role === "admin"); }
  function msg() { return message ? VR.message(message.sorte, message.texte) : ""; }
  // Interrupteur (VBS allumé) : réglage, état du programme vbsd, bouton « Éteindre » (administrateur).
  function interrupteur(t, d) {
    var r = d.reg, mk = r && r.marker;
    var prog = !mk ? "—" : mk.active ? t.demande : mk.present ? t.repos : t.inconnuM;
    return '<div class="g"><section class="p c12" data-vbs="interrupteur">' + VR.tete("reglages", t.inter, VR.point("ok", t.allume)) + msg() +
      (r ? kv(t.reglage, r.origin === "reglage" ? t.regVigie : t.regDepart) + kv(t.programme, prog) : "") +
      '<p style="margin:14px 0 0;font-size:13.5px;line-height:1.5;color:var(--ink2);max-width:62ch">' + (admin(d) ? t.interX : t.interLecteur) + "</p>" +
      (admin(d) ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.bouton(t.eteindre, { icone: "coupe", attrs: ' data-vbs="eteindre"' }) + "</div>" : "") +
      "</section></div>";
  }
  // ---- Vue détaillée : couverture (tuiles de vbsd), bases, sondes, décision pour une position.
  // Trois classes, comme le caster les sert : station virtuelle (vbsd sert), base la plus proche (vbsd
  // refuse, le caster sert NEAR), hors couverture (aucune base autour : vbsd écrit « no bases »).
  function f1(x) { return x.toFixed(1); }
  function num(x) { var v = typeof x === "number" ? x : typeof x === "string" && x !== "" ? Number(x) : NaN; return isFinite(v) ? v : null; }
  function sansBase(x) { return num(x.nearest_km) === 0 && /no bases/.test(x.reason || ""); }
  function classe(x) { return x.served ? "vbs" : sansBase(x) ? "hors" : "near"; }
  var COUL = { vbs: "var(--ok)", near: "var(--warn)", hors: "var(--line)" };
  function km(x, lg) { var v = num(x); return v === null ? "—" : VR.nombre(v, lg, v < 10 ? 1 : 0) + " km"; }
  // Fond du monde (contours simplifiés servis par le hub), lu une fois par visite, hors des données de
  // la page (la coquille compare les données d'une relecture à l'autre).
  var monde = null;
  function chargerMonde() {
    if (monde) { return Promise.resolve(monde); }
    return fetch("/geo/monde.json", { credentials: "same-origin" }).then(function (r) { return r.ok ? r.json() : null; })
      .then(function (j) { monde = j && Array.isArray(j.features) ? j.features : []; return monde; }, function () { monde = []; return monde; });
  }
  function boite(g) {
    if (g._b) { return g._b; }
    var b = [Infinity, Infinity, -Infinity, -Infinity];
    var voir = function (c) { if (typeof c[0] === "number") { b[0] = Math.min(b[0], c[0]); b[1] = Math.min(b[1], c[1]); b[2] = Math.max(b[2], c[0]); b[3] = Math.max(b[3], c[1]); } else { c.forEach(voir); } };
    voir(g.coordinates || []);
    g._b = b;
    return b;
  }
  function trace(g, P) {
    var polys = g.type === "Polygon" ? [g.coordinates] : g.type === "MultiPolygon" ? g.coordinates : [], d = [];
    polys.forEach(function (poly) {
      poly.forEach(function (ring) {
        var px = null, py = null, pts = [];
        ring.forEach(function (c) {
          var x = P.X(c[0]), y = P.Y(c[1]);
          if (px === null || Math.abs(x - px) + Math.abs(y - py) >= 1.5) { pts.push(f1(x) + " " + f1(y)); px = x; py = y; }
        });
        if (pts.length >= 3) { d.push("M" + pts.join("L") + "Z"); }
      });
    });
    return d.join("");
  }
  // Tuiles, bases et sondes : chaînes SVG (pas de createElementNS), une infobulle <title> par élément.
  // data-pos="lat lon libellé" : un clic remplit la position de l'outil « Décision ».
  function carte(lg, t, tuiles, bases, sondes, carre) {
    var la0 = 90, la1 = -90, lo0 = 180, lo1 = -180, somme = 0;
    tuiles.forEach(function (x) { la0 = Math.min(la0, x.lat); la1 = Math.max(la1, x.lat); lo0 = Math.min(lo0, x.lon); lo1 = Math.max(lo1, x.lon); somme += x.lat; });
    // Cadrage de départ (« Tout voir ») : l'emprise des tuiles calculées, petite marge (4 %, et au moins le
    // rayon d'une tuile, pour la voir entière), 0,5° au moins de côté.
    var rDeg = (carre ? 7.5 * Math.SQRT2 : 15 / Math.SQRT2) / 111.32 + 0.02;
    var mla = Math.max(rDeg, (la1 - la0) * 0.04), mlo = Math.max(rDeg / Math.max(Math.cos(somme / tuiles.length * Math.PI / 180), 0.2), (lo1 - lo0) * 0.04);
    la0 -= mla; la1 += mla; lo0 -= mlo; lo1 += mlo;
    if (lo1 - lo0 < 0.5) { var mx = (lo0 + lo1) / 2; lo0 = mx - 0.25; lo1 = mx + 0.25; }
    if (la1 - la0 < 0.5) { var my = (la0 + la1) / 2; la0 = my - 0.25; la1 = my + 0.25; }
    // Projection de Mercator (fond-carte.js), celle des fonds de carte en ligne : la carte peut se poser sur
    // le fond OpenFreeMap (réglage allumé). R : unités du dessin par radian.
    var M = VigieFond.mercator, rad = Math.PI / 180, cosm = Math.max(Math.cos(somme / tuiles.length * rad), 0.2);
    var W = VR.tel() ? 600 : 1000, pad = 16, sc = (W - 2 * pad) / ((lo1 - lo0) * rad), hm = M(la1) - M(la0);
    // Carte haute si l'emprise l'est (jusqu'à 0,8 × la largeur, 1 × sur téléphone) : moins de marge vide.
    var H = Math.round(Math.min(Math.max(hm * sc + 2 * pad, 260), W * (VR.tel() ? 1 : 0.8)));
    sc = Math.min(sc, (H - 2 * pad) / hm);
    var ox = (W - (lo1 - lo0) * rad * sc) / 2, oy = (H - hm * sc) / 2, m0 = M(la1) + oy / sc;
    var P = { X: function (lon) { return ox + (lon - lo0) * rad * sc; }, Y: function (lat) { return oy + (M(la1) - M(lat)) * sc; } };
    var b = [lo0 - ox / (rad * sc), VigieFond.mercatorInverse(M(la0) - oy / sc), lo1 + ox / (rad * sc), VigieFond.mercatorInverse(m0)];
    var dans = function (p) { return p.lat >= b[1] && p.lat <= b[3] && p.lon >= b[0] && p.lon <= b[2]; };
    // Rayon circonscrit d'une tuile : 15 km de côté pour le carré, hexagone de même surface (≈ 15/√2 km).
    var r = Math.max(1.5, (carre ? 7.5 * Math.SQRT2 : 15 / Math.SQRT2) / 6371 / cosm * sc);
    // Tuiles en vrai hexagone (ou carré) dès qu'elles font plus d'un point : le zoom les agrandit.
    var forme = function (cx, cy) {
      if (r < 1.2) { return '<circle cx="' + f1(cx) + '" cy="' + f1(cy) + '" r="' + f1(r) + '"'; }
      if (carre) { var c = r / Math.SQRT2; return '<rect x="' + f1(cx - c) + '" y="' + f1(cy - c) + '" width="' + f1(2 * c) + '" height="' + f1(2 * c) + '"'; }
      var pts = [];
      for (var k = 0; k < 6; k++) { var a = Math.PI / 6 + k * Math.PI / 3; pts.push(f1(cx + r * Math.cos(a)) + "," + f1(cy + r * Math.sin(a))); }
      return '<polygon points="' + pts.join(" ") + '"';
    };
    var fin = r < 1.2 ? "circle" : carre ? "rect" : "polygon";
    // data-zoom : zoom de la coquille (coquille.js : boutons, molette, pincement, glisser) par le seul
    // viewBox, sans redessiner les tuiles ; gardé d'un rendu à l'autre tant que le cadre (la clé) ne change pas.
    var reel = VigieFond.actif();
    var o = ['<div data-zoom-cadre data-vbs="cadre" style="position:relative">' + VigieFond.place(),
      '<svg role="img" aria-label="' + VR.esc(t.couvAria) + '" data-zoom="vbs|' + [lo0, la1, sc, W, H].map(function (z) { return z.toFixed(4); }).join(",") +
      '" data-geo="' + b[0].toFixed(6) + "," + m0.toFixed(9) + "," + sc.toFixed(6) + '" viewBox="0 0 ' + W + " " + H + '" style="' + VigieFond.surFond() + 'width:100%;height:auto;display:block;cursor:pointer" data-vbs="carte">',
      '<rect data-vbs="mer" width="' + W + '" height="' + H + '" rx="10" style="fill:' + (reel ? "none" : "color-mix(in srgb,var(--G) 9%,var(--p))") + '"/>'];
    (reel ? [] : monde || []).forEach(function (f) {
      var g = f && f.geometry;
      if (!g) { return; }
      var fb = boite(g);
      if (fb[2] < b[0] || fb[0] > b[2] || fb[3] < b[1] || fb[1] > b[3]) { return; }
      var d = trace(g, P);
      if (d) { o.push('<path data-vbs="terre" d="' + d + '" fill-rule="evenodd" stroke-opacity=".5" stroke-width="1.2" vector-effect="non-scaling-stroke" style="fill:var(--p2);stroke:var(--ink2)"/>'); }
    });
    tuiles.forEach(function (x) {
      var c = classe(x), ti = [(x.tile || "?") + " · " + (x.served ? t.servie : t.refusee) + " (" + (x.rule || "?") + (t.regles[x.rule] ? ", " + t.regles[x.rule] : "") + ")", x.reason || "",
        t.baseProche + " " + (sansBase(x) ? "—" : km(x.nearest_km, lg)) + (x.served && x.master ? " · " + t.maitre + " " + x.master + ", " + (num(x.naux) === null ? "—" : x.naux) + " " + t.aux + ", " + t.ligneMax + " " + km(x.longest_km, lg) : ""),
        t.centre + " " + VR.nombre(x.lat, lg, 4) + " · " + VR.nombre(x.lon, lg, 4)].filter(Boolean).join("\n");
      o.push(forme(P.X(x.lon), P.Y(x.lat)) + ' data-classe="' + c + '" data-pos="' + x.lat + " " + x.lon + " " + VR.esc(t.laTuile + (x.tile || "")) + '" fill-opacity=".72" stroke-width=".6" vector-effect="non-scaling-stroke" style="fill:' + COUL[c] +
        ";stroke:" + (c === "hors" ? "var(--ink2)" : "var(--p)") + '"><title>' + VR.esc(ti) + "</title></" + fin + ">");
    });
    // Repères (classe mk : la coquille leur garde leur taille à l'écran quand on zoome) ; leurs noms sont
    // dessinés après toutes les tuiles, sur une plaque de la couleur de la carte (lisibles en clair et en
    // sombre), dans un groupe placé au repère et mis à l'échelle par placerNoms (même taille à l'écran).
    var noms = [];
    var nom = function (X, Y, texte, dx) {
      noms.push('<g data-vbs="nom" data-x="' + f1(X) + '" data-y="' + f1(Y) + '" data-l="' + f1(texte.length * 6.6 + 8) + '" data-dx="' + dx + '" transform="translate(' + f1(X) + " " + f1(Y) + ')" style="pointer-events:none">' +
        '<rect x="' + dx + '" y="-8.5" width="' + f1(texte.length * 6.6 + 8) + '" height="16" rx="4" fill-opacity=".9" stroke-width="1" style="fill:var(--p);stroke:var(--line)"/>' +
        '<text x="' + (dx + 4) + '" y="3.8" font-size="11" style="fill:var(--ink);' + VR.MONO + '">' + VR.esc(texte) + "</text></g>");
    };
    bases.filter(dans).forEach(function (x) {
      var X = P.X(x.lon), Y = P.Y(x.lat);
      o.push('<circle class="mk" data-vbs="base" data-pos="' + x.lat + " " + x.lon + " " + VR.esc(t.laBase + x.mp) + '" cx="' + f1(X) + '" cy="' + f1(Y) + '" r="4.5" stroke-width="1.8" style="fill:var(--p);stroke:var(--ink)"><title>' +
        VR.esc(t.cBase + " " + x.mp) + "</title></circle>");
      nom(X, Y, x.mp, 7);
    });
    sondes.filter(dans).forEach(function (x) {
      var X = P.X(x.lon), Y = P.Y(x.lat);
      o.push('<path class="mk" data-vbs="sonde" data-pos="' + x.lat + " " + x.lon + " " + VR.esc(t.laSonde + x.name) + '" d="M' + f1(X) + " " + f1(Y - 6) + "L" + f1(X + 6) + " " + f1(Y) + "L" + f1(X) + " " + f1(Y + 6) + "L" + f1(X - 6) + " " + f1(Y) +
        'Z" stroke-width="1.5" style="fill:var(--E);stroke:var(--p)"><title>' + VR.esc(t.cSonde + " " + x.name) + "</title></path>");
      nom(X, Y, x.name, 8);
    });
    o.push(noms.join(""), "</svg>",
      // « Tout voir » en toutes lettres (le bouton à quatre coins de la coquille fait de même).
      '<span role="button" tabindex="0" data-zoom-action="recadrer" data-vbs="tout-voir" style="position:absolute;left:10px;bottom:10px;padding:6px 12px;border-radius:10px;' +
        'border:1px solid var(--line);background:var(--p);color:var(--ink);font-size:13px;cursor:pointer">' + t.toutVoir + "</span>",
      Vigie.zoomBoutons(lg), "</div>");
    return o.join("");
  }
  // Noms des repères : même taille à l'écran quel que soit le zoom (groupe mis à l'échelle autour du
  // repère), et ceux qui chevaucheraient un nom déjà posé sont masqués (fort dézoom) ; appelé au branchement
  // et à chaque changement du viewBox (zoom de la coquille).
  function placerNoms(svg) {
    var v = svg.getAttribute("viewBox").split(/[\s,]+/).map(Number), W = Number((svg.getAttribute("data-zoom") || "").split(",")[3]);
    var k = W > 0 && v[2] > 0 ? Math.min(1, v[2] / W) : 1, poses = [];
    svg.querySelectorAll('g[data-vbs="nom"]').forEach(function (g) {
      var X = Number(g.getAttribute("data-x")), Y = Number(g.getAttribute("data-y")), dx = Number(g.getAttribute("data-dx")), L = Number(g.getAttribute("data-l"));
      g.setAttribute("transform", "translate(" + X + " " + Y + ")" + (k < 1 ? " scale(" + k.toFixed(4) + ")" : ""));
      var b = [X + dx * k, Y - 8.5 * k, X + (dx + L) * k, Y + 7.5 * k];
      var gene = poses.some(function (a) { return b[0] < a[2] && a[0] < b[2] && b[1] < a[3] && a[1] < b[3]; });
      if (gene) { g.setAttribute("visibility", "hidden"); } else { g.removeAttribute("visibility"); poses.push(b); }
    });
  }
  function cle(couleur, bord, texte, n, lg, forme) {
    var f = forme === "rond" ? "border-radius:50%;" : forme === "losange" ? "transform:rotate(45deg) scale(serveur d’essai);" : "border-radius:3px;";
    return '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13.5px;color:var(--ink)"><span aria-hidden="true" style="flex:none;width:14px;height:14px;' + f +
      "background:" + couleur + ";border:1.5px solid " + bord + '"></span>' + texte + (n === null ? "" : ' <b style="' + VR.MONO + ';font-weight:600">' + VR.nombre(n, lg) + "</b>") + "</span>";
  }
  var messageCouv = null, messageDec = null, decision0 = null, pos = { lat: "", lon: "" };
  function role(d) { return d.me && d.me.role; }
  function couverture(lg, t, v, d, fx) {
    var cv = d.cov, tuiles = ((cv && cv.tiles) || []).map(function (x) {
      var o = {};
      for (var k in x) { if (Object.prototype.hasOwnProperty.call(x, k)) { o[k] = x[k]; } }
      o.lat = num(x.clat); o.lon = num(x.clon);
      return o;
    }).filter(function (x) { return x.lat !== null && x.lon !== null; });
    var sondes = (d.sondes || []).filter(function (x) { return x.enabled && num(x.lat) !== null && num(x.lon) !== null; }).map(function (x) { return { lat: num(x.lat), lon: num(x.lon), name: String(x.name || x.id) }; });
    var n = { vbs: 0, near: 0, hors: 0 };
    tuiles.forEach(function (x) { n[classe(x)]++; });
    var op = role(d) === "operator" || role(d) === "admin";
    var droite = tuiles.length ? VR.nombre(tuiles.length, lg) + " · " + t.calculee + VR.moment(cv.computed_at, lg) : "";
    var h = '<div class="g"><section class="p c12" data-vbs="couverture">' + VR.tete("vbs", t.couv + (fx ? Vigie.fictif(lg) : ""), droite) + (messageCouv && !fx ? VR.message(messageCouv.sorte, messageCouv.texte) : "");
    if (!tuiles.length) {
      var f = v.files || {}, pourquoi = !v.decide_available ? t.videDecide : !((f.base_cache || {}).present && (f.coordinates || {}).present) ? t.videFichiers :
        !num((v.bases || {}).trusted) ? t.videConf : t.videCalcul;
      h += VR.vide("horloge", t.vide0, pourquoi);
    } else {
      var pc = function (k) { return " <span style=\"color:var(--mut);font-size:13px\">" + VR.nombre(100 * n[k] / tuiles.length, lg) + " %</span>"; };
      h += '<div data-vbs="resume" style="display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px;margin:0 0 14px">' +
        [[t.tuilesN, VR.nombre(tuiles.length, lg)], [t.cVbs, VR.nombre(n.vbs, lg) + pc("vbs")], [t.cNear, VR.nombre(n.near, lg) + pc("near")], [t.cHors, VR.nombre(n.hors, lg) + pc("hors")],
          [t.sondesN, VR.nombre(sondes.length, lg)]].map(function (x) {
          return '<div style="background:var(--p2);border-radius:10px;padding:10px 12px"><div style="font-size:12.5px;color:var(--mut)">' + x[0] + '</div><div style="' + VR.MONO + ';font-size:20px;font-weight:600">' + x[1] + "</div></div>";
        }).join("") + "</div>" +
        '<div data-vbs="legende" style="display:flex;flex-wrap:wrap;gap:8px 20px;margin:0 0 12px">' +
        cle(COUL.vbs, "var(--p)", t.cVbs, n.vbs, lg) + cle(COUL.near, "var(--p)", t.cNear, n.near, lg) + cle(COUL.hors, "var(--ink2)", t.cHors, n.hors, lg) +
        cle("var(--p)", "var(--ink)", t.cBase, null, lg, "rond") + cle("var(--E)", "var(--p)", t.cSonde, null, lg, "losange") + "</div>" +
        carte(lg, t, tuiles, d.bases || [], sondes, v.tiles === "square") +
        '<p style="margin:10px 0 0;font-size:13px;color:var(--ink2);line-height:1.5">' + t.aideCarte + " " + t.cVbs + " : " + t.cVbsX + ". " + t.cNear + " : " + t.cNearX + ". " + t.cHors + " : " + t.cHorsX + ".</p>" +
        '<p style="margin:6px 0 0;font-size:12.5px;color:var(--mut)">' + t.fond + "</p>";
    }
    // VBS fictif : « Recalculer » désactivé (rien à recalculer, vbsd n'est pas appelé).
    h += '<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center;margin-top:14px">' +
      (fx ? VR.bouton(t.recalculer, { icone: "recharger", attrs: ' data-vbs="recalculer" disabled aria-disabled="true"' }).replace('cursor:pointer;', 'cursor:not-allowed;opacity:.5;') +
        '<span style="font-size:13px;color:var(--mut)">' + t.fxRecalcul + "</span>" :
        op ? VR.bouton(t.recalculer, { icone: "recharger", attrs: ' data-vbs="recalculer"' }) : '<span style="font-size:13px;color:var(--mut)">' + t.recalculLecteur + "</span>") + "</div>";
    return h + "</section></div>";
  }
  function decisionHtml(lg, t, x, fx) {
    var bases = Array.isArray(x.bases) ? x.bases : [];
    var proche = !bases.length && num(x.nearest_km) === 0 ? "—" : km(x.nearest_km, lg);
    var env = x.inside_hull === true ? t.dansEnv : x.inside_hull === false ? t.horsEnv : "";
    var h = '<div data-vbs="reponse" style="margin-top:14px">' + (fx ? '<p style="margin:0 0 8px;font-size:13px;color:var(--mut)">' + t.fxReponse + Vigie.fictif(lg) + "</p>" : "") +
      VR.point(x.served ? "ok" : "warn", x.served ? (fx ? t.fxServi : t.decServi) : (fx ? t.fxRefuse : t.decRefuse)) +
      '<p style="margin:8px 0 6px;font-size:14px"><span style="' + VR.MONO + '">' + VR.esc(x.rule || "?") + "</span>" + (t.regles[x.rule] ? " · " + t.regles[x.rule] : "") + " — " + VR.esc(x.reason || "") + "</p>" +
      kv(t.tuile, VR.esc(x.tile || "—") + (num(x.staid) !== null ? " (" + t.station + " " + x.staid + ")" : "")) +
      kv(t.centre, num(x.centre_lat) !== null && num(x.centre_lon) !== null ? VR.nombre(num(x.centre_lat), lg, 5) + " · " + VR.nombre(num(x.centre_lon), lg, 5) + (num(x.h) !== null ? " · h " + VR.nombre(num(x.h), lg, 1) + " m" : "") : "—") +
      kv(t.baseProche, proche) +
      (x.master ? kv(t.grappe, t.maitre + " " + VR.esc(x.master) + ", " + (num(x.naux) === null ? "—" : x.naux) + " " + t.aux + ", " + t.ligneMax + " " + km(x.longest_km, lg) + (env ? ", " + env : "")) : "") +
      (x.recipe ? kv(t.recette, VR.esc(x.recipe)) : "") + (x.backup ? kv(t.secours, VR.esc(x.backup)) : "");
    if (bases.length) {
      var th = function (s) { return '<th style="text-align:left;padding:8px 10px 8px 0;font-size:12.5px;color:var(--mut);font-weight:500">' + s + "</th>"; };
      var td = function (s) { return '<td style="padding:8px 10px 8px 0;border-top:1px solid var(--line);font-size:13.5px">' + s + "</td>"; };
      h += '<div style="overflow-x:auto;margin-top:10px"><table style="border-collapse:collapse;width:100%"><thead><tr>' + th(t.thBase) + th(t.thRepere) + th(t.thRec) + th(t.thRole) + "</tr></thead><tbody>" +
        bases.map(function (b) { return "<tr>" + td('<span style="' + VR.MONO + '">' + VR.esc(b.mp || "—") + "</span>") + td(VR.esc(b.frame || "—")) + td(VR.esc(b.rec || "—")) + td(VR.esc(b.role || "—")) + "</tr>"; }).join("") + "</tbody></table></div>";
    } else {
      h += '<p style="margin:10px 0 0;font-size:13.5px;color:var(--mut)">' + t.aucuneBase + "</p>";
    }
    return h + '<details style="margin-top:10px;font-size:13px"><summary>' + t.brut + '</summary><pre style="white-space:pre-wrap;' + VR.MONO + ';font-size:12px">' + VR.esc(x.raw || "") + "</pre></details></div>";
  }
  function decision(lg, t, fx) {
    var champ = function (nom, lib, ex) {
      return '<label style="display:flex;flex-direction:column;gap:6px;font-size:13px;color:var(--ink2)">' + lib + '<input name="' + nom + '" inputmode="decimal" autocomplete="off" placeholder="' + ex + '" value="' + VR.esc(pos[nom]) +
        '" style="width:150px;min-height:44px;padding:0 12px;border-radius:10px;border:1px solid var(--line);background:var(--p);color:var(--ink);font:15px \'IBM Plex Mono\',monospace"></label>';
    };
    return '<div class="g"><section class="p c12" data-vbs="decision">' + VR.tete("vbs", t.decT + (fx ? Vigie.fictif(lg) : ""), VR.esc(fx ? t.fxDecSous : t.decSous)) +
      '<form data-vbs="decider"' + (fx ? ' data-fictif-vbs' : "") + ' style="display:flex;gap:12px;flex-wrap:wrap;align-items:flex-end">' + champ("lat", t.lat, "44.23") + champ("lon", t.lon, "4.81") +
      VR.bouton(fx ? t.fxDemander : t.demander, { primaire: true, icone: "fleche", attrs: ' data-vbs="demander"' }).replace('type="button"', 'type="submit"') + "</form>" +
      (messageDec ? VR.message(messageDec.sorte, messageDec.texte) : "") +
      (decision0 ? decisionHtml(lg, t, decision0, fx) : '<p style="margin:12px 0 0;font-size:13.5px;color:var(--ink2)">' + t.decAide + "</p>") + "</section></div>";
  }
  // VBS allumé : chiffres réels de GET /api/v1/vbs.
  function allume(lg, t, v, d) {
    var b = v.bases || {}, s = v.sessions || {}, f = v.files || {};
    var fic = function (x) { return x && x.present ? t.present : t.absent; };
    return VR.ph(t.titre, t.phrase, "") + '<div class="g">' +
      '<section class="p c6">' + VR.tete("caster", t.etat, VR.point("ok", t.allume)) +
        kv(t.pm, VR.esc(v.mountpoint || "—")) + kv(t.tuiles, VR.esc(v.tiles || "—")) + kv(t.repere, VR.esc(v.frame || "—")) +
        kv(t.decide, v.decide_available ? t.decideOk : t.decideNon) + "</section>" +
      '<section class="p c6">' + VR.tete("caster", t.bases, "") + kv(t.total, n(b.total, lg)) + kv(t.incluses, n(b.included, lg)) +
        kv(t.fiables, n(b.trusted, lg)) + kv(t.direct, n(b.live, lg)) + "</section>" +
      '<section class="p c6">' + VR.tete("caster", t.rovers, "") + kv(t.roversVbs, n(s.rovers_vbs, lg)) + kv(t.roversPm, n(s.rovers_on_mountpoint, lg)) +
        kv(t.flux, n(s.vbsd_feeds, lg)) + "</section>" +
      '<section class="p c6">' + VR.tete("caster", t.fichiers, VR.esc(f.dir || "")) + kv("base_cache.json", fic(f.base_cache)) +
        kv("coordinates.json", fic(f.coordinates)) + "</section></div>" +
      "<!-- vigie:ajouts -->" + couverture(lg, t, v, d) + decision(lg, t) + interrupteur(t, d);
  }
  // ---- VBS fictif du mode démonstration (GET /api/v1/demo/vbs) : tout est marqué « fictif », les deux
  // boutons qui agiraient sur le VBS (« Recalculer », interrupteur) sont désactivés.
  function sansClic(html) { return html.replace("cursor:pointer;", "cursor:not-allowed;opacity:.5;"); }
  function interrupteurFictif(lg, t) {
    return '<div class="g"><section class="p c12" data-vbs="interrupteur">' + VR.tete("reglages", t.inter + Vigie.fictif(lg), VR.point("ok", t.fxPastille)) +
      '<p style="margin:0;font-size:13.5px;line-height:1.5;color:var(--ink2);max-width:62ch">' + t.fxInter + "</p>" +
      '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + sansClic(VR.bouton(t.eteindre, { icone: "coupe", attrs: ' data-vbs="eteindre" disabled aria-disabled="true"' })) + "</div></section></div>";
  }
  function fictif(lg, t, d) {
    var x = d.demoVbs, v = x.status || {}, b = v.bases || {}, s = v.sessions || {}, fic = Vigie.fictif(lg);
    var rovers = Array.isArray(x.rovers) ? x.rovers : [], bases = Array.isArray(x.bases) ? x.bases : [];
    var petit = function (c) { return '<span style="font-size:12.5px;color:var(--mut)">' + c + "</span>"; };
    var avis = '<div class="g"><section class="p c12" data-vbs="fictif" style="border-style:dashed">' + VR.tete("vbs", t.fxT + fic, VR.point("ok", t.fxPastille)) +
      '<p style="margin:0 0 6px;font-size:14px;line-height:1.5;color:var(--ink2);max-width:90ch">' + t.fxP1 + "</p>" +
      kv(t.fxReel, d.vbs && d.vbs.enabled === true ? t.fxReelOn : t.fxReelOff) +
      '<p style="margin:10px 0 0;font-size:13px;color:var(--mut)">' + t.fxReelX + "</p></section></div>";
    var etat = '<section class="p c6" data-vbs="etat">' + VR.tete("caster", t.etat + fic, VR.point("ok", t.fxPastille)) +
      kv(t.pm, VR.esc(v.mountpoint || "—")) + kv(t.tuiles, VR.esc(v.tiles || "—")) + kv(t.repere, VR.esc(v.frame || "—")) + kv(t.fichiers, t.fxFichiers) + "</section>";
    var nb = '<section class="p c6">' + VR.tete("caster", t.bases + fic, "") + kv(t.total, n(b.total, lg)) + kv(t.incluses, n(b.included, lg)) +
      kv(t.fiables, n(b.trusted, lg)) + kv(t.direct, n(b.live, lg)) + kv(t.roversVbs, n(s.rovers_vbs, lg)) + "</section>";
    var rv = '<section class="p c12" data-vbs="rovers">' + VR.tete("caster", t.fxRovers + fic, VR.nombre(rovers.length, lg)) + (rovers.length ? rovers.map(function (r) {
      return '<div data-vbs="rover" style="display:flex;justify-content:space-between;gap:12px;padding:9px 0;border-top:1px solid var(--line);font-size:14px"><span style="min-width:0">' +
        VR.esc(r.name || "—") + "<br>" + petit(VR.esc(r.label || "") + " · " + VR.nombre(num(r.lat), lg, 3) + " · " + VR.nombre(num(r.lon), lg, 3)) + '</span><span style="text-align:right;' + VR.MONO + '">' +
        VR.esc(r.rule || "?") + " · " + VR.esc(r.tile || "") + "<br>" + petit(t.fxMaitre + " " + VR.esc(r.master || "—") + ", " + km(r.master_km, lg) + ", " + (num(r.naux) === null ? "—" : r.naux) + " " + t.aux) + "</span></div>";
    }).join("") : '<p style="margin:0;font-size:13.5px;color:var(--mut)">' + t.fxRoversVide + "</p>") + "</section>";
    var th = function (c) { return '<th style="text-align:left;padding:6px 10px 6px 0;font-size:12.5px;color:var(--mut);font-weight:500">' + c + "</th>"; };
    var td = function (c) { return '<td style="padding:6px 10px 6px 0;border-top:1px solid var(--line);font-size:13.5px">' + c + "</td>"; };
    var bt = '<section class="p c12" data-vbs="bases">' + VR.tete("caster", t.fxBasesT + fic, VR.nombre(bases.length, lg)) +
      '<div style="overflow-x:auto"><table style="border-collapse:collapse;width:100%"><thead><tr>' + th(t.thBase) + th(t.fxLieu) + th(t.thRec) + th(t.etat) + "</tr></thead><tbody>" +
      bases.map(function (x2) {
        return '<tr data-vbs="base-retenue">' + td('<span style="' + VR.MONO + '">' + VR.esc(x2.mp || "—") + "</span>") + td(VR.esc(x2.lieu || "—")) + td(VR.esc(x2.receiver || "—")) +
          td(VR.point(x2.live ? "ok" : "warn", x2.live ? t.fxDirect : t.fxMuette)) + "</tr>";
      }).join("") + "</tbody></table></div></section>";
    // État et chiffres côte à côte (même hauteur, comme la vue réelle) ; rovers et bases retenues sur toute
    // la largeur : aucune carte courte étirée à la hauteur d'une voisine plus longue (grand vide).
    return VR.ph(t.titre, t.fxPhrase, "") + avis + '<div class="g" data-vbs="haut">' + etat + nb + rv + bt + "</div>" + "<!-- vigie:ajouts -->" +
      couverture(lg, t, v, { cov: x.coverage, sondes: x.probes, bases: bases, me: d.me }, true) + decision(lg, t, true) + interrupteurFictif(lg, t);
  }
  // Tuiles du VBS fictif (quelques centaines de ko) : relues seulement quand l'heure du calcul change ;
  // la vue légère (?tiles=false) est relue à chaque fois.
  var couvFictive = null;
  function fictifCharge(api, x, d) {
    var cv = x.coverage || {};
    var tuiles = couvFictive && couvFictive.computed_at === cv.computed_at ? Promise.resolve(couvFictive) :
      VR.lire(api, "/api/v1/demo/vbs").then(function (j) { couvFictive = j && j.coverage && Array.isArray(j.coverage.tiles) ? j.coverage : null; return couvFictive; });
    return Promise.all([tuiles, chargerMonde()]).then(function (r) {
      d.demoVbs = Object.assign({}, x, { coverage: r[0] || cv });
      return d;
    });
  }
  Vigie.page({
    onglet: "caster.html", sous: "vbs.html", demo: true,
    titre: { fr: "VBS (station virtuelle)", en: "VBS (virtual station)" },
    intervalle: 30000,
    eteints: function (d) { return d && !d.demoVbs ? VR.eteints(d.vbs) : null; },
    charger: function (api) {
      return Promise.all([VR.lireVbs(api), VR.lire(api, "/api/v1/vbs/settings"), VR.lire(api, "/api/v1/me"), VR.lire(api, "/api/v1/demo/vbs?tiles=false")]).then(function (r) {
        var d = { vbs: r[0], reg: r[1], me: r[2] };
        // Mode démonstration montré : le VBS fictif, et rien d'autre à lire (ni couverture, ni sondes réelles).
        if (r[3] && r[3].active === true && r[3].demo === true) { return fictifCharge(api, r[3], d); }
        couvFictive = null;
        if (!d.vbs || !d.vbs.enabled) { return d; }
        // VBS allumé : la vue détaillée (couverture, sondes, bases ; le fond du monde une fois).
        return Promise.all([VR.lire(api, "/api/v1/vbs/coverage"), VR.lire(api, "/api/v1/vbs/probes"), VR.lire(api, "/api/v1/rovers/map"), chargerMonde()]).then(function (x) {
          d.cov = x[0];
          d.sondes = Array.isArray(x[1]) ? x[1] : [];
          d.bases = (x[2] && Array.isArray(x[2].features) ? x[2].features : []).filter(function (f) {
            return f && f.properties && f.properties.kind === "base" && f.geometry && Array.isArray(f.geometry.coordinates);
          }).map(function (f) { return { lon: Number(f.geometry.coordinates[0]), lat: Number(f.geometry.coordinates[1]), mp: String(f.properties.mountpoint || "") }; })
            .filter(function (b) { return isFinite(b.lat) && isFinite(b.lon); });
          return d;
        });
      });
    },
    contenu: function (lg, d) {
      var t = TXT[lg];
      if (d.demoVbs) { return fictif(lg, t, d); }
      if (!d.vbs) { return VR.ph(t.titre, t.phrase, "") + '<div class="g"><section class="p c12">' + VR.inconnu(lg, t.inconnu) + "</section></div>"; }
      if (d.vbs.enabled) { return allume(lg, t, d.vbs, d); }
      var ad = admin(d);
      // Message du dernier changement dans la carte « fonction éteinte », sous ses boutons.
      return VR.ph(t.titre, t.phrase, "") + '<div class="g">' + VR.eteinte({ pastille: t.pastille, titre: t.h2, phrases: [t.p1, ad ? t.p2 : t.p2Lecteur],
        actions: (ad ? VR.bouton(t.allumer, { primaire: true, icone: "coupe", attrs: ' data-vbs="allumer"' }) : "") +
          VR.bouton(t.manuel, { icone: "fleche", attrs: ' data-vbs="manuel"' }) }).replace(/<\/section>$/, msg() + "</section>") + "</div>";
    },
    brancher: function (main, d, o) {
      VR.suivre(o);
      VR.brancherReessayer(main, o);
      var t = TXT[o.langue()];
      var b = main.querySelector('button[data-vbs="manuel"]');
      if (b) { b.addEventListener("click", function () { location.assign("/manuel"); }); }
      // Allumer ou éteindre : confirmation, PUT /api/v1/vbs/settings, message dans la carte, relecture du hub.
      var regler = function (bt, on) {
        if (d.demoVbs || bt.disabled) { return; }
        if (!VR.confirmer(on ? t.confAllumer : t.confEteindre)) { return; }
        bt.disabled = true;
        o.api("/api/v1/vbs/settings", { methode: "PUT", corps: { enabled: on } }).then(function (r) {
          var attente = r && r.caster && r.caster.synced === false;
          message = { sorte: attente ? "warn" : "ok", texte: (on ? t.okAllume : t.okEteint) + (attente ? t.casterAttente : "") };
          o.rafraichir();
        }, function (e) {
          message = { sorte: "err", texte: t.echec + VR.raison(e, o.langue()) };
          bt.disabled = false;
          o.rendre();
        });
      };
      var al = main.querySelector('button[data-vbs="allumer"]');
      if (al) { al.addEventListener("click", function () { regler(al, true); }); }
      var et = main.querySelector('button[data-vbs="eteindre"]');
      if (et) { et.addEventListener("click", function () { regler(et, false); }); }
      // Recalculer la couverture (opérateur, administrateur) : POST /api/v1/vbs/coverage/refresh.
      var rc = main.querySelector('button[data-vbs="recalculer"]');
      if (rc && !d.demoVbs) {
        rc.addEventListener("click", function () {
          rc.disabled = true;
          o.api("/api/v1/vbs/coverage/refresh", { methode: "POST" }).then(function () {
            messageCouv = { sorte: "ok", texte: t.recalculOk };
            o.rendre();
          }, function (e) {
            messageCouv = { sorte: "err", texte: t.recalculEchec + VR.raison(e, o.langue()) };
            o.rendre();
          });
        });
      }
      // Décision pour une position : GET /api/v1/vbs/decide?lat=&lon=.
      var fo = main.querySelector('form[data-vbs="decider"]');
      if (fo) {
        fo.addEventListener("submit", function (ev) {
          ev.preventDefault();
          pos.lat = fo.elements.lat.value.trim();
          pos.lon = fo.elements.lon.value.trim();
          var la = Number(pos.lat.replace(",", ".")), lo = Number(pos.lon.replace(",", "."));
          if (pos.lat === "" || pos.lon === "" || !isFinite(la) || !isFinite(lo) || Math.abs(la) > 90 || Math.abs(lo) > 180) {
            messageDec = { sorte: "err", texte: t.decInvalide };
            decision0 = null;
            o.rendre();
            return;
          }
          var bt = fo.querySelector("button");
          if (bt) { bt.disabled = true; }
          // VBS fictif : décision inventée par le hub (jamais vbsd).
          var fx = fo.hasAttribute("data-fictif-vbs");
          o.api((fx ? "/api/v1/demo/vbs/decide" : "/api/v1/vbs/decide") + "?lat=" + encodeURIComponent(la) + "&lon=" + encodeURIComponent(lo)).then(function (r) {
            messageDec = null;
            decision0 = r && typeof r === "object" ? r : null;
            o.rendre();
          }, function (e) {
            messageDec = { sorte: "err", texte: (fx ? t.fxDecEchec : t.decEchec) + VR.raison(e, o.langue()) };
            decision0 = null;
            o.rendre();
          });
        });
      }
      // Clic sur une tuile, une base ou une sonde : position remplie (data-pos="lat lon libellé").
      var ca = main.querySelector('svg[data-vbs="carte"]');
      if (ca) {
        placerNoms(ca);
        new MutationObserver(function () { placerNoms(ca); }).observe(ca, { attributes: true, attributeFilter: ["viewBox"] });
      }
      if (ca && fo) {
        ca.addEventListener("click", function (ev) {
          var el = ev.target && ev.target.closest ? ev.target.closest("[data-pos]") : null;
          if (!el) { return; }
          var m = /^(\S+) (\S+) (.*)$/.exec(el.getAttribute("data-pos") || "");
          if (!m) { return; }
          pos.lat = m[1];
          pos.lon = m[2];
          fo.elements.lat.value = m[1];
          fo.elements.lat.defaultValue = m[1];
          fo.elements.lon.value = m[2];
          fo.elements.lon.defaultValue = m[2];
          messageDec = { sorte: "ok", texte: t.rempli + m[3] + "." };
          decision0 = null;
          o.rendre();
          var f2 = main.ownerDocument.querySelector('[data-lang]:not([hidden]) form[data-vbs="decider"]');
          if (f2) { f2.scrollIntoView({ block: "nearest" }); }
        });
      }
    }
  });
})();
