// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Transformations. Liste des
// transformations, puis le panneau d'édition de celle qui est choisie (la première au départ), rempli
// avec les données du hub :
//   GET    /api/v1/transforms        liste (nom, source, cible, règles, activée, état du service) ;
//   POST   /api/v1/transforms        « Nouvelle transformation » (opérateur) ;
//   PATCH  /api/v1/transforms/{id}   « Enregistrer », « Arrêter », « Démarrer » (opérateur) ;
//   DELETE /api/v1/transforms/{id}   « Supprimer », proposé pour une transformation arrêtée (opérateur) ;
//   GET    /api/v1/bases?limit=2000  points de montage proposés pour la source.
// Fonctions reprises (#/relais) : liste, état, création, activation, modification
// du nom et des règles, suppression. Pour un opérateur, les interrupteurs (rôle « switch »,
// aria-checked, tabindex="0") se manient à la souris et au clavier (Tab, Espace, Entrée).
// transformation, « Règles (JSON) » pour les règles que les interrupteurs ne disent pas, « Supprimer »,
// et sur le téléphone, dont la liste de pas de boutons, le choix de la transformation
// à modifier et « Arrêter »/« Démarrer ».
/* global Vigie, VR */
(function () {
  "use strict";
  var MSM7 = [1077, 1087, 1097, 1107, 1117, 1127, 1137];
  var GLONASS = [1009, 1010, 1011, 1012, 1020, 1081, 1082, 1083, 1084, 1085, 1086, 1087, 1230];
  var EPHEMERIDES = [1019, 1020, 1042, 1044, 1045, 1046];
  var CLES = ["rewrite_position", "position_from_reference", "keep_types", "drop_types", "min_interval_s"];
  var MP_RE = /^[A-Za-z0-9_.-]{1,100}$/;
  var TXT = {
    fr: {
      diffusion: "Modification enregistrée. La configuration du caster n’a pas été appliquée.",
      titre: "Transformations",
      phrase: "Un relais qui reprend le flux d’une base et le transforme avant de le republier sous un autre nom (…_C) : position de référence réécrite, messages filtrés ou espacés.",
      nouvelle: "Nouvelle transformation", cols: ["Flux", "Ce qu’elle fait", "État", ""], modifier: "Modifier", arreter: "Arrêter", demarrer: "Démarrer",
      arreterQ: function (n, src, dest) { return "Arrêter la transformation « " + n + " » ?\n" + src + " → " + dest + "\nLa diffusion du flux transformé sera interrompue."; },
      etat: { marche: "en marche", attente: "source muette", regles: "règles invalides", erreur: "en erreur", arretee: "arrêtée", inconnu: "sans état" },
      editer: function (s, c) { return "Modifier " + s + " → " + c; }, creer: "Nouvelle transformation",
      nom: "Ce qu’elle fait (nom)", source: "Source", cible: "Publié sous", position: "Position diffusée",
      posRef: "Référence validée du hub", posBase: "Celle de la base (inchangée)", posFixe: "Position fixe (X, Y, Z)",
      msm7: "Garder les messages MSM7", glonass: "Garder GLONASS", eph: "Espacer les éphémérides (60 s)", active: "activé", coupe: "coupé",
      json: "Règles (JSON)", jsonAide: "position_from_reference, rewrite_position [X, Y, Z] en mètres, keep_types ou drop_types (listes de types RTCM), min_interval_s {\"type\": secondes}.",
      enregistrer: "Enregistrer", annuler: "Annuler", supprimer: "Supprimer", creerBtn: "Créer la transformation",
      supprimerQ: function (n) { return "Supprimer la transformation « " + n + " » ? Le point de montage publié disparaît du caster."; },
      cree: "Transformation créée.", enregistree: "Transformation modifiée ; elle redémarre avec les nouvelles règles.", supprimee: "Transformation supprimée.",
      demarree: "Transformation démarrée.", arretee: "Transformation arrêtée.", echec: "Échec : ",
      mpInvalides: "Points de montage invalides : lettres, chiffres, « _ », « - », « . ».", memeMp: "Le point publié doit différer de la source.",
      nomVide: "Donnez un nom à la transformation.", jsonInvalide: "Règles (JSON) invalides : ",
      vide: "Les flux transformés par le hub apparaîtront ici quand une transformation sera créée.", inconnu: "La liste n’a pas pu être lue.",
      lecture: "Seuls les opérateurs et les administrateurs peuvent changer les transformations.",
      plus: "Nom et règles", choisir: "Transformation à modifier"
    },
    en: {
      diffusion: "Change saved. The caster configuration was not applied.",
      titre: "Transformations",
      phrase: "A relay that takes a base's stream and transforms it before republishing it under another name (…_C): reference position rewritten, messages filtered or spaced out.",
      nouvelle: "New transformation", cols: ["Streams", "What it does", "Status", ""], modifier: "Edit", arreter: "Stop", demarrer: "Start",
      arreterQ: function (n, src, dest) { return "Stop transformation “" + n + "”?\n" + src + " → " + dest + "\nThe transformed stream will stop."; },
      etat: { marche: "running", attente: "silent source", regles: "invalid rules", erreur: "in error", arretee: "stopped", inconnu: "no status" },
      editer: function (s, c) { return "Edit " + s + " → " + c; }, creer: "New transformation",
      nom: "What it does (name)", source: "Source", cible: "Published as", position: "Broadcast position",
      posRef: "Hub's validated reference", posBase: "The base's own (unchanged)", posFixe: "Fixed position (X, Y, Z)",
      msm7: "Keep MSM7 messages", glonass: "Keep GLONASS", eph: "Space out ephemerides (60 s)", active: "on", coupe: "off",
      json: "Rules (JSON)", jsonAide: "position_from_reference, rewrite_position [X, Y, Z] in metres, keep_types or drop_types (lists of RTCM types), min_interval_s {\"type\": seconds}.",
      enregistrer: "Save", annuler: "Cancel", supprimer: "Delete", creerBtn: "Create the transformation",
      supprimerQ: function (n) { return "Delete the transformation “" + n + "”? The published mountpoint disappears from the caster."; },
      cree: "Transformation created.", enregistree: "Transformation changed; it restarts with the new rules.", supprimee: "Transformation deleted.",
      demarree: "Transformation started.", arretee: "Transformation stopped.", echec: "Failed: ",
      mpInvalides: "Invalid mountpoints: letters, digits, “_”, “-”, “.”.", memeMp: "The published mountpoint must differ from the source.",
      nomVide: "Give the transformation a name.", jsonInvalide: "Invalid rules (JSON): ",
      vide: "Streams transformed by the hub will appear here when a transformation is created.", inconnu: "The list could not be read.",
      lecture: "Only operators and administrators can change transformations.",
      plus: "Name and rules", choisir: "Transformation to edit"
    }
  };
  // Choix en cours : id de la transformation éditée, ou "nouvelle" ; brouillon du formulaire.
  var choix = null, brouillon = null, message = null;

  function etatDe(x) {
    if (!x.enabled) { return ["warn", "arretee"]; }
    var s = String(x.status || "");
    if (!s) { return ["warn", "inconnu"]; }
    if (s.indexOf("actif") === 0) { return ["ok", "marche"]; }
    if (s.indexOf("en attente") === 0) { return ["warn", "attente"]; }
    if (s.indexOf("règles") === 0) { return ["err", "regles"]; }
    return ["err", "erreur"];
  }
  function contient(l, x) { return Array.isArray(l) && l.indexOf(x) >= 0; }
  // Règles → interrupteurs ; interrupteurs → règles (le reste des règles est gardé).
  function lireRegles(r) {
    r = r && typeof r === "object" ? r : {};
    var drop = Array.isArray(r.drop_types) ? r.drop_types : [];
    var mi = r.min_interval_s && typeof r.min_interval_s === "object" ? r.min_interval_s : {};
    return {
      position: r.position_from_reference ? "ref" : Array.isArray(r.rewrite_position) ? "fixe" : "base",
      msm7: !MSM7.some(function (t) { return contient(drop, t); }) && !(Array.isArray(r.keep_types) && r.keep_types.length && !MSM7.some(function (t) { return contient(r.keep_types, t); })),
      glonass: !GLONASS.some(function (t) { return contient(drop, t); }),
      eph: EPHEMERIDES.every(function (t) { return Number(mi[String(t)]) === 60; })
    };
  }
  function ecrireRegles(base, f) {
    var r = JSON.parse(JSON.stringify(base && typeof base === "object" ? base : {}));
    delete r.position_from_reference;
    if (f.position === "ref") { r.position_from_reference = true; delete r.rewrite_position; }
    else if (f.position === "base") { delete r.rewrite_position; }
    var garder = function (liste, on) {
      if (Array.isArray(r.keep_types) && r.keep_types.length) {
        r.keep_types = on ? Array.from(new Set(r.keep_types.concat(liste))).sort(function (a, b) { return a - b; }) :
          r.keep_types.filter(function (t) { return liste.indexOf(t) < 0; });
        return;
      }
      var d = Array.isArray(r.drop_types) ? r.drop_types.slice() : [];
      d = on ? d.filter(function (t) { return liste.indexOf(t) < 0; }) : Array.from(new Set(d.concat(liste)));
      if (d.length) { r.drop_types = d.sort(function (a, b) { return a - b; }); } else { delete r.drop_types; }
    };
    garder(MSM7, f.msm7);
    garder(GLONASS, f.glonass);
    var mi = r.min_interval_s && typeof r.min_interval_s === "object" ? r.min_interval_s : {};
    EPHEMERIDES.forEach(function (t) { if (f.eph) { mi[String(t)] = 60; } else if (Number(mi[String(t)]) === 60) { delete mi[String(t)]; } });
    if (Object.keys(mi).length) { r.min_interval_s = mi; } else { delete r.min_interval_s; }
    if (Array.isArray(r.keep_types) && !r.keep_types.length) { delete r.keep_types; }
    return r;
  }
  // Interrupteur (span, nom « libellé : état ») ; pour un opérateur, rôle
  // « switch », aria-checked et tabindex="0" (quatrième amendement), sinon rôle « img »
  // (rien à manier). État dans data-on.
  function interrupteur(id, libelle, on, t, op) {
    var etat = on ? "true" : "false";
    return '<div style="display:flex;align-items:center;gap:12px"><span class="interrupteur" id="' + id + '" role="' + (op ? "switch" : "img") + '" data-on="' + etat + '"' +
      (op ? ' aria-checked="' + etat + '" tabindex="0"' : "") +
      ' aria-label="' + libelle + " : " + (on ? t.active : t.coupe) +
      '"><span></span></span><span style="font-size:14px">' + libelle + "</span></div>";
  }
  function editeur(lg, t, d, x, op) {
    var esc = VR.esc, nouv = !x;
    var b = brouillon || (x ? { nom: x.name, source: x.source_mount, cible: x.target_mount, regles: x.rules || {} } : { nom: "", source: "", cible: "", regles: { position_from_reference: true } });
    var f = lireRegles(b.regles);
    var opts = [["ref", t.posRef], ["base", t.posBase]].concat(f.position === "fixe" ? [["fixe", t.posFixe]] : []);
    var dis = op ? "" : " disabled";
    var champs = '<div class="fg fg3"><div class="fd "><label for="f443187">' + t.source + '</label><input id="f443187" value="' + esc(b.source) + '"' + (nouv ? ' list="tr-mps" autocomplete="off"' : " readonly") + dis + "></div>" +
      '<div class="fd "><label for="f641586">' + t.cible + '</label><input id="f641586" value="' + esc(b.cible) + '"' + (nouv ? "" : " readonly") + dis + "></div>" +
      '<div class="fd "><label for="f825156">' + t.position + '</label><select id="f825156"' + dis + ">" + opts.map(function (o) {
        return '<option value="' + o[0] + '"' + (f.position === o[0] ? " selected" : "") + ">" + o[1] + "</option>";
      }).join("") + "</select></div></div>";
    var bascules = '<div style="margin-top:14px;display:flex;flex-direction:column;gap:10px">' + interrupteur("tr-msm7", t.msm7, f.msm7, t, op) + interrupteur("tr-glo", t.glonass, f.glonass, t, op) +
      interrupteur("tr-eph", t.eph, f.eph, t, op) + "</div>";
    var json = '<details style="margin-top:14px"><summary style="cursor:pointer;font-size:14px">' + t.json + '</summary><div class="fd" style="margin-top:10px"><label for="tr-json">' + t.json +
      '</label><textarea id="tr-json" rows="6" spellcheck="false" style="padding:10px 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:400 13px \'IBM Plex Mono\',monospace"' + dis + ">" +
      esc(JSON.stringify(b.regles, null, 2)) + '</textarea><span class="hint">' + t.jsonAide + "</span></div></details>";
    var actions = op ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.bouton(nouv ? t.creerBtn : t.enregistrer, { primaire: true, icone: "enregistrer", attrs: ' id="tr-ok"' }) +
      VR.bouton(t.annuler, { attrs: ' id="tr-annuler"' }) + "</div>" : "";
    var titre = nouv ? t.creer : t.editer(esc(x.source_mount), esc(x.target_mount));
    return '<section class="p c12">' + VR.tete("reglages", titre) + champs + bascules + actions + "</section>";
  }
  // Partie ajoutée (ajout) : choix de la transformation et marche/arrêt sur le téléphone, nom,
  // règles JSON, « Supprimer », liste des points de montage proposés pour la source.
  function plus(t, d, x, op, liste) {
    var esc = VR.esc, nouv = !x;
    var b = brouillon || (x ? { nom: x.name, regles: x.rules || {} } : { nom: "", regles: { position_from_reference: true } });
    var dis = op ? "" : " disabled";
    var choixTel = VR.tel() && liste.length ? '<div class="fd" style="margin-bottom:14px"><label for="tr-choix">' + t.choisir + '</label><select id="tr-choix">' +
      (nouv ? '<option value="nouvelle" selected>' + t.creer + "</option>" : "") + liste.map(function (y) {
        return '<option value="' + esc(String(y.id)) + '"' + (x && y.id === x.id ? " selected" : "") + ">" + esc(y.source_mount) + " → " + esc(y.target_mount) + "</option>";
      }).join("") + "</select>" + (x && op ? '<span style="display:flex;gap:8px;flex-wrap:wrap;margin-top:6px">' + VR.bouton(x.enabled ? t.arreter : t.demarrer, { attrs: ' id="tr-marche"' }) + "</span>" : "") + "</div>" : "";
    var nom = '<div class="fd"><label for="tr-nom">' + t.nom + '</label><input id="tr-nom" value="' + esc(b.nom) + '"' + dis + "></div>";
    var json = '<details style="margin-top:14px"><summary style="cursor:pointer;font-size:14px">' + t.json + '</summary><div class="fd" style="margin-top:10px"><label for="tr-json">' + t.json +
      '</label><textarea id="tr-json" rows="6" spellcheck="false" style="padding:10px 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:400 13px \'IBM Plex Mono\',monospace"' + dis + ">" +
      esc(JSON.stringify(b.regles, null, 2)) + '</textarea><span class="hint">' + t.jsonAide + "</span></div></details>";
    var fin = op ? (x && !x.enabled ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.bouton(t.supprimer, { attrs: ' id="tr-suppr"' }) + "</div>" : "") :
      '<p style="margin:14px 0 0;font-size:13px;color:var(--mut)">' + t.lecture + "</p>";
    var datalist = nouv && d.mps ? '<datalist id="tr-mps">' + d.mps.map(function (m) { return '<option value="' + esc(m) + '">'; }).join("") + "</datalist>" : "";
    return '<!-- vigie:ajouts --><div class="g"><section class="p c12">' + VR.tete("reglages", t.plus) + choixTel + nom + json + fin + datalist + "</section></div>";
  }

  Vigie.page({
    onglet: "caster.html", sous: "transformations.html",
    titre: { fr: "Transformations", en: "Transformations" },
    destination: function (id, main, d, o) {
      if (id !== "nouvelle" || !d.me || (d.me.role !== "admin" && d.me.role !== "operator")) { return; }
      // Ne pas effacer une saisie si le raccourci est pris depuis cette même page.
      if (!brouillon) { choix = "nouvelle"; message = null; o.rendre(); }
      var source = main.querySelector("#f443187");
      if (source) { source.focus(); }
    },
    intervalle: 15000,
    eteints: function (d) { return d ? VR.eteints(d.vbs) : null; },
    charger: function (api) {
      return Promise.all([VR.lire(api, "/api/v1/me"), api("/api/v1/transforms").catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return null; }),
        VR.lire(api, "/api/v1/bases?limit=2000"), VR.lireVbs(api)]).then(function (r) {
        return { vbs: r[3], me: r[0], liste: Array.isArray(r[1]) ? r[1] : null, mps: r[2] && Array.isArray(r[2].items) ? r[2].items.map(function (b) { return b.mountpoint; }) : null };
      });
    },
    contenu: function (lg, d, o) {
      var t = TXT[lg], esc = o.esc, op = d.me && (d.me.role === "admin" || d.me.role === "operator"), tel = VR.tel();
      var liste = d.liste || [];
      if (choix !== "nouvelle" && !liste.some(function (x) { return x.id === choix; })) { choix = liste.length ? liste[0].id : (op ? "nouvelle" : null); brouillon = null; }
      var actions = op ? VR.bouton(t.nouvelle, { primaire: true, icone: "plus" }) : "";
      var corps;
      if (!d.liste) { corps = VR.inconnu(lg, t.inconnu); }
      else if (!liste.length) { corps = VR.vide("vide", VR.VIDE_TXT[lg].rien, t.vide); }
      else if (tel) {
        corps = liste.map(function (x) {
          var e = etatDe(x);
          return VR.ligneTel(esc(x.source_mount) + " → " + esc(x.target_mount), VR.point(e[0], t.etat[e[1]]), esc(x.name));
        }).join("");
      } else {
        corps = '<div class="tbl"><table style="min-width:800px"><thead><tr>' + t.cols.map(function (c) { return "<th>" + c + "</th>"; }).join("") + "</tr></thead><tbody>" +
          liste.map(function (x) {
            var e = etatDe(x);
            return '<tr><td class="m">' + esc(x.source_mount) + " → " + esc(x.target_mount) + '</td><td style="white-space:normal">' + esc(x.name) + "</td><td>" + VR.point(e[0], t.etat[e[1]]) +
              "</td><td>" + (op ? '<span style="display:flex;gap:8px;flex-wrap:wrap">' + VR.bouton(t.modifier) + VR.bouton(x.enabled ? t.arreter : t.demarrer) + "</span>" : "") + "</td></tr>";
          }).join("") + "</tbody></table></div>";
      }
      var x = liste.find(function (y) { return y.id === choix; });
      var msg = message ? VR.message(message.sorte, message.texte) : "";
      var edite = choix !== null && (x || choix === "nouvelle");
      return VR.ph(t.titre, t.phrase, actions) + msg + '<div class="g"><section class="p c12">' + VR.tete("recharger", t.titre, d.liste ? esc(VR.nombre(liste.length, lg)) : null) + corps + "</section>" +
        (edite ? editeur(lg, t, d, x, op) : "") + "</div>" + (edite ? plus(t, d, x, op, liste) : "");
    },
    brancher: function (main, d, o) {
      VR.suivre(o);
      VR.brancherReessayer(main, o);
      var t = TXT[o.langue()], liste = d.liste || [];
      var dire = function (sorte, texte) { message = { sorte: sorte, texte: texte }; o.rendre(); };
      var echec = function (e) { dire("err", t.echec + VR.raison(e, o.langue())); };
      var nouvelle = main.querySelector(".ph button");
      if (nouvelle) { nouvelle.addEventListener("click", function () { choix = "nouvelle"; brouillon = null; message = null; o.rendre(); var c = main.ownerDocument.getElementById("f443187"); if (c) { c.focus(); } }); }
      var marche = function (x, bt) {
        if (x.enabled && !VR.confirmer(t.arreterQ(x.name, x.source_mount, x.target_mount))) { return; }
        bt.disabled = true;
        o.api("/api/v1/transforms/" + encodeURIComponent(x.id), { methode: "PATCH", corps: { enabled: !x.enabled } }).then(function (r) {
          message = r && r.warning ? { sorte: "warn", texte: t.diffusion } : { sorte: "ok", texte: x.enabled ? t.arretee : t.demarree }; o.rafraichir();
        }, function (e) { bt.disabled = false; echec(e); });
      };
      // Boutons de chaque ligne du tableau, dans l'ordre de la liste.
      main.querySelectorAll(".g > section:first-child tbody tr").forEach(function (ligne, i) {
        var x = liste[i], b = ligne.querySelectorAll("button");
        if (!x || b.length < 2) { return; }
        b[0].addEventListener("click", function () {
          choix = x.id; brouillon = null; message = null; o.rendre();
          var s = main.ownerDocument.getElementById("f825156"); if (s) { s.scrollIntoView({ block: "center" }); s.focus(); }
        });
        b[1].addEventListener("click", function () { marche(x, b[1]); });
      });
      var x = liste.find(function (y) { return y.id === choix; });
      var $ = function (id) { return main.ownerDocument.getElementById(id); };
      // Téléphone : choix de la transformation à modifier, marche et arrêt (partie ajoutée).
      var ch = $("tr-choix");
      if (ch) {
        ch.addEventListener("change", function () {
          var y = liste.find(function (z) { return String(z.id) === ch.value; });
          choix = y ? y.id : "nouvelle"; brouillon = null; message = null; o.rendre(); var n = $("tr-choix"); if (n) { n.focus(); }
        });
      }
      var bm = $("tr-marche");
      if (bm && x) { bm.addEventListener("click", function () { marche(x, bm); }); }
      // Brouillon : ce qui est tapé reste à l'écran entre deux relectures.
      var lire = function () {
        var f = { position: $("f825156") ? $("f825156").value : "base", msm7: $("tr-msm7") && $("tr-msm7").getAttribute("data-on") === "true",
          glonass: $("tr-glo") && $("tr-glo").getAttribute("data-on") === "true", eph: $("tr-eph") && $("tr-eph").getAttribute("data-on") === "true" };
        var base;
        try { base = JSON.parse($("tr-json").value); } catch (e) { base = null; }
        return { nom: $("tr-nom") ? $("tr-nom").value : "", source: $("f443187") ? $("f443187").value.trim() : "", cible: $("f641586") ? $("f641586").value.trim() : "",
          regles: base === null ? null : ecrireRegles(base, f), json: $("tr-json") ? $("tr-json").value : "" };
      };
      ["tr-msm7", "tr-glo", "tr-eph"].forEach(function (id) {
        var s = $(id);
        if (!s || s.getAttribute("tabindex") === null) { return; }
        var basculer = function () {
          s.setAttribute("data-on", s.getAttribute("data-on") === "true" ? "false" : "true");
          var b = lire(); if (b.regles) { brouillon = b; } o.rendre(); var n = $(id); if (n) { n.focus(); }
        };
        s.addEventListener("click", basculer);
        s.addEventListener("keydown", function (e) { if (e.key === " " || e.key === "Enter") { e.preventDefault(); basculer(); } });
      });
      var sel = $("f825156");
      if (sel) { sel.addEventListener("change", function () { var b = lire(); if (b.regles) { brouillon = b; } o.rendre(); }); }
      ["tr-nom", "f443187", "f641586"].forEach(function (id) {
        var c = $(id);
        if (c) { c.addEventListener("input", function () { var b = lire(); brouillon = { nom: b.nom, source: b.source, cible: b.cible, regles: b.regles || (brouillon && brouillon.regles) || (x ? x.rules : {}) }; }); }
      });
      var js = $("tr-json");
      if (js) {
        js.addEventListener("change", function () {
          var r;
          try { r = JSON.parse(js.value); } catch (e) { dire("err", t.jsonInvalide + e.message); return; }
          if (!r || typeof r !== "object" || Array.isArray(r) || Object.keys(r).some(function (k) { return CLES.indexOf(k) < 0; })) { dire("err", t.jsonInvalide + CLES.join(", ")); return; }
          var b = lire(); brouillon = { nom: b.nom, source: b.source, cible: b.cible, regles: r }; message = null; o.rendre();
        });
      }
      var annuler = $("tr-annuler");
      if (annuler) { annuler.addEventListener("click", function () { brouillon = null; message = null; if (choix === "nouvelle") { choix = null; } o.rendre(); }); }
      var ok = $("tr-ok");
      if (ok) {
        ok.addEventListener("click", function () {
          var b = lire();
          if (!b.regles) { dire("err", t.jsonInvalide + "JSON"); return; }
          if (!b.nom.trim()) { dire("warn", t.nomVide); return; }
          ok.disabled = true;
          if (choix === "nouvelle") {
            if (!MP_RE.test(b.source) || !MP_RE.test(b.cible)) { ok.disabled = false; dire("warn", t.mpInvalides); return; }
            if (b.source === b.cible) { ok.disabled = false; dire("warn", t.memeMp); return; }
            o.api("/api/v1/transforms", { methode: "POST", corps: { name: b.nom.trim(), source_mount: b.source, target_mount: b.cible, rules: b.regles, enabled: true } }).then(function (r) {
              choix = r && r.id !== undefined ? r.id : null; brouillon = null; message = r && r.warning ? { sorte: "warn", texte: t.diffusion } : { sorte: "ok", texte: t.cree }; o.rafraichir();
            }, function (e) { ok.disabled = false; echec(e); });
          } else {
            o.api("/api/v1/transforms/" + encodeURIComponent(x.id), { methode: "PATCH", corps: { name: b.nom.trim(), rules: b.regles } }).then(function (r) {
              brouillon = null; message = r && r.warning ? { sorte: "warn", texte: t.diffusion } : { sorte: "ok", texte: t.enregistree }; o.rafraichir();
            }, function (e) { ok.disabled = false; echec(e); });
          }
        });
      }
      var sup = $("tr-suppr");
      if (sup && x) {
        sup.addEventListener("click", function () {
          if (!VR.confirmer(t.supprimerQ(x.name))) { return; }
          o.api("/api/v1/transforms/" + encodeURIComponent(x.id), { methode: "DELETE" }).then(function (r) {
            choix = null; brouillon = null; message = r && r.warning ? { sorte: "warn", texte: t.diffusion } : { sorte: "ok", texte: t.supprimee }; o.rafraichir();
          }, echec);
        });
      }
    }
  });
})();
