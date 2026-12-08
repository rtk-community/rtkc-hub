# VBS+ : inventaire de départ (étape 0)

Écrit le 21/11/2026, branche `travail/vbs-plus`, partie de `origin/travail/c-port-vrs-2`
(commit `526c13b3`). Mission : `note de travail interne` (branche `travail/mission`),
avec son complément du 21/11.

Ce document dit, pour chaque idée de la mission, **ce qui existe déjà**, **où**, et **ce qui
manque**. Aucune ligne de code n'est écrite à cette étape. Les chemins partent de `c_port/`
sauf mention contraire.

## En bref

- **Le socle est solide** : le cœur réseau (`ge_netrtk`), la surveillance des bases (`ge_bases`),
  la fabrication de la station virtuelle (`gv_synthese`, `gv_champ`), les tuiles et le contrôle de
  pente (`gv_tuiles`), la station témoin (`gv_temoin`) et le simulateur (`ge_simnet`) sont en C,
  prouvés identiques au Rust. Le VBS+ peut s'appuyer dessus sans les modifier.
- **Ce qui manque pour la mission**, par ordre d'importance :
  1. **aucune intégrité par signal** : tout est jugé par base entière, par liaison ou par
     triangle ; rien par couple (base, constellation, fréquence, PRN) ;
  2. **aucune garantie de continuité de phase** quand la base d'ancrage change : la station
     virtuelle saute sans le dire au rover ;
  3. **pas de flux continu en C** : le service C répond une époque puis ferme ; la cadence, la
     règle des 3 s et le fichier d'état (contrat 22) n'existent qu'en Rust ;
  4. **pas de banc en C** : aucun banc ne mesure le taux de fix ou les fausses fixations en C ;
     le banc par tranche de distance existe en Python et en Rust seulement ;
  5. **le simulateur n'a pas tous les scénarios durs** demandés (saut d'horloge satellite,
     multitrajet sur une base, dérive lente d'une base, saut de cycle sur un seul signal) ;
  6. **la variance d'interpolation est calculée mais ne sert à aucune décision** ;
  7. **le Doppler et le rapport signal/bruit ne sont utilisés par aucun calcul** (et le
     simulateur ne produit pas de Doppler).
- **Données réelles** : il n'y en a presque pas dans le dépôt (deux extraits de quelques
  époques). Les jours du RGP et les 12 jours de C-4 sont sur le PC du propriétaire, hors dépôt.
  Le banc de l'étape 1 sera donc **simulé** ; le réel passera par le protocole de fin de mission.
- **Un blocage matériel** : `gcc-14` n'est pas installé sur ce PC (gcc 13.3 et clang 18
  seulement). Voir « Décisions pour le propriétaire ».

## 1. Les PR citées par la mission

« Dans la base » = le code de la PR est contenu dans `origin/travail/c-port-vrs-2` (vérifié par
`git merge-base --is-ancestor`).

| PR | Sujet | Dans la base | Porté en C | Ce que le VBS+ en retient |
|---|---|---|---|---|
| #267 | VBS par tuiles hexagonales, contrôle de pente | oui | oui (`gv_tuiles`, `gv_pavage`) ; le banc (`tuiles/banc.rs`) non | la ligne de référence « VBS actuel » ; seuil de 2 cm d'écart prévu ; un flux partagé n'est sûr qu'à 2–3 km |
| #272 | station virtuelle = point sans antenne | oui | oui (`gv_synthese`, `composer`) | la calibration de l'ancre est déjà retirée ; convention `ADVNULLANTENNA` |
| #259 | liaisons de surveillance des bases du bord | oui | oui (`ge_net_config` : `surveillance_links`, `surveillance_only`) | une liaison de surveillance n'est dans aucun triangle : jamais servie |
| #254, patch 0017 | base mise de côté jamais servie en `NEAR` | oui (Rust, hub, patch du caster) | non (hub et caster) | la liste des bases écartées est publiée par le service Rust continu ; à reprendre côté sortie |
| #258 | flux fermé après 3 s sans époque valide | oui (Rust) | **non** (`repetition/reseau.rs`) | règle à reprendre dans la sortie VBS+ (étape 4) |
| #261 | 1005/1006 à la coordonnée qualifiée (`qualified.rs`) | **non** (branche `travail/normalisation-1005`) | non (hub, jugé non portable) | hors de portée du C ; le VBS+ part des positions des bases que lui donne le réseau |
| #260 | 1033, `ADVNULLANTENNA`, ARP à 0 | **non** (branche `travail/antenne-1033`) | la convention de sortie, oui (`gv_trames_station`) ; `antenna.rs` non | la convention de sortie est déjà appliquée par les tuiles |
| #220 | constante de fermeture retirée du champ | oui | oui (`gv_erreurs_triangle`) | à ne pas refaire : la médiane par constellation est déjà retirée |

