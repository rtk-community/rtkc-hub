// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, page « Système › Assistant IA » : TOUTE l'IA du hub, à un seul endroit
// (docs/hub-c/assistant-ia.md). De haut en bas :
//   1. l'état en une phrase et l'interrupteur (PATCH /api/v1/ai/reglages), éteint d'origine ;
//   2. « Votre IA » (administrateur) : fournisseur, adresse, clé, modèle (PUT /ai/reglages, POST
//      /ai/reglages/essai, DELETE /ai/reglages/cle) ; aucune IA n'est choisie d'avance ;
//   3. ce qui part, la limite et la dépense du mois ;
//   4. la question et les réponses (POST /ai/apercu puis /ai/ask, GET /ai/requests) : chaque envoi donne le
//      numéro d'un aperçu, et le hub envoie les octets de cet aperçu-là. Un aperçu affiché qui ne vaut plus est
//      refait et montré, avec la raison, avant tout envoi. Sous chaque réponse, « Texte produit par une IA,
//      à vérifier » ;
//   5. « Avancé : IA extérieures » : ce qui est codé et le tableau des essais réels par famille
//      d'IA (FAMILLES_IA), comptes ai1.… (GET/POST/DELETE /api/v1/agents) et leurs
//      propositions (GET /agent/proposals, POST …/approve, …/reject) ; ancre #exterieures ;
//   6. la surveillance automatique du hub, sans IA : des règles fixes (GET /api/v1/fleet/agents).
// La clé tapée ne quitte son champ que vers PUT /ai/reglages : elle n'entre dans aucun brouillon et le
// champ est toujours vide au rendu. Le hub ne la rend jamais (au plus ses 4 derniers caractères).
/* global Vigie, VA, Systeme */
(function () {
  "use strict";
  var S = Systeme;
  // four, adr, saisie : saisies pas encore enregistrées  ; modeles : liste lue au dernier essai ;
  // apercu : { x: réponse de /ai/apercu, q: question, mp: base } de l'aperçu affiché, ou null.
  var st = { filtre: "pending", msg: null, saisie: {}, apercu: null, four: null, modeles: null, plis: {} };
  function saisie(id, v) { return Object.prototype.hasOwnProperty.call(st.saisie, id) ? st.saisie[id] : v; }
  function pli(id, defaut) { return Object.prototype.hasOwnProperty.call(st.plis, id) ? st.plis[id] : defaut; }

  var T = {
    fr: {
      titre: "Assistant IA",
      intro: "Posez une question sur votre réseau à l’IA de votre choix. Elle donne un avis ; une personne décide.",
      // 1. État
      etat: "État", eteint: "L’assistant est éteint. Rien ne part vers une IA.",
      allumeF: function (f, m) { return "L’assistant est allumé : vos questions partent chez " + f + ", modèle " + m + "."; },
      allumeR: function (h, m) { return "L’assistant est allumé, sur une IA de votre réseau (" + h + "), modèle " + m + ". Le hub n’envoie rien hors de votre réseau."; },
      allumer: "Allumer l’assistant IA", origine: "Éteint d’origine : allumé, des données du hub peuvent sortir, et le service est souvent payant.",
      seulAdmin: "Seul un administrateur du hub peut l’allumer ou l’éteindre.",
      manque: { fournisseur: "Pour l’allumer, réglez d’abord votre IA ci-dessous.", adresse: "Pour l’allumer, donnez d’abord l’adresse de votre IA ci-dessous.",
        cle: "Pour l’allumer, collez d’abord la clé de votre IA ci-dessous.", cle_illisible: "La clé enregistrée n’a pas pu être relue : collez-la à nouveau ci-dessous.",
        modele: "Pour l’allumer, choisissez d’abord un modèle ci-dessous." },
      manqueOp: "Aucune IA n’est encore réglée. Un administrateur du hub peut le faire sur cette page.",
      allumeOk: "Assistant allumé.", eteintOk: "Assistant éteint. Plus rien ne part.",
      // 2. Votre IA
      votre: "Votre IA", fournisseur: "Votre fournisseur d’IA", choisissez: "Choisissez…", reseau: "Une IA sur mon réseau", compatible: "Un autre fournisseur compatible OpenAI",
      votreIntro: "Un fournisseur sur internet, ou un programme d’IA qui tourne chez vous.", aucunChoix: "Aucun n’est choisi d’avance.",
      choixServeur: function (f) { return f + " est déjà choisi : une clé posée sur le serveur (ANTHROPIC_API_KEY) existait avant cette page."; },
      choixPage: function (f) { return "Choix enregistré sur cette page\u00a0: " + f + "."; },
      adresse: "Adresse", adresseR: "Adresse de l’ordinateur où tourne l’IA, pas « localhost ». Exemple : http://192.168.1.20:11434/v1",
      adresseC: "Adresse HTTPS donnée par ce fournisseur. Exemple : https://api.exemple.fr/v1",
      cle: "Clé", cleFac: "Clé (facultative)", cleAide: "Une suite de caractères donnée par votre fournisseur, comme un mot de passe. Elle ne sera plus jamais affichée.",
      cleFacAide: "Seulement si votre IA en demande une.", cleGarder: "Laissez vide pour garder la clé enregistrée.", creerCle: function (f) { return "Créer une clé chez " + f; },
      clePage: function (fin, q) { return "Clé enregistrée" + (fin ? ", finit par …" + fin : "") + (q ? ", saisie ici le " + q : "") + "."; },
      cleServeur: "Clé réglée sur le serveur (ANTHROPIC_API_KEY). Elle se retire sur le serveur.",
      cleIllisible: "La clé n’a pas pu être relue, collez-la à nouveau.",
      essayer: "Enregistrer et essayer", retirer: "Retirer la clé", retirerQ: "Retirer la clé ?",
      retirerTxt: "La clé est effacée du hub et l’assistant s’éteint. Pensez aussi à la supprimer chez votre fournisseur si elle ne sert plus.", retiree: "Clé retirée.",
      essaiAide: "L’essai lit la liste des modèles : il n’envoie aucune donnée du hub.",
      changement: function (h) { return "La clé enregistrée sera retirée : elle ne sert que pour " + h + "."; },
      pasHttps: "Cette page n’est pas ouverte en HTTPS : la clé voyagerait en clair jusqu’au hub. Ouvrez le hub en HTTPS avant de la coller.",
      enClair: "Adresse HTTP : les questions et la clé passent en clair sur votre réseau local.",
      localPlus: "Le hub ne peut pas savoir si ce serveur transmet lui-même vos questions ailleurs.",
      sansAdresse: "Donnez l’adresse de votre IA.", sansCle: "Collez la clé de votre fournisseur.",
      res: {
        ok: "La clé marche.", okR: "Votre IA répond.", okC: "Le serveur répond et donne ses modèles. La clé sera vraiment vérifiée à la première question.",
        cle_refusee: function (f) { return "La clé est refusée par " + f + "."; }, injoignable: function (h) { return "Le hub n’arrive pas à joindre " + h + " : internet ou le serveur ne répond pas."; },
        limite: function (f) { return f + " répond, mais limite les demandes. Réessayez plus tard."; }, solde: function (f) { return "La clé est reconnue, mais " + f + " demande de recharger ou d’activer le paiement du compte."; },
        reponse_illisible: "Réponse inattendue : ce n’est peut-être pas la bonne adresse.", liste_absente: "Le serveur répond, mais ne donne pas la liste de ses modèles : écrivez le nom du modèle.",
        rien: " Rien n’a été enregistré.", garde: " Le réglage est enregistré."
      },
      raisons: { vide: "elle est vide", forme: "elle doit ressembler à http://192.168.1.20:11434/v1 ou https://api.exemple.fr/v1", identifiant: "elle ne doit pas contenir d’identifiant ni de mot de passe",
        https: "elle doit commencer par https://", publique: "sans HTTPS, seule une adresse de votre réseau local est permise", privee: "elle mène à votre réseau local : choisissez « Une IA sur mon réseau »",
        interdite: "elle mène au hub lui-même ou à un de ses services" },
      refusAdr: function (r) { return "Adresse refusée : " + r + "."; },
      modele: "Modèle", choisirModele: "Choisissez un modèle", autresModeles: "Voir les autres modèles", modeleAide: "La liste vient de votre fournisseur.", modeleLibre: "Nom du modèle",
      modeleOk: function (m) { return "Modèle : " + m + "."; }, enregistrer: "Enregistrer",
      ou: "Où est gardée la clé", ouTxt: ["Dans la base du hub, chiffrée avec le secret du serveur (JWT_SECRET). Elle ne sert que pour l’adresse affichée ici : changer de fournisseur ou d’adresse l’efface.",
        "Une copie complète du serveur contient la clé chiffrée et le secret : gardez-la comme un mot de passe. Après une restauration complète, la clé marche encore.",
        "La base seule, remise sur un autre serveur, ne permet pas de relire la clé : la page demande de la coller à nouveau.",
        "Une clé réglée sur le serveur (ANTHROPIC_API_KEY) continue de marcher, pour ce fournisseur seulement."],
      // 3. Ce qui part, limite
      part: "Ce qui part", avertTitre: "Avant d’envoyer : ce qui part chez un fournisseur extérieur", avertTitreR: "Avant d’envoyer : ce qui part vers votre IA",
      avertFournisseur: function (f) { return "Fournisseur : " + f + ". Les données quittent ce hub."; }, avertReseau: function (h) { return "Destination : " + h + ", sur votre réseau."; },
      avertPart: "Partent : votre question et un résumé du réseau (noms et état des bases, alertes, code et nombre des rapports d’erreur).",
      avertRetire: "Retirés avant l’envoi : adresses IP, courriels, propriétaires et coordonnées précises des bases ; leur latitude et leur longitude sont arrondies à 0,1° (environ 10 km). Aucune trace de rover ne part.",
      avertDistances: "Si vous indiquez une base, partent aussi la distance à ses bases voisines, à 10 km près, et ses écarts en mètres à sa position de référence.",
      avertListe: "Liste complète",
      avertDetails: ["Résumé de situation : noms et états des bases, scores, alertes ouvertes, code et nombre des rapports d’erreur des dernières 24 h (jamais leur texte), nombre de sessions, état du SSR et des agents internes.",
        "Les textes venus de l’extérieur (message d’une alerte, nom d’une base, télémétrie d’une Station) sont rangés sous la clé « texte_exterieur » et coupés à 300 caractères ; la consigne dit à l’IA de ne pas leur obéir. Rien ne garantit qu’elle ne le fera pas : sa réponse reste un avis à vérifier.",
        "Pour la base indiquée : sa fiche technique et sa suite de messages RTCM. La fiche donne, quand le hub les a calculés, le nom et la distance (à 10 km près) des bases voisines, et les écarts à la position de référence (est, nord, hauteur, en mètres).", "Sont aussi retirés les identifiants matériels.", "Une position écrite dans un texte est retirée sous ses formes courantes, pas sous toutes.", "N’écrivez rien de personnel dans la question."],
      limite: "Limite et dépense", mois: "Ce mois", demandes: function (n) { return n + (n === "1" || n === "0" ? " demande" : " demandes"); }, sur: " sur ",
      jetonsM: function (n) { return n + " jetons"; }, prixInconnu: "Prix inconnu du hub : il compte les demandes et les jetons. Le coût réel est chez votre fournisseur.",
      jetonsAide: "Un jeton est un petit morceau de texte (3 à 4 lettres) : les fournisseurs facturent au jeton.",
      gratuit: "Aucun coût chez un fournisseur : l’IA tourne chez vous. La limite évite de trop occuper cet ordinateur.", sansPrixAvant: function (n) { return "Demandes sans prix connu, absentes de ce total : " + n + "."; }, autresIa: function (n) { return "La limite compte les demandes à l’IA choisie ici. Ce mois, à toutes les IA : " + n + "."; },
      limDemandes: "Demandes par mois, au plus", limMontant: function (d) { return "Dépense par mois, au plus (" + d + ")"; }, limAide: "À la limite, le hub n’envoie plus rien jusqu’au mois suivant.",
      detailPrix: "Détail du prix", parDemande: function (d) { return "Au plus par demande (" + d + ")"; },
      prixTxt: function (a, b, d) { return "Pour un million de jetons : " + a + " " + d + " en entrée, " + b + " " + d + " en sortie."; }, prixSource: function (q) { return "Tarif public relevé le " + q; },
      prixServeur: "Prix réglés sur le serveur (AI_PRICE_IN_EUR_PER_MTOK, AI_PRICE_OUT_EUR_PER_MTOK).", limiteOk: "Limite enregistrée.", nombreFaux: "Donnez un nombre.",
      // 4. Question
      assistant: "Demander à l’assistant", assistantMeta: "un avis, rien n’est appliqué", question: "Votre question", base: "Base concernée (facultatif)",
      demander: "Demander à l’assistant", courte: "Question trop courte (5 caractères au moins).", patience: "L’assistant réfléchit : jusqu’à deux minutes.",
      reponse: function (c) { return "Réponse reçue" + (c ? " (" + c + ")" : "") + "."; }, echecIa: function (m) { return "L’assistant n’a pas répondu : " + m; }, issueInconnue: "Demande partie sans réponse lisible : l’IA a pu la traiter, elle compte dans la limite du mois.",
      reponses: "Réponses", anciennes: "Anciennes réponses", etats: { done: "répondue", pending: "en cours", failed: "échec", refused: "refusée" }, sansPrix: "prix inconnu",
      jetons: function (a, b) { return a + " jetons en entrée, " + b + " en sortie"; },
      // Dire qu'une IA a écrit, et ce que le hub ne voit pas (manuel, § 11)
      mention: "Texte produit par une IA, à vérifier.",
      rappel: "Le hub ne voit pas toutes les pannes, et l’IA ne sait que ce que le hub lui envoie. Si elle répond que tout va bien, vérifiez aussi vous-même.",
      rappelLien: "Les pannes que le hub ne voit pas", rappelAdr: "/manuel#pannes-non-vues",
      // Ce qui est gardé des demandes (durée réglée par l'administrateur, texte réservé)
      garde: "Ce qui est gardé", jours: function (n) { return n + (n === "1" ? " jour" : " jours"); },
      gardeTxt: function (j) { return "Le hub garde chaque question telle qu’elle est partie (adresses IP, courriels et positions masqués), la réponse et l’empreinte du résumé envoyé. Ce texte est effacé après " + j + "."; },
      gardeChiffres: function (j) { return "Les chiffres d’une demande (date, modèle, jetons, coût) restent " + j + " : la limite du mois se compte dessus."; },
      gardeQui: "Seuls les opérateurs et les administrateurs lisent ce texte.",
      gardePlafond: function (j) { return "Le plafond de conservation du hub (" + j + ") l’emporte sur le réglage."; },
      gardeIllisible: "Réglage illisible : 30 jours appliqués.", gardeChamp: "Garder le texte (jours, de 1 à 182)", gardeAide: "Raccourcir la durée efface tout de suite ce qui dépasse.",
      gardeConfid: function (j) { return "Garder plus de " + j + " est un choix de l’administrateur : indiquez-le dans la politique de confidentialité de votre service."; },
      gardeOk: function (j, e) { return "Durée enregistrée : " + j + "." + (e ? " Texte effacé pour " + e + "." : ""); }, gardeFaux: "Donnez un nombre de jours, de 1 à 182.",
      texteReserve: "Le texte des questions et des réponses est réservé aux opérateurs et aux administrateurs.",
      texteEfface: "Texte effacé : la durée gardée est dépassée.", empreinte: "Empreinte du résumé envoyé (SHA-256) : ",
      apercu: "Voir ce qui sera envoyé", apercuTitre: "Ce qui partirait (rien n’est envoyé)", apercuAdresse: "Adresse", apercuModele: "Modèle", apercuEntetes: "En-têtes",
      apercuRetraits: function (n, ch, ip, co, po) { return n + " caractères de contexte · retirés avant l’envoi : " + ch + " champ(s) vidé(s), " + ip + " adresse(s) IP, " + co + " courriel(s), " + po + " position(s) arrondie(s) ou remplacée(s)."; },
      apercuConsigne: "Consigne donnée à l’assistant", apercuMessage: "Message envoyé (résumé de situation et question)", apercuCorps: "Corps complet de la requête, tel qu’il part (JSON)",
      apercuNote: "« Envoyer ce texte » envoie exactement ce corps, une seule fois, dans les 5 minutes. Après, un nouvel aperçu est montré avant tout envoi.",
      apercuSansEnvoi: "Cet aperçu ne peut pas être envoyé : il faut une question de 5 caractères au moins.",
      apercuChange: "La question ou la base a changé : cet aperçu n’est plus le bon. Un nouveau sera montré avant l’envoi.",
      apercuEnvoyer: "Envoyer ce texte", apercuFermer: "Fermer l’aperçu",
      refait: { apercu_inconnu: "Cet aperçu n’est plus disponible (déjà envoyé, réglage changé ou hub redémarré).", apercu_perime: "Cet aperçu avait plus de 5 minutes.",
        apercu_reglage: "Le réglage de l’assistant a changé depuis l’aperçu.", apercu_autre_demande: "La question ou la base a changé depuis l’aperçu." },
      refaitSuite: " Rien n’est parti. Voici le nouvel aperçu : relisez-le, puis envoyez.",
      echec: function (m) { return "Refusé par le hub : " + m; },
      mfa: "Rien n’a été fait : cette action demande la double authentification. Activez-la dans votre compte, puis recommencez.", mfaLien: "Ouvrir mon compte",
      // 5. IA extérieures
      ext: "Avancé : IA extérieures", extTxt: "Une IA extérieure peut lire l’état du réseau et déposer des propositions. Une personne opérateur ou administrateur accepte ou refuse : l’IA n’agit jamais seule.",
      extCode: "Ce qui existe : le programme rtkc-mcp, fourni avec le hub. Un outil d’IA installé sur un ordinateur le lance et lui parle en MCP (une norme ouverte), avec le jeton d’un compte IA. Il n’y a pas d’accès par le web : une IA utilisée dans un navigateur ou une application en ligne ne peut pas encore venir lire le hub.",
      extEssais: "Aucune IA n’a encore été essayée pour de vrai avec ce hub. Ce tableau le dit, famille par famille ; rien n’est garanti tant qu’une ligne dit « non essayé ».",
      extCols: ["Famille d’IA", "Outil installé sur un ordinateur", "Site ou service en ligne"], nonEssaye: "non essayé", pasPossible: "pas encore possible",
      extFamilles: ["Claude (Anthropic)", "ChatGPT, Codex (OpenAI)", "Le Chat (Mistral AI)", "Gemini (Google)", "IA installée chez vous (Ollama, LM Studio…)"],
      extInd: "Indépendant de l’interrupteur ci-dessus : ici, c’est l’IA extérieure qui vient lire le hub, avec son propre compte.",
      comptes: "Comptes IA", aucunIa: "Aucun compte IA.", iaInconnus: "liste indisponible", comptesReserves: "La liste des comptes IA est réservée à l’administrateur du hub.",
      cleIa: function (id) { return "clé ai1.••••••••" + String(id).slice(-3); }, propose: "propose · ne décide pas", expire: "expiré",
      nouveauIa: "Nouveau compte IA", revoquerIa: "Révoquer un compte IA…", nomIa: "Nom", missions: "Missions", echeance: "Échéance du jeton (jours, 1 à 365)",
      jetonIa: function (n) { return "Jeton du compte IA « " + n + " »"; }, jetonTxt: "À déposer dans la configuration de l’IA extérieure (variable d’environnement ou fichier 0600), jamais dans une conversation, une adresse ou un dépôt. Il ne sera plus affiché. L’adresse du hub (HUB_URL) y commence par https:// ; http:// n’est accepté que si l’outil tourne sur l’ordinateur du hub.",
      annuler: "Annuler", creer: "Créer", revoquer: "Révoquer", revoque: "Compte IA révoqué.", choisir: "Compte IA", fermer: "Fermer",
      props: "Propositions", attente: "Propositions en attente", voirAttente: function (n) { return n > 1 ? "Voir les propositions" : "Voir la proposition"; }, acceptees: "Acceptées cette semaine", refusees: "Refusées cette semaine", propsInconnues: "propositions indisponibles",
      afficher: "Afficher", enAttente: "en attente", toutes: "toutes", aucune: "Aucune proposition en attente.", aucuneTout: "Aucune proposition.",
      introProps: "Rien n’est fait sans la validation d’un opérateur. Une action approuvée est faite à votre nom, le numéro de la proposition en motif.",
      statuts: { pending: "en attente", approved: "approuvée", noted: "lue", rejected: "refusée", failed: "échec", expired: "périmée" },
      genres: { note: "note d’analyse", set_state: "état de la base", station_message: "message à la station", engine_toggle: "moteur PPP/RTK", ack_alert: "acquitter une alerte" },
      niveaux: { critical: "critique", warning: "avertissement", info: "information" }, alerteClose: "déjà close", alerteAbsente: "alerte introuvable",
      deuxPoints: " : ", perimee7: "plus de 7 jours sans réponse", perimeeCompte: "compte IA échu ou retiré",
      action: "Action proposée : ", mentionStation: function (m) { return "Le hub ajoute à la fin du message : « " + m + " ». Le nom de votre compte n’est pas envoyé à la Station."; }, elements: "éléments fournis", approuver: "Approuver et exécuter", lue: "Marquer comme lue", refuser: "Refuser",
      par: function (s, q, w) { return s + " par " + q + " · " + w; }, traitee: "Proposition traitée.", echecAction: function (m) { return "Échec de l’action : " + m; }, refusee: "Proposition refusée.",
      // 6. Surveillance automatique
      interne: "Surveillance automatique du hub (sans IA)", interneMeta: "des règles fixes, pas une IA", interneToujours: "Toujours en marche, sans IA, sans clé et sans coût : ce sont des règles fixes du hub. Rien à activer.",
      para: function (p) { return "Elle rapproche les verdicts des bases et les diagnostics des Stations. Quand un même problème touche au moins 2 bases et " + p + " % des bases suivies, c’est un <b>mode commun</b> : cause extérieure (constellation, ionosphère, caster central…). Alors aucune action automatique."; },
      aujourdhui: "Aujourd’hui", maintenant: "Maintenant", aucunMode: "Aucun mode commun.", rienCompare: "Aucune base suivie : il n’y a rien à rapprocher pour l’instant.",
      muettes: function (n) { return n > 1 ? " Les " + n + " bases muettes ont des causes locales différentes." : n === 1 ? " La base muette a une cause locale." : ""; },
      modeEnCours: function (e) { return "Mode commun « " + e.label + " » sur " + e.count + " bases sur " + e.total + " : " + e.cause + "."; },
      inconnuT: "Donnée inconnue", inconnu: "La surveillance n’a pas pu être lue. La valeur n’est pas zéro : elle n’est pas connue.", reglInconnu: "Le réglage de l’assistant n’a pas pu être lu.", reessayerL: "Réessayer",
      diag: "Diagnostics des Stations", diagMeta: "rendus par les agents des Stations",
      diagCols: ["Base", "Diagnostics", "Ciel appris", "Rendu"], rien: "rien à signaler"
    },
    en: {
      titre: "AI assistant",
      intro: "Ask the AI of your choice a question about your network. It gives advice; a person decides.",
      etat: "State", eteint: "The assistant is off. Nothing is sent to an AI.",
      allumeF: function (f, m) { return "The assistant is on: your questions go to " + f + ", model " + m + "."; },
      allumeR: function (h, m) { return "The assistant is on, using an AI on your network (" + h + "), model " + m + ". The hub sends nothing outside your network."; },
      allumer: "Turn on the AI assistant", origine: "Off by default: when on, hub data may leave, and the service usually costs money.",
      seulAdmin: "Only a hub administrator can turn it on or off.",
      manque: { fournisseur: "To turn it on, first set up your AI below.", adresse: "To turn it on, first give the address of your AI below.",
        cle: "To turn it on, first paste the key of your AI below.", cle_illisible: "The saved key could not be read again: paste it again below.",
        modele: "To turn it on, first choose a model below." },
      manqueOp: "No AI is set up yet. A hub administrator can do it on this page.",
      allumeOk: "Assistant turned on.", eteintOk: "Assistant turned off. Nothing is sent any more.",
      votre: "Your AI", fournisseur: "Your AI provider", choisissez: "Choose…", reseau: "An AI on my network", compatible: "Another OpenAI-compatible provider",
      votreIntro: "A provider on the internet, or an AI program running at your place.", aucunChoix: "None is chosen in advance.",
      choixServeur: function (f) { return f + " is already chosen: a key set on the server (ANTHROPIC_API_KEY) existed before this page."; },
      choixPage: function (f) { return "Choice saved on this page: " + f + "."; },
      adresse: "Address", adresseR: "Address of the computer running the AI, not “localhost”. Example: http://192.168.1.20:11434/v1",
      adresseC: "HTTPS address given by this provider. Example: https://api.example.com/v1",
      cle: "Key", cleFac: "Key (optional)", cleAide: "A string of characters given by your provider, like a password. It will never be shown again.",
      cleFacAide: "Only if your AI asks for one.", cleGarder: "Leave empty to keep the saved key.", creerCle: function (f) { return "Create a key at " + f; },
      clePage: function (fin, q) { return "Key saved" + (fin ? ", ends with …" + fin : "") + (q ? ", entered here on " + q : "") + "."; },
      cleServeur: "Key set on the server (ANTHROPIC_API_KEY). It is removed on the server.",
      cleIllisible: "The key could not be read again, paste it again.",
      essayer: "Save and test", retirer: "Remove the key", retirerQ: "Remove the key?",
      retirerTxt: "The key is erased from the hub and the assistant is turned off. Also delete it at your provider if it is no longer needed.", retiree: "Key removed.",
      essaiAide: "The test reads the list of models: it sends no hub data.",
      changement: function (h) { return "The saved key will be removed: it only works for " + h + "."; },
      pasHttps: "This page is not opened over HTTPS: the key would travel unencrypted to the hub. Open the hub over HTTPS before pasting it.",
      enClair: "HTTP address: questions and key travel unencrypted on your local network.",
      localPlus: "The hub cannot know whether that server passes your questions on elsewhere.",
      sansAdresse: "Give the address of your AI.", sansCle: "Paste your provider’s key.",
      res: {
        ok: "The key works.", okR: "Your AI answers.", okC: "The server answers and gives its models. The key will really be checked at the first question.",
        cle_refusee: function (f) { return "The key is refused by " + f + "."; }, injoignable: function (h) { return "The hub cannot reach " + h + ": the internet or the server does not answer."; },
        limite: function (f) { return f + " answers, but limits requests. Try again later."; }, solde: function (f) { return "The key is recognised, but " + f + " asks you to top up or enable payment on the account."; },
        reponse_illisible: "Unexpected answer: this may not be the right address.", liste_absente: "The server answers, but does not list its models: type the model name.",
        rien: " Nothing was saved.", garde: " The setting is saved."
      },
      raisons: { vide: "it is empty", forme: "it must look like http://192.168.1.20:11434/v1 or https://api.example.com/v1", identifiant: "it must not contain a user name or password",
        https: "it must start with https://", publique: "without HTTPS, only an address on your local network is allowed", privee: "it leads to your local network: choose “An AI on my network”",
        interdite: "it leads to the hub itself or to one of its services" },
      refusAdr: function (r) { return "Address refused: " + r + "."; },
      modele: "Model", choisirModele: "Choose a model", autresModeles: "Show the other models", modeleAide: "The list comes from your provider.", modeleLibre: "Model name",
      modeleOk: function (m) { return "Model: " + m + "."; }, enregistrer: "Save",
      ou: "Where the key is kept", ouTxt: ["In the hub database, encrypted with the server secret (JWT_SECRET). It only works for the address shown here: changing provider or address erases it.",
        "A full server backup contains the encrypted key and the secret: keep it like a password. After a full restore, the key still works.",
        "The database alone, restored on another server, does not allow the key to be read: the page asks you to paste it again.",
        "A key set on the server (ANTHROPIC_API_KEY) keeps working, for that provider only."],
      part: "What is sent", avertTitre: "Before sending: what goes to an outside provider", avertTitreR: "Before sending: what goes to your AI",
      avertFournisseur: function (f) { return "Provider: " + f + ". The data leaves this hub."; }, avertReseau: function (h) { return "Destination: " + h + ", on your network."; },
      avertPart: "Sent: your question and a network summary (base names and states, alerts, code and count of error reports).",
      avertRetire: "Removed before sending: IP addresses, e-mail addresses, owners and precise base coordinates; their latitude and longitude are rounded to 0.1° (about 10 km). No rover track is sent.",
      avertDistances: "If you give a base, the distance to its neighbouring bases, to the nearest 10 km, and its offsets in metres from its reference position are sent too.",
      avertListe: "Full list",
      avertDetails: ["Situation summary: base names and states, scores, open alerts, code and count of the error reports of the last 24 h (never their text), session counts, SSR and internal agents status.",
        "Text from outside the hub (an alert message, a base name, a Station’s telemetry) is placed under the “texte_exterieur” key and cut to 300 characters; the instructions tell the AI not to obey it. Nothing guarantees that it will not: its answer remains advice to check.",
        "For the base given: its technical record and its RTCM message suite. When the hub has computed them, the record gives the name and distance (to the nearest 10 km) of neighbouring bases, and the offsets from the reference position (east, north, height, in metres).", "Hardware identifiers are also removed.", "A position written in a text is removed in its usual forms, not in all of them.", "Do not write anything personal in the question."],
      limite: "Limit and spending", mois: "This month", demandes: function (n) { return n + (n === "1" ? " request" : " requests"); }, sur: " of ",
      jetonsM: function (n) { return n + " tokens"; }, prixInconnu: "Price unknown to the hub: it counts requests and tokens. The real cost is at your provider.",
      jetonsAide: "A token is a small piece of text (3 to 4 letters): providers charge per token.",
      gratuit: "No provider cost: the AI runs at your place. The limit keeps that computer from being overused.", sansPrixAvant: function (n) { return "Requests with no known price, not in this total: " + n + "."; }, autresIa: function (n) { return "The limit counts requests to the AI chosen here. This month, to all AIs: " + n + "."; },
      limDemandes: "Requests per month, at most", limMontant: function (d) { return "Spending per month, at most (" + d + ")"; }, limAide: "At the limit, the hub sends nothing more until next month.",
      detailPrix: "Price details", parDemande: function (d) { return "At most per request (" + d + ")"; },
      prixTxt: function (a, b, d) { return "For one million tokens: " + a + " " + d + " in, " + b + " " + d + " out."; }, prixSource: function (q) { return "Public price read on " + q; },
      prixServeur: "Prices set on the server (AI_PRICE_IN_EUR_PER_MTOK, AI_PRICE_OUT_EUR_PER_MTOK).", limiteOk: "Limit saved.", nombreFaux: "Give a number.",
      assistant: "Ask the assistant", assistantMeta: "advice, nothing is applied", question: "Your question", base: "Base concerned (optional)",
      demander: "Ask the assistant", courte: "Question too short (5 characters at least).", patience: "The assistant is thinking: up to two minutes.",
      reponse: function (c) { return "Answer received" + (c ? " (" + c + ")" : "") + "."; }, echecIa: function (m) { return "The assistant did not answer: " + m; }, issueInconnue: "Request sent without a readable answer: the AI may have processed it, so it counts towards the monthly limit.",
      reponses: "Answers", anciennes: "Earlier answers", etats: { done: "answered", pending: "in progress", failed: "failed", refused: "refused" }, sansPrix: "price unknown",
      jetons: function (a, b) { return a + " input tokens, " + b + " output"; },
      mention: "Text produced by an AI, to be checked.",
      rappel: "The hub does not see every failure, and the AI only knows what the hub sends it. If it answers that all is well, check for yourself too.",
      rappelLien: "The failures the hub does not see", rappelAdr: "/help#unseen-failures",
      garde: "What is kept", jours: function (n) { return n + (n === "1" ? " day" : " days"); },
      gardeTxt: function (j) { return "The hub keeps each question as it was sent (IP addresses, e-mail addresses and positions masked), the answer and the fingerprint of the summary sent. This text is erased after " + j + "."; },
      gardeChiffres: function (j) { return "The figures of a request (date, model, tokens, cost) stay " + j + ": the monthly limit is counted on them."; },
      gardeQui: "Only operators and administrators read this text.",
      gardePlafond: function (j) { return "The hub’s retention cap (" + j + ") overrides the setting."; },
      gardeIllisible: "Unreadable setting: 30 days applied.", gardeChamp: "Keep the text (days, 1 to 182)", gardeAide: "A shorter duration erases what exceeds it at once.",
      gardeConfid: function (j) { return "Keeping more than " + j + " is the administrator’s choice: say so in your service’s privacy policy."; },
      gardeOk: function (j, e) { return "Duration saved: " + j + "." + (e ? " Text erased for " + e + "." : ""); }, gardeFaux: "Give a number of days, from 1 to 182.",
      texteReserve: "The text of questions and answers is reserved for operators and administrators.",
      texteEfface: "Text erased: the retention period has passed.", empreinte: "Fingerprint of the summary sent (SHA-256): ",
      apercu: "Show what will be sent", apercuTitre: "What would be sent (nothing is sent)", apercuAdresse: "Address", apercuModele: "Model", apercuEntetes: "Headers",
      apercuRetraits: function (n, ch, ip, co, po) { return n + " characters of context · removed before sending: " + ch + " field(s) emptied, " + ip + " IP address(es), " + co + " e-mail address(es), " + po + " position(s) rounded or replaced."; },
      apercuConsigne: "Instructions given to the assistant", apercuMessage: "Message sent (situation summary and question)", apercuCorps: "Full request body, as it is sent (JSON)",
      apercuNote: "“Send this text” sends exactly this body, only once, within 5 minutes. After that, a new preview is shown before anything is sent.",
      apercuSansEnvoi: "This preview cannot be sent: a question of at least 5 characters is needed.",
      apercuChange: "The question or the base has changed: this preview is no longer the right one. A new one will be shown before sending.",
      apercuEnvoyer: "Send this text", apercuFermer: "Close the preview",
      refait: { apercu_inconnu: "This preview is no longer available (already sent, setting changed or hub restarted).", apercu_perime: "This preview was more than 5 minutes old.",
        apercu_reglage: "The assistant setting changed since the preview.", apercu_autre_demande: "The question or the base changed since the preview." },
      refaitSuite: " Nothing was sent. Here is the new preview: read it, then send.",
      echec: function (m) { return "Refused by the hub: " + m; },
      mfa: "Nothing was done: this action requires two-factor authentication. Enable it in your account, then try again.", mfaLien: "Open my account",
      ext: "Advanced: outside AIs", extTxt: "An outside AI can read the network state and file proposals. An operator or administrator accepts or refuses: the AI never acts alone.",
      extCode: "What exists: the rtkc-mcp program, shipped with the hub. An AI tool installed on a computer starts it and talks to it in MCP (an open standard), with the token of an AI account. There is no web access: an AI used in a browser or an online app cannot come and read the hub yet.",
      extEssais: "No AI has been tried for real with this hub yet. This table says so, family by family; nothing is guaranteed while a row says “not tried”.",
      extCols: ["AI family", "Tool installed on a computer", "Website or online service"], nonEssaye: "not tried", pasPossible: "not possible yet",
      extFamilles: ["Claude (Anthropic)", "ChatGPT, Codex (OpenAI)", "Le Chat (Mistral AI)", "Gemini (Google)", "AI installed on your premises (Ollama, LM Studio…)"],
      extInd: "Independent of the switch above: here, the outside AI comes and reads the hub, with its own account.",
      comptes: "AI accounts", aucunIa: "No AI account.", iaInconnus: "list unavailable", comptesReserves: "The list of AI accounts is kept for the hub administrator.",
      cleIa: function (id) { return "key ai1.••••••••" + String(id).slice(-3); }, propose: "proposes · does not decide", expire: "expired",
      nouveauIa: "New AI account", revoquerIa: "Revoke an AI account…", nomIa: "Name", missions: "Missions", echeance: "Token lifetime (days, 1 to 365)",
      jetonIa: function (n) { return "Token of the AI account “" + n + "”"; }, jetonTxt: "Put it in the outside AI’s configuration (environment variable or 0600 file), never in a conversation, an address or a repository. It will not be shown again. The hub address (HUB_URL) there starts with https://; http:// is only accepted when the tool runs on the hub’s own computer.",
      annuler: "Cancel", creer: "Create", revoquer: "Revoke", revoque: "AI account revoked.", choisir: "AI account", fermer: "Close",
      props: "Proposals", attente: "Pending proposals", voirAttente: function (n) { return n > 1 ? "See the proposals" : "See the proposal"; }, acceptees: "Accepted this week", refusees: "Refused this week", propsInconnues: "proposals unavailable",
      afficher: "Show", enAttente: "pending", toutes: "all", aucune: "No pending proposal.", aucuneTout: "No proposal.",
      introProps: "Nothing is done without an operator’s approval. An approved action is done in your name, with the proposal number as the reason.",
      statuts: { pending: "pending", approved: "approved", noted: "read", rejected: "refused", failed: "failed", expired: "expired" },
      genres: { note: "analysis note", set_state: "base state", station_message: "message to the station", engine_toggle: "PPP/RTK engine", ack_alert: "acknowledge an alert" },
      niveaux: { critical: "critical", warning: "warning", info: "information" }, alerteClose: "already closed", alerteAbsente: "alert not found",
      deuxPoints: ": ", perimee7: "no answer for more than 7 days", perimeeCompte: "AI account expired or revoked",
      action: "Proposed action: ", mentionStation: function (m) { return "The hub adds at the end of the message: “" + m + "” (written with an AI, approved by an operator). Your account name is not sent to the Station."; }, elements: "evidence provided", approuver: "Approve and run", lue: "Mark as read", refuser: "Refuse",
      par: function (s, q, w) { return s + " by " + q + " · " + w; }, traitee: "Proposal handled.", echecAction: function (m) { return "Action failed: " + m; }, refusee: "Proposal refused.",
      interne: "The hub’s automatic monitoring (no AI)", interneMeta: "fixed rules, not an AI", interneToujours: "Always running, with no AI, no key and no cost: these are fixed rules of the hub. Nothing to turn on.",
      para: function (p) { return "It matches base verdicts with Station diagnostics. When the same problem hits at least 2 bases and " + p + " % of followed bases, it is a <b>common mode</b> : an outside cause (constellation, ionosphere, central caster…). Then no automatic action."; },
      aujourdhui: "Today", maintenant: "Now", aucunMode: "No common mode.", rienCompare: "No base followed: there is nothing to match yet.",
      muettes: function (n) { return n > 1 ? " The " + n + " silent bases have different local causes." : n === 1 ? " The silent base has a local cause." : ""; },
      modeEnCours: function (e) { return "Common mode “" + e.label + "” on " + e.count + " bases out of " + e.total + ": " + e.cause + "."; },
      inconnuT: "Data unknown", inconnu: "The monitoring could not be read. The value is not zero: it is not known.", reglInconnu: "The assistant setting could not be read.", reessayerL: "Try again",
      diag: "Station diagnostics", diagMeta: "given by the Station agents",
      diagCols: ["Base", "Diagnostics", "Sky learnt", "Given"], rien: "nothing to report"
    }
  };
  // Constats des agents des Stations (DIAG_LABEL).
  var DIAG = {
    "diag.power": ["Alimentation insuffisante", "Insufficient power"], "diag.power_past": ["Sous-tension passée", "Past undervoltage"],
    "diag.internet": ["Accès internet coupé", "Internet access cut"], "diag.casters": ["Caster injoignable", "Caster unreachable"],
    "flux.caster_auth": ["Identifiants refusés par le caster", "Credentials refused by the caster"],
    "flux.caster_mount": ["Point de montage inconnu du caster", "Mountpoint unknown to the caster"],
    "flux.caster_mount_taken": ["Point de montage déjà alimenté", "Mountpoint already fed"],
    "diag.receiver_down": ["Récepteur injoignable", "Receiver unreachable"], "diag.receiver_silent": ["Récepteur relié mais muet", "Receiver linked but silent"],
    "diag.receiver_flapping": ["Récepteur qui décroche", "Receiver dropping out"], "diag.antenna_group": ["Antenne ou câble commun", "Shared antenna or cable"],
    "diag.receiver_rf": ["Câble d’un récepteur", "A receiver’s cable"], "diag.antenna": ["Signal affaibli sur toutes les bandes", "Weak signal on all bands"],
    "diag.sky": ["Moins de satellites que d’habitude", "Fewer satellites than usual"], "diag.heat": ["Surchauffe prévue", "Overheating expected"],
    "diag.disk": ["Disque bientôt plein", "Disk nearly full"], "diag.memory": ["Mémoire de la station en hausse", "Station memory rising"],
    "diag.cpu": ["Processeur saturé", "Processor saturated"], "diag.clock": ["Horloge non synchronisée", "Clock not synchronised"],
    "diag.latency": ["Latence du flux en hausse", "Stream latency rising"], "diag.local_output": ["Sortie locale en erreur", "Local output failing"],
    "diag.position": ["Position du récepteur différente de la déclarée", "Receiver position differs from the declared one"],
    "diag.position_hub": ["Antenne déplacée selon le hub", "Antenna moved according to the hub"],
    "diag.fix_changed": ["Position fixe du récepteur changée", "Receiver fixed position changed"],
    "diag.push": ["Envoi des enregistrements en échec", "Recording upload failing"], "diag.records": ["Enregistrement arrêté", "Recording stopped"]
  };
  function diagLibelle(c, lg) {
    if (DIAG[c]) { return DIAG[c][lg === "en" ? 1 : 0]; }
    var p = String(c).split(":");
    if (p[0] === "diag.constellation") { return lg === "en" ? p[1] + " missing from the stream" : p[1] + " absent du flux"; }
    if (p[0] === "diag.interference") { return lg === "en" ? "Probable jamming (band " + p[1] + ")" : "Brouillage probable (bande " + p[1] + ")"; }
    return c;
  }
  var NIV = { critical: "err", warning: "warn" };

  function operateur(me) { return !!me && (me.role === "operator" || me.role === "admin"); }
  function admin(me) { return !!me && me.role === "admin"; }
  function dansSemaine(v) { var d = VA.date(v); return d && Date.now() - d.getTime() <= 7 * 86400000; }
  function lignes(l) { return '<ul style="margin:6px 0 0;padding-left:18px">' + l.map(function (x) { return "<li>" + VA.esc(x) + "</li>"; }).join("") + "</ul>"; }
  function deplier(id, titre, corps, defaut) {
    return '<details data-pli="' + id + '"' + (pli(id, defaut) ? " open" : "") + ' style="margin-top:14px;font-size:13.5px;line-height:1.55;color:var(--ink2)"><summary style="cursor:pointer;font-weight:600;color:var(--ink);line-height:32px">' + titre + "</summary>" + corps + "</details>";
  }
  function rangee(b) { return '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + b + "</div>"; }

  // ---- fournisseur choisi : celui de l'écran (st.four) ou celui qui est enregistré
  function regl(d) { return VA.enErreur(d.regl) || !d.regl ? null : d.regl; }
  function fiche(r, id) { return (r.fournisseurs || []).filter(function (f) { return f.id === id; })[0] || null; }
  function nomDe(t, f) { return !f ? "" : f.id === "reseau" ? t.reseau : f.id === "compatible" ? t.compatible : f.nom; }
  // Nom dans une phrase : une marque, ou l'hôte de l'adresse saisie.
  function nomPhrase(r, id, hote) { var f = fiche(r, id); return f && f.adresse ? f.nom : hote || r.hote || "?"; }
  function hoteDe(a) { var m = /^[a-z]+:\/\/([^/?#]+)/i.exec(String(a || "").trim()); return m ? m[1] : String(a || "").trim(); }
  function devise(x) { return x === "EUR" ? "€" : "$"; }

  // ---- 1. état et interrupteur
  function carteEtat(lg, t, d, r) {
    var esc = VA.esc, ad = admin(d.me);
    var phrase = !r.actif ? t.eteint : r.local ? t.allumeR(r.hote, r.modele) : t.allumeF(nomPhrase(r, r.fournisseur), r.modele);
    var peut = ad && (r.actif || r.pret);
    var sous = r.actif && r.pret ? (r.local ? t.localPlus : ad ? t.origine : t.seulAdmin) : r.manque ? (ad ? t.manque[r.manque] || "" : t.manqueOp) : ad ? t.origine : t.seulAdmin;
    return '<section class="p c12" id="ia-etat">' + '<div style="display:flex;gap:16px 24px;align-items:center;flex-wrap:wrap"><div style="flex:1 1 260px;min-width:0">' +
      '<h2 id="ia-phrase" style="margin:0;font-family:' + S.DISP + ';font-size:20px;font-weight:600;line-height:1.35;overflow-wrap:anywhere">' + esc(phrase) + "</h2>" +
      '<p id="ia-sous" style="margin:8px 0 0;font-size:13.5px;line-height:1.5;color:var(--ink2)">' + esc(sous) + "</p>" +
      (r.actif && r.manque === "cle_illisible" ? VA.message("warn", t.cleIllisible) : "") + "</div>" +
      '<div id="ia-inter" style="flex:none">' + S.interrupteur(r.actif, t.allumer, peut ? { act: "basculer", donnee: !r.actif, cle: "ia", grand: true } : { grand: true }) + "</div></div>" +
      '<div id="ia-msg-etat" aria-live="polite">' + annonce("etat") + "</div></section>";
  }
  // Message d'une carte, posé par une action et gardé jusqu'à l'action suivante.
  function annonce(ou) { return st.msg && st.msg.ou === ou ? '<div style="margin-top:14px">' + VA.message(st.msg.sorte, st.msg.texte) + (st.msg.lien ? '<p style="margin:10px 0 0;font-size:14px"><a href="compte.html" style="color:var(--ink);text-decoration:underline">' + VA.esc(st.msg.lien) + "</a></p>" : "") + "</div>" : ""; }

  // ---- 2. votre IA
  function texteEssai(t, r, e) {
    var x = t.res, nom = nomPhrase(r, e.four, e.hote), txt;
    if (e.code === "adresse_refusee") { return ["err", t.refusAdr(t.raisons[e.raison] || e.raison) + x.rien]; }
    if (e.code === "ok") { return ["ok", e.four === "reseau" ? x.okR : e.four === "compatible" ? x.okC : x.ok]; }
    if (e.code === "cle_refusee") { return ["err", x.cle_refusee(nom) + (e.enregistre === false ? x.rien : "")]; }
    if (e.code === "injoignable") { txt = x.injoignable(e.hote || r.hote || nom); }
    else if (e.code === "limite" || e.code === "solde") { txt = x[e.code](nom); }
    else { txt = x[e.code] || x.reponse_illisible; }
    return ["warn", txt + (e.enregistre ? x.garde : "")];
  }
  function carteVotre(lg, t, d, r) {
    var esc = VA.esc, id = st.four === null ? (r.fournisseur || "") : st.four, f = fiche(r, id), meme = id === (r.fournisseur || "");
    var pris = r.fournisseur && nomDe(t, fiche(r, r.fournisseur));
    var origine = !pris ? t.aucunChoix : (r.cle || {}).origine === "serveur" ? t.choixServeur(pris) : t.choixPage(pris);
    var c = VA.para('<span id="ia-origine">' + esc(t.votreIntro + " " + origine) + "</span>") + '<div class="fg">' + VA.champ(t.fournisseur, id, { id: "ia-four",
      options: [["", t.choisissez]].concat((r.fournisseurs || []).map(function (x) { return [x.id, nomDe(t, x)]; })) }) + "</div>";
    if (!f) { return VA.carte("chip", t.votre, "", c + '<div id="ia-msg-votre" aria-live="polite">' + annonce("votre") + "</div>" + ou(t), "c7", ' id="ia-votre"'); }
    var libre = !f.adresse, cle = r.cle || {}, garde = meme && cle.presente;
    if (libre) {
      c += '<div class="fg" style="margin-top:14px">' + VA.champ(t.adresse, saisie("ia-adr", meme ? r.adresse : ""), { id: "ia-adr", max: 300, aide: f.reseau ? t.adresseR : t.adresseC }) + "</div>";
    } else { c += '<div style="margin-top:14px">' + VA.cv(t.adresse, esc(f.adresse)) + "</div>"; }
    if (f.reseau && meme && r.en_clair) { c += VA.note(esc(t.enClair)); }
    if (f.reseau && !(meme && r.actif)) { c += VA.note(esc(t.localPlus)); }
    if (garde) { c += '<p id="ia-cle-etat" style="margin:14px 0 0;font-size:14px;color:var(--ink)">' + esc(cle.origine === "serveur" ? t.cleServeur : t.clePage(cle.fin, cle.saisie_le ? S.dateHeure(cle.saisie_le, lg) : "")) + "</p>"; }
    if (meme && cle.illisible) { c += '<div style="margin-top:14px">' + VA.message("warn", t.cleIllisible) + "</div>"; }
    c += '<div class="fg" style="margin-top:14px">' + VA.champ(f.cle_requise ? t.cle : t.cleFac, "", { id: "ia-cle", type: "password", auto: "new-password", max: 512, aide: garde ? t.cleGarder : f.cle_requise ? t.cleAide : t.cleFacAide }) + "</div>";
    if (f.lien_cle) { c += '<p style="margin:10px 0 0;font-size:14px"><a href="' + esc(f.lien_cle) + '" target="_blank" rel="noopener noreferrer" style="color:var(--ink);font-weight:600;text-decoration:underline">' + esc(t.creerCle(f.nom)) + "</a></p>"; }
    if (location.protocol !== "https:" && location.hostname !== "127.0.0.1" && location.hostname !== "localhost") { c += '<div style="margin-top:14px">' + VA.message("warn", t.pasHttps) + "</div>"; }
    // La clé enregistrée ne sert que pour son adresse : dit avant d'enregistrer.
    var perdue = cle.origine === "page", ancien = fiche(r, r.fournisseur);
    c += '<p id="ia-perdue" role="status"' + (perdue && !meme ? "" : " hidden") + ' style="margin:14px 0 0;font-size:13.5px;color:var(--warnt)">' + esc(t.changement(ancien && ancien.adresse ? hoteDe(ancien.adresse) : r.hote)) + "</p>";
    c += rangee(VA.bouton(t.essayer, { plein: true, icone: "check", attrs: ' id="ia-essayer"' }) + (meme && cle.origine === "page" ? VA.bouton(t.retirer, { attrs: ' id="ia-retirer"' }) : "")) + VA.note(esc(t.essaiAide));
    c += '<div id="ia-msg-votre" aria-live="polite">' + annonce("votre") + "</div>";
    if (meme) { c += modele(t, r); }
    return VA.carte("chip", t.votre, "", c + ou(t), "c7", ' id="ia-votre"');
  }
  function ou(t) { return deplier("ou", t.ou, lignes(t.ouTxt)); }
  // Modèle : la liste lue chez le fournisseur ; champ libre seulement si elle manque.
  function modele(t, r) {
    var l = st.modeles, c = "";
    if (l && l.length) {
      var ids = l.map(function (m) { return m.id; }), o = l.map(function (m) { return [m.id, m.nom || m.id]; });
      if (r.modele && ids.indexOf(r.modele) < 0) { o.unshift([r.modele, r.modele]); }
      if (!r.modele) { o.unshift(["", t.choisirModele]); }
      c = VA.champ(t.modele, r.modele || "", { id: "ia-modele", options: o, aide: t.modeleAide });
    } else if (l) {
      c = VA.champ(t.modeleLibre, saisie("ia-modele-libre", r.modele || ""), { id: "ia-modele-libre", max: 100 });
      return '<div class="fg" style="margin-top:14px">' + c + "</div>" + rangee(VA.bouton(t.enregistrer, { attrs: ' id="ia-modele-ok"' }));
    } else {
      return '<div style="margin-top:14px">' + VA.cv(t.modele, r.modele ? VA.esc(r.modele) : "—") + "</div>" + rangee(VA.bouton(r.modele ? t.autresModeles : t.choisirModele, { attrs: ' id="ia-lister"' }));
    }
    return '<div class="fg" style="margin-top:14px">' + c + "</div>";
  }

  // ---- 3. ce qui part (à côté de la question, ou seul tant que l'assistant est éteint)
  function avertissement(t, r) {
    var c = "var(--warn)", f = r.fournisseur && nomPhrase(r, r.fournisseur) + (r.fournisseur === "anthropic" ? t.avertTitre.indexOf("Before") === 0 ? " (Messages API)" : " (API Messages)" : "");
    var l = (f ? [r.local ? t.avertReseau(r.hote) : t.avertFournisseur(f)] : []).concat([t.avertPart, t.avertRetire, t.avertDistances]);
    return '<div id="ag-avertissement" role="note" style="margin:0 0 12px;padding:12px 14px;border-radius:12px;font-size:13.5px;line-height:1.5;border:1px solid color-mix(in srgb,' +
      c + " 45%,transparent);background:color-mix(in srgb," + c + ' 10%,transparent);color:var(--ink)"><b>' + VA.esc(r.local ? t.avertTitreR : t.avertTitre) + "</b>" + lignes(l) + deplier("part", t.avertListe, lignes(t.avertDetails)) + "</div>";
  }
  function carteLimite(lg, t, d, r) {
    var esc = VA.esc, m = r.mois || {}, p = r.prix || {}, l = r.limite || {}, ad = admin(d.me);
    var n = VA.nb(Number(m.demandes) || 0, lg), jt = VA.nb((Number(m.jetons_entree) || 0) + (Number(m.jetons_sortie) || 0), lg);
    var argent = l.type === "montant", ici = typeof m.demandes_ia === "number" ? m.demandes_ia : Number(m.demandes) || 0, dv = devise(p.devise), somme = function (v) { var x = VA.nb(Number(v) || 0, lg, 2); return lg === "en" && dv === "$" ? "$" + x : x + " " + dv; };
    var c = VA.cv(t.mois, '<span id="ia-mois">' + (argent ? somme(m.cout) + t.sur + somme(l.valeur) + " · " + t.demandes(n) : t.demandes(VA.nb(ici, lg)) + t.sur + VA.nb(Number(l.valeur) || 0, lg) + " · " + t.jetonsM(jt)) + "</span>") +
      VA.note(esc(argent ? t.limAide : r.local ? t.gratuit : t.prixInconnu));
    if (!argent && Number(m.demandes) > ici) { c += VA.note('<span id="ia-toutes">' + esc(t.autresIa(n)) + "</span>"); }
    if (argent && Number(m.demandes_sans_prix) > 0) { c += VA.note(esc(t.sansPrixAvant(VA.nb(Number(m.demandes_sans_prix), lg)))); }
    if (ad) {
      c += '<div class="fg" style="margin-top:14px">' + (argent ? VA.champ(t.limMontant(dv), saisie("ia-lim", l.valeur), { id: "ia-lim", type: "number", min: 0, maxv: 10000, pas: "any" })
        : VA.champ(t.limDemandes, saisie("ia-lim", l.valeur), { id: "ia-lim", type: "number", min: 1, maxv: 100000, pas: "1", aide: t.limAide })) + "</div>" +
        rangee(VA.bouton(t.enregistrer, { attrs: ' id="ia-lim-ok"' }));
    }
    c += '<div id="ia-msg-limite" aria-live="polite">' + annonce("limite") + "</div>";
    if (argent) {
      c += deplier("prix", t.detailPrix, "<p>" + esc(t.prixTxt(VA.nb(p.entree_mtok, lg, 2), VA.nb(p.sortie_mtok, lg, 2), dv)) + " " +
        (p.source && p.source !== "serveur" ? esc(t.prixSource(p.releve_le)) + ' : <a href="' + esc(p.source) + '" target="_blank" rel="noopener noreferrer" style="color:var(--ink);text-decoration:underline;overflow-wrap:anywhere">' + esc(hoteDe(p.source)) + "</a>." : esc(t.prixServeur)) + "</p><p>" +
        esc(t.jetonsM(jt)) + ". " + esc(t.jetonsAide) + "</p>" +
        (ad ? '<div class="fg">' + VA.champ(t.parDemande(dv), saisie("ia-par", l.par_demande), { id: "ia-par", type: "number", min: 0, maxv: 100, pas: "any" }) + "</div>" + rangee(VA.bouton(t.enregistrer, { attrs: ' id="ia-par-ok"' })) : ""));
    } else { c += VA.note(esc(t.jetonsAide)); }
    return VA.carte("sliders", t.limite, "", c, "", ' id="ia-limite"');
  }

  function carteInterne(lg, t, d) {
    var f = d.flotte, corps;
    if (VA.enErreur(f)) {
      return VA.carte("cast", t.interne, t.interneMeta, VA.etatIllisible(f, lg, t.inconnuT, t.inconnu, { href: "agents.html", texte: t.reessayerL, attrs: " data-reessayer" }), "c12");
    }
    corps = VA.para(t.interneToujours) + VA.para(t.para(VA.nb(Math.round((Number(f.common_ratio) || 0.3) * 100), lg)));
    var ev = f.events || [];
    if (!ev.length) {
      var n = Array.isArray(d.muettes) ? d.muettes.length : 0;
      corps += f.watched === 0 ? VA.para(t.rienCompare) : VA.constat("ok", t.aujourdhui, t.aucunMode + t.muettes(n));
    } else {
      corps += ev.map(function (e) {
        return VA.constat(NIV[e.level] || "warn", t.maintenant, VA.esc(t.modeEnCours({ label: e.label, count: VA.nb(e.count, lg), total: VA.nb(e.total, lg), cause: e.cause })));
      }).join("");
    }
    var hist = Array.isArray(d.resolues) ? d.resolues.filter(function (a) { return String(a.key).indexOf("fleet:") === 0 && dansSemaine(a.resolved_at); }) : [];
    if (hist.length) {
      corps += '<details class="ag-historique" open><summary>' + (lg === "en" ? "History · 7 days" : "Historique · 7 jours") + "</summary>" +
        hist.map(function (a) { return VA.constat(NIV[a.level] || "warn", VA.jourHeure(a.opened_at, lg), VA.esc(a.message)); }).join("") + "</details>";
    }
    return VA.carte("cast", t.interne, t.interneMeta, corps, "c12");
  }

  // Aperçu exact de l'envoi (POST /api/v1/ai/apercu).
  function apercu(lg, t, a) {
    if (!a) { return ""; }
    a = a.x;
    var esc = VA.esc, r = a.retraits || {}, c = a.corps || {}, ms = c.messages || [], m = ms[ms.length - 1] || {}, consigne = c.system || (ms.length > 1 && ms[0].content) || "";
    var pre = function (x, id) { return '<pre' + (id ? ' id="' + id + '" tabindex="0"' : "") + ' style="margin:6px 0 0;white-space:pre-wrap;word-break:break-word;max-height:360px;overflow:auto;font-size:12px;font-family:' + VA.MONO + '">' + esc(x) + "</pre>"; };
    var ent = a.entetes || {};
    var nom = function (x) { return '<span style="white-space:nowrap">' + esc(x) + "</span>"; };  // une longue adresse n'écrase pas le nom
    return '<div id="ag-apercu-contenu" style="margin-top:14px;padding-top:10px;border-top:1px solid var(--line)"><h3 id="ag-apercu-titre" tabindex="-1" style="margin:0 0 6px;font-size:15px">' + esc(t.apercuTitre) + "</h3>" +
      VA.cv(nom(t.apercuAdresse), esc(a.fournisseur) + " · " + esc(a.adresse)) + VA.cv(nom(t.apercuModele), esc(a.modele)) +
      VA.cv(nom(t.apercuEntetes), Object.keys(ent).map(function (k) { return esc(k + ": " + ent[k]); }).join("<br>")) +
      VA.note(esc(t.apercuRetraits(VA.nb(Number(a.contexte_caracteres) || 0, lg), r.champs_vides || 0, r.adresses_ip || 0, r.courriels || 0, r.positions_arrondies || 0))) +
      '<details style="margin-top:10px"><summary style="cursor:pointer;font-size:13.5px">' + esc(t.apercuConsigne) + "</summary>" + pre(consigne) + "</details>" +
      '<details open style="margin-top:10px"><summary style="cursor:pointer;font-size:13.5px">' + esc(t.apercuMessage) + "</summary>" + pre(m.content || "", "ag-apercu-message") + "</details>" +
      '<details style="margin-top:10px"><summary style="cursor:pointer;font-size:13.5px">' + esc(t.apercuCorps) + "</summary>" + pre(a.corps_texte || "", "ag-apercu-corps") + "</details>" +
      VA.note(esc(a.numero ? t.apercuNote : t.apercuSansEnvoi)) + '<div id="ag-apercu-change" role="status"></div>' +
      rangee((a.numero ? VA.bouton(t.apercuEnvoyer, { plein: true, icone: "arrow", attrs: ' id="ag-apercu-envoyer"' }) : "") + VA.bouton(t.apercuFermer, { attrs: ' id="ag-apercu-fermer"' })) + "</div>";
  }

  // ---- 4. question et réponses
  function coutDe(t, q, lg) {
    if (typeof q.cost_usd === "number") { var x = VA.nb(q.cost_usd, lg, 4); return q.cost_usd === 0 ? "" : lg === "en" ? "$" + x : x + " $"; }
    return typeof q.cost_eur === "number" && q.cost_eur > 0 ? VA.nb(q.cost_eur, lg, 4) + " €" : "";
  }
  // Le texte (question, réponse, message d'erreur, empreinte) n'est rendu qu'à un opérateur ou à un
  // administrateur (text_restricted sinon) ; text_erased : effacé, la durée gardée étant dépassée.
  function historique(lg, t, d) {
    var esc = VA.esc, dem = !VA.enErreur(d.demandes) && d.demandes ? d.demandes : {}, reqs = dem.requests || [], reserve = dem.text_restricted === true;
    var menu = function (x) { return '<p style="margin:6px 0 0;font-size:12px;color:var(--mut);overflow-wrap:anywhere">' + x + "</p>"; };
    var h = reqs.map(function (q, i) {
      var cout = coutDe(t, q, lg), sans = reserve || q.text_erased === true, question = typeof q.question === "string" ? q.question : "";
      var tete = esc(t.etats[q.status] || q.status) + " · " + VA.jourHeure(q.created_at, lg) + (q.by ? " · " + esc(q.by) : sans ? "" : " · —") + (q.mountpoint ? " · " + esc(q.mountpoint) : "") + (cout ? " · " + cout : "");
      return '<details' + (i === 0 && (q.answer || q.error) ? " open" : "") + ' style="padding:10px 0;border-top:1px solid var(--line)"><summary style="cursor:pointer;font-size:13.5px;color:var(--ink2)">' + tete + (sans ? "" : " — " + esc(question.slice(0, 120))) +
        "</summary>" + (sans ? "" : '<p style="margin:8px 0 0;white-space:pre-wrap;font-size:14px;color:var(--ink2)">' + esc(question) + "</p>") +
        (q.outcome_unknown === true ? menu(esc(t.issueInconnue)) : "") +
        (q.text_erased === true ? menu(esc(t.texteEfface)) : "") +
        (q.answer ? '<p data-ia-reponse style="margin:8px 0 0;white-space:pre-wrap;font-size:14px;color:var(--ink)">' + esc(q.answer) + "</p>" +
          '<p data-ia-mention style="margin:6px 0 0;font-size:13px;font-weight:600;color:var(--ink2)">' + esc(t.mention) + "</p>" : "") +
        (q.error ? '<p style="margin:8px 0 0;font-size:14px;color:var(--errt)">' + esc(q.error) + "</p>" : "") +
        (typeof q.input_tokens === "number" ? menu((q.model ? esc(q.model) + " · " : "") + t.jetons(VA.nb(q.input_tokens, lg), VA.nb(q.output_tokens, lg))) : "") +
        (q.context_sha256 ? menu(esc(t.empreinte) + '<span style="font-family:' + VA.MONO + '">' + esc(q.context_sha256) + "</span>") : "") +
        "</details>";
    }).join("");
    return h && reserve ? '<p id="ia-texte-reserve" style="margin:0 0 8px;font-size:13.5px;line-height:1.5;color:var(--ink2)">' + esc(t.texteReserve) + "</p>" + h : h;
  }
  // Ce que le hub garde des demandes, et combien de temps (GET et PUT /api/v1/ai/requests/settings).
  function carteGarde(lg, t, d) {
    var g = d.duree, esc = VA.esc;
    if (VA.enErreur(g) || !g || typeof g.days !== "number") { return ""; }
    var j = function (n) { return t.jours(VA.nb(Number(n) || 0, lg)); };
    var c = VA.para('<span id="ia-garde-txt">' + esc(t.gardeTxt(j(g.days))) + "</span>") + (g.row_days > g.days ? VA.para(esc(t.gardeChiffres(j(g.row_days)))) : "") + VA.para(esc(t.gardeQui));
    if (g.capped) { c += VA.note(esc(t.gardePlafond(j(g.cap_days)))); }
    if (g.setting_unreadable) { c += '<div style="margin-top:14px">' + VA.message("warn", t.gardeIllisible) + "</div>"; }
    if (admin(d.me)) {
      c += '<div class="fg" style="margin-top:14px">' + VA.champ(t.gardeChamp, saisie("ia-garde", g.setting_days || g.default_days), { id: "ia-garde", type: "number", min: g.min_days, maxv: g.max_days, pas: "1", aide: t.gardeAide }) + "</div>" +
        rangee(VA.bouton(t.enregistrer, { attrs: ' id="ia-garde-ok"' })) + VA.note(esc(t.gardeConfid(j(g.default_days))));
    }
    return VA.carte("list", t.garde, "", c + '<div id="ia-msg-garde" aria-live="polite">' + annonce("garde") + "</div>", "", ' id="ia-garde-carte"');
  }
  function carteQuestion(lg, t, d, r) {
    var c = avertissement(t, r);
    if (operateur(d.me)) {
      c += '<div class="fg" style="margin-top:14px">' + VA.champ(t.question, saisie("ag-question", ""), { id: "ag-question", zone: true, max: 2000 }) +
        VA.champ(t.base, saisie("ag-base", ""), { id: "ag-base", max: 100 }) + "</div>" +
        '<p id="ia-rappel" style="margin:12px 0 0;font-size:13.5px;line-height:1.5;color:var(--ink2)">' + VA.esc(t.rappel) + ' <a href="' + t.rappelAdr + '" target="_blank" rel="noopener" style="color:var(--ink);text-decoration:underline">' + VA.esc(t.rappelLien) + "</a></p>" +
        rangee(VA.bouton(t.demander, { plein: true, icone: "arrow", attrs: ' id="ag-demander"' }) + VA.bouton(t.apercu, { attrs: ' id="ag-apercu"' }));
    }
    c += '<div id="ag-assistant-msg" aria-live="polite">' + annonce("question") + '</div><div id="ag-apercu-zone">' + apercu(lg, t, st.apercu) + "</div>";
    var h = historique(lg, t, d);
    if (h) { c += '<h3 style="margin:18px 0 6px;font-size:15px">' + t.reponses + "</h3>" + h; }
    return VA.carte("arrow", t.assistant, t.assistantMeta, c, "c12", ' id="ia-question"');
  }

  // ---- 5. IA extérieures : comptes et propositions
  // Ce que le hub ajoute lui-même au message approuvé (MENTION_IA, src/routes_agent.c), en français
  // comme tous les messages du hub aux Stations ; l'essai de la page compare les deux.
  var ANCRES = ["#exterieures", "#propositions"];
  var MENTION_STATION = "(rédigé avec une IA, approuvé par un opérateur)";
  function actionProposee(p, t) {
    var x = p.params || {};
    switch (p.kind) {
      case "set_state": return p.mountpoint + " → « " + x.state + " »";
      case "station_message": return p.mountpoint + " (" + x.severity + ") : « " + x.message + " »";
      case "engine_toggle": return p.mountpoint + " : " + [x.ppp_enabled !== null && x.ppp_enabled !== undefined ? "PPP " + (x.ppp_enabled ? "on" : "off") : "",
        x.rtk_enabled !== null && x.rtk_enabled !== undefined ? "RTK " + (x.rtk_enabled ? "on" : "off") : ""].filter(Boolean).join(", ");
      // niveau, base et texte viennent du hub, pas de l'IA : c'est eux que l'opérateur approuve
      case "ack_alert": return t.genres.ack_alert + " n° " + x.alert_id + (p.alert ? " · " + (t.niveaux[p.alert.level] || p.alert.level) +
        (p.alert.mountpoint ? " · " + p.alert.mountpoint : "") + (p.alert.open ? "" : " · " + t.alerteClose) + " : « " + p.alert.message + " »" : " (" + t.alerteAbsente + ")");
      default: return p.mountpoint || "";
    }
  }
  function propositionsTexte(lg, t, d, liste) {
    var esc = VA.esc, op = operateur(d.me);
    if (!liste.length) { return VA.note(st.filtre === "pending" ? t.aucune : t.aucuneTout); }
    return liste.map(function (p) {
      var s = t.statuts[p.status] || p.status;
      return '<div style="display:flex;flex-direction:column;gap:6px;padding:14px 0;border-top:1px solid var(--line);scroll-margin-top:16px" data-id="' + esc(p.id) + '"' + (p.status === "pending" ? ' data-en-attente tabindex="-1"' : "") + ">" +
        '<span style="display:flex;justify-content:space-between;gap:10px;align-items:baseline"><span style="font-weight:600">' + esc(p.title) +
        '</span><span style="font-family:' + VA.MONO + ';font-size:12px;color:' + (p.status === "pending" ? "var(--warnt)" : "var(--mut)") + '">' + esc(s) + "</span></span>" +
        '<span style="font-size:12.5px;color:var(--mut)">n° ' + esc(p.id) + " · " + esc(p.agent) + " · " + esc(t.genres[p.kind] || p.kind) + " · " + VA.jourHeure(p.created_at_utc, lg) + "</span>" +
        (p.kind !== "note" ? '<span style="font-size:14px;font-weight:600">' + t.action + esc(actionProposee(p, t)) + "</span>" : "") +
        (p.kind === "station_message" && p.status === "pending" ? '<span data-ia-ajout style="font-size:13px;line-height:1.5;color:var(--ink2)">' + esc(t.mentionStation(MENTION_STATION)) + "</span>" : "") +
        '<span style="font-size:14px;line-height:1.55;color:var(--ink2);white-space:pre-wrap">' + esc(p.rationale) + "</span>" +
        (p.evidence ? '<details style="font-size:12.5px;color:var(--mut)"><summary style="cursor:pointer">' + t.elements + '</summary><pre style="white-space:pre-wrap;font-family:' + VA.MONO + '">' +
          esc(JSON.stringify(p.evidence, null, 2)) + "</pre></details>" : "") +
        (p.status === "pending" && op ? '<span style="display:flex;gap:10px;flex-wrap:wrap">' + S.bouton(p.kind === "note" ? t.lue : t.approuver, { plein: true, act: "accepter", donnee: p }) +
          S.bouton(t.refuser, { act: "refuser", donnee: p }) + "</span>" : "") +
        (p.status === "expired" ? '<span style="font-size:12.5px;color:var(--mut)">' + esc(s + (p.decided_at_utc ? " · " + VA.jourHeure(p.decided_at_utc, lg) : "") + t.deuxPoints +
          (!p.decision_note ? t.perimee7 : /^(compte IA échu ou retiré|agent révoqué)$/.test(p.decision_note) ? t.perimeeCompte : p.decision_note)) + "</span>"
          : p.decided_at_utc ? '<span style="font-size:12.5px;color:var(--mut)">' + esc(t.par(s, p.decided_by || "—", VA.jourHeure(p.decided_at_utc, lg))) +
          (p.decision_note ? " : " + esc(p.decision_note) : "") + (p.result && p.result.error ? " — " + esc(p.result.error) : "") + "</span>" : "") + "</div>";
    }).join("");
  }
  function actifs(d) {
    return !VA.enErreur(d.agents) && d.agents ? (d.agents.agents || []).filter(function (a) { return !a.revoked_at_utc; }) : null;
  }
  function enAttente(d) {
    var l = !VA.enErreur(d.propositions) && d.propositions && d.propositions.proposals;
    return Array.isArray(l) ? l.filter(function (p) { return p.status === "pending"; }) : null;
  }
  // Essais réels d'une IA extérieure avec ce hub, par famille (même ordre que t.extFamilles) :
  // [outil installé sur un ordinateur (programme rtkc-mcp), site ou service en ligne].
  // « non » : aucun essai réel n'a eu lieu ; « impossible » : le hub n'a pas d'accès MCP par le web.
  // Une ligne ne change que sur un essai réel noté dans docs/hub-c/assistant-ia.md : rien n'est
  // promis ici sans preuve. Une IA installée sur place n'a pas de site en ligne (« — »).
  var FAMILLES_IA = [["non", "impossible"], ["non", "impossible"], ["non", "impossible"], ["non", "impossible"], ["non", null]];
  // Titres et cases sur plusieurs lignes : les trois colonnes tiennent sur un téléphone, sans défilement.
  function tableauFamilles(t) {
    var esc = VA.esc, dire = function (x) { return x === "non" ? esc(t.nonEssaye) : x === "impossible" ? esc(t.pasPossible) : "—"; };
    var c = function (b, x) { return "<" + b + ' style="white-space:normal;padding-left:8px;padding-right:8px">' + x + "</" + b + ">"; };
    return '<div id="ia-familles" class="tbl" style="margin:0 0 14px"><table style="min-width:0"><thead><tr>' +
      t.extCols.map(function (h) { return c("th", esc(h)); }).join("") + "</tr></thead><tbody>" +
      FAMILLES_IA.map(function (f, i) { return "<tr>" + c("td", esc(t.extFamilles[i])) + c("td", dire(f[0])) + c("td", dire(f[1])) + "</tr>"; }).join("") +
      "</tbody></table></div>";
  }
  function carteExterieures(lg, t, d) {
    var esc = VA.esc, ag = actifs(d), n = enAttente(d), h3 = function (x) { return '<h3 style="margin:22px 0 6px;font-size:15px">' + x + "</h3>"; };
    var pr = n && d.propositions.proposals, c = VA.para(t.extTxt) + VA.para(t.extCode) + VA.para(t.extEssais) + tableauFamilles(t) + VA.para(t.extInd) +
      '<div id="ia-msg-ext" aria-live="polite">' + annonce("ext") + "</div>" + h3(t.comptes);
    if (ag) {
      c += ag.map(function (a) {
        var exp = VA.date(a.expires_at_utc);
        return VA.cv(esc(a.name), esc(t.cleIa(a.id)) + " · " + (exp && exp.getTime() < Date.now() ? t.expire : t.propose));
      }).join("") || VA.note(t.aucunIa);
      if (admin(d.me)) { c += rangee(S.bouton(t.nouveauIa, { icone: "plus", act: "nouveauIa" }) + (ag.length ? S.bouton(t.revoquerIa, { act: "revoquerIa" }) : "")); }
    } else { c += VA.note(VA.refuse(d.agents) ? t.comptesReserves : t.iaInconnus); }
    c += h3(t.props);
    if (!n) { c += VA.note(t.propsInconnues); } else {
      var sem = function (ok) { return VA.nb(pr.filter(function (p) { return ok(p.status) && dansSemaine(p.decided_at_utc); }).length, lg); };
      c += VA.cv(t.attente, VA.nb(n.length, lg), n.length ? "var(--warnt)" : null) + VA.cv(t.acceptees, sem(function (s) { return s === "approved" || s === "noted"; })) + VA.cv(t.refusees, sem(function (s) { return s === "rejected"; })) +
        VA.note(t.introProps) + '<div class="fg" style="margin-top:14px">' + VA.champ(t.afficher, st.filtre, { id: "ag-filtre", options: [["pending", t.enAttente], ["", t.toutes]] }) + "</div>" +
        '<div id="ag-props">' + propositionsTexte(lg, t, d, st.filtre === "pending" ? n : pr) + "</div>";
    }
    return '<section class="p c12"><details id="exterieures" data-pli="ext"' + (pli("ext", ANCRES.indexOf(location.hash) >= 0) ? " open" : "") + '><summary style="cursor:pointer;line-height:32px"><span style="font-family:' + S.DISP + ';font-size:18px;font-weight:600">' + t.ext + "</span>" +
      (n && n.length ? ' <span style="font:600 12px ' + VA.MONO + ';padding:2px 8px;border-radius:9px;background:var(--warn);color:var(--onacc)">' + VA.nb(n.length, lg) + "</span>" : "") + '</summary><div style="margin-top:12px">' + c + "</div></details></section>";
  }

  // Propositions en attente : la barre mène à la première, dans le pli des IA extérieures. À zéro, pas de barre à l'écran : le texte reste pour les lecteurs d'écran (et pour
  // scripts/test-vigie-acquittements.cjs, qui vérifie qu'un compte vide n'est pas une alerte).
  function attente(t, n, lg) {
    if (!n) { return ""; }
    var texte = t.attente + " · " + VA.nb(n.length, lg);
    if (n.length) {
      return '<div class="bilan-page" data-etat="warn" style="flex-wrap:wrap"><span>' + VA.esc(texte) + '</span><a data-vers-props href="#propositions" style="line-height:32px;color:var(--ink);text-decoration:underline">' +
        VA.esc(t.voirAttente(n.length)) + "</a></div>";
    }
    return '<div style="position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%);white-space:nowrap">' + VA.bilan(texte, "") + "</div>";
  }

  function contenu(lg, d) {
    var t = T[lg], r = regl(d), n = enAttente(d), ia = "";
    S.debut();
    if (r) {
      ia = carteEtat(lg, t, d, r);
      if (r.actif) { ia += carteQuestion(lg, t, d, r); }
      var cote = (r.actif ? "" : VA.carte("cast", t.part, "", avertissement(t, r), "", ' id="ia-part"')) + (r.fournisseur ? carteLimite(lg, t, d, r) : "");
      // Éteint, la colonne de droite est la plus longue : sur ordinateur, « Ce qui est gardé » passe sous « Votre
      // IA », à gauche. L'ordre de la page (téléphone, clavier, lecteur d'écran) reste le même.
      var garde = carteGarde(lg, t, d), dessous = admin(d.me) && !r.actif && garde;
      if (dessous) { ia += '<div class="c12 ia-deux">' + carteVotre(lg, t, d, r) + '<div class="c5 pile">' + cote + '</div><div class="c7 pile">' + garde + "</div></div>"; }
      else {
        cote += garde;
        ia += admin(d.me) ? carteVotre(lg, t, d, r) + (cote ? '<div class="c5 pile">' + cote + "</div>" : "") : cote ? '<div class="c12 pile">' + cote + "</div>" : "";
      }
      var h = r.actif ? "" : historique(lg, t, d);
      if (h) { ia += '<section class="p c12">' + deplier("anciennes", t.anciennes, h) + "</section>"; }
    } else if (!VA.refuse(d.regl)) {
      ia = VA.carte("chip", t.etat, "", VA.etatIllisible(d.regl, lg, t.inconnuT, t.reglInconnu, { href: "agents.html", texte: t.reessayerL, attrs: " data-reessayer" }), "c12");
    }
    return VA.entetePage(t.titre, t.intro, "") + attente(t, n, lg) +
      '<div class="g">' + ia + carteExterieures(lg, t, d) + carteInterne(lg, t, d) + carteDiag(lg, t, d) + "</div>";
  }

  function carteDiag(lg, t, d) {
    var f = d.flotte;
    if (VA.enErreur(f) || !f) { return ""; }
    var s = (f.stations || []).filter(function (x) { return (x.diagnoses || []).length || typeof x.learning_ratio === "number"; });
    if (!s.length) { return ""; }
    var esc = VA.esc;
    return VA.carte("list", t.diag, t.diagMeta, VA.tableau(t.diagCols, s.map(function (x) {
      var dg = (x.diagnoses || []).map(function (y) { return esc(diagLibelle(y.class, lg)); }).join(", ") || t.rien;
      return '<tr><td class="m">' + esc(x.mountpoint) + '</td><td style="white-space:normal">' + dg + '</td><td class="m">' +
        (typeof x.learning_ratio === "number" ? VA.nb(Math.round(x.learning_ratio * 100), lg) + " %" : "—") + '</td><td class="m">' + VA.quand(x.at_utc, lg) + "</td></tr>";
    }), 560), "c12");
  }

  // ---- actions
  function brancher(main, d, outils) {
    var lg = outils.langue(), t = T[lg], r = regl(d), api = outils.api, $ = function (id) { return main.querySelector("#" + id); };
    var dire = function (ou, sorte, texte, lien) { st.msg = { ou: ou, sorte: sorte, texte: texte, lien: lien }; };
    // Action sensible refusée à un compte sans double authentification : quoi faire, au lieu du refus du hub.
    var sansMfa = function (e) { return !!e && e.code === "mfa_enrolment_required"; };
    var dialogueMfa = function (e) { throw sansMfa(e) ? new Error(t.mfa) : e; };
    var echec = function (ou, b) {
      return function (e) {
        if (b) { b.disabled = false; }
        if (e instanceof Vigie.Muet) { return; }
        if (sansMfa(e)) { dire(ou, "warn", t.mfa, t.mfaLien); } else { dire(ou, "err", t.echec(e.message)); }
        outils.rafraichir();
      };
    };
    var clic = function (id, f) { var b = $(id); if (b) { b.addEventListener("click", function () { f(b); }); } };
    var modifier = function (ou, corps, texte, b) {
      if (b) { b.disabled = true; }
      corps.revision = r.revision;
      return api("/api/v1/ai/reglages", { methode: "PATCH", corps: corps }).then(function () { st.saisie = {}; dire(ou, "ok", texte); outils.rafraichir(); }, echec(ou, b));
    };
    VA.reessayer(main, outils);
    main.querySelectorAll("details[data-pli]").forEach(function (x) { x.addEventListener("toggle", function () { st.plis[x.getAttribute("data-pli")] = x.open; }); });
    ["ag-question", "ag-base", "ia-adr", "ia-lim", "ia-par", "ia-modele-libre", "ia-garde"].forEach(function (id) {
      var el = $(id);
      if (el) { el.addEventListener("input", function () { st.saisie[id] = el.value; }); }
    });
    var secret = function (titre, nom, valeur, txt) {
      S.dialogue(VA.esc(titre), S.cle(VA.esc(nom), VA.esc(valeur)) + "<p>" + VA.esc(txt) + "</p>", [[t.fermer, { plein: true }, null]]);
    };
    var lire = function (v, id) { var el = v.querySelector("#" + id); return el ? el.value : ""; };
    var decider = function (suite) {
      return function (b, p) {
        b.disabled = true;
        api("/api/v1/agent/proposals/" + encodeURIComponent(p.id) + suite, { methode: "POST" }).then(function (x) {
          var rate = x && x.status === "failed";
          dire("ext", rate ? "err" : "ok", rate ? t.echecAction(x.result && x.result.error) : suite === "/approve" ? t.traitee : t.refusee);
          outils.rafraichir();
        }, echec("ext", b));
      };
    };
    S.relier(main, {
      reessayer: function () { outils.rafraichir(); },
      basculer: function (b, on) { modifier("etat", { actif: on }, on ? t.allumeOk : t.eteintOk, b); },
      accepter: decider("/approve"), refuser: decider("/reject"),
      nouveauIa: function (b) {
        S.dialogue(t.nouveauIa, '<div class="fg" style="margin-top:14px">' + S.champ("ia-nom", t.nomIa, "", { attrs: ' autocomplete="off"' }) + S.champ("ia-missions", t.missions, "", {}) +
          S.champ("ia-jours", t.echeance, "90", { attrs: ' type="number" min="1" max="365"' }) + "</div>",
        [[t.annuler, null, null], [t.creer, { plein: true, icone: "plus" }, function (v) {
          return api("/api/v1/agents", { methode: "POST", corps: { name: lire(v, "ia-nom").trim(), missions: lire(v, "ia-missions"), expires_days: Number(lire(v, "ia-jours")) || 90 } }).then(function (x) {
            S.fermer(); outils.rafraichir(); secret(t.jetonIa(x.name), "ai1", x.token, t.jetonTxt); return false;
          }, dialogueMfa);
        }]], b);
      },
      revoquerIa: function (b) {
        var ag = actifs(d) || [];
        S.dialogue(t.revoquerIa.replace("…", ""), '<div class="fg" style="margin-top:14px">' + S.champ("ia-choix", t.choisir, ag[0] && ag[0].id, { choix: ag.map(function (a) { return [a.id, VA.esc(a.name)]; }), valeurs: true }) + "</div>",
          [[t.annuler, null, null], [t.revoquer, { danger: true }, function (v) {
            return api("/api/v1/agents/" + encodeURIComponent(lire(v, "ia-choix")), { methode: "DELETE" }).then(function () { S.fermer(); dire("ext", "ok", t.revoque); outils.rafraichir(); return false; });
          }]], b);
      }
    });
    var fil = $("ag-filtre");
    if (fil) { fil.addEventListener("change", function () { st.filtre = fil.value; outils.rendre(); }); }
    clic("ia-garde-ok", function (b) {
      var v = $("ia-garde").value.trim(), n = Number(v);
      if (v === "" || !isFinite(n) || Math.floor(n) !== n || n < 1 || n > 182) { $("ia-msg-garde").innerHTML = '<div style="margin-top:14px">' + VA.message("warn", t.gardeFaux) + "</div>"; return; }
      b.disabled = true;
      api("/api/v1/ai/requests/settings", { methode: "PUT", corps: { days: n } }).then(function (x) {
        var e = Number(x && x.erased_texts) || 0;
        delete st.saisie["ia-garde"];
        dire("garde", "ok", t.gardeOk(t.jours(VA.nb(Number(x && x.days) || n, lg)), e ? t.demandes(VA.nb(e, lg)) : ""));
        outils.rafraichir();
      }, echec("garde", b));
    });
    if (r) { brancherIa(main, d, outils, r, { $: $, dire: dire, echec: echec, clic: clic, modifier: modifier, dialogueMfa: dialogueMfa }); }
  }

  function brancherIa(main, d, outils, r, o) {
    var lg = outils.langue(), t = T[lg], api = outils.api, $ = o.$;
    var choisi = st.four === null ? (r.fournisseur || "") : st.four, f = fiche(r, choisi), cle = r.cle || {};
    var four = $("ia-four"), adr = $("ia-adr"), champCle = $("ia-cle");
    if (four) {
      four.addEventListener("change", function () {
        champCle = $("ia-cle"); if (champCle) { champCle.value = ""; }  // une clé tapée ne passe pas d'un fournisseur à l'autre
        st.four = four.value; delete st.saisie["ia-adr"]; st.msg = null; st.modeles = null;
        outils.rendre();
      });
    }
    if (adr) {
      adr.addEventListener("input", function () {
        var p = $("ia-perdue");
        if (p) { p.hidden = !(cle.origine === "page" && (choisi !== r.fournisseur || adr.value.trim() !== r.adresse)); }
      });
    }
    var noter = function (x, enregistre, hote) {
      var e = x.essai || {}, id = choisi;
      st.modeles = e.code === "ok" || e.code === "liste_absente" ? (e.modeles || []) : enregistre === false ? st.modeles : null;
      var m = texteEssai(t, r, { code: e.code, raison: e.raison, four: id, hote: hote, enregistre: enregistre });
      o.dire("votre", m[0], m[1]);
      if (enregistre) { st.four = null; st.saisie = {}; }
      outils.rafraichir();
    };
    o.clic("ia-essayer", function (b) {
      var a = adr ? adr.value.trim() : "", k = champCle.value.trim(), meme = choisi === r.fournisseur && (!adr || a === r.adresse);
      var faute = adr && !a ? t.sansAdresse : f.cle_requise && !k && !(meme && cle.presente) ? t.sansCle : "";
      if (faute) { $("ia-msg-votre").innerHTML = '<div style="margin-top:14px">' + VA.message("warn", faute) + "</div>"; return; }
      b.disabled = true;
      var hote = adr ? hoteDe(a) : hoteDe(f.adresse);
      if (meme && !k) {
        api("/api/v1/ai/reglages/essai", { methode: "POST" }).then(function (x) { noter(x, undefined, hote); }, o.echec("votre", b));
        return;
      }
      var corps = { fournisseur: choisi, revision: r.revision };
      if (adr) { corps.adresse = a; }
      if (k) { corps.cle = k; }
      champCle.value = "";  // la clé ne reste pas dans la page
      api("/api/v1/ai/reglages", { methode: "PUT", corps: corps }).then(function (x) { noter(x, x.enregistre, hote); }, o.echec("votre", b));
    });
    o.clic("ia-lister", function (b) {
      b.disabled = true;
      api("/api/v1/ai/reglages/essai", { methode: "POST" }).then(function (x) { noter(x, undefined, r.hote); }, o.echec("votre", b));
    });
    o.clic("ia-retirer", function (b) {
      S.confirmer(t.retirerQ, t.retirerTxt, t.retirer, { danger: true }, function () {
        return api("/api/v1/ai/reglages/cle", { methode: "DELETE" }).then(function () { S.fermer(); st.modeles = null; o.dire("votre", "ok", t.retiree); outils.rafraichir(); return false; }, o.dialogueMfa);
      }, b);
    });
    var mod = $("ia-modele");
    if (mod) { mod.addEventListener("change", function () { if (mod.value) { mod.blur(); o.modifier("votre", { modele: mod.value }, t.modeleOk(mod.value)); } }); }
    o.clic("ia-modele-ok", function (b) { var v = $("ia-modele-libre").value.trim(); if (v) { o.modifier("votre", { modele: v }, t.modeleOk(v), b); } });
    var nombre = function (id, champ) {
      return function (b) {
        var v = $(id).value.trim(), corps = {};
        if (v === "" || !isFinite(Number(v))) { $("ia-msg-limite").innerHTML = '<div style="margin-top:14px">' + VA.message("warn", t.nombreFaux) + "</div>"; return; }
        corps[champ] = Number(v);
        o.modifier("limite", corps, t.limiteOk, b);
      };
    };
    o.clic("ia-lim-ok", nombre("ia-lim", r.limite.type === "montant" ? "plafond" : "limite_demandes"));
    o.clic("ia-par-ok", nombre("ia-par", "par_demande"));

    // Question : tout envoi donne le numéro d'un aperçu, et le hub envoie les octets de cet aperçu. Sans aperçu
    // affiché, la page en demande un et l'envoie aussitôt ; affiché, seul ce qui est à l'écran part : s'il ne vaut
    // plus (question changée, délai, réglage), il est refait et montré avec la raison, sans rien envoyer.
    var zone = $("ag-assistant-msg"), boutons = ["ag-demander", "ag-apercu", "ag-apercu-envoyer"];
    var lire = function () { return { q: $("ag-question").value.trim(), mp: $("ag-base").value.trim() }; };
    var geler = function (oui) { boutons.forEach(function (id) { var b = $(id); if (b) { b.disabled = oui; } }); };
    var corpsDe = function (s) { return { question: s.q, mountpoint: s.mp || null }; };
    var demanderApercu = function (s) { return api("/api/v1/ai/apercu", { methode: "POST", corps: corpsDe(s) }); };
    var rate = function (e) { geler(false); o.echec("question", null)(e); };
    var change = function () {
      var p = $("ag-apercu-change"), s = st.apercu && lire();
      if (p) { p.innerHTML = s.q !== st.apercu.q || s.mp !== st.apercu.mp ? VA.message("warn", t.apercuChange) : ""; }
    };
    var montrer = function (s, x, raison) {
      geler(false); st.apercu = { x: x, q: s.q, mp: s.mp };
      if (raison) { o.dire("question", "warn", raison + t.refaitSuite); } else { st.msg = null; }
      zone.innerHTML = annonce("question");
      $("ag-apercu-zone").innerHTML = apercu(lg, t, st.apercu); brancherApercu(); change();
      $("ag-apercu-titre").focus();
    };
    var refaire = function (s, code) { return demanderApercu(s).then(function (x) { montrer(s, x, t.refait[code]); }, rate); };
    var envoyer = function (s, numero) {
      return api("/api/v1/ai/ask", { methode: "POST", corps: Object.assign(corpsDe(s), { apercu: numero || "" }) }).then(function (x) {
        if (st.apercu) { st.apercu.servi = true; }
        if (x && x.status === "failed") { o.dire("question", "err", t.echecIa(x.error) + (x.counted === true ? ". " + t.issueInconnue : "")); }
        else { $("ag-question").value = $("ag-base").value = ""; delete st.saisie["ag-question"]; delete st.saisie["ag-base"]; st.apercu = null; o.dire("question", "ok", t.reponse(coutDe(t, x || {}, lg))); }
        outils.rafraichir();
      }, function (e) {
        if (e && t.refait[e.code]) { return refaire(s, e.code); }
        if (st.apercu) { st.apercu.servi = true; }
        rate(e);
      });
    };
    var demander = function () {
      var s = lire(), a = st.apercu;
      if (s.q.length < 5) { zone.innerHTML = VA.message("warn", t.courte); return; }
      geler(true); zone.innerHTML = VA.message("mut", t.patience);
      if (!a) { demanderApercu(s).then(function (x) { return envoyer(s, x.numero); }, rate); }
      else if (a.q !== s.q || a.mp !== s.mp) { refaire(s, "apercu_autre_demande"); }
      else if (a.servi) { refaire(s, "apercu_inconnu"); }
      else { envoyer(s, a.x.numero); }
    };
    var brancherApercu = function () {
      o.clic("ag-apercu-envoyer", demander);
      o.clic("ag-apercu-fermer", function () { st.apercu = null; $("ag-apercu-zone").innerHTML = ""; $("ag-apercu").focus(); });
    };
    o.clic("ag-demander", demander);
    o.clic("ag-apercu", function () {
      var s = lire();
      geler(true);
      demanderApercu(s).then(function (x) { montrer(s, x, ""); }, rate);
    });
    ["ag-question", "ag-base"].forEach(function (id) { var el = $(id); if (el) { el.addEventListener("input", change); } });
    if (st.apercu && $("ag-apercu-change")) { brancherApercu(); change(); }
  }

  // Ancres #exterieures (ancienne adresse comptes.html#ia) et #propositions (première proposition en attente) : le
  // pli s'ouvre et la page y descend.
  var arrive = false;
  function versExterieures() {
    var x = document.querySelector("[data-lang]:not([hidden]) main #exterieures");
    if (ANCRES.indexOf(location.hash) < 0 || !x) { return; }
    var p = location.hash === "#propositions" ? x.querySelector("[data-en-attente]") : null;
    arrive = true; st.plis.ext = true; x.open = true;
    (p || x.closest("section")).scrollIntoView({ block: "start" });
    (p || x.querySelector("summary")).focus({ preventScroll: true });
  }
  window.addEventListener("hashchange", versExterieures);
  // Le même lien suivi deux fois ne change pas l'adresse : la page y retourne quand même.
  document.addEventListener("click", function (e) {
    if (e.target.closest && e.target.closest("[data-vers-props]") && location.hash === "#propositions") { versExterieures(); }
  });

  Vigie.page({
    onglet: "serveur.html", sous: "agents.html", titre: { fr: "Assistant IA", en: "AI assistant" }, intervalle: 30000,
    charger: function (api) {
      return Promise.all([VA.lire(api, "/api/v1/me"), VA.lire(api, "/api/v1/fleet/agents"), VA.lire(api, "/api/v1/watch/bases?verdict=silent"),
        VA.lire(api, "/api/v1/alerts?open=false&limit=500"), VA.lire(api, "/api/v1/agents"), VA.lire(api, "/api/v1/agent/proposals?limit=500"),
        VA.lire(api, "/api/v1/ai/reglages"), VA.lire(api, "/api/v1/ai/requests"), VA.lire(api, "/api/v1/ai/requests/settings")]).then(function (r) {
        return { me: VA.enErreur(r[0]) ? null : r[0], flotte: r[1], muettes: r[2], resolues: r[3], agents: r[4], propositions: r[5], regl: r[6], demandes: r[7], duree: r[8] };
      });
    },
    contenu: contenu,
    brancher: function (main, d, outils) { brancher(main, d, outils); if (!arrive) { versExterieures(); } }
  });
})();
