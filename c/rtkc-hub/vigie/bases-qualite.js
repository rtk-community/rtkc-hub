// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Bases › Rapports de qualité » (propre au hub C,
// docs/hub-c/rapport-qualite-jour.md). Un rapport par base et par jour UTC terminé, écrit par le hub :
//   GET /api/v1/quality-reports?day=               réglage, règles, jours, verdict de chaque base ;
//   PUT /api/v1/quality-reports {enabled}          interrupteur, ÉTEINT d'origine (administrateur) ;
//   GET /api/v1/bases/{mp}/quality-reports?days=   rapports complets d'une base ;
//   GET /api/v1/quality-reports.csv?day=           fichier CSV du jour affiché.
// La page ne calcule aucun verdict : elle montre ceux du hub, avec leur raison. Un propriétaire de bases
// ne voit que les siennes.
/* global Vigie, VB */
(function () {
  "use strict";
  var R = "/api/v1/quality-reports", PAS = 100;
  var CRIT = ["stream", "latency", "crc", "score", "announced_position", "signal", "computed_position"];
  var GENRE = { passed: "ok", failed: "err", unknown: "warn", not_checked: "mut" };
  var T = {
    fr: {
      titre: "Rapports de qualité", deux: " : ",
      intro: "Chaque jour, un verdict par base : réussi, échoué, ou ne peut pas juger quand les mesures manquent.",
      reglT: "Rapport journalier par base", active: "activé", coupe: "coupé", origine: "Éteint d’origine.",
      reglX: "Chaque jour terminé (heure UTC), le hub relit ce qu’il a déjà mesuré sur chaque base et écrit un rapport. Il ne mesure rien de plus.",
      premier: "Le premier rapport porte sur la veille ; il arrive dans l’heure.", garde: "Un rapport écrit ne change plus.",
      illisible: "Le réglage gardé en base est illisible : les rapports sont coupés. Activez-les de nouveau.",
      admin: "Ce réglage est réservé à l’administrateur.",
      en: function (on) { return on ? "Rapports activés." : "Rapports coupés. Les anciens restent lisibles."; },
      refus: function (m) { return "Refusé par le hub : " + m; },
      critere: "Critère à examiner", tousCriteres: "Tous les rapports", aideCritere: "Choisissez un critère pour voir les bases en échec ou sans conclusion sur ce point.",
      aucun: "Aucune base ne correspond à ces filtres.",
      jour: "Jour", jourUtc: "Jour UTC", csv: "Télécharger le CSV du jour", filtre: "Filtrer par verdict", tous: "Toutes", base: "Base", verdict: "Verdict", raisons: "Ce qui ne va pas", ouvrir: "Détail",
      v: { passed: "réussi", failed: "échoué", unknown: "ne peut pas juger", not_checked: "non contrôlé" },
      c: { stream: "Flux reçu", latency: "Latence", crc: "Trames rejetées", score: "Score santé", announced_position: "Position annoncée", signal: "Qualité des signaux", computed_position: "Position calculée (PPP)" },
      r: { not_measured: "aucune mesure ce jour-là", partly_measured: "trop peu de mesures", measurement_gaps: "les trous de mesure peuvent cacher une coupure", beyond_threshold: "au-delà du seuil", undecided: "mesures partagées, impossible de conclure",
        summarised: "détail déjà résumé par heure : il ne reste que des moyennes", no_reference: "la base n’a pas de position de référence", ppp_off: "le calcul PPP est éteint pour cette base" },
      rien: "rien", nonControle: function (x) { return "Non contrôlé : " + x; },
      suivies: function (n) { return n + (n > 1 ? " bases sans contrôle qualité n’ont pas de rapport." : " base sans contrôle qualité n’a pas de rapport."); },
      sans: function (n) { return n + (n > 1 ? " bases suivies n’ont pas encore de rapport pour ce jour." : " base suivie n’a pas encore de rapport pour ce jour."); },
      eteintT: "Rapports éteints", eteintX: "Aucun rapport n’est écrit. Un administrateur peut les activer ci-dessus.",
      attenteT: "Pas encore de rapport", attenteX: "Le premier arrive dans l’heure qui suit l’activation, puis chaque jour après minuit UTC.",
      videT: "Aucune base ici", videX: "Aucune base n’a ce verdict ce jour-là.",
      inconnuT: "Donnée inconnue", inconnu: "Les rapports n’ont pas pu être lus.", chargement: "Lecture des rapports…",
      detailT: function (mp) { return "Rapport de " + mp; }, fermer: "Fermer", histo: "Derniers jours",
      pire: "Pire valeur", a: "à", mauvais: "Minutes mauvaises", mauvaisH: "Heures mauvaises", suite: "la plus longue suite", des: "dès", seuil: "Seuil", mesure: "Mesuré", sur: "sur", min: "min", h: "h", utc: "UTC", plus: "Afficher la suite",
      mp: "Multitrajet", sauts: "Sauts de phase (pour 1 000)", compl: "Données reçues", indecises: "Heures sans conclusion possible",
      reglesT: "Comment le verdict est donné",
      regles: function (r, n) { return [
        "Aucune moyenne de la journée ne sert à juger : une minute est mauvaise dès qu’une seule de ses mesures (une toutes les 10 secondes) dépasse le seuil.",
        "Échoué : au moins un critère échoue. Ne peut pas juger : aucun n’échoue, mais l’un d’eux manque de mesures. Réussi : tous les critères contrôlés sont bons.",
        "Flux reçu, latence, trames rejetées, score, position annoncée : échec à " + r.consecutive_min + " minutes mauvaises de suite, ou à " + r.total_min + " dans la journée.",
        "Une minute de flux est mauvaise si la base s’est tue. Une panne du caster ou du contrôle qualité du hub, une quarantaine, ou le silence de toutes les bases suivies à la fois ne compte pas contre la base : ces minutes sont non mesurées.",
        "Latence : plus de " + n(r.latency_ms, 0) + " ms. Trames rejetées : plus de " + n(r.crc * 100, 1) + " %. Score santé : moins de " + n(r.score, 0) + ". Position annoncée (message 1005) : à plus de " + n(r.announced_m, 3) + " m de la référence.",
        "Qualité des signaux : une heure est mauvaise si le multitrajet d’une constellation atteint " + n(r.multipath_m, 2) + " m, si les sauts de phase atteignent " + n(r.slips_per_1000, 0) + " pour 1 000, ou si " + n(r.completeness * 100, 0) + " % des données ou moins arrivent. Une seule heure mauvaise suffit pour l’échec.",
        "Position calculée (PPP) : une heure est mauvaise si la médiane et au moins " + n(r.ppp_share * 100, 0) + " % des solutions dépassent le seuil de mouvement de la surveillance. Une seule suffit pour l’échec.",
        "Il faut " + n(r.coverage * 100, 0) + " % de mesures pour dire « réussi ». Pour les critères à la minute, " + r.consecutive_min + " minutes mauvaises ou non mesurées de suite, ou " + r.total_min + " dans la journée, donnent au moins « ne peut pas juger ».",
        "« Non contrôlé » ne change pas le verdict : le PPP est éteint pour cette base, ou elle n’a pas de position de référence."]; },
      valeurs: "Les valeurs ci-dessus sont celles d’aujourd’hui. Chaque rapport garde les seuils du jour où il a été écrit."
    },
    en: {
      titre: "Quality reports", deux: ": ",
      intro: "Each day, one verdict per base: passed, failed, or cannot judge when measurements are missing.",
      reglT: "Daily report for each base", active: "on", coupe: "off", origine: "Off by default.",
      reglX: "Once a day is over (UTC time), the hub reads back what it already measured on each base and writes a report. It measures nothing more.",
      premier: "The first report covers the day before; it arrives within the hour.", garde: "A written report never changes.",
      illisible: "The stored setting cannot be read: reports are off. Turn them on again.",
      admin: "This setting is reserved for the administrator.",
      en: function (on) { return on ? "Reports turned on." : "Reports turned off. Earlier ones stay readable."; },
      refus: function (m) { return "Refused by the hub: " + m; },
      critere: "Criterion to check", tousCriteres: "All reports", aideCritere: "Select a criterion to show failed and inconclusive results for that criterion.",
      aucun: "No bases match these filters.",
      jour: "Day", jourUtc: "UTC day", csv: "Download the day’s CSV", filtre: "Filter by verdict", tous: "All", base: "Base", verdict: "Verdict", raisons: "What is wrong", ouvrir: "Details",
      v: { passed: "passed", failed: "failed", unknown: "cannot judge", not_checked: "not checked" },
      c: { stream: "Stream received", latency: "Latency", crc: "Rejected frames", score: "Health score", announced_position: "Announced position", signal: "Signal quality", computed_position: "Computed position (PPP)" },
      r: { not_measured: "no measurement that day", partly_measured: "too few measurements", measurement_gaps: "the gaps in the measurements may hide an outage", beyond_threshold: "beyond the threshold", undecided: "split measurements, no conclusion possible",
        summarised: "detail already summed up by hour: only averages remain", no_reference: "the base has no reference position", ppp_off: "PPP is off for this base" },
      rien: "nothing", nonControle: function (x) { return "Not checked: " + x; },
      suivies: function (n) { return n + (n > 1 ? " bases without quality control have no report." : " base without quality control has no report."); },
      sans: function (n) { return n + (n > 1 ? " monitored bases have no report for this day yet." : " monitored base has no report for this day yet."); },
      eteintT: "Reports are off", eteintX: "No report is written. An administrator can turn them on above.",
      attenteT: "No report yet", attenteX: "The first one arrives within an hour of turning them on, then every day after midnight UTC.",
      videT: "No base here", videX: "No base has this verdict on that day.",
      inconnuT: "Unknown data", inconnu: "The reports could not be read.", chargement: "Reading the reports…",
      detailT: function (mp) { return "Report for " + mp; }, fermer: "Close", histo: "Recent days",
      pire: "Worst value", a: "at", mauvais: "Bad minutes", mauvaisH: "Bad hours", suite: "longest run", des: "from", seuil: "Threshold", mesure: "Measured", sur: "of", min: "min", h: "h", utc: "UTC", plus: "Show more",
      mp: "Multipath", sauts: "Cycle slips (per 1,000)", compl: "Data received", indecises: "Hours with no possible conclusion",
      reglesT: "How the verdict is given",
      regles: function (r, n) { return [
        "No average over the day is used to judge: a minute is bad as soon as a single one of its measurements (one every 10 seconds) goes beyond the threshold.",
        "Failed: at least one criterion fails. Cannot judge: none fails, but one lacks measurements. Passed: every criterion checked is good.",
        "Stream received, latency, rejected frames, score, announced position: failure at " + r.consecutive_min + " bad minutes in a row, or " + r.total_min + " over the day.",
        "A stream minute is bad if the base went silent. A failure of the hub’s caster or quality control, a quarantine, or all monitored bases going silent at once does not count against the base: those minutes are not measured.",
        "Latency: more than " + n(r.latency_ms, 0) + " ms. Rejected frames: more than " + n(r.crc * 100, 1) + " %. Health score: under " + n(r.score, 0) + ". Announced position (message 1005): more than " + n(r.announced_m, 3) + " m from the reference.",
        "Signal quality: an hour is bad if the multipath of one constellation reaches " + n(r.multipath_m, 2) + " m, if cycle slips reach " + n(r.slips_per_1000, 0) + " per 1,000, or if " + n(r.completeness * 100, 0) + " % of the data or less arrives. A single bad hour is a failure.",
        "Computed position (PPP): an hour is bad if the median and at least " + n(r.ppp_share * 100, 0) + " % of the solutions go beyond the movement threshold of the monitoring. A single one is a failure.",
        n(r.coverage * 100, 0) + " % of the measurements are needed to say “passed”. For minute criteria, " + r.consecutive_min + " bad or unmeasured minutes in a row, or " + r.total_min + " over the day, give “cannot judge” at best.",
        "“Not checked” does not change the verdict: PPP is off for this base, or it has no reference position."]; },
      valeurs: "The values above are today’s. Each report keeps the thresholds of the day it was written."
    }
  };
  var UNITE = { latency: ["ms", 0, 1], crc: ["%", 2, 100], score: ["", 0, 1], announced_position: ["m", 3, 1], computed_position: ["m", 3, 1] };
  var st = { jour: null, filtre: "", critere: "", base: null, detail: null, msg: null, occupe: false, limite: PAS }, suivi = false, CTX = {};

  function lireSur(api, chemin) { return api(chemin).then(function (r) { return r; }, function (e) { if (e instanceof Vigie.Muet) { throw e; } return { erreur: e }; }); }
  // 30 jours, ou plus si le jour choisi est plus ancien (182 au plus, le plafond de conservation).
  function cheminBase(mp, jour) {
    var j = jour ? Math.ceil((Date.now() - Date.parse(jour + "T00:00:00Z")) / 86400000) + 1 : 0;
    return "/api/v1/bases/" + encodeURIComponent(mp) + "/quality-reports?days=" + Math.min(182, Math.max(30, j || 0));
  }
  // Le clic sur une base et la relecture périodique alimentent le même panneau.
  // Seule la dernière lecture lancée peut encore en remplacer le contenu.
  var lectureDetail = 0, selectionDetail = 0;
  function charger(api) {
    var numero = ++lectureDetail;
    var liste = R + (st.jour ? "?day=" + encodeURIComponent(st.jour) : "");
    return Promise.all([lireSur(api, "/api/v1/me"), lireSur(api, liste), st.base ? lireSur(api, cheminBase(st.base, st.jour)) : null])
      .then(function (r) {
        if (numero === lectureDetail && r[2]) { st.detail = r[2]; }
        return { me: r[0].erreur ? null : r[0], l: r[1], selection: selectionDetail, detail: st.detail };
      });
  }
  function admin(d) { return !!d.me && d.me.role === "admin"; }
  function hm(min) { return ("0" + Math.floor(min / 60)).slice(-2) + ":" + ("0" + min % 60).slice(-2); }
  function moment(v, unite, t) { return typeof v === "number" ? hm(unite === "hour" ? v * 60 : v) + " " + t.utc : ""; }
  function jourTexte(j, lg) {
    var x = new Date(j + "T00:00:00Z");
    return isNaN(x) ? String(j) : x.toLocaleDateString(lg === "en" ? "en-GB" : "fr-FR", { timeZone: "UTC", weekday: "short", day: "numeric", month: "long", year: "numeric" });
  }
  function valeur(id, v, lg) {
    var u = UNITE[id];
    return u && typeof v === "number" ? VB.nb(v * u[2], u[1], lg) + (u[0] ? " " + u[0] : "") : "—";
  }

  function carteReglage(d, lg, t) {
    var x = d.l, on = !!x.enabled, nom = VB.esc(t.reglT + t.deux + (on ? t.active : t.coupe));
    var h = '<div class="reg">' + (admin(d) ? '<button type="button" id="bq-inter" class="interrupteur gd" role="switch" aria-checked="' + on + '" data-on="' + on + '" aria-label="' + nom + '" style="border:0;padding:0;margin-top:2px"><span></span></button>'
      : '<span class="interrupteur" role="img" data-on="' + on + '" aria-label="' + nom + '" style="margin-top:2px"><span></span></span>') +
      '<div style="flex:1 1 auto;min-width:0"><div class="rgt">' + (on ? t.active : t.coupe) + '</div><div class="rgx">' + t.reglX + " " + t.garde + " " + t.origine + (on ? "" : " " + t.premier) + (admin(d) ? "" : " " + t.admin) + "</div></div></div>";
    if (x.setting_unreadable) { h += '<div style="margin-top:12px">' + VB.msg("err", t.illisible) + "</div>"; }
    if (st.msg) { h += '<div data-msg style="margin-top:12px">' + VB.msg(st.msg[0], VB.esc(st.msg[1])) + "</div>"; }
    return VB.card("sliders", t.reglT, "", h, "c12", ' id="reglage"');
  }
  // Critères qui expliquent le verdict : les échecs, puis ce qui manque ; ce qui n'est pas contrôlé est dit.
  function raisons(x, t) {
    var res = x.results || {}, de = function (e) { return CRIT.filter(function (c) { return res[c] === e; }).map(function (c) { return t.c[c]; }); };
    var ko = de("failed").map(function (c) { return c + t.deux + t.v.failed; }).concat(de("unknown").map(function (c) { return c + t.deux + t.v.unknown; }));
    var nc = de("not_checked");
    return (ko.length ? ko.join(" · ") : t.rien) + (nc.length ? '<span style="display:block;color:var(--mut);font-size:13px">' + t.nonControle(nc.join(", ")) + "</span>" : "");
  }
  function carteJour(d, lg, t) {
    var x = d.l, j = (x.days || []).filter(function (y) { return y.day === x.day; })[0], e = VB.esc;
    if (!x.day || !j) {
      return VB.card("list", t.jour, "", VB.vide(x.enabled ? "vide" : "eteint", x.enabled ? t.attenteT : t.eteintT, x.enabled ? t.attenteX : t.eteintX), "c12", ' id="jour"');
    }
    // Le critère restreint la liste, les boutons gardent le verdict global du rapport.
    var comptes = { failed: 0, unknown: 0, passed: 0 };
    var rapports = st.critere ? x.items.filter(function (i) {
      var resultat = i.results && i.results[st.critere];
      if (resultat !== "failed" && resultat !== "unknown") { return false; }
      comptes[i.verdict]++;
      return true;
    }) : x.items;
    var total = st.critere ? comptes : j;
    var filtres = [["", t.tous, rapports.length], ["failed", t.v.failed, total.failed], ["unknown", t.v.unknown, total.unknown], ["passed", t.v.passed, total.passed]];
    var h = '<div style="display:flex;gap:12px;flex-wrap:wrap;align-items:flex-end;margin-bottom:14px">' + '<div style="flex:0 1 300px;min-width:0">' +
      VB.champ("bq-jour", t.jourUtc, { options: x.days.map(function (y) { return [y.day, e(jourTexte(y.day, lg))]; }), valeur: x.day }) + "</div>" +
      '<a data-csv download href="' + R + ".csv?day=" + encodeURIComponent(x.day) + '" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;color:var(--ink2);text-decoration:underline">' + VB.ico("down", 16) + t.csv + "</a></div>" +
      '<div style="max-width:100%;width:320px;margin-bottom:14px">' +
      VB.champ("bq-critere", t.critere, { options: [["", t.tousCriteres]].concat(CRIT.map(function (c) { return [c, t.c[c]]; })),
        valeur: st.critere, aide: t.aideCritere }) + "</div>" +
      '<div role="group" aria-label="' + t.filtre + '" style="display:flex;gap:8px;flex-wrap:wrap;margin-bottom:10px">' + filtres.map(function (f) {
        var on = st.filtre === f[0];
        return '<button type="button" data-filtre="' + f[0] + '" aria-pressed="' + on + '" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 14px;border-radius:999px;cursor:pointer;font:500 13.5px Verdana,Geneva,\'DejaVu Sans\',sans-serif;border:1px solid ' +
          (on ? "var(--ink);background:var(--ink);color:var(--bg)" : "var(--line);background:transparent;color:var(--ink2)") + '">' + f[1] + " <span>" + VB.nb(f[2], 0, lg) + "</span></button>";
      }).join("") + "</div>";
    var vus = rapports.filter(function (i) { return !st.filtre || i.verdict === st.filtre; }), pris = vus.slice(0, st.limite);
    var bouton = function (i) { return '<button type="button" data-base="' + e(i.mountpoint) + '" aria-label="' + e(t.detailT(i.mountpoint)) + '" style="min-height:44px;padding:0 12px;border-radius:10px;border:1px solid var(--line);background:transparent;color:var(--ink);cursor:pointer;font:600 13.5px Verdana,Geneva,\'DejaVu Sans\',sans-serif">' + t.ouvrir + "</button>"; };
    if (!pris.length) { h += VB.vide("vide", t.videT, st.critere ? t.aucun : t.videX); }
    else if (VB.tel()) { h += pris.map(function (i) { return '<div data-ligne="' + e(i.mountpoint) + '">' + VB.ligneTel(e(i.mountpoint), VB.pill(GENRE[i.verdict], t.v[i.verdict]), raisons(i, t)) + bouton(i) + "</div>"; }).join(""); }
    else {
      h += VB.tableau([t.base, t.verdict, t.raisons, ""], pris.map(function (i) {
        return '<tr data-ligne="' + e(i.mountpoint) + '"><td><b>' + e(i.mountpoint) + "</b></td><td>" + VB.pill(GENRE[i.verdict], t.v[i.verdict]) + '</td><td style="white-space:normal">' + raisons(i, t) + "</td><td>" + bouton(i) + "</td></tr>";
      }), 760);
    }
    if (vus.length > pris.length) { h += '<div style="margin-top:12px">' + VB.btn(t.plus, "", false, " data-plus") + "</div>"; }
    var notes = [x.without_report > 0 && x.enabled ? t.sans(x.without_report) : "", x.not_followed > 0 ? t.suivies(x.not_followed) : ""].filter(Boolean);
    if (notes.length) { h += '<p style="margin:14px 0 0;font-size:13px;color:var(--mut)">' + notes.join(" ") + "</p>"; }
    return VB.card("list", t.jour + t.deux + e(jourTexte(x.day, lg)), "", h, "c12", ' id="jour"');
  }

  function critere(c, lg, t) {
    var e = VB.esc, horaire = c.unit === "hour", u = horaire ? t.h : t.min, l = [];
    var ligne = function (k, v) { l.push(VB.kv(k, v)); };
    if (typeof c.worst === "number") { ligne(t.pire, valeur(c.id, c.worst, lg) + " " + t.a + " " + moment(c.worst_at, c.unit, t)); }
    if (typeof c.threshold === "number") { ligne(t.seuil, valeur(c.id, c.threshold, lg)); }
    var x = c.details;
    if (x) {
      [["multipath_m", t.mp, 1, 2, " m"], ["slips_per_1000", t.sauts, 1, 2, ""], ["completeness", t.compl, 100, 1, " %"]].forEach(function (k) {
        var y = x[k[0]];
        if (y) { ligne(k[1], VB.nb(y.worst * k[2], k[3], lg) + k[4] + " " + t.a + " " + moment(y.worst_at, "hour", t) + " (" + t.seuil.toLowerCase() + " " + VB.nb(y.threshold * k[2], k[3], lg) + k[4] + ")"); }
      });
    }
    if (c.measured > 0) { ligne(horaire ? t.mauvaisH : t.mauvais, c.bad + (c.bad > 0 ? " (" + t.suite + " " + c.longest + " " + u + ", " + t.des + " " + moment(c.longest_at, c.unit, t) + ")" : "")); }
    if (c.undecided > 0) { ligne(t.indecises, c.undecided); }
    if (c.expected > 0) { ligne(t.mesure, VB.nb(c.measured, 0, lg) + " " + t.sur + " " + VB.nb(c.expected, 0, lg) + " " + (c.measured_unit === "hour" ? t.h : t.min)); }
    return '<div data-critere="' + e(c.id) + '" style="padding:14px 0;border-top:1px solid var(--line)"><div style="display:flex;justify-content:space-between;gap:12px;flex-wrap:wrap"><h3 style="margin:0;font-size:15px">' + e(t.c[c.id] || c.id) + "</h3>" +
      VB.pill(GENRE[c.result] || "warn", e(t.v[c.result] || c.result)) + "</div>" + (c.reason ? '<p style="margin:6px 0 0;font-size:13.5px;color:var(--ink2)">' + e(t.r[c.reason] || c.reason) + ".</p>" : "") + l.join("") + "</div>";
  }
  function carteDetail(d, lg, t) {
    if (!st.base) { return ""; }
    var x = st.detail, h, fermer = VB.btn(t.fermer, "x", false, " data-fermer");
    if (!x) { h = '<p role="status">' + t.chargement + "</p>"; }
    else if (x.erreur || !Array.isArray(x.items)) { h = VB.vide("inconnu", t.inconnuT, t.inconnu); }
    else {
      var y = x.items.filter(function (i) { return i.day === d.l.day; })[0];
      h = y ? '<div style="margin-bottom:12px">' + VB.chipc(GENRE[y.verdict], t.v[y.verdict]) + '</div><div class="g">' + [0, 1].map(function (k) {
        return '<div class="c6">' + y.criteria.filter(function (c, i) { return (i < 4 ? 0 : 1) === k; }).map(function (c) { return critere(c, lg, t); }).join("") + "</div>";
      }).join("") + "</div>" : VB.vide("vide", t.attenteT, t.sans(1));
      h += '<h3 style="margin:18px 0 8px;font-size:15px">' + t.histo + '</h3><div style="display:flex;gap:8px;flex-wrap:wrap">' + x.items.map(function (i) {
        var on = i.day === d.l.day;
        return '<button type="button" data-histo="' + VB.esc(i.day) + '" aria-pressed="' + on + '" style="min-height:44px;padding:0 12px;border-radius:10px;cursor:pointer;font:13px Verdana,Geneva,\'DejaVu Sans\',sans-serif;color:var(--ink);background:' + (on ? "var(--p2)" : "transparent") + ";border:1px solid " + (on ? "var(--ink)" : "var(--line)") + '">' +
          VB.pill(GENRE[i.verdict], VB.esc(i.day) + t.deux + t.v[i.verdict]) + "</button>";
      }).join("") + "</div>";
    }
    return VB.card("flux", VB.esc(t.detailT(st.base)), "", h + '<div style="margin-top:16px">' + fermer + "</div>", "c12", ' id="detail" tabindex="-1"');
  }
  function carteRegles(d, lg, t) {
    var n = function (v, dec) { return VB.nb(v, dec, lg); };
    return VB.card("help", t.reglesT, "", '<ul style="margin:0;padding-left:20px;font-size:14px;line-height:1.6">' + t.regles(d.l.rules, n).map(function (x) { return "<li>" + VB.esc(x) + "</li>"; }).join("") +
      '</ul><p style="margin:12px 0 0;font-size:13px;color:var(--mut)">' + t.valeurs + "</p>", "c12", ' id="regles"');
  }

  function contenu(lg, d) {
    var t = T[lg];
    if (d.l.erreur || !d.l.rules) { return VB.ph(t.titre, t.intro) + '<div class="g">' + VB.card("list", t.jour, "", VB.vide("inconnu", t.inconnuT, t.inconnu), "c12") + "</div>"; }
    return VB.ph(t.titre, t.intro) + '<div class="g">' + carteReglage(d, lg, t) + carteJour(d, lg, t) + carteDetail(d, lg, t) + carteRegles(d, lg, t) + "</div>";
  }

  function voir(sel) {
    var x = document.querySelector("[data-lang]:not([hidden]) " + sel);
    if (x) { x.focus({ preventScroll: true }); x.scrollIntoView({ block: "start" }); }
  }
  function lireDetail(mp, jour) {
    var o = CTX.outils, numero = ++lectureDetail;
    // La coquille doit redessiner un rapport rouvert, même si ses mesures sont identiques.
    selectionDetail++;
    st.base = mp; st.detail = null;
    o.rendre(); voir("#detail");
    o.api(cheminBase(mp, jour)).then(function (r) { return r; }, function (e) { return { erreur: e }; }).then(function (r) {
      if (numero === lectureDetail) { st.detail = r; o.rendre(); }
    });
  }
  function brancher(main, d, outils) {
    var t = T[outils.langue()];
    CTX.outils = outils;
    if (!suivi) { suivi = true; VB.suivreLargeur(outils.rendre); }
    var chaque = function (sel, f) { main.querySelectorAll(sel).forEach(function (b) { b.addEventListener("click", function () { f(b); }); }); };
    chaque("#bq-inter", function () {
      if (st.occupe) { return; }
      var on = !d.l.enabled;
      st.occupe = true;
      outils.api(R, { methode: "PUT", corps: { enabled: on } }).then(function () { st.occupe = false; st.msg = ["ok", t.en(on)]; outils.rafraichir(); }, function (e) {
        st.occupe = false;
        st.msg = ["err", e instanceof Vigie.Muet ? VB.refus(e, outils.langue()) : t.refus(e.message)];
        outils.rendre();
      });
    });
    var critere = main.querySelector("#bq-critere");
    if (critere) { critere.onchange = function () { st.critere = critere.value; st.limite = PAS; outils.rendre(); }; }
    chaque("[data-filtre]", function (b) { st.filtre = b.getAttribute("data-filtre"); st.limite = PAS; outils.rendre(); });
    chaque("[data-plus]", function () { st.limite += PAS; outils.rendre(); });
    chaque("[data-base]", function (b) { lireDetail(b.getAttribute("data-base"), d.l.day); });
    chaque("[data-fermer]", function () { lectureDetail++; st.base = null; st.detail = null; outils.rendre(); });
    chaque("[data-histo]", function (b) { st.jour = b.getAttribute("data-histo"); outils.rafraichir(); });
    var s = main.querySelector("#bq-jour");
    if (s) { s.addEventListener("change", function () { st.jour = s.value; st.limite = PAS; outils.rafraichir(); }); }
  }

  Vigie.page({
    onglet: "bases.html", sous: "bases-qualite.html", titre: { fr: "Rapports de qualité", en: "Quality reports" }, intervalle: 300000,
    charger: charger, contenu: contenu, brancher: brancher
  });
})();
