# Salle blanche — ce qui a été lu

Règle : ne jamais lire le code de vbsd (millipede-vbs-service), ni
`patches/vbsd/`, ni `patches/vbsd-alternative/`, ni `docs/vbs.md`, ni
`docs/variante/`, ni une note interne, ni
`deploy/docker/vbsd.Dockerfile`.

Lu pour l'étape 8-A, le 19 novembre 2026 :

- `note de travail interne` (branche `origin/travail/mission`), en entie
- `AGENTS.md`
- `CHANGELOG.md`, en-tête et rubrique « À venir » (pour y ajouter une ligne)
- `bench/mrtklib/Dockerfile` : dépôt et commit de MRTKLIB seulement
  (pas le Dockerfile vbsd)
- `crates/hub/Cargo.toml` et `crates/gnss-vrs/Cargo.toml` : noms des paquets
  et du binaire `gnss-sim`
- `crates/hub/src/bin/gnss_sim.rs` : en-tête d'usage de `network`, analyse
  des arguments (durée 3600 s, pas 30 s par défaut), présence du rove
  seulement quand aucune option n'est donnée
- `crates/gnss-engine/src/sim.rs` : une ligne, le début par défaut
  `Epoch::from_utc(2026, 10, 31, 10, 0, 0.0)`
- `crates/gnss-vrs/src/repetition/fabrique.rs` : en-tête, options, et le
  format de la ligne CSV (`writeln` de l'état)
- `crates/gnss-vrs/src/repetition/mod.rs` : `fenetre` (secondes du jour)
- MRTKLIB `f4d5a02` (dépôt h-shiono/MRTKLIB, hors vbsd) : `CMakeLists.txt`
  (cible statique `mrtklib`) et `include/mrtklib/mrtk_time.h` (`epoch2time`)

Pas lu en 8-A : le corps de `netrtk.rs`. Une recherche de noms de champs
avait affiché des lignes isolées (`iono_m`, `sigma_iono_m`).

Lu pour l'étape 8-B, le même jour, uniquement le cœur autorisé :

- `crates/gnss-engine/src/netrtk.rs` : réduction, combinaisons, liaison
  (voie large, filtre et fixation de voie étroite, corrections), pas la
  fermeture des triangles au-delà de ce qu'il faut pour savoir que `ferme`
  n'est pas encore porté
- `crates/gnss-engine/src/ar.rs` : `ArConfig` et ses seuils par défaut
- `crates/gnss-engine/src/baseline.rs` : `l2w_unreliable`, `same_signal`
- `crates/gnss-engine/src/lambda.rs` : décomposition, recherche, taux de
  réussite, quantiles
- `crates/gnss-engine/src/models.rs` : géométrie, Saastamoinen, Niell,
  marée de degré 2 et 3, soleil et lune
- `crates/gnss-engine/src/obs.rs` : unités (code en mètres, phase en cycles)
  et l'en-tête
- MRTKLIB : `satpos`, `eph2pos`, `seleph` (Galileo : toe futur refusé),
  `readrnx`, `ecef2pos`

Lu ensuite pour fermer l'écart de portée (toujours le 19 novembre) :

- `crates/gnss-engine/src/eph.rs` : position képlérienne, horloge polynomiale,
  relativité −2 r·v/c², choix de l'éphéméride (`max_age` 7 200 s, F/NAV
  avant I/NAV sans préférence I/NAV)
- `crates/gnss-engine/src/time.rs` : `fold_week`, `gmst`, `julian_centuries_tt`
- `crates/gnss-engine/src/tides.rs` : étape 1 de la marée IERS (en phase,
  hors phase, l⁽¹⁾) et `solid_tide` ; les tables de l'étape 2 n'ont pas
  été recopiées (leur effet différentiel sur 10 km est négligeable ici)
- `crates/gnss-engine/src/products.rs` : emplacement des éléments dans le
  RINEX de navigation (`sqrt_a`)
- `crates/gnss-vrs/src/repetition/mod.rs` : `coordonnees.csv` et le repère
  chargé pour un réseau simulé
