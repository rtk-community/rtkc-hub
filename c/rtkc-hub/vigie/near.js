// SPDX-License-Identifier: AGPL-3.0-or-later
/* global Vigie, VR, VigieMenus */
var Near = (function () {
  "use strict";
  var esc = VR.esc, limite = 50;
  var mots = {fr:{
      virt: "Points de montage virtuels", virtTxt: "NEAR : la base la plus proche du rover ; NEAR4 : la même en MSM4 ; VBS : station virtuelle.",
      virtAttente: "Premier relevé du caster en cours (toutes les 5 s).",
      virtAbsent: "Non disponible avec ce caster : il ne donne pas l’état des points virtuels.",
      virtErreur: function (e) { return "Relevé impossible : " + e + "."; },
      virtCols: ["Point de montage", "Type", "Sourcetable", "Rovers"], publie: "publié", nonPublie: "non publié",
      roversVirt: "Rovers sur les points virtuels", roversCols: ["N°", "Point de montage", "Servi par", "Base", "Distance", "Bascules", "Compte"],
      servi: { base: "base", vbs: "VBS", none: "aucune" }, aucunVirt: "Aucun point de montage virtuel.", aucunRover: "Aucun rover connecté sur un point virtuel.",
  }, en:{
      virt: "Virtual mountpoints", virtTxt: "NEAR: the base nearest the rover; NEAR4: the same in MSM4; VBS: virtual station.",
      virtAttente: "First reading of the caster under way (every 5 s).",
      virtAbsent: "Not available with this caster: it does not report its virtual mountpoints.",
      virtErreur: function (e) { return "Reading failed: " + e + "."; },
      virtCols: ["Mountpoint", "Type", "Sourcetable", "Rovers"], publie: "published", nonPublie: "not published",
      roversVirt: "Rovers on virtual mountpoints", roversCols: ["No.", "Mountpoint", "Served by", "Base", "Distance", "Switches", "Account"],
      servi: { base: "base", vbs: "VBS", none: "none" }, aucunVirt: "No virtual mountpoint.", aucunRover: "No rover connected to a virtual mountpoint.",
  }};
  function note(t) { return '<p class="nt">' + t + "</p>"; }
  function tableau(cols, rangs, min) {
    return '<div class="tbl"><table style="min-width:' + (min || 600) + 'px"><thead><tr>' + cols.map(function (c) { return "<th>" + c + "</th>"; }).join("") + "</tr></thead><tbody>" +
      rangs.map(function (r) { return "<tr>" + r.map(function (c, i) { return i === 0 ? '<td class="m">' + c + "</td>" : "<td>" + c + "</td>"; }).join("") + "</tr>"; }).join("") + "</tbody></table></div>";
  }
  function panneau(c, icone, titre, droite, corps) { return '<section class="p c' + c + '">' + VR.tete(icone, titre, droite) + corps + "</section>"; }
  function virtuels(lg, t, v, o) {
    var esc = VR.esc;
    if (v === undefined) { return panneau(12, "vbs", t.virt, null, VR.vide("vide", t.virtAttente, t.virtTxt)); }
    if (v === null) { return panneau(12, "vbs", t.virt, null, VR.inconnu(lg, t.virtTxt)); }
    if (v.state === "pending") { return panneau(12, "vbs", t.virt, null, VR.vide("vide", t.virtAttente, t.virtTxt)); }
    if (v.state === "absent") { return panneau(12, "vbs", t.virt, null, VR.vide("coupe", t.virtAbsent, t.virtTxt)); }
    var mps = Array.isArray(v.mountpoints) ? v.mountpoints : null, rov = Array.isArray(v.rovers) ? v.rovers : [];
    var err = v.state === "error" ? VR.message("warn", t.virtErreur(v.error || "?")) : "";
    if (err || !mps) { return err + panneau(12, "vbs", t.virt, null, VR.inconnu(lg, t.virtTxt)); }
    var h = err + panneau(12, "vbs", t.virt, esc(VR.nombre(v.mountpoints_total, lg)), note(t.virtTxt) + (mps.length ? tableau(t.virtCols, mps.slice(0,limite).map(function (m) {
      var msm4 = m.rtcm_filter && (m.rtcm_filter.convert || []).some(function (c) { return c.conversion === "msm7_4"; });
      return [esc(m.name), m.type === "near" ? "NEAR" + (msm4 ? "4" : "") : m.type === "vbs" ? "VBS" : esc(m.type), m.in_sourcetable ? t.publie : t.nonPublie, esc(VR.nombre(m.rovers, lg))];
    }), 560) : VR.vide("vide", VR.VIDE_TXT[lg].rien, t.aucunVirt)));
    h += panneau(12, "caster", t.roversVirt, esc(VR.nombre(v.rovers_total, lg)), rov.length ? tableau(t.roversCols, rov.slice(0,limite).map(function (r) {
      return [esc(r.id), esc(r.mountpoint), VR.point(r.served_by === "none" ? "warn" : "ok", esc(t.servi[r.served_by] || r.served_by)), esc(r.base || "—"),
        typeof r.distance_km === "number" ? esc(VR.nombre(r.distance_km, lg, 1)) + " km" : "—", esc(VR.nombre(r.switches, lg)), esc(r.user || "—")];
    }), 760) : VR.vide("vide", VR.VIDE_TXT[lg].rien, t.aucunRover));
    return h + (Math.max(rov.length, mps.length) > limite ? VR.bouton(lg === "en" ? "Show more" : "Afficher plus", {attrs:' id="near-suite"'}) : "");
  }

  var motifsBases = {
    emergency_stop: ["Arrêt d’urgence", "Emergency stop"],
    ppp_rtk: ["Montage PPP-RTK", "PPP-RTK mountpoint"],
    not_in_sourcetable: ["Absente de la table des sources", "Missing from the sourcetable"],
    virtual_line: ["Montage virtuel", "Virtual mountpoint"],
    no_near: ["Retirée de NEAR", "Removed from NEAR"],
    ssr: ["Flux SSR", "SSR stream"],
    no_position: ["Position illisible pour le caster", "Position unreadable by the caster"]
  };

  function diagnosticPermis(role) { return role === "admin" || role === "operator"; }

  function chargerCatalogue(api) {
    return VR.lire(api, "/api/v1/bases-compact").then(function (c) {
      if (c && c.grand === true && Array.isArray(c.lignes) && Array.isArray(c.champs)) {
        return Vigie.basesCompactes(c).bases;
      }
      return VR.lire(api, "/api/v1/bases?limit=2000");
    }).then(function (r) {
      if (!r || !Array.isArray(r.items)) { return null; }
      return { partiel: !Number.isFinite(r.total) || r.total > r.items.length,
        bases: r.items.filter(function (b) { return b && typeof b.mountpoint === "string" && b.mountpoint && b.state !== "archived"; })
          .map(function (b) { return { mountpoint:b.mountpoint, lat:b.lat, lon:b.lon }; }) };
    });
  }

  function aPosition(b) {
    return b && Number.isFinite(b.lat) && Number.isFinite(b.lon) && Math.abs(b.lat) <= 90 && Math.abs(b.lon) <= 180;
  }

  function distance(a, b) {
    var rad = Math.PI / 180;
    var x = Math.sin((b.lat - a.lat) * rad / 2), y = Math.sin((b.lon - a.lon) * rad / 2);
    var h = x * x + Math.cos(a.lat * rad) * Math.cos(b.lat * rad) * y * y;
    return 12742 * Math.asin(Math.sqrt(Math.max(0, Math.min(1, h))));
  }

  function ordre(a, b) { return a < b ? -1 : a > b ? 1 : 0; }

  function diagnosticBases(T, lg, observations, near, etat) {
    if (!observations) { return note(T("Lecture des bases en cours…", "Reading base data…")); }
    var catalogue = observations.catalogue, releve = observations.releve;
    var frais = releve && releve.state === "ok" && Array.isArray(releve.bases) &&
      near && near.state === "ok" && typeof releve.at === "string" && !!releve.at && releve.at === near.at;
    var bases = catalogue ? catalogue.bases : [];
    var parNom = new Map(bases.map(function (b) { return [b.mountpoint, b]; }));
    var constats = new Map(frais ? releve.bases
      .filter(function (b) { return b && typeof b.mountpoint === "string" && b.mountpoint; })
      .map(function (b) { return [b.mountpoint, b]; }) : []);
    var reperes = bases.filter(aPosition).sort(function (a, b) { return ordre(a.mountpoint, b.mountpoint); });
    var repere = parNom.get(etat.repere);
    if (!aPosition(repere)) { repere = null; }
    var h = note(T("Distances à vol d’oiseau calculées avec les positions du catalogue du hub. Le choix en service dépend aussi de la position du rover, de ses droits et de la marge de changement de base.",
      "Approximate distances use the hub catalogue coordinates. A live selection also depends on the rover position, permissions and base switching margin."));
    if (!frais) {
      h += VR.message("warn", T("Admissibilité inconnue : relevé du caster indisponible, périmé ou en cours d’actualisation.",
        "Eligibility unknown: the caster snapshot is unavailable, stale or being updated."));
    } else if (releve.truncated || (Number.isFinite(releve.bases_total) && releve.bases_total > releve.bases.length)) {
      h += VR.message("warn", T("Relevé partiel du caster. Des candidates peuvent manquer.", "Partial caster snapshot. Some eligible bases may be missing."));
    }
    if (near && near.pending) {
      h += note(T("Un réglage attend encore son application par le caster.", "A setting is still waiting to be applied by the caster."));
    }
    if (near && near.enabled === false) {
      h += note(T("NEAR est éteint. Ce classement décrit les alternatives du relevé.", "NEAR is off. This ranking describes alternatives in the snapshot."));
    }
    if (!catalogue || catalogue.partiel) {
      h += VR.message("warn", !catalogue ?
        T("Catalogue des bases indisponible. Les distances restent inconnues.", "Base catalogue unavailable. Distances are unknown.") :
        T("Catalogue des bases partiel. Certaines positions peuvent manquer.", "Partial base catalogue. Some coordinates may be missing."));
    }
    h += '<div class="act"><label for="near-repere">' + T("Base de référence", "Reference base") +
      ' <select id="near-repere"' + (reperes.length ? "" : " disabled") + '><option value="">' +
      (reperes.length ? T("Choisir une base", "Choose a base") : T("Aucune position exploitable", "No usable coordinates")) + "</option>" +
      reperes.map(function (b) { return '<option value="' + esc(b.mountpoint) + '"' +
        (repere && b.mountpoint === repere.mountpoint ? " selected" : "") + ">" + esc(b.mountpoint) + "</option>"; }).join("") + "</select></label>" +
      '<label for="near-filtre-bases">' + T("Admissibilité", "Eligibility") + ' <select id="near-filtre-bases">' +
      [["toutes", T("Toutes", "All")], ["oui", T("Candidates", "Eligible")], ["non", T("Écartées", "Excluded")],
        ["inconnue", T("Inconnue", "Unknown")]].map(function (a) {
        return '<option value="' + a[0] + '"' + (etat.filtre === a[0] ? " selected" : "") + ">" + a[1] + "</option>";
      }).join("") + "</select></label></div>";
    if (!repere && etat.repere) {
      h += note(T("La base de référence n’a plus de position exploitable dans ce catalogue.", "The reference base no longer has usable coordinates in this catalogue."));
    }
    var noms = new Set([].concat(Array.from(parNom.keys()), Array.from(constats.keys())));
    if (repere) { noms.delete(repere.mountpoint); }
    var lignes = Array.from(noms, function (nom) {
      var base = parNom.get(nom), constat = constats.get(nom);
      var statut = constat && constat.near_candidate === true ? "oui" : constat && constat.near_candidate === false ? "non" : "inconnue";
      return { nom:nom, statut:statut, motif:constat && constat.exclusion,
        km:repere && statut === "oui" && aPosition(base) ? distance(repere, base) : null,
        sansPosition:statut === "oui" && !aPosition(base) };
    });
    var groupes = { oui:0, non:1, inconnue:2 }, rang = 0;
    lignes.sort(function (a, b) {
      return groupes[a.statut] - groupes[b.statut] || ordre(a.km ?? Infinity, b.km ?? Infinity) || ordre(a.nom, b.nom);
    });
    lignes.forEach(function (b) { b.rang = b.km === null ? null : ++rang; });
    if (repere && frais && !rang) { h += note(T("Aucune alternative ne peut être classée avec ce relevé.", "No alternative can be ranked using this snapshot.")); }
    lignes = lignes.filter(function (b) { return etat.filtre === "toutes" || b.statut === etat.filtre; });
    if (!lignes.length) { return h + note(T("Aucun montage dans cette liste.", "No mountpoints in this list.")); }
    h += tableau([T("Base", "Base"), T("Rang", "Rank"), T("Distance", "Distance"), T("Admissibilité", "Eligibility"), T("Motif", "Reason")],
      lignes.slice(0, etat.limite).map(function (b) {
        var motif = "—", statut = VR.point("ok", T("Candidate", "Eligible"));
        if (b.statut === "non") {
          statut = VR.point("mut", T("Écartée", "Excluded"));
          var connu = Object.hasOwn(motifsBases, b.motif) ? motifsBases[b.motif] : null;
          motif = connu ? T(connu[0], connu[1]) : T("Motif inconnu", "Unknown reason");
        } else if (b.statut === "inconnue") {
          statut = VR.point("warn", T("Inconnue", "Unknown"));
          motif = T("Aucun état récent pour cette base", "No recent status for this base");
        } else if (b.sansPosition) {
          motif = T("Position indisponible dans le catalogue", "Coordinates unavailable in the catalogue");
        }
        return [esc(b.nom), b.rang === null ? "—" : esc(VR.nombre(b.rang, lg)),
          b.km === null ? "—" : esc(VR.nombre(b.km, lg, 1)) + " km", statut, motif];
      }), 610);
    return h + (lignes.length > etat.limite ? VR.bouton(T("Afficher plus de bases", "Show more bases"), {attrs:' id="near-bases-suite"'}) : "");
  }

  function exemple(T) {
    var dessin = '<svg class="des" viewBox="0 0 420 150" role="img" aria-label="' + T("Le rover reçoit la base la plus proche", "The rover receives the nearest base") + '"><line x1="70" y1="104" x2="180" y2="104" class="dl1"/><line x1="180" y1="104" x2="350" y2="104" class="dl2"/>' +
      [[70, T("base servie", "served base"), 1], [350, T("autre base", "other base"), 0]].map(function (b) { return '<g class="' + (b[2] ? "bo" : "bn") + '"><circle cx="' + b[0] + '" cy="104" r="17"/><path d="M' + b[0] + " 113v-13M" + (b[0] - 5) + " 96a7 7 0 0 1 10 0M" + (b[0] - 5) + ' 113h10"/><text x="' + b[0] + '" y="142" text-anchor="middle">' + b[1] + "</text></g>"; }).join("") +
      '<g class="rv"><path d="M180 94l11 20h-22z"/><text x="180" y="76" text-anchor="middle">rover</text></g><text x="125" y="95" text-anchor="middle" class="km">8 km</text><text x="268" y="95" text-anchor="middle" class="km">14 km</text></svg>';
    return dessin;
  }
  function liens(T) {
    var h = "";
    var ou = [[VR.I.base, T("Une base", "One base"), T("dans sa fiche", "on its page"), "bases.html"], [VR.I.reglages, T("Plusieurs bases", "Several bases"), T("Bases, actions groupées", "Bases, bulk actions"), "bases.html"], [VR.I.cadenas, T("Qui a droit à NEAR", "Who may use NEAR"), T("Rovers, Comptes NTRIP", "Rovers, NTRIP accounts"), "rovers-comptes.html"]];
    h += '<section class="p c6">' + VR.tete("reglages", T("Changer pour…", "Change for…")) + '<div class="ou">' + ou.map(function (x) { return '<a href="' + x[3] + '"><span class="ri n">' + VR.ico(x[0], { taille: 18 }) + "</span><span><b>" + x[1] + "</b><small>" + x[2] + "</small></span>" + VR.ico(VR.I.fleche, { taille: 16 }) + "</a>"; }).join("") + "</div></section>";
    return h;
  }

  function page(conseil, rendu, lier) {
    var url = "/api/v1/near", ouvert = {}, choix = {}, apercu, attente = false, envoi = false, message = "", generation = 0;
    var dernier, actuel, diagnostic = {repere:"", filtre:"toutes", limite:50};
    function ancre() {
      if (/^#(conseil|rovers-near|avance-near|bases-near)$/.test(location.hash)) { ouvert[location.hash.slice(1)] = true; }
      else if (/^#(engines?|vbsp)/.test(location.hash)) { ouvert.conseil = true; }
    }
    ancre();
    window.addEventListener("hashchange", function () { ancre(); if (actuel) { actuel.rafraichir(); } });
    function charger(api) {
      return Promise.all([VR.lire(api, "/api/v1/me"), VR.lireVbs(api)]).then(function (r) {
        var me = r[0] || {};
        if (typeof VigieMenus !== "undefined") { VigieMenus.reseau(me); }
        if (!["admin","operator","viewer"].includes(me.role)) { return {refus:true}; }
        var avant = generation, bases = ouvert["bases-near"] && diagnosticPermis(me.role), rovers = ouvert["rovers-near"];
        return Promise.all([VR.lire(api,url), (rovers || bases) && VR.lire(api,"/api/v1/caster/virtual"),
          ouvert.conseil && conseil(api,r).catch(function () { return null; }), bases && chargerCatalogue(api)]).then(function (a) {
          var releve = a[1], extraits = bases && releve && {state:releve.state, at:releve.at, truncated:releve.truncated,
            bases_total:releve.bases_total, bases:releve.bases};
          return {vbs:r[1], near:avant === generation ? a[0] : dernier, virtuel:rovers && releve, conseil:a[2], role:me.role,
            diagnostic:bases ? {releve:extraits, catalogue:a[3]} : null};
        });
      });
    }
    function contenu(lg,d) {
      var T = function (f,e) { return lg === "en" ? e : f; };
      var h = VR.ph(T("NEAR et VBS","NEAR and VBS"),T("Quelle correction donner à un rover qui ne choisit pas sa base.",
        "Which correction to give a rover that does not choose its base.")) + VR.rang2(lg, "moteurs.html", VR.eteints(d.vbs));
      if (d.refus) { return h + VR.message("warn",T("Accès réservé à l’équipe.","Staff only.")); }
      var s = d.near || {}, b = s.bases, r = s.rovers || {}, edit = d.role === "admin" && s.editable;
      var nb = function (n) { return Number.isFinite(n) ? VR.nombre(n,lg) : "—"; };
      function bouton(id,texte) { return VR.bouton(texte,{attrs:' data-near="' + id + '"' + (envoi || attente ? ' disabled' : '')}); }
      function erreur() { return VR.message("warn",T("Lecture impossible.","Reading failed.")) + bouton("retry",T("Réessayer","Retry")); }
      function volet(id,titre,suite,fin) {
        return '<details class="plus" id="' + id + '"' + (ouvert[id] ? " open" : "") + '><summary>' + titre +
          '<span>' + (fin || "") + '</span></summary><div class="near-zone">' + suite + "</div></details>";
      }
      function appliquer(texte) { return '<div class="act">' + bouton("cancel",T("Annuler","Cancel")) + bouton("save",texte) + "</div>"; }
      function etatRelais(titre, description) {
        return '<div class="n1"><span class="nic gd">' + VR.ico(VR.I.base,{taille:30}) +
          '</span><div><h2>' + esc(titre) + '</h2><p>' + esc(description) +
          '</p></div><label class="sw"><b>' + (s.enabled ? T("Allumé","On") : T("Éteint","Off")) +
          '</b><input type="checkbox" class="interrupteur" id="sw-near" role="switch" aria-label="' + esc(titre) + '"' +
          (s.enabled ? " checked" : "") + (!edit || attente || envoi ? " disabled" : "") + "></label></div>";
      }
      // Le réglage du réseau est visible en lecture seule. La liste du lecteur
      // ne propose que les montages disponibles pour son compte.
      if (d.role === "viewer" && location.hash === "#conseil") {
        var liste = d.conseil && d.conseil.mounts;
        var disponible = Array.isArray(liste) && liste.includes("NEAR");
        var statut = !d.near || !Array.isArray(liste) ? erreur() : etatRelais(
          disponible ? "NEAR" : T("Relais de proximité","Nearest base relay"),
          disponible ? T("La base la plus proche est proposée à votre compte.","The nearest base is available to your account.") :
            T("Réglage du réseau. Ce relais n’est pas proposé à votre compte.","Network setting. This relay is unavailable to your account."));
        return VR.ph(T("Points de montage","Mountpoints"),"") + VR.rang2(lg, "moteurs.html", VR.eteints(d.vbs)) +
          '<div class="near-ui"><section class="p">' + statut + '</section><div id="conseil">' +
          (Array.isArray(liste) ? rendu(lg,d.conseil) : "") + "</div></div>";
      }
      function panneau() {
        var a = etatRelais("NEAR", T("Chaque rover reçoit la base la plus proche de sa position.","Each rover receives the base nearest to its position."));
        if (!edit) { a += note(T("Réservé aux administrateurs.","Administrators only.")); }
        if (s.pending) { a += VR.message("warn",T("Enregistré, pas encore appliqué. Le hub réessaie chaque minute.","Saved, not applied yet. The hub retries every minute.")); }
        if (s.state !== "ok") { a += VR.message("warn",s.cause === "stale" ? T("Relevé périmé.","Stale reading.") :
          T("Le caster ne donne pas de nouvelles : nombres inconnus.","No news from the caster: numbers unknown.")); }
        if (s.truncated) { a += VR.message("warn",T("Nombres partiels : le relevé du caster est coupé.","Partial counts: the caster reading was truncated.")); }
        if (choix.enabled === false && edit) {
          var n = apercu && apercu.rovers && apercu.rovers.connected;
          return a + '<div class="ap" role="status"><strong>' + T("Éteindre NEAR ?","Turn NEAR off?") + "</strong><p>" +
            (attente ? "…" : Number.isFinite(n) ? "<b>" + nb(n) + "</b> " + T((n > 1 ? "rovers" : "rover") + " sans corrections dès " +
              (n > 1 ? "leur" : "sa") + " prochaine reconnexion","rovers without corrections at their next reconnection") :
              T("Nombre de rovers touchés inconnu.","Number of affected rovers unknown.")) + "</p>" +
            note(T("Ceux déjà branchés restent servis jusque-là. Ensuite, chaque rover devra écrire le nom d’une base.",
              "Those already connected stay served until then. After that, each rover must enter a base name.")) +
            appliquer(T("Éteindre NEAR","Turn NEAR off")) + "</div>";
        }
        if (!s.enabled) { return a + "<p>" + T("NEAR est éteint. Un rover doit écrire le nom d’une base.","NEAR is off. A rover must enter a base name.") +
          "</p>" + (r.connected ? note(nb(r.connected) + T(" rovers déjà branchés restent servis jusqu’à leur reconnexion."," connected rovers keep receiving corrections until they reconnect.")) : ""); }
        return a + '<div class="n2"><ul class="ch3"><li><b>' + nb(b && b.offered) + "</b><span>" +
          (b && b.offered <= 1 ? T("base proposée","base offered") : T("bases proposées","bases offered")) + "</span></li><li><b>" + nb(r.served) +
          "</b><span>" + (r.served <= 1 ? T("rover servi","rover served") : T("rovers servis","rovers served")) + "</span></li><li><b>" +
          (Number.isFinite(r.median_km) ? VR.nombre(r.median_km,lg,Number.isInteger(r.median_km)?0:1) + " km" : "—") + "</b><span>" +
          T("distance médiane","median distance") + "</span></li></ul>" + exemple(T) + "</div>" +
          (b && !b.total ? note(T("NEAR donnera une base dès que la première sera branchée.","NEAR will offer a base as soon as the first one connects.")) : "");
      }
      function dehors() {
        var n = b && b.total - b.offered, x = b && b.outside || {}, mp = b && b.moved_mountpoint;
        var a = VR.tete("base", !b ? T("Bases hors de NEAR","Bases outside NEAR") : !n ? T("Aucune base hors de NEAR.","No bases outside NEAR.") :
          nb(n) + (n === 1 ? T(" base hors de NEAR"," base outside NEAR") : T(" bases hors de NEAR"," bases outside NEAR")), T("sur ","of ") + nb(b && b.total));
        if (!b) { return a; }
        var voir = T("Voir les bases","See bases");
        return a + '<ul class="lst">' + [
          [x.reserved,"cadenas",T("réservées aux comptes","reserved for accounts"),"rovers-comptes.html",T("Voir l’accès","See access")],
          [x.moved,"alerte",T("antenne déplacée, retirée d’office","antenna moved, removed automatically"),mp && "base.html?mp=" + encodeURIComponent(mp),mp && T("Voir ","See ") + esc(mp)],
          [x.pending,"base",T("en attente : position à contrôler","waiting: position to be checked")],
          [x.removed,"base",T("retirées de NEAR","removed from NEAR")],[x.other,"base",T("autre cause","other cause")]
        ].filter(function (y) { return y[0]; }).map(function (y) {
          return '<li><span class="ri ' + (y[1] === "alerte" ? "w" : "") + '">' + VR.ico(VR.I[y[1]],{taille:18}) +
            "</span><span><b>" + nb(y[0]) + "</b> " + y[2] + '</span><a class="li" href="' + (y[3] || "bases.html") + '">' + (y[4] || voir) + "</a></li>";
        }).join("") + "</ul>" + (b.offered_to_validate ? note(nb(b.offered_to_validate) +
          T(" à valider, déjà proposées"," pending approval, already offered") + ' → <a href="bases.html">' + voir + "</a>") : "");
      }
      function avance() {
        function segments(k,titre,aide) {
          var vals = s.choices[k].slice(), def = s.defaults[k], val = choix[k] || s[k], av = k === "hysteresis_m";
          if (!av && !vals.includes(def)) { vals.unshift(def); }
          if (!vals.includes(s[k])) { vals.unshift(s[k]); }
          var fixe = av && !s.hysteresis_adjustable;
          return '<div class="av"><b>' + titre + '</b><div class="seg" role="group" aria-label="' + esc(titre) + '">' + vals.map(function (v) {
            return '<button type="button" data-cle="' + k + '" value="' + v + '" aria-pressed="' + (v === val) + '"' +
              (!edit || fixe || envoi || !s.choices[k].includes(v) && av ? " disabled" : "") + ">" +
              (av && v < 1000 ? v + " m" : (av ? v / 1000 : v) + " km") + "</button>";
          }).join("") + "</div><small>" + (fixe ? T("Réglable après le prochain redémarrage du caster.","Adjustable after the next caster restart.") : aide) + "</small></div>";
        }
        var a = '<div class="av2">' + segments("hysteresis_m",T("Changer de base seulement si l’autre est plus proche d’au moins","Change base only if another is nearer by at least"),
          (choix.hysteresis_m || s.hysteresis_m) === 500 ? T("Valeur d’origine. Évite les allers-retours entre deux bases.","Default. Avoids switching back and forth between two bases.") : T("D’origine : 500 m.","Default: 500 m.")) +
          segments("alert_km",T("Signaler un rover à plus de","Flag a rover farther than"),T("de sa base, dans Rovers. L’application Rover le signale aussi comme hors de la zone couverte. Le rover garde ses corrections.","from its base, in Rovers. The Rover app also reports it outside the coverage area. It keeps its corrections.")) + "</div>";
        if (!edit || !choix.hysteresis_m && !choix.alert_km) { return a; }
        var v = choix.hysteresis_m, n = apercu && apercu.rovers && apercu.rovers.change;
        var effets = !v ? "" : attente ? "…" : !s.enabled ? T("NEAR est éteint : aucun rover ne change maintenant.","NEAR is off: no rover changes now.") :
          !Number.isFinite(n) ? T("Effet inconnu.","Effect unknown.") : nb(n) + (n > 1 ? T(" rovers changent de base tout de suite"," rovers change base right away") : T(" rover change de base tout de suite"," rover changes base right away"));
        if (v && apercu && apercu.rovers && apercu.rovers.unknown > 0) {
          var u = apercu.rovers.unknown;
          effets += note(nb(u) + (u === 1 ? T(" rover : effet inconnu"," rover: unknown effect") :
            T(" rovers : effet inconnu"," rovers: unknown effect")));
        }
        if (v && apercu && apercu.near4) {
          effets += note(T("Cette avance s’applique aussi à NEAR4.","This margin also applies to NEAR4."));
        }
        if (v && apercu && apercu.faithful === false) { effets += note(T("Situation actuelle mal retrouvée : nombre à lire avec prudence.","Current situation not fully reproduced: read this number with care.")); }
        if (v > s.hysteresis_m) { effets += note(T("Un rover qui se déplace gardera sa base plus longtemps : elle pourra être jusqu’à " + v/1000 + " km plus loin que la plus proche.",
          "A moving rover will keep its base longer: it may be up to " + v/1000 + " km farther than the nearest one.")); }
        if (v < s.hysteresis_m && n > 0) { effets += note(T("Un changement de base peut faire perdre le fixe un instant.","Changing base may lose the fix for a moment.")); }
        return a + '<div class="ap" role="status"><b>' + T("Si vous enregistrez","If you save") + "</b><div>" + effets + "</div>" + appliquer(T("Enregistrer","Save")) + "</div>";
      }
      return h + '<div class="g near-ui"><section class="p c12 near1 ' + (s.enabled ? "" : "eteint") + '">' + (d.near ? panneau() : erreur()) +
        (message ? VR.message("err",message) : "") + '</section><section class="p c6">' + (d.near ? dehors() : erreur()) + "</section>" + liens(T) +
        '<section class="p c12">' + volet("avance-near",T("Avancé","Advanced"),d.near ? avance() : erreur(),T("rarement utile","rarely needed")) +
        volet("rovers-near",T("Rovers servis par NEAR","Rovers served by NEAR"), !ouvert["rovers-near"] ? "" : !d.virtuel || s.state !== "ok" ?
          erreur() : '<div class="g">' + virtuels(lg,mots[lg],d.virtuel) + "</div>",nb(r.connected)) +
        (diagnosticPermis(d.role) ? volet("bases-near", T("Classement indicatif depuis une base de référence", "Indicative ranking from a reference base"),
          ouvert["bases-near"] ? diagnosticBases(T, lg, d.diagnostic, d.near, diagnostic) : "") : "") +
        volet("conseil",T("Conseil par usage et ressources de la machine","Advice by use and machine resources"),
          !ouvert.conseil ? "" : !d.conseil || d.conseil.absent ? erreur() : rendu(lg,d.conseil)) + "</section></div>";
    }
    function brancher(main,d,o) {
      actuel = o;
      dernier = d.near;
      if (ouvert.conseil && d.conseil && !d.conseil.absent) { lier(main,d.conseil,o); }
      main.querySelectorAll("details.plus").forEach(function (b) {
        b.ontoggle = function () {
          if (!!ouvert[b.id] !== b.open) {
            ouvert[b.id] = b.open;
            if (b.open && b.id !== "avance-near") { o.rafraichir(); }
          }
        };
      });
      var repere = main.querySelector("#near-repere"), filtre = main.querySelector("#near-filtre-bases");
      if (repere) { repere.onchange = function () { diagnostic.repere = repere.value; diagnostic.limite = 50; o.rendre(); }; }
      if (filtre) { filtre.onchange = function () { diagnostic.filtre = filtre.value; diagnostic.limite = 50; o.rendre(); }; }
      var suite = main.querySelector("#near-bases-suite");
      if (suite) { suite.onclick = function () { diagnostic.limite += 50; o.rendre(); }; }
      function voir(promesse) {
        var seq = ++generation;
        attente = true; apercu = null; o.rendre();
        promesse.catch(function () { return null; }).then(function (v) {
          if (seq !== generation) { return; }
          apercu = v; attente = false; o.rendre();
        });
      }
      function sauver(corps) {
        if (envoi || attente) { return; }
        envoi = true; message = ""; o.rendre();
        o.api(url,{methode:"PUT",corps:corps}).then(function (r) {
          generation++; d.near = dernier = r; choix = {}; apercu = null;
        }).catch(function () { message = o.langue() === "en" ? "Unable to save." : "Enregistrement impossible."; })
          .finally(function () { envoi = false; o.rendre(); o.rafraichir(); });
      }
      main.querySelectorAll("[data-cle], [data-near], #sw-near, #near-suite").forEach(function (el) {
        el.onclick = function () {
          var act = el.dataset.near, k = el.dataset.cle;
          if (act === "retry") { o.rafraichir(); return; }
          if (el.id === "near-suite") { limite += 50; o.rendre(); return; }
          if (!d.near || !d.near.editable || envoi) { return; }
          message = "";
          if (el.id === "sw-near") {
            el.checked = d.near.enabled;
            if (!d.near.enabled) { sauver({enabled:true}); return; }
            choix = {enabled:false}; voir(o.api(url)); return;
          }
          if (act === "cancel") { choix = {}; generation++; apercu = null; attente = false; }
          if (act === "save") { sauver(choix); return; }
          if (k) {
            if (choix.enabled === false) { choix = {}; }
            if (Number(el.value) === d.near[k] && !(k === "alert_km" && d.near.alert_km_saved === false)) { delete choix[k]; } else { choix[k] = Number(el.value); }
            if (k === "hysteresis_m") {
              if (choix[k] && d.near.enabled) { voir(o.api(url + "/settings/preview",{methode:"POST",corps:choix[k] && {hysteresis_m:choix[k]}})); return; }
              generation++; attente = false; apercu = null;
            }
          }
          o.rendre();
        };
      });
    }
    Vigie.page({onglet:"caster.html",sous:"moteurs.html",titre:{fr:"NEAR et VBS",en:"NEAR and VBS"},
      intervalle:10000,partiel:true,charger:charger,contenu:contenu,brancher:brancher});
  }
  return {page:page};
})();
