# Banc de charge (étape 10)

Préparation de l'étape 10 de `docs/conception.md` § 5 : un outil de charge **reproductible**,
hors du binaire du caster, et ses premières mesures. L'outil est celui que le propriétaire a
retenu le 01/12/2026 (`docs/outils-retenus.md`) : un « générateur de charge NTRIP, écrit ici en C
sur libevent », parce qu'aucun outil libre ne simule des milliers de rovers NTRIP 1 et 2 avec
GGA en mesurant débit et latence.

Il ne remplace ni `tests/charge.py` (fumée, Python, mesures déjà écrites dans `CHANGELOG.md`) ni
`make charge-near` (calcul du choix de base seul) : il les complète par la mesure de bout en bout.

## 1. L'outil : `charge-ntrip`

| Fichier | Rôle |
|---|---|
| `tests/charge_ntrip.c` | le programme (libevent, un seul fil), construit par `make build/charge-ntrip` avec les mêmes options durcies que le caster ; lié à libevent seulement, jamais au caster |
| `tests/charge_outils.c`, `.h` | fonctions pures : trames marquées, découpage du flux, suivi des numéros, histogramme, GGA, grille des bases, lecture de `/proc` |
| `tests/test_charge.c` | leurs essais (joués par `make test`, `asan`, `valgrind`) ; le lecteur RTCM et le lecteur GGA **du caster** y relisent ce que l'outil écrit |
| `tests/charge_ntrip.py` | lanceur : écrit la configuration, démarre le caster, lance l'outil, garde CSV et résumé |

### 1.1 Ce qu'il simule

- **N sources**, connectées d'un coup au départ, une sur trois par forme : NTRIP 1 `SOURCE`,
  NTRIP 2 `POST`, NTRIP 2 `POST` en `Transfer-Encoding: chunked`. Chacune envoie à **1 Hz** une
  époque proche d'une base réelle à quatre constellations : MSM7 1077, 1087, 1097, 1127
  (charges utiles de 420, 300, 360 et 330 octets) chaque seconde, 1005, 1033 et 1230 toutes les
  10 s, soit environ 1,4 Kio/s et 4 à 7 trames par seconde. Les époques des bases sont réparties
  sur la seconde (pas de rafale commune).
- **M rovers**, lancés en **montée linéaire** sur `--montee` secondes, puis gardés pendant le
  palier (`--duree`). Parts réglables : NTRIP 1 (`--part-v1`), `NEAR` (`--part-near`) et `VBS`
  (`--part-vbs`) ; les autres demandent une base nommée (la base `j mod N`). Un rover NEAR ou VBS
  envoie sa GGA dans le flux, ou (un rover NTRIP 2 sur deux) dans l'en-tête `Ntrip-GGA`, puis
  toutes les `--periode-gga` secondes (5 par défaut), sans bouger.
- **Positions** : bases sur une grille carrée de 36° à 60° N et de 10° O à 30° E (écrite dans la
  sourcetable) ; un rover NEAR est à 1,1 km au nord de sa base (servie directement), un rover VBS
  à 11,1 km (dans la fenêtre VBS de 5 à 60 km de la configuration écrite). Jusqu'à 10 000 bases,
  la base attendue est la plus proche (essai `essai_positions`).
  Chaque rover a sa propre position (0,0002° de longitude, environ 13 m, de plus par rover de la
  même base).
- **Caster VBS simulé** (`--vbs-port`, sur une adresse de bouclage sauf `--hors-boucle`) : il
  répond `200` à `GET /lat/lon/alt…`, note la position du chemin, et envoie à son tour un flux
  marqué à 1 Hz, propre à chaque connexion du caster. Les places des connexions fermées sont
  réemployées (identifiant avec un numéro de génération).

### 1.2 Ce qu'il mesure

Chaque trame porte, après ses 12 bits de type, une **marque** : `CH`, identifiant de la source,
numéro de trame (de 1 en 1 par source), heure d'envoi (horloge monotone de l'outil, en ns). Le
CRC-24Q est juste : le caster relaie et découpe ces trames comme des vraies (il ne lit pas les
MSM sans `rtcm_filter`).

Chaque rover lit la réponse (NTRIP 1 : `ICY 200 OK\r\n` suivi ou non d'une ligne vide, données
collées admises ; NTRIP 2 : en-têtes jusqu'à la ligne vide, flux `Transfer-Encoding: chunked`
décodé), découpe son flux (mêmes règles que `docs/contrats/ntrip.md` § 2.2, avec recalage sur le
0xD3 suivant après un CRC faux) et compte :

