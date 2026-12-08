# Service VBS+ en continu : note de conception (mission 47)

Écrit le 10/12/2026, mission 47, sur `main` du dépôt `caster` (commit `5a17d03`) et `main` du dépôt
principal `rtkc` (commit `385cac73`). **Document seul : aucune ligne de code.**

Complété le 10/12/2026 (mission 47, suite) : les six décisions du propriétaire du 10/12/2026 et
l'avertissement du hub sont au § 5 ; le § 4 en tient compte (avertissement dans la PR 6).

Question posée : où écrire, et comment essayer, un service VBS+ en C qui réponde au protocole de la
section `vbs` du caster C23, pour qu'il remplace un jour le service VBS actuel.

Règle suivie : rien n'est affirmé ici sans avoir été lu. Ce qui n'a pas été lu est marqué
**« non lu »** ou **« à vérifier »**. La liste exacte des lectures est au § 6.

## En bref

- **Le moteur VBS+ existe, mais seulement au banc.** Il est écrit en C dans le dépôt principal, dans
  `c_port/vbs-plus/`. Il est prouvé époque par époque, en simulation. **Le service en continu n'existe
  pas** : il n'écoute aucun caster et ne reçoit aucun rover (`telemetrie.md` § 4, `resultats.md`
  § 8.8 et § 10.6).
- **Le protocole du caster C23 est simple** : une requête HTTP `GET /<lat>/<lon>/<alt>?c=<id>.<essai>`
  par rover, une ligne de statut, puis un flux d'octets relayé tel quel au rover. Les GGA suivantes
  du rover remontent par la même connexion. Toute fin de connexion (refus, coupure, délai de 60 s)
  renvoie le rover à la base la plus proche pour 5 minutes (`ntrip.md` § 6 et § 6.1).
- **Proposition** : le service vit dans le dépôt principal, dans un nouveau dossier
  `c_port/vbs-service/`, à côté de `c_port/vbs-plus/` mais séparé de lui. Il se sert du moteur sans le
  modifier. Il tourne dans un conteneur `vbs-plus` lancé par Compose sous un profil à part,
  **éteint par défaut**. Un nouveau point de montage (`VBSP`) le fait d'abord tourner **à côté** du
  VBS actuel, sans le remplacer.
- **Preuve de bout en bout proposée** : sur 127.0.0.1 seulement, des bases simulées envoient leurs
  flux au caster C23 ; un rover simulé demande `/VBSP` ; on vérifie qu'il reçoit des trames
  cohérentes, que son taux de fix et ses fausses fixations suivent ceux du banc, que le hub voit
  `served_by: vbs`, et que chaque panne du service renvoie bien le rover à la base la plus proche.
- **Décisions du propriétaire du 10/12/2026** (§ 5) : dossier `c_port/vbs-service/`, `poll()` seul,
  `VBSP` d'abord, `vbs_max_km` à 50 km au plus et `idle_max_delay` au-dessus de 3 s (avec un
  avertissement dans le hub), **aucun code avant les résultats de l'épreuve VBS+**.
- **Découpage** : 7 PR petites après celle-ci (§ 4). Chacune a ses preuves. La bascule du VBS actuel
  vers le VBS+ sur le serveur n'en fait pas partie : c'est une décision du propriétaire.

## 1. Où est le code du moteur VBS+ aujourd'hui

Dépôt principal `rtkc`, dossier `c_port/vbs-plus/`. Les noms ci-dessous viennent **des
documents** `docs/vbs-plus/`. Le code lui-même n'a pas été ouvert pour cette note.

