# Cœur réseau en C (`mnet-etat`)

Porte de sortie du cœur réseau : le même état que
`gnss-vrs repetition fabrique --etat`, en **C23**, **au bit près** du Rust,
sans autre dépendance que la libc et la libm pour le calcul GNSS (pthread,
dans la libc, pour la frontière `gnss_net.h`). Ni MRTKLIB, ni LAPACK, ni
BLAS. La version Rust reste la référence.

Le calcul est celui de `c_port` (`../../c_port`, `libgnss_codec.a` et
`libgnss_engine.a`), port C23 de gnss-codec et gnss-engine prouvé au bit
près contre l'oracle Rust : `NetCore` (`ge_netrtk` : réduction, voie large,
voie étroite, LAMBDA, maillage de Delaunay, fermeture de **tous** les
triangles, `corrections_from`), le temps, la lecture des RINEX
d'observations et de navigation. Ce dossier n'ajoute que le pilote
(`src/reseau.c`, la lecture et la boucle de `fabrique`), le programme
`mnet-etat`, la frontière `gnss_net.h` et les preuves. Le `Makefile`
construit c_port dans `build/` : rien n'est téléchargé.

```bash
make -C c/rtkc-net -j4             # gcc-14
make -C c/rtkc-net -j4 CC=clang    # clang 18
cmake -S c/rtkc-net -B build-cmake -DCMAKE_C_COMPILER=gcc-14 && cmake --build build-cmake -j4
```

Lancer. Les bases de `--bases` (dans l'ordre de `coordonnees.csv`, comme
`fabrique`), maillées comme le Rust (Delaunay, liaisons de 100 km au plus),
rapportées à `--maitre`. La portée part du repère publié de
`coordonnees.csv` plus le décalage d'antenne H/E/N du RINEX.

```bash
c/rtkc-net/mnet-etat --simule DOSSIER --etat etat.csv --maitre B001 \
  --bases B001,B002,B003 --debut-h 10 --heures 1 [--bits etat.bits]
c/rtkc-net/mnet-vidage DOSSIER B001,B002,B003 > vidage.txt
```

`--bits` écrit l'état complet en pleine précision, chaque base prise tour à
tour comme maîtresse (ce que rend `gnss_net_state`) : `sec_gps maîtresse
base sauts sat ferme wl n1 el iono nondisp tropo sigma_iono sigma_nondisp`,
les réels en bits IEEE 754 (16 chiffres hexadécimaux), au format de
l'oracle. `mnet-vidage` parcourt un rejeu par l'interface publique
`gnss_net.h`, réels en `%a`.

## Parité au bit près avec l'oracle Rust

`oracle/` est un projet Cargo séparé (espace de travail vide, son propre
`Cargo.lock`, versions de celui de la racine), qui dépend de
`../../../crates/gnss-engine`. Il refait la lecture et la boucle de
`fabrique` (recopiées : elles sont privées au crate gnss-vrs, qui n'est pas
modifié) et écrit le même fichier `--bits`. Son CSV est identique, octet pour
octet, à celui de `gnss-vrs repetition fabrique --etat` (vérifié sur cinq
réseaux, maillage 2 × 2 compris), ce qui valide la recopie.

```bash
make oracle                               # cargo build --release --offline --locked
make parite TRAVAIL=/tmp/mnet-jeux        # preuves/oracle.sh puis preuves/bits.py
```

Résultat sur 18 réseaux simulés (`preuves/ancien-nouveau.sh` les crée ;
triangles de 10 à 50 km, maillage 2 × 2, pas de 1 à 60 s, de 45 min à 24 h,
GPS seul, Galileo seul, GERC, sans E5a sur toutes ou une base, sans L5,
ionosphère forte et sauts, bruit fort, fenêtre partielle, autre maîtresse) :
**864 870 lignes, 8 648 700 valeurs comparées (5 189 220 réels en bits,
3 459 480 entiers), 0 écart**, avec gcc-14 comme avec clang 18. Aucune
tolérance n'a servi (la seule admise serait deux NaN). Les fichiers sont
identiques octet pour octet sauf `maitre-b002`, où les maîtresses sont
énumérées dans l'ordre de `--bases` (B002 d'abord) et non dans celui de
`coordonnees.csv` : mêmes lignes, autre ordre.

Le CSV (`preuves/rust.sh`, contre `gnss-vrs repetition fabrique --etat`) est
identique octet pour octet sur les 18 réseaux, maillage 2 × 2 compris
(279 340 + 6 709 lignes).

## Ce qui a changé depuis le cœur lié à MRTKLIB

