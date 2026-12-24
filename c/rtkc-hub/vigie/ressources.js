// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Ressources » : données du hub :
//   GET /api/v1/host/resources (capacité observée de la machine, services, budget souhaité de Ginan,
//   dernière application), POST /api/v1/host/resources (budget, double vérification et confirmation),
//   POST /api/v1/host/resources/apply et /reconcile (application au seul conteneur Ginan),
//   GET /api/v1/host (mémoire totale quand la capacité n'est pas encore observée).
// Partie ajoutée, avec ses éléments : tableau des services (état, processeur, limites observées) et
// vérification d'une application incertaine.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var T = {
    fr: {
      actif: "En marche", service: "Service", indispoCatalogue: "Catalogue indisponible", inventaire: "Total issu de l’inventaire",
      cpuService: "Processeur par service", quota: "Part du plafond CPU du service", releve: "Agent de la machine", ancien: "relevé ancien",
      plafonds: "Plafonds du back-office", catalogue: "Besoins du catalogue", moteur: "Capacité de la machine du moteur",
      estim: "Estimation", declare: "Mesure déclarée", lu: "Catalogue consulté le", unity: "millicœurs", unitm: "Mio",
      distinction: "Les moteurs peuvent fonctionner sur une autre machine. Le contrôle utilise les plafonds visibles du back-office.",
      titre: "Ressources", desc: "Ce que la machine du hub peut donner, ce que chaque service consomme, et le budget réservé à Ginan. Une valeur inconnue est écrite « inconnue », jamais 0.",
      chargement: "Chargement…", memoire: "Mémoire par service", surTotal: function (t) { return "% de " + t; }, inconnue: "inconnue", inconnu: "inconnu",
      noms: { caster: "Caster", backoffice: "Back-office", "back-office": "Back-office", db: "Base de données", postgres: "Base de données", qc: "Contrôle qualité (gnss-qc)", "gnss-qc": "Contrôle qualité (gnss-qc)",
        ppp: "PPP des bases", "gnss-ppp": "PPP des bases", ginan: "Ginan", vbs: "Service VBS", vbsd: "Service VBS", host: "Agent de la machine" },
      budget: "Budget de Ginan", souhaite: "souhaité", applique: "appliqué", coeurs: "Cœurs", memoireL: "Mémoire",
      coeursVal: function (c, n) { return n ? c + " sur " + n : String(c); }, goVal: function (g) { return g + " Go"; },
      coeursAide: "Au moins 1 cœur reste au hub et au caster.", memAide: "Au moins 2 Go restent au hub et au caster.",
      note: "L’enregistrement demande la double vérification et une confirmation. L’application au seul conteneur Ginan est un bouton à part.",
      enregistrer: "Enregistrer le budget", appliquer: "Appliquer au seul conteneur Ginan", verifier: "Vérifier le résultat sans relancer",
      coeursBad: function (n) { return "Un nombre de cœurs, de 0,1 à " + (n ? n - 1 : "…") + "."; }, memBad: "Une mémoire en Go, 0,25 Go au moins.",
      confirmerQ: "Enregistrer ce budget pour Ginan ?", confirmerTxt: "Cette étape ne recrée aucun conteneur : le budget sera appliqué à part.", enregistreOk: "Budget enregistré, pas encore appliqué.",
      appliquerQ: "Recréer seulement Ginan avec ce budget ?", appliquerTxt: "Le calcul de Ginan est interrompu ; il devra être qualifié de nouveau avant toute publication.",
      appliqueOk: "Limites appliquées à Ginan ; publication fermée jusqu’à la qualification.", incertain: "Résultat incertain : vérifiez l’état sans relancer.",
      dejaApplique: "Ce budget est déjà appliqué.", indispo: "Contrôleur de maintenance indisponible ou vérification nécessaire : aucune recréation possible.",
      perime: "Observation de la machine absente ou périmée : le budget ne peut pas être enregistré.",
      memVide: "La mémoire de chaque service apparaîtra ici au prochain relevé de la machine.", memInconnue: "Aucun service ne donne sa mémoire, ou les ressources n’ont pas pu être lues. La valeur n’est pas zéro : elle n’est pas connue.",
      services: "Services", etat: "État", proc: "CPU (% d’un cœur)", limProc: "Plafond (cœurs)", mem: "Mémoire", limMem: "Limite mémoire",
      revision: "révision", resultat: { applied: "appliqué", pending: "en cours", uncertain: "incertain", failed: "refusé" }
    },
    en: {
      actif: "Running", service: "Service", indispoCatalogue: "Catalog unavailable", inventaire: "Total from inventory",
      cpuService: "CPU per service", quota: "Share of each service CPU limit", releve: "Host agent", ancien: "stale reading",
      plafonds: "Back-office limits", catalogue: "Catalog requirements", moteur: "Engine host capacity",
      estim: "Estimate", declare: "Reported measurement", lu: "Catalog checked on", unity: "millicores", unitm: "MiB",
      distinction: "Engines may run on a different host. The check uses limits visible to the back office.",
      titre: "Resources", desc: "What the hub machine can provide, what each service uses, and the budget reserved for Ginan. An unknown value is written “unknown”, never 0.",
      chargement: "Loading…", memoire: "Memory per service", surTotal: function (t) { return "% of " + t; }, inconnue: "unknown", inconnu: "unknown",
      noms: { caster: "Caster", backoffice: "Back-office", "back-office": "Back-office", db: "Database", postgres: "Database", qc: "Quality control (gnss-qc)", "gnss-qc": "Quality control (gnss-qc)",
        ppp: "Base PPP", "gnss-ppp": "Base PPP", ginan: "Ginan", vbs: "VBS service", vbsd: "VBS service", host: "Machine agent" },
      budget: "Ginan budget", souhaite: "wanted", applique: "applied", coeurs: "Cores", memoireL: "Memory",
      coeursVal: function (c, n) { return n ? c + " of " + n : String(c); }, goVal: function (g) { return g + " GB"; },
      coeursAide: "At least 1 core stays with the hub and the caster.", memAide: "At least 2 GB stay with the hub and the caster.",
      note: "Saving requires two-step verification and a confirmation. Applying to the Ginan container only is a separate button.",
      enregistrer: "Save budget", appliquer: "Apply to the Ginan container only", verifier: "Check the result without retrying",
      coeursBad: function (n) { return "A number of cores, from 0.1 to " + (n ? n - 1 : "…") + "."; }, memBad: "A memory in GB, at least 0.25 GB.",
      confirmerQ: "Save this budget for Ginan?", confirmerTxt: "This step recreates no container: the budget is applied separately.", enregistreOk: "Budget saved, not applied yet.",
      appliquerQ: "Recreate only Ginan with this budget?", appliquerTxt: "Ginan’s computation stops; it must be qualified again before anything is published.",
      appliqueOk: "Limits applied to Ginan; publishing closed until qualification.", incertain: "Uncertain result: check the state without retrying.",
      dejaApplique: "This budget is already applied.", indispo: "Maintenance controller unavailable or check needed: no recreation possible.",
      perime: "Machine observation missing or out of date: the budget cannot be saved.",
      memVide: "Each service’s memory will appear here at the next machine report.", memInconnue: "No service gives its memory, or resources could not be read. The value is not zero: it is unknown.",
      services: "Services", etat: "State", proc: "CPU (% of one core)", limProc: "Limit (cores)", mem: "Memory", limMem: "Memory limit",
      revision: "revision", resultat: { applied: "applied", pending: "in progress", uncertain: "uncertain", failed: "refused" }
    }
  };
  var ID_C = "f175486", ID_M = "f520351";  // identifiants des champs du formulaire
  var GO = 1e9, MIO = 1048576;
  function admin(d) { return d.me && d.me.role === "admin"; }
  function nbFr(v, lg) { return S.nb(v, lg); }
  // Premier nombre écrit dans un champ (« 5 sur 8 », « 14 Go », « 14,5 »).
  function nombre(s) { var m = String(s).replace(",", ".").match(/\d+(\.\d+)?/); return m ? Number(m[0]) : NaN; }

  function horodatage(lg, valeur) {
    var date = valeur && new Date(valeur);
    return date && Number.isFinite(date.getTime()) ? date.toLocaleString(lg === "en" ? "en-GB" : "fr-FR") : T[lg].inconnue;
  }

  function provenance(lg, o) {
    var x = T[lg];
    return x.releve + " · " + horodatage(lg, o.at) + (o.fresh === false ? " · " + x.ancien : "");
  }

  function processeur(lg, o, svcs) {
    if (!svcs.length) { return ""; }
    var x = T[lg], esc = Vigie.esc;
    var lignes = svcs.map(function (s) {
      // L’agent exprime l’utilisation en % d’un cœur et le plafond en cœurs.
      var connu = Number.isFinite(s.cpu_pct) && s.cpu_pct >= 0 && Number.isFinite(s.cpu_limit) && s.cpu_limit > 0;
      var pct = connu ? s.cpu_pct / s.cpu_limit : null;
      var nom = x.noms[s.service] || s.service || s.name || x.inconnu;
      var barre = Number.isFinite(pct) ? '<span aria-hidden="true" style="height:8px;display:block;background:var(--line);border-radius:4px;overflow:hidden">' +
        '<span style="display:block;height:100%;background:var(--G);width:' + Math.min(100, pct) + '%"></span></span>' : "<span></span>";
      return '<div data-cpu-service style="display:grid;grid-template-columns:38% 1fr 78px;align-items:center;gap:12px;padding:7px 0;font-size:13px">' +
        '<span style="overflow-wrap:anywhere">' + esc(nom) + "</span>" + barre +
        '<span style="text-align:right">' + (Number.isFinite(pct) ? S.nb(pct, lg, 1) + " %" : x.inconnue) + "</span></div>";
    }).join("");
    return '<section class="p c6" data-cpu-limites>' + S.tete("puce", x.cpuService, "") +
      '<p style="color:var(--mut);font-size:13px">' + x.quota + "</p>" + lignes +
      '<p style="color:var(--mut);font-size:13px">' + esc(provenance(lg, o)) + "</p></section>";
  }

  function capacite(lg, d) {
    if (!d.me || (d.me.role !== "operator" && !admin(d))) { return ""; }
    var x = T[lg], b = d.moteurs || {};
    function chiffre(v, unite) {
      return Number.isFinite(v) && v >= 0 ? nbFr(v, lg) + " " + unite : x.inconnue;
    }
    function ligne(titre, cpu, mem) {
      return "<dt>" + titre + '</dt><dd style="margin:3px 0 12px;font-weight:600">' +
        (cpu === undefined && mem === undefined ? x.inconnue : chiffre(cpu, x.unity) + " · " + chiffre(mem, x.unitm)) + "</dd>";
    }
    var nature = b.estimated === false ? x.declare : x.estim;
    var consultation = d.moteurs ? x.lu + " " + horodatage(lg, d.luCatalogue) : x.indispoCatalogue;
    return '<section class="p c6" data-capacite-moteurs>' + S.tete("reglages", x.catalogue, "") +
      (d.lu.moteurs ? '<dl style="font-size:14px">' + ligne(nature, b.cpu_milli, b.memory_mib) +
        ligne(x.plafonds, b.cpu_limit_milli, b.memory_limit_mib) + ligne(x.moteur) + "</dl>" +
        '<p style="color:var(--mut);font-size:13px">' + x.distinction + "<br>" + Vigie.esc(consultation) + "</p>" : '<p role="status">' + x.chargement + "</p>") + "</section>";
  }

  function contenu(lg, d) {
    var x = T[lg], esc = Vigie.esc, r = d.res || {}, o = r.observation || {}, cap = o.capacity || {};
    S.debut();
    // Ressources pas encore lues (ouverture de la page) : le titre et les deux panneaux sont là, et disent
    // qu'ils chargent ; aucune valeur n'est écrite, ni 0 ni « inconnue ».
    if (!d.lu.res) {
      var att = '<p data-attente role="status" style="margin:0;font-size:14px;line-height:1.5;color:var(--mut)">' + x.chargement + "</p>";
      return S.enTete(x.titre, x.desc, "") + '<div class="g"><section class="p c7">' + S.tete("puce", x.memoire, "") + att + '</section><section class="p c5">' + S.tete("reglages", x.budget, "") + att + "</section></div>";
    }
    // Capacité absente du relevé : la mémoire totale vient de l'inventaire (/api/v1/host), lu à part.
    var enAttente = !d.lu.host, inconnue = enAttente ? "…" : x.inconnue;
    var total = cap.memory_bytes || (d.host && d.host.state && d.host.state.inventory && d.host.state.inventory.mem_total_bytes) || null;
    var ncpu = (cap.online_cpu_ids || []).length || (d.host && d.host.state && d.host.state.inventory && d.host.state.inventory.cpus) || null;
    var svcs = (o.services || []).slice();
    var pct = svcs.map(function (s) { return total && s.mem_bytes !== null && s.mem_bytes !== undefined ? s.mem_bytes / total * 100 : null; });
    var barres = svcs.map(function (s, i) {
      var nom = x.noms[s.service] || x.noms[s.name] || s.service || s.name, v = pct[i], ginan = /ginan/i.test(s.service || s.name || "");
      return '<div style="display:flex;align-items:center;gap:12px;padding:7px 0"><span style="flex:0 0 38%;font-size:13.5px;color:var(--ink2);min-width:0;overflow-wrap:anywhere">' +
        esc(nom) + '</span><span aria-hidden="true" style="flex:1;height:8px;border-radius:4px;background:var(--line)"><span class="grow" style="display:block;height:8px;border-radius:4px;width:' +
        (v === null ? 0 : Math.max(0, Math.min(100, v))) + "%;background:var(--" + (ginan ? "E" : "G") + ')"></span></span><span style="font-family:' + S.MONO + ';font-size:13px;min-width:56px;text-align:right">' +
        (v === null ? (s.mem_bytes !== null && s.mem_bytes !== undefined ? inconnue : x.inconnue) : S.nb(v, lg, 1) + " %") + "</span></div>";
    }).join("");
    // États sans donnée (systeme-etats-vides.html) : pas de relevé (vide), relevé sans mémoire (inconnu).
    var memoire = svcs.length ? '<section class="p c7">' + S.tete("puce", x.memoire, total ? x.surTotal(S.octets(total, lg)) : inconnue) + barres +
      '<p style="color:var(--mut);font-size:13px">' + esc(provenance(lg, o)) + (!cap.memory_bytes && total ? " · " + x.inventaire : "") + "</p></section>"
      : d.res && !r.observation ? S.vide(lg, "c7", "puce", x.memoire, "vide", x.memVide) : S.vide(lg, "c7", "puce", x.memoire, "inconnu", x.memInconnue);
    var p = r.policy || {}, want = p.desired || {}, ok = admin(d), app = r.application;
    var cpus = S.brouillon(ID_C, want.cpus ? x.coeursVal(nbFr(want.cpus, lg), ncpu) : ""), mem = S.brouillon(ID_M, want.memory_mib ? x.goVal(nbFr(Math.round(want.memory_mib * MIO / GO * 10) / 10, lg)) : "");
    var appliqueDeja = app && app.outcome === "applied" && app.revision === p.revision;
    var budget = '<section class="p c5">' + S.tete("reglages", x.budget, appliqueDeja ? x.applique : x.souhaite) + '<div class="fg fg2">' +
      S.champ(ID_C, x.coeurs, cpus, { aide: x.coeursAide, etat: S.modifie(ID_C, want.cpus ? x.coeursVal(nbFr(want.cpus, lg), ncpu) : ""), attrs: ok ? "" : " disabled" }) +
      S.champ(ID_M, x.memoireL, mem, { aide: x.memAide, attrs: ok ? "" : " disabled" }) + "</div>" +
      '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + x.note + "</p>" +
      (ok ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "enregistrer" }) + S.bouton(x.appliquer, { act: "appliquer" }) +
        (app && (app.outcome === "pending" || app.outcome === "uncertain") ? S.bouton(x.verifier, { act: "verifier" }) : "") + "</div>" : "") +
      (app ? S.message(app.outcome === "applied" ? "ok" : "warn", esc((x.resultat[app.outcome] || app.outcome) + " · " + x.revision + " " + app.revision)) : "") + S.annonce("budget") + "</section>";
    var tableau = "";
    if (svcs.length) {
      var entetes = [x.service, x.etat, x.proc, x.limProc, x.mem, x.limMem];
      var compact = window.matchMedia("(max-width: 760px)").matches;
      var lignes = svcs.map(function (s) {
        function valeur(v, suffixe) { return Number.isFinite(v) ? S.nb(v, lg, 3) + suffixe : x.inconnu; }
        var cellules = [esc(x.noms[s.service] || s.service || s.name || x.inconnu),
          s.state === "running" ? x.actif : esc(s.state || x.inconnu), valeur(s.cpu_pct, " %"),
          valeur(s.cpu_limit, "") + (s.cpuset ? " (" + esc(s.cpuset) + ")" : ""),
          Number.isFinite(s.mem_bytes) ? S.octets(s.mem_bytes, lg) : x.inconnue,
          Number.isFinite(s.mem_limit_bytes) ? S.octets(s.mem_limit_bytes, lg) : x.inconnue];
        if (compact) {
          return '<div data-service-compact style="padding:12px 0;border-top:1px solid var(--line);overflow-wrap:anywhere"><strong>' +
            cellules[0] + '</strong><dl style="display:grid;grid-template-columns:1fr 1fr;gap:6px;margin:10px 0 0;font-size:13px">' +
            cellules.slice(1).map(function (v, i) {
              return '<dt style="color:var(--mut)">' + entetes[i + 1] + '</dt><dd style="margin:0;text-align:right">' + v + "</dd>";
            }).join("") + "</dl></div>";
        }
        return "<tr><td>" + cellules.join("</td><td>") + "</td></tr>";
      }).join("");
      tableau = '<section class="p c12">' + S.tete("pouls", x.services, String(svcs.length)) +
        (compact ? lignes : '<div class="tbl"><table><thead><tr><th>' + entetes.join("</th><th>") +
          "</th></tr></thead><tbody>" + lignes + "</tbody></table></div>") + "</section>";
    }
    // Tableau des services (ajout) : partie ajoutée, après les panneaux de base (<!-- vigie:ajouts -->, protocole de comparaison v2).
    return S.enTete(x.titre, x.desc, "") + '<div class="g">' + memoire + budget + "</div>" + S.ajouts(processeur(lg, o, svcs) + capacite(lg, d) + tableau);
  }

  // Ouverture : la page est dessinée dès que le compte est lu (titre, panneaux « Chargement… ») ; les
  // ressources remplissent les panneaux à leur arrivée (leur route interroge le contrôleur de maintenance
  // et peut tarder). L'inventaire (/api/v1/host, lourd pour la base de données) n'est lu que si le relevé
  // ne donne pas la capacité de la machine. Une relecture (toutes les 30 s, ou après un enregistrement)
  // attend ses lectures avant de remplacer la page affichée : aucun panneau ne repasse par « Chargement… ».
  var affichee = null, derniere = null, tard = 0;
  function arrive(d, outils) {
    if (affichee !== d || tard) { return; }
    tard = setTimeout(function () { tard = 0; if (affichee === d) { outils.rendre(); } }, 0);
  }
  function charger(api, outils) {
    var d = { me: null, res: null, host: null, lu: {} }, relecture = !!affichee;
    derniere = d;
    var moi = api("/api/v1/me").then(function (me) {
      d.me = me;
      if (admin(d) || (me && me.role === "operator")) {
        // Cette lecture indépendante ne doit pas retarder la page ni son formulaire.
        api("/api/v1/engines").then(function (r) {
          d.moteurs = r && r.control && r.control.budget;
          d.luCatalogue = new Date().toISOString();
        }, function () { d.moteurs = null; }).then(function () {
          d.lu.moteurs = true;
          if (derniere === d) { arrive(d, outils); }
        });
      }
      return d;
    });
    var res = S.lire(api, "/api/v1/host/resources").then(function (r) {
      d.res = r; d.lu.res = true;
      var cap = r && r.observation && r.observation.capacity;
      if (cap && cap.memory_bytes && (cap.online_cpu_ids || []).length) { d.lu.host = true; return null; }
      arrive(d, outils);
      return S.lire(api, "/api/v1/host").then(function (h) { d.host = h; d.lu.host = true; });
    }).then(function () { arrive(d, outils); });
    if (relecture) { return Promise.all([moi, res]).then(function () { return d; }); }
    // Hub muet pendant la lecture tardive : la relecture demandée prend le chemin ordinaire de la coquille
    // (bandeau « Le hub ne répond pas », « Réessayer »).
    res.catch(function (e) {
      if (!(e instanceof Vigie.Muet)) { throw e; }
      if (derniere === d) { outils.rafraichir(); }
    });
    return moi;
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api;
    affichee = d;
    S.suivre(main, outils);
    var r = d.res || {}, p = r.policy || {}, o = r.observation || {}, cap = o.capacity || {};
    var ncpu = (cap.online_cpu_ids || []).length || null;
    var demande = null;
    S.relier(main, {
      reessayer: function () { outils.rafraichir(); },
      enregistrer: function (b) {
        var c = nombre(main.querySelector("#" + ID_C).value), g = nombre(main.querySelector("#" + ID_M).value);
        if (!o.fresh) { S.annoncer("budget", "warn", x.perime); outils.rendre(); return; }
        if (!(c >= 0.1) || (ncpu && c > ncpu - 1)) { S.annoncer("budget", "err", x.coeursBad(ncpu)); outils.rendre(); return; }
        if (!(g >= 0.25)) { S.annoncer("budget", "err", x.memBad); outils.rendre(); return; }
        S.confirmer(x.confirmerQ, x.confirmerTxt, x.enregistrer, { plein: true }, function () {
          return api("/api/v1/host/resources", { methode: "POST", corps: { expected_revision: p.revision || 0, cpus: c, memory_mib: Math.round(g * GO / MIO),
            cpuset: (p.desired && p.desired.cpuset) || [], confirmed: true } }).then(function () {
            S.oublier([ID_C, ID_M]); S.annoncer("budget", "ok", x.enregistreOk); outils.rafraichir();
          });
        }, b);
      },
      appliquer: function (b) {
        if (!r.application_available || !(p.revision > 0)) {
          var a = r.application;
          S.annoncer("budget", "warn", a && a.outcome === "applied" && a.revision === p.revision ? x.dejaApplique : x.indispo); outils.rendre(); return;
        }
        S.confirmer(x.appliquerQ, x.appliquerTxt, x.appliquer, { danger: true }, function () {
          demande = demande || crypto.randomUUID();
          return api("/api/v1/host/resources/apply", { methode: "POST", corps: { request_id: demande, expected_revision: p.revision, confirmed: true } }).then(function (q) {
            S.annoncer("budget", q && q.applied ? "ok" : "warn", q && q.applied ? x.appliqueOk : x.incertain); outils.rafraichir();
          }, function () { S.annoncer("budget", "warn", x.incertain); outils.rafraichir(); });
        }, b);
      },
      verifier: function (b) {
        var a = r.application;
        b.disabled = true;
        api("/api/v1/host/resources/reconcile", { methode: "POST", corps: { request_id: a.request_id, expected_revision: a.revision, confirmed: true } }).then(function () {
          S.annoncer("budget", "ok", x.appliqueOk); outils.rafraichir();
        }, function () { S.annoncer("budget", "warn", x.incertain); outils.rafraichir(); });
      }
    });
  }

  Vigie.page({ onglet: "serveur.html", sous: "ressources.html", titre: { fr: "Ressources", en: "Resources" }, charger: charger, intervalle: 30000,
    contenu: contenu, brancher: brancher });
})();
