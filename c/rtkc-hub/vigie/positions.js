// SPDX-License-Identifier: AGPL-3.0-or-later
/* global VR, VC, Vigie */
(function () {
  "use strict";
  var filtre = "attention", recherche = "", pages = 1, lignes = 6, ouvert = null, reglages = /^#ppp-(bases|reglages|voisines)$/.test(location.hash);
  var accord = "", cle = "", envoi = false, retour = "", selection = null;
  var etats = ["in_place","moved","pending","stopped","unchecked"];
  var codes = ["ok","dep","att","arr","non"];
  var raisons = {
    watch_off:["La surveillance est éteinte","Monitoring is off"],
    watch_stale:["La surveillance ne s’est pas mise à jour depuis plus de 10 min","Monitoring has not updated for over 10 min"],
    silent:["N’émet plus","Silent"], no_reference:["Aucune position enregistrée, rien à comparer","No recorded position, nothing to compare with"],
    split:["Mesures partagées, pas encore de verdict","Mixed measurements, no verdict yet"],
    no_neighbour:["Aucune voisine à portée","No neighbour in range"],
    same_site:["Pas de contrôle possible : les autres bases proches sont sur la même antenne, ou à moins de 50 m.","No check possible: the other nearby bases are on the same antenna, or less than 50 m away."],no_stream:["Le contrôle ne reçoit pas le flux de la base","The check does not receive the base’s stream"],
    no_corrections:["Aucune correction reçue pour le calcul par satellite","No correction received for the satellite computation"],
    computing:["Calcul en cours","Computing"]
  };
  function liste(p) { return Array.isArray(p) ? p : []; }
  function duree(debut,fin) {
    var minutes = Math.floor((Date.parse(fin)-Date.parse(debut))/60000);
    if (!Number.isFinite(minutes) || minutes < 0) { return ""; }
    if (minutes < 60) { return minutes + " min"; }
    return Math.floor(minutes/60) + " h " + String(minutes%60).padStart(2,"0");
  }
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
      if (Number.isFinite(p[3])) { h += marque(372+Math.max(-18,Math.min(18,p[1]*18/seuil)),150-Math.max(-128,Math.min(128,p[3]*63/seuil)),p); }
    });
    var leg = T("Un point = une base. Au centre : exactement à sa place.","One dot = one base. At the centre: exactly in place.");
    if (points.length < d.points_total) { leg += " " + points.length + T(" points montrés sur "," of ") + d.points_total; }
    return '<figure class="cib"><svg viewBox="0 0 420 316" role="img" aria-label="' + leg + ' · ' + cm(seuil) + '">' +
      '<circle class="z2" cx="150" cy="150" r="136"/><circle class="z1" cx="150" cy="150" r="63"/><path class="ax" d="M150 14V286M14 150H286"/>' +
      '<rect class="z2" x="348" y="14" width="48" height="272" rx="8"/><rect class="z1" x="348" y="87" width="48" height="126"/>' +
      '<path class="ax" d="M348 150h48"/><text x="150" y="309" text-anchor="middle">' + T("à plat","horizontal") +
      '</text><text x="372" y="309" text-anchor="middle">' + T("hauteur","height") +
      '</text><text class="cm" x="202" y="101">' + cm(seuil) + '</text><text class="cm" x="156" y="26">N</text>' +
      '<text class="cm" text-anchor="end" x="342" y="91">+'+cm(seuil).split(" ")[0]+'</text>'+
      '<text class="cm" text-anchor="end" x="342" y="218">−'+cm(seuil).split(" ")[0]+'</text>'+
      h + "</svg><figcaption>" + leg + "</figcaption></figure>";
  }
  var suivi = "", diffusion = null, derniere = null, cibleAccord = "";
  // Âge compté à l'heure du hub : l'horloge du navigateur peut avancer ou retarder.
  var decalage = 0, mesureChangee = false;
  function recente(at) {
    var age = Date.now() + decalage - Date.parse(at);
    return age > -30000 && age < 600000;
  }
  // Même tolérance que le hub (5 mm) : le calcul en marche déplace un peu sa moyenne à chaque solution.
  function memeMesure(a,b) {
    return !!b && b.pret && a.ppp === b.ppp && a.generation === b.generation &&
      Math.hypot(a.valeur[0]-b.valeur[0],a.valeur[1]-b.valeur[1],a.valeur[2]-b.valeur[2]) <= 0.005;
  }
  function proposition(d,b) {
    if (!b || b.state !== "moved" || b.check_1005 || d.perime) { return null; }
    var sol = d.solution, m = d.adoption, seuil = d.pos.threshold_m;
    var ecart = sol && m && sol.fixed === true && recente(sol.at) && sol.status !== "down" &&
      Number.isSafeInteger(sol.mean_n) && Number.isSafeInteger(m.generation) &&
      Number.isSafeInteger(m.min_n_serveur) && m.min_n_serveur > 0 && seuil > 0 ? Vigie.ecartPPP(sol) : null;
    if (ecart && (ecart.plan > seuil || Math.abs(ecart.haut) > seuil)) {
      return {ppp:true,pret:sol.mean_n >= m.min_n_serveur,plan:ecart.plan,haut:ecart.haut,generation:m.generation,
        valeur:[sol.mean_x,sol.mean_y,sol.mean_z],
        id:JSON.stringify([b.mountpoint,"ppp",m.generation,sol.mean_x,sol.mean_y,sol.mean_z,m.min_n_serveur])};
    }
    var v = d.voisin;
    if (v && v.mountpoint === b.mountpoint && v.identifiable === true && v.verdict && v.verdict !== "stable" && recente(v.updated_at) &&
        [v.de,v.dn,v.du].every(Number.isFinite)) {
      return {ppp:false,pret:true,plan:Math.hypot(v.de,v.dn),haut:v.du,valeur:[v.de,v.dn,v.du],
        id:JSON.stringify([b.mountpoint,"network",v.updated_at,v.de,v.dn,v.du])};
    }
    return null;
  }
  function faits(b,seuil,T,cm) {
    function direction(v,pos,neg) {
      return Number.isFinite(v) ? cm(Math.abs(v))+" "+(v<0?neg:pos) : "";
    }
    var horizontal = [direction(b.de,T("vers l’est","east"),T("vers l’ouest","west")),
      direction(b.dn,T("vers le nord","north"),T("vers le sud","south"))].filter(Boolean).join(", ");
    var f = [[cm(b.horizontal_m),T("à plat","horizontal")+(horizontal?" · "+horizontal:"")],
      [cm(b.up_m),T("en hauteur","vertical")]];
    if (b.source==="ppp") { f.push([cm(b.ppp_sigma_h),T("précision à plat","horizontal precision")]); }
    if (b.source==="rtk") { f.push([cm(b.rtk_sigma_u),T("précision en hauteur","vertical precision")]); }
    var ppp=Number.isFinite(b.ppp_horizontal_m), rtk=Number.isFinite(b.rtk_horizontal_m);
    var conflit=ppp && rtk && (b.ppp_horizontal_m>seuil)!==(b.rtk_horizontal_m>seuil);
    f.push([ppp && rtk ? T("2 moyens","2 methods") : ppp || rtk ? T("1 moyen","1 method") : T("Aucun","None"),
      conflit ? T("le satellite et les voisines se contredisent","satellite and neighbours disagree") :
      ppp && rtk ? T("satellite et voisines concordent","satellite and neighbours agree") :
      ppp ? T("par satellite","satellite") : rtk ? T("par les voisines","neighbours") :
      T("pas de mesure fixée récente","no recent fixed solution"),conflit]);
    return '<ul class="faits">'+f.map(function (e) {
      return '<li'+(e[2]?' class="mal"':'')+'><b>'+e[0]+'</b><span>'+e[1]+'</span></li>';
    }).join("")+'</ul>';
  }
  function courbe(h,seuil,T,date) {
    var end = Date.parse(date);
    var pts = liste(h && (h.points || h.history || h.items || h)).filter(function (p) {
      return Number.isFinite(p.de) && Number.isFinite(p.dn) && Date.parse(p.at) <= end && Date.parse(p.at) >= end-86400000;
    }).map(function (p) { return [Date.parse(p.at), Math.hypot(p.de,p.dn)]; }).sort(function (a,b) { return a[0]-b[0]; });
    if (pts.length < 2 || !seuil) { return T("Historique indisponible","History unavailable"); }
    var max = pts.reduce(function (a,p) { return Math.max(a,p[1]); },seuil);
    function y(v) { return 144 - v/max*128; }
    var marque = "", saut = "";
    var line = pts.map(function (p,i) {
      var gap=!i || p[0] - pts[i-1][0] > 1800000, x=640*(1-(end-p[0])/86400000);
      // Un point isolé ou deux points séparés par un trou ne datent pas un mouvement.
      var prochain=pts[i+1];
      if (!gap && p[0]>pts[i-1][0] && pts[i-1][1]<=seuil && p[1]>seuil && prochain &&
          prochain[0]>p[0] && prochain[0]-p[0]<=1800000 && prochain[1]>seuil) {
        saut=heure(p[0]);
        marque='<circle cx="'+x+'" cy="'+y(p[1])+'" r="5" fill="var(--err)"/>'+
          '<text x="'+Math.min(630,Math.max(10,x+(x<320?10:-10)))+'" y="'+(y(p[1])<40?y(p[1])+26:y(p[1])-12)+
          '" text-anchor="'+(x<320?"start":"end")+'">'+T("elle a bougé ici","it moved here")+'</text>';
      }
      return (gap?"M":"L")+x+","+y(p[1]);
    }).join(" ");
    function heure(t) { return new Date(t).toISOString().slice(11,16); }
    return '<div class="tra"><b>' + T("Écart à plat, 24 heures","Horizontal offset, 24 hours") +
      '</b><svg class="mesure" role="img" aria-label="UTC" viewBox="-56 0 696 160">'+
      '<rect y="'+y(seuil)+'" width="640" height="'+(144-y(seuil))+'" fill="var(--ok)" opacity=".10"/>'+
      '<g fill="var(--ink2)" text-anchor="end"><text x="-5" y="'+(y(seuil)+5)+'">'+Number((100*seuil).toFixed(2))+'</text>'+
      '<text x="-5" y="150">0</text></g><path stroke="var(--err)" stroke-dasharray="6 4" d="M0 ' + y(seuil) +
      'h640"/><path fill="none" stroke="var(--ink)" stroke-width="2" d="' + line + '"/>'+marque+'</svg><div class="dl"><span>' +
      heure(end-86400000) + T(" hier"," yesterday") + "</span><span>" + (saut?saut+" UTC · ":"") + T("Seuil ","Threshold ") +
      Number((100*seuil).toFixed(2)) + " cm</span><span>" + heure(end) + " UTC</span></div></div>";
  }
  // La démonstration décrit les solutions PPP, sans mesure RTK ni suivi de diffusion.
  function virtuelles(fx) {
    var ppp = fx.ppp || {}, seuil = ppp.settings && ppp.settings.offset_warn_m;
    if (!Number.isFinite(seuil) || seuil <= 0) { seuil = 0.05; }
    var points = [], ages = [], total = {all:0,in_place:0,moved:0,stopped:0,pending:0,unchecked:0};
    var items = liste(ppp.bases).map(function (b) {
      var mesure = b.has_reference !== false && [b.de,b.dn].every(Number.isFinite);
      var distance = mesure ? Math.hypot(b.de,b.dn) : null;
      var etat = b.status === "down" ? "stopped" : !b.fixed || !mesure ? "pending" :
        distance > seuil || Math.abs(b.du) > seuil ? "moved" : "in_place";
      total.all++;
      total[etat]++;
      if (etat === "in_place" || etat === "moved") { points.push([b.mountpoint,b.de,b.dn,b.du,etat]); }
      if (etat !== "stopped" && Number.isFinite(b.ssr_age_s)) { ages.push(b.ssr_age_s); }
      return {mountpoint:b.mountpoint,state:etat,horizontal_m:distance,de:b.de,dn:b.dn,up_m:b.du,
        reason:etat === "stopped" ? "silent" : etat === "pending" && !b.fixed ? "computing" : ""};
    });
    return {totals:total,items:items,items_total:items.length,points:points,points_total:points.length,
      threshold_m:seuil,watch:{enabled:true},ssr_age_s:ages.length ? Math.max.apply(null,ages) : null,
      methods:{neighbours:{requested:0,observed:0},satellite:{requested:total.all,observed:total.all-total.stopped}}};
  }
  function charger(api) {
    function lire(path) { return VR.lire(api,"/api/v1/" + path); }
    var demo=lire("demo/ginan").catch(function(e){
      if (e instanceof Vigie.Muet) { return null; }
      throw e;
    });
    return Promise.all([demo,lire("me")]).then(async function (a) {
      var fx = a[0], d = {me:a[1]};
      d.demoIllisible = !fx;
      if (VC.demoActif(fx)) {
        derniere = null;
        return {me:a[1],demoGinan:fx,ppp:fx.ppp,ssr:fx.ssr || {},pos:virtuelles(fx)};
      }
      var query = new URLSearchParams({state:filtre,limit:200});
      if (recherche) { query.set("q",recherche); }
      d.pos = await lire("positions?" + query);
      if (!d.pos) {
        if (derniere && derniere.role === (d.me && d.me.role)) { d.pos = derniere.pos; d.perime = true; }
        return d;
      }
      var p = d.pos;
      decalage = Date.parse(p.generated_at) - Date.now() || 0;
      for (var j=1; j<pages && p.items.length < p.items_total; j++) {
        var suite = await lire("positions?" + query + "&points=0&offset=" + (200*j));
        if (!suite) { d.erreur = true; break; }
        p.items = p.items.concat(suite.items);
      }
      if (!d.erreur) { derniere = {pos:p,role:d.me && d.me.role,at:Date.now()}; }
      if (filtre==="attention" && p.totals.unchecked>0 && p.totals.unchecked<=200) {
        var sans=await lire("positions?state=unchecked&limit=200&points=0");
        d.sans=sans&&liste(sans.items).filter(function(x){return x.state==="unchecked";});
      }
      if (p.totals.moved && (filtre !== "attention" || recherche)) {
        var alertes = await lire("positions?state=moved&limit=3&points=0");
        d.deplacements = alertes && alertes.items;
      }
      if (ouvert === null) { ouvert = p.totals.moved === 1 && p.items.length ? p.items[0].mountpoint : ""; }
      var b = p.items.find(function (x) { return x.mountpoint === ouvert; });
      if (b) {
        var mp = encodeURIComponent(ouvert), chemin = "ppp/bases/" + mp;
        if (b.source) d.historique = await lire((b.source === "ppp" ? chemin + "/history" : "bases/" + mp + "/" + b.source) + "?hours=24");
        if (b.satellite_on) { d.adoption = await lire(chemin + "/adoption"); d.solution = await lire(chemin); }
      }
      if (b && b.state === "moved" && !b.check_1005 && !proposition(d,b) && VC.operateur(d.me)) {
        var reseau = await lire("network");
        d.voisin = liste(reseau && reseau.stations).find(function (x) { return x.mountpoint === b.mountpoint; });
      }
      if (suivi) {
        var actualiser = !diffusion || diffusion.etat === "diffusion_en_attente";
        if (actualiser || b && suivi === b.mountpoint) {
          var resultat = b && suivi === b.mountpoint ? d.adoption : await lire("ppp/bases/" + encodeURIComponent(suivi) + "/adoption");
          var recu = liste(resultat && resultat.adoptions)[0];
          if (recu) { diffusion = recu; }
          else if (actualiser) { d.suiviIllisible = true; }
        }
        d.diffusion = diffusion;
      }
      if (reglages) { [d.ppp,d.ssr] = await Promise.all([lire("ppp"),lire("ssr")]); d.reglagesLus=true; }
      return d;
    });
  }
  function contenu(lg,d) {
    var en = lg === "en", T = function (f,e) { return en ? e : f; }, esc = VR.esc;
    var op = VC.operateur(d.me) && !d.demoGinan && !d.perime;
    function cm(x) { return Number.isFinite(x) ? (100*x).toLocaleString(lg,{maximumFractionDigits:1})+" cm" : T("inconnu","unknown"); }
    var h = VR.ph(T("SSR et PPP","SSR and PPP"),T("Vos bases sont-elles à la bonne place ?","Are your bases in the right place?"),"") + VC.onglets(lg,2);
    if (d.demoIllisible) { h += '<p class="avis" role="alert">' +
      T("État de la démonstration indisponible. Données du hub affichées.","Demo status unavailable. Showing hub data.") + "</p>"; }
    if (d.demoGinan) {
      h += VC.verdict("mut",T("Positions virtuelles","Virtual positions"),T("Démonstration","Demo"));
    }
    var p = d.pos;
    if (!p || !p.totals) { return h + VR.inconnu(lg,T("Positions indisponibles.","Positions unavailable.")); }
    var n = p.totals, items = p.items, stop = p.watch.enabled !== true;
    if (n.all === 0) {
      return h + '<section class="p neuf n3"><h2>' + T("Aucune base à contrôler","No base to check") + "</h2><p>" +
        T("Une antenne qui bouge fausse tous les rovers qui l’utilisent. Cette page le montre.","A moving antenna affects every rover using it. This page shows the movement.") + "</p><ol>" +
        [[VR.I.base,T("Reliez une base","Connect a base")],[VC.IC.vois,T("Choisissez un contrôle","Choose a check")],
          [VR.I.alerte,T("Surveillez les écarts au-delà de ","Check offsets above ") + cm(p.threshold_m)]].map(function (a,i) {
          return '<li class="e' + i + '"><span class="pi">' + VR.ico(a[0]) + "</span><b>" + a[1] + "</b></li>";
        }).join("") + "</ol>" +
        (op ? '<a class="gros" href="acces-stations.html">' + T("Relier une base","Link a base") + "</a>" : "") + "</section>" +
        (reglages ? VC.reglagesPosition(lg,d,op) : "");
    }
    if (d.perime) { h += VC.verdict("mut",T("Positions inconnues","Unknown positions"),
      T("Dernière lecture il y a ","Last read ") + Math.floor((Date.now()-derniere.at)/1000) + T(" s"," s ago")); }
    if (d.erreur) { h += VC.verdict("warn",T("La suite de la liste n’a pas pu être lue.","Unable to load the next page."),""); }
    var f = d.diffusion || liste(d.adoption && d.adoption.adoptions)[0];
    if (d.suiviIllisible) { h += VC.verdict("mut",T("Suivi de diffusion indisponible.","Broadcast tracking unavailable."),esc(suivi)); }
    if (f) {
      var libelles = {diffusion_en_attente:T("Position enregistrée, diffusion en attente.","Position saved, broadcast pending."),
        diffusee_verifiee:T("Diffusée et vérifiée.","Broadcast and verified."), aucun_relais:T("Aucun relais du hub ne diffuse cette base.","No hub relay broadcasts this base."),
        remplacee:T("Remplacée depuis par une autre position.","Replaced by another position.")};
      h += '<div class="ver ' + (f.etat === "diffusee_verifiee" ? "ok" : "mut") + '" role="status"><p><b>' +
        esc(d.diffusion ? suivi : ouvert) + " · " + (Object.hasOwn(libelles,f.etat) ? libelles[f.etat] : inc(lg)) +
        "</b><span>" + esc([f.enregistree_a ? T("Le ","On ") + VR.moment(f.enregistree_a,lg) : "",f.detail,f.sourcetable].filter(Boolean).join(" · ")) + "</span></p></div>";
    }
    // Une base peut n'avoir bougé qu'en hauteur : dire l'écart qui dépasse le seuil.
    function ampleur(b) {
      return Math.abs(b.up_m) > p.threshold_m && !(b.horizontal_m > p.threshold_m) ?
        cm(Math.abs(b.up_m)) + T(" en hauteur"," in height") : cm(b.horizontal_m);
    }
    var mesures = (d.deplacements || items).filter(function (b) { return b.state === "moved"; });
    var nomsBouges = liste(p.points).filter(function (pt) { return pt[4] === "moved"; })
      .map(function (pt) { return pt[0]; });
    if (!nomsBouges.length) { nomsBouges = mesures.map(function (b) { return b.mountpoint; }); }
    var premiere = mesures.find(function (b) { return b.mountpoint === nomsBouges[0]; });
    var nomsVisibles = nomsBouges.slice(0,3).map(esc);
    var reste = n.moved - nomsVisibles.length;
    var nomsTexte = reste > 0 ? nomsVisibles.join(", ") + T(" et "," and ") + VR.nombre(reste,lg) +
      (reste === 1 ? T(" autre"," other") : T(" autres"," others")) : new Intl.ListFormat(lg).format(nomsVisibles);
    var titre = stop ? T("La surveillance des bases est éteinte.","Base monitoring is off.") :
      p.mass_move ? T("Plusieurs bases semblent bouger ensemble. Vérifiez les corrections avant les antennes.","Several bases seem to move together. Check corrections before antennas.") :
      n.moved === 1 ? (nomsVisibles[0] || T("Une base","One base")) + T(" a bougé"," moved") +
        (premiere && Number.isFinite(premiere.horizontal_m) ? T(" de "," by ") + ampleur(premiere) : "") + "." :
      n.moved ? VR.nombre(n.moved,lg) + T(" bases ont bougé"," bases have moved") +
        (nomsVisibles.length ? T(" : ",": ") + nomsTexte : "") + "." :
      n.all === n.unchecked ? T("Aucune base n’est contrôlée.","No base is checked.") :
      n.stopped || n.pending ? T("Aucune base déplacée. ","No base has moved. ") + (n.pending+n.stopped) +
        (n.pending+n.stopped === 1 ? T(" pas encore jugée ou à l’arrêt."," not judged yet or stopped.") : T(" pas encore jugées ou à l’arrêt."," not judged yet or stopped.")) :
      n.in_place===1 ? T("La base contrôlée est à sa place.","The checked base is in place.") :
      T("Les ","The ") + VR.nombre(n.in_place,lg) + T(" bases contrôlées sont à leur place."," checked bases are in place.");
    var statut = stop || p.mass_move ? "warn" : n.moved ? "err" : n.stopped || p.check_1005 ? "warn" : !n.in_place || n.pending ? "mut" : "ok";
    var phrase = T("Seuil de déplacement","Movement threshold") + " · " + cm(p.threshold_m);
    if (stop) {
      phrase = T("Ces états ne sont plus à jour.","These states are out of date.") +
        ' <a href="bases-moderation.html#bm-regles">' + T("Modération","Moderation") + " →</a>";
    } else if (n.moved && !p.mass_move) {
      var rovers = n.moved === 1 && premiere ? premiere.rovers : null;
      phrase = !Number.isInteger(rovers) ? "" : rovers === 0 ? T("Aucun rover connecté. ","No rover connected. ") :
        rovers === 1 ? T("1 rover y est connecté et se trompe d’autant. ","1 rover is connected to it and is off by as much. ") :
          VR.nombre(rovers,lg) + T(" rovers y sont connectés et se trompent d’autant. "," rovers are connected to it and are off by as much. ");
      phrase += VR.nombre(n.in_place,lg) + (n.in_place === 1 ? T(" autre base est à sa place."," other base is in place.") :
        n.moved === 1 ? T(" autres bases sont à leur place."," other bases are in place.") : T(" bases mesurées sont à leur place."," measured bases are in place."));
    } else if (statut === "ok") {
      phrase = T("Écart de moins de ","Offset under ") + cm(p.threshold_m) + ".";
    }
    if (!stop && n.unchecked && (!n.moved || n.moved > 1)) {
      phrase += " " + VR.nombre(n.unchecked,lg) + (n.unchecked === 1 ? T(" base n’est pas contrôlée."," base is not checked.") :
        statut === "ok" ? T(" autres bases ne sont pas contrôlées. Leur position n’est pas connue comme bonne."," other bases are not checked. Their positions have not been verified.") :
          T(" bases ne sont pas contrôlées."," bases are not checked."));
    }
    if (p.check_1005 && !stop && !p.mass_move && !n.moved) {
      titre = p.check_1005 + (p.check_1005===1 ? T(" base à vérifier."," base to check.") : T(" bases à vérifier."," bases to check."));
      phrase = T("La position annoncée par la Station diffère de celle du hub.","The position reported by the Station differs from the hub.");
    }
    if (!d.perime) h += VC.verdict(statut,titre,phrase);
    if (p.check_1005 && (stop || p.mass_move || n.moved)) { h += VC.verdict("warn",String(p.check_1005) + T(" à vérifier"," to check"),
      T("La position annoncée par la Station diffère de celle du hub.","The position reported by the Station differs from the hub.")); }
    if (!op && !d.perime && !d.demoGinan) { h += VC.note(T("Réservé aux opérateurs.","Operators only.")); }
    var noms = en ? ["in place","moved","pending","stopped","unchecked"] : ["à leur place","déplacées","pas encore jugées","contrôles arrêtés","non contrôlées"];
    if (!en) {
      ["à sa place","déplacée","pas encore jugée","contrôle arrêté","non contrôlée"].forEach(function (mot,i) {
        if (n[etats[i]]===1) { noms[i]=mot; }
      });
    }
    var icones = [VR.I.coche,VC.IC.stop,VR.I.horloge,VR.I.alerte,VC.IC.vide];
    h += '<div class="g"><section class="p c12 vue"><div class="tab"><h2>' + VR.nombre(n.all,lg) + ' bases</h2><div class="bar5" aria-hidden="true">' +
      etats.map(function (k,i) { return n[k] > 0 ? '<i class="e-' + codes[i] + '" style="flex:' + Number(n[k]) + '"></i>' : ""; }).join("") + "</div><ul>" +
      etats.map(function (k,i) { return '<li><button type="button" class="e-' + codes[i] + '" data-etat="' + k + '" aria-pressed="' +
        (filtre === k) + '"' + (n[k] && !d.demoGinan ? "" : " disabled") + '><span class="ei">' + VR.ico(icones[i],{taille:20}) + "</span><b>" + VR.nombre(n[k],lg) +
        "</b><span>" + noms[i] + "</span></button></li>"; }).join("") + "</ul></div>" + cible(p,T,cm) + "</section>";
    var seule=filtre==="attention"&&!items.length&&n.unchecked>0&&!recherche;
    var rang = seule ? 4 : etats.indexOf(filtre);
    var categorie = d.demoGinan ? T("Bases virtuelles","Virtual bases") : rang < 0 ? T("À regarder","Needs attention") : noms[rang];
    h += '<section class="p c12">' + VR.tete(icones[rang] || VR.I.alerte,
      categorie.charAt(0).toUpperCase()+categorie.slice(1),VR.nombre(seule?n.unchecked:p.items_total,lg)+T(" sur "," of ")+VR.nombre(n.all,lg)) +
      (n.all > 200 ? '<form class="filt" id="pos-find"><label>'+T("Chercher une base","Find a base")+'<input maxlength="100" type="search" value="' + esc(recherche) + '"></label><button class="secondaire" type="submit">' + T("Rechercher","Search") + "</button></form>" : "");
    if (!items.length&&!seule) { h += "<p>" + T("Aucune base dans cet état.","No base in this state.") + "</p>"; }
    var limite = filtre === "attention" && !recherche && n.all > 200 ? lignes : items.length;
    h += '<ul class="bsl positions-liste">' + items.slice(0,limite).map(function (b,i) {
      var index = b.check_1005 ? 3 : etats.indexOf(b.state), why = raisons[b.reason];
      var nom = esc(b.mountpoint), active = !d.demoGinan && b.mountpoint === ouvert, mp = encodeURIComponent(b.mountpoint);
      var lib = b.check_1005 ? T("À vérifier · la position annoncée par la Station diffère de celle du hub","Check the Station’s reported position against the hub") :
        Array.isArray(why) ? why[en ? 1 : 0] : en ? noms[index] : ["à sa place","déplacée","pas encore jugée","contrôle arrêté","non contrôlée"][index];
      var lien = "base.html#"+mp, action = T("Fiche","Details");
      if (!b.check_1005) {
        var temps = duree(b.reason === "silent" ? b.last_seen_at : b.since,p.generated_at);
        if (b.reason === "silent" && temps) { lib += T(" depuis "," for ")+temps; }
        if (b.reason === "computing" && temps) { lib = T("Calcul commencé il y a ","Computing for ")+temps; }
        if (b.reason === "no_neighbour" && Number.isFinite(p.rtk_max_km)) {
          lib = T("Aucune voisine à moins de ","No neighbour within ")+VR.nombre(p.rtk_max_km,lg)+" km";
        }
        switch (b.reason) {
        case "watch_off": lien="bases-moderation.html"; action=T("Modération","Moderation"); break;
        case "watch_stale": lien="serveur.html"; action=T("Serveur","Server"); break;
        case "no_neighbour": case "same_site": lien="#ppp-voisines"; action=T("Voisines","Neighbours"); break;
        case "no_corrections": lien="ssr.html"; action=T("Sources SSR","SSR sources"); break;
        case "split": case "computing": lien=""; break;
        }
      }
      var singulier=[T("En place","In place"),T("Déplacée","Moved"),T("Pas encore jugée","Pending"),
        b.check_1005 ? T("À vérifier","Check") : T("Contrôle arrêté","Check stopped"),T("Non contrôlée","Unchecked")];
      var cause=b.state==="moved" ? ampleur(b) + (b.since ? T(" depuis "," since ")+VR.moment(b.since,lg) : "") +
        (b.base_state==="degraded" ? T(" · passée en « dégradée »"," · marked as degraded") : "") : lib;
      var r = '<li class="bs e-' + codes[index] + '"><div class="bh"><span class="ei">' +
        VR.ico(icones[index],{taille:20}) + '</span><span class="bt"><b class="mp">' + nom +
        '</b> <em>' + singulier[index] + '</em><small>' + cause + '</small></span>' +
        (lien && !d.demoGinan && b.state!=="moved" ? '<a class="li" href="'+lien+'">'+action+VR.ico(VR.I.fleche,{taille:16})+'</a>' : "") +
        '<button type="button" class="chb" data-base="'+i+'"'+(d.demoGinan ? " disabled" : "")+' aria-expanded="'+active+'" aria-label="'+
        T("Détail de ","Details of ")+nom+'"><span class="ch"></span></button></div>';
      if (active) {
        r += '<div class="bd">' + (b.state === "moved" ? "" : '<p class="ex">'+lib+'</p>') +
          courbe(d.historique,p.threshold_m,T,p.generated_at) + faits(b,p.threshold_m,T,cm);
        if (b.state==="moved") {
          r+='<div class="deux pos-action"><section><h3>'+T("L’antenne a été bousculée ?","Was the antenna knocked?")+
            '</h3><p>'+T("Remettez-la à sa place et vérifiez sa fixation. Attendez la prochaine mesure.",
              "Put it back, check the mount and wait for the next measurement.")+'</p></section><section><h3>'+
            T("C’est sa nouvelle place ?","Is this its new position?")+'</h3>';
        }
        var m = d.adoption, sol = d.solution, choix = proposition(d,b);
        if (op && choix) {
          var eligible = !p.mass_move && !stop && choix.pret;
          var mesure = choix.ppp ? T("Moyenne PPP · ","PPP mean · ") + sol.mean_n + T(" mesures sur "," measurements of ") + m.min_n_serveur :
            T("la position mesurée par les voisines","the position measured by neighbours");
          var deplacement = T("À plat ","Horizontal ") + cm(choix.plan) + " · " + T("Hauteur ","Height ") + cm(choix.haut);
          r += '<p>' + mesure + (eligible && choix.ppp ? "<br>" + deplacement : "") + '</p><button class="gros" id="pos-adopter"' + (eligible ? "" : " disabled") + ">" +
            T("Adopter la position…","Adopt position…") + "</button>";
          if (eligible && accord === b.mountpoint && cibleAccord === choix.id) {
            var question = T("Adopter la position mesurée de ","Adopt measured position of ") + nom + T(" ?","?");
            r += '<div role="alertdialog" aria-label="' + question + '" class="ap"><h3>' + VR.ico(VR.I.alerte) + question +
              '</h3>' + (mesureChangee ? '<p role="alert">' + T("La mesure vient de changer. Relisez l’écart avant d’accepter.",
                "The measurement has just changed. Read the offset again before accepting.") + "</p>" : "") + '<ul class="faits"><li>' + mesure + "</li><li>" + deplacement +
              "</li><li>" + VR.nombre(b.rovers,lg) + " rovers</li></ul><p><strong>" + T("Par un relais du hub","Through a hub relay") +
              "</strong>" + T(", la référence publiée changera. ",", the published reference will change. ") +
              "<strong>" + T("En direct","Directly") + "</strong>" + T(", vérifiez la position sur la Station.",", check the position on the Station.") +
              '</p><div class="act"><button class="secondaire" id="pos-non">' + T("Annuler","Cancel") + '</button><button class="gros" id="pos-oui">' +
              T("Adopter cette position","Adopt this position") + "</button></div></div>";
          }
        } else if (op && b.state === "moved") {
          r += "<p>" + T("Cette mesure ne suffit pas pour adopter une position.","This measurement is not enough to adopt a position.") + "</p>";
        }
        if (b.state==="moved") { r+="</section></div>"; }
        r += "</div>";
        r += '<div class="act"><a class="li" href="base.html#'+mp+'">'+T("Ouvrir la fiche de ","Open details for ")+nom+
          VR.ico(VR.I.fleche,{taille:16})+'</a><a class="li" href="bases-moderation.html">' +
          T("Actions automatiques","Automatic actions") + VR.ico(VR.I.fleche,{taille:16}) + "</a></div>";
      }
      return r + "</li>";
    }).join("") + "</ul>";
    if (Math.min(limite,items.length) < p.items_total) { h += '<button class="secondaire" id="pos-suite">' + T("Afficher la suite","Load more") + "</button>"; }
    if (n.unchecked && filtre === "attention") {
      var nomsSans = liste(d.sans).map(function(x){return esc(x.mountpoint);});
      h += '<div class="act pos-sans"><span>'+VR.point("mut",n.unchecked+(n.unchecked===1?T(" base non contrôlée"," unchecked base"):T(" bases non contrôlées"," unchecked bases")))+
        (nomsSans.length?"<small>"+nomsSans.slice(0,6).join(", ")+(nomsSans.length>6?T(" et "," and ")+(nomsSans.length-6)+T(" autres"," others"):"")+"</small>":"")+"</span>";
      if (op) {
        h += n.unchecked > 200 ? '<a class="li" href="bases.html">' + T("Choisir des bases","Choose bases") + "</a>" :
          '<button class="gros" id="pos-choix">' + (n.unchecked===1 ? T("Contrôler cette base","Check this base") : T("Contrôler ces ","Check these ")+n.unchecked+" bases") + "</button>";
      }
      h+="</div>";
      if (op) {
        if (selection) {
          h += '<form class="ap" id="pos-activer"><h3>' + T("Contrôler ","Check ") + selection.length + " bases</h3>" +
            VC.rg(VC.IC.vois,T("Par les voisines","By neighbours"),T("Conseillé. Comparer les bases du réseau.","Recommended. Compare network bases."),
              VC.sw("pos-rtk",true,T("Par les voisines","By neighbours"),T)) +
            VC.rg(VC.IC.sat,T("Par satellite","By satellite"),T("Mesurer par PPP.","Measure with PPP."),
              VC.sw("pos-ppp",false,T("Par satellite","By satellite"),T)) +
            "<p>" + (p.watch.demote_on_move ? T("Si une antenne a bougé, la base passera seule en « dégradée ».","If an antenna moves, the base will be degraded automatically.") :
              T("Si une antenne a bougé, le hub vous prévient sans changer l’état de la base.","If an antenna moves, the hub alerts you without changing the base status.")) +
            '</p>' + VC.acts('<button class="secondaire" type="button" id="pos-annuler">' + T("Annuler","Cancel") +
              '</button><button class="gros" type="submit">' + T("Allumer le contrôle","Enable checks") + "</button>") + "</form>";
        }
      }
    }
    h += '<p role="status">' + esc(retour) + "</p></section>";
    ["neighbours","satellite"].forEach(function (k,i) {
      var m = p.methods[k];
      var recu = m.requested && m.observed === m.requested;
      var precision = i ? Number.isFinite(p.ssr_age_s) ?
        T("Corrections reçues, il y a ","Corrections received ")+p.ssr_age_s+T(" s"," s ago") :
        T("Âge des corrections inconnu","Unknown correction age") :
        Number.isFinite(p.rtk_neighbours)&&Number.isFinite(p.rtk_max_km)?
          T("Jusqu’à ","Up to ")+VR.nombre(p.rtk_max_km,lg)+" km, "+p.rtk_neighbours+
            T(p.rtk_neighbours===1?" voisine par base":" voisines par base",p.rtk_neighbours===1?" neighbour per base":" neighbours per base"):
          T("Réglages des voisines indisponibles","Neighbour settings unavailable");
      h += '<section class="p c6 moy ' + (i ? "k-ssr" : "k-dir") + '"><div class="n1"><span class="nic">' + VR.ico(i ? VC.IC.sat : VC.IC.vois) + '</span><div><h2>' +
        (i ? T("Par satellite","By satellite") : T("Par les voisines","By neighbours")) + "</h2><p>" +
        (i?T("Mesure par satellite avec les corrections SSR","Satellite measurement with SSR corrections"):
          T("Les bases proches se contrôlent entre elles","Nearby bases check each other"))+"</p></div></div><p>"+precision+"</p>"+
        VC.dem(T,m.requested + (m.requested===1 ? " base" : " bases"),m.observed + T(m.observed>1 ? " donnent une position" : " donne une position"," reporting a position"),
          !m.requested || i && !Number.isFinite(p.ssr_age_s) ? "mut" : recu ? "ok" : "warn",
          (m.requested-m.observed) + T(" sans résultat"," without results")) +
          '<a class="li" href="#'+(i?"ppp-bases":"ppp-voisines")+'">'+T("Choisir les bases","Choose bases")+VR.ico(VR.I.fleche,{taille:16})+'</a></section>';
    });
    var fleche=VR.ico(VR.I.fleche,{taille:16});
    var liens='<div class="act pos-liens"><a class="li" href="bases-moderation.html#bm-regles">' +
      T("Seuil de déplacement","Movement threshold") + " · " + cm(p.threshold_m) + fleche +
      '</a><a class="li" href="bases-moderation.html#bm-reseau">' + T("Aligner les bases entre elles","Align the bases") + fleche + '</a></div>';
    if (d.demoGinan) {
      h += '<h2 class="c12">'+T("Convergence fictive","Simulated convergence")+"</h2>"+VC.courbeDemo(lg,d.demoGinan);
    }
    h += VC.reglagesPosition(lg,d,op,liens);
    return h + "</div>";
  }
  function inc(lg) { return lg === "en" ? "Unknown" : "Inconnu"; }
  var ancreLue = "";
  function brancher(main,d,o) {
    function ancre() {
      if (!/^#ppp-(bases|reglages|voisines)$/.test(location.hash)) { ancreLue=""; return; }
      var cible=main.querySelector(location.hash);
      if (!cible || ancreLue===location.hash) { return; }
      cible.open=true;
      if (!d.reglagesLus && !d.demoGinan) { return; }
      ancreLue=location.hash;
      cible.tabIndex=-1;
      cible.focus();
      cible.scrollIntoView({block:"start"});
    }
    window.onhashchange=ancre;
    ancre();
    if (d.demoGinan || reglages && d.ppp && d.ssr) { VC.brancherCalcul(main,d,o); }
    else { VR.suivre(o); VR.brancherReessayer(main,o); }
    if (!d.pos || d.demoGinan) { return; }
    var p = d.pos, lg = o.langue(), en = lg === "en";
    function on(id,fn) { var x = main.querySelector("#"+id); if (x) { x.onclick = fn; } }
    function reload() { accord = ""; selection = null; o.rendre(); o.rafraichir(); }
    function echec(e) {
      envoi = false; accord = "";
      var conflit = e && e.statut === 409;
      if (conflit) { cle = ""; }
      retour = VR.raison(e,lg);
      o.rendre();
      if (conflit) { o.rafraichir(); }
    }
    function ok(adoption) { envoi = false; retour = adoption === true ? "" : en ? "Saved" : "Enregistré"; cle = ""; reload(); }
    main.querySelectorAll("[data-etat]").forEach(function (b) {
      b.onclick = function () { filtre = filtre === b.dataset.etat ? "attention" : b.dataset.etat; pages = 1; lignes = 6; ouvert = ""; reload(); };
    });
    main.querySelectorAll("button[data-base]").forEach(function (x) {
      x.onclick = function (e) {
        e.preventDefault();
        ouvert = x.getAttribute("aria-expanded")==="true" ? "" : p.items[Number(x.dataset.base)].mountpoint;
        cle = "";
        reload();
      };
    });
    var find = main.querySelector("#pos-find");
    if (find) { find.onsubmit = function (e) { e.preventDefault(); recherche = find.querySelector("input").value; find.querySelector("input").blur(); ouvert = ""; pages = 1; lignes = 6; reload(); }; }
    on("pos-suite",function () {
      if (filtre === "attention" && !recherche && p.totals.all > 200) {
        lignes += 6;
        if (lignes <= p.items.length || p.items.length >= p.items_total) { o.rendre(); return; }
      }
      pages++; reload();
    });
    main.querySelectorAll(".plis details[data-pli]").forEach(function(pli) {
      pli.ontoggle=function() {
        if (pli.open && !reglages && pli.isConnected) { reglages=true; o.rafraichir(); }
      };
    });
    if (!VC.operateur(d.me) || d.perime) { return; }
    on("pos-choix",function () {
      o.api("/api/v1/positions?state=unchecked&limit=200&points=0").then(function (r) {
        if (r.items_total !== p.totals.unchecked || r.items.length !== r.items_total) { reload(); return; }
        selection = r.items.map(function (b) { return b.mountpoint; }); o.rendre();
      }, echec);
    });
    var form = main.querySelector("#pos-activer");
    if (form) {
      on("pos-annuler",function () { selection = null; o.rendre(); });
      form.onchange = function () {
        form.querySelector("[type=submit]").disabled = !form.elements["pos-rtk"].checked && !form.elements["pos-ppp"].checked;
        form.querySelectorAll(".sw").forEach(function (l) {
          l.querySelector("b").textContent = l.querySelector("input").checked ? en ? "On" : "Allumé" : en ? "Off" : "Éteint";
        });
      };
      form.onsubmit = function (e) {
        e.preventDefault();
        if (d.perime || envoi || !selection || !selection.length) { return; }
        var set = {};
        if (form.elements["pos-rtk"].checked) { set.rtk_enabled = true; }
        if (form.elements["pos-ppp"].checked) { set.ppp_enabled = true; }
        if (!Object.keys(set).length) { return; }
        envoi = true;
        o.api("/api/v1/bases/bulk",{methode:"POST",corps:{mountpoints:selection,set:set}}).then(ok,echec);
      };
    }
    function choixActuel() {
      if (envoi || p.mass_move || !p.watch.enabled || !VC.operateur(d.me)) { return null; }
      return proposition(d,p.items.find(function (b) { return b.mountpoint === ouvert; }));
    }
    function focus(id) { var x = main.querySelector("#"+id); if (x) { x.focus(); } }
    function annuler() { accord = ""; o.rendre(); focus("pos-adopter"); }
    on("pos-adopter",function () {
      var choix = choixActuel();
      if (!choix || !choix.pret) { return; }
      if (cibleAccord !== choix.id) { cle = ""; }
      mesureChangee = false; cibleAccord = choix.id; accord = ouvert; o.rendre(); focus("pos-non");
    });
    on("pos-non",annuler);
    var confirmation = main.querySelector('[role="alertdialog"]');
    if (confirmation) { confirmation.onkeydown = function (e) { if (e.key === "Escape" && !envoi) { e.preventDefault(); annuler(); } }; }
    on("pos-oui",async function () {
      var choix = choixActuel();
      if (envoi) { return; }
      if (!choix || !choix.pret || accord !== ouvert || !accord || cibleAccord !== choix.id) { annuler(); return; }
      var base = ouvert, chemin = "/api/v1/ppp/bases/" + encodeURIComponent(base), lu = {}, r;
      cle = cle || crypto.randomUUID();
      envoi = true;
      try {
        // La page n'est pas redessinée pendant la question : relire la mesure juste avant l'envoi.
        if (choix.ppp) { [lu.solution,lu.adoption] = await Promise.all([o.api(chemin),o.api(chemin + "/adoption")]); }
        else { lu.voisin = liste((await o.api("/api/v1/network")).stations).find(function (x) { return x.mountpoint === base; }); }
        var nouveau = proposition(Object.assign({},d,lu),p.items.find(function (b) { return b.mountpoint === base; }));
        if (!memeMesure(choix,nouveau)) {
          Object.assign(d,lu);
          envoi = false; cle = ""; mesureChangee = true;
          if (nouveau && nouveau.pret) { cibleAccord = nouveau.id; }
          else {
            accord = "";
            retour = en ? "This measurement is no longer enough to adopt a position." : "Cette mesure ne suffit plus pour adopter une position.";
          }
          o.rendre(); focus("pos-non");
          return;
        }
        r = choix.ppp ?
          await o.api(chemin + "/adopt?expected_generation=" + choix.generation + "&" + ["x","y","z"].map(function (a,i) {
            return "expected_" + a + "=" + encodeURIComponent(choix.valeur[i]);
          }).join("&"),{methode:"POST",entetes:{"Idempotency-Key":cle}}) :
          await o.api("/api/v1/network/adopt",{methode:"POST",corps:{mountpoints:[base],
            expected_de:choix.valeur[0],expected_dn:choix.valeur[1],expected_du:choix.valeur[2]}});
      } catch (e) { echec(e); return; }
      if (choix.ppp ? !r || r.adopted !== true : !r || r.adopted !== 1 || !liste(r.mountpoints).includes(base)) {
        envoi = false; accord = ""; cle = "";
        retour = en ? "No position changed. The calculation is over 10 minutes old or cannot place this base." :
          "Aucune position changée. Le calcul date de plus de 10 minutes ou ne sait pas placer cette base.";
        o.rendre(); o.rafraichir();
        return;
      }
      suivi = choix.ppp ? base : "";
      var fiche = r.adoption || r;
      diffusion = suivi && fiche.etat ? Object.assign({},fiche,{sourcetable:r.sourcetable || fiche.sourcetable}) : null;
      // Le prochain relevé peut tarder. Montrer tout de suite la réponse à la demande.
      d.diffusion = diffusion;
      ok(choix.ppp);
    });
  }
  Vigie.page({onglet:"caster.html",sous:"positions.html",demo:true,titre:{fr:"SSR et PPP",en:"SSR and PPP"},
    intervalle:10000,partiel:true,charger:charger,contenu:contenu,brancher:brancher});
})();
