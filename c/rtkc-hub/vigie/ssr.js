// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Calculs GNSS › Sources SSR. Page remplie avec les données du hub :
//   GET    /api/v1/ssr                     configuration, sources (état, jours relevés), état du
//                                          combiné, consommateurs, Ginan (personnel seulement) ;
//   GET    /api/v1/ssr/history?hours=24    écarts des sources au combiné, par minute (propre au hub C,
//                                          collecte « ssr_ecarts », éteinte par défaut) ;
//   POST   /api/v1/ssr/sources             « Ajouter une source » (opérateur) ;
//   PATCH  /api/v1/ssr/sources/{id}        « Modifier », « Activer »/« Désactiver », « Mêler » (poids 1),
//                                          « Saisir un autre compte » (opérateur) ;
//   DELETE /api/v1/ssr/sources/{id}        « Supprimer » (opérateur) ;
//   POST   /api/v1/ssr/sourcetable         « Lire la sourcetable » (sans identifiant, opérateur).
// Fonctions reprises (#/moteur, onglet « Sources SSR ») : liste, état, identifiants,
// contenu reçu, comparaison au combiné, jours d'écarts faibles, ajout, modification, activation,
// « Mêler », suppression, lecture d'une sourcetable. Partie ajoutée (après
// <!-- vigie:ajouts -->) : le détail de chaque source avec ses boutons, et le formulaire d'une source.
// « Compte occupé » : seulement l'état réel. Le hub ne voit pas qu'un compte est occupé
// ailleurs ; il refuse de se connecter avec un compte réservé à une autre machine
// (SSR_RESERVED_ACCOUNTS, état « reserved » écrit par gnss-ssr). Le panneau nomme ces sources, ou dit
// qu'il n'y en a aucune.
// Mode démonstration (hub sans vraie base ni caster public) : un SSR FICTIF (GET /api/v1/demo/ssr,
// routes_demo_calculs.c) remplace la vue : sources, état du combiné, écarts sur 24 h, flux (format,
// messages, débit, âge, satellites par constellation) et alertes (trou, retard) inventés. Tout est marqué
// « fictif » ; ni /api/v1/ssr ni /api/v1/ssr/history ne sont lus ; tous les boutons et champs sont
// désactivés (rien n'agit sur le vrai SSR). La page revient au vrai SSR dès que le mode s'éteint.
/* global Vigie, VR, VC */
(function () {
  "use strict";
  var ICO_CHERCHER = '<circle cx="11" cy="11" r="6.500"/><path d="m20 20-4.200-4.200"/>';
  var SERIES = [["G", ""], ["warn", "6 4"], ["E", "2 4"], ["ink2", "1 3"], ["ok", "8 3"], ["err", "3 3"]];
  var TXT = {
    fr: {
      titre: "SSR et PPP",
      phrase: "Le hub peut recevoir des corrections satellites (SSR : orbites, horloges, biais) de plusieurs fournisseurs, les comparer, les combiner et publier le résultat pour les rovers et pour le contrôle des bases.",
      ajouter: "Ajouter une source",
      combi: { publishing: "Combinaison publiée", combining: "Combinaison en cours", waiting: "Combinaison en attente", error: "Combinaison en erreur", disabled: "Combinaison désactivée",
        eteinte: "Combinaison désactivée", sansEtat: "Aucun état du combiné", ancien: "État du combiné ancien" },
      flux: "Flux publié", fluxAucun: "aucun : combinaison éteinte", melees: "Sources mêlées", sur: function (a, b) { return a + " sur " + b; }, observateur: "Observateur", age: "Âge", utilise: "Utilisé par",
      conso: function (b, r) { return b + (b > 1 ? " bases" : " base") + " en PPP · " + r + (r > 1 ? " rovers" : " rover"); },
      sources: "Sources SSR", cols: ["Source", "Caster", "Point de montage", "Groupe · priorité", "Poids", "État", "Radial", "Tangentiel", "Normal", "Horloge"],
      local: "hub local", poids: "poids ",
      etat: { desactivee: "désactivée", sansEtat: "pas d’état", ancien: "état ancien", reserved: "coupée · compte réservé", down: "coupée", error: "erreur", connecting: "connexion",
        silent: "silencieuse", stale: "périmée", eph: "éphémérides", melee: "mêlée", attente: "secours en attente", observ: function (n) { return "observateur · " + n + " j d’écarts faibles"; } },
      ecartsTel: function (mp, r, t, n, h) { return mp + " · écarts R " + r + " · T " + t + " · N " + n + " · H " + h + " cm"; },
      noteHeure: "Écarts au combiné en cm, moyenne de la dernière heure (relevé par minute du hub) ; à défaut, moyenne du jour UTC. Une source de poids 0 est un observateur : comparée, jamais mêlée.",
      noteJour: "Écarts au combiné en cm, moyenne du jour UTC (le relevé par minute est éteint). Une source de poids 0 est un observateur : comparée, jamais mêlée.",
      vide: "Aucune source SSR. Ajoutez un flux de corrections (genre SSR) et un flux d’éphémérides (genre éphémérides : le flux d’une base suffit).",
      inconnu: "L’état des calculs SSR n’a pas pu être lu.",
      courbe: "Écart tangentiel au combiné", courbeDroite: "cm, 24 heures", courbeAria: "Écart tangentiel au combiné sur 24 heures, en centimètres",
      courbeNote: function (pas, depuis) { return "Relevé par minute du hub" + (depuis ? " (allumé " + depuis + ")" : "") + ", moyenne par pas de " + pas + " ; seules les sources comparées au combiné ont une courbe."; },
      releveEteint: "Relevé des écarts éteint", releveEteintTxt: "Le hub ne garde les écarts par minute que si la collecte « Écarts des sources SSR par minute » est allumée (Système › Données gardées).",
      allumer: "Ouvrir les données gardées", rienCourbe: "Aucun écart relevé sur 24 heures : aucune source n’a été comparée au combiné.",
      compte: function (n) { return "Compte réservé : " + n; }, depuis: function (h) { return "depuis " + h; },
      compteP: "Ce compte est réservé à une autre machine (liste SSR_RESERVED_ACCOUNTS du hub). Un compte NTRIP n’accepte souvent qu’une connexion : le hub ne s’en sert donc jamais, pour ne pas couper l’autre machine.",
      faitT: "Ce que fait le hub", faitX: "Il ne se connecte pas avec ce compte et continue avec les autres sources.",
      fautT: "Ce qu’il faut faire", fautX: "Demander au fournisseur un compte propre au hub, puis le saisir ici. Le mot de passe est gardé côté serveur et jamais réaffiché.",
      autreCompte: "Saisir un autre compte", desactiver: "Désactiver la source",
      comptes: "Comptes des sources", aucunReserve: "aucun compte réservé",
      comptesP: "Un compte NTRIP n’accepte souvent qu’une connexion à la fois. Le hub refuse de se connecter avec un compte réservé à une autre machine (SSR_RESERVED_ACCOUNTS).",
      sansT: "Aucune source active", sansX: "Ajoutez une source SSR et son compte : le hub ne reçoit rien pour l’instant.", okT: "Aucune source sur un compte réservé", okX: "Toutes les sources activées peuvent se connecter avec leur compte.",
      manqueT: "Identifiants absents", manqueX: function (l) { return "Variable d’identifiants absente de l’environnement du hub pour : " + l + "."; },
      idT: "Identifiants", idX: function (a, b) { return a + " avec mot de passe enregistré, " + b + " par variable d’environnement ; aucun n’est réaffiché."; },
      // partie ajoutée
      detail: "Détail des sources", detailCols: ["Source", "Identifiants", "Reçu", "Contenu reçu", "Comparaison au combiné", ""],
      genre: { ssr: "SSR", eph: "éphémérides" },
      auth: { mdp: function (u) { return (u || "identifiant") + " · mot de passe enregistré"; }, aucun: "aucun", varOk: function (v) { return "variable " + v + " fournie"; },
        varKo: function (v) { return "variable " + v + " absente"; }, var: function (v) { return "variable " + v; } },
      recu: function (h, m, o) { return "reçu " + h + " · " + m + " messages · " + o; },
      contenu: function (st) { return st.n_sats + " satellites · orbites " + st.n_orbit + " · horloges " + st.n_clock + " · biais code " + st.n_code_bias + " · phase " + st.n_phase_bias; },
      contenuEph: function (n) { return n + " éphémérides"; }, ages: function (o, h) { return "âge de la correction la plus récente : orbite " + o + " · horloge " + h; },
      // Âges par constellation (GET /api/v1/ssr/ages, propre au hub C, éteint par défaut).
      exploit: function (u, n) { return "satellites exploitables " + u + " sur " + n; },
      parCons: function (c, u, n, med, p95, max) { return c + " " + u + "/" + n + " · horloge méd. " + med + " · p95 " + p95 + " · max " + max; },
      agesSeuils: function (o, h) { return "exploitable : orbite ≤ " + o + " s et horloge ≤ " + h + " s"; },
      agesAttente: "âges par constellation : pas encore relevés", agesVieux: function (s) { return "relevé il y a " + s + " s"; },
      agesEteint: "Âges par constellation : éteints (réglage de l’administrateur). Seul l’âge de la correction la plus récente est montré, il peut cacher des satellites périmés.",
      agesAllume: "Âges par constellation : allumés (relevés par le service SSR toutes les 10 s).",
      agesOn: "Allumer les âges par constellation", agesOff: "Éteindre les âges par constellation",
      agesMsg: { on: "Âges par constellation allumés.", off: "Âges par constellation éteints ; les relevés gardés sont effacés." },
      ids: function (p, s) { return "fournisseur " + p + " · solution " + s; }, retard: function (a, b) { return "en retard : " + a + " périmés · " + b + " remplacés par plus récent"; },
      crs: function (r, v) { return "repère annoncé " + r + " · " + v; }, crsOk: "attendu (IGS20 ≈ ITRF2020)", crsDiff: "différent : le hub suppose IGS20 (ITRF2020), vérifier le fournisseur",
      crsInc: "inconnu : le hub suppose IGS20 (ITRF2020), vérifier le fournisseur", ephSsr: function (n) { return n + " satellites SSR"; }, ephN: function (n) { return "éph. " + n; },
      rms: function (r, a, c, h) { return "RMS R " + r + " · A " + a + " · C " + c + " · horloge " + h + " cm"; },
      utilises: function (u, r) { return u + " satellites utilisés, " + r + " rejetés"; },
      jours: function (a, b, c) { return a + " jour(s) d’écarts faibles d’affilée · " + b + " sur " + c + " jour(s) relevé(s)"; }, prete: "prête à mêler",
      faibles: "écarts faibles", eleves: "écarts élevés", pasEcart: "pas encore d’écart mesuré",
      modifier: "Modifier", activer: "Activer", desact: "Désactiver", meler: "Mêler", supprimer: "Supprimer",
      lecture: "Seuls les opérateurs et les administrateurs peuvent changer les sources.",
      form: { nouv: "Ajouter une source", edit: function (n) { return "Modifier la source « " + n + " »"; }, nom: "Nom", genre: "Genre", hote: "Hôte (vide : caster local)",
        port: "Port", tls: "TLS (NTRIP chiffré, certificat vérifié)", mp: "Point de montage", user: "Identifiant", mdp: "Mot de passe", mdpInchange: "(inchangé)", groupe: "Groupe de bascule",
        prio: "Priorité (1 = principale)", env: "Variable d’identifiants (sinon)", poids: "Poids", active: "Activée", notes: "Notes",
        aideCompte: "Compte NTRIP propre au hub : un compte déjà utilisé par une autre machine (station, campagne) serait coupé chez elle dès que le hub se connecte. Les comptes réservés (SSR_RESERVED_ACCOUNTS) sont refusés. Le mot de passe est gardé côté serveur, jamais réaffiché ; vide : inchangé.",
        aideEnv: "Nom d’une variable d’environnement du service (« SSR_AUTH_… », valeur « utilisateur:motdepasse »), si le mot de passe n’est pas enregistré ici.",
        lireSt: "Lire la sourcetable", enregistrer: "Enregistrer", creer: "Ajouter la source", annuler: "Annuler" },
      st: { titre: function (n, t, h) { return n + " flux sur " + t + " dans la sourcetable de " + h; }, cols: ["Point de montage", "Identifiant", "Format", "Messages", "Accès", ""],
        choisir: "Choisir", libre: "libre", ids: "identifiants", aucun: "Aucun flux de ce genre dans la sourcetable.", hoteVide: "Indiquez d’abord l’hôte du caster SSR (vide = caster local).",
        choisi: function (m) { return "Point de montage « " + m + " » choisi."; } },
      msg: { cree: function (n, id) { return "Source « " + n + " » ajoutée (n° " + id + ") : gnss-ssr s’y connecte sous peu."; }, modifiee: "Source modifiée : gnss-ssr la relit.",
        activee: "Source activée.", desactivee: "Source désactivée.", melee: "Source mêlée à la combinaison (poids 1).", supprimee: "Source supprimée.", echec: "Échec : ",
        nom: "Nom requis.", mp: "Point de montage requis (sans espace).", env: "Nom de variable attendu : « SSR_AUTH_ » suivi de lettres, chiffres, « _ » (jamais l’identifiant lui-même).",
        port: "Port invalide (1 à 65535).", poids: "Poids : un nombre positif ou nul.", prio: "Priorité : entier de 1 à 99.", tls: "TLS : seulement pour un caster externe (hôte renseigné)." },
      melerQ: function (n) { return "Mêler la source « " + n + " » à la combinaison (poids 1) ? Ses corrections entrent dans le flux servi aux rovers. Ne le faire qu’après plusieurs jours d’écarts faibles."; },
      supprimerQ: function (n) { return "Supprimer la source « " + n + " » ? gnss-ssr cesse de la lire ; son état est effacé."; },
      // mode démonstration
      fxPhrase: "Démonstration : des corrections SSR fictives, pour montrer à quoi ressemble cette page quand le hub combine plusieurs fournisseurs.",
      fxT: "SSR fictif (mode démonstration)", fxPastille: "En marche (fictif)",
      fxP1: "Tout ce qui suit est inventé : sources, flux, écarts, alertes. Aucun flux réel n’est lu, rien n’est téléchargé (IGS, BKG, CNES…) et rien n’est écrit (ni configuration, ni caster, ni sourcetable). Les boutons et les champs sont désactivés : ils ne s’appliquent pas aux sources fictives.",
      fxReelX: "Le mode démonstration s’éteint tout seul à la première vraie base ; la page montre alors le vrai SSR.",
      fxFlux: "Flux SSR reçus", fxFluxCols: ["Source", "Point de montage", "Format et messages", "Débit", "Âge orbite · horloge", "Satellites G · E · R · C", "État"],
      fxEtat: { up: "reçu", silent: "silencieux" }, fxBits: function (v) { return v + " bit/s"; }, fxSats: function (n) { return n + " sat."; },
      fxAlertes: "Alertes des dernières 24 h", fxAlerteCols: ["Début", "Fin", "Source", "Alerte"], fxEnCours: "en cours", fxAucune: "Aucune alerte sur 24 heures.",
      fxGenre: { gap: "trou", late: "retard" },
      fxTexte: { gap: function (m) { return "aucune donnée pendant " + m + " min ; le combiné garde les autres fournisseurs"; }, late: "horloges âgées de plus de 15 s, rejetées par le combiné" }
    },
    en: {
      titre: "SSR and PPP",
      phrase: "The hub can receive satellite corrections (SSR: orbits, clocks, biases) from several providers, compare and combine them, and publish the result for rovers and for checking the bases.",
      ajouter: "Add a source",
      combi: { publishing: "Combination published", combining: "Combination running", waiting: "Combination waiting", error: "Combination in error", disabled: "Combination off",
        eteinte: "Combination off", sansEtat: "No combination state", ancien: "Combination state is old" },
      flux: "Published stream", fluxAucun: "none: combination off", melees: "Sources mixed", sur: function (a, b) { return a + " of " + b; }, observateur: "Observer", age: "Age", utilise: "Used by",
      conso: function (b, r) { return b + (b === 1 ? " base" : " bases") + " in PPP · " + r + (r === 1 ? " rover" : " rovers"); },
      sources: "SSR sources", cols: ["Source", "Caster", "Mountpoint", "Group · priority", "Weight", "Status", "Radial", "Along-track", "Cross-track", "Clock"],
      local: "local hub", poids: "weight ",
      etat: { desactivee: "disabled", sansEtat: "no status", ancien: "old status", reserved: "cut · reserved account", down: "cut", error: "error", connecting: "connecting",
        silent: "silent", stale: "stale", eph: "ephemerides", melee: "mixed", attente: "standby (failover)", observ: function (n) { return "observer · " + n + " d of low offsets"; } },
      ecartsTel: function (mp, r, t, n, h) { return mp + " · offsets R " + r + " · T " + t + " · N " + n + " · C " + h + " cm"; },
      noteHeure: "Offsets from the combination in cm, last-hour mean (the hub's per-minute record); otherwise, the UTC day mean. A weight-0 source is an observer: compared, never mixed.",
      noteJour: "Offsets from the combination in cm, UTC day mean (the per-minute record is off). A weight-0 source is an observer: compared, never mixed.",
      vide: "No SSR source. Add a corrections stream (SSR kind) and an ephemeris stream (ephemeris kind: a base's stream is enough).",
      inconnu: "The SSR processing state could not be read.",
      courbe: "Along-track offset from the combination", courbeDroite: "cm, 24 hours", courbeAria: "Along-track offset from the combination over 24 hours, in centimetres",
      courbeNote: function (pas, depuis) { return "The hub's per-minute record" + (depuis ? " (on " + depuis + ")" : "") + ", mean per " + pas + " step; only sources compared with the combination have a curve."; },
      releveEteint: "Offset record is off", releveEteintTxt: "The hub keeps per-minute offsets only when the “SSR source offsets per minute” collection is on (System › Kept data).",
      allumer: "Open kept data", rienCourbe: "No offset recorded over 24 hours: no source was compared with the combination.",
      compte: function (n) { return "Reserved account: " + n; }, depuis: function (h) { return "since " + h; },
      compteP: "This account is reserved for another machine (the hub's SSR_RESERVED_ACCOUNTS list). An NTRIP account often accepts only one connection: the hub therefore never uses it, so as not to cut the other machine.",
      faitT: "What the hub does", faitX: "It does not connect with this account and carries on with the other sources.",
      fautT: "What to do", fautX: "Ask the provider for an account just for the hub, then enter it here. The password is kept on the server and never shown again.",
      autreCompte: "Enter another account", desactiver: "Disable the source",
      comptes: "Source accounts", aucunReserve: "no reserved account",
      comptesP: "An NTRIP account often accepts only one connection at a time. The hub refuses to connect with an account reserved for another machine (SSR_RESERVED_ACCOUNTS).",
      sansT: "No active source", sansX: "Add an SSR source and its account: the hub receives nothing for now.", okT: "No source on a reserved account", okX: "Every enabled source can connect with its account.",
      manqueT: "Missing credentials", manqueX: function (l) { return "Credentials variable missing from the hub's environment for: " + l + "."; },
      idT: "Credentials", idX: function (a, b) { return a + " with a stored password, " + b + " by environment variable; none is shown again."; },
      detail: "Source details", detailCols: ["Source", "Credentials", "Received", "Content received", "Comparison with the combination", ""],
      genre: { ssr: "SSR", eph: "ephemerides" },
      auth: { mdp: function (u) { return (u || "username") + " · password stored"; }, aucun: "none", varOk: function (v) { return "variable " + v + " present"; },
        varKo: function (v) { return "variable " + v + " missing"; }, var: function (v) { return "variable " + v; } },
      recu: function (h, m, o) { return "received " + h + " · " + m + " messages · " + o; },
      contenu: function (st) { return st.n_sats + " satellites · orbits " + st.n_orbit + " · clocks " + st.n_clock + " · code biases " + st.n_code_bias + " · phase " + st.n_phase_bias; },
      contenuEph: function (n) { return n + " ephemerides"; }, ages: function (o, h) { return "newest correction age: orbit " + o + " · clock " + h; },
      exploit: function (u, n) { return "usable satellites " + u + " of " + n; },
      parCons: function (c, u, n, med, p95, max) { return c + " " + u + "/" + n + " · clock med. " + med + " · p95 " + p95 + " · max " + max; },
      agesSeuils: function (o, h) { return "usable: orbit ≤ " + o + " s and clock ≤ " + h + " s"; },
      agesAttente: "ages per constellation: not recorded yet", agesVieux: function (s) { return "recorded " + s + " s ago"; },
      agesEteint: "Ages per constellation: off (administrator setting). Only the newest correction age is shown; it can hide stale satellites.",
      agesAllume: "Ages per constellation: on (recorded by the SSR service every 10 s).",
      agesOn: "Turn on ages per constellation", agesOff: "Turn off ages per constellation",
      agesMsg: { on: "Ages per constellation turned on.", off: "Ages per constellation turned off; recorded values are erased." },
      ids: function (p, s) { return "provider " + p + " · solution " + s; }, retard: function (a, b) { return "late: " + a + " stale · " + b + " replaced by newer"; },
      crs: function (r, v) { return "announced frame " + r + " · " + v; }, crsOk: "expected (IGS20 ≈ ITRF2020)", crsDiff: "different: the hub assumes IGS20 (ITRF2020), check the provider",
      crsInc: "unknown: the hub assumes IGS20 (ITRF2020), check the provider", ephSsr: function (n) { return n + " SSR satellites"; }, ephN: function (n) { return "eph. " + n; },
      rms: function (r, a, c, h) { return "RMS R " + r + " · A " + a + " · C " + c + " · clock " + h + " cm"; },
      utilises: function (u, r) { return u + " satellites used, " + r + " rejected"; },
      jours: function (a, b, c) { return a + " day(s) of low offsets in a row · " + b + " of " + c + " day(s) recorded"; }, prete: "ready to mix",
      faibles: "low offsets", eleves: "high offsets", pasEcart: "no offset measured yet",
      modifier: "Edit", activer: "Enable", desact: "Disable", meler: "Mix", supprimer: "Delete",
      lecture: "Only operators and administrators can change sources.",
      form: { nouv: "Add a source", edit: function (n) { return "Edit the source “" + n + "”"; }, nom: "Name", genre: "Kind", hote: "Host (empty: local caster)",
        port: "Port", tls: "TLS (encrypted NTRIP, certificate checked)", mp: "Mountpoint", user: "Username", mdp: "Password", mdpInchange: "(unchanged)", groupe: "Failover group",
        prio: "Priority (1 = main)", env: "Credentials variable (otherwise)", poids: "Weight", active: "Enabled", notes: "Notes",
        aideCompte: "An NTRIP account just for the hub: an account already used by another machine (station, survey) would be cut there as soon as the hub connects. Reserved accounts (SSR_RESERVED_ACCOUNTS) are refused. The password is kept on the server, never shown again; empty: unchanged.",
        aideEnv: "Name of an environment variable of the service (“SSR_AUTH_…”, value “user:password”), if the password is not stored here.",
        lireSt: "Read the sourcetable", enregistrer: "Save", creer: "Add the source", annuler: "Cancel" },
      st: { titre: function (n, t, h) { return n + " streams of " + t + " in the sourcetable of " + h; }, cols: ["Mountpoint", "Identifier", "Format", "Messages", "Access", ""],
        choisir: "Choose", libre: "open", ids: "credentials", aucun: "No stream of this kind in the sourcetable.", hoteVide: "Enter the SSR caster host first (empty = local caster).",
        choisi: function (m) { return "Mountpoint “" + m + "” chosen."; } },
      msg: { cree: function (n, id) { return "Source “" + n + "” added (no. " + id + "): gnss-ssr connects to it shortly."; }, modifiee: "Source changed: gnss-ssr reads it again.",
        activee: "Source enabled.", desactivee: "Source disabled.", melee: "Source mixed into the combination (weight 1).", supprimee: "Source deleted.", echec: "Failed: ",
        nom: "Name required.", mp: "Mountpoint required (no space).", env: "Expected variable name: “SSR_AUTH_” followed by letters, digits, “_” (never the credentials themselves).",
        port: "Invalid port (1 to 65535).", poids: "Weight: a positive number or zero.", prio: "Priority: an integer from 1 to 99.", tls: "TLS: only for an external caster (host given)." },
      melerQ: function (n) { return "Mix the source “" + n + "” into the combination (weight 1)? Its corrections enter the stream served to rovers. Only do it after several days of low offsets."; },
      supprimerQ: function (n) { return "Delete the source “" + n + "”? gnss-ssr stops reading it; its status is erased."; },
      fxPhrase: "Demo: made-up SSR corrections, to show what this page looks like when the hub combines several providers.",
      fxT: "Made-up SSR (demo mode)", fxPastille: "Running (made-up)",
      fxP1: "Everything below is made up: sources, streams, offsets, alerts. No real stream is read, nothing is downloaded (IGS, BKG, CNES…) and nothing is written (no configuration, no caster, no sourcetable). Buttons and fields are disabled: they do not apply to made-up sources.",
      fxReelX: "The demo mode turns itself off at the first real base; the page then shows the real SSR.",
      fxFlux: "SSR streams received", fxFluxCols: ["Source", "Mountpoint", "Format and messages", "Rate", "Orbit · clock age", "Satellites G · E · R · C", "Status"],
      fxEtat: { up: "received", silent: "silent" }, fxBits: function (v) { return v + " bit/s"; }, fxSats: function (n) { return n + " sat."; },
      fxAlertes: "Alerts over the last 24 hours", fxAlerteCols: ["Start", "End", "Source", "Alert"], fxEnCours: "ongoing", fxAucune: "No alert over 24 hours.",
      fxGenre: { gap: "gap", late: "late" },
      fxTexte: { gap: function (m) { return "no data for " + m + " min; the combination keeps the other providers"; }, late: "clocks older than 15 s, rejected by the combination" }
    }
  };
  // Choix en cours : source modifiée (id), "nouvelle" (ajout) ; brouillon du formulaire ; sourcetable lue ; message.
  var nomSaisi = false, avanceOuvert = false;
  var formulaireOuvert = location.hash === "#ssr-form";
  function basesPPP(cfg,cons) {
    return cfg.ppp_mountpoint && cfg.ppp_mountpoint !== cfg.output_mountpoint ? 0 : cons.ppp_bases;
  }
  function recue(x) {
    return x.enabled && x.state && x.state.status === "up" && !ancien(x.state.updated_at);
  }
  function melee(x) { return x.kind === "ssr" && x.weight > 0 && recue(x) && x.state.active !== false; }
  VC.effetSSR = function (s,x,lg) {
    var cfg = s.config || {}, cons = s.consumers || {}, en = lg === "en";
    function T(f,e) { return en ? e : f; }
    var l = s.sources || [], min = cfg.min_providers;
    var n = l.filter(function (a) { return a !== x && melee(a); }).length;
    var effet;
    if (x && !x.enabled) { return ""; }
    if (x && x.kind === "ssr" && !x.weight) { effet = T("Elle est seulement comparée.","It is only compared."); }
    else if (x && !recue(x)) { effet = T("Cette source est déjà en panne.","This source is already down."); }
    else if (!cfg.enabled || s.state && s.state.status === "error") { effet = T("Le flux est déjà arrêté.","The stream is already stopped."); }
    else if (x && x.kind === "eph") {
      effet = l.some(function (a) { return a !== x && a.kind === "eph" && recue(a); }) ?
        T("Les autres éphémérides restent disponibles.","Other ephemerides remain available.") :
        T("C’est la dernière source d’éphémérides : le flux s’arrêtera.","This is the last ephemeris source: the stream will stop.");
    } else if (x && x.failover_group && l.some(function (a) {
      return a !== x && a.kind === "ssr" && a.failover_group === x.failover_group && a.weight > 0 && recue(a) && a.state.active === false;
    })) { effet = T("Une source en attente prendra le relais.","A standby source will take over."); }
    else if (x && !Number.isFinite(min)) { effet = T("Effet inconnu : minimum non lu.","Unknown effect: minimum not read."); }
    else if (!x || n < min) { effet = T("Le flux s’arrêtera.","The stream will stop."); }
    else if (n === min) { effet = T("Le flux continuera, juste au minimum.","The stream will continue at the minimum."); }
    else { effet = T("Le flux continuera au-dessus du minimum.","The stream will continue above the minimum."); }
    return effet + " " + T("Fournisseurs restants ","Remaining providers ") + n + " · minimum " + VC.chiffre(min,lg) +
      " · " + VC.chiffre(cons.sessions,lg) + " rovers · " + VC.chiffre(basesPPP(cfg,cons),lg) + " bases PPP.";
  };
  var choix = "nouvelle", brouillon = null, sourcetable = null, message = null;

  // Âges par constellation de la dernière lecture (null : route absente ou mode démonstration).
  var AGES = null;
  function ancien(iso) { var s = VC.secondes(iso); return s !== null && s > 300; }
  function etatSource(x, t) {
    var st = x.state;
    if (!x.enabled) { return ["mut", t.etat.desactivee]; }
    if (!st || !st.status) { return ["warn", t.etat.sansEtat]; }
    if (ancien(st.updated_at)) { return ["warn", t.etat.ancien]; }
    if (st.status === "reserved") { return ["warn", t.etat.reserved]; }
    if (st.status === "down") { return ["err", t.etat.down]; }
    if (st.status === "error") { return ["err", t.etat.error]; }
    if (st.status === "connecting") { return ["warn", t.etat.connecting]; }
    if (st.status === "stale") { return ["warn", t.etat.stale]; }
    if (st.status === "silent") { return ["warn", t.etat.silent]; }
    if (st.status !== "up") { return ["warn", t.etat.sansEtat]; }
    if (x.kind === "eph") { return ["ok", t.etat.eph]; }
    if (!(Number(x.weight) > 0)) { return ["ok", t.etat.observ(VC.affilee(x.daily))]; }
    if (st.active === false) { return ["ok", t.etat.attente]; }
    return ["ok", t.etat.melee];
  }
  function etatCombi(d, t) {
    var cfg = d.ssr.config || {}, c = d.ssr.state;
    if (!cfg.enabled) { return ["mut", t.combi.eteinte]; }
    if (!c) { return ["warn", t.combi.sansEtat]; }
    if (ancien(c.updated_at)) { return ["warn", t.combi.ancien]; }
    var s = { publishing: "ok", combining: "ok", waiting: "warn", error: "err", disabled: "mut" }[c.status] || "warn";
    return [s, t.combi[c.status] || Vigie.esc(c.status)];
  }
  // Écarts d'une source (m) : moyenne de la dernière heure du relevé par minute ; à défaut, moyenne du
  // jour UTC (rms_mean de sources[].daily) ; sinon rien.
  function ecarts(x, hist) {
    var h = hist && Array.isArray(hist.sources) ? hist.sources.find(function (s) { return s.source_id === x.id; }) : null;
    var lim = Date.now() - 3600000, som = [0, 0, 0, 0], n = 0;
    (h && Array.isArray(h.points) ? h.points : []).forEach(function (p) {
      var at = new Date(p.at).getTime(), k = Number(p.n) || 0;
      if (!(at >= lim && at <= Date.now()) || !(k > 0) ||
          ![p.radial,p.along,p.cross,p.clock].every(Number.isFinite)) { return; }
      ["radial", "along", "cross", "clock"].forEach(function (c, i) { som[i] += Number(p[c]) * k; });
      n += k;
    });
    if (n) { return som.map(function (v) { return v / n; }); }
    var j = Array.isArray(x.daily) ? x.daily.find(function (y) { return String(y.day).slice(0, 10) === VC.aujourdhui(); }) : null;
    if (j && Array.isArray(j.rms_mean) && j.rms_mean.length === 4 && j.rms_mean.every(function (v) { return typeof v === "number"; })) { return j.rms_mean; }
    return null;
  }
  function caster(x, t) { return x.host ? Vigie.esc(x.host) + ":" + (x.port || (x.tls ? 443 : 2101)) : t.local; }
  function groupe(x) { return x.kind === "ssr" ? Vigie.esc(x.failover_group || "#" + x.id) + " · " + Vigie.esc(String(x.priority)) : "—"; }

  // ---- courbe : écart tangentiel par source (GET /ssr/history?hours=24), y = 170 − v/haut × 160.
  function courbe(lg, t, d) {
    var h = d.hist, l = h && Array.isArray(h.sources) ? h.sources.filter(function (s) { return Array.isArray(s.points) && s.points.length; }) : [];
    if (!h) { return VR.inconnu(lg, t.inconnu); }
    if (!h.enabled && !l.length) {
      return VR.vide("coupe", t.releveEteint, t.releveEteintTxt, d.me && d.me.role === "admin" ? { texte: t.allumer, href: "systeme-donnees.html", icone: "fleche" } : null);
    }
    if (!l.length) { return VR.vide("vide", VR.VIDE_TXT[lg].rien, t.rienCourbe); }
    var debut = new Date(h.from).getTime(), duree = (Number(h.hours) || 24) * 3600000, fin = debut + duree;
    var max = 0;
    l.forEach(function (s) { s.points.forEach(function (p) { max = Math.max(max, Math.abs(Number(p.along) || 0) * 100); }); });
    var haut = Math.max(2, Math.ceil(max / 2) * 2);
    var pas = (Number(h.step_s) || 60) * 1000;
    var leg = "", traits = "";
    l.forEach(function (s, i) {
      var st = SERIES[i % SERIES.length], dPath = "", prec = null;
      s.points.forEach(function (p) {
        var at = new Date(p.at).getTime();
        var x = Math.max(0, Math.min(1000, (at - debut) / duree * 1000)), y = 170 - Math.min(haut, Math.abs(Number(p.along) || 0) * 100) / haut * 160;
        dPath += (prec === null || at - prec > 2 * pas ? (dPath ? " M" : "M") : " L") + x.toFixed(1) + " " + y.toFixed(1);
        prec = at;
      });
      leg += '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke-width="2.5" stroke-dasharray="' +
        st[1] + '" style="stroke:var(--' + st[0] + ')"/></svg>' + Vigie.esc(s.name || "#" + s.source_id) + "</span>";
      traits += '<path d="' + dPath + '" fill="none" stroke-width="2.2" stroke-dasharray="' + st[1] + '" vector-effect="non-scaling-stroke" style="stroke:var(--' + st[0] + ')"/>';
    });
    var axe = [0, 1, 2, 3, 4].map(function (k) { return "<span>" + VR.moment(new Date(Math.min(fin, debut + k * duree / 4)).toISOString(), lg) + "</span>"; }).join("");
    var pasTxt = h.step_s >= 3600 ? (h.step_s / 3600) + " h" : (h.step_s / 60) + " min";
    return '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">' + leg + "</div>" +
      '<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;' + VR.MONO + ';font-size:11px;color:var(--mut);padding:4px 0;min-width:22px;text-align:right"><span>' +
      haut + "</span><span>" + haut / 2 + '</span><span>0</span></div><div style="flex:1;min-width:0"><svg role="img" aria-label="' + t.courbeAria +
      '" viewBox="0 0 1000 180" preserveAspectRatio="none" class="draw" style="width:100%;height:180px;display:block"><path d="M0 10.0H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>' +
      '<path d="M0 90.0H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/><path d="M0 170.0H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>' + traits +
      '</svg></div></div><div style="display:flex;justify-content:space-between;' + VR.MONO + ';font-size:11px;color:var(--mut);padding:6px 0 0 30px">' + axe + "</div>" +
      '<p style="margin:10px 0 0;font-size:13px;color:var(--ink2)">' + t.courbeNote(pasTxt, h.since ? VR.moment(h.since, lg) : null) + "</p>";
  }

  // ---- panneau des comptes
  function comptes(lg, t, d, op) {
    var l = d.ssr.sources || [];
    var res = l.filter(function (x) { return x.enabled && x.state && x.state.status === "reserved"; });
    if (res.length) {
      var x = res[0];
      return '<section class="p c5">' + VR.tete("alerte", t.compte(Vigie.esc(x.name) + (res.length > 1 ? " (+" + (res.length - 1) + ")" : "")), x.state.since ? t.depuis(VR.moment(x.state.since, lg)) : null) +
        '<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:var(--ink2)">' + t.compteP + "</p>" + VC.constat("ok", t.faitT, t.faitX) + VC.constat("warn", t.fautT, t.fautX) +
        (op ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.bouton(t.autreCompte, { attrs: ' id="ssr-autre-compte" data-id="' + x.id + '"' }) +
          VR.bouton(t.desactiver, { attrs: ' id="ssr-desactiver" data-id="' + x.id + '"' }) + "</div>" : "") + "</section>";
    }
    var manque = l.filter(function (x) { return x.enabled && x.auth_present === false; });
    var mdp = l.filter(function (x) { return x.has_password; }).length, env = l.filter(function (x) { return !x.has_password && x.auth_env; }).length;
    return '<section class="p c5">' + VR.tete("alerte", t.comptes, t.aucunReserve) + '<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:var(--ink2)">' + t.comptesP + "</p>" +
      (l.some(function (x) { return x.enabled; }) ? VC.constat("ok", t.okT, t.okX) : VC.constat("warn", t.sansT, t.sansX)) + (manque.length ? VC.constat("warn", t.manqueT, t.manqueX(manque.map(function (x) { return Vigie.esc(x.name); }).join(", "))) :
        l.length ? VC.constat("ok", t.idT, t.idX(mdp, env)) : "") + "</section>";
  }

  // ---- partie ajoutée : détail des sources et formulaire
  function authTxt(x, t) {
    var v = String(x.auth_env || "").trim();
    if (x.has_password) { return t.auth.mdp(Vigie.esc(x.username)); }
    if (!v) { return t.auth.aucun; }
    if (x.auth_present === true) { return t.auth.varOk(Vigie.esc(v)); }
    if (x.auth_present === false) { return t.auth.varKo(Vigie.esc(v)); }
    return t.auth.var(Vigie.esc(v));
  }
  function agesTxt(x, t, lg) {
    if (!AGES || !AGES.enabled || x.kind !== "ssr") { return ""; }
    var a = (AGES.sources || []).find(function (y) { return y.source_id === x.id; });
    if (!a || !a.ages || !a.ages.total) { return "<br>" + VR.petitMut(t.agesAttente); }
    var s = function (v) { return typeof v === "number" ? VR.nombre(v, lg, 1) + " s" : VC.chiffre(null,lg); }, n = function (v) { return VC.chiffre(v,lg); };
    var tot = a.ages.total, cons = a.ages.constellations || {};
    // Ordre des constellations du codec (GPS, GLONASS, Galileo, BeiDou, QZSS, SBAS, NavIC) : le JSONB du hub trie ses clés.
    var ordre = ["G", "R", "E", "C", "J", "S", "I"], cles = Object.keys(cons).sort(function (u, v) {
      var iu = ordre.indexOf(u), iv = ordre.indexOf(v);
      return (iu < 0 ? 99 : iu) - (iv < 0 ? 99 : iv) || (u < v ? -1 : u > v ? 1 : 0);
    });
    var o = "<br>" + t.exploit(n(tot.usable), n(tot.satellites)) + cles.map(function (k) {
      var g = cons[k], h = g.clock || {};
      return "<br>" + t.parCons(Vigie.esc(k), n(g.usable), n(g.satellites), s(h.median_s), s(h.p95_s), s(h.max_s));
    }).join("");
    if (a.ages.thresholds) { o += "<br>" + VR.petitMut(t.agesSeuils(VR.nombre(a.ages.thresholds.orbit_s, lg), VR.nombre(a.ages.thresholds.clock_s, lg))); }
    if (Number(a.record_age_s) > 30) { o += "<br>" + VR.petitMut(t.agesVieux(n(Math.round(a.record_age_s)))); }
    return o;
  }
  function contenuTxt(x, t, lg) {
    var st = x.state, n = function (v) { return VC.chiffre(v,lg); };
    if (!st || !x.enabled) { return VC.chiffre(null,lg); }
    if (x.kind === "eph") { return t.contenuEph(n(st.n_eph)) + (Number(st.n_sats) ? "<br>" + t.ephSsr(n(st.n_sats)) : ""); }
    var o = t.contenu({ n_sats: n(st.n_sats), n_orbit: n(st.n_orbit), n_clock: n(st.n_clock), n_code_bias: n(st.n_code_bias), n_phase_bias: n(st.n_phase_bias) }) +
      (Number(st.n_eph) ? " · " + t.ephN(n(st.n_eph)) : "");
    var s = function (v) { return typeof v === "number" ? VR.nombre(v, lg) + " s" : VC.chiffre(null,lg); };
    o += "<br>" + t.ages(s(st.age_orbit_s), s(st.age_clock_s));
    o += agesTxt(x, t, lg);
    if (typeof st.provider_id === "number" || typeof st.solution_id === "number") { o += "<br>" + t.ids(Vigie.esc(String(st.provider_id === undefined || st.provider_id === null ? "—" : st.provider_id)), Vigie.esc(String(st.solution_id === undefined || st.solution_id === null ? "—" : st.solution_id))); }
    if (st.crs_announced) { o += "<br>" + t.crs(Vigie.esc(st.crs_announced), st.crs_check === "ok" ? t.crsOk : st.crs_check === "different" ? t.crsDiff : t.crsInc); }
    if (Number(st.stale_rejected) || Number(st.older_ignored)) { o += "<br>" + t.retard(n(st.stale_rejected), n(st.older_ignored)); }
    return o;
  }
  function comparaisonTxt(x, t, lg) {
    var st = x.state;
    if (!st || !x.enabled) { return VC.chiffre(null,lg); }
    var rms = Array.isArray(st.rms) && st.rms.length === 4 && st.rms.every(function (v) { return typeof v === "number"; }) ? st.rms : null, o = [];
    var offs = Array.isArray(st.clock_offset) ? st.clock_offset.filter(function (c) { return c && typeof c.m === "number"; }) : [];
    if (offs.length) { o.push(offs.map(function (c) { return Vigie.esc(c.sys) + " " + (c.m > 0 ? "+" : "") + VR.nombre(c.m, lg, 3) + " m"; }).join(" · ")); }
    if (rms) { o.push(t.rms(VC.cm(rms[0], lg), VC.cm(rms[1], lg), VC.cm(rms[2], lg), VC.cm(rms[3], lg))); }
    if (typeof st.n_used === "number") { o.push(t.utilises(VR.nombre(st.n_used, lg), VC.chiffre(st.n_rejected,lg))); }
    if (x.kind === "ssr" && !(Number(x.weight) > 0)) {
      if (!rms || !(Number(st.n_used) > 0)) { o.push(t.pasEcart); }
      else { o.push(rms.every(function (v, i) { return Math.abs(v) <= VC.SEUILS[i]; }) ? t.faibles : t.eleves); }
      var days = Array.isArray(x.daily) ? x.daily : [];
      if (days.length) {
        var a = VC.affilee(days);
        o.push(t.jours(a, days.filter(VC.jourBon).length, days.length) + (a >= VC.JOURS_MELER ? " · " + t.prete : ""));
      }
    }
    return o.length ? o.join("<br>") : "—";
  }
  function actions(x, t) {
    return '<span style="display:flex;gap:8px;flex-wrap:wrap">' + VR.bouton(t.modifier, { attrs: ' data-ssr="modifier" data-id="' + x.id + '"' }) +
      VR.bouton(x.enabled ? t.desact : t.activer, { attrs: ' data-ssr="activer" data-id="' + x.id + '"' }) +
      (x.kind === "ssr" && !(Number(x.weight) > 0) ? VR.bouton(t.meler, { attrs: (VC.affilee(x.daily || []) < VC.JOURS_MELER ? " disabled" : "") + ' data-ssr="meler" data-id="' + x.id + '"' }) : "") +
      VR.bouton(t.supprimer, { attrs: ' data-ssr="supprimer" data-id="' + x.id + '"' }) + "</span>";
  }
  function carteSource(x,lg,t,d,op) {
    var en = lg === "en", etat = etatSource(x,t), st = x.state || {}, esc = Vigie.esc;
    var couleur = !x.enabled ? "non" : etat[0] !== "ok" ? "arr" : x.weight === 0 && x.kind === "ssr" ? "obs" : "ok";
    var recu = t.recu(st.last_rx_at ? VR.moment(st.last_rx_at,lg) : VC.chiffre(null,lg), VC.chiffre(st.messages,lg),
      Number.isFinite(st.bytes) ? VR.octets(st.bytes,lg) : VC.chiffre(null,lg));
    var cli = VC.inter("src-"+x.id,x.enabled,x.name,{gris:!op}).replace(" data-sw=", ' data-ssr="activer" data-id="' + Number(x.id) + '" data-sw=');
    var ec = ecarts(x,d.hist) || [null,null,null,null];
    var axes = en ? ["Radial","Along-track","Cross-track","Clock"] : ["Radial","Tangentiel","Normal","Horloge"];
    var signal = etat[1];
    if (etat[0]==="ok" && x.enabled && st.active!==false) {
      if (x.kind==="ssr" && ec.every(Number.isFinite)) {
        signal += ec.every(function (v,i) {return Math.abs(v)<VC.SEUILS[i];}) ?
          (en?" · low offsets":" · écarts faibles"):(en?" · high offsets":" · écarts élevés");
      }
      if (st.last_rx_at) { signal += " · " + VC.ilya(st.last_rx_at,lg); }
    }
    var infos = ['<span class="src-hote">'+caster(x,t)+'</span>', '<span class="src-groupe">'+groupe(x)+'</span>',
      authTxt(x,t),comparaisonTxt(x,t,lg),esc(st.detail || ""),esc(x.notes || ""), d.hist?.enabled?t.noteHeure:t.noteJour];
    var id = "ssr-source-"+Number(x.id);
    return '<li class="bs e-' + couleur + '"><div class="bh"><span class="ei">' + VR.ico(VC.IC.ssr) +
      '</span><div class="bt"><b>' + esc(x.name) + '</b> · <span class="src-mp">' + esc(x.mountpoint) + '</span><br>' + VR.point(etat[0],signal) +
      '</div><span class="mp">' + t.poids + (Number.isFinite(x.weight) ? String(x.weight).replace(".",en?".":",") : VC.chiffre(null,lg)) + '</span><span class="sw">' + cli + '</span>' +
      '<button class="chb" aria-controls="' + id + '" aria-expanded="' + !!developpes[id] + '" aria-label="' + esc(x.name) +
      '"><span class="ch"></span></button></div><div class="bd" id="' + id + '"' + (developpes[id] ? "" : " hidden") +
      '><div class="deux"><dl><dt>' + (en ? "Received"  : "Réception") + '</dt><dd>' + recu + '</dd><dt>' + (en ? "Content" : "Contenu") +
      '</dt><dd>' + contenuTxt(x,t,lg) + '</dd></dl><div class="ecs">' + axes.map(function (a,i) {
        var largeur = Number.isFinite(ec[i]) ? Math.min(100, Math.abs(ec[i])/VC.SEUILS[i]*80) : 0;
        return '<div><span>' + a + '</span><i><u style="width:' + largeur + '%"></u></i><b>' +
          (Number.isFinite(ec[i]) ? VC.cm(ec[i],lg)+" cm" : "—") + '</b></div>';
      }).join("") + '<small>' + (en?"Line: limit in cm":"Trait de limite en cm") + " · " +
        VC.SEUILS.map(function (v) {return VC.cm(v,lg);}).join(" / ") + "</small></div></div>" + VC.pli(id+"-info",en ? "Technical details" : "Détails techniques","",infos.filter(Boolean).join("<br>")) +
      (op || d.demoSsr ? actions(x,t) : "") + "</div></li>";
  }
  var developpes = Object.create(null);
  var champ = VC.champ;
  function coche(id, libelle, on) {
    return '<label style="display:flex;align-items:center;gap:8px;font-size:14px;min-height:44px"><input type="checkbox" id="' + id + '"' + (on ? " checked" : "") + ">" + libelle + "</label>";
  }
  function formulaire(lg, t, d) {
    var l = d.ssr.sources || [], x = choix === "nouvelle" ? null : l.find(function (y) { return y.id === choix; });
    var f = t.form, s = brouillon || (x ? { name: x.name, kind: x.kind, host: x.host || "", port: x.port === null || x.port === undefined ? "" : String(x.port), tls: !!x.tls, mountpoint: x.mountpoint,
      username: x.username || "", failover_group: x.failover_group || "", priority: String(x.priority === undefined || x.priority === null ? 1 : x.priority), auth_env: x.auth_env || "",
      weight: String(x.weight === undefined || x.weight === null ? 1 : x.weight), enabled: x.enabled !== false, notes: x.notes || "" } :
      { name: "", kind: "ssr", host: "", port: "", tls: false, mountpoint: "", username: "", failover_group: "", priority: "1", auth_env: "", weight: "0", enabled: true, notes: "" });
    var genre = '<div class="fd"><label for="ssr-f-genre">' + f.genre + '</label><select id="ssr-f-genre">' + ["ssr", "eph"].map(function (k) {
      return '<option value="' + k + '"' + (s.kind === k ? " selected" : "") + ">" + t.genre[k] + "</option>";
    }).join("") + "</select></div>";
    var champs = '<div class="fg fg3">' + genre +
      champ("ssr-f-hote",f.hote,s.host,{attrs:' maxlength="200" autocomplete="off"'}) +
      champ("ssr-f-port",f.port,s.port,{attrs:' type="number" min="1" max="65535" step="1"'}) +
      champ("ssr-f-mp",f.mp,s.mountpoint,{attrs:' maxlength="100" autocomplete="off"'+(d.mps && !s.host?' list="ssr-mps"':"")}) +
      champ("ssr-f-user",f.user,s.username,{attrs:' maxlength="64" autocomplete="off"'}) +
      '<div>'+champ("ssr-f-mdp",f.mdp,"",{attrs:' type="password" maxlength="128" autocomplete="new-password"'+
        (x && x.has_password ? ' placeholder="'+f.mdpInchange+'"' : "")}) +
      (x ? '<small>'+(lg==="en"?"Leave empty to keep it.":"Laissez vide pour le conserver.")+'</small>' : "")+'</div>' +
      coche("ssr-f-tls",f.tls,s.tls)+"</div>";
    var avance = '<details id="ssr-f-avance" class="plus"'+(avanceOuvert?" open":"")+'><summary>'+
      (lg==="en"?"Advanced":"Avancé")+'</summary><div class="fg fg3">'+
      champ("ssr-f-nom",f.nom,s.name,{attrs:' maxlength="64" autocomplete="off"'}) +
      champ("ssr-f-groupe",f.groupe,s.failover_group,{attrs:' maxlength="32" autocomplete="off"'}) +
      champ("ssr-f-prio",f.prio,s.priority,{attrs:' type="number" min="1" max="99" step="1"'}) +
      champ("ssr-f-poids",f.poids,s.weight,{attrs:' type="number" min="0" step="any"'}) +
      champ("ssr-f-env",f.env,s.auth_env,{attrs:' maxlength="64" autocomplete="off"'}) +
      champ("ssr-f-notes",f.notes,s.notes,{attrs:' maxlength="200"'}) +
      coche("ssr-f-active",f.active,s.enabled)+"</div>";
    var aide = VC.note(f.aideCompte, { taille: "13px", ligne: "1.5" }) + VC.note(f.aideEnv, { taille: "13px", ligne: "1.5" });
    var st = "";
    if (sourcetable) {
      var want = s.kind === "eph" ? ["eph", "obs"] : ["ssr"];
      var ls = (sourcetable.streams || []).filter(function (y) { return want.indexOf(y.category) >= 0; });
      st = '<div id="ssr-st" style="margin-top:14px">' + VC.note(t.st.titre(ls.length, sourcetable.total, Vigie.esc(sourcetable.host) + ":" + sourcetable.port), { marge: "0 0 8px" }) +
        (ls.length ? '<div class="tbl"><table style="min-width:640px"><thead><tr>' + t.st.cols.map(function (c) { return "<th>" + c + "</th>"; }).join("") + "</tr></thead><tbody>" +
          ls.map(function (y) {
            return '<tr><td class="m">' + Vigie.esc(y.mountpoint) + "</td><td>" + Vigie.esc(y.identifier || "") + "</td><td>" + Vigie.esc(y.format || "") + '</td><td style="white-space:normal">' +
              Vigie.esc(y.messages || "") + "</td><td>" + (y.authentication === "B" || y.authentication === "D" ? t.st.ids : t.st.libre) + "</td><td>" +
              VR.bouton(t.st.choisir, { attrs: ' data-ssr="choisir-mp" data-mp="' + Vigie.esc(y.mountpoint) + '"' }) + "</td></tr>";
          }).join("") + "</tbody></table></div>" : VC.note(t.st.aucun, { marge: "0" })) + "</div>";
    }
    var boutons = '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.bouton(x ? f.enregistrer : f.creer, { primaire: true, icone: "enregistrer", attrs: ' id="ssr-f-ok"' }) +
      VR.bouton(f.lireSt, { icone: ICO_CHERCHER, attrs: ' id="ssr-f-st"' }) + VR.bouton(f.annuler, { attrs: ' id="ssr-f-annuler"' }) + "</div>";
    var dl = d.mps ? '<datalist id="ssr-mps">' + d.mps.map(function (m) { return '<option value="' + Vigie.esc(m) + '">'; }).join("") + "</datalist>" : "";
    return '<section class="p c12" id="ssr-form">' + VR.tete("reglages", x ? f.edit(Vigie.esc(x.name)) : f.nouv) + champs + avance + aide + "</details>" + boutons + st + dl + "</section>";
  }

  // ---- mode démonstration : flux et alertes inventés (GET /api/v1/demo/ssr : streams, alerts)
  function fluxFictifs(lg, t, x) {
    var l = Array.isArray(x.streams) ? x.streams.filter(function (f) { return f.kind === "ssr"; }) : [];
    var sec = function (v) { return typeof v === "number" ? VR.nombre(v, lg) + " s" : VC.chiffre(null,lg); };
    var sats = function (f) { var s = f.sats_by_system || {}; return ["G", "E", "R", "C"].map(function (k) { return VR.nombre(Number(s[k]) || 0, lg); }).join(" · "); };
    var etat = function (f) { return VR.point(f.status === "up" ? "ok" : "err", t.fxEtat[f.status] || Vigie.esc(f.status)); };
    var msgs = function (f) { return Vigie.esc(f.format || "") + "<br>" + VR.petitMut((f.messages || []).map(Vigie.esc).join("<br>")); };
    var corps = VR.tel() ? l.map(function (f) {
      return VR.ligneTel(Vigie.esc(f.mountpoint), etat(f), Vigie.esc(f.name) + " · " + Vigie.esc(f.format || "") + " · " + t.fxBits(VR.nombre(Number(f.bitrate_bps) || 0, lg)) + "<br>" +
        sec(f.age_orbit_s) + " · " + sec(f.age_clock_s) + " · G E R C " + sats(f));
    }).join("") : '<div class="tbl"><table style="min-width:1040px"><thead><tr>' + t.fxFluxCols.map(function (c) { return "<th>" + c + "</th>"; }).join("") + "</tr></thead><tbody>" +
      l.map(function (f) {
        return '<tr data-calculs="flux"><td style="white-space:normal">' + Vigie.esc(f.name) + '</td><td class="m">' + Vigie.esc(f.mountpoint) + '</td><td style="white-space:normal">' + msgs(f) +
          '</td><td class="m">' + t.fxBits(VR.nombre(Number(f.bitrate_bps) || 0, lg)) + '</td><td class="m">' + sec(f.age_orbit_s) + " · " + sec(f.age_clock_s) + '</td><td class="m">' + sats(f) +
          "</td><td>" + etat(f) + "</td></tr>";
      }).join("") + "</tbody></table></div>";
    return '<section class="p c12" data-calculs="flux">' + VR.tete("caster", t.fxFlux, VR.nombre(l.length, lg)) + corps + "</section>";
  }
  function alertesFictives(lg, t, x) {
    var l = Array.isArray(x.alerts) ? x.alerts : [];
    var txt = function (a) {
      var min = Math.round(((a.to ? new Date(a.to).getTime() : Date.now()) - new Date(a.from).getTime()) / 60000);
      return '<b style="font-weight:600">' + (t.fxGenre[a.kind] || Vigie.esc(a.kind)) + "</b> · " + (a.kind === "gap" ? t.fxTexte.gap(Math.max(0, min)) : t.fxTexte.late);
    };
    var fin = function (a) { return a.ongoing ? VR.point("err", t.fxEnCours) : VR.moment(a.to, lg); };
    var corps = !l.length ? VC.note(t.fxAucune, { marge: "0" }) : VR.tel() ? l.map(function (a) {
      return VR.ligneTel(Vigie.esc(a.mountpoint), fin(a), VR.moment(a.from, lg) + " · " + txt(a));
    }).join("") : '<div class="tbl" style="max-height:340px;overflow-y:auto"><table style="min-width:720px"><thead><tr>' + t.fxAlerteCols.map(function (c) { return "<th>" + c + "</th>"; }).join("") +
      "</tr></thead><tbody>" + l.map(function (a) {
        return '<tr data-calculs="alerte" data-genre="' + Vigie.esc(a.kind) + '"><td class="m">' + VR.moment(a.from, lg) + "</td><td>" + fin(a) + '</td><td class="m">' + Vigie.esc(a.mountpoint) +
          '</td><td style="white-space:normal">' + txt(a) + "</td></tr>";
      }).join("") + "</tbody></table></div>";
    return '<section class="p c12" data-calculs="alertes">' + VR.tete("alerte", t.fxAlertes, VR.nombre(l.length, lg)) + corps + "</section>";
  }

  Vigie.page({
    onglet: "caster.html", sous: "ssr.html", demo: true,
    titre: { fr: "SSR et PPP", en: "SSR and PPP" },
    intervalle: 10000,
    eteints: function (d) { return d ? VR.eteints(d.vbs) : null; },
    charger: function (api) {
      // Mode démonstration montré : le SSR fictif, et rien du vrai SSR n'est lu.
      return Promise.all([VR.lire(api, "/api/v1/me"), VC.lireDemo(api,"ssr"), VR.lireVbs(api)]).then(function (r0) {
        if (VC.demoActif(r0[1])) { return { me: r0[0], ssr: r0[1].ssr, hist: r0[1].history, vbs: r0[2], mps: null, demoSsr: r0[1] }; }
        return Promise.all([r0[0], VR.lire(api, "/api/v1/ssr"), VR.lire(api, "/api/v1/ssr/history?hours=24"), r0[2], VR.lire(api, "/api/v1/ssr/ages"), !r0[1]]);
      }).then(function (r) {
        if (!Array.isArray(r)) { return r; }
        var d = { demoIllisible:r[5], me: r[0], ssr: r[1], hist: r[2], vbs: r[3], mps: null, ages: r[4] && typeof r[4].enabled === "boolean" ? r[4] : null };
        if (!VC.operateur(d.me)) { return d; }
        return VR.lire(api, "/api/v1/bases?limit=2000").then(function (b) {
          d.mps = b && Array.isArray(b.items) ? b.items.map(function (x) { return x.mountpoint; }) : null;
          return d;
        });
      });
    },
    contenu: function (lg, d) {
      var t = TXT[lg], op = VC.operateur(d.me), tel = VR.tel(), fx = !!d.demoSsr;
      AGES = fx ? null : d.ages || null;
      var actionsTete = op ? VR.bouton(t.ajouter, { icone: "plus", attrs: ' id="ssr-ajouter"' }) : "";
      // La vue fictive entière est rendue en lecture seule après assemblage.
      var haut = VR.ph(t.titre, lg === "en" ? "Which satellite corrections the hub receives and what it publishes." : "Quelles corrections satellites le hub reçoit, et ce qu’il en publie.", "") + (message && !fx ? VR.message(message.sorte, message.texte) : "") + VC.onglets(lg, 0);
      if (d.demoIllisible) { haut += VC.avisLecture(lg); }
      if (!d.ssr) { return haut + '<div class="g"><section class="p c12">' + VR.inconnu(lg, t.inconnu) + "</section></div>"; }
      var cfg = d.ssr.config || {}, l = d.ssr.sources || [], c = d.ssr.state, cons = d.ssr.consumers || {};
      var ssrL = l.filter(function (x) { return x.kind === "ssr"; });
      var melees = ssrL.filter(function (x) { return x.enabled && Number(x.weight) > 0; });
      var obs = ssrL.filter(function (x) { return x.enabled && !(Number(x.weight) > 0); });
      var e = etatCombi(d, t), en = lg === "en";
      var actifs = melees.filter(function (x) { return x.state && x.state.status === "up" && x.state.active !== false && !ancien(x.state.updated_at); });
      var absent = actifs.length < cfg.min_providers;
      var tard = c && c.last_combined_at && VC.secondes(c.last_combined_at) > 300;
      var resume = !cfg.enabled ? (en ? "Combined stream off." : "Flux combiné éteint.") :
        tard ? (en ? "No SSR output for " : "Le flux SSR ne sort plus depuis ") + Math.floor(VC.secondes(c.last_combined_at)/60) + " min." :
        e[0] === "ok" && c.last_combined_at ? (en ? "SSR stream is flowing." : "Le flux SSR sort.") : e[1];
      if (!l.length) {
        return haut + '<section class="p neuf"><span class="pi k-ssr">' + VR.ico(VC.IC.ssr) + '</span><h2>' +
          (en ? "No SSR source" : "Aucune source SSR") + '</h2><p>' + t.vide + '</p><p>' + (cfg.enabled ? e[1] : t.combi.eteinte) + '</p>' + actionsTete +
          (op && formulaireOuvert ? formulaire(lg,t,d) : "") +
          VC.pli("ssr-ecarts",t.courbe,t.courbeDroite,courbe(lg,t,d))+'</section>';
      }
      var pannes = melees.filter(function (x) { return !recue(x); });
      var reservee = pannes.find(function (x) { return x.state?.status === "reserved" && !ancien(x.state.updated_at); });
      var sansEph = !l.some(function (x) { return x.kind === "eph" && recue(x); });
      var diagnostic = pannes.map(function (x) {
        return Vigie.esc(x.name) + " · " + etatSource(x,t)[1] + ".";
      });
      if (sansEph) { diagnostic.push(T("Aucune éphéméride reçue.","No ephemerides received.")); }
      if (absent || pannes.length) {
        diagnostic.push(T("Il reste ","There are ") + actifs.length +
          (actifs.length===1 ? T(" source"," source") : " sources") +
          T(", il en faut ",", required ") + VC.chiffre(cfg.min_providers,lg) + ".");
      }
      if (absent || tard || e[0]==="err") {
        if (!diagnostic.length) { diagnostic.push(T("Cause inconnue.","Unknown cause.")); }
        var nbPPP = basesPPP(cfg,cons);
        diagnostic.push(VC.chiffre(cons.sessions,lg) + (cons.sessions===1?" rover":" rovers") +
          T(" et "," and ") + VC.chiffre(nbPPP,lg) + (nbPPP===1?T(" base PPP"," PPP base"):T(" bases PPP"," PPP bases")) +
          (tard ? T(" ne reçoivent plus ces corrections."," no longer receive these corrections.") :
            T(" utilisent ce flux."," use this stream.")));
      }
      var accord=actifs.length>1&&actifs.every(function(x) {
        var valeurs=ecarts(x,d.hist);
        return valeurs && valeurs.every(function(v,i){return Number.isFinite(v)&&Math.abs(v)<VC.SEUILS[i];});
      });
      var info = actifs.length + (actifs.length===1 ? T(" source mêlée"," source mixed") : T(" sources mêlées"," sources mixed")) +
        (accord?T(" et d’accord entre elles"," and in agreement"):"")+".";
      if (c && c.last_combined_at) {info += T(" Dernier calcul "," Last computation ")+VC.ilya(c.last_combined_at,lg)+".";}
      if (!absent && !tard && e[0]!=="err") { diagnostic.unshift(info); }
      var niveau = !cfg.enabled ? "mut" : tard || e[0]==="err" ? "err" :
        absent || sansEph || pannes.length ? "warn" : e[0];
      var reprendre = op && !fx && reservee ? VR.bouton(T("Donner un autre compte à ","Use another account for ") +
        Vigie.esc(reservee.name),{attrs:' id="ssr-compte-reserve" data-id="'+Number(reservee.id)+'"'}) : "";
      haut += VC.verdict(niveau,resume,!cfg.enabled ?
        T("Aucun flux combiné demandé.","No combined stream requested.") : diagnostic.join(" ") + (reprendre?" "+reprendre:""));
      if (!op) { haut += VC.note(en ? "Operators only." : "Réservé aux opérateurs."); }
      var age = c && c.last_combined_at ? (VC.secondes(c.last_combined_at) < 120 ? VC.secondes(c.last_combined_at) + " s" : VC.ilya(c.last_combined_at, lg)) : "—";
      function usage(icone,nombre,nom,url) {
        return '<li><span class="ri n">'+VR.ico(icone,{taille:20})+'</span><span><b>'+VC.chiffre(nombre,lg)+'</b> '+nom+
          '</span><a class="li" href="'+url+'">'+T("Voir","See")+VR.ico(VR.I.fleche,{taille:15})+'</a></li>';
      }
      var clients = '<h3 class="grp">'+T("Qui s’en sert","Who uses it")+'</h3><ul class="lst qui">'+
        usage(VR.I.base,basesPPP(cfg,cons),T("bases contrôlées par satellite","bases checked by satellite"),"positions.html")+
        usage(VR.I.rover||VR.I.caster,cons.sessions,T("rovers en ligne","connected rovers"),"sessions.html")+"</ul>";
      function T(fr,anglais) { return en ? anglais : fr; }
      var sources = '<section class="p c7" id="ssr-detail">' + VR.tete("caster",T("Ce que le hub reçoit","What the hub receives"),
        l.filter(recue).length + T(" sur "," of ") + l.length) +
        '<ul class="bsl reception">' + l.map(function (x) { return carteSource(x,lg,t,d,op && !fx); }).join("") + '</ul>' +
        (op ? VC.acts(actionsTete) : VC.note(t.lecture)) + (op && (formulaireOuvert || fx) ? formulaire(lg,t,d) : "") +
        VC.pli("ssr-comptes",t.comptes,T("accès aux fournisseurs","provider access"),comptes(lg,t,d,op && !fx)) + '</section>';
      var sortie = '<section class="p c5 moy k-ssr"><div class="n1"><span class="nic gd">' + VR.ico(VC.IC.ssr) +
        '</span><div><h2>' + T("Ce qu’il publie","What it publishes") + '</h2><p>'+T("Flux combiné","Combined stream")+
        " · "+Vigie.esc(cfg.output_mountpoint || "—")+"</p></div>"+
        VC.sw("ssr-publier",cfg.enabled,T("Flux combiné","Combined stream"),T,{gris:!op || fx}) + '</div>' +
        VC.dem(T,cfg.enabled?Vigie.esc(cfg.output_mountpoint || "—"):t.fluxAucun,e[1],cfg.enabled ? e[0] : "mut",age) + clients + '</section>';
      var ages = AGES ? VC.note((AGES.enabled ? t.agesAllume : t.agesEteint) + (d.me && d.me.role === "admin" ?
        " " + VR.bouton(AGES.enabled ? t.agesOff : t.agesOn,{attrs:' id="ssr-ages-basculer"'}) : "")) : "";
      var cartes = VC.combinaison(lg,d,op);
      var contenu = c && Number.isFinite(c.n_sats) ? VR.nombre(c.n_sats,lg) + (c.n_sats===1?" satellite":" satellites") : t.inconnu;
      if (tard) {
        contenu = T("dernier calcul à ","last computation at ") +
          new Date(c.last_combined_at).toLocaleTimeString(lg,{hour:"2-digit",minute:"2-digit",hourCycle:"h23"});
      }
      var plis = '<section class="p c12 plis">' +
        VC.pli("ssr-ecarts",T("Écarts des 24 dernières heures","Offsets over the last 24 hours"),T("tangentiel, en cm","along-track, cm"),courbe(lg,t,d)) +
        VC.pli("ssr-contenu",T("Ce que contient le flux combiné","Combined stream contents"),contenu,cartes.etat) +
        VC.pli("ssr-reglages",T("Réglages du flux combiné","Combined stream settings"),T("rarement utile","rarely needed"),cartes.reglages) +
        VC.pli("ssr-ages",T("Satellites utilisables, par constellation","Usable satellites by constellation"),
          AGES?(AGES.enabled?T("relevé allumé","recording on"):T("relevé éteint","recording off")):T("inconnu","unknown"),ages || t.inconnu) + '</section>';
      var vue = '<div class="g" data-calculs="vue">' + sources + sortie + plis +
        (fx ? fluxFictifs(lg,t,d.demoSsr) + alertesFictives(lg,t,d.demoSsr) : "") + "</div>";
      return haut + (fx ? VC.avisFictif(lg,t.fxT,t.fxPastille,t.fxP1,t.fxReelX) + VC.fictif(vue,lg) : vue);
    },
    brancher: function (main, d, o) {
      if (!d.demoSsr) { VC.brancherCalcul(main,d,o); }
      main.querySelectorAll(".reception .chb").forEach(function (b) {
        b.onclick = function () {
          var id = b.getAttribute("aria-controls");
          developpes[id] = !developpes[id];
          b.setAttribute("aria-expanded",String(developpes[id]));
          main.querySelector("#"+id).hidden = !developpes[id];
        };
      });
      // SSR fictif : aucune commande branchée (boutons et champs déjà désactivés).
      if (!d.ssr || d.demoSsr) { return; }
      var lg = o.langue(), t = TXT[lg], l = d.ssr.sources || [];
      var $ = function (id) { return main.ownerDocument.getElementById(id); };
      var dire = function (sorte, texte) { message = { sorte: sorte, texte: texte }; o.rendre(); };
      var echec = function (e) { dire("err", t.msg.echec + VR.raison(e, lg)); o.rafraichir(); };
      var src = function (id) { return l.find(function (x) { return String(x.id) === String(id); }); };
      var lire = function () {
        var v = function (id) { var e = $(id); return e ? e.value : ""; };
        return { name: v("ssr-f-nom").trim(), kind: v("ssr-f-genre") || "ssr", host: v("ssr-f-hote").trim(), port: v("ssr-f-port").trim(), tls: !!($("ssr-f-tls") && $("ssr-f-tls").checked),
          mountpoint: v("ssr-f-mp").trim(), username: v("ssr-f-user").trim(), password: v("ssr-f-mdp"), failover_group: v("ssr-f-groupe").trim(), priority: v("ssr-f-prio").trim(),
          auth_env: v("ssr-f-env").trim(), weight: v("ssr-f-poids").trim(), enabled: !!($("ssr-f-active") && $("ssr-f-active").checked), notes: v("ssr-f-notes") };
      };
      var garder = function () { if ($("ssr-f-nom")) { var b = lire(); delete b.password; brouillon = b; } };
      var allerForm = function (focus) {
        if (!formulaireOuvert) { formulaireOuvert = true; o.rendre(); }
        var f = $("ssr-form");
        if (f) { f.scrollIntoView({ block: "start" }); var c = $(focus || "ssr-f-nom"); if (c) { c.focus(); } }
      };
      if (location.hash === "#ssr-form" && !formulaireOuvert) { formulaireOuvert = true; o.rendre(); return; }
      var en = lg === "en";
      var publication = main.querySelector("#ssr-publier");
      if (publication) { publication.onchange = async function () {
        var on = publication.checked;
        publication.checked = !on;
        if (!on && !await VC.confirmer(publication,lg,VC.effetSSR(d.ssr,null,lg),en ? "Turn off" : "Éteindre")) { return; }
        publication.disabled = true;
        o.api("/api/v1/ssr",{methode:"PATCH",corps:{enabled:on}}).then(function () { o.rafraichir(); },function (e) { publication.disabled=false; echec(e); });
      }; }
      var b = $("ssr-ajouter");
      if (b) { b.addEventListener("click", function () { choix = "nouvelle"; nomSaisi = false; avanceOuvert = false; brouillon = null; sourcetable = null; message = null; o.rendre(); allerForm("ssr-f-genre"); }); }
      // Âges par constellation (administrateur) : allumer ou éteindre, puis relire la page.
      b = $("ssr-ages-basculer");
      if (b && AGES) {
        var bg = b, on = !AGES.enabled;
        bg.addEventListener("click", async function () {
          if (!on && !await VC.confirmer(bg,lg,en ? "Values already read are erased." : "Les valeurs déjà relevées sont effacées.",en ? "Turn off" : "Éteindre")) { return; }
          bg.disabled = true;
          o.api("/api/v1/ssr/ages/settings", { methode: "PUT", corps: { enabled: on } }).then(function () {
            message = { sorte: "ok", texte: on ? t.agesMsg.on : t.agesMsg.off }; o.rafraichir();
          }, function (e) { bg.disabled = false; echec(e); });
        });
      }
      // Panneau des comptes : saisir un autre compte (formulaire de la source, sur l'identifiant), désactiver.
      main.querySelectorAll("#ssr-autre-compte, #ssr-compte-reserve").forEach(function (ba) {
        ba.addEventListener("click", function () {
          choix = Number(ba.getAttribute("data-id")); avanceOuvert = false; brouillon = null; sourcetable = null; message = null;
          o.rendre(); allerForm("ssr-f-user");
        });
      });
      // Une source SSR entre dans les corrections des rovers : assez de bons jours relevés, puis l'accord.
      var melanger = async function (x, bt) {
        var manque = x ? VC.JOURS_MELER - VC.affilee(x.daily || []) : 0;
        if (manque > 0) { garder(); dire("warn",manque + (manque===1 ? (en ? " day missing." : " jour manquant.") : (en ? " days missing." : " jours manquants.")) +
          (x.enabled ? "" : en ? " Set its weight to 0 first: it is then received and compared, without counting." : " Mettez d’abord son poids à 0 : elle sera reçue et comparée, sans compter.")); return false; }
        return VC.confirmer(bt,lg,en ? "It will count in the corrections sent to rovers." :
          "Elle comptera dans les corrections envoyées aux rovers.",t.meler);
      };
      var basculer = async function (x, bt) {
        if (bt.type === "checkbox") { bt.checked = x.enabled; }
        if (!x.enabled && x.kind === "ssr" && x.weight > 0 && !await melanger(x, bt)) { return; }
        if (x.enabled && !await VC.confirmer(bt,lg,VC.effetSSR(d.ssr,x,lg),en ? "Turn off" : "Éteindre")) { return; }
        bt.disabled = true;
        o.api("/api/v1/ssr/sources/" + encodeURIComponent(x.id), { methode: "PATCH", corps: { enabled: !x.enabled } }).then(function () {
          message = { sorte: "ok", texte: x.enabled ? t.msg.desactivee : t.msg.activee }; o.rafraichir();
        }, function (e) { bt.disabled = false; echec(e); });
      };
      b = $("ssr-desactiver");
      if (b) { var bd = b; bd.addEventListener("click", function () { var x = src(bd.getAttribute("data-id")); if (x) { basculer(x, bd); } }); }
      main.querySelectorAll("[data-ssr]").forEach(function (bt) {
        var x = src(bt.getAttribute("data-id")), act = bt.getAttribute("data-ssr");
        bt.addEventListener("click", async function () {
          if (act === "choisir-mp") {
            garder(); brouillon.mountpoint = bt.getAttribute("data-mp");
            if (choix === "nouvelle" && !nomSaisi) { brouillon.name = brouillon.mountpoint; } message = { sorte: "ok", texte: t.st.choisi(bt.getAttribute("data-mp")) }; o.rendre(); allerForm("ssr-f-mp");
            return;
          }
          if (!x) { return; }
          if (act === "modifier") { choix = x.id; avanceOuvert = false; brouillon = null; sourcetable = null; message = null; o.rendre(); allerForm("ssr-f-genre"); }
          else if (act === "activer") { basculer(x, bt); }
          else if (act === "meler") {
            if (VC.affilee(x.daily || []) < VC.JOURS_MELER || !await VC.confirmer(bt,lg,t.melerQ(x.name),t.meler)) { return; }
            bt.disabled = true;
            o.api("/api/v1/ssr/sources/" + encodeURIComponent(x.id), { methode: "PATCH", corps: { weight: 1 } }).then(function () {
              message = { sorte: "ok", texte: t.msg.melee }; o.rafraichir();
            }, function (e) { bt.disabled = false; echec(e); });
          } else if (act === "supprimer") {
            if (!await VC.confirmer(bt,lg,t.supprimerQ(x.name) + " " + VC.effetSSR(d.ssr,x,lg),t.supprimer)) { return; }
            bt.disabled = true;
            o.api("/api/v1/ssr/sources/" + encodeURIComponent(x.id), { methode: "DELETE" }).then(function () {
              if (choix === x.id) { choix = "nouvelle"; brouillon = null; }
              message = { sorte: "ok", texte: t.msg.supprimee }; o.rafraichir();
            }, function (e) { bt.disabled = false; echec(e); });
          }
        });
      });
      // Conserver le nom choisi même après un rafraîchissement du formulaire.
      var avance = $("ssr-f-avance");
      if (avance) {
        avance.ontoggle = function () { if (avance.isConnected) { avanceOuvert = avance.open; } };
        $("ssr-f-nom").addEventListener("input",function () { nomSaisi = true; });
        $("ssr-f-mp").addEventListener("input",function () {
          if (choix === "nouvelle" && !nomSaisi) { $("ssr-f-nom").value = this.value; }
        });
      }
      // Formulaire : brouillon gardé entre deux relectures.
      ["ssr-f-nom", "ssr-f-hote", "ssr-f-port", "ssr-f-mp", "ssr-f-user", "ssr-f-groupe", "ssr-f-prio", "ssr-f-env", "ssr-f-poids", "ssr-f-notes"].forEach(function (id) {
        var c = $(id); if (c) { c.addEventListener("input", garder); }
      });
      ["ssr-f-genre", "ssr-f-tls", "ssr-f-active"].forEach(function (id) { var c = $(id); if (c) { c.addEventListener("change", function () { garder(); if (id === "ssr-f-genre") { o.rendre(); } }); } });
      b = $("ssr-f-annuler");
      if (b) { b.addEventListener("click", function () { choix = "nouvelle"; formulaireOuvert = false;
        nomSaisi = false; avanceOuvert = false; brouillon = null; sourcetable = null; message = null;
        if (location.hash === "#ssr-form") { history.replaceState(null,"",location.pathname + location.search); }
        o.rendre(); $("ssr-ajouter")?.focus();
      }); }
      b = $("ssr-f-st");
      if (b) {
        var bs = b;
        bs.addEventListener("click", function () {
          var f = lire();
          if (!f.host) { garder(); dire("warn", t.st.hoteVide); $("ssr-f-hote").focus(); return; }
          var corps = { host: f.host, tls: f.tls };
          if (f.port) { corps.port = Number(f.port); }
          garder();
          bs.disabled = true;
          // Sourcetable publique : jamais d'identifiant (une connexion de plus sur un compte partagé peut couper une autre machine).
          o.api("/api/v1/ssr/sourcetable", { methode: "POST", corps: corps }).then(function (r) { sourcetable = r; message = null; o.rendre(); var z = $("ssr-st"); if (z) { z.scrollIntoView({ block: "nearest" }); } },
            function (e) { bs.disabled = false; echec(e); });
        });
      }
      b = $("ssr-f-ok");
      if (b) {
        var bo = b;
        bo.addEventListener("click", async function () {
          var f = lire(), m = t.msg;
          if (!f.name && choix === "nouvelle" && !nomSaisi) { f.name = f.mountpoint; }
          if (!f.name) { dire("warn", m.nom); return; }
          if (!/^\S{1,100}$/.test(f.mountpoint)) { dire("warn", m.mp); return; }
          if (f.auth_env && !/^SSR_AUTH_[A-Za-z0-9_]+$/.test(f.auth_env)) { dire("warn", m.env); return; }
          var port = f.port === "" ? null : Number(f.port);
          if (port !== null && !(Number.isInteger(port) && port >= 1 && port <= 65535)) { dire("warn", m.port); return; }
          var poids = f.weight === "" ? NaN : Number(f.weight);
          if (!(poids >= 0)) { dire("warn", m.poids); return; }
          var prio = f.priority === "" ? 1 : Number(f.priority);
          if (!(Number.isInteger(prio) && prio >= 1 && prio <= 99)) { dire("warn", m.prio); return; }
          if (f.tls && !f.host) { dire("warn", m.tls); return; }
          var corps = { name: f.name, kind: f.kind, host: f.host, mountpoint: f.mountpoint, auth_env: f.auth_env, username: f.username, weight: poids, enabled: f.enabled,
            notes: f.notes, failover_group: f.failover_group, priority: prio, tls: f.tls };
          if (f.password) { corps.password = f.password; }
          if (port !== null) { corps.port = port; }
          var x = choix === "nouvelle" ? null : src(choix);
          if (x && x.enabled && (!f.enabled || x.mountpoint !== f.mountpoint || x.weight > 0 && !poids) &&
              !await VC.confirmer(bo,lg,VC.effetSSR(d.ssr,x,lg),en ? "Save" : "Enregistrer")) { return; }
          if (f.enabled && f.kind === "ssr" && poids > 0 && !(x && x.enabled && x.kind === "ssr" && x.weight > 0) && !await melanger(x, bo)) { return; }
          bo.disabled = true;
          (x ? o.api("/api/v1/ssr/sources/" + encodeURIComponent(x.id), { methode: "PATCH", corps: corps }) : o.api("/api/v1/ssr/sources", { methode: "POST", corps: corps })).then(function (r) {
            message = { sorte: "ok", texte: x ? m.modifiee : m.cree(f.name, r && r.id) }; choix = "nouvelle"; formulaireOuvert = false; brouillon = null; sourcetable = null; o.rafraichir();
          }, function (e) { bo.disabled = false; echec(e); });
        });
      }
    }
  });
})();
