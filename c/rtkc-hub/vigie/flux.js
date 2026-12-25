// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Flux de corrections. Page remplie avec les données du hub :
//   GET /api/v1/overview   bases du réseau (points de montage en service), sessions ouvertes par genre ;
//   GET /api/v1/vbs        point de montage du VBS, rovers servis en virtuel et rovers sur ce point,
//                          programme vbsd installé ou non (decide_available) ;
//   GET /api/v1/ssr        point de montage du SSR combiné, état de la combinaison, rovers et bases
//                          qui l'utilisent ; point de montage et état de Ginan (« en essai » seulement
//                          si le caster reçoit son flux : stream.live) ;
//   GET /api/v1/sessions?active=true&kind=client&mountpoint=<Ginan>  rovers sur le flux de Ginan.
// Rovers sur les bases réelles : rovers connectés moins ceux du VBS, du SSR et de Ginan. Le schéma
// « D'où viennent les corrections » décrit le hub lui-même (texte de l'interface, pas une donnée).
// Page nouvelle (aucune fonction reprise).
/* global Vigie, VR */
(function () {
  "use strict";
  var TXT = {
    fr: {
      titre: "Flux de corrections",
      phrase: "Tous les flux que le réseau peut servir aux rovers, d’où ils viennent et qui les utilise : bases réelles, station virtuelle, corrections satellites combinées et régionales.",
      bases: "Bases réelles", basesTxt: "Le rover choisit une base et reçoit ses mesures (RTK classique). Le plus simple, jusqu’à 20–30 km.",
      pm: function (n, x) { return x + (n > 1 ? " points de montage" : " point de montage"); },
      diffusent: function (n, x) { return n ? x + (n > 1 ? " diffusent" : " diffuse") : "aucune ne diffuse"; },
      vbs: "Station virtuelle", vbsTxt: "Une base calculée près du rover à partir des voisines. Repli sur la base la plus proche si besoin.",
      virtuel: function (x) { return x + " en virtuel"; },
      ssr: "SSR combiné", ssrTxt: "Orbites, horloges et biais de plusieurs fournisseurs, combinés. Pour le PPP des rovers et le contrôle des bases.",
      etatSsr: { publishing: "publié", combining: "en calcul", waiting: "en attente", error: "en erreur", disabled: "éteint" },
      ginan: "SSR régional (Ginan)", ginanTxt: "Horloges et biais calculés à partir de vos bases par Ginan, un programme installé à part.",
      essai: "en essai", erreur: "en erreur", eteint: "éteint", inconnu: "inconnu", sansDossier: "dossier non défini", pasEncore: "pas encore lancé", sansFlux: "allumé, flux absent", sansProg: "allumé, programme non installé",
      rovers: function (n, x) { return x + (n > 1 ? " rovers" : " rover"); },
      basesN: function (n, x) { return x + (n > 1 ? " bases" : " base"); },
      schema: "D’où viennent les corrections", pointille: "le trait pointillé : en essai",
      schemaAria: "Schéma : ", horsSchema: function (l) { return "Pas dessinés, car éteints, sans flux ou d’état inconnu sur ce hub : " + l + "."; },
      noeuds: { bases: "Bases", fournisseurs: "Fournisseurs SSR", caster: "Caster", vbs: "Service VBS", combinaison: "Combinaison SSR", ginan: "Ginan", rovers: "Rovers" }
    },
    en: {
      titre: "Correction streams",
      phrase: "Every stream the network can serve to rovers, where it comes from and who uses it: real bases, virtual station, combined and regional satellite corrections.",
      bases: "Real bases", basesTxt: "The rover picks a base and receives its measurements (classic RTK). The simplest, up to 20–30 km.",
      pm: function (n, x) { return x + (n === 1 ? " mountpoint" : " mountpoints"); },
      diffusent: function (n, x) { return n ? x + " broadcasting" : "none broadcasting"; },
      vbs: "Virtual station", vbsTxt: "A base computed near the rover from its neighbours. Falls back to the nearest base if needed.",
      virtuel: function (x) { return x + " virtual"; },
      ssr: "Combined SSR", ssrTxt: "Orbits, clocks and biases from several providers, combined. For rover PPP and for checking the bases.",
      etatSsr: { publishing: "published", combining: "computing", waiting: "waiting", error: "in error", disabled: "off" },
      ginan: "Regional SSR (Ginan)", ginanTxt: "Clocks and biases computed from your bases by Ginan, a program installed separately.",
      essai: "on trial", erreur: "in error", eteint: "off", inconnu: "unknown", sansDossier: "folder not set", pasEncore: "not run yet", sansFlux: "on, stream missing", sansProg: "on, program not installed",
      rovers: function (n, x) { return x + (n === 1 ? " rover" : " rovers"); },
      basesN: function (n, x) { return x + (n === 1 ? " base" : " bases"); },
      schema: "Where the corrections come from", pointille: "dashed line: on trial",
      schemaAria: "Diagram: ", horsSchema: function (l) { return "Not drawn, because off, without a stream or of unknown state on this hub: " + l + "."; },
      noeuds: { bases: "Bases", fournisseurs: "SSR providers", caster: "Caster", vbs: "VBS service", combinaison: "SSR combination", ginan: "Ginan", rovers: "Rovers" }
    }
  };
  // Schéma : nœuds (x, y du coin) et liaisons (de, vers, pointillé).
  var NOEUDS = { bases: [20, 50], fournisseurs: [20, 210], caster: [430, 50], vbs: [430, 130], combinaison: [430, 210], ginan: [230, 270], rovers: [830, 130] };
  var ORDRE = ["bases", "fournisseurs", "caster", "vbs", "combinaison", "ginan", "rovers"];
  var LIENS = [["bases", "caster"], ["bases", "vbs"], ["bases", "ginan"], ["fournisseurs", "combinaison"], ["ginan", "combinaison", true],
    ["caster", "rovers"], ["vbs", "rovers"], ["combinaison", "rovers"]];

  function somme(o) { return Object.keys(o || {}).reduce(function (s, k) { return s + (Number(o[k]) || 0); }, 0); }
  function f1(x) { return x.toFixed(1); }
  // Seulement ce qui publie sur ce hub : un nœud éteint, sans programme ou sans flux n'est pas dessiné, ni ses liaisons.
  function liens(on) { return LIENS.filter(function (l) { return on[l[0]] !== false && on[l[1]] !== false; }); }
  function schema(t, on) {
    var ls = liens(on), p = ls.map(function (l) {
      var a = NOEUDS[l[0]], b = NOEUDS[l[1]];
      var x1 = a[0] + 140, y1 = a[1] + 20, x2 = b[0], y2 = b[1] + 20, m = (x2 - x1) / 2;
      // Courbes : points de contrôle à mi-distance, décalés de 30.
      var c1 = x1 + m + 30, c2 = x2 - m - 30;
      return '<path d="M' + x1 + " " + y1 + "C" + f1(c1) + " " + y1 + " " + f1(c2) + " " + y2 + " " + x2 + " " + y2 +
        '" fill="none" stroke-opacity=".6" stroke-width="2"' + (l[2] ? ' stroke-dasharray="6 5"' : "") + ' style="stroke:var(--ink2)"/>';
    }).join("");
    var r = ORDRE.filter(function (k) { return on[k] !== false; }).map(function (k) {
      var n = NOEUDS[k];
      return '<rect x="' + n[0] + '" y="' + n[1] + '" width="140" height="40" rx="10" style="fill:var(--p2);stroke:var(--line)"/><text x="' + (n[0] + 70) +
        '" y="' + (n[1] + 25) + '" text-anchor="middle" font-family="Verdana,Geneva,DejaVu Sans,sans-serif" font-size="14" font-weight="600" style="fill:var(--ink)">' + t.noeuds[k] + "</text>";
    }).join("");
    // Hauteur du dessin : jusqu'au nœud le plus bas, sans grand vide quand presque tout est éteint.
    var haut = 10 + ORDRE.reduce(function (h, k) { return on[k] !== false ? Math.max(h, NOEUDS[k][1] + 40) : h; }, 0);
    return '<svg role="img" aria-label="' + t.schemaAria + ls.map(function (l) { return t.noeuds[l[0]] + " → " + t.noeuds[l[1]]; }).join(", ") + '" viewBox="0 0 1000 ' + haut + '" style="width:100%;height:auto;display:block">' + p + r + "</svg>";
  }
  function schemaTel(t, on) {
    return liens(on).map(function (l) { return '<div style="padding:8px 0;border-top:1px solid var(--line);font-size:13.5px">' + t.noeuds[l[0]] + " → " + t.noeuds[l[1]] + "</div>"; }).join("");
  }
  function carte(href, icone, titre, pm, texte, etat, usagers) {
    return '<a href="' + href + '" class="p c3" style="display:flex;flex-direction:column;gap:10px;color:var(--ink)"><span style="display:flex;align-items:center;gap:10px;color:var(--mut)">' +
      VR.ico(VR.I[icone]) + '<span style="' + VR.POLICE_TITRE + ';font-size:17px;font-weight:600;color:var(--ink)">' + titre + '</span></span><span style="' + VR.MONO +
      ';font-size:14px">' + pm + '</span><span style="font-size:13.5px;line-height:1.5;color:var(--ink2);flex:1">' + texte +
      '</span><span style="display:flex;flex-wrap:wrap;justify-content:space-between;gap:4px 10px;align-items:center">' + etat + '<span style="' + VR.MONO + ';font-size:13px;white-space:nowrap">' + usagers + "</span></span></a>";
  }

  Vigie.page({
    onglet: "caster.html", sous: "flux.html",
    titre: { fr: "Flux de corrections", en: "Correction streams" },
    intervalle: 15000,
    eteints: function (d) { return d ? VR.eteints(d.vbs) : null; },
    charger: function (api) {
      return Promise.all([VR.lire(api, "/api/v1/overview"), VR.lire(api, "/api/v1/vbs"), VR.lire(api, "/api/v1/ssr")]).then(function (r) {
        var ssr = r[2], gmp = ssr && ssr.config && ssr.config.ginan_mountpoint;
        var g = gmp ? VR.lire(api, "/api/v1/sessions?active=true&kind=client&mountpoint=" + encodeURIComponent(gmp) + "&limit=5000") : Promise.resolve(null);
        return g.then(function (gs) { return { ov: r[0], vbs: r[1], ssr: ssr, ginanRovers: Array.isArray(gs) ? gs.length : null }; });
      });
    },
    contenu: function (lg, d, o) {
      var t = TXT[lg], esc = o.esc, nb = function (n) { return esc(VR.nombre(n, lg)); };
      var ov = d.ov || {}, so = ov.sessions_open || {}, vbs = d.vbs, ssr = d.ssr;
      var cfg = ssr && ssr.config;
      // Bases réelles : points de montage en service, sources qui diffusent, rovers servis par une base réelle.
      var pm = d.ov && ov.bases_by_state ? Number(ov.bases_by_state.active) || 0 : null;
      var diff = d.ov ? (Number(so.source) || 0) + (Number(so.source_fetcher) || 0) : null;
      // Aucune base inscrite (les archivées ne comptent pas) : rien ne diffuse, et c'est normal.
      var inscrites = somme(ov.bases_by_state) - (Number((ov.bases_by_state || {}).archived) || 0);
      var clients = d.ov ? Number(so.client) || 0 : null;
      var surVbs = vbs && vbs.sessions ? Number(vbs.sessions.rovers_on_mountpoint) || 0 : 0;
      var surSsr = ssr && ssr.consumers ? Number(ssr.consumers.sessions) || 0 : 0;
      var surGinan = d.ginanRovers || 0;
      var reels = clients === null ? null : Math.max(0, clients - surVbs - surSsr - surGinan);
      var cartes = carte("bases.html", "base", t.bases, pm === null ? "—" : t.pm(pm, nb(pm)), t.basesTxt,
        diff === null ? VR.point("warn", t.inconnu) : VR.point(diff ? "ok" : inscrites ? "warn" : "mut", t.diffusent(diff, nb(diff))),
        reels === null ? "—" : t.rovers(reels, nb(reels)));
      cartes += carte("vbs.html", "vbs", t.vbs, vbs ? esc(vbs.mountpoint) : "—", t.vbsTxt,
        !vbs ? VR.point("warn", t.inconnu) : vbs.enabled && vbs.decide_available === false ? VR.point("warn", t.sansProg) : vbs.enabled ? VR.point("ok", t.virtuel(nb(Number(vbs.sessions && vbs.sessions.rovers_vbs) || 0))) : VR.point("mut", t.eteint),
        vbs ? t.rovers(surVbs, nb(surVbs)) : "—");
      var st = ssr && ssr.state && ssr.state.status;
      var etatSsr = !ssr ? VR.point("warn", t.inconnu) : !cfg.enabled ? VR.point("mut", t.etatSsr.disabled) :
        VR.point(st === "publishing" || st === "combining" ? "ok" : st === "error" ? "err" : "warn", esc(t.etatSsr[st] || st || t.inconnu));
      var ppp = ssr && ssr.consumers ? Number(ssr.consumers.ppp_bases) || 0 : 0;
      cartes += carte("ssr.html", "caster", t.ssr, cfg ? esc(cfg.output_mountpoint) : "—", t.ssrTxt, etatSsr,
        ssr ? t.rovers(surSsr, nb(surSsr)) + " · " + t.basesN(ppp, nb(ppp)) : "—");
      var gst = ssr && ssr.ginan && ssr.ginan.status, gflux = !!(cfg && cfg.ginan_enabled && ssr.ginan && ssr.ginan.stream && ssr.ginan.stream.live === true);
      // « written » et « unchanged » disent seulement que le hub a écrit la configuration de Ginan : « en essai »
      // demande en plus que le caster reçoive son flux (stream.live).
      var etatGinan = !ssr ? VR.point("warn", t.inconnu) : !cfg.ginan_enabled || gst === "disabled" ? VR.point("mut", t.eteint) :
        gst === "error" ? VR.point("err", t.erreur) : gst === "written" || gst === "unchanged" ? (gflux ? VR.point("ok", t.essai) : VR.point("warn", t.sansFlux)) :
        gst === "no_dir" ? VR.point("warn", t.sansDossier) : !gst ? VR.point("warn", t.pasEncore) : VR.point("warn", t.inconnu);
      cartes += carte("ginan.html", "puce", t.ginan, cfg ? esc(cfg.ginan_mountpoint || "—") : "—", t.ginanTxt, etatGinan,
        d.ginanRovers === null ? "—" : t.rovers(surGinan, nb(surGinan)));
      var on = { vbs: !!(vbs && vbs.enabled && vbs.decide_available !== false), combinaison: !!(cfg && cfg.enabled && (st === "publishing" || st === "combining")), ginan: gflux };
      on.fournisseurs = on.combinaison;
      var hors = ["vbs", "combinaison", "ginan"].filter(function (k) { return !on[k]; }).map(function (k) { return t.noeuds[k]; });
      return VR.ph(t.titre, t.phrase, "") + '<div class="g">' + cartes + '<section class="p c12">' + VR.tete("courbe", t.schema, !VR.tel() && liens(on).some(function (l) { return l[2]; }) ? t.pointille : null) +
        (VR.tel() ? schemaTel(t, on) : schema(t, on)) + (hors.length ? '<p data-flux="hors" style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t.horsSchema(hors.join(", ")) + "</p>" : "") + "</section></div>";
    },
    brancher: function (main, d, o) {
      VR.suivre(o);
    }
  });
})();
