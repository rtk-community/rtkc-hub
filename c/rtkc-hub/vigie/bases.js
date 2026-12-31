// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Bases › Liste et carte » (bases.html). Page remplie avec les données du hub :
//   /api/v1/bases (liste, rovers servis), /api/v1/bases-live (diffuse ou muette, depuis quand),
//   /api/v1/bases-extras (situation de l'antenne, altitude, pays et région), /api/v1/monitoring
//   (signal moyen), /api/v1/users (nom du propriétaire, administrateur seulement), /geo/monde.json
//   (contours des pays et continents, fonds de carte livrés avec le hub), /api/v1/bases-motion
//   (mouvement de chaque base, comparé à ses voisines ou à sa plaque ; propre au hub C, protocole
//   gelé docs/hub-c/mouvement-bases-protocole.md).
// Carte : SVG fait ici (aucune tuile, aucune adresse extérieure).
// Fonctions ajoutées (faites avec les éléments de base) :
// recherche, origine, « QC uniquement », nombre par page, actions groupées sur la sélection ou sur les
// bases filtrées, nouvelle base (avec les identifiants de la source montrés une seule fois).
// Mouvement : colonne, tri « le plus fort d'abord » (écart à la référence), ligne de la base choisie,
// « À regarder » et panneau « Mouvement des bases » (comptes de la zone) ; la comparaison utilisée
// (voisines ou plaque) est nommée.
// NEAR (near-commun.js) : pastille de chaque base, filtre, « servir par NEAR » et « retirer de NEAR » en lot,
// avec aperçu avant d'enregistrer et « Annuler » pendant 30 s.
// Accord pour la météo : bandeau « Voir et décider » pour qui a des bases encore sans accord, si Open-Meteo est
// allumé sur ce hub (/api/v1/meteo/accord/mes-bases, propre au hub C ; lu seulement par qui possède une base).
/* global Vigie, VB */
(function () {
  "use strict";
  var esc = VB.esc;
  var SIT = ["roof", "ground_mast", "pylon", "coast", "mountain", "offshore", "mobile"];
  var T = {
    fr: {
      titre: "Bases",
      // Entrées absentes de la table des sources (GET /api/v1/bases-absentes, propre au hub C).
      meteoOffre: function (n, m) { return n === m ? "La météo est proposée pour " + (n > 1 ? "vos " + n + " bases." : "votre base.") : "La météo est proposée pour " + n + " de vos " + m + " bases, encore sans accord."; },
      meteoSansPos: function (k) { return k > 1 ? " " + k + " autres n’ont pas de position enregistrée : elles ne sont pas proposées." : " Une autre n’a pas de position enregistrée : elle n’est pas proposée."; },
      meteoVoir: "Voir et décider",
      absTitre: "Absentes de la table des sources", absDroite: function (n) { return n + (n > 1 ? " entrées" : " entrée"); },
      absIntro: function (j) { return "Bases d’un caster amont, relayées autrefois, que la table des sources ne contient plus depuis plus de " + j + (j > 1 ? " jours" : " jour") + ". Elles ne comptent plus parmi les bases du réseau, ni dans les alertes, la disponibilité et la carte. Rien n’est supprimé : vous pouvez les archiver, et les rétablir."; },
      absVide: "Aucune entrée absente : toutes les bases relayées sont encore dans la table des sources.", absCols: ["Base", "Lieu", "Pays", "Dernière présence", "Absente depuis", "État", "Action"],
      archiver: "Archiver", retablir: "Rétablir", archivee: "archivée", absente: "absente", absArchivee: function (mp) { return "Base " + mp + " archivée."; },
      absRetablie: function (mp) { return "Base " + mp + " rétablie."; }, absEchec: function (m) { return "Action refusée : " + m; },
      absRelayees: "Les entrées relayées d’un caster amont sont enregistrées comme bases (ancien comportement, réglage allumé).",
      exporter: "Exporter la liste", relier: "Relier une base", filtrer: "Filtrer et trier", zone: "Zone", monde: "Monde",
      fil: "Fil d’Ariane", etat: "État", toutes: "Toutes", diffusent: "Diffusent", muettes: "Muettes", avalider: "À valider", quarantaine: "Quarantaine",
      inconnus: "État inconnu", situation: "Situation", nonRens: "Non renseignée", altitude: "Altitude", de: "de", a: "à", altMin: "Altitude minimum",
      altMax: "Altitude maximum", trier: "Trier par", recherche: "Recherche", rechercheAide: "Point de montage ou lieu", origine: "Origine", qc: "Contrôle qualité",
      qcSeul: "Seulement les bases suivies par le contrôle qualité",
      tris: [["etat", "État, les muettes d’abord"], ["alt", "Altitude, la plus haute d’abord"], ["mv", "Mouvement, le plus fort d’abord"], ["rovers", "Rovers servis"], ["code", "Code"]],
      origines: { "": "Toutes", local: "Locales", proxy: "Proxy", remote: "Distantes" },
      sit: { roof: "Toit", ground_mast: "Mât au sol", pylon: "Pylône", coast: "Littoral ou port", mountain: "Montagne", offshore: "En mer, plateforme", mobile: "Mobile, navire" },
      etats: { live: "Diffuse", muet: "Muette", valid: "À valider", quar: "Quarantaine", inconnu: "État inconnu" },
      carte: function (z) { return "Carte · " + z; }, carteAria: function (z, n) { return "Carte des bases · " + z + " : " + n + (n > 1 ? " bases" : " base"); },
      carteCase: function (n) { return n + " bases ici : zoomer"; },
      positions: function (n) { return n + (n > 1 ? " bases placées" : " base placée"); },
      hors: function (n, k) { return "Dont " + n + (k > 1 ? " hors de la carte (outre-mer) : elles restent dans la liste et dans « À regarder »." : " hors de la carte (outre-mer) : elle reste dans la liste et dans « À regarder »."); },
      zoomAide: "Molette ou pincement pour zoomer, glisser pour déplacer.",
      legende: { live: "Diffuse", muet: "Muette", valid: "À valider", quar: "Quarantaine", inconnu: "État inconnu" },
      choisie: "Base choisie sur la carte", proprio: function (n) { return "propriétaire : " + n; }, sansProprio: "sans propriétaire",
      zoneK: "Zone", sitK: "Situation", altK: "Altitude", mvK: "Mouvement mesuré", roversK: "Rovers servis", signalK: "Signal moyen", ouvrir: "Ouvrir la fiche", prevenir: "Prévenir le propriétaire",
      aRegarder: function (z) { return "À regarder " + z; }, aucuneRien: "Aucune base dans cette zone : rien à regarder pour l’instant.", rienARegarder: "Rien à signaler : toutes les bases de la zone diffusent.",
      muetteDepuis: function (d) { return "muette " + d; }, aValider: "à valider", enQuar: "en quarantaine", muetteInc: "muette",
      liste: function (z) { return "Liste des bases · " + z; },
      cols: ["Base", "Lieu", "Situation", "Altitude (m)", "Mouvement mesuré", "État", "NEAR", "Rovers"], nonMesure: "non mesuré", plusFiltres: "Autres filtres", plusDroite: "origine, qualité, nombre par page", rovers: function (n) { return n + " rovers"; },
      pages: function (a, b, n) { return a + " à " + b + " sur " + n; }, precedentes: "Précédentes", suivantes: "Suivantes", parPage: "Par page",
      aucune: "Aucune base ne correspond aux filtres.",
      diffusionMuette: "Diffusion muette", diffusionInconnue: "État de diffusion inconnu",
      diffusionInj: "Le hub ne peut pas déterminer quelles bases sont muettes en ce moment.",
      altTitre: "Altitude des bases", tranches: ["Sous 50 m", "50 à 200 m", "200 à 500 m", "500 à 1 000 m", "1 000 à 2 000 m", "Plus de 2 000 m"],
      altEllipsoide: "Hauteur au-dessus de l’ellipsoïde : l’altitude au-dessus de la mer n’est pas réglée (Système › Données › Modèles d’altitude).",
      mvTitre: "Mouvement des bases", mvDroite: "mesuré chaque jour",
      inconnu: "Donnée inconnue", mvTexte: "Toutes les bases bougent avec la plaque (environ 2,5 cm/an en Europe). Le hub compare chaque base à ses voisines (au moins 3 à moins de 150 km), ou à sa plaque faute de voisines, et signale une base qui bouge autrement : toit qui travaille, terrain qui glisse, mât penché.",
      mvInj: "Le mouvement des bases n’a pas pu être lu.",
      mvComme: "Comme la plaque", mvCommeV: "Comme leurs voisines", mvAutre: "Bouge autrement", mvMobiles: "Mobiles (navire)", mvHors: function (n) { return n + " · hors mesure"; }, mvPeu: "Pas assez de mesures",
      normal: "normal", cm: function (v) { return v + " cm/an"; },
      commePlaque: function (v) { return v + " cm/an, comme la plaque"; }, commeVois: function (v, n) { return v + " cm/an, comme ses " + n + " voisines"; },
      horsPlaque: function (v) { return v + " cm/an hors plaque"; }, horsVois: function (v) { return v + " cm/an hors voisines"; },
      bougePlaque: "bouge hors plaque", bougeVois: "bouge autrement que ses voisines",
      cases: { aucune_position: "—", historique_court: "à mesurer", trop_peu_de_jours: "à mesurer", dates_egales: "à mesurer", mobile: "mobile", sans_reference: "sans référence", imprecis: "imprécis" },
      raisons: { aucune_position: "aucune position PPP", historique_court: function (m) { return "historique de " + m.j + " j sur " + m.min + " j"; },
        trop_peu_de_jours: function (m) { return m.n + " jours mesurés sur " + m.nmin; }, dates_egales: "une seule date", mobile: "base mobile",
        sans_reference: "ni voisines ni plaque connue", imprecis: "mesure trop imprécise" },
      altVide: "Aucune position de référence n’est validée. La valeur n’est pas zéro : elle n’est pas connue.",
      videTitre: "Rien encore enregistré", videListe: "Chaque base du réseau apparaîtra ici dès que la première base sera reliée au hub.",
      mienneTitre: "Aucune base n’est rattachée à votre compte", mienneListe: "Demandez à l’équipe de ce hub d’y rattacher la vôtre : elle apparaîtra ici.",
      intro: function (n, z, t) {
        var k = Number(String(n).replace(/\D/g, "")); // n arrive écrit (« 1 452 »)
        return z ? n + (k > 1 ? " bases " : " base ") + z + ", sur " + t + " dans tout le réseau. Choisissez une zone, puis triez ou filtrez par état, situation, altitude ou mouvement."
          : n + (k > 1 ? " bases" : " base") + " dans tout le réseau. Choisissez une zone, puis triez ou filtrez par état, situation, altitude ou mouvement.";
      },
      groupe: "Actions groupées", groupeDroite: function (n) { return n + (n > 1 ? " cochées" : " cochée"); },
      groupeAide: "Cochez des bases dans la liste, ou agissez sur toutes les bases que les filtres retiennent.",
      action: "Action", choisirAction: "choisir une action…", surSel: function (n) { return "Appliquer à la sélection (" + n + ")"; },
      surFiltre: function (n) { return "Appliquer aux " + n + " bases filtrées"; }, vider: "Vider la sélection", cocher: function (mp) { return "Choisir " + mp; },
      actions: [["qc:1", "activer le contrôle qualité (QC)"], ["qc:0", "désactiver le contrôle qualité (QC)"], ["ppp:1", "activer le suivi PPP"], ["ppp:0", "désactiver le suivi PPP"],
        ["ginan:1", "donner à Ginan (SSR régional)"], ["ginan:0", "retirer de Ginan"], ["rtk:1", "activer le contrôle RTK (base voisine)"], ["rtk:0", "désactiver le contrôle RTK"],
        ["vbs:0", "inclure dans la station virtuelle (VBS)"], ["vbs:1", "exclure de la station virtuelle (VBS)"], ["vpn:1", "exiger le tunnel VPN"], ["vpn:0", "ne plus exiger le tunnel VPN"],
        ["near:0", "servir par NEAR"], ["near:1", "retirer de NEAR"]],
      near: "NEAR", nearFiltre: { oui: "Servies par NEAR", retiree: "Retirées de NEAR", deplacee: "Antenne déplacée", reservee: "Réservées", attente: "Position à contrôler" },
      nearT: function (ex, n, s) { return (ex ? "Retirer " : "Servir ") + n + (s > 1 ? " bases " : " base ") + (ex ? "de NEAR ?" : "par NEAR ?"); },
      nearB: function (ex, n, s) { return (ex ? "Retirer " : "Servir ") + n + (s > 1 ? " bases" : " base"); },
      nearX: function (ex) { return (ex ? "Ces bases restent utilisables par leur nom. " : "") + "Une base ajoutée plus tard ne sera pas concernée. Estimation : le caster décide, en 10 s environ."; },
      nearAutres: function (n) { return n > 1 ? " et " + n + " autres" : " et une autre"; },
      nearDeja: function (n, ex) { return n + (n > 1 ? " bases sont déjà " : " base est déjà ") + (ex ? (n > 1 ? "retirées." : "retirée.") : (n > 1 ? "servies." : "servie.")); },
      nearCote: function (n) { return n + (n > 1 ? " bases laissées de côté : lues" : " base laissée de côté : lue") + " sur un autre caster ou archivée" + (n > 1 ? "s" : "") + "."; },
      nearReste: function (n) { return n + (n > 1 ? " bases resteront écartées" : " base restera écartée") + " pour l’instant : base réservée, ou antenne jugée déplacée (à remettre depuis sa fiche)."; },
      nearFait: function (ex, n, s) { return n + (s > 1 ? " bases " : " base ") + (ex ? (s > 1 ? "retirées de NEAR." : "retirée de NEAR.") : (s > 1 ? "servies par NEAR." : "servie par NEAR.")); },
      nearMotifs: "Les motifs d’avant ne sont pas repris.",
      pasApplique: "Pas encore appliqué : le caster n’a pas repris sa table. Le hub réessaie chaque minute.",
      confirmer: function (a, n) { return a.charAt(0).toUpperCase() + a.slice(1) + " pour " + n + (n > 1 ? " bases ?" : " base ?"); },
      appliquer: "Appliquer", annuler: "Annuler", choisirDabord: "Choisissez d’abord une action.", aucuneCochee: "Aucune base cochée.",
      fait: function (c, s) { return c + (c > 1 ? " bases modifiées" : " base modifiée") + " sur " + s + "."; },
      // Nouvelle base (« Nouvelle base »)
      nvTitre: "Relier une base", nvIntro: "Une base locale pousse son flux vers ce hub ; une base distante est lue sur un autre caster. Une base locale reçoit des identifiants de source, montrés une seule fois.",
      mp: "Point de montage", mpAide: "Lettres, chiffres, « _ », « - », « . » (100 au plus).", nvOrigine: "Origine",
      nvOrigines: [["local", "locale (la base pousse son flux ici)"], ["remote", "distante (lue sur un autre caster)"]],
      ident: "Lieu (identifiant)", identAide: "Par défaut : le point de montage.", banc: "Banc", bancAucun: "aucun", lat: "Latitude (°)", lon: "Longitude (°)",
      hote: "Hôte du caster distant", port: "Port", user: "Utilisateur", mdp: "Mot de passe", creer: "Créer la base",
      mpFaux: "Point de montage invalide : lettres, chiffres, « _ », « - », « . » (100 au plus).", latFausse: "Latitude invalide.", lonFausse: "Longitude invalide.",
      hoteManque: "Hôte du caster distant requis.", portFaux: "Port invalide.", creee: function (mp) { return "Base " + mp + " créée."; },
      recharge: "Configuration du caster non rechargée : régénérez-la dans Réseau › Caster.",
      secret: "Identifiants de la source", secretIntro: "Notez-les maintenant : le mot de passe ne sera plus jamais affiché.", fermer: "Fermer",
      casterMuet: "Le caster ne répond pas : le hub ne sait pas quelles bases diffusent en ce moment. Leur état est « inconnu », pas « muet ».",
      exportNom: "bases.csv", exportTetes: ["point_de_montage", "lieu", "etat", "situation", "altitude_m", "rovers", "signal_dbhz", "pays", "region", "mouvement", "comparaison", "vitesse_mm_an", "ecart_mm_an"]
    },
    en: {
      titre: "Bases",
      meteoOffre: function (n, m) { return n === m ? "Weather is offered for your " + (n > 1 ? n + " bases." : "base.") : "Weather is offered for " + n + " of your " + m + " bases, still without consent."; },
      meteoSansPos: function (k) { return k > 1 ? " " + k + " others have no recorded position: they are not offered." : " One other has no recorded position: it is not offered."; },
      meteoVoir: "See and decide",
      absTitre: "Missing from the source table", absDroite: function (n) { return n + (n === 1 ? " entry" : " entries"); },
      absIntro: function (j) { return "Bases of an upstream caster, once relayed, that the source table has not listed for more than " + j + (j === 1 ? " day" : " days") + ". They no longer count among the network’s bases, nor in alerts, availability and the map. Nothing is deleted: you can archive them, and restore them."; },
      absVide: "No missing entry: every relayed base is still in the source table.", absCols: ["Base", "Place", "Country", "Last listed", "Missing since", "Status", "Action"],
      archiver: "Archive", retablir: "Restore", archivee: "archived", absente: "missing", absArchivee: function (mp) { return "Base " + mp + " archived."; },
      absRetablie: function (mp) { return "Base " + mp + " restored."; }, absEchec: function (m) { return "Action refused: " + m; },
      absRelayees: "Entries relayed from an upstream caster are recorded as bases (former behaviour, setting on).",
      exporter: "Export the list", relier: "Link a base", filtrer: "Filter and sort", zone: "Zone", monde: "World",
      fil: "Breadcrumb", etat: "Status", toutes: "All", diffusent: "Broadcasting", muettes: "Silent", avalider: "To approve", quarantaine: "Quarantine",
      inconnus: "Unknown status", situation: "Setting", nonRens: "Not entered", altitude: "Altitude", de: "from", a: "to", altMin: "Minimum altitude",
      altMax: "Maximum altitude", trier: "Sort by", recherche: "Search", rechercheAide: "Mountpoint or place", origine: "Origin", qc: "Quality check",
      qcSeul: "Only bases followed by the quality check",
      tris: [["etat", "Status, silent first"], ["alt", "Altitude, highest first"], ["mv", "Movement, largest first"], ["rovers", "Rovers served"], ["code", "Code"]],
      origines: { "": "All", local: "Local", proxy: "Proxy", remote: "Remote" },
      sit: { roof: "Roof", ground_mast: "Ground mast", pylon: "Pylon", coast: "Coast or harbour", mountain: "Mountain", offshore: "At sea, platform", mobile: "Mobile, ship" },
      etats: { live: "Broadcasting", muet: "Silent", valid: "To approve", quar: "Quarantine", inconnu: "Unknown status" },
      carte: function (z) { return "Map · " + z; }, carteAria: function (z, n) { return "Map of the bases · " + z + ": " + n + (n === 1 ? " base" : " bases"); },
      carteCase: function (n) { return n + " bases here: zoom in"; },
      positions: function (n) { return n + (n === 1 ? " base placed" : " bases placed"); },
      hors: function (n, k) { return "Including " + n + " off the map (overseas): " + (k === 1 ? "it stays" : "they stay") + " in the list and in “To check”."; },
      zoomAide: "Mouse wheel or pinch to zoom, drag to move.",
      legende: { live: "Broadcasting", muet: "Silent", valid: "To approve", quar: "Quarantine", inconnu: "Unknown status" },
      choisie: "Base picked on the map", proprio: function (n) { return "owner: " + n; }, sansProprio: "no owner",
      zoneK: "Zone", sitK: "Setting", altK: "Altitude", mvK: "Measured movement", roversK: "Rovers served", signalK: "Average signal", ouvrir: "Open the record", prevenir: "Notify the owner",
      aRegarder: function (z) { return "To check " + z; }, aucuneRien: "No base in this zone: nothing to look at yet.", rienARegarder: "Nothing to report: every base in the zone is broadcasting.",
      muetteDepuis: function (d) { return "silent " + d; }, aValider: "to approve", enQuar: "in quarantine", muetteInc: "silent",
      liste: function (z) { return "Base list · " + z; },
      cols: ["Base", "Place", "Setting", "Altitude (m)", "Measured movement", "Status", "NEAR", "Rovers"], nonMesure: "not measured", plusFiltres: "More filters", plusDroite: "origin, quality, page size", rovers: function (n) { return n + " rovers"; },
      pages: function (a, b, n) { return a + " to " + b + " of " + n; }, precedentes: "Previous", suivantes: "Next", parPage: "Per page",
      aucune: "No base matches the filters.",
      diffusionMuette: "Not broadcasting", diffusionInconnue: "Unknown broadcast status",
      diffusionInj: "The hub cannot tell which bases are silent right now.",
      altTitre: "Base altitude", tranches: ["Under 50 m", "50 to 200 m", "200 to 500 m", "500 to 1 000 m", "1 000 to 2 000 m", "Over 2 000 m"],
      altEllipsoide: "Height above the ellipsoid: altitude above sea level is not set up (System › Data › Altitude models).",
      mvTitre: "Base movement", mvDroite: "measured every day",
      inconnu: "Unknown data", mvTexte: "All bases move with the plate (about 2.5 cm/yr in Europe). The hub compares each base with its neighbours (at least 3 within 150 km), or with its plate when there are not enough neighbours, and flags a base that moves differently: a shifting roof, sliding ground, a leaning mast.",
      mvInj: "Base movement could not be read.",
      mvComme: "With the plate", mvCommeV: "With their neighbours", mvAutre: "Moves differently", mvMobiles: "Mobile (ship)", mvHors: function (n) { return n + " · not measured"; }, mvPeu: "Not enough measurements",
      normal: "normal", cm: function (v) { return v + " cm/yr"; },
      commePlaque: function (v) { return v + " cm/yr, with the plate"; }, commeVois: function (v, n) { return v + " cm/yr, with its " + n + " neighbours"; },
      horsPlaque: function (v) { return v + " cm/yr off-plate"; }, horsVois: function (v) { return v + " cm/yr off its neighbours"; },
      bougePlaque: "moves off-plate", bougeVois: "moves unlike its neighbours",
      cases: { aucune_position: "—", historique_court: "to measure", trop_peu_de_jours: "to measure", dates_egales: "to measure", mobile: "mobile", sans_reference: "no reference", imprecis: "imprecise" },
      raisons: { aucune_position: "no PPP position", historique_court: function (m) { return m.j + " d of history out of " + m.min + " d"; },
        trop_peu_de_jours: function (m) { return m.n + " days measured out of " + m.nmin; }, dates_egales: "a single date", mobile: "mobile base",
        sans_reference: "neither neighbours nor a known plate", imprecis: "measurement too imprecise" },
      altVide: "No reference position is validated. The value is not zero: it is not known.",
      videTitre: "Nothing recorded yet", videListe: "Every base of the network will show here as soon as the first base is linked to the hub.",
      mienneTitre: "No base is attached to your account", mienneListe: "Ask this hub’s team to attach yours to it: it will show here.",
      intro: function (n, z, t) {
        var k = Number(String(n).replace(/\D/g, "")); // n arrive écrit (« 1,452 »)
        return z ? n + (k === 1 ? " base " : " bases ") + z + ", of " + t + " in the whole network. Choose a zone, then sort or filter by status, setting, altitude or movement."
          : n + (k === 1 ? " base" : " bases") + " in the whole network. Choose a zone, then sort or filter by status, setting, altitude or movement.";
      },
      groupe: "Group actions", groupeDroite: function (n) { return n + " ticked"; },
      groupeAide: "Tick bases in the list, or act on every base the filters keep.",
      action: "Action", choisirAction: "choose an action…", surSel: function (n) { return "Apply to the selection (" + n + ")"; },
      surFiltre: function (n) { return "Apply to the " + n + " filtered bases"; }, vider: "Clear the selection", cocher: function (mp) { return "Pick " + mp; },
      actions: [["qc:1", "turn on the quality check (QC)"], ["qc:0", "turn off the quality check (QC)"], ["ppp:1", "turn on PPP tracking"], ["ppp:0", "turn off PPP tracking"],
        ["ginan:1", "give to Ginan (regional SSR)"], ["ginan:0", "remove from Ginan"], ["rtk:1", "turn on the RTK check (neighbour base)"], ["rtk:0", "turn off the RTK check"],
        ["vbs:0", "include in the virtual station (VBS)"], ["vbs:1", "exclude from the virtual station (VBS)"], ["vpn:1", "require the VPN tunnel"], ["vpn:0", "stop requiring the VPN tunnel"],
        ["near:0", "serve by NEAR"], ["near:1", "remove from NEAR"]],
      near: "NEAR", nearFiltre: { oui: "Served by NEAR", retiree: "Removed from NEAR", deplacee: "Antenna moved", reservee: "Reserved", attente: "Position to check" },
      nearT: function (ex, n, s) { return (ex ? "Remove " : "Serve ") + n + (s === 1 ? " base " : " bases ") + (ex ? "from NEAR?" : "by NEAR?"); },
      nearB: function (ex, n, s) { return (ex ? "Remove " : "Serve ") + n + (s === 1 ? " base" : " bases"); },
      nearX: function (ex) { return (ex ? "These bases can still be requested by name. " : "") + "A base added later will not be affected. Estimate: the caster decides, in about 10 s."; },
      nearAutres: function (n) { return " and " + n + (n === 1 ? " other" : " others"); },
      nearDeja: function (n, ex) { return n + (n === 1 ? " base is already " : " bases are already ") + (ex ? "removed." : "served."); },
      nearCote: function (n) { return n + (n === 1 ? " base left aside: " : " bases left aside: ") + "read from another caster, or archived."; },
      nearReste: function (n) { return n + (n === 1 ? " base" : " bases") + " will stay out for now: base reserved, or antenna considered moved (put it back from its own page)."; },
      nearFait: function (ex, n, s) { return n + (s === 1 ? " base " : " bases ") + (ex ? "removed from NEAR." : "served by NEAR."); },
      nearMotifs: "Earlier reasons are not restored.",
      pasApplique: "Not applied yet: the caster has not taken its table. The hub retries every minute.",
      confirmer: function (a, n) { return a.charAt(0).toUpperCase() + a.slice(1) + " for " + n + (n === 1 ? " base?" : " bases?"); },
      appliquer: "Apply", annuler: "Cancel", choisirDabord: "Choose an action first.", aucuneCochee: "No base ticked.",
      fait: function (c, s) { return c + (c === 1 ? " base changed" : " bases changed") + " of " + s + "."; },
      nvTitre: "Link a base", nvIntro: "A local base pushes its stream to this hub; a remote base is read from another caster. A local base gets source credentials, shown only once.",
      mp: "Mountpoint", mpAide: "Letters, digits, “_”, “-”, “.” (100 at most).", nvOrigine: "Origin",
      nvOrigines: [["local", "local (the base pushes its stream here)"], ["remote", "remote (read from another caster)"]],
      ident: "Place (identifier)", identAide: "By default: the mountpoint.", banc: "Bench", bancAucun: "none", lat: "Latitude (°)", lon: "Longitude (°)",
      hote: "Remote caster host", port: "Port", user: "User", mdp: "Password", creer: "Create the base",
      mpFaux: "Invalid mountpoint: letters, digits, “_”, “-”, “.” (100 at most).", latFausse: "Invalid latitude.", lonFausse: "Invalid longitude.",
      hoteManque: "Remote caster host required.", portFaux: "Invalid port.", creee: function (mp) { return "Base " + mp + " created."; },
      recharge: "Caster configuration not reloaded: regenerate it in Network › Caster.",
      secret: "Source credentials", secretIntro: "Write them down now: the password will never be shown again.", fermer: "Close",
      casterMuet: "The caster does not answer: the hub does not know which bases are broadcasting right now. Their status is “unknown”, not “silent”.",
      exportNom: "bases.csv", exportTetes: ["mountpoint", "place", "status", "setting", "altitude_m", "rovers", "signal_dbhz", "country", "region", "movement", "comparison", "speed_mm_yr", "deviation_mm_yr"]
    }
  };
  var CONT = { fr: { Europe: "Europe", Africa: "Afrique", Asia: "Asie", "North America": "Amérique du Nord", "South America": "Amérique du Sud", Oceania: "Océanie",
    Antarctica: "Antarctique", "Seven seas (open ocean)": "Haute mer" } };

  // ---- état de la page (gardé d'un rendu à l'autre)
  var PAR_PAGE = [14, 50, 100, 200, 500]; // 14 lignes par défaut
  var CTX = { main: null, outils: null, d: null }; // contexte des actions (brancher)
  function rendre() { if (CTX.outils) { CTX.outils.rendre(); } }
  var CARTE_MAX = 1500, VUE_MAX = 600, CASE_PX = 24; // carte d'un grand réseau (voir carte)
  var entree = new URLSearchParams(location.search);
  // La suite de l’Accueil porte sur la diffusion dans le monde, indépendamment de la modération.
  var suiteMuettes = entree.get("zone") === "monde" && entree.get("diffusion") === "muette";
  var st = { zone: null, zoneAuto: !suiteMuettes, etat: suiteMuettes ? "muet" : "", sit: "", amin: -10, amax: 3000, tri: "etat", q: "", origine: "", qc: false, near: "",
    parPage: 14, debut: 0, choisie: null, sel: {}, action: "", lot: null, avis: null };

  // ---- fonds de carte (une fois par visite)
  var monde = null;
  function chargerMonde() {
    if (monde) { return Promise.resolve(monde); }
    return fetch("/geo/monde.json", { credentials: "same-origin" }).then(function (r) { return r.ok ? r.json() : null; })
      .then(function (j) { monde = j && Array.isArray(j.features) ? j : { features: [] }; return monde; }, function () { return { features: [] }; });
  }
  function lire(api, chemin, facultatif) {
    return api(chemin).catch(function (e) { if (!facultatif && e instanceof Vigie.Muet) { throw e; } return null; });
  }

  // Bases : un grand réseau (au-delà de 2 000 bases) les lit toutes, en colonnes (GET /api/v1/bases-compact,
  // propre au hub C) ; sinon, ou sur un hub qui ne connaît pas la route, les trois lectures d'origine.
  function chargerBases(api) {
    return lire(api, "/api/v1/bases-compact").then(function (c) {
      if (c && c.grand === true) {
        var x = Vigie.basesCompactes(c);
        return [x.bases, x.live, x.extras];
      }
      return Promise.all([api("/api/v1/bases?limit=2000"), lire(api, "/api/v1/bases-live", suiteMuettes && st.etat === "muet"), lire(api, "/api/v1/bases-extras")]);
    });
  }
  // Accords météo des bases de ce compte : aucune requête de plus pour un compte sans base à lui. La page
  // n'attend pas cette lecture : le bandeau paraît quand elle arrive. Seule la dernière lancée compte ;
  // hub muet : la dernière réponse est gardée.
  var ACC = { n: 0, doc: null };
  function chargerAccords(api, B, moi) {
    var n = ++ACC.n;
    Promise.all([B, moi]).then(function (r) {
      var items = (r[0][0] && r[0][0].items) || [], id = r[1] && r[1].id;
      var possede = items.some(function (b) { return id !== undefined && id !== null && b.owner_id === id && b.origin === "local" && b.state !== "archived"; });
      return possede ? lire(api, "/api/v1/meteo/accord/mes-bases") : null;
    }).then(function (a) {
      if (n === ACC.n && JSON.stringify(a) !== JSON.stringify(ACC.doc)) { ACC.doc = a; rendre(); }
    }, function () { /* hub muet : dit par la lecture de la page */ });
  }
  function charger(api) {
    var B = chargerBases(api), moi = lire(api, "/api/v1/me"), de = function (i) { return B.then(function (r) { return r[i]; }); };
    chargerAccords(api, B, moi);
    return Promise.all([de(0), de(1), de(2),
      lire(api, "/api/v1/monitoring"), lire(api, "/api/v1/users"), moi, chargerMonde(), lire(api, "/api/v1/bases-motion"),
      lire(api, "/api/v1/bases-absentes")])
      .then(function (r) {
        var live = {}, ext = {}, mon = {}, noms = {}, mvs = {};
        var lignesLive = r[1] && Array.isArray(r[1].items) ? r[1].items : null;
        var diffusionConnue = !!lignesLive && r[1].caster_up === true;
        ((r[7] && r[7].items) || []).forEach(function (x) { mvs[x.mountpoint] = x; });
        (lignesLive || []).forEach(function (x) { live[x.mountpoint] = x; });
        ((r[2] && r[2].items) || []).forEach(function (x) { ext[x.mountpoint] = x; });
        (Array.isArray(r[3]) ? r[3] : []).forEach(function (x) { mon[x.mountpoint] = x; });
        (Array.isArray(r[4]) ? r[4] : []).forEach(function (u) { noms[u.id] = u.username; });
        var pays = {};
        r[6].features.forEach(function (f) { if (f.properties) { pays[f.properties.id] = f; } });
        // Bases proxy absentes de la table des sources : hors de la liste, de la carte et des comptes.
        var abs = {};
        ((r[1] && r[1].absentes_mp) || []).forEach(function (mp) { abs[mp] = true; });
        var items = ((r[0] && r[0].items) || []).filter(function (b) { return b.state !== "archived" && !abs[b.mountpoint]; }).map(function (b) {
          var l = live[b.mountpoint], e = ext[b.mountpoint] || {}, m = mon[b.mountpoint] || {};
          var et = b.state === "validation" ? "valid" : b.state === "quarantine" ? "quar" : !l || l.live === null || l.live === undefined ? "inconnu" : l.live ? "live" : "muet";
          var alt = typeof e.orthometric_height_m === "number" ? e.orthometric_height_m : typeof e.ellipsoidal_height_m === "number" ? e.ellipsoidal_height_m : null;
          return { mp: b.mountpoint, lieu: b.identifier || b.mountpoint, etat: et, live: diffusionConnue && l ? l.live : null, silent: l ? l.silent_s : null, situation: e.situation || null,
            alt: alt, ortho: typeof e.orthometric_height_m === "number", pays: e.country || null, region: e.region || null,
            lat: typeof b.lat === "number" ? b.lat : null, lon: typeof b.lon === "number" ? b.lon : null, rovers: Number(b.clients_now) || 0,
            signal: typeof m.cnr_avg === "number" ? m.cnr_avg : m.cnr_avg ? Number(m.cnr_avg) : null, origine: b.origin, qc: !!b.qc_enabled,
            proprio: b.owner_id === null || b.owner_id === undefined ? null : noms[b.owner_id] || "", sansProprio: b.owner_id === null || b.owner_id === undefined,
            near: VNear.place(b), nears: VNear.places(b), motif: !!(b.near && b.near.reason), mv: mvs[b.mountpoint] || null, demo: b.demo === true };
        });
        // Continent de chaque base : celui de son pays dans le fond de carte (zone « Monde › continent »).
        items.forEach(function (b) { var f = b.pays && pays[b.pays.id]; b.cont = f && f.properties && f.properties.cont ? f.properties.cont : null; });
        return { items: items, total: items.length, pays: pays, me: r[5] || {}, casterUp: r[1] ? r[1].caster_up : null, diffusionConnue: diffusionConnue, mvLu: !!r[7], mvSeuils: r[7] ? r[7].thresholds : null,
          absentes: r[8] && Array.isArray(r[8].items) ? r[8] : null };
      });
  }

  // ---- zone : pays et région déduits par le hub de la position de chaque base, continent du pays.
  // st.zone : null (Monde), { cont } (un continent), { pays, region } (un pays, une région).
  function zoneDe(b) { return { pays: b.pays ? b.pays.id : null, region: b.region ? b.region.id : null }; }
  function dansZone(b) {
    if (!st.zone) { return true; }
    if (!st.zone.pays) { return b.cont === st.zone.cont; }
    var z = zoneDe(b);
    return z.pays === st.zone.pays && (!st.zone.region || z.region === st.zone.region);
  }
  function contCle(d, id) { var f = d.pays[id]; return f && f.properties && f.properties.cont ? f.properties.cont : null; }
  function nomCont(c, lg) { return lg === "en" ? c : CONT.fr[c] || c; }
  // Le pays (ou la région) est dans la zone choisie : contour mis en avant sur la carte.
  function paysEnZone(d, id) { return !st.zone || (st.zone.pays ? st.zone.pays === id : contCle(d, id) === st.zone.cont); }
  function choisirZoneAuto(d) {
    if (!st.zoneAuto) { return; }
    var p = {};
    d.items.forEach(function (b) { if (b.pays) { p[b.pays.id] = b.pays; } });
    var n = {};
    d.items.forEach(function (b) { if (b.pays) { n[b.pays.id] = (n[b.pays.id] || 0) + 1; } });
    var ids = Object.keys(p).sort(function (a, b) { return n[b] - n[a] || (a < b ? -1 : 1); });
    st.zone = ids.length ? { pays: ids[0], region: null } : null;
  }
  function nomPays(d, id, lg) {
    var f = d.pays[id];
    if (f && f.properties) { return lg === "en" ? f.properties.en || f.properties.nom : f.properties.nom; }
    var b = d.items.find(function (x) { return x.pays && x.pays.id === id; });
    return b ? b.pays.name : id;
  }
  function nomRegion(d, id) {
    var b = d.items.find(function (x) { return x.region && x.region.id === id; });
    return b ? b.region.name : id;
  }
  function continent(d, id, lg) {
    var c = contCle(d, id);
    return c ? nomCont(c, lg) : null;
  }
  // « en France », « au Canada », « aux États-Unis » ; anglais : « in France ».
  var AU = { Mexique: 1, Cambodge: 1, Mozambique: 1, Zimbabwe: 1, Belize: 1 };
  function dansLieu(nom, lg, region) {
    if (lg === "en") { return "in " + nom; }
    if (region) { return "en " + nom; }
    if (/^[AEIOUYÉÈÂÎÔ]/i.test(nom)) { return "en " + nom; }
    if (/s$/.test(nom)) { return "aux " + nom; }
    if (/e$/.test(nom) && !AU[nom]) { return "en " + nom; }
    return "au " + nom;
  }
  function nomZone(d, lg) {
    if (!st.zone) { return lg === "en" ? "World" : "Monde"; }
    if (!st.zone.pays) { return nomCont(st.zone.cont, lg); }
    return st.zone.region ? nomRegion(d, st.zone.region) : nomPays(d, st.zone.pays, lg);
  }
  // « en France », « en Europe », « en Bretagne » ; vide pour le monde.
  function lieuZone(d, lg) { return st.zone ? dansLieu(nomZone(d, lg), lg, !!st.zone.region || !st.zone.pays) : ""; }

  // ---- filtres et tri
  function etatCorrespond(b, etat) {
    return suiteMuettes && etat === "muet" ? b.live === false : b.etat === etat;
  }
  function diffusionInconnue(d) { return suiteMuettes && st.etat === "muet" && !d.diffusionConnue; }
  function filtrees(d) {
    var q = st.q.trim().toLowerCase();
    return d.items.filter(function (b) {
      if (!dansZone(b)) { return false; }
      if (st.etat && !etatCorrespond(b, st.etat)) { return false; }
      if (st.sit && (st.sit === "unset" ? b.situation : b.situation !== st.sit)) { return false; }
      if (st.origine && b.origine !== st.origine) { return false; }
      if (st.qc && !b.qc) { return false; }
      if (st.near && b.nears.indexOf(st.near) < 0) { return false; }
      if ((st.amin !== -10 || st.amax !== 3000) && (b.alt === null || b.alt < st.amin || b.alt > st.amax)) { return false; }
      if (q && b.mp.toLowerCase().indexOf(q) < 0 && String(b.lieu).toLowerCase().indexOf(q) < 0) { return false; }
      return true;
    });
  }
  var RANG = { muet: 0, quar: 1, valid: 2, inconnu: 3, live: 4 };
  // ---- mouvement (route /api/v1/bases-motion)
  function mesure(b) { return b.mv && b.mv.status !== "non_mesure" && b.mv.result ? b.mv : null; }
  // Écart à la référence (mm/an) ; les bases non mesurées à la fin.
  function ecartMv(b) { var m = mesure(b); return m && typeof m.result.deviation_mm_yr === "number" ? m.result.deviation_mm_yr : -1; }
  function cmTexte(mm, lg) { return VB.nb(mm / 10, 1, lg); }
  function raisonMv(b, t, d) {
    var m = b.mv, r = m ? m.reason : "aucune_position", f = t.raisons[r] || t.raisons.aucune_position, s = d.mvSeuils || {};
    return typeof f === "function" ? f({ j: Math.round(m.span_days || 0), min: s.min_span_days || 120, n: m.days || 0, nmin: s.min_days || 60 }) : f;
  }
  // Case du tableau et ligne du téléphone : pastille « normal », écart, ou mot court.
  function caseMv(b, lg, t) {
    var m = mesure(b);
    if (!m) { return t.cases[b.mv ? b.mv.reason : "aucune_position"] || t.cases.aucune_position; }
    if (m.status === "comme") { return VB.pill("ok", t.normal); }
    return VB.pill("warn", esc((m.comparison === "voisines" ? t.horsVois : t.horsPlaque)(cmTexte(m.result.deviation_mm_yr, lg))));
  }
  function texteMv(b, lg, t) {
    var m = mesure(b);
    if (!m) { return t.cases[b.mv ? b.mv.reason : "aucune_position"] || t.cases.aucune_position; }
    if (m.status === "comme") { return t.normal; }
    return (m.comparison === "voisines" ? t.horsVois : t.horsPlaque)(cmTexte(m.result.deviation_mm_yr, lg));
  }
  // Ligne « Mouvement mesuré » de la base choisie : valeur et couleur.
  function ligneMv(b, lg, t, d) {
    var m = mesure(b);
    if (!m) { return [esc(t.nonMesure + " · " + raisonMv(b, t, d)), "var(--mut)"]; }
    if (m.status === "comme") {
      var v = cmTexte(m.speed_mm_yr, lg);
      return [esc(m.comparison === "voisines" ? t.commeVois(v, m.neighbours) : t.commePlaque(v)), "var(--okt)"];
    }
    return [esc((m.comparison === "voisines" ? t.horsVois : t.horsPlaque)(cmTexte(m.result.deviation_mm_yr, lg))), "var(--warnt)"];
  }
  function trier(l) {
    var c = function (a, b) { return a.mp < b.mp ? -1 : a.mp > b.mp ? 1 : 0; };
    var f = {
      etat: function (a, b) { return RANG[a.etat] - RANG[b.etat] || (b.silent || 0) - (a.silent || 0) || c(a, b); },
      alt: function (a, b) { return (b.alt === null ? -1e9 : b.alt) - (a.alt === null ? -1e9 : a.alt) || c(a, b); },
      mv: function (a, b) { return ecartMv(b) - ecartMv(a) || c(a, b); },
      rovers: function (a, b) { return b.rovers - a.rovers || c(a, b); },
      code: c
    }[st.tri] || c;
    return l.slice().sort(f);
  }

  // ---- carte (projection : longitudes à pas constant, latitudes étirées par 1/cos)
  function boite(coords, b) {
    coords.forEach(function (p) {
      if (Array.isArray(p[0])) { boite(p, b); return; }
      b[0] = Math.min(b[0], p[0]); b[1] = Math.min(b[1], p[1]); b[2] = Math.max(b[2], p[0]); b[3] = Math.max(b[3], p[1]);
    });
    return b;
  }
  function polys(f) {
    var g = f.geometry;
    if (!g) { return []; }
    return g.type === "Polygon" ? [g.coordinates] : g.type === "MultiPolygon" ? g.coordinates : [];
  }
  // Boîtes des morceaux de chaque pays, calculées une fois par visite (le fond de carte ne change pas).
  var MORCEAUX = new WeakMap();
  function morceaux(f) {
    if (!MORCEAUX.has(f)) { MORCEAUX.set(f, polys(f).map(function (p) { return { p: p, bb: boite(p, [180, 90, -180, -90]) }; })); }
    return MORCEAUX.get(f);
  }
  // Marge (degrés) autour de la partie principale d'un pays : les îles proches (la Corse pour la France)
  // et les bases aussi proches qu'elles sont dans le cadre ; plus loin, c'est l'outre-mer.
  var MARGE = 2.5;
  function pres(q, m) { return q[0] < m[2] + MARGE && q[2] > m[0] - MARGE && q[1] < m[3] + MARGE && q[3] > m[1] - MARGE; }
  function principale(f) {
    var parts = morceaux(f).map(function (x) { return x.bb; });
    parts.sort(function (x, y) { return (y[2] - y[0]) * (y[3] - y[1]) - (x[2] - x[0]) * (x[3] - x[1]); });
    if (!parts[0]) { return null; }
    var b = parts[0].slice(), m = parts[0];
    parts.slice(1).forEach(function (q) { if (pres(q, m)) { boite([[q[0], q[1]], [q[2], q[3]]], b); } });
    return b;
  }
  // Cadre de la carte. Pays (ou continent) : la partie principale du pays (de chacun de ses pays), élargie
  // seulement aux bases proches d'elle ; les bases plus loin (outre-mer) ne sont pas dessinées et sont
  // comptées sous la carte. Région : toutes les bases de la zone. Monde : le monde entier, même si toutes les
  // bases tiennent dans un seul pays (la carte « Monde » montrait alors une seule région).
  function cadre(d, bases) {
    var b = [180, 90, -180, -90], fond = null, hors = 0;
    if (st.zone && !st.zone.region) {
      var ids = {};
      if (st.zone.pays) { ids[st.zone.pays] = 1; } else { bases.forEach(function (x) { if (x.pays) { ids[x.pays.id] = 1; } }); }
      Object.keys(ids).forEach(function (id) {
        var m = d.pays[id] ? principale(d.pays[id]) : null;
        if (m) { fond = boite([[m[0], m[1]], [m[2], m[3]]], fond || [180, 90, -180, -90]); }
      });
    }
    if (fond) { b = fond.slice(); }
    if (!st.zone) { return { c: [-180, -56, 180, 78], hors: 0, dedans: function () { return true; } }; }
    var dedans = function (x) { return !fond || pres([x.lon, x.lat, x.lon, x.lat], fond); };
    bases.forEach(function (x) {
      if (x.lat === null || x.lon === null) { return; }
      if (dedans(x)) { boite([[x.lon, x.lat]], b); } else { hors++; }
    });
    if (b[0] > b[2]) { b = [-170, -58, 190, 84]; }
    var mx = Math.max(0.6, (b[2] - b[0]) * 0.06), my = Math.max(0.4, (b[3] - b[1]) * 0.06);
    return { c: [b[0] - mx, Math.max(-85, b[1] - my), b[2] + mx, Math.min(85, b[3] + my)], hors: hors, dedans: dedans };
  }
  // Contours des pays projetés : gardés tant que le cadre et la zone ne changent pas (un filtre, un tri,
  // une base choisie ou une relecture ne les recalculent pas).
  var FOND = { cle: null, pays: null, svg: "", fins: 0 };
  function fond(d, P) {
    var c = P.b, cle = [P.geo, P.W, P.H, JSON.stringify(st.zone)].join("|");
    if (FOND.cle === cle && FOND.pays === d.pays && FOND.fins === FINS.n) { return FOND.svg; }
    var o = [];
    var X = function (lon) { return P.X(lon).toFixed(1); }, Y = function (lat) { return P.Y(lat).toFixed(1); };
    Object.keys(d.pays).forEach(function (id) {
      var dans = paysEnZone(d, id);
      morceaux(d.pays[id]).forEach(function (m) {
        var bb = m.bb;
        if (bb[2] < c[0] || bb[0] > c[2] || bb[3] < c[1] || bb[1] > c[3]) { return; }
        var dd = m.p.map(function (anneau) { return "M" + anneau.map(function (q) { return X(q[0]) + " " + Y(q[1]); }).join("L") + "Z"; }).join("");
        o.push('<path d="' + dd + '" vector-effect="non-scaling-stroke" stroke-opacity="' + (dans ? ".5" : ".25") + '" stroke-width="1.4" stroke-linejoin="round" style="fill:' + (dans ? "var(--p2)" : "color-mix(in srgb,var(--p2) 45%,var(--p))") + ';stroke:var(--ink2)"/>');
      });
    });
    // Régions du pays de la zone et départements français, en traits fins (fichiers du hub, /geo/).
    fins(P).forEach(function (f) {
      morceaux(f.f).forEach(function (m) {
        var bb = m.bb;
        if (bb[2] < c[0] || bb[0] > c[2] || bb[3] < c[1] || bb[1] > c[3]) { return; }
        var dd = m.p.map(function (anneau) { return "M" + anneau.map(function (q) { return X(q[0]) + " " + Y(q[1]); }).join("L") + "Z"; }).join("");
        o.push('<path d="' + dd + '" fill="none" vector-effect="non-scaling-stroke" stroke-opacity="' + (f.dep ? ".22" : ".38") + '" stroke-width="' + (f.dep ? "0.7" : "1") + '" stroke-linejoin="round"' + (f.dep ? ' stroke-dasharray="3 2"' : "") + ' style="stroke:var(--ink2);pointer-events:none"/>');
      });
    });
    FOND.cle = cle; FOND.pays = d.pays; FOND.fins = FINS.n; FOND.svg = o.join("");
    return FOND.svg;
  }
  // Contours fins (sans contact extérieur) : régions (geo/pays/<ISO3>.json) du pays de la zone, et
  // départements français (geo/fr/<région>.json) de la zone ; lus une fois par visite, la carte est
  // redessinée quand ils arrivent.
  var FINS = { n: 0, lus: {}, f: {} };
  function lireFin(chemin) {
    if (FINS.lus[chemin]) { return FINS.f[chemin] || null; }
    FINS.lus[chemin] = true;
    fetch("/geo/" + chemin, { credentials: "same-origin" }).then(function (r) { return r.ok ? r.json() : null; }).then(function (j) {
      if (j && Array.isArray(j.features)) { FINS.f[chemin] = j.features; FINS.n++; rendre(); }
    }, function () { return null; });
    return null;
  }
  function fins(P) {
    var o = [];
    if (!st.zone || !st.zone.pays || !/^[A-Z]{3}$/.test(st.zone.pays)) { return o; }
    var regs = lireFin("pays/" + st.zone.pays + ".json") || [];
    regs.forEach(function (f) { o.push({ f: f, dep: false }); });
    if (st.zone.pays === "FRA" && st.zone.region && /^[0-9]{2}$/.test(st.zone.region)) {
      (lireFin("fr/" + st.zone.region + ".json") || []).forEach(function (g) { o.push({ f: g, dep: true }); });
    }
    return o;
  }
  function carte(d, bases, lg, t, cad) {
    var telephone = VB.tel(), W = telephone ? 600 : 1000, k = telephone ? 1.5 : 1;
    // Projection de Mercator (fond-carte.js), celle des fonds de carte en ligne : la carte peut se poser
    // sur le fond OpenFreeMap. Une zone plus haute que 1,6 fois sa largeur est élargie en longitude.
    var P = VigieFond.projection(cad.c, W, 0, 1.6), c = P.b, H = P.H, reel = VigieFond.actif();
    var PX = function (b) { return P.X(b.lon); }, PY = function (b) { return P.Y(b.lat); };
    // data-zoom : molette, pincement, glisser et boutons (coquille.js, Vigie.zoom) ; la clé change avec
    // le cadre, et le zoom gardé d'un rendu à l'autre repart du cadre entier quand la zone change.
    var o = ['<svg role="img" aria-label="' + esc(t.carteAria(nomZone(d, lg), bases.length)) + '" data-zoom="bases|' + c.map(function (v) { return v.toFixed(3); }).join(",") + "|" + W +
      '" data-amas="' + k + '"' + P.geo + ' data-etiq-zoom="' + VigieFond.zoomNoms(P).toFixed(2) + '" viewBox="0 0 ' + W + " " + H + '" style="' + VigieFond.surFond() + 'width:100%;height:auto;display:block">',
      // Mer d'une teinte à part et terres de la zone plus claires que la carte : en sombre comme en clair,
      // le fond se voit même quand la zone (une région) remplit tout le cadre sans frontière visible.
      // Sur le fond OpenFreeMap (réglage allumé), seul le cadre reste : la carte se voit dessous.
      reel ? '<rect width="' + W + '" height="' + H + '" rx="10" stroke-width="1" style="fill:none;stroke:var(--line)"/>'
        : '<rect width="' + W + '" height="' + H + '" rx="10" stroke-width="1" style="fill:color-mix(in srgb,var(--G) 9%,var(--p));stroke:var(--line)"/>' + fond(d, P)];
    var pts = bases.filter(function (b) { return b.lat !== null && b.lon !== null && cad.dedans(b); });
    // Taille des repères selon la densité : la place moyenne de chaque base sur la carte (demi-côté de 6 au
    // plus, 2,5 au moins) ; un pays plein de bases n'est plus un seul paquet de carrés.
    var e = Math.max(2.5, Math.min(6, 0.16 * Math.sqrt(W * H / Math.max(1, pts.length)))) / 6, lk = e * k;
    var choisie = null;
    // Grand réseau (plus de CARTE_MAX bases placées) : les bases sont d'abord réunies par cases (une pastille
    // par case, data-cellule), plus fines dans la partie vue après un zoom ; la partie vue redevient base par
    // base quand elle en montre au plus VUE_MAX. Le DOM reste petit, la coquille regroupe ensuite comme avant.
    if (pts.length > CARTE_MAX) {
      var cle = "bases|" + c.map(function (v) { return v.toFixed(3); }).join(",") + "|" + W, vue = st.vue && st.vue.cle === cle ? st.vue.vb : [0, 0, W, H];
      var dans = function (x, y) { return x >= vue[0] && x <= vue[0] + vue[2] && y >= vue[1] && y <= vue[1] + vue[3]; };
      var vus = [], cases = {}, pas = CASE_PX * vue[2] / W;
      var seule = null; // la base choisie reste toujours seule
      pts.forEach(function (b) {
        var x = PX(b), y = PY(b);
        if (b.mp === st.choisie) { seule = b; return; }
        if (dans(x, y)) { vus.push(b); return; }
        var q = pas * 4, kc = "h" + Math.floor(x / q) + ":" + Math.floor(y / q);
        (cases[kc] = cases[kc] || []).push([b, x, y]);
      });
      if (vus.length > VUE_MAX) {
        vus.forEach(function (b) {
          var x = PX(b), y = PY(b), kc = Math.floor(x / pas) + ":" + Math.floor(y / pas);
          (cases[kc] = cases[kc] || []).push([b, x, y]);
        });
        vus = [];
      }
      Object.keys(cases).forEach(function (kc) {
        var m = cases[kc];
        if (m.length === 1) { vus.push(m[0][0]); return; }
        var cx = 0, cy = 0, mu = 0;
        m.forEach(function (z) { cx += z[1]; cy += z[2]; if (z[0].etat === "muet" || z[0].etat === "quar") { mu++; } });
        cx /= m.length; cy /= m.length;
        var R = Vigie.rayon(m.length) * k, nom = esc(t.carteCase(m.length));
        o.push('<g class="mk" data-cellule data-amas-x="' + cx.toFixed(1) + '" data-amas-y="' + cy.toFixed(1) + '" data-amas-r="' + R.toFixed(1) + '" data-amas-n="' + m.length + '" data-amas-mu="' + mu +
          '" role="button" tabindex="0" aria-label="' + nom + '" style="cursor:pointer"><title>' + nom + "</title>" + Vigie.rond(cx, cy, m.length, mu, R, k) + "</g>");
      });
      pts = seule ? vus.concat([seule]) : vus;
    }
    pts.forEach(function (b) {
      var x = PX(b), y = PY(b);
      // data-amas : regroupement de la coquille (repères proches réunis en une pastille, séparés au zoom) ;
      // la base choisie reste toujours seule (data-amas-seul). data-etiq : son nom, écrit par la coquille à
      // partir du zoom voulu (data-etiq-zoom) et là où il ne chevauche rien (la base choisie a déjà le sien).
      var a = ' data-mp="' + esc(b.mp) + '" data-amas-x="' + x.toFixed(1) + '" data-amas-y="' + y.toFixed(1) + '" data-amas-r="' + (6 * lk).toFixed(1) + '" data-amas-mu="' + (b.etat === "muet" || b.etat === "quar" ? 1 : 0) +
        '" data-amas-nom="' + esc(b.mp + (b.lieu && b.lieu !== b.mp ? " · " + b.lieu : "")) + '"' + (b.mp === st.choisie ? " data-amas-seul" : ' data-etiq="' + esc(b.mp) + '"') + ' tabindex="0" role="button" aria-label="' + esc(b.mp + " · " + t.etats[b.etat]) + '" style="cursor:pointer;';
      var mer = b.situation === "offshore" || b.situation === "mobile";
      var trait = mer ? "var(--B)" : "var(--bg)", ep = mer ? (2.4 * k * Math.max(e, 0.6)).toFixed(1) : null, tir = b.situation === "mobile" ? ' stroke-dasharray="3 2"' : "";
      var et = function (v) { return ep || Math.max(1, v * e).toFixed(1); };
      if (b.etat === "muet" || b.etat === "quar") {
        o.push('<rect class="he mk" x="' + (x - 6 * lk).toFixed(1) + '" y="' + (y - 6 * lk).toFixed(1) + '" width="' + (12 * lk).toFixed(1) + '" height="' + (12 * lk).toFixed(1) + '" stroke-width="' + et(1.5) + '"' + tir + a + "fill:var(--err);stroke:" + trait + '"/>');
      } else if (b.etat === "valid") {
        o.push('<path class="mk" d="M' + x.toFixed(1) + " " + (y - 7 * lk).toFixed(1) + "l" + (6.5 * lk).toFixed(1) + " " + (11.5 * lk).toFixed(1) + "h" + (-13 * lk).toFixed(1) + 'z" stroke-width="' + et(1.3) + '"' + tir + a + "fill:var(--warn);stroke:" + trait + '"/>');
      } else {
        o.push('<circle class="mk" cx="' + x.toFixed(1) + '" cy="' + y.toFixed(1) + '" r="' + (5 * lk).toFixed(1) + '" stroke-width="' + et(1.3) + '"' + tir + a + "fill:var(--" + (b.etat === "live" ? "ok" : "mut") + ");stroke:" + trait + '"/>');
      }
      if (b.mp === st.choisie) { choisie = [x, y, b.mp]; }
    });
    var etiquette = "";
    if (choisie) {
      o.push('<circle class="mk" cx="' + choisie[0].toFixed(1) + '" cy="' + choisie[1].toFixed(1) + '" r="' + ((6 * e + 8) * k).toFixed(1) + '" fill="none" stroke-width="2.2" style="stroke:var(--ink);pointer-events:none"/>');
      // Nom de la base choisie : texte de la page (14 px quelle que soit la largeur de la carte), posé sur la
      // carte ; data-zoom-x et data-zoom-y : sa place dans la carte, suivie au zoom.
      etiquette = '<span aria-hidden="true" data-zoom-x="' + choisie[0].toFixed(1) + '" data-zoom-y="' + choisie[1].toFixed(1) + '" style="position:absolute;left:' + (choisie[0] / W * 100).toFixed(2) + "%;top:" +
        (choisie[1] / H * 100).toFixed(2) + "%;transform:translate(" + (choisie[0] > W * 0.75 ? "calc(-100% - 18px)" : "18px") + ",-50%);font:600 14px " + VB.MONO +
        ";color:var(--ink);background:color-mix(in srgb,var(--p) 85%,transparent);padding:2px 7px;border-radius:6px;pointer-events:none;white-space:nowrap\">" + esc(choisie[2]) + "</span>";
    }
    o.push("</svg>");
    return '<div data-zoom-cadre style="position:relative">' + VigieFond.place() + o.join("") + etiquette + Vigie.zoomBoutons(lg) + "</div>";
  }
  function legende(bases, t, hors, lg) {
    var n = {};
    bases.forEach(function (b) { n[b.etat] = (n[b.etat] || 0) + 1; });
    var it = function (svg, x) { return '<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="14" height="14" viewBox="-7 -7 14 14">' + svg + "</svg>" + x + "</span>"; };
    var it2 = function (svg, x) { return '<span style="display:inline-flex;align-items:center;gap:7px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="16" height="16" viewBox="-8 -8 16 16">' + svg + "</svg>" + x + "</span>"; };
    var l1 = [it('<circle r="5" style="fill:var(--ok)"/>', t.legende.live + " (" + (n.live || 0) + ")"),
      it('<rect x="-5.5" y="-5.5" width="11" height="11" class="he" style="fill:var(--err)"/>', t.legende.muet + " (" + ((n.muet || 0) + (n.quar || 0)) + ")"),
      it('<path d="M0 -6l6 10.5h-12z" style="fill:var(--warn)"/>', t.legende.valid + " (" + (n.valid || 0) + ")")];
    if (n.inconnu) { l1.push(it('<circle r="5" style="fill:var(--mut)"/>', t.legende.inconnu + " (" + n.inconnu + ")")); }
    var mer = bases.filter(function (b) { return b.situation === "offshore"; }).length, mob = bases.filter(function (b) { return b.situation === "mobile"; }).length;
    var l2 = [];
    if (mer) { l2.push(it2('<circle r="5" stroke-width="2.4" style="fill:var(--ok);stroke:var(--B)"/>', t.sit.offshore + " (" + mer + ")")); }
    if (mob) { l2.push(it2('<circle r="5" stroke-width="2.4" stroke-dasharray="3 2" style="fill:var(--ok);stroke:var(--B)"/>', t.sit.mobile + " (" + mob + ")")); }
    return '<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:12px">' + l1.join("") + "</div>" +
      (l2.length ? '<div style="display:flex;gap:6px 18px;flex-wrap:wrap;margin-top:8px">' + l2.join("") + "</div>" : "") +
      // Bases de la zone trop loin de sa partie principale (outre-mer) : pas sur la carte, dites ici.
      (hors ? '<p data-hors style="margin:10px 0 0;font-size:13px;line-height:1.5;color:var(--ink2)">' + esc(t.hors(VB.nb(hors, 0, lg), hors)) + "</p>" : "") +
      '<p style="margin:8px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t.zoomAide + "</p>";
  }

  // ---- morceaux de la page
  var GENRE = { live: "ok", muet: "err", valid: "warn", quar: "err", inconnu: "mut" };
  function altTexte(v, lg) { return v === null ? "—" : VB.nb(Math.round(v), 0, lg); }
  function zoneTexte(b, lg, d) {
    var p = b.pays ? nomPays(d, b.pays.id, lg) : null;
    return [p, b.region ? b.region.name : null].filter(Boolean).join(" · ") || "—";
  }
  function filtres(d, lg, t, zb) {
    var n = function (f) { return zb.filter(f).length; };
    // Fil Monde › continent › pays › région : chaque niveau au-dessus de la zone choisie y ramène.
    var aller = function (z) { return function () { st.zoneAuto = false; st.zone = z; st.debut = 0; st.choisie = null; rendre(); }; };
    var niveaux = [[esc(t.monde), null]];
    if (st.zone) {
      var cont = st.zone.pays ? contCle(d, st.zone.pays) : st.zone.cont, pays = st.zone.pays;
      if (cont) { niveaux.push([esc(nomCont(cont, lg)), { cont: cont }]); }
      if (pays) { niveaux.push([esc(nomPays(d, pays, lg)), { cont: cont, pays: pays, region: null }]); }
      if (st.zone.region) { niveaux.push([esc(nomRegion(d, st.zone.region)), null]); }
    }
    // Niveaux plus bas quand il n'y a pas de choix à faire (un seul continent, un seul pays) : le fil les garde,
    // « Monde › Europe › France » reste entier et chaque nom se clique.
    var ici = niveaux.length - 1, seul = function (f, de) {
      var k = {};
      d.items.forEach(function (b) { if (de(b) && f(b)) { k[f(b)] = 1; } });
      var l = Object.keys(k);
      return l.length === 1 ? l[0] : null;
    };
    if (!st.zone || !st.zone.pays) {
      var c1 = st.zone ? st.zone.cont : seul(function (b) { return b.cont; }, function () { return true; });
      if (c1 && !st.zone) { niveaux.push([esc(nomCont(c1, lg)), { cont: c1 }]); }
      var p1 = c1 ? seul(function (b) { return b.pays ? b.pays.id : ""; }, function (b) { return b.cont === c1; }) : null;
      if (p1) { niveaux.push([esc(nomPays(d, p1, lg)), { cont: c1, pays: p1, region: null }]); }
    }
    var zone = "", parts = niveaux.map(function (n, i) {
      if (i === ici) { return ["<b>" + n[0] + "</b>", null]; }
      zone += VB.on(aller(n[1]));
      return [n[0], ""];
    });
    zone += VB.fil(parts, t.fil);
    // Zones du niveau en dessous, pour descendre : continents (Monde), pays (continent), régions (pays).
    var sous = {}, noms = {}, suite = null;
    d.items.forEach(function (b) {
      if (!st.zone) {
        if (b.cont) { sous[b.cont] = (sous[b.cont] || 0) + 1; noms[b.cont] = nomCont(b.cont, lg); }
      } else if (!st.zone.pays) {
        if (b.cont === st.zone.cont && b.pays) { sous[b.pays.id] = (sous[b.pays.id] || 0) + 1; }
      } else if (!st.zone.region && b.pays && b.pays.id === st.zone.pays && b.region) {
        sous[b.region.id] = (sous[b.region.id] || 0) + 1; noms[b.region.id] = b.region.name;
      }
    });
    if (st.zone && !st.zone.pays) { Object.keys(sous).forEach(function (id) { noms[id] = nomPays(d, id, lg); }); }
    if (!st.zone) { suite = function (k) { return { cont: k }; }; }
    else if (!st.zone.pays) { suite = function (k) { return { cont: st.zone.cont, pays: k, region: null }; }; }
    else { suite = function (k) { return { cont: st.zone.cont, pays: st.zone.pays, region: k }; }; }
    var cles = Object.keys(sous).sort(function (a, b) { return String(noms[a]).localeCompare(String(noms[b]), lg); });
    if (cles.length > 1 || (cles.length === 1 && !(st.zone && st.zone.pays))) {
      cles.forEach(function (id) { zone += VB.on(aller(suite(id))); });
      zone += '<div style="margin-top:10px">' + VB.puces(cles.map(function (id) { return [id, esc(noms[id]), sous[id], false]; }), t.zone) + "</div>";
    }
    var etats = [["", t.toutes, zb.length], ["live", t.diffusent, n(function (b) { return b.etat === "live"; })],
      ["muet", suiteMuettes ? t.diffusionMuette : t.muettes, suiteMuettes && !d.diffusionConnue ? "—" : n(function (b) { return etatCorrespond(b, "muet"); })],
      ["valid", t.avalider, n(function (b) { return b.etat === "valid"; })]];
    if (n(function (b) { return b.etat === "quar"; })) { etats.push(["quar", t.quarantaine, n(function (b) { return b.etat === "quar"; })]); }
    if (n(function (b) { return b.etat === "inconnu"; })) { etats.push(["inconnu", t.inconnus, n(function (b) { return b.etat === "inconnu"; })]); }
    // Compter sur toute la zone, avant les filtres de la liste. Une base peut cumuler
    // plusieurs motifs NEAR distincts (VNear.places).
    var situations = Object.create(null), orig = Object.create(null), motifs = Object.create(null), nonRens = 0;
    zb.forEach(function (b) {
      if (b.situation) { situations[b.situation] = (situations[b.situation] || 0) + 1; }
      else { nonRens++; }
      orig[b.origine] = (orig[b.origine] || 0) + 1;
      b.nears.forEach(function (k) { motifs[k] = (motifs[k] || 0) + 1; });
    });
    var sits = SIT.map(function (s) { return [s, t.sit[s], situations[s] || 0, st.sit === s]; });
    if (nonRens) { sits.push(["unset", t.nonRens, nonRens, st.sit === "unset"]); }
    var champ = function (id, aria, v) {
      return '<label for="' + id + '" style="position:absolute;left:-9999px">' + aria + '</label><input id="' + id + '" inputmode="numeric" value="' + esc(v) +
        '" style="width:76px;height:40px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);font:14px \'IBM Plex Mono\',ui-monospace,monospace;text-align:center">';
    };
    var pc = function (v) { return Math.max(0, Math.min(100, (v + 10) / 3010 * 100)); };
    var a = pc(Math.min(st.amin, st.amax)), b2 = pc(Math.max(st.amin, st.amax));
    var alt = '<div style="display:flex;align-items:center;gap:12px;flex-wrap:wrap"><span style="font-size:13px;color:var(--mut)">' + t.de + "</span>" + champ("balta", t.altMin, st.amin) +
      '<span style="font-size:13px;color:var(--mut)">' + t.a + "</span>" + champ("baltb", t.altMax, st.amax) + '<span style="font-size:13px;color:var(--mut)">m</span>' +
      '<span aria-hidden="true" style="position:relative;flex:1 1 160px;min-width:120px;height:6px;border-radius:3px;background:var(--line)"><span style="position:absolute;left:' + Math.round(a) + "%;width:" + Math.round(b2 - a) +
      '%;top:0;height:6px;border-radius:3px;background:var(--ink2)"></span><span style="position:absolute;left:calc(' + a.toFixed(1) + '% - 9px);top:-6px;width:18px;height:18px;border-radius:50%;background:var(--ink);border:3px solid var(--bg)"></span>' +
      '<span style="position:absolute;left:calc(' + b2.toFixed(1) + '% - 9px);top:-6px;width:18px;height:18px;border-radius:50%;background:var(--ink);border:3px solid var(--bg)"></span></span></div>';
    var recherche = '<label for="bq" style="position:absolute;left:-9999px">' + t.recherche + '</label><input id="bq" type="search" placeholder="' + esc(t.rechercheAide) + '" value="' + esc(st.q) +
      '" style="height:44px;width:100%;max-width:360px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);padding:0 12px;font:14px Verdana,Geneva,\'DejaVu Sans\',sans-serif">';
    var origines = Object.keys(t.origines).map(function (o) { return [o, t.origines[o], o ? orig[o] || 0 : zb.length, st.origine === o]; });
    var qc = '<label for="bqc" style="display:flex;align-items:center;gap:10px;min-height:40px;font-size:13.5px;color:var(--ink2);cursor:pointer"><input id="bqc" type="checkbox"' + (st.qc ? " checked" : "") +
      ' style="width:20px;height:20px;accent-color:var(--ink)">' + t.qcSeul + "</label>";
    var nears = [["", t.toutes, zb.length, !st.near]];
    ["oui", "attente", "retiree", "deplacee", "reservee"].forEach(function (k) {
      var x = motifs[k] || 0;
      if (x || k === "oui" || st.near === k) { nears.push([k, t.nearFiltre[k], x, st.near === k]); }
    });
    var regPuces = function (items, f) { items.forEach(function (x) { VB.on(function () { f(x[0]); st.debut = 0; rendre(); }); }); return items; };
    regPuces(etats, function (k) { st.etat = k; });
    regPuces(nears, function (k) { st.near = k; });
    regPuces(sits, function (k) { st.sit = st.sit === k ? "" : k; });
    regPuces(origines, function (k) { st.origine = k; });
    var par = '<label for="bpar" style="position:absolute;left:-9999px">' + t.parPage + '</label><select id="bpar" style="height:44px;border-radius:10px;border:1px solid var(--line);background:var(--p2);color:var(--ink);padding:0 12px;font:14px Verdana,Geneva,\'DejaVu Sans\',sans-serif">' +
      PAR_PAGE.map(function (x) { return "<option" + (x === st.parPage ? " selected" : "") + ">" + x + "</option>"; }).join("") + "</select>";
    // L'altitude est un seul filtre à deux bornes. La taille des pages ne filtre pas la liste.
    var actifs = [st.near, st.sit, st.amin !== -10 || st.amax !== 3000, st.origine, st.qc].filter(Boolean).length;
    var compte = actifs ? " · " + actifs + (lg === "en" ? " active" : actifs > 1 ? " actifs" : " actif") : "";
    var corps = VB.frow(t.recherche, recherche) + VB.frow(t.trier, VB.sel("btri", t.trier, t.tris, st.tri)) +
      VB.frow(t.zone, zone) + VB.frow(t.etat, VB.puces(etats.map(function (e) { return [e[0], e[1], e[2], st.etat === e[0]]; }), t.etat)) +
      '<details class="base-pli" id="b-filtres"><summary>' + t.plusFiltres + compte + '<small>' + t.near + ' · ' + t.situation + ' · ' + t.altitude + ' · ' + t.plusDroite + '</small></summary>' +
      VB.frow(t.near, VB.puces(nears, t.near)) +
      VB.frow(t.situation, VB.puces(sits, t.situation)) + VB.frow(t.altitude, alt) +
      VB.frow(t.origine, VB.puces(origines, t.origine)) + VB.frow(t.qc, qc) + VB.frow(t.parPage, par) + "</details>";
    return VB.card("search", t.filtrer, VB.nouveau(lg), corps, "c5 base-filtres");
  }
  function cote(d, zb, lg, t) {
    var b = d.items.find(function (x) { return x.mp === st.choisie; });
    var corps = "";
    if (b) {
      corps = '<div style="display:flex;flex-direction:column;gap:6px;margin-bottom:14px"><span style="font-family:' + VB.DISP + ';font-size:22px;font-weight:600">' + esc(b.lieu) + (b.demo ? Vigie.fictif(lg) : "") + "</span>" +
        '<div style="display:flex;gap:8px;flex-wrap:wrap">' + VB.chipc(GENRE[b.etat], t.etats[b.etat]) +
        (b.sansProprio ? '<span style="font-size:13px;color:var(--mut);align-self:center">' + t.sansProprio + "</span>"
          : b.proprio ? '<span style="font-size:13px;color:var(--mut);align-self:center">' + esc(t.proprio(b.proprio)) + "</span>" : "") + "</div></div>" +
        VB.kv(t.zoneK, esc(zoneTexte(b, lg, d))) + VB.kv(t.sitK, b.situation ? t.sit[b.situation] : "—") + VB.kv(t.altK, b.alt === null ? "—" : altTexte(b.alt, lg) + " m") +
        VB.kv(t.mvK, ligneMv(b, lg, t, d)[0], ligneMv(b, lg, t, d)[1]) + VB.kv(t.roversK, VB.nb(b.rovers, 0, lg)) + VB.kv(t.signalK, b.signal === null ? "—" : VB.nb(Math.round(b.signal), 0, lg) + " dB-Hz") +
        '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:16px">' + VB.lienBtn("base.html#" + encodeURIComponent(b.mp), t.ouvrir, "arrow") +
        (d.me.role === "admin" || d.me.role === "operator" ? VB.on(function () { VB.prevenir(CTX.main, b.mp, CTX.outils); }) + VB.btn(t.prevenir, "", false, b.demo ? " disabled" : "") : "") + "</div>";
    }
    var zn = nomZone(d, lg);
    // Rang dans « À regarder » : muettes, quarantaine, bases qui bougent autrement, à valider.
    var rangR = function (x) { var r = RANG[x.etat]; return r <= 1 ? r : autre(x) ? 1.5 : r; };
    var autre = function (x) { var m = mesure(x); return !!m && m.status === "autrement"; };
    var regard = zb.filter(function (x) { return x.etat === "muet" || x.etat === "valid" || x.etat === "quar" || autre(x); })
      .sort(function (x, y) { return rangR(x) - rangR(y) || (y.silent || 0) - (x.silent || 0) || ecartMv(y) - ecartMv(x); }).slice(0, 5);
    var rien = !zb.length ? t.aucuneRien : diffusionInconnue(d) ? t.diffusionInj : t.rienARegarder;
    corps += '<div style="margin-top:22px;font-size:13px;font-weight:600;margin-bottom:4px">' + esc(t.aRegarder(lieuZone(d, lg))) .trim() + "</div>" +
      (regard.length ? regard.map(function (x) {
        var bouge = (x.etat === "live" || x.etat === "inconnu") && autre(x);
        var w = bouge ? (mesure(x).comparison === "voisines" ? t.bougeVois : t.bougePlaque) : x.etat === "valid" ? t.aValider : x.etat === "quar" ? t.enQuar : typeof x.silent === "number" ? t.muetteDepuis(VB.duree(x.silent, lg)) : t.muetteInc;
        return '<div style="display:flex;justify-content:space-between;gap:10px;padding:10px 0;border-top:1px solid var(--line)"><span><b style="font-family:' + VB.MONO + '">' + esc(x.mp) +
          '</b> <span style="color:var(--ink2)">' + esc(x.lieu) + "</span></span>" + VB.pill(bouge ? "warn" : GENRE[x.etat], w) + "</div>";
      }).join("") : '<p style="margin:0;padding:10px 0;border-top:1px solid var(--line);font-size:13.5px;color:var(--ink2)">' + rien + "</p>");
    return VB.card("antenna", t.choisie, b ? esc(b.mp) : "", corps, d.me.role === "admin" || d.me.role === "operator" ? "c5" : "c12");
  }
  function liste(d, l, lg, t, gestion) {
    var page = l.slice(st.debut, st.debut + st.parPage);
    var inconnue = diffusionInconnue(d);
    var pastilleEtat = function (b) {
      var doubleEtat = suiteMuettes && st.etat === "muet" && b.etat !== "muet";
      return VB.pill(GENRE[b.etat], (doubleEtat ? t.etats.muet + " · " : "") + t.etats[b.etat], doubleEtat);
    };
    var corps;
    if (inconnue) {
      corps = VB.vide("inconnu", t.diffusionInconnue, t.diffusionInj);
    } else if (!d.items.length) {
      corps = d.me.role === "owner" ? VB.vide("vide", t.mienneTitre, t.mienneListe) : VB.vide("vide", t.videTitre, t.videListe);
    } else if (!l.length) {
      corps = '<p style="margin:0;font-size:14px;color:var(--ink2)">' + t.aucune + "</p>";
    } else if (VB.tel()) {
      corps = page.map(function (b) {
        return VB.ligneTel('<span>' + (gestion ? coche(b, t) : "") + '<a href="base.html#' + encodeURIComponent(b.mp) + '" style="color:var(--ink)"><b style="font-family:' + VB.MONO + '">' + esc(b.mp) + '</b></a>' + (b.demo ? Vigie.fictif(lg) : "") + (b.lieu && b.lieu !== b.mp ? ' <span style="color:var(--ink2);font-weight:400">' + esc(b.lieu) + "</span>" : "") + "</span>",
            pastilleEtat(b), (b.near && b.near !== "oui" ? VNear.pastille(b.near, lg) + " " : "") + [b.situation ? t.sit[b.situation] : "—", b.alt === null ? "—" : altTexte(b.alt, lg) + " m", esc(texteMv(b, lg, t)), t.rovers(b.rovers)].join(" · "));
      }).join("");
    } else {
      var tetes = t.cols;
      corps = VB.tableau(tetes, page.map(function (b) {
        return '<tr><td class="m">' + (gestion ? coche(b, t) : "") + '<a href="base.html#' + encodeURIComponent(b.mp) + '" style="color:var(--ink);text-decoration:underline;text-underline-offset:3px">' + esc(b.mp) + "</a>" + (b.demo ? Vigie.fictif(lg) : "") + "</td>" +
          "<td>" + esc(b.lieu) + "</td><td>" + (b.situation ? t.sit[b.situation] : "—") + '</td><td class="m" style="text-align:right">' + altTexte(b.alt, lg) + "</td><td>" + caseMv(b, lg, t) + "</td>" +
          "<td>" + pastilleEtat(b) + "</td><td>" +
          (b.near === "oui" ? '<span class="base-servie">' + VNear.pastille(b.near, lg) + "</span>" : VNear.pastille(b.near, lg)) + '</td><td class="m">' + VB.nb(b.rovers, 0, lg) + "</td></tr>";
      }), 1040);
    }
    if (l.length) {
      var fin = Math.min(l.length, st.debut + st.parPage);
      var aller = function (n) { return function () { st.debut = Math.max(0, st.debut + n * st.parPage); rendre(); }; };
      corps += VB.pager(t.pages(st.debut + 1, fin, l.length),
        VB.on(aller(-1)) + VB.btn(t.precedentes, "", false, st.debut <= 0 ? " disabled" : ""),
        VB.on(aller(1)) + VB.btn(t.suivantes, "arrow", false, fin >= l.length ? " disabled" : ""));
    }
    return VB.card("antenna", t.liste(esc(nomZone(d, lg))), VB.nb(inconnue ? null : l.length, 0, lg), corps, "c12 base-liste");
  }
  // Case d'une ligne, pour les actions groupées. Base fictive (mode démonstration) : aucune action possible.
  function coche(b, t) {
    return '<label class="nr-co"><input type="checkbox" data-coche="' + esc(b.mp) + '"' + (st.sel[b.mp] && !b.demo ? " checked" : "") + (b.demo ? " disabled" : "") + ' aria-label="' + esc(t.cocher(b.mp)) + '"></label>';
  }
  function altitude(d, zb, lg, t) {
    var avec = zb.filter(function (b) { return b.alt !== null; });
    if (!avec.length) { return VB.card("flux", t.altTitre, esc(nomZone(d, lg)), VB.vide("inconnu", t.inconnu, t.altVide), "c6"); }
    var bornes = [50, 200, 500, 1000, 2000, Infinity], n = [0, 0, 0, 0, 0, 0];
    avec.forEach(function (b) { for (var i = 0; i < bornes.length; i++) { if (b.alt < bornes[i]) { n[i]++; break; } } });
    var ell = avec.some(function (b) { return !b.ortho; });
    return VB.card("flux", t.altTitre, esc(nomZone(d, lg)), VB.barres(t.tranches.map(function (x, i) { return [x, n[i], VB.nb(n[i], 0, lg)]; }), "var(--G)") +
      (ell ? '<p style="margin:10px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + t.altEllipsoide + "</p>" : ""), "c6");
  }
  function mouvement(d, zb, lg, t) {
    if (!d.mvLu) { return VB.card("eye", t.mvTitre, t.mvDroite, VB.vide("inconnu", t.inconnu, t.mvInj), "c6"); }
    var n = { comme: 0, vois: 0, autre: [], mobile: 0, peu: 0 };
    zb.forEach(function (b) {
      var m = mesure(b);
      if (b.mv && b.mv.mobile) { n.mobile++; } else if (m && m.status === "autrement") { n.autre.push(b.mp); } else if (m && m.comparison === "voisines") { n.vois++; } else if (m) { n.comme++; } else { n.peu++; }
    });
    var nb = function (x) { return VB.nb(x, 0, lg); };
    var autres = n.autre.length ? nb(n.autre.length) + " · " + n.autre.slice(0, 4).join(", ") + (n.autre.length > 4 ? "…" : "") : nb(0);
    return VB.card("eye", t.mvTitre, t.mvDroite, '<p style="margin:0 0 10px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + t.mvTexte + "</p>" +
      VB.kv(t.mvComme, nb(n.comme), "var(--okt)") + VB.kv(t.mvCommeV, nb(n.vois), "var(--okt)") + VB.kv(t.mvAutre, esc(autres), "var(--warnt)") +
      VB.kv(t.mvMobiles, esc(t.mvHors(nb(n.mobile))), "var(--ink)") + VB.kv(t.mvPeu, nb(n.peu), "var(--ink)"), "c6");
  }
  function groupe(l, lg, t, d) {
    var n = Object.keys(st.sel).length;
    var h = '<p style="margin:0 0 12px;font-size:13.5px;line-height:1.55;color:var(--ink2)">' + t.groupeAide + "</p>" + VNear.avisHtml(st.avis, lg) +
      '<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:center">' + VB.sel("bact", t.action, [["", t.choisirAction]].concat(t.actions), st.action);
    var haut = t.groupe, nombre = esc(t.groupeDroite(n));
    var panneau = function (contenu) {
      if (!VB.tel()) { return VB.card("sliders", haut, nombre, contenu, "c7 nr-lot"); }
      return '<details class="p c12 nr-lot base-pli" id="b-groupe"><summary>' + haut + '<small>' + nombre + "</small></summary>" + contenu + "</details>";
    };
    if (st.lot) { return panneau(h + "</div>" + lotNear(lg, t)); }
    return panneau(h +
      VB.on(function () { appliquer("sel"); }) + VB.btn(esc(t.surSel(n)), "", true) +
      (diffusionInconnue(d) ? "" : VB.on(function () { appliquer("filtre"); }) + VB.btn(esc(t.surFiltre(VB.nb(l.length, 0, lg))), "", false)) +
      VB.on(function () { st.sel = {}; rendre(); }) + VB.btn(t.vider) + "</div>");
  }
  // ---- NEAR en lot : aperçu, puis enregistrement. Les bases du panneau sont celles du moment du clic.
  function lotOuvrir(mps, exclure) {
    st.avis = VNear.oublier(st.avis);
    st.lot = VNear.preparer(mps, exclure, CTX.outils.api, rendre);
    rendre();
  }
  function lotFermer() {
    st.lot = null; rendre();
    var el = CTX.main && CTX.main.querySelector("#bact");
    if (el) { el.focus(); }
  }
  function lotEcrire(mps, exclure) {
    return CTX.outils.api("/api/v1/bases/bulk", { methode: "POST", corps: { mountpoints: mps, set: { near_excluded: exclure } } }).then(function (r) { CTX.outils.rafraichir(); return r; });
  }
  function lotEnregistrer() {
    var p = st.lot;
    if (p.enCours) { return; }
    // Un motif perdu en rendant une base ne revient pas avec « Annuler » : dit alors.
    var motifs = {};
    CTX.d.items.forEach(function (b) { if (b.motif) { motifs[b.mp] = true; } });
    p.enCours = true; p.erreur = ""; rendre();
    lotEcrire(p.mps, p.exclure).then(function (r) {
      var x = (r && r.near) || {}, ch = x.changed || [];
      var dire = function (k) { return T[k].nearFait(p.exclure, VB.nb(ch.length, 0, k), ch.length) + (x.skipped ? " " + T[k].nearCote(x.skipped) : ""); };
      var o = { api: CTX.outils.api, rendre: rendre, retour: "#bact" };
      st.avis = VNear.avis({ fr: dire("fr"), en: dire("en") }, r, ch.length ? function () {
        var perdu = !p.exclure && ch.some(function (mp) { return motifs[mp]; }), fin = function (k) { return VNear.T[k].annule + (perdu ? " " + T[k].nearMotifs : ""); };
        lotEcrire(ch, !p.exclure).then(function (r2) { VNear.oublier(st.avis); st.avis = VNear.avis({ fr: fin("fr"), en: fin("en") }, r2, null, o); rendre(); VNear.focus(o); },
          function (e) { st.avis = VNear.oublier(st.avis); VB.annonce("err", VB.refus(e, lg())); rendre(); VNear.focus(o); });
      } : null, o);
      lotFermer();
    }, function (e) { p.enCours = false; p.erreur = VB.refus(e, lg()); rendre(); });
  }
  function lotNear(l, t) {
    var p = st.lot, k = p.mps.length, ex = p.exclure, nb = VB.nb(k, 0, l);
    var noms = p.mps.slice(0, 8).join(", ") + (k > 8 ? t.nearAutres(k - 8) : "") + ".";
    return VNear.panneau(p, { titre: t.nearT(ex, nb, k), texte: t.nearX(ex), rendre: rendre, fermer: lotFermer, enregistrer: lotEnregistrer, bouton: t.nearB(ex, nb, k),
      notes: function (ap) {
        var deja = ap.selected - ap.changed - ap.skipped;
        return ['<span style="font-family:' + VB.MONO + '">' + esc(noms) + "</span>"].concat(deja > 0 ? [t.nearDeja(deja, ex)] : [], ap.skipped > 0 ? [t.nearCote(ap.skipped)] : [], !ex && ap.still_out > 0 ? [t.nearReste(ap.still_out)] : []);
      } }, l);
  }

  // Bases de ce compte encore sans accord, dont la case est connue (sans position, il n'y a rien à montrer ni
  // à envoyer). Vide si la météo n'est pas proposée, si la source choisie n'est pas Open-Meteo, ou si c'est le serveur
  // inclus dans le hub : aucune position n'est envoyée, il n'y a rien à demander.
  function sansAccord() {
    var a = ACC.doc;
    if (!a || a.enabled !== true || a.consent_required === false || a.source !== "open-meteo" || !Array.isArray(a.bases)) { return []; }
    return a.bases.filter(function (b) { return !b.consent && b.cell; }).map(function (b) { return { mp: b.mountpoint, cell: b.cell }; });
  }
  function bandeauMeteo(t) {
    var l = sansAccord();
    if (!l.length) { return ""; }
    // Bases sans accord écartées faute de position : dites, sinon on les croirait déjà d'accord.
    var k = ACC.doc.bases.filter(function (b) { return !b.consent && !b.cell; }).length;
    var ouvrir = VB.on(function () { VB.accordMeteo(CTX.main, CTX.outils, sansAccord(), ACC.doc.grid_deg, function () { CTX.outils.rafraichir(); }); });
    return '<section data-bandeau-meteo class="p" style="display:flex;align-items:center;justify-content:space-between;gap:12px 18px;flex-wrap:wrap;margin-bottom:18px"><p style="margin:0;font-size:15px;line-height:1.5">' +
      esc(t.meteoOffre(l.length, ACC.doc.bases.length) + (k ? t.meteoSansPos(k) : "")) + "</p>" + ouvrir + VB.btn(t.meteoVoir, "", true, ' id="bmeteo"') + "</section>";
  }

  function contenu(lg, d) {
    var t = T[lg];
    VB.reg();
    choisirZoneAuto(d);
    var zb = d.items.filter(dansZone);
    var l = trier(filtrees(d));
    if (st.debut >= l.length) { st.debut = Math.max(0, Math.floor((l.length - 1) / st.parPage) * st.parPage); }
    if (!st.choisie || !zb.some(function (b) { return b.mp === st.choisie; })) { st.choisie = l.length ? l[0].mp : zb.length ? trier(zb)[0].mp : null; }
    var gestion = d.me.role === "admin" || d.me.role === "operator";
    var zn = nomZone(d, lg);
    var intro = d.me.role === "owner" && !d.items.length ? t.mienneTitre + "." : t.intro(VB.nb(zb.length, 0, lg), lieuZone(d, lg), VB.nb(d.total, 0, lg));
    var tete = VB.on(function () { exporter(CTX.d); }) + VB.btn(t.exporter, "down", false, diffusionInconnue(d) ? " disabled" : "") +
      (gestion ? VB.on(function () { relier(CTX.main, CTX.outils); }) + VB.btn(t.relier, "plus", true) : "");
    var meteo = bandeauMeteo(t);
    var f = filtres(d, lg, t, zb);
    var cad = cadre(d, zb);
    var actives = zb.filter(function (b) { return b.etat === "live"; }).length;
    var fictives = zb.length && zb.every(function (b) { return b.demo; });
    var inconnues = diffusionInconnue(d) || (!fictives && d.casterUp === false) || zb.some(function (b) { return b.etat === "inconnu"; });
    var ton = inconnues ? "" : actives === zb.length ? "ok" : "warn";
    var bilan = zb.length ? '<div class="bilan-page" data-etat="' + ton + '">' + t.diffusent + " · " +
      (inconnues ? "—" : VB.nb(actives, 0, lg)) + " / " + VB.nb(zb.length, 0, lg) + (inconnues ? " · " + t.inconnus : "") + (fictives ? Vigie.fictif(lg) : "") + "</div>" : "";
    var plan = VB.card("pin", t.carte(esc(zn)), esc(t.positions(zb.filter(function (b) { return b.lat !== null && b.lon !== null; }).length)),
      carte(d, zb, lg, t, cad) + legende(zb, t, cad.hors, lg), "c7");
    var choix = cote(d, zb, lg, t), actions = gestion ? groupe(l, lg, t, d) : "";
    // Deux colonnes indépendantes : la fiche suit les filtres même si la carte est haute.
    // Sur téléphone, la carte précède toujours la fiche et les actions restent voisines de la liste.
    var panneaux = VB.tel() ? f + plan + choix + actions :
      '<div class="c5 base-colonne">' + f + choix + '</div><div class="c7 base-colonne">' + plan + actions + "</div>";
    return VB.ph(t.titre, esc(intro), tete) + bilan + meteo +
      '<div class="g base-reseau">' + (!fictives && d.casterUp === false ? '<div class="c12">' + VB.msg("mut", t.casterMuet) + "</div>" : "") +
      panneaux + liste(d, l, lg, t, gestion) + "</div>" +
      '<!-- vigie:ajouts --><div class="g">' + altitude(d, zb, lg, t) + mouvement(d, zb, lg, t) + "</div>" +
      absentes(d, lg, t, gestion);
  }

  // ---- entrées absentes de la table des sources (propre au hub C) : liste, archiver, rétablir.
  function absentes(d, lg, t, gestion) {
    var a = d.absentes;
    if (!a || (!a.items.length && !(a.reglage && a.reglage.relayees))) { return ""; }
    var j = a.reglage && typeof a.reglage.absence_jours === "number" ? a.reglage.absence_jours : 7;
    var l = a.items, debut = Math.min(st.absDebut || 0, Math.max(0, l.length - 1)), page = l.slice(debut, debut + 25);
    var corps = '<p style="margin:0 0 12px;font-size:14px;line-height:1.55;color:var(--ink2)">' + esc(t.absIntro(j)) + "</p>" +
      (a.reglage && a.reglage.relayees ? VB.msg("warn", esc(t.absRelayees)) : "");
    var action = function (b) {
      if (!gestion) { return "—"; }
      var arch = b.state === "archived";
      return VB.on(function () { changerAbsente(b.mountpoint, arch); }) + VB.btn(arch ? t.retablir : t.archiver, "", false, ' aria-label="' + esc((arch ? t.retablir : t.archiver) + " " + b.mountpoint) + '"');
    };
    if (!l.length) {
      corps += '<p style="margin:0;font-size:14px;color:var(--ink2)">' + esc(t.absVide) + "</p>";
    } else {
      corps += VB.tableau(t.absCols, page.map(function (b) {
        return '<tr><td class="m">' + esc(b.mountpoint) + "</td><td>" + esc(b.identifier || "—") + '</td><td class="m">' + esc(b.country || "—") + "</td><td>" +
          esc(VB.quand(b.listed_at, lg, true)) + "</td><td>" + esc(VB.quand(b.absent_since, lg, true)) + "</td><td>" +
          VB.pill(b.state === "archived" ? "mut" : "warn", b.state === "archived" ? t.archivee : t.absente) + "</td><td>" + action(b) + "</td></tr>";
      }), 820);
      if (l.length > 25) {
        var fin = Math.min(l.length, debut + 25);
        var aller = function (n) { return function () { st.absDebut = Math.max(0, debut + n * 25); rendre(); }; };
        corps += VB.pager(t.pages(debut + 1, fin, l.length),
          VB.on(aller(-1)) + VB.btn(t.precedentes, "", false, debut <= 0 ? " disabled" : ""),
          VB.on(aller(1)) + VB.btn(t.suivantes, "arrow", false, fin >= l.length ? " disabled" : ""));
      }
    }
    return '<div class="g" id="absentes">' + VB.card("clock", t.absTitre, esc(t.absDroite(l.length)), corps, "c12") + "</div>";
  }
  // Archiver : DELETE /api/v1/bases/{mp} ; rétablir : POST /api/v1/bases/{mp}/state {"state": "active"}.
  function changerAbsente(mp, archivee) {
    var t = T[lg()], o = CTX.outils;
    if (!o) { return; }
    var chemin = "/api/v1/bases/" + encodeURIComponent(mp);
    (archivee ? o.api(chemin + "/state", { methode: "POST", corps: { state: "active" } }) : o.api(chemin, { methode: "DELETE" })).then(function () {
      VB.annonce("ok", archivee ? t.absRetablie(mp) : t.absArchivee(mp));
      if (o.rafraichir) { o.rafraichir(); } else { rendre(); }
    }, function (e) { VB.annonce("err", t.absEchec(VB.refus(e, lg()))); });
  }

  // ---- actions
  var MP_RE = /^[A-Za-z0-9_.-]{1,100}$/;
  function lg() { return document.documentElement.lang === "en" ? "en" : "fr"; }
  function relier(main, outils, distante) {
    var t = T[lg()];
    outils.api("/api/v1/benches").catch(function () { return []; }).then(function (bancs) {
      var noms = (Array.isArray(bancs) ? bancs : []).map(function (b) { return [b.name, esc(b.name)]; });
      var dlg = VB.dialogue(main, t.nvTitre, "<p>" + t.nvIntro + "</p>" + '<div id="nv-msg"></div>' +
        '<div class="fg fg2" style="margin-top:14px">' + VB.champ("nv-mp", t.mp, { aide: t.mpAide, auto: "off" }) + VB.champ("nv-or", t.nvOrigine, { options: t.nvOrigines, valeur: distante ? "remote" : "local" }) +
        VB.champ("nv-id", t.ident, { aide: t.identAide, auto: "off" }) + VB.champ("nv-banc", t.banc, { options: [["", t.bancAucun]].concat(noms), valeur: "" }) +
        VB.champ("nv-lat", t.lat, { mode: "decimal", auto: "off" }) + VB.champ("nv-lon", t.lon, { mode: "decimal", auto: "off" }) + "</div>" +
        '<div class="fg fg2" id="nv-distant" style="margin-top:12px"' + (distante ? "" : " hidden") + '>' + VB.champ("nv-hote", t.hote, { auto: "off" }) + VB.champ("nv-port", t.port, { mode: "numeric", valeur: "2101", auto: "off" }) +
        VB.champ("nv-user", t.user, { auto: "off" }) + VB.champ("nv-mdp", t.mdp, { type: "password", auto: "new-password" }) + "</div>",
        VB.btn(t.annuler, "", false, " data-fermer") + VB.btn(t.creer, "plus", true, " data-creer"));
      var v = function (id) { return dlg.querySelector("#" + id).value.trim(); };
      var dire = function (x) { dlg.querySelector("#nv-msg").innerHTML = VB.msg("err", esc(x)); };
      dlg.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
      dlg.querySelector("#nv-or").addEventListener("change", function () { dlg.querySelector("#nv-distant").hidden = v("nv-or") !== "remote"; });
      dlg.querySelector("[data-creer]").addEventListener("click", function (ev) {
        var b = ev.currentTarget, corps = { mountpoint: v("nv-mp"), origin: v("nv-or") };
        if (!MP_RE.test(corps.mountpoint)) { dire(t.mpFaux); return; }
        if (v("nv-id")) { corps.identifier = v("nv-id"); }
        if (v("nv-banc")) { corps.bench = v("nv-banc"); }
        var la = v("nv-lat").replace(",", "."), lo = v("nv-lon").replace(",", ".");
        if (la) { if (!(Number(la) >= -90 && Number(la) <= 90)) { dire(t.latFausse); return; } corps.lat = Number(la); }
        if (lo) { if (!(Number(lo) >= -180 && Number(lo) <= 180)) { dire(t.lonFausse); return; } corps.lon = Number(lo); }
        if (corps.origin === "remote") {
          if (!v("nv-hote")) { dire(t.hoteManque); return; }
          var port = Number(v("nv-port") || 2101);
          if (!Number.isInteger(port) || port < 1 || port > 65535) { dire(t.portFaux); return; }
          corps.remote_host = v("nv-hote"); corps.remote_port = port;
          if (v("nv-user")) { corps.remote_user = v("nv-user"); }
          if (dlg.querySelector("#nv-mdp").value) { corps.remote_password = dlg.querySelector("#nv-mdp").value; }
        }
        b.disabled = true;
        outils.api("/api/v1/bases", { methode: "POST", corps: corps }).then(function (r) {
          VB.fermerDialogue();
          VB.annonce(r && r.caster_reloaded === false ? "warn" : "ok", t.creee(r.mountpoint) + (r && r.caster_reloaded === false ? " " + t.recharge : ""));
          var c = r && r.source_credentials;
          if (c) {
            var s = VB.dialogue(main, t.secret, "<p>" + t.secretIntro + "</p>" + VB.kv(esc(t.mp), esc(c.mountpoint)) + VB.kv(esc(t.user), esc(c.user)) + VB.kv(esc(t.mdp), esc(c.password)) +
              (c.note ? '<p style="font-size:13px;color:var(--mut)">' + esc(c.note) + "</p>" : ""), VB.btn(t.fermer, "", true, " data-fermer"));
            s.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
          }
          st.choisie = r.mountpoint;
          outils.rafraichir();
        }, function (e) { b.disabled = false; dire(VB.refus(e, lg())); });
      });
    });
  }
  function appliquer(portee) {
    var main = CTX.main, d = CTX.d, outils = CTX.outils, t = T[lg()];
    var a = st.action ? t.actions.find(function (x) { return x[0] === st.action; }) : null;
    if (!a) { VB.annonce("warn", t.choisirDabord); return; }
    // Les bases fictives du mode démonstration ne reçoivent jamais d'écriture.
    var fictives = {};
    d.items.forEach(function (b) { if (b.demo) { fictives[b.mp] = true; } });
    var mps = (portee === "sel" ? Object.keys(st.sel) : trier(filtrees(d)).map(function (b) { return b.mp; })).filter(function (mp) { return !fictives[mp]; });
    if (!mps.length) { VB.annonce("warn", portee === "sel" ? t.aucuneCochee : t.aucune); return; }
    if (st.action.indexOf("near:") === 0) { lotOuvrir(mps, st.action === "near:1"); return; }
    var CH = { qc: "qc_enabled", ppp: "ppp_enabled", ginan: "ginan_enabled", rtk: "rtk_enabled", vbs: "vbs_excluded", vpn: "vpn_required" };
    var p = st.action.split(":"), set = {};
    set[CH[p[0]]] = p[1] === "1";
    var dlg = VB.dialogue(main, esc(t.confirmer(a[1], VB.nb(mps.length, 0, lg()))), '<div id="ga-msg"></div>', VB.btn(t.annuler, "", false, " data-fermer") + VB.btn(t.appliquer, "check", true, " data-ok"));
    dlg.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
    dlg.querySelector("[data-ok]").addEventListener("click", function (ev) {
      var bouton = ev.currentTarget;
      bouton.disabled = true;
      outils.api("/api/v1/bases/bulk", { methode: "POST", corps: { mountpoints: mps, set: set } }).then(function (r) {
        VB.fermerDialogue();
        var attend = r.caster_reloaded === false;
        VB.annonce(attend ? "warn" : "ok", t.fait(VB.nb(Number(r.changed) || 0, 0, lg()), VB.nb(Number(r.selected) || mps.length, 0, lg())) + (attend ? " " + t.pasApplique : ""));
        outils.rafraichir();
      }, function (e) { bouton.disabled = false; dlg.querySelector("#ga-msg").innerHTML = VB.msg("err", esc(VB.refus(e, lg()))); });
    });
  }
  function exporter(d) {
    var t = T[lg()];
    var cel = function (v) { v = v === null || v === undefined ? "" : String(v); return /[",;\n]/.test(v) ? '"' + v.replace(/"/g, '""') + '"' : v; };
    // Export : jamais de base fictive (mode démonstration).
    var lignes = [t.exportTetes.join(",")].concat(trier(filtrees(d)).filter(function (b) { return !b.demo; }).map(function (b) {
      return [b.mp, b.lieu, t.etats[b.etat], b.situation ? t.sit[b.situation] : "", b.alt === null ? "" : b.alt.toFixed(1), b.rovers, b.signal === null ? "" : b.signal,
        b.pays ? b.pays.name : "", b.region ? b.region.name : "", b.mv ? b.mv.status : "", b.mv && b.mv.comparison ? b.mv.comparison : "",
        b.mv && typeof b.mv.speed_mm_yr === "number" ? b.mv.speed_mm_yr : "", mesure(b) ? mesure(b).result.deviation_mm_yr : ""].map(cel).join(",");
    }));
    VB.telecharger(t.exportNom, "text/csv;charset=utf-8", lignes.join("\n") + "\n");
  }

  // Branchements : propriétés on… (et non addEventListener) pour qu'un nouveau branchement remplace l'ancien
  // quand la coquille ne remplace que ce qui a changé (rendu partiel, Vigie.page({ partiel: true })).
  var suivi = false;
  // Zoom de la carte d'un grand réseau : la partie vue est redessinée plus finement (une fois le geste fini).
  var attenteZoom = 0;
  document.addEventListener("vigie:zoom", function (ev) {
    var svg = ev.target;
    var cle = svg && svg.getAttribute ? svg.getAttribute("data-zoom") || "" : "";
    if (cle.indexOf("bases|") !== 0 || (!svg.querySelector("g[data-cellule]") && !(st.vue && st.vue.cle === cle))) { return; }
    var v = ev.detail.plein ? null : ev.detail.vb, a = st.vue && st.vue.cle === cle ? st.vue.vb : null;
    var proche = function (p, q) { return (!p && !q) || (p && q && Math.abs(p[0] - q[0]) + Math.abs(p[2] - q[2]) < q[2] * 0.15 && Math.abs(p[1] - q[1]) + Math.abs(p[3] - q[3]) < q[3] * 0.15); };
    clearTimeout(attenteZoom);
    if (proche(v, a)) { return; }
    attenteZoom = setTimeout(function () { st.vue = v ? { cle: cle, vb: v.slice() } : null; rendre(); }, 350);
  });
  function brancher(main, d, outils) {
    if (!suivi) { suivi = true; VB.suivreLargeur(outils.rendre); }
    CTX.main = main; CTX.d = d; CTX.outils = outils;
    VB.brancherReg(main);
    // Repères de la carte : un seul branchement pour toute la carte (et non deux par repère).
    var svg = main.querySelector("svg[data-zoom]");
    if (svg) {
      var choisir = function (el) { var mp = el && el.closest && el.closest("[data-mp]"); if (mp) { st.choisie = mp.getAttribute("data-mp"); rendre(); } };
      // Case d'un grand réseau (seule, hors pastille) : un clic zoome dessus.
      var zcase = function (ev) { var g = ev.target.closest && ev.target.closest("g[data-cellule]"); if (!g) { return false; } ev.preventDefault(); Vigie.zoomer(svg, 3, ev.clientX || undefined, ev.clientY || undefined); return true; };
      svg.onclick = function (ev) { if (!zcase(ev)) { choisir(ev.target); } };
      svg.onkeydown = function (ev) { if ((ev.key === "Enter" || ev.key === " ") && ev.target.closest("[data-mp]")) { ev.preventDefault(); choisir(ev.target); } };
    }
    main.querySelectorAll("input[data-coche]").forEach(function (el) {
      // Une autre sélection ferme l'aperçu : ses nombres ne valent plus.
      el.onchange = function () { var mp = el.getAttribute("data-coche"); if (el.checked) { st.sel[mp] = true; } else { delete st.sel[mp]; } st.lot = null; rendre(); };
    });
    if (st.lot) { VNear.brancher(main, st.lot, { rendre: rendre, fermer: lotFermer }); }
    var nombre = function (id, cle) {
      var el = main.querySelector("#" + id);
      if (el) { el.onchange = function () { var v = Number(el.value.replace(",", ".")); if (isFinite(v) && el.value.trim() !== "") { st[cle] = v; st.debut = 0; } rendre(); }; }
    };
    nombre("balta", "amin"); nombre("baltb", "amax");
    var tri = main.querySelector("#btri");
    if (tri) { tri.onchange = function () { st.tri = T[lg()].tris[tri.selectedIndex][0]; st.debut = 0; rendre(); }; }
    var par = main.querySelector("#bpar");
    if (par) { par.onchange = function () { st.parPage = Number(par.value) || 50; st.debut = 0; rendre(); }; }
    var act = main.querySelector("#bact");
    if (act) { act.onchange = function () { st.action = act.selectedIndex > 0 ? T[lg()].actions[act.selectedIndex - 1][0] : "";
      st.lot = null;
      // Bases déjà cochées : l'aperçu de NEAR s'ouvre tout de suite.
      if (st.action.indexOf("near:") === 0 && Object.keys(st.sel).length) { appliquer("sel"); } else { rendre(); }
    }; }
    var q = main.querySelector("#bq");
    if (q) {
      q.oninput = function () {
        st.q = q.value; st.debut = 0;
        var pos = q.selectionStart;
        rendre();
        var n = document.querySelector("[data-lang]:not([hidden]) #bq");
        if (n) { n.focus(); n.setSelectionRange(pos, pos); }
      };
    }
    var qc = main.querySelector("#bqc");
    if (qc) { qc.onchange = function () { st.qc = qc.checked; st.debut = 0; rendre(); }; }
  }

  Vigie.page({ demo: true,
    // Relue chaque minute (« diffuse » ou « muette » change à la minute), seulement quand l'onglet est
    // affiché ; rendu partiel : seul ce qui a changé est remplacé, rien si rien n'a changé.
    onglet: "bases.html", sous: "bases.html", titre: { fr: "Bases", en: "Bases" }, intervalle: 60000, partiel: true,
    destination: function (id, main, d, outils) {
      if ((id === "relier" || id === "relayer") && d.me && (d.me.role === "admin" || d.me.role === "operator")) {
        relier(main, outils, id === "relayer");
      }
    },
    charger: charger, contenu: contenu, brancher: brancher
  });
})();
