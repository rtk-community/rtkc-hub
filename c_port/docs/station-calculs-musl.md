# Station C des paquets (musl) : calculs et parité au bit près

Demande : le corpus du socle (746 437 cas, oracle Rust sur x86_64 **glibc**) rejoué par la Station C
**statique musl** des paquets donnait 10 625 écarts sur x86_64 et 13 260 sur armv7 (relevé de
l'étape 2 bis, `station-sortie-du-rust.md`). Trouver la cause exacte, choisir une solution sans
élargir aucune tolérance, et prouver 0 écart.

Branche `travail/station-calculs-musl` (partie de `travail/sans-rust-station-2b-suites`),
16/12/2026. Mesures faites sur la machine de travail (Ubuntu 24.04, glibc 2.39, processeur x86_64
avec FMA), aarch64 et armv7 émulés par qemu-user 8. Rien n'a touché la station d'essai ni le serveur d'essai.

## Ce qu'il faut retenir

1. **Les écarts ne viennent pas du port.** Ils viennent de la bibliothèque C : quatre fonctions
   mathématiques (`sin`, `cos`, `atan2`, `hypot`, plus `exp` et `pow` une fois chacune) qui rendent,
   pour certains arguments, le flottant voisin (1 ULP, jamais plus), et un texte d'erreur
   (`strerror`) différent entre musl et glibc.
2. **`st_config_parse` (192 écarts) ne dépend pas de la lecture** : quand la position de la base est
   donnée en latitude, longitude et hauteur (réglages repris de RTKBase), la lecture calcule aussi
   sa position ECEF (`st_station_position_ecef`, `st_config.c:1421`, `gc_llh_to_ecef`), donc `sin`
   et `cos`. Toutes ses différences sont sur ces trois nombres (1 ou 2 ULP).
3. **Aucune position ne change à une précision utile** : les plus grandes différences sont de
   3·10⁻¹⁴ degré en latitude et longitude (quelques nanomètres), 8·10⁻⁸ m en hauteur, 9·10⁻¹⁰ m en
   ECEF, 5·10⁻⁸ m sur le décalage médian de `st_sky`. Elles se voient seulement dans les derniers
   chiffres des nombres écrits en entier (JSON de l'API, réglages réécrits). Une seule différence
   est lisible par une personne : un message d'erreur (`strerror`).
4. **Glibc n'est pas une référence stable** : sur la même machine x86_64, la glibc donne 1 566
   résultats différents selon qu'elle utilise ou non les instructions FMA du processeur ; la glibc
   des Raspberry Pi 32 bits (armhf) donne ces mêmes 1 566 différences, celle des Pi 64 bits (aarch64)
   610 autres (`hypot`). Musl, lui, donne **les mêmes résultats sur les trois architectures**.
5. **Choix : option (c), la parité « même bibliothèque C »** : les paquets musl sont comparés à
   l'oracle Rust **construit pour musl**, c'est-à-dire au Rust tel qu'il était publié (les anciens
   paquets Rust étaient tous `*-musl`, `release-station.yml` jusqu'à l'étape 2). Aucun calcul de la
   Station n'est changé, aucune tolérance n'est ajoutée ; la parité glibc (CI, machines de travail)
   reste ce qu'elle était. Preuve plus bas.

## 1. Mesure : quelles fonctions, combien d'ULP

### Méthode

- Corpus : sortie de l'oracle Rust glibc (`make corpus-station`), réduite aux six fonctions en cause
  et aux trois `st_capacity_*` (86 474 cas).
- Le programme d'essai du socle est relié deux fois (clang 18, mêmes objets, `-ffp-contract=off`
  comme toute la Station) : contre la glibc de la machine et contre musl 1.2.5 (Alpine 3.22,
  statique), avec `-Wl,--wrap=` sur `sin cos tan asin acos atan atan2 exp log log1p pow hypot
  sincos` ; chaque triplet (fonction, arguments, résultat) distinct est relevé.
- Les 2 739 654 appels relevés sous glibc sont ensuite **rejoués** (mêmes arguments, au bit près) par
  un petit programme statique lié à chaque bibliothèque C, natif ou sous qemu : on compte les
  résultats différents et leur distance en ULP.
- Programmes de mesure jetables, hors du dépôt (relevé par `--wrap`, rejeu, comparaison en Python,
  arrondi correct vérifié avec mpmath 1.3.0 à 200 bits).

### Appels rejoués (référence : glibc 2.39 x86_64 avec FMA, celle de l'oracle)

