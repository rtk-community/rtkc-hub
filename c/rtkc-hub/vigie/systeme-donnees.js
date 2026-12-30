// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Données » : données et réglages du hub (éteints par défaut, sauf le
// mode démonstration et le fond de carte ;
// RGPD : rien n'est gardé ni envoyé sans l'accord de l'administrateur) :
//   GET/PUT /api/v1/bases-settings (journal des bases, prévenir le propriétaire),
//   GET /api/v1/collectes et PUT /api/v1/collectes/{nom} (historiques des statistiques),
//   GET/PUT /api/v1/conservation (plafond de conservation, 182 jours au plus),
//   GET/PUT /api/v1/stats/retention et /api/v1/alert-deliveries/settings (durées, administrateur).
// Partie ajoutée (pas de ligne dans le balisage d'origine) : GET/PUT /api/v1/conservation/base-positions
// (positions journalières des bases, 120 à 3650 jours ; propre au hub C, décision du 16/12/2026).
// Réglages ajoutés « Serveur › Conservation », repris avec
// les mêmes éléments (rangées .reg, interrupteurs, champs .fd, barre d'enregistrement) :
//   /api/v1/vbs/journal/settings, /stats/corrections-age/settings, /rover-messages/settings,
//   /rovers/motion/settings, /rovers/agl/settings, /vbs/vigie/settings, /altimetry/settings,
//   /fond-carte/settings (fond de carte OpenFreeMap des cartes de Vigie, par le cache du hub),
//   /rovers/tracks/settings (traces des rovers, aucune gardée par défaut ; durée en heures, 1 à 8784 ; couper efface les points gardés).
//   /bases-recording (mesures des bases, arrêté par défaut ; durée en jours ; couper garde les fichiers jusqu'à leur date).
// Les réglages météo (Open-Meteo, SINEX-TRO, EPN, ROTI, indice Kp) ne sont pas ici : une ligne mène à
// Réseau › Météo et ionosphère (meteo.html), seul endroit où ils se changent.
// Une route absente (404) cache sa rangée : la page vit aussi avec un hub qui ne les a pas.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var T = {
    fr: {
      titre: "Données", desc: "Le hub garde certaines données pour faire fonctionner le réseau. Cette page détaille les collectes facultatives et les durées de conservation.",
      gardees: "Données gardées", rien: "aucun réglage allumé ici", allumes: function (n) { return n + (n > 1 ? " réglages allumés" : " réglage allumé"); },
      garde: "Statistiques, envois d’alerte et journaux", journalAcces: "Journal des connexions", totaux: "Totaux par jour", journalDns: "Journal DNS", demandesIa: "Demandes à l’assistant IA",
      bilan: function (n) { return "Le plafond de conservation des données avec identifiant est de " + n + " jours."; },
      pasLu: "Une partie des réglages n’a pas pu être lue.",
      active: "activé", coupe: "coupé", deuxPoints: " : ", parDefaut: "Désactivé par défaut", perso: " Donnée personnelle : si vous l’allumez, indiquez-le dans votre politique de confidentialité.",
      journal: "Journal des bases", journalX: "Note qui a validé la position de référence d’une base et qui a changé son état (fiche de la base, « Historique »). Le couper efface ce qui a été noté.",
      prevenir: "Prévenir le propriétaire", prevenirX: "Permet d’envoyer un courriel au propriétaire d’une base, à la main ou sur alerte. Au plus un message par heure et par base. Avec un service météo extérieur, permet aussi le rappel d’accord (Réseau › Météo et ionosphère) : un courriel par propriétaire, au plus un tous les 7 jours.",
      duree: "Durée de conservation", dureeX: "Plafond de tout ce qui porte un identifiant : adresses de connexion, journal des bases, alertes, historiques. Au-delà, c’est effacé au passage de la purge, chaque heure.",
      dureeL: "Durée (jours)", entre: function (m) { return "Entre 1 et " + m + " jours."; }, auPlus: function (m) { return m + " jours au plus"; },
      trop: function (v, m) { return v + " jours, c’est trop : " + m + " jours au plus."; }, pasNombre: function (m) { return "Un nombre entier de jours, entre 1 et " + m + "."; },
      tropH: function (v, m) { return v + " heures, c’est trop : " + m + " heures au plus."; }, pasNombreH: function (m) { return "Un nombre entier d’heures, entre 1 et " + m + "."; },
      neChangePas: "Ce qui ne change pas", ncp: ["La diffusion aux rovers", "Les mesures enregistrées des bases (elles ont leur propre durée, plus bas)", "Les alertes en cours, toujours affichées", "Les dernières 24 heures, toujours affichées"],
      aucun: "Les interrupteurs s’appliquent dès le clic. Aucune durée ni adresse à enregistrer.", changements: function (n) { return n + (n > 1 ? " changements à enregistrer." : " changement à enregistrer."); },
      enregistrer: "Enregistrer", enregistre: "Réglages enregistrés.", efface: function (n) { return " " + n + " ligne(s) effacée(s)."; },
      seulAdmin: "Seul un administrateur peut changer ces réglages.",
      couperQ: "Couper ce réglage ?", couperTxt: function (l) { return "Couper efface ce qu’il a gardé : " + l + ". Rien ne peut être annulé."; }, couper: "Couper et effacer",
      bascule: function (n, on) { return n + (on ? " : allumé." : " : coupé."); }, champAvant: function (n, c, e) { return n + " n’a pas changé. Corrigez d’abord « " + c + " » : " + e; },
      fondInjoignable: function (e) { return "Mais le hub n’arrive pas à lire la carte chez tiles.openfreemap.org (" + e + "). Vérifiez l’accès du serveur à Internet."; },
      reduireQ: "Raccourcir la durée ?", reduireTxt: function (l) { return "Raccourcir efface tout de suite ce qui dépasse la nouvelle durée : " + l + ". Rien ne peut être annulé."; }, reduire: "Raccourcir et enregistrer",
      illisible: "Le réglage enregistré est illisible : il reste coupé.",
      rovers: "Calculs sur les rovers", roversD: "positions des rovers, calculées à la lecture",
      demoT: "Mode démonstration", demoD: "bases et rovers fictifs, jamais gardés ni envoyés", demo: "Montrer des bases et des rovers fictifs",
      demoX: "Tant que le hub n’a aucune vraie base ni aucun caster public, Vigie montre une douzaine de bases et une vingtaine de rovers inventés, marqués « fictif », pour voir à quoi ressemble un vrai réseau. Ils ne vont jamais dans la sourcetable, le caster ni un export, et rien n’est écrit en base. Le mode s’éteint tout seul à la première vraie base.",
      demoEtat: function (a, r) { return a ? " En ce moment : il montre les objets fictifs." : " En ce moment : il ne montre rien" + ({ vraie_base: " (une vraie base existe)", caster_public: " (un caster public est configuré)", environnement: " (coupé par la variable MH_MODE_DEMO)" }[r] || "") + "."; },
      demoDefaut: "Allumé par défaut",
      vbsj: "Journal de vbsd", vbsjX: "Le journal de la station virtuelle (VBS) contient la position des rovers.", vbsjL: "Durée du journal (jours)",
      vbsjAide: function (p, m) { return p + " jours proposés, " + m + " au plus ; ce qui dépasse est effacé dans les 30 s."; },
      agec: "Âge des corrections vu par les rovers", agecX: function (h, j) { return "Médiane de chaque heure, par base et pour le VBS, d’après les GGA des rovers. " + h + " heure(s) gardée(s), " + j + " jours au plus ; couper efface cet historique."; },
      rmsg: "Retrait des messages aux rovers", rmsgX: function (j) { return "Garde chaque message envoyé aux rovers et les appareils qui l’ont reçu, pour pouvoir le retirer. Gardé " + j + " jours au plus ; couper efface tout."; },
      traces: "Traces des rovers", tracesX: "Garde un point par minute de la position de chaque rover connecté, pour le détail d’une session, la carte de densité et l’âge des corrections. Coupé, la position ne sert qu’en direct et la session n’en garde qu’un arrondi à 0,1°. Couper ou raccourcir efface tout de suite les points qui dépassent.",
      tracesL: "Durée de la trace (heures)", tracesAide: function (p, m) { return p + " heures proposées, " + m + " au plus (un an)."; },
      tracesGarde: function (n) { return n ? " " + n + (n > 1 ? " points gardés." : " point gardé.") : " Aucun point gardé."; },
      tracesEnv: function (h) { return " Réglé sur la machine (ROVER_TRACK_HOURS = " + h + ") ; ce qui est enregistré ici l’emporte."; },
      bases: "Mesures des bases", basesD: "pour le RINEX et le calcul après coup", rec: "Enregistrement des mesures des bases",
      recX: "Sert au calcul après coup des rovers (levé, vol de drone), à calculer la position des bases sans RTKC Station (une Station calcule la sienne elle-même), et à vérifier une base après un incident. Garde les mesures brutes de chaque base locale ; une base peut être arrêtée seule, dans sa fiche. Un levé absolu reste possible : il garde ses propres mesures. Arrêter n’efface rien : les jours gardés partent à leur date. Baisser le nombre de jours efface ce qui dépasse.",
      recL: "Jours gardés", recAide: function (p, m) { return p + " jours proposés, " + m + " au plus."; },
      recEnv: function (n) { return n > 0 ? " Réglé sur la machine (HUB_ARCHIVE_DAYS = " + n + ") ; ce qui est enregistré ici l’emporte." : ""; },
      recEstime: " Prévoir environ 145 Mo par base et par jour, à peu près moitié moins une fois les heures finies compressées.",
      recPris: function (o, n, j) { return " Place prise : " + o + " pour " + n + (n > 1 ? " bases" : " base") + (j ? ", environ " + j + " par base et par jour" : "") + "."; },
      recNonLue: " Place prise : non lue.", recMenage: function (n) { return " Arrêté : les jours gardés s’effacent au bout de " + n + (n > 1 ? " jours." : " jour."); },
      recSansMenage: " Arrêté sans durée connue : les jours gardés restent jusqu’à ce que vous les effaciez.",
      recArretees: function (l) { return " Bases arrêtées : " + l + "."; }, recArretQ: "Arrêter l’enregistrement ?", recArret: "Arrêter l’enregistrement",
      recArretX: "En 30 secondes environ, plus aucune mesure n’est écrite, sauf celles d’un levé absolu, et les rovers ne peuvent plus demander de RINEX ni de calcul après coup. Les jours déjà gardés ne sont pas effacés maintenant : ils partent à leur date, ou par « Tout effacer ».",
      recReduitQ: "Effacer les jours les plus anciens ?", recReduitX: function (n, de, a) { return "Avec " + n + (n > 1 ? " jours gardés" : " jour gardé") + ", les mesures des bases" + (de ? " enregistrées du " + de + " au " + a : " plus anciennes") + " sont effacées en 30 secondes environ. Rien ne peut être annulé."; }, recReduit: "Allumer et effacer",
      recConfirme: "Cette durée efface des mesures déjà gardées : rien n’a été changé. Relisez la durée, puis confirmez.",
      recSusp: { disk_reserve: "Enregistrement suspendu, disque presque plein", disk_missing: "Enregistrement arrêté, le disque des enregistrements manque", write_error: "Mesures non écrites, le disque refuse l’écriture" },
      recAbsent: ". Rien n’est écrit sur le disque du système. Rebranchez le disque puis relancez le hub ; pour enregistrer ici quand même, éteignez puis rallumez ce réglage.",
      recSuspX: function (l, r, d) { return (l ? " : " + l : "") + "." + (r && d ? " " + d[0] + " libres, le hub en garde " + d[1] + " de réserve." : "") + " Rien n’est effacé. L’écriture reprend seule" + (r ? " dès que la place revient." : " dès que le disque l’accepte."); },
      recDisque: function (k, o) { return " Disque : " + o(k.free_bytes) + " libres, dont " + o(k.reserve_bytes) + " gardés pour le système ; environ " + o(k.per_day_bytes) + " par jour pour toutes les bases" + (k.per_day_estimated ? " (estimation)" : "") + "."; },
      recReste: function (n) { return n === null ? " La durée réglée tient sur ce disque." : " À ce rythme, l’enregistrement s’arrêtera dans " + n + (n > 1 ? " jours." : " jour."); },
      recBesoin: function (b, l) { return " Place nécessaire : " + b + ", disponible : " + l + "."; },
      recTropQ: "La place ne suffira pas", recTropX: function (b, l) { return "Cette durée demande environ " + b + ", le disque en a " + l + " de disponible sans toucher à la réserve du système. L’enregistrement s’arrêtera de lui-même avant la fin, sans rien effacer."; }, recTrop: "Enregistrer quand même",
      recTable: "Place par base", recCols: ["Base", "Par jour", "Jours", "Du", "Au", "Place", ""], recEffacer: "Effacer", recTout: "Tout effacer",
      recEffacerQ: function (mp) { return mp ? "Effacer les mesures gardées de " + mp + " ?" : "Effacer les mesures gardées de toutes les bases ?"; },
      recMfa: "Activez la double authentification dans Compte avant d’effacer des mesures.",
      recEffacerX: function (o, l) { return o + " au plus sont effacés tout de suite et définitivement : mesures des bases, fichiers des levés absolus finis, RINEX et calculs déjà préparés pour les rovers. Les résultats des levés restent, mais ne seront plus recalculés. L’enregistrement, s’il est en marche, continue." + (l ? " Levé en cours, gardé : " + l + "." : ""); },
      recEfface: function (o, l) { return "Mesures effacées : " + o + "." + (l ? " Levé en cours, gardé : " + l + "." : ""); },
      recLeves: function (o) { return " Dont " + o + " de levés absolus, gardés jusqu’à ce que vous les effaciez."; }, recCours: function (l) { return " Levé absolu en cours : " + l + "."; },
      agecTraces: " Demande « Traces des rovers » : sans trace gardée, rien n’est mesuré.",
      carteT: "Cartes", carteD: "fond des cartes de Vigie", fond: "Fond de carte OpenFreeMap",
      fondX: "Routes, villes et relief sous les cartes de Vigie. Allumé, le hub contactera tiles.openfreemap.org pour télécharger les morceaux de carte, puis les gardera en cache sur son disque (30 jours) ; le navigateur ne contacte que le hub. Données © contributeurs OpenStreetMap, carte OpenFreeMap et OpenMapTiles. Éteint, les cartes gardent leur fond dessiné par le hub, sans aucun contact extérieur.",
      rmv: "Deviner le type des rovers", rmvX: "Vitesse, cap, altitude, terre ou mer et type deviné des rovers en cours, calculés à la lecture ; rien n’est gardé.",
      agl: "Hauteur des rovers au-dessus du sol", aglX: function (t) { return "Altitude GGA moins le relief SRTM, à une dizaine de mètres près ; demande « Deviner le type des rovers ». " + t; },
      tuiles: function (n) { return n + " tuile(s) installée(s)."; }, sansTuiles: "Aucun dossier de tuiles sur la machine (MH_SRTM_DIR).", tuilesIll: "Dossier des tuiles illisible.",
      vbsv: "Vigie du VBS", vbsvX: function (n, m) { return "Place les rovers du VBS dans leur cellule avec vbsd. " + n + " décision(s) en mémoire, " + m + " minutes au plus, rien en base ; couper les efface."; },
      meteo: "Météo et ionosphère : réglages dans Réseau",
      alti: "Modèles d’altitude", altiD: "géoïde des bases, relief des rovers",
      geoid: "Altitude des bases au-dessus de la mer", geoidX: "Hauteur ellipsoïdale moins l’ondulation du géoïde ; calculé à la lecture, rien n’est gardé.",
      sansRacine: "Aucun dossier racine des grilles sur la machine (MH_ALTI_DIR) : altitudes sans valeur, avec leur raison.",
      geoide: "Géoïde", autoGeoide: "Automatique : RAF20 (France), RAC23 (Corse), outre-mer, sinon EGM2008", grille: "Grille de l’administrateur (fichier .tif, .tiff ou .gtx)",
      relief: "Relief (hauteur des rovers au-dessus du sol)", autoRelief: "Automatique : IGN, sinon Copernicus GLO-30, GLO-90, sinon SRTM",
      roverGeoid: "Géoïde supposé de l’altitude GGA quand la séparation manque",
      roverChoix: { relief: "le géoïde du relief (comportement d’origine)", egm96: "EGM96 (beaucoup de récepteurs)", egm2008: "EGM2008", ellipsoide: "aucun : l’altitude GGA est déjà au-dessus de l’ellipsoïde" },
      dossiers: [["geoid", "Dossier des géoïdes"], ["ign", "Dossier du relief IGN"], ["glo30", "Dossier Copernicus GLO-30"], ["glo90", "Dossier Copernicus GLO-90"], ["srtm", "Dossier SRTM"]],
      parEnv: "réglé sur la machine (MH_SRTM_DIR)", absente: " (grille absente)", pasDossier: " (pas de dossier)", dalles: function (n) { return " (" + n + " dalle(s))"; },
      grilles: "Géoïde", zone: "Zone", hauteur: "Altitude obtenue", fichier: "Grille", presente: "présente", absenteE: "absente", sources: "Sources : ",
      aucuneSource: "Aucun modèle actif pour l’instant.",
      durees: "Durées appliquées", dureesD: function (o) { return o === "reglage" ? "réglé ici" : "valeur par défaut"; },
      dIdent: "Adresses de connexion, sessions, blocages, appairages clos, journal de modération", dAlertes: "Alertes jamais résolues", dSeries: "Mesures et séries, sessions des rovers",
      dLong: "Sessions des bases, alertes résolues, signalements fermés", jours: function (n) { return n + " jours"; }, nonPurge: "non purgées : RETENTION_DAYS invalide",
      dDemarrage: "Durée des mesures au démarrage (RETENTION_DAYS)", ramenee: function (n) { return " — ramenée à " + n; },
      mouvement: "Mouvement des bases", posb: "Positions journalières des bases",
      posbX: "Une position par jour et par base (médiane), pour mesurer le mouvement des bases ; 120 jours au moins, car c’est la durée minimale pour mesurer un mouvement.",
      posbAide: function (a, b, d) { return "De " + a + " à " + b + " jours (" + d + " par défaut)."; }, posbEntier: "Un nombre entier de jours.",
      posbGarde: function (n, j) { return n ? n + (n > 1 ? " positions gardées" : " position gardée") + (j ? ", la plus ancienne du " + j : "") + "." : "Aucune position gardée pour l’instant."; },
      posbDetail: function (n) { return n === null || n === undefined ? " Détail des positions : non purgé." : " Détail des positions (avant la médiane) : " + n + " jours."; }
    },
    en: {
      titre: "Data", desc: "The hub keeps some data to run the network. This page lists optional data collection and retention periods.",
      gardees: "Data kept", rien: "no setting is on here", allumes: function (n) { return n + (n > 1 ? " settings on" : " setting on"); },
      garde: "Statistics, alert deliveries and logs", journalAcces: "Connection log", totaux: "Daily totals", journalDns: "DNS log", demandesIa: "AI assistant requests",
      bilan: function (n) { return "Data with an identifier is kept for up to " + n + " days."; },
      pasLu: "Some settings could not be read.",
      active: "on", coupe: "off", deuxPoints: ": ", parDefaut: "Off by default", perso: " Personal data: if you turn it on, say so in your privacy policy.",
      journal: "Base log", journalX: "Records who approved a base’s reference position and who changed its state (base page, “History”). Turning it off erases what was recorded.",
      prevenir: "Notify the owner", prevenirX: "Allows an email to the owner of a base, by hand or on an alert. At most one message an hour per base. With an outside weather service, also allows the consent reminder (Network › Weather and ionosphere): one email per owner, at most one every 7 days.",
      duree: "Retention period", dureeX: "Ceiling for everything that carries an identifier: sign-in addresses, base log, alerts, history. Beyond that, it is erased by the purge, every hour.",
      dureeL: "Period (days)", entre: function (m) { return "Between 1 and " + m + " days."; }, auPlus: function (m) { return m + " days at most"; },
      trop: function (v, m) { return v + " days is too long: " + m + " days at most."; }, pasNombre: function (m) { return "A whole number of days, between 1 and " + m + "."; },
      tropH: function (v, m) { return v + " hours is too long: " + m + " hours at most."; }, pasNombreH: function (m) { return "A whole number of hours, between 1 and " + m + "."; },
      neChangePas: "What does not change", ncp: ["Broadcasting to rovers", "Recorded base measurements (they have their own period, below)", "Ongoing alerts, always shown", "The last 24 hours, always shown"],
      aucun: "Switches apply as soon as you click. No duration or address to save.", changements: function (n) { return n + (n > 1 ? " changes to save." : " change to save."); },
      enregistrer: "Save", enregistre: "Settings saved.", efface: function (n) { return " " + n + " row(s) erased."; },
      seulAdmin: "Only an administrator can change these settings.",
      couperQ: "Turn this setting off?", couperTxt: function (l) { return "Turning it off erases what it kept: " + l + ". This cannot be undone."; }, couper: "Turn off and erase",
      bascule: function (n, on) { return n + (on ? ": on." : ": off."); }, champAvant: function (n, c, e) { return n + " has not changed. First correct “" + c + "”: " + e; },
      fondInjoignable: function (e) { return "But the hub cannot read the map from tiles.openfreemap.org (" + e + "). Check that the server can reach the Internet."; },
      reduireQ: "Shorten the period?", reduireTxt: function (l) { return "Shortening erases at once what is older than the new period: " + l + ". This cannot be undone."; }, reduire: "Shorten and save",
      illisible: "The saved setting is unreadable: it stays off.",
      rovers: "Rover calculations", roversD: "rover positions, computed when read",
      demoT: "Demo mode", demoD: "made-up bases and rovers, never kept or sent", demo: "Show made-up bases and rovers",
      demoX: "As long as the hub has no real base and no public caster, Vigie shows a dozen made-up bases and about twenty made-up rovers, marked “demo”, to show what a real network looks like. They never go into the sourcetable, the caster or an export, and nothing is written to the database. The mode turns itself off at the first real base.",
      demoEtat: function (a, r) { return a ? " Right now: it shows the made-up objects." : " Right now: it shows nothing" + ({ vraie_base: " (a real base exists)", caster_public: " (a public caster is set up)", environnement: " (turned off by the MH_MODE_DEMO variable)" }[r] || "") + "."; },
      demoDefaut: "On by default",
      vbsj: "vbsd log", vbsjX: "The log of the virtual station (VBS) holds the position of rovers.", vbsjL: "Log period (days)",
      vbsjAide: function (p, m) { return p + " days suggested, " + m + " at most; anything older is erased within 30 s."; },
      agec: "Correction age seen by rovers", agecX: function (h, j) { return "Hourly median, per base and for the VBS, from rover GGA. " + h + " hour(s) kept, " + j + " days at most; turning off erases this history."; },
      rmsg: "Withdrawing rover messages", rmsgX: function (j) { return "Keeps each message sent to rovers and the devices that received it, so it can be withdrawn. Kept " + j + " days at most; turning off erases everything."; },
      traces: "Rover tracks", tracesX: "Keeps one point a minute of the position of each connected rover, for session details, the density map and the correction age. When off, the position is only used live and the session keeps only a value rounded to 0.1°. Turning off or shortening erases the points beyond it at once.",
      tracesL: "Track period (hours)", tracesAide: function (p, m) { return p + " hours suggested, " + m + " at most (one year)."; },
      tracesGarde: function (n) { return n ? " " + n + (n > 1 ? " points kept." : " point kept.") : " No point kept."; },
      tracesEnv: function (h) { return " Set on the machine (ROVER_TRACK_HOURS = " + h + "); what is saved here takes precedence."; },
      bases: "Base measurements", basesD: "for RINEX and post-processing", rec: "Recording of base measurements",
      recX: "Used for post-processing by rovers (survey, drone flight), to compute the position of bases without RTKC Station (a Station computes its own), and to check a base after an incident. Keeps the raw measurements of each local base; a single base can be stopped on its page. An absolute survey remains possible: it keeps its own measurements. Stopping erases nothing: kept days go on their date. Lowering the number of days erases what is older.",
      recL: "Days kept", recAide: function (p, m) { return p + " days suggested, " + m + " at most."; },
      recEnv: function (n) { return n > 0 ? " Set on the machine (HUB_ARCHIVE_DAYS = " + n + "); what is saved here takes precedence." : ""; },
      recEstime: " Allow about 145 MB per base per day, roughly half once finished hours are compressed.",
      recPris: function (o, n, j) { return " Space used: " + o + " for " + n + (n === 1 ? " base" : " bases") + (j ? ", about " + j + " per base per day" : "") + "."; },
      recNonLue: " Space used: could not be read.", recMenage: function (n) { return " Stopped: the days kept are erased after " + n + (n === 1 ? " day." : " days."); },
      recSansMenage: " Stopped with no known period: the days kept stay until you erase them.",
      recArretees: function (l) { return " Stopped bases: " + l + "."; }, recArretQ: "Stop recording?", recArret: "Stop recording",
      recArretX: "Within about 30 seconds, no more measurements are written, except those of an absolute survey, and rovers can no longer ask for RINEX or post-processing. Days already kept are not erased now: they go on their date, or with “Erase all”.",
      recReduitQ: "Erase the oldest days?", recReduitX: function (n, de, a) { return "With " + n + (n === 1 ? " day kept" : " days kept") + ", " + (de ? "base measurements recorded from " + de + " to " + a : "older base measurements") + " are erased within about 30 seconds. This cannot be undone."; }, recReduit: "Turn on and erase",
      recConfirme: "This period erases measurements already kept: nothing was changed. Check the period, then confirm.",
      recSusp: { disk_reserve: "Recording suspended, disk almost full", disk_missing: "Recording stopped, the recordings disk is missing", write_error: "Measurements not written, the disk refuses writes" },
      recAbsent: ". Nothing is written on the system disk. Plug the disk back in and restart the hub; to record here anyway, turn this setting off and on again.",
      recSuspX: function (l, r, d) { return (l ? ": " + l : "") + "." + (r && d ? " " + d[0] + " free, the hub keeps " + d[1] + " in reserve." : "") + " Nothing is erased. Writing resumes by itself" + (r ? " as soon as space is available again." : " as soon as the disk accepts it."); },
      recDisque: function (k, o) { return " Disk: " + o(k.free_bytes) + " free, of which " + o(k.reserve_bytes) + " kept for the system; about " + o(k.per_day_bytes) + " per day for all bases" + (k.per_day_estimated ? " (estimate)" : "") + "."; },
      recReste: function (n) { return n === null ? " The set number of days fits on this disk." : " At this rate, recording will stop in " + n + (n === 1 ? " day." : " days."); },
      recBesoin: function (b, l) { return " Space needed: " + b + ", available: " + l + "."; },
      recTropQ: "There will not be enough space", recTropX: function (b, l) { return "This many days needs about " + b + "; the disk has " + l + " available without using the system reserve. Recording will stop by itself before the end, without erasing anything."; }, recTrop: "Record anyway",
      recTable: "Space per base", recCols: ["Base", "Per day", "Days", "From", "To", "Space", ""], recEffacer: "Erase", recTout: "Erase all",
      recEffacerQ: function (mp) { return mp ? "Erase the measurements kept for " + mp + "?" : "Erase the measurements kept for all bases?"; },
      recMfa: "Enable two-factor authentication in Account before erasing measurements.",
      recEffacerX: function (o, l) { return "Up to " + o + " are erased now, for good: base measurements, files of finished absolute surveys, and the RINEX and results already prepared for rovers. Survey results stay, but will not be computed again. Recording, if on, continues." + (l ? " Survey in progress, kept: " + l + "." : ""); },
      recEfface: function (o, l) { return "Measurements erased: " + o + "." + (l ? " Survey in progress, kept: " + l + "." : ""); },
      recLeves: function (o) { return " Including " + o + " from absolute surveys, kept until you erase them."; }, recCours: function (l) { return " Absolute survey in progress: " + l + "."; },
      agecTraces: " Needs “Rover tracks”: with no track kept, nothing is measured.",
      carteT: "Maps", carteD: "background of the Vigie maps", fond: "OpenFreeMap background map",
      fondX: "Roads, towns and terrain under the Vigie maps. When on, the hub will contact tiles.openfreemap.org to download map pieces, then keep them in a cache on its disk (30 days); the browser only contacts the hub. Data © OpenStreetMap contributors, map by OpenFreeMap and OpenMapTiles. When off, the maps keep the background drawn by the hub, with no outside contact.",
      rmv: "Guess rover type", rmvX: "Speed, heading, altitude, land or sea and guessed type of current rovers, computed when read; nothing is kept.",
      agl: "Rover height above ground", aglX: function (t) { return "GGA altitude minus SRTM terrain, within about ten metres; needs “Guess rover type”. " + t; },
      tuiles: function (n) { return n + " tile(s) installed."; }, sansTuiles: "No tile folder on the machine (MH_SRTM_DIR).", tuilesIll: "Tile folder unreadable.",
      vbsv: "VBS watch", vbsvX: function (n, m) { return "Places VBS rovers in their cell with vbsd. " + n + " decision(s) in memory, " + m + " minutes at most, nothing in the database; turning off erases them."; },
      meteo: "Weather and ionosphere: settings under Network",
      alti: "Altitude models", altiD: "base geoid, rover terrain",
      geoid: "Base altitude above sea level", geoidX: "Ellipsoidal height minus geoid undulation; computed when read, nothing is kept.",
      sansRacine: "No grid root folder on the machine (MH_ALTI_DIR): altitudes without value, with their reason.",
      geoide: "Geoid", autoGeoide: "Automatic: RAF20 (France), RAC23 (Corsica), overseas, else EGM2008", grille: "Administrator grid (.tif, .tiff or .gtx file)",
      relief: "Terrain (rover height above ground)", autoRelief: "Automatic: IGN, else Copernicus GLO-30, GLO-90, else SRTM",
      roverGeoid: "Geoid assumed for GGA altitude when the separation is missing",
      roverChoix: { relief: "the terrain geoid (original behaviour)", egm96: "EGM96 (many receivers)", egm2008: "EGM2008", ellipsoide: "none: GGA altitude is already above the ellipsoid" },
      dossiers: [["geoid", "Geoid folder"], ["ign", "IGN terrain folder"], ["glo30", "Copernicus GLO-30 folder"], ["glo90", "Copernicus GLO-90 folder"], ["srtm", "SRTM folder"]],
      parEnv: "set on the machine (MH_SRTM_DIR)", absente: " (grid missing)", pasDossier: " (no folder)", dalles: function (n) { return " (" + n + " tile(s))"; },
      grilles: "Geoid", zone: "Area", hauteur: "Resulting height", fichier: "Grid", presente: "present", absenteE: "missing", sources: "Sources: ",
      aucuneSource: "No active model for now.",
      durees: "Periods applied", dureesD: function (o) { return o === "reglage" ? "set here" : "default value"; },
      dIdent: "Sign-in addresses, sessions, blocks, closed pairings, moderation log", dAlertes: "Alerts never resolved", dSeries: "Measurements and series, rover sessions",
      dLong: "Base sessions, resolved alerts, closed reports", jours: function (n) { return n + " days"; }, nonPurge: "not purged: RETENTION_DAYS invalid",
      dDemarrage: "Measurement period at start-up (RETENTION_DAYS)", ramenee: function (n) { return " — brought down to " + n; },
      mouvement: "Base movement", posb: "Daily positions of the bases",
      posbX: "One position per day and per base (median), to measure how the bases move; 120 days at least, the shortest period that can measure a movement.",
      posbAide: function (a, b, d) { return "From " + a + " to " + b + " days (" + d + " by default)."; }, posbEntier: "A whole number of days.",
      posbGarde: function (n, j) { return n ? n + (n > 1 ? " positions kept" : " position kept") + (j ? ", the oldest from " + j : "") + "." : "No position kept yet."; },
      posbDetail: function (n) { return n === null || n === undefined ? " Position detail: not purged." : " Position detail (before the median): " + n + " days."; }
    }
  };
  // Titres anglais des collectes connues (le hub les donne en français).
  var COLLECTES_EN = {
    disponibilite: ["Base availability per quarter hour", "for each base in service and each quarter hour: number of readings and readings where it was broadcasting (no personal data)"],
    rovers_distincts: ["Distinct rovers over 30 days", "for each day and each base served: a fingerprint of each rover (salted SHA-256 of its address and device account; nothing in clear); the salt changes each time it is turned off"],
    rtcm: ["RTCM messages by type", "for each base followed by quality control and each hour: number and bytes of each message type, and observed duration (no personal data)"],
    ssr_ecarts: ["SSR source differences per minute", "for each SSR source compared with the combined one and each minute: radial, along-track, cross-track and clock differences (no personal data)"]
  };

  // Textes des modèles d'altitude écrits en français par le hub (src/geoide.c, src/relief.c,
  // src/routes_rovers_mouvement.c) : traduits ici pour la page anglaise (décision du propriétaire :
  // les messages du hub sont traduits). Ce qui n'est pas dans la liste reste tel quel.
  var ALTI_EN = {
    "France continentale": "Mainland France", "France continentale (grille de 2018)": "Mainland France (2018 grid)", "Corse": "Corsica",
    "La Réunion": "Réunion", "Guyane": "French Guiana", "Monde (grille de 2,5′)": "World (2.5′ grid)", "Monde (grille de 15′)": "World (15′ grid)",
    "Grille de l'administrateur": "Administrator's grid", "celle de la grille": "the grid's own", "celui de la grille de l'administrateur": "that of the administrator's grid",
    "celle de la grille de l'administrateur": "that of the administrator's grid",
    "grille fournie par l'administrateur du hub (source et licence : voir sa documentation)": "grid supplied by the hub administrator (source and licence: see its documentation)",
    "Automatique (IGN, puis GLO-30, GLO-90, SRTM)": "Automatic (IGN, then GLO-30, GLO-90, SRTM)", "selon la source": "depends on the source",
    "IGN RGE ALTI ou BD ALTI": "IGN RGE ALTI or BD ALTI", "MNT (sol nu)": "DTM (bare ground)", "MNS (surface : arbres, toits)": "DSM (surface: trees, roofs)",
    "MNS (surface, an 2000)": "DSM (surface, year 2000)", "Licence Ouverte Etalab 2.0": "Etalab Open Licence 2.0",
    "licence Copernicus DEM GLO-30 (gratuite, usage commercial permis)": "Copernicus DEM GLO-30 licence (free, commercial use allowed)",
    "licence Copernicus DEM GLO-90 (libre)": "Copernicus DEM GLO-90 licence (open)", "domaine public (NASA/USGS)": "public domain (NASA/USGS)",
    "IGN – RGE ALTI® / BD ALTI® (Lambert-93, NGF-IGN69) – Licence Ouverte Etalab 2.0": "IGN – RGE ALTI® / BD ALTI® (Lambert-93, NGF-IGN69) – Etalab Open Licence 2.0",
    "SRTM data courtesy of the U.S. Geological Survey ; Europe : produced using Copernicus data and information funded by the European Union - EU-DEM layers ; Terrain Tiles : Mapzen, AWS Open Data":
      "SRTM data courtesy of the U.S. Geological Survey; Europe: produced using Copernicus data and information funded by the European Union - EU-DEM layers; Terrain Tiles: Mapzen, AWS Open Data"
  };
  function alti(s, lg) {
    if (lg !== "en" || typeof s !== "string") { return s; }
    if (Object.prototype.hasOwnProperty.call(ALTI_EN, s)) { return ALTI_EN[s]; }
    var m = /^IGN – grille (\S+) \(géodésie, conversion PROJ-data\) – Licence Ouverte Etalab 2\.0$/.exec(s);
    if (m) { return "IGN – " + m[1] + " grid (geodesy, PROJ-data conversion) – Etalab Open Licence 2.0"; }
    m = /^NGA – (\S+), domaine public \(grille PROJ-data (\S+)\)$/.exec(s);
    if (m) { return "NGA – " + m[1] + ", public domain (PROJ-data grid " + m[2] + ")"; }
    return s;
  }
  // Un interrupteur agit dès le clic (rien à enregistrer ensuite). « bascules » ne porte la valeur voulue
  // (clé → vrai ou faux) que le temps de vérifier les champs et de fabriquer la requête.
  var bascules = {};
  var focusApres = null;
  var enCours = false;

  function val(cle, hub) { return Object.prototype.hasOwnProperty.call(bascules, cle) && bascules[cle] !== !!hub ? bascules[cle] : !!hub; }
  function admin(d) { return d.me && d.me.role === "admin"; }

  // Réglages de la page : chacun dit sa route, ses interrupteurs et ses champs, et fabrique le corps du PUT.
  function reglages(d, x, lg) {
    var r = [];
    var bs = d.basesSettings;
    if (bs) {
      r.push({ groupe: "principal", route: "/api/v1/bases-settings", cle: "bs.journal", titre: x.journal, texte: x.journalX, hub: bs.journal, efface: true, ill: bs.setting_unreadable,
        corps: function () { return { journal: val("bs.journal", bs.journal), notify_owner: val("bs.notify", bs.notify_owner) }; } });
      r.push({ groupe: "principal", route: "/api/v1/bases-settings", cle: "bs.notify", titre: x.prevenir, texte: x.prevenirX, hub: bs.notify_owner, efface: true,
        corps: function () { return { journal: val("bs.journal", bs.journal), notify_owner: val("bs.notify", bs.notify_owner) }; } });
    }
    ((d.collectes && d.collectes.collectes) || []).forEach(function (c) {
      var en = lg === "en" && COLLECTES_EN[c.name];
      var cle = "col." + c.name;
      r.push({ groupe: "principal", route: "/api/v1/collectes/" + encodeURIComponent(c.name), cle: cle, titre: Vigie.esc(en ? en[0] : c.title),
        texte: Vigie.esc(en ? en[1] : c.detail) + (c.personal ? (/[.!]$/.test(en ? en[1] : c.detail || "") ? "" : ".") + x.perso : ""), hub: c.enabled, efface: true,
        corps: function () { return { enabled: val(cle, c.enabled) }; } });
    });
    var simple = function (groupe, cle, route, o, titre, texte, efface) {
      if (!o) { return; }
      r.push({ groupe: groupe, route: route, cle: cle, titre: titre, texte: texte, hub: o.enabled, efface: efface, ill: o.setting_unreadable,
        corps: function () { return { enabled: val(cle, o.enabled) }; } });
    };
    var vj = d.vbsj;
    if (vj) {
      r.push({ groupe: "rovers", route: "/api/v1/vbs/journal/settings", cle: "vbsj", titre: x.vbsj, texte: x.vbsjX + x.perso, hub: vj.enabled, efface: true, ill: vj.setting_unreadable,
        champs: [{ id: "sd-vbsj", libelle: x.vbsjL, hub: vj.days, aide: x.vbsjAide(vj.proposed_days, vj.max_days), entier: [1, vj.max_days] }],
        corps: function () { return { enabled: val("vbsj", vj.enabled), days: Number(S.brouillon("sd-vbsj", vj.days)) }; } });
    }
    // Mode démonstration : allumé par défaut, comme le fond de carte (les deux exceptions de la page).
    if (d.demo) {
      r.push({ groupe: "demo", route: "/api/v1/demo/settings", cle: "demo", titre: x.demo, texte: x.demoX + x.demoEtat(d.demo.active, d.demo.reason), hub: d.demo.enabled,
        ill: false, etq: x.demoDefaut, corps: function () { return { enabled: val("demo", d.demo.enabled) }; } });
    }
    // Traces des rovers (aucune gardée par défaut) : interrupteur et durée en heures ; coupé, le hub
    // enregistre 0 et efface les points gardés.
    var tr = d.traces;
    if (tr) {
      var trH = tr.enabled ? tr.hours : tr.proposed_hours;
      r.push({ groupe: "rovers", route: "/api/v1/rovers/tracks/settings", cle: "traces", titre: x.traces,
        texte: x.tracesX + (tr.origin === "environnement" && tr.environment_hours !== null && tr.environment_hours !== undefined ? x.tracesEnv(tr.environment_hours) : "") +
          x.tracesGarde(tr.points_kept) + x.perso, hub: tr.enabled, efface: true, ill: tr.setting_unreadable,
        champs: [{ id: "sd-traces", libelle: x.tracesL, hub: trH, aide: x.tracesAide(tr.proposed_hours, tr.max_hours), entier: [1, tr.max_hours], heures: true, sansEffetCoupe: true }],
        corps: function () { return val("traces", tr.enabled) ? { enabled: true, hours: Number(S.brouillon("sd-traces", trH)) } : { enabled: false }; },
        // Durée raccourcie alors que des traces sont gardées : ce qui dépasse est effacé, confirmation d'abord.
        reduit: function () { return tr.enabled && val("traces", tr.enabled) && Number(S.brouillon("sd-traces", trH)) < tr.hours; } });
    }
    // Mesures des bases (arrêté par défaut) : couper n'efface rien, les jours gardés partent à leur date.
    var rc = d.rec;
    if (rc) {
      var rcJ = rc.enabled ? rc.days : rc.kept_days || rc.proposed_days, us = rc.usage, clos = us ? us.bases.filter(function (b) { return b.bytes_per_day; }) : [];
      var moy = clos.length ? clos.reduce(function (n, b) { return n + b.bytes_per_day; }, 0) / clos.length : 0;
      // Place non lue : la confirmation est demandée quand même. Le hub refuse une perte non confirmée.
      var limite = function (n) { return Math.floor(Date.now() / 864e5) * 864e5 - n * 864e5; };
      var perd = function (n) { return (!rc.enabled || n < rc.days) && (!us || (!!us.first_day && Date.parse(us.first_day + "T00:00:00Z") < limite(n))); };
      var perte = function () {
        var j = function (t) { return S.jourMois(new Date(t), lg) + " " + new Date(t).getFullYear(); }, n = saisi();
        return us ? x.recReduitX(n, j(us.first_day + "T00:00:00"), j(new Date(limite(n + 1)).toISOString().slice(0, 10) + "T00:00:00")) : x.recReduitX(n);
      };
      var saisi = function () { return Number(S.brouillon("sd-rec", rcJ)); };
      // Place : ce que demandent les jours choisis, et ce que le disque peut donner (jours déjà gardés compris).
      var dk = rc.disk && rc.disk.per_day_bytes ? rc.disk : null, oct = function (o) { return S.octets(o, lg); };
      var besoin = function () { return saisi() * dk.per_day_bytes; }, dispo = dk ? Math.max(0, dk.free_bytes - dk.reserve_bytes) + (us ? us.bytes - (us.survey_bytes || 0) : 0) : 0;
      var trop = function () { return !!dk && besoin() > dispo; };
      r.push({ groupe: "bases", route: "/api/v1/bases-recording", cle: "rec", titre: x.rec, hub: rc.enabled, ill: rc.setting_unreadable,
        texte: x.recX + (rc.origin === "environnement" ? x.recEnv(rc.environment_days) : "") + (moy ? "" : x.recEstime) +
          (!us ? x.recNonLue : us.bytes ? x.recPris(S.octets(us.bytes, lg), us.bases.length, moy ? S.octets(moy, lg) : "") : "") +
          (us && us.survey_bytes ? x.recLeves(S.octets(us.survey_bytes, lg)) : "") + (nomsLeves(rc) ? x.recCours(Vigie.esc(nomsLeves(rc))) : "") +
          (!rc.enabled && us && us.bytes > (us.survey_bytes || 0) ? rc.kept_days > 0 ? x.recMenage(rc.kept_days) : x.recSansMenage : "") +
          (rc.stopped_bases.length ? x.recArretees(Vigie.esc(rc.stopped_bases.join(", "))) : "") + (dk ? x.recDisque(dk, oct) + (rc.enabled ? x.recReste(dk.days_left) : "") : ""),
        avis: (rc.suspended || []).map(function (s) {
          var k = rc.disk;
          return S.message("err", "<span><b>" + x.recSusp[s.reason] + "</b>" + (s.reason === "disk_missing" ? x.recAbsent : x.recSuspX(s.bases ? Vigie.esc(s.bases.join(", ")) : "", s.reason === "disk_reserve", k && [S.octets(k.free_bytes, lg), S.octets(k.reserve_bytes, lg)])) + "</span>");
        }).join(""),
        champs: [{ id: "sd-rec", libelle: x.recL, hub: rcJ, aide: x.recAide(rc.proposed_days, rc.max_days) + (dk && saisi() > 0 ? x.recBesoin(oct(besoin()), oct(dispo)) : ""), entier: [1, rc.max_days], sansEffetCoupe: true }],
        corps: function () { return val("rec", rc.enabled) ? { enabled: true, days: saisi(), erase_older: perd(saisi()) } : { enabled: false }; },
        reduit: function () { return rc.enabled && perd(saisi()); }, perte: perte,
        confirmer: function (voulu) { return !voulu ? [x.recArretQ, x.recArretX, x.recArret] : perd(saisi()) ? [x.recReduitQ, perte(), x.recReduit] : trop() ? [x.recTropQ, x.recTropX(oct(besoin()), oct(dispo)), x.recTrop] : null; } });
    }
    simple("rovers", "agec", "/api/v1/stats/corrections-age/settings", d.agec, x.agec, d.agec && x.agecX(d.agec.hours_kept, d.agec.retention_days) + (tr && !tr.enabled ? x.agecTraces : ""), true);
    simple("rovers", "rmsg", "/api/v1/rover-messages/settings", d.rmsg, x.rmsg, d.rmsg && x.rmsgX(d.rmsg.retention_days), true);
    simple("rovers", "rmv", "/api/v1/rovers/motion/settings", d.rmv, x.rmv, x.rmvX + x.perso, false);
    simple("carte", "fond", "/api/v1/fond-carte/settings", d.fond, x.fond, x.fondX, false);
    var rf = r[r.length - 1];
    if (rf && rf.cle === "fond") { rf.controle = function (api) { return verifierFond(api, x); }; if (d.fond.default_enabled) { rf.etq = x.demoDefaut; } }
    if (d.agl) {
      var t = d.agl.dir_configured ? (d.agl.tiles === null || d.agl.tiles === undefined ? x.tuilesIll : x.tuiles(d.agl.tiles)) : x.sansTuiles;
      simple("rovers", "agl", "/api/v1/rovers/agl/settings", d.agl, x.agl, Vigie.esc(x.aglX(t)) + " " + Vigie.esc(alti(d.agl.credit || "", lg)), false);
    }
    simple("rovers", "vbsv", "/api/v1/vbs/vigie/settings", d.vbsv, x.vbsv, d.vbsv && x.vbsvX(d.vbsv.cache_entries, Math.round(d.vbsv.cache_ttl_s / 60)) + x.perso, true);
    var al = d.alti;
    if (al) {
      var s = al.settings || al.defaults || {};
      var dirs = s.dirs || {};
      var corpsAlti = function () {
        var dd = {};
        x.dossiers.forEach(function (k) {
          if (k[0] === "srtm" && al.srtm_dir_from_env) { return; }
          var v = String(S.brouillon("sd-dir-" + k[0], dirs[k[0]] || "")).trim();
          if (v) { dd[k[0]] = v; }
        });
        var f = String(S.brouillon("sd-grille", s.geoid_custom_file || "")).trim();
        return { geoid_enabled: val("geoid", s.geoid_enabled), geoid_model: S.brouillon("sd-geoide", s.geoid_model || "auto"), geoid_custom_file: f || null,
          relief_source: S.brouillon("sd-relief", s.relief_source || "auto"), rover_geoid: S.brouillon("sd-rgeoid", s.rover_geoid || "relief"), dirs: dd };
      };
      var geo = [["auto", x.autoGeoide]].concat((al.geoid_models || []).map(function (m) { return [m.id, Vigie.esc(alti(m.name, lg) + " — " + alti(m.zone, lg)) + (m.present ? "" : x.absente)]; }));
      var rel = [["auto", x.autoRelief]].concat((al.relief_sources || []).map(function (m) {
        return [m.id, Vigie.esc(alti(m.name, lg) + " — " + alti(m.model, lg)) + (m.tiles === null || m.tiles === undefined ? x.pasDossier : x.dalles(m.tiles))];
      }));
      var rg = (al.rover_geoid_choices || Object.keys(x.roverChoix)).map(function (k) { return [k, x.roverChoix[k] || Vigie.esc(k)]; });
      r.push({ groupe: "alti", route: "/api/v1/altimetry/settings", cle: "geoid", titre: x.geoid, texte: x.geoidX + (al.root_configured === false ? " " + x.sansRacine : ""), hub: s.geoid_enabled, ill: al.setting_unreadable,
        champs: [{ id: "sd-geoide", libelle: x.geoide, hub: s.geoid_model || "auto", choix: geo }, { id: "sd-grille", libelle: x.grille, hub: s.geoid_custom_file || "" },
          { id: "sd-relief", libelle: x.relief, hub: s.relief_source || "auto", choix: rel }, { id: "sd-rgeoid", libelle: x.roverGeoid, hub: s.rover_geoid || "relief", choix: rg }]
          .concat(x.dossiers.map(function (k) {
            return { id: "sd-dir-" + k[0], libelle: k[1], hub: dirs[k[0]] || "", fige: k[0] === "srtm" && al.srtm_dir_from_env, aide: k[0] === "srtm" && al.srtm_dir_from_env ? x.parEnv : null };
          })), corps: corpsAlti });
    }
    return r;
  }

  // Valeur d'un champ et son erreur (null si elle est bonne).
  function erreurChamp(c, v, x) {
    var s = String(v).trim();
    if (c.entier) {
      // Unité du champ : jours, ou heures (traces des rovers).
      var pas = c.heures ? x.pasNombreH : x.pasNombre, trop = c.heures ? x.tropH : x.trop;
      if (!/^\d+$/.test(s)) { return pas(c.entier[1]); }
      var n = Number(s);
      if (n > c.entier[1]) { return trop(n, c.entier[1]); }
      return n < c.entier[0] ? pas(c.entier[1]) : null;
    }
    if (c.entierSeul) { return /^\d+$/.test(s) ? null : x.posbEntier; }
    return null;
  }
  function champHtml(c, x, ok) {
    var v = S.brouillon(c.id, c.hub);
    var err = erreurChamp(c, v, x);
    return S.champ(c.id, c.libelle, v, { aide: err || c.aide, etat: err ? "bad" : S.modifie(c.id, c.hub),
      attrs: (err ? ' aria-invalid="true"' : "") + (ok && !c.fige ? "" : " disabled"), choix: c.choix, valeurs: !!c.choix });
  }
  // Interrupteur (role=img) ; actionnable pour un administrateur : role=switch,
  // aria-checked et tabindex seulement, même balise, classes et style (quatrième amendement du protocole).
  function bascule(o, x, ok) {
    var on = val(o.cle, o.hub);
    // data-sw : clé du réglage, lue puis retirée par brancher (liaison par identifiant, jamais par position).
    return '<span role="' + (ok ? "switch" : "img") + '"' + (ok ? ' tabindex="0" aria-checked="' + on + '" data-sw="' + Vigie.esc(o.cle) + '"' : "") + ' aria-label="' + o.titre + x.deuxPoints + (on ? x.active : x.coupe) +
      '" style="position:relative;display:inline-block;width:38px;height:22px;border-radius:11px;flex:none;background:var(--' + (on ? "ok" : "line") + ')' +
      '"><span style="position:absolute;top:3px;left:' + (on ? 19 : 3) + "px;width:16px;height:16px;border-radius:50%;background:var(--" + (on ? "bg" : "mut") + ')"></span></span>';
  }
  function rangee(o, x, ok) {
    return '<div class="reg option-donnees"><span class="etat-option">' + (val(o.cle, o.hub) ? x.active : x.coupe) + bascule(o, x, ok) + '</span><div style="flex:1 1 auto;min-width:0"><div class="rgt">' + o.titre + '</div><div class="rgx">' + o.texte +
      (o.ill ? " " + x.illisible : "") + "</div>" + (o.avis || "") + S.annonce("sw." + o.cle) + (o.champs ? '<div class="fg" style="margin-top:12px;max-width:' + (o.champs.length > 1 ? "640px" : "320px") + '">' +
      o.champs.map(function (c) { return champHtml(c, x, ok); }).join("") + "</div>" : "") + '</div><span class="etq" style="flex:none">' + (o.etq || x.parDefaut) + "</span></div>";
  }
  function champDuree(d) {
    var c = d.conservation;
    // Identifiant du champ repris (f990657).
    return c ? { id: "f990657", hub: c.days, entier: [1, c.max_days] } : null;
  }
  // Positions journalières des bases (partie ajoutée) : champ en jours ; seul le format est vérifié
  // ici, les bornes (min_days, max_days) sont celles du hub, qui refuse en 400 avec son message.
  function champPositions(d, x) {
    var p = d.posb;
    return p ? { id: "sd-posb", hub: p.days, entierSeul: true, aide: x.posbAide(p.min_days, p.max_days, p.default_days) } : null;
  }
  // Champ modifié et à enregistrer. « sansEffetCoupe » : réglage coupé, le hub ne garde pas ce champ ; la
  // valeur tapée sert quand on allume l'interrupteur, elle n'est donc pas comptée.
  function champCompte(o, c) { return !!S.modifie(c.id, c.hub) && !(c.sansEffetCoupe && !o.hub); }
  // Fond de carte allumé : le hub joint-il OpenFreeMap ? Sinon la raison est dite ici, pas seulement
  // dans la console du navigateur.
  function verifierFond(api, x) {
    return api("/carte-fond/styles/dark").then(function () { return null; }, function (e) { return x.fondInjoignable(e && e.message ? e.message : String(e)); });
  }
  function changements(d, rs) {
    var n = 0;
    rs.forEach(function (o) {
      (o.champs || []).forEach(function (c) { if (champCompte(o, c)) { n += 1; } });
    });
    var du = champDuree(d);
    if (du && S.modifie(du.id, du.hub)) { n += 1; }
    var cp = champPositions(d, T.fr);
    if (cp && S.modifie(cp.id, cp.hub)) { n += 1; }
    return n;
  }

  // Bases dont un levé absolu est en cours.
  function nomsLeves(rc, mp) {
    return (rc.surveys_running || []).map(function (l) { return l.mountpoint; }).filter(function (b, i, t) { return t.indexOf(b) === i && (!mp || b === mp); }).join(", ");
  }
  // Place prise par base, la plus grande d'abord, et l'effacement (administrateur).
  function mesuresHtml(rc, x, lg, ok) {
    var us = rc.usage;
    if (!us || !us.bases.length) { return ""; }
    return '<details style="margin-top:14px"' + (us.bases.length <= 12 ? " open" : "") + "><summary>" + x.recTable + '</summary><div class="tbl" style="margin-top:10px;max-height:420px;overflow:auto"><table style="min-width:560px"><thead><tr>' +
      x.recCols.map(function (c) { return "<th>" + c + "</th>"; }).join("") + "</tr></thead><tbody>" + us.bases.slice().sort(function (a, b) { return b.bytes - a.bytes; }).map(function (b) {
        var mp = Vigie.esc(b.mountpoint);
        return '<tr><td><a href="base.html#' + encodeURIComponent(b.mountpoint) + '/rinex" style="color:var(--ink)">' + mp + "</a></td><td>" + (b.bytes_per_day ? S.octets(b.bytes_per_day, lg) : "—") + "</td><td>" + S.nb(b.days, lg) +
          "</td><td>" + (b.first_day || "—") + "</td><td>" + (b.last_day || "—") + "</td><td>" + S.octets(b.bytes, lg) + "</td><td>" +
          (ok ? S.bouton(x.recEffacer, { act: "effacer", donnee: b.mountpoint, attrs: ' aria-label="' + x.recEffacer + " " + mp + '"' }) : "") + "</td></tr>";
      }).join("") + "</tbody></table></div></details>" + (ok ? S.rangee(S.bouton(x.recTout, { act: "effacer", donnee: "" })) : "");
  }

  function contenu(lg, d) {
    var x = T[lg], esc = Vigie.esc, ok = admin(d);
    S.debut();
    var rs = reglages(d, x, lg);
    // Le mode démonstration ne garde rien : il ne compte pas parmi les données gardées.
    var allumes = rs.filter(function (o) { return !!o.hub && o.groupe !== "demo"; }).length;
    var principal = rs.filter(function (o) { return o.groupe === "principal"; }).map(function (o) { return rangee(o, x, ok); }).join("");
    var c = d.conservation, plafond = '';
    if (c) {
      var du = champDuree(d), v = S.brouillon(du.id, du.hub), err = erreurChamp(du, v, x);
      plafond = '<div class="reg duree-donnee"><div style="flex:1 1 auto;min-width:0"><div class="rgt">' + x.duree + '</div><div class="rgx">' + x.dureeX +
        (c.setting_unreadable ? " " + x.illisible : "") + '</div><div class="fg" style="margin-top:12px;max-width:320px">' +
        S.champ(du.id, x.dureeL, v, { aide: err || x.entre(c.max_days), etat: err ? "bad" : S.modifie(du.id, du.hub), attrs: (err ? ' aria-invalid="true"' : "") + (ok ? "" : " disabled") }) +
        '</div></div><span class="etq" style="flex:none">' + x.auPlus(c.max_days) + "</span></div>";
    }
    var groupe = function (g, classe, icone, titre, droite, apres) {
      var l = rs.filter(function (o) { return o.groupe === g; });
      return l.length ? S.panneau(classe, icone, titre, droite, l.map(function (o) { return rangee(o, x, ok); }).join("") + (apres || "")) : "";
    };
    var altiApres = "";
    if (d.alti) {
      var mo = d.alti.geoid_models || [];
      altiApres = (mo.length ? '<div class="tbl" style="margin-top:14px"><table style="min-width:560px"><thead><tr><th>' + x.grilles + "</th><th>" + x.zone + "</th><th>" + x.hauteur + "</th><th>" + x.fichier +
        "</th></tr></thead><tbody>" + mo.map(function (m) {
          return "<tr><td>" + esc(alti(m.name, lg)) + "</td><td>" + esc(alti(m.zone, lg)) + "</td><td>" + esc(alti(m.height_system, lg)) + "</td><td>" + S.etat(m.present ? "ok" : "mut", m.present ? x.presente : x.absenteE) + "</td></tr>";
        }).join("") + "</tbody></table></div>" : "") +
        '<p style="margin:12px 0 0;font-size:12.5px;line-height:1.5;color:var(--mut)">' + ((d.alti.credits || []).length ? x.sources + esc(d.alti.credits.map(function (c) { return alti(c, lg); }).join(" · ")) : x.aucuneSource) + "</p>";
    }
    var durees = "";
    if (c) {
      var jours = function (n) { return '<span class="duree-conservee">' + esc(x.jours(n)) + "</span>"; };
      var serie = function (n) { return c.series_purged ? jours(n) : x.nonPurge; };
      durees = S.panneau("c6", "horloge", x.durees, x.dureesD(c.origin), S.cle(x.dIdent, jours(c.identifiers_days)) + S.cle(x.dAlertes, jours(c.open_alerts_days)) +
        S.cle(x.dSeries, serie(c.series_days)) + S.cle(x.dLong, serie(c.long_days)) +
        S.cle(x.dDemarrage, jours(c.startup_retention_days) + (c.startup_retention_capped ? x.ramenee(c.series_days) : ""), c.startup_retention_capped ? "var(--warnt)" : null));
    }
    var mouvement = "";
    var cp = champPositions(d, x);
    if (cp) {
      var p = d.posb, vp = S.brouillon(cp.id, cp.hub), errp = erreurChamp(cp, vp, x);
      var jp = p.oldest_day ? S.jourMois(new Date(p.oldest_day + "T00:00:00"), lg) + " " + String(p.oldest_day).slice(0, 4) : null;
      mouvement = S.panneau("c6", "horloge", x.mouvement, x.dureesD(p.origin), '<div class="reg duree-donnee"><div style="flex:1 1 auto;min-width:0"><div class="rgt">' +
        x.posb + '</div><div class="rgx">' + x.posbX + (p.setting_unreadable ? " " + x.illisible : "") + " " + esc(x.posbGarde(p.days_kept, jp)) + esc(x.posbDetail(p.detail_days)) +
        '</div><div class="fg" style="margin-top:12px;max-width:320px">' +
        S.champ(cp.id, x.dureeL, vp, { aide: errp || cp.aide, etat: errp ? "bad" : S.modifie(cp.id, cp.hub), attrs: ' type="number" min="' + p.min_days + '" max="' + p.max_days + '" step="1"' +
          (errp ? ' aria-invalid="true"' : "") + (ok ? "" : " disabled") }) +
        '</div></div><span class="etq" style="flex:none">' + x.auPlus(p.max_days) + "</span></div>");
    }
    // Un seul endroit pour les réglages météo : la page Météo et ionosphère (visible même éteinte).
    var meteo = '<section class="p c12"><a href="meteo.html" style="display:inline-flex;align-items:center;min-height:44px;font-size:15px;color:var(--ink);text-decoration:underline;text-underline-offset:3px">' + x.meteo + "</a></section>";
    var n = changements(d, rs);
    var bilan = d.incomplet ? S.bilanPage(x.pasLu) : c && !c.setting_unreadable && typeof c.days === "number" ?
      S.bilanPage(x.bilan(S.nb(c.days, lg)) + (cp && !d.posb.setting_unreadable ? " " + x.mouvement + x.deuxPoints + x.jours(cp.hub) + "." : "")) : "";
    var autres = ok ? '<details id="conservation"><summary>' + x.garde + "</summary>" +
      (d.periodes ? periodes(lg, d.periodes) : '<p role="status">' + (lg === "en" ? "Loading…" : "Chargement…") + "</p>") + "</details>" : "";
    return S.enTete(x.titre, x.desc, "") + bilan + '<div class="g">' +
      '<section class="p c6" data-collectes>' + S.tete("disque", x.gardees, allumes ? x.allumes(allumes) : x.rien) + principal + (ok ? "" : S.message("warn", x.seulAdmin)) + "</section>" +
      S.panneau("c6", "horloge", x.duree, "", plafond + autres + '<details><summary>' + x.neChangePas + '</summary><ul>' +
        x.ncp.map(function (l) { return "<li>" + l + "</li>"; }).join("") + "</ul></details>") + "</div>" +
      S.ajouts(mouvement + durees + (d.rec ? '<div id="enregistrement" class="c12" tabindex="-1">' + groupe("bases", "", "disque", x.bases, x.basesD, mesuresHtml(d.rec, x, lg, ok)) + "</div>" : "") + groupe("rovers", "c12", "personne", x.rovers, x.roversD) +
        groupe("alti", "c12", "fleche", x.alti, x.altiD, altiApres) + groupe("carte", "c6", "oeil", x.carteT, x.carteD) +
        groupe("demo", "c6", "oeil", x.demoT, x.demoD) + meteo) +
      // Barre en dernier : collée au bas de l'écran, elle reste visible d'un bout à l'autre de la page.
      (ok ? '<div class="save save-donnees" style="margin-top:22px"><span style="flex:1 1 auto;font-size:14px;color:var(--ink2)">' + (n ? x.changements(n) : x.aucun) + "</span>" +
        S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "enregistrer", attrs: n ? "" : " disabled" }) + "</div>" + S.annonce("donnees") : "");
  }

  // Le pli fermé ne demande aucune lecture supplémentaire. Au chargement, la
  // coquille assure comme à chaque rendu le remplacement des écouteurs.
  var conservationOuverte = false, lectureDurees = 0;
  // Les trois journaux gardent leur formulaire et leurs confirmations propres.
  function periodes(lg, r) {
    var x = T[lg], dns = r.dns && r.dns.settings;
    function jours(n) { return typeof n === "number" ? x.jours(S.nb(n, lg)) : (lg === "en" ? "Could not read" : "Lecture impossible"); }
    var totaux = r.totaux && r.totaux.enabled === false ? (lg === "en" ? "Off" : "Éteints") : jours(r.totaux && r.totaux.days);
    return S.durees(lg, r) + '<div class="liens-garde">' +
      '<a href="rovers-comptes.html#rc-journal">' + x.journalAcces + " · " + jours(r.journal && r.journal.days) + "</a>" +
      '<a href="rovers-comptes.html#rc-totaux">' + x.totaux + " · " + totaux + "</a>" +
      '<a href="dns-repartition.html#dns-journal">' + x.journalDns + " · " + jours(dns && dns.journal_jours) + "</a>" +
      '<a href="agents.html#ia-garde-carte">' + x.demandesIa + " · " + jours(r.demandesIa && r.demandesIa.days) + "</a></div>";
  }
  function lireDurees(api, me) {
    return Promise.all([S.lireEtat(api, "/api/v1/stats/retention"), S.lireEtat(api, "/api/v1/alert-deliveries/settings"),
      S.lireEtat(api, "/api/v1/rover-access/journal"), S.lireEtat(api, "/api/v1/rover-access/usage-daily"),
      S.lireEtat(api, "/api/v1/dns/repartition/settings"), S.lireEtat(api, "/api/v1/ai/requests/settings")]).then(function (r) {
      return { me: me, garde: r[0], envoisReglage: r[1], journal: r[2], totaux: r[3], dns: r[4], demandesIa: r[5] };
    });
  }
  function brancherConservation(main, d, outils) {
    var pli = main.querySelector("#conservation"), numero = ++lectureDurees, attente = false;
    if (!pli) { return; }
    function ouvrir() {
      conservationOuverte = pli.open;
      if (!pli.open || d.periodes || attente) { return; }
      attente = true;
      function afficher(r) {
        if (numero !== lectureDurees || !pli.isConnected) { return; }
        d.periodes = r;
        outils.rendre();
      }
      lireDurees(outils.api, d.me).then(afficher, function () { afficher({ me: d.me }); });
    }
    pli.addEventListener("toggle", ouvrir);
    if (d.periodes) { S.relierDurees(pli, outils); }
    ouvrir();
  }

  function charger(api) {
    var E = function (c) { return S.lireEtat(api, c); };
    return api("/api/v1/me").then(function (me) {
      return Promise.all([E("/api/v1/bases-settings"), E("/api/v1/collectes"), E("/api/v1/conservation?recording=true"), E("/api/v1/vbs/journal/settings"), E("/api/v1/stats/corrections-age/settings"),
        E("/api/v1/rover-messages/settings"), E("/api/v1/rovers/motion/settings"), E("/api/v1/rovers/agl/settings"), E("/api/v1/vbs/vigie/settings"),
        E("/api/v1/altimetry/settings"), E("/api/v1/conservation/base-positions"), E("/api/v1/demo/settings"),
        E("/api/v1/fond-carte/settings"), E("/api/v1/rovers/tracks/settings"),
        me.role === "admin" && conservationOuverte ? lireDurees(api, me) : null]).then(function (r) {
        // Une erreur autre que 404 laisse la rangée de côté (rien d'inventé) ; elle est dite dans la barre.
        var ok = function (o) { return o && !o.erreur ? o : null; };
        return { me: me, basesSettings: ok(r[0]), collectes: ok(r[1]), conservation: ok(r[2]), vbsj: ok(r[3]), agec: ok(r[4]), rmsg: ok(r[5]), rmv: ok(r[6]), agl: ok(r[7]),
          vbsv: ok(r[8]), alti: ok(r[9]), posb: ok(r[10]), demo: ok(r[11]), fond: ok(r[12]), traces: ok(r[13]),
          rec: (ok(r[2]) || {}).bases_recording || null, periodes: r[14], incomplet: r.some(function (v) { return v && v.erreur; }) };
      });
    });
  }

  // Champs d'un réglage dont l'interrupteur vient d'être cliqué : figés jusqu'à la relecture de la page. Une
  // durée tapée entre-temps serait effacée par cette relecture.
  var figes = [];
  function figer(main) { figes.forEach(function (id) { var c = main.querySelector("#" + id); if (c) { c.disabled = enCours; } }); }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api;
    S.suivre(main, outils);
    if (!admin(d)) { return; }
    brancherConservation(main, d, outils);
    figer(main);
    if (!enCours) { figes = []; }
    var rs = reglages(d, x, lg);
    var sw = main.querySelectorAll('[role="switch"]'), parCle = {};
    sw.forEach(function (el) {
      var cle = el.getAttribute("data-sw");
      parCle[cle] = el;
      el.removeAttribute("data-sw");
      var o = rs.filter(function (k) { return k.cle === cle; })[0];
      if (!o) { console.error("Vigie : interrupteur sans réglage connu, non relié :", cle); return; }
      var basculer = function () { appliquer(o, el); };
      el.addEventListener("click", basculer);
      el.addEventListener("keydown", function (ev) { if (ev.key === " " || ev.key === "Enter") { ev.preventDefault(); basculer(); } });
    });
    if (focusApres !== null && parCle[focusApres]) { parCle[focusApres].focus(); focusApres = null; }
    // Compte des changements et champs refusés, sans réécrire la page à chaque touche.
    var barre = main.querySelector(".save > span"), sauver = main.querySelector(".save button");
    function mettreAJourBarre() {
      if (!barre || !sauver) { return; }
      var n = changements(d, rs);
      barre.textContent = n ? x.changements(n) : x.aucun;
      sauver.disabled = !n || sauver.hasAttribute("aria-busy");
    }
    var tous = [];
    rs.forEach(function (o) { (o.champs || []).forEach(function (c) { tous.push(c); }); });
    var du = champDuree(d);
    if (du) { tous.push(du); }
    var cp = champPositions(d, x);
    if (cp) { tous.push(cp); }
    main.addEventListener("input", function (ev) {
      var c = tous.filter(function (k) { return k.id === ev.target.id; })[0];
      if (c) {
        var err = erreurChamp(c, ev.target.value, x), fd = ev.target.closest(".fd"), h = fd && fd.querySelector(".hint");
        if (fd) { fd.classList.toggle("bad", !!err); fd.classList.toggle("mod", !err && !!S.modifie(c.id, c.hub)); }
        if (err) { ev.target.setAttribute("aria-invalid", "true"); } else { ev.target.removeAttribute("aria-invalid"); }
        if (h) { h.textContent = err || (c.id === "f990657" ? x.entre(d.conservation.max_days) : (c.aide || "").replace(/<[^>]*>/g, "")); }
      }
      mettreAJourBarre();
    });
    main.addEventListener("change", mettreAJourBarre);
    mettreAJourBarre();

    function poser(o, corps) {
      return api(o.route, { methode: "PUT", corps: corps }).catch(function (e) {
        throw o.cle === "rec" && e && e.code === "confirmation_required" ? new Error(x.recConfirme) : e;
      });
    }

    // Clic sur un interrupteur : la requête part tout de suite ; couper ce qui efface des données demande
    // d'abord confirmation. Refusé ou annulé : l'interrupteur garde la valeur du hub.
    function appliquer(o, el) {
      if (enCours || S.dialogueOuvert()) { return; }
      var voulu = !o.hub, meme = rs.filter(function (k) { return k.route === o.route; }), champs = [];
      meme.forEach(function (k) { champs = champs.concat(k.champs || []); });
      bascules[o.cle] = voulu;
      var faux = champs.filter(function (c) { return erreurChamp(c, S.brouillon(c.id, c.hub), x); })[0];
      var erreur = faux ? erreurChamp(faux, S.brouillon(faux.id, faux.hub), x) : null, corps = faux ? null : o.corps();
      bascules = {};
      focusApres = o.cle;
      var titre = new DOMParser().parseFromString(String(o.titre), "text/html").body.textContent || "";
      if (faux) {
        S.annoncer("sw." + o.cle, "err", x.champAvant(titre, faux.libelle, erreur));
        outils.rendre();
        return;
      }
      var envoyer = function () {
        enCours = true;
        el.setAttribute("aria-busy", "true");
        figes = champs.map(function (c) { return c.id; });
        figer(main);
        return poser(o, corps).then(function (r) {
          S.oublier(champs.map(function (c) { return c.id; }));
          var efface = (r && r.erased) || 0, dit = x.bascule(titre, voulu) + (efface ? x.efface(efface) : "");
          return (voulu && o.controle ? o.controle(api) : Promise.resolve(null)).then(function (alerte) {
            enCours = false;
            S.annoncer("sw." + o.cle, alerte ? "warn" : "ok", dit + (alerte ? " " + alerte : ""));
            outils.rafraichir();
          });
        }).catch(function (e) {
          enCours = false;
          S.annoncer("sw." + o.cle, "err", e && e.message ? e.message : String(e));
          outils.rafraichir();
        });
      };
      var conf = o.confirmer && o.confirmer(voulu);
      if (conf) {
        S.confirmer(conf[0], Vigie.esc(conf[1]), conf[2], { danger: true }, envoyer, el);
      } else if (o.efface && !voulu) {
        S.confirmer(x.couperQ, Vigie.esc(x.couperTxt(titre)), x.couper, { danger: true }, envoyer, el);
      } else {
        envoyer();
      }
    }

    function enregistrer(b) {
      var faux = tous.filter(function (c) { return erreurChamp(c, S.brouillon(c.id, c.hub), x); });
      if (faux.length) { var el = main.querySelector("#" + faux[0].id); if (el) { el.focus(); } return; }
      // Une requête par route touchée, dans l'ordre de la page.
      var routes = [], vues = {};
      rs.forEach(function (o) {
        var touche = (o.champs || []).some(function (c) { return champCompte(o, c); });
        if (touche && !vues[o.route]) { vues[o.route] = true; routes.push(o); }
      });
      var dureeTouchee = du && S.modifie(du.id, du.hub);
      var posTouchee = cp && S.modifie(cp.id, cp.hub);
      if (!routes.length && !dureeTouchee && !posTouchee) { return; }
      // Nom d'un réglage en texte seul pour la confirmation (échappé ensuite par Vigie.esc) : le HTML du titre
      // est lu par DOMParser, qui n'exécute rien et ne charge rien, et seul son texte est gardé.
      var sansBalises = function (h) { return new DOMParser().parseFromString(String(h), "text/html").body.textContent || ""; };
      var aller = function () {
        b.disabled = true;
        b.setAttribute("aria-busy", "true");
        var efface = 0;
        var suite = routes.reduce(function (p, o) {
          return p.then(function () { return poser(o, o.corps()).then(function (r) { efface += (r && r.erased) || 0; }); });
        }, Promise.resolve());
        if (dureeTouchee) { suite = suite.then(function () { return api("/api/v1/conservation", { methode: "PUT", corps: { days: Number(S.brouillon(du.id, du.hub)) } }); }); }
        // Positions journalières des bases : le hub dit lui-même pourquoi il refuse (400, message montré).
        if (posTouchee) { suite = suite.then(function () { return api("/api/v1/conservation/base-positions", { methode: "PUT", corps: { days: Number(S.brouillon(cp.id, cp.hub)) } }); }); }
        return suite.then(function () {
          S.oublier(tous.map(function (c) { return c.id; }));
          b.removeAttribute("aria-busy");
          mettreAJourBarre();
          S.annoncer("donnees", "ok", x.enregistre + (efface ? x.efface(efface) : ""));
          outils.rafraichir();
        }, function (e) {
          b.removeAttribute("aria-busy");
          mettreAJourBarre();
          S.annoncer("donnees", "err", Vigie.esc(e && e.message ? e.message : String(e)));
          outils.rafraichir();
        });
      };
      var pertes = rs.filter(function (o) { return o.perte && o.reduit(); }).map(function (o) { return " " + o.perte(); }).join("");
      var reduits = rs.filter(function (o) { return o.reduit && o.reduit(); }).map(function (o) { return sansBalises(o.titre); });
      if (reduits.length) {
        S.confirmer(x.reduireQ, Vigie.esc(x.reduireTxt(reduits.join(", ")) + pertes), x.reduire, { danger: true }, function () { aller(); return true; }, b);
      } else {
        aller();
      }
    }
    // Effacement des mesures gardées : « donnee » est la base, vide pour toutes.
    function effacer(b, mp) {
      var us = d.rec.usage, o = mp ? us.bases.filter(function (k) { return k.mountpoint === mp; })[0].bytes : us.bytes;
      S.confirmer(x.recEffacerQ(mp), Vigie.esc(x.recEffacerX(S.octets(o, lg), nomsLeves(d.rec, mp))), mp ? x.recEffacer : x.recTout, { danger: true }, function () {
        return api("/api/v1/bases-recording/erase", { methode: "POST", corps: mp ? { mountpoint: mp } : { all: true } }).then(function (r) {
          S.annoncer("sw.rec", "ok", x.recEfface(S.octets(r.erased_bytes, lg), Vigie.esc(nomsLeves({ surveys_running: r.surveys_kept }))));
        }, function (e) { S.annoncer("sw.rec", "err", e && e.code === "mfa_enrolment_required" ? x.recMfa : e && e.message ? e.message : String(e)); }).then(function () { outils.rafraichir(); });
      }, b);
    }
    S.relier(main, { enregistrer: enregistrer, effacer: effacer });
  }

  Vigie.page({ onglet: "serveur.html", sous: "systeme-donnees.html", titre: { fr: "Données", en: "Data" }, charger: charger, intervalle: 60000,
    contenu: contenu, brancher: brancher, destination: function (id, main) {
      var pli = main.querySelector("#conservation");
      var mesures = id === "enregistrement" && main.querySelector("#enregistrement");
      if (mesures) { mesures.focus({ preventScroll: true }); mesures.scrollIntoView({ block: "start" }); }
      if (id === "conservation" && pli) { pli.open = true; pli.querySelector("summary").focus(); }
    } });
})();
