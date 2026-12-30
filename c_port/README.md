# c_port — port C23 de `crates/gnss-codec` et de `crates/gnss-engine`

Lot 1 : `crates/gnss-codec`, complet. Lot 2a : première partie de `crates/gnss-engine` (algèbre
linéaire, générateur aléatoire, `time`, `motion`, `frames`, `lambda`, `rinexqc`, `eph` partie
calcul), voir « Lot 2a » plus bas. Lot 2b : `eph` partie RTCM, `symmetric_eigenvalues`,
`series`, `network`, `obs`, `sigqc`, `ssr`, `provider`, voir « Lot 2b ». Lot 2c : le bloc
`ar`, `atmo`, `combine`, `models`, `ppp`, `products`, `sim`, `simatmo`, `stream`, `tides`, puis
`spp`, voir « Lot 2c ». Lot 2d : `crinex`, `frames::rtcm`, `hybrid`, `simnet`, `baseline`,
`netrtk`, `rxhealth`, `sbf`, `ubx` : **gnss-engine est entièrement porté**, voir « Lot 2d ».
Lot 3 : moteur rattrapé sur #272 (`bases`, `netrtk`, `obs`, `ppp`, `products`, `ar`), puis
`crates/gnss-vrs` en partie (géométrie, champ, synthèse RTCM, pavage, biais du site, témoin),
voir « Lot 3 ». Rover C : `espace-rover` (`rover-core`, `releve` avec ses couches GeoPackage, exécutable
`rover`) sur libevent, voir « Rover C ».

Premier paquet du dépôt porté en C : la logique complète de `crates/gnss-codec` (tramage RTCM3,
CRC-24Q, NMEA GGA, géodésie, temps GNSS, satellites et signaux, MSM, station 1005/1006/1033/1230,
éphémérides, CRS 1300/1302, transformations 1021–1027, SSR RTCM et IGS SSR 4076), sans aucune
dépendance externe : bibliothèque standard C et libm seulement.

La parité avec le Rust est prouvée par un oracle Rust (`oracle/`) qui appelle chaque fonction
publique sur un corpus de 296 880 cas et écrit les sorties attendues ; le programme d'essai C les
recalcule et les compare octet pour octet (trames, chaînes) et bit pour bit (flottants).

```
c_port/
  include/gnss_codec/   en-têtes publics (gc_*.h, gnss_codec.h pour tout inclure)
  include/c_port/       compat.h : contrôle de la norme C23, <stdckdint.h>, effacement sûr
  include/gc_test/      en-tête du banc d'essai
  src/                  implémentation (un .c par module Rust)
  tests/                banc d'essai de parité et essais propres au C
  oracle/               projet Cargo séparé (espace de travail vide), dépend de ../../crates/gnss-codec
  include/c_port/       linalg.h (algèbre linéaire), rng.h (générateur reproductible)   [lots 2a, 2b]
  include/gnss_engine/  en-têtes publics ge_*.h du port de gnss-engine                   [lots 2a, 2b]
  include/ge_test/      en-tête du banc d'essai de gnss-engine                           [lots 2a, 2b]
  engine/src/           implémentation (cp_linalg.c, cp_rng.c, ge_*.c)                   [lots 2a, 2b]
  engine/tests/         banc d'essai de parité et essais propres au C de gnss-engine     [lots 2a, 2b]
  oracle-engine/        projet Cargo séparé, dépend de ../../crates/gnss-engine          [lots 2a à 2d]
  engine/fuzz/          cibles libFuzzer des lecteurs de fichiers et des flux           [lots 2c, 2d]
  include/gnss_vrs/     en-têtes publics gv_*.h du port de gnss-vrs                     [lot 3]
  vrs/src/              implémentation (gv_*.c)                                         [lot 3]
  vrs/tests/            banc d'essai de parité et essais propres au C de gnss-vrs       [lot 3]
  vrs/fuzz/             cibles libFuzzer des entrées de gnss-vrs                        [lot 3]
  oracle-vrs/           projet Cargo séparé, dépend de ../../crates/gnss-vrs             [lot 3]
  include/station/      en-têtes publics st_*.h du port de station-core                 [Station C]
  station/              src/, tests/, fuzz/, station.mk (build-station/)               [Station C]
  oracle-station/       projet Cargo séparé, dépend de ../../crates/station-core         [Station C]
  Makefile
```

## Compiler et tester

```sh
cd c_port
make                 # libgnss_codec.a, libgnss_engine.a, libgnss_vrs.a, build/test_parity, build/test_engine, build/test_vrs (gcc-14, c23)
make CC=clang        # idem avec clang 18
make test            # « normes », puis oracle -> corpus -> comparaison ; code 0 seulement si tout est identique
make asan            # toute la suite sous -fsanitize=address,undefined (gcc-14, c23), fuites comprises
make valgrind        # toute la suite sous valgrind (--leak-check=full, code 99 à la moindre erreur)
make fuzz            # libFuzzer (clang), FUZZ_SECONDS=30 par cible : fuzz-moteur (14 cibles : fichiers, RTCM, GGA, SBF, UBX), fuzz-vrs, fuzz-rover
make rover           # rover C : build/librover.a, build/test_rover, build/rtkc-rover
make banc-rover      # rover C : banc Rust/C du rover sur 127.0.0.1
make fuzz-rover      # rover C : 12 cibles libFuzzer, dont le rover entier sur 127.0.0.1
make clean
```

Options de compilation imposées : `-std=$(CSTD) -Wall -Wextra -Wpedantic -Werror -ffp-contract=off`
(pas de fusion multiplication-addition : le Rust n'en fait jamais implicitement, et les flottants
doivent être identiques au bit près). Édition de liens : `-lm`.

Les oracles se construisent hors ligne (`cargo build --release --offline --locked`, Cargo.lock
propre à `oracle/` et à `oracle-engine/`). Le dossier cible suit `CARGO_TARGET_DIR` s'il est
défini (sinon `oracle/target/`, ignoré par `c_port/.gitignore`). Les corpus (≈ 140 Mo pour
gnss-codec, ≈ 490 Mo pour gnss-engine) sont régénérés dans `build/corpus.txt` et
`build/corpus-engine.txt` ; ils ne sont pas versionnés. Le Cargo.toml racine n'est pas touché :
`oracle/Cargo.toml` et `oracle-engine/Cargo.toml` portent leur propre section `[workspace]` vide.

`make test` lance d'abord la cible `normes` : toutes les suites (bibliothèques + essais) sont
compilées puis exécutées sur les deux corpus avec gcc-14 et clang 18, en `-std=c23` ; puis
`build/test_parity build/corpus.txt` (gnss-codec) et `build/test_engine build/corpus-engine.txt`
(gnss-engine). `make asan` et `make valgrind` passent les deux suites.

### Partie servie au hub C (lot 7)

`src/gc_rtcm_full.c` (`classify::decode_full_json` de gnss-codec, tables `src/gc_rtcm_tables.h`
produites depuis rtcm-rs 0.11.0 par `tools/rtcm_rs_tables.py`) écrit son JSON avec jansson et le
code de `c/rtkc-hub/src/json.c` : il n'entre pas dans `libgnss_codec.a` (sans dépendance
externe) et se compile avec le hub. Cibles : `make normes-full` (gcc 14 et clang 18),
`make tables-check`, `make oracle-full` (oracle Rust `oracle-full/`, le vrai `decode_full_json`),
`make asan-full` et `make compare-full` (différentiel contre l'oracle, ASan + UBSan).

## Norme C

**C23 seulement** (décision du 20/11 : pas de compatibilité C11/C17). Compilateurs : gcc 14.2
(`gcc-14`, défaut du Makefile) et clang 18.1.3, tous deux en `-std=c23 -Wall -Wextra -Wpedantic
-Werror`, sans aucun avertissement.

Sous-ensemble C23 commun aux deux compilateurs, employé directement dans le code : `nullptr`,
`bool`/`true`/`false` mots-clés (plus de `<stdbool.h>`), `typeof`, `[[nodiscard]]`,
`[[maybe_unused]]`, `[[fallthrough]]`, `static_assert` sans message, `ckd_add`/`ckd_sub`/`ckd_mul`
de `<stdckdint.h>`. Écartés parce qu'absents ici : `constexpr` (clang 18), `#embed` (gcc 14 et
clang 18), `memset_explicit` (glibc 2.39), littéraux binaires `0b…` (clang 18 les signale en
`-Wpedantic`).

`include/c_port/compat.h` refuse toute norme antérieure (`#error` si `__STDC_VERSION__ <= 201710L` ;
gcc 14 annonce `202000L` en `-std=c23`, clang 18 `202311L`), inclut `<stdckdint.h>` et vérifie que
`ckd_add`/`ckd_sub`/`ckd_mul` en viennent (`#error` sinon, et contrôle du banc d'essai), et fournit
`cp_memzero_secure` (écriture `volatile` octet par octet, faute de `memset_explicit`).

`[[nodiscard]]` est posé sur les 68 fonctions publiques qui rendent un code d'erreur ou un succès
(`int gc_*`, `bool gc_br_*`, `bool gc_parse_*`, `gc_utf8_decode`) : ignorer leur résultat est un
avertissement, donc une erreur avec `-Werror`. `ckd_*` garde les additions et multiplications de
longueurs ou décalages venant d'une entrée (CRC et découpage des trames, croissance des tampons du
Framer, nombre de cellules MSM, `len × 8` du lecteur de bits, longueur des phrases GGA, tailles
d'allocation et concaténation des trames SSR, copie des nombres lus).

| Compilateur | Norme | `__STDC_VERSION__` | `ckd_*` | effacement sûr |
|---|---|---|---|---|
| gcc 14.2.0 (`gcc-14`, Ubuntu 24.04) | `-std=c23` | `202000L` | `<stdckdint.h>` | `volatile` (glibc 2.39 sans `memset_explicit`) |
| clang 18.1.3 | `-std=c23` | `202311L` | `<stdckdint.h>` | `volatile` |

`make asan` (obligatoire) et `make valgrind` (valgrind 3.22) se font avec gcc-14 en c23.

## Ce que prouve `make test`

L'oracle (`oracle/src/`) écrit une ligne par cas : `fonction<TAB>entrée<TAB>sortie attendue`, en
jetons séparés par des espaces : entier décimal, `f` + 16 chiffres hexadécimaux (bits d'un f64),
`x` + hexadécimal (octets, chaînes UTF-8 comprises), `~` (None), `E …` (erreur : variante, champs
et texte `Display` exact). `tests/` relit l'entrée, appelle la fonction C, écrit sa sortie dans le
même format et compare la chaîne entière. Le programme échoue aussi si une fonction du corpus n'a
pas de gestionnaire C ou si un gestionnaire n'a aucun cas.

Corpus (déterministe, graines fixes), 82 points d'entrée, 296 880 cas :

- nominaux : messages valides construits par les encodeurs Rust, puis relus ; échantillons publics
  (IGS 1302 « IGS20 », SSR QZSS de la JAXA, phrase GGA de référence, vecteur CRC « 123456789 ») ;
- limites : entrées vides, charges de 1 022/1 023/1 024 octets, trames tronquées à chaque longueur,
  bits inversés, CRC faux, faux préambules, flux UBX/RTCM mêlés, poussées de 300 Kio, valeurs sur
  la borne exacte d'un champ, juste au-delà, NaN, ±inf, sNaN, ±0, sous-normaux, `f64::MAX`,
  entiers signés extrêmes (`i64::MIN`…), instants à ±2^63 ms, chaînes non ASCII (é, U+3000,
  U+00A0, U+0085, U+200B, U+FEFF, émoticône), UTF-8 invalide dans les 1033, chiffres pleine
  largeur, sommes de contrôle NMEA « +F », minuscules, tronquées ou multioctets ;
- erreurs : toutes les variantes de `FrameError`, `TransfoError` et `SsrEncodeError`, avec leur
  texte.

Contrôles propres au C (714 303) : pour chaque encodage réussi du corpus, capacité 0 (sortie
NULL), `len − 1` et `len / 2` doivent rendre `GC_ERR_BUF` avec la longueur nécessaire exacte et
sans écrire au-delà de la capacité (octets sentinelles vérifiés) ; `BitWriter` sur tampon trop
petit ; mémoire bornée du Framer ; puis `tests/c_specific.c` : pointeurs NULL en entrée et en
sortie pour chaque fonction, longueurs nulles, valeurs d'énumération invalides (`GC_ERR_ARG`),
corps SSR ou tableaux de biais/VTEC absents, majorants des tampons fixes (charge SSR la plus
longue : 63 satellites × 31 biais de phase ; VTEC 4 couches 16 × 16 ; 1021 avec deux noms de
31 caractères ÿ), troncature des fonctions de formatage, `ckd_*` (et leur provenance `<stdckdint.h>`), `cp_memzero_secure`.

### Tolérance (une seule, documentée)

Modules `geo` (`llh_to_ecef`, `ecef_to_llh`, `ecef_distance`, `enu_delta`, `haversine_km`) et
`f64::to_degrees`/`to_radians` : quand un résultat est NaN, seul le fait d'être NaN est comparé
(les deux côtés écrivent `f7ff8000000000000`). Raison : IEEE 754 ne fixe ni le signe ni la charge
utile d'un NaN produit par une opération ; sur x86-64 l'opération rend le NaN de l'un des
opérandes, et l'ordre des opérandes d'une multiplication commutative est choisi librement par le
compilateur (LLVM pour le Rust, gcc/clang pour le C). La documentation Rust déclare d'ailleurs
ces bits non déterministes : deux constructions de l'oracle ont rendu des bits différents pour
`to_degrees(sNaN)`. Tout résultat non NaN est comparé au bit près, et toutes les autres fonctions
sans aucune tolérance (les NaN reçus en entrée et rendus tels quels dans les erreurs, par exemple,
gardent leurs bits).

## Correspondance Rust → C

Conventions : `Option<T>` → `bool has_x` + valeur ; résultat `Option`/`Result` → code de retour
`GC_OK` (0), `GC_NONE` (1) ou `GC_ERR_DOMAIN` (-5, erreur détaillée dans une structure) ; erreurs
propres au C : `GC_ERR_NULL`, `GC_ERR_BUF`, `GC_ERR_NOMEM`, `GC_ERR_ARG`. `&str` → `(const char *,
size_t)` en UTF-8. `Vec<u8>` en sortie → tampon fourni (`out, cap, *out_len`). `Constellation` →
`gc_constellation` (même ordre ; `GC_CONST_NONE` pour `None`).

| Rust | C |
|---|---|
| `bits::BitReader::{new,pos,remaining,skip,u,i,bool,bytes}` | `gc_br_init`, `gc_br_pos`, `gc_br_remaining`, `gc_br_skip`, `gc_br_u`, `gc_br_i`, `gc_br_bool`, `gc_br_bytes` |
| `bits::BitWriter::{new,u,i,bool,len_bits,into_bytes}` | `gc_bw_init` (tampon fourni), `gc_bw_u`, `gc_bw_i`, `gc_bw_bool`, `gc_bw_len_bits`, `gc_bw_len_bytes` |
| `frame::{crc24q,msg_type,try_encode_frame,encode_frame}` | `gc_crc24q`, `gc_msg_type`, `gc_try_encode_frame`, `gc_encode_frame` |
| `frame::Frame::{payload,msg_type,len,is_empty}` | `gc_frame` ; `gc_frame_payload`, `gc_frame_msg_type`, champ `len` |
| `frame::Framer::{new,push,next_frame,drain_frames}`, `discarded`, `crc_errors` | `gc_framer_init`, `gc_framer_push`, `gc_framer_next_frame` (boucle = `drain_frames`), `gc_framer_free`, champs `discarded`, `crc_errors` |
| `nmea::{build_gga,build_gga_full,GgaFields,parse_gga,Gga}` | `gc_build_gga`, `gc_build_gga_full`, `gc_gga_fields`, `gc_parse_gga`, `gc_gga` (+ `gc_nmea_checksum`) |
| `geo::{ecef_to_llh,llh_to_ecef,ecef_distance,enu_delta,haversine_km}` | `gc_ecef_to_llh`, `gc_llh_to_ecef`, `gc_ecef_distance`, `gc_enu_delta`, `gc_haversine_km` (+ `gc_to_degrees`, `gc_to_radians`) |
| `time::{set_signal_leaps,gps_utc_leap_s,current_gps_utc_leap_s,gps_tow_ms,gps_week,latency_ms,now_unix_ms}`, `GPS_UTC_LEAP_S` | `gc_set_signal_leaps`, `gc_gps_utc_leap_s`, `gc_current_gps_utc_leap_s`, `gc_gps_tow_ms`, `gc_gps_week`, `gc_latency_ms`, `gc_now_unix_ms`, `GC_GPS_UTC_LEAP_S` |
| `sat::{Sat::{new,letter,parse},Display,Ord}`, `sys_letter`, `sys_from_letter` | `gc_sat_new`, `gc_sys_letter`, `gc_sat_parse`, `gc_sat_format`, `gc_sat_cmp`, `gc_sys_from_letter` |
| `sat::Signal::{new,parse},Display,Ord,Eq`, `frequency`, `wavelength`, `C` | `gc_signal_new`, `gc_signal_parse`, `gc_signal_format`, `gc_signal_cmp`, `gc_signal_eq`, `gc_frequency`, `gc_wavelength`, `GC_C` |
| `msm::{Constellation::{code,all},msm_kind,signal_band,MsmEpoch,MsmHeader::bands,decode_msm_header}` | `gc_constellation_code`, `gc_msm_kind`, `gc_signal_band`, `gc_msm_epoch`, `gc_msm_bands`, `gc_decode_msm_header` |
| `station::{decode_1005,encode_1005,rewrite_1005,MAX_ANTENNA_HEIGHT_M}` | `gc_decode_1005`, `gc_encode_1005`, `gc_rewrite_1005`, `GC_MAX_ANTENNA_HEIGHT_M` |
| `station::{decode_1033,encode_1033,ReceiverInfo}` | `gc_decode_1033`, `gc_encode_1033`, `gc_receiver_info` (`gc_rtcm_str`, `gc_rtcm_str_set`) |
| `station::{decode_1230,encode_1230,GlonassBias}` | `gc_decode_1230`, `gc_encode_1230`, `gc_glonass_bias` |
| `classify::{family,Family}` | `gc_family_of`, `gc_family`, `gc_family_name` |
| `eph::{EPHEMERIS_TYPES,is_ephemeris,validity_s,ephemeris_id,EphId}` | `GC_EPHEMERIS_TYPES`, `gc_is_ephemeris`, `gc_validity_s`, `gc_ephemeris_id`, `gc_eph_id` |
| `crs::{decode_crs,encode_service_crs,crs_family,AnnouncedCrs,CrsFamily}` | `gc_decode_crs`, `gc_encode_service_crs`, `gc_crs_family_of`, `gc_announced_crs`, `gc_crs_family` |
| `crs::transfo::{encode,decode}_{1021,1023,1025,1026,1027}`, `decode_transfo`, `TransfoError` (+`Display`) | `gc_encode_10xx`, `gc_decode_10xx`, `gc_decode_transfo`, `gc_transfo_error` (+`gc_transfo_error_format`) |
| `ssr::{rtcm_ssr_kind,rtcm_ssr_msg,igs_ssr_kind,igs_ssr_subtype,IGS_SSR_MSG}` | `gc_rtcm_ssr_kind`, `gc_rtcm_ssr_msg`, `gc_igs_ssr_kind`, `gc_igs_ssr_subtype`, `GC_IGS_SSR_MSG` |
| `ssr::{update_interval_s,update_interval_index,ssr_ura_m,ssr_ura_index}` | `gc_update_interval_s`, `gc_update_interval_index`, `gc_ssr_ura_m`, `gc_ssr_ura_index` |
| `ssr::{rtcm_signal,rtcm_signal_indicator,igs_signal,igs_signal_indicator}` | mêmes noms préfixés `gc_` |
| `ssr::{SsrHeader::update_interval_s,SsrBody::{kind,n_satellites,select,prn_at}}` | `gc_ssr_header_update_interval_s`, `gc_ssr_body_kind`, `gc_ssr_body_n_satellites`, `gc_ssr_body_select`, `gc_ssr_body_prn_at` (+ `gc_ssr_body_free`) |
| `ssr::{decode_ssr,encode_ssr_rtcm,encode_ssr_igs}`, `SsrEncodeError::{satellite,Display}` | `gc_decode_ssr` (+ `gc_ssr_message_free`), `gc_encode_ssr_rtcm`, `gc_encode_ssr_igs`, `gc_ssr_encode_error_satellite`, `gc_ssr_encode_error_format` |
| `ssr::{encode_ssr_rtcm_split,encode_ssr_igs_split,SsrEncoded::{frames,problems}}` | `gc_encode_ssr_rtcm_split`, `gc_encode_ssr_igs_split`, `gc_ssr_encoded_frames`, `gc_ssr_encoded_n_problems`/`gc_ssr_encoded_problem`, `gc_ssr_encoded_free` |
| `ssr::{decode_igs_ssr_header,IgsSsrHeader}` | `gc_decode_igs_ssr_header`, `gc_igs_ssr_header` |
| sémantique Rust implicite (`as` saturant, `div_euclid`, `clamp`, `total_cmp`, `from_utf8_lossy`, `trim`, `parse::<u8/f64>`, `{:.p}`, `{}`) | `gc_rs.h` : `gc_f64_as_*`, `gc_div_euclid`, `gc_rem_euclid`, `gc_clamp`, `gc_total_cmp`, `gc_utf8_lossy`, `gc_str_trim`, `gc_parse_u8`, `gc_parse_f64`, `gc_fmt_fixed`, `gc_fmt_display` |

## Écarts assumés

1. **`classify::decode_full_json` n'est pas porté.** Il ne fait que sérialiser en JSON (serde_json)
   la représentation `serde` de la crate **rtcm-rs 0.11** (≈ 11 500 lignes, une centaine de types de
   messages RTCM 3.4) ; son seul usage est l'affichage d'une trame dans l'API du hub
   (`crates/hub/src/api/ops.rs`) et deux cibles de fuzz. Le reproduire « 1:1 » reviendrait à porter
   rtcm-rs et le format JSON de serde, sans rapport avec la logique de `gnss-codec`. La partie
   propre au crate (en-tête IGS SSR 4076) est portée : `gc_decode_igs_ssr_header`. Ailleurs,
   rtcm-rs ne sert que de vérification croisée dans les essais Rust (`ssr.rs`, `transfo.rs`) : la
   logique utile (largeurs, résolutions, décalages des champs) est déjà dans le code porté et
   comparée par l'oracle.
2. **NaN** des fonctions géodésiques : voir « Tolérance » ci-dessus.
3. **`time::set_signal_leaps`** : la table Rust est protégée par un `RwLock` ; C23 n’impose pas
   `<threads.h>`, l'appelant sérialise donc `gc_set_signal_leaps` avec les lectures. Une table vide
   libère la mémoire. `now_unix_ms` (horloge) n'est pas comparable à l'oracle : contrôle de
   vraisemblance seulement.
4. **Débordements entiers** (instants à ±2^63 ms, sauts gigantesques) : le C se replie comme le
   Rust en profil release (oracle compilé ainsi, comparé) ; le Rust en profil debug panique.
5. **`BitWriter::u/i` avec n > 64** : précondition (le Rust panique en debug) ; le C écrit des 0.
6. **Mémoire** : sorties de taille bornée dans des tampons fournis (majorants exportés :
   `GC_MAX_FRAME`, `GC_1005_MAX_LEN`, `GC_1033_MAX_LEN`, `GC_1230_MAX_LEN`,
   `GC_SERVICE_CRS_MAX_LEN`, `GC_TRANSFO_MAX_LEN`, `GC_SSR_MAX_LEN`) ; sorties de taille variable
   (SSR décodé, sélection, encodage découpé, Framer) allouées, avec leur fonction de libération.
   Une erreur du domaine l'emporte toujours sur un tampon trop petit (même résultat que le Rust).
7. **Chaînes** : capacité fixe là où le Rust a un `String` : chaînes 1033 décodées (765 octets, le
   maximum possible) — à l'encodage seuls les 31 premiers octets comptent, comme en Rust ; noms
   1021 (127 octets) — un nom plus long est refusé (`NomInvalide`), ce que fait aussi le Rust puisque
   tout nom valide tient en 62 octets. Une entrée UTF-8 invalide (impossible pour un `&str`) est
   traitée sans lecture hors tampon : jamais un espace pour `trim`, `GC_NONE` pour les lectures,
   `NomInvalide` pour les noms 1021.
8. **serde** : les dérivations `Serialize`/`Deserialize` n'ont pas d'équivalent (pas de JSON en
   C) ; les noms sérialisés des énumérations utiles sont exposés (`gc_family_name`,
   `gc_ssr_kind_name`). `thiserror` est remplacé par les fonctions `*_format` (textes identiques,
   comparés). `examples/ssr_corpus.rs` (outil en ligne de commande) n'est pas porté.

## Lot 2a : gnss-engine, première partie

Même méthode que le lot 1 : un oracle Rust séparé (`oracle-engine/`, espace de travail vide,
dépendances par chemin vers `crates/gnss-engine` et `crates/gnss-codec`, nalgebra 0.33.3,
rand 0.8.8 et rand_distr 0.4.3 épinglés sur les versions de gnss-engine, `Cargo.lock` propre)
écrit le corpus `build/corpus-engine.txt` ; `build/test_engine` le relit, recalcule chaque cas en
C et compare la ligne entière (même format de jetons, `tests/harness.c` partagé). Aucune
dépendance externe : bibliothèque standard C et libm.

### Modules portés et prouvés

| Rust | C | Cas |
|---|---|---:|
| ce que gnss-engine utilise de **nalgebra 0.33** : `DMatrix`/`DVector` (zéros, identité, `from_fn`, `from_row_slice`, `from_column_slice`, `from_diagonal`, sous-matrices), transposée, `+ − × ÷` terme à terme, produit `*`, `tr_mul`/`ad_mul`, `dot` (dynamique et statique 2/3/4), `try_inverse` (dont `Matrix3`), `Cholesky::{new, solve, l}`, `lu()` + `solve`, `svd(true, true)` + `solve`, `f64::powi` | `include/c_port/linalg.h` : `cp_mat`, `cp_mat_*`, `cp_dot`, `cp_dot_static`, `cp_cholesky*`, `cp_lu_*`, `cp_svd_*`, `cp_powi`, `cp_signum` | 12 899 |
| **rand 0.8** `StdRng` (ChaCha12, `rand_chacha 0.3`, tampon de 4 blocs `rand_core 0.6`), `seed_from_u64` (PCG32), `from_seed`, `next_u32/u64`, `gen::<f64>`, `gen_range` (i32, u32, i64, u64/usize ; f64 bornes exclue et incluse), `gen_bool`, `SliceRandom::choose`, `Open01` ; **rand_distr 0.4** `StandardNormal` (ziggurat, tables recopiées), `Normal` | `include/c_port/rng.h` : `cp_stdrng`, `cp_rng_*` | 1 900 (programmes de 120 à 400 tirages mêlés, et 40 séries de 5 000 normales) |
| `time` : calendrier, table des secondes intercalaires, `LeapSource` (lectures, validation, rejet, désaccords, état, recopie vers gnss-codec), `LeapAnnouncement`, `resolve_week`, `fold_week`, `Epoch` (normalisation saturante, GPS/GST/BDT/UTC/GLONASS, civil, MJD, siècles TT, GMST, `Display`, `PartialOrd`) | `ge_time.h` | 39 992 |
| `motion` : `Track` (mouvement brusque, écart durable, état), `same_jump`, `culprit` | `ge_motion.h` | 11 701 |
| `frames` (sans `frames::rtcm`) : `RefFrame::{parse, name, from_itrf2020, to_itrf2020}`, `decimal_year`, Helmert ITRF2020 ↔ ETRF2000 | `ge_frames.h` | 6 021 |
| `lambda` : `decorrelate` (LᵀDL, réduction), `Decorrelated::{success_rate, partial_start, search, rows_of}`, `lambda`, `lambda_with`, `erfc`, `norm_quantile`, `chi2_quantile` | `ge_lambda.h` | 23 000 |
| `rinexqc` : `check_obs` et tout le rapport (constats et leurs textes exacts, satellites, types) | `ge_rinexqc.h` | 6 008 (206 messages distincts couverts) |
| `eph`, partie calcul : `ura_variance`, `sisa_variance`, `kepler_e`, `KeplerEph::{position, clock, state}` (dont BeiDou GEO), `GloEph::{integrate, clock, state}`, `Ephemeris` (accesseurs, `max_age`, `state`, `clock`, égalité), `resolve_week`, `NavStore` (`new`, `unbounded`, `default`, `insert`, `merge`, `len`, `sats`, `all`, `select`, `select_iode`, `glo_channel`) | `ge_eph.h` | 33 556 |
| `sat` | réexport de `gnss_codec::sat`, déjà porté au lot 1 (`gc_sat.h`) | — |

Total : 135 077 cas identiques, plus 67 contrôles propres au C (pointeurs nuls, dimensions
incompatibles, matrices vides, sortie qui recouvre une entrée, préconditions du générateur sans
tirage, libérations répétées, troncature du formatage, recopie de la source globale de secondes
intercalaires vers gnss-codec).

Corpus (graines fixes) : nominaux réalistes (orbites GPS, Galileo, BeiDou MEO/IGSO/GEO, QZSS,
GLONASS ; problèmes d'ambiguïtés corrélés ; fichiers RINEX 3.05/4.02 complets) ; limites
(dimensions 0 à 9 pour chaque taille, produits de 6×6×6 à 64×70×65 et k > 256, matrices
singulières, non définies positives, ±0, ±∞, NaN, sous-normaux, `i64::MIN/MAX`, époques à
±2^50 s, semaines démesurées, fenêtres de suivi négatives ou infinies, file pleine de 100 000
époques, `e ≥ 0,8` pour Kepler, pas RK4 de 59,999999999 s, 60 s, 60,000000001 s) ; erreurs
(textes RINEX altérés : lignes supprimées, dupliquées, permutées, tronquées, caractères
multioctets et NUL, `\r\n`, intervalles faux, satellites en double ou d'un système inconnu).

### Ce qui garantit le bit près

- **Produit** : nalgebra calcule `a * b` colonne par colonne (`C[i,j] = A[i,0]·B[0,j]`, puis
  `+= A[i,k]·B[k,j]` dans l'ordre) tant qu'une dimension est ≤ 5, et sinon appelle
  `matrixmultiply::dgemm`, dont les noyaux (AVX2+FMA, AVX-512, NEON) font par élément une chaîne
  `s = fma(a, b, s)` depuis +0 sur des blocs de 256 termes ajoutés ensuite à C. Le C reproduit
  les deux chemins (`fma()` de la libm, exact) ; `-ffp-contract=off` interdit toute autre fusion.
- **Produit scalaire** : 8 accumulateurs puis la queue pour les vecteurs dynamiques ; formules
  directes pour les vecteurs statiques de 2, 3, 4.
- **Inverses** : formules explicites de nalgebra pour 1×1 à 4×4 (cofacteurs de MESA en 4×4), LU à
  pivot partiel au-delà ; Cholesky, LU, résolutions triangulaires, réflexions de Householder,
  bidiagonalisation, rotations de Givens, décalage de Wilkinson et tri des valeurs singulières
  reproduits opération par opération.
- **Rust implicite** : `powi` (développement binaire de LLVM/compiler-rt), `signum`, `round`,
  `rem_euclid`, `clamp`, `total_cmp`, `f64::max`, `as` saturant, arithmétique entière à repli
  ou saturante, somme de `f64` qui part de −0 ; `sin`, `cos`, `atan2`, `exp`, `ln`, `ln_1p`,
  `hypot`, `sqrt` : Rust appelle la libm du système (glibc), le C aussi.

### Tolérances et écarts (lot 2a)

1. **NaN calculés** : comme au lot 1 (module geo), pour toutes les sorties flottantes calculées
   de l'algèbre linéaire et des modules de gnss-engine, un NaN est comparé comme NaN (jeton
   `f7ff8000000000000` des deux côtés) ; tout résultat non NaN est comparé au bit près. Raison :
   signe et charge utile d'un NaN produit dépendent de l'ordre des opérandes choisi par le
   compilateur. Les sorties du générateur aléatoire, les valeurs lues et les rapports RINEX sont
   comparés au bit près sans exception. **Aucune tolérance numérique** : l'écart maximal mesuré
   sur tout le corpus, SVD et produits FMA compris, est **0 ulp**.
2. **Produits de grandes matrices et processeur** : au-delà de 5×5×5, nalgebra délègue à
   matrixmultiply, qui choisit son noyau à l'exécution. Les noyaux FMA (x86-64 AVX2+FMA ou
   AVX-512, aarch64 NEON) donnent tous la chaîne reproduite ici ; sur un x86-64 **sans FMA**
   (noyau AVX ou générique), le Rust lui-même donne d'autres bits (multiplication puis addition)
   et le C diffère de lui. Machine de preuve : AVX-512 + FMA.
3. **SVD, valeurs singulières égales** : nalgebra les trie par `sort_unstable_by`, dont l'ordre
   des ex æquo dépend de l'algorithme de tri de la bibliothèque standard ; le C trie de façon
   stable. Les cas à valeurs singulières exactement égales (matrice nulle, colonnes répétées) sont
   donc écartés du corpus (51 sur 2 500) ; pour des valeurs distinctes, l'ordre est unique et la
   parité est au bit près. Une valeur singulière NaN (nalgebra panique) rend `GC_ERR_ARG` ; la
   boucle de la SVD, sans limite en nalgebra (`max_niter = 0`), est bornée à 10⁶ tours en C.
4. **Paniques Rust** (dimensions incompatibles, intervalle vide de `gen_range`, `rows_of` hors
   bornes, SVD vide) : `GC_ERR_ARG` en C, sans effet de bord (aucun tirage consommé).
5. **Concurrence** : `LeapSource` (RwLock, Mutex, atomiques en Rust) n'est pas protégée en C ;
   l'appelant sérialise les accès à une même source (C23 n'impose pas `<threads.h>`).
6. **Mémoire** : `Vec`/`VecDeque`/`HashMap`/`BTreeMap` deviennent des tableaux alloués
   (`ge_track`, `ge_nav_store`, `ge_obs_report`, `ge_lambda_search`, `cp_mat`, `cp_lu`,
   `cp_svd`) avec leur fonction de libération ; un échec d'allocation rend `GC_ERR_NOMEM` (le Rust
   abandonne le processus). Chaînes : UTF-8 avec longueur (`ge_string`).
7. **`GloEph::integrate`** : durée proportionnelle à |t − tb| (pas de 60 s), comme en Rust.
   **Écart voulu (04/12/2026)** : au-delà de 30 jours (`GE_GLO_MAX_SPAN`), les six composantes
   valent NaN, sans intégrer. Le Rust ne rend pas la main : un instant d'émission
   tiré d'une mesure abîmée (distance de −1e300 m, trouvée par le fuzz du banc VBS+) bloquait
   l'appelant. Sous 30 jours, rien ne change. Le simulateur intègre depuis sa première
   éphéméride jusqu'à la durée de la simulation : une simulation GLONASS de plus de 30 jours
   donnerait des positions NaN (usages actuels : 12 h au plus). Un instant NaN ou infini (écart
   NaN) rend l'état à tb, comme en Rust ; l'horloge (`ge_glo_clock`) n'est pas touchée. Essai : `c_engine.c` (« glo : »),
   qui ne rend pas la main sans la borne. La Station n'est pas exposée : elle choisit
   l'éphéméride à moins de 1 800 s de l'instant calculé.
8. **serde** : pas d'équivalent (pas de JSON en C).

### Correspondance Rust → C (lot 2a)

| Rust | C |
|---|---|
| `DMatrix<f64>`, `DVector<f64>` | `cp_mat` (par colonnes ; un vecteur est n × 1) |
| `a * b`, `a.tr_mul(b)`, `a.transpose()`, `a + b`, `a - b`, `a * s`, `a / s`, `-a` | `cp_mat_mul`, `cp_mat_tr_mul`, `cp_mat_transpose`, `cp_mat_add`, `cp_mat_subm`, `cp_mat_scale`, `cp_mat_div`, `cp_mat_neg` |
| `try_inverse`, `Cholesky::new/solve/l`, `lu()/solve`, `svd(true,true)/solve` | `cp_mat_try_inverse`, `cp_cholesky`, `cp_cholesky_solve`, `cp_cholesky_l`, `cp_lu_new`, `cp_lu_solve`, `cp_svd_new`, `cp_svd_solve` |
| `StdRng::seed_from_u64/from_seed`, `gen_range`, `gen_bool`, `choose`, `sample(StandardNormal)`, `Normal` | `cp_stdrng_seed_from_u64/from_seed`, `cp_rng_range_*`, `cp_rng_gen_bool`, `cp_rng_choose_index`, `cp_rng_standard_normal`, `cp_rng_normal` |
| `time::Epoch` et ses méthodes ; `LeapSource::{new, global, at_gps, at_utc_nominal, observe, status, disagrees}` ; `*_with(leaps)` | `ge_epoch`, `ge_epoch_*` ; `ge_leap_source_init`, `ge_leap_global`, `ge_leap_at_gps`, `ge_leap_at_utc_nominal`, `ge_leap_observe`, `ge_leap_status_get`, `ge_leap_disagrees` ; argument `leaps` (nullptr = source globale) |
| `motion::Track`, `same_jump`, `culprit`, `Culprit` | `ge_track` (`ge_track_init/push/median/fixed_pct/settled/moved/state/free`), `ge_same_jump`, `ge_culprit`, `ge_culprit_kind` |
| `frames::RefFrame`, `decimal_year`, `itrf2020_to_etrf2000`, `etrf2000_to_itrf2020` | `ge_ref_frame*`, `ge_decimal_year`, `ge_itrf2020_to_etrf2000`, `ge_etrf2000_to_itrf2020` |
| `lambda::{decorrelate, Decorrelated, Search, lambda, lambda_with, erfc, norm_quantile, chi2_quantile}` | `ge_decorrelate`, `ge_decorrelated*`, `ge_lambda_search`, `ge_lambda`, `ge_lambda_with`, `ge_erfc`, `ge_norm_quantile`, `ge_chi2_quantile` |
| `rinexqc::{check_obs, ObsReport, Finding, SatReport, Level}` | `ge_check_obs`, `ge_obs_report` (+ `ge_obs_report_free`), `ge_finding`, `ge_sat_report`, `ge_level` |
| `eph::{KeplerEph, GloEph, Ephemeris, SatState, EphSource, NavStore, …}` | `ge_kepler_eph`, `ge_glo_eph`, `ge_ephemeris`, `ge_sat_state`, `ge_eph_source`, `ge_nav_store`, `ge_kepler_*`, `ge_glo_*`, `ge_eph_*`, `ge_nav_store_*` |

### Reste pour la partie 2b (ordre conseillé ; points 1 à 4 faits en 2b, voir « Lot 2b »)

Fait en 2a : les feuilles et modules de base demandés, sauf la partie RTCM d'`eph`. Restent
(≈ 27 600 lignes de `src/`, essais compris) :

1. **`eph`, partie RTCM** : `from_rtcm`, `to_rtcm`, `to_rtcm_glonass`. Il faut reproduire du
   codeur/décodeur de rtcm-rs 0.11 les seuls messages 1019, 1020, 1042, 1044, 1045, 1046
   (champs `df!` : largeur, résolution en f32 ou f64, arrondi `±0,5` puis `as`, contrôle de
   plage du `put`), avec le lecteur/écrivain de bits déjà porté (`gc_bits.h`), et `near_week`
   (retiré de l'API 2a faute d'appel public à comparer).
2. **Feuilles restantes** : `series` (Cholesky + `rand` déjà portés), `network` (n'utilise de
   `models` que le type `V3`), et dans `linalg.h` **`symmetric_eigenvalues`** (tridiagonalisation
   et QR implicite de nalgebra), seule décomposition de nalgebra encore absente (utilisée par
   `ar`).
3. **`obs`** (décodage MSM via rtcm-rs : reprendre ce que fait déjà `gc_msm.h`), puis `sigqc`.
4. **`ssr`**, puis **`provider`**.
5. **Le bloc mutuellement dépendant** `ar`, `atmo`, `combine`, `models`, `ppp`, `products`,
   `sim`, `simatmo`, `stream`, `tides` (≈ 13 000 lignes) : à porter d'un tenant (le générateur de
   `sim` est prêt, `serde_json` de `products`/`tides` à remplacer).
6. Puis `spp` (SVD prête), `crinex`, `frames::rtcm`, `hybrid` (`Matrix3` prêt), `simnet`,
   `baseline`, `netrtk`, et `rxhealth`/`sbf`/`ubx` (bloc mutuellement dépendant).

## Lot 2b : gnss-engine, deuxième partie

Suite du lot 2a, même méthode et même banc (`oracle-engine/` → `build/corpus-engine.txt` →
`build/test_engine`) : 94 561 cas de plus (229 638 au total), tous identiques, et 185 671
contrôles propres au C (67 au lot 2a) : pour chaque encodage RTCM réussi, capacité 0 (sortie
NULL), `len − 1` et `len / 2` doivent rendre `GC_ERR_BUF` avec la longueur exacte sans écrire
au-delà (octets sentinelles) ; bloc consommé par l'assembleur ; puis pointeurs nuls, entrées
vides, charges tronquées, `max_steps` démesuré, fenêtres et magasins vides, libérations répétées
(`engine/tests/c_engine.c`). Aucune dépendance externe :
bibliothèque standard C et libm. L'oracle dépend en plus de **rtcm-rs 0.11.0** (épinglé, déjà
dans le `Cargo.lock` de gnss-engine) pour tramer et relire les messages comme le fait un flux.

### Modules portés et prouvés (lot 2b)

| Rust | C | Cas |
|---|---|---:|
| `eph`, partie RTCM : `from_rtcm` (1019, 1020, 1042, 1044, 1045, 1046), `to_rtcm` (1019, 1046, 1042), `to_rtcm_glonass` (1020), `near_week`, `near_week_bdt` | `ge_eph.h` (`engine/src/ge_eph_rtcm.c`) | 48 096 (dont 96 messages 1042 de fin de semaine BDT) |
| nalgebra : `symmetric_eigenvalues` (tridiagonalisation de Householder `hegemv`/`hegerc` sur le triangle inférieur, QR implicite à décalage de Wilkinson, bloc 2 × 2 de `Matrix2::eigenvalues`), `Cholesky::inverse` | `linalg.h` : `cp_symmetric_eigenvalues`, `cp_cholesky_inverse` | 3 860 |
| `series` : `analyse` (moindres carrés repondérés de Huber, segmentation binaire des sauts, aberrants), `SeriesConfig` | `ge_series.h` | 700 |
| `network` : `adjust` (gradient conjugué préconditionné, repondération danoise, composantes connexes) | `ge_network.h` | 2 500 |
| `obs` : `lock_ms_4bit`, `lock_ms_10bit`, `lock_10bit_from_ms`, `msm_epoch`, `msm_sat`, `msm_signal_ok`, `msm_from_rtcm` (MSM4 à MSM7 des sept constellations, messages 1074 à 1137), `EpochAssembler` (`push`, `pop`, `flush`, `mixed_station_ids`), `Msm7Encoder` (`encode`, `phase_offset_cycles`), `encode_msm7`, `SatObs::{signal, frequency}`, `EpochObs::sat` | `ge_obs.h` | 36 501 (dont 25 000 charges MSM quelconques et 2 500 flux d'encodage relus) |
| `sigqc` : `SignalQc::{push, close}`, `SigQcWindow` | `ge_sigqc.h` | 1 500 (flux de 1 à 3 fenêtres) |
| `ssr` : `SsrStore::{new, epoch_of, ingest, code_bias, phase_bias, iod_candidates, matching_eph, precise_state, orbit_age}`, `SsrOptions` | `ge_ssr.h` | 1 500 (flux de 1 à 24 messages, requêtes après chacun) |
| `provider` : `BroadcastProvider` (retards de groupe), `SsrProvider` (repli radiodiffusé), `SatProvider` | `ge_provider.h` | (dans les 1 500 flux SSR) |

Corpus : nominaux (éphémérides réalistes encodées puis relues à des instants voisins, flux
d'observations continus avec phase, Doppler, verrouillage ; séries journalières avec vitesse,
sauts et aberrants ; réseaux de 3 à 120 stations ; flux SSR cohérents avec la navigation) ;
limites (champs à leur borne, valeurs saturées par `as`, signe et valeur absolue nulle des champs
GLONASS, canal < −7 et années N4 avant 1992 refusés, demi-semaine exacte pour `near_week`, masques
MSM vides ou de plus de 64 cellules, valeurs « invalides » de chaque champ MSM, décalages de phase
de ± 3·10⁶ cycles, phases NaN ou infinies, satellites SBAS < 120, doublons de satellite et de
signal, matrices symétriques nulles, diagonales, à valeurs propres répétées, d'échelle 10^±300) ;
erreurs (charges tronquées à toute longueur, numéros de message et de signal inconnus, messages
SSR périmés, datés du futur, rejoués, contradictoires, plus anciens).

### Ce qui garantit le bit près (lot 2b)

- **rtcm-rs** : chaque champ `df!` est reproduit : division par la résolution **dans le type
  du champ** (f32 pour les champs f32, constantes calculées en f32 comme le fait Rust, y compris
  10⁻¹⁰ du DF513), arrondi ± 0,5, `as` saturant vers i8/i16/i32/u16/u32, écriture des `len` bits
  de poids faible ; signe et valeur absolue (`sign_fix_rev`) pour GLONASS, à repli ; biais DF040
  et DF134 (seul contrôle de plage de rtcm-rs) ; au décodage, extension du signe puis
  `entier as f32/f64 × résolution`. MSM : masques, ordre des champs (par champ, sur tous les
  satellites puis toutes les cellules), tables `msm_mappings`, tri des satellites et cellules,
  erreurs de l'encodeur (identifiant hors 1..64, doublon, satellite sans cellule) qui font omettre
  le message comme en Rust.
- **nalgebra** : `camax` reproduit `simd_max` de simba (`if a >= b { a } else { b }`), qui
  n'est pas `fmax` quand un NaN est présent (correction appliquée aussi à la SVD du lot 2a, dont
  le corpus reste identique) ; `hegemv`/`hegerc`/`dotc` dans l'ordre de nalgebra.
- **Rust implicite** : `f64::rem_euclid`, `round`, `floor`, `%` (fmod), sommes depuis −0,
  `Iterator::max_by` (le dernier maximum) et `min_by` (le premier minimum), tris stables là où
  l'ordre des ex æquo se voit, `HashMap::collect` (la dernière valeur gagne).

### Tolérances et écarts (lot 2b)

1. **NaN calculés** : comme aux lots précédents (sorties flottantes calculées comparées « NaN
   comme NaN »), aucune autre tolérance numérique ; écart mesuré sur tout le corpus : **0 ulp**.
2. **`sigqc`, multitrajet par système** : Rust somme les écarts quadratiques de chaque bande
   dans l'ordre d'un `HashMap` (aléatoire d'une exécution à l'autre) avant de prendre la racine
   et d'arrondir au millimètre ; le C somme dans l'ordre des clés. Un écart ne pourrait venir que
   d'un résultat à un demi-millimètre près ; mesuré : 0 écart, et quatre exécutions de l'oracle
   donnent un corpus identique (même empreinte MD5).
3. **Paniques Rust** : `symmetric_eigenvalues` d'une matrice vide ou non carrée, ou d'un bloc
   2 × 2 de discriminant NaN (`unwrap`), rend `GC_ERR_ARG` ; sa boucle, sans limite en nalgebra,
   est bornée à 10⁶ tours. Un MSM7 de plus de 64 entrées de signal (doublons de signal dans
   l'époque fournie : `ArrayVec` plein, rtcm-rs panique) est omis en C ; le corpus évite ce cas.
4. **API** : `from_rtcm` et `msm_from_rtcm` prennent la charge utile d'une trame (le type
   `rtcm_rs::Message` n'existe pas en C) ; l'oracle la trame et la relit avec rtcm-rs. Le
   `HashMap<Sat, i8>` des canaux GLONASS devient un tableau (clés supposées distinctes) ; la
   fermeture d'élévation de `SignalQc::close` une fonction et son contexte ; le trait
   `SatProvider` une structure à variante (`ge_sat_provider`).
5. **Mémoire** : tableaux alloués avec leurs fonctions de libération (idempotentes) ; un échec
   d'allocation rend `GC_ERR_NOMEM`. `EpochAssembler::push` consomme le bloc (vidé même en cas
   d'erreur). VTEC du magasin SSR : copie profonde.

### Correspondance Rust → C (lot 2b)

| Rust | C |
|---|---|
| `eph::{from_rtcm, to_rtcm, to_rtcm_glonass, near_week, near_week_bdt}` | `ge_eph_from_rtcm`, `ge_eph_to_rtcm`, `ge_eph_to_rtcm_glonass` (`GE_EPH_RTCM_MAX_LEN`), `ge_eph_near_week`, `ge_eph_near_week_bdt` |
| `m.symmetric_eigenvalues()`, `Cholesky::inverse` | `cp_symmetric_eigenvalues`, `cp_cholesky_inverse` |
| `series::{analyse, DailyPoint, SeriesConfig, Step, SeriesAnalysis}` | `ge_series_analyse`, `ge_daily_point`, `ge_series_config` (+ `_default`), `ge_step`, `ge_series_analysis` (+ `_free`) |
| `network::{adjust, Link, NetworkConfig, StationResult, NetworkResult}` | `ge_network_adjust`, `ge_link`, `ge_network_config` (+ `_default`), `ge_station_result`, `ge_network_result` (+ `_free`) |
| `obs::{ObsSignal, SatObs, EpochObs, MsmBlock}` | `ge_obs_signal`, `ge_sat_obs`, `ge_epoch_obs`, `ge_msm_block` (+ `_push`, `_free`) |
| `obs::{lock_ms_4bit, lock_ms_10bit, lock_10bit_from_ms, msm_epoch, msm_sat, msm_signal_ok, msm_from_rtcm}` | mêmes noms préfixés `ge_` (`ge_msm_from_rtcm`) |
| `obs::{EpochAssembler, Msm7Encoder, encode_msm7}` | `ge_epoch_assembler_*`, `ge_msm7_encoder_*`, `ge_msm7_encode`, `ge_encode_msm7`, `ge_payloads` |
| `sigqc::{SignalQc, SigQcWindow}`, constantes IGS | `ge_signal_qc_*`, `ge_sigqc_window`, `GE_MP_MAX_M`… |
| `ssr::{SsrStore, SsrOptions, SsrSat, Timed}` | `ge_ssr_store` (`ge_ssr_store_init/free`, `ge_ssr_ingest`, `ge_ssr_epoch_of`, `ge_ssr_code_bias`, `ge_ssr_phase_bias`, `ge_ssr_iod_candidates`, `ge_ssr_matching_eph`, `ge_ssr_precise_state`, `ge_ssr_orbit_age`), `ge_ssr_options`, `ge_ssr_sat`, `ge_ssr_stamp` |
| `provider::{SatProvider, BroadcastProvider, SsrProvider, BiasSource}` | `ge_sat_provider`, `ge_provider_*`, `ge_bias_source` |

### Reste pour le lot 2c (ordre conseillé)

Fait en 2b : les points 1 à 4 de la liste ci-dessus ; le point 1 ci-dessous et `spp` sont faits en 2c
(voir « Lot 2c »). Reste de `crates/gnss-engine/src`
(≈ 17 100 lignes de code hors essais, ≈ 24 900 avec leurs essais) :

1. **Le bloc mutuellement dépendant** `ar` (1 288 lignes hors essais), `atmo` (465), `combine`
   (723), `models` (724), `ppp` (1 593), `products` (1 784), `sim` (1 174), `simatmo` (333),
   `stream` (192), `tides` (678) : ≈ 8 950 lignes, à porter d'un tenant. Briques prêtes :
   `symmetric_eigenvalues` et Cholesky (`ar`), générateur (`sim`), `obs` et `ssr` (`stream`,
   `ppp`) ; `serde_json` de `products`/`tides` à remplacer.
2. Puis `spp` (172), `crinex` (679), `frames::rtcm` (705), `hybrid` (454), `simnet` (480),
   `baseline` (594), `netrtk` (2 560), et le bloc `rxhealth` (173) / `sbf` (791) / `ubx`
   (1 525) : ≈ 8 130 lignes.

## Lot 2c : gnss-engine, troisième partie (bloc interdépendant)

Suite des lots 2a et 2b, même méthode et même banc (`oracle-engine/` → `build/corpus-engine.txt`
→ `build/test_engine`) : 43 100 cas de plus (272 738 au total), tous identiques au bit près
avec gcc-14 et clang 18 en `-std=c23`, et 64 contrôles propres au C de plus
(`engine/tests/c_engine2c.c`). Le bloc mutuellement dépendant `ar`, `atmo`, `combine`,
`models`, `ppp`, `products`, `sim`, `simatmo`, `stream`, `tides` est porté en entier, puis `spp`
(début du lot suivant). Aucune dépendance externe : bibliothèque standard C et libm.

Les mondes simulés ne passent pas par le corpus : l'oracle n'écrit que la configuration du
simulateur ; le C reconstruit le monde avec son propre simulateur (générateur ChaCha12 et
ziggurat déjà portés), génère les mesures et la vérité, puis les passe au filtre PPP, à la
résolution des ambiguïtés, au modèle régional, à la position autonome. La moindre différence
d'un tirage, d'une éphéméride quantifiée ou d'une opération du filtre ferait diverger toute la
suite des époques : la parité observée porte donc sur la chaîne entière.

### Modules portés et prouvés (lot 2c)

| Rust | C | Cas |
|---|---|---:|
| `models` : vecteurs, `Geodetic` (ECEF, ENU), azimut/élévation, Sagnac, `geometric_range`, Saastamoinen, Niell, gradients, `day_of_year`, point de percée, Legendre normalisées, `vtec_eval`, `iono_delay_m`, Soleil/Lune, `rotz`, `solid_tide_body`, `solid_tide`, axes du satellite, enroulement de phase, `AntennaModel` (PCO/PCV, replis de bande journalisés et partagés par les copies) | `ge_models.h` | 20 600 |
| `tides` : marée solide IERS 2010 (étapes 1 et 2), arguments fondamentaux, marée permanente, pôle moyen, marée polaire, ondes BLQ, corrections nodales, `OceanLoading`, `parse_blq`, `Blq::station`, `StationTides` | `ge_tides.h` | 7 000 |
| `simatmo` : `Atmosphere` (plan, VTEC avec bosse et onde, rayons `Shell`/`Parallel`, troposphère) | `ge_simatmo.h` | 3 000 |
| `combine` : `corrections_from_state`, `combine` (datums d'horloge, moyenne robuste, observateurs), `CombineResult::to_store`, `combine_biases`, `header`, `to_messages` (découpage en trames) | `ge_combine.h` | 3 700 |
| `stream` : `Feeder` (`new`, `replay`, `push`, `take_new_ephemerides`, `reset_framing`, `flush`, `summary`, statistiques) | `ge_stream.h` | 800 (flux tronçonnés : éphémérides, SSR, MSM7, bruit) |
| `products` : `parse_rinex_obs`, `parse_rinex_nav` (3.0x et 4.0x), `parse_sp3`, `parse_clk`, `parse_bia`, `parse_antex`, `Antex` (`receiver`, `receiver_or_no_radome`, `merge_receivers`, `receiver_names`, `satellite`), `antenna_key`, `receiver_antenna`, `PreciseProvider`, écrivains RINEX obs/nav 3.04/3.05/4.02, SP3-d, CLK, SINEX BIAS | `ge_products.h` | 7 000 (textes écrits puis altérés : lignes supprimées, dupliquées, tronquées, caractères remplacés, versions et types faux) |
| `sim` : `SimWorld` (`new`, `generate_with_truth`, `next_epoch_with_truth`, `extend_nav`, `truth_state`, `truth_position`, `truth_zwd`, `truth_vtec`, `truth_sat_bias`, `truth_ssr_messages`, fournisseurs vérité et SSR), `Elements`, `constellation` | `ge_sim.h` | 400 mondes (GPS, Galileo, BeiDou, GLONASS ; mouvements ; sauts ; atmosphère commune) |
| `ppp` (`Ppp::process`, `process_with`, états, sauts de cycle, tests d'innovation, facteurs de variance, solution), `ar` (`resolve` : sélection, LAMBDA, fixation partielle, ratio, cohérence et identification, résidus, position déterminée et précise, maintien et retour arrière, textes des refus), `atmo` (`extract`, `fit`, `RegionalModel`, `Unbiased`, `to_vtec`, `to_message`, `SsrVtec`) | `ge_ppp.h`, `ge_ar.h`, `ge_atmo.h` | 300 (240 filtres sur 10 à 80 époques, 60 réseaux de 3 à 5 bases et un rover contraint) |
| `spp` : `solve` | `ge_spp.h` | 300 (époques altérées : doublons, codes aberrants, satellites retirés) |

Lecteurs de fichiers et distributeur RTCM sous **libFuzzer** (`make fuzz`, clang, ASan +
UBSan) : `fz_rinex_obs`, `fz_rinex_nav`, `fz_sp3_clk` (avec le fournisseur précis), `fz_bia`,
`fz_antex`, `fz_blq`, `fz_feeder`. Le fuzzing a trouvé une arithmétique sur pointeur nul dans le
Framer du lot 1 (aucun octet poussé) : corrigée, sans effet sur la parité. `fz_feeder` passe aussi
chaque trame retenue à tous les décodeurs du lot 1 ; `fz_rtcm_charge` leur donne une charge utile
quelconque, puis la trame à CRC valide au distributeur ; `fz_rtcm_transfo` réencode les messages
1021, 1023, 1025, 1026 et 1027 décodés, qui doivent se relire à l'identique ; `fz_nmea_gga` et
`fz_rinex_qc` lisent une GGA et un fichier d'observations. La CI lance `fuzz-moteur`, `fuzz-vrs`,
`fuzz-rover` et `fuzz-android` (`.github/workflows/fuzz.yml`).

### Ce qui garantit le bit près (lot 2c)

- Chaque produit, inverse, Cholesky, LU, SVD et valeurs propres du filtre passe par `linalg.h`
  (lots 2a/2b), dans l'ordre exact des opérations de nalgebra ; `+=` sur une matrice nulle est
  refait tel quel (0 + (−0) = +0) ; sommes `Iterator::sum` depuis −0, `fold(0.0, f64::max)`
  par `fmax` depuis +0 ; `max_by` (dernier maximum) et `min_by` (premier minimum) ; tris stables.
- `format!` : `{:w.p}`, `{:.pE}` (exposant Rust), `{:+03}`, largeurs et troncatures comptées
  en caractères Unicode, `{}` le plus court ; textes `Display` (`ProductError`, `PppError`,
  `ArRefusal` avec la virgule décimale) comparés octet pour octet.
- `str::lines`, `trim`, `split_whitespace` (espaces Unicode), `parse::<f64/i64/u32/i8/u8>` et
  `partition_point` (recherche dichotomique de la bibliothèque Rust, reproduite pour donner le même
  indice même sur une série non triée).

### Tolérances et écarts (lot 2c)

1. **NaN calculés** : comme aux lots précédents ; aucune autre tolérance numérique. Écart mesuré
   sur tout le corpus : **0 ulp**.
2. **Ordre d'une table de hachage dans le Rust** (résultat différent d'une exécution à l'autre du
   Rust lui-même) ; le C prend un ordre fixe, le corpus évite ces cas :
   - contrainte ionosphérique PPP-RTK (`process_with`) avec plusieurs constellations : les lignes
     sont ajoutées dans l'ordre d'un `HashMap<Sys, _>`, ce qui change l'ordre des lignes de la
     matrice et donc les arrondis ; le C suit l'ordre des constellations ; rover GPS seul dans le
     corpus ;
   - `Antex::receiver` quand plusieurs calibrations du même nom (séries différentes, sans
     générique ni série exacte) ou de même clé et même série existent, et
     `PreciseProvider` quand l'antenne satellite n'a ni la bande demandée ni la bande 1
     (`pco.values().next()`) : le C prend la première insérée ;
   - `parse_clk` avec une seconde NaN : comparateur incohérent, résultat propre à l'algorithme
     de tri de Rust ; le C trie de façon stable (identique pour tout fichier sans NaN).
3. **Paniques Rust** rendues en codes : série d'horloge d'un seul point (`clamp(1, 0)`) → pas
   d'horloge CLK (repli SP3) ; amplitudes de biais négatives du simulateur (`gen_range`) →
   `GC_ERR_ARG` ; `fit` avec un plafond de biais négatif → `GC_ERR_ARG` ; valeurs propres de
   discriminant NaN dans le contrôle de position → refus `Numerical`. Le corpus évite ces cas
   pour le Rust.
4. **Horloge du système** : `write_rinex_obs`, `rinex_obs_header`, `write_rinex_nav(_version)`
   datent la ligne `PGM / RUN BY / DATE` ; on compare les variantes datées et l'en-tête sans
   cette ligne. `GE_PKG_VERSION` (« 0.1.0 ») reprend `CARGO_PKG_VERSION`, vérifié par l'oracle.
5. **API** : textes en octets avec longueur (UTF-8 invalide lu sans débordement, champ ""),
   tables de hachage → tableaux à clés distinctes ; traits `SatProvider` et `IonoModel` → tables
   de fonctions (`GE_PROVIDER_CUSTOM`, `ge_iono_model`) ; `Arc<FallbackLog>` → journal à compteur
   de références, non protégé entre fils (comme `LeapSource`) ; `PppConfig::rcv_antenna` et
   `StationTides::ocean` empruntés ; serde non porté.
6. **Mémoire** : tableaux alloués, fonctions de libération idempotentes, `GC_ERR_NOMEM`.
7. **valgrind** : tout le corpus sauf les cas lourds (`sim_world`, `ppp_run`, `ppp_atmo`), dont
   les 12 premiers de chaque sorte (plusieurs secondes chacun sous valgrind) ; ils passent tous
   sous AddressSanitizer.

### Correspondance Rust → C (lot 2c)

| Rust | C |
|---|---|
| `models::*`, `Geodetic`, `AntennaModel`, `FallbackLog` | `ge_dot`… `ge_geodetic_*`, `ge_azimuth_elevation`, `ge_niell_mapping`…, `ge_antenna_model` (+ `_init/_clone/_free`), `ge_antenna_*` |
| `tides::*`, `OceanLoading`, `Blq`, `StationTides` | `ge_solid_tide_iers`, `ge_tides_solid_tide`, `ge_pole_tide_enu`…, `ge_ocean_loading`, `ge_parse_blq`, `ge_blq`, `ge_station_tides` |
| `simatmo::Atmosphere` | `ge_atmosphere` (+ `ge_atmosphere_*`) |
| `combine::*` | `ge_combine`, `ge_combine_biases`, `ge_combine_to_messages`, `ge_combine_result_to_store`, `ge_combine_header`, `ge_corrections_from_state` |
| `stream::Feeder` | `ge_feeder` (+ `ge_feeder_*`) |
| `products::*`, `PreciseProvider` | `ge_parse_*`, `ge_write_*`, `ge_antex*`, `ge_precise_provider` (+ `ge_precise_provider_as`) ; écart voulu avec le Rust : variation du centre de phase des antennes de satellite (`ge_antex_satellite_variation`, `docs/moteur.md`) |
| `sim::SimWorld`, `SimConfig`, `TruthProvider` | `ge_sim_world`, `ge_sim_config`, `ge_sim_provider`, `ge_sim_ssr_provider` |
| `ppp::Ppp`, `PppConfig`, `Solution`, `PppError`, `StateKey` | `ge_ppp`, `ge_ppp_config`, `ge_ppp_solution`, `ge_ppp_error`, `ge_state_key` |
| `ar::{resolve, ArConfig, ArRefusal, ArSummary, ArResult, ArMemory}` | `ge_ar_resolve`, `ge_ar_config`, `ge_ar_refusal` (+ `_format`), `ge_ar_summary`, `ge_ar_result`, `ge_ar_memory` |
| `atmo::*`, `IonoModel` | `ge_atmo_extract`, `ge_atmo_fit`, `ge_regional_model`, `ge_atmo_to_vtec`, `ge_atmo_to_message`, `ge_ssr_vtec`, `ge_iono_model` |
| `spp::solve` | `ge_spp_solve` |

### Reste pour le lot suivant

Fait au lot 2d (voir ci-dessous) : `crinex`, `frames::rtcm`, `hybrid`, `simnet`, `baseline`,
`netrtk`, `rxhealth`, `sbf`, `ubx`.

## Lot 2d : gnss-engine, fin du port

Suite des lots 2a à 2c, même méthode et même banc (`oracle-engine/` → `build/corpus-engine.txt`
→ `build/test_engine`) : 21 983 cas de plus (294 721 au total), tous identiques au bit près
avec gcc-14 et clang 18 en `-std=c23`, et 56 contrôles propres au C de plus
(`engine/tests/c_engine2d.c`). Avec ce lot, **tout `crates/gnss-engine/src` est porté**
(hors `serde` et la sortie `Debug`, comme aux lots précédents). Aucune dépendance externe :
bibliothèque standard C et libm.

Comme au lot 2c, les mondes et réseaux simulés ne passent pas par le corpus : l'oracle écrit la
configuration, le C refait la simulation (simnet, baseline, netrtk, flux UBX/SBF) puis toute la
chaîne ; les altérations aléatoires des mesures sont rejouées en C par le même générateur
splitmix64 que l'oracle (`orng_*`, `bl_alter`).

### Modules portés et prouvés (lot 2d)

| Rust | C | Cas |
|---|---|---:|
| `crinex` : `compress`, `Compressor` (`push_line`, `take`, `finish`), `CrxWriter` (écrivain intérieur = fonction), `decompress`, `decompress_limited`, `CrxError` | `ge_crinex.h` | 3 000 (RINEX écrits par gnss-engine, enrichis d'horloges, d'événements, de valeurs extrêmes et d'indicateurs non ASCII, puis altérés ; CRINEX altérés ; limites de sortie ; découpage quelconque, UTF-8 coupé compris) |
| `frames::rtcm` : `ConventionRotation`, `RepereBase`, `Zone::robuste`, `helmert_1021`, `appliquer_1021`, `ProjectionFrance` (`parse`, `epsg`, `lcc_1026`), `Lcc` (`from_1026`, `forward`, `inverse`), `GrilleReguliere` (`new`, `parse_mgrd`, `parse_texte`, `charger`, `ondulation`), `noeud_grille`, `residus_1023`, `dh_interpole`, `ErreurGrille` | `ge_frames_rtcm.h` | 5 900 (fichiers réels lus : MGRD, texte, UTF-8 invalide, chemin absent, dossier) |
| `hybrid` : `Coupler::step` (admission, repères, points, cohérence χ², intersection de covariances par section dorée), `sigma_hu`, `Refusal` (+ `Display`) | `ge_hybrid.h` | 1 300 (suites de 1 à 12 époques) |
| `simnet` : `NetReceiver`, `NetworkConfig`, `simulate`, `triangle`, `grid`, `sparse`, `distance_km`, `plane_weights`, `NetworkTruth` (`from_run`, `to_json`, `from_json`, `receiver`), `ReceiverTruth::plane_km`, `EpochRecord::sat`, `SatRecord::iono_m` | `ge_simnet.h` | 3 533 (120 réseaux simulés ; 3 000 vérités quelconques écrites puis relues, textes JSON altérés ; 13 balayages de flottants : 2 098 puissances de deux, valeurs à mi-chemin) |
| `baseline` : `BaselineProvider`, `BaselineConfig`, `Baseline` (`push_reference`, `push_rover`, `process_pair`, simples différences, harmonisation des codes, troposphère relative, `move_reference`, `reset`, `signal_codes`, `antenna_fallbacks`), `l2w_unreliable`, `same_signal` | `ge_baseline.h` | 450 (150 paires de récepteurs simulées, filtre PPP complet à chaque époque) |
| `netrtk` : `NetConfig`, `L2Code`, `L2Tracked`, `NetStation`, `validate_integers`, `band_plan`, `l2_plan`, `l2_station_plan`, `Link` (sélection des signaux, Melbourne-Wübbena, filtre de voie étroite, maintien, surveillance), `LinkEpoch::double_differences`, `delaunay`, `NetCore` (`new`, `process`, fermetures, `corrections_from`, `inject_integer_error`, `link_between`), `ClosureStats`, `TruthStats::compare` | `ge_netrtk.h` | 3 000 (100 réseaux de 3 à 6 bases simulés sur 5 à 50 époques, avec entiers fixés, maintenus, relâchés et repris par la fermeture) |
| `ubx` : bits, `parse_nav_pvt`, `frame`, `Deframer`, `parse_rawx`, `rawx_leap`, `encode_rawx`, `parse_sfrbx`, LNAV, I/NAV (CRC), BeiDou D1, GLONASS (décodeurs et `encode_*`), `encode_sfrbx`, `NavDecoder` (pages UTC → source GPS − UTC, deux décodages identiques), `Converter` | `ge_ubx.h` | dans les 4 934 ci-dessous |
| `sbf` : `crc16`, `block`, `Deframer`, `block_id`, `block_time`, `parse_pvt_geodetic`, `sat_of`, `signal_of`, `parse_meas_epoch`, `encode_meas_epoch`, trames de navigation brutes, `encode_raw_nav`, `Converter` ; `rxhealth` : `from_sbf_receiver_status`, `from_ubx_mon_rf`, encodeurs | `ge_sbf.h`, `ge_rxhealth.h` | 4 934 (mondes simulés encodés en UBX et en SBF, éphémérides des quatre constellations, pages UTC, altérations, découpage quelconque ; 2 000 charges quelconques ; 96 `rx_nav_semaine` : dernière heure de la semaine GPS ; 38 `rx_nav_bdt` : fin de semaine BDT) |

Lecteurs sous **libFuzzer** (`make fuzz`) : `fz_crinex` (décompression, compression puis
relecture, écrivain par morceaux), `fz_sbf`, `fz_ubx` (convertisseurs puis réencodage de ce qui
en sort ; puis la même entrée dans un bloc à CRC ou une trame à somme valide). Deux entrées fautives
corrigées dans l'ancien convertisseur SBF en Rust servent de graines (`engine/fuzz/graines/sbf/`).

### Ce qui garantit le bit près (lot 2d)

- Tout le calcul matriciel (hybrid, netrtk) passe par `linalg.h` dans l'ordre de nalgebra
  (`Matrix3` compris : mêmes chemins génériques) ; sommes depuis −0, `trace` depuis +0,
  `max_by` (dernier maximum), `min_by` (premier minimum), `binary_search_by` reproduit (indice
  rendu identique avec des doublons), tris stables.
- `serde_json` 1.0.154 : écriture des flottants par **zmij** (plus court, notation fixe pour un
  exposant décimal de −5 à 15, sinon `1.234e+33`), y compris ses arrondis à mi-chemin (« 2,5 »
  ramené à 2 sur le chiffre supplémentaire, arrondi vers le bas des puissances de deux quand le
  candidat se relit) ; échappements ; relecture par la grammaire de serde_json (nombres en u64,
  i64 ou f64, conversion **non correctement arrondie** `significande × 10^e` de la version sans
  `float_roundtrip`, la seule activée pour l'oracle), règles des dérivations serde (objet ou
  tableau, champs inconnus ignorés par un saut itératif, doublons et absences refusés,
  `Option` absente = None, énumérations en chaîne ou `{"nom": null}`).
- Formats Rust : `{:<40.40}`, `{:>w}`, `{:06.3}`, `{:.4}` de NaN et ±inf, `{:?}` des variantes,
  `c as char` (Latin-1) des indicateurs CRINEX, `from_utf8_lossy`, `trim_end` Unicode.

### Tolérances et écarts (lot 2d)

1. **NaN calculés** : comme aux lots précédents ; aucune autre tolérance numérique. Écart mesuré
   sur tout le corpus : **0 ulp**.
2. **`NetworkTruth::from_json`** : le refus est comparé (même entrée acceptée ou refusée, même
   valeur relue au bit près), pas le texte de l'erreur de serde_json (« missing field … at line
   1 column 23 ») : le C rend GC_ERR_DOMAIN et un texte à lui. Mesuré : 3 000 textes, 0 écart
   d'acceptation ou de valeur.
3. **Ordre d'une table de hachage** : `ubx`/`sbf` `ephemerides()` rendent les éphémérides dans
   l'ordre des satellites (ordre d'un `HashMap` en Rust, l'oracle les trie) ; les autres
   `HashMap`/`HashSet` (netrtk, baseline) n'ont pas d'ordre visible (opérations
   indépendantes), vérifié par la parité.
4. **Source GPS − UTC** : les convertisseurs UBX/SBF nourrissent la source de leur
   `NavDecoder` (`leap`, nullptr = source globale, non protégée entre fils comme au lot 2a) ;
   le corpus leur donne une source propre à chaque cas pour ne pas changer l'état global entre
   les cas.
5. **Paniques Rust** rendues en codes : indice hors tableau de `GrilleReguliere::parse_texte`
   (impossible pour un texte cohérent) → GC_ERR_ARG ; dimensions incohérentes de
   `validate_integers` → GC_ERR_ARG.
6. **API** : `CrxWriter<W>` prend une fonction d'écriture et son contexte (erreur de
   l'écrivain : GC_ERR_ARG) ; `Compressor::finish` ne consomme pas l'objet ; `GrilleGeoide`
   est une table de fonctions ; `charger` prend un chemin terminé par NUL et rend le texte
   d'erreur du système comme Rust (« … (os error N) ») ; stations, noms et antennes de
   `NetCore` et `Baseline` empruntés.
7. **Mémoire** : tableaux alloués, fonctions de libération idempotentes, `GC_ERR_NOMEM`.
8. **valgrind** : en plus des cas lourds du lot 2c, les 12 premiers `sn_simulate`, `bl_run`,
   `nr_run` et `rx_stream` (mondes simulés) ; tous passent sous AddressSanitizer.

### Correspondance Rust → C (lot 2d)

| Rust | C |
|---|---|
| `crinex::*` | `ge_crx_compress`, `ge_crx_decompress(_limited)`, `ge_crx_compressor_*`, `ge_crx_writer_*`, `ge_crx_error` |
| `frames::rtcm::*` | `ge_helmert_1021`, `ge_appliquer_1021`, `ge_zone_robuste`, `ge_projection_france_*`, `ge_lcc_*`, `ge_grille_*`, `ge_noeud_grille`, `ge_residus_1023`, `ge_dh_interpole`, `ge_erreur_grille` |
| `hybrid::*` | `ge_coupler_new`, `ge_coupler_step`, `ge_hy_policy`, `ge_hy_branch`, `ge_hy_refusal` (+ `_format`), `ge_sigma_hu` |
| `simnet::*` | `ge_net_receiver_*`, `ge_simnet_config_*`, `ge_simnet_simulate`, `ge_simnet_triangle/grid/sparse`, `ge_simnet_plane_weights`, `ge_network_truth_*` |
| `baseline::*` | `ge_baseline_*`, `ge_baseline_provider`, `ge_l2w_unreliable`, `ge_same_signal` |
| `netrtk::*` | `ge_net_config`, `ge_validate_integers`, `ge_band_plan_of`, `ge_l2_plan`, `ge_l2_station_plan`, `ge_delaunay`, `ge_net_core_*`, `ge_net_link_*`, `ge_link_epoch_double_differences`, `ge_truth_stats_compare` |
| `ubx::*`, `sbf::*`, `rxhealth::*` | `ge_ubx_*`, `ge_sbf_*`, `ge_nav_*`, `ge_encode_lnav/inav/bds_d1/glo`, `ge_rx_health_*` |

### Reste

Rien de `crates/gnss-engine/src` : le paquet est entièrement porté. Restent hors du port, comme
aux lots précédents : les dérivations `serde` (sauf le fichier de vérité de simnet, porté),
les sorties `Debug`, les essais Rust (`#[cfg(test)]`) et `examples/`.

## Lot 3 : moteur rattrapé, puis gnss-vrs

Branche `travail/c-port-vrs`, partie de `travail/c-port-engine-2d` (#288). Le Rust est celui de
`travail/vrs-antenne-ancrage` (#272, intégration #270) et de `travail/etat-moteur-reseau`
(contrat 22), fusionnés tels quels : aucun fichier de `crates/` n'est écrit par ce lot
(`git diff` sur `crates/` ne montre que les deux fusions ; seul `CHANGELOG.md` était en conflit,
les deux entrées sont gardées).

### Moteur rattrapé (gnss-engine)

Les 294 721 cas des lots 2a à 2d, régénérés sur le Rust fusionné, restent identiques après les
changements ci-dessous (avant eux : 2 421 écarts, sur `obs_msm7`, `ppp_run` et `nr_run`).
3 890 cas nouveaux : **298 611 cas, 0 écart**.

| Rust (changement) | C | Cas nouveaux |
|---|---|---:|
| `bases.rs` (nouveau) : `ReglagesBases`, `SurveillanceBases` (`new`, `variations`, `noter`, `avancer`, `ecartee`, `zone_ecartee`, `position_appliquee`), `EvenementBase`, `Variation` | `ge_bases.h` | 1 500 `bs_avancer` (logique seule : sauts, retours, bruit, liaisons défixées ou absentes, 1 à 30 s, numéros de liaison jusqu'à 10⁹) ; 40 `bs_run` (réseaux simulés de 50 à 120 époques dont une base saute de 15 à 30 cm, avec retour parfois : 13 mises de côté, 4 retours, 8 nouvelles positions, 3 réintégrations, 3 suivis perdus) |
| `netrtk` : `surveillance_only`, `surveillance_links`, `Link::surveillance_only`, `deplacer_station`, fenêtres en secondes (`duree_epoques`, `seuil_relachement` : saut Melbourne–Wübbena, résidu « installé », bloc de surveillance) | `ge_net_config` (`ge_name`, `ge_name_pair`), `ge_net_core_move_station` | 60 `nr_surv` (5, 10, 30 s ; stations et liaisons de surveillance tirées, noms inconnus, doublons ; base déplacée) |
| `obs` : distance grossière MSM7 au plus près (`rough_range_ms`) | `ge_obs.c` | 1 200 `obs_msm7_proche` (deux signaux à ±8 à ±146 m, balayage du pas de 293 m, limite d'une milliseconde) |
| `ppp` : seuil GF au moins celui de 30 s, saut MW et rejets jugés sur `noise_correlation_s`, début d'arc (`arc_span_s`) | `ge_ppp.c` | 60 `ppp_run_step` (1, 5, 10 s ; résolution d'ambiguïtés toujours active) |
| `ar` : `ArConfig::min_arc_step_s`, `AmbInfo::arc_span_s` | `ge_ar.h` | (dans `ppp_run_step`) |
| `products` : enregistrements SBAS (trois lignes) sautés | `ge_products.c` | 800 `pr_nav_sbas` (SBAS insérés, tronqués, en RINEX 3 et 4) |
| `ubx`, `sbf` : `encode_lnav` et `encode_inav` prennent l'instant d'émission ; semaine d'émission (pas celle de toe) dans la sous-trame 1 GPS et le mot 5 Galileo | `ge_ubx.c`, `ge_sbf.c`, `ge_ubx.h` | 96 `rx_nav_semaine` (mondes lancés samedi 2026-11-28 à 23:00 UTC, toe 0 de la semaine suivante, et à 22:00 UTC en témoin ; toe relue en UBX et en SBF) |
| `eph`, `ubx` : toe et toc BeiDou (D1, 1042) ramenées près de la réception (`near_week_bdt`) ; `encode_bds_d1` prend l'instant d'émission et écrit sa semaine | `ge_eph_rtcm.c`, `ge_ubx.c`, `ge_sbf.c`, `ge_eph.h`, `ge_ubx.h` | 38 `rx_nav_bdt` (D1 en UBX et SBF, mondes lancés samedi 2026-11-28 à 23:00 UTC et à 22:00 en témoin) et 96 `eph_from_rtcm` (1042, semaine de toe ou d'émission) |

### gnss-vrs : modules portés et prouvés

Oracle séparé `oracle-vrs/` (espace de travail vide, Cargo.lock tiré du Cargo.lock racine,
`tok.rs` partagé avec `oracle-engine`) → `build/corpus-vrs.txt` → `build/test_vrs`.
**16 130 cas, 0 écart** ; contrôles propres au C dans `vrs/tests/c_vrs.c`.

| Rust | C | Cas |
|---|---|---:|
| `geometrie` : `Plan` (`du_reseau`, `projeter`, `projeter_geo`), `coordonnees`, `poids_barycentriques`, `dans_le_triangle`, `surface_ancree`, `Ajustement::predire` | `gv_geometrie.h` | 7 500 |
| `tropo` (module privé) : `incline`, `ecart_altitude`, `incertitude`, `geometrie`, `lire_l2`, `raison_codes` | `gv_tropo.h` | dans `gv_scene` (+ contrôles C) |
| `champ` : `erreurs_triangle` (constante de fermeture par constellation), `interpoler` (linéaire, moindres carrés) | `gv_champ.h` | dans `gv_scene` |
| `synthese` : `synthetiser`, `juger`, `servir`, `Decision::qualite`, `horloge_virtuelle`, `visee` (sortie RTCM 1005/1006 + MSM7) | `gv_synthese.h` | 20 `gv_scene` : les quatre scènes des essais du crate (`essais_obs.rs` : triangle de 52 km, rover au centre ; antennes des bases décalées ; horloges imposées ; 1 Hz, 1 100 s) et 16 variantes (graine, 5 à 30 s, bruit, marées, enroulement, horloges). À chaque époque : interpolation, erreurs du triangle, `servir` au rover (encodeur gardé), `synthetiser` à un autre point (1006 avec hauteur, hauteur négative, 1005), `juger` hors du réseau, `servir` par moindres carrés. **≈ 600 ko de trames RTCM servies, identiques octet pour octet** |
| `tuiles::pavage` : `Tuile` (`voisines`, `pas_vers`, `identifiant`, `nom`), `Pavage` (plan, tuile, centre, sommets, norme hexagonale, marge), `Affectation::suivre` | `gv_pavage.h` | 4 500 |
| `biais_site` : `ReglagesSite`, `BiaisSite` (`new`, `case`, `corriger`, `noter`, `fermer`), `EtatSite::texte`, `Fermeture`, `jour_de`, `aaaa_jjj`, `lire_jour`, `lire_historique`, `ecrire_historique` | `gv_biais_site.h` | 2 100 (historiques CSV altérés ; 600 calages sur 0 à 400 époques : carte connue, apprentissage, biais trop grand, changement) |
| `temoin` : `ReglagesTemoin`, `Constat`, `Garde` (`noter`, `noter_sans_filtre`, `retiree`, `prendre_relance`), `Temoin` (`mesure`, `virtuelle`, `calculer`, `relancer`), `deplacer_antenne(_enu)` | `gv_temoin.h` | 2 010 (2 000 suites de constats ; 10 scènes de 30 min où la station virtuelle servie à la base PRES est rejouée par le témoin, 1033 ajouté ou non, ANTEX d'essai, antenne déplacée) |

Entrées extérieures sous **libFuzzer** (`make fuzz`, cible `fuzz-vrs`) : `fz_vrs_historique`
(CSV du biais du site, relu, réécrit, rejoué), `fz_vrs_temoin_rtcm` (trames reçues par le
témoin), `fz_vrs_l2` (texte des signaux d'une liaison).

### Ce qui garantit le bit près (lot 3)

- Mêmes règles qu'aux lots 2 : `linalg.h` dans l'ordre de nalgebra (`transpose() * a` par le
  produit général, FMA de matrixmultiply au-delà de 5), LU de nalgebra, `max_by` (dernier
  maximum), `min_by` (premier), tris stables, sommes depuis −0, `powi`, `hypot` et `round` de la
  libm, `as i32` saturant, arithmétique entière à repli.
- `BTreeMap` → tableaux triés ; `HashMap` sans ordre visible (champ, constantes par
  constellation) ; formats `{:+.0}`, `{:.1}`, `{:03}`, `{:+}` reproduits.

### Tolérances et écarts (lot 3)

1. **NaN calculés** (`fc`) : comme aux lots précédents ; aucune autre tolérance. Écart mesuré :
   **0 ulp** sur les deux corpus.
2. **API** : structures Rust à état (`SurveillanceBases`, `BiaisSite`, `Garde`, `Temoin`)
   opaques, avec accesseurs ; `Temoin::arp` et `materiel` (champs publics) par
   `gv_temoin_set_arp`/`_set_materiel` ; noms et listes de surveillance de `NetConfig`
   empruntés (`ge_name`) ; antennes de l'ANTEX recopiées par le témoin (le Rust les clone).
3. **`deplacer_station`** remet `surveillance_only` à faux sur les liaisons recréées, comme
   `Link::new` en Rust (le C ne corrige pas ce comportement).
4. **valgrind** : les 6 premières `gv_scene` et `gv_temoin` (scènes simulées), tout le reste du
   corpus ; tout passe sous AddressSanitizer.
5. **Écart voulu avec le Rust (décision du propriétaire, 16/12/2026) : la 1033 de la voie réseau.**
   `composer` ramène les observations de la station virtuelle à une antenne neutre à l'ARP (la
   correction d'antenne de la base d'ancrage, trouvée dans l'ANTEX, est retirée). Le Rust joignait
   pourtant la 1033 de l'ancre, avec son antenne réelle (`ajouter_materiel`, réglage `materiel-ancre`,
   actif par défaut) : un rover qui lit cette 1033 réappliquait une correction déjà faite (double
   correction). Le C annonce maintenant `ADVNULLANTENNA  NONE` (`GV_ANTENNE_NULLE`, comme la voie tuile
   et le VBS+) **quand les observations ont été neutralisées** (`gv_synthese.antenne_neutralisee`) ; le
   numéro de série et le réglage d'antenne sont remis à zéro, récepteur et micrologiciel de l'ancre
   restent. Quand l'antenne de l'ancre n'est pas dans l'ANTEX, rien n'a été retiré : la 1033 reste celle
   de l'ancre, comme avant. `materiel-ancre=non` ne joint toujours aucune 1033. Le témoin interne lit
   cette même 1033 : il ne réapplique plus l'antenne de l'ancre aux observations déjà neutralisées.
   *Ce que le Rust enverrait encore* : la 1033 de l'ancre avec son antenne réelle, dans tous les cas.
   Preuve : `vrs/tests/c_materiel.c` (1005 = position demandée à 1e-4 m ; 1033 = `ADVNULLANTENNA`
   exactement quand les observations sont neutralisées, observations égales à celles d'une base sans
   antenne à 1 mm près). Le banc de parité `repetition.py` compare octet pour octet la station virtuelle servie au
   rover, à une exception explicite : les 1033 se comparent champ par champ (le Rust annonce une
   antenne réelle non vide, le C `ADVNULLANTENNA  NONE`, réglage 0, sans numéro de série ; station,
   récepteur, micrologiciel et numéro du récepteur identiques), et toutes les autres trames (1005,
   MSM7) doivent être identiques, dans le même ordre, avec un CRC valide ; une station virtuelle sans
   aucune 1033 est un échec. Les 1033 des bases publiées par `rejeu` restent comparées octet pour octet.

### Lot 3b (branche `travail/c-port-vrs-2`) : porté depuis

| Rust | C | Preuve |
|---|---|---|
| `ligne.rs` (+ lecture du catalogue de `preuve.rs`) | `gv_ligne.c`, `gv_preuve_lire.c` (interne `gv_preuve.h`) | banc des commandes Rust/C (`vrs/banc/comparer.sh`, jeux simulés `gv-jeux`) : 46 cas, 0 écart |
| `humide.rs` | `gv_humide.h`/`.c` | oracle 6 000 cas (`gv_ecart_zenithal`, `gv_ajuster`) ; banc des commandes 28 cas, 0 écart |
| `tuiles/service.rs` | `gv_tuiles.h`/`.c` | oracle 16 scènes `gv_tuiles` + 400 `gv_trames_station`, 0 écart |
| `service.rs` (état du service détaillé ci-dessous) | `gv_service.h`/`.c`, `gv_ecoute.h`/`.c` (libevent) | oracle 3 000 `gv_lire` + 600 `gv_service` ; banc réseau 127.0.0.1 (`vrs/banc/reseau.py`) 42 échanges, 0 écart ; 16 cas de ligne de commande |
| `preuve.rs` (commande : `une_cible`, `un_creneau`, sondes des fixations, `decrire_maille`, `decrire_l2`, affichage, JSON) | `gv_preuve.c` (`gv_preuve_lancer`) ; `{:?}` d'un f64 (`gv_ds_dbg`, `gv_outils.h`) et d'un `EvenementBase` (`gv_ds_evenement`, `gv_preuve.h`) | oracle 4 000 `gv_dbg_f64` + 1 500 `gv_dbg_evenement` ; banc des commandes 51 cas (5 réseaux, créneaux, `--json`, `--sonde`, surveillance des bases avec antennes déplacées, 1 Hz, 37 chemins d'erreur), 0 écart avec gcc-14 et clang, propre sous ASan+UBSan ; 11 cas sous valgrind |
| `repetition/` (`mod`, `fabrique`, `reprise`, `rejeu`, `reseau` avec `jumeau`, `mobile`) | `gv_repetition.h`, `gv_rep.c`, `gv_rep_reprise.c`, `gv_rep_fabrique.c`, `gv_rep_rejeu.c`, `gv_rep_reseau.c`/`.h`, `gv_rep_jumeau.c`, `gv_rep_mobile.c`, `gv_rep_abo.c`/`.h` (abonnements NTRIP sur libevent) | banc des commandes `cas-repetition.txt` (position, fusionner, fabrique, jumeau, erreurs des sept sous-commandes) ; banc temps réel `vrs/banc/repetition.py` (`make banc-repetition`) : faux caster NTRIP sur 127.0.0.1, rejeu, reseau et mobile Rust puis C, 25 comparaisons, 0 écart |
| `tuiles/banc.rs` | `gv_tuiles_banc.c` | banc des commandes `cas-tuiles.txt` (fabrique, parcours tuiles et VRS, charge), 0 écart |
| `bin/gnss-vrs.rs` | `vrs/bin/gnss_vrs.c` → `build/gnss-vrs` | toutes les commandes |

Répétition et banc des tuiles : le Rust a un fil par station (`rejeu`), par base écoutée et par
rover (`reseau`), par abonnement (`mobile`), reliés par des canaux ; le C n'a qu'un fil par
programme : époques des stations rangées par instant d'envoi (`rejeu`), boucle libevent pour les
abonnements, les écoutes et les rovers (`reseau`, `mobile`). La connexion au caster et la lecture
de son en-tête restent bloquantes, comme en Rust. La veille d'une nouvelle génération (`--reprise`)
se fait dans les attentes (au plus une fois par seconde), pas dans un fil. Les durées de calcul,
la mémoire et la date d'un RINEX écrit sont les seules différences normalisées par
`comparer.sh`. Entrées nouvelles sous libFuzzer : `coordonnees.csv`, fichier de génération et
journal d'une reprise, en-tête des réponses du caster, `truth.json`.

`preuve` : le JSON de `--json` est écrit à la main par `format!` (`{}` et `{:.p}` de Rust, seuls
`\` et `"` échappés), pas par serde_json : il n'utilise donc pas `ge_json`. Les événements de la
surveillance des bases sont écrits en `Debug` (`{e:?}`) ; `gv-jeux` écrit pour cela deux jours de
plus : `2026-306` (rgp9 à 30 s, antennes d'AGDE et de MICH déplacées par `deplacer_antenne`) et
`2026-307` (rgp9 à 1 Hz, 15 min). Aucune entrée extérieure nouvelle (SINEX, RINEX/CRINEX, ANTEX
sont déjà sous libFuzzer) : pas de cible de fuzz ajoutée.

### État du service gnss-vrs

`vrs/src/gv_etat.c` porte le contrat 22 de `etat_service.rs` (JSON
`rtkc.reseau.etat/1`). Le programme `vrs/bin/gnss_vrs.c` raccorde le suivi des rovers
et l'écriture périodique aux options `--etat-service` et `--etat-cadence-s`.
Les essais de `vrs/tests/h_etat.c` couvrent le JSON, le maillage et les rovers.
La cible `vrs_requete` figure dans le Makefile.

Les [preuves des trois corpus](gel/LISEZ-MOI.md) se rejouent avec
`make preuves-moteur` après conservation des entrées.

## Station C, tranche 1 : station-core, modules de base sans réseau

Branche `travail/station` (partie de `travail/vrs`). Port C23 d'une partie de
`crates/station-core` dans `c_port/station/` (en-têtes `include/station/st_*.h`), prouvé contre
un oracle Rust séparé `c_port/oracle-station/` (espace de travail vide, dépend de `station-core`
par chemin, Cargo.lock tiré du Cargo.lock racine, construit hors ligne). Aucun fichier Rust du dépôt
n'est modifié. Dossier de compilation propre : `build-station/` (variable `STBUILD`) ; fichiers
temporaires des essais sous `/tmp/essai-0/station-*`.

```
c_port/station/station.mk    cibles (incluses par le Makefile)
c_port/station/src/          st_*.c (+ tables générées st_unicode_tables.h, st_pow10.h)
c_port/station/tests/        banc de parité (h_*.c, relu par tests/harness.c) et contrôles C
c_port/station/fuzz/         cibles libFuzzer
c_port/oracle-station/       oracle Rust (m_*.rs ; tok.rs partagé avec oracle-engine)
```

### Prouver

```sh
cd c_port
make test-station        # oracle -> build-station/corpus-station.txt -> build-station/test_station
make normes-station      # gcc-14 et clang 18, -std=c23 -Wall -Wextra -Wpedantic -Werror, puis le corpus
make asan-station        # ASan + UBSan, fuites comprises
make valgrind-station    # valgrind, 400 cas par fonction au plus, 4 flux simulés (sky, sigqual)
make fuzz-station        # libFuzzer (clang 18), FUZZ_SECONDS=30 par cible
```

Les cibles générales `normes`, `asan`, `valgrind`, `fuzz` et `test` les appellent aussi
(prérequis ajoutés par `station/station.mk`, recettes du Makefile inchangées). Les tables Unicode
(`st_unicode_tables.h` : `to_uppercase`, `to_lowercase`, `is_alphabetic`, `is_numeric`, caractères
échappés par `{:?}`) sont tirées de la bibliothèque standard de Rust par
`station-oracle --tables-unicode` et vérifiées par le corpus sur tous les points de code. Elles
suivent la version de Rust **fixée** pour la Station : `channel` du `rust-toolchain.toml` du dépôt
Station (`scripts/separation-station/depot/rust-toolchain.toml`), **Rust 1.100.1, Unicode 18.0.0**
(Rust 1.99 portait Unicode 17.0.0). `c_port/Makefile` lit cette version (`STATION_RUST`) et construit
avec elle tous les oracles et la Station Rust des bancs (`RUSTUP_TOOLCHAIN`), quel que soit le Rust
par défaut de la machine ; s'il manque : `rustup toolchain install 1.100.1 --profile minimal`. Avant
le 15/12/2026, les oracles prenaient le Rust par défaut : avec Rust 1.97, 115 faux écarts dans
`st_unicode` et `st_debug_str` et 1 009 dans `smj_mu_rte`. Pour changer de version : PR à part qui
change le `rust-toolchain.toml` et régénère les tables avec cette version
(`RUSTUP_TOOLCHAIN=<version> … station-oracle --tables-unicode > station/src/st_unicode_tables.h`). Les tables
IDNA et NFC (`st_idna_tables.h`) sont tirées d'idna_adapter et d'ICU4X par `station-oracle --tables-idna`
(l'oracle dépend pour cela de `url`, `idna`, `idna_adapter`, `icu_normalizer` et `icu_properties`, aux
versions du Cargo.lock racine).

### Modules portés et cas comparés

**746 437 cas, 0 écart** (gcc-14 et clang 18, ASan + UBSan), contrôles propres au C : 64 103 ; valgrind : 32 179 cas échantillonnés (400 par fonction), propre.

| Rust | C | Fonctions et cas |
|---|---|---|
| (serde_json 1.0.154) | `st_json.h` | `Value` : lecture `from_slice` (nombres au bit près sans `float_roundtrip`, profondeur 128, substituts, contrôles), écriture compacte et indentée, objets triés : `sj_parse` 80 050 |
| `backoff.rs` | `st_backoff.h` | `next`, `session_ended`, `classify` (règle) ; `Duration::from_secs_f64` exacte : `st_backoff` 6 000 suites |
| `capacity.rs` | `st_capacity.h` | `evaluate` 12 000, `current` (partie pure) 4 000, `meminfo` 4 000, `machine` |
| `diag/redact.rs` (+ `system::redact`) | `st_redact.h` | `text` 30 000, `secret_name` 6 000, `json` 6 000 |
| `reports.rs` (partie pure) | `st_reports.h` | `scrub` 30 000, `fingerprint` 6 000, `HourFilter` 3 000, `body` 2 000 |
| `position_report.rs` | `st_position_report.h`, `st_unicode.h` | `parse` (IGN, OPUS, RTKLIB, générique) 24 016 ; tables Unicode 4 352 (tous les points de code) |
| `state.rs`, `autonomous.rs`, `crosscheck.rs` | `st_state.h` | JSON de PipelineStatus, `unplugged`, `overall_health`, `check` : `st_state` 6 000 ; `note_switch` 2 000 ; fenêtre autonome 3 000 |
| `sky.rs` | `st_sky.h` | 48 flux RTCM simulés (éphémérides, MSM7, 1005, sources changées, trames tronquées), vue et contrôle autonome après chaque époque |
| `fluxhist.rs`, `agents::cn0_by_band` | `st_fluxhist.h` | `sample`, `columns`, `report_of` (calculs en f32) : 1 500 suites + 2 essais du crate |
| `sigqual.rs` | `st_sigqual.h` | boucle `run` en machine à états, `of`, `window_ms` : 16 flux de 300 s + 9 |
| `etats.rs` | `st_etats.h` | `read`, `record`, `record_event` sur un vrai dossier : 600 suites ; `hub_meaning` 3 000 |
| `lifecycle.rs` | `st_etats.h` | `Run` (serde), `classify` 6 000, `fmt_ms` 3 000, `machine_boot_ms` 1 000, `start`, `exit` (partie écriture) |
| (toml 1.2.1, toml_parser 1.1.5, toml_datetime 1.1.3) | `st_toml.h` | lecteur TOML écrit à la main : `toml::from_str::<Table>` 45 015 (14 321 acceptés) |
| `config.rs` (+ HubConfig, BackupConfig, NotifyConfig, SnmpConfig, Mode) | `st_config.h` | `Config::parse` + JSON serde + méthodes pures : 30 015 (8 098 acceptés) |
| `config.rs` `validate` (+ `backup::check_remote`, `update::public_key_valid`, `BackupConfig::validate` avec destinataires age en Bech32 sans bibliothèque, `NotifyConfig::validate` et `parse_smtp`, `SnmpConfig::validate` et `parse_oid`) | `st_valid.h` | `validate` Station et Master 34 682 configurations (dont 8 000 à sections [backup], [notify], [snmp] tirées) ; `SocketAddr::from_str` 6 034 ; `check_remote` 3 000 ; `public_key_valid` 3 000 ; `{:?}` d'une chaîne 4 000 |
| `config.rs` `Secret::load`, `tls_ca`, `Config::load` | `st_config.h` | vrai dossier (fichiers présents, absents, dossiers, CRLF, hors UTF-8, variables d'environnement) : `st_secret` 600 |
| `garde.rs` (partie pure) | `st_garde.h` | `host_name`, `declared_hosts`, `host_allowed`, `origin_allowed`, `is_write` 8 000 + 8 000 ; verrous par adresse (instants en ns) 3 000 suites ; jetons d'oubli (`issue_with`, `consume`, `cancel`) 3 000 ; `token_hash` (SHA-256 OpenSSL) 2 000 |
| `position.rs` | `st_position.h` | `view(cfg, status, precise)` 6 000 |
| `archive_dir.rs`, `config_file.rs` | `st_files.h` | suites d'opérations sur de vrais dossiers (liens symboliques et durs, FIFO, dossiers remplacés, droits, verrous, éditions extérieures), arborescence finale comparée : `st_files` 2 500 suites |
| `ubxcfg.rs` | `st_ubxcfg.h` | trames, `key_size`/`key_name` 4 000 ; `valset_items` 4 160 ; `valset_frames` 4 000 ; `find_valget_reply` 3 000 ; `diff` contre la doublure `Simulator` (vrai duplex tokio côté oracle) 1 500 ; sauvegarde `load` 2 000 |
| `mode.rs` | `st_mode.h` | `load`, `startup_mode`, `remember_edition`, `with_effective_mode` sur vrai dossier : 3 000 |
| `records.rs` | `st_records.h` | `check_text`, `read_check_text` (gzip multi-membres, en-têtes facultatifs, tronqués, corrompus ; CRINEX ; 500 000 lignes), `list_bounded`, `resolve`, `delete` sur vrais dossiers : `st_records` 3 000 suites |
| `correction.rs` | `st_correction.h` | `is_local_peer` 4 000 ; `parse_from_rfc3339` de chrono 20 000 ; `check_observation_age` 8 000 ; `check_against_hub` 12 000 ; `fmt_enu` 4 000 ; `check_declaration` 6 000 ; `shifted` 5 995 ; `journal`/`read_journal` 1 500 ; `rewrite_config`/`rewrite_snapshot` sur vrai dossier (fichier réécrit, copie gardée et son nom comparés) 4 000 (722 réécritures, toutes les erreurs du module) |
| (toml_edit 0.25.19, toml_writer 1.2.0) | `st_tedit.h` | `DocumentMut` sans perte : lu (lexèmes et événements de toml_parser, portée exacte des décors de chaque clé, valeur, en-tête, tableau et table en ligne, virgule finale, représentation d'origine), réécrit (`Display` : tables rangées par position, implicites cachées, pointées, clés partagées des tableaux de tables, `\r` des décors retirés), modifié (`insert` qui remet la clé à son format par défaut, `remove`, tableaux, tableaux de tables, décor recopié), valeurs neuves écrites comme toml_writer (choix de la forme des chaînes et des clés, flottants) : `st_te_rt` 20 029 (9 636 acceptés), `st_te_ops` 11 598 suites de 1 à 6 opérations |
| `advice.rs` | `st_advice.h` | `Patch` (serde : étiquette interne `op`, champs inconnus refusés, forme en séquence `[op, champ]` acceptée comme serde), `find_patch`, `check`, `describe` 6 000 ; `apply` et `rewrite_config` sur vrai dossier (relecture, `validate` de l'édition, réglage relu, copie gardée) 4 000 (sections [hub], [backup], [notify], [snmp] comprises) ; `journal`/`read_journal` 1 000 |
| `settings.rs`, `settings/apply.rs`, `settings/view.rs` | `st_settings.h` | `Change` lu du JSON comme serde (étiquette `op`, champs inconnus refusés, valeurs par défaut, forme en séquence, `hub_paired`/`hub_rotate` refusés car `#[serde(skip)]`) et `rewrite` sur vrai dossier (document toml_edit modifié, relu, validé, secrets 0600 dans `secrets/` 0700, copie gardée ; les 28 changements portés, dont `hub_set` (`check_url`, suffixe de renouvellement UUID v4 par `RAND_bytes`) et `notify_set` ; modèles `secours`, `complement`, `temps_reel`, `rinex`, `ssr` avec hôtes des liaisons hub) 12 000 ; `apply` en mémoire (sections [hub] et [notify] comprises, suffixes aléatoires remplacés par « -U ») 3 565 ; `ssr_hub_checks` 2 625 ; `copy_diff`, `copies` (dates de fichier fixées), `journal`/`read_journal` et `view` (parties système données en entrée) 2 000 |
| (url 2.5.8, idna 1.1.0, idna_adapter 1.2.2 / ICU4X 2.4) et `hub::check_url` | `st_url.h`, `st_idna_tables.h` | analyse d'URL WHATWG sans base (schémas spéciaux, `file:`, opaques, identifiants, IPv4 à la WHATWG, IPv6 et sa forme compressée, ports, chemins `.`/`..`, lettres de lecteur, requête, fragment, encodages) : `st_url` 40 000 ; IDNA UTS 46 non transitionnel (correspondance, NFC écrit à la main sur tables tirées d'ICU4X, Punycode, CheckBidi, CheckJoiners, marques, liste URL) : `st_idna` 30 000 (4 399 acceptés), correspondance et normalisation de chaînes tirées `st_idna_map` 20 000 ; `check_url` 48 000 (1 653 acceptées) |
| `correction_intent.rs` (sans `declare`, HTTP) | `st_intent.h` | `Journal` sur vrai dossier (dossier et fichiers privés, `flock`, enveloppe serde lue comme serde : champs inconnus ou en double refusés, forme en séquence, phase en objet ; empreinte SHA-256 OpenSSL, écriture atomique, marqueur du verrou), `begin`, `acknowledge`, `applied`, réouverture et seconde ouverture : `st_intent_journal` 3 000 suites ; `check_resume`, `lookup_path`, `check_lookup` 6 000 ; `digest` 500 |
| `key_rotation.rs`, `key_rotation_state.rs`, `key_rotation_journal.rs`, `update::canonical`/`verify`, `DateTime<Utc>::from_str` de chrono 0.4.45 | `st_keyrot.h` | analyse « relâchée » de chrono (signe, années étendues, séparateurs `T`/`t`/espace, fractions, seconde intercalaire, décalages et `UTC`, textes d'erreur exacts) : `st_chrono_utc` 20 000 (4 083 acceptées) ; `audit` sur chaînes signées Ed25519 (clés tirées par ring côté oracle, vérifiées par OpenSSL côté C ; signatures, séquences, dates, champs et enveloppes altérés) : `st_key_audit` 3 000 (1 300 chaînes admises) ; `validate` et `advance` de l'historique [hub] (enregistrement serde : champs inconnus ou en double, forme en séquence) : `st_keyrot_state` 3 000 ; journal de confiance sur vrai dossier (`Binding::new`, `initialize`, fichier altéré ou rendu public, `open`, `prepare`, `commit` deux fois) : `st_kjournal` 1 500 (346 validations) |
| `config.rs` : `validate` de la section [hub] | `st_valid.h` | historique de clés à l'heure du système (`Utc::now()`), clé de signature, adresse, AC en HTTPS, chaîne nommée et connue, liaisons et jetons distincts : 8 000 tirages, 40 148 configurations au total (`st_config_validate`) |
| `rinex.rs` (parties synchrones) | `st_rinex.h` | `marker_from`, `file_names`, `obs_file_name`, `day_of` (format chrono, années signées, bornes de chrono 0.4.45), `spool_path`, `published_period_files`, `recovery_start`, `period_start` : `st_rinex_names` 6 000 ; `EpochFrames` : `st_rinex_frames` 3 000 suites ; tampons RTCM simulés (SimWorld : MSM7 et éphémérides, trames tronquées, octets parasites, identifiants MSM mêlés) écrits par `open_spool`/`finish_spool`, publiés par `write_period_spool` (deux passes, SHA-256 OpenSSL, RINEX 3.04/3.05/4.02 par les écrivains `ge_*`, Hatanaka par `ge_crx_writer`, gzip par zlib au fil de l'eau) ou repris (`recovery_inventory_after`, `publish_closed`, `recover_one`, tampon gardé pour un envoi) ; arborescence finale comparée : `st_rinex_spool` 360 ; `write_period` en mémoire : `st_rinex_period` 200 ; inventaire de reprise sur noms tirés et budgets : `st_rinex_inventory` 600 ; journal des envois (`append_push_journal`, plafonds 16 Kio et 8 Mio, lien refusé) : `st_rinex_journal` 400 ; propre au C : `st_rinex_write_closed_timed`, `st_rinex_recover_one_held_timed` (mêmes effets, étapes de la clôture chronométrées ; écart voulu 8 de la tranche 2, rinex en réseau) |

Essais Rust du crate repris : leurs entrées sont dans le corpus (backoff, capacity, redact,
reports, position_report et ses fixtures, autonomous, crosscheck par tirage, fluxhist, etats,
lifecycle, chaînes `r#"…"#` de config.rs, settings/tests.rs, advice.rs, mode.rs, correction.rs,
key_rotation_state.rs et settings.rs, `station.example.toml`, `station-master-quatre.toml`).

Fonctions privées recopiées à l'identique dans l'oracle (et dites ici) : `capacity::meminfo` et la
partie pure de `capacity::current` (sans `machine()`), `diag::redact::secret_name`,
`fluxhist::Chain`/`sample`, le corps de `sigqual::run` et `sigqual::of`/`window_ms`,
`lifecycle::Run`/`classify`/`machine_boot_ms`, `archive_dir.rs` et `config_file.rs` entiers
(`copie_archive_dir.rs`, `copie_config_file.rs`), `records.rs` entier (`copie_records.rs`, pour
`read_check_text` et `list_bounded`), `mode::load`/`startup_mode`/`remember_edition`/
`with_effective_mode` (`m_mode.rs`), parties synchrones de `rinex.rs` (`copie_rinex.rs`). Essais retirés, chemins `crate::` adaptés, visibilité seule
changée.

libFuzzer (`make fuzz-station`) : `st_json` (JSON, Run, réglages `Patch` du hub, changements `Change` appliqués à une petite configuration ; graines dans `station/fuzz/graines/st_json/`), `st_texte` (redact, scrub, fingerprint,
btime, hôtes et origines de garde, `parse_from_rfc3339`), `st_rapport` (rapports collés), `st_sky`
(trames RTCM), `st_toml` (TOML et Config), `st_ubx` (VALSET, VALGET, sauvegarde, doublure),
`st_records` (gzip et CRINEX lus d'un vrai fichier), `st_tedit` (document TOML lu, réécrit, modifié puis réécrit ; graines versionnées dans `station/fuzz/graines/st_tedit/`), `st_url` (IDNA sur octets quelconques, `Url::parse`, `check_url` ; graines dans `station/fuzz/graines/st_url/`), `st_intent` (journal d'intention relu d'un vrai fichier ; graines dans `station/fuzz/graines/st_intent/`), `st_keyrot` (date chrono, `audit` d'une chaîne JSON, historique [hub], journal de confiance relu d'un vrai fichier ; graines dans `station/fuzz/graines/st_keyrot/`), `st_rinex` (tampon RTCM quelconque relu en deux passes, publié puis repris ; graines dans `station/fuzz/graines/st_rinex/`) ; aucun plantage (st_ubx : 1,4 million
d'exécutions, st_records : 538 952 en 120 s, st_texte : 384 698 en 60 s). Dernière passe (30 s par cible) : st_json 391 330, st_texte 620 901, st_rapport 443 950, st_sky 680 198, st_toml 931 828, st_ubx 1 338 582, st_records 137 784, st_tedit 627 286, st_url 284 839, st_intent 197 452, st_keyrot 246 799, st_rinex 2 328 (publication avec fsync : lente)
exécutions ; st_url y a trouvé une arithmétique sur pointeur nul (UBSan, « U+034F » seul : étiquette vide), corrigée, l'entrée gardée comme graine `u034f.bin` ; passes plus longues pendant le lot (`st_toml` : 1,65 million en 60 s). Aucun corpus
ni `crash-*` versionné (`build-*/` ignoré).

### Écarts C voulus

1. **API** : structures d'état (`st_pipeline_status`, `st_sat_view`) à chaînes et tableaux
   empruntés ; `Option` → `has_*`/pointeur nul ; JSON produit directement (même texte que serde).
2. **Horloge et hasard injectés** : `*_at` (etats), `st_reports_body` (identifiant, instant) ;
   `st_reports_body_now` tire l'UUID v4 par `RAND_bytes` d'OpenSSL.
3. **Boucles tokio** (`sigqual::run`, `fluxhist::run`, `etats::run`) : écrites en machines à
   états ou laissées à la tranche 2 (elles n'appellent que les fonctions portées).
4. **Panique du Rust** : `position_report::parse` rend `ST_PR_PANIC` là où le Rust panique (voir
   « Défauts »). Débordements entiers qui paniquent en mode débogage : le C suit la version
   optimisée (repli), comme la station livrée.
5. **Validation** : toutes les sections sont vérifiées (`[hub]` compris, à l'heure du système
   comme `Utc::now()`). Une erreur de serde_json dans l'historique de clés ou le journal de
   confiance (texte de serde : ligne, colonne) est rendue par le C sous un texte fixe
   (« historique de clés : JSON refusé », « journal : JSON refusé ») et comparée par classe
   (« E-json ») ; de même les erreurs système du journal de confiance (« E-io »).
   `settings::view` : la liste des ports série (`setup::serial_candidates`), les récepteurs détectés
   (`hotplug::detected`), les appareils (`devices::list`) et l'état des alertes (`notify::status`)
   lisent le système ou l'état partagé : le C les reçoit en paramètres (tranche 2) ; le reste de la
   vue est calculé et comparé. Les erreurs `std::io::Error` de `copy_diff` sont comparées par classe.
6. **Tolérance** : NaN calculés (`fc`) seulement, comme aux lots précédents.
7. **Fichiers** : là où le Rust passe par `/proc/self/fd/N/nom`, le C garde le dossier ouvert
   et utilise `openat`, `fstatat`, `unlinkat` (POSIX.1-2008) ; `File::try_lock` → `flock`. Un
   enregistrement résolu (`st_record`) est un dossier ouvert et un nom.
8. **Erreurs système** : les erreurs `std::io::Error` (système, gzip, UTF-8 de `read_to_string`)
   sont comparées par leur classe seulement (texte strerror ou zlib côté C) ; tous les messages
   propres aux modules sont comparés à l'octet.
9. **gzip** : en-tête lu comme `GzHeaderParser` de flate2 1.1.11 (drapeaux réservés refusés,
   champs bornés à 65 535 octets, CRC d'en-tête), corps en deflate brut par zlib, CRC-32 et taille
   de chaque membre contrôlés ; rien n'est lu au-delà de la limite de sortie, comme `Take`.
10. **Horloges** : `garde` prend des instants u64 en ns ; `correction::journal` a une variante
   `_at` à date injectée. RINEX : les lignes `PGM / RUN BY / DATE` et `CRINEX PROG / DATE`
   portent l'heure du système des deux côtés ; leur date (colonnes 41 à 60) est masquée à la
   comparaison.
11. **gzip écrit (RINEX)** : flate2 compresse par son moteur Rust, le C par zlib (niveau 6,
   en-tête au système « inconnu » comme flate2) : les flux deflate diffèrent, les fichiers sont
   comparés décompressés et la taille publiée d'un fichier gzip seulement non nulle.

### Défauts trouvés dans le Rust (décrits, non corrigés)

1. `position_report::xyz` tranche la ligne d'origine (`&t[at + 1..]`) à une position trouvée
   dans sa **majuscule** (`to_uppercase`) ; quand la majuscule change de longueur (ı → I, ŉ → ʼN),
   la position tombe au milieu d'un caractère et `parse` **panique** (ex. « ııéX: 4100000 »). La
   tâche de l'API qui lit le rapport collé s'arrête.
2. `etats::record` : un `journal-etats.jsonl` qui contient un octet hors UTF-8 est lu vide
   (`read_to_string(...).unwrap_or_default()`) puis **réécrit avec la seule nouvelle ligne** :
   tout l'historique est perdu.
3. Débordements non gardés (panique en débogage, repli en version optimisée) :
   `capacity::current` (somme des `lagged_frames`), `fluxhist::sample` (`t - prev_t`),
   `sigqual::window_ms` (`s.max(10) * 1000` avec STATION_SIGQC_WINDOW_S énorme),
   `lifecycle::machine_boot_ms` (`btime * 1000`).
4. `Config::parse` accepte les formes positionnelles de serde : `station = ["nom", "sous-titre"]`,
   `hub = ["https://…", "ca.pem", "jeton"]` (une liaison !), entrées `["serial", "/dev/tty…"]` ;
   et refuse un entier au-delà de u64 dans un champ f64 alors qu'il accepte i64::MIN.
5. `etats::record` lit l'horloge deux fois (identifiant et `at_utc`) : les deux peuvent différer
   d'une milliseconde.
6. `ubxcfg::Simulator` (doublure d'essai) **panique** sur une trame VALGET ou VALSET de moins de
   4 octets utiles (`p[4..]`) ; le port C ignore cette trame (aucune réponse ; cas exclus du corpus).
7. `correction::rewrite_snapshot` (comme `advice::apply` et `settings::apply`) dit garder les
   commentaires, mais `insert` sur une clé déjà présente passe par `Key::fmt` de toml_edit : le
   décor de la clé est remis à zéro, donc les lignes de commentaire placées juste au-dessus
   (`# position déclarée` avant `ecef = …`) et l'alignement de la clé disparaissent à la
   réécriture (seul le commentaire de fin de ligne, porté par la valeur, est recopié).

### Reste de la tranche 1 (non porté), exactement

| Module | Lignes | État |
|---|---:|---|
| `correction_intent.rs` : `Journal::declare` | — | tranche 2 (requêtes HTTP au hub) ; le reste du module est porté |
| `rinex.rs` : `push_files` (rclone), `apply_report`/`report`/`report_background` (état partagé), `write_bg`, `write_closed_bg`, `deliver_closed(_with)`, `recover` (boucle async), `start_writer`, `run` (tâche tokio) | — | tranche 2 (processus fils, état partagé, tokio) ; le reste du module est porté |
| `sky.rs` : rien ; `sigqual.rs`, `fluxhist.rs`, `etats.rs` : boucles tokio ; sémaphores et téléchargement de `records.rs` | — | tranche 2 (réseau, état partagé) |

## Ce qui reste du dépôt, et pourquoi

Le dépôt compte ≈ 185 000 lignes de Rust ; ce lot en porte 5 439 (`gnss-codec`, essais compris).
Taille (lignes `.rs`) et dépendances qui empêchent un port « bibliothèque standard seulement » :

| Paquet | Lignes | Dépendances bloquantes | Port sans dépendance externe |
|---|---:|---|---|
| `crates/gnss-engine` | 36 410 | `nalgebra` (algèbre linéaire), `rand`/`rand_distr`, `rtcm-rs`, serde | **fait** (lots 2a à 2d : algèbre linéaire et générateur reproduits au bit près, puis tous les modules ; voir « Lot 2d ») |
| `crates/gnss-vrs` | 20 311 | `gnss-codec`, `gnss-engine` ; `serde_json` et le réseau pour le service | **en partie** (lot 3 : géométrie, champ, synthèse RTCM, pavage, biais du site, témoin ; voir « Lot 3 ») |
| `crates/ntrip` | 1 209 | `tokio` (asynchrone), **TLS** (`rustls`, `tokio-rustls`, `webpki-roots`, `rustls-pemfile`) | partiel : le protocole NTRIP en clair se fait en C POSIX, mais le NTRIP chiffré (IGS RTS, BKG en 443) exige une pile TLS complète (X.509, AEAD, ECDHE), irréaliste à réécrire de façon sûre |
| `crates/pairing-protocol` | 251 | **cryptographie** (`ring`), `axum` (HTTP) | non : primitives cryptographiques à ne pas réécrire à la main |
| `crates/hub` | 63 678 | **PostgreSQL** (`sqlx`), **HTTP** (`axum`, `tower-http`, `axum-server`, `reqwest`), **TLS** (`rustls`, `rcgen`, `x509-parser`, `pem`), **cryptographie** (`ring`, `argon2`, `jsonwebtoken`, `x25519-dalek`, `sha-crypt`), courriel SMTP (`lettre`), `tokio`, `flate2`, `qrcode`, `pulldown-cmark`, `chrono`, `toml` | non : client PostgreSQL (protocole + SCRAM), serveur HTTP/TLS et cryptographie seraient à réimplémenter |
| `crates/station-core` | 55 531 | **HTTP** (`axum`, `reqwest`), **TLS** (`rustls`), **cryptographie** (`ring`, `age`), courriel (`lettre`), `tokio`, `tokio-serial`, `tar`, `flate2`, `toml_edit`, `semver`, `qrcode` | **en partie** (Station C, tranche 1 : JSON, TOML, configuration et validation, état, ciel, rapports… ; voir « Station C, tranche 1 ») ; réseau, HTTP/TLS, mise à jour signée et `age` : tranche 2 (OpenSSL, libevent) |
| `crates/station` | 1 723 | `station-core`, `tokio`, `tokio-serial` | suit `station-core` |
| `espace-rover/releve` | 3 922 | **SQLite** (`rusqlite`, optionnel), serde | partiel (SQLite est en C, mais c'est une dépendance externe) |
| `espace-rover/rover-core` | 7 576 | **HTTP** (`axum`, `reqwest` + TLS), `tokio`, `tokio-serial`, `ntrip` | non (HTTP/TLS) |
| `espace-rover/rover`, `rover-android` | 111 + 516 | `rover-core` ; **JNI** (`jni`) pour Android | **fait** (rover C, puis « Pont Android du rover ») |

En résumé : `gnss-engine` puis `gnss-vrs` sont portables avec la même méthode (oracle + corpus) ;
tout ce qui touche au réseau chiffré, à la cryptographie, à HTTP ou à PostgreSQL exige des
bibliothèques externes (OpenSSL/mbedTLS, libpq, un serveur HTTP) ou une réimplémentation de
primitives de sécurité, qu'il ne serait pas raisonnable d'écrire à la main.

## Rover C : espace-rover (rover-core, releve, exécutable rover)

Branche `travail/rover` (partie de `travail/vrs`), entrée dans main par la branche
`travail/c23-lot5-rover`. Porté en C23 dans `rover/` (sources `rover/src`, en-têtes
`include/rover`, exécutable `rover/bin`, règles `rover/rover.mk`, inclus par le `Makefile`) : la
bibliothèque `librover.a`, l'exécutable `rtkc-rover` (même ligne de commande que
`espace-rover/rover` : `-c/--config`, `--check`, `-V/--version`, `ROVER_CONFIG`) et la suite
`test_rover`, dans `build/` pour `make rover`, dans `build-rover/` (`RVBUILD`) pour les cibles
de preuve. Comme la Station, le rover n'est pas dans `make all` : `make rover`. `rover-android` est porté à part (voir « Pont Android du rover »). Calcul GNSS : libc et libm
seulement ; réseau : libevent 2.1 (une boucle, un fil) ; TLS, SHA-1, base64 et effacement des
secrets (`OPENSSL_cleanse`) : OpenSSL. Port série : termios POSIX. Couches de releve
(GeoPackage) : SQLite 3.54.1, l'amalgamation même que compile rusqlite 0.41 « bundled »
(`rover/tiers/sqlite`, exception du `REGLES.md` § 2 bis, limitée à releve).

### Modules portés et prouvés (rover C)

| Rust | C | Preuve |
|---|---|---|
| `serde_json::Value` (lecture, écriture, `{:?}`, erreurs « at line L column C ») | `rv_json.c` | par les familles qui l'utilisent ; libFuzzer `rv_json` |
| `releve/geodesie.rs`, `geoide.rs` (grilles RAF20/RAC23 embarquées par `rover/outils/bin2c.c`), `repere.rs` | `rl_geo.c` | oracle : `rl_proj_parse` 3 000, `rl_cc_for` 4 000, `rl_proj_forward` 30 000, `rl_proj_inverse` 30 000, `rl_grid` 1 500, `rl_altitude` 20 000, `rl_position_fr` 20 000, `rl_repere_parse` 1 500, `rl_xyz` 15 000, `rl_geod` 15 000, `rl_helmert` 15 000, `rl_deplacer` 15 000, `rl_au_sol` 15 000, `rl_pco_antex` 4 000 |
| `releve/implantation.rs`, `moyenne.rs` | `rl_moyenne.c` | oracle : `rl_vers_point` 8 000, `rl_vers_ligne` 8 000, `rl_intersection` 8 000, `rl_moyenne` 6 000 |
| `releve/api.rs` (avec la fonction `couches` : session, projet ouvert) | `rl_api.c` (`rl_session_call`, `rl_call`) | oracle : `rl_call` 60 065 requêtes (11 004 réussies, les autres erreurs comparées au texte près), `rl_couches` ci-dessous ; libFuzzer `rl_call`, `rl_antex` |
| `releve/couches.rs` (GeoPackage OGC 1.4 : projet, couches et champs, objets, sommets, photos, exports GeoJSON, CSV, KML, DXF, import CSV) | `rl_couches.c` (+ SQLite 3.54.1, `rover/tiers/sqlite`) | oracle : `rl_couches` 2 300 suites d'opérations (création, ajout, liste, lecture, suppression, exports, import, erreurs, fichiers étrangers, altérés ou piégés, dont 300 de géométries piégées) et le contenu complet des fichiers produits ; `rl_date` 20 288 textes du champ « date »
(`horodate::parse_date(s, "%Y-%m-%d")`, qui remplace chrono dans main) ; refus de sécurité (« S ») : 496 géométries, 171 ouvertures (écart voulu, voir plus bas) ; libFuzzer `rl_couches`, `rl_gpkg` |
| `rover-core/nmea.rs` | `rv_nmea.c` | oracle : `rv_nmea_parse` 40 000, `rv_nmea_champs` 6 000, `rv_const` 2 000 ; libFuzzer `rv_nmea` |
| `rover-core/demux.rs` | `rv_demux.c` | oracle : `rv_demux` 6 000, `rv_ubx` 1 000 ; libFuzzer `rv_demux` |
| `rover-core/fix.rs` | `rv_fix.c` | oracle : `rv_fix` 3 000 |
| `rover-core/mavlink.rs` | `rv_mavlink.c` | oracle : `rv_x25` 1 000, `rv_mav_parser` 4 000, `rv_mav_sender` 2 000, `rv_mav_gps` 8 000 ; libFuzzer `rv_mavlink` ; banc « mavlink » |
| `rover-core/config.rs` (+ `toml` 0.8 / `toml_edit` 0.22 et la désérialisation serde, portées) | `rv_toml.c`, `rv_config.c` | oracle : `rv_config` 30 003 textes (6 096 acceptés, 20 329 erreurs serde au texte et à la position près, 3 578 erreurs de syntaxe : présence seule, voir écarts), `rv_addr` 6 034 adresses (`SocketAddr`/`IpAddr` de Rust) ; banc `--check` 78 exécutions ; libFuzzer `rv_config`, `rv_addr` |
| `rover-core/gpsd.rs`, `hub.rs`, `api.rs` (parties pures), délais (`state.rs`, `link.rs`) | `rv_services.c` | oracle : `rv_gpsd_fixe` 1, `rv_iso` 4 000, `rv_gpsd_tpv` 3 000, `rv_watch` 4 000, `rv_gpsd_cmd` 4 000, `rv_hub_status` 3 000, `rv_api_guard` 6 000, `rv_backoff` 4 000, `rv_duration` 3 000 ; libFuzzer `rv_gpsd` |
| `rover-core/state.rs`, `transport.rs` | `rv_rt.c`, `rv_net.c` | banc |
| `rover-core/link.rs` (TCP, série termios, MAVLink) | `rv_link.c` | banc : « principal », « mavlink », « série » (paire pseudo-terminal `os.openpty`) |
| `rover-core/corrections.rs`, `source.rs`, client et source `ntrip` | `rv_ntrip.c` | banc : « principal », « série », 8 variantes de caster (401, sourcetable, 409, mauvais mot de passe, réponse inattendue, 500, bloc invalide, fin de flux) |
| `rover-core/outputs.rs`, `gpsd.rs` (serveur), `local_ntrip.rs` | `rv_outputs.c` | banc : clients NMEA TCP (dont un refusé au-delà de `max_clients`), client TCP, UDP, gpsd JSON et NMEA, NTRIP local (flux, sourcetable, 401) |
| `rover-core/api.rs` (axum : routes, gardes Host/Origin, WebSocket) | `rv_http.c` | banc : 21 requêtes (503, position, HEAD, hôte et origine refusés ou admis, 404, 405, WebSocket, deux requêtes, octet nul, 100 et 101 en-têtes, têtes de 70 et 500 ko, HTTP/2.0) |
| `rover-core/hub.rs` (client reqwest, lecture longue) | `rv_hubc.c` | banc : requêtes reçues par le faux hub |
| `rover-core/lib.rs` (`start`, `run`), `rover/src/main.rs` | `rv_start.c`, `rover/bin/rtkc_rover.c` | banc entier ; arrêt propre (SIGINT) |

Oracle : `oracle-rover/` (espace de travail cargo vide, dépendances par chemin,
`cargo build --offline --locked` ; releve avec la fonction `couches`, rusqlite 0.41 « bundled »)
écrit `build-rover/corpus-rover.txt` (441 691 cas, format `nom<TAB>entrée<TAB>sortie` du lot 2)
et
construit aussi `rtkc-rover-ref`, l'exécutable Rust tiré de la même source
qu'`espace-rover/rover/src/main.rs`, pour le banc. Seule tolérance : un NaN calculé vaut un NaN.
Son `Cargo.lock` est celui d'`espace-rover` (l'espace où se construit le rover en production),
copié tel quel puis réduit par Cargo aux paquets utilisés : aucune version ne change (vérifié
paquet par paquet). Le `Cargo.lock` racine ne peut pas servir : l'espace du hub n'a ni rusqlite
ni releve (rusqlite et sqlx-sqlite ne peuvent pas partager le lien sqlite3), et ses versions
de `toml` (0.5, 1.x) ne sont pas la 0.8 du rover.

Couches (`rl_couches`, `oracle-rover/src/couches.rs` et `rover/tests/h_couches.c`) : chaque cas
est une suite d'étapes (requêtes `Session::call`, fichiers écrits tels quels dans le dossier :
GeoPackage étrangers, en-têtes tronqués, fichiers `-wal`, projets écrits par releve puis altérés
par SQL), jouée dans un dossier neuf par le Rust puis par le C. Sont comparés : chaque réponse,
puis le contenu complet du dossier : chaque GeoPackage relu par SQLite (`application_id`,
`user_version`, `sqlite_master` ligne à ligne, puis chaque table ligne à ligne dans l'ordre des
rowid : entiers, flottants au bit près, textes, blobs de géométrie GPKG octet pour octet), les
photos et autres fichiers octet pour octet. **Seuls les horodatages réels sont masqués** (motif
`AAAA-MM-JJThh:mm:ss.mmmZ` : colonne `horodatage` des couches, `gpkg_contents.last_change`,
`releve_couches.cree`, et leurs copies dans les réponses et les exports) ; le dossier réel est
écrit « @D » (même longueur des deux côtés, la position d'un octet nul dans un chemin en
dépend).

### Prouver (rover C)

```
make rover                 # bibliothèque, essais, exécutable (sans cargo)
make test-rover            # oracle-rover, corpus (441 691 cas, 0 écart), puis le banc
make banc-rover            # banc Rust/C sur 127.0.0.1 : 163 comparaisons, 0 écart
make normes-rover          # gcc-14 et clang-18, -std=c23 -Wall -Wextra -Wpedantic -Werror, corpus + banc
make asan-rover            # ASan+UBSan, fuites comprises : corpus et banc
make valgrind-rover        # 400 premiers cas de chaque fonction, puis le banc sous valgrind
make fuzz-rover            # 12 cibles libFuzzer (clang-18), FUZZ_SECONDS chacune
```

`make test`, `normes`, `asan`, `valgrind` et `fuzz` appellent aussi ces cibles.

Banc (`rover/banc/banc.py`, `make banc-rover`) : le banc joue lui-même les faux serveurs sur
127.0.0.1 (récepteur TCP et pseudo-terminal, casters, hub, clients NMEA, gpsd, UDP, NTRIP local,
API et WebSocket, pilote MAVLink) et compare, entre l'exécutable Rust et l'exécutable C : octets
reçus par chaque faux serveur et chaque client, réponses de l'API, état final
(`/api/v1/status`), journal (ensemble des lignes) et code de sortie. Seuls sont normalisés :
horodatages, ports, identifiants de requête, en-tête `date`, numéro du pseudo-terminal.
`BANC_SEULS=check,principal,…` restreint les parties.

Fuzz : `rv_json`, `rl_call`, `rl_antex`, `rv_nmea`, `rv_demux`, `rv_mavlink`, `rv_config`,
`rv_addr`, `rv_gpsd` sur les lecteurs, et `rv_reseau` (`rover/fuzz/fz_rover_reseau.c`) : le rover
entier démarré sur 127.0.0.1, l'entrée envoyée par TCP à l'une de sept portes (requêtes de l'API
et WebSocket, réponse du caster aux corrections, NTRIP local, gpsd, flux du récepteur, réponse du
caster à la source, réponse du hub), après trois démarrages refusés (port déjà pris) où tout doit
être rendu. Dictionnaire `rover/fuzz/reseau.dict` ; graines engendrées
dans `build-rover/fuzz` par `rover/fuzz/graines_reseau.py` ; aucun corpus ni `crash-*` dans Git.
Couches (`rover/fuzz/fz_rover_couches.c`) : `rl_couches` joue une requête JSON par ligne sur un
projet neuf (`projet_ouvrir` écarté : rien ne s'écrit hors du dossier du harnais ; graines
`graines_couches.py`, dictionnaire `couches.dict`) ; `rl_gpkg` prend l'entrée pour le fichier
`p.gpkg` (et son `-wal`), l'ouvre, puis lit, liste et exporte chaque couche (graines : les
projets que `rl_couches` écrit sur ses graines).

### Écarts voulus (rover C)

- **Couches** : les horodatages réels (`maintenant()`, `strftime`) ne sont pas comparés (masqués,
  voir plus haut) ; l'heure vient de `clock_gettime` au lieu de `horodate::Horodate::now`.
- **Erreurs de syntaxe TOML** : le texte de `toml_edit` (analyseur winnow, contexte attendu)
  n'est pas reproduit ; le C écrit « TOML : erreur de syntaxe ligne L, colonne C : cause ». Oracle et
  banc ne comparent que leur présence. Les erreurs de désérialisation (type, champ manquant ou
  inconnu, variante, longueur) et leur extrait souligné sont, eux, comparés au texte près.
- **Aléa** : gigue des reprises (`rand::thread_rng`) et identifiant de requête de l'API
  (`RAND_bytes`) ont la même loi, pas la même suite ; le banc normalise l'identifiant.
- **TLS** : OpenSSL (autorités du système) au lieu de rustls/webpki-roots ; les textes d'erreur
  TLS diffèrent. Le banc n'a pas de TLS (127.0.0.1 en clair).
- **Client du hub** : une erreur de connexion ou de lecture donne le texte générique de reqwest
  « error sending request » sans sa cause détaillée.
- **Port série** : les textes d'erreur d'ouverture viennent de `strerror` et non de
  `tokio-serial`.
- **`{:?}` d'une chaîne** : les caractères Unicode non imprimables hors contrôles (tables
  `grapheme_extend`/`printable` de Rust) sont écrits tels quels, pas en `\u{…}`.
- **Clients lents** : la pression arrière suit les seuils de tampon de libevent, pas la capacité
  des canaux tokio ; le moment exact où un client trop lent est coupé peut différer.
- **Têtes HTTP de l'API** : limites de hyper reproduites (100 en-têtes, tampon de 417 792
  octets, 431 au-delà, 400 sinon), au découpage des lectures près. hyper ne contrôle la taille
  qu'après un essai de lecture de la tête : si une même lecture du réseau fait passer le tampon
  au-delà de 417 792 octets **et** apporte la fin de la tête, il l'accepte (200). Le C répond
  toujours 431 au-delà. Mesuré sur 127.0.0.1, une tête de 500 ko envoyée d'un coup : Rust 22 fois
  200 et 8 fois 431 sur 30, C 30 fois 431. Le banc envoie donc cette tête en deux temps (les
  500 ko, puis la fin seulement après la réponse) : le serveur dépasse forcément son tampon sans
  avoir la fin, Rust et C répondent 431 (30 sur 30 chacun), et la réponse est comparée entière.
- **Mémoire épuisée** : arrêt (`abort`) comme l'allocateur de Rust, sans message identique.
- **Un seul fil** : l'ordre des lignes du journal entre tâches peut différer (le banc compare
  l'ensemble des lignes) ; `RUST_LOG` ne connaît que les niveaux (`off`, `error` … `trace`), pas
  les directives par cible.

### Défauts du Rust trouvés (décrits, non corrigés)

1. **`releve::implantation::vers_ligne` panique** quand la longueur du segment est NaN (une
   coordonnée NaN) : `s.clamp(0.0, l)` exige `min <= max`. Le C rend le même résultat que
   l'oracle, qui rattrape la panique (`catch_unwind`, jeton « P »).
2. **Chemin du jeton du hub joint deux fois** (`hub.rs`, `Client::new`) : le chemin est résolu
   contre le dossier de la configuration, puis `Secret::load(base_dir)` le joint une seconde
   fois. Avec `-c conf/rover.toml` et `token_file = "secrets/jeton"`, le fichier cherché est
   `conf/conf/secrets/jeton` ; sans effet si le dossier est absolu. Le C fait de même.
3. **`releve::geodesie::cc_for(NaN)` rend `Cc(0)`** (`NaN.clamp(42, 50) as u8`), une zone conique inexistante (42 à 50) ;
   le C la reproduit (zone notée à part de Lambert-93 dans `rl_projection`).
4. Lecture des flottants de `serde_json` sans `float_roundtrip` : non correctement arrondie
   (comportement d'amont voulu) ; le C la reproduit au bit près, et la relecture d'un nombre
   écrit peut donc changer d'un ulp.

5. **`couches::lire_geom` panique** sur une géométrie plus courte que son enveloppe
   (`&b[8 + env..]` hors bornes), et **`Projet::geojson` panique** sur une géométrie sans point
   d'une couche de points ou de surfaces (`pts[0]`) : un GeoPackage altéré fait donc tomber
   l'application. **Non reproduit en C** (écart voulu : sécurité, voir ci-dessous).
6. **Nom de couche non vérifié à la lecture** (`couches.rs`) : `valider()` ne s'applique qu'à la
   création ; un nom lu dans `releve_couches` d'un fichier reçu est mis tel quel entre guillemets
   dans le SQL (`SELECT count(*) FROM "{nom}"`, `INSERT INTO "{couche}"`, `DELETE FROM …`) et
   dans le chemin des photos (`photos/{couche}-{fid}-…`, joint au dossier du projet).
   **Faille confirmée** : `rover-oracle faille-photos` crée un projet dans un dossier temporaire
   `…/a/b/projet/`, renomme par SQL sa couche à photo en `../../evade`, rouvre le projet (le Rust
   l'accepte) et ajoute un objet avec photo : le Rust écrit `…/a/b/evade-1-vue-preuve.txt`, hors
   du dossier du projet. **Non reproduit en C** (écart voulu : sécurité). Correction du Rust :
   PR à part, pas dans ce lot.

### Écart voulu : sécurité (défauts 5 et 6)

Pas de parité sur une faille. Le C :
- refuse proprement une géométrie plus courte que son enveloppe ou sans point (erreur
  « géométrie GeoPackage refusée : … ») ;
- n'accepte un nom de couche lu dans le fichier (colonne `nom` de `releve_couches`, nom de la
  définition, nom demandé) que s'il suit la règle de création, celle que recommande GeoPackage
  pour les noms de tables (minuscules, chiffres, `_`, une lettre en tête, 40 au plus, hors
  préfixes `gpkg_`, `rtree_`, `releve_`, `sqlite_`) : donc ni `/`, ni `\`, ni `..`, ni
  guillemet, ni point-virgule, ni caractère de contrôle. Le nom doit aussi être inscrit comme
  table d'objets dans `gpkg_contents` (requête préparée) ;
- refuse d'ouvrir un projet existant dont une couche inscrite échoue à ce contrôle ; le contrôle
  est refait à chaque accès à une couche et dans la liste ;
- écrit les identifiants SQL avec les guillemets internes doublés (seconde barrière) ; toutes
  les valeurs passent par des requêtes préparées.

Preuve. L'oracle note « S » là où le Rust panique et là où il ouvrirait un projet piégé (il
évalue alors la règle sur une copie du fichier et n'appelle pas le Rust) ; le C note « S » quand
il refuse (`rl_couches_securite`). Le reste de la suite et le contenu des fichiers sont comparés
comme avant. Le corpus compte 2 300 suites `rl_couches`, dont 300 de géométries piégées et des
projets piégés (couche renommée partout en `../n`, `../../n`, `a"b`, `n;x`,
`n";DROP TABLE releve_couches;--`, `..\n`, `n` suivi d'un caractère de contrôle, ou couche
absente de `gpkg_contents`) : 496 refus de géométrie et 171 ouvertures refusées, 0 écart.
La cible de fuzz `rl_gpkg` part en plus de 78 fichiers piégés (`graines_gpkg_piegees.py`) ;
après chaque entrée, elle ajoute un objet avec photo sur chaque couche listée et sur des noms
piégés, puis vérifie que rien n'est apparu hors du dossier du projet.

Défauts du port C trouvés par le fuzz et le banc, corrigés avant commit : octet nul dans la
tête d'une requête de l'API ou d'une réponse du hub (lecture d'un pointeur nul), taille de bloc
du hub non bornée (débordement), destructeurs appelés par un pointeur de fonction de type
différent (UBSan), en-têtes de la réponse 400 de hyper.

## Pont Android du rover (`rover-android`, 29/11/2026)

`espace-rover/rover-android/src/lib.rs` (516 lignes : `Bridge` et les dix fonctions JNI
`Java_fr_rtkc_rover_Core_native…` de l'objet Kotlin `fr.rtkc.rover.Core`) porté dans
`rover/android/` : `rv_android.c` (`Bridge`), `rv_android_jni.c` (fonctions JNI, en-têtes `jni.h`
du JDK), `librover_android.so` (`make android-rover`, librover compilée en `-fPIC` dans
`build-rover/pic`). Aucun NDK : la bibliothèque est construite et essayée sur l'ordinateur, et
comparée à la bibliothèque Rust au travers d'une vraie JVM (OpenJDK 21).

- Le cœur (rover-core en C) tourne sur sa boucle libevent dans un fil à lui, comme le moteur tokio
  du Rust ; chaque appel du pont y est porté (`event_base_once`, libevent en mode `pthreads`) et
  attendu. Une paire de sockets locales tient lieu du `tokio::io::duplex` : le côté cœur est
  remis à la tâche de liaison (`OfferedLinks`, canal d'une place : `rv_link_start_offered`,
  `rv_link_offer_fd`), le côté plateforme est écrit par `nativeFeed` (3 s au plus, « cœur saturé »,
  « broken pipe » si le cœur a fermé) et lu par un fil qui remplit la file des corrections
  (256 morceaux de 4 096 octets au plus, le reste compté dans `corrections_dropped_bytes`).
- Configuration : le JSON de `nativeStart` est lu comme `serde_json::from_value::<Config>`
  (`rv_config_from_json`, sur la désérialisation de `rv_config.c` : clés rangées comme `Map`,
  `null` d'un `Option` = absent, entiers au-delà de i64, textes d'erreur de serde_json : « null »,
  flottants écrits par zmij, séquence vide d'une énumération étiquetée = « missing field `kind` »).
- Chaînes de Java : UTF-8 modifié lu comme `JavaStr` → `String` du crate jni 0.21
  (`cesu8::from_java_cesu8`, sinon lecture « lossy ») et écrit comme `to_java_cesu8` ; erreurs du
  crate jni reprises (« Null pointer in get_object_class », « Null pointer in convert_byte_array
  array argument »…), rendues par `nativeLastError`.
- Code commun modifié (comportement de `rtkc-rover` inchangé, prouvé par le corpus et le
  banc) : `rv_start.c` expose `rv_rover_start` / `rv_rover_free` (une boucle fournie, une liaison
  offerte ou celle de la configuration) ; le registre des objets vivants est propre à chaque fil
  (`thread_local`) ; `rv_log_set_level` ; `rv_toml.h` : `TV_NULL` et entiers au-delà de i64 (jamais
  produits par la lecture TOML) ; `rv_config.c` : champs `Option` (`null`) et indicateur JSON.

| Rust | C | Preuve |
|---|---|---|
| `Bridge` (start, attach, feed, drain, detach, status, position, stop) | `rover/android/rv_android.c` | `test_android` (les trois essais de lib.rs repris) ; comparaison JNI ci-dessous |
| fonctions `Java_…` (jni 0.21 : get_string, convert_byte_array, byte_array_from_slice, new_string) | `rover/android/rv_android_jni.c` | comparaison JNI (`compare_android.py`) |
| `serde_json::from_value::<Config>` | `rv_config_from_json` (`rv_config.c`) | comparaison JNI : 64 configurations écrites à la main et 2 000 tirées au hasard par passage ; libFuzzer `fz_android` |
| UTF-8 modifié (cesu8 1.1) | `rva_from_mutf8`, `rva_to_mutf8` | `test_android`, comparaison JNI (surrogats isolés, NUL, emoji), libFuzzer `fz_android` (aller-retour) |

Comparaison (`make compare-android`, `rover/android/compare_android.py`) : le même banc Java
(`rover/android/fr/rtkc/rover/Harness.java`, mêmes méthodes natives que l'objet Kotlin,
`-Xcheck:jni`) charge la bibliothèque Rust puis la C et joue le même scénario ; chaque résultat est
comparé ligne à ligne. Dans les JSON d'état et de position, seuls les horodatages et les compteurs
qui dépendent du nombre de tours d'une boucle d'attente sont masqués (liste `MASQUES` du script) ;
les octets de corrections rendus sont comparés à l'octet près. Scénarios : configurations,
configurations tirées au hasard, appels JNI limites (poignée nulle, chaînes nulles, surrogats,
longueurs négatives, délais hors bornes), sorties NMEA, liaison et corrections face à un faux
caster NTRIP v1 sur 127.0.0.1, reprise de liaison, liaisons remises coup sur coup, file pleine,
cœur qui ferme sa liaison après 30 s de silence, caster qui refuse.

Résultats (29/11/2026, OpenJDK 21.0.12, bibliothèque Rust construite depuis la même source) :
**4 311 résultats comparés par passage, 0 écart**, sur deux passages complets de graines différentes
(2 000 configurations tirées au hasard chacun ; sur la graine 2027, 275 configurations acceptées et démarrées
en comptant les 64 écrites à la main), et un passage avec la bibliothèque C compilée avec ASan et
UBSan, chargée dans la JVM (`--precharge` libasan) : 1 511 résultats, 0 écart, aucun rapport.
`test_android` : 40 vérifications, 0 échec, sous ASan et UBSan (`make asan-android`) et sous
valgrind (`make valgrind-android` : aucune erreur, aucune fuite de quelque sorte que ce soit).
libFuzzer `fz_android` (`make fuzz-android`) : 11,9 millions d'essais en 600 s, aucun plantage.
Code commun : corpus de l'oracle (441 691 cas) et banc du rover (163 comparaisons) à 0 écart avec
gcc 14 et clang 18 (`make normes-rover`) et sous ASan (`make asan-rover`).

### Écarts voulus (pont Android)

- **Panique du cœur** : le C n'en a pas ; le message « erreur interne du cœur du rover » de
  `guarded` n'a pas d'équivalent (non comparé).
- **Capacité avant « cœur saturé »** : celle d'une paire de sockets (64 Kio demandés), voisine
  mais pas identique au `duplex(64 Kio)` de tokio ; seul un cœur qui ne lit plus pendant 3 s la
  rend visible.
- **Plusieurs rovers à la fois** dans un même processus : pris en charge (une boucle et un
  registre par rover), non comparé (l'application n'en démarre qu'un).

## Résultat attendu

```
$ make test
…
== gcc-14 -std=c23
parité : 296880 cas comparés, 0 écarts ; contrôles propres au C : 714303, 0 échecs
RÉSULTAT : IDENTIQUE
parité : 298611 cas comparés, 0 écarts ; contrôles propres au C : 185815, 0 échecs
RÉSULTAT : IDENTIQUE
parité : 16130 cas comparés, 0 écarts ; contrôles propres au C : 62, 0 échecs
RÉSULTAT : IDENTIQUE
== clang -std=c23
(les mêmes trois lignes)
build/test_parity build/corpus.txt        → 296880 cas, 0 écart
build/test_engine build/corpus-engine.txt → 298611 cas, 0 écart
build/test_vrs build/corpus-vrs.txt       → 16130 cas, 0 écart
```

## Station C, tranche 2 : réseau, API HTTP, interface et exécutable de la Station

Branche `travail/station-reseau` (partie de `travail/station`, qu'elle fusionne régulièrement).
Port C23 du reste de `crates/station-core` et de `crates/station` dans `c_port/station-reseau/`
(en-têtes `include/station/st_*.h`), prouvé de deux façons :

- **oracle Rust séparé** `c_port/oracle-station-reseau/` (espace de travail vide, Cargo.lock
  recopié, `--offline --locked`, cible Cargo dans `build-station-reseau/cargo`) pour tout ce qui se
  calcule sans réseau ;
- **banc Rust/C sur 127.0.0.1** (`station-reseau/banc/api.py`) : l'exécutable Rust
  `rtkc-station` (compilé hors ligne dans `build-station-reseau/cargo-station`) et
  l'exécutable C, chacun dans son dossier avec le même `station.toml` et les mêmes fichiers,
  reçoivent les mêmes requêtes dans le même ordre ; statut, en-têtes utiles et corps sont
  comparés, puis les fichiers écrits.

Aucun fichier Rust du dépôt n'est modifié. Dossier de compilation : `build-station-reseau/`
(variable `SRBUILD`) ; fichiers temporaires sous `/tmp/essai-0/sr-*`.

```
c_port/station-reseau/reseau.mk    cibles (incluses par le Makefile)
c_port/station-reseau/src/         st_*.c
c_port/station-reseau/bin/         rtkc_station.c (rtkc-station et -master)
c_port/station-reseau/gen_ui.py    interface web engendrée en C à la compilation (jamais versionnée)
c_port/station-reseau/tests/       banc de parité (h_*.c) et contrôles C
c_port/station-reseau/banc/api.py  banc HTTP Rust/C
c_port/station-reseau/banc/alertes.py  banc des alertes envoyées (faux serveurs HTTP, HTTPS, SMTP)
c_port/station-reseau/banc/hub.py  banc de la liaison au hub (faux hub HTTP et HTTPS)
c_port/station-reseau/fuzz/        cibles libFuzzer et graines versionnées (graines/<cible>/)
c_port/oracle-station-reseau/      oracle Rust (m_*.rs)
```

### Prouver

```sh
cd c_port
make test-station-reseau      # oracle -> corpus -> comparaison, puis le banc de l'API
make banc-station-reseau      # banc de l'API seul (compile au besoin l'exécutable Rust)
make normes-station           # tranches 1 et 2 : gcc-14 et clang 18, -std=c23 -Werror, corpus et banc
make asan-station             # ASan + UBSan, fuites comprises (corpus et banc)
make valgrind-station         # valgrind : 300 cas par fonction et banc, exécutable C sous valgrind
make fuzz-station             # libFuzzer (clang 18), FUZZ_SECONDS=30 par cible
```

`normes-station`, `asan-station`, `valgrind-station`, `fuzz-station` et `test-station` appellent
les cibles de la tranche 2 en plus de celles de la tranche 1 (`station-reseau/reseau.mk`).

### Modules portés et cas comparés

**Oracle : 184 300 cas, 0 écart** (gcc-14 et clang 18, ASan + UBSan ; lettre 0.11.24 et
email-encoding 0.4.3) ; contrôles propres au C : 11 310 (aller-retour des requêtes SNMP). **Banc
HTTP et SNMP : 751 comparaisons, 0 écart. Banc des alertes envoyées : 91 comparaisons, 0 écart. Banc de la liaison au hub : 70 comparaisons, 0 écart.**

| Rust | C | Fonctions et cas |
|---|---|---|
| `monitor.rs` (partie pure) | `st_monitor.h` | `parse_stat` 4 000, `parse_meminfo` 4 000, `parse_net_dev` 4 000, `decode_throttled` 2 000 ; `conditions` + `update_alerts` (journal, chrono 0.4.45) + JSON de `current` 12 000 ; `history_of` (sommes f32 depuis −0) 3 000 |
| `monitor.rs` (en marche) | `st_monitor_run.h` | `sample_host` (/proc, /sys, statvfs, adjtimex), `sample_pipes`, `tick` toutes les 10 s (minuteur libevent), `current`, `history` : banc (`/api/monitor`, `/api/monitor/history`) |
| `snmp.rs` (partie pure) | `st_snmp.h` | `parse_oid` 6 000, `SnmpConfig::validate` 4 000, `decode_response` 4 000, `objects` 1 500, `decode_request` + `answer` (GET, GETNEXT, GETBULK, SET, v1/v2c) 18 000 |
| `snmp.rs` (`run`, `serve`) | `st_snmp_run.h` | agent UDP sur libevent (communauté en temps constant, débit borné, objets de la surveillance) : banc (18 requêtes et un parcours GETNEXT de tout l'arbre, valeurs mesurées masquées) |
| `pipeline.rs` (`Processor`), `output.rs` (`Shaper`) | `st_pipeline.h` | 4 000 suites d'événements (trames MSM, 1005/1006, 1033, 1230, autres ; pas d'injection ; entrée active) sur configurations TOML |
| `uiauth.rs`, `actionsession.rs` (+ base64 0.22) | `st_uiauth.h` | `verify_hash` (PBKDF2 par OpenSSL) 3 000, `parse_basic` 3 000, `hash_password` 300, `fingerprint`/`cookie_token`/`set_cookie` 3 000, `Login::check_at` (verrou) 400 suites, `Sessions` sur vrai dossier 600 suites |
| axum `Json<T>` (serde_json 1.0.154, serde_path_to_error) | `st_serde.h` | structures des routes (`LoginRequest`, `ReportText`, `RecordsDelete`, `SessionLogout`, `SsrState` avec `deny_unknown_fields`) : 30 000 corps valides et altérés, refus 400/422 au caractère près (ligne, colonne, chemin) |
| `pairing.rs` (`normalize_address`, `hint`) | `st_pairing.h` | `normalize_address` 6 000 (analyse WHATWG de la tranche 1) ; `hint` : banc |
| `setup.rs` (`serial_candidates`) | `st_api.c` | banc (`/api/settings`) |
| `notify.rs` (envois : `publish`, `alert_event`, `run`, `send`, `send_mail`, `send_reset_mail`, `journal`, `record`, `status`) | `st_notify.h` (`st_notify_run.c`) | banc des alertes (`banc/alertes.py`, 7 scénarios) : octets reçus par les faux serveurs ntfy et webhook (18 réponses différentes : 2xx, 4xx/5xx avec corps long, vide, en morceaux, HTTP/1.0, 1xx, binaire, redirection, version, statut et en-tête invalides, corps tronqué, fermeture, RST), HTTPS à certificat non reconnu, serveur muet (délai de 20 s), conversations SMTP complètes (21 conduites : refus RCPT 550 et 452, accueil 421 ou en LF seul, réponses illisibles ou mélangées, coupure après DATA, AUTH 535 puis AUTH LOGIN, sans AUTH, STARTTLS absent ou à certificat non reconnu, réponse injectée après celle à STARTTLS, smtps, adresse non ASCII sans SMTPUTF8, ligne d'extension faite d'espaces, réponse à DATA de classe 2 et au contenu de classe 3, ligne de 3 000 octets, réponses sans texte, LF nu dans une ligne, UTF-8 invalide, réponse de plus de 100 000 octets, flux coupé dans une ligne), secrets illisibles, Telegram sans jeton, journal impossible à ouvrir, courriel « mot de passe oublié » ; état de `/api/settings` et `notifications.jsonl` |
| lettre 0.11.24 (et email-encoding 0.4.3, email_address 0.2.9, quoted_printable 0.5.2, idna 1.1.0 sans liste ASCII) | `st_mail.h` | `Mailbox`/`Mailboxes` (analyseur RFC 2822, parties locales entre guillemets gardées telles qu'écrites, contrôles de l'adresse, `Display`) 5 000 ; affichage et en-tête de boîtes à nom quelconque (CR et LF du nom, tabulations près du pli) 3 000 ; message de `send_mail` (en-têtes repliés et codés RFC 2047, enveloppe relue des en-têtes, corps 7bit / quoted-printable / base64 avec CR nu, date fixée) et ses données telles que lettre les écrit 4 000 ; `parse_response` en flux, `message_joined`, erreur d'une réponse négative, `ServerInfo::from_response` 6 000 ; lecture d'un flux par une connexion de lettre (`read_response` : accueil, EHLO, réponse suivante ; lignes longues, réponses de plus de 100 000 octets, LF nu, UTF-8 invalide, flux coupé) 3 000 ; données d'un message quelconque (`ClientCodec` : points après CR ou LF nus, fin des données) 3 000 ; défis AUTH LOGIN 1 500 |
| `hub.rs` (partie pure) | `st_hub.h` | `resource_url` 4 000, `redact_exchange`/`exchange_body` 4 000, `retry_delay` (hasard donné, `Duration::from_secs_f64`) + `link_state` + `optional_unavailable` + `Display` de `CallError` 4 000, `validate_event_page` + `resync_cursor` 5 000, `load_cursor_checked` (objet ou séquence serde, doublons, bornes) 3 000, `binary_range_length` 3 000, `metadata_doc` + `ssr_mode` + `gate_metadata` sur des station.toml tirés 3 000, `source_generation` 2 000 |
| `hub.rs` (`Client`, `run`, `events_loop`, `reports_loop`, `note_exchange`), `hub/telemetry.rs`, `reports.rs` (`ReportLayer`, pour les avertissements portés) | `st_hub_run.h` | banc de la liaison (`banc/hub.py`, 7 scénarios) : faux hub HTTP sur la boucle locale et HTTPS signé par une AC du banc ; requêtes reçues à l'octet (meta, cadences du document 7, `PUT /station/metadata`, télémétrie, rapports d'erreur, lecture longue des événements et resynchronisation), état de la liaison dans `/api/status`, `/api/hub/exchanges`, `hub-events.json` ; certificat d'une autre AC, jeton refusé (401/403), 503 avec `retry_after_s`, 500 non JSON avec `Retry-After`, JSON invalide, réponse de 5 Mo, `410 events_expired`, jeton illisible ou mal formé |
| reqwest 0.12.28 (hyper 1, rustls) et le client SMTP de lettre | `st_netc.h` | requête POST à l'octet près, réponse (tête, longueur, morceaux, fin de connexion), délais (10 s de connexion, 20 s au total), textes d'erreur de reqwest et de lettre ; client SMTP (TLS d'emblée, STARTTLS exigé, relais local, AUTH PLAIN puis LOGIN, QUIT d'`abort`) : banc des alertes |
| `notify.rs` (partie sans réseau) | `st_notify.h` | `parse_smtp` 4 000, `check_url` 3 000, `NotifyConfig::validate` + `channels` + `email_sender` 8 000, admission (niveau, résolution, silence) + textes + ligne du journal 3 000 suites |
| `api.rs` (en partie), `state.rs` (`Shared::snapshot`), `lib.rs` (`start`) | `st_api.h`, `st_shared.h` | banc : couches (garde Host/Origin, pair local, session par cookie ou HTTP Basic, lecture protégée), table des routes d'axum (405 et `allow`, HEAD, 404 JSON, 308 de `/pairing`), `/`, `/ui/{name}`, `/health`, `/api/status`, `/api/config`, `/api/position`, `/api/position/parse`, `/api/journal/etats`, `/api/login` (GET, POST), `/api/login/setup`, `/api/login/forgot` (courriel compris : banc des alertes), `/api/login/reset`, `/api/logout`, `/api/notify/test`, `/api/monitor`, `/api/monitor/history`, `/api/devices` (sans détection à chaud : `detection` reste nul, `hotplug.rs` n'est pas porté), `/api/settings` (vue de la tranche 1, `pairing_hint`, `ssr_state`), `/api/settings/copy-diff`, `/api/settings/ssr-check`, `/api/settings/ssr-state`, `/api/records`, `/api/records/file`, `/api/records/check`, `/api/records/delete`, `/api/hub/exchanges` (journal des échanges de la liaison au hub : banc du hub), `/api/pilier` (liste vide : `pilier.rs` non porté) |
| `src/ui/*`, `../charte/charte.css`, `build.rs` | `st_ui.h`, `gen_ui.py` | pages et scripts à l'octet (page Master dérivée comme `UI_MASTER`), `bibliotheques.json` recalculé comme `build.rs` : banc |
| `crates/station` (`lib.rs`, `bin/*.rs`) | `bin/rtkc_station.c` | `--config`/`-c`, `STATION_CONFIG`, `--check`, service (`mode::load`, `lifecycle::start`, API), arrêt propre sur SIGINT/SIGTERM |

Fonctions privées recopiées dans l'oracle (et dites ici) : `notify::admit`/`rank` (instants en
ms), `notify::texts`, la partie pure de `notify::journal` ; structures des requêtes de l'API
(`LoginRequest`, `ReportText`, `RecordsDelete`, `SessionLogout`, mêmes attributs serde) ; la
construction du message de `notify::send_mail` (date posée en place après coup) ; de hub.rs :
`resource_url`, `redact_exchange`, `exchange_body`, `validate_event_page`, `resync_cursor`,
`load_cursor_checked` (et `Cursor`), `binary_range_length`, `gate_metadata`, `source_generation` ;
de lettre 0.11.24 :
`parse_response` (nom 8 : `parse_line` puis `ResponseParser::push`), `Response::message_joined`,
l'erreur `code_from_response` (`ServerInfo::from_response`, `Mailbox`, `Mailboxes`, `Headers`,
`Message` et `Mechanism::response` sont appelés tels quels ; `read_response` et `message`, donc
`ClientCodec`, aussi, sur une `AsyncSmtpConnection` reliée à un flux en mémoire).

Fuzz (`make fuzz-station`) : `sr_proc` (/proc), `sr_snmp` (datagrammes SNMP), `sr_auth` (base64,
Basic, cookie, ligne du mot de passe, `sessions.json`), `sr_http` (requêtes reçues par l'API, sans
réseau), `sr_notify` (champs de `[notify]`), `sr_rtcm` (flux RTCM d'un récepteur : tramage, Processor, Shaper),
`sr_mail` (adresses et message du courriel), `sr_smtp` (réponses d'un serveur SMTP, flux d'octets
quelconques lu en deux fois, défis AUTH LOGIN), `sr_httpc` (réponses d'un serveur HTTP aux envois
d'alertes), `sr_hub` (réponses du hub :
événements, curseur, échanges expurgés, Content-Range, chemins de ressource) : aucun plantage (passes de 10
à 30 s par cible).

### Ce que compare le banc, et ce qu'il masque

Statut ; en-têtes `content-type`, `cache-control`, `x-content-type-options`, `allow`,
`location`, `content-disposition`, `set-cookie`, `content-length` ; corps (JSON comparé après
lecture, octets sinon) ; puis les fichiers des deux dossiers (droits compris). Masqué, forme
vérifiée : jeton du cookie (43 caractères base64url), identifiant et dates des sessions, sel et
empreinte de `secrets/ui-password`, horodatage des entrées écrites dans `journal-etats.jsonl`,
`now_ms` et `uptime_s` de l'état, mesures de la machine (processeur, mémoire, disque, réseau,
température, mémoire du processus : chaque exécutable relève la machine à son heure) ; ports et
dossiers propres à chaque exécutable. Ordre des sessions de même seconde (il dépend de
l'horloge). Les chaînes du banc sont suspendues (`enabled = false`) : leur état ne dépend pas du
temps.

### Écarts C voulus

1. **Serveur HTTP** : libevent `evhttp` au lieu de hyper. Les en-têtes `date` et `connection`
   ne sont pas comparés. Une valeur d'en-tête avec un caractère de contrôle est refusée (400 sans
   corps) comme hyper.
2. **Boucle unique** : les opérations que le Rust fait dans `spawn_blocking` (liste, contrôle et
   suppression d'enregistrements) sont faites dans la boucle libevent ; leurs sémaphores ne
   peuvent donc jamais être pris deux fois (réponse 429 impossible en C sauf pour les quatre
   téléchargements, tenus jusqu'à la fin de l'envoi par `evhttp_request_set_on_complete_cb`).
3. **Téléchargement** : `evbuffer_add_file` (le noyau envoie le fichier) au lieu d'un flux tokio.
4. **Erreurs système** des enregistrements : texte de `std::io::Error` refait (« … (os error
   N) ») à partir du texte de `strerror` rendu par la tranche 1.
5. **Rapport collé qui fait paniquer le Rust** (« Défauts », tranche 1, n° 1) : la connexion est
   fermée sans réponse, comme la tâche axum qui s'arrête.
6. **Moteur des chaînes** : porté depuis (branche `travail/station-chaines`, voir « moteur des
   chaînes ») ; les bancs de cette section gardent leurs chaînes suspendues.
7. **Client HTTP des alertes** : une connexion par envoi (reqwest garde les connexions ouvertes) ;
   les octets envoyés sont les mêmes. Le nom du serveur est résolu par `getaddrinfo` (bloquant
   pour un nom, immédiat pour une adresse, seul cas du banc).
8. **TLS** : OpenSSL et le magasin de certificats du système (rustls et webpki-roots en Rust).
   Les refus de certificat reprennent le texte de rustls (`UnknownIssuer`, `NotValidForName`,
   `Expired`, `NotValidYet`, `Revoked`) ; les autres échecs de la poignée de main sont décrits par
   OpenSSL. Un nom de serveur SMTP que rustls refuserait comme nom DNS n'est pas refusé d'avance.
9. **SMTP** : plus d'écart depuis lettre 0.11.24, qui borne la réponse entière à 100 000 octets
   même sans fin de ligne (0.11.23 gardait en mémoire une ligne sans fin, le C la refusait au-delà
   de 1 Mio).
10. **Telegram** : l'adresse est fixe (`api.telegram.org`), donc hors du banc (aucune connexion
    extérieure) ; la requête est construite par le même code que ntfy et webhook (URL, en-têtes,
    corps JSON) et ses erreurs sans jeton lisible sont comparées.
11. **Arrêt** : à SIGTERM, les envois en cours sont abandonnés et libérés (le Rust les laisse
    mourir avec le processus).
12. **Liaison au hub, parties non portées** : `update::run` (contrat 17) et `receiver_job::run`
    (contrat 18) ne tournent pas ; leur état vaut `{"state":"not_ported"}` là où le Rust les lance
    (première liaison avec `update = true`, ou `receiver_updates` avec un port). La rotation de la
    clé de signature à la lecture de `meta` (`key_rotation_state::advance`, réécriture de la
    configuration, sortie 76) n'est pas faite. Le résumé des agents (`agents` dans la
    télémétrie, quand le hub annonce `agents`) n'est pas envoyé.
13. **Rapports d'erreur** : en Rust, tout `tracing::warn!`/`error!` de station_core (hors `hub` et
    `reports`) devient un rapport. Le C envoie ceux des modules portés qui en émettent en marche :
    surveillance (`[surveillance] … : …`) et alertes envoyées (`[alertes] échec …`). Les
    avertissements des modules encore à porter n'existent pas en C.

### Défauts tranche 2 (trouvés dans le Rust, décrits, non corrigés)

1. `monitor::parse_stat` : sommes non gardées (`v.iter().take(8).sum()`, `v[3] + v[4]`,
   `total - idle`) : panique en débogage, résultat replié en version optimisée sur un
   `/proc/stat` aux compteurs énormes ; le C suit la version optimisée.
2. `uiauth::parse_basic` n'accepte que `Basic ` et `basic ` : un client qui écrit `BASIC` (le nom
   du schéma est insensible à la casse, RFC 9110 § 11.1) est refusé.
3. `api::records_delete` lit et valide le corps JSON avant de demander la connexion : un visiteur
   non connecté reçoit le détail des erreurs de lecture (422) au lieu de 401.
4. `notify::admit` : la table du silence par clé (`Queue::last`) n'est jamais purgée ; elle grandit
   d'une entrée par couple (clé d'alerte, résolution) rencontré depuis le démarrage.
5. `notify::send_mail` (lettre 0.11.24, `AsyncSmtpTransport<Tokio1Executor>`) : aucun délai de
   lecture ni d'écriture, seulement à la connexion. Un serveur SMTP qui accepte la connexion puis
   se tait bloque `notify::run` pour toujours : plus aucune alerte ne part, par aucun canal (le QUIT
   d'`abort` attend lui aussi sans fin). Le C fait de même (parité), noté ici.
6. `ServerInfo::from_response` (lettre 0.11.23) faisait `split_whitespace().next().unwrap()` sur
   chaque ligne non vide de la réponse à EHLO : une ligne faite d'espaces (`250-  `) faisait
   paniquer la tâche d'envoi, qui mourait en silence. Corrigé par lettre 0.11.24 (la ligne est
   passée) ; le C suit (banc, scénario « ehlo-blanc »).
7. `notify::check` lit tout le corps d'une réponse refusée (`r.text()`) sans borne de taille,
   seulement bornée par le délai de 20 s, pour n'en garder que 160 caractères ; le C n'en garde que
   les 1 024 premiers octets.
8. `hub::retry_delay` : `Duration::from_secs_f64(exp.max(min).max(2.0))` panique quand le hub
   annonce un `retry_after_s` (corps JSON ou en-tête `Retry-After`) dont la valeur en f64 atteint
   2^64 s (p. ex. `18446744073709551615`) : la tâche de la liaison meurt et l'état reste figé ; en
   deçà, `now + d.as_millis() as i64` déborde (repli en version optimisée). Le C arrête la liaison
   dans le premier cas (journalisé) et replie comme le Rust dans le second.

### Dépendances envers la tranche 1

- `config::validate` vérifie désormais toute la configuration, `[hub]` compris (tranche 1,
  fusionnée) : `ST_VALID_TRANCHE2` n'est plus rendu, le message de l'exécutable qui l'attendait
  ne sert plus. `[backup]`, `[notify]`, `[snmp]` sont vérifiées par la tranche 1
  (`st_notify_validate` de la tranche 1 est prouvé ici aussi par les 8 000 cas de `st_ntf_validate`).
- `correction::rewrite_*`, `advice`, `settings*` (fusionnés au fil de l'eau) : routes de l'API
  qui les appellent encore à brancher.

### Reste de la tranche 2 (non porté), exactement

| Partie | État |
|---|---|
| routes de l'API marquées `not_ported` (501) dans `st_api.c` : `/api/settings/apply`, `/api/pairing/*`, `/api/correction/apply`, `/api/advice/apply`, `/api/agents`, `/api/system*`, `/api/diagnostics*`, `/api/update*`, `/api/maintenance*`, `/api/receiver/webui*`, `/api/setup/*` | non commencé (dépendent des modules ci-dessous) |
| moteur des chaînes : `input.rs`, `output.rs`, `pipeline.rs`, `localcaster.rs`, `complete.rs`, `receivers.rs`, `hotplug.rs`, `devices.rs` (NTRIP client et serveur, TCP, série, fichiers, RINEX) | fait (branche `travail/station-chaines`, voir « moteur des chaînes ») |
| lien vers le hub : `hub.rs` et `hub/telemetry.rs` faits (hors écart 12 : `update::run`, `receiver_job::run`, rotation de clé, résumé des agents) ; `enrollment.rs`, `pairing.rs` (hors `normalize_address` et `hint`), `webrelay.rs` (`key_rotation*` : tranche 1, fait) | `hub.rs` fait ; le reste non commencé |
| `update.rs`, `manualupd.rs`, `osupdate.rs`, `firmware.rs`, `firmware_unicore.rs`, `receiver_job.rs` | non commencé |
| `setup.rs` (assistant de mise en route), `maintenance.rs`, `rxlogin.rs`, `rtkbase.rs` | en partie (branche `travail/station-miseenroute`, voir « points 4 et 5 ») |
| `agents.rs` et `agents/*`, `diag.rs` et `diag/*`, `system.rs`, `backup.rs`, `pilier.rs` | non commencé |
| parties réseau et de fond de `rinex.rs` (`push_files`, `push_open_file`, `apply_report`, `report`, `report_background`, `write_bg`, `write_closed_bg`, `deliver_closed(_with)`, `recover`, `start_writer`, `run`), boucles de fond de `sigqual`, `fluxhist` et `etats`, `correction_intent::Journal::declare` | confiées à un autre sous-agent (branche `travail/station-rinex`), hors de cette branche |
| exécutable : toutes les commandes autres que `--config` et `--check` (profils, firmware, import RTKBase, sauvegardes, `--reset-password`…) | non commencé |
| banc : faux hub (`banc/hub.py`), faux serveurs ntfy, webhook, HTTPS et SMTP (`banc/alertes.py`) ; faux casters, faux récepteurs et pty (`station-chaines/banc/chaines.py`) | fait |

## Station C, tranche 2 : rinex en réseau et boucles de fond

Branche `travail/station-rinex` (partie de `travail/station-reseau`, qui fusionne
`travail/station`). Port C23 sur libevent 2.1 de ce que la tranche 1 laissait de
`crates/station-core/src/rinex.rs`, des boucles tokio de `sigqual.rs`, `fluxhist.rs` et
`etats.rs`, et de `correction_intent::Journal::declare`. Aucun fichier Rust du dépôt n'est
modifié. Dossier de compilation : `build-station-rinex/` (variable `SRXBUILD`), cible Cargo de
l'oracle dans `build-station-rinex/cargo` ; fichiers temporaires sous `/tmp/essai-0/srx-*`.

```
c_port/station-rinex/rinex.mk          cibles (incluses par le Makefile)
c_port/station-rinex/src/              st_rinex_run.c, st_loops.c, st_declare.c
c_port/include/station/                st_rinex_run.h, st_loops.h, st_declare.h
c_port/station-rinex/tests/            banc de parité (h_run.c, h_loops.c, h_declare.c) et contrôles C
c_port/station-rinex/banc/faux-rclone  doublure de rclone (POSIX sh), partagée par l'oracle et le C
c_port/station-rinex/banc/ecarts.py    lecture des écarts (premier jeton différent, décodé)
c_port/station-rinex/fuzz/             cibles libFuzzer et graines versionnées (graines/<cible>/)
c_port/oracle-station-rinex/           oracle Rust (m_run.rs, m_loops.rs, m_declare.rs)
```

### Prouver

```sh
cd c_port
make test-station-rinex       # oracle (scénarios sur 127.0.0.1) -> corpus -> comparaison
make normes-station-rinex     # gcc-14 et clang 18, -std=c23 -Wall -Wextra -Wpedantic -Werror
make asan-station-rinex       # ASan + UBSan, fuites comprises
make valgrind-station-rinex   # valgrind : 12 scénarios rinex, 300 cas par autre fonction
make fuzz-station-rinex       # libFuzzer (clang 18), FUZZ_SECONDS=30 par cible
```

`normes-station`, `asan-station`, `valgrind-station`, `fuzz-station` et `test-station` les
appellent aussi. Le corpus se fabrique en 3 à 4 minutes : les scénarios tournent en temps réel
(un tic réel de 60 s, une fenêtre sigqual de 10 s) et la publication RINEX fait des `fsync`.
`ST_RINEX_SCENARIOS=n` et `ST_RINEX_LONG=0` (variables de l'oracle) réduisent le jeu.

### Modules portés et cas comparés

**1 076 cas, 0 écart** (gcc-14 et clang 18, ASan + UBSan) ; contrôles propres au C : 208 (dont
`c_cloture`, écart voulu 8 ; 09/12/2026 : 1 076 cas et 208 contrôles, 0 écart, gcc-14, clang 18,
ASan + UBSan ; valgrind 764 cas et 208 contrôles, propre).

| Rust | C | Fonctions et cas |
|---|---|---|
| `rinex.rs` : `push_files`, `push_open_file`, `backup::rclone_with`, `apply_report`, `report`, `report_background`, `write_bg`, `write_closed_bg`, `deliver_closed(_with)`, `recover`, `start_writer`, `run` | `st_rinex_run.h` | la **vraie tâche `rinex::run`** (tokio) et la tâche C reçoivent le même flux RTCM simulé (SimWorld, MSM7 et éphémérides, trames tronquées, octets parasites) en morceaux, avec des tampons laissés par un arrêt brutal (reprise au démarrage), des envois par la doublure de rclone (échec, dernière ligne vide, stderr hors UTF-8, sortie de plus de 1 Mio, binaire absent, destination refusée, envoi lent qui rend la publication occupée), des purges : `srx_run` 24 scénarios ; `srx_run_long` 1 scénario avec un tic réel de 60 s (réécriture de la période ouverte depuis son tampon, reprise). Comparés après chaque attente : état de la sortie (état, dernière erreur, octets, trames, pertes) ; à la fin : arborescence RINEX, dépôt et journal de la doublure, `push.jsonl` |
| `sigqual::run` | `st_loops.h` | vraie tâche sur six chaînes à la fois (position déclarée, prise d'une 1005, absente ; flux vide), fenêtre de 10 s, `sigqual::of` : `srx_sigqual` 1 scénario |
| `fluxhist::run`, `history`, `report` | `st_loops.h` | corps de la boucle, instant injecté, chaînes qui apparaissent et disparaissent, plafond de 8 640 relevés : `srx_fluxhist` 150 suites (dont une de 8 680 tics) |
| `etats::run` | `st_loops.h` | corps de la boucle sur des instantanés tirés (liaisons ok, retry, refused, error, disabled, `last_error` absent, nul ou texte) : `srx_etats` 600 suites |
| `correction_intent::Journal::declare` (+ `hub::Client::get`, `post_idempotent`, `call`) | `st_declare.h` | vraie fonction `declare` avec un vrai `hub::Client` (reqwest) contre un faux hub Rust, et le C contre un faux hub C, sur 127.0.0.1 : journal vide, en attente, acquitté ou appliqué ; reprise ou nouvelle intention ; réponses 202, 409 JSON, 500 texte, JSON invalide, 204, coupure avant la réponse, corps tronqué, `Content-Length` de 5 Mo, consultation liée ou non à l'intention ou périmée : `srx_declare` 300 cas (requêtes reçues par le faux hub, résultat et journal sur disque comparés) |

Fonctions privées recopiées dans l'oracle (et dites ici) : `fluxhist::Chain`, `sample`, le corps de
`run`, `history` et `report` (instant injecté) ; le corps de `etats::run`. `rinex::run`,
`sigqual::run` et `Journal::declare` sont appelés tels quels.

Contrôles propres au C : lanceur de rclone (stdout rendu, dernière ligne de stderr rognée, stderr
vide ou hors UTF-8, sorties de 1 Mio + 1 et 64 Kio + 1 refusées, 1 Mio exactement accepté, délai
dépassé, binaire absent, abandon) ; `from_utf8_lossy` ; dates `%Y%m%d` de chrono ; tic rapide de la
tâche RINEX ; minuteries des boucles fluxhist et etats ; durées des clôtures RINEX et dernière
erreur (`c_cloture`, écart voulu 8).

Fuzz (`make fuzz-station-rinex`) : `srx_rclone` (sorties d'un rclone terminé, texte « lossy »,
jours), `srx_flux` (flux RTCM quelconque reçu par la tâche RINEX, avec envoi vers un rclone absent,
puis fin du flux ; depuis le 09/12, champs propres au C de `/api/status` écrits à la fin),
`srx_hub` (réponse du hub lue par le client) : aucun plantage (30 s par cible : srx_rclone
1 316 188, srx_flux 43 299 — publication avec `fsync`, lente —, srx_hub 1 146 702 exécutions ;
09/12/2026, 130 s : srx_flux 265 944). valgrind (764 cas échantillonnés) : propre.

### Ce que comparent les scénarios, et ce qu'ils masquent

Masqués (horloge du système des deux côtés) : date des lignes `PGM / RUN BY / DATE` et
`CRINEX PROG / DATE`, `at_utc` de `push.jsonl`, `id` et `at_utc` de `journal-etats.jsonl`,
`at_ms` des fenêtres sigqual, heure du faux hub renvoyée dans une réponse. Fichiers gzip
comparés décompressés (flate2 et zlib compressent différemment), tampons `.rtcm` par leur taille,
octets envoyés d'une sortie gzip par « non nul ». Source des copies rclone (`/proc/<pid>/fd/<n>`)
masquée par la doublure. Le C règle son horloge sur celle de l'oracle au début de chaque scénario.

Pour que l'issue ne dépende pas de la vitesse de la machine : un morceau de flux contient au plus
un changement de période ; l'oracle attend le calme de la tâche Rust (trames toutes reçues, plus
aucune tâche de publication en vie, métriques du runtime tokio) et le C celui de sa boucle (aucune
reprise, publication ni envoi en cours), ce qui garde le banc juste sous valgrind ; le scénario de
publication occupée fait attendre la doublure 3 s par copie.

### Écarts C voulus

1. **Fils** : les étapes bloquantes (inventaire de reprise, relecture des tampons, écriture RINEX)
   tournent dans un fil POSIX par tâche (`st_bg_run`, comme `spawn_blocking`), le reste dans la
   boucle libevent. Le contrôle du tampon retenu après l'envoi et la purge se font dans la boucle.
2. **File d'entrée** : la tâche C garde en file toutes les trames reçues (aucune perte) ; les pertes
   du canal `broadcast` se signalent par `st_rinex_task_lagged`. Le Rust perd les trames envoyées
   avant que `run` ne s'abonne (voir « Défauts »).
3. **Processus fils** : `fork` + `execve`, erreur d'exécution rendue au parent par un tube fermé à
   l'exec (comme `std::process`), PATH parcouru dans le parent, SIGPIPE remis par défaut et masque
   vide dans le fils ; le fils ferme en plus ses descripteurs hérités (3 à 4 095) avant l'exec (le
   Rust compte sur `O_CLOEXEC`). `posix_spawn` a été écarté : sous valgrind, un exec manqué n'y
   est pas rendu et le fils continue le programme. Fin du fils attendue par `waitpid` non bloquant
   toutes les 5 ms une fois ses deux sorties fermées (aucun gestionnaire de SIGCHLD).
4. **Purge** : quand `now - keep_days` sort des dates de chrono, le C ne purge pas (le Rust
   panique, voir « Défauts »). Et la purge décidée au changement de jour attend qu'aucune tâche de
   fond (clôture, reprise, réécriture) ne tourne : le jour qui vient de se fermer est purgé après
   sa publication, son envoi et son nettoyage, jamais pendant (19/12/2026 ; le Rust la lance
   aussitôt et court contre la publication : « Défauts », point 1). Même limite (heure relevée au
   changement de jour). Aucun cas comparé ne change : `keep_days = 0` et le scénario journalier
   juste après minuit avec `keep_days = 1` sont exclus des scénarios de l'oracle ; essai propre au
   C `c_purge_publication` (`c_rinex.c` : minuit, `keep_days = 0`, cinq passages ; rouge sur
   `main` avant la correction, la clôture échouait « No such file or directory »).
5. **uuid** : une clé d'opération refusée par `Uuid::parse_str` est comparée par classe (`E-uuid`) :
   les textes d'erreur du crate uuid ne sont pas reproduits. La clé admise est envoyée sous sa
   forme canonique, comme `Uuid::to_string`.
6. **Client du hub** : HTTP en clair seulement (le faux hub est sur 127.0.0.1) ; TLS par l'AC du hub,
   journal des échanges (`note_exchange`, `/api/hub/exchanges`), expurgation des corps d'erreur et
   textes des messages autres que le code relèvent du port de `hub.rs` (`declare` n'utilise que le
   code). Corps lu borné à 4 Mio comme `bounded_response`.
7. **Boucles** : `fluxhist` relève tout de suite puis toutes les 10 s (`interval`) ; `etats` attend
   30 s avant chaque relevé (`sleep`) ; `sigqual` tique toutes les 5 s et relit
   `STATION_SIGQC_WINDOW_S` à chaque tic. L'horloge des trois est injectable. Un état de liaison au
   hub qui contient un octet nul est lu jusqu'à ce nul (chaînes C).
8. **Durées des clôtures RINEX et dernière erreur** (09/12/2026, propre au C, sans équivalent
   Rust). Sur la station d'essai, chaque sortie RINEX horaire publiait ses fichiers 62 à 137 s après l'heure et
   passait en `error` 60 à 120 s autour de chaque heure, sans qu'on sache quelle étape traînait ni
   quelle était l'erreur (`last_error` est effacé par l'écriture réussie suivante, comme en Rust).
   La tâche C chronomètre donc chaque clôture d'une période, sortie par sortie, sur une horloge
   monotone (injectable : `st_rinex_task_opts.mono`), aux étapes du Rust : `snapshot` (tampon
   fermé, dossier du jour, identité du tampon), `ecriture` (relecture du tampon, RINEX écrit et
   compressé), `publication` (temporaires créés, `fsync`, renommage, seconde vérification du
   tampon), `envoi` (rclone), `nettoyage` (tampon effacé) ; une clôture de reprise compte en plus
   `reprise` (durée de l'inventaire de sa passe). Une erreur nomme l'étape en cours à cet instant ;
   `occupee` (clôture refusée : publication précédente encore en cours) et `tampon` (ouverture ou
   écriture du tampon de la période ouverte) nomment les erreurs hors étape chronométrée.
   Le statut (`st_rinex_status`) garde la dernière clôture d'une période (`rotation` ou
   `end_of_stream`), la dernière clôture de reprise (`recovery`), leurs compteurs depuis le
   démarrage, et la **dernière erreur** de la sortie (même texte que `last_error`, origine, étape,
   heure, période), qu'un succès n'efface pas. Dans `/api/status`, chaque sortie RINEX du C
   reçoit, **seulement s'il y a quelque chose à montrer**, les membres `closure` (dès la première
   clôture ou reprise) et `last_failure` (dès la première erreur) :

   ```json
   "closure": {"count": 2, "failed": 1, "recoveries": 0, "failed_recoveries": 0,
               "last": {"origin": "rotation", "period_start": "2026-12-02T15:00:00Z",
                        "started_at": "2026-12-02T16:01:05.123Z", "duration_ms": 1234,
                        "phases_ms": {"snapshot": 0, "ecriture": 812, "publication": 403,
                                      "envoi": 15, "nettoyage": 4},
                        "outcome": "ok", "failed_phase": null},
               "last_recovery": null},
   "last_failure": {"at": "2026-12-02T15:01:08.512Z", "origin": "rotation", "phase": "envoi",
                    "period_start": "2026-12-02T14:00:00Z", "message": "RINEX : envoi : …"}
   ```

   `started_at` est l'heure de la tâche quand la première époque de la période suivante arrive :
   `started_at - (period_start + 1 h)` dit le retard du déclenchement, `duration_ms` celui de la
   clôture. Journal : une ligne `INFO station_core::rinex: [rinex] <sortie> : période … clôturée
   en N ms (rotation ; snapshot …, ecriture …)` par clôture, une ligne `WARN` pour une clôture en
   échec (étape, durée, message) et pour toute autre erreur de la sortie (tic, tampon,
   inventaire), sur la sortie d'erreur comme les autres lignes du moteur des chaînes (pas encore
   dans `/api/logs` : `st_rinex_set_logger` permet de les y brancher). Rien de ce qui est comparé à
   l'oracle ne change : `st_rinex_apply_report` et l'état de la sortie restent ceux du Rust
   (`srx_run` 25 scénarios, 0 écart), `st_pipeline_json` aussi ; les champs sont ajoutés par
   `st_shared_snapshot` (rappel `st_shared_set_extra`, posé par le moteur des chaînes). Les
   variantes `st_rinex_write_closed_timed` et `st_rinex_recover_one_held_timed` de la tranche 1
   ont les mêmes effets (les fonctions comparées appellent les mêmes corps avec un chronomètre
   nul). Le journal des états (`/api/journal/etats`) n'inscrit pas d'erreur de sortie : rien n'y
   change. Contrôles C `c_cloture` (`tests/c_rinex.c`, horloge monotone à pas fixe : durées
   exactes, somme des étapes = durée) : clôture réussie sans envoi (snapshot, ecriture,
   publication, nettoyage) et avec envoi, fin du flux (durées bornées par le temps mesuré),
   erreur injectée à chaque étape — `snapshot` (tampon effacé avant la frontière), `ecriture`
   (tampon illisible repris), `publication` (dossier à la place du fichier publié), `envoi`
   (doublure de rclone en échec), `nettoyage` (tampon effacé pendant l'envoi), `occupee`
   (frontière suivante pendant un envoi lent), `reprise` (inventaire impossible) —, dernière
   erreur gardée après la clôture réussie suivante, compteurs, forme JSON, lignes du journal, et
   objet de la sortie inchangé octet pour octet avant la première clôture. Banc des exécutables
   (`station-chaines/banc/chaines.py`) : `closure` et `last_failure` sont vérifiés (membres,
   durées ≥ 0, somme des étapes ≤ durée + 1 ms, issue et étape, formats des heures, message
   `RINEX : …`), comparés à l'attendu du scénario, puis retirés avant la comparaison au Rust ;
   absents de toutes les sorties tant qu'il n'y a rien à montrer, et du Rust toujours ; scénario
   `rinex-reprise` (tampons illisibles de deux heures passées : même état et même `last_error`
   dans les deux Stations, plus la reprise chronométrée et la dernière erreur côté C).

### Défauts trouvés dans le Rust (décrits, non corrigés)

1. `rinex::run` avec `keep_days = 0` : au changement de jour, la purge (`output::purge`, faite dans
   la boucle juste après le lancement de la publication) supprime le dossier du jour qui vient de se
   fermer **pendant** que sa publication tourne : selon l'ordre des fils, la publication échoue
   (« No such file or directory ») ou le dossier survit. Observé par le banc (2 scénarios sur 32,
   résultat différent d'une exécution à l'autre) ; `keep_days = 0` est donc exclu des scénarios.
   La même course a lieu dès que le jour fermé est plus vieux que `keep_days` : le scénario
   journalier lancé moins de 30 min après minuit UTC ferme le jour d'avant-hier, que `keep_days = 1`
   purge pendant sa publication (2 écarts de `srx_run` dans l'export de la Station du 19/12/2026 à
   00:25 UTC, reproduits sur `main` avec une horloge fixée par libfaketime) ; ce scénario garde
   donc alors au moins 2 jours.
   `keep_days` n'est borné nulle part dans `config.rs`. **Corrigé dans la Station C** (écart voulu 4
   ci-dessus : purge différée après la clôture) ; le Rust reste tel quel.
2. `output::purge` calcule `now - chrono::Duration::days(keep_days)` sans contrôle : au-delà
   d'environ 96 millions de jours, chrono **panique** (« `DateTime - TimeDelta` overflowed ») et la
   tâche de sortie s'arrête au premier changement de période.
3. `rinex::run` s'abonne au canal de la chaîne dans la tâche (`tx.subscribe()` à sa première
   exécution) : les trames émises entre le lancement de la tâche et son premier tour sont perdues
   sans être comptées dans `lagged_frames` (observé : le banc attend l'abonnement avant d'envoyer).
4. `rinex::run` : si une même trame complète deux époques de périodes différentes après la période
   courante, seule la dernière clé est retenue (`new_key`) ; la période intermédiaire n'a ni tampon
   ni fichier (lu dans le code, non observé par le banc).

### Reste (non porté), exactement

| Partie | État |
|---|---|
| branchement de la tâche RINEX et des boucles dans l'exécutable C (moteur des chaînes, `raw_tx`, état partagé) | fait (branche `travail/station-chaines`, voir « moteur des chaînes ») |
| client du hub complet (TLS, journal des échanges, `post_json`, `get_bytes`) | port de `hub.rs` (autre sous-agent) ; `st_ijournal_declare` prend tout client qui tiendra `st_hub_get` et `st_hub_post_idempotent` |
| textes d'erreur de `uuid::Error` | comparés par classe |

## Station C, tranche 2 : moteur des chaînes

Branche `travail/station-chaines` (part de `travail/station-reseau`, fusionne
`travail/station-rinex`). Port C23 sur libevent 2.1 du moteur des chaînes de
`crates/station-core` : `input.rs`, `output.rs`, la boucle `route` et `start_pipeline` de
`lib.rs` (moteur de `pipeline.rs`), `localcaster.rs`, `complete.rs`, `receivers.rs`, `hotplug.rs`
(et la détection de `devices.rs`), le client et la source de
`crates/ntrip`, les routes `/api/flux/*` ; l'exécutable C lance en plus, comme `run` de `lib.rs`,
la tâche RINEX de chaque sortie `rinex`, `sigqual::run` par chaîne, `fluxhist::run` et
`etats::run` (API `st_rinex_task_*`, `st_sigqual_task_*`, `st_fluxhist_task_*`,
`st_etats_task_*` de la branche `travail/station-rinex`). Aucun fichier Rust du dépôt n'est
modifié. Dossier de compilation : `build-station-chaines/` (variable `SCBUILD`), cible Cargo de
l'oracle dans `build-station-chaines/cargo` ; fichiers temporaires sous `/tmp/essai-0/sc-*`.

```
c_port/station-chaines/chaines.mk      cibles (incluses par le Makefile)
c_port/station-chaines/src/            st_route.c (route, Selector, EphSeen, Completer), st_sink.c
                                       (Sink), st_ntrip.c (client, source, TCP), st_lcaster.c,
                                       st_chaines.c (entrées, sorties, caster local, raw_tx),
                                       st_hotplug.c, st_receivers.c
c_port/include/station/                st_route.h, st_ntrip.h, st_lcaster.h, st_chaines.h,
                                       st_hotplug.h, st_receivers.h
c_port/station-chaines/tests/          banc de parité (h_chaines.c) et contrôles C (c_chaines.c)
c_port/station-chaines/banc/chaines.py banc des exécutables Rust et C (faux pairs sur 127.0.0.1)
c_port/station-chaines/fuzz/           cibles libFuzzer et graines versionnées (graines/<cible>/)
c_port/oracle-station-chaines/         oracle Rust (m_route.rs, m_sink.rs, m_rx.rs ; `--jeux`)
```

### Prouver

```sh
cd c_port
make test-station-chaines       # oracle -> corpus -> comparaison, puis le banc des exécutables
make banc-station-chaines       # banc seul (compile au besoin l'exécutable Rust)
make normes-station-chaines     # gcc-14 et clang 18, -std=c23 -Wall -Wextra -Wpedantic -Werror
make asan-station-chaines       # ASan + UBSan, fuites comprises (corpus et banc)
make valgrind-station-chaines   # valgrind : corpus échantillonné et banc (suppression versionnée)
make fuzz-station-chaines       # libFuzzer (clang 18), FUZZ_SECONDS=30 par cible
```

`normes-station`, `asan-station`, `valgrind-station`, `fuzz-station` et `test-station` les
appellent aussi. Le banc a besoin des jeux de `station-chaines-oracle --jeux /tmp/essai-0/sc-jeux`
(variable `ST_JEUX`) ; `SC_SCENARIOS=tcp-rtcm,erreurs` n'en joue qu'une partie.

### Modules portés et cas comparés

**22 000 cas, 0 écart** (gcc-14 et clang 18, ASan + UBSan) ; contrôles propres au C : 9. **Banc des
exécutables : 81 comparaisons, 0 écart** (11 scénarios, dont `rinex-reprise` et les champs propres
au C vérifiés dans chacun ; gcc-14, clang 18, ASan + UBSan, 09/12/2026 ; 53 avant) ; sous valgrind
(relevé d'avant `rinex-reprise` : 720 cas échantillonnés, 8 scénarios du banc sur 10, 46
comparaisons) : 0 écart, aucune erreur ni fuite (le rejeu par pty et la conversion SBF, dix fois
plus lents sous valgrind, en sont exclus).

| Rust | C | Fonctions et cas |
|---|---|---|
| `lib.rs` : `route` (corps des quatre branches du `select!`), `Selector`, `EphSeen`, `closes_epoch`, `is_observation`, `chain_processor` ; `complete.rs` ; `pipeline.rs` (`Processor`) et `sky.rs` appelés par la route | `st_route.h` | `sc_route` 2 500 scénarios : configurations tirées (1 à 4 entrées, secours `chain` sur une autre antenne ou la même, entrée `ephemeris`, complément de constellations, filtre, déclaration), récepteurs simulés (MSM d'époques successives, GLONASS et BeiDou décalés, fins d'époque, 1005, 1033, éphémérides, anciens messages 1002–1012, octets parasites), silences et reprises (bascule, hystérésis, attente de fin d'époque) ; comparés après chaque événement : trames émises, trames brutes offertes aux autres chaînes, échéance du complément ; à la fin : `PipelineStatus` en JSON (serde) ; `sc_complete` 3 000 suites (`own`, `other`, `on_timeout`, `missing`, `added`) |
| `input.rs` : `Sink` (`push`, `convert_raw`) | `st_sink` (`st_route.h`) | `sc_sink` 500 flux de récepteurs simulés (SimWorld : UBX RAWX + SFRBX, SBF MeasEpoch + navigation brute, RTCM natif, mélanges, octets parasites, octet altéré) coupés en morceaux de 1 à 8 192 octets, instants tirés (priorité au RTCM natif 5 s et 2 min, rediffusion chaque minute) : trames rendues et compteurs de l'entrée |
| `hotplug.rs` (`device_key`, `model_hint`, `native_usb`, `classify`, `chain_id`) et `setup::sniff` (comptes) | `st_hotplug.h` | `sc_hotplug` 4 000 cas (noms stables d'adaptateurs et de récepteurs, cibles `ttyACM`, noms déjà pris, flux UBX, SBF, RTCM, NMEA et octets parasites) |
| `receivers.rs` (`ReceiverModel::parse`, `name`, `is_ublox`, `RxPort::parse`, `BaseSetup::validate`, `messages`, `ublox_x20p`, `ublox_raw`, `ublox_uart_baud`, `unicore_um980`, `septentrio_mosaic`, `render`, `sim_ublox`, `sim_unicore`, `sim_septentrio`) | `st_receivers.h` | `sc_receivers` 6 000 cas : noms de modèles et de ports, réglages tirés (valides ou non : cadence, MSM, constellations, position ECEF, levé, périodes, gravure), trames VALSET et lignes ASCII produites, relues par le récepteur simulé intactes puis altérées (trame tronquée, octet changé, charge VALSET coupée au milieu d'une clé, champ remplacé, retiré ou ajouté), rendu lisible |
| `localcaster.rs` : `parse_request`, `authorized`, `sourcetable`, `sourcetable_response` | `st_lcaster.h` | `sc_lcaster` 6 000 cas (en-têtes tirés, espaces Unicode, casse, Basic valide ou non, `;` et fins de ligne dans les noms, position arrondie) |
| `input.rs` (`run`, `follow_chain`, `session` : série, TCP, NTRIP, fichier), `output.rs` (`run`, `ntrip_source`, `session`, `tcp_server`, `serial_out`, `files`, `purge`), `localcaster.rs` (`run`, `serve`, `admit`, `AuthAttempts`), `hotplug.rs` (`run`, `scan_once`, `probe`, `DETECTED`), `devices.rs` (détection), `lib.rs` (`start_pipeline`, `raw_tx`, `InputCtl`), crates/ntrip (`Client::connect`, `read`, `Source::connect`, `send`), `api.rs` (`flux_history`, `flux_report`), `lib.rs` `run` (tâche RINEX, `sigqual::run`, `fluxhist::run`, `etats::run`) | `st_chaines.h`, `st_ntrip.h` | banc (`banc/chaines.py`, 11 scénarios) : tampons RINEX illisibles d'heures passées repris au démarrage (`rinex-reprise`) ; entrée TCP (jeu RTCM époque par époque) vers serveur TCP (plafond de clients), caster local (v1, v2 par blocs, Basic, sourcetable v1 et v2, 404, 401, 400, 503), deux sources NTRIP (v2 par blocs, v1 `SOURCE` sur `ICY 200`, filtre de types), fichiers horaires et tampon RINEX ; entrées NTRIP v2 par blocs (UBX converti), `ICY 200` (SBF converti), fin de flux par bloc nul, réponse inattendue ; erreurs (connexion refusée, 401, sourcetable, fichier absent, port série absent, écoute déjà prise, sortie série absente, sources refusées 409, 401, `ERROR - Bad Password`, refus de connexion) ; rejeu de fichier, entrée et sortie série par pty, secours par une autre chaîne ; `/api/flux/history` et `/api/flux/report` (refus 400 au texte d'axum, forme des réponses) ; détection à chaud (`hotplug::run` : dossier `STATION_SERIAL_BY_ID` de liens vers des pty, u-blox qui émet du RTCM, adaptateur FTDI en NMEA, Septentrio muet, second port d'un récepteur configuré ; `detection` de `/api/devices`, puis ajout automatique : `station.toml` réécrit, copie, `reglages.jsonl`, relance par le code 76). Comparés : octets reçus par chaque pair, réponses du caster local, `pipelines` de `/api/status`, fichiers écrits |

Fonctions privées recopiées dans l'oracle (et dites ici) : `Selector`, `EphSeen`, `closes_epoch`,
`is_observation`, `chain_processor` et le corps de `route` (instant donné, appels synchrones au
lieu des canaux) ; `Sink` d'input.rs (instant donné, sans canal). `Completer`, `Processor`, `Sky`,
`PipelineStatus` et les fonctions de localcaster.rs sont appelés tels quels.

Fuzz (`make fuzz-station-chaines`) : `sc_lcaster` (requête d'un rover au caster local),
`sc_sink` (octets quelconques d'un récepteur), `sc_route` (suite de trames et d'événements de la
route : bascule, complément, éphémérides, secours), `sc_ntrip` (réponse d'un caster NTRIP au
client v2, à la source v1 ou v2, lue sur 127.0.0.1), `sc_hotplug` (octets écoutés sur un port série, noms stables), `sc_receivers` (trame VALSET et lignes ASCII relues par les récepteurs simulés) : aucun plantage (30 s par cible : sc_lcaster 568 738, sc_sink 51 765, sc_route 184 477, sc_ntrip 327 559, sc_hotplug 338 968, sc_receivers 1 012 065 exécutions).

### Ce que compare le banc, et ce qu'il masque

Les deux exécutables tournent l'un après l'autre avec les mêmes ports et les mêmes pairs. Masqués :
clés de l'état en `_ms` (instants), vue du ciel réduite à « vide ou non », position autonome,
latence ; dates des lignes de programme RINEX ; contenu du tampon RINEX laissé à l'arrêt (voir
écart 6). Les chaînes du banc ne déclarent pas de position (sans quoi l'injection des 1005 dépend
de l'heure) ; les rovers se connectent dans un ordre fixé (plafond de clients). Les membres
`closure` et `last_failure` des sorties RINEX, propres au C (écart 10), sont vérifiés, comparés à
l'attendu du scénario (absents partout sauf dans `rinex-reprise`, absents du Rust toujours), puis
retirés.

### Écarts C voulus

1. **Boucle unique** : entrées, route et sorties tournent dans la boucle libevent ; les trames
   d'une entrée vont directement à la route (le canal `mpsc` de 1 024 trames n'existe pas). Les
   canaux `broadcast` (2 048 trames vers les sorties, 512 pour `raw_tx`) sont reproduits : un
   abonné en retard perd les plus anciennes et les compte (`lagged_frames`).
2. **Ordre de rediffusion des éphémérides** (`Sink`) : le Rust parcourt un `HashMap` (ordre au
   hasard d'une exécution à l'autre) ; le C range ces trames par octets (la recopie de l'oracle
   aussi).
3. **Port série** : ouvert comme serialport (lecture et écriture, exclusif, brut 8N1) ; seules
   les vitesses de `termios` (1 200 à 921 600 bauds) sont prises, une autre vitesse est refusée
   (« Invalid argument »).
4. **TLS** (entrées et sources NTRIP `tls = true`) : OpenSSL et le magasin du système, plus l'AC
   privée (rustls et webpki-roots en Rust) ; refus de certificat aux textes de rustls, autres échecs
   décrits par OpenSSL. Non couvert par le banc.
5. **SIGPIPE ignoré** au démarrage, comme la bibliothèque standard de Rust (une écriture sur une
   connexion fermée rend EPIPE).
6. **Arrêt** (SIGTERM) : les sorties RINEX sont abandonnées sans publier (`st_rinex_task_abandon`),
   comme le processus Rust tué ; le tampon de la période reste pour la reprise. Le C écrit ce
   tampon au fil des trames, le Rust à chaque tic (`flush`, 60 s) : après un arrêt brutal le
   tampon Rust peut être plus court.
7. **Détection à chaud** : `settings::begin_write` (verrou des écritures de réglages) n'a pas
   d'équivalent tant que `/api/settings/apply` n'est pas porté : rien d'autre n'écrit
   station.toml en C. La relance (`lifecycle::exit(76, …)`) note la sortie dans
   `etat-programme.json`, arrête la boucle et rend 76 après avoir tout libéré (le Rust sort
   aussitôt).
8. **Avertissements** : textes des `tracing::warn!` portés envoyés aux rapports du hub
   (`st_hub_report`) avec la cible Rust (`station_core::input`, `::output`, `::localcaster`, `::hotplug`,
   `station_core` pour la bascule) ; les journaux `info` vont sur la sortie d'erreur.
9. **Récepteur u-blox simulé** : une trame VALSET qui fait paniquer `sim_ublox` (voir « Défauts »,
   n° 3) est refusée par le C (code -2) ; le corpus compare ce refus à la panique (« P »).
10. **Durées des clôtures RINEX et dernière erreur** (09/12/2026) : chaque sortie RINEX de
   `/api/status` reçoit `closure` et `last_failure` dès qu'il y a quelque chose à montrer (voir
   « Station C, tranche 2 », écart voulu 8) ; le moteur des chaînes les ajoute par
   `st_shared_set_extra`, le nom de la sortie sert au journal des clôtures. Banc : scénario
   `rinex-reprise` (deux tampons illisibles d'heures passées, repris et refusés par les deux
   Stations : même état, même `last_error` ; côté C, deux reprises chronométrées en échec à
   l'étape `ecriture` et la dernière erreur).

### Défauts trouvés dans le Rust (décrits, non corrigés)

1. **Mineur** — `crates/station-core/src/input.rs:135` (`Sink::convert_raw`) rediffuse chaque
   minute les éphémérides connues dans l'ordre de `NavDecoder::ephemerides`, qui parcourt un
   `HashMap` (`crates/gnss-engine/src/ubx.rs:1209`) : l'ordre des trames sortantes change d'une
   exécution à l'autre pour un même flux (sans effet pour un rover, gênant pour comparer des
   archives). Reproduire : `sc_sink` de l'oracle sans le tri ajouté dans `m_sink.rs` (deux
   exécutions de l'oracle donnent deux corpus différents), ou rejouer deux fois `ubx.bin` des jeux
   (`station-chaines-oracle --jeux`) dans une entrée TCP et comparer les sorties.
2. **Perte de données** — `crates/station-core/src/rinex.rs:1038` : le tampon de la période RINEX
   en cours est un `BufWriter` vidé seulement au tic (`rinex.rs:1076`, 60 s en horaire, 1 h en
   quotidien) ou quand ses 8 Kio sont pleins ; ce tampon sert à la reprise après un arrêt, mais un
   arrêt brutal (coupure, SIGKILL, OOM, SIGTERM du service) perd ce qui n'est pas encore écrit.
   Reproduire : banc `tcp-rtcm` (sortie `rinex`) : après SIGTERM, `.spool-*.rtcm` fait 0 octet en
   Rust (4 888 octets en C) ; masqué dans la comparaison (écart 6).
3. **Mineur** (essais seulement) — `crates/station-core/src/receivers.rs:570` lit `p[0]` et `p[1]`
   d'une charge VALSET sans en vérifier la longueur, et `receivers.rs:578` prend `p[i..i + 4]` sans
   vérifier qu'il reste quatre octets : une trame VALSET bien formée (somme juste) à charge vide,
   d'un octet, ou coupée au milieu d'une clé fait **paniquer** `sim_ublox` (appelée seulement par
   les essais de `apply.rs`). Reproduire : `sc_receivers` de l'oracle, cas « charge VALSET coupée »
   (sortie « P ») ; ou `sim_ublox(&[vec![0xB5, 0x62, 0x06, 0x8A, 0, 0, 0x90, 0xB6]], RxPort::Uart1)`.
   Le C rend une erreur (écart 9).

### Reste (non porté), exactement

| Partie | État |
|---|---|
| `setup.rs` (assistant), `maintenance.rs`, `apply.rs` et `ubxcfg.rs` (envoi des profils au récepteur) | hors de cette tranche (pour plus tard) |
| maintenance du récepteur (`InputCtl::pause`/`resume` portés, non branchés : `maintenance.rs` à porter) | API prête (`st_chaines_input_pause`, `_resume`, `_paused`) |
| `st_ijournal_declare` sur le vrai client du hub (`st_hub_run.c`) | fait (branche `travail/station-appairage` : `st_hub_call`, petit client en clair retiré) |
| TLS des entrées et sources NTRIP dans le banc (AC du banc, certificat d'une autre AC) | non couvert |

## Station C, tranche 2, point 6 : pilier, system, backup, agents, diag

Branche `travail/station-diag` (partie de `travail/station-rinex`). Port C23 de
`crates/station-core/src/pilier.rs`, `system.rs`, `backup.rs`, `agents.rs` (+ `agents/*`),
`diag.rs` (+ `diag/*`) et `crates/storage_inventory.rs`, avec leurs routes HTTP. Aucun fichier
Rust du dépôt n'est modifié. Dossier de compilation : `build-station5/` (variable `SDBUILD`) ;
cible Cargo de l'oracle et de l'exécutable Rust du banc : `/tmp/essai-0/station5-target`
(variable `SDCARGO`) ; fichiers temporaires sous `/tmp/essai-0/sd-*`.

```
c_port/station-diag/diag.mk        cibles (incluses par le Makefile)
c_port/station-diag/src/           st_*.c (objets ajoutés à libstation_reseau.a, sans toucher reseau.mk)
c_port/include/station/            st_pilier.h, st_sd.h (état et tâches tenus avec l'API), …
c_port/station-diag/tests/         banc de parité (h_*.c) et contrôles C (c_diag.c)
c_port/station-diag/banc/diag.py   banc HTTP Rust/C (réponses et fichiers)
c_port/station-diag/fuzz/          cibles libFuzzer et graines versionnées (graines/<cible>/)
c_port/oracle-station-diag/        oracle Rust (m_*.rs)
```

### Prouver

```sh
cd c_port
make test-station-diag        # oracle -> corpus -> comparaison, puis le banc HTTP
make banc-station-diag        # banc HTTP seul (compile au besoin l'exécutable Rust)
make normes-station-diag      # gcc-14 et clang 18, -std=c23 -Wall -Wextra -Wpedantic -Werror
make asan-station-diag        # ASan + UBSan, fuites comprises (corpus et banc)
make valgrind-station-diag    # valgrind : corpus échantillonné et banc
make fuzz-station-diag        # libFuzzer (clang 18), FUZZ_SECONDS=30 par cible
```

`normes-station`, `asan-station`, `valgrind-station`, `fuzz-station` et `test-station` les
appellent aussi.

### Modules portés et cas comparés

| Rust | C | Fonctions et cas |
|---|---|---|
| `pilier.rs` | `st_pilier.h`, `st_sd.h` | `window_ms` 16 ; boucle de `run` (après chaque `recv`), `status`, `conditions` : `sd_pilier` 24 scénarios (deux mondes SimWorld qui partagent leurs satellites, MSM7 et éphémérides, 1005 de la référence, trames tronquées, octets parasites, époques perdues, décalage d'un flux, mouvement brusque `Motion::Step`, position déclarée décalée, fenêtre de 10 à 120 s, autre chaîne déjà suivie ; état et conditions comparés 13 fois par scénario) ; route `GET /api/pilier` : banc (chaîne suivie, chaîne suspendue, fenêtres lues de l'environnement) |
| `system.rs` (journal) | `st_system.h` | `LogLayer::on_event` (entrée gardée, masquage `system::redact`, 2 000 au plus), `logs` (niveau minimal, recherche en minuscules), `logs_text` : `sd_logs` 60 suites (jusqu'à 2 300 événements, textes grecs, ligatures, titres, codes `ABCDE-FGHJK`) ; `str::to_lowercase` complet (sigma final) : `sd_lower` 4 000 |
| `system.rs` (machine) | `st_system.h` | `request_power` 9, `watchdog_info` 12 (NOTIFY_SOCKET, WATCHDOG_USEC), `sd_notify` 8 (datagramme reçu sur un socket nommé ou abstrait), `info` 40 (dossier `bin/` simulé : versions, liens `current`/`previous`, fichiers, `history` ; superviseur ; dates hors du domaine de chrono) |
| `storage_inventory.rs` (`collect`, `kind`, `unescape`, `smart_health`) | `st_storage.h` | `sd_storage` 80 arborescences `/sys/block` simulées (types SD, MMC, rotatifs, nvme, tailles hors bornes, partitions, montages échappés, `mountinfo` illisible, liens symboliques et boucles, chemin absent ; capacités `statvfs` masquées), `sd_smart` 400 |
| `storage_control.rs` (`Command::body`, `safe_reply`), `local_control.rs` | `st_storage.h` | `sd_storage_cmd` 15, `sd_storage_reply` 17 ; client du contrôleur (socket Unix privé, droits, pair, ligne unique, 4 Kio) : banc |
| axum `Json<ActionOnly>`, `Json<StorageAction>` (structure imbriquée, `deny_unknown_fields`, `IgnoredAny`, `Option<bool>`) | `st_serde.h` (étendu) | `sd_serde_action` 3 000, `sd_serde_storage` 9 000 (corps valides et altérés : refus 400/422 au caractère près, chemin `request.x`, `request.?`, `request[0]`) |
| `backup.rs` (`slug`, `ours`, `recipients`, `collect`, `write_archive`, `open_archive`, `list`, `restore`, `keygen`, `run_once`, `run`, `status_json`) et le format age 0.12 (X25519, en-tête, MAC, STREAM, strophe « grease ») | `st_backup.h`, `st_age.h` | `sd_bk_slug` 312, `sd_bk_ours` 200, `sd_bk_recipients` 12 ; `sd_bk_archive` 40 arborescences (dates et droits fixés, liens, gros fichiers, dossiers cachés et profonds, noms longs GNU, dossier d'état séparé, plus de 64 Mio) : liste retenue, archive Rust déchiffrée par le C (même tar au bit près), tar refait par le C à la même date (identique), archive du C relue, `list` et `restore` d'archives intactes, tronquées, altérées, d'une autre clé, d'un fichier de clé invalide ou absent ; `sd_bk_run` 30 `run_once` avec la doublure de rclone (copie locale, dépôt, conservation, échecs de copie, de liste, de suppression, dossier impossible, destinataire refusé : état, journal, dossiers, commandes rclone) ; banc : boucle de la station (`STATION_BACKUP_DELAY_S`), `/api/status` (`backup`), `backups.jsonl`, archive du C déchiffrée et restaurée par le crate age (oracle `dechiffrer`, `lister`) |
| `agents.rs`, `agents/coordinate.rs`, `agents/observation.rs` | `st_agents.h`, `st_sd.h` | `family_of` et `notified` 29, `band_name`/`sys_name` 16, `sidereal` 2 000 (instants extrêmes), `SlotBank` 200 suites (jusqu'à 900 relevés : créneaux, créneau en cours, `expected`, `ready_ratio`), `Window` 500 (moyenne, médiane, pente et R², étendue), `cn0_by_band` 300, `out_kind_host` 12, `Learned` relu et réécrit 49 (objets et tableaux serde, champs en double, nombres hors bornes) ; `Engine::step` : `sd_ag_engine` 48 scénarios (≈ 42 000 pas de 30 s, dont deux de 9 000 pas sur trois jours sidéraux pour l'apprentissage du ciel ; entrées qui tombent, décrochent ou restent débranchées, satellites et constellations qui disparaissent, C/N0 d'une bande ou de toutes, antenne commune d'un groupe, latence, casters refusés ou injoignables, sorties locales, envois, chaleur, disque et mémoire en hausse, alimentation, horloge, position fixe et autonome, verdict du hub, contexte du réseau) : constats, diagnostics levés et événements comparés tous les 10 pas et à chaque événement, puis `learning`, mémoire, `report_json` et `telemetry_summary` ; `sd_ag_report0` ; route `GET /api/agents` : banc (pas d'une seconde, mémoire `agents.json` vierge, apprise, illisible, en tableau ; mémoire non réécrite avant 10 min) |
| `diag/kernel.rs` | `st_diag.h` | `classify`, `usb_port` avec `line_level`, `strip_ansi` et `journal_denied` : `sd_dg_kline` 3 000 lignes tirées (USB, disques, alimentation, chaleur, mémoire, séries, codes ANSI, majuscules) ; `parse_journal_json` + `summarize` + `relevant` : `sd_dg_kjournal` 400 sorties (JSON abîmé, messages binaires, champs en double, horodatages hors bornes) ; `parse_dmesg` : `sd_dg_kdmesg` 900 (horodatages de chrono au caractère près : `%f`, fuseaux, seconde 60, années signées, espaces Unicode) |
| `diag.rs` (parties pures), `diag/network.rs` | `st_diag.h` | `dur`, `utc` 400 ; `lines_text`, `checks_text` 300 ; `default_route_v4`/`v6`, `parse_wireless`, `nameservers`, `host_port` 60 ; `network::checks` 600 jeux de faits tirés (interfaces, Wi-Fi faible, routes, DNS, essais, sorties, reconnexions, horloge) |
| `diag/host.rs` | `st_diag.h` | `parse_mountinfo` + `readonly_disks` 300 ; `power_check` 400 ; `boot_end`, `note_boot`, `boots_check` 400 ; `Vec<Boot>` relu (serde) 19 ; `fr_label` 6 ; `usb_devices` + `storage_checks` sur 120 arborescences /sys simulées (appareils, interfaces, pilotes, disques rattachés, inventaires abîmés) |
| `diag/receiver.rs` | `st_diag.h` | `Track::observe` et `evaluate` : `sd_dg_rx` 120 chaînes simulées pas à pas (≈ 14 000 pas : coupures, reprises, reconnexions, redémarrages du récepteur, sauts de latence, CRC et octets écartés, constellations qui disparaissent, messages MSM/éphémérides/1005, ciel et C/N0, antenne, journaux USB du noyau, sauts d'heure, constats des agents repris) ; `serial_device` 7, `msm_sys`/`eph_sys` 240 |
| routes `GET /api/diagnostics`, `/api/diagnostics/logs`, `/logs.txt`, `/report.txt`, `diag-demarrages.json` | `st_diag_run.h`, `st_api.c` | banc : bilan (récepteurs, réseau avec un caster local joignable et un port fermé, micro-ordinateur, accès au journal), journaux station/service/noyau (sources, niveaux, recherche, nombres hors bornes, paramètres en double), texte téléchargé, rapport pour le support, fichier des démarrages |
| routes `GET /api/system`, `/api/system/logs`, `/api/system/logs.txt`, `POST /api/system/restart`, `/api/system/power`, `/api/system/storage` | `st_api.c`, `st_sd.h` | banc : informations (dernier redémarrage, mises à jour par le hub, maintenance, disques avec SMART), journaux filtrés, relance (code 76, `etat-programme.json`, journal), alimentation refusée, contrôleur de stockage simulé (réponses coupées, doubles, trop grosses, en morceaux ; requêtes reçues comparées), `sd_notify` (READY, WATCHDOG, STATUS) |

Fonctions privées recopiées dans l'oracle : `pilier::status`, `conditions` et le corps de la
boucle de `run` (l'état est un `static` privé, l'heure est `now_ms()`) ; l'entrée gardée par
`LogLayer::on_event` (heure donnée) ; `storage_inventory::smart_health` ; les structures
`ActionOnly` et `StorageAction` d'api.rs ; `agents::load` (lecture de `Learned`) ;
`diag::journal_denied` et `diag::checks_text`. Le moteur
des agents (`Engine`, `Window`, `SlotBank`, `coordinate`, `cn0_by_band`, `out_kind_host`) et
`report_json` / `telemetry_summary` (rapport posé dans `REPORT`) sont appelés tels quels. `Track`, `Feeder`, `NavStore`, `Baseline`,
`system::logs`, `logs_text`, `request_power`, `info`, `watchdog_info`, `sd_notify`,
`storage_inventory::collect`, `storage_control::Command`, `body`, `safe_reply` sont appelés tels
quels.

Ce que le banc masque (forme vérifiée) : `pid`, chemin de l'exécutable, durée de marche, heure
de démarrage et dossiers propres au banc dans `/api/system` ; capacités des volumes (`statvfs`,
elles bougent d'un instant à l'autre) ; heure des événements du journal ; dates de
`etat-programme.json`. Les datagrammes `EXIT_STATUS=…` que les outils systemd lancés par la
station (journalctl, systemd 254 et plus) envoient sur NOTIFY_SOCKET sont comptés à part tant
que le diagnostic n'est pas branché. Agents : horodatages (`at_utc`, `since_utc` des
diagnostics, instants des événements) et nombre de pas. Diagnostic : instants (`at_ms`,
`since_ms`, démarrages), durées des essais (`dns_ms`, `tcp_ms`), durée de marche, et les mesures
de la machine relevées par chacun des deux processus (mémoire, température, place, charge) ; les
chaînes du banc du diagnostic sont suspendues (moteur des entrées non porté). Les deux
exécutables trouvent un caster local joignable : aucun n'essaie de serveur public.

### Écarts C voulus

1. **pilier** : `conditions` rend les conditions triées par clé (le Rust suit l'ordre d'une
   `HashMap`, qui change d'un lancement à l'autre ; l'oracle compare trié). Les trames brutes des
   chaînes arrivent par `st_sd_pilier_frame` (interface pour le moteur des chaînes, non porté) :
   sans lui, une chaîne suivie reste « en attente des deux flux », comme le Rust sans données.
   Les conditions du contrôle de position entrent dans la surveillance par `st_mon_tick`
   (paramètre `extra` ajouté), à la place où le Rust les met.
2. **Journal de la page** : le C garde les événements que ses modules écrivent par `st_log`
   (même cible et même texte que le `tracing` du Rust) ; les modules non portés n'en écrivent
   pas. Le filtre est un sous-ensemble d'`EnvFilter` (RUST_LOG : niveau seul, `cible=niveau`,
   cible seule ; défaut « info » si absent ou illisible). Un message C ne contient jamais d'octet
   nul.
3. **Commandes et contrôleur local** : `smartctl` (8 s en tout, 2 s par disque) et le contrôleur
   de stockage (30 s) sont attendus dans la boucle libevent (fork + execvp, `poll`) ; le Rust les
   attend dans une tâche. La réponse HTTP est la même.
4. **Relance** (`POST /api/system/restart`) : après 2 s, la cause est notée dans
   `etat-programme.json` et la boucle s'arrête ; le programme rend 76 après avoir tout libéré
   (le Rust appelle `std::process::exit`). `lifecycle::view()` est gardé par l'exécutable
   (`st_sd_keep_last_restart`).
5. **`str::to_lowercase`** : la règle du sigma final s'appuie sur une table des classes
   `Case_Ignorable` / `Cased` engendrée depuis la bibliothèque standard de Rust par l'oracle
   (`station-diag-oracle tables-casse` → `st_casse_tables.h`).
6. **`qr_svg`** (QR code d'une adresse `otpauth://`) : non porté ; la Station ne l'appelle pas
   (seuls ses essais le font ; le hub a le sien).
7. **Sauvegarde** : l'archive est construite en mémoire (64 Mio de fichiers au plus, comme le
   Rust le borne) puis écrite d'un coup ; la compression est celle de zlib (niveau par défaut,
   comme flate2) : les octets compressés diffèrent, le tar en clair est le même au bit près. La
   lecture d'une archive (`list`, `restore`) est bornée à 256 Mio décompressés (**écart voulu :
   sécurité**, bombe gzip ; le Rust lit sans borne). `restore` ne déballe que fichiers, dossiers
   et noms longs GNU : une autre entrée (lien, périphérique, extension pax) est refusée avec un
   message (le Rust déballe les liens). Les erreurs de lecture d'un en-tête ou d'un flux abîmés
   sont comparées par classe (textes de nom, flate2 et tar non reproduits) ; celles de clé, de
   mauvaise clé, de dossier non vide et de manifeste au caractère près. L'archive est écrite
   dans la boucle libevent (le Rust : `spawn_blocking`) ; rclone tourne à part (st_rclone).
8. **Agents** : la tâche tourne sur la boucle libevent (premier pas après `min(pas, 12)` s, puis
   tous les `STATION_AGENTS_STEP_S`, mémoire gardée toutes les 10 min comme le Rust). Les chaînes
   sont lues dans l'état partagé du C, dont les entrées restent dans leur état de départ tant
   que le moteur des chaînes n'est pas porté. Le lien vers le hub (hub.rs, autre sous-agent)
   n'étant pas porté, une station avec `[hub]` est vue « configurée, pas reliée », sans contexte
   du réseau ni verdict de position (comme un hub pas encore joint). `Window::median_between`
   avec `min_n = 0` sur une fenêtre vide rend « aucune » (le Rust panique ; le moteur ne
   l'appelle jamais ainsi).
9. **Diagnostic** : les lectures du système d'un bilan (journalctl, dmesg, essais TCP, /sys,
   /proc, inventaire des disques) tournent dans un fil POSIX, le reste du bilan sur la boucle
   libevent quand le fil a fini (le Rust : tâche tokio, `spawn_blocking` pour l'inventaire) ; un
   pas qui tombe pendant un bilan est sauté, comme `interval` en mode Delay. Les constats des
   agents sont lus en fin de bilan (le Rust : au début, avant les essais). La résolution d'un nom
   est attendue 5 s au plus dans un fil détaché. `journalctl` et `dmesg` des routes de journaux et
   du rapport sont attendus sur place (10 s au plus), comme écart 3. Le C lit l'adresse des
   interfaces par `getifaddrs` et l'écrit comme `Ipv6Addr` de Rust (RFC 5952, `::ffff:a.b.c.d`).
   La surveillance écrit ses alertes dans le journal de la page par `st_log` (`tracing` du Rust)
   ; avant, elle les écrivait seulement sur la sortie d'erreur.
10. **Extracteur `Json<T>`** (st_serde.c, tranche 2) : étendu aux structures imbriquées, à
   `Option<bool>` et aux champs ignorés ; corrigé au passage pour une structure de deux champs
   refusant un champ inconnu (« expected `a` or `b` », texte de serde) et pour le chemin d'une
   erreur de clé (`?`, non écrit seul). Les 30 000 cas de la tranche 2 restent à 0 écart.

### Défauts trouvés dans le Rust (décrits, non corrigés)

Gravités : sécurité, perte de données, blocage, mineur.

1. **Blocage** — `crates/station-core/src/backup.rs:640` (et `:666`) : `Utc::now() +
   chrono::Duration::from_std(wait)` panique quand la date sort du domaine de chrono (an
   262143) : `STATION_BACKUP_DELAY_S=10000000000000` (10¹³ s, accepté par `parse::<u64>`) fait
   mourir la tâche des sauvegardes dès son départ ; la station continue sans sauvegarde, sans
   message dans la page (le panic n'est vu que sur la sortie d'erreur). Reproduire : lancer
   l'exécutable Rust avec cette variable et une section `[backup]` (scénario `sauvegarde` du banc,
   variable changée) puis lire `/api/status` : `backup.next_utc` reste absent. Le C ne panique pas
   (prochaine date non écrite, minuteur plafonné à 100 ans).
2. **Mineur** (sécurité faible) — `crates/station-core/src/backup.rs:376-377` : `restore` lit et
   hache `to.join(rel)` pour chaque chemin du manifeste sans vérifier qu'il reste sous `to` ; un
   manifeste qui nomme `/etc/shadow` ou `../x` fait lire un fichier hors du dossier restauré et
   l'erreur rendue (« … absent » ou « SHA-256 différent ») dit s'il existe. Il faut une archive
   chiffrée pour la clé du propriétaire : rien n'est écrit hors de `to`. Reproduire : archive
   dont le `MANIFEST.json` porte `{"path":"/etc/hostname","sha256":"00"}` puis
   `station-diag-oracle dechiffrer <archive> <clé> <dossier>` (oracle). Le C fait de même (écart
   non voulu : comportement gardé, rien n'est écrit).
3. **Mineur** — `crates/station-core/src/diag/kernel.rs:240` : `parse_from_str(ts,
   "%Y-%m-%dT%H:%M:%S,%f%:z")` lit `%f` comme un nombre entier de nanosecondes (chrono 0.4) ;
   `dmesg --time-format iso` écrit des microsecondes (`,123456`) : les millisecondes des lignes du
   noyau lues par dmesg sont toujours perdues (123456 ns = 0 ms). Reproduire : cas `sd_dg_kdmesg`
   de l'oracle (ligne `2026-11-11T10:00:00,123456+01:00` → `at_ms` se terminant par 000).
4. **Mineur** — `crates/station-core/src/agents.rs:395` : `Window::median_between(a, b, 0)` sur
   une fenêtre vide indexe `v[0]` et panique. Le moteur ne l'appelle jamais avec `min_n = 0`.
   Reproduire : `Window::default().median_between(0, 1, 0)` (l'oracle évite ce cas, voir
   `m_agents.rs`). Le C rend « aucune ».
5. **Mineur** — `crates/storage_inventory.rs:191` : le pourcentage occupé d'un volume (et donc
   son alerte à 90/95 %) compte la réserve de root comme occupée (`f_bavail`), alors que la
   surveillance (`monitor.rs:256`) suit `df` (utilisé / (utilisé + disponible)) : sur ce banc, un
   même disque est « 86 % » dans la surveillance et « 95,6 %, critique » dans l'inventaire.
   Reproduire : `/api/system` (champ `storage`) et `/api/monitor` sur la même machine.
6. **Mineur** — `crates/station-core/src/pilier.rs:65` : `conditions()` parcourt une `HashMap`,
   donc l'ordre des conditions du contrôle de position change d'un lancement à l'autre (écart 1 :
   le C les trie).
7. **Remarque** (réseau) — `crates/station-core/src/diag.rs:551-556` : quand aucun caster
   configuré ne répond (ou qu'aucun n'est configuré), le diagnostic ouvre toutes les 60 s une
   connexion TCP vers 1.1.1.1:443 et 9.9.9.9:443 ; c'est voulu par le Rust (porté tel quel), mais
   un banc ou une station hors ligne y tente des sorties. Le banc déclare un caster local
   joignable pour qu'aucun des deux exécutables n'essaie ces serveurs (les bancs précédents de ce
   point, sans caster, laissaient l'exécutable Rust tenter ces deux connexions ; leur sortie
   effective par le bac à sable n'a pas été vérifiée).

### Reste (non porté), exactement

- `GET /api/system/os` (mises à jour du système, `osupdate.rs`) : reste 501, module de l'autre
  sous-agent.
- Lien vers le hub (`hub.rs`, autre sous-agent) : les agents voient une station avec `[hub]`
  « configurée, pas reliée », sans contexte du réseau ni verdict ; le diagnostic n'a pas les
  échanges du hub.
- Moteur des entrées et sorties (autre sous-agent) : les chaînes restent dans leur état de départ
  ; les lignes des récepteurs et des sorties du diagnostic et les agents n'ont donc pas de vraies
  données en marche (leur logique est comparée sur corpus). `st_sd_pilier_frame` attend ses
  trames.
- Les arborescences /sys simulées du corpus du diagnostic sont gardées sous
  `/tmp/essai-0/sd-oracle-diag/` (le banc C les relit) ; `make corpus-station-diag` les refait.


## Station C, tranche 2, points 4 et 5 : mise en route, maintenance, mises à jour (en partie)

Branche `travail/station-miseenroute` (part de `travail/station-chaines`, fusionne
`travail/station-diag`). Port C23 de `crates/station-core/src/rxlogin.rs`, `rtkbase.rs`, des
parties de `setup.rs` servies par la station en service (code de mise en route, moyenne de
position `Accum`), de `maintenance.rs` (ouverture, prolongation, fermeture, chien de garde,
pause et reprise de l'entrée par `st_chaines_input_pause`/`_resume`) et d'`osupdate.rs`
(`GET`/`POST /api/system/os`), avec une réponse HTTP différée générique dans `st_api.c`
(`st_resp.later`, `st_later_reply`) et une commande lancée en tâche de fond sur libevent
(`sm_proc.c`). Aucun fichier Rust du dépôt n'est modifié. Dossier de compilation :
`build-station8/` (variable `SMBUILD`) ; cible Cargo de l'oracle et de l'exécutable Rust du banc :
`/tmp/essai-0/station8-target` (variable `SMCARGO`) ; fichiers temporaires sous
`/tmp/essai-0/sm-*`.

```
c_port/station-miseenroute/miseenroute.mk   cibles (incluses par le Makefile)
c_port/station-miseenroute/src/             st_rxlogin.c, st_rtkbase.c, st_setup.c, st_maint.c,
                                            st_osupdate.c, sm_proc.c, sm_util.c (objets ajoutés à
                                            libstation_reseau.a, sans toucher reseau.mk)
c_port/include/station/                     st_rxlogin.h, st_rtkbase.h, st_setup.h, st_maint.h,
                                            st_osupdate.h
c_port/station-miseenroute/tests/           banc de parité (h_*.c) et contrôles C (c_sm.c)
c_port/station-miseenroute/banc/            miseenroute.py (banc HTTP Rust/C : réponses, journal,
                                            fichiers, appels du faux apt-get), sans-reseau
c_port/station-miseenroute/fuzz/            cibles libFuzzer et graines versionnées
c_port/oracle-station-miseenroute/          oracle Rust (m_*.rs)
```

### Prouver

```sh
cd c_port
make test-station-miseenroute       # oracle -> corpus -> comparaison, puis le banc HTTP
make banc-station-miseenroute       # banc HTTP seul (compile au besoin l'exécutable Rust)
make normes-station-miseenroute     # gcc-14 et clang 18, -std=c23 -Wall -Wextra -Wpedantic -Werror
make asan-station-miseenroute       # ASan + UBSan, fuites comprises (corpus et banc)
make valgrind-station-miseenroute   # valgrind : corpus échantillonné et banc
make fuzz-station-miseenroute       # libFuzzer (clang 18), FUZZ_SECONDS=30 par cible
```

`normes-station`, `asan-station`, `valgrind-station`, `fuzz-station` et `test-station` les
appellent aussi.

**Aucune connexion extérieure.** Le banc tourne dans un espace de noms réseau sans sortie :
`unshare -rn python3 -I station-miseenroute/banc/sans-reseau …` (la machine n'a pas `ip` : le
script allume `lo` par ioctl, vérifie que 1.1.1.1:443 est injoignable, puis lance le banc). Le
diagnostic de la station (`diag.rs:551-556`, porté en C) n'atteint donc jamais 1.1.1.1 ni
9.9.9.9. Le seul programme système appelé (`apt-get -s`) est un faux script du banc, seul dans le
`PATH` des deux exécutables.

### Modules portés et cas comparés

| Rust | C | Fonctions et cas |
|---|---|---|
| `rxlogin.rs` | `st_rxlogin.h` | `new` + `command_line`, `label`, `file_text`, `mask` 3 000 ; `parse` et `from_command_file` 4 000 ; `login_reply` 3 000 ; `load` et `save` sur vrai dossier (absent, fichier et mode, dossier, lien cassé, UTF-8 invalide, `secrets` occupé par un fichier ; mode du fichier et du dossier, relecture) 400 |
| `rtkbase.rs` | `st_rtkbase.h` | `Enabled::parse` 3 000 ; `parse_settings` + `import` (base simple, fork à plusieurs récepteurs, options, valeurs bancales ; TOML, secrets, avertissements, blocages, erreurs) 6 000 |
| `setup.rs` (`Accum`, `mean_std`) | `st_setup.h` | 3 000 (ECEF de la Terre et quelconques ; écarts types ENU) ; `new_setup_code`, `normalize_code` : contrôles C et banc |
| `maintenance.rs`, `setup::Maintenance` (code, port imposé, essais faux) | `st_maint.h`, `st_api.c` | banc : `GET /api/maintenance` (+ HEAD, 405), `POST /api/maintenance/open` (connexion, Origin, Content-Type, JSON invalides, chaîne inconnue, entrée hors liste, entrée NTRIP, chaîne suspendue, entrée choisie, entrée d'éphémérides, deuxième ouverture), `/extend` et `/close` (jetons faux, vides, de mauvais type ; jeton en minuscules et espaces), état ouvert, journal de la page Système (lignes `station_core::maintenance`) |
| `osupdate.rs` | `st_osupdate.h`, `st_api.c` | `parse` 4 000 (JSON de `Progress`) ; `parse_simulation` 2 000 ; `newer_kernel` 2 000 ; banc : `GET /api/system/os` (service absent ou présent, état `done`/`running`/`failed`, interrompu, journal masqué et tronqué, simulation réussie, en échec, apt absent ; résultat gardé : un seul appel d'apt), `POST /api/system/os` (connexion, action inconnue, service absent, déjà en cours, demande déjà déposée ; fichier `os/request` comparé) |

Total : 30 400 cas de corpus, 344 comparaisons au banc.

### Écarts voulus

1. **Sécurité** — `rxlogin::save` (rxlogin.rs:139-145) ouvre `secrets/.septentrio-login.tmp` avec
   `create + truncate` : un lien symbolique posé à ce nom est suivi (le mot de passe est écrit
   ailleurs), et un reste plus ouvert que 0600 garde son mode (le fichier final devient lisible
   par d'autres comptes, puis `load` le refuse). Le C retire le reste et crée le fichier neuf
   (`O_EXCL | O_NOFOLLOW`, 0600). Le corpus ne contient pas ce cas (l'oracle le noterait « S »).
2. `POST /api/maintenance/open` : le Rust attend 500 ms avant de répondre, le temps que la tâche
   abandonnée referme le port ; le C arrête l'entrée aussitôt (`st_chaines_input_pause` referme
   le port avant la réponse). Réponses identiques ; seule la durée diffère.

### Défauts trouvés dans le Rust (non corrigés)

1. **Sécurité (mineur)** — `rxlogin.rs:139-145` : voir l'écart voulu 1. Reproduire : créer
   `secrets/.septentrio-login.tmp` en lien vers un autre fichier, puis enregistrer l'identifiant
   (`--septentrio-login` ou reprise RTKBase) : le mot de passe est écrit dans la cible du lien.
2. **Mineur** — `rtkbase.rs:497-511` : l'identifiant de chaîne tiré du libellé peut être vide
   (`slug` d'une identité `receiver_stream_Σ` sans libellé ASCII → `id = ""`) ou rester en
   double (une seule reprise par suffixe) ; l'import réussit et écrit un `station.toml` que
   `--check` refusera. 152 des 6 000 imports tirés le montrent (ex. ids `u-blox-zed-f9p` et `""`).

### Reste (non porté), exactement

| Partie | État |
|---|---|
| `/api/setup/detect`, `/api/setup/survey` (POST, GET, DELETE), `/api/setup/receiver/preview`, `/apply`, `/restore` | fait (point 7, suite, `travail/station-cli` : voir « Routes du récepteur de l'assistant ») |
| assistant de mise en route autonome (`setup::run`, `run_add`, `save`, `build_config`, `write_files`, `add_receiver`, `test_caster`, `ports`, `login`) | fait (point 7, `travail/station-cli`) |
| `/api/maintenance/firmware` et `Maint::flash` | 501 : dépend de `receiver_job::flash_local` (`firmware.rs`, `firmware_unicore.rs`) |
| `/api/receiver/webui*` | fait par l'appairage (`webrelay.rs`, `st_webrelay.c`) ; la fusion `travail/station-cli` garde ce port à la place du 501 |
| `update.rs` (dont `update::run` sur le lien hub), `manualupd.rs` (`GET /api/update`, `POST /api/update/upload`), `firmware.rs`, `firmware_unicore.rs`, `receiver_job.rs` (dont `receiver_job::run`) | non commencés ; `st_hub_run.c` rend toujours `not_ported` pour `update::run` et `receiver_job::run` |
| chien de garde de la maintenance (20 min) | porté (minuteur libevent de 5 s), non couvert par le banc (durée) |

### Vérification de la fusion (station-chaines + station-diag)

Le commit de fusion (80a86a68) a été extrait à part et vérifié avec gcc-14 et clang : corpus
chaînes 22 000, diag 27 702, réseau 175 300, rinex 1 076 cas, 0 écart ; bancs chaînes (53),
point 6 (471), API (755), alertes (90), hub (71), 0 écart, dans un espace de noms réseau sans
sortie. Un passage clang du banc des alertes a montré une fois deux lignes du journal des alertes
dans un autre ordre (« test » et « raised » arrivés au même instant) ; deux passages de plus :
0 écart. Ordre dépendant du moment, sans lien avec la fusion. Après les points 4 et 5, les bancs
API, point 6 et chaînes et le corpus réseau repassent à 0 écart avec l'exécutable C complet.

## Station C, tranche 2 : appairage, liaison au hub et routes d'écriture

Branche `travail/station-appairage` (part de `travail/station-chaines`). Port C23 sur libevent 2.1
de `crates/pairing-protocol`, de `pairing.rs` (session ed25519, code d'appairage, `paired_change`,
`resolve`, `discover`), de `webrelay.rs`, des parties pures de `enrollment.rs`, des routes
`/api/pairing/…`, `/api/settings/apply`, `/api/advice/apply`, `/api/correction/apply`,
`/api/receiver/webui…`, de la rotation de la clé du hub à la lecture de `meta`, et d'une API d'appel
générique du hub (`hub::Client`) sur laquelle passe désormais `st_ijournal_declare`. Aucun fichier
Rust du dépôt n'est modifié. Dossier de compilation : `build-station7/` (variable `SABUILD`) ; cible
Cargo de l'oracle : `SAORACLE_DIR`.

```
c_port/station-appairage/appairage.mk           cibles (incluses par le Makefile)
c_port/station-appairage/src/st_appairage.c     protocole, session (partie pure), inscription, empreinte
c_port/station-appairage/src/st_session.c       resolve, discover, Session (réseau)
c_port/station-appairage/src/st_webrelay.c      relais vers l'interface web du récepteur
c_port/station-appairage/src/st_api_apply.inc   routes settings/advice/correction, réponses différées
c_port/station-appairage/src/st_api_pairing.inc routes /api/pairing/… et /api/receiver/webui…
c_port/station-appairage/banc/apply.py          banc HTTP Rust/C (faux hub HTTP, HTTPS, hub d'appairage)
c_port/station-appairage/banc/sans_sortie.py    lanceur sans sortie réseau (unshare -rn, boucle locale)
c_port/oracle-station-appairage/                oracle Rust (m_pairing.rs)
```

Les sources de `station-appairage/src` sont compilées dans la bibliothèque de station-reseau
(l'API les appelle et elles appellent le client du hub) ; les exécutables relisent les
bibliothèques après elle (l'API appelle la déclaration de station-rinex). Les bancs tournent dans
un espace de noms réseau sans sortie (`banc/sans_sortie.py`) : aucune connexion hors de la boucle
locale n'est possible.

### Prouver

```sh
cd c_port
make test-station-appairage      # oracle -> corpus -> comparaison, puis le banc
make normes-station-appairage    # gcc-14 et clang 18, -std=c23 -Werror, corpus et banc
make asan-station-appairage      # ASan + UBSan, fuites comprises (corpus et banc)
make valgrind-station-appairage  # valgrind : 300 cas par fonction, banc sous valgrind
make fuzz-station-appairage      # libFuzzer : sa_code, sa_signe, sa_hub, sa_invitation, sa_routes
```

`normes-station`, `asan-station`, `valgrind-station`, `fuzz-station` et `test-station` les appellent.

### Modules portés et cas comparés

**Oracle : 48 000 cas, 0 écart** ; contrôles propres au C : 351. **Banc des routes : 336
comparaisons, 0 écart.**

| Rust | C | Fonctions et cas |
|---|---|---|
| `pairing-protocol` : `code`, `parse_pub`, `verify_request` | `st_appairage.h` | `sa_code` 6 000, `sa_pub` 2 000, `sa_verify` 3 000 (signatures, en-têtes altérés, fenêtre de 120 s, bornes i64) |
| `Session::request` (message signé, ring) | `st_pair_sign` | `sa_sign` 3 000 (graine donnée : clé publique, signature et message à l'octet) |
| `Session::decision`, fin de `poll_meta`, `check_token`, `check_mountpoint` | `st_pair_decision`, `st_pair_poll_reply` | `sa_decision` 3 000, `sa_poll` 6 000 |
| `explain` | `st_pair_explain` | `sa_explain` 4 000 |
| `proposed_mountpoint`, `config_fingerprint`, `request_extra`, `paired_change` | `st_appairage.h` | `sa_fingerprint`, `sa_extra`, `sa_paired` 4 000 chacun, sur des station.toml tirés |
| `enrollment` : `Invitation`, `identifier`, empreinte canonique, contrôles du reçu `claimed` | `st_invitation_*`, `st_enroll_claim_check` | `sa_invitation` 5 000, `sa_claim` 4 000 |
| `pairing.rs` en réseau (`resolve`, `discover`, `start_with`, `poll_meta`, `cancel`, `confirm`, `remember`) et `/api/pairing/start`, `discover`, `poll`, `cancel`, `restart` | `st_session.c`, `st_api_pairing.inc` | banc : appairage complet (annonce, ouverture, certificat vérifié contre l'AC reçue, révélation, engagement et signatures vérifiés par le faux hub, liaison par `Change::HubPaired`, sortie vers le caster du hub, confirmation, sortie 76), annulation, confirmation refusée puis `restart`, remplacement de liaison, refus (adresse, chaîne, champs, 429, 403, JSON illisible, empreinte, code, jeton, récepteurs inattendus), `discover` |
| `settings::Change::HubPaired`, `HubRotate`, `WritePermit` | `st_settings_rewrite_paired`, `_rotate`, `st_write_permit_*` | banc (appairage) ; `HubRotate` branché à la lecture de `meta` (`st_hub_link_set_rotation`) |
| `api.rs` : `apply_settings`, `apply_advice`, `apply_correction` (`ApplyRequest`, `Applied`, porte d'écriture) | `st_api_apply.inc` | banc : 15 scénarios (nom, refus, sans session, liaison hub, mot de passe, conseils, corrections en HTTP et HTTPS, refus du hub, hub muet) : réponses, requêtes reçues par le faux hub, sortie 76, fichiers et droits |
| `webrelay.rs` et `/api/receiver/webui…` | `st_webrelay.c` | banc : état, refus (adresse publique, port, syntaxe, IPv6, réseau injoignable), fermeture, sans session |
| `hub::Client` (`new`, `call`, `get`, `post_idempotent`) | `st_hub_run.h` : `st_hub_client_new`, `st_hub_client_from_config`, `st_hub_call` | liaison (banc du hub de station-reseau, 71 comparaisons), `st_ijournal_declare` (banc `srx_declare`, 1 076 cas de station-rinex), routes |

Fonctions privées recopiées dans l'oracle : fin de `poll_meta`, `check_token`, `check_mountpoint`,
message signé de `Session::request`/`enrollment::request`, `identifier` et contrôles du reçu
`claimed` de `enrollment::run`.

### Ce que compare le banc, et ce qu'il masque

Statut, type et corps des réponses ; requêtes reçues par le faux hub (octets, en-têtes compris),
ou, pour le hub d'appairage, méthode, chemin, noms des en-têtes, corps et validité de la signature
et de l'engagement ; code de sortie ; fichiers (station.toml, copies, secrets et leurs droits,
reglages.jsonl, advice.jsonl, corrections.jsonl, correction-intents/, hub-derniere-adresse.txt).
Masqués (forme vérifiée) : dates, uuid, suffixes aléatoires des secrets, nom des copies,
`created_ms`, identifiants de session, ports et dossiers, code d'appairage (clé tirée au hasard ;
forme vérifiée, valeur recalculée par le faux hub), clé publique, aléa et engagement.

### Écarts C voulus

1. **Corps refusés d'un champ composé** : un `Change`, un `Patch`, `delta_enu_m`, `pipelines`,
   `minutes` ou un champ inconnu mal formés sont refusés en 422 avec le préfixe d'axum ; le texte de
   serde qui suit n'est pas reproduit (statut et préfixe comparés). Erreurs de syntaxe (400) et
   champs simples au caractère près (st_serde).
2. **Réponses différées** : une route qui appelle le hub répond depuis la boucle libevent quand
   l'appel finit ; « occupé » (`try_lock` du Rust) vaut pendant l'appel.
3. **Délais de sonde** de `resolve` et `discover` : 3 s et 1 s au total comme le Rust ; le délai de
   connexion de 800 ms n'est pas distingué.
4. **Textes d'erreur de l'appairage** : la page reçoit `{e}` (dernier contexte) comme le Rust ;
   `explain` est appliqué à ce texte ; le détail de reqwest, rustls ou serde reste au journal.
5. **Certificat du hub** : OpenSSL (`X509_verify_cert`, but serveur, nom ou adresse IP) au lieu de
   webpki ; PEM lu par `PEM_read_bio` (premier élément CERTIFICATE).
6. **Relais du récepteur** : libevent (`evconnlistener`, bufferevents) ; toutes les connexions
   relayées sont fermées à l'échéance.

### Défauts trouvés dans le Rust (décrits, non corrigés)

1. **Blocage** — `crates/station-core/src/pairing.rs:534` : `ServerName::try_from(url.host_str())`
   reçoit l'hôte IPv6 avec ses crochets (`[::1]`) : rustls le refuse (« invalid dns name ») ; un hub
   joint par une adresse IPv6 ne peut jamais être appairé. Reproduire : `POST /api/pairing/start`
   `{"url":"https://[::1]:8443"}` vers un hub qui écoute en IPv6. Le C fait de même (parité).
2. **Mineur** — `crates/station-core/src/webrelay.rs:96` : `(minutes.max(1) * 60).min(MAX_S)` sans
   contrôle : panique en débogage, repli en version optimisée (`"minutes":307445734561825861`
   ouvre le relais 44 s au lieu de 30 min). Le C replie comme la version optimisée.
3. **Mineur** — `crates/station-core/src/api.rs` (`pairing_start`, appel à `remember`) : l'adresse
   est gardée dans `hub-derniere-adresse.txt` avant l'ouverture de la demande, même refusée.

### Reste (non porté), exactement

| Partie | État |
|---|---|
| commande `--enroll-invitation` / `--enroll-attempts` (`enrollment::run`, `run_with_attempts`, journal privé de reprise, `installed`) | parties pures prouvées (oracle) ; boucle réseau et commande de l'exécutable non portées |
| rotation de clé avec une chaîne valide et signée dans un banc | code porté et branché (`st_keyrot_advance` de la tranche 1, prouvé par son oracle) ; aucun banc ne fournit de chaîne valide |
| `discover` avec des voisins réels | hors banc (aucune sortie réseau) : `[]` des deux côtés |
| `apply.rs`, `ubxcfg.rs` (envoi des profils au récepteur) | non appelés par ces routes : non portés |

## Station C, tranche 2, point 7 : commandes de l'exécutable `rtkc-station`

Branche `travail/station-cli` : fusion de `travail/station-miseenroute` et de
`travail/station-appairage` (voir « Fusion » ci-dessous), puis port C23 de l'analyse des arguments
et des commandes de `crates/station/src/lib.rs` (`main`), de l'assistant de mise en route autonome
(`setup.rs` : `run`, `run_add`, `serve`, `router`, `check`, `login`, `ports`, `test_caster`,
`save`, `build_config`, `write_files`, `add_receiver`), de l'écriture de la configuration comme
`toml::to_string_pretty(&Config)` (toml 1.2.1, toml_writer 1.2.0) et de la boucle réseau de
l'appairage initial (`enrollment.rs` : `run_with_attempts`, `retry_attempts`, `run`, `request`,
`installed`, `save_journal`), puis (suite, même branche) des commandes de profil
(`--apply-profile`, `--diff-profile`, `--restore-profile` : `apply.rs`, `ubxcfg::diff`, liaison
série ou TCP), de la doublure `--simulate-ublox` et de `--reset-password`. Aucun fichier Rust du
dépôt n'est modifié. Dossier de compilation :
`build-station-cli/` (variable `SCLBUILD`) ; cible Cargo de l'oracle et de l'exécutable Rust du
banc : `SCLCARGO`.

```
c_port/station-cli/cli.mk                 cibles (incluses par le Makefile)
c_port/station-cli/src/st_cli.c           arguments, ordre des commandes, commandes hors service,
                                          erreurs à la manière d'anyhow ({:?}, {:#}), std::path
c_port/station-cli/src/st_cfgtoml.c       toml::to_string_pretty(&Config)
c_port/station-cli/src/st_setup_cfg.c     build_config, add_receiver, write_files(_named)
c_port/station-cli/src/st_enroll_run.c    --enroll-invitation : requêtes signées, journal de reprise
c_port/station-cli/src/st_api_setup.inc   assistant (serveur HTTP), inclus par st_api.c
c_port/station-cli/src/st_rxapply.c       apply.rs : commandes d'un profil, accusés (find_reply),
                                          envoi et vérification de la sortie, holders (/proc)
c_port/station-cli/src/st_cli_rx.c        --apply-profile, --diff-profile, --restore-profile,
                                          --simulate-ublox ; liaison série (comme serialport 4.10)
                                          ou TCP (résolution et erreurs de std::net)
c_port/station-cli/src/st_nixdesc.inc     textes de nix::Errno::desc (nix 0.26, erreurs série)
c_port/station-cli/src/st_cli_pw.c        --reset-password (read_masked, reset_local, systemctl)
c_port/station-cli/src/st_cli_usage.inc   texte USAGE de lib.rs
c_port/station-cli/tests/                 banc de parité (h_cli.c) et contrôles C (c_cli.c)
c_port/station-cli/banc/cli.py            banc Rust/C : sorties, codes, journal, fichiers, réponses,
                                          faux caster NTRIP, faux hub d'inscription HTTPS, faux
                                          récepteurs scriptés (TCP et pseudo-terminal), faux
                                          systemctl (seul dans PATH)
c_port/station-cli/fuzz/                  cibles libFuzzer et graines versionnées
c_port/oracle-station-cli/                oracle Rust (m_cli.rs, m_rx.rs, gen_config.rs)
```

### Prouver

```sh
cd c_port
make test-station-cli       # oracle -> corpus -> comparaison, puis le banc
make banc-station-cli       # banc seul (compile au besoin l'exécutable Rust)
make normes-station-cli     # gcc-14 et clang 18, -std=c23 -Wall -Wextra -Wpedantic -Werror
make asan-station-cli       # ASan + UBSan, fuites comprises (corpus et banc)
make valgrind-station-cli   # valgrind : corpus échantillonné et banc (valgrind.supp de station-reseau)
make fuzz-station-cli       # libFuzzer (clang 18), FUZZ_SECONDS=30 par cible
```

`normes-station`, `asan-station`, `valgrind-station`, `fuzz-station` et `test-station` les
appellent aussi. Le banc tourne dans un espace de noms réseau sans sortie
(`unshare -rn … station-miseenroute/banc/sans-reseau`) : faux serveurs sur 127.0.0.1 seulement.

### Portés et cas comparés

| Rust | C | Cas |
|---|---|---|
| `toml::to_string_pretty(&Config)` | `st_config_toml_pretty` | `scl_toml` 20 000 station.toml tirés (8 247 lus et réécrits : toutes les sections, tableaux vides, d'un et de plusieurs éléments, tables vides, chaînes à guillemets, apostrophes, barres obliques inverses, retours à la ligne, caractères de contrôle, flottants extrêmes, NaN, infinis) |
| `setup::build_config` | `st_setup_build_config` | `scl_build` 8 000 demandes (clés de publication, entrées série et TCP, débits, positions hors bornes et arrondies, noms et repères tronqués aux caractères, utilisateur vide, versions) |
| `setup::add_receiver` | `st_setup_add_receiver` | `scl_add` 3 000 (vraie configuration écrite, chaîne `baseN` libre, point de montage déjà pris, validation de l'édition, copie `.avant-ajout`) |
| `main` (arguments, ordre des commandes, `--version`, usage, erreurs `{:?}` d'anyhow) | `st_cli_parse`, `st_cli_main` | banc : valeurs manquantes des 24 options, `--enroll-attempts` (0, 7, 255, 256, vide, `+`, `-1`, `+3`, espaces, zéros, très grand), combinaisons refusées avec l'appairage initial, `--baud` invalide, éditions Station et Master |
| `--check` | `cmd_check`, `cli_validate` | banc : absent, dossier, UTF-8 invalide, chaîne absente, adresse du hub illisible (cause de `Url::parse`), caractères interdits, SNMP (OID, adresse), `push` RINEX, version, Master seul |
| `--septentrio-login` | `cmd_septentrio_login` | banc : fichier, entrée standard, réglage RTKBase, invalide, vide, UTF-8 invalide, absent, configuration sans dossier |
| `--backup-keygen`, `--list-backup`, `--restore-backup`, `--backup-now` | `st_cli.c` (sur `st_backup_*`) | banc : clé créée (0600), fichier existant, dossier absent, `--identity` manquant, archive absente, sans section `[backup]` |
| `--print-profile` | `cmd_print_profile` | banc : six modèles avec et sans configuration, `--persist`, ports (`COM2`, espaces, inconnu), configuration illisible |
| `--import-rtkbase` | `cmd_import`, `septentrio_cfg` | banc : reprise, point bloquant (code 3), `--force`, existant, `--replace` (copie `.bak`, droits gardés), `--device` en double, `--enabled` invalide, `--rtcm-ready`, réglage Septentrio 4.15, Master |
| assistant (`setup::run`, `run_add`) | `st_cli_setup` | banc : `/`, `HEAD /`, `/health`, `/api/status`, `/ui/…` (encodé), 404 sans corps, 405 et `allow`, `login` (code faux, minuscules et espaces, verrou de 30 s après 5 codes faux, bon code pendant le verrou), `ports` (ajout : ports pris écartés), `save` (415, 400, 422, code faux, caster incomplet, position hors bornes, clé invalide, `station_id` > 4095, enregistrement : `station.toml`, `secrets/caster` 0600, dossier 0700, sortie 0 après 1,5 s ; ajout : `caster-base2`, copie `.avant-ajout`), `test-caster` contre un faux caster (ICY 200, 200, `ERROR - Bad Password`, 401, 404, 409, connexion fermée, port fermé ; NTRIP 1 et 2, utilisateur vide) |
| `--enroll-invitation`, `--enroll-attempts` | `st_cli_enroll` | banc, faux hub HTTPS (AC du banc) : appairage complet (requêtes `claim` et `confirm` signées et vérifiées, liaison écrite dans `station.toml` et `secrets/`, journal `confirmed`), relance sans effet, confirmation en 500 puis reprise, confirmation refusée, 403, 503, 429 puis succès avec 2 tentatives, réponse illisible, trop grande, reçu d'une autre station, AC ou jeton modifiés, invitation non privée (0644), chaîne inconnue, identifiant invalide, secret de 3 octets, base64 invalide, HTTP, nom DNS incomplet, champ inconnu, champ manquant, JSON tronqué, liaison déjà configurée, configuration invalide, AC illisible, hub injoignable, journal d'une autre invitation, **reprise croisée** (le journal et la liaison écrits par une implémentation sont repris par l'autre) |

| `apply::apply`, `find_reply`, `commands`, `with_login`, `expected_for` | `st_rx_apply`, `st_rx_find_reply`, `st_rx_commands`, `st_rx_expected_for` | `scl_apply` 6 000 : les quatre modèles, quatre ports, position ou levé, gravure, connexion Septentrio ; récepteur scripté de l'oracle (`tokio::io::duplex`, temps suspendu) : accusés UBX (ACK, NAK, autre identifiant, somme fausse, tronqué), Unicore (`response: OK`, erreur, majuscules et minuscules, octet hors UTF-8, U+00A0), Septentrio (`$R:`, `$R?`, invite, espaces Unicode, connexion acceptée ou refusée et masquée), bruit NMEA/RTCM/binaire, plus de 64 Kio de bruit (tampon rogné), silence, liaison fermée ; vérification : trames RTCM (types attendus, inconnus, tronquées), RXM-RAWX, RXM-SFRBX, NAV-PVT |
| `--apply-profile`, `--diff-profile`, `--restore-profile` (`apply_profile`, `restore_profile`, `restore_on`, `receiver_target`, `base_setup`, `ubxcfg::diff`, `Backup::save`/`load`, `apply::open_serial`, `holders`) | `st_cli_rx.c` | banc, faux récepteurs scriptés identiques pour les deux (TCP et pseudo-terminal) : enchaînement aperçu → abandon → envoi confirmé (sauvegarde écrite, vérification RTCM) → conforme → rien à envoyer → gravure → retour arrière → déjà porté → retour arrière gravé ; u-blox, sortie brute (RAWX avec et sans SFRBX, absente), types manquants, aucune trame, refus, silence, VALGET muet (3 s), clés inconnues (relecture clé par clé), bruit, récepteur qui accuse sans appliquer (code 5), retour arrière refusé ou abandonné, réponse vide ou non UTF-8 à la question ; Unicore (levé, refus, silence, `--diff-profile` refusé), Septentrio (connexion enregistrée, refusée, commande refusée, abandon) ; erreurs : modèle, port, configuration illisible, absente, sans port série, port série de la configuration absent, `--device` et `--tcp` ensemble, `--device` relatif ou double, fichier ordinaire (« Not a typewriter » de nix), dossier, port fermé, adresse sans port, port invalide ou trop grand, nom introuvable, `localhost`, `[::1]`, identifiant Septentrio illisible ou lisible par d'autres ; sauvegardes absentes, dossier, autre genre, vides, clé invalide ; pseudo-terminal : aperçu à 9 600 bauds, refus Unicore, port tenu par un autre programme (refus, puis `--force`) ; octets reçus par le faux récepteur comparés |
| `--simulate-ublox` (`simulate_receiver`, `ubxcfg::Simulator::serve`/`run`) | `st_cli_simulate_ublox`, `st_cli_sim_next` | banc : conversation (VALGET, VALSET précédé d'octets parasites, sorties périodiques après une seconde, clé de taille nulle, VALGET d'une clé, trame coupée en deux, connexion fermée puis reprise avec la configuration gardée, remise à zéro TCP : « connexion terminée (Connection reset by peer) »), **panique** sur VALGET et VALSET de moins de 4 octets utiles (défaut reproduit, code 101), adresse sans port, port invalide, port déjà pris ; arrêt par SIGTERM |
| `--reset-password` (`reset_password_cli`, `uiauth::read_masked`, `uiauth::reset_local`) | `st_cli_reset_password` | banc : sans terminal (mot de passe tiré, affiché une fois), saisie masquée sur pseudo-terminal (écho vérifié absent), saisies différentes, trop court, vide (tiré), hors UTF-8, retour chariot ; empreinte `secrets/ui-password` 0600, `sessions.json` retiré, `etats.jsonl` (événement « securite »), journal WARN ; faux `systemctl` (code 0 ou 1, absent) seul dans PATH ; `[api] password_file` relatif et absolu, configuration absente ou invalide, `secrets` fichier ordinaire |

Total : 37 000 cas de corpus, 1 333 comparaisons au banc (gcc et clang, ASan, valgrind).

Suite (commandes de profil, doublure u-blox, `--reset-password`), vérifié le 21/11/2026 dans un
espace de noms réseau sans sortie, dossier `build-station13` : gcc-14 et clang 18 (`-std=c23 -Wall
-Wextra -Wpedantic -Werror`) 37 000 cas et 1 333 comparaisons, 0 écart ; ASan + UBSan, 0 écart,
aucun rapport ; valgrind (corpus échantillonné 1 200 cas, banc complet), aucun rapport ; fuzz 60 s
par cible : `scl_reponses` 193 931 exécutions, `scl_sauvegarde` 1 609 235, `scl_doublure`
1 762 748 (et les cinq cibles déjà là), aucun plantage ; non-régression `normes-station-miseenroute`
(30 400 + 344) et `normes-station-appairage` (48 000 + 336) : 0 écart. Le banc ne lance jamais le
vrai `systemctl` (PATH réduit au dossier du faux) ni de vrai récepteur.

### Écarts voulus

1. **Sécurité** — `--import-rtkbase` (crates/station/src/lib.rs:1244-1260) écrit chaque secret par
   `OpenOptions::create + truncate` puis `set_permissions` : un lien symbolique posé dans
   `secrets/` est suivi (le mot de passe part dans la cible, dont les droits passent à 0600). Le C
   refuse le lien (`O_NOFOLLOW`, « Too many levels of symbolic links (os error 40) »).
2. **Sécurité** — assistant, `write_files_named` (station-core/src/setup.rs:1780-1782) :
   `std::fs::write(dir/.station.toml.tmp)` suit un lien posé à ce nom puis le renomme. Le C refuse
   le lien (`O_NOFOLLOW`) : réponse 500 `write_failed`.
3. Texte de l'erreur TOML : `station.toml invalide` est rendu sans sa cause (ligne, colonne et
   extrait de toml) ; le banc compare la première ligne.
4. Corps JSON de l'assistant (`SaveReq`, `CasterReq`) : mêmes acceptations, même statut ; le texte
   d'un refus de données (422) s'arrête au préfixe d'axum (`Failed to deserialize the JSON body
   into the target type`) ; la forme positionnelle (tableau) des structures est refusée (422) ;
   une chaîne contenant un octet nul est refusée (422). Un corps qui a à la fois une erreur de
   données et une erreur de syntaxe plus loin rend 400 en C (422 en Rust).
5. Journal de reprise abîmé (JSON valable mais d'une autre forme) : refusé avec « journal de
   reprise illisible », sans le texte de serde_json.
6. Argument non UTF-8 : le Rust panique (`std::env::args`, code 101) ; le C rend 101 avec
   `Error: argument non UTF-8`.
7. Adresse d'écoute de l'assistant à résoudre (nom d'hôte) : refusée (« invalid socket address »)
   sans résolution DNS.
8. Journal du terminal : le Rust l'écrit sur la sortie standard (heure, couleurs de tracing), le C
   sur la sortie d'erreur (`NIVEAU cible: message`) ; le banc compare niveau, cible et message.
9. `[notify] email_smtp : port invalide` est rendu sans sa cause (`ParseIntError`).
10. **Sécurité** — `--apply-profile` (`ubxcfg::Backup::save`, station-core/src/ubxcfg.rs:363-368)
    écrit la sauvegarde `ubx-config-avant-<date>.json` par `std::fs::write`, qui suit un lien
    symbolique posé à ce nom (nom prévisible à la seconde près, dans le dossier de la
    configuration) : la cible est écrasée. Le C refuse le lien (`O_NOFOLLOW`, « Too many levels of
    symbolic links (os error 40) »).
11. Sauvegarde de `--restore-profile` illisible (JSON faux ou d'une autre forme) : « … :
    sauvegarde illisible (JSON) » au lieu du texte de serde_json ; le banc compare le code.
12. Panique de `--simulate-ublox` (défaut reproduit) : le C écrit le même message et rend 101,
    mais après avoir tout libéré (le Rust déroule la pile) ; le banc masque le numéro du fil.

### Défauts trouvés dans le Rust (non corrigés)

1. **Sécurité (mineur)** — voir les écarts voulus 1 et 2. Reproduire : `ln -s /tmp/cible
   secrets/ntrip_a` puis `rtkc-station --import-rtkbase settings.conf --replace` : le mot de
   passe du caster est écrit dans `/tmp/cible`, passée en 0600.
2. **Blocage (doublure d'essai)** — `ubxcfg::Simulator::run` (station-core/src/ubxcfg.rs:541 pour
   VALGET, :560 pour VALSET) prend `p[4..]` sans vérifier la longueur : une trame UBX valable
   `06 8B` ou `06 8A` de moins de 4 octets utiles fait paniquer `--simulate-ublox`, qui s'arrête
   (code 101) pour toutes les connexions. Reproduire : `rtkc-station --simulate-ublox
   127.0.0.1:4000`, puis envoyer `B5 62 06 8B 01 00 00 92 4D`. Reproduit tel quel par le C.
3. **Sécurité (mineur)** — voir l'écart voulu 10. Reproduire : dans le dossier de
   `station.toml`, `ln -s /tmp/cible ubx-config-avant-$(date -u +%Y%m%dT%H%M%SZ).json` juste
   avant `rtkc-station --apply-profile x20p --tcp … --yes` : `/tmp/cible` reçoit la
   sauvegarde.
4. **Mineur** — `--reset-password` lance `systemctl` cherché dans PATH (`Command::new`), sans
   chemin absolu : sous `sudo` sans `secure_path`, un PATH modifié ferait lancer un autre
   programme en root. Reproduit tel quel (le banc s'en sert pour le faux systemctl).

### Reste (non porté), exactement

| Partie | État |
|---|---|
| `--upgrade-firmware`, `--simulate-septentrio`, `--simulate-unicore`, `--launcher-guard` | **fait** sur `travail/station-final` (voir « Commandes de firmware et lanceur » à la fin) |
| `/api/setup/detect`, `/api/setup/survey`, `/api/setup/receiver/*` | fait (assistant autonome et station en service), voir ci-dessous |
| chien de garde systemd de l'assistant (`WatchdogKeepalive`) | **fait** sur `travail/station-final` (même section) |

### Routes du récepteur de l'assistant (point 7, suite)

Port C23 de `setup.rs` : `sniff` complet (comptes, types RTCM, position 1005/1006, NAV-PVT,
PVTGeodetic, GGA ; `gga_llh`), `Sniff::protocol`, `advice`, `detect` et `read_for`, boucle de
`survey_start`, `survey_get`, `survey_stop`, `stop_survey`, `rx_profile`, `rx_notes`,
`rx_warnings`, `open`, `open_rw`, `rx_preview`, `rx_apply`, `rx_restore`, `diff_json`. Servies
par l'assistant autonome **et** par la maintenance de la station en service
(`setup::Maintenance::router` : jeton de la maintenance, port de la chaîne seulement, `rx_busy`
partagé avec `st_maint`, moyenne arrêtée à la fermeture). Plus aucune route `/api/setup/*` en 501.

```
c_port/station-cli/src/st_rxsetup.c   sniff, moyenne, liaisons, aperçu, envoi, retour arrière ;
                                      fils POSIX (comme les tâches tokio), fin signalée par tube
c_port/station-cli/src/st_api_rx.inc  corps JSON (SetupInput, SurveyReq, RxReq, RestoreReq), garde,
                                      routes ; inclus à la fin de st_api.c
c_port/station-cli/tests/h_setup.c    scl_sniff, scl_survey
c_port/oracle-station-cli/src/m_setup.rs  oracle (advice, gga_llh et corps de la boucle de
                                      survey_start recopiés : privés)
```

Réutilisé : `st_rx_apply`, `st_rx_commands`, `st_rx_expected_for` (`st_rxapply.c`), liaison série
de `st_cli_rx.c` (exposée : `st_rx_serial_open`, `st_rx_tcp_open` avec délai de 8 s,
`st_rx_run_diff`, `st_rx_backup_save(dir)`, `st_rx_read_all`), `st_sniff_buf` (comptes),
`st_ubxcfg`, `st_rxlogin`, `st_accum`, garde de `st_maint` (nouveau : `st_maint_set_on_close`).

Cas comparés : `scl_sniff` 8 000 flux tirés (1005/1006 entières ou tronquées, MSM et autres types,
NAV-PVT valides ou non, RAWX, PVTGeodetic, MeasEpoch, GGA à somme juste, fausse ou absente,
qualité 0, altitude ou séparation vides, `inf`, `NaN`, `+5`, espaces Unicode, bruit), `scl_survey`
4 000 flux découpés en morceaux tirés (texte de plus de 8 192 octets sans fin de ligne compris) :
origine, nombre d'échantillons, moyenne et écarts types ENU au bit près. Banc (`cli.py`,
`recepteurs_assistant`), réponses, journal, octets reçus par le faux récepteur et fichiers
(sauvegardes, `secrets/septentrio-login`) : corps refusés (415, 400, 422 : champs manquants, en
double, de mauvais type, `null`, bornes u32), codes faux et verrou de 30 s, 405 ; détection TCP
(1005, MSM, GGA, NAV-PVT + RAWX, SBF, UBX seul, bruit, vide, position attendue 11 s de plus),
erreurs (port fermé, sans port, nom introuvable, port invalide, `[::1]`, série absente avec et
sans débit), pseudo-terminal (débit donné, essai de plusieurs débits, inconnu) ; moyenne (1005,
GGA, NAV-PVT, SBF, rien, liaison refusée, durée bornée à 30 s et 86 400 s, arrêt, relance,
arrêt par un aperçu u-blox, pas par un aperçu Unicore, pseudo-terminal) ; aperçu, envoi, retour
arrière u-blox (sauvegarde, déjà conforme, gravure, retour arrière, débit du port gardé, sauvegarde
sans autre valeur, d'un autre genre, vide, dossier), refus, VALGET muet, clés inconnues,
récepteur qui accuse sans appliquer, sortie brute, types manquants ; Unicore, Septentrio
(identifiant enregistré, donné et rangé, refusé, « Not authorized »), profils refusés (modèle,
port, débit sur Unicore ou TCP, débit invalide, identifiant invalide ou lisible par d'autres) ;
pseudo-terminal : débit du port changé puis vérification au nouveau débit, débit inchangé, refus
du changement de débit, port tenu par un autre programme ; 409 `busy` pendant une opération ;
station en service : jeton, port d'une autre entrée (403), maintenance fermée pendant une
opération (409) puis fermée (moyenne arrêtée, 403 `maintenance_closed`).

Vérifié le 21/11/2026 (dossier `build-station15`, espace de noms réseau sans sortie) : gcc-14 et
clang 18 (`-std=c23 -Wall -Wextra -Wpedantic -Werror`) 49 000 cas de corpus (dont 12 000
nouveaux) et 1 780 comparaisons au banc (dont 447 nouvelles), 0 écart ; ASan + UBSan, 0 écart,
aucun rapport ; valgrind (corpus échantillonné 1 800 cas, banc complet), aucun rapport après deux
suppressions de la glibc (pile et TLS des fils terminés gardés en cache, état du résolveur : rendus
seulement à une sortie normale, pas à l'arrêt par SIGTERM) ; fuzz 60 s : `scl_rxreq` 1 545 214
exécutions, `scl_flux` 286 195, aucun plantage ; non-régression `normes-station-miseenroute` (30 400 +
344) et `normes-station-appairage` (48 000 + 336) : 0 écart.

Écarts voulus (en plus de ceux du point 7) :

1. **Sécurité** — `rx_apply` écrit la sauvegarde par `Backup::save` (ubxcfg.rs:363-368), qui
   suit un lien posé à ce nom : le C le refuse (`O_NOFOLLOW`), comme `--apply-profile` (écart 10).
2. Sauvegarde illisible à `rx_restore` (JSON faux) : 502 avec « … : sauvegarde illisible
   (JSON) » au lieu du texte de serde_json (comme l'écart 11).
3. Les attentes tournent sur des fils POSIX : l'arrêt d'une moyenne attend la fin de son fil
   (réveillé aussitôt par un tube) au lieu de 300 ms fixes ; un port série est refermé comme
   `TTYPort::drop` (TIOCNXCL puis close).

Défauts du Rust trouvés (non corrigés) :

1. **Mineur** — `same_target` (setup.rs:179, appelé par `allowed`) compare l'adresse TCP rognée, mais `open` se connecte à
   l'adresse brute : `" 127.0.0.1:5015 "` passe la garde de la maintenance puis échoue (« invalid
   port value »). Reproduire : maintenance ouverte sur une entrée `127.0.0.1:5015`, `POST
   /api/setup/survey` avec cette adresse entourée d'espaces. Reproduit tel quel.
2. **Mineur** — `survey_start` (setup.rs:1394) attend chaque lecture jusqu'à 5 s sans tenir
   compte de la fin demandée : une moyenne peut durer 5 s de plus que prévu. Reproduit tel quel.
3. **Sécurité (mineur)** — voir l'écart voulu 1. Reproduire : lien `ubx-config-avant-<date>.json`
   dans le dossier de la configuration juste avant `POST /api/setup/receiver/apply`.

### Fusion `travail/station-miseenroute` + `travail/station-appairage`

Commit 5b3353a9. Conflits résolus : `Makefile` (les deux `include`), `README.md` (section de
l'appairage reprise après celle des points 4 et 5 ; webui porté), `st_api.h`/`st_api.c` (une seule
structure `st_later` pour les deux formes de réponse différée : `st_resp.later` des points 4 et 5,
`later_new`/`deferred` de l'appairage ; `st_api_set_exit` et `st_api_set_inputs` tous deux gardés),
exécutable (sortie du hub et de l'API, rotation de clé, pause des entrées de la maintenance).
`/api/receiver/webui*` : le port de l'appairage remplace le 501. Fuzz : les sources de
station-rinex n'étaient plus comptées qu'une fois (`$(sort …)`), sinon `fz_reseau`, `fz_chaines`,
`fz_appairage` et `fz_sa_routes` ne se liaient plus. Vérifié sur la fusion extraite à part
(`git archive`), dans un espace de noms réseau sans sortie, gcc-14 et clang 18 : tranche 1 746 437
cas (corpus passé par un tube, 1,1 Gio jamais écrit), réseau 175 300 cas + bancs API 751, alertes 87,
hub 70 ; rinex 1 076 ; chaînes 22 000 + banc 53 ; point 6 27 702 + banc 471 ; points 4 et 5 30 400 +
banc 344 ; appairage 48 000 + banc 336 ; ASan + UBSan de l'appairage et des points 4 et 5 : 0 écart,
aucun rapport. Le corpus du point 6 (`sd_storage`) compare l'alerte de place libre d'un vrai volume :
il a montré des écarts quand le disque se remplissait entre l'oracle et le C (autres compilations en
même temps) ; relancé seul, 0 écart.

Correction faite au passage dans le C des points 4 et 5 : `st_rxlogin_save`/`_load` formaient
`"%s/secrets"` ; avec une configuration sans dossier (`--septentrio-login - -c station.toml`, parent
vide en Rust), le C écrivait dans `/secrets` au lieu de `secrets/`. Corrigé (`Path::join`).

Autres reprises dues à la fusion : le programme de fuzz `fz_reseau.c` (cibles `sr_http` et
`fz_sa_routes`) créait l'API sans boucle libevent ; depuis la maintenance (points 4 et 5),
`st_api_new` en demande une et échouait, et chaque essai perdait la configuration et l'état
partagé (fuite vue par LeakSanitizer). Il garde maintenant une boucle jamais lancée. Les cibles de
fuzz qui écartent `st_api.c` écartent aussi `station-cli/src` ; les sources de station-chaines et
de station-rinex n'y sont comptées qu'une fois (`fz_chaines`, `fz_appairage`, `fz_rinex`).

## Station C, tranche 2, point 5 : mises à jour de la Station et du récepteur

Branche `travail/station-majour` (part de `travail/station-miseenroute`, 56d77487). Port C23 de
`crates/station-core/src/update.rs` en entier : parties pures (identité, JSON canonique, clé et
signature Ed25519 vérifiées par OpenSSL, SemVer 1.0.28 lu et comparé par préséance,
`check_announce`, `check_binary`, `read_json`), bascule A/B sur disque (`apply`), archivage des
marqueurs (`archive`), `start_state`, et la boucle `update::run` branchée sur la liaison au hub
(`st_hub_run.c` rendait `not_ported`). Aucun fichier Rust du dépôt n'est modifié. Dossier de
compilation : `build-station14/` (variable `MJBUILD` ; `build-station12/` pour les firmwares, `build-station11/` pour `manualupd.rs`, `build-station9/` pour `update.rs`) ; cible Cargo de l'oracle et de l'exécutable
Rust du banc : `/tmp/essai-0/station11-target` (variable `MJCARGO`) ; fichiers temporaires sous
`/tmp/essai-0/smj-*`. Le corpus (≈ 80 Mo) n'est jamais écrit : il passe par un tube
(`oracle | test_station_majour /dev/stdin`).

```
c_port/station-majour/majour.mk        cibles (incluses par le Makefile)
c_port/station-majour/src/             st_update.c (update.rs, parties pures et disque),
                                       st_update_run.c (update::run sur libevent), mj_hub.h (lien
                                       avec st_hub_run.c) ; objets ajoutés à libstation_reseau.a
c_port/include/station/st_update.h
c_port/station-majour/tests/           banc de parité (h_update.c), scènes sur disque (mj_th.c),
                                       contrôles C (c_mj.c)
c_port/station-majour/banc/majour.py   banc de update::run : Rust et C, chacun avec son faux hub
c_port/station-majour/banc/rxjob.py    banc de receiver_job::run et run_pending (faux hub, faux récepteur)
c_port/station-majour/banc/maintfw.py  banc de POST /api/maintenance/firmware (flash_local)
c_port/station-majour/fuzz/            cibles libFuzzer et graines versionnées
c_port/oracle-station-majour/          oracle Rust (m_update.rs, disque.rs, m_rxjob.rs, rj.rs, build.rs)
```

receiver_job.rs : `station-majour/src/st_rxjob.c` (tout sauf la boucle), `st_rxjob_run.c`
(`receiver_job::run`), `include/station/st_rxjob.h`. Dans `st_hub_run.c` : un champ de la liaison,
l'appel de `st_rxj_run_start` à la place de `not_ported`, sa libération, `mj_hub_status`. Dans
`rtkc_station.c` : `run_pending` avant le démarrage, et la copie des liaisons où le port du
récepteur est complété par l'entrée série.

Dans `st_hub_run.c`, seuls changent : l'inclusion de `mj_hub.h`, trois champs de la liaison,
l'appel de `st_upd_run_start` à la place de `not_ported`, sa libération, et un bloc final de
fonctions `mj_hub_*` (ressource gardée, état, `post_json` sur deux emplacements, `get_bytes`
avec `Range`, `Content-Range` et le journal des échanges comme `Client::get_bytes`). **À la
fusion avec `travail/station-appairage`** : la porte des écritures `settings::WritePermit` est
ici `st_upd_permit_acquire`/`_release` (st_update.h) ; l'autre branche a `st_write_permit_*`
(st_settings.h) : n'en garder qu'une. `st_keyrot.h` a déjà `st_update_canonical` et
`st_update_verify` (tranche 1) ; `st_upd_canonical`/`st_upd_verify` les doublent, mêmes règles.
Le commentaire d'en-tête de `st_hub_run.h` (« Non portés ici : `update::run` ») n'a pas été
touché, l'autre branche modifiant ce fichier : à corriger à la fusion.

### Prouver

```sh
cd c_port
make test-station-majour       # oracle -> tube -> comparaison, puis le banc
make banc-station-majour       # banc seul (compile au besoin l'exécutable Rust)
make normes-station-majour     # gcc-14 et clang 18, -std=c23 -Wall -Wextra -Wpedantic -Werror
make asan-station-majour       # ASan + UBSan, fuites comprises (corpus et banc)
make valgrind-station-majour   # valgrind : 150 cas de chaque fonction, puis le banc
make fuzz-station-majour       # libFuzzer (clang 18), FUZZ_SECONDS=30 par cible
```

`normes-station`, `asan-station`, `valgrind-station`, `fuzz-station` et `test-station` les
appellent aussi. Le banc tourne dans l'espace de noms réseau sans sortie de
`station-miseenroute/banc/sans-reseau` ; seuls des faux hubs sur 127.0.0.1 répondent ; le
« binaire » téléchargé est un faux (`\x7fELF` suivi d'octets), jamais exécuté.

### Cas comparés

| Rust | C | Cas |
|---|---|---|
| `update::identity`, `canonical`, `public_key_valid`, `verify` | `st_update.h` | 2 + 3 000 + 3 000 + 3 000 (clés tirées, signatures altérées, autre clé, base64 non canonique, JSON quelconques) |
| `check_announce` (dont SemVer) | `st_update.h` | 4 000 (43 versions dont zéros de tête, débordement, pré-versions, construction ; champs altérés, manifeste re-signé, clé vide ou autre, édition et architecture étrangères) |
| `check_binary` | `st_update.h` | 3 000 |
| `apply` sur vrai dossier | `st_upd_apply` | 1 500 scènes (base ou `bin` en lien, `bin` fichier, `current` vers une version, `system`, un lien sortant ou un nom hors versions, ancien binaire lien ou dossier, `system` lien ou fichier, verrou lien ou non privé, `pending.json` présent ou dossier, version déjà là, noms refusés, marqueur de plus de 64 Kio) ; arbre complet comparé (UUID masqués, instantané de l'exécutable noté `@exe`) |
| `start_state` | `st_upd_start_state` | 600 (marqueurs de cet exécutable ou d'un autre, lien, FIFO, dossier, 64 Kio et 64 Kio + 1, JSON non objet) |
| `update::run` (banc) | `st_update_run.c` | 19 scénarios, 76 comparaisons : bascule complète (code 75, `bin/<version>`, `previous` vers `system-<uuid>`, `pending.json`), reprise par `Range`, `Content-Range` incohérent, signature d'une autre clé, version déjà installée, fenêtre future ou passée, empreinte fausse, corps trop long, binaire absent (cinq essais, reculs de 5 à 20 s), rien de prévu, hors tunnel (403 `vpn_required`), sans clé épinglée, chaîne pas encore stable, rapports refusés puis acceptés, retour arrière à rapporter, confirmation au redémarrage, marqueur d'une autre version, marqueur d'une mise à jour manuelle |

Total : 18 102 cas de corpus, 76 comparaisons au banc. Masqués au banc (forme vérifiée) : dates,
UUID, ports, durées mesurées (`duration_s`, `stream_gap_s`, secondes de « chaîne pas encore
stable »), SHA-256 de l'exécutable en cours.

### Écarts voulus

Aucun pour `update.rs` : la bascule du Rust ouvre déjà tout sans suivre les liens (`O_NOFOLLOW`,
dossiers ancrés), borne les tailles (128 Mio, marqueurs de 64 Kio) et vérifie la signature avant
tout téléchargement ; le C fait de même, au même ordre.

### Défauts trouvés dans le Rust (non corrigés)

1. **Blocage** — `update.rs:484-522` (`apply_with_snapshot`) : le dossier `bin/<version>/` est créé
   (ligne 484) avant les étapes qui peuvent encore échouer (lien `previous` ligne 493, marqueur
   ligne 508, lien `current` ligne 522). Après un échec, la version reste sur le disque et toute
   nouvelle tentative de la même version échoue par « File exists (os error 17) » (les versions
   sont immuables), sans nettoyage ; les liens `.previous-<uuid>` (échec ligne 493) et
   `.current-<uuid>` (échec ligne 508) restent aussi. Reproduire : créer `bin/previous/` en
   dossier non vide, appeler `apply(base, "2.0.0", …)` (« Is a directory (os error 21) »),
   retirer `bin/previous/`, rappeler : « File exists (os error 17) ».
2. **Mineur** — `update.rs:810` et `823` : `busy_id` est posé avant le téléchargement ; après un
   échec (réseau, empreinte, bascule), le même plan n'est jamais réessayé tant que la station
   tourne (il faut un redémarrage ou un nouvel `update_id`), et l'état affiché reste `failed`
   sans le dire.

### Mise à jour manuelle (`manualupd.rs`) : fait

Port C23 de `manualupd.rs` en entier : `extract` (`st_mu_tar.c` : gzip lu comme `flate2` 1.1.11 avec
le moteur miniz_oxide 0.9.1 — tampon d'entrée de 32 Kio, décodage par tranches dans un anneau de
32 Kio, erreurs collantes, contrôle CRC et taille, un seul membre —, le DEFLATE lui-même par zlib
appelée tranche par tranche avec une fenêtre initiale de zéros ; TAR lu comme `tar` 0.4.46 : somme de
contrôle, champs octaux et binaires, ustar et préfixe, noms longs GNU `L`/`K`, extensions PAX `x`
(`path`, `size`), fichiers creux GNU `S` et leurs en-têtes d'extension, mêmes textes d'erreur ;
tailles de lecture de `read_to_end` et `io::copy` de la bibliothèque standard, dont dépend ce
qu'une archive tronquée laisse passer), `state` et `history_snapshot`, `install` (clé, signature,
édition et architecture, version, SHA-256 donné, binaire, machine ELF, essai `--version` dans
`bin/.essai-<uuid>/` sur la boucle libevent : environnement vide, 15 s, 1 024 octets, puis bascule
`st_upd_apply` d'origine « manual »), `confirm` au démarrage (`rtkc_station.c`), et les routes
`GET /api/update` et `POST /api/update/upload` (`st_api.c` ; arrêt avec le code 75 deux secondes
après la réponse 202). Fichiers : `station-majour/src/st_manualupd.c`, `st_mu_tar.c`,
`include/station/st_manualupd.h` ; essais `tests/h_manualupd.c`, oracle `m_manualupd.rs`, banc
`banc/manuelle.py`, cibles de fuzz `mj_extract` et `mj_version`. `st_update.c` exporte en plus
`st_upd_versions` et `st_upd_uuid4`. La taille maximale d'un corps HTTP admis par evhttp passe de
64 Mio à 128 Mio + 1 Kio (taille de l'envoi).

| Rust | C | Cas |
|---|---|---|
| `read_to_end`, `io::copy` (tailles demandées) | `st_mu_rte_sizes` | 3 000 (scripts de lectures courtes, Vec vide ou de capacité donnée) |
| `extract` | `st_mu_extract` | 9 005 : archives construites bloc par bloc (noms, types, ustar, GNU, ancien format, préfixe, noms longs, PAX, creux, champs de taille illisibles ou binaires, somme fausse, entrées de 30 à 150 Kio), altérées au niveau TAR (bits, troncature, ajout) puis gzip (en-tête avec FEXTRA, FNAME de 65 535 et 65 536 octets, FCOMMENT, FHCRC juste ou faux ; niveaux 0, 1, 6, 9 ; deux membres ; bits, troncature, CRC et taille de fin, méthode, drapeaux réservés), binaires ELF, envois de 128 Mio et 128 Mio + 1, bombes de 257 Mio + 1 et + 2 |
| `state` | `st_mu_state` | 700 scènes (bin absent, fichier ou lien ; liens `current`/`previous` ; marqueurs ; historique absent, fichier, lien, 0 à 20 entrées, 4 097 et 4 098 entrées, dates égales, dossiers, liens, autres extensions) |
| `install` | `st_mu_install` | 520 de bout en bout (faux ELF compilé par l'oracle, répondant à `--version` selon sa fin) : clé absente, vide ou autre ; enveloppe nulle, sans manifeste, signature non textuelle ou sans préfixe ; édition, architecture, version (vide, 129 caractères, illisible, non textuelle) ; taille et empreinte ; SHA-256 donné juste, en majuscules entouré d'espaces Unicode, faux, court, vide, non hexadécimal ; archive de publication ; ELF d'une autre machine, classe invalide (le noyau l'exécute quand même), tronqué, pas un ELF ; réponses à `--version` : juste, espaces Unicode, échec, autre version, autre édition, non UTF-8 (cinq formes), espaces internes, caractère interdit, plus de 1 024 octets, sortie sans fin, sans réponse (15 s), sortie fermée (15 s) ; dossier de base fichier, lien `bin`, version déjà installée, base non inscriptible ; arbre complet relevé (date de `pending.json` vérifiée puis masquée) |

Banc (`banc/manuelle.py`, 111 comparaisons, 0 écart) : `GET`/`HEAD`/`POST /api/update` sur trois états
du dossier, `POST /api/update/upload` (sans connexion, sans manifeste, base64 ou JSON invalides,
manifeste de plus de 8 192 octets, enveloppe vide, autre clé, autre édition, SHA-256 faux ou
illisible, corps tronqué, pas un ELF, quatre réponses fausses à `--version`, ELF qui ne démarre
pas, autre machine, archive sans le binaire, aucun `.essai-*` laissé), station sans clé, bascule
réussie depuis une archive avec SHA-256 en majuscules (202, second envoi refusé `restart_pending`
pendant l'arrêt, code de sortie 75, arbre `bin/`), et `confirm` au démarrage (récepteur débranché :
`pending.json` archivé après une minute ; `bin/history` fichier : archivage refusé, ligne d'erreur
du journal comparée), client qui coupe pendant `--version` (arbre `bin/`, envoi suivant traité).

Client qui coupe pendant l'essai `--version` : comme hyper, qui surveille la connexion et lâche
le futur du gestionnaire, le C surveille la socket (`st_later_on_gone`, coup d'oeil `MSG_PEEK` :
evhttp ne lit plus la connexion une fois la requête lue) et abandonne l'essai : processus tué,
porte des écritures rendue, aucune réponse, dossier d'essai laissé (défaut 1, reproduit ; scénario
`coupure` du banc).

Écart (non comparé) : un corps de plus de 128 Mio + 1 Kio est refusé par evhttp lui-même (413,
page de libevent), avant la connexion et le manifeste ; le Rust répond 413 `body_refused` après ces
contrôles.

Défauts trouvés dans le Rust (non corrigés) :
1. **Mineur** — `manualupd.rs:230-247` : le nettoyage du dossier d'essai (`remove_file`,
   `remove_dir`) suit un `.await` ; si le client coupe la connexion pendant `--version`, le futur du
   gestionnaire est abandonné et `bin/.essai-<uuid>/rtkc-station` (le binaire envoyé, 0700)
   reste sur le disque, à chaque fois. Reproduire : envoyer une mise à jour dont le binaire dort
   10 s à `--version`, couper la connexion au bout de 2 s, lister `bin/` (scénario `coupure` du
   banc : constaté sur l'exécutable Rust, reproduit à l'identique par le C).

### Firmware des récepteurs Septentrio (`firmware.rs`) : fait

Port C23 de `firmware.rs` (sauf la doublure `Simulator`, qui ne sert qu'aux essais et à
`--simulate-septentrio`) : `load_suf`, `sha256_hex`, `Identification::parse` (texte « lossy »,
`lines`, `trim` Unicode, invite `USB1>`, `BTreeMap` des champs, octets NUL gardés) et sa forme serde,
`UpgradeOptions`, `UpgradeReport` (serde, ordre des champs), `journal`/`journal_value`, `read_until`
(tampon de 4 096 octets par lecture, ce qui suit la réponse dans la même lecture est perdu comme en
Rust, troncature à 32 Kio au-delà de 64 Kio), `identify`, et `upgrade` (identification, produit et
version attendus, connexion `login` du firmware 4.15 avec mot de passe effacé par
`OPENSSL_cleanse` et masqué dans les messages, `exeResetReceiver, Upgrade, none`, envoi par blocs,
relecture toutes les 5 s jusqu'au délai). Fichiers : `station-majour/src/st_firmware.c`,
`mj_rxlink.h` (liaison partagée avec `firmware_unicore.rs`), `include/station/st_firmware.h`.

La procédure est écrite pas à pas comme le futur Rust, sur une liaison abstraite (`st_rxlink` :
lecture bornée par une échéance, écriture complète, attente) ; la liaison réelle est un
descripteur (socket ou port série) passé en non bloquant et servi par poll(2) sur
CLOCK_MONOTONIC. `st_fw_upgrade_start` fait tourner la procédure dans un fil POSIX et rend le
rapport dans la boucle libevent du demandeur (tube) ; `st_fw_job_cancel` l'abandonne au plus tôt
(comme l'abandon du futur). Rien ne l'appelle encore dans l'exécutable : `receiver_job.rs` et
`--upgrade-firmware` restent à porter.

| Rust | C | Cas |
|---|---|---|
| `Identification::parse` (puis serde) | `st_fw_ident_parse`, `st_fw_ident_json` | 6 000 (écho `$R: lif` en casses diverses, coupé, invites valides ou non — 8 et 9 caractères, espace, `3>`, `>` —, clés `product`/`hwplatform`/`firmware`/`serial` répétées, valeurs vides, `a:b:c`, espaces Unicode, UTF-8 invalide ou tronqué, octets RTCM, `\r` seul) |
| `UpgradeReport` (serde) et `journal` | `st_fw_report_json`, `st_fw_journal` | 1 500 (rapports tirés, champs absents ou non, chaînes à échapper, deux lignes de journal relues, date masquée) |
| `identify` et `upgrade` sur liaison simulée | `st_fw_identify`, `st_fw_upgrade` | 5 000 : chaque lecture rend le morceau suivant d'un script (1 octet à tout le flux), fin de script = fin de flux ; réponses plausibles mêlées (login accepté ou refusé avec le mot de passe en écho, `lgi`, prêt, refus « Not authorized » ou autre, bruit de 30 à 80 Kio avec un faux écho), délais nuls ou non, bloc de 0 à 11 octets, utilisateur, version et produit attendus, écriture n° k en échec (« Broken pipe ») ; rapport (durées masquées), octets écrits et morceaux restants comparés |
| `load_suf` sur vrai dossier | `st_fw_load_suf` | 1 203 (extensions et casses, dossier, lien, lien cassé, FIFO, `x.suf/`, `d/x.suf/.`, `x/..`, parent absent, fichier vide, 128 Mio exactement et 128 Mio + 1 en fichiers creux) |

Banc `banc/firmware.py` (dans `sans-reseau`) : le pilote Rust (`station-majour-oracle banc-fw sept`,
`firmware::upgrade` sur une `TcpStream` tokio) et le pilote C (`banc_firmware sept`, procédure dans
un fil, rappel dans la boucle libevent) parlent chacun à son faux récepteur scripté sur 127.0.0.1,
en même temps ; sortie, journal et octets reçus par le faux récepteur comparés. 29 scénarios,
92 comparaisons, 0 écart, 11 s : réussite, version attendue juste ou autre, fichier refusé
(version inchangée), version déjà installée, autre produit, produit en autre casse, sans produit,
récepteur muet, connexion coupée, 4.15 sans utilisateur, mauvais ou bon mot de passe, connexion
sans réponse, `exeResetReceiver` refusé, pas de « Ready », pas de retour après envoi (relecture
au bout de 5 s), retour à la seconde relecture (10 s), coupure franche pendant l'envoi (« Connection
reset by peer »), 70 Kio de bruit, réponse sans invite, sans version, faux écho avant le vrai, blocs
d'un octet, bloc nul, produit non UTF-8 avec NUL, fichier `.bin`, fichier vide, et les deux
pilotes contre la doublure `firmware::Simulator` du dépôt.

Preuves (`make normes-station-majour`, `asan-station-majour`, `valgrind-station-majour`, qui
passent aussi les deux bancs précédents) : corpus et bancs à 0 écart avec gcc-14 et clang 18,
sous ASan + UBSan et sous valgrind (150 cas par fonction, pilote C du banc sous valgrind). Fuzz
(60 s, libFuzzer) : `mj_fw_ident` (réponse à `lif, Identification`, 871 823 exécutions) et
`mj_fw_proc` (flux du récepteur pendant `upgrade`, liaison simulée, 85 159 exécutions), sans
plantage. Le contenu d'un `.suf` n'est jamais lu (envoyé tel quel) : rien à y fuzzer.

Défauts trouvés dans `firmware.rs` (non corrigés, reproduits à l'identique) :
1. **Mineur** — `firmware.rs:197-230` (`read_until`) : la lecture se fait par blocs de 4 096 octets
   et tout ce qui suit la réponse reconnue dans le même bloc est jeté ; une réponse qui arrive
   collée à la précédente (par exemple l'écho du `login` suivi de « Ready for SUF download ») est
   perdue, et l'étape suivante attend son délai. Reproduire : cas `smj_fw_proc` à un seul morceau
   contenant identification et « Ready » : le rapport dit « pas de « Ready for SUF download » ».
2. **Mineur** — `firmware.rs:58-69` (`load_suf`) : la taille est lue par `metadata` puis le
   fichier entier par `fs::read`, sans borne : un fichier qui grossit entre les deux est lu en
   entier.
3. **Mineur** — `firmware.rs:268-273` : le message « le récepteur est un « … » » reprend le produit
   non nettoyé (espaces, octets de contrôle et NUL du récepteur inclus dans le rapport et le journal).

### Firmware des récepteurs Unicore (`firmware_unicore.rs`) : fait

Port C23 de `firmware_unicore.rs` (sauf la doublure `Simulator` et `test_pkg`, qui ne servent
qu'aux essais et à `--simulate-unicore`) : `pkg_product`, `load_pkg`, `Version::parse` et
`build`, `packet` (XMODEM-1K, somme « − 1 », bourrage 0x1A puis zéros), `Options`, `Report`
(serde), `version`, `wait_byte` (lectures d'un octet), `wait_text`, `enter_bootloader` (`RESET`,
puis « T@ » ×8 avant chaque lecture de 20 ms, fenêtre de 4 Kio en minuscules), `leave_bootloader`,
`version_after_restart` et `upgrade` (renvois sur NAK, deux délais d'ACK au plus, CAN, EOT,
« backup succeed »). Même liaison, même fil et même rappel que `firmware.rs`
(`st_fwu_upgrade_start`). La ligne de journal écrite par `--upgrade-firmware` pour un paquet
Unicore (crates/station/src/lib.rs:778-789) est `st_fwu_journal` ; l'oracle et le pilote Rust la
reprennent telle quelle (fonction privée du binaire). Fichiers : `station-majour/src/st_firmware_unicore.c`,
`include/station/st_firmware_unicore.h`, essais `tests/h_unicore.c`, oracle `m_unicore.rs`.

| Rust | C | Cas |
|---|---|---|
| `pkg_product` | `st_fwu_pkg_product` | 3 000 (longueurs 0 à 0x200, nombre magique abîmé, noms vides, pleins sans NUL, non alphanumériques, octet tiré) |
| `Version::parse`, `build` | `st_fwu_version_parse`, `st_fwu_version_build` | 4 000 (lignes multiples, `;` multiples, guillemets répétés, sans virgule — `None` pour tout le texte —, champs vides, espaces Unicode, build vide, `+12`, 20 chiffres, `BuildBuild5`) |
| `packet` | `st_fwu_packet` | 1 500 (numéros 0 à 255, 0 à 1 100 octets) |
| `Report` (serde) et ligne de journal | `st_fwu_report_json`, `st_fwu_journal` | 1 500 |
| `version` et `upgrade` sur liaison simulée | `st_fwu_version_query`, `st_fwu_upgrade` | 3 000 (réponses dans l'ordre d'une mise à jour, retirées, ajoutées, fusionnées ou coupées ; ACK, NAK, CAN ; écriture en échec ; délais nuls ou non ; build attendu ou non ; 1 à 4 paquets) : tous les messages de la procédure sont atteints sauf « refusé trois fois » (au banc) |
| `load_pkg` sur vrai dossier | `st_fwu_load_pkg` | 1 202 (comme `load_suf`, plus en-tête absent, 64 Mio exactement et 64 Mio + 1) |

Banc (`banc/firmware.py`, mêmes pilotes, `unicore`) : 24 scénarios de plus (53 en tout,
175 comparaisons, 0 écart, 13 s) : réussite avec et sans build attendu, paquet corrompu
(« backup failed »), autre produit, produit en minuscules, build déjà installé, récepteur muet,
menu jamais atteint, « download to » absent, pas de NAK, CAN au paquet 2, quatre NAK, un NAK,
silence répété (deux délais d'ACK), un silence, vérification muette, pas de retour après
redémarrage, autre build relu, « backup succeed » et menu dans le même envoi (attente de 10 s,
reproduite), 301 paquets (numéro qui repasse par 0), mauvaise extension, en-tête absent, fichier
vide, et les deux pilotes contre la doublure `firmware_unicore::Simulator` du dépôt. Les « T@ »
répétés (au rythme des lectures de 20 ms) sont comptés en un dans le relevé des octets reçus.

Fuzz (60 s) : `mj_fwu_pkg` (en-tête, `VERSIONA`, paquet ; 984 949 exécutions) et `mj_fwu_proc`
(flux du chargeur pendant `upgrade` ; 180 105 exécutions), sans plantage.

Défauts trouvés dans `firmware_unicore.rs` (non corrigés, reproduits à l'identique) :
1. **Blocage (mineur, outil local)** — `firmware_unicore.rs:77` (`load_pkg`) : le fichier est lu en
   entier avant le contrôle de taille (64 Mio) : un chemin vers un très gros fichier remplit la
   mémoire, un tube nommé ou `/dev/zero` nommé `x.pkg` bloque ou épuise la mémoire. Seul
   `--upgrade-firmware` l'appelle, avec un chemin donné par le propriétaire : pas une faille,
   parité gardée. Reproduire : `mkfifo x.pkg`, `rtkc-station --upgrade-firmware x.pkg` (bloque).
2. **Mineur** — `firmware_unicore.rs:118` (`Version::parse`) : `it.next()?` rend `None` pour tout
   le texte dès qu'une ligne `#VERSIONA` n'a pas de virgule après le dernier `;`, même si une ligne
   suivante est valable. Reproduire : `Version::parse("#VERSIONA;x\n#VERSIONA;\"UM980\",\"R1\"\n")` → `None`.
3. **Blocage (10 s)** — `firmware_unicore.rs:392-408` : la réponse « backup succeed » et le menu
   qui la suit arrivent souvent dans la même lecture ; `read_until` jette le reste du bloc, puis
   `wait_text(MENU_PROMPT)` attend 10 s pour rien (scénario `u-meme-envoi`). Même cause que le
   défaut 1 de `firmware.rs`.

### Firmware du récepteur sur ordre du hub (`receiver_job.rs`) : fait

Port C23 de `receiver_job.rs` en entier (dossier de compilation `build-station14/`, `MJBUILD`) :
`check_order`, `file_name_ok`, `Job` et `JobResult` (lus comme serde : `from_value` pour la tâche,
avec les textes d'erreur de serde_json — `JsonUnexpected`, flottants écrits par zmij —, `from_slice`
pour un résultat, champs inconnus sautés comme `IgnoredAny` sans contrôle UTF-8 ; écrits comme
`to_vec_pretty`, champs dans l'ordre de la structure, dates `AutoSi`), `authorize_restart`,
`managed_firmware` (égalité de `PathBuf` par composants), `read_firmware`, `write_json`, `job_lock`
(`flock`, texte de `TryLockError`), `queue_job`, `ResultDirectory` (`create`, `admit_order`,
`pending`, `archive` ; les chemins `/proc/self/fd/N` du Rust deviennent des appels `*at(2)` sur le
dossier retenu), `run_pending` (au démarrage, bloquant, avant la boucle : `rtkc_station.c`,
avec le battement `WATCHDOG=1` toutes les 20 s si `NOTIFY_SOCKET`), `execute` (liaison
`tcp:hôte:port` résolue comme `TcpStream::connect`, ou port série ouvert comme serialport 4.10 —
`TIOCEXCL`, `flock`, `cfmakeraw`, `termios2`/`BOTHER`, textes d'erreur de nix 0.26.4, table copiée
de `Errno::desc` —, puis `st_fw_upgrade` / `st_fwu_upgrade` et la ligne de `firmware.jsonl`),
`receiver_job::run` sur la boucle libevent (`station-majour/src/st_rxjob_run.c`, emplacement 1 de
`mj_hub_post_json` ; `st_hub_run.c` ne rend plus `not_ported`), et `flash_local` dans un fil
(`st_bg_run`) avec la route `POST /api/maintenance/firmware` (`st_api.c`, `Maint::flash` dans
`st_maint.c` : état `flash` de `GET /api/maintenance`, maintenance occupée tant qu'il tourne).
Le port du récepteur des ordres est complété comme lib.rs (entrée série de la chaîne décrite,
sur une copie de la liaison). L'arrêt après la tâche écrite est `std::process::exit(77)` :
`st_sd_exit_now` (rien n'est noté dans l'état du programme, contrairement à `lifecycle::exit`).
Fichiers : `station-majour/src/st_rxjob.c`, `st_rxjob_run.c`, `include/station/st_rxjob.h` ; essais
`tests/h_rxjob.c` ; oracle `m_rxjob.rs` et `rj.rs` ; bancs `banc/rxjob.py` et `banc/maintfw.py`.

L'oracle compile `receiver_job.rs` **tel quel** (build.rs le recopie sans ses `//!` dans
`OUT_DIR`, `include!` dans un module dont un enfant atteint les fonctions privées ;
`archive_dir.rs` de même) ; seules `update::read_json` (recopiée à l'identique) et
`update::download` (jamais appelée par l'oracle) sont fournies à côté, car `pub(crate)`.

| Rust | C | Cas |
|---|---|---|
| `file_name_ok` | `st_rxj_file_name_ok` | 2 000 |
| `check_order` | `st_rxj_check_order` | 4 000 (signature d'une autre clé ou abîmée, clé vide, `kind`, champs retirés ou changés, tailles 0, 128 Mio, 128 Mio + 1, flottante, négative, SHA-256 en majuscules ou illisible, marques, noms, corps non objet) |
| `Job` (from_value, to_vec_pretty) | `st_rxj_job_from_value`, `st_rxj_job_pretty` | 4 000 (champs retirés ou de tout type, entiers aux bornes de i64, u64 et u32, flottants, dates RFC 3339 relâchées, seconde intercalaire, décalages, années 0000 et 9999, `proof` absente, nulle, objet incomplet, tableau de 3, 4 ou 5) |
| `JobResult` (from_slice) | `st_rxj_result_from_slice` | 4 000 (forme tableau de 6, 7 ou 8, champ en double, champ inconnu en double, valeur inconnue en UTF-8 invalide, `\ud800`, nombres et littéraux mal formés, fin en trop, texte tronqué, `1.0`, échappements dans les clés) |
| `authorize_restart` | `st_rxj_authorize_restart` | 2 624 (fenêtre, chaîne, liaison et sa chaîne, permission, cible et débit déduits de l'entrée série, clé absente, vide ou autre) |
| `managed_firmware` | `st_rxj_managed_firmware` | 2 000 (dossiers relatifs, `//`, `/./`, `..`, barre finale, autre identifiant) |
| `job_lock` puis `queue_job` sur vrai dossier | `st_rxj_job_lock`, `st_rxj_queue_job` | 1 200 (dossier absent, fichier ou lien, verrou tenu, lien, dossier, 0644 ou à deux liens, tâche ou marqueur déjà là, firmware déjà là, SHA-256 en majuscules, fichier hors du dossier) ; arbre relevé |
| `read_firmware` | `st_rxj_read_firmware` | 800 (lien, dossier, FIFO, fichier creux de 128 Mio et 128 Mio + 1, tailles fausses) |
| `ResultDirectory` | `st_rxj_results_*`, `st_rxj_admit_order`, `st_rxj_pending`, `st_rxj_archive` | 1 500 (dossier fichier ou lien, `history` dossier, fichier, lien ou lien cassé, résultats d'une autre chaîne ou d'un autre identifiant, noms `result-0`, `+5`, `05`, résultats dossier, lien, FIFO, de 64 Kio + 1, à deux liens dans `history` ou ailleurs, bornes d'inventaire réduites) ; arbre relevé |
| `run_pending` (sans récepteur) | `st_rxj_run_pending` | 1 200 (marqueur d'une tâche interrompue, illisible, tâche illisible ou FIFO, verrou non privé, fenêtre dépassée, autorisation refusée, firmware absent, en lien ou altéré, produit Unicore différent, port série absent, fichier ordinaire, dossier) ; résultat et arbre relevés |

Total : 23 324 cas de corpus, 0 écart. Bancs (dans `sans-reseau`, faux hub et faux récepteurs
de `banc/majour.py` et `banc/firmware.py`) : `banc/rxjob.py`, 31 scénarios et 192 comparaisons
(cycle complet Septentrio et Unicore : ordre, téléchargement, `job.json`, code 77, puis exécution
au redémarrage, `firmware.jsonl`, octets reçus par le récepteur, rapport et archivage ; signature
d'une autre clé, marque, champ différent, fenêtre future ou passée, sans clé, hors tunnel, rien,
ordre déjà lancé, empreinte, corps trop long, fichier absent (cinq essais), rapport refusé puis
accepté, tâche illisible au démarrage, dossier des tâches en fichier, résultat déjà archivé,
résultats en attente acceptés, 404, refusés, réessayés, tâche interrompue, fenêtre passée,
fichier altéré, récepteur injoignable, coupure pendant l'envoi) ; `banc/maintfw.py`, 7 scénarios
et 54 comparaisons (route fermée, jeton faux, sans confirmation, `confirm=TRUE`, extension, sans
nom, `..`, barre, corps vide, corps de 96 Mio + 1 ; Septentrio avec version attendue juste,
blanche, autre ; Unicore ; paquet sans produit ; récepteur muet ; second envoi et fermeture
pendant l'opération). Au banc `rxjob.py`, l'horloge de chaque vie part quand l'API répond, et
les nouveaux essais identiques d'un téléchargement sont comptés en un (leur nombre au moment du
relevé dépend de la vitesse, sous valgrind).

Preuves : `normes-station-majour` (gcc-14 et clang 18 : 82 556 cas de corpus, cinq bancs, 0 écart),
`asan-station-majour` (ASan + UBSan, fuites comprises : corpus et bancs, 0 écart, aucun rapport),
`valgrind-station-majour` (150 cas par fonction, bancs avec l'exécutable C sous valgrind : aucun
rapport), `normes-station-miseenroute` toujours à 0 écart (`st_maint.c` touché). Fuzz (60 s,
libFuzzer) : `mj_rx_order` (ordre du hub, 2 039 289 exécutions), `mj_rx_job` (`job.json` et
`result-<id>.json`, 1 628 477), `mj_rx_flash` (envoi de firmware depuis la page, puis la route
HTTP, 285 426), sans plantage.

Écarts voulus : aucun de sécurité (le Rust ouvre déjà tout sans suivre de lien). Non comparés :
le texte du journal quand l'inventaire est refusé (`{outcome:?}` du Rust, approché), et le code
de sortie après SIGTERM au banc de maintenance (le Rust meurt du signal, le C s'arrête proprement :
écart antérieur de l'exécutable, hors de ce port). Débits série non standard : `termios2` comme
serialport ; seul un port absent ou qui n'est pas un terminal est essayé (pas de vrai port).

Défauts trouvés dans `receiver_job.rs` (non corrigés, reproduits à l'identique) :
1. **Mineur** — `receiver_job.rs:350-352` (`check_order`) accepte un SHA-256 en majuscules
   (`is_ascii_hexdigit`), mais la comparaison après téléchargement (ligne 1196) et `queue_job`
   (ligne 311) comparent au texte en minuscules : un tel ordre est toujours refusé après le
   téléchargement (« fichier reçu différent du manifeste »). Reproduire : cas `smj_rx_queue` à
   SHA-256 en majuscules (« firmware différent de la tâche »).
2. **Mineur** — `receiver_job.rs:522-525` (`execute`) : toute erreur de la liaison, même pendant
   l'envoi, est rapportée `refused` « … ; rien n'a été envoyé », alors qu'une partie du fichier est
   déjà partie vers le récepteur. Reproduire : scénario `sept-coupure` du banc (faux récepteur qui
   coupe après 1 000 octets).
3. **Mineur** — `receiver_job.rs:1156` : `busy` est posé avant le contrôle et le téléchargement ;
   après un refus (téléchargement, empreinte, écriture), le même ordre n'est jamais réessayé tant
   que la station tourne (même défaut que `update.rs`, n° 2). Reproduire : scénario `absent`.
4. **Mineur** — `receiver_job.rs:225-237` (`write_firmware_new`) : un fichier de firmware écrit à
   moitié (erreur d'écriture ou de `sync`) reste sur le disque ; tout nouvel essai du même ordre
   échoue alors par « File exists (os error 17) ». Reproduire : cas `smj_rx_queue` à firmware
   déjà présent.

### Reste (non porté), exactement

| Partie | État |
|---|---|
| `manualupd.rs` | **fait** (voir « Mise à jour manuelle » ci-dessous) |
| `firmware.rs` | **fait** (voir « Firmware des récepteurs Septentrio » ci-dessus) ; doublure `Simulator` faite sur `travail/station-final` |
| `firmware_unicore.rs` | **fait** (voir « Firmware des récepteurs Unicore » ci-dessus) ; doublure `Simulator` faite sur `travail/station-final` ; `test_pkg` (aide des essais Rust) refaite dans le banc Python |
| `receiver_job.rs` (dont `run`, `run_pending` et `flash_local`), route `/api/maintenance/firmware` | **fait** (voir « Firmware du récepteur sur ordre du hub » ci-dessus) |
| `--upgrade-firmware`, `--simulate-*` de crates/station | **faits** sur `travail/station-final` |
| point 4 : `/api/setup/detect`, `/api/setup/survey`, `/api/setup/receiver/preview`, `/apply`, `/restore` | faits sur `travail/station-cli` (d56f272b), fusionnés dans `travail/station-final` |

### Fusion `travail/station-final`

Branche `travail/station-final` : `travail/station-cli` à 7d889d68 (tranche 1
`travail/station` déjà ancêtre), puis `travail/station-majour` (4fc2f147), puis les routes
`/api/setup/*` (`travail/station-cli`, d56f272b). Une seule porte des écritures de configuration
(`st_write_permit_*`, les `st_upd_permit_*` sont retirées), une seule vérification des signatures
(`st_update_canonical`/`st_update_verify` de st_keyrot.h, longueurs données ; les `st_upd_*`
doublons sont retirés), une seule interface de liaison au récepteur (`st_rxlink` de st_firmware.h ;
les liaisons en délai relatif de l'exécutable, de l'assistant, des essais et du fuzz passent par
l'adaptateur mince `st_rxlink_ms`, appelé sans conversion : comportements inchangés), `st_hub_run.c`
(`mj_hub_post_json` sur l'API d'appel générique `st_hub_call`, origine et jeton pris au client),
une seule structure `st_later` (rappel de coupure de la mise à jour manuelle ajouté à celle de
l'appairage), une seule sortie `lifecycle::exit` dans l'exécutable (`st_sd_exit`). Dossiers de
compilation : tout sous `c_port/build-station16/<module>` (`ST16BUILD`), cible Cargo commune
`ST16CARGO` (`/tmp/essai-0/station16-target`).

Non-régression sur la fusion (cfb0d384, plus les deux corrections ci-dessous), dans l'espace de
noms réseau sans sortie (`unshare -rn … station-miseenroute/banc/sans-reseau`), gcc-14 et clang 18
en `-std=c23 -Wall -Wextra -Wpedantic -Werror` sans avertissement, ASan + UBSan fuites comprises :

| Cible | Corpus (0 écart) | Bancs (0 écart) |
|---|---|---|
| tranche 1 (gcc, clang, ASan ; corpus par un tube) | 746 437 | — |
| `normes`/`asan-station-reseau` | 175 300 | API 751, alertes 87, hub 70 |
| `normes`/`asan-station-rinex` | 1 076 | — |
| `normes`/`asan-station-chaines` | 22 000 | 53 |
| `normes`/`asan-station-diag` (lancé seul : `sd_storage` lit la place libre) | 27 702 | 471 |
| `normes`/`asan-station-miseenroute` | 30 400 | 344 |
| `normes`/`asan-station-appairage` | 48 000 | 336 |
| `normes`/`asan-station-cli` (routes `/api/setup/*` comprises) | 49 000 | 1 780 |
| `normes`/`asan-station-majour` | 82 556 | update::run 76, manualupd 111, receiver_job 192, maintenance 54, firmware 175 |
| `valgrind-station-majour` (en entier) | 4 652 | 76 + 111 + 192 + 54 + 175, aucun rapport |
| `valgrind-station-cli` (en entier, suppressions de d56f272b) | 1 800 | 1 780, aucun rapport |

Corrections faites à la fusion : `test_station_diag` ne se liait plus depuis que l'API appelle
l'assistant de l'exécutable (station-cli, puis chaînes et rinex) : il reçoit maintenant les mêmes
bibliothèques que `test_station_cli`. Sous valgrind, le scénario `s-bruit` du banc firmware
(70 ko de bruit avant l'identification) dépassait côté C le délai d'identification du banc (1,5 s) :
ce seul scénario a un délai de 30 s sous valgrind, pour le Rust et le C (sans valgrind, 1,5 s).

### Commandes de firmware et lanceur (point 7, fin) : fait

Branche `travail/station-final`. Port C23 des dernières commandes de `crates/station/src/lib.rs`
et du Rust qu'elles appellent ; aucun fichier Rust du dépôt n'est modifié.

| Commande | Port C |
|---|---|
| `--upgrade-firmware <f.suf\|f.pkg>` (`upgrade_firmware`) | `st_cli_upgrade_firmware` (station-cli/src/st_cli_rx.c) : extension comme `Path::extension`, `load_suf`/`load_pkg`, cible (`receiver_target`), confirmation, `RxLogin::load`, liaison série ou TCP (`st_rxlink_fd`), `firmware::upgrade` (`st_fw_upgrade`) ou `firmware_unicore::upgrade` (`st_fwu_upgrade`, `--expect-version` « R4.10Build20739 » ou « 20739 »), journal `firmware.jsonl`, compte rendu, codes 0, 2, 6, 7 |
| `--simulate-septentrio`, `--simulate-unicore` (`simulate_receiver`) | `st_cli_simulate_firmware` : doublures `firmware::Simulator` et `firmware_unicore::Simulator` (`run`, `bootloader`, `serve`) en E/S bloquantes bornées par poll(2), une connexion après l'autre, version installée gardée ; SIGTERM/SIGINT : tout est libéré puis le signal est relevé, comme le Rust qui en meurt |
| `--launcher-guard` (`update::launcher_guard`) | `st_upd_launcher_guard` (station-majour/src/st_update.c) : `VersionDirectory::versions`, verrou privé, versions `current` et `previous` retenues (descripteurs hérités ≥ 64, F_DUPFD), dossier `history`, puis `exec /bin/bash script --native-guarded …` |
| chien de garde de l'assistant (`setup::run` : `WatchdogKeepalive::start`) | `st_keepalive_start` (station-diag) sur la boucle de l'assistant, toutes les 20 s, premier battement tout de suite, sans libsystemd (`sd_notify` déjà écrit à la main) |

Banc `station-cli/banc/firmware.py` (dans `sans-reseau`, appelé par les cibles
`*-station-cli` avec `cli.py`) : doublures Rust et C conduites par la même conversation (octets
reçus comparés au bit près : identification, refus, téléchargement juste ou faux, XMODEM-1K avec
paquet à somme fausse, EOT, menu, déconnexion, RST), `--upgrade-firmware` Rust contre doublure
Rust et C contre doublure C (sorties, codes, journal masqué des durées), erreurs (fichier absent,
vide, extension, en-tête Unicore, `--device`, `--tcp` injoignable, identifiant Septentrio
illisible, `--expect-version` illisible ou trop grand, confirmation refusée, entrée non UTF-8),
`--launcher-guard` (script de banc qui note ses arguments et la cible de chaque descripteur reçu ;
versions présentes, absentes, non exécutables, lien hors dossier, nom invalide, binaire lien ou à
deux liens, verrou public, `history` fichier, base relative ou fichier), chien de garde (datagrammes
reçus sur un socket chemin ou abstrait, rien sans `NOTIFY_SOCKET`). `normes-station-cli` (gcc-14 et
clang 18), `asan-station-cli` et `valgrind-station-cli` en entier : corpus 49 000 cas (valgrind
1 800), banc `cli.py` 1 780 comparaisons, banc `firmware.py` 280 comparaisons, 0 écart, aucun
rapport ; `normes`/`asan-station-majour` repassés (st_update.c) : 82 556 cas et bancs, 0 écart.
Fuzz `scl_doublure_fw` (octets reçus par les deux doublures, fichier attendu compris, délais ramenés
à 1 ms) : 218 592 exécutions en 90 s (et 248 644 en 120 s avant intégration), aucun plantage.

Défauts du Rust vus (non corrigés, reproduits) :

1. **Mineur** — `firmware.rs:475-500` (`Simulator::run`, doublure d'essai) : les octets arrivés
   dans la même lecture que la ligne `exeResetReceiver, Upgrade, none` ne comptent pas dans le
   fichier ; ils sont relus ensuite comme des commandes. Reproduire : envoyer la commande et le
   début du fichier d'un seul `write`.
2. **Mineur** — `crates/station/src/lib.rs:834` (`simulate_receiver`) : le fichier attendu est lu en entier sans
   borne (`std::fs::read`), contrairement à `load_suf` (128 Mio) et `load_pkg` (64 Mio). Doublure
   d'essai seulement.

## Inventaire de la Station (consolidation `travail/station-final`)

Recherche faite sur 1107455d dans tout le C de la Station (`c_port/station*`,
`c_port/include/station`) : `not_ported`, `501`, « pas encore portée », « non porté »,
`ST_VALID_TRANCHE2`, puis chaque module Rust de `crates/station-core/src`, `crates/station/src`
et des fichiers partagés `crates/*.rs` comparé à son port C, et chaque tâche de fond lancée par
`station_core::run` (lib.rs) et `rtkc_station::main` comparée à ce que lance l'exécutable C
(`station-reseau/bin/rtkc_station.c`, `station-cli/src/st_cli.c`).

| Rust | C | État |
|---|---|---|
| `actionsession`, `advice`, `archive_dir`, `autonomous`, `backoff`, `capacity`, `config`, `config_file`, `correction`, `correction_intent`, `crosscheck`, `etats`, `fluxhist`, `garde`, `key_rotation*`, `mode`, `position`, `position_report`, `records`, `reports`, `rinex`, `settings` (+ `apply`, `view`), `sigqual`, `sky`, `state`, `ubxcfg` | `station/src/` (tranche 1), `station-rinex/` | fait |
| `api`, `hub` (+ `telemetry`), `monitor`, `notify`, `snmp`, `uiauth`, `pipeline`, `lifecycle` | `station-reseau/` | fait ; `GET /api/flux/*` ne rend 501 que si l'exécutable ne fournit pas `fluxhist` (il le fournit toujours) ; aucune route n'est plus marquée `not_ported` |
| `input` (dont entrées **série**), `output`, `localcaster`, `complete`, `receivers`, `hotplug` (**branchement à chaud**), `devices`, boucle `route` et registre `raw_tx` de lib.rs | `station-chaines/` | fait |
| `pilier`, `system`, `backup` (**rclone**), `agents` (+ `coordinate`, `observation`), `diag` (+ `host`, `kernel`, `network`, `receiver`, `redact`), `storage_inventory`, `storage_control`, `local_control` | `station-diag/` | fait, sauf les trois branchements ci-dessous |
| `setup`, `maintenance`, `rxlogin`, `rtkbase`, `osupdate` | `station-miseenroute/` | fait |
| `pairing`, `enrollment`, `webrelay` | `station-appairage/`, `station-cli/src/st_enroll_run.c` | fait |
| `apply`, commandes de `crates/station/src/lib.rs` | `station-cli/` | fait |
| **mises à jour** : `update`, `manualupd`, `firmware`, `firmware_unicore`, `receiver_job` | `station-majour/` | fait |
| `sync` (`Recover`, `RecoverRw` : verrous empoisonnés repris) | — | sans objet : le C tourne sur une seule boucle libevent, sans verrou ni panique |
| **boucles de fond** de `run` : `monitor`, `agents`, `etats`, `diag`, `sigqual`, `fluxhist`, `hotplug`, `hub`, `backup`, `notify`, `snmp`, `manualupd::confirm`, `receiver_job::run_pending` | `rtkc_station.c` (minuteurs et événements libevent) | lancées ; `pilier::run` : voir ci-dessous |
| `crates/storage_lease.rs` (`ProducerLeases::from_environment`, premier appel de `main`) | `station/src/st_storage_lease.c` | **fait** (étape 2) |
| `agents::telemetry_summary` dans la télémétrie vers le hub (`hub/telemetry.rs`, `body["agents"]` si le hub annonce `agents`) | fonction portée et comparée (`sd_ag_engine`), jamais appelée par `st_hub_run.c` | **fait** (étape 2) : `st_hub_run.c` |
| `agents::collect` : liaison au hub (`linked`, `fleet_context` lu comme `FleetContext`, verdict de `position_check`) | `st_sd.c` donne toujours « configuré, pas relié », sans contexte du réseau | **fait** (étape 2) : `st_hub_link_agents_view`, `st_ag_fleet_parse` |
| `pilier::run` branché sur `raw_tx(reference)` et `raw_tx(chaîne)` | tâches créées (`st_sd.c`), mais aucune trame ne leur est remise (`st_sd_pilier_frame` n'est appelée que par les essais) | **fait** (étape 2) : `st_chaines_raw_watch` |
| `ST_VALID_TRANCHE2` (message « validation de la section [hub] … pas encore portée ») | `st_config_validate` ne le rend plus jamais | code mort, sans effet |

La colonne « C » des quatre dernières lignes décrit l'état à 1107455d ; l'étape 2 (ci-dessous) les
a portées. Il ne reste rien de non porté dans la Station.

### Étape 2 : les derniers branchements (fait)

| Rust | Port C | Preuve |
|---|---|---|
| `storage_lease::ProducerLeases::from_environment` (`crates/storage_lease.rs`), premier appel de `rtkc_station::main`, avant `--launcher-guard` | `st_storage_leases_from_environment` (`station/src/st_storage_lease.c`), appelé en tête de `st_cli_main` : mêmes refus et mêmes textes (`Error: …`, code 1), dossier ouvert composant par composant (`O_NOFOLLOW`, « . » ignoré, « .. » refusé), 0700 à l'utilisateur effectif, porte `maintenance-gate.lock` tenue le temps d'entrer, un `flock(LOCK_SH)` par jeu de données dans l'ordre des octets, contrôle `/proc/self/fd/<dossier>/<id>.lock`, `FD_CLOEXEC` retiré ; les fils qui ferment leurs descripteurs (`rclone` de la sauvegarde et des envois RINEX, commandes du diagnostic) gardent les baux, comme les fils du Rust | banc `station-cli/banc/baux.py` (appelé par les cibles `*-station-cli`) : 43 cas d'environnement (variables absentes, seules, vides, non UTF-8, chemins relatifs, racine, « . », « // », « .. », lien, fichier, 0755 ; listes vides, doublons, `maintenance-gate`, 64/65 octets, 128/129 noms, 8 192/8 193 octets ; bail absent, 0644, lien, deux liens, dossier ; porte absente, 0640, fermée en exclusif ; données en maintenance ; erreur d'argument et `--launcher-guard` après le refus) et deux stations en marche (`--simulate-ublox`) : baux ouverts, hérités (sans `O_CLOEXEC`), porte relâchée, baux rendus à la sortie ; fuzz `st_lease` |
| `hub/telemetry.rs` : `body["agents"] = agents::telemetry_summary()` si le hub annonce `agents` | `st_hub_run.c` (`st_ag_telemetry_summary(st_agents_report())`) | banc `station-reseau/banc/hub.py`, scénarios `agents`, `agents-flotte-fausse`, `agents-flotte-indisponible` : corps de la télémétrie comparé (nombre de pas masqué), présence du résumé vérifiée des deux côtés |
| `agents::collect` : `HubObs { configured, linked: state == "ok", fleet: from_value::<FleetContext>(resources["fleet_context"]) sauf `unavailable`, position_verdict }` | `st_hub_link_agents_view` (`st_hub_run.c`), `st_shared_hub_agents`, `st_ag_fleet_parse` (`station-diag/src/st_agents.c` : défauts serde, champs inconnus ignorés, formes objet et tableau, `u32` exacts), relevé de `st_sd.c` | corpus `sd_ag_fleet` (oracle `station-diag`, 3 035 cas : 1 192 contextes lus, 1 843 refus) ; banc `hub.py` : `GET /api/agents` comparé (contexte du réseau, note du coordinateur, constat « position » né du verdict `moved` du hub) ; fuzz `sd_flotte` |
| `pilier::run` : `raw_tx(reference).subscribe()`, `raw_tx(chaîne).subscribe()` (`Lagged => continue`) | `st_chaines_raw_watch` (`station-chaines/src/st_chaines.c`, même file de 512 trames que les autres abonnés), `st_sd_pilier_tasks`, `st_sd_pilier_stream`, `st_sd_pilier_task_frame`, branchés par `rtkc_station.c` | banc `station-diag/banc/diag.py`, scénario `pilier-flux` : deux flux RTCM simulés (`station-diag-oracle flux-pilier`, MSM7 et éphémérides) rejoués par deux entrées fichier ; sans position de la référence, note « position de ref inconnue … » ; avec elle, solution de la ligne de base ; `/api/pilier` comparé (chiffres de la solution remplacés par leur type) et arrivée vérifiée des deux côtés |

Écarts voulus (étape 2) :

- un texte du contexte du réseau qui porte un octet NUL (`"\u0000"`) fait refuser tout le contexte
  côté C (les textes du moteur des agents sont des chaînes C) ; le Rust le garde. Rien n'est tiré
  de tel dans le corpus. Mineur : le contexte vient du hub, il n'est qu'affiché ;
- un verdict de `position_check` porteur d'un NUL est vu comme un verdict autre que `moved` (seule
  valeur lue par le Rust) : même comportement.

Correction en passant : un relevé des agents incomplet (mémoire épuisée) n'était pas rendu
(fuite) ; il l'est maintenant avant d'abandonner le pas.

### Étape 3 : en-tête de licence (fait)

Chaque fichier C (`.c`, `.h`, `.inc`) créé par l'équipe (ajouté depuis 526c13b et absent de
526c13b : 308 fichiers, dont les deux de l'étape 2) commence par :

```
/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
```

Les trois générateurs de tables l'écrivent aussi (`station-oracle --tables-unicode`,
`station-oracle --tables-idna`, `station-diag-oracle tables-casse`) ; leur régénération redonne
`st_unicode_tables.h`, `st_idna_tables.h` et `st_casse_tables.h` à l'octet près (`cmp`).
`st_nixdesc.inc` et `st_pow10.h` ont été recopiés à la main une fois (pas de générateur dans le
dépôt) ; l'interface engendrée par `gen_ui.py` n'est jamais versionnée.

## Données Vigie propres à la Station C (13/12/2026)

Décision du propriétaire du 13/12/2026 (« on construit tout ») : les données de la maquette Vigie
qui manquaient sont produites **en C seulement** (`station-reseau/src/st_vigie.c`,
`include/station/st_vigie.h`, routes dans `station-reseau/src/st_api_vigie.inc`). Le Rust ne
change pas et reste l'oracle : aucune réponse comparée ne change (routes nouvelles seulement, le
Rust y répond 404), `make test-station-reseau` reste à 0 écart.

- **Réglages propres au C** : `vigie.json` (dossier de la configuration), jamais `station.toml` (le
  Rust le lit avec `deny_unknown_fields` : une clé de plus l'empêcherait de redémarrer après un
  retour arrière). `GET /api/vigie/settings` ; `POST /api/vigie/settings` (corps JSON partiel,
  mot de passe de la Station, chaque changement noté au journal des états, sujet « Station »).
- **Historiques gardés 182 jours** : dossier `historiques/`, un fichier JSONL par série, une ligne
  `{"t":<ms Unix>,…}` par seau de 5 minutes complet (au moins 25 relevés de 10 s : rien n'est
  gardé des 5 premières minutes après un démarrage). Écritures groupées (un ajout par fichier et
  par seau), purge à 182 jours au démarrage puis chaque jour, fichier borné à 16 Mio (réduit aux
  trois quarts, lignes anciennes d'abord). Réglage `historiques` (vrai par défaut : rien de
  personnel, données déjà calculées) ; le passer à faux efface tout le dossier.

| Route | Réponse | Unités |
|---|---|---|
| `GET /api/vigie/settings` | `historiques` ; `journal_acces` (faux par défaut) ; `code` (code court, 3 à 9 caractères A-Z, 0-9, « - », ou null) ; `labels` {chaîne : libellé, 40 octets au plus, 8 au plus} | booléen, texte |
| `GET /api/vigie` | `code` (réglage, sinon premier point de montage NTRIP, sinon null), `code_source` (`reglage`, `point_de_montage` ou null), `receivers` (chaînes configurées), `max_receivers` (4, mode pro ; indiqué à la page, pas imposé), `pipelines[]` {`id`, `label`, `mountpoint`, `receiver`} (`receiver` : matériel annoncé par le récepteur dans son dernier 1033, lu avant toute réécriture : `model`, `firmware`, `serial`, `antenna`, `antenna_serial` (null si vide), `seen_ms` ; null tant que le récepteur n'a rien annoncé, remis à null au changement d'entrée), `host` {`serial`} (numéro de série du Raspberry Pi lu dans `/proc/device-tree/serial-number`, null ailleurs) | texte, nombre |
| `GET /api/records/push?limit=50` | `outputs[]` (une par sortie rinex) : `pipeline`, `index`, `push` (dépôt rclone ou null), `journal` (`ok`, `absent` : aucun envoi encore, `unreadable` : lien, droits…), `report` {`complete` (faux si seule la fin du journal a été lue), `sent`, `failed`, `unreadable_lines`, `last_ok_utc`, `last_failure` {`at_utc`, `file`, `error`} ou null, `recent[]` {`at_utc`, `file`, `to`, `state` (`sent` ou `failed`), `error`} (les plus récents d'abord, 500 au plus)} ; `tail_bytes` (seuls les 512 derniers Kio de `push.jsonl` sont lus). Lecture seule de `push.jsonl` (écrit par l'envoi RINEX) ; les fichiers pas encore envoyés ne sont pas listés | texte, nombre |
| `POST /api/outputs/reconnect` (mot de passe) | `reconnected` : nombre de sources NTRIP relancées (celles qui attendaient leur prochaine tentative repartent tout de suite, attente remise à zéro ; une sortie connectée n'est pas touchée ; aucun réglage changé) | nombre |
| `GET /api/backup?limit=50` | `configured` (`[backup]` réglé), `running`, `every_h`, `keep`, `local`, `remote` (copie locale, dépôt rclone), `journal` (`ok`, `absent`, `unreadable`), `report` {`complete`, `ok`, `failed`, `unreadable_lines`, `backups[]` (les plus récentes d'abord) : `at_utc`, `ok`, `file`, `size`, `files`, `skipped`, `local`, `remote`, `error`} ; lecture de la fin de `backups.jsonl` (512 Kio) | octets, nombre |
| `POST /api/backup/now` (mot de passe) | 202 `started` ; 409 `backup_not_configured` ou `backup_running` ; 503 `backup_start_failed` avec la raison (clés de chiffrement illisibles, mémoire, minuteur) quand elle n'a pas pu démarrer ; une erreur pendant la sauvegarde se lit ensuite dans `GET /api/backup`. La sauvegarde suivante repart de la fin de celle-ci. Restaurer reste hors de la page : la Station n'a jamais la clé qui déchiffre | |
| `POST /api/records/purge` (mot de passe) {`older_than_days` (1 à 36 500), `confirm` (doit valoir vrai)} | `deleted[]` {`pipeline`, `index`, `day` (AAAAMMJJ), `bytes`, `error`}, `kept[]` {`pipeline`, `index`, `day`, `reason` (`push_pending` : un fichier attend son envoi ou a échoué ; `push_journal_unreadable` ; `day_unreadable`), `unsent[]` (50 noms au plus)}, `bytes` (libérés), `before_day` (jours supprimés : avant celui-ci, UTC) ; le jour en cours n'est jamais touché, liens et autres noms ignorés ; une sortie RINEX envoyée vers un dépôt garde tout jour dont un fichier n'a pas de ligne d'envoi réussi dans `push.jsonl` ; noté au journal des états | octets |
| `GET /api/vigie/access?days=30` (mot de passe, même en lecture) | journal des accès à la page, **donnée personnelle désactivée par défaut** (réglage `journal_acces`) : `enabled`, `days`, `keep_days` (30), `dropped` (adresses non notées au-delà de 256 par heure), `entries[]` {`t` (heure, ms Unix), `ip`, `first_ms`, `last_ms`, `requests`, `session` (connecté), `relayed` (passé par un relais)} ; une ligne par adresse et par heure dans `historiques/acces.jsonl`, écrite quand l'heure est finie, gardée 30 jours  ; désactiver ce réglage l’efface ; désactiver `historiques` n’y touche pas (chaque réglage n’efface que ses propres données) ; activation et désactivation notées au journal des états. À indiquer dans la politique de confidentialité de l'installation | ms Unix, nombre |
| `GET /api/pilier/history?chain=&hours=24` | `points[]` : `t`, `chain`, `src` (`pilier` : ligne de base RTK avec un récepteur de référence ; `spp` : calcul autonome, précision métrique), `enu_m` [est, nord, haut], `sigma_enu_m`, `fixed_pct`, `state` ; `hours` (1 à 4 368), `step_s` (300), `keep_days` (182), `enabled` | m (au 0,1 mm), %, ms Unix |
| `GET /api/hub/history?hours=24` | `points[]` : `t`, `mean_ms`, `max_ms`, `n` (échanges répondus), `fail` (échanges sans réponse) ; `rtt_ms` (moyenne des 10 derniers échanges, en mémoire), `usual_ms` (médiane des moyennes des 7 derniers jours) ; la lecture longue des événements (`wait_s`) n'est pas comptée | ms |
| `GET /api/flux/disponibilite?days=30` | `chains[]` : `id`, `availability_pct`, `down_s`, `cuts`, `longest` {`from_ms`, `to_ms`, `s`} ; `days[]` : `day` (AAAA-MM-JJ, UTC), `availability_pct`, `down_s`, `cuts`, `longest` ; `days` (1 à 182, jour en cours compris). Critère de fluxhist (octets reçus pendant le pas de 10 s ; coupure : plus de 40 s sans réception) ; une ligne par chaîne et par jour dans `disponibilite.jsonl`, écrite à minuit UTC et à l'arrêt (au moins une heure de relevés) ; un arrêt de la Station dans la journée compte comme coupure | %, s, ms Unix |
| `GET /api/flux/constellations?chain=&hours=24` | `points[]` : `t`, `chain`, `cn0` {`G`, `R`, `E`, `C`…} (à chaque relevé de 10 s, meilleur signal de chaque satellite au-dessus de 15°, moyenne par constellation ; moyenne des relevés du seau de 5 min), `sats` {…} (nombre moyen de satellites comptés) ; `elevation_min_deg` (15) | dB-Hz (au 0,1) |
| `GET /api/flux/skymap?chain=&hours=24` ou `?chain=&days=30` | `chains[]` : `id`, `cells[]` {`az`, `el` (bord inférieur de la case de 10° × 10°), `cn0` (moyenne du meilleur signal de chaque satellite à chaque relevé), `n` (relevés)} ; `hours` (1 à 24, en mémoire, perdu au redémarrage) ou `days` (1 à 182 : un résumé par chaîne et par jour UTC dans `ciel.jsonl`, écrit à minuit et à l'arrêt, plus le jour en cours) | degrés, dB-Hz |

Preuves : contrôles propres au C dans `station-reseau/tests/c_vigie.c` (purge à 182 jours au jour
près, borne de taille, liens et noms refusés, seau incomplet jamais écrit, désactivation qui
efface, réglage relu) ; banc de l'API (`vigie_c` : routes absentes du Rust, présentes en C,
aucune écriture pendant le banc) ; libFuzzer `sr_vigie` (vigie.json, lignes d'historique, état
du contrôle de position) et `sr_http` (graines des routes nouvelles).

## Une seule Station : programme unique (14/12/2026)

Propre au C (AGENTS.md § 1, « une seule Station ») ; le Rust ne change pas et reste l'oracle de
chaque édition. Inventaire, étapes et décisions : `docs/migration-c/inventaire-station.md` ;
exploitation : `docs/exploitation/station-unique.md`. Cinq branches empilées :

| Branche | Fonction | Fichiers |
|---|---|---|
| `travail/station-c23-programme-unique` | un seul programme ; l'édition d'origine (« provenance ») est lue au démarrage : `mode-transition/legacy-edition`, nom d'appel `rtkc-station-master`, service systemd (sous systemd seulement) ; Master dès qu'une trace le dit | `station/src/st_provenance.c`, `include/station/st_provenance.h`, `station-cli/src/st_cli.c` (`st_cli_main_unique`), `station-reseau/bin/rtkc_station.c`, `station-reseau/reseau.mk` (copie `rtkc-station-master`) |
| `travail/station-c23-pro-auto` | `ST_MODE_AUTO` : sans clé `mode`, pro dès deux récepteurs (toutes les chaînes, entrées `chain` exclues), jamais écrit dans `station.toml` | `station/src/st_config.c`, appels de `st_edition_mode` |
| `travail/station-c23-majour-unique` | une ancienne Master accepte aussi la publication « station » (signature, empreinte, architecture, version exigées) | `st_prov_update_edition`, `station-majour/src/st_manualupd.c`, `st_update_run.c` |
| `travail/station-c23-nom-unique` | nom affiché unique, « mode pro » dans les messages, interface selon le mode | `st_prov_nom`, `st_prov_texte`, `station-reseau/ui_unique.py` |
| `travail/station-c23-paquet-unique` | un paquet, un service ; `mettre-a-jour.sh` du paquet C, retour arrière | `station-paquet/mettre-a-jour.sh`, `station-paquet/construire.sh`, `station-paquet/banc/unique.sh` |

Les comportements du programme unique ne sont posés que par l'exécutable
(`st_mode_auto_set(true)`, `st_prov_unique_set(true)` dans `main`) : les essais de parité, qui
appellent les fonctions sans eux, gardent le comportement exact du Rust de chaque édition. Les
bancs, qui lancent le vrai programme, vérifient les écarts voulus puis les ramènent au Rust :
`api.py` (remplacements de `ui_unique.py` appliqués au Rust ; mode pro automatique de la
configuration du banc, deux récepteurs), `manuelle.py` (scénario « programme unique »).

Essai de bout en bout (installations Master et Station simulées, programmes Rust d'origine, vrai
lanceur, vrai service, faux systemctl/sudo/runuser, faux `install.sh`) :

```sh
gcc-14 -std=c23 -O1 -Iinclude -I. station-paquet/banc/faux_recepteur.c build/libgnss_engine.a build/libgnss_codec.a -lm -o faux_recepteur
unshare -rn python3 -I station-miseenroute/banc/sans-reseau bash station-paquet/banc/unique.sh \
  build/rtkc-station <cargo>/release/rtkc-station <cargo>/release/rtkc-station-master ./faux_recepteur
```

### Écart voulu avec le Rust pour la navigation RINEX

Le fichier de navigation range les trois groupes de santé Galileo dans l'ordre E1B,
E5a, E5b. La lecture d'un fichier RINEX conserve les bits déjà rangés. Pour GLONASS,
l'heure de trame est donnée en secondes de semaine UTC. Le message 1020 fournit le
créneau de trame. À défaut, l'écriture se fonde sur l'époque de l'éphéméride. La
version 3.05 comporte quatre lignes de suite, avec les drapeaux inconnus laissés vides.
Voir les tables de navigation Galileo et GLONASS des formats [3.04](https://files.igs.org/pub/data/format/rinex304.pdf),
[3.05](https://files.igs.org/pub/data/format/rinex305.pdf) et
[4.02](https://files.igs.org/pub/data/format/rinex_4.02.pdf).

Dans `pr_nav` et `pr_nav_sbas`, le banc contrôle et compte ces valeurs avant de
rétablir leur représentation historique pour comparer tous les autres octets.
`c_engine2c.c` contrôle directement les colonnes sur des éphémérides fabriquées,
dont un mercredi UTC et une trame distincte de l'époque orbitale.
