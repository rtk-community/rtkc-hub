# Ginan sur arm64 (Pi 5) ou x86_64 : image à construire soi-même

Contexte : Ginan est secondaire par rapport à la station, au hub et au rover. Geoscience Australia ne publie Ginan qu'en x86_64 Linux,
Windows et macOS (arm64 Apple) ; **rien n'empêche une construction arm64 Linux** : le code est en
C++ portable (OpenBLAS/LAPACK, Eigen, Boost, yaml-cpp, NetCDF — tous dans Debian arm64), sans
intrinsèque x86, et `-march=native` n'est qu'une option (`ENABLE_ARCHITECTURE_OPTIMISATION`).

## Construire

```bash
# Sur la machine cible (natif) : Pi 5 sous Pi OS 64 bits / Debian, ou PC sous Debian (WSL2 compris).
docker build -t rtkc/ginan:4.1.4 tiers/ginan
# Depuis un PC x86 pour le Pi (QEMU, plusieurs heures) :
docker buildx build --platform linux/arm64 -t rtkc/ginan:4.1.4 --load tiers/ginan
```

Ginan et son pilote MongoDB sont pris au commit écrit dans le `Dockerfile` ; la construction s'arrête si
l'étiquette mène ailleurs. Pour une autre version, donner l'étiquette et le commit ensemble
(`--build-arg GINAN_REF=… --build-arg GINAN_COMMIT=…`).

Compte 1 à 2 h sur un Pi 5 avec `BUILD_THREADS=2` (environ 2 Go de RAM par compilation). Base
Ubuntu 24.04, comme l'image officielle (7/11 : le pilote C++ de MongoDB, nécessaire à la
publication SSR, se construit contre la libmongoc d'Ubuntu ; l'ancienne base Debian bookworm, sans
MongoDB, ne publiait rien). La construction se contrôle elle-même : bibliothèques résolues
(`ldd`), MongoDB trouvé par CMake, `pea -Y 1`.

## Essayer (étape 1 du plan : banc différé sur nos RINEX)

```bash
docker run --rm -it -v "$PWD:/data" --entrypoint bash rtkc/ginan:4.1.4
cd /ginan/exampleConfigs && (cd data && ./getData.sh) && (cd products && ./getProducts.sh)
pea --config ppp_example.yaml
```

puis une copie de `ppp_example.yaml` pointée sur les RINEX archivés par le hub
(`archive`, 3.04 ou 4.02) et les produits IGS finaux du jour. Comparer avec `gnss-ppp post`.

## Mode réseau sur le serveur du hub (étape 2)

Le hub fournit tout ce qui dépend du réseau ; Ginan ne parle au hub que par NTRIP.

| Fichier | Rôle |
| --- | --- |
| `reseau.yaml` | partie fixe : produits, modèles, estimation des horloges et des biais, MongoDB, sorties |
| `stations.yaml` | écrit par le hub (`gnss-ssr`, dossier `HUB_GINAN_DIR`) : flux du caster, bases données à Ginan (identifiant de 4 caractères gardé, antenne réelle, ARP en ITRF2020 tiré de la référence validée), flux SSR publié |
| `secret.yaml` | écrit par le hub (0600) : compte `ginan` de la source sur le caster du hub |
| `lanceur.sh` | tables fixes (`produits.sh`), attente des deux fichiers du hub, puis `pea --config reseau.yaml stations.yaml secret.yaml` |
| `produits.sh` | tables du préréglage « real-time » de Ginan (métadonnées des satellites, lacets, GPT2, IGRF, marée polaire), sans compte |
| `verifier-config.py` | contrôle des clés contre l'analyseur de Ginan (sources lues comme du texte) |

**MongoDB est obligatoire pour publier.** Dans Ginan 4.1.4, le filtre écrit les « précurseurs »
des corrections dans MongoDB et l'émetteur NTRIP les y relit (`ntripBroadcast.cpp` →
`mongoReadOrbClk`, `mongoReadCodeBias`, `mongoReadPhaseBias`). Un `pea` construit sans MongoDB a
des fonctions vides à la place : il calcule, mais le flux publié reste vide. D'où le service
`ginan-mongo` (MongoDB 7, sans port publié) et le `Dockerfile` ci-dessus, construit avec le pilote
mongo-cxx comme l'image officielle.

Mise en route, sur le serveur :

1. Hub : Réseau › SSR et PPP › Ginan, allumer ; choisir le point de montage (`GINAN0` par défaut) et les
   orbites de départ (sortie combinée du hub par défaut). Donner les bases une à une (tiroir de la
   base → « Ginan ») : il faut l'antenne réelle et une position de référence ; une base qui ne les
   a pas est écartée, avec la raison, dans la carte Ginan.
2. Le programme est posé par `deploy/serveur-ginan.sh` à l'installation et aux mises à jour (x86-64, 16 Go de
   mémoire, 30 Go libres ; image officielle `gnssanalysis/ginan:v4.1.4`). `HUB_GINAN` dans `.env` : `off` le
   refuse, `on` l'installe aussi avec moins de mémoire ; arm64 : avec `GINAN_IMAGE=rtkc/ginan:4.1.4` construite
   ici. `lanceur.sh` le garde au repos, base comprise, tant que Ginan est éteint dans le hub.
3. Lecture seule d'abord : `GINAN_DRY_RUN=1 docker compose --profile ginan up ginan` (`pea --dry-run`), et
   `python3 tiers/ginan/verifier-config.py --ginan-src <sources de Ginan> tiers/ginan/reseau.yaml`
   avec le `stations.yaml` du volume `ginan-config`.
