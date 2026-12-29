// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Météo et ionosphère : panneau « Open-Meteo ».
//   GET  /api/v1/meteo/sources/settings            réglages : éteint d'origine, adresse du serveur Open-Meteo
//                                                  inclus dans le hub déjà remplie (`included_server` vrai) ;
//   GET  /api/v1/meteo/sources/status              état, compteur du jour, pause demandée par la source ;
//   PUT  /api/v1/meteo/sources/settings            administrateur : interrupteur, champs, « Reprendre » ;
//   POST /api/v1/meteo/sources/open-meteo/essai    administrateur : un appel compté, rien n'est gardé.
// Avec le serveur inclus, il n'y a rien à régler : ni adresse, ni budget, ni accord, ni avertissement. Une autre
// adresse se choisit dans « Avancé » ; les règles d'un service extérieur (accord, usage) y sont dites avant.
// Liste blanche : la page ne montre que le module « open-meteo », quoi que le hub rende dans modules[].
// L'essai n'a pas de champ libre : cinq lieux publics. Le texte brut d'une erreur de la source n'est
// jamais montré : chaque état et chaque résultat a sa phrase, écrite ici.
/* global Vigie, VR, Systeme */
var VigieMeteoSource = (function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc;
  var MODULE = "open-meteo", ROUTE = "/api/v1/meteo/sources/settings";
  // Lieux publics de l'essai (centres de capitales) : jamais la position d'une base ni d'un rover.
  var LIEUX = [["Paris", 48.8566, 2.3522], ["Bruxelles", 50.8503, 4.3517], ["Madrid", 40.4168, -3.7038], ["Berlin", 52.52, 13.405], ["Rome", 41.9028, 12.4964]];
  var LIEUX_EN = { Bruxelles: "Brussels" };
  var HOTE_GRATUIT = "api.open-meteo.com";
  var QUOTA_GRATUIT = 9600; // 9 600 × 31 jours = 297 600, sous les 300 000 appels par mois de l'offre gratuite
  var T = {
    fr: {
      titre: "Open-Meteo", autre: "Autre source météo", active: "allumé", coupe: "éteint",
      quoi: "Météo d’un modèle, par case, pour les seules bases dont le propriétaire a donné son accord.",
      enLigne: "Source : Open-Meteo en ligne — gratuit, réservé à l’usage non commercial",
      aLaMain: "Source : adresse réglée à la main",
      quoiLocal: "Pression, température et humidité du modèle, pour toutes vos bases qui ont une position. Rien à régler.",
      local: "Source : serveur météo inclus dans le hub",
      majLocale: "Dernière mise à jour", etatApres: "L’état du serveur s’affiche une fois la météo allumée.",
      sort: "Allumé, ce serveur lit les données publiques du modèle chez Amazon, aux États-Unis. Aucune position n’est envoyée. Cet hébergeur voit l’adresse IP du hub et le morceau de fichier demandé, donc une bande de latitude d’environ 90 km ou plus autour de vos bases.",
      suite: "Après l’arrêt, le serveur météo garde un contact avec l’hébergeur des données (une requête toutes les 10 secondes) tant qu’il n’est pas redémarré. Pour l’arrêter aussi, sur le serveur, dans le dossier du hub : docker compose --profile meteo-inclus restart open-meteo",
      etatsLocal: {
        en_attente: "Première lecture en cours.",
        attenteEquipe: "Aucune valeur encore. La première est lue à l’ouverture de la fiche d’une base.",
        perimee: function (a) { return "Dernière analyse trop ancienne (" + a + "). Une nouvelle lecture part d’elle-même."; },
        panneInternet: "Le serveur météo n’arrive pas à lire ses données sur internet. Nouvel essai automatique.",
        panneAbsent: "Le serveur météo ne répond pas. Nouvel essai automatique. Il n’est pas lancé d’office sur toutes les machines : voyez HUB_METEO dans le guide « Open-Meteo, la météo du hub ».",
        quota: "Limite de lectures du jour atteinte. Reprise à 00:00 UTC.",
        suspendue: "Le serveur météo a refusé la demande. Lectures arrêtées.",
        limite: function (a) { return "Le serveur météo demande d’attendre. Reprise dans " + a + "."; },
        rejet_source: "Le serveur météo refuse la demande : modèle, variable ou position."
      },
      essaiVolet: "Essayer un lieu",
      choix: "Serveur météo", choixHub: "Serveur du hub (d’origine)", choixAutre: "Autre adresse, dont l’offre en ligne",
      choixAide: "Le serveur du hub convient à tout le monde : rien à régler.",
      autreAvant: ["Avec une autre adresse, le hub envoie à ce service une position arrondie (le centre d’une case) : l’accord de chaque propriétaire est alors exigé, base par base.",
        "Open-Meteo en ligne est gratuit pour un usage non commercial. Indiquez ce service dans votre politique de confidentialité."],
      autreX: "Ce hub est réglé à la main sur une autre source. Cette page ne la montre pas et ne la change pas.",
      reglageIllisible: "Réglage gardé illisible : tout reste éteint.", reecrire: "Enregistrer les réglages d’origine", reecrit: "Réglages d’origine enregistrés.",
      etat: "État", appels: "Appels du jour", dernier: "Dernier relevé réussi", ilya: function (a) { return "il y a " + a; }, jamais: "aucun encore",
      budget: function (q, m) { return "Budget : " + q + " appels par jour au plus, " + m + " par minute au plus. Un appel ne part que lorsqu’une personne de l’équipe ouvre la fiche d’une base couverte, ou fait un essai."; },
      etats: {
        ok: "En service.",
        inactif: "Choisissez une source.",
        suspendue: "Open-Meteo a refusé le hub. Appels arrêtés.",
        quota: "Quota du jour atteint. Reprise à 00:00 UTC.",
        limite: function (a) { return "Limite d’Open-Meteo atteinte pour l’adresse du hub. Reprise dans " + a + ". Éteindre et rallumer n’y change rien. Si vos appels du jour sont peu nombreux, l’adresse de sortie est peut-être partagée avec une autre machine."; },
        panne: function (n, a) { return "Open-Meteo ne répond pas (" + n + (n > 1 ? " échecs" : " échec") + "). Nouvel essai dans " + a + "."; },
        rejet_source: "Open-Meteo refuse la demande : modèle, variable ou position.",
        en_attente: "Aucune valeur encore. La première arrive au prochain relevé.",
        perimee: function (a) { return "Dernière analyse trop ancienne (" + a + ")."; },
        execution_ancienne: "Le serveur local n’a pas reçu de modèle récent.",
        illisible: "État gardé illisible : aucun appel ne part.",
        eteint: "Le hub ne contacte pas Open-Meteo."
      },
      reprendre: "Reprendre", repris: "Reprise demandée.", corriger: "Corriger l’adresse",
      lieu: "Lieu", essayer: "Essayer",
      essaiAide: "Un appel, compté. Rien n’est gardé. Le lieu vient d’une liste de lieux publics.",
      resultats: {
        ok: function (l) { return "Réponse reçue pour " + l + "."; },
        sans_donnee: "Open-Meteo a répondu, sans valeur utilisable pour ce lieu.",
        rejetee: "Réponse d’Open-Meteo illisible ou hors bornes : rien n’est montré.",
        refus: "Open-Meteo a refusé le hub. Appels arrêtés.",
        echec: "Open-Meteo ne répond pas.",
        debit: function (a) { return "Trop tôt après le dernier appel. Réessayez dans " + a + "."; },
        attente: function (a) { return "Le hub attend avant un nouvel appel. Réessayez dans " + a + "."; },
        quota: "Quota du jour atteint. Reprise à 00:00 UTC.",
        suspendue: "Open-Meteo a refusé le hub. Appels arrêtés.",
        occupe: "Un appel est déjà en cours. Réessayez dans un instant.",
        cle_illisible: "Clé d’accès illisible sur le hub : rien n’est envoyé.",
        erreur: "L’essai n’a pas abouti : erreur du hub.",
        rejet_source: "Open-Meteo refuse la demande : modèle, variable ou position.",
        sansAccord: "Ce lieu est dans la case d’une base sans accord : essai refusé.",
        inconnu: "L’essai n’a pas abouti."
      },
      analyse: "Dernière analyse", pression: "pression", temperature: "température", humidite: "humidité", nonFourni: "non fourni par ce modèle",
      avance: "Avancé (serveur, cases, cadence)",
      url: "Adresse d’Open-Meteo",
      urlAide: "Adresse complète, avec {lat} et {lon} à la place de la position. Nommez un modèle avec « models= », par exemple dwd_icon_seamless.",
      urlForme: "Adresse complète (http ou https), avec {lat} et {lon}.",
      urlModele: "Avec Open-Meteo en ligne, nommez un modèle avec « models= ».",
      gardeSansModele: "L’adresse réglée ne nomme pas de modèle : le service choisirait lui-même, peut-être un modèle écarté de ce hub. Ajoutez « models= », par exemple dwd_icon_seamless (Avancé).",
      gardeModele: "Le modèle de l’adresse réglée n’est pas accepté sur ce hub : changez-le (Avancé).",
      urlRefus: "Ce modèle n’est pas accepté sur ce hub.",
      debit: "Appels par minute, au plus", debitAide: "De 1 à 600.",
      quota: "Appels par jour, au plus", quotaAide: "De 1 à 1 000 000 ; 9 600 au plus avec Open-Meteo en ligne (300 000 appels par mois).",
      quotaGratuit: "9 600 au plus avec Open-Meteo en ligne (300 000 appels par mois).",
      grille: "Taille des cases (degrés)", grilleAide: "De 0,01 à 1. 0,1° fait environ 11 km. Changer la taille efface les valeurs gardées.",
      relecture: "Relecture d’une case (minutes)", relectureAide: "De 15 à 1 440 minutes.",
      age: "Âge maximal d’une valeur (minutes)", ageAide: "De 30 à 1 440 minutes, au moins la durée entre deux lectures. Au-delà, la valeur n’est plus montrée.",
      garde: "Conservation (jours)", gardeAide: "De 1 à 365 jours.",
      nombre: function (a, b) { return "Nombre entier attendu, de " + a + " à " + b + "."; },
      allumerQ: "Allumer Open-Meteo ?",
      allumerX: function (deg, km) { return ["Le hub contactera Open-Meteo. Il envoie le centre d’une case de " + deg + "° (environ " + km + " km), pour les seules bases dont le propriétaire a donné son accord. Jamais la position exacte.",
        "Open-Meteo en ligne est gratuit pour un usage non commercial. Si votre réseau vend un abonnement ou montre de la publicité, n’allumez pas la source en ligne.",
        "Indiquez ce service dans votre politique de confidentialité."]; },
      allumerLocalX: "Le hub lira la météo sur le serveur inclus, pour les bases qui ont une position. Rien à régler.", journal: "Le changement est journalisé.",
      allumer: "Allumer",
      eteindreQ: "Éteindre Open-Meteo ?",
      eteindreLocalX: ["Effacé : les valeurs météo gardées.", "Gardé : les réglages. La météo se rallume d’un geste.", "Le changement est journalisé."],
      eteindreX: ["Effacé : les valeurs météo gardées.", "Gardé : les accords des propriétaires ; le compteur d’appels du jour ; une pause demandée par Open-Meteo."],
      eteindre: "Éteindre"
    },
    en: {
      titre: "Open-Meteo", autre: "Other weather source", active: "on", coupe: "off",
      quoi: "Model weather, per cell, only for bases whose owner has given consent.",
      enLigne: "Source: Open-Meteo online — free, non-commercial use only",
      aLaMain: "Source: address set by hand",
      quoiLocal: "Pressure, temperature and humidity of the model, for all your bases that have a position. Nothing to set.",
      local: "Source: weather server included in the hub",
      majLocale: "Last update", etatApres: "The server’s state is shown once the weather is on.",
      sort: "Once on, this server reads the model’s public data at Amazon, in the United States. No position is sent. That host sees the hub’s IP address and the piece of file requested, hence a band of latitude of about 90 km or more around your bases.",
      suite: "After turning it off, the weather server stays in contact with the data host (one request every 10 seconds) until it is restarted. To stop that too, on the server, in the hub folder: docker compose --profile meteo-inclus restart open-meteo",
      etatsLocal: {
        en_attente: "First reading in progress.",
        attenteEquipe: "No value yet. The first one is read when a base’s page is opened.",
        perimee: function (a) { return "Latest analysis too old (" + a + "). A new reading starts by itself."; },
        panneInternet: "The weather server cannot read its data on the internet. It will try again by itself.",
        panneAbsent: "The weather server does not answer. It will be tried again automatically. It is not started automatically on every machine: see HUB_METEO in the “Open-Meteo” guide.",
        quota: "Today’s reading limit reached. Resumes at 00:00 UTC.",
        suspendue: "The weather server refused the request. Readings stopped.",
        limite: function (a) { return "The weather server asks to wait. Resumes in " + a + "."; },
        rejet_source: "The weather server refuses the request: model, variable or position."
      },
      essaiVolet: "Try a place",
      choix: "Weather server", choixHub: "The hub’s server (default)", choixAutre: "Another address, including the online offer",
      choixAide: "The hub’s server suits everyone: nothing to set.",
      autreAvant: ["With another address, the hub sends that service a rounded position (the centre of a cell): the consent of each owner is then required, base by base.",
        "Open-Meteo online is free for non-commercial use. Mention this service in your privacy policy."],
      autreX: "This hub was set by hand to another source. This page does not show it and does not change it.",
      reglageIllisible: "Stored setting unreadable: everything stays off.", reecrire: "Save the default settings", reecrit: "Default settings saved.",
      etat: "State", appels: "Calls today", dernier: "Last successful reading", ilya: function (a) { return a + " ago"; }, jamais: "none yet",
      budget: function (q, m) { return "Budget: at most " + q + " calls a day, " + m + " a minute. A call only goes out when a team member opens the page of a covered base, or runs a try."; },
      etats: {
        ok: "In service.",
        inactif: "Choose a source.",
        suspendue: "Open-Meteo refused the hub. Calls stopped.",
        quota: "Daily quota reached. Resumes at 00:00 UTC.",
        limite: function (a) { return "Open-Meteo limit reached for the hub’s address. Resumes in " + a + ". Turning off and on again changes nothing. If your calls today are few, the outgoing address may be shared with another machine."; },
        panne: function (n, a) { return "Open-Meteo does not answer (" + n + (n > 1 ? " failures" : " failure") + "). Next attempt in " + a + "."; },
        rejet_source: "Open-Meteo refuses the request: model, variable or position.",
        en_attente: "No value yet. The first one comes with the next reading.",
        perimee: function (a) { return "Latest analysis too old (" + a + ")."; },
        execution_ancienne: "The local server has not received a recent model.",
        illisible: "Stored state unreadable: no call goes out.",
        eteint: "The hub does not contact Open-Meteo."
      },
      reprendre: "Resume", repris: "Resume requested.", corriger: "Correct the address",
      lieu: "Place", essayer: "Try",
      essaiAide: "One counted call. Nothing is kept. The place comes from a list of public places.",
      resultats: {
        ok: function (l) { return "Answer received for " + l + "."; },
        sans_donnee: "Open-Meteo answered, with no usable value for this place.",
        rejetee: "Open-Meteo’s answer is unreadable or out of bounds: nothing is shown.",
        refus: "Open-Meteo refused the hub. Calls stopped.",
        echec: "Open-Meteo does not answer.",
        debit: function (a) { return "Too soon after the last call. Try again in " + a + "."; },
        attente: function (a) { return "The hub is waiting before a new call. Try again in " + a + "."; },
        quota: "Daily quota reached. Resumes at 00:00 UTC.",
        suspendue: "Open-Meteo refused the hub. Calls stopped.",
        occupe: "A call is already running. Try again in a moment.",
        cle_illisible: "Access key unreadable on the hub: nothing is sent.",
        erreur: "The try did not complete: hub error.",
        rejet_source: "Open-Meteo refuses the request: model, variable or position.",
        sansAccord: "This place is in the cell of a base without consent: try refused.",
        inconnu: "The try did not complete."
      },
      analyse: "Latest analysis", pression: "pressure", temperature: "temperature", humidite: "humidity", nonFourni: "not provided by this model",
      avance: "Advanced (server, cells, pace)",
      url: "Open-Meteo address",
      urlAide: "Full address, with {lat} and {lon} in place of the position. Name a model with “models=”, for example dwd_icon_seamless.",
      urlForme: "Full address (http or https), with {lat} and {lon}.",
      urlModele: "With Open-Meteo online, name a model with “models=”.",
      gardeSansModele: "The address set names no model: the service would choose by itself, maybe a model excluded from this hub. Add “models=”, for example dwd_icon_seamless (Advanced).",
      gardeModele: "The model in the address set is not accepted on this hub: change it (Advanced).",
      urlRefus: "This model is not accepted on this hub.",
      debit: "Calls per minute, at most", debitAide: "From 1 to 600.",
      quota: "Calls per day, at most", quotaAide: "From 1 to 1,000,000; at most 9,600 with Open-Meteo online (300,000 calls a month).",
      quotaGratuit: "At most 9,600 with Open-Meteo online (300,000 calls a month).",
      grille: "Cell size (degrees)", grilleAide: "From 0.01 to 1. 0.1° is about 11 km. Changing the size erases the stored values.",
      relecture: "Cell refresh (minutes)", relectureAide: "From 15 to 1,440 minutes.",
      age: "Maximum age of a value (minutes)", ageAide: "From 30 to 1,440 minutes, at least the refresh interval. Beyond that, the value is no longer shown.",
      garde: "Retention (days)", gardeAide: "From 1 to 365 days.",
      nombre: function (a, b) { return "Whole number expected, from " + a + " to " + b + "."; },
      allumerQ: "Turn Open-Meteo on?",
      allumerX: function (deg, km) { return ["The hub will contact Open-Meteo. It sends the centre of a " + deg + "° cell (about " + km + " km), only for bases whose owner has given consent. Never the exact position.",
        "Open-Meteo online is free for non-commercial use. If your network sells a subscription or shows advertising, do not turn the online source on.",
        "Mention this service in your privacy policy."]; },
      allumerLocalX: "The hub will read the weather from the included server, for the bases that have a position. Nothing to set.", journal: "The change is logged.",
      allumer: "Turn on",
      eteindreQ: "Turn Open-Meteo off?",
      eteindreLocalX: ["Erased: the stored weather values.", "Kept: the settings. You can turn the weather on again at any time.", "The change is logged."],
      eteindreX: ["Erased: the stored weather values.", "Kept: the owners’ consents; today’s call counter; a pause requested by Open-Meteo."],
      eteindre: "Turn off"
    }
  };
  // Noms d'état rendus par le hub (etat_nom et « illisible », src/routes_meteo_sources.c) : un essai
  // compare cette liste à celle du serveur.
  var ETATS = ["eteint", "inactif", "suspendue", "quota", "limite", "panne", "rejet_source", "en_attente", "perimee", "execution_ancienne", "ok", "illisible"];

  // Résultat du dernier essai (jamais gardé par le hub) : montré jusqu'à l'extinction ou l'essai suivant.
  var essai = null, essaiEnCours = false;
  // Lecture lancée par la page elle-même (serveur inclus seulement) : une au plus toutes les dix minutes.
  var AUTO_MS = 6e5, autoLe = 0, autoEnCours = false;

  function mod(d) { return d.src && Array.isArray(d.src.modules) ? d.src.modules.filter(function (m) { return m && m.id === MODULE; })[0] || null : null; }
  function reg(d) { var m = mod(d); return (m && m.settings) || {}; }
  function etatMod(d) { return d.srcEtat && Array.isArray(d.srcEtat.modules) ? d.srcEtat.modules.filter(function (m) { return m && m.id === MODULE; })[0] || null : null; }
  function actifs(d) { return Array.isArray(d.src.active_modules) ? d.src.active_modules : []; }
  function allume(d) { return !!d.src.enabled && actifs(d)[0] === MODULE; }
  function autre(d) { return !!d.src.enabled && actifs(d).length > 0 && actifs(d)[0] !== MODULE; }
  function hote(url) { try { return new URL(String(url).replace(/[{}]/g, "")).hostname.toLowerCase().replace(/\.$/, ""); } catch (e) { return ""; } }
  // Serveur inclus dans le hub : c'est le hub qui le dit, allumé ou éteint (`included_server` du module). La page ne
  // refait pas la règle : une adresse qui lui ressemble reste un service extérieur, avec sa fenêtre et ses accords.
  function locale(d) { var m = mod(d); return !!m && m.included_server === true; }
  // Ce que la personne a choisi dans « Avancé », enregistré ou non.
  function choisi(d) { return S.brouillon("mt-om-choix", locale(d) ? "hub" : "autre"); }
  // La suite de l'arrêt, avec sa commande en police fixe ; elle ne se coupe qu'aux espaces (téléphone).
  function suite(lg) {
    return esc(T[lg].suite).replace(/docker compose .*$/, function (c) {
      return "<code>" + c.split(" ").map(function (m) { return '<span style="white-space:nowrap">' + m + "</span>"; }).join(" ") + "</code>";
    });
  }
  function nf(n, lg, dec) { return VR.nombre(n, lg, dec || 0); }
  function minutes(s) { return String(Math.round(Number(s) / 60 * 100) / 100); }

  // Modèle demandé par une adresse : « refuse » (modèle écarté), « absent » (service en ligne sans « models= » :
  // il choisirait lui-même, et rendrait en France un modèle écarté) ou null.
  function defautModele(url) {
    if (/meteo[-_]?france|arome|arpege/i.test(url)) { return "refuse"; }
    return /(^|\.)open-meteo\.com$/.test(hote(url)) && !/[?&]models=[^&]+/.test(url) ? "absent" : null;
  }
  // La même règle pour une adresse déjà gardée par le hub (réglée avant cette page, ou par l'API) : phrase ou null.
  function gardeRefusee(lg, d) {
    var m = defautModele(String(reg(d).url || "").trim());
    return m ? (m === "refuse" ? T[lg].gardeModele : T[lg].gardeSansModele) : null;
  }

  function champs(lg, d, M) {
    var x = T[lg], s = d.src, r = reg(d);
    var entier = function (a, b) { return function (v) { return /^\d+$/.test(v) && Number(v) >= a && Number(v) <= b ? null : x.nombre(nf(a, lg), nf(b, lg)); }; };
    var loc = locale(d), urlHub = loc ? "" : r.url || "", cs = [
      { id: "mt-om-choix", libelle: x.choix, hub: loc ? "hub" : "autre", aide: x.choixAide, choix: [["hub", esc(x.choixHub)], ["autre", esc(x.choixAutre)]] }];
    // Adresse, débit et quota : ceux d'un service extérieur. Le serveur inclus n'en a pas besoin.
    if (choisi(d) !== "hub") {
      cs.push({ id: "mt-om-url", libelle: x.url, hub: urlHub, aide: x.urlAide, attrs: ' spellcheck="false" autocomplete="off"', depend: function () { return loc; }, verif: function (v) {
        if (!/^https?:\/\/[^\s]+$/.test(v) || v.indexOf("{lat}") < 0 || v.indexOf("{lon}") < 0 || !hote(v)) { return x.urlForme; }
        var m = defautModele(v);
        return m ? (m === "refuse" ? x.urlRefus : x.urlModele) : null;
      } },
      { id: "mt-om-debit", libelle: x.debit, hub: String(r.rate_per_min), aide: x.debitAide, attrs: ' inputmode="numeric"', verif: entier(1, 600) },
      { id: "mt-om-quota", libelle: x.quota, hub: String(r.daily_quota), aide: x.quotaAide, attrs: ' inputmode="numeric"',
        depend: function () { return !!S.modifie("mt-om-url", urlHub); }, verif: function (v) {
        var e = entier(1, 1000000)(v);
        if (e) { return e; }
        return hote(S.brouillon("mt-om-url", urlHub)) === HOTE_GRATUIT && Number(v) > QUOTA_GRATUIT ? x.quotaGratuit : null;
      } });
    }
    cs.push(
      { id: "mt-om-grille", libelle: x.grille, hub: String(s.grid_deg), aide: x.grilleAide, attrs: ' inputmode="decimal"', verif: function (v) {
        var n = Number(v.replace(",", ".")), c = Math.round(n * 100);
        return v !== "" && isFinite(n) && c >= 1 && c <= 100 && Math.abs(n * 100 - c) < 1e-6 ? null : x.grilleAide;
      } },
      { id: "mt-om-relecture", libelle: x.relecture, hub: minutes(s.refresh_s), aide: x.relectureAide, attrs: ' inputmode="numeric"', verif: entier(15, 1440) },
      { id: "mt-om-age", libelle: x.age, hub: minutes(s.max_age_s), aide: x.ageAide, attrs: ' inputmode="numeric"', verif: entier(30, 1440) },
      { id: "mt-om-garde", libelle: x.garde, hub: String(s.retention_days), aide: x.gardeAide, attrs: ' inputmode="numeric"', verif: entier(1, 365) });
    cs.forEach(function (c) { c.panneau = "open-meteo"; c.volet = "om-avance"; });
    return cs;
  }
  // Corps du PUT : seulement les champs modifiés, ajoutés à `base`.
  function corps(lg, d, M, base) {
    var b = base || {}, m = {};
    champs(lg, d, M).forEach(function (c) {
      if (!M.modifie(c)) { return; }
      var t = String(M.valeur(c)).trim();
      if (c.id === "mt-om-choix" && t === "hub") { m.url = ""; } // vide : le hub remet l'adresse de son serveur
      if (c.id === "mt-om-url") { m.url = t; }
      if (c.id === "mt-om-debit") { m.rate_per_min = Number(t); }
      if (c.id === "mt-om-quota") { m.daily_quota = Number(t); }
      if (c.id === "mt-om-grille") { b.grid_deg = Math.round(Number(t.replace(",", ".")) * 100) / 100; }
      if (c.id === "mt-om-relecture") { b.refresh_s = Number(t) * 60; }
      if (c.id === "mt-om-age") { b.max_age_s = Number(t) * 60; }
      if (c.id === "mt-om-garde") { b.retention_days = Number(t); }
    });
    if (Object.keys(m).length) { b.modules = {}; b.modules[MODULE] = m; }
    return b;
  }

  function bascules(lg, d, M) {
    var x = T[lg], on = allume(d), cs = champs(lg, d, M), url = cs.filter(function (c) { return c.id === "mt-om-url"; })[0];
    return [{
      cle: "source", titre: x.titre, on: on || autre(d), fige: autre(d) || !!d.src.setting_unreadable, route: ROUTE, champs: cs,
      corps: function (voulu) { return voulu ? corps(lg, d, M, { enabled: true, active_modules: [MODULE] }) : { enabled: false }; },
      pret: function () {
        var manque = !url || M.modifie(url) ? null : gardeRefusee(lg, d);
        return manque ? { texte: manque, volet: "om-avance", champ: "mt-om-url" } : null;
      },
      confirmer: function (voulu) {
        // Serveur inclus : la même confirmation que pour le VBS, avec ce que voit l'hébergeur des données.
        if (choisi(d) === "hub") { return voulu ? { titre: x.allumerQ, texte: esc(x.allumerLocalX) + "</p><p>" + esc(x.sort) + "</p><p>" + esc(x.journal), bouton: x.allumer } : { titre: x.eteindreQ, texte: x.eteindreLocalX.map(function (p) { return esc(p); }).concat(suite(lg)).join("</p><p>"), bouton: x.eteindre }; }
        var deg = Number(d.src.grid_deg) || 0.1;
        var ps = voulu ? x.allumerX(nf(deg, lg, deg < 0.1 ? 2 : 1), nf(Math.max(1, Math.round(deg * 111)), lg)) : x.eteindreX;
        return { titre: voulu ? x.allumerQ : x.eteindreQ, texte: ps.map(function (p) { return esc(p); }).join("</p><p>"), bouton: voulu ? x.allumer : x.eteindre };
      }
    }];
  }

  // Avec le serveur inclus : pas de réponse du tout (aucun statut HTTP), il n'est pas démarré ; une réponse en
  // erreur ou sans valeur, il tourne mais n'atteint pas internet.
  function phraseLocale(lg, nom, st, M) {
    var L = T[lg].etatsLocal;
    if (nom === "en_attente") { return M.admin ? L.en_attente : L.attenteEquipe; }
    if (nom === "perimee") { return L.perimee(M.duree(Number(st.last_data_age_s), lg)); }
    if (nom === "panne") { return st.last_http_status ? L.panneInternet : L.panneAbsent; }
    if (nom === "limite") { return L.limite(M.duree(Number(st.next_call_in_s) || 0, lg)); }
    return L[nom] || T[lg].etats[nom];
  }
  function phraseEtat(lg, d, M) {
    var x = T[lg], st = etatMod(d), nom = st && ETATS.indexOf(st.state) >= 0 ? st.state : null, loc = locale(d);
    if (!nom) { return null; }
    var e = x.etats[nom], texte, sorte = "warn", geste = "";
    if (loc) {
      texte = phraseLocale(lg, nom, st, M);
    } else if (nom === "limite") {
      var reste = Number(st.next_call_in_s) > 0 ? Number(st.next_call_in_s) : Number(st.limit_until) - Date.now() / 1000;
      texte = e(M.duree(reste, lg));
    } else if (nom === "panne") {
      texte = e(Number(st.consecutive_failures) || 1, M.duree(Number(st.next_call_in_s) || 0, lg));
    } else if (nom === "perimee") {
      texte = e(M.duree(Number(st.last_data_age_s), lg));
    } else { texte = e; }
    if (nom === "ok") { sorte = "ok"; }
    if (loc && nom === "en_attente") { sorte = "mut"; }
    if (nom === "suspendue" || nom === "illisible") { sorte = "err"; if (M.admin) { geste = S.bouton(esc(x.reprendre), { act: "omReprendre" }); } }
    if (nom === "rejet_source" && M.admin && !loc) { geste = S.bouton(esc(x.corriger), { act: "omCorriger" }); }
    return { nom: nom, sorte: sorte, texte: texte, geste: geste };
  }
  function dernierReleve(lg, d, M) {
    var st = etatMod(d);
    return st && typeof st.last_data_age_s === "number" ? T[lg].ilya(M.duree(st.last_data_age_s, lg)) : null;
  }

  function blocEssai(lg, d, M) {
    var x = T[lg], choix = LIEUX.map(function (l) { return [l[0], esc(lg === "en" ? LIEUX_EN[l[0]] || l[0] : l[0])]; });
    var h = '<div class="reg"><span style="width:38px;flex:none"></span><div style="flex:1 1 auto;min-width:0"><div style="display:flex;gap:12px;flex-wrap:wrap;align-items:flex-end"><div class="fg" style="flex:0 1 220px">' +
      S.champ("mt-om-lieu", esc(x.lieu), S.brouillon("mt-om-lieu", LIEUX[0][0]), { choix: choix, valeurs: true }) + "</div>" +
      S.bouton(esc(x.essayer), { act: "omEssayer", attrs: essaiEnCours ? ' disabled aria-busy="true"' : "" }) + '</div><div class="rgx" style="margin-top:8px">' + esc(x.essaiAide) + "</div>";
    if (essai) {
      var r = x.resultats, lieu = lg === "en" ? LIEUX_EN[essai.lieu] || essai.lieu : essai.lieu, o = essai.rep && essai.rep.observation, code = essai.code;
      var t = r[code], texte = typeof t === "function" ? t(code === "ok" ? lieu : M.duree(Number(essai.rep && essai.rep.retry_in_s) || 0, lg)) : t || r.inconnu;
      h += '<div data-mt-essai="' + esc(code) + '">' + S.message(code === "ok" ? "ok" : "warn", esc(texte));
      if (code === "ok" && o) {
        var val = function (v, dec, unite) { return typeof v === "number" ? nf(v, lg, dec) + " " + unite : x.nonFourni; };
        h += '<p data-mt-valeurs style="margin:10px 0 0;font-size:14px;line-height:1.6">' + esc(x.analyse) + " : " + esc(Vigie.heureUtc(o.t_valid)) + " · " + esc(x.pression) + " " + esc(val(o.p_hpa, 1, "hPa")) + " · " +
          esc(x.temperature) + " " + esc(val(o.t_c, 1, "°C")) + " · " + esc(x.humidite) + " " + esc(val(o.rh_pct, 0, "%")) + "</p>" + Vigie.attributionMeteo(lg, null, d.src.grid_deg, d.src.attribution);
      }
      h += "</div>";
    }
    return h + "</div></div>";
  }

  function contenuCorps(lg, d, M) {
    var x = T[lg], on = allume(d), r = reg(d), st = etatMod(d), b = bascules(lg, d, M)[0];
    if (!on) { essai = null; }
    var loc = locale(d), source = loc ? esc(x.local) : hote(r.url) === HOTE_GRATUIT ? esc(x.enLigne) : esc(x.aLaMain);
    var h = M.rangee(b, esc(loc && !autre(d) ? x.quoiLocal : x.quoi) + "<br>" + '<span data-mt-source>' + (autre(d) ? esc(x.autreX) : source) + "</span>");
    if (loc && !autre(d)) { h += '<div data-mt-sort>' + (on ? "" : M.note(esc(x.etatApres))) + M.note(esc(x.sort)) + (on || !M.admin ? "" : M.note(suite(lg))) + "</div>"; }
    if (d.src.setting_unreadable) {
      h += '<div data-mt-illisible>' + S.message("err", esc(x.reglageIllisible)) + (M.admin ? S.rangee(S.bouton(esc(x.reecrire), { act: "omReecrire" })) : "") + "</div>";
    }
    var garde = autre(d) ? null : gardeRefusee(lg, d);
    if (garde) { h += '<div data-mt-modele>' + S.message("warn", esc(garde)) + "</div>"; }
    if (on && st) {
      var e = phraseEtat(lg, d, M);
      if (e) { h += '<div data-mt-etat="' + e.nom + '">' + S.message(e.sorte, esc(e.texte)) + (e.geste ? S.rangee(e.geste) : "") + "</div>" + M.annonce("om-etat"); }
      var releve = esc(dernierReleve(lg, d, M) || x.jamais);
      if (loc) {
        // Une ligne : quand la météo a été lue pour la dernière fois. L'essai d'un lieu est dans un pli.
        h += '<div style="margin-top:12px" data-mt-maj>' + S.cle(esc(x.majLocale), releve) + "</div>";
        if (M.admin) { h += M.volet("om-essai", esc(x.essaiVolet), blocEssai(lg, d, M), false); }
      } else {
        h += '<div style="margin-top:12px">' + S.cle(esc(x.appels), '<span data-mt-appels>' + esc(nf(Number(st.calls_today) || 0, lg) + " / " + nf(Number(st.daily_quota) || 0, lg)) + "</span>") +
          S.cle(esc(x.dernier), releve) + "</div>" + M.note(esc(x.budget(nf(Number(r.daily_quota) || 0, lg), nf(Number(r.rate_per_min) || 0, lg))));
        if (M.admin) { h += blocEssai(lg, d, M); }
      }
    }
    if (!autre(d)) {
      var avant = choisi(d) === "hub" ? ""
        : '<div data-mt-autre-avant>' + S.message("warn", x.autreAvant.map(esc).join("<br>")) + "</div>";
      h += M.volet("om-avance", esc(x.avance), avant + '<div class="fg" style="max-width:640px">' + champs(lg, d, M).map(function (c) { return M.champ(c); }).join("") + "</div>", false);
    }
    return h;
  }

  return {
    id: "open-meteo", icone: "courbe", classe: "c12", ETATS: ETATS, gardeRefusee: gardeRefusee, locale: locale, allume: allume, sort: function (lg) { return T[lg].sort; }, suite: suite,
    // Pour le bandeau de la page : état en une phrase et âge de la dernière lecture réussie.
    etat: phraseEtat, releve: dernierReleve, majTexte: function (lg) { return T[lg].majLocale; },
    titre: function (lg) { return T[lg].titre; },
    lire: function (api, d) {
      return Promise.all([VR.lire(api, ROUTE), VR.lire(api, "/api/v1/meteo/sources/status")]).then(function (r) { d.src = r[0]; d.srcEtat = r[1]; });
    },
    disponible: function (d) { return !!(d.src && mod(d)); },
    parties: function (lg, d) { return [{ nom: autre(d) ? T[lg].autre : T[lg].titre, on: allume(d) || autre(d) }]; },
    // Serveur inclus : la page (d'un administrateur) fait partir elle-même la lecture qui manque, pour montrer un
    // état vrai sans démarche. Seulement une fois la météo allumée ; un lieu public, rien n'est gardé. Rend vrai si elle part.
    lectureAuto: function (d, ctx) {
      var st = etatMod(d), nom = st && st.state;
      if (!allume(d) || !locale(d) || essaiEnCours || autoEnCours || Date.now() - autoLe < AUTO_MS) { return false; }
      if (nom !== "en_attente" && nom !== "perimee" && !(nom === "panne" && !(Number(st.next_call_in_s) > 0))) { return false; }
      autoLe = Date.now();
      autoEnCours = true;
      var fini = function () { autoEnCours = false; ctx.relire(); };
      ctx.api("/api/v1/meteo/sources/" + MODULE + "/essai", { methode: "POST", corps: { lat: LIEUX[0][1], lon: LIEUX[0][2] } }).then(fini, fini);
      return true;
    },
    resume: function (lg, d) { return allume(d) || autre(d) ? T[lg].active : T[lg].coupe; },
    champs: function (lg, d, M) { return autre(d) ? [] : champs(lg, d, M); },
    bascules: bascules,
    corps: contenuCorps,
    ecritures: function (lg, d, M) {
      var cs = autre(d) ? [] : champs(lg, d, M).filter(function (c) { return M.modifie(c); });
      return cs.length ? [{ route: ROUTE, corps: corps(lg, d, M, {}), ids: cs.map(function (c) { return c.id; }) }] : [];
    },
    actions: function (lg, d, ctx) {
      var x = T[lg];
      return {
        omReprendre: function () { ctx.ecrire("om-etat", ROUTE, "PUT", { resume_module: MODULE }, [], x.repris); },
        omReecrire: function () { ctx.ecrire("sw.source", ROUTE, "PUT", { enabled: false }, [], x.reecrit); },
        omCorriger: function () { ctx.ouvrir("om-avance"); ctx.viser("open-meteo", "mt-om-url"); },
        // Un appel, compté par le hub. Le hub refuse la case d'une base sans accord.
        omEssayer: function () {
          if (essaiEnCours) { return; }
          var nom = S.brouillon("mt-om-lieu", LIEUX[0][0]), l = LIEUX.filter(function (k) { return k[0] === nom; })[0] || LIEUX[0];
          essaiEnCours = true;
          ctx.rendre();
          ctx.api("/api/v1/meteo/sources/" + MODULE + "/essai", { methode: "POST", corps: { lat: l[1], lon: l[2] } }).then(function (rep) {
            essai = { lieu: l[0], rep: rep, code: rep && typeof rep.result === "string" ? rep.result : "inconnu" };
          }, function (e) {
            if (e instanceof Vigie.Muet) { essai = { lieu: l[0], code: "erreur" }; return; }
            // Le hub refuse (409) dans deux cas : la source n'est plus allumée, ou la case contient une base
            // sans accord. La page ne lit pas le texte du refus : elle relit l'état du hub. Si la source
            // n'est plus allumée, le rendu efface ce résultat et montre « éteint » ; sinon c'est l'accord (jamais avec le serveur inclus).
            essai = { lieu: l[0], code: e && e.statut === 409 && !locale(d) ? "sansAccord" : "inconnu" };
          }).then(function () { essaiEnCours = false; ctx.relire(); });
        }
      };
    }
  };
})();
