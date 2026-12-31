// SPDX-License-Identifier: AGPL-3.0-or-later
// Lecture seule. Le contrôle qualité du Hub est le seul lecteur de production.
(function () {
  "use strict";
  var etats = ["ok", "fige", "silence", "pertes", "retard", "irregulier", "degrade",
    "invalide", "inconnu", "mesure", "attente", "horloge"];
  var TONS = { ok: ["✓", "ok"], alerte: ["!", "warn"], arret: ["×", "err"], inconnu: ["?", "mut"] };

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
    // au-delà, son début remonte à une réception saine. Même règle que mh_interne_reception_de (src/interne_faits.c).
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
  // Ce que le hub voit de cette base (src/interne_faits.c, mh_interne_constater) : un fait, jamais une cause. La cause vient
  // du hub elle aussi, avec les mots de causes.js. {{depuis}} : la date où cet état a commencé.
  var CONSTATS = {
    recepteur_muet: ["Le récepteur n’envoie plus rien à la Station.", "The receiver no longer sends anything to the Station."],
    demarrage: ["Le Hub vient de redémarrer. Attendez deux à trois minutes que les bases se reconnectent.", "The Hub just restarted. Allow two to three minutes for bases to reconnect."],
    caster: ["Le caster du Hub ne répond pas. Vérifiez son état dans Système → Serveur.", "The Hub caster is not responding. Check System → Server."],
    jamais: ["Aucune correction enregistrée pour cette base. Reliez la Station dans Bases → Appairages ou configurez sa sortie NTRIP.",
      "No corrections recorded for this base. Pair the Station under Bases → Pairing or set up its NTRIP output."],
    source_absente: ["La base n’envoie plus de corrections à ce Hub.", "The base is no longer sending corrections to this Hub."],
    horloge: ["Les dates des corrections et celle du Hub ne concordent pas.", "Correction times and the Hub time disagree."],
    premiere: ["Première mesure en cours, attendez une minute.", "First measurement in progress, allow one minute."],
    non_lue: ["La base diffuse, mais la réception est inconnue. Vérifiez le contrôle qualité dans Système → Serveur.",
      "The base is streaming but reception is unknown. Check quality control under System → Server."],
    inconnue: ["Réception inconnue. Vérifiez le suivi du Hub.", "Reception unknown. Check Hub monitoring."],
    mesure: ["Mesure de la cadence en cours.", "Measuring the correction rate."],
    attente: ["En attente de la prochaine correction à la cadence de cette base.", "Waiting for the next correction at this base’s normal rate."],
    ok: ["Tout va bien{{depuis}}. Les corrections arrivent à la sortie du caster.", "All clear{{depuis}}. Corrections are arriving at the caster output."],
    ok_source_inconnue: ["Dernière réception confirmée, état actuel de la source inconnu.", "Last reception confirmed, current source status unknown."],
    crc: ["Les corrections arrivent, mais les erreurs CRC augmentent.", "Corrections are arriving but CRC errors are increasing."],
    irregulier: ["La réception est irrégulière{{depuis}}. Aucune correction manquante détectée.", "Reception is irregular{{depuis}}. No missing corrections detected."],
    fige: ["La base répète les mêmes corrections{{depuis}}. Redémarrez le récepteur, puis la Station si cela continue.",
      "The base repeats the same corrections{{depuis}}. Restart the receiver, then the Station if the problem persists."],
    silence: ["Plus aucune correction n’arrive{{depuis}}.", "No corrections have arrived{{depuis}}."],
    pertes: ["Des corrections manquent{{depuis}}.", "Corrections are missing{{depuis}}."],
    retard: ["Les corrections arrivent trop tard{{depuis}}.", "Corrections are arriving late{{depuis}}."],
    invalide: ["Le Hub reçoit des données inutilisables{{depuis}}. Dans la Station, vérifiez le format RTCM 3 et les messages d’observation.",
      "The Hub is receiving unusable data{{depuis}}. Check the RTCM 3 output format."],
    degrade: ["Les corrections arrivent avec quelques défauts{{depuis}}.", "Some correction errors were detected{{depuis}}."]
  };
  // Une autre panne est ouverte sur cette base : « tout va bien » serait faux.
  var OK_MAIS = ["Les corrections arrivent à la sortie du caster{{depuis}}.", "Corrections are arriving at the caster output{{depuis}}."];
  var RECEPTION = ["horloge", "mesure", "attente", "ok", "ok_source_inconnue", "crc", "irregulier", "fige", "silence", "pertes", "retard", "invalide", "degrade"];

  // `d` : le trajet lu par le hub ; `vu` : sa réponse pour cette base (GET /api/v1/ia-interne/causes).
  function diagnostic(d, vu, lg, age) {
    age = age || 0;
    var C = window.VigieCauses, i = lg === "en" ? 1 : 0;
    function l(fr, en) { return i ? en : fr; }
    var m = d.samples && d.samples[0];
    if (!m || !recente(d, m.at, age, 180000)) { m = null; }
    var k = vu && Object.prototype.hasOwnProperty.call(CONSTATS, vu.constat) ? vu.constat : "", s = vu && Array.isArray(vu.trajet) ? vu.trajet.slice(0, 4) : [];
    // La mesure du hub vieillit pendant que la page est ouverte : passé son délai, elle ne dit plus rien.
    if (RECEPTION.indexOf(k) >= 0 && !(vu.valable_s > 0 && age < vu.valable_s * 1000)) {
      k = s[2] === "ok" ? (d.starting ? "premiere" : "non_lue") : d.starting ? "demarrage" : "inconnue";
      s[3] = "inconnu";
    }
    var causes = k && vu && C ? (vu.causes || []).filter(function (c) {
      return C.aDire(c) && !(k === "demarrage" && c.cause === "hub_redemarre") && !(k === "jamais" && c.cause === "hors_table");
    }) : [];
    var r = d.witness && d.witness.hub, depuis = r && Number.isFinite(r.depuis) && RECEPTION.indexOf(k) >= 0 ? l(" depuis le ", " since ") +
      new Date(r.depuis * 1000).toLocaleString(l("fr-FR", "en-GB")) : "";
    var constat = (k === "ok" && causes.length ? OK_MAIS : k ? CONSTATS[k] :
      ["Le hub n’a pas pu dire si cette base fonctionne. Pour le savoir, réessayez dans une minute.", "The hub could not read the status of this base. To check whether it works, try again in a minute."])[i].replace("{{depuis}}", depuis);
    if (d.operator === false && ["caster", "non_lue"].indexOf(k) >= 0) {
      constat = constat.split(". ")[0] + ". " + l("Prévenez les personnes qui gèrent le hub.", "Notify the people who run the hub.");
    }
    var lignes = causes.map(function (c, n) { return C.lignes(c, lg, { geste: !n, base: d.mountpoint, role: d.operator === false ? "owner" : "operator" }); });
    return { points: [l("Récepteur", "Receiver"), "Station", "Hub", l("Témoin Hub", "Hub monitor")].map(function (texte, n) {
      return { texte: texte, etat: TONS[s[n]] ? s[n] : "inconnu" };
    }), constat: constat, lignes: lignes, message: [constat].concat(lignes.map(function (v) {
      return v.map(function (x) { return x[0] + C.deux(lg) + x[1]; }).join(" ");
    })).join(" ").replace(/\u00a0/g, " "), serveur: d.operator !== false && ["caster", "horloge", "non_lue"].indexOf(k) >= 0, mesure: m, code: k };
  }

  // Instantané local rtkc-path-1 produit par la Station. Les relevés des deux
  // machines peuvent viser des trames différentes. Ne pas en déduire une latence.
  var ETAPES = {
    sent: ["Écriture constatée", "Write recorded"], pending: ["Écriture en attente", "Write pending"],
    excluded: ["Exclu en sortie", "Excluded at output"], not_produced: ["Non produit", "Not produced"],
    unavailable: ["État indisponible", "Status unavailable"]
  };
  var FILTRES = {
    drop: ["Exclusion explicite", "Explicit exclusion"], keep: ["Hors sélection", "Outside selection"],
    pipeline: ["Filtre de chaîne", "Pipeline filter"], osnma: ["Contrôle OSNMA", "OSNMA check"]
  };
  function lireReleve(code, d, age) {
    var r, maintenant = Date.parse(d.at) + age;
    function valide(n) { return Number.isSafeInteger(n) && n > 0 && n <= 8640000000000000; }
    if (!code.trim()) { return {}; }
    if (code.length > 700) { return { erreur: "format" }; }
    try { r = JSON.parse(code); } catch (_) { return { erreur: "format" }; }
    if (!r || r.format !== "rtkc-path-1" || typeof r.mountpoint !== "string" ||
        !Number.isInteger(r.type) || r.type < 1 || r.type > 4095 || !valide(r.at_ms) ||
        typeof r.state !== "string" || !Object.hasOwn(ETAPES, r.state) ||
        (r.reason !== null && (typeof r.reason !== "string" || !Object.hasOwn(FILTRES, r.reason))) ||
        (r.state === "sent" && !r.written_ms) ||
        ![r.input_ms, r.produced_ms, r.written_ms].every(function (n) {
          return n === null || (valide(n) && n <= r.at_ms + 5000);
        })) { return { erreur: "format" }; }
    if (r.mountpoint !== d.mountpoint) { return { erreur: "base" }; }
    if (d.clock_shift || !valide(maintenant) || r.at_ms > maintenant + 5000) { return { erreur: "horloge" }; }
    if (maintenant - r.at_ms >= 120000) { return { erreur: "ancien" }; }
    return { releve: r };
  }

  function chronologie(zone, d, age, lg, ajouter) {
    var i = lg === "en" ? 1 : 0;
    function l(fr, en) { return i ? en : fr; }
    var pli = zone.querySelector("[data-chrono]");
    if (!pli) {
      pli = ajouter(zone, "details");
      pli.setAttribute("data-chrono", "");
      ajouter(pli, "summary", l("Chronologie", "Timeline"));
      ajouter(pli, "p", l("Dans Station → Liaisons, choisissez Comparer avec le Hub. Le relevé facultatif reste dans cette page.",
        "In Station → Links, choose Compare with Hub. The optional snapshot stays on this page."));
      var champ = ajouter(pli, "textarea");
      champ.setAttribute("aria-label", l("Relevé de la Station", "Station snapshot"));
      champ.maxLength = 700;
      champ.spellcheck = false;
      champ.autocomplete = "off";
      champ.style.cssText = "width:100%;display:block;box-sizing:border-box;min-height:5em;padding:8px 10px;border:1px solid var(--line);border-radius:8px;background:var(--p2);color:var(--ink);font:inherit";
      var label = ajouter(pli, "label");
      ajouter(label, "input").type = "checkbox";
      ajouter(label, "span", l(" Je confirme que cette sortie alimente ce caster.", " I confirm this output feeds this caster."));
      ajouter(pli, "p").setAttribute("role", "status");
      ajouter(pli, "ol").style.overflowWrap = "anywhere";
      ajouter(pli, "small", l("Derniers relevés UTC indépendants. Le témoin lit le flux global. Le type reçu et la réception sur le rover de terrain restent à vérifier.",
        "Independent latest UTC readings. The monitor reads the entire stream. The received type and field rover reception remain unverified."));
    }
    var code = pli.querySelector("textarea"), accord = pli.querySelector("input");
    var liste = pli.querySelector("ol"), message = pli.querySelector("[role=status]");
    var debut = Date.now();
    function actualiser() {
      var delai = age + Math.max(0, Date.now() - debut), evenements = [];
      var lu = lireReleve(code.value, d, delai), r = lu.releve;
      var erreurs = {
        format: l("Relevé invalide ou incomplet.", "Invalid or incomplete snapshot."),
        base: l("Autre point de montage.", "Different mountpoint."),
        horloge: l("Vérifiez les horloges avant de comparer.", "Check clocks before comparing."),
        ancien: l("Relevé expiré. Copiez un nouveau relevé.", "Snapshot expired. Copy a new one.")
      };
      function ajouterDate(ms, nom) {
        if (Number.isFinite(ms)) { evenements.push({ ms: ms, nom: nom }); }
      }
      var suivi = d.witness && d.witness.hub, m = d.samples && d.samples[0];
      ajouterDate(Date.parse(d.last_use), l("Contact Station", "Station contact"));
      if (m) { ajouterDate(Date.parse(m.at), l("Télémétrie reçue", "Telemetry received")); }
      if (suivi) {
        var nom = l("Mesure du témoin Hub", "Hub monitor reading");
        if (!recente(d, suivi.at, delai, 25000)) { nom += l(" · ancienne", " · stale"); }
        else if (Number.isSafeInteger(suivi.recues)) { nom += l(" · reçues ", " · received ") + suivi.recues; }
        ajouterDate(Date.parse(suivi.at), nom);
      }
      var texte = erreurs[lu.erreur] || "";
      if (r && !accord.checked) { texte = l("Confirmez la destination pour comparer.", "Confirm the destination to compare."); }
      if (r && accord.checked) {
        var type = "RTCM " + r.type + " · ";
        texte = type + ETAPES[r.state][i] + (r.reason ? " · " + FILTRES[r.reason][i] : "");
        ajouterDate(r.at_ms, l("Relevé Station", "Station snapshot"));
        function station(ms, titre) {
          if (ms === null) { texte += " · " + titre + l(" sans mesure", " unmeasured"); }
          else { ajouterDate(ms, titre); }
        }
        station(r.input_ms, l("Entrée tous types", "Input, all types"));
        station(r.produced_ms, type + l("Production", "Production"));
        station(r.written_ms, type + l("Dernière écriture locale", "Last local write"));
      }
      if (message.textContent !== texte) { message.textContent = texte; }
      liste.replaceChildren();
      evenements.sort(function (a, b) { return a.ms - b.ms; }).forEach(function (x) {
        ajouter(liste, "li", new Date(x.ms).toISOString() + " · " + x.nom);
      });
      if (!evenements.length) { ajouter(liste, "li", l("Aucune mesure datée", "No timestamped readings")); }
    }
    code.oninput = function () { accord.checked = false; actualiser(); };
    accord.onchange = actualiser;
    actualiser();
  }

  function afficher(zone, d, vu, lg, age) {
    function l(fr, en) { return lg === "en" ? en : fr; }
    function date(t) { return Number.isFinite(Date.parse(t)) ? new Date(t).toLocaleString(l("fr-FR", "en-GB")) : "—"; }
    function nb(x) { return Number.isFinite(x) ? String(x) : "—"; }
    function ajouter(parent, tag, texte) {
      var el = document.createElement(tag);
      if (texte) { el.textContent = texte; }
      parent.appendChild(el);
      return el;
    }
    var v = diagnostic(d, vu, lg, age);
    var bande = zone.querySelector("[data-etapes]"), pli = zone.querySelector("details");
    if (!bande) {
      zone.replaceChildren();
      bande = ajouter(zone, "div");
      bande.setAttribute("data-etapes", "");
      bande.style.cssText = "display:flex;align-items:center;gap:6px;flex-wrap:wrap";
      ajouter(zone, "p");
      ajouter(zone, "div").setAttribute("data-causes", "");
      pli = ajouter(zone, "details");
      ajouter(pli, "summary", l("Détail de la réception", "Reception details")).style.cursor = "pointer";
      ajouter(pli, "div");
    }
    bande.replaceChildren();
    v.points.forEach(function (p, i) {
      if (i) { ajouter(bande, "span", "→"); }
      var ton = TONS[p.etat];
      ajouter(bande, "strong", ton[0] + " " + p.texte).style.color = "var(--" + ton[1] + ")";
    });
    var texte = zone.querySelector("p");
    if (!texte.firstChild) { texte.appendChild(document.createTextNode("")); }
    texte.firstChild.nodeValue = v.constat;
    var lien = texte.querySelector("a");
    if (v.serveur && !lien) {
      ajouter(texte, "a", l(" Ouvrir Serveur", " Open Server")).href = "serveur.html";
    } else if (!v.serveur && lien) { lien.remove(); }
    // La cause trouvée par le hub, ce qui la montre, ce qui manque, et quoi faire d'abord ; puis les autres pannes de la base.
    var causes = zone.querySelector("[data-causes]");
    causes.replaceChildren();
    v.lignes.forEach(function (c, n) {
      var bloc = ajouter(causes, "div");
      bloc.style.cssText = "margin:0 0 12px;font-size:14px;line-height:1.55;overflow-wrap:anywhere";
      if (n) { ajouter(bloc, "div", window.VigieCauses.aussi(lg)).style.color = "var(--mut)"; }
      c.forEach(function (x) {
        var p = ajouter(bloc, "div");
        ajouter(p, "strong", x[0] + window.VigieCauses.deux(lg));
        p.appendChild(document.createTextNode(x[1]));
      });
    });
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
    chronologie(zone, d, age || 0, lg, ajouter);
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
          var rep = initial ? [serie.trajet, serie.causes] : await Promise.all([api("/api/v1/bases/" + code + "/receivers?continuity=true"),
            api("/api/v1/ia-interne/causes?mountpoint=" + code).catch(function () { return null; })]);
          if (!visible()) { return; }
          var d = rep[0], vu = rep[1] && Array.isArray(rep[1].items) ? rep[1].items.filter(function (x) { return x.mountpoint === mp; })[0] : null;
          if (!d || d.mountpoint !== mp || !Number.isFinite(Date.parse(d.at)) || d.operator !== staff ||
              Date.now() - debut > (initial ? 15000 : 5000)) { throw new Error(); }
          if (!initial) {
            serie.trajet = d;
            serie.causes = rep[1];
            serie.depart = debut;
          }
          clearTimeout(expiration);
          function rendre() {
            if (!visible()) { return; }
            var age = Math.max(0, Date.now() - debut), limite = 15000;
            if (age >= limite) { zone.textContent = lg === "en" ? "Reading expired." : "Mesure périmée."; return; }
            var fin = vu && vu.valable_s > 0 ? vu.valable_s * 1000 : 0;
            if (fin > age) { limite = Math.min(limite, fin); }
            afficher(zone, d, vu, lg, age);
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