L'ancien cœur (C11, MRTKLIB `f4d5a02`, `src/liaison.c` et voisins, environ
3 400 lignes, voir l'historique) refaisait à la main la réduction, les
liaisons et un seul triangle. Mesuré contre l'oracle au bit près, il
s'écartait sur presque toutes les lignes, d'un ulp à quelques milliers :
élévation (jusqu'à 60 ulp), troposphère du modèle (1,5·10⁻¹² m),
sigmas (82 ulp), non dispersif (3,7·10⁻⁹ m). Causes : le repère
géodésique (`ecef2pos` de RTKLIB, itéré jusqu'à 0,1 mm, contre
`Geodetic::from_ecef` du Rust), l'ordre des additions du point d'antenne
(`p += (a + b) + c` contre `((p + a) + b) + c`), la vitesse du satellite
par différences finies contre l'état képlérien du Rust, et ses propres
modèles. Le maillage n'avait qu'un triangle : sur le maillage 2 × 2, la
quatrième base différait (`ferme` sur 2 193 lignes, `wl` sur 1 038, jusqu'à
0,378 m d'ionosphère). Plutôt que corriger ces écarts un à un pour
retrouver, au bout, `ge_netrtk` déjà porté et prouvé, le cœur est
maintenant `ge_netrtk` lui-même.

Ancien ↔ nouveau (`preuves/ancien-nouveau.sh`, l'ancien binaire C11 +
MRTKLIB construit à part) :

- **CSV et sortie d'erreur identiques octet pour octet** sur les 18 réseaux
  autres que le maillage (binôme compris), 279 882 lignes : quatre décimales
  cachent les écarts de l'ancien cœur ;
- **maillage 2 × 2 : différent**, comme voulu (6 648 lignes au lieu de
  6 650, 5 liaisons au lieu de 6 : les quatre côtés et une diagonale, deux
  triangles de Delaunay ; il est maintenant identique au Rust) ;
- **`gnss_net.h` : différent** sur tous les réseaux, au bit (848 618
  enregistrements sur 848 758 hors maillage ; au plus 3,7·10⁻⁹ m sur
  `nondisp_m`, 5·10⁻¹² m sur la troposphère, 1,3·10⁻¹³ degré d'élévation) :
  ce sont maintenant les bits du Rust ;
- `test-suite` : les essais du LAMBDA et de la marée de l'ancien cœur sont
  partis avec lui (ils sont dans le banc de c_port) ; remplacés par la
  lecture de `coordonnees.csv`.

Écarts de lecture connus avec gnss-vrs, hors des réseaux simulés : pas
d'ANTEX (`--atx`), pas de SINEX ; l'UTF-8 invalide n'est pas remplacé par
U+FFFD (sans effet sur un RINEX ASCII). Deux bases sont acceptées (une
liaison, pas de triangle) quand `fabrique` en exige trois.

`gnss_net.h` : jusqu'à huit bases par rejeu (quatre avant).

## `mnet-gnss-net` : le programme `gnss-net` du hub

`src/mnet-gnss-net.c` est `crates/hub/src/bin/gnss_net.rs` en C23 : le cœur
réseau hors ligne sur fichiers, les mêmes options (`--dir`, ou `--obs`… `--nav`
`--coords`, `--approx`, `--atx`, `--truth`, `--max-km`, `--elev`, `--systems`,
`--start`/`--end`, `--l2 declare|suivi`, `--json`, `--corrections`), le même
bilan JSON (`serde_json::to_string_pretty`, clés triées), le même CSV de
corrections, le même résumé sur la sortie d'erreur, les mêmes messages
d'erreur (textes d'anyhow et d'`io::Error`) et les mêmes codes de sortie
(0 accepté, 1 refusé par la vérité, 2 erreur). Le calcul est `ge_netrtk` de
c_port, au bit près du Rust ; ANTEX (`--atx`) par `ge_parse_antex` et
`ge_antex_receiver_or_no_radome`, avec la règle du Rust : toutes les bases
calibrées ou aucune. Le fichier de vérité est d'abord passé par
`src/gnet_serde.c`, transcription de serde_json 1.0.154 (SliceRead) et des
dérivations `Deserialize` des types de la vérité : même acceptation, même
message au mot près (« invalid type: integer `3`, expected a string at line 1
column 12 »), puis lu par `ge_network_truth_from_json`.

```bash
c/rtkc-net/mnet-gnss-net --dir DOSSIER --json bilan.json --corrections corr.csv
make -C c/rtkc-net parite-gnss-net GNSS_NET_RS=…/gnss-net GNSS_SIM=…/gnss-sim
```

Preuve (`preuves/gnss-net.py`, `make parite-gnss-net`) : sept réseaux de
`gnss-sim network` (triangle, grille, quatre constellations avec sauts et
bruit, 1 Hz, réseau clairsemé, bosse ionosphérique, Galileo seul), chaque mode
d'entrée, `--l2`, quinze `--systems`, huit fenêtres, ANTEX (complet, repli sans
radôme, partiel, vide, absent), bases en double, absentes, sans nom, fichiers
illisibles, UTF-8 invalide, options fausses, et 3 590 fichiers de vérité abîmés
(troncatures, valeurs de tout type à la place de chaque champ, champs retirés,
doublés, inconnus, structures écrites en tableaux, échappements, UTF-8 invalide,
imbrication profonde). Comparés octet pour octet : code de sortie, sortie
standard, résumé, `--json`, CSV ; seuls le coût du calcul et la mémoire lue
dans `/proc` sont masqués. Le 28/11/2026 : 11 340 comparaisons, 0 écart (aussi
avec le binaire ASan + UBSan). `test-gnss-net` porte les deux essais du Rust
(`options`, `triangle_simule_sur_fichiers`, le triangle simulé par c_port et
écrit comme l'essai Rust) et des messages de serde_json relevés sur le Rust.

Écarts connus, hors du corpus : `char::to_uppercase` des noms de station
n'est fait que pour l'ASCII, le latin-1 et le latin étendu A ; le `{:?}` de
Rust (notes du bilan, chaînes citées par serde) n'échappe hors ASCII que les
contrôles C1, U+00AD et U+0300–U+036F ; un attribut de phase non ASCII
déclaré dans un en-tête RINEX n'entre pas dans les codes de phase de c_port.

## Norme C

C23 seulement, comme `c_port` (voir `c_port/README.md`, « Norme C », et
`c_port/include/c_port/compat.h`) : `gcc-14` et `clang` 18 en
`-std=c23 -Wall -Wextra -Wpedantic -Werror -ffp-contract=off`, aucun
avertissement (`make normes`). Employés : `nullptr`, `bool` mot-clé,
`[[nodiscard]]` sur les fonctions qui rendent un code d'erreur ou un succès,
`thread_local`, initialiseur vide `{}`, `ckd_add`/`ckd_mul` de
`<stdckdint.h>` sur les tailles qui viennent d'une entrée (taille des
fichiers, nombre de stations et d'époques, lignes du rejeu). Écartés :
`constexpr`, `#embed`, `memset_explicit`, littéraux `0b`.
`include/gnss_net.h` est la copie octet pour octet de l'en-tête du crate de l'ancien dépôt
(vérifiée le 26/11/2026 ; `make check` le revérifie si le crate entre dans ce dépôt).

## Sûreté

`make asan` (gcc-14, ASan + UBSan, `-fno-sanitize-recover=all`, fuites
comprises, c_port compris) : `test-suite`, puis `mnet-etat` et `mnet-vidage`
sur chaque dossier de `JEUX=` (`BASES=` pour un autre réseau). `make
valgrind` sur le premier jeu. `make fuzz FUZZ_SECONDS=60` (clang 18, paquets
`libclang-rt-18-dev` et `libstdc++-14-dev`) : `fuzz_obs` (une station lue
depuis un RINEX quelconque, et le même texte comme `coordonnees.csv`) et
`fuzz_nav` (navigation lue comme le cœur, sélection et horloge) et
`fuzz_gnet` (mnet-gnss-net : fichier de vérité, messages de serde_json et
lecteur du moteur comparés, qui doivent accepter et refuser les mêmes textes ;
coordonnées ; `--systems` ; noms de base). `make asan` et `make valgrind`
passent aussi `test-gnss-net` et `mnet-gnss-net` sur les jeux (vérité absente,
réduite, illisible ; `--l2 declare --systems E`).

## Compilation croisée et Pi 5

`make aarch64` construit c_port et le cœur avec `aarch64-linux-gnu-gcc`
(14 ou plus, pour `-std=c23`), dans `build/aarch64/`. Pas de mesure de
vitesse sous émulation. Protocole Pi 5 : copier le binaire et le dossier
simulé, lancer la même commande et diviser le temps réel par le nombre
d'époques.

```bash
time ./mnet-etat --simule DOSSIER --etat /dev/null --maitre B001 \
  --bases B001,B002,B003 --debut-h 10 --heures 1
```

## Interface

`include/gnss_net.h` est la copie de l'en-tête public de
`crates/gnss-net-ffi` (ancien dépôt, branche `travail/moteur-reseau-c`, généré par
cbindgen : ne pas l'éditer à la main). `gnss_net_replay_open` lit un
dossier de `gnss-sim` ; `gnss_net_state` rend une époque rapportée à la
maîtresse demandée, avec les mêmes entiers que le CSV. `nondisp_m` est la
colonne du fichier (modèle compris), `tropo_model_m` en est la part. Le
contexte direct n'est pas porté.

Comparer à l'oracle Rust du dépôt (tolérance 1 mm, gardée) :
`CARGO_BUILD_JOBS=4 c/rtkc-net/compare.sh`.
