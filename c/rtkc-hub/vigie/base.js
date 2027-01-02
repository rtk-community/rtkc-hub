// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2024-2026 RTK Community
//
// Interface Vigie du hub C : fiche d'une base, « base.html#CODE ». Données du hub : /api/v1/bases/{mp}, …/receivers, …/events, …/receiver,
// …/sky (signal de chaque récepteur), /api/v1/stats/bases/{mp}, /api/v1/bases-live,
// /api/v1/bases-extras, /api/v1/sessions, /api/v1/updates/releases, …/update-offers (« Proposer au
// propriétaire », propre au hub C : proposer, retirer ; accepter ou refuser pour le propriétaire). Les réglages de la
// fiche (interrupteurs, antenne, état, identifiants, archivage, position ECEF, propriétaire) sont
// dans « Réglages et accès », avec la liaison Station (/api/v1/pairing/linked?mountpoint=…,
// …/unlink-station), la comparaison avec une station EPN (…/tropo/epn, propre au hub C)
// et l'accord du propriétaire pour la météo (…/meteo/accord, propre au hub C).
// L'agitation de l'ionosphère sur 24 heures (…/iono, propre au hub C) est dans « Qualité », si sa mesure
// est allumée ; la courbe ne se sert pas du détail par satellite, il n'est donc pas demandé.
// La météo du modèle (…/meteo, propre au hub C, équipe seulement) est aussi dans « Qualité », quand Open-Meteo
// est allumé : dernière analyse et courbes de sept jours.
(function () {
  "use strict";
  var esc = VB.esc, MONO = VB.MONO;
  var MP_RE = /^[A-Za-z0-9_.-]{1,100}$/;
  var SIT = ["roof", "ground_mast", "pylon", "coast", "mountain", "offshore", "mobile"];
  var ONGLETS = ["qualite", "acces", "historique", "maj", "recepteurs"];
  var DROITS = { admin: 3, operator: 2 };

  var T = {
    fr: {
      bases: "Bases", fil: "Fil d’Ariane", parties: "Parties de la fiche", chargement: "Chargement…",
      onglets: ["Qualité", "Réglages et accès", "Historique", "Mises à jour", "Récepteurs"],
      inconnueT: "Base inconnue", inconnueX: function (mp) { return "Aucune base « " + mp + " » sur ce hub. Elle a peut-être été archivée ou renommée."; },
      aucuneT: "Aucune base choisie", aucuneX: "Choisissez une base dans la liste ou sur la carte.", retour: "Revenir à la liste",
      phrase: function (mp, n, proprio, depuis) {
        return "Base " + mp + (n === null ? "" : ", " + n + " récepteur" + (n > 1 ? "s" : "")) + (proprio === null ? ", sans propriétaire" : proprio ? ", propriétaire " + proprio : "") +
          "." + (depuis ? " Créée le " + depuis + "." : "");
      },
      diffuseDepuis: function (d) { return "Diffuse depuis " + d; }, diffuse: "Diffuse", muetteDepuis: function (d) { return "Muette depuis " + d; }, muette: "Muette",
      aValider: "À valider", quarantaine: "En quarantaine", degradee: "Dégradée", archivee: "Archivée", etatInconnu: "État inconnu",
      ecrire: "Écrire au propriétaire", prevenir: "Prévenir le propriétaire", pause: "Mettre en pause", reprendre: "Remettre en service", revalider: "Remettre à valider",
      dispo: "Disponibilité", dispoSous: function (j, n) { return "Minutes avec trafic · " + j + " jours · " + n + (n > 1 ? " jours incomplets" : " jour incomplet"); },
      signal: "Signal moyen", satSuivis: function (n) { return n + " satellites suivis"; }, rovers: "Rovers servis", maintenant: "en ce moment",
      pic: function (n, j) { return "pic : " + n + " " + j; }, qualiteFlux: "Qualité du flux", scoreSous: "score moyen, 30 jours",
      latence: "Latence des corrections", latenceSous: "moyenne, côté hub", sansDonnee: "aucune donnée",
      resumeCourbes: "Disponibilité sur 30 jours et signal sur 24 heures", detailMv: "Détails du calcul", sansReleve: "sans donnée",
      dispoT: "Disponibilité, 30 derniers jours", unBaton: "un bâton par jour",
      dispoAria: function (n, pire) { return "Disponibilité par jour sur " + n + " jours" + (pire ? ", la plus basse à " + pire + " %" : ""); },
      pireJour: function (j, d) { return "Le " + j + " : " + d + " sans diffusion."; }, toutJour: "Aucune journée incomplète.",
      dispoVideT: "Aucun trafic noté", dispoVideX: "Le hub n’a noté aucun octet reçu de cette base sur 30 jours.",
      signalT: "Signal moyen par récepteur", signalDroite: "dB-Hz, 24 heures", recepteur: "Récepteur",
      signalAria: function (n) { return "Signal moyen " + (n > 1 ? "des " + (["deux", "trois", "quatre"][n - 2] || n) + " récepteurs" : "du récepteur") + " sur 24 heures"; }, hier: "hier",
      signalVideT: "Aucun relevé du ciel sur 24 heures", signalVideX: "Le hub n’a reçu aucune observation des satellites de cette base depuis hier : le suivi est peut-être coupé ou la base muette.",
      recepteurs: "Récepteurs", places: function (n) { return n + " sur 4 places"; },
      liaisonT: "Accès de la Station au hub", liaisonX: "Les jetons qui relient la RTKC Station de cette base au hub (voir, créer, remplacer, révoquer) et le certificat du hub (hub-ca.pem).",
      liaisonLien: function (mp) { return "Gérer les accès de " + mp; },
      tetesRcv: ["N°", "Nom", "Modèle", "Montage", "État", "Satellites", "Signal", "Micrologiciel"], sat: "sat.",
      rcvVideT: "Aucun récepteur déclaré", rcvVideX: "La station de cette base n’a pas encore décrit son récepteur.",
      maj: "Mises à jour", proposees: function (n) { return n + (n > 1 ? " proposées" : " proposée"); }, aJour: "à jour", installee: "Installée : ",
      versionInconnue: "Version de la station inconnue", versionInconnueX: "La station n’a pas encore indiqué sa version au hub.",
      stationAJour: "La station a la dernière version publiée sur ce hub.", microRcv: function (n) { return "Micrologiciel du récepteur " + n; }, rcvs: function (l) { return l.length > 1 ? "Récepteurs " + l.slice(0, -1).join(", ") + " et " + l[l.length - 1] : "Récepteur " + l[0]; },
      disponible: function (v) { return v + " prévu"; }, rcvAJour: "Récepteurs", rienPrevu: "aucune mise à jour prévue",
      majNote: "Les versions et les plans de mise à jour se gèrent dans Système › Mises à jour.", planifier: "Planifier une mise à jour", notes: "Voir les notes de version",
      notesT: function (v) { return "Notes de version · " + v; }, sansNotes: "Aucune note pour cette version.", fermer: "Fermer",
      majNoteOffre: "Le hub propose, le propriétaire décide : une version proposée n’est installée sur la station qu’avec son accord.",
      proposer: "Proposer au propriétaire", retirer: "Retirer la proposition", accepter: "Accepter la mise à jour", refuser: "Refuser",
      enAttente: "Proposée au propriétaire", attenteX: function (v, q, qui) { return v + ", le " + q + (qui ? " par " + qui : "") + " · en attente"; },
      proposeeVous: function (qui, q) { return "Proposée " + (qui ? "par " + qui + " " : "") + "le " + q; }, motEquipe: "Mot de l’équipe : ",
      derniere: "Dernière proposition", issue: { accepted: "acceptée", refused: "refusée", cancelled: "retirée" },
      derniereX: function (v, etat, q) { return v + " " + etat + " le " + q; },
      proposerT: function (v, mp) { return "Proposer RTKC Station " + v + " au propriétaire de " + mp + " ?"; },
      proposerX: function (mp) { return "Le propriétaire de " + mp + " la voit dans son accueil et sur cette fiche, puis l’accepte ou la refuse. Rien n’est envoyé à la Station avant son accord ; s’il accepte, la mise à jour est planifiée pour cette base seule, dans les deux heures."; },
      noteOffre: "Mot pour le propriétaire (facultatif)", noteReponse: "Mot pour l’équipe (facultatif)", noteAide: "500 caractères au plus, noté dans l’historique de la base.",
      noteFausse: "Le mot dépasse 500 caractères ou contient des caractères de commande.",
      proposee: function (mp) { return "Mise à jour proposée au propriétaire de " + mp + "."; },
      retirerT: function (v) { return "Retirer la proposition de " + v + " ?"; }, retirerX: "Le propriétaire ne la verra plus. Le retrait est noté dans l’historique de la base.", retiree: "Proposition retirée.",
      accepterT: function (v, mp) { return "Installer RTKC Station " + v + " sur " + mp + " ?"; },
      accepterX: function (mp) { return "La mise à jour est planifiée tout de suite pour la Station de " + mp + " : elle s’installe dans les deux heures, quand la Station interroge le hub. Votre réponse est notée dans l’historique de la base."; },
      acceptee: function (mp) { return "Mise à jour acceptée : elle est planifiée pour " + mp + "."; },
      refuserT: function (v) { return "Refuser RTKC Station " + v + " ?"; }, refuserX: "Rien n’est installé. L’équipe du réseau voit votre refus dans l’historique de la base.", refusee: "Mise à jour refusée.",
      ordres: "Mises à jour des récepteurs", tetesOrdres: ["Montage", "Micrologiciel", "État", "Prévu entre", "Raison"],
      ordresVideT: "Aucun ordre de mise à jour", ordresVideX: "Aucune mise à jour de micrologiciel n’a été demandée pour cette base.",
      ordreEtats: { planned: "prévu", served: "envoyé", downloading: "téléchargement", running: "en cours", installed: "installé", failed: "échec", refused: "refusé", cancelled: "annulé" },
      historique: "Historique", derniers: "derniers évènements", tous: function (n) { return n + " évènements"; },
      histVideT: "Aucun évènement", histVideX: "Rien n’est encore noté pour cette base.",
      journalCoupe: "Le journal des bases est coupé : l’auteur des validations et des changements d’état n’est pas noté (Système › Données › Journal des bases).",
      sources: { station: "station", alert: "hub", moderation: "modération", journal: "hub", notice: "hub", survey: "levé" },
      position: "Position de référence", validee: "validée", aDefinir: "à définir", valideeLe: "Validée le", par: ", par ",
      ecart: "Écart depuis", precision: "Précision", coordonnees: "Coordonnées", situation: "Situation de l’antenne", nonSaisie: "non saisie",
      arp: function (h) { return h + " m au-dessus du repère"; }, hauteurs: function (e, o, m) { return "Hauteur ellipsoïdale " + e + " m" + (o ? ", altitude " + o + " m (" + m + ")" : "") + "."; },
      saisirSit: "Saisir la situation de l’antenne",
      sit: { roof: "Toit", ground_mast: "Mât au sol", pylon: "Pylône", coast: "Littoral ou port", mountain: "Montagne", offshore: "En mer, plateforme", mobile: "Mobile, navire" },
      sitT: function (mp) { return "Situation de l’antenne · " + mp; },
      sitIntro: "Ce que l’on ne peut pas mesurer d’ici : où l’antenne est posée. La hauteur de l’ARP sert aux calculs de position.",
      poseeSur: "Posée sur", nonRenseigne: "Non renseigné", hauteur: "Hauteur de l’ARP au-dessus du repère (m)", hauteurAide: "Entre 0 et 100 m ; vide si l’ARP est le point voulu.", hauteurEquipe: "Seule l’équipe du hub peut la changer.",
      sitNote: "La position de référence ne change pas.", annuler: "Annuler", enregistrer: "Enregistrer",
      hauteurFausse: "Hauteur invalide : entre 0 et 100 m.",
      sitOkT: "Situation enregistrée", sitOkX: function (s, qui, j, h) { return s + ". Saisi" + (qui ? " par " + qui : "") + " le " + j + " à " + h + "."; },
      sitEchecT: "Situation non enregistrée",
      ecrireT: function (mp) { return "Écrire au propriétaire de " + mp; }, ecrireIntro: "Le message s’affiche sur la station de la base, à sa prochaine liaison avec le hub.",
      message: "Message", messageAide: "De 1 à 500 caractères.", gravite: "Importance", graves: [["info", "Information"], ["warning", "Avertissement"], ["critical", "Urgent"]],
      envoyer: "Envoyer", messageFaux: "Le message doit faire de 1 à 500 caractères.", envoye: "Message envoyé à la station.",
      pauseT: function (mp) { return "Mettre " + mp + " en pause ?"; }, pauseX: "La base passe en quarantaine : elle est retirée de la sourcetable et sa source connectée est coupée. Rien n’est effacé.",
      reprendreT: function (mp) { return "Remettre " + mp + " en service ?"; }, reprendreX: function (e) { return "La base retrouve son état d’avant la pause (« " + e + " ») et revient dans la sourcetable."; },
      revaliderT: function (mp) { return "Remettre " + mp + " à valider ?"; }, revaliderX: "Cette base n’a jamais été validée : elle retourne « À valider » (elle revient dans la sourcetable). Elle ne deviendra active qu’une fois validée par l’équipe.",
      confirmer: "Confirmer", etatFait: function (mp, e) { return mp + " : état « " + e + " »."; },
      etats: { validation: "À valider", active: "Active", degraded: "Dégradée", quarantine: "Quarantaine", archived: "Archivée" },
      reglages: "Réglages de la base", reglagesDroite: "équipe du hub",
      flags: [["qc_enabled", "Suivi (QC, ciel, flux)", "contrôle qualité et page Signal des bases", "toujours actif pour une base locale"],
        ["ppp_enabled", "Suivi PPP", "position calculée avec les corrections SSR"], ["rtk_enabled", "Contrôle RTK", "lignes de base depuis les voisines"],
        ["ginan_enabled", "Ginan", "SSR régional ; antenne réelle et référence exigées"],
        ["vpn_required", "VPN obligatoire", "source coupée si elle arrive hors tunnel"]],
      grpSert: "À quoi elle sert", grpSuivi: "Contrôles et liaison", vbs: "Utilisée par le VBS", vbsX: "aide à calculer la station virtuelle", oui: "oui", non: "non",
      near: "Servie par NEAR", nearX: {
        oui: "donnée aux rovers proches", retiree: "Retirée de NEAR", deplacee: "Antenne déplacée : retirée d’office", reservee: "Réservée aux comptes : NEAR ne la donne pas.",
        quarantaine: "En quarantaine : coupée pour tout le monde.", archivee: "Archivée : coupée pour tout le monde.", relayee: "Lue sur un autre caster : NEAR ne donne que les bases locales.",
        attente: "Pas encore dans NEAR : position à contrôler"
      },
      nearAttente: {
        owner_position: "La position vient du propriétaire, et la base n’a encore rien envoyé (message 1005 ou 1006) qui la confirme à 500 m près. Elle entrera seule dans NEAR dès que ce sera le cas ; un opérateur peut la faire entrer tout de suite.",
        automatic_service: "Elle a été mise en service automatiquement, dès sa première position : on peut la demander par son nom. Elle entrera seule dans NEAR après une heure de position stable, à 500 m au plus de sa référence ; un opérateur peut la faire entrer tout de suite."
      },
      nearSansSuivi: "Suivi PPP et contrôle RTK éteints : sans l’un des deux, elle attend un opérateur.",
      nearLoin: function (km) { return "Elle est publiée à " + km + " km de sa référence : en l’état, elle attend un opérateur."; },
      nearControlee: "Position contrôlée : faire entrer dans NEAR",
      nearLe: function (j) { return " le " + j; }, nearMotif: "motif : ", nearAcces: "Voir l’accès",
      nearEtat: {
        moved: "Le hub la juge encore déplacée. Elle revient seule après une heure de position stable ; remise à la main, elle ressort en une minute environ.",
        stable: "Position redevenue stable : elle revient seule au bout d’une heure.",
        unknown: "Position non contrôlée pour l’instant : elle ne reviendra pas seule. Vérifiez sa position avant de la remettre."
      },
      nearAussi: "Aussi retirée de NEAR", nearSansValider: "Sa position n’est pas surveillée tant qu’elle est à valider : si l’antenne bouge, le hub ne le verra pas.",
      nearRessort: "Le hub la juge encore déplacée : elle ressortirait en une minute environ.",
      nearLevee: function (mp) { return "Retrait de " + mp + " levé, mais NEAR ne la donne toujours pas : antenne jugée déplacée, ou base réservée."; },
      nearAnnuleRetrait: function (mp) { return mp + " de nouveau hors de NEAR, retirée cette fois par l’équipe : elle ne reviendra pas seule."; },
      nearBouge: "Le hub juge aussi son antenne déplacée.", nearBougeAttente: "Vérifiez-la. Avec l’interrupteur, un opérateur lève d’abord l’attente, puis ce retrait.", nearAValider: "Base à valider : NEAR la donne déjà.",
      nearSansControle: "Position non contrôlée : si l’antenne bouge, le hub ne le verra pas (suivi PPP et contrôle RTK éteints).",
      nearPourquoi: "Pourquoi ? (facultatif)", nearRetirer: "Retirer de NEAR", nearServir: "Servir par NEAR",
      nearNom: function (mp) { return mp + " continue d’émettre : on peut encore la demander par son nom."; }, nearRetour: "Des rovers proches peuvent passer sur cette base.",
      nearFaitNon: function (mp) { return mp + " retirée de NEAR."; }, nearFaitOui: function (mp) { return mp + " servie par NEAR."; }, nearReste: "Elle resterait écartée pour l’instant : antenne jugée déplacée, ou base réservée.",
      pasApplique: "Pas encore appliqué : le caster n’a pas repris sa table. Le hub réessaie chaque minute.",
      active: "activé", desactive: "désactivé", nomAffiche: "Nom affiché", nomAfficheAide: function (mp) { return "Titre de la fiche, listes et carte. Visible aussi dans la table des sources. Vide : " + mp + "."; },
      nomModifier: "Modifier le nom", nomX: function (mp) { return "Les rovers se connectent toujours avec « " + mp + " » : rien n’est coupé."; }, nomLong: "100 caractères au plus.", antenne: "Antenne réelle (ANTEX)", antenneAide: function (a) { return "Antenne déclarée par la station : " + a + ". L’antenne réelle sert aux calculs seulement."; },
      repere: "Repère", repereDate: "Changer le repère efface la date et la vitesse de la position.", reperes: [["", "Celui du réseau"], ["ETRF2000", "ETRF2000 / RGF93 v2b"], ["ITRF2020", "ITRF2020"]],
      etat: "État", changerEtat: "Changer l’état", identifiants: "Régénérer les identifiants", archiver: "Archiver",
      etatConfirmeX: function (mp, e) { return "Passer " + mp + " en « " + e + " » ? La base est retirée de la sourcetable et sa source connectée est coupée."; },
      credT: function (mp) { return "Régénérer le mot de passe de source de " + mp + " ?"; }, credX: "L’ancien cesse de fonctionner : la station devra être reconfigurée.",
      regenerer: "Régénérer", casterPasAJour: "Le caster n’est pas encore à jour : le hub refait l’essai dans la minute. D’ici là, l’ancien mot de passe peut encore servir.", secret: "Nouveaux identifiants de source", secretIntro: "Notez-les maintenant : le mot de passe ne sera plus jamais affiché.",
      mp: "Point de montage", user: "Utilisateur", mdp: "Mot de passe",
      delier: "Délier", delierT: function (nom) { return "Délier la Station « " + nom + " » ?"; },
      delierX: function (noms) { return "Le hub coupera les accès de cette Station et la publication de " + noms + ". Chaque base gardera son nom et son historique. La Station pourra demander un nouvel appairage."; },
      deliee: "Station déliée. Accès retirés et publication coupée.",
      publicationAttente: "Station déliée et accès retirés. Vérifiez que la publication est bien coupée.",
      liaisonChangee: "La liaison a changé. Vérifiez la Station avant de réessayer.",
      delierIncertain: "Le hub n’a pas confirmé le résultat. Vérifiez la liste des Stations reliées.",
      stationLiee: "Station reliée", sansNom: "Station sans nom", liaisonIllisible: "Impossible de vérifier la liaison avec la Station.",
      ancienneLiaison: "Station reliée avec l’ancien parcours",
      publicationSeule: "Aucune Station appairée. Cette base publie avec un mot de passe.",
      couperPublication: "Couper la publication", publicationCoupee: "Publication coupée. Le nom et l’historique sont conservés.",
      couperT: function (mp) { return "Couper la publication de " + mp + " ?"; },
      couperX: "Le mot de passe sera retiré et la source déconnectée. La base gardera son nom et son historique.",
      delierAide: "Délier coupe les accès de la Station et la publication de toutes ses bases. Archiver retire uniquement cette base de la liste des flux et coupe sa source.",
      archT: function (mp) { return "Archiver " + mp + " ?"; }, archX: "La base est retirée de la sourcetable et sa source est coupée. L’historique est conservé.", archivee2: function (mp) { return mp + " archivée."; },
      enregistre: "Enregistré.", ecef: "Position de référence ECEF", ecefDroite: "mètres", ecefAide: "Ou « Adopter » une position calculée par un levé absolu (Autres données, plus bas).", ecefPoint: function (p, deduit) { return "Point de cette position : " + p + (deduit ? ", déduit de l’antenne annoncée" : "") + "."; },
      ecefFaux: "Position ECEF invalide : saisissez X, Y et Z en mètres, à une distance du centre de la Terre comprise entre 6 300 et 6 400 km.",
      ecefDate: "Date de la position (année, facultatif)", ecefDateAide: "Exemple : 2019,5 pour le milieu de 2019. Changer la position ou le repère efface la date et la vitesse enregistrées.",
      ecefVit: "Vitesse X Y Z (m par an, facultatif)", ecefVitAide: "Exemple : −0,012 0,017 0,011. Avec la date, le hub tient compte du mouvement du sol avant de juger la base déplacée.",
      ecefVitFausse: "Date : une année, comme 2019,5. Vitesse : trois nombres en mètres par an, séparés par des espaces, toujours avec la date.",
      ecefHors: "Position hors d’Europe : l’ITRF2020 convient mieux que l’ETRF2000.", ecefHorsOui: "Mes coordonnées sont en ITRF2020",
      meT: "Météo de cette base", meJ: "J’accepte que le hub demande la météo de la zone de cette base", meOui: "Accord donné", meNon: "Le propriétaire n’a pas donné son accord.",
      meSans: "Cette base n’a pas de propriétaire : personne ne peut donner l’accord.", meDistante: "Base lue sur un autre caster : non concernée.", mePos: "La base n’a pas de position enregistrée.",
      meLocale: "La météo de cette base vient du serveur inclus dans le hub : aucune position n’est envoyée, aucun accord n’est demandé.",
      meGarde: "Un accord avait été donné : il est gardé, et ne servira que si le hub passe à un service extérieur.",
      meOff: "Le hub ne contacte pas Open-Meteo. Rien ne lui est envoyé pour cette base.", meAutre: "La source météo choisie sur ce hub n’est pas Open-Meteo : l’accord n’est pas proposé ici.", mePart: "Point envoyé à Open-Meteo", mePartirait: "Point qui serait envoyé", meRetirer: "Retirer l’accord",
      meRetirerQ: function (mp) { return "Retirer l’accord de " + mp + " ?"; }, meRetirerX: "Le hub ne demandera plus la météo de cette base. Seul son propriétaire pourra redonner l’accord.", meRetire: "Accord retiré.",
      meReserve: "Les valeurs reçues sont réservées à l’équipe du hub : vous voyez votre accord, pas les valeurs.",
      proprio: "Propriétaire et accès", proprioDroite: "", proprietaire: "Propriétaire", aucun: "Aucun", origine: "Origine", origines: { local: "Locale (la station se connecte au hub)", remote: "Distante (le hub lit un autre caster)" },
      hote: "Caster distant", vpn: "Adresse VPN", aucune: "aucune", lectureSeule: "Votre compte voit ces réglages sans pouvoir les changer.",
      autres: "Autres données", autresDroite: "levé, adoption PPP, troposphère, RINEX",
      levT: "Levé absolu", levX: "PPP statique avec les produits IGS précis, calculé par le hub : la coordonnée reste dans ce hub.",
      levEtat: { recording: "enregistrement", waiting_products: "en attente des produits IGS", computing: "calcul", done: "calculé", failed: "échec", cancelled: "annulé" },
      levConseille: function (h) { return h + " h (conseillé)"; }, levPourEssai: function (h) { return h + " h (essai, non adoptable)"; },
      levDureeX: "24 h sont conseillées : c’est la durée demandée par Centipède. Un levé de 1 h ou 6 h est un essai : il ne peut pas être adopté comme position de la base.",
      levEssai: "Essai : moins de 12 h de mesures. Ce levé ne peut pas être adopté.", levLanceEssai: "C’est un essai : il ne pourra pas être adopté.",
      levCourt: "Moins de 24 h de mesures : ce n’est pas la durée demandée par Centipède.",
      levAucun: "Aucun levé.", levDuree: "Durée du levé", levLancer: "Lancer un levé absolu", levAnnuler: "Annuler le levé", levLance: function (h) { return "Levé absolu lancé (" + h + " h d’enregistrement)."; },
      levAnnule: "Levé annulé.", levAnnulerQ: function (id) { return "Annuler le levé n° " + id + " ?"; }, levN: function (id) { return "Levé n° " + id; },
      levPoint: { l1_pc: "centre de phase L1", arp: "ARP (point de référence de l’antenne)", marker: "repère au sol" }, levAdopter: "Adopter", levAdopterConfirmer: "Adopter après confirmation", levRefuse: "Adoption refusée",
      levRefuseX: function (r, conseil) { return "Ce levé ne peut pas devenir la position de la base : " + r + "." + (conseil ? " " + conseil + "." : ""); },
      levDates: function (a, b) { return "Mesures du " + a + " au " + b; }, levAutre: "Un levé plus ancien peut être adopté :",
      levAvantX: function (r) { return "Avant de lancer : " + r + ". Un levé lancé maintenant ne pourra pas être adopté."; }, levAvantDouteux: function (r) { return "Avant de lancer : " + r + "."; },
      levVersAntenne: "Régler l’antenne", levLancerQ: function (r) { return "Ce levé ne pourra pas être adopté : " + r + ".\nLe lancer quand même ?"; },
      levConfirmeX: function (r) { return "Levé à confirmer : " + r + "."; },
      levConfirmeQ: function (r) { return "Ce levé est douteux : " + r + ".\nSi sa position est fausse, toutes les corrections de la base le seront aussi. L’adopter quand même ?"; },
      levAdopterQ: function (p, sol) { return "Adopter le " + p + " comme position de référence de la base ? Elle servira au contrôle. " + (sol ? "Un relais qui diffuse la référence enverra l'ARP en 1005, calculé avec la hauteur d'antenne de la base ; sans cette hauteur, il attend." : "Un relais qui diffuse la référence l'enverra en 1005."); },
      levAdopte: "Position de référence adoptée.", levHisto: function (n) { return n + " levé" + (n > 1 ? "s" : "") + " au total"; },
      adT: "Adoption de la moyenne PPP", adX: "La moyenne des solutions PPP fixées de la base devient sa position de référence. L’état dit si la nouvelle position a été relue sur le flux des relais, pas seulement enregistrée.",
      adEtat: { diffusion_en_attente: "enregistrée, diffusion en attente (pas encore relue sur le flux)", diffusee_verifiee: "diffusée et vérifiée sur le flux des relais", aucun_relais: "enregistrée ; aucun relais ne diffuse cette référence, rien à relire", remplacee: "remplacée depuis par une autre position" },
      adAucune: "Aucune adoption PPP.", adDerniere: "Dernière adoption", adN: function (id) { return "Adoption n° " + id; }, adSolutions: function (n, m) { return n + " solutions moyennées (minimum " + m + ")"; },
      adControle: "Dernier contrôle", adVerifiee: "Vérifiée le", adCause: "Cause", adSourcetable: "Sourcetable non mise à jour", adPar: "Par", adMin: function (m) { return "Minimum exigé par le hub : " + m + " solutions."; },
      adAdopter: "Adopter la moyenne PPP", adAdopterQ: function (mp) { return "Adopter la moyenne PPP comme position de référence de " + mp + " ? Les relais qui diffusent la référence prendront la nouvelle position."; },
      adEcart: function (n, plan, haut) { return "Moyenne de " + n + " solutions. " + (plan === null ? "Pas encore de position de référence à comparer." : "Écart avec la référence : à plat " + plan + " cm, hauteur " + haut + " cm."); },
      adSansMoyenne: "Pas encore de moyenne PPP pour cette base.",
      adEnregistree: "Adoption enregistrée : diffusion en attente de vérification.", adDeja: "Cette moyenne est déjà la référence en vigueur : rien de changé.",
      troT: "Délais troposphériques (SINEX-TRO)", troOff: "Export éteint (réglage de l’administrateur : Réseau › Météo et ionosphère).", troRien: "Aucune solution PPP ces 7 derniers jours.",
      troJour: "Jour (UTC)", troEpoques: "Époques", telecharger: "Télécharger", troSite: function (s) { return "Site " + s + " : retard zénithal total, un fichier par jour UTC."; },
      epnT: "Comparaison avec une station EPN", epnX: "Le retard troposphérique que le hub calcule pour cette base, comparé à celui que publie une station voisine du réseau européen EPN. Le hub montre les écarts tels quels : il ne donne aucun verdict.",
      epnOff: "Comparaison éteinte. Un administrateur l’allume dans Réseau › Météo et ionosphère, partie Troposphère.", epnSansAdresse: "Donnez l’adresse du fichier pour allumer.", epnOuvrir: "Ouvrir Météo et ionosphère",
      epnSeulAdmin: "Seul un administrateur peut changer ces réglages.", epnStation: "Station de référence", epnAucune: "aucune", epnChoisirD: "Choisissez une station de référence pour pouvoir contrôler.",
      epnCode: "Code de la station EPN", epnCodeAide: "4 ou 9 lettres capitales ou chiffres, par exemple ZIMM00CHE. Vide : aucune station.", epnCodeForme: "Code de station : 4 ou 9 lettres capitales ou chiffres.",
      epnChoisir: "Choisir cette station", epnChoisie: function (s) { return s ? "Station de référence : " + s + "." : "Plus de station de référence pour cette base."; },
      epnJour: "Jour à contrôler (UTC)", epnJourAide: "Le hub télécharge le fichier de la station pour ce jour, une fois par clic, et le compare aux retards de la base.", epnJourForme: "Choisissez un jour.",
      epnControler: "Contrôler", epnEnCours: "Contrôle en cours…", epnFait: function (n) { return "Contrôle fait : " + n + " époque" + (n > 1 ? "s" : "") + " comparée" + (n > 1 ? "s" : "") + "."; },
      epnDernier: "Dernier résultat", epnJamais: "Aucun contrôle fait pour cette base.", epnJourCompare: "Jour comparé (UTC)", epnLe: "Fichier téléchargé le", epnDistance: "Distance entre la base et la station",
      epnDh: "Écart d’altitude (base − station)", epnEpoques: "Époques comparées", epnSansBase: "Époques de la station sans mesure de la base",
      epnBrut: "Écart brut (base − station)", epnReduit: "Écart ramené à la même altitude", epnCols: ["", "Moyenne (mm)", "Écart-type (mm)", "Minimum (mm)", "Maximum (mm)", "Quadratique (mm)"],
      epnNote: "Écarts bruts, sans seuil : le hub ne juge pas la base. Un seuil se fixe par un protocole de mesure écrit avant la mesure.",
      rnxT: "Données RINEX", rnxX: "Observations et navigation de la base, pour recalculer après coup un levé ou un vol de drone, et pour vérifier une base après un incident.",
      recNom: "Enregistrer les mesures de cette base", recAide: "Garde les mesures brutes de la base sur le disque du hub, pour le RINEX et le calcul après coup des rovers.",
      recSusp: { disk_reserve: "Enregistrement suspendu, disque presque plein. Les mesures gardées restent ; il reprend seul dès que la place revient.", disk_missing: "Enregistrement arrêté : le disque des enregistrements du hub manque.", write_error: "Mesures non écrites : le disque du hub refuse l’écriture. Le hub réessaie seul." },
      levPlein: "Levé suspendu, disque presque plein. Les mesures déjà prises sont gardées ; il reprend seul dès que la place revient.",
      recSansEffet: "Sans effet tant que l’enregistrement est arrêté sur ce hub.", recSeulAdmin: "Seul un administrateur peut le changer.",
      recArretHub: "L’enregistrement des mesures est arrêté sur ce hub.", recOuvrir: "Ouvrir le réglage", recDemander: "Demandez à l’administrateur du hub de l’allumer.",
      recArretBase: function (n) { return "L’enregistrement des mesures est arrêté pour cette base : rien n’est remis, ni ici ni aux rovers. " + (n ? "Seul le levé absolu en cours garde ses propres mesures." : "Plus rien n’est enregistré."); },
      recLeveCours: "Le levé absolu en cours garde ses propres mesures jusqu’à sa fin.", recLeves: function (o) { return " Fichiers de levés absolus : " + o + ", gardés jusqu’à ce qu’un administrateur les efface."; },
      levMesures: function (arret) { return "Ce levé garde ses propres mesures, environ 150 Mo pour 24 h" + (arret ? ", même si l’enregistrement est arrêté." : "."); },
      recGardees: function (a, b, o) { return "Mesures gardées : du " + a + " au " + b + ", " + o + "."; }, recParJour: function (o) { return " Environ " + o + " par jour."; },
      recRien: "Aucune mesure gardée pour cette base pour l’instant.", recReste: " Elles restent téléchargeables jusqu’à leur effacement.",
      recDate: function (n) { return " Chaque jour s’efface tout seul au bout de " + n + (n > 1 ? " jours." : " jour."); }, recSansDate: " Aucune durée n’est réglée : elles restent jusqu’à ce qu’un administrateur les efface.",
      recPlaceJour: "Place par jour", recJour: "Jour (UTC)", recPlace: "Place", recEffacer: "Effacer les mesures gardées",
      recEffacerQ: function (mp) { return "Effacer les mesures gardées de " + mp + " ?"; }, recMfa: "Activez la double authentification dans Compte avant d’effacer des mesures.", recEffacerX: function (o) { return o + " au plus sont effacés tout de suite et définitivement : mesures de la base, fichiers de ses levés absolus finis, RINEX et calculs déjà préparés pour les rovers. Les résultats des levés restent, mais ne seront plus recalculés. L’enregistrement, s’il est en marche, continue."; },
      recEffacerCours: " Le levé en cours est gardé.",
      recEfface: function (o, n) { return "Mesures effacées : " + o + "." + (n ? " Le levé en cours est gardé." : ""); },
      recArreterQ: function (mp) { return "Arrêter l’enregistrement de " + mp + " ?"; }, recArreterX: "En 30 secondes environ, plus rien n’est écrit pour cette base. Ses mesures ne sont plus remises, ni ici ni aux rovers.",
      recArreterDate: " Celles déjà gardées ne sont pas effacées maintenant : elles partent à leur date, ou par le bouton « Effacer les mesures gardées ».", recArreter: "Arrêter l’enregistrement",
      recFait: function (mp, on) { return "Enregistrement des mesures de " + mp + (on ? " : en marche." : " : arrêté."); }, recLocales: "Le hub n’enregistre que les bases reliées directement à lui.",
      rnxDebut: "Début (UTC)", rnxHeures: "Durée (heures)", rnxPreparer: "Préparer",
      rnxRecu: function (e, a, p) { return e + " époques sur " + a + " attendues (" + p + " %)."; }, rnxObs: "Observations", rnxNav: "Navigation",
      voirAussi: "Voir aussi", voirSignal: "Ciel et signal des bases", voirPpp: "PPP des bases", illisible: "Donnée non lue : le hub n’a pas répondu.",
      casterMuet: "Le caster ne répond pas : le hub ne sait pas si cette base diffuse en ce moment (état « inconnu », pas « muette »).",
      // Mouvement de la base (route propre au hub C /api/v1/bases-motion ; partie ajoutée)
      mvT: "Mouvement de la base", mvDroite: "mesuré chaque jour", mvK: "Mouvement mesuré", mvComp: "Comparée à", mvVit: "Vitesse mesurée", mvEcart: "Écart à la référence",
      mvPlaqueK: "Plaque", mvHist: "Historique", mvEcartes: "Jours écartés (valeurs aberrantes)", mvInj: "Le mouvement de cette base n’a pas pu être lu.",
      mvAide: function (s) { return "Vitesse tirée des positions PPP de chaque jour. Une base « bouge autrement » si son écart dépasse 3 fois l’incertitude et " + s.deviation_floor_mm_yr + " mm/an ; il faut " + s.min_span_days + " jours d’historique et " + s.min_days + " jours mesurés (conservation des séries réglée dans Système › Données)."; },
      nonMesure: "non mesuré", aVoisines: function (n) { return n + " voisines à moins de 150 km"; }, aPlaque: function (p) { return "la plaque " + p + " (ITRF2014-PMM)"; },
      commePlaque: function (v) { return v + " cm/an, comme la plaque"; }, commeVois: function (v, n) { return v + " cm/an, comme ses " + n + " voisines"; },
      horsPlaque: function (v) { return v + " cm/an hors plaque"; }, horsVois: function (v) { return v + " cm/an hors voisines"; },
      plaqueComme: function (p) { return "comme la plaque " + p; }, plaqueHors: function (p, v) { return v + " cm/an hors plaque " + p; }, plaqueInc: "plaque non déterminée", plaqueImp: "trop imprécis pour la plaque",
      hist: function (n, a, b, j) { return n + " jours, du " + a + " au " + b + " (" + j + " j)"; },
      raisons: { aucune_position: "aucune position PPP", historique_court: function (m) { return "historique de " + m.j + " j sur " + m.min + " j"; },
        trop_peu_de_jours: function (m) { return m.n + " jours mesurés sur " + m.nmin; }, dates_egales: "une seule date", mobile: "base mobile",
        sans_reference: "ni voisines ni plaque connue", imprecis: "mesure trop imprécise" }
    },
    en: {
      bases: "Bases", fil: "Breadcrumb", parties: "Parts of the record", chargement: "Loading…",
      onglets: ["Quality", "Settings and access", "History", "Updates", "Receivers"],
      inconnueT: "Unknown base", inconnueX: function (mp) { return "No base “" + mp + "” on this hub. It may have been archived or renamed."; },
      aucuneT: "No base chosen", aucuneX: "Choose a base in the list or on the map.", retour: "Back to the list",
      phrase: function (mp, n, proprio, depuis) {
        return "Base " + mp + (n === null ? "" : ", " + n + " receiver" + (n > 1 ? "s" : "")) + (proprio === null ? ", no owner" : proprio ? ", owner " + proprio : "") +
          "." + (depuis ? " Created on " + depuis + "." : "");
      },
      diffuseDepuis: function (d) { return "Broadcasting for " + d; }, diffuse: "Broadcasting", muetteDepuis: function (d) { return "Silent for " + d; }, muette: "Silent",
      aValider: "To approve", quarantaine: "In quarantine", degradee: "Degraded", archivee: "Archived", etatInconnu: "Unknown status",
      ecrire: "Write to the owner", prevenir: "Notify the owner", pause: "Pause", reprendre: "Put back in service", revalider: "Send back for approval",
      dispo: "Availability", dispoSous: function (j, n) { return "Minutes with traffic · " + j + " days · " + n + (n > 1 ? " incomplete days" : " incomplete day"); },
      signal: "Average signal", satSuivis: function (n) { return n + " satellites tracked"; }, rovers: "Rovers served", maintenant: "right now",
      pic: function (n, j) { return "peak: " + n + " " + j; }, qualiteFlux: "Stream quality", scoreSous: "average score, 30 days",
      latence: "Correction latency", latenceSous: "average, hub side", sansDonnee: "no data",
      resumeCourbes: "Availability over 30 days and signal over 24 hours", detailMv: "Calculation details", sansReleve: "no data",
      dispoT: "Availability, last 30 days", unBaton: "one bar per day",
      dispoAria: function (n, pire) { return "Availability per day over " + n + " days" + (pire ? ", lowest at " + pire + " %" : ""); },
      pireJour: function (j, d) { return "On " + j + ": " + d + " without broadcast."; }, toutJour: "No incomplete day.",
      dispoVideT: "No traffic recorded", dispoVideX: "The hub recorded no byte received from this base over 30 days.",
      signalT: "Mean signal per receiver", signalDroite: "dB-Hz, 24 hours", recepteur: "Receiver",
      signalAria: function (n) { return "Mean signal of " + (n > 1 ? "the " + (["two", "three", "four"][n - 2] || n) + " receivers" : "the receiver") + " over 24 hours"; }, hier: "yesterday",
      signalVideT: "No sky record over 24 hours", signalVideX: "The hub received no satellite observation from this base since yesterday: monitoring may be off or the base silent.",
      recepteurs: "Receivers", places: function (n) { return n + " of 4 slots"; },
      liaisonT: "Station access to the hub", liaisonX: "The tokens that link this base’s RTKC Station to the hub (view, create, replace, revoke) and the hub certificate (hub-ca.pem).",
      liaisonLien: function (mp) { return "Manage the access of " + mp; },
      tetesRcv: ["No.", "Name", "Model", "Mount", "Status", "Satellites", "Signal", "Firmware"], sat: "sat.",
      rcvVideT: "No receiver declared", rcvVideX: "The station of this base has not described its receiver yet.",
      maj: "Updates", proposees: function (n) { return n + " offered"; }, aJour: "up to date", installee: "Installed: ",
      versionInconnue: "Station version unknown", versionInconnueX: "The station has not reported its version to the hub yet.",
      stationAJour: "The station runs the latest version published on this hub.", microRcv: function (n) { return "Firmware of receiver " + n; }, rcvs: function (l) { return l.length > 1 ? "Receivers " + l.slice(0, -1).join(", ") + " and " + l[l.length - 1] : "Receiver " + l[0]; },
      disponible: function (v) { return v + " planned"; }, rcvAJour: "Receivers", rienPrevu: "no update planned",
      majNote: "Versions and update plans are managed in System › Updates.", planifier: "Plan an update", notes: "See release notes",
      notesT: function (v) { return "Release notes · " + v; }, sansNotes: "No notes for this version.", fermer: "Close",
      majNoteOffre: "The hub offers, the owner decides: an offered version is only installed on the station with their consent.",
      proposer: "Offer to the owner", retirer: "Withdraw the offer", accepter: "Accept the update", refuser: "Refuse",
      enAttente: "Offered to the owner", attenteX: function (v, q, qui) { return v + ", " + q + (qui ? " by " + qui : "") + " · pending"; },
      proposeeVous: function (qui, q) { return "Offered " + (qui ? "by " + qui + " " : "") + "on " + q; }, motEquipe: "Note from the team: ",
      derniere: "Last offer", issue: { accepted: "accepted", refused: "refused", cancelled: "withdrawn" },
      derniereX: function (v, etat, q) { return v + " " + etat + " on " + q; },
      proposerT: function (v, mp) { return "Offer RTKC Station " + v + " to the owner of " + mp + "?"; },
      proposerX: function (mp) { return "The owner of " + mp + " sees it on their home page and on this page, then accepts or refuses it. Nothing is sent to the Station before they agree; if they accept, the update is planned for this base only, within two hours."; },
      noteOffre: "Note for the owner (optional)", noteReponse: "Note for the team (optional)", noteAide: "500 characters at most, recorded in the base history.",
      noteFausse: "The note exceeds 500 characters or contains control characters.",
      proposee: function (mp) { return "Update offered to the owner of " + mp + "."; },
      retirerT: function (v) { return "Withdraw the offer of " + v + "?"; }, retirerX: "The owner will no longer see it. The withdrawal is recorded in the base history.", retiree: "Offer withdrawn.",
      accepterT: function (v, mp) { return "Install RTKC Station " + v + " on " + mp + "?"; },
      accepterX: function (mp) { return "The update is planned right away for the Station of " + mp + ": it installs within two hours, when the Station checks in with the hub. Your answer is recorded in the base history."; },
      acceptee: function (mp) { return "Update accepted: it is planned for " + mp + "."; },
      refuserT: function (v) { return "Refuse RTKC Station " + v + "?"; }, refuserX: "Nothing is installed. The network team sees your refusal in the base history.", refusee: "Update refused.",
      ordres: "Receiver updates", tetesOrdres: ["Mount", "Firmware", "Status", "Planned between", "Reason"],
      ordresVideT: "No update order", ordresVideX: "No firmware update was requested for this base.",
      ordreEtats: { planned: "planned", served: "sent", downloading: "downloading", running: "running", installed: "installed", failed: "failed", refused: "refused", cancelled: "cancelled" },
      historique: "History", derniers: "latest events", tous: function (n) { return n + " events"; },
      histVideT: "No event", histVideX: "Nothing is recorded for this base yet.",
      journalCoupe: "The base journal is off: the author of validations and status changes is not recorded (System › Data › Base log).",
      sources: { station: "station", alert: "hub", moderation: "moderation", journal: "hub", notice: "hub", survey: "survey" },
      position: "Reference position", validee: "validated", aDefinir: "to be set", valideeLe: "Validated on", par: ", by ",
      ecart: "Deviation since", precision: "Precision", coordonnees: "Coordinates", situation: "Antenna situation", nonSaisie: "not entered",
      arp: function (h) { return h + " m above the marker"; }, hauteurs: function (e, o, m) { return "Ellipsoidal height " + e + " m" + (o ? ", altitude " + o + " m (" + m + ")" : "") + "."; },
      saisirSit: "Enter the antenna situation",
      sit: { roof: "Roof", ground_mast: "Ground mast", pylon: "Pylon", coast: "Coast or harbour", mountain: "Mountain", offshore: "At sea, platform", mobile: "Mobile, ship" },
      sitT: function (mp) { return "Antenna situation · " + mp; },
      sitIntro: "What cannot be measured from here: where the antenna stands. The ARP height is used in position computations.",
      poseeSur: "Stands on", nonRenseigne: "Not entered", hauteur: "ARP height above the marker (m)", hauteurAide: "Between 0 and 100 m; empty if the ARP is the wanted point.", hauteurEquipe: "Only the hub team can change it.",
      sitNote: "The reference position does not change.", annuler: "Cancel", enregistrer: "Save",
      hauteurFausse: "Invalid height: between 0 and 100 m.",
      sitOkT: "Setting saved", sitOkX: function (s, qui, j, h) { return s + ". Entered" + (qui ? " by " + qui : "") + " on " + j + " at " + h + "."; },
      sitEchecT: "Setting not saved",
      ecrireT: function (mp) { return "Write to the owner of " + mp; }, ecrireIntro: "The message shows on the base station, at its next link with the hub.",
      message: "Message", messageAide: "From 1 to 500 characters.", gravite: "Importance", graves: [["info", "Information"], ["warning", "Warning"], ["critical", "Urgent"]],
      envoyer: "Send", messageFaux: "The message must be 1 to 500 characters long.", envoye: "Message sent to the station.",
      pauseT: function (mp) { return "Pause " + mp + "?"; }, pauseX: "The base goes into quarantine: it leaves the sourcetable and its connected source is cut. Nothing is deleted.",
      reprendreT: function (mp) { return "Put " + mp + " back in service?"; }, reprendreX: function (e) { return "The base gets back its status from before the pause (“" + e + "”) and comes back in the sourcetable."; },
      revaliderT: function (mp) { return "Send " + mp + " back for approval?"; }, revaliderX: "This base has never been approved: it goes back to “To approve” (it comes back in the sourcetable). It only becomes active once approved by the team.",
      confirmer: "Confirm", etatFait: function (mp, e) { return mp + ": status “" + e + "”."; },
      etats: { validation: "To approve", active: "Active", degraded: "Degraded", quarantine: "Quarantine", archived: "Archived" },
      reglages: "Base settings", reglagesDroite: "hub team",
      flags: [["qc_enabled", "Monitoring (QC, sky, stream)", "quality control and Bases signal page", "always on for a local base"],
        ["ppp_enabled", "PPP monitoring", "position computed with SSR corrections"], ["rtk_enabled", "RTK check", "baselines from the neighbours"],
        ["ginan_enabled", "Ginan", "regional SSR; real antenna and reference required"],
        ["vpn_required", "VPN required", "source cut if it arrives outside the tunnel"]],
      grpSert: "What it is used for", grpSuivi: "Checks and link", vbs: "Used by VBS", vbsX: "helps compute the virtual station", oui: "yes", non: "no",
      near: "Served by NEAR", nearX: {
        oui: "given to nearby rovers", retiree: "Removed from NEAR", deplacee: "Antenna moved: removed automatically", reservee: "Reserved for accounts: NEAR does not give it.",
        quarantaine: "In quarantine: cut for everyone.", archivee: "Archived: cut for everyone.", relayee: "Read from another caster: NEAR only gives local bases.",
        attente: "Not in NEAR yet: position to be checked"
      },
      nearAttente: {
        owner_position: "The owner gave this position, and the base has not sent anything yet (message 1005 or 1006) that confirms it within 500 m. It will enter NEAR by itself once it does; an operator can let it in right away.",
        automatic_service: "It was put into service automatically, as soon as it sent a position: it can be requested by name. It will enter NEAR by itself after one hour of stable position, within 500 m of its reference; an operator can let it in right away."
      },
      nearSansSuivi: "PPP tracking and RTK check off: without one of them, it waits for an operator.",
      nearLoin: function (km) { return "It is published " + km + " km from its reference: as things stand, it waits for an operator."; },
      nearControlee: "Position checked: let it into NEAR",
      nearLe: function (j) { return " on " + j; }, nearMotif: "reason: ", nearAcces: "See access",
      nearEtat: {
        moved: "The hub still considers it moved. It comes back by itself after one hour of stable position; put back by hand, it leaves again within about a minute.",
        stable: "Position stable again: it comes back by itself after one hour.",
        unknown: "Position not checked for now: it will not come back by itself. Check its position before putting it back."
      },
      nearAussi: "Also removed from NEAR", nearSansValider: "Its position is not monitored while it is to approve: if the antenna moves, the hub will not see it.",
      nearRessort: "The hub still considers it moved: it would leave again within about a minute.",
      nearLevee: function (mp) { return "Removal of " + mp + " lifted, but NEAR still does not give it: antenna considered moved, or base reserved."; },
      nearAnnuleRetrait: function (mp) { return mp + " out of NEAR again, this time removed by the team: it will not come back by itself."; },
      nearBouge: "The hub also considers its antenna moved.", nearBougeAttente: "Check it. With the switch, an operator first ends the wait, then this removal.", nearAValider: "Base to approve: NEAR already gives it.",
      nearSansControle: "Position not checked: if the antenna moves, the hub will not see it (PPP tracking and RTK check off).",
      nearPourquoi: "Why? (optional)", nearRetirer: "Remove from NEAR", nearServir: "Serve by NEAR",
      nearNom: function (mp) { return mp + " keeps broadcasting: it can still be requested by name."; }, nearRetour: "Nearby rovers may move to this base.",
      nearFaitNon: function (mp) { return mp + " removed from NEAR."; }, nearFaitOui: function (mp) { return mp + " served by NEAR."; }, nearReste: "It would stay out for now: antenna considered moved, or base reserved.",
      pasApplique: "Not applied yet: the caster has not taken its table. The hub retries every minute.",
      active: "on", desactive: "off", nomAffiche: "Display name", nomAfficheAide: function (mp) { return "Page title, lists and map. Also visible in the sourcetable. Empty: " + mp + "."; },
      nomModifier: "Edit name", nomX: function (mp) { return "Rovers still connect with “" + mp + "”: nothing is cut."; }, nomLong: "100 characters at most.", antenne: "Real antenna (ANTEX)", antenneAide: function (a) { return "Antenna declared by the station: " + a + ". The real antenna is used for computations only."; },
      repere: "Frame", repereDate: "Changing the frame erases the date and the velocity of the position.", reperes: [["", "The network one"], ["ETRF2000", "ETRF2000 / RGF93 v2b"], ["ITRF2020", "ITRF2020"]],
      etat: "Status", changerEtat: "Change the status", identifiants: "Regenerate the credentials", archiver: "Archive",
      etatConfirmeX: function (mp, e) { return "Put " + mp + " in “" + e + "”? The base leaves the sourcetable and its connected source is cut."; },
      credT: function (mp) { return "Regenerate the source password of " + mp + "?"; }, credX: "The old one stops working: the station will have to be reconfigured.",
      regenerer: "Regenerate", casterPasAJour: "The caster is not up to date yet: the hub tries again within the minute. Until then, the old password may still work.", secret: "New source credentials", secretIntro: "Write them down now: the password will never be shown again.",
      mp: "Mountpoint", user: "User", mdp: "Password",
      delier: "Unlink", delierT: function (nom) { return "Unlink Station “" + nom + "”?"; },
      delierX: function (noms) { return "The hub will revoke this Station’s access and stop publishing " + noms + ". Each base will keep its name and history. The Station can request pairing again."; },
      deliee: "Station unlinked. Access revoked and publication stopped.",
      publicationAttente: "Station unlinked and access revoked. Check that publication has stopped.",
      liaisonChangee: "The link has changed. Check the Station before trying again.",
      delierIncertain: "The hub did not confirm the result. Check the list of linked Stations.",
      stationLiee: "Linked Station", sansNom: "Unnamed Station", liaisonIllisible: "Could not check the Station link.",
      ancienneLiaison: "Station linked using the previous method",
      publicationSeule: "No paired Station. This base publishes with a password.",
      couperPublication: "Stop publishing", publicationCoupee: "Publishing stopped. The name and history were kept.",
      couperT: function (mp) { return "Stop publishing " + mp + "?"; },
      couperX: "The password will be removed and the source disconnected. The base will keep its name and history.",
      delierAide: "Unlink revokes the Station’s access and stops publication of all its bases. Archive removes just this base from the list of streams and disconnects its source.",
      archT: function (mp) { return "Archive " + mp + "?"; }, archX: "The base leaves the sourcetable and its source is cut. The history is kept.", archivee2: function (mp) { return mp + " archived."; },
      enregistre: "Saved.", ecef: "ECEF reference position", ecefDroite: "metres", ecefAide: "Or “Adopt” a position computed by an absolute survey (Other data, below).", ecefPoint: function (p, deduit) { return "Point of this position: " + p + (deduit ? ", deduced from the announced antenna" : "") + "."; },
      ecefFaux: "Invalid ECEF position: enter X, Y and Z in metres, at a distance from the Earth's centre between 6,300 and 6,400 km.",
      ecefDate: "Date of the position (year, optional)", ecefDateAide: "Example: 2019.5 for the middle of 2019. Changing the position or the frame erases the recorded date and velocity.",
      ecefVit: "Velocity X Y Z (m per year, optional)", ecefVitAide: "Example: −0.012 0.017 0.011. With the date, the hub allows for ground motion before considering the base moved.",
      ecefVitFausse: "Date: a year, such as 2019.5. Velocity: three numbers in metres per year, separated by spaces, always with the date.",
      ecefHors: "Position outside Europe: ITRF2020 suits it better than ETRF2000.", ecefHorsOui: "My coordinates are in ITRF2020",
      meT: "Weather for this base", meJ: "I agree that the hub requests weather for this base’s area", meOui: "Consent given", meNon: "The owner has not given consent.",
      meSans: "This base has no owner: nobody can give consent.", meDistante: "Base read from another caster: not concerned.", mePos: "The base has no recorded position.",
      meLocale: "The weather of this base comes from the server included in the hub: no position is sent, no consent is asked.",
      meGarde: "Consent had been given: it is kept, and will only matter if the hub moves to an outside service.",
      meOff: "The hub does not contact Open-Meteo. Nothing is sent to it for this base.", meAutre: "The weather source chosen on this hub is not Open-Meteo: consent is not offered here.", mePart: "Point sent to Open-Meteo", mePartirait: "Point that would be sent", meRetirer: "Withdraw consent",
      meRetirerQ: function (mp) { return "Withdraw the consent of " + mp + "?"; }, meRetirerX: "The hub will no longer request the weather of this base. Only its owner can give consent again.", meRetire: "Consent withdrawn.",
      meReserve: "The values received are for the hub team only: you see your consent, not the values.",
      proprio: "Owner and access", proprioDroite: "", proprietaire: "Owner", aucun: "None", origine: "Origin", origines: { local: "Local (the station connects to the hub)", remote: "Remote (the hub reads another caster)" },
      hote: "Remote caster", vpn: "VPN address", aucune: "none", lectureSeule: "Your account sees these settings without being able to change them.",
      autres: "Other data", autresDroite: "survey, PPP adoption, troposphere, RINEX",
      levT: "Absolute survey", levX: "Static PPP with precise IGS products, computed by the hub: the coordinate stays in this hub.",
      levEtat: { recording: "recording", waiting_products: "waiting for IGS products", computing: "computing", done: "computed", failed: "failed", cancelled: "cancelled" },
      levConseille: function (h) { return h + " h (recommended)"; }, levPourEssai: function (h) { return h + " h (test, not adoptable)"; },
      levDureeX: "24 h is recommended: it is the length Centipède asks for. A 1 h or 6 h survey is a test: it cannot be adopted as the position of the base.",
      levEssai: "Test: less than 12 h of measurements. This survey cannot be adopted.", levLanceEssai: "This is a test: it cannot be adopted.",
      levCourt: "Less than 24 h of measurements: this is not the length Centipède asks for.",
      levAucun: "No survey.", levDuree: "Survey length", levLancer: "Start an absolute survey", levAnnuler: "Cancel the survey", levLance: function (h) { return "Absolute survey started (" + h + " h of recording)."; },
      levAnnule: "Survey cancelled.", levAnnulerQ: function (id) { return "Cancel survey no. " + id + "?"; }, levN: function (id) { return "Survey no. " + id; },
      levPoint: { l1_pc: "L1 phase centre", arp: "ARP (antenna reference point)", marker: "ground marker" }, levAdopter: "Adopt", levAdopterConfirmer: "Adopt after confirmation", levRefuse: "Adoption refused",
      levRefuseX: function (r, conseil) { return "This survey cannot become the position of the base: " + r + "." + (conseil ? " " + conseil + "." : ""); },
      levDates: function (a, b) { return "Measurements from " + a + " to " + b; }, levAutre: "An older survey can be adopted:",
      levAvantX: function (r) { return "Before starting: " + r + ". A survey started now cannot be adopted."; }, levAvantDouteux: function (r) { return "Before starting: " + r + "."; },
      levVersAntenne: "Set the antenna", levLancerQ: function (r) { return "This survey cannot be adopted: " + r + ".\nStart it anyway?"; },
      levConfirmeX: function (r) { return "Survey to confirm: " + r + "."; },
      levConfirmeQ: function (r) { return "This survey is doubtful: " + r + ".\nIf its position is wrong, every correction from the base will be wrong too. Adopt it anyway?"; },
      levAdopterQ: function (p, sol) { return "Adopt the " + p + " as the reference position of the base? It will be used for checks. " + (sol ? "A relay that broadcasts the reference will send the ARP in 1005, computed with the base's antenna height; without that height, it waits." : "A relay that broadcasts the reference will send it in 1005."); },
      levAdopte: "Reference position adopted.", levHisto: function (n) { return n + " survey" + (n > 1 ? "s" : "") + " in all"; },
      adT: "Adoption of the PPP mean", adX: "The mean of the base's fixed PPP solutions becomes its reference position. The state says whether the new position was read back on the relay streams, not only saved.",
      adEtat: { diffusion_en_attente: "saved, broadcast pending (not yet read back on the stream)", diffusee_verifiee: "broadcast and verified on the relay streams", aucun_relais: "saved; no relay broadcasts this reference, nothing to read back", remplacee: "since replaced by another position" },
      adAucune: "No PPP adoption.", adDerniere: "Last adoption", adN: function (id) { return "Adoption no. " + id; }, adSolutions: function (n, m) { return n + " averaged solutions (minimum " + m + ")"; },
      adControle: "Last check", adVerifiee: "Verified on", adCause: "Cause", adSourcetable: "Sourcetable not updated", adPar: "By", adMin: function (m) { return "Minimum required by the hub: " + m + " solutions."; },
      adAdopter: "Adopt the PPP mean", adAdopterQ: function (mp) { return "Adopt the PPP mean as the reference position of " + mp + "? Relays that broadcast the reference will take the new position."; },
      adEcart: function (n, plan, haut) { return "Mean of " + n + " solutions. " + (plan === null ? "No reference position to compare with yet." : "Offset from the reference: horizontal " + plan + " cm, height " + haut + " cm."); },
      adSansMoyenne: "No PPP mean for this base yet.",
      adEnregistree: "Adoption saved: broadcast awaiting verification.", adDeja: "This mean is already the reference in force: nothing changed.",
      troT: "Tropospheric delays (SINEX-TRO)", troOff: "Export off (administrator setting: Network › Weather and ionosphere).", troRien: "No PPP solution in the last 7 days.",
      troJour: "Day (UTC)", troEpoques: "Epochs", telecharger: "Download", troSite: function (s) { return "Site " + s + ": zenith total delay, one file per UTC day."; },
      epnT: "Comparison with an EPN station", epnX: "The tropospheric delay the hub computes for this base, compared with the one published by a nearby station of the European EPN network. The hub shows the gaps as they are: it gives no verdict.",
      epnOff: "Comparison off. An administrator turns it on in Network › Weather and ionosphere, Troposphere part.", epnSansAdresse: "Give the file address to turn it on.", epnOuvrir: "Open Weather and ionosphere",
      epnSeulAdmin: "Only an administrator can change these settings.", epnStation: "Reference station", epnAucune: "none", epnChoisirD: "Pick a reference station to be able to check.",
      epnCode: "EPN station code", epnCodeAide: "4 or 9 capital letters or digits, for example ZIMM00CHE. Empty: no station.", epnCodeForme: "Station code: 4 or 9 capital letters or digits.",
      epnChoisir: "Pick this station", epnChoisie: function (s) { return s ? "Reference station: " + s + "." : "No reference station for this base any more."; },
      epnJour: "Day to check (UTC)", epnJourAide: "The hub downloads the station file for that day, once per click, and compares it with the delays of the base.", epnJourForme: "Pick a day.",
      epnControler: "Check", epnEnCours: "Check in progress…", epnFait: function (n) { return "Check done: " + n + " epoch" + (n > 1 ? "s" : "") + " compared."; },
      epnDernier: "Latest result", epnJamais: "No check done for this base.", epnJourCompare: "Day compared (UTC)", epnLe: "File downloaded on", epnDistance: "Distance between the base and the station",
      epnDh: "Height difference (base − station)", epnEpoques: "Epochs compared", epnSansBase: "Station epochs without a measurement from the base",
      epnBrut: "Raw gap (base − station)", epnReduit: "Gap brought to the same height", epnCols: ["", "Mean (mm)", "Std deviation (mm)", "Minimum (mm)", "Maximum (mm)", "RMS (mm)"],
      epnNote: "Raw gaps, without a threshold: the hub does not judge the base. A threshold is set by a measurement protocol written before measuring.",
      rnxT: "RINEX data", rnxX: "Observations and navigation of the base, to reprocess a survey or a drone flight afterwards, and to check a base after an incident.",
      recNom: "Record this base’s measurements", recAide: "Keeps the base’s raw measurements on the hub’s disk, for RINEX and for post-processing by rovers.",
      recSusp: { disk_reserve: "Recording suspended, disk almost full. The kept measurements stay; it resumes by itself as soon as space is available again.", disk_missing: "Recording stopped: the hub’s recordings disk is missing.", write_error: "Measurements not written: the hub’s disk refuses writes. The hub retries by itself." },
      levPlein: "Survey suspended, disk almost full. The measurements already taken are kept; it resumes by itself as soon as space is available again.",
      recSansEffet: "No effect while recording is stopped on this hub.", recSeulAdmin: "Only an administrator can change it.",
      recArretHub: "Measurement recording is stopped on this hub.", recOuvrir: "Open the setting", recDemander: "Ask the hub administrator to turn it on.",
      recArretBase: function (n) { return "Measurement recording is stopped for this base: nothing is handed out, here or to rovers. " + (n ? "Only the absolute survey in progress keeps its own measurements." : "Nothing more is recorded."); },
      recLeveCours: "The absolute survey in progress keeps its own measurements until it ends.", recLeves: function (o) { return " Absolute survey files: " + o + ", kept until an administrator erases them."; },
      levMesures: function (arret) { return "This survey keeps its own measurements, about 150 MB for 24 h" + (arret ? ", even though recording is stopped." : "."); },
      recGardees: function (a, b, o) { return "Measurements kept: from " + a + " to " + b + ", " + o + "."; }, recParJour: function (o) { return " About " + o + " per day."; },
      recRien: "No measurements kept for this base yet.", recReste: " They can be downloaded until they are erased.",
      recDate: function (n) { return " Each day is erased by itself after " + n + (n === 1 ? " day." : " days."); }, recSansDate: " No period is set: they stay until an administrator erases them.",
      recPlaceJour: "Space per day", recJour: "Day (UTC)", recPlace: "Space", recEffacer: "Erase the kept measurements",
      recEffacerQ: function (mp) { return "Erase the measurements kept for " + mp + "?"; }, recMfa: "Enable two-factor authentication in Account before erasing measurements.", recEffacerX: function (o) { return "Up to " + o + " are erased now, for good: the base’s measurements, the files of its finished absolute surveys, and the RINEX and results already prepared for rovers. Survey results stay, but will not be computed again. Recording, if on, continues."; },
      recEffacerCours: " The survey in progress is kept.",
      recEfface: function (o, n) { return "Measurements erased: " + o + "." + (n ? " The survey in progress is kept." : ""); },
      recArreterQ: function (mp) { return "Stop recording " + mp + "?"; }, recArreterX: "Within about 30 seconds, nothing more is written for this base. Its measurements are no longer handed out, here or to rovers.",
      recArreterDate: " Those already kept are not erased now: they go on their date, or with the “Erase the kept measurements” button.", recArreter: "Stop recording",
      recFait: function (mp, on) { return "Recording of " + mp + (on ? ": on." : ": stopped."); }, recLocales: "The hub only records bases connected directly to it.",
      rnxDebut: "Start (UTC)", rnxHeures: "Length (hours)", rnxPreparer: "Prepare",
      rnxRecu: function (e, a, p) { return e + " epochs out of " + a + " expected (" + p + " %)."; }, rnxObs: "Observations", rnxNav: "Navigation",
      voirAussi: "See also", voirSignal: "Sky and signal of the bases", voirPpp: "PPP of the bases", illisible: "Not read: the hub did not answer.",
      casterMuet: "The caster does not answer: the hub does not know whether this base is broadcasting right now (status “unknown”, not “silent”).",
      mvT: "Base movement", mvDroite: "measured every day", mvK: "Measured movement", mvComp: "Compared with", mvVit: "Measured velocity", mvEcart: "Deviation from the reference",
      mvPlaqueK: "Plate", mvHist: "History", mvEcartes: "Days set aside (outliers)", mvInj: "The movement of this base could not be read.",
      mvAide: function (s) { return "Velocity drawn from the daily PPP positions. A base “moves differently” when its deviation exceeds 3 times the uncertainty and " + s.deviation_floor_mm_yr + " mm/yr; it takes " + s.min_span_days + " days of history and " + s.min_days + " measured days (series retention set in System › Data)."; },
      nonMesure: "not measured", aVoisines: function (n) { return n + " neighbours within 150 km"; }, aPlaque: function (p) { return "the " + p + " plate (ITRF2014-PMM)"; },
      commePlaque: function (v) { return v + " cm/yr, with the plate"; }, commeVois: function (v, n) { return v + " cm/yr, with its " + n + " neighbours"; },
      horsPlaque: function (v) { return v + " cm/yr off-plate"; }, horsVois: function (v) { return v + " cm/yr off its neighbours"; },
      plaqueComme: function (p) { return "with the " + p + " plate"; }, plaqueHors: function (p, v) { return v + " cm/yr off the " + p + " plate"; }, plaqueInc: "plate not determined", plaqueImp: "too imprecise for the plate",
      hist: function (n, a, b, j) { return n + " days, " + a + " to " + b + " (" + j + " d)"; },
      raisons: { aucune_position: "no PPP position", historique_court: function (m) { return m.j + " d of history out of " + m.min + " d"; },
        trop_peu_de_jours: function (m) { return m.n + " days measured out of " + m.nmin; }, dates_egales: "a single date", mobile: "mobile base",
        sans_reference: "neither neighbours nor a known plate", imprecis: "measurement too imprecise" }
    }
  };
  var MOIS_LONGS = { fr: ["janvier", "février", "mars", "avril", "mai", "juin", "juillet", "août", "septembre", "octobre", "novembre", "décembre"],
    en: ["January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"] };

  // ---- état de la page
  var CTX = { main: null, outils: null, d: null };
  var st = { onglet: "qualite", voulu: {} };
  function lg() { return document.documentElement.lang === "en" ? "en" : "fr"; }
  function mpDemande() {
    var h = decodeURIComponent((location.hash || "").replace(/^#/, ""));
    if (!h) { h = new URLSearchParams(location.search).get("mp") || ""; }
    return h.split("/")[0];
  }
  function lire(api, chemin) {
    return api(chemin).catch(function (e) { if (e instanceof Vigie.Muet) { throw e; } return null; });
  }
  function num(v) { return v === null || v === undefined || v === "" ? null : isFinite(Number(v)) ? Number(v) : null; }
  function dateLongue(iso, l) {
    var d = new Date(iso);
    if (!iso || isNaN(d.getTime())) { return ""; }
    return l === "en" ? MOIS_LONGS.en[d.getMonth()] + " " + d.getDate() + ", " + d.getFullYear() : d.getDate() + " " + MOIS_LONGS.fr[d.getMonth()] + " " + d.getFullYear();
  }
  function jourCourt(d, l) {
    return l === "en" ? ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"][d.getMonth()] + " " + d.getDate()
      : d.getDate() + " " + ["janv.", "févr.", "mars", "avr.", "mai", "juin", "juil.", "août", "sept.", "oct.", "nov.", "déc."][d.getMonth()];
  }
  // Versions « 2.9.0 » : comparaison nombre par nombre.
  function plusRecente(a, b) {
    var x = String(a).split(/[.-]/), y = String(b).split(/[.-]/);
    for (var i = 0; i < Math.max(x.length, y.length); i++) {
      var p = Number(x[i] || 0), q = Number(y[i] || 0);
      if (isFinite(p) && isFinite(q) && p !== q) { return p > q; }
    }
    return false;
  }

  // ---- données
  // La fiche est dessinée dès que le compte et la base sont lus ;
  // le reste est lu par lots, tous partis en même temps, et chaque bloc se remplit à
  // l'arrivée de son lot (d.lu[lot]). Un bloc dont le lot n'est pas arrivé dit « Chargement… » : ni
  // zéro, ni « inconnu », ni alerte. Les lots qui ne servent qu'à certains onglets ne sont lus qu'à
  // l'ouverture de ces onglets (st.voulu), puis relus avec les autres tant que la page reste ouverte.
  //   toujours : rc (récepteurs), ev (évènements), live, ext (pays, situation), rx (version et ordres de
  //     la station), rel (versions publiées), users (noms), sessions, offres ;
  //   onglet Qualité : stats (30 jours), ciels (signal de 24 h de chaque récepteur), mv (mouvement),
  //     demandes (nouvelle moyenne), iono (agitation de l'ionosphère, équipe du hub) ;
  //   onglets Qualité, Mises à jour, Récepteurs : autres (ordres et état des autres récepteurs du groupe).
  // Une relecture (périodique, ou après un enregistrement) attend tous ses lots avant de remplacer la
  // fiche affichée : aucun bloc ne repasse par « Chargement… ».
  function vouloir() {
    if (st.onglet === "qualite") { st.voulu.qualite = true; }
    if (st.onglet === "qualite" || st.onglet === "maj" || st.onglet === "recepteurs") { st.voulu.groupe = true; }
  }
  function neuve(mp) {
    var d = { mp: mp, b: null, me: {}, rc: [], ev: { events: [] }, stats: null, live: {}, casterUp: null, ext: {}, geoid: false, rx: { orders: [] }, sansOrdres: [],
      rel: [], users: null, noms: {}, sessions: [], ciels: [], mvLu: false, mvSeuils: null, mv: null, offres: [], demandes: [], iono: null, calculees: null, lu: {} };
    // Suivi des lectures : hors des données comparées d'une relecture à l'autre (non énumérable).
    Object.defineProperty(d, "suivi", { value: { parti: {}, p: [], moi: false, live: null, rx: null, autres: null } });
    return d;
  }
  // Vrai tant qu'un des lots nommés n'est pas arrivé.
  function manque(d) {
    for (var i = 1; i < arguments.length; i++) { if (!d.lu[arguments[i]]) { return true; } }
    return false;
  }
  function attente(t) { return '<p data-attente role="status" style="margin:0;font-size:14px;line-height:1.5;color:var(--mut)">' + t.chargement + "</p>"; }
  function autresRcv(d) { return d.rc.filter(function (x) { return x.mountpoint !== d.mp; }); }
  // État en direct et ordres : assemblés de la base et des autres récepteurs du groupe, à chaque arrivée.
  function assembler(d) {
    var S = d.suivi, autres = autresRcv(d), tout = d.lu.autres && S.autres ? S.autres : [];
    var rx = S.rx || {}, ordres = Array.isArray(rx.orders) ? rx.orders.slice() : [], sansOrdres = S.rx ? [] : [d.mp];
    // Ordres de mise à jour : …/receiver ne rend que ceux de sa base ; ceux des autres récepteurs
    // du groupe sont lus à leur propre adresse (sans réponse : rien n'est affirmé pour eux).
    autres.forEach(function (x, i) {
      var y = tout[i];
      if (y && Array.isArray(y.orders)) { ordres = ordres.concat(y.orders); } else { sansOrdres.push(x.mountpoint); }
    });
    d.rx = Object.assign({}, rx, { orders: ordres }); d.sansOrdres = sansOrdres;
    var live = {}, lv2 = autres.length ? tout[autres.length] : null;
    ((S.live && S.live.items) || []).forEach(function (x) { live[x.mountpoint] = x; });
    ((lv2 && lv2.items) || []).forEach(function (x) { live[x.mountpoint] = x; });
    d.live = live; d.casterUp = S.live ? S.live.caster_up : null;
  }
  // Lance les lots voulus qui ne sont pas encore partis (sans effet pour les autres) : à l'ouverture, à
  // l'arrivée du compte et des récepteurs (lots qui en dépendent), au changement d'onglet.
  function trajetLocal(d) {
    return d.b && !d.b.demo && d.b.origin === "local" &&
      ["active", "degraded", "validation"].includes(d.b.state) &&
      (DROITS[d.me.role] >= 2 || d.me.role === "owner") && !!window.VigieContinuite;
  }
  function lancer(api, d) {
    var S = d.suivi, e = encodeURIComponent(d.mp), B = "/api/v1/bases/" + e, role = d.me.role;
    // quoi : une adresse, une liste d'adresses, ou null (rien à lire pour ce compte).
    function lot(k, quoi, poser) {
      if (S.parti[k]) { return; }
      S.parti[k] = true;
      var p = (Array.isArray(quoi) ? Promise.all(quoi.map(function (c) { return lire(api, c); })) : quoi ? lire(api, quoi) : Promise.resolve(null)).then(function (r) {
        poser(r); d.lu[k] = true; assembler(d); lancer(api, d); arrive(d);
      });
      // L'échec (hub muet) est traité par qui attend la fin des lots (finir) : pas de rejet sans suite ici.
      p.catch(function () { /* voir finir() */ });
      S.p.push(p);
    }
    vouloir();
    lot("rc", B + "/receivers", function (r) { d.rc = r && Array.isArray(r.receivers) ? r.receivers : []; });
    lot("ev", B + "/events?limit=100", function (r) { d.ev = r || { events: [] }; });
    if (!S.parti.live) { S.depart = Date.now(); }
    lot("live", "/api/v1/bases-live?mountpoints=" + e, function (r) { S.live = r; });
    lot("ext", "/api/v1/bases-extras?mountpoints=" + e, function (r) {
      var ext = null;
      ((r && r.items) || []).forEach(function (x) { if (x.mountpoint === d.mp) { ext = x; } });
      d.ext = ext || {}; d.geoid = r ? r.geoid_enabled : false;
    });
    lot("rx", B + "/receiver", function (r) { S.rx = r; });
    if (st.voulu.qualite) {
      if (d.b && !d.b.demo && S.moi) {
        lot("fenetres", "/api/v1/stats/availability?windows=true&mountpoint=" + e, function (r) {
          d.fenetres = r && r.mountpoint === d.mp ? r : null;
        });
      }
      lot("stats", "/api/v1/stats/bases/" + e + "?days=30", function (r) { d.stats = r; });
      lot("mv", "/api/v1/bases-motion?mountpoint=" + e, function (r) {
        d.mvLu = !!r; d.mvSeuils = r ? r.thresholds : null;
        d.mv = r && Array.isArray(r.items) ? r.items.filter(function (x) { return x.mountpoint === d.mp; })[0] || null : null;
      });
    }
    if (trajetLocal(d)) {
      lot("trajet", B + "/receivers?continuity=true", function (r) { S.trajet = r; });
      lot("causes", "/api/v1/ia-interne/causes?mountpoint=" + e, function (r) { S.causes = r; });
    }
    if (S.moi) {
      var staff = DROITS[role] >= 2, suit = staff || role === "owner";
      if (staff && st.onglet === "acces") {
        lot("liaison", "/api/v1/pairing/linked?mountpoint=" + e, function (r) {
          d.liaisons = r && Array.isArray(r.stations) ? r.stations : null;
        });
      }
      lot("rel", staff ? "/api/v1/updates/releases" : null, function (r) { d.rel = r && Array.isArray(r.releases) ? r.releases.filter(function (version) { return version.official === true; }) : []; });
      lot("users", role === "admin" ? "/api/v1/users" : null, function (r) {
        d.users = Array.isArray(r) ? r : null; d.noms = {};
        (d.users || []).forEach(function (u) { d.noms[u.id] = u.username; });
      });
      lot("sessions", role !== "owner" ? "/api/v1/sessions?active=true&kind=source&mountpoint=" + e : null, function (r) { d.sessions = Array.isArray(r) ? r : []; });
      lot("offres", suit ? B + "/update-offers" : null, function (r) { d.offres = r && Array.isArray(r.offers) ? r.offers : []; });
      if (st.voulu.qualite) { lot("iono", staff ? B + "/iono?hours=24&detail=false" : null, function (r) { d.iono = r; }); }
      if (st.voulu.qualite) { lot("demandes", suit ? B + "/survey-requests" : null, function (r) { d.demandes = r && Array.isArray(r.requests) ? r.requests : []; }); }
      if (st.voulu.qualite) { lot("calculees", suit ? B + "/computed-positions" : null, function (r) { d.calculees = r && Array.isArray(r.items) ? r.items : []; }); }
    }
    if (d.lu.rc) {
      var autres = autresRcv(d), adr = function (x) { return "/api/v1/bases/" + encodeURIComponent(x.mountpoint); };
      if (st.voulu.qualite) { lot("ciels", d.rc.map(function (x) { return adr(x) + "/sky?hours=24"; }), function (r) { d.ciels = r; }); }
      // État en direct des autres récepteurs du groupe : lu pour eux seuls (un grand réseau en compte des milliers).
      if (st.voulu.groupe) {
        lot("autres", autres.map(function (x) { return adr(x) + "/receiver"; })
          .concat(autres.length ? ["/api/v1/bases-live?mountpoints=" + autres.map(function (x) { return encodeURIComponent(x.mountpoint); }).join(",")] : []), function (r) { S.autres = r; });
      }
    }
  }
  // Fin de tous les lots partis, y compris ceux qu'une arrivée a lancés ; rejet si le hub est muet.
  function finir(d) {
    var n = d.suivi.p.length;
    return Promise.all(d.suivi.p).then(function () { return d.suivi.p.length === n ? d : finir(d); });
  }
  // Lots arrivés après le premier affichage : la fiche affichée est complétée (un seul rendu pour les
  // arrivées d'un même instant ; un dialogue ouvert n'est pas dérangé).
  var tard = 0;
  function arrive(d) {
    if (CTX.d !== d || !CTX.outils || tard) { return; }
    tard = setTimeout(function attendre() {
      if (VB.dialogueOuvert()) { tard = setTimeout(attendre, 300); return; }
      tard = 0;
      if (CTX.d === d) { rendre(); }
    }, 0);
  }
  // Hub muet pendant des lots tardifs : la relecture demandée prend le chemin ordinaire de la coquille
  // (bandeau « Le hub ne répond pas », « Réessayer », nouvel essai).
  var derniere = null;
  function suivre(d, outils) {
    finir(d).catch(function (x) {
      if (!(x instanceof Vigie.Muet)) { throw x; }
      if (derniere === d) { outils.rafraichir(); }
    });
  }
  function charger(api, outils) {
    var mp = mpDemande();
    if (!mp || !MP_RE.test(mp)) { return Promise.resolve({ mp: mp, aucune: !mp, inconnue: !!mp }); }
    var e = encodeURIComponent(mp), d = neuve(mp);
    // Fiche de cette base déjà affichée : c'est une relecture, elle attend tous ses lots.
    var relecture = !!(CTX.d && CTX.d.b && CTX.d.mp === mp);
    derniere = d;
    var moi = api("/api/v1/me").then(function (me) { d.me = me || {}; d.suivi.moi = true; lancer(api, d); return d.me; });
    var base = api("/api/v1/bases/" + e).catch(function (x) { if (x && x.statut === 404) { return null; } throw x; });
    // Lots qui ne dépendent pas du compte : partis en même temps que la base, sans l'attendre.
    lancer(api, d);
    var tete = Promise.all([moi, base]).then(function (r) {
      if (!r[1]) { return { mp: mp, inconnue: true, me: d.me }; }
      d.b = r[1];
      lancer(api, d);
      return d;
    });
    if (relecture) { return tete.then(function (x) { return x.b ? finir(d) : x; }); }
    suivre(d, outils);
    return tete;
  }

  // ---- morceaux absents de bases-commun.js
  // Onglets de la fiche : pastilles
  // de 44 px, texte à la couleur d'encre en gras ; l'onglet affiché est plein (encre sur fond), les
  // autres cerclés. Mêmes couleurs que le reste de Vigie : lisibles en clair, en sombre et pour les daltoniens.
  function ptabs(t, d) {
    var n = majProposees(d).length || (offreEnAttente(d) ? 1 : 0);
    return '<nav class="base-onglets" aria-label="' + t.parties + '" style="display:flex;gap:8px;overflow-x:auto;scrollbar-width:none;padding-bottom:12px;border-bottom:2px solid var(--line)">' + t.onglets.map(function (x, i) {
      var on = ONGLETS[i] === st.onglet;
      return VB.on(function () { st.onglet = ONGLETS[i]; history.replaceState(null, "", "#" + encodeURIComponent(d.mp) + (i ? "/" + ONGLETS[i] : "")); rendre(); }) +
        '<a href="#"' + (on ? ' aria-current="page"' : "") + ' style="flex:none;display:flex;align-items:center;gap:8px;min-height:44px;padding:0 16px;border-radius:10px;font-size:15px;font-weight:' + (on ? 700 : 600) +
        ";color:var(--" + (on ? "bg" : "ink") + ");background:var(--" + (on ? "ink" : "p") + ");border:2px solid var(--" + (on ? "ink" : "mut") + ')">' + x +
        (ONGLETS[i] === "maj" && n ? '<span style="font:600 11.5px ' + MONO + ';padding:1px 7px;border-radius:9px;background:var(--warn);color:var(--onacc)">' + n + "</span>" : "") + "</a>";
    }).join("") + "</nav>";
  }
  function kpi(lib, val, unite, sous) {
    return '<div class="base-mesure" style="display:flex;flex-direction:column;gap:6px;padding:14px 16px;border-radius:12px;background:var(--p2);min-width:0"><span style="font-size:12.5px;color:var(--mut)">' + lib +
      '</span><div style="display:flex;align-items:baseline;gap:6px;flex-wrap:wrap"><span class="kpi" style="font-family:' + MONO + ';font-weight:500;letter-spacing:-.02em;color:var(--ink);line-height:1">' + val +
      '</span><span style="font-size:13px;color:var(--ink2)">' + unite + '</span></div><span style="font-size:12px;color:var(--mut)">' + sous + "</span></div>";
  }
  var EV_ICO = { warn: ["warn", "var(--warnt)", "var(--warn)"], ok: ["check", "var(--okt)", "var(--ok)"], err: ["stop", "var(--errt)", "var(--err)"], mut: ["clock", "var(--mut)", "var(--mut)"] };
  function evrow(quand, genre, texte, qui) {
    var i = EV_ICO[genre];
    return '<div style="display:flex;gap:14px;padding:12px 0;border-top:1px solid var(--line)"><span style="font-family:' + MONO + ';font-size:12.5px;color:var(--mut);flex:0 0 52px;padding-top:2px">' + quand +
      '</span><span style="color:' + i[1] + ';display:flex;padding-top:1px">' + VB.ico(i[0], 18, i[2], "1.9") + '</span><div style="flex:1;min-width:0;display:flex;flex-direction:column;gap:2px"><span style="font-size:14px;line-height:1.5;color:var(--ink)">' +
      texte + '</span><span style="font-size:12px;color:var(--mut)">' + qui + "</span></div></div>";
  }

  // ---- qualité du flux : jamais un score « actuel » pour une base muette (VB.scoreSansObjet) ;
  // muette selon le hub (5 minutes sans donnée) ou selon le caster (état affiché en tête de fiche).
  function kpiQualite(d, b, qc, t, l) {
    if (manque(d, "live", "stats")) { return kpi(t.qualiteFlux, "…", "", t.chargement); }
    var lv = d.live[b.mountpoint];
    var so = VB.scoreSansObjet(b, l, lv && lv.live === false ? { silence_s: lv.silent_s, derniere_donnee: lv.last_seen_at || b.last_seen_at } : null);
    if (so) {
      return kpi(t.qualiteFlux, '<span data-score="sans-objet">' + so.court + "</span>", "", so.detail + (so.dernier ? "<br>" + so.dernier : ""));
    }
    return kpi(t.qualiteFlux, qc === null ? "—" : VB.nb(qc, 0, l), "/ 100", qc === null ? t.sansDonnee : t.scoreSous);
  }

  // ---- état de diffusion de la base
  function etatBase(d) {
    var b = d.b, t = T[lg()], l = d.live[b.mountpoint];
    if (b.state === "archived") { return ["mut", t.archivee]; }
    if (b.state === "validation") { return ["warn", t.aValider]; }
    if (b.state === "quarantine") { return ["err", t.quarantaine]; }
    if (manque(d, "live")) { return ["mut", t.chargement]; }
    if (!l || l.live === null || l.live === undefined) { return ["mut", t.etatInconnu]; }
    if (!l.live) { return ["err", typeof l.silent_s === "number" ? t.muetteDepuis(VB.duree(l.silent_s, lg())) : t.muette]; }
    if (b.state === "degraded") { return ["warn", t.degradee]; }
    var s = d.sessions.filter(function (x) { return x.started_at; }).sort(function (x, y) { return x.started_at < y.started_at ? -1 : 1; })[0];
    if (s) {
      var dt = (Date.now() - new Date(s.started_at).getTime()) / 1000;
      if (isFinite(dt) && dt >= 0) { return ["ok", t.diffuseDepuis(VB.duree(dt, lg()))]; }
    }
    return ["ok", t.diffuse];
  }
  function pillRcv(d, x) {
    var t = T[lg()], l = d.live[x.mountpoint];
    if (x.state === "validation") { return VB.pill("warn", t.aValider); }
    if (x.state === "quarantine" || x.state === "archived") { return VB.pill("err", t.etats[x.state]); }
    if (manque(d, x.mountpoint === d.mp ? "live" : "autres")) { return VB.pill("mut", t.chargement); }
    if (!l || l.live === null || l.live === undefined) { return VB.pill("mut", t.etatInconnu); }
    return l.live ? VB.pill("ok", t.diffuse) : VB.pill("err", t.muette);
  }

  // ---- disponibilité : un bâton par jour (stats/bases/{mp}, minutes avec données reçues)
  function jours(d) {
    var daily = d.stats && Array.isArray(d.stats.daily) ? d.stats.daily : [];
    if (!daily.length) { return []; }
    var maintenant = new Date();
    var debutJour = Date.UTC(maintenant.getUTCFullYear(), maintenant.getUTCMonth(), maintenant.getUTCDate());
    var cree = d.b.created_at ? new Date(d.b.created_at).getTime() : 0;
    var parJour = {};
    daily.forEach(function (x) { var k = new Date(x.day).getTime(); if (isFinite(k)) { parJour[Math.floor(k / 864e5)] = x; } });
    var out = [];
    for (var i = 29; i >= 0; i--) {
      var k = debutJour - i * 864e5;
      if (k + 864e5 <= cree) { continue; }
      var x = parJour[Math.floor(k / 864e5)];
      var debut = Number.isFinite(cree) ? Math.max(k, cree) : k;
      var fin = Math.min(k + 864e5, maintenant.getTime());
      var dispoMin = Math.max(1, Math.floor((fin - debut) / 6e4));
      var m = x ? Number(x.minutes_with_data) || 0 : 0;
      var p = Math.min(100, Math.round(m / dispoMin * 1000) / 10);
      out.push({ jour: new Date(k), pct: p, minutes: dispoMin, manque: Math.max(0, dispoMin - m), clients: x ? Number(x.clients_max) || 0 : 0 });
    }
    return out;
  }
  // La présence d'une source au relevé du caster est distincte du trafic
  // reçu par minute. La couverture ne compte que les quarts d'heure renseignés.
  function disponibilite(d, l) {
    if (d.b.demo) { return ""; }
    var fr = l === "fr", v = d.fenetres;
    var titre = fr ? "Présence de la source au caster" : "Source presence at the caster";
    var fin = v && Date.parse(v.until);
    if (!v || !Array.isArray(v.windows) || !Number.isFinite(fin)) {
      return VB.card("clock", titre, "", manque(d, "fenetres") ? attente(T[l]) :
        esc(fr ? "Relevés de disponibilité indisponibles." : "Availability readings unavailable."), "c12");
    }
    var lignes = [24, 168, 720].map(function (h) {
      var x = v.windows.find(function (w) { return w && w.hours === h; });
      var nom = h === 24 ? "24 h" : (h / 24) + (fr ? " j" : " d");
      var taux = "—", suivi = fr ? "Sans relevé" : "No samples";
      if (x && Number.isSafeInteger(x.polls) && x.polls > 0 && Number.isSafeInteger(x.covered) &&
          x.covered > 0 && x.covered <= h * 4 && Number.isFinite(x.pct) && x.pct >= 0 && x.pct <= 100) {
        taux = VB.nb(x.pct, 2, l) + " %";
        suivi = VB.nb(x.covered, 0, l) + " / " + VB.nb(h * 4, 0, l) + (fr ? " quarts d’heure" : " quarters of an hour");
      }
      return '<div><dt>' + nom + '</dt><dd style="margin:0;font-weight:600;font-size:20px">' +
        esc(taux) + '</dd><dd style="margin:0;font-size:13px;color:var(--ink2)">' + esc(suivi) + "</dd></div>";
    });
    var note = fr ? "Part des relevés où la source était présente. Les intervalles sans relevé sont exclus. Une présence ne garantit pas la réception RTCM." :
      "Share of samples with the source present. Intervals without samples are excluded. Presence does not confirm RTCM reception.";
    var date = new Date(fin).toISOString().slice(0, 16).replace("T", " ") + " UTC";
    return VB.card("clock", titre, date, (v.enabled === false ?
      VB.msg("mut", fr ? "Collecte désactivée. Les relevés conservés sont historiques." : "Collection disabled. Retained samples are historical.") : "") +
      '<dl data-disponibilite style="display:grid;grid-template-columns:repeat(auto-fit,minmax(158px,1fr));gap:12px">' +
      lignes.join("") + '</dl><p style="font-size:13px;color:var(--ink2);margin:0">' + esc(note) + "</p>", "c12");
  }

  function batons(js, t) {
    var pire = js.reduce(function (m, x) { return !m || x.pct < m.pct ? x : m; }, null);
    return '<div role="img" aria-label="' + esc(t.dispoAria(js.length, pire && pire.pct < 100 ? VB.nb(pire.pct, 1, lg()) : "")) + '" style="display:flex;align-items:flex-end;gap:4px;height:84px">' + js.map(function (x) {
      var g = x.pct >= 99.5 ? ["", "var(--ok)", "0.6"] : x.pct >= 97 ? ["hw", "var(--warn)", "1"] : ["he", "var(--err)", "1"];
      return '<div title="' + x.pct + ' %" class="' + g[0] + '" style="flex:1 1 0;height:' + Math.max(4, Math.round(80 - (100 - x.pct) * 12)) + "px;border-radius:3px;background:" + g[1] + ";opacity:" + g[2] + '"></div>';
    }).join("") + "</div>";
  }

  // Durée sans données d'un jour : « 1 h 01 », « 34 min ».
  function sansDonnees(min) {
    var h = Math.floor(min / 60), m = min % 60;
    return h ? h + " h " + String(m).padStart(2, "0") : m + " min";
  }

  // ---- signal de chaque récepteur sur 24 h (…/sky?hours=24, C/N0 moyen par tranche)
  var TRAITS = [["var(--G)", ""], ["var(--E)", "6 4"], ["var(--B)", "2 4"], ["var(--R)", "8 3 2 3"]];
  function courbes(d, t) {
    var fin = Date.now(), debut = fin - 864e5;
    var series = d.rc.map(function (x, i) {
      var c = d.ciels[i], pts = c && Array.isArray(c.series) ? c.series : [];
      return { x: x, pas: c && c.bucket_s ? Number(c.bucket_s) : 240, pts: pts.map(function (p) { return [new Date(p.at).getTime(), num(p.cnr_avg)]; })
        .filter(function (p) { return isFinite(p[0]) && p[1] !== null && p[0] >= debut; }) };
    });
    var toutes = [];
    series.forEach(function (s) { s.pts.forEach(function (p) { toutes.push(p[1]); }); });
    if (!toutes.length) { return VB.vide("vide", t.signalVideT, t.signalVideX); }
    var bas = Math.floor(Math.min.apply(null, toutes) / 10) * 10, haut = Math.ceil(Math.max.apply(null, toutes) / 10) * 10;
    if (haut - bas < 20) { haut = bas + 20; }
    var y = function (v) { return (10 + (haut - v) / (haut - bas) * 150).toFixed(1); };
    var xx = function (ts) { return ((ts - debut) / 864e5 * 1000).toFixed(1); };
    var leg = '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">' + series.map(function (s, i) {
      var tr = TRAITS[i % 4];
      return '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke-width="2.5" stroke-dasharray="' + tr[1] +
        '" style="stroke:' + tr[0] + '"/></svg>' + esc(t.recepteur + " " + s.x.slot + " · " + (s.x.pipeline || s.x.mountpoint)) + "</span>";
    }).join("") + "</div>";
    var echelle = [haut, (haut + bas) / 2, bas].map(function (v) { return "<span>" + VB.nb(v, v % 1 ? 1 : 0, lg()) + "</span>"; }).join("");
    var o = '<svg role="img" aria-label="' + esc(t.signalAria(series.length)) + '" viewBox="0 0 1000 170" preserveAspectRatio="none" class="draw" style="width:100%;height:170px;display:block">' +
      '<path d="M0 10.0H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/><path d="M0 85.0H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/><path d="M0 160.0H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>';
    series.forEach(function (s, i) {
      if (!s.pts.length) { return; }
      var tr = TRAITS[i % 4], dd = "", prec = null;
      s.pts.forEach(function (p) {
        dd += (prec === null || p[0] - prec > 3 * s.pas * 1000 ? (dd ? " M" : "M") : " L") + xx(p[0]) + " " + y(p[1]);
        prec = p[0];
      });
      o += '<path d="' + dd + '" fill="none" stroke-width="2.2" stroke-dasharray="' + tr[1] + '" vector-effect="non-scaling-stroke" style="stroke:' + tr[0] + '"/>';
    });
    o += "</svg>";
    var heures = [0, 1, 2, 3, 4].map(function (k) { var h = VB.hm(new Date(k === 4 ? fin : Math.round((debut + k * 216e5) / 18e5) * 18e5)); return "<span>" + (k === 0 ? t.hier + " " + h : h) + "</span>"; }).join("");
    return leg + '<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:4px 0;min-width:22px;text-align:right">' +
      echelle + '</div><div style="flex:1;min-width:0">' + o + '</div></div><div style="display:flex;justify-content:space-between;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:6px 0 0 30px">' + heures + "</div>";
  }

  // ---- mises à jour : version de la station (…/receiver) et versions publiées sur le hub
  function majProposees(d) {
    var s = d.rx && d.rx.station ? d.rx.station : {};
    if (!s.version) { return []; }
    var meilleures = d.rel.filter(function (r) { return r.edition === s.edition && (!s.arch || r.arch === s.arch) && plusRecente(r.version, s.version); })
      .sort(function (x, y) { return plusRecente(x.version, y.version) ? -1 : 1; });
    return meilleures.slice(0, 1);
  }
  function ordresEnCours(d) {
    return (d.rx && Array.isArray(d.rx.orders) ? d.rx.orders : []).filter(function (o) { return o.state === "planned" || o.state === "served" || o.state === "downloading" || o.state === "running"; });
  }
  // Proposition au propriétaire (/api/v1/bases/{mp}/update-offers, propre au hub C) : en attente,
  // et la plus récente.
  function offreEnAttente(d) { return (d.offres || []).filter(function (o) { return o.state === "pending"; })[0] || null; }
  function carteMaj(d, t, cls) {
    if (manque(d, "rx", "rel", "offres", "rc", "autres")) { return VB.card("down", t.maj, "", attente(t), cls); }
    var s = d.rx && d.rx.station ? d.rx.station : {}, staff = DROITS[d.me.role] >= 2, l = lg();
    var att = offreEnAttente(d), proprio = !staff && att && d.b.owner_id === d.me.id;
    // Le propriétaire ne lit pas les versions publiées : la version proposée vient de la proposition.
    var p = staff ? majProposees(d) : att ? [att.release] : [], o = ordresEnCours(d);
    var droite = !s.version && !p.length ? "—" : p.length ? t.proposees(p.length) : t.aJour;
    var tete;
    if (!s.version && !p.length) {
      tete = '<div style="display:flex;flex-direction:column;gap:4px;padding-bottom:12px"><span style="font-size:14.5px;font-weight:600">' + t.versionInconnue + '</span><span style="font-size:13.5px;color:var(--ink2);line-height:1.5">' + t.versionInconnueX + "</span></div>";
    } else if (p.length) {
      var n1 = String(p[0].notes || "").split("\n")[0];
      tete = '<div style="display:flex;flex-direction:column;gap:4px;padding-bottom:12px"><span style="font-size:14.5px;font-weight:600">' + esc("RTKC Station " + p[0].version) +
        '</span><span style="font-size:13.5px;color:var(--ink2);line-height:1.5">' + esc((s.version ? t.installee + s.version + "." : "") + (n1 ? (s.version ? " " : "") + n1 : "")) + "</span></div>";
    } else {
      tete = '<div style="display:flex;flex-direction:column;gap:4px;padding-bottom:12px"><span style="font-size:14.5px;font-weight:600">' + esc("RTKC Station " + s.version) +
        '</span><span style="font-size:13.5px;color:var(--ink2);line-height:1.5">' + t.stationAJour + "</span></div>";
    }
    var slot = function (m) { var r = d.rc.filter(function (x) { return x.mountpoint === m; })[0]; return r ? r.slot : m; };
    var avec = o.map(function (x) { return x.mountpoint; });
    var sans = d.rc.filter(function (x) { return avec.indexOf(x.mountpoint) < 0 && d.sansOrdres.indexOf(x.mountpoint) < 0; }).map(function (x) { return x.slot; });
    var lignes = o.map(function (x) { return VB.kv(esc(t.microRcv(slot(x.mountpoint))), esc(t.disponible(x.version)), "var(--warnt)"); }).join("") +
      (sans.length ? VB.kv(esc(o.length ? t.rcvs(sans) : t.rcvAJour), t.rienPrevu) : "");
    var dern = (d.offres || [])[0];
    // Version déjà acceptée (plan en cours) : rien à proposer de nouveau pour elle.
    var proposable = staff && !att && p.length && d.b.owner_id !== null && d.b.owner_id !== undefined &&
      !(dern && dern.state === "accepted" && dern.release.version === p[0].version);
    if (att && staff) {
      lignes = VB.kv(t.enAttente, esc(t.attenteX(att.release.version, VB.quand(att.proposed_at, l), att.proposed_by)), "var(--warnt)") + lignes;
    } else if (att) {
      lignes = VB.kv(t.enAttente, esc(t.proposeeVous(att.proposed_by, VB.quand(att.proposed_at, l))), "var(--warnt)") + lignes +
        (att.note ? '<p style="margin:12px 0 0;font-size:13.5px;line-height:1.5;color:var(--ink2);white-space:pre-wrap">' + esc(t.motEquipe + att.note) + "</p>" : "");
    } else if (dern && t.issue[dern.state]) {
      lignes += VB.kv(t.derniere, esc(t.derniereX(dern.release.version, t.issue[dern.state], VB.quand(dern.decided_at, l))));
    }
    var boutons = "";
    if (staff && att) {
      boutons = VB.on(function () { retirerOffre(att); }) + VB.btn(t.retirer, "", false) + VB.on(function () { notes(att.release); }) + VB.btn(t.notes);
    } else if (proposable) {
      boutons = VB.on(function () { proposerOffre(p[0]); }) + VB.btn(t.proposer, "arrow", true) + VB.on(function () { notes(p[0]); }) + VB.btn(t.notes);
    } else if (staff) {
      boutons = VB.on(function () { location.href = "mises-a-jour.html"; }) + VB.btn(t.planifier, "arrow", true) + (p.length ? VB.on(function () { notes(p[0]); }) + VB.btn(t.notes) : "");
    } else if (proprio) {
      boutons = VB.on(function () { repondreOffre(att, true); }) + VB.btn(t.accepter, "check", true) + VB.on(function () { repondreOffre(att, false); }) + VB.btn(t.refuser) +
        VB.on(function () { notes(att.release); }) + VB.btn(t.notes);
    }
    var note = staff && !proposable && !att ? t.majNote : t.majNoteOffre;
    return VB.card("down", t.maj, droite, tete + lignes + '<p style="margin:12px 0;font-size:13px;line-height:1.5;color:var(--mut)">' + note + "</p>" +
      (boutons ? '<div style="display:flex;gap:10px;flex-wrap:wrap">' + boutons + "</div>" : ""), cls);
  }
  // Dialogue de confirmation avec un mot facultatif ; faire(note) rend la promesse de l'appel au hub.
  function dialogueOffre(titre, texte, libNote, ok, icone, faire) {
    var t = T[lg()];
    var dlg = VB.dialogue(CTX.main, esc(titre), "<p>" + esc(texte) + '</p><div id="of-msg"></div>' + (libNote ? '<div class="fg" style="margin-top:14px">' + VB.champ("of-note", libNote, { zone: 3, aide: t.noteAide }) + "</div>" : ""),
      VB.btn(t.annuler, "", false, " data-fermer") + VB.btn(ok, icone, true, " data-ok"));
    dlg.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
    dlg.querySelector("[data-ok]").addEventListener("click", function (ev) {
      var champ = dlg.querySelector("#of-note"), note = champ ? champ.value.trim() : "";
      // Même règle que le hub (bases_offres.c) : 500 octets UTF-8, sans caractère de commande.
      if (new TextEncoder().encode(note).length > 500 || /[\u0000-\u0008\u000b-\u001f\u007f-\u009f]/.test(note)) {
        dlg.querySelector("#of-msg").innerHTML = VB.msg("err", esc(t.noteFausse)); return;
      }
      var b = ev.currentTarget;
      b.disabled = true;
      faire(note).then(function () { CTX.outils.rafraichir(); }, function (e) { b.disabled = false; dlg.querySelector("#of-msg").innerHTML = VB.msg("err", esc(VB.refus(e, lg()))); });
    });
  }
  function proposerOffre(rel) {
    var t = T[lg()], mp = CTX.d.mp;
    dialogueOffre(t.proposerT(rel.version, mp), t.proposerX(mp), t.noteOffre, t.proposer, "arrow", function (note) {
      var corps = { release_id: rel.id };
      if (note) { corps.note = note; }
      return CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp) + "/update-offers", { methode: "POST", corps: corps }).then(function () {
        VB.fermerDialogue(); VB.annonce("ok", t.proposee(mp));
      });
    });
  }
  function retirerOffre(o) {
    var t = T[lg()];
    dialogueOffre(t.retirerT(o.release.version), t.retirerX, null, t.retirer, "", function () {
      return CTX.outils.api("/api/v1/update-offers/" + encodeURIComponent(o.id) + "/cancel", { methode: "POST" }).then(function () {
        VB.fermerDialogue(); VB.annonce("ok", t.retiree);
      });
    });
  }
  function repondreOffre(o, oui) {
    var t = T[lg()], mp = CTX.d.mp;
    dialogueOffre(oui ? t.accepterT(o.release.version, mp) : t.refuserT(o.release.version), oui ? t.accepterX(mp) : t.refuserX, t.noteReponse, oui ? t.accepter : t.refuser, oui ? "check" : "", function (note) {
      return CTX.outils.api("/api/v1/update-offers/" + encodeURIComponent(o.id) + (oui ? "/accept" : "/refuse"), { methode: "POST", corps: note ? { note: note } : {} }).then(function () {
        VB.fermerDialogue(); VB.annonce("ok", oui ? t.acceptee(mp) : t.refusee);
      });
    });
  }
  function notes(r) {
    var t = T[lg()];
    var dlg = VB.dialogue(CTX.main, esc(t.notesT(r.version)), '<p style="white-space:pre-wrap">' + esc(r.notes || t.sansNotes) + "</p>", VB.btn(t.fermer, "", true, " data-fermer"));
    dlg.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
  }

  // ---- historique (…/events)
  function evenements(d, t, n) {
    if (manque(d, "ev")) { return attente(t); }
    var ev = (d.ev.events || []).slice(0, n);
    if (!ev.length) { return VB.vide("vide", t.histVideT, t.histVideX); }
    return ev.map(function (e) {
      var sev = e.severity, g = sev === "critical" || sev === "error" ? "err" : sev === "warning" || sev === "warn" ? "warn" : /resolved|restored|ok$/.test(String(e.type)) ? "ok" : "mut";
      return evrow(esc(VB.quand(e.at, lg())), g, esc(window.VigieCauses.sansCause(e.message) || e.type || ""), esc(e.by || t.sources[e.source] || e.source || ""));
    }).join("");
  }

  // ---- position de référence et situation
  function hauteurTexte(h) { return VB.nb(Number(h), 4, lg()).replace(/([,.]\d*?)0+$/, "$1").replace(/[,.]$/, ""); }
  function cartePosition(d, t, cls) {
    if (manque(d, "ext", "ev")) { return VB.card("pin", t.position, "", attente(t), cls); }
    var b = d.b, x = d.ext, rv = d.ev.reference_validation, l = lg();
    var aRef = num(b.ref_x) !== null && num(b.ref_y) !== null && num(b.ref_z) !== null;
    var lignes = "";
    if (rv && rv.at) { lignes += VB.kv(t.valideeLe, esc(dateLongue(rv.at, l).replace(/^(\d+) (\S+)/, function (m, j, mo) { return l === "en" ? m : j + " " + (mo.length > 4 ? mo.slice(0, 3) + "." : mo); }) + (rv.by ? t.par + rv.by : ""))); }
    var dev = b.last_qc ? num(b.last_qc.pos_dev_m) : null;
    if (dev !== null) { lignes += VB.kv(t.ecart, VB.nb(Math.round(dev * 1000), 0, l) + " mm"); }
    var h = b.hybrid || {};
    if (num(h.sigma_h) !== null && num(h.sigma_u) !== null) { lignes += VB.kv(t.precision, "± " + VB.nb(Math.round(h.sigma_h * 1000), 0, l) + " mm · ± " + VB.nb(Math.round(h.sigma_u * 1000), 0, l) + " mm"); }
    if (num(b.lat) !== null && num(b.lon) !== null) {
      lignes += VB.kv(t.coordonnees, VB.nb(Math.abs(b.lat), 4, l) + "° " + (b.lat >= 0 ? "N" : "S") + " · " + VB.nb(Math.abs(b.lon), 4, l) + "° " + (b.lon >= 0 ? "E" : (l === "en" ? "W" : "O")));
    }
    var sit = x.situation ? (t.sit[x.situation] || x.situation).toLowerCase() : t.nonSaisie;
    if (num(b.arp_height_m) !== null) { sit += ", " + t.arp(hauteurTexte(b.arp_height_m)); }
    lignes += VB.kv(t.situation, esc(sit));
    var e = num(x.ellipsoidal_height_m), o = num(x.orthometric_height_m);
    var note = e !== null ? '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + esc(t.hauteurs(VB.nb(e, 1, l), o !== null ? VB.nb(o, 1, l) : "", x.geoid_model || "")) + "</p>" : "";
    var peut = DROITS[d.me.role] >= 2 || d.me.role === "owner";
    return VB.card("pin", t.position, aRef ? (rv ? t.validee : "") : t.aDefinir, lignes + note +
      (peut ? '<div style="margin-top:12px">' + VB.on(situationDlg) + VB.btn(t.saisirSit, "pin") + "</div>" : ""), cls);
  }
  function situationDlg() {
    var d = CTX.d, t = T[lg()], b = d.b, mp = d.mp, staff = DROITS[d.me.role] >= 2;
    var dlg = VB.dialogue(CTX.main, esc(t.sitT(mp)), "<p>" + t.sitIntro + '</p><div id="si-msg"></div><div class="fg fg2" style="margin-top:14px">' +
      VB.champ("si-sur", t.poseeSur, { options: [["", t.nonRenseigne]].concat(SIT.map(function (c) { return [c, t.sit[c]]; })), valeur: d.ext.situation || "" }) +
      VB.champ("si-h", t.hauteur, { valeur: num(b.arp_height_m) === null ? "" : VB.nb(b.arp_height_m, 4, lg()).replace(/\s/g, ""), aide: staff ? t.hauteurAide : t.hauteurEquipe, mode: "decimal", auto: "off" }) +
      '</div><p style="font-size:12.5px;color:var(--mut)">' + t.sitNote + "</p>",
      VB.btn(t.annuler, "", false, " data-fermer") + VB.btn(t.enregistrer, "check", true, " data-ok"));
    dlg.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
    // Hauteur de l'ARP : PATCH /api/v1/bases/{mp}, réservé à l'équipe ; un propriétaire la voit sans la changer.
    if (!staff) { dlg.querySelector("#si-h").disabled = true; }
    dlg.querySelector("[data-ok]").addEventListener("click", function (ev) {
      var code = dlg.querySelector("#si-sur").value || null, hs = staff ? dlg.querySelector("#si-h").value.trim().replace(",", ".") : String(num(b.arp_height_m) === null ? "" : b.arp_height_m);
      var h = hs === "" ? null : Number(hs);
      if (h !== null && !(isFinite(h) && h >= 0 && h <= 100)) { dlg.querySelector("#si-msg").innerHTML = VB.msg("err", esc(t.hauteurFausse)); return; }
      ev.currentTarget.disabled = true;
      var api = CTX.outils.api, e = encodeURIComponent(mp);
      var chH = (h === null ? null : h) !== num(b.arp_height_m);
      api("/api/v1/bases/" + e + "/situation", { methode: "PUT", corps: { situation: code } }).then(function () {
        return chH && staff ? api("/api/v1/bases/" + e, { methode: "PATCH", corps: { arp_height_m: h } }) : null;
      }).then(function () {
        var texte = (code ? t.sit[code] : t.nonRenseigne) + (h !== null ? ", " + t.arp(hauteurTexte(h)) : ""), n = new Date();
        VB.resultat(CTX.main, "ok", t.sitOkT, esc(t.sitOkX(texte, d.me.username || "", jourCourt(n, lg()) + " " + n.getFullYear(), VB.hm(n))));
        CTX.outils.rafraichir();
      }, function (x) { VB.resultat(CTX.main, "err", t.sitEchecT, esc(VB.refus(x, lg()))); });
    });
  }

  // ---- récepteurs
  function carteRecepteurs(d, t, cls) {
    var l = lg(), o = ordresEnCours(d);
    var micro = function (x) {
      var p = o.filter(function (y) { return y.mountpoint === x.mountpoint; })[0];
      return (x.firmware || "—") + (p ? " → " + p.version : "");
    };
    var corps, cols = t.tetesRcv;
    function materiel(x) {
      return '<details class="base-pli"><summary>' + cols[3] + " · " + cols[7] + "</summary>" +
        VB.kv(cols[3], esc(x.mountpoint)) + VB.kv(cols[7], esc(micro(x))) + "</details>";
    }
    if (manque(d, "rc")) {
      return VB.card("antenna", t.recepteurs, "", attente(t), cls);
    } else if (!d.rc.length) {
      corps = VB.vide("vide", t.rcvVideT, t.rcvVideX);
    } else if (VB.tel()) {
      corps = d.rc.map(function (x) {
        var cn = num(x.cn0_mean_dbhz);
        return '<div class="base-recepteur"><div><b>' + esc(x.pipeline || t.recepteur + " " + x.slot) + "</b>" + pillRcv(d, x) + "</div>" +
          "<small>" + esc([cols[0] + " " + x.slot, x.model || "—", (x.satellites === null || x.satellites === undefined ? "—" : x.satellites) + " " + t.sat,
            cn === null ? "—" : VB.nb(Math.round(cn), 0, l) + " dB-Hz"].join(" · ")) + "</small>" + materiel(x) + "</div>";
      }).join("");
    } else if (st.onglet === "recepteurs") {
      corps = VB.tableau([cols[0], cols[1], cols[2], cols[4], cols[5], cols[6], t.recepteur], d.rc.map(function (x) {
        var cn = num(x.cn0_mean_dbhz);
        return '<tr><td class="m">' + esc(x.slot) + "</td><td>" + esc(x.pipeline || t.recepteur + " " + x.slot) + "</td><td>" + esc(x.model || "—") + "</td><td>" + pillRcv(d, x) +
          '</td><td class="m">' + esc(x.satellites === null || x.satellites === undefined ? "—" : x.satellites) + '</td><td class="m">' + (cn === null ? "—" : VB.nb(Math.round(cn), 0, l)) +
          '</td><td style="white-space:normal">' + materiel(x) + "</td></tr>";
      }), 760);
    } else {
      corps = VB.tableau(t.tetesRcv, d.rc.map(function (x) {
        var cn = num(x.cn0_mean_dbhz);
        return '<tr><td class="m">' + esc(x.slot) + "</td><td>" + esc(x.pipeline || t.recepteur + " " + x.slot) + "</td><td>" + esc(x.model || "—") + '</td><td class="m">' + esc(x.mountpoint) + "</td><td>" + pillRcv(d, x) +
          '</td><td class="m">' + esc(x.satellites === null || x.satellites === undefined ? "—" : x.satellites) + '</td><td class="m">' + (cn === null ? "—" : VB.nb(Math.round(cn), 0, l)) + '</td><td class="m">' + esc(micro(x)) + "</td></tr>";
      }), 760);
    }
    return VB.card("antenna", t.recepteurs, t.places(d.rc.length), corps, cls);
  }
  function carteOrdres(d, t, cls) {
    if (manque(d, "rx", "rc", "autres")) { return VB.card("antenna", t.ordres, "", attente(t), cls); }
    var o = d.rx && Array.isArray(d.rx.orders) ? d.rx.orders : [];
    var corps = !o.length ? VB.vide("vide", t.ordresVideT, t.ordresVideX) : VB.tableau(t.tetesOrdres, o.map(function (x) {
      return '<tr><td class="m">' + esc(x.mountpoint) + "</td><td>" + esc((x.brand || "") + " " + (x.product || "") + " " + (x.version || "")) + "</td><td>" + esc(t.ordreEtats[x.state] || x.state) +
        '</td><td class="m">' + esc(VB.quand(x.not_before, lg(), true) + " – " + VB.quand(x.not_after, lg(), true)) + "</td><td>" + esc(x.reason || "") + "</td></tr>";
    }), 640);
    return VB.card("antenna", t.ordres, String(o.length), corps, cls);
  }

  // ---- accès et droits : réglages de la fiche
  // « Servie par NEAR » (near-commun.js) : l'interrupteur ouvre un aperçu ; rien n'est enregistré avant le bouton.
  // NR.p : changement en préparation ; NR.a : avis d'après enregistrement (« Annuler », 30 s).
  var NR = { mp: null, p: null, a: null };
  function nearFermer() {
    NR.p = null; rendre();
    var el = CTX.main && CTX.main.querySelector("#rg-near");
    if (el) { el.focus(); }
  }
  function nearEcrire(mp, corps) {
    return CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp), { methode: "PATCH", corps: corps }).then(function (r) {
      if (r && r.mountpoint === mp && CTX.d.mp === mp && CTX.d.b) { if (r.near) { CTX.d.b.near = r.near; } else { delete CTX.d.b.near; } }
      CTX.outils.rafraichir();
      return r;
    });
  }
  function nearEnregistrer() {
    var p = NR.p, mp = CTX.d.mp, avant = CTX.d.b.near || {}, m = p.motif.trim(), corps = { near_excluded: p.exclure };
    if (p.enCours) { return; }
    if (p.exclure) { corps.near_reason = m; }
    p.enCours = true; p.erreur = ""; rendre();
    nearEcrire(mp, corps).then(function (r) {
      // Défaire : l'inverse, avec le motif d'avant. Un retrait d'office levé ne se redemande pas : la base ressort
      // retirée par l'équipe, et c'est dit.
      var inverse = p.exclure ? { near_excluded: false } : { near_excluded: true, near_reason: avant.reason || "" };
      var office = !p.exclure && !avant.excluded, o = { api: CTX.outils.api, rendre: rendre, retour: "#rg-near" };
      var f = p.exclure ? "nearFaitNon" : r && r.near ? "nearLevee" : "nearFaitOui";
      if (NR.mp !== mp) { return; }
      NR.a = VNear.avis({ fr: T.fr[f](mp), en: T.en[f](mp) }, r, function () {
        var fin = function (k) { return VNear.T[k].annule + (office ? " " + T[k].nearAnnuleRetrait(mp) : ""); };
        nearEcrire(mp, inverse).then(function (r2) {
          if (NR.mp !== mp) { return; }
          VNear.oublier(NR.a); NR.a = VNear.avis({ fr: fin("fr"), en: fin("en") }, r2, null, o); rendre(); VNear.focus(NR.a);
        }, function (e) { VB.annonce("err", VB.refus(e, lg())); if (NR.mp === mp) { NR.a = VNear.oublier(NR.a); rendre(); VNear.focus(o); } });
      }, o);
      nearFermer();
    }, function (e) {
      p.enCours = false; p.erreur = VB.refus(e, lg());
      if (p.direct && NR.p === p) { NR.p = null; VB.annonce("err", p.erreur); }
      rendre();
    });
  }
  // Base en attente d'un contrôle : un seul clic, sans aperçu. Antenne aussi jugée déplacée : ce clic ne suffirait pas.
  function nearEntrer() { NR.a = VNear.oublier(NR.a); NR.p = { exclure: false, motif: "", direct: true }; nearEnregistrer(); }
  // Mètres au sol entre la position publiée et la référence (ECEF), comme near_db.c à 20 m près ; null s'il en manque une.
  function ecartReference(b) {
    var x = num(b.ref_x), y = num(b.ref_y), z = num(b.ref_z), la = num(b.lat), lo = num(b.lon), r = Math.PI / 180, k;
    if ([x, y, z, la, lo].indexOf(null) >= 0) { return null; }
    z /= 1 - 0.00669437999014; k = Math.hypot(x, y, z); la *= r; lo *= r;
    return 12742000 * Math.asin(Math.min(1, Math.hypot(x / k - Math.cos(la) * Math.cos(lo), y / k - Math.cos(la) * Math.sin(lo), z / k - Math.sin(la)) / 2));
  }
  var NR_O = { rendre: function () { rendre(); }, fermer: nearFermer };
  function ligneNear(d, t, peut) {
    // Une autre fiche ouverte dans la même page : rien ne passe d'une base à l'autre.
    if (NR.mp !== d.mp) { NR.mp = d.mp; NR.p = null; NR.a = VNear.oublier(NR.a); }
    var b = d.b, n = b.near || {}, ou = VNear.place(b), l = lg(), p = NR.p, suite = "", controle = !!(b.ppp_enabled || b.rtk_enabled);
    // La surveillance ne suit pas une base à valider, même suivi PPP allumé (docs/hub-c/near-bases.md, § 1).
    var valider = b.state === "validation", quitte = t.nearEtat[n.moved_state] || t.nearEtat.unknown;
    var retrait = (n.excluded_at ? t.nearLe(dateLongue(n.excluded_at, l)) : "") + (n.reason ? " · " + t.nearMotif + esc(n.reason) : "");
    var attente = n.pending ? t.nearX.attente + ".<br>" + t.nearAttente[n.pending] : "";
    if (n.pending === "automatic_service") {
      var loin = ecartReference(b);
      attente += (controle ? "" : " " + t.nearSansSuivi) + (loin > 500 ? " " + t.nearLoin(VB.nb(loin / 1000, 1, l)) : "");
    }
    var aide = ou === "attente" ? attente : t.nearX[ou], gris = !peut || ["reservee", "quarantaine", "archivee", "relayee"].indexOf(ou) >= 0;
    if (ou === "retiree") {
      aide += retrait + (n.moved_at ? "<br>" + t.nearBouge : "");
    } else if (ou === "attente") {
      aide += n.moved_at ? "<br>" + t.nearBouge + " " + t.nearBougeAttente : "";
    } else if (ou === "deplacee") {
      aide += (n.moved_at ? t.nearLe(dateLongue(n.moved_at, l)) : "") + ".<br>" + quitte;
    } else if (ou === "reservee") {
      aide += (peut ? ' <a href="rovers-comptes.html">' + t.nearAcces + "</a>" : "") + (n.excluded ? "<br>" + (attente || t.nearAussi + retrait + ".") : "") + (n.moved_at ? "<br>" + t.nearBouge : "");
    } else if (ou === "oui") {
      aide += valider ? "<br>" + t.nearAValider + " " + t.nearSansValider : controle ? "" : "<br>" + t.nearSansControle;
    }
    if (p && peut && !p.direct) {
      suite = (p.exclure ? '<label class="nr-mot" for="nr-motif">' + t.nearPourquoi + '<input id="nr-motif" maxlength="80" autocomplete="off" value="' + esc(p.motif) + '"></label>' : "") +
        VNear.panneau(p, { titre: VNear.T[l].titre, texte: p.exclure ? esc(t.nearNom(d.mp)) : t.nearRetour, notes: function (ap) { return ap.still_out > 0 ? [t.nearReste] : !p.exclure && n.moved_state === "moved" ? [t.nearRessort] : []; },
          bouton: p.exclure ? t.nearRetirer : t.nearServir, rendre: rendre, fermer: nearFermer, enregistrer: nearEnregistrer }, l);
    } else {
      suite = (ou === "attente" && peut && !p && !n.moved_at ? VB.on(nearEntrer) + VB.btn(t.nearControlee, "check", true, " data-nr-entrer") : "") + VNear.avisHtml(NR.a, l);
    }
    var icone = { deplacee: "warn", reservee: "lock", quarantaine: "power", archivee: "power" }[ou];
    return VNear.ligne({ id: "rg-near", on: p ? !p.exclure : ou === "oui", gris: gris || !!(p && p.enCours), icone: VNear.IC[icone || "near"], cl: icone ? (icone === "warn" ? "warn" : "") : "near",
      nom: t.near, aide: aide, suite: suite }, l);
  }
  function liaisonStation(d, t) {
    if (!d.lu.liaison || d.b.demo || (d.liaisons && !d.liaisons.length)) { return ""; }
    var s = d.liaisons && d.liaisons.length === 1 && d.liaisons[0];
    if (!s || !s.station_id || !Array.isArray(s.mountpoints) || s.mountpoints.indexOf(d.mp) < 0 ||
      !s.mountpoints.every(function (mp) { return typeof mp === "string" && MP_RE.test(mp); })) {
      return VB.msg("mut", t.liaisonIllisible);
    }
    var seule = s.kind === "password", ancienne = s.kind === "legacy";
    return '<div style="margin-top:16px;border-top:1px solid var(--line);overflow-wrap:anywhere">' +
      (seule ? "" : '<h3 class="nr-grp">' + (ancienne ? t.ancienneLiaison : t.stationLiee) + "</h3>" +
        (ancienne ? "" : "<strong>" + esc(s.name || t.sansNom) + "</strong> · ") + esc(s.mountpoints.join(", "))) +
      '<p style="font-size:14px;color:var(--ink2);line-height:1.5">' + (seule ? t.publicationSeule : t.delierAide) + "</p>" +
      VB.on(function () { delier(d.mp, s); }) + VB.btn(seule ? t.couperPublication : t.delier, "", false, " data-base-delier") + "</div>";
  }
  // Simulation indépendante des interrupteurs de la fiche. Une réponse arrivée
  // après un changement de base ne doit jamais s'afficher sur la suivante.
  var simulation = null;
  function simulerArret() {
    var p = { mp: CTX.d.mp, attente: true };
    simulation = p;
    rendre();
    CTX.outils.api("/api/v1/near/preview", { methode: "POST",
      corps: { mountpoints: [p.mp], near_excluded: true, single: true, maintenance: true } }).then(function (v) {
      if (simulation !== p || CTX.d.mp !== p.mp) { return; }
      p.attente = false;
      p.resultat = v;
      rendre();
      // Aucun sondage. Au-delà de la fenêtre du relevé, demander un nouveau calcul.
      var age = Date.parse(v.calculated_at) - Date.parse(v.at);
      if (v.state === "ok" && isFinite(age)) {
        setTimeout(function () {
          if (simulation === p && CTX.d.mp === p.mp) { p.perime = true; rendre(); }
        }, Math.max(0, 30000 - age));
      }
    }, function (e) {
      if (simulation !== p || CTX.d.mp !== p.mp) { return; }
      p.attente = false;
      p.erreur = e;
      rendre();
    });
  }
  function carteArret(d, l) {
    if (!(DROITS[d.me.role] >= 2) || d.b.origin !== "local" || d.b.state === "archived" || d.b.demo) { return ""; }
    function tr(fr, en) { return l === "en" ? en : fr; }
    var p = simulation && simulation.mp === d.mp ? simulation : null;
    var v = p && p.resultat, x = VNear.T[l], bloc = "";
    var bouton = p && p.attente ? x.calcul : p ? tr("Recalculer", "Recalculate") : tr("Simuler l’arrêt", "Simulate shutdown");
    var action = VB.on(simulerArret) + VB.btn(bouton, "eye", false, ' id="sim-arret"' + (p && p.attente ? " disabled" : ""));
    if (p && p.erreur) { bloc = VB.msg("warn", x.echec + esc(VB.refus(p.erreur, l))); }
    if (v) {
      var date = new Date(v.calculated_at);
      var instant = isNaN(date.getTime()) ? "—" : date.toLocaleString(tr("fr-FR", "en-GB"));
      var age = Math.round((Date.parse(v.calculated_at) - Date.parse(v.at)) / 1000);
      bloc = '<p class="mut">' + tr("Calcul du ", "Calculated on ") + esc(instant) +
        (isFinite(age) && age >= 0 ? tr(" · âge du relevé au calcul ", " · reading age at calculation ") + age + " s" : "") + "</p>";
      if (p.perime) {
        bloc += VB.msg("warn", tr("Prévision périmée. Recalculez avant d’intervenir.", "This estimate has expired. Recalculate before starting work."));
      } else {
        function nombre(cle, fr, en, info) { return kpi(tr(fr, en), VB.nb(v[cle], 0, l), "", info); }
        bloc += '<div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,210px),1fr));gap:10px">' +
          nombre("direct", "Accès directs", "Direct connections", tr("Perte de la source demandée", "Requested source lost")) +
          nombre("fallback", "NEAR avec repli", "NEAR with fallback", tr("Autre base autorisée", "Another permitted base")) +
          nombre("without_base", "NEAR sans solution", "NEAR without fallback", tr("Aucune autre base autorisée", "No other permitted base")) +
          nombre("unknown", "Effet indéterminé", "Unknown impact", tr("Position ou choix incertain", "Position or choice uncertain")) + "</div>";
        if (v.state !== "ok") {
          bloc += VB.msg("warn", v.truncated ? x.tronque : x.inconnu + (x.causes[v.cause] || x.echec));
        } else {
          if (v.faithful === false) { bloc += VB.msg("warn", x.infidele); }
          if (Number.isFinite(v.max_extra_km)) {
            bloc += "<p>" + tr("Allongement maximal estimé", "Estimated maximum increase") + " <strong>+" +
              VB.nb(v.max_extra_km, 1, l) + " km</strong> · " + x.km + " " + VB.nb(v.longest_km, 1, l) + " km</p>";
          }
          if (v.beyond_alert > 0) { bloc += VB.msg("warn", VB.nb(v.beyond_alert, 0, l) + " " + x.loin(v.beyond_alert, v.alert_km)); }
          bloc += "<p>" + tr("Une position de plus de ", "A position older than ") + VB.nb(v.position_max_age_s, 0, l) +
            tr(" s rend le repli incertain. Un changement de base ne garantit pas le maintien du fixe RTK.",
              " s makes fallback uncertain. A change of base may cause a loss of RTK fix.") + "</p>";
        }
      }
    }
    return VB.card("clock", tr("Préparer une maintenance", "Plan maintenance"), "",
      "<p>" + tr("Estimer les conséquences d’un arrêt de ", "Estimate the impact of shutting down ") + "<strong>" + esc(d.mp) +
      "</strong>" + tr(" sans modifier les connexions.", " without changing any connections.") + "</p>" + action +
      '<div id="impact-arret" aria-live="polite">' + bloc + "</div>", "c12");
  }
  function carteReglages(d, t) {
    var b = d.b, peut = DROITS[d.me.role] >= 2;
    var IC = { qc_enabled: VB.I.check, ppp_enabled: VB.I.pin, rtk_enabled: VB.I.antenna, ginan_enabled: VNear.IC.ssr, vpn_required: VB.I.hub };
    var reglage = function (cle) {
      var f = t.flags.filter(function (x) { return x[0] === cle; })[0], suiviLocal = cle === "qc_enabled" && b.origin === "local";
      var aide = suiviLocal ? f[3] : cle === "ginan_enabled" && b.ginan_id ? f[2] + " · " + b.ginan_id : f[2];
      return VNear.ligne({ id: "rg-" + cle, on: !!b[cle] || suiviLocal, gris: !peut || suiviLocal, icone: IC[cle], cl: cle === "ginan_enabled" ? "ssr" : "", nom: f[1], aide: esc(aide) }, lg());
    };
    var cases = '<h3 class="nr-grp">' + t.grpSert + "</h3>" + ligneNear(d, t, peut) +
      VNear.ligne({ id: "rg-vbs", on: !b.vbs_excluded, gris: !peut, icone: VNear.IC.vbs, cl: "vbs", nom: t.vbs, aide: t.vbsX }, lg()) + reglage("ginan_enabled") +
      '<h3 class="nr-grp">' + t.grpSuivi + "</h3>" + ["qc_enabled", "ppp_enabled", "rtk_enabled", "vpn_required"].map(reglage).join("");
    var decl = b.receiver && b.receiver.antenna ? b.receiver.antenna : "—";
    var formAnt = '<div class="fg fg2" style="margin-top:14px">' + VB.champ("rg-nom", t.nomAffiche, { valeur: b.identifier || "", auto: "off", aide: esc(t.nomAfficheAide(d.mp)) }) +
      VB.champ("rg-ant", t.antenne, { valeur: b.antenna_real || "", auto: "off", aide: esc(t.antenneAide(decl)) }) +
      VB.champ("rg-arp", t.hauteur, { valeur: num(b.arp_height_m) === null ? "" : String(b.arp_height_m), mode: "decimal", auto: "off" }) +
      VB.champ("rg-rep", t.repere, { options: t.reperes, valeur: b.ref_frame || "", aide: num(b.ref_epoch) === null ? "" : t.repereDate }) + "</div>" +
      (peut ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:12px">' + VB.on(enregistrerAntenne) + VB.btn(t.enregistrer, "check", true) + "</div>" : "");
    var etats = ["validation", "active", "degraded", "quarantine", "archived"].filter(function (s) { return etatPermis(d, s); });
    var formEtat = '<div class="fg fg2" style="margin-top:14px">' + VB.champ("rg-etat", t.etat, { options: etats.map(function (s) { return [s, t.etats[s]]; }), valeur: b.state }) + "</div>" +
      (peut ? '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:12px">' + VB.on(changerEtat) + VB.btn(t.changerEtat) +
        (b.origin === "local" ? VB.on(regenerer) + VB.btn(t.identifiants, "refresh") : "") + (b.state !== "archived" ? VB.on(archiver) + VB.btn(t.archiver, "stop") : "") + "</div>" : "");
    return VB.card("sliders", t.reglages, t.reglagesDroite, (peut ? "" : VB.msg("mut", t.lectureSeule)) + cases + formAnt + formEtat + (peut ? liaisonStation(d, t) : ""), "c7");
  }
  function carteEcef(d, t) {
    var b = d.b, peut = DROITS[d.me.role] >= 2;
    var v = function (k) { return num(b[k]) === null ? "" : String(b[k]); };
    // Point enregistré, sinon déduit comme dans le hub (mh_ppp_ref_point_of) : antenne nulle → centre de
    // phase L1, antenne réelle ou pas encore annoncée → ARP. Rien sans position enregistrée.
    var ant = String((b.receiver && b.receiver.antenna) || "").trim();
    var code = b.ref_point || (/^(ADVNULLANTENNA|NONE|UNKNOWN)(\s|$)/i.test(ant) ? "apc_l1" : "arp");
    var pt = num(b.ref_x) === null ? "" : t.levPoint[code === "apc_l1" ? "l1_pc" : code];
    return VB.card("pin", t.ecef, t.ecefDroite, '<div class="fg">' + VB.champ("rg-x", "X", { valeur: v("ref_x"), mode: "decimal", auto: "off" }) + VB.champ("rg-y", "Y", { valeur: v("ref_y"), mode: "decimal", auto: "off" }) +
      VB.champ("rg-z", "Z", { valeur: v("ref_z"), mode: "decimal", auto: "off", aide: (pt ? t.ecefPoint(pt, !b.ref_point) + " " : "") + (pt && b.ref_frame ? t.repere + (lg() === "en" ? ": " : " : ") + esc(b.ref_frame) + ". " : "") + t.ecefAide }) +
      VB.champ("rg-ep", t.ecefDate, { valeur: v("ref_epoch"), mode: "decimal", auto: "off", aide: t.ecefDateAide }) +
      VB.champ("rg-vit", t.ecefVit, { valeur: [v("ref_vx"), v("ref_vy"), v("ref_vz")].join(" ").trim(), auto: "off", aide: t.ecefVitAide }) + "</div>" +
      '<div id="rg-hors" hidden style="margin-top:12px">' + VB.msg("mut", t.ecefHors) + VB.caseACocher("rg-itrf", t.ecefHorsOui, false) + "</div>" +
      (peut ? '<div style="margin-top:12px">' + VB.on(enregistrerEcef) + VB.btn(t.enregistrer, "check", true) + "</div>" : ""), "c5");
  }
  function carteProprio(d, t) {
    var b = d.b, admin = d.me.role === "admin";
    var nom = b.owner_id === null || b.owner_id === undefined ? t.aucun : d.noms[b.owner_id] || "n° " + b.owner_id;
    var corps = admin && manque(d, "users") ? attente(t) : admin && d.users ? '<div class="fg">' + VB.champ("rg-proprio", t.proprietaire, { options: [["0", t.aucun]].concat(d.users.map(function (u) { return [String(u.id), esc(u.username)]; })),
      valeur: b.owner_id === null || b.owner_id === undefined ? "0" : String(b.owner_id) }) + '</div><div style="margin:12px 0">' + VB.on(enregistrerProprio) + VB.btn(t.enregistrer, "check", true) + "</div>"
      : VB.kv(t.proprietaire, esc(nom));
    corps += VB.kv(t.origine, esc(t.origines[b.origin] || b.origin)) + (b.origin === "remote" ? VB.kv(t.hote, esc((b.remote_host || "—") + (b.remote_port ? ":" + b.remote_port : ""))) : "") +
      VB.kv(t.vpn, esc(b.vpn_address || t.aucune)) + meteoBase(d, t);
    return VB.card("hub", t.proprio, "", corps, "c5");
  }
  // Météo de cette base : accord du propriétaire, lu à l'ouverture de l'onglet « Accès et droits » (GET
  // …/meteo/accord : une lecture pure, aucun appel à la source). Le propriétaire a l'interrupteur ; l'équipe
  // voit l'état en image, et un administrateur peut retirer un accord donné, jamais en donner un. Un hub sans
  // cette route (404) : rien n'est affiché. L'accord n'est proposé que pour Open-Meteo, que le dialogue nomme.
  // Source éteinte : la phrase ne parle que d'Open-Meteo. L'indice Kp (NOAA) et la comparaison EPN ont leur propre
  // interrupteur, que cette route ne lit pas : dire « aucun service météo » pourrait être faux.
  // Relu à chaque relecture de la fiche (propriétaire ou position changés entre-temps), redessiné s'il change.
  var MET = { mp: null, vue: null, doc: undefined, n: 0, enCours: false };
  function lireMeteo(d) {
    var n = ++MET.n;
    if (MET.mp !== d.mp) { MET.doc = undefined; }
    MET.mp = d.mp; MET.vue = d;
    if (d.b.origin !== "local") { return Promise.resolve(); }
    return CTX.outils.api("/api/v1/bases/" + encodeURIComponent(d.mp) + "/meteo/accord").catch(function (x) { return x && x.statut === 404 ? { absent: true } : null; })
      .then(function (r) {
        if (MET.n !== n) { return; }
        // Accord donné ou retiré, ici ou depuis un autre poste (les valeurs ont pu être lues avant l'accord) : les
        // valeurs déjà lues ne valent plus, l'onglet « Qualité » les relira.
        if (r && typeof r.enabled === "boolean" && ((MET.doc && MET.doc.enabled !== r.enabled) || (VAL.mp === d.mp && VAL.doc && VAL.doc.consent !== r.enabled))) { oublierValeurs(); }
        if (JSON.stringify(r) === JSON.stringify(MET.doc)) { return; }
        MET.doc = r; rendre();
      });
  }
  function retirerMeteo() {
    var t = T[lg()], d = CTX.d;
    if (MET.enCours) { return; }
    MET.enCours = true; rendre();
    CTX.outils.api("/api/v1/bases/" + encodeURIComponent(d.mp) + "/meteo/accord", { methode: "PUT", corps: { enabled: false } }).then(function () {
      VB.annonce("ok", t.meRetire);
    }, function (x) { VB.annonce("err", VB.refus(x, lg())); }).then(function () { MET.enCours = false; VB.fermerDialogue(); rendre(); return lireMeteo(CTX.d); });
  }
  function meteoBase(d, t) {
    var M = MET.mp === d.mp ? MET.doc : undefined, l = lg();
    var tete = '<div data-meteo-base><h3 style="margin:18px 0 6px;font-size:15px;font-weight:600">' + t.meT + "</h3>";
    var p = function (x) { return '<p style="margin:0 0 10px;font-size:13.5px;color:var(--ink2);line-height:1.5">' + x + "</p>"; };
    if (d.b.origin !== "local") { return tete + p(t.meDistante) + "</div>"; }
    if (M && M.absent) { return ""; }
    if (M === undefined) { return tete + p("…") + "</div>"; }
    if (!M) { return tete + VB.msg("mut", t.illisible) + "</div>"; }
    // Serveur inclus dans le hub : rien à décider. Un accord donné auparavant reste visible, et peut être retiré.
    var local = M.consent_required === false;
    if (local && M.enabled !== true) { return tete + p(M.available === true ? t.meLocale : t.meOff) + (M.available === true && !M.cell ? p(t.mePos) : "") + "</div>"; }
    var on = M.enabled === true, mienne = d.b.owner_id === d.me.id, offerte = M.available === true && M.source === "open-meteo";
    var c = offerte ? "" : p(M.available === true ? t.meAutre : t.meOff);
    if (local) { c = p(M.available === true ? t.meLocale : t.meOff) + p(t.meGarde); }
    if (!M.has_owner && !local) { c += p(t.meSans); }
    if (offerte && !M.cell) { c += p(t.mePos); }
    // Interrupteur du propriétaire : pour retirer, toujours ; pour donner, seulement si la météo est proposée et
    // que la case à montrer est connue.
    if (mienne && (on ? M.can_withdraw : M.can_give && offerte && M.cell)) {
      c += '<div style="display:flex;align-items:flex-start;gap:14px;margin:0 0 10px">' + VB.on(function () {
        if (on) { retirerMeteo(); } else { VB.accordMeteo(CTX.main, CTX.outils, [{ mp: d.mp, cell: M.cell }], M.grid_deg, function () { lireMeteo(CTX.d); }); }
      }) + '<button type="button" id="rg-meteo" class="interrupteur gd" role="switch" aria-checked="' + on + '" data-on="' + on + '" aria-labelledby="rg-meteo-l"' + (MET.enCours ? " disabled" : "") +
        ' style="border:0;padding:0;margin-top:2px"><span></span></button><span id="rg-meteo-l" style="font-size:14px;line-height:1.5">' + t.meJ + "</span></div>";
    } else if (M.has_owner || on) {
      c += '<div style="display:flex;align-items:center;gap:14px;flex-wrap:wrap;margin:0 0 10px"><span class="interrupteur" role="img" data-on="' + on + '" aria-label="' + esc(on ? t.meOui : t.meNon) + '"><span></span></span>' +
        '<span style="font-size:14px;line-height:1.5">' + (on ? t.meOui : t.meNon) + "</span></div>";
      if (on && M.can_withdraw) {
        c += '<div style="margin:0 0 10px">' + VB.on(function () { confirmer(t.meRetirerQ(d.mp), t.meRetirerX, t.meRetirer, retirerMeteo); }) + VB.btn(t.meRetirer, "", false, ' id="rg-meteo-retirer"') + "</div>";
      }
    }
    if (offerte && on && mienne && !(DROITS[d.me.role] >= 2)) { c += p(t.meReserve); }
    if (offerte && M.cell && !local) { c += VB.kv(on ? t.mePart : t.mePartirait, esc(VB.pointMeteo(M.cell, M.grid_deg, l))); }
    return tete + c + "</div>";
  }
  // Autres données (partie ajoutée de l'onglet « Accès et droits ») : levé absolu, délais
  // troposphériques et données RINEX de la base, lus à l'ouverture de l'onglet (…/surveys, …/tropo,
  // …/rinex) ; ciel et PPP sont sur leurs pages Vigie.
  // Durée utile donnée par le hub ; un levé d'avant « step_s » compte 30 s par solution.
  function dureeLeve(r) {
    if ("step_s" in r) { return r.hours; }
    return Number.isFinite(r.solutions) && Number.isFinite(r.hours) ?
      Math.min(r.hours, r.solutions * 30 / 3600) : r.hours;
  }

  function avertissementsLeve(r, avis) {
    // « warnings_text » : code et deux langues ; un levé plus ancien n'a que « warnings », en français.
    var liste = Array.isArray(r.warnings_text) ? r.warnings_text.map(function (x) { return x[lg()] || x.fr; }) : (r.warnings || []).slice(), h = dureeLeve(r), t = T[lg()];
    // Trop court pour être adopté : c'est le hub qui le dit (« too_short », docs/hub-c/adoption-leve.md).
    if ((avis.raisons || []).indexOf("too_short") >= 0) { liste.push(t.levEssai); }
    else if (Number.isFinite(h) && h < 23) { liste.push(t.levCourt); }
    return liste;
  }

  function qualiteLeve(r) {
    var en = lg() === "en";
    var nombre = function (v) { return Number.isFinite(v) ? v.toLocaleString(lg(), { maximumFractionDigits: 4 }) : "—"; };
    // Part d'époques fixées : montrée, jamais une raison de refuser (docs/hub-c/adoption-leve.md).
    var fixees = Number.isFinite(r.fixed) && Number.isFinite(r.solutions) ?
      nombre(r.fixed) + (en ? " of " : " sur ") + nombre(r.solutions) + (en ? " epochs fixed" : " époques fixées") : "";
    var solution = !en || !r.solution ? r.solution : /^fix/.test(r.solution) ? "fixed (mean of the fixed solutions)" : "float (final static estimate)";
    return [solution, fixees, (en ? "Usable duration " : "Durée utile ") + nombre(dureeLeve(r)) + " h",
      "σ E / N / U (m) " + (r.sigma_enu || [null, null, null]).map(nombre).join(" / "),
      [r.products, r.products_kind].filter(Boolean).join(" ")].filter(Boolean).join(" · ");
  }

  // Avis du hub sur l'adoption d'un levé (adoption_checks, docs/hub-c/adoption-leve.md) : la page ne le calcule
  // pas. Sans avis, le hub tranche à l'envoi.
  // `point` : l'avis de ce point s'il est jugé autrement que l'ARP (repère au sol d'une hauteur changée).
  function avisLeve(lev, id, point) {
    var a = (lev.adoption_checks || {})[id] || {};
    a = (a.points || {})[point] || a;
    return { verdict: a.verdict, raison: a[lg()] || "", raisons: a.reasons, conseil: a["advice_" + lg()] || "" };
  }
  // Levé calculé à montrer : le plus récent, et le dernier que le hub laisse adopter si ce n'est pas lui.
  function levesAMontrer(lev) {
    var faits = (lev.surveys || []).filter(function (x) { return x.status === "done" && x.result; });
    var v = function (x) { return avisLeve(lev, x.id).verdict; }, un = faits[0];
    if (!un || !v(un) || v(un) === "ok") { return faits.slice(0, 1); }
    var autre = faits.filter(function (x) { return v(x) === "ok"; })[0] ||
      (v(un) === "refused" ? faits.filter(function (x) { return v(x) === "confirm"; })[0] : null);
    return autre ? [un, autre] : [un];
  }
  function carteLeve(lev, fait, t, l, staff, p) {
    var c = VB.kv(esc(t.levN(fait.id)), fait.starts_at && fait.ends_at ? esc(t.levDates(VB.quand(fait.starts_at, l, true), VB.quand(fait.ends_at, l, true))) : "") +
      p(esc(qualiteLeve(fait.result)));
    var avis = avisLeve(lev, fait.id), dits = {};
    avertissementsLeve(fait.result, avis).forEach(function (a) { c += VB.msg("warn", esc(a)); });
    var fr = (lev.frame || "ETRF2000") === "ETRF2000" ? "etrf2000" : "itrf2020", r = fait.result[fr] || {}, positions = "";
    ["arp", "l1_pc", "marker"].forEach(function (k) {
      if (!r[k + "_llh"]) { return; }
      var a = avisLeve(lev, fait.id, k), x = a.verdict === "refused" ? t.levRefuseX(a.raison, a.conseil) : a.verdict === "confirm" ? t.levConfirmeX(a.raison) : "";
      if (x && !dits[x]) {
        dits[x] = true;
        c += VB.msg(a.verdict === "refused" ? "err" : "warn", esc((a.raison === avis.raison ? "" : t.levPoint[k] + " : ") + x));
      }
    });
    ["l1_pc", "arp", "marker"].forEach(function (k) {
      var v = r[k + "_llh"], a = avisLeve(lev, fait.id, k);
      if (!v) { return; }
      positions += VB.kv(esc(t.levPoint[k]), esc(VB.nb(v[0], 9, l) + " " + VB.nb(v[1], 9, l) + " " + VB.nb(v[2], 4, l)) +
        (staff ? " " + (a.verdict === "refused" ? VB.btn(t.levRefuse, "", false, " disabled")
          : VB.btn(a.verdict === "confirm" ? t.levAdopterConfirmer : t.levAdopter, "", false, ' data-lev-adopter="' + esc(String(fait.id)) + '" data-point="' + k + '"')) : ""));
    });
    return c + positions;
  }

  function carteAutres(d, t) {
    var A = CTX.aut && CTX.aut.mp === d.mp ? CTX.aut : null, staff = DROITS[d.me.role] >= 2, l = lg();
    var sous = function (titre) { return '<h3 style="margin:18px 0 6px;font-size:15px;font-weight:600">' + titre + "</h3>"; };
    var p = function (x) { return '<p style="margin:0 0 10px;font-size:13.5px;color:var(--ink2);line-height:1.5">' + x + "</p>"; };
    var c = sous(t.levT) + p(t.levX);
    if (!A) { c += p("…"); }
    else if (!A.lev) { c += VB.msg("mut", t.illisible); }
    else {
      var list = A.lev.surveys || [], actif = list.filter(function (x) { return ["recording", "waiting_products", "computing"].indexOf(x.status) >= 0; })[0];
      if (actif) {
        c += VB.kv(esc(t.levN(actif.id)), esc(t.levEtat[actif.status] || actif.status)) + (/disque presque plein/.test(actif.detail || "") ? VB.msg("err", t.levPlein) : "") +
          (staff ? '<div style="margin:10px 0">' + VB.btn(t.levAnnuler, "", false, ' data-lev-annuler="' + esc(String(actif.id)) + '"') + "</div>" : "");
      } else if (staff) {
        (A.lev.launch_checks || []).forEach(function (x) {
          c += VB.msg(x.verdict === "refused" ? "err" : "warn", esc((x.verdict === "refused" ? t.levAvantX : t.levAvantDouteux)(x[l] || x.fr)) +
            (x.code === "interval_not_supported" ? "" : " " + VB.btn(t.levVersAntenne, "", false, " data-lev-antenne")));
        });
        c += '<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin:6px 0 10px">' +
          '<p data-lev-mesures style="flex:1 1 100%;margin:0;font-size:13.5px;color:var(--ink2);line-height:1.5">' + t.levMesures(!!(A.rec && !A.rec.absent && !(A.rec.enabled && A.rec.hub_enabled))) + "</p>" +
          VB.champ("au-lev-h", t.levDuree, { options: [[24, t.levConseille(24)], [48, "48 h"], [6, t.levPourEssai(6)], [1, t.levPourEssai(1)]], valeur: 24 }) +
          VB.btn(t.levLancer, "arrow", true, " data-lev-lancer") + "</div>" + p(t.levDureeX);
      }
      levesAMontrer(A.lev).forEach(function (x, i) { c += (i ? p(t.levAutre) : "") + carteLeve(A.lev, x, t, l, staff, p); });
      c += list.length ? VB.kv(t.historique, esc(t.levHisto(list.length))) : p(t.levAucun);
    }
    c += carteAdoption(A, t, staff, l, sous, p);
    c += sous(t.troT);
    if (A && A.tro) {
      if (!A.tro.enabled) { c += p(t.troOff); }
      else if (!(A.tro.days || []).length) { c += p(t.troRien); }
      else {
        c += p(esc(t.troSite(A.tro.site || d.mp))) + VB.tableau([t.troJour, t.troEpoques, ""], A.tro.days.map(function (j) {
          return "<tr><td>" + esc(j.date) + '</td><td class="m">' + VB.nb(Number(j.epochs) || 0, 0, l) + "</td><td>" +
            VB.btn(t.telecharger, "", false, ' data-tro="' + esc(j.date) + '"') + "</td></tr>";
        }), 360);
      }
    } else if (A) { c += VB.msg("mut", t.illisible); }
    c += carteEpn(A, d, t, l, sous, p);
    var rec = blocEnregistrement(A, d, t, l, p);
    c += '<div data-rnx-bloc tabindex="-1">' + sous(t.rnxT) + p(t.rnxX) + rec.html + "</div>";
    if (rec.formulaire) { c += '<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin:6px 0 10px">' +
      VB.champ("au-rnx-d", t.rnxDebut, { type: "datetime-local", valeur: A && A.rnxDebut ? A.rnxDebut : "" }) +
      VB.champ("au-rnx-h", t.rnxHeures, { options: [[1, "1"], [2, "2"], [6, "6"], [24, "24"]], valeur: A && A.rnxH ? A.rnxH : 1 }) +
      VB.btn(t.rnxPreparer, "", true, " data-rnx") + "</div>"; }
    if (rec.formulaire && A && A.rnx) {
      var x = A.rnx;
      c += A.rnx.erreur ? VB.msg("err", esc(A.rnx.erreur)) : p(esc(t.rnxRecu(VB.nb(Number(x.epochs) || 0, 0, l), VB.nb(Number(x.expected_epochs) || 0, 0, l), VB.nb(Number(x.coverage_pct) || 0, 1, l)))) +
        (x.files ? '<div style="display:flex;gap:10px;flex-wrap:wrap">' + VB.btn(t.rnxObs + " · " + esc(x.files.obs.name), "", false, ' data-rnx-dl="obs"') +
          VB.btn(t.rnxNav + " · " + esc(x.files.nav.name), "", false, ' data-rnx-dl="nav"') + "</div>" : "");
    }
    c += sous(t.voirAussi) + '<p style="margin:0;display:flex;gap:16px;flex-wrap:wrap;font-size:14px"><a href="signal.html" style="color:var(--ink)">' + t.voirSignal +
      '</a><a href="positions.html#ppp-bases" style="color:var(--ink)">' + t.voirPpp + "</a></p>";
    return VB.card("list", t.autres, t.autresDroite, c, "c12");
  }
  function placeDisque(o, l) {
    var u = l === "en" ? ["kB", "MB", "GB", "TB"] : ["ko", "Mo", "Go", "To"], k = 0, v = Number(o) / 1000;
    while (v >= 1000 && k < 3) { v /= 1000; k++; }
    return VB.nb(v, v < 10 ? 1 : 0, l) + " " + u[k];
  }
  // Enregistrement des mesures (route propre au hub C, GET et PUT /api/v1/bases/{mp}/recording) : son
  // état, son interrupteur et la place prise. Rend aussi si le formulaire RINEX a une raison d'être :
  // pas pour une base arrêtée, ni sur un hub arrêté où rien n'est gardé.
  function blocEnregistrement(A, d, t, l, p) {
    var R = A && A.rec, admin = d.me.role === "admin";
    if (!A || !A.lu) { return { html: p("…"), formulaire: false }; }
    if (R && R.absent) { return d.b.origin === "local" ? { html: "", formulaire: true } : { html: p(t.recLocales), formulaire: false }; }
    if (!R) { return { html: VB.msg("mut", t.illisible), formulaire: true }; }
    var u = R.usage || {}, leves = Number(u.survey_bytes) || 0, tout = Number(u.bytes) || 0, octets = tout - leves, cours = (R.surveys_running || []).length, avis = "", jours = R.days || [], j = function (x) { return dateLongue(x + "T12:00:00", l); };
    var c = VNear.ligne({ id: "rg-rec", on: R.enabled, gris: !admin, icone: VB.I.down, nom: t.recNom,
      aide: t.recAide + (R.hub_enabled ? "" : " " + t.recSansEffet) + (admin ? "" : " " + t.recSeulAdmin) }, l);
    if (R.suspended) { avis += VB.msg("err", t.recSusp[R.suspended]); }
    if (!R.enabled) { avis += VB.msg("warn", t.recArretBase(cours)); }
    if (!R.hub_enabled) {
      avis += VB.msg("warn", t.recArretHub + (cours && R.enabled ? " " + t.recLeveCours : "") + " " + (admin ? '<a href="systeme-donnees.html#enregistrement" style="color:inherit;font-weight:600;text-decoration:underline">' + t.recOuvrir + "</a>" : t.recDemander));
    }
    if (avis) { c += '<div class="nr-avis" style="margin:12px 0">' + avis + "</div>"; }
    var texte = octets ? t.recGardees(j(u.first_day), j(u.last_day), placeDisque(octets, l)) + (u.bytes_per_day ? t.recParJour(placeDisque(u.bytes_per_day, l)) : "") +
      (R.enabled && !R.hub_enabled ? t.recReste : "") + (R.kept_days > 0 ? t.recDate(R.kept_days) : t.recSansDate) : R.usage ? t.recRien : t.illisible;
    if (leves) { texte += t.recLeves(placeDisque(leves, l)); }
    c += '<div style="margin-top:10px">' + p(esc(texte)) + "</div>";
    if (octets) {
      c += '<details style="margin:0 0 10px"><summary>' + t.recPlaceJour + "</summary>" + VB.tableau([t.recJour, t.recPlace], jours.slice().reverse().map(function (x) {
        return "<tr><td>" + esc(x.day) + '</td><td class="m">' + placeDisque(x.bytes, l) + "</td></tr>";
      }), 240) + "</details>";
    }
    if (tout) {
      if (admin) { c += '<div style="margin:0 0 12px">' + VB.btn(t.recEffacer, "", false, " data-rec-effacer") + "</div>"; }
    }
    return { html: c, formulaire: R.enabled && (R.hub_enabled || octets > 0) };
  }
  function brancherEnregistrement(main, d) {
    var t = T[lg()], A = CTX.aut && CTX.aut.mp === d.mp ? CTX.aut : null, api = CTX.outils.api, l = lg();
    var sw = main.querySelector("#rg-rec"), eff = main.querySelector("[data-rec-effacer]");
    var relire = function () { return lire(api, "/api/v1/bases/" + encodeURIComponent(d.mp) + "/recording").then(function (r) { A.rec = r; A.rnx = null; rendre(); }); };
    var refus = function (x) { VB.fermerDialogue(); VB.annonce("err", VB.refus(x, l)); rendre(); };
    if (!A || !A.rec || d.me.role !== "admin") { return; }
    if (sw) {
      sw.addEventListener("change", function () {
        var on = sw.checked, poser = function () {
          sw.disabled = true;
          api("/api/v1/bases/" + encodeURIComponent(d.mp) + "/recording", { methode: "PUT", corps: { enabled: on } }).then(function (r) {
            A.rec = r; A.rnx = null; VB.fermerDialogue(); VB.annonce("ok", t.recFait(d.mp, on)); rendre();
          }, refus);
        };
        if (on) { poser(); return; }
        sw.checked = true;
        confirmer(t.recArreterQ(d.mp), t.recArreterX + ((A.rec.surveys_running || []).length ? " " + t.recLeveCours : "") + (A.rec.usage && A.rec.usage.bytes ? t.recArreterDate : ""), t.recArreter, poser, true);
      });
    }
    if (eff) {
      eff.addEventListener("click", function () {
        confirmer(t.recEffacerQ(d.mp), t.recEffacerX(placeDisque(A.rec.usage.bytes, l)) + ((A.rec.surveys_running || []).length ? t.recEffacerCours : ""), t.recEffacer, function () {
          api("/api/v1/bases-recording/erase", { methode: "POST", corps: { mountpoint: d.mp } }).then(function (r) {
            VB.fermerDialogue(); VB.annonce("ok", t.recEfface(placeDisque(r.erased_bytes, l), (r.surveys_kept || []).length)); return relire();
          }, function (x) { refus(x && x.code === "mfa_enrolment_required" ? { message: t.recMfa } : x); });
        }, true);
      });
    }
  }

  // Adoption de la moyenne PPP (route propre au hub C) : état honnête de la dernière adoption,
  // « enregistrée, diffusion en attente » tant que le hub n'a pas relu la nouvelle 1005 sur le flux
  // de chaque relais (docs/hub-c/adoption-ppp.md).
  function utc(iso) {
    var d = iso ? new Date(iso) : null;
    return d && !isNaN(d.getTime()) ? d.toISOString().slice(0, 16).replace("T", " ") + " UTC" : "—";
  }
  function carteAdoption(A, t, staff, l, sous, p) {
    var c = sous(t.adT) + p(t.adX);
    if (!A) { return c + p("…"); }
    if (!A.adop) { return c + VB.msg("mut", t.illisible); }
    var list = A.adop.adoptions || [], f = list[0];
    if (!f) { c += p(t.adAucune); }
    else {
      var ok = f.etat === "diffusee_verifiee" || f.etat === "aucun_relais";
      c += VB.kv(esc(t.adDerniere), esc(t.adN(f.id) + " · " + utc(f.enregistree_a))) +
        VB.msg(ok ? "ok" : f.etat === "remplacee" ? "mut" : "warn", esc(t.adEtat[f.etat] || f.etat)) +
        VB.kv("ECEF", esc((f.ecef || []).map(function (v) { return VB.nb(v, 3, l); }).join(" "))) +
        VB.kv(esc(t.adSolutions(f.n, f.min_n)), esc(f.auteur ? t.adPar + " " + f.auteur.nom : ""));
      if (f.etat === "diffusee_verifiee") { c += VB.kv(t.adVerifiee, esc(utc(f.verifiee_a))); }
      else if (f.controle_a) { c += VB.kv(t.adControle, esc(utc(f.controle_a))); }
      if (f.etat === "diffusion_en_attente" && f.detail) { c += VB.kv(t.adCause, esc(f.detail)); }
      if (f.sourcetable) { c += VB.kv(t.adSourcetable, esc(f.sourcetable)); }
    }
    if (staff) {
      c += p(esc(t.adMin(A.adop.min_n_serveur))) + '<div style="margin:6px 0 10px">' + VB.btn(t.adAdopter, "check", false, " data-ad-adopter") + "</div>";
    }
    return c;
  }
  // Comparaison avec une station EPN (routes propres au hub C : GET et PUT /api/v1/bases/{mp}/tropo/epn,
  // POST …/tropo/epn/check). Éteinte d'origine : le bloc dit alors où un administrateur l'allume. Lue par
  // l'équipe du hub seulement ; station et contrôle réservés à l'administrateur. Aucun verdict : les
  // écarts sont montrés tels que le hub les rend. Un hub sans ces routes (404) : le bloc n'est pas affiché.
  // Contrôle en cours, saisies et refus : gardés à part de CTX.aut, que lireAutres() recrée (levé lancé ou
  // annulé, moyenne PPP adoptée). Changer de base recharge la page : un seul état suffit. « maj » est la
  // dernière réponse d'une écriture : une lecture partie avant elle ne la recouvre pas.
  var EPN = { enCours: false, saisie: undefined, jour: "", erreur: null, n: 0, maj: null };
  function majEpn(d, maj) {
    EPN.n++; EPN.maj = maj;
    if (CTX.aut && CTX.aut.mp === d.mp && CTX.aut.epn) { Object.assign(CTX.aut.epn, maj); }
  }
  function hierUtc() { return new Date(Date.now() - 864e5).toISOString().slice(0, 10); }
  function carteEpn(A, d, t, l, sous, p) {
    if (!(DROITS[d.me.role] >= 2) || (A && A.epn && A.epn.absent)) { return ""; }
    var admin = d.me.role === "admin", E = A && A.epn;
    var c = '<div data-epn>' + sous(t.epnT) + p(t.epnX);
    if (!A || !A.lu) { return c + p("…") + "</div>"; }
    if (!E) { return c + VB.msg("mut", t.illisible) + "</div>"; }
    if (!E.enabled) {
      return c + p(t.epnOff + (E.url_set ? "" : " " + t.epnSansAdresse)) + '<p style="margin:0 0 10px;font-size:14px"><a href="meteo.html#troposphere" style="color:var(--ink);font-weight:600">' + t.epnOuvrir + "</a></p>" +
        (admin ? "" : p(t.epnSeulAdmin)) + "</div>";
    }
    var st = typeof E.station === "string" ? E.station : "";
    c += VB.kv(t.epnStation, st ? esc(st) : t.epnAucune);
    if (admin) {
      c += '<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin:6px 0 10px">' +
        VB.champ("au-epn-st", t.epnCode, { valeur: EPN.saisie === undefined ? st : EPN.saisie, aide: t.epnCodeAide }) + VB.btn(t.epnChoisir, "", false, " data-epn-station" + (EPN.enCours ? " disabled" : "")) + "</div>";
      c += st ? '<div style="display:flex;gap:10px;flex-wrap:wrap;align-items:flex-end;margin:6px 0 10px">' +
        VB.champ("au-epn-d", t.epnJour, { type: "date", valeur: EPN.jour || hierUtc(), aide: t.epnJourAide }) +
        VB.btn(EPN.enCours ? t.epnEnCours : t.epnControler, "", true, " data-epn-controler" + (EPN.enCours ? " disabled" : "")) + "</div>" : p(t.epnChoisirD);
    } else { c += p(t.epnSeulAdmin); }
    if (EPN.erreur) { c += VB.msg("err", esc(EPN.erreur)); }
    c += sous(t.epnDernier);
    var r = E.last;
    if (!r || typeof r !== "object") { return c + p(t.epnJamais) + "</div>"; }
    var n1 = function (v, dec) { return num(v) === null ? "—" : VB.nb(Number(v), dec, l); };
    var ligne = function (nom, s) {
      return "<tr><td>" + nom + "</td>" + ["mean_mm", "std_mm", "min_mm", "max_mm", "rms_mm"].map(function (k) { return '<td class="m">' + n1(s[k], 1) + "</td>"; }).join("") + "</tr>";
    };
    c += VB.kv(t.epnJourCompare, esc(String(r.date || "—"))) + VB.kv(t.epnStation, esc(String(r.station || "—"))) + VB.kv(t.epnLe, esc(utc(r.fetched_at))) +
      VB.kv(t.epnDistance, n1(r.distance_km, 1) + " km") + VB.kv(t.epnDh, n1(r.height_diff_m, 1) + " m") +
      VB.kv(t.epnEpoques, r.raw ? n1(r.raw.n, 0) : "0") + (Number(r.without_base) > 0 ? VB.kv(t.epnSansBase, n1(r.without_base, 0)) : "");
    if (r.raw) { c += VB.tableau(t.epnCols, [ligne(t.epnBrut, r.raw)].concat(r.reduced ? [ligne(t.epnReduit, r.reduced)] : []), 520); }
    return c + p(t.epnNote) + "</div>";
  }
  // Message d'un refus du contrôle : celui du hub, où « produit » est dit « fichier » (le mot « produit »
  // n'est pas employé dans ces pages).
  function refusEpn(x) { return VB.refus(x, lg()).replace(/\bproduit\b/g, "fichier"); }
  function lireAutres(d) {
    var e = encodeURIComponent(d.mp), api = CTX.outils.api, A = { mp: d.mp, lev: null, tro: null, rnx: null, adop: null, epn: null, rec: null };
    var l = function (ch) { return api(ch).catch(function () { return null; }); };
    // EPN : l'équipe seulement (le propriétaire n'y a pas droit) ; 404 = hub sans cette route, bloc absent.
    var epn = DROITS[d.me.role] >= 2 ? api("/api/v1/bases/" + e + "/tropo/epn").catch(function (x) { return x && x.statut === 404 ? { absent: true } : null; }) : Promise.resolve({ absent: true });
    var n = EPN.n;
    CTX.aut = A;
    return Promise.all([l("/api/v1/bases/" + e + "/surveys"), l("/api/v1/bases/" + e + "/tropo"), l("/api/v1/ppp/bases/" + e + "/adoption"), epn,
      api("/api/v1/bases/" + e + "/recording").catch(function (x) { return x && x.statut === 404 ? { absent: true } : null; })]).then(function (r) {
      A.lev = r[0]; A.tro = r[1]; A.adop = r[2]; A.epn = r[3]; A.rec = r[4]; A.lu = true;
      if (A.epn && EPN.n !== n) { Object.assign(A.epn, EPN.maj); }
      rendre();
    });
  }
  // Clé d'idempotence tirée une fois par génération affichée : un double clic ou un nouvel essai après
  // une coupure rejoue la même demande (même adoption) ; la génération attendue refuse (409) une
  // adoption faite entre-temps par un autre.
  function cleAdoption(A) {
    if (!A.cle || A.cleGen !== A.adop.generation) {
      A.cleGen = A.adop.generation;
      A.cle = window.crypto && window.crypto.randomUUID ? window.crypto.randomUUID()
        : "vigie-" + Date.now().toString(36) + "-" + Math.random().toString(36).slice(2, 12);
    }
    return A.cle;
  }
  function fichier(chemin, nom) {
    return fetch(chemin, { credentials: "same-origin", cache: "no-store" }).then(function (r) {
      if (!r.ok) {
        // La raison donnée par le hub ; sans elle, le code HTTP.
        return r.json().catch(function () { return null; }).then(function (j) { throw new Error((j && j.error) || "HTTP " + r.status); });
      }
      return r.blob();
    }).then(function (b) {
      var a = document.createElement("a");
      a.href = URL.createObjectURL(b); a.download = nom;
      document.body.appendChild(a); a.click();
      setTimeout(function () { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
    });
  }
  function brancherAutres(main, d) {
    var t = T[lg()], e = encodeURIComponent(d.mp), api = CTX.outils.api;
    var refus = function (x) { VB.annonce("err", VB.refus(x, lg())); };
    var q = function (s) { return main.querySelector(s); };
    var b;
    if ((b = q("[data-lev-lancer]"))) {
      b.addEventListener("click", function () {
        var h = Number((q("#au-lev-h") || {}).value) || 24;
        var bloque = ((CTX.aut && CTX.aut.lev && CTX.aut.lev.launch_checks) || []).filter(function (x) { return x.verdict === "refused"; })[0];
        if (bloque && !window.confirm(t.levLancerQ(bloque[lg()] || bloque.fr))) { return; }
        api("/api/v1/bases/" + e + "/surveys", { methode: "POST", corps: { hours: h } }).then(function () { VB.annonce("ok", t.levLance(h) + (h < 12 ? " " + t.levLanceEssai : "")); lireAutres(d); }, refus);
      });
    }
    main.querySelectorAll("[data-lev-antenne]").forEach(function (x) {
      x.addEventListener("click", function () { var a = q("#rg-ant"); if (a) { a.scrollIntoView({ block: "center" }); a.focus(); } });
    });
    if ((b = q("[data-lev-annuler]"))) {
      b.addEventListener("click", function () {
        var id = b.getAttribute("data-lev-annuler");
        if (!window.confirm(t.levAnnulerQ(id))) { return; }
        api("/api/v1/surveys/" + encodeURIComponent(id) + "/cancel", { methode: "POST" }).then(function () { VB.annonce("ok", t.levAnnule); lireAutres(d); }, refus);
      });
    }
    if ((b = q("[data-ad-adopter]"))) {
      b.addEventListener("click", function () {
        var A = CTX.aut;
        if (!A || !A.adop || A.mp !== d.mp || b.disabled) { return; }
        b.disabled = true;
        // La moyenne montrée part avec la demande : le hub refuse si elle a changé, si la solution n'est pas
        // fixe, est arrêtée ou a plus de 10 minutes.
        api("/api/v1/ppp/bases/" + e).then(function (sol) {
          b.disabled = false;
          var m = [sol.mean_x, sol.mean_y, sol.mean_z];
          if (!m.every(Number.isFinite)) { VB.annonce("err", t.adSansMoyenne); return; }
          var ec = Vigie.ecartPPP(sol), cm = function (v) { return VB.nb(100 * v, 1, lg()); };
          if (!window.confirm(t.adAdopterQ(d.mp) + "\n\n" + t.adEcart(sol.mean_n, ec && cm(ec.plan), ec && cm(ec.haut)))) { return; }
          return api("/api/v1/ppp/bases/" + e + "/adopt?expected_generation=" + encodeURIComponent(String(A.adop.generation)) +
            "&expected_x=" + encodeURIComponent(m[0]) + "&expected_y=" + encodeURIComponent(m[1]) + "&expected_z=" + encodeURIComponent(m[2]),
          { methode: "POST", entetes: { "Idempotency-Key": cleAdoption(A) } })
            .then(function (r) { VB.annonce("ok", r && r.deja_en_vigueur ? t.adDeja : t.adEnregistree); A.cle = null; lireAutres(d); });
        }).catch(function (x) { b.disabled = false; refus(x); lireAutres(d); });
      });
    }
    main.querySelectorAll("[data-lev-adopter]").forEach(function (x) {
      x.addEventListener("click", function () {
        var k = x.getAttribute("data-point");
        var id = x.getAttribute("data-lev-adopter");
        var leve = CTX.aut.lev.surveys.find(function (s) { return String(s.id) === id && s.status === "done"; });
        if (!leve || !leve.result) { return; }
        var avis = avisLeve(CTX.aut.lev, id, k), corps = { point: k };
        var resume = [qualiteLeve(leve.result)].concat(avertissementsLeve(leve.result, avis)).join("\n");
        if (!window.confirm(resume + "\n\n" + t.levAdopterQ(t.levPoint[k] || k, k === "marker"))) { return; }
        // Levé douteux : accord demandé à part. Le hub l'exige aussi, et refuse seul un levé inutilisable.
        // La réponse part avec ce qui a été montré : le hub refuse si le levé a été recalculé ou jugé autrement depuis.
        if (leve.computed_at) { corps.expected_computed_at = leve.computed_at; }
        if (avis.raisons) { corps.expected_reasons = avis.raisons; }
        if (CTX.aut.lev.frame) { corps.expected_frame = CTX.aut.lev.frame; }
        if (avis.verdict === "confirm") {
          if (!window.confirm(t.levConfirmeQ(avis.raison))) { return; }
          corps.confirm = true;
        }
        api("/api/v1/surveys/" + encodeURIComponent(id) + "/adopt", { methode: "POST", corps: corps })
          .then(function () { VB.annonce("ok", t.levAdopte); CTX.outils.rafraichir(); }, function (e) {
            // Levé changé depuis l'affichage (survey_changed) : le bloc relu montre la nouvelle position et ses raisons.
            if (lg() === "en" && e && e.corps && e.corps.error_en) { e.message = e.corps.error_en; }
            refus(e); lireAutres(d);
          });
      });
    });
    main.querySelectorAll("[data-tro]").forEach(function (x) {
      x.addEventListener("click", function () {
        var j = x.getAttribute("data-tro");
        fichier("/api/v1/bases/" + e + "/tropo/sinex-tro?date=" + encodeURIComponent(j), d.mp + "-" + j + ".TRO").catch(refus);
      });
    });
    // Comparaison EPN : la saisie est gardée d'un rendu à l'autre ; un contrôle en cours n'en lance pas un
    // second, et la station ne se change pas pendant ce temps (le résultat serait celui de l'ancienne).
    var A = CTX.aut && CTX.aut.mp === d.mp ? CTX.aut : null, R_EPN = "/api/v1/bases/" + e + "/tropo/epn";
    if (A && (b = q("#au-epn-st"))) { b.addEventListener("input", function () { EPN.saisie = q("#au-epn-st").value; }); }
    if (A && (b = q("#au-epn-d"))) { b.addEventListener("input", function () { EPN.jour = q("#au-epn-d").value; }); }
    if (A && (b = q("[data-epn-station]"))) {
      b.addEventListener("click", function () {
        var v = ((q("#au-epn-st") || {}).value || "").trim().toUpperCase();
        if (EPN.enCours) { return; }
        if (v && !/^([A-Z0-9]{4}|[A-Z0-9]{9})$/.test(v)) { VB.annonce("err", t.epnCodeForme); return; }
        api(R_EPN, { methode: "PUT", corps: { station: v || null } }).then(function (r) {
          majEpn(d, r || {}); EPN.saisie = undefined; EPN.erreur = null; VB.annonce("ok", t.epnChoisie(v)); rendre();
        }, refus);
      });
    }
    if (A && (b = q("[data-epn-controler]"))) {
      b.addEventListener("click", function () {
        var j = (q("#au-epn-d") || {}).value || "";
        if (EPN.enCours) { return; }
        if (!/^\d{4}-\d{2}-\d{2}$/.test(j)) { VB.annonce("err", t.epnJourForme); return; }
        EPN.enCours = true; EPN.jour = j; EPN.erreur = null; rendre();
        api(R_EPN + "/check?date=" + encodeURIComponent(j), { methode: "POST" }).then(function (r) {
          EPN.enCours = false;
          if (r) { majEpn(d, { last: r }); }
          VB.annonce("ok", t.epnFait(r && r.raw ? Number(r.raw.n) || 0 : 0)); rendre();
        }, function (x) { EPN.enCours = false; EPN.erreur = refusEpn(x); rendre(); });
      });
    }
    var rq = function () {
      var v = (q("#au-rnx-d") || {}).value || "", h = Number((q("#au-rnx-h") || {}).value) || 1;
      var de = new Date(v + ":00Z");
      if (!v || isNaN(de.getTime())) { return null; }
      CTX.aut.rnxDebut = v; CTX.aut.rnxH = h;
      var fin = new Date(de.getTime() + h * 3600e3), iso = function (x) { return x.toISOString().replace(".000", ""); };
      return "from_utc=" + encodeURIComponent(iso(de)) + "&to_utc=" + encodeURIComponent(iso(fin));
    };
    if ((b = q("[data-rnx]"))) {
      b.addEventListener("click", function () {
        var s = rq();
        if (!s) { VB.annonce("err", lg() === "en" ? "Invalid start date." : "Date de début invalide."); return; }
        CTX.aut.rnxQ = s;
        api("/api/v1/bases/" + e + "/rinex?" + s + "&kind=receipt").then(function (r) { CTX.aut.rnx = r || {}; rendre(); },
          function (x) { CTX.aut.rnx = { erreur: VB.refus(x, lg()) }; rendre(); });
      });
    }
    main.querySelectorAll("[data-rnx-dl]").forEach(function (x) {
      x.addEventListener("click", function () {
        var k = x.getAttribute("data-rnx-dl"), f = CTX.aut.rnx && CTX.aut.rnx.files && CTX.aut.rnx.files[k];
        if (!f || !CTX.aut.rnxQ) { return; }
        fichier("/api/v1/bases/" + e + "/rinex?" + CTX.aut.rnxQ + "&kind=" + k, f.name).catch(refus);
      });
    });
  }

  // ---- actions
  function patch(corps, msgOk) {
    return CTX.outils.api("/api/v1/bases/" + encodeURIComponent(CTX.d.mp), { methode: "PATCH", corps: corps }).then(function (r) {
      // Enregistré n'est pas appliqué : le caster n'a pas toujours repris sa table.
      var attend = !!r && r.caster_reloaded === false;
      VB.annonce(attend ? "warn" : "ok", (msgOk || T[lg()].enregistre) + (attend ? " " + T[lg()].pasApplique : ""));
      CTX.outils.rafraichir();
    }, function (e) { VB.annonce("err", VB.refus(e, lg())); throw e; });
  }
  function valeur(id) { var el = CTX.main.querySelector("#" + id); return el ? el.value.trim() : ""; }
  function modifierNom() {
    var t = T[lg()], mp = CTX.d.mp;
    var dlg = VB.dialogue(CTX.main, esc(t.nomModifier), "<p>" + esc(t.nomX(mp)) + '</p><div id="nm-msg"></div><div class="fg" style="margin-top:14px">' +
      VB.champ("nm-nom", t.nomAffiche, { valeur: CTX.d.b.identifier || "", auto: "off", aide: esc(t.nomAfficheAide(mp)) }) + "</div>",
      VB.btn(t.annuler, "", false, " data-fermer") + VB.btn(t.enregistrer, "check", true, " data-ok"));
    dlg.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
    dlg.querySelector("[data-ok]").addEventListener("click", function (ev) {
      var nom = dlg.querySelector("#nm-nom").value.trim(), b = ev.currentTarget;
      if (Array.from(nom).length > 100) { dlg.querySelector("#nm-msg").innerHTML = VB.msg("err", t.nomLong); return; }
      b.disabled = true;
      patch({ identifier: nom }).then(VB.fermerDialogue, function (e) { b.disabled = false; dlg.querySelector("#nm-msg").innerHTML = VB.msg("err", esc(VB.refus(e, lg()))); });
    });
  }
  function enregistrerAntenne() {
    var t = T[lg()], h = valeur("rg-arp").replace(",", ".");
    if (h !== "" && !(isFinite(Number(h)) && Number(h) >= 0 && Number(h) <= 100)) { VB.annonce("err", t.hauteurFausse); return; }
    patch({ identifier: valeur("rg-nom"), antenna_real: valeur("rg-ant"), arp_height_m: h === "" ? null : Number(h), ref_frame: valeur("rg-rep") }).catch(function () {});
  }
  // Hors du domaine de l'ETRS89 (rectangle large autour de l'Europe, de l'Islande à l'Oural) : l'ETRF2000 suit la
  // plaque eurasienne, pas le sol d'ailleurs. Rien n'est jamais choisi à la place de l'opérateur.
  function horsEurope(c) {
    var r = Math.hypot(c[0], c[1], c[2]), h = Math.hypot(c[0], c[1]);
    if (!c.every(isFinite) || r < 6.3e6 || r > 6.4e6) { return false; }
    var lat = Math.atan2(c[2], h * (1 - 0.00669438)) * 180 / Math.PI, lon = Math.atan2(c[1], c[0]) * 180 / Math.PI;
    return lat < 34 || lat > 72 || lon < -25 || lon > 45;
  }
  function ecefSaisi() { return ["rg-x", "rg-y", "rg-z"].map(function (id) { var v = valeur(id).replace(",", "."); return v === "" ? NaN : Number(v); }); }
  function suivreEcef(main, b) {
    var hors = main.querySelector("#rg-hors"), champs = ["#rg-x", "#rg-y", "#rg-z"].map(function (s) { return main.querySelector(s); });
    if (!hors) { return; }
    var maj = function () {
      hors.hidden = b.ref_frame === "ITRF2020" || !horsEurope(ecefSaisi());
      if (hors.hidden) { main.querySelector("#rg-itrf").checked = false; }
    };
    champs.forEach(function (el) {
      el.addEventListener("input", function () {
        maj();
        // Position changée : l'ancienne date et l'ancienne vitesse ne valent plus (le hub les efface aussi).
        if (champs.some(function (x) { return x.value !== x.defaultValue; })) {
          ["#rg-ep", "#rg-vit"].forEach(function (s) { var x = main.querySelector(s); if (x.value === x.defaultValue) { x.value = ""; } });
        }
      });
    });
    maj();
  }
  function enregistrerEcef() {
    var t = T[lg()], c = ecefSaisi();
    var r = Math.hypot(c[0], c[1], c[2]);
    if (!c.every(isFinite) || r < 6.3e6 || r > 6.4e6) { VB.annonce("err", t.ecefFaux); return; }
    var corps = { ref_x: c[0], ref_y: c[1], ref_z: c[2] }, ep = valeur("rg-ep").replace(",", "."), vit = valeur("rg-vit").replace(/,/g, ".").replace(/\u2212/g, "-");
    var n = vit === "" ? [] : vit.split(/[\s;]+/).map(Number);
    if (!isFinite(Number(ep)) || (vit !== "" && (ep === "" || n.length !== 3 || !n.every(isFinite)))) { VB.annonce("err", t.ecefVitFausse); return; }
    if (ep !== "" || num(CTX.d.b.ref_epoch) !== null) { corps.ref_epoch = Number(ep); }
    if (n.length) { corps.ref_vx = n[0]; corps.ref_vy = n[1]; corps.ref_vz = n[2]; }
    if (CTX.main.querySelector("#rg-itrf").checked) { corps.ref_frame = "ITRF2020"; }
    patch(corps).catch(function () {});
  }
  function enregistrerProprio() { patch({ owner_id: Number(valeur("rg-proprio")) || 0 }).catch(function () {}); }
  function confirmer(titre, texte, ok, faire, coupe) {
    var t = T[lg()];
    var dlg = VB.dialogue(CTX.main, esc(titre), "<p>" + esc(texte) + "</p>", VB.btn(t.annuler, "", false, " data-fermer") + VB.btn(ok, "check", true, coupe ? " data-ok data-coupure" : " data-ok"));
    dlg.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
    dlg.querySelector("[data-ok]").addEventListener("click", function (ev) { ev.currentTarget.disabled = true; faire(); });
  }
  function poserEtat(etat) {
    var t = T[lg()], mp = CTX.d.mp;
    CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp) + "/state", { methode: "POST", corps: { state: etat } }).then(function () {
      VB.fermerDialogue(); VB.annonce("ok", t.etatFait(mp, t.etats[etat])); CTX.outils.rafraichir();
    }, function (e) { VB.fermerDialogue(); VB.annonce("err", VB.refus(e, lg())); });
  }
  function changerEtat() {
    var t = T[lg()], etat = valeur("rg-etat"), mp = CTX.d.mp;
    if (etat === "quarantine" || etat === "archived") { confirmer(t.changerEtat + " ?", t.etatConfirmeX(mp, t.etats[etat]), t.changerEtat, function () { poserEtat(etat); }, true); } else { poserEtat(etat); }
  }
  // État que rend la remise en service (resume_state du hub C : état d'avant la pause, ou
  // « validation » pour une base jamais validée). Inconnu (évènements illisibles) : « active », que le
  // hub refuse (409) si la base n'a jamais été validée.
  function reprise(d) { return d.ev && typeof d.ev.resume_state === "string" ? d.ev.resume_state : "active"; }
  // Passages que le hub accepte (bases_validation.h) : une base jamais validée ne passe « active »
  // que par la validation (depuis « À valider ») et jamais « dégradée ».
  function etatPermis(d, s) {
    var cur = d.b.state, validee = cur === "active" || cur === "degraded" || ((cur === "quarantine" || cur === "archived") && reprise(d) !== "validation");
    return s === cur || validee || (s !== "active" && s !== "degraded") || (cur === "validation" && s === "active");
  }
  function pause() {
    var t = T[lg()], mp = CTX.d.mp, r = reprise(CTX.d);
    if (CTX.d.b.state !== "quarantine") { confirmer(t.pauseT(mp), t.pauseX, t.pause, function () { poserEtat("quarantine"); }, true); } else if (r === "validation") { confirmer(t.revaliderT(mp), t.revaliderX, t.revalider, function () { poserEtat("validation"); }); } else { confirmer(t.reprendreT(mp), t.reprendreX(t.etats[r] || r), t.reprendre, function () { poserEtat(r); }); }
  }
  function regenerer() {
    var t = T[lg()], mp = CTX.d.mp;
    confirmer(t.credT(mp), t.credX, t.regenerer, function () {
      CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp) + "/credentials", { methode: "POST" }).then(function (r) {
        var s = VB.dialogue(CTX.main, t.secret, "<p>" + t.secretIntro + "</p>" + (r.caster_reloaded === false ? VB.msg("warn", esc(t.casterPasAJour)) : "") + VB.kv(t.mp, esc(r.mountpoint)) + VB.kv(t.user, esc(r.user)) + VB.kv(t.mdp, esc(r.password)), VB.btn(t.fermer, "", true, " data-fermer"));
        s.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
      }, function (e) { VB.fermerDialogue(); VB.annonce("err", VB.refus(e, lg())); });
    }, true);
  }
  function delier(mp, s) {
    var t = T[lg()], seule = s.kind === "password";
    confirmer(seule ? t.couperT(mp) : t.delierT(s.name || t.sansNom), seule ? t.couperX : t.delierX(s.mountpoints.join(", ")),
      seule ? t.couperPublication : t.delier, function () {
      CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp) + "/unlink-station", {
        methode: "POST", corps: { station_id: s.station_id }
      }).then(function () {
        VB.fermerDialogue(); VB.annonce("ok", seule ? t.publicationCoupee : t.deliee); CTX.outils.rafraichir();
      }, function (e) {
        VB.fermerDialogue();
        if (e && e.statut === 502 && e.code === "publication_pending") { VB.annonce("warn", t.publicationAttente); }
        else if (e instanceof Vigie.Muet) { VB.annonce("warn", t.delierIncertain); }
        else { VB.annonce("err", e && e.statut === 409 ? t.liaisonChangee : VB.refus(e, lg())); }
        CTX.outils.rafraichir();
      });
    }, true);
  }
  function archiver() {
    var t = T[lg()], mp = CTX.d.mp;
    confirmer(t.archT(mp), t.archX, t.archiver, function () {
      CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp), { methode: "DELETE" }).then(function () {
        VB.fermerDialogue(); VB.annonce("ok", t.archivee2(mp)); CTX.outils.rafraichir();
      }, function (e) { VB.fermerDialogue(); VB.annonce("err", VB.refus(e, lg())); });
    }, true);
  }
  function ecrire() {
    var t = T[lg()], mp = CTX.d.mp;
    var dlg = VB.dialogue(CTX.main, esc(t.ecrireT(mp)), "<p>" + t.ecrireIntro + '</p><div id="ec-msg"></div><div class="fg" style="margin-top:14px">' +
      VB.champ("ec-texte", t.message, { zone: 4, aide: t.messageAide }) + VB.champ("ec-grav", t.gravite, { options: t.graves, valeur: "info" }) + "</div>",
      VB.btn(t.annuler, "", false, " data-fermer") + VB.btn(t.envoyer, "mail", true, " data-ok"));
    dlg.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
    dlg.querySelector("[data-ok]").addEventListener("click", function (ev) {
      var m = dlg.querySelector("#ec-texte").value.trim();
      if (!m || Array.from(m).length > 500) { dlg.querySelector("#ec-msg").innerHTML = VB.msg("err", esc(t.messageFaux)); return; }
      var b = ev.currentTarget;
      b.disabled = true;
      CTX.outils.api("/api/v1/bases/" + encodeURIComponent(mp) + "/station-message", { methode: "POST", corps: { message: m, severity: dlg.querySelector("#ec-grav").value } }).then(function () {
        VB.fermerDialogue(); VB.annonce("ok", t.envoye); CTX.outils.rafraichir();
      }, function (e) { b.disabled = false; dlg.querySelector("#ec-msg").innerHTML = VB.msg("err", esc(VB.refus(e, lg()))); });
    });
  }

  // ---- page
  function rendre() { if (CTX.outils) { CTX.outils.rendre(); } }
  function enregistrementStation(d, l) {
    if (!d.b || d.b.demo || d.b.origin !== "local" || !(DROITS[d.me.role] >= 2 || d.me.role === "owner")) { return ""; }
    var en = l === "en", r = d.b.recording;
    var etats = en ? { off: "Disabled", waiting: "Waiting for data", writing: "Recording", paused: "Paused" } :
      { off: "Désactivé", waiting: "En attente de mesures", writing: "En cours", paused: "En pause" };
    var causes = en ? { space: "Disk reserve reached", missing: "Disk missing", unresponsive: "Disk not responding", io: "Write error" } :
      { space: "Réserve de disque atteinte", missing: "Disque absent", unresponsive: "Disque sans réponse", io: "Erreur d’écriture" };
    var etat = r && etats[r.state], texte = etat || (en ? "Not reported" : "Non communiqué");
    if (etat) {
      if (r.state === "paused" && causes[r.reason]) { texte += " · " + causes[r.reason]; }
      if (Number.isFinite(r.free_bytes) && r.free_bytes >= 0) {
        var n = r.free_bytes;
        var unite = en ? (n === 1 ? "byte" : "bytes") : (n === 1 ? "octet" : "octets");
        texte += (en ? " · Free space " : " · Place libre ") + (n < 1000 ? n + " " + unite : placeDisque(n, l));
      }
      texte += " · " + VB.quand(r.observed_at_utc, l, true);
      if (r.stale) { texte = (en ? "Old reading — " : "Ancien relevé — ") + texte; }
    }
    return '<div class="c12" data-enreg-station>' + VB.msg(etat && !r.stale && r.state === "paused" ? "warn" : "mut",
      "<strong>" + (en ? "Station recording" : "Enregistrement sur la Station") + "</strong> · " + esc(texte)) + "</div>";
  }
  function contenu(l, d) {
    var t = T[l];
    if (simulation && simulation.mp !== d.mp) { simulation = null; }
    VB.reg();
    if (!d.b) {
      return VB.fil([[t.bases, "", "bases.html"], [esc(d.mp || "—"), null]], t.fil) + '<div class="g"><section class="p c12">' +
        (d.aucune ? VB.vide("inconnu", t.aucuneT, t.aucuneX, VB.actionVide("bases.html", "arrow", t.retour)) : VB.vide("inconnu", t.inconnueT, esc(t.inconnueX(d.mp)), VB.actionVide("bases.html", "arrow", t.retour))) + "</section></div>";
    }
    var b = d.b, staff = DROITS[d.me.role] >= 2;
    var pays = d.ext.country ? d.ext.country.name : null;
    // Nom du propriétaire, nombre de récepteurs : tus tant qu'ils ne sont pas lus (jamais « 1 récepteur » d'office).
    var proprio = b.owner_id === null || b.owner_id === undefined ? null : d.noms[b.owner_id] || "";
    var e = etatBase(d);
    var actions = '<div class="bilan-page" data-etat="' + (e[0] === "err" ? "warn" : e[0]) + '">' + VB.chipc(e[0], esc(e[1])) + "</div>" + (staff ? (b.origin !== "proxy" && !b.demo ? VB.on(modifierNom) + VB.btn(t.nomModifier) : "") + VB.on(ecrire) + VB.btn(t.ecrire) + VB.on(function () { VB.prevenir(CTX.main, d.mp, CTX.outils, e[0] === "err" ? 0 : majProposees(d).length ? 2 : 4); }) + VB.btn(t.prevenir, "mail") +
      // Base en pause : le bouton dépend de l'état d'avant la pause (évènements), il attend leur lecture.
      (b.state !== "archived" && !(b.state === "quarantine" && manque(d, "ev")) ? VB.on(pause) + VB.btn(b.state === "quarantine" ? (reprise(d) === "validation" ? t.revalider : t.reprendre) : t.pause, b.state === "quarantine" ? "check" : "pause") : "") : "");
    var tete = VB.fil([[t.bases, "", "bases.html"]].concat(pays ? [[esc(pays), "", "bases.html"]] : []).concat([[esc(d.mp), null]]), t.fil) +
      '<div class="base-entete">' + VB.ph(esc(b.identifier || d.mp) + (b.demo === true ? Vigie.fictif(l) : ""), esc(t.phrase(d.mp, manque(d, "rc") || (b.demo && !d.rc.length) ? null : Math.max(1, d.rc.length), proprio, dateLongue(b.created_at, l))), actions) + "</div>" +
      (trajetLocal(d) ?
        '<div class="p" style="margin-bottom:14px" data-trajet>' +
        (l === "en" ? "Reading the correction path…" : "Lecture du trajet…") + "</div>" : "") + ptabs(t, d);
    var g;
    if (st.onglet === "historique") {
      g = VB.card("clock", t.historique, manque(d, "ev") ? "" : t.tous((d.ev.events || []).length), (d.ev.journal_enabled === false && staff ? VB.msg("mut", t.journalCoupe) : "") + evenements(d, t, 100), "c12");
    } else if (st.onglet === "maj") {
      g = carteMaj(d, t, "c5") + carteOrdres(d, t, "c7");
    } else if (st.onglet === "recepteurs") {
      g = carteRecepteurs(d, t, "c12");
    } else if (st.onglet === "acces") {
      g = carteArret(d, l) + carteReglages(d, t) + carteEcef(d, t) + carteProprio(d, t) + carteAutres(d, t);
    } else {
      var js = jours(d), lgn = js.filter(function (x) { return x.pct < 99.95; });
      var minutes = js.reduce(function (s, x) { return s + x.minutes; }, 0);
      var absentes = js.reduce(function (s, x) { return s + x.manque; }, 0);
      var moy = minutes ? (minutes - absentes) / minutes * 100 : null;
      var moi = d.rc.filter(function (x) { return x.mountpoint === d.mp; })[0];
      var cn = moi ? num(moi.cn0_mean_dbhz) : null;
      var picJ = js.reduce(function (m, x) { return !m || x.clients > m.clients ? x : m; }, null);
      var qc = d.stats ? num(d.stats.qc_avg) : null, lat = b.last_qc ? num(b.last_qc.latency_ms_avg) : null;
      var kpis = '<section class="p c12"><div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(140px,1fr));gap:10px">' +
        (manque(d, "stats") ? kpi(t.dispo, "…", "", t.chargement)
          : moy === null ? kpi(t.dispo, "—", "", t.sansReleve) : kpi(t.dispo, VB.nb(moy, 2, l), "%", esc(t.dispoSous(js.length, lgn.length)))) +
        (manque(d, "rc") ? kpi(t.signal, "…", "", t.chargement) : kpi(t.signal, cn !== null ? VB.nb(Math.round(cn), 0, l) : "—", "dB-Hz",
          moi && num(moi.satellites) !== null ? esc(t.satSuivis(moi.satellites)) : t.sansDonnee)) +
        kpi(t.rovers, VB.nb(Number(b.clients_now) || 0, 0, l), t.maintenant, manque(d, "stats") ? t.chargement : picJ && picJ.clients ? esc(t.pic(picJ.clients, VB.quand(picJ.jour.toISOString(), l))) : t.sansDonnee) +
        kpiQualite(d, b, qc, t, l) +
        kpi(t.latence, lat === null ? "—" : VB.nb(lat / 1000, 1, l), "s", lat === null ? t.sansDonnee : t.latenceSous) + "</div></section>";
      var pire = lgn.reduce(function (m, x) { return !m || x.pct < m.pct ? x : m; }, null);
      var dispo = manque(d, "stats") ? attente(t) : js.length ? batons(js, t) + '<div style="display:flex;justify-content:space-between;font-family:' + MONO + ';font-size:11.5px;color:var(--mut);margin-top:8px"><span>' +
        jourCourt(js[0].jour, l) + "</span><span>" + jourCourt(js[js.length - 1].jour, l) + '</span></div><p style="margin:10px 0 0;font-size:13px;color:var(--ink2)">' +
        esc(pire ? t.pireJour(dateLongue(pire.jour.toISOString(), l).replace(/ \d{4}$/, "").replace(/, \d{4}$/, ""), sansDonnees(pire.manque)) : t.toutJour) + "</p>"
        : VB.vide("vide", t.dispoVideT, t.dispoVideX);
      g = enregistrementStation(d, l) + kpis + disponibilite(d, l) + '<details class="c12 base-pli base-courbes"' + (VB.tel() ? "" : " open") + '><summary>' +
        t.resumeCourbes + '</summary><div class="g">' +
        VB.card("clock", t.dispoT, t.unBaton, dispo, "c6") + VB.card("flux", t.signalT, t.signalDroite, manque(d, "rc", "ciels") ? attente(t) : courbes(d, t), "c6") + "</div></details>" +
        carteRecepteurs(d, t, "c7") + carteMaj(d, t, "c5") + VB.card("clock", t.historique, t.derniers, evenements(d, t, 6), "c7") + cartePosition(d, t, "c5");
    }
    return tete + '<div class="g">' + (!b.demo && d.casterUp === false ? '<div class="c12">' + VB.msg("mut", t.casterMuet) + "</div>" : "") + g + "</div>" +
      // place dans le balisage d'origine de la fiche.
      (st.onglet === "qualite" ? '<!-- vigie:ajouts --><div class="g">' + carteDemande(d, l) + carteCalculee(d, l) + carteIono(d, l) + (VAL.dessin = carteMeteo(d, l)) + carteMouvement(d, t, l) + "</div>" : "") +
      // Partie ajoutée : accès de la Station au hub (jetons), page Bases › Accès des Stations. Lien
      // ordinaire (adresse de page, pas « # ») : il n'entre pas dans les boutons reliés de la fiche.
      (st.onglet === "recepteurs" && staff ? '<!-- vigie:ajouts --><div class="g"><section class="p c12">' + VB.tete("hub", t.liaisonT, "") +
        '<p style="margin:0;font-size:14px;line-height:1.6;color:var(--ink2)">' + esc(t.liaisonX) + '</p><p style="margin:12px 0 0;font-size:14px"><a href="acces-stations.html#' +
        encodeURIComponent(d.mp) + '" style="color:var(--ink);font-weight:600">' + esc(t.liaisonLien(d.mp)) + "</a></p></section></div>" : "");
  }

  // ---- demande de nouvelle moyenne par la Station (/api/v1/bases/{mp}/survey-requests, propre au
  // hub C, contrat docs/contrat-api/23-demande-moyenne.md).
  // Ajout : carte et fenêtres reprennent celles de « Proposer au propriétaire » (carteMaj,
  // dialogueOffre). Accepter lance le levé de 24 h de la base ; rien n'est lancé sans ce clic.
  var TDM = {
    fr: {
      titre: "Nouvelle moyenne demandée par la Station", etats: { pending: "en attente", accepted: "acceptée", refused: "refusée", replaced: "remplacée" },
      motifs: { antenna_moved: "Antenne déplacée", antenna_replaced: "Antenne changée", receiver_replaced: "Récepteur changé", other: "Autre motif" },
      motif: "Motif", commentaire: "Mot de la Station", demandee: "Demandée", decision: "Décision", motifRefus: "Motif du refus", leve: "Levé lancé",
      leveN: function (n) { return "levé de 24 h n° " + n; }, par: function (q, qui) { return q + (qui ? " par " + qui : ""); },
      note: "La Station annonce que son antenne va être, ou a été, modifiée ou déplacée. Accepter lance le levé de 24 h de la base, comme un nouveau levé demandé ici ; rien n’est lancé sans votre accord.",
      noteProprio: "La Station annonce que son antenne va être, ou a été, modifiée ou déplacée. L’équipe du réseau décide de lancer, ou non, un nouveau levé de 24 h.",
      accepter: "Accepter et lancer le levé", refuser: "Refuser", annuler: "Annuler",
      accepterT: function (mp) { return "Lancer le levé de 24 h de " + mp + " ?"; },
      accepterX: function (mp) { return "Le hub enregistre les mesures de " + mp + " pendant 24 heures, puis calcule sa nouvelle position. Votre accord est noté dans l’historique de la base et la Station le voit."; },
      refuserT: function (mp) { return "Refuser la nouvelle moyenne de " + mp + " ?"; },
      refuserX: "Aucun levé n’est lancé. La Station voit votre refus et son motif.", motifChamp: "Motif du refus (facultatif)",
      motifAide: "500 caractères au plus, montré à la Station et noté dans l’historique de la base.",
      motifFaux: "Le motif dépasse 500 caractères ou contient des caractères de commande.",
      acceptee: function (mp) { return "Levé de 24 h de " + mp + " lancé."; }, refusee: "Demande refusée."
    },
    en: {
      titre: "New average requested by the Station", etats: { pending: "pending", accepted: "accepted", refused: "refused", replaced: "replaced" },
      motifs: { antenna_moved: "Antenna moved", antenna_replaced: "Antenna replaced", receiver_replaced: "Receiver replaced", other: "Other reason" },
      motif: "Reason", commentaire: "Note from the Station", demandee: "Requested", decision: "Decision", motifRefus: "Refusal reason", leve: "Survey started",
      leveN: function (n) { return "24 h survey no. " + n; }, par: function (q, qui) { return q + (qui ? " by " + qui : ""); },
      note: "The Station says its antenna will be, or has been, changed or moved. Accepting starts the 24 h survey of the base, like a new survey requested here; nothing starts without your consent.",
      noteProprio: "The Station says its antenna will be, or has been, changed or moved. The network team decides whether to start a new 24 h survey.",
      accepter: "Accept and start the survey", refuser: "Refuse", annuler: "Cancel",
      accepterT: function (mp) { return "Start the 24 h survey of " + mp + "?"; },
      accepterX: function (mp) { return "The hub records the measurements of " + mp + " for 24 hours, then computes its new position. Your consent is recorded in the base history and the Station sees it."; },
      refuserT: function (mp) { return "Refuse the new average of " + mp + "?"; },
      refuserX: "No survey starts. The Station sees your refusal and its reason.", motifChamp: "Refusal reason (optional)",
      motifAide: "500 characters at most, shown to the Station and recorded in the base history.",
      motifFaux: "The reason exceeds 500 characters or contains control characters.",
      acceptee: function (mp) { return "24 h survey of " + mp + " started."; }, refusee: "Request refused."
    }
  };
  function carteDemande(d, l) {
    // Carte montrée seulement s'il y a une demande : rien tant que la lecture n'est pas arrivée.
    var q = manque(d, "demandes") ? null : (d.demandes || [])[0];
    if (!q) { return ""; }
    var x = TDM[l], staff = DROITS[d.me.role] >= 2, att = q.state === "pending";
    var lignes = VB.kv(x.motif, esc(x.motifs[q.reason] || q.reason), att ? "var(--warnt)" : null) +
      (q.comment ? VB.kv(x.commentaire, esc(q.comment)) : "") + VB.kv(x.demandee, esc(VB.quand(q.requested_at, l)));
    if (!att && q.decided_at && q.state !== "replaced") { lignes += VB.kv(x.decision, esc(x.par(x.etats[q.state] + ", " + VB.quand(q.decided_at, l), q.decided_by))); }
    if (q.state === "refused" && q.refusal_reason) { lignes += '<p style="margin:12px 0 0;font-size:13.5px;line-height:1.5;color:var(--ink2);white-space:pre-wrap">' + esc(x.motifRefus + " : " + q.refusal_reason) + "</p>"; }
    if (q.survey_id) { lignes += VB.kv(x.leve, esc(x.leveN(q.survey_id))); }
    var boutons = staff && att ? VB.on(function () { repondreDemande(q, true); }) + VB.btn(x.accepter, "check", true) + VB.on(function () { repondreDemande(q, false); }) + VB.btn(x.refuser) : "";
    return VB.card("pin", x.titre, esc(x.etats[q.state] || q.state), lignes + '<p style="margin:12px 0;font-size:13px;line-height:1.5;color:var(--mut)">' + (staff ? x.note : x.noteProprio) + "</p>" +
      (boutons ? '<div style="display:flex;gap:10px;flex-wrap:wrap">' + boutons + "</div>" : ""), "c12");
  }
  function repondreDemande(q, oui) {
    var x = TDM[lg()], mp = CTX.d.mp;
    var dlg = VB.dialogue(CTX.main, esc(oui ? x.accepterT(mp) : x.refuserT(mp)), "<p>" + esc(oui ? x.accepterX(mp) : x.refuserX) + '</p><div id="dm-msg"></div>' +
      (oui ? "" : '<div class="fg" style="margin-top:14px">' + VB.champ("dm-motif", x.motifChamp, { zone: 3, aide: x.motifAide }) + "</div>"),
      VB.btn(x.annuler, "", false, " data-fermer") + VB.btn(oui ? x.accepter : x.refuser, oui ? "check" : "", true, " data-ok"));
    dlg.querySelector("[data-fermer]").addEventListener("click", VB.fermerDialogue);
    dlg.querySelector("[data-ok]").addEventListener("click", function (ev) {
      var champ = dlg.querySelector("#dm-motif"), motif = champ ? champ.value.trim() : "";
      // Même règle que le hub (demande_moyenne.c) : 500 octets UTF-8, sans caractère de commande.
      if (new TextEncoder().encode(motif).length > 500 || /[\u0000-\u0008\u000b-\u001f\u007f-\u009f]/.test(motif)) {
        dlg.querySelector("#dm-msg").innerHTML = VB.msg("err", esc(x.motifFaux)); return;
      }
      var b = ev.currentTarget;
      b.disabled = true;
      CTX.outils.api("/api/v1/survey-requests/" + encodeURIComponent(q.id) + (oui ? "/accept" : "/refuse"), { methode: "POST", corps: motif ? { reason: motif } : {} }).then(function () {
        VB.fermerDialogue(); VB.annonce("ok", oui ? x.acceptee(mp) : x.refusee); CTX.outils.rafraichir();
      }, function (e) { b.disabled = false; dlg.querySelector("#dm-msg").innerHTML = VB.msg("err", esc(VB.refus(e, lg()))); });
    });
  }

  // ---- position calculée par la Station (/api/v1/bases/{mp}/computed-positions, propre au hub C,
  // contrat docs/contrat-api/24-position-calculee.md). Rien n'est changé ici, et tant que le seuil
  // n'est pas éprouvé le hub montre les écarts sans les juger.
  var TPC = {
    fr: {
      titre: "Position calculée par la Station",
      etats: { pending: "comparaison en attente", measured: "écarts mesurés", agrees: "accord", disagrees: "désaccord",
        not_checkable: "non vérifiable", reference_mismatch: "la base diffuse une autre position" },
      raisons: { no_neighbour: "aucune base voisine mesurée", neighbour_unverified: "les voisines sont elles-mêmes à vérifier",
        frame_unsupported: "repère ou point de mesure non convertible", too_far: "voisines trop éloignées" },
      series: { not_enough: "pas encore assez de jours", stable: "stable", moved_suspected: "déplacement possible" },
      pride: { agreed: "concordant", not_checked: "non fait", disagreed: "en désaccord", sans: "fait, sans avis" },
      recue: "Envoi reçu", jour: "Jour mesuré", heures: function (j, h) { return j + " (" + h + " h)"; }, raison: "Pourquoi",
      plat: "Écart à plat", haut: "Écart en hauteur", voisines: "Bases voisines", second: "Second calcul de la Station", avis: "Avis de la Station",
      confirmer: "à confirmer", surveillance: "Surveillance de la Station", jours: function (e, n) { return e + " (" + n + (n > 1 ? " jours)" : " jour)"); },
      suivis: function (n) { return n + (n > 1 ? " jours suivis, sans avis" : " jour suivi, sans avis"); },
      mesure: "Le hub montre ces écarts sans donner d’avis : ses essais ne sont pas terminés.",
      note: "La Station calcule sa position et l’envoie ; le hub la compare à ce que les bases voisines mesurent. Aucune position n’est changée ici."
    },
    en: {
      titre: "Position computed by the Station",
      etats: { pending: "comparison pending", measured: "differences measured", agrees: "agreement", disagrees: "disagreement",
        not_checkable: "cannot be checked", reference_mismatch: "the base broadcasts another position" },
      raisons: { no_neighbour: "no neighbouring base measured", neighbour_unverified: "the neighbours themselves need checking",
        frame_unsupported: "frame or measurement point cannot be converted", too_far: "neighbours too far away" },
      series: { not_enough: "not enough days yet", stable: "stable", moved_suspected: "possible movement" },
      pride: { agreed: "agrees", not_checked: "not done", disagreed: "disagrees", sans: "done, no opinion" },
      recue: "Received", jour: "Day measured", heures: function (j, h) { return j + " (" + h + " h)"; }, raison: "Why",
      plat: "Horizontal difference", haut: "Height difference", voisines: "Neighbouring bases", second: "Station’s second computation", avis: "Station’s opinion",
      confirmer: "to be confirmed", surveillance: "Station monitoring", jours: function (e, n) { return e + " (" + n + (n > 1 ? " days)" : " day)"); },
      suivis: function (n) { return n + (n > 1 ? " days followed, no opinion" : " day followed, no opinion"); },
      mesure: "The hub shows these differences without giving an opinion: its trials are not finished.",
      note: "The Station computes its position and sends it; the hub compares it with what the neighbouring bases measure. No position is changed here."
    }
  };
  function carteCalculee(d, l) {
    // Carte montrée seulement s'il y a un envoi.
    var tous = manque(d, "calculees") ? [] : (d.calculees || []);
    var a = tous.filter(function (p) { return p.kind === "applied"; })[0], s = tous.filter(function (p) { return p.kind === "monitoring" && p.series; })[0];
    if (!a && !s) { return ""; }
    var x = TPC[l], lignes = "", mal = !!a && (a.check === "disagrees" || a.check === "reference_mismatch");
    var mm = function (v) { return VB.nb(Math.abs(v) * 1000, 0, l) + " mm"; };
    if (a) {
      // L'état est dit dans le titre de la carte (en orange s'il alerte) : pas de ligne qui le répète.
      // Second calcul fait mais pas encore éprouvé : ni accord ni désaccord, ses écarts seulement.
      var sans = a.pride === "not_checked" && a.pride_reason === "threshold_unproven";
      lignes += (a.reason ? VB.kv(x.raison, esc(x.raisons[a.reason] || a.reason)) : "") +
        (typeof a.horizontal_m === "number" ? VB.kv(x.plat, esc(mm(a.horizontal_m))) + VB.kv(x.haut, esc(mm(a.up_m))) + VB.kv(x.voisines, esc(String(a.neighbours_used))) : "") +
        VB.kv(x.recue, esc(VB.quand(a.received_at_utc, l))) + VB.kv(x.jour, esc(x.heures(VB.quand(a.observed_day + "T12:00:00Z", l), VB.nb(a.duration_h, 0, l)))) +
        VB.kv(x.second, esc(sans ? x.pride.sans + (typeof a.pride_horizontal_m === "number" && typeof a.pride_up_m === "number" ? " (" + mm(a.pride_horizontal_m) + " / " + mm(a.pride_up_m) + ")" : "") : x.pride[a.pride] || a.pride)) + (a.verdict === "confirm" ? VB.kv(x.avis, esc(x.confirmer)) : "");
    }
    // Avant l'épreuve de la surveillance, « stable » comme « déplacement possible » sont des avis : tus.
    var suivi = "", titreSuivi = "";
    if (s) {
      var etat = s.series.state, tu = s.movement_proven !== true && (etat === "stable" || etat === "moved_suspected");
      suivi = tu ? x.suivis(s.series.days) : x.jours(x.series[etat] || etat, s.series.days);
      titreSuivi = tu ? suivi : x.series[etat] || "";
      lignes += VB.kv(x.surveillance, esc(suivi), !tu && etat === "moved_suspected" ? "var(--warnt)" : null);
    }
    var droite = esc(a ? x.etats[a.check] || a.check : titreSuivi);
    return VB.card("pin", x.titre, mal ? '<span style="color:var(--warnt)">' + droite + "</span>" : droite, lignes +
      (a && a.check === "measured" ? '<p style="margin:12px 0 0;font-size:13.5px;line-height:1.5;color:var(--ink2)">' + esc(x.mesure) + "</p>" : "") +
      '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + esc(x.note) + "</p>", "c12", " data-position-calculee");
  }

  // ---- agitation de l'ionosphère (GET /api/v1/bases/{mp}/iono, propre au hub C, équipe seulement) : un bloc
  // de 5 min par point, 24 h. Mesure éteinte (état d'origine), hub sans cette route ou lecture en attente :
  // rien n'est affiché. Valeurs brutes, sans seuil ni verdict.
  var TIO = {
    fr: { titre: "Agitation de l’ionosphère (ROTI)", droite: "24 heures", mediane: "médiane des satellites", max: "satellite le plus agité",
      sansMesure: "Aucune mesure encore : il faut des bases bifréquences en ligne.",
      dernier: "Dernier bloc de 5 minutes", nsat: function (n) { return n + (n > 1 ? " satellites" : " satellite"); },
      aria: function (m, x) { return "Agitation de l’ionosphère sur 24 heures : médiane jusqu’à " + m + ", satellite le plus agité jusqu’à " + x + " TECU/min"; },
      note: "Valeurs brutes en TECU/min, sans seuil : le hub ne juge pas la base. Source : les signaux de cette base." },
    en: { titre: "Ionosphere activity (ROTI)", droite: "24 hours", mediane: "median of satellites", max: "most active satellite",
      sansMesure: "No measurement yet: dual-frequency bases must be online.",
      dernier: "Latest 5-minute block", nsat: function (n) { return n + (n > 1 ? " satellites" : " satellite"); },
      aria: function (m, x) { return "Ionosphere activity over 24 hours: median up to " + m + ", most active satellite up to " + x + " TECU/min"; },
      note: "Raw values in TECU/min, no threshold: the hub does not judge the base. Source: this base’s signals." }
  };
  function carteIono(d, l) {
    var r = manque(d, "iono") ? null : d.iono;
    if (!r || r.enabled !== true) { return ""; }
    var x = TIO[l], fin = Date.now(), debut = fin - 864e5;
    var carte = function (corps) { return VB.card("flux", x.titre, x.droite, corps, "c12", " data-iono"); };
    var pts = (Array.isArray(r.blocks) ? r.blocks : []).map(function (b) { return { t: new Date(b.t).getTime(), m: num(b.median), x: num(b.max), n: Number(b.n) || 0 }; })
      .filter(function (b) { return isFinite(b.t) && b.t >= debut && b.t <= fin && b.m !== null && b.x !== null; });
    if (!pts.length) { return carte('<p style="margin:0;font-size:14px;line-height:1.5;color:var(--ink2)">' + esc(x.sansMesure) + "</p>"); }
    var plus = function (k) { return pts.reduce(function (h, b) { return Math.max(h, b[k]); }, 0); };
    var haut = Math.max(0.1, Math.ceil(plus("x") * 10) / 10), der = pts[pts.length - 1], v2 = function (v) { return VB.nb(v, 2, l); };
    var y = function (v) { return (10 + (haut - v) / haut * 150).toFixed(1); }, xx = function (ts) { return ((ts - debut) / 864e5 * 1000).toFixed(1); };
    var series = [["m", x.mediane, TRAITS[0]], ["x", x.max, TRAITS[1]]];
    var leg = '<div style="display:flex;gap:6px 20px;flex-wrap:wrap;margin-bottom:12px">' + series.map(function (s) {
      return '<span style="display:inline-flex;align-items:center;gap:8px;font-size:13px;color:var(--ink2)"><svg aria-hidden="true" width="28" height="8"><path d="M0 4H28" stroke-width="2.5" stroke-dasharray="' + s[2][1] +
        '" style="stroke:' + s[2][0] + '"/></svg>' + esc(s[1]) + "</span>";
    }).join("") + "</div>";
    var o = '<svg role="img" aria-label="' + esc(x.aria(v2(plus("m")), v2(plus("x")))) + '" viewBox="0 0 1000 170" preserveAspectRatio="none" style="width:100%;height:170px;display:block">' +
      [10, 85, 160].map(function (h) { return '<path d="M0 ' + h + 'H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'; }).join("");
    series.forEach(function (s) {
      var dd = "", prec = null;
      // Plus de 15 min sans bloc : la courbe s'interrompt. Un bloc isolé reste visible (bout arrondi).
      pts.forEach(function (b) { dd += (prec === null || b.t - prec > 9e5 ? "M" + xx(b.t) + " " + y(b[s[0]]) + "h0" : "L" + xx(b.t) + " " + y(b[s[0]])); prec = b.t; });
      o += '<path data-serie="' + s[0] + '" d="' + dd + '" fill="none" stroke-width="2.2" stroke-linecap="round" stroke-dasharray="' + s[2][1] + '" vector-effect="non-scaling-stroke" style="stroke:' + s[2][0] + '"/>';
    });
    var heures = [0, 1, 2, 3, 4].map(function (k) { return "<span>" + VB.hm(new Date(debut + k * 216e5)) + "</span>"; }).join("");
    return carte(leg + '<div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:4px 0;min-width:22px;text-align:right">' +
      [haut, haut / 2, 0].map(function (v) { return "<span>" + v2(v) + "</span>"; }).join("") + '</div><div style="flex:1;min-width:0">' + o + '</svg></div></div><div style="display:flex;justify-content:space-between;font-family:' + MONO +
      ';font-size:11px;color:var(--mut);padding:6px 0 10px 38px">' + heures + "</div>" +
      VB.kv(esc(x.dernier), esc(VB.quand(new Date(der.t).toISOString(), l, true) + " · " + v2(der.m) + " TECU/min · " + x.nsat(der.n))) +
      '<p style="margin:10px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + esc(x.note) + "</p>");
  }

  // ---- météo du modèle (GET /api/v1/bases/{mp}/meteo, propre au hub C, équipe seulement) : dernière analyse et
  // sept jours de pression et de température. Cette lecture peut faire partir UN appel vers Open-Meteo, compté :
  // elle est donc à part des lots relus toutes les 30 s. Elle est faite à l'ouverture, puis seulement quand il n'y
  // a plus de valeur courante à montrer (aucune, ou plus vieille que l'âge maximal du hub), une fois par heure au
  // plus : une fiche laissée ouverte ne vide pas le quota du jour (24 appels d'origine). Quand la réponse montre
  // qu'aucun appel ne peut partir (source éteinte, pas d'accord), ou après une lecture en échec (dite dans la
  // carte, qui garde ce qu'elle montrait), toutes les 5 min. Rien
  // n'est affiché si la source est éteinte (état d'origine), si ce n'est pas Open-Meteo (la mention d'origine
  // serait fausse), ou sur un hub sans cette route.
  // `lu` : heure de la réponse gardée (l'âge en part) ; `essai` : heure de la dernière lecture, réussie ou non.
  var VAL = { mp: null, doc: null, lu: 0, essai: 0, echec: false, n: 0, enCours: false, dessin: "", minuterie: 0 };
  var TROU_MS = 216e5;
  function oublierValeurs() { VAL.n++; VAL.doc = null; VAL.lu = VAL.essai = 0; VAL.echec = VAL.enCours = false; }
  function ageMeteo(o) { return Math.max(0, Number(o.age_s) + (Date.now() - VAL.lu) / 1000); }
  function meteoCourante(r) { return !!(r && r.latest) && ageMeteo(r.latest) <= Number(r.max_age_s); }
  // Le hub peut-il demander et montrer la météo de cette base ? Accord donné, ou serveur inclus (rien à demander).
  function permise(r) { return r.consent === true || r.consent_required === false; }
  function delaiRelecture(r) { return !VAL.echec && r && r.enabled === true && permise(r) && r.cell ? 36e5 : 3e5; }
  // Valeurs rejetées par le hub (qualité 2) : jamais montrées.
  function serieMeteo(r) { return (Array.isArray(r.series) ? r.series : []).filter(function (o) { return Number(o.quality) < 2 && isFinite(Number(o.t_valid)); }); }
  // « 5 h 10 », comme la page Météo (« 5 h 10 min » ailleurs dans la fiche).
  function dureeMeteo(s, l) { return VB.duree(s, l).replace(/^(\d+ h) (\d+) min$/, function (_, h, m) { return h + " " + m.padStart(2, "0"); }); }
  // Aucune valeur : l'état de la source (lecture pure, aucun appel) dit si une valeur peut arriver au prochain relevé.
  function etatVide(r) {
    if (r.enabled !== true || r.module !== "open-meteo" || !permise(r) || !r.cell || r.reason === "adresse du module non réglée" || serieMeteo(r).length) { return r; }
    return CTX.outils.api("/api/v1/meteo/sources/status").then(function (e) {
      var m = (e && Array.isArray(e.modules) ? e.modules : []).filter(function (o) { return o.id === r.module; })[0];
      r.etat = m ? m.state : null;
      return r;
    }, function () { return r; });
  }
  // La relecture de 30 s ne redessine pas une fiche inchangée : sans ceci, l'âge se figerait et une valeur périmée
  // resterait montrée comme courante. Rien n'est redessiné si la carte dit la même chose, ni pendant une saisie.
  function suivreMeteo() {
    if (VAL.minuterie || !VAL.dessin) { return; }
    VAL.minuterie = setInterval(function () {
      if (document.hidden || st.onglet !== "qualite" || !CTX.d || !CTX.d.b || Vigie.occupe()) { return; }
      lireValeurs(CTX.d);
      if (carteMeteo(CTX.d, lg()) !== VAL.dessin) { rendre(); }
    }, 15000);
  }
  function lireValeurs(d) {
    if (!(DROITS[d.me.role] >= 2) || d.b.origin !== "local" || d.b.state === "archived") { return; }
    if (VAL.mp !== d.mp) { oublierValeurs(); VAL.mp = d.mp; }
    if (VAL.enCours || (VAL.essai && (meteoCourante(VAL.doc) || Date.now() - VAL.essai < delaiRelecture(VAL.doc)))) { return; }
    var n = ++VAL.n;
    VAL.enCours = true;
    CTX.outils.api("/api/v1/bases/" + encodeURIComponent(d.mp) + "/meteo?days=7").then(function (r) { var lu = Date.now(); return Promise.resolve(etatVide(r)).then(function () { return { doc: r, lu: lu }; }); })
      // 404 : hub sans cette route, rien à montrer. Autre refus ou hub muet : dit, sans effacer ce qui était montré.
      .catch(function (x) { return x && x.statut === 404 ? { doc: null, lu: 0 } : null; }).then(function (r) {
      if (VAL.n !== n) { return; }
      VAL.enCours = false; VAL.echec = !r; VAL.essai = Date.now();
      if (r) { VAL.doc = r.doc; VAL.lu = r.lu; }
      arrive(CTX.d);
    });
  }
  var TME = {
    fr: { titre: "Météo de cette base", droite: "7 jours", analyse: "Dernière analyse", ilya: function (a) { return "il y a " + a; },
      antenne: "Pression à l’altitude de l’antenne", pModele: "Pression du modèle", tModele: "Température du modèle", hModele: "Humidité du modèle", nonFourni: "non fourni par ce modèle",
      sansAccord: "Le propriétaire n’a pas donné son accord.", sansProprio: "Cette base n’a pas de propriétaire : personne ne peut donner l’accord.", sansPosition: "La base n’a pas de position enregistrée.",
      sansAdresse: "Aucune adresse réglée : Open-Meteo n’est pas prêt.", vide: "Aucune valeur encore. La première arrive au prochain relevé.",
      echec: "Valeurs non lues : le hub n’a pas pu répondre. Nouvel essai dans quelques minutes.", videInconnu: "Aucune valeur encore.",
      vides: { quota: "Aucune valeur encore : le quota d’appels du jour est atteint.", limite: "Aucune valeur encore : Open-Meteo demande au hub d’attendre.", panne: "Aucune valeur encore : Open-Meteo ne répond pas.",
        suspendue: "Aucune valeur encore : Open-Meteo a refusé le hub, les appels sont arrêtés.", rejet_source: "Aucune valeur encore : Open-Meteo refuse la demande (modèle, variable ou position)." }, perimee: function (a) { return "Dernière analyse trop ancienne (" + a + ")."; },
      etat: "Voir l’état d’Open-Meteo", modifiee: "pression modifiée par le hub : ramenée à l’altitude de l’antenne",
      nonRamenee: "Pression non ramenée à l’antenne : ", plafond0: "le plafond d’écart d’altitude est à 0.", plafond: function (m) { return "l’écart d’altitude dépasse le plafond réglé (" + m + " m)."; },
      hauteur: "la hauteur de la base n’est pas connue.", geoide: "le géoïde est éteint ou indisponible pour cette base.", relief: "l’altitude du modèle n’est pas connue (relief non installé ou hors de sa zone).", refus: "le calcul a été refusé.",
      pression: "Pression", temperature: "Température",
      aria: function (nom, a, b, u) { return nom + " du modèle sur 7 jours, de " + a + " à " + b + " " + u; },
      courbes: "Courbes : valeurs du modèle, à l’altitude du modèle. Elles s’interrompent quand plus de 6 heures séparent deux valeurs.",
      limite: "Valeurs réservées à l’équipe du hub : le propriétaire de la base voit son accord, pas les valeurs. Ouvrir cette fiche peut faire partir un appel vers Open-Meteo, compté dans les appels du jour.",
      limiteLocale: "Valeurs réservées à l’équipe du hub. Elles viennent du serveur météo du hub : aucune position n’est envoyée.",
      panneLocale: "Aucune valeur encore : le serveur météo ne répond pas. Nouvel essai automatique." },
    en: { titre: "Weather for this base", droite: "7 days", analyse: "Latest analysis", ilya: function (a) { return a + " ago"; },
      antenne: "Pressure at the antenna’s altitude", pModele: "Model pressure", tModele: "Model temperature", hModele: "Model humidity", nonFourni: "not provided by this model",
      sansAccord: "The owner has not given consent.", sansProprio: "This base has no owner: nobody can give consent.", sansPosition: "The base has no recorded position.",
      sansAdresse: "No address set: Open-Meteo is not ready.", vide: "No value yet. The first one arrives at the next reading.",
      echec: "Values not read: the hub could not answer. New try in a few minutes.", videInconnu: "No value yet.",
      vides: { quota: "No value yet: the day’s call quota is reached.", limite: "No value yet: Open-Meteo asks the hub to wait.", panne: "No value yet: Open-Meteo is not answering.",
        suspendue: "No value yet: Open-Meteo refused the hub, calls are stopped.", rejet_source: "No value yet: Open-Meteo refuses the request (model, variable or position)." }, perimee: function (a) { return "Latest analysis too old (" + a + ")."; },
      etat: "See the state of Open-Meteo", modifiee: "pressure modified by the hub: brought to the antenna’s altitude",
      nonRamenee: "Pressure not brought to the antenna: ", plafond0: "the altitude gap ceiling is 0.", plafond: function (m) { return "the altitude gap exceeds the ceiling set (" + m + " m)."; },
      hauteur: "the height of the base is not known.", geoide: "the geoid is off or unavailable for this base.", relief: "the model’s altitude is not known (terrain not installed or out of its area).", refus: "the computation was refused.",
      pression: "Pressure", temperature: "Temperature",
      aria: function (nom, a, b, u) { return "Model " + nom.toLowerCase() + " over 7 days, from " + a + " to " + b + " " + u; },
      courbes: "Curves: model values, at the model’s altitude. They stop when more than 6 hours separate two values.",
      limite: "Values for the hub team only: the base’s owner sees their consent, not the values. Opening this page may send one call to Open-Meteo, counted in the day’s calls.",
      limiteLocale: "Values for the hub team only. They come from the hub’s weather server: no position is sent.",
      panneLocale: "No value yet: the weather server does not answer. It will be tried again automatically." }
  };
  // Pourquoi la pression n'est pas ramenée à l'antenne (raisons du hub, src/meteo_alt.c).
  function raisonAltitude(a, x, l) {
    var e = a.pressure && a.pressure.etat, p = a.setting ? Number(a.setting.ecart_max_m) : NaN;
    if (a.status === "hauteur_base_inconnue") { return x.hauteur; }
    if (e === "ecart_trop_grand") { return p > 0 ? x.plafond(VB.nb(p, 0, l)) : x.plafond0; }
    return e === "geoide" ? x.geoide : /^relief/.test(e || "") ? x.relief : x.refus;
  }
  // Une grandeur, une échelle : jamais deux axes sur le même dessin.
  function courbeMeteo(pts, cle, nom, unite, demi, debut, fin, x, l) {
    var ps = pts.filter(function (o) { return o[cle] !== null; });
    if (!ps.length) { return ""; }
    var vals = ps.map(function (o) { return o[cle]; }), min = Math.min.apply(null, vals), max = Math.max.apply(null, vals);
    var c = Math.round((min + max) / 2), h = Math.max(demi, Math.ceil(Math.max(max - c, c - min))), dd = "", seuls = "", prec = null;
    ps.forEach(function (o, i) {
      var ici = ((o.t - debut) / (fin - debut) * 1000).toFixed(1) + " " + (10 + (c + h - o[cle]) / (2 * h) * 120).toFixed(1);
      dd += prec === null || o.t - prec > TROU_MS ? "M" + ici + "h0" : "L" + ici;
      // Valeur isolée (fréquente : le hub ne lit que sur demande) : un point, assez gros pour être vu.
      if ((prec === null || o.t - prec > TROU_MS) && (i + 1 === ps.length || ps[i + 1].t - o.t > TROU_MS)) { seuls += "M" + ici + "h0"; }
      prec = o.t;
    });
    var bas = [0, 1, 2, 3, 4].map(function (k) { return "<span>" + esc(Vigie.heureUtc((debut + (fin - debut) * k / 4) / 1000).slice(0, 5)) + "</span>"; }).join("");
    return '<div style="min-width:0"><h3 style="margin:14px 0 8px;font-size:14px;font-weight:600">' + esc(nom + " (" + unite + ")") + '</h3><div style="display:flex;gap:8px"><div style="display:flex;flex-direction:column;justify-content:space-between;font-family:' + MONO +
      ';font-size:11px;color:var(--mut);padding:4px 0;min-width:34px;text-align:right">' + [c + h, c, c - h].map(function (v) { return "<span>" + VB.nb(v, 0, l) + "</span>"; }).join("") +
      '</div><div style="flex:1;min-width:0"><svg role="img" aria-label="' + esc(x.aria(nom, VB.nb(min, 1, l), VB.nb(max, 1, l), unite)) + '" viewBox="0 0 1000 140" preserveAspectRatio="none" style="width:100%;height:140px;display:block;overflow:visible">' +
      [10, 70, 130].map(function (y) { return '<path d="M0 ' + y + 'H1000" vector-effect="non-scaling-stroke" style="stroke:var(--line)"/>'; }).join("") +
      '<path data-serie="' + cle + '" d="' + dd + '" fill="none" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round" vector-effect="non-scaling-stroke" style="stroke:' + TRAITS[0][0] + '"/>' +
      (seuls ? '<path data-points="' + cle + '" d="' + seuls + '" fill="none" stroke-width="8" stroke-linecap="round" vector-effect="non-scaling-stroke" style="stroke:' + TRAITS[0][0] + '"/>' : "") + '</svg></div></div>' +
      '<div style="display:flex;justify-content:space-between;gap:6px;font-family:' + MONO + ';font-size:11px;color:var(--mut);padding:6px 0 0 42px">' + bas + "</div></div>";
  }
  function carteMeteo(d, l) {
    var r = VAL.mp === d.mp ? VAL.doc : null;
    var x = TME[l], echec = VAL.mp === d.mp && VAL.echec ? VB.msg("warn", esc(x.echec)) : "";
    if (!r) { return echec && VB.card("flux", x.titre, "", echec, "c12", " data-meteo-valeurs"); }
    if (r.enabled !== true || r.module !== "open-meteo") { return ""; }
    var p = function (s) { return '<p style="margin:10px 0 0;font-size:14px;line-height:1.5;color:var(--ink2)">' + s + "</p>"; };
    var note = function (s) { return '<p style="margin:10px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + esc(s) + "</p>"; };
    var carte = function (corps) { return VB.card("flux", x.titre, x.droite, echec + corps, "c12", " data-meteo-valeurs"); };
    var lien = p('<a href="meteo.html#open-meteo" style="color:var(--ink);font-weight:600">' + esc(x.etat) + "</a>");
    if (!permise(r)) { return carte(p(esc(d.b.owner_id === null || d.b.owner_id === undefined ? x.sansProprio : x.sansAccord))); }
    if (!r.cell) { return carte(p(esc(x.sansPosition))); }
    if (r.reason === "adresse du module non réglée") { return carte(p(esc(x.sansAdresse)) + lien); }
    var serie = serieMeteo(r);
    // « La première arrive au prochain relevé » : seulement si la source peut encore être lue.
    if (!serie.length) { return carte(p(esc(r.etat === "ok" || r.etat === "en_attente" ? x.vide : r.consent_required === false && r.etat === "panne" ? x.panneLocale : x.vides[r.etat] || x.videInconnu)) + lien + note(r.consent_required === false ? x.limiteLocale : x.limite)); }
    // L'heure de fin est celle du hub à la lecture : un nouveau rendu des mêmes données redonne exactement le même
    // dessin. Le hub accepte une analyse datée de 10 min en avance : la courbe va alors jusqu'à elle.
    var der = serie[serie.length - 1], fin = (Number(der.t_valid) + Math.max(0, Number(der.age_s))) * 1000, debut = fin - 7 * 864e5;
    var pts = serie.map(function (o) { return { t: Number(o.t_valid) * 1000, p: num(o.p_hpa), c: num(o.t_c) }; }).filter(function (o) { return o.t >= debut && o.t <= fin; });
    var corps = "", modifiee = null, val = function (v, dec, u) { return num(v) === null ? esc(x.nonFourni) : VB.nb(num(v), dec, l) + " " + u; };
    if (meteoCourante(r)) {
      var o = r.latest, a = o.altitude, cor = a && a.pressure && a.pressure.corrigee === true && a.corrected ? num(a.corrected.p_hpa) : null;
      corps += VB.kv(esc(x.analyse), esc(Vigie.heureUtc(o.t_valid) + " (" + x.ilya(dureeMeteo(ageMeteo(o), l)) + ")"));
      if (cor !== null) { modifiee = x.modifiee; corps += VB.kv(esc(x.antenne), val(cor, 1, "hPa")); }
      corps += VB.kv(esc(x.pModele), val(o.p_hpa, 1, "hPa")) + VB.kv(esc(x.tModele), val(o.t_c, 1, "°C")) + VB.kv(esc(x.hModele), val(o.rh_pct, 0, "%"));
      if (cor === null && a && num(o.p_hpa) !== null) { corps += note(x.nonRamenee + raisonAltitude(a, x, l)); }
    } else { corps += p(esc(x.perimee(dureeMeteo(ageMeteo(der), l)))) + lien; }
    var dessins = courbeMeteo(pts, "p", x.pression, "hPa", 5, debut, fin, x, l) + courbeMeteo(pts, "c", x.temperature, "°C", 5, debut, fin, x, l);
    if (dessins) { corps += '<div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(min(100%,320px),1fr));gap:4px 28px">' + dessins + "</div>" + note(x.courbes); }
    return carte(corps + note(r.consent_required === false ? x.limiteLocale : x.limite) + (modifiee || dessins || meteoCourante(r) ? Vigie.attributionMeteo(l, modifiee, r.cell.grid_deg, r.attribution) : ""));
  }

  // ---- mouvement de la base (/api/v1/bases-motion, protocole docs/hub-c/mouvement-bases-protocole.md)
  function carteMouvement(d, t, l) {
    if (manque(d, "mv")) { return VB.card("eye", t.mvT, t.mvDroite, attente(t), "c12"); }
    if (!d.mvLu) { return VB.card("eye", t.mvT, t.mvDroite, VB.vide("inconnu", t.inconnu || t.mvK, t.mvInj), "c12"); }
    var m = d.mv || { status: "non_mesure", reason: "aucune_position", days: 0 }, s = d.mvSeuils || { min_span_days: 120, min_days: 60, deviation_floor_mm_yr: 5 };
    var cm = function (mm) { return VB.nb(mm / 10, 1, l); }, mmf = function (v) { return VB.nb(v, 1, l); };
    var r = m.result, vois = m.comparison === "voisines", lignes;
    if (m.status === "non_mesure" || !r) {
      var f = t.raisons[m.reason] || t.raisons.aucune_position;
      lignes = VB.kv(t.mvK, esc(t.nonMesure + " · " + (typeof f === "function" ? f({ j: Math.round(m.span_days || 0), min: s.min_span_days, n: m.days || 0, nmin: s.min_days }) : f)), "var(--mut)");
    } else if (m.status === "comme") {
      lignes = VB.kv(t.mvK, esc(vois ? t.commeVois(cm(m.speed_mm_yr), m.neighbours) : t.commePlaque(cm(m.speed_mm_yr))), "var(--okt)");
    } else {
      lignes = VB.kv(t.mvK, esc((vois ? t.horsVois : t.horsPlaque)(cm(r.deviation_mm_yr))), "var(--warnt)");
    }
    lignes += '<details class="base-pli"' + (VB.tel() ? "" : " open") + '><summary>' + t.detailMv + "</summary>";
    if (m.comparison) { lignes += VB.kv(t.mvComp, esc(vois ? t.aVoisines(m.neighbours) : t.aPlaque(m.plate))); }
    if (typeof m.ve_mm_yr === "number") {
      lignes += VB.kv(t.mvVit, esc("E " + mmf(m.ve_mm_yr) + " ± " + mmf(m.sigma_e_mm_yr) + " · N " + mmf(m.vn_mm_yr) + " ± " + mmf(m.sigma_n_mm_yr) + (l === "en" ? " mm/yr" : " mm/an")));
    }
    if (r && typeof r.deviation_mm_yr === "number") { lignes += VB.kv(t.mvEcart, esc(mmf(r.deviation_mm_yr) + " ± " + mmf(r.sigma_mm_yr) + (l === "en" ? " mm/yr" : " mm/an"))); }
    var pr = m.plate_result;
    lignes += VB.kv(t.mvPlaqueK, esc(!m.plate ? t.plaqueInc : !pr ? m.plate : pr.status === "comme" ? t.plaqueComme(m.plate) : pr.status === "autrement" ? t.plaqueHors(m.plate, cm(pr.deviation_mm_yr)) : t.plaqueImp));
    if (m.first_day && m.last_day) {
      lignes += VB.kv(t.mvHist, esc(t.hist(VB.nb(m.days, 0, l), dateLongue(m.first_day + "T12:00:00Z", l), dateLongue(m.last_day + "T12:00:00Z", l), VB.nb(Math.round(m.span_days || 0), 0, l))));
      lignes += VB.kv(t.mvEcartes, VB.nb(m.rejected_days || 0, 0, l));
    }
    return VB.card("eye", t.mvT, t.mvDroite, lignes + '<p style="margin:10px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + esc(t.mvAide(s)) + "</p></details>", "c12");
  }

  var suivi = false;
  function brancher(main, d, outils) {
    if (!suivi) {
      suivi = true;
      VB.suivreLargeur(outils.rendre);
      // Autre base demandée : page rechargée (aucune donnée de l'ancienne base ne reste affichée).
      window.addEventListener("hashchange", function () { if (mpDemande() !== (CTX.d && CTX.d.mp)) { location.reload(); } else { lireOnglet(); outils.rendre(); } });
    }
    CTX.main = main; CTX.d = d; CTX.outils = outils;
    VB.brancherReg(main);
    if (!d.b) { return; }
    if (trajetLocal(d) && d.lu.trajet && d.lu.causes) {
      window.VigieContinuite.brancher(main, d.mp, outils.api, lg(), d.me.role !== "owner", d.suivi);
    }
    // Onglet ouvert pour la première fois : ses lots partent maintenant (ceux déjà lus ne sont pas relus).
    var partis = d.suivi.p.length;
    lancer(outils.api, d);
    if (d.suivi.p.length !== partis) { suivre(d, outils); }
    // Base fictive du mode démonstration : aucune écriture possible (boutons et champs désactivés ;
    // les onglets sont des liens et restent utilisables).
    if (d.b.demo === true) {
      main.querySelectorAll("button, input, select, textarea").forEach(function (el) {
        if (!el.closest(".offbar")) { el.disabled = true; }
      });
      return;
    }
    T[lg()].flags.forEach(function (f) {
      var el = main.querySelector("#rg-" + f[0]);
      if (!el) { return; }
      // Suivi toujours actif pour une base locale (le hub suit qc_enabled OU origine locale) : la case
      // ne pourrait rien changer.
      if (!(DROITS[d.me.role] >= 2) || (f[0] === "qc_enabled" && d.b.origin === "local")) { el.disabled = true; return; }
      el.addEventListener("change", function () {
        var c = {}, on = el.checked;
        c[f[0]] = on;
        el.disabled = true;
        patch(c, f[1] + " : " + (on ? T[lg()].active : T[lg()].desactive) + ".").catch(function () { el.checked = !on; el.disabled = false; });
      });
    });
    // « Utilisée par le VBS » : même sens que NEAR (allumé : elle sert), l'inverse de la clé vbs_excluded.
    var vbs = main.querySelector("#rg-vbs"), near = main.querySelector("#rg-near");
    if (vbs) {
      vbs.onchange = function () {
        var on = vbs.checked, t = T[lg()];
        vbs.disabled = true;
        patch({ vbs_excluded: !on }, t.vbs + " : " + (on ? t.oui : t.non) + ".").catch(function () { vbs.checked = !on; vbs.disabled = false; });
      };
    }
    if (near) {
      near.onchange = function () {
        var servie = VNear.place(d.b) === "oui";
        NR.a = VNear.oublier(NR.a);
        NR.p = near.checked === servie ? null : VNear.preparer([d.mp], !near.checked, outils.api, rendre, true);
        rendre();
      };
      if (NR.p) { VNear.brancher(main, NR.p, NR_O); }
    }
    if (!(DROITS[d.me.role] >= 2)) { main.querySelectorAll("#rg-nom,#rg-ant,#rg-arp,#rg-rep,#rg-etat,#rg-x,#rg-y,#rg-z,#rg-ep,#rg-vit,#rg-itrf").forEach(function (el) { el.disabled = true; }); }
    suivreEcef(main, d.b);
    if (st.onglet === "qualite") { lireValeurs(d); suivreMeteo(); }
    if (st.onglet === "acces") {
      if (!CTX.aut || CTX.aut.mp !== d.mp) { lireAutres(d); }
      if (MET.vue !== d) { lireMeteo(d); }
      brancherAutres(main, d);
      brancherEnregistrement(main, d);
      // Adresse « #BASE/rinex » (Index) : la fiche s'ouvre sur les données RINEX, une seule fois.
      var bloc = st.rinex && CTX.aut && CTX.aut.lu && main.querySelector("[data-rnx-bloc]");
      if (bloc) { st.rinex = false; bloc.focus({ preventScroll: true }); bloc.scrollIntoView({ block: "start" }); }
    }
  }
  function lireOnglet() {
    var p = decodeURIComponent((location.hash || "").replace(/^#/, "")).split("/")[1];
    st.rinex = p === "rinex";
    st.onglet = st.rinex ? "acces" : ONGLETS.indexOf(p) >= 0 ? p : "qualite";
  }
  lireOnglet();

  Vigie.page({ demo: true,
    onglet: "bases.html", sous: "bases.html", titre: { fr: "Base", en: "Base" }, intervalle: 30000,
    charger: charger, contenu: contenu, brancher: brancher
  });
})();
