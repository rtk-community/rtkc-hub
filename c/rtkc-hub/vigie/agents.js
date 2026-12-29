// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Agents IA » (onglet Alertes). Page remplie avec les données du
// hub : GET /api/v1/fleet/agents (agent réseau interne, modes communs en cours), GET /api/v1/alerts
// (modes communs des 7 derniers jours : alertes « fleet:… »), GET /api/v1/watch/bases?verdict=silent
// (bases muettes), GET /api/v1/agents (comptes IA, administrateur), GET /api/v1/agent/proposals
// (propositions), POST …/approve et …/reject (opérateur).
//
// Partie ajoutée : la fenêtre « Relire les propositions » (propositions, approuver, refuser)
// ouverte par le lien ; « Demander à l’assistant » (GET /api/v1/ai/budget, /ai/requests,
// POST /ai/ask, PATCH /ai/budget), affiché seulement quand une clé d'API est réglée sur le serveur ou
// que des demandes existent, avec l'avertissement « ce qui part chez le fournisseur extérieur » et
// le bouton « Voir ce qui sera envoyé » (POST /api/v1/ai/apercu, propre au hub C : rien n'est
// envoyé ; docs/hub-c/assistant-ia.md) ; « Diagnostics des Stations », affiché seulement quand une Station en
// rend. Faits avec les panneaux, champs, boutons et tableaux, dans la partie ajoutée,
// après les panneaux de base (<!-- vigie:ajouts -->).
/* global Vigie, VA */
(function () {
  "use strict";
  var st = { filtre: "pending", msg: null, saisie: {}, budgetOuvert: false, apercu: null };
  function saisie(id, v) { return Object.prototype.hasOwnProperty.call(st.saisie, id) ? st.saisie[id] : v; }

  var T = {
    fr: {
      titre: "Agents IA",
      intro: "Les agents qui surveillent le réseau. Ils proposent ; une personne décide. L’agent réseau interne n’utilise aucune IA extérieure.",
      interne: "Agent réseau interne", passage: "à chaque passage",
      para: function (p) { return "Il rapproche les verdicts des bases et les diagnostics des Stations. Quand un même problème touche au moins 2 bases et " + p + " % des bases suivies, c’est un <b>mode commun</b> : cause extérieure (constellation, ionosphère, caster central…). Alors aucune action automatique."; },
      aujourdhui: "Aujourd’hui", maintenant: "Maintenant", aucunMode: "Aucun mode commun.", rienCompare: "Aucune base suivie : il n’y a rien à rapprocher pour l’instant.",
      muettes: function (n) { return n > 1 ? " Les " + n + " bases muettes ont des causes locales différentes." : n === 1 ? " La base muette a une cause locale." : ""; },
      modeEnCours: function (e) { return "Mode commun « " + e.label + " » sur " + e.count + " bases sur " + e.total + " : " + e.cause + "."; },
      inconnuT: "Donnée inconnue", inconnu: "L’agent réseau n’a pas pu être lu. La valeur n’est pas zéro : elle n’est pas connue.", reessayer: "Réessayer",
      comptes: "Comptes IA", propose: "propose · ne décide pas",
      comptesReserves: "La liste des comptes IA est réservée à l’administrateur du hub.", revoque: "révoqué", expire: "expiré",
      attente: "Propositions en attente", acceptees: "Acceptées cette semaine", refusees: "Refusées cette semaine", relire: "Relire les propositions",
      // Propositions
      props: "Propositions des agents", afficher: "Afficher", enAttente: "en attente", toutes: "toutes",
      aucune: "Aucune proposition en attente.", aucuneTout: "Aucune proposition.",
      statuts: { pending: "en attente", approved: "approuvée", noted: "lue", rejected: "refusée", failed: "échec", expired: "expirée" },
      genres: { note: "note d’analyse", set_state: "état de la base", station_message: "message à la station", engine_toggle: "moteur PPP/RTK", ack_alert: "acquitter une alerte" },
      action: "Action proposée : ", elements: "éléments fournis", approuver: "Approuver et exécuter", lue: "Marquer comme lue", refuser: "Refuser",
      par: function (s, q, w) { return s + " par " + q + " · " + w; }, fermer: "Fermer", versComptes: "Ouvrir « Comptes IA »",
      introProps: "Rien n’est fait sans la validation d’un opérateur. Une action approuvée est faite à votre nom, le numéro de la proposition en motif.",
      traitee: "Proposition traitée.", echecAction: function (m) { return "Échec de l’action : " + m; }, refusee: "Proposition refusée.",
      echec: function (m) { return "Refusé par le hub : " + m; },
      // Assistant (modèle de langue appelé par le hub)
      assistant: "Demander à l’assistant", assistantMeta: "dernier recours, avis seulement",
      assistantIntro: "La question part à l’assistant (service de modèle de langue extérieur, réglé sur le serveur) avec le résumé de situation du hub. La réponse est un avis, journalisé avec son coût. Rien n’est appliqué.",
      avertTitre: "Avant d’envoyer : ce qui part chez un fournisseur extérieur",
      avertFournisseur: "Fournisseur : Anthropic (API Messages), à l’adresse réglée sur le serveur (ANTHROPIC_API_URL). Les données quittent ce hub.",
      avertPart: "Partent : votre question ; le résumé de situation du hub (noms et états des bases, scores, alertes ouvertes, rapports d’erreur des dernières 24 h, nombre de sessions, état du SSR et des agents internes) ; pour la base indiquée, sa fiche technique et sa suite de messages RTCM.",
      avertRetire: "Retirés avant l’envoi : adresses IP, courriels, propriétaires, identifiants matériels et coordonnées précises. Les positions sont arrondies à 0,1° (environ 10 km). Aucune trace de rover ne part.",
      avertQuestion: "N’écrivez rien de personnel dans la question.",
      apercu: "Voir ce qui sera envoyé", apercuTitre: "Ce qui partirait (rien n’est envoyé)",
      apercuAdresse: "Adresse", apercuModele: "Modèle", apercuEntetes: "En-têtes",
      apercuRetraits: function (n, ch, ip, co, po) { return n + " caractères de contexte · retirés avant l’envoi : " + ch + " champ(s) vidé(s), " + ip + " adresse(s) IP, " + co + " courriel(s), " + po + " position(s) arrondie(s)."; },
      apercuConsigne: "Consigne donnée à l’assistant", apercuMessage: "Message envoyé (résumé de situation et question)", apercuCorps: "Corps complet de la requête (JSON)",
      apercuNote: "Le résumé est relu au moment de l’envoi : l’heure et les états peuvent avoir changé entre-temps.", apercuFermer: "Fermer l’aperçu",
      cle: "Clé d’API sur le serveur", cleOui: "réglée", cleNon: "absente (ANTHROPIC_API_KEY)", modele: "Modèle",
      mois: "Ce mois", moisV: function (a, b, n) { return a + " € sur " + b + " € · " + n + " demande" + (n === "1" || n === "0" ? "" : "s"); },
      parDemande: "Au plus par demande", question: "Question (le résumé de situation est joint)", base: "Base concernée (facultatif)",
      demander: "Demander à l’assistant", budget: "Budget (administrateur)", budgetMois: "Budget mensuel (€)", plafond: "Plafond par demande (€)",
      enregistrerBudget: "Enregistrer le budget", budgetOk: "Budget enregistré.", demandes: "Demandes",
      reponse: function (c) { return "Réponse reçue (" + c + " €)."; }, courte: "Question trop courte (5 caractères au moins).",
      etats: { done: "répondue", pending: "en cours", failed: "échec", refused: "refusée (budget)" },
      jetons: function (a, b) { return a + " jetons en entrée, " + b + " en sortie"; },
      // Diagnostics
      diag: "Diagnostics des Stations", diagMeta: "rendus par les agents des Stations",
      diagCols: ["Base", "Diagnostics", "Ciel appris", "Rendu"], rien: "rien à signaler"
    },
    en: {
      titre: "AI agents",
      intro: "The agents that watch the network. They propose; a person decides. The internal network agent uses no outside AI.",
      interne: "Internal network agent", passage: "at each pass",
      para: function (p) { return "It matches base verdicts with Station diagnostics. When the same problem hits at least 2 bases and " + p + " % of followed bases, it is a <b>common mode</b> : an outside cause (constellation, ionosphere, central caster…). Then no automatic action."; },
      aujourdhui: "Today", maintenant: "Now", aucunMode: "No common mode.", rienCompare: "No base followed: there is nothing to match yet.",
      muettes: function (n) { return n > 1 ? " The " + n + " silent bases have different local causes." : n === 1 ? " The silent base has a local cause." : ""; },
      modeEnCours: function (e) { return "Common mode “" + e.label + "” on " + e.count + " bases out of " + e.total + ": " + e.cause + "."; },
      inconnuT: "Data unknown", inconnu: "The network agent could not be read. The value is not zero: it is not known.", reessayer: "Try again",
      comptes: "AI accounts", propose: "proposes · does not decide",
      comptesReserves: "The list of AI accounts is kept for the hub administrator.", revoque: "revoked", expire: "expired",
      attente: "Pending proposals", acceptees: "Accepted this week", refusees: "Refused this week", relire: "Review the proposals",
      props: "Agent proposals", afficher: "Show", enAttente: "pending", toutes: "all",
      aucune: "No pending proposal.", aucuneTout: "No proposal.",
      statuts: { pending: "pending", approved: "approved", noted: "read", rejected: "refused", failed: "failed", expired: "expired" },
      genres: { note: "analysis note", set_state: "base state", station_message: "message to the station", engine_toggle: "PPP/RTK engine", ack_alert: "acknowledge an alert" },
      action: "Proposed action: ", elements: "evidence provided", approuver: "Approve and run", lue: "Mark as read", refuser: "Refuse",
      par: function (s, q, w) { return s + " by " + q + " · " + w; }, fermer: "Close", versComptes: "Open “AI accounts”",
      introProps: "Nothing is done without an operator’s approval. An approved action is done in your name, with the proposal number as the reason.",
      traitee: "Proposal handled.", echecAction: function (m) { return "Action failed: " + m; }, refusee: "Proposal refused.",
      echec: function (m) { return "Refused by the hub: " + m; },
      assistant: "Ask the assistant", assistantMeta: "last resort, advice only",
      assistantIntro: "The question goes to the assistant (an outside language model service, set on the server) with the hub’s situation summary. The answer is advice, logged with its cost. Nothing is applied.",
      avertTitre: "Before sending: what goes to an outside provider",
      avertFournisseur: "Provider: Anthropic (Messages API), at the address set on the server (ANTHROPIC_API_URL). The data leaves this hub.",
      avertPart: "Sent: your question; the hub’s situation summary (base names and states, scores, open alerts, error reports of the last 24 h, session counts, SSR and internal agents status); for the base given, its technical record and its RTCM message suite.",
      avertRetire: "Removed before sending: IP addresses, e-mail addresses, owners, hardware identifiers and precise coordinates. Positions are rounded to 0.1° (about 10 km). No rover track is sent.",
      avertQuestion: "Do not write anything personal in the question.",
      apercu: "Show what will be sent", apercuTitre: "What would be sent (nothing is sent)",
      apercuAdresse: "Address", apercuModele: "Model", apercuEntetes: "Headers",
      apercuRetraits: function (n, ch, ip, co, po) { return n + " characters of context · removed before sending: " + ch + " field(s) emptied, " + ip + " IP address(es), " + co + " e-mail address(es), " + po + " position(s) rounded."; },
      apercuConsigne: "Instructions given to the assistant", apercuMessage: "Message sent (situation summary and question)", apercuCorps: "Full request body (JSON)",
      apercuNote: "The summary is read again when sending: the time and states may have changed in between.", apercuFermer: "Close the preview",
      cle: "API key on the server", cleOui: "set", cleNon: "missing (ANTHROPIC_API_KEY)", modele: "Model",
      mois: "This month", moisV: function (a, b, n) { return a + " € of " + b + " € · " + n + " request" + (n === "1" ? "" : "s"); },
      parDemande: "At most per request", question: "Question (the situation summary is attached)", base: "Base concerned (optional)",
      demander: "Ask the assistant", budget: "Budget (administrator)", budgetMois: "Monthly budget (€)", plafond: "Cap per request (€)",
      enregistrerBudget: "Save the budget", budgetOk: "Budget saved.", demandes: "Requests",
      reponse: function (c) { return "Answer received (" + c + " €)."; }, courte: "Question too short (5 characters at least).",
      etats: { done: "answered", pending: "in progress", failed: "failed", refused: "refused (budget)" },
      jetons: function (a, b) { return a + " input tokens, " + b + " output"; },
      diag: "Station diagnostics", diagMeta: "given by the Station agents",
      diagCols: ["Base", "Diagnostics", "Sky learnt", "Given"], rien: "nothing to report"
    }
  };
  // Constats des agents des Stations (DIAG_LABEL).
  var DIAG = {
    "diag.power": ["Alimentation insuffisante", "Insufficient power"], "diag.power_past": ["Sous-tension passée", "Past undervoltage"],
    "diag.internet": ["Accès internet coupé", "Internet access cut"], "diag.casters": ["Caster injoignable", "Caster unreachable"],
    "flux.caster_auth": ["Identifiants refusés par le caster", "Credentials refused by the caster"],
    "flux.caster_mount": ["Point de montage inconnu du caster", "Mountpoint unknown to the caster"],
    "flux.caster_mount_taken": ["Point de montage déjà alimenté", "Mountpoint already fed"],
    "diag.receiver_down": ["Récepteur injoignable", "Receiver unreachable"], "diag.receiver_silent": ["Récepteur relié mais muet", "Receiver linked but silent"],
    "diag.receiver_flapping": ["Récepteur qui décroche", "Receiver dropping out"], "diag.antenna_group": ["Antenne ou câble commun", "Shared antenna or cable"],
    "diag.receiver_rf": ["Câble d’un récepteur", "A receiver’s cable"], "diag.antenna": ["Signal affaibli sur toutes les bandes", "Weak signal on all bands"],
    "diag.sky": ["Moins de satellites que d’habitude", "Fewer satellites than usual"], "diag.heat": ["Surchauffe prévue", "Overheating expected"],
    "diag.disk": ["Disque bientôt plein", "Disk nearly full"], "diag.memory": ["Mémoire de la station en hausse", "Station memory rising"],
    "diag.cpu": ["Processeur saturé", "Processor saturated"], "diag.clock": ["Horloge non synchronisée", "Clock not synchronised"],
    "diag.latency": ["Latence du flux en hausse", "Stream latency rising"], "diag.local_output": ["Sortie locale en erreur", "Local output failing"],
    "diag.position": ["Position du récepteur différente de la déclarée", "Receiver position differs from the declared one"],
    "diag.position_hub": ["Antenne déplacée selon le hub", "Antenna moved according to the hub"],
    "diag.fix_changed": ["Position fixe du récepteur changée", "Receiver fixed position changed"],
    "diag.push": ["Envoi des enregistrements en échec", "Recording upload failing"], "diag.records": ["Enregistrement arrêté", "Recording stopped"]
  };
  function diagLibelle(c, lg) {
    if (DIAG[c]) { return DIAG[c][lg === "en" ? 1 : 0]; }
    var p = String(c).split(":");
    if (p[0] === "diag.constellation") { return lg === "en" ? p[1] + " missing from the stream" : p[1] + " absent du flux"; }
    if (p[0] === "diag.interference") { return lg === "en" ? "Probable jamming (band " + p[1] + ")" : "Brouillage probable (bande " + p[1] + ")"; }
    return c;
  }
  var NIV = { critical: "err", warning: "warn" };

  function operateur(me) { return !!me && (me.role === "operator" || me.role === "admin"); }
  function admin(me) { return !!me && me.role === "admin"; }
  function dansSemaine(v) { var d = VA.date(v); return d && Date.now() - d.getTime() <= 7 * 86400000; }

  function carteInterne(lg, t, d) {
    var f = d.flotte, corps;
    if (VA.enErreur(f)) {
      return VA.carte("cast", t.interne, t.passage, VA.etatIllisible(f, lg, t.inconnuT, t.inconnu, { href: "agents.html", texte: t.reessayer, attrs: " data-reessayer" }), "c7");
    }
    corps = VA.para(t.para(VA.nb(Math.round((Number(f.common_ratio) || 0.3) * 100), lg)));
    var ev = f.events || [];
    if (!ev.length) {
      var n = Array.isArray(d.muettes) ? d.muettes.length : 0;
      corps += f.watched === 0 ? VA.para(t.rienCompare) : VA.constat("ok", t.aujourdhui, t.aucunMode + t.muettes(n));
    } else {
      corps += ev.map(function (e) {
        return VA.constat(NIV[e.level] || "warn", t.maintenant, VA.esc(t.modeEnCours({ label: e.label, count: VA.nb(e.count, lg), total: VA.nb(e.total, lg), cause: e.cause })));
      }).join("");
    }
    var hist = Array.isArray(d.resolues) ? d.resolues.filter(function (a) { return String(a.key).indexOf("fleet:") === 0 && dansSemaine(a.resolved_at); }) : [];
    if (hist.length) {
      corps += '<details class="ag-historique" open><summary>' + (lg === "en" ? "History · 7 days" : "Historique · 7 jours") + "</summary>" +
        hist.map(function (a) { return VA.constat(NIV[a.level] || "warn", VA.jourHeure(a.opened_at, lg), VA.esc(a.message)); }).join("") + "</details>";
    }
    return VA.carte("cast", t.interne, t.passage, corps, "c7");
  }

  function carteComptes(lg, t, d) {
    var ag = !VA.enErreur(d.agents) && d.agents ? (d.agents.agents || []) : null;
    var pr = !VA.enErreur(d.propositions) && d.propositions ? (d.propositions.proposals || []) : null;
    var corps = "";
    if (ag) {
      corps += ag.map(function (a) {
        var exp = VA.date(a.expires_at_utc);
        var etat = a.revoked_at_utc ? t.revoque : exp && exp.getTime() < Date.now() ? t.expire : t.propose;
        return VA.cv(VA.esc(a.name), etat);
      }).join("");
    }
    else if (VA.refuse(d.agents)) { corps += VA.note(t.comptesReserves); }
    var attente = pr ? pr.filter(function (p) { return p.status === "pending"; }).length : null;
    var acc = pr ? pr.filter(function (p) { return (p.status === "approved" || p.status === "noted") && dansSemaine(p.decided_at_utc); }).length : null;
    var ref = pr ? pr.filter(function (p) { return p.status === "rejected" && dansSemaine(p.decided_at_utc); }).length : null;
    corps += VA.cv(t.attente, attente === null ? "—" : VA.nb(attente, lg), attente ? "var(--warnt)" : null) +
      VA.cv(t.acceptees, acc === null ? "—" : VA.nb(acc, lg)) + VA.cv(t.refusees, ref === null ? "—" : VA.nb(ref, lg));
    corps += '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px"><a href="comptes.html#ia" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;border:1px solid var(--line);color:var(--ink);font-weight:600;font-size:14px">' +
      VA.ico("arrow", 16, "currentColor", 2) + t.relire + "</a></div>";
    var actifs = ag ? ag.filter(function (a) { return !a.revoked_at_utc; }).length : null;
    return VA.carte("chip", t.comptes, actifs === null ? "—" : VA.nb(actifs, lg), corps, "c5");
  }

  // Ce qui part chez le fournisseur extérieur (toujours affiché avec l'assistant).
  function avertissement(t) {
    var c = "var(--warn)";
    return '<div id="ag-avertissement" role="note" style="margin:0 0 12px;padding:12px 14px;border-radius:12px;font-size:13.5px;line-height:1.5;border:1px solid color-mix(in srgb,' +
      c + " 45%,transparent);background:color-mix(in srgb," + c + ' 10%,transparent);color:var(--ink)"><b>' + VA.esc(t.avertTitre) + '</b><ul style="margin:6px 0 0;padding-left:18px">' +
      [t.avertFournisseur, t.avertPart, t.avertRetire, t.avertQuestion].map(function (x) { return "<li>" + VA.esc(x) + "</li>"; }).join("") + "</ul></div>";
  }

  // Aperçu exact de l'envoi (POST /api/v1/ai/apercu).
  function apercu(lg, t, a) {
    var esc = VA.esc, r = a.retraits || {}, c = a.corps || {}, m = (c.messages && c.messages[0]) || {};
    var pre = function (x) { return '<pre style="margin:6px 0 0;white-space:pre-wrap;word-break:break-word;max-height:360px;overflow:auto;font-size:12px;font-family:' + VA.MONO + '">' + esc(x) + "</pre>"; };
    var ent = a.entetes || {};
    return '<div id="ag-apercu-contenu" style="margin-top:14px;padding-top:10px;border-top:1px solid var(--line)"><h3 style="margin:0 0 6px;font-size:15px">' + esc(t.apercuTitre) + "</h3>" +
      VA.cv(t.apercuAdresse, esc(a.fournisseur) + " · " + esc(a.adresse)) + VA.cv(t.apercuModele, esc(a.modele)) +
      VA.cv(t.apercuEntetes, Object.keys(ent).map(function (k) { return esc(k + ": " + ent[k]); }).join("<br>")) +
      VA.note(esc(t.apercuRetraits(VA.nb(Number(a.contexte_caracteres) || 0, lg), r.champs_vides || 0, r.adresses_ip || 0, r.courriels || 0, r.positions_arrondies || 0))) +
      '<details style="margin-top:10px"><summary style="cursor:pointer;font-size:13.5px">' + esc(t.apercuConsigne) + "</summary>" + pre(c.system || "") + "</details>" +
      '<details open style="margin-top:10px"><summary style="cursor:pointer;font-size:13.5px">' + esc(t.apercuMessage) + "</summary>" + pre(m.content || "") + "</details>" +
      '<details style="margin-top:10px"><summary style="cursor:pointer;font-size:13.5px">' + esc(t.apercuCorps) + "</summary>" + pre(JSON.stringify(c, null, 2)) + "</details>" +
      VA.note(esc(t.apercuNote)) + '<div style="margin-top:10px">' + VA.bouton(t.apercuFermer, { attrs: ' id="ag-apercu-fermer"' }) + "</div></div>";
  }

  function carteAssistant(lg, t, d) {
    var b = d.budget, r = d.demandes, esc = VA.esc;
    var reqs = !VA.enErreur(r) && r ? (r.requests || []) : [];
    if (VA.enErreur(b) || !b || (!b.configured && !reqs.length)) { return ""; }
    var euros = function (v) { return VA.nb(Number(v) || 0, lg, 2); };
    var corps = VA.para(t.assistantIntro) +
      VA.cv(t.cle, b.configured ? t.cleOui : t.cleNon, b.configured ? "var(--okt)" : "var(--warnt)") +
      VA.cv(t.modele, esc(b.budget && b.budget.model)) +
      VA.cv(t.mois, t.moisV(euros(b.spent_month_eur), euros(b.budget && b.budget.monthly_eur), VA.nb(Number(b.requests_month) || 0, lg))) +
      VA.cv(t.parDemande, euros(b.budget && b.budget.per_request_max_eur) + " €");
    corps += avertissement(t);
    if (operateur(d.me) && b.configured) {
      corps += '<div class="fg" style="margin-top:14px">' + VA.champ(t.question, saisie("ag-question", ""), { id: "ag-question", zone: true, max: 2000 }) +
        VA.champ(t.base, saisie("ag-base", ""), { id: "ag-base", max: 100 }) + '</div><div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' +
        VA.bouton(t.demander, { plein: true, icone: "arrow", attrs: ' id="ag-demander"' }) +
        VA.bouton(t.apercu, { attrs: ' id="ag-apercu"' }) + "</div>";
    } else if (operateur(d.me)) {
      corps += '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VA.bouton(t.apercu, { attrs: ' id="ag-apercu"' }) + "</div>";
    }
    corps += '<div id="ag-apercu-zone" aria-live="polite">' + (st.apercu ? apercu(lg, t, st.apercu) : "") + "</div>";
    if (admin(d.me)) {
      corps += '<details' + (st.budgetOuvert ? " open" : "") + ' style="margin-top:14px"><summary style="cursor:pointer;font-weight:600;font-size:14px">' + t.budget + '</summary><div class="fg fg3" style="margin-top:12px">' +
        VA.champ(t.budgetMois, saisie("ag-mois", b.budget && b.budget.monthly_eur), { id: "ag-mois", type: "number", min: 0, maxv: 10000, pas: "any" }) +
        VA.champ(t.plafond, saisie("ag-plafond", b.budget && b.budget.per_request_max_eur), { id: "ag-plafond", type: "number", min: 0, maxv: 100, pas: "any" }) +
        VA.champ(t.modele, saisie("ag-modele", b.budget && b.budget.model), { id: "ag-modele", max: 60 }) + '</div><div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' +
        VA.bouton(t.enregistrerBudget, { attrs: ' id="ag-budget"' }) + "</div></details>";
    }
    if (reqs.length) {
      corps += '<h3 style="margin:18px 0 6px;font-size:15px">' + t.demandes + "</h3>" + reqs.map(function (q, i) {
        var tete = esc(t.etats[q.status] || q.status) + " · " + VA.jourHeure(q.created_at, lg) + " · " + esc(q.by || "—") + (q.mountpoint ? " · " + esc(q.mountpoint) : "") +
          (typeof q.cost_eur === "number" ? " · " + VA.nb(q.cost_eur, lg, 3) + " €" : "");
        return '<details' + (i === 0 && (q.answer || q.error) ? " open" : "") + ' style="padding:10px 0;border-top:1px solid var(--line)"><summary style="cursor:pointer;font-size:13.5px;color:var(--ink2)">' + tete + " — " + esc(String(q.question).slice(0, 120)) +
          '</summary><p style="margin:8px 0 0;white-space:pre-wrap;font-size:14px;color:var(--ink2)">' + esc(q.question) + "</p>" +
          (q.answer ? '<p style="margin:8px 0 0;white-space:pre-wrap;font-size:14px;color:var(--ink)">' + esc(q.answer) + "</p>" : "") +
          (q.error ? '<p style="margin:8px 0 0;font-size:14px;color:var(--errt)">' + esc(q.error) + "</p>" : "") +
          (typeof q.input_tokens === "number" ? '<p style="margin:6px 0 0;font-size:12px;color:var(--mut)">' + t.jetons(VA.nb(q.input_tokens, lg), VA.nb(q.output_tokens, lg)) + "</p>" : "") +
          "</details>";
      }).join("");
    }
    return VA.carte("chip", t.assistant, t.assistantMeta, '<div id="ag-assistant-msg"></div>' + corps, "c12");
  }

  function carteDiag(lg, t, d) {
    var f = d.flotte;
    if (VA.enErreur(f) || !f) { return ""; }
    var s = (f.stations || []).filter(function (x) { return (x.diagnoses || []).length || typeof x.learning_ratio === "number"; });
    if (!s.length) { return ""; }
    var esc = VA.esc;
    return VA.carte("list", t.diag, t.diagMeta, VA.tableau(t.diagCols, s.map(function (x) {
      var dg = (x.diagnoses || []).map(function (y) { return esc(diagLibelle(y.class, lg)); }).join(", ") || t.rien;
      return '<tr><td class="m">' + esc(x.mountpoint) + '</td><td style="white-space:normal">' + dg + '</td><td class="m">' +
        (typeof x.learning_ratio === "number" ? VA.nb(Math.round(x.learning_ratio * 100), lg) + " %" : "—") + '</td><td class="m">' + VA.quand(x.at_utc, lg) + "</td></tr>";
    }), 560), "c12");
  }

  function contenu(lg, d) {
    var t = T[lg], ajouts = carteAssistant(lg, t, d) + carteDiag(lg, t, d);
    var bilan = "";
    if (!VA.enErreur(d.propositions) && Array.isArray(d.propositions.proposals)) {
      var n = d.propositions.proposals.filter(function (p) { return p.status === "pending"; }).length;
      bilan = VA.bilan(t.attente + " · " + VA.nb(n, lg), n ? "warn" : "");
    }
    return (st.msg ? VA.message(st.msg[0], st.msg[1]) : "") + VA.entetePage(t.titre, t.intro, "") + bilan +
      '<div class="g">' + carteInterne(lg, t, d) + carteComptes(lg, t, d) + "</div>" +
      // Partie ajoutée (protocole de comparaison v2), seulement quand elle a un panneau.
      (ajouts ? '<!-- vigie:ajouts --><div class="g" style="margin-top:22px">' + ajouts + "</div>" : "");
  }

  // ---- fenêtre des propositions
  function actionProposee(p, t) {
    var x = p.params || {};
    switch (p.kind) {
      case "set_state": return p.mountpoint + " → « " + x.state + " »";
      case "station_message": return p.mountpoint + " (" + x.severity + ") : « " + x.message + " »";
      case "engine_toggle": return p.mountpoint + " : " + [x.ppp_enabled !== null && x.ppp_enabled !== undefined ? "PPP " + (x.ppp_enabled ? "on" : "off") : "",
        x.rtk_enabled !== null && x.rtk_enabled !== undefined ? "RTK " + (x.rtk_enabled ? "on" : "off") : ""].filter(Boolean).join(", ");
      case "ack_alert": return (t.genres.ack_alert) + " n° " + x.alert_id;
      default: return p.mountpoint || "";
    }
  }
  function propositions(d, outils) {
    var lg = outils.langue(), t = T[lg], esc = VA.esc, op = operateur(d.me);
    var corpsListe = function (liste) {
      if (!liste.length) { return VA.etat("vide", st.filtre === "pending" ? t.aucune : t.aucuneTout, t.introProps); }
      return liste.map(function (p) {
        var s = t.statuts[p.status] || p.status;
        return '<div style="display:flex;flex-direction:column;gap:6px;padding:14px 0;border-top:1px solid var(--line)" data-id="' + esc(p.id) + '">' +
          '<span style="display:flex;justify-content:space-between;gap:10px;align-items:baseline"><span style="font-weight:600">' + esc(p.title) +
          '</span><span style="font-family:' + VA.MONO + ';font-size:12px;color:' + (p.status === "pending" ? "var(--warnt)" : "var(--mut)") + '">' + esc(s) + "</span></span>" +
          '<span style="font-size:12.5px;color:var(--mut)">n° ' + esc(p.id) + " · " + esc(p.agent) + " · " + esc(t.genres[p.kind] || p.kind) + " · " + VA.jourHeure(p.created_at_utc, lg) + "</span>" +
          (p.kind !== "note" ? '<span style="font-size:14px;font-weight:600">' + t.action + esc(actionProposee(p, t)) + "</span>" : "") +
          '<span style="font-size:14px;line-height:1.55;color:var(--ink2);white-space:pre-wrap">' + esc(p.rationale) + "</span>" +
          (p.evidence ? '<details style="font-size:12.5px;color:var(--mut)"><summary style="cursor:pointer">' + t.elements + '</summary><pre style="white-space:pre-wrap;font-family:' + VA.MONO + '">' +
            esc(JSON.stringify(p.evidence, null, 2)) + "</pre></details>" : "") +
          (p.status === "pending" && op ? '<span style="display:flex;gap:10px;flex-wrap:wrap">' + VA.bouton(p.kind === "note" ? t.lue : t.approuver, { plein: true, attrs: ' data-ok="' + esc(p.id) + '"' }) +
            VA.bouton(t.refuser, { attrs: ' data-non="' + esc(p.id) + '"' }) + "</span>" : "") +
          (p.decided_at_utc ? '<span style="font-size:12.5px;color:var(--mut)">' + esc(t.par(s, p.decided_by || "—", VA.jourHeure(p.decided_at_utc, lg))) +
            (p.decision_note ? " : " + esc(p.decision_note) : "") + (p.result && p.result.error ? " — " + esc(p.result.error) : "") + "</span>" : "") + "</div>";
      }).join("");
    };
    var corps = "<p>" + t.introProps + '</p><div class="fg" style="margin-top:14px">' +
      VA.champ(t.afficher, st.filtre, { id: "ag-filtre", options: [["pending", t.enAttente], ["", t.toutes]] }) +
      '</div><div id="ag-props-msg" style="margin-top:12px"></div><div id="ag-props" aria-live="polite"></div>';
    // Même liste à relire dans Système › Comptes et droits, onglet « Comptes IA » (équipe seulement).
    VA.dialogue(t.props, corps, (op ? '<a href="comptes.html#ia" style="display:inline-flex;align-items:center;min-height:44px;margin-right:auto;color:var(--ink);font-weight:600;font-size:14px">' + t.versComptes + "</a>" : "") + VA.bouton(t.fermer), function (dlg) {
      var zone = dlg.querySelector("#ag-props"), msg = dlg.querySelector("#ag-props-msg");
      var charger = function () {
        return outils.api("/api/v1/agent/proposals" + (st.filtre ? "?status=" + st.filtre : "")).then(function (r) {
          zone.innerHTML = corpsListe((r && r.proposals) || []);
          zone.querySelectorAll("button[data-ok],button[data-non]").forEach(function (b) {
            b.addEventListener("click", function () {
              var ok = b.hasAttribute("data-ok"), id = b.getAttribute(ok ? "data-ok" : "data-non");
              b.disabled = true;
              outils.api("/api/v1/agent/proposals/" + encodeURIComponent(id) + (ok ? "/approve" : "/reject"), { methode: "POST" }).then(function (x) {
                msg.innerHTML = ok ? (x && x.status === "failed" ? VA.message("err", t.echecAction(x.result && x.result.error)) : VA.message("ok", t.traitee)) : VA.message("ok", t.refusee);
                outils.rafraichir();
                return charger();
              }, function (e) {
                b.disabled = false;
                if (!(e instanceof Vigie.Muet)) { msg.innerHTML = VA.message("err", t.echec(e.message)); }
              });
            });
          });
        }, function (e) { if (!(e instanceof Vigie.Muet)) { msg.innerHTML = VA.message("err", t.echec(e.message)); } });
      };
      dlg.querySelector(".pied button").addEventListener("click", VA.fermer);
      var sel = dlg.querySelector("#ag-filtre");
      sel.addEventListener("change", function () { st.filtre = sel.value; charger(); });
      charger();
    });
  }

  Vigie.page({
    onglet: "alertes.html", sous: "agents.html", titre: { fr: "Agents IA", en: "AI agents" }, intervalle: 30000,
    charger: function (api) {
      return Promise.all([VA.lire(api, "/api/v1/me"), VA.lire(api, "/api/v1/fleet/agents"), VA.lire(api, "/api/v1/watch/bases?verdict=silent"),
        VA.lire(api, "/api/v1/alerts?open=false&limit=500"), VA.lire(api, "/api/v1/agents"), VA.lire(api, "/api/v1/agent/proposals?limit=500"),
        VA.lire(api, "/api/v1/ai/budget"), VA.lire(api, "/api/v1/ai/requests")]).then(function (r) {
        return { me: VA.enErreur(r[0]) ? null : r[0], flotte: r[1], muettes: r[2], resolues: r[3], agents: r[4], propositions: r[5], budget: r[6], demandes: r[7] };
      });
    },
    contenu: function (lg, d) { return contenu(lg, d); },
    brancher: function (main, d, outils) {
      var t = T[outils.langue()];
      VA.reessayer(main, outils);
      var lien = main.querySelector("section.c5 a[href='comptes.html#ia']");
      if (lien) { lien.addEventListener("click", function (ev) { ev.preventDefault(); propositions(d, outils); }); }
      var zone = main.querySelector("#ag-assistant-msg");
      ["ag-question", "ag-base", "ag-mois", "ag-plafond", "ag-modele"].forEach(function (id) {
        var el = main.querySelector("#" + id);
        if (el) { el.addEventListener("input", function () { st.saisie[id] = el.value; }); }
      });
      var det = main.querySelector("#ag-mois") && main.querySelector("#ag-mois").closest("details");
      if (det) { det.addEventListener("toggle", function () { st.budgetOuvert = det.open; }); }
      var dem = main.querySelector("#ag-demander");
      if (dem) {
        dem.addEventListener("click", function () {
          var q = main.querySelector("#ag-question").value.trim(), mp = main.querySelector("#ag-base").value.trim();
          if (q.length < 5) { zone.innerHTML = VA.message("warn", t.courte); return; }
          dem.disabled = true;
          outils.api("/api/v1/ai/ask", { methode: "POST", corps: { question: q, mountpoint: mp || null } }).then(function (r) {
            delete st.saisie["ag-question"]; delete st.saisie["ag-base"]; st.apercu = null;
            st.msg = ["ok", t.reponse(VA.nb(Number(r && r.cost_eur) || 0, outils.langue(), 3))];
            outils.rafraichir();
          }, function (e) {
            dem.disabled = false;
            if (!(e instanceof Vigie.Muet)) { zone.innerHTML = VA.message("err", t.echec(e.message)); }
          });
        });
      }
      var ap = main.querySelector("#ag-apercu");
      if (ap) {
        ap.addEventListener("click", function () {
          var q = main.querySelector("#ag-question"), b = main.querySelector("#ag-base");
          var corps = { question: q ? q.value.trim() : "", mountpoint: b && b.value.trim() ? b.value.trim() : null };
          ap.disabled = true;
          outils.api("/api/v1/ai/apercu", { methode: "POST", corps: corps }).then(function (r) {
            ap.disabled = false;
            st.apercu = r;
            var z = main.querySelector("#ag-apercu-zone");
            if (z) { z.innerHTML = apercu(outils.langue(), t, r); brancherFermer(); }
          }, function (e) {
            ap.disabled = false;
            if (!(e instanceof Vigie.Muet)) { zone.innerHTML = VA.message("err", t.echec(e.message)); }
          });
        });
      }
      var brancherFermer = function () {
        var f = main.querySelector("#ag-apercu-fermer");
        if (f) {
          f.addEventListener("click", function () {
            st.apercu = null;
            var z = main.querySelector("#ag-apercu-zone");
            if (z) { z.innerHTML = ""; }
          });
        }
      };
      brancherFermer();
      var bud = main.querySelector("#ag-budget");
      if (bud) {
        bud.addEventListener("click", function () {
          var n = function (id) { var v = main.querySelector(id).value.trim(); return v === "" ? null : Number(v); };
          bud.disabled = true;
          outils.api("/api/v1/ai/budget", { methode: "PATCH", corps: { monthly_eur: n("#ag-mois"), per_request_max_eur: n("#ag-plafond"),
            model: main.querySelector("#ag-modele").value.trim() } }).then(function () {
            st.saisie = {};
            st.msg = ["ok", t.budgetOk];
            outils.rafraichir();
          }, function (e) {
            bud.disabled = false;
            if (!(e instanceof Vigie.Muet)) { zone.innerHTML = VA.message("err", t.echec(e.message)); }
          });
        });
      }
    }
  });
})();
