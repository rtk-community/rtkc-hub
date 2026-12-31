// SPDX-License-Identifier: AGPL-3.0-or-later
// Interface Vigie du hub C, Réseau › Caster. Page remplie avec les données du hub
// (bandeau d'état, onglets des réglages, réglages à choix avec le choix recommandé, panneau « Ce que
// changera « Prendre les choix recommandés » »), rempli avec les données du hub :
//   GET  /api/v1/caster/settings   réglages du caster (castreg.h : valeur en service, choix
//                                  recommandé, choix éteints et leur raison, d'où vient la valeur),
//                                  différence, « to_apply », heure de la sourcetable et du dernier
//                                  rechargement, journal des changements, fichiers écrits ;
//   PUT  /api/v1/caster/settings   changer un réglage, ou « Prendre les choix recommandés » (admin) ;
//   POST /api/v1/caster/reload     « Régénérer la sourcetable » (fichiers réécrits, puis rechargement) ;
//   POST /api/v1/caster/hot-reload « Recharger sans couper » (rechargement seul, opérateur) ;
//   GET  /api/v1/caster/status     caster joignable, sources locales, casters amont, nœuds, mémoire,
//                                  métriques (onglet « Sourcetable ») ;
//   GET  /api/v1/overview          sessions ouvertes, volume envoyé sur 24 h (débit moyen) ;
//   GET/PUT /api/v1/public-status/settings, /consent   page d'état publique (onglet « Accès et sécurité ») ;
//   GET  /api/v1/rtcm/inspect/{mp} inspecteur RTCM (opérateur).
// Toutes les fonctions de la vue #/caster sont gardées : la page n'a que cinq
// onglets ; inspecteur RTCM et détails techniques sont dans l'onglet « Sourcetable ».
// Ce que le hub ne sait pas appliquer (certificat automatique, versions NTRIP, ports sans
// HUB_CASTER_YAML) est montré éteint, avec la raison (gabarit « fonction éteinte » : cadenas).
// Les ports d'écoute s'appliquent au prochain redémarrage du caster : la page le dit, sans prétendre
// les avoir appliqués. « Source muette » : le hub signale la base, il ne la coupe pas.
/* global Vigie, VR */
(function () {
  "use strict";
  var ONGLETS = ["acces", "ports", "sourcetable", "limites", "journal"];
  // Titres français des réglages : noms des boutons radio (« s » + 16 lettres).
  var NOMS_FR = { auth_hash: "Mots de passe des sources", ports: "Ports d’écoute", certificate: "Certificat du port chiffré",
    ntrip_versions: "Versions NTRIP acceptées", wrong_passwords: "Mots de passe faux", mfa: "Comptes sans 2e facteur", silent_source_s: "Source muette", silent_source_action: "Source muette : que faire",
    log_detail: "Adresses et positions des rovers dans le journal", gps_l2_correction: "Signal GPS L2 P(Y) des bases UM980" };
  var TXT = {
    fr: {
      titre: "Réglages du caster",
      phrase: "Le caster distribue les corrections aux rovers. Chaque réglage a un choix recommandé, marqué ; vous pouvez tous les prendre d’un coup.",
      prendre: "Prendre les choix recommandés", regen: "Régénérer la sourcetable", recharger: "Recharger sans couper",
      enService: "Caster en service", injoignable: "Caster injoignable",
      sessions: "Sessions", sessionsV: function (r, s) { return r + " rovers · " + s + " sources"; },
      debit: "Débit sortant", sourcetable: "Sourcetable", regeneree: function (h) { return (/^\d/.test(h) ? "régénérée à " : "régénérée ") + h; }, jamais: "pas encore écrite",
      dernier: "Dernier rechargement", pasEncore: "pas encore",
      onglets: { acces: "Accès et sécurité", ports: "Ports et chiffrement", sourcetable: "Sourcetable", limites: "Limites", journal: "Journal" },
      ongletsAria: "Onglets des réglages du caster",
      reglagesN: function (n) { return n + (n > 1 ? " réglages" : " réglage"); },
      recommande: "Recommandé", different: "Différent du choix recommandé", eteinte: "Fonction éteinte", eteint: "Éteint",
      changera: "Ce que changera « Prendre les choix recommandés »",
      rienAChanger: "Tous les réglages modifiables suivent déjà le choix recommandé.",
      sansCoupure: "Les rovers connectés ne sont pas coupés : les changements s’appliquent tout de suite, sans interruption.",
      auRedemarrage: "Les rovers connectés ne sont pas coupés : ports et certificat changent au redémarrage du caster, le reste tout de suite.",
      reglages: {
        auth_hash: { titre: "Mots de passe des sources", court: "Mots de passe des sources",
          texte: "Le hub donne au caster le mot de passe de chaque base : chiffré ou en clair.",
          choix: { sha512: ["Chiffrés", "Le caster ne garde qu’une empreinte : aucun mot de passe n’y est lisible.", "chiffrés"],
            off: ["En clair", "Le caster garde les mots de passe tels quels ; à éviter.", "en clair"] } },
        ports: { titre: "Ports d’écoute", court: "Ports d’écoute",
          texte: "Les rovers se connectent par ces ports. Le port 443 chiffré passe presque partout, même sur les réseaux mobiles qui bloquent 2101.",
          choix: { "2101": ["Port 2101 seulement", "Le port habituel du NTRIP, non chiffré.", "2101 seulement"],
            "443": ["Port 443 chiffré seulement", "Tout est chiffré ; les rovers anciens ne pourront plus se connecter.", "443 chiffré seulement"],
            both: ["2101 et 443 chiffré", "Les deux en même temps : les anciens rovers continuent, les nouveaux sont protégés.", "2101 et 443 chiffré"] } },
        certificate: { titre: "Certificat du port chiffré", court: "Certificat",
          texte: "Il prouve aux rovers qu’ils parlent bien à votre caster.",
          choix: { auto: ["Automatique, renouvelé seul", "Un certificat gratuit, renouvelé tous les 60 jours sans rien faire.", "automatique"],
            file: ["Fichier fourni par vous", "", "fichier fourni"] } },
        ntrip_versions: { titre: "Versions NTRIP acceptées", court: "Versions NTRIP",
          texte: "NTRIP 2.0 est la version actuelle. Beaucoup de rovers ne parlent encore que la 1.0.",
          choix: { all: ["1.0 et 2.0", "Tous les rovers peuvent se connecter.", "1.0 et 2.0"], "2.0": ["2.0 seulement", "Plus strict ; refuse une partie des rovers en service.", "2.0 seulement"] } },
        wrong_passwords: { titre: "Mots de passe faux", court: "Mots de passe faux",
          texte: "Connexions aux comptes du hub (page de connexion). Les mots de passe NTRIP des rovers sont vérifiés par le caster : le hub ne les voit pas.",
          choix: { never: ["Jamais bloquer", "Seul le frein de 10 essais par minute et par adresse reste.", "jamais bloquer"],
            progressive: ["Verrou progressif", "Après 5 essais, verrou de 30 s, doublé à chaque essai, jusqu’à 15 min (réglage d’origine du hub).", "verrou progressif"],
            block_15min_10: ["Bloquer 15 min après 10 essais", "Au 10e mot de passe faux, l’adresse et le compte sont bloqués 15 min.", "bloquer 15 min après 10 essais"] } },
        mfa: { titre: "Comptes sans 2e facteur", court: "Comptes sans 2e facteur",
          texte: "Double authentification des administrateurs, pour les actions critiques seulement (comptes, clés, mises à jour, sauvegardes, stockage, DNS, réglages du caster…). Elle s’active dans « Mon compte ».",
          choix: { optional: ["Permis", "Les comptes sans double authentification gardent toutes leurs actions.", "permis"],
            staff: ["Demandé aux administrateurs", "Un administrateur doit activer la double authentification avant une action critique. Rien n’est demandé aux opérateurs.", "demandé aux administrateurs"],
            required: ["Demandé à tous", "Tous les comptes doivent l’avoir activée (fixé dans la configuration du serveur).", "demandé à tous"] } },
        silent_source_s: { titre: "Source muette", court: "Source muette",
          texte: "Une base locale sans source connectée depuis ce délai est signalée (alerte « aucune source connectée », vérifiée chaque minute). Le hub prévient ; il ne coupe rien.",
          choix: { "60": ["Signalée après 60 s", "Moins d’alertes pour une coupure brève.", "signalée après 60 s"],
            "30": ["Signalée après 30 s", "Vous êtes prévenu plus tôt.", "signalée après 30 s"] },
          autre: function (n) { return ["Signalée après " + n + " s", "Valeur fixée dans la configuration du serveur.", "signalée après " + n + " s"]; },
          texteCoupe: "Une source locale qui n’envoie plus rien depuis ce délai est coupée par le hub, une fois par minute au plus ; une base sans source connectée est signalée.",
          choixCoupe: { "60": ["Coupée après 60 s", "Moins de coupures pour un silence bref.", "coupée après 60 s"],
            "30": ["Coupée après 30 s", "Libère le point de montage plus tôt.", "coupée après 30 s"] },
          autreCoupe: function (n) { return ["Coupée après " + n + " s", "Valeur fixée dans la configuration du serveur.", "coupée après " + n + " s"]; } },
        silent_source_action: { titre: "Source muette : que faire", court: "Source muette : action",
          texte: "Signaler prévient sans rien couper. Couper ferme la session d’une source locale en service qui n’envoie plus rien (jamais en quarantaine, ni pendant une maintenance) : la base peut se reconnecter aussitôt.",
          choix: { signal: ["Signaler", "Le hub prévient ; il ne coupe rien.", "signaler"], cut: ["Couper", "Le hub coupe la source muette, puis la signale.", "couper"] } },
        log_detail: { titre: "Adresses et positions des rovers dans le journal", court: "Journal du caster",
          texte: "D’origine, le journal du caster ne garde que le réseau de chaque client et la position des rovers à 0,1° près (environ 10 km). Le caster peut aussi garder à part les adresses entières et les positions exactes. Changer de choix efface ce qui a été gardé.",
          choix: { off: ["Réduites", "Rien de précis n’est gardé.", "réduites"],
            "24h": ["Entières pendant 24 h", "Pour un dépannage : tout est effacé au bout de 24 h, et le réglage revient à «\u00a0Réduites\u00a0».", "entières pendant 24 h"],
            always: ["Entières, en permanence", "Jusqu’à ce que vous changiez. Chaque ligne est effacée au bout de 30 jours au plus.", "entières, en permanence"] } },
        gps_l2_correction: { titre: "Signal GPS L2 P(Y) des bases UM980", court: "Signal GPS L2 (UM980)",
          texte: "À utiliser seulement si des rovers sont gênés par une base UM980. Quand le signal P(Y) est retiré, les satellites GPS sans L2C ne donnent plus de L2. Les autres gardent le L2C. Si le message ne contient aucun L2C, il reste intact. Avec le compte de service configuré, le contrôle et les archives du hub gardent P(Y). Pas encore essayé avec un vrai récepteur.",
          choix: { off: ["Ne rien changer", "Les rovers reçoivent le flux de la base tel quel.", "flux tel quel"],
            on: ["Retirer le signal", "Le caster retire P(Y) des messages GPS concernés sans déconnecter les rovers.", "retrait activé"] } },
        silent_source_cut: { titre: "Source muette coupée", court: "Source muette coupée", texte: "", choix: {},
          autre: function (n) { return [n, "", /^\d+$/.test(n) ? "coupée après " + n + " s" : n]; } }
      },
      // Raisons d'un choix éteint : [phrase simple, détail technique (infobulle discrète, docs/hub-c/caster-reglages.md)].
      raisons: {
        caster_yaml_unset: ["Éteint sur ce serveur : le hub n’a pas encore accès aux réglages du caster. Faites la mise à jour du hub : elle les installe.", "HUB_CASTER_YAML vide (docs/hub-c/caster-reglages.md)"],
        caster_yaml_unreadable: ["Éteint sur ce serveur : les réglages du caster ne sont pas encore installés. Faites la mise à jour du hub : elle les installe.", "Fichier de HUB_CASTER_YAML absent ou illisible (deploy/caster/preparer-conf.sh)"],
        caster_yaml_readonly: ["Éteint sur ce serveur : le hub peut lire les réglages du caster, mais pas les changer (droits du dossier). Faites la mise à jour du hub : elle règle ces droits.", "Fichier de HUB_CASTER_YAML ou son dossier non inscriptible par l’utilisateur du hub (10001)"],
        caster_yaml_markers_missing: ["Éteint : les réglages du caster ont été modifiés à la main et le hub ne sait plus où écrire les ports. Il n’y touche pas.", "Balises « # début : géré par le hub » et « # fin : géré par le hub » absentes ou en double"],
        caster_tls_dir_invalid: ["Éteint : le dossier des certificats est mal indiqué dans la configuration du serveur.", "HUB_CASTER_TLS_DIR : chemin absolu simple attendu"],
        tls_files_missing: ["Éteint : aucun certificat n’est installé pour le port chiffré.", "fullchain.pem et privkey.pem absents de HUB_CASTER_TLS_DIR"],
        production_certificate_off: ["Éteint sur ce hub : le certificat automatique n’est pas permis par le propriétaire.", "Certificat de production : AGENTS.md § 5"],
        no_caster_key: ["Le caster accepte toujours NTRIP 1.0 et 2.0 : cela ne se règle pas.", "Aucune clé connue de caster.yaml ne règle les versions (manuel du hub)"],
        env_variable: function (v) { return ["Fixé dans la configuration du serveur : se change là, puis il faut redémarrer le hub.", "Variable " + v + " du hub"]; },
        owner_consent_required: ["Éteint : couper des flux réels demande l’accord du propriétaire. Cela s’allume à l’installation, avec son accord.", "HUB_CASTER_COUPURE_AUTO=1 au déploiement"],
        caster_restart_needed: ["Éteint : le caster tourne encore avec la configuration d’une version plus ancienne. Redémarrez-le.", "Bloc du réglage absent de caster.yaml (docker compose up -d --force-recreate caster)"],
        mfa_self_required: ["Activez d’abord la double authentification de votre propre compte (page « Mon compte ») : sans elle, vous ne pourriez plus changer ces réglages.", "Refus du hub : mfa_self_required"],
        role: function (r) { return ["Seul un administrateur peut changer ce réglage" + (r ? " (vous êtes connecté comme " + r + ")" : "") + ".", ""]; }
      },
      roles: { operator: "opérateur", viewer: "lecteur", owner: "propriétaire de bases" },
      tech: "Détail technique",
      dejaChoisi: "C’est déjà le réglage en service.",
      enCours: function (l) { return "Enregistrement de « " + l + " »…"; },
      rienChange: "Rien n’a changé.",
      faitMaintenant: function (l) { return "Enregistré : « " + l + " ». S’applique tout de suite."; },
      faitRedemarrage: function (l) { return "Enregistré : « " + l + " ». S’appliquera au prochain redémarrage du caster (rien ne change avant ; « Recharger sans couper » ne suffit pas)."; },
      faitMinute: function (l) { return "Enregistré : « " + l + " ». S’applique dans la minute."; },
      faitSecondes: function (l) { return "Enregistré : « " + l + " ». S’applique dans les secondes qui viennent."; },
      pasEnregistre: function (e) { return "Pas enregistré : " + e; },
      pubAFaire: "Pas encore enregistré : cliquez « Enregistrer ».",
      expire: function (d) { return "Expire le " + d + " : il faudra penser à le remplacer."; },
      expire0: function (d) { return "A expiré le " + d + " : à remplacer."; },
      certAbsent: "Aucun certificat n’est installé pour le port chiffré.",
      certIllisible: "Le certificat installé est illisible : il faut le remplacer.",
      ecrit: function (h) { return "Ports enregistrés " + h + " : ils s’appliqueront au prochain redémarrage du caster."; },
      portsQ: function (l) { return "Passer les ports d’écoute à « " + l + " » ? Le changement s’appliquera au prochain redémarrage du caster ; rien ne change avant."; },
      portsQ443: " Attention : sans le port 2101, les bases qui envoient sans chiffrement ne pourront plus se connecter non plus.",
      mfaQ: "Après ce changement, un administrateur sans double authentification ne pourra plus faire d’action critique (ni changer ces réglages) avant de l’activer dans « Mon compte ». Continuer ?",
      coupeQ: "Le hub coupera lui-même les sources locales muettes (flux réels), une fois par minute au plus. Continuer ?",
      detailQ: "Pendant 24 h, le caster gardera l’adresse IP entière et la position exacte de chaque rover. Ce sont des données personnelles : dites-le dans votre politique de confidentialité. Continuer ?",
      detailToujoursQ: "Jusqu’à ce que vous changiez ce réglage, le caster gardera l’adresse IP entière et la position exacte de chaque rover. Chaque ligne est effacée au bout de 30 jours au plus. Ce sont des données personnelles : dites-le, avec cette durée, dans votre politique de confidentialité. Continuer ?",
      detailFin: function (h) { return "Fin : " + h + ", puis effacé."; },
      detailLire: "À lire sur le serveur :",
      prendreQ: function (l) { return "Changer ces réglages ?\n" + l; },
      portsOk: "Réglage enregistré : il s’appliquera au prochain redémarrage du caster.",
      sansMfa: "pas changé : activez d’abord votre double authentification (« Mon compte »)",
      fichiersT: "Fichiers écrits par le hub", fichiersCols: ["Fichier", "Écrit", "Taille"], absent: "absent",
      adresses: "Adresses du caster", adressesTxt: "Adresses où le hub joint le caster, et adresse publique annoncée aux rovers.",
      role: { ntrip: "NTRIP (sources et rovers)", admin: "Administration du caster", "public": "Adresse publique annoncée" },
      nonReglee: "non réglée", parVariable: function (v) { return "variable " + v; },
      journalT: "Changements des réglages", journalCols: ["Quand", "Compte", "Réglage", "Avant", "Après"], automatique: "hub (automatique)", aucunChangement: "Aucun réglage du caster changé depuis le back-office.",
      illisible: "Les réglages gardés en base sont illisibles : les valeurs par défaut s’appliquent.",
      sources: "Sources locales", sourcesCols: ["Point de montage", "État", "Type", "Abonnés", "Paquets"], aucuneSource: "Aucune source locale active.",
      amont: "Casters amont", amontN: function (n) { return n + " sources"; }, noeuds: "Nœuds", noeudsCols: ["Nœud", "Statut", "Mise à jour", "Points d’accès"],
      injoignableTxt: "Le caster ne répond pas au hub : vérifiez que le service du caster tourne.",
      details: "Détails techniques", memoire: "Statistiques mémoire brutes", metriques: "Métriques Prometheus du caster", indisponible: "indisponible",
      etat: "Page d’état publique", etatTxt: "Une page sans compte qui montre l’état des points de montage (en ligne, âge, débit, messages), sans rover, sans adresse IP, sans compte. Seules les bases dont le propriétaire a donné son accord y paraissent.",
      publier: function (p) { return "Publier la page d’état sur " + p; }, enregistrer: "Enregistrer", ouvrir: "Ouvrir la page publique",
      etatIllisible: "Le réglage enregistré est illisible. Vérifiez la publication dans Pages publiques.", seulAdmin: "Seul un administrateur peut le changer.",
      publiee: "publiée", eteinteP: "éteinte",
      accords: function (a, b) { return a + " base(s) sur " + b + " avec l’accord de leur propriétaire."; }, retirer: "Retirer l’accord",
      retirerQ: function (mp) { return "Retirer " + mp + " de la page publique ? Seul son propriétaire pourra redonner son accord."; },
      inspect: "Inspecteur RTCM", inspectTxt: "Écoute un flux quelques secondes (15 s au plus) et décode les trames qui passent.",
      mp: "Point de montage", duree: "Durée (s)", complet: "Décodage complet", ecouter: "Écouter", ecoute: function (m, s) { return "Écoute de " + m + " pendant " + s + " s…"; },
      trames: "Trames", octets: "Octets", crc: "Erreurs CRC", types: "Types", parType: "Par type", typeCols: ["Type", "Famille", "Nombre", "Taille moyenne"],
      aucuneTrame: function (s) { return "Aucune trame reçue en " + s + " s : le flux est-il actif ?"; }, mpInvalide: "Point de montage invalide.",
      demandeT: "Confirmer ce changement ?",
      demandeOui: "Confirmer",
      demandeNon: "Annuler",
      regenQ: "Réécrire la configuration du caster (liste des bases, mots de passe des sources, adresses bloquées) depuis la base de données, puis la recharger ? Les rovers connectés ne sont pas coupés.",
      rechargerQ: "Recharger le caster (il relit ses fichiers) sans régénérer la configuration ? Les rovers connectés ne sont pas coupés.",
      regenOk: "Configuration régénérée et rechargée.", regenSame: "Configuration inchangée ; caster rechargé.", rechargeOk: "Caster rechargé.",
      enregistre: "Réglage enregistré.", echec: "Échec : "
    },
    en: {
      titre: "Caster settings",
      phrase: "The caster delivers corrections to rovers. Each setting has a marked recommended choice; you can take them all at once.",
      prendre: "Use the recommended choices", regen: "Regenerate the sourcetable", recharger: "Reload without cutting",
      enService: "Caster running", injoignable: "Caster unreachable",
      sessions: "Sessions", sessionsV: function (r, s) { return r + " rovers · " + s + " sources"; },
      debit: "Outgoing rate", sourcetable: "Sourcetable", regeneree: function (h) { return (/^\d/.test(h) ? "regenerated at " : "regenerated ") + h; }, jamais: "not written yet",
      dernier: "Last reload", pasEncore: "not yet",
      onglets: { acces: "Access and security", ports: "Ports and encryption", sourcetable: "Sourcetable", limites: "Limits", journal: "Log" },
      ongletsAria: "Caster settings tabs",
      reglagesN: function (n) { return n + (n === 1 ? " setting" : " settings"); },
      recommande: "Recommended", different: "Differs from the recommended choice", eteinte: "Feature off", eteint: "Off",
      changera: "What “Use the recommended choices” will change",
      rienAChanger: "Every setting that can be changed already follows the recommended choice.",
      sansCoupure: "Connected rovers are not cut off: changes apply right away, without interruption.",
      auRedemarrage: "Connected rovers are not cut off: ports and certificate change at caster restart, the rest now.",
      reglages: {
        auth_hash: { titre: "Source passwords", court: "Source passwords",
          texte: "The hub gives the caster the password of each base: hashed or in clear.",
          choix: { sha512: ["Hashed", "The caster only keeps a digest: no password can be read there.", "hashed"],
            off: ["In clear", "The caster keeps the passwords as they are; avoid it.", "in clear"] } },
        ports: { titre: "Listening ports", court: "Listening ports",
          texte: "Rovers connect through these ports. Encrypted port 443 gets through almost everywhere, even on mobile networks that block 2101.",
          choix: { "2101": ["Port 2101 only", "The usual NTRIP port, not encrypted.", "2101 only"],
            "443": ["Encrypted port 443 only", "Everything is encrypted; older rovers can no longer connect.", "encrypted 443 only"],
            both: ["2101 and encrypted 443", "Both at once: older rovers keep working, newer ones are protected.", "2101 and encrypted 443"] } },
        certificate: { titre: "Certificate for the encrypted port", court: "Certificate",
          texte: "It proves to rovers that they are talking to your caster.",
          choix: { auto: ["Automatic, renews itself", "A free certificate, renewed every 60 days with nothing to do.", "automatic"],
            file: ["File you provide", "", "file provided"] } },
        ntrip_versions: { titre: "Accepted NTRIP versions", court: "NTRIP versions",
          texte: "NTRIP 2.0 is the current version. Many rovers still only speak 1.0.",
          choix: { all: ["1.0 and 2.0", "All rovers can connect.", "1.0 and 2.0"], "2.0": ["2.0 only", "Stricter; refuses some of the rovers in use.", "2.0 only"] } },
        wrong_passwords: { titre: "Wrong passwords", court: "Wrong passwords",
          texte: "Sign-ins to hub accounts (sign-in page). Rovers’ NTRIP passwords are checked by the caster: the hub does not see them.",
          choix: { never: ["Never block", "Only the brake of 10 tries per minute and per address remains.", "never block"],
            progressive: ["Progressive lock", "After 5 tries, a 30 s lock, doubled at each try, up to 15 min (the hub’s original setting).", "progressive lock"],
            block_15min_10: ["Block for 15 min after 10 tries", "At the 10th wrong password, the address and the account are blocked for 15 min.", "block for 15 min after 10 tries"] } },
        mfa: { titre: "Accounts without a second factor", court: "Accounts without a second factor",
          texte: "Two-factor authentication for sensitive actions (accounts, updates, settings…). An account without it must turn it on in “My account”.",
          choix: { optional: ["Allowed", "Accounts without two-factor authentication keep all their actions.", "allowed"],
            staff: ["Required for administrators", "An administrator must turn on two-factor authentication before a critical action. Nothing is required from operators.", "required for administrators"],
            required: ["Required for everyone", "Every account must have it (set in the server configuration).", "required for everyone"] } },
        silent_source_s: { titre: "Silent source", court: "Silent source",
          texte: "A local base with no source connected for this long is reported (“no source connected” alert, checked every minute). The hub warns; it cuts nothing.",
          choix: { "60": ["Reported after 60 s", "Fewer alerts for a short outage.", "reported after 60 s"],
            "30": ["Reported after 30 s", "You are warned sooner.", "reported after 30 s"] },
          autre: function (n) { return ["Reported after " + n + " s", "Value set in the server configuration.", "reported after " + n + " s"]; },
          texteCoupe: "A local source that has sent nothing for this long is cut by the hub, at most once a minute; a base with no source connected is reported.",
          choixCoupe: { "60": ["Cut after 60 s", "Fewer cuts for a short silence.", "cut after 60 s"],
            "30": ["Cut after 30 s", "Frees the mountpoint sooner.", "cut after 30 s"] },
          autreCoupe: function (n) { return ["Cut after " + n + " s", "Value set in the server configuration.", "cut after " + n + " s"]; } },
        silent_source_action: { titre: "Silent source: what to do", court: "Silent source: action",
          texte: "Report warns without cutting anything. Cut closes the session of an active local source that sends nothing (never in quarantine, nor during maintenance): the base can reconnect right away.",
          choix: { signal: ["Report", "The hub warns; it cuts nothing.", "report"], cut: ["Cut", "The hub cuts the silent source, then reports it.", "cut"] } },
        log_detail: { titre: "Rover addresses and positions in the log", court: "Caster log",
          texte: "By default, the caster log only keeps the network of each client and rover positions to within 0.1° (about 10 km). The caster can also keep full addresses and exact positions separately. Changing this choice erases what was kept.",
          choix: { off: ["Reduced", "Nothing precise is kept.", "reduced"],
            "24h": ["Full for 24 h", "For troubleshooting: everything is erased after 24 h, and the setting goes back to “Reduced”.", "full for 24 h"],
            always: ["Full, permanently", "Until you change it. Each line is erased after 30 days at most.", "full, permanently"] } },
        gps_l2_correction: { titre: "GPS L2 P(Y) signal from UM980 bases", court: "GPS L2 signal (UM980)",
          texte: "Use only if a UM980 base affects your rovers. When P(Y) is removed, GPS satellites without L2C no longer provide L2. The others keep L2C. Messages without L2C pass through unchanged. With the service account configured, hub monitoring and archives retain P(Y). Not yet tested on a real receiver.",
          choix: { off: ["Change nothing", "Rovers receive the base stream as is.", "stream as is"],
            on: ["Remove signal", "The caster removes P(Y) from affected GPS messages without disconnecting rovers.", "removal enabled"] } },
        silent_source_cut: { titre: "Silent source cut", court: "Silent source cut", texte: "", choix: {},
          autre: function (n) { return [n, "", /^\d+$/.test(n) ? "cut after " + n + " s" : n]; } }
      },
      raisons: {
        caster_yaml_unset: ["Off on this server: the hub has no access to the caster settings yet. Update the hub: the update installs them.", "HUB_CASTER_YAML empty (docs/hub-c/caster-reglages.md)"],
        caster_yaml_unreadable: ["Off on this server: the caster settings are not installed yet. Update the hub: the update installs them.", "HUB_CASTER_YAML file missing or unreadable (deploy/caster/preparer-conf.sh)"],
        caster_yaml_readonly: ["Off on this server: the hub can read the caster settings but not change them (folder rights). Update the hub: the update sets these rights.", "HUB_CASTER_YAML file or its folder not writable by the hub user (10001)"],
        caster_yaml_markers_missing: ["Off: the caster settings were edited by hand and the hub no longer knows where to write the ports. It leaves them alone.", "Markers “# début : géré par le hub” and “# fin : géré par le hub” missing or doubled"],
        caster_tls_dir_invalid: ["Off: the certificate folder is wrongly set in the server configuration.", "HUB_CASTER_TLS_DIR: plain absolute path expected"],
        tls_files_missing: ["Off: no certificate is installed for the encrypted port.", "fullchain.pem and privkey.pem missing from HUB_CASTER_TLS_DIR"],
        production_certificate_off: ["Off on this hub: the automatic certificate is not allowed by the owner.", "Production certificate: AGENTS.md § 5"],
        no_caster_key: ["The caster always accepts NTRIP 1.0 and 2.0: this cannot be set.", "No known caster.yaml key sets the versions (hub manual)"],
        env_variable: function (v) { return ["Set in the server configuration: change it there, then the hub must be restarted.", "Hub variable " + v]; },
        owner_consent_required: ["Off: cutting real streams needs the owner’s consent. It is turned on at installation, with that consent.", "HUB_CASTER_COUPURE_AUTO=1 at deployment"],
        caster_restart_needed: ["Off: the caster still runs with the configuration of an older version. Restart it.", "Setting block missing from caster.yaml (docker compose up -d --force-recreate caster)"],
        mfa_self_required: ["First turn on two-factor authentication for your own account (“My account” page): without it you could no longer change these settings.", "Hub refusal: mfa_self_required"],
        role: function (r) { return ["Only an administrator can change this setting" + (r ? " (you are signed in as " + r + ")" : "") + ".", ""]; }
      },
      roles: { operator: "operator", viewer: "viewer", owner: "base owner" },
      tech: "Technical detail",
      dejaChoisi: "This is already the setting in use.",
      enCours: function (l) { return "Saving “" + l + "”…"; },
      rienChange: "Nothing changed.",
      faitMaintenant: function (l) { return "Saved: “" + l + "”. Applies right away."; },
      faitRedemarrage: function (l) { return "Saved: “" + l + "”. Will apply at the next restart of the caster (nothing changes before; “Reload without cutting” is not enough)."; },
      faitMinute: function (l) { return "Saved: “" + l + "”. Applies within a minute."; },
      faitSecondes: function (l) { return "Saved: “" + l + "”. Applies within seconds."; },
      pasEnregistre: function (e) { return "Not saved: " + e; },
      pubAFaire: "Not saved yet: click “Save”.",
      expire: function (d) { return "Expires on " + d + ": remember to replace it."; },
      expire0: function (d) { return "Expired on " + d + ": replace it."; },
      certAbsent: "No certificate is installed for the encrypted port.",
      certIllisible: "The installed certificate is unreadable: it must be replaced.",
      ecrit: function (h) { return "Ports saved " + h + ": they will apply at the next restart of the caster."; },
      portsQ: function (l) { return "Switch the listening ports to “" + l + "”? The change will apply at the next restart of the caster; nothing changes before."; },
      portsQ443: " Beware: without port 2101, bases that send without encryption can no longer connect either.",
      mfaQ: "After this change, an administrator without two-factor authentication can no longer make any critical action (nor change these settings) before turning it on in “My account”. Continue?",
      coupeQ: "The hub will itself cut silent local sources (real streams), at most once a minute. Continue?",
      detailQ: "For 24 h, the caster will keep the full IP address and exact position of each rover. This is personal data: say so in your privacy policy. Continue?",
      detailToujoursQ: "Until you change this setting, the caster will keep the full IP address and exact position of each rover. Each line is erased after 30 days at most. This is personal data: say so, with this duration, in your privacy policy. Continue?",
      detailFin: function (h) { return "Ends: " + h + ", then erased."; },
      detailLire: "Read it on the server:",
      prendreQ: function (l) { return "Change these settings?\n" + l; },
      portsOk: "Setting saved: it will apply at the next restart of the caster.",
      sansMfa: "not changed: first turn on your two-factor authentication (“My account”)",
      fichiersT: "Files written by the hub", fichiersCols: ["File", "Written", "Size"], absent: "absent",
      adresses: "Caster addresses", adressesTxt: "Addresses where the hub reaches the caster, and the public address announced to rovers.",
      role: { ntrip: "NTRIP (sources and rovers)", admin: "Caster administration", "public": "Announced public address" },
      nonReglee: "not set", parVariable: function (v) { return "variable " + v; },
      journalT: "Settings changes", journalCols: ["When", "Account", "Setting", "Before", "After"], automatique: "hub (automatic)", aucunChangement: "No caster setting changed from the back office.",
      illisible: "The settings kept in the database are unreadable: default values apply.",
      sources: "Local sources", sourcesCols: ["Mountpoint", "State", "Type", "Subscribers", "Packets"], aucuneSource: "No active local source.",
      amont: "Upstream casters", amontN: function (n) { return n + " sources"; }, noeuds: "Nodes", noeudsCols: ["Node", "Status", "Updated", "Endpoints"],
      injoignableTxt: "The caster does not answer the hub: check that the caster service is running.",
      details: "Technical details", memoire: "Raw memory statistics", metriques: "Caster Prometheus metrics", indisponible: "unavailable",
      etat: "Public status page", etatTxt: "A page without an account that shows the state of the mountpoints (online, age, rate, messages), with no rover, no IP address, no account. Only bases whose owner agreed appear on it.",
      publier: function (p) { return "Publish the status page at " + p; }, enregistrer: "Save", ouvrir: "Open the public page",
      etatIllisible: "The saved setting is unreadable. Check publication in Public pages.", seulAdmin: "Only an administrator can change it.",
      publiee: "published", eteinteP: "off",
      accords: function (a, b) { return a + " base(s) out of " + b + " with their owner’s consent."; }, retirer: "Withdraw consent",
      retirerQ: function (mp) { return "Remove " + mp + " from the public page? Only its owner can give consent again."; },
      inspect: "RTCM inspector", inspectTxt: "Listens to a stream for a few seconds (15 s at most) and decodes the frames.",
      mp: "Mountpoint", duree: "Duration (s)", complet: "Full decoding", ecouter: "Listen", ecoute: function (m, s) { return "Listening to " + m + " for " + s + " s…"; },
      trames: "Frames", octets: "Bytes", crc: "CRC errors", types: "Types", parType: "By type", typeCols: ["Type", "Family", "Count", "Average size"],
      aucuneTrame: function (s) { return "No frame received in " + s + " s: is the stream active?"; }, mpInvalide: "Invalid mountpoint.",
      demandeT: "Confirm this change?",
      demandeOui: "Confirm",
      demandeNon: "Cancel",
      regenQ: "Rewrite the caster configuration (list of bases, source passwords, blocked addresses) from the database, then reload it? Connected rovers are not cut.",
      rechargerQ: "Reload the caster (it rereads its files) without regenerating the configuration? Connected rovers are not cut.",
      regenOk: "Configuration regenerated and reloaded.", regenSame: "Configuration unchanged; caster reloaded.", rechargeOk: "Caster reloaded.",
      enregistre: "Setting saved.", echec: "Failed: "
    }
  };
  // retours : réponse visible à chaque clic sur un choix, dans la carte du réglage ({cle: {sorte, texte}}) ;
  // attente : choix en cours d'enregistrement ({cle, valeur}), montré choisi jusqu'à la réponse du hub.
  var etatPage = { action: "signal", onglet: null, message: null, inspection: null, inspMp: "", inspS: 5, inspFull: false, rendus: [],
    retours: {}, voir: null, pubBrouillon: null, attente: null };

  var ongletRendre;
  window.addEventListener("hashchange", function () {
    var cle = location.hash.slice(1);
    if (!ongletRendre || ONGLETS.indexOf(cle) < 0) { return; }
    etatPage.onglet = cle;
    etatPage.message = null;
    etatPage.retours = {};
    ongletRendre();
    var lien = document.querySelector('[data-lang]:not([hidden]) main nav:not(.r2) a[aria-current="page"]');
    if (lien) { lien.focus(); }
  });
  function onglet() {
    if (!etatPage.onglet) { var h = location.hash.replace(/^#/, ""); etatPage.onglet = ONGLETS.indexOf(h) >= 0 ? h : "ports"; }
    return etatPage.onglet;
  }
  function chiffre(label, valeur) {
    return '<span class="cs-valeur"><span>' + label + '</span><span style="' + VR.MONO + ';font-size:14.5px">' + valeur + "</span></span>";
  }
  function recommandeEtq(t) {
    return '<span style="display:inline-flex;align-items:center;gap:5px;padding:2px 9px 2px 6px;border-radius:999px;font-size:13px;font-weight:600;color:var(--okt);border:1px solid color-mix(in srgb,var(--ok) 40%,transparent);background:color-mix(in srgb,var(--ok) 10%,transparent)">' +
      VR.ico(VR.I.coche, { taille: 12, trait: "2.4", couleur: "var(--ok)" }) + t.recommande + "</span>";
  }
  function differentEtq(t) {
    return '<span class="hw" style="display:inline-flex;align-items:center;gap:6px;padding:3px 10px;border-radius:999px;font-size:13px;font-weight:600;color:var(--warnt);border:1px solid color-mix(in srgb,var(--warn) 45%,transparent);background:color-mix(in srgb,var(--warn) 10%,transparent)">' +
      VR.ico(VR.I.alerte, { taille: 13, trait: "2.2", couleur: "var(--warn)" }) + t.different + "</span>";
  }
  // Pastille au cadenas « fonction éteinte » (petite).
  function eteinteEtq(texte) {
    return '<span style="display:inline-flex;align-items:center;gap:5px;padding:2px 9px 2px 6px;border-radius:999px;border:1px solid var(--ink2);color:var(--ink);font-size:13px;font-weight:600;white-space:nowrap">' +
      VR.ico(VR.I.cadenas, { taille: 12, trait: "2", couleur: "var(--ink2)" }) + texte + "</span>";
  }
  function fieldset(titre, droite, texte, corps) {
    return '<fieldset class="fs" style="display:flex;flex-direction:column;gap:10px;padding:20px 0;border-top:1px solid var(--line)"><legend style="display:contents"></legend><div style="display:flex;align-items:center;justify-content:space-between;gap:8px 14px;flex-wrap:wrap"><span style="' +
      VR.POLICE_TITRE + ';font-size:17px;font-weight:600">' + titre + "</span>" + (droite || "") + '</div><p style="margin:0;font-size:13.5px;line-height:1.55;color:var(--mut);max-width:72ch">' + texte + "</p>" + (corps || "") + "</fieldset>";
  }
  function note(t) { return '<p style="margin:0;font-size:13px;line-height:1.5;color:var(--mut)">' + t + "</p>"; }
  // Ligne libellé / valeur.
  function ligne(label, valeur) {
    return '<div style="display:flex;flex-direction:column;gap:4px;padding:12px 0;border-top:1px solid var(--line)"><span style="font-size:13px;color:var(--mut)">' + label +
      '</span><span style="font-size:14px;display:flex;gap:8px;flex-wrap:wrap;align-items:center">' + valeur + "</span></div>";
  }
  function tableau(cols, rangs, min) {
    return '<div class="tbl"><table style="min-width:' + (min || 600) + 'px"><thead><tr>' + cols.map(function (c) { return "<th>" + c + "</th>"; }).join("") + "</tr></thead><tbody>" +
      rangs.map(function (r) { return "<tr>" + r.map(function (c, i) { return i === 0 ? '<td class="m">' + c + "</td>" : "<td>" + c + "</td>"; }).join("") + "</tr>"; }).join("") + "</tbody></table></div>";
  }
  function panneau(c, icone, titre, droite, corps) { return '<section class="p c' + c + '">' + VR.tete(icone, titre, droite) + corps + "</section>"; }

  // ---- réglages
  function nomRadio(cle) { return "s" + (NOMS_FR[cle] || cle).replace(/[^\p{L}\p{N}]/gu, "").slice(0, 16); }
  function texteChoix(t, cle, v) {
    var cat = t.reglages[cle], k = String(v);
    if (cle === "silent_source_s" && etatPage.action === "cut" && cat) { return cat.choixCoupe[k] || cat.autreCoupe(k); }
    if (cat && cat.choix[k]) { return cat.choix[k]; }
    if (cat && cat.autre) { return cat.autre(k); }
    return [VR.esc(k), "", VR.esc(k)];
  }
  function court(t, cle, v) { return texteChoix(t, cle, v)[2]; }
  // Raison d'un choix éteint : [texte simple, détail technique] (le détail n'est jamais dans la phrase).
  function raisonTexte(t, code, s) {
    var r = t.raisons[code];
    if (typeof r === "function") { r = r(VR.esc((s && s.variable) || "")); }
    return Array.isArray(r) ? r : [VR.esc(code || ""), ""];
  }
  // Infobulle discrète (« i ») portant le détail technique, pour qui administre le serveur.
  function infobulle(t, tech) {
    return tech ? ' <span class="cs-tech" title="' + VR.esc(t.tech + " : " + tech) + '" aria-label="' + VR.esc(t.tech + " : " + tech) +
      '" style="display:inline-flex;align-items:center;justify-content:center;width:18px;height:18px;border-radius:50%;border:1px solid var(--line);color:var(--mut);font-size:13px;font-style:normal;cursor:help;vertical-align:middle">i</span>' : "";
  }
  function raison(t, code, s) { var r = raisonTexte(t, code, s); return r[0] + infobulle(t, r[1]); }
  function dateLongue(iso, lg) {
    var d = new Date(iso);
    return isNaN(d.getTime()) ? "—" : d.toLocaleDateString(lg === "en" ? "en-US" : "fr-FR", { day: "numeric", month: "long", year: "numeric" });
  }
  // Texte du choix « fichier fourni » : date d'expiration lue par le hub dans fullchain.pem.
  function texteFichier(lg, t, s) {
    var f = s.file || {};
    if (f.not_after) { return (new Date(f.not_after).getTime() < Date.now() ? t.expire0 : t.expire)(VR.esc(dateLongue(f.not_after, lg))); }
    // Dossier des certificats non montré : son chemin par défaut porte l'ancien nom du produit ; le
    // réglage HUB_CASTER_TLS_DIR est nommé à la place.
    return f.error === "certificate_unreadable" ? t.certIllisible + infobulle(t, "fullchain.pem (HUB_CASTER_TLS_DIR)") : t.certAbsent;
  }
  // Choix d'un réglage vu par le compte connecté : {ok} s'il peut le prendre, sinon {raison} (code).
  // Double authentification « demandée aux opérateurs » : éteinte tant que le compte qui clique ne l'a
  // pas lui-même (le hub refuse aussi : mfa_self_required), pour qu'il ne s'enferme pas dehors.
  function permis(s, c, d) {
    if (c.available === false) { return { raison: c.reason || s.reason }; }
    if (!s.editable) { return { raison: s.reason || "env_variable" }; }
    if (!(d.me && d.me.role === "admin")) { return { raison: "role" }; }
    if (s.key === "mfa" && c.value === "staff" && d.totp && d.totp.enabled === false) { return { raison: "mfa_self_required" }; }
    return { ok: true };
  }
  // Texte d'un refus : avec l'infobulle technique dans la carte ; sans (texte seul) pour le message du clic.
  function texteRaison(t, code, s, d, seul) {
    if (code === "role") { return t.raisons.role(d.me ? t.roles[d.me.role] || "" : "")[0]; }
    return seul ? raisonTexte(t, code, s)[0] : raison(t, code, s);
  }
  // Message d'un clic, dans la carte (même gabarit que VR.message, mis en forme ici : la feuille de style
  // ne le fait que pour la page de connexion).
  // Fenêtre de confirmation de la page (pas window.confirm : un navigateur peut la bloquer, et le choix
  // reviendrait alors sans rien dire). Posée à côté de « .app », hors de ce que la relecture des 30 s
  // refait : elle reste ouverte jusqu'à la réponse. Dans un « .app » à elle, qui donne au fond et au texte
  // les couleurs du thème choisi. Échap, « Annuler » ou un clic à côté : non.
  var demande = null;
  function fermerDemande() { if (demande) { var x = demande; demande = null; x.remove(); } }
  function demander(main, t, texte, oui, non, libelleMdp) {
    fermerDemande();
    var bloc = (main && main.closest && main.closest("[data-lang]")) || document.body;
    var page = bloc.querySelector(".app"), hote = document.createElement("div"), habit = document.createElement("div");
    habit.className = page ? page.className : "app";
    habit.setAttribute("style", "min-height:0;background:transparent;container-type:normal");
    hote.appendChild(habit);
    var v = document.createElement("div");
    v.className = "voile";
    v.id = "cs-demande";
    v.innerHTML = '<div class="dlg" role="alertdialog" aria-modal="true" aria-labelledby="cs-demande-t" aria-describedby="cs-demande-x"><h2 id="cs-demande-t">' + VR.esc(t.demandeT) + '</h2><div id="cs-demande-x">' +
      String(texte).split(/\n\n+/).map(function (p) { return "<p style=\"white-space:pre-line\">" + VR.esc(p) + "</p>"; }).join("") +
      '</div><div class="pied">' + VR.bouton(VR.esc(t.demandeNon), { attrs: " data-non" }) + VR.bouton(VR.esc(t.demandeOui), { primaire: true, attrs: " data-oui" }) + "</div></div>";
    var mdp;
    if (libelleMdp) {
      var label = document.createElement("label");
      label.textContent = libelleMdp;
      mdp = document.createElement("input");
      mdp.type = "password";
      mdp.autocomplete = "current-password";
      mdp.required = true;
      label.appendChild(mdp);
      v.querySelector("#cs-demande-x").appendChild(label);
    }
    var fini = false, avant = document.activeElement;
    var finir = function (r) {
      if (fini || (r && mdp && !mdp.reportValidity())) { return; }
      fini = true;
      document.removeEventListener("keydown", echap);
      if (demande === hote) { fermerDemande(); } else { hote.remove(); }
      if (avant && avant.focus && document.contains(avant)) { avant.focus(); }
      if (r) { oui(mdp ? mdp.value : undefined); } else if (non) { non(); }
    };
    var echap = function (ev) {
      if (ev.key === "Escape") { finir(false); }
      if (ev.key === "Tab") {  // le focus reste dans la fenêtre
        var f = v.querySelectorAll("input,button"), i = Array.prototype.indexOf.call(f, document.activeElement);
        ev.preventDefault();
        f[ev.shiftKey ? (i > 0 ? i : f.length) - 1 : (i + 1) % f.length].focus();
      }
    };
    document.addEventListener("keydown", echap);
    v.addEventListener("click", function (ev) { if (ev.target === v) { finir(false); } });
    v.querySelector("[data-non]").addEventListener("click", function () { finir(false); });
    v.querySelector("[data-oui]").addEventListener("click", function () { finir(true); });
    habit.appendChild(v);
    bloc.appendChild(hote);
    demande = hote;
    (mdp || v.querySelector("[data-oui]")).focus();
  }
  function messageCarte(sorte, texte) {
    return VR.message(sorte, texte).replace('style="', 'style="display:flex;gap:10px;align-items:flex-start;padding:12px 14px;border-radius:12px;font-size:14px;line-height:1.45;');
  }
  function retourHtml(cle) {
    var r = etatPage.retours[cle];
    // Marge de défilement : la réponse montrée par scrollIntoView ne touche pas le bord de l'écran (le rendu
    // partiel garde la page à sa place, au demi-pixel près).
    return '<div class="cs-retour" data-retour="' + VR.esc(cle) + '" role="status" aria-live="polite" style="scroll-margin:12px">' + (r ? messageCarte(r.sorte, r.texte) : "") + "</div>";
  }
  // Un réglage de l'API (castreg.h) au balisage de base (« fieldset.fs », options à choix). Chaque choix
  // réagit au clic (brancher) : permis, il s'enregistre ; éteint, la carte dit pourquoi et quoi faire.
  function reglage(lg, t, s, d) {
    var cat = t.reglages[s.key] || { titre: VR.esc(s.key), texte: "" };
    var texte = s.key === "silent_source_s" && etatPage.action === "cut" ? cat.texteCoupe : cat.texte;
    var choix = Array.isArray(s.choices) ? s.choices : [];
    var reco = choix.filter(function (c) { return c.value === s.recommended; })[0];
    var differe = s.current !== null && s.current !== undefined && s.current !== s.recommended && reco && reco.available;
    var att = etatPage.attente && etatPage.attente.cle === s.key ? etatPage.attente.valeur : undefined;
    var raisonsVues = {};
    var o = choix.map(function (c, i) {
      var on = att !== undefined ? c.value === att : c.value === s.current, dispo = c.available !== false, pm = permis(s, c, d), ok = !!pm.ok;
      var tx = texteChoix(t, s.key, c.value), desc = s.key === "certificate" && c.value === "file" && dispo ? texteFichier(lg, t, s) : tx[1];
      if (!dispo && c.reason) { desc = raison(t, c.reason, s); raisonsVues[c.reason] = 1; }
      if (dispo && pm.raison === "mfa_self_required") { desc = tx[1] + " " + raison(t, pm.raison, s); }
      return '<label data-i="' + i + '" style="display:flex;gap:12px;padding:12px 14px;border-radius:12px;cursor:pointer;border:1px ' + (dispo ? "solid" : "dashed") + " var(--" + (on || !dispo ? "ink2" : "line") + ");background:" +
        (on ? "var(--p2)" : "transparent") + '"><input type="radio" name="' + nomRadio(s.key) + '"' + (on ? " checked" : "") + (ok ? "" : " disabled") +
        ' style="position:absolute;opacity:0;width:1px;height:1px"><span aria-hidden="true" style="width:20px;height:20px;border-radius:50%;flex:none;border:2px solid var(--' + (on ? "ink" : "line") +
        ');display:flex;align-items:center;justify-content:center;margin-top:1px">' + (on ? '<span style="width:10px;height:10px;border-radius:50%;background:var(--ink)"></span>' : "") +
        '</span><span style="flex:1;min-width:0;display:flex;flex-direction:column;gap:3px"><span style="display:flex;align-items:center;gap:8px;flex-wrap:wrap;font-size:14.5px;font-weight:600;color:var(--ink)">' +
        tx[0] + (c.value === s.recommended ? recommandeEtq(t) : "") + (dispo ? "" : eteinteEtq(t.eteint)) + '</span><span style="font-size:13px;line-height:1.5;color:var(--ink2)">' + desc + "</span></span></label>";
    }).join("");
    var droite = (differe ? differentEtq(t) : "") + (!s.editable && s.reason ? eteinteEtq(t.eteinte) : "");
    var pied = "";
    // La raison du réglage n'est pas répétée si un choix éteint la montre déjà (versions NTRIP).
    if (!s.editable && s.reason && !raisonsVues[s.reason]) { pied += note(raison(t, s.reason, s)); }
    if (s.key === "ports" && s.written_at) { pied += note(t.ecrit(VR.esc(VR.moment(s.written_at, lg)))); }
    if (s.key === "log_detail" && s.current !== "off") {
      pied += note((s.until ? t.detailFin(VR.esc(VR.moment(s.until, lg))) + " " : "") + t.detailLire + ' <code style="overflow-wrap:anywhere">docker compose exec caster sh -c \'cat /etc/rtkc/generated/journal-detaille.log*\'</code>');
    }
    etatPage.rendus.push({ cle: s.key, valeurs: choix.map(function (c) { return c.value; }) });
    return fieldset(cat.titre, droite, texte, '<div style="display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:10px">' + o + "</div>" + pied + retourHtml(s.key))
      .replace('<fieldset class="fs"', '<fieldset class="fs" data-cle="' + VR.esc(s.key) + '"');
  }
  function reglagesDe(set, ong) { return (set && Array.isArray(set.settings) ? set.settings : []).filter(function (s) { return s.tab === ong; }); }

  function contenuOnglet(lg, t, d, o) {
    var esc = o.esc, set = d.reglages, st = d.status, cur = onglet(), op = d.me && (d.me.role === "admin" || d.me.role === "operator");
    var admin = d.me && d.me.role === "admin";
    etatPage.rendus = [];
    if (cur === "acces" || cur === "ports" || cur === "limites") {
      var rs = reglagesDe(set, cur), corps = rs.map(function (s) { return reglage(lg, t, s, d); }).join("");
      var n = rs.length;
      if (cur === "acces") { n++; corps += publique(lg, t, d, admin); }
      if (!set) { corps = VR.inconnu(lg, t.injoignableTxt); }
      return panneau(8, cur === "ports" ? "caster" : cur === "acces" ? "cadenas" : "reglages", t.onglets[cur], t.reglagesN(n),
        (set && set.settings_unreadable ? VR.message("warn", t.illisible) : "") + corps);
    }
    if (cur === "journal") {
      var j = set && Array.isArray(set.journal) ? set.journal : null;
      var val = function (s, v) { return v === null || v === undefined ? "—" : court(t, s, v); };
      return panneau(12, "horloge", t.journalT, j ? esc(VR.nombre(j.length, lg)) : null, !j ? VR.inconnu(lg, t.injoignableTxt) : j.length ?
        tableau(t.journalCols, j.map(function (x) {
          var cat = t.reglages[x.key];
          return [esc(VR.moment(x.at, lg)), x.actor ? esc(x.actor) : x.key === "silent_source_cut" ? t.automatique : "—", cat ? cat.court : esc(x.key), val(x.key, x.from), val(x.key, x.to)];
        }), 640) : VR.vide("vide", VR.VIDE_TXT[lg].rien, t.aucunChangement));
    }
    // Sourcetable : fichiers écrits, adresses, sources, inspecteur, détails.
    var f = (set && Array.isArray(set.files) ? set.files : []).map(function (x) {
      return [esc(x.name), x.present ? esc(VR.moment(x.updated_at, lg)) : t.absent, x.present ? esc(VR.octets(x.bytes, lg)) : "—"];
    });
    var adr = (set && Array.isArray(set.ports) ? set.ports : []).map(function (p) {
      var a = p.host ? esc(p.host) + ":" + esc(p.port) : t.nonReglee;
      return ligne(esc(t.role[p.role] || p.role) + infobulle(t, t.parVariable(esc(p.setting))), '<b style="font-weight:600;' + VR.MONO + '">' + a + "</b>");
    }).join("");
    var h = panneau(8, "reglages", t.fichiersT, null, tableau(t.fichiersCols, f, 480)) + panneau(4, "caster", t.adresses, null, note(t.adressesTxt) + adr);
    // Ajout (sources, inspecteur, détails) : partie ajoutée, après les panneaux
    h += '</div><!-- vigie:ajouts --><div class="g">' + sources(lg, t, st, o) + '<a class="p c12" href="moteurs.html#rovers-near">' + (lg === "en" ? "Rovers served by NEAR and VBS: see NEAR and VBS" : "Rovers servis par NEAR et VBS : voir NEAR et VBS") + "</a>";
    if (op) { h += inspecteur(lg, t); }
    h += panneau(12, "courbe", t.details, null, "<details><summary>" + t.memoire + '</summary><pre style="white-space:pre-wrap;font-size:13px">' +
      esc(st && st.mem ? JSON.stringify(st.mem, null, 1).slice(0, 200000) : t.indisponible) + "</pre></details>" +
      (st && typeof st.metrics === "string" && st.metrics.trim() ? "<details open><summary>" + t.metriques + '</summary><pre style="white-space:pre-wrap;font-size:13px">' + esc(st.metrics) + "</pre></details>" : ""));
    return h;
  }
  function sources(lg, t, st, o) {
    var esc = o.esc;
    if (!st) { return panneau(12, "base", t.sources, null, VR.inconnu(lg, t.injoignableTxt)); }
    var ls = st.livesources && typeof st.livesources === "object" ? st.livesources : {};
    var local = ls.LOCAL || {}, liste = Object.keys(local.livesources || {}).map(function (k) { return local.livesources[k]; });
    liste.sort(function (a, b) { return String(a.mountpoint).localeCompare(String(b.mountpoint)); });
    var h = panneau(12, "base", t.sources, esc(VR.nombre(liste.length, lg)), !st.up ? VR.vide("inconnu", t.injoignable, t.injoignableTxt) : liste.length ?
      tableau(t.sourcesCols, liste.map(function (l) {
        return [esc(l.mountpoint), VR.point(l.state === "RUNNING" ? "ok" : "warn", esc(l.state)), esc(l.type), esc(VR.nombre(l.nsubscribers, lg)), esc(VR.nombre(l.npackets, lg))];
      }), 640) : VR.vide("vide", VR.VIDE_TXT[lg].rien, t.aucuneSource));
    var amont = Object.keys(ls).filter(function (k) { return k !== "LOCAL"; });
    if (amont.length) {
      h += panneau(6, "caster", t.amont, esc(VR.nombre(amont.length, lg)), amont.map(function (k) {
        var r = ls[k] || {};
        var mps = Object.keys(r.livesources || {}).map(function (x) { return esc(r.livesources[x].mountpoint); });
        return ligne(esc(r.hostname || k) + " · " + t.amontN(mps.length), '<span style="' + VR.MONO + ';font-size:13px">' + mps.join(" ") + "</span>");
      }).join(""));
    }
    var nd = st.nodes && typeof st.nodes === "object" ? Object.keys(st.nodes) : [];
    if (nd.length) {
      h += panneau(6, "puce", t.noeuds, esc(VR.nombre(nd.length, lg)), tableau(t.noeudsCols, nd.map(function (k) {
        var x = st.nodes[k] || {};
        return [esc(k), esc(x.status), esc(VR.moment(x.last_update, lg)), '<code style="font-size:13px">' + esc(JSON.stringify(x.endpoints)) + "</code>"];
      }), 560));
    }
    return h;
  }
  function publique(lg, t, d, admin) {
    var p = d.publique, a = d.accords, esc = VR.esc;
    var c = '<a href="pages-publiques.html">'+(lg==="en"?"Public pages":"Pages publiques")+'</a>';
    if (p && p.enabled && !p.setting_unreadable) { c += '<p><a href="/points-de-montage">'+t.ouvrir+'</a></p>'; }
    if (a && Array.isArray(a.bases)) {
      var oui = a.bases.filter(function (b) { return b.enabled; });
      c += '<div class="cs-accords">' + note(t.accords(oui.length, a.bases.length)) + "</div>" + oui.map(function (b, i) {
        return ligne(esc(b.mountpoint), admin ? VR.bouton(t.retirer, { attrs: ' id="cs-retirer-' + i + '"' }) : "");
      }).join("");
    }
    var voyant = !p ? VR.inconnu(lg,t.etatTxt) : p.setting_unreadable ?
      VR.point("warn",lg === "en" ? "unreadable setting" : "réglage illisible") + VR.message("warn",t.etatIllisible) :
      VR.point("mut", p.enabled ? t.publiee : t.eteinteP);
    return fieldset(t.etat,voyant,t.etatTxt,c);
  }
  // Une fenêtre de lecture côté Hub ne prouve que cette réception. Les dates
  // sont relatives à la fin de l’observation et non à l’époque de la mesure.
  function observation(lg, rep) {
    var fr = lg === "fr", ms = rep.elapsed_ms;
    if (!Number.isSafeInteger(ms) || ms < 0 || !Array.isArray(rep.frames)) { return ""; }
    var refs = {}, niveaux = [], invalides = 0;
    rep.frames.forEach(function (f) {
      if (f.type === 1005 || f.type === 1006) {
        if (f.len !== (f.type === 1005 ? 25 : 27)) { invalides++; return; }
        if (Number.isSafeInteger(f.received_ms) && f.received_ms >= 0 && f.received_ms <= ms) {
          refs[f.type] = ms - f.received_ms;
        }
      }
      var n = f.msm && f.msm.level;
      if (Number.isInteger(n) && n >= 1 && n <= 7 && niveaux.indexOf(n) < 0) { niveaux.push(n); }
    });
    var raison = rep.stop === "limit" ? (fr ? "plafond de 300 trames" : "300-frame limit") :
      rep.stop === "eof" ? (fr ? "fin du flux" : "end of stream") :
      rep.stop === "timeout" ? (fr ? "durée écoulée" : "time elapsed") : (fr ? "fin inconnue" : "unknown end");
    var recues = Object.keys(refs).map(function (k) { return k + " · " + refs[k] + " ms"; });
    var texte = recues.join(" / ") || (fr ? "non observée sur cet intervalle" : "not observed in this window");
    if (invalides) { texte += (fr ? " · longueur incorrecte × " : " · wrong length × ") + invalides; }
    var msm = niveaux.sort().map(function (n) { return "MSM" + n; });
    return '<div data-inspection role="status">' +
      ligne(fr ? "Sonde du Hub" : "Hub probe", VR.esc(rep.mountpoint) + " · " + ms + " ms · " + raison) +
      ligne(fr ? "Référence · âge à la fin de l’écoute" : "Reference · age at end of capture", texte) +
      ligne(fr ? "En-têtes MSM décodés" : "Decoded MSM headers", msm.join(", ") || "—") +
      note(fr ? "Réception sur cet abonnement uniquement. L’âge mesure le temps depuis la lecture par le Hub. La position et la réception des autres rovers restent à vérifier." :
        "This subscription only. Age is measured since the Hub read the frame. Position quality and delivery to other rovers remain unverified.") + "</div>";
  }

  function typeRtcm(v) { return Number.isInteger(v) && 0 < v && v <= 4095; }

  function cadencesRtcm(lg, rep, annonces) {
    var fr = lg === "fr", ms = rep.elapsed_ms, datee = Number.isSafeInteger(ms) && ms >= 0;
    var mesures = new Map(), periodes = rep.announced_period_ms || {};
    (rep.frames || []).forEach(function (trame) {
      if (!typeRtcm(trame.type)) { return; }
      var m = mesures.get(trame.type) || { instants: new Set(), sansDate: false };
      if (datee && Number.isSafeInteger(trame.received_ms) && trame.received_ms >= 0 && trame.received_ms <= ms) {
        m.instants.add(trame.received_ms);
      } else {
        m.sansDate = true;
      }
      mesures.set(trame.type, m);
    });
    var types = new Set(annonces);
    mesures.forEach(function (m, ty) { types.add(ty); });
    if (!types.size) { return ""; }
    var format = new Intl.NumberFormat(lg, { maximumFractionDigits: 4 });
    function secondes(n) { return format.format(n / 1000) + " s"; }

    var lignes = Array.from(types).sort(function (a, b) { return a - b; }).map(function (ty) {
      var periode = annonces.has(ty) && Number.isSafeInteger(periodes[ty]) && periodes[ty] > 0 ? periodes[ty] : null;
      var annonce = periode ? secondes(periode) + (datee && periode > ms ? (fr ? " · hors fenêtre" : " · beyond sample") : "") : "—";
      var mesure = mesures.get(ty);
      if (!datee || (mesure && mesure.sansDate)) { return [ty, annonce, "—", "—", "—", "—"]; }
      var instants = mesure ? Array.from(mesure.instants).sort(function (a, b) { return a - b; }) : [];
      var ecarts = instants.slice(1).map(function (v, i) { return v - instants[i]; }).sort(function (a, b) { return a - b; });
      if (!ecarts.length) { return [ty, annonce, instants.length, "—", "—", "—"]; }
      var n = ecarts.length, mediane = (ecarts[Math.floor((n - 1) / 2)] + ecarts[Math.floor(n / 2)]) / 2;
      return [ty, annonce, instants.length, secondes(mediane), secondes(ecarts[n - 1]),
        periode ? ecarts.filter(function (e) { return e >= 2 * periode; }).length : "—"];
    });
    var cols = fr ? ["Type", "Intervalle annoncé", "Lectures datées", "Intervalle médian", "Écart max.", "Écarts ≥ 2 périodes"] :
      ["Type", "Listed interval", "Timed reads", "Median interval", "Max. gap", "Gaps ≥ 2 periods"];
    return '<div data-cadences-rtcm><h3>' + (fr ? "Cadence de lecture RTCM" : "RTCM read cadence") + "</h3>" +
      note(fr ? "Le Hub date ses blocs de lecture. Pour chaque type, les trames lues à la même milliseconde comptent pour une seule lecture. Les écarts sont calculés entre deux lectures datées, hors début et fin d’écoute. Un écart long peut aussi venir de la mise en tampon. La sonde s’arrête à la durée demandée (15 s au plus), à la fin du flux ou après 300 trames." :
        "The Hub timestamps each read block. For each type, frames read in the same millisecond count as one read. Gaps are measured between two timed reads, excluding the start and end of the sample. Buffering can also cause long gaps. The probe stops at the requested duration (up to 15 s), the end of the stream, or after 300 frames.") +
      tableau(cols, lignes, 650) + "</div>";
  }

  function comparaison(lg, rep, types) {
    var fr = lg === "fr", a = rep.announced_types;
    var titre = fr ? "Types RTCM annoncés dans la table publique" : "RTCM types listed in the public sourcetable";
    var lignes, annonces = new Set();
    if (!Array.isArray(a) || !a.length || !a.every(typeRtcm)) {
      lignes = ligne(titre, fr ? "Liste indisponible pour ce point de montage." : "List unavailable for this mountpoint.");
    } else {
      annonces = new Set(a);
      var vus = new Set(types.map(function (x) { return x.type; }).filter(typeRtcm));
      var liste = function (items) { return Array.from(items).sort(function (x, y) { return x - y; }).join(", ") || "—"; };
      lignes = ligne(titre, liste(annonces)) +
        ligne(fr ? "Annoncés et observés" : "Listed and observed", liste(Array.from(annonces).filter(function (v) { return vus.has(v); }))) +
        ligne(fr ? "Annoncés, non observés pendant l’écoute" : "Listed, unobserved during the sample", liste(Array.from(annonces).filter(function (v) { return !vus.has(v); }))) +
        ligne(fr ? "Observés hors de la liste publique" : "Observed outside the public list", liste(Array.from(vus).filter(function (v) { return !annonces.has(v); }))) +
        note(fr ? "Pour vérifier un type observé moins souvent, prolongez l’écoute ou refaites-la à un autre moment." :
          "To check a less frequent type, listen for longer or sample again at a different time.");
    }
    var lien = rep.base_registered === true && /^[A-Za-z0-9_.-]{1,100}$/.test(rep.mountpoint) ?
      note('<a href="base.html#' + encodeURIComponent(rep.mountpoint) + '">' + (fr ? "Voir la disponibilité sur la fiche de la base" : "View availability on the base page") + "</a>") : "";
    return '<div data-comparaison-rtcm>' + lignes + cadencesRtcm(lg, rep, annonces) + lien + "</div>";
  }

  function inspecteur(lg, t) {
    var r = etatPage.inspection, esc = VR.esc;
    var form = '<div class="fg fg3"><div class="fd "><label for="cs-mp">' + t.mp + '</label><input id="cs-mp" value="' + esc(etatPage.inspMp) + '" autocomplete="off"></div>' +
      '<div class="fd "><label for="cs-s">' + t.duree + '</label><input id="cs-s" type="number" min="1" max="15" value="' + esc(etatPage.inspS) + '"></div>' +
      '<div class="fd "><label for="cs-full">' + t.complet + '</label><select id="cs-full"><option value=""' + (etatPage.inspFull ? "" : " selected") + ">" + (lg === "en" ? "No" : "Non") +
      '</option><option value="1"' + (etatPage.inspFull ? " selected" : "") + ">" + (lg === "en" ? "Yes" : "Oui") + "</option></select></div></div>" +
      '<div style="display:flex;gap:10px;flex-wrap:wrap;margin-top:14px">' + VR.bouton(t.ecouter, { primaire: true, icone: "fleche", attrs: ' id="cs-ecouter"' }) + "</div>";
    var res = "";
    if (r && r.attente) { res = note(t.ecoute(esc(r.mp), r.s)); }
    else if (r && r.erreur) { res = VR.message("err", r.erreur); }
    else if (r && r.rep) {
      var fr = r.rep.frames || [], par = {};
      fr.forEach(function (x) { var k = x.type; par[k] = par[k] || { type: x.type, family: x.family, n: 0, len: 0 }; par[k].n++; par[k].len += x.len || 0; });
      var types = Object.keys(par).map(function (k) { return par[k]; }).sort(function (a, b) { return a.type - b.type; });
      res = observation(lg, r.rep) + comparaison(lg, r.rep, types) + ligne(t.trames + " · " + t.octets + " · " + t.crc + " · " + t.types, '<b style="font-weight:600">' + esc(VR.nombre(fr.length, lg)) + " · " + esc(VR.octets(r.rep.bytes, lg)) + " · " +
        esc(VR.nombre(r.rep.crc_errors, lg)) + " · " + esc(VR.nombre(types.length, lg)) + "</b>") +
        (fr.length ? tableau(t.typeCols, types.map(function (x) { return [esc(x.type), esc(x.family), esc(VR.nombre(x.n, lg)), esc(VR.nombre(x.len / x.n, lg)) + " o"]; }), 480) +
          "<details><summary>JSON</summary><pre style=\"white-space:pre-wrap;font-size:13px\">" + esc(JSON.stringify(r.rep, null, 1).slice(0, 300000)) + "</pre></details>" : note(t.aucuneTrame(esc(Number.isFinite(r.rep.elapsed_ms) ? r.rep.elapsed_ms / 1000 : r.rep.seconds))));
    }
    return panneau(12, "courbe", t.inspect, null, note(t.inspectTxt) + '<div style="margin-top:14px">' + form + "</div>" + '<div style="margin-top:14px">' + res + "</div>");
  }

  // « Prendre les choix recommandés » : un réglage à changer que ce compte peut prendre (pas la double
  // authentification « demandée aux opérateurs » tant que la sienne n'est pas activée).
  function prenable(x, d) { return !(x.key === "mfa" && x.recommended === "staff" && d.totp && d.totp.enabled === false); }
  // Phrase du bas du panneau « Ce que changera » : vraie pour les réglages qui changeront.
  function piedChangera(t, liste, set) {
    var regs = {};
    (set && Array.isArray(set.settings) ? set.settings : []).forEach(function (s) { regs[s.key] = s; });
    return liste.some(function (x) { return regs[x.key] && regs[x.key].applies === "caster_restart"; }) ? t.auRedemarrage : t.sansCoupure;
  }

  Vigie.page({
    onglet: "caster.html", sous: "caster.html",
    titre: { fr: "Réglages du caster", en: "Caster settings" },
    intervalle: 30000,
    eteints: function (d) { return d ? VR.eteints(d.vbs) : null; },
    charger: function (api) {
      return Promise.all([VR.lire(api, "/api/v1/me"), VR.lire(api, "/api/v1/caster/status"), VR.lire(api, "/api/v1/caster/settings"), VR.lire(api, "/api/v1/overview"),
        VR.lire(api, "/api/v1/public-status/settings"), VR.lire(api, "/api/v1/public-status/consent"), VR.lireVbs(api),
        // Double authentification du compte connecté : « demandée aux opérateurs » ne lui est permise
        // qu'une fois la sienne activée (inconnue : null, le hub tranche).
        VR.lire(api, "/api/v1/auth/totp")]).then(function (r) {
        return { vbs: r[6], me: r[0], status: r[1], reglages: r[2], ov: r[3], publique: r[4], accords: r[5], totp: r[7] };
      });
    },
    contenu: function (lg, d, o) {
      var t = TXT[lg], esc = o.esc, set = d.reglages, st = d.status, ov = d.ov || {}, so = ov.sessions_open || {};
      var sm = set && Array.isArray(set.settings) ? set.settings.filter(function (x) { return x.key === "silent_source_s"; })[0] : null;
      etatPage.action = sm && sm.action === "cut" ? "cut" : "signal";
      var op = d.me && (d.me.role === "admin" || d.me.role === "operator"), admin = d.me && d.me.role === "admin";
      var diff = set && Array.isArray(set.diff) ? set.diff : [], tous = set && Array.isArray(set.to_apply) ? set.to_apply : [];
      var appl = tous.filter(function (x) { return prenable(x, d); }), ecartes = tous.filter(function (x) { return !prenable(x, d); });
      var actions = admin && appl.length ? '<a href="#" style="display:inline-flex;align-items:center;gap:8px;min-height:48px;padding:0 20px;border-radius:12px;background:var(--ok);color:var(--onacc);font-weight:600;font-size:15px">' +
        VR.ico(VR.I.coche, { taille: 18, trait: "2.2" }) + t.prendre + "</a>" : "";
      var tx = ov.traffic_24h ? Number(ov.traffic_24h.tx_bytes) : NaN;
      var etat = !st ? VR.VIDE_TXT[lg].inconnue : st.up ? t.enService : t.injoignable + " · " + t.injoignableTxt;
      var bilan = '<div role="status" class="bilan-page"' + (st ? ' data-etat="' + (st.up ? "ok" : "warn") + '"' : "") + ">" + etat + "</div>";
      var bande = '<div class="g"><section class="p c12 cs-mesures">' + bilan +
        chiffre(t.sessions, st && st.up && ov.sessions_open ? t.sessionsV(esc(VR.nombre(Number(so.client) || 0, lg)), esc(VR.nombre((Number(so.source) || 0) + (Number(so.source_fetcher) || 0), lg))) : "—") +
        chiffre(t.debit, isFinite(tx) ? esc(VR.debit(tx / 86400, lg)) : "—") +
        chiffre(t.sourcetable, set && set.sourcetable_at ? esc(t.regeneree(VR.moment(set.sourcetable_at, lg))) : set ? t.jamais : "—") +
        chiffre(t.dernier, set && set.reloaded_at ? esc(VR.moment(set.reloaded_at, lg)) : set ? t.pasEncore : "—") +
        (op ? '<span style="margin-left:auto;display:flex;gap:10px;flex-wrap:wrap">' + VR.bouton(t.regen, { icone: "recharger" }) + VR.bouton(t.recharger, { icone: "recharger" }) + "</span>" : "") +
        "</section></div>";
      var cur = onglet(), parOnglet = {};
      diff.forEach(function (x) { parOnglet[x.tab] = (parOnglet[x.tab] || 0) + 1; });
      var nav = '<nav class="cs-onglets" aria-label="' + t.ongletsAria + '">' +
        ONGLETS.map(function (k) {
          var on = k === cur;
          return '<a href="#"' + (on ? ' aria-current="page"' : "") + ' style="flex:none;display:flex;align-items:center;gap:8px;min-height:44px;padding:0 14px;font-size:14px;font-weight:' +
            (on ? "600;color:var(--ink);border-bottom:2px solid var(--ink)" : "500;color:var(--mut);border-bottom:2px solid transparent") + '">' + t.onglets[k] +
            (parOnglet[k] ? '<span style="font:600 13px \'IBM Plex Mono\',ui-monospace,monospace;padding:1px 7px;border-radius:9px;background:var(--warn);color:var(--onacc)">' + parOnglet[k] + "</span>" : "") + "</a>";
        }).join("") + "</nav>";
      var droite = "";
      if (cur === "acces" || cur === "ports" || cur === "limites") {
        droite = panneau(4, "reglages", t.changera, t.reglagesN(appl.length), (appl.length ? appl.map(function (x) {
          var c = t.reglages[x.key];
          return ligne((c ? c.court : esc(x.key)) + " · " + (t.onglets[x.tab] || esc(x.tab)), '<s style="color:var(--mut)">' + court(t, x.key, x.current) + '</s><span aria-hidden="true">→</span><b style="font-weight:600">' +
            court(t, x.key, x.recommended) + "</b>");
        }).join("") : note(t.rienAChanger)) + ecartes.map(function (x) {
          var c = t.reglages[x.key];
          return ligne((c ? c.court : esc(x.key)) + " · " + (t.onglets[x.tab] || esc(x.tab)), '<span style="color:var(--mut)">' + t.sansMfa + "</span>");
        }).join("") + '<p style="margin:12px 0 0;font-size:13px;line-height:1.5;color:var(--mut)">' + piedChangera(t, appl, set) + "</p>");
      }
      var msg = etatPage.message ? VR.message(etatPage.message.sorte, etatPage.message.texte) : "";
      return VR.ph(t.titre, t.phrase, actions) + VR.rang2(lg, "caster.html", VR.eteints(d.vbs)) + msg + bande + nav + '<div class="g">' + contenuOnglet(lg, t, d, o) + droite + "</div>";
    },
    brancher: function (main, d, o) {
      ongletRendre = o.rendre;
      VR.suivre(o);
      VR.brancherReessayer(main, o);
      var lg = o.langue(), t = TXT[lg];
      var dire = function (sorte, texte) { etatPage.message = { sorte: sorte, texte: texte }; o.rendre(); };
      var echec = function (e) { dire("err", t.echec + VR.raison(e, lg)); };
      var regler = function (corps, ok) {
        o.api("/api/v1/caster/settings", { methode: "PUT", corps: corps }).then(function () { etatPage.message = { sorte: "ok", texte: ok || t.enregistre }; o.rafraichir(); }, echec);
      };
      // Confirmation des changements qui demandent une précaution (ports, double authentification).
      var precaution = function (corps) {
        var q = [];
        if (corps.ports) { q.push(t.portsQ(texteChoix(t, "ports", corps.ports)[0]) + (corps.ports === "443" ? t.portsQ443 : "")); }
        if (corps.mfa === "staff") { q.push(t.mfaQ); }
        if (corps.silent_source_action === "cut") { q.push(t.coupeQ); }
        if (corps.log_detail === "24h") { q.push(t.detailQ); }
        if (corps.log_detail === "always") { q.push(t.detailToujoursQ); }
        return q;
      };
      var nav = main.querySelectorAll("nav[aria-label]:not(.r2) a");
      nav.forEach(function (a, i) {
        a.addEventListener("click", function (ev) { ev.preventDefault(); etatPage.onglet = ONGLETS[i]; etatPage.message = null; etatPage.retours = {}; o.rendre(); });
      });
      var boutons = main.querySelectorAll("section.p.c12 > span > button");
      if (boutons[0]) {
        boutons[0].addEventListener("click", function () {
          demander(main, t, t.regenQ, function () {
            boutons[0].disabled = true;
            o.api("/api/v1/caster/reload", { methode: "POST" }).then(function (r) {
              etatPage.message = { sorte: "ok", texte: r && r.regenerated ? t.regenOk : t.regenSame }; o.rafraichir();
            }, echec);
          });
        });
      }
      if (boutons[1]) {
        boutons[1].addEventListener("click", function () {
          demander(main, t, t.rechargerQ, function () {
            boutons[1].disabled = true;
            o.api("/api/v1/caster/hot-reload", { methode: "POST" }).then(function () { etatPage.message = { sorte: "ok", texte: t.rechargeOk }; o.rafraichir(); }, echec);
          });
        });
      }
      var prendre = main.querySelector(".ph a[href='#']");
      if (prendre) {
        prendre.addEventListener("click", function (ev) {
          ev.preventDefault();
          var corps = {}, lignes = [];
          (d.reglages.to_apply || []).filter(function (x) { return prenable(x, d); }).forEach(function (x) {
            corps[x.key] = x.recommended;
            lignes.push("• " + (t.reglages[x.key] ? t.reglages[x.key].court : x.key) + " : " + court(t, x.key, x.current) + " → " + court(t, x.key, x.recommended));
          });
          demander(main, t, t.prendreQ(lignes.join("\n")) + precaution(corps).map(function (q) { return "\n\n" + q; }).join(""), function () {
            regler(corps, corps.ports ? t.portsOk : null);
          });
        });
      }
      // Choix d'un réglage : chaque clic a une réponse visible dans la carte (data-retour), près du choix.
      // Permis : montré choisi tout de suite, enregistré (PUT), puis le résultat ou l'erreur du hub ; éteint
      // (ou réservé à l'administrateur, ou déjà en service) : la carte dit pourquoi et quoi faire.
      // La réponse au dernier clic reste à l'écran : la carte défile juste assez pour la montrer.
      // Attendre la fin du rendu et le retour du focus, avant la prochaine peinture.
      // Une minuterie laissait apparaître un premier écran avec la réponse hors champ.
      if (etatPage.voir) {
        var vu = main.querySelector('[data-retour="' + etatPage.voir + '"]');
        etatPage.voir = null;
        if (vu && vu.firstChild && vu.scrollIntoView) {
          queueMicrotask(function () {
            if (vu.isConnected) { vu.scrollIntoView({ block: "nearest", behavior: "instant" }); }
          });
        }
      }
      var applique = { now: "faitMaintenant", caster_restart: "faitRedemarrage", poller_minute: "faitMinute", poller_5s: "faitSecondes" };
      var regs = {};
      (d.reglages && Array.isArray(d.reglages.settings) ? d.reglages.settings : []).forEach(function (x) { regs[x.key] = x; });
      var retour = function (cle, sorte, texte) { etatPage.retours = {}; etatPage.retours[cle] = { sorte: sorte, texte: texte }; etatPage.voir = cle; };
      var choisir = function (cle, i) {
        var s = regs[cle], c = s && Array.isArray(s.choices) ? s.choices[i] : null;
        if (!c || (etatPage.attente && etatPage.attente.cle === cle)) { return; }
        var libelle = texteChoix(t, cle, c.value)[0].replace(/<[^>]*>/g, "");
        var pm = permis(s, c, d);
        etatPage.message = null;
        if (!pm.ok) { retour(cle, "warn", texteRaison(t, pm.raison, s, d, true)); o.rendre(); return; }
        if (c.value === s.current) { retour(cle, "ok", t.dejaChoisi); o.rendre(); return; }
        var corps = {};
        corps[cle] = c.value;
        if (cle === "mfa" && c.value === "optional" && d.totp && d.totp.enabled === false) {
          demander(main, t, lg === "fr" ? "Rendre la double authentification facultative pour l’équipe ?" :
            "Make two-factor authentication optional for the team?", function (mdp) {
            enregistrer(cle, s, c, libelle, { mfa: "optional", current_password: mdp });
          }, null, lg === "fr" ? "Votre mot de passe actuel" : "Your current password");
          return;
        }
        var q = precaution(corps);
        if (q.length) {
          demander(main, t, q.join("\n\n"), function () { enregistrer(cle, s, c, libelle, corps); }, function () { retour(cle, "warn", t.rienChange); o.rendre(); });
          return;
        }
        enregistrer(cle, s, c, libelle, corps);
      };
      var enregistrer = function (cle, s, c, libelle, corps) {
        etatPage.attente = { cle: cle, valeur: c.value };
        retour(cle, "warn", t.enCours(libelle));
        o.rendre();
        o.api("/api/v1/caster/settings", { methode: "PUT", corps: corps }).then(function () {
          etatPage.attente = null;
          retour(cle, "ok", t[applique[s.applies] || "faitMaintenant"](libelle));
          o.rafraichir();
        }, function (e) {
          etatPage.attente = null;
          var code = e && e.code, txt = code && t.raisons[code] ? raisonTexte(t, code, s)[0] : VR.raison(e, lg);
          retour(cle, "err", t.pasEnregistre(txt));
          o.rendre();
        });
      };
      main.querySelectorAll("fieldset.fs[data-cle]").forEach(function (fs) {
        var cle = fs.getAttribute("data-cle");
        fs.querySelectorAll("label[data-i]").forEach(function (lab) {
          var i = Number(lab.getAttribute("data-i"));
          // Le clic sur le libellé est traité ici (le choix n'est coché qu'après la réponse du hub) ; le
          // clavier (flèches sur les choix permis) passe par « change ».
          lab.addEventListener("click", function (ev) { ev.preventDefault(); choisir(cle, i); });
          var inp = lab.querySelector("input");
          if (inp) { inp.addEventListener("change", function () { choisir(cle, i); }); }
        });
      });
      var oui = d.accords && Array.isArray(d.accords.bases) ? d.accords.bases.filter(function (b) { return b.enabled; }) : [];
      oui.forEach(function (b, i) {
        var btn = main.querySelector("#cs-retirer-" + i);
        if (!btn) { return; }
        btn.addEventListener("click", function () {
          demander(main, t, t.retirerQ(b.mountpoint), function () {
            o.api("/api/v1/public-status/consent", { methode: "PUT", corps: { mountpoint: b.mountpoint, enabled: false } }).then(function () { etatPage.message = { sorte: "ok", texte: t.enregistre }; o.rafraichir(); }, echec);
          });
        });
      });
      // Saisies de l'inspecteur gardées au fil de la frappe : la relecture des 30 s ne les efface pas.
      [["#cs-mp", "inspMp"], ["#cs-s", "inspS"]].forEach(function (x) {
        var el = main.querySelector(x[0]);
        if (el) { el.addEventListener("input", function () { etatPage[x[1]] = el.value; }); }
      });
      var plein = main.querySelector("#cs-full");
      if (plein) { plein.addEventListener("change", function () { etatPage.inspFull = plein.value === "1"; }); }
      var ec = main.querySelector("#cs-ecouter");
      if (ec) {
        ec.addEventListener("click", function () {
          var mp = main.querySelector("#cs-mp").value.trim(), s = Math.max(1, Math.min(15, parseInt(main.querySelector("#cs-s").value, 10) || 5));
          var full = main.querySelector("#cs-full").value === "1";
          etatPage.inspMp = mp; etatPage.inspS = s; etatPage.inspFull = full;
          if (!/^[A-Za-z0-9_.-]{1,100}$/.test(mp)) { etatPage.inspection = { erreur: t.mpInvalide }; o.rendre(); return; }
          etatPage.inspection = { attente: true, mp: mp, s: s };
          o.rendre();
          var courante = etatPage.inspection;
          o.api("/api/v1/rtcm/inspect/" + encodeURIComponent(mp) + "?seconds=" + s + "&timing=true&compare=true" + (full ? "&full=true" : "")).then(function (r) {
            if (etatPage.inspection !== courante) { return; }
            etatPage.inspection = { rep: r }; o.rendre();
          }, function (e) {
            if (etatPage.inspection !== courante) { return; }
            etatPage.inspection = { erreur: VR.raison(e, lg) }; o.rendre();
          });
        });
      }
    }
  });
})();