| Fichier | Rôle (d'après les documents) | Source |
|---|---|---|
| `src/vp_veille.c` | veille d'intégrité des bases (liaisons, règle robuste, différence temporelle, quarantaine par signal) | `resultats.md` § 2 |
| `src/vp_champ.c` | garde de courbure | `resultats.md` § 2 |
| `src/vp_fabrique.c` | fabrication de la station virtuelle avec ancre choisie, plan des bases (`vp_fabriquer_plan`), proximité (`vp_fabriquer_proche`), modèle d'atmosphère | `resultats.md` § 4, § 6, § 7 |
| `src/vp_niveau.c` | niveau commun des ambiguïtés, session du rover (continuité de phase quand l'ancre change) | `resultats.md` § 4, § 6 |
| `src/vp_tropo.c` | terme d'altitude de la troposphère (livré éteint, `--altitude`) | `resultats.md` § 7.5 |
| `src/vp_krigeage.c` | krigeage (mesuré, non retenu) | `resultats.md` § 7.4 |
| `vp_hauteur` | veille de hauteur par le mode commun (mesurée, non retenue) | `resultats.md` § 9.2 |
| `src/vp_sortie.c` | trames envoyées au rover : 1005, 1006, 1033, 1008, MSM7 ; cadence ; numéro de station changé à chaque nouveau départ | `telemetrie.md` § 1, `resultats.md` § 8 |
| `src/vp_flux.c` | lecteur qui relit ces trames comme un récepteur et compte les défauts | `telemetrie.md` § 1 |
| `src/vp_telemetrie.c` | journal des métriques (JSON, une ligne par événement) et fichier d'état du contrat 22 avec les champs `vbs_plus` | `telemetrie.md` § 2 et § 3 |
| `banc/vp_reseau.c`, commande `vp_banc` | banc de mesure (réseaux simulés et réels, 189 passages) | `resultats.md` § 1.7, § 3 |
| `tests/t_krigeage.c`, essais `t_sortie` (9), `t_telemetrie` (6) | essais du module | `resultats.md` § 7.4, § 8.2, § 8.6 |

Le moteur s'appuie sur des modules C déjà portés, hors de `vbs-plus/` : `ge_netrtk`, `ge_bases`,
`gv_synthese`, `gv_champ`, `gv_tuiles`, `gv_temoin`, `ge_simnet`, `ge_baseline`, `ge_msm7_encode`,
`gv_trames_station` (`inventaire.md` § 3). D'après l'inventaire, `c_port/vbs-plus/` a son propre
Makefile, qui lie `build/libgnss_vrs.a`, `build/libgnss_engine.a` et `build/libgnss_codec.a`
construites par `c_port/Makefile` (`inventaire.md` § 3, écrit **avant** le code : **à vérifier**
dans le Makefile réel).

**Ce que le moteur ne fait pas encore** (`telemetrie.md` § 4, `resultats.md` § 8.8 et § 10.6) :
écouter le caster, recevoir les rovers, suivre l'horloge du PC, envoyer sur le réseau. Le délai
d'envoi d'une trame n'est pas mesuré. Le « fix » annoncé vient au banc du rover d'évaluation ; en
service il viendra de la GGA du rover.

**Réglages livrés** (`resultats.md` § 10.5) que le service doit garder tels quels : veille active
(bruit 6 mm, seuil en plan 2,5 cm ; le réglage 12 mm / 2,0 cm a été refusé le 04/12/2026, § 11),
garde de courbure 8 cm, station témoin à 5 km au plus, continuité de phase, plan des bases
restantes jusqu'à 50 km, bord sous contrôle, proximité à moins de 5 km, base seule en phase
jusqu'à 50 km puis **code seul**, terme d'altitude éteint, réparation des sauts de cycle des bases.

**Limite connue** à garder en tête (`resultats.md` § 11) : une base à horloge non asservie (IGNP,
Septentrio PolarX5 ; même horloge libre sur les u-blox F9P) est mal mélangée aux autres. Non
corrigé.

## 2. Ce que demande le protocole de la section `vbs` du caster C23

Toutes les références sont dans `docs/contrats/` du dépôt `caster`. Le côté du caster est déjà écrit
(`src/near/vbs.c`, `src/ntrip/vbs.c`, cités par `ntrip.md` § 6, non relus ici). Ce qui suit est donc
ce que **le service VBS+ doit faire** pour que le caster le serve correctement.

### 2.1 Qui décide quoi

| Décision | Prise par | Référence |
|---|---|---|
| Le rover est-il envoyé au VBS ? (base candidate la plus proche entre `vbs_min_km` et `vbs_max_km`, bornes comprises) | le caster | `caster-yaml.md` § `vbs`, `ntrip.md` § 6 point 2 |
| Quand quitter le VBS (hors de la fenêtre élargie de `hysteresis_m`, 500 m par défaut) | le caster | `ntrip.md` § 6.1 « Fenêtre » |
| Quand recalculer (première GGA valide, puis 10 s **et** 10 m) | le caster | `ntrip.md` § 2.3 et § 6 point 2 |
| Que servir dans la fenêtre (station virtuelle, plan, proximité, base seule, code seul) | **le service VBS+** | `resultats.md` § 10.5 |
| Refuser de servir | **le service VBS+** (statut autre que 200, ou fermeture) | `ntrip.md` § 6 point 7, § 6.1 « Repli » |

### 2.2 Messages

**Requête reçue par le service** (une par rover et par essai ; `ntrip.md` § 6 point 2) :

```
GET /46.000000/4.840000/147.0?c=3.1 HTTP/1.1\r\n
Host: 127.0.0.1:24103\r\n
User-Agent: NTRIP RTK Community Client 0.8.1\r\n
Content-Length: 0\r\n
Connection: close\r\n
Ntrip-Version: Ntrip/2.0\r\n
\r\n
```

- Chemin : latitude et longitude en degrés décimaux à **6 décimales** (position en simple précision :
  `46.099998` pour 46,1°), puis **altitude ellipsoïdale** à une décimale (altitude GGA + ondulation),
  puis `?c=<numéro de connexion du rover>.<essai>` (1, puis 2, 3…). `0.0` sans altitude lisible
  (non observé). **Pas d'`Authorization`.**
- Le service ne doit pas dépendre de l'ordre ni de la casse des en-têtes, ni du `User-Agent` (son
  texte peut changer : décision du propriétaire en attente, `ntrip.md` § 6.1).

**Réponse du service** :

- `200` : tout ce qui suit les en-têtes est relayé au rover **octet pour octet**, trames RTCM ou non,
  avec le découpage des sources (`ntrip.md` § 6 point 4, § 2.2). Une trame commencée n'est relayée
  qu'entière. `Transfer-Encoding: chunked` est admis et décodé, mais un flux brut suffit.
- Tout autre statut (le banc emploie `404`) : la connexion est fermée aussitôt, seule la ligne de
  statut est lue (`ntrip.md` § 6 point 7).
- **Bornes des en-têtes de réponse** : ligne de 1 024 octets, 100 lignes, 16 Kio au plus ; au-delà :
  « réponse illisible », donc repli (`ntrip.md` § 6.1 « Bornes »).
- Les en-têtes `X-VBS-Rule`, `X-VBS-Station`, `X-VBS-Quality` cités par l'inventaire VBS+ (§ 2.15,
  contrat de l'ancien service) **n'apparaissent pas** dans le contrat du caster C23 : il ne les lit
  pas. Le service peut les envoyer (dans les bornes ci-dessus) ; rien ne doit en dépendre.

**Flux montant** : les GGA **suivantes** du rover arrivent sur la même connexion, une ligne NMEA
par `\r\n` (la première est dans le chemin). Le caster ne relaie que les GGA valides, et seulement
tant que moins de 4 096 octets attendent l'envoi (`ntrip.md` § 6 point 4). Le service doit donc les
lire sans cesse (sinon elles sont perdues, sans erreur) et les lire **avec une borne**.

### 2.3 Délais

| Délai | Valeur | Effet | Référence |
|---|---|---|---|
| Connexion et écriture de la requête | `ntripcli_default_write_timeout`, 60 s (provisoire, 0 vaut 60) | repli du rover | `caster-yaml.md`, `ntrip.md` § 6.1 |
| Lecture : silence du service | `ntripcli_default_read_timeout`, 60 s (provisoire, 0 vaut 60) | repli du rover | idem |
| Silence vu du rover | `idle_max_delay`, 60 s par défaut (3 s au banc 03 et 05, 7 s en p6c) | **rover coupé** par le caster, pas replié | `caster-yaml.md`, `ntrip.md` § 2.2, `defauts.md` |
| Rover trop lent | plus de `backlog_evbuffer` octets en attente (16 384 par défaut) | rover coupé | `ntrip.md` § 2.2 |
| Rover parti | le caster ferme la connexion VBS au plus 30 s après ; ce que le service envoie encore est jeté | — | `ntrip.md` § 6 point 5 |
| Repli | 5 min sans nouvel essai VBS, puis essai seulement au recalcul suivant | rover sur la base la plus proche | `ntrip.md` § 6.1 « Repli » |

Conséquence pour le VBS+ : ses trous de flux (au plus 2 s au banc, attente de 3 s avant de replier
sur une base seule, `resultats.md` § 8.5) passent avec les 60 s par défaut, **mais pas** avec un
`idle_max_delay` de 3 s : le rover serait coupé. La configuration de production doit donc garder
`idle_max_delay` nettement au-dessus de 3 s (le service ne peut pas le vérifier lui-même).
**Décidé le 10/12/2026** (§ 5, décision 5), avec un avertissement dans le hub (PR 6).

### 2.4 Repli

`ntrip.md` § 6.1 : toute fin de la connexion VBS pendant que le rover y est (statut autre que 200,
réponse illisible, en-têtes trop longs, connexion refusée, coupure, l'un des deux délais de 60 s)
ramène le rover à la base la plus proche, sans nouvel essai VBS pendant **5 min** ; la base lui est
servie avec sa dernière 1005 d'abord. Événement `rover.bascule` raison `vbs_repli`
(`evenements.md` § 4.3) ; `/adm/api/v1/virtual` : `served_by: base`, `last_reason: vbs_repli`
(`admin-api.md`). Un service qui ne répond plus du tout coûte donc **une minute** de silence au rover
avant le repli ; un service qui refuse ou ferme coûte un repli immédiat.

Règle proposée pour le service, tirée de ces délais :

- **Refus d'entrée** (position hors de ce que le VBS+ sait servir, service pas prêt, plus de place) :
  répondre un statut autre que 200 (`404`) tout de suite.
- **Plus rien de sûr à servir pendant la session** : garder l'attente de 3 s du VBS+ (rien n'est
  inventé) ; au-delà d'un délai fixé par le service (à mesurer, mais bien en dessous de 60 s et de
  `idle_max_delay`), **fermer** la connexion pour que le caster replie le rover, plutôt que de le
  laisser sans rien.
