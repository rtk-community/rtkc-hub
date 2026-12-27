// SPDX-License-Identifier: AGPL-3.0-or-later
// Lecture seule. Les droits et le périmètre propriétaire sont vérifiés par le Hub.
(function () {
  "use strict";
  // Même décision dans la liste, la fiche et les préconditions de maintenance.
  var ordre = ["fige", "silence", "invalide", "retard", "pertes", "degrade", "ok"];
  function validite(x, at, locale) {
    if (!x || !ordre.includes(x.etat)) { return 0; }
    var retard = Date.parse(at) - Date.parse(x.at);
    return retard >= -1000 ? (locale ? 25000 : 15000) - retard : 0;
  }
  function mesure(x, at, age, locale) {
    if (validite(x, at, locale) <= age) { return null; }
    if (x.etat === "ok" && (!Number.isSafeInteger(x.recues) || x.recues <= 0)) {
      return Object.assign({}, x, { etat: "invalide" });
    }
    return x;
  }

  function choisir(hub, externe, hubAttendu) {
    // Une alerte reste visible même sans mesure locale. Le témoin externe
    // seul ne valide pas une lecture manquante du parc automatique.
    if (!hub) { return hubAttendu && externe && externe.etat === "ok" ? null : externe; }
    return externe && ordre.indexOf(externe.etat) <= ordre.indexOf(hub.etat) ? externe : hub;
  }

  function analyser(d, live, staff, age) {
    age = age || 0;
    var maintenant = Date.parse(d.at) + age;
    function frais(at, s) {
      var delta = maintenant - Date.parse(at);
      return delta >= -2000 && delta <= 1000 * s;
    }
    var items = live && live.caster_up === true && Array.isArray(live.items) ?
      live.items.filter(function (x) { return x.mountpoint === d.mountpoint; }) : [];
    var source = items.length === 1 && typeof items[0].live === "boolean" ? items[0].live : null;
    var samples = d.samples || [], sample = samples[0], recent = sample && frais(sample.at, 180);
    var risques = [], evolution = [], deltas = {};
    if (recent) {
      if (sample.disk >= 90) { risques.push("disk"); }
      if (sample.temp >= 80) { risques.push("temp"); }
      if (sample.frame >= 30) { risques.push("frame"); }
      // Une remise à zéro ou une longue interruption casse la série.
      var serie = samples.slice(0, 4), continu = serie.length === 4;
      for (var i = 1; i < serie.length; i++) {
        var a = serie[i - 1], b = serie[i], pas = Date.parse(a.at) - Date.parse(b.at);
        var meme = pas >= 30000 && pas <= 180000 && Number.isFinite(a.uptime) &&
          Number.isFinite(b.uptime) && a.uptime > b.uptime;
        continu = continu && meme;
        if (i === 1 && meme) {
          ["crc", "refus", "errors", "retries", "sessions", "dropped"].forEach(function (k) {
            if (Number.isSafeInteger(a[k]) && Number.isSafeInteger(b[k]) && a[k] >= b[k] && b[k] >= 0) {
              deltas[k] = a[k] - b[k];
            }
          });
        }
      }
      if (continu) {
        [["temp", 6], ["disk", 3], ["load", 1]].forEach(function (r) {
          var k = r[0];
          if (serie.every(function (s, n) { return Number.isFinite(s[k]) && (!n || s[k] < serie[n - 1][k]); }) &&
              sample[k] - serie[3][k] >= r[1]) { evolution.push(k); }
        });
      }
    }
    function voie(cle) {
      var x = d.witness && d.witness[cle];
      return mesure(x, d.at, age, cle === "hub");
    }
    var hub = voie("hub"), externe = voie("principal"), secours = voie("secours"), freins = [];
    var principal = choisir(hub, externe, d.origine_mois === "hub" || (d.witness && d.witness.hub));
    var equipe = staff && d.operator === true;
    if (equipe) {
      if (source !== true) { freins.push("source"); }
      if (!recent || !(Number.isFinite(sample.frame) && sample.frame >= 0) ||
          !(Number.isFinite(sample.disk) && sample.disk >= 0) || !Number.isFinite(sample.temp) ||
          risques.length || evolution.length || ["crc", "errors", "refus", "retries", "dropped"].some(function (k) {
            return deltas[k] !== 0;
          })) { freins.push("station"); }
      if (!d.pairing || d.pairing.state !== "done" || !frais(d.last_use, 180)) { freins.push("liaison"); }
      if (d.busy !== false) { freins.push("busy"); }
      if (!d.confirmed || !Number.isFinite(Date.parse(d.confirmed)) || Date.parse(d.confirmed) > maintenant) { freins.push("version"); }
      if (!principal || principal.etat !== "ok" || (d.witness.principal && !externe) ||
          (hub && !(hub.stable >= 60)) || (externe && !(externe.stable >= 60))) { freins.push("principal"); }
      if (!secours || secours.etat !== "ok" || !(secours.stable >= 60)) { freins.push("secours"); }
    }
    return { source: source, hub: hub, externe: externe, principal: principal, secours: secours, equipe: equipe,
      mesure: recent ? sample : null, deltas: deltas, risques: risques, evolution: evolution, freins: freins };
  }

  function ecrire(parent, tag, texte, style) {
    var el = document.createElement(tag);
    if (texte !== null) { el.textContent = texte; }
    if (style) { el.style.cssText = style; }
    parent.appendChild(el);
    return el;
  }

  function afficher(zone, d, live, lg, staff, age) {
    var v = analyser(d, live, staff, age), r = v.principal;
    function l(fr, en) { return lg === "en" ? en : fr; }
    var inconnu = l("Inconnu", "Unknown"), locale = l("fr-FR", "en-GB");
    var noms = {
      ok: l("En progression", "Progressing"), silence: l("Silence", "No bytes"),
      fige: l("Flux figé", "Frozen stream"), retard: l("Époques en retard", "Stale epochs"),
      invalide: l("Aucune époque exploitable", "No usable epoch"), degrade: l("Dégradé", "Degraded"),
      pertes: l("Interruption détectée", "Gap detected"), temp: l("Température", "Temperature"),
      disk: l("Disque", "Disk"), load: l("Charge à 1 min", "1 min load"), frame: l("Entrée", "Input"),
      source: l("Source non confirmée", "Source not confirmed"), station: l("Station à vérifier", "Check Station"),
      busy: l("Intervention en cours ou inconnue", "Work in progress or unknown"),
      liaison: l("Appairage ou accès récent à confirmer", "Check pairing and recent access"),
      version: l("Version confirmée inconnue", "No confirmed version"),
      principal: l("Témoin du Hub ou témoin principal à vérifier", "Check Hub or primary monitor"),
      secours: l("Secours instable ou absent", "Standby unstable or absent"),
      station_token_rotated: l("Rotation d’accès", "Access rotated"), station_token_revoked: l("Accès révoqué", "Access revoked"),
      station_token_issued: l("Accès créé", "Access issued"), receiver_update_ordered: l("Mise à jour demandée", "Update requested"),
      receiver_update_cancelled: l("Mise à jour annulée", "Update cancelled"), rolled_back: l("Retour arrière", "Rolled back"),
      confirmed: l("Version confirmée", "Version confirmed"), failed: l("Échec", "Failed")
    };
    function nom(k) { return Object.prototype.hasOwnProperty.call(noms, k) ? noms[k] : k; }
    function date(t) { return typeof t === "string" && Number.isFinite(Date.parse(t)) ? new Date(t).toLocaleString(locale) : "—"; }
    function nb(n, unite) { return Number.isFinite(n) ? n.toLocaleString(locale) + (unite || "") : "—"; }
    function titre(t) { ecrire(zone, "h3", t, "font-size:16px;margin:18px 0 6px"); }
    function ligne(t, valeur) {
      var p = ecrire(zone, "div", null, "display:flex;justify-content:space-between;gap:14px;padding:7px 0;border-bottom:1px solid var(--line);font-size:14px");
      ecrire(p, "span", t); ecrire(p, "strong", valeur, "text-align:right");
    }
    var racine = zone, ouvert = zone.querySelector && zone.querySelector("details[open]");
    racine.replaceChildren();
    var trajet = diagnostic(v, d, lg);
    var bande = ecrire(racine, "div", null, "display:flex;align-items:center;gap:8px;flex-wrap:wrap;font-size:15px");
    trajet.points.forEach(function (x, i) {
      if (i) { ecrire(bande, "span", "→", "color:var(--mut)"); }
      var ton = { ok: "ok", alerte: "warn", arret: "err", inconnu: "mut" }[x.etat];
      var marque = ecrire(bande, "strong", x.texte, "display:inline-flex;align-items:center;gap:6px");
      var pastille = document.createElement("span");
      pastille.textContent = x.etat === "inconnu" ? "?" : x.etat === "ok" ? "✓" : x.etat === "arret" ? "×" : "!";
      pastille.style.cssText = "order:-1;color:var(--" + ton + ");border:2px solid currentColor;border-radius:50%;width:20px;height:20px;line-height:16px;text-align:center";
      marque.appendChild(pastille);
    });
    ecrire(racine, "p", trajet.message, "margin:12px 0;line-height:1.55");
    zone = ecrire(racine, "details", null);
    zone.open = !!ouvert;
    ecrire(zone, "summary", l("Mesures et historique", "Measurements and history"), "cursor:pointer;padding:8px 0;font-weight:600");
    var etat = r ? nom(r.etat) : l("Réception non mesurée", "Reception not measured");
    ecrire(zone, "strong", etat, "font-size:21px;color:var(--" + (!r ? "mut" : r.etat === "ok" ? "ok" : "warn") + ")");
    var conseil = !r ? l("Vérifier le lecteur de contrôle du Hub.", "Check the Hub monitoring reader.") :
      r === v.externe && r.etat !== "ok" && v.hub && v.hub.etat === "ok" ?
        l("Comparer la sortie du caster à la réception du témoin externe et vérifier sa liaison.",
          "Compare caster output with external monitor reception and check its link.") :
      r.etat === "fige" ? l("Les mêmes corrections se répètent. Vérifier l’horloge du récepteur et la progression à la source.",
        "Corrections are repeating. Check the receiver clock and epoch progression at the source.") :
      r.etat === "ok" ? l("Les époques avancent sur ce témoin. La précision de position reste à vérifier.",
        "Epochs advance at this monitor. Position accuracy is not measured.") :
      v.source === false ? l("Vérifier la sortie NTRIP de la Station et sa connexion.", "Check the Station’s NTRIP output and connection.") :
      l("Comparer la sortie de la Station avec la réception du témoin. Contrôler les horloges et les erreurs CRC.",
        "Compare Station output with monitor reception. Check clocks and CRC errors.");
    ecrire(zone, "p", conseil);
    ligne(l("Mesure du Hub", "Hub time"), date(d.at));
    ligne(l("Source au caster", "Source at caster"), v.source === null ? inconnu : v.source ? l("Visible", "Visible") : l("Muette", "Silent"));
    var p = d.pairing;
    ligne(p && p.mode === "registre" ? l("Liaison enregistrée", "Registered link") : p && p.mode === "invitation" ? l("Invitation créée", "Invitation created") : l("Appairage demandé", "Pairing requested"), date(p && p.created_at));
    ligne(l("Confirmation Station", "Station confirmation"), p && p.state === "accepted" ? l("En attente", "Pending") :
      p && p.state === "done" && !p.updated_at ? l("Confirmée, date inconnue", "Confirmed, date unknown") : date(p && p.updated_at));
    ligne(l("Dernier accès valide observé", "Last valid access observed"), date(d.last_use));
    ligne(l("Première télémétrie conservée", "First retained telemetry"), date(d.first_telemetry));
    ligne(l("Première session source conservée", "First retained source session"), date(d.first_source));
    ligne(l("Première correction du témoin", "First monitor correction"), date(d.first_rover));
    function afficherVoie(r) {
      titre(r === v.externe ? l("Témoin externe · 5 s", "External monitor · 5 s") : l("Témoin du Hub · 10 s", "Hub monitor · 10 s"));
      ligne(l("État du témoin", "Monitor status"), nom(r.etat));
      ligne(l("Fin de fenêtre", "Window end"), date(r.at));
      if (r === v.hub) {
        ligne(l("Station RTCM / période", "RTCM station / period"), nb(v.hub.id) + " / " + (v.hub.pas ? nb(v.hub.pas, " ms") : "—"));
      }
      ligne(l("Époques reçues en progression", "Progressing epochs"), nb(r.recues));
      ligne(l("Répétitions / inversions", "Repeats / inversions"), nb(r.repetitions) + " / " + nb(r.inversions));
      ligne(l("Intervalle maximal entre lectures", "Longest read interval"), r.intervalle_ms ? nb(r.intervalle_ms, " ms") : "—");
      ligne(l("Lacunes estimées par cadence", "Gaps inferred from rate"), nb(r.lacunes));
      ligne(l("Absences vérifiées / référence", "Missing / reference"), r.comparees ? nb(r.pertes) + " / " + nb(r.comparees) : l("Sans comparaison", "No comparison"));
      ligne(l("CRC / groupes incomplets", "CRC / incomplete groups"), nb(r.crc) + " / " + nb(r.incompletes));
      ligne(l("Hors délai / autre station", "Late / other station"), nb(r.hors_delai) + " / " + nb(r.station));
    }
    if (v.hub) { afficherVoie(v.hub); }
    if (v.externe) { afficherVoie(v.externe); }
    titre(l("Station et récepteur", "Station and receiver"));
    if (v.mesure) {
      var m = v.mesure;
      ligne(l("Dernier relevé", "Latest sample"), date(m.at));
      ligne(l("Âge de la trame au relevé", "Frame age at sampling"), nb(m.frame, " s"));
      ligne(l("Température / charge / disque", "Temperature / load / disk"), nb(m.temp, " °C") + " / " + nb(m.load) + " / " + nb(m.disk, " %"));
      function compteur(k, label) { ligne(label, nb(m[k]) + (Number.isFinite(v.deltas[k]) ? " (+" + nb(v.deltas[k]) + ")" : "")); }
      compteur("crc", l("Erreurs CRC de l’entrée", "Input CRC errors"));
      compteur("refus", l("Télémétries refusées (4xx)", "Rejected telemetry (4xx)"));
      compteur("retries", l("Reprises des appels au Hub", "Hub calls resumed"));
      if (v.equipe) {
        compteur("errors", l("Échecs de télémétrie, refus inclus", "Telemetry failures including rejections"));
        compteur("sessions", l("Sessions de la source", "Source sessions"));
        compteur("dropped", l("Rapports abandonnés", "Dropped reports"));
      }
      if (v.risques.length) { ligne(l("À contrôler", "Check"), v.risques.map(nom).join(", ")); }
      if (v.evolution.length) { ligne(l("Hausse sur quatre relevés", "Rising over four samples"), v.evolution.map(nom).join(", ")); }
    } else { ecrire(zone, "p", l("Aucun relevé récent. Vérifier l’option de télémétrie.", "No recent sample. Check telemetry settings.")); }
    if (v.equipe) {
      titre(l("Préparation de la maintenance et du retour arrière", "Maintenance and rollback checks"));
      ligne(l("Témoin de secours", "Standby monitor"), v.secours ? nom(v.secours.etat) : inconnu);
      ligne(l("Dernière version confirmée le", "Last version confirmed on"), date(d.confirmed));
      ecrire(zone, "p", v.freins.length ? v.freins.map(nom).join(" · ") :
        l("Flux stables depuis au moins 60 s. Vérifier l’image de retour et l’accord local.", "Streams stable for at least 60 s. Check rollback image and local consent."));
    }
    function bilanMensuel(mois, local) {
      titre(local ? l("Disponibilité du témoin du Hub · mois UTC", "Hub monitor availability · UTC months") :
        l("Disponibilité du témoin externe · mois UTC", "External monitor availability · UTC months"));
      if (!mois.length) { ecrire(zone, "p", l("Pas de mesure conservée.", "No retained measurement.")); }
      mois.forEach(function (x) {
        function taux(n, total) { return total > 0 ? nb(Math.round(10000 * n / total) / 100, " %") : "—"; }
        ligne(x.periode.slice(0, 7), taux(x.bon, x.observe) + l(" saines · couverture ", " healthy · coverage ") + taux(x.observe, x.total));
        ligne(l("Secondes saines / mesurées", "Healthy / measured seconds"), nb(x.bon) + " / " + nb(x.observe));
        if (local) {
          ligne(l("Reçues · lacunes estimées", "Received · inferred gaps"), nb(x.recues) + " · " + nb(x.lacunes));
        } else {
          ligne(l("Reçues · absences / référence", "Received · missing / reference"), nb(x.recues) + " · " + nb(x.pertes) + " / " + nb(x.comparees));
        }
      });
    }
    bilanMensuel(d.months || [], d.origine_mois === "hub");
    if (d.months_external && d.months_external.length) { bilanMensuel(d.months_external, false); }
    titre(l("Historique récent", "Recent history"));
    var canaux = { hub: l("Témoin du Hub", "Hub monitor"), principal: l("Principal", "Primary"), secours: l("Secours", "Standby"), acces: l("Accès", "Access"),
      station: "Station", recepteur: l("Récepteur", "Receiver") };
    (d.history || []).forEach(function (x) {
      if (v.equipe || x.canal === "principal" || x.canal === "hub") { ligne(date(x.at), canaux[x.canal] + " · " + nom(x.code)); }
    });
    ecrire(zone, "p", l("Un tiret indique une donnée absente. La visibilité au caster ne garantit pas la réception. Aucun ordre envoyé.",
      "A dash means missing data. Caster visibility does not prove reception. No commands sent."), "color:var(--mut);font-size:13px");
  }

  function diagnostic(v, d, lg) {
    function l(fr, en) { return lg === "en" ? en : fr; }
    var m = v.mesure, r = v.principal;
    var entree = !m || !Number.isFinite(m.frame) || m.frame < 0 ? "inconnu" :
      m.frame >= 30 ? "arret" : v.deltas.crc > 0 ? "alerte" : "ok";
    var station = !m ? "inconnu" : v.risques.length || v.evolution.length || v.deltas.errors > 0 ? "alerte" : "ok";
    var hub = v.source === null ? "inconnu" : v.source ? "ok" : "arret";
    var rover = !r ? "inconnu" : r.etat === "ok" ? "ok" :
      ["fige", "silence", "invalide"].includes(r.etat) ? "arret" : "alerte";
    var points = [l("Récepteur", "Receiver"), "Station", "Hub", "Rover"].map(function (texte, i) {
      return { texte: texte, etat: [entree, station, hub, rover][i] };
    });
    var depuis = r && Number.isFinite(r.depuis) ? new Date(r.depuis * 1000).toLocaleString(l("fr-FR", "en-GB")) : null;
    var duree = depuis ? l(" depuis le ", " since ") + depuis : "";
    var message;
    if (r && r.etat === "fige") {
      message = l("Le témoin reçoit la même époque", "The monitor receives the same epoch") + duree +
        l(". Contrôler l’horloge du récepteur et les corrections en sortie de Station.", ". Check the receiver clock and Station output.");
    } else if (entree === "arret") {
      message = l("Le récepteur n’alimentait plus la Station au dernier relevé. Vérifier son câble et son alimentation.",
        "The receiver was silent at last sampling. Check power and cabling.");
    } else if (v.source === false && m && m.output === true) {
      message = l("La Station signale une sortie NTRIP connectée, mais ce Hub ne voit pas la source. Vérifier le caster et le point de montage.",
        "The Station reports a connected output but this Hub cannot see the source. Check the caster and mountpoint.");
    } else if (v.source === false) {
      message = m ? l("La Station communique avec le Hub sans y diffuser. Vérifier sa sortie NTRIP.",
        "The Station reports to the Hub without streaming. Check its NTRIP output.") :
        l("Source absente et Station non observable. Vérifier la connexion et l’alimentation sur place.",
          "Source missing and Station unobserved. Check connectivity and power locally.");
    } else if (!r) {
      message = l("Réception inconnue. Vérifier le lecteur de contrôle du Hub et la fraîcheur des mesures.",
        "Reception unknown. Check the Hub reader and measurement age.");
    } else if (r.etat !== "ok") {
      var raisons = { silence: l("Le témoin ne reçoit plus d’octets", "No bytes at the monitor"),
        pertes: l("Des corrections manquent ou arrivent par à-coups", "Missing or irregular corrections"),
        retard: l("Les corrections arrivent en retard", "Corrections are late"),
        invalide: l("Aucune fin d’époque exploitable", "No usable final epoch"),
        degrade: l("Réception à contrôler", "Reception needs checking") };
      message = (raisons[r.etat] || l("État inconnu", "Unknown state")) + duree +
        l(". Contrôler la cadence, l’horloge et les erreurs CRC.", ". Check rate, clock and CRC errors.");
    } else if (!m) {
      message = l("Le témoin progresse. La télémétrie de la Station manque. Vérifier la liaison au Hub.",
        "Epochs advance. Station telemetry is missing. Check the Hub link.");
    } else if (points.some(function (p) { return p.etat !== "ok"; })) {
      message = l("Les corrections progressent. Contrôler les étapes signalées dans le détail.",
        "Corrections advance. Check the highlighted stages below.");
    } else {
      message = l("Les quatre étapes sont opérationnelles. Le témoin reçoit des corrections fraîches",
        "All four stages are operational. The monitor receives fresh corrections") + duree + ".";
    }
    if (r && r.etat !== "ok" && r === v.externe) {
      var prefixe = v.hub && v.hub.etat === "ok" ?
        l("Le Hub progresse. Vérifier la liaison du témoin externe. ", "Hub epochs advance. Check the external monitor link. ") :
        l("Alerte du témoin externe. ", "External monitor alert. ");
      message = prefixe + (r.etat === "fige" ?
        l("Il reçoit la même époque", "It receives the same epoch") + duree + "." : message);
    } else if (r && r.etat !== "ok" && v.externe && v.externe.etat === "ok") {
      message = l("Le témoin externe progresse. Contrôler le lecteur du Hub. ",
        "External epochs advance. Check the Hub reader. ") + message;
    } else if (r && r.etat === "ok" && !v.externe && d.witness && d.witness.principal) {
      message = l("La mesure externe est périmée. Seule la réception du Hub est confirmée.",
        "The external reading expired. Only Hub reception is confirmed.") +
        (points.some(function (p) { return p.etat !== "ok"; }) ? " " + message : "");
    }
    return { points: points, message: message };
  }

  function brancher(main, mp, api, lg, staff, live) {
    var zone = main.querySelector("[data-trajet]");
    if (!zone) { return; }
    if (zone.arreterSuivi) { zone.arreterSuivi(); }
    var actif = true, timer, expiration, url = location.href, sourceLue = Date.now();
    zone.arreterSuivi = function () { actif = false; clearTimeout(timer); clearTimeout(expiration); };
    function visible() { return actif && zone.isConnected && location.href === url; }
    async function lire() {
      if (!visible()) { return; }
      if (!document.hidden) {
        try {
          var debut = Date.now();
          var d = await api("/api/v1/bases/" + encodeURIComponent(mp) + "/receivers?continuity=true");
          if (!visible()) { return; }
          if (d && d.installed === false) {
            clearTimeout(expiration);
            zone.textContent = lg === "en" ? "Hub upgrade required." : "Mise à jour du Hub nécessaire.";
            return;
          }
          if (!d || d.mountpoint !== mp || !Number.isFinite(Date.parse(d.at)) ||
              d.operator !== staff || Date.now() - debut > 5000) { throw new Error(); }
          // Réutiliser la lecture initiale de la fiche. Une fiche ouverte
          // longtemps doit aussi renouveler la visibilité de la source.
          if (debut - sourceLue >= 10000) {
            live = null;
            try { live = await api("/api/v1/bases-live?mountpoints=" + encodeURIComponent(mp)); }
            catch (_) { /* La réception reste observable indépendamment. */ }
            if (!visible()) { return; }
            sourceLue = debut;
            if (Date.now() - debut > 5000) { throw new Error(); }
          }
          clearTimeout(expiration);
          // La date de lecture est celle du serveur. Le temps de la requête
          // et le temps passé à l'écran consomment la durée de validité.
          function rendre() {
            if (!visible()) { return; }
            var age = Math.max(0, Date.now() - debut), limite = 15000;
            if (age >= limite) {
              zone.textContent = lg === "en" ? "Reading expired." : "Mesure périmée.";
              return;
            }
            Object.keys(d.witness || {}).forEach(function (k) {
              var fin = validite(d.witness[k], d.at, k === "hub");
              if (fin > age) { limite = Math.min(limite, fin); }
            });
            afficher(zone, d, live, lg, staff, age);
            expiration = setTimeout(rendre, limite - age);
          }
          rendre();
        } catch (_) {
          if (!visible()) { return; }
          clearTimeout(expiration);
          zone.textContent = lg === "en" ? "Monitoring unavailable. Check access." : "Suivi indisponible. Vérifier les accès.";
        }
      }
      if (visible()) { timer = setTimeout(lire, 10000); }
    }
    lire();
  }
  window.VigieContinuite = { validite: validite, mesure: mesure, choisir: choisir, ordre: ordre, brancher: brancher, analyser: analyser, afficher: afficher, diagnostic: diagnostic };
})();