| Bibliothèque C | `sin` (1 216 385 appels) | `cos` (1 182 231) | `atan2` (334 380) | `hypot` (4 332) | `exp` (2 179) | `pow` (2 179) | Total |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| glibc 2.39 x86_64, FMA (oracle) | 0 | 0 | 0 | 0 | 0 | 0 | **0** |
| glibc 2.39 x86_64, FMA coupé (`GLIBC_TUNABLES=glibc.cpu.hwcaps=-FMA,-AVX2,-FMA4`) | 723 | 744 | 97 | 0 | 1 | 1 | **1 566** |
| glibc armhf (Debian 12 2.36, Debian 13 2.41, Raspberry Pi OS 32 bits 2.36 `rpi1` et 2.41 `rpi1`) | 723 (+2 NaN) | 744 (+2 NaN) | 97 | 0 | 1 | 1 | **1 570** |
| glibc aarch64 (Debian 12 2.36, Debian 13 2.41, Raspberry Pi OS 64 bits 2.41 `rpt2`) | 0 (+2 NaN) | 0 (+2 NaN) | 0 | 610 | 0 | 0 | **614** |
| musl 1.2.5 x86_64 | 37 221 | 38 362 | 57 947 | 610 | 1 | 1 | **134 142** |
| musl 1.2.5 aarch64 | 37 221 (+2 NaN) | 38 362 (+2 NaN) | 57 947 | 610 | 1 | 1 | **134 146** |
| musl 1.2.5 armv7 | 37 221 (+2 NaN) | 38 362 (+2 NaN) | 57 947 | 610 | 1 | 1 | **134 146** |

