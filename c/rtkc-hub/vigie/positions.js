// SPDX-License-Identifier: AGPL-3.0-or-later
/* global VR, VC, Vigie */
(function () {
  "use strict";
  var filtre = "attention", recherche = "", pages = 1, ouvert = null, reglages = !!location.hash;
  var accord = "", cle = "", envoi = false, retour = "", selection = null;
  var etats = ["in_place","moved","pending","stopped","unchecked"];
  var codes = ["ok","dep","att","arr","non"];
  var raisons = {
    watch_off:["La surveillance est éteinte","Monitoring is off"],
    watch_stale:["La surveillance ne s’est pas mise à jour depuis plus de 10 min","Monitoring has not updated for over 10 min"],
    silent:["N’émet plus","Silent"], no_reference:["Aucune position enregistrée","No recorded position"],
    split:["Mesures partagées, pas encore de verdict","Mixed measurements, no verdict yet"],
    no_neighbour:["Aucune voisine à portée","No neighbour in range"],no_stream:["Flux de la base absent","Base stream missing"],
    no_corrections:["Aucune correction reçue pour le calcul par satellite","No correction received for the satellite computation"],
    computing:["Calcul en cours","Computing"]
  };
  function liste(p) { return Array.isArray(p) ? p : []; }
  function cible(d,T,cm) {
    var points = liste(d.points), seuil = d.threshold_m, h = "";
    if (!points.length || !(seuil > 0)) { return ""; }
    function marque(x,y,p) {
      return p[4] === "moved" ? '<path class="pd" d="M' + x + " " + (y-9) + 'l9 9-9 9-9-9z"/>' :
        '<circle class="pk" cx="' + x + '" cy="' + y + '" r="' + (points.length > 100 ? 2.6 : 4.5) + '"/>';
    }
    points.slice().reverse().forEach(function (p) {
      if (!Number.isFinite(p[1]) || !Number.isFinite(p[2])) { return; }
      var k = Math.min(63 / seuil,128 / Math.hypot(p[1],p[2])), x = 150+p[1]*k, y = 150-p[2]*k;
      h += marque(x,y,p);
      if (p[4] === "moved") {
        h += '<text class="pn" text-anchor="middle" x="' + Math.min(250,Math.max(46,x)) +
          '" y="' + Math.min(282,y+23) + '">' + VR.esc(p[0]) + "</text>";
      }
      if (Number.isFinite(p[3])) { h += marque(372,150-Math.max(-128,Math.min(128,p[3]*63/seuil)),p); }
    });
    var leg = T("Un point par base. Au centre, exactement à sa place.","One dot per base. At the centre, exactly in place.");
    if (points.length < d.points_total) { leg += " " + points.length + T(" points montrés sur "," of ") + d.points_total; }
    return '<figure class="cib"><svg viewBox="0 0 420 316" role="img" aria-label="' + leg + ' · ' + cm(seuil) + '">' +
      '<circle class="z2" cx="150" cy="150" r="136"/><circle class="z1" cx="150" cy="150" r="63"/><path class="ax" d="M150 14V286M14 150H286"/>' +
      '<rect class="z2" x="348" y="14" width="48" height="272" rx="8"/><rect class="z1" x="348" y="87" width="48" height="126"/>' +
      '<path class="ax" d="M348 150h48"/><text x="150" y="309" text-anchor="middle">' + T("à plat","horizontal") +
      '</text><text x="372" y="309" text-anchor="middle">' + T("hauteur","height") +
      '</text><text class="cm" x="202" y="101">' + cm(seuil) + '</text><text class="cm" x="156" y="26">N</text>' +
      h + "</svg><figcaption>" + leg + "</figcaption></figure>";
  }
  function courbe(h,seuil,T) {
    var pts = liste(h && (h.points || h.history || h.items || h)).filter(function (p) {
      return Number.isFinite(p.de) && Number.isFinite(p.dn) && Number.isFinite(Date.parse(p.at));
    }).map(function (p) { return [Date.parse(p.at), Math.hypot(p.de,p.dn)]; }).sort(function (a,b) { return a[0]-b[0]; });
    if (pts.length < 2 || !seuil) { return T("Historique indisponible","History unavailable"); }
    var end = pts[pts.length-1][0], max = pts.reduce(function (a,p) { return Math.max(a,p[1]); },seuil);
    function y(v) { return 144 - v/max*128; }
    var line = pts.map(function (p) { return (640*(1-(end-p[0])/86400000)) + "," + y(p[1]); }).join(" ");
    return '<svg class="mesure" role="img" aria-label="' + T("Écart à plat, 24 heures","Horizontal offset, 24 hours") +
      '" viewBox="0 0 640 160"><path stroke="var(--err)" stroke-dasharray="6 4" d="M0 ' + y(seuil) +
      'h640"/><polyline fill="none" stroke="var(--ink)" stroke-width="2" points="' + line + '"/></svg>';
  }
  function charger(api) {
    function lire(path) { return VR.lire(api,"/api/v1/" + path); }
    return Promise.all([lire("demo/ginan"),lire("me")]).then(async function (a) {
      var fx = a[0], d = {me:a[1]};
      if (!fx) { return d; }
      if (VC.demoActif(fx)) { return {me:a[1],demoGinan:fx,ppp:fx.ppp,ssr:fx.ssr || {}}; }
      var query = new URLSearchParams({state:filtre,limit:200});
      if (recherche) { query.set("q",recherche); }
      d.pos = await lire("positions?" + query);
      if (!d.pos) { return d; }
      var p = d.pos;
      for (var j=1; j<pages && p.items.length < p.items_total; j++) {
        var suite = await lire("positions?" + query + "&points=0&offset=" + (200*j));
        if (!suite) { d.erreur = true; break; }
        p.items = p.items.concat(suite.items);
      }
      if (ouvert === null) { ouvert = p.totals.moved === 1 && p.items.length ? p.items[0].mountpoint : ""; }
      var b = p.items.find(function (x) { return x.mountpoint === ouvert; });
      if (b && b.source) {
        var mp = encodeURIComponent(ouvert), chemin = "ppp/bases/" + mp;
        d.historique = await lire((b.source === "ppp" ? chemin + "/history" : "bases/" + mp + "/" + b.source) + "?hours=24");
        if (b.satellite_on) { d.adoption = await lire(chemin + "/adoption"); d.solution = await lire(chemin); }
      }
      if (reglages) { d.ppp = await lire("ppp"); d.ssr = await lire("ssr"); }
      return d;
    });
  }
  function contenu(lg,d) {
    var en = lg === "en", T = function (f,e) { return en ? e : f; }, esc = VR.esc;
    var op = VC.operateur(d.me) && !d.demoGinan;
    function cm(x) { return Number.isFinite(x) ? (100*x).toLocaleString(lg,{maximumFractionDigits:2})+" cm" : T("inconnu","unknown"); }
    var h = VR.ph(T("SSR et PPP","SSR and PPP"),T("Vos bases sont-elles à la bonne place ?","Are your bases in the right place?"),"") + VC.onglets(lg,2);
    if (d.demoGinan) {
      return h + VC.verdict("mut",T("Positions virtuelles","Virtual positions"),T("Démonstration","Demo")) +
        '<div class="g">' + VC.courbeDemo(lg,d.demoGinan) + VC.reglagesPosition(lg,d,false) + "</div>";
    }
    var p = d.pos;
    if (!p || !p.totals) { return h + VR.inconnu(lg,T("Positions indisponibles.","Positions unavailable.")); }
    var n = p.totals, items = p.items, stop = p.watch.enabled !== true;
    if (n.all === 0) {
      return h + '<section class="p neuf"><h2>' + T("Aucune base à contrôler","No base to check") + "</h2><p>" +
        T("Reliez une base, enregistrez sa position puis choisissez un contrôle.","Link a base, record its position and choose a check.") + "</p>" +
        (op ? '<a class="gros" href="acces-stations.html">' + T("Relier une base","Link a base") + "</a>" : "") + "</section>";
    }
    var bouge = items.filter(function (b) { return b.state === "moved"; }).slice(0,3);
    var titre = stop ? T("La surveillance des bases est éteinte.","Base monitoring is off.") :
      p.mass_move ? T("Plusieurs bases semblent bouger ensemble. Vérifiez les corrections avant les antennes.","Several bases seem to move together. Check corrections before antennas.") :
      n.moved ? n.moved === 1 && bouge.length ? esc(bouge[0].mountpoint) + T(" a bougé de "," moved by ") + cm(bouge[0].horizontal_m) :
        n.moved + T(" bases ont bougé"," bases have moved") + " · " + bouge.map(function (b) { return esc(b.mountpoint); }).join(", ") :
      n.all === n.unchecked ? T("Aucune base n’est contrôlée.","No base is checked.") :
      n.stopped || n.pending ? (n.pending+n.stopped) + T(" bases pas encore jugées ou à l’arrêt."," bases not judged yet or stopped.") :
      n.in_place + T(" bases contrôlées sont à leur place."," checked bases are in place.");
    var statut = stop || p.mass_move ? "warn" : n.moved ? "err" : n.stopped || p.check_1005 ? "warn" : !n.in_place || n.pending ? "mut" : "ok";
    h += VC.verdict(statut,titre,stop ? T("Ces états ne sont plus à jour.","These states are out of date.") :
      T("Seuil de déplacement","Movement threshold") + " · " + cm(p.threshold_m) + " · " + n.unchecked + T(" non contrôlées"," unchecked"));
    if (!op) { h += VC.note(T("Réservé aux opérateurs.","Operators only.")); }
    var noms = en ? ["in place","moved","pending","stopped","unchecked"] : ["à leur place","déplacées","pas encore jugées","contrôles arrêtés","non contrôlées"];
    var icones = [VR.I.coche,VR.I.alerte,VR.I.horloge,VR.I.alerte,VR.I.base];
    h += '<div class="g"><section class="p c12 vue"><div class="tab"><h2>' + VR.nombre(n.all,lg) + ' bases</h2><div class="bar5" aria-hidden="true">' +
      etats.map(function (k,i) { return n[k] > 0 ? '<i class="e-' + codes[i] + '" style="flex:' + Number(n[k]) + '"></i>' : ""; }).join("") + "</div><ul>" +
      etats.map(function (k,i) { return '<li><button type="button" class="e-' + codes[i] + '" data-etat="' + k + '" aria-pressed="' +
        (filtre === k) + '"' + (n[k] ? "" : " disabled") + '><span class="ei">' + VR.ico(icones[i],{taille:20}) + "</span><b>" + VR.nombre(n[k],lg) +
        "</b><span>" + noms[i] + "</span></button></li>"; }).join("") + "</ul></div>" + cible(p,T,cm) + "</section>";
    h += '<section class="p c12"><h2>' + T("À regarder","Needs attention") + " · " + p.items_total + "</h2>" +
      (n.all > 200 ? '<form id="pos-find"><input maxlength="100" type="search" aria-label="Base" value="' + esc(recherche) + '"><button>' + T("Rechercher","Search") + "</button></form>" : "");
    h += '<ul class="pos-liste">' + items.map(function (b,i) {
      var index = etats.indexOf(b.state), why = raisons[b.reason];
      var nom = esc(b.mountpoint), active = b.mountpoint === ouvert, mp = encodeURIComponent(b.mountpoint);
      var lib = b.check_1005 ? T("À vérifier · la position annoncée par la Station diffère de celle du hub","Check the Station’s reported position against the hub") :
        Array.isArray(why) ? why[en ? 1 : 0] : noms[index];
      var r = '<li><details data-base="' + i + '"' + (active ? " open" : "") + '><summary><span class="eta e-' + codes[index] + '">' +
        VR.ico(icones[index],{taille:17}) + " " + lib + "</span><b>" + nom + "</b>" + cm(b.horizontal_m) + "</summary>";
      if (active) {
        r += courbe(d.historique,p.threshold_m,T) + "<p>" + T("Est","East") + " " + cm(b.de) + " · " + T("Nord","North") + " " + cm(b.dn) +
          " · " + T("Hauteur","Height") + " " + cm(b.up_m) + " · " + VR.nombre(b.rovers,lg) + " rovers</p>";
        var m = d.adoption, sol = d.solution && (d.solution.state || d.solution);
        if (m && sol && Number.isInteger(m.min_n_serveur) && Number.isInteger(sol.mean_n)) {
          var eligible = !p.mass_move && !stop && sol.mean_n >= m.min_n_serveur && Number.isInteger(m.generation);
          r += "<p>" + sol.mean_n + T(" mesures sur "," of ") + m.min_n_serveur + "</p>";
          if (op) {
            r += '<button id="pos-adopter"' + (eligible ? "" : " disabled") + ">" + T("Adopter la position…","Adopt position…") + "</button>";
            if (eligible && accord === b.mountpoint) {
              r += '<div role="alertdialog" class="ap"><p>' + nom + " · " + cm(b.horizontal_m) + " · " + VR.nombre(b.rovers,lg) + " rovers. " +
                T("Le relais reprendra la référence. Vérifiez la diffusion directe sur la Station.","The relay will use this reference. Check the Station’s direct broadcast.") +
                '</p><button id="pos-non">' + T("Annuler","Cancel") + '</button><button id="pos-oui">' + T("Confirmer","Confirm") + "</button></div>";
            }
          }
        }
        r += '<div class="pos-actions"><a href="base.html#' + mp + '">' + T("Fiche","Details") +
          '</a><a href="bases-moderation.html">' + T("Actions automatiques","Automatic actions") + "</a></div>";
      }
      return r + "</details></li>";
    }).join("") + "</ul>";
    if (items.length < p.items_total) { h += '<button id="pos-suite">' + T("Afficher la suite","Load more") + "</button>"; }
    if (n.unchecked && filtre === "attention") {
      h += "<p>" + n.unchecked + T(" bases non contrôlées"," unchecked bases") + "</p>";
      if (op) {
        h += n.all > 200 ? '<a href="bases.html">' + T("Choisir des bases","Choose bases") + "</a>" :
          '<button id="pos-choix">' + T("Contrôler ces bases…","Check these bases…") + "</button>";
        if (selection) {
          h += '<form class="ap" id="pos-activer"><label><input name="rtk" type="checkbox" role="switch" checked>' +
            T("Par les voisines","By neighbours") + '</label><label><input name="ppp" type="checkbox" role="switch">' +
            T("Par satellite","By satellite") + '</label><button>' + T("Contrôler","Check") + " " + selection.length + " bases</button></form>";
        }
      }
    }
    h += '<p role="status">' + esc(retour) + "</p></section>";
    ["neighbours","satellite"].forEach(function (k,i) {
      var m = p.methods[k];
      h += '<section class="p c6 moy"><h2>' + (i ? T("Par satellite","By satellite") : T("Par les voisines","By neighbours")) + "</h2><p>" +
        m.requested + T(" demandées"," requested") + " · " + m.observed + T(" donnent une position"," reporting a position") + " · " +
        (m.requested-m.observed) + T(" sans résultat"," without results") + "</p></section>";
    });
    h += '<section class="p c12 pos-actions"><a href="bases-moderation.html">' + T("Seuil de déplacement","Movement threshold") + " · " + cm(p.threshold_m) +
      '</a><a href="bases-moderation.html">' + T("Aligner les bases entre elles","Align the bases") + '</a><button id="pos-options" aria-expanded="' +
      reglages + '">' + T("Toutes les mesures PPP et réglages","All PPP measurements and settings") + "</button></section>";
    if (reglages) { h += d.ppp && d.ssr ? VC.reglagesPosition(lg,d,op) : VR.inconnu(lg,inc(lg)); }
    return h + "</div>";
  }
  function inc(lg) { return lg === "en" ? "Unknown" : "Inconnu"; }
  function brancher(main,d,o) {
    if (d.demoGinan || reglages && d.ppp && d.ssr) { VC.brancherCalcul(main,d,o); }
    else { VR.suivre(o); VR.brancherReessayer(main,o); }
    if (!d.pos) { return; }
    var p = d.pos, lg = o.langue(), en = lg === "en";
    function on(id,fn) { var x = main.querySelector("#"+id); if (x) { x.onclick = fn; } }
    function reload() { accord = ""; selection = null; o.rafraichir(); }
    function echec(e) { envoi = false; retour = VR.raison(e,lg); o.rendre(); }
    function ok() { envoi = false; retour = en ? "Saved" : "Enregistré"; cle = ""; reload(); }
    main.querySelectorAll("[data-etat]").forEach(function (b) {
      b.onclick = function () { filtre = filtre === b.dataset.etat ? "attention" : b.dataset.etat; pages = 1; ouvert = ""; reload(); };
    });
    main.querySelectorAll("details[data-base]").forEach(function (x) {
      x.querySelector("summary").onclick = function (e) {
        e.preventDefault();
        ouvert = x.open ? "" : p.items[Number(x.dataset.base)].mountpoint;
        cle = "";
        reload();
      };
    });
    var find = main.querySelector("#pos-find");
    if (find) { find.onsubmit = function (e) { e.preventDefault(); recherche = find.querySelector("input").value; pages = 1; reload(); }; }
    on("pos-suite",function () { pages++; reload(); });
    on("pos-options",function () { reglages = !reglages; reload(); });
    if (!VC.operateur(d.me)) { return; }
    on("pos-choix",function () {
      o.api("/api/v1/positions?state=unchecked&limit=200&points=0").then(function (r) {
        if (r.items_total !== p.totals.unchecked || r.items.length !== r.items_total) { reload(); return; }
        selection = r.items.map(function (b) { return b.mountpoint; }); o.rendre();
      }, echec);
    });
    var form = main.querySelector("#pos-activer");
    if (form) {
      form.onchange = function () { form.querySelector("button").disabled = !form.elements.rtk.checked && !form.elements.ppp.checked; };
      form.onsubmit = function (e) {
        e.preventDefault();
        if (envoi || !selection || !selection.length) { return; }
        var set = {};
        if (form.elements.rtk.checked) { set.rtk_enabled = true; }
        if (form.elements.ppp.checked) { set.ppp_enabled = true; }
        if (!Object.keys(set).length) { return; }
        envoi = true;
        o.api("/api/v1/bases/bulk",{methode:"POST",corps:{mountpoints:selection,set:set}}).then(ok,echec);
      };
    }
    on("pos-adopter",function () { accord = ouvert; o.rendre(); });
    on("pos-non",function () { accord = ""; o.rendre(); });
    on("pos-oui",function () {
      if (envoi || p.mass_move || accord !== ouvert || !accord || !d.adoption) { return; }
      cle = cle || crypto.randomUUID();
      envoi = true;
      o.api("/api/v1/ppp/bases/" + encodeURIComponent(ouvert) + "/adopt?expected_generation=" + d.adoption.generation,
        {methode:"POST",entetes:{"Idempotency-Key":cle}}).then(ok,echec);
    });
  }
  Vigie.page({onglet:"caster.html",sous:"positions.html",demo:true,titre:{fr:"SSR et PPP",en:"SSR and PPP"},
    intervalle:10000,partiel:true,charger:charger,contenu:contenu,brancher:brancher});
})();
