// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Calculs GNSS › Ginan, SSR régional. Page remplie avec les données du hub :
//   GET   /api/v1/ssr              configuration de Ginan (interrupteur, point de montage, orbites de
//                                   départ), source « ginan » et ses jours relevés, état écrit par
//                                   gnss-ssr (bases données, bases écartées et raison, flux reçu) ;
//   GET   /api/v1/bases?limit=2000 bases du hub (nombre, interrupteur Ginan de chaque base) ;
//   GET   /api/v1/host/resources   mémoire du service Ginan relevée par l'agent de la machine ;
//   GET   /api/v1/ppp              PPP des bases (réglages, bases suivies, état du combiné) ;
//   PATCH /api/v1/ssr              orbites de départ, réglages de Ginan, combinaison SSR (opérateur) ;
//   PATCH /api/v1/ssr/sources/{id} « Mêler au combiné (poids 1) » (opérateur, après confirmation) ;
//   PATCH /api/v1/ppp              réglages du PPP des bases et du contrôle par les voisines (opérateur).
// Fonctions reprises (#/moteur : onglets « Ginan », « PPP des bases », « Combinaison SSR »). Partie ajoutée (après <!-- vigie:ajouts -->) : réglages et dernière
// génération de Ginan, PPP des bases, contrôle par les voisines, combinaison SSR.
// « Ce que Ginan publie » : messages et cadences que le hub demande à Ginan dans la configuration
// qu'il lui écrit (src/ginan.c) ; ce que Ginan publie vraiment n'est pas relu ici.
// Mode démonstration (hub sans vraie base ni caster public) : un Ginan FICTIF « en marche » et des
// calculs PPP fictifs (GET /api/v1/demo/ginan, routes_demo_calculs.c) remplacent la vue : bases données
// et écartées, PPP des bases (précision, ambiguïtés, résidus), convergence sur 2 h, écart à la position
// déclarée. Tout est marqué « fictif » ; ni /api/v1/ssr, ni /api/v1/ppp, ni /api/v1/bases, ni
// /api/v1/host/resources ne sont lus ; Ginan n'est jamais appelé ; tous les boutons et champs sont
// désactivés. La page revient au vrai Ginan dès que le mode s'éteint.
/* global Vigie, VR, VC */
(function () {
  "use strict";
  var ICO_NOTES = '<rect x="3" y="7" width="18" height="10" rx="2"/><path d="M7 12h.01M10.500 12h.01M15 12h3"/>';
  var TXT = {
    fr: {
      titre: "SSR et PPP",
      phrase: "Ginan est l’outil libre de Geoscience Australia. Installé à part sur le serveur du hub et allumé ici, il calcule des horloges et des biais de satellites à partir de vos bases, et publie un flux SSR régional.",
      notes: "Notes de mise en route", aide: "/manuel#moteur",
      chip: { eteint: "Ginan désactivé", sansEtat: "Aucun état de Ginan (service gnss-ssr ?)", marche: "Ginan en marche", absent: "Ginan configuré, flux absent", no_dir: "Dossier de Ginan non défini",
        error: "Ginan en erreur", disabled: "Ginan désactivé" },
      // Interrupteur, programme installé ou non, ce qu'il faut prévoir (limites de docker-compose.yml, profil « ginan »).
      programme: "Programme", prog: { present: "installé", arrete: function (e) { return "installé, conteneur arrêté (" + e + ")"; }, absent: "non installé sur ce serveur", inconnu: "inconnu : pas de relevé du serveur", illisible: "inconnu : le serveur n’a pas pu lire ses services" },
      chipSansProg: "Ginan allumé, programme non installé", fluxAucun: "aucun : rien n’est publié", interG: "Ginan", inter: { on: "allumé", off: "éteint" },
      prevoir: function (t) { return "<b>Avant d’allumer.</b> Ginan, un programme à part, demande un serveur de 16 Go de mémoire" + (t ? " ; celui-ci en a " + t : " (mémoire de celui-ci inconnue)") + "."; },
      installerT: "Comment l’installer",
      installerP: ["Ginan s’installe d’office avec le hub sur un serveur x86-64 de 16 Go de mémoire au moins, avec 30 Go libres sur le disque. S’il manque ici, relancez <code>sudo ./deploy/update.sh</code> dans le dossier du hub : la sortie dit pourquoi.",
        "Pour l’installer avec moins de mémoire, écrivez d’abord <code>HUB_GINAN=on</code> dans le fichier <code>.env</code>.",
        "Sur ARM64 (Raspberry Pi), construisez aussi l’image et donnez son nom dans <code>GINAN_IMAGE</code>."],
      installerX: "Ginan peut prendre jusqu’à 8 Go de mémoire et 4 cœurs, et sa base de données 1 Go de plus (limites d’origine ; <code>GINAN_MEMORY</code> et <code>GINAN_CPUS</code> règlent celles du calcul). L’interrupteur de cette page n’installe rien. Guide complet : <code>tiers/ginan/LISEZMOI.md</code>.",
      allumerQ: { absent: "Le programme Ginan n’est pas installé sur ce serveur : rien ne sera publié tant qu’il manque. Allumer quand même ?", inconnu: "Le hub ne sait pas si le programme Ginan est installé sur ce serveur. Il peut prendre jusqu’à 9 Go de mémoire avec sa base de données. Allumer ?",
        present: "Allumer Ginan ? Il peut prendre jusqu’à 9 Go de mémoire avec sa base de données." },
      eteindreQ: function (m) { return "Éteindre Ginan ? Le caster n’acceptera plus son flux " + m + " : un rover qui l’utilise ne reçoit plus rien."; },
      details: "Réglages et détails de Ginan",
      utilise: { t: "Réellement utilisé maintenant", tOff: "Ce que Ginan utiliserait", eph: "éphémérides radiodiffusées seules", comb: function (m) { return "la sortie combinée " + m; }, mp: function (m) { return "le flux SSR " + m; } },
      utiliseP: { combOff: "Le réglage est « Sortie combinée » (valeur d’origine), mais la combinaison SSR est éteinte : Ginan part donc des éphémérides seules. Si vous allumez la combinaison plus tard, il partira de sa sortie et ne pourra plus y être mêlé. Pour l’éviter, choisissez « Éphémérides seules ».",
        combOn: "« Sortie combinée » est aussi la valeur d’origine du hub. Pour pouvoir mêler Ginan au combiné, choisissez « Éphémérides seules »." },
      flux: "Flux publié", donnees: "Bases données à Ginan", sur: function (a, b) { return a + " sur " + b; }, role: "Rôle", memoire: "Mémoire", recu: "Flux reçu",
      roles: { obs: "observateur (poids 0)", mele: function (p) { return "mêlé (poids " + p + ")"; }, aucun: "source « ginan » absente" },
      memSur: function (m, t) { return m + " sur " + t; }, inconnue: "inconnue", enDirect: "en direct",
      pret: "Prête à mêler ?", pretDroite: function (n) { return n + (n > 1 ? " jours" : " jour") + " sur 3"; },
      pretP: "Ginan est d’abord <b>comparé</b> au combiné sans y entrer. Il devient « prêt à mêler » après <b>3 jours d’affilée</b> d’écarts faibles : moins de 5 cm en radial, 10 cm en tangentiel, normal et horloge, sur au moins 6 h de relevés et 90 % des minutes.",
      joursAria: function (n) { return "Écarts par jour : " + n + (n > 1 ? " jours faibles" : " jour faible") + " d’affilée"; },
      jour: { faibles: "faibles", eleves: "élevés", peu: "trop peu de relevés", rien: "aucun relevé", enCours: function (x) { return "en cours · " + x; } },
      meler: "Mêler au combiné (poids 1)",
      pourquoi: { demain: function (n) { return n <= 1 ? "Possible demain si l’écart reste faible ; une confirmation sera demandée." : "Possible dans " + n + " jours si l’écart reste faible ; une confirmation sera demandée."; },
        echoOff: "Impossible avec ce réglage : si la combinaison est allumée, Ginan partira de sa sortie et ses orbites reviendraient en écho. Choisissez « Éphémérides seules ».", echo: "Impossible : Ginan part de la sortie combinée, ses orbites reviendraient en écho.", deja: function (p) { return "Ginan est déjà mêlé (poids " + p + ")."; },
        aucune: "La source « ginan » n’est pas déclarée : allumez Ginan en haut de la page.", desactivee: "La source « ginan » est désactivée : activez-la dans Sources SSR pour la comparer.",
        pret: "Une confirmation sera demandée.", lecture: "Seuls les opérateurs et les administrateurs peuvent mêler une source." },
      sansSource: "Aucun jour relevé : la source « ginan » n’existe pas encore.",
      orb: "Orbites de départ", orbP: "Ginan a besoin d’orbites de départ. Le choix décide s’il pourra ensuite être mêlé au combiné.",
      orbNone: ["Éphémérides seules", "Indépendant du combiné : Ginan peut ensuite y être mêlé."],
      orbComb: ["Sortie combinée du hub", "Plus précis au départ, mais Ginan ne pourra jamais être mêlé : ses orbites reviendraient en écho. GINAN0 servirait alors directement aux rovers."],
      orbMp: ["Un autre flux SSR", "Par exemple un fournisseur public, choisi dans la liste des sources."],
      orbMpVal: function (m) { return "Un autre flux SSR : " + m; },
      orbQ: { none: "Ginan partira des éphémérides radiodiffusées seules. Enregistrer ce choix ?", combined: "Ginan partira de la sortie combinée du hub : il ne pourra plus être mêlé. Enregistrer ce choix ?" },
      // Demandé et observé (GET /api/v1/ssr/ginan/observation, propre au hub C, lecture éteinte par défaut).
      obs: { titre: "Ginan : demandé et observé", droite: "lecture du flux sur le caster du hub", demande: "Demandé", observe: "Observé", controle: "Contrôle",
        dem: function (on, m) { return on ? "Ginan allumé, flux attendu sur " + m : "Ginan éteint, aucun flux attendu sur " + m; },
        eteint: "non observé (lecture éteinte)", attente: "pas encore contrôlé",
        etats: { publie: "publie", perime: "périmé", muet: "muet", absent: "absent" },
        exploit: function (u, n) { return u + " satellites exploitables sur " + n; }, recent: function (s) { return "correction la plus récente il y a " + s; },
        il: function (s) { return "il y a " + s; },
        divT: "Divergence entre demandé et observé", divergence: function (h, c) { return "depuis " + h + " : " + c; }, concorde: "Demandé et observé concordent.",
        note: "Le hub lit le flux de Ginan comme un client, sur son propre caster, avec son compte de service, pendant 15 s par période de 30 s. Lecture éteinte : le hub ne s’y connecte pas.",
        lecture: "Lecture du flux",
        msgOn: "Lecture du flux de Ginan allumée.", msgOff: "Lecture du flux de Ginan éteinte ; le dernier contrôle est effacé." },
      publie: function (m, on) { return (on ? "Ce que Ginan publie sur " : "Ce que Ginan publierait sur ") + m; }, publieOff: ["Éteint : rien n’est publié.", "Allumé, Ginan devrait publier ce qui suit."], publieAbsent: ["Flux absent : rien n’est publié.", "Quand il tourne, Ginan doit publier ce qui suit."], rtcm: "RTCM SSR",
      orbHor: "Orbites et horloges", biaisCode: "Biais de code", biaisPhase: "Biais de phase", iono: "Ionosphère (VTEC)", toutes: function (s) { return "toutes les " + s + " s"; },
      ionoNon: "non demandée à Ginan par le hub",
      publieNote: "Messages demandés par le hub dans la configuration qu’il écrit pour Ginan : 1060, 1059 et 1265 (GPS), 1243, 1242 et 1267 (Galileo). Les biais de phase, cohérents avec les horloges, permettent au rover de fixer ses ambiguïtés en PPP.",
      ecartees: "Bases écartées", ecarteesP: "Une base n’est donnée à Ginan qu’avec son antenne réelle et une position de référence (le hub en tire la position de l’antenne dans le repère ITRF2020).",
      cat: { ref: ["Bases sans position de référence", "la fiche de chaque base propose de la valider"], ant: ["Antenne inconnue ou « NONE »", "l’antenne réelle est indispensable au calcul"],
        off: ["Interrupteur Ginan coupé", "choix du propriétaire ou de l’opérateur"], autre: "raison donnée par le hub" },
      voir: function (n) { return "Voir les " + n + (n > 1 ? " bases" : " base"); }, aucuneEcartee: "Aucune base écartée.",
      inconnu: "L’état de Ginan n’a pas pu être lu.",
      // partie ajoutée
      reglages: "Réglages de Ginan", gMp: "Point de montage du flux de Ginan",
      gOrbMp: "Flux SSR des orbites (si « un autre flux SSR »)", gEnregistrer: "Enregistrer les réglages de Ginan",
      gAide: "L’interrupteur de Ginan est en haut de la page : allumé, le hub écrit sa configuration réseau (HUB_GINAN_DIR) et le caster accepte son flux. Les bases se donnent à Ginan une par une (fiche de la base, « Ginan ») ; il faut l’antenne réelle et une position de référence. La source SSR « ginan » est déclarée désactivée, de poids 0 : activée, elle est comparée au combiné sans y entrer.",
      generation: "Dernière génération", genStatut: { disabled: "désactivé", no_dir: "dossier non défini", written: "fichiers écrits", unchanged: "à jour", error: "erreur" },
      genFichiers: "Fichiers réécrits", genControle: "Contrôle", genFlux: function (m) { return "Flux publié sur " + m; }, enService: function (h) { return "en service depuis " + h; },
      vuIl: function (h) { return "absent · vu " + h; }, jamaisVu: "absent · jamais vu", genAucune: "Aucune génération : service gnss-ssr en marche ?", genEteint: "Ginan désactivé.",
      donneesCols: ["Récepteur", "Base", "Antenne"], ecarteesCols: ["Base", "Raison"], ecarteesTitre: "Bases écartées : détail",
      ppp: "PPP des bases", pppP: "Chaque base suivie est calculée en PPP-AR statique avec les corrections SSR du hub ; l’écart à sa référence est le contrôle de coordonnées. Le suivi s’active base par base dans la fiche de la base.",
      pMp: "Point de montage SSR (vide : sortie combinée)", pItv: "Cadence des solutions (s, 1 à 60)", pLog: "Historique toutes les (s, 5 à 3600)", pWarn: "Seuil d’alerte d’écart (m)",
      pAr: "Résolution des ambiguïtés (PPP-AR)", pAtmo: "Atmosphère régionale : extraire ZWD et ionosphère des bases fixées, publier le champ VTEC dans le flux combiné",
      pIono: "Contrainte ionosphérique (PPP-RTK) : appliquer le VTEC reçu aux PPP des bases", pEnregistrer: "Enregistrer les réglages PPP",
      pEffectif: function (m, d, c) { return "Corrections SSR lues sur " + m + (d === true ? " (point de montage désigné)." : d === false ? (c ? " (sortie combinée)." : " (sortie combinée, dont la combinaison est désactivée).") : "."); },
      pCols: ["Base", "Statut", "Est", "Nord", "Haut", "σ E / N / U", "Sat.", "Fixation", "Corrections SSR", "Depuis"], pVide: "Aucune base suivie en PPP.",
      pStatut: { connecting: "connexion", waiting: "en attente", converging: "convergence", float: "flottant", fixed: "fixé", down: "flux absent", error: "erreur", no_reference: "pas de voisine", aucun: "sans état" },
      fixee: "fixée", flottante: "flottante", majIl: function (h) { return "mis à jour " + h; },
      pCompte: function (l) { return l; }, sansRef: "sans référence", age: function (s) { return "âge " + s + " s"; },
      voisines: "Contrôle par les voisines", voisinesP: "Lignes de base continues depuis les bases voisines (éphémérides radiodiffusées, ambiguïtés fixées) : écarts millimétriques sans SSR.",
      vKm: "Rayon de recherche d’une voisine (km)", vN: "Voisines par base (1 à 6 ; 2 ou plus pour l’ajustement réseau)", vEnregistrer: "Enregistrer le contrôle par les voisines",
      combi: "Combinaison SSR", combiEtat: "État de la combinaison SSR", combiReg: "Réglages de la combinaison SSR", combiP: "Fournisseurs SSR combinés et publiés en IGS SSR sur un point de montage du caster.",
      cStatut: { disabled: "désactivée", waiting: "en attente", combining: "combinaison", publishing: "publication", error: "erreur" }, cAucun: "Aucun état écrit : service gnss-ssr en marche ?", cEteinte: "Combinaison désactivée : aucun état.",
      cKpi: ["Satellites", "Fournisseurs", "Éphémérides", "Dispersion orbite", "Dispersion horloge", "Messages publiés", "Octets publiés", "IOD SSR", "Dernière combinaison"],
      cSats: function (n) { return "Satellites combinés (" + n + ")"; }, cSatsCols: ["Satellite", "Fournisseurs", "Dispersion orbite", "Dispersion horloge", "IODE"],
      cAtmo: function (n, v, s) { return "Atmosphère régionale : " + n + " bases · VTEC au centre " + v + " TECU ± " + s; },
      cGrad: function (a, b, z, la, lo) { return "Gradients lat / lon " + a + " / " + b + " TECU/° · ZWD " + z + " mm · centre " + la + ", " + lo; },
      cAtmoBases: function (l) { return "Champ VTEC/ZWD ajusté sur " + l + ", publié en message VTEC (IGS SSR 201) dans le flux combiné."; },
      cBiais: function (l) { return "Biais de code récepteur estimés : " + l; },
      cAtmoVide: function (d) { return "Atmosphère régionale activée : " + (d || "aucune base fixée récente") + "."; }, cDepuis: "Depuis",
      cEn: "Combinaison et publication activées", cOut: "Point de montage de sortie", cItv: "Cadence (s, 1 à 60)", cClk: "Écart d’horloge toléré (m)", cOrb: "Écart d’orbite toléré (m)",
      cMin: "Fournisseurs minimum (1 à 16)", cPb: "Biais de phase repris de", cPbAucun: "aucun", cProv: "Provider ID IGS SSR (0 à 65535)", cSol: "Solution ID (0 à 15)",
      cEph: "Flux d’éphémérides du réseau publié sur le caster", cEphMp: "Point de montage des éphémérides", cEnregistrer: "Enregistrer la configuration SSR",
      cConso: function (m, s, b) { return "Sessions sur " + m + " : " + s + " · bases suivies en PPP : " + b; },
      lecture: "Seuls les opérateurs et les administrateurs peuvent changer ces réglages.",
      msg: { echec: "Échec : ", mp: "Point de montage invalide : lettres, chiffres, « _ », « - », « . ».", melee: "Ginan mêlé à la combinaison (poids 1).", orb: "Orbites de départ enregistrées.",
        ginan: "Réglages de Ginan enregistrés.", gOn: "Ginan allumé.", gOnAbsent: "Ginan allumé dans le hub, mais son programme n’est pas installé : rien n’est publié.", gOff: "Ginan éteint.", brouillon: "Enregistrez d’abord les réglages de Ginan que vous avez changés.", ppp: "Réglages PPP enregistrés ; gnss-ppp les applique à sa prochaine lecture.", ssr: "Configuration SSR enregistrée.",
        itv: "Cadence : 1 à 60 s.", log: "Historique : 5 à 3 600 s.", warn: "Seuil d’alerte : 0,001 à 10 m.", km: "Rayon : 1 à 500 km.", n: "Voisines : un entier de 1 à 6.",
        tol: "Écarts tolérés : 0,01 à 10 m.", min: "Fournisseurs minimum : un entier de 1 à 16.", ids: "Provider ID : 0 à 65535 ; solution ID : 0 à 15.", orbMp: "Choisissez le flux SSR des orbites dans « Réglages de Ginan »." },
      melerQ: "Mêler Ginan à la combinaison (poids 1) ? Ses corrections entrent dans le flux servi aux rovers. Ne le faire qu’après plusieurs jours d’écarts faibles.",
      // mode démonstration
      fxPhrase: "Démonstration : un Ginan fictif et des calculs PPP fictifs sur les bases fictives, pour montrer à quoi ressemble cette page.",
      fxT: "Ginan et PPP fictifs (mode démonstration)", fxPastille: "En marche (fictif)",
      fxP1: "Tout ce qui suit est inventé : état de Ginan, bases données et écartées, solutions PPP, convergence, écarts. Ginan n’est pas appelé, aucun flux réel n’est lu, rien n’est téléchargé et rien n’est écrit (ni configuration, ni caster, ni sourcetable). Les boutons et les champs sont désactivés : ils ne s’appliquent pas aux calculs fictifs.",
      fxReelX: "Le mode démonstration s’éteint tout seul à la première vraie base ; la page montre alors le vrai Ginan.",
      fxConv: "Convergence PPP des bases", fxConvDroite: "écart horizontal, 2 heures",
      fxConvAria: "Écart horizontal de la position PPP à la position déclarée, sur 2 heures, échelle logarithmique",
      fxConvNote: "Échelle logarithmique. Chaque calcul part de zéro : quelques décimètres au début, puis la précision s’améliore ; une fois les ambiguïtés fixées (trait épais), l’écart reste sous le centimètre. Les calculs fictifs reprennent périodiquement, pour montrer la convergence. Ligne pointillée : seuil d’alerte.",
      fxComp: "Position PPP et position déclarée", fxCompCols: ["Base", "Statut", "Position déclarée", "Position PPP", "Écart horizontal", "Écart vertical", "Ambiguïtés", "Résidus code · phase", "Calcul depuis"],
      fxAmb: function (a, b, r) { return a + " / " + b + " fixées · ratio " + r; }, fxAmbFlot: function (b) { return b + " estimées, flottantes"; }, fxFluxAbsent: "flux absent", fxSansRef: "sans référence",
      fxCompNote: "Écart de la position calculée en PPP à la position déclarée de la base ; au-delà du seuil d’alerte (5 cm), la valeur est en rouge : ici DEMO05 a une hauteur déclarée fausse de 7 cm (fictif)."
    },
    en: {
      titre: "SSR and PPP",
      phrase: "Ginan is Geoscience Australia's open-source tool. Installed separately on the hub server and turned on here, it computes satellite clocks and biases from your bases, and publishes a regional SSR stream.",
      notes: "Setup notes", aide: "/help#engine",
      chip: { eteint: "Ginan off", sansEtat: "No Ginan state (gnss-ssr service?)", marche: "Ginan running", absent: "Ginan configured, stream missing", no_dir: "Ginan folder not set",
        error: "Ginan in error", disabled: "Ginan off" },
      programme: "Program", prog: { present: "installed", arrete: function (e) { return "installed, container stopped (" + e + ")"; }, absent: "not installed on this server", inconnu: "unknown: no reading from the server", illisible: "unknown: the server could not read its services" },
      chipSansProg: "Ginan on, program not installed", fluxAucun: "none: nothing is published", interG: "Ginan", inter: { on: "on", off: "off" },
      prevoir: function (t) { return "<b>Before turning it on.</b> Ginan, a separate program, needs a server with 16 GB of memory" + (t ? "; this one has " + t : " (this one’s memory is unknown)") + "."; },
      installerT: "How to install it",
      installerP: ["Ginan is installed with the hub on an x86-64 server with at least 16 GB of memory and 30 GB free on the disk. If it is missing here, run <code>sudo ./deploy/update.sh</code> again in the hub folder: its output says why.",
        "To install it with less memory, first write <code>HUB_GINAN=on</code> in the <code>.env</code> file.",
        "On ARM64 (Raspberry Pi), also build the image and give its name in <code>GINAN_IMAGE</code>."],
      installerX: "Ginan can take up to 8 GB of memory and 4 cores, and its database 1 GB more (default limits; <code>GINAN_MEMORY</code> and <code>GINAN_CPUS</code> set those of the computation). The switch on this page installs nothing. Full guide: <code>tiers/ginan/LISEZMOI.md</code>.",
      allumerQ: { absent: "The Ginan program is not installed on this server: nothing will be published while it is missing. Turn on anyway?", inconnu: "The hub does not know whether the Ginan program is installed on this server. It can take up to 9 GB of memory with its database. Turn on?",
        present: "Turn Ginan on? It can take up to 9 GB of memory with its database." },
      eteindreQ: function (m) { return "Turn Ginan off? The caster will no longer accept its stream " + m + ": a rover using it receives nothing more."; },
      details: "Ginan settings and details",
      utilise: { t: "Really used now", tOff: "What Ginan would use", eph: "broadcast ephemerides only", comb: function (m) { return "the combined output " + m; }, mp: function (m) { return "the SSR stream " + m; } },
      utiliseP: { combOff: "The setting is “Combined output” (default value), but the SSR combination is off: Ginan therefore starts from ephemerides only. If you turn the combination on later, it will start from its output and can no longer be mixed into it. To avoid this, choose “Broadcast ephemerides only”.",
        combOn: "“Combined output” is also the hub's default value. To be able to mix Ginan into the combination, choose “Broadcast ephemerides only”." },
      flux: "Published stream", donnees: "Bases given to Ginan", sur: function (a, b) { return a + " of " + b; }, role: "Role", memoire: "Memory", recu: "Stream received",
      roles: { obs: "observer (weight 0)", mele: function (p) { return "mixed (weight " + p + ")"; }, aucun: "no “ginan” source" },
      memSur: function (m, t) { return m + " of " + t; }, inconnue: "unknown", enDirect: "live",
      pret: "Ready to mix?", pretDroite: function (n) { return n + (n === 1 ? " day" : " days") + " of 3"; },
      pretP: "Ginan is first <b>compared</b> with the combination without entering it. It becomes “ready to mix” after <b>3 days in a row</b> of low offsets: under 5 cm radial, 10 cm along-track, cross-track and clock, over at least 6 h of readings and 90 % of minutes.",
      joursAria: function (n) { return "Offsets per day: " + n + (n === 1 ? " low day" : " low days") + " in a row"; },
      jour: { faibles: "low", eleves: "high", peu: "too few readings", rien: "no reading", enCours: function (x) { return "in progress · " + x; } },
      meler: "Mix into the combination (weight 1)",
      pourquoi: { demain: function (n) { return n <= 1 ? "Possible tomorrow if the offset stays low; a confirmation will be asked." : "Possible in " + n + " days if the offset stays low; a confirmation will be asked."; },
        echoOff: "Impossible with this setting: if the combination is turned on, Ginan will start from its output and its orbits would come back as an echo. Choose “Broadcast ephemerides only”.", echo: "Impossible: Ginan starts from the combined output, its orbits would come back as an echo.", deja: function (p) { return "Ginan is already mixed (weight " + p + ")."; },
        aucune: "The “ginan” source is not declared: turn Ginan on at the top of the page.", desactivee: "The “ginan” source is disabled: enable it in SSR sources to compare it.",
        pret: "A confirmation will be asked.", lecture: "Only operators and administrators can mix a source." },
      sansSource: "No recorded day: the “ginan” source does not exist yet.",
      orb: "Starting orbits", orbP: "Ginan needs starting orbits. The choice decides whether it can later be mixed into the combination.",
      orbNone: ["Broadcast ephemerides only", "Independent of the combination: Ginan can later be mixed into it."],
      orbComb: ["Hub's combined output", "More accurate at first, but Ginan could never be mixed: its orbits would come back as an echo. GINAN0 would then serve rovers directly."],
      orbMp: ["Another SSR stream", "For instance a public provider, chosen from the source list."],
      orbMpVal: function (m) { return "Another SSR stream: " + m; },
      orbQ: { none: "Ginan will start from broadcast ephemerides only. Save this choice?", combined: "Ginan will start from the hub's combined output: it can no longer be mixed. Save this choice?" },
      obs: { titre: "Ginan: requested and observed", droite: "stream read on the hub caster", demande: "Requested", observe: "Observed", controle: "Check",
        dem: function (on, m) { return on ? "Ginan on, stream expected on " + m : "Ginan off, no stream expected on " + m; },
        eteint: "not observed (reading off)", attente: "not checked yet",
        etats: { publie: "publishing", perime: "stale", muet: "silent", absent: "absent" },
        exploit: function (u, n) { return u + " usable satellites of " + n; }, recent: function (s) { return "newest correction " + s + " old"; },
        il: function (s) { return s + " ago"; },
        // Causes de divergence écrites par le hub en français : nommées ici par leur code.
        codes: { demande_absent: "Ginan requested, but its stream is absent", demande_muet: "Ginan requested, but its stream is silent",
          demande_perime: "Ginan requested, but its corrections are stale", non_demande_publie: "stream published while Ginan is off",
          non_demande_perime: "stream published while Ginan is off (stale corrections)", non_demande_muet: "mountpoint served while Ginan is off (silent stream)" },
        divT: "Requested and observed differ", divergence: function (h, c) { return "since " + h + ": " + c; }, concorde: "Requested and observed match.",
        note: "The hub reads Ginan's stream as a client, on its own caster, with its service account, 15 s every 30 s. Reading off: the hub does not connect to it.",
        lecture: "Stream reading",
        msgOn: "Reading Ginan's stream turned on.", msgOff: "Reading Ginan's stream turned off; the last check is erased." },
      publie: function (m, on) { return (on ? "What Ginan publishes on " : "What Ginan would publish on ") + m; }, publieOff: ["Off: nothing is published.", "Once on, Ginan should publish the following."], publieAbsent: ["Stream missing: nothing is published.", "When running, Ginan has to publish the following."], rtcm: "RTCM SSR",
      orbHor: "Orbits and clocks", biaisCode: "Code biases", biaisPhase: "Phase biases", iono: "Ionosphere (VTEC)", toutes: function (s) { return "every " + s + " s"; },
      ionoNon: "not requested from Ginan by the hub",
      publieNote: "Messages requested by the hub in the configuration it writes for Ginan: 1060, 1059 and 1265 (GPS), 1243, 1242 and 1267 (Galileo). Phase biases, consistent with the clocks, let the rover fix its ambiguities in PPP.",
      ecartees: "Excluded bases", ecarteesP: "A base is given to Ginan only with its real antenna and a reference position (the hub derives the antenna position in the ITRF2020 frame).",
      cat: { ref: ["Bases without reference position", "each base record offers to validate it"], ant: ["Unknown antenna or “NONE”", "the real antenna is required for the computation"],
        off: ["Ginan switch off", "owner's or operator's choice"], autre: "reason given by the hub" },
      voir: function (n) { return "See the " + n + (n === 1 ? " base" : " bases"); }, aucuneEcartee: "No excluded base.",
      inconnu: "Ginan's state could not be read.",
      reglages: "Ginan settings", gMp: "Ginan stream mountpoint",
      gOrbMp: "SSR orbit stream (if “another SSR stream”)", gEnregistrer: "Save Ginan settings",
      gAide: "Ginan's switch is at the top of the page: on, the hub writes its network configuration (HUB_GINAN_DIR) and the caster accepts its stream. Bases are given to Ginan one by one (base record, “Ginan”); the real antenna and a reference position are required. The “ginan” SSR source is declared disabled, with weight 0: enabled, it is compared with the combination without entering it.",
      generation: "Last generation", genStatut: { disabled: "off", no_dir: "folder not set", written: "files written", unchanged: "up to date", error: "error" },
      genFichiers: "Files rewritten", genControle: "Check", genFlux: function (m) { return "Stream published on " + m; }, enService: function (h) { return "live since " + h; },
      vuIl: function (h) { return "missing · seen " + h; }, jamaisVu: "missing · never seen", genAucune: "No generation: is the gnss-ssr service running?", genEteint: "Ginan off.",
      donneesCols: ["Receiver", "Base", "Antenna"], ecarteesCols: ["Base", "Reason"], ecarteesTitre: "Excluded bases: details",
      ppp: "Base PPP", pppP: "Each followed base is computed in static PPP-AR with the hub's SSR corrections; its offset from its reference is the coordinate check. Following is turned on base by base in the base record.",
      pMp: "SSR mountpoint (empty: combined output)", pItv: "Solution rate (s, 1 to 60)", pLog: "History every (s, 5 to 3600)", pWarn: "Offset alert threshold (m)",
      pAr: "Ambiguity resolution (PPP-AR)", pAtmo: "Regional atmosphere: extract ZWD and ionosphere from fixed bases, publish the VTEC field in the combined stream",
      pIono: "Ionospheric constraint (PPP-RTK): apply the received VTEC to base PPP", pEnregistrer: "Save PPP settings",
      pEffectif: function (m, d, c) { return "SSR corrections read on " + m + (d === true ? " (chosen mountpoint)." : d === false ? (c ? " (combined output)." : " (combined output, whose combination is off).") : "."); },
      pCols: ["Base", "Status", "East", "North", "Up", "σ E / N / U", "Sat.", "Fix", "SSR corrections", "Since"], pVide: "No base followed in PPP.",
      pStatut: { connecting: "connecting", waiting: "waiting", converging: "converging", float: "float", fixed: "fixed", down: "stream missing", error: "error", no_reference: "no neighbour", aucun: "no status" },
      fixee: "fixed", flottante: "float", majIl: function (h) { return "updated " + h; },
      pCompte: function (l) { return l; }, sansRef: "no reference", age: function (s) { return "age " + s + " s"; },
      voisines: "Check by neighbours", voisinesP: "Continuous baselines from neighbouring bases (broadcast ephemerides, fixed ambiguities): millimetre offsets without SSR.",
      vKm: "Neighbour search radius (km)", vN: "Neighbours per base (1 to 6; 2 or more for the network adjustment)", vEnregistrer: "Save the neighbour check",
      combi: "SSR combination", combiEtat: "SSR combination status", combiReg: "SSR combination settings", combiP: "SSR providers combined and published in IGS SSR on a caster mountpoint.",
      cStatut: { disabled: "off", waiting: "waiting", combining: "combining", publishing: "publishing", error: "error" }, cAucun: "No state written: is the gnss-ssr service running?", cEteinte: "Combination off: no state.",
      cKpi: ["Satellites", "Providers", "Ephemerides", "Orbit spread", "Clock spread", "Messages published", "Bytes published", "SSR IOD", "Last combination"],
      cSats: function (n) { return "Combined satellites (" + n + ")"; }, cSatsCols: ["Satellite", "Providers", "Orbit spread", "Clock spread", "IODE"],
      cAtmo: function (n, v, s) { return "Regional atmosphere: " + n + " bases · VTEC at centre " + v + " TECU ± " + s; },
      cGrad: function (a, b, z, la, lo) { return "Lat / lon gradients " + a + " / " + b + " TECU/° · ZWD " + z + " mm · centre " + la + ", " + lo; },
      cAtmoBases: function (l) { return "VTEC/ZWD field fitted on " + l + ", published as a VTEC message (IGS SSR 201) in the combined stream."; },
      cBiais: function (l) { return "Estimated receiver code biases: " + l; },
      cAtmoVide: function (d) { return "Regional atmosphere on: " + (d || "no recently fixed base") + "."; }, cDepuis: "Since",
      cEn: "Combination and publishing on", cOut: "Output mountpoint", cItv: "Rate (s, 1 to 60)", cClk: "Tolerated clock offset (m)", cOrb: "Tolerated orbit offset (m)",
      cMin: "Minimum providers (1 to 16)", cPb: "Phase biases taken from", cPbAucun: "none", cProv: "IGS SSR provider ID (0 to 65535)", cSol: "Solution ID (0 to 15)",
      cEph: "Network ephemeris stream published on the caster", cEphMp: "Ephemeris mountpoint", cEnregistrer: "Save the SSR configuration",
      cConso: function (m, s, b) { return "Sessions on " + m + ": " + s + " · bases followed in PPP: " + b; },
      lecture: "Only operators and administrators can change these settings.",
      msg: { echec: "Failed: ", mp: "Invalid mountpoint: letters, digits, “_”, “-”, “.”.", melee: "Ginan mixed into the combination (weight 1).", orb: "Starting orbits saved.",
        ginan: "Ginan settings saved.", gOn: "Ginan turned on.", gOnAbsent: "Ginan turned on in the hub, but its program is not installed: nothing is published.", gOff: "Ginan turned off.", brouillon: "First save the Ginan settings you changed.", ppp: "PPP settings saved; gnss-ppp applies them at its next read.", ssr: "SSR configuration saved.",
        itv: "Rate: 1 to 60 s.", log: "History: 5 to 3,600 s.", warn: "Alert threshold: 0.001 to 10 m.", km: "Radius: 1 to 500 km.", n: "Neighbours: an integer from 1 to 6.",
        tol: "Tolerated offsets: 0.01 to 10 m.", min: "Minimum providers: an integer from 1 to 16.", ids: "Provider ID: 0 to 65535; solution ID: 0 to 15.", orbMp: "Choose the SSR orbit stream in “Ginan settings”." },
      melerQ: "Mix Ginan into the combination (weight 1)? Its corrections enter the stream served to rovers. Only do it after several days of low offsets.",
      fxPhrase: "Demo: a made-up Ginan and made-up PPP computations on the demo bases, to show what this page looks like.",
      fxT: "Made-up Ginan and PPP (demo mode)", fxPastille: "Running (made-up)",
      fxP1: "Everything below is made up: Ginan state, given and excluded bases, PPP solutions, convergence, offsets. Ginan is not called, no real stream is read, nothing is downloaded and nothing is written (no configuration, no caster, no sourcetable). Buttons and fields are disabled: they do not apply to made-up computations.",
      fxReelX: "The demo mode turns itself off at the first real base; the page then shows the real Ginan.",
      fxConv: "Base PPP convergence", fxConvDroite: "horizontal offset, 2 hours",
      fxConvAria: "Horizontal offset of the PPP position from the declared position, over 2 hours, logarithmic scale",
      fxConvNote: "Logarithmic scale. Each computation starts from scratch: a few decimetres at first, then the precision improves; once the ambiguities are fixed (thick line), the offset stays under a centimetre. The made-up computations restart periodically, to show the convergence. Dotted line: alert threshold.",
      fxComp: "PPP position and declared position", fxCompCols: ["Base", "Status", "Declared position", "PPP position", "Horizontal offset", "Vertical offset", "Ambiguities", "Code · phase residuals", "Computing since"],
      fxAmb: function (a, b, r) { return a + " / " + b + " fixed · ratio " + r; }, fxAmbFlot: function (b) { return b + " estimated, float"; }, fxFluxAbsent: "stream missing", fxSansRef: "no reference",
      fxCompNote: "Offset of the PPP position from the base's declared position; beyond the alert threshold (5 cm), the value is red: here DEMO05 has a declared height wrong by 7 cm (made-up)."
    }
  };
  var message = null, orbChoix = null, place = false;
  var retourFocus = "";
  var envoi = false; // écriture en cours : un second clic est ignoré, sans éteindre le bouton (il perdrait le focus)
  var avance = !!location.hash;
  var installe = false; // volet « Comment l'installer », gardé ouvert lui aussi
  var deplie = false; // volet « Réglages et détails de Ginan » (Ginan éteint), gardé ouvert d'une relecture à l'autre

  function esc(s) { return Vigie.esc(s); }
  function n(v, lg, d) { return VR.nombre(v, lg, d); }
  // Écart en mètres : « 1,2 cm » sous le mètre, « 1,234 m » au-delà.
  function off(v, lg) {
    if (typeof v !== "number" || !isFinite(v)) { return "—"; }
    return Math.abs(v) < 1 ? n(v * 100, lg, 1) + " cm" : n(v, lg, 3) + " m";
  }
  function categorie(raison) {
    var r = String(raison || "");
    if (/position de référence inconnue/.test(r)) { return "ref"; }
    if (/antenne réelle inconnue|nom d'antenne illisible/.test(r)) { return "ant"; }
    return "autre";
  }
  function basesActives(d) { return d.bases ? d.bases.filter(function (b) { return b.state !== "archived"; }) : null; }

  // Relevé de l'agent du serveur, seulement s'il est frais ; sinon null (rien n'est supposé).
  function releve(d) { var o = d.res && d.res.observation; return o && o.fresh === true && Array.isArray(o.services) ? o : null; }
  function service(o) { return o ? o.services.find(function (s) { return s.service === "ginan"; }) || null : null; }
  // Programme Ginan : « present » (conteneur vu par l'agent), « absent » (relevé frais qui montre d'autres services,
  // sans lui), « inconnu ». Une liste vide veut dire que l'agent n'a pas pu lire Docker, pas que Ginan manque.
  function programme(d) { var o = releve(d); return !o || !o.services.length ? "inconnu" : service(o) ? "present" : "absent"; }
  function enDirect(d) { var g = d.ssr.ginan; return !!(d.ssr.config && d.ssr.config.ginan_enabled && g && g.stream && g.stream.live); }
  // Interrupteur : bouton (rôle « switch ») pour qui peut agir, image de l'état sinon.
  function inter(id, nom, on, peut, mots) {
    var lib = esc(nom + VR_DEUX[mots] + (on ? TXT[mots].inter.on : TXT[mots].inter.off));
    return peut ? '<button type="button" class="interrupteur gd" id="' + id + '" role="switch" aria-checked="' + on + '" data-on="' + on + '" aria-label="' + lib + '" style="border:0;padding:0;flex:none"><span></span></button>' :
      '<span class="interrupteur" id="' + id + '" role="img" data-on="' + on + '" aria-label="' + lib + '" style="flex:none"><span></span></span>';
  }
  var VR_DEUX = { fr: " : ", en: ": " };

  // ---- panneaux de base
  // Pas à pas d'installation du programme Ginan, dans un volet replié.
  function installer(t, marge) {
    return '<details id="gn-installer"' + (installe ? " open" : "") + ' style="margin:' + marge + '"><summary class="deplier">' + t.installerT + '</summary><ol style="margin:0;padding-left:22px;font-size:13px;line-height:1.55;color:var(--ink2)"><li>' +
      t.installerP.join("</li> <li>") + "</li></ol> " + VC.note(t.installerX, { marge: "8px 0 0", ligne: "1.55", couleur: "ink2" }) + "</details>";
  }
  // Éteint : une ligne (état, rien n'est publié, programme installé ou non) et ce qu'il faut prévoir avant d'allumer.
  function etatEteint(lg, t, d, op) {
    var b = basesActives(d), g = d.ssr.ginan, stations = VC.chiffre(Array.isArray(g?.stations)?g.stations.length:null,lg), pr = programme(d), o = releve(d);
    var svc = service(o), prog = pr === "present" && svc.state && svc.state !== "running" ? t.prog.arrete(esc(svc.state)) : pr === "inconnu" && o ? t.prog.illisible : t.prog[pr];
    var total = o && o.capacity && o.capacity.memory_bytes;
    return '<section class="p c12" id="gn-etat"><div style="display:flex;align-items:center;gap:14px 28px;flex-wrap:wrap">' + inter("gn-en", t.interG, false, op, lg) + VC.pastille("mut", t.chip.eteint) + VC.chiffres([
      [t.flux, t.fluxAucun], [t.programme, prog], [t.donnees, b ? t.sur(stations, b.length) : String(stations)]]) + "</div>" +
      VC.note(t.prevoir(typeof total === "number" ? n(Math.round(total / 1e9), lg) + (lg === "en" ? " GB" : " Go") : ""), { marge: "14px 0 0", ligne: "1.55", couleur: "ink2" }) +
      (pr === "present" ? "" : installer(t, "0")) + "</section>";
  }
  function etat(lg, t, d, op) {
    var cfg = d.ssr.config || {}, g = d.ssr.ginan, src = VC.sourceGinan(d.ssr), b = basesActives(d);
    var c, fx = !!d.demoGinan, pr = programme(d);
    if (!cfg.ginan_enabled) { return etatEteint(lg, t, d, op); }
    if (!fx && pr === "inconnu") { c = ["mut", t.inconnue]; }
    else if (!fx && pr === "absent" && !(g && g.stream && g.stream.live)) { c = ["warn", t.chipSansProg]; }
    else if (!g) { c = ["warn", t.chip.sansEtat]; }
    else if (g.status === "written" || g.status === "unchanged") { c = g.stream && g.stream.live ? ["ok", t.chip.marche] : ["warn", t.chip.absent]; }
    else { c = [g.status === "error" ? "err" : g.status === "disabled" ? "mut" : "warn", t.chip[g.status] || esc(g.status)]; }
    var stations = g && Array.isArray(g.stations) ? g.stations.length : t.inconnue;
    var role = !src ? t.roles.aucun : Number(src.weight) > 0 ? t.roles.mele(n(Number(src.weight), lg, Number(src.weight) % 1 ? 2 : 0)) : t.roles.obs;
    var obs = d.res && d.res.observation, svc = obs && Array.isArray(obs.services) ? obs.services.find(function (s) { return s.service === "ginan"; }) : null;
    var total = obs && obs.capacity && obs.capacity.memory_bytes;
    var mem = obs && obs.fresh === true && svc && typeof svc.mem_bytes === "number" ? (total ? t.memSur(VR.octets(svc.mem_bytes, lg), n(Math.round(total / 1e9), lg)) : VR.octets(svc.mem_bytes, lg)) : t.inconnue;
    var st = g && g.stream;
    var recu = st && st.last_seen ? VC.ilya(st.last_seen, lg) : st && st.live ? t.enDirect : VC.ilya(null, lg);
    return '<section class="p c12" id="gn-etat"><div style="display:flex;align-items:center;gap:14px 28px;flex-wrap:wrap">' + (fx ? "" : inter("gn-en", t.interG, true, op, lg)) + VC.pastille(c[0], c[1]) + VC.chiffres([
      [t.flux, esc(cfg.ginan_mountpoint || "—")], [t.donnees, b ? t.sur(stations, b.length) : String(stations)], [t.role, role], [t.memoire, mem], [t.recu, recu]]) + "</div>" +
      (fx || pr !== "absent" ? "" : installer(t, "8px 0 0")) + "</section>";
  }
  function pret(lg, t, d, op) {
    var src = VC.sourceGinan(d.ssr), days = src && Array.isArray(src.daily) ? src.daily : [];
    var serie = VC.affilee(days), mode = VC.modeOrbites(d.ssr.config);
    // Six derniers jours UTC, du plus ancien à aujourd'hui.
    var auj = VC.aujourdhui(), cases = [];
    for (var k = 5; k >= 0; k--) {
      var j = new Date(new Date(auj + "T12:00:00Z").getTime() - k * 86400000).toISOString().slice(0, 10);
      var x = days.find(function (y) { return String(y.day).slice(0, 10) === j; });
      var sorte, txt;
      if (!x || !Number(x.samples)) { sorte = "mut"; txt = t.jour.rien; }
      else if (k > 0 && Number(x.samples) < VC.JOUR_MIN) { sorte = "mut"; txt = t.jour.peu; }
      else if (Number(x.ok_samples) / Number(x.samples) >= 0.9) { sorte = "ok"; txt = t.jour.faibles; }
      else { sorte = "warn"; txt = t.jour.eleves; }
      if (k === 0 && x && Number(x.samples)) { txt = t.jour.enCours(txt); }
      var symbole = sorte === "ok" ? VR.I.coche : sorte === "warn" ? VR.I.alerte : VR.I.inconnu;
      cases.push('<li class="'+(k===0?"cours":sorte)+'" title="'+esc(txt)+'"><b>'+VC.jour(j,lg)+'</b><i>'+
        VR.ico(symbole,{taille:20})+'</i><span>'+esc(txt)+'</span></li>');
    }
    var possible = op && src && src.enabled && !(Number(src.weight) > 0) && mode !== "combined" && serie >= VC.JOURS_MELER;
    var raison = !op ? t.pourquoi.lecture : !src ? t.pourquoi.aucune : Number(src.weight) > 0 ? t.pourquoi.deja(n(Number(src.weight), lg)) : mode === "combined" ? (d.ssr.config && d.ssr.config.enabled ? t.pourquoi.echo : t.pourquoi.echoOff) :
      !src.enabled ? t.pourquoi.desactivee : serie >= VC.JOURS_MELER ? t.pourquoi.pret : t.pourquoi.demain(VC.JOURS_MELER - serie);
    var bouton = possible ? VR.bouton(t.meler, { primaire: true, icone: "plus", attrs: ' id="gn-meler"' }) :
      '<button type="button" disabled style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;border:1px dashed var(--line);background:transparent;color:var(--mut);font:600 14px Verdana,Geneva,\'DejaVu Sans\',sans-serif">' +
      VR.ico(VR.I.plus, { taille: 16, trait: "2" }) + t.meler + "</button>";
    return '<section class="p c7">' + VR.tete("coche", lg==="en"?"Can it serve rovers?":"Peut-il servir les rovers ?", t.pretDroite(serie)) +
      '<p class="ex">'+(lg==="en"?"After 3 days in a row of low offsets, it can enter the combined stream.":
        "Après 3 jours d’écarts faibles d’affilée, il peut entrer dans le flux combiné.")+'</p>'+
      '<ul class="jrs" aria-label="' + t.joursAria(serie) + '">' + cases.join("") + "</ul>" +
      '<div style="display:flex;gap:12px;flex-wrap:wrap;align-items:center;margin-top:16px">' + bouton + '<span style="font-size:13px;color:var(--mut)">' + raison + "</span></div></section>";
  }
  function orbites(lg, t, d, op) {
    var cfg = d.ssr.config || {}, mode = orbChoix || VC.modeOrbites(cfg), dis = !op;
    var mp = VC.modeOrbites(cfg) === "mp" ? esc(cfg.ginan_orbit_mountpoint) : "";
    return '<section class="p c5">' + VR.tete("reglages", t.orb) + '<p style="margin:0 0 14px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + t.orbP + "</p>" +
      '<div style="display:flex;flex-direction:column;gap:10px">' + VC.option("orb", "none", t.orbNone[0], t.orbNone[1], true, mode === "none", lg, dis) +
      VC.option("orb", "combined", t.orbComb[0], t.orbComb[1].replace("GINAN0", esc(cfg.ginan_mountpoint || "GINAN0")), false, mode === "combined", lg, dis) +
      VC.option("orb", "mp", mp ? t.orbMpVal(mp) : t.orbMp[0], t.orbMp[1], false, mode === "mp", lg, dis) + "</div>" + (d.demoGinan ? "" : utilise(t, cfg)) + "</section>";
  }
  // Orbites réellement utilisées, comme src/ginan.c (mh_ginan_orbit_mountpoint) : le réglage « sortie
  // combinée » (NULL, valeur d'origine) ne vaut que si la combinaison SSR est allumée ; sinon, éphémérides seules.
  function utilise(t, cfg) {
    var mode = VC.modeOrbites(cfg), u = t.utilise;
    var v = mode === "mp" ? u.mp(esc(cfg.ginan_orbit_mountpoint)) : mode === "combined" && cfg.enabled ? u.comb(esc(cfg.output_mountpoint || "")) : u.eph;
    return '<div id="gn-orb-utilise" style="margin-top:12px">' + kvLong(cfg.ginan_enabled ? u.t : u.tOff, v) +
      (mode === "combined" ? VC.note(cfg.enabled ? t.utiliseP.combOn : t.utiliseP.combOff, { marge: "4px 0 0", ligne: "1.5" }) : "") + "</div>";
  }
  // Ligne clé / valeur dont la valeur peut passer à la ligne (causes longues, téléphone).
  function kvLong(k, v) {
    return '<div style="display:flex;flex-wrap:wrap;justify-content:space-between;gap:4px 12px;align-items:baseline;padding:9px 0;border-top:1px solid var(--line)">' +
      '<span style="font-size:13px;color:var(--mut)">' + k + '</span><span style="font-size:13.5px;color:var(--ink);text-align:right;min-width:0;overflow-wrap:anywhere">' + v + "</span></div>";
  }
  // Demandé (configuration du hub, en direct) et observé (dernier contrôle du flux par mh-poller).
  function observe(lg, t, d, admin) {
    var o = t.obs, x = d.gobs, cfg = d.ssr.config || {};
    var titre=lg==="en"?"Check the stream by reading it":"Vérifier le flux en le lisant";
    if (!x || typeof x.enabled !== "boolean") {
      return '<section class="p c12" id="gn-observe">'+VR.tete("caster",titre)+
        VR.inconnu(lg,lg==="en"?"Stream reading unavailable.":"Lecture du flux indisponible.")+"</section>";
    }
    var mp = esc(cfg.ginan_mountpoint || "GINAN0"), sec = function (v) { return typeof v === "number" ? n(v, lg, 1) + " s" : "—"; };
    var ob, pied = "", pas = "—";
    if (!x.enabled) { ob = o.eteint; }
    else if (!x.observation) { ob = o.attente; }
    else {
      var w = x.observation, ag = w.observed && w.observed.ages && w.observed.ages.total;
      ob = (o.etats[w.state] || (lg==="en"?"Unknown":"Inconnu")) + (ag ? " · " + o.exploit(n(ag.usable, lg), n(ag.satellites, lg)) : "") +
        (w.observed && typeof w.observed.newest_clock_s === "number" ? " · " + o.recent(sec(w.observed.newest_clock_s)) : "") + (w.cause ? "<br>" + esc(w.cause) : "");
      pas = typeof w.check_age_s === "number" ? o.il(sec(w.check_age_s)) : "—";
      var dv = w.divergence || {};
      var cause = o.codes && o.codes[dv.code] ? o.codes[dv.code] + (w.cause ? " (" + esc(w.cause) + ")" : "") : esc(dv.cause || "");
      pied = dv.active ? VC.constat("warn", o.divT, o.divergence(VR.moment(dv.since, lg), cause)) : VC.constat("ok", o.concorde, "");
    }
    var bouton = '<div class="reg" style="margin-top:12px">' + inter("gn-obs-basculer", o.lecture, x.enabled, admin, lg) + '<div style="flex:1 1 auto;min-width:0"><div class="rgt">' + o.lecture +
      '</div><div class="rgx">' + o.note + "</div></div></div>";
    return '<section class="p c12" id="gn-observe">' + VR.tete("caster", titre, VR.tel() ? null : o.droite) + kvLong(o.demande, o.dem(!!cfg.ginan_enabled, mp)) + kvLong(o.observe, ob) +
      kvLong(o.controle, pas) + pied + bouton + "</section>";
  }
  function publie(lg, t, d) {
    var cfg = d.ssr.config || {}, on = !!d.demoGinan || enDirect(d), mots = cfg.ginan_enabled ? t.publieAbsent : t.publieOff;
    return '<section class="p c7">' + VR.tete("caster", t.publie(esc(cfg.ginan_mountpoint || "GINAN0"), on), t.rtcm) + (on ? "" : VC.note("<b>" + mots[0] + "</b> " + mots[1], { marge: "0 0 10px", ligne: "1.5", couleur: "ink2" })) + VC.kv(t.orbHor, t.toutes(5)) + VC.kv(t.biaisCode, t.toutes(30)) +
      VC.kv(t.biaisPhase, t.toutes(30)) + VC.kv(t.iono, t.ionoNon) + '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t.publieNote + "</p></section>";
  }
  function ecartees(lg, t, d) {
    var g = d.ssr.ginan, sk = g && Array.isArray(g.skipped) ? g.skipped : [], b = basesActives(d);
    var traites = new Set(sk.map(function (x) {return x.mountpoint;}));
    var off = b ? b.filter(function (x) {return x.ginan_enabled===false&&!traites.has(x.mountpoint);}) : [];
    var cnt = { ref: 0, ant: 0, autre: 0 };
    sk.forEach(function (x) { cnt[categorie(x.reason)]++; });
    var lignes = [];
    if (cnt.ref) { lignes.push([cnt.ref, t.cat.ref[0], t.cat.ref[1]]); }
    if (cnt.ant) { lignes.push([cnt.ant, t.cat.ant[0], t.cat.ant[1]]); }
    if (off.length) { lignes.push([off.length, t.cat.off[0], t.cat.off[1]]); }
    if (cnt.autre) { lignes.push([cnt.autre,lg==="en"?"Other reason":"Autre motif",t.cat.autre]); }
    var nb = sk.length + off.length;
    var nom = lg==="en" ? (nb===1?" base left out":" bases left out") : (nb===1?" base écartée":" bases écartées");
    return '<section class="p c5">'+VR.tete("base",b?n(nb,lg)+nom:t.ecartees,b?(lg==="en"?"of ":"sur ")+n(b.length,lg):"")+
      (!b?VC.note(lg==="en"?"Base list unavailable.":"Liste des bases indisponible."):lignes.length?'<ul class="lst">'+
        lignes.map(function (l) {
          return '<li><span class="ri w"><b>'+n(l[0],lg)+'</b></span><span>'+l[1]+'<small>'+l[2]+
            '</small></span><a class="li" href="bases.html">'+(lg==="en"?"See":"Voir")+VR.ico(VR.I.fleche,{taille:15})+'</a></li>';
        }).join("")+'</ul>':VC.note(t.aucuneEcartee))+
      (nb?VR.bouton(t.voir(nb),{icone:"fleche",attrs:' id="gn-voir"'}):"")+"</section>";
  }

  // ---- partie ajoutée
  var champ = VC.champ;
  // Interrupteur d'un formulaire : il ne change rien tant que « Enregistrer » n'est pas cliqué.
  function coche(id, libelle, on, dis) {
    return '<label style="display:flex;align-items:center;gap:12px;font-size:14px;line-height:1.5;min-height:44px;padding:4px 0"><input type="checkbox" role="switch" class="interrupteur" id="' + id + '"' + (on ? " checked" : "") + (dis ? " disabled" : "") + ">" + libelle + "</label>";
  }
  function boutons(op, id, texte, t) {
    return op ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.bouton(texte, { primaire: true, icone: "enregistrer", attrs: ' id="' + id + '"' }) + "</div>" : VC.note(t.lecture);
  }
  function tableau(cols, lignes, min) {
    return '<div class="tbl"><table style="min-width:' + min + 'px"><thead><tr>' + cols.map(function (c) { return "<th>" + c + "</th>"; }).join("") + "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  function reglagesGinan(lg, t, d, op) {
    var cfg = d.ssr.config || {}, g = d.ssr.ginan, dis = op ? "" : " disabled";
    var mode = orbChoix || VC.modeOrbites(cfg);
    var form = '<div class="fg fg2">' + champ("gn-mp", t.gMp, cfg.ginan_mountpoint, ' maxlength="100" autocomplete="off"' + dis) +
      champ("gn-orb-mp", t.gOrbMp, VC.modeOrbites(cfg) === "mp" ? cfg.ginan_orbit_mountpoint : "", ' maxlength="100" autocomplete="off" list="gn-mps"' + dis + (mode === "mp" ? "" : " disabled")) + "</div>" +
      VC.note(t.gAide, { ligne: "1.5" }) + boutons(op, "gn-ok", t.gEnregistrer, t);
    var gen;
    if (!cfg.ginan_enabled) { gen = VC.note(t.genEteint, { marge: "0" }); }
    else if (!g) { gen = VC.note(t.genAucune, { marge: "0" }); }
    else {
      var st = g.stream || {}, stations = Array.isArray(g.stations) ? g.stations : [];
      gen = VC.kv(t.generation, t.genStatut[g.status] || esc(g.status)) + (g.detail ? VC.kv("", esc(g.detail)) : "") +
        VC.kv(t.donnees, VC.chiffre(Array.isArray(g.stations)?stations.length:null,lg)) + VC.kv(t.genFlux(esc(cfg.ginan_mountpoint)), st.live ? t.enService(VR.moment(st.since, lg)) : st.last_seen ? t.vuIl(VC.ilya(st.last_seen, lg)) : t.jamaisVu) +
        VC.kv(t.genFichiers, g.written_at ? VC.ilya(g.written_at, lg) : VC.ilya(null, lg)) + VC.kv(t.genControle, VC.ilya(g.updated_at, lg)) +
        (stations.length ? '<div style="margin-top:12px">' + tableau(t.donneesCols, stations.map(function (x) {
          return '<tr><td class="m">' + esc(x.id) + '</td><td class="m">' + esc(x.mountpoint) + '</td><td class="m">' + esc(x.antenna_type) + "</td></tr>";
        }), 420) + "</div>" : "");
    }
    var mps = (d.ssr.sources || []).filter(function (x) { return x.kind === "ssr" && x.name !== "ginan"; }).map(function (x) { return x.mountpoint; });
    return '<section class="p c7" id="gn-reglages">' + VR.tete("reglages", t.reglages) + form + '<datalist id="gn-mps">' + mps.map(function (m) { return '<option value="' + esc(m) + '">'; }).join("") + "</datalist></section>" +
      '<section class="p c5">' + VR.tete("horloge", t.generation) + gen + "</section>";
  }
  function detailEcartees(lg, t, d) {
    var g = d.ssr.ginan, sk = g && Array.isArray(g.skipped) ? g.skipped : [], b = basesActives(d) || [];
    var lignes = sk.map(function (x) { return [x.mountpoint, x.reason]; }).concat(b.filter(function (x) { return !x.ginan_enabled; }).map(function (x) { return [x.mountpoint, t.cat.off[0]]; }));
    if (!lignes.length) { return ""; }
    return '<section class="p c12" id="gn-ecartees">' + VR.tete("base", t.ecarteesTitre, n(lignes.length, lg)) + (VR.tel() ? lignes.map(function (l) {
      return VR.ligneTel('<a href="base.html#' + encodeURIComponent(l[0]) + '" style="color:var(--ink)">' + esc(l[0]) + "</a>", "", esc(l[1]));
    }).join("") : tableau(t.ecarteesCols, lignes.map(function (l) {
      return '<tr><td class="m"><a href="base.html#' + encodeURIComponent(l[0]) + '" style="color:var(--ink)">' + esc(l[0]) + '</a></td><td style="white-space:normal">' + esc(l[1]) + "</td></tr>";
    }), 520)) + "</section>";
  }
  function reglagesSatellite(lg,t,d,op) {
    var p=d.ppp, cfg=d.ssr.config || {};
    if (!p) {return VR.inconnu(lg,t.inconnu);}
    var st = p.settings || {}, dis = op ? "" : " disabled";
    var designe = d.ssr.config ? !!cfg.ppp_mountpoint : null;
    var form = '<div class="fg fg2">' + champ("pp-mp", t.pMp, cfg.ppp_mountpoint || "", ' maxlength="100" autocomplete="off" list="gn-mps"' + dis) +
      champ("pp-itv", t.pItv, st.interval_s, ' type="number" min="1" max="60" step="any"' + dis) + champ("pp-log", t.pLog, st.log_interval_s, ' type="number" min="5" max="3600" step="any"' + dis) +
      champ("pp-warn", t.pWarn, st.offset_warn_m, ' type="number" min="0.001" max="10" step="any"' + dis) + "</div>" +
      coche("pp-ar", t.pAr, !!st.ar, !op) + coche("pp-atmo", t.pAtmo, !!st.atmo, !op) + coche("pp-iono", t.pIono, !!st.iono_constraint, !op) +
      VC.note(t.pEffectif(esc(st.ssr_mountpoint), designe, !!st.combined_enabled)) + boutons(op, "pp-ok", t.pEnregistrer, t);
    return form;
  }
  function pppBases(lg, t, d, op) {
    var p = d.ppp, cfg = d.ssr.config || {};
    if (!p) { return '<section class="p c12" data-ppp="bases">' + VR.tete("courbe", t.ppp) + VR.inconnu(lg, t.inconnu) + "</section>"; }
    var st = p.settings || {};
    var bases = Array.isArray(p.bases) ? p.bases : [], warn = Number(st.offset_warn_m) || 0.05;
    var statut = function (b) {
      var s = b.status ? (t.pStatut[b.status] || esc(b.status)) : t.pStatut.aucun;
      var k = b.status === "fixed" ? "ok" : b.status === "down" || b.status === "error" ? "err" : "warn";
      return VR.point(k, s);
    };
    var fix = function (b) { return b.fixed === null || b.fixed === undefined ? "—" : (b.fixed ? t.fixee : t.flottante) + (typeof b.ratio === "number" ? " · ratio " + n(b.ratio, lg, 1) : ""); };
    var liste = !bases.length ? VC.note(t.pVide, { marge: "14px 0 0" }) : VR.tel() ? bases.map(function (b) {
      return VR.ligneTel(esc(b.mountpoint), statut(b), (b.has_reference ? off(b.de, lg) + " · " + off(b.dn, lg) + " · " + off(b.du, lg) : t.sansRef) + " · " + fix(b) + (b.detail ? " · " + esc(b.detail) : ""));
    }).join("") : '<div style="margin-top:14px">' + tableau(t.pCols, bases.map(function (b) {
      var ref = !!b.has_reference;
      var e = function (k) { var v = b[k]; return '<td class="m"' + (ref && b.fixed && typeof v === "number" && Math.abs(v) > warn ? ' style="color:var(--errt)"' : "") + ">" + (ref ? off(v, lg) : "—") + "</td>"; };
      return '<tr><td style="white-space:normal"><a class="m" href="base.html#' + encodeURIComponent(b.mountpoint) + '" style="color:var(--ink)">' + esc(b.mountpoint) + "</a><br>" + VR.petitMut(esc(b.identifier || "—") + " · " + esc(b.state || "—") + (ref ? "" : " · " + t.sansRef)) +
        '</td><td style="white-space:normal">' + statut(b) + (b.detail ? "<br>" + esc(b.detail) : "") + (b.updated_at ? "<br>" + VR.petitMut(t.majIl(VC.ilya(b.updated_at, lg))) : "") + "</td>" + e("de") + e("dn") + e("du") +
        '<td class="m">' + (typeof b.sigma_e === "number" ? off(b.sigma_e, lg) + " / " + off(b.sigma_n, lg) + " / " + off(b.sigma_u, lg) : "—") + '</td><td class="m">' + (typeof b.n_sat === "number" ? n(b.n_sat, lg) : "—") +
        "</td><td>" + fix(b) + '</td><td class="m">' + esc(b.ssr_mountpoint || "—") + (typeof b.ssr_age_s === "number" ? "<br>" + t.age(n(b.ssr_age_s, lg)) : "") + "</td><td>" + VR.moment(b.since, lg) + "</td></tr>";
    }), 1040) + "</div>";
    var compte = {};
    bases.forEach(function (b) { var k = b.status || "aucun"; compte[k] = (compte[k] || 0) + 1; });
    var ordre = ["fixed", "float", "converging", "waiting", "connecting", "down", "error", "no_reference", "aucun"];
    var droite = bases.length ? ordre.filter(function (k) { return compte[k]; }).map(function (k) { return t.pStatut[k] + " " + n(compte[k], lg); }).join(" · ") : n(0, lg);
    return '<section class="p c12" data-ppp="bases">' + VR.tete("courbe", t.ppp, droite) + VC.note(t.pppP, { marge: "0 0 14px", ligne: "1.5", couleur: "ink2" }) + liste + "</section>";
  }
  function voisines(lg, t, d, op) {
    var st = d.ppp && d.ppp.settings;
    if (!st) { return ""; }
    var dis = op ? "" : " disabled";
    return '<section class="p c12" data-ppp="voisines">' + VR.tete("base", t.voisines) + VC.note(t.voisinesP, { marge: "0 0 14px", ligne: "1.5", couleur: "ink2" }) +
      '<div class="fg fg2">' + champ("pv-km", t.vKm, st.rtk_max_km, ' type="number" min="1" max="500" step="any"' + dis) + champ("pv-n", t.vN, st.rtk_neighbours, ' type="number" min="1" max="6" step="1"' + dis) + "</div>" +
      boutons(op, "pv-ok", t.vEnregistrer, t) + "</section>";
  }
  function combinaison(lg, t, d, op) {
    var s = d.ssr, c = s.state, cfg = s.config || {}, cons = s.consumers || {}, dis = op ? "" : " disabled";
    var etatC;
    if (!c) { etatC = VC.note(cfg.enabled ? t.cAucun : t.cEteinte, { marge: "0" }); }
    else {
      var k = t.cKpi, sats = Array.isArray(c.sats) ? c.sats : [];
      etatC = VC.kv(t.combi, t.cStatut[c.status] || esc(c.status)) + (c.detail ? VC.kv("", esc(c.detail)) : "") + VC.kv(t.cDepuis, VR.moment(c.since, lg) + " · " + t.majIl(VC.ilya(c.updated_at, lg))) + VC.kv(k[0], n(c.n_sats, lg)) + VC.kv(k[1], n(c.n_providers, lg)) + VC.kv(k[2], n(c.n_eph, lg)) +
        VC.kv(k[3], off(c.spread_orbit_m, lg)) + VC.kv(k[4], off(c.spread_clock_m, lg)) + VC.kv(k[5], n(c.messages_sent, lg)) + VC.kv(k[6], VR.octets(c.bytes_sent, lg)) +
        VC.kv(k[7], c.iod_ssr === null || c.iod_ssr === undefined ? "—" : esc(String(c.iod_ssr))) + VC.kv(k[8], c.last_combined_at ? VC.ilya(c.last_combined_at, lg) : "—") +
        (c.atmo && c.atmo.n_stations ? VC.note(t.cAtmo(n(c.atmo.n_stations, lg), n(c.atmo.vtec_tecu, lg, 1), n(c.atmo.sigma_tecu, lg, 2)) + "<br>" +
          t.cGrad(n(c.atmo.grad_lat_tecu_deg, lg, 2), n(c.atmo.grad_lon_tecu_deg, lg, 2), n(typeof c.atmo.zwd_m === "number" ? c.atmo.zwd_m * 1000 : NaN, lg, 0), n(c.atmo.lat0, lg, 2), n(c.atmo.lon0, lg, 2)) +
          (Array.isArray(c.atmo.stations) ? "<br>" + t.cAtmoBases(c.atmo.stations.map(esc).join(", ")) : "") +
          (Array.isArray(c.atmo.station_bias) && c.atmo.station_bias.length ? "<br>" + t.cBiais(c.atmo.station_bias.map(function (x) { return esc(x.station) + " " + esc(x.sys) + " " + n(x.tecu, lg, 1) + " TECU"; }).join(" · ")) : ""))
        : c.atmo ? VC.note(t.cAtmoVide(esc(c.atmo.detail || ""))) : "") +
        (sats.length ? '<details style="margin-top:12px"><summary style="cursor:pointer;font-size:14px">' + t.cSats(n(sats.length, lg)) + '</summary><div style="margin-top:10px">' +
          tableau(t.cSatsCols, sats.map(function (x) {
            return '<tr><td class="m">' + esc(x.sat) + '</td><td class="m">' + n(x.n, lg) + '</td><td class="m">' + off(x.spread_orbit, lg) + '</td><td class="m">' + off(x.spread_clock, lg) +
              '</td><td class="m">' + (x.iode === null || x.iode === undefined ? "—" : esc(String(x.iode))) + "</td></tr>";
          }), 520) + "</div></details>" : "");
    }
    var noms = (s.sources || []).filter(function (x) { return x.kind === "ssr"; }).map(function (x) { return x.name; });
    var pb = cfg.phase_bias_from || "";
    if (pb && noms.indexOf(pb) < 0) { noms.push(pb); }
    var form = '<div class="fg fg2">' + champ("cs-out", t.cOut, cfg.output_mountpoint, ' maxlength="100" autocomplete="off"' + dis) +
      champ("cs-itv", t.cItv, cfg.update_interval_s, ' type="number" min="1" max="60" step="any"' + dis) + champ("cs-clk", t.cClk, cfg.max_clock_dev_m, ' type="number" min="0.01" max="10" step="any"' + dis) +
      champ("cs-orb", t.cOrb, cfg.max_orbit_dev_m, ' type="number" min="0.01" max="10" step="any"' + dis) + champ("cs-min", t.cMin, cfg.min_providers, ' type="number" min="1" max="16" step="1"' + dis) +
      '<div class="fd"><label for="cs-pb">' + t.cPb + '</label><select id="cs-pb"' + dis + '><option value="">' + t.cPbAucun + "</option>" + noms.map(function (x) {
        return '<option value="' + esc(x) + '"' + (x === pb ? " selected" : "") + ">" + esc(x) + "</option>";
      }).join("") + "</select></div>" + champ("cs-prov", t.cProv, cfg.provider_id, ' type="number" min="0" max="65535" step="1"' + dis) +
      champ("cs-sol", t.cSol, cfg.solution_id, ' type="number" min="0" max="15" step="1"' + dis) + champ("cs-eph-mp", t.cEphMp, cfg.eph_mountpoint, ' maxlength="100" autocomplete="off"' + dis) + "</div>" +
      coche("cs-eph", t.cEph, !!cfg.eph_enabled, !op) + VC.note(t.cConso(esc(cfg.output_mountpoint), VC.chiffre(cons.sessions,lg), cfg.ppp_mountpoint && cfg.ppp_mountpoint !== cfg.output_mountpoint ? "0" : VC.chiffre(cons.ppp_bases,lg))) + boutons(op, "cs-ok", t.cEnregistrer, t);
    return {etat:'<section class="p c5" id="ssr-combinaison-etat">' + VR.tete("courbe", t.combiEtat) + etatC + "</section>",
      reglages:
      '<section class="p c7" id="ssr-combinaison">' + VR.tete("reglages", t.combiReg) + VC.note(t.combiP, { marge: "0 0 14px", ligne: "1.5", couleur: "ink2" }) + form + "</section>"};
  }

  // ---- mode démonstration : convergence et comparaison à la position déclarée (GET /api/v1/demo/ginan)
  var SERIES = [["G", "", 0], ["warn", "6 4", 1], ["E", "2 4", 2], ["ink2", "1 3", 3], ["ok", "8 3", 4], ["err", "3 3", 5], ["B", "10 3 2 3", 6]];
  var Y_MIN = 0.001, Y_MAX = 2;
  function yLog(v) { var l = Math.log10(Math.max(Y_MIN, Math.min(Y_MAX, v))); return 170 - (l - Math.log10(Y_MIN)) / (Math.log10(Y_MAX) - Math.log10(Y_MIN)) * 160; }
  function convergence(lg, t, x) {
    var l = (Array.isArray(x.convergence) ? x.convergence : []).filter(function (c) { return Array.isArray(c.points) && c.points.length; });
    if (!l.length) { return ""; }
    var debut = Infinity, fin = -Infinity;
    l.forEach(function (c) { c.points.forEach(function (p) { var a = new Date(p.at).getTime(); debut = Math.min(debut, a); fin = Math.max(fin, a); }); });
    var duree = Math.max(1, fin - debut), leg = "", traits = "";
    var seuil = Number(x.ppp && x.ppp.settings && x.ppp.settings.offset_warn_m) || 0.05;
    l.forEach(function (c, i) {
      var st = SERIES[i % SERIES.length], flot = "", fixe = "", precF = null, precX = null;
      c.points.forEach(function (p) {
        var a = new Date(p.at).getTime(), px = ((a - debut) / duree * 1000).toFixed(1), py = yLog(Number(p.dh) || 0).toFixed(1);
        // Reprise du calcul (écart qui remonte d'un coup) : nouveau tracé.
        var neuf = precX !== null && Number(p.sigma_h) > precX * 3;
        flot += (flot && !neuf ? " L" : (flot ? " M" : "M")) + px + " " + py;
        if (p.fixed) { fixe += (precF === null || neuf || a - precF > 90000 ? (fixe ? " M" : "M") : " L") + px + " " + py; precF = a; }
        precX = Number(p.sigma_h);
      });
      leg += '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke-width="2.5" stroke-dasharray="' +
        st[1] + '" style="stroke:var(--' + st[0] + ')"/></svg>' + esc(c.mountpoint) + "</span>";
      traits += '<path data-calculs="trait-convergence" d="' + flot + '" fill="none" stroke-width="1.6" stroke-dasharray="' + st[1] + '" vector-effect="non-scaling-stroke" style="stroke:var(--' + st[0] + ')"/>' +
        (fixe ? '<path d="' + fixe + '" fill="none" stroke-width="3.2" stroke-dasharray="' + st[1] + '" vector-effect="non-scaling-stroke" style="stroke:var(--' + st[0] + ')"/>' : "");
    });
    var grille = [1, 0.1, 0.01, 0.001].map(function (v) { return '<path d="M0 ' + yLog(v).toFixed(1) + 'H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'; }).join("") +
      '<path d="M0 ' + yLog(seuil).toFixed(1) + 'H1000" stroke-dasharray="2 5" stroke-width="1.5" vector-effect="non-scaling-stroke" style="stroke:var(--err)"/>';
    var etiq = [[1, "1 m"], [0.1, "10 cm"], [0.01, "1 cm"], [0.001, "1 mm"]].map(function (e) {
      return '<span style="position:absolute;right:0;top:' + (yLog(e[0]) / 180 * 100).toFixed(1) + '%;transform:translateY(-50%)">' + e[1] + "</span>";
    }).join("");
    var axe = [0, 1, 2, 3, 4].map(function (k) { return "<span>" + VR.moment(new Date(debut + k * duree / 4).toISOString(), lg) + "</span>"; }).join("");
    return '<section class="p c12" id="gn-convergence" data-calculs="convergence">' + VR.tete("courbe", t.fxConv, t.fxConvDroite) +
      '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">' + leg + "</div>" +
      '<div style="display:flex;gap:8px"><div style="position:relative;' + VR.MONO + ';font-size:11px;color:var(--mut);min-width:40px;height:180px">' + etiq + "</div>" +
      '<div style="flex:1;min-width:0"><svg role="img" aria-label="' + t.fxConvAria + '" viewBox="0 0 1000 180" preserveAspectRatio="none" class="draw" style="width:100%;height:180px;display:block">' + grille + traits +
      '</svg></div></div><div style="display:flex;justify-content:space-between;' + VR.MONO + ';font-size:11px;color:var(--mut);padding:6px 0 0 48px">' + axe + "</div>" +
      VC.note(t.fxConvNote, { ligne: "1.5" }) + "</section>";
  }
  function comparaison(lg, t, x) {
    var l = Array.isArray(x.convergence) ? x.convergence : [], warn = Number(x.ppp && x.ppp.settings && x.ppp.settings.offset_warn_m) || 0.05;
    if (!l.length) { return ""; }
    var pos = function (p) { return p ? n(p.lat, lg, 6) + " · " + n(p.lon, lg, 6) + "<br>h " + n(p.h, lg, 3) + " m" : "—"; };
    var ecart = function (v) { return typeof v === "number" ? '<span style="' + (Math.abs(v) > warn ? "color:var(--errt);font-weight:600" : "") + '">' + off(v, lg) + "</span>" : "—"; };
    var statut = function (c) { var k = c.status === "fixed" ? "ok" : c.status === "down" ? "err" : "warn"; return VR.point(k, t.pStatut[c.status] || esc(c.status)); };
    var amb = function (c) { return c.status === "down" ? "—" : c.fixed ? t.fxAmb(n(c.amb_fixed, lg), n(c.amb_total, lg), n(c.ratio, lg, 1)) : t.fxAmbFlot(n(c.amb_total, lg)); };
    var res = function (c) { return typeof c.rms_code === "number" ? off(c.rms_code, lg) + " · " + off(c.rms_phase, lg) : "—"; };
    var ec = function (c, k) { return c.status === "down" ? t.fxFluxAbsent : !c.has_reference ? t.fxSansRef : ecart(c[k]); };
    var corps = VR.tel() ? l.map(function (c) {
      return VR.ligneTel(esc(c.mountpoint), statut(c), ec(c, "dh") + " · " + ec(c, "du") + " · " + amb(c));
    }).join("") : tableau(t.fxCompCols, l.map(function (c) {
      return '<tr data-calculs="comparaison"><td style="white-space:normal"><span class="m">' + esc(c.mountpoint) + "</span><br>" + VR.petitMut(esc(c.lieu)) + "</td><td>" + statut(c) + '</td><td class="m">' +
        pos(c.declared) + '</td><td class="m">' + pos(c.ppp) + '</td><td class="m">' + ec(c, "dh") + '</td><td class="m">' + ec(c, "du") + '</td><td style="white-space:normal">' + amb(c) +
        '</td><td class="m">' + res(c) + "</td><td>" + (c.status === "down" ? "—" : VR.moment(c.started_at, lg)) + "</td></tr>";
    }), 1100);
    return '<section class="p c12" id="gn-comparaison" data-calculs="comparaison">' + VR.tete("base", t.fxComp, n(l.length, lg)) + corps + VC.note(t.fxCompNote, { ligne: "1.5" }) + "</section>";
  }

  function bilanProgramme(lg,d,aideSeule) {
    var T = function (f,e) { return lg === "en" ? e : f; };
    var pr = programme(d), marche = d.ssr.config && d.ssr.config.ginan_enabled;
    var o = releve(d), svc = service(o), etat = svc && svc.state;
    var mots = {running:T("en marche","running"), stopped:T("arrêté","stopped"), exited:T("arrêté","stopped"),
      dead:T("arrêté","stopped"), paused:T("en pause","paused"), restarting:T("redémarre","restarting")};
    var absent = pr === "absent", inc = pr === "inconnu" || (!absent && !Object.hasOwn(mots,etat));
    var arrete = !absent && !inc && etat !== "running", live = enDirect(d);
    var gin = d.ssr.ginan || {}, src = VC.sourceGinan(d.ssr);
    var age = gin.stream && gin.stream.last_seen ? VC.secondes(gin.stream.last_seen) : null;
    var mp = esc((d.ssr.config || {}).ginan_mountpoint || "GINAN0"), nom, note, code;
    if (live && (!marche || absent || arrete || inc)) {
      nom=T("Le flux de Ginan arrive.","Ginan’s stream arrives.");
      note=marche?T("Son programme n’est pas vu en marche sur ce serveur.","Its program is not seen running on this server."):
        T("La publication est pourtant éteinte.","Publishing is switched off.");
      code=marche?"ok":"warn";
    } else if (absent) {
      nom=marche?T("Ginan est allumé, mais son programme n’est pas installé.","Ginan is on, but its program is not installed."):
        T("Ginan est éteint, et son programme n’est pas installé.","Ginan is off, and its program is not installed.");
      note=marche?T("Rien ne sera publié tant qu’il manque.","Nothing will be published until it is."):
        T("C’est normal et facultatif : vos corrections n’en dépendent pas.","This is normal and optional: your corrections do not depend on it.");
      code=marche?"warn":"mut";
    } else if (!marche) {
      nom=T("Ginan est éteint.","Ginan is off.");
      note=T("Rien n’est publié sur ","Nothing is published on ")+mp+".";
      code="mut";
    } else if (inc) {
      nom=T("Ginan est allumé. L’état de son programme est inconnu.","Ginan is on. The state of its program is unknown.");
      note=T("Vérifiez le dernier relevé du serveur.","Check the latest server reading.");
      code="mut";
    } else if (live) {
      nom=T("Ginan tourne et son flux arrive.","Ginan is running and its stream arrives.");
      note=src && src.enabled && Number(src.weight)===0 ?
        T("Il est encore à l’essai : comparé aux autres sources, pas mêlé au flux des rovers.","It is still on trial: compared with other sources, not mixed into the rovers’ stream."):
        T("Le caster reçoit ","The caster receives ")+mp+".";
      code="ok";
    } else {
      nom=T("Ginan est allumé, mais rien ne sort","Ginan is on, but nothing has come out")+
        (Number.isFinite(age)&&age>=0?T(" depuis "," for ")+(age>=60&&age<3600?Math.floor(age/60)+" min":VR.duree(age,lg)):"")+".";
      note=arrete && !["paused","restarting"].includes(etat)?
        T("Son programme s’est arrêté sur le serveur. Vos autres corrections ne sont pas touchées.","Its program stopped on the server. Your other corrections are not affected."):
        T("Programme","Program")+" · "+mots[etat];
      code=arrete?"err":"warn";
    }
    var aide = marche && !live && (absent || arrete) ? '<section class="p c12" id="gn-aide"><h2>' + T("À faire sur le serveur","Steps on the server") +
      "</h2><p>" + T("Depuis le dossier du hub, démarrez Ginan puis vérifiez son journal.","From the hub directory, start Ginan and check its log.") + "</p>" +
      ["docker compose up -d ginan","docker compose logs ginan"].map(function(cmd){
        return '<p class="act"><code>'+cmd+'</code>'+VR.bouton(T("Copier","Copy"),{attrs:' data-copie-gn=""'})+'</p>';
      }).join("") + "</section>" : "";
    return aideSeule ? aide : VC.verdict(code,nom,note);
  }
  var definition = {
    attente: function(lg) {
      return '<h1>' + (lg==="en" ? "Ginan" : "Ginan") + '</h1><section class="p" data-attente>' +
        (lg==="en" ? "Ginan budget · Loading…" : "Budget de Ginan · Chargement…") + "</section>";
    },
    onglet: "caster.html", sous: "ginan.html", demo: true,
    titre: { fr: "SSR et PPP", en: "SSR and PPP" },
    intervalle: 10000,
    eteints: function (d) { return d ? VR.eteints(d.vbs) : null; },
    charger: function (api) {
      // Mode démonstration montré : Ginan et PPP fictifs, et rien du vrai Ginan n'est lu.
      return Promise.all([VR.lire(api, "/api/v1/me"), VC.lireDemo(api,"ginan"), VR.lireVbs(api)]).then(function (r0) {
        var x = r0[1];
        if (VC.demoActif(x)) { return { me: r0[0], ssr: x.ssr, ppp: x.ppp, bases: Array.isArray(x.bases) ? x.bases : null, res: x.resources, vbs: r0[2], demoGinan: x }; }
        return Promise.all([VR.lire(api, "/api/v1/ssr"), null, VR.lire(api, "/api/v1/bases?limit=2000"), VR.lire(api, "/api/v1/host/resources").catch(function (e) {
            // Le budget indisponible avec une réponse JSON laisse le calcul lisible.
            // Le silence du frontal doit au contraire proposer « Réessayer ».
            if (e instanceof Vigie.Muet && e.statut === 503 && e.erreurJson) { return null; }
            throw e;
          }).then(async function(res) {
            var obs=res && res.observation;
            if (obs && obs.fresh && !(obs.capacity && obs.capacity.memory_bytes>0)) {
              var h=await VR.lire(api,"/api/v1/host"), inv=h && h.state && h.state.inventory;
              if (inv) { res.memoireInventaire=inv.mem_total_bytes; }
            }
            return res;
          }),
          VR.lire(api, "/api/v1/ssr/ginan/observation")]).then(function (r) {
          return { demoIllisible:!x, me: r0[0], ssr: r[0], ppp: r[1], bases: r[2] && Array.isArray(r[2].items) ? r[2].items : null, res: r[3], vbs: r0[2], gobs: r[4] };
        });
      });
    },
    contenu: function (lg, d) {
      var t = TXT[lg], op = VC.operateur(d.me), fx = !!d.demoGinan;
      var haut = VR.ph(t.titre, fx ? t.fxPhrase : lg==="en"?"Compute your own SSR corrections from your bases, with Ginan.":
        "Calculer vos propres corrections SSR à partir de vos bases, avec Ginan.") + (message && !fx ? VR.message(message.sorte, message.texte) : "") + VC.onglets(lg, 1);
      if (d.demoIllisible) { haut += VC.avisLecture(lg); }
      if (!d.ssr) { return haut + '<div class="g"><section class="p c12">' + VR.inconnu(lg, t.inconnu) + "</section></div>"; }
      if (!fx) { haut += bilanProgramme(lg,d); }
      var gin = observe(lg, t, d, !!d.me && d.me.role === "admin") + reglagesGinan(lg, t, d, op) + detailEcartees(lg, t, d), reste = fx ? "" : BudgetGinan.contenu(lg,d);
      var ajouts = gin + reste;
      if (fx) {
        // Ginan et PPP fictifs : la même vue, marquée « fictif », commandes désactivées ; convergence et
        // comparaison à la position déclarée en plus, avant le PPP des bases.
        var avis = VC.avisFictif(lg, t.fxT, t.fxPastille, t.fxP1, '<p style="margin:10px 0 0;font-size:13px;color:var(--mut)">' + t.fxReelX + "</p>");
        ajouts = '<p class="c12"><a class="li" href="'+esc(t.aide)+'">'+t.notes+"</a></p>" + reglagesGinan(lg, t, d, op) + detailEcartees(lg, t, d) + convergence(lg, t, d.demoGinan) + comparaison(lg, t, d.demoGinan);
        return haut + '<div class="g">' + avis + "</div>" + VC.fictif('<div class="g" style="margin-top:22px" data-calculs="vue">' + etat(lg, t, d) + pret(lg, t, d, op) + orbites(lg, t, d, op) +
          publie(lg, t, d) + ecartees(lg, t, d) + "</div>" + '<!-- vigie:ajouts --><div class="g" style="margin-top:22px">' + ajouts + "</div>", lg);
      }
      function T(f,e) { return lg === "en" ? e : f; }
      var cfg = d.ssr.config || {}, g = d.ssr.ginan || {}, actif = !!cfg.ginan_enabled, live = enDirect(d);
      var obs = releve(d), svc = service(obs), absent = programme(d) === "absent";
      var vu = svc && svc.state === "running", donnees = Array.isArray(g.stations) ? g.stations.length : cfg.ginan_enabled === false && !d.ssr.ginan ? 0 : null;
      var ecrit = ["written","unchanged"].includes(g.status), total = basesActives(d)?.length;
      var etapes = [
        [VR.I.puce||VR.I.caster,T("Programme","Program"),vu ? T("En marche","Running") :
          absent ? T("Non installé","Not installed") : T("À vérifier","Check"),vu,
          absent ? T("Installation à prévoir","Installation needed") : svc ? T("Sur le serveur","On server") : T("Relevé absent","No reading")],
        [VR.I.reglages,T("Réglages écrits","Settings written"),ecrit ? T("À jour","Up to date") : T("En attente","Pending"),ecrit,
          g.updated_at ? VR.moment(g.updated_at,lg) : actif ? T("Fichiers de Ginan","Ginan files") : T("Ginan éteint","Ginan off")],
        [VC.IC.vois,T("Bases données","Bases given"),VC.chiffre(donnees,lg)+(total!=null?T(" sur "," of ")+n(total,lg):""),donnees > 0,
          donnees!=null&&total>=donnees? n(total-donnees,lg)+T(" écartées"," left out"):T("Nombre inconnu","Unknown count")],
        [VC.IC.ssr,T("Flux","Stream"),live ? T("Reçu","Received") : T("Non reçu","Not received"),live,esc(cfg.ginan_mountpoint||"GINAN0")]
      ];
      var panneau = '<section class="p c12 moy k-ssr" id="gn-etat"><div class="n1"><span class="nic gd">' + VR.ico(VC.IC.sat) +
        '</span><div><h2>Ginan</h2><p>'+T("Logiciel libre de Geoscience Australia","Open-source software by Geoscience Australia")+'</p></div>' + VC.sw("gn-en",actif,t.interG,T,{gris:!op}) + '</div><ol class="ch4">' +
        etapes.map(function (e) {
          var etat = !actif || !e[3] && (live || !obs) ? "mut" : e[3] ? "ok" : absent ? "warn" : "err";
          return '<li class="et4 ' + etat +
            '"><span class="pi">' + VR.ico(e[0]) + "</span><b>" + e[1] + "</b><strong>" + e[2] + "</strong><span>" + e[4] +
            "</span><em>"+(etat==="ok"?T("bon","good"):etat==="mut"?"—":T("à vérifier","check"))+"</em></li>";
        }).join("") + "</ol>" + VC.dem(T,actif ? esc(cfg.ginan_mountpoint || "—") : T("Éteint","Off"),
          live ? T("Le flux arrive","Stream received") : T("Aucun flux reçu","No stream received"),live ? "ok" : actif ? "warn" : "mut") + "</section>";
      var mem = obs && obs.capacity && obs.capacity.memory_bytes;
      var taille = absent && !live ? '<section class="p c5"><h2>' + T("Ce serveur suffit-il ?","Is this server sufficient?") +
        '</h2><p>' + T("Mémoire disponible sur la machine · ","Server memory · ") +
        (Number.isFinite(mem) ? VR.octets(mem,lg) : T("inconnue","unknown")) + '</p><a class="li" href="#gn-install">' +
        T("L’installer","Install it") + "</a></section>" : "";
      var source = VC.sourceGinan(d.ssr);
      var role = !source ? t.roles.aucun : source.weight > 0 ? t.roles.mele(n(Number(source.weight),lg,source.weight%1?2:0)) : t.roles.obs;
      var derniere = g.stream && g.stream.last_seen;
      var usage = obs && obs.fresh && Number.isFinite(svc?.mem_bytes) ? (mem ?
        t.memSur(VR.octets(svc.mem_bytes,lg),n(Math.round(mem/1e9),lg)) : VR.octets(svc.mem_bytes,lg)) : t.inconnue;
      var precisions = VC.chiffres([[t.role,role],[t.memoire,usage],
        [t.recu,derniere?VC.ilya(derniere,lg):live?t.enDirect:VC.ilya(null,lg)]]);
      var orbite = VC.modeOrbites(cfg);
      var depart = orbite==="none" ? T("éphémérides seules","ephemerides only") :
        orbite==="combined" ? T("sortie combinée","combined output") : esc(cfg.ginan_orbit_mountpoint || "—");
      var plis = '<section class="p c12 plis">' +
        VC.pli("gn-orbites",T("Orbites de départ et nom du flux","Starting orbits and stream name"),depart + ", " + esc(cfg.ginan_mountpoint || "GINAN0"),
          orbites(lg,t,d,op) + reglagesGinan(lg,t,d,op)) + reste +
        VC.pli("gn-publication",T("Ce que Ginan doit publier","What Ginan should publish"),T("messages RTCM","RTCM messages"),publie(lg,t,d)) +
        VC.pli("gn-config",T("Dernière configuration écrite","Last configuration written"),g.updated_at?VC.ilya(g.updated_at,lg):t.inconnue,precisions+detailEcartees(lg,t,d)) +
        VC.pli("gn-install",T("Installer ou mettre à jour","Install or update"),T("le programme","the program"),
          VC.note(t.prevoir(Number.isFinite(mem)?n(Math.round(mem/1e9),lg)+(lg==="en"?" GB":" Go"):""))+installer(t,"0")+
          '<a class="li" href="'+esc(t.aide)+'">'+T("Guide complet","Full guide")+"</a>") + "</section>";
      var suite = pret(lg,t,d,op) + ecartees(lg,t,d) + observe(lg,t,d,!!d.me && d.me.role === "admin") + plis;
      if (absent && !actif && !d.ssr.ginan && d.gobs?.enabled === false) {
        var installation = '<section class="p c7" id="gn-debut"><h2>'+T("L’installer","Install it")+"</h2>"+
          VC.note(t.prevoir(Number.isFinite(mem)?n(Math.round(mem/1e9),lg)+(lg==="en"?" GB":" Go"):""))+
          '<a class="li" href="#gn-install">'+T("Comment l’installer","How to install it")+'</a></section>';
        return haut + '<div class="g">' + panneau + taille + installation +
          '<details class="c12" id="gn-avance" data-avance'+(avance?" open":"")+'><summary class="deplier">'+T("Réglages et contrôles","Settings and checks")+
          '</summary><div class="g">'+suite+"</div></details></div>";
      }
      return haut + '<div class="g">' + panneau + bilanProgramme(lg,d,true) + taille + suite + "</div>";
    },
    brancher: function (main, d, o) {
      VR.suivre(o);
      VR.brancherReessayer(main, o);
      main.querySelectorAll("[data-copie-gn]").forEach(function(b) {
        b.onclick=async function() {
          try {
            await navigator.clipboard.writeText(b.parentNode.querySelector("code").textContent);
            b.textContent=lg==="en"?"Copied":"Copié";
          } catch {
            b.textContent=lg==="en"?"Copy manually":"Copier à la main";
          }
        };
      });
      if (retourFocus) {
        main.querySelector("#"+retourFocus)?.focus({preventScroll:true});
        retourFocus = "";
      }
      var controles = main.querySelector("#gn-avance");
      if (controles) { controles.addEventListener("toggle", function () { avance=controles.open; }); }
      var budget = main.querySelector("#gn-budget");
      if (budget && !d.demoGinan) { BudgetGinan.brancher(budget,d,o); }
      var lg = o.langue(), t = TXT[lg], m = t.msg;
      var $ = function (id) { return main.ownerDocument.getElementById(id); };
      var dire = function (sorte, texte) { message = { sorte: sorte, texte: texte }; o.rendre(); };
      var echec = function (e) { envoi = false; dire("err", m.echec + VR.raison(e, lg)); };
      // Le rendu qui suit une écriture (réussie ou non) rend les boutons à nouveau actifs.
      envoi = false;
      main.querySelectorAll("button[aria-busy]").forEach(function (x) { x.removeAttribute("aria-busy"); });
      var occuper = function (bt) { if (envoi) { return false; } envoi = true;
        if (bt.id === "gn-en" || bt.id === "gn-obs-basculer") { retourFocus = bt.id; bt.focus(); }
        bt.setAttribute("aria-busy", "true"); return true; };
      var envoyer = function (bt, chemin, corps, texte, sorte) {
        if (!occuper(bt)) { return; }
        o.api(chemin, { methode: "PATCH", corps: corps }).then(function (r) {
          message = { sorte: r && r.caster_warning ? "warn" : sorte || "ok", texte: r && r.caster_warning ? r.caster_warning : texte }; orbChoix = null; o.rafraichir();
        }, echec);
      };
      function ancre() {
        var c = location.hash && $(location.hash.slice(1));
        if (c && main.contains(c)) {
          for (var pli=c.closest("details");pli;pli=pli.parentElement.closest("details")) { pli.open = true; }
          if (c.id === "gn-budget") { c.querySelector("summary")?.focus({preventScroll:true}); }
          c.scrollIntoView({block:"start"});
        }
      }
      window.onhashchange = ancre;
      if (!place && location.hash) { place = true; ancre(); }
      var b = $("gn-notes");
      if (b) { b.addEventListener("click", function () { location.assign(t.aide); }); }
      b = $("gn-voir");
      if (b) { b.addEventListener("click", function () { var c = $("gn-ecartees"); if (c) { var pli = c.closest("details"); if (pli) { pli.open = true; } c.scrollIntoView({ block: "start" }); var a = c.querySelector("a"); if (a) { a.focus(); } } }); }
      // Ginan fictif : aucune commande d'écriture branchée (boutons et champs déjà désactivés).
      if (!d.ssr || d.demoGinan || d.demoSsr) { return; }
      b = $("gn-details");
      if (b) { b.addEventListener("toggle", function () { deplie = this.open; }); }
      b = $("gn-installer");
      if (b) { b.addEventListener("toggle", function () { installe = this.open; }); }
      // Interrupteur de Ginan : s'applique au clic, après confirmation ; seul ginan_enabled est envoyé.
      b = $("gn-en");
      if (b) { b.removeAttribute("data-sw"); }
      if (b && b.nodeName === "INPUT" && !b.disabled) {
        var be = b, allumerG = !(d.ssr.config && d.ssr.config.ginan_enabled), pr = programme(d);
        be.addEventListener("change", async function () {
          be.checked = !allumerG;
          if (envoi) { return; }
          var mp = $("gn-mp");
          if (orbChoix || (mp && mp.value.trim() !== String(d.ssr.config.ginan_mountpoint || ""))) { deplie = true; dire("warn", m.brouillon); return; }
          if (!await VC.confirmer(be,lg,allumerG ? t.allumerQ[pr] : t.eteindreQ(d.ssr.config.ginan_mountpoint || "GINAN0"), allumerG ? t.inter.on : t.inter.off)) { return; }
          envoyer(be, "/api/v1/ssr", { ginan_enabled: allumerG }, !allumerG ? m.gOff : pr === "absent" ? m.gOnAbsent : m.gOn, allumerG && pr === "absent" ? "warn" : "ok");
        });
      }
      // Lecture du flux de Ginan (administrateur) : allumer ou éteindre, puis relire la page.
      b = $("gn-obs-basculer");
      if (b && b.nodeName === "BUTTON" && d.gobs) {
        var bo = b, allumer = !d.gobs.enabled;
        bo.addEventListener("click", async function () {
          if (!allumer && !await VC.confirmer(bo,lg,lg === "en" ? "Values already read are erased." :
            "Les valeurs déjà relevées sont effacées.",lg === "en" ? "Turn off" : "Éteindre")) { return; }
          if (!occuper(bo)) { return; }
          o.api("/api/v1/ssr/ginan/observation/settings", { methode: "PUT", corps: { enabled: allumer } }).then(function () {
            message = { sorte: "ok", texte: allumer ? t.obs.msgOn : t.obs.msgOff }; o.rafraichir();
          }, echec);
        });
      }
      var src = VC.sourceGinan(d.ssr);
      b = $("gn-meler");
      if (b && src) {
        var bm = b;
        bm.addEventListener("click", async function () {
          if (!await VC.confirmer(bm,lg,t.melerQ,t.meler)) { return; }
          envoyer(bm, "/api/v1/ssr/sources/" + encodeURIComponent(src.id), { weight: 1 }, m.melee);
        });
      }
      // Orbites de départ : éphémérides seules ou sortie combinée, enregistrées aussitôt (après
      // confirmation) ; « un autre flux SSR » se choisit dans les réglages de Ginan (partie ajoutée).
      main.querySelectorAll('input[name="orb"]').forEach(function (r) {
        r.addEventListener("change", async function () {
          var v = r.value;
          if (v === "mp") { orbChoix = "mp"; o.rendre(); var c = $("gn-orb-mp"); if (c) { c.scrollIntoView({ block: "center" }); c.focus(); } message = null; return; }
          if (!await VC.confirmer(r,lg,t.orbQ[v],t.gEnregistrer)) { o.rendre(); return; }
          orbChoix = v;
          o.api("/api/v1/ssr", { methode: "PATCH", corps: { ginan_orbit_mountpoint: v === "none" ? "" : null } }).then(function () {
            message = { sorte: "ok", texte: m.orb }; orbChoix = null; o.rafraichir();
          }, function (e) { orbChoix = null; dire("err", m.echec + VR.raison(e, lg)); });
        });
      });
      var val = function (id) { var e = $(id); return e ? e.value.trim() : ""; };
      var num = function (id) { var v = val(id); return v === "" ? NaN : Number(v); };
      var coche = function (id) { var e = $(id); return !!(e && e.checked); };
      b = $("gn-ok");
      if (b) {
        var bg = b;
        bg.addEventListener("click", async function () {
          var mp = val("gn-mp"), mode = orbChoix || VC.modeOrbites(d.ssr.config), orb = mode === "none" ? "" : mode === "combined" ? null : val("gn-orb-mp");
          if (!VC.MP_RE.test(mp) || (mode === "mp" && !VC.MP_RE.test(orb))) { dire("warn", m.mp); return; }
          var ancien = d.ssr.config.ginan_mountpoint;
          if (ancien && ancien !== mp && !await VC.confirmer(bg,lg,lg === "en" ?
            "Rename stream to " + mp + "? Rovers using " + ancien + " will no longer receive it." :
            "Renommer le flux en " + mp + " ? Un rover réglé sur " + ancien + " ne recevra plus rien.",t.gEnregistrer)) { return; }
          envoyer(bg, "/api/v1/ssr", { ginan_mountpoint: mp, ginan_orbit_mountpoint: orb }, m.ginan);
        });
      }
      b = $("pp-ok");
      if (b) {
        var bp = b;
        bp.addEventListener("click", function () {
          var mp = val("pp-mp"), itv = num("pp-itv"), log = num("pp-log"), warn = num("pp-warn");
          if (mp && !VC.MP_RE.test(mp)) { dire("warn", m.mp); return; }
          if (!(itv >= 1 && itv <= 60)) { dire("warn", m.itv); return; }
          if (!(log >= 5 && log <= 3600)) { dire("warn", m.log); return; }
          if (!(warn >= 0.001 && warn <= 10)) { dire("warn", m.warn); return; }
          envoyer(bp, "/api/v1/ppp", { ppp_mountpoint: mp, ppp_interval_s: itv, ppp_log_interval_s: log, ppp_offset_warn_m: warn, ppp_ar: coche("pp-ar"), atmo_enabled: coche("pp-atmo"),
            ppp_iono_constraint: coche("pp-iono") }, m.ppp);
        });
      }
      b = $("pv-ok");
      if (b) {
        var bv = b;
        bv.addEventListener("click", function () {
          var km = num("pv-km"), nb = num("pv-n");
          if (!(km >= 1 && km <= 500)) { dire("warn", m.km); return; }
          if (!(Number.isInteger(nb) && nb >= 1 && nb <= 6)) { dire("warn", m.n); return; }
          envoyer(bv, "/api/v1/ppp", { rtk_max_km: km, rtk_neighbours: nb }, m.ppp);
        });
      }
      b = $("cs-ok");
      if (b) {
        var bc = b;
        bc.addEventListener("click", async function () {
          var out = val("cs-out"), itv = num("cs-itv"), clk = num("cs-clk"), orb = num("cs-orb"), minp = num("cs-min"), prov = num("cs-prov"), sol = num("cs-sol"), eph = val("cs-eph-mp");
          if (!VC.MP_RE.test(out) || !VC.MP_RE.test(eph)) { dire("warn", m.mp); return; }
          if (!(itv >= 1 && itv <= 60)) { dire("warn", m.itv); return; }
          if (!(clk >= 0.01 && clk <= 10) || !(orb >= 0.01 && orb <= 10)) { dire("warn", m.tol); return; }
          if (!(Number.isInteger(minp) && minp >= 1 && minp <= 16)) { dire("warn", m.min); return; }
          if (!(Number.isInteger(prov) && prov >= 0 && prov <= 65535) || !(Number.isInteger(sol) && sol >= 0 && sol <= 15)) { dire("warn", m.ids); return; }
          var cfg = d.ssr.config || {};
          var causes = [], en = lg === "en";
          if (cfg.enabled && cfg.output_mountpoint !== out) { causes.push(VC.effetSSR(d.ssr,null,lg)); }
          if (cfg.eph_enabled && (!coche("cs-eph") || cfg.eph_mountpoint !== eph)) {
            causes.push((en ? "Rovers using this stream will lose ephemerides: " : "Les rovers perdront les éphémérides sur ") + cfg.eph_mountpoint + ".");
          }
          var disponibles = (d.ssr.sources || []).filter(function (x) { return x.enabled && x.kind === "ssr" && x.weight > 0 && x.state &&
            x.state.active !== false && x.state.status === "up" && VC.secondes(x.state.updated_at) <= 300; }).length;
          if (cfg.enabled && minp > cfg.min_providers && minp > disponibles) { causes.push(en ? "The stream will stop." : "Le flux s’arrêtera."); }
          if (causes.length && !await VC.confirmer(bc,lg,causes.join(" "),t.cEnregistrer)) { return; }
          envoyer(bc, "/api/v1/ssr", { output_mountpoint: out, update_interval_s: itv, max_clock_dev_m: clk, max_orbit_dev_m: orb, min_providers: minp,
            phase_bias_from: val("cs-pb"), provider_id: prov, solution_id: sol, eph_enabled: coche("cs-eph"), eph_mountpoint: eph }, m.ssr);
        });
      }
    }
  };
  VC.combinaison = function (lg,d,op) {
    var cartes = combinaison(lg,TXT[lg],d,op);
    if (message) cartes.reglages = VR.message(message.sorte,message.texte) + cartes.reglages;
    return cartes;
  };
  VC.reglagesPosition = function (lg,d,op,liens) {
    var t=TXT[lg], en=lg==="en", attend=!d.ppp || !d.ssr;
    var nombre = d.pos?.methods?.satellite?.requested;
    var effectif = Number.isFinite(nombre) ? VR.nombre(nombre,lg)+(nombre===1?" base":" bases") : "";
    var rare = en ? "rarely needed" : "rarement utile";
    var attente=d.reglagesLus ? VR.inconnu(lg,t.inconnu) : (en?"Loading…":"Chargement…");
    return '<section class="p c12 plis">'+(message ? VR.message(message.sorte,message.texte) : "") +
      VC.pli("ppp-bases",en?"All PPP measurements":"Toutes les mesures PPP",effectif,attend?attente:pppBases(lg,t,d,op)) +
      VC.pli("ppp-reglages",en?"Satellite check settings":"Réglages du contrôle par satellite",rare,attend?attente:reglagesSatellite(lg,t,d,op)) +
      VC.pli("ppp-voisines",en?"Neighbour check settings":"Réglages du contrôle par les voisines",rare,attend?attente:voisines(lg,t,d,op)) +
      (liens||"")+"</section>";
  };
  VC.brancherCalcul = definition.brancher;
  VC.courbeDemo = function (lg,x) { return convergence(lg,TXT[lg],x) + comparaison(lg,TXT[lg],x); };
  if (location.pathname.endsWith("/ginan.html")) {
    if (["#ppp-bases","#ppp-voisines"].includes(location.hash)) { location.replace("positions.html" + location.hash); }
    else if (location.hash === "#ssr-combinaison") { location.replace("ssr.html" + location.hash); }
    else { Vigie.page(definition); }
  }
})();
