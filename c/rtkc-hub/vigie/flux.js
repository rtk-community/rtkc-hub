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
    function q(x, fr, eng) { return n(x) + " " + T(fr,eng) + (x === 1 || (!en && x === 0) ? "" : "s"); }
    function duree(s) {
      if (!Number.isFinite(s) || s < 0) { return inc; }
      if (s >= 172800) { return q(Math.floor(s / 86400),"jour","day"); }
      if (s < 3600) { return s < 60 ? n(Math.floor(s)) + " s" : n(Math.floor(s / 60)) + " min"; }
      var m = Math.floor(s / 60) % 60;
      return n(Math.floor(s / 3600)) + " h" + (m ? " " + String(m).padStart(2,"0") + " min" : "");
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
    function visible(k) { return Object.hasOwn(pages,k) && (k !== "vbsp" || (equipe && VigieMenus.vbsPlus)); }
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
        ['<circle cx="12" cy="7" r="4"/><path d="M4 21v-2a8 7 0 0 1 16 0v2"/>',T("Vos rovers","Your rovers"),T("Fixe, flottant ou inconnu.","Fixed, float or unknown.")]];
      titre += '<section class="p neuf"><h2>' + T("Reliez une première base","Link a first base") + "</h2><p>" +
        T("Les corrections suivront ce chemin. Rien d’autre à régler pour commencer.","Corrections will follow this path. Nothing else to set to begin.") +
        "</p><ol>" + pas.map(function (p,i) { return '<li class="e' + i + '"><span class="pi">' + VR.ico(p[0],{taille:26}) + "</span><b>" + p[1] + "</b><span>" + p[2] + "</span></li>"; }).join("") +
        "</ol>" + (equipe ? '<a class="gros" href="acces-stations.html">' + VR.ico(VR.I.plus,{taille:18}) + T("Relier une base","Link a base") + "</a>" : "") + "</section>";
      if (lignes.every(function (l) { return ["near","dir"].includes(l.kind); })) { return titre; }
    }
    function attend(l) { return neuf && (l.kind === "near" || l.kind === "dir"); }
    function part(l) { return l.kind === "tr" && l.out && l.out.ok > 0 && l.out.ok < l.out.count; }
    function nombreFlux(l) { return n(l.out.ok) + T(" flux sur ", " of ") + n(l.out.count) + T("", " streams"); }
    var problemes = lignes.filter(function (l) { return !attend(l) && statut(l) !== "ok" && l.cause !== "bases_some_silent"; });
    problemes.sort(function (a,b) {
      return Number(statut(b) === "broken") - Number(statut(a) === "broken") || ((b.rovers || {}).total || 0) - ((a.rovers || {}).total || 0);
    });
    var p = problemes[0], rouge = p && statut(p) === "broken";
    if (ouvert === null) { ouvert = rouge ? p.kind : ""; }
    function verdict() {
      var texte, suite = "", couleur = rouge ? "err" : p || muet || !d.rovers ? "warn" : "ok";
      if (neuf && !p) { return ""; }
      if (muet) {
        couleur = "warn";
        texte = T("Le caster ne répond plus.","The caster no longer answers.");
        suite = d.observed.at && Number.isFinite(Date.parse(d.observed.at)) ?
          T("Dernier relevé à ", "Last reading at ") + heure(d.observed.at) + ". " : "";
        suite += T("Les nombres sont inconnus, pas à zéro.","Numbers are unknown, not zero.");
      } else if (p) {
        var cause = motif(p);
        texte = (p.kind === "ssr" ? "SSR" : noms[p.kind]) + T(" : ",": ") + cause.charAt(0).toLowerCase() + cause.slice(1) + ".";
        if (p.kind === "near" && cause.startsWith("NEAR")) { texte = cause + "."; }
        if (p.kind === "tr" && p.out && Number.isInteger(p.out.ok) && rouge) {
          texte = "Transformations" + T(" : ",": ") + (part(p) ? nombreFlux(p) + T(" sortent."," are running.") :
            n(p.out.count) + T(" flux ne sortent plus."," streams stopped."));
        }
        if (!rouge) { texte = T("Une correction est à surveiller : ","One correction needs attention: ") + texte; }
        if (rouge && p.rovers && p.rovers.total) {
          suite = q(p.rovers.total,"rover","rover") + (p.rovers.total === 1 ?
            T(" attend cette correction."," is waiting for this correction.") : T(" attendent cette correction."," are waiting for this correction."));
        }
        if (problemes.length > 1) { suite += T(" et "," and ") + q(problemes.length - 1,"autre problème","other issue"); }
        else if (rouge && lignes.length > 1) { suite += T(" Les autres corrections sortent."," Other corrections are running."); }
      } else if (d.rovers) {
        texte = T("Les corrections sortent.","Corrections come out.");
        suite = q(d.rovers.total, "rover", "rover") + T(" en ligne, ", " connected, ") + n(d.rovers.fixed) + T(" avec un fixe.", " with a fix.");
      } else { texte = etat; }
      var extra = p && !muet ? rouge ? '<a class="gros" href="' + pages[p.kind] + '.html">' + liens[p.kind] + "</a>" : lien(p.kind) : "";
      if (d.bases && d.bases.silent && !muet) { extra += '<a class="li" href="bases.html">' + n(d.bases.silent) + (d.bases.silent === 1 ? T(" base muette"," silent base") : T(" bases muettes"," silent bases")) + VR.ico(VR.I.fleche,{taille:15}) + "</a>"; }
      return '<div class="ver ' + couleur + '" role="' + (couleur === "err" ? "alert" : "status") + '">' +
        VR.ico(couleur === "ok" ? VR.I.coche : couleur === "err" ?
          '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.8V8.2zM9 9l6 6M15 9l-6 6"/>' : VR.I.alerte,{taille:26,trait:"2"}) + "<p><b>" + texte + "</b><span>" + suite + "</span></p>" + extra + "</div>";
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
      var m = l.detail || {}, cuts = m.cuts, c = m.content, manque = T("non relevé","not recorded");
      var contenu = manque, age = (l.rovers || {}).age_median_s;
      if (c && c.measured > 0) {
        contenu = [c.msm7 && "MSM7 : " + q(c.msm7,"base","base"), c.msm4 && "MSM4 : " + n(c.msm4),
          c.no_position === 0 ? T("position de l’antenne : toutes","antenna position: all") :
          c.no_position && T("sans position : ","without position: ") + n(c.no_position)].filter(Boolean).join(" · ") || manque;
      } else if (c && l.kind === "ssr") {
        contenu = [c.orbit && T("orbites","orbits"), c.clock && T("horloges","clocks"), c.bias && T("biais","biases")].filter(Boolean).join(", ") || manque;
      }
      var champs = [[T("Contenu","Content"),contenu]];
      if (l.kind === "ssr") {
        champs.push([T("Dernier calcul","Last computation"),heure(m.last_computed_at) +
          (Number.isFinite(m.ppp_bases) ? " · " + q(m.ppp_bases,"base","base") + " PPP" : "")]);
      }
      champs.push([T("Coupures, 24 h","Interruptions, 24 h"),cuts ? n(cuts.count) + " · " + duree(cuts.seconds) +
        (cuts.covered_s > 82800 ? "" : T(" · mesuré sur "," · measured over ") + duree(cuts.covered_s)) : T("non mesurées","not measured")], [T("Âge chez les rovers","Age at the rovers"),
        Number.isFinite(age) && !muet ? age.toLocaleString(lg) + " s" : inc]);
      return '<div class="det"><dl>' + champs.map(function (x) { return "<div><dt>" + x[0] + "</dt><dd>" + x[1] + "</dd></div>"; }).join("") +
        '</dl><div class="dl">' + lien(l.kind) + '<a class="li" href="sessions.html">' + T("Voir ces rovers","See these rovers") + "</a></div></div>";
    }
    function origine(l) {
      var f = l.from, k = l.kind, type = "ok", note, titre;
      if (attend(l)) { return "<b>" + q(0,"base","base") + "</b>"; }
      if (!f || !Number.isInteger(f.count)) { return VR.point("mut",inc); }
      var nomsCourts = Array.isArray(f.names) && f.names.length && f.names.length <= 3 ?
        f.names.map(function (x) { return esc(String(x)); }).join(", ") : "";
      var manque = Number.isInteger(f.ok) ? f.count - f.ok : null;
      titre = k === "ssr" ? q(f.count,"fournisseur","provider") : q(f.count,"base","base");
      if (k === "near") {
        var exclues = d.bases && d.bases.total - f.count;
        if (!Number.isFinite(exclues)) { type = "mut"; note = inc; }
        else if (exclues > 0) { type = "mut"; note = n(exclues) + T(" hors de NEAR"," outside NEAR"); }
        else { note = nomsCourts || T("toutes","all"); }
      } else if (k === "vbs" || k === "vbsp") { note = T("retenues","selected"); }
      else if (manque === null) { type = "mut"; note = inc; }
      else {
        if (k === "dir") { titre = q(f.ok,"base","base") + T(f.ok > 1 ? " reçues" : " reçue"," received"); }
        if (manque) {
          type = "warn";
          note = n(manque) + (k === "ssr" ? T(manque === 1 ? " manque" : " manquent"," missing") :
            T(manque === 1 ? " muette" : " muettes"," silent"));
        } else { note = k === "ssr" ? T("tous reçus","all received") : k === "tr" ? T("reçues","received") : nomsCourts || T("toutes","all"); }
      }
      return "<b>" + titre + "</b>" + VR.point(type,note);
    }
    function ligne(l) {
      var k = l.kind, r = muet ? null : l.rovers, out = l.out || {}, active = ouvert === k;
      var s = attend(l) ? "mut" : l.cause === "bases_some_silent" && !muet ? "ok" : statut(l), cassé = s === "broken", etape = ["hub","from","out"].includes(l.step) ? l.step : "hub";
      var fleche = '<span class="fl" aria-hidden="true"></span>';
      var sortie = Array.isArray(out.mountpoints) ? out.mountpoints.slice(0,2).map(function (x) { return esc(String(x)); }).join(" · ") :
        k === "dir" ? (muet ? "?" : q(out.count,"base","base")) : n(out.count) + T(" flux"," streams");
      var partiel = part(l);
      var age = (Date.parse(d.at) - Date.parse((l.detail || {}).last_computed_at)) / 1000;
      var indication = attend(l) ? T("Il attend une base.","It waits for a base.") : partiel ? nombreFlux(l) :
        cassé ? T("plus rien ne sort","nothing comes out") : s !== "ok" ? motif(l) :
        k === "ssr" && age >= 0 ? T("calcul il y a ","computed ") + duree(age) + T(""," ago") : T("en service","in service");
      var raison = attend(l) || s === "ok" ? sous[k] : l.cause === "ssr_no_computation" ? T("rien depuis ","nothing for ") + duree(l.since_s) : motif(l);
      if (cassé) { raison = VR.ico('<path d="M6 6l12 12M18 6 6 18"/>',{taille:14,trait:"3"}) + raison; }
      var note = r && r.fallback > 0 ? T(" · dont "," · including ") + n(r.fallback) + T(" en repli"," on fallback") : "";
      return '<li class="nat k-' + k + (cassé ? partiel ? " rupture-partielle" : " casse rupt-" + etape : "") + '"><div class="ligne">' +
        '<span class="cel de"><small>' + T("Vient de","Comes from") + "</small>" + origine(l) + "</span>" + fleche +
        '<a class="cel hub" href="' + pages[k] + '.html"><span class="nic">' + VR.ico(IC[k],{taille:22,trait:"1.9"}) +
        "</span><span><b>" + noms[k] + '</b><span class="' + (cassé ? "stop" : "") + '">' + raison + "</span></span></a>" + fleche +
        '<span class="cel so"><small>' + T("Sort","Output") + '</small><b' + (Array.isArray(out.mountpoints) ? ' class="mp"' : '') + '>' + (sortie || inc) + "</b>" +
        VR.point(cassé ? "mut" : s === "ok" ? "ok" : s === "warn" ? "warn" : "mut",indication) + "</span>" + fleche +
        '<span class="cel ro"><small>Rovers</small><a class="nb" href="sessions.html"><b>' + (r ? n(r.total) : "?") + "</b> " +
        (r ? (r.total === 1 || (!en && !r.total) ? "rover" : "rovers") : inc) + note + "</a>" + barre(r) + '</span><button type="button" class="chb" data-k="' +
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
