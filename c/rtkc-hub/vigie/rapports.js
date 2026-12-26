// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Rapports d'erreur » (onglet Alertes). Tableau, et liste
// sous 640 px de large, remplis avec GET /api/v1/reports (groupes des 7 derniers jours par défaut) ; PATCH
// /api/v1/reports/{empreinte} (suivi, opérateur) ; GET /api/v1/reports/export (lot expurgé à
// transmettre pour correction, opérateur).
//
// Partie ajoutée : la fenêtre « Ouvrir » d'un groupe (détail, contexte, suivi, export), faite
// avec la fenêtre et les champs ; les filtres (période, origine,
// suivi), affichés dès que la liste dépasse 10 groupes, qu'un filtre est choisi, ou que le hub a
// plus de groupes sur 30 jours que sur la période montrée (sinon les périodes 24 heures et 30 jours
// et l'export d'une autre période seraient hors d'atteinte ; GET /api/v1/reports?since_h=720).
// Les filtres sont au-dessus de la liste, dans la grille de base (bloc <!-- vigie:ajouts-haut -->,
// décision du propriétaire du 16/12/2026, quatrième amendement du protocole de comparaison v2).
/* global Vigie, VA */
(function () {
  "use strict";
  var FILTRES_DES = 10;
  var st = { heures: 168, origine: "", suivi: "", groupes: [], msg: null };

  var T = {
    fr: {
      titre: "Rapports d’erreur", filtresT: "Filtrer les rapports",
      intro: "Les rapports envoyés par les Stations, les rovers, les applications et le hub lui-même. Ils arrivent expurgés (sans mots de passe ni positions exactes) et regroupés.",
      groupes: "Groupes de rapports", cols: ["Rapport", "Origine", "Nombre", "Dernier", ""], ouvrir: "Ouvrir", sep: " : ",
      origines: { hub: "Hub", station: "Stations", rover: "Rovers", app: "Applications", anonymous: "Anonymes" },
      videT: "Rien encore enregistré", vide: "Les rapports d’erreur apparaîtront ici dès qu’une Station, un rover, une application ou le hub en enverra un.",
      videFiltre: "Aucun groupe ne correspond aux filtres.",
      inconnuT: "Donnée inconnue", inconnu: "La liste des rapports n’a pas pu être lue. La valeur n’est pas zéro : elle n’est pas connue.",
      reessayer: "Réessayer",
      periode: "Période", origine: "Origine", suivi: "Suivi", toutes: "toutes", tous: "tous",
      periodes: [[24, "24 heures"], [168, "7 jours"], [720, "30 jours"]],
      suivis: { open: "ouvert", acknowledged: "vu", fixed: "corrigé", ignored: "ignoré" },
      niveau: "Niveau", erreur: "erreur", avertissement: "avertissement", code: "Code", versions: "Versions", emetteurs: "Émetteurs",
      premier: "Premier", dernier: "Dernier", nombre: "Nombre", contexte: "Contexte (le plus récent d’abord)", note: "Note de suivi",
      fermer: "Fermer", enregistrer: "Enregistrer le suivi", exporter: "Exporter pour correction",
      exporterAide: "Lot JSON expurgé de tous les groupes de la période, à transmettre pour correction.",
      enregistre: "Suivi enregistré.", exporte: "Lot de rapports exporté.", echec: function (m) { return "Refusé par le hub : " + m; }
    },
    en: {
      titre: "Error reports", filtresT: "Filter the reports",
      intro: "Reports sent by Stations, rovers, apps and the hub itself. They arrive redacted (no passwords or exact positions) and grouped.",
      groupes: "Report groups", cols: ["Report", "Origin", "Count", "Last", ""], ouvrir: "Open", sep: ": ",
      origines: { hub: "Hub", station: "Stations", rover: "Rovers", app: "Applications", anonymous: "Anonymous" },
      // Liste du téléphone : libellé court.
      originesCourtes: { app: "Apps" },
      videT: "Nothing recorded yet", vide: "Error reports will appear here as soon as a Station, a rover, an app or the hub sends one.",
      videFiltre: "No group matches the filters.",
      inconnuT: "Data unknown", inconnu: "The list of reports could not be read. The value is not zero: it is not known.",
      reessayer: "Try again",
      periode: "Period", origine: "Origin", suivi: "Follow-up", toutes: "all", tous: "all",
      periodes: [[24, "24 hours"], [168, "7 days"], [720, "30 days"]],
      suivis: { open: "open", acknowledged: "seen", fixed: "fixed", ignored: "ignored" },
      niveau: "Level", erreur: "error", avertissement: "warning", code: "Code", versions: "Versions", emetteurs: "Senders",
      premier: "First", dernier: "Last", nombre: "Count", contexte: "Context (most recent first)", note: "Follow-up note",
      fermer: "Close", enregistrer: "Save follow-up", exporter: "Export for fixing",
      exporterAide: "Redacted JSON batch of all groups of the period, to pass on for fixing.",
      enregistre: "Follow-up saved.", exporte: "Report batch exported.", echec: function (m) { return "Refused by the hub: " + m; }
    }
  };

  function operateur(me) { return !!me && (me.role === "operator" || me.role === "admin"); }
  function chemin() {
    return "/api/v1/reports?since_h=" + st.heures + (st.origine ? "&origin=" + encodeURIComponent(st.origine) : "") +
      (st.suivi ? "&status=" + encodeURIComponent(st.suivi) : "");
  }
  function versionsDe(g) { return (g.versions || []).filter(function (v) { return v !== null && v !== ""; }); }
  function titre(g, t) {
    var v = versionsDe(g);
    // Rapports du hub lui-même : nommés « Hub » (le nom technique du programme n'est pas montré).
    var nom = g.origin === "hub" ? t.origines.hub : g.software || t.origines[g.origin] || g.origin;
    return nom + (v.length === 1 ? " " + v[0] : "") + t.sep + g.message;
  }
  function filtresActifs() { return st.heures !== 168 || st.origine || st.suivi; }

  function filtres(t) {
    return '<div class="fg fg3">' +
      VA.champ(t.periode, st.heures, { id: "rp-heures", options: t.periodes }) +
      VA.champ(t.origine, st.origine, { id: "rp-origine", options: [["", t.toutes]].concat(Object.keys(t.origines).map(function (k) { return [k, t.origines[k]]; })) }) +
      VA.champ(t.suivi, st.suivi, { id: "rp-suivi", options: [["", t.tous]].concat(Object.keys(t.suivis).map(function (k) { return [k, t.suivis[k]]; })) }) +
      "</div>";
  }

  function contenu(lg, d) {
    var t = T[lg], esc = VA.esc, r = d.rapports, corps, meta = "", haut = "";
    st.groupes = [];
    if (VA.enErreur(r)) {
      corps = VA.etatIllisible(r, lg, t.inconnuT, t.inconnu, { href: "rapports.html", texte: t.reessayer, attrs: " data-reessayer" });
    } else {
      var g = r.groups || [];
      st.groupes = g;
      meta = VA.nb(g.length, lg);
      var m = d.mois, plus = !VA.enErreur(m) && m && (m.groups || []).length > g.length;
      if (g.length > FILTRES_DES || filtresActifs() || plus) { haut = VA.carte("sliders", t.filtresT, "", filtres(t), "c12", ' id="rp-filtres"'); }
      if (!g.length) {
        corps = VA.etat("vide", t.videT, filtresActifs() ? t.videFiltre : t.vide);
      } else if (VA.telephone()) {
        corps = g.map(function (x) {
          return VA.ligneTel(esc(titre(x, t)), '<span style="font-family:' + VA.MONO + '">' + VA.nb(x.count, lg) + "</span>",
            esc((t.originesCourtes || {})[x.origin] || t.origines[x.origin] || x.origin) + " · " + VA.quand(x.last_at_utc, lg),
            ' class="rp-ligne" role="button" tabindex="0"');
        }).join("");
      } else {
        corps = VA.tableau(t.cols, g.map(function (x) {
          return '<tr><td style="white-space:normal;color:var(--ink)">' + esc(titre(x, t)) + "</td><td>" + esc(t.origines[x.origin] || x.origin) +
            '</td><td class="m">' + VA.nb(x.count, lg) + '</td><td class="m">' + VA.quand(x.last_at_utc, lg) + "</td><td>" + VA.bouton(t.ouvrir) + "</td></tr>";
        }), 760);
      }
    }
    var periode = t.periodes.filter(function (p) { return p[0] === st.heures; })[0];
    var bilan = VA.enErreur(r) ? "" : VA.bilan(periode[1] + " · " + t.groupes + " · " + meta);
    return (st.msg ? VA.message(st.msg[0], st.msg[1]) : "") + VA.entetePage(t.titre, t.intro, "") + bilan +
      '<div class="g">' + (haut ? "<!-- vigie:ajouts-haut -->" + haut + "<!-- /vigie:ajouts-haut -->" : "") +
      VA.carte("box", t.groupes, meta, corps, "c12") + "</div>";
  }

  function exporter(outils, bouton, zone) {
    var t = T[outils.langue()];
    bouton.disabled = true;
    outils.api("/api/v1/reports/export?since_h=" + st.heures).then(function (j) {
      bouton.disabled = false;
      var n = new Date(), p = function (x) { return String(x).padStart(2, "0"); };
      VA.telecharger("rapports-hub-" + n.getFullYear() + p(n.getMonth() + 1) + p(n.getDate()) + p(n.getHours()) + p(n.getMinutes()) + ".json",
        "application/json", JSON.stringify(j, null, 2));
      zone.innerHTML = VA.message("ok", t.exporte);
    }, function (e) {
      bouton.disabled = false;
      if (!(e instanceof Vigie.Muet)) { zone.innerHTML = VA.message("err", t.echec(e.message)); }
    });
  }

  function ouvrir(g, d, outils) {
    var lg = outils.langue(), t = T[lg], esc = VA.esc, op = operateur(d.me);
    var v = versionsDe(g), dt = function (x) { var y = VA.date(x); return y ? VA.jourCourt(y, lg) + " " + VA.hm(y) : "—"; };
    var corps = '<div style="margin-top:14px">' +
      VA.cv(t.niveau, g.level === "error" ? t.erreur : t.avertissement, g.level === "error" ? "var(--errt)" : "var(--warnt)") +
      VA.cv(t.origine, esc(t.origines[g.origin] || g.origin)) + VA.cv(t.code, esc(g.code || "—")) +
      VA.cv(t.versions, esc(v.join(", ") || "—")) +
      VA.cv(t.emetteurs, VA.nb(g.reporters, lg) + ((g.reporter_list || []).length ? " · " + esc((g.reporter_list || []).join(", ")) : "")) +
      VA.cv(t.nombre, VA.nb(g.count, lg)) + VA.cv(t.premier, dt(g.first_at_utc)) + VA.cv(t.dernier, dt(g.last_at_utc)) + "</div>" +
      ((g.contexts || []).length ? '<details style="margin-top:12px;font-size:13px;color:var(--ink2)"><summary style="cursor:pointer">' + t.contexte +
        '</summary><pre style="margin:8px 0 0;white-space:pre-wrap;overflow-wrap:anywhere;font-family:' + VA.MONO + ';font-size:12.5px">' +
        esc(JSON.stringify(g.contexts, null, 2)) + "</pre></details>" : "") +
      (op ? '<div class="fg" style="margin-top:14px">' +
        VA.champ(t.suivi, g.status, { id: "rp-dlg-suivi", options: Object.keys(t.suivis).map(function (k) { return [k, t.suivis[k]]; }) }) +
        VA.champ(t.note, g.note || "", { id: "rp-dlg-note", max: 500 }) + "</div>" +
        '<p style="font-size:12.5px;color:var(--mut)">' + t.exporterAide + "</p>"
        : VA.cv(t.suivi, esc(t.suivis[g.status] || g.status))) +
      '<div id="rp-dlg-msg" style="margin-top:12px"></div>';
    var pied = VA.bouton(t.fermer) + (op ? VA.bouton(t.exporter, { icone: "down" }) + VA.bouton(t.enregistrer, { plein: true, icone: "check" }) : "");
    VA.dialogue(esc(titre(g, t)), corps, pied, function (dlg) {
      var b = dlg.querySelectorAll(".pied button"), zone = dlg.querySelector("#rp-dlg-msg");
      b[0].addEventListener("click", VA.fermer);
      if (!op) { return; }
      b[1].addEventListener("click", function () { exporter(outils, b[1], zone); });
      b[2].addEventListener("click", function () {
        b[2].disabled = true;
        outils.api("/api/v1/reports/" + encodeURIComponent(g.fingerprint), { methode: "PATCH",
          corps: { status: dlg.querySelector("#rp-dlg-suivi").value, note: dlg.querySelector("#rp-dlg-note").value.trim() } })
          .then(function () { VA.fermer(); st.msg = ["ok", t.enregistre]; outils.rafraichir(); }, function (e) {
            b[2].disabled = false;
            if (!(e instanceof Vigie.Muet)) { zone.innerHTML = VA.message("err", t.echec(e.message)); }
          });
      });
    });
  }

  Vigie.page({
    onglet: "alertes.html", sous: "rapports.html", titre: { fr: "Rapports d’erreur", en: "Error reports" }, intervalle: 60000,
    charger: function (api, outils) {
      VA.suivreLargeur(outils);
      return Promise.all([VA.lire(api, "/api/v1/me"), VA.lire(api, chemin()), VA.lire(api, "/api/v1/reports?since_h=720")]).then(function (r) {
        return { me: VA.enErreur(r[0]) ? null : r[0], rapports: r[1], mois: r[2] };
      });
    },
    contenu: function (lg, d) { return contenu(lg, d); },
    brancher: function (main, d, outils) {
      VA.reessayer(main, outils);
      var regle = function (id, f) {
        var el = main.querySelector("#" + id);
        if (el) { el.addEventListener("change", function () { f(el.value); st.msg = null; outils.rafraichir(); }); }
      };
      regle("rp-heures", function (v) { st.heures = Number(v) || 168; });
      regle("rp-origine", function (v) { st.origine = v; });
      regle("rp-suivi", function (v) { st.suivi = v; });
      var groupes = st.groupes;
      main.querySelectorAll("section.c12 tbody tr").forEach(function (tr, i) {
        var b = tr.querySelector("button");
        if (b && groupes[i]) { b.addEventListener("click", function () { ouvrir(groupes[i], d, outils); }); }
      });
      // Téléphone : pas de bouton dans la ligne ; un toucher sur la ligne, ou Entrée et
      // Espace au clavier (role="button", tabindex : écart voulu, signalé), ouvre le groupe.
      main.querySelectorAll("section.c12 > div[role='button']").forEach(function (div, i) {
        if (!groupes[i]) { return; }
        div.addEventListener("click", function () { ouvrir(groupes[i], d, outils); });
        div.addEventListener("keydown", function (ev) {
          if (ev.key === "Enter" || ev.key === " ") { ev.preventDefault(); ouvrir(groupes[i], d, outils); }
        });
      });
    }
  });
})();