- **Code seul / rien** (au-delà de 50 km de toute base utilisable, `resultats.md` § 10.4) : le
  caster décide déjà au-delà de `vbs_max_km`. Pour que le « droit de ne pas servir » du VBS+ ne soit
  pas contredit par le repli du caster sur une base lointaine, `vbs_max_km` doit rester à 50 km au
  plus (**décidé le 10/12/2026**, § 5, décision 4, avec un avertissement dans le hub). Le caster sert la base la plus proche au-delà, quelle qu'en soit la distance : c'est un
  comportement du caster, hors de ce service : question ouverte (§ 5.2).

### 2.5 Sécurité, bornes, données personnelles

- Liaison **en HTTP clair, sans authentification** : le chemin porte la position du rover à
  6 décimales, les GGA passent en clair (`ntrip.md` § 6.1). Le service n'écoute donc **que** sur le
  réseau interne de Docker (ou 127.0.0.1 en essai), **jamais publié**. TLS : étape 9 du caster,
  décision du propriétaire.
- L'hôte VBS est exempté du quota par adresse (`auth.md`) : un service compromis ou bavard n'est pas
  freiné par le caster. Le service doit borner lui-même : nombre de sessions, mémoire par session,
  longueur d'une ligne GGA, taille de la requête.
- Le caster ouvre **1 024** connexions sortantes au plus (`ntrip.md` § 6.1) : le service doit en
  tenir autant, ou refuser proprement au-delà.
