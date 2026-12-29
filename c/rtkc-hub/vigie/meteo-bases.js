// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Météo et ionosphère : panneau « Bases couvertes ».
//   GET  /api/v1/meteo/bases              équipe : comptes, liste, dernière valeur DÉJÀ GARDÉE. Lecture pure :
//                                         le hub n'interroge pas Open-Meteo et n'écrit rien ;
//   POST /api/v1/meteo/accord/rappel      administrateur : un courriel par propriétaire sans accord, après une
//                                         fenêtre. Ce n'est pas un accord : personne ne peut le donner à la place
//                                         du propriétaire.
// Serveur météo inclus dans le hub (`consent_required` faux) : aucun accord n'est demandé, donc ni colonne
// « Accord », ni rappel, ni budget ; toute base locale qui a une position est couverte.
// Le panneau n'existe que si Open-Meteo est allumé et si le hub connaît la route : tout éteint, rien n'est
// demandé. Une base sans accord n'a jamais de valeur ici, même si sa case en a grâce à une voisine.
/* global Vigie, VR, Systeme */
var VigieMeteoBases = (function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc;
  var ROUTE = "/api/v1/meteo/bases", RAPPEL = "/api/v1/meteo/accord/rappel";
  // Offre gratuite d'Open-Meteo : son hôte, et le quota du jour à partir duquel seul un serveur local porterait
  // plus de cases. En dessous, ou sur une autre adresse, c'est le quota réglé ici qui limite.
  var HOTE_GRATUIT = /^https?:\/\/api\.open-meteo\.com[:\/]/i, QUOTA_OFFRE = 8000;
  var PAS = 50, PAGE = 500; // bases ajoutées à l'écran à la fois ; bases par réponse du hub, au plus
  var T = {
    fr: {
      titre: "Bases couvertes",
      couvertes: function (n, m) { return n + (n === "0" || n === "1" ? " base couverte" : " bases couvertes") + " sur " + m; },
      court: function (n, m) { return n + " sur " + m; },
      cases: function (n) { return n + (n === "0" || n === "1" ? " case" : " cases"); },
      appels: function (n) { return n + (n === "0" ? " appel" : " appels") + " par jour"; },
      aucune: "Allumé, mais aucune base n’est couverte : aucun propriétaire n’a encore donné son accord.",
      aucunePosition: "Allumé, mais aucune base n’est couverte : les bases dont le propriétaire est d’accord n’ont pas de position enregistrée.",
      aucunePositionLocal: "Aucune base n’est encore couverte : aucune n’a de position enregistrée. La météo viendra d’elle-même avec la position.",
      localX: "Aucun accord n’est demandé : aucune position n’est envoyée. La météo d’une base est lue quand l’équipe ouvre sa fiche.",
      aucuneBase: "Ce hub n’a aucune base locale à couvrir.",
      distantes: function (n) { return n + (n === "1" ? " base distante : non concernée" : " bases distantes : non concernées"); },
      distantesX: "Lues sur un autre caster : leur propriétaire n’a pas de compte ici.",
      distantesLocal: "Elles sont lues sur un autre caster.",
      sansProprio: function (n) { return n + (n === "1" ? " base n’a pas de propriétaire" : " bases n’ont pas de propriétaire") + " : personne ne peut donner l’accord."; },
      voirSans: function (n) { return n === "1" ? "Voir la base sans accord" : "Voir les " + n + " bases sans accord"; },
      voirToutes: "Voir toutes les bases",
      prevenir: function (n) { return n === "1" ? "Prévenir le propriétaire sans accord" : "Prévenir les " + n + " propriétaires sans accord"; },
      base: "Base", accord: "Accord", analyse: "Dernière analyse", age: "Âge", fiche: "Ouvrir la fiche",
      ficheDe: function (mp) { return "Ouvrir la fiche de " + mp; },
      oui: "oui", non: "non", sans: "sans propriétaire",
      etats: {
        refus: "Le propriétaire n’a pas donné son accord.",
        orpheline: "Cette base n’a pas de propriétaire : personne ne peut donner l’accord.",
        position: "La base n’a pas de position enregistrée.",
        attente: "Aucune valeur encore. La première arrive au prochain relevé.",
        attenteLocale: "Aucune valeur encore : elle est lue à l’ouverture de la fiche de la base.",
        panneLocale: "Aucune valeur encore : le serveur météo ne répond pas. Nouvel essai automatique.",
        inconnu: "Aucune valeur encore.",
        vides: { quota: "Aucune valeur encore : le quota d’appels du jour est atteint.", limite: "Aucune valeur encore : Open-Meteo demande au hub d’attendre.", panne: "Aucune valeur encore : Open-Meteo ne répond pas.",
          suspendue: "Aucune valeur encore : Open-Meteo a refusé le hub, les appels sont arrêtés.", rejet_source: "Aucune valeur encore : Open-Meteo refuse la demande (modèle, variable ou position)." },
        ancienne: function (a) { return "Dernière analyse trop ancienne (" + a + ")."; }
      },
      vide: "Aucune base sans accord.",
      montrees: function (n, m) { return n + " bases montrées sur " + m + "."; }, suite: "Afficher la suite",
      budget: function (cases, appels, quota, max) {
        return "Budget : " + cases + " × 8 relevés par jour (un toutes les 3 h) = " + appels + ". Votre quota de " + quota + " par jour porte " + max +
          " : partie entière de 0,9 × quota du jour × cadence ÷ 86 400.";
      },
      budgetX: "Dans cette version, ce relevé régulier n’existe pas encore : un appel ne part que lorsque l’équipe ouvre la fiche d’une base couverte ; c’est là le « prochain relevé » de cette base. Ouvrir ou relire cette page n’en fait partir aucun.",
      budgetOffre: function (cases, max, reste) { return cases + ", l’offre gratuite en porte " + max + ". Serveur local nécessaire pour " + (reste === "1" ? "l’autre." : "les " + reste + " autres.") + " Les cases qui ont le plus de bases passent d’abord."; },
      budgetTrop: function (n) { return "Le quota du jour ne suffit pas : " + n + (n === "1" ? " case ne serait pas relevée." : " cases ne seraient pas relevées.") + " Les cases qui ont le plus de bases passent d’abord."; },
      bloque: {
        notify_off: "« Prévenir le propriétaire » est désactivé sur ce hub : aucun courriel ne part.",
        mail: "Le courriel du hub n’est pas réglé (SMTP_URL, SMTP_FROM) : aucun courriel ne peut partir.",
        retention: "Le journal des actions est gardé moins de 7 jours : la limite d’un rappel tous les 7 jours ne pourrait pas être tenue, le rappel est donc coupé.",
        sending: "Envoi des rappels en cours…",
        nobody: "Aucun des propriétaires sans accord n’a de compte actif avec une adresse de courriel.",
        recent: function (a) { return "Les propriétaires sans accord ont été prévenus il y a moins de 7 jours. Prochain rappel possible dans " + a + "."; }
      },
      reglage: "Activer dans Système › Données",
      sansAdresse: function (n) { return n === "1" ? "Un propriétaire sans accord n’a pas de compte actif avec une adresse de courriel : il n’est pas prévenu." : n + " propriétaires sans accord n’ont pas de compte actif avec une adresse de courriel : ils ne sont pas prévenus."; },
      dernier: function (q, n, e) { return "Dernier envoi, " + q + " : " + n + (n === "0" || n === "1" ? " propriétaire prévenu" : " propriétaires prévenus") + (e === "0" ? "." : ", " + e + (e === "1" ? " courriel non parti." : " courriels non partis.")); },
      question: function (n) { return n === "1" ? "Prévenir le propriétaire sans accord ?" : "Prévenir les " + n + " propriétaires sans accord ?"; },
      questionX: ["Chacun reçoit un seul courriel, quel que soit le nombre de ses bases.", "Ce n’est pas un accord : le courriel mène à la page Bases, où le propriétaire choisit lui-même.",
        "Un propriétaire reçoit au plus un rappel tous les 7 jours. L’envoi est noté au journal, sans adresse."],
      envoyer: "Envoyer", lance: "Envoi des rappels lancé.",
      seulAdmin: "Seul un administrateur peut prévenir les propriétaires."
    },
    en: {
      titre: "Covered bases",
      couvertes: function (n, m) { return n + (n === "1" ? " base" : " bases") + " covered out of " + m; },
      court: function (n, m) { return n + " out of " + m; },
      cases: function (n) { return n + (n === "1" ? " cell" : " cells"); },
      appels: function (n) { return n + " calls a day"; },
      aucune: "On, but no base is covered: no owner has given consent yet.",
      aucunePosition: "On, but no base is covered: the bases whose owner agrees have no recorded position.",
      aucunePositionLocal: "No base is covered yet: none has a recorded position. The weather will come by itself with the position.",
      localX: "No consent is asked: no position is sent. The weather of a base is read when the team opens its page.",
      aucuneBase: "This hub has no local base to cover.",
      distantes: function (n) { return n + (n === "1" ? " remote base: not concerned" : " remote bases: not concerned"); },
      distantesX: "Read from another caster: their owner has no account here.",
      distantesLocal: "They are read from another caster.",
      sansProprio: function (n) { return n + (n === "1" ? " base has no owner" : " bases have no owner") + ": nobody can give consent."; },
      voirSans: function (n) { return n === "1" ? "Show the base without consent" : "Show the " + n + " bases without consent"; },
      voirToutes: "Show all bases",
      prevenir: function (n) { return n === "1" ? "Notify the owner without consent" : "Notify the " + n + " owners without consent"; },
      base: "Base", accord: "Consent", analyse: "Latest analysis", age: "Age", fiche: "Open the page",
      ficheDe: function (mp) { return "Open the page of " + mp; },
      oui: "yes", non: "no", sans: "no owner",
      etats: {
        refus: "The owner has not given consent.",
        orpheline: "This base has no owner: nobody can give consent.",
        position: "The base has no recorded position.",
        attente: "No value yet. The first one arrives at the next reading.",
        attenteLocale: "No value yet: it is read when the base’s page is opened.",
        panneLocale: "No value yet: the weather server does not answer. It will be tried again automatically.",
        inconnu: "No value yet.",
        vides: { quota: "No value yet: the day’s call quota is reached.", limite: "No value yet: Open-Meteo asks the hub to wait.", panne: "No value yet: Open-Meteo is not answering.",
          suspendue: "No value yet: Open-Meteo refused the hub, calls are stopped.", rejet_source: "No value yet: Open-Meteo refuses the request (model, variable or position)." },
        ancienne: function (a) { return "Latest analysis too old (" + a + ")."; }
      },
      vide: "No base without consent.",
      montrees: function (n, m) { return n + " bases shown out of " + m + "."; }, suite: "Show more",
      budget: function (cases, appels, quota, max) {
        return "Budget: " + cases + " × 8 readings a day (one every 3 h) = " + appels + ". Your quota of " + quota + " a day carries " + max +
          ": whole part of 0.9 × daily quota × pace ÷ 86,400.";
      },
      budgetX: "In this version, that regular reading does not exist yet: a call only goes out when the team opens the page of a covered base; that is the “next reading” of this base. Opening or reloading this page sends none.",
      budgetOffre: function (cases, max, reste) { return cases + ", the free offer carries " + max + ". A local server is needed for the other " + (reste === "1" ? "one." : reste + ".") + " Cells with the most bases go first."; },
      budgetTrop: function (n) { return "The daily quota is not enough: " + n + (n === "1" ? " cell would not be read." : " cells would not be read.") + " Cells with the most bases go first."; },
      bloque: {
        notify_off: "“Notify the owner” is turned off on this hub: no email goes out.",
        mail: "The hub’s email is not set (SMTP_URL, SMTP_FROM): no email can go out.",
        retention: "The action log is kept for less than 7 days: the limit of one reminder every 7 days could not be held, so reminders are off.",
        sending: "Sending the reminders…",
        nobody: "None of the owners without consent has an active account with an email address.",
        recent: function (a) { return "The owners without consent were notified less than 7 days ago. Next reminder possible in " + a + "."; }
      },
      reglage: "Turn on in System › Data",
      sansAdresse: function (n) { return n === "1" ? "One owner without consent has no active account with an email address: they are not notified." : n + " owners without consent have no active account with an email address: they are not notified."; },
      dernier: function (q, n, e) { return "Last sending, " + q + ": " + n + (n === "1" ? " owner" : " owners") + " notified" + (e === "0" ? "." : ", " + e + (e === "1" ? " email not sent." : " emails not sent.")); },
      question: function (n) { return n === "1" ? "Notify the owner without consent?" : "Notify the " + n + " owners without consent?"; },
      questionX: ["Each one receives a single email, whatever the number of their bases.", "This is not consent: the email leads to the Bases page, where the owner decides.",
        "An owner receives at most one reminder every 7 days. The sending is written to the log, without any address."],
      envoyer: "Send", lance: "Sending of the reminders started.",
      seulAdmin: "Only an administrator can notify the owners."
    }
  };

  // Choix de la personne, gardés d'une relecture à l'autre : filtre, et nombre de bases à montrer.
  var filtre = false, voulues = PAS, minuterie = null;

  function nf(n, lg, dec) { return VR.nombre(Number(n) || 0, lg, dec || 0); }
  function allume(d) { return !!(d.src && d.src.enabled && Array.isArray(d.src.active_modules) && d.src.active_modules[0] === "open-meteo"); }
  function module(liste) { return Array.isArray(liste) ? liste.filter(function (m) { return m && m.id === "open-meteo"; })[0] || {} : {}; }
  // État de la source, lu avec son réglage (d.srcEtat) ; nul si le hub ne l'a pas rendu.
  function etatSource(d) { return (d.srcEtat && module(d.srcEtat.modules).state) || null; }
  function offreGratuite(d) { var r = module(d.src.modules).settings || {}; return HOTE_GRATUIT.test(r.url || "") && d.bases.daily_quota >= QUOTA_OFFRE; }
  function requis(d) { return d.bases.consent_required !== false; }
  function sansAccord(d) { return !requis(d) ? 0 : Math.max(0, d.bases.counts.local - d.bases.counts.consent); }

  // Autant de pages qu'il en faut pour les bases à montrer (une seule, sauf au-delà de 500).
  function lireListe(api, apres, deja) {
    var q = "?limit=" + Math.min(PAGE, voulues - deja.length) + (filtre ? "&without_consent=true" : "") + (apres ? "&after=" + encodeURIComponent(apres) : "");
    return VR.lire(api, ROUTE + q).then(function (r) {
      if (!r || !r.counts || !Array.isArray(r.bases)) { return null; }
      var liste = deja.concat(r.bases);
      if (r.next && r.bases.length && liste.length < voulues) { return lireListe(api, r.next, liste).then(function (s) { return s || r; }); }
      r.bases = liste;
      return r;
    });
  }

  // Ce qui se passe pour une base, en une phrase (les mêmes que dans sa fiche, base.js) ; nul si elle a une valeur.
  // « La première arrive au prochain relevé » : seulement si la source peut encore être lue.
  function phrase(lg, b, M, etat, accordRequis) {
    var e = T[lg].etats;
    if (accordRequis && !b.consent) { return b.has_owner ? e.refus : e.orpheline; }
    if (b.latest) { return null; }
    if (!b.has_position) { return e.position; }
    if (typeof b.stale_age_s === "number") { return e.ancienne(M.duree(b.stale_age_s, lg)); }
    if (!accordRequis) { return etat === "panne" ? e.panneLocale : etat === "ok" || etat === "en_attente" || etat === "perimee" ? e.attenteLocale : e.inconnu; }
    return etat === "ok" || etat === "en_attente" ? e.attente : e.vides[etat] || e.inconnu;
  }
  function valeur(lg, v) {
    var r = [];
    if (typeof v.p_hpa === "number") { r.push(nf(v.p_hpa, lg, 1) + " hPa"); }
    if (typeof v.t_c === "number") { r.push(nf(v.t_c, lg, 1) + " °C"); }
    if (typeof v.rh_pct === "number") { r.push(nf(v.rh_pct, lg) + " %"); }
    return r.join(" · ") || "—";
  }
  function fiche(lg, b, texte) {
    return '<a href="base.html#' + encodeURIComponent(b.mountpoint) + '" aria-label="' + esc(T[lg].ficheDe(b.mountpoint)) + '" style="display:inline-flex;align-items:center;min-height:44px;color:var(--ink);font-weight:600;text-decoration:underline">' + texte + "</a>";
  }

  function liste(lg, d, M) {
    var x = T[lg], bs = d.bases.bases, tel = VR.tel(), etat = etatSource(d), avecAccord = requis(d);
    if (!bs.length) { return filtre ? '<p data-mt-vide style="margin:14px 0 0;font-size:14px">' + esc(x.vide) + "</p>" : ""; }
    var accord = function (b) { return esc(b.consent ? x.oui : b.has_owner ? x.non : x.sans); };
    var ligne = function (b) {
      var p = phrase(lg, b, M, etat, avecAccord), v = b.latest, attrs = ' data-mt-base="' + esc(b.mountpoint) + '" data-accord="' + (!avecAccord ? "inutile" : b.consent ? "oui" : b.has_owner ? "non" : "sans") + '"';
      if (tel) {
        return "<div" + attrs + ' style="padding:10px 0;border-top:1px solid var(--line)"><div style="display:flex;justify-content:space-between;gap:10px;align-items:center;flex-wrap:wrap">' +
          '<span style="font-weight:600;overflow-wrap:anywhere;min-width:0">' + esc(b.mountpoint) + "</span>" + fiche(lg, b, esc(x.fiche)) + "</div>" +
          '<div style="font-size:13px;line-height:1.5;color:var(--ink2)">' + (avecAccord ? esc(x.accord) + esc(M.x.deuxPoints) + accord(b) + "<br>" : "") +
          (p ? esc(p) : esc(valeur(lg, v)) + "<br>" + esc(Vigie.heureUtc(v.t_valid)) + " · " + esc(M.duree(Math.max(0, v.age_s), lg))) + "</div></div>";
      }
      return "<tr" + attrs + '><td style="font-weight:600;color:var(--ink)">' + esc(b.mountpoint) + "</td>" + (avecAccord ? "<td>" + accord(b) + "</td>" : "") +
        (p ? '<td colspan="2" style="white-space:normal">' + esc(p) + "</td>"
          : "<td>" + esc(valeur(lg, v)) + '<br><span style="font-size:12.5px;color:var(--mut)">' + esc(Vigie.heureUtc(v.t_valid)) + "</span></td><td>" + esc(M.duree(Math.max(0, v.age_s), lg)) + "</td>") +
        "<td>" + fiche(lg, b, esc(x.fiche)) + "</td></tr>";
    };
    var h = tel ? '<div data-mt-liste-bases style="margin-top:14px">' + bs.map(ligne).join("") + "</div>"
      : '<div class="tbl" data-mt-liste-bases style="margin-top:14px"><table><thead><tr>' + (avecAccord ? [x.base, x.accord, x.analyse, x.age, ""] : [x.base, x.analyse, x.age, ""]).map(function (t) { return "<th>" + esc(t) + "</th>"; }).join("") +
        "</tr></thead><tbody>" + bs.map(ligne).join("") + "</tbody></table></div>";
    if (bs.length < d.bases.total) {
      h += '<div data-mt-suite style="display:flex;gap:12px;align-items:center;flex-wrap:wrap;margin-top:12px;font-size:13px;color:var(--mut)"><span>' +
        esc(x.montrees(nf(bs.length, lg), nf(d.bases.total, lg))) + "</span>" + S.bouton(esc(x.suite), { act: "basesSuite" }) + "</div>";
    }
    // Mention d'origine : là où au moins une valeur est montrée, nulle part ailleurs.
    return h + (bs.some(function (b) { return !!b.latest; }) ? Vigie.attributionMeteo(lg, null, d.bases.grid_deg, d.bases.attribution) : "");
  }

  function rappel(lg, d, M) {
    var x = T[lg], r = d.bases.reminder;
    if (!requis(d) || !r || !r.owners) { return M.annonce("bases-rappel"); }
    var b = r.blocked, h = "";
    if (b) {
      var t = x.bloque[b];
      if (t) {
        h += '<div data-mt-rappel="' + esc(b) + '">' + S.message("warn", esc(typeof t === "function" ? t(M.duree(r.next_in_s, lg)) : t)) +
          (b === "notify_off" && M.admin ? '<p style="margin:8px 0 0"><a href="systeme-donnees.html" style="display:inline-flex;align-items:center;min-height:44px;color:var(--ink);text-decoration:underline">' + esc(x.reglage) + "</a></p>" : "") + "</div>";
      }
    } else if (M.admin) {
      h += '<div data-mt-rappel="possible">' + S.rangee(S.bouton(esc(x.prevenir(nf(r.due, lg))), { act: "basesPrevenir" })) + "</div>";
    } else { h += '<div data-mt-rappel="admin">' + M.note(esc(x.seulAdmin)) + "</div>"; }
    if (r.reachable > 0 && r.owners > r.reachable) { h += M.note(esc(x.sansAdresse(nf(r.owners - r.reachable, lg)))); }
    if (r.last) { h += '<div data-mt-dernier-rappel>' + M.note(esc(x.dernier(Vigie.heureUtc(r.last.at), nf(r.last.sent, lg), nf(r.last.failed, lg)))) + "</div>"; }
    return h + M.annonce("bases-rappel");
  }

  // Bouton « Voir les N bases sans accord », ou son retour.
  function boutonFiltre(lg, d) {
    var x = T[lg], n = sansAccord(d);
    if (filtre) { return S.bouton(esc(x.voirToutes), { act: "basesToutes" }); }
    return n ? S.bouton(esc(x.voirSans(nf(n, lg))), { act: "basesSans" }) : "";
  }

  // Aucune base couverte : pourquoi, en une phrase.
  function vide(x, d) { return !requis(d) ? x.aucunePositionLocal : d.bases.counts.consent ? x.aucunePosition : x.aucune; }

  function corps(lg, d, M) {
    var x = T[lg], c = d.bases.counts, max = d.bases.cells_max, h = "";
    var avecAccord = requis(d);
    h += '<p data-mt-compte style="margin:0;font-size:16px;font-weight:600">' + esc(x.couvertes(nf(c.covered, lg), nf(c.local, lg)) +
      (avecAccord ? " · " + x.cases(nf(c.cells, lg)) + " · " + x.appels(nf(d.bases.calls_per_day_needed, lg)) : "")) + "</p>";
    if (!c.local) { h += S.message(avecAccord ? "warn" : "mut", esc(x.aucuneBase)); }
    else if (!c.covered) { h += '<div data-mt-aucune>' + S.message("warn", esc(vide(x, d))) + "</div>"; }
    if (!avecAccord) { h += '<div data-mt-local>' + M.note(esc(x.localX)) + "</div>"; }
    if (avecAccord && c.no_owner) { h += '<div data-mt-sans-proprio>' + M.note(esc(x.sansProprio(nf(c.no_owner, lg)))) + "</div>"; }
    if (c.remote) { h += '<div data-mt-distantes>' + M.note("<b>" + esc(x.distantes(nf(c.remote, lg))) + "</b>. " + esc(requis(d) ? x.distantesX : x.distantesLocal)) + "</div>"; }
    h += rappel(lg, d, M);
    var f = boutonFiltre(lg, d);
    if (f) { h += '<div data-mt-filtre="' + (filtre ? "sans" : "toutes") + '">' + S.rangee(f) + "</div>"; }
    h += liste(lg, d, M);
    if (avecAccord && typeof max === "number") {
      if (c.cells > max) { h += '<div data-mt-budget-trop>' + S.message("warn", esc(offreGratuite(d) ? x.budgetOffre(x.cases(nf(c.cells, lg)), nf(max, lg), nf(c.cells - max, lg)) : x.budgetTrop(nf(c.cells - max, lg)))) + "</div>"; }
      h += '<div data-mt-budget>' + M.note(esc(x.budget(x.cases(nf(c.cells, lg)), x.appels(nf(d.bases.calls_per_day_needed, lg)), nf(d.bases.daily_quota, lg), x.cases(nf(max, lg))))) + M.note(esc(x.budgetX)) + "</div>";
    }
    return h;
  }

  function voir(ctx, sans) {
    filtre = sans;
    voulues = PAS;
    ctx.ouvrir("bases");
    ctx.viser("bases");
    ctx.relire();
  }

  return {
    id: "bases", icone: "base", classe: "c12",
    titre: function (lg) { return T[lg].titre; },
    // Lu après le réglage d'Open-Meteo (d.src) : éteint, rien n'est demandé au hub.
    lire: function (api, d) {
      d.bases = null;
      if (!allume(d)) { filtre = false; voulues = PAS; return Promise.resolve(); }
      if (d.src.local === true) { filtre = false; } // plus d'accord à chercher
      return lireListe(api, "", []).then(function (r) { d.bases = r; });
    },
    disponible: function (d) { return !!d.bases; },
    parties: function () { return []; }, // une vue d'ensemble : rien à allumer ici
    resume: function (lg, d) { return T[lg].court(nf(d.bases.counts.covered, lg), nf(d.bases.counts.local, lg)); },
    champs: function () { return []; },
    bascules: function () { return []; },
    corps: corps,
    ecritures: function () { return []; },
    // Bandeau de la page : le compteur, et le geste suivant.
    compteur: function (lg, d) { return T[lg].couvertes(nf(d.bases.counts.covered, lg), nf(d.bases.counts.local, lg)); },
    suivant: function (lg, d) {
      var c = d.bases.counts, x = T[lg];
      return (c.local && !c.covered ? '<p data-mt-bandeau-aucune style="margin:12px 0 0;font-size:15px;line-height:1.55;max-width:80ch">' + esc(vide(x, d)) + "</p>" : "") +
        (sansAccord(d) && !filtre ? S.rangee(S.bouton(esc(x.voirSans(nf(sansAccord(d), lg))), { act: "basesSans" })) : "");
    },
    // Gestes de lecture : pour toute l'équipe.
    gestes: function (lg, d, ctx) {
      if (minuterie) { clearTimeout(minuterie); minuterie = null; }
      // Envoi en cours : la page se relit d'elle-même jusqu'au résultat.
      if (d.bases.reminder && d.bases.reminder.sending) { minuterie = setTimeout(function () { minuterie = null; ctx.relire(); }, 2000); }
      return {
        basesSans: function () { voir(ctx, true); },
        basesToutes: function () { voir(ctx, false); },
        basesSuite: function () { voulues = d.bases.bases.length + PAS; ctx.relire(); }
      };
    },
    actions: function (lg, d, ctx) {
      var x = T[lg];
      return {
        basesPrevenir: function (b) {
          var n = nf(d.bases.reminder.due, lg);
          S.confirmer(esc(x.question(n)), x.questionX.map(esc).join("</p><p>"), esc(x.envoyer), { plein: true }, function () {
            return ctx.ecrire("bases-rappel", RAPPEL, "POST", undefined, [], x.lance).then(function () { return true; });
          }, b);
        }
      };
    }
  };
})();
