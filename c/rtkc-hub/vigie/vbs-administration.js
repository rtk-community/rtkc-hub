// SPDX-License-Identifier: AGPL-3.0-or-later
// Vues chargées à l’ouverture seulement. Les droits et l’activation sont vérifiés par le Hub C.
/* global VR, Vigie */
var VigieVbsAdmin = (function () {
  "use strict";
  var racine = "/api/v1/vbs/";
  var vues = {
    bases: ["Bases retenues et écartées", "Included and excluded bases"],
    coordinates: ["Références des bases", "Base references"],
    probes: ["Sondes VBS", "VBS probes"],
    rovers: ["Rovers VBS", "VBS rovers"]
  };
  function permis(d) {
    return d && d.me && ["viewer", "operator", "admin"].indexOf(d.me.role) >= 0 &&
      !d.erreurMode && !d.demoVbs && !Vigie.demo() && d.reg && d.reg.administration === true &&
      d.vbs && typeof d.vbs.enabled === "boolean";
  }
  function boutons(lg, d) {
    if (!permis(d)) { return ""; }
    return '<div class="g"><section class="p c12" data-vbs="administration">' +
      VR.tete("vbs", lg === "fr" ? "Administration VBS" : "VBS administration", "") +
      '<div class="va-actions">' + Object.keys(vues).map(function (k) {
        return VR.bouton(vues[k][lg === "fr" ? 0 : 1], { attrs: ' data-va="' + k + '"' });
      }).join("") + "</div></section></div>";
  }
  function ouvrir(k, main, d, o) {
    if (!Object.hasOwn(vues, k) || !permis(d) || main.querySelector("dialog.va")) { return; }
    var fr = o.langue() === "fr", editeur = d.me.role === "admin" || d.me.role === "operator";
    var fen = document.createElement("dialog"), ecrit = false, lecture = 0, page = 0, taille = 25, liste = [];
    function t(a, b) { return fr ? a : b; }
    function actif() { return fen.open && fen.isConnected && permis(d); }
    function creer(tag, parent, texte) {
      var el = document.createElement(tag);
      if (texte !== undefined) { el.textContent = texte; }
      parent.appendChild(el);
      return el;
    }
    function bouton(parent, texte, action, id) {
      var b = creer("button", parent, texte);
      b.type = "button";
      b.dataset.action = id;
      b.onclick = action;
      return b;
    }
    function champ(parent, nom, titre, type) {
      var l = creer("label", parent, titre);
      var c = creer("input", l);
      c.name = nom;
      c.type = type;
      c.autocomplete = "off";
      return c;
    }
    fen.className = "va";
    fen.setAttribute("aria-label", vues[k][fr ? 0 : 1]);
    fen.dataset.vue = k;
    main.appendChild(fen);
    var haut = creer("div", fen);
    haut.className = "va-actions";
    creer("h2", haut, vues[k][fr ? 0 : 1]);
    var fermer = bouton(haut, t("Fermer", "Close"), function () { fen.close(); }, "fermer");
    fermer.autofocus = true;
    fen.oncancel = function (ev) { if (ecrit) { ev.preventDefault(); } };
    var modifie = false;
    fen.onclose = function () {
      ++lecture;
      fen.remove();
      if (modifie) { o.rafraichir(); }
    };
    var annonce = creer("p", fen);
    annonce.setAttribute("role", "status");
    var corps = creer("fieldset", fen);
    var outils = creer("div", corps);
    outils.className = "va-actions";
    var recherche = champ(outils, "q", t("Filtrer", "Filter"), "search");
    var relire = bouton(outils, t("Actualiser", "Refresh"), charger, "actualiser");
    var etat = creer("p", corps), lignes = creer("div", corps), nav = creer("div", corps);
    nav.className = "va-actions";
    var precedent = bouton(nav, t("Précédent", "Previous"), function () { page--; afficher(); }, "precedent");
    var suivant = bouton(nav, t("Suivant", "Next"), function () { page++; afficher(); }, "suivant");
    recherche.oninput = function () { page = 0; afficher(); };
    function valeur(x, unite) {
      return x === undefined || x === null || x === "" ? "—" : String(x) + (unite || "");
    }
    function oui(v) { return v === true ? t("oui", "yes") : v === false ? t("non", "no") : "—"; }
    function champs(x) {
      if (k === "bases") {
        return [valeur(x.mountpoint), t("Retenue", "Included") + " · " + oui(x.included),
          t("En direct", "Live") + " · " + oui(x.live), t("Référence fiable", "Trusted reference") + " · " + oui(x.trusted),
          valeur(x.family), valeur(x.coord_frame), (x.excluded_because || []).join(", ")];
      }
      if (k === "coordinates") {
        return [valeur(x.mountpoint), valeur(x.document), valeur(x.reference_frame), valeur(x.quality),
          valeur(x.imported_at), x.known === false ? t("Base inconnue", "Unknown base") : ""];
      }
      if (k === "probes") {
        return [valeur(x.name), x.enabled ? t("Active", "Enabled") : t("Suspendue", "Paused"), valeur(x.state),
          t("Score sur 1 h", "1 h score") + " · " + valeur(x.score_1h), valeur(x.last_qc_at), valeur(x.served_by)];
      }
      // Ni adresse ni position dans cette vue.
      return ["Rover " + valeur(x.session_id), "VBS · " + oui(x.vbs_active), valeur(x.virtual_mountpoint),
        "FIX · " + valeur(x.fix_pct, " %"), t("Délai avant FIX", "Time to FIX") + " · " + valeur(x.ttff_s, " s"),
        t("Pertes de FIX", "FIX losses") + " · " + valeur(x.fix_losses), t("Durée", "Duration") + " · " + valeur(x.duration_s, " s")];
    }
    function afficher() {
      if (!liste) { return; }
      var q = recherche.value.toLowerCase().trim();
      var resultat = q ? liste.filter(function (x) { return champs(x).join(" ").toLowerCase().includes(q); }) : liste;
      page = Math.max(0, Math.min(page, Math.ceil(resultat.length / taille) - 1));
      var debut = page * taille, fin = Math.min(debut + taille, resultat.length);
      lignes.replaceChildren();
      etat.textContent = fin ? (debut + 1) + " – " + fin + " / " + resultat.length :
        (q ? t("Aucun résultat", "No matches") : t("Aucune entrée", "No entries"));
      nav.hidden = resultat.length <= taille;
      precedent.disabled = !page;
      suivant.disabled = fin >= resultat.length;
      resultat.slice(debut, fin).forEach(function (x) {
        var card = creer("article", lignes), c = champs(x);
        creer("strong", card, c.shift());
        creer("p", card, c.filter(Boolean).join(" · "));
        if (!editeur) { return; }
        if (k === "coordinates") {
          bouton(card, t("Retirer", "Remove"), function () {
            envoyer("DELETE", "coordinates/" + encodeURIComponent(x.mountpoint), undefined,
              t("Retirer cette référence", "Remove this reference") + " · " + x.mountpoint + " ?");
          }, "retirer");
        }
        if (k === "probes") {
          var chemin = "probes/" + encodeURIComponent(x.id);
          var action = x.enabled ? t("Suspendre", "Pause") : t("Réactiver", "Resume");
          bouton(card, action, function () { envoyer("PATCH", chemin, { enabled: !x.enabled }, action + " · " + x.name + " ?"); }, "activer");
          bouton(card, t("Supprimer", "Delete"), function () {
            envoyer("DELETE", chemin, undefined, t("Supprimer la sonde", "Delete probe") + " · " + x.name + " ?");
          }, "supprimer");
        }
      });
    }
    function charger() {
      if (!actif()) { return; }
      var n = ++lecture;
      relire.disabled = true;
      liste = null;
      lignes.replaceChildren();
      nav.hidden = true;
      etat.textContent = t("Chargement…", "Loading…");
      o.api(racine + k).then(function (r) {
        if (!actif() || n !== lecture) { return; }
        if (!Array.isArray(r)) { throw new Error(t("Réponse inattendue", "Unexpected response")); }
        liste = r;
        afficher();
      }).catch(function (err) {
        if (actif() && n === lecture) { etat.textContent = t("Lecture impossible", "Read failed") + " · " + VR.raison(err, o.langue()); }
      }).finally(function () { if (n === lecture) { relire.disabled = false; } });
    }
    function envoyer(verbe, chemin, objet, question, fait) {
      if (!editeur || ecrit || !actif() || !VR.confirmer(question) || !actif()) { return; }
      ecrit = corps.disabled = fermer.disabled = true;
      annonce.textContent = t("Envoi…", "Sending…");
      fen.scrollTop = 0;
      o.api(racine + chemin, { methode: verbe, corps: objet }).then(function (r) {
        if (!actif()) { return; }
        modifie = true;
        annonce.textContent = fait ? fait(r) : t("Modification enregistrée.", "Change saved.");
        charger();
      }).catch(function (err) {
        if (actif()) { annonce.textContent = t("Échec", "Failed") + " · " + VR.raison(err, o.langue()); }
      }).finally(function () { ecrit = corps.disabled = fermer.disabled = false; });
    }
    if (editeur && k === "probes") {
      var form = creer("form", corps);
      creer("h3", form, t("Nouvelle sonde", "New probe"));
      var nom = champ(form, "name", t("Nom", "Name"), "text");
      nom.required = true;
      nom.pattern = "[A-Za-z0-9_\\-]{1,40}";
      var lat = champ(form, "lat", "Latitude", "number"), lon = champ(form, "lon", "Longitude", "number");
      var alt = champ(form, "alt", t("Altitude en mètres (100 par défaut)", "Altitude in metres (default 100)"), "number");
      lat.min = -90; lat.max = 90; lon.min = -180; lon.max = 180;
      lat.required = lon.required = true;
      lat.step = lon.step = alt.step = "any";
      creer("button", form, t("Créer la sonde", "Create probe")).type = "submit";
      form.onsubmit = function (ev) {
        ev.preventDefault();
        var objet = { name: nom.value, lat: lat.valueAsNumber, lon: lon.valueAsNumber };
        if (alt.value !== "") { objet.alt = alt.valueAsNumber; }
        envoyer("POST", "probes", objet, t("Créer la sonde", "Create probe") + " · " + nom.value + " ?", function () {
          form.reset();
          recherche.value = "";
          return t("Sonde créée.", "Probe created.");
        });
      };
    }
    if (editeur && k === "coordinates") {
      creer("h3", corps, t("Importer des coordonnées ECEF", "Import ECEF coordinates"));
      creer("p", corps, t("Fichier JSON avec un objet sources indexé par point de montage et les champs x_m, y_m, z_m en mètres. Ajoutez reference_frame, le repère des coordonnées : une base sans repère prend celui du hub. Un point inconnu peut être enregistré.", "JSON file with a sources object keyed by mountpoint and x_m, y_m, z_m in metres. Add reference_frame, the frame of the coordinates: a base without one takes the hub’s. Unknown mountpoints may be stored."));
      var fichier = champ(corps, "document", t("Document JSON", "JSON document"), "file");
      fichier.accept = ".json,application/json";
      var apercu = creer("p", corps), documentLu = null;
      var importer = bouton(corps, t("Importer", "Import"), function () {
        if (!documentLu) { return; }
        envoyer("PUT", "coordinates", documentLu, t("Importer ces références et remplacer celles portant les mêmes noms ?", "Import these references and replace those with matching names?"), function (r) {
          fichier.value = ""; documentLu = null; apercu.textContent = ""; importer.disabled = true;
          return t("Enregistrées dans le Hub", "Saved in the Hub") + " · " + r.applied +
            t(" — inconnues", " — unknown") + " · " + (r.unknown_mountpoints.join(", ") || "0") +
            t(" — refusées", " — refused") + " · " + (r.refused.join(", ") || "0") +
            t(". Vérifiez les références appliquées dans l’état du moteur.", ". Check applied references in the engine status.");
        });
      }, "importer");
      importer.disabled = true;
      fichier.onchange = async function () {
        var f = fichier.files[0];
        importer.disabled = true;
        documentLu = null;
        apercu.textContent = "";
        if (!f) { return; }
        try {
          var doc = JSON.parse(await f.text());
          if (!actif() || f !== fichier.files[0]) { return; }
          if (!doc || !doc.sources || typeof doc.sources !== "object" || Array.isArray(doc.sources)) { throw new Error(); }
          var points = Object.keys(doc.sources);
          if (!points.length) { throw new Error(); }
          apercu.textContent = points.length + " · " + points.slice(0, 10).join(", ") + (points.length > 10 ? "…" : "");
          var sans = points.filter(function (p) { var x = doc.sources[p]; return !x || typeof x.reference_frame !== "string" || !x.reference_frame; }).length;
          if (sans) {
            apercu.textContent += " — " + t("sans repère, supposées en ", "without a frame, assumed to be in ") + (d.vbs.frame || "ETRF2000") + " · " + sans;
          }
          documentLu = doc;
          importer.disabled = false;
        } catch (e) {
          if (f === fichier.files[0]) { apercu.textContent = t("Document illisible ou sans sources.", "Invalid document or missing sources."); }
        }
      };
      bouton(corps, t("Régénérer les fichiers", "Regenerate files"), function () {
        envoyer("POST", "reload", undefined, t("Régénérer les fichiers et demander le recalcul ?", "Regenerate files and request recomputation?"), function (r) {
          return (r.regenerated ? t("Fichiers régénérés.", "Files regenerated.") : t("Fichiers inchangés.", "Files unchanged.")) +
            t(" Vérifiez les références appliquées dans l’état du moteur.", " Check the applied references in the engine status.");
        });
      }, "regenerer");
    }
    fen.showModal();
    charger();
  }
  return {
    boutons: boutons,
    brancher: function (main, d, o) {
      main.querySelectorAll("button[data-va]").forEach(function (b) {
        b.addEventListener("click", function () { ouvrir(b.dataset.va, main, d, o); });
      });
    },
    destination: function (id, main, d, o) {
      if (id.startsWith("vbs-")) { ouvrir(id.slice(4), main, d, o); }
    }
  };
})();