- **Position du rover** : jamais dans le fichier d'état ni dans `/adm/api/v1/virtual`
  (`admin-api.md`, `telemetrie.md` § 3 « Données personnelles »). La session est un jeton tiré au
  hasard (`r-` et 8 chiffres hexadécimaux), pas le `c=` du caster. Le journal du service n'écrit pas
  la position (le caster l'écrit déjà dans son journal général, décision du propriétaire du
  03/12/2026, `journaux.md`).
- Une connexion fermée par le caster (rover parti) ne doit pas tuer le service (`SIGPIPE` ignoré,
  écriture non bloquante).

### 2.6 Ce que le hub voit

Sans rien de plus : `/adm/api/v1/virtual` (`served_by: vbs`, `switches`, `last_reason`), `/net`
(champ `vbs` `{active, attached_s, retry_after_s}`, `virtual_mountpoint` = chemin du flux), métriques
`caster_vbs_upstream_connections`, `caster_virtual_rovers{served_by}`,
`caster_received_bytes_total{type="vbs"}`, `caster_sent_bytes_total{type="vbs"}` (`admin-api.md`,
`metrics.md`). Le fichier d'état du contrat 22 avec les champs `vbs_plus` (`telemetrie.md` § 3) est
**en plus**, et le hub ne l'a jamais lu (`resultats.md` § 8.8).

## 3. La proposition

### 3.1 Dans quel dépôt

**Dans le dépôt principal `rtkc`, nouveau dossier `c_port/vbs-service/`** (décision du
propriétaire du 10/12/2026, § 5, décision 1).

| Choix | Pour | Contre |
|---|---|---|
| **Dépôt principal, `c_port/vbs-service/`** (retenu) | le moteur, ses bibliothèques, son banc et le Compose du hub y sont déjà ; une seule construction ; le service ne fait qu'ajouter la couche réseau | il dépend de règles du port C (`c_port/REGLES.md`) que je n'ai pas lues pour cette note |
| Dépôt `caster` | même rigueur de preuves (§ 3 de `AGENTS.md`), même image Docker | il faudrait y copier le moteur GNSS entier : sans rapport avec un caster, et le caster ne doit pas grossir de ce code |
| Nouveau dépôt | séparation nette | demande l'accord du propriétaire ; le moteur resterait dans un autre dépôt, à figer par commit |

