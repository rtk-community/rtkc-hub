// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › DNS dynamique » (répartition de charge qui sert aussi de
// secours, note de conception docs/conception/dns-repartition-secours.md). Données du hub, routes
// propres au hub C :
//   GET/PUT /api/v1/dns/repartition/settings   réglages, défauts, bornes, accès du coffre ; PUT : réglage
//                                              partiel, confirmation du mode actif, retour au défaut d'un champ ;
//   GET     /api/v1/dns/repartition/status     état de chaque groupe et de chaque serveur ;
//   POST    /api/v1/dns/repartition/cycle      un cycle maintenant (à blanc : rien n'est écrit) ;
//   POST    /api/v1/dns/repartition/groups/{id}/revert   retour à l'état d'origine ;
//   POST    /api/v1/dns/repartition/groups/{id}/resume   fin de la suspension laissée par le retour ;
//   GET     /api/v1/dns/repartition/journal    journal des changements (administrateur).
// Aucun appel à un fournisseur depuis la page : tout passe par le hub. Éléments et styles de
// systeme-commun.js et de hub.css seulement. Tout est éteint et « à blanc » tant que
// l'administrateur ne l'a pas changé.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var BASE = "/api/v1/dns/repartition";
  var CHAMPS_GENERAUX = ["allume", "mode", "journal_jours"];
  var CHAMPS_GROUPE = ["mode_repartition", "degrade_pct", "sains_min", "si_tous", "cycles_retrait", "cycles_retour", "intervalle_s", "ttl_s", "echeance_s", "secours_seul", "alertes"];
  var NUM = ["degrade_pct", "sains_min", "cycles_retrait", "cycles_retour", "intervalle_s", "ttl_s", "echeance_s"];
  var T = {
    fr: {
      titre: "DNS dynamique",
      desc: "Le hub peut répartir les connexions entre vos serveurs en changeant les adresses publiées par votre fournisseur DNS, et retirer un serveur en panne quand vous lancez le cycle. Rien n’est automatique : le hub n’écrit chez le fournisseur qu’en mode actif et quand un administrateur lance le cycle. Tout est éteint et « à blanc » par défaut.",
      eteinte: "Fonction éteinte", blanc: "À blanc : rien n’est écrit", actif: "Actif : écrit seulement quand vous lancez le cycle",
      general: "Réglages généraux", gDroite: "tout est éteint par défaut",
      allume: "Fonction allumée", oui: "Oui", non: "Non", allumeAide: "Éteinte : aucune requête, ni au fournisseur ni aux sondes.",
      mode: "Mode", modeBlanc: "À blanc (calcule et journalise)", modeActif: "Actif (écrit chez le fournisseur)", modeAide: "« À blanc » ne contacte jamais le fournisseur.",
      journal_jours: "Durée du journal (jours)", jAide: function (b, d) { return "de " + b[0] + " à " + b[1] + " jours ; défaut " + d; },
      enregistrer: "Enregistrer", enregistre: "Réglages enregistrés.", defautChamp: "Revenir au défaut pour", defautB: "Revenir au défaut", defautFait: "Valeur remise au défaut.",
      lecteur: "Seul un administrateur peut modifier ces réglages ; vous les voyez en lecture seule.",
      manuelT: "Aucune bascule automatique.",
      manuel: "Un serveur en panne reste dans le DNS tant que vous ne lancez pas le cycle. Le hub ne le retire pas seul : il lève une alerte (si les alertes du groupe sont sur « Oui »), à lire dans la page Alertes.",
      panneDns: function (l, n) { return "En panne et encore présent dans le DNS : " + l + ". Lancez le cycle : il faut " + n + " cycle(s) concordant(s) avant un retrait, un seul si le hub n’a encore retenu aucune mesure du serveur. Le hub garde toujours au moins une adresse IPv4 et une adresse IPv6 s’il y en a, et le nombre minimum de serveurs réglé."; },
      panneSusp: function (l, n) { return "En panne et présent dans le DNS : " + l + ". Le groupe est suspendu : le hub n’y écrit rien avant « Reprendre ». Reprenez le groupe, puis lancez des cycles. Le retrait demande " + n + " cycle(s) concordant(s), un seul si le hub n’a encore retenu aucune mesure du serveur. Le minimum de serveurs et une adresse par famille disponible sont conservés."; },
      panneInc: function (l) { return "En panne, et peut-être encore dans le DNS : " + l + ". Le hub ne le sait pas tant qu’un cycle réussi n’a pas lu le fournisseur. Lancez le cycle (après « Reprendre » si le groupe est suspendu)."; },
      aRelire: "Écriture à relire", pannePubliee: "En panne, encore dans le DNS", panneDoute: "En panne, présence dans le DNS inconnue",
      relire: "La dernière écriture a échoué ou a été coupée : la liste publiée affichée ici n’est pas sûre. Le prochain cycle relit le fournisseur avant de décider.",
      cyclesAide: "chaque cycle est lancé à la main",
      illisible: "Les réglages gardés par le hub sont illisibles : la fonction reste éteinte tant qu’ils ne sont pas réécrits.",
      actifT: "Écrire chez le fournisseur ?", actifTxt: "En mode actif, le hub change les enregistrements DNS de vos groupes, un changement à la fois et jamais une liste vide, mais seulement quand vous lancez le cycle : aucune bascule n’est automatique. L’état d’origine est sauvegardé avant le premier changement, et « Revenir à l’état d’origine » le rétablit.",
      actifB: "Passer en mode actif",
      groupe: "Groupe", sansNom: "nom DNS non réglé", etatT: "État", reglagesT: "Réglages du groupe", serveursT: "Serveurs",
      publie: "Publié", rien: "rien encore", suspendu: "Suspendu : plus aucune écriture avant « Reprendre »", enCours: "En service",
      dernier: "Dernier changement", jamais: "jamais", prochain: "Prochain changement permis", dans: function (s) { return "dans " + s + " s"; }, maintenant: "maintenant",
      origine: "État d’origine", sauvegarde: "sauvegardé", pasSauve: "pas encore sauvegardé", repartition: "Répartition", pondereEcrit: "partage pondéré publié",
      nom: "Serveur", adresse: "Adresse", sonde: "Rover de contrôle", role: "Rôle", poids: "Poids", sante: "État", part: "Part", dedans: "Dans la réponse",
      roles: { principal: "principal", secondaire: "secondaire", secours: "secours seulement" },
      santes: { ok: "sain", degrade: "dégradé", panne: "en panne", sans_mesure: "sans mesure" },
      acces: "Accès au fournisseur", aucunAcces: "(aucun)", verifie: "vérifié", nonVerifie: "non vérifié en lecture seule", nomDns: "Nom DNS géré", nomAide: "nom complet, dans la zone de l’accès",
      mode_repartition: "Façon de répartir", liste_simple: "Liste simple", pondere: "Partage pondéré",
      repAide: { liste_simple: "Enregistrements A/AAAA ordinaires : le hub garde les serveurs sains et retire les autres. Le poids décide de l’entrée dans la liste, pas de la part de trafic.",
        pondere: "Chaque serveur reçoit une part précise du trafic (par exemple 70 % et 30 %), tirée des poids. Un serveur dégradé garde une part réduite, un serveur en panne passe à 0 %. Cloudflare seulement (équilibreur de charge)." },
      ovhRefus: "Le partage pondéré n’est pas pris en charge par ce fournisseur (OVH) : choisissez « liste simple ».",
      degrade_pct: "Part gardée par un serveur dégradé (%)", sains_min: "Serveurs sains minimum", si_tous: "Si tous sont en panne", garder: "Garder le dernier état", tous: "Remettre tous les serveurs",
      cycles_retrait: "Cycles avant retrait", cycles_retour: "Cycles avant retour", intervalle_s: "Intervalle entre deux changements (s)", ttl_s: "Durée de mémorisation DNS (s)", echeance_s: "Durée maximale des appels au fournisseur (s)",
      secours_seul: "Serveurs « secours » en dernier recours", alertes: "Alertes", borne: function (b, d) { return "de " + b[0] + " à " + b[1] + " ; défaut " + d; },
      enregG: "Enregistrer le groupe", groupeEnreg: "Groupe enregistré.", retirerG: "Retirer le groupe", retirerGT: "Retirer ce groupe ?", retirerGTxt: "Le groupe et ses serveurs sont retirés des réglages. Un groupe dont l’état d’origine est sauvegardé ne peut être retiré qu’après son retour arrière.", retirer: "Retirer",
      ajouterS: "Ajouter un serveur", ajouterG: "Ajouter un groupe", ajouter: "Ajouter", annuler: "Annuler", retirerS: "Retirer ce serveur",
      nouveauG: "Nouveau groupe", idG: "Identifiant", idAide: "lettres minuscules, chiffres et tirets",
      nouveauS: "Nouveau serveur", nomS: "Nom du serveur", adrS: "Adresse IP", sondeS: "Rover de contrôle (nom de la sonde)", poidsS: "Poids", roleS: "Rôle",
      sansServeur: "Aucun serveur dans ce groupe.", aucunGroupe: "Aucun groupe réglé. Ajoutez un groupe, avec le nom DNS à gérer et ses serveurs.", groupesT: "Groupes de serveurs",
      cycle: "Lancer un cycle", cycleBlanc: "Lancer un cycle à blanc", cycleT: "Lancer un cycle qui écrit ?", cycleTxt: "Le mode est actif : si la liste doit changer, le hub l’écrit chez le fournisseur.", cycleFait: function (d, e) { return "Cycle fait : " + d + (e ? ", écrit chez le fournisseur" : ", rien d’écrit") + "."; },
      decisions: { rien: "rien à changer", ecrire: "changement voulu", attente: "changement en attente (intervalle)", garde: "aucun serveur sain : dernier état gardé", suspendu: "suspendu", sans_donnee: "aucune mesure" },
      revenir: "Revenir à l’état d’origine", revenirT: "Revenir à l’état d’origine ?", revenirTxt: "Le hub rétablit les enregistrements sauvegardés avant son premier changement, puis suspend le groupe : plus aucune écriture avant « Reprendre ».", revenirB: "Revenir à l’origine",
      revenuFait: "État d’origine rétabli ; groupe suspendu.", reprendre: "Reprendre", repris: "Suspension levée.",
      journal: "Journal", jDroite: "50 derniers changements", jDate: "Quand", jGroupe: "Groupe", jQui: "Qui", jGenre: "Genre", jDetail: "Détail",
      genres: { reglage: "réglage", defaut: "retour au défaut", blanc: "à blanc", ecriture: "écriture", retour: "retour arrière", reprise: "reprise", alerte: "alerte", cycle: "cycle" },
      auto: "hub (surveillance)", compte: function (n) { return "compte " + n; }, generalJ: "général",
      jVide: "Rien n’a encore été enregistré.", jRefus: "Le journal est réservé aux administrateurs.", jErreur: "Le journal n’a pas pu être lu : ",
      note: "Les formes d’API du fournisseur ne sont pas vérifiées sur le vrai service : commencez par le mode à blanc, puis un nom d’essai."
    },
    en: {
      titre: "Dynamic DNS",
      desc: "The hub can spread connections across your servers by changing the addresses your DNS provider publishes, and drop a failed server when you run the round. Nothing is automatic: the hub writes at the provider only in active mode and when an administrator runs the round. Everything is off and “dry run” by default.",
      eteinte: "Feature off", blanc: "Dry run: nothing is written", actif: "Active: writes only when you run the round",
      general: "General settings", gDroite: "everything is off by default",
      allume: "Feature on", oui: "Yes", non: "No", allumeAide: "Off: no request, neither to the provider nor to the probes.",
      mode: "Mode", modeBlanc: "Dry run (computes and logs)", modeActif: "Active (writes at the provider)", modeAide: "“Dry run” never contacts the provider.",
      journal_jours: "Log retention (days)", jAide: function (b, d) { return "from " + b[0] + " to " + b[1] + " days; default " + d; },
      enregistrer: "Save", enregistre: "Settings saved.", defautChamp: "Reset to default:", defautB: "Reset to default", defautFait: "Value reset to its default.",
      lecteur: "Only an administrator can change these settings; you see them read-only.",
      manuelT: "No automatic failover.",
      manuel: "A failed server stays in the DNS until you run the round. The hub does not remove it by itself: it raises an alert (if the group’s alerts are set to “Yes”), shown on the Alerts page.",
      panneDns: function (l, n) { return "Down and still in the DNS: " + l + ". Run the round: " + n + " matching round(s) are needed before a removal, only one if the hub has not kept any measure of the server yet. The hub always keeps at least one IPv4 address and one IPv6 address if there are any, and the minimum number of servers you set."; },
      panneSusp: function (l, n) { return "Down and present in the DNS: " + l + ". The group is suspended: the hub writes nothing there until “Resume”. Resume the group, then run rounds. Removal requires " + n + " matching round(s), only one if the hub has not kept a measurement for that server yet. The minimum server count and one address per available family are preserved."; },
      panneInc: function (l) { return "Down, and maybe still in the DNS: " + l + ". The hub does not know until a successful round has read the provider. Run the round (after “Resume” if the group is suspended)."; },
      aRelire: "Write needs checking", pannePubliee: "Down, still in DNS", panneDoute: "Down, presence in DNS unknown",
      relire: "The last write failed or was cut short: the published list shown here is not certain. The next round reads the provider again before deciding.",
      cyclesAide: "each round is started by hand",
      illisible: "The settings kept by the hub are unreadable: the feature stays off until they are written again.",
      actifT: "Write at the provider?", actifTxt: "In active mode the hub changes the DNS records of your groups, one change at a time and never an empty list, but only when you run the round: no failover is automatic. The original state is saved before the first change, and “Go back to the original state” restores it.",
      actifB: "Switch to active mode",
      groupe: "Group", sansNom: "DNS name not set", etatT: "State", reglagesT: "Group settings", serveursT: "Servers",
      publie: "Published", rien: "nothing yet", suspendu: "Suspended: no more writes until “Resume”", enCours: "In service",
      dernier: "Last change", jamais: "never", prochain: "Next change allowed", dans: function (s) { return "in " + s + " s"; }, maintenant: "now",
      origine: "Original state", sauvegarde: "saved", pasSauve: "not saved yet", repartition: "Distribution", pondereEcrit: "weighted split published",
      nom: "Server", adresse: "Address", sonde: "Control rover", role: "Role", poids: "Weight", sante: "State", part: "Share", dedans: "In the answer",
      roles: { principal: "primary", secondaire: "secondary", secours: "standby only" },
      santes: { ok: "healthy", degrade: "degraded", panne: "down", sans_mesure: "no measure" },
      acces: "Provider access", aucunAcces: "(none)", verifie: "verified", nonVerifie: "not verified read-only", nomDns: "DNS name managed", nomAide: "full name, inside the access zone",
      mode_repartition: "How to distribute", liste_simple: "Simple list", pondere: "Weighted split",
      repAide: { liste_simple: "Ordinary A/AAAA records: the hub keeps healthy servers and drops the others. The weight decides who enters the list, not the share of traffic.",
        pondere: "Each server gets a precise share of traffic (for example 70 % and 30 %), taken from the weights. A degraded server keeps a reduced share, a failed server drops to 0 %. Cloudflare only (load balancer)." },
      ovhRefus: "The weighted split is not supported by this provider (OVH): choose “simple list”.",
      degrade_pct: "Share kept by a degraded server (%)", sains_min: "Minimum healthy servers", si_tous: "If all are down", garder: "Keep the last state", tous: "Put all servers back",
      cycles_retrait: "Rounds before removal", cycles_retour: "Rounds before return", intervalle_s: "Interval between two changes (s)", ttl_s: "DNS cache time (s)", echeance_s: "Maximum time for provider calls (s)",
      secours_seul: "“Standby” servers as last resort", alertes: "Alerts", borne: function (b, d) { return "from " + b[0] + " to " + b[1] + "; default " + d; },
      enregG: "Save the group", groupeEnreg: "Group saved.", retirerG: "Remove the group", retirerGT: "Remove this group?", retirerGTxt: "The group and its servers are removed from the settings. A group whose original state is saved can only be removed after its rollback.", retirer: "Remove",
      ajouterS: "Add a server", ajouterG: "Add a group", ajouter: "Add", annuler: "Cancel", retirerS: "Remove this server",
      nouveauG: "New group", idG: "Identifier", idAide: "lowercase letters, digits and dashes",
      nouveauS: "New server", nomS: "Server name", adrS: "IP address", sondeS: "Control rover (probe name)", poidsS: "Weight", roleS: "Role",
      sansServeur: "No server in this group.", aucunGroupe: "No group set. Add a group, with the DNS name to manage and its servers.", groupesT: "Server groups",
      cycle: "Run a round", cycleBlanc: "Run a dry-run round", cycleT: "Run a round that writes?", cycleTxt: "The mode is active: if the list must change, the hub writes it at the provider.", cycleFait: function (d, e) { return "Round done: " + d + (e ? ", written at the provider" : ", nothing written") + "."; },
      decisions: { rien: "nothing to change", ecrire: "change wanted", attente: "change waiting (interval)", garde: "no healthy server: last state kept", suspendu: "suspended", sans_donnee: "no measure" },
      revenir: "Go back to the original state", revenirT: "Go back to the original state?", revenirTxt: "The hub restores the records saved before its first change, then suspends the group: no more writes until “Resume”.", revenirB: "Go back to the original",
      revenuFait: "Original state restored; group suspended.", reprendre: "Resume", repris: "Suspension lifted.",
      journal: "Log", jDroite: "last 50 changes", jDate: "When", jGroupe: "Group", jQui: "Who", jGenre: "Kind", jDetail: "Detail",
      genres: { reglage: "setting", defaut: "reset to default", blanc: "dry run", ecriture: "write", retour: "rollback", reprise: "resume", alerte: "alert", cycle: "round" },
      auto: "hub (monitoring)", compte: function (n) { return "account " + n; }, generalJ: "general",
      jVide: "Nothing has been recorded yet.", jRefus: "The log is reserved for administrators.", jErreur: "The log could not be read: ",
      note: "The provider API shapes are not verified against the real service: start with dry-run mode, then a test name."
    }
  };

  function admin(d) { return d.me && d.me.role === "admin"; }
  function cfg(d) { return d.s.settings; }
  function groupeStatut(d, id) {
    var l = (d.st && d.st.groupes) || [];
    for (var i = 0; i < l.length; i++) { if (l[i].id === id) { return l[i]; } }
    return null;
  }
  function acces(d, id) {
    var l = d.s.credentials || [];
    for (var i = 0; i < l.length; i++) { if (l[i].id === id) { return l[i]; } }
    return null;
  }
  function oui(x, b) { return b ? x.oui : x.non; }
  function idChamp(g, c) { return "dg-" + g + "-" + c; }
  function copie(o) { return JSON.parse(JSON.stringify(o)); }
  function opt(v, libelle) { return [v, libelle]; }

  // Champ à valeurs fixes ou saisie ; le brouillon tapé survit à la relecture de la page.
  function champ(id, libelle, valeurHub, o) {
    o = o || {};
    var v = S.brouillon(id, valeurHub);
    var oo = { aide: o.aide, etat: S.modifie(id, valeurHub), choix: o.choix, valeurs: !!o.choix, attrs: o.lecture ? " disabled" : "" };
    return S.champ(id, libelle, v, oo);
  }


  // ---- réglages généraux
  function general(d, lg, x) {
    var c = cfg(d), df = d.s.defaults, b = d.s.bounds, ad = admin(d), lec = !ad;
    var corps = '<div class="fg fg2">' +
      champ("dns-allume", x.allume, c.allume ? "true" : "false", { choix: [opt("false", x.non), opt("true", x.oui)], aide: x.allumeAide, lecture: lec }) +
      champ("dns-mode", x.mode, c.mode, { choix: [opt("blanc", x.modeBlanc), opt("actif", x.modeActif)], aide: x.modeAide, lecture: lec }) +
      champ("dns-journal", x.journal_jours, c.journal_jours, { aide: x.jAide(b.journal_jours, df.journal_jours), lecture: lec }) + "</div>";
    if (c.allume && c.mode === "actif") { corps = S.message("warn", "<b>" + Vigie.esc(x.manuelT) + "</b> " + Vigie.esc(x.manuel)) + corps; }
    if (d.s.unreadable) { corps = S.message("warn", Vigie.esc(x.illisible)) + corps; }
    if (ad) {
      corps += S.rangee(S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "general" }));
      corps += '<div class="fg fg2" style="margin-top:14px">' + S.champ("dns-def-general", x.defautChamp, "allume", { choix: CHAMPS_GENERAUX.map(function (k) { return opt(k, Vigie.esc(libelleChamp(x, k))); }), valeurs: true }) + "</div>" +
        S.rangee(S.bouton(x.defautB, { act: "defautGeneral" }));
    } else {
      corps += '<p style="margin:14px 0 0;font-size:13.5px;color:var(--mut)">' + Vigie.esc(x.lecteur) + "</p>";
    }
    corps += S.annonce("dns-general");
    return S.panneau("c7", "reglages", x.general, x.gDroite, corps);
  }
  function libelleChamp(x, k) { return k === "journal_jours" ? x.journal_jours : x[k] || k; }

  // ---- un groupe
  function etatGroupe(d, lg, x, g) {
    var st = groupeStatut(d, g.id), ad = admin(d), c = "";
    if (!st) { return S.message("warn", Vigie.esc(x.rien)); }
    var pub = (st.publie || []).map(function (p) { return p.serveur + (typeof p.pct === "number" ? " " + p.pct + " %" : ""); }).join(" · ");
    c += S.cle(x.publie, pub ? Vigie.esc(pub) : Vigie.esc(x.rien));
    c += S.cle(x.repartition, Vigie.esc(x[st.mode_repartition] || st.mode_repartition) + (st.pondere_publie ? " (" + Vigie.esc(x.pondereEcrit) + ")" : ""));
    c += S.cle(x.dernier, st.dernier_changement ? Vigie.esc(S.dateHeure(new Date(st.dernier_changement * 1000).toISOString(), lg)) : Vigie.esc(x.jamais));
    c += S.cle(x.prochain, st.prochain_changement_dans_s > 0 ? Vigie.esc(x.dans(S.nb(st.prochain_changement_dans_s, lg))) : Vigie.esc(x.maintenant));
    c += S.cle(x.origine, Vigie.esc(st.origine_sauvegardee ? x.sauvegarde : x.pasSauve), st.origine_sauvegardee ? "var(--okt)" : "var(--mut)");
    if (st.suspendu) { c += S.message("warn", Vigie.esc(x.suspendu)); }
    if (st.a_relire) { c += S.message("warn", Vigie.esc(x.relire)); }
    // Mesure du rover de contrôle, lue sans attendre un cycle : un serveur en panne encore publié, ou dont le hub ne sait rien.
    var pannes = d.st.allume && d.st.mode === "actif" ? (st.serveurs || []).filter(function (s) { return s.mesure === "panne"; }) : [];
    var nomme = function (s) { return s.nom; };
    var inconnus = pannes.filter(function (s) { return s.presence === "inconnu"; });
    if (inconnus.length) { c += S.message("err", Vigie.esc(x.panneInc(inconnus.map(nomme).join(", ")))); }
    var morts = pannes.filter(function (s) { return s.publie && s.presence !== "inconnu"; });
    if (morts.length) {
      var noms = morts.map(nomme).join(", ");
      c += S.message("err", Vigie.esc(st.suspendu ? x.panneSusp(noms, S.nb(g.cycles_retrait, lg)) : x.panneDns(noms, S.nb(g.cycles_retrait, lg))));
    }
    var t = '<div class="tbl" style="margin-top:12px"><table style="min-width:640px"><thead><tr><th>' + x.nom + "</th><th>" + x.adresse + "</th><th>" + x.role + "</th><th>" + x.sante + "</th><th>" +
      x.poids + "</th><th>" + x.part + "</th><th>" + x.dedans + "</th></tr></thead><tbody>";
    (st.serveurs || []).forEach(function (s) {
      var pct = g.mode_repartition === "pondere" ? S.nb(typeof s.pct === "number" ? s.pct : 0, lg) + " %" : "—";
      var coul = s.retenu === "ok" ? "ok" : s.retenu === "degrade" ? "warn" : s.retenu === "panne" ? "err" : "mut";
      t += '<tr><td class="m">' + Vigie.esc(s.nom) + '</td><td class="m">' + Vigie.esc(s.adresse) + "</td><td>" + Vigie.esc(x.roles[s.role] || s.role) + "</td><td>" +
        S.etat(coul, Vigie.esc(x.santes[s.retenu] || s.retenu)) + '</td><td class="m">' + S.nb(s.poids_effectif, lg) + '</td><td class="m">' + pct + "</td><td>" + Vigie.esc(oui(x, s.publie)) + "</td></tr>";
    });
    t += "</tbody></table></div>";
    c += (st.serveurs || []).length ? t : "";
    if (ad) {
      var b = S.bouton(d.s.settings.mode === "actif" ? x.cycle : x.cycleBlanc, { plein: true, icone: "relancer", act: "cycle", donnee: g.id });
      if (st.origine_sauvegardee) { b += S.bouton(x.revenir, { act: "revenir", donnee: g.id }); }
      if (st.suspendu) { b += S.bouton(x.reprendre, { act: "reprendre", donnee: g.id }); }
      c += S.rangee(b);
    }
    return c + S.annonce("dns-etat-" + g.id);
  }

  function reglagesGroupe(d, lg, x, g) {
    var df = d.s.defaults, b = d.s.bounds, ad = admin(d), lec = !ad, id = g.id, c = "";
    var cred = acces(d, g.acces);
    var accesChoix = [opt("", x.aucunAcces)].concat((d.s.credentials || []).map(function (a) {
      return opt(a.id, Vigie.esc(a.provider + " — " + a.zone + " (" + (a.read_access_verified ? x.verifie : x.nonVerifie) + ")"));
    }));
    var rep = S.brouillon(idChamp(id, "mode_repartition"), g.mode_repartition);
    c += '<div class="fg fg2">' +
      champ(idChamp(id, "acces"), x.acces, g.acces || "", { choix: accesChoix, lecture: lec }) +
      champ(idChamp(id, "nom"), x.nomDns, g.nom || "", { aide: x.nomAide, lecture: lec }) +
      champ(idChamp(id, "mode_repartition"), x.mode_repartition, g.mode_repartition, { choix: [opt("liste_simple", x.liste_simple), opt("pondere", x.pondere)], aide: Vigie.esc(x.repAide[rep] || ""), lecture: lec }) +
      champ(idChamp(id, "si_tous"), x.si_tous, g.si_tous, { choix: [opt("garder", x.garder), opt("tous", x.tous)], lecture: lec });
    NUM.forEach(function (k) { c += champ(idChamp(id, k), x[k], g[k], { aide: x.borne(b[k], df[k]) + (k === "cycles_retrait" || k === "cycles_retour" ? " ; " + x.cyclesAide : ""), lecture: lec }); });
    c += champ(idChamp(id, "secours_seul"), x.secours_seul, g.secours_seul ? "true" : "false", { choix: [opt("false", x.non), opt("true", x.oui)], lecture: lec }) +
      champ(idChamp(id, "alertes"), x.alertes, g.alertes ? "true" : "false", { choix: [opt("true", x.oui), opt("false", x.non)], lecture: lec }) + "</div>";
    if (cred && cred.provider === "ovh" && rep === "pondere") { c += S.message("err", Vigie.esc(x.ovhRefus)); }
    // serveurs
    var t = '<h3 style="margin:22px 0 8px;font-size:15px">' + x.serveursT + "</h3>";
    if (!g.serveurs.length) {
      t += '<p style="margin:0;font-size:13.5px;color:var(--mut)">' + x.sansServeur + "</p>";
    } else {
      t += '<div class="tbl"><table style="min-width:640px"><thead><tr><th>' + x.nom + "</th><th>" + x.adresse + "</th><th>" + x.sonde + "</th><th>" + x.poids + "</th><th>" + x.role + "</th><th></th></tr></thead><tbody>";
      g.serveurs.forEach(function (s, i) {
        var pid = idChamp(id, "s" + i + "-poids"), rid = idChamp(id, "s" + i + "-role");
        var role = S.brouillon(rid, s.role), poids = S.brouillon(pid, s.poids);
        t += '<tr><td class="m">' + Vigie.esc(s.nom) + '</td><td class="m">' + Vigie.esc(s.adresse) + '</td><td class="m">' + Vigie.esc(s.sonde) + "</td>" +
          '<td><div class="fd"><label for="' + pid + '" style="position:absolute;left:-9999px">' + x.poids + " " + Vigie.esc(s.nom) + '</label><input id="' + pid + '" value="' + Vigie.esc(poids) + '"' + (lec ? " disabled" : "") + ' style="width:90px"></div></td>' +
          '<td><div class="fd"><label for="' + rid + '" style="position:absolute;left:-9999px">' + x.role + " " + Vigie.esc(s.nom) + '</label><select id="' + rid + '"' + (lec ? " disabled" : "") + ">" +
          ["principal", "secondaire", "secours"].map(function (r) { return '<option value="' + r + '"' + (r === role ? " selected" : "") + ">" + x.roles[r] + "</option>"; }).join("") + "</select></div></td><td>" +
          (ad ? S.boutonIcone(x.retirerS + " : " + Vigie.esc(s.nom), "croix", "retirerS", { g: id, i: i }) : "") + "</td></tr>";
      });
      t += "</tbody></table></div>";
    }
    c += t;
    if (ad) {
      c += S.rangee(S.bouton(x.enregG, { plein: true, icone: "ok", act: "enregG", donnee: id }) + S.bouton(x.ajouterS, { icone: "plus", act: "ajouterS", donnee: id }) +
        S.bouton(x.retirerG, { act: "retirerG", donnee: id }));
      c += '<div class="fg fg2" style="margin-top:14px">' + S.champ(idChamp(id, "def"), x.defautChamp, "degrade_pct", { choix: CHAMPS_GROUPE.map(function (k) { return opt(k, Vigie.esc(libelleChamp(x, k))); }), valeurs: true }) + "</div>" +
        S.rangee(S.bouton(x.defautB, { act: "defautG", donnee: id }));
    }
    return c + S.annonce("dns-g-" + id);
  }

  function groupes(d, lg, x) {
    var gs = cfg(d).groupes, ad = admin(d);
    if (!gs.length) {
      return S.vide(lg, "c12", "caster", x.groupesT, "vide", Vigie.esc(x.aucunGroupe)) + (ad ? S.panneau("c12", "plus", x.nouveauG, "", S.rangee(S.bouton(x.ajouterG, { plein: true, icone: "plus", act: "ajouterG" })) + S.annonce("dns-groupes")) : "");
    }
    var h = gs.map(function (g) {
      var corps = '<h3 style="margin:0 0 8px;font-size:15px">' + x.etatT + "</h3>" + etatGroupe(d, lg, x, g) +
        '<h3 style="margin:22px 0 12px;font-size:15px">' + x.reglagesT + "</h3>" + reglagesGroupe(d, lg, x, g);
      return S.panneau("c12", "caster", Vigie.esc(x.groupe + " « " + g.id + " »"), Vigie.esc(g.nom || x.sansNom), corps);
    }).join("");
    if (ad) { h += S.panneau("c12", "plus", x.nouveauG, "", S.rangee(S.bouton(x.ajouterG, { icone: "plus", act: "ajouterG" })) + S.annonce("dns-groupes")); }
    return h;
  }

  function journal(d, lg, x) {
    var j = d.j, c;
    if (!j) { c = S.message("warn", Vigie.esc(x.jRefus)); }
    else if (j.erreur) { c = j.statut === 403 ? S.message("warn", Vigie.esc(x.jRefus)) : S.message("err", Vigie.esc(x.jErreur + j.erreur)); }
    else if (!(j.journal || []).length) { return S.vide(lg, "c5", "horloge", x.journal, "vide", Vigie.esc(x.jVide)); }
    else {
      c = '<div class="tbl"><table style="min-width:640px"><thead><tr><th>' + x.jDate + "</th><th>" + x.jGroupe + "</th><th>" + x.jQui + "</th><th>" + x.jGenre + "</th><th>" + x.jDetail + "</th></tr></thead><tbody>" +
        j.journal.map(function (e) {
          return '<tr><td class="m">' + Vigie.esc(S.dateHeure(e.at, lg)) + "</td><td>" + Vigie.esc(e.groupe || x.generalJ) + "</td><td>" + Vigie.esc(e.acteur ? x.compte(e.acteur) : x.auto) +
            "</td><td>" + Vigie.esc(x.genres[e.genre] || e.genre) + '</td><td style="white-space:normal">' + Vigie.esc(e.detail || "") + "</td></tr>";
        }).join("") + "</tbody></table></div>";
    }
    return S.panneau("c5", "horloge", x.journal, x.jDroite, c);
  }

  function contenu(lg, d) {
    var x = T[lg];
    S.debut();
    var mode = cfg(d);
    var etat = !mode.allume ? x.eteinte : mode.mode === "actif" ? x.actif : x.blanc;
    var raisons = [etat];
    (d.st.groupes || []).forEach(function (g) {
      if (g.suspendu) { raisons.push(g.id + " · " + x.suspendu); }
      if (g.a_relire) { raisons.push(g.id + " · " + x.aRelire); }
      (g.serveurs || []).forEach(function (s) {
        if (s.mesure === "panne" && (s.publie || s.presence === "inconnu")) {
          raisons.push(s.nom + " · " + (s.presence === "inconnu" ? x.panneDoute : x.pannePubliee));
        }
      });
    });
    return S.enTete(x.titre, Vigie.esc(x.desc)) + S.bilanPage(raisons.join(" · "), raisons.length > 1 ? "warn" : "") +
      '<div class="g">' + general(d, lg, x) + journal(d, lg, x) + groupes(d, lg, x) + "</div>" +
      '<p style="margin:18px 0 0;font-size:13px;color:var(--mut)">' + Vigie.esc(x.note) + "</p>";
  }

  function charger(api) {
    return Promise.all([api("/api/v1/me"), api(BASE + "/settings"), api(BASE + "/status"), S.lireEtat(api, BASE + "/journal?limit=50")]).then(function (r) {
      return { me: r[0], s: r[1], st: r[2], j: r[3] };
    });
  }

  // ---- actions
  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api;
    S.suivre(main, outils);
    // Le choix de la façon de répartir change l'explication (et l'avertissement OVH) : page réécrite
    // tout de suite, le brouillon (déjà noté par suivre) est gardé.
    main.querySelectorAll("select[id$='-mode_repartition']").forEach(function (el) {
      el.addEventListener("change", function () { outils.rendre(); });
    });
    var val = function (id) { var e = main.querySelector("#" + id); return e ? e.value : ""; };
    var tousIds = function () { var ids = []; main.querySelectorAll(".fd input, .fd select").forEach(function (e) { ids.push(e.id); }); return ids; };
    function envoyer(corps, cle, texte, apres) {
      return api(BASE + "/settings", { methode: "PUT", corps: corps }).then(function () {
        S.oublier(tousIds());
        S.annoncer(cle, "ok", texte);
        if (apres) { apres(); }
        return outils.rafraichir();
      }, function (e) { S.annoncer(cle, "err", e && e.message ? e.message : String(e)); outils.rendre(); });
    }
    function relu(g) {  // le groupe tel que le formulaire le montre
      var o = copie(g), id = g.id;
      o.acces = val(idChamp(id, "acces"));
      o.nom = val(idChamp(id, "nom")).trim();
      o.mode_repartition = val(idChamp(id, "mode_repartition"));
      o.si_tous = val(idChamp(id, "si_tous"));
      NUM.forEach(function (k) { var t = val(idChamp(id, k)).trim(); o[k] = /^\d+$/.test(t) ? Number(t) : t; });
      o.secours_seul = val(idChamp(id, "secours_seul")) === "true";
      o.alertes = val(idChamp(id, "alertes")) === "true";
      o.serveurs.forEach(function (s, i) {
        var t = val(idChamp(id, "s" + i + "-poids")).trim();
        s.poids = /^\d+$/.test(t) ? Number(t) : t;
        s.role = val(idChamp(id, "s" + i + "-role")) || s.role;
      });
      return o;
    }
    function groupesAvec(g, nouveau) {  // la liste de tous les groupes, `g` remplacé (ou retiré si nouveau est null)
      var out = [];
      cfg(d).groupes.forEach(function (h) { if (h.id !== g) { out.push(copie(h)); } else if (nouveau) { out.push(nouveau); } });
      return out;
    }
    function retourDefaut(champ, groupe, cle) {
      var corps = { defauts: [groupe ? { champ: champ, groupe: groupe } : { champ: champ }] };
      envoyer(corps, cle, x.defautFait);
    }
    function dialogueForm(titre, champs, ok, action) {
      var corps = '<div class="fg">' + champs + "</div>";
      S.dialogue(titre, corps, [[x.annuler, null, null], [ok, { plein: true }, action]]);
    }
    S.relier(main, {
      general: function (b) {
        var corps = { allume: val("dns-allume") === "true", mode: val("dns-mode"), journal_jours: /^\d+$/.test(val("dns-journal").trim()) ? Number(val("dns-journal").trim()) : val("dns-journal") };
        var c = cfg(d), versActif = corps.mode === "actif" && (c.mode !== "actif" || (corps.allume && !c.allume));
        if (!versActif) { b.disabled = true; envoyer(corps, "dns-general", x.enregistre); return; }
        S.confirmer(x.actifT, Vigie.esc(x.actifTxt), x.actifB, { plein: true }, function () {
          corps.confirmation = d.s.confirm_active;
          return api(BASE + "/settings", { methode: "PUT", corps: corps }).then(function () {
            S.oublier(tousIds()); S.annoncer("dns-general", "ok", x.enregistre);
          });
        }, b);
      },
      defautGeneral: function (b) { b.disabled = true; retourDefaut(val("dns-def-general"), null, "dns-general"); },
      enregG: function (b, id) {
        var g = cfg(d).groupes.filter(function (h) { return h.id === id; })[0];
        b.disabled = true;
        envoyer({ groupes: groupesAvec(id, relu(g)) }, "dns-g-" + id, x.groupeEnreg);
      },
      defautG: function (b, id) { b.disabled = true; retourDefaut(val(idChamp(id, "def")), id, "dns-g-" + id); },
      retirerS: function (b, o) {
        var g = relu(cfg(d).groupes.filter(function (h) { return h.id === o.g; })[0]);
        g.serveurs.splice(o.i, 1);
        b.disabled = true;
        envoyer({ groupes: groupesAvec(o.g, g) }, "dns-g-" + o.g, x.groupeEnreg);
      },
      ajouterS: function (b, id) {
        dialogueForm(x.nouveauS,
          S.champ("dns-ns-nom", x.nomS, "", { aide: x.idAide }) + S.champ("dns-ns-adr", x.adrS, "") + S.champ("dns-ns-sonde", x.sondeS, "") +
          S.champ("dns-ns-poids", x.poidsS, "100") + S.champ("dns-ns-role", x.roleS, "principal", { valeurs: true, choix: ["principal", "secondaire", "secours"].map(function (r) { return opt(r, x.roles[r]); }) }),
          x.ajouter, function (v) {
            var g = relu(cfg(d).groupes.filter(function (h) { return h.id === id; })[0]), p = v.querySelector("#dns-ns-poids").value.trim();
            g.serveurs.push({ nom: v.querySelector("#dns-ns-nom").value.trim(), adresse: v.querySelector("#dns-ns-adr").value.trim(), sonde: v.querySelector("#dns-ns-sonde").value.trim(),
              poids: /^\d+$/.test(p) ? Number(p) : p, role: v.querySelector("#dns-ns-role").value });
            return api(BASE + "/settings", { methode: "PUT", corps: { groupes: groupesAvec(id, g) } }).then(function () { S.annoncer("dns-g-" + id, "ok", x.groupeEnreg); });
          });
      },
      retirerG: function (b, id) {
        S.confirmer(x.retirerGT, Vigie.esc(x.retirerGTxt), x.retirer, { danger: true }, function () {
          return api(BASE + "/settings", { methode: "PUT", corps: { groupes: groupesAvec(id, null) } }).then(function () { S.annoncer("dns-groupes", "ok", x.enregistre); });
        }, b);
      },
      ajouterG: function (b) {
        dialogueForm(x.nouveauG, S.champ("dns-ng-id", x.idG, "", { aide: x.idAide }) + S.champ("dns-ng-nom", x.nomDns, "", { aide: x.nomAide }), x.ajouter, function (v) {
          var nouveau = { id: v.querySelector("#dns-ng-id").value.trim(), nom: v.querySelector("#dns-ng-nom").value.trim() };
          var gs = cfg(d).groupes.map(copie);
          gs.push(nouveau);
          return api(BASE + "/settings", { methode: "PUT", corps: { groupes: gs } }).then(function () { S.annoncer("dns-groupes", "ok", x.enregistre); });
        });
      },
      cycle: function (b, id) {
        var lancer = function () {
          return api(BASE + "/cycle", { methode: "POST", corps: { groupe: id } }).then(function (r) {
            var e = (r.groupes || [])[0] || {};
            if (e.erreur) { S.annoncer("dns-etat-" + id, "err", e.message ? e.erreur + " : " + e.message : e.erreur); }
            else { S.annoncer("dns-etat-" + id, "ok", x.cycleFait(x.decisions[e.decision] || e.decision || "", e.ecrit)); }
          });
        };
        if (cfg(d).mode === "actif") { S.confirmer(x.cycleT, Vigie.esc(x.cycleTxt), x.cycle, { plein: true }, lancer, b); return; }
        b.disabled = true;
        lancer().then(function () { return outils.rafraichir(); }, function (e) { S.annoncer("dns-etat-" + id, "err", e && e.message ? e.message : String(e)); outils.rendre(); });
      },
      revenir: function (b, id) {
        S.confirmer(x.revenirT, Vigie.esc(x.revenirTxt), x.revenirB, { danger: true }, function () {
          return api(BASE + "/groups/" + encodeURIComponent(id) + "/revert", { methode: "POST", corps: { confirmation: "revenir a l'enregistrement d'origine" } }).then(function () {
            S.annoncer("dns-etat-" + id, "ok", x.revenuFait);
          });
        }, b);
      },
      reprendre: function (b, id) {
        b.disabled = true;
        api(BASE + "/groups/" + encodeURIComponent(id) + "/resume", { methode: "POST", corps: {} }).then(function () { S.annoncer("dns-etat-" + id, "ok", x.repris); return outils.rafraichir(); },
          function (e) { S.annoncer("dns-etat-" + id, "err", e && e.message ? e.message : String(e)); outils.rendre(); });
      }
    });
  }

  Vigie.page({ onglet: "serveur.html", sous: "dns-repartition.html", titre: { fr: "DNS dynamique", en: "Dynamic DNS" }, charger: charger, intervalle: 30000,
    contenu: contenu, brancher: brancher, destination: function (id, main) {
      var duree = main.querySelector("#dns-journal");
      if (id === "dns-journal" && duree) { duree.focus(); }
    } });
})();