Le patch 0017 est `patches/caster/0017-nearest-leave-ineligible-base.patch` : c'est un patch du
**caster**, pas de vbsd. Seule la description de la PR #254 a été lue.

## 2. Idée par idée

### 2.1 Banc de mesure par tranche de distance (étape 1)

| | |
|---|---|
| **Existe** | `bench/vbs-alternative/` (Python, pilote des programmes Rust) : réseaux simulés, cas à 5, 10, 18, 23, 28, 33, 42, 50, 57 km, trois atmosphères, voies A (base proche), E (VRS), F (tuiles) ; métriques : taux de fix, fausses fixations (5 et 10 cm), médiane et 95 % en plan et en hauteur, première fixation. `bench/vrs/repetition/` : rejeu d'un jour réel en temps réel (Docker), une cible à la fois. |
| **Existe en C** | le simulateur `ge_simnet` (triangle, grille, grille clairsemée, graine fixe, vérité exacte) ; le rover d'évaluation `ge_baseline` (RTK époque par époque : position, fixé ou non, ratio, sigma) ; `ge_sigma_hu` ; la recette complète « simuler → altérer → cœur réseau → surveillance → vérité » dans `engine/tests/h_netrtk.c` (`run_common`). |
| **Manque** | un banc **en C** ; les tranches 0–5, 5–10, 10–15, 15–20, 20–30, 30–40, 40–50, > 50 km ; le RMS (les bancs actuels donnent médiane et 95 %) ; le compte des bascules de base et des trous de flux ; la règle « fausse = plus de 3σ ou plus de 5 cm ». |
| **Scénarios durs** | disponibles : base qui saute (`GE_MOTION_STEP`), gradient ionosphérique (`grad_east`, `grad_north`), onde et bosse ionosphériques (`wave`, `bump`), masque d'élévation, saut de cycle périodique (tous les signaux d'un satellite), coupure de flux (une station sans mesure à une époque). **Absents du simulateur**, à fabriquer dans le banc en altérant les mesures en mémoire (`ge_sim_next_epoch` le permet) : saut d'horloge d'un satellite, multitrajet sur une base, dérive lente d'une base (quelques mm/min), saut de cycle sur un seul signal, rapport signal/bruit variable, Doppler. |

### 2.2 Score de confiance par (base, constellation, fréquence, PRN) (étape 2)

