// SPDX-License-Identifier: AGPL-3.0-or-later
// Réseau › Moteurs de correction. Les commandes et observations restent distinctes.
// Le contrat pilote les panneaux et les formulaires. Aucune valeur simulée dans l'interface.
/* global Near, Vigie, VigieMenus, VR, VC, CarteMoteurs, ControleMoteurs */
var Moteurs = (function () {
  "use strict";
  var C = ControleMoteurs, esc = Vigie.esc, API = "/api/v1/engines";
  var textes = {
    unavailable: ["Non disponible", "Not available"], absent: ["Absent", "Absent"], stale: ["Données périmées", "Stale data"],
    recovering: ["En reprise", "Recovering"], stopped: ["Arrêté", "Stopped"], serving: ["En service", "In service"],
    unvalidated: ["Non validé", "Unvalidated"], validated: ["Validé", "Validated"], trial: ["Essai", "Trial"],
    onUnvalidated: ["Allumé sans validation", "Enabled without validation"],
    virtual_station: ["Station de base virtuelle", "Virtual base station"],
    precise_positioning: ["Positionnement ponctuel précis", "Precise point positioning"],
    state_space: ["Corrections d’orbite et d’horloge des satellites", "Satellite orbit and clock corrections"],
    ownPage: ["Réglé dans sa propre page", "Set on its own page"], openPage: ["Ouvrir sa page", "Open its page"],
    ownVbs: ["Station virtuelle calculée par vbsd, un programme installé à part. Son état et son interrupteur sont dans la page VBS.",
      "Virtual station computed by vbsd, a program installed separately. Its status and its switch are on the VBS page."],
    ownPpp: ["Le hub calcule la position précise de vos bases pour contrôler leurs coordonnées. Aucun flux n’est publié pour les rovers.",
      "The hub computes the precise position of your bases to check their coordinates. No stream is published for rovers."],
    ownSsr: ["Le hub combine les corrections de plusieurs fournisseurs et les publie sur son caster, quand la combinaison est allumée.",
      "The hub combines corrections from several providers and publishes them on its caster, when the combination is on."],
    readonly: ["Lecture seule", "Read only"],
    title: ["Moteurs de correction", "Correction engines"], observed: ["État observé", "Observed status"],
    label: ["Validation", "Validation"], evidence: ["Référence", "Evidence"], date: ["Observation UTC", "Observed at (UTC)"],
    cause: ["Cause", "Cause"], mount: ["Point de montage", "Mountpoint"], mounts: ["Points de montage disponibles", "Available mountpoints"],
    connectedRovers: ["Rovers connectés", "Connected rovers"],
    rovers: ["Rovers servis", "Rovers served"], age: ["Âge des corrections", "Correction age"], availability: ["Disponibilité", "Availability"],
    simple: ["Simple", "Single"], cluster: ["Grappe", "Cluster"], reserve: ["Réserve", "Standby"], hybrid: ["Hybride", "Hybrid"],
    mode: ["Mode", "Mode"], counters: ["Calculateurs", "Workers"], alive: ["Vivants", "Alive"], down: ["Indisponibles", "Down"],
    late: ["En retard", "Running late"], late_epochs: ["Époques en retard", "Late epochs"], worker_deaths: ["Arrêts inattendus", "Unexpected exits"],
    worker_timeouts: ["Délais dépassés", "Timeouts"], restarts: ["Relances", "Restarts"], clock_resets: ["Sauts d’horloge", "Clock jumps"],
    cells: ["Cellules servies", "Served cells"], bases: ["Bases utilisables", "Usable bases"], used: ["Bases utilisées", "Bases used"],
    map: ["Carte des cellules", "Cell map"], nearest: ["Plus proche", "Nearest"], edge: ["Distance majorée", "Distance incl. margin"],
    served: ["Servie", "Served"], refused: ["Refusée", "Refused"], quarantine: ["Quarantaine", "Quarantine"],
    outside: ["Hors couverture", "Out of coverage"], unknown: ["État inconnu", "Unknown status"],
    noBackground: ["Fond de carte local indisponible.", "Local basemap unavailable."],
    physical: ["Relais physique", "Physical relay"], triangle: ["Triangle", "Triangle"], kriging: ["Plan avec krigeage", "Plane with kriging"],
    none: ["Aucune diffusion", "No transmission"], anchor: ["Ancre", "Anchor"], tile: ["Tuile", "Tile"], tiles: ["Tuiles", "Tiles"],
    samples: ["Époques servies", "Epochs served"], failovers: ["Bascules", "Failovers"], handovers: ["Changements de tuile", "Tile changes"],
    last: ["Dernier incident", "Latest incident"], log: ["Journal", "Event log"], event: ["Événement", "Event"], clock: ["Saut d’horloge", "Clock jump"],
    restart: ["Reprise", "Recovery"], veto: ["Veto en cours", "Active veto"], ok: ["Conforme", "Within limits"],
    change: ["Changement d’ancre", "Anchor change"], expired: ["Correction périmée", "Stale correction"],
    witness: ["Témoin", "Witness"], distance: ["Distance", "Distance"], allowed: ["Tuiles autorisées", "Allowed tiles"],
    from: ["Du (UTC)", "From (UTC)"], to: ["Au (UTC)", "To (UTC)"], filter: ["Filtrer", "Filter"], clear: ["Effacer", "Clear"],
    empty: ["Aucun événement pour cette sélection.", "No events for this selection."],
    truncated: ["Le journal est limité aux événements récents.", "Only recent events are shown."],
    period: ["Vérifiez la période UTC et le numéro de tuile.", "Check the UTC interval and tile number."],
    settings: ["Réglages", "Settings"], enabled: ["Activer le moteur", "Enable engine"], on: ["Activé", "Enabled"], off: ["Désactivé", "Disabled"],
    radius_m: ["Rayon de tuile (m)", "Tile radius (m)"], margin_m: ["Marge de sécurité (m)", "Safety margin (m)"],
    gga_timeout_s: ["Délai GGA (s)", "GGA timeout (s)"], witness_hold_s: ["Quarantaine (s)", "Quarantine (s)"],
    excluded_bases: ["Bases exclues", "Excluded bases"], witnesses: ["Témoins", "Witnesses"],
    def: ["Par défaut", "Default"], save: ["Enregistrer", "Save"], refresh: ["Actualiser", "Refresh"],
    more: ["Consulter", "View details"], saved: ["Réglages enregistrés.", "Settings saved."], live: ["À chaud", "Live"],
    reload: ["Le réglage prend effet au prochain démarrage de ", "The setting takes effect at the next start of "],
    invalid: ["Vérifiez les valeurs et les limites indiquées.", "Check the values and limits shown."],
    conflict: ["Les réglages ont changé ailleurs. Actualisez avant de réessayer.", "Settings changed elsewhere. Refresh before trying again."],
    cantSave: ["Enregistrement impossible. Vérifiez la configuration du Hub.", "Unable to save. Check the Hub configuration."],
    forbidden: ["Accès réservé aux administrateurs et aux opérateurs.", "Access restricted to administrators and operators."],
    confirm: [" est non validé. Confirmer son activation pour un essai ?", " is unvalidated. Enable it for a trial?"],
    noMount: ["Aucun point de montage disponible.", "No mountpoints available."]
  };
  var explications = {
    enabled: ["Demande l’activation du moteur. L’état observé indique si le service répond.", "Requests activation. Observed status shows whether the service responds."],
    mode: ["Choisit un calcul simple, réparti, avec réserve ou hybride.", "Select single, distributed, standby or hybrid processing."],
    radius_m: ["Distance maximale entre le rover et le centre de la tuile.", "Maximum distance from a rover to its tile centre."],
    margin_m: ["Ajoutée à la distance à la base. Elle doit couvrir au moins le rayon.", "Added to the base distance. Must cover at least the radius."],
    gga_timeout_s: ["La session est coupée si le rover ne renvoie pas de GGA valide dans ce délai.", "The session ends if the rover fails to send a valid GGA within this interval."],
    witness_hold_s: ["Durée minimale du blocage après un dépassement détecté par un témoin.", "Minimum hold time after a witness exceeds tolerance."],
    excluded_bases: ["Points de montage séparés par des virgules. Vide, aucune exclusion.", "Comma-separated mountpoints. Leave empty to exclude none."],
    witnesses: ["Identifiants déjà configurés, séparés par des virgules. Vide, conserver les témoins préconfigurés.", "Comma-separated configured IDs. Leave empty to retain the preset witnesses."]
  };
  Object.assign(textes,C.textes);
  function liste(v) { return Array.isArray(v) ? v : []; }
  function objet(v) { return v && typeof v === "object" && !Array.isArray(v) ? v : {}; }
  function frais(v) { return v && v.state === "ok" ? v : {}; }
  function nom(v) { return typeof v === "string" && /^[a-z][a-z0-9_-]{0,62}$/.test(v); }
  function route(e, k) {
    var url = e[k + "_url"];
    return nom(e.id) && url === "/api/v1/" + e.id + "/" + k ? url : null;
  }
  function capable(e, k) { return e.connected === true && liste(e.capabilities).indexOf(k) >= 0; }
  function modifier(e, role) {
    return capable(e, "settings") && !!route(e, "settings") && liste(e.settings_schema).length > 0 &&
      liste(e.settings_schema).every(function (f) { return f && nom(f.key) && liste(f.roles).indexOf(role) >= 0; });
  }
  function mots(lg) {
    var t = {lg:lg};
    Object.keys(textes).forEach(function (k) { t[k] = textes[k][lg === "en" ? 1 : 0]; });
    return t;
  }
  function date(v, t) {
    if (!Number.isFinite(v) || v < 0 || v > 253402300799) { return t.unavailable; }
    return new Date(v * 1000).toISOString().slice(0, 19).replace("T", " ");
  }
  function lib(t, k) { return typeof k === "string" && Object.prototype.hasOwnProperty.call(t, k) ? t[k] : t.unavailable; }
  function valeur(v, t) { return typeof v === "string" && v ? esc(v) : t.unavailable; }
  function nombres(lg, t, v, unite, d) { return Number.isFinite(v) && v >= 0 ? VR.nombre(v, lg, d || 0) + (unite || "") : t.unavailable; }
  function noms(v, t) { return liste(v).length ? v.map(function (s) { return valeur(s, t); }).join(", ") : t.unavailable; }
  function etat(t, k) {
    var col = k === "serving" || k === "validated" ? "ok" : k === "stopped" || k === "absent" ? "err" :
      ["stale", "recovering", "unvalidated", "trial"].includes(k) ? "warn" : "mut";
    return VC.pastille(col, lib(t, k));
  }
  function lien(url, texte) { return '<a class="mot-lien" href="' + esc(url) + '">' + texte + VR.ico(VR.I.fleche, { taille: 15 }) + "</a>"; }
  function panneau(id, taille, icone, titre, contenu) {
    return '<section class="p mot-section c' + taille + '" id="vbsp-' + id + '">' + VR.tete(icone, titre) + contenu + "</section>";
  }
  function tableau(titres, lignes) {
    return '<div class="tbl mot-cadre"><table><thead><tr>' + titres.map(function (v) { return '<th scope="col">' + v + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.map(function (r) { return "<tr>" + r.map(function (v) { return "<td>" + v + "</td>"; }).join("") + "</tr>"; }).join("") + "</tbody></table></div>";
  }
  function interrupteur(id, titre, actif) {
    return '<label class="mot-inter"><input type="checkbox" role="switch" id="' + id + '"' + (actif ? " checked" : "") + ">" + titre + "</label>";
  }
  function identifiant(e) { return e.id === "vbs-plus" ? "vbsp" : "engine-" + e.id; }
  function pageMoteur(e) { return e.id === "vbs-plus" ? "vbs-plus.html" : "moteurs.html?engine=" + encodeURIComponent(e.id); }
  function validation(t, e) {
    if (e.validation === "base_relay") { return '<span class="mot-validation">' + t.base_relay + "</span>"; }
    return e.validation ? '<span class="mot-validation">' + etat(t, e.validation) + "</span>" : "";
  }
  function alerte(t, e) {
    if (!e.connected || e.validation !== "unvalidated" || (!C.allume(e) && e.state !== "serving")) { return ""; }
    return '<strong class="mot-avertissement">' + t.onUnvalidated + "</strong>";
  }
  // Moteurs que le catalogue ne pilote pas mais que le hub a vraiment : leur état se lit dans leur page.
  // Tout autre moteur non relié (MRTKLIB, RTKLIB-EX : aucun programme dans le hub) n'est pas montré.
  var PAGES = { vbs: ["vbs.html", "ownVbs"], ppp: ["positions.html#ppp-bases", "ownPpp"], ssr: ["ssr.html", "ownSsr"] };
  function ailleurs(e) { return e && e.connected === false && Object.prototype.hasOwnProperty.call(PAGES, e.id) ? PAGES[e.id] : null; }
  // VBS+ est à l'étude : ni fiche, ni conseil possible (voir menus-ajoutes.js).
  function reserve(id) { return id === "vbs-plus" && !(typeof VigieMenus !== "undefined" && VigieMenus.vbsPlus); }
  function montre(e) { return !!e && !reserve(e.id) && (e.connected !== false || !!ailleurs(e)); }
  function projet(t, e) {
    var a = ailleurs(e);
    return "<strong>" + t.ownPage + "</strong>" + VC.note(t[a[1]]) + '<div class="mot-bas">' + lien(a[0], t.openPage) + "</div>";
  }
  function carte(t, e, role) {
    var actif = e.connected === true, titre = valeur(e.name, t), edition = modifier(e, role) && typeof e.enabled === "boolean" &&
      liste(e.settings_schema).some(function (f) { return f.key === "enabled" && f.type === "boolean"; });
    var avertissement = alerte(t,e);
    var conseille = C.allume(e) && e.state === "serving" && e.recommended === true ? C.conseil(t) : "";
    var cout = C.individuel(t,e);
    var avant = edition && !e.enabled ? C.bilan(t,e.preflight,identifiant(e)+"-preflight") : "";
    var lignes = [[t.mount,noms(e.mountpoints, t),liste(e.mountpoints).length > 0]];
    if (e.proof) { lignes.push([t.evidence, valeur(e.proof,t), true]); }
    return '<section class="p mot-carte" data-engine="' + esc(e.id) + '"' +
      (avertissement ? ' data-unvalidated-on="true"' : "") + '><h3>' + titre + "</h3>" +
      (actif ? '<div class="mot-outils">' + etat(t,e.state) + conseille + validation(t,e) + "</div>" + avertissement +
        (e.cause && e.cause !== e.state ? VC.note(lib(t,e.cause)) : "") +
        "<small>" + t.date + " · " + date(e.epoch, t) + "</small>" +
        (e.id === "near" && e.default_enabled === true ? VC.note(t.nearInfo) : "") +
        C.fiche(lignes) + cout + avant +
        '<div class="mot-bas">' + (edition ? interrupteur(identifiant(e)+"-toggle", t.enabled, e.enabled) : VR.petitMut(t.readonly)) +
        lien(pageMoteur(e), t.more) + "</div>" :
        (e.connected === false ? projet(t,e) : VC.note(t.unavailable)) + cout) + "</section>";
  }
  // Codes de vp_direct (vp_g_cause, puis vp_regime). Les modes 3, 4 et 6
  // ne sont pas publiés. Le plan du mode 2 exige le krigeage de chaque satellite.
  function raison(t, n, lg) {
    var fr = ["Aucun refus", "Observations absentes", "Veto d’un témoin", "Époque invalide", "Ancre indisponible", "Limite de distance", "Triangle non fermé", "Satellites insuffisants", "Atmosphère", "Reprise en cours", "Code seul"];
    var en = ["No rejection", "Missing observations", "Witness veto", "Invalid epoch", "Anchor unavailable", "Distance limit", "Open triangle", "Insufficient satellites", "Atmosphere", "Recovery in progress", "Code only"];
    return Number.isInteger(n) && n >= 0 && n < fr.length ? (lg === "en" ? en : fr)[n] : t.unavailable;
  }
  function regime(t, n) {
    return n === 5 ? t.physical : n === 1 ? t.triangle : n === 2 ? t.kriging : n === 7 ? "PPP-RTK" : n === 0 ? t.none : t.unavailable;
  }
  function classement(c, q) {
    if (q.includes(c.tile)) { return "quarantine"; }
    if (c.status === "ok") { return "served"; }
    if (c.status === "missing" && c.reason === 5) { return "outside"; }
    return ["missing", "expired", "witness"].includes(c.status) ? "refused" : "unknown";
  }
  function observation(t, v) {
    if (v.hybrid === true) { return t.hybrid; }
    if (v.hybrid !== false) { return t.unavailable; }
    if (v.reserve === "mirror" || v.reserve === "alternate") { return t.reserve; }
    return v.reserve !== "off" ? t.unavailable : v.cluster === true ? t.cluster : v.cluster === false ? t.simple : t.unavailable;
  }
  function evenement(t, x) {
    if (x.kind) { return lib(t, x.kind === "anchor" ? "change" : x.kind); }
    return x.status === "witness" ? t.veto : x.status === "expired" ? t.expired : lib(t, classement(x, []));
  }
  function motif(t, x, lg) {
    if (x.status === "witness") { return t.veto; }
    if (x.status === "expired") { return t.expired; }
    return x.reason === 0 && x.status !== "ok" ? t.unavailable : raison(t, x.reason, lg);
  }
  function evenements(d) {
    return liste(frais(d.events).items).concat(liste(frais(d.vigie).incidents))
      .filter(function (x) { return x && Number.isFinite(x.epoch); })
      .sort(function (a,b) { return b.epoch - a.epoch; });
  }
  function resume(t, e, d, lg) {
    var v = frais(d.vigie), a = frais(d.direct), i = objet(e.indicators), w = frais(d.workers);
    var n = function (x) { return nombres(lg, t, x); };
    var pair = function (x, y) { return Number.isFinite(x) && Number.isFinite(y) ? n(x) + " / " + n(y) : t.unavailable; };
    var nums = [[e.id === "near" ? t.connectedRovers : t.rovers, n(i.rovers)], [t.age, nombres(lg, t, i.correction_age_s, " s", 2)], [t.availability, nombres(lg, t, i.availability, " %", 2)]];
    var dernier = evenements(d).find(function (x) { return x.kind || x.status !== "ok" || x.gap > 0; });
    var lignes = [[t.date,date(e.epoch,t)], [t.mount,noms(e.mountpoints,t),liste(e.mountpoints).length > 0]];
    if (e.cause) { lignes.push([t.cause,lib(t,e.cause)]); }
    if (e.proof) { lignes.push([t.evidence,valeur(e.proof,t),true]); }
    var corps = '<div class="mot-outils">' + etat(t,e.state) + validation(t,e) + alerte(t,e) + "</div>" +
      C.fiche(lignes) + '<div style="margin-top:16px">' + VC.chiffres(nums) + "</div>";
    if (!capable(e, "map")) { return panneau("status", 12, "vbs", t.observed, corps); }
    corps += VC.note(lg === "en" ? "Rovers served counts streams sent in the observed epoch. Reception and FIX are not measured." :
      "Les rovers servis correspondent aux flux envoyés à l’époque observée. La réception et le FIX ne sont pas mesurés.");
    var mode = observation(t, v), instant = date(dernier && dernier.epoch, t);
    corps += '<div style="margin-top:14px">' + VC.kv(t.mode, mode) + VC.kv(t.cells, pair(a.active,a.tiles)) + VC.kv(t.bases, pair(a.usable,a.bases)) + "</div>";
    var vivants = Number.isInteger(a.workers) && Number.isInteger(a.down) && a.down <= a.workers ? a.workers - a.down : null;
    var compteurs = VC.chiffres([[t.alive, n(vivants)], [t.down, n(a.down)], [t.late, n(v.late_workers)],
      [t.restarts, n(a.restarts === undefined ? w.restarts : a.restarts)], [t.late_epochs, n(w.late_epochs)], [t.worker_deaths, n(w.worker_deaths)],
      [t.worker_timeouts, n(w.worker_timeouts)], [t.clock_resets, n(w.clock_resets)], [t.failovers, n(frais(d.cells).failovers)], [t.handovers, n(a.handovers)]]);
    return panneau("status", 6, "vbs", t.observed, corps) + panneau("workers", 6, "puce", t.counters,
      compteurs + "<h3>" + t.last + "</h3>" + (dernier ? VC.note(instant + " UTC · " + evenement(t, dernier)) +
        VC.kv(t.cause, motif(t, dernier, lg)) : VC.note(t.unavailable)));
  }
  function carteCellules(t, d, lg) {
    var v = frais(d.vigie), w = frais(d.witness), cells = liste(frais(d.cells).items).filter(function (x) { return x && Number.isInteger(x.tile); });
    var categorie = function (c) { return classement(c, liste(w.quarantined)); };
    var ancres = new Map(liste(v.anchors).filter(Boolean).map(function (x) { return [x.tile, x]; }));
    function bases(c) {
      var z = objet(ancres.get(c.tile));
      return liste(z.bases).length ? noms(z.bases, t) : valeur(z.base, t);
    }
    function titre(c) { return t.tile + " " + c.tile + " · " + lib(t, categorie(c)) + " · " + t.used + " · " + bases(c); }
    var map = CarteMoteurs.dessiner(lg, cells, v.radius_m, categorie, titre, t);
    var note = lg === "en" ?
      "Without a triangle, physical relay stops at 28 km from the base, including the margin. The circles show tile radii. Drawing the 28 km limit around a tile would put its centre in the wrong place. The nearest configured base may differ from the anchor." :
      "Sans triangle, le relais physique s’arrête à 28 km de la base, marge comprise. Les cercles indiquent le rayon des tuiles. Tracer les 28 km autour d’une tuile déplacerait le centre de la couverture. La base configurée la plus proche peut différer de l’ancre.";
    var rows = cells.map(function (c) {
      return ['<button type="button" class="mot-lien" data-mot-tile="' + c.tile + '">' + c.tile + "</button>",
        lib(t, categorie(c)), regime(t, c.mode), bases(c), valeur(c.nearest, t), nombres(lg, t, c.edge_m, " m"),
        Number.isInteger(c.served) && Number.isInteger(c.samples) ? c.served + " / " + c.samples : t.unavailable, motif(t, c, lg)];
    });
    return panneau("map", 12, "vbs", t.map, '<div class="mot-outils">' + VC.note(t.date + " · " + date(d.cells && d.cells.epoch, t)) +
      VC.note(t.radius_m + " · " + nombres(lg, t, v.radius_m)) + VC.note(t.margin_m + " · " + nombres(lg, t, v.margin_m)) + "</div>" +
      (map || VC.note(d.cells && d.cells.state === "stale" ? t.stale : t.unavailable)) +
      '<p class="mot-limite-carte">' + note + "</p>" +
      (cells.length ? tableau([t.tile, t.observed, t.mode, t.used, t.nearest, t.edge, t.samples, t.cause], rows) : ""));
  }
  function temoins(t, d, lg) {
    var w = frais(d.witness), v = frais(d.vigie);
    function ids(a) { return Array.isArray(a) ? a.length ? a.filter(Number.isInteger).join(", ") : (lg === "en" ? "None" : "Aucune") : t.unavailable; }
    var rows = liste(v.witnesses).filter(Boolean).map(function (x) {
      var dist = liste(x.tiles).filter(Boolean).map(function (c) { return t.tile + " " + nombres(lg, t, c.tile) + " · " + nombres(lg, t, c.distance_m, " m", 1); });
      return [valeur(x.id, t), x.status === "veto" ? VC.pastille("err", t.veto) : x.status === "ok" ? VC.pastille("ok", t.ok) : t.unavailable,
        dist.join("<br>") || t.unavailable];
    });
    return panneau("witness-state", 12, "cadenas", t.witnesses, VC.kv(t.date, date(d.witness && d.witness.epoch, t)) +
      VC.kv(t.allowed, ids(w.allowed)) + VC.kv(t.quarantine, ids(w.quarantined)) +
      (rows.length ? tableau([t.witness,t.observed,t.distance], rows) : VC.note(t.unavailable)));
  }
  function journal(t, d, lg, filters) {
    // datetime-local suit la langue du navigateur, même si Vigie en a choisi une autre.
    function filtreDate(k) {
      var format = lg === "en" ? "YYYY-MM-DD HH:MM:SS" : "JJ/MM/AAAA HH:MM:SS";
      var v = filters[k].replace("T", " ");
      if (lg === "fr") { v = v.replace(/^(\d{4})-(\d\d)-(\d\d)/, "$3/$2/$1"); }
      return '<label class="mot-champ mot-date">' + t[k] + '<input id="vbsp-' + k + '" type="text" lang="' + lg +
        '" value="' + esc(v) + '" placeholder="' + format + '" maxlength="19" autocomplete="off" spellcheck="false">' +
        "</label>";
    }
    var bar = '<div class="mot-filtres">' + filtreDate("from") + filtreDate("to") +
      '<label class="mot-champ">' + t.tile + '<input id="vbsp-tile" type="number" min="0" max="1023" value="' +
      esc(filters.tile) + '"></label>' + VR.bouton(t.filter, {attrs:' id="vbsp-filter"', primaire:true}) +
      VR.bouton(t.clear, {attrs:' id="vbsp-clear"'}) + "</div>";
    var rows = evenements(d).map(function (x) {
      return [date(x.epoch, t), nombres(lg,t,x.tile), evenement(t,x), motif(t,x,lg), valeur(x.base,t), regime(t,x.mode), nombres(lg,t,x.gap," s")];
    });
    var falt = d.events && d.events.state === "ok" ? t.empty : t.unavailable;
    return panneau("events", 12, "horloge", t.log, bar + '<div id="vbsp-filter-error"></div>' +
      (d.events && d.events.truncated ? VC.note(t.truncated) : "") +
      (rows.length ? tableau([t.date,t.tile,t.event,t.cause,t.anchor,t.mode,lg === "en" ? "Gap" : "Interruption"], rows) : VC.note(falt)));
  }
  function champ(t, f, val, lg) {
    var id = "vbsp-" + f.key, label = lib(t, f.key), control;
    if (label === t.unavailable) { label = esc(f.key); }
    function option(v) { return lib(t, v) === t.unavailable ? esc(v) : lib(t, v); }
    if (f.type === "boolean" && typeof val === "boolean") {
      control = interrupteur(id, label, val);
    } else if (f.type === "integer" && Number.isInteger(val) && Number.isInteger(f.min) && Number.isInteger(f.max)) {
      control = label + '<input type="number" id="' + id + '" min="' + f.min + '" max="' + f.max + '" required value="' + val + '">';
    } else if (f.type === "enum" && liste(f.choices).includes(val)) {
      control = label + '<select id="' + id + '">' + f.choices.map(function (s) {
        return '<option value="' + esc(s) + '"' + (s === val ? " selected" : "") + ">" + option(s) + "</option>";
      }).join("") + "</select>";
    } else if (f.type === "identifiers" && Array.isArray(val)) {
      control = label + '<input type="text" id="' + id + '" value="' + esc(val.join(", ")) + '" autocomplete="off" spellcheck="false">';
    } else { return '<div class="mot-champ">' + label + "<small>" + t.unavailable + "</small></div>"; }
    var def = f.default, aide = Object.prototype.hasOwnProperty.call(explications, f.key) ? explications[f.key][lg === "en" ? 1 : 0] : "";
    var initial = typeof def === "boolean" ? (def ? t.on : t.off) : Array.isArray(def) ?
      (def.length ? noms(def,t) : lg === "en" ? "Empty" : "Vide") : def === undefined || def === null ? t.unavailable : option(def);
    var limites = f.type === "integer" ? " · " + f.min + "–" + f.max : f.type === "identifiers" && Number.isInteger(f.max) ? " · max. " + f.max : "";
    return '<div class="mot-champ">' + (f.type === "boolean" ? control : '<label class="mot-champ">' + control + "</label>") +
      "<small>" + aide + "</small><small>" + t.def + " · " + initial + limites + (f.apply === "hot" ? " · " + t.live : "") + "</small></div>";
  }
  function appliquer(t, e) {
    return liste(e.settings_schema).some(function (f) { return f.apply === "restart"; }) ? t.reload + (e.name || e.id) + "." : "";
  }
  function reglages(t, e, config, lg, role, message) {
    if (!modifier(e,role) || !config || !Number.isInteger(config.revision)) { return panneau("settings", 12, "reglages", t.settings, VC.note(t.unavailable)); }
    var effet = appliquer(t,e), bilan = config.enabled === false ? C.bilan(t,e.preflight,identifiant(e)+"-preflight") : "";
    return panneau("settings", 12, "reglages", t.settings, bilan + (effet ? VC.note(esc(effet)) : "") +
      '<div class="mot-champs">' + e.settings_schema.map(function (f) { return champ(t, f, config[f.key], lg); }).join("") + "</div>" +
      VR.bouton(t.save, {icone:"enregistrer", primaire:true, attrs:' id="vbsp-save"'}) + '<div id="vbsp-result">' + message + "</div>");
  }
  function saisie(e, revision, element) {
    var body = { revision: revision };
    e.settings_schema.forEach(function (f) {
      var z = element("vbsp-" + f.key), v;
      if (!z) { throw new Error("field"); }
      if (f.type === "boolean") { v = z.checked; }
      else if (f.type === "enum") {
        v = z.value;
        if (!liste(f.choices).includes(v)) { throw new Error("enum"); }
      } else if (f.type === "integer") {
        v = Number(z.value);
        if (!z.value.trim() || !Number.isInteger(v) || v < f.min || v > f.max) { throw new Error("integer"); }
      } else if (f.type === "identifiers") {
        v = z.value.trim() ? z.value.split(",").map(function (x) { return x.trim(); }) : [];
        if (v.length > (Number.isInteger(f.max) ? f.max : 128) || new Set(v).size !== v.length || v.some(function (x) { return !/^[a-zA-Z0-9_.-]{1,64}$/.test(x); })) { throw new Error("list"); }
      } else { throw new Error("type"); }
      body[f.key] = v;
    });
    if (body.margin_m < body.radius_m) { throw new Error("margin"); }
    return body;
  }
  function consentement(t, e, body, previous) {
    if (body.enabled !== true || previous.enabled) { return true; }
    var derogation = C.verifier(e.preflight);
    if (e.validation !== "validated") {
      if (!VR.confirmer((e.name || e.id) + t.confirm)) { return false; }
      body.confirm_unvalidated = true;
    }
    if (derogation) {
      if (!VR.confirmer(t.override)) { return false; }
      body.override_budget = true;
    }
    return true;
  }
  function dateFiltre(s, lg) {
    var v = s.trim().replace(" ", "T");
    if (!v) { return ""; }
    if (lg === "fr") { v = v.replace(/^(\d\d)\/(\d\d)\/(\d{4})T/, "$3-$2-$1T"); }
    if (!/^\d{4}-\d\d-\d\dT\d\d:\d\d(:\d\d)?$/.test(v)) { return null; }
    if (v.length === 16) { v += ":00"; }
    var ms = Date.parse(v + "Z");
    return Number.isFinite(ms) && new Date(ms).toISOString().slice(0,19) === v ? v : null;
  }
  function requete(filters) {
    var parts = [];
    if (filters.tile !== "") {
      if (!/^\d{1,4}$/.test(filters.tile) || Number(filters.tile) > 1023) { return null; }
      parts.push("tile=" + Number(filters.tile));
    }
    var start = 0;
    for (var k of ["from", "to"]) {
      if (filters[k] === null) { return null; }
      if (filters[k]) {
        var stamp = Date.parse(filters[k] + "Z") / 1000;
        if (!Number.isInteger(stamp) || stamp <= 0 || stamp < start) { return null; }
        start = stamp;
        parts.push(k + "=" + stamp);
      }
    }
    return parts.length ? "?" + parts.join("&") : "";
  }
  function page(id, file) {
    var filters = {from:"",to:"",tile:""}, message = "", busy = false;
    function chargerConseil(api, connu) {
      function lire(url) { return url ? VR.lire(api,url) : Promise.resolve(null); }
      return (Array.isArray(connu) ? Promise.resolve(connu) : Promise.all([lire("/api/v1/me"), VR.lireVbs(api)])).then(function (reponses) {
        var me = reponses[0];
        if (typeof VigieMenus !== "undefined") { VigieMenus.reseau(me); }
        var d = {role:me && me.role, op:VC.operateur(me), vbs:reponses[1]};
        if (!d.op) {
          if (id || d.role !== "viewer") { return d; }
          return lire(API + "/mountpoints").then(function (r) { d.mounts = r && r.mountpoints; d.choices = r && r.choices; return d; });
        }
        return lire(API).then(function (r) {
          d.absent = !r;
          d.engines = liste(r && r.engines).filter(function (e) { return e && nom(e.id); });
          d.control = r && r.control;
          d.revision = r && r.recommendation_revision;
          d.recommendations = Object.assign({}, r && r.recommendations);
          if (reserve(d.recommendations.rtk_network)) { d.recommendations.rtk_network = null; }
          d.engine = d.engines.find(function (e) { return e.id === id; });
          var e = d.engine;
          if (!e || !e.connected) { return d; }
          var status = route(e,"status"), q = requete(filters);
          return Promise.all([lire(status), lire(modifier(e,d.role) ? route(e,"settings") : null),
            lire(q && status ? status + q : null)]).then(function (a) {
            d.status = objet(a[0]);
            d.journal = q ? objet(a[2]) : d.status;
            d.config = a[1];
            if (d.status.engine && d.status.engine.id === id) { d.engine = d.status.engine; }
            return CarteMoteurs.charger(liste(frais(d.status.cells).items)).then(function () { return d; });
          });
        });
      });
    }
    function contenuConseil(lg,d) {
      var t = mots(lg);
      function titrePage(titre, texte, actions) {
        if (!id && (d.op || d.role === "viewer")) { return actions || ""; }
        return VR.ph(titre, texte, actions) + VR.rang2(lg, file, VR.eteints(d.vbs));
      }
      if (!d.op) {
        if (id || d.role !== "viewer") { return titrePage(t.title,t.forbidden); }
        return titrePage(t.mounts, "") + '<section class="p mot-liste" id="engine-mountpoints">' + C.client(t,d) + "</section>";
      }
      var refresh = VR.bouton(t.refresh, {icone:"recharger", attrs:' id="vbsp-refresh"'});
      var result = message && message.control ? C.refus(t,message.control) :
        message ? VR.message(message === "saved" || message === "recSaved" ? "ok" : "err",lib(t,message)) : "";
      if (!id) {
        var intro = lg === "en" ? "The switch requests a change. Status is based on observations reported by the service." :
          "L’interrupteur demande un changement. L’état affiché vient des observations du service.";
        return titrePage(t.title, intro, refresh) + result + C.bilan(t,d.control,"engine-budget") + '<div id="engines" class="mot-liste">' +
          (d.engines.some(montre) ? C.catalogue(t,Object.assign({},d,{engines:d.engines.filter(montre)}),function (e) { return carte(t,e,d.role); }) : VC.note(t.unavailable)) + "</div>";
      }
      var e = d.engine, back = lien("moteurs.html",t.title);
      if (!e || !e.connected) { return ailleurs(e) ? titrePage(valeur(e.name,t),t[ailleurs(e)[1]],lien(ailleurs(e)[0],t.openPage) + back) : titrePage(t.title,t.unavailable,back); }
      var top = titrePage(valeur(e.name,t), e.validation === "unvalidated" ?
        (lg === "en" ? "Experimental engine, not validated. Reserved for trials." : "Moteur expérimental, non validé. Réservé aux essais.") : t.observed, back + refresh);
      var nav = [["status","observed"],["map","map"],["journal","log"],["witnesses","witnesses"],["settings","settings"]].filter(function (k) {
        return k[0] === "status" || capable(e,k[0]);
      }).map(function (k) { return '<a href="#vbsp-' + (k[0] === "journal" ? "events" : k[0] === "witnesses" ? "witness-state" : k[0]) + '">' + t[k[1]] + "</a>"; }).join("");
      var s = d.status || {};
      return top + '<nav class="mot-outils" aria-label="' + t.title + '">' + nav + "</nav>" +
        '<div class="g">' + resume(t,e,s,lg) + (capable(e,"map") ? carteCellules(t,s,lg) : "") +
        (capable(e,"journal") ? journal(t,d.journal || {},lg,filters) : "") +
        (capable(e,"witnesses") ? temoins(t,s,lg) : "") +
        (capable(e,"settings") ? reglages(t,e,d.config,lg,d.role,result) : "") + "</div>";
    }
    function brancherConseil(main,d,o) {
      if (!d.op) { return; }
      var t = mots(o.langue());
      function el(k) { return main.ownerDocument.getElementById(k); }
      function click(k, f) { var b = el(k); if (b) { b.onclick = f; } }
      function erreur(e) {
        if (e.control || (e.corps && e.corps.control)) { return {control:e.control || e.corps.control}; }
        return e.statut === 409 ? "conflict" : e.statut === 400 ? "invalid" : e.statut === 403 ? "forbidden" : "cantSave";
      }
      function envoyer(e, body) {
        return o.api(route(e,"settings"), {methode:"PUT", corps:body}).then(function () {
          message = "saved"; o.rafraichir();
        });
      }
      click("vbsp-refresh",function () { message = ""; o.rafraichir(); });
      if (!id) {
        C.usages.forEach(function (usage) {
          var b = el("engine-recommend-save-" + usage), s = el("engine-recommend-" + usage);
          if (!s || !b) { return; }
          var initial = (d.recommendations && d.recommendations[usage]) || "";
          function changement() {
            return s.selectedIndex !== -1 && s.value !== initial && (s.value === "" || d.engines.some(function (e) {
              return e.id === s.value && e.usage === usage && C.allume(e);
            }));
          }
          s.onchange = function () { b.disabled = !changement(); };
          b.onclick = function () {
            if (busy || !changement()) { return; }
            busy = true; b.disabled = true; s.disabled = true;
            o.api(API + "/recommendations",{methode:"PUT",corps:{usage:usage,id:s.value || null,revision:d.revision}})
              .then(function () { initial = s.value; message = "recSaved"; o.rafraichir(); })
              .catch(function (ex) { message = ex.statut === 400 ? "recInvalid" : erreur(ex); o.rendre(); })
              .finally(function () { s.disabled = false; b.disabled = !changement(); busy = false; });
          };
        });
        d.engines.forEach(function (e) {
          var z = el(identifiant(e)+"-toggle");
          if (!z || !modifier(e,d.role)) { return; }
          z.onchange = function () {
            if (busy) { z.checked = e.enabled; return; }
            var on = z.checked;
            busy = true; z.disabled = true;
            o.api(route(e,"settings")).then(function (old) {
              if (!old || !Number.isInteger(old.revision) || old.enabled !== e.enabled) { throw {statut:409}; }
              var body = Object.assign({}, old, {enabled:on});
              if (!consentement(t,e,body,old)) { z.checked = e.enabled; return null; }
              return envoyer(e,body);
            }).catch(function (ex) {
              z.checked = e.enabled; message = erreur(ex); o.rendre();
            }).finally(function () { z.disabled = false; busy = false; });
          };
        });
        return;
      }
      var e = d.engine;
      if (!e || !e.connected) { return; }
      function filtrer(f) {
        if (requete(f) === null) { el("vbsp-filter-error").innerHTML = VR.message("err",t.period); return; }
        filters = f; message = ""; o.rafraichir();
      }
      click("vbsp-filter",function () {
        filtrer({tile:el("vbsp-tile").value, from:dateFiltre(el("vbsp-from").value, t.lg),
          to:dateFiltre(el("vbsp-to").value, t.lg)});
      });
      click("vbsp-clear",function () { filtrer({tile:"",from:"",to:""}); });
      main.querySelectorAll("[data-mot-tile]").forEach(function (m) {
        m.onclick = function () {
          if (!el("vbsp-tile")) { return; }
          el("vbsp-tile").value = m.getAttribute("data-mot-tile");
          el("vbsp-filter").click();
          el("vbsp-events").scrollIntoView({block:"start"});
        };
        if (m.tagName.toLowerCase() === "g") {
          m.onkeydown = function (ev) { if (ev.key === "Enter" || ev.key === " ") { ev.preventDefault(); m.onclick(); } };
        }
      });
      click("vbsp-save",function () {
        if (busy || !modifier(e,d.role) || !d.config) { return; }
        var body, msg = el("vbsp-result"), btn = el("vbsp-save");
        try { body = saisie(e,d.config.revision,el); }
        catch (ex) { msg.innerHTML = VR.message("err", t.invalid); return; }
        try {
          if (!consentement(t,e,body,d.config)) { el("vbsp-enabled").checked = d.config.enabled; return; }
        } catch (ex) {
          el("vbsp-enabled").checked = d.config.enabled;
          msg.innerHTML = C.refus(t,ex.control); return;
        }
        busy = true; btn.disabled = true;
        envoyer(e,body).then(function () {
          msg.innerHTML = VR.message("ok", t.saved + " " + appliquer(t,e));
        }).catch(function (ex) {
          var faute = erreur(ex);
          msg.innerHTML = faute.control ? C.refus(t,faute.control) : VR.message("err",lib(t,faute));
        }).finally(function () { busy = false; btn.disabled = false; });
      });
    }
    if (!id) { Near.page(chargerConseil, contenuConseil, brancherConseil); return; }
    Vigie.page({ onglet:"caster.html", sous:file, titre:{fr:id === "vbs-plus" ? "VBS+" : textes.title[0],en:id === "vbs-plus" ? "VBS+" : textes.title[1]},
      intervalle:10000, partiel:true, charger:chargerConseil, contenu:contenuConseil, brancher:brancherConseil });
  }
  return {page:page};
})();