Pourquoi un dossier **à côté** de `c_port/vbs-plus/` et pas dedans : l'épreuve VBS+ en cours se
fait sur ce dossier et ses binaires. Le service s'y lie **sans le modifier** : aucun fichier de
`c_port/vbs-plus/` n'est changé, aucun binaire figé n'est refait. Si le service a besoin d'une
fonction que le moteur n'expose pas, c'est une PR à part sur `c_port/vbs-plus/`, **après** la fin
de l'épreuve et avec l'accord du propriétaire.

### 3.2 Comment il se construit

- `c_port/vbs-service/Makefile` propre, qui construit d'abord ce dont il a besoin par les Makefile
  existants (`c_port/Makefile`, `c_port/vbs-plus/Makefile`), sans les changer, puis lie le service.
  Mêmes options que l'inventaire (`-std=c23 -Wall -Wextra -Wpedantic -Werror -ffp-contract=off`),
  gcc-14 et clang-18, plus les options durcies du binaire de production (comme le § 2 de
  `AGENTS.md` du caster). Cibles `normes`, `test`, `asan`, `valgrind`, `fuzz`.
- **À vérifier dans la PR 1** : que `c_port/vbs-plus/` produit une bibliothèque (ou des objets) que
  l'on peut lier sans y toucher. L'inventaire le prévoyait ; le code réel n'a pas été lu ici.
- **Réseau** : une boucle d'un seul fil avec `poll()` de POSIX, **sans nouvelle bibliothèque**
  (décision du propriétaire du 10/12/2026, § 5, décision 2 : pas de libevent dans le service).
- **Entrées venues du réseau**, toutes bornées et passées au fuzz : la requête du caster (chemin,
  en-têtes), les lignes GGA, les trames RTCM des bases.
- **Image** : `deploy/docker/vbs-plus.Dockerfile` (nom proposé), construction en plusieurs étapes,
  image de départ figée par son empreinte (comme l'image du caster C23, mission 46), utilisateur non
  privilégié.

### 3.3 Ce que fait le service, de bout en bout

1. **Bases** : il lit les flux des bases sur le caster, comme un rover qui demande chaque point de
   montage (même rôle que `VBS_CASTER: caster:2101` du service actuel dans le Compose). La liste des
   bases et leurs coordonnées viennent d'un fichier de configuration (au début : fichier écrit à la
   main ; plus tard : écrit par le hub, comme `vbs-config` aujourd'hui).
2. **Époques** : il aligne les mesures par époque sur l'horloge du PC (grille d'une seconde), avec
   une attente bornée pour une base en retard ; une mesure absente est omise, jamais inventée
   (`inventaire.md` § 2.14).
3. **Moteur** : à chaque époque, il appelle le moteur VBS+ (veille, fabrication, niveau commun)
   comme le fait le banc, avec les réglages livrés.
