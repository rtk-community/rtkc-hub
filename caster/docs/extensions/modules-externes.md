# Modules du cœur : NATS, ClickHouse, API Protobuf, WASM

**Décision du propriétaire du 30/11/2026** : NATS, ClickHouse, l'API Protobuf et
WebAssembly **font partie du cœur** du caster, construits et essayés avec lui dès l'étape 5
(`docs/conception.md` § 5), et non plus en modules facultatifs développés à la fin. Elle remplace
celle du 29/11/2026 (« modules à part, éteints par défaut », « étape 10 »). Ce qui ne change pas :
une panne de l'un d'eux n'arrête jamais le service NTRIP (§ 1), et sans leurs clés dans
`caster.yaml` le caster se comporte comme l'ancien caster (remplacement sans effort,
`docs/conception.md` § 1). Le caster ne dépend d'aucune base de données : le hub garde la sienne
(PostgreSQL) et lui envoie comptes et réglages (`docs/conception.md` § 4).

**Origine des idées.** La révision de configuration, la quarantaine d'une base et l'arrêt
d'urgence d'un flux viennent d'une proposition d'architecture d’un agent, collée par le
propriétaire dans la conversation (aucun fichier de dépôt). Ce sont des idées de fonctionnement,
réécrites ici avec nos mots ; ce sont des fonctions décrites, pas du code, et à notre connaissance
aucune ne vient du code de l'ancien caster ni d'un autre caster (`AGENTS.md` § 1).

## 1. Règles communes aux quatre modules

1. **Éteint, un module ne change rien.** NTRIP, accès, sourcetable, NEAR et VBS se comportent
   exactement comme l'ancien caster quand les clés d'un module sont absentes de
   `caster.yaml`. **Allumé**, un module ne
   change que ce que cette note lui donne à faire (par exemple, la quarantaine retire une base) ;
   tout le reste du cœur est inchangé.
2. **Construits avec le cœur.** `make` construit le caster avec les quatre modules et leurs
   bibliothèques ; la CI les construit et les essaie à chaque PR (`make normes`, `make test`,
   ASan, valgrind, fuzz). Chaque bibliothèque ajoutée suit la règle 6.
3. **Allumés par la configuration.** Sans leurs clés dans `caster.yaml`, le caster se comporte
   comme l'ancien caster : le banc (01 à 11 et suivants) reste
   identique. Avec ces clés, l'ancien caster ne peut plus lire le fichier (il refuse les clés
   inconnues), comme pour les extensions de `docs/extensions/acces.md`.
4. **Une erreur de module n'arrête pas le service NTRIP.** Un module qui renvoie une erreur ou
   dépasse ses bornes est mis à l'écart, journalisé, compté dans les métriques ; les bases et les
   rovers continuent d'être servis. **Limite honnête** : cette garantie vaut pour les erreurs
   que le module signale. Un défaut mémoire ou un `abort()` dans une bibliothèque chargée dans le
   processus du caster arrête le caster. C'est pourquoi NATS est mis **hors du processus**
   (§ 2), et pourquoi le moteur WASM est choisi sur la qualité de son bac à sable (§ 4). Seule
   exception possible, à décider par le propriétaire : le fichier d'état illisible (§ 3, § 7.2).
5. **Bornes partout** : files d'attente bornées, tailles de message bornées, temps de calcul
   borné, journaux bornés en taille et en durée. Rien n'est lu ni gardé sans limite.
6. **Bibliothèques** : licence compatible AGPL-3.0, version figée, empreinte vérifiée, ligne dans
   `THIRD_PARTY.md` ajoutée par la PR qui l'introduit (`AGENTS.md` § 1, accord de principe du
   propriétaire du 29/11/2026). Ubuntu 24.04 ne fournit pas toutes ces bibliothèques en paquet :
   la PR dit pour chacune si elle est prise en paquet, ou téléchargée à une version figée avec son
   empreinte SHA-256 vérifiée. Les options facultatives d'une bibliothèque restent éteintes
   sauf mention ici.
7. **Données personnelles (RGPD).** Noms de compte, adresses IP et positions de rover sont des
   données personnelles. Un module ne les envoie hors du caster que si cette note le dit, avec :
   aucune position de rover un par un (seulement des totaux par case de 0,01°, environ 1 km, et
   par heure, et seulement les cases d'au moins 5 rovers ; les autres sont regroupées dans une
   case plus grande, elle aussi d'au moins 5 rovers, ou laissées de côté ; une grande case n'est
   jamais publiée dans la même heure que ses propres petites cases, pour qu'on ne puisse pas les
   soustraire ; un seul niveau de regroupement, de 0,1° (environ 10 km)), aucun mot de passe ni
   empreinte de mot de passe, et les durées de conservation du § 7.1.
