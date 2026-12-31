// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C : Accueil › Vue d'ensemble. Page ordinateur et
// téléphone : bandeau du
// réseau, carte du réseau, bases par zone, alertes, bases muettes, rovers connectés, appairages en
// attente, caster, serveur et secours. Les données sont celles du hub (décision D6) :
//   /api/v1/overview, /bases-live, /bases, /bases-extras, /alerts, /watch/bases, /pairing,
//   /stats/network/concurrent, /stats/network, /rovers/stats, /stats/availability,
//   /caster/settings, /host, /host/redundancy, /maintenance/windows, le fond /geo/monde.json
//   (continent et nom des pays) et les mesures en direct du WebSocket /api/v1/ws (débits).
// Une donnée absente du hub est dite « non disponible » ; une fonction éteinte ou une donnée
// inconnue prend l'état sans donnée (accueil-etats-vides.html) : jamais de zéro deviné.
/* global Vigie */
(function () {
  "use strict";
  var MONO = "'IBM Plex Mono',ui-monospace,monospace";
  var MUETTES_MAX = 50; // bases muettes listées à l’Accueil (grand réseau : la suite dans Bases)
  var DISP = "'Bricolage Grotesque','IBM Plex Sans',sans-serif";
  var SVGA = 'aria-hidden="true" viewBox="0 0 24 24" fill="none" stroke-linecap="round" stroke-linejoin="round" style="flex:none"';
  function ico(w, trait, epais, corps) {
    return '<svg ' + SVGA.replace('viewBox', 'width="' + w + '" height="' + w + '" viewBox') + ' stroke="' + trait + '" stroke-width="' + epais + '">' + corps + "</svg>";
  }
  var I = {
    pin: '<circle cx="12" cy="12" r="3"/><path d="M12 2v4M12 18v4M2 12h4M18 12h4"/>',
    antenna: '<path d="M12 21V11"/><circle cx="12" cy="9" r="2"/><path d="M7.5 13a6 6 0 0 1 0-8M16.500 5a6 6 0 0 1 0 8M4.500 15.500a10 10 0 0 1 0-13M19.500 2.500a10 10 0 0 1 0 13"/><path d="M8 21h8"/>',
    bell: '<path d="M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15z"/><path d="M10 21h4"/>',
    stop: '<path d="M8.2 3h7.6L21 8.2v7.6L15.8 21H8.2L3 15.800V8.2z"/><path d="m9 9 6 6M15 9l-6 6"/>',
    user: '<circle cx="12" cy="8.500" r="3.500"/><path d="M5 20c.8-3.500 3.500-5.500 7-5.500s6.200 2 7 5.500"/>',
    hub: '<circle cx="12" cy="12" r="3"/><circle cx="4.500" cy="5" r="1.800"/><circle cx="19.500" cy="5" r="1.800"/><circle cx="4.500" cy="19" r="1.800"/><circle cx="19.500" cy="19" r="1.800"/><path d="m6 6.300 3.700 3.500M18 6.300l-3.700 3.500M6 17.700l3.700-3.500M18 17.700l-3.700-3.500"/>',
    cast: '<path d="M12 20V12"/><path d="M8.500 15.500a5 5 0 1 1 7 0M5.500 18.500a9 9 0 1 1 13 0"/>',
    chip: '<rect x="6" y="6" width="12" height="12" rx="2"/><path d="M9.5 2.5v3.5M14.5 2.5v3.5M9.5 18v3.5M14.5 18v3.5M2.5 9.5H6M2.5 14.5H6M18 9.5h3.5M18 14.5h3.5"/>',
    warn: '<path d="M12 3.5 22 20H2z"/><path d="M12 10v4.5M12 17.2v.3"/>',
    ok: '<circle cx="12" cy="12" r="9"/><path d="m8 12.5 2.8 2.8L16.2 9.5"/>',
    info: '<circle cx="12" cy="12" r="9"/><path d="M12 11v5.5M12 7.8v.3"/>',
    arrow: '<path d="M5 12h14M13.500 6.500 19 12l-5.500 5.500"/>',
    search: '<circle cx="11" cy="11" r="6.500"/><path d="m20 20-4.200-4.200"/>',
    vide: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3.500 2"/>',
    inconnu: '<circle cx="12" cy="12" r="9"/><path d="M9.500 9.500a2.500 2.500 0 1 1 3.500 2.300c-.700.300-1 .900-1 1.600v.600"/><path d="M12 17.200v.3"/>',
    eteint: '<path d="M12 3v8"/><path d="M6.300 6.800a8 8 0 1 0 11.400 0"/>',
    reessayer: '<path d="M20 12a8 8 0 1 1-2.600-5.900"/><path d="M20 4v5h-5"/>',
    reglage: '<path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/>'
  };

  // ------------------------------------------------------------------ textes de l'interface
  var MOIS = { fr: ["janv.", "févr.", "mars", "avr.", "mai", "juin", "juil.", "août", "sept.", "oct.", "nov.", "déc."],
    en: ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"] };
  var CONT = [["Europe", "Europe", "Europe", [10, 50]], ["North America", "Amérique du Nord", "North America", [-85, 44]],
    ["Africa", "Afrique", "Africa", [-6, 16]], ["South America", "Amérique du Sud", "South America", [-55, -20]],
    ["Asia", "Asie", "Asia", [106, 18]], ["Oceania", "Océanie", "Oceania", [160, -24]]];
  var T = {
    fr: {
      points: function (n) { return n ? n + (n > 1 ? " points à surveiller" : " point à surveiller") : "Rien à surveiller"; }, etatInconnu: "État inconnu", aucuneBase: "Aucune base reliée", aucuneMienne: "Aucune base à votre compte",
      direct: "en direct · ",
      titre: function (a, t, n) { return "Le réseau diffuse : " + a + (n > 1 ? " bases sur " : " base sur ") + t + "."; },
      rovers: function (n) { return nb(n, "fr") + (n > 1 ? " sessions rover ouvertes." : " session rover ouverte."); },
      // Compte propriétaire : seulement ses bases, jamais un total du hub.
      titreMien: function (a, t) { return "Vos bases qui diffusent : " + a + " sur " + t + "."; },
      roversMiens: function (n) { return nb(n, "fr") + (n > 1 ? " sessions rover ouvertes sur vos bases." : " session rover ouverte sur vos bases."); },
      validerMien: function (n) { return n ? " ; " + n + (n > 1 ? " attendent la validation de l’équipe du hub." : " attend la validation de l’équipe du hub.") : "."; },
      basesMiennes: "Vos bases actives", surMesBases: "sur vos bases",
      muettes: function (n, l) {
        if (!n) { return " Aucune base n’est muette"; }
        return " " + n + (n > 1 ? " bases sont muettes" : " base est muette") + (l ? (n > 1 ? ", dont " + l + " depuis plus de 7 heures" : ", depuis plus de 7 heures") : "");
      },
      valider: function (n) { return n ? " ; " + n + (n > 1 ? " attendent votre validation." : " attend votre validation.") : "."; },
      absentes: function (n) { return n + (n > 1 ? " entrées absentes de la table des sources" : " entrée absente de la table des sources") + ", hors des comptes."; },
      voirAbsentes: "Les voir",
      horsAlerte: function (n) { return n + (n > 1 ? " bases muettes ne sont pas comptées à surveiller" : " base muette n’est pas comptée à surveiller") + " : en quarantaine, en validation, ou relais d’un autre caster."; },
      roversNd: "Le nombre de sessions rover est inconnu.",
      voirMuettes: function (n) { return n > 1 ? "Voir les " + n + " bases muettes" : "Voir la base muette"; },
      aValider: function (n) { return n + (n > 1 ? " bases à valider" : " base à valider"); },
      basesActives: "Bases actives", sur: function (t) { return "sur " + t; },
      sousActives: function (m, v) { return m + (m > 1 ? " muettes" : " muette") + " · " + v + " en validation"; },
      roversCo: "Rovers connectés", enCeMoment: "en ce moment", picJour: function (x) { return "pic du jour : " + x; }, picJourInconnu: "pic du jour : —",
      sessionsFixees: "Sessions fixées", sousFixees: "rovers en RTK fixé, 1 h", dispo: "Disponibilité", sousDispo: "réseau, 24 heures",
      bandeAria: "Bases actives par quart d'heure sur 24 heures", hier: "hier ", maintenant: "maintenant",
      bandeTexte: "Bases actives par quart d'heure.", creux: function (h, hier) { return " Creux à " + h + (hier ? " hier" : "") ; },
      maintenance: " (maintenance prévue)",
      carte: "Carte du réseau", vue: function (n) { return "vue " + n; }, monde: "Monde", uneAUne: "Bases une à une", niveau: "Niveau de la carte",
      carteAria: "Carte du monde : bases regroupées par continent", carteZoomAria: function (n) { return "Carte : bases de la zone " + n; },
      ficheDe: function (mp) { return "Ouvrir la fiche de la base " + mp; },
      etiquette: function (z, m) { return z + (m ? " · " + m + (m > 1 ? " muettes" : " muette") : ""); },
      legGroupe: "Groupe de bases proches (nombre au centre) : un clic zoome dessus", legMuettes: "Le groupe contient des bases muettes (part en rouge sur le cercle)",
      legActive: "Base qui diffuse", legMuette: "Base muette", legValid: "Base en validation",
      horsCarte: function (n, k) { return "Dont " + n + (k > 1 ? " bases hors de la carte (outre-mer) : elles restent comptées dans la zone." : " base hors de la carte (outre-mer) : elle reste comptée dans la zone."); },
      explication: "Vue d’ensemble : les bases sont regroupées par continent. Un clic sur un groupe zoome sur le continent, puis sur le pays ; les bases n’apparaissent une à une qu’à l’échelle d’un pays ou d’une région, avec la recherche par nom.",
      roversZone: "Rovers connectés par zone ", enTout: function (n) { return "· " + n + " en tout"; },
      parZone: "Bases par zone", chercher: "Chercher une base, une ville, un pays", exemple: "Point de montage, lieu, pays…",
      total: function (c, p) { return "Total, " + c + (c > 1 ? " continents, " : " continent, ") + p + " pays"; },
      resultats: function (n) { return n + (n > 1 ? " bases trouvées" : " base trouvée"); }, aucunResultat: "Aucune base ne correspond.",
      legM: " muettes", legV: " à valider", autres: "Autres", sansPays: "Pays inconnu", sansRegion: "Région inconnue",
      alertes: "Alertes", enCours: function (n) { return n + " en cours"; }, toutes: "Toutes les alertes", depuis: "depuis ", depuisHier: "depuis hier",
      sources: { caster: "Caster", vpn: "VPN", pairing: "Appairage", inscription: "Inscription", ssr: "SSR", relais: "Relais", base: "Base", "vie privée": "Vie privée", surveillance: "Surveillance", service: "Service", agents: "Agents", "réseau": "Réseau", frontal: "Frontal", ia: "IA", ginan: "Ginan", qc: "Contrôle qualité", "récepteurs": "Récepteurs", ppp: "PPP" },
      muettesSuite: function (a, b) { return "Les " + a + " premières sur " + b + " : la liste complète est dans Bases (état « Muettes »)."; },
      versAFaire: "Toutes les pannes, la plus urgente d’abord : À faire", tresProbable: "Très probable : ", possible: "Possible : ", manque: "Il manque : ",
      sansCause: "Pas de cause connue pour l’instant.", causesInconnues: "Le hub n’a pas pu chercher la cause.",
      basesMuettes: "Bases muettes", colonnes: ["Base", "Lieu et pays", "Dernier message", "Muette depuis", "Cause"],
      dernier: "Dernier message : ", jamais: "jamais",
      roversTitre: "Rovers connectés", h24: "24 heures", serie: "Rovers", courbeAria: "Rovers connectés sur 24 heures",
      maint: "Maintenant", pic: "Pic", a: " à ", aHier: ", hier à ", sessionsJour: "Sessions ouvertes aujourd’hui",
      appairages: "Appairages en attente", recue: " · reçue ", recepteurInconnu: "récepteur non indiqué",
      comparer: "Voir les demandes", sansNom: "Station sans nom",
      caster: "Caster", enService: "en service", injoignable: "injoignable", sessions: "Sessions ouvertes",
      sessionsVal: function (r, s) { return r + " rovers · " + s + " sources"; }, debitSortant: "Débit sortant", debitEntrant: "Débit entrant",
      ports: "Ports", sourcetable: "Sourcetable", regeneree: function (h) { return "régénérée à " + h; }, regenereeLe: function (d) { return "régénérée le " + d; },
      voirSessions: "Voir les connexions NTRIP", voirServices: "Voir les services de la machine",
      refus: "Refus depuis 1 h", nd: "non disponible",
      enDirectTitre: "Débits en direct", dixMin: "10 dernières minutes", entrant: "reçu des sources", sortant: "envoyé aux rovers",
      courbeDebit: "Débit entrant et sortant du caster, une mesure toutes les 5 secondes, 10 dernières minutes",
      attenteDirect: "En attente des mesures en direct (une toutes les 5 secondes).",
      qc: "Contrôle qualité", qcSuivies: function (n) { return n > 1 ? "bases suivies" : "base suivie"; }, qcScore: "score moyen, 5 dernières minutes",
      trafic: "Trafic sur 24 heures", envoye: "envoyé aux rovers", recuSources: "reçu des sources",
      transfos: "Transformations actives", transfosSous: "règles de transformation activées",
      voirQc: "Signal des bases", voirStats: "Statistiques", voirTransfos: "Transformations",
      offres: "Mises à jour proposées", offresN: function (n) { return n + " en attente"; },
      offre: function (mp, v) { return mp + " : version " + v + " de la Station"; },
      offrePar: function (qui, q) { return "proposée " + (qui ? "par " + qui + " " : "") + q; }, repondre: "Accepter ou refuser",
      serveur: "Serveur et secours", cpu: "Processeur", mem: "Mémoire", disque: "Disque", secours: "Machine de secours", sauvegarde: "Dernière sauvegarde",
      pret: function (s) { return "prête, retard " + s + " s"; },
      redondance: { unconfigured: "non configurée", unavailable: "rapport indisponible", invalid: "rapport refusé", stale: "rapport périmé", recent: "observation récente" },
      roles: { standby: "en attente", active: "principale", blocked: "bloquée", promoting: "promotion en cours", joining: "réintégration en cours" },
      sauvNonConfig: "non configurée", sauvEchec: "dernière tentative en échec", cetteNuit: "cette nuit ", agentAbsent: "agent serveur absent",
      vide: { rien: "Rien encore enregistré", eteint: "Désactivé", inconnu: "Donnée inconnue", reessayer: "Réessayer", activer: "Activer dans Système › Données",
        pasZero: " La valeur n'est pas zéro : elle n'est pas connue.", rienEteint: "Rien n'est enregistré tant que ce réglage est coupé.",
        relier: "Relier une base", premier: "Premier geste : relier une base. ",
        bandeau: "Le nombre de bases qui diffusent apparaîtra ici dès que la première base sera reliée au hub.",
        bandeauMienne: "Aucune base n’est rattachée à votre compte. Demandez à l’équipe de ce hub d’y rattacher la vôtre : son état apparaîtra ici.",
        bandeauInconnu: "Le hub ne reçoit plus l'état des bases.",
        carte: "Chaque base apparaîtra ici, à sa place, dès qu'une base aura annoncé sa position.",
        carteInconnu: "Aucune base n'annonce sa position (message 1005).",
        muettes: "Les bases qui ne diffusent plus apparaîtront ici si une base se tait.",
        muettesInconnu: "Le caster ne dit plus quelles bases diffusent.",
        rovers: "Le nombre de rovers, minute par minute, apparaîtra ici dès que le caster aura servi un rover.",
        roversInconnu: "Le nombre de rovers n'a pas pu être lu.",
        dispoEteinte: "Désactivé : disponibilité des bases par quart d’heure",
        alertes: "Aucune alerte en cours.", appairages: "Aucune demande d’appairage en attente.",
        lecture: "Le hub n'a pas pu lire cette donnée." }
    },
    en: {
      points: function (n) { return n ? n + (n > 1 ? " things to watch" : " thing to watch") : "Nothing to watch"; }, etatInconnu: "Unknown state", aucuneBase: "No base linked", aucuneMienne: "No base on your account",
      direct: "live · ",
      titre: function (a, t, n) { return "The network is broadcasting: " + a + (n === 1 ? " base out of " : " bases out of ") + t + "."; },
      rovers: function (n) { return nb(n, "en") + (n === 1 ? " open rover session." : " open rover sessions."); },
      titreMien: function (a, t) { return "Your bases broadcasting: " + a + " out of " + t + "."; },
      roversMiens: function (n) { return nb(n, "en") + (n === 1 ? " open rover session on your bases." : " open rover sessions on your bases."); },
      validerMien: function (n) { return n ? "; " + n + (n > 1 ? " are waiting for approval by the hub team." : " is waiting for approval by the hub team.") : "."; },
      basesMiennes: "Your active bases", surMesBases: "on your bases",
      muettes: function (n, l) {
        if (!n) { return " No base is silent"; }
        return " " + n + (n > 1 ? " bases are silent" : " base is silent") + (l ? (n > 1 ? ", " + l + " of them for more than 7 hours" : ", for more than 7 hours") : "");
      },
      valider: function (n) { return n ? "; " + n + (n > 1 ? " are waiting for your approval." : " is waiting for your approval.") : "."; },
      absentes: function (n) { return n + (n > 1 ? " entries missing from the source table" : " entry missing from the source table") + ", left out of the counts."; },
      voirAbsentes: "See them",
      horsAlerte: function (n) { return n + (n > 1 ? " silent bases are not counted as things to watch" : " silent base is not counted as a thing to watch") + ": in quarantine, awaiting approval, or relayed from another caster."; },
      roversNd: "The number of rover sessions is unknown.",
      voirMuettes: function (n) { return n > 1 ? "See the " + n + " silent bases" : "See the silent base"; },
      aValider: function (n) { return n + (n > 1 ? " bases to approve" : " base to approve"); },
      basesActives: "Active bases", sur: function (t) { return "out of " + t; },
      sousActives: function (m, v) { return m + " silent · " + v + " awaiting approval"; },
      roversCo: "Connected rovers", enCeMoment: "right now", picJour: function (x) { return "today's peak: " + x; }, picJourInconnu: "today's peak: —",
      sessionsFixees: "Fixed sessions", sousFixees: "rovers in RTK fix, 1 h", dispo: "Availability", sousDispo: "network, 24 hours",
      bandeAria: "Active bases per quarter hour over 24 hours", hier: "yesterday ", maintenant: "now",
      bandeTexte: "Active bases per quarter hour.", creux: function (h, hier) { return " Dip at " + h + (hier ? " yesterday" : ""); },
      maintenance: " (planned maintenance)",
      carte: "Network map", vue: function (n) { return n + " view"; }, monde: "World", uneAUne: "Single bases", niveau: "Map level",
      carteAria: "World map: bases grouped by continent", carteZoomAria: function (n) { return "Map: bases of " + n; },
      ficheDe: function (mp) { return "Open the record of base " + mp; },
      etiquette: function (z, m) { return z + (m ? " · " + m + " silent" : ""); },
      legGroupe: "Group of nearby bases (count in the middle): click to zoom in", legMuettes: "The group has silent bases (red share of the ring)",
      legActive: "Broadcasting base", legMuette: "Silent base", legValid: "Base awaiting approval",
      horsCarte: function (n, k) { return "Including " + n + (k === 1 ? " base off the map (overseas): it is still counted in the zone." : " bases off the map (overseas): they are still counted in the zone."); },
      explication: "Overview: bases are grouped by continent. Clicking a group zooms to the continent, then to the country; single bases only appear at country or region scale, along with search by name.",
      roversZone: "Connected rovers by area ", enTout: function (n) { return "· " + n + " in all"; },
      parZone: "Bases by area", chercher: "Search for a base, a town, a country", exemple: "Mountpoint, place, country…",
      total: function (c, p) { return "Total, " + c + (c > 1 ? " continents, " : " continent, ") + p + (p > 1 ? " countries" : " country"); },
      resultats: function (n) { return n + (n > 1 ? " bases found" : " base found"); }, aucunResultat: "No base matches.",
      legM: " silent", legV: " to approve", autres: "Other", sansPays: "Unknown country", sansRegion: "Unknown region",
      alertes: "Alerts", enCours: function (n) { return n + " open"; }, toutes: "All alerts", depuis: "since ", depuisHier: "since yesterday",
      sources: { caster: "Caster", vpn: "VPN", pairing: "Pairing", inscription: "Registration", ssr: "SSR", relais: "Relay", base: "Base", "vie privée": "Privacy", surveillance: "Monitoring", service: "Service", agents: "Agents", "réseau": "Network", frontal: "Front end", ia: "AI", ginan: "Ginan", qc: "Quality control", "récepteurs": "Receivers", ppp: "PPP" },
      muettesSuite: function (a, b) { return "The first " + a + " of " + b + ": the full list is in Bases (state “Silent”)."; },
      versAFaire: "What to do first: all failures by urgency", tresProbable: "Very likely: ", possible: "Possible: ", manque: "Missing: ",
      sansCause: "No known cause for now.", causesInconnues: "The hub could not look for the cause.",
      basesMuettes: "Silent bases", colonnes: ["Base", "Place", "Last message", "Silent for", "Cause"],
      dernier: "Last message: ", jamais: "never",
      roversTitre: "Connected rovers", h24: "24 hours", serie: "Rovers", courbeAria: "Connected rovers over 24 hours",
      maint: "Now", pic: "Peak", a: " at ", aHier: ", yesterday at ", sessionsJour: "Sessions opened today",
      appairages: "Pending pairings", recue: " · received ", recepteurInconnu: "receiver not given",
      comparer: "View requests", sansNom: "Unnamed Station",
      caster: "Caster", enService: "in service", injoignable: "unreachable", sessions: "Open sessions",
      sessionsVal: function (r, s) { return r + " rovers · " + s + " sources"; }, debitSortant: "Outgoing rate", debitEntrant: "Incoming rate",
      ports: "Ports", sourcetable: "Sourcetable", regeneree: function (h) { return "regenerated at " + h; }, regenereeLe: function (d) { return "regenerated on " + d; },
      voirSessions: "View NTRIP connections", voirServices: "View services on this host",
      refus: "Refusals in the last hour", nd: "not available",
      enDirectTitre: "Live data rates", dixMin: "last 10 minutes", entrant: "received from sources", sortant: "sent to rovers",
      courbeDebit: "Caster incoming and outgoing rate, one reading every 5 seconds, last 10 minutes",
      attenteDirect: "Waiting for live readings (one every 5 seconds).",
      qc: "Quality control", qcSuivies: function (n) { return n === 1 ? "base monitored" : "bases monitored"; }, qcScore: "average score, last 5 minutes",
      trafic: "Traffic over 24 hours", envoye: "sent to rovers", recuSources: "received from sources",
      transfos: "Active transformations", transfosSous: "transformation rules turned on",
      voirQc: "Base signal", voirStats: "Statistics", voirTransfos: "Transformations",
      offres: "Proposed updates", offresN: function (n) { return n + " pending"; },
      offre: function (mp, v) { return mp + ": Station version " + v; },
      offrePar: function (qui, q) { return "proposed " + (qui ? "by " + qui + " " : "") + q; }, repondre: "Accept or decline",
      serveur: "Server and standby", cpu: "Processor", mem: "Memory", disque: "Disk", secours: "Standby machine", sauvegarde: "Last backup",
      pret: function (s) { return "ready, " + s + " s behind"; },
      redondance: { unconfigured: "not configured", unavailable: "report unavailable", invalid: "report refused", stale: "report out of date", recent: "recent observation" },
      roles: { standby: "standing by", active: "primary", blocked: "blocked", promoting: "being promoted", joining: "rejoining" },
      sauvNonConfig: "not configured", sauvEchec: "last attempt failed", cetteNuit: "last night ", agentAbsent: "server agent missing",
      vide: { rien: "Nothing recorded yet", eteint: "Turned off", inconnu: "Data unknown", reessayer: "Try again", activer: "Turn on in System › Data",
        pasZero: " The value is not zero: it is not known.", rienEteint: "Nothing is recorded while this setting is off.",
        relier: "Connect a base", premier: "First step: connect a base. ",
        bandeau: "The number of broadcasting bases will appear here as soon as the first base is linked to the hub.",
        bandeauMienne: "No base is attached to your account. Ask this hub’s team to attach yours to it: its state will appear here.",
        bandeauInconnu: "The hub no longer receives the state of the bases.",
        carte: "Each base will appear here, in its place, as soon as a base has announced its position.",
        carteInconnu: "No base announces its position (message 1005).",
        muettes: "The bases that stopped broadcasting will appear here if a base goes silent.",
        muettesInconnu: "The caster no longer says which bases are broadcasting.",
        rovers: "The number of rovers, minute by minute, will appear here as soon as the caster has served a rover.",
        roversInconnu: "The number of rovers could not be read.",
        dispoEteinte: "Turned off: base availability per quarter hour",
        alertes: "No open alert.", appairages: "No pairing request waiting.",
        lecture: "The hub could not read this data." }
    }
  };

  // ------------------------------------------------------------------ nombres et dates
  // Arrondi au plus proche, l'égalité exacte au chiffre pair (arrondi pair).
  function fixe(v, d) {
    var m = Math.pow(10, d), t = v * m;
    if (Math.abs(t - Math.trunc(t)) === 0.5) {
      var b = Math.floor(t);
      return ((b % 2 === 0 ? b : b + 1) / m).toFixed(d);
    }
    return v.toFixed(d);
  }
  function nb(v, lg, d) {
    if (typeof v !== "number" || !isFinite(v)) { return "—"; }
    var s = fixe(v, d || 0), neg = s.charAt(0) === "-";
    if (neg) { s = s.slice(1); }
    var p = s.split("."), e = p[0].replace(/\B(?=(\d{3})+(?!\d))/g, " ");
    return (neg ? "-" : "") + e + (p[1] ? (lg === "en" ? "." : ",") + p[1] : "");
  }
  function num(x) { var n = Number(x); return x === null || x === undefined || x === "" || !isFinite(n) ? null : n; }
  function deux(n) { return String(n).padStart(2, "0"); }
  function hm(d) { return deux(d.getHours()) + ":" + deux(d.getMinutes()); }
  function hms(d) { return hm(d) + ":" + deux(d.getSeconds()); }
  function date(x) { var d = x ? new Date(x) : null; return d && isFinite(d.getTime()) ? d : null; }
  function jours(d) { var a = new Date(), b = new Date(d); a.setHours(0, 0, 0, 0); b.setHours(0, 0, 0, 0); return Math.round((a - b) / 864e5); }
  function jourMois(d, lg) { return lg === "en" ? MOIS.en[d.getMonth()] + " " + d.getDate() : d.getDate() + " " + MOIS.fr[d.getMonth()]; }
  // « 03:12 », « hier 22:40 », « 4 déc. »
  function quand(d, lg) {
    var j = jours(d);
    return j <= 0 ? hm(d) : j === 1 ? T[lg].hier + hm(d) : jourMois(d, lg);
  }
  // Pic et son heure : « 20 à 13:23 », « 20, hier à 13:23 » (sur 24 heures, il peut dater de la veille).
  function picA(p, lg) {
    var d = date(p.at), t = T[lg];
    return nb(p.clients, lg) + (d ? (jours(d) >= 1 ? t.aHier : t.a) + hm(d) : "");
  }
  function depuis(d, lg) {
    var j = jours(d);
    return j <= 0 ? T[lg].depuis + hm(d) : j === 1 ? T[lg].depuisHier : T[lg].depuis + jourMois(d, lg);
  }
  // « 18 min », « 7 h 17 », « 2 j »
  function duree(s, lg) {
    if (s < 3600) { return Math.max(0, Math.floor(s / 60)) + " min"; }
    if (s < 86400) { return Math.floor(s / 3600) + " h " + deux(Math.floor(s % 3600 / 60)); }
    return Math.floor(s / 86400) + (lg === "en" ? " d" : " j");
  }
  // Unités dans la langue affichée : octets (o, ko, Mo) en français, bytes (B, kB, MB) en anglais.
  var UNITES = { fr: ["o", "ko", "Mo", "Go", "To"], en: ["B", "kB", "MB", "GB", "TB"] };
  function octets(o, lg, parS) {
    if (typeof o !== "number" || !isFinite(o)) { return "—"; }
    var u = UNITES[lg === "en" ? "en" : "fr"], i = 0;
    while (o >= 1e3 && i < u.length - 1) { o /= 1e3; i++; }
    return nb(o, lg, i ? 1 : 0) + " " + u[i] + (parS ? "/s" : "");
  }
  function debit(kbps, lg) {
    return typeof kbps !== "number" || !isFinite(kbps) ? "—" : octets(kbps * 1000 / 8, lg, true);
  }
  // Message du hub (alerte, cause) dans la langue affichée : code et paramètres joints par le hub
  // (?codes=1), traduits par vigie/messages.js ; sans code ou code inconnu, le texte du hub.
  function msg(texte, code, params, lg) {
    var M = window.VigieMessages;
    return window.VigieCauses.sansCause(M ? M.texte(texte, code, params, lg) : texte);
  }

  // ------------------------------------------------------------------ composants
  var esc = Vigie.esc;
  // Nom d'une base : toujours un lien vers sa fiche (base.html#MP), en un clic, au clavier comme à la souris.
  function lienBase(mp, lg, style) {
    return '<a href="base.html#' + encodeURIComponent(mp) + '" title="' + esc(T[lg].ficheDe(mp)) + '" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px;' + (style || "") + '">' + esc(mp) + "</a>";
  }
  function card(icone, titre, meta, corps, cls) {
    return '<section class="p ' + cls + '"><div style="display:flex;align-items:center;gap:10px;margin-bottom:18px"><span style="color:var(--mut);display:flex">' +
      ico(18, "currentColor", "1.7", icone) + '</span><h2 style="margin:0;font-family:' + DISP + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' + titre + "</h2>" +
      (meta === "" ? "" : '<span style="margin-left:auto;font-family:' + MONO + ';font-size:12px;color:var(--mut);text-align:right">' + meta + "</span>") + "</div>" + corps + "</section>";
  }
  function kv(k, v, col) {
    return '<div style="display:flex;justify-content:space-between;gap:12px;align-items:baseline;padding:9px 0;border-top:1px solid var(--line)"><span style="font-size:13px;color:var(--mut)">' + k +
      '</span><span style="font-family:' + MONO + ";font-size:13.500px;color:" + (col || "var(--ink)") + ';text-align:right">' + v + "</span></div>";
  }
  function bouton(libelle, icone, plein, attr, liste, cible) {
    if (liste) { liste.push(cible); }
    var st = plein ? "background:" + plein + ";color:var(--onacc);border:1px solid " + plein : "background:transparent;color:var(--ink);border:1px solid var(--line)";
    return '<button type="button"' + (attr || "") + ' style="display:inline-flex;align-items:center;justify-content:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;font:600 14px Verdana,Geneva,\'DejaVu Sans\',sans-serif;cursor:pointer;' +
      st + '">' + (icone ? ico(16, "currentColor", "2", icone) : "") + libelle + "</button>";
  }
  var TON = { ok: ["var(--ok)", "var(--okt)"], warn: ["var(--warn)", "var(--warnt)"], err: ["var(--err)", "var(--errt)"], mut: ["var(--mut)", "var(--ink2)"] };
  function puce(ton, texte) {
    var c = TON[ton];
    return '<span style="display:inline-flex;align-items:center;gap:6px;padding:4px 10px 4px 7px;border-radius:999px;border:1px solid color-mix(in srgb,' + c[0] +
      " 33%,transparent);background:color-mix(in srgb," + c[0] + " 10%,transparent);color:" + c[1] + ';font-size:12.500px;font-weight:600;white-space:nowrap">' +
      ico(14, c[0], "2", ton === "ok" ? I.ok : ton === "mut" ? I.vide : I.warn) + texte + "</span>";
  }
  // État sans donnée (accueil-etats-vides.html) : vide, désactivé ou inconnu ; action facultative.
  function vide(lg, sorte, texte, action) {
    var v = T[lg].vide, titre = sorte === "eteint" ? texte : v[sorte], x = sorte === "eteint" ? v.rienEteint : texte + (sorte === "inconnu" ? v.pasZero : "");
    var a = "";
    if (action === "reessayer") { a = '<a class="va" href="accueil.html">' + ico(16, "currentColor", "1.7", I.reessayer) + "<span>" + v.reessayer + "</span></a>"; }
    // Le réglage se fait dans la page Vigie Système › Données ; la page n'a pas ce réglage elle-même :
    // tant que cette page manque au programme, aucun lien (il mènerait à une page absente).
    if (action === "donnees" && Vigie.faite("systeme-donnees.html")) { a = '<a class="va" href="systeme-donnees.html">' + ico(16, "currentColor", "1.7", I.reglage) + "<span>" + v.activer + "</span></a>"; }
    if (action === "relier") { a = '<a class="va" href="bases.html#relier">' + ico(16, "currentColor", "1.7", I.arrow) + "<span>" + v.relier + "</span></a>"; }
    return '<div class="vide" role="status"><span class="vi">' + ico(20, "currentColor", "1.7", sorte === "rien" ? I.vide : sorte === "eteint" ? I.eteint : I.inconnu) +
      '</span><div style="min-width:0"><p class="vt">' + titre + '</p><p class="vx">' + x + "</p>" + a + "</div></div>";
  }
  function telephone() { return window.innerWidth < 900; }

  // ------------------------------------------------------------------ carte du monde en points
  // Contours grossiers dessinés à la main (mêmes sur toutes les pages) : aucune donnée extérieure.
  var LANDS = [
    [[-168, 66], [-160, 71], [-140, 70], [-125, 72], [-95, 73], [-80, 73], [-65, 62], [-55, 52], [-66, 45], [-76, 38], [-81, 31], [-80, 25], [-82, 29], [-90, 30], [-97, 26], [-97, 21], [-88, 21], [-87, 15], [-83, 9], [-79, 8], [-86, 12], [-92, 15], [-105, 20], [-110, 24], [-115, 31], [-118, 34], [-124, 40], [-124, 48], [-130, 55], [-140, 60], [-152, 59], [-165, 60]],
    [[-55, 60], [-44, 60], [-20, 70], [-18, 80], [-40, 83], [-65, 79], [-60, 70]],
    [[-80, 9], [-72, 12], [-60, 10], [-50, 0], [-35, -6], [-39, -15], [-48, -26], [-58, -38], [-65, -42], [-68, -52], [-74, -52], [-73, -40], [-71, -18], [-76, -14], [-81, -5], [-79, 2]],
    [[-10, 36], [-9, 43], [-2, 44], [-5, 48], [2, 51], [8, 54], [8, 57], [5, 62], [15, 69], [28, 71], [40, 67], [60, 69], [70, 73], [80, 73], [100, 77], [115, 74], [140, 72], [160, 70], [180, 68], [180, 65], [170, 60], [162, 58], [156, 51], [142, 54], [140, 47], [130, 42], [122, 40], [121, 31], [118, 24], [110, 20], [108, 11], [104, 9], [100, 13], [98, 8], [103, 1], [100, 6], [97, 17], [92, 21], [88, 22], [80, 15], [77, 8], [72, 20], [67, 25], [58, 25], [59, 22], [52, 16], [44, 13], [39, 21], [35, 28], [34, 31], [36, 36], [28, 37], [26, 40], [23, 36], [20, 40], [19, 42], [13, 45], [12, 44], [16, 40], [16, 38], [10, 44], [3, 43], [0, 39], [-6, 36]],
    [[-5, 50], [1, 51], [2, 53], [-2, 56], [-3, 58.5], [-6, 58], [-5, 55], [-3, 54], [-5, 52]], [[-10, 52], [-6, 52], [-6, 55], [-8, 55]],
    [[-17, 21], [-13, 28], [-6, 36], [10, 37], [11, 33], [20, 31], [32, 31], [35, 28], [39, 20], [43, 12], [51, 12], [41, -2], [40, -15], [35, -24], [32, -29], [20, -35], [18, -30], [12, -17], [13, -6], [9, -1], [9, 4], [5, 6], [-8, 4], [-13, 8], [-17, 14]],
    [[44, -25], [49, -15], [50, -16], [47, -25]],
    [[114, -22], [122, -18], [130, -12], [137, -12], [142, -11], [146, -19], [153, -26], [150, -37], [141, -38], [135, -35], [130, -32], [115, -34]],
    [[172, -34], [178, -38], [174, -41], [167, -46], [170, -46], [174, -41]],
    [[130, 31], [140, 35], [142, 40], [141, 45], [140, 41], [132, 34]],
    [[95, 5], [106, -6], [104, -6], [95, 2]], [[109, 1], [117, 7], [119, 1], [116, -4], [110, -3]], [[131, -1], [141, -3], [150, -10], [141, -9]]
  ];
  function dedans(poly, x, y) {
    var c = false, n = poly.length;
    for (var i = 0; i < n; i++) {
      var x1 = poly[i][0], y1 = poly[i][1], x2 = poly[(i + 1) % n][0], y2 = poly[(i + 1) % n][1];
      if ((y1 > y) !== (y2 > y) && x < (x2 - x1) * (y - y1) / (y2 - y1) + x1) { c = !c; }
    }
    return c;
  }
  var pointsMonde = {};
  function pointsDuMonde(tel) {
    var cle = tel ? "t" : "d";
    if (pointsMonde[cle]) { return pointsMonde[cle]; }
    var s = 1000 / 360, st = tel ? 4.0 : 3.0, r = fixe((tel ? 1.15 : 0.75) * st, 2), o = [];
    for (var lat = 76 - st / 2; lat > -56; lat -= st) {
      for (var lon = -180 + st / 2; lon < 180; lon += st) {
        if (LANDS.some(function (p) { return dedans(p, lon, lat); })) {
          o.push('<circle cx="' + fixe((lon + 180) * s, 1) + '" cy="' + fixe((76 - lat) * s, 1) + '" r="' + r + '"/>');
        }
      }
    }
    pointsMonde[cle] = o.join("");
    return pointsMonde[cle];
  }
  // Fond des cartes zoomées : pays du fond /geo/monde.json (contours simplifiés, domaine public).
  // Gardé par cadre (le fond ne change pas) : un clic ou une relecture ne le recalcule pas. Chaque anneau
  // n'est essayé que pour les points de sa boîte (avant : tous les anneaux du cadre pour chaque point,
  // plus d'une seconde de calcul à chaque rendu d'une carte zoomée).
  var pointsZones = {};
  // Projection de Mercator (fond-carte.js) : points à pas constant sur la carte.
  function pointsZone(P) {
    var cle = P.geo + "," + P.H;
    if (pointsZones[cle] !== undefined) { return pointsZones[cle]; }
    var W = P.W, H = P.H, b = { w: P.b[0], s: P.b[1], e: P.b[2], n: P.b[3] }, o = [], pas = W / 110, anneaux = [];
    (geo.formes || []).forEach(function (f) {
      if (f.bb[2] < b.w || f.bb[0] > b.e || f.bb[3] < b.s || f.bb[1] > b.n) { return; }
      f.anneaux.forEach(function (a) {
        if (!a.bb) { a.bb = a.reduce(function (q, c) { return [Math.min(q[0], c[0]), Math.min(q[1], c[1]), Math.max(q[2], c[0]), Math.max(q[3], c[1])]; }, [180, 90, -180, -90]); }
        if (!(a.bb[2] < b.w || a.bb[0] > b.e || a.bb[3] < b.s || a.bb[1] > b.n)) { anneaux.push(a); }
      });
    });
    for (var y = pas / 2; y < H; y += pas) {
      var lat = P.lat(y);
      for (var x = pas / 2; x < W; x += pas) {
        var lon = P.lon(x);
        for (var i = 0; i < anneaux.length; i++) {
          var a = anneaux[i];
          if (lon >= a.bb[0] && lon <= a.bb[2] && lat >= a.bb[1] && lat <= a.bb[3] && dedans(a, lon, lat)) {
            o.push('<circle cx="' + fixe(x, 1) + '" cy="' + fixe(y, 1) + '" r="' + fixe(pas * 0.3, 2) + '"/>');
            break;
          }
        }
      }
    }
    pointsZones[cle] = o.join("");
    return pointsZones[cle];
  }

  // ------------------------------------------------------------------ fond de carte (pays)
  var geo = { pays: null, formes: null, demande: null };
  function chargerGeo() {
    if (geo.pays || geo.demande) { return geo.demande || Promise.resolve(); }
    geo.demande = fetch("/geo/monde.json", { credentials: "same-origin" }).then(function (r) { return r.ok ? r.json() : null; }).then(function (j) {
      var p = {}, f = [];
      ((j && j.features) || []).forEach(function (x) {
        var pr = x.properties || {}, g = x.geometry || {};
        if (typeof pr.id !== "string") { return; }
        p[pr.id] = { nom: pr.nom, en: pr.en, cont: pr.cont };
        var an = g.type === "Polygon" ? [g.coordinates[0]] : g.type === "MultiPolygon" ? g.coordinates.map(function (q) { return q[0]; }) : [];
        var bb = [180, 90, -180, -90];
        an.forEach(function (a) { a.forEach(function (c) { bb = [Math.min(bb[0], c[0]), Math.min(bb[1], c[1]), Math.max(bb[2], c[0]), Math.max(bb[3], c[1])]; }); });
        f.push({ id: pr.id, anneaux: an, bb: bb });
      });
      geo.pays = p; geo.formes = f;
    }).catch(function () { geo.demande = null; });
    return geo.demande;
  }

  // ------------------------------------------------------------------ état de la page
  var vueCarte = { niveau: null, cont: null, pays: null }; // 0 monde, 1 continent, 2 pays, 3 bases une à une ; null : choisi par la page (vueDepart)
  var ouvert = null;     // continent ouvert dans la liste (null : le plus grand)
  var recherche = "";
  var muet = false;      // dernière lecture sans réponse du hub (bandeau de la coquille)
  var direct = null;     // dernière mesure du WebSocket {kbps_in, kbps_out, sources, clients, caster_up}
  var recu = null;       // heure de la dernière lecture réussie

  function lire(api, chemin) {
    return api(chemin).then(function (v) { return { ok: true, v: v }; }, function (e) {
      if (e instanceof Vigie.Muet) { throw e; }
      return { ok: false, statut: e.statut, code: e.code };
    });
  }
  // Bases : un grand réseau (au-delà de 2 000 bases) les lit toutes, en colonnes (GET /api/v1/bases-compact,
  // propre au hub C) ; sinon, ou sur un hub qui ne connaît pas la route, les trois lectures d'origine.
  function chargerBases(L) {
    return L("/api/v1/bases-compact").then(function (c) {
      if (c.ok && c.v && c.v.grand === true) {
        var x = Vigie.basesCompactes(c.v);
        return [{ ok: true, v: x.live }, { ok: true, v: x.bases }, { ok: true, v: x.extras }];
      }
      return Promise.all([L("/api/v1/bases-live"), L("/api/v1/bases?limit=2000"), L("/api/v1/bases-extras")]);
    });
  }
  function charger(api) {
    var L = function (c) { return lire(api, c); }, B = chargerBases(L);
    var de = function (i) { return B.then(function (r) { return r[i]; }); };
    // Selon le compte : les offres pour le propriétaire des bases concernées ; les lectures du réseau entier
    // pour l'équipe et ses lecteurs (le hub les refuse à un propriétaire, ou y met les totaux de tout le hub) ;
    // les demandes d'appairage à qui peut y répondre.
    var equipe = false, proprio = false, admin = false;
    var compte = L("/api/v1/me").then(function (r) {
      var role = r.ok && r.v ? r.v.role : null;
      admin = role === "admin";
      equipe = admin || role === "operator";
      proprio = role === "owner";
    });
    var si = function (permis, chemin) { return compte.then(function () { return permis() ? L(chemin) : { ok: false, statut: 403 }; }); };
    var mien = function () { return proprio; }, reseau = function () { return !proprio; }, agit = function () { return equipe; };
    return Promise.all([si(reseau, "/api/v1/overview"), de(0), de(1), de(2),
      L("/api/v1/alerts?open=true&limit=200&codes=1"), L("/api/v1/ia-interne/causes"), si(agit, "/api/v1/pairing"), si(reseau, "/api/v1/stats/network/concurrent?hours=24"),
      si(reseau, "/api/v1/stats/network?hours=24"), si(reseau, "/api/v1/rovers/stats?hours=1"), si(reseau, "/api/v1/stats/availability?hours=24"),
      si(reseau, "/api/v1/caster/settings"), si(reseau, "/api/v1/host"), si(reseau, "/api/v1/host/redundancy"), si(reseau, "/api/v1/maintenance/windows"), chargerGeo(), si(mien, "/api/v1/update-offers?state=pending")])
      .then(function (r) {
        var of = r[16];
        muet = false; recu = new Date();
        return { equipe: equipe, proprio: proprio, admin: admin, ov: r[0], live: r[1], bases: r[2], extras: r[3], alertes: r[4], causes: r[5], appairage: r[6], simult: r[7], reseau: r[8],
          fixe: r[9], dispo: r[10], caster: r[11], hote: r[12], secours: r[13], maint: r[14], offres: of && of.ok && of.v && Array.isArray(of.v.offers) ? of.v.offers : null };
      }).catch(function (e) { if (e instanceof Vigie.Muet) { muet = true; } throw e; });
  }

  // Bases du hub (non archivées), avec leur état de diffusion, leur pays et leur continent.
  function modele(d) {
    var live = {}, ext = {}, cause = {};
    var lv = d.live.ok && d.live.v ? d.live.v : null;
    ((lv && lv.items) || []).forEach(function (x) { live[x.mountpoint] = x; });
    // Bases proxy absentes de la table des sources : ni dans les comptes, ni sur la carte, ni par zone.
    var abs = {};
    ((lv && lv.absentes_mp) || []).forEach(function (mp) { abs[mp] = true; });
    ((d.extras.ok && d.extras.v && d.extras.v.items) || []).forEach(function (x) { ext[x.mountpoint] = x; });
    // La cause trouvée par le hub, la même que sur « À faire » et sur la fiche de la base (docs/hub-c/ia-interne.md). Jamais
    // celle du message d'une alerte : écrite sans regarder les autres mesures, elle peut dire le contraire.
    ((d.causes.ok && d.causes.v && d.causes.v.items) || []).forEach(function (x) { cause[x.mountpoint] = x.causes; });
    var liste = ((d.bases.ok && d.bases.v && d.bases.v.items) || []).filter(function (b) { return b.state !== "archived" && !abs[b.mountpoint]; }).map(function (b) {
      var x = ext[b.mountpoint] || {}, l = live[b.mountpoint] || {};
      var cc = (x.country && x.country.id) || (typeof b.country === "string" && b.country.length === 3 ? b.country.toUpperCase() : null);
      var g = cc && geo.pays ? geo.pays[cc] : null;
      return { mp: b.mountpoint, nom: b.identifier || "", lat: num(b.lat), lon: num(b.lon), etat: b.state, live: l.live === undefined ? null : l.live,
        silence: num(l.silent_s), suivie: (b.origin || "local") === "local" && (b.state === "active" || b.state === "degraded"), vu: date(l.last_seen_at || b.last_seen_at), clients: num(b.clients_now) || 0, cc: cc,
        paysFr: g ? g.nom : (x.country && x.country.name) || cc, paysEn: g ? g.en : (x.country && x.country.name) || cc,
        cont: g ? g.cont : null, region: x.region && x.region.name ? x.region.name : null, causes: cause[b.mountpoint] || [], demo: b.demo === true };
    });
    return { liste: liste, lv: lv };
  }
  function contDe(b) { for (var i = 0; i < CONT.length; i++) { if (CONT[i][0] === b.cont) { return i; } } return CONT.length; }
  function nomCont(i, lg) { return i < CONT.length ? CONT[i][lg === "en" ? 2 : 1] : T[lg].autres; }
  function nomPays(b, lg) { return (lg === "en" ? b.paysEn : b.paysFr) || T[lg].sansPays; }
  function groupes(bases, cle) {
    var g = {}, ordre = [];
    bases.forEach(function (b) {
      var k = cle(b);
      if (!g[k]) { g[k] = { cle: k, bases: [], n: 0, mu: 0, va: 0, lat: 0, lon: 0, np: 0, lons: [] }; ordre.push(k); }
      var x = g[k];
      x.bases.push(b); x.n++;
      if (b.live === false) { x.mu++; }
      if (b.etat === "validation") { x.va++; }
      if (b.lat !== null && b.lon !== null) { x.lat += b.lat; x.lons.push(b.lon); x.np++; }
    });
    return ordre.map(function (k) { var x = g[k]; if (x.np) { x.lat /= x.np; x.lon = lonMoyenne(x.lons); } delete x.lons; return x; });
  }
  // Longitude du centre d'un groupe : moyenne de ses bases, juste aussi de part et d'autre de
  // l'antiméridien (179° et −179° donnent 180°, pas 0°). Les longitudes sont ramenées autour de leur
  // direction moyenne avant la moyenne ; sans passage de l'antiméridien, c'est la moyenne ordinaire.
  function lonMoyenne(lons) {
    var sx = 0, sy = 0, k = Math.PI / 180;
    lons.forEach(function (l) { sx += Math.cos(l * k); sy += Math.sin(l * k); });
    var ref = Math.hypot(sx, sy) > 1e-9 ? Math.atan2(sy, sx) / k : lons[0];
    var m = lons.reduce(function (t, l) { return t + (l - ref > 180 ? l - 360 : l - ref < -180 ? l + 360 : l); }, 0) / lons.length;
    return m > 180 ? m - 360 : m < -180 ? m + 360 : m;
  }
  function parCont(bases) {
    return groupes(bases, contDe).sort(function (a, b) { return a.cle - b.cle; });
  }
  function parPays(bases, lg) {
    return groupes(bases, function (b) { return b.cc || ""; }).sort(function (a, b) { return b.n - a.n || nomPays(a.bases[0], lg).localeCompare(nomPays(b.bases[0], lg)); });
  }

  // ------------------------------------------------------------------ 1. bandeau du réseau
  function bandeau(lg, d, m, tel) {
    var t = T[lg], ov = d.ov.ok && d.ov.v ? d.ov.v : {}, lv = m.lv;
    // Propriétaire : comptes faits sur ses seules bases (le hub ne lui rend que ses alertes et ses bases).
    var al = ov.alerts_open || {};
    if (d.proprio) { al = {}; ((d.alertes.ok && Array.isArray(d.alertes.v) && d.alertes.v) || []).forEach(function (a) { al[a.level] = (al[a.level] || 0) + 1; }); }
    var nAl = Object.keys(al).reduce(function (s, k) { return s + (Number(al[k]) || 0); }, 0);
    // Une base muette est à surveiller, même sans alerte ouverte : mêmes bases que l'alerte « aucune source
    // connectée » du hub (locale, active ou dégradée), sans recompter celles qui ont déjà leur alerte. Une
    // quarantaine, une validation en attente ou un relais que personne n'écoute n'en sont pas. Alertes ou
    // diffusion illisibles (caster qui ne répond pas) : « État inconnu », jamais « Rien à surveiller » en vert.
    var silence = lv ? num(lv.bases_silent) : null, lues = d.alertes.ok && Array.isArray(d.alertes.v) ? d.alertes.v : [], dites = {};
    lues.forEach(function (a) { if (a.mountpoint) { dites[a.mountpoint] = true; } });
    var tues = m.liste.filter(function (b) { return b.live === false && b.suivie; }), nTues = silence === null ? 0 : d.bases.ok ? tues.length : silence;
    var points = d.bases.ok && lues.length >= nAl ? nAl + (silence === null ? 0 : tues.filter(function (b) { return !dites[b.mp]; }).length) : Math.max(nAl, nTues);
    var inconnu = !points && (silence === null || num(lv.bases_live) === null || num(lv.bases_total) === null ||
      !(d.proprio ? d.alertes.ok && Array.isArray(d.alertes.v) : d.ov.ok && ov.alerts_open));
    var ton = Number(al.critical) ? "err" : points ? "warn" : inconnu ? "mut" : "ok";
    var so = ov.sessions_open || {}, rovers = !(d.proprio ? d.bases : d.ov).ok ? null : d.proprio ? m.liste.reduce(function (s, b) { return s + b.clients; }, 0) : num(so.client) || 0;
    var valid = d.proprio || !d.ov.ok ? d.bases.ok ? m.liste.filter(function (b) { return b.etat === "validation"; }).length : null : num((ov.bases_by_state || {}).validation) || 0;
    // Heure de la donnée la plus récente reçue d'une base en direct (horloge du hub), sinon celle de
    // la lecture ; une heure trop éloignée de la lecture (horloges décalées) n'est pas retenue.
    var der = null;
    ((lv && lv.items) || []).forEach(function (x) { var v = x.live ? date(x.last_seen_at) : null; if (v && (!der || v > der)) { der = v; } });
    var heure = recu ? hms(der && Math.abs(der - recu) < 6e5 ? der : recu) : "";
    // Hub sans aucune base : rien n'est surveillé, donc ni « rien à surveiller » ni couleur « tout va bien ».
    var neuf = !!lv && lv.bases_total === 0 && !nAl;
    var tete = '<div class="bilan-page" data-etat="' + (neuf || inconnu ? "" : ton === "ok" ? "ok" : "warn") + '">' + puce(neuf ? "mut" : ton, neuf ? (d.proprio ? t.aucuneMienne : t.aucuneBase) : inconnu ? t.etatInconnu : t.points(points)) +
      '<span style="display:inline-flex;align-items:center;gap:8px;font-family:' + MONO + ';font-size:12px;color:var(--mut)"><span class="live" aria-hidden="true" style="width:8px;height:8px;border-radius:50%;background:var(--ink2)"></span>' +
      (muet ? "" : t.direct) + heure + "</span></div>";
    var gauche;
    if (!lv || lv.bases_total === 0 || lv.bases_live === null || lv.bases_live === undefined) {
      gauche = tete + (lv && lv.bases_total === 0 ? vide(lg, "rien", d.proprio ? t.vide.bandeauMienne : (d.equipe ? t.vide.premier : "") + t.vide.bandeau, d.equipe ? "relier" : "") : vide(lg, "inconnu", t.vide.bandeauInconnu, "reessayer"));
    } else {
      var muettes = m.liste.filter(function (b) { return b.live === false; }), longues = muettes.filter(function (b) { return b.silence !== null && b.silence > 7 * 3600; }).length;
      gauche = tete + '<h1 class="h1" style="margin:0;font-family:' + DISP + ';font-weight:600;letter-spacing:-.02em;line-height:1.05">' + (d.proprio ? t.titreMien : t.titre)(nb(lv.bases_live, lg), nb(lv.bases_total, lg), lv.bases_live) + "</h1>" +
        '<p style="margin:0;font-size:16px;line-height:1.6;color:var(--ink2);max-width:46em">' + (rovers === null ? t.roversNd : (d.proprio ? t.roversMiens : t.rovers)(rovers)) + t.muettes(lv.bases_silent, longues) + (d.proprio ? t.validerMien : t.valider)(valid) + "</p>" +
        (lv.bases_silent || valid && !d.proprio ? '<div style="display:flex;gap:10px;flex-wrap:wrap">' + (lv.bases_silent ? bouton(t.voirMuettes(lv.bases_silent), I.arrow, nTues ? "var(--warn)" : "", "", A.hero, "#muettes") : "") +
          (valid && !d.proprio ? bouton(t.aValider(valid), "", "", "", A.hero, "bases-moderation.html") : "") + "</div>" : "");
    }
    if (silence !== null && d.bases.ok && silence > nTues) {
      gauche += '<p data-hors-alerte style="margin:0;font-size:14px;line-height:1.6;color:var(--mut)">' + t.horsAlerte(silence - nTues) + "</p>";
    }
    // Entrées absentes de la table des sources (propre au hub C) : dites à part, hors des comptes.
    var nAbs = lv && typeof lv.absentes === "number" ? lv.absentes : 0;
    if (nAbs > 0) {
      gauche += '<p style="margin:0;font-size:14px;line-height:1.6;color:var(--mut)">' + t.absentes(nb(nAbs, lg)) +
        ' <a href="bases.html#absentes" style="color:var(--ink2);text-decoration:underline;text-underline-offset:3px">' + t.voirAbsentes + "</a></p>";
    }
    gauche = '<div class="c12" style="display:flex;flex-direction:column;gap:14px;min-width:0">' + gauche + "</div>";
    // Chiffres clés
    var sm = d.simult.ok && d.simult.v ? d.simult.v : null, pj = sm && sm.peak_today ? sm.peak_today : null;
    var fx = d.fixe.ok && d.fixe.v ? num(d.fixe.v.fix_pct) : null;
    var dp = d.dispo.ok && d.dispo.v ? d.dispo.v : null;
    var kpis = '<div class="c12" style="display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:10px;min-width:0">' +
      kpi(d.proprio ? t.basesMiennes : t.basesActives, lv && lv.bases_live !== null ? nb(lv.bases_live, lg) : "—", lv ? t.sur(nb(lv.bases_total, lg)) : "", lv && lv.bases_silent !== null ? t.sousActives(lv.bases_silent, valid === null ? "—" : valid) : t.nd) +
      (d.proprio ? kpi(t.roversCo, d.bases.ok ? nb(rovers, lg) : "—", t.enCeMoment, t.surMesBases) + "</div>" :
      kpi(t.roversCo, d.ov.ok ? nb(rovers, lg) : "—", t.enCeMoment, pj ? t.picJour(picA(pj, lg)) : t.picJourInconnu) +
      kpi(t.sessionsFixees, fx === null ? "—" : nb(fx, lg, 1), "%", t.sousFixees) +
      kpi(t.dispo, dp && dp.enabled && num(dp.pct) !== null ? nb(dp.pct, lg, 2) : "—", "%", dp && !dp.enabled ? t.vide.eteint : t.sousDispo) + "</div>");
    var bord = ton === "err" ? "var(--err)" : ton === "mut" || neuf ? "var(--mut)" : ton === "warn" ? "var(--warn)" : "var(--ok)";
    return '<section class="p c5 accueil-apercu" style="border-color:color-mix(in srgb,' + bord + ' 40%,transparent)"><div class="g">' + gauche + kpis +
      "</div>" + (d.proprio ? "" : '<div style="margin-top:20px">' + bande(lg, d) + "</div>") + "</section>";
  }
  function kpi(lib, val, unite, sous) {
    return '<div class="base-mesure" style="display:flex;flex-direction:column;gap:6px;padding:14px 16px;border-radius:12px;background:var(--p2);min-width:0"><span style="font-size:12.5px;color:var(--mut)">' + lib +
      '</span><div style="display:flex;align-items:baseline;gap:6px;flex-wrap:wrap"><span class="kpi" style="font-family:' + MONO + ';font-weight:500;letter-spacing:-.02em;color:var(--ink);line-height:1">' + val +
      '</span><span style="font-size:13px;color:var(--ink2)">' + unite + '</span></div><span style="font-size:12px;color:var(--mut)">' + sous + "</span></div>";
  }
  // Bases actives par quart d'heure sur 24 heures (collecte « disponibilite », éteinte par défaut).
  function bande(lg, d) {
    var t = T[lg], dp = d.dispo.ok && d.dispo.v ? d.dispo.v : null;
    if (!d.dispo.ok) { return vide(lg, "inconnu", t.vide.lecture, "reessayer"); }
    if (!dp.enabled) { return vide(lg, "eteint", t.vide.dispoEteinte, "donnees"); }
    var maintenant = Date.now(), q = Math.floor(maintenant / 9e5) * 9e5, debut = q - 95 * 9e5, par = {};
    (dp.slots || []).forEach(function (s) { var a = date(s.at); if (a) { par[Math.floor(a.getTime() / 9e5) * 9e5] = s; } });
    if (!Object.keys(par).length) { return vide(lg, "rien", t.vide.bandeau); }
    var seg = [], creux = null;
    for (var i = 0; i < 96; i++) {
      var s = par[debut + i * 9e5], tot = s ? num(s.total) || 0 : 0, act = s ? num(s.active) || 0 : 0;
      var k = !s || !tot ? "mut" : act >= tot ? "ok" : act * 2 >= tot ? "warn" : "err";
      if (tot && (creux === null || act / tot < creux.r)) { creux = { r: act / tot, i: i }; }
      var cls = ({ warn: "hw", err: "he" }[k] || "") + (i === 95 ? " now" : "");
      var fond = k === "mut" ? "var(--line)" : "var(--" + k + ")";
      seg.push('<div class="' + cls + '" style="flex:1 1 0;height:' + (k === "warn" || k === "err" ? 26 : 18) + "px;border-radius:2px;background:" + fond + ";opacity:" + (k === "warn" || k === "err" ? "1" : "0.55") + '"></div>');
    }
    var texte = t.bandeTexte;
    if (creux && creux.r < 1) {
      var h = new Date(debut + creux.i * 9e5), en = maint(d, h.getTime());
      texte = texte.replace(/\.$/, "") + "." + t.creux(hm(h), jours(h) === 1) + (en ? t.maintenance : "") + ".";
    }
    return '<div role="img" aria-label="' + t.bandeAria + '" style="display:flex;align-items:flex-end;gap:2px;height:28px">' + seg.join("") + "</div>" +
      '<div style="display:flex;justify-content:space-between;gap:10px;font-family:' + MONO + ';font-size:11.5px;color:var(--mut);margin-top:8px"><span>' +
      (jours(new Date(debut)) === 1 ? t.hier : "") + hm(new Date(debut)) + "</span><span>" + t.maintenant + "</span></div>" +
      '<p style="margin:6px 0 0;font-size:13px;color:var(--ink2)">' + texte + "</p>";
  }
  // Une fenêtre de maintenance déclarée (et non annulée) couvre-t-elle cet instant ?
  function maint(d, ms) {
    var w = d.maint.ok && d.maint.v && Array.isArray(d.maint.v.windows) ? d.maint.v.windows : [];
    return w.some(function (f) { var a = date(f.start), b = date(f.end); return !f.cancelled_at && a && b && a.getTime() <= ms && ms < b.getTime(); });
  }

  // ------------------------------------------------------------------ 2. carte du réseau
  // Rond d'un groupe (dessin de la coquille, Vigie.rond) : rayon borné (30 au plus, même pour 1 348 bases),
  // sans marque ni animation ; son étiquette (data-amas-etiq) n'est écrite que si elle ne chevauche rien.
  function rond(cx, cy, n, mu, k, etiq, ancre) {
    var R = Vigie.rayon(n) * k, o = [Vigie.rond(cx, cy, n, mu, R, k)];
    if (etiq) {
      var p = ancre === "start" ? [cx + R + 10, cy + 5] : [cx, cy + R + 18];
      o.push('<text data-amas-etiq x="' + fixe(p[0], 1) + '" y="' + fixe(p[1], 1) + '" text-anchor="' + ancre + '" font-family="Verdana,Geneva,DejaVu Sans,sans-serif" font-size="13" font-weight="500"' +
        // Sur le fond de carte, qui écrit aussi le nom des pays : liseré plein, pour que l'étiquette reste lisible.
        (VigieFond.actif() ? ' stroke-width="18" stroke-linejoin="round" paint-order="stroke" style="fill:var(--ink);stroke:var(--p)"' : ' style="fill:var(--ink2)"') + ">" + etiq + "</text>");
    }
    return o.join("");
  }
  // Attributs d'un repère pour le regroupement de la coquille (data-amas) : point, rayon, bases, muettes.
  function amasDe(cx, cy, r, n, mu, nom) {
    return ' data-amas-x="' + fixe(cx, 1) + '" data-amas-y="' + fixe(cy, 1) + '" data-amas-r="' + fixe(r, 1) + '" data-amas-n="' + n + '" data-amas-mu="' + mu + '"' + (nom ? ' data-amas-nom="' + nom + '"' : "");
  }
  function carteMonde(lg, m, tel) {
    var t = T[lg], s = 1000 / 360, k = tel ? 1.6 : 1, o = [];
    // Fond OpenFreeMap allumé : même vue du monde, en Mercator, posée sur le vrai fond.
    var P = VigieFond.actif() ? VigieFond.projection([-180, -56, 180, 76], 1000) : null, H = P ? P.H : 367;
    o.push('<svg role="img" aria-label="' + t.carteAria + '" data-amas="' + k + '"' + (P ? P.geo : "") + ' viewBox="0 0 1000 ' + H + '" style="' + (P ? VigieFond.surFond() : "") + 'width:100%;height:auto;display:block"><rect width="1000" height="' + H + '" rx="10" style="fill:' + (P ? "none" : "var(--p2)") + '"/>');
    if (!P) { o.push('<g fill="var(--ink2)" opacity=".28">' + pointsDuMonde(tel) + "</g>"); }
    parCont(m.liste).forEach(function (g) {
      if (g.cle >= CONT.length) { return; }
      // Repère au centre des bases du continent (deux bases en Île-de-France : près de Paris, pas en
      // Allemagne au centre de l'Europe) ; le centre du continent seulement si aucune n'a de position.
      var c = CONT[g.cle], pos = g.np ? [g.lon, Math.max(-52, Math.min(72, g.lat))] : tel && c[0] === "Africa" ? [20, -2] : c[3];
      A.cercles.push(g.cle);
      if (g.n === 1) { A.seules[g.cle] = g.bases[0].mp; }
      var cx = P ? P.X(pos[0]) : (pos[0] + 180) * s, cy = P ? P.Y(pos[1]) : (76 - pos[1]) * s;
      o.push('<g class="mk"' + amasDe(cx, cy, Vigie.rayon(g.n) * k, g.n, g.mu) + ">" + rond(cx, cy, g.n, g.mu, k, tel ? "" : esc(t.etiquette(nomCont(g.cle, lg), g.mu)), !g.np && c[0] === "Europe" ? "start" : "middle") + "</g>");
    });
    o.push("</svg>");
    return o.join("");
  }
  // Partie principale d'un pays (fond /geo/monde.json) : son plus grand morceau et les îles à moins de
  // 2,5° (la Corse pour la France). Une base plus loin de la partie principale de son pays (outre-mer)
  // n'élargit pas le cadre d'un continent ou d'un pays : elle est comptée sous la carte.
  var MARGE = 2.5, principales = {};
  function principale(cc) {
    if (!cc || !geo.formes) { return null; }
    if (principales[cc] !== undefined) { return principales[cc]; }
    var f = null;
    geo.formes.forEach(function (x) { if (x.id === cc) { f = x; } });
    var bbs = (f ? f.anneaux : []).map(function (a) {
      return a.reduce(function (b, c) { return [Math.min(b[0], c[0]), Math.min(b[1], c[1]), Math.max(b[2], c[0]), Math.max(b[3], c[1])]; }, [180, 90, -180, -90]);
    }).sort(function (x, y) { return (y[2] - y[0]) * (y[3] - y[1]) - (x[2] - x[0]) * (x[3] - x[1]); });
    var m = bbs[0] ? bbs[0].slice() : null;
    if (m) {
      bbs.slice(1).forEach(function (q) {
        if (q[0] < bbs[0][2] + MARGE && q[2] > bbs[0][0] - MARGE && q[1] < bbs[0][3] + MARGE && q[3] > bbs[0][1] - MARGE) {
          m = [Math.min(m[0], q[0]), Math.min(m[1], q[1]), Math.max(m[2], q[2]), Math.max(m[3], q[3])];
        }
      });
    }
    principales[cc] = m;
    return m;
  }
  function presDuPays(b) {
    var m = principale(b.cc);
    return !m || (b.lon > m[0] - MARGE && b.lon < m[2] + MARGE && b.lat > m[1] - MARGE && b.lat < m[3] + MARGE);
  }
  function horsCarte(bases) { return bases.filter(function (b) { return b.lat !== null && b.lon !== null && !presDuPays(b); }).length; }
  // Cadre d'une zone : boîte des bases (outre-mer à part), élargie à 8° au moins et aux proportions de la carte.
  function cadre(bases) {
    var p = bases.filter(function (b) { return b.lat !== null && b.lon !== null; });
    var proches = p.filter(presDuPays);
    if (proches.length) { p = proches; }
    if (!p.length) { return null; }
    var w = Math.min.apply(null, p.map(function (b) { return b.lon; })), e = Math.max.apply(null, p.map(function (b) { return b.lon; }));
    var so = Math.min.apply(null, p.map(function (b) { return b.lat; })), n = Math.max.apply(null, p.map(function (b) { return b.lat; }));
    // Carte plus haute qu'avant (0,6 de la largeur au lieu de 0,42) : la zone y prend plus de place.
    var cl = (w + e) / 2, ca = (so + n) / 2, dl = Math.max(8, (e - w) * 1.15), da = Math.max(dl * 0.6, (n - so) * 1.15);
    dl = Math.max(dl, da / 0.6);
    return { w: cl - dl / 2, e: cl + dl / 2, s: ca - da / 2, n: ca + da / 2 };
  }
  // Vue d'un pays : le pays entier (sa partie principale), agrandi si une base en dépasse ; les très grands
  // pays (plus de 25° de large) gardent le cadre serré sur leurs bases.
  var PAYS_LARGE = 25;
  function cadrePays(bases) {
    var p = bases.length ? principale(bases[0].cc) : null;
    if (!p || p[2] - p[0] > PAYS_LARGE) { return cadre(bases); }
    var o = { w: p[0] - 0.4, s: p[1] - 0.3, e: p[2] + 0.4, n: p[3] + 0.3 };
    bases.filter(function (b) { return b.lat !== null && b.lon !== null && presDuPays(b); }).forEach(function (b) {
      o.w = Math.min(o.w, b.lon - 0.4); o.e = Math.max(o.e, b.lon + 0.4); o.s = Math.min(o.s, b.lat - 0.3); o.n = Math.max(o.n, b.lat + 0.3);
    });
    return o;
  }
  // Vue de départ : le monde ; si toutes les bases placées sont dans un seul pays, ce pays (bases une à
  // une jusqu'à 60, par région au-delà). Une base sans position n'est sur aucune carte : elle ne compte
  // pas (avant, une seule base sans position renvoyait tout le réseau à la vue « Monde », à trois clics
  // de la moindre base). Dès que l'utilisateur choisit une vue, la sienne est gardée.
  function placees(m) { return m.liste.filter(function (b) { return b.lat !== null && b.lon !== null; }); }
  function vueDepart(m) {
    var p = placees(m), cc = p.length ? p[0].cc : null;
    if (!cc || !principale(cc) || !p.every(function (b) { return b.cc === cc; })) { return 0; }
    return p.length <= 60 ? 3 : 2;
  }
  function carteZone(lg, bases, niveau, nom, tel) {
    var t = T[lg], b = cadre(bases);
    if (!b) { return vide(lg, "inconnu", t.vide.carteInconnu); }
    if (niveau >= 2) { b = cadrePays(bases); }
    // Projection de Mercator (fond-carte.js) : la carte peut se poser sur le fond OpenFreeMap (réglage
    // allumé) ; hauteur entre 0,5 et 0,8 fois la largeur.
    var P = VigieFond.projection([b.w, b.s, b.e, b.n], 1000, 0.5, 0.8), W = P.W, H = P.H, k = tel ? 1.6 : 1, reel = VigieFond.actif();
    var X = P.X, Y = P.Y;
    var o = ['<svg role="img" aria-label="' + esc(t.carteZoomAria(nom)) + '" data-amas="' + k + '"' + P.geo + (niveau === 3 ? ' data-etiq-zoom="' + VigieFond.zoomNoms(P).toFixed(2) + '"' : "") + ' viewBox="0 0 ' + W + " " + H +
      '" style="' + VigieFond.surFond() + 'width:100%;height:auto;display:block"><rect width="' + W + '" height="' + H + '" rx="10" style="fill:' + (reel ? "none" : "var(--p2)") + '"/>'];
    if (!reel) { o.push('<g fill="var(--ink2)" opacity=".28">' + pointsZone(P) + "</g>"); }
    if (niveau === 3) {
      bases.forEach(function (x) {
        if (x.lat === null || x.lon === null || !presDuPays(x)) { return; }
        var cx = X(x.lon), cy = Y(x.lat), nom = esc(x.mp + (x.nom ? " · " + x.nom : "")), titre = "<title>" + nom + "</title>";
        var at = ' class="mk" data-base="' + esc(x.mp) + '" data-etiq="' + esc(x.mp) + '"' + amasDe(cx, cy, 6 * k, 1, x.live === false ? 1 : 0, nom) + ' style="cursor:pointer">' + titre;
        if (x.live === false) {
          o.push("<g" + at + '<rect x="' + fixe(cx - 5 * k, 1) + '" y="' + fixe(cy - 5 * k, 1) + '" width="' + fixe(10 * k, 1) + '" height="' + fixe(10 * k, 1) + '" class="he" stroke-width="1.5" style="fill:var(--err);stroke:var(--bg)"/></g>');
        } else if (x.etat === "validation") {
          o.push("<g" + at + '<path d="M' + fixe(cx, 1) + " " + fixe(cy - 6.5 * k, 1) + "l" + fixe(6 * k, 1) + " " + fixe(10.5 * k, 1) + "h" + fixe(-12 * k, 1) + 'z" stroke-width="1.2" style="fill:var(--warn);stroke:var(--bg)"/></g>');
        } else {
          o.push("<g" + at + '<circle cx="' + fixe(cx, 1) + '" cy="' + fixe(cy, 1) + '" r="' + fixe(4.2 * k, 1) + '" stroke-width="1.2" style="fill:var(--ok);stroke:var(--bg)"/></g>');
        }
      });
    } else {
      var proches = bases.filter(presDuPays);
      var gs = niveau === 1 ? parPays(proches, lg) : groupes(proches, function (x) { return x.region || ""; });
      // Groupes qui se toucheraient : réunis en une pastille par la coquille (data-amas), séparés au zoom ;
      // étiquettes écrites seulement là où elles ne chevauchent rien.
      gs.forEach(function (g) {
        if (!g.np) { return; }
        var nom2 = niveau === 1 ? nomPays(g.bases[0], lg) : (g.cle || t.sansRegion), txt = esc(t.etiquette(nom2, g.mu)), cx = X(g.lon), cy = Y(g.lat);
        o.push('<g class="mk" data-groupe="' + esc(g.cle) + '"' + (g.n === 1 ? ' data-seule="' + esc(g.bases[0].mp) + '"' : "") + amasDe(cx, cy, Vigie.rayon(g.n) * k, g.n, g.mu, esc(nom2)) + ' style="cursor:pointer"><title>' + txt + "</title>" + rond(cx, cy, g.n, g.mu, k, tel ? "" : txt, "middle") + "</g>");
      });
    }
    o.push("</svg>");
    return o.join("");
  }
  function legende(lg, niveau, hors) {
    var t = T[lg];
    var it = function (svg, x) { return '<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="16" height="16" viewBox="-8 -8 16 16">' + svg + "</svg>" + x + "</span>"; };
    var groupe = it('<circle r="6" fill="none" stroke-width="2.5" style="stroke:var(--ok)"/>', t.legGroupe) + it('<circle r="6" fill="none" stroke-width="2.5" style="stroke:var(--ok)"/><path d="M0 -6A6 6 0 0 1 6 0" fill="none" stroke-width="3" style="stroke:var(--err)"/>', t.legMuettes);
    var l = niveau === 3 ? it('<circle r="4.5" style="fill:var(--ok)"/>', t.legActive) + it('<rect x="-5" y="-5" width="10" height="10" class="he" style="fill:var(--err)"/>', t.legMuette) + it('<path d="M0 -6l6 10.5h-12z" style="fill:var(--warn)"/>', t.legValid) + groupe
      : groupe;
    return '<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:12px">' + l + "</div>" +
      (hors ? '<p data-hors style="margin:10px 0 0;font-size:13px;line-height:1.5;color:var(--ink2)">' + esc(t.horsCarte(nb(hors, lg), hors)) + "</p>" : "") +
      '<p style="margin:10px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t.explication + "</p>";
  }
  // Chemin : Monde › continent › pays › bases une à une (le plus grand continent et son plus grand pays tant qu'aucun n'est choisi).
  function chemin(m) {
    var cs = parCont(m.liste).filter(function (g) { return g.cle < CONT.length; });
    // Le plus grand : d'abord par bases placées (une zone sans aucune position n'a pas de carte), puis par bases.
    var grand = function (l) { return l.slice().sort(function (a, b) { return b.np - a.np || b.n - a.n; })[0]; };
    var c = vueCarte.cont !== null ? vueCarte.cont : cs.length ? grand(cs).cle : null;
    var dansC = m.liste.filter(function (b) { return contDe(b) === c; });
    var ps = parPays(dansC, "fr");
    var p = vueCarte.pays !== null && dansC.some(function (b) { return (b.cc || "") === vueCarte.pays; }) ? vueCarte.pays : ps.length ? (ps[0].np ? ps[0] : grand(ps)).cle : null;
    return { cont: c, pays: p, basesC: dansC, basesP: dansC.filter(function (b) { return (b.cc || "") === p; }) };
  }
  function carte(lg, m, tel) {
    var t = T[lg], ch = chemin(m), niv = ch.cont === null ? 0 : vueCarte.niveau === null ? vueDepart(m) : vueCarte.niveau;
    if (!m.liste.length) { return card(I.pin, t.carte, t.vue(t.monde), vide(lg, "rien", t.vide.carte), "c7"); }
    var noms = [t.monde, ch.cont !== null ? nomCont(ch.cont, lg) : "", ch.pays !== null && ch.basesP.length ? nomPays(ch.basesP[0], lg) : "", t.uneAUne];
    var miettes = [];
    noms.forEach(function (x, i) {
      if (!x) { return; }
      if (miettes.length) { miettes.push('<span aria-hidden="true" style="color:var(--mut)">›</span>'); }
      var on = i === niv;
      A.miettes.push(i);
      miettes.push('<a href="#"' + (on ? ' aria-current="true"' : "") + ' style="display:inline-flex;align-items:center;min-height:36px;padding:0 12px;border-radius:999px;border:1px solid;font-size:13px;font-weight:500;' +
        (on ? "background:var(--ink);color:var(--bg);border-color:var(--ink)" : "color:var(--ink2);border-color:var(--line)") + '">' + esc(x) + "</a>");
    });
    var svg = niv === 0 ? carteMonde(lg, m, tel) : niv === 1 ? carteZone(lg, ch.basesC, 1, noms[1], tel) : carteZone(lg, ch.basesP, niv, noms[2], tel);
    // Molette, pincement, glisser et boutons de zoom (coquille.js) ; zoom gardé par niveau et zone.
    if (svg.indexOf("<svg") === 0) {
      svg = '<div data-zoom-cadre style="position:relative">' + (niv === 0 && !VigieFond.actif() ? "" : VigieFond.place()) + svg.replace("<svg ", '<svg data-zoom="accueil|' + niv + "|" + esc(noms[niv === 0 ? 0 : niv === 1 ? 1 : 2]) + "|" + (tel ? 1 : 0) + '" ') +
        Vigie.zoomBoutons(lg) + "</div>";
    }
    // Rovers connectés par zone (clients du caster sur les bases de chaque continent).
    var rz = parCont(m.liste).map(function (g) { return { n: g.bases.reduce(function (s, b) { return s + b.clients; }, 0), nom: nomCont(g.cle, lg) }; });
    var tot = rz.reduce(function (s, x) { return s + x.n; }, 0), mx = Math.max.apply(null, rz.map(function (x) { return x.n; }).concat([0]));
    var cellules = rz.map(function (x) {
      return '<div style="display:flex;flex-direction:column;gap:6px;min-width:0"><span style="font-size:12.5px;color:var(--mut);white-space:nowrap;overflow:hidden;text-overflow:ellipsis">' + esc(x.nom) +
        '</span><span style="font-family:' + MONO + ';font-size:17px;font-weight:500">' + nb(x.n, lg) + '</span><span aria-hidden="true" style="height:4px;border-radius:2px;background:var(--line)"><span class="grow" style="display:block;height:4px;border-radius:2px;width:' +
        fixe(mx ? x.n / mx * 100 : 0, 0) + '%;background:var(--E)"></span></span></div>';
    }).join("");
    var rov = '<div style="margin-top:18px;padding-top:16px;border-top:1px solid var(--line)"><div style="font-size:13px;font-weight:600;margin-bottom:12px">' + t.roversZone +
      '<span style="font-weight:400;color:var(--mut)">' + t.enTout(nb(tot, lg)) + '</span></div><div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(110px,1fr));gap:14px 18px">' + cellules + "</div></div>";
    var vue = niv === 0 ? t.monde : niv === 1 ? noms[1] : noms[2];
    return card(I.pin, t.carte, esc(t.vue(vue)), '<nav aria-label="' + t.niveau + '" style="display:flex;align-items:center;gap:6px;flex-wrap:wrap;margin-bottom:14px">' + miettes.join("") + "</nav>" +
      svg + legende(lg, niv, niv === 0 ? 0 : horsCarte(niv === 1 ? ch.basesC : ch.basesP)) + rov, "c7");
  }

  // ------------------------------------------------------------------ 3. bases par zone
  function drapeaux(g, grand) {
    var o = "";
    if (grand) {
      if (g.mu) { o += '<span style="display:inline-flex;align-items:center;gap:5px;font-family:' + MONO + ';font-size:12px;color:var(--errt)"><span class="he" style="width:9px;height:9px;background:var(--err)"></span>' + g.mu + "</span>"; }
      if (g.va) { o += '<span style="display:inline-flex;align-items:center;gap:5px;font-family:' + MONO + ';font-size:12px;color:var(--warnt)">▲ ' + g.va + "</span>"; }
    } else {
      if (g.mu) { o += '<span style="font-family:' + MONO + ';font-size:12px;color:var(--errt)">■ ' + g.mu + "</span>"; }
      if (g.va) { o += '<span style="font-family:' + MONO + ';font-size:12px;color:var(--warnt)">▲ ' + g.va + "</span>"; }
    }
    return o;
  }
  // Exemple de recherche tiré des vraies bases : la plus suivie (point de montage, lieu), puis la plus suivie d'un autre pays.
  function exemple(m, lg) {
    var l = m.liste.slice().sort(function (a, b) { return b.clients - a.clients || (a.mp < b.mp ? -1 : 1); });
    if (!l.length) { return T[lg].exemple; }
    var a = l[0], b = null;
    for (var i = 1; i < l.length && !b; i++) { if (l[i].cc !== a.cc && (l[i].nom || l[i].cc)) { b = l[i]; } }
    var o = [a.mp];
    if (a.nom) { o.push(a.nom); }
    if (b) { o.push(b.nom || nomPays(b, lg)); }
    return o.join(", ") + "…";
  }
  function zones(lg, m) {
    var t = T[lg], rows = [], cs = parCont(m.liste);
    var tete = '<label for="zq" style="display:block;font-size:12.5px;color:var(--mut);margin-bottom:6px">' + t.chercher + '</label><div style="display:flex;align-items:center;gap:8px;min-height:44px;padding:0 12px;border-radius:10px;border:1px solid var(--line);background:var(--p2);margin-bottom:14px">' +
      ico(16, "var(--mut)", "1.7", I.search) + '<input id="zq" placeholder="' + esc(exemple(m, lg)) + '"' + (recherche ? ' value="' + esc(recherche) + '"' : "") + ' style="flex:1;min-width:0;border:0;background:transparent;color:var(--ink);font:14px Verdana,Geneva,\'DejaVu Sans\',sans-serif;outline:none"></div>';
    if (!m.liste.length) { return card(I.antenna, t.parZone, "0", vide(lg, "rien", t.vide.carte), "c12"); }
    var pied;
    if (recherche.trim()) {
      var q = recherche.trim().toLowerCase();
      var tr = m.liste.filter(function (b) {
        return [b.mp, b.nom, b.paysFr, b.paysEn, b.region].some(function (x) { return x && String(x).toLowerCase().indexOf(q) >= 0; });
      });
      tr.slice(0, 30).forEach(function (b) {
        // Vrai lien vers la fiche (clavier, clic du milieu, nouvel onglet).
        rows.push('<a href="base.html#' + encodeURIComponent(b.mp) + '" style="display:flex;align-items:center;gap:10px;min-height:36px;padding:0 4px;border-top:1px solid color-mix(in srgb,var(--line) 60%,transparent);color:var(--ink2)"><span style="flex:1;font-size:14px"><span style="font-family:' +
          MONO + ';font-weight:600;color:var(--ink)">' + esc(b.mp) + "</span> " + esc(b.nom || nomPays(b, lg)) + "</span>" + drapeaux({ mu: b.live === false ? 1 : 0, va: b.etat === "validation" ? 1 : 0 }, false) + "</a>");
      });
      if (!tr.length) { rows.push('<p style="margin:0;padding:12px 4px;border-top:1px solid var(--line);font-size:13.5px;color:var(--ink2)">' + t.aucunResultat + "</p>"); }
      pied = '<div style="display:flex;justify-content:space-between;padding:12px 4px 0;border-top:1px solid var(--line);font-size:13px;color:var(--mut)"><span>' + t.resultats(tr.length) + '</span><span style="font-family:' + MONO + ';color:var(--ink)">' + nb(tr.length, lg) + "</span></div>";
    } else {
      var grand = cs.slice().sort(function (a, b) { return b.n - a.n; })[0];
      var ouv = ouvert !== null ? ouvert : grand ? grand.cle : null;
      cs.forEach(function (g) {
        var on = g.cle === ouv;
        A.zones.push({ cont: g.cle, ouvert: on });
        rows.push('<a href="#" aria-expanded="' + (on ? "true" : "false") + '" style="display:flex;align-items:center;gap:10px;min-height:42px;padding:0 4px;border-top:1px solid var(--line);color:var(--ink)"><span aria-hidden="true" style="color:var(--mut);width:12px;display:inline-block;transform:rotate(' +
          (on ? 90 : 0) + 'deg)">›</span><span style="flex:1;font-size:14.5px;font-weight:600">' + esc(nomCont(g.cle, lg)) + "</span>" + drapeaux(g, true) + '<span style="font-family:' + MONO + ';font-size:14px;min-width:30px;text-align:right">' + nb(g.n, lg) + "</span></a>");
        if (on) {
          parPays(g.bases, lg).forEach(function (p) {
            A.zones.push({ cont: g.cle, pays: p.cle });
            rows.push('<a href="#" style="display:flex;align-items:center;gap:10px;min-height:36px;padding:0 4px 0 26px;border-top:1px solid color-mix(in srgb,var(--line) 60%,transparent);color:var(--ink2)"><span style="flex:1;font-size:14px">' +
              esc(nomPays(p.bases[0], lg)) + "</span>" + drapeaux(p, false) + '<span style="font-family:' + MONO + ';font-size:13.5px;min-width:30px;text-align:right">' + nb(p.n, lg) + "</span></a>");
          });
        }
      });
      var nc = cs.filter(function (g) { return g.cle < CONT.length; }).length, np = parPays(m.liste, lg).filter(function (p) { return p.cle; }).length;
      pied = '<div style="display:flex;justify-content:space-between;padding:12px 4px 0;border-top:1px solid var(--line);font-size:13px;color:var(--mut)"><span>' + t.total(nc, np) + '</span><span style="font-family:' + MONO + ';color:var(--ink)">' + nb(m.liste.length, lg) + "</span></div>";
    }
    var leg = '<div style="display:flex;gap:14px;font-size:12px;color:var(--mut);margin-top:10px"><span><span style="color:var(--errt)">■</span>' + t.legM + '</span><span><span style="color:var(--warnt)">▲</span>' + t.legV + "</span></div>";
    return card(I.antenna, t.parZone, nb(m.liste.length, lg), tete + rows.join("") + pied + leg, "c12");
  }

  // ------------------------------------------------------------------ 4. alertes
  function alertes(lg, d) {
    var t = T[lg];
    if (!d.alertes.ok || !Array.isArray(d.alertes.v)) { return card(I.bell, t.alertes, "—", vide(lg, "inconnu", t.vide.lecture, "reessayer"), "c4"); }
    // Par importance (critique, avertissement, information), puis la plus récente d'abord.
    var RANG = { critical: 0, warning: 1, info: 2 }, rang = function (a) { return RANG[a.level] === undefined ? 3 : RANG[a.level]; };
    var ouv = function (a) { var o = date(a.opened_at); return o ? o.getTime() : 0; };
    var l = d.alertes.v.slice().sort(function (a, b) { return rang(a) - rang(b) || ouv(b) - ouv(a); }), corps = l.slice(0, 3).map(function (a) {
      var ton = a.level === "critical" ? "err" : a.level === "warning" ? "warn" : "info";
      var col = ton === "info" ? "var(--ink2)" : TON[ton][0], colt = ton === "info" ? "var(--ink2)" : TON[ton][1];
      var src = esc(t.sources[a.source] || a.source || "") + (a.mountpoint ? " · " + lienBase(a.mountpoint, lg, "display:inline-block;padding:6px 0") : "");
      var o = date(a.opened_at);
      return '<div style="display:flex;gap:12px;padding:14px 0;border-top:1px solid var(--line)"><span style="color:' + colt + ';display:flex;padding-top:2px">' + ico(18, col, "1.9", ton === "err" ? I.stop : ton === "info" ? I.info : I.warn) +
        '</span><div style="flex:1;min-width:0"><div style="display:flex;justify-content:space-between;gap:10px;flex-wrap:wrap"><span style="font-weight:600;font-size:14.5px">' + esc(msg(a.message, a.msg_code, a.params, lg)) +
        '</span><span style="font-family:' + MONO + ';font-size:12px;color:var(--mut)">' + (o ? depuis(o, lg) : "") + '</span></div><div style="font-size:13.5px;color:var(--ink2);line-height:1.5">' + src + "</div></div></div>";
    }).join("");
    if (!l.length) { corps = vide(lg, "rien", t.vide.alertes); }
    return card(I.bell, t.alertes, t.enCours(nb(l.length, lg)), corps + (l.length ? versAFaire(lg) : "") + '<div style="margin-top:12px">' + bouton(t.toutes, I.arrow, "", "", A.boutons, "alertes.html") + "</div>", "c4");
  }

  // ------------------------------------------------------------------ 5. bases muettes
  // La cause d'une base muette, ce qui manque quand le hub hésite, et ses autres pannes.
  function causeDe(b, d, lg) {
    var t = T[lg], C = window.VigieCauses, l = b.causes.filter(C.aDire);
    if (!l.length) { return b.demo ? "—" : d.causes.ok ? t.sansCause : t.causesInconnues; }
    var c = l[0], m = c.certitude === "tres_probable" ? [] : C.manques(c, lg);
    var dit = (C.nommee(c) ? c.certitude === "tres_probable" ? t.tresProbable : t.possible : "") + C.titre(c, lg);
    return "<div>" + esc(dit.charAt(0).toUpperCase() + dit.slice(1)) + "</div>" +
      (m.length ? '<div style="font-size:12.5px;color:var(--mut)">' + esc(t.manque + m.join(" ; ")) + ".</div>" : "") +
      l.slice(1).map(function (x) { return '<div style="font-size:12.5px;color:var(--mut)">' + esc(C.aussi(lg, x) + C.deux(lg) + C.titre(x, lg)) + "</div>"; }).join("");
  }
  // Les mêmes pannes, rangées et expliquées en entier.
  function versAFaire(lg) {
    return '<p class="vers-a-faire" style="margin:12px 0 0;font-size:13.5px"><a href="a-faire.html" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px;display:inline-flex;align-items:center;min-height:44px">' + T[lg].versAFaire + "</a></p>";
  }
  function muettes(lg, d, m, tel) {
    var t = T[lg];
    if (!m.lv || m.lv.bases_silent === null || m.lv.bases_silent === undefined) {
      return card(I.stop, t.basesMuettes, "—", vide(lg, m.lv && m.lv.bases_total === 0 ? "rien" : "inconnu", m.lv && m.lv.bases_total === 0 ? t.vide.muettes : t.vide.muettesInconnu, m.lv && m.lv.bases_total === 0 ? "" : "reessayer"), "c8");
    }
    var l = m.liste.filter(function (b) { return b.live === false; }).sort(function (a, b) { return contDe(a) - contDe(b) || (a.mp < b.mp ? -1 : a.mp > b.mp ? 1 : 0); });
    if (!l.length) { return card(I.stop, t.basesMuettes, "0", vide(lg, "rien", t.vide.muettes), "c8"); }
    var lieu = function (b) { return esc([b.nom, b.cc ? nomPays(b, lg) : ""].filter(Boolean).join(" · ") || "—"); };
    // Grand réseau : les MUETTES_MAX premières seulement, les autres dans Bases (filtre « Muettes »).
    var toutes = l.length, suite = "";
    if (toutes > MUETTES_MAX) {
      l = l.slice(0, MUETTES_MAX);
      suite = '<p style="margin:12px 0 0;font-size:13.5px;color:var(--ink2)">' + t.muettesSuite(nb(MUETTES_MAX, lg), nb(toutes, lg)) + "</p>" +
        '<div style="margin-top:10px"><a href="bases.html?zone=monde&amp;diffusion=muette" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 18px;border-radius:10px;border:1px solid var(--line);font-size:14px;font-weight:600;color:var(--ink)">' +
        ico(16, "currentColor", "2", I.arrow) + t.voirMuettes(toutes) + "</a></div>";
    }
    var corps;
    if (!tel) {
      corps = '<div class="tbl"><table style="min-width:720px"><thead><tr>' + t.colonnes.map(function (c) { return "<th>" + c + "</th>"; }).join("") + "</tr></thead><tbody>" +
        l.map(function (b) {
          return '<tr><td class="m">' + lienBase(b.mp, lg, "display:inline-flex;align-items:center;min-height:44px;font-weight:600") + "</td><td>" + lieu(b) + '</td><td class="m">' + (b.vu ? quand(b.vu, lg) : t.jamais) + '</td><td class="m">' + (b.silence !== null ? duree(b.silence, lg) : "—") +
            '</td><td style="white-space:normal;min-width:240px;line-height:1.45">' + causeDe(b, d, lg) + "</td></tr>";
        }).join("") + "</tbody></table></div>";
    } else {
      corps = l.map(function (b) {
        return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><div style="display:flex;justify-content:space-between;gap:10px"><span><span style="font-family:' + MONO + ';font-weight:600">' + lienBase(b.mp, lg, "display:inline-flex;align-items:center;min-height:44px") +
          '</span> <span style="color:var(--ink2)">' + lieu(b) + '</span></span><span style="font-family:' + MONO + ';font-size:13px;color:var(--errt)">' + (b.silence !== null ? duree(b.silence, lg) : "—") + "</span></div>" +
          '<div style="font-size:13.5px;color:var(--ink2);line-height:1.45">' + causeDe(b, d, lg) + '</div><span style="font-size:12px;color:var(--mut)">' + t.dernier + '<span style="font-family:' + MONO + '">' + (b.vu ? quand(b.vu, lg) : t.jamais) + "</span></span></div>";
      }).join("");
    }
    return card(I.stop, t.basesMuettes, nb(toutes, lg), corps + suite, "c8");
  }

  // ------------------------------------------------------------------ 6. rovers connectés (24 heures)
  function joli(max) {
    if (max <= 0) { return 10; }
    var p = Math.pow(10, Math.floor(Math.log10(max)));
    var c = [1, 2, 2.5, 5, 10].map(function (x) { return x * p; }).filter(function (x) { return x >= max; });
    return c[0];
  }
  // Chaque rupture démarre un nouveau tracé. Un point sans voisin reste visible.
  function tracer(pts, debut, X, Y, couleur, motif) {
    var trait = [], points = [];
    pts.forEach(function (p, i) {
      var seul = !i || debut(p, pts[i - 1]);
      var x = fixe(X(p), 1), y = fixe(Y(p), 1);
      trait.push((seul ? "M" : "L") + x + " " + y);
      if (seul && (i === pts.length - 1 || debut(pts[i + 1], p))) {
        points.push('<path data-isole d="M' + x + ' ' + y + 'h0" stroke-linecap="round" stroke-width="6" vector-effect="non-scaling-stroke" style="stroke:' + couleur + '"/>');
      }
    });
    return '<path d="' + trait.join(" ") + '" fill="none" stroke-width="2.2" stroke-dasharray="' + motif +
      '" vector-effect="non-scaling-stroke" style="stroke:' + couleur + '"/>' + points.join("");
  }
  function rovers(lg, d) {
    var t = T[lg], sm = d.simult.ok && d.simult.v ? d.simult.v : null;
    if (!sm) { return card(I.user, t.roversTitre, t.h24, vide(lg, "inconnu", t.vide.roversInconnu, "reessayer"), "c6"); }
    // La route omet les minutes sans relevé. Seul un zéro fourni compte comme zéro.
    var fin = Math.floor(Date.now() / 60000) * 60000, deb = fin - 864e5;
    var v = new Array(288).fill(null), pts = [];
    (sm.clients_by_minute || []).forEach(function (p) {
      var at = p && date(p.at), x = p && p.clients;
      if (!at || !Number.isSafeInteger(x) || x < 0 || at.getTime() <= deb || at.getTime() > fin) { return; }
      var i = Math.ceil((at.getTime() - deb) / 3e5) - 1;
      if (v[i] === null || x > v[i]) { v[i] = x; }
    });
    v.forEach(function (x, i) { if (x !== null) { pts.push({ i: i, v: x }); } });
    if (!pts.length) { return card(I.user, t.roversTitre, t.h24, vide(lg, "rien", t.vide.rovers), "c6"); }
    var hi = joli(Math.max.apply(null, pts.map(function (p) { return p.v; }))), H = 170;
    var trace = tracer(pts, function (p, avant) { return p.i !== avant.i + 1; },
      function (p) { return (p.i + 0.5) / 288 * 1000; },
      function (p) { return H - 10 - p.v / hi * (H - 20); }, "var(--E)", "");
    var svg = '<svg role="img" aria-label="' + t.courbeAria + '" viewBox="0 0 1000 170" preserveAspectRatio="none" class="draw" style="width:100%;height:170px;display:block">' +
      [0, 0.5, 1].map(function (f) { return '<path d="M0 ' + fixe(10 + f * (H - 20), 1) + 'H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'; }).join("") +
      trace + "</svg>";
    var lab = [0, 1, 2, 3].map(function (k) { var x = new Date(deb + k * 6 * 36e5); return (k === 0 && jours(x) === 1 ? t.hier : "") + hm(x); }).concat([hm(new Date())]);
    var ov = d.ov.ok && d.ov.v ? d.ov.v : null, so = ov && ov.sessions_open ? ov.sessions_open : {};
    var rs = d.reseau.ok && d.reseau.v ? d.reseau.v : null, minuit = new Date(); minuit.setHours(0, 0, 0, 0);
    var jour = rs ? (rs.sessions || []).reduce(function (s, x) { var h = date(x.hour); return s + (h && h >= minuit ? Number(x.clients) || 0 : 0); }, 0) : null;
    var stat = function (k, x) { return '<div style="display:flex;flex-direction:column;gap:4px"><span style="font-size:12.5px;color:var(--mut)">' + k + '</span><span style="font-family:' + MONO + ';font-size:17px;font-weight:500">' + x + "</span></div>"; };
    var corps = '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px"><span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke-width="2.5" stroke-dasharray="" style="stroke:var(--E)"/></svg>' +
      (lg === "en" ? "5-minute peaks" : "Pics par tranche de 5 min") + '</span><span style="font-size:13px;color:var(--ink2)">' +
      pts.length + (lg === "en" ? " / 288 intervals with readings" : " / 288 tranches renseignées") + "</span></div>" +
      '<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:4px 0;min-width:22px;text-align:right">' +
      [hi, hi / 2, 0].map(function (y) { return "<span>" + nb(y, lg, y % 1 ? 1 : 0) + "</span>"; }).join("") + '</div><div style="flex:1;min-width:0">' + svg + "</div></div>" +
      '<div style="display:flex;justify-content:space-between;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:6px 0 0 30px">' + lab.map(function (x) { return "<span>" + x + "</span>"; }).join("") + "</div>" +
      '<div style="display:flex;gap:28px;flex-wrap:wrap;margin-top:14px">' + stat(t.maint, ov ? nb(num(so.client) || 0, lg) : "—") +
      stat(t.pic, sm.peak ? picA(sm.peak, lg) : "—") + stat(t.sessionsJour, jour === null ? "—" : nb(jour, lg)) + "</div>";
    corps += '<p style="font-size:13px;line-height:1.45;color:var(--mut);margin:12px 0 0">' +
      (lg === "en" ? "Peak of the summed minute maxima per mountpoint. Gaps mean no readings." :
        "Pic de la somme des maxima par point de montage, relevés chaque minute. Les blancs indiquent une absence de relevé.") + "</p>";
    return card(I.user, t.roversTitre, t.h24, corps, "c6");
  }

  // ------------------------------------------------------------------ 7. appairages en attente
  function appairages(lg, d) {
    var t = T[lg];
    if (!d.appairage.ok || !d.appairage.v) { return card(I.hub, t.appairages, "—", vide(lg, "inconnu", t.vide.lecture, "reessayer"), "c6"); }
    var l = (d.appairage.v.requests || []).filter(function (r) { return r.state === "pending"; });
    var corps = l.slice(0, 5).map(function (r) {
      var mp = (r.proposed || [])[0] || "—", c = date(r.created_at);
      return '<div style="display:flex;align-items:center;gap:12px;padding:12px 0;border-top:1px solid var(--line)"><span style="font-family:' + MONO + ';font-weight:600;font-size:14px;min-width:52px">' + esc(mp) +
        '</span><div style="flex:1;min-width:0"><div style="font-size:14px">' + esc(r.name || t.sansNom) + '</div><div style="font-size:12.5px;color:var(--mut)">' +
        esc(((r.receivers || []).length ? r.receivers.join(", ") : t.recepteurInconnu) + (c ? t.recue + quand(c, lg) : "")) +
        '</div></div></div>';
    }).join("");
    if (!l.length) { corps = vide(lg, "rien", t.vide.appairages); }
    return card(I.hub, t.appairages, nb(l.length, lg), corps + (l.length ? '<div style="margin-top:12px">' + bouton(t.comparer, I.ok, "", "", A.boutons, "appairages.html") + "</div>" : ""), "c6");
  }

  // ------------------------------------------------------------------ 8. caster
  function lienDiagnostic(page, texte) {
    return '<a href="' + page + '" style="display:inline-flex;align-items:center;min-height:44px;color:var(--ink);text-decoration:underline;text-underline-offset:3px">' + texte + "</a>";
  }
  function caster(lg, d, m) {
    var t = T[lg], ov = d.ov.ok && d.ov.v ? d.ov.v : null, so = ov && ov.sessions_open ? ov.sessions_open : {};
    var up = m.lv ? m.lv.caster_up : null;
    var cs = d.caster.ok && d.caster.v ? d.caster.v : null, ports = [];
    ((cs && cs.ports) || []).forEach(function (p) {
      if ((p.role === "ntrip" || p.role === "public") && num(p.port) !== null) {
        var x = p.port + (p.tls ? " (TLS)" : "");
        if (ports.indexOf(x) < 0) { ports.push(x); }
      }
    });
    var st = cs ? date(cs.sourcetable_at) : null;
    var corps = kv(t.sessions, ov ? t.sessionsVal(nb(num(so.client) || 0, lg), nb((num(so.source) || 0) + (num(so.source_fetcher) || 0), lg)) : "—") +
      kv(t.debitSortant, direct && direct.caster_up ? debit(direct.kbps_out, lg) : "—") +
      kv(t.ports, ports.length ? ports.join(" · ") : "—") +
      kv(t.sourcetable, st ? (jours(st) <= 0 ? t.regeneree(hm(st)) : t.regenereeLe(quand(st, lg))) : "—") + kv(t.refus, t.nd) + lienDiagnostic("sessions.html", t.voirSessions);
    return card(I.cast, t.caster, up === true ? t.enService : up === false ? t.injoignable : "—", corps, "c6");
  }

  // ------------------------------------------------------------------ 9. serveur et secours
  function serveur(lg, d) {
    var t = T[lg], h = d.hote.ok && d.hote.v ? d.hote.v : null, l = h && h.last ? h.last : null;
    var pc = function (v, w, e) {
      var x = num(v);
      return x === null ? ["—", ""] : [nb(x, lg) + " %", x >= e ? "var(--errt)" : x >= w ? "var(--warnt)" : ""];
    };
    var cpu = pc(l && l.cpu_pct, 70, 90), mem = pc(l && l.mem_used_pct, 80, 92), dsk = pc(l && l.disk_used_pct, 80, 90);
    var rd = d.secours.ok && d.secours.v ? d.secours.v : null, sec, secCol = "";
    if (!rd) { sec = "—"; } else if (rd.state === "recent" && rd.report && rd.report.hub) {
      var hub = rd.report.hub, lag = num(hub.replication_lag_seconds);
      if (hub.role === "standby" && !hub.authority_revoked) { sec = lag === null ? t.roles.standby : t.pret(nb(lag, lg, 1)); secCol = "var(--okt)"; } else { sec = t.roles[hub.authority_revoked ? "blocked" : hub.role] || t.roles.blocked; }
    } else { sec = t.redondance[rd.state] || t.redondance.unavailable; secCol = rd.state === "unconfigured" ? "var(--mut)" : "var(--warnt)"; }
    var bk = h && h.state && h.state.inventory ? h.state.inventory.backup : undefined, sv, svCol = "";
    if (!h) { sv = "—"; } else if (!bk) { sv = h.agent_configured ? t.nd : t.agentAbsent; svCol = "var(--mut)"; } else if (bk.configured !== true) { sv = t.sauvNonConfig; svCol = "var(--warnt)"; } else if (bk.ok !== true) { sv = t.sauvEchec; svCol = "var(--errt)"; } else {
      var at = date(bk.at_utc);
      sv = !at ? "—" : jours(at) <= 0 && at.getHours() < 6 ? t.cetteNuit + hm(at) : quand(at, lg);
      if (at && Date.now() - at.getTime() > 48 * 36e5) { svCol = "var(--warnt)"; }
    }
    var sauvegarde = d.admin ? '<a href="sauvegarde.html" style="color:inherit;text-decoration:underline">' + t.sauvegarde + "</a>" : t.sauvegarde;
    return card(I.chip, t.serveur, "", kv(t.cpu, cpu[0], cpu[1]) + kv(t.mem, mem[0], mem[1]) + kv(t.disque, dsk[0], dsk[1]) + kv(t.secours, esc(sec), secCol) + kv(sauvegarde, esc(sv), svCol) +
      lienDiagnostic("serveur.html#services", t.voirServices), "c6");
  }

  // ------------------------------------------------------------------ 10. sous les panneaux de base
  // Fonctions ajoutées, au design Vigie : débits en direct et leur
  // courbe des 10 dernières minutes (WebSocket), contrôle qualité, trafic sur 24 heures,
  // transformations actives (chacune mène à sa page ; l'acquittement des alertes reste à la page Alertes).
  var mesures = [];      // mesures du WebSocket des 10 dernières minutes {t, e, s} (kbit/s)
  function lien(page) { return page; }
  function courbeDebit(lg) {
    var t = T[lg], fin = Date.now(), deb = fin - 6e5, H = 120;
    var pts = mesures.filter(function (m) { return m.t >= deb; });
    if (!pts.length) { return '<p style="margin:0;font-size:13.5px;color:var(--mut)">' + t.attenteDirect + "</p>"; }
    var hi = joli(Math.max.apply(null, pts.map(function (m) { return Math.max(m.e, m.s); })));
    var trace = function (k, couleur, motif) {
      return tracer(pts, function (p, avant) { return p.rupture || p.t - avant.t >= 10000; },
        function (p) { return (p.t - deb) / 6e5 * 1000; },
        function (p) { return H - 8 - p[k] / hi * (H - 16); }, couleur, motif);
    };
    var serie = function (nom, coul, tirets) {
      return '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke-width="2.5" stroke-dasharray="' + tirets + '" style="stroke:' + coul + '"/></svg>' + nom + "</span>";
    };
    return '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:10px">' + serie(t.debitEntrant, "var(--G)", "") + serie(t.debitSortant, "var(--E)", "6 4") + "</div>" +
      '<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:2px 0;min-width:64px;text-align:right">' +
      [hi, 0].map(function (y) { return "<span>" + debit(y, lg) + "</span>"; }).join("") + '</div><div style="flex:1;min-width:0">' +
      '<svg role="img" aria-label="' + t.courbeDebit + '" viewBox="0 0 1000 ' + H + '" preserveAspectRatio="none" style="width:100%;height:' + H + 'px;display:block">' +
      [0, 1].map(function (f) { return '<path d="M0 ' + fixe(8 + f * (H - 16), 1) + 'H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'; }).join("") +
      trace("e", "var(--G)", "") + trace("s", "var(--E)", "6 4") + "</svg></div></div>" +
      '<div style="display:flex;justify-content:space-between;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:6px 0 0 72px"><span>' + hm(new Date(deb)) + "</span><span>" + hm(new Date(fin)) + "</span></div>" +
      '<p style="font-size:13px;line-height:1.4;color:var(--mut);margin:10px 0 0">' +
      (lg === "en" ? "Last reading at " : "Dernier relevé à ") + hms(new Date(pts[pts.length - 1].t)) +
      (lg === "en" ? " · Gaps indicate missing readings." : " · Un blanc signale une absence de relevé.") + "</p>";
  }
  function corpsDirect(lg) {
    var t = T[lg], up = direct && direct.caster_up;
    return '<div style="display:flex;gap:28px;flex-wrap:wrap;margin-bottom:14px">' +
      [[t.debitEntrant, up ? debit(direct.kbps_in, lg) : "—", t.entrant], [t.debitSortant, up ? debit(direct.kbps_out, lg) : "—", t.sortant]].map(function (x) {
        return '<div style="display:flex;flex-direction:column;gap:4px"><span style="font-size:12.5px;color:var(--mut)">' + x[0] + '</span><span style="font-family:' + MONO + ';font-size:22px;font-weight:500">' + x[1] +
          '</span><span style="font-size:12.5px;color:var(--mut)">' + x[2] + "</span></div>";
      }).join("") + "</div>" + courbeDebit(lg);
  }
  // Mises à jour proposées au propriétaire (partie ajoutée) : une ligne par base, lien
  // vers la fiche de la base (Mises à jour), où il accepte ou refuse. Rien si aucune n'attend.
  function offresPanneau(lg, d) {
    var t = T[lg], l = d.offres || [];
    if (!l.length) { return ""; }
    return card(I.bell, t.offres, esc(t.offresN(nb(l.length, lg))), l.map(function (o) {
      var mp = String(o.mountpoint || ""), dp = date(o.proposed_at);
      var href = "base.html#" + encodeURIComponent(mp) + "/maj";
      return '<div style="padding:9px 0;border-top:1px solid var(--line)"><div style="font-size:14px;font-weight:600">' + esc(t.offre(mp, o.release ? o.release.version : "—")) +
        '</div><div style="font-size:13px;color:var(--ink2);line-height:1.6">' + esc(t.offrePar(o.proposed_by, dp ? quand(dp, lg) : "")) + (o.note ? " — « " + esc(o.note) + " »" : "") +
        '</div><a class="va" href="' + esc(href) + '">' + ico(16, "currentColor", "1.7", I.arrow) + "<span>" + t.repondre + "</span></a></div>";
    }).join(""), "c12");
  }
  function enDirectPanneau(lg) {
    return card(I.cast, T[lg].enDirectTitre, T[lg].dixMin, '<div data-direct="1">' + corpsDirect(lg) + "</div>", "c12");
  }
  function tuile(icone, titre, val, sous, lib, page) {
    return card(icone, titre, "", '<div style="font-family:' + MONO + ';font-size:26px;font-weight:500;margin-bottom:6px">' + val + "</div>" +
      sous.map(function (x) { return '<div style="font-size:13px;color:var(--ink2);line-height:1.6">' + x + "</div>"; }).join("") +
      '<a class="va" href="' + esc(lien(page)) + '">' + ico(16, "currentColor", "1.7", I.arrow) + "<span>" + lib + "</span></a>", "c4");
  }
  function indicateurs(lg, d) {
    var t = T[lg], ov = d.ov.ok && d.ov.v ? d.ov.v : null, tr = ov && ov.traffic_24h ? ov.traffic_24h : null;
    var qm = ov ? num(ov.qc_monitored) : null, qs = ov ? num(ov.qc_score_avg) : null, tf = ov ? num(ov.transforms) : null;
    return tuile(I.ok, t.qc, qm === null ? "—" : nb(qm, lg) + ' <span style="font-size:14px;color:var(--mut)">' + t.qcSuivies(qm) + "</span>",
        [t.qcScore + " : " + (qs === null ? "—" : nb(qs, lg))], t.voirQc, "signal.html") +
      tuile(I.user, t.trafic, tr ? octets(num(tr.tx_bytes), lg) : "—", [t.envoye, t.recuSources + " : " + (tr ? octets(num(tr.rx_bytes), lg) : "—")], t.voirStats, "statistiques.html") +
      tuile(I.reglage, t.transfos, tf === null ? "—" : nb(tf, lg), [t.transfosSous], t.voirTransfos, "transformations.html");
  }

  // ------------------------------------------------------------------ page
  // Actions des liens et boutons, dans l'ordre du balisage (aucun attribut ajouté au balisage de base).
  var A = null;
  var rendueTel = null;  // mise en page (téléphone ou non) du dernier rendu
  function contenu(lg, d) {
    A = { hero: [], miettes: [], cercles: [], seules: {}, zones: [], boutons: [] };
    var m = modele(d), tel = telephone();
    rendueTel = tel;
    // dans leur propre grille, enfant direct de main, derrière le seul commentaire vigie:ajouts.
    return '<div class="g">' + bandeau(lg, d, m, tel) + carte(lg, m, tel) + zones(lg, m) + alertes(lg, d) + muettes(lg, d, m, tel) +
      (d.proprio ? "" : rovers(lg, d) + (d.equipe ? appairages(lg, d) : "") + caster(lg, d, m) + serveur(lg, d)) + "</div>" +
      '<!-- vigie:ajouts --><div class="g">' + offresPanneau(lg, d) + (d.proprio ? "" : enDirectPanneau(lg) + indicateurs(lg, d)) + "</div>";
  }
  // Toutes les pages sont des pages Vigie (aucun lien ne sort des pages Vigie).
  function aller(page) {
    location.assign(page);
  }
  function brancher(main, d, outils) {
    var g = main && main.querySelector(".g");
    if (!g || !A) { return; }
    var sections = Array.prototype.filter.call(g.children, function (x) { return x.tagName === "SECTION"; });
    // Propriétés on… (rendu partiel de la coquille : les éléments inchangés sont gardés d'un rendu à
    // l'autre ; un nouveau branchement remplace l'ancien, et ceux qui n'ont plus d'action sont vidés).
    g.querySelectorAll("a, button, svg *").forEach(function (el) { if (el.onclick) { el.onclick = null; } });
    var clic = function (el, f) { if (el) { el.onclick = function (ev) { ev.preventDefault(); f(); }; } };
    // Fiche d'une base : page Vigie base.html#MP.
    var base = function (mp) { location.assign("base.html#" + encodeURIComponent(mp)); };
    // Hub muet (bandeau de la coquille) : la lecture affichée n'est plus « en direct », son heure reste.
    // La coquille peut réécrire la page avant que ce script n'apprenne l'échec : on le lit dans la page.
    if (main.querySelector(".offbar")) {
      muet = true;
      var vif = sections[0] ? sections[0].querySelector(".live") : null, txt = vif ? vif.nextSibling : null, pre = T[document.documentElement.lang === "en" ? "en" : "fr"].direct;
      if (txt && txt.nodeType === 3 && txt.nodeValue.indexOf(pre) === 0) { txt.nodeValue = txt.nodeValue.slice(pre.length); }
    }
    // Bandeau : bases muettes, bases à valider.
    var bh = sections[0] ? sections[0].querySelectorAll("button") : [];
    // « Voir les bases muettes » mène au panneau « Bases muettes » de cette page.
    var versMuettes = function () {
      var s = sections[4], h = s && s.querySelector("h2");
      if (!h) { return; }
      h.setAttribute("tabindex", "-1");
      s.scrollIntoView({ block: "start" });
      h.focus({ preventScroll: true });
    };
    A.hero.forEach(function (p, i) { clic(bh[i], function () { if (p === "#muettes") { versMuettes(); } else { aller(p); } }); });
    // Carte : chemin, groupes du monde, groupes et bases des cartes zoomées.
    var carteS = sections[1];
    if (carteS) {
      var mi = carteS.querySelectorAll("nav a");
      A.miettes.forEach(function (n, i) { clic(mi[i], function () { vueCarte.niveau = n; outils.rendre(); }); });
      var svg = carteS.querySelector("nav + [data-zoom-cadre] > svg, nav + svg");
      if (svg && A.cercles.length) {
        var cercles = svg.querySelectorAll('circle[style="fill:var(--p);stroke:var(--ok)"]');
        A.cercles.forEach(function (c, i) {
          if (!cercles[i]) { return; }
          // Le cercle, son arc, sa marque, son nombre et son étiquette : tout le groupe répond au clic.
          // Groupe d'une seule base : sa fiche, tout de suite (deux clics au plus pour atteindre une base).
          var zoom = function () { if (A.seules[c]) { base(A.seules[c]); return; } vueCarte = { niveau: 1, cont: c, pays: null }; ouvert = c; outils.rendre(); };
          for (var el = cercles[i]; el && (el === cercles[i] || el.tagName.toLowerCase() !== "circle"); el = el.nextElementSibling) { el.onclick = zoom; }
        });
      }
      if (svg) {
        svg.querySelectorAll("g[data-groupe]").forEach(function (x) {
          x.onclick = function () {
            if (x.hasAttribute("data-seule")) { base(x.getAttribute("data-seule")); return; }
            if (vueCarte.niveau === 1) { vueCarte.pays = x.getAttribute("data-groupe"); vueCarte.niveau = 2; } else { vueCarte.niveau = 3; }
            outils.rendre();
          };
        });
        svg.querySelectorAll("g[data-base]").forEach(function (x) { x.onclick = function () { base(x.getAttribute("data-base")); }; });
      }
    }
    // Bases par zone : continent (ouvre et zoome), pays (zoome), base trouvée (sa fiche).
    var zs = sections[2] ? sections[2].querySelectorAll('a[href="#"]') : [];
    A.zones.forEach(function (z, i) {
      clic(zs[i], function () {
        if (z.pays !== undefined) { if (z.cont < CONT.length) { vueCarte = { niveau: 2, cont: z.cont, pays: z.pays }; } } else {
          ouvert = z.ouvert ? -1 : z.cont;
          if (z.cont < CONT.length) { vueCarte = { niveau: z.ouvert ? 0 : 1, cont: z.cont, pays: null }; }
        }
        outils.rendre();
      });
    });
    // Toutes les alertes, voir les demandes : les boutons en bas de panneau, dans l'ordre.
    var autres = sections.slice(3).map(function (x) { return x ? x.querySelector(":scope > div:last-child > button") : null; }).filter(Boolean);
    A.boutons.forEach(function (p, i) { clic(autres[i], function () { aller(p); }); });
    var zq = main.querySelector("#zq");
    if (zq) {
      zq.oninput = function () { recherche = zq.value; outils.rendre(); };
      // Après chaque frappe, la page est réécrite et la coquille rend le curseur au champ : il revient en fin de texte.
      var fin = function () { zq.setSelectionRange(zq.value.length, zq.value.length); };
      zq.onfocus = fin;
      if (document.activeElement === zq) { fin(); }
    }
  }
  // Débits en direct (WebSocket du hub, une mesure toutes les 5 s) : écrits à leur place sans
  // récrire la page.
  function ecrireDirect() {
    var vis = document.querySelector("[data-lang]:not([hidden]) main");
    if (!vis) { return; }
    var lg = document.documentElement.lang === "en" ? "en" : "fr", t = T[lg];
    vis.querySelectorAll("section.p > div > span:first-child").forEach(function (s) {
      var v = s.nextElementSibling;
      if (!v) { return; }
      if (s.textContent === t.debitSortant) { v.textContent = direct && direct.caster_up ? debit(direct.kbps_out, lg) : "—"; }
    });
    var dd = vis.querySelector("[data-direct]");
    if (dd) { dd.innerHTML = corpsDirect(lg); }
  }
  var ws = null, wsEssais = 0, interrompu = false, dernierDirect = null;
  function enDirect() {
    try {
      var u = new URL("/api/v1/ws", location.href);
      u.protocol = u.protocol.replace("http", "ws"); // même hôte : ws, ou wss derrière HTTPS
      ws = new WebSocket(u.href);
    } catch (e) { return; }
    ws.onopen = function () { wsEssais = 0; };
    ws.onmessage = function (m) {
      var ev = null;
      try { ev = JSON.parse(m.data); } catch (e) { return; }
      if (ev && ev.type === "live") {
        var now = Date.now(), e = num(ev.kbps_in), so = num(ev.kbps_out);
        var instant = date(ev.at), t = instant ? instant.getTime() : now;
        // Les chiffres et la courbe doivent décrire le même échantillon.
        if (instant && dernierDirect !== null && t <= dernierDirect) { return; }
        dernierDirect = instant ? t : null;
        // Horloge du navigateur écartée de celle du hub : heure de réception, sinon la fenêtre de
        // 10 minutes (heure du navigateur) serait vide ou décalée.
        if (Math.abs(now - t) > 60000) { t = now; }
        direct = ev;
        var dernier = mesures[mesures.length - 1];
        // Le hub publie un échantillon de 5 s. Ignorer les doublons et les
        // mesures hors ordre. Un ancien serveur peut omettre l'horodatage.
        if (ev.caster_up && e !== null && so !== null && e >= 0 && so >= 0) {
          if (!dernier || t > dernier.t) {
            mesures.push({ t: t, e: e, s: so, rupture: interrompu });
            interrompu = false;
          }
        } else { interrompu = true; }
        mesures = mesures.filter(function (x) { return x.t >= now - 6e5; });
        ecrireDirect();
      }
    };
    ws.onclose = function () { direct = null; dernierDirect = null; interrompu = true; ecrireDirect(); wsEssais++; setTimeout(enDirect, Math.min(30000, 1000 * Math.pow(2, Math.min(wsEssais, 5)))); };
  }
  // Passage ordinateur ↔ téléphone : la page est réécrite une fois la largeur posée (150 ms), et
  // seulement si la mise en page change vraiment (un aller-retour de largeur ne réécrit rien).
  var largeurMinuterie = null;
  window.matchMedia("(min-width: 900px)").addEventListener("change", function () {
    clearTimeout(largeurMinuterie);
    largeurMinuterie = setTimeout(function () { if (telephone() !== rendueTel) { document.dispatchEvent(new CustomEvent("vigie:accueil-largeur")); } }, 150);
  });

  var outilsPage = null;
  Vigie.page({ demo: true,
    onglet: "accueil.html",
    sous: "accueil.html",
    titre: { fr: "Accueil", en: "Home" },
    // Rendu partiel : un clic sur la carte ou une relecture ne remplacent que ce qui change.
    intervalle: 30000, partiel: true,
    charger: function (api, outils) { outilsPage = outils; return charger(api); },
    contenu: function (lg, d) { return contenu(lg, d); },
    brancher: function (main, d, outils) {
      outilsPage = outils;
      brancher(main, d, outils);
      // Débits en direct : le WebSocket s'ouvre une fois la page lue avec une session (sans session,
      // la coquille mène à la connexion ; l'ouvrir avant ferait une erreur 401 dans la console).
      // Pas pour un propriétaire : ce sont les débits de tout le réseau.
      if (!ws && !d.proprio && typeof WebSocket === "function") { enDirect(); }
    }
  });
  document.addEventListener("vigie:accueil-largeur", function () { if (outilsPage) { outilsPage.rendre(); } });
})();