4. **Rovers** : une session par connexion du caster ; la position vient du chemin, puis des GGA ;
   la sortie de chaque session passe par `vp_sortie` (mêmes règles : cadence, messages de station
   toutes les 10 s, numéro de station changé au nouveau départ, rien d'inventé).
5. **Télémétrie** : le journal et le fichier d'état de `vp_telemetrie`, sans position.

### 3.4 Comment Compose le lance (éteint par défaut)

Ajout proposé au `docker-compose.yml` du dépôt principal, sur le modèle du service `vbsd` déjà
présent (lu pour cette note) :

```yaml
  # VBS+ : station virtuelle en C (c_port/vbs-service). Activé par COMPOSE_PROFILES=vbs-plus.
  # Pas de port publié : seul le caster s'y connecte (réseau Docker interne).
  vbs-plus:
    <<: *durci
    build:
      context: .
      dockerfile: deploy/docker/vbs-plus.Dockerfile
    image: rtkc-hub/vbs-plus:local
    profiles: [vbs-plus]
    read_only: true
    tmpfs: [/tmp]
    environment:
      VBSP_CASTER: caster:2101
      VBSP_LISTEN: "2105"
      TZ: UTC
    volumes:
      - vbs-plus-config:/etc/vbs-plus:ro
      - vbs-plus-etat:/var/lib/vbs-plus
    mem_limit: ${HUB_VBSPLUS_MEMORY:-512m}
    cpus: ${HUB_VBSPLUS_CPUS:-2}
    depends_on:
      caster: { condition: service_started }
    restart: unless-stopped
    logging: *logging
```

- **Éteint par défaut** : `profiles: [vbs-plus]` ; sans `COMPOSE_PROFILES=vbs-plus`, `docker compose
  up -d` ne le lance pas. Le service `vbsd` (profil `vbs`) n'est pas touché.
- **Port** : 2105, interne. Ports déjà employés dans ce fichier : 2101 (caster), 2102 (vbsd), 2103
  (administration du caster), 2104 (frontal vers le caster), 8080, 8443.
- **Côté caster** : un **second** élément `vbs` sur un nouveau point de montage, d'abord pour
  essayer à côté du VBS actuel, sans le remplacer (le contrat admet plusieurs éléments,
  `caster-yaml.md` § `vbs`) :

  ```yaml
  vbs:
    - host: vbs-plus
      port: 2105
      vbs_min_km: 13
      vbs_max_km: 50
      vbs_mountpoint: VBSP
  ```

  Le caster du Compose lit `deploy/caster/caster-vbs.yaml`, concaténé par
  `deploy/caster/entrypoint.sh` (`yaml.md` § 1 ; ces deux fichiers **non lus** pour cette note). La
  façon de n'ajouter cet élément que quand le profil `vbs-plus` est actif est à écrire dans la PR 6,
  après lecture de ces fichiers. Sans elle, le caster tenterait `vbs-plus` absent, et chaque rover
  de `VBSP` serait replié 5 min sur la base la plus proche : sûr, mais inutile.
- **Quel caster** : la pile Compose construit `deploy/docker/caster.Dockerfile` (non lu ; d'après la
  mission 46, l'image du caster C23 est construite par le `Dockerfile` du dépôt `caster`). L'essai de
  bout en bout ci-dessous emploie **l'image du caster C23**, à un commit nommé.
- **Remplacement, plus tard** : changer `host`/`port` de l'élément `VBS` vers `vbs-plus:2105`, puis
  retirer `VBSP`. Décision du propriétaire, après l'essai sur le terrain.

### 3.5 L'essai de bout en bout hub + C23 + VBS+

Fichier de Compose d'essai à part (nom proposé : `deploy/vbs-plus/compose.essai.yml`, sur le modèle
de `deploy/endurance/compose.fixture.yml`), **tout publié sur 127.0.0.1 seulement**, aucune
connexion extérieure, rien sur le serveur d'essai ni la station d'essai :

| Conteneur | Rôle |
|---|---|
| `caster` | image du caster C23, avec deux éléments `vbs` (`VBSP` vers `vbs-plus`, `VBSX` vers un hôte qui refuse) et `virtual_api: true` |
| `sources` | rejoueur : le simulateur du port C (`ge_simnet`, graine fixe, vérité exacte) fabrique les mesures de N bases et les envoie en MSM7 au caster, comme des stations |
| `vbs-plus` | le service, avec les réglages livrés |
| `rover` | client NTRIP : demande `/VBSP` avec une GGA, relit les trames comme un récepteur (même lecteur que `vp_flux`), passe les mesures au rover d'évaluation (`ge_baseline`) et compare à la vérité |
| `db`, `backoffice` | le hub, pour lire l'état des points de montage virtuels du caster |

Ce que l'essai doit montrer, chaque point avec son chiffre :

1. **Protocole** : le service reçoit la requête du § 2.2 et répond `200` ; les trames reçues par le
   rover passent le lecteur sans aucun défaut (même liste que `resultats.md` § 8.1 : un seul numéro
   de station, 1005/1006 et 1033/1008 d'accord, époques sur la grille, jamais répétées ni en arrière,
   CRC justes).
2. **Service rendu** : sur quelques scénarios du banc (au moins `calme`, `base-saute`,
   `saut-signal`, `coupure`), taux de fix et fausses fixations **du même ordre que le banc** à graine
   égale. L'égalité au bit près n'est pas attendue : l'horloge du PC et le réseau changent l'ordre
   d'arrivée des époques. L'écart admis est à fixer dans la PR 7, avant la mesure.
3. **Hub** : pendant la session, `/adm/api/v1/virtual` donne `served_by: vbs` pour le rover ; le
   back-office l'affiche.
4. **Pannes** : service arrêté (`docker stop`), service qui répond `404`, service qui se tait : le
   rover est replié sur la base la plus proche (`last_reason: vbs_repli`), pas coupé ; et
   réessayé au VBS seulement après 5 min et un recalcul.
5. **Rover qui part** : la session disparaît du fichier d'état ; le service ne plante pas.
6. **GGA** : un rover qui bouge change bien de régime ou d'ancre dans le journal du service.
7. **Charge** : 1 024 sessions en même temps (plafond du caster), mémoire et CPU mesurés ; au-delà,
   refus propre.
8. **Durée** : plusieurs heures sans fuite (mémoire stable), sur la machine d'essai.

## 4. Découpage en PR

Une PR par ligne, chacune petite, avec ses propres preuves. Dépôt principal sauf mention contraire.
**Aucune ne commence avant les résultats de l'épreuve VBS+** (décision du propriétaire du
10/12/2026, § 5, décision 6), PR 1 et 2 comprises.

