# Moteur GNSS (`crates/gnss-engine`, services `gnss-ppp` et `gnss-ssr`)

Le moteur est une bibliothèque Rust sans dépendance externe de calcul GNSS (nalgebra pour l'algèbre
linéaire, rtcm-rs pour le décodage des messages), construite et validée en boucle fermée sur un
simulateur physique. Deux services du hub l'emploient : `gnss-ppp` (PPP-AR temps réel sur les bases,
post-traitement de fichiers) et `gnss-ssr` (combinaison de flux SSR et publication IGS SSR). Un
troisième, `gnss-sim world`, produit une base simulée cohérente pour les essais sans matériel.

## Ce que couvre la bibliothèque

| Module | Contenu |
| --- | --- |
| `time` | époque GPS continue (secondes entières + fraction), UTC et secondes intercalaires, GLONASS, BeiDou, calendrier GPS, temps sidéral |
| `eph` | éphémérides radiodiffusées depuis RTCM 1019/1020/1042/1044/1045/1046 (et vers 1019/1042/1046), orbites képlériennes (IS-GPS-200, BeiDou GEO), intégration GLONASS (RK4, J2), magasin par satellite et IODE |
| `ssr` | magasin SSR : orbite, horloge, horloge haute cadence, biais de code et de phase, URA, VTEC ; conventions RTCM 1057–1270 et IGS SSR 4076 (t0 à ½ intervalle annoncé, ou à l'époque pour l'intervalle de 1 s ; BDT) ; position et horloge précises |
| `models` | Sagnac, azimut/élévation, Saastamoinen + Niell, ionosphère monocouche et VTEC en harmoniques sphériques, enroulement de phase, Soleil/Lune, marées terrestres IERS 2010, antennes (PCO/PCV, ANTEX) |
| `obs` | observations par satellite et signal depuis MSM4–MSM7 (et encodage MSM7), assembleur d'époques multi-constellation |
| `ppp` | filtre de Kalman étendu **non combiné**, multi-fréquence, multi-constellation : position (statique, cinématique, fixée), horloges par constellation, ZWD, ionosphère par satellite, ambiguïtés par bande ; sauts de cycle (verrouillage, GF, Melbourne–Wübbena), rejet des erreurs grossières sur l'innovation puis **test a posteriori itéré** (la pire observation au-delà de 4 σ est écartée et la mise à jour refaite), ambiguïté réinitialisée après deux rejets de phase consécutifs (saut non détecté), mise à jour de Joseph ; variances de mesure gonflées de (temps de corrélation / Δt) à cadence rapide (5 s par défaut) et de **facteurs de variance** estimés sur les résidus (code, phase ; jamais sous 1), pour une covariance honnête même si le bruit réel dépasse le modèle |
| `lambda` + `ar` | LAMBDA (décorrélation, recherche complète signalée, taux de réussite par bootstrapping, fixation partielle par taux de réussite) et résolution **validée** : test du ratio, cohérence flottant/entier (χ²), identification du satellite en cause, résidus de phase, maintien contrôlé avec retour arrière, raison de chaque refus (voir « Fiabilité des fixations ») |
| `combine` | combinaison de plusieurs fournisseurs SSR : états absolus, alignement des datums d'horloge par constellation, moyenne pondérée robuste, ré-expression en corrections relatives à l'éphéméride de référence, messages IGS SSR |
| `baseline` | ligne de base RTK entre deux stations : simples différences traitées par le filtre PPP (biais de phase nuls → fixation des doubles différences), ionosphère différentielle contrainte, horloge de la référence estimée |
| `network` | ajustement réseau de lignes de base : déplacements par rapport aux positions déclarées, gradient conjugué, repondération danoise, composantes connexes (identifiabilité) |
| `stream` | `Feeder` : flux RTCM brut → éphémérides, SSR, époques d'observations |
| `products` | lecture et écriture RINEX 3 (obs, nav), SP3-c/d, CLK, SINEX BIAS (OSB), ANTEX ; `PreciseProvider` (Lagrange, centre de masse → centre de phase) |
| `provider` | fournisseurs d'états pour le filtre : radiodiffusé (TGD/BGD), SSR, précis |
| `series` | séries de positions journalières : vitesse robuste (Huber), sauts par segmentation binaire, jours aberrants (premier jet des solutions journalières) |
| `sim` | simulateur : constellations de Walker (GPS, Galileo, BeiDou MEO), orbites vraies = radiodiffusées + corrections connues, récepteur avec horloge, atmosphère, marées, enroulement, biais, ambiguïtés, bruit, sauts ; messages IGS SSR « vérité » |

Validation (tests `cargo test -p gnss-engine`, ~1 s) : PPP statique et cinématique convergeant au
millimètre sur le simulateur, PPP-AR fixé à deux et trois fréquences, refus de fixation sans biais de
phase, sauts de cycle détectés, chaîne binaire complète (simulation → RTCM 1019/1046 + MSM7 + IGS SSR
→ lecture → PPP = traitement direct au millimètre), post-traitement en boucle fermée par fichiers
(RINEX/SP3/CLK/BIA), flux temps réel traversant un changement d'éphéméride (IODE) sans perturbation,
combinaison robuste de fournisseurs bruités avec rejet d'un fournisseur aberrant.

## Fiabilité des fixations

Une fixation fausse publie une coordonnée fausse avec un écart-type millimétrique : c'est le cas
le plus dangereux du moteur. Chaque époque, la résolution (`ar::resolve`) n'accepte une fixation
qu'au bout de cette chaîne, et dit pourquoi elle refuse (`Solution.ar`, type `ArSummary`) :

1. **Éligibilité** : élévation ≥ 15°, arc ≥ `min_arc_epochs`, variance flottante ≤ 0,25 cycle²
   (`max_var_cycles2`, réglé sur le PPP ; 1 cycle² pour `gnss-ppp ppk`, voir « Sur fichiers »),
   biais de phase entier (« pas de biais de phase entiers » sinon), GLONASS exclu. Satellite de
   référence par constellation et bande gardé tant qu'il reste éligible.
2. **Fixation partielle par taux de réussite** : dans l'espace décorrélé, le plus grand bloc dont
   le taux de réussite par bootstrapping atteint 0,999 (« taux de réussite 0,9934 < 0,999 » sinon).
