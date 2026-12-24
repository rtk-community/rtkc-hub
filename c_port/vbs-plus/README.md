# c_port/vbs-plus — VBS+ (mission un agent)

Générateur de corrections de station virtuelle piloté par l'intégrité, en C23, **au-dessus** des
modules portés de `c_port/` (`gnss_codec`, `gnss_engine`, `gnss_vrs`) et **sans les modifier**.
Écrit en salle blanche : aucun code ni document de vbsd lu (`docs/vbs-plus/inventaire.md`, § 5).

| Étape | Contenu | État |
|---|---|---|
| 0 | inventaire : `docs/vbs-plus/inventaire.md` | fait |
| 1 | banc de mesure : `banc/`, ligne de référence dans `docs/vbs-plus/resultats.md` | fait |
| 2 | intégrité par signal, moteur d'état en double différence, contrôle avant émission | parties 1 et 2 faites : veille des bases (`src/vp_veille.c`), courbure du champ (`src/vp_champ.c`), garde de courbure (réglage par défaut de la voie VBS+), garde du témoin (option du banc) ; reste au § 2.10 de `resultats.md` |
| 3 | deux régimes, continuité de phase | parties 1 et 2 faites : continuité de phase quand l'ancre change, repli sans saut quand l'ancre se tait ou est écartée (`src/vp_fabrique.c`, `src/vp_niveau.c`), régimes courte et moyenne distance, proximité en secours ; troisième régime et septième piste : à faire |
| 4 | sortie RTCM, cadence, télémétrie | à faire |

## Compiler et essayer

```sh
cd c_port/vbs-plus
make                      # banc et essais (gcc-14 par défaut)
make CC=clang-18          # idem avec clang 18
make test                 # essais propres au C
make normes               # gcc-14 et clang-18, -std=c23 -Wall -Wextra -Wpedantic -Werror, essais joués
make asan                 # essais et un passage court sous ASan + UBSan (clang-18), fuites comprises
make fuzz FUZZ_SECONDS=30 # libFuzzer sur les lecteurs (compteurs, sourcetable, CSV M³G, flux RTCM, fichiers réels), le krigeage, le second rover, la veille adaptative, les profils de constellations
python3 outils/mutation.py banc/vp_rover2.c t_rover2   # outil de mutation (écrit ici) : les essais voient-ils chaque ligne ?
make banc                 # les 99 passages du banc (une demi-heure sur 7 cœurs), puis le bilan
```

