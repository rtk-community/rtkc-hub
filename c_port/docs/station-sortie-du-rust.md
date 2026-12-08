# Sortie du Rust de la Station : inventaire (étape 0)

Demande du propriétaire : « une fois fait tu vire le rust au fur et à mesure par du c23 », « le rust
doit disparaitre ». Règle qui s'applique (AGENTS.md § 1) : **le Rust reste la référence pendant la
migration** et sert d'oracle aux preuves de parité ; un module Rust ne sort de `main` que par une PR
à part, **quand son remplaçant C23 est en production** ; le propriétaire seul décide de la fusion.
Ce document liste tout ce qui dépend encore de `crates/station-core` et `crates/station` et prépare
la sortie en quatre branches empilées, chacune prouvée, aucune fusionnée :

| Étape | Branche | Contenu |
| --- | --- | --- |
| 0 | `travail/sans-rust-station-0-inventaire` | ce document |
| 1 | `travail/sans-rust-station-1-autonome` | la Station C se construit et s'essaie sans `crates/station*` ; instantané de parité ; `bibliotheques.json` sans cargo |
| 2 | `travail/sans-rust-station-2-paquet` | paquet, image et CI de publication sur la Station C seule |
| 3 | `travail/sans-rust-station-3-crates` | retrait de `crates/station*` du workspace et du dépôt |
| 4 | `travail/sans-rust-station-4-bancs` | bancs de la Station figés (C seul jugé contre les relevés du Rust), état des oracles et des chaînes complètes, ce qui bloque encore le retrait |

Relevé fait le 16/12/2026 sur `origin/main` (`45a45ff5d`), en lisant le dépôt (`grep` de
`crates/station`, `station-core`, `station_core`, `-p rtkc-station`, des noms des programmes
Rust). Salle blanche respectée : ni `caster/` ni `c_port/caster/` lus.

## Ce qu'il faut retenir

- **Aucune crate n'est « à la Station seule »** : `pairing-protocol`, `horodate`, `gnss-codec`,
  `gnss-engine` et `ntrip` servent aussi au hub, au rover, aux oracles du hub ou au fuzzing. Seules
  `crates/station-core` et `crates/station` sortent. `crates/charte` n'est pas une crate Cargo
  (feuille de style et polices communes) et reste.
- **Quatre autres produits dépendent encore de `station-core` par Cargo** ; c'est la **condition
  d'arrêt de l'étape 3** (tableau « Autres crates » plus bas) :
  1. le **rover** : `espace-rover/rover-core` (`station_core::backoff` et
     `station_core::config::Secret`, dans `source.rs`, `hub.rs`, `config.rs`, `corrections.rs`) ;
  2. l'**oracle du rover C** : `c_port/oracle-rover` (`station_core::backoff`, `services.rs`) ;
  3. le **fuzzing Rust** : `fuzz/` (`fuzz_targets/localcaster_request.rs`,
     `station_core::localcaster::parse_request`) ;
  4. les **essais du hub Rust** : `crates/hub` en dépendance d'essai
     (`tests/liaison_station.rs`, le vrai client de la Station contre le hub).
- **Le binaire Rust de la Station sert encore d'oracle hors de la Station** : les preuves des chaînes
  complètes du hub C (`make -C c/rtkc-hub verif-station-autonome`, `verif-station-chaine`,
  `verif-chaine-corrections` ; tâche « Chaînes complètes » de `c23-preuves.yml`) lancent la
  Station Rust du côté Rust de la comparaison.
- **La Station C lit à la construction des fichiers qui sont dans `crates/station-core`** :
  l'ancienne interface (`src/ui/`, 16 fichiers, embarqués par `gen_ui.py`) et `Cargo.lock` (pour
  `bibliotheques.json`). Ce ne sont pas du Rust ; ils restent où ils sont jusqu'à l'étape 3.
- **Le paquet de la Station C existe déjà** (`c_port/station-paquet/construire.sh`, construit par la
  tâche `build-c` de `release-station.yml`) ; mais ce que télécharge `install.sh`
  (`rtkc-station-<v>-<cible>.tar.gz`) est encore le paquet **Rust** de la tâche `build`, et la
  cible `armv7` (Raspberry Pi 32 bits) n'existe qu'en Rust.
- **Les essais de parité vivent du Rust** : 9 oracles Rust et 8 bancs qui lancent la Station Rust à
  côté de la C. Sans le Rust, ils ne peuvent plus tourner : leur dernier résultat entre dans un
  instantané (étape 1) ; les contrôles propres au C (`run_c_specific` de chaque essai, antennes,
  fuzz) continuent.

## 1. Construction et essais de la Station C

