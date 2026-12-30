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
// Taille et forme des tuiles par zone : vbs-zones.js (GET et PUT /api/v1/vbs/zones/settings).
// Interrupteur propre au hub C : GET et PUT /api/v1/vbs/settings {enabled} (routes_vbs_actif.c) ;
// le hub régénère la sourcetable et le marqueur de vbsd, sans redémarrage. Avant, il fallait écrire
// VBS_ENABLE=1 dans la configuration du serveur et redémarrer ; VBS_ENABLE n'est plus que la valeur
// de départ, tant que rien n'est réglé ici.
// Mode démonstration (hub sans vraie base ni caster public) : un VBS FICTIF « allumé » (GET
// /api/v1/demo/vbs, routes_demo_vbs.c) remplace la vue : couverture inventée autour des bases fictives,
// sondes, bases retenues, rovers servis, décision inventée (GET /api/v1/demo/vbs/decide). Tout est
// marqué « fictif » ; vbsd n'est jamais appelé, rien n'est écrit ; « Recalculer » et l'interrupteur sont
// désactivés (l'interrupteur réel ne peut pas être actionné sur le VBS fictif).
// État observé (carte « État du service ») : jamais déduit de l'interrupteur seul. On montre séparément
// ce que le hub constate : programme vbsd installé, interrupteur, fichiers de référence écrits, vbsd
// connecté au caster (flux de bases qu'il tire), rapport du moteur (GET /api/v1/vbs, clé « runtime »,
// vbs_runtime.c) et qualité des positions, toujours « non vérifiée » ici. Un vbsd qui ne donne pas de
// rapport (ou pas tel champ) : « non disponible avec ce moteur », jamais une valeur inventée.
/* global Vigie, VR, VigieFond, VigieVbsZones, VigieVbsAdmin */
(function () {
  "use strict";
  var TXT = {
    fr: {
      vMonde: "Monde", vCalcul: "Couverture", vAria: "Vue de la carte",
      titre: "VBS (station virtuelle)", phrase: "Une base virtuelle calculée près de chaque rover, à partir des bases voisines.",
      pastille: "Éteinte sur ce hub", pasInstalle: "Moteur non installé", h2: "Cette fonction est éteinte sur ce hub.",
      p1: "Les bases virtuelles sont calculées par le service vbsd, qui reste au repos tant que le VBS est éteint.",
      p2: "Pour l’allumer, cliquez sur « Allumer le VBS » : le hub ajoute le point de montage VBS à sa sourcetable et démarre vbsd, sans redémarrage. Vos bases, vos comptes et vos réglages ne changent pas.",
      sansProgramme: "Le programme vbsd n’est pas installé sur ce serveur. Allumer le VBS ici ajouterait son point de montage à la sourcetable, sans calculer aucune base virtuelle. Il s’installe avec le hub, sauf refus ou machine trop petite. Pour l’installer, sur le serveur : mettez HUB_VBS=on dans le fichier .env, puis lancez sudo ./deploy/update.sh (guide : docs/guides/installer-vbs.md).",
      okAbsent: "VBS allumé dans le hub, mais le programme vbsd n’est pas installé sur ce serveur : aucune base virtuelle n’est calculée.",
      okMuet: "VBS allumé dans le hub, mais le conteneur du moteur est arrêté : aucune base virtuelle n’est calculée. Pour le relancer, sur le serveur : docker compose --profile vbs-moteur up -d vbsd",
      eteintMuet: "Le conteneur du moteur est arrêté : le VBS ne calculerait rien une fois allumé. Pour le relancer, sur le serveur : docker compose --profile vbs-moteur up -d vbsd",
      p2Lecteur: "Seul un administrateur peut l’allumer : vous voyez cette page en lecture seule.",
      allumer: "Allumer le VBS", eteindre: "Éteindre le VBS", inter: "Interrupteur du VBS",
      reglage: "Réglage", regVigie: "réglé dans Vigie", regDepart: "valeur de départ du serveur (VBS_ENABLE)",
      programme: "Programme vbsd", demande: "demandé", repos: "au repos", inconnuM: "pas encore informé",
      interX: "L’éteindre retire le point de montage VBS de la sourcetable et met vbsd au repos, sans redémarrage. Un rover déjà connecté passe sur la base la plus proche ; à sa prochaine connexion, il doit choisir NEAR ou une base.",
      interLecteur: "Seul un administrateur peut éteindre le VBS.",
      confAllumer: "Allumer le VBS ?\n\nLe hub ajoute le point de montage VBS à sa sourcetable et démarre vbsd. Le changement est journalisé.",
      confEteindre: "Éteindre le VBS ?\n\nLe point de montage VBS est retiré de la sourcetable et vbsd est mis au repos. Un rover déjà connecté passe sur la base la plus proche ; à sa prochaine connexion, il doit choisir NEAR ou une base. Le changement est journalisé.",
      okAllume: "VBS allumé. vbsd démarre dans quelques secondes ; tous les services du hub le voient en 10 s au plus.",
      okEteint: "VBS éteint. vbsd est mis au repos dans quelques secondes ; tous les services du hub le voient en 10 s au plus.",
      casterAttente: " Le caster n’a pas encore rechargé sa configuration : le hub réessaie tout seul.",
      echec: "Le changement n’a pas été fait : ",
      manuel: "En savoir plus dans le manuel", inconnu: "L’état du VBS n’a pas pu être lu.",
      modeInconnu: "Impossible de vérifier le mode de fonctionnement du Hub. Les commandes du VBS sont indisponibles.",
      demoIndisponible: "Impossible de charger le VBS de démonstration. Les commandes du service réel restent indisponibles.",
      lectureCouv: "Impossible de lire la couverture. Vérifiez la connexion au Hub et réessayez.",
      sansEvaluation: "Évaluation indisponible. La carte montre le dernier calcul sans vérification de son âge ni des bases actives.",
      clavier: "Au clavier, parcourez les points avec les flèches et choisissez une position avec Entrée ou Espace.",

      allumeReg: "Allumé (réglage)",
      obsT: "État observé", obsInst: "Programme vbsd installé", obsInter: "Interrupteur", obsAllume: "allumé",
      obsFic: "Fichiers de référence écrits par le hub", obsFicOui: "oui", obsFicNon: "non : synchronisation pas faite ou en échec",
      obsConn: "vbsd connecté au caster", obsConnOui: "oui, flux de bases tirés : ", obsConnNon: "non : aucun flux de base tiré",
      obsRapport: "Rapport du moteur", obsAge: "reçu il y a ", obsQual: "Qualité des positions", obsQualX: "non vérifiée",
      nd: "non disponible avec ce moteur", ndPas: "non disponible avec ce moteur (ou pas encore écrit)",
      confServis: function (n) { return "\n\nRovers servis par le VBS en ce moment : " + n + "."; },
      mot: "Moteur", chutes: "Arrêts imprévus", version: "Versions", obsSansRover: "aucun flux : vbsd n’en tire que pour un rover connecté",
      moteurs: { silent: "Conteneur du moteur arrêté", off: "Consigne pas encore appliquée", waiting: "Attend les références du hub", starting: "Démarrage", running: "En marche, aucun rover", failed: "En panne, relancé", invalid: "État du moteur illisible" },
      enMarche: "en marche", depuis: "depuis ",
      causes: { port_busy: "son port est déjà pris", no_ipv6: "l’IPv6 est absent de cette machine, vbsd en a besoin pour écouter", cannot_listen: "il n’a pas pu ouvrir son port", coordinates_refused: "il refuse le fichier des coordonnées",
        cache_refused: "il refuse la liste des bases", frozen: "il ne répondait plus", killed: "il a été tué, souvent par manque de mémoire", crashed: "il s’est arrêté sur une erreur", exited: "il s’est arrêté de lui-même" },
      panne: function (c, code) { return "Le moteur s’est arrêté : " + c + (code === null ? "" : " (code " + code + ")") + ". Le lanceur le redémarre au plus tôt 30 s après le démarrage précédent."; },
      sansBase: " Le hub n’a aucune base à lui donner : vbsd ne démarre pas sans base.",
      pAbsent: "Programme vbsd absent", pFic: "Fichiers de vbsd non écrits", pMuet: "vbsd ne tire aucun flux", pConn: "vbsd connecté au caster",
      etats: { invalid: "Rapport du moteur illisible", stale: "Rapport du moteur périmé", configuration_pending: "Références en attente d’application",
        ready: "Prêt, aucun rover", synthesizing: "Synthèse active", passthrough: "Relais d’une base physique", mixed: "Synthèse et relais", degraded: "Service dégradé" },
      modesT: "Connexions par mode", mSynth: "Synthèse virtuelle", mRelais: "Relais d’une base physique", mDeg: "Sans observations fraîches",
      capT: "Capacité du moteur", cConn: "Connexions", cTuiles: "Tuiles", cFlux: "Flux de bases",
      recharge: "Rechargement des références", directAge: "Âge GNSS en direct",
      refT: "Références", refDem: "Demandées par le hub", refApp: "Appliquées par le moteur", zones: "Zones personnalisées", oui: "oui", non: "non",
      gnssT: "Contrôles GNSS", ageMax: "Âge maximal admis des observations", rejets: "Époques rejetées (trop vieilles)", enveloppe: "Centre dans l’enveloppe des bases", exige: "exigé", facultatif: "facultatif",
      chargeT: "Charge du moteur", proc: "Processus en service", prechauffe: "Tuiles en préchauffage", liaisons: "Liaisons réseau", attente: "Octets en attente",
      refusCap: "Refus faute de capacité", boucle: "Boucle la plus longue", obsT2: "Dernières observations", gps3: "Flux GPS à trois bandes", gpsInc: "Flux GPS incomplets",
      ageEntree: "Âge maximal à la réception", alignement: "Attente d’alignement", ageSortie: "Âge à la sortie (dernière synthèse)", nlIf: "Voie étroite (IF)", nlBloque: "bloquée par le seuil",
      fixT: "Fixation des ambiguïtés", fixX: "Essais / ambiguïtés fixées / refus au test du ratio, sessions en cours.",
      distT: "Distances", dBase: "Rover → base fiable la plus proche", dFam: "Rover → famille retenue", dVirt: "Rover → centre virtuel", dRayon: "Rayon de la grappe", famille: "Famille retenue",
      simul: "Simulation sur les fichiers du moteur : elle ne mesure pas la précision.",
      etat: "État du service", pm: "Point de montage", tuiles: "Tuiles", repere: "Repère",
      decide: "Programme vbsd", decideOk: "présent", decideNon: "absent", bases: "Bases du VBS",
      total: "Bases connues", incluses: "Retenues", fiables: "Fiables", direct: "En direct", rovers: "Rovers",
      roversVbs: "Rovers servis par le VBS", roversPm: "Rovers sur le point de montage", flux: "Flux des bases vers vbsd",
      fichiers: "Fichiers de vbsd", present: "présent", absent: "absent",
      couv: "Couverture", couvAria: "Carte de couverture du VBS : une tuile par décision de vbsd, bases en cercle, sondes en losange",
      cVbs: "Station virtuelle", cNear: "Base la plus proche", cHors: "Hors couverture", cBase: "Base", cSonde: "Sonde",
      cVbsX: "vbsd sert une base virtuelle", cNearX: "vbsd refuse : le caster sert la base la plus proche (NEAR)", cHorsX: "aucune base autour",
      tuilesN: "Tuiles calculées", sondesN: "Sondes actives", basesN: "Bases sur la carte", calculee: "calculée ", ilya: function (d) { return "il y a " + d; },
      ancienT: "Ancien calcul : pas l’état actuel du service.",
      basesCalcul: "Bases du calcul :", baseCalcul: "Base du calcul,", aServi: function (n) { return "a servi au calcul de " + n + " tuile" + (n > 1 ? "s" : ""); },
      etatsBase: { active: "active", silent: "muette", quarantine: "en quarantaine", archived: "archivée", unknown: "inconnue (plus dans la table des bases)" },
      sansPos: function (n) { return n + " base" + (n > 1 ? "s" : "") + " du calcul sans position connue : pas dessinée" + (n > 1 ? "s" : "") + "."; },
      pourquoi: { bases_inactive: "Plus couverte par le VBS : aucune base de son calcul n’est active (muettes, en quarantaine ou archivées).",
        too_far: "Hors couverture : trop loin de toute base active.", no_active_base: "Hors couverture : aucune base active de position connue.",
        sea: "Centre de la tuile en mer : pas de station virtuelle proposée, le caster sert la base la plus proche." },
      merOui: "Mer : d’après les fonds de carte du hub (Natural Earth), aucune station virtuelle n’est proposée pour une tuile dont le centre tombe en mer à plus de 4 km d’une côte.",
      merNon: "Mer : fond de carte absent, les tuiles en mer ne sont pas repérées.",
      baseActive: "base active la plus proche", portee: "portée",
      cHorsPortee: function (p) { return "aucune base autour, ou plus de " + p + " de toute base active (VBS_COVERAGE_MAX_KM)"; },
      bAbsent: function (q) { return "vbsd est absent de ce conteneur : cette carte est un ancien calcul (" + q + "), elle ne décrit pas le service actuel."; },
      bEteint: function (q) { return "Le VBS est éteint : cette carte est un ancien calcul (" + q + "), elle ne décrit pas le service actuel."; },
      bMuet: "vbsd n’est pas vu en marche (aucun flux de base tiré, aucun rapport du moteur) : la carte dit ce que vbsd déciderait, pas ce qu’il sert en ce moment.",
      bPerime: function (a, s) { return "Calcul périmé : il date de " + a + ", au-delà de " + s + " (VBS_COVERAGE_STALE_H). Le hub ne le refait plus : vérifiez vbsd, puis « Recalculer »."; },
      recalculer: "Recalculer", recalculOk: "Calcul demandé : vbsd décide chaque tuile en tâche de fond (quelques minutes pour un réseau national). La carte se met à jour toute seule.",
      recalculEchec: "Le calcul n’a pas été demandé : ", recalculLecteur: "Seuls un opérateur ou un administrateur peuvent relancer le calcul.",
      vide0: "Aucune couverture calculée", videDecide: "vbsd n’est pas disponible dans ce conteneur (VBSD_BIN).",
      videFichiers: "Les fichiers de vbsd ne sont pas encore écrits par le hub.", videConf: "Aucune base de confiance : importez le document de coordonnées.",
      videCalcul: "Le calcul se lance en tâche de fond quand les fichiers changent, ou avec « Recalculer ».",
      aideCarte: "Survolez une tuile pour lire la décision de vbsd ; cliquez une tuile, une base ou une sonde pour remplir la position ci-dessous. Zoom : boutons « + » et « − », molette ou pincement ; glisser pour se déplacer ; « Tout voir » pour revenir à toute la couverture.",
      toutVoir: "Tout voir",
      perdu: function (n) { return "Couverture à recalculer : " + (n > 1 ? "aucune des " + n + " bases de ce calcul n’est active aujourd’hui" : "la seule base de ce calcul n’est pas active aujourd’hui") + ". La carte montre seulement les bases actuelles du hub."; },
      montrerAncien: "Montrer l’ancien calcul", cacherAncien: "Cacher l’ancien calcul",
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
      vMonde: "World", vCalcul: "Coverage", vAria: "Map view",
      titre: "VBS (virtual station)", phrase: "A virtual base computed near each rover, from the neighbouring bases.",
      pastille: "Off on this hub", pasInstalle: "Engine not installed", h2: "This feature is off on this hub.",
      p1: "Virtual bases are computed by the vbsd service, which stays idle while the VBS is off.",
      p2: "To turn it on, click “Turn the VBS on”: the hub adds the VBS mountpoint to its sourcetable and starts vbsd, without a restart. Your bases, accounts and settings do not change.",
      sansProgramme: "The vbsd program is not installed on this server. Turning the VBS on here would add its mountpoint to the sourcetable without computing any virtual base. It is installed with the hub, unless refused or if the machine is too small. To install it, on the server: set HUB_VBS=on in the .env file, then run sudo ./deploy/update.sh (guide: docs/guides/installer-vbs.md).",
      okAbsent: "VBS turned on in the hub, but the vbsd program is not installed on this server: no virtual base is computed.",
      okMuet: "VBS turned on in the hub, but the engine container is stopped: no virtual base is computed. To start it again, on the server: docker compose --profile vbs-moteur up -d vbsd",
      eteintMuet: "The engine container is stopped: the VBS would compute nothing once turned on. To start it again, on the server: docker compose --profile vbs-moteur up -d vbsd",
      p2Lecteur: "Only an administrator can turn it on: you see this page read-only.",
      allumer: "Turn the VBS on", eteindre: "Turn the VBS off", inter: "VBS switch",
      reglage: "Setting", regVigie: "set in Vigie", regDepart: "server starting value (VBS_ENABLE)",
      programme: "vbsd program", demande: "requested", repos: "idle", inconnuM: "not told yet",
      interX: "Turning it off removes the VBS mountpoint from the sourcetable and puts vbsd to rest, without a restart. A rover already connected moves to the nearest base; at its next connection it must choose NEAR or a base.",
      interLecteur: "Only an administrator can turn the VBS off.",
      confAllumer: "Turn the VBS on?\n\nThe hub adds the VBS mountpoint to its sourcetable and starts vbsd. The change is logged.",
      confEteindre: "Turn the VBS off?\n\nThe VBS mountpoint is removed from the sourcetable and vbsd is put to rest. A rover already connected moves to the nearest base; at its next connection it must choose NEAR or a base. The change is logged.",
      okAllume: "VBS on. vbsd starts within a few seconds; every hub service sees it within 10 s.",
      okEteint: "VBS off. vbsd goes to rest within a few seconds; every hub service sees it within 10 s.",
      casterAttente: " The caster has not reloaded its configuration yet: the hub retries on its own.",
      echec: "The change was not made: ",
      manuel: "Read more in the manual", inconnu: "The VBS state could not be read.",
      modeInconnu: "Unable to check the Hub’s operating mode. VBS controls are unavailable.",
      demoIndisponible: "Unable to load the demo VBS. Controls for the real service remain unavailable.",
      lectureCouv: "Unable to read coverage. Check your connection to the Hub and try again.",
      sansEvaluation: "Assessment unavailable. The map shows the last computation without checking its age or the active bases.",
      clavier: "Use the arrow keys to browse points and press Enter or Space to select a position.",

      allumeReg: "On (setting)",
      obsT: "Observed state", obsInst: "vbsd program installed", obsInter: "Switch", obsAllume: "on",
      obsFic: "Reference files written by the hub", obsFicOui: "yes", obsFicNon: "no: sync not done or failed",
      obsConn: "vbsd connected to the caster", obsConnOui: "yes, base feeds pulled: ", obsConnNon: "no: no base feed pulled",
      obsRapport: "Engine report", obsAge: "received ", obsQual: "Position quality", obsQualX: "not verified",
      nd: "not available with this engine", ndPas: "not available with this engine (or not written yet)",
      confServis: function (n) { return "\n\nRovers served by the VBS right now: " + n + "."; },
      mot: "Engine", chutes: "Unexpected stops", version: "Versions", obsSansRover: "no feed: vbsd only pulls feeds for a connected rover",
      moteurs: { silent: "Engine container stopped", off: "Setting not applied yet", waiting: "Waiting for the hub’s references", starting: "Starting", running: "Running, no rover", failed: "Failed, restarted", invalid: "Unreadable engine state" },
      enMarche: "running", depuis: "since ",
      causes: { port_busy: "its port is already in use", no_ipv6: "this machine has no IPv6, which vbsd needs to listen", cannot_listen: "it could not open its port", coordinates_refused: "it refuses the coordinates file",
        cache_refused: "it refuses the list of bases", frozen: "it no longer answered", killed: "it was killed, often for lack of memory", crashed: "it stopped on an error", exited: "it stopped on its own" },
      panne: function (c, code) { return "The engine stopped: " + c + (code === null ? "" : " (code " + code + ")") + ". The launcher restarts it no sooner than 30 s after the previous start."; },
      sansBase: " The hub has no base to give it: vbsd does not start without a base.",
      pAbsent: "vbsd program missing", pFic: "vbsd files not written", pMuet: "vbsd pulls no feed", pConn: "vbsd connected to the caster",
      etats: { invalid: "Unreadable engine report", stale: "Stale engine report", configuration_pending: "References waiting to be applied",
        ready: "Ready, no rover", synthesizing: "Synthesis active", passthrough: "Relaying a physical base", mixed: "Synthesis and relay", degraded: "Degraded service" },
      modesT: "Connections by mode", mSynth: "Virtual synthesis", mRelais: "Relaying a physical base", mDeg: "No fresh observations",
      capT: "Engine capacity", cConn: "Connections", cTuiles: "Tiles", cFlux: "Base feeds",
      recharge: "Reference reload", directAge: "Live GNSS age",
      refT: "References", refDem: "Requested by the hub", refApp: "Applied by the engine", zones: "Custom zones", oui: "yes", non: "no",
      gnssT: "GNSS checks", ageMax: "Maximum accepted observation age", rejets: "Rejected epochs (too old)", enveloppe: "Centre inside the hull of the bases", exige: "required", facultatif: "optional",
      chargeT: "Engine load", proc: "Workers running", prechauffe: "Warming tiles", liaisons: "Network links", attente: "Bytes pending",
      refusCap: "Capacity rejections", boucle: "Longest loop", obsT2: "Latest observations", gps3: "Three-band GPS feeds", gpsInc: "Incomplete GPS feeds",
      ageEntree: "Maximum age on arrival", alignement: "Alignment wait", ageSortie: "Output age (last synthesis)", nlIf: "Narrow lane (IF)", nlBloque: "blocked by the threshold",
      fixT: "Ambiguity resolution", fixX: "Attempts / ambiguities fixed / ratio test failures, current sessions.",
      distT: "Distances", dBase: "Rover → nearest trusted base", dFam: "Rover → selected family", dVirt: "Rover → virtual centre", dRayon: "Cluster radius", famille: "Selected family",
      simul: "Simulation on the engine files: it does not measure accuracy.",
      etat: "Service state", pm: "Mountpoint", tuiles: "Tiles", repere: "Frame",
      decide: "vbsd program", decideOk: "present", decideNon: "missing", bases: "VBS bases",
      total: "Known bases", incluses: "Kept", fiables: "Trusted", direct: "Live", rovers: "Rovers",
      roversVbs: "Rovers served by the VBS", roversPm: "Rovers on the mountpoint", flux: "Base feeds to vbsd",
      fichiers: "vbsd files", present: "present", absent: "missing",
      couv: "Coverage", couvAria: "VBS coverage map: one tile per vbsd decision, bases as circles, probes as diamonds",
      cVbs: "Virtual station", cNear: "Nearest base", cHors: "Out of coverage", cBase: "Base", cSonde: "Probe",
      cVbsX: "vbsd serves a virtual base", cNearX: "vbsd refuses: the caster serves the nearest base (NEAR)", cHorsX: "no base around",
      tuilesN: "Tiles computed", sondesN: "Active probes", basesN: "Bases on the map", calculee: "computed ", ilya: function (d) { return d + " ago"; },
      ancienT: "Old computation: not the current state of the service.",
      basesCalcul: "Bases of the computation:", baseCalcul: "Base of the computation,", aServi: function (n) { return "used for " + n + " tile" + (n > 1 ? "s" : ""); },
      etatsBase: { active: "active", silent: "silent", quarantine: "in quarantine", archived: "archived", unknown: "unknown (no longer in the bases table)" },
      sansPos: function (n) { return n + " base" + (n > 1 ? "s" : "") + " of the computation with no known position: not drawn."; },
      pourquoi: { bases_inactive: "No longer covered by the VBS: none of the bases of its computation is active (silent, in quarantine or archived).",
        too_far: "Out of coverage: too far from any active base.", no_active_base: "Out of coverage: no active base with a known position.",
        sea: "Tile centre at sea: no virtual station offered, the caster serves the nearest base." },
      merOui: "Sea: from the hub’s map backgrounds (Natural Earth), no virtual station is offered for a tile whose centre falls at sea more than 4 km from a coast.",
      merNon: "Sea: no map background, tiles at sea are not detected.",
      baseActive: "nearest active base", portee: "range",
      cHorsPortee: function (p) { return "no base around, or more than " + p + " from any active base (VBS_COVERAGE_MAX_KM)"; },
      bAbsent: function (q) { return "vbsd is missing from this container: this map is an old computation (" + q + "), it does not describe the current service."; },
      bEteint: function (q) { return "The VBS is off: this map is an old computation (" + q + "), it does not describe the current service."; },
      bMuet: "vbsd is not seen running (no base feed pulled, no engine report): the map tells what vbsd would decide, not what it serves right now.",
      bPerime: function (a, s) { return "Stale computation: it is " + a + " old, beyond " + s + " (VBS_COVERAGE_STALE_H). The hub no longer redoes it: check vbsd, then “Recompute”."; },
      recalculer: "Recompute", recalculOk: "Computation requested: vbsd decides each tile in the background (a few minutes for a national network). The map updates on its own.",
      recalculEchec: "The computation was not requested: ", recalculLecteur: "Only an operator or an administrator can restart the computation.",
      vide0: "No coverage computed", videDecide: "vbsd is not available in this container (VBSD_BIN).",
      videFichiers: "The hub has not written the vbsd files yet.", videConf: "No trusted base: import the coordinates document.",
      videCalcul: "The computation runs in the background when the files change, or with “Recompute”.",
      aideCarte: "Hover a tile to read the vbsd decision; click a tile, a base or a probe to fill in the position below. Zoom: “+” and “−” buttons, mouse wheel or pinch; drag to move; “Show all” to go back to the whole coverage.",
      toutVoir: "Show all",
      perdu: function (n) { return "Coverage needs recomputing: " + (n > 1 ? "none of the " + n + " bases in this computation is active today" : "the only base in this computation is not active today") + ". The map shows only the hub’s current bases."; },
      montrerAncien: "Show the old computation", cacherAncien: "Hide the old computation",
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
    return '<div class="g"><section class="p c12" data-vbs="interrupteur">' + VR.tete("reglages", t.inter, VR.point("mut", t.allumeReg)) + msg() +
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
  // Statut affiché : celui de la lecture du hub (GET /api/v1/vbs/coverage/assessment, vbs_couverture.c)
  // quand elle est là, sinon la décision de vbsd telle quelle.
  var STATUT = { vbs: "vbs", near: "near", out: "hors" };
  function statut(x) { return x.st || classe(x); }
  // --tvbs et --tnear (hub.css) : vert et orange des pastilles en thème sombre, adoucis en thème clair.
  var COUL = { vbs: "var(--tvbs)", near: "var(--tnear)", hors: "var(--line)" };
  // Rendu d'une tuile selon le fond : sur le dessin du hub (Natural Earth), tuiles franches ; sur le fond
  // OpenFreeMap (réglage allumé), voile plus léger pour garder lisibles rues, villes et côtes, et
  // « hors couverture » en gris moyen (le gris clair des traits disparaîtrait sur le fond clair). Bord
  // fin de la couleur de la tuile, un peu plus marqué que le remplissage. Ancien calcul : plus pâle
  // encore. La légende prend les mêmes valeurs (rendu()).
  var OPAC = {
    dessin: { vbs: 0.72, near: 0.72, hors: 0.5 }, dessinAncien: { vbs: 0.3, near: 0.3, hors: 0.22 },
    reel: { vbs: 0.45, near: 0.45, hors: 0.3 }, reelAncien: { vbs: 0.2, near: 0.2, hors: 0.14 }
  };
  function rendu(c, reel, ancien) {
    var o = OPAC[(reel ? "reel" : "dessin") + (ancien ? "Ancien" : "")][c], fill = reel && c === "hors" ? "var(--mut)" : COUL[c];
    return { fill: fill, fo: o, stroke: c === "hors" ? "var(--ink2)" : fill, so: reel ? Math.min(1, Math.round((o + 0.3) * 100) / 100) : 0.9 };
  }
  // Bases du calcul, selon leur état actuel (lecture du hub).
  var STYLE_BASE = { active: { fond: "var(--ok)", bord: "var(--ink)" }, silent: { fond: "var(--warn)", bord: "var(--ink)", tirets: true },
    quarantine: { fond: "var(--err)", bord: "var(--ink)", tirets: true }, archived: { fond: "var(--line)", bord: "var(--ink2)" }, unknown: { fond: "var(--line)", bord: "var(--ink2)", tirets: true } };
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
  function anneaux(f) {
    var g = f && f.geometry, polys = !g ? [] : g.type === "Polygon" ? [g.coordinates] : g.type === "MultiPolygon" ? g.coordinates : [];
    return polys.map(function (p) { return p[0]; });
  }
  // Boîte d'un pays (fond du monde) : son plus grand morceau et les îles à moins de 2,5° (la Corse pour la
  // France) ; null pour un pays de plus de 25° de large.
  function boitePays(f) {
    var bte = function (a) { return a.reduce(function (q, c) { return [Math.min(q[0], c[0]), Math.min(q[1], c[1]), Math.max(q[2], c[0]), Math.max(q[3], c[1])]; }, [180, 90, -180, -90]); };
    var bs = anneaux(f).map(bte).sort(function (x, y) { return (y[2] - y[0]) * (y[3] - y[1]) - (x[2] - x[0]) * (x[3] - x[1]); });
    if (!bs.length) { return null; }
    var m = bs[0].slice();
    bs.slice(1).forEach(function (q) {
      if (q[0] < bs[0][2] + 2.5 && q[2] > bs[0][0] - 2.5 && q[1] < bs[0][3] + 2.5 && q[3] > bs[0][1] - 2.5) {
        m = [Math.min(m[0], q[0]), Math.min(m[1], q[1]), Math.max(m[2], q[2]), Math.max(m[3], q[3])];
      }
    });
    return m[2] - m[0] <= 25 ? m : null;
  }
  // Pays (fond du monde) qui contient ce point ; null en mer ou sans fond.
  function paysA(lon, lat) {
    var dedans = function (a) {
      var r = false;
      for (var i = 0, j = a.length - 1; i < a.length; j = i++) {
        if ((a[i][1] > lat) !== (a[j][1] > lat) && lon < (a[j][0] - a[i][0]) * (lat - a[i][1]) / (a[j][1] - a[i][1]) + a[i][0]) { r = !r; }
      }
      return r;
    };
    return (monde || []).filter(function (f) { return anneaux(f).some(dedans); })[0] || null;
  }
  // Tuiles, bases et sondes : chaînes SVG (pas de createElementNS), une infobulle <title> par élément.
  // data-pos="lat lon libellé" : un clic remplit la position de l'outil « Décision ».
  function carte(lg, t, tuiles, bases, sondes, carre, ancien, calcul, portee, masque, contours) {
    var la0 = 90, la1 = -90, lo0 = 180, lo1 = -180, somme = 0, etatBase = {};
    (calcul || []).forEach(function (b) { etatBase[b.mp] = b.state; });
    tuiles.forEach(function (x) { la0 = Math.min(la0, x.lat); la1 = Math.max(la1, x.lat); lo0 = Math.min(lo0, x.lon); lo1 = Math.max(lo1, x.lon); somme += x.lat; });
    // Rayon circonscrit d'une tuile, en km : sa surface et sa forme (tuile de zone, d'après son nom), sinon la
    // grille unique : 15 km de côté pour le carré, hexagone de rayon 15/√2 km.
    var geo = function (x) {
      var z = VigieVbsZones.tuile(x.tile);
      return !z ? { carre: carre, km: carre ? 7.5 * Math.SQRT2 : 15 / Math.SQRT2 } : { carre: z.carre, km: z.carre ? Math.sqrt(z.km2 / 2) : Math.sqrt(2 * z.km2 / (3 * Math.sqrt(3))) };
    };
    var kmMax = tuiles.reduce(function (m, x) { return Math.max(m, geo(x).km); }, 0);
    // Le pays où se trouve le calcul est montré en entier dès que les tuiles en couvrent un quart en largeur
    // (ou quand elles ne sont pas dessinées) ; une petite couverture locale garde le cadre serré sur elle.
    var py = boitePays(paysA((lo0 + lo1) / 2, (la0 + la1) / 2));
    if (py && (masque || lo1 - lo0 >= (py[2] - py[0]) / 4)) { lo0 = Math.min(lo0, py[0]); la0 = Math.min(la0, py[1]); lo1 = Math.max(lo1, py[2]); la1 = Math.max(la1, py[3]); }
    // Cadrage de départ (« Tout voir ») : l'emprise des tuiles calculées et ce pays, petite marge (4 %, et au moins le
    // rayon d'une tuile, pour la voir entière), 0,5° au moins de côté.
    var rDeg = kmMax / 111.32 + 0.02;
    var mla = Math.max(rDeg, (la1 - la0) * 0.04), mlo = Math.max(rDeg / Math.max(Math.cos(somme / tuiles.length * Math.PI / 180), 0.2), (lo1 - lo0) * 0.04);
    // Vue choisie au-dessus de la carte : le monde ou l'Europe, sans marge.
    if (CADRES[niveau]) { lo0 = CADRES[niveau][0]; la0 = CADRES[niveau][1]; lo1 = CADRES[niveau][2]; la1 = CADRES[niveau][3]; mla = mlo = 0; }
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
    // Tuiles en vrai hexagone (ou carré), à leur taille : le zoom les agrandit.
    var forme = function (cx, cy, q) {
      var r = Math.max(1.5, q.km / 6371 / cosm * sc);
      if (q.carre) { var c = r / Math.SQRT2; return '<rect x="' + f1(cx - c) + '" y="' + f1(cy - c) + '" width="' + f1(2 * c) + '" height="' + f1(2 * c) + '"'; }
      var pts = [];
      for (var k = 0; k < 6; k++) { var a = Math.PI / 6 + k * Math.PI / 3; pts.push(f1(cx + r * Math.cos(a)) + "," + f1(cy + r * Math.sin(a))); }
      return '<polygon points="' + pts.join(" ") + '"';
    };
    // data-zoom : zoom de la coquille (coquille.js : boutons, molette, pincement, glisser) par le seul
    // viewBox, sans redessiner les tuiles ; gardé d'un rendu à l'autre tant que le cadre (la clé) ne change pas.
    var reel = VigieFond.actif();
    var o = ['<div data-zoom-cadre data-vbs="cadre" style="position:relative">' + VigieFond.place(),
      '<svg role="group" aria-label="' + VR.esc(t.couvAria + ". " + t.clavier) + '" data-zoom="vbs|' + [lo0, la1, sc, W, H].map(function (z) { return z.toFixed(4); }).join(",") +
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
    (masque ? [] : tuiles).forEach(function (x) {
      var c = statut(x), ti = [(x.tile || "?") + " · " + (x.served ? t.servie : t.refusee) + " (" + (x.rule || "?") + (t.regles[x.rule] ? ", " + t.regles[x.rule] : "") + ")", x.reason || "",
        t.baseProche + " " + (sansBase(x) ? "—" : km(x.nearest_km, lg)) + (x.served && x.master ? " · " + t.maitre + " " + x.master + ", " + (num(x.naux) === null ? "—" : x.naux) + " " + t.aux + ", " + t.ligneMax + " " + km(x.longest_km, lg) : ""),
        t.centre + " " + VR.nombre(x.lat, lg, 4) + " · " + VR.nombre(x.lon, lg, 4)].filter(Boolean).join("\n");
      if (x.why && t.pourquoi[x.why]) { ti = t.pourquoi[x.why] + "\n" + ti; }
      if (portee !== null && (x.akm !== null || x.why === "no_active_base")) { ti += "\n" + t.baseActive + " " + (x.akm === null ? "—" : km(x.akm, lg)) + " (" + t.portee + " " + km(portee, lg) + ")"; }
      if (x.used && x.used.length) { ti += "\n" + t.basesCalcul + " " + x.used.map(function (m) { var e = etatBase[m]; return m + (e && e !== "active" ? " (" + t.etatsBase[e] + ")" : ""); }).join(", "); }
      if (ancien) { ti = t.ancienT + "\n" + ti; }
      var rd = rendu(c, reel, ancien);
      var q = geo(x);
      o.push(forme(P.X(x.lon), P.Y(x.lat), q) + ' data-classe="' + c + '"' + (ancien ? ' data-ancien="1"' : "") + ' data-pos="' + x.lat + " " + x.lon + " " + VR.esc(t.laTuile + (x.tile || "")) + '" fill-opacity="' + rd.fo + '" stroke-opacity="' + rd.so + '" stroke-width="' + (reel ? ".5" : ".6") + '" vector-effect="non-scaling-stroke" style="fill:' + rd.fill +
        ";stroke:" + (reel ? rd.stroke : c === "hors" ? "var(--ink2)" : "var(--p)") + '"><title>' + VR.esc(ti) + "</title></" + (q.carre ? "rect" : "polygon") + ">");
    });
    // Zones de tuiles réglées plus bas dans la page (brouillon compris) : leur contour, sans gêner les clics.
    (contours || []).forEach(function (z) {
      o.push('<path data-vbs="zone" data-nom="' + VR.esc(z.nom) + '" d="M' + z.points.map(function (c) { return f1(P.X(c[1])) + " " + f1(P.Y(c[0])); }).join("L") +
        'Z" stroke-width="2" stroke-dasharray="7 5" vector-effect="non-scaling-stroke" style="fill:none;stroke:var(--E);pointer-events:none"/>');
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
    // Bases qui ont servi au calcul (lecture du hub), avec leur état actuel ; une base muette, en
    // quarantaine ou archivée se voit (tiretée, rouge ou grise et barrée), une base sans position ne
    // se dessine pas (elle est comptée dans la légende).
    (masque ? [] : calcul || []).filter(function (x) { return num(x.lat) !== null && num(x.lon) !== null && dans({ lat: num(x.lat), lon: num(x.lon) }); }).forEach(function (x) {
      var X = P.X(num(x.lon)), Y = P.Y(num(x.lat)), st = STYLE_BASE[x.state] || STYLE_BASE.silent;
      o.push('<circle class="mk" data-vbs="base-calcul" data-etat="' + VR.esc(x.state) + '" data-pos="' + num(x.lat) + " " + num(x.lon) + " " + VR.esc(t.laBase + x.mp) + '" cx="' + f1(X) + '" cy="' + f1(Y) +
        '" r="5.5" stroke-width="2"' + (st.tirets ? ' stroke-dasharray="2.5 2"' : "") + ' style="fill:' + st.fond + ";stroke:" + st.bord + '"><title>' +
        VR.esc(t.cBase + " " + x.mp + " · " + t.aServi(x.tiles) + " · " + t.etatsBase[x.state]) + "</title></circle>" +
        (x.state === "archived" ? '<path class="mk" data-vbs="base-barre" d="M' + f1(X - 4) + " " + f1(Y - 4) + "L" + f1(X + 4) + " " + f1(Y + 4) + "M" + f1(X + 4) + " " + f1(Y - 4) + "L" + f1(X - 4) + " " + f1(Y + 4) +
          '" stroke-width="1.6" style="stroke:var(--ink2);pointer-events:none"/>' : ""));
      nom(X, Y, x.mp, 8);
    });
    bases.filter(function (x) { return dans(x) && (masque || !etatBase[x.mp]); }).forEach(function (x) {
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
      // « Tout voir » en toutes lettres (le bouton à quatre coins de la coquille fait de même) ; en haut à
      // gauche sur le fond réel, dont l'attribution occupe le bas (elle le chevauchait sur téléphone).
      '<span role="button" tabindex="0" data-zoom-action="recadrer" data-vbs="tout-voir" style="position:absolute;left:10px;' + (reel ? "top" : "bottom") + ':10px;padding:6px 12px;border-radius:10px;' +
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
  function cle(couleur, bord, texte, n, lg, forme, rd) {
    var f = forme === "rond" ? "border-radius:50%;" : forme === "losange" ? "transform:rotate(45deg) scale(.8);" : "border-radius:3px;";
    // rd : rendu d'une classe de tuile (mêmes couleur, opacité et bord que sur la carte).
    var fond = rd ? "color-mix(in srgb," + rd.fill + " " + Math.round(rd.fo * 100) + "%,transparent)" : couleur;
    var trait = rd ? "color-mix(in srgb," + rd.stroke + " " + Math.round(rd.so * 100) + "%,transparent)" : bord;
    return '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13.5px;color:var(--ink)"><span aria-hidden="true"' + (rd ? ' data-opacite="' + rd.fo + '"' : "") + ' style="flex:none;width:14px;height:14px;' + f +
      "background:" + fond + ";border:1.5px solid " + trait + '"></span>' + texte + (n === null ? "" : ' <b style="' + VR.MONO + ';font-weight:600">' + VR.nombre(n, lg) + "</b>") + "</span>";
  }
  // Vues larges de la carte [ouest, sud, est, nord] ; « » : le pays ou l'emprise des tuiles (vue d'ouverture).
  var CADRES = { europe: [-12, 34.5, 42, 71.5], monde: [-180, -57, 180, 78] }, niveau = "";
  // Boutons « Monde », « Europe » (calcul fait en Europe) et le pays du calcul, au-dessus de la carte.
  function vues(lg, t, tuiles) {
    var lo = tuiles.map(function (x) { return x.lon; }), la = tuiles.map(function (x) { return x.lat; });
    var mi = function (a) { return (a.reduce(function (q, x) { return Math.min(q, x); }, Infinity) + a.reduce(function (q, x) { return Math.max(q, x); }, -Infinity)) / 2; };
    var x = mi(lo), y = mi(la), f = paysA(x, y), p = f && f.properties, e = CADRES.europe;
    var eu = p ? p.cont === "Europe" : x > e[0] && x < e[2] && y > e[1] && y < e[3];
    if (!eu && niveau === "europe") { niveau = ""; }
    var liste = [["monde", t.vMonde]].concat(eu ? [["europe", "Europe"]] : [], [["", p ? VR.esc((lg === "en" ? p.en : p.nom) || p.id) : t.vCalcul]]);
    return '<div role="group" aria-label="' + t.vAria + '" class="seg" style="display:inline-flex;margin:0 0 12px;max-width:100%">' + liste.map(function (v) {
      return '<button type="button" data-vbs="vue" data-vue="' + v[0] + '" aria-pressed="' + (niveau === v[0]) + '" style="padding:0 16px">' + v[1] + "</button>";
    }).join("") + "</div>";
  }
  var voirAncien = false; // calcul sans base active : montré seulement à la demande
  var messageCouv = null, messageDec = null, decision0 = null, pos = { lat: "", lon: "" };
  var contexte = null, demande = 0, enAttente = false, observateur = null;
  function oublierDecision() {
    demande++;
    decision0 = messageDec = null;
    enAttente = false;
  }
  // Une réponse ne vaut que pour la vue qui l'a demandée. La coquille écarte
  // les relectures dépassées avant d'appeler contenu.
  function contexteVbs(d) {
    var mode = d.erreurMode || (d.demoVbs ? "demo" : d.vbs && d.vbs.enabled ? "service" : "arret");
    if (mode === contexte) { return; }
    if (contexte !== null) {
      if (mode === "demo" || contexte === "demo" || d.erreurMode) { message = null; }
      oublierDecision();
      pos = { lat: "", lon: "" };
      messageCouv = null;
      voirAncien = false;
      niveau = "";
      VigieVbsZones.reinitialiser();
    }
    contexte = mode;
  }
  function role(d) { return d.me && d.me.role; }
  // Bandeaux de la carte : calcul périmé, vbsd absent ou éteint (ancien calcul), vbsd pas vu en marche.
  function bandeaux(lg, t, ev, cv) {
    if (!ev) { return ""; }
    var quand = VR.moment(ev.computed_at || cv.computed_at, lg), h = "";
    if (ev.engine === "missing") { h += '<div data-vbs="moteur-absent">' + VR.message("err", t.bAbsent(quand)) + "</div>"; }
    else if (ev.engine === "disabled") { h += '<div data-vbs="moteur-eteint">' + VR.message("warn", t.bEteint(quand)) + "</div>"; }
    else if (ev.engine === "not_observed") { h += '<div data-vbs="moteur-muet">' + VR.message("warn", t.bMuet) + "</div>"; }
    if (ev.stale) { h += '<div data-vbs="perime">' + VR.message("warn", t.bPerime(VR.duree(ev.age_s, lg), VR.duree(ev.stale_after_s, lg))) + "</div>"; }
    return h;
  }
  function couverture(lg, t, v, d, fx) {
    var cv = d.cov, lisible = cv && Array.isArray(cv.tiles);
    var tuiles = (lisible ? cv.tiles : []).map(function (x) {
      var o = {};
      for (var k in x) { if (Object.prototype.hasOwnProperty.call(x, k)) { o[k] = x[k]; } }
      o.lat = num(x.clat); o.lon = num(x.clon);
      return o;
    }).filter(function (x) { return x.lat !== null && x.lon !== null; });
    // Lecture du hub : statut de chaque tuile (par son nom), âge du calcul, état de vbsd.
    var ev = !fx && d.eval && Array.isArray(d.eval.tiles) ? d.eval : null, parTuile = {};
    if (ev) { ev.tiles.forEach(function (e) { if (e && typeof e.tile === "string") { parTuile[e.tile] = e; } }); }
    tuiles.forEach(function (x) { var e = parTuile[x.tile]; if (e && STATUT[e.status]) { x.st = STATUT[e.status]; x.why = e.why || null; x.used = Array.isArray(e.used) ? e.used : null; x.akm = num(e.active_km); } });
    var calcul = ev && Array.isArray(ev.bases) ? ev.bases.filter(function (b) { return b && typeof b.mp === "string" && t.etatsBase[b.state]; }) : [];
    var nb = { active: 0, silent: 0, quarantine: 0, archived: 0, unknown: 0 }, sansPos = 0;
    calcul.forEach(function (b) { nb[b.state]++; if (num(b.lat) === null || num(b.lon) === null) { sansPos++; } });
    var ancien = !!(ev && ev.historical), reel = VigieFond.actif();
    var sondes = (d.sondes || []).filter(function (x) { return x.enabled && num(x.lat) !== null && num(x.lon) !== null; }).map(function (x) { return { lat: num(x.lat), lon: num(x.lon), name: String(x.name || x.id) }; });
    var n = { vbs: 0, near: 0, hors: 0 };
    tuiles.forEach(function (x) { n[statut(x)]++; });
    var op = role(d) === "operator" || role(d) === "admin";
    var age = ev && typeof ev.age_s === "number" ? ev.age_s : null;
    var droite = tuiles.length ? VR.nombre(tuiles.length, lg) + " · " + t.calculee + VR.moment(cv.computed_at, lg) + (age !== null ? " (" + t.ilya(VR.duree(age, lg)) + ")" : "") : "";
    var h = '<div class="g"><section class="p c12" data-vbs="couverture">' + VR.tete("vbs", t.couv + (fx ? Vigie.fictif(lg) : ""), droite) + (messageCouv && !fx ? VR.message(messageCouv.sorte, messageCouv.texte) : "") +
      (tuiles.length ? bandeaux(lg, t, ev, cv) : "");
    if (!lisible) {
      h += VR.inconnu(lg, t.lectureCouv);
    } else if (!tuiles.length) {
      var f = v.files || {}, pourquoi = !v.decide_available ? t.videDecide : !((f.base_cache || {}).present && (f.coordinates || {}).present) ? t.videFichiers :
        !num((v.bases || {}).trusted) ? t.videConf : t.videCalcul;
      h += VR.vide("horloge", t.vide0, pourquoi);
    } else {
      var pc = function (k) { return " <span style=\"color:var(--mut);font-size:13px\">" + VR.nombre(100 * n[k] / tuiles.length, lg) + " %</span>"; };
      if (!fx && !ev) { h += VR.message("warn", t.sansEvaluation); }
      // Calcul dont plus aucune base n'est active : ses tuiles et ses bases ne disent rien du service
      // d'aujourd'hui ; elles ne sont dessinées que si on le demande.
      var perdu = calcul.length > 0 && nb.active === 0, masque = perdu && !voirAncien;
      if (perdu) {
        h += '<div data-vbs="calcul-perdu" style="display:flex;gap:10px 16px;flex-wrap:wrap;align-items:center;margin:0 0 14px"><p style="margin:0;flex:1 1 320px;font-size:14px;line-height:1.55;color:var(--ink2)">' +
          t.perdu(calcul.length) + "</p>" + VR.bouton(voirAncien ? t.cacherAncien : t.montrerAncien, { attrs: ' data-vbs="voir-ancien" aria-pressed="' + voirAncien + '"' }) + "</div>";
      }
      h += masque ? "" : '<div data-vbs="resume" style="display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px;margin:0 0 14px">' +
        [[t.tuilesN, VR.nombre(tuiles.length, lg)], [t.cVbs, VR.nombre(n.vbs, lg) + pc("vbs")], [t.cNear, VR.nombre(n.near, lg) + pc("near")], [t.cHors, VR.nombre(n.hors, lg) + pc("hors")],
          [t.sondesN, VR.nombre(sondes.length, lg)]].map(function (x) {
          return '<div style="background:var(--p2);border-radius:10px;padding:10px 12px"><div style="font-size:12.5px;color:var(--mut)">' + x[0] + '</div><div style="' + VR.MONO + ';font-size:20px;font-weight:600">' + x[1] + "</div></div>";
        }).join("") + "</div>" +
        '<div data-vbs="legende" style="display:flex;flex-wrap:wrap;gap:8px 20px;margin:0 0 12px">' +
        ["vbs", "near", "hors"].map(function (k) {
          var rd = rendu(k, reel, ancien);
          if (!reel) { rd.stroke = k === "hors" ? "var(--ink2)" : "var(--p)"; }
          return cle(null, null, k === "vbs" ? t.cVbs : k === "near" ? t.cNear : t.cHors, n[k], lg, null, rd).replace('<span aria-hidden="true"', '<span aria-hidden="true" data-classe-cle="' + k + '"');
        }).join("") +
        cle("var(--p)", "var(--ink)", t.cBase, null, lg, "rond") + cle("var(--E)", "var(--p)", t.cSonde, null, lg, "losange") + "</div>" +
        (calcul.length ? '<div data-vbs="legende-bases" style="display:flex;flex-wrap:wrap;gap:8px 20px;margin:0 0 12px">' +
          ["active", "silent", "quarantine", "archived", "unknown"].filter(function (k) { return k === "active" || nb[k]; }).map(function (k) {
            return cle(STYLE_BASE[k].fond, STYLE_BASE[k].bord, t.baseCalcul + " " + t.etatsBase[k], nb[k], lg, "rond");
          }).join("") + (sansPos ? '<span style="font-size:13px;color:var(--mut)">' + t.sansPos(sansPos) + "</span>" : "") + "</div>" : "") +
        "";
      h += vues(lg, t, tuiles) + carte(lg, t, tuiles, d.bases || [], sondes, v.tiles === "square", ancien, calcul, ev ? num(ev.max_km) : null, masque, fx ? [] : VigieVbsZones.contours(d.zones)) +
        '<p style="margin:10px 0 0;font-size:13px;color:var(--ink2);line-height:1.5">' + t.aideCarte + " " + t.clavier + " " + t.cVbs + " : " + t.cVbsX + ". " + t.cNear + " : " + t.cNearX + ". " + t.cHors + " : " + (ev && num(ev.max_km) !== null ? t.cHorsPortee(km(num(ev.max_km), lg)) : t.cHorsX) + ".</p>" +
        (ev ? '<p data-vbs="mer-note" style="margin:6px 0 0;font-size:12.5px;color:var(--mut)">' + (ev.sea_mask ? t.merOui : t.merNon) + "</p>" : "") +
        // Mention du fond dessiné par le hub seulement quand il est affiché : sur le fond OpenFreeMap, l'attribution de la carte suffit.
        (reel ? "" : '<p data-vbs="fond-note" style="margin:6px 0 0;font-size:12.5px;color:var(--mut)">' + t.fond + "</p>");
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
      (x.recipe ? kv(t.recette, VR.esc(x.recipe)) : "") + (x.backup ? kv(t.secours, VR.esc(x.backup)) : "") + (fx ? "" : distances(lg, t, x));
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
      VR.bouton(fx ? t.fxDemander : t.demander, { primaire: true, icone: "fleche", attrs: ' data-vbs="demander"' + (enAttente ? " disabled" : "") }).replace('type="button"', 'type="submit"') + "</form>" +
      '<p style="margin:10px 0 0;font-size:13px;color:var(--mut)">' + t.simul + "</p>" +
      (messageDec ? VR.message(messageDec.sorte, messageDec.texte) : "") +
      (decision0 ? decisionHtml(lg, t, decision0, fx) : '<p style="margin:12px 0 0;font-size:13.5px;color:var(--ink2)">' + t.decAide + "</p>") + "</section></div>";
  }
  // ---- État observé : chaque fait vu par le hub, séparément ; aucun n'est déduit de l'interrupteur.
  function ficOk(v) { var f = v.files || {}; return !!((f.base_cache || {}).present && (f.coordinates || {}).present); }
  // Rapport du moteur exploitable : un état autre que « pas de rapport » (unknown) ou « éteint ».
  function rapport(v) {
    var r = v.runtime;
    return r && typeof r.state === "string" && ["unknown", "disabled", "missing_binary"].indexOf(r.state) < 0 ? r : null;
  }
  // État dit par le lanceur du moteur ; null avec un lanceur qui n'en dit rien, ou un hub plus ancien.
  function lanceur(t, v) {
    var e = v.engine;
    return e && Object.prototype.hasOwnProperty.call(t.moteurs, e.state) ? e : null;
  }
  function cause(t, e) { return Object.prototype.hasOwnProperty.call(t.causes, e.cause) ? t.causes[e.cause] : ""; }
  function pastille(t, v) {
    var r = rapport(v), s = v.sessions || {}, feeds = num(s.vbsd_feeds), e = lanceur(t, v);
    if (!v.decide_available) { return VR.point("err", t.pAbsent); }
    if (e && ["silent", "failed", "invalid"].indexOf(e.state) >= 0) { return VR.point("err", t.moteurs[e.state]); }
    if (!ficOk(v)) { return VR.point("err", t.pFic); }
    if (e && e.state !== "running") { return VR.point("warn", t.moteurs[e.state]); }
    if (r) {
      var nom = Object.prototype.hasOwnProperty.call(t.etats, r.state) ? t.etats[r.state] : t.etats.invalid;
      var c = r.state === "synthesizing" || r.state === "ready" ? "ok" : ["invalid", "stale", "degraded"].indexOf(r.state) >= 0 || !t.etats[r.state] ? "err" : "warn";
      return VR.point(c, nom);
    }
    if (feeds) { return VR.point("ok", t.pConn); }
    return e && !num(s.rovers_vbs) ? VR.point("ok", t.moteurs.running) : VR.point("warn", t.pMuet);
  }
  function observe(lg, t, v) {
    var r = rapport(v), s = v.sessions || {}, feeds = num(s.vbsd_feeds), age = r && num(r.age_s), e = lanceur(t, v);
    var court = function (x) { return typeof x === "string" && x ? VR.esc(x.slice(0, 7)) : "—"; };
    var ditMoteur = !e ? "" : kv(t.mot, (e.state === "running" ? t.enMarche : t.moteurs[e.state]) +
        (e.state === "running" && num(e.started_at) ? ", " + t.depuis + VR.moment(new Date(e.started_at * 1000).toISOString(), lg) : "")) +
      (e.falls ? kv(t.chutes, VR.nombre(e.falls, lg) + (cause(t, e) ? " (" + cause(t, e) + ")" : "")) : "") +
      (e.version || e.mrtklib ? kv(t.version, "vbsd " + court(e.version) + " · MRTKLIB " + court(e.mrtklib)) : "");
    return '<section class="p c6" data-vbs="observe">' + VR.tete("caster", t.obsT, "") +
      kv(t.obsInst, v.decide_available ? t.oui : t.non) + kv(t.obsInter, t.obsAllume) + ditMoteur +
      kv(t.obsFic, ficOk(v) ? t.obsFicOui : t.obsFicNon) +
      kv(t.obsConn, feeds ? t.obsConnOui + VR.nombre(feeds, lg) : e && e.state === "running" && !num(s.rovers_vbs) ? t.obsSansRover : t.obsConnNon) +
      kv(t.obsRapport, r ? (r.state === "stale" || r.state === "invalid" ? t.etats[r.state] : age !== null ? t.obsAge + VR.nombre(age, lg, 0) + " s" : t.nd) : t.ndPas) +
      kv(t.obsQual, t.obsQualX) + "</section>";
  }
  // Valeur d'un champ facultatif du rapport : le nombre, ou « non disponible avec ce moteur ».
  function nd(t, x, lg, unite) { return typeof x === "number" && isFinite(x) ? VR.nombre(x, lg) + (unite || "") : t.nd; }
  function oui(t, x) { return x === true ? t.oui : x === false ? t.non : t.nd; }
  function moteur(lg, t, r) {
    if (!r || !r.usage || !r.limits || !r.clients_by_mode) { return ""; }
    var m = r.clients_by_mode, x = r.metrics || {};
    var ratio = function (k) { return nd(t, r.usage[k], lg) + " / " + nd(t, r.limits[k], lg); };
    var ref = function (id) { return typeof id === "string" && id ? '<span title="' + VR.esc(id) + '">' + VR.esc(id.slice(0, 12)) + "</span>" : t.nd; };
    var somme = ["rejected_clients", "rejected_tiles", "rejected_feeds"].every(function (k) { return typeof x[k] === "number"; }) ?
      x.rejected_clients + x.rejected_tiles + x.rejected_feeds : null;
    var h = '<section class="p c6" data-vbs="modes">' + VR.tete("vbs", t.modesT, "") +
        kv(t.mSynth, nd(t, m.synthesizing, lg)) + kv(t.mRelais, nd(t, m.passthrough, lg)) + kv(t.mDeg, nd(t, m.degraded, lg)) + kv(t.obsQual, t.obsQualX) + "</section>" +
      '<section class="p c6" data-vbs="capacite">' + VR.tete("vbs", t.capT, "") +
        kv(t.cConn, ratio("clients")) + kv(t.cTuiles, ratio("tiles")) + kv(t.cFlux, ratio("feeds")) + "</section>" +
      '<section class="p c6" data-vbs="references">' + VR.tete("vbs", t.refT, "") +
        kv(t.refDem, ref(r.requested_generation)) + kv(t.refApp, ref(r.reference_generation)) + kv(t.zones, oui(t, (r.capabilities || {}).zones)) +
        kv(t.recharge, oui(t, (r.capabilities || {}).reference_reload)) + "</section>" +
      '<section class="p c6" data-vbs="gnss">' + VR.tete("vbs", t.gnssT, "") +
        kv(t.directAge, oui(t, (r.capabilities || {}).live_gnss_age)) +
        kv(t.ageMax, nd(t, r.max_observation_age_s, lg, " s")) + kv(t.rejets, nd(t, r.rejected_stale_epochs, lg)) +
        kv(t.enveloppe, r.inside_hull_required === true ? t.exige : r.inside_hull_required === false ? t.facultatif : t.nd) + "</section>" +
      '<section class="p c6" data-vbs="charge">' + VR.tete("vbs", t.chargeT, "") +
        kv(t.proc, nd(t, x.healthy_workers, lg) + " / " + nd(t, x.workers, lg)) + kv(t.prechauffe, nd(t, x.warming_tiles, lg)) +
        kv(t.liaisons, nd(t, x.links, lg)) + kv(t.attente, nd(t, x.pending_bytes, lg)) + kv(t.refusCap, nd(t, somme, lg)) +
        kv(t.boucle, nd(t, x.max_loop_ms, lg, " ms")) + "</section>" +
      '<section class="p c6" data-vbs="observations">' + VR.tete("vbs", t.obsT2, "") +
        kv(t.gps3, nd(t, x.gps_three_bands, lg)) + kv(t.gpsInc, nd(t, x.gps_incomplete, lg)) +
        kv(t.ageEntree, nd(t, x.input_age_s, lg, " s")) + kv(t.alignement, nd(t, x.alignment_wait_s, lg, " s")) +
        kv(t.ageSortie, r.modes && r.modes.synthesizing ? nd(t, x.output_age_s, lg, " s") : "—") +
        kv(t.nlIf, r.narrow_lane === "blocked_by_default_floor" ? t.nlBloque : t.nd) + "</section>";
    if (typeof x.ewl_attempts === "number") {
      h += '<section class="p c12" data-vbs="fixation">' + VR.tete("vbs", t.fixT, "") +
        '<p style="margin:0 0 6px;font-size:13.5px;color:var(--ink2)">' + t.fixX + "</p>" +
        ["ewl", "wl", "nl"].map(function (k) {
          return kv(k.toUpperCase(), [nd(t, x[k + "_attempts"], lg), nd(t, x[k + "_fixed"], lg), nd(t, x[k + "_ratio_fail"], lg)].join(" / "));
        }).join("") + "</section>";
    }
    return h;
  }
  // Distances de la décision : données par un vbsd qui les fournit (ligne « distances: »), sinon dit.
  function distances(lg, t, x) {
    var cles = ["rover_base_km", "rover_family_km", "rover_virtual_km", "cluster_radius_km"];
    if (!cles.some(function (k) { return num(x[k]) !== null; })) { return kv(t.distT, t.nd); }
    var kmn = function (k) { return num(x[k]) === null ? t.nd : km(x[k], lg); };
    return (x.selected_family ? kv(t.famille, VR.esc(x.selected_family)) : "") + kv(t.dBase, kmn("rover_base_km")) + kv(t.dFam, kmn("rover_family_km")) +
      kv(t.dVirt, kmn("rover_virtual_km")) + kv(t.dRayon, kmn("cluster_radius_km"));
  }
  // VBS allumé : chiffres réels de GET /api/v1/vbs.
  function panneCouverture(lg, erreur) {
    if (!erreur) { return ""; }
    var en = lg === "en";
    var motifs = {
      grid_limit: ["La grille dépasse la limite de calcul.", "The grid exceeds the calculation limit."],
      grid_parameters: ["Le pas ou la marge de la grille est invalide.", "Invalid grid spacing or margin."],
      memory: ["Mémoire insuffisante.", "Not enough memory."],
      timeout: ["Le moteur n’a pas répondu à temps.", "The engine timed out."],
      inputs: ["Les fichiers du moteur ne sont pas encore prêts.", "Engine input files are not ready."],
      engine: ["Le moteur n’a pas pu calculer la couverture.", "The engine could not compute coverage."],
      stopped: ["Le calcul a été interrompu.", "Calculation stopped."],
      storage: ["La carte n’a pas pu être enregistrée ou les bases n’ont pas pu être lues.", "The map could not be saved or the bases could not be read."]
    };
    var motif = Object.prototype.hasOwnProperty.call(motifs, erreur.reason) ? motifs[erreur.reason] :
      ["Cause inconnue.", "Unknown cause."];
    return VR.message("warn", (en ? "Last failed calculation · " : "Dernier échec du calcul · ") +
      String(erreur.at || "—").replace("T", " ").replace(/Z$/, " UTC") + ". " + motif[en ? 1 : 0] +
      (en ? " The previous map is kept." : " La carte précédente est conservée."));
  }

  // Ce que la panne demande de savoir ou de faire, sous la carte de l'état.
  function avisMoteur(t, v) {
    var e = v.decide_available ? lanceur(t, v) : null;
    if (e && e.state === "silent") { return VR.message("err", t.okMuet); }
    if (!e || e.state !== "failed") { return ""; }
    return VR.message("err", t.panne(cause(t, e) || t.causes.exited, num(e.exit_code)) + ((v.bases || {}).included === 0 ? t.sansBase : ""));
  }
  function allume(lg, t, v, d) {
    var b = v.bases || {}, s = v.sessions || {}, f = v.files || {};
    var fic = function (x) { return x && x.present ? t.present : t.absent; };
    return VR.ph(t.titre, t.phrase, "") + VR.rang2(lg, "vbs.html", VR.eteints(d.vbs)) + panneCouverture(lg, v.coverage_error) + '<div class="g" data-vbs="haut">' +
      '<section class="p c6" data-vbs="etat">' + VR.tete("caster", t.etat, pastille(t, v)) +
        kv(t.pm, VR.esc(v.mountpoint || "—")) + kv(t.tuiles, VR.esc(v.tiles || "—")) + kv(t.repere, VR.esc(v.frame || "—")) +
        kv(t.decide, v.decide_available ? t.decideOk : t.decideNon) + avisMoteur(t, v) + "</section>" +
      observe(lg, t, v) +
      '<section class="p c6">' + VR.tete("caster", t.bases, "") + kv(t.total, n(b.total, lg)) + kv(t.incluses, n(b.included, lg)) +
        kv(t.fiables, n(b.trusted, lg)) + kv(t.direct, n(b.live, lg)) + "</section>" +
      '<section class="p c6">' + VR.tete("caster", t.rovers, "") + kv(t.roversVbs, n(s.rovers_vbs, lg)) + kv(t.roversPm, n(s.rovers_on_mountpoint, lg)) +
        kv(t.flux, n(s.vbsd_feeds, lg)) + "</section>" +
      '<section class="p c6">' + VR.tete("caster", t.fichiers, VR.esc(f.dir || "")) + kv("base_cache.json", fic(f.base_cache)) +
        kv("coordinates.json", fic(f.coordinates)) + "</section>" + moteur(lg, t, v.runtime) + "</div>" +
      "<!-- vigie:ajouts -->" + couverture(lg, t, v, d) + VigieVbsZones.panneau(lg, d.zones, admin(d), monde, boitePays,
        v.runtime && v.runtime.capabilities && v.runtime.capabilities.zones) + decision(lg, t) + interrupteur(t, d);
  }
  // ---- VBS fictif du mode démonstration (GET /api/v1/demo/vbs) : tout est marqué « fictif », les deux
  // boutons qui agiraient sur le VBS (« Recalculer », interrupteur) sont désactivés.
  function sansClic(html) { return html.replace("cursor:pointer;", "cursor:not-allowed;opacity:.5;"); }
  function interrupteurFictif(lg, t) {
    return '<div class="g"><section class="p c12" data-vbs="interrupteur">' + VR.tete("reglages", t.inter + Vigie.fictif(lg), VR.point("mut", t.fxPastille)) +
      '<p style="margin:0;font-size:13.5px;line-height:1.5;color:var(--ink2);max-width:62ch">' + t.fxInter + "</p>" +
      '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + sansClic(VR.bouton(t.eteindre, { icone: "coupe", attrs: ' data-vbs="eteindre" disabled aria-disabled="true"' })) + "</div></section></div>";
  }
  function fictif(lg, t, d) {
    var x = d.demoVbs, v = x.status || {}, b = v.bases || {}, s = v.sessions || {}, fic = Vigie.fictif(lg);
    var rovers = Array.isArray(x.rovers) ? x.rovers : [], bases = Array.isArray(x.bases) ? x.bases : [];
    var petit = function (c) { return '<span style="font-size:12.5px;color:var(--mut)">' + c + "</span>"; };
    var avis = '<div class="g"><section class="p c12" data-vbs="fictif" style="border-style:dashed">' + VR.tete("vbs", t.fxT + fic, VR.point("mut", t.fxPastille)) +
      '<p style="margin:0 0 6px;font-size:14px;line-height:1.5;color:var(--ink2);max-width:90ch">' + t.fxP1 + "</p>" +
      kv(t.fxReel, d.vbs && typeof d.vbs.enabled === "boolean" ? (d.vbs.enabled ? t.fxReelOn : t.fxReelOff) : t.inconnu) +
      '<p style="margin:10px 0 0;font-size:13px;color:var(--mut)">' + t.fxReelX + "</p></section></div>";
    var etat = '<section class="p c6" data-vbs="etat">' + VR.tete("caster", t.etat + fic, VR.point("mut", t.fxPastille)) +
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
    return VR.ph(t.titre, t.fxPhrase, "") + VR.rang2(lg, "vbs.html", VR.eteints(d.vbs)) + avis + '<div class="g" data-vbs="haut">' + etat + nb + rv + bt + "</div>" + "<!-- vigie:ajouts -->" +
      couverture(lg, t, v, { cov: x.coverage, sondes: x.probes, bases: bases, me: d.me }, true) + decision(lg, t, true) + interrupteurFictif(lg, t);
  }
  // Tuiles du VBS fictif (quelques centaines de ko) : relues seulement quand l'heure du calcul change ;
  // la vue légère (?tiles=false) est relue à chaque fois.
  var couvFictive = null;
  function fictifCharge(api, x, d) {
    if (!x || x.active !== true || x.demo !== true || !x.status || !x.coverage) {
      couvFictive = null;
      d.erreurMode = "demoIndisponible";
      return d;
    }
    var cv = x.coverage || {};
    var tuiles = couvFictive && cv.computed_at && couvFictive.computed_at === cv.computed_at ? Promise.resolve(couvFictive) :
      VR.lire(api, "/api/v1/demo/vbs").then(function (j) {
        return j && j.active === true && j.demo === true && j.coverage && Array.isArray(j.coverage.tiles) ? j.coverage : null;
      });
    return Promise.all([tuiles, chargerMonde()]).then(function (r) {
      couvFictive = r[0];
      d.demoVbs = Object.assign({}, x, { coverage: r[0] });
      return d;
    });
  }
  Vigie.page({
    onglet: "caster.html", sous: "vbs.html", demo: true,
    titre: { fr: "VBS (station virtuelle)", en: "VBS (virtual station)" },
    intervalle: 30000,
    eteints: function (d) { return d && !d.erreurMode && !d.demoVbs ? VR.eteints(d.vbs) : null; },
    charger: function (api) {
      // Même réponse que le bandeau de la coquille. Une panne de la vue
      // fictive n'autorise jamais de revenir aux commandes du service réel.
      return Promise.all([VR.lireVbs(api), VR.lire(api, "/api/v1/vbs/settings"), VR.lire(api, "/api/v1/me"), VR.lire(api, "/api/v1/demo/settings")]).then(function (r) {
        var d = { vbs: r[0], reg: r[1], me: r[2] }, mode = r[3];
        if (mode && mode.active === true) {
          return VR.lire(api, "/api/v1/demo/vbs?tiles=false").then(function (x) { return fictifCharge(api, x, d); });
        }
        couvFictive = null;
        if (!mode || (mode.active !== false && mode.enabled !== false)) { d.erreurMode = "modeInconnu"; return d; }
        if (!d.vbs || d.vbs.enabled !== true) { return d; }
        // VBS allumé : la vue détaillée (couverture, sondes, bases ; le fond du monde une fois).
        return Promise.all([VR.lire(api, "/api/v1/vbs/coverage"), VR.lire(api, "/api/v1/vbs/probes"), VR.lire(api, "/api/v1/rovers/map"), chargerMonde(),
          VR.lire(api, "/api/v1/vbs/coverage/assessment"), VR.lire(api, "/api/v1/vbs/zones/settings")]).then(function (x) {
          d.cov = x[0];
          d.zones = x[5] && typeof x[5] === "object" ? x[5] : null;
          d.eval = x[4] && typeof x[4] === "object" ? x[4] : null;
          d.sondes = Array.isArray(x[1]) ? x[1] : [];
          d.bases = (x[2] && Array.isArray(x[2].features) ? x[2].features : []).filter(function (f) {
            return f && f.properties && f.properties.kind === "base" && f.properties.demo !== true && f.geometry && Array.isArray(f.geometry.coordinates);
          }).map(function (f) { return { lon: Number(f.geometry.coordinates[0]), lat: Number(f.geometry.coordinates[1]), mp: String(f.properties.mountpoint || "") }; })
            .filter(function (b) { return isFinite(b.lat) && isFinite(b.lon); });
          return d;
        });
      });
    },
    contenu: function (lg, d) {
      var t = TXT[lg];
      contexteVbs(d);
      if (d.erreurMode) { return VR.ph(t.titre, "", "") + VR.rang2(lg, "vbs.html", VR.eteints(d.vbs)) + '<div class="g"><section class="p c12">' + VR.inconnu(lg, t[d.erreurMode]) + "</section></div>"; }
      if (d.demoVbs) { return fictif(lg, t, d); }
      if (!d.vbs || typeof d.vbs.enabled !== "boolean") { return VR.ph(t.titre, t.phrase, "") + VR.rang2(lg, "vbs.html", VR.eteints(d.vbs)) + '<div class="g"><section class="p c12">' + VR.inconnu(lg, t.inconnu) + "</section></div>"; }
      var outilsVbs = typeof VigieVbsAdmin === "undefined" ? "" : VigieVbsAdmin.boutons(lg, d);
      if (d.vbs.enabled) { return allume(lg, t, d.vbs, d) + outilsVbs; }
      var ad = admin(d);
      // Message du dernier changement dans la carte « fonction éteinte », sous ses boutons.
      return VR.ph(t.titre, t.phrase, "") + VR.rang2(lg, "vbs.html", VR.eteints(d.vbs)) + '<div class="g">' + VR.eteinte({ pastille: d.vbs.decide_available === false ? t.pasInstalle : t.pastille, titre: t.h2, phrases: d.vbs.decide_available === false ? [t.sansProgramme].concat(ad ? [] : [t.p2Lecteur]) : [t.p1].concat(d.vbs.engine && d.vbs.engine.state === "silent" ? [t.eteintMuet] : [], [ad ? t.p2 : t.p2Lecteur]),
        actions: (ad ? VR.bouton(t.allumer, { primaire: true, icone: "coupe", attrs: ' data-vbs="allumer"' }) : "") +
          VR.bouton(t.manuel, { icone: "fleche", attrs: ' data-vbs="manuel"' }) }).replace(/<\/section>$/, msg() + "</section>") + "</div>" + outilsVbs;
    },
    destination: function (id, main, d, o) {
      if (typeof VigieVbsAdmin !== "undefined") { VigieVbsAdmin.destination(id, main, d, o); }
    },
    brancher: function (main, d, o) {
      if (typeof VigieVbsAdmin !== "undefined") { VigieVbsAdmin.brancher(main, d, o); }
      VR.suivre(o);
      VR.brancherReessayer(main, o);
      var va = main.querySelector('[data-vbs="voir-ancien"]');
      if (va) { va.addEventListener("click", function () { voirAncien = !voirAncien; o.rendre(); }); }
      main.querySelectorAll('button[data-vbs="vue"]').forEach(function (v) {
        v.addEventListener("click", function () { niveau = v.getAttribute("data-vue"); o.rendre(); });
      });
      if (!d.demoVbs && d.zones) {
        var tz = (d.cov && Array.isArray(d.cov.tiles) ? d.cov.tiles : []).filter(function (x) { return num(x.clat) !== null && num(x.clon) !== null; });
        var ap = d.bases || [], c0 = tz.length ? [num(tz[0].clon), num(tz[0].clat)] : ap.length ? [ap[0].lon, ap[0].lat] : null, fz = c0 && paysA(c0[0], c0[1]);
        VigieVbsZones.brancher(main, d.zones, o, fz && fz.properties ? fz.properties.id : null);
      }
      var t = TXT[o.langue()];
      var b = main.querySelector('button[data-vbs="manuel"]');
      if (b) { b.addEventListener("click", function () { location.assign("/manuel"); }); }
      // Allumer ou éteindre : confirmation, PUT /api/v1/vbs/settings, message dans la carte, relecture du hub.
      var regler = function (bt, on) {
        if (d.demoVbs || d.erreurMode || Vigie.demo() || bt.disabled) { return; }
        var servis = d.vbs && num((d.vbs.sessions || {}).rovers_vbs);
        if (!VR.confirmer(on ? t.confAllumer : t.confEteindre + (servis ? t.confServis(servis) : ""))) { return; }
        bt.disabled = true;
        o.api("/api/v1/vbs/settings", { methode: "PUT", corps: { enabled: on } }).then(function (r) {
          var attente = r && r.caster && r.caster.synced === false;
          var sans = on && d.vbs && d.vbs.decide_available === false;
          var muet = on && !sans && d.vbs && d.vbs.engine && d.vbs.engine.state === "silent";
          message = { sorte: attente || sans || muet ? "warn" : "ok", texte: (sans ? t.okAbsent : muet ? t.okMuet : on ? t.okAllume : t.okEteint) + (attente ? t.casterAttente : "") };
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
          if (d.erreurMode || Vigie.demo()) { return; }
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
        fo.addEventListener("input", function () {
          pos.lat = fo.elements.lat.value;
          pos.lon = fo.elements.lon.value;
          if (decision0 || messageDec || enAttente) { oublierDecision(); o.rendre(); }
        });
        fo.addEventListener("submit", function (ev) {
          ev.preventDefault();
          var fx = !!d.demoVbs;
          if (enAttente || d.erreurMode || fx !== Vigie.demo()) { return; }
          oublierDecision();
          pos.lat = fo.elements.lat.value.trim();
          pos.lon = fo.elements.lon.value.trim();
          var la = Number(pos.lat.replace(",", ".")), lo = Number(pos.lon.replace(",", "."));
          if (pos.lat === "" || pos.lon === "" || !isFinite(la) || !isFinite(lo) || Math.abs(la) > 90 || Math.abs(lo) > 180) {
            messageDec = { sorte: "err", texte: t.decInvalide };
            decision0 = null;
            o.rendre();
            return;
          }
          var numero = demande;
          enAttente = true;
          o.rendre();
          // VBS fictif : décision inventée par le hub (jamais vbsd).
          o.api((fx ? "/api/v1/demo/vbs/decide" : "/api/v1/vbs/decide") + "?lat=" + encodeURIComponent(la) + "&lon=" + encodeURIComponent(lo)).then(function (r) {
            if (numero !== demande || fx !== Vigie.demo()) { return; }
            enAttente = false;
            messageDec = null;
            decision0 = r && typeof r === "object" ? r : null;
            o.rendre();
          }, function (e) {
            if (numero !== demande || fx !== Vigie.demo()) { return; }
            enAttente = false;
            messageDec = { sorte: "err", texte: (fx ? t.fxDecEchec : t.decEchec) + VR.raison(e, o.langue()) };
            decision0 = null;
            o.rendre();
          });
        });
      }
      // Clic sur une tuile, une base ou une sonde : position remplie (data-pos="lat lon libellé").
      var ca = main.querySelector('svg[data-vbs="carte"]');
      if (observateur) { observateur.disconnect(); observateur = null; }
      if (ca) {
        placerNoms(ca);
        observateur = new MutationObserver(function () { placerNoms(ca); });
        observateur.observe(ca, { attributes: true, attributeFilter: ["viewBox"] });
      }
      if (ca && fo) {
        var choisir = function (el, clavier) {
          if (!el || !!d.demoVbs !== Vigie.demo()) { return; }
          var m = /^(\S+) (\S+) (.*)$/.exec(el.getAttribute("data-pos") || "");
          if (!m) { return; }
          oublierDecision();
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
          if (f2) {
            f2.scrollIntoView({ block: "nearest" });
            if (clavier) { f2.elements.lat.focus({ preventScroll: true }); }
          }
        };
        ca.addEventListener("click", function (ev) { choisir(ev.target.closest("[data-pos]"), false); });
        // Une seule tabulation même sur une carte de plusieurs milliers de tuiles.
        var points = Array.from(ca.querySelectorAll("[data-pos]"));
        var actif = points.indexOf(document.activeElement);
        if (actif < 0) { actif = 0; }
        points.forEach(function (el, i) {
          el.setAttribute("role", "button");
          el.setAttribute("tabindex", i === actif ? "0" : "-1");
        });
        ca.addEventListener("keydown", function (ev) {
          var i = points.indexOf(ev.target);
          if (i < 0 || ev.altKey || ev.metaKey || ev.ctrlKey) { return; }
          if (ev.key === "Enter" || ev.key === " ") { ev.preventDefault(); choisir(ev.target, true); return; }
          if (!/^Arrow(Left|Right|Up|Down)$/.test(ev.key)) { return; }
          ev.preventDefault();
          points[actif].setAttribute("tabindex", "-1");
          actif = (i + (/Left|Up/.test(ev.key) ? -1 : 1) + points.length) % points.length;
          points[actif].setAttribute("tabindex", "0");
          points[actif].focus();
        });
      }
    }
  });
})();
