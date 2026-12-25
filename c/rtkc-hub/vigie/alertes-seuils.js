// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Alertes › Seuils et escalade » (propre au hub C,
// docs/hub-c/alertes-escalade.md). Elle réunit les principaux seuils que le hub applique déjà, sans en inventer
// (ce qui n'y est pas : texte « absents ») :
//   GET /api/v1/alert-thresholds   seuils réglés par l'environnement du hub et valeurs fixes (lecture) ;
//   GET /api/v1/caster/settings    « Source muette » : si elle est réglée, elle remplace
//                                  ALERT_SILENT_AFTER_S pour les bases locales (réglée page Caster) ;
//   GET, PATCH /api/v1/watch       surveillance des bases : trois seuils (opérateur) ;
//   GET, PATCH /api/v1/ppp         écart de la position PPP (opérateur) ;
//   GET, PUT /api/v1/alert-escalation  escalade vers une deuxième personne, ÉTEINTE d'origine
//                                  (administrateur ; adresses montrées à lui seul).
// Ouvrir la page n'écrit rien. Un bouton « Enregistrer » n'envoie que les champs de sa carte.
/* global Vigie, VA */
(function () {
  "use strict";
  var ESC = "/api/v1/alert-escalation";
  var T = {
    fr: {
      titre: "Seuils et escalade",
      intro: "Les principaux seuils qui décident du départ d’une alerte, au même endroit, et qui prévenir si personne ne répond.",
      deux: " : ", active: "activé", coupe: "coupé",
      escT: "Prévenir une deuxième personne", escX: "Quand une alerte reste ouverte sans que personne ne l’acquitte, le hub prévient une deuxième personne. Chaque alerte n’est signalée qu’une fois, et une deuxième si elle passe d’avertissement à critique ; les alertes sont réunies, avec un message toutes les 5 minutes au plus.",
      escOrigine: "Éteint d’origine.", escOk: "Une alerte acquittée ou résolue à temps n’est jamais signalée.",
      delai: "Délai sans réponse (minutes)", delaiA: function (a, b) { return "De " + a + " à " + b + " minutes après l’ouverture de l’alerte, ou après son passage à critique."; },
      quelles: "Alertes concernées", critiques: "critiques seulement", toutes: "critiques et avertissements",
      courriel: "Courriel de la deuxième personne", webhook: "Webhook de la deuxième personne", webhookA: "Adresse https, par exemple celle d’une passerelle SMS. Vide : pas de webhook.",
      courrielA: "Vide : pas de courriel.", sansSmtp: "Aucun serveur de courriel n’est réglé sur le hub (SMTP_URL, SMTP_FROM) : aucun courriel ne partira. Réglez-le ou donnez un webhook.",
      manque: "Donnez d’abord un courriel ou un webhook.", delaiKo: function (a, b) { return "Délai : un nombre entier de " + a + " à " + b + " minutes."; },
      illisible: "Le réglage gardé en base est illisible : l’escalade est coupée. Enregistrez-le de nouveau.",
      escAdmin: "Ce réglage est réservé à l’administrateur.", regle: "réglé", nonRegle: "non réglé",
      escEn: function (on) { return on ? "Escalade activée." : "Escalade coupée."; },
      recents: "Dernières alertes signalées à la deuxième personne", aucune: "Aucune alerte signalée pour l’instant.", alerteN: function (n) { return "alerte n° " + n; },
      cCourriel: "courriel", cWebhook: "webhook",
      flux: "Flux des bases", surveillance: "Surveillance des bases", ppp: "Position PPP des bases", controle: "Rovers de contrôle", serveur: "Serveur et hub",
      env: "Une valeur suivie d’un nom en majuscules se règle dans le fichier .env du hub, puis en redémarrant ses services. Les autres sont fixes.",
      envCtl: "Le hub se connecte lui-même comme un rover et mesure ce qu’il reçoit. Une valeur suivie d’un nom en majuscules se règle dans le fichier .env du hub, puis en redémarrant ses services.",
      fixes: "Valeurs fixes du programme, sauf la copie hors machine : elle se règle dans la sauvegarde du serveur (BACKUP_OFFSITE_MAX_HOURS), et la valeur montrée est celle d’origine.",
      absents: "Pas montrés ici : le diagnostic des bases (réseau, matériel), la règle « muette 30 min » (page Modération), les flux en double, les corrections SSR et le PPP sans solution, OSNMA, les mises à jour de récepteurs, les connexions et la vie privée, la répartition DNS, les conteneurs arrêtés et la santé des disques, les sources météo.",
      etats: { "default": "valeur d’origine", set: "réglé", clamped: "hors bornes, ramené à la borne", unreadable: "illisible", fixed: "valeur fixe" },
      etatDe: { "serveur.offsite_backup_h": "valeur d’origine, se règle dans la sauvegarde du serveur" },
      origine: function (v) { return "origine " + v; },
      muette: "Source muette (page Caster)", muetteX: "Remplace « Base muette après » pour les bases de ce hub.", reglerCaster: "Régler « Source muette » sur la page Caster",
      n: { "flux.silent_after_s": "Base muette après", "flux.latency_warn_ms": "Latence moyenne au-delà de", "flux.position_warn_m": "Position annoncée à plus de",
        "flux.crc_ratio_warn": "Trames rejetées (CRC) au-delà de", "flux.score_min": "Score santé sous", "flux.bench_spread_m": "Bases d’un même banc écartées de plus de",
        "controle.first_frame_warn_ms": "Première trame après plus de", "controle.latency_warn_ms": "Corrections plus vieilles que", "controle.min_sats": "Satellites, au moins",
        "controle.raise_after": "Alerte après mesures mauvaises de suite", "controle.resolve_after": "Fin d’alerte après mesures bonnes de suite", "controle.crc_ratio_warn": "Trames rejetées (CRC) au-delà de",
        "surveillance.offline_min_s": "Station hors ligne après, au moins", "surveillance.rtk_ppp_disagree_s": "RTK et PPP en désaccord depuis",
        "surveillance.jump_m": "Saut soudain mesuré en RTK dès", "surveillance.adoption_wait_s": "Position adoptée mais pas diffusée depuis", "surveillance.common_ratio": "Même problème sur une part des bases dès",
        "serveur.caster_failures": "Caster injoignable après", "serveur.relay_stalled_s": "Relais sans compte rendu depuis", "serveur.ginan_silent_s": "Ginan silencieux depuis", "serveur.offsite_backup_h": "Sauvegarde hors machine plus vieille que",
        "serveur.temp_c": "Température du processeur dès", "serveur.disk_used_pct": "Disque rempli dès", "serveur.mem_used_pct": "Mémoire utilisée dès",
        "serveur.volume_warn_pct": "Volume de données, avertissement dès", "serveur.volume_crit_pct": "Volume de données, critique dès", "serveur.agent_silent_s": "Machine sans nouvelles depuis",
        "serveur.qc_stalled_s": "Contrôle qualité sans résultat depuis",
        "serveur.cert_warn_days": "Certificat public, avertissement à moins de", "serveur.cert_crit_days": "Certificat public, critique à moins de" },
      unites: { satellites: "", mesures: "", points: "/ 100", essais: "échecs", jours: "jours" },
      w: { move_warn_m: ["Mouvement : avertir dès (m)", 0.005, 5], move_crit_m: ["Mouvement : quarantaine possible dès (m)", 0.01, 50], sustain_min: ["Persistance (min)", 1, 1440] },
      wAutres: "Les actions automatiques (rétrograder, quarantaine, position corrigée, prévenir le propriétaire) restent sur la page Modération.", wLien: "Ouvrir Bases › Modération",
      wKo: "Le seuil de quarantaine doit dépasser le seuil d’avertissement.", survCoupee: "La surveillance automatique est coupée : ces seuils ne servent pas.",
      pppL: "Écart à la référence au-delà de (m)", pppA: "De 0,001 à 10 m. Enregistrer relance le calcul PPP des bases.",
      borne: function (nom, a, b) { return nom + " : de " + a + " à " + b + "."; }, entre: function (a, b) { return "De " + a + " à " + b + "."; },
      enregistrer: "Enregistrer", enregistre: "Enregistré.", rien: "Rien à enregistrer.", refus: function (m) { return "Refusé par le hub : " + m; },
      lecture: "Lecture seule : changer un seuil demande un compte opérateur.",
      inconnuT: "Donnée inconnue", inconnu: "Ces seuils n’ont pas pu être lus.", reessayer: "Réessayer"
    },
    en: {
      titre: "Thresholds and escalation",
      intro: "The main thresholds that decide when an alert is sent, in one place, and who to warn if nobody answers.",
      deux: ": ", active: "on", coupe: "off",
      escT: "Warn a second person", escX: "When an alert stays open and nobody acknowledges it, the hub warns a second person. Each alert is reported only once, and once more if it goes from warning to critical; alerts are grouped, with at most one message every 5 minutes.",
      escOrigine: "Off by default.", escOk: "An alert acknowledged or resolved in time is never reported.",
      delai: "Time without an answer (minutes)", delaiA: function (a, b) { return "From " + a + " to " + b + " minutes after the alert opens, or after it becomes critical."; },
      quelles: "Alerts concerned", critiques: "critical only", toutes: "critical and warnings",
      courriel: "Second person’s email", webhook: "Second person’s webhook", webhookA: "https address, for instance an SMS gateway. Empty: no webhook.",
      courrielA: "Empty: no email.", sansSmtp: "No mail server is set on the hub (SMTP_URL, SMTP_FROM): no email will be sent. Set one or give a webhook.",
      manque: "Give an email or a webhook first.", delaiKo: function (a, b) { return "Time: a whole number from " + a + " to " + b + " minutes."; },
      illisible: "The stored setting cannot be read: escalation is off. Save it again.",
      escAdmin: "This setting is reserved for the administrator.", regle: "set", nonRegle: "not set",
      escEn: function (on) { return on ? "Escalation turned on." : "Escalation turned off."; },
      recents: "Latest alerts reported to the second person", aucune: "No alert reported so far.", alerteN: function (n) { return "alert no. " + n; },
      cCourriel: "email", cWebhook: "webhook",
      flux: "Base streams", surveillance: "Base monitoring", ppp: "Base PPP position", controle: "Check rovers", serveur: "Server and hub",
      env: "A value followed by a name in capitals is set in the hub’s .env file, then by restarting its services. The others are fixed.",
      envCtl: "The hub connects like a rover and measures what it receives. A value followed by a name in capitals is set in the hub’s .env file, then by restarting its services.",
      fixes: "Values fixed in the program, except the off-site copy: it is set in the server’s backup (BACKUP_OFFSITE_MAX_HOURS), and the value shown is the default.",
      absents: "Not shown here: base diagnosis (network, equipment), the “silent 30 min” rule (Moderation page), duplicate streams, SSR corrections and PPP without a solution, OSNMA, receiver updates, sign-ins and privacy, DNS distribution, stopped containers and disk health, weather sources.",
      etats: { "default": "default value", set: "set", clamped: "out of range, brought back to the limit", unreadable: "unreadable", fixed: "fixed value" },
      etatDe: { "serveur.offsite_backup_h": "default value, set in the server’s backup" },
      origine: function (v) { return "default " + v; },
      muette: "Silent source (Caster page)", muetteX: "Replaces “Base silent after” for the bases of this hub.", reglerCaster: "Set “Silent source” on the Caster page",
      n: { "flux.silent_after_s": "Base silent after", "flux.latency_warn_ms": "Average latency above", "flux.position_warn_m": "Announced position off by more than",
        "flux.crc_ratio_warn": "Rejected frames (CRC) above", "flux.score_min": "Health score below", "flux.bench_spread_m": "Bases of one test bench apart by more than",
        "controle.first_frame_warn_ms": "First frame after more than", "controle.latency_warn_ms": "Corrections older than", "controle.min_sats": "Satellites, at least",
        "controle.raise_after": "Alert after bad measurements in a row", "controle.resolve_after": "Alert closed after good measurements in a row", "controle.crc_ratio_warn": "Rejected frames (CRC) above",
        "surveillance.offline_min_s": "Station offline after, at least", "surveillance.rtk_ppp_disagree_s": "RTK and PPP disagree for",
        "surveillance.jump_m": "Sudden jump measured in RTK from", "surveillance.adoption_wait_s": "Adopted position not broadcast for", "surveillance.common_ratio": "Same problem on a share of the bases from",
        "serveur.caster_failures": "Caster unreachable after", "serveur.relay_stalled_s": "Relay without a report for", "serveur.ginan_silent_s": "Ginan silent for", "serveur.offsite_backup_h": "Off-site backup older than",
        "serveur.temp_c": "Processor temperature from", "serveur.disk_used_pct": "Disk used from", "serveur.mem_used_pct": "Memory used from",
        "serveur.volume_warn_pct": "Data volume, warning from", "serveur.volume_crit_pct": "Data volume, critical from", "serveur.agent_silent_s": "No news from the machine for",
        "serveur.qc_stalled_s": "Quality control without result for",
        "serveur.cert_warn_days": "Public certificate, warning under", "serveur.cert_crit_days": "Public certificate, critical under" },
      unites: { satellites: "", mesures: "", points: "/ 100", essais: "failures", jours: "days" },
      w: { move_warn_m: ["Movement: warn from (m)", 0.005, 5], move_crit_m: ["Movement: quarantine possible from (m)", 0.01, 50], sustain_min: ["Persistence (min)", 1, 1440] },
      wAutres: "Automatic actions (degrade, quarantine, position corrected, warn the owner) stay on the Moderation page.", wLien: "Open Bases › Moderation",
      wKo: "The quarantine threshold must exceed the warning threshold.", survCoupee: "Automatic monitoring is off: these thresholds are not used.",
      pppL: "Offset from the reference above (m)", pppA: "From 0.001 to 10 m. Saving restarts the PPP computation of the bases.",
      borne: function (nom, a, b) { return nom + ": from " + a + " to " + b + "."; }, entre: function (a, b) { return "From " + a + " to " + b + "."; },
      enregistrer: "Save", enregistre: "Saved.", rien: "Nothing to save.", refus: function (m) { return "Refused by the hub: " + m; },
      lecture: "Read only: changing a threshold needs an operator account.",
      inconnuT: "Data unknown", inconnu: "These thresholds could not be read.", reessayer: "Try again"
    }
  };
  var CHAMPS_W = ["move_warn_m", "move_crit_m", "sustain_min"];
  // Saisies en cours (identifiant du champ → texte), gardées d'un rendu à l'autre ; dernier message par carte.
  var st = { saisies: {}, msg: null, occupe: false };

  function admin(d) { return !!d.me && d.me.role === "admin"; }
  function operateur(d) { return !!d.me && (d.me.role === "admin" || d.me.role === "operator"); }
  function saisie(id, hub) { return Object.prototype.hasOwnProperty.call(st.saisies, id) ? st.saisies[id] : hub; }
  function annonce(carte) { return st.msg && st.msg[0] === carte ? '<div data-msg style="margin-top:12px">' + VA.message(st.msg[1], st.msg[2]) + "</div>" : ""; }
  function lien(href, texte) { return '<p style="margin:12px 0 0;font-size:13px"><a href="' + href + '" style="color:var(--ink);text-decoration:underline">' + texte + "</a></p>"; }
  function illisible(x, lg, t) {
    return VA.etatIllisible(x, lg, t.inconnuT, t.inconnu, { href: "alertes-seuils.html", texte: t.reessayer, attrs: " data-reessayer" });
  }
  function boutonEnr(t, carte) { return '<div style="margin-top:14px">' + VA.bouton(t.enregistrer, { plein: true, icone: "check", attrs: ' data-enr="' + carte + '"' }) + "</div>"; }

  // Valeur d'un seuil avec son unité ; une part s'écrit en pour cent.
  function valeur(v, unite, lg, t) {
    if (typeof v !== "number") { return "—"; }
    if (unite === "part") { return VA.nb(v * 100, lg, 3) + " %"; }
    var u = Object.prototype.hasOwnProperty.call(t.unites, unite) ? t.unites[unite] : unite;
    return VA.nb(v, lg, 3) + (u ? " " + u : "");
  }
  // Une ligne par seuil : nom, variable et état dessous, valeur à droite.
  function ligne(s, lg, t) {
    var cle = s.group + "." + s.id, e = VA.esc, alerte = s.state === "clamped" || s.state === "unreadable";
    var sous = (s.variable ? '<span style="font-family:' + VA.MONO + '">' + e(s.variable) + "</span> · " : "") + '<span' + (alerte ? ' style="color:var(--warnt)"' : "") + ">" + e(t.etatDe[cle] || t.etats[s.state] || s.state) + "</span>" +
      (s.variable && s.state !== "default" ? " · " + e(t.origine(valeur(s["default"], s.unit, lg, t))) : "");
    return '<div data-seuil="' + e(cle) + '" style="display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid var(--line)"><span style="min-width:0"><span style="font-size:14px">' +
      e(t.n[cle] || cle) + '</span><span style="display:block;font-size:12px;color:var(--mut);overflow-wrap:anywhere">' + sous + '</span></span><span style="font-family:' + VA.MONO + ';font-size:13.5px;text-align:right;flex:none">' +
      e(valeur(s.value, s.unit, lg, t)) + "</span></div>";
  }
  function lignes(d, groupe, lg, t) {
    return d.seuils.items.filter(function (s) { return s.group === groupe; }).map(function (s) { return ligne(s, lg, t); }).join("");
  }

  function carteEscalade(d, lg, t) {
    var x = d.escalade;
    if (VA.enErreur(x)) { return VA.carte("bell", t.escT, "", illisible(x, lg, t), "c12", ' id="escalade"'); }
    var a = admin(d), nom = VA.esc(t.escT + t.deux + (x.enabled ? t.active : t.coupe));
    var h = '<div class="reg">' + (a ? '<button type="button" id="as-inter" class="interrupteur gd" role="switch" aria-checked="' + !!x.enabled + '" data-on="' + !!x.enabled + '" aria-label="' + nom + '" style="border:0;padding:0;margin-top:2px"><span></span></button>'
      : '<span class="interrupteur" role="img" data-on="' + !!x.enabled + '" aria-label="' + nom + '" style="margin-top:2px"><span></span></span>') +
      '<div style="flex:1 1 auto;min-width:0"><div class="rgt">' + (x.enabled ? t.active : t.coupe) + '</div><div class="rgx">' + t.escX + " " + t.escOk + " " + t.escOrigine + "</div>" + annonce("escalade") + "</div></div>";
    if (x.setting_unreadable) { h += '<div style="margin-top:12px">' + VA.message("err", t.illisible) + "</div>"; }
    if (x.email_set && !x.mail_ready) { h += '<div style="margin-top:12px">' + VA.message("warn", t.sansSmtp) + "</div>"; }
    if (a) {
      h += '<div class="fg fg2" style="margin-top:14px">' +
        VA.champ(t.delai, saisie("as-delai", x.delay_min), { id: "as-delai", type: "number", min: x.min_delay_min, maxv: x.max_delay_min, pas: "1", aide: t.delaiA(x.min_delay_min, x.max_delay_min) }) +
        VA.champ(t.quelles, saisie("as-quelles", x.critical_only ? "critiques" : "toutes"), { id: "as-quelles", options: [["critiques", t.critiques], ["toutes", t.toutes]] }) +
        VA.champ(t.courriel, saisie("as-courriel", x.email), { id: "as-courriel", type: "email", max: 254, aide: x.mail_ready ? t.courrielA : t.sansSmtp }) +
        VA.champ(t.webhook, saisie("as-webhook", x.webhook), { id: "as-webhook", type: "url", max: 500, aide: t.webhookA }) + "</div>" + boutonEnr(t, "escalade");
    } else {
      h += VA.cv(t.delai, VA.nb(x.delay_min, lg)) + VA.cv(t.quelles, x.critical_only ? t.critiques : t.toutes) + VA.cv(t.courriel, x.email_set ? t.regle : t.nonRegle) +
        VA.cv(t.webhook, x.webhook_set ? t.regle : t.nonRegle) + VA.note(t.escAdmin);
    }
    var r = Array.isArray(x.recent) ? x.recent : [];
    h += '<h3 style="margin:18px 0 6px;font-size:14px;font-weight:600">' + t.recents + "</h3>" + (r.length ? r.map(function (l) {
      return VA.cv(VA.jourHeure(l.at, lg) + " · " + t.alerteN(VA.esc(l.alert_id)), [l.email ? t.cCourriel : "", l.webhook ? t.cWebhook : ""].filter(Boolean).join(", ") || "—");
    }).join("") : '<p style="margin:0;font-size:13px;color:var(--mut)">' + t.aucune + "</p>");
    return VA.carte("bell", t.escT, "", h, "c12", ' id="escalade"');
  }

  function carteFlux(d, lg, t) {
    var h;
    if (VA.enErreur(d.seuils)) { h = illisible(d.seuils, lg, t); } else {
      h = lignes(d, "flux", lg, t);
      var sm = !VA.enErreur(d.caster) && Array.isArray(d.caster.settings) ? d.caster.settings.filter(function (x) { return x.key === "silent_source_s"; })[0] : null;
      if (sm && sm.current !== null && sm.current !== undefined && sm.source === "setting") { h += VA.cv(t.muette, VA.esc(sm.current) + " s") + VA.note(t.muetteX); }
      h += VA.note(t.env) + lien("caster.html", t.reglerCaster);
    }
    return VA.carte("cast", t.flux, "", h, "c6", ' id="flux"');
  }
  function carteSurveillance(d, lg, t) {
    var x = d.surv, op = operateur(d), h;
    if (VA.enErreur(x) || !x.config) { h = illisible(x, lg, t); } else {
      h = x.config.enabled === false ? '<div style="margin-bottom:12px">' + VA.message("warn", t.survCoupee) + "</div>" : "";
      h += op ? '<div class="fg fg2">' + CHAMPS_W.map(function (k) {
        var c = t.w[k];
        return VA.champ(c[0], saisie("as-" + k, x.config[k]), { id: "as-" + k, type: "number", min: c[1], maxv: c[2], pas: k === "sustain_min" ? "1" : "any", aide: t.entre(VA.nb(c[1], lg, 3), VA.nb(c[2], lg, 3)) });
      }).join("") + "</div>" + boutonEnr(t, "surveillance") + annonce("surveillance")
        : CHAMPS_W.map(function (k) { return VA.cv(t.w[k][0], VA.nb(x.config[k], lg, 3)); }).join("") + VA.note(t.lecture);
    }
    if (!VA.enErreur(d.seuils)) { h += '<div style="margin-top:14px">' + lignes(d, "surveillance", lg, t) + "</div>"; }
    return VA.carte("sliders", t.surveillance, "", h + VA.note(t.wAutres) + lien("bases-moderation.html", t.wLien), "c6", ' id="surveillance"');
  }
  function cartePpp(d, lg, t) {
    var s = !VA.enErreur(d.ppp) && d.ppp.settings, h;
    if (!s || typeof s.offset_warn_m !== "number") { h = illisible(d.ppp, lg, t); }
    else if (operateur(d)) { h = VA.champ(t.pppL, saisie("as-ppp", s.offset_warn_m), { id: "as-ppp", type: "number", min: 0.001, maxv: 10, pas: "any", aide: t.pppA }) + boutonEnr(t, "ppp") + annonce("ppp"); }
    else { h = VA.cv(t.pppL, VA.nb(s.offset_warn_m, lg, 3)) + VA.note(t.lecture); }
    return VA.carte("chip", t.ppp, "", h, "c6", ' id="ppp"');
  }
  function carteLecture(d, lg, t, groupe, icone, texte) {
    return VA.carte(icone, t[groupe], "", VA.enErreur(d.seuils) ? illisible(d.seuils, lg, t) : lignes(d, groupe, lg, t) + VA.note(texte), "c6", ' id="' + groupe + '"');
  }

  function contenu(lg, d) {
    var t = T[lg];
    return VA.entetePage(t.titre, t.intro) + '<div class="g">' + carteEscalade(d, lg, t) + carteFlux(d, lg, t) + carteSurveillance(d, lg, t) +
      carteLecture(d, lg, t, "controle", "cast", t.envCtl) + carteLecture(d, lg, t, "serveur", "box", t.fixes + " " + t.absents) + cartePpp(d, lg, t) + "</div>";
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), t = T[lg];
    VA.reessayer(main, outils);
    var el = function (id) { return main.querySelector("#" + id); };
    // Message dans la carte ; `vers` : champ à corriger, qui prend le focus après le rendu (la coquille
    // remet d'abord le focus où il était).
    var dire = function (carte, genre, texte, vers) {
      st.msg = [carte, genre, texte];
      outils.rendre();
      var f = vers && document.querySelector("[data-lang]:not([hidden]) #" + vers);
      if (f) { f.focus(); }
    };
    main.querySelectorAll("[id^='as-']").forEach(function (c) {
      if (c.tagName === "BUTTON" || c.tagName === "SPAN") { return; }
      c.addEventListener(c.tagName === "SELECT" ? "change" : "input", function () { st.saisies[c.id] = c.value; });
    });
    // Une écriture à la fois ; les saisies de la carte ne sont oubliées que si le hub a accepté.
    function envoyer(carte, methode, chemin, corps, ids, fait) {
      if (st.occupe) { return; }
      st.occupe = true;
      outils.api(chemin, { methode: methode, corps: corps }).then(function () {
        st.occupe = false;
        ids.forEach(function (id) { delete st.saisies[id]; });
        st.msg = [carte, "ok", fait];
        outils.rafraichir();
      }, function (e) {
        st.occupe = false;
        if (e instanceof Vigie.Muet) { return; }
        dire(carte, "err", t.refus(e.message));
      });
    }
    function nombre(id) { var v = el(id).value.trim().replace(",", "."); return v === "" ? NaN : Number(v); }
    function escalade(allume, fait) {
      var x = d.escalade, delai = nombre("as-delai"), courriel = el("as-courriel").value.trim(), webhook = el("as-webhook").value.trim();
      if (Math.round(delai) !== delai || !(delai >= x.min_delay_min && delai <= x.max_delay_min)) { dire("escalade", "err", t.delaiKo(x.min_delay_min, x.max_delay_min), "as-delai"); return; }
      if (allume && !courriel && !webhook) { dire("escalade", "warn", t.manque, "as-courriel"); return; }
      envoyer("escalade", "PUT", ESC, { enabled: allume, delay_min: delai, critical_only: el("as-quelles").value === "critiques", email: courriel, webhook: webhook },
        ["as-delai", "as-quelles", "as-courriel", "as-webhook"], fait);
    }
    var inter = el("as-inter");
    if (inter) {
      inter.addEventListener("click", function () {
        var x = d.escalade;
        if (!x.enabled) { escalade(true, t.escEn(true)); return; }
        // Couper marche toujours, même avec une saisie en cours refusée : on renvoie ce que le hub garde.
        envoyer("escalade", "PUT", ESC, { enabled: false, delay_min: x.delay_min, critical_only: x.critical_only, email: x.email, webhook: x.webhook }, [], t.escEn(false));
      });
    }
    var actions = {
      escalade: function () { escalade(!!d.escalade.enabled, t.enregistre); },
      surveillance: function () {
        var c = d.surv.config, corps = {}, ids = [], faux = null;
        CHAMPS_W.forEach(function (k) {
          var id = "as-" + k;
          if (!Object.prototype.hasOwnProperty.call(st.saisies, id)) { return; }
          var v = nombre(id), b = t.w[k];
          if (!(v >= b[1] && v <= b[2]) || (k === "sustain_min" && Math.round(v) !== v)) { faux = faux || [t.borne(b[0], VA.nb(b[1], lg, 3), VA.nb(b[2], lg, 3)), id]; return; }
          ids.push(id);
          if (v !== c[k]) { corps[k] = v; }
        });
        if (faux) { dire("surveillance", "err", faux[0], faux[1]); return; }
        if (!Object.keys(corps).length) { dire("surveillance", "mut", t.rien); return; }
        var bas = corps.move_warn_m === undefined ? c.move_warn_m : corps.move_warn_m, haut = corps.move_crit_m === undefined ? c.move_crit_m : corps.move_crit_m;
        if (!(haut > bas)) { dire("surveillance", "err", t.wKo, "as-move_crit_m"); return; }
        envoyer("surveillance", "PATCH", "/api/v1/watch", corps, ids, t.enregistre);
      },
      ppp: function () {
        var v = nombre("as-ppp");
        if (!(v >= 0.001 && v <= 10)) { dire("ppp", "err", t.borne(t.pppL, VA.nb(0.001, lg, 3), 10), "as-ppp"); return; }
        if (v === d.ppp.settings.offset_warn_m) { dire("ppp", "mut", t.rien); return; }
        envoyer("ppp", "PATCH", "/api/v1/ppp", { ppp_offset_warn_m: v }, ["as-ppp"], t.enregistre);
      }
    };
    main.querySelectorAll("[data-enr]").forEach(function (b) { b.addEventListener("click", actions[b.getAttribute("data-enr")]); });
  }

  Vigie.page({
    onglet: "alertes.html", sous: "alertes-seuils.html", titre: { fr: "Seuils et escalade", en: "Thresholds and escalation" }, intervalle: 60000,
    charger: function (api) {
      return Promise.all(["/api/v1/me", "/api/v1/alert-thresholds", ESC, "/api/v1/watch", "/api/v1/ppp", "/api/v1/caster/settings"].map(function (c) { return VA.lire(api, c); }))
        .then(function (r) { return { me: VA.enErreur(r[0]) ? null : r[0], seuils: r[1], escalade: r[2], surv: r[3], ppp: r[4], caster: r[5] }; });
    },
    contenu: contenu, brancher: brancher,
    // Raccourci de l'Index (alertes-seuils.html#escalade, #surveillance…) : la carte prend le focus.
    destination: function (id, main) {
      if (!/^(?:escalade|flux|surveillance|controle|ppp|serveur)$/.test(id)) { return; }
      var sec = main.querySelector("#" + id);
      if (!sec) { return; }
      sec.tabIndex = -1;
      sec.focus({ preventScroll: true });
      sec.scrollIntoView({ block: "start" });
    }
  });
})();
