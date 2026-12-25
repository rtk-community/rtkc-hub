// SPDX-License-Identifier: AGPL-3.0-or-later
/* global Systeme, Vigie */
var BudgetGinan = (function () {
  "use strict";
  var demande = null, compte = false;
  var S = Systeme;
  var T = {
    fr: {
      titre: "Ressources", desc: "Ce que la machine du hub peut donner, ce que chaque service consomme, et le budget réservé à Ginan. Une valeur inconnue est écrite « inconnue », jamais 0.",
      chargement: "Chargement…", memoire: "Mémoire par service", surTotal: function (t) { return "% de " + t; }, inconnue: "inconnue", inconnu: "inconnu",
      noms: { caster: "Caster", backoffice: "Back-office", "back-office": "Back-office", db: "Base de données", postgres: "Base de données", qc: "Contrôle qualité (gnss-qc)", "gnss-qc": "Contrôle qualité (gnss-qc)",
        ppp: "PPP des bases", "gnss-ppp": "PPP des bases", ginan: "Ginan", vbs: "Service VBS", vbsd: "Service VBS", host: "Agent de la machine" },
      sansGinan: "Ginan n’est pas installé sur ce serveur : ce budget ne sert qu’une fois Ginan installé (deploy/ginan/README.md ; en bref : ginan ajouté à COMPOSE_PROFILES dans .env, puis docker compose up -d ginan).",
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
      services: "Services", etat: "État", proc: "Processeur", limProc: "Limite processeur", mem: "Mémoire", limMem: "Limite mémoire",
      revision: "révision", resultat: { applied: "appliqué", pending: "en cours", uncertain: "incertain", failed: "refusé" }
    },
    en: {
      titre: "Resources", desc: "What the hub machine can provide, what each service uses, and the budget reserved for Ginan. An unknown value is written “unknown”, never 0.",
      chargement: "Loading…", memoire: "Memory per service", surTotal: function (t) { return "% of " + t; }, inconnue: "unknown", inconnu: "unknown",
      noms: { caster: "Caster", backoffice: "Back-office", "back-office": "Back-office", db: "Database", postgres: "Database", qc: "Quality control (gnss-qc)", "gnss-qc": "Quality control (gnss-qc)",
        ppp: "Base PPP", "gnss-ppp": "Base PPP", ginan: "Ginan", vbs: "VBS service", vbsd: "VBS service", host: "Machine agent" },
      sansGinan: "Ginan is not installed on this server: this budget is of use only once Ginan is installed (deploy/ginan/README.md; in short: ginan added to COMPOSE_PROFILES in .env, then docker compose up -d ginan).",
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
      services: "Services", etat: "State", proc: "CPU", limProc: "CPU limit", mem: "Memory", limMem: "Memory limit",
      revision: "revision", resultat: { applied: "applied", pending: "in progress", uncertain: "uncertain", failed: "refused" }
    }
  };
  var ID_C = "f175486", ID_M = "f520351";  // identifiants des champs du formulaire
  var GO = 1e9, MIO = 1048576;
  function admin(d) { return d.me && d.me.role === "admin"; }
  function nbFr(v, lg) { return S.nb(v, lg); }
  // Premier nombre écrit dans un champ (« 5 sur 8 », « 14 Go », « 14,5 »).
  function nombre(s) { var m = String(s).replace(",", ".").match(/\d+(\.\d+)?/); return m && m.index === 0 ? Number(m[0]) : NaN; }

  function contenu(lg,d) {
    var x = T[lg], esc = Vigie.esc, r = d.res || {}, o = r.observation || {}, cap = o.capacity || {};
    var svcs = Array.isArray(o.services) ? o.services : [], ncpu = (cap.online_cpu_ids || []).length || null;
    S.debut();
    var p = r.policy || {}, want = p.desired || {}, ok = admin(d) && !!r.policy && o.fresh === true, app = r.application;
    var cpus = S.brouillon(ID_C, want.cpus ? x.coeursVal(nbFr(want.cpus, lg), ncpu) : ""), mem = S.brouillon(ID_M, want.memory_mib ? x.goVal(nbFr(Math.round(want.memory_mib * MIO / GO * 10) / 10, lg)) : "");
    var appliqueDeja = app && app.outcome === "applied" && app.revision === p.revision;
    var g = svcs.find(function(s){return s.service==="ginan";});
    var total=cap.memory_bytes || r.memoireInventaire;
    var part=g && o.fresh && Number.isFinite(g.mem_bytes) && g.mem_bytes>=0 && total>0 ?
      '<p class="nt">'+x.mem+' · Ginan · '+nbFr(Math.round(100*g.mem_bytes/total),lg)+' '+x.surTotal(x.goVal(nbFr(total/GO,lg)))+'</p>' : '';
    if (!d.res) { return VC.pli("gn-budget",x.budget,"",S.message("warn",x.memInconnue)); }
    var budget = '<section class="p c5">' + S.tete("reglages", x.budget, appliqueDeja ? x.applique : x.souhaite) + part +
      (o.fresh === true && svcs.length && !svcs.some(function (s) { return s.service === "ginan"; }) ? '<p data-ress="sans-ginan" style="margin:0 0 12px;font-size:13.5px;line-height:1.5;color:var(--ink)">' + x.sansGinan + "</p>" : "") + '<div class="fg fg2">' +
      S.champ(ID_C, x.coeurs, cpus, { aide: x.coeursAide, etat: S.modifie(ID_C, want.cpus ? x.coeursVal(nbFr(want.cpus, lg), ncpu) : ""), attrs: ok ? "" : " disabled" }) +
      S.champ(ID_M, x.memoireL, mem, { aide: x.memAide, attrs: ok ? "" : " disabled" }) + "</div>" +
      '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + x.note + "</p>" +
      (ok ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "enregistrer" }) + S.bouton(x.appliquer, { act: "appliquer" }) +
        (app && (app.outcome === "pending" || app.outcome === "uncertain") ? S.bouton(x.verifier, { act: "verifier" }) : "") + "</div>" : "") +
      (app ? S.message(app.outcome === "applied" ? "ok" : "warn", esc((x.resultat[app.outcome] || app.outcome) + " · " + x.revision + " " + app.revision)) : "") + S.annonce("budget") +
      (compte ? '<a class="li" href="compte.html">' + (lg === "en" ? "Enable two-factor authentication" : "Activer la double vérification") + '</a>' : "") + "</section>";
    return VC.pli("gn-budget",lg === "en" ? "Memory and cores for Ginan" : "Mémoire et cœurs de Ginan","",budget);
  }
  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api;

    function refus(e) {
      var clair = e && e.statut >= 400 && e.statut < 500 && e.statut !== 408;
      compte = !!(clair && (e.code === "mfa_enrolment_required" || e.corps && e.corps.code === "mfa_enrolment_required"));
      if (clair) { demande = null; }
      S.annoncer("budget",clair ? "err" : "warn",clair ? VR.raison(e,lg) : x.incertain);
      outils.rafraichir();
    }
    S.suivre(main, outils);
    var r = d.res || {}, p = r.policy || {}, o = r.observation || {}, cap = o.capacity || {};
    var ncpu = (cap.online_cpu_ids || []).length || null;
    var revision = p.revision || 0;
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
            compte = false; S.oublier([ID_C, ID_M]); S.annoncer("budget", "ok", x.enregistreOk); outils.rafraichir();
          }, refus);
        }, b);
      },
      appliquer: function (b) {
        if (!r.application_available || !(p.revision > 0)) {
          var a = r.application;
          S.annoncer("budget", "warn", a && a.outcome === "applied" && a.revision === p.revision ? x.dejaApplique : x.indispo); outils.rendre(); return;
        }
        S.confirmer(x.appliquerQ, x.appliquerTxt, x.appliquer, { danger: true }, function () {
          if (!demande || demande.revision !== revision) { demande = {id:crypto.randomUUID(),revision:revision}; }
          return api("/api/v1/host/resources/apply", { methode: "POST", corps: { request_id: demande.id, expected_revision: p.revision, confirmed: true } }).then(function (q) {
            S.annoncer("budget", q && q.applied ? "ok" : "warn", q && q.applied ? x.appliqueOk : x.incertain); outils.rafraichir();
          }, refus);
        }, b);
      },
      verifier: function (b) {
        var a = r.application;
        b.disabled = true;
        api("/api/v1/host/resources/reconcile", { methode: "POST", corps: { request_id: a.request_id, expected_revision: a.revision, confirmed: true } }).then(function () {
          S.annoncer("budget", "ok", x.appliqueOk); outils.rafraichir();
        }, refus);
      }
    });
  }
  return {contenu:contenu, brancher:brancher};
})();