4. Suivre `docker compose --profile ginan logs -f ginan` et le flux :
   `docker compose exec ssr gnss-sim rover caster 2101 GINAN0 46 2 30`.
5. Contrôler le flux : la source SSR « ginan » est déclarée désactivée et de **poids 0**. Activée
   ainsi, elle est **comparée** au combiné sans y entrer (décalage d'horloge par constellation,
   écarts radial, le long de la trace, transverse et d'horloge dans « Sources SSR ») ; un poids
   > 0 la mêle. Si Ginan part des orbites combinées, la garder à 0 (sinon orbites comptées deux
   fois, signalé dans la carte Ginan) : `GINAN0` sert alors aux rovers directement.

Charge océanique : les BLQ de Geoscience Australia ne portent que des stations IGS ; pour nos
bases, demander les coefficients au service d'Onsala, les déposer dans le volume
`ginan-products` (`tables/`), les déclarer dans `reseau.yaml` et passer `otl: true`.

## Ce qu'il ne faut pas faire

- Faire tourner le mode réseau de Ginan à côté du hub sans limite de ressources : le service
  `ginan` est borné (`GINAN_CPUS`, `GINAN_MEMORY`, 4 cœurs et 8 Go par défaut), `ginan-mongo` à
  1 cœur et 1 Go.
- Prendre une coordonnée Ginan comme référence d'une base sans le levé et le contrôle du hub.

## Contribution amont

`upstream/0001-linux-arm64.patch` : prise en charge de Linux arm64 dans Ginan lui-même
(préréglages CMake `linux-arm64-release` / `-debug`, tâches natives `ubuntu-24.04-arm` dans la
CI GitHub pour `pea` et GinanUI, README, CHANGELOG), sans changement de source : les 466 unités
de compilation passent `aarch64-linux-gnu-g++ 13 -fsyntax-only` contre la glibc AArch64.
`upstream/0002-ci-pin-cmake.patch` : second commit (`980df1d`), épingle CMake 3.31 pour vcpkg sur
les tâches `ubuntu-latest` (mécanisme `pin-cmake` déjà présent pour macOS x64), car l'image
Ubuntu 26.04 livre CMake 4.4.5 sous lequel le port `mongo-c-driver` 1.30.6 ne se configure plus.
`upstream/PR.md` : description de la demande de fusion, ouverte le 4 novembre 2026 :
<https://github.com/GeoscienceAustralia/ginan/pull/207>. Pour la préparer à la main :

```bash
git clone https://github.com/<compte>/ginan.git && cd ginan   # votre fourche
git checkout -b linux-arm64 && git am ../rtkc-hub/tiers/ginan/upstream/000*.patch
git push -u origin linux-arm64
# puis « Compare & pull request » vers GeoscienceAustralia/ginan:main avec upstream/PR.md
```

Suite attendue : sur un premier apport, GitHub n'exécute la CI amont qu'après l'accord d'un
mainteneur (exécution n° 46 « Action required » au 4/11). En attendant, la CI de la fourche a été
déclenchée en poussant la branche sous le nom `develop` (la liste des workflows d'une duplication
fraîche n'est pas indexée, « Exécuter le workflow » n'apparaît pas) :
**« Build Linux ARM64 » réussie en 20 min 55 s sur `ubuntu-24.04-arm`**, artefact
`ginan-linux-arm64` (30,6 Mo). La tâche « Build
Linux x64 » existante a échoué au même moment à « Install vcpkg dependencies » : `ubuntu-latest`
est devenu Ubuntu 26.04 le 19/10/2026 (CMake 4.4.5, port vcpkg `mongo-c-driver` 1.30.6 qui ne se
configure plus) et aucune exécution amont n'a eu lieu depuis ; sans rapport avec le changement (la
tâche arm64 épingle `ubuntu-24.04-arm`). Le second commit (`980df1d`, épinglage de CMake 3.31 pour
vcpkg) a été vérifié par l'exécution n° 2 de la fourche : **Linux x64 de nouveau vert** (artefact
`ginan-linux-x64` 32,3 Mo), arm64 et macOS arm64 verts. Les remarques des mainteneurs se
traitent en poussant de nouveaux commits sur la même branche de la fourche.

## Contrôleur et secours opt-in

`python3 deploy/failover/ginan_install.py provision /chemin/prive` crée un
journal neuf. `serve /chemin/prive --adapter MODULE` assemble le contrôleur,
le moniteur des deux workers et la porte de publication. Le module de site
fournit `ginan_options()` avec les identités, le déploiement, la porte, les
collecteurs de santé et la qualification indépendante des produits.
`--start WORKER CONFIG_SHA PRODUCTS_SHA` demande le démarrage initial d’un
worker préparé. Un redémarrage avec une génération active exige une
réconciliation. Le banc local tue un worker factice et démarre son secours
à froid. L’autorité réelle, les flux et les données du site restent à raccorder.

`ginan_site.prepare_pair` prépare les deux générations adjacentes avec
la même configuration logique et le même manifeste de produits. Un échec
partiel laisse les préparations sous contrôle de leurs journaux pour inspection.
`SiteAuthority` combine le statut du Hub local, la génération attendue et
une preuve distincte d’exclusivité fournie par le site. Les callbacks doivent
être bornés et provenir du contrôleur local et de l’adaptateur d’installation.
Le banc utilise des fichiers fictifs et une autorité simulée.