Les bibliothèques de `c_port/` sont construites par **leur** Makefile, dans `build/<cc>/base/` de
ce dossier (`make -C .. BUILD=vbs-plus/build/…`) : rien n'est écrit hors de `c_port/vbs-plus/`.
Le banc compile aussi les sources de `c_port/ppp-rtk/src/` (la station virtuelle d'état est une de ses voies)
et de `c_port/rover-integrite/src/` (le niveau de protection du rover).
Mêmes options que le port : `-ffp-contract=off`, édition de liens `-lm`. Aucune dépendance.

## Le moteur (`src/`, `include/vbs_plus/`)

| Fichier | Contenu |
|---|---|
| `vp_veille.[ch]` | veille d'intégrité des bases, avant le cœur réseau : contrôles à la source (sans géométrie, Melbourne-Wübbena, code-porteuse, Doppler), différence temporelle de phase de la base seule (pas de l'antenne vu à l'époque même, sans voisine), réparation des sauts de cycle (l'entier du saut lu sur cette différence temporelle et retiré de la phase), entre bases d'une époque à la suivante (saut de cycle ou pas d'antenne), filtre de Kalman par liaison en procédure DIA (déplacement, troposphère, ambiguïtés flottantes ; test local, innovations cumulées, test global, biais minimal détectable), attribution par consensus, quarantaine par (base, satellite, bande), base écartée, mesures propres |
| `vp_fabrique.[ch]` | fabrication de la station virtuelle avec une base d'ancrage **choisie** : triangle du rover ancré sur n'importe lequel de ses sommets (identique bit à bit à la fabrication portée avec l'ancre par défaut), plan des moindres carrés sur les bases qui restent quand un sommet est muet ou écarté (ajusté sur le reste au modèle troposphérique ; dans un trou du réseau, et en extrapolation à son bord : écart des bases au plan, courbure ramenée au point, gain d'extrapolation), modèle d'atmosphère facultatif (`vp_modele` : terme d'altitude, krigeage), proximité (la base seule vue du point, troposphère du point comprise), transport direct d'une base sur une autre |
| `vp_niveau.[ch]` | niveau commun des ambiguïtés du réseau (l'entier à retirer de chaque phase de chaque base pour que la phase émise ne dépende pas de l'ancre ; relevé à chaque époque sur chaque liaison, avec contrôle de l'accord entre bases) ; session d'un rover (mise au niveau, part commune de chaque signal tenue continue, drapeaux de saut et temps de verrouillage propres à la session) |
| `vp_tropo.[ch]` | terme d'altitude de la troposphère : pente du reste zénithal avec l'altitude, une grandeur pour tout le réseau (régression par base sur la fonction de projection humide, moindres carrés sur est, nord, altitude) ; rien sans relief (moins de 100 m entre bases) ; prêt, éteint par défaut (résultats § 7.5) |
| `vp_krigeage.[ch]` | krigeage universel à dérive plane (variogramme en puissance), poids et validation croisée ; mesuré, non retenu (résultats § 7.4) |
| `vp_sortie.[ch]` | sortie vers un rover (étape 4) : trames RTCM d'une session (1005, 1006, 1033, 1008, MSM7) sous un seul numéro de station, convention d'antenne unique (station virtuelle = `ADVNULLANTENNA  NONE`, hauteur 0 ; base réelle = son antenne), époques sur la grille de la cadence seulement (jamais répétées, jamais en arrière, jamais recalées), messages de station toutes les 10 s et à chaque nouvelle référence, temps de verrouillage qui disent exactement les sauts de cycle, changement de numéro de station quand le service demande un nouveau départ |
| `vp_flux.[ch]` | lecteur et contrôleur d'un flux RTCM de corrections, vu du rover : rend les époques et la référence annoncée, compte les défauts de cohérence (mesures sans station, numéros mêlés, 1005 et 1006 en désaccord, époque hors grille, répétée ou jamais fermée, verrouillage non remis à zéro), les trous et l'intervalle des messages de station |
| `vp_telemetrie.[ch]` | journal des métriques (une ligne JSON par événement, bilan par rover toutes les 60 s) et fichier d'état du contrat 22 avec les champs ajoutés du VBS+ (`docs/vbs-plus/telemetrie.md`) : régime et ancre de chaque rover, taux de fix, transitions, rejets par (base, satellite, bande), accord des entiers, verdicts du témoin ; écriture atomique en 0640, 4 Mio au plus, aucune donnée personnelle |
| `vp_hauteur.[ch]` | veille de la hauteur des bases par le mode commun du réseau : sur chaque liaison aux ambiguïtés fixées, la part non dispersive de chaque satellite donne une hauteur apparente (sinus de l'élévation, une horloge par constellation, écart troposphérique tenu ou libre) ; écart de chaque liaison à sa référence, ajustement du réseau, chaque base contre la médiane des autres, lissage, seuil tenu (résultats § 9.2) |
| `vp_gz.[ch]` | lecture des fichiers gzip (RFC 1951 et 1952) et « .Z » (LZW de `compress`), écrite ici pour lire les archives publiques sans outil extérieur : tables et distances contrôlées, CRC et longueur vérifiés, sortie bornée |
| `vp_champ.[ch]` | courbure du champ d'erreurs du réseau : surface du second degré sur toutes les bases, écart à l'interpolation plane au point du rover (indicateur d'intégrité et correction) ; gain de bruit de cette mesure selon la géométrie des bases, surface à quatre inconnues quand il dépasse 1, pas de mesure s'il le dépasse encore |

Réglages de la veille : `vp_reglages_veille` (`vp_reglages_veille_defaut`), chacun justifié par une
mesure au § 2.9 de `docs/vbs-plus/resultats.md`. **Réglage livré : bruit de mesure du filtre 6 mm, seuil en plan
2,5 cm.** Un autre réglage (12 mm et 2,0 cm) a été retenu par le propriétaire le 29/11/2026, mesuré du 30/11 au
03/12/2026 (`docs/reel/resultats-3.md`), puis **refusé le 04/12/2026** : il ne tient pas la règle d'acceptation à la
lettre et son gain sur 24 heures est faible. Il se rejoue par `--reglage sigma_if_m=0.012 --reglage base_plan_m=0.020`.
Règle d'acceptation d'un réglage (décision du 29/11/2026) : aucune fausse fixation de plus, passage par passage, pour
les rovers à deux constellations ou plus ; moins de fausses fixations au total. Réglages livrés de la voie VBS+ du banc
(`VP_OPTIONS_LIVREES`) : garde de courbure à 8 cm, niveau commun, plan des bases restantes (ancre à moins de 50 km) sous
sa garde (pire satellite à 8 cm du plan), proximité en secours à
moins de 5 km, et troisième régime : pas de phase d'une base seule à plus de 50 km (code seul),
plan en extrapolation au bord du réseau sous quatre contrôles (gain 0,40, courbure au point 3 cm,
satellite médian à 2 cm du plan, réessai après 600 s) ; sortie par les trames RTCM (`rtcm` : le rover du banc
ne reçoit que ce que le lecteur relit des octets émis) ; réparation des sauts de cycle des bases (`reparer_sauts`,
réglage de la veille). Livrés éteints, parce que le banc ne les a pas retenus :
`retirer_quarantaines` (la quarantaine est annoncée, le signal reste dans les mesures),
`base_plan_anticipe_m` (anticipation du retard du filtre), `td_seul_sauts` et `td_seul_ecarte`
(sauts de cycle et exclusion sur la seule différence temporelle), `q_haut_m2_s` (hauteur plus libre
dans le filtre) et `base_zwd_m` (base écartée sur la variation de son écart troposphérique) : deux
essais contre la dérive verticale, § 2.11 a.

## Le banc (`banc/`)

| Fichier | Contenu |
|---|---|
| `vp_scene.[ch]` | réseau simulé de sept bases (`ge_simnet`), rovers à distance choisie, réalisme commun, onze scénarios, sondes (récepteur jumeau sans multitrajet), vérité du réseau |
| `vp_voies.[ch]` | les voies servies (base la plus proche, VRS actuel, VBS actuel, **VBS+**) et le rover d'évaluation (`ge_baseline`) ; garde du témoin ; diagnostics : liaisons de la veille, erreur vraie des corrections (sonde), entiers du réseau contre la vérité, vote et règle robuste sur les variations de `ge_bases` |
| `vp_mesures.[ch]` | compteurs par (scénario, voie, tranche de distance), fichier de compteurs, tableaux |
| `vp_reseau.[ch]` | réseaux réels : lecture d'une sourcetable NTRIP (positions arrondies à 0,01° dès la lecture, flux sans observations écartés) et du CSV des stations officielles M³G ; part du territoire selon la distance à la base la plus proche ; choix de trois sites types ; compte des bases libres qui peuvent servir de station témoin et des zones qu'elles couvrent |
| `vp_reel.[ch]`, `vp_rinex2.c` | **scène réelle** (mission « VBS+ sur données réelles », `docs/reel/resultats.md`) : les mesures de vraies stations permanentes (RINEX 3 et 4 par les modules portés ; RINEX 2.11 et Hatanaka 1.0 écrits ici) remplacent le simulateur ; coordonnées publiées (CRD) pour vérité, antenne de chaque station ramenée à une antenne nulle (ANTEX), mêmes signaux que le simulateur, temps de verrouillage reconstruit, pannes des scénarios injectées par le même code ; indice d'agitation de l'ionosphère ; contrôle des phases entre deux stations proches ; export d'une scène en fichiers |
| `vp_banc.c` | programme : `jouer` (un passage, simulé ou `--reel`), `bilan` (addition de passages), `reseau` (couverture et sites d'un réseau réel), `iono`, `comparer`, `phases` (fichiers réels), `scenarios` |
| `lancer.sh` | tous les passages, en parallèle |

Un passage : `vp_banc jouer --scenario derive --maille 60 --graine 2 --distances 2.5,25,34
--sortie f.txt --journal`. Le protocole complet et les définitions (fausse fixation, tranches,
réalisme) sont dans `docs/vbs-plus/resultats.md`.

Options de mesure de `jouer` :

| Option | Effet |
|---|---|
| `--facteur F`, `--direction est\|nord\|haut` | amplitude du saut ou de la dérive de la base (plus petite faute vue) ; même longueur sur un seul axe |
| `--base-visee K`, `--liens-surveillance N` | base dérangée (0 : centrale, 6 liaisons ; 1 à 6 : 3 liaisons) et liaisons de surveillance ajoutées (essai du nombre de liaisons) |
| `--sans-multitrajet` | pas de multitrajet de site |
| `--surveillance-seule PAS` | aucun rover ; `ge_bases` ne voit qu'une époque sur PAS (30 : cadence de 30 s) |
| `--veille-au-pas`, `--voisine-faible K`, `--lien-inverse A-B` | veille à la même cadence ; une voisine au fort multitrajet (liaison faible) ; une liaison qui lit le saut à l'envers |
| `--reglage nom=valeur` | un réglage de la veille, sans recompiler |
| `--diag F`, `--sonde F` | CSV par liaison (déplacement estimé, tests) ; CSV de l'erreur vraie des corrections |
| `--verite-reseau` | compte les entiers du réseau faux contre la vérité du simulateur |
| `--courbure`, `--courbure-seuil M` | voie VBS+ : surface courbe au lieu du plan (mesurée, non retenue) ; garde de courbure (8 cm par défaut, `VP_COURBURE_SEUIL_M` ; 0 : éteinte) |
| `--refixer EL` | voie VBS+ : le rover repart à l'entrée d'un signal en quarantaine |
| `--temoin KM` | une station témoin (une base hors du réseau, à KM de la base centrale, dans le triangle des rovers) reçoit sa station virtuelle VBS+ et vérifie sa position ; la garde du module porté (`gv_temoin`) retire la zone, et les rovers VBS+ repassent sur la base la plus proche. `--temoin-coupe` : zone retirée, plus aucune correction (au lieu du repli) ; `--temoin-sans-garde` : elle calcule sans rien retirer ; `--temoin-fenetre N`, `--temoin-depassements N`, `--temoin-retour S` : réglages de la garde |
| `--continuite 0\|1\|2` | voie VBS+ : 0, fabrication portée telle quelle (parties 1 et 2) ; 1, fabrication VBS+ sans table (tout est marqué d'un saut quand l'ancre change) ; 2, niveau commun des ambiguïtés (**réglage livré**) |
| `--alterner-ancre S` | essai de continuité : l'ancre change de sommet toutes les S secondes |
| `--sans-repli-plan` | éteint le repli livré : quand un sommet du triangle est muet ou écarté, la station virtuelle est fabriquée sur le plan des bases qui restent (au lieu d'une base seule) |
| `--plan-portee KM`, `--plan-ecart M` | plan des bases restantes : distance maximale du rover à la base d'ancrage (50 km, **réglage livré** ; 0 : sans limite, mesuré au § 6, non livré) ; écart toléré d'une base au plan, par satellite (5 cm) |
| `--plan-courbe M`, `--plan-median M` | garde du plan : refusé si, avant tout retrait, le pire satellite s'écarte du plan de plus de M (8 cm, le seuil de courbure, **réglage livré**) ou le satellite médian de plus de M (essayé à 2 cm : mesuré, non retenu) |
| `--loin KM`, `--loin-mode base\|rien\|code` | troisième régime : une base seule à plus de KM (50, `VP_LOIN_KM`) n'est plus servie en phase ; `code` (**réglage livré**) : le code seul, le rover ne peut pas fixer ; `rien` : aucune correction ; `base` : comme avant |
| `--sans-bord-plan`, `--bord-gain G`, `--bord-courbure M`, `--bord-retour S`, `--bord-median M` | bord du réseau (rover hors de l'enveloppe des bases utilisables : plus de 180° d'azimut sans base) : plan des bases en extrapolation (**réglage livré** ; `--sans-bord-plan` : la base seule, comme avant) ; satellite non émis si le gain d'extrapolation dépasse G (0,40) ou si la courbure du champ ramenée au point dépasse M (3 cm) ; après un refus pour courbure, pas de nouvel essai avant S (600 s) ; garde du plan durcie : satellite médian à moins de M du plan (2 cm) |
| `--sans-rtcm` | sortie (étape 4) : par défaut (**réglage livré**) le rover de la voie VBS+ reçoit les trames RTCM de `vp_sortie`, relues par `vp_flux` ; `--sans-rtcm` : les structures du service, comme aux étapes 1 à 3 |
| `--sans-id-alterne` | un nouveau départ demandé par le service ne change pas le numéro de station : seuls les temps de verrouillage le disent (mesuré, non livré : résultats § 8) |
| `--repli-immediat`, `--pont KM` | trous du flux : repli sur la base seule dès la première époque sans station virtuelle (au lieu de l'attente de 3 s) ; proximité jusqu'à KM pendant cette attente (codés, éteints : résultats § 8.5 et § 9) |
| `--metriques F`, `--etat F` | journal des métriques (lignes JSON) et fichier d'état du contrat 22, réécrit toutes les 10 s du temps des données |
| `--reglage reparer_sauts=0` (`reparer_ecart_cycles`, `reparer_dt_max_s`, `reparer_demi_cycles`) | réparation des sauts de cycle des bases (**réglage livré**, activé ; `=0` : comme avant, le saut est marqué) : l'entier du saut est lu sur la différence de phase d'une époque à la suivante (position de la base connue) et retiré ; le signal reste continu pour le réseau (résultats § 9.1) |
| `--hauteur M`, `--hauteur-tropo-tenue`, `--hauteur-lissage S`, `--hauteur-duree S`, `--hauteur-diag F` | veille de hauteur par le mode commun : base écartée quand son écart lissé au réseau dépasse M (0 : éteinte) pendant S ; écart troposphérique des liaisons tenu pour constant ; CSV par base et par époque ; **mesurée, non retenue, éteinte** (résultats § 9.2) |
| `--sauts-cycles S`, `--sauts-sans-demi` | scène d'essai : un saut de cycle par base toutes les S secondes (±1 à ±9 cycles, un demi-cycle sur cinq sauf `--sauts-sans-demi`, annoncé une fois sur deux) |
| `--ppp-rtk secours\|loin\|partout`, `--ppp-rtk-malgre-garde`, `--ppp-rtk-iono-max MM`, `--ppp-rtk-iono-mediane MM` | PPP-RTK (`c_port/ppp-rtk`) : station virtuelle fabriquée depuis l'état de tout le réseau, en secours (là où le VBS+ n'a ni triangle, ni plan, ni proximité), en secours seulement là où le repli serait dégradé (`loin` : base utilisable la plus proche au-delà de 50 km), ou partout ; gardes d'incertitude (par satellite, médiane) ; **mesuré, non retenu, éteint par défaut** (`docs/ppp-rtk/resultats.md` § 6) |
| `--protection`, `--integrite FICHIER`, `--protection-risque P`, `--protection-gonflement G`, `--protection-ratio R`, `--protection-limites PLAN_CM,HAUT_CM` | niveau de protection du rover (`c_port/rover-integrite`) : rayon garanti calculé à chaque époque du rover de la voie VBS+, confronté à l'erreur vraie ; bilan dans le journal, et une ligne par époque dans FICHIER (`docs/rover-integrite/resultats.md`) |
| `--altitude` | septième piste : terme d'altitude de la troposphère dans la station virtuelle (triangle, plan, proximité), estimé sur tout le réseau et lissé sur cinq minutes ; sans effet sur terrain plat ; **éteint par défaut, décision demandée** (résultats § 7.5) |
| `--krigeage`, `--krigeage-partout`, `--krigeage-expo E` | krigeage à dérive plane dans le plan des bases, ou à la place du triangle sur toutes les bases ; exposant du variogramme (1,9) ; mesuré, non retenu |
| `--sans-centre`, `--hors-reseau` | scènes du troisième régime : réseau troué (la base centrale n'existe pas) ; rovers hors du réseau (distance au centre jusqu'à deux fois le côté) |
| `--relief M`, `--relief-rover M`, `--humide F`, `--bosse-humide M` | scènes de la septième piste (éteintes par défaut ; résultats § 7) : bases à des altitudes différentes (150 m + M × part de chaque base), rover décalé en altitude, pente d'humidité multipliée par F, cellule humide de M mètres de délai zénithal |
| `--proche KM`, `--proche-toujours KM` | proximité en secours : la base la plus proche vue de la position du rover quand ni triangle ni plan ne servent (5 km, réglage livré ; 0 : jamais) ; proximité toujours sous KM (mesuré, non retenu) |
| `--masque-moyen DEG` | au-delà de 15 km de l'ancre, satellites sous DEG non émis (mesuré, non retenu) |
| `--temoin-par-base`, `--temoin-portee KM`, `--temoin-biais-n N` | la station témoin juge chaque base à moins de KM (20) : la base portée jusqu'à elle, une garde par base, moyenne du biais sur N époques ; une base jugée fausse est écartée pour toute la voie VBS+ (option : mesuré, non retenu par défaut) |
| `--niveau-garder` | niveau commun : un désaccord sans saut déclaré garde le niveau et retire le satellite (mesuré, non retenu) |
| `--erreurs F` | CSV par époque et par rover de la voie VBS+ (fixée ou non, erreurs en plan et en hauteur) |
| `--silence BASE,DEBUT,DUREE` | une base se tait, quel que soit le scénario |
| `--bases e,n;…` | sept bases aux positions données (est, nord en km depuis le rover) : un site d'un réseau réel, tel que l'écrit `vp_banc reseau` |

## Essais de la veille (`tests/t_veille.c`, 21)

`les_arguments_invalides_sont_refuses`,
`aucune_base_immobile_n_est_ecartee_et_aucun_saut_n_est_invente`,
`une_base_qui_saute_est_ecartee_a_la_seconde`,
`une_base_qui_derive_est_ecartee_avant_cinq_centimetres`,
`un_saut_en_hauteur_seule_est_vu_une_derive_en_hauteur_ne_l_est_pas_a_temps`,
`une_derive_rapide_est_vue_et_l_anticipation_la_voit_plus_tot`,
`un_saut_sans_drapeau_est_marque_sur_le_bon_signal`,
`un_signal_qui_glisse_est_mis_en_quarantaine_puis_libere`,
`une_quarantaine_s_annonce_retire_la_bande_ou_retire_le_satellite`,
`le_doppler_voit_un_saut_que_le_reste_ne_voit_pas`,
`un_signal_bien_plus_faible_que_chez_les_voisines_est_mis_en_quarantaine`,
`un_saut_de_cycle_d_une_base_est_repare_a_l_entier_pres`,
`les_seuils_propres_a_une_base_remplacent_ceux_des_reglages_pour_elle_seule`,
`avec_une_garde_propre_un_saut_reste_ecarte_a_la_seconde`,
`une_base_a_horloge_libre_est_rendue_comme_le_calcul_a_la_main`,
`apres_une_longue_absence_la_premiere_epoque_rendue_est_entierement_ramenee`,
`une_seule_correction_d_horloge_au_total`,
`une_horloge_libre_qui_tremble_ne_fait_pas_marquer_de_faux_saut`,
`une_base_qui_se_tait_ne_garde_rien_de_l_epoque_precedente`,
`le_nombre_de_sauts_repetes_va_de_un_a_quatre`,
`plus_de_256_evenements_en_une_epoque_se_comptent_tous_ou_se_disent_perdus` (de la veille au fichier d'état).

## Essais de la fabrication et du niveau commun (`tests/t_fabrique.c`, 14)

`la_fabrication_vbs_plus_est_identique_a_la_fabrication_portee`,
`la_proximite_est_la_base_seule_vue_du_point`,
`un_changement_d_ancre_ne_fait_sauter_aucune_phase`,
`un_saut_de_cycle_de_l_ancre_n_est_jamais_emis_et_son_niveau_revient_juste`,
`une_ancre_qui_se_tait_est_remplacee_sans_saut_de_phase`,
`la_proximite_porte_la_troposphere_du_point`,
`dans_un_reseau_troue_le_plan_sert_sans_triangle_et_mesure_la_courbure`,
`hors_du_reseau_le_plan_mesure_son_extrapolation`,
`la_pente_d_altitude_se_mesure_avec_du_relief_et_pas_sans` (et le plan sur relief n'écarte plus
de satellite ; mémoire refusée : c'est dit),
`le_krigeage_du_plan_passe_par_les_bases_et_suit_le_plan_par_temps_calme`,
`glonass_est_porte_depuis_l_ancre_sans_correction_de_reseau`,
`la_courbure_accepte_un_point_hors_du_triangle_dans_la_limite_du_gain`,
`un_verrouillage_qui_recule_est_un_saut_pour_la_session`,
`un_verrouillage_plus_court_que_l_absence_est_un_saut_pour_la_session`.

`t_fabrique constat-moindres-carres` n'est pas un essai : il affiche le défaut constaté dans
l'interpolation « moindres carrés » du module porté (`resultats.md`, § 4.7).

## Essais de la veille de hauteur (`tests/t_hauteur.c`, 4)

`une_hauteur_qui_change_se_lit_sur_sa_base_et_sur_elle_seule`,
`une_derive_lente_ecarte_la_base_avant_sept_centimetres`,
`ce_qui_est_commun_a_toutes_les_bases_ne_compte_pas`,
`sans_assez_de_satellites_ou_de_liaisons_rien_n_est_lu`.

## Essais du krigeage (`tests/t_krigeage.c`, 6)

`les_poids_reproduisent_tout_plan`, `le_krigeage_passe_par_les_bases`,
`les_poids_ne_dependent_pas_de_l_unite`,
`sur_un_champ_courbe_le_krigeage_se_trompe_moins_que_le_plan`,
`la_variance_grandit_hors_du_reseau`, `les_cas_sans_solution_sont_refuses`.

## Essais de la sortie et du flux (`tests/t_sortie.c`, 14)

`une_epoque_donne_des_messages_coherents`, `la_cadence_est_tenue_sans_repetition_ni_retour`,
`les_messages_de_station_reviennent_toutes_les_dix_secondes_et_au_changement`,
`un_saut_declare_remet_le_verrouillage_a_zero_et_le_rover_le_voit`,
`le_nouveau_depart_change_le_numero_de_station_ou_seulement_les_verrouillages`,
`une_base_reelle_annonce_son_antenne_et_la_reference_qui_change_remet_tout_a_zero`,
`un_satellite_que_le_msm_ne_porte_pas_ne_laisse_pas_l_epoque_ouverte`,
`un_nouveau_depart_demande_a_une_epoque_non_emise_n_est_pas_perdu`,
`un_saut_recu_sans_etre_emis_se_voit_a_la_phase_suivante`,
`un_flux_glonass_passe_minuit_loin_de_l_heure_donnee`,
`les_annonces_d_antenne_sont_comparees_une_fois_le_groupe_complet`,
`les_epoques_perdues_se_comptent_et_ne_cachent_pas_la_reference`,
`le_controleur_voit_un_flux_incoherent`, `les_reglages_et_les_tampons_impossibles_sont_refuses`.

## Essais du journal et du fichier d'état (`tests/t_telemetrie.c`, 10)

`l_etat_garde_les_champs_du_contrat_22_et_ajoute_ceux_du_vbs_plus`,
`les_transitions_les_ruptures_les_trous_et_le_taux_de_fix_sont_comptes`,
`un_signal_rejete_entre_dans_l_etat_et_en_sort`,
`un_signal_rejete_pour_deux_causes_n_est_libere_que_de_celle_nommee`,
`le_compte_des_rejets_en_cours_ne_depend_pas_de_la_liste_bornee`,
`une_position_ou_une_longueur_non_finie_s_ecrit_null`, `les_lignes_du_journal_perdues_sont_comptees`,
`le_reseau_donne_les_liaisons_les_triangles_et_le_temoin`, `l_ecriture_est_atomique_et_en_0640`,
`l_etat_tient_dans_4_mio_meme_avec_trop_de_rovers`.

Dans l'état, `rejets_en_cours` (par base et au total) est tenu à part de la liste `rejets`, qui s'arrête à 64 : il reste
exact au-delà. Si la veille n'a pas pu garder tous ses événements (mémoire refusée), `evenements_perdus` donne leur
nombre depuis le démarrage (0 en temps normal), `rejets_en_cours` vaut `null`, les autres compteurs de la veille sont
des minimums, et le journal porte une ligne `evenements_perdus` avec le `nombre`. Une position ou une longueur non finie
s'écrit `null`. Les lignes de journal qui n'ont pas pu être écrites se lisent par `vp_telemetrie_echecs_journal` ;
`vp_banc jouer --metriques` rend alors le code 1 (`make test` le joue sur `/dev/full`).

## Essais du banc (`tests/t_banc.c`, 34)

- mesures : `les_tranches_suivent_la_mission`,
  `une_fausse_fixation_est_a_plus_de_5_cm_en_plan_ou_10_en_hauteur`,
  `rms_et_centiles_sur_les_epoques_fixees`,
  `la_premiere_fixation_compte_les_departs_sans_fixation`, `les_coupures_se_comptent_une_fois`,
  `les_compteurs_se_relisent_et_s_additionnent` ;
- dérangements : `un_deplacement_vers_le_satellite_raccourcit_la_distance`,
  `le_multitrajet_est_borne_et_reproductible`,
  `le_saut_de_base_deplace_les_mesures_de_la_seule_base_visee`,
  `un_saut_en_hauteur_seule_a_la_meme_longueur_sur_un_seul_axe` ;
- scène et passage : `la_scene_est_reproductible_et_le_scenario_ne_touche_que_sa_cible`,
  `un_passage_court_fixe_sans_fausse_fixation_a_courte_distance`,
  `une_scene_sur_des_bases_donnees_se_joue`,
  `la_station_temoin_ne_derange_personne_et_retire_sa_zone_quand_elle_se_trompe`,
  `la_garde_de_courbure_ne_prend_pas_un_signal_faux_pour_de_la_courbure`,
  `la_garde_de_courbure_ne_se_declenche_pas_sur_une_geometrie_qui_amplifie_le_bruit` ;
- troisième régime : `au_dela_de_50_km_une_base_seule_n_est_plus_servie_en_phase`,
  `au_bord_du_reseau_le_plan_sert_pres_et_se_refuse_loin`,
  `au_bord_du_reseau_tout_pres_d_une_base_la_proximite_remplace_le_plan` (trouvé sur données réelles) ;
- sortie : `la_sortie_rtcm_sert_le_rover_comme_le_service_et_son_flux_est_coherent` ;
- PPP-RTK : `dans_un_trou_au_dela_de_50_km_la_station_d_etat_fait_fixer_le_rover`,
  `du_triangle_a_la_station_d_etat_et_retour_le_rover_reste_fixe` ;
- niveau de protection : `le_rayon_annonce_par_le_rover_borne_son_erreur_vraie` ;
- réseaux réels (sur des données synthétiques) : `la_sourcetable_est_lue_arrondie_et_filtree`,
  `le_fichier_m3g_ecarte_les_stations_sans_equipement`, `distances_contour_et_couverture`,
  `les_trois_sites_types_sont_trouves`,
  `les_stations_temoins_sont_les_bases_libres_et_leurs_zones_se_comptent` ;
- second rover d'évaluation et service continu :
  `le_second_rover_est_note_a_part_les_fausses_fixations_sont_listees_et_la_cadence_ecrite`,
  `la_veille_adaptative_ecarte_la_base_qui_derive_et_ecrit_ses_series`.

## Essais de la scène réelle (`tests/t_reel.c`, 18)

- `les_fichiers_gzip_et_z_sont_decompresses_et_les_fichiers_abimes_refuses` : six vecteurs (blocs stockés,
  Huffman fixe et dynamique ; LZW simple, avec effacement, limité à 10 bits), sortie bornée, fichiers
  tronqués ou abîmés.
- `le_rinex_2_en_clair_et_compresse_rendent_les_memes_mesures` : le même petit fichier en clair et en
  Hatanaka 1.0, valeurs, sauts annoncés, phase L2 gardée avec son code P2, événement au milieu, refus.
- `un_recepteur_qui_suit_le_l2c_sans_l_aligner_est_corrige_d_un_quart_de_cycle`.
- `le_fichier_de_coordonnees_est_lu`.
- `l_indice_d_agitation_separe_un_ciel_calme_d_un_ciel_agite`.
- `une_scene_ecrite_en_fichiers_est_relue_a_l_identique_et_se_joue_pareil` : une scène simulée écrite en
  RINEX, relue par le chemin des fichiers (plus de 20 000 mesures égales à l'arrondi près), puis jouée par
  les deux chemins (mêmes époques, aucune fausse fixation, époques fixées égales à 6 % près).
- `l_antenne_de_chaque_station_est_ramenee_a_une_antenne_nulle` : un centre de phase 10 cm au-dessus du point
  de référence allonge chaque mesure de 10 cm × sin(élévation).
- `une_base_sans_fichier_est_muette_un_rover_sans_fichier_est_refuse_et_les_pannes_s_appliquent`.
- `une_scene_lue_par_tranches_rend_les_memes_mesures_et_le_meme_jeu` : la même scène lue d'un bloc et par
  tranches de 170 s : mesures, drapeaux, temps de verrouillage et silences égaux époque par époque, et le banc
  rend exactement le même tableau.
- `les_pannes_libres_se_posent_par_le_temps_sur_une_scene_entiere_ou_par_tranches` : saut, dérive et silence
  donnés par le nom de la base et le temps.
- `une_scene_lue_par_tranches_date_ses_horloges_du_debut`, `une_scene_lue_par_tranches_ne_s_ecrit_pas_en_fichiers`.
- `ramener_l_horloge_deplace_le_code_et_la_phase_glonass_ensemble_sans_canal_dans_l_en_tete`.

Rejeu : `reel/campagne.sh` (les passages d'une liste pour un jour), `reel/*.passages`, `reel/bilan.py` et
`reel/journaux.py` (dépouillement). Options de `jouer` ajoutées pour le réel : `--sonde-reelle FICHIER`
(erreur de la correction vue par un rover dont la position est connue, satellite par satellite) et
`--bord-proche KM` (au bord du réseau, la base toute proche plutôt que le plan en extrapolation ; réglage
livré : 5 km, `docs/reel/resultats.md` § 5.2).

Fuzz : `fuzz/fz_reel.c` (gzip, « .Z », Hatanaka 1.0 et 3.0, RINEX 2 à 4, CRD) ; graines en texte
(`fuzz/graines-reel/`), dictionnaire `fuzz/reel.dict`.

## Mission « VBS+ réel, partie 2 » (`docs/reel/protocole-2*.md`, `docs/reel/resultats-2.md`)

- **Second rover d'évaluation** (`banc/vp_rover2.[ch]`), indépendant de celui du dépôt : filtre de Kalman propre
  sur les différences entre la station servie et le rover (code et phase, deux fréquences, ionosphère pondérée
  par satellite), recherche des entiers écrite ici (décorrélation puis énumération des deux meilleurs
  candidats), portes propres (ratio, taux de succès, six satellites, résidus des phases à la solution fixée),
  tenue de la fixation. Il reçoit les mêmes corrections que le premier, aux mêmes époques ; ses compteurs vont
  dans un second tableau (`jouer --rover2 FICHIER`, `--erreurs2`, `--reglage2 nom=valeur`, `--sans-rover1`).
- **Essais du second rover** (`tests/t_rover2.c`, 16 ; les quatre derniers sont listés à la section « GLONASS et BeiDou au banc ») : `les_entiers_sont_retrouves_sous_une_covariance_tres_correlee`,
  `la_recherche_rend_les_deux_meilleurs_candidats_et_leurs_distances`,
  `sur_une_ligne_de_base_courte_il_fixe_vite_tient_et_ne_se_trompe_pas`,
  `a_dix_sept_kilometres_il_fixe_encore_sans_fausse_fixation`,
  `un_saut_de_cycle_non_annonce_est_vu_et_ne_fait_pas_de_fausse_fixation`,
  `un_demi_cycle_sur_un_satellite_ne_donne_pas_de_fausse_fixation`,
  `avec_six_cents_metres_de_denivele_la_troposphere_du_modele_tient_la_hauteur`,
  `les_ecarts_types_annonces_sont_ceux_de_l_erreur_et_la_hauteur_est_la_moins_sure`,
  `la_tenue_garde_la_fixation_quand_les_portes_ne_passent_plus`, `apres_un_trou_de_mesures_il_repart_a_froid`,
  `avec_cinq_satellites_il_ne_fixe_pas_avec_six_il_fixe`,
  `sans_assez_de_satellites_il_ne_rend_rien_et_les_arguments_nuls_sont_refuses`. Fuzz : `fuzz/fz_rover2.c`.
- **Journée entière** : `jouer --tranches 900` lit les mesures au fil de l'eau (un quart d'heure en mémoire),
  `--cadence FICHIER` écrit le temps de calcul de chaque époque et la mémoire, `--panne genre:BASE:début:durée:e:n:u`
  pose une panne par le temps (saut en mètres, dérive en mètres par heure, silence). Vingt rovers au plus.
  Avec `--tranches`, la panne d'un scénario nommé (`--scenario base-saute`, `derive`…), les sauts semés, `--silence`,
  le réseau sans centre et la voisine faible ne peuvent pas être posés : le banc **refuse** la demande et dit
  pourquoi (essai `un_derangement_impossible_par_tranches_est_refuse_avec_sa_raison`) ; la panne se pose par `--panne`.
- **Fausses fixations par épisodes** : `jouer --fausses FICHIER` liste chaque époque fixée fausse des deux rovers ;
  `reel/episodes.py` les regroupe en épisodes, donne les intervalles de confiance par bootstrap sur les jours,
  par tranche, et la puissance du banc.
- **Outil de mutation** : `outils/mutation.py FICHIER.c ESSAI…` change une chose à la fois dans un fichier et
  rejoue les essais ; les mutants qui survivent montrent les lignes que les essais ne voient pas. Chaque essai
  muté tourne sous une limite de mémoire (`--memoire`, 3 000 Mo) et sa sortie n'est pas gardée : un mutant peut
  faire allouer ou écrire sans fin l'essai qu'il dérègle. `--journal FICHIER` écrit chaque mutant jugé et permet de
  reprendre ; `--rejouer JOURNAL` rejoue les seuls survivants ; `--asan` les juge sous ASan et UBSan.
- **Veille à seuils adaptatifs** (`src/vp_adapt.c`, sujets D et E, éteinte par défaut) : le bruit de chaque base est
  mesuré sur une fenêtre glissante arrêtée avant l'instant jugé (médiane des écarts absolus), l'écart est compté en
  écarts-types de la base, accumulé dans le temps (somme cumulée), le mouvement commun du réseau est retiré, une
  base signalée revient quand elle est revenue à son niveau. Essais (`tests/t_adapt.c`, 13) :
  `une_journee_calme_ne_signale_rien_et_le_bruit_mesure_est_le_bon`,
  `un_saut_de_cinq_centimetres_est_signale_en_moins_de_deux_minutes`,
  `une_derive_de_deux_centimetres_par_heure_est_signalee_avant_quatre_centimetres`,
  `sans_retard_et_avec_une_fenetre_courte_la_derive_entre_dans_le_niveau`, `le_seuil_suit_le_bruit_de_chaque_base`,
  `un_ecart_bref_ne_suffit_pas_et_le_cumul_retombe`, `un_mouvement_commun_a_tout_le_reseau_n_est_pas_une_panne`,
  `une_seule_composante_peut_etre_jugee`, `une_base_oubliee_repart_de_zero_et_une_base_signalee_le_reste`,
  `une_fausse_alerte_se_referme_seule_et_une_antenne_deplacee_ne_revient_pas`,
  `un_echantillon_est_la_moyenne_des_epoques_du_pas`, `la_cadence_les_trous_et_les_valeurs_non_finies`,
  `les_reglages_hors_domaine_sont_refuses`.
- **Réseau à troposphère commune** (`src/vp_commune.c`) : le déplacement de chaque base (est, nord, hauteur) lu à
  chaque époque sur les ambiguïtés fixées du cœur réseau, avec une seule troposphère pour tout le réseau (pentes est
  et nord, terme d'altitude). Essais (`tests/t_commune.c`, 7 ; le dernier est listé à la section « GLONASS et BeiDou au banc ») : `les_hauteurs_et_la_troposphere_commune_sont_retrouvees`,
  `une_hauteur_qui_change_se_lit_sur_sa_base_et_la_troposphere_qui_change_ne_touche_pas_les_hauteurs`,
  `une_troposphere_qui_n_est_pas_un_plan_passe_en_partie_dans_la_hauteur`, `les_liaisons_non_lues_et_les_bases_isolees`,
  `avec_les_azimuts_le_deplacement_en_plan_de_chaque_base_est_lu`, `les_arguments_faux_sont_refuses`.
  Fuzz des deux modules : `fuzz/fz_adapt.c`.
- Veille des liaisons : `vp_veille_seuils_base` (seuils propres à une base, sans effet tant qu'on ne l'appelle pas ;
  essai `les_seuils_propres_a_une_base_remplacent_ceux_des_reglages_pour_elle_seule`).
- Banc : `jouer --deplacements FICHIER` (séries du déplacement de chaque base), `--veille-adaptative`, `--adapt-reseau`,
  `--hauteur-commune`, `--reglage-adapt nom=valeur`, `--adapt-garde PLAN,HAUT`, `--adapt-sans-effet` ; `vp_banc adapt
  SERIE.csv` rejoue le détecteur hors ligne ; `--sans-hauteur-antenne NOM`, `--erreurs-base-seule`.
- Outils du rejeu : `reel/pannes-tirees.py` (pannes tirées au sort par une graine), `reel/adapt-bilan.py` (fausses
  alertes et délais du détecteur), `reel/hauteur-bilan.py` (biais de hauteur par couple rover – base),
  `reel/sonde-hauteur.py` (décomposition de l'erreur vue par la sonde), `reel/*-reseaux.passages`.
- Réseau d'épreuve : `reel/languedoc.stations`, `reel/languedoc.passages`. Une station absente de la combinaison
  hebdomadaire du jour prend sa coordonnée dans `coord/complement.CRD` du dossier de données (même format, posé à la
  main ; dit au journal) : voir `docs/reel/protocole-2-LACA.md`.

## Détection d'interférences et de leurres au niveau des mesures (`src/vp_brouillage.c`)

Mission décrite dans `docs/brouillage/protocole.md` ; réglage raconté dans `docs/brouillage/reglage.md`. **Ce module
ne rend aucun récepteur plus robuste** et rien ici ne dit que le VBS+ « résiste au brouillage » : il lit des
mesures déjà calculées (code, phase, rapport signal/bruit, temps de verrouillage) d'un récepteur et dit si elles
sont saines, dégradées ou incohérentes. **Éteint par défaut : rien ne l'appelle dans le service livré.** Aucune
émission radio n'est faite ni demandée : tout est simulé sur des mesures enregistrées.

- `src/vp_brouillage.c` : le détecteur d'un récepteur (indicateurs S, N, C, H, R du protocole). Il rend un état
  (sain, dégradé, incohérent) et la cause.
- `banc/vp_perturber.c` : les scénarios J1 à J4 (brouillage) et L1 à L5 (leurre), posés sur les mesures d'un
  récepteur. Ce sont des modèles simples ; ils ne simulent ni un vrai brouilleur ni un leurre sophistiqué.
- Dans le banc, sur une scène réelle : `--brouillage FICHIER_ETATS` branche un détecteur sur chaque base et chaque
  rover (une base en alarme est retirée du réseau, un rover en alarme n'affiche plus de position fixée ; les états
  sont écrits seconde par seconde) ; `--perturber STATION:GENRE:INTENSITE:DEBUT_S:DUREE_S:GRAINE[:AZIMUT_DEG]` pose
  un scénario sur une station nommée (refusé si la station est absente ou nommée deux fois).
- `vp_banc brouillage planchers DOSSIER AAAA-MM-JJ HEURE N_HEURES STATION…` : plancher de bruit de chaque
  indicateur et fausses alarmes sur les mesures réelles d'une station, sans scénario
  (`docs/brouillage/planchers.md`).
- `vp_banc brouillage instance DOSSIER AAAA-MM-JJ HH:MM STATION GENRE INTENSITE DUREE_S GRAINE [AZIMUT_DEG]` :
  niveau 1 du protocole, un scénario posé sur les mesures réelles d'une station et lu par le détecteur seul
  (jusqu'à deux heures avant, l'événement, dix minutes après) ; une ligne CSV par instance.

Seuils : chaque seuil est le plus grand d'un minimum commun et d'un multiple du niveau propre de la station,
appris quand elle est saine sur une fenêtre de deux heures (les stations saines diffèrent d'un facteur 5 à plus
de 300 selon l'indicateur). Il faut jusqu'à cinquante minutes au détecteur pour finir sa mise en route. Les
valeurs gelées sont celles de `vp_reglages_brouillage_defaut` ; le tableau est dans `docs/brouillage/reglage.md`.

Ce qu'il ne voit pas, par construction :

- une base entière qui « s'éloigne » lentement (L5) : c'est le rôle de la veille entre bases (indicateur B) ;
- un code qui dérive de 1 cm par minute sans la phase : trop lent devant le bruit du code ;
- une dérive commune au code et à la phase : un récepteur seul ne la distingue pas de son horloge ;
- une rafale de bruit au niveau du bruit naturel de la station n'est vue qu'à sa deuxième seconde ;
- une époque absente du fichier sonne comme la perte de tous les satellites (il ne peut pas les distinguer).

Essais (`tests/t_brouillage.c`, 38, dont dix ajoutés après la passe de mutation du détecteur du 28/11/2026 et cinq
après celle de l'injecteur du 04/12/2026) : `une_station_calme_reste_saine`,
`une_chute_du_rapport_signal_bruit_est_vue_en_quelques_secondes`,
`une_rafale_de_bruit_sans_chute_du_rapport_est_vue`,
`une_rafale_de_bruit_franche_est_vue_des_la_premiere_epoque`,
`une_rafale_qui_monte_code_et_phase_ensemble_est_vue_des_la_premiere_epoque`,
`la_perte_de_la_moitie_ou_de_tous_les_satellites_est_vue`, `une_rafale_de_sauts_de_cycle_est_vue`,
`un_code_qui_derive_sans_la_phase_est_vu`, `un_saut_d_horloge_est_vu_et_une_milliseconde_entiere_est_toleree`,
`un_saut_d_une_milliseconde_d_un_recepteur_reel_est_tolere`, `un_saut_de_cycle_ne_fausse_pas_l_epoque_suivante`,
`une_epoque_manquante_ne_fait_pas_un_saut_d_horloge`, `un_retard_sur_un_ou_plusieurs_satellites_est_vu`,
`l_alarme_tient_pendant_un_retard_reste_sous_le_seuil_du_residu_de_code`,
`le_retour_d_une_base_qui_a_derive_ne_tient_pas_l_alarme`,
`un_changement_d_ephemeride_ne_cache_pas_un_retard_et_ne_sonne_pas`,
`un_retard_sur_un_satellite_a_une_seule_frequence_est_vu`,
`les_seuils_s_apprennent_sur_la_station_et_ne_descendent_pas_sous_le_minimum`,
`les_reglages_faux_et_les_epoques_en_arriere_sont_refuses`,
`le_niveau_appris_est_le_rang_demande_des_tranches_de_la_fenetre`, `une_alarme_n_entre_pas_dans_le_niveau_appris`,
`un_satellite_donne_plusieurs_fois_ne_compte_qu_une_fois`,
`les_signaux_inutilisables_sont_ignores_et_les_pertes_comptees_une_fois`,
`au_dela_de_cinq_secondes_de_trou_deux_epoques_ne_se_comparent_plus`,
`un_saut_annonce_ou_realigne_compte_dans_les_sauts`, `un_satellite_declare_malsain_n_entre_pas_dans_les_residus`,
`l_horloge_du_satellite_est_retiree_derive_comprise`,
`cinq_satellites_suffisent_aux_indicateurs_et_quatre_aux_residus`,
`un_retard_est_reconnu_meme_si_tous_les_codes_sautent_au_meme_instant`,
`un_saut_d_une_milliseconde_juste_apres_un_trou_est_tolere`,
`dans_le_banc_une_base_brouillee_se_tait_pour_le_vbs_plus_et_le_rover_est_signale`,
`chaque_scenario_change_ce_qu_il_dit_et_rien_d_autre`, `les_scenarios_impossibles_sont_refuses`,
`un_saut_de_cycle_touche_le_signal_tire_et_lui_seul`,
`apres_une_perte_chaque_signal_revient_avec_un_seul_saut_annonce`,
`les_satellites_retardes_sont_hauts_distincts_et_en_nombre_voulu`,
`le_bruit_d_une_chute_suit_la_loi_du_bruit_thermique`,
`le_pas_de_la_grille_compte_et_ce_qui_ne_peut_pas_etre_change_ne_l_est_pas` ; et dans
`tests/t_reel.c` : `le_rang_d_une_station_est_celui_de_la_scene_pas_celui_de_la_demande`,
`une_station_seule_est_lue_comme_dans_la_scene_et_ses_verrouillages_se_suivent`.
Fuzz : `fuzz/fz_brouillage.c` (mesures quelconques, valeurs non finies comprises, puis un scénario tiré des
octets). Contrôles du 04/12/2026, sur le dépôt de référence : gcc-14 et clang-18 stricts, tous les essais, ASan et
UBSan, fuzz : verts.
Mutation du détecteur (150 mutants tirés sur 504) : 90 tués à la passe, 122 après les dix essais ajoutés ; les
28 restants sont décrits dans `docs/brouillage/reglage.md`. Mutation de l'injecteur de scénarios (150 mutants tirés
sur 216) : 109 tués à la passe, 137 après les cinq essais ajoutés, 3 de plus sous ASan ; les 10 restants sont
décrits au même endroit.

## GLONASS et BeiDou au banc (mission « veille et trois constellations », `docs/reel/protocole-3.md`)

Sans option nouvelle, rien ne change : la scène, le service et les deux rovers d'évaluation restent GPS + Galileo et
le banc rend les mêmes compteurs qu'avant (vérifié passage par passage).

- **Constellations de la scène** : `jouer --constellations LETTRES` (`G`, `E`, `C` pour BeiDou, `R` pour GLONASS ;
  par exemple `GERC`). Scène simulée : le simulateur du dépôt tire aussi BeiDou (B1I, B3I, B2I) et GLONASS (L1 et
  L2, canaux de fréquence). Scène réelle : BeiDou (B1I, B3I, B2I ; voie I ou I+Q ramenées à un seul nom) et GLONASS
  (L1 et L2, code C/A) sont lus dans les fichiers des stations qui les enregistrent, ramenés à une antenne nulle
  comme les autres ; un satellite GLONASS sans canal de fréquence dans l'en-tête prend celui des éphémérides.
- **Profils de rover** : chaque rover peut ne garder qu'une partie des constellations. Scène simulée :
  `--profils G,GE,GEC,GER` rejoue chaque distance sous chaque profil, **à partir des mêmes mesures**. Scène réelle :
  `--rovers MELS:G,MELS:GE,MELS:GEC,MELS:GER` (la même station sous plusieurs profils). Deux fréquences par
  constellation pour le rover (L1 + L2, E1 + E5b, B1I + B3I, L1 + L2 GLONASS).
- **Compteurs par rover** : `--par-rover FICHIER` écrit, pour les deux rovers d'évaluation, les compteurs de chaque
  rover et de chaque voie (CSV : nom, profil, distance à la base la plus proche). Le tableau de `--sortie` range par
  tranche de distance et mêle donc les profils d'une même tranche.
- **Ce que le service sert** (ligne « satellites servis » du journal) :
  - **BeiDou** entre dans le cœur réseau du dépôt par sa configuration ; les voies VRS, VBS et VBS+ le servent comme
    le GPS et Galileo, et la table des niveaux du VBS+ le suit.
  - **GLONASS** : le cœur réseau du dépôt le refuse (`ge_netrtk`, hors de ce dossier, non modifié). Les voies VRS et
    VBS ne le servent donc pas, sauf pendant leurs replis sur une base. Le VBS+ le sert **sans correction de
    réseau** : les satellites GLONASS de sa base d'ancrage, portés au point du rover comme en proximité
    (`vp_modele.glonass_ancre`), jusqu'à 50 km de l'ancre (`--glonass-ancre KM` ; 0 : jamais). Leurs phases changent
    avec l'ancre : elles sont alors marquées d'un saut.
  - **La veille ne lit que le GPS et Galileo** : elle n'est pas modifiée.
- **Rovers d'évaluation** : le premier (celui du dépôt, non modifié) reçoit la liste des constellations de son
  profil. Il ne fixe jamais les entiers de GLONASS. **Pour BeiDou, le banc lui fait porter les satellites sans
  chercher leurs entiers** (`VP_ROVER1_ENTIERS` ; `--rover1-entiers GEC` rend le défaut de la bibliothèque) : avec
  les entiers de BeiDou, il fixait moins qu'à deux constellations, même dans un monde simulé propre (environ 5,5
  points de moins sur les 9 passages calmes des graines 1 à 3, sur les quatre voies) et bien moins sur un passage
  réel d'un jour de réglage (à LIL2, 30 % d'époques fixées au lieu de 62 %). C'est un réglage fait sur les jours de
  réglage, pas une preuve ; la cause dans la bibliothèque n'est pas cherchée ici. Le second (`vp_rover2`) suit BeiDou (entiers
  cherchés, sauf les géostationnaires) et GLONASS (ambiguïtés flottantes, code moins pesé) ; si l'essai de fixation
  avec BeiDou ne passe pas ses portes, il réessaie avec les seules ambiguïtés du GPS et de Galileo. Réglages :
  `--reglage2 glonass_code_facteur=…`, `beidou_entiers=0|1`, `beidou_geo_entiers=0|1`, `beidou_repli=0|1`.
- **Contrôle des phases** : `vp_banc phases` contrôle aussi BeiDou (bandes 2, 6, 7) entre deux stations proches.
- **Réseaux** : `reel/nord.stations`, `reel/idf.stations`, `reel/nord-idf.passages`.
- Essais : `les_constellations_et_les_profils_se_lisent_en_lettres`,
  `une_scene_a_quatre_constellations_porte_beidou_et_glonass_et_les_profils_partagent_les_mesures`,
  `le_reseau_sert_beidou_le_vbs_plus_sert_glonass_depuis_l_ancre_et_les_compteurs_sont_ranges_par_rover`,
  `le_premier_rover_porte_beidou_sans_chercher_ses_entiers_sauf_si_on_le_demande` (`t_banc`) ;
  `glonass_est_porte_depuis_l_ancre_sans_correction_de_reseau` (`t_fabrique`) ; `beidou_se_fixe_glonass_reste_flottant`,
  `si_beidou_empeche_la_fixation_le_repli_sur_gps_et_galileo_fixe_quand_meme`,
  `glonass_sans_canal_de_frequence_est_ecarte` (`t_rover2`) ;
  `une_scene_a_quatre_constellations_se_relit_des_fichiers_et_une_station_se_rejoue_sous_plusieurs_profils` (`t_reel`).
  Fuzz : `fuzz/fz_profils.c` (lettres, listes de profils, rover « NOM:PROFIL ») ; `fuzz/fz_rover2.c` joue maintenant
  une scène à quatre constellations et retire des canaux de fréquence GLONASS.
- **Vérifications faites avant toute mesure BeiDou** (protocole-3, § 7), sur le `main` de `rtk-community/rtkc-hub` :
  - éphémérides BeiDou en fin de semaine BDT (PR #39) :
    `une_ephemeride_beidou_recue_en_fin_de_semaine_est_placee_dans_la_bonne_semaine` (`t_reel`) ; cet essai échoue
    si la bibliothèque range l'éphéméride dans la mauvaise semaine ;
  - correctif VBS+ du 26/11 (`src/vp_commune.c`, solution refusée si sa variance n'est pas finie) :
    `des_mesures_demesurees_ne_donnent_pas_de_solution_a_variance_non_finie` (`t_commune`). **Cet essai passe avec ou
    sans la ligne du correctif** : il vérifie la propriété, il ne prouve pas la ligne. Le garde-fou de la ligne reste
    le fuzz `fuzz/fz_adapt.c`.
- **Défaut trouvé par le fuzz le 29/11/2026 et corrigé** : une pseudo-distance démesurée (−1e300 m) sur un satellite
  GLONASS faisait tourner le second rover sans fin. L'instant d'émission tombait à des années de l'éphéméride, et
  l'orbite GLONASS de la bibliothèque commune (`ge_glo_integrate`, intégrée par pas de 60 s, sans borne) n'en revenait
  pas. Le second rover et l'outil `phases` écartent maintenant une pseudo-distance ou une horloge de satellite de plus
  de 10 s. Essai : `une_pseudo_distance_demesuree_est_ecartee_sans_bloquer_le_calcul` (`t_rover2`), qui ne rend pas la
  main sans la garde. La bibliothèque commune n'est pas modifiée (hors de ce dossier) : la boucle sans borne y reste,
  à signaler à qui la maintient.

## Limites connues

- **Détecteur d'interférences et de leurres : un leurre lent n'est pas vu à temps** (limite acceptée par le
  propriétaire le 05/12/2026, `docs/brouillage/resultats.md`, § 8). Un code qui dérive sans la phase à 1 cm par
  minute n'est détecté que dans 20 % des cas sur une base et 23 % sur un rover ; à 5 et 20 cm par minute il est vu,
  mais après 6 et 2 minutes. Pendant ce temps rien ne retient les positions du rover : sur 297 événements de ce
  genre, 243 s et 2 574 s de fausse fixation affichée pour les deux rovers d'évaluation, 639 secondes de suite au
  pire. Un récepteur seul ne peut pas séparer une dérive aussi lente de son propre bruit. Le déplacement lent d'une
  base, lui, est vu par la veille du réseau.
- **Détecteur d'interférences : trop de fausses alarmes sur les rovers** (même épreuve) : 1,56 par récepteur et par
  jour à la lettre ; 0,36 en comptant à part les alarmes qui commencent sur une époque manquante du fichier
  (« données manquantes », décision du 05/12/2026), pour 0,1 visé. Aucune sur les bases.
- **Le détecteur n'est pas branché dans le service** (décision du 05/12/2026) : il n'existe que dans le banc
  (`jouer --brouillage`, `--perturber`). Au plus, plus tard et à part : un mode observation, journal seulement,
  désactivé par défaut.
- **Base à horloge libre : le VBS+ la mélange mal avec les autres bases** (vu le 30/11/2026 sur les jours de
  réglage de `docs/reel/protocole-3.md`, réseau Île-de-France). IGNP (Septentrio PolarX5, RGP) n'asservit pas son
  horloge (environ 0,2 ms d'écart, en dérive). Quand IGNP est une base, l'écart à l'entier du niveau commun passe
  de 0,01 à 0,06–0,09 cycle. À MLVL (11,9 km d'IGNP), sur 8 passages d'une heure, rover à deux constellations : le
  second rover d'évaluation fixe 34 % des époques avec le VBS+ contre 81 % avec le VRS, et compte 14 épisodes de
  fausse fixation (5 à 16 cm) là où base seule, VRS et VBS n'en ont aucun ; le premier rover fixe 20 % contre 25 %
  et ne compte pas de fausse fixation. À CHE2 (29 km, IGNP parmi les bases), 8 passages : 51 % contre 71 % pour le
  second rover, 41 % contre 53 % pour le premier, sans fausse fixation. Le réglage de la veille n'y change rien,
  BeiDou et GLONASS non plus. Les mesures d'IGNP sont saines
  (phases propres contre MLVL, outil `phases`) : c'est le VBS+ qui ne ramène pas les mesures d'une telle base à
  l'instant nominal. **Non corrigé ici.** Les bases à bas coût (u-blox F9P) ont la même horloge libre.
- **Dérive lente d'une base en hauteur : non détectée** (décision du propriétaire du 24/11/2026 : documentée comme
  limite connue). Une base qui monte ou descend de 2 cm par heure n'est signalée avant 5 cm que dans 1 à 2 % des
  cas, par la veille livrée comme par le détecteur à troposphère commune (`src/vp_commune.c`) : la hauteur lue par
  le réseau varie d'elle-même d'autant (`docs/reel/resultats-2.md`, § 8). Un saut de 5 cm en plan est vu à l'époque même
  dans 79 à 95 % des cas ; une dérive en plan de 2 cm/h est vue avant 4 cm dans 39 à 76 % des cas par le détecteur
  adaptatif, qui est éteint par défaut.
- **Veille à seuils adaptatifs (`src/vp_adapt.c`) : éteinte par défaut** (même décision). Elle ne tient pas ses
  critères hors du réseau où elle a été réglée (§ 7 du même rapport). Elle a été mise au point avec l'ancien filtre
  de la veille (6 mm), qui est toujours le filtre livré.
- **Réglage de la veille à 12 mm et 2,0 cm : mesuré, refusé** (décision du propriétaire du 04/12/2026 ; le réglage
  livré reste 6 mm et 2,5 cm). Ce qui suit dit ce que ce réglage ferait, pour qui voudrait le reprendre.
  « Ancienne » veille : 6 mm et 2,5 cm, celle qui est livrée ; « nouvelle » : 12 mm et 2,0 cm.
- **Avec ce réglage, les rovers GPS seul au bord du réseau perdent** (le propriétaire en avait fait un cas toléré
  le 29/11/2026). Trois passages réels de rovers GPS seul ont plus de fausses fixations du VBS+ qu'avec le réglage
  livré : Alsace, 14 novembre 2026, 16 h, rovers GPS du nord (22 → 64 époques) et du sud (23 → 39) ; 20 janvier
  2026, 12 h, rovers GPS du nord (0 → 10). Cause, vue à la sonde sur le passage le plus touché : un rover GPS seul à
  six satellites, servi par le plan des bases en extrapolation au bord du réseau, à partir d'une base mal placée
  pour lui. L'ancienne veille écartait cette base par une fausse alerte, par hasard ; la nouvelle, qui fait deux à
  trois fois moins de fausses alertes sur ces jeux, la garde. `docs/reel/resultats.md`, § 5.1.
  **Remesuré le 03/12/2026 avec les deux rovers d'évaluation** (`docs/reel/resultats-3.md`, § 3.3) : le premier
  rover retrouve ces trois passages, et ses rovers à deux constellations y gagnent (101 → 43 secondes, aucun
  passage pire). Le second rover compte en GPS seul 262 → 1 118 secondes, dont **un passage de 0 à 848 secondes**
  (MULH, à 4,3 km d'une base, 14 novembre à 10 h, 5 à 10 cm en plan) : l'ancienne veille y écartait trois bases, la
  nouvelle une seule, et l'erreur commence quand l'ancienne écartait la deuxième.
- **La règle d'acceptation n'est pas tenue à la lettre par ce réglage** (mesuré du 30/11 au
  03/12/2026, `docs/reel/resultats-3.md`). Rovers à deux constellations ou plus, voie VBS+, ancienne → nouvelle
  veille :
  - Alsace (jeux du § 5.1) : premier rover, aucun passage pire ; **second rover, deux passages pires** (BAL2, 0 → 15
    secondes ; LUCE, 187 → 190) et un total qui monte (198 → 205) ;
  - réseaux jamais vus (Nord et Île-de-France, cinq jours, 139 passages) : **un passage pire pour chaque rover**
    (premier rover avec BeiDou, 0 → 18 secondes ; second rover avec GLONASS, 102 → 110, le même épisode compté 8
    secondes de plus) ; totaux 10 → 28 et 15 105 → 14 917 ;
  - banc simulé (graine jamais vue) : aucun passage pire, totaux égaux.
  Les deux rovers ne désignent pas les mêmes passages. Les écarts sont petits, mais la règle demande zéro.
- **Le gain de ce réglage en fausses alertes dépend du réseau et de la durée.** Par passage d'une heure : 1,73 → 0,56
  et 1,44 → 0,75 base écartée en Alsace, 0,78 → 0,43 sur le Nord et l'Île-de-France. Sur 24 heures d'affilée : 99 →
  70 en Alsace (bases hors service 38 % → 30 % du temps), 82 → 75 ailleurs. Une base écartée reste longtemps dehors :
  MAGR est hors service 232 heures sur 240 avec les deux réglages (cause non examinée).
- **Avec ce réglage, une dérive rapide d'une base serait vue plus tard.** Un filtre moins nerveux (12 mm) suit moins
  vite une antenne qui bouge. En simulation (essais du 29/11/2026, retirés avec le réglage) : une dérive de 3 mm par
  minute est écartée à 3,7 cm (3,6 cm avec le réglage livré) ; une dérive dix fois plus rapide à 9,5 cm contre
  6,4 cm, soit une minute plus tard. Un saut reste vu à l'époque même.
- **Les fausses alertes de la veille livrée restent donc entières** : 1,4 à 1,7 base écartée par passage d'une heure
  en Alsace, 0,8 sur le Nord et l'Île-de-France ; sur 24 heures, les bases sont hors service 38 % du temps en Alsace
  et 12 % ailleurs (`docs/reel/resultats-3.md`, § 3 et § 6).
- **GLONASS n'a pas de correction de réseau** : le cœur réseau du dépôt ne le traite pas. Le VBS+ sert ses satellites
  depuis une seule base, sans correction ; les voies VRS et VBS ne le servent pas. Aucun des deux rovers d'évaluation
  ne fixe ses entiers. Les mesures faites avec GLONASS ne disent donc rien de ce qu'un service à correction de
  réseau GLONASS, ou un récepteur du commerce, en tirerait.
- **Mesures faites sur des stations fixes de bonne qualité seulement** : ni mouvement, ni ciel masqué, ni récepteur
  bas coût (même rapport, « Ce que ces mesures ne disent pas pour chaque usage »).

## Écarts aux règles du port (`c_port/REGLES.md`)

1. **Pas d'oracle Rust** (règle 7) : ce code est nouveau, il n'a pas d'équivalent Rust. Ses essais
   sont des essais propres au C : valeurs calculées à la main, ou vérité exacte du simulateur.
   Les modules sur lesquels il s'appuie restent, eux, prouvés identiques au Rust.
2. **Deux compilateurs** : `make normes` (gcc-14 14.2 et clang 18.1, `-std=c23 -Wall -Wextra
   -Wpedantic -Werror`) passe sans avertissement, essais joués avec les deux (écart « gcc-14 non
   vérifié » levé le 21/11/2026). Les mesures du banc sont faites avec le binaire clang 18.
3. Pas de réseau, pas de TLS, pas de PostgreSQL dans ce dossier pour l'instant (règles 3 à 5 sans
   objet).

## Données qui ne vont jamais dans Git

`donnees/` (ignoré) : la sourcetable Centipède (`donnees/sourcetable-centipede.txt`, bases de
particuliers, lue une fois par le propriétaire) et une copie de travail du fichier M³G. `resultats/`
(ignoré) : compteurs et journaux des passages. `donnees-reelles/` à la racine du dépôt (ignoré) :
mesures publiques de stations permanentes (RGP de l'IGN, BKG), téléchargées par `reel/telecharger.sh`
(sources et licences : `docs/reel/resultats.md` § 1).

```sh
build/clang-18/vp_banc reseau --sourcetable donnees/sourcetable-centipede.txt
git show origin/travail/donnees-reseaux-reels:bench/reseaux-reels/stations-m3g.csv > donnees/stations-m3g.csv
build/clang-18/vp_banc reseau --m3g donnees/stations-m3g.csv
```

Données M³G : Observatoire royal de Belgique, https://gnss-metadata.eu, doi:10.24414/ROB-GNSS-M3G,
CC BY 4.0.
