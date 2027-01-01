// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Alertes › À faire » (docs/hub-c/ia-interne.md) : les alertes ouvertes
// rangées en dossiers, une panne par dossier, dans l'ordre d'urgence. GET /api/v1/ia-interne/a-faire donne
// des codes et des nombres ; les phrases sont ici. « J'ai vu » : POST /api/v1/alerts/{id}/ack (opérateur), pour
// chaque alerte affichée du dossier et aucune autre. Les phrases de la cause sont dans causes.js, partagées avec l'Accueil
// et la fiche d'une base.
//
// La page ne nomme aucune cause et n'annonce jamais que le réseau va bien : elle dit ce qu'elle n'a pas pu voir.
// Titres, premiers gestes et liens sont choisis d'avance, une ligne par sorte d'alerte : elle ne cherche rien.
// Les noms de bases et les messages viennent d'ailleurs : cités entre guillemets, coupés par le hub, échappés ici.
/* global Vigie, VA */
(function () {
  "use strict";
  var MAX_EN_VOL = 4;
  var st = { msg: null, neuf: false };

  // Chapitres et passages du manuel : ancre et nom en français, ancre et nom en anglais.
  var MANUEL = {
    bases: ["bases", "Bases", "bases", "Bases"], muette: ["base-muette", "Base muette", "silent-base", "Silent base"],
    suivi: ["monitoring", "Signal des bases", "monitoring", "Base signal"], position: ["position-absolue", "Position absolue", "absolute-position", "Absolute position"],
    caster: ["caster", "Caster", "caster", "Caster"], moteur: ["moteur", "Calculs GNSS", "engine", "GNSS engine"], vbs: ["vbs", "Station virtuelle", "vbs", "Virtual station"],
    alertes: ["alertes", "Alertes", "alerts", "Alerts"], comptes: ["comptes", "Comptes", "accounts", "Accounts"],
    securite: ["alertes-de-securite", "Alertes de sécurité", "security-alerts", "Security alerts"], station: ["station", "RTKC Station", "station", "RTKC Station"],
    exploitation: ["exploitation", "Exploitation", "operations", "Operations"], donnees: ["conservation-des-donnees", "Conservation des données", "data-retention", "Data retention"]
  };
  // Fiches d'incident (docs/exploitation/incidents, en français), servies par le hub.
  var FICHES = {
    "base-muette": ["une base est muette", "a base is silent"],
    "rovers-sans-correction": ["des rovers ne reçoivent plus de corrections", "rovers no longer receive corrections"],
    "disque-plein": ["disque plein", "disk full"],
    "hub-lent": ["le hub est lent", "the hub is slow"]
  };
  // Pages du hub : nom français, nom anglais. Un propriétaire de bases n'ouvre que la page Alertes et ses bases.
  var PAGES = {
    "alertes.html": ["Alertes", "Alerts"], "serveur.html": ["Serveur", "Server"], "disques.html": ["Disques", "Disks"],
    "sauvegarde.html": ["Sauvegarde et restauration", "Backup and restore"], "caster.html": ["Réglages du caster", "Caster settings"],
    "sessions.html": ["Connexions", "Connections"], "ssr.html": ["Sources SSR", "SSR sources"], "ginan.html": ["Ginan", "Ginan"],
    "positions.html": ["Position des bases", "Base positions"], "transformations.html": ["Transformations", "Transformations"],
    "moteurs.html": ["NEAR", "NEAR"], "vbs.html": ["VBS", "VBS"], "dns-repartition.html": ["DNS dynamique", "Dynamic DNS"],
    "appairages.html": ["Appairages", "Pairings"], "bases-moderation.html": ["Modération des bases", "Base moderation"],
    "banc.html": ["Banc", "Bench"], "agents.html": ["Assistant IA", "AI assistant"], "systeme-donnees.html": ["Données", "Data"]
  };
  var RESERVEES = { "sauvegarde.html": 1 }; // administrateur seulement

  // Chaque sorte d'alerte de src/interne_regles.c : [titre français, titre anglais, manuel, page ou "", fiche ou ""].
  // tools/essai_interne_page.py échoue si une sorte manque, ou si un lien ne mène nulle part.
  var SORTES = {
    "base:silent:*": ["Base muette", "Silent base", "muette", "", "base-muette"],
    "regle:muette:*": ["Base muette depuis plus de 30 minutes", "Base silent for more than 30 minutes", "muette", "", "base-muette"],
    "qc:unreachable:*": ["Base que le contrôle qualité ne lit plus", "Base the quality check can no longer read", "muette", "", "base-muette"],
    "watch:silent:*": ["Base muette depuis plus de 10 minutes", "Base silent for more than 10 minutes", "muette", "", "base-muette"],
    "fleet:hub.silent": ["Plusieurs bases muettes en même temps", "Several bases silent at the same time", "muette", "sessions.html", "rovers-sans-correction"],
    "bases:silence": ["Plusieurs bases muettes en même temps", "Several bases silent at the same time", "muette", "sessions.html", "rovers-sans-correction"],
    "caster:down": ["Le hub ne joint plus le caster", "The hub no longer reaches the caster", "caster", "caster.html", "rovers-sans-correction"],
    "caster:fichier_refuse": ["Fichier refusé par le caster", "File refused by the caster", "caster", "caster.html", ""],
    "qc:latency:*": ["Corrections en retard", "Late corrections", "suivi", "", ""],
    "watch:network:*": ["Liaison irrégulière", "Unsteady link", "suivi", "", ""],
    "base:unstable:*": ["Base instable", "Unstable base", "suivi", "", "base-muette"],
    "fleet:flux.*": ["Même défaut de liaison sur plusieurs bases", "Same link fault on several bases", "suivi", "sessions.html", ""],
    "fleet:flux.latency": ["Corrections en retard sur plusieurs bases", "Late corrections on several bases", "suivi", "sessions.html", ""],
    "qc:crc:*": ["Données reçues abîmées", "Damaged data received", "suivi", "", ""],
    "qc:score:*": ["Note de qualité basse", "Low quality score", "suivi", "", ""],
    "qc:duplicate:*": ["Le même récepteur sous deux noms", "The same receiver under two names", "suivi", "", ""],
    "watch:equipment:*": ["Données du récepteur incomplètes", "Receiver data incomplete", "suivi", "", ""],
    "osnma:*": ["Authentification Galileo en défaut", "Galileo authentication failing", "suivi", "", ""],
    "station:recording:*": ["Enregistrement en pause sur la Station", "Recording paused on the Station", "suivi", "", ""],
    "receiver:update:*": ["Mise à jour du récepteur en échec", "Receiver update failed", "station", "", ""],
    "receiver:update-stalled:*": ["Mise à jour du récepteur sans suite", "Receiver update stalled", "station", "", ""],
    "decipede:pps:*": ["Signal d’une seconde perdu par le récepteur", "One-second signal lost by the receiver", "suivi", "", ""],
    "fleet:materiel.*": ["Même défaut de matériel sur plusieurs bases", "Same equipment fault on several bases", "suivi", "", ""],
    "fleet:materiel.equipment": ["Données du récepteur incomplètes sur plusieurs bases", "Receiver data incomplete on several bases", "suivi", "", ""],
    "fleet:signal.*": ["Même baisse de signal sur plusieurs bases", "Same signal drop on several bases", "suivi", "", ""],
    "fleet:signal.sats": ["Moins de satellites sur plusieurs bases", "Fewer satellites on several bases", "suivi", "", ""],
    "watch:moved:*": ["Position écartée de la référence", "Position away from the reference", "position", "positions.html", ""],
    "watch:declared:*": ["Position changée par la Station", "Position changed by the Station", "position", "positions.html", ""],
    "watch:action:*": ["État changé par la surveillance", "State changed by the surveillance", "position", "bases-moderation.html", ""],
    "ppp:offset:*": ["Position PPP écartée de la référence", "PPP position away from the reference", "position", "positions.html", ""],
    "rtk:motion:*": ["Saut de position mesuré entre deux bases", "Position jump measured between two bases", "position", "positions.html", ""],
    "hybrid:inconsistent:*": ["Calculs RTK et PPP en désaccord", "RTK and PPP disagree", "position", "positions.html", ""],
    "qc:position:*": ["Position annoncée différente de la référence", "Announced position differs from the reference", "position", "positions.html", ""],
    "near:antennes": ["Trop de bases semblent bouger : NEAR n’en retire aucune", "Too many bases seem to move: NEAR removes none", "position", "positions.html", ""],
    "fleet:position": ["Positions écartées ensemble sur plusieurs bases", "Positions shifted together on several bases", "position", "positions.html", ""],
    "decipede:tilt:*": ["Antenne inclinée autrement", "Antenna tilted differently", "position", "", ""],
    "bench:spread:*": ["Positions d’un banc d’essai trop écartées", "Test bench positions too far apart", "bases", "banc.html", ""],
    "adoption:*": ["Nouvelle position pas encore diffusée", "New position not broadcast yet", "position", "positions.html", ""],
    "base:state:*": ["Changement d’état d’une base", "Base state change", "bases", "", ""],
    "network:adopt:*": ["Référence alignée par une personne", "Reference aligned by a person", "position", "", ""],
    "hub:qc_stalled": ["Contrôle qualité sans nouvelles", "Quality check not reporting", "exploitation", "serveur.html", ""],
    "hub:transform_stalled": ["Service des transformations sans nouvelles", "Transformation service not reporting", "exploitation", "transformations.html", ""],
    "hub:poller": ["Tâches de fond arrêtées", "Background tasks stopped", "exploitation", "serveur.html", ""],
    "hub:archives": ["Dossier des archives fermé en écriture", "Archive folder cannot be written", "exploitation", "serveur.html", ""],
    "host:agent": ["La machine du hub ne donne plus de nouvelles", "The hub machine is no longer reporting", "exploitation", "serveur.html", ""],
    "host:disk": ["Disque du hub presque plein", "Hub disk almost full", "exploitation", "serveur.html", "disque-plein"],
    "host:reserve:*": ["Réserve du disque entamée : gros fichiers arrêtés", "Disk reserve reached: large files stopped", "exploitation", "disques.html", "disque-plein"],
    "host:disk_missing:*": ["Disque des enregistrements introuvable", "Recordings disk not found", "exploitation", "disques.html", ""],
    "host:archive_days:*": ["L’enregistrement des bases va s’arrêter, faute de place", "Base recording is about to stop for lack of space", "donnees", "systeme-donnees.html", "disque-plein"],
    "host:mem": ["Mémoire du hub presque pleine", "Hub memory almost full", "exploitation", "serveur.html", "hub-lent"],
    "host:temp": ["Processeur du hub trop chaud", "Hub processor too hot", "alertes", "serveur.html", ""],
    "host:throttled": ["Processeur du hub bridé", "Hub processor throttled", "alertes", "serveur.html", ""],
    "host:container:*": ["Service du hub arrêté ou malade", "Hub service stopped or unhealthy", "exploitation", "serveur.html", ""],
    "host:container:caster": ["Service « caster » arrêté ou malade", "“caster” service stopped or unhealthy", "exploitation", "serveur.html", "rovers-sans-correction"],
    "host:container:qc": ["Service du contrôle qualité arrêté ou malade", "Quality check service stopped or unhealthy", "exploitation", "serveur.html", ""],
    "host:container:transform": ["Service des transformations arrêté ou malade", "Transformation service stopped or unhealthy", "exploitation", "serveur.html", ""],
    "host:container:frontal": ["Service du site public arrêté ou malade", "Public site service stopped or unhealthy", "exploitation", "serveur.html", ""],
    "host:storage:*": ["Alerte sur un disque du hub", "Alert on a hub disk", "exploitation", "disques.html", ""],
    "host:backup:offsite": ["Pas de sauvegarde récente hors de la machine", "No recent backup outside the machine", "exploitation", "sauvegarde.html", ""],
    "frontal:down": ["Le site public ne répond plus", "The public site no longer answers", "exploitation", "serveur.html", ""],
    "frontal:cert:*": ["Certificat public expiré ou bientôt expiré", "Public certificate expired or about to expire", "exploitation", "serveur.html", ""],
    "dns-repartition:*": ["Contrôle du DNS dynamique en échec", "Dynamic DNS check failing", "alertes", "dns-repartition.html", ""],
    "ssr:source:*": ["Source SSR arrêtée ou en retard", "SSR source stopped or late", "moteur", "ssr.html", ""],
    "ssr:failover:*": ["Passage à la source SSR suivante", "Switched to the next SSR source", "moteur", "ssr.html", ""],
    "ssr:publish": ["Corrections SSR combinées non diffusées", "Combined SSR corrections not broadcast", "moteur", "ssr.html", ""],
    "ssr:crs:*": ["La source SSR annonce un autre repère", "The SSR source announces another frame", "moteur", "ssr.html", ""],
    "ginan:silent": ["Ginan ne publie plus", "Ginan no longer publishes", "moteur", "ginan.html", ""],
    "ppp:silent:*": ["Plus de solution PPP", "No more PPP solution", "position", "positions.html", ""],
    "transform:*": ["Position transformée non diffusée", "Transformed position not broadcast", "caster", "transformations.html", ""],
    "service:probe:*": ["Service de corrections qui ne reçoit rien, ou mal", "Correction service receiving nothing, or badly", "caster", "moteurs.html", "rovers-sans-correction"],
    "vbs:probe:silent:*": ["Station virtuelle qui ne reçoit rien", "Virtual station receiving nothing", "vbs", "vbs.html", ""],
    "pairing:*": ["Une Station demande à être reliée", "A Station asks to be linked", "bases", "appairages.html", ""],
    "pairing-auto:*": ["Une Station a été reliée toute seule", "A Station was linked automatically", "bases", "appairages.html", ""],
    "base:register:*": ["Nouvelle base à valider", "New base to validate", "bases", "bases-moderation.html", ""],
    "survey-request:*": ["Nouvelle moyenne de position demandée", "New position average requested", "position", "positions.html", ""],
    "update-offer:*": ["Mise à jour proposée au propriétaire", "Update offered to the owner", "station", "", ""],
    "agent:proposal:*": ["Proposition d’un compte IA extérieur", "Proposal from an outside AI account", "comptes", "agents.html", ""],
    "vpn:outside:*": ["Station connectée hors du VPN demandé", "Station connected outside the required VPN", "bases", "", ""],
    "privacy:rovers": ["Données de rovers gardées trop longtemps", "Rover data kept too long", "donnees", "systeme-donnees.html", ""],
    "securite:connexion:ip:*": ["trop d’essais de mot de passe depuis une adresse", "too many password attempts from one address", "securite", "alertes.html", ""],
    "securite:connexion:compte:*": ["trop d’essais de mot de passe sur un compte", "too many password attempts on one account", "securite", "alertes.html", ""],
    "securite:leurre:*": ["compte piège essayé", "decoy account tried", "securite", "alertes.html", ""],
    "securite:pare-feu:*": ["port piège touché ou ports essayés en série", "decoy port touched or port scan", "securite", "alertes.html", ""],
    "securite:admin-nouvelle-adresse:*": ["administrateur connecté depuis une adresse nouvelle", "administrator signed in from a new address", "securite", "alertes.html", ""],
    "securite:admin:*": ["compte administrateur créé ou modifié", "administrator account created or changed", "securite", "alertes.html", ""],
    "securite:version-station:*": ["version du programme des Stations publiée", "Station program version published", "securite", "alertes.html", ""],
    "securite:pair-wireguard:*": ["accès VPN créé", "VPN access created", "securite", "alertes.html", ""],
    "securite:reinitialisation:*": ["mot de passe refait par courriel", "password reset by email", "securite", "alertes.html", ""],
    "securite:reinitialisation-locale:*": ["mot de passe refait depuis la machine du hub", "password reset from the hub machine", "securite", "alertes.html", ""],
    "securite:demarrage:courriel-*": ["réglage dangereux vu au démarrage", "unsafe setting seen at startup", "securite", "alertes.html", ""],
    "securite:demarrage:*": ["réglage dangereux vu au démarrage", "unsafe setting seen at startup", "securite", "alertes.html", ""],
    "securite:?": ["autre alerte de sécurité", "other security alert", "securite", "alertes.html", ""],
    "?": ["Alerte que cette page ne connaît pas", "Alert this page does not know", "alertes", "alertes.html", ""]
  };

  // Le premier geste, pris dans les fiches d'incident, le manuel et la page Serveur : [français, anglais]. Dans
  // l'ordre : ce qui a réuni le dossier, sa sorte d'alerte, sa famille (src/interne_regles.c).
  var GESTES = {
    demarrage: ["attendez dix minutes après le démarrage, puis actualisez cette page.", "wait ten minutes after the start, then refresh this page."],
    muette: ["vérifiez que la Station est sous tension et qu’elle a internet, ou demandez-le à son propriétaire. Ne recréez pas la base : elle revient avec ses réglages.",
      "check that the Station has power and internet, or ask its owner. Do not create the base again: it comes back with its settings."],
    caster: ["regardez sur la page Serveur si le service « caster » tourne. S’il est arrêté, sur la machine du hub : docker compose up -d caster. Ne redémarrez rien d’autre.",
      "check on the Server page whether the “caster” service is running. If it is stopped, on the hub machine: docker compose up -d caster. Do not restart anything else."],
    flux: ["regardez les coupures et le retard sur la page de chaque base touchée. Si cela dure, faites vérifier la connexion internet de la Station.",
      "look at the drops and the delay on the page of each base affected. If it lasts, have the Station’s internet connection checked."],
    materiel: ["regardez les satellites et le signal sur la page de chaque base touchée. Si cela dure, faites vérifier l’antenne, son câble et le récepteur.",
      "look at the satellites and the signal on the page of each base affected. If it lasts, have the antenna, its cable and the receiver checked."],
    "station:recording:*": ["la diffusion continue. Lisez la cause sur la page de la base, puis faites vérifier le disque de la Station par son propriétaire.",
      "broadcasting continues. Read the cause on the base page, then have the owner check the Station’s disk."],
    "receiver:update:*": ["ne coupez pas la Station. Lisez le message, puis voyez avec son propriétaire avant de recommencer.",
      "do not switch the Station off. Read the message, then check with its owner before trying again."],
    "receiver:update-stalled:*": ["ne coupez pas la Station. Lisez le message, puis voyez avec son propriétaire avant de recommencer.",
      "do not switch the Station off. Read the message, then check with its owner before trying again."],
    position: ["demandez si l’antenne a été touchée ou déplacée, avant de changer la position de référence.",
      "ask whether the antenna was touched or moved, before changing the reference position."],
    "near:antennes": ["regardez sur la page Position des bases lesquelles s’écartent ensemble.", "look on the Base positions page at which ones shift together."],
    "bench:spread:*": ["regardez sur la page Banc quelle base s’écarte des autres.", "look on the Bench page at which base differs from the others."],
    "adoption:*": ["lisez le message : il dit ce qui empêche la nouvelle position d’être diffusée.", "read the message: it says what keeps the new position from being broadcast."],
    serveur: ["ouvrez la page Serveur : elle dit quoi faire pour chaque service arrêté et chaque mesure trop haute.",
      "open the Server page: it says what to do for each stopped service and each reading that is too high."],
    "host:disk": ["faites de la place depuis la page Serveur (« Nettoyer… »). N’effacez jamais les fichiers de la base de données.",
      "make room from the Server page (“Clean up…”). Never delete the database files."],
    "host:reserve:*": ["faites de la place sur ce disque : la fiche « disque plein » dit quoi retirer sans risque. N’effacez jamais les fichiers de la base de données.",
      "make room on this disk: the “disk full” sheet says what can safely be removed. Never delete the database files."],
    "host:disk_missing:*": ["rebranchez le disque puis relancez le hub, ou éteignez puis rallumez l’enregistrement pour écrire sur ce disque-ci.",
      "plug the disk back in then restart the hub, or switch recording off and on again to write on this disk."],
    "host:archive_days:*": ["sur la page Données, gardez moins de jours d’enregistrement, ou agrandissez le disque.",
      "on the Data page, keep fewer days of recordings, or enlarge the disk."],
    "host:storage:*": ["ouvrez la page Disques : elle montre l’état de chaque disque. Vérifiez qu’une sauvegarde récente existe hors de cette machine.",
      "open the Disks page: it shows the state of each disk. Check that a recent backup exists outside this machine."],
    "host:backup:offsite": ["faites une copie sur un autre appareil : si ce disque lâche, le hub et ses sauvegardes partent ensemble.",
      "make a copy on another device: if this disk fails, the hub and its backups go together."],
    "frontal:cert:*": ["lisez la date de fin dans le message, puis renouvelez le certificat du site public.", "read the end date in the message, then renew the public site certificate."],
    "dns-repartition:*": ["lisez le message : il dit si le hub a retiré l’adresse lui-même ou si c’est à vous de le faire.",
      "read the message: it says whether the hub removed the address itself or whether you have to."],
    corrections: ["ouvrez la page liée ci-dessous : elle montre l’état de ce calcul.", "open the page linked below: it shows the state of this computation."],
    demandes: ["décidez sur la page liée ci-dessous : accepter ou refuser.", "decide on the page linked below: accept or refuse."],
    "pairing-auto:*": ["reconnaissez-vous cette Station ? Sinon, « Annuler la validation » sur la page Appairages.", "do you know this Station? If not, cancel the validation on the Pairings page."],
    "update-offer:*": ["c’est au propriétaire de la base d’accepter ou de refuser, sur la page de la base.", "it is up to the base owner to accept or refuse, on the base page."],
    "vpn:outside:*": ["vérifiez le VPN de cette Station : tant qu’elle passe à côté, le hub coupe sa source.", "check this Station’s VPN: as long as it goes around it, the hub drops its source."],
    "privacy:rovers": ["vérifiez les durées de conservation sur la page Données.", "check the retention periods on the Data page."],
    securite: ["lisez ces alertes sur la page Alertes, les critiques d’abord : chacune dit quoi faire.", "read these alerts on the Alerts page, critical ones first: each says what to do."],
    message: ["lisez le message de l’alerte, puis regardez la page de la base.", "read the alert message, then look at the base page."],
    sansPage: ["lisez le message, puis voyez avec les personnes qui gèrent le hub.", "read the message, then check with the people who run the hub."],
    autre: ["lisez le message, puis cherchez cette alerte sur la page Alertes.", "read the message, then look for this alert on the Alerts page."]
  };
  // Mêmes gestes pour d'autres sortes : leur message dit mieux que la famille ce qu'il faut regarder.
  GESTES["fleet:hub.silent"] = GESTES["bases:silence"] = GESTES.groupe = window.VigieCauses.groupe;
  ["qc:duplicate:*", "osnma:*", "decipede:pps:*", "watch:action:*", "base:state:*", "network:adopt:*"].forEach(function (f) { GESTES[f] = GESTES.message; });
  ["caster:fichier_refuse", "hub:poller", "hub:archives"].forEach(function (f) { GESTES[f] = GESTES.autre; });

  // n : un nombre, ou déjà écrit par nb(). En français, zéro se dit au singulier.
  function pl(n, un, plusieurs) { return String(n) === "1" ? un : plusieurs; }
  function plf(n, un, plusieurs) { return String(n) === "0" ? un : pl(n, un, plusieurs); }

  var T = {
    fr: {
      titre: "À faire", intro: "Les alertes ouvertes, rangées : une panne, un dossier. Le plus urgent d’abord.",
      actualiser: "Actualiser",
      quoi: "Cette page suit des règles écrites par nous : ce n’est pas un modèle de langue. Elle peut se tromper, et n’envoie rien à une IA extérieure.",
      plusT: "En savoir plus",
      plus: "Chaque sorte d’alerte a son titre, son premier geste et un lien choisi d’avance vers la fiche ou le chapitre du manuel. Ces règles ont été réglées sur des pannes inventées, pas encore éprouvées sur un vrai réseau. Elle propose une cause quand les mesures suffisent, avec ce qui la montre ; sinon elle dit qu’elle ne peut pas trancher. La même cause est dite sur l’Accueil et sur la page de la base selon vos droits et l’état de la base. La fiche ne la montre pas aux lecteurs ni pour les bases en quarantaine. Elle ne garde rien et ne change rien d’elle-même.",
      aVoir: function (n) { return n + " " + plf(n, "dossier à voir", "dossiers à voir"); }, nouveaux: function (n) { return n + " " + plf(n, "nouveau dossier", "nouveaux dossiers"); },
      dabord: "d’abord : ", groupeCourt: function (n) { return "panne de groupe, " + n + " bases"; },
      vusEnPanne: function (n) { return n + " " + plf(n, "déjà vu, encore en panne", "déjà vus, encore en panne"); }, vusOuverts: function (n) { return n + " " + plf(n, "déjà vu, encore ouvert", "déjà vus, encore ouverts"); },
      ouvertes: function (n) { return n + " " + plf(n, "alerte ouverte", "alertes ouvertes"); }, calcule: function (h) { return "calculé à " + h; },
      aVoirT: "À voir", vusT: "Déjà vus, encore ouverts",
      vuPar: function (q, h) { return q ? "vu par " + q + " " + h : "vu " + h; }, dePlus: function (n) { return n + " " + plf(n, "alerte de plus depuis", "alertes de plus depuis"); },
      a: "à ", hier: "hier à ", demain: "demain à ", le: function (j) { return "le " + j + " à "; }, deuxPoints: " : ",
      rienT: "Rien à signaler parmi ce que j’ai pu voir",
      rienX: "Aucun dossier n’est ouvert. Lisez aussi la liste de ce que je n’ai pas pu voir : une panne peut s’y cacher.",
      rienNouveau: "Aucun nouveau dossier parmi ce que j’ai pu voir",
      rienNouveauX: "Des dossiers déjà vus sont encore ouverts, juste au-dessus.",
      classes: { rovers: "Rovers touchés", risque: "Risque d’arrêt", securite: "Sécurité", demarrage: "À confirmer", autre: "Alerte critique", degrade: "Dégradé", admin: "Sans urgence" },
      classeX: { rovers: "des rovers peuvent être privés de corrections en ce moment", risque: "le hub peut s’arrêter ou perdre des données",
        securite: "quelqu’un essaie peut-être d’entrer dans le hub", demarrage: "le hub vient de démarrer, il n’a pas fini de retrouver les bases",
        autre: "le hub la dit critique", degrade: "une base ou un calcul marche mal", admin: "une décision à prendre, sans urgence" },
      devant: { vu: "Le dossier suivant a déjà été vu.", classe: "Le dossier suivant est moins urgent : ", niveau: "Le dossier suivant est aussi urgent, mais son alerte est moins grave.",
        bases: "Le dossier suivant est aussi urgent, mais touche moins de bases.", age: "Le dossier suivant est aussi urgent, mais plus récent.",
        masque: "Les suivants de la même famille ne sont pas montrés.", dernier: "Aucun dossier après lui." },
      premier: "Pourquoi en premier :", ici: "Pourquoi ici :", geste: "Premier geste :",
      niveaux: { critical: "critique", warning: "avertissement", info: "information" },
      groupe: function (n) { return "Panne de groupe : " + n + " bases muettes ensemble"; },
      groupeX: function (n, t) { return n + " des " + t + " bases suivies sont devenues muettes à moins de 10 minutes d’intervalle. C’est la règle de panne de groupe du hub : au moins 2 bases et 30 % d’entre elles."; },
      casterX: function (n) { return n !== "0" ? n + " " + plf(n, "base est devenue muette", "bases sont devenues muettes") + " depuis. Tant que le hub ne joint pas le caster, il ne sait pas si " + plf(n, "elle émet", "elles émettent") + " encore." : "Tant que le hub ne joint pas le caster, il ne sait pas si les bases émettent encore."; },
      demarrage: function (n) { return n + " " + plf(n, "alerte ouverte", "alertes ouvertes") + " au démarrage du hub"; },
      demarrageX: "Le hub vient de démarrer. Des alertes ouvertes dans les deux premières minutes se referment souvent seules.",
      annonce: "Des Stations l’annoncent. Le hub ne l’a pas mesuré lui-même sur assez de bases pour parler d’une panne commune.",
      securite: function (n) { return n + " " + plf(n, "alerte de sécurité", "alertes de sécurité"); },
      securiteX: "Toutes dans ce seul dossier. Les messages et les adresses sont sur la page Alertes.",
      inconnueX: "Cette page n’a pas de règle pour cette sorte d’alerte : elle la montre telle quelle.",
      proche: "Muette en même temps que d’autres bases (voir plus haut).",
      proches: function (n, d) { return n + " bases sont devenues muettes en " + d + ". Le hub n’appelle pas cela une panne de groupe (moins de 30 % des bases suivies) : chacune garde son dossier."; },
      depuis: "depuis", bases: function (n) { return n + " " + plf(n, "base", "bases"); }, etAutres: function (n) { return "et " + n + " " + plf(n, "autre", "autres"); },
      autres: function (n, f) { return "et " + n + " " + plf(n, "autre dossier", "autres dossiers") + " : " + f; }, autresLien: "Toutes les alertes",
      familles: { muette: "bases muettes", caster: "caster", flux: "liaison des bases", materiel: "récepteurs et antennes", position: "positions",
        serveur: "machine du hub", corrections: "corrections calculées", demandes: "demandes", securite: "sécurité", autre: "alertes inconnues" },
      voirAlertes: function (n, t) { return n !== t ? "Voir les " + n + " premières alertes sur " + t : "Voir " + plf(n, "l’alerte", "les " + n + " alertes"); },
      messagesFr: "Les messages sont écrits par le hub, en français.",
      cle: "Clé : ",
      dejaVue: "déjà vue",
      aussi: "Aussi : ",
      verifierCaster: "Vérifier le service caster",
      fiche: function (t) { return "Fiche d’incident : " + t; }, manuel: function (c) { return "Chapitre du manuel : " + c; }, accueil: "Toutes les bases muettes, sur l’Accueil", pageBase: "Page de la base", page: function (p) { return "Page " + p; },
      vuBouton: function (n) { return "J’ai vu " + (n === 1 ? "cette alerte" : "ces " + n + " alertes"); },
      vuPorte: function (n) { return plf(n, "La seule alerte à voir de ce dossier (liste ci-dessus).", "Les " + n + " alertes à voir de ce dossier (liste ci-dessus)."); },
      vuReste: function (n, t) { return "Les " + n + " premières alertes à voir de ce dossier (liste ci-dessus), sur " + t + "."; },
      vuDit: "« J’ai vu » fait la même chose que « Acquitter » sur la page Alertes : vos collègues verront que vous vous en occupez, et ces alertes quittent le compteur de la cloche. Cela ne répare rien.",
      deuxAVenir: function (n, h) { return "La deuxième personne sera prévenue " + h + " (" + n + " " + plf(n, "alerte", "alertes") + ") : ce bouton l’évite."; },
      deuxRetard: function (n) { return "La deuxième personne devrait être prévenue d’un instant à l’autre (" + n + " " + plf(n, "alerte", "alertes") + ") : ce bouton peut encore l’éviter."; },
      deuxFait: function (n, h) { return "La deuxième personne a déjà été prévenue " + h + " (" + n + " " + plf(n, "alerte", "alertes") + ") : ce bouton n’y change rien."; },
      deuxAucun: function (n) { return plf(n, "Cette alerte n’envoie pas", "Aucune de ces alertes n’envoie") + " de message à la deuxième personne."; }, deuxEteint: "Prévenir une deuxième personne est éteint sur ce hub.",
      reserve: "Un opérateur ou un administrateur peut marquer un dossier comme vu.",
      envoi: function (n, t) { return "Envoi : " + n + " sur " + t; },
      vuFait: function (n) { return n + " " + plf(n, "alerte marquée comme vue.", "alertes marquées comme vues."); },
      aggravee: function (n, total) { return this.incomplet(n, total) + " Une alerte est devenue plus grave. Relisez-la."; },
      muet: function (n, t) { return "Le hub ne répond pas. " + n + " alerte(s) marquée(s) sur " + t + ". Réessayez."; },
      incomplet: function (n, t) { return n + " alerte(s) marquée(s) sur " + t + ". Vérifiez les alertes restantes."; },
      vuPartiel: function (n, t, m) { return n + " " + plf(n, "alerte marquée comme vue", "alertes marquées comme vues") + ", sur " + t + ". Refusé par le hub pour les autres : " + m; },
      pasVuT: "Ce que je n’ai pas pu voir",
      pasVu: {
        alertes_coupees: function (n, t) { return n + " alertes ouvertes sur " + t + " : il y en a trop, elles n’ont pas été lues. Elles sont sur la page Alertes."; },
        reseau: function () { return "Le serveur, le caster et les bases des autres : votre compte ne voit que vos bases."; },
        surveillance_eteinte: function () { return "La surveillance automatique des bases est éteinte : ce qu’elle signale (déplacement, liaison, matériel) manque ici."; },
        surveillance_arretee: function () { return "La surveillance des bases n’a rien écrit depuis plus de 10 minutes : des alertes peuvent manquer, d’autres rester ouvertes à tort."; },
        qualite_arretee: function () { return "Le contrôle qualité est arrêté : retards, trames abîmées et satellites ne sont plus mesurés."; },
        qualite: function (n, t) { return n + " " + plf(n, "base", "bases") + " sur " + t + " sans contrôle qualité : retards, trames abîmées et satellites n’y sont pas mesurés."; },
        position: function (n, t) { return n + " " + plf(n, "base", "bases") + " sur " + t + " sans position mesurée récemment, ni en PPP ni en RTK : un déplacement d’antenne ne se verrait pas."; },
        stations: function (n, t) { return n + " " + plf(n, "base", "bases") + " sur " + t + " sans compte rendu récent de leur Station : ce qui se passe sur place n’est pas connu."; },
        machine: function () { return "La machine du hub ne donne pas de nouvelles : disque, mémoire, température et services ne sont pas surveillés."; },
        sans_alerte: function () { return "Presque tout ce qui n’a ouvert aucune alerte : cette page part des alertes du hub."; },
        panne_totale: function () { return "Un arrêt complet du hub ou de sa base de données : cette page s’arrête avec lui."; }
      },
      revenusT: "Alertes refermées dans les dernières 24 heures", revenusX: "Le hub ne sait pas si quelqu’un est intervenu.", ilYA: function (d) { return "il y a " + d; },
      sansSuiteT: function (n) { return n + " " + plf(n, "alerte ouverte qui ne demande rien", "alertes ouvertes qui ne demandent rien"); },
      sansSuiteX: "Des lignes de journal, ou des alertes que le hub laisse ouvertes alors que c’est réglé.",
      stockage: "Réduire la place des mesures",
      historique: "Les mesures restent détaillées. Pour garder deux jours de détail, ajoutez ces réglages au fichier .env du Hub, puis recréez les services.",
      irrevers: "Les heures plus anciennes seront résumées à la prochaine purge. Le détail supprimé ne pourra pas être reconstitué. La durée totale de conservation ne change pas.",
      sansAlerteT: "Vu sans aucune alerte", sansAlerteX: "Les mesures du hub le montrent, mais il n’ouvre pas d’alerte pour cela.",
      inconnuT: "Donnée inconnue", inconnu: "Les dossiers n’ont pas pu être calculés. Cela ne veut pas dire qu’il n’y a rien à faire.", reessayer: "Réessayer"
    },
    en: {
      titre: "To do", intro: "Open alerts, sorted: one failure, one case. The most urgent first.",
      actualiser: "Refresh",
      quoi: "This page follows rules we wrote ourselves: it is not a language model. It can be wrong, and it sends nothing to an outside AI.",
      plusT: "Learn more",
      plus: "Each kind of alert has its title, its first step and a link chosen in advance to the incident sheet or the manual chapter. These rules were tuned on made-up failures and have not been proven on a real network yet. It suggests a cause when the measurements are enough, with what shows it; otherwise it says that it cannot tell. The Home page and the base page give the same cause when your role and the base status allow it. The base page hides it from viewers and for quarantined bases. It keeps nothing and changes nothing by itself.",
      aVoir: function (n) { return n + " " + pl(n, "case to look at", "cases to look at"); }, nouveaux: function (n) { return n + " " + pl(n, "new case", "new cases"); },
      dabord: "first: ", groupeCourt: function (n) { return "group failure, " + n + " bases"; },
      vusEnPanne: function (n) { return n + " already seen, still failing"; }, vusOuverts: function (n) { return n + " already seen, still open"; },
      ouvertes: function (n) { return n + " " + pl(n, "open alert", "open alerts"); }, calcule: function (h) { return "computed at " + h; },
      aVoirT: "To look at", vusT: "Already seen, still open",
      vuPar: function (q, h) { return q ? "seen by " + q + " " + h : "seen " + h; }, dePlus: function (n) { return n + " more " + pl(n, "alert", "alerts") + " since"; },
      a: "at ", hier: "yesterday at ", demain: "tomorrow at ", le: function (j) { return "on " + j + " at "; }, deuxPoints: ": ",
      rienT: "Nothing to report among what I could see",
      rienX: "No case is open. Also read the list of what I could not see: a failure may be hiding there.",
      rienNouveau: "No new case among what I could see",
      rienNouveauX: "Cases already seen are still open, just above.",
      classes: { rovers: "Rovers affected", risque: "Risk of a stop", securite: "Security", demarrage: "To be confirmed", autre: "Critical alert", degrade: "Degraded", admin: "Not urgent" },
      classeX: { rovers: "rovers may be without corrections right now", risque: "the hub may stop or lose data",
        securite: "someone may be trying to get into the hub", demarrage: "the hub has just started and is still finding its bases",
        autre: "the hub calls it critical", degrade: "a base or a computation is working badly", admin: "a decision to make, not urgent" },
      devant: { vu: "The next case has already been seen.", classe: "The next case is less urgent: ", niveau: "The next case is as urgent, but its alert is less serious.",
        bases: "The next case is as urgent, but affects fewer bases.", age: "The next case is as urgent, but more recent.",
        masque: "The next ones of the same family are not shown.", dernier: "No case after it." },
      premier: "Why first:", ici: "Why here:", geste: "First step:",
      niveaux: { critical: "critical", warning: "warning", info: "information" },
      groupe: function (n) { return "Group failure: " + n + " bases silent together"; },
      groupeX: function (n, t) { return n + " of the " + t + " monitored bases went silent within 10 minutes of each other. This is the hub’s group failure rule: at least 2 bases and 30% of them."; },
      casterX: function (n) { return n !== "0" ? n + " " + pl(n, "base has", "bases have") + " gone silent since. As long as the hub cannot reach the caster, it does not know whether " + pl(n, "it still broadcasts.", "they still broadcast.") : "As long as the hub cannot reach the caster, it does not know whether the bases still broadcast."; },
      demarrage: function (n) { return n + " " + pl(n, "alert opened", "alerts opened") + " when the hub started"; },
      demarrageX: "The hub has just started. Alerts opened in the first two minutes often close by themselves.",
      annonce: "Stations announce it. The hub has not measured it itself on enough bases to call it a common failure.",
      securite: function (n) { return n + " " + pl(n, "security alert", "security alerts"); },
      securiteX: "All in this single case. The messages and addresses are on the Alerts page.",
      inconnueX: "This page has no rule for this kind of alert: it shows it as it is.",
      proche: "Went silent at the same time as other bases (see above).",
      proches: function (n, d) { return n + " bases went silent within " + d + ". The hub does not call this a group failure (less than 30% of the monitored bases): each keeps its own case."; },
      depuis: "for", bases: function (n) { return n + " " + pl(n, "base", "bases"); }, etAutres: function (n) { return "and " + n + " more"; },
      autres: function (n, f) { return "and " + n + " other " + pl(n, "case", "cases") + ": " + f; }, autresLien: "All alerts",
      familles: { muette: "silent bases", caster: "caster", flux: "base links", materiel: "receivers and antennas", position: "positions",
        serveur: "hub machine", corrections: "computed corrections", demandes: "requests", securite: "security", autre: "unknown alerts" },
      voirAlertes: function (n, t) { return n !== t ? "Show the first " + n + " alerts of " + t : "Show " + pl(n, "the alert", "the " + n + " alerts"); },
      messagesFr: "The messages are written by the hub, in French.",
      cle: "Key: ",
      dejaVue: "already seen",
      aussi: "Also: ",
      verifierCaster: "Check the caster service",
      fiche: function (t) { return "Incident sheet (in French): " + t; }, manuel: function (c) { return "Manual chapter: " + c; }, accueil: "All silent bases, on the Home page", pageBase: "Base page", page: function (p) { return p + " page"; },
      vuBouton: function (n) { return "I have seen " + (n === 1 ? "this alert" : "these " + n + " alerts"); },
      vuPorte: function (n) { return pl(n, "The only alert to look at in this case (list above).", "The " + n + " alerts to look at in this case (list above)."); },
      vuReste: function (n, t) { return "The first " + n + " alerts to look at in this case (list above), out of " + t + "."; },
      vuDit: "“I have seen” does the same as “Acknowledge” on the Alerts page: your colleagues will see that you are on it, and these alerts leave the bell counter. It fixes nothing.",
      deuxAVenir: function (n, h) { return "The second person will be warned " + h + " (" + n + " " + pl(n, "alert", "alerts") + "): this button prevents it."; },
      deuxRetard: function (n) { return "The second person should be warned any moment now (" + n + " " + pl(n, "alert", "alerts") + "): this button may still prevent it."; },
      deuxFait: function (n, h) { return "The second person was already warned " + h + " (" + n + " " + pl(n, "alert", "alerts") + "): this button does not change that."; },
      deuxAucun: function (n) { return pl(n, "This alert sends no message", "None of these alerts sends a message") + " to the second person."; }, deuxEteint: "Warning a second person is off on this hub.",
      reserve: "An operator or an administrator can mark a case as seen.",
      envoi: function (n, t) { return "Sending: " + n + " of " + t; },
      vuFait: function (n) { return n + " " + pl(n, "alert marked as seen.", "alerts marked as seen."); },
      aggravee: function (n, total) { return this.incomplet(n, total) + " An alert became more severe. Read it again."; },
      muet: function (n, t) { return "The hub is not responding. " + n + " of " + t + " alerts marked. Try again."; },
      incomplet: function (n, t) { return n + " of " + t + " alerts marked. Check the remaining alerts."; },
      vuPartiel: function (n, t, m) { return n + " of " + t + " alerts marked as seen. Refused by the hub for the others: " + m; },
      pasVuT: "What I could not see",
      pasVu: {
        alertes_coupees: function (n, t) { return n + " open alerts out of " + t + ": there are too many, they were not read. They are on the Alerts page."; },
        reseau: function () { return "The server, the caster and other people’s bases: your account only sees your bases."; },
        surveillance_eteinte: function () { return "The automatic base surveillance is off: what it reports (movement, link, equipment) is missing here."; },
        surveillance_arretee: function () { return "The base surveillance has written nothing for more than 10 minutes: alerts may be missing, others may wrongly stay open."; },
        qualite_arretee: function () { return "The quality check is stopped: delays, damaged frames and satellites are no longer measured."; },
        qualite: function (n, t) { return n + " " + pl(n, "base", "bases") + " of " + t + " without a quality check: delays, damaged frames and satellites are not measured there."; },
        position: function (n, t) { return n + " " + pl(n, "base", "bases") + " of " + t + " with no recently measured position, neither PPP nor RTK: a moved antenna would not show."; },
        stations: function (n, t) { return n + " " + pl(n, "base", "bases") + " of " + t + " with no recent report from their Station: what happens on site is not known."; },
        machine: function () { return "The hub machine is not reporting: disk, memory, temperature and services are not watched."; },
        sans_alerte: function () { return "Almost anything that opened no alert: this page starts from the hub’s alerts."; },
        panne_totale: function () { return "A complete stop of the hub or of its database: this page stops with it."; }
      },
      revenusT: "Alerts closed in the last 24 hours", revenusX: "The hub does not know whether someone stepped in.", ilYA: function (d) { return d + " ago"; },
      sansSuiteT: function (n) { return n + " " + pl(n, "open alert that needs nothing", "open alerts that need nothing"); },
      sansSuiteX: "Log lines, or alerts the hub leaves open although the matter is settled.",
      stockage: "Reduce measurement storage",
      historique: "Measurements stay detailed. To keep two days of detail, add these settings to the Hub’s .env file, then recreate the services.",
      irrevers: "The next cleanup will summarize older hours. Discarded details cannot be recovered. The overall retention period stays the same.",
      sansAlerteT: "Seen without any alert", sansAlerteX: "The hub’s measurements show it, but it opens no alert for this.",
      inconnuT: "Data unknown", inconnu: "The cases could not be computed. This does not mean there is nothing to do.", reessayer: "Try again"
    }
  };
  var NIVEAUX = { critical: ["var(--errt)", "var(--err)", "stop"], warning: ["var(--warnt)", "var(--warn)", "warn"], info: ["var(--mut)", "var(--mut)", "clock"] };
  var STYLE_LIEN = "color:var(--ink);text-decoration:underline;text-underline-offset:3px;display:inline-flex;align-items:center;min-height:44px;padding:4px 0;box-sizing:border-box";

  function rang(lg) { return lg === "en" ? 1 : 0; }
  function nb(n, lg) { return Vigie.nombre(n, lg); } // comme la cloche : 1 342 en français, 1,342 en anglais
  function sorte(forme) { return SORTES[forme] || SORTES["?"]; }
  // Durée courte : « 45 s », « 12 min », « 3 h 05 » (en anglais « 3 h 5 min »), « 26 h », « 4 jours ».
  var INS = "\u00a0"; // espace insécable : une heure ou une durée ne se coupe pas en fin de ligne
  function duree(s, lg) {
    s = Math.max(0, Math.round(Number(s) || 0));
    if (s < 60) { return s + INS + "s"; }
    if (s < 3600) { return Math.floor(s / 60) + INS + "min"; }
    if (s < 172800) {
      var m = Math.floor(s % 3600 / 60);
      return Math.floor(s / 3600) + INS + "h" + (!m ? "" : lg === "en" ? INS + m + INS + "min" : INS + String(m).padStart(2, "0"));
    }
    return Math.floor(s / 86400) + (lg === "en" ? " days" : " jours");
  }
  function heure(d, lg) { return lg === "en" ? VA.hm(d) : d.getHours() + INS + "h" + INS + String(d.getMinutes()).padStart(2, "0"); }
  // Le moment situé `s` secondes après l'heure du hub (avant, si `s` est négatif) : « à 3 h 04 », « hier à 23 h 10 ».
  function moment(d, s, lg, t) {
    var x = new Date(new Date(d.calcule_le).getTime() + s * 1000), n = new Date(d.calcule_le);
    var j = Math.round((new Date(x.getFullYear(), x.getMonth(), x.getDate()) - new Date(n.getFullYear(), n.getMonth(), n.getDate())) / 86400000);
    return (j === 0 ? t.a : j === -1 ? t.hier : j === 1 ? t.demain : t.le(VA.jourCourt(x, lg))) + heure(x, lg);
  }
  function citer(s, lg) { return lg === "en" ? "“" + VA.esc(s) + "”" : "« " + VA.esc(s) + " »"; }
  function nomBase(b, lg) {
    return '<a href="base.html#' + encodeURIComponent(b.nom) + '" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px;font-family:' +
      VA.MONO + '">' + VA.esc(b.nom) + "</a>" + (b.ident && b.ident !== b.nom ? " " + citer(b.ident, lg) : "");
  }
  function listeBases(v, n, lg, t, max) {
    var vues = v.slice(0, max);
    return vues.map(function (b) { return nomBase(b, lg); }).join(", ") + (n > vues.length ? " " + t.etAutres(nb(n - vues.length, lg)) : "");
  }

  // Les titres et ce qui en dépend sont du texte brut, noms de bases compris : VA.esc au moment de les écrire.
  function titreSorte(x, lg) { return sorte(x.sorte === "caster" ? "caster:down" : x.formes.length ? x.formes[0].forme : "?")[rang(lg)]; }
  function titre(x, lg, t) {
    if (x.sorte === "groupe") { return t.groupe(nb(x.n_bases, lg)); }
    if (x.sorte === "demarrage") { return t.demarrage(nb(x.n_alertes, lg)); }
    if (x.sorte === "securite") { return t.securite(nb(x.n_alertes, lg)); }
    return titreSorte(x, lg) + (x.n_bases === 1 && x.sorte !== "caster" ? t.deuxPoints + x.bases[0].nom : "");
  }
  // Pour le bandeau : le premier dossier en quelques mots.
  function titreCourt(x, lg, t) {
    var s = x.sorte === "groupe" ? t.groupeCourt(nb(x.n_bases, lg)) :
      x.sorte === "demarrage" || x.sorte === "securite" || x.sorte === "caster" || x.n_bases !== 1 ? titre(x, lg, t) : titreSorte(x, lg) + " (" + x.bases[0].nom + ")";
    return (/^([A-Z]{2}|Ginan|Galileo|Station)/.test(s) ? s : s.charAt(0).toLowerCase() + s.slice(1)) + ", " + t.niveaux[x.niveau];
  }
  // La classe d'urgence du moteur, plus précise là où une même classe couvre des faits sans rapport.
  function classeDe(x) {
    if (x.classe !== "risque" || x.famille === "serveur") { return x.classe; }
    return x.sorte === "demarrage" ? "demarrage" : x.famille === "securite" ? "securite" : "autre";
  }
  // La page de cette sorte d'alerte, si ce compte peut l'ouvrir.
  function pageDe(s, d) { return s[3] && !(d.proprietaire && s[3] !== "alertes.html") && !(RESERVEES[s[3]] && !d.admin) ? s[3] : ""; }
  // Une cause dit mieux que la famille d'alertes par quoi commencer.
  var GESTE_DE_LA_CAUSE = ["sortie_ntrip", "recepteur_cable", "liaison_instable", "antenne_signal", "horloge"];
  // Déjà dit par la phrase qui explique le dossier.
  var DEJA_DIT = ["groupe", "caster", "hub_demarre", "annonce"];
  function geste(x, d, lg) {
    if (x.cause.cause === "caster_non_joint" && (x.cause.preuves || []).some(function (p) { return p.code === "rebranchement"; })) {
      return VA.esc(window.VigieCauses.geste(x.cause, lg));
    }
    if (d.role === "viewer" || d.role === "owner" && (x.sorte === "groupe" || x.famille === "serveur" ||
        ["horloge", "caster_non_joint", "service_hub", "panne_groupe", "corrections_calculees", "hors_table"].indexOf(x.cause.cause) >= 0)) {
      return VA.esc(window.VigieCauses.geste(x.cause, lg, "", d.role));
    }
    if (GESTE_DE_LA_CAUSE.indexOf(x.cause.cause) >= 0 || x.cause.cause === "hors_table" && window.VigieCauses.geste(x.cause, lg)) { return VA.esc(window.VigieCauses.geste(x.cause, lg, x.n_bases === 1 ? x.bases[0].nom : "", d.role)); }
    var f = x.formes.length ? x.formes[0].forme : "?", g = GESTES[x.sorte] || GESTES[f] || GESTES[x.famille] || GESTES.autre;
    if ((g === GESTES.corrections || g === GESTES.demandes) && !pageDe(sorte(f), d)) { g = GESTES.sansPage; }
    return g[rang(lg)];
  }
  function proches(d, lg, t) { return t.proches(nb(d.proches.n, lg), duree(d.proches.s, lg)); }
  // La cause trouvée par le hub (causes.js), ce qui la montre et ce qui manque : la même que sur l'Accueil et la fiche.
  function cause(c, lg) {
    var l = window.VigieCauses.lignes(c, lg, { sauf: DEJA_DIT });
    return !l.length ? "" : '<div class="af-cause" style="margin:10px 0 0;padding:10px 12px;border-radius:10px;background:var(--p2);font-size:13.5px;line-height:1.55;overflow-wrap:anywhere;color:var(--ink2)">' +
      l.map(function (x, k) { return "<div" + (k ? "" : ' style="color:var(--ink)"') + "><b>" + x[0] + window.VigieCauses.deux(lg) + "</b>" + VA.esc(x[1]) + "</div>"; }).join("") + "</div>";
  }
  // Ce que le dossier réunit, en une phrase : un fait, jamais une cause. Des bases tombées ensemble sans faire une panne
  // de groupe : la phrase entière dans le premier de leurs dossiers (d.proche1), un renvoi dans les autres.
  function explication(x, d, lg, t) {
    var l = [];
    if (x.sorte === "groupe") { l.push(t.groupeX(nb(x.n_bases, lg), nb(d.suivies, lg))); }
    if (x.sorte === "caster") { l.push(t.casterX(nb(x.n_bases, lg))); }
    if (x.sorte === "demarrage") { l.push(t.demarrageX); }
    if (x.sorte === "annonce") { l.push(t.annonce); }
    if (x.sorte === "securite") { l.push(t.securiteX); }
    if (x.sorte === "inconnue") { l.push(t.inconnueX); }
    if (x.proche) { l.push(x === d.proche1 ? proches(d, lg, t) : t.proche); }
    return l.join(" ");
  }

  function lien(href, texte) { return '<a href="' + href + '" style="' + STYLE_LIEN + '">' + texte + "</a>"; }
  // Fiche d'incident, chapitre du manuel, page du hub : ceux de la sorte qui donne le titre, puis une fiche
  // apportée par une autre sorte du dossier. Une fiche que ce hub ne sert pas n'est pas proposée. Une base muette :
  // le tableau « Bases muettes » de l'Accueil, qui les montre toutes.
  function liens(x, d, lg, t) {
    var i = rang(lg), formes = x.formes.map(function (f) { return f.forme; }), l = [];
    if (x.sorte === "groupe") { formes.unshift("fleet:hub.silent"); }
    if (x.sorte === "caster") { formes.unshift("caster:down"); }
    var s = sorte(formes[0] || "?");
    var fiches = formes.map(function (f) { return sorte(f)[4]; }).filter(function (f, k, v) { return f && v.indexOf(f) === k && d.fiches.indexOf(f) >= 0; });
    // Le premier geste se fait sur la page Serveur. Les réglages restent accessibles ensuite.
    if (formes[0] === "caster:down" && !d.proprietaire) { l.push(lien("serveur.html#services", t.verifierCaster)); }
    if (fiches.length) { l.push(lien("/manuel/incidents/" + fiches[0], t.fiche(FICHES[fiches[0]][i]))); }
    l.push(lien("/manuel?lang=" + lg + "#" + MANUEL[s[2]][2 * i], t.manuel(MANUEL[s[2]][2 * i + 1])));
    if (x.famille === "muette" && x.sorte !== "demarrage") { l.push(lien("accueil.html", t.accueil)); }
    if (x.n_bases === 1) { l.push(lien("base.html#" + encodeURIComponent(x.bases[0].nom), t.pageBase)); }
    if (pageDe(s, d)) { l.push(lien(s[3], t.page(PAGES[s[3]][i]))); }
    return '<div class="af-liens" style="display:flex;flex-wrap:wrap;gap:0 20px;font-size:13.5px">' + l.join("") + "</div>";
  }

  function ligneAlerte(a, lg, t) {
    var n = NIVEAUX[a.niveau] || NIVEAUX.info;
    return '<li style="display:flex;gap:10px;align-items:flex-start;padding:9px 0;border-top:1px solid var(--line);font-size:13px;line-height:1.5"><span style="color:' + n[0] +
      ';display:flex;padding-top:2px">' + VA.ico(n[2], 15, n[1], 2) + '</span><span style="flex:1;min-width:0;overflow-wrap:anywhere">' + sorte(a.forme)[rang(lg)] +
      (a.base ? ' <span style="font-family:' + VA.MONO + '">' + VA.esc(a.base) + "</span>" : "") +
      ' <span style="color:var(--mut)">· ' + t.niveaux[a.niveau] + " · " + t.depuis + " " + duree(a.ouverte_s, lg) + (a.vue ? " · " + t.dejaVue : "") + "</span>" +
      (a.cle ? '<span style="display:block;color:var(--ink2)">' + t.cle + citer(a.cle, lg) + "</span>" : "") +
      (a.message ? '<span lang="fr" style="display:block;color:var(--ink2)">' + citer(a.message, "fr") + "</span>" : "") + "</span></li>";
  }

  // « J'ai vu » : sur quoi il porte, et le message à la deuxième personne qu'il évite, ou qui est déjà parti.
  function deuxieme(v, d, lg, t) {
    var l = [], x = v.map(function (a) { return a.deuxieme; }).filter(Boolean);
    var fait = x.filter(function (a) { return a.fait; }), venir = x.filter(function (a) { return !a.fait && a.s > 0; }), retard = x.length - fait.length - venir.length;
    var moindre = function (w) { return Math.min.apply(null, w.map(function (a) { return a.s; })); };
    if (fait.length) { l.push(t.deuxFait(nb(fait.length, lg), moment(d, -moindre(fait), lg, t))); }
    if (retard) { l.push(t.deuxRetard(nb(retard, lg))); }
    if (venir.length) { l.push(t.deuxAVenir(nb(venir.length, lg), moment(d, moindre(venir), lg, t))); }
    if (!x.length && d.escalade && d.escalade.allumee) { l.push(t.deuxAucun(nb(v.length, lg))); }
    return l;
  }
  function vu(x, k, d, lg, t) {
    var v = x.alertes.filter(function (a) { return !a.vue; });
    if (!v.length || !d.peut_acquitter) { return ""; }
    var dit = [v.length < x.n_non_vues ? t.vuReste(nb(v.length, lg), nb(x.n_non_vues, lg)) : t.vuPorte(nb(v.length, lg))].concat(deuxieme(v, d, lg, t));
    var id = "af-vu-" + lg + k;
    return '<div style="display:flex;flex-wrap:wrap;gap:8px 16px;align-items:center;margin-top:12px">' +
      VA.bouton(t.vuBouton(v.length), { icone: "check", attrs: ' data-vu="' + k + '" aria-describedby="' + id + '"' }) +
      '<p id="' + id + '" style="flex:1 1 260px;margin:0;font-size:12.5px;line-height:1.5;color:var(--mut)">' + dit.join(" ") + "</p></div>";
  }
  // Ce que « J'ai vu » fait, sous le premier bouton de la page ; ou qui peut s'en servir.
  function vuRegle(d, t) {
    return '<p class="af-vu-regle" style="margin:10px 0 0;font-size:12.5px;line-height:1.5;color:var(--mut)">' +
      (d.peut_acquitter ? t.vuDit + (d.escalade && !d.escalade.allumee ? " " + t.deuxEteint : "") : t.reserve) + "</p>";
  }

  // Photographie datée par le Hub. Les âges proviennent du même instantané SQL que les alertes.
  function chronologie(x, d, lg) {
    var c = x.continuite, fr = lg === "fr", instant = Date.parse(d.calcule_le), lignes = [], points = [];
    if (!c || !Number.isFinite(instant) || (!x.n_bases && c.sessions < 0)) { return ""; }
    function date(age) { return new Date(instant - age * 1000).toISOString().slice(0, 19).replace("T", " "); }
    function ajouter(age, texte) {
      if (Number.isFinite(age) && age >= 0) { lignes.push({ age: age, texte: texte }); }
    }
    function recente(age) { return age >= 0 && age < c.frais_s; }
    function liensMobiles(b) {
      var ids = (b.mobiles || []).filter(function (id) { return /^[0-9]{1,18}$/.test(id); });
      return ids.map(function (id) { return " " + lien("rovers.html#" + id, "#" + id); }).join("") +
        (ids.length < b.sessions ? " " + lien("rovers.html", fr ? "Voir les autres" : "See other sessions") : "");
    }
    var titre = fr ? "Chronologie et continuité" : "Timeline and continuity";
    var recu = fr ? "Corrections mesurées par le Hub" : "Corrections measured by the Hub";
    var inconnu = fr ? "réception actuelle inconnue" : "current reception unknown";
    function sessions(n) {
      return nb(n, lg) + " " + (fr ? (n > 1 ? "sessions mobiles ouvertes" : "session mobile ouverte") : (n === 1 ? "open rover session" : "open rover sessions"));
    }
    x.alertes.forEach(function (a) {
      ajouter(a.ouverte_s, (a.base ? a.base + " · " : "") + sorte(a.forme)[rang(lg)]);
    });
    c.bases.forEach(function (b) {
      ajouter(b.vue_s, b.nom + (fr ? " · Dernier signe de la source" : " · Source last seen"));
      ajouter(b.mesure_s, b.nom + " · " + (b.recues ? recu : fr ? "Aucune correction mesurée" : "No corrections measured"));
      points.push(VA.esc(b.nom) + " · " + sessions(b.sessions) + liensMobiles(b) +
        (recente(b.mesure_s) ? "" : " · " + inconnu));
    });
    if (c.sessions >= 0) {
      ajouter(c.reseau_s, recu + (fr ? " sur le réseau" : " on the network"));
      points.unshift("Caster · " + sessions(c.sessions) + liensMobiles(c));
    }
    if (x.n_bases > c.bases.length || x.n_alertes > x.alertes.length) {
      points.push(fr ? "Chronologie partielle, seuls les éléments affichés sont datés." : "Partial timeline for displayed items only.");
    }
    if (x.n_bases > 1 && (!x.cause.preuves.length || x.cause.certitude === "possible")) {
      points.push(fr ? "Cause commune non établie." : "No common cause established.");
    }
    var visible = x.alertes.some(function (a) {
      if (a.forme === "caster:down" || a.forme === "hub:poller") {
        return recente(c.reseau_s) && a.ouverte_s > c.reseau_s;
      }
      return a.forme === "qc:unreachable:*" && c.bases.some(function (b) {
        return b.nom === a.base && b.recues && recente(b.mesure_s) && a.ouverte_s > b.mesure_s;
      });
    });
    var avertir = visible ? (fr ? "Perte de visibilité. Des corrections ont été mesurées depuis l’alerte. Vérifiez la sonde." :
      "Visibility lost. Corrections were measured after the alert. Check the probe.") :
      (fr ? "La réception sur les mobiles reste inconnue." : "Reception at rovers remains unknown.");
    lignes.sort(function (a, b) { return b.age - a.age; });
    return '<div class="af-chronologie" style="overflow-wrap:anywhere;margin:10px 0">' +
      (visible ? "<strong>" + avertir + "</strong>" : "") +
      Vigie.volet("<summary>" + titre + " · " + date(0) + " UTC</summary>",
        (visible ? "" : "<p>" + avertir + "</p>") + points.map(function (p) { return "<div>" + p + "</div>"; }).join("") +
        '<ol style="padding-left:22px">' + lignes.map(function (a) {
          return "<li><time>" + date(a.age) + "</time> · " + VA.esc(a.texte) + "</li>";
        }).join("") + "</ol>", "font-size:13.5px") + "</div>";
  }

  function dossier(x, k, d, lg, t, premier) {
    var n = NIVEAUX[x.niveau] || NIVEAUX.info, exp = explication(x, d, lg, t), nom = titreSorte(x, lg);
    var large = x.sorte === "groupe" || x.sorte === "demarrage" || x.sorte === "securite"; // leur titre n'est pas celui d'une sorte
    var faits = x.formes.map(function (f) { return [sorte(f.forme)[rang(lg)], f.n]; }).filter(function (f) { return large || f[0] !== nom; })
      .map(function (f) { return f[0] + (f[1] > 1 ? " (" + nb(f[1], lg) + ")" : ""); }).join(" · ");
    var suivant = d.dossiers[k + 1], c = classeDe(x);
    var devant = t.devant[x.devant] + (x.devant === "classe" && suivant ? t.classeX[classeDe(suivant)] + "." : "");
    var ent = '<div style="display:flex;gap:12px;align-items:flex-start"><span style="color:' + n[0] + ';display:flex;padding-top:3px">' + VA.ico(n[2], 20, n[1], 2) +
      '</span><div style="flex:1;min-width:0"><h3 style="margin:0;font-size:17px;line-height:1.35;overflow-wrap:anywhere">' + VA.esc(titre(x, lg, t)) + "</h3>" +
      '<div style="display:flex;flex-wrap:wrap;gap:6px 10px;align-items:center;margin-top:6px;font-size:13px;color:var(--mut)"><span class="etq">' + t.classes[c] + "</span><span>" +
      t.niveaux[x.niveau] + " · " + t.depuis + " " + duree(x.depuis_s, lg) + (x.n_bases > 1 && x.sorte !== "groupe" ? " · " + t.bases(nb(x.n_bases, lg)) : "") + "</span></div></div></div>";
    var p = function (s, c2) { return '<p style="margin:8px 0 0;font-size:13.5px;line-height:1.55;overflow-wrap:anywhere;color:var(--' + (c2 || "ink2") + ')">' + s + "</p>"; };
    var cle = x.sorte === "inconnue" && x.alertes[0] && x.alertes[0].cle ? x.alertes[0].cle : "";
    var noms = !x.n_bases ? "" : x.n_bases > 1 || x.sorte === "caster" || large ? listeBases(x.bases, x.n_bases, lg, t, 6) :
      x.bases[0].ident && x.bases[0].ident !== x.bases[0].nom ? citer(x.bases[0].ident, lg) : "";
    return '<article id="af-dossier-' + identite(x, lg) + '" class="af-dossier" data-dossier="' + k + '" style="padding:18px 0;border-top:1px solid var(--line)">' + ent +
      (noms ? p(noms, "ink") : "") + (cle ? p(t.cle + citer(cle, lg), "ink") : "") + cause(x.cause, lg) + p("<b>" + t.geste + "</b> " + geste(x, d, lg), "ink") +
      (exp ? p(exp) : "") + (faits ? p((large ? "" : t.aussi) + faits, "mut") : "") +
      p("<b>" + (k === 0 && !x.vu ? t.premier : t.ici) + "</b> " + t.classeX[c] + ". " + devant) + liens(x, d, lg, t) +
      Vigie.volet("<summary>" + t.voirAlertes(nb(x.alertes.length, lg), nb(x.n_alertes, lg)) + "</summary>", '<ul style="list-style:none;margin:0;padding:0">' +
        x.alertes.map(function (a) { return ligneAlerte(a, lg, t); }).join("") + "</ul>" + (lg === "en" && x.sorte !== "securite" ? VA.note(t.messagesFr) : ""), "font-size:13.5px") +
      chronologie(x, d, lg) + vu(x, k, d, lg, t) + (premier ? vuRegle(d, t) : "") + "</article>";
  }
  // Un dossier déjà vu : une ligne toujours visible, le dossier dessous.
  // L'alerte la plus ancienne identifie le dossier même quand son rang change.
  function identite(x, lg) {
    var a = x.alertes.reduce(function (u, v) {
      return v.ouverte_s > u.ouverte_s || (v.ouverte_s === u.ouverte_s && v.id < u.id) ? v : u;
    });
    return lg + "-" + a.id;
  }
  function dejaVu(x, k, d, lg, t) {
    var n = NIVEAUX[x.niveau] || NIVEAUX.info;
    return '<details id="af-vu-' + identite(x, lg) + '" class="af-vu-ligne" data-vu-ligne="' + k + '" style="border-top:1px solid var(--line);padding:6px 0"><summary><span style="font-weight:600;color:var(--ink);overflow-wrap:anywhere">' +
      VA.esc(titre(x, lg, t)) + '</span> <span style="color:var(--mut)">· <span style="color:' + n[0] + '">' + t.niveaux[x.niveau] + "</span> · " + t.depuis + " " + duree(x.depuis_s, lg) + " · " +
      VA.esc(t.vuPar(x.vu_par, moment(d, -x.vu_s, lg, t))) + (x.n_non_vues ? " · " + t.dePlus(nb(x.n_non_vues, lg)) : "") + "</span></summary>" + dossier(x, k, d, lg, t) + "</details>";
  }

  function pasVu(d, lg, t) {
    return VA.carte("question", t.pasVuT, "", '<ul id="af-pas-vu-' + lg + '" style="margin:0;padding:0 0 0 18px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + d.pas_vu.map(function (v) {
      var f = t.pasVu[v.code];
      return f ? '<li style="margin:0 0 8px">' + f(nb(v.n, lg), nb(v.sur, lg)) + "</li>" : "";
    }).join("") + "</ul>", "", ' style="min-width:0"');
  }

  // Le bandeau : combien de dossiers à voir et par lequel commencer. Jamais gris tant qu'une panne déjà vue dure.
  function bandeau(r, lg, t) {
    var x = r.a_voir ? r.dossiers[0] : null, vus = r.dossiers_ouverts - r.a_voir, l = [];
    if (r.a_voir || !vus) { l.push(t.aVoir(nb(r.a_voir, lg))); } else { l.push(t.nouveaux("0")); }
    if (x) { l.push(t.dabord + titreCourt(x, lg, t)); }
    if (!r.a_voir && vus) { l.push(r.vus_en_cours ? t.vusEnPanne(nb(r.vus_en_cours, lg)) : t.vusOuverts(nb(vus, lg))); }
    l.push(t.ouvertes(nb(r.alertes, lg)), t.calcule(heure(new Date(r.calcule_le), lg)));
    return VA.bilan(l.join(" · "), x ? (x.niveau === "critical" ? "err" : "warn") : r.vus_en_cours ? "warn" : "");
  }

  function contenu(lg, d) {
    var t = T[lg], r = d.reponse;
    var h = (st.msg ? VA.message(st.msg[0], st.msg[1]) : "") + VA.entetePage(t.titre, t.intro, VA.bouton(t.actualiser, { icone: "retry", attrs: " data-actualiser" }));
    var quoi = '<aside class="af-quoi" style="font-size:13px;line-height:1.5;color:var(--ink2)">' + t.quoi + ' <details style="display:inline"><summary style="display:inline-block;padding:4px 0">' +
      t.plusT + '</summary><p style="margin:6px 0 0">' + t.plus + "</p></details></aside>";
    if (VA.enErreur(r)) {
      return h + quoi + '<div class="g">' + VA.carte("bell", t.aVoirT, "", VA.etat("inconnu", t.inconnuT, t.inconnu, { href: "a-faire.html", texte: t.reessayer, attrs: " data-reessayer" }), "c12") + "</div>";
    }
    r.role = d.me && d.me.role;
    r.proprietaire = !!d.me && d.me.role === "owner";
    r.admin = !!d.me && d.me.role === "admin";
    r.proche1 = r.proches ? r.dossiers.filter(function (x) { return x.proche; })[0] : null;
    var neufs = [], vus = [];
    r.dossiers.forEach(function (x, k) {
      if (x.vu) { vus.push(dejaVu(x, k, r, lg, t)); } else { neufs.push(dossier(x, k, r, lg, t, !neufs.length)); }
    });
    var autres = r.autres.map(function (a) {
      return '<p style="margin:0;padding:12px 0;border-top:1px solid var(--line);font-size:13.5px;color:var(--ink2)">' + t.autres(nb(a.n, lg), t.familles[a.famille]) + ". " +
        '<a href="alertes.html" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px">' + t.autresLien + "</a></p>";
    }).join("");
    h += quoi + bandeau(r, lg, t);
    var corps = (neufs.length ? neufs.join("") : vus.length ? VA.etat("vide", t.rienNouveau, t.rienNouveauX) : VA.etat("vide", t.rienT, t.rienX)) +
      (r.proches && !r.proche1 ? '<p style="margin:12px 0 0;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + proches(r, lg, t) + "</p>" : "");
    var gauche = '<section class="p" id="af-a-voir-' + lg + '">' + VA.teteCarte("list", t.aVoirT, nb(r.a_voir, lg)) + corps + autres + "</section>";
    if (vus.length) { // en premier quand rien n'est nouveau : une panne déjà vue dure peut-être encore
      var dejaVus = '<section class="p" id="af-vus-' + lg + '">' + VA.teteCarte("check", t.vusT, nb(vus.length, lg)) + vus.join("") + "</section>";
      gauche = neufs.length ? gauche + dejaVus : dejaVus + gauche;
    }
    var ligne = function (x) {
      return '<li style="padding:9px 0;border-top:1px solid var(--line);font-size:13px;line-height:1.5;overflow-wrap:anywhere">' + VA.esc(x.n_bases === 1 && x.formes.length ? titreSorte(x, lg) : titre(x, lg, t)) +
        (x.n_bases ? '<span style="display:block">' + listeBases(x.bases, x.n_bases, lg, t, 3) + "</span>" : "") +
        (window.VigieCauses.nommee(x.cause) ? '<span style="display:block;color:var(--ink2)">' + VA.esc(window.VigieCauses.etiquette(x.cause, lg) + window.VigieCauses.deux(lg) + window.VigieCauses.titre(x.cause, lg)) + "</span>" : "") +
        (x.ferme_s !== undefined ? '<span style="display:block;color:var(--mut)">' + t.ilYA(duree(x.ferme_s, lg)) + "</span>" : "") + "</li>";
    };
    var droite = pasVu(r, lg, t);
    if (r.sans_alerte.length) { // vrai, et aucune alerte ne le dit : avant la liste de ce qui n'a pas été vu
      droite = VA.carte("warn", t.sansAlerteT, "", VA.note(t.sansAlerteX) + r.sans_alerte.map(function (c) { return cause(c, lg); }).join(""), "", ' id="af-sans-alerte-' + lg + '"') + droite;
    }
    if (r.admin && Array.isArray(r.suggest_summary)) {
      var choix = ["QC_DETAIL_DAYS", "SKY_DETAIL_DAYS"].filter(function (cle) { return r.suggest_summary.indexOf(cle) >= 0; });
      if (choix.length) {
        droite += VA.carte("list", t.stockage, "", VA.note(t.historique) +
          choix.map(function (cle) { return "<p><code>" + cle + "=2</code></p>"; }).join("") + VA.note(t.irrevers), "", ' data-conseil-mesures');
      }
    }
    if (r.n_revenus) {
      droite += VA.carte("check", t.revenusT, nb(r.n_revenus, lg), VA.note(t.revenusX) + '<ul style="list-style:none;margin:12px 0 0;padding:0">' + r.revenus.map(ligne).join("") + "</ul>" +
        (r.n_revenus > r.revenus.length ? VA.note(t.etAutres(nb(r.n_revenus - r.revenus.length, lg))) : ""), "");
    }
    if (r.n_rien) {
      droite += '<section class="p"><details><summary>' + t.sansSuiteT(nb(r.n_rien, lg)) + "</summary>" + VA.note(t.sansSuiteX) + '<ul style="list-style:none;margin:12px 0 0;padding:0">' +
        r.rien.map(function (x) {
          return ligne({ sorte: "", formes: [{ forme: x.forme }], bases: x.base ? [{ nom: x.base }] : [], n_bases: x.base ? 1 : 0 });
        }).join("") + "</ul>" + (r.n_rien > r.rien.length ? VA.note(t.etAutres(nb(r.n_rien - r.rien.length, lg))) : "") + "</details></section>";
    }
    var pile = "display:flex;flex-direction:column;gap:20px;min-width:0";
    return h + '<div class="g"><div class="c8" style="' + pile + '">' + gauche + '</div><div class="c4" style="' + pile + '">' + droite + "</div></div>";
  }

  // Marque comme vues les alertes affichées du dossier, quelques-unes à la fois.
  function marquer(bouton, x, outils) {
    var t = T[outils.langue()], reste = x.alertes.filter(function (a) { return !a.vue; });
    var total = reste.length, faites = 0, refus = "", muet = false, aggravee = false, ignores = 0, texte = bouton.lastChild;
    bouton.disabled = true;
    function suivante() {
      if (!reste.length || refus || muet) { return Promise.resolve(); }
      var alerte = reste.shift();
      return outils.api("/api/v1/alerts/" + encodeURIComponent(alerte.id) + "/ack", { methode: "POST", corps: { niveau: alerte.niveau } }).then(function () {
        faites++;
        texte.textContent = t.envoi(faites, total);
        return suivante();
      }, function (e) {
        if (e instanceof Vigie.Muet) { muet = true; return; }
        if (e.statut === 403) { refus = e.message || "HTTP 403"; return; }
        if (e.statut === 409) { aggravee = true; }
        ignores++;
        return suivante();
      });
    }
    var fils = [];
    for (var i = 0; i < MAX_EN_VOL; i++) { fils.push(suivante()); }
    Promise.all(fils).then(function () {
      st.msg = muet ? ["err", t.muet(faites, total)] :
        aggravee && !refus ? ["err", t.aggravee(faites, total)] : ignores && !refus ? ["err", t.incomplet(faites, total)] : refus ? ["err", t.vuPartiel(faites, total, refus)] : ["ok", t.vuFait(faites)];
      st.neuf = true;
      outils.rafraichir();
    });
  }

  Vigie.page({
    onglet: "alertes.html", sous: "a-faire.html", titre: { fr: "À faire", en: "To do" }, intervalle: 60000,
    charger: function (api) {
      return Promise.all([VA.lire(api, "/api/v1/me"), VA.lire(api, "/api/v1/ia-interne/a-faire")]).then(function (r) {
        return { me: VA.enErreur(r[0]) ? null : r[0], reponse: r[1] };
      });
    },
    contenu: contenu,
    brancher: function (main, d, outils) {
      VA.reessayer(main, outils);
      // Le bouton pressé n'existe plus : le résultat reprend la main au clavier. Un refus est amené sous les yeux.
      var m = main.querySelector(".msg"), refuse = st.msg && st.msg[0] === "err";
      if (m && st.neuf) {
        st.neuf = false;
        if (refuse || document.activeElement === document.body) { m.tabIndex = -1; m.focus({ preventScroll: !refuse }); }
      }
      var a = main.querySelector("[data-actualiser]");
      if (a) { a.addEventListener("click", function () { st.msg = null; outils.rafraichir(); }); }
      main.querySelectorAll("button[data-vu]").forEach(function (b) {
        // Le dossier affiché au moment du clic : une alerte arrivée depuis n'est pas dans sa liste.
        b.onclick = function () { marquer(b, d.reponse.dossiers[Number(b.getAttribute("data-vu"))], outils); };
      });
    }
  });
})();