- `crates/gnss-vrs/src/preuve.rs` : `placer` (repère publié, décalage
  d'antenne H/E/N) — pour savoir quelle position l'oracle met dans la portée
- `crates/gnss-engine/src/netrtk.rs` : `validate_integers`, voie large,
  maintien
- `crates/gnss-engine/src/ar.rs` : en-tête de la chaîne de validation,
  éligibilité d'un arc (`arc_epochs`)

Lu pour fermer les lignes de début d'arc et pour l'étape 8-C, le même jour :

- `crates/gnss-engine/src/netrtk.rs` : `corrections_from`, `process`,
  `close`, `held`, construction du maillage, `delaunay` (en-tête et
  le tri des triangles)
- `crates/gnss-vrs/src/repetition/fabrique.rs` : écriture du CSV et
  `station_du_coeur` (lecture seule)
- `crates/gnss-engine/src/ar.rs` : le maintien du PPP (`hold_min_epochs`),
  pour le distinguer de celui du réseau
- `bench/vbs-alternative/banc.py` : noms des cas courte / moyenne / longue
  (distances), pas les patchs
- `bench/vbs-alternative/README.md` : rôle du banc
- `crates/hub/src/bin/gnss_sim.rs` : options `network` (`net=`, `rover=`)

Pas lu : le service VRS au-delà de la fabrique et de `placer`, la Station,
`crates/hub` au-delà de l'usage de `gnss-sim`, ni aucun fichier de la liste
noire. `patches/vbsd-alternative/` n'a pas été ouvert.

Lu pour le cas long, les huit lignes et l'en-tête public, le même jour :

- `crates/gnss-engine/src/netrtk.rs` : `corrections_from` (parcours, signe,
  composition des entiers, saut d'une base sans satellite tenu)
- `crates/gnss-engine/src/lambda.rs` : `partial_start`, échec du bootstrap
- `crates/gnss-vrs/src/repetition/fabrique.rs` : la colonne non dispersive
  est `nondisp_m + tropo_model_m`
- `crates/gnss-vrs/src/repetition/mod.rs` : `Jeu::simule`, `lire_coordonnees`
  (ordre des stations)
- `crates/gnss-net-ffi/include/gnss_net.h`, `src/lib.rs` et `src/contexte.rs`
  de la branche `travail/moteur-reseau-c` (via `gh`, pas un checkout) :
  signatures, disposition de `GnssNetRecord`, `nondisp_m` du fichie
- `bench/vbs-alternative/banc.py` : la durée 4 500 s et le pas 1 Hz du cas
  long, pas les patchs

Le crate Rust `gnss-net-ffi` n'est pas dans cet arbre de travail et n'a
pas été modifié. Rien de la liste noire n'a été ouvert.

Lu ensuite pour l'en-tête et les journées réelles, toujours en lecture
seule :

- `crates/gnss-net-ffi/include/gnss_net.h` de
  `origin/travail/moteur-reseau-c`, par `git show`, recopié tel quel
- `crates/gnss-vrs/src/preuve.rs` : la liste des stations du réseau `rgp`
  (AGDE, SET1, MTP2, et les autres), pour la reconnaître dans le dossier
- les en-têtes RINEX du dossier local de relevés `vrs-donnees` (pas, noms,
  positions approchées). Rien n'y a été écrit. Rien n'a été téléchargé.

Lu pour la ligne de suite de l'en-tête, toujours en lecture seule :

- `crates/gnss-engine/src/products.rs` : libellé « SYS / # / OBS TYPES »,
  treize champs à partir de la colonne 7, suite si la colonne 0 est blanche
- `crates/gnss-codec/src/sat.rs` : `sys_from_letter` (quelles lettres
  ouvrent un système)
- les en-têtes du dossier local de relevés `vrs-donnees-1hz`
  (12 octobre, 08:00–08:59, pas 1 s). Rien n'y a été écrit.

Lu pour la première époque divergente du 3 octobre, toujours en lecture
seule, sans modifier le Rust :

- `crates/gnss-engine/src/netrtk.rs` : voie large, fixation de voie
  étroite, `validate_integers`, `corrections_from`, temps de
  verrouillage
- `crates/gnss-engine/src/lambda.rs` : taux de réussite, `partial_start`,
  `erfc`
- `crates/gnss-engine/src/eph.rs` : `select`, validité de deux heures
- `crates/gnss-engine/src/products.rs` : bits LLI (saut, demi-cycle)
- `crates/gnss-vrs/src/preuve.rs` : `decalage_inscrit`, `placer`
- `crates/gnss-vrs/src/repetition/rejeu.rs` : arcs de verrouillage
- les observations décompressées dans `/tmp` seulement. Les dossiers
  `vrs-donnees` et `vrs-donnees-1hz` n'ont pas été écrits.

Suite par un agent (terminal du PC), 19/11/2026 au soir, toujours en lecture seule et sans rien de
vbsd (ni son code, ni `patches/vbsd/`, ni `patches/vbsd-alternative/`, ni les documents de la liste
noire) :

- `crates/gnss-engine/src/netrtk.rs` (branche de #272) : `band_pairs`, `band_plan`,
  `select_signals`, `best_signal_pair` (la paire de fréquences du réseau) ;
- `crates/gnss-vrs/src/preuve.rs` : `bandes_de` (bandes connues d'une station : les phases « L »
  de l'en-tête) ;
- `git diff` de `crates/gnss-engine/src/products.rs` entre #264 et #272 (correctif SBAS de #225) ;
- les en-têtes RINEX de SET1, AGDE et MTP2 des onze journées, et les premières époques de leurs
  observations décompressées dans `/tmp/mnet-reel` (déjà préparées par un agent) ;
- les scripts d’un agent laissés dans `/tmp` de WSL (`rejouer-jours.sh`, `cmpnet.py`,
  `coords-obs.py`, `prep-reel.sh`).

Le 20/11, pour la marée : `crates/gnss-engine/src/tides.rs` (`solid_tide`, `solid_tide_iers`, ses
essais), `models.rs` (`sun_moon_ecef`, `day_of_year`), `time.rs` (`julian_centuries_tt`, `gmst`,
`to_utc`, table des secondes intercalaires) et `netrtk.rs` (`reduce`, `narrow_lane_fix`,
`validate_integers`). Traces temporaires dans des copies locales du Rust et du C, jamais
commitées. Rien de vbsd.

Le 20/11 au soir, lot E (socle C23 sur c_port, un agent), rien de vbsd ni des documents de la
liste noire : `c_port/` (README, `compat.h`, `ge_time.c`, `ge_products.c` : `ge_parse_rinex_nav`,
`ge_eph.c` : `ge_nav_store_insert`, `ge_models.c` et `gc_geo.c` : `ge_geodetic_from_ecef`) ;
MRTKLIB `f4d5a02` (clone dans `/tmp` seulement) : `mrtk_time.c` (`epoch2time`, `gpst2time`,
`time2gpst`, `timeadd`, `timediff`), `mrtk_coords.c` (`ecef2pos`), `mrtk_mat.c` (`dot`),
`mrtk_nav.c` (`satno`), `mrtk_rinex.c` (`decode_eph`), les bornes de PRN de `mrtk_foundation.h` ;
`crates/hub/src/bin/gnss_sim.rs` (en-tête d'usage de `network`) ; `crates/gnss-engine/src/netrtk.rs`
et `models.rs` : seulement l'appel `Geodetic::from_ecef` et sa définition. Aucun fichier Rust
modifié.

Suite du lot E (oracle séparé, parité au bit près), même jour, toujours rien de vbsd :
`crates/gnss-vrs/src/repetition/fabrique.rs` (en entier), `repetition/mod.rs` (`Fichier`,
`Jeu::simule`, `Jeu::charger`, `lire_coordonnees`, `fenetre`, `sod`, `gps_galileo`),
`preuve.rs` (`Publie`, `Points`, `bandes_de`, `codes_de`, `calibration_de`, `decalage_inscrit`,
`placer`, `lire_obs`, `lire_texte`), `netrtk.rs` (`reduce`, `SatCorrection`, `held`,
`delaunay`, `NetCore::new`, `process`, `close`, `corrections_from`), `models.rs`
(`Geodetic`) ; `c_port/include/gnss_engine/ge_netrtk.h`, `c_port/vrs/src/gv_preuve_lire.c`
(`gv_placer`, `gv_bandes_codes`), `c_port/oracle-vrs/Cargo.toml`. Aucun fichier Rust modifié
(l'oracle est un projet à part, `c/rtkc-net/oracle/`).