| Élément | Dépend de `crates/station*` par | Remplaçant C23 | Preuve qui le couvre | Sort à l'étape |
| --- | --- | --- | --- | --- |
| Oracles de parité `c_port/oracle-station`, `-reseau`, `-rinex`, `-chaines`, `-diag`, `-miseenroute`, `-appairage`, `-cli`, `-majour` | dépendance Cargo `station-core` (et `rtkc-station` pour certains) ; recopies de fonctions privées (`copie_*.rs`) | aucun : ce sont les preuves | `make test-station` (corpus → `test_station*`) | 1 (garde : sans le Rust, refus clair) ; 3 (retrait des 9 dossiers, après l'instantané) |
| Bancs Rust contre C sur 127.0.0.1 : `station-reseau/banc/api.py`, `alertes.py`, `hub.py`, `station-appairage`, `-chaines`, `-cli`, `-diag`, `-miseenroute`, `-majour` | Station Rust de référence construite par `cargo build -p rtkc-station` (`station-rust-*`, racine `ST16RUST`) | aucun : ce sont les preuves | `make banc-station-*`, et `normes-`, `asan-`, `valgrind-station-*` qui les rejouent | 1 (garde) ; 3 |
| `make normes-station`, `asan-station`, `valgrind-station` | dépendent du corpus de l'oracle et de la Station Rust (cibles `corpus-*`, `station-rust-*`) | les mêmes cibles, en **C seul** quand le Rust est absent : compilation gcc-14 et clang-18 `-Werror`, contrôles propres au C de chaque programme d'essai, antennes, essai de bout en bout du programme sur 127.0.0.1 | `make normes`, `make valgrind` sur une copie sans `crates/station*` | 1 |
| Contrôles propres au C (`run_c_specific` de `tests/harness.c`, fichiers `c_*.c` de chaque module) | ne tournent qu'après la lecture d'un corpus | option `--c-seul` du programme d'essai | idem | 1 |
| `c_port/station-antennes` | aucune dépendance au Rust (référence Python `tools/antennes_igs.py`) | — | `make test-station-antennes` | — |
| `station-reseau/gen_ui.py` (ancienne interface) | copie `crates/station-core/src/ui/*` (16 fichiers) dans `st_ui_data.c` ; règle de `reseau.mk`, `antennes.mk`, `diag.mk`, `majour.mk`, `miseenroute.mk`, `cli.mk` (fuzz) | **reste** tant que les pages Vigie de la Station ne sont pas faites (chantier d'un autre agent) ; les fichiers de l'interface sont des données, pas du Rust : ils passent dans `c_port/station-reseau/ui-ancienne/` à l'étape 3 (sans changer un octet), la construction cherche les deux emplacements dès l'étape 1 | `test_station_reseau` (`c_vigie.c`, routes de l'interface), banc `api.py` | 3 (déplacement) ; retrait seulement avec les pages Vigie |
| `bibliotheques.json` (page « À propos ») | calculé par `gen_ui.py` depuis le graphe de `Cargo.lock` de `rtkc-station` et les licences du registre Cargo local : il liste **les crates Rust**, pas ce que lie la Station C | liste des **bibliothèques C réellement liées** (`-l` de la ligne de liens), version lue dans leur `.pc`, licence lue dans le dépôt (`c_port/station-reseau/bibliotheques-c.tsv`), contrôlée contre l'exécutable | essai de cohérence (`readelf -d` / ligne de liens) | 1 |
| `c_port/Makefile` : `STATION_RUST` (version de Rust des oracles) | `scripts/separation-station/depot/rust-toolchain.toml` | évaluée seulement par les cibles Rust (déjà le cas) | — | 3 (les cibles disparaissent) |
| Recopies `copie_config_file.rs`, `copie_rinex.rs`, `copie_archive_dir.rs`, `copie_records.rs` (`oracle-station`), `rj.rs`, `build.rs` (`oracle-station-majour`) | fonctions privées de `station-core` recopiées pour l'oracle | aucun | — | 3, avec les oracles |
| Écarts voulus déjà documentés avec l'oracle | `docs/migration-c/ecarts-station-tout-pro.md` (T1 à T8, « tout est pro ») | le C est la référence de ces points | interrupteur d'essai `st_mode_herite_set` | — |

## 2. Paquet et installation

| Élément | Dépend du Rust par | Remplaçant C23 | Preuve | Sort à l'étape |
| --- | --- | --- | --- | --- |
| `c_port/station-paquet/construire.sh` | rien (C seul, statique musl, clang 18 contre une racine Alpine) ; nom `rtkc-station-c-<v>-<cible>` | devient **le** paquet, sous le nom que lit `install.sh` (`rtkc-station-<v>-<cible>.tar.gz`) | construction locale aarch64 et x86_64 ; `file` (statique) | 2 |
| Cible `armv7-unknown-linux-musleabihf` (Pi 32 bits, routeurs ARM) | publiée seulement par la tâche Rust | `construire.sh armv7` (racine Alpine `armv7`) | construction locale, `file` | 2 |
| `deploy/station/install.sh` | télécharge le paquet Rust ; `--from-source` lance `rustup` puis `cargo build -p rtkc-station` | paquet C ; `--from-source` construit la Station C (`make -C c_port …/rtkc-station`, dépendances par apt) | `bash -n`, essais de `deploy/station/test-*.py` | 2 |
| `deploy/station/mettre-a-jour.sh` (dans le paquet Rust) | paquet Rust | `c_port/station-paquet/mettre-a-jour.sh` (déjà dans le paquet C) | `station-paquet/banc/unique.sh`, `bascule.sh` | 2 |
| `deploy/docker/station.Dockerfile` (image de la Station, cibles `station` et `master`) et `deploy/station/conteneur/build-image.sh` | `FROM rust`, `cargo build -p rtkc-station` | image construite depuis `c_port` (programme C, même nom `/usr/local/bin/rtkc-station`, copie `rtkc-station-master`) | construction locale si Docker est disponible | 2 |
| `deploy/station/rtkc-station.service`, `station-launcher.sh`, `station.example.toml`, `enrollment-*` | aucun (lancent un programme par son nom) | — | `deploy/station/test-station-launcher.sh` | — |
| `deploy/station/test-station-launcher.sh`, `repetition-reprise-rtkbase.sh` | `target/debug/rtkc-station(-master)` | programme C | — | 2 |
| `station-paquet/banc/unique.sh`, `bascule.sh` | programmes **Rust** d'origine : c'est l'ancienne Station que l'on met à jour | le Rust publié (`station-v*`) quand il n'est plus dans le dépôt | banc lui-même | 3 (source des anciens programmes) |

## 3. CI (`.github/workflows`)

| Workflow | Ce qui touche à la Station Rust | Remplaçant | Étape |
| --- | --- | --- | --- |
| `release-station.yml`, tâche `build` | `cargo zigbuild -p rtkc-station` (trois cibles) ; déclenché par `crates/station*/**`, `Cargo.lock` | tâche `build-c` seule, trois cibles (aarch64, armv7, x86_64), archives au nom de `install.sh` | 2 |
| `release-station.yml`, tâches `dev` et `publish` | attendent `build` et `build-c` | `build-c` seul | 2 |
| `securite-station.yml` (clippy macOS et Windows, chaque dimanche) | `cargo clippy -p station-core -p rtkc-station` | rien à remplacer (la Station C ne vise que Linux) ; retiré avec les crates | 3 |
| `c23-preuves.yml`, tâche `station-c` | `make test-station-reseau` (parité contre la Station Rust) | contrôles en C seul (`normes`, essais C) quand le Rust n'est plus là | 3 |
| `c23-preuves.yml`, tâche « Chaînes complètes » | `cargo build -p rtkc-station -p gnss-vrs` (côté Rust des chaînes) | dépend aussi du hub Rust (chantier du hub) ; les preuves passent dans l'instantané | 3 (avec le chantier du hub) |
| `caster-amont-informatif.yml` | `cargo build --bin backoffice --bin rtkc-station` | la Station C (`--station`) ; **fichier aussi visé par le chantier du hub** | 3 (après accord entre les deux chantiers) |
| `fuzz.yml` | cible `localcaster_request` sur `station_core::localcaster` | la cible C équivalente existe (`fz_chaines`, `st_lcaster.c`) | 3 (condition d'arrêt : `fuzz/` dépend de `station-core`) |
| `android.yml` | déclenché par `crates/station-core/**` (le rover en dépend) | — | 3 (condition d'arrêt : rover) |
| `ci.yml`, tâche `rust` | `cargo fmt/clippy/test --all` compile `crates/station*` | inchangé (le workspace n'a plus la Station à l'étape 3) | 3 |
| `c23-clang-recent.yml` (`.github/c23-projets.txt`) | construit `station-reseau`, donc `gen_ui.py` lit `crates/station-core/src/ui` | même liste, l'interface lue au nouvel emplacement | 1 (deux emplacements), 3 |
| `export-public.yml` | `scripts/separation-station/**` | — | 3 (relu, pas forcément changé) |
| `images.yml` (nuit, arm64) | **ne construit pas d'image de la Station** | — | — |

## 4. Workspace

| Élément | État | Étape |
| --- | --- | --- |
| `Cargo.toml` (`members`) | contient `crates/station-core` et `crates/station` | 3 |
| `Cargo.lock` | dépendances propres à la Station (`tokio-serial`, `toml_edit`, `lettre`, `age`, `tar`, `semver`, `qrcode`…) | 3, mis à jour par `cargo` lui-même |
| `deny.toml` | exceptions de licences peut-être propres à la Station | 3 (relu, rien retiré sans preuve) |
| `scripts/separation-station/` (export du dépôt Station, variante « oracle ») | porte la Station Rust dans `oracle/` du dépôt exporté | 3 (relu avec le propriétaire : le dépôt Station garde-t-il son oracle ?) |

## 5. Autres crates et outils qui utilisent la Station Rust

| Utilisateur | Lien | Conséquence |
| --- | --- | --- |
| `espace-rover/rover-core` | dépendance Cargo `station-core` : `backoff::{classify, jitter, Backoff, Cause, STABLE_AFTER}`, `config::Secret` | **bloque l'étape 3** : il faut d'abord donner au rover sa propre copie de ces deux modules (code Rust du rover, hors de ce chantier : « aucune fonction Rust ajoutée ») ou retirer le rover Rust (port C du rover, `c_port/rover`, qui a déjà `rv_backoff`) |
| `c_port/oracle-rover` | dépendance Cargo `station-core` (`backoff`) | même condition : l'oracle du rover C prend le backoff du rover Rust quand il l'aura |
| `fuzz/` (Rust) | dépendance Cargo `station-core`, cible `localcaster_request` | **bloque l'étape 3** : retirer la cible demande une décision (la cible C `fz_chaines` couvre `st_lcaster.c`) |
| `crates/hub` (essais) | dépendance d'essai `station-core`, `tests/liaison_station.rs` (environ 2 400 lignes) | **bloque l'étape 3** tant que le hub Rust existe ; sort avec le hub Rust (chantier du hub) ou devient un essai hub C ↔ Station C |
| `c/rtkc-hub` : `verif-station-autonome`, `verif-station-chaine`, `verif-chaine-corrections` | `STATION_RUST` : la Station Rust du côté Rust de la comparaison | preuves de parité : résultat gardé dans l'instantané ; chantier du hub |
| `c/rtkc-hub/tools/verif_cadre.py`, `banc_nuit.py` | lisent `crates/station-core/src/pairing.rs`, `hub.rs` | chantier du hub ; à réécrire contre la Station C |
| `scripts/test-station-*.cjs`, `scripts/i18n-extract.mjs`, `tools/antennes_igs.py`, `scripts/capacite/charge.py` | lisent `crates/station-core/src/ui` | nouvel emplacement de l'interface (étape 3) |
| `scripts/station-essai.sh`, `scripts/pannes/p09-mise-a-jour-coupee.sh`, `scripts/e2e.sh`, `scripts/test-signed-manual-update.sh` | `cargo build -p rtkc-station` | programme C (étape 3) |
| `tools/export-public/*.tsv` | chemins `crates/station-core/` | lignes retirées à l'étape 3 |

## 6. Documentation et guides d'installation

| Document | Ce qui renvoie au Rust | Étape |
| --- | --- | --- |
| `docs/station/INSTALLATION.md` | `--from-source` : « Rust installé par rustup si absent ; 20 à 40 min sur un Pi » | 2 |
| `docs/guides/installer-station.md` | `--from-source` | 2 |
| `docs/contrat-api/17-mises-a-jour.md` | `deploy/docker/station.Dockerfile` (image Rust) | 2 |
| `README.md` | tableau des dossiers (`crates/station-core`, `crates/station`) ; `cargo test` « station » | 3 |
| `AGENTS.md` § 1 | « la Station est écrite en Rust de zéro » ; tableau des produits | 3, **décision du propriétaire** (AGENTS.md n'est changé que par lui) |
| `docs/migration-c/inventaire-station.md`, `docs/publication/separation-station.md`, `c_port/README.md` | citent les fichiers Rust comme origine du port | gardés tels quels (historique) |

## Essais Rust de la Station

416 essais (`#[test]`, `#[tokio::test]`) dans 71 fichiers de `crates/station` et
`crates/station-core` (61 073 lignes de Rust). Ils ne partent pas sans trace : la liste et leur
résultat au dernier passage entrent dans l'instantané de l'étape 1 ; ceux qui vérifient un
comportement que le C a aussi sont couverts par le corpus de parité (même entrée, même sortie, au
bit près) ; les autres sont nommés dans l'instantané avec leur raison.

## Ce qui demande une décision du propriétaire

1. **Le rover Rust** (`espace-rover/rover-core`) dépend de `station-core` : soit on lui donne sa
   propre copie de `backoff` et `Secret` (code Rust ajouté au rover, ce que ce chantier n'a pas le
   droit de faire), soit le rover Rust sort d'abord (port C du rover). Tant que rien n'est décidé,
   l'étape 3 ne peut pas se faire.
2. **Le fuzzing Rust** (`fuzz/`) : retirer la cible `localcaster_request` (la cible C couvre le même
   code C), ou attendre.
3. **Les essais `liaison_station.rs` du hub Rust** : ils partent avec le hub Rust (chantier voisin).
4. **La cible armv7** : la publier en C (Alpine `armv7`, non essayée sur un vrai Pi 32 bits) ou la
   retirer de `install.sh`.
5. **L'ancienne interface** reste servie jusqu'aux pages Vigie de la Station ; son retrait est une
   décision à part.

## Étape 1 : la Station C se construit et s'essaie sans `crates/station*`

Branche `travail/sans-rust-station-1-autonome` (empilée sur l'étape 0). Aucune ligne de Rust
ajoutée ni changée ; la Station Rust reste la référence tant qu'elle est là.

- **Détection** (`c_port/station/station.mk`) : `ST_RUST_LA` vaut le `Cargo.toml` de
  `crates/station-core` s'il existe. Quand il est là, rien ne change : `make normes-station`,
  `asan-station`, `valgrind-station`, `test-station` lancent la parité comme avant (les cibles du
  socle s'appellent maintenant `*-station-socle`).
- **Sans la Station Rust**, ces quatre cibles passent aux contrôles en **C seul**
  (`c_port/station/sans-rust.mk`) : toute la Station construite (gcc-14 puis clang 18, `-std=c23
  -Werror` pour `normes`), chaque programme d'essai lancé avec la nouvelle option `--c-seul` de
  `tests/harness.c` (contrôles propres au C, sans corpus ; le programme écrit « parité : NON
  VÉRIFIÉE » et ne réussit que si des contrôles ont tourné sans échec), `bibliotheques.json` relu
  contre l'exécutable (`readelf -d`), la copie `rtkc-station-master` comparée octet pour octet,
  puis l'essai de bout en bout `station-reseau/banc/seul.py` (exécutable C sur 127.0.0.1 :
  interface, API, garde Host et Origin, création du mot de passe, session, arrêt propre sur
  SIGTERM). Sous `asan-station-c` et `valgrind-station-c`, les programmes d'essai et l'exécutable
  tournent sous les sanitiseurs ou valgrind. Les antennes, sans Rust de toute façon, restent
  branchées comme avant.
- **Les cibles de parité refusent sans le Rust, en le disant** : `oracle-station*` et
  `station-rust-*` commencent par `ST_RUST_GARDE`, qui écrit « PARITÉ NON LANCÉE : Station Rust de
  référence absente », renvoie à l'instantané et sort en erreur ; tout ce qui en dépend (corpus,
  bancs, `test-station-<module>`) échoue donc aussi. Jamais de réussite silencieuse.
- **Instantané de parité** : `c_port/tools/station_instantane.sh` lance chaque `test-station-<module>`
  contre l'oracle, garde le journal, la taille et l'empreinte SHA-256 de chaque corpus ; le résultat
  est dans `c_port/docs/station-parite-instantane.md`.
- **Preuve** : `c_port/station/essai_sans_rust.sh` copie un commit hors du dépôt, retire
  `crates/station` et `crates/station-core`, pose l'ancienne interface à l'emplacement de l'étape 3
  (`c_port/station-reseau/ui-ancienne`, octet pour octet), vérifie que les cibles de parité refusent
  en le disant, puis lance `normes-station` et `valgrind-station` (et d'autres cibles sur demande).

### `bibliotheques.json` sans cargo

`gen_ui.py` calculait la liste de la page « À propos » depuis le graphe de `Cargo.lock` de la Station
Rust : la Station C annonçait donc **des crates Rust qu'elle ne contient pas** (une centaine), et
aucune des bibliothèques C qu'elle lie. Désormais `station-reseau/ui_construire.py` :

1. lit les options `-l…` de la vraie ligne de liens de l'exécutable (`SRLIBS`, `-lpthread`,
   `LDLIBS`) ;
2. refuse toute option absente de `station-reseau/bibliotheques-c.tsv`, qui donne pour chacune le
   nom affiché, la licence (SPDX) et l'endroit où elle a été relue ;
3. lit la version dans le fichier pkg-config de la bibliothèque (sous la racine système du
   compilateur pour le paquet statique, sinon par `pkg-config`), celle de musl dans la base apk de
   la racine Alpine, celle de la glibc par `getconf` ;
4. ajoute la bibliothèque C du système (musl pour le paquet statique, glibc sinon).

L'essai `bibliotheques` de `make test-station-c` compare la liste à ce que l'exécutable charge
(`readelf -d`) : il a trouvé que **Jansson était sur la ligne de liens sans qu'aucune source de la
Station ne l'appelle** ; `-ljansson` est retiré de `SRLIBS` (rien d'autre ne change : l'éditeur de
liens l'écartait déjà). Liste servie sur la machine de travail (Ubuntu 24.04) : GNU C Library 2.39
(LGPL-2.1-or-later), libevent 2.1.12-stable (BSD-3-Clause), OpenSSL 3.0.13 (Apache-2.0), zlib 1.3
(Zlib).

C'est un **écart voulu avec le Rust** : le banc `station-reseau/banc/api.py` compare toujours le
statut et les en-têtes de `/ui/bibliotheques.json`, et vérifie le corps C pour lui-même (liste de
`[nom, version, licence]`, licence toujours donnée) au lieu de le comparer à la liste des crates.

`scripts/separation-station/espace_rust.py apropos` (export du dépôt Station) compare encore la
liste tirée de `Cargo.lock` par `gen_ui.py` : il reste juste tant que le Rust est là, mais ne dit
plus rien de ce que sert la Station C ; à retirer à l'étape 3.

### `gen_ui.py` : comment il pourra se passer de `crates/station-core` (proposition)

`gen_ui.py` est tenu par le chantier des pages Vigie de la Station : **il n'est pas modifié ici**.
Pour qu'il ne dépende plus de `crates/station-core`, `ui_construire.py` lui donne une **racine
d'emprunt** : un dossier de liens vers chaque entrée de la vraie racine, sauf
`crates/station-core/src/ui` (lien vers l'interface où qu'elle soit, `SRUI_DIR` de `station.mk`) et
sauf `Cargo.lock` (absent : la liste des bibliothèques est remplacée ensuite). Le C produit est
identique, octet pour octet, à celui de `gen_ui.py` lancé sur le vrai dépôt, sauf
`bibliotheques.json` (vérifié le 16/12/2026 : 21 tableaux, un seul différent).

Proposé au chantier Vigie, pour quand il voudra s'en passer :

1. un argument `--ui <dossier>` (l'interface) et un argument `--bibliotheques <fichier.json>` (la
   liste déjà calculée) à `gen_ui.py`, à la place de `RACINE/crates/station-core/src/ui` et du
   calcul tiré de `Cargo.lock` ; `ui_construire.py` n'aurait plus qu'à calculer la liste ;
2. retirer de `gen_ui.py` `lire_lock`, `licence`, `autre_systeme` et `bibliotheques` (copie de
   `build.rs`) ;
3. le jour où les pages Vigie de la Station remplacent l'ancienne interface, retirer
   `ui-ancienne/`, `ui_unique.py` et les entrées correspondantes de `FICHIERS`.

## Étape 2 : paquet, image et CI de publication sur la Station C

Branche `travail/sans-rust-station-2-paquet` (empilée sur l'étape 1). Seuls les fichiers de la
Station sont touchés ; les workflows des autres produits ne le sont pas.

| Élément | Avant | Après |
| --- | --- | --- |
| `release-station.yml` | tâche `build` (Station Rust, `cargo zigbuild`, trois cibles) **et** tâche `build-c` ; `dev` et `publish` attendaient les deux | tâche `build-c` seule (aarch64 sur une PR ; aarch64 et x86_64 sur une étiquette ou à la main) ; déclencheurs : `c_port/…`, `deploy/station/**`, `deploy/rtkbase-54/**`, l'ancienne interface et la charte (embarquées) ; plus `crates/station*`, `crates/ntrip`, `crates/gnss-*` ni `Cargo.lock` |
| `c_port/station-paquet/construire.sh` | paquets `aarch64`, `x86_64` ; racine Alpine avec Jansson | mêmes paquets, même nom (`rtkc-station-c-<v>-<cible>.tar.gz`, celui des fiches de la station d'essai) ; Jansson retiré de la racine ; `CONSTRUCTION` donne la liste « À propos » lue dans le programme ; `armv7` refusé avec sa raison |
| `deploy/station/install.sh` | téléchargeait `rtkc-station-<v>-<cible>.tar.gz` (Rust) ; `--from-source` installait Rust par rustup puis `cargo build` | télécharge `rtkc-station-c-<v>-<cible>.tar.gz`, et l'ancien nom seulement pour une version publiée avant (empreinte vérifiée de la même façon) ; `--from-source` construit la Station C (`make -C c_port`, gcc 14 ou clang 18 ; outils proposés par apt, refus clair sans compilateur C23) |
| `deploy/rtkbase-54/essai-station-essai.sh` | archive Rust | archive C d'abord, ancien nom ensuite (script seulement : **rien n'est lancé sur la station d'essai**) |
| `deploy/docker/station.Dockerfile` | `FROM rust`, `cargo build -p rtkc-station` | construction de la Station C avec gcc 14 de Debian 13 (`-Werror`), programme lié à la glibc comme avant (« -gnu ») ; bibliothèques libevent, OpenSSL et zlib dans l'image ; cibles `station` et `master` gardées (même programme) |
| `deploy/station/test-station-launcher.sh` | garde du lanceur : Station Rust (`target/debug`) | Station C (`c_port/build-station17/c-seul/rtkc-station`, ou `STATION_TEST_GUARD`) |
| `docs/station/INSTALLATION.md`, `docs/guides/installer-station.md`, contrat 17 | Rust, rustup, 20 à 40 min | Station C, outils de construction, `armv7` absent |

**`armv7` (Raspberry Pi 32 bits, routeurs ARM 32 bits)** : la Station C ne se construit pas pour une
cible 32 bits : la lecture TOML (`include/station/st_toml.h`, `station/src/st_toml.c`, `st_rs.c`,
`st_config.c`, `st_settings.c`, une vingtaine d'emplois) se sert d'entiers de 128 bits
(`__int128`), que clang refuse sur `armv7` (essai du 16/12/2026 contre une racine Alpine `armv7`).
Le paquet Rust `armv7` n'est donc plus remplacé : **décision du propriétaire** (porter ces calculs
sur 64 bits, avec la parité refaite, ou abandonner les Pi 32 bits). **Remplacé par l'étape 2 bis** : `armv7` est
rétabli (aucune plateforme n'est retirée sans décision).

## Étape 2 bis : armv7 rétabli, fuzz du caster local, essais du hub avec la Station C

Branche `travail/sans-rust-station-2b-suites` (empilée sur l'étape 2), 16/12/2026.

### armv7 (Raspberry Pi 32 bits)

- **Plus de `__int128`** : `include/station/st_u128.h` donne un entier de 128 bits fait de deux
  entiers de 64 bits, avec les seules opérations utiles (comparaison, produit 64 × 64, produit et
  somme avec détection de dépassement à la manière de `ckd_mul`/`ckd_add`, décalages, soustraction,
  division par un entier de 32 bits, conversion en `double` arrondie au plus près, pair en cas
  d'égalité). Il remplace `unsigned __int128` dans `st_toml.h`, `st_toml.c` (lecture des entiers,
  conversions i64, u64, f64), `st_config.c`, `st_rs.c` (`Duration::from_secs_f64`) et
  `st_settings.c` (instant des copies de réglages en nanosecondes).
- Deux autres arrêts de la construction 32 bits corrigés sans changer le calcul : la limite de
  lecture `1 << 40` de `st_etats.c` (`SIZE_MAX` en 32 bits) et une comparaison toujours vraie de
  `engine/src/cp_rng.c` (`-Wtype-limits` de gcc) ; `station-reseau/tests/c_reseau.c` déclare
  `_POSIX_C_SOURCE` (musl).
- `construire.sh armv7` construit le paquet `rtkc-station-c-<v>-armv7-unknown-linux-musleabihf`
  (racine Alpine `armv7`) ; `make armv7-station-c ARMV7_RACINE=…` construit toute la Station pour
  armv7 et lance les essais C et l'essai de bout en bout sous `qemu-arm` ; `release-station.yml`
  publie de nouveau armv7 (étiquette ou lancement manuel) et y rejoue cette cible.
- Essai dédié des bornes : `station/tests/c_u128.c` (i64 min et max, u64, i128, u128, 2^128 et
  au-delà en décimal, hexadécimal, octal et binaire, arrondis à égale distance en flottant,
  `Duration` à la plus grande fraction ; sur une machine 64 bits, chaque opération comparée à
  `unsigned __int128` sur un million de tirages à graine fixe). Une version volontairement fausse
  de la conversion en flottant (sans le bit « collant ») y est prise en défaut (3 échecs).

### Relevé : paquets musl et corpus de l'oracle (glibc)

Le corpus du socle (746 437 cas, oracle Rust sur x86_64 glibc) rejoué par le programme d'essai
**statique musl** donne des écarts, aussi bien sur x86_64 que sur armv7 : ils viennent de la
bibliothèque mathématique de musl (dernier chiffre de `sin`, `cos`, `atan2`… dans les calculs de
position), pas du port. Un programme Rust lié à musl (les anciens paquets Rust `*-musl`) les aurait
aussi. Sur armv7, s'y ajoutent les cas où l'oracle 64 bits écrit un `usize` au-delà de 2^32
(`cores` de `st_capacity_*`) : la Station Rust 32 bits écrirait la même chose que le C. Le paquet
aarch64 de la station d'essai est concerné de la même façon que celui de x86_64. **Suite** (branche
`travail/station-calculs-musl`) : cause mesurée fonction par fonction (`sin`, `cos`, `atan2`,
`hypot`, 1 ULP ; `strerror` pour `st_rinex_journal` ; `st_config_parse` calcule la position ECEF
depuis la latitude et la longitude), options comparées, et parité des paquets prouvée contre
l'oracle Rust construit pour musl : `c_port/docs/station-calculs-musl.md`.

### Cible fuzz C du caster local (`localcaster_request`)

`sc_lc_requete` (`station-chaines/fuzz/fz_chaines.c`, cible 6, graines
`station-chaines/fuzz/graines/sc_lc_requete/`) est l'équivalent C de la cible Rust
`fuzz/fuzz_targets/localcaster_request.rs` : l'en-tête reçu, s'il est de l'UTF-8 valide, copié à sa
taille exacte (sans zéro final, comme un `&str`), lu par `st_lc_parse_request` seul ; le chemin et
l'autorisation lus doivent être pris dans le texte. La cible Rust reste tant que `fuzz/` dépend de
`station-core`.

Dès ses premières secondes, elle a trouvé un **écart avec le Rust** : le C coupait le chemin et
l'autorisation au premier octet nul (`st_strndup`), alors qu'un `&str` de Rust les garde. Ainsi
« `GET /MP\0x` » était servi comme « `/MP` » (le Rust répond par la table des sources ou 404), et
une autorisation suivie d'un octet nul était acceptée (refusée par le Rust). Corrigé : le chemin et
l'autorisation gardent tous leurs octets (`path_len`, `authorization_len`), comparés sur toute leur
longueur (`st_lc_authorized_n`) ; contrôles propres au C `c_octets_nuls` (`station-chaines/tests/
c_chaines.c`) ; l'entrée trouvée est gardée en graine (`octets-nuls.bin`). Le corpus de l'oracle ne
contient pas d'octet nul : la parité `sc_lcaster` (6 000 cas) reste à 0 écart.

### Essais du hub qui lancent la Station

Variante « Station C seule » de `make -C c/rtkc-hub` (la variante Rust reste tant que la
crate existe) :

| Cible | Ce qui change |
| --- | --- |
| `verif-station-autonome-c` | la Station C des deux côtés (deux passages comparés) |
| `verif-station-chaine-c` | la Station C dans la pile Rust aussi (hub et rover Rust inchangés) |
| `verif-chaine-corrections-c` | la Station C dans la pile Rust aussi (gnss-vrs et rover Rust inchangés) |

Option `--station-c-seule` des trois pilotes (`--station-rust` n'est alors plus demandé) ; les trois
cibles sont aussi dans la tâche « Chaînes complètes » de `c23-preuves.yml`. `verif_station.py`
suit maintenant les écarts voulus « tout pro » (T1, T3, T6, T7 : vérifiés sur chaque Station C, puis
ramenés à la valeur du Rust pour comparer le reste quand un seul côté est la Station C) et masque
les durées regroupées sous `phases_ms` (fermeture des fichiers horaires), mesurées à l'horloge.

## Étape 4 : bancs figés, oracles, chaînes complètes

Branche `travail/sans-rust-station-4-bancs` (empilée sur `travail/station-calculs-musl`). Aucune
ligne de Rust ajoutée ni changée. Tout sur 127.0.0.1.

### Bancs de la Station figés (`make geler-bancs-station`, `make gel-bancs-station`)

Les bancs qui lançaient la Station Rust à côté de la Station C sont coupés en deux temps, sur le
modèle du banc figé du hub (`c/rtkc-hub/banc/banc.py`, classe `Juge`) par un module commun,
`c_port/tools/banc_gel.py`, chargé par chaque banc (sans `BANC_GEL`, rien ne change : Rust contre C
pas à pas, comme avant) :

- **geler** (`make geler-bancs-station`, Station Rust présente) : la **Station Rust seule** tient
  les deux places du banc ; chaque point de mesure (nom du point, numéro d'ordre) est écrit dans
  `c_port/station/gel-bancs/<module>-<banc>.json.gz` (JSON trié, gzip sans date). Le gel échoue et
  n'écrit rien au moindre écart entre les deux places. `tools/banc_gel_lisez.py` écrit ensuite
  `LISEZ-MOI.md` : commande, commit, date, version de rustc, SHA-256 du programme Rust, nombre de
  points et SHA-256 de chaque fichier.
- **gel** (`make gel-bancs-station`, **sans Rust**) : la **Station C seule** tient les deux places ;
  un point réussit si les deux places du C sont d'accord **et** si la valeur est celle que le Rust a
  donnée à la même place (ou à la place Rust, pour les points où le banc ajuste la place Rust ou
  compare à une constante). Un point de la référence jamais rejoué, un point en plus, un fichier
  absent ou dont la SHA-256 n'est pas celle du `LISEZ-MOI.md` : défaut, le banc échoue.
  `station-c-un` (donc `test-`, `normes-`, `asan-`, `valgrind-station-c`, et `test-station` sans
  le Rust) le lance après l'essai de bout en bout ; sous valgrind, la Station C y tourne sous
  valgrind (`STC_PREFIXE`).
- **Rust contre C** : inchangé (`make banc-station-<module>`), tant que le Rust est là.

**Même masquage aux deux temps et aux deux places** : valeurs propres au passage (ports tirés par
le banc, y compris collés à un mot dans le nom d'un point, dossier de travail, numéro du processus
écrit sur 7 chiffres, chemins des programmes, certificats PEM tirés par le banc), instants à moins
de 48 h du passage (ISO, entiers Unix en s ou ms, chemins des fichiers horaires « AAAAMMJJ/HH »).
**Machine fictive** : `c_port/station/machine_banc.c`, chargé par `LD_PRELOAD` aux deux temps et aux
deux places, rend un disque fixe (32 Gio à moitié plein) et une horloge « non synchronisée » : les
alertes de la Station (disque plein, horloge) et ce qui en découle (table SNMP, rapports au hub) ne
dépendent plus de la machine du banc. Le nom de la machine, la version du noyau, le nombre de cœurs,
la charge et la mémoire sont masqués. Les archives de la mise à jour manuelle sont
maintenant reproductibles (gzip daté de 0), sans changer ce que voient les Stations.

**Écarts voulus déclarés** : `c_port/station/ecarts_c.json`, à part des références (hors des
SHA-256), comme `banc/ecarts_c.json` du hub. Tout ce qu'un banc juge autrement que « même valeur
que le Rust » y est déclaré par banc, genre, nom, raison et source : parties propres au C (routes
Vigie, envois, sauvegardes, « faire de la place », journal des accès, plus de mode simple/pro),
points qui ne disent quelque chose que du Rust (« route absente du Rust »), corps de
`/ui/bibliotheques.json` jugé en direct, deux motifs tirés au hasard (empreinte d'invitation,
signature du faux hub), valeurs de la machine (`capacity`, `hostname`, `kernel`, `cpus`, nom SNMP
de la machine, date des listes d'apt `lists_unix`, rapports `station_core::monitor`). Le banc
écrit chaque déclaration qu'il applique ; une mise de côté non déclarée, ou une déclaration que le
rejeu du C ne sert jamais, est un défaut.

**Écarts voulus du C jugés au rejeu contre le relevé du Rust** (PR « A » de la sortie du Rust,
`travail/sortie-rust-station-a`) : le lot Vigie a changé exprès ce que la Station C sert (nom
« RTKC Station », agent HTTP « RTKCStation/0.1.0 », racine et `/pairing` vers la Vigie, lien Vigie
des courriels, nom des fichiers servis). Rust contre C, chaque banc vérifie ces écarts avec son outil
(`nom_servi`, `agent_http`, `snmp_nom`, `racine_vigie`, `noms`, `fichier_servi`…) : le Rust a
exactement l'ancienne forme, le C exactement la nouvelle, autant de fois, puis le couple est ramené
pour comparer tout le reste au bit près. Au rejeu figé, il n'y a plus de Rust : `Juge.ecart(nom de
l'écart, outil, point, a, b, comparer)` applique **le même outil** au relevé du Rust gardé dans la
référence (place Rust, même point) et à la valeur du C, après avoir exigé que les deux places du C
soient d'accord ; les contrôles de l'outil sont jugés en direct (jamais écrits dans la référence).
Au gel, rien n'est ramené (Rust aux deux places). Chaque écart est déclaré dans
`station/ecarts_c.json` (genre « écart voulu ») et l'essai de chaque outil (genre « auto-essai »)
aussi ; le résumé du banc compte les « écarts voulus jugés contre le relevé du Rust » (seulement les
points où l'outil a vérifié ou ramené quelque chose). Rien d'autre n'est masqué : un point sans
écart voulu reste jugé à la même place du Rust. Une partie toute nouvelle du banc, que la référence
n'a pas (scénario RINEX du nom, banc des chaînes), est jouée en direct sous le genre « pas encore
dans la référence » (`Juge.hors_reference`), ses ports nommés à part (`PORT_HR<n>`) pour ne pas
décaler la numérotation des ports de la référence ; au prochain gel elle y entre. Contre-épreuves
(`make essai-gel-bancs-station`, 7 cas) : Station C qui garde l'ancien nom dans la description SNMP
(écart refusé), référence dont le relevé du Rust dit déjà le nouveau nom (écart refusé), masquage
des ports (cas 8, ci-dessous). Aucune référence refaite pour cela.

**Masquage des ports, écart de hasard corrigé** : un port tiré par le banc est remplacé par
« ${PORTn} » partout où il est écrit seul. Il tombait parfois sur la partie décimale d'une mesure
du fichier RINEX que le banc de l'API sert (`29.38906` : 48 valeurs de la plage des ports
éphémères dans ce fichier) : ce passage-là masquait la mesure, la référence non, d'où 3 écarts
(`records/file`, `fichiers` ×2), vus une fois sous clang-18 et pas au passage suivant. Le masque
ne s'applique plus dans un nombre décimal. Aucune référence n'avait de port masqué dans un nombre
décimal (vérifié sur les 15 fichiers), le rejeu des références est donc inchangé. Contre-épreuve :
cas 8 de `essai-gel-bancs-station` (avec l'ancien `banc_gel.py` : RINEX changé pour chacune des 48
valeurs).

**Rejeu des oracles figés** (`station/gel_oracles.sh`) : le programme d'essai passe par `lancer`,
qui garde son code de sortie (avant : `… 2>journal | tail -1` sous `sh`, sans `pipefail`, et le
journal effacé ; une erreur de valgrind ou un plantage passait inaperçu). En échec, la fin de la
sortie et du journal sont affichées et le rejeu échoue. Preuve rouge/vert : fuite de 17 octets
ajoutée exprès par `LD_PRELOAD` au seul programme d'essai sous valgrind (`--error-exitcode=99`) :
ancien script « GEL : IDENTIQUE », code 0 ; nouveau, code 99 vu, rejeu en échec.

**Arrêt sans message de l'oracle des mises à jour (clang-18, passage complet) : disque plein.** Le
rejeu gardait les entrées et les sorties de chaque oracle jusqu'à la fin (près de 6 Go, dont 2 Go
pour le socle et 1,2 Go pour les mises à jour, le dernier) ; sur la machine partagée, le disque se
remplissait pendant les mises à jour. Le programme d'essai ne pouvait plus écrire ses sorties (code
caché par `| tail -1`), puis le générateur du morceau suivant échouait et `set -e` arrêtait le
rejeu sans un mot. Reproduit ici sous gcc-14 (« cat: write error: No space left on device », vu
grâce à la nouvelle fonction `lancer`). Corrigé : les fichiers d'un morceau sont effacés dès qu'ils
sont ajoutés, ceux d'un oracle dès qu'il est « GEL : IDENTIQUE » (gardés en cas d'échec) ; le
dossier de travail ne dépasse plus 1,4 Go (mesuré toutes les 5 s pendant `normes-station-c`). Un
générateur en échec le dit maintenant (code, place libre sur le disque) au lieu de s'arrêter en
silence.

| Banc | Fichier de référence | Points figés | Gel (Rust seul, 2 passages identiques) | C seul (sans Rust) |
| --- | --- | ---: | --- | --- |
| API (`station-reseau/banc/api.py`) | `reseau-api.json.gz` | 765 | oui | 0 écart : 757 à la même place, 4 à la place Rust, 43 points propres au C jugés en direct |
| alertes | `reseau-alertes.json.gz` | 94 | oui | 0 écart |
| hub | `reseau-hub.json.gz` | 184 | oui | 0 écart |
| appairage (routes d'écriture) | `appairage-apply.json.gz` | 336 | oui | 0 écart |
| chaînes | `chaines.json.gz` + `jeux-chaines/` (52 Ko) | 82 | oui | 0 écart (dont 10 points « faits du Rust » lus dans la référence) |
| mise en route | `miseenroute.json.gz` | 345 | oui | 0 écart |
| exécutable (`station-cli`) | `cli-cli.json.gz` | 1780 | oui | 0 écart (3 à la place Rust) |
| firmware de l'exécutable | `cli-firmware.json.gz` | 280 | oui | 0 écart |
| baux | `cli-baux.json.gz` | 43 | oui | 0 écart |
| mises à jour | `majour-majour.json.gz` | 77 | oui | 0 écart |
| mise à jour manuelle | `majour-manuelle.json.gz` | 139 | oui | 0 écart |
| travail du récepteur | `majour-rxjob.json.gz` | 193 | oui | 0 écart |
| firmware depuis la page | `majour-maintfw.json.gz` | 55 | oui | 0 écart |
| diagnostic (`station-diag/banc/diag.py`) | `gel-bancs-diag/diag.json.gz` | 482 | oui | 0 écart (étape 6) |
| firmware des récepteurs (`station-majour/banc/firmware.py`) | `gel-bancs-fw/majour-firmware.json.gz` | 155 | oui | 0 écart (étape 5) |

**Deux passages identiques** : chaque référence a été écrite deux fois avec la Station Rust seule,
la seconde fois sous libfaketime avec 25 heures d'avance (`FAKETIME=+25h`), et les deux fichiers
sont identiques octet pour octet (`cmp`), jeux des chaînes compris. Ces seconds passages ont trouvé
cinq valeurs qui changeaient avec le jour ou la machine, corrigées avant le gel définitif (commits
de la branche) : chemin des fichiers horaires, date des listes d'apt, alerte « disque » quand le
disque de la machine dépassait 90 %, longueur de la télémétrie, et le nom, le noyau et le nombre de
cœurs de la machine (le banc hub, corrigé en dernier, a été refait seul deux fois, dont une à
+25 h, au commit que nomme le `LISEZ-MOI.md`). Le rejeu du C (`make gel-bancs-station`, sans Rust) donne 0 écart sur les 13 bancs, y compris sous
un autre nom de machine (`unshare -u`, nom « machine-du-banc-differente »), et dans une copie du
dépôt sans `crates/station` ni `crates/station-core` (`c_port/station/essai_sans_rust.sh HEAD --
test-station` : les cibles de parité refusent en le disant, `test-station` passe en 1822 s, 9
programmes d'essai en C seul, essai de bout en bout, puis les 13 bancs figés).

Pas encore figés, et pourquoi : `diag.py` lance, en plus de la Station, trois outils de l'oracle Rust
(clé, chiffrement et liste des sauvegardes par le crate `age`) et des flux simulés par `gnss-engine`
à l'heure du passage ; `majour/firmware.py` lance le pilote `banc-fw` et les doublures de récepteurs
`sim-sept`, `sim-unicore` de l'oracle. Il faut d'abord remplacer ces outils (l'outil `age` en ligne
de commande pour les trois premiers ; doublures en C ou figées) : ils restent en Rust contre C.

**Contre-épreuves** (`make essai-gel-bancs-station`, `station/essai_gel_bancs.py`, sans Rust, sur
le banc API) : références intactes acceptées ; un point changé avec l'ancien `LISEZ-MOI.md` refusé
(« référence figée abîmée ») ; le même point changé avec un `LISEZ-MOI.md` récrit : écart sur ce
point ; un point retiré : « points absents de la référence » ; une Station C modifiée (copie des
sources, message des 404 changé) : écart.

### Oracles de parité : pas encore figés

Les 9 oracles Rust (`c_port/oracle-station*`) écrivent à chaque passage un corpus que les programmes
d'essai C relisent au bit près. Relevé du 17/12/2026 (Rust 1.100.1, même machine) :

| Oracle | Cas | Taille du corpus | Compressé (xz -6) |
| --- | ---: | ---: | ---: |
| `station-oracle` (socle) | 746 437 | 1,17 Go | 64,3 Mo |
| `station-reseau-oracle` | 184 300 | 316 Mo | 30,5 Mo |
| `station-majour-oracle` | 82 556 | 525 Mo | 123,6 Mo |
| `station-cli-oracle` | 49 000 | 151 Mo | 9,7 Mo |
| `station-appairage-oracle` | 48 000 | 74 Mo | 3,7 Mo |
| `station-diag-oracle` | 30 737 | non mesuré | non mesuré |
| `station-miseenroute-oracle` | 30 400 | 35 Mo | 2,0 Mo |
| `station-chaines-oracle` | 22 000 | 103 Mo | 14,0 Mo |
| `station-rinex-oracle` | 1 076 | 60 Mo | 3,7 Mo |

Environ 250 Mo compressés : trop pour le dépôt. La voie du lot 3 bis (le C refait les entrées de
l'oracle, avec le même tirage, et seules les sommes SHA-256 des sorties du Rust sont gardées, cas par
cas) demande un générateur d'entrées en C par oracle (9 générateurs, dont plusieurs tirent des
fichiers, des archives et des sessions HTTP) : **pas fait dans ce chantier**. Sans le Rust,
`make test-station` passe toujours aux contrôles propres au C (étape 1) **et** aux 13 bancs figés
ci-dessus ; la parité au bit près des fonctions reste celle de l'instantané
(`station-parite-instantane.md`). Décision du propriétaire : garder les corpus hors du dépôt
(stockage à part, avec leur SHA-256), ou faire écrire les générateurs C (chantier à part, oracle par
oracle, en commençant par les petits : rinex, mise en route, appairage).

### Chaînes complètes (hub C, Station C, caster C23, rover C, 127.0.0.1)

Pilotes lancés à la main (pas par les cibles `make`) : `verif_station_chaine.py` de la branche du
hub `travail/sans-rust-hub-5-banc` (`e8d27846e`, lue sans fusion : sans `--rust-dir`, hub C des deux
côtés), `verif_chaine_corrections.py` de cette branche-ci. Hub C (`mh-*-san`), caster C23
(`scripts/caster-c23.sh`), rover C (`build-rover-asan`) et `gnss-vrs` C dans les deux piles, réseau
simulé par `mh-gnss-sim` (C) : aucun programme Rust en dehors de la Station Rust quand elle est
comparée. « Station C des deux côtés » : la Station C donnée aux deux places.

| Essai | Station Rust contre Station C | Station C des deux côtés |
| --- | --- | --- |
| `verif_station_chaine.py` (appairage, télémétrie, corrections jusqu'au rover, NTRIP, WebSocket) | 62 contrôles par pile, 70 relevés ; 1 écart au 1er passage, 2 au 2e (voir plus bas) | 62 contrôles par pile, 70 relevés, 0 écart |
| `verif_chaine_corrections.py` (réseau simulé → Station → caster → station virtuelle → rover, base la plus proche) | 15 contrôles par pile, 7 relevés, 0 écart | 15 contrôles par pile, 7 relevés, 0 écart |
| `valgrind-station-chaines` (corpus échantillonné et banc des chaînes sous valgrind ; étapes de la cible lancées à la main avec les programmes Rust déjà construits) | programme d'essai : 720 cas, 0 écart, 28 contrôles propres au C, aucune erreur valgrind ; banc (8 scénarios) : 65 comparaisons, 0 écart, aucun rapport valgrind | — |

**Écart des sessions du caster** (Station Rust contre Station C, 2 passages sur 2) : la liste
`GET /api/v1/sessions` du hub de la pile Rust contient une session « client » de plus, sans point de
montage ni logiciel, déjà fermée (échange 45 aux deux passages, et échange 34 au second). Les
journaux du caster montrent, **dans les deux piles**, des connexions qui s'ouvrent environ toutes
les 60 s et se ferment sans envoyer de requête (8 dans la pile C, 9 dans la pile Rust au second
passage) ; la session de trop est l'une d'elles, relevée juste après sa fermeture d'un côté et pas
de l'autre. Ce n'est pas une réponse de la Station qui diffère, mais l'instant du relevé par rapport
à ce rythme. La source de ces connexions n'a pas été trouvée dans le temps de ce chantier : rien à
corriger dans le C tant qu'elle n'est pas trouvée (à suivre, chantier du hub).

**Les 8 écarts connus de `verif-station-chaine`** (échange 37, « flux en cours : état de la
Station » : `last_error` « 409 no_observation », `last_error_code`, `next_try_ms`, `resources`
`[meta]` au lieu de `[meta, status]`, sous `hub` et `hubs[0]`) ne sont **pas une différence entre le
Rust et le C** : ils sont apparus dans un passage où **la Station C tenait les deux piles**
(16/12/2026), et ne sont pas revenus dans les passages de ce chantier. Ils disent seulement si la
Station a lu `/status` avant ou après la première fenêtre d'analyse du QC du hub. Le Rust et le C
traitent le 409 `no_observation` de la même façon (liaison « ok », erreur et prochaine lecture
notées : `crates/station-core/src/hub.rs`, `link_state` et la boucle des lectures ;
`c_port/station-reseau/src/st_hub.c`, `st_hub_link_state`, et `st_hub_run.c`). Il n'y a donc rien à corriger dans le
C ; l'essai, lui, n'est pas changé (consigne). Pour qu'ils disparaissent, l'essai devrait attendre
la première fenêtre du QC avant ce relevé : décision à prendre (chantier du hub).

### Ce qui bloque encore le retrait de `crates/station*` (phase 2)

1. **Le rover Rust, l'oracle du rover C, le fuzzing Rust et les essais du hub Rust** dépendent de
   `station-core` par Cargo (tableau « Autres crates » plus haut) : inchangé, décisions 1 à 3 du
   propriétaire.
2. **Les 9 oracles de parité** ne sont pas figés (taille des corpus, ci-dessus) : sans le Rust, la
   parité au bit près des fonctions n'est plus rejouée ; seuls les contrôles propres au C, les
   13 bancs figés et l'instantané restent.
3. **Deux bancs** ne sont pas figés : `station-diag/banc/diag.py` et `station-majour/banc/firmware.py`
   (outils Rust de l'oracle en plus de la Station).
4. **Les chaînes complètes** côté « Station Rust contre Station C » ont encore besoin du programme
   Rust ; leur variante « Station C seule » tourne sans lui (`verif-station-chaine-c`,
   `verif-chaine-corrections-c`, avec le hub C).
5. **La CI** (`c23-preuves.yml`) ne lance pas encore `make gel-bancs-station` ; il tourne dans
   `test-station` quand le Rust est absent (prouvé par `essai_sans_rust.sh`), pas encore en CI.

## Étape 5 : trois oracles et le banc du firmware figés, attente du QC dans la chaîne

Branche `travail/sans-rust-station-5-oracles`, partie de l'étape 4. Rien n'est retiré du Rust dans
cette étape : elle prépare le retrait en faisant tourner sans Rust ce qui en dépendait encore.

### Trois oracles de parité figés (`make geler-oracles-station`, `make gel-oracles-station`)

Sur le modèle du lot 3 bis (moteur, gnss-vrs) : un **générateur C des entrées** par oracle refait
la colonne des entrées de l'oracle Rust au bit près (même tirage splitmix64), et seules les sommes
SHA-256 des entrées et des sorties du Rust sont gardées, par fonction et par blocs de 256 cas
(`c_port/station/gel-oracles`, 52 Ko en tout, `README.md` et `LISEZ-MOI.md` dans le dossier).

| Oracle | Fonctions | Cas | Générateur C |
| --- | ---: | ---: | --- |
| `station-miseenroute-oracle` | 10 | 30 400 | `station-miseenroute/tests/g_miseenroute.c` |
| `station-appairage-oracle` | 12 | 48 000 | `station-appairage/tests/g_appairage.c` |
| `station-rinex-oracle` (tranche 2) | 6 | 1 076 | `station-rinex/tests/g_rinex.c` |

- **Gel** (avec le Rust) : deux passages de chaque oracle, comparés ; le second à +25 h
  (libfaketime) pour mise en route et appairage. L'oracle rinex lit l'horloge et son numéro de
  processus : il tourne en deux morceaux, boucles et `run` avec un départ fixe qui avance,
  `declare` sous une heure figée ; ses sorties sont identiques d'un passage à l'autre, et ses
  entrées propres à l'instant (`srx_sigqual`, `srx_run`, `srx_run_long`) sont refaites par le
  générateur C pour **les deux** passages à partir des instants relevés (`station-rinex.instants`).
  Résultat : sorties identiques entre les passages, entrées refaites au bit près, gel écrit.
- **Preuve une fois** que le générateur refait les entrées du Rust : corpus entiers comparés à
  l'octet (`cmp`) pour mise en route et appairage ; sommes par fonction pour rinex (les deux
  passages).
- **Rejeu sans Rust** (`make gel-oracles-station`, lancé aussi par `station-c-un`, donc par
  `test-`, `normes-`, `asan-` et `valgrind-station-c`) : SHA-256 du `LISEZ-MOI.md` vérifiées, puis
  générateur C, sorties du programme d'essai C (`GC_HARNESS_SORTIES`, `GC_HARNESS_PARTIEL` pour
  l'oracle rinex en trois morceaux) et `tools/gel_sommes.py --verifier` : « GEL : IDENTIQUE » pour
  les trois oracles (gcc-14, puis sous ASan et UBSan : voir le compte rendu de la branche).
- **Pas encore figés** : `station-oracle` (socle), `station-reseau-oracle`, `station-majour-oracle`,
  `station-cli-oracle`, `station-diag-oracle`, `station-chaines-oracle` (générateurs à écrire :
  fichiers, archives et sessions HTTP tirés).

### Banc du firmware des récepteurs figé (`station-majour/banc/firmware.py`)

Le banc passe par le juge des bancs figés (`tools/banc_gel.py`). Au gel, le pilote `banc-fw` et les
doublures `sim-sept`, `sim-unicore` de l'oracle Rust tiennent les deux places ; au rejeu sans Rust,
le pilote C `banc_firmware` tient les deux places, et les doublures sont celles de la Station C
(`rtkc-station --simulate-septentrio | --simulate-unicore`, même procédure que
`firmware::Simulator` ; redémarrage simulé en 3 s au lieu de 0,5 s, durées masquées par le banc).
Référence à part : `c_port/station/gel-bancs-fw` (155 points). Trois gels identiques (dont un avec
l'oracle à +25 h) ; rejeu du C : 155 points égaux au Rust, 0 écart ; contre-épreuve (pilote C dont
le message de réussite est changé aux deux places) : 20 écarts, banc en échec. Cibles
`geler-banc-firmware-station` et `gel-banc-firmware-station-un` (lancée par `station-c-un`).

**`station-diag/banc/diag.py` n'est pas figé** : il demande encore à l'oracle Rust quatre
sous-commandes (`cle`, `dechiffrer`, `lister` : sauvegardes chiffrées par le crate age ;
`flux-pilier` : flux RTCM simulés par gnss-engine à l'heure du passage). Les trois premières ont un
équivalent dans la Station C (`--backup-keygen`, `--restore-backup`, `--list-backup`, sorties à
mettre au format du banc) ; `flux-pilier` demande un petit programme C sur le simulateur du moteur
C, et le banc lit l'heure du passage (à figer comme l'oracle rinex). Reste à faire.

### `verif-station-chaine` attend la première analyse du QC avant le relevé « flux en cours »

`c/rtkc-hub/tools/verif_station_chaine.py` : le relevé « flux en cours » (état de la Station,
du rover, position) ne se fait plus à un instant fixe du flux mesuré. Le flux mesuré est envoyé en
entier, puis la suite du flux continue (morceaux dans l'ordre, une seconde chacun) jusqu'à ce que la
Station de **chaque** pile ait lu la première analyse du contrôle qualité du hub (ressource `status`
présente sous `hub` et sous chaque `hubs` de `/api/status`) ; un contrôle de plus le vérifie par
pile. Le relevé suit, puis encore deux morceaux. Rien de ce qui est relevé ou comparé n'est retiré ;
l'étape 8 (télémétrie) reprend la suite là où l'attente l'a laissée. Les 8 écarts de l'échange
« flux en cours : état de la Station » (`409 no_observation`, `resources` `[meta]` au lieu de
`[meta, status]`) disaient seulement si ce relevé tombait avant ou après cette première analyse.

Essayé avec le pilote de la branche du hub `travail/sans-rust-hub-5-banc` (`e8d27846e`, hub C des
deux côtés, rover C des deux côtés), le changement appliqué dans une copie temporaire (17/12/2026) :

| Passage | Contrôles par pile | Relevés comparés | Écarts | Défauts |
| --- | ---: | ---: | ---: | ---: |
| Station Rust contre Station C (ASan) | 63 (un de plus : l'attente) | 71 | **0** | 0 |
| Station C (ASan) des deux côtés | 63 | 71 | 1 (sessions du caster, ci-dessous) | 0 |

Aucun écart sur l'état de la Station dans les deux passages. La branche du hub porte une autre
version du pilote : le même changement y sera repris (il s'applique sans conflit).

### D'où viennent les connexions sans requête vers le caster (environ toutes les 60 s)

Ce sont les **essais réseau du diagnostic de la Station** : toutes les 60 s, la Station ouvre une
connexion TCP vers chaque caster de ses sorties NTRIP actives et vers chaque hub de ses liaisons,
mesure le temps d'ouverture, puis la ferme **sans rien envoyer** (Rust :
`crates/station-core/src/diag.rs`, `PROBE_EVERY_MS = 60_000`, `targets`, et `diag/network.rs`,
`probe` ; C : `c_port/station-diag/src/st_diag.c`, `PROBE_EVERY_MS 60000`, `st_dg_targets`,
`st_dg_probe_run`). Même comportement en Rust et en C, ce qui explique qu'on les voie **dans les
deux piles**. Vérifié sur la Station C : écoute sur 127.0.0.1 à la place du caster d'une sortie
NTRIP, connexions reçues à 12:57:37, 12:58:37, 12:59:42, chacune fermée sans un octet. L'écart des
sessions du caster vient de l'instant du relevé par rapport à ce rythme ; rien à corriger dans la
Station. Pour que l'écart disparaisse, l'essai pourrait ignorer, dans `GET /api/v1/sessions`, les
sessions « client » sans point de montage ni logiciel déjà fermées (décision du chantier du hub).

### Ce qui bloque encore le retrait de `crates/station*` (après l'étape 5)

1. Inchangé : le rover Rust, l'oracle du rover C, le fuzzing Rust et les essais du hub Rust
   dépendent de `station-core` par Cargo (décisions 1 à 3 du propriétaire).
2. **Six oracles** ne sont pas figés (socle, réseau, mises à jour, exécutable, diagnostic, chaînes) :
   générateurs C à écrire, sur le modèle des trois de cette étape.
3. **Un banc** n'est pas figé : `station-diag/banc/diag.py` (ci-dessus).
4. Inchangé : la comparaison « Station Rust contre Station C » des chaînes complètes demande le
   programme Rust ; la CI (`c23-preuves.yml`) ne lance pas encore les rejeux figés.

## Étape 6 : oracles de l'exécutable et des chaînes figés, banc du diagnostic figé, rejeu avec clang-18

Branche `travail/sans-rust-station-6-oracles`, partie de l'étape 5. Rien n'est retiré du Rust.

### Deux oracles de plus figés : exécutable et moteur des chaînes

| Oracle | Fonctions | Cas | Générateur C des entrées |
| --- | ---: | ---: | --- |
| `station-cli` (configuration, assistant, récepteurs, réglages appliqués) | 6 | 49 000 | `station-cli/tests/g_cli.c` |
| `station-chaines` (caster local, chaînes, profils des récepteurs, branchements, sorties) | 6 | 22 000 | `station-chaines/tests/g_chaines.c` |

Même méthode qu'à l'étape 5 : le générateur refait la colonne des entrées de l'oracle Rust au bit
près (vérifié pendant le gel : mêmes fonctions, mêmes nombres de cas, mêmes sommes des entrées),
deux passages de l'oracle Rust identiques (le second à +25 h), seules les sommes SHA-256 entrent
dans le dépôt (commit « gel : » seul, `ae10c9885`). `make geler-oracles-station
GO_REFAIRE="station-cli station-chaines"` ne refait que ces deux-là et garde les trois autres après
avoir vérifié leurs SHA-256. `station/geler_oracles.py` sait aussi mettre à part, avec leur raison,
des fonctions dont l'oracle tire les entrées au hasard (`SPECIAUX` : exclues, ou jugées sur leurs
sorties seules, `tools/gel_sommes.py --sorties-seules`) ; aucune ne l'est encore.

Rejeu sans Rust (`make gel-oracles-station`) : « GEL : IDENTIQUE » pour les 5 oracles figés, avec
gcc-14 (3 min 48 s) et avec clang-18.

### Banc du diagnostic figé (`station-diag/banc/diag.py`)

Le banc passe par le juge des bancs figés (`tools/banc_gel.py`). Au gel, la Station Rust tient les
deux places et l'oracle Rust fournit ses outils ; au rejeu sans Rust, la Station C tient les deux
places et les outils sont en C :

| Outil du banc | Au gel (Rust) | Au rejeu (C) |
| --- | --- | --- |
| clé de sauvegarde | `station-diag-oracle cle` | `rtkc-station --backup-keygen` (clé publique relevée) |
| déchiffrer et restaurer | `station-diag-oracle dechiffrer` | `rtkc-station --restore-backup … --identity … --to …` (nombre de fichiers) |
| lister une sauvegarde | `station-diag-oracle lister` | `rtkc-station --list-backup … --identity …` (« taille chemin ») |
| flux du contrôle de position | `station-diag-oracle flux-pilier` | `flux_pilier` (nouveau, `station-diag/banc/flux_pilier.c`) |

Les erreurs de la Station C (forme `Error: … Caused by: …`) sont remises sous la forme de l'oracle
(« erreur : contexte: cause »). `flux_pilier` refait sur le simulateur du moteur C les deux flux RTCM
de l'oracle (240 époques, éphémérides toutes les 30, trames coupées et octets parasites tirés comme
l'oracle) : `make essai-flux-pilier` (avec le Rust) les compare octet pour octet à ceux de l'oracle
pour cinq débuts, dont l'heure du passage, et compare les codes de sortie sur des arguments
invalides : identiques (gcc-14 et clang-18 ; valgrind et ASan sans erreur). Le début des flux reste
l'heure du passage : la Station date les trames MSM (heure de la semaine) avec son horloge, un début
figé ferait d'autres semaines ; les octets sont prouvés identiques pour tout début, et les chiffres de
la solution sont masqués par le banc comme avant.

Ce que la machine du banc fait dire au diagnostic : côte à côte, les deux Stations lisaient la même
machine ; figées, la référence décrirait la machine du gel (disques et montages, interfaces et
serveurs DNS, système, noyau, mémoire, charge, démarrages, journaux du noyau et du service) et
changerait sur une autre machine. En mode figé seulement, ces parties sont remplacées par
« <machine> » aux deux temps (`sans_machine`, `rapport_sans_machine`), déclarées avec leur raison
dans `station/ecarts_c.json` (« diagnostic de la machine », « journaux du noyau et du service ») ;
les chaînes, les sorties NTRIP et leurs essais réseau, l'horloge, le journal de la station et le
reste du rapport sont comparés. Le calcul de ces parties est couvert par l'oracle du diagnostic
(arbres `/sys` factices), qui n'est **pas encore figé**. Les empreintes du `MANIFEST.json` des
sauvegardes sont vérifiées contre les fichiers restaurés (la `station.toml` sauvegardée porte des
ports et une clé tirés à chaque passage). Sous valgrind, l'appel « `/api/agents` avant le premier
pas » n'est pas joué (déjà le cas avant) : `JUGE.passer`, déclaré.

Résultats (référence `c_port/station/gel-bancs-diag`, 482 points) :

| Passage | Résultat |
| --- | --- |
| gel, Station Rust seule, deux fois (la seconde avec la Station et l'oracle à +25 h) | références identiques octet pour octet |
| rejeu, Station C seule, gcc-14 | 482 points égaux au Rust, 0 écart |
| rejeu, Station C seule, clang-18 | 482 points égaux au Rust, 0 écart |
| rejeu, Station C sous ASan et UBSan | 0 écart, aucun rapport |
| rejeu, Station C sous valgrind (place C) | 470 points égaux, 12 non joués sous le lanceur (déclarés), 0 écart, aucune erreur ni fuite |
| banc Rust contre C (sans `BANC_GEL`, inchangé) | 482 comparaisons, 0 écart |
| contre-épreuve : Station C changée (note « position inconnue » du contrôle de position) | 1 écart, sur ce point |
| contre-épreuve : un point de la référence changé, ancien `LISEZ-MOI.md` | refusée (« référence figée abîmée ») |
| contre-épreuve : le même point, `LISEZ-MOI.md` récrit | 1 écart, sur ce point |

Cibles : `geler-banc-diag-station`, `gel-banc-diag-station-un` (lancée par `station-c-un`, donc par
`test-`, `normes-`, `asan-` et `valgrind-station-c`), `essai-flux-pilier`.

### Rejeu de tous les gels avec clang-18

`make CC=clang-18 gel-oracles-station-un gel-bancs-station-un gel-banc-firmware-station-un
gel-banc-diag-station-un` : 5 oracles « GEL : IDENTIQUE », 13 bancs, le banc du firmware et celui du
diagnostic à 0 écart. Le premier passage a trouvé un défaut du juge des bancs : il masquait le
numéro nu du processus du banc, qui valait 1077 ce jour-là, et le type de message RTCM 1077
devenait « ${PID} » à une seule place (7 faux écarts au banc des chaînes). Seul le numéro sur
7 chiffres (forme des dossiers des bancs) est masqué désormais ; aucune référence figée ne contenait
« ${PID} ». Le rejeu complet a été refait ensuite : 0 écart.

### Ce qui bloque encore le retrait de `crates/station*` (phase 2), liste exacte après l'étape 6

1. **Dépendances Cargo hors de la Station** (inchangé, décisions 1 à 3 du propriétaire) :
   `espace-rover/rover-core` (`station_core::backoff`, `station_core::config::Secret`),
   `c_port/oracle-rover` (`station_core::backoff`), `fuzz/` (`localcaster::parse_request`), essais
   d'intégration de `crates/hub` (`tests/liaison_station.rs`).
2. **Quatre oracles de parité non figés**, générateurs C à écrire :
   - `station-oracle` (socle, 9 279 lignes de Rust) ;
   - `station-reseau-oracle` (réseau : authentification, hub, courriels, surveillance, SNMP,
     3 028 lignes) ;
   - `station-majour-oracle` (mises à jour, firmware, travail du récepteur, 2 970 lignes) ;
   - `station-diag-oracle` (diagnostic, 3 277 lignes). Deux passages de l'oracle comparés : toutes
     ses fonctions sont stables sauf `sd_bk_archive` (clés age tirées par l'oracle, archive
     chiffrée, date du manifeste : à exclure, avec sa raison) et `sd_bk_run` (entrées qui portent le
     fichier de clé tiré, sorties identiques : à juger sur ses sorties seules ; le générateur C
     tirera ses propres clés). Le générateur devra aussi poser les arbres `/sys` factices que relit
     le programme d'essai C, et tourner avec `ST_FAUX_RCLONE_SAUVEGARDE` et `mesure-fixe.sh`.
   Sans eux, sans le Rust, la parité au bit près de ces fonctions n'est plus rejouée : restent les
   contrôles propres au C, les bancs figés et l'instantané (`station-parite-instantane.md`).
3. **Bancs** : tous figés (13 bancs, firmware, diagnostic). Rien ne reste en « Rust contre C » seul.
4. **Chaînes complètes** côté « Station Rust contre Station C » : ont encore besoin du programme Rust
   (la variante « Station C seule » tourne sans lui).
5. **CI** : `c23-preuves.yml` ne lance pas encore les rejeux figés (`gel-oracles-station`,
   `gel-bancs-station`, `gel-banc-firmware-station`, `gel-banc-diag-station-un`) ; ils tournent dans
   `test-station` sans le Rust, pas encore en CI.
6. **Construction** : la Station C embarque encore l'ancienne interface lue dans
   `crates/station-core/src/ui` (16 fichiers de données, pas du Rust ; déplacement dans
   `c_port/station-reseau/ui-ancienne` à l'étape 3, inchangé).

## Étape 7 : oracles du diagnostic et du réseau figés, écarts du socle expliqués

Branche `travail/sans-rust-station-7-oracles`, partie de l'étape 6. Rien n'est retiré du Rust.

### Deux oracles de plus figés : diagnostic et réseau

| Oracle | Fonctions | Cas | Générateur C des entrées |
| --- | ---: | ---: | --- |
| `station-diag` (système, sauvegardes, agents, diagnostic, contrôle de position) | 45 | 30 697 | `station-diag/tests/g_diag.c` |
| `station-reseau` (surveillance, SNMP, authentification, corps JSON de l'API, alertes, trames, courriel, hub, appairage) | 43 | 184 300 | `station-reseau/tests/g_reseau.c` |

Même méthode qu'aux étapes 5 et 6 (générateur qui refait au bit près les entrées de l'oracle Rust,
deux passages Rust identiques dont un à +25 h, sommes seules dans le dépôt, commits « gel : » seuls
`2d1579161` et `742db0c1f`). Quand un tirage de l'oracle dépend d'une fonction de la Station
(conditions d'alerte, objets SNMP, requêtes et valeurs BER, trames RTCM, empreintes des sessions,
minuscules Unicode, simulateur du contrôle de position), le générateur appelle la même fonction du
C (`gel_appeler`), dont la parité est celle de l'oracle.

Diagnostic : le corpus et le rejeu passent par `station-diag/tests/mesure-fixe.sh` et le faux
rclone des sauvegardes, comme l'essai du diagnostic. Deux fonctions sont mises à part, avec leur
raison écrite dans `station/gel-oracles/LISEZ-MOI.md` (`SPECIAUX` de `station/geler_oracles.py`) :

- `sd_bk_archive` (clés age et archive tirées au hasard par l'oracle à chaque passage) est retirée
  du gel. Elle est vérifiée sans Rust par un aller-retour C (`station-diag/tests/c_bk_archive.c`,
  dans les contrôles propres au C de `test_station_diag`) sur les mêmes 40 arborescences que
  l'oracle (même tirage) : collecte, deux clés, écriture de l'archive, déchiffrement avec chaque clé
  (refus « No matching keys » avec la mauvaise), tar relu identique au tar refait à la même date,
  liste égale au manifeste et aux fichiers collectés, restauration (contenu et droits), refus d'un
  dossier non vide, et refus par la liste et la restauration d'une archive tronquée, d'un bit
  changé, du dernier octet retiré, d'une clé invalide ou absente. 36 archives écrites et relues,
  4 arborescences refusées dès la collecte, 1 112 contrôles C, 0 échec.
- `sd_bk_run` est jugée sur ses sorties seules (`--sorties-seules`) : son entrée porte une clé
  publique tirée au hasard, par l'oracle comme par le générateur C ; ses sorties n'en dépendent pas.

Le harnais lit `GC_HARNESS_MIS_A_PART=sd_bk_archive` au rejeu (une fonction mise à part n'est pas
« un gestionnaire sans cas »), et enregistre désormais ses gestionnaires avant `--c-seul` (les
contrôles C peuvent appeler `gel_appeler`).

| Passage | Diagnostic | Réseau |
| --- | --- | --- |
| gel, oracle Rust deux fois (la seconde à +25 h) | sorties identiques | sorties identiques |
| générateur C contre l'oracle Rust (gel) | mêmes entrées, 45 fonctions (sauf `sd_bk_run`, sorties seules) | mêmes entrées, 43 fonctions |
| rejeu sans cargo dans le PATH, gcc-14 | GEL : IDENTIQUE | GEL : IDENTIQUE |
| rejeu sans cargo dans le PATH, clang-18 | GEL : IDENTIQUE | GEL : IDENTIQUE |
| rejeu sous ASan et UBSan | GEL : IDENTIQUE, aucun rapport | GEL : IDENTIQUE, aucun rapport (après correction d'une fuite du générateur) |
| rejeu sous valgrind (`--leak-check=full`, toute erreur ou fuite fatale), générateur et programme d'essai sous valgrind, sans cargo, 60 min pour les deux | GEL : IDENTIQUE, aucune erreur | GEL : IDENTIQUE, aucune erreur |
| contre-épreuve : C changé | 1 fonction en écart (`sd_storage`, alerte « ok » écrite « OK ») | 1 fonction en écart (`st_ntf_admit`, étiquette « essai ») |
| contre-épreuve : référence abîmée | refusée (SHA-256 du `LISEZ-MOI.md`) | refusée (SHA-256 du `LISEZ-MOI.md`) |
| contre-épreuve de l'aller-retour des sauvegardes (droits restaurés changés d'un bit) | 50 échecs « fichier restauré (contenu, droits) » | sans objet |

Le générateur C du diagnostic donne les mêmes entrées avec gcc-14 et clang-18.

Un premier passage sous valgrind avait donné un écart sur `sd_dg_storage` : les arborescences
`/sys` factices que le générateur pose sous `/tmp/essai-0/sd-oracle-diag` avaient été effacées à la
main pendant le passage (nettoyage). Rejoué seul, le cas donne les mêmes sorties avec et sans
valgrind ; le passage complet refait sans y toucher est IDENTIQUE. Ce dossier ne doit pas être
effacé pendant un rejeu du diagnostic.

### Les cinq écarts du socle (`station-oracle`)

Un autre agent avait relevé 5 écarts sur 746 884 cas entre l'oracle du socle et la Station C
(1 `st_toml_parse`, 1 `st_advice_rewrite`, 3 `st_settings_rewrite`), aussi sur `2a024f9e9`.
L'oracle reconstruit ici depuis le Rust de la branche, dans une cible à part, écrit 746 437 cas :
**0 écart**. L'oracle relevé (copié en lecture seule) écrit 746 884 cas et donne bien les 5 écarts :
il venait d'un état des sources plus ancien ou non commité (mêmes versions des crates, sources
identiques à `2a024f9e9` selon git, nombre de cas différent).

- Les 3 écarts `st_settings_rewrite` ne portent que sur des noms de fichiers `hub-<chaîne>-<UUID>`
  (jeton et autorité de certification) tirés au hasard par cet ancien oracle et non masqués à cet
  endroit : ce ne sont pas des défauts du C, et l'oracle actuel n'en écrit plus (0 sur 12 000 cas).
- Les 2 autres étaient **réels**. toml 1.2.1 (TOML 1.1, `toml_parser` 1.1.5,
  `on_inline_table_open`) admet blancs, commentaires et fins de ligne entre la clé, le `=`, la valeur
  et la virgule d'une table en ligne ; `st_toml.c` n'y admettait que des blancs. Le tirage de
  l'oracle actuel ne produit pas ce cas, d'où les 0 écart. Corrigé dans le C (`47877ed23`), avec
  des contrôles propres au C (`station/tests/c_toml11.c`) : les deux entrées relevées avec les
  sorties de l'oracle Rust, et sept cas courts vérifiés contre toml 1.2.1 (dont les refus d'une fin
  de ligne autour du point d'une clé pointée et d'un CR seul). Contre-épreuve : sans la correction,
  5 échecs. Après la correction : 0 écart sur les 746 437 cas de l'oracle de la branche, et sur
  l'ancien corpus de 746 884 cas il ne reste que les 3 noms de fichiers tirés au hasard.

### Ce qui bloque encore le retrait de `crates/station*` (phase 2), liste exacte après l'étape 7

1. **Dépendances Cargo hors de la Station** (inchangé, décisions 1 à 3 du propriétaire) :
   `espace-rover/rover-core` (`station_core::backoff`, `station_core::config::Secret`),
   `c_port/oracle-rover` (`station_core::backoff`), `fuzz/` (`localcaster::parse_request`), essais
   d'intégration de `crates/hub` (`tests/liaison_station.rs`).
2. **Deux oracles de parité non figés** (7 sur 9 le sont) :
   - `station-oracle` (socle, 9 279 lignes de Rust, 34 fichiers, 746 437 cas) : générateur C à
     écrire, pas commencé (taille seule ; aucun obstacle de fond relevé) ;
   - `station-majour-oracle` (mises à jour, firmware, travail du récepteur, 2 970 lignes) :
     générateur C à écrire. Obstacle relevé : `m_manualupd.rs` construit ses archives `.tar.gz` avec
     `flate2` (deflate de miniz_oxide, niveaux de compression tirés) puis les abîme octet par octet ;
     les octets compressés ne se refont pas avec zlib. Il faudra soit un deflate C qui rende les
     mêmes octets que miniz_oxide, soit mettre `smj_mu_extract` et `smj_mu_install` à part (avec
     leur raison et une vérification C de remplacement, comme `sd_bk_archive`). `smj_mu_install`
     embarque aussi un faux exécutable compilé par `cc` au passage (octets propres à la machine).
   Sans eux, sans le Rust, la parité au bit près de ces fonctions n'est plus rejouée : restent les
   contrôles propres au C, les bancs figés et l'instantané (`station-parite-instantane.md`).
3. **Bancs** : tous figés (inchangé).
4. **Chaînes complètes** côté « Station Rust contre Station C » : ont encore besoin du programme Rust
   (la variante « Station C seule » tourne sans lui).
5. **CI** : `c23-preuves.yml` ne lance pas encore les rejeux figés ; ils tournent dans
   `test-station` sans le Rust, pas encore en CI. Coût : le rejeu des 7 oracles prend environ
   5 min avec gcc-14 (le réseau seul 25 s de calcul, le diagnostic 20 s), bien plus sous valgrind.
6. **Construction** : la Station C embarque encore l'ancienne interface lue dans
   `crates/station-core/src/ui` (inchangé).

## Étape 8 : les neuf oracles figés (socle et mises à jour)

Branche `travail/sans-rust-station-8-oracles`, partie de l'étape 7. Rien n'est retiré du Rust.

### Les deux derniers oracles figés

| Oracle | Fonctions | Cas | Générateur C des entrées | Commit « gel : » |
| --- | ---: | ---: | --- | --- |
| `station-oracle` (socle : configuration, réglages, réécritures, enregistrements, garde, flux, position, rinex, UBX…) | 85 | 746 437 | `station/tests/g_station*.c` (15 fichiers) | `3dbbd4d46` |
| `station-majour-oracle` (mise à jour du programme, mise à jour manuelle, firmware, travaux des récepteurs, Unicore) | 32 | 82 556 | `station-majour/tests/g_majour*.c` (5 fichiers) | `f3bc2a050` |

Même méthode qu'aux étapes 5 à 7 : le générateur refait au bit près la colonne des entrées de
l'oracle Rust (même tirage splitmix64, même ordre d'évaluation que Rust), deux passages Rust
identiques dont le second à +25 h, sommes SHA-256 seules dans le dépôt
(`station/gel-oracles/README.md`). Les **neuf** oracles de la Station sont maintenant figés.

Points propres à ces deux oracles :

- **Fichiers lus.** Le générateur lit les mêmes fichiers que l'oracle ; leurs SHA-256 sont figés dans
  `station-socle.lus` et `station-majour.lus` et vérifiés avant le rejeu. Les textes que l'oracle
  embarque sont recopiés sous `station/tests/gel-socle/` ; quatre fichiers sont lus en place (voir
  plus bas, blocage 2).
- **Une seule fonction mise à part, sur ses sorties** : `st_garde_oubli` (socle), dont l'entrée porte
  un jeton tiré au hasard par l'oracle à chaque passage (OsRng) ; ses sorties n'en dépendent pas.
  Toutes les fonctions des mises à jour sont figées en entier, entrées et sorties.
- **Deflate.** Les archives `.tar.gz` de la mise à jour manuelle sont compressées par flate2
  (miniz_oxide 0.9.1, niveaux tirés), puis abîmées octet par octet. Plutôt que de mettre
  `smj_mu_extract` et `smj_mu_install` à part, le compresseur de miniz_oxide est porté en C
  (`station-majour/tests/g_mz_deflate.c`, 1 421 lignes, essais seulement, licence MIT gardée en
  tête et inscrit à `THIRD_PARTY.md`, « à remplacer »). Il rend les mêmes octets que flate2 aux
  niveaux 0, 1, 6 et 9 sur toutes les archives intactes du corpus. Il refait aussi au bit près les
  neuf membres gzip de `gel-socle/gzip-flate2.bin` (extraits une fois du corpus Rust du socle) :
  cet artefact pourra devenir un calcul.
- **Faux exécutable.** L'oracle compile un faux programme avec `cc` et le place dans les archives.
  Ses octets dépendent du compilateur ; il est figé (`gel-majour/faux-exe.bin`, 16 288 octets,
  extrait du corpus Rust, refait à l'identique par `cc -O1` avec gcc 13.3.0 d'Ubuntu 24.04 x86_64),
  avec sa source `faux.c`.
- **Horloge.** La famille `rxjob` (travaux des récepteurs) lit l'heure : au gel comme au rejeu elle
  tourne sous libfaketime à `2026-12-17 12:30:00` UTC, et le générateur prend le même instant.
  L'oracle est joué en trois morceaux (avant, rxjob, après).

### Résultats

Rejeu complet (`make normes-station-c`, `asan-station-c`, `valgrind-station-c`), sans cargo dans
le PATH, en séquence (les bancs prennent des ports sur 127.0.0.1) : les contrôles propres au C, les
bancs figés et les neuf oracles.

| Passage | Socle (746 437 cas) | Mises à jour (82 556 cas) | Les 7 autres oracles | Bancs figés |
| --- | --- | --- | --- | --- |
| gel, oracle Rust deux fois (la seconde à +25 h) | sorties identiques | sorties identiques | (étapes 5 à 7) | (étapes 4 à 6) |
| générateur C contre l'oracle Rust (gel) | mêmes entrées, 85 fonctions (sauf `st_garde_oubli`, sorties seules) | mêmes entrées, 32 fonctions ; gcc-14 et clang-18 donnent le même fichier | | |
| rejeu gcc-14 (`normes-station-c`) | GEL : IDENTIQUE | GEL : IDENTIQUE | GEL : IDENTIQUE | 0 écart |
| rejeu clang-18 (`normes-station-c`) | GEL : IDENTIQUE | GEL : IDENTIQUE | GEL : IDENTIQUE | 0 écart |
| rejeu sous ASan et UBSan (`asan-station-c`, 45 min) | GEL : IDENTIQUE, aucun rapport | GEL : IDENTIQUE, aucun rapport | GEL : IDENTIQUE, aucun rapport | 0 écart |
| rejeu sous valgrind (générateur et programme d'essai sous valgrind, `--leak-check=full`, toute erreur ou fuite fatale) | GEL : IDENTIQUE, aucune erreur | GEL : IDENTIQUE, aucune erreur | 6 sur 7 GEL : IDENTIQUE, aucune erreur (le réseau n'a pas fini : machine redémarrée pendant son passage ; passé sous valgrind à l'étape 7) | 11 sur 13 sans écart ; API et chaînes en écart (voir plus bas) |
| contre-épreuve : C changé | 1 fonction en écart (`st_url`, message « invalid port number » raccourci) | 1 fonction en écart (`smj_fw_report`, clé `size` renommée) | (étapes 5 à 7) | |
| contre-épreuve : référence abîmée | | refusée (SHA-256 du `LISEZ-MOI.md`, `station-majour.sommes.tsv` changé d'un chiffre) | | |
| contre-épreuve : fichier lu changé | | refusé (`station-majour.lus`, un octet de `faux-exe.bin` changé) | | |

Les deux normes ensemble (gcc-14 puis clang-18, tout `station-c-un` deux fois) prennent 75 min sur
la machine de développement (4 cœurs, d'autres travaux en même temps). Au rejeu du socle, la ligne
« premier bloc en écart de st_garde_oubli » est attendue : elle porte sur ses entrées, que le
générateur tire lui-même ; ses sorties sont égales.

Socle et mises à jour se rejouent ensemble sous valgrind en 44 min.

**Deux bancs figés en écart sous valgrind** (pas sous gcc-14, clang-18 ni ASan ; deux passages,
même résultat ; aucun fichier de ces bancs ni de la Station C n'est touché par cette branche) :

- banc API, 32 écarts : la surveillance relève la machine tout de suite puis toutes les 10 s, et
  `cpu_pct` n'existe qu'au second relevé. La référence (Station Rust sans lanceur) répond avant le
  second relevé ; la Station C sous valgrind, une vingtaine de fois plus lente, après. D'où
  `cpu_pct` présent dans `/api/monitor` et une ligne de plus dans la table SNMP, qui décale tout le
  parcours SNMP (`snmp parcours 10` à `38`, `getbulk gros`) ;
- banc chaînes, 12 écarts (`ntrip-sbf-icy`, `ntrip-fin`, `ntrip-bizarre`, `erreurs`) : nombres
  de connexions, de trames et dernière erreur des entrées NTRIP et TCP, qui dépendent du temps
  passé avant le relevé.

Ce sont des dépendances au temps du banc sous un lanceur, pas des écarts de calcul. Correction à
faire dans un chantier à part, sans affaiblir le jugement sans lanceur : par exemple relever ces
points à un instant fixé par rapport aux relevés de la surveillance, ou les déclarer « non joués
sous un lanceur » comme `agents_avant_le_premier_pas`, ce qui demande l'avis du propriétaire
(c'est un essai de moins sous valgrind). D'ici là, `valgrind-station-c` échoue sur ces deux bancs ;
les autres bancs et les oracles sont rejoués sous valgrind par `make -i valgrind-station-c` ou
cible par cible.

### Ce qui bloque encore le retrait de `crates/station*` (phase 2), liste exacte après l'étape 8

1. **Dépendances Cargo hors de la Station** (inchangé, décisions 1 à 3 du propriétaire) :
   - `espace-rover/rover-core/Cargo.toml` : `station_core::backoff` (`hub.rs`, `corrections.rs`,
     `source.rs`) et `station_core::config::Secret` (`config.rs`) ;
   - `c_port/oracle-rover/Cargo.toml` : `station_core::backoff` (`services.rs`) ;
   - `fuzz/Cargo.toml` : cible `localcaster_request` (`station_core::localcaster::parse_request`) ;
   - `crates/hub/Cargo.toml`, dépendance d'essai : `tests/liaison_station.rs` (39 emplois) ;
   - `Cargo.toml` du dépôt : `crates/station-core` et `crates/station` membres du workspace ;
   - les neuf oracles `c_port/oracle-station*` dépendent de `station-core` : ils partent avec lui
     (le gel est final ; le refaire demandera de garder une copie de la branche).
2. **Fichiers lus en place par le générateur du socle, dans des dossiers qui partent** (le rejeu
   refuse de commencer s'ils manquent ou changent) :
   - `crates/station-core/tests/fixtures/station-master-quatre.toml` (ancien nom avant les valeurs fictives) : configuration d'essai dont le
     contenu peut venir d'une vraie installation ; **décision du propriétaire** : la recopier
     sous `station/tests/gel-socle/` telle quelle, ou la laisser partir (et refaire le gel du socle
     sans elle, ce qui demande le Rust) ;
   - `c_port/oracle-station/src/m_garde.rs` : sa liste d'hôtes contient une adresse du réseau du
     propriétaire, volontairement pas recopiée ; **décision du propriétaire** : même choix ;
   - `crates/gnss-engine/tests/data/tlsg-galileo-extrait.rnx` reste (gnss-engine ne part pas) ;
     `deploy/station/station.example.toml` reste.
3. **CI** : `c23-preuves.yml` ne lance pas les rejeux figés (ils tournent dans `normes-`, `asan-`,
   `valgrind-station-c` et `test-station`, sur la machine). Sa tâche « Station C contre Station
   Rust » et les chaînes complètes (`verif-station-chaine`, variante Rust) construisent encore la
   Station Rust. Les filtres de chemins de cinq workflows nomment `crates/station*` :
   `android.yml`, `c23-preuves.yml`, `fuzz.yml`, `caster-amont-informatif.yml`,
   `release-station.yml` (`crates/station-core/src/ui/**`).
4. **Ancienne interface** : la Station C embarque encore `crates/station-core/src/ui`
   (`station-reseau/gen_ui.py`, `ui_construire.py`, `ui_unique.py`, `station/station.mk`,
   `station/essai_sans_rust.sh`), lue aussi par `scripts/test-station-*-ui.cjs`,
   `scripts/test-station-animations.cjs`, `scripts/test-storage-ui.cjs`,
   `scripts/i18n-extract.mjs`, `scripts/separation-station/essai_tiers.py` et
   `tools/antennes_igs.py` (inchangé : décision 5 du propriétaire).
5. **Chaînes complètes « Station Rust contre Station C »** : ont encore besoin du programme Rust
   (la variante « Station C seule » tourne sans lui ; inchangé).
6. **Bancs figés de l'API et des chaînes sous valgrind** : écarts dus au temps (voir « Résultats »),
   à corriger avant de faire de `valgrind-station-c` une preuve d'entrée sans exception.

Plus rien ne bloque côté preuves de parité de la Station elle-même : les neuf oracles et tous les
bancs se rejouent sans le Rust.

## Étape 9 : données d'essai anonymisées, bancs indépendants du temps sous valgrind

Branche `travail/sans-rust-station-9`, partie de l'étape 8. Rien n'est retiré du Rust.

### Plus aucune donnée réelle lue par le générateur du socle

Les deux fichiers que le générateur du socle lisait en place, dans des dossiers qui partiront avec
le Rust (blocage 2 de l'étape 8), sont anonymisés (décision d’un agent) :

- `crates/station-core/tests/fixtures/station-master-quatre.toml` (ancien nom avant les valeurs fictives) : la configuration d'essai d'édition
  Master à quatre récepteurs reprenait la forme d'une vraie installation (nom de la station, points
  de montage, caster, numéros de série des récepteurs, marqueur RINEX). Tout est remplacé par des
  valeurs fictives (caster `127.0.0.10`, points de montage `BASE`, `BASE2`…, numéros de série
  inventés), même structure et mêmes cas (quatre chaînes, une sortie NTRIP suspendue, serveur TCP,
  RINEX, fichiers, alertes). La copie C
  `c_port/station/tests/gel-socle/station-master-quatre-recepteurs.toml` est lue par le générateur
  et par l'oracle Rust (`m_toml.rs`) ; l'essai Rust `mode.rs` suit les nouveaux noms (5 essais du
  module, verts). La graine du fuzz `station/fuzz/graines/st_tedit/master.toml`, copie de
  l'ancienne fixture, est remplacée par la nouvelle.
- `c_port/oracle-station/src/m_garde.rs` : la liste d'hôtes passe en `127.0.0.x` et en noms
  neutres ; elle est recopiée dans `station/tests/g_station7.c` (plus rien n'est lu en place dans
  `c_port/oracle-station`).

Dans le même oracle, les textes de `m_texte.rs` qui nommaient un caster réel prennent
`caster.example`, et l'adresse en commentaire de `deploy/station/station.example.toml` (lue par le
générateur) prend `192.0.2.8` (plage de documentation, comme le reste du fichier). L'export de la
Station contrôle désormais aussi les chemins `c_port/…` lus par les oracles
(`scripts/separation-station/chemins_oracles.py`) ; son essai 7 retire la copie C et l'export est
refusé, avec le chemin (vérifié).

Le socle est **refigé** (commit « gel : » seul `1d497916e`) : deux passages de l'oracle Rust
identiques, le second à +25 h ; le générateur C refait les entrées fonction par fonction ; même
nombre de cas (746 437, 85 fonctions, `st_garde_oubli` sur ses sorties seules comme avant). Fichiers
lus par le générateur du socle (`station-socle.lus`) : `deploy/station/station.example.toml`,
`crates/gnss-engine/tests/data/tlsg-galileo-extrait.rnx` (station EUREF publique, gnss-engine
reste) et `station/tests/gel-socle/*`. Plus aucun n'est sous `crates/station*` ni sous
`c_port/oracle-station*`.

**Autres données réelles trouvées** (`git grep` sur les oracles, les générateurs, les bancs et les
graines de la Station ; rien n'est changé ici, chaque point demande de refiger ce qu'il nourrit) :

| Où | Quoi | Lu par | À faire |
| --- | --- | --- | --- |
| `station-appairage/tests/g_appairage.c` et `oracle-station-appairage/src/m_pairing.rs` | adresse du hub du propriétaire, point de montage réel | générateur et oracle de l'appairage | remplacer dans les deux, refiger l'oracle de l'appairage avec le Rust |
| `station-reseau/tests/g_reseau.c` et `oracle-station-reseau/src/m_pairing.rs`, `m_monitor.rs` | adresse du hub du propriétaire, point de montage réel, « Centipede » | générateur et oracle du réseau | idem, refiger l'oracle du réseau |
| `station-diag/tests/g_diag.c` et `oracle-station-diag/src/m_agents.rs`, `m_backup.rs`, `m_system.rs` | caster réel dans une ligne d'agent, nom de la station du propriétaire, point de montage réel | générateur et oracle du diagnostic | idem, refiger l'oracle du diagnostic |
| `station-cli/tests/g_cli.c` et `oracle-station-cli/src/m_cli.rs` ; `station-miseenroute/tests/g_miseenroute.c` et `oracle-station-miseenroute/src/m_rtkbase.rs` | nom d'un vrai caster du réseau Centipède, caster public | générateurs et oracles de l'exécutable et de la mise en route | idem, refiger ces deux oracles |
| `station-chaines/tests/g_chaines.c` et `station-chaines/banc/chaines.py` (scénario « branchement ») | numéro de série réel d'un adaptateur FTDI | générateur des chaînes, banc des chaînes figé | idem, refiger l'oracle et le banc des chaînes |
| `station-cli/banc/cli.py` (`svr_addr_b`, `svr_addr_a`) | adresse du réseau du propriétaire, nom d'un vrai caster | banc de l'exécutable figé | idem, refiger ce banc |
| `station-paquet/banc/essai-station.sh` | forme de la configuration réelle (noms, points de montage) | banc d'installation (pas un générateur) | reprendre la fixture anonymisée |
| messages de la Station (`st_session.c`, `st_api_pairing.inc`, `st_pairing.c`, et leurs pendants Rust) | adresse du hub du propriétaire donnée en exemple dans des messages d'erreur | Station C (parité au texte près avec le Rust) | changer l'exemple dans le C et le Rust ensemble, avec les oracles concernés |

Fait dans cette étape : l'essai « host ip » du banc API envoie `127.0.0.54` au lieu d'une adresse
du réseau du propriétaire (référence refaite avec le Rust, deux passages : identique octet pour
octet, l'en-tête envoyé n'y est pas écrit). `gel-socle/chaines-brutes.txt` (textes de `config.rs` & co.) ne nomme qu'un caster fictif en
`.example` ; `tlsg-galileo-extrait.rnx` est une station publique d'EUREF.

### Bancs figés de l'API et des chaînes sous valgrind

- **Banc API** : avant le parcours SNMP et les questions, le banc attend que chaque station ait
  relevé la machine deux fois (`cpu_pct` présent dans `GET /api/monitor`, lecture seule non
  comparée, seulement quand la lecture n'est pas protégée). Avant ce second relevé, `/api/monitor`
  n'avait pas de `cpu_pct` et la table SNMP avait une ligne de moins : la réponse disait seulement
  si la question tombait avant ou après lui. Après lui, la forme ne change plus. Rien n'est retiré
  de ce qui est comparé. Référence refaite avec la Station Rust seule (commit « gel : » seul
  `2e09319ce`), deux passages identiques octet pour octet (le second, banc et stations à +25 h) ;
  programme Rust identique à celui des autres références (même SHA-256) ; 766 points (un de plus :
  la ligne « processeur » de la table SNMP).
- **Banc des chaînes** : sous un lanceur, tout le banc était ralenti (attentes × 3) mais pas les
  stations : les reprises des entrées (2 s, 4 s, 8 s…), des sources NTRIP et le silence d'une
  chaîne suivie (5 s) tombaient alors à d'autres moments par rapport aux relevés (nombres de
  connexions, de trames, dernière erreur, ordre des requêtes reçues par un faux caster). Désormais,
  sous un lanceur, la cadence des pairs (faux récepteurs, faux casters, ports série) est ralentie du
  même facteur, et l'horloge de chaque station lancée aussi (libfaketime, vitesse 1/3, horloge
  monotone comprise, aux deux places) : vue de la station, la scène se déroule comme sans lanceur.
  Sans lanceur, rien ne change : la référence est **inchangée**.
- **Machine fictive** (`station/machine_banc.c`) : charge fixe et basse pour `/proc/loadavg`. Le
  premier rejeu de cette étape a échoué au banc du diagnostic (12 écarts) : la machine, chargée par
  d'autres travaux (9,5 sur 5 min pour 4 processeurs), faisait lever à la Station C l'alerte
  « charge », absente de la référence. Les valeurs de charge restaient masquées ; seule l'alerte,
  qui dépendait de la machine, disparaît (vérifié : charge 0,25 vue par la Station C et la Station
  Rust). Aucune référence à refaire.

Aucune valeur n'a été déclarée « dépendante du temps » : il n'en restait pas.

### Résultats (18/12/2026, sans cargo dans le PATH)

| Passage | Résultat |
| --- | --- |
| gel du socle, oracle Rust deux fois (la seconde à +25 h), générateur C contre l'oracle | identiques, mêmes entrées fonction par fonction |
| gel du banc API, Station Rust deux fois (la seconde à +25 h) | références identiques octet pour octet |
| banc API seul, Station C, sans lanceur | 0 écart |
| banc API seul, Station C sous valgrind | 0 écart, aucune erreur valgrind |
| banc des chaînes seul, Station C sous valgrind (référence inchangée) | 0 écart, aucune erreur valgrind (11 min 30 s) |
| `make normes-station-c`, gcc-14 (tout `station-c-un`) | vert : 9 oracles « GEL : IDENTIQUE », 13 bancs, firmware et diagnostic à 0 écart |
| `make normes-station-c`, clang-18 | vert : 9 oracles « GEL : IDENTIQUE », 13 bancs, firmware et diagnostic à 0 écart (les deux normes : 2 × 9 oracles identiques, API et chaînes deux fois à 0 écart sans lanceur) |
| essai de l'export (`chemins_oracles.py`) : copie C retirée / export normal | refusé avec le chemin / bon (53 chemins présents) |
| essais Rust `mode::` de station-core | 5 sur 5 verts |

### Pas fait à cette étape (forfait de la semaine presque épuisé)

- `make asan-station-c` et `make valgrind-station-c` complets **non relancés** après ces
  changements : à faire en séquence (les bancs prennent des ports sur 127.0.0.1). Sous valgrind,
  seuls les bancs API et chaînes ont été rejoués (une fois chacun, seuls) ; la demande était deux
  passages sous valgrind : le second reste à faire, par `valgrind-station-c`.
- **Oracle réseau sous valgrind** (point c de l'étape 8) : pas rejoué ; il passe par
  `valgrind-station-c` (ou `make BUILD=… STC_LANCE="valgrind …" GO_ORACLES=station-reseau
  gel-oracles-station-un`).
- Données réelles des autres oracles et bancs figés (tableau plus haut) : listées, pas changées.

### Ce qui bloque encore le retrait de `crates/station*` (phase 2), liste exacte après l'étape 9

Les preuves de la Station elle-même ne demandent plus le Rust : les neuf oracles et tous les bancs
se rejouent sans lui, sous gcc-14, clang-18, ASan et valgrind, et plus aucun fichier lu par un
générateur n'est sous `crates/station*` ou `c_port/oracle-station*`. Ce qui reste :

1. **Rover Rust** (`espace-rover/rover-core/Cargo.toml`, dépendance `station-core`) : emploie
   `station_core::backoff` (`Backoff`, `Cause`, `classify`, `jitter`, `STABLE_AFTER` dans
   `source.rs`, `hub.rs`, `corrections.rs`) et `station_core::config::Secret` (`hub.rs`,
   `config.rs`). **À faire** : décision 1 du propriétaire (le rover Rust reste-t-il ?). S'il reste,
   déplacer ces deux petits modules (règles de reconnexion du document 7 du contrat d'API, secret
   lu dans un fichier) dans une crate partagée hors de `crates/station*` (par exemple à côté de
   `crates/ntrip`), dans une PR à part, sans en changer le code, et faire dépendre le rover de
   cette crate ; s'il part au profit du rover C, la dépendance part avec lui.
2. **Oracle du rover C** (`c_port/oracle-rover/Cargo.toml`) : `station_core::backoff` dans
   `services.rs`. **À faire** : même crate partagée que le point 1 (un changement de chemin dans
   `Cargo.toml`), ou figer cet oracle comme ceux de la Station (générateur C des entrées, deux
   passages, commit « gel : ») avant de retirer le Rust du rover.
3. **Fuzz Rust** (`fuzz/Cargo.toml`, cible `localcaster_request` :
   `station_core::localcaster::parse_request`) et `fuzz.yml` (filtre de chemins
   `crates/station-core/src/localcaster.rs`). **À faire** : retirer cette cible avec
   `crates/station*` ; la lecture des requêtes du caster local est fuzzée en C
   (`station-chaines/fuzz/fz_chaines.c`, cible `sc_lc_requete`, son équivalent C) ; garder les
   autres cibles de `fuzz/`.
4. **Essais du hub Rust** (`crates/hub/Cargo.toml`, dépendance d'essai `station-core` ;
   `crates/hub/tests/liaison_station.rs`, 39 emplois de `station_core`) : la liaison
   Station ↔ hub est essayée avec la Station Rust. **À faire** : réécrire cet essai contre la
   Station C (exécutable lancé sur 127.0.0.1, comme le banc `station-reseau/banc/hub.py`) ou le
   déplacer dans le banc du hub C ; décision 3 du propriétaire.
5. **Workspace Cargo** (`Cargo.toml` du dépôt : membres `crates/station-core` et
   `crates/station`) et **neuf oracles** `c_port/oracle-station*` (dépendent de `station-core`).
   **À faire** : les retirer dans la même PR que `crates/station*` ; les gels sont finaux (les
   refaire demandera de rouvrir la branche d'avant le retrait).
6. **Ancienne interface** `crates/station-core/src/ui` (16 fichiers de données, pas du Rust),
   embarquée par la Station C (`station-reseau/gen_ui.py`, `ui_construire.py`, `ui_unique.py`,
   `station/station.mk`, `station/essai_sans_rust.sh`) et lue par
   `scripts/test-station-*-ui.cjs` (six essais), `scripts/test-station-animations.cjs`,
   `scripts/test-station-antennes-igs.cjs`, `scripts/test-storage-ui.cjs`,
   `scripts/i18n-extract.mjs`, `scripts/separation-station/essai_tiers.py`,
   `tools/antennes_igs.py` et le filtre de chemins de `release-station.yml`. **À faire** :
   décision 5 du propriétaire ; si elle reste servie, la déplacer telle quelle dans
   `c_port/station-reseau/ui-ancienne` (étape 3) et changer ces chemins dans la même PR ; si elle
   part, retirer son service et ces essais.
7. **CI** : filtres de chemins `crates/station*` dans `android.yml`, `c23-preuves.yml`, `fuzz.yml`,
   `caster-amont-informatif.yml`, `release-station.yml` ; la tâche « Station C contre Station Rust »
   et les chaînes complètes Rust contre C (`verif-station-chaine`, variante Rust) de
   `c23-preuves.yml` construisent la Station Rust ; les rejeux figés ne tournent pas en CI.
   **À faire** : dans la PR du retrait, retirer ces filtres et la tâche Rust contre C, et ajouter
   à `c23-preuves.yml` une tâche `make test-station-c` (rejeux figés sans Rust).
8. **Données réelles dans d'autres oracles et bancs figés** (tableau plus haut) : **fait** dans la
   PR « B » (section suivante) pour l'appairage, le réseau, le diagnostic, les chaînes et les bancs
   de l'appairage, des chaînes, de l'exécutable et de l'API. Restent seulement deux noms de casters
   **publics** dans les oracles de l'exécutable et de la mise en route (décision du propriétaire,
   section suivante).

## PR « B » : valeurs fictives dans les générateurs et les références figées

Branche `travail/sortie-rust-station-b`, partie de la PR « A » et fusionnée avec
`travail/lot-station-4` (valeurs fictives, ST-12/ST-14, banc RINEX). Les adresses du réseau du
propriétaire, les points de montage réels, le numéro de série réel d'un adaptateur et le nom de sa
station sont remplacés par les valeurs fictives (`192.0.2.8`, `EXA`/`EXA1`, `FX000001`,
« Station B ») dans les générateurs, puis les références touchées sont refigées **une seule fois**
avec le Rust comme oracle, dans des commits « gel : » qui ne contiennent que les références.

**Garde** (`scripts/separation-station/valeurs_reelles.py`) : lit aussi les fichiers gzip (les bancs
figés), décode les corps en base64 qu'ils contiennent et reconnaît la forme d'expression régulière
(points échappés) ; `--essai` : 30 cas, tous bons ; `arbre HEAD` : aucune valeur réelle dans
1405 fichiers. Elle a trouvé une dernière adresse du hub dans l'expression régulière de traduction
de `crates/station-core/src/ui/i18n-en.js` : le message des deux Stations porte l'adresse fictive
depuis #411, la traduction anglaise ne s'appliquait donc plus ; corrigée (défaut présent aussi sur
`main`).

**Oracles** (nombre de cas avant → après, aucun ne perd de cas) :

| Oracle | Avant | Après | Fonctions dont la référence change |
| --- | --- | --- | --- |
| appairage | 48000 | 48000 | `sa_claim`, `sa_decision`, `sa_extra`, `sa_fingerprint`, `sa_invitation`, `sa_paired`, `sa_poll` (valeurs seulement) |
| chaînes | 22000 | 22000 | `sc_hotplug` (numéro de série) |
| diagnostic | 30697 | 30697 | `sd_ag_outkind`, `sd_bk_slug`, `sd_logs` (valeurs) ; `sd_bk_run` (voir plus bas) |
| réseau | 184300 | 184300 | `st_mon_cond`, `st_mon_hist`, `st_pair_norm`, `st_snmp_answer`, `st_snmp_objects` (valeurs) |

Un second gel indépendant a donné les mêmes fichiers, sauf les entrées de `sd_bk_run` (clé d'âge
tirée au hasard, fonction jugée sur ses sorties seules). RINEX, exécutable, mise en route, socle et
mises à jour sont gardés tels quels (rien de réel dedans ; RINEX refiger pour essai : sorties
identiques).

**Écart au-delà des valeurs, imposé par la fusion du lot 4** : `h_backup.c` du lot 4 lit un bit de
plus (le piège ST-14) ; le générateur du diagnostic l'écrit désormais dans `sd_bk_run`
(`sb_b(&in, with_dir && k % 10 == 8)`), sans quoi le rejeu lisait mal ses entrées.

**Bancs figés** (points avant → après, deux passages du Rust identiques, binaire Rust refait) :

| Banc | Avant | Après | Changement |
| --- | --- | --- | --- |
| appairage (apply) | 336 | 336 | 1 point, valeur |
| exécutable (cli) | 1780 | 1780 | 11 points, valeurs |
| chaînes | 82 | 88 | le scénario « rinex-nom » prévu par la PR « A » entre dans la référence ; ports renumérotés, valeurs |
| API | 766 | 766 | 10 points, valeurs et longueurs de corps (fichiers de l'interface du lot 4) |

Le banc API n'écrit plus, au gel, les 5 points de l'écart voulu de la racine Vigie (jamais
rejoués) ; la déclaration « pas encore dans la référence » de rinex-nom est retirée
de `station/ecarts_c.json`.

**Preuves** (gcc-14 et clang-18, `make normes-station-c`) : les neuf oracles « GEL : IDENTIQUE »
sous les deux compilateurs (mise en route 30400, appairage 48000, RINEX 1076, exécutable 49000,
chaînes 22000, diagnostic 30697, réseau 184300, socle 746437, mises à jour 82556) ; tous les bancs
figés à 0 écart (API 931 comparaisons, alertes 216, hub 260, appairage 357, chaînes 115, mise en
route 345, exécutable 1869, firmware 280, baux 43, mises à jour 89, manuelle 139, receiver_job 225,
maintenance 55, firmware des récepteurs 176, diagnostic 505) ; `make essai-gel-bancs-station` :
8 contre-épreuves, 0 échec ; `make normes-station-reseau` (Rust contre C, en direct, gcc-14 et
clang-18) : réseau 184300 cas, 0 écart, IDENTIQUE ; banc API 922, alertes 216, hub 262, 0 écart.

**Reste, à décider par le propriétaire** : les oracles de l'exécutable et de la mise en route
gardent deux noms de casters **publics** (celui du réseau Centipède et un caster public mondial)
comme textes d'essai ; ce ne sont pas des données du propriétaire, la garde ne les cherche pas, et
les refiger demanderait le Rust avant son retrait.

