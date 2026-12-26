// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Textes légaux » : données du hub (routes propres au hub C) :
//   GET /api/v1/legal (documents, cases et leur état), PUT /api/v1/legal/fields (cases remplies),
//   GET/PUT /api/v1/legal/{kind}?lang=fr|en (modèle, texte modifié, aperçu),
//   POST /api/v1/legal/{kind}/publish?lang= (publication, refusée tant qu'une case manque).
// Partie ajoutée, avec ses éléments : « Modifier le texte… » (texte propre à l'installation, ou retour
// au modèle) dans une fenêtre de dialogue.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var T = {
    fr: {
      titre: "Textes légaux", desc: "Les textes que voient les utilisateurs du réseau. Les modèles sont prêts : il reste à remplir les cases propres à votre organisation.",
      voir: "Voir comme un utilisateur", publier: "Publier", documents: "Documents",
      aRemplir: function (n) { return n + (n > 1 ? " cases à remplir" : " case à remplir"); },
      aSauver: "Enregistrez le brouillon avant de publier.",
      publie: function (j) { return "complet · publié le " + j; }, aPublier: "complet · pas encore publié", modifiePublie: function (j) { return "complet · modifié depuis le " + j; },
      langues: "Langues : français, anglais. Chaque case remplie sert aux deux langues.",
      aRemplirAide: "À remplir", aRemplirAvec: function (h) { return "À remplir : " + h; }, choisir: "À choisir",
      apercu: "APERÇU DU TEXTE", avis: "Ces modèles aident à ne rien oublier ; ils ne remplacent pas l’avis d’un juriste.",
      enregistrer: "Enregistrer le brouillon", enregistre: "Cases enregistrées : elles servent à tous les documents, dans les deux langues.",
      possibleQuand: function (n) { return "Publication possible quand " + (n > 1 ? "les " + n + " cases seront remplies." : "la case sera remplie."); },
      pret: "Toutes les cases sont remplies : le texte peut être publié.", publieOk: function (t) { return "« " + t + " » publié en français et en anglais."; },
      pasPublie: "Ce texte n’est pas encore publié : voici ce que verrait un utilisateur après publication.", fermer: "Fermer",
      texte: "Modifier le texte…", texteT: "Texte du document", texteAide: "Écrit en Markdown ; les cases s’écrivent {{nom}}. Le texte modifié remplace le modèle pour cette langue.",
      modele: "Revenir au modèle", texteOk: "Texte enregistré.", annuler: "Annuler", inconnues: function (l) { return "Cases inconnues dans le texte : " + l + "."; },
      refuse: "Le hub a refusé une partie du texte (balisage non permis) : elle ne sera pas montrée.",
      nonDesigne: "Non désigné", designe: "Désigné", nomDe: function (l) { return l + " : nom et adresse"; }
    },
    en: {
      titre: "Legal texts", desc: "The texts the network's users see. The templates are ready: only the fields specific to your organisation remain to fill.",
      voir: "View as a user", publier: "Publish", documents: "Documents",
      aRemplir: function (n) { return n + (n > 1 ? " fields to fill in" : " field to fill in"); },
      aSauver: "Save the draft before publishing.",
      publie: function (j) { return "complete · published " + j; }, aPublier: "complete · not published yet", modifiePublie: function (j) { return "complete · changed since " + j; },
      langues: "Languages: French, English. Each filled field serves both languages.",
      aRemplirAide: "To fill in", aRemplirAvec: function (h) { return "To fill in: " + h; }, choisir: "To choose",
      apercu: "TEXT PREVIEW", avis: "These templates help you forget nothing; they do not replace advice from a lawyer.",
      enregistrer: "Save draft", enregistre: "Fields saved: they serve every document, in both languages.",
      possibleQuand: function (n) { return "Publishing becomes possible once " + (n > 1 ? "the " + n + " fields are filled." : "the field is filled."); },
      pret: "Every field is filled: the text can be published.", publieOk: function (t) { return "“" + t + "” published in French and English."; },
      pasPublie: "This text is not published yet: here is what a user would see once published.", fermer: "Close",
      texte: "Edit the text…", texteT: "Document text", texteAide: "Written in Markdown; fields are written {{name}}. The edited text replaces the template for this language.",
      modele: "Back to the template", texteOk: "Text saved.", annuler: "Cancel", inconnues: function (l) { return "Unknown fields in the text: " + l + "."; },
      refuse: "The hub refused part of the text (markup not allowed): it will not be shown.",
      nonDesigne: "Not appointed", designe: "Appointed", nomDe: function (l) { return l + ": name and address"; }
    }
  };
  // Identifiants des champs repris (les autres : « tl-<case> »).
  var IDS = { organisation: "f172243", forme_juridique: "f88005", siege: "f357827", responsable: "f506328", contact: "f107364", identification: "f799608", hebergeur: "f933557", dpo: "f739529" };
  var ORDRE = ["organisation", "forme_juridique", "siege", "responsable", "contact", "identification", "hebergeur", "dpo"];
  var choisi = (location.hash || "").replace(/^#/, "") || null;
  function idDe(k) { return IDS[k] || "tl-" + k; }
  function admin(d) { return d.me && d.me.role === "admin"; }
  function minuscule(s) { return s ? s.charAt(0).toLowerCase() + s.slice(1) : s; }
  function sansPoint(s) { return String(s || "").replace(/\.$/, ""); }
  function majuscule(t) { return t ? t.charAt(0).toUpperCase() + t.slice(1) : t; }
  // Les options n'ont pas d'attribut value (balisage de base) : le texte affiché, dans l'une ou
  // l'autre langue, redonne le code de la case.
  function codeDe(f, v) {
    if (f.type !== "choice") { return v; }
    var o = (f.options || []).filter(function (c) { return c.code === v || majuscule(c.fr) === v || majuscule(c.en) === v; })[0];
    return o ? o.code : "";
  }

  // Case facultative (f.optional, comme le délégué à la protection des données) : une liste « Non
  // désigné / Désigné », puis, si « Désigné », une saisie du nom (identifiant « tl-<case> »).
  // Vide, les textes disent f.empty_text (le hub l'écrit de même, src/legal.c).
  function designe(f, x) {
    var choix = S.brouillon(idDe(f.key), f.value ? x.designe : x.nonDesigne);
    return choix === x.designe || choix === T.fr.designe || choix === T.en.designe;
  }
  function valeurDe(f, x) {
    if (f.optional) { return designe(f, x) ? String(S.brouillon("tl-" + f.key, f.value || "")).trim() : ""; }
    return codeDe(f, S.brouillon(idDe(f.key), f.value || ""));
  }

  function etatDoc(e, x, lg) {
    if (e.missing_n) { return S.etat("warn", x.aRemplir(e.missing_n)); }
    if (e.published_at && e.state === "pret") { return S.etat("warn", Vigie.esc(x.modifiePublie(S.jourMois(new Date(e.published_at), lg)))); }
    if (e.published_at) { return S.etat("ok", Vigie.esc(x.publie(S.jourMois(new Date(e.published_at), lg)))); }
    return S.etat("ok", x.aPublier);
  }
  // Libellé d'une case choisie dans la langue de la page.
  function valeurLue(f, lg) {
    if (f.type === "choice") {
      var o = (f.options || []).filter(function (c) { return c.code === f.value; })[0];
      return o ? o[lg] || o.fr : f.value;
    }
    return f.value;
  }
  // Aperçu : paragraphes du texte, cases remplies en clair, cases manquantes surlignées.
  function apercu(doc, champs, lg, x) {
    var esc = Vigie.esc, md = (doc && doc.text_md) || "";
    var paras = md.split(/\n\s*\n/).map(function (p) { return p.trim(); }).filter(function (p) { return p && !/^#/.test(p) && !/^\*[^*].*\*$/.test(p); });
    var corps = paras.map(function (p, i) {
      var h = esc(p).replace(/\{\{([a-z_0-9]+)\}\}/g, function (t, k) {
        var f = champs[k];
        var v = f ? valeurDe(f, x) : "";
        if (f && !v && f.optional && !designe(f, x)) { return esc(lg === "en" ? f.empty_text_en || "" : f.empty_text || ""); }
        if (f && v) {
          var lu = valeurLue({ type: f.type, options: f.options, value: v }, lg);
          return k === "organisation" ? '<b style="color:var(--ink)">' + esc(lu) + "</b>" : esc(lu);
        }
        return '<mark style="background:color-mix(in srgb,var(--warn) 22%,transparent);color:var(--ink);padding:0 4px;border-radius:4px;border-bottom:2px dashed var(--warn)">[' +
          esc(minuscule(f ? (lg === "en" ? f.label_en : f.label) : k)) + "]</mark>";
      });
      return '<p style="margin:' + (i === paras.length - 1 ? "0" : "0 0 10px") + '">' + h + "</p>";
    }).join("");
    return '<div style="margin-top:20px;padding:20px 22px;border-radius:12px;background:var(--p2);border:1px solid var(--line);font-size:14px;line-height:1.7;color:var(--ink2)"><div style="font:600 12px ' +
      "'IBM Plex Mono',ui-monospace,monospace;letter-spacing:.08em;color:var(--mut);margin-bottom:10px\">" + x.apercu + "</div>" + corps + "</div>";
  }

  function facultative(f, lg, x, ok) {
    var esc = Vigie.esc, oui = designe(f, x), lib = esc(lg === "en" ? f.label_en : f.label), dis = ok ? "" : " disabled";
    var choix = S.champ(idDe(f.key), lib, oui ? x.designe : x.nonDesigne, {
      choix: [[x.nonDesigne, x.nonDesigne], [x.designe, x.designe]], etat: oui !== !!f.value ? "mod" : "", attrs: dis
    });
    if (!oui) { return choix; }
    var id = "tl-" + f.key, v = S.brouillon(id, f.value || ""), vide = !String(v).trim(), aide = lg === "en" ? f.help_en : f.help;
    return choix + S.champ(id, esc(x.nomDe(lg === "en" ? f.label_en : f.label)), v, {
      aide: vide ? esc(x.aRemplirAide) : aide ? esc(aide) : null, etat: vide ? "bad" : v !== (f.value || "") ? "mod" : "",
      attrs: (vide ? ' aria-invalid="true"' : "") + dis
    });
  }

  function contenu(lg, d) {
    var x = T[lg], esc = Vigie.esc, l = d.liste, doc = d.doc && d.doc[lg];
    S.debut();
    var docs = (l && l.documents) || [];
    var cour = docs.filter(function (k) { return k.kind === d.kind; })[0];
    // La publication porte toujours sur les deux versions.
    var manquantes = cour ? Math.max(cour.fr.missing_n, cour.en.missing_n) : 0;
    var raisons = manquantes ? x.possibleQuand(manquantes) : "";
    var attrs = ' id="tl-publier" aria-describedby="tl-raison"' + (raisons ? " disabled" : "");
    var tete = S.enTete(x.titre, x.desc, cour ? S.bouton(x.voir, { icone: "oeil", act: "voir" }) + (admin(d) ? S.bouton(x.publier, { plein: true, icone: "ok", act: "publier", attrs: attrs }) : "") : "");
    if (!cour) { return tete + '<div class="g">' + S.vide(lg, "c12", "boitier", x.documents, "inconnu", "") + "</div>"; }
    tete += '<div id="tl-raison" role="status">' + (raisons ? S.message("warn", raisons) : "") + "</div>";
    var liste = docs.map(function (k) {
      var on = k.kind === d.kind, e = k[lg] || k.fr;
      return '<a href="#"' + (on ? ' aria-current="page"' : "") + ' style="display:flex;flex-direction:column;gap:4px;padding:12px 14px;border-radius:12px;border:1px solid ' +
        (on ? "var(--ink2)" : "transparent") + ";background:" + (on ? "var(--p2)" : "transparent") + ';color:var(--ink)"><span style="font-size:14.5px;font-weight:600">' +
        esc(lg === "en" ? k.title_en : k.title) + "</span>" + etatDoc(e, x, lg) + "</a>";
    }).join("") + '<div style="margin-top:12px;padding-top:12px;border-top:1px solid var(--line);font-size:13px;color:var(--mut)">' + x.langues + "</div>";
    var champs = {};
    ((l && l.fields) || []).forEach(function (f) { champs[f.key] = f; });
    var cles = [];
    String((doc && doc.text_md) || "").replace(/\{\{([a-z_0-9]+)\}\}/g, function (t, k) { if (cles.indexOf(k) < 0) { cles.push(k); } return t; });
    // Ordre des cases : celui du balisage de base pour les cases qu'il montre, puis celui du hub.
    var ordre = ((l && l.fields) || []).map(function (f) { return f.key; }).filter(function (k) { return cles.indexOf(k) >= 0 && champs[k].type !== "auto"; });
    var rang = function (k) { var i = ORDRE.indexOf(k); return i < 0 ? ORDRE.length : i; };
    ordre = ordre.map(function (k, i) { return [k, i]; }).sort(function (a, b) { return rang(a[0]) - rang(b[0]) || a[1] - b[1]; }).map(function (e) { return e[0]; });
    var ok = admin(d);
    var fds = ordre.map(function (k) {
      if (champs[k].optional) { return facultative(champs[k], lg, x, ok); }
      var f = champs[k], id = idDe(k), v = codeDe(f, S.brouillon(id, f.value || "")), aide = lg === "en" ? f.help_en : f.help;
      var vide = !String(v).trim();
      var hint = vide ? (aide ? x.aRemplirAvec(minuscule(sansPoint(aide))) : x.aRemplirAide) : aide;
      var o = { aide: hint ? esc(hint) : null, etat: vide ? "bad" : v !== (f.value || "") ? "mod" : "", attrs: (vide ? ' aria-invalid="true"' : "") + (ok ? "" : " disabled") };
      if (f.type === "choice") {
        o.choix = (vide ? [["", x.choisir]] : []).concat((f.options || []).map(function (c) { return [c.code, esc(majuscule(c[lg] || c.fr))]; }));
      }
      return S.champ(id, esc(lg === "en" ? f.label_en : f.label), v, o);
    }).join("");
    var manque = (cour[lg] || cour.fr).missing_n;
    // Sur téléphone, l'éditeur est en pleine largeur (sans « c9 »).
    largeur = telephone();
    var editeur = (largeur ? '<section class="p ">' : '<section class="p c9" style="grid-column:span 9">') + S.tete("reglages", esc(lg === "en" ? cour.title_en : cour.title), manque ? x.aRemplir(manque) : "") +
      (fds ? '<div class="fg fg2">' + fds + "</div>" : "") + apercu(doc, champs, lg, x) +
      (doc && doc.unknown && doc.unknown.length ? S.message("warn", esc(x.inconnues(doc.unknown.join(", ")))) : "") + (doc && doc.html_refused ? S.message("warn", x.refuse) : "") +
      '<p style="margin:16px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + x.avis + "</p>" +
      (ok ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:18px">' + S.bouton(x.enregistrer, { act: "enregistrer" }) +
        '<span style="align-self:center;font-size:13px;color:var(--mut)">' + (manquantes ? x.aRemplir(manquantes) : x.pret) + "</span></div>" : "") + S.annonce("legal") + "</section>";
    // « Modifier le texte… » (ajout) : partie ajoutée, après les panneaux de base
    // (<!-- vigie:ajouts -->, protocole de comparaison v2).
    var texte = ok ? S.panneau("c12", "reglages", x.texteT, "", '<p style="margin:0;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.texteAide + "</p>" +
      S.rangee(S.bouton(x.texte, { act: "texte" }))) : "";
    return tete + '<div class="g">' + S.panneau("c3", "boitier", x.documents, String(docs.length), liste) + editeur + "</div>" + S.ajouts(texte);
  }

  function charger(api) {
    return Promise.all([api("/api/v1/me"), api("/api/v1/legal")]).then(function (r) {
      var docs = r[1].documents || [];
      var kind = docs.some(function (k) { return k.kind === choisi; }) ? choisi : docs.length ? docs[0].kind : null;
      if (!kind) { return { me: r[0], liste: r[1], kind: null, doc: null }; }
      var c = "/api/v1/legal/" + encodeURIComponent(kind) + "?lang=";
      return Promise.all([api(c + "fr"), api(c + "en")]).then(function (dd) { return { me: r[0], liste: r[1], kind: kind, doc: { fr: dd[0], en: dd[1] } }; });
    });
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], api = outils.api, esc = Vigie.esc;
    S.suivre(main, outils);
    rendreLa = outils.rendre;
    var docs = (d.liste && d.liste.documents) || [];
    main.querySelectorAll("section.c3 > a").forEach(function (a, i) {
      a.addEventListener("click", function (ev) {
        ev.preventDefault();
        if (!docs[i] || docs[i].kind === d.kind) { return; }
        choisi = docs[i].kind;
        history.replaceState(null, "", "#" + choisi);
        outils.rafraichir();
      });
    });
    var champs = ((d.liste && d.liste.fields) || []).filter(function (f) { return f.type !== "auto"; });
    var publier = main.querySelector("#tl-publier"), raison = main.querySelector("#tl-raison");
    if (publier && !publier.disabled) {
      // Ne pas publier la version enregistrée sous un brouillon encore en cours.
      var verifier = function () {
        var modifie = champs.some(function (f) {
          var el = main.querySelector("#" + idDe(f.key));
          if (!el) { return false; }
          var v = f.optional ? valeurDe(f, x) : codeDe(f, el.value.trim());
          return v !== (f.value || "");
        });
        publier.disabled = modifie;
        raison.textContent = modifie ? x.aSauver : "";
      };
      verifier();
      main.addEventListener("input", verifier);
      main.addEventListener("change", verifier);
    }
    // Aperçu mis à jour sur place quand une case change (le reste de la page n'est pas réécrit : la
    // saisie en cours n'est jamais perdue).
    var tousChamps = {};
    ((d.liste && d.liste.fields) || []).forEach(function (f) { tousChamps[f.key] = f; });
    main.addEventListener("change", function (ev) {
      var vieux = Array.prototype.filter.call(main.querySelectorAll("section > div"), function (e) { return e.firstElementChild && e.firstElementChild.textContent === x.apercu; })[0];
      if (!ev.target.closest(".fd")) { return; }
      // Case facultative : « Désigné » montre la saisie du nom, « Non désigné » la retire.
      if (champs.some(function (f) { return f.optional && ev.target.id === idDe(f.key); })) { outils.rendre(); return; }
      if (!vieux) { return; }
      var t = document.createElement("div");
      t.innerHTML = apercu(d.doc && d.doc[lg], tousChamps, lg, x);
      vieux.replaceWith(t.firstChild);
    });
    var c = "/api/v1/legal/" + encodeURIComponent(d.kind || "");
    var actions = {
      reessayer: function () { outils.rafraichir(); },
      enregistrer: function (b) {
        var corps = {}, n = 0;
        champs.forEach(function (f) {
          var el = main.querySelector("#" + idDe(f.key));
          if (!el) { return; }
          var v = f.optional ? valeurDe(f, x) : codeDe(f, el.value.trim());
          if (v !== (f.value || "")) { corps[f.key] = v ? v : null; n += 1; }
        });
        if (!n) { S.annoncer("legal", "ok", x.enregistre); outils.rendre(); return; }
        b.disabled = true;
        api("/api/v1/legal/fields", { methode: "PUT", corps: corps }).then(function () {
          S.oublier(champs.map(function (f) { return idDe(f.key); }).concat(champs.map(function (f) { return "tl-" + f.key; })));
          S.annoncer("legal", "ok", x.enregistre);
          outils.rafraichir();
        }, function (e) { S.annoncer("legal", "err", esc(e.message)); outils.rendre(); });
      },
      publier: function (b) {
        var cour = docs.filter(function (k) { return k.kind === d.kind; })[0];
        var m = cour ? Math.max(cour.fr.missing_n, cour.en.missing_n) : 1;
        if (m) { S.annoncer("legal", "warn", x.possibleQuand(m)); outils.rendre(); return; }
        b.disabled = true;
        api(c + "/publish?lang=fr", { methode: "POST" }).then(function () { return api(c + "/publish?lang=en", { methode: "POST" }); }).then(function () {
          S.annoncer("legal", "ok", esc(x.publieOk(lg === "en" ? cour.title_en : cour.title)));
          outils.rafraichir();
        }, function (e) { S.annoncer("legal", "err", esc(e.message)); outils.rafraichir(); });
      },
      voir: function (b) {
        var doc = d.doc[lg] || {};
        var v = S.dialogue(esc(doc.title || ""), (doc.published_at ? "" : S.message("warn", x.pasPublie)) + '<div data-texte style="margin-top:14px;font-size:14px;line-height:1.7;color:var(--ink2)"></div>',
          [[x.fermer, { plein: true }, null]], b);
        // HTML écrit par le hub (Markdown contrôlé, balisage non permis refusé) ; aucun script ne peut s'exécuter (politique de la page).
        if (v) { v.querySelector("[data-texte]").innerHTML = doc.html || ""; }
      },
      texte: function (b) {
        var doc = d.doc[lg] || {};
        var v = S.dialogue(x.texteT, '<div class="fg" style="margin-top:14px"><div class="fd"><label for="tl-md">' + esc(doc.title || "") + '</label><textarea id="tl-md" rows="14" aria-describedby="tl-mdh" style="font-family:' +
          S.MONO + ';font-size:13px;min-height:240px"></textarea><span class="hint" id="tl-mdh">' + esc(x.texteAide) + "</span></div></div>",
        [[x.annuler, null, null], [x.modele, null, function () {
          return api(c + "?lang=" + lg, { methode: "PUT", corps: { draft_md: null } }).then(function () { S.annoncer("legal", "ok", x.texteOk); outils.rafraichir(); });
        }], [x.enregistrer, { plein: true, icone: "ok" }, function (w) {
          return api(c + "?lang=" + lg, { methode: "PUT", corps: { draft_md: w.querySelector("#tl-md").value } }).then(function () { S.annoncer("legal", "ok", x.texteOk); outils.rafraichir(); });
        }]], b);
        if (v) { v.querySelector("#tl-md").value = doc.text_md || ""; }
      }
    };
    S.relier(main, actions);
  }

  function telephone() { return window.matchMedia("(max-width: 700px)").matches; }
  var largeur = null, rendreLa = null;
  window.addEventListener("resize", function () { if (largeur !== null && telephone() !== largeur && rendreLa) { rendreLa(); } });

  Vigie.page({ onglet: "serveur.html", sous: "textes-legaux.html", titre: { fr: "Textes légaux", en: "Legal texts" }, charger: charger, intervalle: 600000,
    contenu: contenu, brancher: brancher });
})();