Toutes les différences sont de **1 ULP**. Les « NaN » sont `sin(±∞)` et `cos(±∞)` : même NaN, signe
différent (x86 rend le NaN négatif, ARM le positif : c'est le processeur, pas la bibliothèque) ;
aucune sortie du corpus n'en dépend (preuve du § 4 : 0 écart sur aarch64 et armv7, hors § 3).

Arrondi correct (échantillons de 3 000 appels différents entre glibc et musl, mpmath) : glibc est
correctement arrondie dans 2 943 cas de `sin` sur 3 000, musl dans 57 ; `cos` 2 954 et 46 ; `atan2`
2 993 et 7 ; `hypot` 6 et 0 (sur 6). Parmi 3 000 appels **identiques**, glibc n'est pas correctement
arrondie 6 fois pour `sin` et `atan2`, 1 fois pour `cos`. Ni l'une ni l'autre n'est donc une
fonction « exacte » qu'on pourrait réécrire à l'identique.

### Écarts du corpus sous musl x86_64, par fonction

| Fonction | Cas | Écarts | Cause | Ce qui diffère | Visible ? |
| --- | ---: | ---: | --- | --- | --- |
| `st_position_report` | 24 016 | 10 205 | `sin`, `cos`, `atan2` (`gc_llh_to_ecef`, `gc_ecef_to_llh`) | derniers chiffres des nombres du JSON : latitude et longitude ≤ 1,4·10⁻¹⁴ degré, hauteur ≤ 1,9·10⁻⁹ m, ECEF ≤ 9,3·10⁻¹⁰ m | non (sous le micromètre) ; seuls les nombres écrits en entier (API) diffèrent |
| `st_sky` | 48 | 24 | `sin`, `cos`, `atan2` dans le calcul autonome (SPP) répété, qui amplifie l'écart | `median_enu_m` (décalage médian de la position autonome) : ≤ 5,3·10⁻⁸ m | non ; azimut et élévation (au dixième de degré) identiques |
| `st_config_parse` | 30 015 | 192 | `sin`, `cos` : position ECEF calculée depuis la latitude, la longitude et la hauteur (voir plus haut) | position ECEF, 1 ou 2 ULP (≤ 9,3·10⁻¹⁰ m) | non ; elle part en RTCM 1005 au 0,1 mm |
| `st_position_view` | 6 000 | 142 | `atan2`, `sin`, `cos` | `llh` du JSON : latitude et longitude ≤ 2,9·10⁻¹⁴ degré, hauteur ≤ 8,1·10⁻⁸ m | non (sous le micromètre) |
| `st_shifted` | 5 995 | 45 | `sin`, `cos` (position décalée après une correction de la base) | ECEF, 1 à 4 ULP (cas tirés jusqu'à 10²⁹⁹ m par l'oracle) | non |
| `st_rinex_journal` | 400 | 17 | **`strerror`** : erreur 40 (`ELOOP`) | texte : glibc « Too many levels of symbolic links », musl « Symbolic link loop » | **oui** : texte du journal des fichiers RINEX |
| **Total** | | **10 625** | | | |

Sur armv7, s'y ajoutent les cas où l'oracle 64 bits tire un nombre de cœurs ou de récepteurs
au-delà de 2³² − 1 (`st_capacity_evaluate`, `st_capacity_current`) : voir § 3.

## 2. Choix technique

| Option | Mesure qui décide | Verdict |
| --- | --- | --- |
| (a) fonctions mathématiques propres au port, identiques à glibc | glibc n'est pas correctement arrondie (§ 1) : une fonction correctement arrondie (CORE-MATH, par exemple) s'écarterait de glibc sur environ 0,2 % des appels ; reproduire glibc au bit près demande de recopier ses algorithmes (code LGPL d'IBM pour `sin`, `cos`, `atan2`) **et** les fusions multiplication-addition que GCC a choisies en la compilant pour x86_64 avec FMA (1 566 résultats en dépendent) : invérifiable hors du corpus, contraire à « notre propre code » (AGENTS.md § 4 quater) | **écartée** : ne peut pas être prouvée identique à glibc en général |
| (b) paquets liés à glibc pour Raspberry Pi OS | glibc armhf : 1 570 différences ; glibc aarch64 : 614 (`hypot`) ; glibc x86_64 sans FMA : 1 566 ; et le résultat changerait avec la glibc installée sur chaque Pi | **écartée** : ne donne 0 écart sur aucune cible Raspberry Pi |
| (c) parité « même bibliothèque C » : oracle Rust construit pour musl | musl donne les mêmes résultats sur x86_64, aarch64 et armv7 (§ 1) ; le Rust lié à musl appelle les mêmes `sin`, `cos`, `atan2`, `hypot`, `strerror` que la Station C ; c'est **le Rust tel qu'il était publié** (paquets `*-musl`) | **retenue** : 0 écart attendu, sans changer un calcul ni une tolérance ; preuve § 4 |

Ce que l'option (c) ne change pas : la parité glibc (`make test-station`, CI `c23-preuves`) reste la
même, contre le même oracle glibc. Les paquets ne sont pas « réglés » sur le corpus : aucun code de
la Station n'est modifié.

## 3. armv7 : nombre de cœurs et de récepteurs (écart d'architecture déclaré)

`cores` et `receivers` sont des `usize` en Rust, des `size_t` en C : 32 bits sur armv7. L'oracle,
construit pour x86_64, tire des valeurs jusqu'à 2⁶⁴ − 1, qu'une Station 32 bits (Rust ou C) ne peut
pas représenter. C'est le comportement voulu en 32 bits : sur une vraie Station, ces nombres viennent
de `sysconf(_SC_NPROCESSORS_ONLN)` et du nombre de chaînes, toujours petits.

- **Le programme d'essai ne tronque plus en silence** : `h_base.c` lisait ces valeurs par
  `(size_t)tr_u(in)`, qui gardait en 32 bits les 32 bits de poids faible. Une valeur au-delà de
  `SIZE_MAX` est maintenant refusée (« entrée mal lue ») : le cas compte comme écart, il n'est pas
  masqué. Sur 64 bits, rien ne change (`SIZE_MAX` = 2⁶⁴ − 1).
- **Essai propre au 32 bits** `station/tests/c_capacite32.c` (contrôles propres au C, lancés par
  `--c-seul` et après chaque corpus) : cœurs et récepteurs à `SIZE_MAX` écrits exactement (JSON et
  message), 0 cœur ramené à 1 pour la division ; mémoire, trames perdues et latence au-delà de 2³²
  exactes (2³² Mo libres n'est pas replié à 0) ; `/proc/meminfo` au-delà de 2³² kB exact, au-delà de
  2⁶⁴ refusé ; machine réelle (qemu-arm) : cœurs = `sysconf` ; cinq chaînes actives = cinq
  récepteurs. Résultat : armv7 (qemu-arm) 274 contrôles C, 0 échec ; x86_64 et aarch64 275, 0 échec.
- **Contre-épreuve** : la même Station avec une troncature 32 bits volontaire (`(size_t)` dans la
  lecture de `/proc/meminfo` et l'écriture de la mémoire libre) : **3 échecs** sur armv7.
- `parite_musl.sh` compte à part, dans le flux de l'oracle, les lignes dont les cœurs ou les
  récepteurs dépassent 2³² − 1, et exige que les écarts armv7 soient **exactement** ces lignes
  (même ensemble de numéros de ligne).

## 4. Preuve

`make test-station-musl MUSL_RACINE_X86_64=… MUSL_RACINE_AARCH64=… ARMV7_RACINE=…`
(`station/parite_musl.sh`) :

1. construit l'oracle du socle pour `x86_64-unknown-linux-musl` (Rust de la Station, ring compilé
   par clang 18 contre la racine Alpine) ;
2. construit le programme d'essai du socle, statique musl, clang 18 `-Werror`, pour chaque racine
   donnée ;
3. lit **une fois** la sortie de l'oracle et la donne en même temps aux trois programmes d'essai
   (natif, qemu-aarch64, qemu-arm) : le corpus (plus d'un Go) n'est jamais écrit ; son empreinte
   SHA-256 est notée ;
4. exige 0 écart sur x86_64 et aarch64, et sur armv7 les seuls écarts déclarés au § 3.

### Résultat du 16/12/2026

Commit de base `d76271e1f` (`travail/sans-rust-station-2b-suites`) et cette branche ; Rust 1.100.1
(`x86_64-unknown-linux-musl`, statique) ; racines Alpine 3.22 (musl 1.2.5-r13) de
`station-paquet/construire.sh` ; qemu-user 8.

| | x86_64 (natif) | aarch64 (qemu-aarch64) | armv7 (qemu-arm) |
| --- | ---: | ---: | ---: |
| Cas comparés | 746 437 | 746 437 | 746 437 |
| Écarts | **0** | **0** | 2 635 (`st_capacity_evaluate` 1 989, `st_capacity_current` 646) |
| Écarts hors des cas déclarés (§ 3) | — | — | **0** : les 2 635 écarts sont exactement les 2 635 lignes déclarées (même ensemble de numéros) |
| Contrôles propres au C | 64 358, 0 échec | 64 358, 0 échec | 64 357, 0 échec |

Corpus de l'oracle musl : 746 437 lignes, SHA-256
`588856d050dfb7473f91f1d4772f590a0114102ccfc168d8bb0e6da40f5c0278` (lu une fois, jamais écrit).
Les fonctions en cause avec la glibc (`st_position_report`, `st_sky`, `st_config_parse`,
`st_position_view`, `st_shifted`, `st_rinex_journal`) sont toutes à 0 écart sur les trois
architectures.

Autres contrôles de la branche (code touché : `station/tests/c_capacite32.c`,
`station/tests/h_base.c`, `station/tests/c_station.c`, le script et la cible ; aucune source de la
Station) :

- normes : programme d'essai du socle construit avec gcc-14 et clang 18 (`-std=c23 -Wall -Wextra
  -Wpedantic -Werror`, glibc) et clang 18 pour musl x86_64, aarch64 et armv7 : sans avertissement ;
  `--c-seul` : 275 contrôles, 0 échec (274 sur armv7, qui n'a pas `__int128`) ;
- ASan et UBSan (clang 18, fuites comprises) : `--c-seul` et les 20 000 cas `st_capacity_*` du corpus
  glibc : aucune erreur, 0 écart ;
- valgrind (fuites comprises) : 2 000 cas `st_capacity_*` et `--c-seul` : aucune erreur ;
- fuzz : rien à faire, aucune entrée extérieure de la Station n'est touchée (le programme d'essai
  seulement).

### Ce que ça ne prouve pas

- La parité glibc du corpus (`make test-station`) n'a pas été relancée ici : le corpus glibc de la
  machine de travail date du 15/12 et a été fait avec un autre Rust que 1.100.1 (115 écarts
  `st_unicode` et `st_debug_str` déjà expliqués par le commit `9ff3d223f`) ; aucune source de la
  Station n'a changé dans cette branche.
- aarch64 et armv7 sont émulés (qemu-user), pas essayés sur un vrai Raspberry Pi ; l'émulation des
  flottants de qemu suit IEEE 754 (mêmes résultats musl sur les trois architectures, § 1), mais
  aucune Station réelle n'a été lancée.
- L'oracle musl n'a été construit que pour x86_64 : sur armv7, les cas `st_capacity_*` sont comparés
  à la sortie 64 bits (§ 3) et non à un oracle Rust 32 bits.
- `make test-station-musl` n'est dans aucun workflow : l'ajouter à `release-station.yml` ou à
  `c23-preuves.yml` coûte des minutes d'Actions (environ 48 min sur la machine de travail chargée,
  dont la construction de l'oracle) : **décision du propriétaire**.
