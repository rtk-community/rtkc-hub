// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Secours » : données du hub (routes propres au hub C) :
//   GET/PUT /api/v1/bascule/assistant (réponses de l'assistant, étapes, état de la copie des données,
//   proposition de réglage du contrôleur deploy/failover ; relecture).
// Partie ajoutée, avec ses éléments : état de la bascule du caster (GET /api/v1/bascule/caster,
// lecture seule, fermé par défaut sur le hub).
// Rien ici n'agit sur les machines : ni bascule, ni isolement, ni essai. La bascule automatique
// reste coupée ; le hub le dit et dit pourquoi. La redondance observée et le contrôle de bascule
// se trouvent dans le second onglet, avec les fenêtres de maintenance.
/* global Vigie, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  var LIEUX = ["meme_hebergeur", "autre_hebergeur", "autre_pays"], ISOS = ["boitier", "hebergeur", "aucun"];
  var T = {
    fr: {
      titre: "Machine de secours", desc: "Si le hub tombe en panne, une seconde machine reprend le service. L’assistant pose ses questions une à une ; rien ne change tant que vous n’avez pas tout relu.",
      coupee: "Bascule automatique coupée", question: function (n, t) { return "QUESTION " + n + " SUR " + t; },
      active: "La bascule automatique est allumée.",
      q: [
        ["Quelle machine reprendra le service si le hub tombe en panne ?", "La machine de secours garde une copie des données et attend. Plus elle est loin du hub (autre hébergeur, autre pays), moins une même panne peut toucher les deux machines."],
        ["La copie des données vers la machine de secours est-elle à jour ?", "La copie se constate, elle ne se règle pas ici : le contrôleur des machines (deploy/failover) écrit son état, que le hub relit."],
        ["Comment empêcher l’ancienne machine de répondre encore, une fois la machine de secours en service ?", "Si les deux machines se croient en service en même temps, elles écrivent chacune de leur côté et les données se contredisent. Avant de prendre la main, la machine de secours doit donc pouvoir <b>isoler</b> l’ancienne : la couper, ou lui retirer son adresse."],
        ["Après combien de temps de panne la machine de secours prend-elle la main ?", "Trop court, une coupure passagère déclenche une bascule inutile ; trop long, les rovers restent sans correction. Le contrôleur des machines accepte de 30 à 300 secondes d’échecs sans interruption."],
        ["La bascule a-t-elle été essayée ?", "L’essai se fait sur les machines, avec le contrôleur (deploy/failover) : le hub ne le lance pas. Le contrôleur enregistre le début, la fin et le résultat de chaque bascule, que le hub relit ici. Faites-le avant de mettre la bascule en route."],
        ["Tout relire avant la mise en route", "Relisez les réponses. La relecture ne met rien en route : le réglage proposé ci-dessous se recopie à la main dans la configuration du contrôleur, sur les machines, et la bascule automatique ne s’allume que là."]
      ],
      hote: "Nom ou adresse de la machine de secours", hoteAide: "sans port ; 253 caractères au plus", lieuL: "Lieu de la machine de secours",
      lieux: { meme_hebergeur: ["Chez le même hébergeur", "Plus simple, mais une panne de l’hébergeur arrête les deux machines."], autre_hebergeur: ["Chez un autre hébergeur", "Une panne d’un hébergeur ne touche qu’une machine."], autre_pays: ["Chez un autre hébergeur, dans un autre pays", "Le plus sûr : ni l’hébergeur ni la région ne sont communs."] },
      lieuCourt: { meme_hebergeur: "même hébergeur", autre_hebergeur: "autre hébergeur", autre_pays: "autre hébergeur, autre pays" },
      isoL: "Moyen d’isolement", recommande: "Recommandé",
      isos: { boitier: ["Un boîtier d’isolement indépendant", "Une prise ou un interrupteur pilotable, branché sur l’alimentation de l’ancienne machine, joignable par un autre chemin qu’Internet. C’est le plus sûr."],
        hebergeur: ["La coupure par l’hébergeur", "La machine de secours demande à l’hébergeur d’arrêter l’ancienne. Marche si l’hébergeur répond, ce qui n’est pas garanti pendant une panne."],
        aucun: ["Je n’ai pas encore de moyen", "La bascule restera manuelle : vous serez prévenu, et c’est vous qui la lancerez après avoir vérifié que l’ancienne machine est arrêtée."] },
      isoCourt: { boitier: "boîtier d’isolement", hebergeur: "coupure par l’hébergeur", aucun: "aucun : bascule manuelle" },
      boitier: "Boîtier d’isolement", boitierAdr: "Adresse du boîtier", sortie: "Sortie à couper", prise: function (n) { return "Prise " + n; },
      pasDeTest: "Test du boîtier non disponible : le hub ne connaît pas la façon de parler au boîtier (adaptateur externe du contrôleur), et le seul essai possible serait de couper la prise, une action réelle. L’essai se fait depuis la machine de secours.",
      echec: "Durée d’échecs avant la bascule (s)", echecAide: function (a, b) { return "de " + a + " à " + b + " secondes"; },
      copieQ: "Copie des données", essaiQ: "Essai de bascule",
      relue: function (q) { return "Relu le " + q + "."; }, pasRelue: "Pas encore relu.", relire: "J’ai tout relu", rerelire: "Reprendre la relecture",
      proposition: "Réglage proposé pour le contrôleur (à recopier sur les machines)",
      precedente: "Question précédente", suivante: "Question suivante", terminer: "Enregistrer",
      etapes: "Les étapes", surT: function (n, t) { return n + " sur " + t; }, etatsSr: { done: "fait :", current: "en cours :", todo: "à venir :", outside: "sur les machines :" },
      aChoisir: "à choisir",
      copie: function (c) {
        if (c.state === "recent") { return c.peer_healthy && typeof c.lag_seconds === "number" ? "copie à jour, retard " + unFr(c.lag_seconds) + " s" : "copie pas à jour"; }
        return { stale: "état trop ancien", unconfigured: "état non relié au hub", unavailable: "état illisible", invalid: "état refusé" }[c.state] || "état inconnu";
      },
      copieLong: function (c) {
        if (c.state === "recent") { return (c.peer_healthy ? "Machine de secours joignable" : "Machine de secours pas joignable") + (typeof c.lag_seconds === "number" ? ", retard de la copie : " + unFr(c.lag_seconds) + " s." : ", retard de la copie inconnu."); }
        return c.state === "unconfigured" ? "Le hub ne lit pas l’état du contrôleur (réglage FAILOVER_STATUS_FILE absent) : la copie ne peut pas être constatée." : "L’état du contrôleur n’a pas pu être lu ou date de plus de 15 s.";
      },
      regle: function (n) { return n + " s d’échecs"; },
      panne: "Ce qui se passera en cas de panne", quandPret: "quand tout sera en place",
      detection: "Détection", detectionTxt: function (o, f) { return "La machine de secours interroge le hub toutes les " + o + " s au plus. Après " + f + " s d’échecs sans interruption, elle décide de prendre la main."; },
      isoBascule: "Isolement, puis bascule", isoBasculeTxt: "Elle isole l’ancienne machine, puis reprend le service. Le contrôleur enregistre la durée de chaque bascule.",
      retour: "Retour à la normale", retourTxt: "Jamais automatique : vous relancez l’ancienne machine en secours, après une remise à niveau de ses données.",
      aujourdhui: "Aujourd’hui",
      deja: "Déjà réglé", machineL: "Machine de secours", lieu: "Lieu", copieL: "Copie des données", essai: "Dernier essai de bascule",
      // Essais enregistrés par le contrôleur (transitions.json, relu par le hub : a.tests).
      essais: function (t, court) {
        t = t || {};
        var p = t.last_promote, l = t.last;
        if (t.state === "recorded" && p) {
          var duree = typeof p.duration_seconds === "number" ? "durée " + unFr(p.duration_seconds) + " s" : "durée inconnue (horloge du contrôleur illisible)";
          return (p.result === "ok" ? "réussi" : "raté") + (p.started_at ? " le " + S.dateHeure(p.started_at, "fr") : "") + (court ? "" : ", " + duree + ", " + (p.origin === "automatic" ? "bascule automatique" : "demandé sur la machine"));
        }
        if (t.state === "recorded" && l) { return "aucune bascule ; dernière réintégration " + (l.result === "ok" ? "réussie" : "ratée") + (l.started_at ? " le " + S.dateHeure(l.started_at, "fr") : ""); }
        if (t.state === "none") { return "aucun essai enregistré par le contrôleur"; }
        if (court) { return "inconnu"; }
        return { unconfigured: "inconnu : le hub ne lit pas l’état du contrôleur (réglage FAILOVER_STATUS_FILE absent)", invalid: "inconnu : le relevé des essais du contrôleur est refusé (format inattendu)" }[t.state] ||
          "inconnu : aucun relevé des essais du contrôleur (fichier transitions.json absent ou illisible)";
      }, relecture: "Relecture",
      enregistre: "Réponse enregistrée.",
      // bascule du caster (ajout)
      caster: "Bascule du caster", casterFerme: "Lecture de l’état du décideur fermée sur ce hub (réglage MH_SECOURS_CASTER_ETAT).", casterAbsent: "Le décideur n’a encore rien écrit.",
      age: function (s) { return "état écrit il y a " + s + " s"; }, etat: "État", mode: "Mode", decision: "Dernière décision", voix: "Voix (panne · secours · retour / quorum)", dns: "Nom DNS", dnsLu: "Adresse lue", alerte: "Alerte",
      etats: { surveillance: "surveillance", basculee: "basculée", suspendu: "suspendu" }, modes: { observation: "observation seulement", automatique: "automatique" },
      decisions: { rien: "rien", panne_minoritaire: "panne vue par une minorité", quorum_injoignable: "quorum injoignable", secours_en_echec: "secours en échec", basculer: "basculer" },
      obs: ["Observateur", "Joint", "Principal", "Secours", "Tours", "Réussis"], oui: "oui", non: "non"
    },
    en: {
      titre: "Standby machine", desc: "If the hub fails, a second machine takes over. The assistant asks its questions one at a time; nothing changes until you have reviewed everything.",
      coupee: "Automatic failover off", question: function (n, t) { return "QUESTION " + n + " OF " + t; },
      active: "Automatic failover is on.",
      q: [
        ["Which machine will take over if the hub fails?", "The standby machine keeps a copy of the data and waits. The further it is from the hub (other host, other country), the less one failure can hit both machines."],
        ["Is the data copy to the standby machine up to date?", "The copy is observed, not set here: the machines’ controller (deploy/failover) writes its state, which the hub reads."],
        ["How do we stop the old machine from still answering once the standby machine has taken over?", "If both machines believe they are in service at the same time, each writes on its own side and the data contradict each other. Before taking over, the standby machine must therefore be able to <b>isolate</b> the old one: switch it off, or take its address away."],
        ["After how long an outage does the standby machine take over?", "Too short, a brief cut triggers a useless failover; too long, rovers stay without corrections. The machines’ controller accepts 30 to 300 seconds of continuous failures."],
        ["Has the failover been tested?", "The test is run on the machines, with the controller (deploy/failover): the hub does not start it. The controller records the start, end and result of each failover, which the hub reads here. Run it before switching failover on."],
        ["Review everything before starting", "Review the answers. Reviewing starts nothing: the proposed setting below is copied by hand into the controller’s configuration, on the machines, and automatic failover is only switched on there."]
      ],
      hote: "Standby machine name or address", hoteAide: "no port; 253 characters at most", lieuL: "Standby machine location",
      lieux: { meme_hebergeur: ["At the same host", "Simpler, but a host outage stops both machines."], autre_hebergeur: ["At another host", "A host outage only hits one machine."], autre_pays: ["At another host, in another country", "The safest: neither host nor region is shared."] },
      lieuCourt: { meme_hebergeur: "same host", autre_hebergeur: "other host", autre_pays: "other host, other country" },
      isoL: "Isolation method", recommande: "Recommended",
      isos: { boitier: ["An independent isolation device", "A remotely controlled outlet or switch on the old machine's power, reachable by a path other than the Internet. The safest choice."],
        hebergeur: ["Shutdown by the host", "The standby machine asks the host to stop the old one. Works if the host answers, which is not guaranteed during an outage."],
        aucun: ["I have no means yet", "Failover stays manual: you will be notified, and you start it yourself after checking the old machine is off."] },
      isoCourt: { boitier: "isolation device", hebergeur: "shutdown by the host", aucun: "none: manual failover" },
      boitier: "Isolation device", boitierAdr: "Device address", sortie: "Outlet to cut", prise: function (n) { return "Outlet " + n; },
      pasDeTest: "Device test not available: the hub does not know how to talk to the device (the controller's external adapter), and the only possible test would be to cut the outlet, a real action. The test is run from the standby machine.",
      echec: "Failures before failover (s)", echecAide: function (a, b) { return "from " + a + " to " + b + " seconds"; },
      copieQ: "Data copy", essaiQ: "Failover test",
      relue: function (q) { return "Reviewed on " + q + "."; }, pasRelue: "Not reviewed yet.", relire: "I have reviewed everything", rerelire: "Review again",
      proposition: "Proposed controller setting (to copy onto the machines)",
      precedente: "Previous question", suivante: "Next question", terminer: "Save",
      etapes: "Steps", surT: function (n, t) { return n + " of " + t; }, etatsSr: { done: "done:", current: "in progress:", todo: "to come:", outside: "on the machines:" },
      aChoisir: "to choose",
      copie: function (c) {
        if (c.state === "recent") { return c.peer_healthy && typeof c.lag_seconds === "number" ? "copy up to date, " + unEn(c.lag_seconds) + " s behind" : "copy not up to date"; }
        return { stale: "state too old", unconfigured: "state not linked to the hub", unavailable: "state unreadable", invalid: "state refused" }[c.state] || "unknown state";
      },
      copieLong: function (c) {
        if (c.state === "recent") { return (c.peer_healthy ? "Standby machine reachable" : "Standby machine not reachable") + (typeof c.lag_seconds === "number" ? ", copy " + unEn(c.lag_seconds) + " s behind." : ", copy delay unknown."); }
        return c.state === "unconfigured" ? "The hub does not read the controller state (FAILOVER_STATUS_FILE not set): the copy cannot be observed." : "The controller state could not be read or is older than 15 s.";
      },
      regle: function (n) { return n + " s of failures"; },
      panne: "What will happen if the hub fails", quandPret: "once everything is set",
      detection: "Detection", detectionTxt: function (o, f) { return "The standby machine checks the hub at least every " + o + " s. After " + f + " s of continuous failures, it decides to take over."; },
      isoBascule: "Isolation, then failover", isoBasculeTxt: "It isolates the old machine, then takes over. The controller records how long each failover takes.",
      retour: "Back to normal", retourTxt: "Never automatic: you restart the old machine as standby, after bringing its data up to date.",
      aujourdhui: "Today",
      deja: "Already set", machineL: "Standby machine", lieu: "Place", copieL: "Data copy", essai: "Last failover test",
      essais: function (t, court) {
        t = t || {};
        var p = t.last_promote, l = t.last;
        if (t.state === "recorded" && p) {
          var duree = typeof p.duration_seconds === "number" ? "took " + unEn(p.duration_seconds) + " s" : "length unknown (controller clock unreadable)";
          return (p.result === "ok" ? "succeeded" : "failed") + (p.started_at ? " on " + S.dateHeure(p.started_at, "en") : "") + (court ? "" : ", " + duree + ", " + (p.origin === "automatic" ? "automatic failover" : "requested on the machine"));
        }
        if (t.state === "recorded" && l) { return "no failover; last rejoin " + (l.result === "ok" ? "succeeded" : "failed") + (l.started_at ? " on " + S.dateHeure(l.started_at, "en") : ""); }
        if (t.state === "none") { return "no test recorded by the controller"; }
        if (court) { return "unknown"; }
        return { unconfigured: "unknown: the hub does not read the controller state (FAILOVER_STATUS_FILE not set)", invalid: "unknown: the controller's test record was refused (unexpected format)" }[t.state] ||
          "unknown: no test record from the controller (transitions.json missing or unreadable)";
      }, relecture: "Review",
      enregistre: "Answer saved.",
      caster: "Caster failover", casterFerme: "Reading the decider’s state is closed on this hub (MH_SECOURS_CASTER_ETAT setting).", casterAbsent: "The decider has not written anything yet.",
      age: function (s) { return "state written " + s + " s ago"; }, etat: "State", mode: "Mode", decision: "Last decision", voix: "Votes (failure · standby · return / quorum)", dns: "DNS name", dnsLu: "Address read", alerte: "Alert",
      etats: { surveillance: "watching", basculee: "failed over", suspendu: "suspended" }, modes: { observation: "observation only", automatique: "automatic" },
      decisions: { rien: "nothing", panne_minoritaire: "failure seen by a minority", quorum_injoignable: "quorum unreachable", secours_en_echec: "standby failing", basculer: "fail over" },
      obs: ["Observer", "Joined", "Primary", "Standby", "Rounds", "Succeeded"], oui: "yes", non: "no"
    }
  };
  // Une décimale, à la française ou à l'anglaise, selon la langue des textes.
  function unFr(v) { return String(Math.round(v * 10) / 10).replace(".", ","); }
  function unEn(v) { return String(Math.round(v * 10) / 10); }
  var vue = 0, saisies = {}, focusIso = -1;  // étape regardée (1 à 6) ; réponses tapées, pas encore enregistrées
  function admin(d) { return d.me && d.me.role === "admin"; }
  function valeur(d, k) { return Object.prototype.hasOwnProperty.call(saisies, k) ? saisies[k] : (d.a.answers || {})[k]; }

  function radio(nom, v, choisi, titre, texte, badge) {
    var on = v === choisi;
    return '<label style="display:flex;gap:12px;padding:12px 14px;border-radius:12px;cursor:pointer;border:1px solid ' + (on ? "var(--ink2);background:var(--p2)" : "var(--line);background:transparent") +
      '"><input type="radio" name="' + nom + '"' + (on ? " checked" : "") + ' style="position:absolute;opacity:0;width:1px;height:1px"><span aria-hidden="true" style="width:20px;height:20px;border-radius:50%;flex:none;border:2px solid ' +
      (on ? "var(--ink)" : "var(--line)") + ';display:flex;align-items:center;justify-content:center;margin-top:1px">' + (on ? '<span style="width:10px;height:10px;border-radius:50%;background:var(--ink)"></span>' : "") +
      '</span><span style="flex:1;min-width:0;display:flex;flex-direction:column;gap:3px"><span style="display:flex;align-items:center;gap:8px;flex-wrap:wrap;font-size:14.5px;font-weight:600;color:var(--ink)">' + titre +
      (badge ? '<span style="display:inline-flex;align-items:center;gap:5px;padding:2px 9px 2px 6px;border-radius:999px;font-size:11.5px;font-weight:600;color:var(--okt);border:1px solid color-mix(in srgb,var(--ok) 40%,transparent);background:color-mix(in srgb,var(--ok) 10%,transparent)">' +
        S.ico("ok", 12, "var(--ok)", 2.4) + badge + "</span>" : "") + '</span><span style="font-size:13px;line-height:1.5;color:var(--ink2)">' + texte + "</span></span></label>";
  }
  function groupe(nom, aria, valeurs, choisi, libelles, badge) {
    return '<div role="radiogroup" aria-label="' + aria + '" style="display:flex;flex-direction:column;gap:10px">' + valeurs.map(function (v, i) {
      return radio(nom, v, choisi, libelles[v][0], libelles[v][1], i === 0 && badge);
    }).join("") + "</div>";
  }
  function cadre(titre, corps) {
    return '<div style="margin-top:18px;padding:14px 16px;border-radius:12px;border:1px dashed var(--line);display:flex;flex-direction:column;gap:12px"><span style="font-size:13.5px;font-weight:600">' + titre + "</span>" + corps + "</div>";
  }
  function note(t) { return '<span style="font-size:13px;color:var(--mut)">' + t + "</span>"; }

  function question(d, lg, x) {
    var esc = Vigie.esc, a = d.a, n = vue, ad = admin(d), c = "";
    if (n === 1) {
      c = '<div class="fg fg2" style="margin-bottom:14px">' + S.champ("sc-hote", x.hote, valeur(d, "standby_host") || "", { aide: x.hoteAide }) + "</div>" +
        groupe("lieu", x.lieuL, LIEUX, valeur(d, "location"), x.lieux, null);
    } else if (n === 2) {
      c = S.suggestion(a.copy.state === "recent" && a.copy.peer_healthy ? "ok" : "warn", esc(x.copie(a.copy)), esc(x.copieLong(a.copy)));
    } else if (n === 3) {
      var iso = valeur(d, "isolation") || "boitier";  // sans réponse : le choix recommandé, à enregistrer
      c = groupe("iso", x.isoL, ISOS, iso, x.isos, x.recommande);
      if (iso === "boitier") {
        var prises = [];
        for (var i = 1; i <= 16; i++) { prises.push([i, esc(x.prise(i))]); }
        c += cadre(x.boitier, '<div class="fg fg2">' + S.champ("f777215", x.boitierAdr, valeur(d, "device_host") || "") +
          S.champ("f169989", x.sortie, valeur(d, "device_outlet") || 1, { choix: prises }) + '</div><div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">' + note(x.pasDeTest) + "</div>");
      }
    } else if (n === 4) {
      c = '<div class="fg fg2">' + S.champ("sc-echec", x.echec, valeur(d, "failure_seconds") || a.failure_seconds_default, { aide: x.echecAide(a.failure_seconds_min, a.failure_seconds_max) }) + "</div>";
    } else if (n === 5) {
      var tt = a.tests || {}, pr = tt.last_promote;
      c = S.suggestion(pr && pr.result === "ok" ? "ok" : pr ? "err" : "info", x.essaiQ, esc(x.essais(tt)));
    } else {
      c = S.cle(x.machineL, esc(valeur(d, "standby_host") || "—")) + S.cle(x.lieu, esc(x.lieuCourt[valeur(d, "location")] || "—")) +
        S.cle(x.isoL, esc(x.isoCourt[valeur(d, "isolation")] || "—")) +
        (valeur(d, "isolation") === "boitier" ? S.cle(x.boitierAdr, esc(valeur(d, "device_host") || "—")) + S.cle(x.sortie, esc(String(valeur(d, "device_outlet") || "—"))) : "") +
        S.cle(x.copieL, esc(x.copie(a.copy))) + S.cle(x.essai, esc(x.essais(a.tests))) + S.cle(x.echec, esc(String(valeur(d, "failure_seconds") || "—"))) +
        '<details class="proposition-secours"><summary>' + x.proposition + '</summary><pre style="margin:0;padding:12px 14px;border-radius:12px;background:var(--p2);font:12.5px ' + S.MONO + ';white-space:pre-wrap;overflow:auto">' +
        esc(JSON.stringify(a.controller_proposal, null, 2)) + "</pre></details>" + '<p style="margin:12px 0 0;font-size:13.5px;color:var(--ink2)">' + (a.reviewed_at ? esc(x.relue(S.dateHeure(a.reviewed_at, lg))) : x.pasRelue) + "</p>";
    }
    var b = '<div style="display:flex;justify-content:space-between;gap:10px;flex-wrap:wrap;margin-top:22px">' + (n > 1 ? S.bouton(x.precedente, { act: "precedente" }) : "<span></span>");
    if (n < 6) { b += S.bouton(x.suivante, { plein: true, icone: "fleche", act: "suivante" }); }
    else if (ad) { b += a.reviewed_at ? S.bouton(x.rerelire, { act: "relire", donnee: false }) : S.bouton(x.relire, { plein: true, icone: "ok", act: "relire", donnee: true }); }
    b += "</div>";
    return '<section class="p c8"><span style="font:600 12px ' + S.MONO + ';color:var(--mut);letter-spacing:.08em">' + x.question(n, 6) + '</span><h2 style="margin:8px 0 10px;font-family:' + S.DISP +
      ';font-size:26px;font-weight:600;letter-spacing:-.01em;line-height:1.2">' + x.q[n - 1][0] + '</h2><p style="margin:0 0 18px;font-size:14.5px;line-height:1.6;color:var(--ink2);max-width:64ch">' + x.q[n - 1][1] + "</p>" +
      c + b + S.annonce("secours") + "</section>";
  }

  function etapes(d, lg, x) {
    var esc = Vigie.esc, a = d.a, ans = a.answers || {};
    var sous = {
      standby: ans.standby_host || "", copy: x.copie(a.copy), isolation: ans.isolation ? x.isoCourt[ans.isolation] : x.aChoisir,
      rule: typeof ans.failure_seconds === "number" ? x.regle(ans.failure_seconds) : "", test: x.essais(a.tests, true), review: a.reviewed_at ? S.dateHeure(a.reviewed_at, lg) : ""
    };
    var faits = (a.steps || []).filter(function (e) { return e.state === "done"; }).length;
    var li = (a.steps || []).map(function (e) {
      var st = e.state, ok = st === "done", cur = st === "current";
      var rond = ok ? "border:1.5px solid var(--ok);background:color-mix(in srgb,var(--ok) 14%,transparent);color:var(--okt)"
        : cur ? "border:1.5px solid var(--warn);background:color-mix(in srgb,var(--warn) 14%,transparent);color:var(--warnt)" : "border:1.5px solid var(--mut);background:transparent;color:var(--mut)";
      return "<li" + (e.n === vue ? ' aria-current="step"' : "") + ' style="display:flex;gap:12px;align-items:flex-start;padding:10px 0"><span style="position:absolute;left:-9999px">' + x.etatsSr[st] +
        '</span><span style="width:30px;height:30px;border-radius:50%;flex:none;display:flex;align-items:center;justify-content:center;' + rond + '">' +
        (ok ? S.ico("ok", 15, "var(--ok)", 2.3) : '<span style="font:600 12.5px ' + S.MONO + '">' + e.n + "</span>") + '</span><span style="display:flex;flex-direction:column;gap:2px;min-width:0"><span style="font-size:14.5px;font-weight:' +
        (e.n === vue ? 600 : 500) + ";color:" + (ok || cur || e.n === vue ? "var(--ink)" : "var(--ink2)") + '">' + esc(lg === "en" ? e.label_en : e.label) + '</span><span style="font-size:12.5px;color:var(--mut)">' + esc(sous[e.key] || "") + "</span></span></li>";
    }).join("");
    return '<section class="p">' + S.tete("puce", x.etapes, x.surT(a.current_step || faits, 6)) + '<ol aria-label="' + x.etapes + '" style="list-style:none;margin:0;padding:0;position:relative">' + li + "</ol></section>";
  }

  function panne(d, lg, x) {
    var a = d.a;
    var chk = function (n, t, txt) { return S.suggestion(n, t, txt); };
    return '<section class="p">' + S.tete("horloge", x.panne, x.quandPret) +
      chk("ok", x.detection, x.detectionTxt(S.nb(a.observation_max_seconds, lg, 1), S.nb(a.failure_seconds, lg))) + chk("ok", x.isoBascule, x.isoBasculeTxt) +
      chk("warn", x.retour, x.retourTxt) + chk("err", x.aujourdhui, Vigie.esc(lg === "en" ? a.automatic_note_en : a.automatic_note)) + "</section>";
  }

  function deja(d, lg, x) {
    var esc = Vigie.esc, a = d.a, ans = a.answers || {};
    var c = S.cle(x.machineL, esc(ans.standby_host || "—")) + S.cle(x.lieu, esc(x.lieuCourt[ans.location] || "—")) +
      S.cle(x.copieL, esc(x.copie(a.copy)), a.copy.state === "recent" && a.copy.peer_healthy ? "var(--okt)" : "var(--warnt)") + S.cle(x.essai, esc(x.essais(a.tests)), a.tests && a.tests.last_promote ? (a.tests.last_promote.result === "ok" ? null : "var(--errt)") : "var(--mut)");
    if (a.reviewed_at) { c += S.cle(x.relecture, esc(S.dateHeure(a.reviewed_at, lg))); }
    return '<section class="p">' + S.tete("ok", x.deja) + c + "</section>";
  }

  function caster(d, lg, x) {
    var esc = Vigie.esc, k = d.caster;
    if (!k) { return ""; }
    var c;
    if (k.erreur) { c = S.message(k.statut === 403 ? "warn" : "err", esc(k.statut === 403 ? x.casterFerme : k.erreur)); }
    else if (!k.present) { c = S.message("warn", x.casterAbsent); }
    else {
      var e = k.state, oui = function (b) { return b ? x.oui : x.non; };
      c = S.cle(x.etat, esc(x.etats[e.etat] || e.etat), e.etat === "surveillance" ? "var(--okt)" : "var(--warnt)") + S.cle(x.mode, esc(x.modes[e.mode] || e.mode)) +
        S.cle(x.decision, esc(x.decisions[e.decision] || e.decision)) + S.cle(x.voix, S.nb(e.voix_panne, lg) + " · " + S.nb(e.voix_secours, lg) + " · " + S.nb(e.voix_retour, lg) + " / " + S.nb(e.quorum, lg)) +
        (e.dns_nom ? S.cle(x.dns, esc(e.dns_nom) + (e.dns_actif ? "" : " (" + x.non + ")")) : "") + (e.dns_lu ? S.cle(x.dnsLu, esc(e.dns_lu)) : "") +
        (e.alerte ? S.cle(x.alerte, esc(e.alerte), "var(--warnt)") : "");
      if ((e.observateurs || []).length) {
        c += '<div class="tbl" style="margin-top:12px"><table style="min-width:560px"><thead><tr>' + x.obs.map(function (h) { return "<th>" + h + "</th>"; }).join("") + "</tr></thead><tbody>" +
          e.observateurs.map(function (o) {
            return '<tr><td class="m">' + esc(o.nom) + "</td><td>" + oui(o.joint) + "</td><td>" + oui(o.principal_ok) + "</td><td>" + esc(o.secours) + '</td><td class="m">' + S.nb(o.tour, lg) + '</td><td class="m">' + S.nb(o.reussies, lg) + "</td></tr>";
          }).join("") + "</tbody></table></div>";
      }
    }
    return S.panneau("c12", "relancer", x.caster, k.present && typeof k.age_s === "number" ? esc(x.age(S.nb(k.age_s, lg))) : "", c);
  }

  function tableau(entetes, lignes, min) {
    return '<div class="tbl"><table style="min-width:' + min + 'px"><thead><tr>' + entetes.map(function (h) { return "<th>" + h + "</th>"; }).join("") +
      "</tr></thead><tbody>" + lignes.join("") + "</tbody></table></div>";
  }
  function redondance(d, lg, x) {
    var r0 = d.redondance;
    if (!r0) { return ""; }
    var esc = Vigie.esc, r = r0.state === "recent" ? r0.report : null;
    var c = S.cle(x.etat, x.redEtats[r0.state] || x.redEtats.unavailable);
    if (r) {
      var n = function (v, k) { return typeof v === "number" ? S.nb(v, lg, k || 0) : "—"; };
      c += S.cle(x.site, esc(r.node)) + S.cle(x.roleHub, x.roles[r.hub && r.hub.authority_revoked ? "blocked" : r.hub && r.hub.role] || x.roles.blocked) +
        S.cle(x.genHub, n(r.hub && r.hub.generation)) + S.cle(x.retardRep, n(r.hub && r.hub.replication_lag_seconds, 1) + " s") +
        S.cle(x.etatCalcul, x.phases[r.ginan && r.ginan.phase] || x.phases.blocked) + S.cle(x.calculateur, esc((r.ginan && r.ginan.worker) || "—")) + S.cle(x.genCalcul, n(r.ginan && r.ginan.generation));
    }
    return '<section class="p c6">' + S.tete("relancer", x.redondance) + '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.lectureSeule + "</p>" + c +
      (admin(d) ? S.rangee(S.bouton(x.controleLocal, { act: "bascule-locale" })) : "") + S.annonce("redondance") + "</section>";
  }
  function fenetres(d, lg, x) {
    var f = d.fenetres;
    if (!f) { return ""; }
    var esc = Vigie.esc;
    if (f.erreur) {
      return '<section class="p c12" id="fenetres">' + S.tete("horloge", x.fenetres) + S.message(f.statut === 403 ? "mut" : "err", esc(f.statut === 403 ? x.fenetresFermees : f.erreur)) + "</section>";
    }
    var c = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.fenetresAide + "</p>";
    if (admin(d)) {
      c += '<div class="fg">' + S.champ("mw-debut", x.debut, S.brouillon("mw-debut", ""), { aide: x.debutAide, attrs: ' type="datetime-local" step="60"', etat: S.modifie("mw-debut", "") }) +
        S.champ("mw-duree", x.duree, S.brouillon("mw-duree", 30), { choix: x.durees, valeurs: true }) +
        S.champ("mw-portee", x.portee, S.brouillon("mw-portee", "deux"), { choix: x.portees, valeurs: true }) +
        S.champ("mw-type", x.type, S.brouillon("mw-type", "routeur_unifi"), { choix: x.types, valeurs: true }) +
        S.champ("mw-motif", x.motif, S.brouillon("mw-motif", ""), { attrs: ' maxlength="200"', etat: S.modifie("mw-motif", "") }) + "</div>" +
        S.rangee(S.bouton(x.declarer, { plein: true, icone: "plus", act: "fenetre" }));
    }
    var lab = function (l, v) { var t = l.filter(function (e) { return String(e[0]) === String(v); })[0]; return esc(t ? t[1].replace(/ \(.*$/, "") : v); };
    var rows = f.windows || [];
    c += rows.length ? '<div style="margin-top:14px">' + tableau([x.debut, x.fin, x.type, x.portee, x.etat, x.motif.replace(/ \(.*$/, ""), x.par, ""], rows.map(function (w) {
      var vivante = w.state === "a_venir" || w.state === "en_cours";
      return '<tr><td class="m">' + S.dateHeure(w.start, lg) + '</td><td class="m">' + S.dateHeure(w.end, lg) + "</td><td>" + lab(x.types, w.kind) + "</td><td>" + lab(x.portees, w.scope) + "</td><td>" +
        S.etat(w.state === "en_cours" ? "warn" : vivante ? "ok" : "mut", x.etatsF[w.state] || esc(w.state)) + '</td><td style="white-space:normal">' + esc(w.reason || "") + "</td><td>" + esc(w.by || "") + "</td><td>" +
        (admin(d) && vivante ? S.bouton(w.state === "a_venir" ? x.annulerFenetre : x.terminer, { act: "fenetre-annuler", donnee: w.id }) : "") + "</td></tr>";
    }), 760) + "</div>" : S.message("ok", x.aucuneFenetre);
    return '<section class="p c12" id="fenetres">' + S.tete("horloge", x.fenetres, String(rows.length)) + c + S.annonce("fenetre") + "</section>";
  }
  function bascule(d, lg, x) {
    var b = d.bascule;
    if (!b) { return ""; }
    var esc = Vigie.esc;
    if (b.erreur) { return '<section class="p c12" id="bascule">' + S.tete("reglages", x.bascule) + S.message(b.statut === 403 ? "mut" : "err", esc(b.statut === 403 ? x.basculeFerme : b.erreur)) + "</section>"; }
    var r = b.settings || {}, def = b.defaults || {}, ad = admin(d), dis = ad ? "" : " disabled";
    var c = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + x.basculeAide + "</p>" + (b.dir_writable ? "" : S.message("warn", x.nonInscriptible));
    var v0 = r.actif ? "oui" : "non";
    c += '<div class="fg">' + S.champ("bc-actif", x.outil, S.brouillon("bc-actif", v0), { choix: x.actifs, valeurs: true, attrs: dis, etat: S.modifie("bc-actif", v0) });
    x.nombres.forEach(function (n) {
      var v = r[n[0]] !== undefined ? r[n[0]] : n[4];
      c += S.champ("bc-" + n[0], n[1], S.brouillon("bc-" + n[0], v), { aide: esc(x.recommande(def[n[0]] !== undefined ? def[n[0]] : n[4])), attrs: ' type="number" inputmode="numeric" step="1" min="' + n[2] + '" max="' + n[3] + '"' + dis, etat: S.modifie("bc-" + n[0], v) });
    });
    var tp = (r.tables_prevues || []).join(", ");
    c += S.champ("bc-tables", x.tablesPrevues, S.brouillon("bc-tables", tp), { aide: esc(x.recommande("_sqlx_migrations")), attrs: ' maxlength="2100"' + dis, etat: S.modifie("bc-tables", tp) }) + "</div>";
    if (ad) { c += S.rangee(S.bouton(x.enregistrer, { plein: true, icone: "ok", act: "bascule" }) + S.bouton(x.remettre, { act: "bascule-reco" })); }
    var rel = b.releves || [];
    c += '<h3 style="margin:18px 0 8px;font-size:15px">' + x.releves + "</h3>" + (rel.length ? tableau([x.releve1, x.prisLe, x.etat], rel.map(function (e) {
      return '<tr><td class="m">' + esc(e.name) + '</td><td class="m">' + S.dateHeure(e.created, lg) + "</td><td>" + S.etat(e.expired ? "warn" : "ok", e.expired ? x.perimeB : x.garde) + "</td></tr>";
    }), 420) : S.message("ok", x.aucunReleveB));
    return '<section class="p c12" id="bascule">' + S.tete("reglages", x.bascule, r.actif ? x.actifs[1][1].split(":")[0] : x.actifs[0][1].replace(/ \(.*$/, "")) + c +
      S.annonce("bascule") + "</section>";
  }
  function brancherEtat(main, d, outils) {
    var lg = outils.langue(), x = TextesHote[lg], api = outils.api;
    S.suivre(main, outils);
    var apres = function (cle, sorte, texte) { S.annoncer(cle, sorte, texte); return outils.rafraichir(); };
    var echec = function (cle) { return function (e) { S.annoncer(cle, "err", e && e.message ? e.message : String(e)); outils.rendre(); }; };
    var actions = {}, sur = function (nom, f) { actions[nom] = f; };
    sur("bascule-locale", function (b) {
      b.disabled = true;
      api("/api/v1/host/redundancy/control").then(function (r) {
        b.disabled = false;
        if (!r || !r.available || !r.status) { S.annoncer("redondance", "warn", x.controleIndispo); outils.rendre(); return; }
        var s = r.status, cmd = function (c) {
          return function () {
            var corps = { request_id: crypto.randomUUID(), command: c, expected_generation: s.generation };
            return api("/api/v1/host/redundancy/control", { methode: "POST", corps: corps }).then(function (q) {
              apres("redondance", q && q.outcome === "acknowledged" ? "ok" : "warn", q && q.outcome === "acknowledged" ? x.reponseOk : x.reponseIncertaine);
            }, function () { apres("redondance", "warn", x.reponseIncertaine); });
          };
        };
        S.dialogue(x.controleLocal.replace("…", ""), "<p>" + Vigie.esc((x.roles[s.role] || s.role) + " · " + x.genHub + " " + s.generation) + "</p><p>" + x.controleTxt + "</p><p>" + x.confirmerCmd + "</p>",
          [[x.fermer, null, null], [x.reintegrer, null, cmd("rejoin")], [x.promouvoir, { danger: true }, cmd("promote")]], b);
      }, function (e) {
        b.disabled = false;
        S.annoncer("redondance", "err", e && e.message ? e.message : x.controleMuet);
        outils.rendre();
      });
    });
    sur("fenetre", function (b) {
      var v = function (id) { return main.querySelector("#" + id).value; };
      var corps = { duration_min: Number(v("mw-duree")) || 30, scope: v("mw-portee"), kind: v("mw-type") };
      if (v("mw-debut")) { corps.start = new Date(v("mw-debut")).toISOString().replace(/\.\d{3}Z$/, "Z"); }
      if (v("mw-motif").trim()) { corps.reason = v("mw-motif").trim(); }
      b.disabled = true;
      api("/api/v1/maintenance/windows", { methode: "POST", corps: corps }).then(function () {
        S.oublier(["mw-debut", "mw-duree", "mw-portee", "mw-type", "mw-motif"]); apres("fenetre", "ok", x.fenetreDeclaree);
      }, echec("fenetre"));
    });
    sur("fenetre-annuler", function (b, id) {
      var en = lg==="en", fin = b.textContent.trim()===x.terminer;
      S.confirmer(fin ? (en?"End this window now?":"Terminer cette fenêtre maintenant ?") :
        (en?"Cancel this window?":"Annuler cette fenêtre ?"),
        fin ? (en?"From now on, an incident will be treated like any other.":"À partir de maintenant, un incident sera traité comme les autres.") :
        (en?"The hub will no longer take it into account. An incident at these times will be treated like any other.":
          "Le hub n’en tiendra plus compte. Un incident à ces heures sera traité comme les autres."),
        fin?x.terminer:(en?"Cancel the window":"Annuler la fenêtre"),{plein:true},function(){
          return api("/api/v1/maintenance/windows/" + encodeURIComponent(id) + "/cancel", { methode:"POST" })
            .then(function(){apres("fenetre","ok",x.fenetreAnnulee);},echec("fenetre"));
        },b);
    });
    sur("bascule-reco", function () {
      x.nombres.forEach(function (n) { var el = main.querySelector("#bc-" + n[0]); el.value = n[4]; el.dispatchEvent(new Event("input")); });
      var t = main.querySelector("#bc-tables"); t.value = "_sqlx_migrations"; t.dispatchEvent(new Event("input"));
      var a = main.querySelector("#bc-actif"); a.value = "non"; a.dispatchEvent(new Event("change"));
    });
    sur("bascule", function (b) {
      var v = function (id) { return main.querySelector("#" + id).value; };
      var corps = { actif: v("bc-actif") === "oui", tables_prevues: v("bc-tables").split(",").map(function (s) { return s.trim(); }).filter(Boolean) };
      for (var i = 0; i < x.nombres.length; i++) {
        var n = x.nombres[i], s = v("bc-" + n[0]), k = Number(s);
        if (!/^\d+$/.test(s) || k < n[2] || k > n[3]) { S.annoncer("bascule", "err", x.entier(n[1], n[2], n[3])); outils.rendre(); return; }
        corps[n[0]] = k;
      }
      b.disabled = true;
      api("/api/v1/bascule/controle", { methode: "PUT", corps: corps }).then(function () {
        S.oublier(["bc-actif", "bc-tables"].concat(x.nombres.map(function (n) { return "bc-" + n[0]; }))); apres("bascule", "ok", x.basculeOk);
      }, echec("bascule"));
    });
    sur("reessayer", function () { outils.rafraichir(); });
    S.relier(main, actions);
  }

  function etatActif() { return /^#(etat|bascule|fenetres)$/.test(location.hash); }
  function navigation(lg, etat) {
    function lien(h, t, actif) {
      return '<a href="#'+h+'"'+(actif?' aria-current="page"':'')+'>'+t+'</a>';
    }
    return '<nav class="r2" aria-label="'+(lg==="en"?"Standby views":"Vues de Secours")+'">'+lien("assistant","Assistant",!etat)+
      lien("etat",lg==="en"?"State and controls":"État et contrôles",etat)+'</nav>';
  }
  window.addEventListener("hashchange",function(){ Vigie.rafraichir(); });
  function contenu(lg, d) {
    var x = T[lg];
    S.debut();
    if (d.etat) {
      var t = TextesHote[lg];
      return S.enTete(x.titre,x.desc)+navigation(lg,true)+'<div class="g" id="etat">'+redondance(d,lg,t)+
        bascule(d,lg,t)+fenetres(d,lg,t)+'</div>';
    }
    if (!vue) { vue = d.a.current_step || 6; }
    var copie = d.a.copy, actif = d.a.automatic_failover;
    var aJour = copie.state === "recent" && copie.peer_healthy && typeof copie.lag_seconds === "number";
    var detail = copie.state === "recent" && !aJour ? x.copieLong(copie) : x.copie(copie);
    var message = actif ? x.active + (aJour ? "" : " " + x.copieL + " · " + detail) : x.coupee + " · " + detail;
    var bilan = S.bilanPage(message, actif && aJour ? "ok" : "warn");
    return S.enTete(x.titre, x.desc) + bilan + navigation(lg,false) + '<div class="g">' + question(d, lg, x) + '<div class="c4" style="display:flex;flex-direction:column;gap:20px;min-width:0">' +
      deja(d, lg, x) + etapes(d, lg, x) + panne(d, lg, x) + "</div></div>" +
      // Bascule du caster (ajout) : partie ajoutée (<!-- vigie:ajouts -->, protocole de comparaison v2).
      S.ajouts(caster(d, lg, x));
  }

  function charger(api) {
    if (etatActif()) {
      return Promise.all([api("/api/v1/me"), S.lire(api,"/api/v1/host/redundancy"),
        S.lireEtat(api,"/api/v1/maintenance/windows"), S.lireEtat(api,"/api/v1/bascule/controle")])
        .then(function(r){return {etat:true,me:r[0],redondance:r[1],fenetres:r[2],bascule:r[3]};});
    }
    return Promise.all([api("/api/v1/me"), api("/api/v1/bascule/assistant"), S.lireEtat(api, "/api/v1/bascule/caster")]).then(function (r) { return { me: r[0], a: r[1], caster: r[2] }; });
  }

  function brancher(main, d, outils) {
    if (d.etat) { brancherEtat(main,d,outils);return; }
    var lg = outils.langue(), x = T[lg], api = outils.api;
    S.suivre(main, outils);
    var ad = admin(d);
    // Champs et choix : gardés tant qu'ils ne sont pas enregistrés ; les choix se redessinent sur place.
    var champ = function (id, cle, entier) {
      var el = main.querySelector("#" + id);
      if (!el) { return; }
      if (!ad) { el.disabled = true; return; }
      el.addEventListener(el.tagName === "SELECT" ? "change" : "input", function () { saisies[cle] = entier ? Number(el.value.replace(/\D.*$/, "")) || el.value : el.value.trim(); });
    };
    champ("sc-hote", "standby_host");
    champ("f777215", "device_host");
    champ("sc-echec", "failure_seconds", true);
    var prise = main.querySelector("#f169989");
    if (prise) {
      if (!ad) { prise.disabled = true; } else { prise.addEventListener("change", function () { saisies.device_outlet = prise.selectedIndex + 1; }); }
    }
    var choix = function (nom, valeurs, cle, redessiner) {
      main.querySelectorAll('input[name="' + nom + '"]').forEach(function (r, i) {
        if (!ad) { r.disabled = true; return; }
        r.addEventListener("change", function () {
          saisies[cle] = valeurs[i];
          if (redessiner) { focusIso = i; outils.rendre(); return; }
          main.querySelectorAll('input[name="' + nom + '"]').forEach(function (q) {
            var lab = q.closest("label"), on = q.checked, rond = q.nextElementSibling;
            lab.style.borderColor = on ? "var(--ink2)" : "var(--line)";
            lab.style.background = on ? "var(--p2)" : "transparent";
            rond.style.borderColor = on ? "var(--ink)" : "var(--line)";
            rond.innerHTML = on ? '<span style="width:10px;height:10px;border-radius:50%;background:var(--ink)"></span>' : "";
          });
        });
      });
    };
    choix("lieu", LIEUX, "location", false);
    // Le choix du boîtier fait paraître ses réglages : la page est réécrite, le focus revient au choix.
    choix("iso", ISOS, "isolation", true);
    if (focusIso >= 0) {
      var r = main.querySelectorAll('input[name="iso"]')[focusIso];
      focusIso = -1;
      if (r) { r.focus(); }
    }
    var envoyer = function (corps, apres) {
      return api("/api/v1/bascule/assistant", { methode: "PUT", corps: corps }).then(function () {
        Object.keys(corps).forEach(function (k) { delete saisies[k]; });
        apres();
        S.annoncer("secours", "ok", x.enregistre);
        return outils.rafraichir();
      }, function (e) { S.annoncer("secours", "err", e.message); outils.rendre(); });
    };
    var aEnvoyer = function () {
      var c = {};
      Object.keys(saisies).forEach(function (k) {
        var avant = (d.a.answers || {})[k];
        if (saisies[k] !== avant) { c[k] = saisies[k] === "" ? null : saisies[k]; }
      });
      if (c.isolation && c.isolation !== "boitier") { delete c.device_host; delete c.device_outlet; }
      if (c.isolation === "boitier" && !c.device_outlet && !(d.a.answers || {}).device_outlet) { c.device_outlet = 1; }
      return c;
    };
    S.relier(main, {
      precedente: function () { vue = Math.max(1, vue - 1); outils.rendre(); },
      suivante: function (b) {
        if (ad && vue === 3 && !saisies.isolation && !(d.a.answers || {}).isolation) { saisies.isolation = "boitier"; }
        var c = ad ? aEnvoyer() : {};
        if (!Object.keys(c).length) { vue = Math.min(6, vue + 1); outils.rendre(); return; }
        b.disabled = true;
        envoyer(c, function () { vue = Math.min(6, vue + 1); });
      },
      relire: function (b, oui) { b.disabled = true; envoyer({ reviewed: oui }, function () { /* même étape */ }); }
    });
  }

  Vigie.page({ onglet: "serveur.html", sous: "secours.html", titre: { fr: "Secours", en: "Standby" }, charger: charger, intervalle: 60000,
    contenu: contenu, brancher: brancher });
})();
