// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Météo et ionosphère : la page, le bandeau d'état et ce que les
// panneaux ont en commun (interrupteurs, champs, volets, barre « Enregistrer »). Un fichier par panneau :
// meteo-source.js (Open-Meteo), meteo-bases.js (bases couvertes), meteo-iono.js (ionosphère), meteo-tropo.js (troposphère).
// Tout est éteint d'origine. L'adresse du serveur Open-Meteo inclus dans le hub est déjà remplie : un geste allume
// la météo, sans adresse à saisir ni accord à demander, et la page dit avant ce que voit l'hébergeur des données.
// La page ne fait que des lectures à l'ouverture, sauf une, pour un administrateur, une fois la météo allumée : la
// première lecture au serveur inclus, quand il n'y a encore aucune valeur (meteo-source.js, lectureAuto). Un interrupteur envoie un seul PUT, au clic ; « Enregistrer »
// ne sert qu'aux champs.
// L'interrupteur d'ensemble (le « maître », dans le bandeau) vit dans la page, pas au serveur : après une
// fenêtre qui dit ce qui va se passer, il envoie l'un après l'autre le PUT de chaque partie PRÊTE, par les
// routes des interrupteurs de détail, et s'arrête au premier refus. Il ne donne jamais l'accord d'une base
// (aucune requête vers …/meteo/accord) et ne pose jamais d'adresse : sans adresse extérieure réglée à la main, le
// hub prend celle de son propre serveur météo. Au clic « Allumer »
// ou « Éteindre », la page relit d'abord le hub : si les réglages ont changé depuis la fenêtre, rien n'est
// envoyé et la fenêtre est montrée de nouveau, à jour.
// Aucune requête de la page ne sort du hub, aucune ne lit les rovers. Une seule lecture peut faire agir le
// hub : celle de l'indice Kp, faite seulement quand il est allumé (le hub télécharge alors son fichier, au
// plus toutes les 15 minutes). Aucune couleur en dur : seulement les couleurs de la feuille de style.
/* global Vigie, VR, Systeme, VigieMeteoSource, VigieMeteoBases, VigieMeteoIono, VigieMeteoTropo */
(function () {
  "use strict";
  var S = Systeme, esc = Vigie.esc;
  var PANNEAUX = [VigieMeteoSource, VigieMeteoBases, VigieMeteoIono, VigieMeteoTropo];
  var T = {
    fr: {
      titre: "Météo et ionosphère",
      phrase: "Ce que le temps et l’ionosphère changent pour vos bases. Rien ne remplace vos mesures GNSS.",
      active: "allumé", coupe: "éteint", deuxPoints: " : ",
      origine: "Éteint d’origine",
      rien: "Tout est éteint : le hub ne contacte aucun service météo.",
      etatMeteo: { ok: "Météo : en service", en_attente: "Météo : première lecture en cours", perimee: "Météo : valeurs trop anciennes", panne: "Météo : ne répond pas", autre: "Météo : à vérifier", attenteEquipe: "Météo : prête" },
      maj: function (a) { return "Dernière mise à jour " + a + "."; },
      reste: function (noms) { return "Allumer aussi : " + noms; },
      localX: "Aucune position n’est envoyée.",
      apportLocal: "la météo du modèle pour chaque base qui a une position, à lire dans la fiche de la base ;",
      verriez: "Ce que vous pouvez allumer aujourd’hui :",
      apports: ["l’agitation de l’ionosphère mesurée par vos propres bases (ROTI) et l’indice Kp, affichés sur cette page ;",
        "l’export des retards troposphériques (SINEX-TRO), à télécharger dans la fiche de chaque base ;",
        "la comparaison de ces retards avec une station du réseau EPN, à lire dans la fiche de chaque base ;",
        "la météo du modèle pour chaque base dont le propriétaire est d’accord, à lire dans la fiche de la base ;",
        "un essai d’Open-Meteo sur un lieu public, avec la valeur reçue."],
      accord: "Une base n’est interrogée que si son propriétaire a donné son accord.",
      allumer: "Pour une seule partie : son interrupteur, juste dessous.",
      maitreSous: "Un geste pour tout allumer ou tout éteindre.",
      mAllumerQ: "Allumer « Météo et ionosphère » ?",
      mContact: function (c, km) {
        var l = [];
        if (c.om && !c.local) { l.push("Open-Meteo (le centre d’une case d’environ " + km + " km, pour les seules bases dont le propriétaire a donné son accord)"); }
        if (c.kp) { l.push("la NOAA (indice Kp : rien n’est envoyé)"); }
        if (c.epnOn) { l.push("le serveur des fichiers de l’EPN, à l’adresse réglée (le code d’une station de référence et le jour, quand un administrateur lance un contrôle)"); }
        if (c.autre) { l.push("l’autre source météo, réglée à la main et déjà allumée"); }
        if (c.local && !l.length) { return ""; }
        return l.length ? "Le hub contactera : " + l.join(" ; ") + "." : "Le hub ne contactera aucun service extérieur.";
      },
      mGratuit: "Open-Meteo en ligne est gratuit pour un usage non commercial. Si votre réseau vend un abonnement ou montre de la publicité, n’allumez pas la source en ligne.",
      mConfid: "Indiquez ce service dans votre politique de confidentialité.",
      mLocal: "La météo vient du serveur inclus dans le hub.",
      mGarde: "L’adresse déjà réglée est gardée telle quelle, avec son budget.",
      mReste: "Restent éteints, parce qu’ils ne sont pas prêts :",
      mAllumer: "Allumer",
      mEteindreQ: "Éteindre « Météo et ionosphère » ?",
      mEfface: "Effacé : les valeurs météo gardées, les mesures ROTI, l’indice Kp gardé.",
      mEffaceSansMeteo: "Effacé : les mesures ROTI, l’indice Kp gardé.",
      mEffaceEpn: "Effacé aussi : les comparaisons avec l’EPN gardées.",
      mGardeLocal: "Gardé : les réglages. Tout se rallume d’un geste.",
      mGardeX: "Gardé : les accords des propriétaires ; le compteur d’appels du jour ; une pause demandée par Open-Meteo.",
      mRallumer: "Éteindre puis rallumer ne remet rien à zéro chez Open-Meteo.",
      mNonChange: "Non changé :",
      mEteindre: "Éteindre",
      mAllume: function (n) { return n + (n > 1 ? " parties allumées." : " partie allumée."); },
      mEteint: "Tout est éteint.",
      mEteintSauf: "Éteint, sauf l’autre source météo : elle est réglée à la main, cette page ne la change pas.",
      mRien: "Aucune partie n’est prête : rien n’a été envoyé.",
      mRienAEteindre: "Rien à éteindre depuis cette page.",
      mArret: function (nom, raison) { return "Arrêt en cours de route : le hub a refusé « " + nom + " » (" + raison + "). Rien d’autre n’a été envoyé. L’état montré est celui que le hub vient de rendre."; },
      mCoupure: function (nom) { return "Arrêt en cours de route : pas de réponse du hub pendant l’envoi de « " + nom + " ». Ce réglage a peut-être été appliqué. Rien n’a été envoyé ensuite. L’état montré est le dernier que le hub a rendu."; },
      mReessayer: "Réessayer ce qui reste",
      mChange: "Les réglages du hub ont changé entre-temps : rien n’a été envoyé. Relisez cette fenêtre, mise à jour, avant de continuer.",
      mPlusRien: "Les réglages du hub ont changé entre-temps : rien n’a été envoyé, et il ne reste rien à faire.",
      mSaisie: function (noms) { return "Rien n’a été envoyé : une saisie n’est pas enregistrée (" + noms + "). Cliquez d’abord sur « Enregistrer » ou « Annuler », en bas de la page."; },
      mRelire: "Le hub n’a pas rendu ses réglages : rien n’a été envoyé. Réessayez dans un instant.",
      pasPret: function (nom, raison) { return nom + " : éteint. " + raison; },
      illisible: "Réglage gardé illisible : tout reste éteint.",
      kpPasPret: "Indice Kp pas prêt : donnez l’adresse du fichier de la NOAA (Avancé).",
      epnPasPret: "Donnez l’adresse du fichier pour allumer.",
      autreSource: "Une autre source météo est réglée à la main : cette page ne la change pas.",
      ouvrirChamp: "Ouvrir le champ",
      seulAdmin: "Seul un administrateur peut changer ces réglages.",
      parties: function (n, m) { return n + (n > 1 ? " parties" : " partie") + " sur " + m; },
      resume: function (nom, etat) { return nom + " : " + etat; },
      avance: "Avancé",
      aucun: "Aucun champ à enregistrer.",
      changements: function (n) { return n + (n > 1 ? " changements à enregistrer." : " changement à enregistrer."); },
      annuler: "Annuler", enregistrer: "Enregistrer", enregistre: "Enregistré.",
      refuse: function (r) { return "Le hub a refusé : " + r; },
      sansReponse: "Pas de réponse du hub. Le changement a peut-être été appliqué. L’état montré est le dernier que le hub a rendu.",
      bascule: function (nom, on) { return nom + " : " + (on ? "allumé" : "éteint") + "."; },
      corrige: function (nom) { return "Corrigez d’abord le champ « " + nom + " »."; },
      absent: "Ce hub ne propose pas ces réglages : la page ne montre rien de plus."
    },
    en: {
      titre: "Weather and ionosphere",
      phrase: "What weather and the ionosphere change for your bases. Nothing replaces your GNSS measurements.",
      active: "on", coupe: "off", deuxPoints: ": ",
      origine: "Off by default",
      rien: "Everything is off: the hub contacts no weather service.",
      etatMeteo: { ok: "Weather: in service", en_attente: "Weather: first reading in progress", perimee: "Weather: values too old", panne: "Weather: not answering", autre: "Weather: to be checked", attenteEquipe: "Weather: ready" },
      maj: function (a) { return "Last update " + a + "."; },
      reste: function (noms) { return "Also turn on: " + noms; },
      localX: "No position is sent.",
      apportLocal: "the model weather for each base that has a position, to read on the base’s page;",
      verriez: "What you can turn on today:",
      apports: ["the ionosphere activity measured by your own bases (ROTI) and the Kp index, shown on this page;",
        "the tropospheric delay export (SINEX-TRO), to download from each base’s page;",
        "the comparison of these delays with a station of the EPN network, to read on each base’s page;",
        "the model weather for each base whose owner agrees, to read on the base’s page;",
        "an Open-Meteo try on a public place, with the value received."],
      accord: "A base is queried only if its owner has given consent.",
      allumer: "For a single part: its own switch, just below.",
      maitreSous: "One switch turns everything on or off.",
      mAllumerQ: "Turn “Weather and ionosphere” on?",
      mContact: function (c, km) {
        var l = [];
        if (c.om && !c.local) { l.push("Open-Meteo (the centre of a cell of about " + km + " km, only for bases whose owner has given consent)"); }
        if (c.kp) { l.push("NOAA (Kp index: nothing is sent)"); }
        if (c.epnOn) { l.push("the EPN file server, at the address set (the code of a reference station and the day, when an administrator runs a check)"); }
        if (c.autre) { l.push("the other weather source, set by hand and already on"); }
        if (c.local && !l.length) { return ""; }
        return l.length ? "The hub will contact: " + l.join("; ") + "." : "The hub will contact no outside service.";
      },
      mGratuit: "Open-Meteo online is free for non-commercial use. If your network sells a subscription or shows advertising, do not turn the online source on.",
      mConfid: "Mention this service in your privacy policy.",
      mLocal: "The weather comes from the server included in the hub.",
      mGarde: "The address already set is kept as it is, with its budget.",
      mReste: "These stay off, because they are not ready:",
      mAllumer: "Turn on",
      mEteindreQ: "Turn “Weather and ionosphere” off?",
      mEfface: "Erased: the stored weather values, the ROTI measurements, the stored Kp index.",
      mEffaceSansMeteo: "Erased: the ROTI measurements, the stored Kp index.",
      mEffaceEpn: "Also erased: the stored EPN comparisons.",
      mGardeLocal: "Kept: the settings. One click turns everything on again.",
      mGardeX: "Kept: the owners’ consents; today’s call counter; a pause requested by Open-Meteo.",
      mRallumer: "Turning off and on again resets nothing at Open-Meteo.",
      mNonChange: "Not changed:",
      mEteindre: "Turn off",
      mAllume: function (n) { return n + (n > 1 ? " parts turned on." : " part turned on."); },
      mEteint: "Everything is off.",
      mEteintSauf: "Turned off, except the other weather source: it was set by hand and this page does not change it.",
      mRien: "No part is ready: nothing was sent.",
      mRienAEteindre: "Nothing to turn off from this page.",
      mArret: function (nom, raison) { return "Stopped part-way: the hub refused “" + nom + "” (" + raison + "). Nothing else was sent. The state shown is the one the hub has just returned."; },
      mCoupure: function (nom) { return "Stopped part-way: no answer from the hub while sending “" + nom + "”. This setting may have been applied. Nothing was sent after it. The state shown is the last one the hub returned."; },
      mReessayer: "Retry what is left",
      mChange: "The hub’s settings changed in the meantime: nothing was sent. Read this updated window again before going on.",
      mPlusRien: "The hub’s settings changed in the meantime: nothing was sent, and there is nothing left to do.",
      mSaisie: function (noms) { return "Nothing was sent: an entry is not saved (" + noms + "). First click “Save” or “Cancel”, at the bottom of the page."; },
      mRelire: "The hub did not return its settings: nothing was sent. Try again in a moment.",
      pasPret: function (nom, raison) { return nom + ": off. " + raison; },
      illisible: "Stored setting unreadable: everything stays off.",
      kpPasPret: "Kp index not ready: give the address of the NOAA file (Advanced).",
      epnPasPret: "Give the file address to turn it on.",
      autreSource: "Another weather source was set by hand: this page does not change it.",
      ouvrirChamp: "Open the field",
      seulAdmin: "Only an administrator can change these settings.",
      parties: function (n, m) { return n + (n > 1 ? " parts" : " part") + " out of " + m; },
      resume: function (nom, etat) { return nom + ": " + etat; },
      avance: "Advanced",
      aucun: "No field to save.",
      changements: function (n) { return n + (n > 1 ? " changes to save." : " change to save."); },
      annuler: "Cancel", enregistrer: "Save", enregistre: "Saved.",
      refuse: function (r) { return "The hub refused: " + r; },
      sansReponse: "No answer from the hub. The change may have been applied. The state shown is the last one the hub returned.",
      bascule: function (nom, on) { return nom + ": " + (on ? "on" : "off") + "."; },
      corrige: function (nom) { return "First correct the field “" + nom + "”."; },
      absent: "This hub does not offer these settings: the page shows nothing more."
    }
  };

  // Volets ouverts ou fermés par la personne : gardés d'un rendu à l'autre.
  var ouverts = {};
  var focusApres = null, enCours = false;
  // Arrêt du maître en cours de route : { voulu, nom, muet, raison }. Gardé jusqu'à ce qu'il ne reste rien à faire.
  var suite = null;
  var MODULE = "open-meteo";

  // Une écriture qui n'aboutit pas : le hub a refusé (il dit pourquoi), ou il n'a pas répondu (Vigie.Muet, sans
  // texte) et on ne sait pas s'il a appliqué le réglage. La page ne parle pas de refus dans ce cas.
  function muet(e) { return e instanceof Vigie.Muet; }
  function echecEcriture(x, e) { return muet(e) ? x.sansReponse : x.refuse(e && e.message ? e.message : String(e)); }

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
        return '<details data-mv="' + id + '"' + (ouvert ? " open" : "") + ' style="margin-top:14px"><summary class="deplier"><span style="color:var(--mut);display:flex">' +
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

  function hoteDe(url) { try { return new URL(String(url).replace(/[{}]/g, "")).hostname.toLowerCase().replace(/\.$/, ""); } catch (e) { return ""; } }
  // Ce que le maître ferait, d'après l'état que le hub vient de rendre (jamais d'après un champ en cours de
  // saisie) : les écritures à envoyer, dans l'ordre de la page, et les parties laissées coupées avec leur raison.
  // Une partie déjà dans l'état voulu n'est pas réécrite. Aucune de ces routes n'est celle de l'accord.
  function planMaitre(lg, d, M, voulu) {
    var x = T[lg], B = {}, etapes = [], pas = [];
    disponibles(d).forEach(function (p) { p.bascules(lg, d, M).forEach(function (b) { b.panneau = p.id; B[b.cle] = b; }); });
    var src = B.source, roti = B.roti, kp = B.kp, tro = B["sinex-tro"], epn = B.epn;
    var plan = { etapes: etapes, pas: pas, om: false, local: false, kp: false, enLigne: false, autre: false, epn: false, epnOn: false };
    var manque = function (b, raison, volet, champ) { pas.push({ cle: b.cle, nom: b.titre, raison: raison, panneau: b.panneau, volet: volet || "", champ: champ || "" }); };
    var etape = function (b, corps) { etapes.push({ cle: b.cle, nom: b.titre, route: b.route, corps: corps }); };
    if (src) {
      var actifs = Array.isArray(d.src.active_modules) ? d.src.active_modules : [];
      var autre = !!d.src.enabled && actifs.length > 0 && actifs[0] !== MODULE;
      var m = (d.src.modules || []).filter(function (k) { return k && k.id === MODULE; })[0];
      var url = String((m && m.settings && m.settings.url) || "").trim();
      var allume = !!d.src.enabled && actifs[0] === MODULE;
      plan.local = !autre && VigieMeteoSource.locale(d);
      var garde = VigieMeteoSource.gardeRefusee(lg, d);
      plan.autre = autre;
      if (autre) { manque(src, x.autreSource); }
      else if (voulu && d.src.setting_unreadable) { manque(src, x.illisible); }
      // Adresse gardée qui demande (ou laisse choisir) un modèle écarté : le maître ne l'allume pas et le dit.
      else if (voulu && garde && !allume) { manque(src, garde, "om-avance", "mt-om-url"); }
      else if (voulu) {
        plan.om = true;
        plan.enLigne = hoteDe(url) === "api.open-meteo.com";
        if (!allume) { etape(src, { enabled: true, active_modules: [MODULE] }); }
      } else if (d.src.enabled) { etape(src, { enabled: false }); }
    }
    if (roti && kp) {
      var i = d.iono, kpPret = !!String(i.kp_url || "").trim();
      var corpsIono = function (on, avecKp) { return { enabled: on, elevation_mask_deg: Number(i.elevation_mask_deg), kp_enabled: avecKp, kp_url: i.kp_url || "" }; };
      if (voulu && i.setting_unreadable) { manque(roti, x.illisible); manque(kp, x.illisible); }
      else if (voulu) {
        // Le maître ne pose aucune adresse pour l'indice Kp : sans adresse réglée, il reste coupé et le dit.
        if (!kpPret) { manque(kp, x.kpPasPret, "iono-avance", "mt-kp-url"); }
        plan.kp = kpPret;
        // Un seul PUT pour les deux ; quand la mesure est déjà allumée, c'est l'indice Kp qui manque.
        if (!i.enabled || (kpPret && !i.kp_enabled)) { etape(i.enabled ? kp : roti, corpsIono(true, kpPret)); }
      } else if (i.enabled) { etape(roti, corpsIono(false, !!i.kp_enabled)); }
    }
    if (tro) {
      if (voulu && d.tro.setting_unreadable) { manque(tro, x.illisible); }
      else if (voulu ? !d.tro.enabled : !!d.tro.enabled) { etape(tro, { enabled: voulu }); }
    }
    if (epn) {
      // epn : elle est allumée ; epnOn : elle le sera après « Allumer », le hub joindra donc son serveur.
      var epnPret = !d.epn.setting_unreadable && !!String(d.epn.url || "").trim();
      plan.epn = !!d.epn.enabled;
      plan.epnOn = voulu && (plan.epn || epnPret);
      if (voulu && d.epn.setting_unreadable) { manque(epn, x.illisible); }
      else if (voulu && !epnPret) { manque(epn, x.epnPasPret, "tropo-avance", "mt-epn-url"); }
      else if (voulu ? !d.epn.enabled : !!d.epn.enabled) { etape(epn, { enabled: voulu }); }
    }
    return plan;
  }
  // Interrupteur d'ensemble : un vrai bouton pour un administrateur, une image de l'état pour les autres.
  function maitre(lg, d, on) {
    var x = T[lg], nom = esc(x.titre + x.deuxPoints + (on ? x.active : x.coupe));
    if (admin(d)) {
      return '<button type="button" class="interrupteur gd" id="maitre" role="switch" aria-checked="' + on + '" data-on="' + on + '" data-mt-maitre aria-label="' + nom +
        '" style="border:0;padding:0;flex:none"><span></span></button>';
    }
    return '<span class="interrupteur" id="maitre" role="img" data-on="' + on + '" data-mt-maitre aria-label="' + nom + '" style="flex:none"><span></span></span>';
  }

  // Bandeau d'état : l'interrupteur d'ensemble, « éteint » ou « N parties sur M », ce que la fonction
  // apporterait, et les parties qui ne sont pas prêtes avec leur raison.
  function bandeau(lg, d, M) {
    var x = T[lg], ps = toutesParties(lg, d), n = ps.filter(function (q) { return q.on; }).length;
    var tete = function (on, droite, sansMaitre, titre) {
      return '<div style="display:flex;align-items:center;gap:12px;flex-wrap:wrap">' + (sansMaitre ? "" : maitre(lg, d, on)) + '<h2 id="mt-etat" style="margin:0;' + VR.POLICE_TITRE +
        ';font-size:22px;font-weight:600;letter-spacing:-.01em">' + esc(titre || x.titre + x.deuxPoints + (on ? x.active : x.coupe)) + '</h2><span class="etq" style="margin-left:auto">' + droite + "</span></div>";
    };
    var p = function (t, fort) { return '<p style="margin:10px 0 0;font-size:' + (fort ? "15" : "14") + 'px;line-height:1.55;color:var(--ink' + (fort ? "" : "2") + ');max-width:80ch">' + t + "</p>"; };
    var droits = admin(d) ? "" : p(esc(x.seulAdmin));
    if (!ps.length) { return '<section class="p c12" data-mt="bandeau" data-etat="absent">' + tete(false, esc(x.origine), true) + p(esc(x.absent), true) + "</section>"; }
    // Sous le maître : ce qu'il fait ; après un arrêt en cours de route, ce qui s'est passé et le geste pour finir.
    var sous = admin(d) ? p(esc(x.maitreSous)) + S.annonce("maitre") +
      (suite ? '<div data-mt-arret>' + S.message("err", esc(suite.muet ? x.mCoupure(suite.nom) : x.mArret(suite.nom, suite.raison))) + S.rangee(S.bouton(esc(x.mReessayer), { act: "maitreReessayer", plein: true })) + "</div>" : "") : "";
    var local = !!d.src && VigieMeteoSource.locale(d);
    if (!n) {
      // Ce que la page promet, elle le tient : rien de ce qui n'est pas livré n'y figure.
      var liste = function (ls, quoi) {
        return '<ul data-mt-liste="' + quoi + '" style="margin:6px 0 0;padding-left:22px;font-size:14px;line-height:1.7;color:var(--ink2);max-width:80ch">' + ls.map(function (a) { return "<li>" + esc(a) + "</li>"; }).join("") + "</ul>";
      };
      return '<section class="p c12" data-mt="bandeau" data-etat="coupe">' + tete(false, esc(x.origine)) + sous + p(esc(x.rien), true) + p(esc(x.verriez)) + liste(local ? x.apports.slice(0, 3).concat(x.apportLocal, x.apports[4]) : x.apports, "aujourdhui") +
        p(esc(local ? x.localX : x.accord), true) + (admin(d) ? p(esc(x.allumer)) : droits) + "</section>";
    }
    var puces = ps.map(function (q) {
      return '<a href="#' + q.panneau + '" data-mt-vers="' + q.panneau + '" style="display:inline-flex;align-items:center;gap:8px;min-height:44px;padding:0 12px;border-radius:999px;border:1px solid var(--line);font-size:13px;color:var(--ink)">' +
        '<span aria-hidden="true" style="flex:none;width:10px;height:10px;border-radius:' + (q.on ? "50%;background:var(--ok)" : "2px;border:2px solid var(--mut);box-sizing:border-box") + '"></span>' +
        esc(x.resume(q.nom, q.on ? x.active : x.coupe)) + "</a>";
    }).join("");
    // Une partie pas prête reste coupée et dit pourquoi ; pour un administrateur, un lien mène au champ.
    var pas = planMaitre(lg, d, M, true).pas.map(function (q) {
      return '<li data-mt-pas-pret="' + esc(q.cle) + '">' + esc(x.pasPret(q.nom, q.raison)) + (admin(d) && q.champ ? ' <a href="#' + q.panneau + '" data-mt-vers="' + q.panneau + '" data-mt-volet="' + q.volet +
        '" data-mt-champ="' + q.champ + '" style="text-decoration:underline;display:inline-block;padding:12px 4px;margin:-12px 0">' + esc(x.ouvrirChamp) + "</a>" : "") + "</li>";
    }).join("");
    // Serveur inclus : la conclusion d'abord (« Météo : en service », dernière mise à jour), puis quoi faire s'il y a
    // lieu. Le reste est dans les plis.
    var e = local && VigieMeteoSource.allume(d) ? VigieMeteoSource.etat(lg, d, M) : null, titre = null, dit = "";
    if (e) {
      var age = VigieMeteoSource.releve(lg, d, M);
      titre = e.nom === "en_attente" && !admin(d) ? x.etatMeteo.attenteEquipe : x.etatMeteo[e.nom] || x.etatMeteo.autre;
      dit = '<div data-mt-conclusion="' + e.nom + '">' + (e.nom === "ok" ? "" : S.message(e.sorte, esc(e.texte))) + (age ? '<p data-mt-maj style="margin:10px 0 0;font-size:15px;line-height:1.55">' + esc(x.maj(age)) + "</p>" : "") + "</div>";
    }
    // Ce qui reste éteint s'allume d'un geste, avec la même fenêtre que l'interrupteur.
    var reste = admin(d) && !suite ? planMaitre(lg, d, M, true).etapes : [];
    var tout = reste.length ? S.rangee(S.bouton(esc(x.reste(reste.map(function (q) { return q.cle === "roti" ? (ps.filter(function (r) { return r.panneau === "ionosphere"; })[0] || q).nom : q.nom; }).join(", "))), { act: "maitreReste" })) : "";
    return '<section class="p c12" data-mt="bandeau" data-etat="active">' + tete(true, esc(x.parties(n, ps.length)) + (d.bases ? ' · <span data-mt-compteur>' + esc(VigieMeteoBases.compteur(lg, d)) + "</span>" : ""), false, titre) + dit + sous +
      '<div style="display:flex;gap:8px;flex-wrap:wrap;margin-top:14px">' + puces + "</div>" + tout + (d.bases ? VigieMeteoBases.suivant(lg, d) : "") +
      (pas ? '<ul data-mt-liste="pas-pret" style="margin:10px 0 0;padding-left:22px;font-size:14px;line-height:1.7;color:var(--ink2);max-width:80ch">' + pas + "</ul>" : "") + p(esc(!local ? x.accord : VigieMeteoSource.allume(d) ? x.mLocal + " " + VigieMeteoSource.sort(lg) : x.localX)) + droits + "</section>";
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
    // Après un arrêt du maître : dès qu'il ne reste plus rien à faire, le message et son bouton s'effacent.
    if (suite && (!ok || !planMaitre(lg, d, M, suite.voulu).etapes.length)) { suite = null; }
    var regle = !!d.src && VigieMeteoSource.allume(d) && VigieMeteoSource.locale(d);
    var panneaux = ps.map(function (p) {
      var resume = '<span style="color:var(--mut);display:flex">' + VR.ico(VR.I[p.icone]) + '</span><h2 style="margin:0;' + VR.POLICE_TITRE + ';font-size:18px;font-weight:600;letter-spacing:-.01em">' +
        esc(p.titre(lg)) + '</h2><span data-mt-resume style="margin-left:auto;font-size:13px;color:var(--mut)">' + esc(p.resume(lg, d, M)) + "</span>";
      // Volets ouverts d'origine, au téléphone aussi : chaque interrupteur se voit et s'allume d'un geste. Avec le
      // serveur inclus en service, tout est réglé : le bandeau dit la conclusion, les détails sont dans les plis.
      var ouvert = Object.prototype.hasOwnProperty.call(ouverts, p.id) ? ouverts[p.id] : !regle || p === VigieMeteoBases;
      return '<section class="p ' + p.classe + '" id="' + p.id + '" tabindex="-1" data-mt="' + p.id + '"><details data-mv="' + p.id + '"' + (ouvert ? " open" : "") +
        '><summary class="deplier" style="gap:10px">' + resume + '</summary><div style="margin-top:14px">' + p.corps(lg, d, M) + "</div></details></section>";
    }).join("");
    var n = ok ? nbChangements(lg, d, M) : 0;
    return VR.ph(esc(x.titre), esc(x.phrase), "") + '<div class="g">' + bandeau(lg, d, M) + panneaux + "</div>" +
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
  function viser(main, id, champ, volet) {
    var sec = main.querySelector("#" + id);
    if (!sec) { return; }
    ouvrirVolet(main, id);
    if (volet) { ouvrirVolet(main, volet); }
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
      a.addEventListener("click", function (ev) { ev.preventDefault(); viser(main, a.getAttribute("data-mt-vers"), a.getAttribute("data-mt-champ"), a.getAttribute("data-mt-volet")); });
    });
    if (focusApres) {
      var f = main.querySelector(focusApres === "maitre" ? "button[data-mt-maitre]" : '[data-ms="' + focusApres + '"]');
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
    main.addEventListener("change", function (ev) {
      // Le choix du serveur météo montre ou cache les champs d'une autre adresse.
      if (ev.target.id === "mt-om-choix") {
        outils.rendre();
        var choix = document.querySelector("[data-lang]:not([hidden]) #mt-om-choix");
        if (choix) { choix.focus({ preventScroll: true }); }
        return;
      }
      majBarre();
    });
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
        S.annoncer(cle, "err", echecEcriture(x, e));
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
        ouverts[b.panneau] = true; // le panneau où la personne agit ne se referme pas sous son doigt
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

    // Le maître. Rien n'est écrit avant le clic « Allumer » ou « Éteindre » de la fenêtre. Les écritures
    // partent l'une après l'autre ; au premier refus la page s'arrête, relit le hub et propose de finir.
    // Ce que la fenêtre dit et ce qui sera envoyé, d'après un relevé du hub : { pl, corps, raisons, empreinte }.
    function apercu(dx, voulu) {
      var pl = planMaitre(lg, dx, outilsPanneau(lg, dx), voulu);
      var raisons = pl.pas.map(function (q) { return x.pasPret(q.nom, q.raison); });
      var ps = [], par = function (t) { return "<p>" + esc(t) + "</p>"; };
      var liste = function (titre, ls) { return par(titre) + '<ul data-mt-dlg-liste style="margin:0 0 12px;padding-left:22px;line-height:1.6">' + ls.map(function (t) { return "<li>" + esc(t) + "</li>"; }).join("") + "</ul>"; };
      if (voulu) {
        var deg = Number(dx.src && dx.src.grid_deg) || 0.1;
        var contact = x.mContact(pl, VR.nombre(Math.max(1, Math.round(deg * 111)), lg, 0));
        if (contact) { ps.push(par(contact)); }
        if (pl.om && pl.local) { ps.unshift(par(x.mLocal + " " + VigieMeteoSource.sort(lg))); }
        if (pl.om && pl.enLigne) { ps.push(par(x.mGratuit)); }
        if (pl.om && !pl.local) { ps.push(par(x.mGarde)); }
        if ((pl.om && !pl.local) || pl.kp || pl.epnOn) { ps.push(par(x.mConfid)); }
        if (raisons.length) { ps.push(liste(x.mReste, raisons)); }
      } else {
        ps.push(par(pl.autre ? x.mEffaceSansMeteo : x.mEfface));
        if (pl.epn) { ps.push(par(x.mEffaceEpn)); }
        ps.push(par(pl.local ? x.mGardeLocal : x.mGardeX));
        if (pl.local) { ps.push("<p>" + VigieMeteoSource.suite(lg) + "</p>"); }
        if (!pl.local) { ps.push(par(x.mRallumer)); }
        if (raisons.length) { ps.push(liste(x.mNonChange, raisons)); }
      }
      var corps = ps.join("");
      return { pl: pl, corps: corps, raisons: raisons, empreinte: JSON.stringify([corps, pl.etapes]) };
    }
    // Comme toute confirmation de Vigie : la fenêtre s'ouvre sur « Annuler » ; rien ne part sans viser le bouton de l'action.
    function fenetreMaitre(vu, voulu, change) {
      var fen = S.dialogue(esc(voulu ? x.mAllumerQ : x.mEteindreQ), (change ? "<div data-mt-change>" + S.message("warn", esc(x.mChange)) + "</div>" : "") + vu.corps, [[x.annuler, null, null],
        [esc(voulu ? x.mAllumer : x.mEteindre), voulu ? { plein: true } : { danger: true }, function () { return executer(voulu, vu, true); }]], main.querySelector("button[data-mt-maitre]"));
      var non = fen && fen.querySelector(".pied button");
      if (non) { non.focus(); }
    }
    // Relevé frais du hub. Un réglage que la page montrait et que le hub ne rend plus : on ne devine pas.
    function relever() {
      return charger(outils.api).then(function (dx) {
        if (["src", "iono", "tro", "epn"].some(function (k) { return d[k] && !dx[k]; })) { throw new Error(x.mRelire); }
        return dx;
      }).catch(function () { throw new Error(x.mRelire); });
    }
    // `vu` : ce que la personne a accepté. Rend faux pour garder une fenêtre ouverte (S.dialogue).
    function executer(voulu, vu, parFenetre) {
      if (enCours) { return Promise.resolve(true); }
      enCours = true;
      focusApres = "maitre";
      return relever().then(function (dx) {
        // « Annuler » ou Échap pendant la relecture : rien n'est envoyé.
        if (parFenetre && !S.dialogueOuvert()) { enCours = false; return true; }
        var neuf = apercu(dx, voulu);
        if (neuf.empreinte !== vu.empreinte) {
          enCours = false;
          if (neuf.pl.etapes.length) { fenetreMaitre(neuf, voulu, true); return false; }
          S.annoncer("maitre", "warn", [x.mPlusRien].concat(neuf.raisons).join(" "));
          outils.rafraichir();
          return true;
        }
        return envoyerPlan(voulu, neuf.pl);
      }, function (e) {
        enCours = false;
        if (parFenetre) { throw e; }   // montré dans la fenêtre, qui reste ouverte
        S.annoncer("maitre", "err", e.message);
        outils.rendre();
        return true;
      });
    }
    function envoyerPlan(voulu, pl) {
      var k = 0;
      var suivant = function () {
        if (k >= pl.etapes.length) { return Promise.resolve(); }
        return outils.api(pl.etapes[k].route, { methode: "PUT", corps: pl.etapes[k].corps }).then(function () { k++; return suivant(); });
      };
      return suivant().then(function () {
        enCours = false; suite = null;
        S.annoncer("maitre", "ok", voulu ? x.mAllume(pl.etapes.length) : pl.autre ? x.mEteintSauf : x.mEteint);
        outils.rafraichir();
        return true;
      }, function (e) {
        enCours = false;
        suite = { voulu: voulu, nom: pl.etapes[k].nom, muet: muet(e), raison: e && e.message ? e.message : String(e) };
        // Efface un « Tout est éteint. » ou « N parties allumées. » encore à l'écran, devenu faux.
        S.annoncer("maitre-arret", "err", "");
        outils.rafraichir();
        return true;
      });
    }
    // L'interrupteur d'ensemble n'envoie que ce que le hub garde. Un champ tapé et pas enregistré montrerait donc
    // autre chose que ce qui serait allumé : la page demande d'abord d'enregistrer ou d'annuler.
    function saisieEnCours() {
      var noms = champs.filter(function (c) { return M.modifie(c); }).map(function (c) { return c.libelle; });
      if (!noms.length) { return false; }
      focusApres = "maitre";
      S.annoncer("maitre", "warn", x.mSaisie(noms.join(", ")));
      outils.rendre();
      return true;
    }
    // Le geste d'ensemble : il ouvre toujours sa fenêtre, sauf s'il n'y a rien à faire.
    function demander(voulu) {
      if (enCours || S.dialogueOuvert() || (voulu && saisieEnCours())) { return; }
      var vu = apercu(d, voulu);
      if (!vu.pl.etapes.length) {
        focusApres = "maitre";
        S.annoncer("maitre", "warn", [voulu ? x.mRien : x.mRienAEteindre].concat(vu.raisons).join(" "));
        outils.rendre();
        return;
      }
      fenetreMaitre(vu, voulu, false);
    }
    var bm = main.querySelector("button[data-mt-maitre]");
    if (bm) {
      bm.addEventListener("click", function () { demander(bm.getAttribute("aria-checked") !== "true"); });
    }

    var actions = {
      maitreReste: function () { demander(true); },
      maitreReessayer: function () { if (suite && !(suite.voulu && saisieEnCours())) { executer(suite.voulu, apercu(d, suite.voulu), false); } },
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
          S.annoncer("meteo", "err", echecEcriture(x, e));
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
    if (d.src) { VigieMeteoSource.lectureAuto(d, ctx); }
  }

  Vigie.page({
    onglet: "caster.html", sous: "meteo.html",
    titre: { fr: T.fr.titre, en: T.en.titre },
    intervalle: 60000,
    charger: charger, contenu: contenu, brancher: brancher,
    // Raccourcis de l'Index : meteo.html#maitre (l'interrupteur d'ensemble), #open-meteo, #bases, #ionosphere, #troposphere.
    destination: function (id, main) {
      if (id === "maitre") {
        var m = main.querySelector("[data-mt-maitre]"), b = main.querySelector('[data-mt="bandeau"]');
        if (b) { b.scrollIntoView({ block: "start" }); }
        if (m && m.focus) { m.focus({ preventScroll: true }); }
        return;
      }
      if (PANNEAUX.some(function (p) { return p.id === id; })) { viser(main, id); }
    }
  });
})();