8. **Preuves** de chaque module, en plus de celles de `AGENTS.md` § 3 :
   - banc identique avec le module sans ses clés dans `caster.yaml`, puis avec ses
     clés ;
   - au banc de charge (scénario 09 et suivants), avec le module allumé : débit NTRIP et latence
     p99 à **2 % près** au plus de ceux du caster avec les modules éteints, et dans le bruit mesuré du banc ;
   - fuzz de **toute** entrée nouvelle (messages reçus, fichiers de modules, réponses du serveur
     extérieur, et ce que rend un module WASM) ;
   - `make analyse` sans relevé nouveau non examiné.

## 2. NATS : le caster publie ses événements

**But.** Le back-office et d'autres serveurs reçoivent en direct ce qui se passe dans le caster,
au lieu de le demander régulièrement à l'API.

- **Hors du processus du caster.** La bibliothèque `nats.c` (Apache-2.0) lance ses propres fils
  d'exécution et demande une libevent partagée entre fils, ce qui va contre « une boucle libevent
  par fil » (`docs/conception.md`). Elle n'entre donc **pas** dans le binaire du caster :
  - le caster écrit ses événements, un message JSON chacun, sur une **prise Unix locale** en
    messages (`SOCK_SEQPACKET`, connectée), non bloquante : jamais d'attente ni de message
    à moitié écrit ; si la prise est absente ou pleine, l'événement est jeté et compté
    (métrique) : le service NTRIP ne ralentit jamais ;
  - la prise est dans un dossier qui appartient à l'utilisateur du caster (droits 0700), et le
    caster vérifie le programme d'en face (`SO_PEERCRED`) : un autre programme de la machine ne
    peut pas se mettre à la place de `caster-nats` pour recevoir les événements ;
  - c'est le caster qui retire ou remplace les données personnelles (§ 1, règle 7) **avant**
    d'écrire sur la prise ;
  - un **petit programme séparé**, `caster-nats`, lit cette prise et publie vers NATS (avec
    `nats.c`, connexion qui réessaie sans bloquer, file bornée). S'il tombe, le caster continue
    sans lui ;
  - côté caster, ce module n'ajoute donc aucune bibliothèque : seulement l'écriture sur la prise,
    bornée ; `make` construit aussi `caster-nats`, second exécutable livré et lancé avec le
    caster (même dépôt, même installation, même CI).