| Mesure | Comment |
|---|---|
| latence source → rover | heure de réception moins heure de la marque, pour chaque trame ; histogramme à 1,6 % près (p50, p90, p99, p99,9, maximum exact) ; une trame envoyée avant l'en-tête de réponse du rover (1005 gardée par le caster pour NEAR) n'est pas comptée |
| pertes | numéro qui saute (trous), plus, à la fin, les trames envoyées par sa source après la dernière reçue (pertes de fin, après `--vidange` secondes) ; une trame manquante qui arrive plus tard (64 numéros de retard au plus) sort des pertes et compte en retard, jamais les deux |
| anomalies (toutes des erreurs) | trame en retard, trame en double, trame d'une autre base que l'attendue (rover VBS : flux dont la requête ne portait pas sa position), CRC faux, trame sans marque, octets hors trame, flux chunked illisible ; la bascule de base est comptée sans être une erreur |
| connexion | durée de la connexion TCP à la fin des en-têtes de réponse (p50, p99, max) |
| refus et coupures | sources et rovers refusés, coupés par le caster, connexions échouées, rovers acceptés sans aucune donnée |
| débit | octets reçus par les rovers (moyenne et par seconde) |
| caster (`--pid`) | processeur (`/proc/PID/stat`, en % d'un cœur), mémoire résidente (`VmRSS`, `VmHWM`), descripteurs (`/proc/PID/fd`) ; mémoire par rover = (RSS à la fin du palier − RSS avant le premier rover) / rovers acceptés |
| outil | son propre processeur : s'il approche 100 %, c'est lui qui limite, pas le caster |

**Sorties** : une ligne CSV par seconde (`--csv` ; colonnes `t_s, sources, rovers_connectes,
rovers_en_cours, trames_envoyees, trames_recues, octets_recus, debit_kbit_s, latence_p50_ms,
latence_p99_ms, latence_max_ms` de la seconde, `pertes_trous_desordre` cumulé, `caster_cpu_pct,
caster_rss_kio, caster_fd, outil_cpu_pct`), puis un résumé `clé = valeur`. Code de sortie : 0
réussi, 1 si un critère n'est pas tenu (`--max-pertes`, 0 par défaut ; `--max-erreurs`, 0 par
défaut ; `--max-p99-ms` ; `--max-connexion-p99-ms` ; tous les rovers et toutes les sources
acceptés ; au moins une trame reçue), 2 pour une erreur d'usage.

## 2. Utilisation

```sh
make charge-ci                     # le petit essai de la CI (§ 3)
make charge-locale SOURCES=100 ROVERS=1600 MONTEE=20 DUREE=60    # mesure locale (§ 4)
make charge-locale CASTER=/chemin/autre-caster                    # même famille de configuration

# À la main : configuration seule, puis la charge contre un caster lancé à part.
build/charge-ntrip --ecrire-config DOSSIER --sources 100 --port 2101 [--vbs-port 2102]
build/charge-ntrip --port 2101 --sources 100 --rovers 1000 --montee 20 --duree 60 \
    --part-v1 0.3 --part-near 0.3 --pid PID_DU_CASTER --csv charge.csv
```

