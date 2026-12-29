// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : dire la cause d'une panne, avec les mêmes mots partout (page « À faire », bases muettes de
// l'Accueil, fiche d'une base). La cause, ses preuves et ce qui manque sont trouvées par le hub (src/interne_causes.c,
// docs/hub-c/ia-interne.md) et arrivent en codes et en nombres ; ici, seulement les phrases, en français et en anglais.
// Aucun calcul : un code inconnu n'est pas dit.
(function () {
  "use strict";
  var INS = "\u00a0"; // une durée ne se coupe pas en fin de ligne
  function rang(lg) { return lg === "en" ? 1 : 0; }
  // « 45 s », « 12 min », « 3 h 05 » (en anglais « 3 h 5 min »), « 26 h », « 4 jours ».
  function duree(s, lg) {
    s = Math.max(0, Math.floor(Number(s) || 0));
    if (s < 60) { return s + INS + "s"; }
    if (s < 3600) { return Math.floor(s / 60) + INS + "min"; }
    if (s < 172800) {
      var m = Math.floor(s % 3600 / 60);
      return Math.floor(s / 3600) + INS + "h" + (!m ? "" : lg === "en" ? INS + m + INS + "min" : INS + String(m).padStart(2, "0"));
    }
    return Math.floor(s / 86400) + (lg === "en" ? " days" : " jours");
  }
  function virgule(x, lg, d) { return x.toLocaleString(lg === "en" ? "en-GB" : "fr-FR", { maximumFractionDigits: d }); }
  function ms(x, lg) { return x < 1000 ? x + INS + "ms" : virgule(x / 1000, lg, 1) + INS + "s"; }
  function cm(x, lg) { return virgule(Math.abs(x) / 10, lg, 1) + INS + "cm"; }
  function pc(x, lg) { return virgule(x / 10, lg, 1) + (lg === "en" ? "%" : INS + "%"); }

  // Ce qu'on trouverait en allant voir : [français, anglais]. Suit « Cause (très probable) : ».
  var CAUSES = {
    hub_redemarre: ["le hub vient de redémarrer, il n’a pas fini de retrouver les bases.", "the hub has just restarted, it is still finding its bases."],
    caster_non_joint: ["le hub ne joint plus le caster : il est arrêté, ou le réseau entre les deux est coupé.", "the hub can no longer reach the caster: it is stopped, or the network between them is down."],
    service_hub: ["la machine du hub ou un de ses services, pas les bases.", "the hub machine or one of its services, not the bases."],
    panne_groupe: ["une même panne extérieure a coupé ces bases ensemble : électricité ou fournisseur d’accès.", "one outside failure cut these bases off together: power or internet provider."],
    station_coupee: ["la Station n’a plus de courant, plus d’internet, ou son logiciel est arrêté.", "the Station has no power, no internet, or its software is stopped."],
    sortie_ntrip: ["la Station marche, mais sa sortie NTRIP n’envoie rien à ce hub : sortie arrêtée, mauvais port ou mauvais identifiants.",
      "the Station works, but its NTRIP output sends nothing to this hub: output stopped, wrong port or wrong credentials."],
    recepteur_cable: ["le récepteur, ou son câble vers la Station.", "the receiver, or its cable to the Station."],
    liaison_instable: ["la liaison internet de la Station marche mal.", "the Station’s internet link works badly."],
    antenne_signal: ["l’antenne, son câble, ou ce qui la gêne : masque, brouillage.", "the antenna, its cable, or what hinders it: an obstacle, jamming."],
    position: ["antenne déplacée, ou position enregistrée fausse.", "antenna moved, or wrong recorded position."],
    horloge: ["l’horloge du Hub est fausse ; les bases ne sont pas en cause.", "the Hub clock is wrong; the bases are not at fault."],
    corrections_calculees: ["un calcul du hub ou une de ses sources (SSR, PPP, Ginan), pas les bases.", "a hub computation or one of its sources (SSR, PPP, Ginan), not the bases."]
  };
  // Le premier geste sur place ou dans le hub ; « {base} » : le point de montage.
  var GESTES = {
    hub_redemarre: ["attendez dix minutes, puis regardez de nouveau.", "wait ten minutes, then look again."],
    caster_non_joint: ["regardez sur la page Serveur si le service « caster » tourne.", "check on the Server page whether the “caster” service is running."],
    service_hub: ["ouvrez la page Serveur : elle dit quoi faire pour chaque service arrêté.", "open the Server page: it says what to do for each stopped service."],
    panne_groupe: ["regardez sur la page Bases si d’autres bases émettent encore. Si aucune n’émet, suivez la fiche : caster ou réseau du serveur. Sinon, appelez le propriétaire d’une de ces Stations.",
      "check on the Bases page whether other bases still broadcast. If none does, follow the sheet: caster or server network. Otherwise, call the owner of one of these Stations."],
    station_coupee: ["demandez sur place si la Station est sous tension et si internet marche.", "ask on site whether the Station has power and whether the internet works."],
    sortie_ntrip: ["dans la Station, ajoutez ou réactivez la sortie NTRIP vers ce hub, avec le point de montage {base}.", "on the Station, add or re-enable the NTRIP output to this hub, with mountpoint {base}."],
    recepteur_cable: ["faites vérifier le câble USB ou série du récepteur, puis sa prise de courant.", "have the receiver’s USB or serial cable checked, then its power."],
    liaison_instable: ["faites vérifier la connexion internet de la Station (Wi-Fi, 4G ou câble réseau).", "have the Station’s internet connection checked (Wi-Fi, 4G or network cable)."],
    antenne_signal: ["faites vérifier l’antenne, son câble, et ce qui a pu être posé autour.", "have the antenna, its cable and anything placed around it checked."],
    position: ["demandez si l’antenne a été touchée ou déplacée, avant de changer la position de référence.", "ask whether the antenna was touched or moved, before changing the reference position."],
    horloge: ["remettez la machine du hub à l’heure (page Serveur) avant de toucher aux Stations.", "set the hub machine’s clock right (Server page) before touching the Stations."],
    corrections_calculees: ["regardez l’état de ce calcul sur les pages SSR et Ginan, avant de toucher aux bases.", "look at the state of this computation on the SSR and Ginan pages, before touching the bases."]
  };
  // Pas une panne de la Station : le premier geste n'est pas chez elle.
  var GESTES_FAITS = {
    relayee: ["regardez si cette base émet sur l’autre caster, ou demandez à la personne qui le gère.", "check whether this base is broadcasting on the other caster, or ask the person who runs it."],
    quarantaine: ["cherchez pourquoi elle est en quarantaine (Bases → Modération) avant de toucher à la Station.", "find out why it is in quarantine (Bases → Moderation) before touching the Station."],
    archivee: ["si elle doit servir de nouveau, réactivez-la depuis sa fiche.", "if it is needed again, reactivate it from its page."]
  };
  // Les codes de FAITS (plus bas) sont le titre de la réponse : pas répétés parmi les preuves.
  var PREUVES = {
    source_absente: [function (n, s, d) { return "le caster ne la reçoit plus depuis " + d(n); }, function (n, s, d) { return "the caster has not received it for " + d(n); }],
    jamais_branchee: ["aucune correction n’a jamais été reçue de cette base", "no correction has ever been received from this base"],
    relayee: ["cette base vient d’un autre caster : le hub la relaie ou la lit, il ne voit ni sa Station ni son récepteur", "this base comes from another caster: the hub relays or reads it, and sees neither its Station nor its receiver"],
    quarantaine: ["cette base est en quarantaine : le hub n’accepte plus ses corrections", "this base is in quarantine: the hub no longer accepts its corrections"],
    archivee: ["cette base est archivée : le hub n’accepte plus ses corrections", "this base is archived: the hub no longer accepts its corrections"],
    source_presente: ["le caster reçoit cette base en ce moment", "the caster is receiving this base right now"],
    telemetrie_arretee: [function (n, s, d) { return "les comptes rendus de la Station se sont arrêtés en même temps, il y a " + d(n); }, function (n, s, d) { return "the Station’s reports stopped at the same time, " + d(n) + " ago"; }],
    telemetrie_ensuite: [function (n, s, d) { return "la Station a encore rendu compte après la coupure, puis plus rien depuis " + d(n); }, function (n, s, d) { return "the Station still reported after the cut, then nothing for " + d(n); }],
    telemetrie_fraiche: [function (n, s, d) { return "la Station a rendu compte il y a " + d(n) + " : elle a du courant et internet"; }, function (n, s, d) { return "the Station reported " + d(n) + " ago: it has power and internet"; }],
    contact: [function (n, s, d) { return "la Station a joint le hub il y a " + d(n) + " : elle a du courant et internet"; }, function (n, s, d) { return "the Station reached the hub " + d(n) + " ago: it has power and internet"; }],
    recepteur_muet: [function (n, s, d) { return "le récepteur n’envoie plus rien à la Station depuis " + d(n); }, function (n, s, d) { return "the receiver has sent nothing to the Station for " + d(n); }],
    recepteur_parle: ["son récepteur lui envoie bien des données", "its receiver is sending it data"],
    recepteur_contredit: ["la Station dit que son récepteur se tait, alors que le hub reçoit ses corrections", "the Station says its receiver is silent, while the hub is receiving its corrections"],
    sortie_coupee: ["aucune sortie de la Station n’est connectée", "no output of the Station is connected"],
    sortie_ailleurs: ["une sortie de la Station est connectée, peut-être à un autre serveur", "an output of the Station is connected, possibly to another server"],
    changee: [function (n, s, d) { return "une personne a changé cette base dans le hub il y a " + d(n); }, function (n, s, d) { return "someone changed this base in the hub " + d(n) + " ago"; }],
    reconnexions: [function (n) { return n + " branchements en une heure"; }, function (n) { return n + " connections in one hour"; }],
    latence: [function (n, s, d, lg) { return "les corrections ont " + ms(n, lg) + " de retard" + (s >= 0 ? " (" + ms(s, lg) + " d’habitude)" : ""); }, function (n, s, d, lg) { return "corrections arrive " + ms(n, lg) + " late" + (s >= 0 ? " (usually " + ms(s, lg) + ")" : ""); }],
    trames: [function (n, s, d, lg) { return pc(n, lg) + " de trames abîmées"; }, function (n, s, d, lg) { return pc(n, lg) + " damaged frames"; }],
    crc_station: ["les erreurs CRC comptées par la Station augmentent", "the CRC errors counted by the Station are increasing"],
    trous: [function (n, s, d, lg) { return pc(n, lg) + " d’époques manquantes"; }, function (n, s, d, lg) { return pc(n, lg) + " missing epochs"; }],
    satellites: [function (n, s) { return n + " satellites au lieu de " + s; }, function (n, s) { return n + " satellites instead of " + s; }],
    osnma: ["les satellites Galileo ne s’authentifient plus", "Galileo satellites no longer authenticate"],
    fige: ["les mêmes corrections reviennent", "the same corrections keep coming back"],
    position: [function (n, s, d, lg) { return "position calculée à " + cm(n, lg) + " de la référence" + (Math.abs(s) >= 10 ? " (" + cm(s, lg) + " en hauteur)" : ""); }, function (n, s, d, lg) { return "computed position " + cm(n, lg) + " from the reference" + (Math.abs(s) >= 10 ? " (" + cm(s, lg) + " in height)" : ""); }],
    position_bonne: ["la position calculée est bonne en ce moment", "the computed position is right at the moment"],
    position_contredite: ["les calculs de position se contredisent", "the position computations contradict each other"],
    position_dite: [function (n, s, d, lg) { return "la base annonce une position" + (n >= 0 ? " à " + cm(n, lg) + " de" : " différente de") + " celle du hub"; }, function (n, s, d, lg) { return "the base announces a position " + (n >= 0 ? cm(n, lg) + " away" : "different") + " from the hub’s"; }],
    laquelle: ["une base a bougé par rapport à une autre, sans qu’on sache laquelle", "one base moved relative to another, but not known which"],
    groupe: [function (n, s) { return n < 0 ? "d’autres bases sont tombées à moins de 10 minutes d’intervalle" : n + " bases sur " + s + " tombées à moins de 10 minutes d’intervalle"; }, function (n, s) { return n < 0 ? "other bases went down within 10 minutes" : n + " of " + s + " bases went down within 10 minutes"; }],
    commune: [function (n, s) { return n < 0 ? "d’autres bases ont le même défaut" : n + " bases sur " + s + " ont le même défaut"; }, function (n, s) { return n < 0 ? "other bases have the same defect" : n + " of " + s + " bases have the same defect"; }],
    annonce: ["des Stations l’annoncent, le hub ne l’a pas mesuré", "Stations announce it, the hub has not measured it"],
    caster: ["le caster du Hub ne répond pas au hub", "the Hub caster does not answer the hub"],
    qc_recoit: ["le contrôle qualité reçoit encore des corrections : le caster sert peut-être toujours les rovers", "the quality check still receives corrections: the caster may still be serving rovers"],
    hub_demarre: [function (n, s, d) { return "démarré il y a " + d(n); }, function (n, s, d) { return "started " + d(n) + " ago"; }],
    decalage_commun: ["toutes les bases ont le même décalage", "all bases have the same offset"],
    horloge_a_l_heure: ["la machine du hub se dit à l’heure", "the hub machine says its clock is right"],
    horloge_pas_synchro: ["la machine du hub dit que son horloge n’est pas synchronisée", "the hub machine says its clock is not synchronized"],
    telemetries_ensemble: [function (n, s, d) { return n + " Stations ont cessé de rendre compte ensemble, il y a " + d(s) + ", et leurs corrections arrivent toujours"; }, function (n, s, d) { return n + " Stations stopped reporting together, " + d(s) + " ago, while their corrections still arrive"; }],
    redemarree: [function (n, s, d) { return "la Station a redémarré pendant la coupure (en marche depuis " + d(n) + ")"; }, function (n, s, d) { return "the Station restarted during the cut (running for " + d(n) + ")"; }],
    date_future: ["la dernière présence est datée de plus d’une minute dans le futur", "the last contact is dated more than a minute in the future"],
    rebranchement: ["le caster est revenu depuis moins de deux minutes et demie", "the caster returned less than two and a half minutes ago"],
    stations_joignables: [function (n) { return n < 0 ? "des Stations répondent encore" : "Stations ayant répondu après la coupure : " + n; },
      function (n) { return n < 0 ? "some Stations still respond" : "Stations reporting after the outage: " + n; }],
    pas_redemarree: [function (n, s, d) { return "la Station n’a pas redémarré (en marche depuis " + d(n) + ")"; }, function (n, s, d) { return "the Station did not restart (running for " + d(n) + ")"; }]
  };
  var MANQUES = {
    telemetrie: ["le compte rendu de la Station (facultatif, à allumer dans la Station)", "the Station’s report (optional, to be switched on in the Station)"],
    telemetrie_vieille: ["un compte rendu de la Station envoyé après la coupure", "a Station report sent after the cut"],
    recepteur: ["ce que la Station reçoit de son récepteur", "what the Station gets from its receiver"],
    sur_place: ["un regard sur place : d’ici, courant, internet et logiciel se ressemblent. Le hub en saura plus à son retour", "a look on site: from here, power, internet and software look alike. The hub will know more when it comes back"],
    horloge: ["l’état de l’horloge de la machine du hub", "the state of the hub machine’s clock"],
    position: ["une position calculée récemment (PPP ou RTK)", "a recently computed position (PPP or RTK)"],
    qualite: ["les mesures du contrôle qualité sur cette base", "the quality check’s measurements on this base"],
    surveillance: ["la surveillance automatique des bases, éteinte sur ce hub", "the automatic base surveillance, off on this hub"],
    caster: ["le caster, pour savoir si la base émet de nouveau", "the caster, to know whether the base is broadcasting again"],
    voisines: ["ce que ces bases ont en commun", "what these bases have in common"]
  };
  var T = {
    fr: { cause: "Cause", tres_probable: "très probable", possible: "possible", deux: " : ", fin: " ; ",
      doute: "je ne peux pas trancher.", muette: "je ne peux pas trancher : courant, internet, sortie NTRIP ou câble du récepteur, tout se ressemble vu d’ici.",
      jamais: "la Station n’a jamais été branchée. Reliez-la dans Bases → Appairages, ou configurez sa sortie NTRIP.",
      redemarree: "la Station s’est arrêtée puis a redémarré : courant coupé, ou redémarrage.", reseau: "internet ou le logiciel de la Station, pas le courant.",
      vu: "Ce qui le montre", su: "Ce que je sais", manque: "Il manque, pour en être sûr", tranche: "Il manque, pour trancher", geste: "Premier geste", aussi: "Aussi" },
    en: { cause: "Cause", tres_probable: "very likely", possible: "possible", deux: ": ", fin: "; ",
      doute: "I cannot tell.", muette: "I cannot tell: power, internet, NTRIP output or receiver cable all look the same from here.",
      jamais: "the Station has never been connected. Pair it under Bases → Pairing, or set up its NTRIP output.",
      redemarree: "the Station stopped, then restarted: power cut, or a reboot.", reseau: "the Station’s internet or software, not its power.",
      vu: "What shows it", su: "What I know", manque: "Missing, to be sure", tranche: "Missing, to tell", geste: "First step", aussi: "Also" }
  };

  function phrase(table, c, lg, n, sur) {
    var p = Object.prototype.hasOwnProperty.call(table, c) ? table[c][rang(lg)] : null;
    return typeof p === "function" ? p(Number(n), Number(sur), function (s) { return duree(s, lg); }, lg) : p;
  }
  function a(c, code) { return (c.preuves || []).some(function (p) { return p.code === code; }); }
  function nommee(c) { return !!c && Object.prototype.hasOwnProperty.call(CAUSES, c.cause); }
  // Aucune des douze causes, mais un fait qui explique tout : base jamais branchée, d'un autre caster, ou retirée par le hub.
  var FAITS = ["jamais_branchee", "relayee", "quarantaine", "archivee"];
  function fait(c) { return c.cause === "hors_table" ? FAITS.filter(function (f) { return a(c, f); })[0] || "" : ""; }
  // Une cause à dire : l'une des douze, « je ne peux pas trancher », ou un de ces faits.
  function aDire(c) { return !!c && (nommee(c) || c.cause === "indecidable" || !!fait(c)); }
  function titre(c, lg) {
    var t = T[lg];
    if (a(c, "date_future")) { return ["vérifiez l’heure du hub. La présence de la base est inconnue.", "check the hub clock. The base connection status is unknown."][rang(lg)]; }
    if (a(c, "rebranchement")) { return ["le caster est revenu, les Stations se rebranchent.", "the caster is back and Stations are reconnecting."][rang(lg)]; }
    if (c.cause === "panne_groupe" && c.certitude === "possible") {
      return (a(c, "stations_joignables") ?
        ["des Stations répondent encore. Vérifiez le port du hub, son caster et les sorties NTRIP.", "some Stations still respond. Check the hub port, its caster and the NTRIP outputs."] :
        ["la panne peut venir du hub ou des Stations. Les mesures ne suffisent pas pour trancher.", "the fault may be at the hub or the Stations. There is not enough evidence to tell."])[rang(lg)];
    }
    if (c.cause === "hors_table") { return fait(c) === "jamais_branchee" ? t.jamais : phrase(PREUVES, fait(c), lg) + "."; }
    if (!nommee(c)) { return a(c, "source_absente") ? t.muette : t.doute; }
    if (c.precision === "station_redemarree") { return t.redemarree; }
    return c.precision === "reseau_ou_logiciel" ? t.reseau : CAUSES[c.cause][rang(lg)];
  }
  // « Cause (très probable) » : la certitude est dite chaque fois.
  function etiquette(c, lg) { return T[lg].cause + (nommee(c) && T[lg][c.certitude] ? " (" + T[lg][c.certitude] + ")" : ""); }
  function liste(l) { return l.filter(Boolean); }
  // `sauf` : codes de preuves déjà dites autrement par la page.
  function preuves(c, lg, sauf) {
    return liste((c.preuves || []).map(function (p) { return (sauf || []).indexOf(p.code) >= 0 || FAITS.indexOf(p.code) >= 0 ? null : phrase(PREUVES, p.code, lg, p.n, p.sur); }));
  }
  function manques(c, lg) { return liste((c.manque || []).map(function (m) { return phrase(MANQUES, m, lg); })); }
  function geste(c, lg, base, role) {
    if (role === "viewer") { return ["prévenez un administrateur du hub.", "notify a hub administrator."][rang(lg)]; }
    if (role === "owner") {
      if (c.cause === "panne_groupe") { return ["vérifiez le courant et internet chez vous.", "check your power and internet connection."][rang(lg)]; }
      if (["horloge", "caster_non_joint", "service_hub", "corrections_calculees", "hors_table"].indexOf(c.cause) >= 0) {
        return ["rien à faire sur votre Station pour l’instant. Prévenez les personnes qui gèrent le hub.",
          "leave your Station as it is for now. Notify the people who run the hub."][rang(lg)];
      }
    }
    if (a(c, "rebranchement")) { return ["attendez que les Stations se rebranchent.", "wait for the Stations to reconnect."][rang(lg)]; }
    var f = fait(c);
    if (f) { return GESTES_FAITS[f] ? GESTES_FAITS[f][rang(lg)] : ""; }
    return nommee(c) && !c.precision ? GESTES[c.cause][rang(lg)].replace("{base}", base || "…") : "";
  }
  // Les lignes à écrire : [étiquette, texte]. La cause d'abord.
  function lignes(c, lg, o) {
    o = o || {};
    if (!aDire(c)) { return []; }
    var t = T[lg], p = preuves(c, lg, o.sauf), m = manques(c, lg), g = o.geste ? geste(c, lg, o.base, o.role) : "", l = [[etiquette(c, lg), titre(c, lg)]];
    if (p.length) { l.push([nommee(c) ? t.vu : t.su, p.join(t.fin) + "."]); }
    if (m.length) { l.push([nommee(c) ? t.manque : t.tranche, m.join(t.fin) + "."]); }
    if (g) { l.push([t.geste, g]); }
    return l;
  }
  function texte(c, lg, o) { return lignes(c, lg, o).map(function (x) { return x[0] + T[lg].deux + x[1]; }).join(" "); }

  // Le message d'une alerte de la surveillance finit par une cause générale, écrite sans regarder les autres mesures : elle peut
  // contredire celle du hub. Elle n'est pas montrée. Seulement pour les pannes que src/interne_causes.c explique (mêmes
  // coupes que mh_interne_sans_cause) ; ionosphère, chaleur… gardent la leur.
  var JUGEES = "(?:latence ou réseau dégradé|équipement \\(QC\\)|antennes déplacées|bases muettes|latency or degraded network|equipment \\(QC\\)|antennas moved|silent bases)";
  var COMMUNE = new RegExp("(" + JUGEES + "[^;]*?) ?; (?:cause probable|probable cause) ?: .*$");
  function sansCause(message) {
    return String(message === null || message === undefined ? "" : message).replace(/^(station (?:hors ligne depuis|offline for) [^:]*?) ?: .*$/, "$1").replace(COMMUNE, "$1");
  }

  window.VigieCauses = { groupe: GESTES.panne_groupe, sansCause: sansCause, aDire: aDire, nommee: nommee, titre: titre, etiquette: etiquette, preuves: preuves, manques: manques, geste: geste, lignes: lignes, texte: texte, duree: duree,
    deux: function (lg) { return T[lg].deux; }, aussi: function (lg, c) { return T[lg].aussi + (c && nommee(c) && T[lg][c.certitude] ? " (" + T[lg][c.certitude] + ")" : ""); } };
})();
