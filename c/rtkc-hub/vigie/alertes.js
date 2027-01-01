// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Alertes » (onglet Alertes). Page remplie avec les données du
// hub : GET /api/v1/alerts (en cours, acquittées, résolues depuis 7 jours), POST
// /api/v1/alerts/{id}/ack (opérateur), GET /api/v1/bases (nom des lieux), GET et PATCH
// /api/v1/me/channels (canaux de notification du compte), GET /api/v1/alert-deliveries (« Prévenu
// par » : canaux par lesquels chaque alerte a été envoyée, propre au hub C ; durée gardée réglée
// sur la page « Statistiques »). Les messages des alertes sont écrits par le
// hub, en français.
//
// Partie ajoutée : le lien « Voir par panne » vers la page « À faire », la fenêtre « Réglages des notifications » (champs et boutons), les filtres par niveau et par texte (affichés dès que la liste
// dépasse 10 alertes) et les données jointes aux alertes (affichées seulement quand une alerte en a).
// Le lien et les filtres sont au-dessus de la liste, dans la grille de base (bloc <!-- vigie:ajouts-haut -->,
// décision du propriétaire du 16/12/2026, quatrième amendement du protocole de comparaison) ; les données
// jointes sont dans la partie ajoutée, après les panneaux de base (<!-- vigie:ajouts -->).
/* global Vigie, VA */
(function () {
  "use strict";
  var FILTRES_DES = 10;
  var st = { vue: "encours", niveau: "", q: "", msg: null, lignes: [] };

  var T = {
    fr: {
      titre: "Alertes",
      intro: "Une alerte par problème ; elle se ferme seule quand la condition disparaît. Vous pouvez l’acquitter pour dire qu’elle est prise en main.",
      reglages: "Réglages des notifications", encours: "En cours", acquittees: "Acquittées", resolues: "Résolues, 7 jours",
      veille: "Si le hub ou sa base de données s’arrête",
      veilleOui: function (l) { return "la machine prévient par " + l; }, veilleNon: "personne n’est prévenu",
      veilleX: {
        active: "La machine vérifie le hub chaque minute et prévient après 2 à 3 minutes de panne. Si la machine elle-même s’arrête, seul un veilleur extérieur peut le dire.",
        eteinte: "Réglez un canal dans .env sur la machine : ALERT_WEBHOOK_URL, TELEGRAM_BOT_TOKEN et TELEGRAM_CHAT_ID, ou ALERT_WATCH_EMAIL avec SMTP_URL et SMTP_FROM.",
        absente: "La veille n’est pas installée sur la machine. Elle s’installe avec : sudo ./deploy/update.sh (Linux avec systemd). Sous Windows, elle n’existe pas : réglez un veilleur extérieur.",
        muette: "La veille de la machine ne donne plus signe de vie. À vérifier : systemctl status rtkc-hub-veille.timer",
        illisible: "Le relevé de la veille est illisible. À vérifier : journalctl -u rtkc-hub-veille" },
      veilleEchec: "Son dernier message n’est pas parti : vérifiez le canal avec « sudo python3 deploy/host/veille-hub.py --essai ». Un essai réussi efface cet avertissement.",
      veilleInconnu: "inconnu",
      reseau: "Alertes du réseau",
      sansCanal: "Personne ne sera prévenu. Configurez un canal sur le hub ou réglez le courriel et ajoutez votre adresse.",
      parCourriel: "Les administrateurs qui ont une adresse reçoivent les alertes par courriel.",
      autreCanal: "Telegram ou un webhook est configuré pour le réseau.",
      essai: "Envoyer un courriel d’essai", envoi: "Envoi en cours…",
      accepte: "Le serveur a accepté le message. Vérifiez votre boîte de réception et les indésirables.",
      refus: "Le serveur de courriel a refusé les identifiants. Vérifiez SMTP_URL dans .env.",
      rate: "Envoi non confirmé. Vérifiez votre adresse et les réglages de courriel du hub.",
      cadence: "Un seul essai par minute. Attendez puis recommencez.",
      canaux: "Canaux de notification", courriel: "Courriel", telegram: "Telegram", webhook: "Webhook", nonRegle: "non réglé",
      francais: "Les messages des alertes restent en français, quelle que soit la langue de la page.",
      acquitter: "Acquitter", serveur: "serveur du hub", parPanne: "Voir par panne, le plus urgent d’abord",
      pasAcquittee: "Pas encore acquittée",
      prevenu: function (l) { return "Prévenu par : " + l; }, personne: "—", echecEnvoi: "échec",
      canauxEnvoi: { email: "courriel", telegram: "Telegram", webhook: "webhook" },
      acquitteePar: function (q, w) { return "Acquittée par " + q + " · " + w; },
      resolue: function (w) { return "Résolue · " + w; },
      donnees: "données jointes", donneesT: "Données jointes aux alertes", filtresT: "Filtrer les alertes",
      videT: "Rien encore enregistré",
      vide: { encours: "Les alertes en cours apparaîtront ici si quelque chose demande votre attention.",
        acquittees: "Les alertes acquittées et pas encore résolues apparaîtront ici.",
        resolues: "Les alertes résolues ces 7 derniers jours apparaîtront ici." },
      inconnuT: "Donnée inconnue", inconnu: "Les alertes n’ont pas pu être chargées. La valeur n’est pas zéro : elle n’est pas connue.",
      canauxInconnu: "Les canaux de notification n’ont pas pu être lus. La valeur n’est pas zéro : elle n’est pas connue.",
      reessayer: "Réessayer",
      filtres: "Filtrer", niveau: "Niveau", tous: "tous", critique: "critique", avertissement: "avertissement", info: "information",
      recherche: "Base, source, message ou clé", aucuneFiltre: "Aucune alerte ne correspond aux filtres.",
      dlgIntro: "Les alertes des bases dont vous êtes propriétaire vous sont envoyées par ces canaux. Un champ vide coupe le canal.",
      dlgTelegram: "Telegram : identifiant de la conversation", dlgWebhook: "Webhook : adresse https",
      sansCourriel: "Aucun serveur de courriel n’est réglé sur le hub (SMTP_URL, SMTP_FROM) : l’adresse est gardée pour plus tard.",
      sansTelegram: "Telegram n’est pas réglé sur le hub (TELEGRAM_BOT_TOKEN) : l’identifiant est gardé pour plus tard.",
      annuler: "Annuler", enregistrer: "Enregistrer", enregistre: "Canaux de notification enregistrés.",
      dlgMdp: "Mot de passe actuel", dlgMdpAide: "Demandé pour changer l’adresse de courriel : elle sert aussi à « mot de passe oublié ».",
      mdpRequis: "Entrez votre mot de passe actuel pour changer l’adresse de courriel.", mdpFaux: "Mot de passe incorrect.",
      acquittee: "Alerte acquittée.", dejaAcquittee: "Alerte déjà acquittée.", echec: function (m) { return "Refusé par le hub : " + m; }
    },
    en: {
      titre: "Alerts",
      intro: "One alert per problem; it closes by itself when the condition goes away. You can acknowledge it to say it is being handled.",
      reglages: "Notification settings", encours: "Ongoing", acquittees: "Acknowledged", resolues: "Resolved, 7 days",
      veille: "If the hub or its database stops",
      veilleOui: function (l) { return "the machine warns by " + l; }, veilleNon: "nobody is warned",
      veilleX: {
        active: "The machine checks the hub every minute and warns after 2 to 3 minutes of outage. If the machine itself stops, only an outside watcher can tell.",
        eteinte: "Set a channel in .env on the machine: ALERT_WEBHOOK_URL, TELEGRAM_BOT_TOKEN and TELEGRAM_CHAT_ID, or ALERT_WATCH_EMAIL with SMTP_URL and SMTP_FROM.",
        absente: "The watch is not installed on the machine. It is installed by: sudo ./deploy/update.sh (Linux with systemd). It does not exist on Windows: set up an outside watcher.",
        muette: "The machine’s watch no longer reports. Check: systemctl status rtkc-hub-veille.timer",
        illisible: "The watch report cannot be read. Check: journalctl -u rtkc-hub-veille" },
      veilleEchec: "Its last message was not sent: check the channel with “sudo python3 deploy/host/veille-hub.py --essai”. A successful test clears this warning.",
      veilleInconnu: "unknown",
      reseau: "Network alerts",
      sansCanal: "No one will be notified. Set up a channel on the hub or configure email and add your address.",
      parCourriel: "Administrators with an email address receive alerts by email.",
      autreCanal: "Telegram or a webhook is configured for the network.",
      essai: "Send a test email", envoi: "Sending…",
      accepte: "The server accepted the message. Check your inbox and spam folder.",
      refus: "The mail server rejected the credentials. Check SMTP_URL in .env.",
      rate: "Delivery not confirmed. Check your address and the hub’s email settings.",
      cadence: "One test per minute. Wait, then try again.",
      canaux: "Notification channels", courriel: "Email", telegram: "Telegram", webhook: "Webhook", nonRegle: "not set",
      francais: "Alert messages stay in French, whatever the page language.",
      acquitter: "Acknowledge", serveur: "hub server", parPanne: "View by failure, most urgent first",
      pasAcquittee: "Not acknowledged yet",
      prevenu: function (l) { return "Notified by: " + l; }, personne: "—", echecEnvoi: "failed",
      canauxEnvoi: { email: "email", telegram: "Telegram", webhook: "webhook" },
      acquitteePar: function (q, w) { return "Acknowledged by " + q + " · " + w; },
      resolue: function (w) { return "Resolved · " + w; },
      donnees: "attached data", donneesT: "Data attached to alerts", filtresT: "Filter the alerts",
      videT: "Nothing recorded yet",
      vide: { encours: "Ongoing alerts will appear here if something needs your attention.",
        acquittees: "Acknowledged alerts not yet resolved will appear here.",
        resolues: "Alerts resolved in the last 7 days will appear here." },
      inconnuT: "Data unknown", inconnu: "The alerts could not be loaded. The value is not zero: it is not known.",
      canauxInconnu: "The notification channels could not be read. The value is not zero: it is not known.",
      reessayer: "Try again",
      filtres: "Filter", niveau: "Level", tous: "all", critique: "critical", avertissement: "warning", info: "information",
      recherche: "Base, source, message or key", aucuneFiltre: "No alert matches the filters.",
      dlgIntro: "Alerts on the bases you own are sent to you through these channels. An empty field turns the channel off.",
      dlgTelegram: "Telegram: chat identifier", dlgWebhook: "Webhook: https address",
      sansCourriel: "No mail server is set on the hub (SMTP_URL, SMTP_FROM): the address is kept for later.",
      sansTelegram: "Telegram is not set on the hub (TELEGRAM_BOT_TOKEN): the identifier is kept for later.",
      annuler: "Cancel", enregistrer: "Save", enregistre: "Notification channels saved.",
      dlgMdp: "Current password", dlgMdpAide: "Asked to change the email address: it is also used for “forgot password”.",
      mdpRequis: "Enter your current password to change the email address.", mdpFaux: "Wrong password.",
      acquittee: "Alert acknowledged.", dejaAcquittee: "Alert already acknowledged.", echec: function (m) { return "Refused by the hub: " + m; }
    }
  };
  // Familles d'alertes connues (début de la clé) : titre court ; le message du hub vient ensuite.
  // Une alerte d'une autre famille a son message pour titre.
  var FAMILLES = [
    ["base:unstable:", "Base instable", "Unstable base"],
    ["base:silent:", "Base muette", "Silent base"], ["bases:silence", "Plusieurs bases muettes", "Several silent bases"], ["qc:position:", "Position décalée", "Position offset"],
    ["qc:latency:", "Latence élevée", "High latency"], ["qc:crc:", "Erreurs de contrôle (CRC)", "Checksum errors (CRC)"],
    ["qc:duplicate:", "Flux en double", "Duplicate stream"], ["qc:score:", "Qualité en baisse", "Quality dropping"],
    ["qc:unreachable:", "Base injoignable", "Base unreachable"], ["ppp:offset:", "Écart de la position PPP", "PPP position offset"],
    ["ppp:silent:", "PPP sans solution", "PPP without solution"], ["hybrid:inconsistent:", "Désaccord RTK et PPP", "RTK and PPP disagree"],
    ["fleet:", "Mode commun", "Common mode"], ["base:register:", "Nouvelle base en validation", "New base awaiting validation"],
    ["watch:moved:", "Antenne déplacée", "Antenna moved"], ["caster:down", "Caster arrêté", "Caster down"],
    ["hub:poller", "Tâches de fond arrêtées", "Background tasks stopped"],
    ["hub:archives", "Dossier des archives fermé en écriture", "Archive folder cannot be written"],
    ["caster:fichier_refuse", "Fichier refusé par le caster", "File refused by the caster"],
    ["frontal:down", "Frontal arrêté", "Front end down"], ["dns-repartition:", "DNS dynamique", "Dynamic DNS"],
    ["survey-request:", "Nouvelle moyenne demandée par la Station", "New average requested by the Station"]
  ];
  // Demande de nouvelle moyenne (contrat 23, propre au hub C) : on y répond sur la fiche de la base.
  var REPONDRE = { fr: "Répondre sur la fiche de la base", en: "Answer on the base page" };
  function famille(cle, lg) {
    for (var i = 0; i < FAMILLES.length; i++) {
      if (String(cle).indexOf(FAMILLES[i][0]) === 0) { return FAMILLES[i][lg === "en" ? 2 : 1]; }
    }
    return null;
  }
  var NIVEAUX = { critical: ["err", "var(--errt)", "var(--err)", "stop"], warning: ["warn", "var(--warnt)", "var(--warn)", "warn"],
    info: ["mut", "var(--mut)", "var(--mut)", "clock"] };

  function operateur(me) { return !!me && (me.role === "operator" || me.role === "admin"); }
  function tableauOk(x) { return Array.isArray(x); }

  function listes(d) {
    var semaine = Date.now() - 7 * 86400000;
    var o = tableauOk(d.ouvertes) ? d.ouvertes : null, r = tableauOk(d.resolues) ? d.resolues : null;
    return {
      encours: o && o.filter(function (a) { return !a.acked_at; }),
      acquittees: o && o.filter(function (a) { return !!a.acked_at; }),
      resolues: r && r.filter(function (a) { var t = VA.date(a.resolved_at); return t && t.getTime() >= semaine; })
    };
  }

  // Canaux par lesquels l'alerte a été envoyée (réseau et propriétaire de la base confondus), dans
  // l'ordre courriel, Telegram, webhook ; un canal qui n'a jamais réussi est marqué « échec ».
  // null : historique illisible.
  function prevenus(a, d, t) {
    if (!Array.isArray(d.envois)) { return null; }
    var etat = {};
    d.envois.forEach(function (e) {
      if (String(e.alert_id) !== String(a.id)) { return; }
      etat[e.channel] = etat[e.channel] || !!e.ok;
    });
    var l = ["email", "telegram", "webhook"].filter(function (c) { return Object.prototype.hasOwnProperty.call(etat, c); }).map(function (c) {
      return etat[c] ? t.canauxEnvoi[c] : t.canauxEnvoi[c] + ' <span style="color:var(--errt)">(' + t.echecEnvoi + ")</span>";
    });
    return l.length ? l.join(", ") : t.personne;
  }

  function ligne(a, lg, t, d, op) {
    var n = NIVEAUX[a.level] || NIVEAUX.info, esc = VA.esc;
    var fam = famille(a.key, lg);
    var lieu = a.mountpoint ? (d.noms[a.mountpoint] || a.mountpoint) : t.serveur;
    // « Prévenu par », puis l'acquittement et la résolution quand il y en a ; sans
    // historique des envois lisible, le suivi seul, comme avant.
    var etapes = [];
    var debut = a.opened_at && VA.date(a.opened_at), fin = a.resolved_at && VA.date(a.resolved_at);
    if (debut) { etapes.push((lg === "fr" ? "Ouverte · " : "Opened · ") + VA.jourHeure(a.opened_at, lg)); }
    if (debut && fin && fin >= debut) {
      var minutes = Math.floor((fin - debut) / 60000);
      etapes.push(minutes ? minutes + " min" : "&lt; 1 min");
    }
    if (a.resolved_at) { etapes.push(t.resolue(VA.jourHeure(a.resolved_at, lg))); }
    if (a.acked_at) { etapes.push(t.acquitteePar(esc(a.acked_by || "?"), VA.jourHeure(a.acked_at, lg))); }
    var pv = prevenus(a, d, t);
    if (pv === null) { if (!a.resolved_at && !a.acked_at) { etapes.push(t.pasAcquittee); } }
    else {
      if (!a.resolved_at && !a.acked_at && !op) { etapes.unshift(t.pasAcquittee); }
      etapes.unshift(t.prevenu(pv));
    }
    var suivi = etapes.join(" · ");
    return '<div class="al-ligne" style="display:flex;gap:12px;align-items:flex-start;padding:14px 0;border-top:1px solid var(--line);flex-wrap:wrap"><span style="color:' + n[1] +
      ';display:flex;padding-top:2px">' + VA.ico(n[3], 18, n[2], 2) + '</span><div style="flex:1 1 260px;min-width:0;display:flex;flex-direction:column;gap:3px">' +
      '<span style="font-weight:600;font-size:14.5px">' + esc(fam || window.VigieCauses.sansCause(a.message)) + ' <span style="font-family:' + VA.MONO +
      ';font-size:12px;font-weight:400;color:var(--mut)">' + esc(a.key) + "</span></span>" +
      '<span style="font-size:13.5px;color:var(--ink2)">' + esc(lieu) + (fam ? " · " + esc(window.VigieCauses.sansCause(a.message)) : "") + "</span>" +
      '<span style="font-size:12px;color:var(--mut)">' + suivi + "</span>" +
      (!a.resolved_at && a.mountpoint && String(a.key).indexOf("survey-request:") === 0 ? '<a href="base.html#' + encodeURIComponent(a.mountpoint) +
        '" style="font-size:13px;color:var(--ink);text-decoration:underline">' + REPONDRE[lg === "en" ? "en" : "fr"] + "</a>" : "") + "</div>" +
      (op && !a.acked_at && !a.resolved_at ? VA.bouton(t.acquitter) : "") + "</div>";
  }

  function aDesDonnees(a) { return a.data !== null && a.data !== undefined; }
  // Partie ajoutée : données jointes aux alertes affichées (une ligne repliable par alerte).
  function carteDonnees(lg, t, l) {
    var esc = VA.esc;
    return VA.carte("list", t.donneesT, VA.nb(l.length, lg), l.map(function (a) {
      return '<details style="padding:10px 0;border-top:1px solid var(--line);font-size:13px;color:var(--ink2)"><summary style="cursor:pointer">' +
        '<span style="font-family:' + VA.MONO + ';font-size:12px">' + esc(a.key) + "</span> · " + t.donnees + '</summary><pre style="margin:6px 0 0;white-space:pre-wrap;font-size:12px;color:var(--mut);font-family:' +
        VA.MONO + '">' + esc(JSON.stringify(a.data, null, 2)) + "</pre></details>";
    }).join(""), "c12", ' id="al-donnees"');
  }

  function filtres(lg, t) {
    return '<div class="fg fg2">' +
      VA.champ(t.niveau, st.niveau, { id: "al-niveau", options: [["", t.tous], ["critical", t.critique], ["warning", t.avertissement], ["info", t.info]] }) +
      VA.champ(t.filtres, st.q, { id: "al-q", type: "search", aide: t.recherche }) + "</div>";
  }
  function filtrer(l) {
    var q = st.q.toLowerCase();
    return l.filter(function (a) {
      return (!st.niveau || a.level === st.niveau) &&
        (!q || [a.mountpoint, a.source, a.message, a.key].some(function (v) { return v && String(v).toLowerCase().indexOf(q) >= 0; }));
    });
  }

  // L'identité doit rester stricte. Deux pannes sur un même montage ne sont
  // pas forcément liées. La liste chargée est bornée à 500 alertes résolues.
  function episodes(montrees, d, lg, t, op) {
    var historique = st.vue === "resolues", groupes = new Map(), vus = new Set();
    function cle(a) { return a.key ? JSON.stringify([a.source, a.mountpoint, a.key]) : null; }
    (historique ? montrees : listes(d).resolues || []).forEach(function (a) {
      var k = cle(a);
      if (!k) { return; }
      if (!groupes.has(k)) { groupes.set(k, []); }
      groupes.get(k).push(a);
    });
    groupes.forEach(function (g) { g.sort(function (a, b) { return VA.date(b.resolved_at) - VA.date(a.resolved_at); }); });
    return montrees.map(function (a) {
      var k = cle(a), g = groupes.get(k) || [];
      if (historique && g.length) {
        if (vus.has(k)) { return ""; }
        vus.add(k);
        a = g[0];
        g = g.slice(1);
      } else {
        var debut = a.opened_at && VA.date(a.opened_at);
        g = g.filter(function (x) { return debut && VA.date(x.resolved_at) <= debut; });
      }
      var html = ligne(a, lg, t, d, op);
      if (!g.length) { return html; }
      var label = lg === "fr" ? "Résolutions précédentes affichées sur 7 jours" : "Previous resolutions shown over 7 days";
      return html + '<details style="margin:0 12px 12px"><summary style="cursor:pointer;padding:8px 0">' +
        label + " · " + g.length + "</summary>" + g.map(function (x) { return ligne(x, lg, t, d, false); }).join("") + "</details>";
    }).join("");
  }

  function resultats(liste, d, lg) {
    var t = T[lg], op = operateur(d.me), montrees = filtrer(liste);
    st.lignes = montrees;
    var joints = montrees.filter(aDesDonnees);
    return {
      lignes: montrees.length ? episodes(montrees, d, lg, t, op) : VA.etat("vide", t.videT, t.aucuneFiltre),
      joints: joints.length ? carteDonnees(lg, t, joints) : ""
    };
  }

  // Veille du hub par la machine (« watch » de GET /api/v1/me/channels) : qui prévient quand le hub ne le peut plus.
  function veille(v, t) {
    var x = v && t.veilleX[v.etat];
    if (!x) { return VA.cv(t.veille, t.veilleInconnu, null); }
    var oui = v.etat === "active" && Array.isArray(v.canaux) && v.canaux.length, echec = oui && v.envoi_ok === false;
    return VA.cv(t.veille, oui ? t.veilleOui(v.canaux.map(function (c) { return t.canauxEnvoi[c] || VA.esc(c); }).join(", ")) : t.veilleNon,
      oui && !echec ? "var(--okt)" : "var(--warnt)") + VA.note(echec ? t.veilleEchec : x);
  }

  function reseau(c, t) {
    var r = c.network;
    if (!r || typeof r.email !== "boolean" || typeof r.other !== "boolean") { return ""; }
    var texte = r.email ? t.parCourriel : (r.other ? t.autreCanal : t.sansCanal);
    var h = '<div id="al-reseau"><p><strong>' + VA.esc(t.reseau) + "</strong></p>" + VA.note(texte);
    if (r.email && c.email_available && c.email) {
      h += VA.bouton(t.essai) + '<p id="al-resultat-essai" role="status"></p>';
    }
    return h + "</div>";
  }

  function contenu(lg, d) {
    var t = T[lg], L = listes(d), esc = VA.esc;
    var compte = function (l) { return l ? VA.nb(l.length, lg) : "—"; };
    var h = VA.entetePage(t.titre, t.intro, VA.bouton(t.reglages, { icone: "sliders" }));
    h += VA.pastilles([[t.encours, compte(L.encours), st.vue === "encours"], [t.acquittees, compte(L.acquittees), st.vue === "acquittees"],
      [t.resolues, compte(L.resolues), st.vue === "resolues"]]);
    if (L.encours) {
      var critiques = L.encours.filter(function (a) { return a.level === "critical"; }).length;
      h += VA.bilan(t.encours + " · " + compte(L.encours) + " · " + t.critique + " · " + VA.nb(critiques, lg), L.encours.length ? "warn" : "");
    }
    // Lien vers « À faire » (a-faire.html), qui range les mêmes alertes par panne : en tête, dès qu'une alerte est ouverte.
    var parPanne = L.encours && L.encours.length + L.acquittees.length ? '<p id="al-par-panne" class="c12" style="margin:0"><a href="a-faire.html" style="' +
      'display:inline-flex;align-items:center;min-height:40px;color:var(--ink);font-weight:600;text-decoration:underline;text-underline-offset:3px">' + t.parPanne + "</a></p>" : "";
    var liste = L[st.vue], corps, ajouts = "", haut = parPanne;
    st.lignes = [];
    if (!liste) {
      corps = VA.etat("inconnu", t.inconnuT, t.inconnu, { href: "alertes.html", texte: t.reessayer, attrs: " data-reessayer" });
    } else if (!liste.length) {
      corps = VA.etat("vide", t.videT, t.vide[st.vue]);
    } else {
      var resultat = resultats(liste, d, lg);
      corps = resultat.lignes;
      ajouts = resultat.joints;
      if (liste.length > FILTRES_DES || st.niveau || st.q) { haut = VA.carte("sliders", t.filtresT, "", parPanne + filtres(lg, t), "c12", ' id="al-filtres"'); }
    }
    var titre = st.vue === "encours" ? t.encours : st.vue === "acquittees" ? t.acquittees : t.resolues;
    var g = VA.carte("bell", titre, compte(liste), corps, "c8");
    var c = d.canaux, cc;
    if (VA.enErreur(c)) {
      cc = VA.etat("inconnu", t.inconnuT, t.canauxInconnu, { href: "alertes.html", texte: t.reessayer, attrs: " data-reessayer" });
    } else {
      var v = function (x) { return x ? [esc(x), "var(--okt)"] : [t.nonRegle, null]; };
      var a = v(c.email), b = v(c.telegram_chat_id), w = v(c.webhook_url);
      cc = VA.cv(t.courriel, a[0], a[1]) + VA.cv(t.telegram, b[0], b[1]) + VA.cv(t.webhook, w[0], w[1]) + VA.note(t.francais);
      if (d.me && d.me.role === "admin") { cc += reseau(c, t); }
    }
    if (operateur(d.me)) { cc += '<div id="al-veille" style="margin-top:14px">' + veille(VA.enErreur(d.canaux) ? null : d.canaux.watch, t) + "</div>"; }
    g += VA.carte("sliders", t.canaux, "", cc, "c4");
    // Fonctions ajoutées : lien « par panne » et filtres en haut (bloc vigie:ajouts-haut, avant les
    // panneaux de base), données jointes après les panneaux de base (partie ajoutée).
    return (st.msg ? VA.message(st.msg[0], st.msg[1]) : "") + h + '<div class="g">' +
      (haut ? "<!-- vigie:ajouts-haut -->" + haut + "<!-- /vigie:ajouts-haut -->" : "") + g + "</div>" +
      (ajouts || haut ? '<!-- vigie:ajouts --><div id="al-joints" class="g"' + (ajouts ? "" : " hidden") + '>' + ajouts + "</div>" : "");
  }

  function reglages(d, outils) {
    var lg = outils.langue(), t = T[lg], c = VA.enErreur(d.canaux) ? {} : d.canaux;
    var corps = "<p>" + t.dlgIntro + '</p><div class="fg" style="margin-top:14px">' +
      VA.champ(t.courriel, c.email || "", { id: "al-courriel", type: "email", max: 254, aide: c.email_available === false ? t.sansCourriel : "" }) +
      VA.champ(t.dlgTelegram, c.telegram_chat_id || "", { id: "al-telegram", max: 64, aide: c.telegram_available === false ? t.sansTelegram : "" }) +
      VA.champ(t.dlgWebhook, c.webhook_url || "", { id: "al-webhook", type: "url", max: 2000 }) +
      '</div><div id="al-dlg-msg" style="margin-top:12px"></div>';
    VA.dialogue(t.reglages, corps, VA.bouton(t.annuler) + VA.bouton(t.enregistrer, { plein: true, icone: "check" }), function (dlg) {
      var b = dlg.querySelectorAll(".pied button");
      b[0].addEventListener("click", VA.fermer);
      // Changer le courriel du compte : le hub exige le mot de passe actuel (le courriel reçoit le
      // lien de « mot de passe oublié »). Le champ n'existe que tant que l'adresse saisie diffère de
      // celle du compte ; le mot de passe n'est gardé nulle part (il part avec la fenêtre).
      var ic = dlg.querySelector("#al-courriel"), actuel = c.email || "";
      var msg = function (texte) { dlg.querySelector("#al-dlg-msg").innerHTML = texte ? VA.message("err", texte) : ""; };
      var champMdp = function () {
        var im = dlg.querySelector("#al-mdp"), change = ic.value.trim() !== actuel;
        if (change && !im) {
          ic.closest(".fd").insertAdjacentHTML("afterend", VA.champ(t.dlgMdp, "", { id: "al-mdp", type: "password", auto: "current-password", aide: t.dlgMdpAide }));
        } else if (!change && im) {
          im.closest(".fd").remove();
        }
      };
      ic.addEventListener("input", champMdp);
      b[1].addEventListener("click", function () {
        champMdp();
        var corpsReq = { email: ic.value.trim(), telegram_chat_id: dlg.querySelector("#al-telegram").value.trim(),
          webhook_url: dlg.querySelector("#al-webhook").value.trim() };
        var im = dlg.querySelector("#al-mdp");
        if (im) {
          if (!im.value) { msg(t.mdpRequis); im.focus(); return; }
          corpsReq.current_password = im.value;
        }
        b[1].disabled = true;
        outils.api("/api/v1/me/channels", { methode: "PATCH", corps: corpsReq }).then(function () {
          VA.fermer();
          st.msg = ["ok", t.enregistre];
          outils.rafraichir();
        }, function (e) {
          b[1].disabled = false;
          if (e instanceof Vigie.Muet) { return; }
          if (im && /mot de passe incorrect/.test(e.message || "")) {
            im.value = "";
            msg(t.mdpFaux);
            im.focus();
            return;
          }
          msg(t.echec(e.message));
          // Le hub peut avoir enregistré le courriel avant de refuser un autre champ (webhook) :
          // l'adresse du compte est relue, pour ne pas redemander le mot de passe.
          if (im) {
            outils.api("/api/v1/me/channels").then(function (r) {
              if (r && document.contains(dlg)) { actuel = r.email || ""; champMdp(); }
            }, function () {});
          }
        });
      });
    });
  }

  Vigie.page({
    onglet: "alertes.html", sous: "alertes.html", titre: { fr: "Alertes", en: "Alerts" }, intervalle: 60000,
    charger: function (api) {
      return Promise.all([VA.lire(api, "/api/v1/me"), VA.lire(api, "/api/v1/alerts?open=true&limit=2000"),
        VA.lire(api, "/api/v1/alerts?open=false&limit=500"), VA.lire(api, "/api/v1/bases?limit=2000"), VA.lire(api, "/api/v1/me/channels?watch=true"),
        VA.lire(api, "/api/v1/alert-deliveries")])
        .then(function (r) {
          var noms = {};
          ((r[3] && r[3].items) || []).forEach(function (b) { if (b && b.mountpoint) { noms[b.mountpoint] = b.identifier || b.mountpoint; } });
          return { me: VA.enErreur(r[0]) ? null : r[0], ouvertes: r[1], resolues: r[2], noms: noms, canaux: r[4], envois: r[5] };
        });
    },
    contenu: function (lg, d) { return contenu(lg, d); },
    brancher: function (main, d, outils) {
      var t = T[outils.langue()];
      VA.reessayer(main, outils);
      var essai = main.querySelector("#al-reseau button");
      if (essai) {
        essai.addEventListener("click", function () {
          var resultat = main.querySelector("#al-resultat-essai");
          essai.disabled = true;
          resultat.textContent = t.envoi;
          outils.api("/api/v1/alert-deliveries/test-email", { methode: "POST", corps: {} }).then(function (rep) {
            resultat.textContent = rep && rep.ok === true ? t.accepte : t.rate;
          }, function (e) {
            resultat.textContent = e && e.code === "smtp_auth" ? t.refus : e && e.code === "rate_limited" ? t.cadence : t.rate;
          }).finally(function () { essai.disabled = false; });
        });
      }
      var ph = main.querySelector(".ph button");
      if (ph) { ph.addEventListener("click", function () { reglages(d, outils); }); }
      var vues = ["encours", "acquittees", "resolues"];
      main.querySelectorAll(".ph + div > a").forEach(function (a, i) {
        a.addEventListener("click", function (ev) { ev.preventDefault(); st.vue = vues[i]; st.msg = null; outils.rendre(); });
      });
      var niv = main.querySelector("#al-niveau"), q = main.querySelector("#al-q");
      // Ne remplacer que les résultats : le champ et sa sélection restent en place.
      function filtrerIci() {
        var lg = outils.langue(), source = listes(d)[st.vue];
        if (!source) { return; }
        var resultat = resultats(source, d, lg);
        var liste = main.querySelector("section.c8"), joints = main.querySelector("#al-joints");
        while (liste.childElementCount > 1) { liste.lastElementChild.remove(); }
        liste.insertAdjacentHTML("beforeend", resultat.lignes);
        if (joints) { joints.hidden = !resultat.joints; joints.innerHTML = resultat.joints; }
        brancherLignes();
      }
      if (niv) { niv.addEventListener("change", function () { st.niveau = niv.value; filtrerIci(); }); }
      if (q) { q.addEventListener("input", function () { st.q = q.value.trim(); filtrerIci(); }); }
      function brancherLignes() {
        var liste = main.querySelector("section.c8");
        if (!liste) { return; }
        var lignes = liste.querySelectorAll(":scope > .al-ligne");
        lignes.forEach(function (div, i) {
          var a = st.lignes[i], b = div.querySelector(":scope > button");
          if (!a || !b) { return; }
          // Une ligne filtrée peut être réutilisée après relecture pour une autre alerte.
          b.onclick = function () {
            b.disabled = true;
            outils.api("/api/v1/alerts/" + encodeURIComponent(a.id) + "/ack", { methode: "POST" }).then(function (r) {
              st.msg = r && r.ok === false ? ["mut", t.dejaAcquittee] : ["ok", t.acquittee];
              outils.rafraichir();
            }, function (e) {
              b.disabled = false;
              if (e instanceof Vigie.Muet) { return; }
              st.msg = ["err", t.echec(e.message)];
              outils.rendre();
            });
          };
        });
      }
      brancherLignes();
    }
  });
})();
