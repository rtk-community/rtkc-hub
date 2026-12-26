// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Bases › Banc » (banc.html) : plusieurs récepteurs sur une même
// antenne, comparés côte à côte. Page remplie avec les
// données du hub :
//   GET /api/v1/benches?detail=true : bancs, bases membres, dernière comparaison de gnss-qc
//     (positions 1005 ramenées à leur moyenne, est/nord/haut, score, récepteur, hauteur d'antenne) ;
//     propre au hub C avec ?detail=true : sauts de cycle de la dernière heure (stream_sky) et règles
//     que gnss-qc applique (écart maximal avant l'alerte, cadence, durée d'un instantané du ciel) ;
//   GET /api/v1/monitoring : dernier instantané du ciel de chaque base (satellites par
//     constellation, C/N0 moyen, sauts de cycle de la minute, flux suivi ou non) ;
//   GET /api/v1/bases/{mp}/qc?hours=1 : latence et satellites de la dernière heure ;
//   GET /api/v1/bases?limit=2000 (opérateur ou administrateur) : points de montage proposés ;
//   PATCH /api/v1/bases/{mp} : retirer du banc une base que le hub ne lit plus ;
//   POST /api/v1/benches : créer un banc ou mettre à jour sa description, rattacher des bases.
// Fonctions ajoutées (crates/hub/static/index.html, viewBenches, benchCard,
// benchCompare, bench-new) : après <!-- vigie:ajouts -->, avec les
// éléments de base (panneau, tableau, champ, message, bouton).
// Honnêteté de la mesure (AGENTS.md § 4 ter) : la comparaison du banc est une observation en direct
// avec une règle fixée dans le programme, pas une épreuve sur un protocole gelé ; la page le dit et
// ne présente jamais l'écart mesuré comme la preuve d'un réglage.
/* global Vigie, VB */
(function () {
  "use strict";
  var esc = VB.esc, MONO = VB.MONO, DISP = VB.DISP;
  // Constellations (codes de stream_sky : gc_constellation_code) dans l'ordre d'affichage,
  // couleurs (GPS, Galileo, BeiDou) et de la feuille de style.
  var SYS = [["G", "GPS", "var(--G)"], ["R", "GLONASS", "var(--R)"], ["E", "Galileo", "var(--E)"], ["C", "BeiDou", "var(--B)"],
    ["J", "QZSS", "var(--mut)"], ["S", "SBAS", "var(--mut)"], ["I", "NavIC", "var(--mut)"]];
  // Récepteurs du banc (quatre au plus dans la comparaison, comme avant) : couleur et forme (rond, losange, carré), un triangle pour le quatrième.
  var COUL = ["var(--G)", "var(--E)", "var(--B)", "var(--R)"];
  var ANCIEN_S = 120;
  var T = {
    fr: {
      titre: "Banc", desc: "Plusieurs récepteurs sur une même antenne, comparés côte à côte : flux, satellites, signal, sauts de cycle, latence et écart de position.",
      arretes: function (n) { return n > 1 ? "Bases du banc que le hub ne lit plus :" : "Base du banc que le hub ne lit plus :"; },
      arretesX: "Leurs anciennes mesures ne sont pas montrées. Pour les relire, cochez « Suivi (QC, ciel, flux) » dans leur fiche.",
      retirer: function (mp) { return "Retirer " + mp + " du banc"; }, retiree: function (mp) { return mp + " n’est plus dans le banc. Ses réglages n’ont pas changé."; },
      aucunSuivi: "Aucune base du banc n’est lue", aucunSuiviX: "Le contrôle qualité est coupé pour toutes les bases de ce banc : il n’y a rien à comparer.",
      recepteurs: function (n) { return n === 0 ? "aucun récepteur" : n + (n > 1 ? " récepteurs, une antenne" : " récepteur, une antenne"); },
      th: ["Base", "Récepteur", "Satellites", "C/N0", "Sauts / h", "Latence", "Écart de position", "Score"],
      enAttente: "en attente de mesure", sat: "sat.", ecart: "écart",
      cible: "Positions en cible", cercle: function (c) { return "cercle de " + c; },
      cibleAria: function (n, c) { return "Positions " + (n > 1 ? "des " + n + " récepteurs" : "du récepteur") + ", cercle de " + c; },
      sats: "Satellites suivis par constellation",
      aucun: "Aucun banc défini", aucunX: "Un banc réunit plusieurs récepteurs branchés sur une même antenne. Leurs positions 1005 doivent coïncider ; le hub les compare toutes les 30 secondes.",
      illisible: "Les bancs n’ont pas pu être lus", illisibleX: "Le hub n’a pas donné la liste des bancs. La valeur n’est pas « aucun banc » : elle n’est pas connue.",
      sansMembre: "Aucune base rattachée à ce banc", sansMembreX: "Rattachez des bases avec le formulaire « Créer ou compléter un banc », plus bas.",
      sansPos: "Aucune position 1005", sansPosX: "Aucun récepteur du banc n’a encore envoyé de position de référence (message 1005) à gnss-qc.",
      regleInc: "Règle inconnue", regleIncX: "Le hub n’a pas donné l’écart maximal appliqué par gnss-qc.",
      sansCiel: "Aucun instantané du ciel", sansCielX: "gnss-qc n’a enregistré aucun instantané du ciel (stream_sky) pour ces bases depuis un jour.",
      cielInc: "Ciel non disponible", cielIncX: "Le suivi des flux (GET /api/v1/monitoring) n’a pas répondu.",
      // partie ajoutée : état, règle, résultats
      etatT: function (n) { return "État, règle et résultats · " + n; },
      etatK: "État", ecartK: "Écart maximal", quandK: "Dernière comparaison", regleK: "Règle", cadenceK: "Cadence", cielK: "Ciel", creeK: "Créé", descK: "Description",
      pasComp: "pas encore de comparaison", sansPos1005: "aucune position 1005", unePos: "une seule position 1005",
      dansRegle: "dans la règle", auDela: "au-delà de la règle", mm: function (v) { return v + " mm"; }, ancienne: "Comparaison ancienne : le service gnss-qc est-il en marche ?",
      regle: function (cm) { return "positions 1005 ramenées à leur moyenne (est, nord, haut) ; au-delà de " + cm + " cm, alerte « banc »"; },
      cadence: function (s) { return "toutes les " + s + " s, par gnss-qc"; },
      ciel: function (s) { return "instantanés de " + s + " s (satellites, C/N0, sauts de cycle)"; },
      inconnue: "inconnue",
      preuve: "Observation en direct, pas une épreuve : la règle est fixée dans le programme gnss-qc, elle n’a pas été réglée sur ces récepteurs, et aucun protocole gelé ni jour d’épreuve n’est attaché à ce banc (AGENTS.md § 4 ter). Un écart sous la règle ne prouve pas qu’un récepteur est juste ; un écart durable désigne le récepteur, son câble ou son réglage.",
      thD: ["Base", "Flux", "Est (mm)", "Nord (mm)", "Haut (mm)", "Écart 3D (mm)", "Hauteur d’antenne", "C/N0 (dB-Hz)", "Sauts, dernière minute", "Sauts, dernière heure", "Ciel couvert, dernière heure"],
      suivi: "suivi", nonSuivi: "non suivi", min: function (n) { return n + " min"; },
      aideEcart: "Écarts mesurés par rapport à la position moyenne du banc (repère local est, nord, haut).",
      latT: function (n) { return "Latence sur une heure, en ms · " + n; }, satT: function (n) { return "Satellites suivis sur une heure · " + n; },
      latAria: "Latence de chaque récepteur sur une heure, en millisecondes", satAria: "Satellites suivis par chaque récepteur sur une heure",
      pasMesures: "Pas encore de mesures sur la période.",
      // formulaire
      formT: "Créer ou compléter un banc", formX: "Les bases rattachées passent sous contrôle qualité. Un nom existant met à jour sa description et ajoute les bases données ; aucune base n’en est retirée ici (champ « Banc » de la base).",
      nom: "Nom du banc", nomAide: "lettres, chiffres, « _ », « - », « . » ; 100 caractères au plus",
      description: "Description", descAide: "par exemple : antenne du toit, trois récepteurs",
      membres: "Bases membres", membresAide: "points de montage séparés par des espaces ou des virgules",
      enregistrer: "Enregistrer le banc", nomInvalide: "Nom invalide : lettres, chiffres, « _ », « - », « . », 100 caractères au plus.",
      enregistre: function (n) { return "Banc " + n + " enregistré."; }, lecteur: "Créer ou compléter un banc demande le rôle opérateur ou administrateur."
    },
    en: {
      titre: "Bench", desc: "Several receivers on one antenna, compared side by side: stream, satellites, signal, cycle slips, latency and position offset.",
      arretes: function (n) { return n > 1 ? "Bench bases the hub no longer reads:" : "Bench base the hub no longer reads:"; },
      arretesX: "Their old measurements are not shown. To read them again, tick “Monitoring (QC, sky, stream)” on their page.",
      retirer: function (mp) { return "Remove " + mp + " from the bench"; }, retiree: function (mp) { return mp + " is no longer in the bench. Its settings have not changed."; },
      aucunSuivi: "No base of the bench is read", aucunSuiviX: "Quality control is off for every base of this bench: there is nothing to compare.",
      recepteurs: function (n) { return n === 0 ? "no receiver" : n + (n === 1 ? " receiver, one antenna" : " receivers, one antenna"); },
      th: ["Base", "Receiver", "Satellites", "C/N0", "Slips / h", "Latency", "Position offset", "Score"],
      enAttente: "awaiting measurement", sat: "sat.", ecart: "offset",
      cible: "Positions on target", cercle: function (c) { return c + " circle"; },
      cibleAria: function (n, c) { return "Positions of " + (n === 1 ? "the receiver" : "the " + n + " receivers") + ", " + c + " circle"; },
      sats: "Satellites tracked per constellation",
      aucun: "No bench defined", aucunX: "A bench groups several receivers wired to one antenna. Their 1005 positions should coincide; the hub compares them every 30 seconds.",
      illisible: "The benches could not be read", illisibleX: "The hub did not return the bench list. The value is not “no bench”: it is unknown.",
      sansMembre: "No base attached to this bench", sansMembreX: "Attach bases with the “Create or extend a bench” form below.",
      sansPos: "No 1005 position", sansPosX: "No receiver of the bench has sent a reference position (message 1005) to gnss-qc yet.",
      regleInc: "Rule unknown", regleIncX: "The hub did not return the maximum offset applied by gnss-qc.",
      sansCiel: "No sky snapshot", sansCielX: "gnss-qc has recorded no sky snapshot (stream_sky) for these bases in the last day.",
      cielInc: "Sky not available", cielIncX: "Stream monitoring (GET /api/v1/monitoring) did not answer.",
      etatT: function (n) { return "State, rule and results · " + n; },
      etatK: "State", ecartK: "Maximum offset", quandK: "Last comparison", regleK: "Rule", cadenceK: "Cadence", cielK: "Sky", creeK: "Created", descK: "Description",
      pasComp: "no comparison yet", sansPos1005: "no 1005 position", unePos: "a single 1005 position",
      dansRegle: "within the rule", auDela: "beyond the rule", mm: function (v) { return v + " mm"; }, ancienne: "Old comparison: is the gnss-qc service running?",
      regle: function (cm) { return "1005 positions reduced to their mean (east, north, up); beyond " + cm + " cm, “bench” alert"; },
      cadence: function (s) { return "every " + s + " s, by gnss-qc"; },
      ciel: function (s) { return s + " s snapshots (satellites, C/N0, cycle slips)"; },
      inconnue: "unknown",
      preuve: "Live observation, not a trial: the rule is fixed in the gnss-qc program, it was not tuned on these receivers, and no frozen protocol or trial day is attached to this bench (AGENTS.md § 4 ter). An offset under the rule does not prove a receiver is right; a lasting offset points to the receiver, its cable or its settings.",
      thD: ["Base", "Stream", "East (mm)", "North (mm)", "Up (mm)", "3D offset (mm)", "Antenna height", "C/N0 (dB-Hz)", "Slips, last minute", "Slips, last hour", "Sky covered, last hour"],
      suivi: "monitored", nonSuivi: "not monitored", min: function (n) { return n + " min"; },
      aideEcart: "Offsets measured from the mean position of the bench (local east, north, up frame).",
      latT: function (n) { return "Latency over one hour, in ms · " + n; }, satT: function (n) { return "Satellites tracked over one hour · " + n; },
      latAria: "Latency of each receiver over one hour, in milliseconds", satAria: "Satellites tracked by each receiver over one hour",
      pasMesures: "No measurement over the period yet.",
      formT: "Create or extend a bench", formX: "Attached bases are put under quality control. An existing name updates its description and adds the given bases; no base is removed here (the base’s “Bench” field).",
      nom: "Bench name", nomAide: "letters, digits, “_”, “-”, “.”; at most 100 characters",
      description: "Description", descAide: "for example: roof antenna, three receivers",
      membres: "Member bases", membresAide: "mountpoints separated by spaces or commas",
      enregistrer: "Save the bench", nomInvalide: "Invalid name: letters, digits, “_”, “-”, “.”, at most 100 characters.",
      enregistre: function (n) { return "Bench " + n + " saved."; }, lecteur: "Creating or extending a bench needs the operator or administrator role."
    }
  };
  var ETATS = {
    fr: { active: "actif", validation: "à valider", quarantine: "quarantaine", archived: "archivée", disabled: "désactivée" },
    en: { active: "active", validation: "to validate", quarantine: "quarantine", archived: "archived", disabled: "disabled" }
  };
  var MP_RE = /^[A-Za-z0-9_.-]{1,100}$/;
  var form = { nom: "", desc: "", mps: "" };
  var suivi = false;

  function lg() { return document.documentElement.lang === "en" ? "en" : "fr"; }
  function num(v) { return v === null || v === undefined || v === "" ? null : (isFinite(Number(v)) ? Number(v) : null); }
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return null; });
  }
  function peutEcrire(me) { return !!me && (me.role === "admin" || me.role === "operator"); }

  function charger(api) {
    return Promise.all([lire(api, "/api/v1/me"), api("/api/v1/benches?detail=true").then(function (r) { return { ok: true, v: r }; },
      function (e) { if (e instanceof Vigie.Muet) { throw e; } return { ok: false }; }), lire(api, "/api/v1/monitoring")])
      .then(function (r) {
        var me = r[0] || {}, bancs = r[1].ok && Array.isArray(r[1].v) ? r[1].v : [], mon = {};
        (Array.isArray(r[2]) ? r[2] : []).forEach(function (b) { mon[b.mountpoint] = b; });
        var noms = {};
        bancs.forEach(function (n) { membres(n).forEach(function (m) { noms[m.mountpoint] = true; }); });
        var liste = Object.keys(noms).sort();
        return Promise.all([Promise.all(liste.map(function (mp) { return lire(api, "/api/v1/bases/" + encodeURIComponent(mp) + "/qc?hours=1"); })),
          peutEcrire(me) ? lire(api, "/api/v1/bases?limit=2000") : null]).then(function (q) {
          var qc = {};
          liste.forEach(function (mp, i) { qc[mp] = q[0][i]; });
          var mps = ((q[1] && q[1].items) || []).filter(function (b) { return b.state !== "archived"; }).map(function (b) { return b.mountpoint; });
          return { me: me, lu: r[1].ok, bancs: bancs, mon: mon, monLu: Array.isArray(r[2]), qc: qc, mps: mps };
        });
      });
  }

  // Membres d'un banc : ceux de la dernière comparaison encore rattachés, puis ceux rattachés depuis (sans
  // mesure). La comparaison gardée en base peut citer une base détachée depuis : elle n'est plus montrée.
  function membres(n) {
    var c = n.comparison && typeof n.comparison === "object" ? n.comparison : null;
    var rattaches = n.mountpoints || [];
    var ms = c && Array.isArray(c.members) ? c.members.filter(function (m) { return rattaches.indexOf(m.mountpoint) >= 0; }) : [];
    (n.mountpoints || []).forEach(function (mp) {
      if (!ms.some(function (m) { return m.mountpoint === mp; })) { ms.push({ mountpoint: mp, pending: true }); }
    });
    return ms;
  }
  // Ce que le hub lit en ce moment : GET /api/v1/monitoring donne « followed » et laisse de côté les bases
  // archivées. Suivi illisible : tous les membres sont gardés (rien n'est déduit d'une lecture en échec).
  function presents(n, d) { return membres(n).filter(function (m) { return !d.monLu || !!d.mon[m.mountpoint]; }); }
  function suivis(n, d) { return presents(n, d).filter(function (m) { return !d.monLu || d.mon[m.mountpoint].followed; }); }
  function arretes(n, d) { return presents(n, d).filter(function (m) { return d.monLu && !d.mon[m.mountpoint].followed; }); }
  // Bases du banc que le hub ne lit plus : nommées, sans aucune ancienne mesure, avec le chemin pour agir.
  function listeArretes(n, d, x) {
    var a = arretes(n, d);
    return a.length ? '<p data-banc-arretes style="margin:14px 0 0;font-size:13.5px;line-height:1.5;color:var(--ink2)">' + x.arretes(a.length) + " " + a.map(function (m) {
      return '<a href="base.html#' + encodeURIComponent(m.mountpoint) + '" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px">' + esc(m.mountpoint) + "</a>";
    }).join(", ") + ". " + x.arretesX + "</p>" + (peutEcrire(d.me) ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:12px">' + a.map(function (m) {
      return VB.btn(esc(x.retirer(m.mountpoint)), "", false, ' data-banc-retirer="' + esc(m.mountpoint) + '"');
    }).join("") + "</div>" : "") : "";
  }
  function aPos(m) { return !m.pending && num(m.east_m) !== null; }
  function d3(m) { return aPos(m) ? Math.hypot(num(m.east_m), num(m.north_m) || 0, num(m.up_m) || 0) : null; }
  function ecartMax(n) { return n.rules && num(n.rules.spread_max_m) !== null ? num(n.rules.spread_max_m) : null; }
  function derniereLatence(q) {
    var p = ((q && q.points) || []).filter(function (x) { return num(x.latency_ms) !== null; });
    return p.length ? num(p[p.length - 1].latency_ms) : null;
  }
  function genreScore(s) { return s === null ? "mut" : s >= 80 ? "ok" : s >= 50 ? "warn" : "err"; }
  function score(m) {
    var s = m.pending ? null : num(m.score);
    return VB.pill(genreScore(s), s === null ? "—" : VB.nb(s, 0, lg()));
  }
  function satsDe(d, m) { var x = d.mon[m.mountpoint]; return x && num(x.n_sats) !== null ? num(x.n_sats) : null; }
  function cnrDe(d, m) { var x = d.mon[m.mountpoint]; return x ? num(x.cnr_avg) : null; }
  function slipsHeure(n, m) { var s = n.sky_1h && n.sky_1h[m.mountpoint]; return s && num(s.snapshots) > 0 ? num(s.slips) : null; }

  // ---- panneaux de base
  function entete(x) { return VB.ph(x.titre, x.desc, ""); }
  function tableauBanc(n, d, x, l) {
    var ms = suivis(n, d), cm = function (v) { return v === null ? "—" : VB.nb(v * 100, 1, l) + " cm"; };
    if (!presents(n, d).length) { return VB.vide("vide", x.sansMembre, x.sansMembreX); }
    if (!ms.length) { return VB.vide("vide", x.aucunSuivi, x.aucunSuiviX) + listeArretes(n, d, x); }
    if (VB.tel()) {
      return ms.map(function (m) {
        var s = satsDe(d, m), c = cnrDe(d, m);
        var dessous = m.pending ? x.enAttente : [s === null ? "—" : VB.nb(s, 0, l) + " " + x.sat, c === null ? "—" : VB.nb(c, 0, l) + " dB-Hz", x.ecart + " " + cm(d3(m))].join(" · ");
        return VB.ligneTel('<span style="font-family:' + MONO + '">' + esc(m.mountpoint) + "</span> " + esc(m.pending ? "" : m.receiver || "—"), score(m), dessous);
      }).join("") + listeArretes(n, d, x);
    }
    return VB.tableau(x.th, ms.map(function (m) {
      var s = satsDe(d, m), c = cnrDe(d, m), sl = slipsHeure(n, m), lat = derniereLatence(d.qc[m.mountpoint]);
      return '<tr><td class="m">' + esc(m.mountpoint) + "</td><td>" + (m.pending ? x.enAttente : esc(m.receiver || "—")) + '</td><td class="m">' + (s === null ? "—" : VB.nb(s, 0, l)) +
        '</td><td class="m">' + (c === null ? "—" : VB.nb(c, 0, l)) + '</td><td class="m">' + (sl === null ? "—" : VB.nb(sl, 0, l)) + '</td><td class="m">' +
        (lat === null ? "—" : VB.nb(lat / 1000, 2, l) + " s") + '</td><td class="m">' + cm(d3(m)) + "</td><td>" + score(m) + "</td></tr>";
    }), 820) + listeArretes(n, d, x);
  }
  // Marques : rond, losange, carré ; triangle pour un quatrième récepteur.
  function marque(j, x, y, legende) {
    var f = "fill:" + COUL[j % 4] + ";stroke:var(--bg)";
    var k = j % 4, xs = x.toFixed(1), ys = y.toFixed(1);
    if (legende) {
      if (k === 0) { return '<circle cx="0.0" cy="0.0" r="5" stroke="none" stroke-width="0" style="fill:' + COUL[0] + '"/>'; }
      if (k === 1) { return '<path d="M0.0 -6.2l6.2 6.2l-6.2 6.2l-6.2 -6.2z" stroke="none" stroke-width="0" style="fill:' + COUL[1] + '"/>'; }
      if (k === 2) { return '<rect x="-4.8" y="-4.8" width="9.5" height="9.5" rx="1" stroke="none" stroke-width="0" style="fill:' + COUL[2] + '"/>'; }
      return '<path d="M0.0 -5.8l5.5 9.6l-11 0z" stroke="none" stroke-width="0" style="fill:' + COUL[3] + '"/>';
    }
    if (k === 0) { return '<circle cx="' + xs + '" cy="' + ys + '" r="9" stroke-width="1.5" style="' + f + '"/>'; }
    if (k === 1) { return '<path d="M' + xs + " " + (y - 11.2).toFixed(1) + 'l11.2 11.2l-11.2 11.2l-11.2 -11.2z" stroke-width="1.5" style="' + f + '"/>'; }
    if (k === 2) { return '<rect x="' + (x - 8.55).toFixed(1) + '" y="' + (y - 8.55).toFixed(1) + '" width="17.1" height="17.1" rx="1" stroke-width="1.5" style="' + f + '"/>'; }
    return '<path d="M' + xs + " " + (y - 10.4).toFixed(1) + 'l9.9 17.2l-19.8 0z" stroke-width="1.5" style="' + f + '"/>';
  }
  function cible(n, d, x, l) {
    var ms = suivis(n, d).slice(0, 4), pts = ms.filter(aPos), r = ecartMax(n);
    var droite = r === null ? "" : x.cercle(VB.nb(r * 100, 0, l) + " cm");
    var corps;
    if (r === null) {
      corps = VB.vide("inconnu", x.regleInc, x.regleIncX);
    } else if (!pts.length) {
      corps = VB.vide("vide", x.sansPos, x.sansPosX);
    } else {
      // Échelle : le cercle de la règle a 140 unités de rayon, sa moitié 70 ; une
      // position plus loin est posée au bord (sa valeur exacte est dans le tableau).
      var k = 140 / r;
      var marques = ms.map(function (m, j) {
        if (!aPos(m)) { return ""; }
        var e = num(m.east_m) * k, no = (num(m.north_m) || 0) * k, dd = Math.hypot(e, no);
        if (dd > 146) { e = e * 146 / dd; no = no * 146 / dd; }
        return marque(j, 150 + e, 150 - no, false);
      }).join("");
      corps = '<svg role="img" aria-label="' + esc(x.cibleAria(pts.length, VB.nb(r * 100, 0, l) + " cm")) + '" viewBox="0 0 300 300" style="width:100%;max-width:320px;display:block;margin:0 auto">' +
        '<circle cx="150" cy="150" r="140" fill="none" stroke-dasharray="4 4" style="stroke:var(--line)"/><circle cx="150" cy="150" r="70" fill="none" style="stroke:var(--line)"/>' +
        '<path d="M150 4V296M4 150H296" style="stroke:var(--line)"/>' + marques +
        '<text x="222" y="146" font-family="IBM Plex Mono" font-size="12" style="fill:var(--mut)">' + VB.nb(r * 50, 1, l) + " cm</text>" +
        '<text x="222" y="76" font-family="IBM Plex Mono" font-size="12" style="fill:var(--mut)">' + VB.nb(r * 100, 0, l) + " cm</text></svg>" +
        '<div style="display:flex;gap:14px;flex-wrap:wrap;justify-content:center;margin-top:10px;font-size:13px">' + ms.map(function (m, j) {
          return '<span style="display:inline-flex;gap:6px;align-items:center"><svg aria-hidden="true" width="14" height="14" viewBox="-7 -7 14 14">' + marque(j, 0, 0, true) + "</svg>" + esc(m.mountpoint) + "</span>";
        }).join("") + "</div>";
    }
    return '<section class="p c5">' + VB.tete("pin", x.cible, droite) + corps + "</section>";
  }
  function barresSats(n, d, x) {
    var ms = suivis(n, d).slice(0, 4), corps;
    var lignes = [];
    SYS.forEach(function (s) {
      ms.forEach(function (m) {
        var o = d.mon[m.mountpoint] && d.mon[m.mountpoint].by_sys;
        var v = o && num(o[s[0]]) !== null ? num(o[s[0]]) : null;
        if (v !== null) { lignes.push([esc(m.mountpoint) + " · " + s[1], v, s[2]]); }
      });
    });
    if (!d.monLu) {
      corps = VB.vide("inconnu", x.cielInc, x.cielIncX);
    } else if (!lignes.length) {
      corps = VB.vide("vide", x.sansCiel, x.sansCielX);
    } else {
      var max = lignes.reduce(function (a, b) { return Math.max(a, b[1]); }, 0) || 1;
      corps = lignes.map(function (b) {
        return '<div style="display:flex;align-items:center;gap:12px;padding:7px 0"><span style="flex:0 0 38%;font-size:13.5px;color:var(--ink2);min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap">' + b[0] +
          '</span><span aria-hidden="true" style="flex:1;height:8px;border-radius:4px;background:var(--line)"><span class="grow" style="display:block;height:8px;border-radius:4px;width:' + Math.round(b[1] / max * 100) +
          "%;background:" + b[2] + '"></span></span><span style="font-family:' + MONO + ';font-size:13px;min-width:56px;text-align:right">' + VB.nb(b[1], 0, lg()) + "</span></div>";
      }).join("");
    }
    // Tête sans texte à droite.
    return '<section class="p c7"><div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex">' + VB.ico("flux", 18, "currentColor", "1.7") +
      '</span><h2 style="margin:0;font-family:' + DISP + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' + x.sats + "</h2></div>" + corps + "</section>";
  }

  // ---- partie ajoutée : état, règle et résultats de chaque banc (reprise), courbes, formulaire
  function etatBanc(n, d, x, l, bilan) {
    var c = n.comparison && typeof n.comparison === "object" ? n.comparison : null, r = ecartMax(n);
    var ms = suivis(n, d), avec = ms.filter(aPos);
    var sp = c ? num(c.max_arp_spread_m) : null, alarme = sp !== null && r !== null && sp > r;
    var at = c && c.at ? new Date(c.at) : null, vieux = at && !isNaN(at.getTime()) && Date.now() - at.getTime() > ANCIEN_S * 1000;
    var verifie = d.monLu && avec.length >= 2 && at && !isNaN(at.getTime()) && !vieux && sp !== null && r !== null;
    var etat = !c ? VB.chipc("mut", x.pasComp) : !avec.length ? VB.chipc("mut", x.sansPos1005) : sp === null ? VB.chipc("mut", x.unePos)
      : VB.chipc(alarme ? "err" : verifie ? "ok" : "mut", alarme ? x.auDela : r === null ? x.inconnue : x.dansRegle);
    if (bilan) {
      var ton = vieux || alarme ? "warn" : verifie ? "ok" : "";
      return '<div class="bilan-page" data-etat="' + ton + '">' + etat +
        (sp !== null ? " · " + x.ecartK + " " + esc(x.mm(VB.nb(sp * 1000, 1, l))) : "") +
        (vieux ? " · " + x.ancienne : "") + "</div>";
    }
    var rg = n.rules || {};
    var corps = VB.frow(x.etatK, etat) + (sp !== null ? VB.frow(x.ecartK, '<span style="font-family:' + MONO + ';font-size:13.5px;color:' + (alarme ? "var(--errt)" : "var(--ink)") + '">' + esc(x.mm(VB.nb(sp * 1000, 1, l))) + "</span>") : "") +
      (at && !isNaN(at.getTime()) ? VB.frow(x.quandK, esc(VB.quand(c.at, l, true))) : "") +
      VB.frow(x.regleK, r === null ? x.inconnue : esc(x.regle(VB.nb(r * 100, 0, l)))) +
      VB.frow(x.cadenceK, num(rg.compare_every_s) === null ? x.inconnue : esc(x.cadence(VB.nb(num(rg.compare_every_s), 0, l)))) +
      VB.frow(x.cielK, num(rg.sky_window_s) === null ? x.inconnue : esc(x.ciel(VB.nb(num(rg.sky_window_s), 0, l)))) +
      (n.description ? VB.frow(x.descK, esc(n.description)) : "") + VB.frow(x.creeK, esc(VB.quand(n.created_at, l, false)));
    if (vieux) { corps += VB.msg("warn", x.ancienne); }
    corps += '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + x.preuve + "</p>";
    return VB.card("check", esc(x.etatT(n.name)), "", corps, "c12", ' data-banc="' + esc(n.name) + '"');
  }
  function detailBanc(n, d, x, l) {
    var ms = suivis(n, d), r = ecartMax(n);
    if (!ms.length) { return ""; }
    var mm = function (v) { return v === null ? "—" : VB.nb(v * 1000, 1, l); };
    var lignes = ms.map(function (m) {
      var o = d.mon[m.mountpoint] || null, dd = d3(m), chaud = dd !== null && r !== null && dd > r, sky = n.sky_1h && n.sky_1h[m.mountpoint];
      var flux = o ? esc((ETATS[l][o.state] || o.state || "—") + " · " + (o.followed ? x.suivi : x.nonSuivi)) : "—";
      var h = m.pending ? null : num(m.antenna_height_m);
      return '<tr><td class="m"><a href="base.html#' + encodeURIComponent(m.mountpoint) + '">' + esc(m.mountpoint) + "</a></td><td>" + flux + '</td><td class="m">' + mm(m.pending ? null : num(m.east_m)) +
        '</td><td class="m">' + mm(m.pending ? null : num(m.north_m)) + '</td><td class="m">' + mm(m.pending ? null : num(m.up_m)) + '</td><td class="m"' + (chaud ? ' style="color:var(--errt)"' : "") + ">" +
        mm(dd) + '</td><td class="m">' + (h === null ? "—" : VB.nb(h, 4, l) + " m") + '</td><td class="m">' + (o && num(o.cnr_avg) !== null ? VB.nb(num(o.cnr_avg), 1, l) : "—") +
        '</td><td class="m">' + (o && num(o.slips) !== null ? VB.nb(num(o.slips), 0, l) : "—") + '</td><td class="m">' + (slipsHeure(n, m) === null ? "—" : VB.nb(slipsHeure(n, m), 0, l)) +
        '</td><td class="m">' + (sky && num(sky.seconds) > 0 ? esc(x.min(VB.nb(num(sky.seconds) / 60, 0, l))) : "—") + "</td></tr>";
    });
    return VB.tableau(x.thD, lignes, 1100) + '<p style="margin:10px 0 0;font-size:13px;color:var(--mut)">' + x.aideEcart + "</p>";
  }
  // Courbe d'une heure, une ligne par récepteur (SVG fait ici, couleurs de la feuille de style).
  function courbe(n, d, x, l, champ, aria) {
    var ms = suivis(n, d).slice(0, 4), W = VB.tel() ? 320 : 600, H = 180, g = 44, dr = 10, h = 10, b = 22;
    var series = ms.map(function (m) {
      var q = d.qc[m.mountpoint];
      return ((q && q.points) || []).map(function (p) {
        var v = champ === "lat" ? num(p.latency_ms) : p.sats && typeof p.sats === "object" ? Object.keys(p.sats).reduce(function (s, k) { return s + (Number(p.sats[k]) || 0); }, 0) : null;
        return { t: Date.parse(p.at), v: v };
      }).filter(function (p) { return isFinite(p.t) && p.v !== null && isFinite(p.v); });
    });
    var tous = [].concat.apply([], series);
    if (tous.length < 2) { return '<p style="margin:0;font-size:13.5px;color:var(--ink2)">' + x.pasMesures + "</p>"; }
    var t0 = Math.min.apply(null, tous.map(function (p) { return p.t; })), t1 = Math.max(t0 + 1, Math.max.apply(null, tous.map(function (p) { return p.t; })));
    var lo = champ === "lat" ? Math.min.apply(null, tous.map(function (p) { return p.v; })) : 0, hi = Math.max.apply(null, tous.map(function (p) { return p.v; }));
    if (hi - lo < 1e-9) { hi = lo + 1; }
    var X = function (t) { return g + (W - g - dr) * (t - t0) / (t1 - t0); }, Y = function (v) { return h + (H - h - b) * (1 - (v - lo) / (hi - lo)); };
    var s = '<svg role="img" aria-label="' + esc(aria) + '" viewBox="0 0 ' + W + " " + H + '" style="width:100%;display:block">';
    for (var i = 0; i <= 3; i++) {
      var v = lo + (hi - lo) * i / 3;
      s += '<path d="M' + g + " " + Y(v).toFixed(1) + "H" + (W - dr) + '" style="stroke:var(--line)"/><text x="' + (g - 6) + '" y="' + (Y(v) + 4).toFixed(1) +
        '" text-anchor="end" font-family="IBM Plex Mono" font-size="11" style="fill:var(--mut)">' + esc(VB.nb(v, 0, l)) + "</text>";
    }
    s += '<text x="' + g + '" y="' + (H - 4) + '" font-family="IBM Plex Mono" font-size="11" style="fill:var(--mut)">' + VB.hm(new Date(t0)) + "</text>" +
      '<text x="' + (W - dr) + '" y="' + (H - 4) + '" text-anchor="end" font-family="IBM Plex Mono" font-size="11" style="fill:var(--mut)">' + VB.hm(new Date(t1)) + "</text>";
    series.forEach(function (pts, j) {
      if (!pts.length) { return; }
      var dd = pts.map(function (p, k) { return (k ? "L" : "M") + X(p.t).toFixed(1) + " " + Y(p.v).toFixed(1); }).join("");
      s += '<path d="' + dd + '" fill="none" stroke-width="2" style="stroke:' + COUL[j % 4] + '"/>';
    });
    s += "</svg>";
    var leg = '<div style="display:flex;gap:14px;flex-wrap:wrap;justify-content:center;margin-top:10px;font-size:13px">' + ms.map(function (m, j) {
      return '<span style="display:inline-flex;gap:6px;align-items:center"><svg aria-hidden="true" width="14" height="14" viewBox="-7 -7 14 14">' + marque(j, 0, 0, true) + "</svg>" + esc(m.mountpoint) + "</span>";
    }).join("") + "</div>";
    return s + leg;
  }
  function formulaire(d, x) {
    if (!peutEcrire(d.me)) { return VB.card("plus", x.formT, "", '<p style="margin:0;font-size:13.5px;color:var(--ink2)">' + x.lecteur + "</p>", "c12"); }
    var membresChamp = '<div class="fd"><label for="bc-mps">' + x.membres + '</label><input id="bc-mps" list="bc-liste" autocomplete="off" aria-describedby="bc-mpsh" value="' + esc(form.mps) +
      '"><span class="hint" id="bc-mpsh">' + x.membresAide + '</span><datalist id="bc-liste">' + d.mps.map(function (mp) { return '<option value="' + esc(mp) + '">'; }).join("") + "</datalist></div>";
    var corps = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.formX + '</p><div class="fg">' +
      VB.champ("bc-nom", x.nom, { valeur: form.nom, aide: x.nomAide, auto: "off" }) + VB.champ("bc-desc", x.description, { valeur: form.desc, aide: x.descAide, auto: "off" }) + membresChamp +
      '</div><div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VB.btn(x.enregistrer, "plus", true, ' data-banc-enregistrer') + "</div>";
    return VB.card("plus", x.formT, "", corps, "c12");
  }

  function contenu(l, d) {
    var x = T[l];
    VB.reg();
    var g;
    if (!d.lu) {
      g = '<section class="p c12">' + VB.tete("antenna", x.titre, "") + VB.vide("inconnu", x.illisible, x.illisibleX) + "</section>";
    } else if (!d.bancs.length) {
      g = '<section class="p c12">' + VB.tete("antenna", x.titre, x.recepteurs(0)) + VB.vide("vide", x.aucun, x.aucunX) + "</section>";
    } else {
      g = d.bancs.map(function (n) {
        return '<section class="p c12">' + VB.tete("antenna", esc(n.name), x.recepteurs(suivis(n, d).length)) + etatBanc(n, d, x, l, true) + tableauBanc(n, d, x, l) + "</section>" +
          cible(n, d, x, l) + barresSats(n, d, x);
      }).join("");
    }
    var ajouts = d.bancs.map(function (n) {
      var det = detailBanc(n, d, x, l);
      return etatBanc(n, d, x, l) + (det ? VB.card("list", esc(n.name), x.recepteurs(suivis(n, d).length), det, "c12") : "") +
        (suivis(n, d).length ? '<details class="base-pli c12"><summary>' + esc(n.name) + " · " +
          (l === "en" ? "Latency and satellites over one hour" : "Latence et satellites sur une heure") + '</summary><div class="g">' +
          VB.card("clock", esc(x.latT(n.name)), "", courbe(n, d, x, l, "lat", x.latAria), "c6") +
          VB.card("flux", esc(x.satT(n.name)), "", courbe(n, d, x, l, "sats", x.satAria), "c6") + "</div></details>" : "");
    }).join("") + formulaire(d, x);
    return entete(x) + '<div class="g">' + g + "</div>" + '<!-- vigie:ajouts --><div class="g" style="margin-top:22px">' + ajouts + "</div>";
  }

  function brancher(main, d, outils) {
    if (!suivi) { suivi = true; VB.suivreLargeur(outils.rendre); }
    var x = T[lg()];
    ["bc-nom", "bc-desc", "bc-mps"].forEach(function (id, i) {
      var el = main.querySelector("#" + id);
      if (el) { el.addEventListener("input", function () { form[["nom", "desc", "mps"][i]] = el.value; }); }
    });
    main.querySelectorAll("[data-banc-retirer]").forEach(function (r) {
      var mp = r.getAttribute("data-banc-retirer");
      r.addEventListener("click", function () {
        r.disabled = true;
        outils.api("/api/v1/bases/" + encodeURIComponent(mp), { methode: "PATCH", corps: { bench: "" } }).then(function () {
          VB.annonce("ok", x.retiree(mp));
          outils.rafraichir();
        }, function (e) { r.disabled = false; VB.annonce("err", VB.refus(e, lg())); });
      });
    });
    var b = main.querySelector("[data-banc-enregistrer]");
    if (!b) { return; }
    b.addEventListener("click", function () {
      var nom = form.nom.trim(), liste = form.mps.split(/[\s,;]+/).filter(Boolean);
      var champNom = main.querySelector("#bc-nom");
      if (!MP_RE.test(nom)) {
        if (champNom) { champNom.setAttribute("aria-invalid", "true"); champNom.parentNode.classList.add("bad"); champNom.focus(); }
        VB.annonce("err", x.nomInvalide);
        return;
      }
      var corps = { name: nom, description: form.desc };
      if (liste.length) { corps.mountpoints = liste; }
      b.disabled = true;
      outils.api("/api/v1/benches", { methode: "POST", corps: corps }).then(function () {
        form = { nom: "", desc: "", mps: "" };
        if (document.activeElement) { document.activeElement.blur(); }
        VB.annonce("ok", x.enregistre(nom));
        outils.rafraichir();
      }, function (e) {
        b.disabled = false;
        VB.annonce("err", VB.refus(e, lg()));
      });
    });
  }

  Vigie.page({
    onglet: "bases.html", sous: "banc.html", titre: { fr: "Banc", en: "Bench" }, intervalle: 30000,
    charger: charger, contenu: contenu, brancher: brancher
  });
})();
