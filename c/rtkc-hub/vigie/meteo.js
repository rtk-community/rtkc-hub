// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Météo et ionosphère : la page, le bandeau d'état et ce que les
// panneaux ont en commun (interrupteurs, champs, volets, barre « Enregistrer »). Un fichier par panneau :
// meteo-source.js (Open-Meteo), meteo-bases.js (bases couvertes), meteo-iono.js (ionosphère), meteo-tropo.js (troposphère).
// Tout est éteint d'origine. La page ne fait que des lectures à l'ouverture ; un interrupteur envoie un
// seul PUT, au clic ; « Enregistrer » ne sert qu'aux champs. Aucune requête de la page ne sort du hub,
// aucune ne lit les rovers. Une seule lecture peut faire agir le hub : celle de l'indice Kp, faite
// seulement quand il est allumé (le hub télécharge alors son fichier, au plus toutes les 15 minutes). Aucune couleur en dur : seulement les couleurs de la feuille de style.
/* global Vigie, VR, Systeme, VigieMeteoSource, VigieMeteoBases, VigieMeteoIono, VigieMeteoTropo */
(function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc;
  var PANNEAUX = [VigieMeteoSource, VigieMeteoBases, VigieMeteoIono, VigieMeteoTropo];
  var T = {
    fr: {
      titre: "Météo et ionosphère",
      phrase: "Ce que le temps et l’ionosphère changent pour vos bases. Rien ne remplace vos mesures GNSS.",
      active: "activé", coupe: "coupé", deuxPoints: " : ",
      origine: "Éteint d’origine",
      rien: "Le hub ne contacte aucun service météo. Rien ne sort.",
      verriez: "Ce que vous pouvez allumer aujourd’hui :",
      apports: ["l’agitation de l’ionosphère mesurée par vos propres bases (ROTI) et l’indice Kp, affichés sur cette page ;",
        "l’export des retards troposphériques (SINEX-TRO), à télécharger dans la fiche de chaque base ;",
        "la comparaison de ces retards avec une station du réseau EPN, à lire dans la fiche de chaque base ;",
        "la météo du modèle pour chaque base dont le propriétaire est d’accord, à lire dans la fiche de la base ;",
        "un essai d’Open-Meteo sur un lieu public, avec la valeur reçue."],
      aVenir: "À venir, pas encore dans cette version :",
      futurs: ["un avis quand la neige, le vent ou l’orage menacent une antenne."],
      accord: "Une base n’est interrogée que si son propriétaire a donné son accord.",
      allumer: "Pour allumer : un interrupteur par partie, juste dessous.",
      seulAdmin: "Seul un administrateur peut changer ces réglages.",
      parties: function (n, m) { return n + (n > 1 ? " parties" : " partie") + " sur " + m; },
      resume: function (nom, etat) { return nom + " : " + etat; },
      avance: "Avancé",
      aucun: "Aucun champ à enregistrer.",
      changements: function (n) { return n + (n > 1 ? " changements à enregistrer." : " changement à enregistrer."); },
      annuler: "Annuler", enregistrer: "Enregistrer", enregistre: "Enregistré.",
      refuse: function (r) { return "Le hub a refusé : " + r; },
      bascule: function (nom, on) { return nom + " : " + (on ? "activé" : "coupé") + "."; },
      corrige: function (nom) { return "Corrigez d’abord le champ « " + nom + " »."; },
      absent: "Ce hub ne propose pas ces réglages : la page ne montre rien de plus."
    },
    en: {
      titre: "Weather and ionosphere",
      phrase: "What weather and the ionosphere change for your bases. Nothing replaces your GNSS measurements.",
      active: "on", coupe: "off", deuxPoints: ": ",
      origine: "Off by default",
      rien: "The hub contacts no weather service. Nothing goes out.",
      verriez: "What you can turn on today:",
      apports: ["the ionosphere activity measured by your own bases (ROTI) and the Kp index, shown on this page;",
        "the tropospheric delay export (SINEX-TRO), to download from each base’s page;",
        "the comparison of these delays with a station of the EPN network, to read on each base’s page;",
        "the model weather for each base whose owner agrees, to read on the base’s page;",
        "an Open-Meteo try on a public place, with the value received."],
      aVenir: "Coming later, not in this version yet:",
      futurs: ["a notice when snow, wind or storms threaten an antenna."],
      accord: "A base is queried only if its owner has given consent.",
      allumer: "To turn on: one switch per part, just below.",
      seulAdmin: "Only an administrator can change these settings.",
      parties: function (n, m) { return n + (n > 1 ? " parts" : " part") + " out of " + m; },
      resume: function (nom, etat) { return nom + ": " + etat; },
      avance: "Advanced",
      aucun: "No field to save.",
      changements: function (n) { return n + (n > 1 ? " changes to save." : " change to save."); },
      annuler: "Cancel", enregistrer: "Save", enregistre: "Saved.",
      refuse: function (r) { return "The hub refused: " + r; },
      bascule: function (nom, on) { return nom + ": " + (on ? "on" : "off") + "."; },
      corrige: function (nom) { return "First correct the field “" + nom + "”."; },
      absent: "This hub does not offer these settings: the page shows nothing more."
    }
  };

  // Volets ouverts ou fermés par la personne : gardés d'un rendu à l'autre.
  var ouverts = {};
  var focusApres = null, enCours = false;

  function admin(d) { return !!(d.me && d.me.role === "admin"); }

  // Durée lisible : « 40 min », « 7 h 13 », « 2 j ».
  function duree(s, lg) {
    if (typeof s !== "number" || !isFinite(s) || s < 0) { return "—"; }
    if (s < 3600) { return Math.max(1, Math.round(s / 60)) + " min"; }
    if (s >= 172800) { return Math.floor(s / 86400) + (lg === "en" ? " d" : " j"); }
    return Math.floor(s / 3600) + " h " + String(Math.floor((s % 3600) / 60)).padStart(2, "0");
  }

  // Outils donnés à chaque panneau.
  function outilsPanneau(lg, d) {
    var x = T[lg], ok = admin(d);
    var M = {
      lg: lg, x: x, admin: ok, duree: duree,
      // Interrupteur : vert et curseur à droite quand c'est allumé, contour et curseur à gauche sinon.
      // Pour un administrateur, un vrai bouton (rôle « switch ») ; sinon une image qui montre l'état.
      inter: function (b) {
        var on = !!b.on, nom = esc(b.titre + x.deuxPoints + (on ? x.active : x.coupe));
        if (ok && !b.fige) {
          return '<button type="button" class="interrupteur gd" role="switch" aria-checked="' + on + '" data-on="' + on + '" data-ms="' + esc(b.cle) +
            '" aria-label="' + nom + '" style="border:0;padding:0;margin-top:2px"><span></span></button>';
        }
        return '<span class="interrupteur" role="img" data-on="' + on + '" aria-label="' + nom + '" style="margin-top:2px"><span></span></span>';
      },
      // Rangée d'un interrupteur : nom, état en mots, texte, message de la dernière action.
      rangee: function (b, texte, apres) {
        return '<div class="reg" data-partie="' + esc(b.cle) + '">' + M.inter(b) + '<div style="flex:1 1 auto;min-width:0"><div class="rgt">' + esc(b.titre) +
          '</div><div class="rgx">' + texte + "</div>" + S.annonce("sw." + b.cle) + (apres || "") + "</div>" +
          (VR.tel() ? "" : '<span class="etq" style="flex:none">' + (b.on ? x.active : x.coupe) + "</span>") + "</div>";
      },
      valeur: function (c) { return S.brouillon(c.id, c.hub); },
      // Un champ est contrôlé dès qu'il change (ou qu'un champ dont il dépend change). Une valeur gardée par
      // le hub et laissée telle quelle n'est pas rejugée ici : c'est le hub qui l'a acceptée.
      erreur: function (c) { return c.verif && (S.modifie(c.id, c.hub) || (c.depend && c.depend())) ? c.verif(String(M.valeur(c)).trim()) : null; },
      modifie: function (c) { return !!S.modifie(c.id, c.hub); },
      champ: function (c) {
        var err = M.erreur(c);
        return S.champ(c.id, esc(c.libelle), M.valeur(c), { aide: esc(err || c.aide || ""), etat: err ? "bad" : S.modifie(c.id, c.hub),
          attrs: (c.attrs || "") + (err ? ' aria-invalid="true"' : "") + (ok ? "" : " disabled"), choix: c.choix, valeurs: !!c.choix });
      },
      // Volet « Avancé » (ou volet d'un panneau) : fermé d'origine, l'état choisi est gardé.
      volet: function (id, resume, corps, defaut) {
        var ouvert = Object.prototype.hasOwnProperty.call(ouverts, id) ? ouverts[id] : !!defaut;
        return '<details data-mv="' + id + '"' + (ouvert ? " open" : "") + ' style="margin-top:14px"><summary style="cursor:pointer;min-height:44px;display:flex;align-items:center;gap:8px;font-size:14px;font-weight:600"><span style="color:var(--mut);display:flex">' +
          VR.ico(VR.I.reglages, { taille: 16 }) + "</span>" + resume + '</summary><div style="margin-top:6px">' + corps + "</div></details>";
      },
      note: function (texte) { return '<p style="margin:12px 0 0;font-size:13px;line-height:1.55;color:var(--ink2)">' + texte + "</p>"; },
      alerte: function (sorte, texte) { return S.message(sorte, texte); },
      annonce: function (cle) { return S.annonce(cle); }
    };
    return M;
  }

  function disponibles(d) { return PANNEAUX.filter(function (p) { return p.disponible(d); }); }
  function toutesParties(lg, d) {
    var r = [];
    disponibles(d).forEach(function (p) { p.parties(lg, d).forEach(function (q) { q.panneau = p.id; r.push(q); }); });
    return r;
  }

  // Bandeau d'état, sans interrupteur : il dit « coupé » ou « N parties sur M », et ce que la fonction apporterait.
  function bandeau(lg, d) {
    var x = T[lg], ps = toutesParties(lg, d), n = ps.filter(function (q) { return q.on; }).length;
    var tete = function (on, droite) {
      return '<div style="display:flex;align-items:center;gap:12px;flex-wrap:wrap"><span aria-hidden="true" style="flex:none;width:14px;height:14px;border-radius:' + (on ? "50%" : "3px") +
        ";" + (on ? "background:var(--ok)" : "border:2px solid var(--mut);box-sizing:border-box") + '"></span><h2 id="mt-etat" style="margin:0;' + VR.POLICE_TITRE +
        ';font-size:22px;font-weight:600;letter-spacing:-.01em">' + esc(x.titre + x.deuxPoints + (on ? x.active : x.coupe)) + '</h2><span class="etq" style="margin-left:auto">' + droite + "</span></div>";
    };
    var p = function (t, fort) { return '<p style="margin:10px 0 0;font-size:' + (fort ? "15" : "14") + 'px;line-height:1.55;color:var(--ink' + (fort ? "" : "2") + ');max-width:80ch">' + t + "</p>"; };
    var droits = admin(d) ? "" : p(esc(x.seulAdmin));
    if (!ps.length) { return '<section class="p c12" data-mt="bandeau" data-etat="absent">' + tete(false, esc(x.origine)) + p(esc(x.absent), true) + "</section>"; }
    if (!n) {
      // Ce que la page promet, elle le tient : ce qui n'est pas encore livré est rangé sous « À venir ».
      var liste = function (ls, quoi) {
        return '<ul data-mt-liste="' + quoi + '" style="margin:6px 0 0;padding-left:22px;font-size:14px;line-height:1.7;color:var(--ink2);max-width:80ch">' + ls.map(function (a) { return "<li>" + esc(a) + "</li>"; }).join("") + "</ul>";
      };
      return '<section class="p c12" data-mt="bandeau" data-etat="coupe">' + tete(false, esc(x.origine)) + p(esc(x.rien), true) + p(esc(x.verriez)) + liste(x.apports, "aujourdhui") +
        p(esc(x.aVenir)) + liste(x.futurs, "a-venir") +
        p(esc(x.accord), true) + (admin(d) ? p(esc(x.allumer)) : droits) + "</section>";
    }
    var puces = ps.map(function (q) {
      return '<a href="#' + q.panneau + '" data-mt-vers="' + q.panneau + '" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 12px;border-radius:999px;border:1px solid var(--line);font-size:13px;color:var(--ink)">' +
        '<span aria-hidden="true" style="flex:none;width:10px;height:10px;border-radius:' + (q.on ? "50%;background:var(--ok)" : "2px;border:2px solid var(--mut);box-sizing:border-box") + '"></span>' +
        esc(x.resume(q.nom, q.on ? x.active : x.coupe)) + "</a>";
    }).join("");
    return '<section class="p c12" data-mt="bandeau" data-etat="active">' + tete(true, esc(x.parties(n, ps.length)) + (d.bases ? ' · <span data-mt-compteur>' + esc(VigieMeteoBases.compteur(lg, d)) + "</span>" : "")) +
      '<div style="display:flex;gap:8px;flex-wrap:wrap;margin-top:14px">' + puces + "</div>" + (d.bases ? VigieMeteoBases.suivant(lg, d) : "") + p(esc(x.accord)) + droits + "</section>";
  }

  function tousChamps(lg, d, M) {
    var r = [];
    disponibles(d).forEach(function (p) { p.champs(lg, d, M).forEach(function (c) { c.panneau = p.id; r.push(c); }); });
    return r;
  }
  function nbChangements(lg, d, M) { return tousChamps(lg, d, M).filter(function (c) { return M.modifie(c); }).length; }

  function contenu(lg, d) {
    var x = T[lg], M = outilsPanneau(lg, d), ok = M.admin;
    S.debut();
    var ps = disponibles(d);
    var panneaux = ps.map(function (p) {
      var resume = '<span style="color:var(--mut);display:flex">' + VR.ico(VR.I[p.icone]) + '</span><h2 style="margin:0;' + VR.POLICE_TITRE + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' +
        esc(p.titre(lg)) + '</h2><span data-mt-resume style="margin-left:auto;font-size:13px;color:var(--mut)">' + esc(p.resume(lg, d, M)) + "</span>";
      // Volets ouverts d'origine, au téléphone aussi : chaque interrupteur se voit et s'allume d'un geste.
      var ouvert = Object.prototype.hasOwnProperty.call(ouverts, p.id) ? ouverts[p.id] : true;
      return '<section class="p ' + p.classe + '" id="' + p.id + '" tabindex="-1" data-mt="' + p.id + '"><details data-mv="' + p.id + '"' + (ouvert ? " open" : "") +
        '><summary style="cursor:pointer;display:flex;align-items:center;gap:10px;min-height:44px">' + resume + '</summary><div style="margin-top:14px">' + p.corps(lg, d, M) + "</div></details></section>";
    }).join("");
    var n = ok ? nbChangements(lg, d, M) : 0;
    return VR.ph(esc(x.titre), esc(x.phrase), "") + '<div class="g">' + bandeau(lg, d) + panneaux + "</div>" +
      (ok && ps.length ? '<div class="save" data-mt-barre style="margin-top:22px' + (n ? "" : ";display:none") + '"><span style="flex:1 1 auto;font-size:14px;color:var(--ink2)">' + esc(n ? x.changements(n) : x.aucun) + "</span>" +
        S.bouton(esc(x.annuler), { act: "annuler", attrs: n ? "" : " disabled" }) + S.bouton(esc(x.enregistrer), { plein: true, icone: "ok", act: "enregistrer", attrs: n ? "" : " disabled" }) +
        "</div>" + S.annonce("meteo") : "");
  }

  function charger(api) {
    return VR.lire(api, "/api/v1/me").then(function (me) {
      var d = { me: me };
      // « Bases couvertes » en second : ce panneau ne demande rien au hub quand Open-Meteo est éteint.
      return Promise.all(PANNEAUX.filter(function (p) { return p !== VigieMeteoBases; }).map(function (p) { return p.lire(api, d); }))
        .then(function () { return VigieMeteoBases.lire(api, d); }).then(function () { return d; });
    });
  }

  function ouvrirVolet(main, id) {
    ouverts[id] = true;
    var v = main.querySelector('details[data-mv="' + id + '"]');
    if (v) { v.open = true; }
  }
  function viser(main, id, champ) {
    var sec = main.querySelector("#" + id);
    if (!sec) { return; }
    ouvrirVolet(main, id);
    var c = champ && main.querySelector("#" + champ);
    if (c) { c.focus(); return; }
    sec.scrollIntoView({ block: "start" });
    sec.focus({ preventScroll: true });
  }

  function brancher(main, d, outils) {
    var lg = outils.langue(), x = T[lg], M = outilsPanneau(lg, d);
    S.suivre(main, outils);
    VR.suivre(outils);
    main.querySelectorAll("details[data-mv]").forEach(function (v) {
      v.addEventListener("toggle", function () { ouverts[v.getAttribute("data-mv")] = v.open; });
    });
    main.querySelectorAll("a[data-mt-vers]").forEach(function (a) {
      a.addEventListener("click", function (ev) { ev.preventDefault(); viser(main, a.getAttribute("data-mt-vers")); });
    });
    if (focusApres) {
      var f = main.querySelector('[data-ms="' + focusApres + '"]');
      if (f) { f.focus({ preventScroll: true }); }
      focusApres = null;
    }
    // Gestes de lecture (filtrer, afficher la suite) : pour toute l'équipe, sans aucune écriture.
    var gestes = d.bases ? VigieMeteoBases.gestes(lg, d, {
      ouvrir: function (id) { ouvrirVolet(main, id); }, viser: function (id) { viser(main, id); }, relire: function () { outils.rafraichir(); }
    }) : {};
    if (!M.admin) { S.relier(main, gestes); return; }
    var champs = tousChamps(lg, d, M);
    var barre = main.querySelector(".save > span"), boutons = main.querySelectorAll(".save button");
    // La barre n'apparaît que lorsqu'un champ a changé : les interrupteurs, eux, s'appliquent au clic.
    function majBarre() {
      if (!barre) { return; }
      var n = nbChangements(lg, d, M);
      barre.parentNode.style.display = n ? "" : "none";
      barre.textContent = n ? x.changements(n) : x.aucun;
      boutons.forEach(function (b) { b.disabled = !n || enCours; });
    }
    main.addEventListener("input", function (ev) {
      var c = champs.filter(function (k) { return k.id === ev.target.id; })[0];
      if (c) {
        var err = M.erreur(c), fd = ev.target.closest(".fd"), h = fd && fd.querySelector(".hint");
        if (fd) { fd.classList.toggle("bad", !!err); fd.classList.toggle("mod", !err && M.modifie(c)); }
        if (err) { ev.target.setAttribute("aria-invalid", "true"); } else { ev.target.removeAttribute("aria-invalid"); }
        if (h) { h.textContent = err || c.aide || ""; }
      }
      majBarre();
    });
    main.addEventListener("change", majBarre);
    majBarre();

    var ctx = {
      api: outils.api, lg: lg, M: M, main: main,
      ouvrir: function (id) { ouvrirVolet(main, id); },
      viser: function (id, champ) { viser(main, id, champ); },
      annoncer: function (cle, sorte, texte) { S.annoncer(cle, sorte, texte); },
      relire: function () { outils.rafraichir(); }, rendre: function () { outils.rendre(); },
      oublier: function (ids) { S.oublier(ids); }
    };
    // Écriture d'une action : une seule à la fois ; le hub dit pourquoi il refuse.
    ctx.ecrire = function (cle, route, methode, corps, ids, dit) {
      if (enCours) { return Promise.resolve(false); }
      enCours = true;
      return outils.api(route, { methode: methode, corps: corps }).then(function (r) {
        enCours = false;
        S.oublier(ids || []);
        if (dit) { S.annoncer(cle, "ok", typeof dit === "function" ? dit(r) : dit); }
        outils.rafraichir();
        return r;
      }, function (e) {
        enCours = false;
        S.annoncer(cle, "err", x.refuse(e && e.message ? e.message : String(e)));
        outils.rafraichir();
        return false;
      });
    };

    // Interrupteurs : chacun relié à SON réglage par sa clé, jamais par sa place dans la page.
    var bascules = {};
    disponibles(d).forEach(function (p) { p.bascules(lg, d, M).forEach(function (b) { b.panneau = p.id; bascules[b.cle] = b; }); });
    main.querySelectorAll("button[data-ms]").forEach(function (el) {
      var b = bascules[el.getAttribute("data-ms")];
      if (!b) { console.error("Vigie : interrupteur sans réglage connu, non relié :", el.getAttribute("data-ms")); return; }
      el.addEventListener("click", function () {
        if (enCours || S.dialogueOuvert()) { return; }
        var voulu = !b.on;
        focusApres = b.cle;
        // Partie pas prête : rien n'est envoyé, la page dit ce qui manque et mène au champ.
        var manque = voulu && b.pret ? b.pret() : null;
        if (manque) {
          S.annoncer("sw." + b.cle, "warn", manque.texte);
          outils.rendre();
          // Le rendu garde les volets comme la personne les a laissés : on ouvre ici celui du champ.
          ouvrirVolet(main, b.panneau);
          if (manque.volet) { ouvrirVolet(main, manque.volet); }
          var c = manque.champ && main.querySelector("#" + manque.champ);
          if (c) { c.focus(); focusApres = null; }
          return;
        }
        var faux = (b.champs || []).filter(function (c) { return M.erreur(c); })[0];
        if (voulu && faux) {
          S.annoncer("sw." + b.cle, "err", x.corrige(faux.libelle));
          outils.rendre();
          return;
        }
        var envoyer = function (corps) {
          return ctx.ecrire("sw." + b.cle, b.route, "PUT", corps || b.corps(voulu), voulu ? (b.champs || []).map(function (c) { return c.id; }) : [], x.bascule(b.titre, voulu));
        };
        // Dans une fenêtre : elle se ferme toujours après l'envoi ; un refus du hub est dit dans la page.
        var puisFermer = function (corps) { return function () { return envoyer(corps).then(function () { return true; }); }; };
        var q = b.confirmer ? b.confirmer(voulu) : null;
        if (q && q.autre) {
          // Deux façons d'allumer : la personne choisit, rien ne part avant son choix.
          var fen = S.dialogue(esc(q.titre), "<p>" + q.texte + "</p>", [[x.annuler, null, null], [esc(q.autre.bouton), null, puisFermer(q.autre.corps)],
            [esc(q.bouton), { plein: true }, puisFermer()]], el);
          var non = fen && fen.querySelector(".pied button");
          if (non) { non.focus(); }
        } else if (q) { S.confirmer(esc(q.titre), q.texte, esc(q.bouton), voulu ? { plein: true } : { danger: true }, puisFermer(), el); } else { envoyer(); }
      });
    });

    var actions = {
      annuler: function () { S.oublier(champs.map(function (c) { return c.id; })); outils.rendre(); },
      enregistrer: function (b) {
        var faux = champs.filter(function (c) { return M.erreur(c); })[0];
        if (faux) { var el = main.querySelector("#" + faux.id); viser(main, faux.panneau, faux.id); if (el) { el.focus(); } return; }
        var ecritures = [];
        disponibles(d).forEach(function (p) { ecritures = ecritures.concat(p.ecritures(lg, d, M)); });
        if (!ecritures.length || enCours) { return; }
        enCours = true;
        b.setAttribute("aria-busy", "true");
        majBarre();
        // Une requête par réglage touché, dans l'ordre de la page.
        ecritures.reduce(function (p, e) {
          return p.then(function () { return outils.api(e.route, { methode: "PUT", corps: e.corps }).then(function () { S.oublier(e.ids); }); });
        }, Promise.resolve()).then(function () {
          enCours = false;
          S.annoncer("meteo", "ok", x.enregistre);
          outils.rafraichir();
        }, function (e) {
          enCours = false;
          S.annoncer("meteo", "err", x.refuse(e && e.message ? e.message : String(e)));
          outils.rafraichir();
        });
      }
    };
    disponibles(d).forEach(function (p) {
      var a = p.actions ? p.actions(lg, d, ctx) : {};
      Object.keys(a).forEach(function (k) { actions[k] = a[k]; });
    });
    Object.keys(gestes).forEach(function (k) { actions[k] = gestes[k]; });
    S.relier(main, actions);
  }

  Vigie.page({
    onglet: "caster.html", sous: "meteo.html",
    titre: { fr: T.fr.titre, en: T.en.titre },
    intervalle: 60000,
    charger: charger, contenu: contenu, brancher: brancher,
    // Raccourcis de l'Index : meteo.html#open-meteo, #bases, #ionosphere, #troposphere.
    destination: function (id, main) {
      if (PANNEAUX.some(function (p) { return p.id === id; })) { viser(main, id); }
    }
  });
})();
