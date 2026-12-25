// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Statistiques ». Graphiques en
// SVG faits ici, remplis avec les données du hub :
//   GET /api/v1/stats/availability (disponibilité du réseau et par pays, collecte « disponibilite »),
//   GET /api/v1/stats/rovers/distinct (rovers différents, collecte « rovers_distincts » ; heures de
//       corrections servies), GET /api/v1/stats/network (données sorties, trafic par heure, points
//       de montage les plus servis),
//   GET /api/v1/stats/network/peaks (rovers au plus fort de chaque jour) ou
//       /stats/network/concurrent (24 heures : au plus fort de chaque heure),
//   GET /api/v1/stats/rtcm/counts (messages RTCM, part du débit, collecte « rtcm »),
//   GET /api/v1/stats/export.csv (export CSV quotidien ; au-delà de 90 jours, que /stats/network ne
//       couvre pas, trafic par jour et points de montage lus dans ce fichier),
//   GET /api/v1/stats/retention (durée gardée des statistiques ; PUT par l'administrateur, propre
//       au hub C), GET /api/v1/alert-deliveries/settings (durée gardée de l'historique des envois
//       d'alerte, « Prévenu par » de la page « Alertes » ; PUT par l'administrateur, propre au hub C),
//       GET /api/v1/me (rôle).
// Sous les panneaux de base, les fonctions ajoutées à la page Statistiques
// (écart voulu, décision du propriétaire du 16/12/2026) : trafic par heure, points de
// montage les plus servis, sessions et répartition des rovers (GET /api/v1/rovers/stats, lu en deux
// temps : ?part=summary puis ?part=heatmap, propres au hub C, la carte de chaleur coûtant presque tout :
// histogrammes de distance et d'heure, grille de densité en mailles de 0,1° vues par au moins
// 3 sessions, déjà agrégée par le hub ; bases en repère d'après GET /api/v1/rovers/map, dont les
// rovers ne sont jamais lus), ligne VBS (GET /api/v1/vbs/stats).
// États sans donnée comme stats-etats-vides.html. Périodes : jamais plus que la durée gardée
// (182 jours au plus, « 6 mois » : décision du propriétaire du 16/12/2026, « 182 jours oui max
// réglable »), au lieu des « 12 mois ».
/* global Vigie, VA */
(function () {
  "use strict";
  // jours : période choisie (null : 30 jours, ou la plus longue si le hub garde moins) ; saisie :
  // champ du réglage, gardé d'un rendu à l'autre ; msg : [genre, texte] après un enregistrement.
  var st = { jours: null, saisie: null, saisieEnvois: null, msg: null, msgEnvois: null, pageTrafic: 0, lecture: 0 };
  var LIGNES_PAGE = 100; // tableau du trafic heure par heure, par pages
  var MAX_HUB = 182, HEURES_RESEAU = 24 * 90; // /stats/network s'arrête à 90 jours (hub Rust)
  var MAILLES_MAX = 1200, LIGNES_MAX = 200; // grille de densité d’un grand réseau (voir densite)
  // Périodes proposées, bornées par la durée gardée : [heures, jours, libellé fr, libellé en].
  function periodes(garde) {
    var l = [[24, 1, "24 heures", "24 hours"], [168, 7, "7 jours", "7 days"], [720, 30, "30 jours", "30 days"]].filter(function (p) { return p[1] <= garde; });
    if (!l.length || l[l.length - 1][1] < garde) {
      l.push([garde * 24, garde, garde === MAX_HUB ? "6 mois" : garde + " jours", garde === MAX_HUB ? "6 months" : garde + " days"]);
    }
    return l;
  }
  function gardeDe(d) {
    var r = d && d.garde;
    return !VA.enErreur(r) && typeof r.days === "number" && r.days >= 1 ? Math.min(r.days, MAX_HUB) : MAX_HUB;
  }
  function periode(d) {
    var l = periodes(gardeDe(d)), choisie = null;
    l.forEach(function (p) { if (p[1] === st.jours) { choisie = p; } });
    if (!choisie) { l.forEach(function (p) { if (p[1] === 30) { choisie = p; } }); }
    return choisie || l[l.length - 1];
  }

  var T = {
    fr: {
      titre: "Statistiques", intro: "Trafic, disponibilité, rovers et flux du réseau, sur la période choisie.", exporter: "Exporter en CSV",
      dispo: "Disponibilité du réseau", rovers: "Rovers différents", heures: "Heures de corrections servies", sorties: "Données sorties",
      carteRovers: "Rovers", picJour: "pic de chaque jour", picHeure: "pic de chaque heure",
      maximum: "sur une minute", heuresMesurees: "heures avec relevé", joursMesures: "jours avec relevé",
      lacune: "La courbe s’interrompt en l’absence de relevé.", absent: "Sans relevé", detailPics: "Voir les pics et leurs horaires",
      fenetre: "Chaque ligne couvre 60 minutes à partir de l’heure de début.", incomplet: "La journée en cours est incomplète.",
      debutUtc: "Début UTC", jourUtc: "Jour UTC", pic: "Pic", heureUtc: "Heure UTC",
      calculPic: "Le Hub additionne les maxima par point de montage sur une même minute. Le tableau donne la première minute du pic.",
      ariaJour: function (p) { return "Rovers au plus fort de chaque jour sur " + p; }, ariaHeure: function (p) { return "Rovers au plus fort de chaque heure sur " + p; },
      pays: "Disponibilité par pays", sansPays: "Pays non renseigné", rtcm: "Messages RTCM du réseau", part: "part du débit",
      position: "Position et antenne", ephem: "Éphémérides", message: "Message",
      videT: "Rien encore enregistré",
      videRovers: "Aucun relevé de rovers sur cette période.",
      videPays: "La disponibilité de chaque pays apparaîtra ici après le premier jour complet.",
      videRtcm: "Les messages envoyés par les bases apparaîtront ici dès que la première base suivie sera reliée au hub.",
      eteintT: function (n) { return "Désactivé : " + n; }, eteint: "Rien n’est enregistré tant que ce réglage est coupé.", activer: "Activer dans Système › Données",
      inconnuT: "Donnée inconnue", reessayer: "Réessayer", inconnuCourt: "donnée inconnue", reserveCourt: "réservé aux opérateurs", pasEncore: "rien encore mesuré",
      inconnuRovers: "L’historique du caster n’a pas pu être relu. La valeur n’est pas zéro : elle n’est pas connue.",
      inconnuPics: "Des données sont sorties sur cette période, mais le hub n’a aucun relevé de rovers. La valeur n’est pas zéro : elle n’est pas connue.",
      inconnuPays: "La disponibilité des pays n’a pas pu être lue. La valeur n’est pas zéro : elle n’est pas connue.",
      inconnuRtcm: "Le comptage des messages n’a pas pu être lu. La valeur n’est pas zéro : elle n’est pas connue.",
      collectes: { disponibilite: "historiques de disponibilité", rtcm: "comptage des messages RTCM", rovers_distincts: "rovers différents" },
      trafic: "Trafic", parHeure: "par heure", parTranche: function (n) { return "par tranche de " + n + " h"; }, parJour: "par jour",
      parJours: function (n) { return "par tranche de " + n + " jours"; }, envoye: "Envoyé aux clients", recu: "Reçu des sources",
      ariaTrafic: function (p) { return "Trafic envoyé et reçu sur " + p; }, chaleurT: "Carte de densité en cours de lecture", chaleurAttente: "Le hub calcule la densité des positions ; elle s’affichera ici dans un instant.",
      inconnuChaleur: "La densité des positions n’a pas pu être lue. La valeur n’est pas zéro : elle n’est pas connue.",
      voirDonnees: "Voir les données", plusRecentes: "Plus récentes", plusAnciennes: "Plus anciennes",
      lignesDe: function (a, b, n) { return "Lignes " + a + " à " + b + " sur " + n; },
      colHeure: "Heure", colJour: "Jour", colEnvoye: "Envoyé", colRecu: "Reçu", colSessions: "Sessions", colIps: "Adresses IP distinctes",
      heuresTrafic: "Heures UTC. Les barres cumulent les volumes relevés. Un tiret indique une valeur absente. La première et la dernière heure peuvent être partielles.",
      videTrafic: "Aucun volume enregistré sur la période.",
      inconnuTrafic: "Le trafic n’a pas pu être lu. La valeur n’est pas zéro : elle n’est pas connue.",
      top: "Points de montage les plus servis", colRang: "#", colPm: "Point de montage", colPart: "Part", colClients: "Clients simultanés au plus",
      videTop: "Aucun trafic sur la période.",
      sessionsR: "Sessions des rovers", sessionsMeta: "d’après leurs GGA", nSessions: "Sessions", ips: "Adresses IP distinctes",
      heuresCo: "Heures de connexion", fixe: "Temps en RTK fixe", ttff: "Premier fix RTK, médiane", qualite: "Temps par qualité de position",
      qual: { fix: "RTK fixe", float: "RTK flottant", dgnss: "DGNSS", single: "Autonome" }, signalements: "Signalements sur la période",
      videRoversS: "Aucune session de rover sur la période.",
      inconnuRoversS: "Les statistiques des rovers n’ont pas pu être lues. La valeur n’est pas zéro : elle n’est pas connue.",
      usage: "Sessions par usage", logiciel: "Sessions par logiciel", sansLogiciel: "Aucun logiciel identifié.",
      session: function (n, lg) { return VA.nb(n, lg) + " session" + (n > 1 ? "s" : ""); },
      classes: { inconnu: "Non évalué", statique: "Statique (levé, piquetage)", pieton: "À pied", agricole: "Engin agricole", vehicule: "Véhicule",
        drone: "Drone", position_fixe: "Position déclarée fixe", mobile: "Mobile, usage indéterminé" },
      drapeaux: { gga_absente: "GGA absente", gga_invalides: "GGA invalides", gga_trop_frequente: "GGA trop fréquente", saut_position: "saut de position",
        hors_couverture: "hors couverture", position_fixe: "position fixe", sessions_multiples: "sessions multiples", reconnexions: "reconnexions en boucle" },
      parBase: "Par base servie", colBase: "Base", colHeures: "Heures", colFixe: "RTK fixe", colTtff: "Premier fix, médiane", colDist: "Distance médiane",
      colPertes: "Pertes du fix", videBase: "Aucune base servie sur la période.",
      distance: "Distance à la base servie", distanceMeta: "sessions par tranche, en km", ariaDistance: "Sessions par distance à la base servie",
      heureDebut: "Sessions par heure de début", heureMeta: "heure UTC", ariaHeureDebut: "Sessions par heure de début, en temps universel",
      reperesIndisponibles: "Les positions des bases sont indisponibles. La carte montre uniquement la densité des rovers.",
      densite: "Densité des positions", densiteMeta: "mailles de 0,1° vues par au moins 3 sessions",
      ariaDensite: function (n, b) { return "Densité des positions des rovers : " + n + " mailles de 0,1°, " + b + " bases en repère"; },
      legDensite: "Teinte plus foncée : plus de sessions ; cercle : base.", voirMailles: "Voir les mailles",
      regroupe: function (p) { return "Grand réseau : mailles regroupées par " + p + "° pour rester lisibles."; },
      premieres: function (a, b) { return "Les " + a + " mailles les plus vues, sur " + b + "."; },
      basesTrop: function (n) { return n + " bases : trop nombreuses pour servir de repère, elles ne sont pas dessinées."; }, colLat: "Latitude", colLon: "Longitude",
      videDensite: "Aucune maille n’a été vue par au moins 3 sessions sur la période : rien à montrer sans risquer de désigner une personne.",
      vbs: function (v, lg) {
        return Number(v.sessions) ? "VBS : " + VA.nb(Number(v.sessions), lg) + " session" + (v.sessions > 1 ? "s" : "") + " sur le point de montage " + VA.esc(v.mountpoint || "VBS") +
          ", dont " + VA.nb(Number(v.sessions_served) || 0, lg) + " servie" + (v.sessions_served > 1 ? "s" : "") + " par vbsd (" + VA.nb(Number(v.hours_vbs) || 0, lg, 1) +
          " h servies sur " + VA.nb(Number(v.hours) || 0, lg, 1) + " h)." : "VBS : aucune session sur le point de montage " + VA.esc(v.mountpoint || "VBS") + " sur la période.";
      },
      vbsDetail: "Détail dans l’onglet VBS",
      garde: "Durées gardées", gardeMeta: "administrateur", gardeStats: "Statistiques", gardeEnvois: "Historique des envois d’alerte",
      gardeTexte: function (j, origine, env) {
        return "Le hub garde ses relevés (trafic, sessions, contrôle qualité) " + j + " jours, puis la purge horaire efface ce qui dépasse. " +
          (origine === "reglage" ? "Durée réglée ici." : "Durée du démarrage du hub (RETENTION_DAYS = " + env + ").");
      },
      gardePlafond: function (p) { return "Le plafond de conservation (Système › Données) la limite à " + p + " jours."; },
      gardeChamp: "Durée gardée (jours)", gardeAide: "De 7 à 182 jours (6 mois au plus). La réduire efface ce qui dépasse à la purge suivante, dans l’heure.",
      enregistrer: "Enregistrer", gardeBorne: "La durée gardée va de 7 à 182 jours (6 mois au plus) : rien n’a été changé.",
      gardeOk: function (j) { return "Durée gardée réglée à " + j + " jours."; }, echec: function (m) { return "Le hub a refusé : " + m; },
      envoisTexte: function (j, origine) {
        return "Le hub note par quels canaux (courriel, Telegram, webhook) chaque alerte a été envoyée, jamais l’adresse ni le contenu, et l’efface après " + j + " jours" +
          (origine === "reglage" ? " (durée réglée ici)." : " (90 jours par défaut).");
      },
      envoisChamp: "Historique gardé (jours)", envoisAide: "De 1 à 182 jours (6 mois au plus). Le réduire efface ce qui dépasse à la purge suivante, dans l’heure.",
      envoisBorne: "L’historique des envois va de 1 à 182 jours (6 mois au plus) : rien n’a été changé.",
      envoisOk: function (j) { return "Historique des envois gardé " + j + " jours."; }
    },
    en: {
      titre: "Statistics", intro: "Traffic, availability, rovers and network streams, over the chosen period.", exporter: "Export as CSV",
      dispo: "Network availability", rovers: "Distinct rovers", heures: "Hours of corrections served", sorties: "Data out",
      carteRovers: "Rovers", picJour: "daily peak", picHeure: "hourly peak",
      maximum: "in one minute", heuresMesurees: "hours with readings", joursMesures: "days with readings",
      lacune: "Gaps in the line indicate missing readings.", absent: "No reading", detailPics: "View peaks and times",
      fenetre: "Each row covers 60 minutes from its start time.", incomplet: "The current day is incomplete.",
      debutUtc: "UTC start", jourUtc: "UTC day", pic: "Peak", heureUtc: "UTC time",
      calculPic: "The Hub adds the mountpoint maxima for the same minute. The table shows the first minute at peak.",
      ariaJour: function (p) { return "Daily peak rovers over " + p; }, ariaHeure: function (p) { return "Hourly peak rovers over " + p; },
      pays: "Availability by country", sansPays: "Country not set", rtcm: "Network RTCM messages", part: "share of throughput",
      position: "Position and antenna", ephem: "Ephemerides", message: "Message",
      videT: "Nothing recorded yet",
      videRovers: "No rover readings for this period.",
      videPays: "The availability of each country will appear here after the first full day.",
      videRtcm: "The messages sent by the bases will appear here as soon as the first followed base is linked to the hub.",
      eteintT: function (n) { return "Turned off: " + n; }, eteint: "Nothing is recorded while this setting is off.", activer: "Turn on in System › Data",
      inconnuT: "Data unknown", reessayer: "Try again", inconnuCourt: "data unknown", reserveCourt: "operators only", pasEncore: "nothing measured yet",
      inconnuRovers: "The caster history could not be read back. The value is not zero: it is not known.",
      inconnuPics: "Data went out over this period, but the hub has no rover reading. The value is not zero: it is not known.",
      inconnuPays: "The availability of the countries could not be read. The value is not zero: it is not known.",
      inconnuRtcm: "The message count could not be read. The value is not zero: it is not known.",
      collectes: { disponibilite: "availability history", rtcm: "RTCM message count", rovers_distincts: "distinct rovers" },
      trafic: "Traffic", parHeure: "per hour", parTranche: function (n) { return "per " + n + " h"; }, parJour: "per day",
      parJours: function (n) { return "per " + n + " days"; }, envoye: "Sent to clients", recu: "Received from sources",
      ariaTrafic: function (p) { return "Traffic sent and received over " + p; }, chaleurT: "Density map being read", chaleurAttente: "The hub is computing the position density; it will show here in a moment.",
      inconnuChaleur: "The position density could not be read. The value is not zero: it is unknown.",
      voirDonnees: "Show the data", plusRecentes: "More recent", plusAnciennes: "Older",
      lignesDe: function (a, b, n) { return "Rows " + a + " to " + b + " of " + n; },
      colHeure: "Hour", colJour: "Day", colEnvoye: "Sent", colRecu: "Received", colSessions: "Sessions", colIps: "Distinct IP addresses",
      heuresTrafic: "UTC hours. Bars sum the recorded volumes. A dash marks a missing value. The first and last hours may be partial.",
      videTrafic: "No volume recorded over this period.",
      inconnuTrafic: "The traffic could not be read. The value is not zero: it is not known.",
      top: "Most served mountpoints", colRang: "#", colPm: "Mountpoint", colPart: "Share", colClients: "Peak simultaneous clients",
      videTop: "No traffic over the period.",
      sessionsR: "Rover sessions", sessionsMeta: "from their GGA", nSessions: "Sessions", ips: "Distinct IP addresses",
      heuresCo: "Connection hours", fixe: "Time in RTK fix", ttff: "First RTK fix, median", qualite: "Time by position quality",
      qual: { fix: "RTK fix", float: "RTK float", dgnss: "DGNSS", single: "Standalone" }, signalements: "Flags over the period",
      videRoversS: "No rover session over the period.",
      inconnuRoversS: "The rover statistics could not be read. The value is not zero: it is not known.",
      usage: "Sessions by use", logiciel: "Sessions by software", sansLogiciel: "No software identified.",
      session: function (n, lg) { return VA.nb(n, lg) + " session" + (n > 1 ? "s" : ""); },
      classes: { inconnu: "Not assessed", statique: "Static (survey, staking out)", pieton: "On foot", agricole: "Farm machinery", vehicule: "Vehicle",
        drone: "Drone", position_fixe: "Declared fixed position", mobile: "Mobile, use unknown" },
      drapeaux: { gga_absente: "GGA missing", gga_invalides: "invalid GGA", gga_trop_frequente: "GGA too frequent", saut_position: "position jump",
        hors_couverture: "out of coverage", position_fixe: "fixed position", sessions_multiples: "multiple sessions", reconnexions: "reconnection loop" },
      parBase: "By served base", colBase: "Base", colHeures: "Hours", colFixe: "RTK fix", colTtff: "First fix, median", colDist: "Median distance",
      colPertes: "Fix losses", videBase: "No base served over the period.",
      distance: "Distance to the served base", distanceMeta: "sessions per band, in km", ariaDistance: "Sessions by distance to the served base",
      heureDebut: "Sessions by start hour", heureMeta: "UTC hour", ariaHeureDebut: "Sessions by start hour, in universal time",
      reperesIndisponibles: "Base positions are unavailable. The map shows rover density only.",
      densite: "Position density", densiteMeta: "0.1° cells seen by at least 3 sessions",
      ariaDensite: function (n, b) { return "Rover position density: " + n + " cells of 0.1°, " + b + " bases as landmarks"; },
      legDensite: "Darker shade: more sessions; circle: base.", voirMailles: "Show the cells",
      regroupe: function (p) { return "Large network: cells grouped by " + p + "° to stay readable."; },
      premieres: function (a, b) { return "The " + a + " most seen cells, out of " + b + "."; },
      basesTrop: function (n) { return n + " bases: too many to serve as landmarks, they are not drawn."; }, colLat: "Latitude", colLon: "Longitude",
      videDensite: "No cell was seen by at least 3 sessions over the period: nothing to show without the risk of pointing at someone.",
      vbs: function (v, lg) {
        return Number(v.sessions) ? "VBS: " + VA.nb(Number(v.sessions), lg) + " session" + (v.sessions > 1 ? "s" : "") + " on the " + VA.esc(v.mountpoint || "VBS") +
          " mountpoint, of which " + VA.nb(Number(v.sessions_served) || 0, lg) + " served by vbsd (" + VA.nb(Number(v.hours_vbs) || 0, lg, 1) +
          " h served out of " + VA.nb(Number(v.hours) || 0, lg, 1) + " h)." : "VBS: no session on the " + VA.esc(v.mountpoint || "VBS") + " mountpoint over the period.";
      },
      vbsDetail: "Details in the VBS tab",
      garde: "Retention periods", gardeMeta: "administrator", gardeStats: "Statistics", gardeEnvois: "Alert delivery history",
      gardeTexte: function (j, origine, env) {
        return "The hub keeps its records (traffic, sessions, quality control) for " + j + " days, then the hourly purge deletes what is older. " +
          (origine === "reglage" ? "Duration set here." : "Duration from the hub start-up (RETENTION_DAYS = " + env + ").");
      },
      gardePlafond: function (p) { return "The retention cap (System › Data) limits it to " + p + " days."; },
      gardeChamp: "Retention (days)", gardeAide: "From 7 to 182 days (6 months at most). Lowering it deletes what is older at the next purge, within the hour.",
      enregistrer: "Save", gardeBorne: "Retention ranges from 7 to 182 days (6 months at most): nothing was changed.",
      gardeOk: function (j) { return "Retention set to " + j + " days."; }, echec: function (m) { return "The hub refused: " + m; },
      envoisTexte: function (j, origine) {
        return "The hub records through which channels (email, Telegram, webhook) each alert was sent, never the address nor the content, and deletes it after " + j + " days" +
          (origine === "reglage" ? " (duration set here)." : " (90 days by default).");
      },
      envoisChamp: "History kept (days)", envoisAide: "From 1 to 182 days (6 months at most). Lowering it deletes what is older at the next purge, within the hour.",
      envoisBorne: "The delivery history ranges from 1 to 182 days (6 months at most): nothing was changed.",
      envoisOk: function (j) { return "Delivery history kept for " + j + " days."; }
    }
  };
  // Messages MSM : premier et dernier type de chaque constellation, couleur.
  var SYS = [[1071, 1077, "GPS", "var(--G)"], [1091, 1097, "Galileo", "var(--E)"], [1121, 1127, "BeiDou", "var(--B)"], [1081, 1087, "GLONASS", "var(--R)"],
    [1111, 1117, "QZSS", "var(--ink2)"], [1101, 1107, "SBAS", "var(--ink2)"], [1131, 1137, "NavIC", "var(--ink2)"]];
  // Pays des tables de sources (ISO 3166 à trois lettres) vers les deux lettres que lit
  // Intl.DisplayNames ; un code absent d'ici s'affiche tel quel.
  var PAYS = ("FRA FR BEL BE CHE CH LUX LU MCO MC AND AD DEU DE AUT AT NLD NL GBR GB IRL IE ESP ES PRT PT ITA IT " +
    "DNK DK SWE SE NOR NO FIN FI ISL IS POL PL CZE CZ SVK SK HUN HU SVN SI HRV HR ROU RO BGR BG GRC GR CYP CY MLT MT " +
    "EST EE LVA LV LTU LT SRB RS BIH BA MNE ME MKD MK ALB AL UKR UA MDA MD TUR TR CAN CA USA US MEX MX BRA BR ARG AR " +
    "CHL CL COL CO PER PE URY UY BOL BO ECU EC VEN VE GUF GF GLP GP MTQ MQ REU RE MYT YT NCL NC PYF PF SPM PM " +
    "SEN SN MAR MA DZA DZ TUN TN CIV CI MLI ML BFA BF NER NE TCD TD CMR CM GAB GA COG CG COD CD BEN BJ TGO TG GIN GN " +
    "MDG MG MUS MU MRT MR RWA RW BDI BI DJI DJ ZAF ZA EGY EG KEN KE NGA NG ETH ET AUS AU NZL NZ JPN JP KOR KR CHN CN " +
    "TWN TW IND IN IDN ID THA TH VNM VN PHL PH MYS MY SGP SG ISR IL ARE AE SAU SA RUS RU KAZ KZ HTI HT").split(" ");
  function pays2(c) {
    var u = String(c).toUpperCase();
    if (u.length === 2) { return u; }
    for (var i = 0; i < PAYS.length; i += 2) { if (PAYS[i] === u) { return PAYS[i + 1]; } }
    return null;
  }
  function nomPays(c, lg) {
    var d = pays2(c);
    if (d && typeof Intl.DisplayNames === "function") {
      try { return new Intl.DisplayNames([lg], { type: "region" }).of(d) || c; } catch (e) { return c; }
    }
    return c;
  }
  var POSITION = [1005, 1006, 1007, 1008, 1033];
  var EPHEM = [1019, 1020, 1041, 1042, 1043, 1044, 1045, 1046];

  function chemins(p) {
    var h = p[0], j = p[1];
    return {
      dispo: j === 1 ? "/api/v1/stats/availability?hours=24" : "/api/v1/stats/availability?days=" + j,
      distincts: "/api/v1/stats/rovers/distinct?days=" + j,
      reseau: "/api/v1/stats/network?hours=" + Math.min(h, HEURES_RESEAU),
      pics: j === 1 ? "/api/v1/stats/network/concurrent?hours=24" : "/api/v1/stats/network/peaks?days=" + j,
      rtcm: "/api/v1/stats/rtcm/counts?hours=" + h,
      // Lecture en deux temps (propre au hub C) : tout sauf la carte de chaleur d'abord, la carte ensuite.
      rovers: "/api/v1/rovers/stats?days=" + j + "&part=summary", chaleur: "/api/v1/rovers/stats?days=" + j + "&part=heatmap",
      vbs: "/api/v1/vbs/stats?days=" + j
    };
  }
  // Export CSV quotidien lu dans la page (au-delà de 90 jours) : {jours: [{jour, rx, tx}], pm: [...]}
  // ou {erreur}. Un relevé est par jour UTC et par point de montage.
  function lireCsv(j) {
    return fetch("/api/v1/stats/export.csv?days=" + j, { credentials: "same-origin", cache: "no-store" }).then(function (r) {
      if (!r.ok) { return { erreur: "HTTP " + r.status, statut: r.status }; }
      return r.text().then(function (t) {
        var parJour = {}, parPm = {};
        t.split("\n").slice(1).forEach(function (l) {
          var c = l.split(",");
          if (c.length !== 5) { return; }
          var rx = Number(c[2]) || 0, tx = Number(c[3]) || 0, cl = Number(c[4]) || 0;
          var x = parJour[c[0]] || (parJour[c[0]] = { jour: c[0], rx: 0, tx: 0 });
          x.rx += rx; x.tx += tx;
          var m = parPm[c[1]] || (parPm[c[1]] = { mountpoint: c[1], tx_bytes: 0, clients_max: 0 });
          m.tx_bytes += tx; m.clients_max = Math.max(m.clients_max, cl);
        });
        return {
          jours: Object.keys(parJour).sort().map(function (k) { return parJour[k]; }),
          pm: Object.keys(parPm).map(function (k) { return parPm[k]; }).sort(function (x, y) { return y.tx_bytes - x.tx_bytes; }).slice(0, 20)
        };
      });
    }, function () { return { erreur: "hub injoignable", statut: 0 }; });
  }

  // Haut de l'échelle : 2 × un pas de 1, 2, 3 ou 5 fois une puissance de dix (600 pour 480).
  function haut(mx) {
    var demi = Math.max(1, mx / 2), k = Math.pow(10, Math.floor(Math.log10(demi)));
    var pas = [1, 2, 3, 5, 10].map(function (m) { return m * k; }).filter(function (x) { return x >= demi; })[0];
    return 2 * pas;
  }
  // Le serveur donne, pour chaque minute UTC, la somme des maxima par point
  // de montage. Un trou n'indique ni un arrêt du Hub ni un nombre nul de rovers.
  function courbe(s, t, lib, lg) {
    var W = 1000, H = 166, points = s.pts, n = points.length, pic = s.pic;
    var hi = haut(pic.n), fr = lg === "fr";
    var X = function (i) { return n > 1 ? i / (n - 1) * W : W / 2; }, Y = function (v) { return H - 10 - v / hi * (H - 20); };
    var horaire = pic.at ? pic.at.slice(0, 10) + " · " + pic.at.slice(11, 16) + " UTC" : pic.date + " UTC";
    var compte = s.nb + " / " + n + " " + (s.heure ? t.heuresMesurees : t.joursMesures);
    var titre = (s.heure ? t.ariaHeure(lib) : t.ariaJour(lib)) + ". " + VA.nb(pic.n, lg) + " " + t.maximum + ", " + horaire + ". " + compte;
    var o = '<svg role="img" aria-label="' + VA.esc(titre) + '" viewBox="0 0 ' + W + " " + H + '" preserveAspectRatio="none" class="draw" style="width:100%;height:' + H + 'px;display:block;overflow:visible">';
    [0, 0.5, 1].forEach(function (f) { o += '<path d="M0 ' + (10 + f * (H - 20)).toFixed(1) + "H" + W + '" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'; });
    var d = [], marques = "";
    points.forEach(function (p, i) {
      if (p.n === null) { return; }
      var xy = X(i).toFixed(1) + " " + Y(p.n).toFixed(1);
      var debut = !i || points[i - 1].n === null, fin = i === n - 1 || points[i + 1].n === null;
      d.push((debut ? "M" : "L") + xy);
      // Une mesure seule n'a pas de segment. Un trait rond, de diamètre
      // constant quelle que soit la largeur, la garde visible sur téléphone.
      if ((debut && fin) || p === pic) {
        marques += '<path d="M' + xy + 'h0.01" stroke-linecap="round" stroke-width="' + (p === pic ? 9 : 6) +
          '" vector-effect="non-scaling-stroke" style="stroke:var(--E)"' + (debut && fin ? " data-pic-isole" : "") + '><title>' +
          p.date + " UTC · " + VA.nb(p.n, lg) + "</title></path>";
      }
    });
    o += '<path d="' + d.join(" ") + '" fill="none" stroke-width="2.2" vector-effect="non-scaling-stroke" style="stroke:var(--E)"/>' + marques + "</svg>";
    var yl = [hi, hi / 2, 0].map(function (y) { return "<span>" + VA.nb(y, lg) + "</span>"; }).join("");
    var reperes = n < 9 ? [0, Math.round((n - 1) / 3), Math.round((n - 1) * 2 / 3), n - 1] : cinq(n);
    var graduations = reperes.filter(function (i, k, a) { return a.indexOf(i) === k; }).map(function (i) {
      var date = points[i].date;
      var libelle = s.heure ? date.slice(11, 16) : fr ? date.slice(8, 10) + "/" + date.slice(5, 7) : date.slice(5, 10);
      return '<span style="position:absolute;left:' + (i * 100 / (n - 1)).toFixed(2) + '%;transform:translateX(' +
        (i === 0 ? 0 : i === n - 1 ? -100 : -50) + '%)">' + libelle + "</span>";
    }).join("");
    var lignes = points.slice().reverse().map(function (p) {
      var date = s.heure ? p.date.replace(" ", "<br>") : p.date;
      return '<tr><td class="m">' + date + '</td><td class="m">' + (p.n === null ? t.absent : VA.nb(p.n, lg)) +
        '</td><td class="m">' + (p.at ? p.at.slice(11, 16) : "—") + "</td></tr>";
    });
    return '<div style="display:flex;align-items:baseline;gap:4px 10px;flex-wrap:wrap;margin-bottom:8px">' +
      '<strong style="font:600 24px ' + VA.MONO + ';color:var(--Et)">' + VA.nb(pic.n, lg) + '</strong><span style="font-size:14px">' +
      t.maximum + '</span><span style="color:var(--ink2);font-size:13px">' + horaire + '</span></div>' +
      '<div style="display:flex;gap:8px"><div style="height:' + H + 'px;display:flex;flex-direction:column;justify-content:space-between;font-family:' + VA.MONO +
      ';font-size:11px;color:var(--mut);padding:4px 0;min-width:22px;text-align:right">' + yl + '</div><div style="flex:1;min-width:0">' + o +
      '<div style="position:relative;height:18px;font-family:' + VA.MONO + ';font-size:11px;color:var(--mut);margin-top:4px">' + graduations + "</div></div></div>" +
      VA.note(compte + ". " + (s.nb < n ? t.lacune : "")) +
      details(t.detailPics, VA.para(t.calculPic + " " + (s.heure ? t.fenetre : t.incomplet)) + VA.tableau([s.heure ? t.debutUtc : t.jourUtc, t.pic, t.heureUtc], lignes, 300));
  }
  function cinq(n) { return [0, 1, 2, 3, 4].map(function (k) { return Math.floor(k * (n - 1) / 4); }); }

  function serieRovers(lg, t, d, p) {
    var x = d.pics;
    if (VA.enErreur(x)) { return { etat: VA.etatIllisible(x, lg, t.inconnuT, t.inconnuRovers, { href: "statistiques.html", texte: t.reessayer, attrs: " data-reessayer" }) }; }
    var heure = p[1] === 1, pts = [], pic = null, nb = 0;
    // Le Hub renvoie les dernières 1 440 minutes. Découper cette fenêtre
    // en 24 tranches de 60 minutes évite de perdre la première heure partielle.
    var pas = heure ? 3600000 : 86400000, fin = d.minutePic * 60000;
    var debut = heure ? fin - 1439 * 60000 : Math.floor(fin / pas) * pas - (p[1] - 1) * pas;
    for (var i = 0; i < (heure ? 24 : p[1]); i++) {
      pts.push({ date: new Date(debut + i * pas).toISOString().slice(0, heure ? 16 : 10).replace("T", " "), n: null, at: null });
    }
    var valeurs = heure ? x.clients_by_minute : x.peaks;
    (Array.isArray(valeurs) ? valeurs : []).forEach(function (m) {
      if (!m) { return; }
      var n = heure ? m.clients : m.rovers_max;
      if (!Number.isSafeInteger(n) || n < 0) { return; }
      var at = typeof m.at === "string" ? VA.date(m.at) : null;
      var instant = heure ? at && at.getTime() : Date.parse(m.day);
      if (!Number.isFinite(instant) || instant < debut || instant > fin) { return; }
      var point = pts[Math.floor((instant - debut) / pas)];
      if (!heure && m.day !== point.date) { return; }
      var iso = at && at.toISOString();
      if (!heure && (!iso || iso.slice(0, 10) !== point.date)) { iso = null; }
      if (point.n === null || n > point.n || (n === point.n && iso && (!point.at || iso < point.at))) {
        point.n = n; point.at = iso;
      }
    });
    pts.forEach(function (point) {
      if (point.n === null) { return; }
      nb++;
      if (!pic || point.n > pic.n) { pic = point; }
    });
    if (!pic) { return { etat: VA.etat("vide", t.videT, t.videRovers), vide: true }; }
    return { pts: pts, heure: heure, pic: pic, nb: nb };
  }

  function lienActiver(t) { return { href: "systeme-donnees.html", texte: t.activer, icone: "arrow" }; }
  function nomCollecte(t, nom) { return t.collectes[nom] || nom; }

  function cartePays(lg, t, d, p) {
    var a = d.dispo, corps;
    if (VA.enErreur(a)) { corps = VA.etatIllisible(a, lg, t.inconnuT, t.inconnuPays, { href: "statistiques.html", texte: t.reessayer, attrs: " data-reessayer" }); }
    else if (!a.enabled) { corps = VA.etat("eteint", t.eteintT(nomCollecte(t, "disponibilite")), t.eteint, lienActiver(t)); }
    else {
      var l = (a.by_country || []).filter(function (c) { return typeof c.pct === "number"; }).slice().sort(function (x, y) { return (y.bases || 0) - (x.bases || 0); });
      if (!l.length) { corps = VA.etat("vide", t.videT, t.videPays); }
      else {
        corps = VA.barres(l.map(function (c) {
          var nom = c.country ? nomPays(c.country, lg) : t.sansPays;
          return [VA.esc(nom), c.pct, c.pct >= 98 ? "var(--ok)" : c.pct >= 95 ? "var(--warn)" : "var(--err)", VA.nb(c.pct, lg, 2) + " %"];
        }));
      }
    }
    return VA.carte("check", t.pays, p[2 + (lg === "en" ? 1 : 0)], corps, "c5");
  }

  function carteRtcm(lg, t, d) {
    var r = d.rtcm, corps;
    if (VA.enErreur(r)) { corps = VA.etatIllisible(r, lg, t.inconnuT, t.inconnuRtcm, { href: "statistiques.html", texte: t.reessayer, attrs: " data-reessayer" }); }
    else if (!r.enabled) { corps = VA.etat("eteint", t.eteintT(nomCollecte(t, "rtcm")), t.eteint, lienActiver(t)); }
    else {
      var groupes = [], pos = { types: [], pct: 0 }, eph = { pct: 0, n: 0 }, autres = [];
      SYS.forEach(function () { groupes.push([]); });
      (r.by_type || []).forEach(function (x) {
        var ty = Number(x.type), pc = Number(x.bytes_pct) || 0;
        for (var i = 0; i < SYS.length; i++) {
          if (ty >= SYS[i][0] && ty <= SYS[i][1]) { groupes[i].push([ty, pc]); return; }
        }
        if (POSITION.indexOf(ty) >= 0) { pos.types.push(ty); pos.pct += pc; return; }
        if (EPHEM.indexOf(ty) >= 0) { eph.pct += pc; eph.n++; return; }
        autres.push([ty, pc]);
      });
      var lignes = [];
      var val = function (v) { return VA.nb(v, lg, v >= 1 || v === 0 ? 0 : 1) + " %"; };
      groupes.forEach(function (g, i) {
        g.sort(function (a, b) { return a[0] - b[0]; }).forEach(function (x) {
          lignes.push(["MSM" + (x[0] - SYS[i][0] + 1) + " " + SYS[i][2] + " (" + x[0] + ")", x[1], SYS[i][3], val(x[1])]);
        });
      });
      if (pos.types.length) { lignes.push([t.position + " (" + pos.types.sort(function (a, b) { return a - b; }).join(", ") + ")", pos.pct, "var(--ink2)", val(pos.pct)]); }
      if (eph.n) { lignes.push([t.ephem, eph.pct, "var(--ink2)", val(eph.pct)]); }
      autres.sort(function (a, b) { return a[0] - b[0]; }).forEach(function (x) { lignes.push([t.message + " " + x[0], x[1], "var(--ink2)", val(x[1])]); });
      corps = lignes.length ? VA.barres(lignes) : VA.etat("vide", t.videT, t.videRtcm);
    }
    return VA.carte("cast", t.rtcm, t.part, corps, "c12");
  }

  // Colonnes (une ou deux séries) dans le style de la courbe : échelle à gauche, étiquettes sous
  // l'axe. series : [[valeurs], couleur] ; etiq : libellés (vide : pas de libellé à cet endroit).
  function colonnes(series, etiq, aria, lg, fmtAxe) {
    var W = 1000, H = 170, n = series[0][0].length, k = series.length;
    var mx = 0;
    series.forEach(function (sr) { sr[0].forEach(function (v) { mx = Math.max(mx, v); }); });
    var hi = haut(mx), slot = W / Math.max(1, n), bw = Math.max(1, (slot * 0.8 - (k - 1) * 2) / k);
    var Y = function (v) { return H - 10 - v / hi * (H - 20); };
    var o = '<svg role="img" aria-label="' + VA.esc(aria) + '" viewBox="0 0 ' + W + " " + H + '" preserveAspectRatio="none" style="width:100%;height:' + H + 'px;display:block">';
    [0, 0.5, 1].forEach(function (f) { o += '<path d="M0 ' + (10 + f * (H - 20)).toFixed(1) + "H" + W + '" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'; });
    for (var i = 0; i < n; i++) {
      for (var q = 0; q < k; q++) {
        var v = series[q][0][i];
        var x = i * slot + slot * 0.1 + q * (bw + 2);
        if (v === null) {
          o += '<path d="M' + x.toFixed(1) + ' ' + (H - 13) + 'h' + bw.toFixed(1) + '" stroke-width="2" vector-effect="non-scaling-stroke" style="stroke:var(--mut)"/>';
        }
        if (!(v > 0)) { continue; }
        var y = Y(v);
        o += '<rect x="' + x.toFixed(1) + '" y="' + y.toFixed(1) + '" width="' + bw.toFixed(1) + '" height="' + (H - 10 - y).toFixed(1) + '" rx="2" style="fill:' + series[q][1] + '"/>';
      }
    }
    o += "</svg>";
    var yl = [hi, hi / 2, 0].map(function (y) { return "<span>" + (fmtAxe ? fmtAxe(y) : VA.nb(y, lg)) + "</span>"; }).join("");
    // Les dates du trafic doivent rester entières, même avec 60 tranches sur téléphone.
    var axe = fmtAxe ? '<div style="position:relative;height:20px;font-family:' + VA.MONO + ';font-size:11px;color:var(--mut);margin-top:6px">' +
      etiq.map(function (l, i) {
        return !l ? "" : '<span style="position:absolute;white-space:nowrap;left:' + ((i + 0.5) * 100 / n).toFixed(2) + '%;transform:translateX(' +
          (i === 0 ? 0 : i === n - 1 ? -100 : -50) + '%)">' + l + "</span>";
      }).join("") + "</div>" : '<div style="display:flex;font-family:' + VA.MONO + ';font-size:11px;color:var(--mut);padding-top:6px">' +
      etiq.map(function (l) { return '<span style="flex:1 1 0;min-width:0;text-align:center;overflow:hidden;white-space:nowrap">' + l + "</span>"; }).join("") + "</div>";
    return '<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:' + VA.MONO +
      ';font-size:11px;color:var(--mut);padding:4px 0;min-width:22px;text-align:right">' + yl + '</div><div style="flex:1;min-width:0">' + o +
      axe + "</div></div>";
  }
  function legende(items) {
    return '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">' + items.map(function (it) {
      return '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="12" height="12"><rect width="12" height="12" rx="3" style="fill:' +
        it[1] + '"/></svg>' + it[0] + "</span>";
    }).join("") + "</div>";
  }
  function octetsTexte(v, lg) { var o = VA.octets(v, lg); return o[0] + (o[1] ? " " + o[1] : ""); }
  // Volet « Voir les données » : son contenu n'est écrit qu'à son ouverture (Vigie.volet), pas à
  // l'ouverture de la page (plainte du propriétaire du 21/12/2026 : ouverture trop longue).
  function details(resume, corps) {
    return Vigie.volet('<summary style="cursor:pointer;font-size:13.5px;color:var(--ink2)">' + resume + "</summary>", '<div style="margin-top:8px">' + corps + "</div>", "margin-top:12px");
  }
  function duree(s, lg) {
    if (typeof s !== "number") { return "—"; }
    return s < 90 ? VA.nb(s, lg) + " s" : VA.nb(s / 60, lg, 1) + " min";
  }
  // x : réponse illisible du hub (un refus pour ce compte se dit « Réservé »).
  function inconnu(t, texte, x, lg) { return VA.etatIllisible(x, lg, t.inconnuT, texte, { href: "statistiques.html", texte: t.reessayer, attrs: " data-reessayer" }); }

  // Trafic : par heure (regroupé pour tenir en 60 colonnes au plus) depuis /stats/network, ou par
  // jour depuis l'export CSV au-delà de 90 jours. [{t0 (ms), tx, rx, cl, ips}], pas en heures.
  function trafic(d, p) {
    var H = 3600000;
    if (p[0] > HEURES_RESEAU) {
      var c = d.csv;
      if (VA.enErreur(c)) { return null; }
      var jours = {}, u = new Date(), fin = Date.UTC(u.getUTCFullYear(), u.getUTCMonth(), u.getUTCDate());
      c.jours.forEach(function (x) { jours[x.jour] = x; });
      var out = [];
      for (var i = p[1] - 1; i >= 0; i--) {
        var k = new Date(fin - i * 86400000).toISOString().slice(0, 10), x = jours[k];
        out.push({ t0: fin - i * 86400000, tx: x ? x.tx : 0, rx: x ? x.rx : 0, cl: null, ips: null });
      }
      return { pas: 24, lignes: out };
    }
    var n = d.reseau;
    if (VA.enErreur(n) || !n) { return null; }
    // Le serveur agrège une fenêtre glissante par heure civile UTC. Ainsi 24 h
    // peuvent chevaucher 25 heures, dont deux partielles. Les sessions démarrées
    // et les volumes sont regroupés séparément. Une heure peut manquer d'un côté.
    var heures = Object.create(null), premiere = Infinity, derniere = -Infinity;
    function heure(r) {
      var t = r && typeof r.hour === "string" ? Date.parse(r.hour) : NaN;
      if (!Number.isFinite(t) || t % H !== 0) { return null; }
      premiere = Math.min(premiere, t);
      derniere = Math.max(derniere, t);
      if (!heures[t]) { heures[t] = { t0: t, tx: null, rx: null, cl: null, ips: null }; }
      return heures[t];
    }
    function mesure(v) {
      if (typeof v === "string" && /^\d+$/.test(v)) { v = Number(v); }
      return Number.isInteger(v) && v >= 0 ? v : null;
    }
    (n.traffic || []).forEach(function (r) {
      var x = heure(r);
      if (x) { x.tx = mesure(r.tx_bytes); x.rx = mesure(r.rx_bytes); }
    });
    (n.sessions || []).forEach(function (r) {
      var x = heure(r);
      if (x) { x.cl = mesure(r.clients); x.ips = mesure(r.distinct_ips); }
    });
    // Les heures du serveur priment si le navigateur est décalé ou si
    // l'heure a changé pendant la requête. Pas d'heure de bord inventée.
    var fin2 = Math.max(derniere, Math.min(d.heureTrafic, premiere + p[0] * H));
    var debut = fin2 - p[0] * H, l = [];
    if (!heures[debut]) { debut += H; }
    for (var t = debut; t <= fin2; t += H) {
      l.push(heures[t] || { t0: t, tx: null, rx: null, cl: null, ips: null });
    }
    return { pas: 1, lignes: l };
  }
  function sommeMesuree(lignes, cle) {
    var somme = null;
    lignes.forEach(function (x) { if (x[cle] !== null) { somme = (somme || 0) + x[cle]; } });
    return somme;
  }
  function regrouper(l, pas) {
    var tailles = pas === 24 ? [1, 2, 3, 7, 14, 28] : [1, 2, 3, 4, 6, 8, 12, 24];
    var b = tailles.filter(function (x) { return Math.ceil(l.length / x) <= 60; })[0] || tailles[tailles.length - 1];
    var g = [];
    for (var i = 0; i < l.length; i += b) {
      var hs = l.slice(i, i + b);
      g.push({ t0: hs[0].t0, tx: sommeMesuree(hs, "tx"), rx: sommeMesuree(hs, "rx") });
    }
    return { taille: b, groupes: g };
  }
  function carteTrafic(lg, t, d, p, lib, tr) {
    if (!tr) { return VA.carte("box", t.trafic, "", inconnu(t, t.inconnuTrafic, p[0] > HEURES_RESEAU ? d.csv : d.reseau, lg), "c12"); }
    var aDonnees = tr.pas === 24 ? tr.lignes.some(function (x) { return x.tx || x.rx; }) :
      tr.lignes.some(function (x) { return x.tx !== null || x.rx !== null || x.cl !== null || x.ips !== null; });
    if (!aDonnees) { return VA.carte("box", t.trafic, "", VA.etat("vide", t.videT, t.videTrafic), "c12", ' id="st-trafic"'); }
    var r = regrouper(tr.lignes, tr.pas), jour = tr.pas === 24;
    var meta = jour ? (r.taille === 1 ? t.parJour : t.parJours(r.taille)) : (r.taille === 1 ? t.parHeure : t.parTranche(r.taille));
    var marque = cinq(r.groupes.length), etiq = r.groupes.map(function (g, i) {
      if (marque.indexOf(i) < 0) { return ""; }
      var iso = new Date(g.t0).toISOString();
      return !jour && p[1] === 1 ? iso.slice(11, 16) : lg === "fr" ? iso.slice(8, 10) + "/" + iso.slice(5, 7) : iso.slice(5, 10);
    });
    var graphe = legende([[t.envoye, "var(--E)"], [t.recu, "var(--B)"]]) +
      colonnes([[r.groupes.map(function (g) { return g.tx; }), "var(--E)"], [r.groupes.map(function (g) { return g.rx; }), "var(--B)"]], etiq, t.ariaTrafic(lib), lg,
        function (v) { return v ? octetsTexte(v, lg) : "0"; });
    if (!jour) { graphe += VA.note(t.heuresTrafic); }
    // Ne formater que les 100 lignes de la page demandée, les plus récentes d'abord.
    var nb = tr.lignes.length, pages = Math.ceil(nb / LIGNES_PAGE), pg = Math.min(st.pageTrafic, pages - 1);
    var finPage = nb - pg * LIGNES_PAGE;
    var lignes = tr.lignes.slice(Math.max(0, finPage - LIGNES_PAGE), finPage).reverse().map(function (x) {
      var dt = new Date(x.t0);
      return '<tr><td class="m">' + (jour ? VA.jourCourt(dt, lg) : dt.toISOString().slice(0, 16).replace("T", " ")) + '</td><td class="m">' + octetsTexte(x.tx, lg) + '</td><td class="m">' +
        octetsTexte(x.rx, lg) + "</td>" + (jour ? "" : '<td class="m">' + VA.nb(x.cl, lg) + '</td><td class="m">' + VA.nb(x.ips, lg) + "</td>") + "</tr>";
    });
    var tetes = jour ? [t.colJour, t.colEnvoye, t.colRecu] : [t.colHeure + " UTC", t.colEnvoye, t.colRecu, t.colSessions, t.colIps];
    // Par pages de LIGNES_PAGE lignes (les plus récentes d'abord), « Précédentes » et « Suivantes ».
    var nav = pages > 1 ? '<div style="display:flex;gap:10px;align-items:center;flex-wrap:wrap;margin-top:10px">' +
      VA.bouton(t.plusRecentes, { attrs: ' data-st-trafic="' + (pg - 1) + '"' + (pg === 0 ? " disabled" : "") }) +
      VA.bouton(t.plusAnciennes, { attrs: ' data-st-trafic="' + (pg + 1) + '"' + (pg >= pages - 1 ? " disabled" : "") }) +
      '<span style="font-size:13px;color:var(--mut)">' + t.lignesDe(VA.nb(pg * LIGNES_PAGE + 1, lg), VA.nb(Math.min(nb, (pg + 1) * LIGNES_PAGE), lg), VA.nb(nb, lg)) + "</span></div>" : "";
    return VA.carte("box", t.trafic, meta, graphe + details(t.voirDonnees, '<div' + (jour ? "" : " data-heures") + ' style="max-height:320px;overflow:auto">' + VA.tableau(tetes, lignes, jour ? 460 : 280) + "</div>" + nav), "c12", ' id="st-trafic"');
  }
  function carteTop(lg, t, d, p, total) {
    var top;
    if (p[0] > HEURES_RESEAU) {
      if (VA.enErreur(d.csv)) { return VA.carte("list", t.top, "", inconnu(t, t.inconnuTrafic, d.csv, lg), "c6", ' id="st-top"'); }
      top = d.csv.pm;
    } else {
      if (VA.enErreur(d.reseau) || !d.reseau) { return VA.carte("list", t.top, "", inconnu(t, t.inconnuTrafic, d.reseau, lg), "c6", ' id="st-top"'); }
      top = d.reseau.top_mountpoints || [];
    }
    top = top.filter(function (m) { return Number(m.tx_bytes) > 0; });
    if (!top.length) { return VA.carte("list", t.top, "", VA.etat("vide", t.videT, t.videTop), "c6", ' id="st-top"'); }
    var mx = Math.max.apply(null, top.map(function (m) { return Number(m.tx_bytes) || 0; }));
    var lignes = top.map(function (m, i) {
      var v = Number(m.tx_bytes) || 0;
      return '<tr><td class="m">' + (i + 1) + '</td><td class="m">' + VA.esc(m.mountpoint) + '</td><td class="m"><span style="display:inline-flex;align-items:center;gap:8px">' +
        '<span aria-hidden="true" style="display:inline-block;width:60px;height:8px;border-radius:4px;background:var(--line)"><span style="display:block;height:8px;border-radius:4px;width:' +
        (mx ? Math.round(v / mx * 100) : 0) + '%;background:var(--E)"></span></span>' + octetsTexte(v, lg) + '</span></td><td class="m">' +
        (total ? VA.nb(v / total * 100, lg, 1) + " %" : "—") + '</td><td class="m">' + VA.nb(Number(m.clients_max) || 0, lg) + "</td></tr>";
    });
    return VA.carte("list", t.top, "", VA.tableau([t.colRang, t.colPm, t.colEnvoye, t.colPart, t.colClients], lignes, 520), "c6", ' id="st-top"');
  }
  function carteSessions(lg, t, d, lib) {
    var r = d.rovers, v = d.vbs, corps;
    var ligneVbs = !VA.enErreur(v) && v ? VA.note(t.vbs(v, lg) + ' <a href="vbs.html" style="color:var(--ink)">' + t.vbsDetail + "</a>") : "";
    if (VA.enErreur(r)) { corps = inconnu(t, t.inconnuRoversS, r, lg); }
    else if (!Number(r.sessions)) { corps = VA.etat("vide", t.videT, t.videRoversS); }
    else {
      var qh = r.quality_hours || {};
      corps = '<div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:10px;margin-bottom:14px">' +
        VA.chiffre(t.nSessions, VA.nb(Number(r.sessions), lg), "", lib) + VA.chiffre(t.ips, VA.nb(Number(r.distinct_ips) || 0, lg), "", lib) +
        VA.chiffre(t.heuresCo, VA.nb(Number(r.hours) || 0, lg, 1), "h", lib) +
        VA.chiffre(t.fixe, typeof r.fix_pct === "number" ? VA.nb(r.fix_pct, lg, 1) : "—", typeof r.fix_pct === "number" ? "%" : "", lib) +
        VA.chiffre(t.ttff, duree(r.ttff_median_s, lg), "", lib) + "</div>" +
        '<h3 style="margin:0 0 6px;font-size:14px;font-weight:600">' + t.qualite + "</h3>" +
        VA.barres([["fix", "var(--ok)"], ["float", "var(--warn)"], ["dgnss", "var(--ink2)"], ["single", "var(--err)"]].map(function (q) {
          var h = Number(qh[q[0]]) || 0;
          return [t.qual[q[0]], h, q[1], VA.nb(h, lg, 1) + " h"];
        })) +
        ((r.flags || []).length ? VA.note(t.signalements + " : " + r.flags.map(function (f) { return VA.esc(t.drapeaux[f.code] || f.code) + " × " + VA.nb(Number(f.n) || 0, lg); }).join(", ")) : "");
    }
    return VA.carte("user", t.sessionsR, t.sessionsMeta, corps + ligneVbs, "c6", ' id="st-sessions"');
  }
  function cartesRepartition(lg, t, d) {
    var r = d.rovers;
    if (VA.enErreur(r) || !Number(r.sessions)) {
      var e = VA.enErreur(r) ? inconnu(t, t.inconnuRoversS, r, lg) : VA.etat("vide", t.videT, t.videRoversS);
      return VA.carte("list", t.usage, "", e, "c6", ' id="st-usage"') + VA.carte("list", t.logiciel, "", e, "c6", ' id="st-logiciel"') +
        VA.carte("list", t.parBase, "", e, "c12", ' id="st-bases"') + VA.carte("cast", t.distance, t.distanceMeta, e, "c6", ' id="st-distance"') +
        VA.carte("clock", t.heureDebut, t.heureMeta, e, "c6", ' id="st-heures"') + VA.carte("check", t.densite, t.densiteMeta, e, "c12", ' id="st-densite"');
    }
    var usage = (r.by_class || []).slice().sort(function (a, b) { return b.sessions - a.sessions; });
    var soft = (r.by_software || []).slice().sort(function (a, b) { return b.sessions - a.sessions; });
    var h = VA.carte("list", t.usage, "", VA.barres(usage.map(function (c) {
      return [VA.esc(t.classes[c.class] || c.class || t.classes.inconnu), Number(c.sessions) || 0, "var(--E)", t.session(Number(c.sessions) || 0, lg)];
    })), "c6", ' id="st-usage"');
    h += VA.carte("list", t.logiciel, "", soft.length ? VA.barres(soft.map(function (x) {
      return [VA.esc(x.software), Number(x.sessions) || 0, "var(--B)", t.session(Number(x.sessions) || 0, lg)];
    })) : VA.etat("vide", t.videT, t.sansLogiciel), "c6", ' id="st-logiciel"');
    var bases = r.by_base || [];
    h += VA.carte("list", t.parBase, "", bases.length ? VA.tableau([t.colBase, t.colSessions, t.colHeures, t.colFixe, t.colTtff, t.colDist, t.colPertes], bases.map(function (b) {
      return '<tr><td class="m">' + VA.esc(b.mountpoint) + '</td><td class="m">' + VA.nb(Number(b.sessions) || 0, lg) + '</td><td class="m">' + VA.nb(Number(b.hours) || 0, lg, 1) +
        '</td><td class="m">' + (typeof b.fix_pct === "number" ? VA.nb(b.fix_pct, lg, 1) + " %" : "—") + '</td><td class="m">' + duree(b.ttff_median_s, lg) +
        '</td><td class="m">' + (typeof b.distance_median_km === "number" ? VA.nb(b.distance_median_km, lg, 1) + " km" : "—") + '</td><td class="m">' +
        VA.nb(Number(b.fix_losses) || 0, lg) + "</td></tr>";
    }), 640) : VA.etat("vide", t.videT, t.videBase), "c12", ' id="st-bases"');
    var TR = [[0, "0–5"], [5, "5–10"], [10, "10–20"], [20, "20–35"], [35, "35–50"], [50, "≥ 50"]], dist = {};
    (r.distance_histogram || []).forEach(function (x) { dist[Number(x.lo)] = Number(x.sessions) || 0; });
    h += VA.carte("cast", t.distance, t.distanceMeta, colonnes([[TR.map(function (x) { return dist[x[0]] || 0; }), "var(--E)"]], TR.map(function (x) { return x[1]; }), t.ariaDistance, lg) +
      details(t.voirDonnees, VA.tableau(["km", t.colSessions], TR.map(function (x) { return '<tr><td class="m">' + x[1] + '</td><td class="m">' + VA.nb(dist[x[0]] || 0, lg) + "</td></tr>"; }), 200)),
    "c6", ' id="st-distance"');
    var hr = {};
    (r.by_hour_utc || []).forEach(function (x) { hr[Number(x.hour)] = Number(x.sessions) || 0; });
    var heures = [];
    for (var i = 0; i < 24; i++) { heures.push(i); }
    h += VA.carte("clock", t.heureDebut, t.heureMeta, colonnes([[heures.map(function (x) { return hr[x] || 0; }), "var(--E)"]], heures.map(function (x) { return x % 3 === 0 ? String(x) : ""; }), t.ariaHeureDebut, lg) +
      details(t.voirDonnees, VA.tableau([t.colHeure, t.colSessions], heures.filter(function (x) { return hr[x]; }).map(function (x) {
        return '<tr><td class="m">' + x + " h – " + (x + 1) + ' h</td><td class="m">' + VA.nb(hr[x], lg) + "</td></tr>";
      }), 200)), "c6", ' id="st-heures"');
    var hm = chaleur(d);
    h += VA.carte("check", t.densite, t.densiteMeta, hm === undefined ? VA.etat("vide", t.chaleurT, t.chaleurAttente) :
      hm === null ? inconnu(t, t.inconnuChaleur, d.densite.donnee, lg) : densite(lg, t, hm, d.densite.carte), "c12", ' id="st-densite"');
    return h;
  }
  // Grille et repères sont affichés ensemble. undefined : pas encore là ; null : illisible.
  function chaleur(d) {
    if (!d.densite) { return undefined; }
    var x = d.densite.donnee;
    return !VA.enErreur(x) && Array.isArray(x.heatmap) ? x.heatmap : null;
  }
  // Grille de densité : mailles de 0,1° du hub (vues par au moins 3 sessions), projection
  // équirectangulaire, bases en repère (positions publiques de la table des sources).
  function densite(lg, t, mailles, carte) {
    var cs = mailles.filter(function (c) { return typeof c.lat === "number" || typeof c.lat === "string"; }).map(function (c) {
      return { lat: Number(c.lat), lon: Number(c.lon), n: Number(c.sessions) || 0 };
    }).filter(function (c) { return isFinite(c.lat) && isFinite(c.lon) && c.n > 0; });
    if (!cs.length) { return VA.etat("vide", t.videT, t.videDensite); }
    // Grand réseau : au-delà de MAILLES_MAX mailles, regroupées par 0,2°, 0,4°… (sessions additionnées),
    // et le tableau ne garde que les LIGNES_MAX mailles les plus vues.
    var pas = 0.1, notes = [];
    while (cs.length > MAILLES_MAX && pas < 6) {
      pas *= 2;
      var g = {};
      cs.forEach(function (c) {
        var i = Math.floor((c.lat + 90) / pas), j = Math.floor((c.lon + 180) / pas), k = i + ":" + j;
        if (!g[k]) { g[k] = { lat: -90 + (i + 0.5) * pas, lon: -180 + (j + 0.5) * pas, n: 0 }; }
        g[k].n += c.n;
      });
      cs = Object.keys(g).map(function (k) { return g[k]; });
    }
    if (pas > 0.1) { notes.push(t.regroupe(VA.nb(pas, lg, 1))); }
    var lat0 = cs.reduce(function (a, c) { return a + c.lat; }, 0) / cs.length, kx = Math.cos(lat0 * Math.PI / 180);
    var nMax = Math.max.apply(null, cs.map(function (c) { return c.n; }));
    var lons = cs.map(function (c) { return c.lon; }), lats = cs.map(function (c) { return c.lat; });
    var lonMin = Math.min.apply(null, lons) - pas, lonMax = Math.max.apply(null, lons) + pas, latMin = Math.min.apply(null, lats) - pas, latMax = Math.max.apply(null, lats) + pas, m;
    if (lonMax - lonMin < 1) { m = (lonMin + lonMax) / 2; lonMin = m - 0.5; lonMax = m + 0.5; }
    if (latMax - latMin < 1) { m = (latMin + latMax) / 2; latMin = m - 0.5; latMax = m + 0.5; }
    var W = 1000, pad = 30, sc = (W - 2 * pad) / ((lonMax - lonMin) * kx), H = Math.round(Math.min(560, (latMax - latMin) * sc + 2 * pad));
    sc = Math.min(sc, (H - 2 * pad) / (latMax - latMin));
    var ox = pad + (W - 2 * pad - (lonMax - lonMin) * kx * sc) / 2, oy = pad + (H - 2 * pad - (latMax - latMin) * sc) / 2;
    var X = function (lon) { return ox + (lon - lonMin) * kx * sc; }, Y = function (lat) { return oy + (latMax - lat) * sc; }, f1 = function (n) { return n.toFixed(1); };
    var cw = Math.max(2, pas * kx * sc - 2), ch = Math.max(2, pas * sc - 2);
    var bases = [];
    if (VA.enErreur(carte)) { notes.push(t.reperesIndisponibles); }
    else if (carte.truncated) {
      notes.push(t.basesTrop(VA.nb(carte.bases_total, lg)));
    } else {
      (carte.features || []).forEach(function (f) {
        var p = f.properties || {}, c = f.geometry && f.geometry.coordinates;
        if (p.kind !== "base" || !c) { return; }
        var lon = Number(c[0]), la = Number(c[1]);
        if (isFinite(la) && isFinite(lon) && la >= latMin && la <= latMax && lon >= lonMin && lon <= lonMax) { bases.push({ lat: la, lon: lon, mp: p.mountpoint }); }
      });
    }
    var o = '<svg role="img" aria-label="' + VA.esc(t.ariaDensite(cs.length, bases.length)) + '" viewBox="0 0 ' + W + " " + H + '" style="width:100%;height:auto;display:block;border-radius:10px;background:var(--p2)">';
    cs.forEach(function (c) {
      o += '<rect x="' + f1(X(c.lon - pas / 2) + 1) + '" y="' + f1(Y(c.lat + pas / 2) + 1) + '" width="' + f1(cw) + '" height="' + f1(ch) + '" rx="2" style="fill:var(--E)" fill-opacity="' +
        (0.25 + 0.75 * Math.sqrt(c.n / nMax)).toFixed(2) + '"><title>' + VA.esc(t.session(c.n, lg) + " · " + VA.nb(c.lat, lg, 1) + "° · " + VA.nb(c.lon, lg, 1) + "°") + "</title></rect>";
    });
    bases.forEach(function (b) {
      o += '<circle cx="' + f1(X(b.lon)) + '" cy="' + f1(Y(b.lat)) + '" r="6" style="fill:none;stroke:var(--ink);stroke-width:2"/><text x="' + f1(X(b.lon) + 10) + '" y="' + f1(Y(b.lat) + 5) +
        '" style="fill:var(--ink2);font:500 15px ' + VA.MONO.replace(/'/g, "") + '">' + VA.esc(b.mp) + "</text>";
    });
    o += "</svg>";
    var tri = cs.slice().sort(function (a, b) { return b.n - a.n; });
    if (tri.length > LIGNES_MAX) { notes.push(t.premieres(VA.nb(LIGNES_MAX, lg), VA.nb(tri.length, lg))); tri = tri.slice(0, LIGNES_MAX); }
    return o + VA.note(t.legDensite) + notes.map(function (x) { return VA.note(x); }).join("") + details(t.voirMailles, '<div style="max-height:320px;overflow:auto">' + VA.tableau([t.colLat, t.colLon, t.colSessions], tri.map(function (c) {
      return '<tr><td class="m">' + VA.nb(c.lat, lg, 1) + '°</td><td class="m">' + VA.nb(c.lon, lg, 1) + '°</td><td class="m">' + VA.nb(c.n, lg) + "</td></tr>";
    }), 300) + "</div>");
  }
  // Durées gardées (administrateur) : statistiques (7 à 182 jours) et historique des envois
  // d'alerte (1 à 182 jours, « Prévenu par » de la page « Alertes »).
  function carteGarde(lg, t, d) {
    var g = d.garde, e = d.envoisReglage;
    if (!d.me || d.me.role !== "admin") { return ""; }
    var h3 = function (x) { return '<h3 style="margin:0 0 8px;font-size:15px;font-weight:600">' + x + "</h3>"; };
    var corps = "";
    if (!VA.enErreur(g)) {
      corps += h3(t.gardeStats) + (st.msg ? '<div style="margin-bottom:12px">' + VA.message(st.msg[0], st.msg[1]) + "</div>" : "") +
        VA.para(t.gardeTexte(VA.nb(g.days, lg), g.origin, VA.esc(String(g.environment_days)))) + (g.capped ? VA.para(t.gardePlafond(VA.nb(g.cap_days, lg))) : "") +
        '<div class="fg">' + VA.champ(t.gardeChamp, st.saisie !== null ? st.saisie : (g.setting_days || g.days), { id: "st-garde", type: "number", min: g.min_days, maxv: g.max_days, pas: 1, aide: t.gardeAide, bad: !!(st.msg && st.msg[0] === "err") }) +
        '</div><div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VA.bouton(t.enregistrer, { plein: true, attrs: ' id="st-garde-ok"' }) + "</div>";
    }
    if (!VA.enErreur(e)) {
      corps += '<div style="margin-top:' + (corps ? "22px;padding-top:18px;border-top:1px solid var(--line)" : "0") + '">' + h3(t.gardeEnvois) +
        (st.msgEnvois ? '<div style="margin-bottom:12px">' + VA.message(st.msgEnvois[0], st.msgEnvois[1]) + "</div>" : "") +
        VA.para(t.envoisTexte(VA.nb(e.days, lg), e.origin)) + (e.capped ? VA.para(t.gardePlafond(VA.nb(e.cap_days, lg))) : "") +
        '<div class="fg">' + VA.champ(t.envoisChamp, st.saisieEnvois !== null ? st.saisieEnvois : (e.setting_days || e.days), { id: "st-envois", type: "number", min: e.min_days, maxv: e.max_days, pas: 1, aide: t.envoisAide, bad: !!(st.msgEnvois && st.msgEnvois[0] === "err") }) +
        '</div><div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VA.bouton(t.enregistrer, { plein: true, attrs: ' id="st-envois-ok"' }) + "</div></div>";
    }
    return corps ? VA.carte("sliders", t.garde, t.gardeMeta, corps, "c12", ' id="st-garde-carte"') : "";
  }

  function contenu(lg, d) {
    var t = T[lg], p = periode(d), lib = p[lg === "en" ? 3 : 2], toutes = periodes(gardeDe(d));
    var h = VA.entetePage(t.titre, t.intro, VA.bouton(t.exporter, { icone: "down" }));
    h += VA.pastilles(toutes.map(function (x) { return [x[lg === "en" ? 3 : 2], "", x[1] === p[1]]; }));
    var a = d.dispo, r = d.distincts, n = d.reseau;
    var pct = !VA.enErreur(a) && a.enabled && typeof a.pct === "number" ? a.pct : null;
    var dist = !VA.enErreur(r) && typeof r.distinct_rovers === "number" ? r.distinct_rovers : null;
    var hs = !VA.enErreur(r) && typeof r.served_hours === "number" ? r.served_hours : null;
    var tx, tr = trafic(d, p);
    if (p[0] > HEURES_RESEAU) { tx = VA.enErreur(d.csv) ? null : d.csv.jours.reduce(function (s2, x) { return s2 + x.tx; }, 0); }
    else { tx = tr ? sommeMesuree(tr.lignes, "tx") : null; }
    var o = tx === null ? ["—", ""] : VA.octets(tx, lg);
    // Sous un chiffre absent (« — »), la raison vraie au lieu de la période : collecte éteinte, refus
    // du hub pour ce compte, réponse illisible, ou rien encore mesuré sur la période.
    var sous = function (x, collecte) {
      if (VA.enErreur(x)) { return VA.refuse(x) ? t.reserveCourt : t.inconnuCourt; }
      return collecte && x && x.enabled === false ? t.eteintT(nomCollecte(t, collecte)) : x === r && tx > 0 ? t.inconnuCourt : t.pasEncore;
    };
    // Des données sont sorties : aucune session, aucun rover ou aucun pic enregistré est alors un relevé
    // qui manque, pas un vrai zéro. Heures et rovers comptent depuis 0 h UTC (`from`), le trafic sur des
    // heures glissantes : juste après minuit UTC, le trafic de la veille ne dit rien de la journée neuve.
    var des = VA.enErreur(r) ? NaN : Date.parse(r.from), txDes = !tr || !Number.isFinite(des) ? tx : sommeMesuree(tr.lignes.filter(function (x) { return x.t0 >= des; }), "tx");
    if (txDes > 0 && hs === 0 && !r.sessions) { hs = null; }
    if (txDes > 0 && dist === 0) { dist = null; }
    var srcTx = p[0] > HEURES_RESEAU ? d.csv : n;
    var k = '<section class="p c12"><div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px">' +
      VA.chiffre(t.dispo, pct === null ? "—" : VA.nb(pct, lg, 2), pct === null ? "" : "%", pct === null ? sous(a, "disponibilite") : lib) +
      VA.chiffre(t.rovers, dist === null ? "—" : VA.nb(dist, lg), "", dist === null ? sous(r, "rovers_distincts") : lib) +
      VA.chiffre(t.heures, hs === null ? "—" : VA.nb(hs, lg, hs >= 100 ? 0 : 1), hs === null ? "" : "h", hs === null ? sous(r) : lib) +
      VA.chiffre(t.sorties, o[0], o[1], tx === null ? sous(srcTx) : lib) + "</div></section>";
    var s2 = serieRovers(lg, t, d, p), parHeure = p[1] === 1;
    if (s2.vide && tx > 0) { s2.etat = VA.etat("inconnu", t.inconnuT, t.inconnuPics); }
    var corpsR = s2.etat || courbe(s2, t, lib, lg);
    var c1 = VA.carte("user", t.carteRovers, parHeure ? t.picHeure : t.picJour, corpsR, "c7");
    // des fonctions ajoutées (accord du propriétaire) et les réglages des durées gardées.
    return h + '<div class="g">' + k + c1 + cartePays(lg, t, d, p) + carteRtcm(lg, t, d) + "</div>" +
      '<!-- vigie:ajouts --><div class="g" style="margin-top:22px">' + carteTrafic(lg, t, d, p, lib, tr) + carteTop(lg, t, d, p, tx) + carteSessions(lg, t, d, lib) +
      cartesRepartition(lg, t, d) + carteGarde(lg, t, d) + "</div>";
  }

  Vigie.page({ demo: true,
    onglet: "statistiques.html", sous: "statistiques.html", titre: { fr: "Statistiques", en: "Statistics" }, intervalle: 300000,
    // Lectures en parallèle : la période (30 jours d'office) ne dépend de la durée gardée que si le hub
    // garde moins ; les séries sont lues tout de suite pour la période attendue, et relues seulement si la
    // durée gardée en donne une autre (avant : trois lectures l'une après l'autre).
    charger: function (api) {
      var numero = ++st.lecture;
      function lireSeries(p) {
        var c = chemins(p), resume = VA.lire(api, c.rovers);
        // Figer la fenêtre dès la réponse des pics. Une carte tardive ou un changement
        // de langue ne doit pas déplacer les graduations. Au jour, seule la date compte.
        var minutePic, heureTrafic;
        var pics = VA.lire(api, c.pics).then(function (x) {
          var pas = p[1] === 1 ? 1 : 1440;
          minutePic = Math.floor(Date.now() / (pas * 60000)) * pas;
          return x;
        });
        var reseau = p[0] > HEURES_RESEAU ? null : VA.lire(api, c.reseau).then(function (x) {
          heureTrafic = Math.floor(Date.now() / 3600000) * 3600000;
          return x;
        });
        var toutes = Promise.all([VA.lire(api, c.dispo), VA.lire(api, c.distincts), reseau, pics,
          VA.lire(api, c.rtcm), resume, VA.lire(api, c.vbs), p[0] > HEURES_RESEAU ? lireCsv(p[1]) : null]);
        // Une période présumée peut être abandonnée. Seule la période retenue
        // doit transmettre son éventuelle erreur à la page.
        return { resume: resume, resultat: toutes.then(function (r) { return { lignes: r, minutePic: minutePic, heureTrafic: heureTrafic }; }, function (e) { return { erreur: e }; }) };
      }
      var attendue = periode({ garde: st.garde }), series = lireSeries(attendue);
      // Seule la densité a besoin des repères. Une panne de cette lecture
      // facultative ne doit pas faire disparaître les graphiques du réseau.
      var carte = VA.lire(api, "/api/v1/rovers/map?kind=base&max=300").catch(function () { return null; });
      var d = {}, seriesPretes = false;
      var choix = Promise.all([VA.lire(api, "/api/v1/stats/retention"), VA.lire(api, "/api/v1/me")]).then(function (r0) {
        d.garde = r0[0]; d.me = VA.enErreur(r0[1]) ? null : r0[1];
        var p = periode(d);
        if (numero === st.lecture) { st.garde = d.garde; }
        if (p[0] !== attendue[0] || p[1] !== attendue[1]) { series = lireSeries(p); }
        // La grille dépend uniquement de la période confirmée et du résumé.
        // On peut la lire pendant le calcul du trafic ou la lecture des repères.
        series.resume.then(function (r) {
          if (numero !== st.lecture || VA.enErreur(r) || !Number(r.sessions)) { return; }
          var cle = chemins(p).chaleur;
          var precedent = st.densite;
          if (precedent && precedent.cle === cle && d.me && precedent.compte === d.me.id && precedent.role === d.me.role) {
            d.densite = precedent;
          }
          var grille = Array.isArray(r.heatmap) ? Promise.resolve({ heatmap: r.heatmap }) :
            VA.lire(api, cle).catch(function () { return null; });
          Promise.all([carte, grille]).then(function (image) {
            // Le délai de réponse peut dépasser un changement de période
            // ou une seconde lecture de la même période.
            if (numero !== st.lecture) { return; }
            d.densite = { cle: cle, compte: d.me && d.me.id, role: d.me && d.me.role, carte: image[0], donnee: image[1] };
            if (seriesPretes) {
              st.densite = d.densite;
              if (st.rendre) { st.rendre(); }
            }
          });
        }, function () { /* l'erreur est portée par le résultat des séries */ });
        return series.resultat;
      });
      return Promise.all([choix, VA.lire(api, "/api/v1/alert-deliveries/settings")]).then(function (rr) {
        if (rr[0].erreur) { throw rr[0].erreur; }
        var r = rr[0].lignes;
        d.minutePic = rr[0].minutePic; d.heureTrafic = rr[0].heureTrafic;
        d.envoisReglage = rr[1];
        d.dispo = r[0]; d.distincts = r[1]; d.reseau = r[2]; d.pics = r[3]; d.rtcm = r[4]; d.rovers = r[5]; d.vbs = r[6]; d.csv = r[7];
        // Un propriétaire ne lit les rovers que base par base (le hub répond 400 sans « mountpoint ») :
        // cette page montre tout le réseau, la donnée lui est donc réservée, pas inconnue.
        if (d.me && d.me.role === "owner") {
          [d.rovers, d.vbs].forEach(function (x) { if (VA.enErreur(x) && x && x.statut === 400) { x.statut = 403; } });
        }
        if (numero === st.lecture) { seriesPretes = true; st.densite = d.densite; }
        return d;
      });
    },
    contenu: function (lg, d) { return contenu(lg, d); },
    brancher: function (main, d, outils) {
      var t = T[outils.langue()], toutes = periodes(gardeDe(d));
      st.rendre = outils.rendre;
      VA.reessayer(main, outils);
      main.querySelectorAll(".ph + div > a").forEach(function (a, i) {
        a.addEventListener("click", function (ev) {
          ev.preventDefault();
          if (periode(d)[1] !== toutes[i][1]) { st.jours = toutes[i][1]; st.msg = null; st.pageTrafic = 0; outils.rafraichir(); }
        });
      });
      // Pages du tableau du trafic (écrit à l'ouverture de son volet) : un seul écouteur, sur le contenu.
      main.addEventListener("click", function (ev) {
        var b2 = ev.target && ev.target.closest ? ev.target.closest("[data-st-trafic]") : null;
        if (!b2 || b2.disabled) { return; }
        st.pageTrafic = Math.max(0, Number(b2.getAttribute("data-st-trafic")) || 0);
        outils.rendre();
      });
      var b = main.querySelector(".ph button");
      if (b) {
        b.addEventListener("click", function () {
          var a = document.createElement("a");
          a.href = "/api/v1/stats/export.csv?days=" + periode(d)[1];
          a.download = "trafic.csv";
          document.body.appendChild(a);
          a.click();
          a.remove();
        });
      }
      var ce = main.querySelector("#st-envois"), oke = main.querySelector("#st-envois-ok");
      if (ce) { ce.addEventListener("input", function () { st.saisieEnvois = ce.value; }); }
      if (oke) {
        oke.addEventListener("click", function () {
          var v = ce.value.trim(), n = Number(v);
          if (!/^[0-9]+$/.test(v) || n < 1 || n > MAX_HUB) { st.msgEnvois = ["err", t.envoisBorne]; outils.rendre(); return; }
          oke.disabled = true;
          outils.api("/api/v1/alert-deliveries/settings", { methode: "PUT", corps: { days: n } }).then(function (r) {
            st.saisieEnvois = null;
            st.msgEnvois = ["ok", t.envoisOk(VA.nb(r && r.days, outils.langue()))];
            outils.rafraichir();
          }, function (e) {
            oke.disabled = false;
            if (!(e instanceof Vigie.Muet)) { st.msgEnvois = ["err", t.echec(e.message)]; outils.rendre(); }
          });
        });
      }
      var champ = main.querySelector("#st-garde"), ok = main.querySelector("#st-garde-ok");
      if (champ) { champ.addEventListener("input", function () { st.saisie = champ.value; }); }
      if (ok) {
        ok.addEventListener("click", function () {
          var v = champ.value.trim(), n = Number(v);
          if (!/^[0-9]+$/.test(v) || n < 7 || n > MAX_HUB) { st.msg = ["err", t.gardeBorne]; outils.rendre(); return; }
          ok.disabled = true;
          outils.api("/api/v1/stats/retention", { methode: "PUT", corps: { days: n } }).then(function (r) {
            st.saisie = null;
            st.msg = ["ok", t.gardeOk(VA.nb(r && r.days, outils.langue()))];
            outils.rafraichir();
          }, function (e) {
            ok.disabled = false;
            if (!(e instanceof Vigie.Muet)) { st.msg = ["err", t.echec(e.message)]; outils.rendre(); }
          });
        });
      }
    }
  });
})();