3. **Recherche LAMBDA complète** (« recherche interrompue » sinon ; l'ancienne recherche coupait à
   10 000 itérations sans le dire, et un candidat unique valait ratio infini).
4. **Cohérence flottant/entier** : distance du meilleur candidat ≤ quantile 0,999 du χ², avec une
   tolérance de biais de 0,05 cycle par simple différence. Le test du ratio ne voit pas un biais de
   phase faux : pour 0,3 cycle, le ratio tend vers (0,7/0,3)² ≈ 5,4 et passe le seuil de 3, alors
   que la distance croît sans limite à mesure que le flottant se précise.
5. **Test du ratio** ≥ 3 sur ce bloc, **une seule fois** : le bloc n'est jamais réduit pour faire
   passer le ratio (chaque essai de plus est une chance de plus d'accepter un entier faux ; c'est
   ainsi que l'ancien moteur publiait des fixations biaisées).
6. **Identification** (ratio ou cohérence en échec, ou fixation partielle) : pour chaque satellite,
   la part de la distance qui disparaît avec ses simples différences (test du rapport de
   vraisemblance). Il est écarté s'il est significatif, si sans lui le reste redevient cohérent, et
   s'il domine nettement les autres candidats ; la fixation est recommencée (3 satellites au plus).
   Des écarts répartis sur tous les satellites ne désignent personne : refus motivé.
7. **Résidus de phase** de la solution fixée ≤ 4 σ (au-delà de ce que le flottant laissait déjà) :
   un entier faux ou un biais faux sur une ambiguïté déterminée ressort ici ; le satellite est écarté.
8. **Position déterminée** (lignes de base : `max_pos_var_ratio` = 2 ; désactivé en PPP) : une
   fixation partielle validée peut ne rien dire de la position (voies larges seules, ou tout sauf
   la combinaison qui porte la hauteur, dans la première minute). La covariance de la position
   contrainte est comparée à celle d'une fixation complète (toutes les ambiguïtés de nature entière
   au-dessus de 15° connues) : au-delà du rapport 2 dans une direction, la solution n'est pas
   déclarée fixée (« fixation partielle (6 combinaisons entières sur 10) : position pas encore
   fixée »). Seul le statut change : la position contrainte par les entiers validés, meilleure que
   le flottant du filtre, reste publiée avec sa covariance. Banc de ligne de base nulle de la station d'essai
   (10/11/2026) : 63 époques « fixées » fausses sur les 9 cas (jusqu'à 1,06 m en hauteur) avant,
   aucune après ; 540 démarrages à froid : 383 avec fausse fixation avant, aucun après.
9. **Position précise** (lignes de base : `max_pos_sigma_h_m` = 5 cm, `max_pos_sigma_u_m` = 10 cm ;
   désactivé en PPP) : le contrôle précédent compare à une fixation complète et ne dit rien quand
   la fixation complète elle-même ne détermine pas la position. Avec quatre satellites d'une seule
   constellation et une position libre à chaque époque (cinématique), les entiers sont justes et
   la position vaut des décimètres : elle n'est pas déclarée fixée si son écart-type annoncé
   dépasse 5 cm en plan ou 10 cm en hauteur (« ambiguïtés fixées (9 combinaisons entières sur 9),
   mais géométrie trop faible : position connue à 0,04 m en plan et 0,29 m en hauteur
   seulement »). Seul le statut change, comme au point 8. Banc « lignes de base », paire simulée
   à 8,7 km, une seule constellation (10/11/2026) : 233 époques « fixées » fausses sur 26 457
   (jusqu'à 6,7 m en plan et 9,5 m en hauteur), toutes à quatre satellites, avant ; aucune après.
   La règle porte sur l'écart-type et non sur le nombre de satellites : en statique, « au moins
   cinq satellites » aurait retiré 2 083 époques justes, celle-ci 2.
10. **Maintien** (`hold`, désactivé par défaut) : seulement après 10 époques validées au même entier,
    contrainte souple (0,01 cycle) ; contrôlé chaque époque (dérive du flottant > ¼ de cycle, résidus,
    phases rejetées sur deux satellites maintenus) ; s'il est contredit, **retour arrière** : toutes
    les ambiguïtés repartent en flottant, la position est desserrée de 10 cm, pas de nouveau maintien
    pendant 20 époques.

Le bilan (`fixed`, `ratio`, `success_rate`, `n_fixed`/`n_candidates`, `consistency`,
`pos_var_ratio`, `max_resid_sigma`, `excluded` avec la cause, `refusal` et `reason` en clair) est écrit dans
`base_ppp_state.ar` et `base_rtk_state.ar` (migration 0033), affiché sous « Fixation » dans la fiche
de la base, ajouté au CSV et au JSON de `gnss-ppp post` (`ar_reason`, décompte `ar_refusals`).

Essais d'injection (`cargo test -p gnss-engine ar::`), tous sans fixation fausse :

| Essai | Avant | Moteur validé |
| --- | --- | --- |
| Biais de phase SSR faux de 0,3 cycle sur L1 d'un satellite | ancien moteur : 14 fixations « solides » (σh < 2 cm) fausses de 1,5 à 2,6 cm | satellite identifié et écarté à 97 époques sur 121 (aucun autre), 98 à 101 époques fixées, erreur ≤ 7,5 mm |
| Géométrie faible (GPS seul, masque 25°) et bruit réel double du modèle | sans facteurs de variance : fixation fausse de 7 cm pour σ 2,6 cm | facteurs estimés (code ≈ 4, phase ≈ 2), aucune fixation fausse, 40 à 51 époques fixées sur 61 |
| Recherche tronquée (5 itérations) | l'ancienne recherche s'arrêtait à 10 000 itérations sans le signaler | jamais fixée, « recherche interrompue » |
| Maintien puis saut d'un cycle non détecté (GF et MW coupés) sur un satellite | — | phase écartée deux fois, ambiguïté réinitialisée, pas de retour arrière, fixations justes |
| Idem sur deux satellites maintenus | — | maintien retiré, retour arrière, fixations justes ensuite |

Les essais nominaux (PPP-AR deux et trois fréquences, lignes de base, banc multi-récepteurs)
gardent leur disponibilité : 114 époques fixées sur 121, premier fix à la 7ᵉ époque (9ᵉ avant).

Ligne de base, ionosphère différentielle (corrigé le 3/11 après un échec de la CI) : la contrainte
vers zéro était une pseudo-observation répétée à chaque époque ; l'information s'accumulait, le
flottant devenait trop confiant et la hauteur se biaisait dès que l'ionosphère différentielle
n'était pas nulle (projection différente aux deux stations à basse élévation) : jusqu'à 2,4 cm
dans le simulateur selon l'heure, 5,7 cm dans la CI (SIM1 ← SIM0 fixé, ratio 40). Elle est
désormais un processus de Gauss–Markov (`PppConfig::iono_gm`) : état parti de zéro avec l'écart-type
du processus (max(2 ppm × L, 1 cm) au zénith, agrandi par la projection de la couche à 350 km),
ramené vers zéro avec un temps de corrélation de 600 s, sans accumulation. Le biais de code
inter-bandes du récepteur est alors estimé dès la bande 2 (il se logeait dans l'ionosphère libre).
Résultat : biais vertical ≤ 7 mm aux cinq heures essayées, mêmes fixations.

## `gnss-ppp post` : PPP/PPK post-traité

```bash
gnss-ppp post --obs station.obs --nav brdc.nav --sp3 igs.sp3 --clk igs.clk --bia igs.bia --atx igs20.atx \
  --mode static --csv solution.csv --json solution.json
gnss-ppp post --rtcm enregistrement.rtcm            # observations + éphémérides + SSR d'un enregistrement
gnss-ppp post --obs rover.obs --nav brdc.nav --mode kinematic --no-ar --ref x,y,z
```

- Produits précis (SP3/CLK/BIA, plusieurs fichiers journaliers acceptés) → fournisseur « précis » ;
  sinon corrections SSR de l'enregistrement RTCM, traitées au fil de l'eau comme en temps réel ;
  sinon éphémérides seules (métrique, avec TGD/BGD).
- Horloges CLK : interpolation linéaire entre deux enregistrements, **sauf par-dessus un trou**
  (un intervalle d'au moins 1,5 fois le plus court de ses deux voisins : le centre d'analyse a
  écarté le satellite) ; un instant qui tombe exactement sur un enregistrement garde sa mesure.
  Hypothèse : une cadence régulière autour du trou. Une cadence qui change (30 s puis 60 s) fait
  refuser le premier pas de 60 s ; une série de deux points n'a aucun voisin, donc aucun trou
  détecté. Sans horloge CLK, l'horloge du SP3 sert de repli.
- PPP-AR activé dès que des biais de phase existent (BIA ou messages SSR de biais de phase), `--no-ar`
  pour l'empêcher. Antenne récepteur prise dans l'ANTEX d'après l'en-tête RINEX (à défaut de son
  radôme, calibration du même type sans radôme, signalée), décalage ARP de l'en-tête appliqué.
- Sorties : CSV par époque (lat/lon/h, ECEF, écarts ENU à la référence, écarts-types, satellites,
  fixation, ratio, ZWD, RMS), JSON (résumé + époques), résumé sur la sortie standard (moyenne des
  solutions fixées en ECEF, lat/lon/h et ENU par rapport à la référence).
- `gnss-sim files <dossier>` écrit un jeu d'essai cohérent (obs, nav, SP3, CLK, BIA, RTCM, vérité).
  Avec `lat= lon= h= rcv_seed= marker= arp_h=`, deux appels de même graine donnent une paire
  base / rover (mêmes satellites, récepteurs différents) pour `gnss-ppp ppk --base-obs …`.
  Le simulateur est **reproductible** : les mêmes graines redonnent les mêmes fichiers, octet pour
  octet (les RINEX sont datés du début de la simulation). Ce n'était pas le cas avec `rcv_seed=`
  jusqu'au 10/11/2026 (biais du récepteur tirés dans l'ordre d'une table de hachage) ; essais
  `memes_graines_memes_mesures` (moteur) et `files_memes_graines_memes_octets` (`gnss-sim`).
- `gnss-sim network <dossier>` écrit un **réseau** : plusieurs bases et des rovers qui voient les
  mêmes satellites et une atmosphère commune (ionosphère et troposphère fonctions du lieu et de
  l'heure), un RINEX par récepteur et la vérité de chaque mesure. Avec `files`, chaque station a
  sa propre atmosphère ; avec `network`, deux stations éloignées voient ce que le RTK réseau doit
  mesurer.
- `gnss-net` fait tourner le **cœur réseau hors ligne** (`gnss_engine::netrtk`, chantier C-4,
  étape 3) sur un RINEX par base, les éphémérides et les coordonnées publiées : ambiguïtés entre
  bases fixées en deux étages (voie large, voie étroite), fermeture des triangles, corrections
  d'ionosphère et de troposphère par satellite. Il écrit un bilan JSON. Accepté sur le simulateur ;
  pas encore passé sur des données réelles.
- `gnss-ppp record` enregistre le flux brut d'un mountpoint ; `gnss-ppp convert` le convertit en
  RINEX 3 (observations et éphémérides) pour d'autres logiciels ou services PPP en ligne — c'est
  la voie de validation du moteur sur données réelles (comparaison aux produits IGS). Un flux RTCM ne porte
  pas sa semaine : pour un enregistrement de plus de trois jours, donner sa date, `--near AAAA-MM-JJ`
  (ou des secondes Unix). Sans elle, la semaine la plus proche d'aujourd'hui est prise, et c'est dit.

### Antennes de satellite

Le moteur C applique les deux parties de la table ANTEX, chacune une fois :

- le **décalage fixe** (« PCO »), du centre de masse donné par le SP3 au centre de phase moyen : celui de
  la bande 1 dans la position du satellite, puis l'écart des autres bandes sur chaque mesure ;
- la **variation** (« PCV »), ajoutée à la distance calculée de chaque mesure, code et phase, avant toute
  combinaison : `distance = distance au centre de phase moyen + variation(nadir, azimut)`. Le moteur
  Rust ne l'a pas. Sans elle, la hauteur est trop basse de 1 à 3 cm en GPS seul au masque de 10°, d'environ 1 cm
  ou moins en GPS + Galileo, selon le lieu et le ciel.

Conventions, d'après [ANTEX 1.4](https://files.igs.org/pub/data/format/antex14.txt), § 3 : nadir entre la
direction du centre de la Terre et celle du récepteur ; z vers la Terre, y = z × direction du Soleil,
x = y × z ; azimut compté de y vers x. L'azimut ne sert que si la table en dépend (Galileo, QZSS : 1 à
2 mm, jusqu'à 9 mm pour les premiers Galileo). La table est interpolée au nadir et à l'azimut, sans extrapolation au-delà de ses bords.

| Cas | Ce que fait le calcul |
| --- | --- |
| Plusieurs entrées pour un satellite | celle valable à l'heure d'émission |
| Bande sans étalonnage (L5 des GPS IIR et IIF) | décalage **et** variation de la bande 1, jamais l'un sans l'autre |
| Satellite absent de la table à cette date | ni décalage ni variation ; `post` le nomme à l'écran et dans `satellites_without_antenna` ; un levé (`survey`) l'écarte du calcul et le nomme dans ses avertissements |
| Valeur non finie, plus de 10 m de décalage ou plus de 200 mm de variation (`igs20.atx` : au plus 3,5 m et 43 mm) | l'entrée ne compte pas : satellite traité, et nommé, comme absent de la table |
| Une bande de l'entrée a un décalage mais pas de variation | décalage seul, aucune variation pour ce satellite ; nommé à l'écran et dans `satellites_without_variation` par `post`, dans les avertissements par `survey` |
| Aucun des satellites employés dans la table, ou pas de table, avec des orbites SP3 | `post` calcule, le dit à l'écran et nomme tous les satellites ; un levé est refusé (`survey` s'arrête, le hub refuse l'adoption) |
| Variation nulle | position identique au bit près à celle d'avant |
| Plusieurs fichiers ANTEX | les satellites viennent du premier seulement |
| Orbites SSR (`live`, `post --rtcm`) | variation si `PPP_SSR_SAT_PCV=1`. Le standard [IGS SSR 1.00](https://files.igs.org/pub/data/format/igs_ssr_v1.pdf), § 4.1, la demande, mais elle n'a pas été mesurée sur un flux réel : éteinte par défaut |
| Ligne de base, PPK, RTK de contrôle, VBS | non appliquée : elle s'annule presque entre deux récepteurs proches (2 à 3 mm au plus à 100 km, sur un satellite bas) |

Limite en direct : le calcul n'ajoute pas l'écart de décalage entre les bandes d'un satellite. Pour les GPS IIIA, L1 et L2
sont à environ 0,5 m l'une de l'autre dans `igs20.atx`. La position flottante bouge de moins de 2 mm (simulation) : la
combinaison sans ionosphère absorbe l'écart. La fixation des entiers peut en souffrir, si les biais de phase du
fournisseur ne le contiennent pas déjà. Vérifier cette convention avant de l'ajouter, pour ne pas le compter deux fois.

Limites : le satellite est supposé orienté selon la règle nominale, même en éclipse ; la même valeur
sert au code et à la phase. Mesure sur données simulées (12 h, masque de 10°, `igs20.atx`) : la hauteur
monte de 23 mm en GPS seul et de 6 mm en GPS + Galileo. Essais : `make check-antenne-satellite
essai-antenne-satellite` dans `c/rtkc-hub`.

## `gnss-ppp live` : contrôle des coordonnées des bases

Pour chaque base `ppp_enabled`, le service s'abonne à son flux (observations, éphémérides) et calcule
sa position en PPP-AR statique avec les corrections SSR d'un mountpoint du caster : la sortie combinée
de `gnss-ssr` par défaut, ou le mountpoint désigné dans les réglages (`PATCH /ppp`, champ
`ppp_mountpoint`, p. ex. un flux SSR externe proxifié par le caster).

- Cadence `ppp_interval_s` (défaut 5 s), historique toutes les `ppp_log_interval_s` (60 s) dans
  `base_ppp`, dernier état dans `base_ppp_state` (statut `connecting` / `waiting` / `converging` /
  `float` / `fixed` / `down` / `error`, écarts E/N/U à la référence de la base, écarts-types, satellites,
  ratio, ZWD, moyenne des solutions fixées).
- Alerte `ppp:offset:<base>` quand une solution **fixée** s'écarte de la référence de plus de
  `ppp_offset_warn_m` (5 cm), résolue quand elle revient dessous ; `ppp:silent:<base>` sans
  solution depuis le départ (plus de 60 époques refusées), ou sans solution **neuve** depuis
  `PPP_SILENT_AFTER_S` secondes (1800, soit 30 minutes) quelle qu'en soit la cause (corrections
  absentes, flux de la base muet), résolue à la solution suivante ou quand la base quitte le suivi.
  Le délai repart au redémarrage du service.
- Changer le **repère, l'antenne, le point de référence, ou la hauteur** quand la référence est au
  repère au sol relance le suivi de la base dans les 15 s environ (hub C) : la position et la moyenne
  calculées avec l'ancien réglage sont effacées, l'alerte `ppp:offset` est fermée et la convergence
  recommence. Attendre cette relance avant d'adopter une position : pendant ces quelques secondes, la
  moyenne proposée est encore celle de l'ancien réglage. Changer seulement les coordonnées de
  référence ne relance rien. Les liaisons RTK de contrôle suivent la même règle, pour la base et pour
  sa référence. Au démarrage du service, les moyennes gardées en base (PPP et RTK) sont oubliées.
- Une époque en avance de plus de 5 s sur l'heure du serveur est refusée par les liaisons RTK de
  contrôle (hub C). L'heure du serveur doit donc être juste : avec plus de 5 s de retard, toutes ces
  liaisons s'arrêtent, et leur état en donne la raison.
- `POST /ppp/bases/{mp}/adopt?min_n=60` adopte la moyenne des solutions fixées comme référence
  (`ref_source = ppp`, journalisée dans `base_positions`) : elle sert ensuite au relais
  transformateur, au VBS (`base_cache.json`) et à l'écart QC. Le hub C ajoute ses conditions : 720
  solutions au moins par défaut, dernière solution fixe et de moins de 10 minutes
  ([adoption-ppp.md](hub-c/adoption-ppp.md)).
- Antenne récepteur : avec un fichier ANTEX (`PPP_ANTEX`, `./data/antex/igs20.atx`), le modèle PCO/PCV
  de l'antenne réelle (back-office, sinon document de station, sinon 1033) est appliqué
  (`feed.antenna_model`) et la solution, à l'ARP, est ramenée au **point de la référence** (voir
  « Repères et points de référence ») ; sans modèle, elle se rapporte au centre de phase.
  **Radôme non calibré** (10/11/2026) : quand l'ANTEX ne connaît pas l'antenne avec son radôme, la
  calibration du **même type sans radôme** (« NONE ») est prise, comme le font les centres
  d'analyse de l'IGS, RTKLIB et MRTKLIB (`Antex::receiver_or_no_radome` ; jamais la calibration
  individuelle d'un autre exemplaire). Avant, la station n'avait aucune correction : le décalage
  entier du centre de phase (5 à 15 cm en hauteur) au lieu de l'effet du seul radôme (quelques
  millimètres). Le repli est toujours dit : `feed.antenna_model` porte le nom « … NONE » et
  `feed.point` la mention « calibration sans radôme » (PPP), note de la liaison (RTK), message et
  champ `calibration` / `antenna_calibration` = `no_radome` du bilan JSON (`gnss-ppp post`, `ppk`).
  À la mise en service, la hauteur PPP d'une base dans ce cas change d'autant : à vérifier sur
  le serveur d'essai avant fusion. Le service Ginan garde sa propre recherche (inchangée).
- **Antennes de satellite, en direct** : le moteur suppose des orbites SSR au centre de phase. Seuls ces flux conviennent
  (noms en `SSRA…`) ; un flux au centre de masse (`SSRC…`) fausserait la position, et rien ne le détecte. La variation
  n'est appliquée que si `PPP_SSR_SAT_PCV=1` (voir « Antennes de satellite »).
- Ce que le PPP d'une base **ne fait pas** : il ne corrige pas son flux (la 1005 reste celle de la
  base ; le relais transformateur peut la réécrire depuis la référence adoptée).

Charge : un filtre par base, quelques millisecondes par époque ; à 5 s sur une dizaine de bases, le
service reste négligeable sur le Pi.

Machine surchargée (ou binaire non optimisé : 150 à 200 ms par époque en `cargo build` sans
`--release`) : le temps réel ne traite pas le passé. Les calculs des filtres (PPP et lignes de base)
sont menés hors des fils de l'exécuteur asynchrone, pour que la lecture des flux et les écritures en
base de données ne les attendent pas ; une époque en retard de plus de 10 s sur le fil de l'eau de son
flux (la latence propre du flux — relais, liaison lente — n'est pas un retard) est **sautée**, en PPP
comme en ligne de base : le service suit alors la cadence que la machine soutient, et `feed.late`
(époques sautées) et `feed.lag_s` (retard de la dernière époque traitée) le disent dans l'état PPP.
Sans cela, le retard croissait sans limite ; or le magasin SSR ne garde que les dernières corrections
reçues, valables 60 s autour de leur époque : passé une minute de retard, plus aucun satellite n'était
utilisable (« pas assez de satellites utilisables (0) », essai de bout en bout du 10/11/2026 sur une
machine d'intégration à deux cœurs). Ce cas se lit désormais dans le détail de l'état :
« observations en retard sur les corrections SSR de N s », ou « corrections SSR en retard sur les
observations » quand c'est le flux SSR qui s'arrête.

## Repères et points de référence

Toute position qui entre dans une comparaison passe par la même chaîne (`gnss-engine::frames`,
`hub::ppp::{change_frame, RefPoint}`) :

| Où | Calcul | Rendu |
| --- | --- | --- |
| PPP d'une base | IGS20 ≈ ITRF2020 à l'époque de la mesure, ARP si l'antenne réelle est modélisée | repère de la base (`ref_frame`, toujours écrit avec la position), puis point de sa référence |
| Ligne de base A → B | position déclarée de A ramenée en ITRF2020 à l'époque (repère des éphémérides), et à l'ARP si les deux antennes sont modélisées ; mise à jour quand elle glisse de plus de 0,5 mm (≈ 2,5 cm/an entre ETRF2000 et ITRF2020) | repère et point de la position déclarée de B ; A enregistrée telle que déclarée, dans le repère de B |
| Ajustement réseau | vecteurs entre positions déclarées ramenées au repère du réseau | position déclarée de chaque base, dans son repère, plus le déplacement estimé |
| Levé absolu | ITRF2020 à l'époque moyenne | ITRF2020 et ETRF2000, à l'ARP, au centre de phase L1 et au repère ; le point choisi à l'adoption devient `ref_point` |
| VBS | coordonnées du document importé, avec son repère | inchangées (un seul document, un seul repère) |

**Repères.** ITRF2020 → ETRF2000 : EPSG 10586 (EUREF TN-1, mars 2024 ; paramètres vérifiés
le 3/11 sur le registre EPSG, valeurs de test identiques à PROJ 9.8.1). RGF93 v2b = ETRF2000 à
l'époque 2019.0 ; une solution de 2026 transformée en ETRF2000 « à l'époque 2026 » diffère de RGF93
v2b par les vitesses intra-plaque résiduelles (≲ 1 mm/an en France métropolitaine), négligées
aujourd'hui : il faudra un champ de vitesses pour les solutions journalières millimétriques.
Quand une solution colle à la référence dans l'autre repère (≈ 1 m d'écart en 2026) mais pas dans
le repère déclaré, l'alerte d'écart le dit (« la référence semble exprimée en ITRF2020 »).

**Points.** RTCM 1005 donne l'ARP ; une référence au repère au sol y est ramenée avant diffusion, ou
refusée sans hauteur d'antenne ([`hub-c/point-reference.md`](hub-c/point-reference.md)). Les bases Centipède annoncent **ADVNULLANTENNA** : leur position
est alors celle du **centre de phase L1** (ARP + PCO L1 de l'antenne réelle, ≈ 6 cm en hauteur pour
une antenne de type ANT3B). La colonne `bases.ref_point` (`arp`, `apc_l1`, `marker`) le dit ;
NULL : déduit de l'antenne annoncée (ADVNULLANTENNA ou NONE → `apc_l1`, sinon ou 1033 pas encore vue → `arp`). Le hub exprime ses
solutions au point de la référence ; sans cela, une antenne réelle connue (ANTEX) face à une
référence au centre de phase ferait un faux écart vertical de plusieurs centimètres, et deux bases
d'antennes différentes un faux déplacement en réseau. Sans modèle ANTEX, la solution est au centre
de phase approché (mélange L1/L2) : quelques centimètres d'incertitude verticale face à une
référence à l'ARP, signalés dans `feed.point` et dans la note de la liaison.

## Ligne de base RTK entre bases voisines (contrôle sans SSR)

`gnss_engine::baseline` : simples différences entre stations (B − A) des observations, traitées
par le filtre PPP non combiné comme des observations « de B » (on y ajoute la distance géométrique
de A, moins l'horloge satellite, plus la troposphère modélisée et l'horloge récepteur de A estimée
sur ses codes). Horloges et biais satellites, marées, enroulement de phase s'annulent ; les erreurs
d'orbite radiodiffusée ne pèsent que par le rapport ligne de base / distance (1 m → 0,5 mm à
10 km) ; l'ionosphère différentielle est un processus de Gauss–Markov centré sur zéro (2 ppm de la
ligne, 600 s) ; les doubles
différences d'ambiguïtés sont entières et le module `ar` les fixe avec des biais de phase nuls.
Test : deux mondes simulés à 12 km (mêmes satellites, récepteurs différents) → B retrouvée à
2 / 6 / 8 mm (E/N/U), fixée dès la première minute, avec les seules éphémérides du flux.

Dans le hub (`gnss-ppp live`, superviseur `rtk`) : pour chaque base `rtk_enabled`, la base active
la plus proche ayant une position de référence (≤ `rtk_max_km`, 60 km par défaut, ou
`rtk_reference` imposée) sert de référence ; deux abonnements, époques synchronisées, solution à
1 Hz, état `base_rtk_state` (écarts à la position déclarée) et historique `base_rtk` toutes les
30 s. La surveillance automatique préfère ces écarts à ceux du PPP quand ils existent. Limite : la
position de B est relative à la **référence déclarée** de A ; si A est fausse, B hérite de l'erreur
(l'essai de bout en bout le vérifie : SIM1 suit le décalage de SIM0 jusqu'à l'adoption de sa
position PPP, puis revient à zéro).

Sur fichiers : `gnss-ppp ppk --base-obs <rinex> --rover-obs <rinex> --nav <nav> --base-pos x,y,z
[--atx <f>] [--systems G,E] [--elev <deg>] [--start <s> --end <s>] [--q 0]` fait le même calcul
depuis deux RINEX 3 de stations de référence. `--base-pos` est la position publiée du **repère** de
la base ; les hauteurs d'antenne viennent des en-têtes et le rover est rendu à son repère ; les
calibrations ANTEX ne sont appliquées que si les deux antennes sont connues (radôme non calibré :
calibration du même type sans radôme, signalée dans le bilan). C'est l'entrée du banc
« lignes de base réelles » (`bench/mrtklib/jeux/lignes-de-base.sh`, chantier C-4, étape 1), qui
compare le moteur à MRTKLIB et aux coordonnées publiées entre 1 et 140 km. Le moteur n'a encore
été éprouvé qu'au simulateur (≈ 12 km) et sur la ligne de base nulle de la station d'essai : les chiffres à
distance réelle sont à venir.

**Délai de première fixation en PPK** (`crates/hub/src/ppk.rs`, 10/11/2026). Deux réglages le
tenaient, à 30 s, entre 4,5 et 10 minutes :

- l'arc minimal valait 10 époques quelle que soit la cadence (10 s à 1 Hz, 4,5 min à 30 s). Il est
  compté **en temps** : 10 s d'arc et au moins deux époques (`MIN_ARC_S`, `MIN_ARC_EPOCHS`), d'après
  la cadence mesurée sur les époques du rover : 10 époques à 1 Hz (inchangé), 2 à 30 s, 100 à 10 Hz.
  Le bilan JSON donne la cadence et l'arc retenus (`interval_s`, `min_arc_epochs`) ;
- le seuil de variance des ambiguïtés candidates, 0,25 cycle², venait du PPP, où une fixation
  prématurée était fausse. C'était lui le vrai frein : à 30 s les ambiguïtés ne passaient dessous
  qu'entre la 4e et la 8e époque, et lever le seul arc minimal ne changeait rien. En PPK il vaut
  1 cycle² (`MAX_VAR_CYCLES2`) ; le contrôle « position déterminée » arrête déjà les fixations qui
  ne déterminent rien. Mesures (GPS + Galileo, médiane de la première fixation, aucune fausse
  fixation) : paire simulée à 8,7 km et 30 s, 5,0 → 1,0 min ; ligne de base nulle réelle de la station d'essai à
  30 s, 5 → 1 à 1,5 min ; la même à 1 Hz (123 démarrages à froid), 60 → 12 s.

Le RTK temps réel du hub (contrôle entre bases) garde ses réglages (arcs de 30 époques,
0,25 cycle²) : à revoir avec les mêmes mesures, sur le serveur d'essai.

### Récepteurs de marques différentes (banc multi-récepteurs)

Plusieurs pièges propres aux mélanges de récepteurs sont traités dans la ligne de base, chacun avec
un essai en simulation (`cargo test --release -p gnss-engine baseline -- --nocapture`) :

- **Ligne de base nulle** (deux récepteurs sur la même antenne) : B retrouvée à 0,1 mm.
- **Signaux différents** : seules les simples différences d'un même code de signal sont formées ;
  un récepteur limité à GPS L1 face à un tri-fréquence reste fixé (≤ 1,5 cm).
- **Un seul code par bande** : si un récepteur fournit L2W sur certains satellites et L2L sur
  d'autres, et que les deux récepteurs n'alignent pas ces codes de la même façon (quart de cycle),
  les doubles différences mélangées ne sont plus entières. La ligne de base retient un seul code par
  constellation et par bande (le plus fréquent, choix stable ; l'arc repart si on doit en changer).
  Sans cette règle, l'essai fixe faux à 41 cm ; avec, 5 mm. Les codes retenus sont affichés dans le
  détail de chaque liaison (« signaux communs : G1C G2W E1C E5Q »).
- **Variantes d'un même signal** : un X20P fournit les voies combinées (G2X, G5X, E1X, E5X…)
  là où d'autres récepteurs donnent la voie pilote (G2L, G5Q, E1C, E5Q…). Ces variantes
  (données, pilote, combinée) sont appariées ; leur décalage de phase propre au récepteur est
  constant et s'annule parce que la paire de codes retenue (« E1X/C ») est la même pour tous les
  satellites. Les signaux distincts (GPS C/A et L1C, L2C et L2P, BeiDou B2I et B2b) ne sont
  jamais mélangés.
- **Époques datées juste avant la seconde** (horloge non asservie, X20P converti par RTKBase :
  N,999 s) : appariement à la seconde ronde la plus proche (tolérance 20 ms) ; chaque station est
  modélisée à son propre instant, donc l'écart de datation ne coûte rien (essai à 1 ms : 7 mm).
- **Demi-cycles non résolus** (indicateur MSM) : la phase reste dans le filtre mais hors de la
  fixation tant que l'indicateur est posé ; un changement d'indicateur fait repartir l'arc. Sans
  cette règle : −21 cm en hauteur ; avec : ≤ 1 cm.
- **GLONASS** est toujours hors fixation (biais inter-fréquences propres à chaque fabricant).

## Ajustement réseau : quelle station a bougé

Une ligne de base ne mesure la position d'une station que relativement à la position **déclarée**
de sa référence : si la référence est fausse, la station contrôlée paraît avoir bougé. Avec
plusieurs voisines par base (`rtk_neighbours`, 2 par défaut), `gnss_engine::network` ajuste
l'ensemble : inconnues = déplacement de chaque station par rapport à sa position déclarée ;
observations = chaque liaison A → B donne `u_B − u_A` (médiane des 30 dernières minutes de
solutions fixées, recalculée sur les positions déclarées actuelles, écart-type robuste) ; chaque
station porte une contrainte « immobile » (σ 1 cm). Résolution par gradient conjugué (laplacien
pondéré, sans matrice dense), puis repondération danoise des contraintes (poids × exp(1 − (r/k)²)
au-delà de k = 2,5) : le déplacement est attribué à la station qui a bougé au lieu d'être réparti
sur ses voisines. Il faut au moins trois stations reliées (deux seulement : « ambigu »).
Tests : triangle, chaîne, réseau de 60 stations bruité (une station déplacée de 3 cm retrouvée à
quelques mm, aucune fausse alarme), paire isolée, réseau immobile.

Dans le hub, le superviseur RTK de `gnss-ppp live` ouvre **un seul abonnement par mountpoint**,
partagé entre toutes les liaisons qui l'utilisent (époques et éphémérides diffusées), lance une
tâche par liaison (base, référence) et ajuste le réseau chaque minute (`base_network` : verdict
`moved` / `ambiguous` / `stable`, déplacement E/N/U, position corrigée, poids final). La
surveillance automatique prend ce verdict en priorité ; la correction automatique peut adopter la
position corrigée par le réseau.

Coût mesuré (`cargo test --release -p gnss-engine baseline_cout -- --ignored --nocapture`) :
≈ 1,1 ms par époque et par liaison (19 à 26 satellites, trois ou quatre constellations, x86), soit
quelques centaines de liaisons à 1 Hz par cœur sur un Raspberry Pi 5 (2 à 3 fois plus lent) : un
réseau de plusieurs centaines de bases à deux voisines tient sur le serveur d'essai. L'ajustement réseau
lui-même est négligeable (gradient conjugué, 60 stations en moins d'une milliseconde).

## Couplage RTK + PPP : un contrôle indépendant entre les deux chaînes

`gnss_engine::hybrid` (contrôle croisé du PPP et du RTK)
est branché dans `gnss-ppp live` depuis le 4/11 : pour chaque
base suivie à la fois par PPP et par RTK, la tâche PPP et les tâches RTK (une par liaison) déposent
leurs solutions, déjà dans le repère de la base et au point de sa référence, dans un dépôt commun
(`hub::hybrid`). À chaque époque PPP, la solution RTK **de la même époque** (tolérance 50 ms, la
mieux déterminée s'il y a plusieurs voisines) lui est appariée ; une solution PPP sans RTK n'est
couplée seule qu'après un délai de grâce de 2 s (le RTK, qui attend les deux bases, arrive souvent
après), jamais extrapolée. Seules des branches **solides** entrent (fixées, σh < 2 cm, σu < 5 cm,
pas de fixation partielle, pas de PPP flottant) ; test de cohérence χ² à 3 degrés (α = 0,001,
plancher 5 mm) sur l'écart entre les deux branches, puis intersection de covariances au poids qui
minimise la trace (cohérente quelle que soit la corrélation, inconnue, des deux chaînes).

Ce que le hub en fait : l'état `base_hybrid_state` (mode `fused` / `rtk_only` / `ppp_only` /
`inconsistent` / `refused`, écart E/N/U à la référence déclarée, σ, poids RTK, χ² et seuil,
voisine appariée, compteurs) toutes les 5 s, l'historique `base_hybrid` toutes les 30 s
(`GET /bases/{mp}/hybrid?hours=`), et l'alerte `hybrid:inconsistent:{mp}` quand les deux chaînes
se contredisent depuis 10 min sans une seule époque couplée : base déplacée, référence voisine
fausse ou produits SSR défaillants, sans attendre le levé de la nuit. **La position couplée n'est
jamais adoptée comme référence** et ne rétroagit sur aucun des deux filtres. Un changement de
référence de la voisine remet le coupleur à neuf. Essai e2e : SIM0 (PPP par SSR simulées, RTK
depuis SIM1 ou SIM2) couplée, χ² sous le seuil, écart au centimètre de la référence adoptée.

## `gnss-ssr` : combinaison et publication SSR

Sources (`POST /ssr/sources`) : mountpoints du caster local (`host` vide) ou d'un caster externe ;
genre `ssr` (corrections) ou `eph` (éphémérides radiodiffusées auxquelles rapporter les corrections :
le flux d'une base suffit). Identifiants : `username` et `password` enregistrés côté serveur (le mot de
passe n'est jamais rendu par l'API : `has_password`), ou à défaut `auth_env`, nom d'une variable
d'environnement du service (`utilisateur:motdepasse`, fichier `.env.ssr` à côté de `docker-compose.yml`).

**Bascule** : les sources `ssr` d'un même `failover_group` (défaut : la source seule) se remplacent.
À chaque combinaison, le service retient par groupe la source de plus petite `priority` qui reçoit
(données de moins de 30 s avec des satellites) ; les autres restent connectées en secours. Une source
qui se tait cède la place à la suivante (alerte `ssr:failover:<groupe>`, levée au retour) ; quand elle
revient, elle reprend la main. Une source qui envoie encore, mais dont les horloges ont plus de 50 s ou les orbites
plus de 110 s, cède aussi la place : la combinaison demande que chaque correction reste valable 10 s de plus, dans la
limite de 60 s et 120 s. Si ses horloges arrivent seulement trop lentement, elle ne reprend la main qu'après une minute
de bonne cadence. `ssr_source_state.active` indique la source en service.

Toutes les `update_interval_s` (5 s), le service combine les fournisseurs (`max_clock_dev_m`,
`max_orbit_dev_m`, `min_providers`, biais de phase repris du fournisseur `phase_bias_from`) et pousse le
résultat en IGS SSR (4076 : orbite+horloge, biais de code, biais de phase) sur `output_mountpoint`
(`SSRA00RTK0`), déclaré dans la sourcetable et `source.auth` par le hub. États : `GET /ssr` (par source :
connexion, messages, satellites, âges, décalage d'horloge estimé et RMS par rapport au combiné ;
combiné : satellites, dispersion, messages publiés).

Le flux combiné est consommable par tout client PPP acceptant l'IGS SSR, et par `gnss-ppp live`.

## Simulateur temps réel : `gnss-sim world`

```bash
gnss-sim world caster 2101 SIM0 <mdp> ssr=SSRA00SIM0:<mdp0> ssr=SSRA01SIM0:<mdp1>:0.02:0.02:0.5 \
  lat=45.0 lon=3.0 h=500 offset_enu=0.10,-0.05,0.20 truth=/tmp/truth.json
```

Base physiquement cohérente à 1 Hz (1005, 1033, 1019/1046, MSM7 GPS+Galileo avec de vraies mesures) et
flux IGS SSR décrivant la vérité, chacun avec son bruit et son décalage d'horloge ; `offset_enu` décale la
1005 de la vérité pour éprouver le contrôle de coordonnées. L'essai de bout en bout (`scripts/e2e.sh`)
enchaîne : base + deux flux SSR simulés → `gnss-ssr` combine (décalage d'horloge du second fournisseur
retrouvé) et publie → `gnss-ppp live` converge, signale l'écart de la 1005, adoption de la référence à
quelques millimètres de la vérité.

## Atmosphère régionale (PPP-RTK)

Module `atmo` et réglages `atmo_enabled` / `ppp_iono_constraint` (`PATCH /ppp`) :

- **Extraction** : pour chaque base suivie dont la solution est fixée, `gnss-ppp live` tire du filtre
  le ZWD et, par satellite, l'ionosphère oblique (STEC au point de percée, couche à 450 km), toutes
  les 30 s (`base_atmo`).
- **Champ régional** : `gnss-ssr` ajuste à chaque cycle un champ VTEC plan en latitude/longitude sur
  les bases fraîches, par **différences entre satellites** par station et par constellation — le biais
  de code du récepteur, que l'état ionosphérique d'un PPP non combiné porte en commun, disparaît et
  n'est rendu qu'à titre d'information (`station_bias`). Le ZWD est interpolé en distance inverse
  après réduction en hauteur, sur les seules bases dont le ZWD a convergé (σ ≤ 3 cm,
  `ZWD_NODE_SIGMA_MAX`) : une position fixée ne dit rien du ZWD, qui garde 8 à 9 cm d'incertitude
  et jusqu'à 5 cm d'erreur à la première fixation et passe sous 3 cm après 5 à 6 minutes (simulateur,
  3/11 ; la CI avait publié 0,068 m pour 0,12 m juste après un redémarrage du PPP de SIM0). Le champ est publié dans le flux combiné en message VTEC (IGS SSR 201,
  harmoniques de degré 2 ajustées sur la région, qualité = incertitude au bord) ; état dans
  `GET /ssr` → `state.atmo`.
- **Contrainte** : un PPP consommateur (`Ppp::process_with`) applique le VTEC reçu en
  pseudo-observations sur les différences entre satellites de ses états ionosphériques — son propre
  biais récepteur reste libre. Sur le simulateur (quatre bases autour d'un rover) : VTEC retrouvé
  à 0,3 TECU, ZWD à 2 mm, premier fixe du rover à 13 époques au lieu de 16.
- **ZWD en contrainte** : disponible (`RegionalModel::zwd_constraint`) mais inactif par défaut :
  sur simulateur, il accélère encore la fixation mais reporte en hauteur (× 3) les quelques
  millimètres de biais des ZWD de stations encore jeunes ; à activer quand les bases fixées
  tournent depuis plus d'une heure.
- **Limites** : champ plan (une région de quelques centaines de kilomètres), pas de gradients
  d'ordre supérieur ni de STEC par satellite (messages CSSR) ; les rovers Centipède actuels ne
  consomment pas ces messages, le bénéficiaire est le PPP du hub (et tout client IGS SSR 201).

## Périmètre et choix

- **Moteur de correction réseau (VRS/MAC)** : non développé comme service. La station virtuelle
  (`vbsd`, millipede-vbs-service) couvre ce besoin pour les rovers Centipède ; le hub l'alimente avec
  les coordonnées contrôlées par le PPP. Le calcul entre bases (module `netrtk`, commande
  `gnss-net`) existe hors ligne, comme outil de mesure : il ne sert aucun rover.
- **GLONASS** : décodage, orbites (RK4, J2), 1020 encodé, FDMA, PPP flottant ; exclu de la fixation
  (biais inter-fréquences) ; simulé (24 satellites, chaîne binaire validée : 111/121 fixées avec
  GPS+Galileo, 2 mm). Convention d'horloge vérifiée : la relativité périodique, que le consommateur
  ajoute pour GLONASS, est retirée de la correction SSR émise. **BeiDou** : orbites, 1042, MSM 1127, SSR, PPP-AR ; simulé (24 MEO, chaîne binaire
  validée à trois constellations). QZSS : orbites, SSR, PPP ; non simulé.
- **Flux SSR réels** : le service a été validé sur des flux simulés conformes à l'IGS SSR et sur
  l'encodage/décodage RTCM SSR ; le branchement de fournisseurs réels (IGS RTS, BKG…) demande leurs
  identifiants, fournis par l'exploitant hors base de données.
