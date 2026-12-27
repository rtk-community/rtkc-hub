// SPDX-License-Identifier: AGPL-3.0-or-later
// Bases > Rovers témoins. Une requête groupée, aucun abonnement NTRIP depuis le navigateur.
(function () {
  "use strict";
  function bilan(d, decalage) {
    var suivi = window.VigieContinuite, ordre = suivi.ordre;
    var n = { ok: 0, incident: 0, absent: 0, muettes: 0, lacunes: 0, comptees: 0 };
    var items = d.items.map(function (x) {
      var p = suivi.mesure(x.hub, d.at, decalage || 0, true);
      var externe = suivi.mesure(x.externe, d.at, decalage || 0, false);
      var temoin = suivi.choisir(p, externe, true), e = temoin && temoin.etat;
      var groupe = !e ? "absent" : e === "ok" ? "ok" : "incident";
      n[groupe]++;
      if (x.live === false) { n.muettes++; }
      if (p && Number.isSafeInteger(p.lacunes)) { n.comptees++; n.lacunes += p.lacunes; }
      return { x: x, etat: e, hub: p, externe: externe, temoin: temoin, groupe: groupe,
        rang: groupe === "incident" ? ordre.indexOf(e) : groupe === "absent" ? 7 : 8 };
    }).sort(function (a, b) { return a.rang - b.rang || a.x.mp.localeCompare(b.x.mp); });
    return { items: items, n: n };
  }

  // Une liste de 500 points relue toutes les 20 s laisserait expirer
  // systématiquement les mesures externes, dont la validité est de 15 s.
  // Anticiper la prochaine échéance avec 1 s de marge, sans boucler sur
  // un témoin en panne ni interroger chaque point individuellement.
  function rythme(d) {
    var intervalle = d.items.length >= 500 ? 20000 : d.items.length >= 50 ? 15000 : 10000;
    function adapter(fin) {
      if (fin > 0) { intervalle = Math.max(10000, Math.min(intervalle, fin - 1000)); }
    }
    d.items.forEach(function (x) {
      adapter(window.VigieContinuite.validite(x.hub, d.at, true));
      adapter(window.VigieContinuite.validite(x.externe, d.at, false));
    });
    return intervalle;
  }

  function filtrer(items, texte, groupe) {
    var q = texte.trim().toLowerCase();
    return items.filter(function (v) {
      return (!groupe || v.groupe === groupe || v.etat === groupe) && v.x.mp.toLowerCase().includes(q);
    });
  }

  function ajouter(parent, tag, texte, css) {
    var e = document.createElement(tag);
    if (texte !== null) { e.textContent = texte; }
    if (css) { e.style.cssText = css; }
    parent.appendChild(e);
    return e;
  }

  function panneau(parent, lg, detail) {
    function l(fr, en) { return lg === "en" ? en : fr; }
    var noms = {
      ok: l("En progression", "Progressing"), silence: l("Silence", "Silent"), fige: l("Flux figé", "Frozen"),
      pertes: l("Interruption", "Gap"), retard: l("En retard", "Late"), invalide: l("Inexploitable", "Invalid"),
      degrade: l("Dégradé", "Degraded"), absent: l("Non mesuré", "Unmeasured")
    };
    function nom(v) { return noms[v] || "—"; }
    var style = "min-height:42px;padding:8px 12px;border:1px solid var(--line);border-radius:8px;background:var(--p);color:var(--ink);font:inherit;";
    var resume = ajouter(parent, "div", null, "display:grid;grid-template-columns:repeat(auto-fit,minmax(126px,1fr));gap:10px;margin:12px 0");
    var info = ajouter(parent, "div", null, "font-size:14px;line-height:1.55");
    var outils = ajouter(parent, "div", null, "display:flex;flex-wrap:wrap;gap:8px;margin:15px 0");
    var recherche = ajouter(outils, "input", null, style + "flex:1;min-width:120px");
    recherche.type = "search";
    recherche.placeholder = l("Rechercher une base", "Find a base");
    recherche.setAttribute("aria-label", recherche.placeholder);
    var filtre = ajouter(outils, "select", null, style + "max-width:100%");
    filtre.setAttribute("aria-label", l("État du témoin", "Monitor status"));
    [["", l("Tous les états", "All states")], ["incident", l("Anomalies", "Incidents")],
      ["fige", noms.fige], ["pertes", noms.pertes], ["absent", noms.absent], ["ok", noms.ok]]
      .forEach(function (x) { ajouter(filtre, "option", x[1]).value = x[0]; });
    var liste = ajouter(parent, "div", null), page = 0, taille = 40, vue;
    var bas = ajouter(parent, "div", null, "display:flex;align-items:center;justify-content:space-between;margin:12px 0;gap:6px;flex-wrap:wrap");
    var avant = ajouter(bas, "button", l("Précédent", "Previous"), style);
    var numero = ajouter(bas, "span", null);
    var apres = ajouter(bas, "button", l("Suivant", "Next"), style);
    ajouter(parent, "p", l("Le témoin intégré lit la sortie du caster par fenêtres de 10 s. Les lacunes sont estimées par cadence. Le trajet d’un rover distant peut différer.",
      "The Hub reads caster output in 10 s windows. Missing epochs are inferred from rate. A remote rover path can differ."), "color:var(--mut);font-size:13px");
    function dessiner() {
      liste.replaceChildren();
      var lignes = filtrer(vue ? vue.items : [], recherche.value, filtre.value);
      page = Math.max(0, Math.min(page, Math.ceil(lignes.length / taille) - 1));
      avant.disabled = !page; apres.disabled = (page + 1) * taille >= lignes.length;
      numero.textContent = lignes.length ? (page * taille + 1) + " – " + Math.min((page + 1) * taille, lignes.length) + " / " + lignes.length : "0";
      if (!lignes.length && vue) {
        ajouter(liste, "p", vue.items.length ? l("Aucun résultat.", "No results.") :
          l("Aucune liaison confirmée admissible.", "No eligible confirmed pairing."));
      }
      lignes.slice(page * taille, (page + 1) * taille).forEach(function (v) {
        var x = v.x, p = v.temoin, local = v.hub;
        var distant = !!p && p === v.externe;
        var ligne = ajouter(liste, "div", null, "display:grid;grid-template-columns:repeat(auto-fit,minmax(min(150px,100%),1fr));gap:9px;padding:14px 0;border-top:1px solid var(--line);font-size:14px;overflow-wrap:anywhere");
        function cellule(texte, suite, couleur) {
          var el = ajouter(ligne, "div", null);
          var titre = ajouter(el, "strong", texte, "display:block;color:" + (couleur || "inherit"));
          ajouter(el, "small", suite, "display:block;font-size:12px;margin-top:3px;color:var(--mut)");
          return titre;
        }
        var source = x.live === true ? l("Source visible", "Source visible") :
          x.live === false ? l("Source muette", "Silent source") : l("Source inconnue", "Source unknown");
        var lien = ajouter(cellule(null, source), "a", x.mp, "color:inherit;text-decoration:underline;text-underline-offset:3px");
        lien.href = "base.html#" + encodeURIComponent(x.mp) + "/recepteurs";
        if (detail) { lien.onclick = function (ev) { ev.preventDefault(); detail(x); }; }
        var profil = local && local.pas ? "RTCM " + local.station + " · " + (1000 / local.pas) + " Hz" : "—";
        if (v.externe) {
          profil = distant ? "Hub · " + nom(local ? local.etat : "absent") :
            l("Externe · ", "External · ") + nom(v.externe.etat);
        } else if (x.externe && x.externe.at) {
          profil = l("Mesure externe périmée", "External reading expired");
        }
        cellule((distant ? l("Externe · ", "External · ") : "Hub · ") + nom(v.etat || v.groupe), profil,
          v.groupe === "incident" ? "var(--warn)" : v.groupe === "ok" ? "var(--ok)" : "var(--mut)");
        var recues = p && Number.isFinite(p.recues) ? p.recues + l(" époques", " epochs") : "—";
        var pertes = p && Number.isFinite(p.lacunes) ? l("Lacunes estimées ", "Estimated gaps ") + p.lacunes : "—";
        if (distant && p.comparees && Number.isFinite(p.pertes)) {
          pertes = l("Absences vérifiées ", "Verified missing ") + p.pertes + " / " + p.comparees;
        }
        cellule(recues, pertes);
        var conseil = !x.live && x.live !== null ? l("Vérifier la sortie Station", "Check Station output") :
          !v.etat ? l("Vérifier le lecteur", "Check reader") :
          v.etat === "ok" ? l("Suivi actif", "Monitoring active") :
          distant && local && local.etat === "ok" ? l("Vérifier la liaison externe", "Check external link") :
          v.etat === "fige" ? l("Contrôler la source", "Check source") : l("Voir la fiche", "Open details");
        cellule(conseil, p && p.at ? new Date(p.at).toLocaleTimeString(l("fr-FR", "en-GB")) : "—");
      });
    }
    recherche.oninput = filtre.onchange = function () { page = 0; dessiner(); };
    avant.onclick = function () { page--; dessiner(); };
    apres.onclick = function () { page++; dessiner(); };
    return function actualiser(d, erreur, age) {
      resume.replaceChildren(); info.replaceChildren(); vue = null;
      if (erreur || !d || !d.installed) {
        info.textContent = erreur || l("Suivi automatique non installé sur ce Hub.", "Automatic monitoring is not installed on this Hub.");
        dessiner(); return;
      }
      vue = bilan(d, age);
      var n = vue.n;
      function carte(label, nombre, couleur) {
        var bloc = ajouter(resume, "div", null, "padding:13px;border:1px solid var(--line);border-radius:12px");
        ajouter(bloc, "small", label, "font-size:13px;color:var(--mut)");
        ajouter(bloc, "strong", nombre, "display:block;font-size:25px;margin-top:5px;color:" + couleur);
      }
      carte(l("Points appairés", "Paired points"), vue.items.length, "var(--ink)");
      carte(noms.ok, n.ok, "var(--ok)");
      carte(l("Anomalies", "Incidents"), n.incident, "var(--warn)");
      carte(l("Sans mesure", "Unmeasured"), n.absent, "var(--ink)");
      carte(l("Sources muettes", "Silent sources"), d.caster_up ? n.muettes : "—", "var(--ink)");
      var invite = n.muettes && !n.incident ? l("Vérifier les sources qui ont cessé de diffuser.", "Check silent sources.") :
        n.incident ? l("Contrôler les anomalies en tête de liste.", "Check incidents at the top of the list.") :
        n.absent ? l("Vérifier les points sans mesure.", "Check unmeasured points.") :
        n.ok ? l("Les témoins du Hub progressent.", "Hub monitors are progressing.") : "";
      ajouter(info, "strong", invite);
      ajouter(info, "div", (d.caster_up ? "" : l("Caster non observable · ", "Caster unavailable · ")) +
        (n.comptees ? n.lacunes + l(" époques manquantes estimées au Hub sur ", " estimated missing epochs at the Hub across ") +
          n.comptees + l(" points dans la dernière fenêtre.", " points in the latest window.") :
          l("Aucune cadence mesurable dans la dernière fenêtre.", "No measurable rate in the last window.")));
      dessiner();
    };
  }

  function ouvrir(main, api, lg) {
    var en = lg === "en", url = location.href;
    var dlg = ajouter(main.closest(".app") || document.body, "dialog", null,
      "width:min(980px,96vw);box-sizing:border-box;max-height:90vh;overflow:auto;background:var(--p);color:var(--ink);border:1px solid var(--line);border-radius:16px;padding:16px");
    var h = ajouter(dlg, "div", null, "display:flex;justify-content:space-between;align-items:center;gap:8px");
    var titre = en ? "Network · Monitor rovers" : "Réseau · Rovers témoins";
    ajouter(h, "strong", titre, "font-size:20px");
    dlg.setAttribute("aria-label", titre);
    var fermer = ajouter(h, "button", en ? "Close" : "Fermer", "cursor:pointer;min-height:42px;padding:0 12px");
    var rendu = panneau(dlg, lg), prochain, expiration, age, intervalle = 10000;
    function nettoyer() {
      clearTimeout(prochain); clearTimeout(expiration); clearTimeout(age);
      window.removeEventListener("hashchange", quitter);
      dlg.remove();
    }
    function quitter() { dlg.close(); nettoyer(); }
    dlg.addEventListener("close", nettoyer);
    fermer.addEventListener("click", quitter);
    window.addEventListener("hashchange", quitter);
    dlg.showModal();
    rendu(null, en ? "Loading…" : "Lecture…");
    async function lire() {
      if (!dlg.open || !dlg.isConnected || location.href !== url) { quitter(); return; }
      if (!document.hidden) {
        var debut = Date.now();
        try {
          var d = await api("/api/v1/bases-live?continuity=true");
          if (!dlg.open || !dlg.isConnected || location.href !== url) { return; }
          if (!d || Date.now() - debut > 5000 || (d.installed !== false &&
              (!d.installed || !Array.isArray(d.items) || !Number.isFinite(Date.parse(d.at))))) { throw new Error(); }
          clearTimeout(age); clearTimeout(expiration);
          if (!d.installed) { rendu(d); return; }
          intervalle = rythme(d);
          // Les fins de fenêtre SQL sont alignées sur la seconde.
          // Reclasser uniquement à l'expiration d'une mesure.
          var echeances = new Set();
          d.items.forEach(function (x) {
            echeances.add(window.VigieContinuite.validite(x.hub, d.at, true));
            echeances.add(window.VigieContinuite.validite(x.externe, d.at, false));
          });
          function rendre() {
            var ecoule = Math.max(0, Date.now() - debut), prochaine = Infinity;
            rendu(d, null, ecoule);
            echeances.forEach(function (fin) {
              if (fin > ecoule) { prochaine = Math.min(prochaine, fin); }
            });
            if (prochaine < intervalle + 5000) { age = setTimeout(rendre, prochaine - ecoule); }
          }
          rendre();
          expiration = setTimeout(function () {
            clearTimeout(age);
            rendu(null, en ? "Reading expired." : "Mesure périmée.");
          }, intervalle + 5000 - (Date.now() - debut));
        } catch (_) {
          clearTimeout(age); clearTimeout(expiration);
          rendu(null, en ? "Monitoring unavailable. Check access." : "Vue indisponible. Vérifier les accès.");
        }
      }
      if (dlg.open && dlg.isConnected) { prochain = setTimeout(lire, Math.max(5000, intervalle - (debut ? Date.now() - debut : 0))); }
    }
    lire();
  }
  window.VigieReseau = { ouvrir: ouvrir, panneau: panneau, bilan: bilan, filtrer: filtrer, rythme: rythme };
})();
