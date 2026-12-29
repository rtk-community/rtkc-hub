// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2024-2026 RTK Community
//
// Interface Vigie du hub C : « servie par NEAR », base par base (docs/hub-c/near-bases.md, propre au hub C).
// Partagé par la fiche d'une base (base.js) et la liste (bases.js) : place d'une base dans NEAR, pastille,
// aperçu avant d'enregistrer (POST /api/v1/near/preview : des nombres seulement) et avis « Annuler » de 30 s.
/* global Vigie, VB */
/* exported VNear */
var VNear = (function () {
  "use strict";
  var esc = VB.esc, UNDO_MS = 30000, SUIVI_MS = 15000;
  var IC = {
    near: '<path d="M12 21s-6.500-6-6.500-11a6.500 6.500 0 0 1 13 0c0 5-6.500 11-6.500 11z"/><circle cx="12" cy="10" r="2.400"/>',
    vbs: '<circle cx="12" cy="12" r="2.600"/><circle cx="5" cy="5" r="1.800"/><circle cx="19" cy="5" r="1.800"/><circle cx="5" cy="19" r="1.800"/><circle cx="19" cy="19" r="1.800"/><path d="m6.300 6.300 3.800 3.800M17.700 6.300l-3.800 3.800M6.300 17.700l3.800-3.800M17.700 17.700l-3.800-3.800"/>',
    ssr: '<circle cx="12" cy="12" r="3.400"/><path d="M12 3.500v2.500M12 18v2.500M3.500 12H6M18 12h2.500M6 6l1.700 1.700M16.300 16.300 18 18M6 18l1.700-1.700M16.300 7.700 18 6"/>',
    lock: '<rect x="5" y="11" width="14" height="9.500" rx="2"/><path d="M8 11V8a4 4 0 0 1 8 0v3"/>',
    warn: VB.I.warn, power: VB.I.power, eye: VB.I.eye, arret: '<circle cx="12" cy="12" r="8.500"/><path d="m6 6 12 12"/>'
  };
  function svg(trace, taille) {
    return '<svg aria-hidden="true" width="' + taille + '" height="' + taille + '" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" style="flex:none">' + trace + "</svg>";
  }
  function s(n) { return n > 1 ? "s" : ""; }
  var T = {
    fr: {
      places: { oui: "par NEAR", retiree: "retirée de NEAR", deplacee: "antenne déplacée", reservee: "réservée", attente: "position à contrôler" },
      titre: "Si vous enregistrez", calcul: "Calcul de l’aperçu…",
      change: function (n) { return n > 1 ? "rovers changeront de base" : "rover changera de base"; }, km: "la plus longue distance ensuite",
      loin: function (n, k) { return n > 1 ? "rovers à plus de " + k + " km de leur base" : "rover à plus de " + k + " km de sa base"; },
      gardent: function (n) { return n > 1 ? "rovers gardent leur base" : "rover garde sa base"; },
      inconnus: function (n) { return "rover" + s(n) + " : effet inconnu"; }, sans: function (n) { return "rover" + s(n) + " sans autre base"; },
      saut: "Un rover au travail peut perdre son fixe un instant, et sa position peut sauter.",
      causes: { caster: "le caster ne répond pas.", stale: "le dernier relevé du caster est trop vieux.", near_absent: "NEAR est éteint dans le caster.", table: "la table des bases n’a pas pu être lue.", pending: "le caster n’a pas encore repris le dernier changement. Réessayez dans quelques secondes." },
      inconnu: "Effet inconnu : ", echec: "Aperçu indisponible, effet inconnu. ", reessayer: "Réessayer l’aperçu",
      infidele: "Le calcul ne retrouve pas la base servie en ce moment à tous les rovers : lisez ces nombres avec prudence.", tronque: "Relevé du caster incomplet : les nombres sont partiels.",
      vide: "NEAR n’aura plus aucune base connectée à donner. Les rovers sur NEAR ne recevront plus de corrections tant qu’une base n’y revient pas.",
      compris: "J’ai compris : retirer quand même", annuler: "Annuler", annulerFait: "Annuler ce changement",
      attente: "Enregistré, pas encore appliqué : le caster n’a pas repris sa table. Le hub réessaie chaque minute.",
      repris: "Appliqué depuis : le caster a repris sa table.",
      annule: "Changement annulé."
    },
    en: {
      places: { oui: "by NEAR", retiree: "removed from NEAR", deplacee: "antenna moved", reservee: "reserved", attente: "position to check" },
      titre: "If you save", calcul: "Computing the preview…",
      change: function (n) { return "rover" + s(n) + " will change base"; }, km: "longest distance afterwards",
      loin: function (n, k) { return n > 1 ? "rovers more than " + k + " km from their base" : "rover more than " + k + " km from its base"; },
      gardent: function (n) { return n > 1 ? "rovers keep their base" : "rover keeps its base"; },
      inconnus: function (n) { return "rover" + s(n) + ": effect unknown"; }, sans: function (n) { return "rover" + s(n) + " without another base"; },
      saut: "A working rover may lose its fix for a moment, and its position may jump.",
      causes: { caster: "the caster does not answer.", stale: "the latest caster reading is too old.", near_absent: "NEAR is off in the caster.", table: "the base table could not be read.", pending: "the caster has not taken the latest change yet. Retry in a few seconds." },
      inconnu: "Effect unknown: ", echec: "Preview unavailable, effect unknown. ", reessayer: "Retry the preview",
      infidele: "The computation does not find the base every rover gets right now: read these numbers with care.", tronque: "Incomplete caster reading: the numbers are partial.",
      vide: "NEAR will have no connected base left to give. Rovers on NEAR will get no corrections until a base comes back to it.",
      compris: "I understand: remove anyway", annuler: "Cancel", annulerFait: "Undo this change",
      attente: "Saved, not applied yet: the caster has not taken its table. The hub retries every minute.",
      repris: "Applied since: the caster has taken its table.",
      annule: "Change undone."
    }
  };
  function lg() { return document.documentElement.lang === "en" ? "en" : "fr"; }

  // Retirée par l'équipe, ou en attente d'un contrôle de sa position (le hub donne alors « pending »).
  function hors(n) { return n.pending ? "attente" : "retiree"; }
  // Place d'une base dans NEAR. « near » (réponse du hub) manque quand rien n'écarte la base.
  function place(b) {
    var n = b.near || {};
    if (b.origin !== "local") { return "relayee"; }
    if (b.state === "archived") { return "archivee"; }
    if (b.state === "quarantine") { return "quarantaine"; }
    return n.reserved ? "reservee" : n.excluded ? hors(n) : n.moved_at ? "deplacee" : "oui";
  }
  // Tout ce qui écarte une base (la place n'en montre qu'une raison) : pour les filtres et la fiche.
  function places(b) {
    var p = place(b), n = b.near || {}, o = [p];
    if (p === "reservee" || p === "retiree" || p === "attente") {
      if (n.excluded && p === "reservee") { o.push(hors(n)); }
      if (n.moved_at) { o.push("deplacee"); }
    }
    return o;
  }
  var PASTILLE = { oui: ["near", ""], retiree: ["arret", " mut"], deplacee: ["warn", " dep"], reservee: ["lock", " mut"], attente: ["eye", " mut"] };
  // Pastille de la liste ; tiret pour une base que NEAR ne donne jamais (relayée) ou coupée pour tous.
  function pastille(p, l) {
    var x = PASTILLE[p];
    return x ? '<span class="nr-et' + x[1] + '">' + svg(IC[x[0]], 16) + T[l].places[p] + "</span>" : "—";
  }
  // Ligne d'un réglage à interrupteur. o : { id, on, gris, icone, cl, nom, aide (HTML), suite (HTML) }.
  function ligne(o, l) {
    return '<div class="nr-rg"><span class="nr-ic ' + (o.cl || "") + '">' + svg(o.icone, 20) + "</span><span><b>" + o.nom + '</b><small id="' + o.id + '-x">' + o.aide + '</small></span><label class="nr-sw" for="' + o.id + '"><b aria-hidden="true">' +
      (o.on ? l === "en" ? "Yes" : "Oui" : l === "en" ? "No" : "Non") + '</b><input type="checkbox" role="switch" class="interrupteur" id="' + o.id + '"' + (o.on ? " checked" : "") + (o.gris ? " disabled" : "") +
      ' aria-label="' + o.nom + '" aria-describedby="' + o.id + '-x"></label>' + (o.suite ? '<div class="nr-sui">' + o.suite + "</div>" : "") + "</div>";
  }

  // Changement en préparation : { mps, exclure, motif, compris, enCours, erreur, ap }. ap : undefined (calcul en
  // cours), { echec } ou la réponse du hub. seule : effet d'un PATCH sur une base, qui lève aussi un retrait d'office.
  function preparer(mps, exclure, api, rendre, seule) {
    var p = { mps: mps, exclure: exclure, motif: "", compris: false, enCours: false, erreur: "", ap: undefined };
    p.lire = function () {
      p.ap = undefined;
      api("/api/v1/near/preview", { methode: "POST", corps: seule ? { mountpoints: mps, near_excluded: exclure, single: true } : { mountpoints: mps, near_excluded: exclure } }).then(function (r) { p.ap = r || { echec: "" }; }, function (e) { p.ap = { echec: VB.refus(e, lg()) }; })
        .then(rendre);
    };
    p.lire();
    return p;
  }
  // NEAR n'aurait plus aucune base : la case « J'ai compris » est exigée.
  function dernier(p) { return p.exclure && !!p.ap && p.ap.state === "ok" && p.ap.candidates_after === 0 && p.ap.candidates_before > 0; }
  function faits(ap, l) {
    var t = T[l], r = ap.rovers, nb = function (n) { return VB.nb(n, 0, l); }, o = [], reste = r.total - r.unknown - r.without_base;
    // « 0 rover changera » serait faux si l'effet est inconnu pour certains : on ne compte que ceux qu'on sait.
    if (r.change > 0 || !r.unknown) { o.push([nb(r.change), t.change(r.change), ""]); } else if (reste > 0) { o.push([nb(reste), t.gardent(reste), ""]); }
    if (typeof r.longest_km === "number") { o.push([VB.nb(r.longest_km, r.longest_km < 10 ? 1 : 0, l) + " km", t.km, ""]); }
    if (r.without_base > 0) { o.push([nb(r.without_base), t.sans(r.without_base), "mal"]); }
    if (r.beyond_alert > 0) { o.push([nb(r.beyond_alert), t.loin(r.beyond_alert, nb(ap.alert_km)), "mal"]); }
    if (r.unknown > 0) { o.push([nb(r.unknown), t.inconnus(r.unknown), "inc"]); }
    return '<ul class="nr-faits">' + o.map(function (x) { return '<li class="' + x[2] + '"><b>' + x[0] + "</b> <span>" + x[1] + "</span></li>"; }).join("") + "</ul>";
  }
  // Panneau d'aperçu. o : { titre, texte (après le risque), notes, bouton, fermer(), enregistrer() } ; les
  // boutons suivent le registre de VB (VB.on), donc l'ordre de la page.
  function panneau(p, o, l) {
    var t = T[l], ap = p.ap, note = function (x) { return '<p class="nr-nt">' + x + "</p>"; }, h;
    if (!ap) { h = note(t.calcul); }
    else if (ap.state === "ok") {
      h = faits(ap, l) + (ap.faithful === false ? note(t.infidele) : "") + (ap.truncated ? note(t.tronque) : "");
    } else {
      h = VB.msg("warn", ap.state === "unknown" ? t.inconnu + (t.causes[ap.cause] || "?") : esc(t.echec + (ap.echec || ""))) +
        '<div style="margin-top:10px">' + VB.on(function () { p.lire(); o.rendre(); }) + VB.btn(t.reessayer, "refresh") + "</div>";
    }
    h += note(t.saut + " " + o.texte) + (o.notes && ap && !("echec" in ap) ? o.notes(ap).map(note).join("") : "");
    if (dernier(p)) {
      h += '<div style="margin-top:14px">' + VB.msg("err", t.vide) + '<label class="nr-ok" for="nr-compris"><input type="checkbox" id="nr-compris"' + (p.compris ? " checked" : "") + ">" + t.compris + "</label></div>";
    }
    if (p.erreur) { h += '<div style="margin-top:14px">' + VB.msg("err", esc(p.erreur)) + "</div>"; }
    return '<div class="nr-ap" role="group" aria-labelledby="nr-ap-t"><h3 id="nr-ap-t">' + svg(IC.eye, 20) + o.titre + '</h3><div aria-live="polite">' + h + '</div><div class="nr-act">' +
      VB.on(o.fermer) + VB.btn(t.annuler, "", false, ' id="nr-annuler"') +
      VB.on(o.enregistrer) + VB.btn(o.bouton, "", true, ' id="nr-ok"' + (!ap || p.enCours || (dernier(p) && !p.compris) ? " disabled" : "")) + "</div></div>";
  }
  // Champs du panneau : case « J'ai compris », motif, Échap.
  function brancher(main, p, o) {
    var c = main.querySelector("#nr-compris"), m = main.querySelector("#nr-motif");
    if (c) { c.onchange = function () { p.compris = c.checked; o.rendre(); }; }
    if (m) { m.oninput = function () { p.motif = m.value; }; }
    main.querySelectorAll(".nr-ap,#nr-motif").forEach(function (x) { x.onkeydown = function (ev) { if (ev.key === "Escape") { ev.preventDefault(); o.fermer(); } }; });
  }

  // Avis après un enregistrement : « Annuler » pendant 30 s. « Pas encore appliqué » reste tant que le caster n'a pas
  // repris sa table (GET /api/v1/near/state, toutes les 15 s), puis l'avis le dit et s'en va. o : { api, rendre,
  // retour } ; retour : champ qui reçoit le focus quand le bouton « Annuler » disparaît sous le clavier.
  function avis(texte, r, annuler, o) {
    var a = { texte: texte, attend: !!r && r.caster_reloaded === false, erreur: (r && r.caster_error) || "", annuler: annuler, fini: false, repris: false, retour: o.retour, minuteur: null };
    function suivre() {
      if (a.fini || !a.attend) { return; }
      a.minuteur = setTimeout(function () {
        o.api("/api/v1/near/state").then(function (x) {
          if (!x || x.caster_pending !== false) { suivre(); return; }
          a.attend = false; a.repris = true; o.rendre();
          setTimeout(function () { a.fini = true; o.rendre(); }, UNDO_MS);
        }, suivre);
      }, SUIVI_MS);
    }
    setTimeout(function () {
      var el = document.activeElement, avait = el && el.id === "nr-defaire";
      a.annuler = null;
      if (!a.attend && !a.repris) { a.fini = true; }
      o.rendre();
      if (avait) { focus(a); }
    }, UNDO_MS);
    suivre();
    return a;
  }
  // Avis remplacé ou page quittée : plus rien à suivre.
  function oublier(a) { if (a) { a.fini = true; clearTimeout(a.minuteur); } return null; }
  // Focus rendu au réglage, sauf si l'on est déjà ailleurs dans la page.
  function focus(a) {
    var x = document.activeElement, el = document.querySelector("[data-lang]:not([hidden]) " + a.retour);
    if (el && !el.disabled && (!x || x === document.body || x.id === "nr-defaire")) { el.focus(); }
  }
  function avisHtml(a, l) {
    if (!a || a.fini) { return ""; }
    var t = T[l], f = a.annuler;
    return '<div class="nr-avis" data-nr-avis>' + VB.msg(a.attend ? "warn" : "ok", esc(a.texte[l]) + (a.attend ? " " + t.attente + (a.erreur ? " (" + esc(a.erreur) + ")" : "") : a.repris ? " " + t.repris : "")) +
      (f ? VB.on(function () { a.annuler = null; f(); }) + VB.btn(t.annulerFait, "", false, ' id="nr-defaire"') : "") + "</div>";
  }
  return { IC: IC, place: place, places: places, pastille: pastille, ligne: ligne, preparer: preparer, panneau: panneau, brancher: brancher, avis: avis, avisHtml: avisHtml, focus: focus, oublier: oublier, T: T };
})();
