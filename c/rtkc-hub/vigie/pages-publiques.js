// SPDX-License-Identifier: AGPL-3.0-or-later
(function () {
  "use strict";
  var S = Systeme;
  var T = TextesHote;
  function admin(d) { return d.me && d.me.role === "admin"; }
  function tableau(entetes, lignes, min) {
    return '<div class="tbl"><table style="min-width:' + min + 'px"><thead><tr>' + entetes.map(function (h) { return "<th>" + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  function securite(d, lg, x) {
    var s = d.securite;
    if (!s || s.erreur) { return ""; }
    var esc = Vigie.esc, rows = s.reports || [];
    var c = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.securiteAide + "</p>" +
      S.cle(x.mode, (x.modes.filter(function (m) { return m[0] === s.mode; })[0] || [0, esc(s.mode)])[1].replace(/ \(.*$/, "") + " · " + (x.modeOrigine[s.origin] || x.modeOrigine.demarrage));
    var label = lg === "en" ? "Block unexpected content" : "Bloquer le contenu imprévu";
    c += '<div class="reg">'+label+S.interrupteur(s.mode === "bloquant",label,admin(d)?{act:"csp"}:null)+'</div>';
    c += '<h3 style="margin:18px 0 8px;font-size:15px">' + x.violations + '</h3><p style="margin:0 0 10px;font-size:13px;color:var(--mut)">' + esc(x.violationsAide(s.retention_days)) +
      (s.ignored_since_start ? " " + esc(x.ignores(s.ignored_since_start)) : "") + "</p>";
    c += rows.length ? tableau([x.jour, x.page, x.regle, x.source, x.effet, x.nombre], rows.map(function (r) {
      return '<tr><td class="m">' + esc(r.day) + "</td><td>" + esc(r.page) + '</td><td class="m">' + esc(r.directive) + "</td><td>" + esc(r.source) + "</td><td>" + esc(r.mode) + '</td><td class="m">' + S.nb(r.count, lg) + "</td></tr>";
    }), 640) : S.message("ok", esc(x.aucuneViolation(s.oldest_day || "—")));
    return '<section class="p c12">' + S.tete("oeil", x.securite) + c + S.annonce("csp") + "</section>";
  }

  var titres = {fr:"Pages publiques",en:"Public pages"};
  var noms = [["branding/name","name","Titre affiché","Display title",60],
    ["branding","tagline","Nom du réseau","Network name",80],
    ["public-pages/operator","name","Exploitant","Operator",60]];
  var chemins = {etat:"etat",couverture:"couverture",recepteurs:"recepteurs",bilan:"bilan",
    aide:"aide",vie_privee:"vie-privee",rover:"rover"};
  var cible, avance = false;
  function charger(api) {
    return Promise.all(["me","public-pages/settings","public-status/settings","security/csp"].concat(
      noms.map(function(n){return n[0];})).map(function(p){return S.lire(api,"/api/v1/"+p);}))
      .then(function(r){return {me:r[0],pages:r[1],points:r[2],securite:r[3],champs:r.slice(4)};});
  }
  function contenu(lg,d) {
    S.debut();
    var en = lg === "en", x = T[lg], esc = Vigie.esc, ok = admin(d);
    var panne = S.message("warn",en?"Settings cannot be read right now.":"Réglages illisibles pour l’instant.");
    var liste = d.pages && Array.isArray(d.pages.settings) ? d.pages.settings.filter(function(r){return r.switch;}) : null;
    var lus = 0, actifs = 0;
    function ligne(t,r,url,on,act) {
      var etat = on == null ? (en?"Unreadable setting":"Réglage illisible") : on ? x.allumee : x.eteinte;
      if (on != null) { lus++; if (on) { actifs++; } }
      var lien = !url ? "" : on ? '<a href="'+url+'">'+url+'</a>' : '<code>'+url+'</code>';
      return '<div class="reg" data-cle="'+esc(act)+'" style="flex-wrap:wrap;gap:12px"><div style="flex:1 1 210px;overflow-wrap:anywhere">'+
        '<b>'+esc(t)+'</b><div class="rgx">'+esc(r)+'</div>'+lien+'</div><span>'+etat+'</span>'+
        (on == null ? "" : S.interrupteur(on,t,ok?{act:"page",donnee:act}:null))+'</div>';
    }
    var rows = liste ? liste.map(function(p){
      var k = p.key.replace(/^pages_publiques\./,""), url = Object.hasOwn(chemins,k)?"/"+chemins[k]:"";
      return ligne(p["title_"+lg] || p.key,p["reason_"+lg] || "",url,p.value==null?null:!!p.value,p.key);
    }).join("") : panne;
    rows += d.points && !d.points.erreur ? ligne(en?"Mountpoints":"Points de montage",
      en?"Only with the owner’s consent.":"Avec l’accord du propriétaire de chaque base.",
      "/points-de-montage",d.points.setting_unreadable?null:d.points.enabled,"points") : panne;
    var total = actifs+(en?" on out of ":" allumées sur ")+lus+(lus===8?"":en?" read":" lues");
    var champs = noms.map(function(n,i){
      var v = d.champs[i], id = i===2?"pp-exploitant":"pp-"+i, nom = n[en?3:2];
      if (!v || v.erreur) { return '<div>'+nom+panne+'</div>'; }
      var orig = v[n[1]] || "";
      return S.champ(id,nom,S.brouillon(id,orig),{etat:S.modifie(id,orig),attrs:' maxlength="'+n[4]+'"'+(ok?"":" disabled")});
    }).join("");
    return S.enTete(titres[lg],en?"Choose what visitors can see.":"Choisissez ce que les visiteurs peuvent voir.")+
      '<div class="g"><section class="p c12" id="pp-pages">'+S.tete("oeil","Pages",total)+S.annonce("pages")+rows+'</section>'+
      '<section class="p c12">'+S.tete("reglages",en?"Display names":"Noms affichés")+'<div class="fg">'+champs+'</div>'+
      (ok?S.rangee(S.bouton(x.enregistrer,{act:"noms",plein:true})):"")+S.annonce("noms")+'</section>'+
      '<details class="p c12" id="pp-avance"'+(avance?" open":"")+'><summary>'+(en?"Advanced":"Avancé")+'</summary>'+
      (securite(d,lg,x)||panne)+'</details></div>';
  }
  function brancher(main,d,o) {
    var lg = o.langue(), x = T[lg];
    S.suivre(main,o);
    var pli = main.querySelector("#pp-avance");
    pli.ontoggle = function(){avance = pli.open;};
    function modifier(b,k,url,corps) {
      b.disabled = true;
      cible = b.getAttribute("aria-label");
      return o.api("/api/v1/"+url,{methode:"PUT",corps:corps}).then(function(){
        S.annoncer(k,"ok",lg==="en"?"Setting saved.":"Réglage enregistré."); o.rafraichir();
      },function(e){S.annoncer(k,"err",e.message);o.rendre();});
    }
    S.relier(main,{
      page:function(b,cle){
        var on = b.getAttribute("aria-checked") !== "true", points = cle === "points";
        function appliquer(){return modifier(b,"pages",points?"public-status/settings":"public-pages/settings",points?{enabled:on}:{[cle]:on});}
        if (cle !== "pages_publiques.rover" || on) {appliquer();return;}
        S.confirmer(lg==="en"?"Turn off the rovers’ app?":"Éteindre l’application des rovers ?",
          lg==="en"?"People using it in the field will no longer be able to open it. Corrections for other rovers continue.":
            "Ceux qui s’en servent sur le terrain ne pourront plus l’ouvrir. Les corrections des autres rovers continuent.",
          lg==="en"?"Turn off":"Éteindre",{danger:true},appliquer,b);
      },
      csp:function(b){
        if (d.securite.mode==="bloquant") {modifier(b,"csp","security/csp",{mode:"rapport"});return;}
        S.confirmer(lg==="en"?"Block unexpected content?":"Bloquer le contenu imprévu ?",
          lg==="en"?"A map or script the hub did not plan will stop showing, here and on the public pages. To go back, turn this off.":
            "Une carte ou un script non prévu par le hub cessera de s’afficher, ici et sur les pages publiques. Pour revenir en arrière, éteindre ici.",
          lg==="en"?"Block":"Bloquer",{danger:true},function(){return modifier(b,"csp","security/csp",{mode:"bloquant"});},b);
      },
      noms:async function(b){
        b.disabled = true;
        var modifie = false;
        for (var i=0;i<noms.length;i++) {
          var n = noms[i], id = i===2?"pp-exploitant":"pp-"+i, el = main.querySelector("#"+id);
          if (!el || el.value === (d.champs[i][n[1]] || "")) { continue; }
          var val = el.value;
          try {
            await o.api("/api/v1/"+n[0],{methode:"PUT",corps:{[n[1]]:val}});
          } catch(e) { S.annoncer("noms","err",n[lg==="en"?3:2]+" · "+e.message);o.rendre();return; }
          modifie = true;
          d.champs[i][n[1]] = val;
          if (el.value===val) { S.oublier([id]); }
        }
        b.disabled = false;
        if (modifie) { S.annoncer("noms","ok",lg==="en"?"Names saved.":"Noms enregistrés."); o.rafraichir(); }
      }
    });
    if (cible) { main.querySelectorAll('[role="switch"]').forEach(function(b){
      if (b.getAttribute("aria-label")===cible) { b.focus();cible=null; }
    }); }
  }
  Vigie.page({onglet:"serveur.html",sous:"pages-publiques.html",titre:titres,charger:charger,contenu:contenu,brancher:brancher});
})();
