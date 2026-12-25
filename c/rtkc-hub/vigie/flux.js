// SPDX-License-Identifier: AGPL-3.0-or-later
/* global Vigie, VigieMenus, VR */
(function () {
  "use strict";
  var IC = {
    dir: VR.I.base, near: '<path d="M12 21s-6.500-6-6.500-11a6.500 6.500 0 0 1 13 0c0 5-6.500 11-6.500 11z"/><circle cx="12" cy="10" r="2.300"/>',
    vbs: VR.I.vbs, vbsp: '<path d="M12 3 21 8v8l-9 5-9-5V8z"/><path d="M12 9v6M9 12h6"/>',
    ssr: '<circle cx="12" cy="12" r="3.500"/><path d="M12 3.500V6M12 18v2.500M3.500 12H6M18 12h2.500M6 6l1.800 1.800M16.200 16.200 18 18M18 6l-1.800 1.800M7.800 16.200 6 18"/>',
    tr: '<path d="M4 8h13M13.500 4.500 17 8l-3.500 3.500M20 16H7M10.500 12.500 7 16l3.500 3.500"/>'
  };
  var ouvert = null;
  var pages = {near:"moteurs", dir:"bases", vbs:"vbs", vbsp:"vbs-plus", tr:"transformations", ssr:"ssr"};
  var raisons = {
    near_disabled:["NEAR est absent du caster", "NEAR is missing from the caster"],
    near_not_listed:["Point hors de la sourcetable", "Mountpoint not listed"],
    near_no_base:["NEAR n’a aucune base à servir", "NEAR has no base to serve"],
    near_stale:["Relevé ancien", "Old reading"], near_unknown:["État inconnu", "Unknown state"],
    bases_none_received:["Aucune base ne diffuse", "No base is broadcasting"],
    bases_some_silent:["Bases muettes", "Silent bases"],
    vbs_missing_program:["Programme non installé", "Program not installed"],
    vbs_state_unreadable:["État illisible", "Unreadable status"],
    vbs_stale:["Relevé ancien", "Old reading"], vbs_degraded:["Service dégradé", "Degraded service"],
    vbs_pending:["En attente", "Pending"], vbsp_stopped:["Service arrêté", "Service stopped"],
    vbsp_absent:["Service absent", "Missing service"], vbsp_unavailable:["Service indisponible", "Unavailable"],
    vbsp_recovering:["Reprise en cours", "Recovering"], vbsp_stale:["Relevé ancien", "Old reading"],
    ssr_error:["Combinaison en erreur", "Combination failed"], ssr_no_computation:["Aucun calcul récent", "No recent computation"],
    ssr_waiting:["Premier calcul attendu", "Waiting for the first computation"],
    ssr_provider_missing:["Un fournisseur ne répond pas", "One provider does not answer"],
    ginan_error:["Ginan en erreur", "Ginan error"], ginan_no_dir:["Ginan · dossier non défini", "Ginan · folder not set"],
    ginan_not_run:["Ginan · pas encore lancé","Ginan · not run yet"], ginan_no_stream:["Ginan · flux absent","Ginan · stream missing"],
    tr_error:["Règle en erreur","Rule error"], tr_rules:["Règle refusée","Rule rejected"],
    tr_waiting:["En attente de la source","Waiting for the source"], tr_no_output:["Aucun octet publié","No published data"],
    tr_stale:["État ancien ou absent","Old or missing status"]
  };
  function contenu(lg, d) {
    var en = lg === "en", esc = VR.esc;
    function T(fr, eng) { return en ? eng : fr; }
    var inc = T("inconnu", "unknown"), etat = T("état inconnu", "state unknown");
    function n(x) { return Number.isFinite(x) && x >= 0 ? VR.nombre(x, lg) : "?"; }
    function q(x, fr, eng) { return n(x) + " " + T(fr,eng) + (x === 1 ? "" : "s"); }
    function duree(s) {
      if (!Number.isFinite(s) || s < 0) { return inc; }
      return s >= 3600 && !(s % 3600) ? n(s / 3600) + " h" : s >= 60 ? n(Math.floor(s / 60)) + " min" : n(s) + " s";
    }
    function heure(date) {
      return Number.isFinite(Date.parse(date)) ? new Date(date).toLocaleTimeString(en ? "en-GB" : "fr-FR", {hour:"2-digit",minute:"2-digit"}) : inc;
    }
    var titre = VR.ph("Corrections", T("D’où elles viennent, ce que le hub en fait, ce que les rovers en tirent.", "Where they come from, what the hub does and what rovers get."), "") +
      VR.rang2(lg, "flux.html");
    if (!d || d.schema !== "rtkc.corrections/1" || !Array.isArray(d.lines) || !d.observed || !Array.isArray(d.off)) {
      return titre + VR.inconnu(lg, T("Lecture du trajet impossible.", "Cannot read correction paths."));
    }
    var noms = {near:"NEAR", dir:T("Base choisie","Chosen base"), vbs:"VBS", vbsp:"VBS+", tr:"Transformations", ssr:T("SSR et Ginan","SSR and Ginan")};
    var sous = {near:T("la base la plus proche","nearest base"), dir:T("par son nom dans le rover","by name on the rover"),
      vbs:T("base virtuelle","virtual base"), vbsp:T("base virtuelle en essai","experimental virtual base"),
      tr:T("règles RTCM","RTCM rules"), ssr:T("orbites et horloges","orbits and clocks")};
    var liens = {near:T("Régler NEAR","Set up NEAR"), dir:T("Voir les bases","See the bases"), vbs:T("Régler le VBS","Set up VBS"),
      vbsp:T("Régler VBS+","Set up VBS+"), tr:T("Voir les règles","See the rules"), ssr:T("Ouvrir SSR et PPP","Open SSR and PPP")};
    var equipe = VigieMenus.equipe();
    function visible(k) { return Object.hasOwn(pages,k) && (equipe || k !== "vbsp"); }
    var lignes = d.lines.filter(function (l) { return l && visible(l.kind); });
    var muet = !["ok","absent"].includes(d.observed.state);
    function statut(l) {
      return (muet && l.cause !== "ssr_no_computation") || (l.cause && !Object.hasOwn(raisons,l.cause)) ? "unknown" : l.state;
    }
    function motif(l) {
      if (l.kind === "near" && d.observed.state === "absent") { return T("Ce caster ne donne pas l’état de NEAR.", "This caster does not report NEAR’s state."); }
      if (statut(l) === "unknown") { return etat; }
      if (l.cause === "ssr_no_computation" && Number.isFinite(l.since_s)) { return T("Aucun calcul depuis ","No computation for ") + duree(l.since_s); }
      return Object.hasOwn(raisons,l.cause) ? raisons[l.cause][en ? 1 : 0] : sous[l.kind];
    }
    function lien(k) { return '<a class="li" href="' + pages[k] + '.html">' + liens[k] + VR.ico(VR.I.fleche, {taille:15}) + "</a>"; }
    var neuf = !d.demo && d.bases && d.bases.total === 0;
    if (neuf) {
      var actif = lignes.some(function (l) { return l.kind === "near" && ["ok","near_no_base","near_not_listed"].includes(l.cause || l.state); });
      var pas = [[IC.dir,T("Une base","A base"),T("Elle envoie ses mesures au hub.","It sends its measurements to the hub.")],
        [IC.near,"NEAR",(actif ? T("Déjà allumé. ","Already on. ") : "") + T("Il attend une base.","It waits for a base.")],
        [VR.I.caster,T("Une sortie","An output"),T("Un point de montage à donner aux rovers.","A mountpoint to give to rovers.")],
        [VR.I.base,T("Vos rovers","Your rovers"),T("Fixe, flottant ou inconnu.","Fixed, float or unknown.")]];
      titre += '<section class="p neuf"><h2>' + T("Reliez une première base","Link a first base") + "</h2><p>" +
        T("Les corrections suivront ce chemin. Rien d’autre à régler pour commencer.","Corrections will follow this path. Nothing else to set to begin.") +
        "</p><ol>" + pas.map(function (p,i) { return '<li class="e' + i + '"><span class="pi">' + VR.ico(p[0],{taille:26}) + "</span><b>" + p[1] + "</b><span>" + p[2] + "</span></li>"; }).join("") +
        "</ol>" + (equipe ? '<a class="gros" href="acces-stations.html">' + VR.ico(VR.I.plus,{taille:18}) + T("Relier une base","Link a base") + "</a>" : "") + "</section>";
      if (lignes.every(function (l) { return ["near","dir"].includes(l.kind); })) { return titre; }
    }
    var problemes = lignes.filter(function (l) { return statut(l) !== "ok" && l.cause !== "bases_some_silent"; });
    problemes.sort(function (a,b) {
      return Number(statut(b) === "broken") - Number(statut(a) === "broken") || ((b.rovers || {}).total || 0) - ((a.rovers || {}).total || 0);
    });
    var p = problemes[0], rouge = p && statut(p) === "broken";
    if (ouvert === null) { ouvert = rouge ? p.kind : ""; }
    function verdict() {
      var texte, suite = "", couleur = rouge ? "err" : p || muet || !d.rovers ? "warn" : "ok";
      if (muet && !rouge) {
        texte = T("Le caster ne répond plus.","The caster no longer answers.");
        suite = T("Dernier relevé à ", "Last reading at ") + heure(d.observed.at) + T(". Les nombres sont inconnus, pas à zéro.",". Numbers are unknown, not zero.");
      } else if (p) {
        texte = noms[p.kind] + " · " + motif(p);
        if (p.rovers) { suite = q(p.rovers.total,"rover","rover") + T(" sur ce trajet."," on this path."); }
        if (problemes.length > 1) { suite += T(" Et "," And ") + q(problemes.length - 1,"autre problème","other issue"); }
      } else if (d.rovers) {
        texte = T("Les corrections sortent.","Corrections come out.");
        suite = q(d.rovers.total, "rover", "rover") + T(" en ligne, ", " connected, ") + n(d.rovers.fixed) + T(" avec un fixe.", " with a fix.");
      } else { texte = etat; }
      var extra = p && !muet ? lien(p.kind) : "";
      if (d.bases && d.bases.silent && !muet) { extra += '<a class="li" href="bases.html">' + n(d.bases.silent) + (d.bases.silent === 1 ? T(" base muette"," silent base") : T(" bases muettes"," silent bases")) + "</a>"; }
      return '<div class="ver ' + couleur + '" role="' + (rouge ? "alert" : "status") + '">' +
        VR.ico(couleur === "ok" ? '<path d="M4 12l5 5L20 6"/>' : VR.I.alerte,{taille:26}) + "<p><b>" + texte + "</b><span>" + suite + "</span></p>" + extra + "</div>";
    }
    function barre(r) {
      if (!r || !r.total) { return ""; }
      var groupes = [["fixed","fix",T("fixe","fixed")],["float","flo",T("flottant","float")],
        ["other","aut",T("autre","other")],["unknown","inc",inc]];
      var valeurs = groupes.filter(function (g) { return Number.isInteger(r[g[0]]) && r[g[0]] > 0; });
      return '<span class="cbar" aria-hidden="true">' + valeurs.map(function (g) {
        return '<i class="' + g[1] + '" style="flex:' + r[g[0]] + '"></i>';
      }).join("") + '</span><span class="leg">' + valeurs.map(function (g) {
        return '<span><i class="' + g[1] + '"></i>' + n(r[g[0]]) + " " + g[2] + "</span>";
      }).join("") + "</span>";
    }
    function detail(l) {
      var m = l.detail || {}, cuts = m.cuts, c = m.content, manque = T("non mesuré","not measured");
      var contenu = manque, age = (l.rovers || {}).age_median_s;
      if (c && c.measured > 0) {
        contenu = "MSM7 · " + n(c.msm7) + " / MSM4 · " + n(c.msm4) + " / " + T("sans position","without position") + " · " + n(c.no_position);
      } else if (c && l.kind === "ssr") {
        contenu = [c.orbit && T("orbites","orbits"), c.clock && T("horloges","clocks"), c.bias && T("biais","biases")].filter(Boolean).join(", ") || manque;
      }
      var champs = [[T("Contenu","Content"),contenu]];
      if (l.kind === "ssr") {
        champs.push([T("Dernier calcul","Last computation"),heure(m.last_computed_at) +
          (Number.isFinite(m.ppp_bases) ? " · " + q(m.ppp_bases,"base","base") + " PPP" : "")]);
      }
      champs.push([T("Coupures, 24 h","Interruptions, 24 h"),cuts ? n(cuts.count) + " · " + duree(cuts.seconds) +
        T(" sur "," over ") + duree(cuts.covered_s) : manque], [T("Âge chez les rovers","Age at the rovers"),
        Number.isFinite(age) && !muet ? age.toLocaleString(lg) + " s" : inc]);
      return '<div class="det"><dl>' + champs.map(function (x) { return "<div><dt>" + x[0] + "</dt><dd>" + x[1] + "</dd></div>"; }).join("") +
        '</dl><div class="dl">' + lien(l.kind) + '<a class="li" href="sessions.html">' + T("Voir ces rovers","See these rovers") + "</a></div></div>";
    }
    function origine(l) {
      var f = l.from;
      if (!f || !Number.isInteger(f.count)) { return l.kind === "ssr" && statut(l) !== "unknown" ? "Ginan" : inc; }
      var titre = l.kind === "ssr" ? q(f.count,"fournisseur","provider") : q(f.count,"base","base");
      var note = "";
      if (l.kind === "near" && d.bases) {
        var exclues = Math.max(0,d.bases.total - f.count);
        note = exclues ? n(exclues) + T(" hors de NEAR"," outside NEAR") : T("toutes","all");
      } else if (Number.isInteger(f.ok)) {
        note = f.ok === f.count ? T("tous reçus","all received") : n(f.ok) + " / " + n(f.count);
      }
      if (Array.isArray(f.names) && f.names.length <= 3) { note += " · " + f.names.map(function (x) { return esc(String(x)); }).join(", "); }
      return "<b>" + titre + "</b><span>" + note + "</span>";
    }
    function ligne(l) {
      var k = l.kind, r = muet ? null : l.rovers, out = l.out || {}, active = ouvert === k;
      var s = statut(l), cassé = s === "broken", etape = ["hub","from","out"].includes(l.step) ? l.step : "hub";
      var fleche = '<span class="fl" aria-hidden="true"></span>';
      var sortie = Array.isArray(out.mountpoints) ? out.mountpoints.slice(0,2).map(function (x) { return esc(String(x)); }).join(" · ") :
        k === "dir" ? (muet ? "?" : q(out.count,"base","base")) : n(out.count) + T(" flux"," streams");
      var partiel = k === "tr" && out.ok > 0 && out.ok < out.count;
      var indication = partiel ? n(out.ok) + " / " + n(out.count) + T(" en service"," running") :
        cassé ? T("plus rien ne sort","nothing comes out") : s === "ok" ? T("en service","in service") : motif(l);
      var note = r && r.fallback > 0 ? T(" · dont "," · including ") + n(r.fallback) + T(" en repli"," on fallback") : "";
      return '<li class="nat k-' + k + (cassé ? " casse rupt-" + etape : "") + '"><div class="ligne">' +
        '<span class="cel de"><small>' + T("Vient de","Comes from") + "</small>" + origine(l) + "</span>" + fleche +
        '<a class="cel hub" href="' + pages[k] + '.html"><span class="nic">' + VR.ico(IC[k],{taille:22,trait:"1.9"}) +
        "</span><span><b>" + noms[k] + '</b><span class="' + (cassé ? "stop" : "") + '">' + motif(l) + "</span></span></a>" + fleche +
        '<span class="cel so"><small>' + T("Sort","Output") + '</small><b class="mp">' + (sortie || inc) + "</b>" +
        VR.point(cassé ? "err" : s === "ok" ? "ok" : s === "warn" ? "warn" : "mut",indication) + "</span>" + fleche +
        '<span class="cel ro"><small>Rovers</small><a class="nb" href="sessions.html"><b>' + (r ? n(r.total) : "?") + "</b> " +
        (r ? (r.total === 1 ? "rover" : "rovers") : inc) + note + "</a>" + barre(r) + '</span><button type="button" class="chb" data-k="' +
        k + '" aria-expanded="' + active + '" aria-label="' + T("Détails · ","Details · ") + noms[k] +
        '"><span class="ch" aria-hidden="true"></span></button></div>' + (active ? detail(l) : "") + "</li>";
    }
    var off = d.off.filter(visible), autre = !muet && d.rovers && d.rovers.other;
    return titre + verdict() + '<section class="p traj"><div class="cols" aria-hidden="true"><span>' +
      [T("D’où ça vient","Where it comes from"),T("Ce que le hub en fait","What the hub does"),T("Ce qui sort","What comes out"),T("Chez les rovers","At the rovers")].join("</span><span></span><span>") +
      '</span></div><ul class="tj">' + lignes.map(ligne).join("") + "</ul>" +
      (off.length ? '<div class="off"><span>' + T("Éteint","Off") + "</span>" + off.map(function (k) {
        return '<a href="' + pages[k] + '.html">' + VR.ico(IC[k],{taille:16}) + noms[k] + "</a>";
      }).join("") + "</div>" : "") + '<p class="nt">' + (autre ? '<a href="sessions.html">' + q(autre,"rover","rover") +
      T(" sur un autre point de montage"," on another mountpoint") + "</a> · " : "") +
      T("Chaque rover déclare son résultat. Un résultat est inconnu sans position ou si elle date de plus de 60 s.",
        "Rovers report their result. It is unknown if the position is missing or more than 60 s old.") + "</p></section>";
  }
  Vigie.page({
    onglet:"caster.html", sous:"flux.html", titre:{fr:"Corrections",en:"Corrections"}, intervalle:15000, partiel:true,
    charger:function (api) { return api("/api/v1/corrections").catch(function () { return {erreur:true}; }); },
    contenu:contenu,
    brancher:function (main,d,o) {
      VR.suivre(o);
      VR.brancherReessayer(main,o);
      main.querySelectorAll(".chb[data-k]").forEach(function (b) {
        b.onclick = function () {
          var k = b.dataset.k;
          ouvert = ouvert === k ? "" : k;
          o.rendre();
          var actuel = main.querySelector('[data-k="' + k + '"]');
          if (actuel) { actuel.focus({preventScroll:true}); }
        };
      });
    }
  });
})();