- **Publication seulement** dans un premier temps. Sujets proposés :
  `caster.<nom>.source.up` / `.down`, `.rover.connect` / `.disconnect`, `.acces.refus` (ajouté par
  le contrat), `.acces.ban` / `.unban`,
  `.config.revision` (avant l'API du § 3 : seulement le compteur de rechargements), `.alerte`,
  et `.rovers.totaux` (nombre de rovers par case de 0,01° et par heure, calculé par le caster ;
  une case de moins de 5 rovers est regroupée dans une case plus grande, d'au moins 5 rovers elle
  aussi, ou laissée de côté, selon la règle 7 du § 1, pour qu'un total seul ne désigne pas une
  personne ; format : contrat des événements § 4.7). Contenu JSON compact, selon la règle 7 du § 1 : pas de mot de passe ;
  `.rover.connect` et `.disconnect` ne portent **aucune** position.
  Les noms de compte et les adresses IP ne sont publiés que si le propriétaire le décide (§ 7.2) ;
  sinon, une empreinte **HMAC-SHA-256 avec une clé secrète** gardée par le caster dans un fichier
  hors de Git (créé par le caster s'il manque, écrit d'un coup, à lui, droits 0600), jamais
  publiée, effacée de la mémoire par `OPENSSL_cleanse` (une empreinte simple se retrouverait en
  essayant toutes les adresses IP). Le caster change la clé tout seul tous les 6 mois (§ 7.1) et
  efface l'ancienne de sa mémoire ; sur le disque, le nouveau fichier remplace l'ancien
  (`rename`), mais le système de fichiers, un SSD ou une sauvegarde peuvent en garder les octets
  un temps : limite écrite au § 5.4 du contrat
  ([`../contrats/evenements.md`](../contrats/evenements.md)), l'exploitant met ce fichier hors
  des sauvegardes. Une telle donnée est pseudonymisée, pas anonyme :
  elle reste une donnée personnelle au sens du RGPD, avec la durée de conservation du § 7.1.
- **Format** : contrat écrit [`../contrats/evenements.md`](../contrats/evenements.md) (champs,
  raisons, empreintes, preuve, clés de `caster.yaml`).
- **caster-nats** : [`caster-nats.md`](caster-nats.md) (configuration, file bornée, TLS,
  bibliothèque nats.c 3.15.0 construite ici sans libsodium ni streaming).
- **Recevoir des ordres par NATS** (bloquer une base, recharger) : **pas dans ce module**. Les
  ordres passent par l'API d'administration (§ 3), authentifiée. À rediscuter plus tard, avec
  signature des messages.
- **Sécurité** : TLS vers le serveur NATS, identifiants dans un fichier hors de Git lu par
  `caster-nats` seulement, sujets préfixés par le nom du caster. L'effacement des secrets par
  `OPENSSL_cleanse` (`AGENTS.md` § 2) ne peut pas être garanti à l'intérieur de `nats.c` ; c'est
  une raison de plus pour le garder hors du caster. Options de `nats.c` admises : TLS seulement
  (pas de libsodium ni de l'ancienne API « streaming »), sauf accord du propriétaire.

## 3. API d'administration en Protobuf sur HTTP/1.1

Mise en œuvre (étape 7, en partie) : [`../contrats/admin-protobuf.md`](../contrats/admin-protobuf.md).

**But.** Un contrat d'API strict et compact pour le back-office, à côté de l'API JSON actuelle,
qui reste (compatibilité avec l'ancien caster).

- **Pourquoi pas gRPC** : sa bibliothèque officielle est en C++ et très lourde. On garde ce qui
  est utile (contrat `.proto`, messages compacts, types vérifiés) avec `protobuf-c`
  (BSD-2-Clause), servi en HTTP/1.1 par le serveur du caster (`Content-Type:
  application/x-protobuf`). Ce n'est **pas** du gRPC : les outils gRPC ne peuvent pas lui parler.
- **Construction** : le générateur `protoc-c` demande la bibliothèque C++ de protobuf. Les
  fichiers générés (`.pb-c.c`, `.pb-c.h`) sont donc **versionnés** dans le dépôt, avec la
  commande et la version qui les ont produits ; construire le caster ne demande aucun outil C++.
  `protobuf-c` est pris à une version qui corrige les défauts connus de son lecteur (par exemple
  CVE-2022-48468), et son lecteur est fuzzé (§ 1, règle 8).
  Les fichiers générés ne sont pas « écrits pour ce dépôt » : ils sont rangés à part, cités dans
  `THIRD_PARTY.md`, et leurs en-têtes, comme ceux des bibliothèques, sont inclus en `-isystem`
  pour que `make normes` ne s'applique qu'à notre code ; les fichiers `.pb-c.c` générés ont
  leurs propres options de compilation, hors de `make normes`, mais gardent les options de
  durcissement.
- **Authentification** : l'API est neuve et n'a pas de clients anciens. Elle n'accepte donc
  **que** l'authentification par en-tête, **jamais** le mot de passe dans l'adresse (forme de
  compatibilité de l'API JSON, `docs/contrats/admin-api.md`), et seulement sur le port
  d'administration à part, en TLS (ou, sans TLS, sur 127.0.0.1 et ::1 seulement). Les
  opérations fortes (arrêt d'urgence, quarantaine, retour arrière) demandent un droit à part ;
  aujourd'hui il n'y a qu'un compte `admin_user` dans `source.auth`, donc ce droit demande un
  format nouveau, à décider (§ 7.2).
- **Contenu** : les mêmes opérations que l'API JSON (sans `/sync` ni l'ancienne `/adm/net`, qui
  restent en JSON seulement), plus trois idées retenues pour le pilotage
  par le back-office :
  - **révision de configuration** : chaque changement incrémente un numéro et est noté dans un
    journal, et **un appel ramène une révision précédente**. Garde-fous :
    - le journal est **borné** (nombre de révisions et durée fixés par le propriétaire, § 7) ;
    - il ne garde **ni mot de passe, ni empreinte de mot de passe, ni jeton** : les fichiers
      `*.auth` n'y sont pas copiés (seulement un compteur de changements et la liste des noms de
      compte ajoutés ou retirés ; pas d'empreinte simple du fichier, qui permettrait de retrouver
      un mot de passe court) ; les secrets de `caster.yaml` (jetons `authorization`,
      `syncer_auth`, identifiants des relais amont) n'y sont pas non plus : un retour arrière
      **garde les valeurs actuelles** des secrets ;
    - un retour arrière **ne ramène jamais** un compte ou un mot de passe retiré depuis : les
      fichiers de comptes ne sont pas concernés par le retour arrière ;
    - un retour arrière **n'assouplit jamais l'accès** sans une confirmation à part. La règle :
      tout changement qui pourrait laisser entrer un client que la configuration actuelle
      refuse demande cette confirmation. Par exemple : retirer une ligne de
      `blocklist` ajoutée depuis ; retirer `rover_auth_file` (ce qui couperait le contrôle des
      rovers, `docs/extensions/acces.md`) ; assouplir le bannissement ; relever ou retirer
      `max_clients` ou les plafonds par adresse ; retirer ou changer la règle d'accès WASM ou son
      empreinte (§ 4) ; changer le port d'administration ou retirer son TLS ;
    - la confirmation se fait en deux appels, avec le droit fort : le premier rend la liste de
      ce qui serait assoupli et un jeton qui nomme la révision actuelle, la révision visée et
      cette liste ; le second rend ce jeton. Le jeton est signé par le caster avec une clé
      propre aux jetons (pas celle des empreintes du § 2), lié au compte d'administration qui l'a
      demandé, valable une seule fois et quelques minutes. Le caster refuse si la révision
      actuelle a changé entre les deux ;
    - qui écrit les fichiers de configuration (le caster lui-même, ou le hub comme aujourd'hui)
      est une décision du propriétaire (§ 7) : `docs/conception.md` § 1 veut garder les mêmes
      fichiers que l'ancien caster ;
  - **quarantaine et blocage d'une base**, levés en un appel ;
  - **arrêt d'urgence d'un flux** de corrections suspect : le caster cesse de le servir aux
    rovers, sans couper la base. Les rovers branchés dessus sont coupés (ou, en NEAR, envoyés
    vers la base suivante) ; NEAR ne le propose plus. L'arrêt d'urgence et la quarantaine
    tiennent après un rechargement et un redémarrage, jusqu'à leur levée par un appel : ils sont
    écrits dans un petit fichier d'état propre au caster, borné, à part des fichiers compatibles
    avec l'ancien caster. Ce fichier est écrit d'un coup (fichier
    temporaire, `fsync`, `rename`), appartient à l'utilisateur du caster, droits 0600. Fichier
    **absent** (premier démarrage) : état vide, pas une erreur. Fichier **illisible** : le caster
    ne sait plus quels flux étaient arrêtés ; ce qu'il fait alors est une **décision du
    propriétaire** (§ 7) : refuser de démarrer (exception nommée à la règle 4 du § 1), ou démarrer
    en retenant tous les flux jusqu'à un appel de l'exploitant. Dans les deux cas, il le dit dans
    son journal et ses métriques.
- Le fichier `.proto` est versionné dans le dépôt ; tout changement incompatible change de
  version d'API.

## 4. WebAssembly : petits modules dans un bac à sable

**But.** Ajouter des règles ou des filtres sans recompiler le caster.

- **Bibliothèque** : `WAMR` (Apache-2.0 avec exception LLVM) ou `wasm3` (MIT). Le choix se fera au
  banc sur des critères écrits : mémoire, temps par appel, qualité du bac à sable, maintenance du
  projet, et surtout **plafond d'instructions par appel sans instrumenter nous-mêmes le code**.
  D'après ce que nous savons (à vérifier au moment du choix) : WAMR a ce plafond (option de
  construction, en mode interprète) et des plafonds de mémoire ; wasm3 n'a pas ce plafond et
  n'est plus guère maintenu. WAMR part donc en tête. **Banc fait le 04/12/2026**
  ([`wasm-moteur.md`](wasm-moteur.md)) : WAMR 2.4.6 arrête une boucle sans fin, wasm3 0.9.0
  non (il ne vérifie qu'aux appels de fonction). **Décision du propriétaire du 04/12/2026 :
  WAMR 2.4.6 retenu** (interprète rapide, compteur d'instructions, options de
  `wasm-moteur.md` § 5).
- **Mode interprète seulement** : la compilation à la volée (JIT) ou à l'avance (AOT) demande de
  la mémoire exécutable, contraire au binaire durci (`AGENTS.md` § 2).
- **Points d'accroche** proposés, et seulement ceux-là :
  - **filtre RTCM par point de montage** : reçoit une trame, rend la trame, une trame changée,
    ou rien. Une trame changée vient d'un code non sûr : le caster la **revérifie** avant de
    l'envoyer aux rovers (une seule trame, longueur dans les bornes RTCM, CRC-24Q juste) ; une
    trame refusée est remplacée par la trame d'origine, et comptée. Le filtre ne change **que ce
    qui part vers les rovers** : le cœur lit la position de la base (1005, 1006) et tout ce qu'il
    analyse dans la trame **d'origine**, jamais dans la trame filtrée ;
  - **règle d'accès** : reçoit compte (vide sans `rover_auth_file`), adresse et point de montage,
    et peut seulement **ajouter un refus** à la décision du cœur. Elle ne peut jamais laisser
    entrer un client que le cœur a refusé (« et » logique). Un refus par la règle répond 403 et ne
    compte pas comme un mot de passe faux pour le bannissement.
- **Bornes** : mémoire du module plafonnée, nombre d'instructions plafonné par appel, aucun accès
  au disque ni au réseau depuis le module.
- **Provenance** : modules lus **seulement** depuis un fichier local, avec leur empreinte SHA-256
  écrite dans `caster.yaml` ; jamais téléchargés par le caster.
- **Module en erreur** : il est mis à l'écart. Pour un filtre RTCM, la trame passe sans changement ;
  pour une règle d'accès en erreur (plantage, plafond atteint, module absent), le caster
  **garde la décision de son cœur**, sans le module (décision du propriétaire du 04/12/2026) :
  une panne de module n'arrête jamais le service. **Conséquence** : une règle en erreur laisse
  passer ; un client qui pousse le module jusqu'à son plafond (entrée choisie pour le faire
  boucler longtemps, par exemple) fait sauter le refus que la règle aurait ajouté, et n'obtient
  que ce que le cœur seul accorde. Parade prévue : chaque erreur donne un événement et une
  métrique, et une **alerte** part si les erreurs se répètent. Seuil fixé à l'intégration
  (05/12/2026) : `wasm_alert_errors` erreurs (10 par défaut), règle et filtres ensemble, en
  `wasm_alert_window` secondes (60 par défaut), réglables dans `caster.yaml`. Une erreur écarte
  l'avis du module **pour cet appel** (l'instance est refaite après un piège ou un plafond).
  **Décision Q8 du propriétaire (05/12/2026)** : après `wasm_disable_after_errors` erreurs de
  suite (20 par défaut, 0 : jamais ; un appel réussi remet le compte à zéro), le module est
  **mis de côté jusqu'au prochain rechargement** : plus appelé, le cœur décide seul ; événement
  `mis_de_cote`, alerte `wasm_mis_de_cote`.
- **Intégré** (étape 8, 05/12/2026) : contrat des modules et clés dans
  [`../contrats/caster-yaml.md`](../contrats/caster-yaml.md) § Modules WebAssembly ; construction
  et choix dans [`wasm-moteur.md`](wasm-moteur.md) § 8. Éteint par défaut.

## 5. ClickHouse : écrit par le caster

**But.** Garder et analyser l'historique (sessions, débits, événements, plus tard l'atmosphère
tirée des bases).

- Le caster écrit lui-même ses événements dans ClickHouse, par son interface HTTP (client HTTP
  de libevent, déjà employé), depuis une
  file **bornée**, sur un fil à part : une écriture lente ou en échec ne retarde jamais un flux ;
  au-delà de la borne, les événements les plus anciens sont abandonnés et comptés (métriques,
  journal).
- Le back-office du hub lit ClickHouse pour ses tableaux de bord ; il n'y écrit pas les
  événements du caster.
- **RGPD** : ne garder que ce qui sert au suivi du réseau (débits, disponibilité, événements),
  avec les règles du § 1 (règle 7), le but et les durées du § 7.1 (6 mois pour les événements),
  effacés automatiquement (durée de vie des tables, posée par le caster à leur création).
- Preuves : banc identique avec ClickHouse arrêté, lent ou injoignable ; fuzz des réponses du
  serveur.
- **Mise en œuvre** (étape 7) : contrat [`clickhouse.md`](clickhouse.md) (clés `clickhouse_*`,
  table et durée de vie, plafond de taille, lots, nouvels essais bornés et dédupliqués,
  métriques). Durée : décision du propriétaire du 04/12/2026 (« 6 mois pour tous, avec expulsion
  auto si le poids est trop important, à paramétrer dans le back-office ») : `clickhouse_ttl_days`
  (182 jours par défaut) et `clickhouse_max_mb` (1 024 Mio), changées au rechargement. Écart à confirmer par le
  propriétaire : l'écriture se fait dans la boucle du service par le client HTTP non bloquant de
  libevent, et non sur un fil à part (même garantie : rien n'attend ClickHouse ;
  `clickhouse.md` § 8).

## 6. Ordre

Dans le cœur, aux étapes de `docs/conception.md` § 5 (décision du propriétaire du 30/11/2026),
dans l'ordre retenu le 29/11/2026 :

1. événements et NATS : étape 5 (§ 2) ;
2. ClickHouse et API Protobuf : étape 7, avec l'administration et les journaux (§ 3, § 5) ;
3. WebAssembly : étape 8 (§ 4), après le choix du moteur au banc : c'est le seul qui fait tourner
   du code venu d'ailleurs dans le processus du caster.

## 7. Décisions

### 7.1 Prises : durées de conservation (propriétaire, 29/11/2026)

Données personnelles (RGPD) : but écrit (faire marcher le réseau et le protéger des abus),
minimum de données, durée limitée. Durées retenues :

| Donnée | Durée | Pourquoi |
|---|---|---|
| Journaux bruts du caster (adresse IP en clair, compte) | 3 mois | enquêter sur un abus ou une panne récente |
| Événements dans ClickHouse, compte et adresse IP remplacés par l'empreinte HMAC (§ 2) | 6 mois | repérer les abus qui durent (revente de flux, minage), comparer les mois |
| Clé HMAC des empreintes | changée tous les 6 mois, l'ancienne effacée | une fois l'ancienne clé effacée, les anciennes empreintes ne se relient plus à une personne |
| Positions des rovers | jamais une par une : seulement des totaux par case de 0,01° et par heure, cases d'au moins 5 rovers, un seul niveau de regroupement, jamais une case publiée qui en contient une autre la même heure (§ 1, règle 7) | inutile de savoir où est chaque rover |
| Statistiques sans personne (débit, disponibilité de chaque base) | sans limite | ce ne sont plus des données personnelles |
| Liste de blocage | tant que le blocage dure | elle ne sert qu'à bloquer |

Ces durées suivent l'esprit de la recommandation de la CNIL sur la journalisation (2021), qui
parle d'une durée de l'ordre de 6 mois à 1 an pour les journaux de sécurité. Les utilisateurs en
sont informés (conditions ou site du réseau), et une demande d'accès ou d'effacement reçoit une
réponse : pour les données à empreinte, on calcule l'empreinte de l'adresse ou du compte de la
personne avec la clé en cours ; les données d'avant le dernier changement de clé ne peuvent plus
être retrouvées, donc plus reliées à elle. Si le réseau est porté par une association, c'est
elle qui inscrit ces durées dans son registre des traitements.

Qui applique ces durées, sans action à la main :

- ClickHouse efface les événements de plus de 6 mois (durée de vie des tables posée par le
  caster, § 5) ;
- **les journaux du caster lui-même ne sont pas un module** : leur effacement après 3 mois est
  une règle du cœur, à écrire à l'étape 7 de `docs/conception.md` (administration et journaux),
  pour les seuls fichiers que le caster écrit. Les journaux envoyés ailleurs (GELF, syslog,
  journald) suivent le réglage de l'exploitant ; 3 mois y sont recommandés.

### 7.2 Attendues du propriétaire (avant le développement)

- Révision de configuration : nombre de révisions et durée gardées ; qui écrit les fichiers de
  configuration, le caster ou le hub (§ 3).
- Opérations fortes de l'API Protobuf : droit à part (avec un format nouveau de comptes
  d'administration), ou le seul `admin_user` actuel (§ 3).
- Événements NATS et historique ClickHouse : publier ou non les noms de compte et les adresses IP
  en clair (la note prévoit une empreinte HMAC par défaut) (§ 2, § 5).
- Fichier d'état de l'arrêt d'urgence et de la quarantaine illisible au démarrage : refuser de
  démarrer, ou démarrer en retenant tous les flux jusqu'à un appel de l'exploitant (§ 3).
- Plus tard : accepter ou non des ordres reçus par NATS (§ 2).
