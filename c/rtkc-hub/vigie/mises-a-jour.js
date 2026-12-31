// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Mises à jour » : données du hub :
//   GET /api/v1/host (version installée du hub, nouveautés relevées par l'agent de la machine, demande
//   en attente), POST/DELETE /api/v1/host/request (mise à jour du hub, faite par la machine),
//   GET /api/v1/updates/fleet (versions confirmées par les Stations), GET /api/v1/updates/releases
//   (versions publiées et signées par le hub, clé de publication), POST /api/v1/updates/rollouts
//   (plan de déploiement par lots), GET /api/v1/host/outage (propre au hub C : coupure mesurée de la
//   dernière mise à jour du hub) ; version disponible et notes : updates.json de la machine ;
//   GET /api/v1/update-offers/summary (propre au hub C, équipe : réponses des propriétaires aux
//   propositions de la dernière version, barre « Refusée par le propriétaire ») ;
//   GET /api/v1/host/release (propre au hub C : version publiée proposée à ce hub, date de la dernière
//   recherche réussie), POST …/search (« Rechercher » : rien n'est installé), PUT (versions candidates).
//   Un seul bouton principal : « Reprendre » après une mise à jour coupée ou ratée (Vigie.maj, lue par la
//   coquille), sinon « Mettre à jour », qui installe exactement la version montrée. Le dernier code de la branche
//   suivie, publié ou non, est dans le volet « Avancé », et bien visible tant qu'aucune version n'est publiée.
//   « Programmes utilisés » : updates.programs de GET /api/v1/host, relevé par la machine (deploy/host/programmes.py)
//   et contrôlé par le hub (src/programmes.c) ; ce qui n'est pas su s'écrit « inconnue ».
// Partie ajoutée, avec ses éléments (onglet « Bases › Mises à jour » d'origine) : tableau des versions
// publiées (binaire et manifeste signé à télécharger, retrait), publication d'une version, changement
// de clé de publication, tableau des plans de déploiement et leur détail (annuler, reprendre).
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var BASE = '<path d="M12 21V11"/><circle cx="12" cy="9" r="2"/><path d="M7.5 13a6 6 0 0 1 0-8M16.500 5a6 6 0 0 1 0 8M4.500 15.500a10 10 0 0 1 0-13M19.500 2.500a10 10 0 0 1 0 13"/><path d="M8 21h8"/>';
  var T = {
    fr: {
      titre: "Mises à jour", desc: "Les versions proposées pour le hub et pour les Stations du réseau. Le hub propose ; chaque propriétaire installe sur sa Station quand il le veut.",
      hub: "Hub", disponibles: function (n) { return n + (n > 1 ? " disponibles" : " disponible"); }, aJourD: "à jour",
      hubV: function (v) { return "Hub " + v; }, versionInc: "version inconnue",
      retard: function (n, br) { return "Installée : révision " + n.rev + (br && br !== "HEAD" ? " (" + br + ")" : "") + ". " + n.behind + " changement(s) à récupérer, appliqués par « Mettre à jour le hub »."; },
      aJourTxt: function (n, br) { return "Installée : révision " + n.rev + (br && br !== "HEAD" ? " (" + br + ")" : "") + ". Aucune nouveauté en attente sur la branche suivie."; },
      sansReleve: "La machine n’a pas relevé les nouveautés du hub : rien à comparer.",
      nonVerif: "non vérifiable", versionNonVerif: "Version non vérifiable : la machine n’a pas pu lire le dépôt du code du hub. On ne sait pas si une nouveauté attend.",
      nonVerifTxt: function (n, br) { return "Installée : révision " + n.rev + (br && br !== "HEAD" ? " (" + br + ")" : "") + ". Nouveautés non vérifiables : la machine n’a pas pu comparer avec le dépôt distant."; },
      coupure: "Coupure", coupureTxt: "durée inconnue : aucune mise à jour du hub mesurée sur ce hub",
      coupureMesuree: function (a, b) { return a === b ? "au plus " + b + " s" : "entre " + a + " et " + b + " s"; },
      coupureDe: function (q) { return "dernière mise à jour du " + q + ", mesurée sur les relevés de la machine (toutes les 30 s)"; },
      coupureAttente: "mesure en cours : la machine n’a pas encore envoyé de relevé après la mise à jour",
      coupureSansReleve: "durée inconnue : pas de relevé de la machine autour de la dernière mise à jour",
      disponible: "Disponible", dispoTxt: function (r, t) { return "révision " + r + (t ? " (étiquette " + t + ")" : ""); },
      dp: " : ", nouveautes: "Nouveautés", etAutres: function (n) { return "et " + n + " autre(s)"; },
      sansNotes: "notes non relevées : agent de la machine plus ancien que cette page",
      paquets: "Paquets du système", aMettre: function (n) { return n + " à mettre à jour"; }, aJour: "à jour", redem: "Redémarrage demandé par le système", requis: "requis",
      attente: "Demande en attente", attenteTxt: function (a, q) { return a + " · " + q + " (faite au prochain passage, 5 min au plus)"; },
      derniere: "Dernière action", avance: "Avancé : code en développement", reprendreMaj: "Reprendre la mise à jour",
      reprendreX: function (e) { return "La dernière mise à jour n’est pas allée au bout" + (e ? " (étape «\u00a0" + e + "\u00a0»)" : "") + ". La reprendre refait la même demande."; },
      vPub: "Version publiée", vPubInst: "Version publiée installée", vPubAucune: "aucune exactement : le code vient de la branche",
      vEtat: { disponible: function (v) { return "Version " + v + " disponible"; }, a_jour: "À jour : aucune version publiée plus récente", non_annoncee: "Une version publiée plus récente existe",
        aucune_publiee: "Aucune version du hub n’est encore publiée", aucune_proposee: "Aucune version à proposer à ce hub", divergente: "Comparaison impossible avec les versions publiées", non_verifiable: "Impossible à vérifier" },
      vCourt: { disponible: "version disponible", a_jour: "à jour", non_annoncee: "version à venir", aucune_publiee: "aucune version publiée", aucune_proposee: "aucune version proposée", divergente: "non comparable", non_verifiable: "non vérifiable" },
      vPlus: { non_annoncee: "Son annonce est étalée sur plusieurs jours et n’est pas encore arrivée à ce hub. « Rechercher » la montre sans attendre son tour, en 5 minutes au plus.",
        aucune_publiee: "Le hub suit le code de sa branche ; la première version publiée s’affichera ici.", aucune_proposee: "Les versions publiées sont suspendues ou candidates.",
        divergente: "Le code installé a des modifications qui ne sont dans aucune version publiée : rien n’est proposé." },
      vRaison: { no_report: "La machine n’a pas encore envoyé de lecture des versions publiées.",
        failed: "La dernière lecture du dépôt du hub a échoué (réseau, dépôt ou liste des versions).",
        stale: "La dernière lecture réussie est trop ancienne.",
        partial: "Une partie de la liste des versions publiées n’a pas pu être lue.",
        history: "La machine n’a pas pu comparer le code installé avec les versions publiées.",
        unfinished: "Une mise à jour du hub n’est pas allée au bout : le code est récupéré, mais il n’est pas en service." },
      vRelancer: { hub: "La relancer avec « Mettre à jour le hub ».", version: "La relancer avec « Mettre à jour ».", lecteur: "Un administrateur du hub doit la relancer." },
      vInconnu: "On ne sait pas si une version attend.", vEncore: "Cette version était proposée à la dernière recherche réussie ; on ne sait pas si elle l’est encore, ni s’il y en a une plus récente.",
      vInacheve: "La dernière mise à jour n’est pas allée au bout : le code est récupéré, mais il n’est pas en service.", codeRecup: "Code récupéré, pas en service",
      vMain: { securite: function (v) { return "Une faille de sécurité est corrigée dans la version " + v + "."; }, "defaut-grave": function (v) { return "Un défaut grave est corrigé dans la version " + v + "."; } },
      vMainAide: "Le code de ce hub a été modifié sur place : elle ne peut pas être installée d’ici, il faut la reprendre à la main sans attendre.",
      vGravite: "Gravité déclarée", vGravites: { normale: "ordinaire", securite: "faille de sécurité corrigée", "defaut-grave": "défaut grave corrigé" },
      vPubliee: "Publiée", vResume: "Résumé", vSansResume: "résumé non fourni", vAvant: "Pas encore annoncée à ce hub : l’annonce est étalée. Elle peut être installée dès maintenant.",
      vSuspendue: "La version installée a été suspendue par ses auteurs : attendre la suivante, ou lire ses notes.",
      vLue: "Dernière recherche réussie", vAucuneLue: "aucune", vCherche: { pending: "Recherche demandée : la machine répond dans les 5 minutes.", failed: "La dernière recherche a échoué.", unanswered: "La machine n’a pas répondu à la dernière recherche demandée.", done: "Recherche faite." },
      rechercher: "Rechercher", rechercheFaite: "Recherche demandée à la machine. Rien ne sera installé.",
      majVersion: "Mettre à jour", majVersionQ: function (v) { return "Installer la version " + v + " du hub ?"; },
      majVersionTxt: function (v) { return "Installe exactement la version " + v + " : copie de la base, récupération du code, reconstruction des images (long sur Raspberry Pi) et redémarrage des services du hub."; },
      rcTitre: "Proposer aussi les versions candidates (rc)", rcOn: "activé", rcOff: "éteint", rcTxt: "Une version candidate sert à essayer avant la version définitive. Un hub déjà installé sur une candidate les reçoit toujours.",
      rcFait: function (on) { return on ? "Versions candidates proposées." : "Versions candidates non proposées."; },
      branche: function (b) { return "Branche " + b; }, brancheN: function (n) { return n === null ? "non vérifiable" : n ? n + (n > 1 ? " changements" : " changement") + " à récupérer, pas forcément " + (n > 1 ? "publiés" : "publié") : "aucun changement à récupérer"; },
      codeInst: "Code installé", brancheAide: function (b) { return "« Mettre à jour le hub » installe le dernier code de la branche " + b + ", y compris ce qui n’est pas encore publié."; }, suivie: "suivie",
      installer: "Mettre à jour le hub", installerTxt: "Installe le dernier code de la branche suivie, y compris ce qui n’est pas encore publié. deploy/update.sh : récupération du code, reconstruction des images (long sur Raspberry Pi) et redémarrage des services du hub. Demande faite par la machine à son prochain passage, journalisée, jamais répétée seule.",
      systeme: "Mettre à jour le système", systemeQ: "Installer les mises à jour du système maintenant ?", systemeOui: "Installer maintenant", systemeTxt: "apt-get upgrade exécuté par la machine (paquets Debian). Les services continuent de tourner ; un redémarrage peut ensuite être demandé.",
      annulerDemande: "Annuler la demande", autres: { reboot: "Redémarrer", prune: "Nettoyer" }, demandeFaite: "Demande transmise à la machine.", remplace: " Elle remplace la demande qui attendait.", demandeAnnulee: "Demande annulée.", compteRendu: "Compte rendu",
      stations: "Stations du réseau", aJourV: function (v) { return "À jour (" + v + ")"; }, autre: function (v) { return "Version " + v; },
      refusee: function (v) { return "Refusée par le propriétaire (" + v + ")"; },
      aucuneStation: "Aucune version connue : les Stations déclarent la leur à la première confirmation.",
      document: "Manifeste officiel du projet (.manifest.json)",
      absent: "La signature officielle du projet manque ou ne correspond pas au programme. La signature du Hub seule ne suffit pas, même avec le tunnel.",
      historique: "Historique uniquement · signature officielle non vérifiée",
      proposer: function (v, n) { return n ? "Préparer le plan pour " + n + (n === 1 ? " Station" : " Stations") : "Proposer " + v; },
      // dialogue du plan
      planT: function (v) { return "Proposer la version " + v; }, planX: "Un canari d’abord, puis une part, puis le reste ; le plan se met en pause seul au-delà du seuil d’échecs. Chaque Station installe dans sa fenêtre.",
      nom: "Nom du plan", nomAide: "facultatif", visees: "Stations visées", vToutes: "toutes les Stations", vListe: "seulement celles de la liste", vReseau: "seulement celles d’un réseau",
      liste: "Liste des Stations", listeAide: "points de montage séparés par des virgules", reseau: "Réseau",
      lot1: "Lot 1 : canari (1 Station)", part: "Lot 2 : part (%)", lot2: "Lot 2 : heure", lot3: "Lot 3 : le reste",
      fenetre: "Fenêtre (min)", fenetreAide: "durée pendant laquelle chaque Station peut s’installer après son heure", alea: "Aléa (min)", aleaAide: "décalage par Station, pour ne pas toutes les arrêter à la même minute",
      echecs: "Échecs tolérés", planifier: "Planifier", planFait: function (n) { return "Plan créé : " + n + " Station(s)."; },
      // versions publiées
      versions: "Versions publiées", cle: function (k) { return "clé " + k; }, cleChangee: function (n) { return " · changée " + n + " fois"; },
      thV: ["Version", "Édition", "Architecture", "Taille", "Publiée", "Plans", "Notes", "Fichiers", ""], binaire: "Binaire", manifeste: "Manifeste signé",
      retirer: function (v) { return "Retirer la version " + v; }, retirerQ: "Retirer cette version publiée ?", retirerX: "Les Stations ne pourront plus la télécharger.", retirerB: "Retirer", retiree: "Version retirée.",
      aucuneVersion: "Aucune version publiée.", publier: "Publier une version…", publierT: "Publier une version pour les Stations",
      publierX: "Déposez le programme et le manifeste officiel de la même version, pour la même architecture. Une version personnalisée s’installe sur place.",
      version: "Version", versionAide: "X.Y.Z, avec un suffixe facultatif", edition: "Édition", arch: "Architecture", notes: "Notes", notesAide: "résumé des changements", fichier: "Binaire",
      publierB: "Publier", publiee: "Version publiée et signée.", choisir: "Choisissez le binaire.", versionBad: "Version attendue : X.Y.Z.",
      changerCle: "Changer de clé…", cleT: "Changer la clé de publication du hub ?",
      cleX: "Une déclaration signée par l’ancienne et la nouvelle clé est enregistrée, et les versions et micrologiciels sont signés de nouveau. Depuis la version 1.0.0-rc.1, une Station qui connaît la clé actuelle vérifie les deux signatures et enregistre la nouvelle clé avant de redémarrer. Pour une version plus ancienne, prévoyez de changer la clé sur place.",
      motif: "Motif", changerB: "Changer de clé", cleFaite: function (r) { return "Clé changée : " + r.releases_resigned + " version(s) et " + r.firmwares_resigned + " micrologiciel(s) signés de nouveau, " + r.bases_notified + " base(s) averties."; },
      // plans
      plans: "Plans de déploiement", thP: ["Plan", "Version", "État", "Stations", "Confirmées", "Échecs", "Créé", ""], aucunPlan: "Aucun plan.",
      voir: function (n) { return "Voir le plan " + n; }, etatsP: { planned: "planifié", running: "en cours", paused: "en pause", done: "terminé", cancelled: "annulé" },
      etatsS: { planned: "planifiée", served: "lue", downloading: "téléchargement", applied: "basculée", confirmed: "confirmée", failed: "échec", rolled_back: "retour arrière", skipped: "reportée", cancelled: "annulée" },
      thD: ["Lot", "Station", "Fenêtre", "État", "Détail", "Durée", "Rapporté"], annulerPlan: "Annuler le plan", annulerQ: "Annuler ce plan ?", annulerX: "Les Stations pas encore mises à jour ne le seront pas.",
      reprendre: "Reprendre", fermer: "Fermer", planAnnule: "Plan annulé.", planRepris: "Plan repris."
    },
    en: {
      titre: "Updates", desc: "Versions offered for the hub and for the network's Stations. The hub offers; each owner installs on their Station when they want.",
      hub: "Hub", disponibles: function (n) { return n + " available"; }, aJourD: "up to date",
      hubV: function (v) { return "Hub " + v; }, versionInc: "unknown version",
      retard: function (n, br) { return "Installed: revision " + n.rev + (br && br !== "HEAD" ? " (" + br + ")" : "") + ". " + n.behind + " change(s) to fetch, applied by “Update the hub”."; },
      aJourTxt: function (n, br) { return "Installed: revision " + n.rev + (br && br !== "HEAD" ? " (" + br + ")" : "") + ". Nothing new on the followed branch."; },
      sansReleve: "The machine has not checked for hub updates: nothing to compare.",
      nonVerif: "cannot be checked", versionNonVerif: "Version cannot be checked: the machine could not read the hub's code repository. Whether an update is waiting is not known.",
      nonVerifTxt: function (n, br) { return "Installed: revision " + n.rev + (br && br !== "HEAD" ? " (" + br + ")" : "") + ". Updates cannot be checked: the machine could not compare with the remote repository."; },
      coupure: "Interruption", coupureTxt: "unknown length: no hub update measured on this hub",
      coupureMesuree: function (a, b) { return a === b ? "at most " + b + " s" : "between " + a + " and " + b + " s"; },
      coupureDe: function (q) { return "last update on " + q + ", measured on the machine's readings (every 30 s)"; },
      coupureAttente: "measuring: the machine has not sent a reading since the update yet",
      coupureSansReleve: "unknown length: no machine reading around the last update",
      disponible: "Available", dispoTxt: function (r, t) { return "revision " + r + (t ? " (tag " + t + ")" : ""); },
      dp: ": ", nouveautes: "What's new", etAutres: function (n) { return "and " + n + " more"; },
      sansNotes: "notes not read: the machine agent is older than this page",
      paquets: "System packages", aMettre: function (n) { return n + " to update"; }, aJour: "up to date", redem: "Restart requested by the system", requis: "required",
      attente: "Pending request", attenteTxt: function (a, q) { return a + " · " + q + " (done at the next run, 5 min at most)"; },
      derniere: "Last action", avance: "Advanced: code in development", reprendreMaj: "Resume the update",
      reprendreX: function (e) { return "The last update did not complete" + (e ? " (step “" + e + "”)" : "") + ". Resuming makes the same request again."; },
      vPub: "Published version", vPubInst: "Published version installed", vPubAucune: "none exactly: the code comes from the branch",
      vEtat: { disponible: function (v) { return "Version " + v + " available"; }, a_jour: "Up to date: no newer published version", non_annoncee: "A newer published version exists",
        aucune_publiee: "No hub version has been published yet", aucune_proposee: "No version to offer to this hub", divergente: "Cannot be compared with the published versions", non_verifiable: "Cannot be checked" },
      vCourt: { disponible: "version available", a_jour: "up to date", non_annoncee: "version coming", aucune_publiee: "no published version", aucune_proposee: "no version offered", divergente: "not comparable", non_verifiable: "cannot be checked" },
      vPlus: { non_annoncee: "Its announcement is spread over several days and has not reached this hub yet. “Search” shows it without waiting for its turn, within 5 minutes.",
        aucune_publiee: "The hub follows the code of its branch; the first published version will show here.", aucune_proposee: "The published versions are suspended or are release candidates.",
        divergente: "The installed code has changes that are in no published version: nothing is offered." },
      vRaison: { no_report: "The machine has not sent a reading of the published versions yet.",
        failed: "The last reading of the hub repository failed (network, repository or version list).",
        stale: "The last successful reading is too old.",
        partial: "Part of the list of published versions could not be read.",
        history: "The machine could not compare the installed code with the published versions.",
        unfinished: "A hub update did not complete: the code was fetched but is not in service." },
      vRelancer: { hub: "Run it again with “Update the hub”.", version: "Run it again with “Update”.", lecteur: "A hub administrator has to run it again." },
      vInconnu: "Whether a version is waiting is not known.", vEncore: "This version was offered at the last successful search; whether it still is, or whether there is a newer one, is not known.",
      vInacheve: "The last update did not complete: the code was fetched but is not in service.", codeRecup: "Code fetched, not in service",
      vMain: { securite: function (v) { return "A security flaw is fixed in version " + v + "."; }, "defaut-grave": function (v) { return "A serious defect is fixed in version " + v + "."; } },
      vMainAide: "The code of this hub was changed locally: that version cannot be installed from here and must be merged by hand without waiting.",
      vGravite: "Declared severity", vGravites: { normale: "ordinary", securite: "security flaw fixed", "defaut-grave": "serious defect fixed" },
      vPubliee: "Published", vResume: "Summary", vSansResume: "no summary given", vAvant: "Not announced to this hub yet: the announcement is spread out. It can be installed now.",
      vSuspendue: "The installed version was suspended by its authors: wait for the next one, or read its notes.",
      vLue: "Last successful search", vAucuneLue: "none", vCherche: { pending: "Search requested: the machine answers within 5 minutes.", failed: "The last search failed.", unanswered: "The machine did not answer the last requested search.", done: "Search done." },
      rechercher: "Search", rechercheFaite: "Search requested from the machine. Nothing will be installed.",
      majVersion: "Update", majVersionQ: function (v) { return "Install hub version " + v + "?"; },
      majVersionTxt: function (v) { return "Installs exactly version " + v + ": database copy, code fetch, image rebuild (slow on a Raspberry Pi) and restart of the hub services."; },
      rcTitre: "Also offer release candidates (rc)", rcOn: "on", rcOff: "off", rcTxt: "A release candidate is for testing before the final version. A hub already installed on a candidate always gets them.",
      rcFait: function (on) { return on ? "Release candidates offered." : "Release candidates not offered."; },
      branche: function (b) { return "Branch " + b; }, brancheN: function (n) { return n === null ? "cannot be checked" : n ? n + (n > 1 ? " changes" : " change") + " to fetch, not necessarily published" : "no change to fetch"; },
      codeInst: "Installed code", brancheAide: function (b) { return "“Update the hub” installs the latest code of branch " + b + ", including what is not published yet."; }, suivie: "followed",
      installer: "Update the hub", installerTxt: "Installs the latest code of the followed branch, including what is not published yet. deploy/update.sh: fetches the code, rebuilds the images (slow on a Raspberry Pi) and restarts the hub services. Done by the machine at its next run, logged, never repeated on its own.",
      systeme: "Update the system", systemeQ: "Install the system updates now?", systemeOui: "Install now", systemeTxt: "apt-get upgrade run by the machine (Debian packages). Services keep running; a restart may then be requested.",
      annulerDemande: "Cancel the request", autres: { reboot: "Restart", prune: "Clean up" }, demandeFaite: "Request sent to the machine.", remplace: " It replaces the pending request.", demandeAnnulee: "Request cancelled.", compteRendu: "Report",
      stations: "Network Stations", aJourV: function (v) { return "Up to date (" + v + ")"; }, autre: function (v) { return "Version " + v; },
      refusee: function (v) { return "Declined by the owner (" + v + ")"; },
      aucuneStation: "No known version: Stations report theirs at their first confirmation.",
      document: "Official project manifest (.manifest.json)",
      absent: "The official signature is missing or does not match the program. The Hub signature alone is insufficient, even over the tunnel.",
      historique: "History only · official signature unverified",
      proposer: function (v, n) { return n ? "Prepare a plan for " + n + (n === 1 ? " Station" : " Stations") : "Offer " + v; },
      planT: function (v) { return "Offer version " + v; }, planX: "A canary first, then a share, then the rest; the plan pauses on its own beyond the failure threshold. Each Station installs within its window.",
      nom: "Plan name", nomAide: "optional", visees: "Target Stations", vToutes: "all Stations", vListe: "only those in the list", vReseau: "only those of a network",
      liste: "Station list", listeAide: "mountpoints separated by commas", reseau: "Network",
      lot1: "Batch 1: canary (1 Station)", part: "Batch 2: share (%)", lot2: "Batch 2: time", lot3: "Batch 3: the rest",
      fenetre: "Window (min)", fenetreAide: "how long each Station may install after its time", alea: "Jitter (min)", aleaAide: "offset per Station, so they do not all stop at the same minute",
      echecs: "Failures allowed", planifier: "Schedule", planFait: function (n) { return "Plan created: " + n + " Station(s)."; },
      versions: "Published versions", cle: function (k) { return "key " + k; }, cleChangee: function (n) { return " · changed " + n + " time(s)"; },
      thV: ["Version", "Edition", "Architecture", "Size", "Published", "Plans", "Notes", "Files", ""], binaire: "Binary", manifeste: "Signed manifest",
      retirer: function (v) { return "Withdraw version " + v; }, retirerQ: "Withdraw this published version?", retirerX: "Stations will no longer be able to download it.", retirerB: "Withdraw", retiree: "Version withdrawn.",
      aucuneVersion: "No published version.", publier: "Publish a version…", publierT: "Publish a version for the Stations",
      publierX: "Upload the program and the official manifest for the same version and architecture. Install custom versions locally.",
      version: "Version", versionAide: "X.Y.Z, with an optional suffix", edition: "Edition", arch: "Architecture", notes: "Notes", notesAide: "summary of the changes", fichier: "Binary",
      publierB: "Publish", publiee: "Version published and signed.", choisir: "Choose the binary.", versionBad: "Expected version: X.Y.Z.",
      changerCle: "Change key…", cleT: "Change the hub’s publishing key?",
      cleX: "A statement signed by the old and the new key is recorded, and versions and firmware are signed again. Since version 1.0.0-rc.1, a Station with the current key checks both signatures and saves the new key before restarting. For earlier versions, plan to change the key on site.",
      motif: "Reason", changerB: "Change key", cleFaite: function (r) { return "Key changed: " + r.releases_resigned + " version(s) and " + r.firmwares_resigned + " firmware(s) signed again, " + r.bases_notified + " base(s) notified."; },
      plans: "Rollout plans", thP: ["Plan", "Version", "State", "Stations", "Confirmed", "Failures", "Created", ""], aucunPlan: "No plan.",
      voir: function (n) { return "Show plan " + n; }, etatsP: { planned: "planned", running: "running", paused: "paused", done: "done", cancelled: "cancelled" },
      etatsS: { planned: "planned", served: "served", downloading: "downloading", applied: "switched", confirmed: "confirmed", failed: "failed", rolled_back: "rolled back", skipped: "postponed", cancelled: "cancelled" },
      thD: ["Batch", "Station", "Window", "State", "Detail", "Duration", "Reported"], annulerPlan: "Cancel the plan", annulerQ: "Cancel this plan?", annulerX: "Stations not yet updated will not be.",
      reprendre: "Resume", fermer: "Close", planAnnule: "Plan cancelled.", planRepris: "Plan resumed."
    }
  };
  var EDITIONS = ["station"], ARCHS = ["aarch64-musl", "armv7-musl", "x86_64-musl", "aarch64-gnu", "x86_64-gnu"];
  var ETAPES = { fr: { copie: "copie de la base", recuperation: "récupération", preparation: "préparation", construction: "construction", redemarrage: "redémarrage", verification: "vérification" },
    en: { copie: "database copy", recuperation: "fetching", preparation: "preparing", construction: "building", redemarrage: "restart", verification: "verification" } };
  // L’agent indique l’étape mais pas combien de temps il lui reste. Chaque phase
  // a une part fixe. La construction, habituellement la plus longue, prend les
  // deux tiers. La durée précédente aide à situer une mise à jour déjà commencée.
  // [début, limite exclue, durée indicative en secondes].
  var PARTS = {
    copie: [0, 10, 40], recuperation: [10, 16, 20], preparation: [16, 20, 15],
    construction: [20, 85, 360], redemarrage: [85, 94, 45], verification: [94, 100, 30]
  };
  var CLE = "rtkc.maj.avance", avance = null, animation;
  function secondesEtape(v, part) {
    // duree_s couvre toute la mise à jour. Retirer le temps estimé des étapes
    // précédentes. Sans historique, additionner leurs durées indicatives.
    var avant = v.duree_precedente_s > 0 ? v.duree_precedente_s * part[0] / 100 :
      Object.keys(PARTS).reduce(function (s, k) { return s + (PARTS[k][0] < part[0] ? PARTS[k][2] : 0); }, 0);
    return Math.max(0, (v.duree_s || 0) - avant, v.sans_avance_s || 0);
  }
  function partImages(images) {
    // Docker annonce le numéro de l'étape en cours. Seules les précédentes
    // sont finies, même si toutes les images indiquent leur dernière étape.
    var faites = 0, total = 0;
    Object.keys(images || {}).forEach(function (k) {
      var i = images[k];
      if (Array.isArray(i) && Number.isInteger(i[1]) && Number.isInteger(i[2]) && i[1] > 0 && i[1] <= i[2]) {
        faites += i[1] - 1; total += i[2];
      }
    });
    return total ? faites / total : 0;
  }
  function lireAvance(stockage) {
    try { return JSON.parse(window[stockage].getItem(CLE)); } catch (e) { return null; }
  }
  function progressionMaj(lg, v, muet) {
    clearInterval(animation);
    var en = lg === "en";
    if (!v) {
      // Rechargement pendant la coupure : pas de nom de compte, de révision ni de
      // commandes tant que le hub n’a pas confirmé le rôle de la personne.
      var g;
      try { g = JSON.parse(sessionStorage.getItem("rtkc.maj")); } catch (e) { return ""; }
      if (!g || Date.now() - g.lu >= 600000 || !g.vue || !/^(en_cours|sans_nouvelles)$/.test(g.vue.etat)) { return ""; }
      v = g.vue;
    }
    var titre = en ? "Hub update" : "Mise à jour du hub";
    var active = v.etat === "en_cours" || v.etat === "sans_nouvelles";
    if (!active && v.demande) {
      return S.progression("maj-progression", { titre: titre, etape: en ? "Waiting to start" : "En attente de démarrage", etat: "en_cours", pourcent: 0 });
    }
    if (!active && v.perdue) { return ""; }
    var succes = v.etat === "reussie" && v.etape === "verification" && Date.now() - Date.parse(v.fin) <= 86400000;
    var echec = v.etat === "echec" || v.etat === "interrompue";
    var part = PARTS[v.etape];
    if (!Array.isArray(part) || !(active || succes || echec)) { return ""; }
    var maintenant = Date.now();
    var images = v.etape === "construction" ? partImages(v.images) : 0;
    function valable(a) {
      return a && a.debut === v.debut && Number.isFinite(a.depuis) && Number.isInteger(a.pourcent) &&
        a.pourcent >= part[0] && a.pourcent < part[1];
    }
    if (v.debut) {
      [lireAvance("sessionStorage"), lireAvance("localStorage")].forEach(function (a) {
        if (valable(a) && (!valable(avance) || a.pourcent > avance.pourcent)) { avance = a; }
      });
    }
    if (!valable(avance)) {
      var observee = avance && avance.debut === v.debut && avance.pourcent < part[0];
      var secondes = active && !observee ? secondesEtape(v, part) : 0;
      avance = { debut: v.debut, depuis: maintenant - secondes * 1000, pourcent: part[0] };
    }
    var duree = v.etape === "construction" && v.duree_precedente_s > 0 ? Math.max(30, v.duree_precedente_s * 0.65) : part[2];
    var etape = ETAPES[lg][v.etape];
    etape = etape.charAt(0).toUpperCase() + etape.slice(1);
    var etat = succes ? "succes" : echec ? "echec" : "en_cours";
    function position() {
      var s = Math.max(0, (Date.now() - avance.depuis) / 1000), texte = etape;
      if (succes) { texte = en ? "Final check passed" : "Vérification finale réussie"; }
      else if (echec) {
        texte += v.etat === "echec" ? (en ? " · Failed" : " · Échec") : (en ? " · Interrupted" : " · Interruption");
      } else {
        if (v.etat === "en_cours") {
          // L’asymptote reste dans la part de l’étape. Une horloge corrigée ou
          // un relevé tardif ne peut pas faire reculer la barre.
          var fraction = Math.max(images, s / (s + duree / 2));
          avance.pourcent = Math.max(avance.pourcent, part[0] + Math.floor((part[1] - part[0]) * fraction));
        }
        if (v.etape === "redemarrage" || (muet && v.etape === "verification")) {
          texte = en ? "The hub is restarting" : "Le hub redémarre";
        }
        if (v.etape === "construction" || v.etape === "redemarrage" || (muet && v.etape === "verification")) {
          texte += en ? " · Do not reload this page." : " · Ne rechargez pas cette page.";
          if (!muet) { texte += en ? " It will reconnect automatically." : " Elle se reconnecte toute seule."; }
        }
        if (muet) { texte += en ? " · Reconnecting automatically" : " · Reconnexion automatique"; }
        else if (v.etat === "sans_nouvelles") { texte += en ? " · Waiting for news" : " · En attente de nouvelles"; }
        else if (s >= duree || v.sans_avance_s >= duree) { texte += en ? " · Still in progress" : " · Toujours en cours"; }
      }
      return { titre: titre, etape: texte, etat: etat, pourcent: avance.pourcent };
    }
    function garder() {
      if (!v.debut || !active) { return; }
      try { sessionStorage.setItem(CLE, JSON.stringify(avance)); } catch (e) { /* suivi en mémoire */ }
      var autre = lireAvance("localStorage");
      if (autre && (Date.parse(autre.debut) > Date.parse(v.debut) ||
          (autre.debut === v.debut && autre.pourcent >= avance.pourcent))) { return; }
      try { localStorage.setItem(CLE, JSON.stringify(avance)); } catch (e) { /* onglet seul */ }
    }
    var vue = position();
    garder();
    if (active) {
      animation = setInterval(function () {
        var barre = document.getElementById("maj-progression");
        if (!barre) { clearInterval(animation); return; }
        var nouvelle = position();
        if (nouvelle.pourcent === vue.pourcent && nouvelle.etape === vue.etape) { return; }
        vue = nouvelle;
        garder();
        S.avancer(barre, vue);
      }, 1000);
    }
    return S.progression("maj-progression", vue);
  }

  function role(d, r) { var o = { viewer: 0, operator: 1, admin: 2 }; return d.me && (o[d.me.role] || 0) >= o[r]; }
  function svgBase(t) {
    return '<svg aria-hidden="true" width="' + t + '" height="' + t + '" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.7" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + BASE + "</svg>";
  }
  function tableau(entetes, lignes, min) {
    return '<div class="tbl"><table style="min-width:' + min + 'px"><thead><tr>' + entetes.map(function (h) { return "<th>" + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  function barre(nom, n, pct, couleur) {
    return '<div style="display:flex;align-items:center;gap:12px;padding:7px 0"><span style="flex:0 0 38%;font-size:13.5px;color:var(--ink2);min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">' +
      nom + '</span><span aria-hidden="true" style="flex:1;height:8px;border-radius:4px;background:var(--line)"><span class="grow" style="display:block;height:8px;border-radius:4px;width:' +
      pct + "%;background:" + couleur + '"></span></span><span style="font-family:' + S.MONO + ';font-size:13px;min-width:56px;text-align:right">' + n + "</span></div>";
  }
  // Dernière version publiée pour les Stations (date de publication, puis numéro).
  function derniere(rel) {
    var rs = ((rel && rel.releases) || []).filter(function (v) { return v.official === true; });
    if (rel && rel.preview) { return rs.filter(function (v) { return v.id === rel.preview.release_id; })[0] || null; }
    rs.sort(function (a, b) { return String(b.published_at || "").localeCompare(String(a.published_at || "")) || b.id - a.id; });
    return rs[0] || null;
  }

  // Coupure : mesurée par le hub C sur les relevés de la machine (GET /api/v1/host/outage).
  function coupure(d, lg, x) {
    var o = d.coupure, m = o && o.last, cur = o && o.current;
    if (m && m.state === "measured") {
      return S.cle(x.coupure, Vigie.esc(x.coupureMesuree(S.nb(m.lower_s, lg), S.nb(m.upper_s, lg)) + " · " + x.coupureDe(S.dateHeure(m.finished_at, lg))));
    }
    if (cur && cur.state === "pending") { return S.cle(x.coupure, x.coupureAttente, "var(--mut)"); }
    if (cur && cur.state === "no_reports") { return S.cle(x.coupure, x.coupureSansReleve, "var(--mut)"); }
    return S.cle(x.coupure, x.coupureTxt, "var(--mut)");
  }

  // La machine a-t-elle envoyé un relevé des mises à jour ?
  function releve(up) { return Object.keys(up).length > 0; }
  // Texte sous le titre (« Installée : … » puis les nouveautés) : révision installée,
  // révision disponible et sujets des changements à récupérer, relevés par l'agent de la machine.
  function texteHub(up, nouveau, x) {
    if (!releve(up)) { return x.sansReleve; }
    if (!up.hub_rev) { return x.versionNonVerif; }
    if (nouveau === null) { return x.nonVerifTxt({ rev: up.hub_rev }, up.hub_branch); }
    var t = nouveau ? x.retard({ rev: up.hub_rev, behind: nouveau }, up.hub_branch) : x.aJourTxt({ rev: up.hub_rev }, up.hub_branch);
    return nouveau ? t + nouveautes(up, nouveau, x) : t;
  }
  // Ce qui attend sur la branche suivie : révision et sujets des changements (six au plus).
  function nouveautes(up, nouveau, x) {
    var t = "";
    if (up.hub_target_rev) { t += " " + x.disponible + x.dp + x.dispoTxt(up.hub_target_rev, up.hub_target_tag) + "."; }
    var notes = Array.isArray(up.hub_upcoming) ? up.hub_upcoming : null;
    if (!notes) { return t + " " + x.nouveautes + x.dp + x.sansNotes + "."; }
    if (!notes.length) { return t; }
    return t + " " + x.nouveautes + x.dp + notes.slice(0, 6).map(function (n) { return n.subject + " (" + n.rev + ")"; }).join(" ; ") +
      (nouveau > 6 ? " ; " + x.etAutres(nouveau - Math.min(6, notes.length)) : "") + ".";
  }

  // « HEAD » (agent de la machine plus ancien, dépôt sans branche) n'est pas un nom de branche.
  function brancheDe(up, x) { return up.hub_branch && up.hub_branch !== "HEAD" ? up.hub_branch : x.suivie; }
  // Mise à jour coupée ou ratée que l'on peut redemander telle quelle : son action, sinon null. Ratée à la
  // vérification, elle est déjà installée : la refaire répondrait « déjà à jour ». Une version précise ne se
  // reprend que si elle est encore celle que le hub propose : il refuserait toute autre.
  function aReprendre(d) {
    var v = Vigie.maj ? Vigie.maj() : null, p = d.version && d.version.version;
    if (v && v.action !== "hub-update" && !(p && v.action === "hub-update@" + p.tag)) { return null; }
    return v && (v.etat === "echec" || v.etat === "interrompue") && !v.demande && v.action && v.etape !== "verification" ? v : null;
  }
  function sansV(tag) { return String(tag || "").replace(/^v/, ""); }
  // Version publiée proposée à ce hub (GET /api/v1/host/release) : état, date de la dernière recherche
  // réussie, « Rechercher », « Mettre à jour » (seulement si une version est installable), candidates.
  // reprise : action du bouton « Reprendre », montré plus haut (jamais deux boutons pour la même chose).
  function versionPubliee(d, lg, x, reprise) {
    var esc = Vigie.esc, r = d.version, v = r.version, m = !v && r.manual || null, vu = v || m, admin = role(d, "admin"), p = function (t, s) { return '<p style="margin:8px 0 0;font-size:13.5px;line-height:1.5;color:var(--ink2)' + (s || "") + '">' + t + "</p>"; };
    var titre = v ? x.vEtat.disponible(sansV(v.tag)) : x.vEtat[r.state] || x.vEtat.non_verifiable;
    var h = '<div data-version-etat="' + esc(r.state) + '" style="margin:0 0 14px;padding:14px;border:1px solid var(--line);border-radius:12px"><h3 style="margin:0;font-size:15px;font-weight:600;line-height:1.4">' + esc(titre) + "</h3>";
    // Code local modifié : une correction grave qui manque est dite, sans bouton (elle ne s'installe pas d'ici).
    if (m) { h += p("<strong>" + esc((x.vMain[m.severity] || x.vMain["defaut-grave"])(sansV(m.tag))) + "</strong> " + x.vMainAide, ";overflow-wrap:anywhere"); }
    if (vu) { h += p(esc((lg === "en" ? vu.en || vu.fr : vu.fr || vu.en) || x.vSansResume), ";overflow-wrap:anywhere"); }
    if (v && !v.announced) { h += p(x.vAvant); }
    // Construction ratée : la version est encore proposée, mais son code est déjà là sans être en service. Déjà
    // dit au-dessus de « Reprendre » quand ce bouton est là.
    // Le bouton nommé est toujours sur la page (hubPanneau le sort alors d'« Avancé ») ; un lecteur, qui n'a pas
    // de bouton, apprend qui peut relancer.
    var relancer = " " + (admin ? x.vRelancer[v ? "version" : "hub"] : x.vRelancer.lecteur);
    if ((r.unfinished || r.reason === "unfinished") && !reprise && (v || r.reason !== "unfinished")) { h += p("<strong>" + esc(v ? x.vInacheve : x.vRaison.unfinished) + "</strong>" + esc(relancer)); }
    if (r.state === "non_verifiable" && !(reprise && r.reason === "unfinished")) {
      h += p((v ? "<strong>" + x.vEtat.non_verifiable + ".</strong> " : "") + (r.reason !== "unfinished" ? esc(x.vRaison[r.reason] || x.vRaison.failed) : v ? "" : esc(x.vRaison.unfinished + relancer)) +
        (/^(history|unfinished)$/.test(r.reason) ? "" : " " + (vu ? x.vEncore : x.vInconnu)));
    } else if (x.vPlus[r.state] && !m) { h += p(esc(x.vPlus[r.state])); }
    if (r.installed_suspended) { h += p(x.vSuspendue); }
    h += '<div style="margin-top:12px">';
    if (vu) { h += S.cle(x.vGravite, esc(x.vGravites[vu.severity] || x.vGravites.normale), vu.severity === "normale" ? null : "var(--errt)") + S.cle(x.vPubliee, S.dateHeure(vu.published_at, lg)); }
    h += S.cle(x.vLue, r.checked_at ? S.dateHeure(r.checked_at, lg) : x.vAucuneLue) + "</div>";
    var c = r.search && r.search.state;
    if (x.vCherche[c]) { h += p(x.vCherche[c]); }
    if (admin) {
      h += S.rangee((v && reprise !== "hub-update@" + v.tag ? S.bouton(x.majVersion, { plein: !reprise, icone: "telecharger", maj: true, act: "maj-version", donnee: v }) : "") + S.bouton(x.rechercher, { icone: "loupe", act: "chercher", attrs: ' id="mj-chercher"' }));
      h += '<div class="reg" style="margin-top:14px"><button type="button" id="mj-rc" class="interrupteur gd" role="switch" aria-checked="' + !!r.candidates + '" data-on="' + !!r.candidates + '" aria-label="' + esc(x.rcTitre) +
        '" style="border:0;padding:0;margin-top:2px"><span></span></button><div style="flex:1 1 auto;min-width:0"><div class="rgt">' + x.rcTitre + x.dp + (r.candidates ? x.rcOn : x.rcOff) + '</div><div class="rgx">' + x.rcTxt + "</div></div></div>";
    }
    return h + S.annonce("version") + "</div>";
  }

  function nomAction(a, x) { return a === "hub-update" ? x.installer : a === "upgrade" ? x.systeme : a === "hub-check" ? x.rechercher : /^hub-update@/.test(a) ? x.majVersion + " · " + sansV(a.slice(11)) : x.autres[a] || a; }
  function hubPanneau(d, lg, x) {
    var esc = Vigie.esc, st = (d.host && d.host.state) || {}, up = st.updates || {}, inv = st.inventory || {}, la = st.last_action;
    // Sans révision lue, un retard de 0 (agents d'avant) ne veut pas dire « à jour ».
    var nouveau = up.hub_rev && typeof up.hub_behind === "number" ? up.hub_behind : null;
    var c = '<div style="display:flex;flex-direction:column;gap:4px;margin-bottom:12px"><span style="font-size:15px;font-weight:600">' +
      // Un seul numéro : celui de la version publiée installée (il porte aussi « -rc.1 »), sinon celui du programme.
      esc(x.hubV(d.version && d.version.installed_tag ? sansV(d.version.installed_tag) : inv.hub_version || x.versionInc)) + "</span>" + (d.version ? "" : '<span style="font-size:13.5px;color:var(--ink2);line-height:1.5">' +
      esc(texteHub(up, nouveau, x)) + "</span>") + "</div>";
    var admin = role(d, "admin"), rep = admin ? aReprendre(d) : null, dev = "", vu = d.version;
    // Aucune version publiée, ou mise à jour inachevée sans version à montrer : le dernier code est l'action utile.
    var utile = !vu || vu.state === "aucune_publiee" || (vu.unfinished || vu.reason === "unfinished") && !vu.version;
    var boutonDev = admin && !(rep && rep.action === "hub-update") ? S.bouton(x.installer, { plein: utile && !rep, icone: "horloge", maj: true, act: "hub-update" }) : "";
    if (rep) {
      c += '<div data-reprendre style="margin:0 0 14px"><p style="margin:0;font-size:13.5px;line-height:1.5">' + esc(x.reprendreX(ETAPES[lg][rep.etape])) + "</p>" +
        S.rangee(S.bouton(x.reprendreMaj, { plein: true, icone: "relancer", act: "reprendre-maj", donnee: rep.action })) + "</div>";
    }
    if (vu) {
      // Hub C : c'est la version publiée qui compte ; les changements de la branche sont dits à part.
      c += versionPubliee(d, lg, x, rep && rep.action);
      if (releve(up)) {
        c += (vu.installed_tag ? "" : S.cle(x.vPubInst, x.vPubAucune)) + S.cle(vu.unfinished ? x.codeRecup : x.codeInst, up.hub_rev ? esc(up.hub_rev) : x.nonVerif);
        dev = S.cle(esc(x.branche(brancheDe(up, x))), x.brancheN(nouveau));
        if (nouveau) { dev += '<p style="margin:0 0 10px;font-size:13px;line-height:1.5;color:var(--mut);overflow-wrap:anywhere">' + esc(nouveautes(up, nouveau, x).trim()) + "</p>"; }
      } else { c += S.cle(x.codeInst, x.nonVerif); }
      if (admin) { dev += '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + esc(x.brancheAide(brancheDe(up, x))) + "</p>"; }
    }
    if (dev || boutonDev) {
      c += utile ? dev + (boutonDev ? '<div style="margin-bottom:14px">' + S.rangee(boutonDev) + "</div>" : "")
        : '<details data-avance style="border-top:1px solid var(--line)"><summary style="cursor:pointer;padding:12px 0;min-height:44px;box-sizing:border-box;font-size:13.5px;font-weight:600">' + x.avance + "</summary>" + dev + (boutonDev ? '<div style="margin-bottom:14px">' + S.rangee(boutonDev) + "</div>" : "") + "</details>";
    }
    c += coupure(d, lg, x);
    if (typeof up.apt_count === "number") { c += S.cle(x.paquets, up.apt_count ? x.aMettre(up.apt_count) : x.aJour, up.apt_count ? "var(--warnt)" : null); }
    else if (releve(up)) { c += S.cle(x.paquets, x.nonVerif); }
    if (up.reboot_required) { c += S.cle(x.redem, x.requis, "var(--warnt)"); }
    var nomAct = function (a) { return nomAction(a, x); };
    var montrer = la && (la.action === "hub-update" || la.action === "upgrade" || /^hub-update@/.test(la.action || ""));
    if (st.request) { c += S.cle(x.attente, esc(x.attenteTxt(nomAct(st.request), S.quand(st.requested_at, lg))), "var(--warnt)"); }
    if (montrer) {
      c += S.cle(x.derniere, esc(nomAct(la.action)) + " · " + S.quand(la.finished_at, lg) + " · " + S.bilan(la, lg), S.bilanCouleur(la));
    }
    var b = "";
    if (admin) {
      b = S.bouton(x.systeme, { maj: true, act: "upgrade" }) + (st.request ? S.bouton(x.annulerDemande, { maj: /^hub-update(@|$)/.test(st.request) && "annuler", act: "annuler-demande" }) : "");
    }
    if (montrer && la.output) { b += S.bouton(x.compteRendu, { act: "sortie" }); }
    var droite = d.version ? x.vCourt[d.version.state] || x.vCourt.non_verifiable : nouveau === null ? (releve(up) ? x.nonVerif : "") : nouveau ? x.disponibles(nouveau) : x.aJourD;
    return '<section class="p c5">' + S.tete("telecharger", x.hub, droite) + c + (b ? S.rangee(b) : "") + (admin ? S.gele(lg) : "") + S.annonce("hub") + "</section>";
  }

  function compatibilite(ligne, fr) {
    var voie = {
      tunnel: fr ? "Tunnel WireGuard" : "WireGuard tunnel", "https": fr ? "HTTPS · sans tunnel" : "HTTPS · no tunnel",
      outside: fr ? "Hors tunnel" : "Outside tunnel", unknown: fr ? "Liaison inconnue" : "Unknown connection"
    };
    var attente = fr ? ["En attente", "Attendez la prochaine vérification de la Station."] : ["Waiting", "Wait for the next Station check."];
    var arch = { "armv7-musl": "ARM 32 bits", "aarch64-musl": "ARM 64 bits", "aarch64-gnu": "ARM 64 bits (GNU)" }[ligne.arch] || ligne.arch;
    var detail = {
      ready: fr ? ["Prête", ligne.path === "https" ? "Cette Station vérifie les deux signatures avant l’installation." : "La version peut être proposée par le tunnel."] :
        ["Ready", ligne.path === "https" ? "This Station checks both signatures before installing." : "The version can be offered over the tunnel."],
      vpn_required: fr ? ["Tunnel requis", "Connectez cette Station au tunnel WireGuard ou mettez-la à jour sur place."] :
        ["Tunnel required", "Connect this Station to WireGuard or update it locally."],
      current: fr ? ["Déjà à jour", "La version installée est identique ou plus récente."] : ["Up to date", "The installed version is the same or newer."],
      architecture: fr ? ["Autre architecture", "Choisissez une version pour " + arch + "."] : ["Different architecture", "Choose a version for " + arch + "."],
      edition: fr ? ["Autre édition", "Vérifiez l’édition installée."] : ["Different edition", "Check the installed edition."]
    }[ligne.reason] || attente;
    var esc = Vigie.esc;
    return '<li><div><strong>' + esc(ligne.mountpoint) + '</strong><br>' + esc(voie[ligne.path] || voie.unknown) +
      '</div><div>' + S.etat(ligne.eligible ? "ok" : "mut", esc(detail[0])) + '<br>' + esc(detail[1]) + '</div></li>';
  }

  function livraison(d, rel, x, fr) {
    if (!d.rel || d.rel.erreur || !role(d, "operator")) { return ""; }
    var actif = d.rel.receiver_firmware, vue = d.rel.preview;
    var c = '<section class="mj-livraison">';
    if (rel && vue && vue.release_id === rel.id && Array.isArray(vue.stations)) {
      var lignes = vue.stations, n = lignes.filter(function (l) { return l.eligible; }).length;
      c += "<h3>" + (fr ? "Programme de la Station" : "Station program") + "</h3><p>" + Vigie.esc(rel.version + " · " + rel.arch) + "</p>" +
        S.etat("ok", fr ? "Version officielle signée par le Hub" : "Official release signed by the Hub") +
        "<p><strong>" + (fr ? n + (n === 1 ? " Station sur " : " Stations sur ") + lignes.length + (n === 1 ? " peut" : " peuvent") + " recevoir cette version" :
          n + " of " + lignes.length + " Stations can receive this version") + "</strong></p>";
      if (lignes.length) {
        c += '<ul tabindex="0">' + lignes.map(function (l) { return compatibilite(l, fr); }).join("") + "</ul>";
      }
      if (n < lignes.length) {
        c += "<p>" + (fr ? "Les autres Stations restent hors du plan. Aucun envoi à cette étape." :
          "Other Stations are excluded. Nothing is sent at this step.") + "</p>";
      }
      c += S.rangee(S.bouton(Vigie.esc(x.proposer(rel.version, n)), { icone: "fleche", act: "proposer", donnee: rel }));
    } else if (rel) {
      c += "<p>" + (fr ? "Liste des Stations indisponible. Actualisez avant de préparer le plan." : "Station list unavailable. Refresh before scheduling.") + "</p>";
    }
    c += "<h3>" + (fr ? "Micrologiciel des récepteurs" : "Receiver firmware") + "</h3>";
    if (typeof actif !== "boolean") {
      return c + "<p>" + (fr ? "Réglage indisponible." : "Setting unavailable.") + "</p></section>";
    }
    c += S.etat(actif ? "ok" : "mut", actif ? (fr ? "Option activée" : "Enabled") : (fr ? "Option désactivée" : "Disabled"));
    c += "<p>" + (actif ? (fr ? "Seules les Stations connectées au tunnel WireGuard peuvent recevoir un micrologiciel. HTTPS seul ne suffit pas." :
      "Only Stations on the WireGuard tunnel can receive firmware. HTTPS alone is insufficient.") :
      (fr ? "Le Hub n’envoie aucun micrologiciel. Cette option est désactivée par défaut. Si vous l’activez, le tunnel WireGuard reste obligatoire." :
        "The Hub sends no firmware. This option is off by default. Enabling it still requires a WireGuard tunnel.")) + "</p>";
    c += "<code>HUB_RECEIVER_FIRMWARE=" + (actif ? "on" : "off") + "</code>";
    if (!actif) { c += "<p>" + (fr ? "Pour activer l’option, passez ce réglage à on dans la configuration du Hub." : "To enable it, set this option to on in the Hub configuration.") + "</p>"; }
    return c + "<p>" + (fr ? "La mise à jour du Hub conserve ce réglage, les fichiers et l’historique." : "Hub updates preserve this setting, the files and the history.") + "</p></section>";
  }

  function stationsPanneau(d, lg, x) {
    var esc = Vigie.esc, fleet = Array.isArray(d.fleet) ? d.fleet : [], rel = derniere(d.rel);
    var parV = {};
    fleet.forEach(function (f) { parV[f.version] = (parV[f.version] || 0) + (f.stations || 0); });
    var vs = Object.keys(parV).sort(function (a, b) { return parV[b] - parV[a]; });
    if (rel && parV[rel.version] !== undefined) { vs = [rel.version].concat(vs.filter(function (v) { return v !== rel.version; })); }
    // Réponses des propriétaires à la dernière version (GET /api/v1/update-offers/summary) : Stations
    // dont la dernière proposition de cette version a été refusée ; barre absente sans proposition.
    var bilan = rel && d.offres && Array.isArray(d.offres.versions) ? d.offres.versions.filter(function (o) { return o.release_id === rel.id; })[0] : null;
    var refus = bilan ? bilan.refused || 0 : null;
    var max = Math.max.apply(null, vs.map(function (v) { return parV[v]; }).concat([1, refus || 0]));
    var c = vs.length ? vs.map(function (v) {
      var ok = rel && v === rel.version;
      return barre(esc(ok ? x.aJourV(v) : x.autre(v)), S.nb(parV[v], lg), Math.max(1, Math.round(parV[v] / max * 100)), ok ? "var(--ok)" : rel ? "var(--warn)" : "var(--mut)");
    }).join("") : '<p style="margin:0;font-size:13.5px;color:var(--ink2)">' + x.aucuneStation + "</p>";
    if (refus !== null) { c += barre(esc(x.refusee(rel.version)), S.nb(refus, lg), refus ? Math.max(1, Math.round(refus / max * 100)) : 0, "var(--mut)"); }
    c += livraison(d, rel, x, lg === "fr");
    var tete = '<div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex">' + svgBase(18) +
      '</span><h2 style="margin:0;font-family:' + S.DISP + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' + x.stations + "</h2></div>";
    return '<section class="p c7">' + tete + c + S.annonce("stations") + "</section>";
  }

  // Programmes extérieurs : nom, adresse du projet, rôle.
  var PROGRAMMES = {
    postgresql: ["PostgreSQL", "https://www.postgresql.org/", { fr: "base de données du hub", en: "hub database" }],
    mongodb: ["MongoDB", "https://www.mongodb.com/", { fr: "base de données de Ginan", en: "Ginan database" }],
    ginan: ["Ginan", "https://github.com/GeoscienceAustralia/ginan", { fr: "corrections SSR régionales", en: "regional SSR corrections" }],
    "open-meteo": ["Open-Meteo", "https://open-meteo.com/", { fr: "météo des bases", en: "weather at the bases" }],
    nginx: ["nginx", "https://nginx.org/", { fr: "accès public chiffré", en: "encrypted public access" }],
    certbot: ["Certbot", "https://certbot.eff.org/", { fr: "certificat de l’accès public", en: "public access certificate" }],
    vbsd: ["vbsd", "https://github.com/philippebourcier/millipede-vbs-service", { fr: "base virtuelle (VBS)", en: "virtual base (VBS)" }],
    mrtklib: ["MRTKLIB", "https://github.com/h-shiono/MRTKLIB", { fr: "calculs de vbsd", en: "vbsd computations" }]
  };
  var TP = {
    fr: { titre: "Programmes utilisés", th: ["Programme", "Rôle", "Version", "État", "Mis à jour par"],
      debian: { oui: "Debian installe seul ses correctifs de sécurité.",
        non: "Sur cette machine, Debian n’installe pas seul ses correctifs de sécurité : un administrateur les installe avec « Mettre à jour le système ».",
        inconnu: "On ne sait pas si Debian installe seul ses correctifs de sécurité sur cette machine." },
      regle: "La dernière colonne dit comment chaque programme change de version. « Pas automatique » : la machine garde la version qu’elle a déjà.",
      paquets: function (n) { return n + (n > 1 ? " paquets de Debian à mettre à jour." : " paquet de Debian à mettre à jour."); }, redem: "La machine attend un redémarrage.",
      on: "Allumé", idle: "Au repos", off: "Éteint", paused: "En pause", restarting: "Redémarrage en cours", etatInconnu: "inconnu", inconnue: "inconnue", prevue: "prévue",
      par: { hub: "une version du hub", image: "pas automatique", setting: "votre réglage dans .env" },
      notePrevue: "« Prévue » : version retenue par le hub installé ; le programme est éteint ou ne donne pas la sienne.",
      noteRepos: "« Au repos » : le programme est prêt, son calcul ne tourne pas.",
      absent: "La machine n’a pas envoyé le relevé des programmes. Il arrive en général moins de 20 minutes après la mise à jour du hub.",
      ancien: function (q) { return "Dernier relevé : " + q + ". Il est trop ancien pour dire ce qui tourne maintenant."; } },
    en: { titre: "Programs in use", th: ["Program", "Role", "Version", "State", "Updated by"],
      debian: { oui: "Debian installs its security fixes on its own.",
        non: "On this machine, Debian does not install its security fixes on its own: an administrator installs them with “Update the system”.",
        inconnu: "It is not known whether Debian installs its security fixes on its own on this machine." },
      regle: "The last column shows how each program changes version. “Not automatic”: the machine keeps the version it already has.",
      paquets: function (n) { return n + (n > 1 ? " Debian packages to update." : " Debian package to update."); }, redem: "The machine is waiting for a restart.",
      on: "On", idle: "Idle", off: "Off", paused: "Paused", restarting: "Restarting", etatInconnu: "unknown", inconnue: "unknown", prevue: "planned",
      par: { hub: "a hub version", image: "not automatic", setting: "your setting in .env" },
      notePrevue: "“Planned”: version set by the installed hub; the program is off or does not state its own.",
      noteRepos: "“Idle”: the program is ready, its computation is not running.",
      absent: "The machine has not sent the list of programs. It usually arrives within 20 minutes of the hub update.",
      ancien: function (q) { return "Last report: " + q + ". It is too old to tell what is running now."; } }
  };
  function programmesPanneau(d, lg) {
    var esc = Vigie.esc, t = TP[lg], up = d.host && d.host.state && d.host.state.updates || {}, r = up.programs;
    var p = function (s, couleur) { return '<p style="margin:0 0 8px;font-size:13.5px;line-height:1.5;color:' + (couleur || "var(--ink2)") + '">' + s + "</p>"; };
    if (!r || !Array.isArray(r.items)) { return S.panneau("c12 programmes", "puce", t.titre, "", p(t.regle) + p(t.absent)); }
    var debian = r.stale || typeof r.debian_auto !== "boolean" ? "inconnu" : r.debian_auto ? "oui" : "non", prevue = false, repos = false;
    var c = p(t.debian[debian] + " " + t.regle), reste = (up.apt_count > 0 ? [t.paquets(up.apt_count)] : []).concat(up.reboot_required ? [t.redem] : []);
    if (reste.length) { c += p(reste.join(" "), "var(--warnt)"); }
    if (r.stale) { c += p(t.ancien(S.dateHeure(up.at, lg)), "var(--warnt)"); }
    var lignes = r.items.filter(function (i) { return PROGRAMMES[i.id]; }).map(function (i) {
      var q = PROGRAMMES[i.id], e = r.stale ? null : i.state, plan = i.version && i.source !== "running" && i.source !== "container";
      prevue = prevue || plan; repos = repos || e === "idle";
      return '<tr data-programme="' + i.id + '"><td><a href="' + q[1] + '" target="_blank" rel="noopener noreferrer">' + q[0] + "</a></td><td>" + q[2][lg] + '</td><td class="m" data-libelle="' + t.th[2] + '">' +
        (i.version ? (/^[0-9a-f]{12}$/.test(i.version) ? "commit " : "") + esc(i.version) + (plan ? " <small>" + t.prevue + "</small>" : "") : t.inconnue) +
        '</td><td data-libelle="' + t.th[3] + '">' + S.etat(e === "on" ? "ok" : "mut", t[e] || t.etatInconnu) + '</td><td data-libelle="' + t.th[4] + '">' + (t.par[i.by] || t.etatInconnu) + "</td></tr>";
    });
    var notes = (prevue ? [t.notePrevue] : []).concat(repos ? [t.noteRepos] : []);
    return S.panneau("c12 programmes", "puce", t.titre, "", c + tableau(t.th, lignes, 0) + (notes.length ? '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + notes.join(" ") + "</p>" : ""));
  }

  function versionsPanneau(d, lg, x) {
    var esc = Vigie.esc, r = d.rel;
    if (!r || r.erreur) { return ""; }
    var admin = role(d, "admin"), rs = r.releases || [];
    var lignes = rs.map(function (v) {
      var lien = function (f, lib) { return '<a href="/api/v1/updates/releases/' + encodeURIComponent(v.id) + "/" + f + '" download>' + lib + "</a>"; };
      return '<tr><td class="m">' + esc(v.version) + "</td><td>" + esc(v.edition) + '</td><td class="m">' + esc(v.arch) + '</td><td class="m">' + S.octets(v.size, lg) +
        "</td><td>" + S.quand(v.published_at, lg) + '</td><td class="m">' + S.nb(v.rollouts, lg) + '</td><td style="white-space:normal">' + esc(v.notes || "") + (v.official === true ? "" : "<br>" + x.historique) +
        "</td><td>" + lien("binary", x.binaire) + " · " + lien("signed.json", x.manifeste) + "</td><td>" + (admin ? S.boutonIcone(esc(x.retirer(v.version)), "croix", "retirer", v) : "") + "</td></tr>";
    });
    var droite = r.signing_key ? esc(x.cle(String(r.signing_key).slice(8, 20) + "…")) + (r.key_changes ? esc(x.cleChangee(r.key_changes)) : "") : "";
    var c = rs.length ? tableau(x.thV, lignes, 900) : '<p style="margin:0;font-size:13.5px;color:var(--ink2)">' + x.aucuneVersion + "</p>";
    if (admin) { c += S.rangee(S.bouton(x.publier, { icone: "plus", act: "publier" }) + S.bouton(x.changerCle, { act: "cle" })); }
    return S.panneau("c12", "disque", x.versions, droite, c + S.annonce("versions"));
  }

  function plansPanneau(d, lg, x) {
    var esc = Vigie.esc;
    if (!Array.isArray(d.plans)) { return ""; }
    var lignes = d.plans.map(function (p) {
      var sorte = p.state === "paused" ? "warn" : p.state === "done" ? "ok" : "mut";
      return "<tr><td>" + esc(p.name) + '</td><td class="m">' + esc(p.version) + " · " + esc(p.edition) + ", " + esc(p.arch) + "</td><td>" + S.etat(sorte, esc(x.etatsP[p.state] || p.state)) +
        '</td><td class="m">' + S.nb(p.stations, lg) + '</td><td class="m">' + S.nb(p.confirmed, lg) + '</td><td class="m">' + S.nb(p.failures, lg) + " / " + S.nb(p.max_failures, lg) +
        "</td><td>" + S.quand(p.created_at, lg) + "</td><td>" + S.boutonIcone(esc(x.voir(p.name)), "oeil", "plan", p) + "</td></tr>";
    });
    return S.panneau("c12", "horloge", x.plans, d.plans.length ? S.nb(d.plans.length, lg) : "",
      (lignes.length ? tableau(x.thP, lignes, 820) : '<p style="margin:0;font-size:13.5px;color:var(--ink2)">' + x.aucunPlan + "</p>") + S.annonce("plans"));
  }

  function contenu(lg, d) {
    var x = T[lg];
    S.debut();
    // Programmes utilisés, versions publiées et plans de déploiement (ajout) : partie ajoutée, après les panneaux de base (<!-- vigie:ajouts -->, protocole de comparaison v2).
    return S.enTete(x.titre, x.desc, "") + '<div class="g">' + hubPanneau(d, lg, x) + stationsPanneau(d, lg, x) + "</div>" + S.ajouts(programmesPanneau(d, lg) + versionsPanneau(d, lg, x) + plansPanneau(d, lg, x));
  }

  function charger(api) {
    return api("/api/v1/me").then(function (me) {
      var op = me.role === "admin" || me.role === "operator";
      return Promise.all([S.lire(api, "/api/v1/host"), op ? S.lire(api, "/api/v1/updates/fleet") : null, op ? S.lireEtat(api, "/api/v1/updates/releases?preview=true") : null,
        op ? S.lire(api, "/api/v1/updates/rollouts") : null, op ? S.lire(api, "/api/v1/host/outage") : null, op ? S.lire(api, "/api/v1/update-offers/summary") : null, S.lire(api, "/api/v1/host/release")]).then(function (r) {
        return { me: me, host: r[0], fleet: r[1], rel: r[2], plans: r[3], coupure: r[4], offres: r[5],
          // Absente (hub plus ancien) : le panneau garde le texte de la branche suivie.
          version: r[6] && typeof r[6].state === "string" ? r[6] : null };
      });
    });
  }

  // En-têtes HTTP : ASCII seulement (les accents sont retirés des notes).
  function ascii(s) { return String(s || "").normalize("NFD").replace(/[̀-ͯ]/g, "").replace(/[^\x20-\x7e]/g, "?"); }
  function heureLocale(ms) {
    var t = new Date(ms), p = function (n) { return String(n).padStart(2, "0"); };
    return t.getFullYear() + "-" + p(t.getMonth() + 1) + "-" + p(t.getDate()) + "T" + p(t.getHours()) + ":" + p(t.getMinutes());
  }
  function saisie(id, libelle, valeur, type, aide) {
    return '<div class="fd"><label for="' + id + '">' + libelle + '</label><input id="' + id + '" type="' + type + '" value="' + Vigie.esc(valeur) + '"' +
      (aide ? ' aria-describedby="' + id + 'h"' : "") + ">" + (aide ? '<span class="hint" id="' + id + 'h">' + aide + "</span>" : "") + "</div>";
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api, esc = Vigie.esc;
    S.suivre(main, outils);
    var apres = function (cle, sorte, texte) { S.annoncer(cle, sorte, texte); return outils.rafraichir(); };
    var dlg = function () { return document.querySelector(".voile .dlg"); };
    var val = function (id) { var el = dlg().querySelector("#" + id); return el ? el.value.trim() : ""; };
    var faite = function (r) { return x.demandeFaite + (r && r.remplace ? x.remplace : ""); };
    var demande = function (action, titre, texte, question, oui) {
      return function (b) {
        S.confirmer(question || titre + " ?", texte, oui || titre, { plein: true }, function () {
          return api("/api/v1/host/request", { methode: "POST", corps: { action: action } }).then(function (r) { apres("hub", "ok", faite(r)); });
        }, b);
      };
    };
    var installerVersion = function (b, tag, oui, cle) {
      S.confirmer(esc(x.majVersionQ(sansV(tag))), esc(x.majVersionTxt(sansV(tag))), oui, { plein: true }, function () {
        return api("/api/v1/host/request", { methode: "POST", corps: { action: "hub-update@" + tag } }).then(function (r) { apres(cle, "ok", faite(r)); });
      }, b);
    };
    // Le temps de la réponse, un second clic est sans effet. « aria-disabled » et pas « disabled », qui
    // ferait perdre sa place à qui navigue au clavier.
    var occuper = function (b, demande, message) {
      if (b.getAttribute("aria-disabled") === "true") { return; }
      b.setAttribute("aria-disabled", "true");
      var libre = function () { b.removeAttribute("aria-disabled"); };
      demande().then(function () { libre(); apres("version", "ok", message); }, function (e) { libre(); S.annoncer("version", "err", e.message); outils.rendre(); });
    };
    var rc = main.querySelector("#mj-rc");
    if (rc) {
      rc.addEventListener("click", function () {
        var on = rc.getAttribute("aria-checked") !== "true";
        occuper(rc, function () { return api("/api/v1/host/release", { methode: "PUT", corps: { candidates: on } }); }, x.rcFait(on));
      });
    }
    S.relier(main, {
      chercher: function (b) {
        occuper(b, function () { return api("/api/v1/host/release/search", { methode: "POST", corps: {} }); }, x.rechercheFaite);
      },
      "maj-version": function (b, v) { installerVersion(b, v.tag, x.majVersion, "version"); },
      "reprendre-maj": function (b, action) {
        if (action === "hub-update") { demande(action, x.installer, x.installerTxt, null, x.reprendreMaj)(b); }
        else { installerVersion(b, action.slice(11), x.reprendreMaj, "hub"); }
      },
      "hub-update": demande("hub-update", x.installer, x.installerTxt),
      upgrade: demande("upgrade", x.systeme, x.systemeTxt, x.systemeQ, x.systemeOui),
      "annuler-demande": function (b) {
        b.disabled = true;
        api("/api/v1/host/request", { methode: "DELETE" }).then(function () { apres("hub", "ok", x.demandeAnnulee); },
          function (e) { S.annoncer("hub", "err", e.message); outils.rendre(); });
      },
      sortie: function (b) {
        S.compteRendu(x.compteRendu, d.host.state, nomAction(d.host.state.last_action.action, x), lg, x.fermer, b);
      },
      proposer: function (b, rel) {
        var now = Date.now();
        var corps = '<p>' + x.planX + '</p><div class="fg fg2">' + saisie("mj-nom", x.nom, "", "text", x.nomAide) +
          S.champ("mj-vise", x.visees, "all", { choix: [["all", x.vToutes], ["liste", x.vListe], ["reseau", x.vReseau]], valeurs: true }) +
          saisie("mj-liste", x.liste, "", "text", x.listeAide) + saisie("mj-reseau", x.reseau, "", "text") +
          saisie("mj-l1", x.lot1, heureLocale(now + 600000), "datetime-local") + saisie("mj-part", x.part, "25", "number") +
          saisie("mj-l2", x.lot2, heureLocale(now + 86400000), "datetime-local") + saisie("mj-l3", x.lot3, heureLocale(now + 2 * 86400000), "datetime-local") +
          saisie("mj-fen", x.fenetre, "120", "number", x.fenetreAide) + saisie("mj-alea", x.alea, "15", "number", x.aleaAide) + saisie("mj-ech", x.echecs, "2", "number") + "</div>";
        S.dialogue(esc(x.planT(rel.version)), corps, [[x.fermer, null, null], [x.planifier, { plein: true }, function () {
          var iso = function (v) { return v ? new Date(v).toISOString() : null; };
          var lots = [];
          if (val("mj-l1")) { lots.push({ at_utc: iso(val("mj-l1")), share: 0.01, min: 1 }); }
          if (val("mj-l2")) { lots.push({ at_utc: iso(val("mj-l2")), share: Math.min(1, Math.max(0.01, Number(val("mj-part") || 25) / 100)) }); }
          if (val("mj-l3")) { lots.push({ at_utc: iso(val("mj-l3")), share: 1 }); }
          var vise = val("mj-vise");
          var choix = { mountpoints: vise === "liste" ? val("mj-liste").split(/[\s,;]+/).filter(Boolean).map(function (m) { return m.toUpperCase(); }) : [],
            network: vise === "reseau" ? val("mj-reseau") || null : null, all: vise === "all" };
          // N’inclure que les Stations montrées comme prêtes, même si d’autres se reconnectent.
          var retenues = d.rel.preview.stations.filter(function (l) {
            return l.eligible && (choix.all || (choix.network && choix.network === l.network) ||
              choix.mountpoints.indexOf(l.mountpoint) >= 0);
          }).map(function (l) { return l.mountpoint; });
          choix = { mountpoints: retenues, network: null, all: false };
          return api("/api/v1/updates/rollouts", { methode: "POST", corps: { release_id: rel.id, name: val("mj-nom") || undefined, select: choix, batches: lots,
            window_min: Number(val("mj-fen") || 120), jitter_min: Number(val("mj-alea") || 15), max_failures: Number(val("mj-ech") || 2) } }).then(function (r) {
            apres("plans", "ok", x.planFait((r.stations || []).length));
          });
        }]], b);
      },
      retirer: function (b, v) {
        S.confirmer(x.retirerQ, x.retirerX, x.retirerB, { danger: true }, function () {
          return api("/api/v1/updates/releases/" + encodeURIComponent(v.id), { methode: "DELETE" }).then(function () { apres("versions", "ok", x.retiree); });
        }, b);
      },
      publier: function (b) {
        var corps = "<p>" + x.publierX + '</p><div class="fg fg2">' + saisie("mj-v", x.version, "", "text", x.versionAide) +
          S.champ("mj-ed", x.edition, "station", { choix: EDITIONS.map(function (e) { return [e, e]; }), valeurs: true }) +
          S.champ("mj-ar", x.arch, "aarch64-musl", { choix: ARCHS.map(function (e) { return [e, e]; }), valeurs: true }) +
          saisie("mj-no", x.notes, "", "text", x.notesAide) + '<div class="fd"><label for="mj-fi">' + x.fichier + '</label><input id="mj-fi" type="file"></div>' +
          '<div class="fd"><label for="mj-projet">' + x.document + '</label><input id="mj-projet" type="file" accept=".json"></div></div>';
        S.dialogue(x.publierT, corps, [[x.fermer, null, null], [x.publierB, { plein: true }, function () {
          var f = dlg().querySelector("#mj-fi").files[0], v = val("mj-v");
          if (!/^[0-9]+\.[0-9]+\.[0-9]+(-[A-Za-z0-9.]+)?$/.test(v)) { return Promise.reject(new Error(x.versionBad)); }
          if (!f) { return Promise.reject(new Error(x.choisir)); }
          var projet = dlg().querySelector("#mj-projet").files[0];
          if (!projet || !projet.size || projet.size > 6144) { return Promise.reject(new Error(x.absent)); }
          // Écriture déclarée à la coquille (Vigie.ecriture) : les relectures parties avant elle sont ignorées.
          return Vigie.ecriture(function () {
            return projet.arrayBuffer().then(function (octets) {
              var preuve = btoa(String.fromCharCode.apply(null, new Uint8Array(octets)));
              return fetch("/api/v1/updates/releases/upload", { method: "POST", credentials: "same-origin", cache: "no-store", body: f,
              headers: { accept: "application/json", "content-type": "application/octet-stream", "X-Project-Manifest": preuve,
                  "X-Version": v, "X-Edition": val("mj-ed"), "X-Arch": val("mj-ar"), "X-Notes": ascii(val("mj-no")) } });
            });
          }).then(function (r) {
            return r.text().then(function (t) {
              var j = null;
              try { j = t ? JSON.parse(t) : null; } catch (e) { j = null; }
              if (!r.ok) { throw new Error((j && j.error) || "HTTP " + r.status); }
              apres("versions", "ok", x.publiee);
            });
          });
        }]], b);
      },
      cle: function (b) {
        S.dialogue(x.cleT, "<p>" + x.cleX + '</p><div class="fd"><label for="mj-motif">' + x.motif + '</label><textarea id="mj-motif" rows="3"></textarea></div>',
          [[x.fermer, null, null], [x.changerB, { danger: true }, function () {
            return api("/api/v1/updates/signing-key/rotate", { methode: "POST", corps: { reason: val("mj-motif"), force: true } }).then(function (r) { apres("versions", "ok", x.cleFaite(r)); });
          }]], b);
      },
      plan: function (b, p) {
        api("/api/v1/updates/rollouts/" + encodeURIComponent(p.id)).then(function (q) {
          var cpt = Object.keys(q.counts || {}).map(function (k) { return esc(x.etatsS[k] || k) + " : " + S.nb(q.counts[k], lg); }).join(" · ");
          var lignes = (q.stations || []).map(function (s) {
            var sorte = s.state === "failed" || s.state === "rolled_back" ? "err" : s.state === "confirmed" ? "ok" : "mut";
            return '<tr><td class="m">' + S.nb(s.batch + 1, lg) + '</td><td class="m">' + esc(s.mountpoint) + "</td><td>" + S.quand(s.not_before_utc, lg) + " → " + S.quand(s.not_after_utc, lg) +
              "</td><td>" + S.etat(sorte, esc(x.etatsS[s.state] || s.state)) + '</td><td style="white-space:normal">' + esc(s.reason || "") + '</td><td class="m">' +
              (typeof s.duration_s === "number" ? S.nb(Math.round(s.duration_s), lg) + " s" : "—") + "</td><td>" + (s.reported_at ? S.quand(s.reported_at, lg) : "—") + "</td></tr>";
          });
          var boutons = [[x.fermer, null, null]];
          if (["planned", "running", "paused"].indexOf(q.state) >= 0) {
            boutons.push([x.annulerPlan, { danger: true }, function () {
              return api("/api/v1/updates/rollouts/" + encodeURIComponent(q.id) + "/cancel", { methode: "POST", corps: {} }).then(function () { apres("plans", "ok", x.planAnnule); });
            }]);
          }
          if (q.state === "paused") {
            boutons.push([x.reprendre, { plein: true }, function () {
              return api("/api/v1/updates/rollouts/" + encodeURIComponent(q.id) + "/resume", { methode: "POST", corps: {} }).then(function () { apres("plans", "ok", x.planRepris); });
            }]);
          }
          S.dialogue(esc(q.name + " · " + q.release.version + " · " + (x.etatsP[q.state] || q.state)), "<p>" + cpt + "</p>" + tableau(x.thD, lignes, 760), boutons, b);
        }, function (e) { S.annoncer("plans", "err", e.message); outils.rendre(); });
      }
    });
  }

  Vigie.page({ onglet: "serveur.html", sous: "mises-a-jour.html", titre: { fr: "Mises à jour", en: "Updates" }, charger: charger, intervalle: 30000, annonceDirecte: true,
    contenu: contenu, brancher: brancher, progressionMaj: progressionMaj });
})();