`--ecrire-config` écrit `caster.yaml`, `sourcetable.dat` (N bases `CH00000`… et `NEAR`),
`source.auth` (mots de passe d'essai visiblement factices), `host.auth` et `blocklist` vides, avec
les seules clés communes à ce caster et à l'ancien caster. Ports : `make charge-*` prend
`CASTER_ESSAI_PORT` + 30 et + 31 (24230 et 24231 par défaut), hors des séries `test`, `asan` et
`valgrind`.

**Scénario « contre l'ancien caster »** (`make charge-actuel`) : prévu mais **désactivé** ; il
refuse de partir sans `CIBLE=IP:PORT` et n'a aucune adresse par défaut. L'outil n'accepte qu'une
adresse IP écrite en chiffres (aucun nom résolu), et toute adresse qui n'est pas de bouclage
(127.0.0.0/8, `::1`) demande en plus `--hors-boucle` (`HORS_BOUCLE=1`) : charger une autre
machine se fait seulement avec l'accord de son exploitant (`AGENTS.md` § 4). Le caster cible doit
avoir lu la configuration de `--ecrire-config` ; `PID=…` donne ses mesures s'il tourne sur la
même machine.

## 3. Essai en CI

`make charge-ci` (étape « charge » de `.github/workflows/ci.yml`) : le caster de production
(`build/caster`), **20 sources, 200 rovers** (30 % NTRIP 1, 30 % NEAR, 10 % VBS), montée de 5 s,
palier de 15 s, soit 20 s d'envoi. Il exige **0 perte, 0 erreur**, tous les rovers acceptés,
une latence p99 **sous 250 ms** et une connexion p99 sous 1 s.

Pourquoi il ne rend pas la CI fragile : sur TCP en boucle locale, une perte ou une erreur n'est
jamais un hasard de charge (c'est un défaut du caster ou de l'outil) ; les bornes de temps sont
cent fois au-dessus de ce qui est mesuré ici (p99 de 2,6 ms, connexion p99 de 0,9 ms, § 4), pour
tenir sur une machine de CI partagée et lente ; 200 rovers ne coûtent qu'environ 1 % d'un cœur au
caster comme à l'outil. Durée de l'étape : environ 25 s.

## 4. Premières mesures locales

Machine de développement partagée : 4 cœurs virtuels Intel Xeon à 2,3 GHz, Linux 6.18, caster
`build/caster` (production, `-O2`, durci) de `main` du 04/12/2026, journal au niveau `INFO`, outil
et caster sur la même machine en 127.0.0.1. Mesures du 04/12/2026, chacune jouée une fois (pas
encore de répétition ni d'écart type) ; la règle de cette machine limite à 2 000 connexions.

| | `make charge-ci` | `make charge-locale` |
|---|---|---|
| sources / rovers | 20 / 200 | 100 / 1 600 |
| dont NTRIP 1, NEAR, VBS | 30 %, 30 %, 10 % (21 rovers VBS) | 30 %, 30 %, 10 % (161 rovers VBS) |
| montée, palier | 5 s, 15 s | 20 s, 60 s |
| trames reçues | 14 748, **0 perte**, 0 erreur | 480 197, **0 perte**, 0 erreur |
| débit vers les rovers | 1,9 Mbit/s en moyenne | 16 Mbit/s en moyenne (18,4 Mbit/s au palier) |
| latence source → rover | p50 0,34 ms, p99 2,6 ms, max 4,7 ms | p50 0,36 ms, p99 2,4 ms, p99,9 5,8 ms, max 35 ms |
| connexion d'un rover | p50 0,40 ms, p99 0,91 ms | p50 0,35 ms, p99 4,0 ms, max 9,3 ms |
| processeur du caster (palier) | 0,5 % d'un cœur | 3,0 % d'un cœur (4 % au plus sur une seconde) |
| mémoire résidente du caster | 4,4 → 5,2 Mio, 4,2 Kio par rover | 4,8 → 9,6 Mio, **3,1 Kio par rover** |
| descripteurs du caster | 250 | 1 870 |
| processeur de l'outil | 0,9 % | 4,7 % |

Lecture : à 1 600 rovers, le caster passe 3 % d'un cœur et 3,1 Kio par rover, loin des cibles de
`docs/conception.md` § 2 (objectif 6 : ≤ 10 Kio par rover, délai ajouté < 10 ms, connexion
< 100 ms pour 99 %). Ce n'est **pas** encore la preuve de l'objectif 6 : 10 000 rovers, Raspberry
Pi et TLS restent à mesurer (§ 6).

## 5. Limites connues de la méthode

- Outil et caster sur la **même machine** : ils se partagent processeur et mémoire ; la latence
  comprend la boucle de l'outil (tous les rovers sont lus par un seul fil). L'outil dit son
  propre processeur pour qu'on voie s'il limite.
- Processeur lu en tops d'horloge (1/100 s) : ±1 % d'un cœur sur une seconde ; la moyenne du
  palier est plus juste.
- Mémoire : `VmRSS` du caster seulement ; les tampons TCP du noyau ne sont pas comptés (à lire
  dans `/proc/net/sockstat` à l'étape 10).
- Contenu des trames : marque puis octets de remplissage, pas de vraies mesures MSM : NEAR4
  (`rtcm_filter`, conversion MSM7 → MSM4) ne peut pas être chargé avec ces trames.
- Rovers immobiles : ni bascule de base, ni sortie de la fenêtre VBS sous charge.
- Le rattachement d'un flux VBS à son rover passe par la position du chemin (0,00002° près) :
  juste tant que les rovers d'une même base sont moins de 500 environ (au-delà, le décalage de
  longitude sort de la fenêtre VBS) ; une trame en retard de plus de 64 numéros reste comptée
  perdue en plus d'être en retard ; une place VBS réemployée perd le dernier numéro de son flux
  précédent (pas de perte de fin comptée pour un rover encore sur ce flux fermé).
- Réponses NTRIP 1 sans ligne vide et flux chunked vers les rovers : lus (essais
  `essai_entete`, `essai_chunked`), mais ce caster ne les envoie pas : jamais vus de bout en
  bout ici ; ils serviront contre d'autres casters.
- Une adresse source par machine : au-delà d'environ 28 000 connexions vers un même port, il
  faudra plusieurs adresses 127.0.0.x côté outil (pas encore fait).

## 6. Ce qui reste pour l'étape 10

- **Machine dédiée** (pas cette machine partagée) : montée jusqu'à 10 000 puis 50 000 rovers,
  répétitions et écarts types, réglages du noyau mesurés (files d'attente, mémoires TCP, fichiers
  ouverts), profils `perf`, `bpftrace`, `heaptrack` (outils retenus).
- **Raspberry Pi 4/5** : mêmes scénarios sur un vrai Pi. Décision du propriétaire du 06/12/2026 :
  **pas sur le Pi d'essai** ; la mesure se fera plus tard, sur un Pi d'essai qu'il fournira. En
  attendant : la simulation du § 7, qui ne le remplace pas.
- **TLS** : l'outil n'a pas encore de TLS (il faudrait `libevent_openssl`, à ajouter à l'outil
  seul) ; mesures avec et sans TLS, puis kTLS (à évaluer).
- **NATS, ClickHouse, WebAssembly allumés** : mêmes scénarios avec `events_socket` et
  `caster-nats`, l'écriture ClickHouse et un module WebAssembly quand ils existeront, pour voir ce
  qu'ils coûtent sous charge.
- **Contre l'ancien caster** (`make charge-actuel`, désactivé ici) : même machine, même
  configuration, même scénario, pour la comparaison publiée (`docs/conception.md` § 1).
- Banc 09 (150 clients, 100 sourcetables) déjà identique à la référence ; la charge sur l'API
  d'administration et la sourcetable (k6, vegeta) reste à évaluer.

## 7. Machine modeste simulée (`make charge-pi-simule`)

**C'est une simulation, pas une mesure sur Raspberry Pi.** Le caster tourne sur la machine de
développement (x86), dans un groupe de contrôle du noyau Linux (cgroup, v1 ou v2) qui plafonne
son temps de processeur et sa mémoire. Rien n'a tourné sur un Pi.

Ce que la simulation montre : comment le caster se comporte quand le processeur ou la mémoire lui
manquent (retards, pertes, coupures). Ce qu'elle ne montre pas : la vitesse réelle d'un cœur ARM,
sa mémoire cache, sa carte réseau, sa carte SD, sa chauffe, ni OpenSSL sur ARM. L'outil de charge,
lui, n'est pas limité (il ne doit pas fausser la mesure).

### 7.1 Utilisation

```sh
make charge-pi-simule                                   # 30 % d'un cœur, 1 024 Mio
make charge-pi-simule PI_CPU=0.10 PI_MEMOIRE_MIO=512 SOURCES=100 ROVERS=1600
```

Sans `ROVERS=…`, le scénario est celui de `charge-locale` (1 000 rovers) ; les mesures du § 7.2
ont été faites avec `SOURCES=100 ROVERS=1600`.

- `PI_CPU` : part d'un cœur laissée au caster (0.30 par défaut). 0.30 est une **estimation** d'un
  cœur de Pi 4 face à un cœur de cette machine, pas une valeur mesurée : elle sera corrigée par la
  première mesure sur un vrai Pi.
- `PI_MEMOIRE_MIO` : mémoire laissée au caster (1 024 Mio par défaut, le plus petit Pi 4), sans
  échange sur disque. Le noyau ne compte pas tout dans ce plafond : les pages du programme et de
  ses bibliothèques déjà en cache (environ 6 Mio ici) n'y entrent pas, ni, en cgroup v1, les
  tampons TCP. Le plafond est donc un peu plus lâche que le nombre écrit.
- Moins de 1 % d'un cœur n'existe pas pour le noyau : une valeur plus petite est portée à 1 %,
  et le résumé écrit le plafond réellement posé.
- Les mêmes options existent dans `tests/charge_ntrip.py` : `--limite-cpu`,
  `--limite-memoire-mio` (0 par défaut : sans limite ; `charge-ci` et `charge-locale` ne changent
  pas).
- Si le groupe ne peut pas être créé (droits, noyau), ou si le caster n'est pas dedans, la mesure
  est **refusée** (code 2) : jamais de résultat « limité » qui ne le serait pas.
- Le résumé dit « SIMULATION », les plafonds posés et ce que le noyau a compté : périodes de
  100 ms où le caster a été freiné, mémoire comptée par le noyau au plus haut, nombre de fois
  où le plafond de mémoire a été atteint (en cgroup v1, quand le noyau compte l'échange, aussi
  le plafond mémoire + échange : il est alors annoncé avec les plafonds posés, et son compteur
  `memory.memsw.failcnt` est écrit), et « processus du groupe tués par le noyau (manque de
  mémoire), N fois (oom_kill = N) » quand le noyau en a tué (ligne `oom_kill` de `memory.events`
  en v2, de `memory.oom_control` en v1). Un noyau v1 plus ancien que 4.13 n'a pas cette ligne :
  la mort du caster se voit alors seulement à la ligne « ÉCHEC, le caster s'est arrêté pendant
  la mesure ».

### 7.2 Mesures du 05/12/2026

Même machine et même scénario que `charge-locale` du § 4 (100 sources, 1 600 rovers, montée 20 s,
palier 60 s), caster de `main` avec les modules WebAssembly construits mais éteints, mémoire
plafonnée à 1 024 Mio, chaque mesure jouée une fois.

| Processeur laissé au caster | 30 % d'un cœur | 10 % | 3 % |
|---|---|---|---|
| trames reçues | 480 284, **0 perte** | 480 273, **0 perte** | 480 299, **0 perte** |
| rovers coupés, erreurs | 0, 0 | 0, 0 | 0, 0 |
| latence source → rover | p50 0,33 ms, p99 1,8 ms, max 32 ms | p50 0,34 ms, p99 2,4 ms, max 32 ms | p50 0,36 ms, **p90 31 ms, p99 287 ms**, max 469 ms |
| connexion d'un rover | p99 3,0 ms | p99 2,9 ms | p99 31 ms |
| processeur du caster (palier) | 2,8 % | 3,0 % | 2,7 % |
| périodes freinées par le noyau | 0 sur 831 | 0 sur 827 | **319 sur 831** (13,8 s freinées) |
| mémoire résidente du caster | 7,9 → 13,1 Mio | 7,7 → 13,1 Mio | 7,9 → 14,4 Mio |
| mémoire comptée par le noyau, au plus haut | 11,5 Mio | 11,4 Mio | 13,0 Mio |

Lecture :

- à 1 600 rovers le caster demande environ 3 % d'un cœur de cette machine : à 30 % et à 10 %, le
  plafond n'est jamais touché et les chiffres sont ceux du § 4 ;
- à 3 %, le plafond **mord** (preuve que la limite est bien appliquée) : le caster est freiné plus
  d'une période sur trois, les trames arrivent en retard (p99 287 ms) mais **aucune n'est perdue
  et aucun rover n'est coupé** ; sa mémoire monte un peu (sans doute des trames en attente :
  hypothèse, non vérifiée) ;
- ce retard n'est **pas** celui d'une machine 30 fois plus lente : le noyau rationne par tranches
  de 100 ms et arrête le caster jusqu'à la tranche suivante dès que sa part est dépensée, alors
  qu'un processeur lent ralentirait de façon continue. Le chiffre prouve que la limite est
  appliquée et que le caster ne perd rien quand il est freiné, rien de plus ;
- seul le plafond de **processeur** a mordu dans ces mesures ; le plafond de mémoire n'a jamais
  été approché (essayé à part : à 1 Mio, le noyau tue le caster et la mesure échoue) ;
- la mémoire reste très loin du plafond (13 Mio sur 1 024) : la mémoire d'un Pi n'est pas la
  limite à cette taille ;
- la mémoire résidente au départ est passée de 4,8 Mio (§ 4, 04/12) à environ 8 Mio : le caster
  mesuré ici contient le moteur WebAssembly (éteint) ; écart non étudié.

Ce qui reste : 10 000 rovers (la règle de cette machine limite à 2 000 connexions), TLS, et surtout
les mêmes mesures sur un vrai Pi, qui seules prouveront l'objectif 6.
