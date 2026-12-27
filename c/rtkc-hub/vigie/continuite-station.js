// SPDX-License-Identifier: AGPL-3.0-or-later
// Lecture seule. Le contrôle qualité du Hub est le seul lecteur de production.
(function () {
  "use strict";
  var etats = ["ok", "fige", "silence", "pertes", "retard", "irregulier", "degrade",
    "invalide", "inconnu", "mesure", "attente", "horloge"];

  function ageDe(d, date, age) {
    return Date.parse(d.at) - Date.parse(date) + age;
  }
  function recente(d, date, age, limite) {
    return ageDe(d, date, 0) >= -1000 && ageDe(d, date, age) < limite;
  }
  function etat(d, x, age) {
    if (!x || !recente(d, x.at, age, 25000) || !etats.includes(x.etat)) { return "inconnu"; }
    if (x.etat === "ok" && (!Number.isSafeInteger(x.recues) || x.recues <= 0)) { return "inconnu"; }
    // Une base lente et saine reste verte entre deux corrections. L'attente normale dure au plus 75 s :
    // au-delà, son début remonte à une réception saine.
    if (x.etat === "attente" && Date.parse(x.at) - x.depuis * 1000 > 75000) { return "ok"; }
    return d.clock_shift && x.etat === "retard" ? "horloge" : x.etat;
  }
  function reseau(d, age) {
    var suivi = new Map();
    if (d && Array.isArray(d.items)) {
      d.items.forEach(function (b) {
        if (b && typeof b.mp === "string") { suivi.set(b.mp, etat(d, b.hub, age)); }
      });
    }
    return suivi;
  }
  function diagnostic(d, live, lg, age) {
    age = age || 0;
    function l(fr, en) { return lg === "en" ? en : fr; }
    var caster = live ? live.caster_up : null;
    var sources = caster && Array.isArray(live.items) ? live.items.filter(function (x) {
      return x.mountpoint === d.mountpoint;
    }) : [];
    var source = sources.length === 1 ? sources[0].live : null;
    var r = d.witness && d.witness.hub, code = etat(d, r, age);
    var m = d.samples && d.samples[0], avant = d.samples && d.samples[1];
    if (!m || !recente(d, m.at, age, 180000)) { m = null; }
    var joint = m || recente(d, d.last_use, age, 180000);
    var erreur = m && avant && m.uptime > avant.uptime && recente(d, avant.at, age, 360000) &&
      Number.isFinite(m.crc) && Number.isFinite(avant.crc) && m.crc > avant.crc;
    var entree = !m || !Number.isFinite(m.frame) || m.frame < 0 ? "inconnu" :
      m.frame >= 30 ? (code === "ok" && source === true ? "inconnu" : "arret") : erreur ? "alerte" : "ok";
    var s = [entree, joint ? "ok" : "inconnu", source === true ? "ok" : "inconnu", "inconnu"];
    var serveur = false, message;
    var depuis = r && Number.isFinite(r.depuis) ? l(" depuis le ", " since ") +
      new Date(r.depuis * 1000).toLocaleString(l("fr-FR", "en-GB")) : "";
    if (entree === "arret") {
      var delai = m.frame + Math.max(0, ageDe(d, m.at, age)) / 1000;
      var duree = delai >= 60 ? Math.floor(delai / 60) + " min" : Math.floor(delai) + " s";
      s = ["arret", "inconnu", "inconnu", "inconnu"];
      message = l("Le récepteur n’envoie plus rien depuis ", "No receiver data for ") + duree +
        l(". Vérifiez son câble USB ou série et son alimentation.", ". Check the USB or serial cable and power.");
    } else if (d.starting && source !== true && code !== "ok" && code !== "fige") {
      message = l("Le Hub vient de redémarrer. Attendez deux à trois minutes que les bases se reconnectent.",
        "The Hub just restarted. Allow two to three minutes for bases to reconnect.");
    } else if (caster === false) {
      s[2] = "arret";
      serveur = true;
      message = l("Le caster du Hub ne répond pas. Vérifiez son état dans Système → Serveur.",
        "The Hub caster is not responding. Check System → Server.");
    } else if (source === false) {
      if (!joint && d.ever_source === false) {
        message = l("Aucune correction enregistrée pour cette base. Reliez la Station dans Bases → Appairages ou configurez sa sortie NTRIP.",
          "No corrections recorded for this base. Pair the Station under Bases → Pairing or set up its NTRIP output.");
      } else {
        s[2] = "arret";
        if (joint) {
          message = (m && m.output ?
            l("Une sortie est connectée, peut-être à un autre serveur. ", "An output is connected, possibly to another server. ") :
            l("La Station communique avec le Hub sans lui envoyer de corrections. ", "The Station contacted the Hub without sending corrections. ")) +
            l("Dans la Station, ajoutez ou réactivez la sortie NTRIP vers ce Hub avec le point de montage ",
              "On the Station, add or re-enable the NTRIP output to this Hub using mountpoint ") + d.mountpoint + ".";
        } else {
          message = l("La base ne diffuse plus vers ce Hub. Vérifiez la connexion et l’alimentation de la Station.",
            "The base is no longer streaming to this Hub. Check the Station’s network and power.");
        }
      }
    } else if (code === "horloge") {
      serveur = true;
      message = d.clock_shift ? l("L’horloge du Hub semble fausse. Vérifiez sa synchronisation avant de contrôler les Stations.",
        "The Hub clock appears incorrect. Check clock synchronization before checking Stations.") :
        l("Les dates des corrections et du Hub ne concordent pas. Vérifiez les deux horloges.",
          "Correction and Hub times disagree. Check both clocks.");
    } else if (code === "inconnu" && source === true && (d.starting ||
        !r && (d.ever_source === false || recente(d, d.first_source, age, 180000)))) {
      message = l("Première mesure en cours, attendez une minute.", "First measurement in progress, allow one minute.");
    } else if (code === "inconnu") {
      serveur = source === true;
      message = serveur ? l("La base diffuse, mais la réception est inconnue. Vérifiez le contrôle qualité dans Système → Serveur.",
        "The base is streaming but reception is unknown. Check quality control under System → Server.") :
        l("Réception inconnue. Vérifiez le suivi du Hub.", "Reception unknown. Check Hub monitoring.");
    } else if (code === "mesure" || code === "attente") {
      message = code === "attente" ? l("En attente de la prochaine correction à la cadence de cette base.",
        "Waiting for the next correction at this base’s normal rate.") :
        l("Mesure de la cadence en cours.", "Measuring the correction rate.");
    } else if (code === "ok") {
      s[3] = "ok";
      if (erreur) {
        message = l("Les corrections arrivent, mais les erreurs CRC augmentent. Vérifiez le câble du récepteur.",
          "Corrections are arriving but CRC errors are increasing. Check the receiver cable.");
      } else if (source !== true) {
        message = l("Dernière réception confirmée, état actuel de la source inconnu.",
          "Last reception confirmed, current source status unknown.");
      } else {
        message = l("Tout va bien", "All clear") + depuis + l(". Les corrections arrivent à la sortie du caster.",
          ". Corrections are arriving at the caster output.");
      }
    } else {
      var alertes = {
        fige: [l("La base répète les mêmes corrections", "The base repeats the same corrections"),
          l("Redémarrez le récepteur, puis la Station si cela continue.", "Restart the receiver, then the Station if the problem persists.")],
        silence: [l("Plus aucune correction n’arrive", "No corrections have arrived"),
          l("Vérifiez que la Station est allumée et connectée.", "Check Station power and connectivity.")],
        pertes: [l("Des corrections manquent", "Corrections are missing"),
          l("Vérifiez la connexion Internet de la Station (Wi-Fi, 4G ou câble réseau).", "Check the Station’s internet connection.")],
        retard: [l("Les corrections arrivent trop tard", "Corrections are arriving late"),
          l("Contrôlez la connexion de la Station et les horloges.", "Check connectivity and clocks.")],
        irregulier: [l("La réception est irrégulière", "Reception is irregular"),
          l("Aucune correction manquante détectée.", "No missing corrections detected.")],
        invalide: [l("Le Hub reçoit des données inutilisables", "The Hub is receiving unusable data"),
          l("Dans la Station, vérifiez le format RTCM 3 et les messages d’observation.", "Check the RTCM 3 output format.")],
        degrade: [l("Les corrections arrivent avec quelques défauts", "Some correction errors were detected"),
          l("Si cela persiste, vérifiez le câble du récepteur.", "Check the receiver cable if this persists.")]
      };
      s[3] = ["fige", "silence", "invalide"].includes(code) ? "arret" : "alerte";
      message = alertes[code][0] + depuis + ". " + alertes[code][1];
    }
    return { points: [l("Récepteur", "Receiver"), "Station", "Hub", "Rover"].map(function (texte, i) {
      return { texte: texte, etat: s[i] };
    }), message: message, serveur: serveur, mesure: m, code: code };
  }

  function afficher(zone, d, live, lg, age) {
    function l(fr, en) { return lg === "en" ? en : fr; }
    function date(t) { return Number.isFinite(Date.parse(t)) ? new Date(t).toLocaleString(l("fr-FR", "en-GB")) : "—"; }
    function nb(x) { return Number.isFinite(x) ? String(x) : "—"; }
    function ajouter(parent, tag, texte) {
      var el = document.createElement(tag);
      if (texte) { el.textContent = texte; }
      parent.appendChild(el);
      return el;
    }
    var v = diagnostic(d, live, lg, age);
    var bande = zone.querySelector("[data-etapes]"), pli = zone.querySelector("details");
    if (!bande) {
      zone.replaceChildren();
      bande = ajouter(zone, "div");
      bande.setAttribute("data-etapes", "");
      bande.style.cssText = "display:flex;align-items:center;gap:6px;flex-wrap:wrap";
      ajouter(zone, "p");
      pli = ajouter(zone, "details");
      ajouter(pli, "summary", l("Détail de la réception", "Reception details")).style.cursor = "pointer";
      ajouter(pli, "div");
    }
    bande.replaceChildren();
    v.points.forEach(function (p, i) {
      if (i) { ajouter(bande, "span", "→"); }
      var ton = { ok: ["✓", "ok"], alerte: ["!", "warn"], arret: ["×", "err"], inconnu: ["?", "mut"] }[p.etat];
      ajouter(bande, "strong", ton[0] + " " + p.texte).style.color = "var(--" + ton[1] + ")";
    });
    var texte = zone.querySelector("p");
    if (!texte.firstChild) { texte.appendChild(document.createTextNode("")); }
    texte.firstChild.nodeValue = v.message;
    var lien = texte.querySelector("a");
    if (v.serveur && !lien) {
      ajouter(texte, "a", l(" Ouvrir Serveur", " Open Server")).href = "serveur.html";
    } else if (!v.serveur && lien) { lien.remove(); }
    var lignes = pli.querySelector("div");
    lignes.replaceChildren();
    function ligne(titre, valeur) {
      var ligne = ajouter(lignes, "div");
      ligne.style.cssText = "display:flex;justify-content:space-between;gap:12px;padding:5px 0;border-bottom:1px solid var(--line);font-size:14px";
      ajouter(ligne, "span", titre);
      ajouter(ligne, "strong", valeur);
    }
    var r = d.witness && d.witness.hub, m = v.mesure, mois = d.months && d.months[0];
    ligne(l("Dernier contact de la Station", "Last Station contact"), date(d.last_use));
    ligne(l("Télémétrie facultative", "Optional telemetry"), m ? date(m.at) : l("Aucun relevé récent", "No recent sample"));
    if (m) {
      ligne(l("Température / charge / disque", "Temperature / load / disk"), nb(m.temp) + " °C / " + nb(m.load) + " / " + nb(m.disk) + " %");
      ligne(l("Erreurs CRC / refus / reprises", "CRC errors / rejections / retries"), nb(m.crc) + " / " + nb(m.refus) + " / " + nb(m.retries));
    }
    ligne(l("Première correction conservée", "First retained correction"), date(d.first_rover));
    ligne(l("Dernière mesure du Hub", "Last Hub reading"), date(r && r.at));
    if (r && recente(d, r.at, age, 25000)) {
      ligne(l("Station RTCM / période", "RTCM station / period"), nb(r.id) + " / " + (r.pas ? r.pas + " ms" : "—"));
      ligne(l("Reçues / lacunes estimées", "Received / inferred missing"), nb(r.recues) + " / " + nb(r.lacunes));
    }
    if (mois) {
      var taux = function (n, total) { return total ? Math.round(n * 10000 / total) / 100 + " %" : "—"; };
      ligne(mois.periode.slice(0, 7) + l(" · disponibilité / couverture", " · availability / coverage"),
        taux(mois.bon, mois.observe) + " / " + taux(mois.observe, mois.total));
    }
    ajouter(lignes, "small", l("Le Hub lit la sortie du caster. La liaison du rover sur le terrain reste à vérifier.",
      "The Hub reads caster output. The field rover link is unmeasured."));
  }

  function brancher(main, mp, api, lg, staff, serie) {
    var zone = main.querySelector("[data-trajet]");
    if (!zone) { return; }
    if (zone.arreterSuivi) { zone.arreterSuivi(); }
    var actif = true, timer, expiration, url = location.href;
    zone.arreterSuivi = function () { actif = false; clearTimeout(timer); clearTimeout(expiration); };
    function visible() { return actif && zone.isConnected && location.href === url; }
    async function lire(initial) {
      if (!visible()) { return; }
      if (!document.hidden) {
        var debut = initial ? serie.depart : Date.now(), code = encodeURIComponent(mp);
        try {
          var rep = initial ? [serie.trajet, serie.live] : await Promise.all([api("/api/v1/bases/" + code + "/receivers?continuity=true"),
            api("/api/v1/bases-live?mountpoints=" + code).catch(function () { return null; })]);
          if (!visible()) { return; }
          var d = rep[0];
          if (!d || d.mountpoint !== mp || !Number.isFinite(Date.parse(d.at)) || d.operator !== staff ||
              Date.now() - debut > (initial ? 15000 : 5000)) { throw new Error(); }
          if (!initial) {
            serie.trajet = d;
            serie.live = rep[1];
            serie.depart = debut;
          }
          clearTimeout(expiration);
          function rendre() {
            if (!visible()) { return; }
            var age = Math.max(0, Date.now() - debut), limite = 15000;
            if (age >= limite) { zone.textContent = lg === "en" ? "Reading expired." : "Mesure périmée."; return; }
            var r = d.witness && d.witness.hub, fin = r && 25000 - ageDe(d, r.at, 0);
            if (fin > age) { limite = Math.min(limite, fin); }
            afficher(zone, d, rep[1], lg, age);
            expiration = setTimeout(rendre, limite - age);
          }
          rendre();
        } catch (_) {
          if (!visible()) { return; }
          clearTimeout(expiration);
          zone.textContent = lg === "en" ? "Unable to read monitoring data. Reload, then check System → Server." :
            "Le Hub n’a pas pu lire ce suivi. Rechargez la page. Si cela continue, voyez Système → Serveur.";
        }
      }
      if (visible()) { timer = setTimeout(lire, 10000); }
    }
    // Au premier rendu, réutiliser les deux lectures de la fiche. Un rendu
    // partiel ou un changement d'onglet ne doit pas créer un nouvel abonnement.
    lire(Date.now() - serie.depart < 15000);
  }
  window.VigieContinuite = { diagnostic: diagnostic, reseau: reseau, afficher: afficher, brancher: brancher };
})();
