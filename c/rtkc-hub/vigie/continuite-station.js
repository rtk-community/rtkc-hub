// SPDX-License-Identifier: AGPL-3.0-or-later
// Lecture seule. Les droits et le périmètre propriétaire sont vérifiés par le Hub.
(function () {
  "use strict";
  function bouton(lg) {
    return '<button type="button" class="btn" data-continuite style="min-height:44px;padding:8px 14px;cursor:pointer">' +
      (lg === "en" ? "Track corrections to the rover" : "Suivre les corrections jusqu’au rover") + "</button>";
  }

  function analyser(d, live, staff) {
    var maintenant = Date.parse(d.at);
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
      return x && frais(x.at, 15) ? x : null;
    }
    var principal = voie("principal"), secours = voie("secours"), freins = [];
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
      if (!principal || principal.etat !== "ok" || !(principal.stable >= 60)) { freins.push("principal"); }
      if (!secours || secours.etat !== "ok" || !(secours.stable >= 60)) { freins.push("secours"); }
    }
    return { source: source, principal: principal, secours: secours, equipe: equipe,
      mesure: recent ? sample : null, deltas: deltas, risques: risques, evolution: evolution, freins: freins };
  }

  function ecrire(parent, tag, texte, style) {
    var el = document.createElement(tag);
    if (texte !== null) { el.textContent = texte; }
    if (style) { el.style.cssText = style; }
    parent.appendChild(el);
    return el;
  }

  function afficher(zone, d, live, lg, staff) {
    var v = analyser(d, live, staff), r = v.principal;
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
      principal: l("Rover principal instable ou absent", "Primary rover unstable or absent"),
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
    zone.replaceChildren();
    var etat = r ? nom(r.etat) : l("Réception non mesurée", "Reception not measured");
    ecrire(zone, "strong", etat, "font-size:21px;color:var(--" + (!r ? "mut" : r.etat === "ok" ? "ok" : "warn") + ")");
    var conseil = !r ? l("Vérifier que le témoin envoie ses relevés.", "Check that the monitor is reporting.") :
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
    ligne(p && p.mode === "invitation" ? l("Invitation créée", "Invitation created") : l("Appairage demandé", "Pairing requested"), date(p && p.created_at));
    ligne(l("Confirmation Station", "Station confirmation"), p && p.state === "accepted" ? l("En attente", "Pending") :
      p && p.state === "done" && !p.updated_at ? l("Confirmée, date inconnue", "Confirmed, date unknown") : date(p && p.updated_at));
    ligne(l("Dernier accès valide observé", "Last valid access observed"), date(d.last_use));
    ligne(l("Première télémétrie conservée", "First retained telemetry"), date(d.first_telemetry));
    ligne(l("Première session source conservée", "First retained source session"), date(d.first_source));
    ligne(l("Première correction du témoin", "First monitor correction"), date(d.first_rover));
    if (r) {
      titre(l("Rover témoin · dernière fenêtre de 5 s", "Monitor rover · latest 5 s window"));
      ligne(l("Époques reçues en progression", "Progressing epochs"), nb(r.recues));
      ligne(l("Répétitions / inversions", "Repeats / inversions"), nb(r.repetitions) + " / " + nb(r.inversions));
      ligne(l("Intervalle maximal entre lectures", "Longest read interval"), r.intervalle_ms ? nb(r.intervalle_ms, " ms") : "—");
      ligne(l("Lacunes estimées par cadence", "Gaps inferred from rate"), nb(r.lacunes));
      ligne(l("Absences vérifiées / référence", "Missing / reference"), r.comparees ? nb(r.pertes) + " / " + nb(r.comparees) : l("Sans comparaison", "No comparison"));
      ligne(l("CRC / groupes incomplets", "CRC / incomplete groups"), nb(r.crc) + " / " + nb(r.incompletes));
      ligne(l("Hors délai / autre station", "Late / other station"), nb(r.hors_delai) + " / " + nb(r.station));
    }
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
    titre(l("Disponibilité observée · mois UTC", "Observed availability · UTC months"));
    if (!(d.months || []).length) { ecrire(zone, "p", l("Pas de mesure conservée.", "No retained measurement.")); }
    (d.months || []).forEach(function (x) {
      function taux(n, total) { return total > 0 ? nb(Math.round(10000 * n / total) / 100, " %") : "—"; }
      ligne(x.periode.slice(0, 7), taux(x.bon, x.observe) + l(" saines · couverture ", " healthy · coverage ") + taux(x.observe, x.total));
      ligne(l("Secondes saines / mesurées", "Healthy / measured seconds"), nb(x.bon) + " / " + nb(x.observe));
      ligne(l("Reçues · absences / référence", "Received · missing / reference"), nb(x.recues) + " · " + nb(x.pertes) + " / " + nb(x.comparees));
    });
    titre(l("Historique récent", "Recent history"));
    var canaux = { principal: l("Principal", "Primary"), secours: l("Secours", "Standby"), acces: l("Accès", "Access"),
      station: "Station", recepteur: l("Récepteur", "Receiver") };
    (d.history || []).forEach(function (x) {
      if (v.equipe || x.canal === "principal") { ligne(date(x.at), canaux[x.canal] + " · " + nom(x.code)); }
    });
    ecrire(zone, "p", l("Un tiret indique une donnée absente. La visibilité au caster ne garantit pas la réception. Aucun ordre envoyé.",
      "A dash means missing data. Caster visibility does not prove reception. No commands sent."), "color:var(--mut);font-size:13px");
  }

  function brancher(main, mp, api, lg, staff) {
    var ouvrir = main.querySelector("[data-continuite]");
    if (!ouvrir) { return; }
    ouvrir.addEventListener("click", function () {
      var parent = main.closest(".app") || document.body, url = location.href;
      var dlg = ecrire(parent, "dialog", null, "width:min(640px,95vw);max-height:88vh;overflow:auto;background:var(--p);color:var(--ink);border:1px solid var(--line);border-radius:16px;padding:18px;overflow-wrap:anywhere");
      var h = ecrire(dlg, "div", null, "display:flex;align-items:center;justify-content:space-between;position:sticky;top:-18px;background:var(--p);padding:10px 0;gap:8px");
      var titre = (lg === "en" ? "Station to rover" : "Station et rover") + " · " + mp;
      dlg.setAttribute("aria-label", titre);
      ecrire(h, "strong", titre);
      var fermer = ecrire(h, "button", lg === "en" ? "Close" : "Fermer", "min-height:40px;padding:0 12px;cursor:pointer");
      var zone = ecrire(dlg, "div", lg === "en" ? "Loading…" : "Lecture…"), timer, expiration;
      function fin() { clearTimeout(timer); clearTimeout(expiration); window.removeEventListener("hashchange", quitter); dlg.remove(); }
      function quitter() { dlg.close(); fin(); }
      dlg.addEventListener("close", fin);
      fermer.addEventListener("click", quitter);
      window.addEventListener("hashchange", quitter);
      dlg.showModal();
      async function lire() {
        if (!dlg.open || !dlg.isConnected || location.href !== url) { quitter(); return; }
        if (!document.hidden) {
          try {
            var debut = Date.now();
            var d = await api("/api/v1/bases/" + encodeURIComponent(mp) + "/receivers?continuity=true");
            if (d && d.installed === false) {
              zone.textContent = lg === "en" ? "Monitoring is not installed on this Hub." : "Suivi non installé sur ce Hub.";
              return;
            }
            if (!d || d.mountpoint !== mp || !d.at || d.operator !== staff) { throw new Error(); }
            var live = await api("/api/v1/bases-live").catch(function () { return null; });
            if (!dlg.open || location.href !== url) { return; }
            if (Date.now() - debut > 10000) { throw new Error(); }
            afficher(zone, d, live, lg, staff);
            clearTimeout(expiration);
            expiration = setTimeout(function () {
              zone.textContent = lg === "en" ? "Reading expired. Checking again…" : "Relevé périmé. Nouvelle lecture en attente…";
            }, 15000);
          } catch (_) {
            clearTimeout(expiration);
            zone.textContent = lg === "en" ? "Monitoring unavailable. Check access." : "Suivi indisponible. Vérifier les accès.";
          }
        }
        if (dlg.open && dlg.isConnected) { timer = setTimeout(lire, 10000); }
      }
      lire();
    });
  }
  window.VigieContinuite = { bouton: bouton, brancher: brancher, analyser: analyser, afficher: afficher };
})();
