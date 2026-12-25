// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Bases › Modération. Page remplie avec
// les données du hub :
//   GET /api/v1/bases?limit=2000           état de chaque base (cycle de vie, bases à traiter) ;
//   GET /api/v1/bases-extras               situation de l'antenne, pays (lieu, filtres) ;
//   GET /api/v1/alerts?open=true&limit=2000  alertes ouvertes (motif des bases à traiter) ;
//   GET /api/v1/watch, /api/v1/watch/bases surveillance automatique : réglages et diagnostics ;
//   GET /api/v1/network                    réseau de lignes de base (ajustement RTK) ;
//   GET /api/v1/moderation/base-rules      règles automatiques des bases, ce qu'elles retiennent,
//                                          derniers changements d'état et leur auteur (propre au
//                                          hub C, migration 0164) ;
//   PUT /api/v1/moderation/base-rules/{code}  couper ou rallumer une règle (opérateur et plus) ;
//   POST /api/v1/bases/{mp}/state, DELETE /api/v1/bases/{mp}  rétablir, changer l'état, archiver ;
//   PATCH /api/v1/watch, POST /api/v1/network/adopt  réglages de la surveillance, références ;
//   GET, PUT /api/v1/watch/uncertainty  réglage « ne peut pas juger » (éteint par défaut ; PUT : administrateur) ;
//   /api/v1/watch/bases est lu avec ?codes=1 : code et paramètres des diagnostics, traduits par messages.js.
// Fonctions ajoutées (#/bases/moderation), après
// <!-- vigie:ajouts --> : choix de la zone et changement d'état au clavier (actives, dégrader,
// quarantaine), règle à couper ou rallumer au clavier, détail des bases à traiter (score santé,
// alertes ouvertes, dernière donnée), surveillance automatique (réglages, anomalies et indices),
// réseau de lignes de base (adopter, aligner), tous les derniers changements d'état.
/* global Vigie, VB */
(function () {
  "use strict";
  var MONO = VB.MONO;
  var T = {
    fr: {
      titre: "Modération des bases",
      phrase: "Les bases à traiter et l’historique des changements d’état. Une base en quarantaine est retirée de la sourcetable et sa source est coupée.",
      cycle: "Cycle de vie", nonArchivees: function (n) { return n + (n > 1 ? " bases non archivées" : " base non archivée"); },
      etats: { validation: "En validation", active: "Active", degraded: "Dégradée", quarantine: "Quarantaine", archived: "Archivée" },
      etatsMin: { validation: "en validation", active: "active", degraded: "dégradée", quarantine: "quarantaine", archived: "archivée", regarder: "à regarder" },
      filtrer: "Filtrer", zone: "Zone", monde: "Monde", filAria: "Fil d’Ariane", motif: "Motif", situation: "Situation", tous: "Tous",
      motifs: { muette: "Muette", deplacee: "Position déplacée", hors_plaque: "Bouge autrement", altitude: "Altitude incohérente", mer: "En mer", reseau: "Réseau" },
      situations: { roof: "Toit", ground_mast: "Mât au sol", pylon: "Pylône", coast: "Littoral ou port", mountain: "Montagne", offshore: "En mer", mobile: "Mobile (navire)" },
      situationsCourt: { roof: "Toit", ground_mast: "Mât au sol", pylon: "Pylône", coast: "Littoral", mountain: "Montagne", offshore: "En mer", mobile: "Mobile" },
      sansSituation: "—",
      aTraiter: "À traiter", tetes: ["Base", "Lieu", "Situation", "État", "Motif", "Décidé par", ""],
      retablir: "Rétablir", dejaActive: "Déjà active : rien à rétablir.", archiver: "Archiver",
      demoT: "Rien à modérer en mode démonstration", demoX: "Les bases montrées ailleurs sont fictives : elles n’ont ni statut à changer ni règle. La première vraie base paraîtra ici.",
      sansT: "Aucune base", sansX: "Ce hub n’a encore aucune base : il n’y a rien à modérer. Reliez la première dans Bases › Liste et carte.", videT: "Rien à traiter", videX: "Toutes les bases sont actives, sans alerte ouverte ni règle qui les retienne.",
      videFiltreT: "Aucune base pour ce filtre", videFiltreX: "Choisissez un autre motif, une autre situation ou une zone plus large.",
      // motifs détaillés
      muetteDepuis: function (d) { return "muette depuis " + d; }, muetteRegle: "muette depuis plus de 30 min",
      deplaceeDe: function (cm) { return "position déplacée de " + cm + " cm"; },
      horsPlaque: function (v, c) { return "bouge de " + v + " mm/an autrement que " + (c === "voisines" ? "ses voisines" : "sa plaque") + " (glissement ?)"; },
      altitudeTxt: function (a, m) { return "altitude déclarée " + a + " m, mesurée " + m + " m (erreur de saisie ?)"; },
      merLieu: "Mer", merTxt: "en mer : dire si la base est fixe (plateforme) ou mobile (navire)",
      aValider: "à valider par l’équipe du réseau", miseQuar: "mise en quarantaine", degradee: "dégradée",
      auto: "automatique", equipe: "équipe du réseau",
      // règles
      regles: "Règles automatiques",
      r: {
        muette: ["Muette 30 min", "active → dégradée ; rétablie seule quand elle revient"],
        deplacee: [function (cm) { return "Position déplacée de plus de " + cm + " cm"; }],
        hors_plaque: ["Bouge autrement plus de 5 mm/an, mesuré sur 120 jours", "→ à regarder ; la base continue de diffuser"],
        altitude: ["Altitude annoncée et mesurée à plus de 50 m d’écart", "→ à regarder"],
        mobile: ["Base mobile (navire)", "→ jamais dans le VBS ni dans Ginan"],
        mer: ["Base en mer non déclarée", "→ reste en validation"]
      },
      depQuar: "→ quarantaine, en attente d’un administrateur", depDeg: "→ dégradée (quarantaine automatique éteinte)",
      depRien: "→ signalée seulement (actions automatiques éteintes)", depEteinte: "surveillance automatique éteinte : rien n’est mesuré",
      active: "activé", coupee: "coupé", regleInconnue: "État inconnu",
      historique: "Historique", derniers: "derniers changements", sansHist: "Aucun changement d’état enregistré.",
      raisons: { silent: "muette 30 min", moved: "position déplacée", restored: "revenue", corrected: "position corrigée", archive: "", manual: "" },
      // dialogues
      annuler: "Annuler", confirmer: "Confirmer",
      retablirT: function (mp) { return "Rétablir " + mp + " ?"; },
      retablirX: function (de) { return de === "validation" ? "La base est validée et passe active : elle entre dans la sourcetable." : "La base repasse active et revient dans la sourcetable."; },
      archiverT: function (mp) { return "Archiver " + mp + " ?"; },
      archiverX: "La base est retirée de la sourcetable, sa source est coupée et elle n’est plus surveillée. Une remise en service reste possible.",
      quarT: function (mp) { return "Mettre " + mp + " en quarantaine ?"; }, quarX: "La base est retirée de la sourcetable et sa source connectée est coupée.",
      etatOk: function (mp, e) { return mp + " : état « " + e + " »."; },
      regleT: function (on, n) { return (on ? "Couper la règle « " : "Rallumer la règle « ") + n + " » ?"; },
      regleX: function (on) { return on ? "Le hub n’appliquera plus cette règle. Ce qu’elle a déjà fait reste en place. C’est inscrit au journal de modération." : "Le hub appliquera de nouveau cette règle. C’est inscrit au journal de modération."; },
      couper: "Couper", rallumer: "Rallumer",
      regleOk: function (on, n) { return (on ? "Règle rallumée : " : "Règle coupée : ") + n + "."; },
      // partie ajoutée
      choix: "Zone et état d’une base", choixX: "Au clavier : la zone de la liste, puis le changement d’état d’une base (active, dégradée, quarantaine ou archivée).",
      zoneChamp: "Zone", base: "Base", nouvelEtat: "Nouvel état", appliquer: "Appliquer", fiche: "Fiche de la base",
      cibles: [["active", "Active (rétablir ou valider)"], ["degraded", "Dégradée"], ["quarantine", "Quarantaine"], ["archived", "Archivée"]],
      regleChoix: "Règle à couper ou rallumer", regleBtn: "Couper ou rallumer", reglesX: "Au clavier : l’interrupteur de chaque règle. Réservé aux opérateurs et aux administrateurs.",
      lecteur: "Lecture seule : changer un état ou une règle demande un compte d’opérateur.",
      detail: "Détail des bases à traiter", detailT: ["Base", "Score santé", "Alertes ouvertes", "Dernière donnée"], qcInactif: "QC inactif", deplus: function (n) { return "… " + n + " de plus"; },
      surv: "Surveillance automatique", survX: "Diagnostic par règles : mouvement d’antenne (PPP, RTK ou réseau), accès internet, équipement, station hors ligne ; action et avertissement du propriétaire.",
      champs: { enabled: "Surveillance active", move_warn_m: "Mouvement : avertir dès (m)", move_crit_m: "Quarantaine possible dès (m)", sustain_min: "Persistance (min)",
        auto_degrade: "Rétrograder automatiquement", auto_quarantine: "Quarantaine automatique", auto_restore: "Rétablir au retour", notify_owner: "Avertir le propriétaire",
        auto_correct: "Corriger la position automatiquement", correct_after_h: "… après (h de stabilité)" },
      enregistrer: "Enregistrer", survOk: "Surveillance automatique enregistrée.", seuilsKo: "Seuils : le seuil de quarantaine doit dépasser le seuil d’avertissement.",
      oui: "oui", non: "non", indisponible: "non disponible",
      verdicts: { ok: "conforme", moved: "antenne déplacée", network: "accès internet", equipment: "équipement", silent: "hors ligne", unknown: "inconnu", uncertain: "ne peut pas juger" },
      incertT: "Dire « ne peut pas juger » au lieu de « conforme » quand les positions ne suffisent pas",
      incertX: function (n, p) { return "Aucune position assez précise, moins de " + n + " solutions, ou solutions partagées autour du seuil (" + p + " % pour conclure). Aucune action automatique sur ces bases."; },
      incertConfT: function (on) { return on ? "Couper « ne peut pas juger » ?" : "Activer « ne peut pas juger » ?"; },
      incertConfX: function (on) { return on ? "Ces bases seront de nouveau dites « conformes ». Le diagnostic suit au prochain passage de la surveillance. C’est inscrit au journal." : "Une base sans assez de positions ne sera plus dite « conforme ». Le diagnostic suit au prochain passage de la surveillance. C’est inscrit au journal."; },
      incertOk: function (on) { return on ? "« Ne peut pas juger » activé." : "« Ne peut pas juger » coupé."; },
      incertActiver: "Activer", incertAdmin: "Ce réglage est réservé à l’administrateur.",
      incertaines: "Bases que le hub ne peut pas juger", incertainesT: ["Base", "Raison", "Depuis", "Propriétaire"],
      anomalies: "Anomalies détectées", anomaliesT: ["Base", "Diagnostic", "Cause probable", "Depuis", "Action automatique", "Propriétaire"],
      confiance: function (p) { return "confiance " + p + " %"; }, aucunProprio: "aucun", sansAnomalie: function (n) { return "Aucune anomalie détectée" + (n ? " sur " + n + (n > 1 ? " bases surveillées" : " base surveillée") : "") + "."; },
      actions: { degraded: "rétrogradée", quarantine: "mise en quarantaine", restored: "rétablie", corrected: "position corrigée" },
      indices: "Indices",
      lignes: "Réseau de lignes de base", lignesX: "Ajustement des liaisons RTK entre voisines : quelle station a bougé.",
      lignesT: ["Station", "Verdict", "Est", "Nord", "Haut", "Liaisons", "Poids", "Mis à jour"], adopter: "Adopter", aligner: "Aligner les références sur le réseau",
      sansLignes: "Aucun ajustement : activez « Contrôle RTK » sur des bases voisines (2 voisines par base ou plus).",
      netVerdicts: { moved: "déplacée", ambiguous: "ambiguë", stable: "stable" },
      autresStables: function (n) { return n + " autres stations stables."; },
      lignesNote: function (w, n) { return "Fenêtre de " + w + " min, " + n + " liaisons. Une station dont toutes les liaisons montrent le même écart a bougé ; si une seule liaison est discordante, c’est sa référence. Il faut au moins trois stations reliées pour trancher."; },
      adopterT: function (mp) { return mp ? "Adopter pour " + mp + " la position ajustée ?" : "Aligner toutes les références ?"; },
      adopterX: function (mp) { return mp ? "La position ajustée par le réseau devient la position de référence de " + mp + "." : "Les positions de référence de toutes les stations identifiables prennent la valeur ajustée par le réseau : la surveillance ne mesurera plus que les changements. À faire une fois, sur un réseau jugé sain."; },
      adoptees: function (n, ecartees) { return n + (n > 1 ? " références alignées sur le réseau." : " référence alignée sur le réseau.") + (ecartees.length ? " Non alignées, car leur référence est au repère au sol : " + ecartees.join(", ") + "." : ""); },
      tousChangements: "Derniers changements d’état", changT: ["Quand", "Base", "Changement", "Auteur"],
      erreur: "Donnée non disponible : ", regleErr: "Règles automatiques non disponibles : ",
      reserveT: "Réservé à l’équipe du réseau", reserveX: "La modération des bases (états, règles automatiques, surveillance) est faite par les opérateurs et les administrateurs du hub. L’état de votre base est sur la page Bases.", reserveLien: "Voir mes bases"
    },
    en: {
      titre: "Base moderation",
      phrase: "Bases to handle and the history of status changes. A base in quarantine is removed from the sourcetable and its source is cut.",
      cycle: "Life cycle", nonArchivees: function (n) { return n + (n === 1 ? " base not archived" : " bases not archived"); },
      etats: { validation: "Pending", active: "Active", degraded: "Degraded", quarantine: "Quarantine", archived: "Archived" },
      etatsMin: { validation: "pending", active: "active", degraded: "degraded", quarantine: "quarantine", archived: "archived", regarder: "to check" },
      filtrer: "Filter", zone: "Zone", monde: "World", filAria: "Breadcrumb", motif: "Reason", situation: "Setting", tous: "All",
      motifs: { muette: "Silent", deplacee: "Position moved", hors_plaque: "Moves otherwise", altitude: "Inconsistent altitude", mer: "At sea", reseau: "Network" },
      situations: { roof: "Roof", ground_mast: "Ground mast", pylon: "Pylon", coast: "Coast or harbour", mountain: "Mountain", offshore: "At sea", mobile: "Mobile (ship)" },
      situationsCourt: { roof: "Roof", ground_mast: "Ground mast", pylon: "Pylon", coast: "Coast", mountain: "Mountain", offshore: "At sea", mobile: "Mobile" },
      sansSituation: "—",
      aTraiter: "To handle", tetes: ["Base", "Place", "Setting", "Status", "Reason", "Decided by", ""],
      retablir: "Restore", dejaActive: "Already active: nothing to restore.", archiver: "Archive",
      demoT: "Nothing to moderate in demo mode", demoX: "The bases shown elsewhere are made up: they have no status to change and no rule. The first real base will show here.",
      sansT: "No base", sansX: "This hub has no base yet: there is nothing to moderate. Connect the first one in Bases › List and map.", videT: "Nothing to handle", videX: "Every base is active, with no open alert and no rule holding it.",
      videFiltreT: "No base for this filter", videFiltreX: "Choose another reason, another setting or a wider zone.",
      muetteDepuis: function (d) { return "silent for " + d; }, muetteRegle: "silent for more than 30 min",
      deplaceeDe: function (cm) { return "position moved by " + cm + " cm"; },
      horsPlaque: function (v, c) { return "moves " + v + " mm/yr otherwise than " + (c === "voisines" ? "its neighbours" : "its plate") + " (sliding?)"; },
      altitudeTxt: function (a, m) { return "altitude declared " + a + " m, measured " + m + " m (typing error?)"; },
      merLieu: "Sea", merTxt: "at sea: say whether the base is fixed (platform) or mobile (ship)",
      aValider: "to be validated by the network team", miseQuar: "put in quarantine", degradee: "degraded",
      auto: "automatic", equipe: "network team",
      regles: "Automatic rules",
      r: {
        muette: ["Silent 30 min", "active → degraded; restored on its own when it comes back"],
        deplacee: [function (cm) { return "Position moved by more than " + cm + " cm"; }],
        hors_plaque: ["Moves otherwise by more than 5 mm/yr, measured over 120 days", "→ to check; the base keeps broadcasting"],
        altitude: ["Declared and measured altitude more than 50 m apart", "→ to check"],
        mobile: ["Mobile base (ship)", "→ never in the VBS nor in Ginan"],
        mer: ["Undeclared base at sea", "→ stays pending"]
      },
      depQuar: "→ quarantine, waiting for an administrator", depDeg: "→ degraded (automatic quarantine turned off)",
      depRien: "→ only flagged (automatic actions turned off)", depEteinte: "automatic monitoring turned off: nothing is measured",
      active: "on", coupee: "off", regleInconnue: "Unknown state",
      historique: "History", derniers: "latest changes", sansHist: "No status change recorded.",
      raisons: { silent: "silent 30 min", moved: "position moved", restored: "came back", corrected: "position corrected", archive: "", manual: "" },
      annuler: "Cancel", confirmer: "Confirm",
      retablirT: function (mp) { return "Restore " + mp + "?"; },
      retablirX: function (de) { return de === "validation" ? "The base is validated and becomes active: it enters the sourcetable." : "The base becomes active again and returns to the sourcetable."; },
      archiverT: function (mp) { return "Archive " + mp + "?"; },
      archiverX: "The base is removed from the sourcetable, its source is cut and it is no longer monitored. It can be put back into service.",
      quarT: function (mp) { return "Put " + mp + " in quarantine?"; }, quarX: "The base is removed from the sourcetable and its connected source is cut.",
      etatOk: function (mp, e) { return mp + ": status “" + e + "”."; },
      regleT: function (on, n) { return (on ? "Turn off the rule “" : "Turn the rule “") + n + (on ? "”?" : "” back on?"); },
      regleX: function (on) { return on ? "The hub will no longer apply this rule. What it already did stays. This is written to the moderation log." : "The hub will apply this rule again. This is written to the moderation log."; },
      couper: "Turn off", rallumer: "Turn on",
      regleOk: function (on, n) { return (on ? "Rule turned back on: " : "Rule turned off: ") + n + "."; },
      choix: "Zone and status of a base", choixX: "With the keyboard: the zone of the list, then a status change for a base (active, degraded, quarantine or archived).",
      zoneChamp: "Zone", base: "Base", nouvelEtat: "New status", appliquer: "Apply", fiche: "Base page",
      cibles: [["active", "Active (restore or validate)"], ["degraded", "Degraded"], ["quarantine", "Quarantine"], ["archived", "Archived"]],
      regleChoix: "Rule to turn off or on", regleBtn: "Turn off or on", reglesX: "With the keyboard: the switch of each rule. Reserved to operators and administrators.",
      lecteur: "Read only: changing a status or a rule needs an operator account.",
      detail: "Details of the bases to handle", detailT: ["Base", "Health score", "Open alerts", "Last data"], qcInactif: "QC off", deplus: function (n) { return "… " + n + " more"; },
      surv: "Automatic monitoring", survX: "Rule-based diagnosis: antenna movement (PPP, RTK or network), internet access, equipment, station offline; action and owner warning.",
      champs: { enabled: "Monitoring on", move_warn_m: "Movement: warn from (m)", move_crit_m: "Quarantine possible from (m)", sustain_min: "Persistence (min)",
        auto_degrade: "Degrade automatically", auto_quarantine: "Automatic quarantine", auto_restore: "Restore on return", notify_owner: "Warn the owner",
        auto_correct: "Correct the position automatically", correct_after_h: "… after (h of stability)" },
      enregistrer: "Save", survOk: "Automatic monitoring saved.", seuilsKo: "Thresholds: the quarantine threshold must exceed the warning threshold.",
      oui: "yes", non: "no", indisponible: "not available",
      verdicts: { ok: "compliant", moved: "antenna moved", network: "internet access", equipment: "equipment", silent: "offline", unknown: "unknown", uncertain: "cannot judge" },
      incertT: "Say “cannot judge” instead of “compliant” when positions are not enough",
      incertX: function (n, p) { return "No position accurate enough, fewer than " + n + " solutions, or solutions split around the threshold (" + p + " % needed to conclude). No automatic action on these bases."; },
      incertConfT: function (on) { return on ? "Turn off “cannot judge”?" : "Turn on “cannot judge”?"; },
      incertConfX: function (on) { return on ? "These bases will be reported “compliant” again. The diagnosis follows at the next monitoring pass. This is written to the log." : "A base without enough positions will no longer be reported “compliant”. The diagnosis follows at the next monitoring pass. This is written to the log."; },
      incertOk: function (on) { return on ? "“Cannot judge” turned on." : "“Cannot judge” turned off."; },
      incertActiver: "Turn on", incertAdmin: "This setting is reserved for the administrator.",
      incertaines: "Bases the hub cannot judge", incertainesT: ["Base", "Reason", "Since", "Owner"],
      anomalies: "Detected anomalies", anomaliesT: ["Base", "Diagnosis", "Probable cause", "Since", "Automatic action", "Owner"],
      confiance: function (p) { return "confidence " + p + " %"; }, aucunProprio: "none", sansAnomalie: function (n) { return "No anomaly detected" + (n ? " on " + n + (n === 1 ? " monitored base" : " monitored bases") : "") + "."; },
      actions: { degraded: "degraded", quarantine: "quarantined", restored: "restored", corrected: "position corrected" },
      indices: "Evidence",
      lignes: "Baseline network", lignesX: "Adjustment of RTK links between neighbours: which station moved.",
      lignesT: ["Station", "Verdict", "East", "North", "Up", "Links", "Weight", "Updated"], adopter: "Adopt", aligner: "Align references on the network",
      sansLignes: "No adjustment: turn on “RTK check” on neighbouring bases (2 neighbours per base or more).",
      netVerdicts: { moved: "moved", ambiguous: "ambiguous", stable: "stable" },
      autresStables: function (n) { return n + " other stable stations."; },
      lignesNote: function (w, n) { return "Window of " + w + " min, " + n + " links. A station whose links all show the same offset moved; if a single link disagrees, its reference is wrong. At least three linked stations are needed to decide."; },
      adopterT: function (mp) { return mp ? "Adopt the adjusted position for " + mp + "?" : "Align all references?"; },
      adopterX: function (mp) { return mp ? "The position adjusted by the network becomes the reference position of " + mp + "." : "The reference positions of every identifiable station take the value adjusted by the network: monitoring will then only measure changes. Do it once, on a network judged healthy."; },
      adoptees: function (n, ecartees) { return n + (n === 1 ? " reference aligned on the network." : " references aligned on the network.") + (ecartees.length ? " Not aligned, because their reference is at the ground marker: " + ecartees.join(", ") + "." : ""); },
      tousChangements: "Latest status changes", changT: ["When", "Base", "Change", "By"],
      erreur: "Data not available: ", regleErr: "Automatic rules not available: ",
      reserveT: "Reserved to the network team", reserveX: "Base moderation (statuses, automatic rules, monitoring) is done by the hub operators and administrators. The status of your base is on the Bases page.", reserveLien: "See my bases"
    }
  };
  var CODES = ["muette", "deplacee", "hors_plaque", "altitude", "mobile", "mer"];
  var MOTIFS = ["muette", "deplacee", "hors_plaque", "altitude", "mer", "reseau"];
  var SITS = ["roof", "ground_mast", "pylon", "coast", "mountain", "offshore", "mobile"];
  var ORDRE = { quarantine: 0, degraded: 1, validation: 2, active: 3 };
  var CHAMPS_NUM = ["move_warn_m", "move_crit_m", "sustain_min", "correct_after_h"];
  var CHAMPS_BOOL = ["enabled", "auto_degrade", "auto_quarantine", "auto_restore", "notify_owner", "auto_correct"];

  // Choix en cours, gardés quand la page se redessine (données toutes les 30 s, largeur, langue).
  var st = { motif: "", sit: "", pays: "", base: "", etat: "active", regle: "muette", brouillon: {} };
  var CTX = { main: null, d: null, outils: null };
  var suivi = false;

  function lg() { return document.documentElement.lang === "en" ? "en" : "fr"; }
  function rendre() { if (CTX.outils) { CTX.outils.rendre(); } }
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e && e.message ? e.message : String(e) }; });
  }
  function num(v) { return v === null || v === undefined || v === "" ? null : isFinite(Number(v)) ? Number(v) : null; }
  function operateur(me) { return !!me && (me.role === "admin" || me.role === "operator"); }
  function esc(s) { return VB.esc(s); }

  function charger(api) {
    return lire(api, "/api/v1/me").then(function (me) {
      // Propriétaire d'une base : la modération est réservée à l'équipe du réseau (aucune demande de plus).
      if (me && me.role === "owner") { return { me: me, reserve: true }; }
      return chargerTout(api, me);
    });
  }
  function chargerTout(api, me) {
    return Promise.all([Promise.resolve(me), api("/api/v1/bases?limit=2000"), lire(api, "/api/v1/bases-extras"),
      lire(api, "/api/v1/alerts?open=true&limit=2000"), lire(api, "/api/v1/watch"), lire(api, "/api/v1/watch/bases?codes=1"),
      lire(api, "/api/v1/network"), lire(api, "/api/v1/moderation/base-rules"), lire(api, "/api/v1/watch/uncertainty")]).then(function (r) {
      var extras = {};
      ((r[2] && r[2].items) || []).forEach(function (e) { extras[e.mountpoint] = e; });
      var watchB = {};
      (Array.isArray(r[5]) ? r[5] : []).forEach(function (w) { watchB[w.mountpoint] = w; });
      return { me: r[0] && !r[0].erreur ? r[0] : null, bases: (r[1] && r[1].items) || [], extrasDoc: r[2] && !r[2].erreur ? r[2] : null, extras: extras,
        alertes: Array.isArray(r[3]) ? r[3] : [], alertesErr: r[3] && r[3].erreur, watch: r[4] && !r[4].erreur ? r[4] : null, watchErr: r[4] && r[4].erreur,
        watchListe: Array.isArray(r[5]) ? r[5] : [], watchB: watchB, reseau: r[6] && !r[6].erreur ? r[6] : null, reseauErr: r[6] && r[6].erreur,
        regles: r[7] && !r[7].erreur ? r[7] : null, reglesErr: r[7] && r[7].erreur, incert: r[8] && !r[8].erreur ? r[8] : null };
    });
  }

  // ---- motifs : ce qui retient chaque base (règles, surveillance, alertes ouvertes)
  function constats(d) {
    var c = {};
    ((d.regles && d.regles.findings) || []).forEach(function (f) { (c[f.mountpoint] = c[f.mountpoint] || {})[f.code] = f; });
    return c;
  }
  function silence(b) { return b.last_seen_at ? (Date.now() - Date.parse(b.last_seen_at)) / 1000 : null; }
  // [code du motif ou "", texte, date de la décision ou null]
  function motifDe(b, d, cs, t, l) {
    var f = cs[b.mountpoint] || {}, w = d.watchB[b.mountpoint];
    if (f.muette || (w && w.verdict === "silent")) {
      var s = silence(b);
      return ["muette", s !== null ? t.muetteDepuis(VB.duree(s, l)) : t.muetteRegle, f.muette ? f.muette.since : w.since];
    }
    // Une altitude incohérente (erreur de saisie) explique aussi un « déplacement » vu par la surveillance.
    if (f.altitude) { return ["altitude", t.altitudeTxt(VB.nb(num(f.altitude.declared_m) || 0, 0, l), VB.nb(num(f.altitude.measured_m) || 0, 0, l)), f.altitude.since]; }
    if (w && w.verdict === "moved") {
      var dh = num(w.evidence && w.evidence.ppp_dh_med);
      return ["deplacee", dh !== null ? t.deplaceeDe(VB.nb(dh * 100, 0, l)) : esc(w.summary || ""), w.since];
    }
    if (f.hors_plaque) { return ["hors_plaque", t.horsPlaque(VB.nb(num(f.hors_plaque.deviation_mm_yr) || 0, 1, l), f.hors_plaque.comparison), null]; }
    if (f.mer) { return ["mer", t.merTxt, f.mer.since]; }
    if (w && (w.verdict === "network" || w.verdict === "equipment")) { return ["reseau", esc(w.summary || ""), w.since]; }
    var a = d.alertes.filter(function (x) { return x.mountpoint === b.mountpoint && String(x.key || "").indexOf("base:state:") !== 0; });
    if (a.length) { return ["", esc(a[0].message || ""), a[0].opened_at]; }
    if (b.state === "validation") { return ["", t.aValider, null]; }
    if (b.state === "quarantine") { return ["", t.miseQuar, null]; }
    if (b.state === "degraded") { return ["", t.degradee, null]; }
    return null;
  }
  function aTraiter(d, t, l) {
    var cs = constats(d);
    return d.bases.filter(function (b) { return b.state !== "archived" && ORDRE[b.state] !== undefined; }).map(function (b) {
      var m = motifDe(b, d, cs, t, l);
      return m ? { b: b, m: m } : null;
    }).filter(Boolean).sort(function (a, z) { return (ORDRE[a.b.state] - ORDRE[z.b.state]) || (a.b.mountpoint < z.b.mountpoint ? -1 : 1); });
  }
  function dansZone(b) { return !st.pays || b.country === st.pays || ((CTX.d && CTX.d.extras[b.mountpoint] || {}).country || {}).id === st.pays; }
  function situationDe(d, mp) { return (d.extras[mp] || {}).situation || ""; }
  function garde(x, d) {
    return dansZone(x.b) && (!st.motif || x.m[0] === st.motif) && (!st.sit || situationDe(d, x.b.mountpoint) === st.sit);
  }
  function nomPays(d, id) {
    var it = d.bases.map(function (b) { return d.extras[b.mountpoint]; }).find(function (e) { return e && e.country && e.country.id === id; });
    return it ? it.country.name : id;
  }
  function lieu(d, b) {
    // Hors de toute frontière (constat « mer » du hub) : « Mer » ; sinon le code pays de la base.
    var e = d.extras[b.mountpoint] || {}, mer = ((d.regles && d.regles.findings) || []).some(function (f) { return f.mountpoint === b.mountpoint && f.code === "mer"; });
    var p = e.country ? e.country.name : mer ? T[lg()].merLieu : b.country || "";
    var nom = b.identifier && b.identifier !== b.mountpoint ? b.identifier : "";
    return esc([nom, p].filter(Boolean).join(" · ")) || "—";
  }
  function auteur(by, t) {
    if (!by) { return ""; }
    if (by === "operator") { return t.equipe; }
    if (by === "watch" || by === "regles" || by === "hub") { return t.auto; }
    return esc(by);
  }
  function decide(d, x, t, l) {
    var dec = (d.regles && d.regles.decisions || {})[x.b.mountpoint];
    if (dec && (x.b.state !== "active" || dec.to === "active")) { return auteur(dec.by, t) + ", " + VB.quand(dec.at, l); }
    if (x.m[2]) { return t.auto + ", " + VB.quand(x.m[2], l); }
    return "—";
  }
  function pillEtat(x, t) {
    var s = x.b.state;
    if (s === "quarantine") { return VB.pill("err", t.etatsMin.quarantine); }
    if (s === "active") { return VB.pill("warn", t.etatsMin.regarder); }
    return VB.pill("warn", t.etatsMin[s] || esc(s));
  }

  // ---- panneaux de base
  // Mode démonstration : les bases fictives des autres pages n’arrivent pas ici ; ni « aucune base », ni zéro.
  function enDemo(d) { return !d.bases.length && Vigie.demo(); }
  function cycle(t, d, l) {
    var n = { validation: 0, active: 0, degraded: 0, quarantine: 0, archived: 0 };
    d.bases.forEach(function (b) { if (n[b.state] !== undefined) { n[b.state]++; } });
    var coul = { validation: "var(--warnt)", active: "var(--okt)", degraded: "var(--warnt)", quarantine: "var(--errt)", archived: "var(--ink2)" };
    var blocs = ["validation", "active", "degraded", "quarantine", "archived"].map(function (k) {
      return '<span style="display:flex;flex-direction:column;gap:2px;padding:10px 14px;border-radius:12px;background:var(--p2);min-width:110px"><span style="font-size:12.5px;color:var(--mut)">' + t.etats[k] +
        '</span><span style="font-family:' + MONO + ";font-size:20px;color:" + coul[k] + '">' + (enDemo(d) ? "—" : VB.nb(n[k], 0, l)) + "</span></span>";
    }).join('<span aria-hidden="true" style="color:var(--mut)">→</span>');
    var total = d.bases.length - n.archived;
    return VB.card("sliders", t.cycle, enDemo(d) ? "—" : t.nonArchivees(VB.nb(total, 0, l)), '<div style="display:flex;gap:8px;flex-wrap:wrap;align-items:center">' + blocs + "</div>", "c12");
  }
  function filtrer(t, d, todo) {
    var zone = st.pays ? VB.on(function () { st.pays = ""; rendre(); }) + VB.fil([[t.monde, ""], [esc(nomPays(d, st.pays)), null]], t.filAria) : VB.fil([[t.monde, null]], t.filAria);
    var dz = todo.filter(function (x) { return dansZone(x.b) && (!st.sit || situationDe(d, x.b.mountpoint) === st.sit); });
    var motifs = [["", t.tous, dz.length, !st.motif]].concat(MOTIFS.map(function (k) {
      return [k, t.motifs[k], dz.filter(function (x) { return x.m[0] === k; }).length, st.motif === k];
    }));
    var pm = motifs.map(function (p) { VB.on(function () { st.motif = p[0]; rendre(); }); return [p[0], p[1], VB.nb(p[2], 0, lg()), p[3]]; });
    var par = (d.extrasDoc && d.extrasDoc.by_situation) || {};
    var sits = SITS.filter(function (k) { return num(par[k]) > 0; }).map(function (k) {
      VB.on(function () { st.sit = st.sit === k ? "" : k; rendre(); });
      return [k, t.situations[k], VB.nb(num(par[k]), 0, lg()), st.sit === k];
    });
    return VB.card("search", t.filtrer, null, VB.frow(t.zone, zone) + VB.frow(t.motif, VB.puces(pm, t.motif)) + (sits.length ? VB.frow(t.situation, VB.puces(sits, t.situation)) : ""), "c12")
      .replace(/<span style="margin-left:auto[^"]*"><\/span><\/div>/, "</div>");
  }
  function liste(t, d, l, todo, op) {
    var vus = todo.filter(function (x) { return garde(x, d); });
    var corps;
    if (!todo.length) {
      corps = enDemo(d) ? VB.vide("vide", t.demoT, t.demoX) : !d.bases.length ? VB.vide("vide", t.sansT, t.sansX) : VB.vide("vide", t.videT, t.videX);
    } else if (!vus.length) {
      corps = VB.vide("vide", t.videFiltreT, t.videFiltreX);
    } else if (VB.tel()) {
      corps = vus.map(function (x) {
        var sit = situationDe(d, x.b.mountpoint);
        return VB.ligneTel('<span style="font-family:' + MONO + '">' + esc(x.b.mountpoint) + "</span> " + lieu(d, x.b), pillEtat(x, t),
          [sit ? t.situationsCourt[sit] : "", x.m[1], decide(d, x, t, l)].filter(function (v) { return v && v !== "—"; }).join(" · "));
      }).join("");
    } else {
      corps = VB.tableau(t.tetes, vus.map(function (x) {
        var sit = situationDe(d, x.b.mountpoint), mp = x.b.mountpoint;
        var actions = "";
        if (op) {
          actions = '<span style="display:flex;gap:8px;flex-wrap:wrap">' +
            VB.on(x.b.state === "active" ? null : function () { retablir(mp, x.b.state); }) + VB.btn(t.retablir, "", false, x.b.state === "active" ? ' disabled title="' + esc(t.dejaActive) + '"' : "") +
            VB.on(function () { archiver(mp); }) + VB.btn(t.archiver, "") + "</span>";
        }
        return '<tr><td class="m">' + esc(mp) + "</td><td>" + lieu(d, x.b) + "</td><td>" + (sit ? t.situationsCourt[sit] : t.sansSituation) + "</td><td>" + pillEtat(x, t) +
          '</td><td style="white-space:normal">' + x.m[1] + "</td><td>" + decide(d, x, t, l) + "</td><td>" + actions + "</td></tr>";
      }), 1040);
    }
    return VB.card("warn", t.aTraiter, VB.nb(vus.length, 0, l), corps, "c12");
  }
  // Avec attrs (opérateur) : un vrai bouton (role=switch : clic, Espace, Entrée) ; sinon une image de l'état.
  function interrupteur(on, label, t, attrs) {
    if (typeof on !== "boolean") { return '<span data-regle-inconnue>' + t.regleInconnue + "</span>"; }
    var nom = esc(label) + (lg() === "en" ? ": " : " : ") + (on ? t.active : t.coupee);
    var st = "position:relative;display:inline-block;width:38px;height:22px;border-radius:11px;flex:none;" + "background:" + (on ? "var(--ok)" : "var(--line)");
    var rond = '"><span style="position:absolute;top:3px;left:' + (on ? 19 : 3) + "px;width:16px;height:16px;border-radius:50%;background:" + (on ? "var(--bg)" : "var(--mut)") + '"></span>';
    return attrs ? '<button type="button" role="switch" aria-checked="' + !!on + '" aria-label="' + nom + '"' + attrs + ' style="' + st + ";border:0;padding:0;cursor:pointer" + rond + "</button>"
      : '<span role="img" aria-label="' + nom + '" style="' + st + rond + "</span>";
  }
  function etatRegles(d) {
    // Le hub applique déjà les valeurs par défaut avant de renvoyer toutes les règles.
    // Une réponse absente ou partielle ne permet pas de déduire leur état.
    var on = {};
    if (d.regles && Array.isArray(d.regles.rules)) {
      d.regles.rules.forEach(function (r) {
        if (r && CODES.indexOf(r.code) !== -1 && typeof r.enabled === "boolean") { on[r.code] = r.enabled; }
      });
    }
    return on;
  }
  function texteRegle(code, d, t, l) {
    if (code !== "deplacee") { return t.r[code]; }
    var c = (d.watch && d.watch.config) || {};
    var q = !!c.auto_quarantine, seuil = num(q ? c.move_crit_m : c.move_warn_m);
    var titre = t.r.deplacee[0](seuil === null ? "—" : VB.nb(seuil * 100, 0, l));
    var sous = !d.watch ? t.indisponible : c.enabled === false ? t.depEteinte : q ? t.depQuar : c.auto_degrade ? t.depDeg : t.depRien;
    return [titre, sous];
  }
  function regles(t, d, l, op) {
    var on = etatRegles(d);
    var corps = d.regles ? "" : VB.msg("err", esc(t.regleErr + (d.reglesErr || "")));
    corps += CODES.map(function (c) {
      var r = texteRegle(c, d, t, l);
      return '<div style="display:flex;justify-content:space-between;gap:14px;align-items:center;padding:11px 0;border-top:1px solid var(--line)"><span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:14px">' + r[0] +
        '</span><span style="font-size:12.5px;color:var(--mut)">' + r[1] + "</span></span>" + interrupteur(on[c], r[0], t, op && d.regles ? ' data-bm-regle="' + c + '"' : "") + "</div>";
    }).join("");
    return VB.card("check", t.regles, VB.nouveau(l), corps, "c6");
  }
  function evrow(quand, txt, genre, qui) {
    var col = { ok: "var(--ok)", warn: "var(--warn)", err: "var(--err)", mut: "var(--mut)" }[genre], ic = { ok: "check", warn: "warn", err: "stop", mut: "clock" }[genre];
    var tc = { ok: "var(--okt)", warn: "var(--warnt)", err: "var(--errt)", mut: "var(--mut)" }[genre];
    return '<div style="display:flex;gap:14px;padding:12px 0;border-top:1px solid var(--line)"><span style="font-family:' + MONO + ';font-size:12.5px;color:var(--mut);flex:0 0 52px;padding-top:2px">' + quand + "</span>" +
      '<span style="color:' + tc + ';display:flex;padding-top:1px">' + VB.ico(ic, 18, col, "1.9") + '</span><div style="flex:1;min-width:0;display:flex;flex-direction:column;gap:2px"><span style="font-size:14px;line-height:1.5;color:var(--ink)">' + txt +
      "</span>" + (qui ? '<span style="font-size:12px;color:var(--mut)">' + qui + "</span>" : "") + "</div></div>";
  }
  var GENRE = { degraded: "warn", quarantine: "err", active: "ok", validation: "mut", archived: "mut" };
  function changement(e, t, sansNom) {
    var r = t.raisons[e.reason] || "";
    return (sansNom ? "" : esc(e.mountpoint) + (lg() === "en" ? ": " : " : ")) + (t.etatsMin[e.from] || esc(e.from || "?")) + " → " + (t.etatsMin[e.to] || esc(e.to || "?")) + (r ? " (" + r + ")" : "") + ".";
  }
  function historique(t, d, l) {
    var h = ((d.regles && d.regles.history) || []).slice(0, 6);
    var corps = h.length ? h.map(function (e) { return evrow(VB.quand(e.at, l), changement(e, t), GENRE[e.to] || "mut", auteur(e.by, t)); }).join("")
      : d.regles ? '<p style="margin:0;font-size:13.5px;color:var(--mut)">' + t.sansHist + "</p>" : VB.msg("err", esc(t.regleErr + (d.reglesErr || "")));
    return VB.card("clock", t.historique, t.derniers, corps, "c6");
  }

  // ---- partie ajoutée
  function choix(t, d, op) {
    var pays = {};
    d.bases.forEach(function (b) { var e = d.extras[b.mountpoint]; if (e && e.country) { pays[e.country.id] = e.country.name; } else if (b.country) { pays[b.country] = pays[b.country] || b.country; } });
    var ids = Object.keys(pays).sort(function (a, z) { return pays[a] < pays[z] ? -1 : 1; });
    var x = '<p style="margin:0 0 12px;font-size:13.5px;color:var(--mut)">' + t.choixX + "</p>" +
      VB.champ("bm-zone", t.zoneChamp, { options: [["", t.monde]].concat(ids.map(function (k) { return [k, esc(pays[k])]; })), valeur: st.pays });
    var actives = d.bases.filter(function (b) { return b.state !== "archived"; }).sort(function (a, z) { return a.mountpoint < z.mountpoint ? -1 : 1; });
    if (op) {
      x += VB.champ("bm-base", t.base, { options: actives.map(function (b) { return [b.mountpoint, esc(b.mountpoint) + " — " + (t.etatsMin[b.state] || esc(b.state))]; }), valeur: st.base }) +
        VB.champ("bm-etat", t.nouvelEtat, { options: t.cibles, valeur: st.etat }) +
        '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:12px">' + VB.btn(t.appliquer, "check", true, ' id="bm-appliquer"') + "</div>";
    } else {
      x += VB.msg("mut", t.lecteur);
    }
    return '<section class="p c6">' + VB.tete("sliders", t.choix, "") + x + "</section>";
  }
  function reglesClavier(t, d, l, op) {
    var on = etatRegles(d);
    var disponibles = CODES.filter(function (c) { return typeof on[c] === "boolean"; });
    var x = '<p style="margin:0 0 12px;font-size:13.5px;color:var(--mut)">' + t.reglesX + "</p>";
    if (op && disponibles.length) {
      x += VB.champ("bm-regle", t.regleChoix, { options: disponibles.map(function (c) { return [c, texteRegle(c, d, t, l)[0] + " — " + (on[c] ? t.active : t.coupee)]; }), valeur: st.regle }) +
        '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:12px">' + VB.btn(t.regleBtn, "power", false, ' id="bm-regle-btn"') + "</div>";
    } else if (!op) {
      x += VB.msg("mut", t.lecteur);
    } else {
      x += VB.msg("err", esc(t.regleErr + (d.reglesErr || t.regleInconnue)));
    }
    return '<section class="p c6">' + VB.tete("power", t.regles, "") + x + "</section>";
  }
  function detail(t, d, l, todo) {
    var vus = todo.filter(function (x) { return garde(x, d); });
    if (!vus.length) { return ""; }
    var lignes = vus.map(function (x) {
      var b = x.b, al = d.alertes.filter(function (a) { return a.mountpoint === b.mountpoint && String(a.key || "").indexOf("base:state:") !== 0; });
      // Base muette (règle du hub, 5 minutes sans donnée) : « sans objet », jamais un score actuel.
      var so = VB.scoreSansObjet(b, l, null);
      var score = so ? '<span data-score="sans-objet">' + so.court + '</span><div style="font-family:inherit;font-size:12px;color:var(--mut);white-space:normal">' + so.detail + (so.dernier ? " · " + so.dernier : "") + "</div>"
        : b.qc_enabled || num(b.health_score) !== null ? (num(b.health_score) === null ? "—" : VB.nb(num(b.health_score), 0, l)) : t.qcInactif;
      return '<tr><td class="m"><a href="base.html#' + encodeURIComponent(b.mountpoint) + '">' + esc(b.mountpoint) + '</a></td><td class="m">' + score + '</td><td style="white-space:normal">' +
        (al.slice(0, 3).map(function (a) { return esc(a.message); }).join("<br>") + (al.length > 3 ? "<br>" + t.deplus(al.length - 3) : "") || "—") + "</td><td>" + VB.quand(b.last_seen_at, l, true) + "</td></tr>";
    });
    return '<section class="p c12">' + VB.tete("list", t.detail, VB.nb(vus.length, 0, l)) + VB.tableau(t.detailT, lignes, 720) + "</section>";
  }
  function surveillance(t, d, l, op) {
    var x = '<p style="margin:0 0 12px;font-size:13.5px;color:var(--mut)">' + t.survX + "</p>";
    if (!d.watch) {
      x += VB.msg("err", esc(t.erreur + (d.watchErr || "")));
    } else {
      var c = d.watch.config || {};
      if (op) {
        var b = st.brouillon;
        x += CHAMPS_BOOL.map(function (k) { return VB.caseACocher("bw-" + k, t.champs[k], k in b ? b[k] : !!c[k]); }).join("") +
          CHAMPS_NUM.map(function (k) { return VB.champ("bw-" + k, t.champs[k], { type: "number", mode: "decimal", valeur: k in b ? b[k] : c[k] }); }).join("") +
          '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:12px">' + VB.btn(t.enregistrer, "check", true, ' id="bw-enregistrer"') + "</div>";
      } else {
        x += CHAMPS_BOOL.map(function (k) { return VB.kv(t.champs[k], c[k] ? t.oui : t.non); }).join("") +
          CHAMPS_NUM.map(function (k) { return VB.kv(t.champs[k], num(c[k]) === null ? "—" : VB.nb(num(c[k]), k === "sustain_min" ? 0 : 3, l)); }).join("");
      }
    }
    // « Ne peut pas juger » (propre au hub C, éteint par défaut) : interrupteur pour l'administrateur.
    var inc = d.incert || {}, incOn = typeof inc.enabled === "boolean" ? inc.enabled : undefined;
    var admin = !!d.me && d.me.role === "admin";
    x += '<div style="display:flex;justify-content:space-between;gap:14px;align-items:center;padding:11px 0;margin-top:12px;border-top:1px solid var(--line)"><span style="display:flex;flex-direction:column;gap:2px"><span style="font-size:14px">' + t.incertT +
      '</span><span style="font-size:12.5px;color:var(--mut)">' + t.incertX(num(inc.min_solutions) === null ? 3 : num(inc.min_solutions), VB.nb((num(inc.min_share) === null ? 0.8 : num(inc.min_share)) * 100, 0, l)) + "</span>" +
      (admin ? "" : '<span id="bw-incertain-admin" style="font-size:12.5px;color:var(--mut)">' + t.incertAdmin + "</span>") + "</span>" +
      interrupteur(incOn, t.incertT, t, admin && incOn !== undefined ? ' id="bw-incertain"' : "") + "</div>";
    var cnt = (d.watch && d.watch.counts) || {};
    var droite = Object.keys(t.verdicts).filter(function (k) { return num(cnt[k]) > 0; }).map(function (k) { return t.verdicts[k] + " " + VB.nb(num(cnt[k]), 0, l); }).join(" · ");
    return '<section class="p c12">' + VB.tete("eye", t.surv, droite) + x + "</section>";
  }
  function indices(e, t, l) {
    if (!e) { return ""; }
    var r = [];
    if (num(e.ppp_n) > 0) { r.push((e.pos_source || "PPP") + " : " + VB.nb(num(e.ppp_n), 0, l) + " sol., " + VB.nb(num(e.ppp_dh_med), 3, l) + " m (H) / " + VB.nb(num(e.ppp_du_med), 3, l) + " m (V)"); }
    if (num(e.pos1005_dev_m) !== null) { r.push("RTCM 1005 : " + VB.nb(num(e.pos1005_dev_m), 2, l) + " m"); }
    if (num(e.reconnects_1h) > 0) { r.push(VB.nb(num(e.reconnects_1h), 0, l) + (lg() === "en" ? " connections in 1 h" : " connexions en 1 h")); }
    if (num(e.latency_ms) !== null) { r.push((lg() === "en" ? "latency " : "latence ") + VB.nb(num(e.latency_ms), 0, l) + " ms"); }
    if (num(e.crc_ratio) !== null) { r.push("CRC " + VB.nb(num(e.crc_ratio) * 100, 2, l) + " %"); }
    if (num(e.sats) !== null) { r.push(VB.nb(num(e.sats), 0, l) + " sat."); }
    if (num(e.silent_s) !== null) { r.push((lg() === "en" ? "last data " : "dernière donnée ") + VB.duree(num(e.silent_s), l)); }
    return r.length ? '<span style="display:block;font-size:12.5px;color:var(--mut)">' + t.indices + " : " + esc(r.join(" · ")) + "</span>" : "";
  }
  // Diagnostic dans la langue affichée : code et paramètres joints par le hub (?codes=1), traduits
  // par vigie/messages.js ; sans code, code inconnu ou catalogue absent : le texte du hub.
  function raison(w, l) {
    var M = window.VigieMessages, x = w.summary || "";
    return M && w.summary_code ? M.texte(x, w.summary_code, w.summary_params, l) : x;
  }
  function anomalies(t, d, l) {
    var a = d.watchListe.filter(function (w) { return w.verdict !== "ok" && w.verdict !== "uncertain"; });
    var corps = a.length ? VB.tableau(t.anomaliesT, a.map(function (w) {
      var act = w.last_action ? (t.actions[w.last_action] || esc(w.last_action)) + ", " + VB.quand(w.action_at, l) : "—";
      return '<tr><td class="m">' + esc(w.mountpoint) + "<br>" + (t.etatsMin[w.state] || esc(w.state)) + "</td><td>" + (t.verdicts[w.verdict] || esc(w.verdict)) + "<br>" + t.confiance(Math.round((num(w.confidence) || 0) * 100)) +
        '</td><td style="white-space:normal">' + esc(raison(w, l)) + indices(w.evidence, t, l) + "</td><td>" + VB.quand(w.since, l, true) + "</td><td>" + act + "</td><td>" + (w.owner ? esc(w.owner) : t.aucunProprio) + "</td></tr>";
    }), 960) : '<p style="margin:0;font-size:13.5px;color:var(--mut)">' + t.sansAnomalie(d.watchListe.length) + "</p>";
    return '<section class="p c12">' + VB.tete("warn", t.anomalies, VB.nb(a.length, 0, l)) + corps + "</section>";
  }
  // Bases « ne peut pas juger » : ni conformes ni en anomalie ; bloc absent s'il n'y en a aucune.
  function incertaines(t, d, l) {
    var a = d.watchListe.filter(function (w) { return w.verdict === "uncertain"; });
    if (!a.length) { return ""; }
    return '<section class="p c12">' + VB.tete("eye", t.incertaines, VB.nb(a.length, 0, l)) + VB.tableau(t.incertainesT, a.map(function (w) {
      return '<tr><td class="m">' + esc(w.mountpoint) + "<br>" + (t.etatsMin[w.state] || esc(w.state)) + '</td><td style="white-space:normal">' + esc(raison(w, l)) + indices(w.evidence, t, l) + "</td><td>" + VB.quand(w.since, l, true) +
        "</td><td>" + (w.owner ? esc(w.owner) : t.aucunProprio) + "</td></tr>";
    }), 720) + "</section>";
  }
  function decal(v, l) { return num(v) === null ? "—" : VB.nb(num(v) * 100, 1, l) + " cm"; }
  function lignesBase(t, d, l, op) {
    var x = '<p style="margin:0 0 12px;font-size:13.5px;color:var(--mut)">' + t.lignesX + "</p>";
    var sts = (d.reseau && d.reseau.stations) || [];
    if (!d.reseau) {
      x += VB.msg("err", esc(t.erreur + (d.reseauErr || "")));
    } else if (!sts.length) {
      x += '<p style="margin:0;font-size:13.5px;color:var(--mut)">' + t.sansLignes + "</p>";
    } else {
      var vus = sts.filter(function (s) { return s.verdict !== "stable"; }).concat(sts.filter(function (s) { return s.verdict === "stable"; }).slice(0, 12));
      x += VB.tableau(t.lignesT, vus.map(function (s) {
        var ad = op && s.identifiable && s.verdict !== "stable" ? " " + VB.btn(t.adopter, "", false, ' data-adopter="' + esc(s.mountpoint) + '"') : "";
        return '<tr><td class="m">' + esc(s.mountpoint) + "</td><td>" + (t.netVerdicts[s.verdict] || esc(s.verdict)) + '</td><td class="m">' + decal(s.de, l) + '</td><td class="m">' + decal(s.dn, l) +
          '</td><td class="m">' + decal(s.du, l) + '</td><td class="m">' + VB.nb(num(s.n_links) || 0, 0, l) + " (" + VB.nb(num(s.component_size) || 0, 0, l) + ')</td><td class="m">' + VB.nb(num(s.prior_weight) || 0, 2, l) +
          "</td><td>" + VB.quand(s.updated_at, l, true) + ad + "</td></tr>";
      }), 900);
      if (sts.length > vus.length) { x += '<p style="margin:8px 0 0;font-size:12.5px;color:var(--mut)">' + t.autresStables(sts.length - vus.length) + "</p>"; }
      x += '<p style="margin:8px 0 0;font-size:12.5px;color:var(--mut)">' + t.lignesNote(VB.nb(num(d.reseau.window_min) || 0, 0, l), VB.nb((d.reseau.links || []).length, 0, l)) + "</p>";
    }
    if (op && d.reseau) { x += '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:12px">' + VB.btn(t.aligner, "refresh", false, ' id="bn-aligner"') + "</div>"; }
    return '<section class="p c12">' + VB.tete("hub", t.lignes, "") + x + "</section>";
  }
  function tousChangements(t, d, l) {
    var h = (d.regles && d.regles.history) || [];
    if (!h.length) { return ""; }
    return '<section class="p c12">' + VB.tete("clock", t.tousChangements, VB.nb(h.length, 0, l)) + VB.tableau(t.changT, h.map(function (e) {
      return "<tr><td>" + VB.quand(e.at, l, true) + '</td><td class="m">' + esc(e.mountpoint) + "</td><td>" + changement(e, t, true) + "</td><td>" + (auteur(e.by, t) || "—") + "</td></tr>";
    }), 640) + "</section>";
  }

  function contenu(l, d) {
    var t = T[l], op = operateur(d.me);
    CTX.d = d;
    VB.reg();
    if (d.reserve) {
      return VB.ph(t.titre, t.phrase, "") + '<div class="g"><section class="p c12">' + VB.vide("eteint", t.reserveT, t.reserveX, VB.actionVide("bases.html", "antenna", t.reserveLien)) + "</section></div>";
    }
    var todo = aTraiter(d, t, l);
    return VB.ph(t.titre, t.phrase, "") + '<div class="g">' + cycle(t, d, l) + filtrer(t, d, todo) + liste(t, d, l, todo, op) + regles(t, d, l, op) + historique(t, d, l) + "</div>" +
      "<!-- vigie:ajouts -->" + '<div class="g">' + choix(t, d, op) + reglesClavier(t, d, l, op) + detail(t, d, l, todo) + surveillance(t, d, l, op) + anomalies(t, d, l) + incertaines(t, d, l) +
      lignesBase(t, d, l, op) + tousChangements(t, d, l) + "</div>";
  }

  // ---- actions
  function confirmer(titre, texte, bouton, fait) {
    var t = T[lg()];
    var dlg = VB.dialogue(CTX.main, titre, '<p style="margin:0 0 12px">' + texte + '</p><div id="bm-err"></div>', VB.btn(t.annuler, "", false, " data-annuler") + VB.btn(bouton, "check", true, " data-ok"));
    dlg.querySelector("[data-annuler]").addEventListener("click", VB.fermerDialogue);
    var ok = dlg.querySelector("[data-ok]");
    ok.addEventListener("click", function () {
      ok.disabled = true;
      fait().then(function (m) { VB.fermerDialogue(); if (m) { VB.annonce("ok", m); } if (CTX.outils) { CTX.outils.rafraichir(); } }, function (e) {
        ok.disabled = false;
        dlg.querySelector("#bm-err").innerHTML = VB.msg("err", esc(VB.refus(e, lg())));
      });
    });
  }
  function changerEtat(mp, etat) {
    var t = T[lg()];
    var req = etat === "archived" ? CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp), { methode: "DELETE" })
      : CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp) + "/state", { methode: "POST", corps: { state: etat } });
    return req.then(function () { return t.etatOk(mp, t.etatsMin[etat] || etat); });
  }
  function retablir(mp, de) {
    var t = T[lg()];
    confirmer(t.retablirT(mp), t.retablirX(de), t.retablir, function () { return changerEtat(mp, "active"); });
  }
  function archiver(mp) {
    var t = T[lg()];
    confirmer(t.archiverT(mp), t.archiverX, t.archiver, function () { return changerEtat(mp, "archived"); });
  }
  function basculerRegle(code) {
    var t = T[lg()], d = CTX.d, on = etatRegles(d)[code];
    if (!operateur(d.me) || typeof on !== "boolean") { return; }
    var nom = texteRegle(code, d, t, lg())[0];
    confirmer(t.regleT(on, nom), t.regleX(on), on ? t.couper : t.rallumer, function () {
      return CTX.outils.api("/api/v1/moderation/base-rules/" + encodeURIComponent(code), { methode: "PUT", corps: { enabled: !on } }).then(function (r) {
        return T[lg()].regleOk(r && r.enabled !== false, nom);
      });
    });
  }
  function adopter(mp) {
    var t = T[lg()];
    confirmer(t.adopterT(mp), t.adopterX(mp), mp ? t.adopter : t.aligner, function () {
      return CTX.outils.api("/api/v1/network/adopt", { methode: "POST", corps: mp ? { mountpoints: [mp] } : {} }).then(function (r) { return t.adoptees(num(r && r.adopted) || 0, r && Array.isArray(r.refused) ? r.refused : []); });
    });
  }

  function brancher(main, d, outils) {
    if (!suivi) { suivi = true; VB.suivreLargeur(outils.rendre); }
    CTX.main = main; CTX.d = d; CTX.outils = outils;
    VB.brancherReg(main);
    var op = operateur(d.me);
    // Interrupteurs : un clic ouvre la même confirmation que le choix dans la liste.
    if (op && d.regles) {
      main.querySelectorAll("[data-bm-regle]").forEach(function (s) {
        var code = s.getAttribute("data-bm-regle");
        s.removeAttribute("data-bm-regle");
        s.addEventListener("click", function () { basculerRegle(code); });
      });
    }
    var z = main.querySelector("#bm-zone");
    if (z) { z.addEventListener("change", function () { st.pays = z.value; rendre(); }); }
    [["#bm-base", "base"], ["#bm-etat", "etat"], ["#bm-regle", "regle"]].forEach(function (x) {
      var el = main.querySelector(x[0]);
      if (el) { el.addEventListener("change", function () { st[x[1]] = el.value; }); }
    });
    CHAMPS_BOOL.concat(CHAMPS_NUM).forEach(function (k) {
      var el = main.querySelector("#bw-" + k);
      if (el) { el.addEventListener(el.type === "checkbox" ? "change" : "input", function () { st.brouillon[k] = el.type === "checkbox" ? el.checked : el.value; }); }
    });
    var ap = main.querySelector("#bm-appliquer");
    if (ap) {
      ap.addEventListener("click", function () {
        var mp = main.querySelector("#bm-base").value, e = main.querySelector("#bm-etat").value, t = T[lg()];
        if (!mp) { return; }
        if (e === "archived") { archiver(mp); return; }
        if (e === "quarantine") { confirmer(t.quarT(mp), t.quarX, t.etats.quarantine, function () { return changerEtat(mp, e); }); return; }
        var b = d.bases.find(function (x) { return x.mountpoint === mp; });
        if (e === "active") { retablir(mp, b ? b.state : ""); return; }
        confirmer(mp + " → " + t.etatsMin[e], "", t.confirmer, function () { return changerEtat(mp, e); });
      });
    }
    var rb = main.querySelector("#bm-regle-btn");
    if (rb) { rb.addEventListener("click", function () { basculerRegle(main.querySelector("#bm-regle").value); }); }
    var bi = main.querySelector("#bw-incertain");
    if (bi) {
      bi.addEventListener("click", function () {
        var t = T[lg()], on = !!(d.incert && d.incert.enabled);
        confirmer(t.incertConfT(on), t.incertConfX(on), on ? t.couper : t.incertActiver, function () {
          return outils.api("/api/v1/watch/uncertainty", { methode: "PUT", corps: { enabled: !on } }).then(function (r) { return T[lg()].incertOk(!!(r && r.enabled)); });
        });
      });
    }
    var bw = main.querySelector("#bw-enregistrer");
    if (bw) {
      bw.addEventListener("click", function () {
        var t = T[lg()], corps = {};
        CHAMPS_BOOL.forEach(function (k) { corps[k] = !!main.querySelector("#bw-" + k).checked; });
        CHAMPS_NUM.forEach(function (k) { corps[k] = Number(main.querySelector("#bw-" + k).value); });
        corps.sustain_min = Math.round(corps.sustain_min);
        if (!(corps.move_warn_m > 0) || !(corps.move_crit_m > corps.move_warn_m)) { VB.annonce("warn", t.seuilsKo); return; }
        bw.disabled = true;
        outils.api("/api/v1/watch", { methode: "PATCH", corps: corps }).then(function () { st.brouillon = {}; VB.annonce("ok", t.survOk); outils.rafraichir(); }, function (e) {
          bw.disabled = false; VB.annonce("err", VB.refus(e, lg()));
        });
      });
    }
    main.querySelectorAll("[data-adopter]").forEach(function (b) { b.addEventListener("click", function () { adopter(b.getAttribute("data-adopter")); }); });
    var al = main.querySelector("#bn-aligner");
    if (al) { al.addEventListener("click", function () { adopter(null); }); }
  }

  Vigie.page({
    onglet: "bases.html", sous: "bases-moderation.html", titre: { fr: "Modération des bases", en: "Base moderation" }, intervalle: 30000,
    charger: charger, contenu: contenu, brancher: brancher
  });
})();
