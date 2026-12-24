// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Serveur » : données du hub :
//   GET /api/v1/host?detail=c (avec les champs propres au hub C : horloge, version des images ; dernier relevé de l'agent hôte, inventaire, mises à jour, demande en attente,
//   suggestions), GET /api/v1/host/history?hours=24 (courbe), POST/DELETE /api/v1/host/request
//   (nettoyage, redémarrage, mises à jour : demandés ici, faits par la machine), GET/PUT
//   /api/v1/branding/name (titre affiché), GET/PUT /api/v1/branding (nom du réseau, sous le titre).
// Parties ajoutées de l'onglet « Serveur », faites avec les éléments de base et
// affichées seulement quand leur route répond (une fonction absente de ce hub ne s'affiche pas) :
// mises à jour du système et demandes à la machine, machine et conteneurs, redondance et contrôle
// local de bascule, fenêtres de maintenance, contrôle de bascule, sécurité des pages.
// Pages publiques (propre au hub C) : un interrupteur par page (GET/PUT
// /api/v1/public-pages/settings, journalisé), annoncé comme tel (rôle « switch », quatrième
// amendement du protocole), au-dessus du nom de l'exploitant (GET/PUT /api/v1/public-pages/operator,
// journalisé), nommé par le badge des coûts de /bilan, sur la page du titre affiché (D2).
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var T = {
    fr: {
      titre: "Serveur",
      desc: "La machine du hub : matériel, système, charge sur 24 heures. Les mises à jour, le nettoyage et le redémarrage sont demandés ici et faits par la machine.",
      redemarrer: "Redémarrer…", proc: "Processeur", mem: "Mémoire", disque: "Disque", temp: "Température", allume: "Allumé depuis",
      coeurs: function (n) { return n + (n > 1 ? " cœurs" : " cœur"); }, jours: function (n) { return n > 1 ? "jours" : "jour"; },
      heures: "h", minutes: "min", dernierRedem: function (d) { return "dernier redémarrage " + d; },
      bride: "bridé (alimentation ou chaleur)", pasBride: "pas de bridage",
      charge: "Charge sur 24 heures", procPct: "Processeur %", memPct: "Mémoire %", chargeAria: "Processeur et mémoire sur 24 heures", hier: "hier ",
      chargeVide: "Le processeur et la mémoire, heure par heure, apparaîtra ici après la première heure de marche.",
      chargeInconnue: "Le serveur ne donne plus sa charge. La valeur n'est pas zéro : elle n'est pas connue.",
      suggestions: "Suggestions", rienASignaler: "Rien à signaler", rienDetail: "Les relevés des 24 dernières heures ne demandent rien.",
      nettoyer: "Nettoyer les fichiers temporaires", systeme: "Système", machine: "Machine", sys: "Système", hub: "Hub", caster: "Caster", heure: "Heure",
      version: function (v) { return "version " + v; }, nonReleve: "non relevée par l’agent",
      casterSansVersion: "version inconnue : l’image du caster n’annonce pas de version", casterImage: function (i) { return "image " + i; },
      casterAbsent: "conteneur du caster non relevé par l’agent",
      horlogeOk: function (e) { return "synchronisée (NTP du système)" + (e != null ? " · erreur estimée " + e + " ms" : ""); },
      horlogeNon: "non synchronisée : le noyau ne suit aucune source de temps", horlogeAncienne: "inconnue : agent de la machine sans relevé de l’horloge",
      horlogeLue: { adjtimex_denied: "inconnue : lecture de l’état de l’horloge refusée par le système", adjtimex_missing: "inconnue : noyau sans état de l’horloge", adjtimex_failed: "inconnue : état de l’horloge illisible" },
      titreAffiche: "Titre affiché", reglable: "réglable", titreChamp: "Titre en haut des pages",
      titreAide: function (def, reseau) { return "Vide : « " + def + " ». Le nom du réseau " + (reseau ? "(" + reseau + ") s’affiche dessous." : "s’affiche dessous (aucun pour l’instant)."); },
      reseauChamp: "Nom du réseau, sous le titre", reseauAide: function (def) { return def ? "Vide : « " + def + " »." : "Vide : rien sous le titre."; },
      enregistrer: "Enregistrer", enregistre: "Titre et nom du réseau enregistrés.",
      agentAbsent: "Agent du serveur non configuré",
      agentAbsentTxt: "HOST_AGENT_TOKEN manque dans .env (écrit par deploy/install.sh) : relancer l’installation, ou ajouter la variable puis « docker compose up -d host backoffice ».",
      aucunReleve: "Aucun relevé reçu : vérifier le service « host » (docker compose ps host, docker compose logs host).",
      machineTitre: "Machine", perime: function (q) { return "agent muet · relevé " + q; }, releve: function (q) { return "relevé " + q; },
      // demandes à la machine
      actions: {
        upgrade: ["Mettre à jour le système", "apt-get upgrade exécuté par la machine (paquets Debian). Les services continuent de tourner ; un redémarrage peut ensuite être demandé.",
          "Installer les mises à jour du système maintenant ?", "Installer maintenant"],
        "hub-update": ["Mettre à jour le hub", "Installe le dernier code de la branche suivie, y compris ce qui n’est pas encore publié ; une version publiée s’installe depuis Système › Mises à jour. deploy/update.sh : récupération du code, reconstruction des images (long sur Raspberry Pi) et redémarrage des services du hub."],
        prune: ["Nettoyer les fichiers temporaires", "Supprime les images et caches de construction inutilisés, limite le journal du système à 200 Mo."],
        reboot: ["Redémarrer le serveur", "Coupe le caster et toutes les bases connectées pendant une à deux minutes."]
      },
      demandeFaite: function (n) { return "Demande enregistrée : " + n + "."; }, annuler: "Annuler", fermer: "Fermer",
      demandes: "Mises à jour et demandes", paquets: "Paquets Debian", aJour: "à jour", inconnue: "liste inconnue",
      aMettre: function (n) { return n + (n > 1 ? " paquets à mettre à jour" : " paquet à mettre à jour"); },
      redemRequis: "Redémarrage", requis: "demandé par le système", hubRev: "Code du hub", sansRetard: "aucun commit de retard sur la branche", recherche: "Rechercher une version du hub", versionHub: function (v) { return "Installer la version " + v + " du hub"; }, nonVerif: "non vérifiable", retard: function (n) { return n + (n > 1 ? " commits de retard" : " commit de retard"); },
      docker: "Docker", attente: "Demande en attente", attenteTxt: function (a, qui, q) { return a + " · par " + qui + " · " + q + " (faite au prochain passage du minuteur, 5 min au plus)"; },
      annulerDemande: "Annuler la demande", demandeAnnulee: "Demande annulée.", derniere: "Dernière action",
      reussie: "réussie", echec: "échec", sortie: "Voir la sortie", sortieTitre: "Sortie de la dernière action",
      // machine et conteneurs
      conteneurs: "Machine et conteneurs", service: "Service", etat: "État", memoire: "Mémoire", redemarrages: "Redémarrages", depuis: "Depuis",
      enMarche: "en marche", hote: "Nom de la machine", noyau: "Noyau", charge1: "Charge sur 1 min", swap: "Mémoire d’échange", reseau: "Réseau",
      recuEnvoye: function (r, e) { return "reçu " + r + "/s · envoyé " + e + "/s"; }, interfaces: "Interfaces réseau", iface: "Interface", recu: "Reçu", envoye: "Envoyé", erreurs: "Erreurs",
      disques: "Disques", libre: function (l, t) { return "libre " + l + " sur " + t; }, base: "Base de données", tables: "Tables les plus grosses",
      retention: function (j) { return "conservation " + j + " j"; }, lignes: "lignes", smart: "SMART",
      smartL: { passed: "bon", failed: "défaut", warning: "avertissement", unknown: "inconnu" },
      sdSsd: function (x) { return x + " : données sur carte SD alors qu’un SSD est disponible."; },
      // redondance
      redondance: "Redondance du hub et du calcul", lectureSeule: "Lecture seule : ces observations ne donnent aucune autorisation de bascule et ne prouvent pas la précision GNSS.",
      redEtats: { unconfigured: "Non configurée", unavailable: "Rapport indisponible", invalid: "Rapport refusé", stale: "Rapport périmé", recent: "Observation récente" },
      roles: { standby: "Secours", active: "Principal", blocked: "Bloqué", promoting: "Promotion en cours", joining: "Réintégration en cours", unconfigured: "Non configurée" },
      phases: { idle: "Au repos", preparing: "Préparation", converging: "Convergence à froid", publishing: "Publication déclarée", blocked: "Bloqué", unconfigured: "Non configurée" },
      site: "Site observé", roleHub: "Rôle du hub", genHub: "Génération du hub", retardRep: "Retard de réplication", etatCalcul: "État du calcul", calculateur: "Calculateur", genCalcul: "Génération du calcul",
      controleMuet: "Le hub ne répond pas. Aucune commande envoyée.",
      controleLocal: "Contrôle local de bascule…", controleIndispo: "Contrôleur local indisponible ; aucune commande envoyée.",
      controleTxt: "Le contrôleur vérifiera l’isolation, la réplication et les droits de bascule. Aucune preuve ne peut être remplacée depuis cette page. Après une réponse incertaine, consulter l’état ; ne pas répéter la commande.",
      promouvoir: "Demander la promotion", reintegrer: "Demander la réintégration",
      confirmerCmd: "Confirmer cette demande au contrôleur local ? Elle sera journalisée et ne sera pas répétée automatiquement.",
      reponseOk: "Réponse du contrôleur reçue. Consulter l’état actuel.", reponseIncertaine: "Résultat incertain. Consulter l’état sans répéter la commande.",
      // fenêtres
      fenetres: "Fenêtres de maintenance", fenetresAide: "Les incidents qui tombent dedans sont mis de côté par le banc d’endurance ; rien n’est deviné.",
      fenetresFermees: "Fermées sur ce hub (réglage MH_MAINTENANCE_DIR).", debut: "Début", debutAide: "Vide : maintenant ; au plus tôt 10 min avant maintenant, à l’avance c’est permis.",
      duree: "Durée", portee: "Portée", type: "Type", motif: "Motif (facultatif)", declarer: "Déclarer la fenêtre", fin: "Fin", par: "Par",
      aucuneFenetre: "Aucune fenêtre déclarée.", annulerFenetre: "Annuler", terminer: "Terminer maintenant", fenetreDeclaree: "Fenêtre déclarée.", fenetreAnnulee: "Fenêtre annulée.",
      durees: [[15, "15 min"], [30, "30 min (recommandé : une mise à jour du routeur dure 5 à 15 min, plus la reprise des flux)"], [60, "1 h"], [120, "2 h"], [240, "4 h"], [720, "12 h (le maximum)"]],
      portees: [["deux", "Les deux machines (recommandé)"], ["hub", "serveur d’essai seul (le hub)"], ["station", "poste d’essai seul (la station)"]],
      types: [["routeur_unifi", "Routeur UniFi (recommandé : seule maintenance planifiée connue)"], ["box_internet", "Box internet"], ["electricite", "Travaux électriques"], ["autre", "Autre"]],
      etatsF: { a_venir: "à venir", en_cours: "en cours", finie: "finie", annulee: "annulée" },
      // contrôle de bascule
      bascule: "Contrôle de bascule", basculeAide: "L’outil deploy/bascule/controle-bascule.sh ne fait que lire et rapporter ; cette page n’exécute rien, elle règle.",
      basculeFerme: "Fermé sur ce hub (réglage MH_BASCULE_DIR).", nonInscriptible: "Le dossier des réglages n’est pas inscriptible par le hub : les réglages ne peuvent pas être enregistrés ici.",
      outil: "Outil", actifs: [["non", "Éteint (recommandé hors bascule)"], ["oui", "Allumé : l’outil accepte de lire et de rapporter"]],
      nombres: [["facteur_docker", "Place demandée sur le disque de Docker (× la taille de la base)", 1, 20, 5], ["facteur_sauvegardes", "Place demandée sur le disque des sauvegardes (× la taille de la base)", 1, 20, 2],
        ["reserve_mo", "Réserve fixe (Mo)", 0, 1048576, 9000], ["seuil_disque_pct", "Remplissage maximal du disque après l’opération (%)", 50, 99, 90],
        ["conservation_jours", "Conservation des relevés (jours)", 1, 182, 182], ["lignes_max_empreinte", "Tables trop grosses pour l’empreinte (lignes, 0 = aucune limite)", 0, 999999999999, 0]],
      recommande: function (v) { return "recommandé : " + v; }, tablesPrevues: "Tables dont le changement est prévu (séparées par des virgules)",
      remettre: "Remettre les choix recommandés", releves: "Relevés enregistrés", aucunReleveB: "Aucun relevé enregistré.", perimeB: "périmé", garde: "gardé",
      prisLe: "Pris le", releve1: "Relevé", basculeOk: "Réglages du contrôle de bascule enregistrés.", entier: function (l, a, b) { return l + " : un nombre entier de " + a + " à " + b + "."; },
      // sécurité
      securite: "Sécurité des pages", securiteAide: "Le navigateur n’exécute et ne charge que ce que le hub a prévu.",
      modes: [["rapport", "Rapport seulement (recommandé pour commencer : rien n’est bloqué, le relevé montre ce qui le serait)"], ["bloquant", "Bloquant (quand le relevé est resté vide deux semaines)"]],
      mode: "Mode", modeOrigine: { reglage: "réglé ici", demarrage: "réglage de démarrage du hub (MH_CSP_MODE)" }, violations: "Violations signalées par les navigateurs",
      violationsAide: function (j) { return "Un compte par jour, par page et par règle : aucune adresse, aucun compte, aucun navigateur n’est gardé. Conservation : " + j + " jours."; },
      aucuneViolation: function (d) { return "Aucune violation signalée depuis le " + d + "."; }, jour: "Jour", page: "Page", regle: "Règle", source: "Source refusée", effet: "Effet", nombre: "Nombre",
      modeOk: "Mode enregistré.", ignores: function (n) { return "Rapports ignorés depuis le démarrage : " + n + "."; },
      reservéAdmin: "Seul un administrateur peut changer ce réglage.",
      publiques: "Pages publiques", publiquesMeta: "éteintes par défaut",
      publiquesAide: "Pages montrées à tout le monde, sans compte. Chacune est éteinte par défaut ; éteinte, son adresse répond « page éteinte » (404). Chaque changement est noté au journal de modération.",
      allumee: "allumée", eteinte: "éteinte", deuxPoints: " : ",
      pageChangee: function (t, on) { return t + (on ? " allumée." : " éteinte."); },
      exploitantChamp: "Exploitant du réseau, nommé dans le bilan",
      exploitantAide: function (def) { return "Vide : « " + def + " ». Le badge des coûts de /bilan dit « écrit par » ce nom."; },
      exploitantOk: "Exploitant enregistré."
    },
    en: {
      titre: "Server",
      desc: "The hub machine: hardware, system, load over 24 hours. Updates, cleanup and restart are requested here and done by the machine.",
      redemarrer: "Restart…", proc: "Processor", mem: "Memory", disque: "Disk", temp: "Temperature", allume: "Up for",
      coeurs: function (n) { return n + (n > 1 ? " cores" : " core"); }, jours: function (n) { return n > 1 ? "days" : "day"; },
      heures: "h", minutes: "min", dernierRedem: function (d) { return "last restart " + d; },
      bride: "throttled (power or heat)", pasBride: "no throttling",
      charge: "Load over 24 hours", procPct: "Processor %", memPct: "Memory %", chargeAria: "Processor and memory over 24 hours", hier: "yesterday ",
      chargeVide: "Processor and memory, hour by hour, will appear here after the first hour of running.",
      chargeInconnue: "The server no longer gives its load. The value is not zero: it is not known.",
      suggestions: "Suggestions", rienASignaler: "Nothing to report", rienDetail: "The readings of the last 24 hours call for nothing.",
      nettoyer: "Clean temporary files", systeme: "System", machine: "Machine", sys: "System", hub: "Hub", caster: "Caster", heure: "Time",
      version: function (v) { return "version " + v; }, nonReleve: "not read by the agent",
      casterSansVersion: "version unknown: the caster image announces no version", casterImage: function (i) { return "image " + i; },
      casterAbsent: "caster container not read by the agent",
      horlogeOk: function (e) { return "synchronised (system NTP)" + (e != null ? " · estimated error " + e + " ms" : ""); },
      horlogeNon: "not synchronised: the kernel follows no time source", horlogeAncienne: "unknown: the machine agent does not read the clock",
      horlogeLue: { adjtimex_denied: "unknown: reading the clock state refused by the system", adjtimex_missing: "unknown: kernel without clock state", adjtimex_failed: "unknown: clock state unreadable" },
      titreAffiche: "Title shown", reglable: "can be changed", titreChamp: "Title at the top of pages",
      titreAide: function (def, reseau) { return "Empty: “" + def + "”. The network name " + (reseau ? "(" + reseau + ") shows below it." : "shows below it (none yet)."); },
      reseauChamp: "Network name, below the title", reseauAide: function (def) { return def ? "Empty: “" + def + "”." : "Empty: nothing below the title."; },
      enregistrer: "Save", enregistre: "Title and network name saved.",
      agentAbsent: "Server agent not configured",
      agentAbsentTxt: "HOST_AGENT_TOKEN is missing from .env (written by deploy/install.sh): run the installation again, or add the variable then “docker compose up -d host backoffice”.",
      aucunReleve: "No reading received: check the “host” service (docker compose ps host, docker compose logs host).",
      machineTitre: "Machine", perime: function (q) { return "agent silent · read " + q; }, releve: function (q) { return "read " + q; },
      actions: {
        upgrade: ["Update the system", "apt-get upgrade run by the machine (Debian packages). Services keep running; a restart may then be requested.",
          "Install the system updates now?", "Install now"],
        "hub-update": ["Update the hub", "Installs the latest code of the followed branch, including what is not published yet; a published version is installed from System › Updates. deploy/update.sh: fetches the code, rebuilds the images (slow on a Raspberry Pi) and restarts the hub services."],
        prune: ["Clean temporary files", "Removes unused images and build caches, limits the system journal to 200 MB."],
        reboot: ["Restart the server", "Cuts the caster and every connected base for one to two minutes."]
      },
      demandeFaite: function (n) { return "Request saved: " + n + "."; }, annuler: "Cancel", fermer: "Close",
      demandes: "Updates and requests", paquets: "Debian packages", aJour: "up to date", inconnue: "list unknown",
      aMettre: function (n) { return n + (n > 1 ? " packages to update" : " package to update"); },
      redemRequis: "Restart", requis: "asked for by the system", hubRev: "Hub code", sansRetard: "no commit behind the branch", recherche: "Search for a hub version", versionHub: function (v) { return "Install hub version " + v; }, nonVerif: "cannot be checked", retard: function (n) { return n + (n > 1 ? " commits behind" : " commit behind"); },
      docker: "Docker", attente: "Pending request", attenteTxt: function (a, qui, q) { return a + " · by " + qui + " · " + q + " (done at the next timer run, 5 min at most)"; },
      annulerDemande: "Cancel the request", demandeAnnulee: "Request cancelled.", derniere: "Last action",
      reussie: "succeeded", echec: "failed", sortie: "Show the output", sortieTitre: "Output of the last action",
      conteneurs: "Machine and containers", service: "Service", etat: "State", memoire: "Memory", redemarrages: "Restarts", depuis: "Since",
      enMarche: "running", hote: "Machine name", noyau: "Kernel", charge1: "Load over 1 min", swap: "Swap", reseau: "Network",
      recuEnvoye: function (r, e) { return "in " + r + "/s · out " + e + "/s"; }, interfaces: "Network interfaces", iface: "Interface", recu: "In", envoye: "Out", erreurs: "Errors",
      disques: "Disks", libre: function (l, t) { return l + " free of " + t; }, base: "Database", tables: "Largest tables",
      retention: function (j) { return "kept " + j + " d"; }, lignes: "rows", smart: "SMART",
      smartL: { passed: "good", failed: "failure", warning: "warning", unknown: "unknown" },
      sdSsd: function (x) { return x + ": data on an SD card although an SSD is available."; },
      redondance: "Hub and computation redundancy", lectureSeule: "Read only: these observations give no permission to fail over and do not prove GNSS accuracy.",
      redEtats: { unconfigured: "Not configured", unavailable: "Report unavailable", invalid: "Report refused", stale: "Report out of date", recent: "Recent observation" },
      roles: { standby: "Standby", active: "Primary", blocked: "Blocked", promoting: "Promotion under way", joining: "Rejoining", unconfigured: "Not configured" },
      phases: { idle: "Idle", preparing: "Preparing", converging: "Cold convergence", publishing: "Publication declared", blocked: "Blocked", unconfigured: "Not configured" },
      site: "Observed site", roleHub: "Hub role", genHub: "Hub generation", retardRep: "Replication lag", etatCalcul: "Computation state", calculateur: "Worker", genCalcul: "Computation generation",
      controleMuet: "The hub is not responding. No command was sent.",
      controleLocal: "Local failover control…", controleIndispo: "Local controller unavailable; no command sent.",
      controleTxt: "The controller will check isolation, replication and failover rights. No proof can be replaced from this page. After an uncertain answer, check the state; do not repeat the command.",
      promouvoir: "Request promotion", reintegrer: "Request rejoining",
      confirmerCmd: "Confirm this request to the local controller? It will be logged and will not be repeated automatically.",
      reponseOk: "Answer received from the controller. Check the current state.", reponseIncertaine: "Uncertain result. Check the state without repeating the command.",
      fenetres: "Maintenance windows", fenetresAide: "Incidents that fall inside are set aside by the endurance bench; nothing is guessed.",
      fenetresFermees: "Closed on this hub (MH_MAINTENANCE_DIR setting).", debut: "Start", debutAide: "Empty: now; at the earliest 10 min before now, ahead of time is allowed.",
      duree: "Duration", portee: "Scope", type: "Type", motif: "Reason (optional)", declarer: "Declare the window", fin: "End", par: "By",
      aucuneFenetre: "No window declared.", annulerFenetre: "Cancel", terminer: "End now", fenetreDeclaree: "Window declared.", fenetreAnnulee: "Window cancelled.",
      durees: [[15, "15 min"], [30, "30 min (recommended: a router update takes 5 to 15 min, plus the streams coming back)"], [60, "1 h"], [120, "2 h"], [240, "4 h"], [720, "12 h (the maximum)"]],
      portees: [["deux", "Both machines (recommended)"], ["hub", "serveur d’essai only (the hub)"], ["station", "poste d’essai only (the station)"]],
      types: [["routeur_unifi", "UniFi router (recommended: the only known planned maintenance)"], ["box_internet", "Internet box"], ["electricite", "Electrical work"], ["autre", "Other"]],
      etatsF: { a_venir: "upcoming", en_cours: "under way", finie: "over", annulee: "cancelled" },
      bascule: "Failover check", basculeAide: "The tool deploy/bascule/controle-bascule.sh only reads and reports; this page runs nothing, it sets.",
      basculeFerme: "Closed on this hub (MH_BASCULE_DIR setting).", nonInscriptible: "The settings folder cannot be written by the hub: settings cannot be saved here.",
      outil: "Tool", actifs: [["non", "Off (recommended outside a failover)"], ["oui", "On: the tool agrees to read and report"]],
      nombres: [["facteur_docker", "Space asked on the Docker disk (× the database size)", 1, 20, 5], ["facteur_sauvegardes", "Space asked on the backup disk (× the database size)", 1, 20, 2],
        ["reserve_mo", "Fixed reserve (MB)", 0, 1048576, 9000], ["seuil_disque_pct", "Highest disk filling after the operation (%)", 50, 99, 90],
        ["conservation_jours", "Readings kept (days)", 1, 182, 182], ["lignes_max_empreinte", "Tables too large for the fingerprint (rows, 0 = no limit)", 0, 999999999999, 0]],
      recommande: function (v) { return "recommended: " + v; }, tablesPrevues: "Tables expected to change (comma separated)",
      remettre: "Put back the recommended choices", releves: "Saved readings", aucunReleveB: "No saved reading.", perimeB: "out of date", garde: "kept",
      prisLe: "Taken on", releve1: "Reading", basculeOk: "Failover check settings saved.", entier: function (l, a, b) { return l + ": a whole number from " + a + " to " + b + "."; },
      securite: "Page security", securiteAide: "The browser only runs and loads what the hub planned.",
      modes: [["rapport", "Report only (recommended to start: nothing is blocked, the readings show what would be)"], ["bloquant", "Blocking (once the readings stayed empty for two weeks)"]],
      mode: "Mode", modeOrigine: { reglage: "set here", demarrage: "hub start-up setting (MH_CSP_MODE)" }, violations: "Violations reported by browsers",
      violationsAide: function (j) { return "One count per day, page and rule: no address, account or browser is kept. Kept for " + j + " days."; },
      aucuneViolation: function (d) { return "No violation reported since " + d + "."; }, jour: "Day", page: "Page", regle: "Rule", source: "Refused source", effet: "Effect", nombre: "Count",
      modeOk: "Mode saved.", ignores: function (n) { return "Reports ignored since start-up: " + n + "."; },
      reservéAdmin: "Only an administrator can change this setting.",
      publiques: "Public pages", publiquesMeta: "off by default",
      publiquesAide: "Pages shown to everyone, without an account. Each is off by default; while off, its address answers “page off” (404). Every change is noted in the moderation log.",
      allumee: "on", eteinte: "off", deuxPoints: ": ",
      pageChangee: function (t, on) { return t + (on ? " turned on." : " turned off."); },
      exploitantChamp: "Network operator, named in the report",
      exploitantAide: function (def) { return "Empty: “" + def + "”. The costs badge of /bilan says “written by” this name."; },
      exploitantOk: "Operator saved."
    }
  };

  function admin(d) { return d.me && d.me.role === "admin"; }
  var focusPub = null; // interrupteur de page publique à qui rendre le clavier après la relecture

  // ---- tuiles
  function tuiles(d, lg, x) {
    var l = d.host && d.host.last, inv = (d.host && d.host.state && d.host.state.inventory) || {}, data = (l && l.data) || {};
    if (!d.host) { return S.vide(lg, "c12", "puce", x.machineTitre, "inconnu", x.chargeInconnue); }
    if (!l) {
      return d.host.agent_configured ? S.vide(lg, "c12", "puce", x.machineTitre, "vide", x.aucunReleve)
        : S.vide(lg, "c12", "puce", x.machineTitre, "eteint", x.agentAbsentTxt, x.agentAbsent);
    }
    var pct = function (v) { return typeof v === "number" ? S.nb(Math.round(v), lg) : "—"; };
    var ton = function (v, w, c) { return typeof v !== "number" ? null : v >= c ? "var(--errt)" : v >= w ? "var(--warnt)" : null; };
    var memSous = typeof inv.mem_total_bytes === "number" && typeof l.mem_used_pct === "number" ? S.partSur(inv.mem_total_bytes * l.mem_used_pct / 100, inv.mem_total_bytes, lg) : "";
    var d0 = (data.disks || [])[0];
    var dSous = d0 && typeof d0.total_bytes === "number" ? S.partSur(d0.total_bytes - (d0.free_bytes || 0), d0.total_bytes, lg) : "";
    var up = data.uptime_s, upV = "—", upU = "", upS = "";
    if (typeof up === "number") {
      if (up >= 86400) { upV = S.nb(Math.floor(up / 86400), lg); upU = x.jours(Math.floor(up / 86400)); }
      else if (up >= 3600) { upV = S.nb(Math.floor(up / 3600), lg); upU = x.heures; }
      else { upV = S.nb(Math.floor(up / 60), lg); upU = x.minutes; }
      var at = Date.parse(l.at);
      if (isFinite(at)) { upS = x.dernierRedem(S.jourMois(new Date(at - up * 1000), lg)); }
    }
    return '<section class="p c12"><div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:10px">' +
      S.tuile(x.proc, pct(l.cpu_pct), "%", typeof inv.cpus === "number" ? x.coeurs(inv.cpus) : "", ton(l.cpu_pct, 70, 90)) +
      S.tuile(x.mem, pct(l.mem_used_pct), "%", memSous, ton(l.mem_used_pct, 80, 92)) +
      S.tuile(x.disque, pct(l.disk_used_pct), "%", dSous, ton(l.disk_used_pct, 80, 90)) +
      S.tuile(x.temp, pct(l.temp_c), "°C", l.throttled === true ? x.bride : l.throttled === false ? x.pasBride : "", ton(l.temp_c, 70, 80)) +
      S.tuile(x.allume, upV, upU, upS) + "</div></section>";
  }

  // ---- courbe sur 24 heures (balisage de base ; x selon l'heure, y : 0 % en bas, 100 % en haut)
  function courbe(d, lg, x) {
    var h = d.histoire;
    if (!h) { return S.vide(lg, "c7", "pouls", x.charge, "inconnu", x.chargeInconnue); }
    var pts = (h.points || []).filter(function (p) { return isFinite(Date.parse(p.at)); });
    if (!pts.length) { return S.vide(lg, "c7", "pouls", x.charge, "vide", x.chargeVide); }
    var t1 = Date.now(), t0 = t1 - 86400000, saut = Math.max(Number(h.bucket_s) || 30, 30) * 3000;
    var trace = function (cle) {
      var s = "", prec = null;
      pts.forEach(function (p) {
        var v = p[cle], t = Date.parse(p.at);
        if (typeof v !== "number" || t < t0 || t > t1) { prec = null; return; }
        var X = (t - t0) / 86400000 * 1000, Y = 170 - Math.min(100, Math.max(0, v)) * 1.6;
        s += (s === "" ? "M" : prec !== null && t - prec <= saut ? " L" : " M") + X.toFixed(1) + " " + Y.toFixed(1);
        prec = t;
      });
      return s;
    };
    var arrondi = function (t) { var d30 = 1800000, o = new Date(t).getTimezoneOffset() * 60000; return new Date(Math.round((t - o) / d30) * d30 + o); };
    var lab = [0, 1, 2, 3].map(function (i) { return arrondi(t0 + i * 21600000); });
    var leg = function (dash, coul, txt) {
      return '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke-width="2.5" stroke-dasharray="' +
        dash + '" style="stroke:var(' + coul + ')"/></svg>' + txt + "</span>";
    };
    var serie = function (cle, dash, coul) {
      var p = trace(cle);
      return p ? '<path d="' + p + '" fill="none" stroke-width="2.2" stroke-dasharray="' + dash + '" vector-effect="non-scaling-stroke" style="stroke:var(' + coul + ')"/>' : "";
    };
    var grille = [10, 90, 170].map(function (y) { return '<path d="M0 ' + y.toFixed(1) + 'H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'; }).join("");
    return '<section class="p c7">' + S.tete("pouls", x.charge) + '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">' +
      leg("", "--G", x.procPct) + leg("6 4", "--E", x.memPct) + '</div><div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:' + S.MONO +
      ';font-size:11px;color:var(--mut);padding:4px 0;min-width:22px;text-align:right"><span>100</span><span>50</span><span>0</span></div><div style="flex:1;min-width:0"><svg role="img" aria-label="' +
      x.chargeAria + '" viewBox="0 0 1000 180" preserveAspectRatio="none" class="draw" style="width:100%;height:180px;display:block">' + grille +
      serie("cpu_pct", "", "--G") + serie("mem_used_pct", "6 4", "--E") + '</svg></div></div><div style="display:flex;justify-content:space-between;font-family:' + S.MONO +
      ';font-size:11px;color:var(--mut);padding:6px 0 0 30px"><span>' + (lab[0].toDateString() !== new Date(t1).toDateString() ? x.hier : "") + S.hm(lab[0]) + "</span><span>" +
      S.hm(lab[1]) + "</span><span>" + S.hm(lab[2]) + "</span><span>" + S.hm(lab[3]) + "</span><span>" + S.hm(new Date(t1)) + "</span></div></section>";
  }

  // Suggestions du hub (src/host.c, textes en français comme le hub Rust) : traduites ici pour
  // l'affichage en anglais, sans changer ce que rend le hub. Un texte inconnu reste en français.
  var EN = [
    [/^Inventaire disque incomplet$/, "Disk inventory incomplete"],
    [/^La capacité et la santé des disques ne sont pas vérifiées\.$/, "Disk capacity and health are not checked."],
    [/^Liste des disques absente ou au-delà de la limite\.$/, "Disk list missing or beyond the limit."],
    [/^SMART inconnu$/, "SMART unknown"], [/^Liste des disques incomplète\.$/, "Disk list incomplete."],
    [/^Défaut SMART$/, "SMART failure"], [/^Avertissement SMART$/, "SMART warning"],
    [/^Capacité disque inconnue$/, "Disk capacity unknown"], [/^Disque presque plein$/, "Disk almost full"],
    [/^Données sur carte SD$/, "Data on an SD card"],
    [/^(.*) : un SSD est disponible$/, function (m) { return (m[1] === "données" ? "data" : m[1]) + ": an SSD is available"; }],
    [/^Sauvegarde chiffrée$/, "Encrypted backup"],
    [/^non configurée : déposer les clés publiques age du propriétaire dans data\/backup\/recipients\.txt .*$/,
      "not configured: put the owner's age public keys in data/backup/recipients.txt (local copy and remote store in data/backup/backup.conf, docs/exploitation.md)."],
    [/^dernière tentative en échec : (.*) \(journalctl -u (\S+)\)\.$/, function (m) { return "last attempt failed: " + m[1] + " (journalctl -u " + m[2] + ")."; }],
    [/^dernière sauvegarde le (.*) : vérifier systemctl status (\S+)\.$/, function (m) { return "last backup on " + m[1] + ": check systemctl status " + m[2] + "."; }],
    [/^Agent serveur absent$/, "Server agent missing"],
    [/^Aucun relevé : vérifier le service « host » .*$/, "No reading: check the « host » service (docker compose ps host) and HOST_AGENT_TOKEN in .env."],
    [/^Refroidissement$/, "Cooling"],
    [/^température maximale ([\d.]+) °C sur 24 h : .*$/, function (m) { return "highest temperature " + m[1] + " °C over 24 h: add a fan or a heat sink, clear the case (the Pi throttles at 80–85 °C)."; }],
    [/^Alimentation ou bridage$/, "Power supply or throttling"],
    [/^vcgencmd signale une sous-tension ou une limitation : .*$/, "vcgencmd reports under-voltage or throttling: use the official 27 W power supply (Pi 5) and a short cable."],
    [/^Mémoire vive$/, "Memory"],
    [/^swap utilisé jusqu'à ([\d.]+) % : .*$/, function (m) { return "swap used up to " + m[1] + " %: lower PostgreSQL shared_buffers or the number of bases followed in QC/PPP, or move to a Pi with more memory."; }],
    [/^Processeur$/, "Processor"],
    [/^charge à ([\d.]+) % en moyenne, ([\d.]+) % au 95ᵉ centile : .*$/, function (m) { return "load " + m[1] + " % on average, " + m[2] + " % at the 95th percentile: limit real-time PPP to the useful bases (about 3 % of processor per base at 1 Hz) or lower the stream rate."; }],
    [/^Disque$/, "Disk"],
    [/^disque rempli à ([\d.]+) % : réduire RETENTION_DAYS \(actuellement (\d+)\), .*$/, function (m) { return "disk " + m[1] + " % full: lower RETENTION_DAYS (now " + m[2] + "), run the Docker clean-up, purge the RTCM recordings in data/records."; }],
    [/^Base de données$/, "Database"],
    [/^([\d.]+) Go : la rétention de (\d+) jours .*$/, function (m) { return m[1] + " GB: the " + m[2] + "-day retention weighs mostly on stream_qc (rover GGA tracks are erased after ROVER_TRACK_HOURS hours); RETENTION_DAYS=14 halves the space."; }],
    [/^Marge mémoire$/, "Memory headroom"],
    [/^mémoire utilisée à ([\d.]+) % en moyenne : .*$/, function (m) { return "memory " + m[1] + " % used on average: PostgreSQL can be given shared_buffers=512MB (docker-compose.yml) to speed up history queries."; }],
    [/^Conteneur instable$/, "Unstable container"],
    [/^(.*) redémarré (\d+) fois : consulter docker compose logs (.*)\.?$/, function (m) { return m[1] + " restarted " + m[2] + " times: see docker compose logs " + m[3].replace(/\.$/, "") + "."; }],
    [/^Mises à jour système$/, "System updates"],
    [/^(\d+) paquets? à mettre à jour : .*$/, function (m) { return m[1] + (m[1] === "1" ? " package" : " packages") + " to update: « Update the system » button (apt-get upgrade by the host)."; }],
    [/^Redémarrage requis$/, "Restart required"],
    [/^Un noyau ou une bibliothèque système mis à jour attend un redémarrage .*$/, "An updated kernel or system library is waiting for a restart (to do outside the hours of use)."],
    [/^Mise à jour du hub$/, "Hub update"],
    [/^(\d+) commits? en retard sur la branche (.*) : bouton « Mettre à jour le hub » \(deploy\/update\.sh\)\.$/, function (m) { return m[1] + (m[1] === "1" ? " commit" : " commits") + " behind on branch " + m[2] + ": « Update the hub » button (deploy/update.sh)."; }],
    [/^Rien à signaler$/, "Nothing to report"],
    [/^Aucun dépassement détecté dans les mesures disponibles .*$/, "No limit exceeded in the available measurements; missing data are not validated."],
    [/^(.*) : ([\d.]+) %$/, function (m) { return m[1] + ": " + m[2] + " %"; }]
  ];
  function traduire(t, lg) {
    if (lg !== "en" || typeof t !== "string") { return t; }
    for (var i = 0; i < EN.length; i++) {
      var m = EN[i][0].exec(t);
      if (m) { return typeof EN[i][1] === "function" ? EN[i][1](m) : EN[i][1]; }
    }
    return t;
  }

  function suggestions(d, lg, x) {
    var esc = Vigie.esc, l = (d.host && d.host.suggestions) || [];
    var corps = l.length ? l.map(function (s) { return S.suggestion(s.level, esc(traduire(s.title, lg)), esc(traduire(s.detail, lg))); }).join("")
      : S.suggestion("good", x.rienASignaler, x.rienDetail);
    return '<section class="p c5">' + S.tete("ok", x.suggestions) + corps +
      (admin(d) ? S.rangee(S.bouton(x.nettoyer, { act: "prune" })) : "") + "</section>";
  }

  function systeme(d, lg, x) {
    var esc = Vigie.esc, inv = (d.host && d.host.state && d.host.state.inventory) || {};
    var machine = inv.model ? esc(inv.model) + (typeof inv.cpus === "number" ? " · " + x.coeurs(inv.cpus) : "") : "—";
    return '<section class="p c7">' + S.tete("puce", x.systeme) + S.cle(x.machine, machine) + S.cle(x.sys, inv.os ? esc(inv.os) : "—") +
      S.cle(x.hub, inv.hub_version ? x.version(esc(inv.hub_version)) : "—") + casterVersion(d, x) + horloge(d, x, lg) + "</section>";
  }

  // Version du caster : étiquette OCI de son image, relevée par l'agent de la machine (hub C) ;
  // sinon « inconnue » et la raison, avec le nom de l'image.
  function casterVersion(d, x) {
    var esc = Vigie.esc, l = (d.host && d.host.last && d.host.last.data && d.host.last.data.containers) || [];
    var c = l.filter(function (k) { return k && k.service === "caster"; })[0];
    if (!c) { return S.cle(x.caster, x.casterAbsent, "var(--mut)"); }
    if (c.image_version) { return S.cle(x.caster, x.version(esc(c.image_version))); }
    return S.cle(x.caster, x.casterSansVersion + (c.image ? " · " + x.casterImage(esc(c.image)) : ""), "var(--mut)");
  }

  // Heure : état NTP du noyau de la machine, lu par l'agent (adjtimex en lecture seule).
  function horloge(d, x, lg) {
    var k = d.host && d.host.last && d.host.last.data && d.host.last.data.clock;
    if (!k) { return S.cle(x.heure, x.horlogeAncienne, "var(--mut)"); }
    if (k.synchronized === true) { return S.cle(x.heure, x.horlogeOk(typeof k.esterror_ms === "number" ? S.nb(k.esterror_ms, lg, 2) : null)); }
    if (k.synchronized === false) { return S.cle(x.heure, x.horlogeNon, "var(--warnt)"); }
    return S.cle(x.heure, x.horlogeLue[k.reason] || x.horlogeLue.adjtimex_failed, "var(--mut)");
  }

  function titre(d, lg, x) {
    var esc = Vigie.esc, n = d.nom || {}, b = d.marque || {};
    var nom = S.brouillon("f752826", n.name || ""), reseau = S.brouillon("sy-reseau", b.tagline || "");
    var champs = S.champ("f752826", x.titreChamp, nom, { aide: esc(x.titreAide(n["default"] || "", b.tagline || "")), etat: S.modifie("f752826", n.name || ""), attrs: admin(d) ? "" : " disabled" });
    if (d.marque) {
      champs += S.champ("sy-reseau", x.reseauChamp, reseau, { aide: esc(x.reseauAide(b["default"] || "")), etat: S.modifie("sy-reseau", b.tagline || ""), attrs: admin(d) ? "" : " disabled" });
    }
    return '<section class="p c5">' + S.tete("maison", x.titreAffiche, x.reglable) + '<div class="fg">' + champs + "</div>" +
      (admin(d) ? S.rangee(S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "titre" })) : "") +
      S.annonce("titre") + "</section>";
  }

  // ---- pages publiques (propre au hub C) : interrupteurs puis exploitant
  // Interrupteur (rangée .reg de systeme-donnees.html) : rôle « switch », aria-checked et
  // tabindex pour un administrateur, rôle « img » sinon (quatrième amendement du protocole).
  function interrupteur(o, x, lg, ok) {
    var on = o.value === 1, t = lg === "en" ? o.title_en : o.title_fr;
    return '<span role="' + (ok ? "switch" : "img") + '" data-cle="' + Vigie.esc(o.key) + '"' + (ok ? ' tabindex="0" aria-checked="' + on + '"' : "") +
      ' aria-label="' + Vigie.esc(t) + x.deuxPoints + (on ? x.allumee : x.eteinte) +
      '" style="position:relative;display:inline-block;width:38px;height:22px;border-radius:11px;flex:none;background:var(--' + (on ? "ok" : "line") + ')' +
      '"><span style="position:absolute;top:3px;left:' + (on ? 19 : 3) + "px;width:16px;height:16px;border-radius:50%;background:var(--" + (on ? "bg" : "mut") + ')"></span></span>';
  }
  function publiques(d, lg, x) {
    var esc = Vigie.esc, p = d.publiques, e = d.exploitant || {};
    if (!p || !Array.isArray(p.settings)) { return ""; }
    var ok = admin(d);
    var rangs = p.settings.filter(function (o) { return o.switch; }).map(function (o) {
      var t = lg === "en" ? o.title_en : o.title_fr, r = lg === "en" ? o.reason_en : o.reason_fr;
      return '<div class="reg">' + interrupteur(o, x, lg, ok) + '<div style="flex:1 1 auto;min-width:0"><div class="rgt">' + esc(t) + '</div><div class="rgx">' + esc(r) +
        "</div></div></div>";
    }).join("");
    var def = lg === "en" ? e.default_en || "" : e.default_fr || "";
    var champ = S.champ("pp-exploitant", x.exploitantChamp, S.brouillon("pp-exploitant", e.name || ""),
      { aide: esc(x.exploitantAide(def)), etat: S.modifie("pp-exploitant", e.name || ""), attrs: ok && d.exploitant ? "" : " disabled" });
    return '<section class="p c12">' + S.tete("oeil", x.publiques, x.publiquesMeta) +
      '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.publiquesAide + "</p>" +
      '<div id="pp-pages">' + rangs + "</div>" + S.annonce("publiques") +
      (d.exploitant ? '<div class="fg" style="margin-top:12px;max-width:640px">' + champ + "</div>" +
        (ok ? S.rangee(S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "exploitant" })) : "") + S.annonce("exploitant") : "") + "</section>";
  }

  // ---- parties ajoutées (onglet « Serveur »)
  function tableau(entetes, lignes, min) {
    return '<div class="tbl"><table style="min-width:' + min + 'px"><thead><tr>' + entetes.map(function (h) { return "<th>" + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  function demandes(d, lg, x) {
    var esc = Vigie.esc, st = (d.host && d.host.state) || {}, up = st.updates, la = st.last_action;
    if (!up && !st.request && !la) { return ""; }
    up = up || {};
    // Hub C : recherche et installation d'une version publiée (Système › Mises à jour).
    var nomAct = function (a) { return a === "hub-check" ? x.recherche : /^hub-update@v/.test(a || "") ? x.versionHub(a.slice(12)) : (x.actions[a] || [a])[0]; };
    var c = S.cle(x.paquets, typeof up.apt_count === "number" ? (up.apt_count ? x.aMettre(up.apt_count) : x.aJour) : x.inconnue, typeof up.apt_count === "number" && up.apt_count ? "var(--warnt)" : null);
    if (up.reboot_required) { c += S.cle(x.redemRequis, x.requis, "var(--warnt)"); }
    // Dépôt illisible (révision vide) ou dépôt distant injoignable (retard absent) : dit tel quel, jamais « à jour ».
    if (up.hub_rev) { c += S.cle(x.hubRev, esc(up.hub_rev) + (up.hub_branch ? " (" + esc(up.hub_branch) + ")" : "") + " · " + (typeof up.hub_behind !== "number" ? x.nonVerif : up.hub_behind ? x.retard(up.hub_behind) : up.hub_releases ? x.sansRetard : x.aJour)); }
    else if (Object.keys(up).length) { c += S.cle(x.hubRev, x.nonVerif); }
    var inv = st.inventory || {};
    if (inv.docker) { c += S.cle(x.docker, esc(inv.docker)); }
    if (st.request) { c += S.cle(x.attente, esc(x.attenteTxt(nomAct(st.request), st.requested_by || "—", S.quand(st.requested_at, lg))), "var(--warnt)"); }
    if (la) { c += S.cle(x.derniere, esc(nomAct(la.action)) + " · " + S.quand(la.finished_at, lg) + " · " + (la.ok ? x.reussie : x.echec), la.ok ? "var(--okt)" : "var(--errt)"); }
    var b = "";
    if (admin(d)) {
      b = S.bouton(x.actions.upgrade[0], { act: "upgrade" }) + S.bouton(x.actions["hub-update"][0], { act: "hub-update" }) +
        (st.request ? S.bouton(x.annulerDemande, { act: "annuler-demande" }) : "");
    }
    if (la && la.output) { b += S.bouton(x.sortie, { act: "sortie" }); }
    return '<section class="p c6">' + S.tete("telecharger", x.demandes, up.at ? x.releve(S.quand(up.at, lg)) : "") + c + (b ? S.rangee(b) : "") +
      S.annonce("demande") + "</section>";
  }
  function machine(d, lg, x) {
    var esc = Vigie.esc, h = d.host || {}, l = h.last, data = (l && l.data) || {}, inv = (h.state && h.state.inventory) || {};
    var cs = data.containers || [], ifs = data.ifaces || [], disks = data.disks || [];
    if (!cs.length && !ifs.length) { return ""; }
    var o = function (v) { return S.octets(v, lg); };
    var c = S.cle(x.hote, inv.hostname ? esc(inv.hostname) : "—") + S.cle(x.noyau, inv.kernel ? esc(inv.kernel) + (inv.arch ? ", " + esc(inv.arch) : "") : "—") +
      S.cle(x.charge1, typeof l.load_1 === "number" ? S.nb(l.load_1, lg, 2) : "—") + S.cle(x.swap, typeof l.swap_used_pct === "number" ? S.nb(Math.round(l.swap_used_pct), lg) + " %" : "—") +
      S.cle(x.reseau, x.recuEnvoye(o(l.net_rx_bps), o(l.net_tx_bps)));
    if (cs.length) {
      c += '<div style="margin-top:14px">' + tableau([x.service, x.etat, x.proc, x.memoire, x.redemarrages, x.depuis], cs.map(function (k) {
        var marche = k.state === "running", sante = k.health && k.health !== "healthy";
        return '<tr><td><div style="display:flex;flex-direction:column;gap:2px"><span style="color:var(--ink);font-weight:500">' + esc(k.service || k.name) + '</span><span style="font-size:12.5px;color:var(--mut)">' + esc(k.image || "") + "</span></div></td><td>" +
          S.etat(marche ? (sante ? "warn" : "ok") : "err", esc(marche ? (sante ? k.health : x.enMarche) : k.state)) + '</td><td class="m">' + (typeof k.cpu_pct === "number" ? S.nb(k.cpu_pct, lg, 1) + " %" : "—") +
          '</td><td class="m">' + o(k.mem_bytes) + '</td><td class="m">' + S.nb(k.restarts || 0, lg) + '</td><td class="m">' + (k.started_at ? S.quand(k.started_at, lg) : "—") + "</td></tr>";
      }), 640) + "</div>";
    }
    if (ifs.length) {
      c += '<div style="margin-top:14px">' + tableau([x.iface, x.etat, x.recu, x.envoye, x.erreurs], ifs.map(function (i) {
        return '<tr><td class="m">' + esc(i.name) + "</td><td>" + S.etat(i.state === "up" ? "ok" : "mut", esc(i.state || "?")) + '</td><td class="m">' + o(i.rx_bytes) + '</td><td class="m">' + o(i.tx_bytes) +
          '</td><td class="m">' + S.nb((i.rx_errors || 0) + (i.tx_errors || 0) + (i.rx_dropped || 0), lg) + "</td></tr>";
      }), 480) + "</div>";
    }
    disks.forEach(function (k) { c += S.cle(x.disques + " " + esc(k.mount), x.libre(o(k.free_bytes), o(k.total_bytes)) + " · " + esc(k.device || "") + " " + esc(k.fs || "")); });
    var sto = data.storage;
    if (sto && sto.available) {
      (sto.disks || []).forEach(function (k) { c += S.cle(esc(k.device), esc(k.kind || "") + " · " + o(k.size_bytes) + " · " + x.smart + " " + (x.smartL[k.smart] || x.smartL.unknown), k.smart === "failed" ? "var(--errt)" : k.smart === "warning" ? "var(--warnt)" : null); });
      (sto.placements || []).filter(function (p) { return p.sd_with_ssd_available; }).forEach(function (p) { c += S.message("warn", esc(x.sdSsd(p.data))); });
    }
    var db = h.db || {};
    c += S.cle(x.base, o(db.size_bytes) + " · " + x.retention(h.retention_days));
    (db.tables || []).slice(0, 8).forEach(function (t) { c += S.cle(esc(t.table), o(t.bytes) + (Number(t.rows) >= 0 ? " · " + S.nb(Number(t.rows), lg) + " " + x.lignes : "")); });
    return '<section class="p c6">' + S.tete("puce", x.conteneurs, l && l.at ? (h.stale ? x.perime(S.quand(l.at, lg)) : x.releve(S.quand(l.at, lg))) : "") + c + "</section>";
  }
  function redondance(d, lg, x) {
    var r0 = d.redondance;
    if (!r0) { return ""; }
    var esc = Vigie.esc, r = r0.state === "recent" ? r0.report : null;
    var c = S.cle(x.etat, x.redEtats[r0.state] || x.redEtats.unavailable);
    if (r) {
      var n = function (v, k) { return typeof v === "number" ? S.nb(v, lg, k || 0) : "—"; };
      c += S.cle(x.site, esc(r.node)) + S.cle(x.roleHub, x.roles[r.hub && r.hub.authority_revoked ? "blocked" : r.hub && r.hub.role] || x.roles.blocked) +
        S.cle(x.genHub, n(r.hub && r.hub.generation)) + S.cle(x.retardRep, n(r.hub && r.hub.replication_lag_seconds, 1) + " s") +
        S.cle(x.etatCalcul, x.phases[r.ginan && r.ginan.phase] || x.phases.blocked) + S.cle(x.calculateur, esc((r.ginan && r.ginan.worker) || "—")) + S.cle(x.genCalcul, n(r.ginan && r.ginan.generation));
    }
    return '<section class="p c6">' + S.tete("relancer", x.redondance) + '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.lectureSeule + "</p>" + c +
      (admin(d) ? S.rangee(S.bouton(x.controleLocal, { act: "bascule-locale" })) : "") + S.annonce("redondance") + "</section>";
  }
  function fenetres(d, lg, x) {
    var f = d.fenetres;
    if (!f) { return ""; }
    var esc = Vigie.esc;
    if (f.erreur) {
      return '<section class="p c12">' + S.tete("horloge", x.fenetres) + S.message(f.statut === 403 ? "warn" : "err", esc(f.statut === 403 ? x.fenetresFermees : f.erreur)) + "</section>";
    }
    var c = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.fenetresAide + "</p>";
    if (admin(d)) {
      c += '<div class="fg">' + S.champ("mw-debut", x.debut, S.brouillon("mw-debut", ""), { aide: x.debutAide, attrs: ' type="datetime-local" step="60"', etat: S.modifie("mw-debut", "") }) +
        S.champ("mw-duree", x.duree, S.brouillon("mw-duree", 30), { choix: x.durees, valeurs: true }) +
        S.champ("mw-portee", x.portee, S.brouillon("mw-portee", "deux"), { choix: x.portees, valeurs: true }) +
        S.champ("mw-type", x.type, S.brouillon("mw-type", "routeur_unifi"), { choix: x.types, valeurs: true }) +
        S.champ("mw-motif", x.motif, S.brouillon("mw-motif", ""), { attrs: ' maxlength="200"', etat: S.modifie("mw-motif", "") }) + "</div>" +
        S.rangee(S.bouton(x.declarer, { plein: true, icone: "plus", act: "fenetre" }));
    }
    var lab = function (l, v) { var t = l.filter(function (e) { return String(e[0]) === String(v); })[0]; return esc(t ? t[1].replace(/ \(.*$/, "") : v); };
    var rows = f.windows || [];
    c += rows.length ? '<div style="margin-top:14px">' + tableau([x.debut, x.fin, x.type, x.portee, x.etat, x.motif.replace(/ \(.*$/, ""), x.par, ""], rows.map(function (w) {
      var vivante = w.state === "a_venir" || w.state === "en_cours";
      return '<tr><td class="m">' + S.dateHeure(w.start, lg) + '</td><td class="m">' + S.dateHeure(w.end, lg) + "</td><td>" + lab(x.types, w.kind) + "</td><td>" + lab(x.portees, w.scope) + "</td><td>" +
        S.etat(w.state === "en_cours" ? "warn" : vivante ? "ok" : "mut", x.etatsF[w.state] || esc(w.state)) + '</td><td style="white-space:normal">' + esc(w.reason || "") + "</td><td>" + esc(w.by || "") + "</td><td>" +
        (admin(d) && vivante ? S.bouton(w.state === "a_venir" ? x.annulerFenetre : x.terminer, { act: "fenetre-annuler", donnee: w.id }) : "") + "</td></tr>";
    }), 760) + "</div>" : S.message("ok", x.aucuneFenetre);
    return '<section class="p c12">' + S.tete("horloge", x.fenetres, String(rows.length)) + c + S.annonce("fenetre") + "</section>";
  }
  function bascule(d, lg, x) {
    var b = d.bascule;
    if (!b) { return ""; }
    var esc = Vigie.esc;
    if (b.erreur) { return '<section class="p c12">' + S.tete("reglages", x.bascule) + S.message(b.statut === 403 ? "warn" : "err", esc(b.statut === 403 ? x.basculeFerme : b.erreur)) + "</section>"; }
    var r = b.settings || {}, def = b.defaults || {}, ad = admin(d), dis = ad ? "" : " disabled";
    var c = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.basculeAide + "</p>" + (b.dir_writable ? "" : S.message("warn", x.nonInscriptible));
    var v0 = r.actif ? "oui" : "non";
    c += '<div class="fg">' + S.champ("bc-actif", x.outil, S.brouillon("bc-actif", v0), { choix: x.actifs, valeurs: true, attrs: dis, etat: S.modifie("bc-actif", v0) });
    x.nombres.forEach(function (n) {
      var v = r[n[0]] !== undefined ? r[n[0]] : n[4];
      c += S.champ("bc-" + n[0], n[1], S.brouillon("bc-" + n[0], v), { aide: esc(x.recommande(def[n[0]] !== undefined ? def[n[0]] : n[4])), attrs: ' type="number" inputmode="numeric" step="1" min="' + n[2] + '" max="' + n[3] + '"' + dis, etat: S.modifie("bc-" + n[0], v) });
    });
    var tp = (r.tables_prevues || []).join(", ");
    c += S.champ("bc-tables", x.tablesPrevues, S.brouillon("bc-tables", tp), { aide: esc(x.recommande("_sqlx_migrations")), attrs: ' maxlength="2100"' + dis, etat: S.modifie("bc-tables", tp) }) + "</div>";
    if (ad) { c += S.rangee(S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "bascule" }) + S.bouton(x.remettre, { act: "bascule-reco" })); }
    var rel = b.releves || [];
    c += '<h3 style="margin:18px 0 8px;font-size:15px">' + x.releves + "</h3>" + (rel.length ? tableau([x.releve1, x.prisLe, x.etat], rel.map(function (e) {
      return '<tr><td class="m">' + esc(e.name) + '</td><td class="m">' + S.dateHeure(e.created, lg) + "</td><td>" + S.etat(e.expired ? "warn" : "ok", e.expired ? x.perimeB : x.garde) + "</td></tr>";
    }), 420) : S.message("ok", x.aucunReleveB));
    return '<section class="p c12">' + S.tete("reglages", x.bascule, r.actif ? x.actifs[1][1].split(":")[0] : x.actifs[0][1].replace(/ \(.*$/, "")) + c +
      S.annonce("bascule") + "</section>";
  }
  function securite(d, lg, x) {
    var s = d.securite;
    if (!s || s.erreur) { return ""; }
    var esc = Vigie.esc, rows = s.reports || [];
    var c = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.securiteAide + "</p>" +
      S.cle(x.mode, (x.modes.filter(function (m) { return m[0] === s.mode; })[0] || [0, esc(s.mode)])[1].replace(/ \(.*$/, "") + " · " + (x.modeOrigine[s.origin] || x.modeOrigine.demarrage));
    if (admin(d)) {
      c += '<div class="fg" style="margin-top:12px">' + S.champ("csp-mode", x.mode, S.brouillon("csp-mode", s.mode), { choix: x.modes, valeurs: true, etat: S.modifie("csp-mode", s.mode) }) + "</div>" +
        S.rangee(S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "csp" }));
    }
    c += '<h3 style="margin:18px 0 8px;font-size:15px">' + x.violations + '</h3><p style="margin:0 0 10px;font-size:13px;color:var(--mut)">' + esc(x.violationsAide(s.retention_days)) +
      (s.ignored_since_start ? " " + esc(x.ignores(s.ignored_since_start)) : "") + "</p>";
    c += rows.length ? tableau([x.jour, x.page, x.regle, x.source, x.effet, x.nombre], rows.map(function (r) {
      return '<tr><td class="m">' + esc(r.day) + "</td><td>" + esc(r.page) + '</td><td class="m">' + esc(r.directive) + "</td><td>" + esc(r.source) + "</td><td>" + esc(r.mode) + '</td><td class="m">' + S.nb(r.count, lg) + "</td></tr>";
    }), 640) : S.message("ok", esc(x.aucuneViolation(s.oldest_day || "—")));
    return '<section class="p c12">' + S.tete("oeil", x.securite) + c + S.annonce("csp") + "</section>";
  }

  function contenu(lg, d) {
    var x = T[lg];
    S.debut();
    return S.enTete(x.titre, x.desc, admin(d) ? S.bouton(x.redemarrer, { icone: "relancer", act: "reboot" }) : "") +
      S.annonce("page") +
      '<div class="g">' + tuiles(d, lg, x) + courbe(d, lg, x) + suggestions(d, lg, x) + systeme(d, lg, x) + titre(d, lg, x) + "</div>" +
      // Fonctions ajoutées : partie ajoutée, après les panneaux de base (<!-- vigie:ajouts -->, protocole de comparaison v2).
      S.ajouts(demandes(d, lg, x) + machine(d, lg, x) + redondance(d, lg, x) + fenetres(d, lg, x) + bascule(d, lg, x) + securite(d, lg, x) +
        publiques(d, lg, x));
  }

  function charger(api) {
    var L = function (c) { return S.lire(api, c); };
    return Promise.all([api("/api/v1/me"), L("/api/v1/host?detail=c"), L("/api/v1/host/history?hours=24"), L("/api/v1/branding/name"), L("/api/v1/branding"),
      L("/api/v1/host/redundancy"), S.lireEtat(api, "/api/v1/maintenance/windows"), S.lireEtat(api, "/api/v1/bascule/controle"), L("/api/v1/security/csp"),
      L("/api/v1/public-pages/settings"), L("/api/v1/public-pages/operator")])
      .then(function (r) {
        return { me: r[0], host: r[1], histoire: r[2], nom: r[3], marque: r[4], redondance: r[5], fenetres: r[6], bascule: r[7], securite: r[8],
          publiques: r[9], exploitant: r[10] };
      });
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api;
    S.suivre(main, outils);
    var apres = function (cle, sorte, texte) { S.annoncer(cle, sorte, texte); return outils.rafraichir(); };
    var echec = function (cle) { return function (e) { S.annoncer(cle, "err", e && e.message ? e.message : String(e)); outils.rendre(); }; };
    var actions = {}, sur = function (nom, f) { actions[nom] = f; };
    var demande = function (action, cle) {
      return function (b) {
        var a = x.actions[action];
        S.confirmer(a[2] || a[0] + " ?", a[1], a[3] || a[0], action === "reboot" ? { danger: true } : { plein: true }, function () {
          return api("/api/v1/host/request", { methode: "POST", corps: { action: action } }).then(function (r) {
            apres(cle, "ok", x.demandeFaite(r && r.note ? r.note : a[0]));
          });
        }, b);
      };
    };
    sur("reboot", demande("reboot", "page"));
    sur("prune", demande("prune", "page"));
    sur("upgrade", demande("upgrade", "demande"));
    sur("hub-update", demande("hub-update", "demande"));
    sur("annuler-demande", function (b) {
      b.disabled = true;
      api("/api/v1/host/request", { methode: "DELETE" }).then(function () { apres("demande", "ok", x.demandeAnnulee); }, echec("demande"));
    });
    sur("sortie", function (b) {
      var la = d.host.state.last_action;
      S.dialogue(x.sortieTitre, '<pre style="margin:12px 0 0;max-height:50vh;overflow:auto;font:12.5px ' + S.MONO + ';white-space:pre-wrap;color:var(--ink2)">' + Vigie.esc(la.output) + "</pre>", [[x.fermer, null, null]], b);
    });
    sur("titre", function (b) {
      var nom = main.querySelector("#f752826").value, res = main.querySelector("#sy-reseau");
      b.disabled = true;
      var p = api("/api/v1/branding/name", { methode: "PUT", corps: { name: nom } });
      if (res) { p = p.then(function () { return api("/api/v1/branding", { methode: "PUT", corps: { tagline: res.value } }); }); }
      p.then(function () { S.oublier(["f752826", "sy-reseau"]); apres("titre", "ok", x.enregistre); }, echec("titre"));
    });
    sur("bascule-locale", function (b) {
      b.disabled = true;
      api("/api/v1/host/redundancy/control").then(function (r) {
        b.disabled = false;
        if (!r || !r.available || !r.status) { S.annoncer("redondance", "warn", x.controleIndispo); outils.rendre(); return; }
        var s = r.status, cmd = function (c) {
          return function () {
            var corps = { request_id: crypto.randomUUID(), command: c, expected_generation: s.generation };
            return api("/api/v1/host/redundancy/control", { methode: "POST", corps: corps }).then(function (q) {
              apres("redondance", q && q.outcome === "acknowledged" ? "ok" : "warn", q && q.outcome === "acknowledged" ? x.reponseOk : x.reponseIncertaine);
            }, function () { apres("redondance", "warn", x.reponseIncertaine); });
          };
        };
        S.dialogue(x.controleLocal.replace("…", ""), "<p>" + Vigie.esc((x.roles[s.role] || s.role) + " · " + x.genHub + " " + s.generation) + "</p><p>" + x.controleTxt + "</p><p>" + x.confirmerCmd + "</p>",
          [[x.fermer, null, null], [x.reintegrer, null, cmd("rejoin")], [x.promouvoir, { danger: true }, cmd("promote")]], b);
      }, function (e) {
        b.disabled = false;
        S.annoncer("redondance", "err", e && e.message ? e.message : x.controleMuet);
        outils.rendre();
      });
    });
    sur("fenetre", function (b) {
      var v = function (id) { return main.querySelector("#" + id).value; };
      var corps = { duration_min: Number(v("mw-duree")) || 30, scope: v("mw-portee"), kind: v("mw-type") };
      if (v("mw-debut")) { corps.start = new Date(v("mw-debut")).toISOString().replace(/\.\d{3}Z$/, "Z"); }
      if (v("mw-motif").trim()) { corps.reason = v("mw-motif").trim(); }
      b.disabled = true;
      api("/api/v1/maintenance/windows", { methode: "POST", corps: corps }).then(function () {
        S.oublier(["mw-debut", "mw-duree", "mw-portee", "mw-type", "mw-motif"]); apres("fenetre", "ok", x.fenetreDeclaree);
      }, echec("fenetre"));
    });
    sur("fenetre-annuler", function (b, id) {
      b.disabled = true;
      api("/api/v1/maintenance/windows/" + encodeURIComponent(id) + "/cancel", { methode: "POST" }).then(function () { apres("fenetre", "ok", x.fenetreAnnulee); }, echec("fenetre"));
    });
    sur("bascule-reco", function () {
      x.nombres.forEach(function (n) { var el = main.querySelector("#bc-" + n[0]); el.value = n[4]; el.dispatchEvent(new Event("input")); });
      var t = main.querySelector("#bc-tables"); t.value = "_sqlx_migrations"; t.dispatchEvent(new Event("input"));
      var a = main.querySelector("#bc-actif"); a.value = "non"; a.dispatchEvent(new Event("change"));
    });
    sur("bascule", function (b) {
      var v = function (id) { return main.querySelector("#" + id).value; };
      var corps = { actif: v("bc-actif") === "oui", tables_prevues: v("bc-tables").split(",").map(function (s) { return s.trim(); }).filter(Boolean) };
      for (var i = 0; i < x.nombres.length; i++) {
        var n = x.nombres[i], s = v("bc-" + n[0]), k = Number(s);
        if (!/^\d+$/.test(s) || k < n[2] || k > n[3]) { S.annoncer("bascule", "err", x.entier(n[1], n[2], n[3])); outils.rendre(); return; }
        corps[n[0]] = k;
      }
      b.disabled = true;
      api("/api/v1/bascule/controle", { methode: "PUT", corps: corps }).then(function () {
        S.oublier(["bc-actif", "bc-tables"].concat(x.nombres.map(function (n) { return "bc-" + n[0]; }))); apres("bascule", "ok", x.basculeOk);
      }, echec("bascule"));
    });
    sur("csp", function (b) {
      b.disabled = true;
      api("/api/v1/security/csp", { methode: "PUT", corps: { mode: main.querySelector("#csp-mode").value } }).then(function () { S.oublier(["csp-mode"]); apres("csp", "ok", x.modeOk); }, echec("csp"));
    });
    sur("exploitant", function (b) {
      b.disabled = true;
      api("/api/v1/public-pages/operator", { methode: "PUT", corps: { name: main.querySelector("#pp-exploitant").value } })
        .then(function () { S.oublier(["pp-exploitant"]); apres("exploitant", "ok", x.exploitantOk); }, echec("exploitant"));
    });
    // Interrupteurs des pages publiques : un clic (ou Espace, Entrée) envoie le réglage tout de suite.
    if (admin(d)) {
      main.querySelectorAll('#pp-pages [role="switch"]').forEach(function (el) {
        var basculer = function () {
          if (el.getAttribute("aria-busy") === "true") { return; }
          var on = el.getAttribute("aria-checked") !== "true", corps = {}, cle = el.getAttribute("data-cle");
          var o = (d.publiques.settings || []).filter(function (k) { return k.key === cle; })[0] || {};
          corps[cle] = on;
          focusPub = cle;
          el.setAttribute("aria-busy", "true");
          api("/api/v1/public-pages/settings", { methode: "PUT", corps: corps })
            .then(function () { apres("publiques", "ok", x.pageChangee(lg === "en" ? o.title_en : o.title_fr, on)); }, echec("publiques"));
        };
        el.addEventListener("click", basculer);
        el.addEventListener("keydown", function (ev) { if (ev.key === " " || ev.key === "Enter") { ev.preventDefault(); basculer(); } });
        if (focusPub === el.getAttribute("data-cle")) { el.focus(); focusPub = null; }
      });
    }
    sur("reessayer", function () { outils.rafraichir(); });
    S.relier(main, actions);
  }

  Vigie.page({ onglet: "serveur.html", sous: "serveur.html", titre: { fr: "Serveur", en: "Server" }, charger: charger, intervalle: 30000,
    contenu: contenu, brancher: brancher });
})();
