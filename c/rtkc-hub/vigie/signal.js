// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Bases › Signal des bases. Page remplie avec les données du hub :
//   GET /api/v1/monitoring             dernière minute de chaque base (mh-qc, table stream_sky) : suivi,
//                                      satellites par constellation, C/N0, pertes, cadence, suite des
//                                      messages, éphémérides du flux, score santé ; un propriétaire
//                                      ne reçoit que ses bases ;
//   GET /api/v1/bases/{mp}/sky?hours=  ciel de la base choisie (dernière minute) et ses courbes ;
//   GET /api/v1/stats/flows?minutes=60 débit entrant et salves conformes de la dernière heure (propre
//                                      au hub C, personnel du réseau) ;
//   GET /api/v1/stats/rtcm/counts?hours=1  messages RTCM reçus depuis le début de l'heure (collecte
//                                      « rtcm », éteinte par défaut ; personnel du réseau) ;
//   GET /api/v1/stats/rtcm             flux RTCM de tout le réseau (« Flux RTCM du
//                                      réseau », personnel du réseau) ;
//   PATCH /api/v1/bases/{mp} {qc_enabled: true}  « Suivre une base » (opérateur et plus) ;
//   GET /api/v1/osnma                  état d'authentification Galileo OSNMA lu par chaque Station dans son
//                                      récepteur (propre au hub C, lecture seule, un propriétaire : ses bases).
// Fonctions ajoutées (#/monitoring), après
// <!-- vigie:ajouts --> : choix de la base et de la période au clavier, recherche, détail de la
// dernière minute (origine, analyse, suite et types de messages, qualité par signal, C/N0 selon
// l'élévation, satellites suivis), résumé du réseau (données récentes, ciel disponible, cadence
// médiane) et flux RTCM du réseau.
/* global Vigie, VB */
(function () {
  "use strict";
  var MONO = VB.MONO;
  var T = {
    fr: {
      titre: "Signal des bases",
      phrase: "La dernière minute de chaque base suivie : satellites, signal, cadence des messages, score santé. Un clic sur une base ouvre son ciel et ses courbes.",
      suivre: "Suivre une base",
      puces: [["all", "Toutes"], ["on", "Suivies"], ["off", "Non suivies"], ["issue", "À regarder"]],
      basesN: function (n, x) { return x + (n > 1 ? " bases" : " base"); },
      tetes: ["Base", "Verdict", "Sat. G · E · R · C", "C/N0", "Pertes", "Cadence", "Salves conformes", "Score"],
      verdicts: { recu: "reçues", fige: "flux figé", silence: "corrections interrompues", retard: "corrections en retard",
        lacunes: "corrections manquantes", horloge: "horloge à vérifier", invalide: "données inutilisables",
        degrade: "réception dégradée", inconnu: "réception inconnue", attente: "prochaine correction attendue",
        mesure: "mesure en cours", irregulier: "réception irrégulière", off: "non suivie", quar: "quarantaine", muette: "muette", geo: "sans géométrie", pertes: "pertes de verrouillage", cadence: "cadence irrégulière", bon: "bon" },
      parMin: " / min", gigue: "gigue", sat: "sat.", score: "score",
      sansT: "Aucune base sur ce hub", sansX: "Reliez une première base (Bases › Liste et carte), puis suivez-la : ses mesures paraîtront ici.",
      demoT: "Pas de mesures en mode démonstration", demoX: "Les bases montrées ailleurs sont fictives : elles n’envoient aucun signal. Les mesures paraîtront ici avec la première vraie base suivie.",
      sansMienneT: "Aucune base n’est rattachée à votre compte", sansMienneX: "Demandez à l’équipe de ce hub de rattacher la vôtre à votre compte : ses mesures paraîtront ici.", videT: "Aucune base pour ce filtre", videX: "Choisissez un autre filtre ou videz la recherche.",
      cielDe: function (mp) { return "Ciel de " + mp; }, ciel: "Ciel",
      cielAria: "Carte du ciel : position des satellites au-dessus de l'antenne",
      cielVideT: "Aucun ciel pour l’instant", cielVideX: "mh-qc écrit une ligne par minute pour les bases suivies : le ciel apparaît à la première analyse.",
      sansBaseT: "Aucune base choisie", sansBaseX: "Choisissez une base dans la liste ou dans le choix sous la page.",
      legende: "Forme et couleur selon la constellation ; contour orange : C/N0 sous 35 dB-Hz ; symbole creux : sans C/N0.",
      pertesSat: function (n, m) { return " Pertes de verrouillage sur " + n + (n > 1 ? " satellites" : " satellite") + " cette minute, dont " + m + " sous 30° d’élévation" + (m * 2 > n ? " : les satellites bas perdent le plus, masque possible (arbre, bâtiment)." : "."); },
      sansPos: function (n) { return " " + n + (n > 1 ? " satellites suivis sans position sur le ciel" : " satellite suivi sans position sur le ciel") + " (ni éphémérides ni position de la station)."; },
      surH: function (mp, h) { return mp + " sur " + h; },
      heures: { 1: "1 heure", 6: "6 heures", 24: "24 heures", 168: "7 jours" },
      cnrMoyen: "C/N0 moyen", pertesDemi: "Pertes par minute ÷ 2",
      heuresResumees: "Certaines heures sont résumées. Les courbes gardent les moyennes et les pertes de chaque minute, sans le détail par satellite.",
      courbesAria: function (mp, h) { return "C/N0 et pertes de verrouillage de " + mp + " sur " + h; },
      courbesVideT: "Aucune mesure sur la période", courbesVideX: "Le hub n’a reçu aucune minute analysée de cette base sur la période choisie.",
      hier: "hier",
      reseau: "Flux du réseau", derniereHeure: "dernière heure",
      suivies: "Bases suivies", sur: function (a, b) { return a + " sur " + b; },
      messages: function (h) { return "Messages RTCM reçus depuis " + h; }, messagesSans: "Messages RTCM reçus",
      salves: "Salves conformes", debit: "Débit entrant", sansEph: "Bases sans éphémérides", placees: "placées grâce aux autres",
      collecteEteinte: "collecte « rtcm » éteinte", reserve: "réservé à l’équipe du réseau", millions: " millions", million: " million",
      unites: ["o/s", "ko/s", "Mo/s"],
      // Dialogue « Suivre une base »
      suivreX: "Le suivi (contrôle qualité, ciel, flux) ouvre un abonnement au flux de la base ; pour une base en proxy, une connexion au caster amont. Première analyse dans une à deux minutes.",
      suivreChamp: "Base à suivre", suivreBtn: "Suivre", annuler: "Annuler", aucuneASuivre: "Toutes les bases sont déjà suivies (une base en quarantaine ne peut pas l’être).",
      suivreOk: function (mp) { return mp + " : suivi activé, première analyse dans une à deux minutes."; },
      // Partie ajoutée
      choix: "Base et période", choixX: "Au clavier : la base dont le ciel et les courbes s’affichent, et la période des courbes. La recherche filtre la liste.",
      baseAff: "Base affichée", periode: "Période des courbes", chercher: "Rechercher", chercherAide: "point de montage, lieu ou suite de messages",
      fiche: "Fiche de la base",
      detail: function (mp) { return "Dernière minute de " + mp; },
      origine: "Origine", suivi: "Suivi", suivie: "suivie", nonSuivie: "non suivie", analyse: "Dernière analyse", jamais: "aucune",
      places: "Satellites placés sur le ciel", eph: "Éphémérides", ephFlux: "dans le flux", ephAutre: "d’une autre base suivie", suite: "Suite des messages",
      dessalves: function (p, n) { return p + " % des " + n + " salves"; }, cadence: "Cadence",
      types: ["Type", "Contenu", "Messages / min", "Intervalle"], sansSuite: "Aucune salve de messages observée sur la dernière minute.",
      sigqc: "Qualité par signal", igsOk: "conforme IGS", igsKo: "hors seuils IGS", incomplet: "incomplet",
      multitrajet: "Multitrajet (seuil 0,30 m)", sauts: "Sauts (seuil 1 ‰)", completude: "Complétude au-dessus de 10° (seuil 95 %)",
      sansSigqc: "Pas de contrôle par signal (il faut deux bandes et des éphémérides).",
      cnrEl: "C/N0 selon l’élévation", cnrElX: "signal principal de chaque satellite, dernière minute",
      cnrElAria: "C/N0 du signal principal de chaque satellite selon son élévation",
      sansCnrEl: "Pas de C/N0 avec élévation (éphémérides ou position absentes).",
      nsat: "Satellites suivis", nsatAria: function (mp, h) { return "Nombre de satellites suivis par " + mp + " sur " + h; },
      resume: "Résumé de la dernière minute", recentes: "Données récentes (5 min)", cielDispo: "Ciel disponible", ephAutres: "Éphémérides d’une autre base",
      sansEphFlux: "flux sans éphémérides", cadMed: "Cadence médiane", aRegarder: "À regarder",
      nonSuivies: function (n, op) { return n + (n > 1 ? " bases ne sont pas suivies" : " base n’est pas suivie") + " : pas de ciel ni d’analyse de flux. " + (op ? "Bouton « Suivre une base » en haut de la page." : "Un opérateur peut activer le suivi.") + " Chaque suivi ouvre un abonnement au flux, et pour une base en proxy une connexion au caster amont."; },
      rtcm: "Flux RTCM du réseau",
      rtcmX: function (n, pluriel) { return "Pour chaque base non archivée, le tableau utilise son dernier relevé mh-qc de moins de 10 minutes (" + n + (pluriel ? " bases observées" : " base observée") + ")."; },
      rtcmVide: "Aucun relevé de base non archivée dans les 10 dernières minutes.",
      spb: ["Constellation", "Bases", "Min", "Médiane", "Moyenne", "Max"], cnrElTab: "Élévation (°)",
      suites: ["Suite de messages", "Bases"], typesNet: ["Type", "Contenu", "Bases", "Part des bases observées"], signaux: "Signaux", cadences: "Cadence des époques",
      pertes1000: "Pertes de verrouillage pour 1 000 cellules satellite × signal",
      rtcmErr: "Analyse des flux RTCM indisponible : ",
      // OSNMA (route propre au hub C /api/v1/osnma)
      osnT: "Authentification Galileo (OSNMA)",
      osnX: "État d’authentification de la navigation Galileo, calculé par le récepteur de chaque base et simplement relu par la Station (lecture seule : rien n’est commandé au récepteur). Réglage de la Station, éteint par défaut.",
      osnVide: "Aucune Station n’envoie son état OSNMA : la lecture est éteinte par défaut ; elle se règle dans la Station (page Réglages).",
      osnErr: "État OSNMA indisponible : ",
      osnTetes: ["Base", "État", "Satellites authentifiés", "Satellites refusés", "Écart d’heure", "Reçu"],
      osnEtat: { en_service: "en service", initialisation: "initialisation", attente_heure: "attente de l’heure", echec: "échec", desactive: "désactivé dans le récepteur", non_disponible: "non offert par le récepteur", inconnu: "état inconnu", perime: "plus de nouvelles" },
      osnAlerte: { echec: "échec de l’authentification", usurpation: "satellites refusés : brouillage ou leurrage possible", non_authentifie: "pas d’authentification depuis trop longtemps" },
      osnEcarter: "Proposition : écarter la base du service (mise en pause, jamais automatique)", osnEcarterLien: "Ouvrir la fiche de la base pour décider",
      osnAge: function (s) { return "il y a " + (s < 90 ? s + " s" : Math.round(s / 60) + " min"); },
      osnBilan: function (c) { return c.alert + " en alerte · " + c.authenticating + " en service · " + c.not_available + " sans OSNMA · " + c.other + " autres · " + c.stale + " sans nouvelles"; },
      sys: { G: "GPS", R: "GLONASS", E: "Galileo", C: "BeiDou", J: "QZSS", S: "SBAS", I: "NavIC" },
      rtcmLib: { 1005: "position de la station", 1006: "position + hauteur d’antenne", 1007: "antenne", 1008: "antenne + série", 1019: "éphémérides GPS", 1020: "éphémérides GLONASS", 1033: "récepteur et antenne", 1042: "éphémérides BeiDou", 1044: "éphémérides QZSS", 1045: "éphémérides Galileo F/NAV", 1046: "éphémérides Galileo I/NAV", 1230: "biais GLONASS", 4072: "u-blox propriétaire", 4076: "IGS SSR" }
    },
    en: {
      titre: "Base signal",
      phrase: "The last minute of each followed base: satellites, signal, message rate, health score. Click a base to open its sky and curves.",
      suivre: "Follow a base",
      puces: [["all", "All"], ["on", "Followed"], ["off", "Not followed"], ["issue", "To check"]],
      basesN: function (n, x) { return x + (n === 1 ? " base" : " bases"); },
      tetes: ["Base", "Verdict", "Sats G · E · R · C", "C/N0", "Losses", "Rate", "Compliant bursts", "Score"],
      verdicts: { recu: "received", fige: "frozen stream", silence: "corrections interrupted", retard: "late corrections",
        lacunes: "missing corrections", horloge: "check clock", invalide: "unusable data",
        degrade: "degraded reception", inconnu: "reception unknown", attente: "awaiting next correction",
        mesure: "measuring", irregulier: "irregular reception", off: "not followed", quar: "quarantine", muette: "silent", geo: "no geometry", pertes: "loss of lock", cadence: "irregular rate", bon: "good" },
      parMin: " / min", gigue: "jitter", sat: "sats", score: "score",
      sansT: "No base on this hub", sansX: "Connect a first base (Bases › List and map), then follow it: its measurements will show here.",
      demoT: "No measurements in demo mode", demoX: "The bases shown elsewhere are made up: they send no signal. Measurements will show here with the first real base followed.",
      sansMienneT: "No base is attached to your account", sansMienneX: "Ask this hub’s team to attach yours to your account: its measurements will show here.", videT: "No base for this filter", videX: "Pick another filter or clear the search.",
      cielDe: function (mp) { return mp + " sky"; }, ciel: "Sky",
      cielAria: "Sky plot: position of the satellites above the antenna",
      cielVideT: "No sky yet", cielVideX: "mh-qc writes one line per minute for followed bases: the sky appears with the first analysis.",
      sansBaseT: "No base chosen", sansBaseX: "Pick a base in the list or in the choice below the page.",
      legende: "Shape and colour by constellation; orange outline: C/N0 below 35 dB-Hz; hollow symbol: no C/N0.",
      pertesSat: function (n, m) { return " Loss of lock on " + n + (n === 1 ? " satellite" : " satellites") + " this minute, " + m + " below 30° elevation" + (m * 2 > n ? ": low satellites lose most, possible obstruction (tree, building)." : "."); },
      sansPos: function (n) { return " " + n + (n === 1 ? " tracked satellite" : " tracked satellites") + " without a position in the sky (neither ephemerides nor station position)."; },
      surH: function (mp, h) { return mp + " over " + h; },
      heures: { 1: "1 hour", 6: "6 hours", 24: "24 hours", 168: "7 days" },
      cnrMoyen: "Mean C/N0", pertesDemi: "Losses per minute ÷ 2",
      heuresResumees: "Some hours are summarized. The charts retain minute averages and loss counts without individual satellite details.",
      courbesAria: function (mp, h) { return "C/N0 and loss of lock of " + mp + " over " + h; },
      courbesVideT: "No measurement over the period", courbesVideX: "The hub received no analysed minute from this base over the chosen period.",
      hier: "yesterday",
      reseau: "Network streams", derniereHeure: "last hour",
      suivies: "Bases followed", sur: function (a, b) { return a + " of " + b; },
      messages: function (h) { return "RTCM messages received since " + h; }, messagesSans: "RTCM messages received",
      salves: "Compliant bursts", debit: "Incoming rate", sansEph: "Bases without ephemerides", placees: "placed thanks to the others",
      collecteEteinte: "“rtcm” collection off", reserve: "network team only", millions: " million", million: " million",
      unites: ["B/s", "kB/s", "MB/s"],
      suivreX: "Following (quality control, sky, stream) opens a subscription to the base stream; for a proxied base, a connection to the upstream caster. First analysis within one or two minutes.",
      suivreChamp: "Base to follow", suivreBtn: "Follow", annuler: "Cancel", aucuneASuivre: "Every base is already followed (a quarantined base cannot be).",
      suivreOk: function (mp) { return mp + ": following on, first analysis within one or two minutes."; },
      choix: "Base and period", choixX: "With the keyboard: the base whose sky and curves are shown, and the period of the curves. The search filters the list.",
      baseAff: "Base shown", periode: "Period of the curves", chercher: "Search", chercherAide: "mountpoint, place or message sequence",
      fiche: "Base page",
      detail: function (mp) { return "Last minute of " + mp; },
      origine: "Origin", suivi: "Following", suivie: "followed", nonSuivie: "not followed", analyse: "Last analysis", jamais: "none",
      places: "Satellites placed in the sky", eph: "Ephemerides", ephFlux: "in the stream", ephAutre: "from another followed base", suite: "Message sequence",
      dessalves: function (p, n) { return p + " % of " + n + " bursts"; }, cadence: "Rate",
      types: ["Type", "Content", "Messages / min", "Interval"], sansSuite: "No message burst seen over the last minute.",
      sigqc: "Quality per signal", igsOk: "IGS compliant", igsKo: "outside IGS limits", incomplet: "incomplete",
      multitrajet: "Multipath (limit 0.30 m)", sauts: "Slips (limit 1 ‰)", completude: "Completeness above 10° (limit 95 %)",
      sansSigqc: "No per-signal check (two bands and ephemerides are needed).",
      cnrEl: "C/N0 by elevation", cnrElX: "main signal of each satellite, last minute",
      cnrElAria: "C/N0 of the main signal of each satellite by elevation",
      sansCnrEl: "No C/N0 with elevation (no ephemerides or position).",
      nsat: "Satellites tracked", nsatAria: function (mp, h) { return "Number of satellites tracked by " + mp + " over " + h; },
      resume: "Summary of the last minute", recentes: "Recent data (5 min)", cielDispo: "Sky available", ephAutres: "Ephemerides from another base",
      sansEphFlux: "streams without ephemerides", cadMed: "Median rate", aRegarder: "To check",
      nonSuivies: function (n, op) { return n + (n === 1 ? " base is not followed" : " bases are not followed") + ": no sky and no stream analysis. " + (op ? "“Follow a base” button at the top of the page." : "An operator can turn following on.") + " Each follow opens a subscription to the stream, and for a proxied base a connection to the upstream caster."; },
      rtcm: "Network RTCM streams",
      rtcmX: function (n, pluriel) { return "For each non-archived base, the table uses its latest mh-qc reading less than 10 minutes old (" + n + (pluriel ? " observed bases" : " observed base") + ")."; },
      rtcmVide: "No readings from non-archived bases in the last 10 minutes.",
      spb: ["Constellation", "Bases", "Min", "Median", "Mean", "Max"], cnrElTab: "Elevation (°)",
      suites: ["Message sequence", "Bases"], typesNet: ["Type", "Content", "Bases", "Share of observed bases"], signaux: "Signals", cadences: "Epoch rate",
      pertes1000: "Loss of lock per 1,000 satellite × signal cells",
      rtcmErr: "RTCM stream analysis unavailable: ",
      // OSNMA (hub C route /api/v1/osnma; added part, no mock-up)
      osnT: "Galileo authentication (OSNMA)",
      osnX: "Galileo navigation authentication status, computed by each base's receiver and simply read back by the Station (read-only: nothing is commanded to the receiver). Station setting, off by default.",
      osnVide: "No Station sends its OSNMA status: reading is off by default; it is set in the Station (Settings page).",
      osnErr: "OSNMA status unavailable: ",
      osnTetes: ["Base", "Status", "Authenticated satellites", "Rejected satellites", "Time offset", "Received"],
      osnEtat: { en_service: "in service", initialisation: "initialising", attente_heure: "waiting for time", echec: "failed", desactive: "off in the receiver", non_disponible: "not offered by the receiver", inconnu: "unknown status", perime: "no news" },
      osnAlerte: { echec: "authentication failed", usurpation: "rejected satellites: jamming or spoofing possible", non_authentifie: "no authentication for too long" },
      osnEcarter: "Suggestion: take the base out of service (pause, never automatic)", osnEcarterLien: "Open the base page to decide",
      osnAge: function (s) { return (s < 90 ? s + " s" : Math.round(s / 60) + " min") + " ago"; },
      osnBilan: function (c) { return c.alert + " alerting · " + c.authenticating + " in service · " + c.not_available + " without OSNMA · " + c.other + " other · " + c.stale + " silent"; },
      sys: { G: "GPS", R: "GLONASS", E: "Galileo", C: "BeiDou", J: "QZSS", S: "SBAS", I: "NavIC" },
      rtcmLib: { 1005: "station position", 1006: "position + antenna height", 1007: "antenna", 1008: "antenna + serial", 1019: "GPS ephemerides", 1020: "GLONASS ephemerides", 1033: "receiver and antenna", 1042: "BeiDou ephemerides", 1044: "QZSS ephemerides", 1045: "Galileo F/NAV ephemerides", 1046: "Galileo I/NAV ephemerides", 1230: "GLONASS biases", 4072: "u-blox proprietary", 4076: "IGS SSR" }
    }
  };
  var SYS = ["G", "E", "R", "C"];
  var SYS_VAR = { G: "var(--G)", E: "var(--E)", R: "var(--R)", C: "var(--B)" };
  var PERIODES = [1, 6, 24, 168];
  var MSM = ["GPS", "GLONASS", "Galileo", "SBAS", "QZSS", "BeiDou", "NavIC"];

  var st = { filtre: "issue", q: "", choisie: null, heures: 24 };
  var CTX = { main: null, d: null, outils: null, lignes: [] };
  var suivi = false;

  function lg() { return document.documentElement.lang === "en" ? "en" : "fr"; }
  function rendre() { if (CTX.outils) { CTX.outils.rendre(); } }
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e && e.message ? e.message : String(e) }; });
  }
  function num(v) { return v === null || v === undefined || v === "" ? null : isFinite(Number(v)) ? Number(v) : null; }
  function frais(b) { return !!b.at && Date.now() - Date.parse(b.at) < 5 * 60e3; }
  // Verdict d'une base (monIssue) : suivie mais muette, sans géométrie, avec
  // pertes, cadence irrégulière (gigue > 0,1 s ou moins de 80 % de salves conformes).
  function verdict(b) {
    if (!b.followed) { return b.state === "quarantine" ? ["quar", "mut"] : ["off", "mut"]; }
    if (!frais(b)) { return ["muette", "err"]; }
    if (!num(b.n_geo)) { return ["geo", "warn"]; }
    if (num(b.slips) > 0) { return ["pertes", "warn"]; }
    var j = num(b.jitter_s), p = num(b.pattern_share);
    if ((j !== null && j > 0.1) || (p !== null && p < 0.8)) { return ["cadence", "warn"]; }
    return ["bon", j === null || p === null || num(b.slips) === null ? "mut" : "ok"];
  }
  // L'état du trajet complète le verdict GNSS. Un flux illisible peut
  // coexister avec une perte de verrouillage mesurée dans la dernière minute.
  function etatTrajet(b) {
    var c = b.continuite;
    if (["fige", "silence", "invalide"].includes(c)) { return [c, "err"]; }
    if (c === "pertes") { return ["lacunes", "err"]; }
    if (["retard", "degrade", "horloge", "irregulier"].includes(c)) { return [c, "warn"]; }
    if (["attente", "mesure", "inconnu"].includes(c)) { return [c, "mut"]; }
    return c === "ok" ? ["recu", "ok"] : null;
  }
  function aRegarder(b) {
    var r = etatTrajet(b);
    return b.followed && (verdict(b)[0] !== "bon" ||
      !!(r && (r[1] === "err" || r[1] === "warn" || r[0] === "inconnu")));
  }
  function fiche(b, t, l) {
    var r = etatTrajet(b);
    if (!r) { return ""; }
    return VB.pill(r[1], t.verdicts[r[0]]) + ' <a data-trajet-base href="base.html#' + encodeURIComponent(b.mountpoint) +
      '/qualite">' + (l === "en" ? "View base" : "Fiche") + "</a>";
  }
  function garde(b, f) {
    return f === "all" || (f === "on" && b.followed) || (f === "off" && !b.followed) || (f === "issue" && aRegarder(b));
  }
  function cherche(b) {
    var q = st.q.trim().toLowerCase();
    return !q || [b.mountpoint, b.identifier, b.pattern].some(function (v) { return v && String(v).toLowerCase().indexOf(q) >= 0; });
  }
  function visibles(liste) { return liste.filter(function (b) { return garde(b, st.filtre) && cherche(b); }); }
  function staff(me) { return !!me && me.role !== "owner"; }
  function operateur(me) { return !!me && (me.role === "admin" || me.role === "operator"); }
  function primaire(cnr) { var k = Object.keys(cnr || {}); return k.length ? k.sort()[0] : null; }

  function charger(api) {
    var h = location.hash ? decodeURIComponent(location.hash.slice(1)) : "";
    if (h && !st.choisie) { st.choisie = h; }
    return Promise.all([lire(api, "/api/v1/me"), api("/api/v1/monitoring")]).then(function (r) {
      var me = r[0] && !r[0].erreur ? r[0] : null, liste = Array.isArray(r[1]) ? r[1] : [];
      var mp = st.choisie && liste.some(function (b) { return b.mountpoint === st.choisie; }) ? st.choisie : null;
      if (!mp) {
        var v = visibles(liste).filter(function (b) { return b.at; });
        var s = v.length ? v : liste.filter(function (b) { return b.at; });
        // Aucune base mesurée : la première quand même, montrée choisie dans la liste ; ses panneaux disent « aucune mesure ».
        if (!s.length) { s = visibles(liste); }
        if (!s.length) { s = liste; }
        mp = s.length ? s[0].mountpoint : null;
      }
      var eq = staff(me);
      return Promise.all([
        mp ? lire(api, "/api/v1/bases/" + encodeURIComponent(mp) + "/sky?hours=" + st.heures) : null,
        eq ? lire(api, "/api/v1/stats/flows?minutes=60") : null,
        eq ? lire(api, "/api/v1/stats/rtcm/counts?hours=1") : null,
        eq ? lire(api, "/api/v1/stats/rtcm") : null,
        lire(api, "/api/v1/osnma"),
        mp ? lire(api, "/api/v1/bases/" + encodeURIComponent(mp) + "/qc?signal=true") : null
      ]).then(function (x) {
        return { me: me, liste: liste, mp: mp, ciel: x[0], flux: x[1], compte: x[2], rtcm: x[3], osnma: x[4], qualite: x[5], heures: st.heures };
      });
    });
  }

  // ---- composants
  function tete(icone, titre, droite) {
    return '<div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex">' + VB.ico(icone, 18, "currentColor", "1.7") +
      '</span><h2 style="margin:0;font-family:' + VB.DISP + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' + titre + "</h2>" +
      (droite === null ? "" : '<span style="margin-left:auto;font-family:' + MONO + ';font-size:12px;color:var(--mut);text-align:right">' + droite + "</span>") + "</div>";
  }
  function carte(icone, titre, droite, corps, cls) { return '<section class="p ' + cls + '">' + tete(icone, titre, droite) + corps + "</section>"; }
  function note(t) { return '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t + "</p>"; }
  function puces(t, liste, demo) {
    var n = { all: liste.length, on: 0, off: 0, issue: 0 };
    var complet = true;
    liste.forEach(function (b) {
      if (!b.followed) { n.off++; return; }
      n.on++;
      var etat = verdict(b);
      if (aRegarder(b)) { n.issue++; }
      if (etat[1] === "mut") { complet = false; }
    });
    var bilan = n.on ? '<div class="bilan-page" data-etat="' + (n.issue ? "warn" : complet ? "ok" : "") + '">' +
      (lg() === "en" ? "Followed bases to check" : "Bases suivies à regarder") + " · " +
      VB.nb(n.issue, 0, lg()) + " / " + VB.nb(n.on, 0, lg()) + "</div>" : "";
    return '<div class="signal-filtres">' + t.puces.map(function (p) {
      var on = st.filtre === p[0];
      return VB.on(function () { st.filtre = p[0]; rendre(); }) + '<a href="#"' + (on ? ' aria-current="true"' : "") +
        ' style="display:inline-flex;align-items:center;gap:8px;min-height:40px;padding:0 14px;border-radius:999px;font-size:13.5px;font-weight:500;border:1px solid ' +
        (on ? "var(--ink);background:var(--ink);color:var(--bg)" : "var(--line);background:transparent;color:var(--ink2)") + '">' + p[1] +
        '<span style="font-family:' + MONO + ';font-size:12px;opacity:.8">' + (demo ? "—" : VB.nb(n[p[0]], 0, lg())) + "</span></a>";
    }).join("") + "</div>" + bilan;
  }
  function satsSys(b) {
    if (!b.by_sys) { return "—"; }
    return SYS.map(function (k) { return Number(b.by_sys[k]) || 0; }).join(" · ");
  }
  function cadence(b, t, l) {
    var c = num(b.cadence_s), j = num(b.jitter_s);
    if (c === null) { return "—"; }
    return VB.nb(c, c >= 10 || Math.abs(c - Math.round(c)) < 0.005 ? 0 : 2, l) + " s" + (j === null ? "" : " · " + t.gigue + " " + VB.nb(j * 1000, 0, l) + " ms");
  }
  function pertes(b, t, l) {
    var s = num(b.slips);
    if (s === null || !b.at) { return "—"; }
    return s ? VB.nb(s, 0, l) + t.parMin : "0";
  }
  function pct(v, l) { return v === null ? "—" : VB.nb(v * 100, 0, l) + " %"; }
  // Score d'une base muette : « sans objet », jamais un nombre actuel (VB.scoreSansObjet). La page
  // la dit muette quand sa dernière minute analysée a 5 minutes ou plus (verdict), le hub aussi.
  function scoreMuet(b, vd, l) {
    var page = vd[0] === "muette" && num(b.health_score) !== null
      ? { silence_s: b.at ? Math.max(0, (Date.now() - Date.parse(b.at)) / 1000) : null, derniere_donnee: b.at } : null;
    return VB.scoreSansObjet(b, l, page);
  }
  function scoreCellule(b, vd, l) {
    var so = scoreMuet(b, vd, l), sc = num(b.health_score);
    if (!so) { return sc === null ? "—" : VB.nb(sc, 0, l); }
    return '<span data-score="sans-objet" style="color:var(--mut)">' + so.court + '</span><div style="font-family:inherit;font-size:12px;color:var(--mut);white-space:normal;min-width:12em">' +
      so.detail + (so.dernier ? " · " + so.dernier : "") + "</div>";
  }
  function scoreTel(b, vd, l) {
    var so = scoreMuet(b, vd, l), sc = num(b.health_score);
    if (!so) { return sc === null ? "—" : VB.nb(sc, 0, l); }
    return so.court + " (" + so.detail + (so.dernier ? " · " + so.dernier : "") + ")";
  }
  // Aucune base dans la liste : hub vide, ou propriétaire sans base à lui ; en mode démonstration, le hub
  // montre ailleurs des bases fictives, qui n'ont pas de mesures : ni « aucune base », ni zéro.
  function enDemo(d) { return !d.liste.length && Vigie.demo(); }
  function sansListe(t, d) { return enDemo(d) ? VB.vide("vide", t.demoT, t.demoX) : d.me && d.me.role === "owner" ? VB.vide("vide", t.sansMienneT, t.sansMienneX) : VB.vide("vide", t.sansT, t.sansX); }
  // Aucune base choisie : ne demande de choisir que s'il y a de quoi choisir.
  function sansChoix(t, d) { return d.liste.length ? VB.vide("vide", t.sansBaseT, t.sansBaseX) : sansListe(t, d); }
  function liste(t, d, l) {
    var v = visibles(d.liste);
    CTX.lignes = v.map(function (b) { return b.mountpoint; });
    var titre = t.puces.filter(function (p) { return p[0] === st.filtre; })[0][1];
    var corps;
    if (!v.length) { corps = d.liste.length ? VB.vide("vide", t.videT, t.videX) : sansListe(t, d); } else if (VB.tel()) {
      corps = v.map(function (b) {
        var vd = verdict(b), cn = num(b.cnr_avg);
        return VB.ligneTel(VB.on(function () { choisir(b.mountpoint); }) + '<a href="#" class="signal-base" style="font-family:' + MONO + '">' + VB.esc(b.mountpoint) + "</a>", '<span class="signal-etat">' + VB.pill(vd[1], t.verdicts[vd[0]]) + (b.continuite ? fiche(b, t, l) : "") + "</span>",
          t.sat + " " + satsSys(b) + " · C/N0 " + (cn === null ? "—" : VB.nb(cn, 0, l)) + " · " + t.score + " " + scoreTel(b, vd, l));
      }).join("");
    } else {
      var trajets = v.some(function (b) { return b.continuite; });
      var colonnes = trajets ? t.tetes.concat(["Corrections"]) : t.tetes;
      corps = VB.tableau(colonnes, v.map(function (b) {
        var vd = verdict(b), cn = num(b.cnr_avg), ps = num(b.pattern_share);
        return '<tr><td class="m">' + VB.esc(b.mountpoint) + "</td><td>" + VB.pill(vd[1], t.verdicts[vd[0]]) + '</td><td class="m">' + satsSys(b) +
          '</td><td class="m">' + (cn === null ? "—" : VB.nb(cn, 0, l)) + '</td><td class="m">' + pertes(b, t, l) + '</td><td class="m">' + cadence(b, t, l) +
          '</td><td class="m">' + (b.at ? pct(ps, l) : "—") + '</td><td class="m">' + scoreCellule(b, vd, l) + "</td>" +
          (trajets ? "<td>" + (fiche(b, t, l) || "—") + "</td>" : "") + "</tr>";
      }), trajets ? 1060 : 900);
    }
    return carte("antenna", titre, enDemo(d) ? "—" : t.basesN(v.length, VB.nb(v.length, 0, l)), corps, "c12 signal-liste");
  }

  // ---- ciel
  function forme(s, x, y, r, attrs) {
    if (s === "E") { return '<path d="M' + x.toFixed(1) + " " + (y - r * 1.25).toFixed(1) + "l" + (r * 1.25).toFixed(1) + " " + (r * 1.25).toFixed(1) + "l" + (-r * 1.25).toFixed(1) + " " + (r * 1.25).toFixed(1) + "l" + (-r * 1.25).toFixed(1) + " " + (-r * 1.25).toFixed(1) + 'z"' + attrs + "/>"; }
    if (s === "R") { return '<path d="M' + x.toFixed(1) + " " + (y - r * 1.2).toFixed(1) + "l" + (r * 1.15).toFixed(1) + " " + (r * 2.05).toFixed(1) + "h" + (-r * 2.3).toFixed(1) + 'z"' + attrs + "/>"; }
    if (s === "C") { return '<rect x="' + (x - r * 0.95).toFixed(1) + '" y="' + (y - r * 0.95).toFixed(1) + '" width="' + (r * 1.9).toFixed(1) + '" height="' + (r * 1.9).toFixed(1) + '" rx="1"' + attrs + "/>"; }
    return '<circle cx="' + x.toFixed(1) + '" cy="' + y.toFixed(1) + '" r="' + r + '"' + attrs + "/>";
  }
  function cielSvg(t, sats, l) {
    var o = ['<svg role="img" aria-label="' + t.cielAria + '" viewBox="-124 -124 248 248" style="width:100%;max-width:440px;display:block;margin:0 auto">',
      '<circle r="100" style="fill:var(--p2);stroke:var(--line)"/>',
      '<defs><linearGradient id="sw" x1="0" y1="0" x2="1" y2="0"><stop offset="0" style="stop-color:var(--ink)" stop-opacity="0"/><stop offset="1" style="stop-color:var(--ink)" stop-opacity=".09"/></linearGradient></defs>',
      '<g class="sweep"><circle r="100" fill="none"/><path d="M0 0L0 -100A100 100 0 0 1 50 -86.600z" fill="url(#sw)"/><path d="M0 0V-100" style="stroke:var(--ink)" stroke-opacity=".22"/></g>',
      '<circle r="66.7" fill="none" style="stroke:var(--line)"/><circle r="33.3" fill="none" style="stroke:var(--line)"/>',
      '<circle r="88.900" fill="none" stroke-opacity=".55" stroke-dasharray="2 4" style="stroke:var(--mut)"/>',
      '<path d="M-100 0H100M0-100V100" style="stroke:var(--line)"/>'];
    [[l === "en" ? "N" : "N", 0, -108], [l === "en" ? "E" : "E", 112, 3.5], ["S", 0, 116], [l === "en" ? "W" : "O", -112, 3.5]].forEach(function (p) {
      o.push('<text x="' + p[1] + '" y="' + p[2] + '" text-anchor="middle" font-family="' + MONO + '" font-size="9" font-weight="600" style="fill:var(--ink2)">' + p[0] + "</text>");
    });
    sats.forEach(function (s) {
      var el = num(s.el), az = num(s.az);
      if (el === null || az === null) { return; }
      var r = (90 - Math.max(0, Math.min(90, el))) / 90 * 100, a = az * Math.PI / 180, x = r * Math.sin(a), y = -r * Math.cos(a);
      var sig = primaire(s.cnr), c = sig ? num(s.cnr[sig]) : null, col = SYS_VAR[s.sys] || "var(--ink2)";
      var titre = "<title>" + VB.esc(s.sat) + " · az " + VB.nb(az, 0, l) + "° · " + VB.nb(el, 0, l) + "°" + (c === null ? "" : " · C/N0 " + VB.nb(c, 0, l) + " dB-Hz") +
        (num(s.slips) ? " · " + VB.nb(num(s.slips), 0, l) + " " + (l === "en" ? "loss of lock" : "pertes") : "") + "</title>";
      if (c === null) { o.push(forme(s.sys, x, y, 4, ' stroke-width="1.2" style="fill:var(--p2);stroke:' + col + '"')); } else if (c < 35) {
        o.push(forme(s.sys, x, y, 4.6, ' stroke-width="1.8" style="fill:' + col + ';stroke:var(--warn)"'));
      } else { o.push(forme(s.sys, x, y, 4.6, ' stroke="none" stroke-width="0" style="fill:' + col + '"')); }
      o[o.length - 1] = o[o.length - 1].replace(/\/>$/, ">" + titre + "</" + (s.sys === "C" ? "rect" : s.sys === "E" || s.sys === "R" ? "path" : "circle") + ">");
      var fin = x > 70;
      o.push('<text x="' + (x + (fin ? -7.5 : 7.5)).toFixed(1) + '" y="' + (y + 2.6).toFixed(1) + '" text-anchor="' + (fin ? "end" : "start") + '" font-family="' + MONO +
        '" font-size="7" style="fill:' + (c === null ? "var(--mut)" : "var(--ink)") + '">' + VB.esc(s.sat) + "</text>");
    });
    o.push("</svg>");
    return o.join("");
  }
  function panneauCiel(t, d, l) {
    var b = d.liste.filter(function (x) { return x.mountpoint === d.mp; })[0];
    if (!d.mp || !b) { return carte("eye", t.ciel, "", sansChoix(t, d), "c5"); }
    var c = d.ciel, droite = VB.esc(b.identifier || "");
    if (!c || c.erreur) { return carte("eye", t.cielDe(VB.esc(d.mp)), droite, VB.vide("inconnu", t.cielVideT, c && c.erreur ? VB.esc(VB.refus({ message: c.erreur }, l)) : t.cielVideX), "c5"); }
    if (!c.at) { return carte("eye", t.cielDe(VB.esc(d.mp)), droite, VB.vide("vide", t.cielVideT, t.cielVideX), "c5"); }
    var sats = Array.isArray(c.sats) ? c.sats : [];
    var perte = sats.filter(function (s) { return num(s.slips) > 0; }), bas = perte.filter(function (s) { return num(s.el) !== null && num(s.el) < 30; });
    var sansPos = sats.filter(function (s) { return num(s.el) === null || num(s.az) === null; }).length;
    var txt = t.legende + (perte.length ? t.pertesSat(perte.length, bas.length) : "") + (sansPos ? t.sansPos(sansPos) : "");
    return carte("eye", t.cielDe(VB.esc(d.mp)), droite, '<div style="max-width:340px;margin:0 auto">' + cielSvg(t, sats, l) + "</div>" + note(txt), "c5");
  }

  // ---- courbes
  function horaire(ms, l, jours) {
    var dt = new Date(ms), n = new Date(Date.now());
    if (jours) { return dt.toLocaleDateString(l === "en" ? "en-GB" : "fr-FR", { day: "numeric", month: "short" }); }
    var hier = new Date(n.getFullYear(), n.getMonth(), n.getDate() - 1);
    return (dt.toDateString() === hier.toDateString() ? (l === "en" ? "yesterday " : "hier ") : "") + VB.hm(dt);
  }
  function trace(points, H, lo, hi) {
    var d = "", prec = null;
    points.forEach(function (p) {
      if (p.v === null) { prec = null; return; }
      var y = H - 10 - (Math.max(lo, Math.min(hi, p.v)) - lo) / (hi - lo) * (H - 20);
      d += (prec === null || p.x - prec > p.saut ? "M" : " L") + p.x.toFixed(1) + " " + y.toFixed(1);
      prec = p.x;
    });
    return d.replace(/^ /, "");
  }
  function courbe(series, H, lo, hi, ylab, aria, t0, t1, l) {
    var o = ['<svg role="img" aria-label="' + aria + '" viewBox="0 0 1000 ' + H + '" preserveAspectRatio="none" class="draw" style="width:100%;height:' + H + 'px;display:block">'];
    [0, 0.5, 1].forEach(function (f) { o.push('<path d="M0 ' + (10 + f * (H - 20)).toFixed(1) + 'H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'); });
    series.forEach(function (s) {
      var dd = trace(s.points, H, lo, hi);
      if (dd) { o.push('<path d="' + dd + '" fill="none" stroke-width="2.2" stroke-dasharray="' + s.tirets + '" vector-effect="non-scaling-stroke" style="stroke:' + s.coul + '"/>'); }
    });
    o.push("</svg>");
    var leg = series.map(function (s) {
      return '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke-width="2.5" stroke-dasharray="' +
        s.tirets + '" style="stroke:' + s.coul + '"/></svg>' + s.nom + "</span>";
    }).join("");
    var jours = t1 - t0 > 2 * 86400e3, labels = [0, 1, 2, 3, 4].map(function (k) { return horaire(t0 + (t1 - t0) * k / 4, l, jours); });
    return '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">' + leg + "</div>" +
      '<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:4px 0;min-width:22px;text-align:right">' +
      ylab.map(function (y) { return "<span>" + y + "</span>"; }).join("") + '</div><div style="flex:1;min-width:0">' + o.join("") + "</div></div>" +
      '<div class="' + (jours ? 'signal-jours' : '') + '" style="display:flex;justify-content:space-between;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:6px 0 0 30px">' +
      labels.map(function (x) { return "<span>" + x + "</span>"; }).join("") + "</div>";
  }
  function pointsDe(c, cle, t0, t1, f) {
    var b = Number(c.bucket_s) || 60;
    return (Array.isArray(c.series) ? c.series : []).map(function (p) {
      var tm = Date.parse(p.at), v = num(p[cle]);
      return { x: (tm - t0) / (t1 - t0) * 1000, v: v === null ? null : f ? f(v, b) : v, saut: 3 * b * 1000 / (t1 - t0) * 1000 };
    }).filter(function (p) { return p.x >= -1 && p.x <= 1001; });
  }
  function precisionMesures(t, c) {
    return c.series.some(function (p) { return p.summarized === true; }) ?
      '<div data-heures-resumees>' + note(t.heuresResumees) + "</div>" : "";
  }
  function panneauCourbes(t, d, l) {
    var h = t.heures[d.heures] || d.heures + " h", mp = VB.esc(d.mp || "—");
    var c = d.ciel, t1 = Date.now(), t0 = t1 - d.heures * 3600e3;
    if (!d.mp || !c || c.erreur || !Array.isArray(c.series) || !c.series.length) {
      return carte("flux", t.surH(mp, h), null, d.mp ? VB.vide("vide", t.courbesVideT, t.courbesVideX) : sansChoix(t, d), "c7");
    }
    var cn = pointsDe(c, "cnr_avg", t0, t1), pe = pointsDe(c, "slips", t0, t1, function (v, b) { return v / (b / 60) / 2; });
    return carte("flux", t.surH(mp, h), null, courbe([{ nom: t.cnrMoyen, points: cn, coul: "var(--G)", tirets: "" }, { nom: t.pertesDemi, points: pe, coul: "var(--warn)", tirets: "6 4" }],
      190, 0, 50, ["50", "25", "0"], t.courbesAria(mp, h), t0, t1, l) + precisionMesures(t, c), "c7");
  }

  // ---- flux du réseau
  function grand(n, t, l) {
    if (n >= 1e6) { var m = n / 1e6; return VB.nb(m, 1, l) + (m >= 2 ? t.millions : t.million); }
    return VB.nb(n, 0, l);
  }
  function debit(o, t, l) {
    if (o >= 1e6) { return VB.nb(o / 1e6, 1, l) + " " + t.unites[2]; }
    if (o >= 1e3) { return VB.nb(o / 1e3, 1, l) + " " + t.unites[1]; }
    return VB.nb(o, 0, l) + " " + t.unites[0];
  }
  function sansEph(liste) { return liste.filter(function (b) { return frais(b) && num(b.n_geo) > 0 && !b.eph_in_stream; }).length; }
  function panneauReseau(t, d, l) {
    var suivies = d.liste.filter(function (b) { return b.followed; }).length;
    var lignes = VB.kv(t.suivies, enDemo(d) ? "—" : t.sur(VB.nb(suivies, 0, l), VB.nb(d.liste.length, 0, l)));
    if (!staff(d.me)) {
      lignes += VB.kv(t.messagesSans, t.reserve, "var(--mut)") + VB.kv(t.salves, t.reserve, "var(--mut)") + VB.kv(t.debit, t.reserve, "var(--mut)");
    } else {
      var cp = d.compte, fl = d.flux;
      var debut = cp && cp.from ? VB.hm(new Date(cp.from)) : null;
      lignes += VB.kv(debut ? t.messages(debut) : t.messagesSans, !cp || cp.erreur ? "—" : cp.enabled === false ? t.collecteEteinte : grand(Number(cp.messages) || 0, t, l), cp && cp.enabled === false ? "var(--mut)" : null);
      var sk = fl && !fl.erreur ? fl.sky : null;
      lignes += VB.kv(t.salves, sk && num(sk.conform_pct) !== null ? VB.nb(num(sk.conform_pct), 1, l) + " %" : "—");
      lignes += VB.kv(t.debit, !enDemo(d) && fl && !fl.erreur && fl.total ? debit((Number(fl.total.rx_bytes) || 0) / ((Number(fl.minutes) || 60) * 60), t, l) : "—");
    }
    lignes += VB.kv(t.sansEph, enDemo(d) ? "—" : VB.nb(sansEph(d.liste), 0, l) + " · " + t.placees);
    return carte("cast", t.reseau, t.derniereHeure, lignes, "c12");
  }

  // ---- partie ajoutée
  function libRtcm(n, t) {
    if (n >= 1071 && n <= 1137) { return "MSM" + ((n - 1071) % 10 + 1) + " " + (MSM[Math.floor((n - 1071) / 10)] || ""); }
    return t.rtcmLib[n] || "";
  }
  function choix(t, d) {
    var opts = d.liste.map(function (b) { return [b.mountpoint, VB.esc(b.mountpoint + (b.identifier ? " — " + b.identifier : ""))]; });
    var per = PERIODES.map(function (p) { return [p, t.heures[p]]; });
    return '<section class="p c12 signal-choix">' + tete("sliders", t.choix, "") + '<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:var(--ink2)">' + t.choixX + "</p>" +
      '<div class="g">' + '<div class="c4">' + VB.champ("sg-base", t.baseAff, { options: opts.length ? opts : [["", "—"]], valeur: d.mp || "" }) + "</div>" +
      '<div class="c4">' + VB.champ("sg-h", t.periode, { options: per, valeur: d.heures }) + "</div>" +
      '<div class="c4">' + VB.champ("sg-q", t.chercher, { type: "search", valeur: st.q, aide: t.chercherAide }) + "</div></div>" +
      (d.mp ? '<p style="margin:12px 0 0"><a href="base.html#' + encodeURIComponent(d.mp) + '" style="color:var(--ink2)">' + t.fiche + " · " + VB.esc(d.mp) + "</a></p>" : "") + "</section>";
  }
  function sigqc(t, q, l) {
    if (!q || !q.epochs) { return note(t.sansSigqc); }
    var mp = q.mp_rms_sys_m ? Object.keys(q.mp_rms_sys_m).map(function (k) { return Number(q.mp_rms_sys_m[k]); }) : [];
    var pire = mp.length ? Math.max.apply(null, mp) : null;
    var etat = q.igs_ok === true ? VB.pill("ok", t.igsOk) : q.igs_ok === false ? VB.pill("err", t.igsKo) : VB.pill("mut", t.incomplet);
    return VB.kv(t.sigqc, etat) +
      VB.kv(t.multitrajet, pire === null ? "—" : VB.nb(pire, 2, l) + " m") +
      VB.kv(t.sauts, num(q.slips_per_1000) === null ? "—" : VB.nb(num(q.slips_per_1000), 2, l) + " ‰ (" + VB.nb(num(q.slips) || 0, 0, l) + " / " + VB.nb(num(q.phases) || 0, 0, l) + ")") +
      VB.kv(t.completude, num(q.completeness) === null ? "—" : VB.nb(num(q.completeness) * 100, 1, l) + " % (" + VB.nb(num(q.observed) || 0, 0, l) + " / " + VB.nb(num(q.expected) || 0, 0, l) + ")");
  }
  // Comparaison de la seule base sélectionnée. Aucune commande envoyée au caster.
  var SYST = { G: "GPS", R: "GLONASS", E: "Galileo", C: "BeiDou", J: "QZSS", S: "SBAS", I: "NavIC" };
  function tendance(d, l) {
    var en = l === "en", q = d.qualite;
    var titre = en ? "Last 12 minutes" : "12 dernières minutes";
    var incomplet = en ? "Insufficient or old readings" : "Mesures incomplètes ou anciennes";
    function ligne(s) { return VB.kv(titre, VB.esc(s)); }
    if (!q || q.mountpoint !== d.mp || !Array.isArray(q.points) || q.points.length !== 12) { return ligne(incomplet); }
    var avant = q.points.slice(0, 9), fin = q.points.slice(9), dernier = 0, maintenant = Date.now();
    function positif(n) { return Number.isFinite(n) && n >= 0; }
    for (var i = 0; i < 12; i++) {
      var m = q.points[i], at = Date.parse(m.at);
      if (m.window_s !== 60 || !Number.isFinite(at) || at > maintenant ||
          (i && Math.floor(at / 60000) !== Math.floor(dernier / 60000) + 1)) { return ligne(incomplet); }
      dernier = at;
    }
    if (maintenant - dernier > 120000) { return ligne(incomplet); }
    var avis = [], profils = q.points.map(function (f) {
      var b = f.bands, noms = [];
      if (!b || typeof b !== "object" || Array.isArray(b)) { return null; }
      for (var k of Object.keys(b)) {
        if (!k || !Array.isArray(b[k]) || !b[k].length || !b[k].every(function (x) { return typeof x === "string" && x; })) { return null; }
        b[k].forEach(function (x) { noms.push((SYST[k] || k) + " " + x); });
      }
      return noms.length ? new Set(noms) : null;
    });
    var bandes = profils.every(Boolean);
    if (bandes) {
      var perdues = Array.from(profils[0]).filter(function (b) {
        return profils.slice(0, 9).every(function (p) { return p.has(b); }) &&
               profils.slice(9).every(function (p) { return !p.has(b); });
      });
      if (perdues.length) { avis.push((en ? "No longer received: " : "Plus reçu : ") + perdues.sort().join(", ")); }
    }
    var ref = avant.map(function (f) { return f.epochs; });
    var cadence = ref.every(function (n) { return Number.isInteger(n) && n > 0; }) &&
      fin.every(function (f) { return Number.isInteger(f.epochs) && f.epochs >= 0; });
    if (cadence) {
      var mediane = ref.sort(function (a, b) { return a - b; })[4];
      if (fin.every(function (f) { return f.epochs < mediane / 2; })) { avis.push(en ? "Far fewer measurements" : "Beaucoup moins de mesures"); }
    }
    var position = fin.every(function (f) { return positif(f.pos_dev_m); });
    if (position && fin.every(function (f) { return f.pos_dev_m > 0.05; })) { avis.push(en ? "Check the announced position" : "Position annoncée à vérifier"); }
    var crc = fin.every(function (f) { return Number.isInteger(f.crc_errors) && f.crc_errors >= 0; });
    if (crc && fin.every(function (f) { return f.crc_errors > 0; })) { avis.push(en ? "Damaged messages every minute" : "Messages abîmés à chaque minute"); }
    if (!position || !cadence || !bandes || !crc) { avis.push(incomplet); }
    return ligne(avis.join(" · ") || (en ? "Nothing to report" : "Rien à signaler"));
  }

  function detail(t, d, l) {
    var b = d.liste.filter(function (x) { return x.mountpoint === d.mp; })[0];
    if (!b) { return ""; }
    var c = d.ciel && !d.ciel.erreur ? d.ciel : null, su = c && c.suite ? c.suite : null;
    var x = VB.kv(t.origine, VB.esc(b.origin || "—")) +
      VB.kv(t.suivi, b.followed ? t.suivie : b.state === "quarantine" ? t.verdicts.quar : t.nonSuivie) +
      VB.kv(t.analyse, b.at ? VB.quand(b.at, l, true) : t.jamais) +
      VB.kv(t.places, num(b.n_sats) === null ? "—" : VB.nb(num(b.n_geo) || 0, 0, l) + " / " + VB.nb(num(b.n_sats), 0, l)) +
      VB.kv(t.eph, !b.at ? "—" : b.eph_in_stream ? t.ephFlux : num(b.n_geo) ? t.ephAutre : "—") +
      VB.kv(t.suite, b.pattern ? VB.esc(b.pattern) : "—") +
      VB.kv(t.cadence, cadence(b, t, l)) + tendance(d, l);
    if (su && su.bursts) {
      x += VB.kv(t.salves, t.dessalves(VB.nb(Math.round(Number(su.pattern_share) * 100), 0, l), VB.nb(Number(su.bursts), 0, l)));
      var ty = Object.keys(su.types || {}).sort(function (a, z) { return Number(a) - Number(z); });
      x += '<div style="margin-top:12px">' + VB.tableau(t.types, ty.map(function (k) {
        var s = su.types[k] || {}, iv = num(s.interval_s);
        return '<tr><td class="m">' + VB.esc(k) + "</td><td>" + libRtcm(Number(k), t) + '</td><td class="m">' + VB.nb(num(s.n) || 0, 0, l) + '</td><td class="m">' +
          (iv === null ? "—" : VB.nb(iv, iv < 2 ? 2 : 0, l) + " s") + "</td></tr>";
      }), 420) + "</div>";
    } else if (c && c.at) { x += note(t.sansSuite); }
    if (c && c.at) { x += '<div style="margin-top:12px">' + sigqc(t, su && su.sigqc, l) + "</div>"; }
    return '<section class="p c6">' + tete("list", t.detail(VB.esc(d.mp)), VB.esc(b.identifier || "")) + x + "</section>";
  }
  function cnrElevation(t, d, l) {
    var c = d.ciel && !d.ciel.erreur ? d.ciel : null;
    if (!c || !c.at) { return ""; }
    var W = 360, H = 150, m = { l: 34, r: 8, t: 8, b: 20 }, pw = W - m.l - m.r, ph = H - m.t - m.b;
    var X = function (e) { return m.l + e / 90 * pw; }, Y = function (v) { return m.t + ph - (Math.max(20, Math.min(55, v)) - 20) / 35 * ph; };
    var pts = (c.sats || []).map(function (s) {
      var sig = primaire(s.cnr), el = num(s.el), v = sig ? num(s.cnr[sig]) : null;
      return el === null || v === null ? null : { s: s, el: el, v: v, sig: sig };
    }).filter(Boolean);
    var corps;
    if (!pts.length) { corps = note(t.sansCnrEl); } else {
      corps = '<svg role="img" aria-label="' + t.cnrElAria + '" viewBox="0 0 ' + W + " " + H + '" style="width:100%;max-width:420px;display:block">' +
        [20, 30, 40, 50].map(function (v) {
          return '<path d="M' + m.l + " " + Y(v).toFixed(1) + "H" + (W - m.r) + '" style="stroke:var(--line)"/><text x="' + (m.l - 4) + '" y="' + (Y(v) + 3).toFixed(1) + '" text-anchor="end" font-family="' + MONO + '" font-size="9" style="fill:var(--mut)">' + v + "</text>";
        }).join("") +
        [0, 30, 60, 90].map(function (e) { return '<text x="' + X(e).toFixed(1) + '" y="' + (H - 4) + '" text-anchor="middle" font-family="' + MONO + '" font-size="9" style="fill:var(--mut)">' + e + "°</text>"; }).join("") +
        pts.map(function (p) {
          return '<circle cx="' + X(p.el).toFixed(1) + '" cy="' + Y(p.v).toFixed(1) + '" r="3.5" style="fill:' + (SYS_VAR[p.s.sys] || "var(--ink2)") + '"><title>' + VB.esc(p.s.sat) + " " + VB.esc(p.sig) + " : " +
            VB.nb(p.v, 0, l) + " dB-Hz · " + VB.nb(p.el, 0, l) + "°</title></circle>";
        }).join("") + "</svg>";
    }
    var h = t.heures[d.heures] || d.heures + " h", t1 = Date.now(), t0 = t1 - d.heures * 3600e3;
    var ns = Array.isArray(c.series) && c.series.length ? courbe([{ nom: t.nsat, points: pointsDe(c, "n_sats", t0, t1), coul: "var(--E)", tirets: "" }], 120, 0, 60, ["60", "30", "0"],
      t.nsatAria(VB.esc(d.mp), h), t0, t1, l) : "";
    return '<section class="p c6">' + tete("eye", t.cnrEl, t.cnrElX) + corps + (ns ? '<div style="margin-top:18px">' + tete("flux", t.nsat, h) + ns + precisionMesures(t, c) + "</div>" : "") + "</section>";
  }
  function resume(t, d, l) {
    var f = d.liste.filter(frais), geo = f.filter(function (b) { return num(b.n_geo) > 0; });
    var cad = f.map(function (b) { return num(b.cadence_s); }).filter(function (v) { return v !== null; }).sort(function (a, b) { return a - b; });
    var milieu = Math.floor(cad.length / 2), mediane = "—";
    if (cad.length) {
      var secondes = cad.length % 2 ? cad[milieu] : (cad[milieu - 1] + cad[milieu]) / 2;
      mediane = VB.nb(secondes, 2, l) + " s · " + t.basesN(cad.length, VB.nb(cad.length, 0, l));
    }
    var demo = enDemo(d), non = d.liste.filter(function (b) { return !b.followed; }).length;
    return '<section class="p c12">' + tete("check", t.resume, "") +
      VB.kv(t.recentes, demo ? "—" : VB.nb(f.length, 0, l)) + VB.kv(t.cielDispo, demo ? "—" : VB.nb(geo.length, 0, l)) +
      VB.kv(t.ephAutres, demo ? "—" : VB.nb(sansEph(d.liste), 0, l) + " · " + t.sansEphFlux) +
      VB.kv(t.cadMed, mediane) +
      VB.kv(t.aRegarder, demo ? "—" : VB.nb(d.liste.filter(aRegarder).length, 0, l)) +
      (non ? note(t.nonSuivies(VB.nb(non, 0, l), operateur(d.me))) : "") + "</section>";
  }
  // Authentification Galileo (OSNMA) : état lu par la Station dans le récepteur, rendu par le hub
  // (GET /api/v1/osnma). Un propriétaire ne voit que ses bases ; rien ne s'écrit d'ici.
  function osnma(t, d, l) {
    var r = d.osnma;
    var entete = '<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:var(--ink2)">' + t.osnX + "</p>";
    if (!r || r.erreur) { return '<section class="p c12">' + tete("eye", t.osnT, "") + VB.msg("err", VB.esc(t.osnErr + (r && r.erreur ? r.erreur : "—"))) + "</section>"; }
    var it = Array.isArray(r.items) ? r.items : [];
    if (!it.length) { return '<section class="p c12">' + tete("eye", t.osnT, "") + entete + VB.vide("vide", t.osnT, t.osnVide) + "</section>"; }
    var sats = function (v) { return Array.isArray(v) ? (v.length ? v.map(VB.esc).join(" ") : "—") : "—"; };
    var lignes = it.map(function (x) {
      var o = x.osnma || {}, al = o.alert || {}, ouvert = al.active === true;
      var etat = x.stale ? "perime" : o.state;
      var genre = x.stale ? "mut" : ouvert ? (al.reason === "usurpation" ? "err" : "warn") : o.state === "en_service" ? "ok" : "mut";
      var texte = t.osnEtat[etat] || t.osnEtat.inconnu;
      var detail = ouvert && !x.stale ? '<div style="font-size:12.5px;color:var(--mut);margin-top:3px">' + VB.esc(t.osnAlerte[al.reason] || "") + "</div>" : "";
      // Proposition à une personne (jamais automatique) : la mise en pause de la base se décide et se confirme sur sa fiche.
      if (ouvert && !x.stale && operateur(d.me) && (al.reason === "usurpation" || al.reason === "echec")) {
        detail += '<div style="font-size:12.5px;margin-top:6px">' + VB.esc(t.osnEcarter) + ' · <a href="base.html#' + encodeURIComponent(x.mountpoint) + '" style="color:var(--ink2)">' + VB.esc(t.osnEcarterLien) + "</a></div>";
      }
      return '<tr><td class="m">' + VB.esc(x.mountpoint) + "</td><td>" + VB.pill(genre, VB.esc(texte)) + detail + '</td><td class="m">' + sats(o.authenticated_sats) +
        '</td><td class="m">' + sats(o.spoofed_sats) + '</td><td class="m">' + (typeof o.time_delta_s === "number" ? VB.nb(o.time_delta_s * 1000, 1, l) + " ms" : "—") +
        '</td><td class="m">' + VB.esc(t.osnAge(Number(x.age_s) || 0)) + "</td></tr>";
    });
    var bilan = r.counts ? '<p style="margin:12px 0 0;font-size:13px;color:var(--mut)">' + VB.esc(t.osnBilan(r.counts)) + "</p>" : "";
    return '<section class="p c12">' + tete("eye", t.osnT, "") + entete + VB.tableau(t.osnTetes, lignes, 720) + bilan + "</section>";
  }
  function rtcm(t, d, l) {
    if (!staff(d.me)) { return ""; }
    var r = d.rtcm;
    if (!r || r.erreur || !Number.isSafeInteger(r.bases) || r.bases < 0) { return '<section class="p c12">' + tete("cast", t.rtcm, "") + VB.msg("err", VB.esc(t.rtcmErr + (r && r.erreur ? r.erreur : "—"))) + "</section>"; }
    var n = r.bases;
    if (!n) { return '<section class="p c12">' + tete("cast", t.rtcm, "") + VB.vide("vide", t.rtcm, t.rtcmVide) + "</section>"; }
    var spb = r.sats_per_base || {}, cbe = r.cnr_by_elevation || {}, bins = r.elevation_bins || [];
    var ordre = ["G", "R", "E", "C", "J", "S", "I"];
    var sysAvec = function (o) { return ordre.filter(function (k) { return o[k]; }); };
    var x = '<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:var(--ink2)">' + t.rtcmX(VB.nb(n, 0, l), n > 1) + "</p>";
    x += VB.tableau(t.spb, sysAvec(spb).map(function (k) {
      var s = spb[k];
      return "<tr><td>" + t.sys[k] + '</td><td class="m">' + VB.nb(num(s.bases) || 0, 0, l) + '</td><td class="m">' + VB.nb(num(s.min) || 0, 0, l) + '</td><td class="m">' + VB.nb(num(s.median) || 0, 0, l) +
        '</td><td class="m">' + VB.nb(num(s.mean) || 0, 1, l) + '</td><td class="m">' + VB.nb(num(s.max) || 0, 0, l) + "</td></tr>";
    }), 520);
    var sc = sysAvec(cbe);
    if (sc.length) {
      x += '<div style="margin-top:14px">' + VB.tableau([t.cnrElTab].concat(sc.map(function (k) { return t.sys[k]; })), bins.map(function (bn, i) {
        return '<tr><td class="m">' + VB.esc(bn) + "</td>" + sc.map(function (k) { var v = num((cbe[k] || [])[i]); return '<td class="m">' + (v === null ? "—" : VB.nb(v, 1, l)) + "</td>"; }).join("") + "</tr>";
      }), 420) + "</div>";
    }
    x += VB.kv(t.pertes1000, num(r.slips_per_1000_cells) === null ? "—" : VB.nb(num(r.slips_per_1000_cells), 1, l));
    x += '<div style="margin-top:14px">' + VB.tableau(t.suites, (r.patterns || []).map(function (p) {
      return '<tr><td class="m">' + VB.esc(p.pattern) + '</td><td class="m">' + VB.nb(num(p.bases) || 0, 0, l) + "</td></tr>";
    }), 420) + "</div>";
    var cad = Object.keys(r.cadence || {});
    x += VB.kv(t.cadences, cad.length ? cad.map(function (k) { return VB.esc(k) + " : " + VB.nb(Number(r.cadence[k]) || 0, 0, l); }).join(" · ") : "—");
    var ty = Object.keys(r.types || {}).sort(function (a, z) { return Number(a) - Number(z); });
    x += '<div style="margin-top:14px">' + VB.tableau(t.typesNet, ty.map(function (k) {
      var compte = r.types[k];
      var connu = Number.isSafeInteger(compte) && compte >= 0 && compte <= n;
      var part = "—";
      if (connu) {
        var pct = 100 * (compte / n);
        if (compte > 0 && pct < 0.1) { part = "< " + VB.nb(0.1, 1, l) + " %"; }
        else if (compte < n && pct > 99.9) { part = "> " + VB.nb(99.9, 1, l) + " %"; }
        else { part = VB.nb(pct, compte === 0 || compte === n ? 0 : 1, l) + " %"; }
      }
      return '<tr><th scope="row" class="m">' + VB.esc(k) + "</th><td>" + libRtcm(Number(k), t) + '</td><td class="m">' + (connu ? VB.nb(compte, 0, l) : "—") +
        '</td><td class="m">' + VB.esc(part) + "</td></tr>";
    }), 420) + "</div>";
    var sg = Object.keys(r.signals || {}).sort();
    x += VB.kv(t.signaux, sg.length ? sg.map(function (k) { return VB.esc(k) + " (" + VB.nb(Number(r.signals[k]) || 0, 0, l) + ")"; }).join(", ") : "—");
    return '<section class="p c12"><details class="base-pli"><summary><h2>' + t.rtcm + "</h2></summary>" + x + "</details></section>";
  }

  function contenu(l, d) {
    var t = T[l];
    VB.reg();
    var tetePage = VB.ph(t.titre, t.phrase, operateur(d.me) ? VB.on(function () { suivre(); }) + VB.btn(t.suivre, "plus") : "");
    return tetePage + puces(t, d.liste, enDemo(d)) + choix(t, d) + '<div class="g">' + liste(t, d, l) + panneauCiel(t, d, l) + panneauCourbes(t, d, l) + panneauReseau(t, d, l) + "</div>" +
      "<!-- vigie:ajouts -->" + '<div class="g">' + detail(t, d, l) + cnrElevation(t, d, l) + resume(t, d, l) + osnma(t, d, l) + rtcm(t, d, l) + "</div>";
  }

  function choisir(mp) {
    st.choisie = mp;
    try { history.replaceState(null, "", "#" + encodeURIComponent(mp)); } catch (e) { /* adresse inchangée */ }
    if (CTX.outils) { CTX.outils.rafraichir(); }
  }
  function suivre() {
    var t = T[lg()], d = CTX.d;
    var libres = d.liste.filter(function (b) { return !b.followed && b.state !== "quarantine"; });
    var corps = '<p style="margin:0 0 12px">' + t.suivreX + "</p>" + (libres.length ? VB.champ("sg-suivre", t.suivreChamp, { options: libres.map(function (b) {
      return [b.mountpoint, VB.esc(b.mountpoint + (b.identifier ? " — " + b.identifier : ""))];
    }) }) : VB.msg("mut", t.aucuneASuivre)) + '<div id="sg-err"></div>';
    var dlg = VB.dialogue(CTX.main, t.suivre, corps, VB.btn(t.annuler, "", false, " data-annuler") + (libres.length ? VB.btn(t.suivreBtn, "check", true, " data-ok") : ""));
    dlg.querySelector("[data-annuler]").addEventListener("click", VB.fermerDialogue);
    var ok = dlg.querySelector("[data-ok]");
    if (!ok) { return; }
    ok.addEventListener("click", function () {
      var mp = dlg.querySelector("#sg-suivre").value;
      ok.disabled = true;
      CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp), { methode: "PATCH", corps: { qc_enabled: true } }).then(function () {
        VB.fermerDialogue();
        VB.annonce("ok", t.suivreOk(mp));
        st.filtre = "all";
        choisir(mp);
      }, function (e) {
        ok.disabled = false;
        dlg.querySelector("#sg-err").innerHTML = VB.msg("err", VB.esc(VB.refus(e, lg())));
      });
    });
  }

  // Une lecture groupée par page, sans relire le ciel ni les statistiques.
  var tour = 0, prochain;
  function reception(main, d, outils) {
    clearTimeout(prochain);
    var numero = ++tour;
    if (!operateur(d.me) || Vigie.demo() || !window.VigieContinuite) { return; }
    function visible() { return numero === tour && main.isConnected && CTX.d === d; }
    async function lireTrajets() {
      if (!visible()) { return; }
      if (!document.hidden) {
        var debut = Date.now(), rep = await outils.api("/api/v1/bases-live?continuity=true")
          .catch(function () { return null; });
        if (!visible()) { return; }
        var codes = window.VigieContinuite.reseau(rep, Math.max(0, Date.now() - debut)), change = false;
        d.liste.forEach(function (b) {
          var code = codes.get(b.mountpoint) || (b.continuite && (!rep || !rep.items) ? "inconnu" : null);
          if (code && rep && rep.caster_up === false && code === "ok") { code = "inconnu"; }
          if (b.continuite !== code) { b.continuite = code; change = true; }
        });
        d.derniereLecture = Date.now();
        if (change) {
          var actif = document.activeElement, id = actif && actif.id;
          var lien = actif && actif.hasAttribute("data-trajet-base") && actif.href;
          var position = id === "sg-q" ? actif.selectionStart : null;
          rendre();
          var cible = id && main.querySelector("#" + CSS.escape(id));
          if (lien) {
            cible = Array.from(main.querySelectorAll("[data-trajet-base]")).find(function (x) { return x.href === lien; });
          }
          if (cible) {
            cible.focus({ preventScroll: true });
            if (position !== null) { cible.setSelectionRange(position, position); }
          }
        }
      }
      if (visible()) { prochain = setTimeout(lireTrajets, 10000); }
    }
    prochain = setTimeout(lireTrajets, Math.max(0, (d.derniereLecture || 0) + 10000 - Date.now()));
  }

  function brancher(main, d, outils) {
    if (!suivi) { suivi = true; VB.suivreLargeur(outils.rendre); }
    CTX.main = main; CTX.d = d; CTX.outils = outils;
    VB.brancherReg(main);
    reception(main, d, outils);
    var lignes = main.querySelectorAll(".signal-liste tbody tr");
    lignes.forEach(function (tr, i) {
      tr.addEventListener("click", function (ev) { if (!ev.target.closest("a") && CTX.lignes[i]) { choisir(CTX.lignes[i]); } });
    });
    var base = main.querySelector("#sg-base");
    if (base) { base.addEventListener("change", function () { if (base.value) { choisir(base.value); } }); }
    var per = main.querySelector("#sg-h");
    if (per) { per.addEventListener("change", function () { st.heures = Number(per.value) || 24; outils.rafraichir(); }); }
    var q = main.querySelector("#sg-q");
    if (q) {
      q.addEventListener("input", function () {
        st.q = q.value;
        var pos = q.selectionStart;
        rendre();
        var n = document.querySelector("[data-lang]:not([hidden]) #sg-q");
        if (n) { n.focus(); n.setSelectionRange(pos, pos); }
      });
    }
  }

  Vigie.page({
    onglet: "bases.html", sous: "signal.html", titre: { fr: "Signal des bases", en: "Base signal" }, intervalle: 60000,
    charger: charger, contenu: contenu, brancher: brancher
  });
})();