| | |
|---|---|
| **Existe** | `ge_bases` : juge **la base entière** (déplacement d'antenne vu par au moins 3 liaisons d'accord, seuil 10 cm, maintien 150 s, retour après 1 800 s de calme). `ge_netrtk` : détecte les sauts par **(liaison, satellite)** (sans géométrie et Melbourne-Wübbena, drapeau de saut, recul du temps de verrouillage) et remet à zéro le couple fautif. `ge_sigqc` : qualité par **station et par bande** sur une fenêtre (multitrajet de code, sauts pour 1 000 mesures, complétude). `ge_l2w_unreliable` : le seul défaut de récepteur connu du code (UM980 : ne pas utiliser GPS L2W). |
| **Manque** | tout état par (base, PRN, signal) ; l'écart d'un signal au consensus des voisines ; la cohérence avec les éphémérides (les sauts d'horloge satellite ne sont pas détectés) ; l'usage du rapport signal/bruit ; un module **public** de détection de sauts (sans géométrie, Melbourne-Wübbena, code-porteuse existent, mais en fonctions internes de `ge_netrtk.c`, `ge_ppp.c`, `ge_sigqc.c` : il faudra les réécrire dans `vbs-plus/`, sans toucher à ces fichiers). |
| **« D159 » de l'UM980** | introuvable dans notre code et nos documents autorisés. Le mot n'apparaît que dans le titre d'un commit du côté vbsd (`6de10d63`, « filtre firmware D159 (Build11833/13504) »), **non ouvert** (salle blanche). Sans description publique de ce défaut, le VBS+ ne peut pas le coder : voir « Décisions ». |

### 2.3 Quarantaine d'un couple, avec hystérésis (étapes 2 et 2 ter)

| | |
|---|---|
| **Existe** | des hystérésis à d'autres échelles : base (`ge_bases`, machine à quatre états), zone du témoin (`gv_garde` : 3 fausses sur 10, retour après 1 800 s et 20 époques justes), tuile (marge de 1 km), retour au flux partagé (600 s sous la moitié du seuil). Dans `ge_netrtk`, un couple (liaison, satellite) fautif est remis à zéro, sans mémoire. |
| **Manque** | la quarantaine par (base, PRN, signal) : entrée immédiate, compteur de confiance qui remonte peu à peu, sortie après N époques stables. N est à **mesurer** au banc. |

### 2.4 Masque d'élévation et poids selon la distance (étape 2)

| | |
|---|---|
| **Existe** | masque fixe du cœur réseau (10°), 15° pour la résolution des entiers ; le rover d'évaluation pondère déjà selon l'élévation. |
| **Déjà mesuré** | #267 a essayé un masque d'élévation de la **sortie** (15° et 20°) et le retrait des seuls satellites trop pentus : les deux **augmentent** les fausses fixations (le rover a moins de satellites pour se contrôler). À retenir : ne pas refaire cet essai tel quel ; le VBS+ devra le remesurer seulement sous une forme différente (dépendante de la distance). |
| **Manque** | un masque et des poids qui varient avec la distance rover–bases. |

### 2.5 Moteur d'état en double différence (complément B)

| | |
|---|---|
| **Existe** | `ge_netrtk` rend, par liaison et par satellite, la **simple différence entre bases** : ionosphère (`iono_m`), part non dispersive (`nondisp_m`), modèle de troposphère (`tropo_model_m`), leurs écarts-types, et le drapeau « fermé ». `ge_link_epoch_double_differences` en tire les doubles différences. Le retard humide zénithal est estimé par station (`zwd_a_m`, `zwd_b_m`). `ge_net_core_corrections_from` cumule les corrections depuis une base maîtresse. |
| **Manque** | un **filtre dans le temps** (Kalman) de ces résidus par paire de satellites, avec leur variance : aujourd'hui chaque époque est indépendante côté fabrication ; la séparation troposphère (zénithal + fonction de projection) par paire de bases : le cœur ne publie que la part non dispersive globale et un zénithal par station ; la covariance entre satellites. |

### 2.6 Interpolation sur triangles vérifiés, avec variance (complément B)

| | |
|---|---|
| **Existe** | `gv_champ` : choix du triangle, interpolation linéaire ou par moindres carrés, **variance d'interpolation calculée** (`sigma_iono_m`, `sigma_nondisp_m`, `sigma_tropo`) et publiée dans l'en-tête `X-VBS-Quality`. `gv_juger` : refuse hors maillage, triangle ouvert, moins de 7 satellites ou moins de 4 fermés par côté. |
| **Manque** | la variance **n'entre dans aucune décision** ; elle n'accompagne pas chaque correction jusqu'au rover ; pas de règle « la correction n'est ajoutée que si elle dépasse son propre bruit ». |

### 2.7 Test de fermeture des triangles (complément C.1)

| | |
|---|---|
| **Existe** | `ge_netrtk` (`close_epoch`) : fermeture sur les **entiers** (voie large puis voie étroite), par satellite, comparée au mode de la constellation ; un échec remet à zéro les couples fautifs et marque le triangle (`failures`). `gv_erreurs_triangle` calcule la fermeture en mètres après retrait de la constante par constellation (#220). |
| **Manque** | une fermeture en **mètres** sur les résidus, avec une tolérance mesurée ; l'attribution de la faute à un couple (base, PRN, signal) plutôt qu'à une liaison ; le contrôle quand la constellation a moins de 3 satellites (aujourd'hui : pas de contrôle). |

### 2.8 Sauts de cycle à la source (complément C.2)

| | |
|---|---|
| **Existe** | par liaison dans `ge_netrtk` : saut sans géométrie (seuil 5 cm, croissant avec le temps écoulé), saut Melbourne-Wübbena (6σ ou 3 cycles), drapeau de saut, recul du temps de verrouillage. Par station dans `ge_sigqc` (seuil 8 cm). |
| **Manque** | la détection **par base seule** (avant toute différence) ; la cohérence code-porteuse par signal ; le contrôle Doppler contre la dérivée de la phase : le Doppler est lu dans les mesures mais **aucun calcul ne s'en sert**, et le simulateur n'en produit pas. |

### 2.9 Garde du témoin (complément C.4)

| | |
|---|---|
| **Existe** | `gv_temoin` : RTK de contrôle sur les trames réellement servies ; `gv_garde` retire une **zone** (un triangle) après 3 fixations fausses sur 10 (plus de 5 cm en plan ou 10 cm en hauteur) ou un biais moyen de 3 cm / 5 cm ; retour après 1 800 s. `gv_tuiles` refuse alors la tuile (règle `TEMOIN`). `gv_biais_site` retire le biais propre au site du témoin. |
| **Limites connues** | le témoin voit mal un déplacement **lent** (`docs/vrs/essai-repli.md`) ; il recrée sa ligne de base dès que la station virtuelle bouge de plus de 1 cm, donc toute bascule du VBS+ le fait repartir de zéro. |
| **Manque** | la bascule « tuile coupée → mode proximité » pilotée par le témoin dans un flux continu en C ; la preuve au banc sur un biais lent. |

### 2.10 Biais lisse (complément C.5)

| | |
|---|---|
| **Existe** | le gradient et l'onde ionosphériques du simulateur ; le contrôle de pente de #267, qui prévoit l'écart du pire satellite. |
| **Déjà mesuré** | sur données réelles (`docs/vrs/preuve-donnees-reelles.md`), trois journées-cibles sur trente ont une fausse fixation de 11 à 14 cm, en rafales courtes à 4–6 satellites ; **ni le gradient, ni la fermeture, ni le résidu d'interpolation ne les distinguent** des fixations justes. C'est le cas le plus dur de la mission. |
| **Manque** | les scénarios « biais lent et cohérent » au banc (base qui dérive de quelques mm/min, gradient non modélisé) ; un détecteur qui les voit **avant** la fausse fixation. `ge_series` (analyse de séries de positions, sauts et tendances) peut aider pour la dérive d'une base. |

### 2.11 Courte distance (étape 3)

| | |
|---|---|
| **Existe** | le repli sur la base la plus proche (envoi `GV_ENVOI_REPLI`) ; la station personnelle à la position du rover ; la convention d'antenne des tuiles (1005 = 1006, hauteur 0, 1033 = 1008 = `ADVNULLANTENNA  NONE`). |
| **Déjà mesuré** | à 5 et 10 km (#267, simulation) : le VRS fixe 94 % sans fausse fixation, la base seule 86 %. |
| **Manque** | une règle explicite « à courte distance, pas d'interpolation inutile » ; le choix de la base **la plus fiable** (et non la plus proche) ; la pondération des satellites hauts. À noter : en mode VRS (hors tuiles), le C n'émet ni 1033 ni 1008, et le service Rust continu émet le 1033 de la base d'ancrage : deux conventions coexistent, le VBS+ devra n'en garder qu'une. |

### 2.12 Moyenne distance (étape 3)

| | |
|---|---|
| **Existe** | l'interpolation plane dans le triangle ; la correction d'altitude de la troposphère (`gv_tropo_ecart_altitude`) ; la sonde du retard humide par station (`gv_humide`, diagnostic seulement, rien n'est réinjecté). |
| **Déjà mesuré** | 18–33 km (#267, simulation) : VRS 89,6 % fixé et 8 fausses pour 10 000 époques fixées ; à 42 km, 72 % et 308 fausses ; au-delà de 50 km, hors maillage, non servi. Sur données réelles, Marseille garde un biais de hauteur de −21 mm : le retard transporté depuis une ancre 167 m plus haut. |
| **Manque** | la pente ionosphérique locale **filtrée** ; l'échelle de hauteur troposphérique **ajustée** (elle est fixe aujourd'hui) ; l'usage des bases voisines au-delà du triangle (la méthode par moindres carrés existe mais n'a pas été remesurée depuis #220). |

### 2.13 Bascule sans saut de phase (étapes 3 et 3 bis)

| | |
|---|---|
| **Existe** | des hystérésis de **choix** (tuile, station personnelle, base la plus proche à 1 km près). |
| **Manque, et c'est le point le plus net de l'inventaire** | la station virtuelle recopie les mesures de sa base d'ancrage, y compris le temps de verrouillage et le drapeau de saut. Quand l'ancre change (autre triangle, autre sommet le plus proche), l'ambiguïté de la phase virtuelle saute **sans que le rover en soit averti**. L'horloge virtuelle (une médiane par époque) peut aussi changer de constellation de référence d'une époque à l'autre. Rien ne conserve une référence de phase commune. Le VBS+ doit donc tenir lui-même cette référence. |

### 2.14 Alignement des époques (complément D)

| | |
|---|---|
| **Existe** | `ge_net_core_process` accepte qu'une station n'ait pas de mesure à une époque ; le service Rust continu attend une base en retard (`--attente-s`). Si la base d'ancrage manque, `gv_synthese` ne rend rien (pas d'ancre de repli). |
| **Manque** | l'alignement avant l'encodeur ; l'extrapolation bornée par une tolérance ; la règle « omise, jamais inventée ». |

### 2.15 Sortie RTCM, cadence, journal (étape 4)

| | |
|---|---|
| **Existe** | les encodeurs 1005, 1006, 1008, 1033 et MSM7 (`gv_trames_station`, `ge_msm7_encode`) ; en tuiles, les messages de station toutes les 10 s et tout de suite à un rover qui arrive ; le contrat du caster (`GET /lat/lon/alt`, en-têtes `X-VBS-Rule`, `X-VBS-Station`, `X-VBS-Quality`, 404 avec la règle du refus). |
| **Manque en C** | **le flux continu** : `gv_service` répond une seule époque (1005 + MSM7) puis ferme ; pas de cadence, pas d'horodatage régulier, pas de règle des 3 s. `gv_service_tuiles_epoque` fabrique bien une époque par rover, mais sans couche réseau ni horloge. |

### 2.16 Télémétrie et fichier d'état (complément E)

| | |
|---|---|
| **Existe (Rust)** | contrat 22, `crates/gnss-vrs/src/etat_service.rs`, schéma `rtkc.reseau.etat/1` : bases, liaisons, triangles, témoins, tuiles (dont `pente_cm`), rovers (`servi_par`, `regle`), charge. |
| **Manque** | il n'est **pas porté en C** (`--etat-service` répond « non porté ») ; les champs du VBS+ n'existent pas : taux d'époques en fix, transitions de base et de régime, rejets par (base, PRN, signal), résidus de fermeture, variance d'interpolation, verdicts du témoin. Règle du contrat : ajouter des champs, n'en retirer ni n'en renommer aucun. |

## 3. Les modules C sur lesquels le VBS+ s'appuie

| Module | Rôle pour le VBS+ | Entrée principale |
|---|---|---|
| `ge_simnet`, `ge_sim`, `ge_simatmo` | réseaux et rovers simulés, vérité exacte, graine fixe | `ge_simnet_simulate`, `ge_sim_next_epoch` |
| `ge_netrtk` | maillage, entiers entre bases, simples et doubles différences, fermetures | `ge_net_core_process`, `ge_link_epoch_double_differences`, `ge_net_core_corrections_from` |
| `ge_bases` | base mise de côté par ses voisines | `ge_surveillance_bases_noter`, `_ecartee`, `_zone_ecartee` |
| `gv_champ`, `gv_synthese` | interpolation et fabrication de la station virtuelle (la ligne « VRS actuel ») | `gv_juger`, `gv_servir`, `gv_synthetiser` |
| `gv_tuiles`, `gv_pavage` | la ligne « VBS actuel » | `gv_service_tuiles_epoque` |
| `gv_temoin` | RTK de contrôle sur la sortie | `gv_temoin_calculer`, `gv_garde_noter` |
| `ge_baseline`, `ge_ar`, `ge_lambda` | rover d'évaluation du banc | `ge_baseline_process_pair` |
| `ge_eph`, `ge_models` | positions des satellites, troposphère, géométrie | `ge_eph_state`, `ge_niell_mapping`, `ge_saastamoinen_zenith` |
| `ge_obs`, `gnss_codec` | mesures et trames RTCM | `ge_msm7_encode`, `gv_trames_station` |

Construction : `c_port/vbs-plus/` aura **son propre Makefile**, qui lie
`build/libgnss_vrs.a`, `build/libgnss_engine.a` et `build/libgnss_codec.a` construites par
`c_port/Makefile` (inchangé), avec les mêmes options (`-std=c23 -Wall -Wextra -Wpedantic -Werror
-ffp-contract=off`), plus ses propres cibles `normes`, `test`, `asan` et `fuzz`.

Comme le VBS+ est du code nouveau, sans équivalent Rust, il n'a **pas d'oracle Rust** : ses
essais sont des essais propres au C (valeurs attendues calculées à la main ou tirées de la vérité
du simulateur). C'est un écart à la règle 7 de `REGLES.md`, à inscrire dans le README du dossier.

## 4. Lignes de référence déjà publiées

Ces chiffres viennent du banc Python/Rust de #267 et #272 ; l'étape 1 les **remesurera en C**,
sur ses propres réseaux, avant toute amélioration.

| Régime | Voie | Fixées | Fausses fixations | Plan médian | Source |
|---|---|---|---|---|---|
| courte (5 et 10 km), simulé | base seule | 86,4 % | 0 | 11,2 mm | #267 |
| courte, simulé | VRS | 94,1 % | 0 | 9,5 mm | #267 |
| moyenne (18–33 km), simulé | base seule | 55,2 % | 0 | 14,2 mm | #267 |
| moyenne, simulé | VRS | 89,6 % | 32 sur 43 200 époques | 12,5 mm | #267 |
| moyenne, simulé | VBS, tuiles de 10 km | 89,2 % | 9 pour 10 000 fixées | 12,5 mm | #267 |
| 42 km, simulé | VRS | 72,2 % | 308 | 18,6 mm | #267 |
| 22–32 km, réel (RGP, 30 s) | VRS | 67 à 84 % | 0 à 1 par cible | — | #272 |

## 5. Ce qui a été lu (registre de salle blanche)

Lu : `AGENTS.md` ; la mission ; `c_port/REGLES.md` (branche `travail/c-port-reseau`) ;
`c_port/README.md` ; `c_port/Makefile` ; les en-têtes et sources de `c_port/engine/`,
`c_port/vrs/`, `c_port/include/` ; `crates/gnss-vrs/src/` ; `crates/hub/src/qualified.rs`
(commit `f0e9e28a`) ; `docs/vbs/vbs-rtkc.md` ; `docs/vbs/salle-blanche.md` ;
`docs/vrs/preuve-donnees-reelles.md`, `docs/vrs/essai-repli.md` ; les **descriptions** des PR
#267, #272, #259, #254, #258, #261, #260 et #220 ; `bench/vbs-alternative/README.md` et les
en-têtes de nos scripts de banc.

Jamais ouverts : le code de vbsd, `patches/vbsd*`, `docs/vbs.md`, `docs/variante/`,
une note de l'ancien dépôt, `docs/vbs/alternative-moyenne-distance.md`, les branches
`variante/*` et `travail/vbs-alternative-moyenne-distance`, le code de l'ancien caster.

Vu sans être ouvert : le **titre** du commit `6de10d63` (recherche du mot « D159 » dans les
titres de commits) ; le nom du fichier `patches/caster/0017-…` et la liste des noms de
`patches/`.

## 6. Décisions pour le propriétaire

1. **`gcc-14` manque sur ce PC.** La règle impose gcc-14 **et** clang 18. Trois choix :
   (a) l'installer (`sudo apt install gcc-14 valgrind`, une connexion aux serveurs Ubuntu, que la
   mission m'interdit de faire moi-même) ; (b) travailler avec clang 18 seul et le noter comme
   écart, la vérification gcc-14 étant faite plus tard ; (c) autre machine. Sans réponse, l'étape 1
   se fait en (b), avec gcc 13 en `-std=c2x` comme second avis non officiel.
2. **Défaut « D159 » de l'UM980** : notre code ne le connaît pas, et sa seule trace est du côté
   vbsd, que je ne lis pas. Pour le traiter, il me faut une description publique (note du
   constructeur, ou quelques lignes de votre main : quel signal, quel symptôme, quelles versions
   de firmware). Sinon il sera noté « non traité ».
3. **Données réelles** : rien d'utilisable dans le dépôt. L'étape 1 sera simulée ; le réel
   attendra le protocole pour C-4. Si vous voulez que je mesure aussi sur du réel, il faut me
   désigner un dossier de données déjà téléchargées **dans** le dossier de travail (je ne lis
   aucun autre dossier du PC).
4. **Pas d'oracle Rust pour le VBS+** (code nouveau) : écart à la règle 7 du port C, à valider.