| PR | Contenu | Preuves | Reste non prouvé après elle |
|---|---|---|---|
| **0 (celle-ci)**, dépôt `caster` | cette note, CHANGELOG | relecture | tout ce qui suit |
| **1** | `c_port/vbs-service/` : Makefile, lien au moteur **sans le modifier** (vérifier que c'est possible), boucle `poll()`, lecture bornée de la requête du caster, réponses `200`/`404`, lecture bornée des GGA ; aucune trame GNSS encore | normes gcc-14 et clang-18, essais, ASan + UBSan, valgrind, fuzz de la requête et des GGA ; essai contre le caster C23 sur 127.0.0.1 : `200`, `404`, fermeture, repli vu par `/adm/api/v1/virtual` | aucune donnée GNSS |
| **2** | lecture des flux des bases sur le caster (client NTRIP), décodage MSM, alignement des époques sur l'horloge, attente bornée | idem, fuzz des trames reçues ; essai avec le rejoueur de sources | le moteur n'est pas encore appelé |
| **3** | appel du moteur VBS+ à chaque époque, une session par rover, sortie par `vp_sortie` ; règle des 3 s ; fermeture au-delà du délai choisi | idem ; essai en un seul processus : même scénario par le banc et par le service, écarts comptés et expliqués | réseau réel, charge |
| **4** | télémétrie : journal et fichier d'état du contrat 22 (`vp_telemetrie`), jeton de session tiré au hasard, aucune position | idem ; le fichier passe les essais de format du contrat 22 ; recherche qu'aucune position n'y est | lecture par le hub |
| **5** | image `deploy/docker/vbs-plus.Dockerfile` (ARM64 et x86-64) | construction sur les deux, binaire durci vérifié, utilisateur non privilégié | Compose |
| **6** | service `vbs-plus` dans `docker-compose.yml` (profil, éteint), élément `VBSP` du caster ajouté seulement avec le profil ; **avertissement du hub** (§ 5) quand un élément `vbs` qui vise le VBS+ a `vbs_max_km` au-dessus de 50 km, ou quand `idle_max_delay` vaut 3 s ou moins | `docker compose config` avec et sans profil ; sans profil, rien ne change (même liste de services) ; essais du hub : avertissement présent dans chacun des deux cas, absent avec les bonnes valeurs | bout en bout |
| **7** | essai de bout en bout (§ 3.5) en CI, sur 127.0.0.1 | les huit points du § 3.5, chiffres collés dans la PR | matériel réel, données réelles |

**Après la PR 7, sur décision du propriétaire seulement** : essai sur le terrain (le serveur d'essai, à côté du
VBS actuel, point `VBSP`), puis remplacement du VBS actuel. Rien de tout cela n'est fait ni préparé
par cette mission.

**Ce qui restera non prouvé**, même après la PR 7 :

- le comportement d'un **vrai récepteur** (UM980 ou autre) devant le changement de numéro de station
  au nouveau départ (`resultats.md` § 8.3) et devant les trous de 2 à 3 s ;
- les **données réelles** : tout le VBS+ est mesuré en simulation (`resultats.md` § 10) ;
- les bases à **horloge non asservie** (IGNP, F9P) : défaut connu, non corrigé (`resultats.md` § 11) ;
- la **charge réelle** sur le Raspberry Pi d'essai (ARM64), avec le nombre réel de bases ;
- le délai réel d'envoi d'une trame, de la base au rover, à travers le caster ;
- la lecture du fichier d'état par le hub, et l'ajout des champs `vbs_plus` au contrat 22 (à valider
  par celui qui a la charge du contrat, `telemetrie.md`) ;
- le message 1230 (GLONASS) : non émis (`telemetrie.md` § 4) ;
- la cause des 218 fausses fixations du scénario `signal-faux` (`resultats.md` § 10.6).

## 5. Décisions du propriétaire (10/12/2026)

Les six questions posées par la première version de cette note ont reçu réponse le 10/12/2026.

| N° | Question | Décision |
|---|---|---|
| 1 | Dépôt du service | **dépôt principal, dossier `c_port/vbs-service/`** (§ 3.1) |
| 2 | Bibliothèque réseau | **`poll()` seul**, aucune bibliothèque de plus (§ 3.2) |
| 3 | Ordre de mise en service | **`VBSP` d'abord**, à côté du `VBS` actuel ; **le remplacement plus tard**, sur une nouvelle décision (§ 3.4) |
| 4 | `vbs_max_km` pour le VBS+ | **50 km au plus**, avec un avertissement dans le hub (§ 2.4) |
| 5 | `idle_max_delay` de production | **au-dessus de 3 s**, avec un avertissement dans le hub (§ 2.3) |
| 6 | Départ des PR par rapport à l'épreuve VBS+ | **aucun code avant les résultats de l'épreuve VBS+**, PR 1 et 2 comprises (§ 4) |

### 5.1 L'avertissement du hub (PR 6)

Les décisions 4 et 5 sont des garde-fous de configuration : ni le caster ni le service VBS+ ne les
imposent. Le hub les rappelle par un **avertissement**, écrit dans la PR 6 (service Compose), avec le
reste de la mise en place du VBS+ :

- **quand** : un élément `vbs` de la configuration du caster vise le service VBS+ (`host: vbs-plus`)
  avec un `vbs_max_km` au-dessus de 50 ; ou `idle_max_delay` vaut 3 s ou moins (0 vaut 60 s,
  `defauts.md` : pas d'avertissement pour 0) ;
- **quoi** : un avertissement visible dans le back-office, qui dit la valeur lue, la limite, et
  pourquoi (au-delà de 50 km le VBS+ ne sert que le code ; à 3 s ou moins le caster coupe un rover
  pendant un trou normal du flux VBS+) ;
- **ce qu'il ne fait pas** : il ne bloque rien et ne corrige aucune valeur ; la configuration reste
  celle qui est écrite ;
- **à établir dans la PR 6** : comment le hub lit ces deux valeurs (fichier de configuration du
  caster ou API d'administration). Le code du hub n'a pas été lu pour cette note.

### 5.2 Reste ouvert

- Le caster sert la base la plus proche **au-delà** de `vbs_max_km`, quelle qu'en soit la distance
  (§ 2.4). Que faire d'une base à plus de 50 km pour un rover du point `VBSP` : comportement du
  caster, hors de ce service ; question à reprendre à part, si le propriétaire le souhaite.
- Le remplacement du `VBS` actuel par le VBS+ (décision 3) demandera une nouvelle décision, après
  l'essai de bout en bout et un essai sur le terrain.

## 6. Registre de lecture (salle blanche)

**Lu** : `AGENTS.md` du dépôt `caster` ; `docs/vbs-plus/inventaire.md`, `docs/vbs-plus/telemetrie.md`
(en entier), `docs/vbs-plus/resultats.md` (en-tête, § 8, § 10, § 11, titres de toutes les sections
et lignes qui citent des fichiers) du dépôt principal ; `docs/contrats/ntrip.md` (§ 2.2, § 2.3,
§ 6, § 6.1, § 7), `caster-yaml.md` (§ `vbs`, délais), `admin-api.md` (`/net`, `/adm/api/v1/virtual`),
`evenements.md` (§ 4.3), `journaux.md` (§ 4 ter, § 5), `metrics.md`, `defauts.md`, `yaml.md` (§ 1),
`auth.md` (lignes VBS) du dépôt `caster` ; les fichiers de Compose du dépôt principal :
`docker-compose.yml`, `docker-compose.storage-controller.yml`, `docker-compose.postgres-storage.yml`,
`deploy/endurance/compose.fixture.yml` ; l'en-tête de `CHANGELOG.md` du dépôt `caster`.

**Jamais ouverts** : `c_port/caster/` ; le code de `c_port/vbs-plus/` et de tout `c_port/` ;
`docs/vbs.md` ; `patches/vbsd*` ; le code de vbsd et `deploy/docker/vbsd.Dockerfile` ;
`docs/variante/` ; `deploy/caster/caster-vbs.yaml`, `deploy/caster/entrypoint.sh`,
`deploy/docker/caster.Dockerfile` ; `docs/reel/` ; le code de `src/` du dépôt `caster`.

Le dépôt principal a été récupéré en « sparse checkout » : seuls `docs/vbs-plus/` et les fichiers
de Compose ci-dessus ont été posés sur le disque.
