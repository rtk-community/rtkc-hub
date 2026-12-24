// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Données » : données et réglages du hub (éteints par défaut, sauf le
// mode démonstration et le fond de carte ;
// RGPD : rien n'est gardé ni envoyé sans l'accord de l'administrateur) :
//   GET/PUT /api/v1/bases-settings (journal des bases, prévenir le propriétaire),
//   GET /api/v1/collectes et PUT /api/v1/collectes/{nom} (historiques des statistiques),
//   GET/PUT /api/v1/conservation (plafond de conservation, 182 jours au plus).
// Partie ajoutée (pas de ligne dans le balisage d'origine) : GET/PUT /api/v1/conservation/base-positions
// (positions journalières des bases, 120 à 3650 jours ; propre au hub C, décision du 16/12/2026).
// Réglages ajoutés « Serveur › Conservation » et « Météo GNSS », repris avec
// les mêmes éléments (rangées .reg, interrupteurs, champs .fd, barre d'enregistrement) :
//   /api/v1/vbs/journal/settings, /stats/corrections-age/settings, /rover-messages/settings,
//   /rovers/motion/settings, /rovers/agl/settings, /vbs/vigie/settings, /meteo/sinex-tro/settings,
//   /meteo/epn/settings, /meteo/iono/settings, /altimetry/settings, /fond-carte/settings (fond de carte
//   OpenFreeMap des cartes de Vigie, par le cache du hub), /rovers/tracks/settings (traces des rovers,
//   aucune gardée par défaut ; durée en heures, 1 à 8784 ; couper efface les points gardés).
// Une route absente (404) cache sa rangée : la page vit aussi avec un hub qui ne les a pas.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var T = {
    fr: {
      titre: "Données", desc: "Ce que le hub garde en plus de ce qu’il faut pour faire tourner le réseau. Tout est coupé au départ : rien n’est gardé ni envoyé sans votre accord.",
      gardees: "Données gardées", rien: "rien n’est gardé pour l’instant", allumes: function (n) { return n + (n > 1 ? " réglages allumés" : " réglage allumé"); },
      active: "activé", coupe: "coupé", deuxPoints: " : ", parDefaut: "Désactivé par défaut", perso: " Donnée personnelle : si vous l’allumez, indiquez-le dans votre politique de confidentialité.",
      journal: "Journal des bases", journalX: "Note qui a validé la position de référence d’une base et qui a changé son état (fiche de la base, « Historique »). Le couper efface ce qui a été noté.",
      prevenir: "Prévenir le propriétaire", prevenirX: "Permet d’envoyer un courriel au propriétaire d’une base, à la main ou sur alerte. Au plus un message par heure et par base. Permet aussi le rappel d’accord pour la météo (Réseau › Météo et ionosphère) : un courriel par propriétaire, au plus un tous les 7 jours.",
      duree: "Durée de conservation", dureeX: "Plafond de tout ce qui porte un identifiant : adresses de connexion, journal des bases, alertes, historiques. Au-delà, c’est effacé au passage de la purge, chaque heure.",
      dureeL: "Durée (jours)", entre: function (m) { return "Entre 1 et " + m + " jours."; }, auPlus: function (m) { return m + " jours au plus"; },
      trop: function (v, m) { return v + " jours, c’est trop : " + m + " jours au plus."; }, pasNombre: function (m) { return "Un nombre entier de jours, entre 1 et " + m + "."; },
      tropH: function (v, m) { return v + " heures, c’est trop : " + m + " heures au plus."; }, pasNombreH: function (m) { return "Un nombre entier d’heures, entre 1 et " + m + "."; },
      neChangePas: "Ce qui ne change pas", ncp: ["La diffusion aux rovers", "Les enregistrements bruts (leur durée est dans Système › Déplacement SSD)", "Les alertes en cours, toujours affichées", "Les dernières 24 heures, toujours affichées"],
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
      agecTraces: " Demande « Traces des rovers » : sans trace gardée, rien n’est mesuré.",
      carteT: "Cartes", carteD: "fond des cartes de Vigie", fond: "Fond de carte OpenFreeMap",
      fondX: "Routes, villes et relief sous les cartes de Vigie. Allumé, le hub contactera tiles.openfreemap.org pour télécharger les morceaux de carte, puis les gardera en cache sur son disque (30 jours) ; le navigateur ne contacte que le hub. Données © contributeurs OpenStreetMap, carte OpenFreeMap et OpenMapTiles. Éteint, les cartes gardent leur fond dessiné par le hub, sans aucun contact extérieur.",
      rmv: "Deviner le type des rovers", rmvX: "Vitesse, cap, altitude, terre ou mer et type deviné des rovers en cours, calculés à la lecture ; rien n’est gardé.",
      agl: "Hauteur des rovers au-dessus du sol", aglX: function (t) { return "Altitude GGA moins le relief SRTM, à une dizaine de mètres près ; demande « Deviner le type des rovers ». " + t; },
      tuiles: function (n) { return n + " tuile(s) installée(s)."; }, sansTuiles: "Aucun dossier de tuiles sur la machine (MH_SRTM_DIR).", tuilesIll: "Dossier des tuiles illisible.",
      vbsv: "Vigie du VBS", vbsvX: function (n, m) { return "Place les rovers du VBS dans leur cellule avec vbsd. " + n + " décision(s) en mémoire, " + m + " minutes au plus, rien en base ; couper les efface."; },
      meteo: "Météo GNSS", meteoD: "produits calculés et sources publiques",
      tro: "Délais troposphériques (SINEX-TRO)", troX: "Retard zénithal de chaque base suivie en PPP, au format SINEX-TRO 2.00, téléchargeable dans la fiche de la base. Aucune donnée personnelle.",
      agence: "Code d’agence (3 capitales ou chiffres)", agenceBad: "3 capitales ou chiffres.",
      epn: "Contrôle EPN des délais troposphériques", epnX: "Compare les délais d’une base à ceux d’une station voisine du réseau EPN. Le produit est téléchargé à la demande d’un administrateur, à l’adresse donnée ici. Écarts montrés bruts, sans seuil. Couper efface les comparaisons.",
      epnL: "Modèle d’adresse du produit (http ou https)", epnAide: function (p) { return "Repères : " + p; }, adresseAvant: "Donnez l’adresse avant d’allumer.",
      iono: "Ionosphère (ROTI des bases)", ionoX: "ROTI de chaque base sur ses phases bifréquences, sans seuil ; 24 heures de blocs par base, rien de personnel. Couper efface tout.",
      masque: "Masque d’élévation (degrés)", masqueAide: function (d) { return "De 0 à 60 ; " + d + " par défaut."; }, masqueBad: "De 0 à 60 degrés.",
      kp: "Indice Kp de la NOAA", kpX: "Lit l’indice Kp public de la NOAA SWPC, au plus tous les quarts d’heure.", kpL: "Adresse du produit Kp (JSON)",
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
      titre: "Data", desc: "What the hub keeps beyond what running the network needs. Everything starts off: nothing is kept or sent without your consent.",
      gardees: "Data kept", rien: "nothing is kept for now", allumes: function (n) { return n + (n > 1 ? " settings on" : " setting on"); },
      active: "on", coupe: "off", deuxPoints: ": ", parDefaut: "Off by default", perso: " Personal data: if you turn it on, say so in your privacy policy.",
      journal: "Base log", journalX: "Records who approved a base’s reference position and who changed its state (base page, “History”). Turning it off erases what was recorded.",
      prevenir: "Notify the owner", prevenirX: "Allows an email to the owner of a base, by hand or on an alert. At most one message an hour per base. Also allows the weather consent reminder (Network › Weather and ionosphere): one email per owner, at most one every 7 days.",
      duree: "Retention period", dureeX: "Ceiling for everything that carries an identifier: sign-in addresses, base log, alerts, history. Beyond that, it is erased by the purge, every hour.",
      dureeL: "Period (days)", entre: function (m) { return "Between 1 and " + m + " days."; }, auPlus: function (m) { return m + " days at most"; },
      trop: function (v, m) { return v + " days is too long: " + m + " days at most."; }, pasNombre: function (m) { return "A whole number of days, between 1 and " + m + "."; },
      tropH: function (v, m) { return v + " hours is too long: " + m + " hours at most."; }, pasNombreH: function (m) { return "A whole number of hours, between 1 and " + m + "."; },
      neChangePas: "What does not change", ncp: ["Broadcasting to rovers", "Raw recordings (their retention is in System › SSD move)", "Ongoing alerts, always shown", "The last 24 hours, always shown"],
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
      agecTraces: " Needs “Rover tracks”: with no track kept, nothing is measured.",
      carteT: "Maps", carteD: "background of the Vigie maps", fond: "OpenFreeMap background map",
      fondX: "Roads, towns and terrain under the Vigie maps. When on, the hub will contact tiles.openfreemap.org to download map pieces, then keep them in a cache on its disk (30 days); the browser only contacts the hub. Data © OpenStreetMap contributors, map by OpenFreeMap and OpenMapTiles. When off, the maps keep the background drawn by the hub, with no outside contact.",
      rmv: "Guess rover type", rmvX: "Speed, heading, altitude, land or sea and guessed type of current rovers, computed when read; nothing is kept.",
      agl: "Rover height above ground", aglX: function (t) { return "GGA altitude minus SRTM terrain, within about ten metres; needs “Guess rover type”. " + t; },
      tuiles: function (n) { return n + " tile(s) installed."; }, sansTuiles: "No tile folder on the machine (MH_SRTM_DIR).", tuilesIll: "Tile folder unreadable.",
      vbsv: "VBS watch", vbsvX: function (n, m) { return "Places VBS rovers in their cell with vbsd. " + n + " decision(s) in memory, " + m + " minutes at most, nothing in the database; turning off erases them."; },
      meteo: "GNSS weather", meteoD: "computed products and public sources",
      tro: "Tropospheric delays (SINEX-TRO)", troX: "Zenith delay of each base followed in PPP, in SINEX-TRO 2.00 format, downloadable from the base page. No personal data.",
      agence: "Agency code (3 capitals or digits)", agenceBad: "3 capitals or digits.",
      epn: "EPN check of tropospheric delays", epnX: "Compares a base’s delays with a nearby EPN station. The product is downloaded when an administrator asks, from the address given here. Differences shown raw, no threshold. Turning off erases the comparisons.",
      epnL: "Product address template (http or https)", epnAide: function (p) { return "Placeholders: " + p; }, adresseAvant: "Give the address before turning it on.",
      iono: "Ionosphere (base ROTI)", ionoX: "ROTI of each base from its dual-frequency phases, no threshold; 24 hours of blocks per base, nothing personal. Turning off erases everything.",
      masque: "Elevation mask (degrees)", masqueAide: function (d) { return "From 0 to 60; " + d + " by default."; }, masqueBad: "From 0 to 60 degrees.",
      kp: "NOAA Kp index", kpX: "Reads the public Kp index of NOAA SWPC, at most every quarter of an hour.", kpL: "Kp product address (JSON)",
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
    var tro = d.tro;
    if (tro) {
      r.push({ groupe: "meteo", route: "/api/v1/meteo/sinex-tro/settings", cle: "tro", titre: x.tro, texte: x.troX, hub: tro.enabled, ill: tro.setting_unreadable,
        champs: [{ id: "sd-tro", libelle: x.agence, hub: tro.agency, motif: /^[A-Z0-9]{3}$/, motifBad: x.agenceBad }],
        corps: function () { return { enabled: val("tro", tro.enabled), agency: String(S.brouillon("sd-tro", tro.agency)).trim() }; } });
    }
    var epn = d.epn;
    if (epn) {
      r.push({ groupe: "meteo", route: "/api/v1/meteo/epn/settings", cle: "epn", titre: x.epn, texte: x.epnX, hub: epn.enabled, efface: true, ill: epn.setting_unreadable,
        champs: [{ id: "sd-epn", libelle: x.epnL, hub: epn.url, aide: Vigie.esc(x.epnAide((epn.placeholders || []).join(" "))), requisSi: "epn" }],
        corps: function () { return { enabled: val("epn", epn.enabled), url: String(S.brouillon("sd-epn", epn.url)).trim() }; } });
    }
    var io = d.iono;
    if (io) {
      var corpsIono = function () {
        return { enabled: val("iono", io.enabled), elevation_mask_deg: Number(S.brouillon("sd-masque", io.elevation_mask_deg)),
          kp_enabled: val("kp", io.kp_enabled), kp_url: String(S.brouillon("sd-kp", io.kp_url)).trim() };
      };
      r.push({ groupe: "meteo", route: "/api/v1/meteo/iono/settings", cle: "iono", titre: x.iono, texte: x.ionoX, hub: io.enabled, efface: true, ill: io.setting_unreadable,
        champs: [{ id: "sd-masque", libelle: x.masque, hub: io.elevation_mask_deg, aide: x.masqueAide(io.default_elevation_mask_deg), nombre: [0, 60], bad: x.masqueBad }], corps: corpsIono });
      r.push({ groupe: "meteo", route: "/api/v1/meteo/iono/settings", cle: "kp", titre: x.kp, texte: x.kpX, hub: io.kp_enabled,
        champs: [{ id: "sd-kp", libelle: x.kpL, hub: io.kp_url, requisSi: "kp" }], corps: corpsIono });
    }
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
    if (c.nombre) { var m = Number(s); return s === "" || !isFinite(m) || m < c.nombre[0] || m > c.nombre[1] ? c.bad : null; }
    if (c.motif) { return c.motif.test(s) ? null : c.motifBad; }
    if (c.requisSi && bascules[c.requisSi] === true && !s) { return x.adresseAvant; }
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
    return '<div class="reg">' + bascule(o, x, ok) + '<div style="flex:1 1 auto;min-width:0"><div class="rgt">' + o.titre + '</div><div class="rgx">' + o.texte +
      (o.ill ? " " + x.illisible : "") + "</div>" + S.annonce("sw." + o.cle) + (o.champs ? '<div class="fg" style="margin-top:12px;max-width:' + (o.champs.length > 1 ? "640px" : "320px") + '">' +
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

  function contenu(lg, d) {
    var x = T[lg], esc = Vigie.esc, ok = admin(d);
    S.debut();
    var rs = reglages(d, x, lg);
    // Le mode démonstration ne garde rien : il ne compte pas parmi les données gardées.
    var allumes = rs.filter(function (o) { return !!o.hub && o.groupe !== "demo"; }).length;
    var principal = rs.filter(function (o) { return o.groupe === "principal"; }).map(function (o) { return rangee(o, x, ok); }).join("");
    var c = d.conservation;
    if (c) {
      var du = champDuree(d), v = S.brouillon(du.id, du.hub), err = erreurChamp(du, v, x);
      principal += '<div class="reg"><span style="width:38px;flex:none"></span><div style="flex:1 1 auto;min-width:0"><div class="rgt">' + x.duree + '</div><div class="rgx">' + x.dureeX +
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
      var serie = function (n) { return c.series_purged ? x.jours(n) : x.nonPurge; };
      durees = S.panneau("c12", "horloge", x.durees, x.dureesD(c.origin), S.cle(x.dIdent, x.jours(c.identifiers_days)) + S.cle(x.dAlertes, x.jours(c.open_alerts_days)) +
        S.cle(x.dSeries, serie(c.series_days)) + S.cle(x.dLong, serie(c.long_days)) +
        S.cle(x.dDemarrage, x.jours(c.startup_retention_days) + (c.startup_retention_capped ? x.ramenee(c.series_days) : ""), c.startup_retention_capped ? "var(--warnt)" : null));
    }
    var mouvement = "";
    var cp = champPositions(d, x);
    if (cp) {
      var p = d.posb, vp = S.brouillon(cp.id, cp.hub), errp = erreurChamp(cp, vp, x);
      var jp = p.oldest_day ? S.jourMois(new Date(p.oldest_day + "T00:00:00"), lg) + " " + String(p.oldest_day).slice(0, 4) : null;
      mouvement = S.panneau("c12", "horloge", x.mouvement, x.dureesD(p.origin), '<div class="reg"><span style="width:38px;flex:none"></span><div style="flex:1 1 auto;min-width:0"><div class="rgt">' +
        x.posb + '</div><div class="rgx">' + x.posbX + (p.setting_unreadable ? " " + x.illisible : "") + " " + esc(x.posbGarde(p.days_kept, jp)) + esc(x.posbDetail(p.detail_days)) +
        '</div><div class="fg" style="margin-top:12px;max-width:320px">' +
        S.champ(cp.id, x.dureeL, vp, { aide: errp || cp.aide, etat: errp ? "bad" : S.modifie(cp.id, cp.hub), attrs: ' type="number" min="' + p.min_days + '" max="' + p.max_days + '" step="1"' +
          (errp ? ' aria-invalid="true"' : "") + (ok ? "" : " disabled") }) +
        '</div></div><span class="etq" style="flex:none">' + x.auPlus(p.max_days) + "</span></div>");
    }
    var n = changements(d, rs);
    return S.enTete(x.titre, x.desc, "") + '<div class="g">' +
      '<section class="p c8">' + S.tete("disque", x.gardees, allumes ? x.allumes(allumes) : x.rien) + principal + (ok ? "" : S.message("warn", x.seulAdmin)) + "</section>" +
      S.panneau("c4", "oeil", x.neChangePas, null, '<ul style="margin:0;padding-left:20px;font-size:14px;line-height:1.75;color:var(--ink2)">' + x.ncp.map(function (l) { return "<li>" + l + "</li>"; }).join("") + "</ul>") +
      "</div>" +
      // Réglages ajoutés (rovers, météo, altimétrie) et durées appliquées : partie ajoutée, après
      // les panneaux de base (<!-- vigie:ajouts -->, protocole de comparaison v2).
      S.ajouts(groupe("rovers", "c6", "personne", x.rovers, x.roversD) + groupe("meteo", "c6", "pouls", x.meteo, x.meteoD) + groupe("alti", "c12", "fleche", x.alti, x.altiD, altiApres) + groupe("carte", "c12", "oeil", x.carteT, x.carteD) + mouvement + durees +
        groupe("demo", "c12", "oeil", x.demoT, x.demoD)) +
      // Barre en dernier : collée au bas de l'écran, elle reste visible d'un bout à l'autre de la page.
      (ok ? '<div class="save" style="margin-top:22px"><span style="flex:1 1 auto;font-size:14px;color:var(--ink2)">' + (n ? x.changements(n) : x.aucun) + "</span>" +
        S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "enregistrer", attrs: n ? "" : " disabled" }) + "</div>" + S.annonce("donnees") : "");
  }

  function charger(api) {
    var E = function (c) { return S.lireEtat(api, c); };
    return api("/api/v1/me").then(function (me) {
      return Promise.all([E("/api/v1/bases-settings"), E("/api/v1/collectes"), E("/api/v1/conservation"), E("/api/v1/vbs/journal/settings"), E("/api/v1/stats/corrections-age/settings"),
        E("/api/v1/rover-messages/settings"), E("/api/v1/rovers/motion/settings"), E("/api/v1/rovers/agl/settings"), E("/api/v1/vbs/vigie/settings"), E("/api/v1/meteo/sinex-tro/settings"),
        E("/api/v1/meteo/epn/settings"), E("/api/v1/meteo/iono/settings"), E("/api/v1/altimetry/settings"), E("/api/v1/conservation/base-positions"), E("/api/v1/demo/settings"),
        E("/api/v1/fond-carte/settings"), E("/api/v1/rovers/tracks/settings")]).then(function (r) {
        // Une erreur autre que 404 laisse la rangée de côté (rien d'inventé) ; elle est dite dans la barre.
        var ok = function (o) { return o && !o.erreur ? o : null; };
        return { me: me, basesSettings: ok(r[0]), collectes: ok(r[1]), conservation: ok(r[2]), vbsj: ok(r[3]), agec: ok(r[4]), rmsg: ok(r[5]), rmv: ok(r[6]), agl: ok(r[7]),
          vbsv: ok(r[8]), tro: ok(r[9]), epn: ok(r[10]), iono: ok(r[11]), alti: ok(r[12]), posb: ok(r[13]), demo: ok(r[14]), fond: ok(r[15]), traces: ok(r[16]) };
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
        return api(o.route, { methode: "PUT", corps: corps }).then(function (r) {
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
      if (o.efface && !voulu) {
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
          return p.then(function () { return api(o.route, { methode: "PUT", corps: o.corps() }).then(function (r) { efface += (r && r.erased) || 0; }); });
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
      var reduits = rs.filter(function (o) { return o.reduit && o.reduit(); }).map(function (o) { return sansBalises(o.titre); });
      if (reduits.length) {
        S.confirmer(x.reduireQ, Vigie.esc(x.reduireTxt(reduits.join(", "))), x.reduire, { danger: true }, function () { aller(); return true; }, b);
      } else {
        aller();
      }
    }
    S.relier(main, { enregistrer: enregistrer });
  }

  Vigie.page({ onglet: "serveur.html", sous: "systeme-donnees.html", titre: { fr: "Données", en: "Data" }, charger: charger, intervalle: 60000,
    contenu: contenu, brancher: brancher });
})();
