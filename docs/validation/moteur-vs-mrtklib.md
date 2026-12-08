# Validation de gnss-engine contre MRTKLIB (lot 2)

Demande du propriétaire (8/11/2026) : « mettre MRTKLIB en test indépendant vis-à-vis du moteur ».
Outils : [`bench/mrtklib/`](../../bench/mrtklib/README.md).

## Pourquoi

`gnss-engine` (PPP-AR, LAMBDA, lignes de base, ajustement réseau) est validé surtout en boucle fermée
sur `gnss-sim`, qui partage ses conventions : une erreur de modèle commune aux deux reste invisible.
Le hub s'appuie pourtant sur ce moteur pour des décisions automatiques (adoption de coordonnées,
rétrogradation, quarantaine). Il faut donc le confronter à des **données réelles**, à un **second
moteur** reconnu (MRTKLIB) et à une **référence externe** (Bernese, combinaison IGS).

## Protocole

1. Mêmes fichiers d'entrée pour les deux moteurs (observations, éphémérides, SP3, CLK, OSB, ANTEX).
2. Même configuration de principe : PPP-AR statique, GPS + Galileo, masque 15°, biais de phase OSB.
3. Mesures par `compare.py` :
   - taux de fixation des ambiguïtés ;
   - temps de convergence (dernier instant à partir duquel l'erreur reste sous 10 cm en plan et en hauteur) ;
   - écart E/N/U à la référence, moyenne des solutions finales ;
   - écart 3D entre les deux moteurs, sur la même fenêtre.

## Seuils

| Contrôle | Jeu court (2 h) | Jour complet (24 h) |
| --- | --- | --- |
| Écart à la référence, plan | 15 cm (garde-fou, voir jeu 1) | 2 cm |
| Écart à la référence, hauteur | 15 cm | 4 cm |
| Écart entre moteurs, 3D | 3 cm | 1 cm |
| Taux de fixation de gnss-engine | au moins celui de MRTKLIB moins 10 points (`--max-fix-gap`) | idem |

**Règle proposée pour le hub** : tant que les seuils « jour complet » ne sont pas tenus sur au moins
trois stations IGS et sur les bases de la station d'essai, une alerte de mouvement issue de `gnss-engine` reste un
**avertissement** et ne déclenche ni rétrogradation ni quarantaine automatique.

## Jeux

| Jeu | Données | Référence | Exécution |
| --- | --- | --- | --- |
| 1. GEONET 3034 | Trimble Alloy, 21/01/2026 00:00-02:00, 30 s, CODE MGEX final (fournis par MRTKLIB) | F5 du GSI (Bernese, ITRF2014), solution journalière | hors ligne |
| 2. Stations IGS | un jour à 30 s, CODE final, ANTEX igs20 | SINEX journalier combiné IGS | Internet requis (PC, le serveur d'essai) |
| 3. Base nulle de la station d'essai | STN1 à STN4 sur la même antenne, enregistrés en même temps depuis le caster (lecture seule) | ligne de base nulle (0 mm), sans référence externe | `jeux/base-nulle-54.sh`, accès au caster requis (PC, le serveur d'essai) |
| 4. Lignes de base réelles | paires de stations RGP / EPN de 1 à 140 km, deux jours à 30 s, éphémérides radiodiffusées, ANTEX igs20 | coordonnées publiées (SINEX hebdomadaire de l'EPN) | `jeux/lignes-de-base.sh`, Internet requis (PC, le serveur d'essai) ; essai hors ligne : `jeux/lignes-de-base-simule.sh` |

## Résultats

### Jeu 1 : GEONET 3034, 2 h (8/11/2026, `evolution` 538c40d, MRTKLIB 9a15066)

| | gnss-engine | MRTKLIB |
| --- | --- | --- |
| Époques | 241 | 241 |
| Taux de fixation | **0 %** | 32 % |
| Convergence (10 cm) | 8 min | 6 min |
| Écart à F5, E / N / U (mm), 30 min finales | −10,6 / −6,8 / +66,6 | −23,5 / −5,7 / +70,0 |

Écart entre moteurs (gnss-engine − MRTKLIB) : E +12,9, N −1,1, U −3,4 mm, soit **13,4 mm en 3D**.

Verdict du banc : **échec** sur le contrôle `gnss_engine_fixes` (0 % contre 32 %) ; les autres contrôles passent.

Lecture :

- **Les deux solutions flottantes concordent** (13 mm en 3D après 2 h) et sont toutes deux à environ
  7 cm au-dessus de F5. Ce décalage commun vient du point de référence et de l'antenne : le type
  « TRM159900.00 GSI6 » est absent de l'ANTEX fourni, donc aucun des deux moteurs n'applique la PCO/PCV
  du récepteur. Le test de régression de MRTKLIB tolère d'ailleurs 15 cm sur ce jeu.
- **gnss-engine ne fixe jamais les ambiguïtés sur ces données réelles.** 235 refus sur 241 époques
  pour « flottant incohérent avec l'entier le plus proche », avec un χ² qui croît régulièrement
  (159 à 15 min, 3 202 à 2 h, pour 19 à 27 ambiguïtés). Les flottants convergent donc vers des valeurs
  non entières : un biais de phase, une convention de signal ou un terme du modèle diffère de ce
  qu'attendent les produits CODE. MRTKLIB, avec les mêmes fichiers, fixe à partir de la première heure.
  - Même résultat en GPS seul, Galileo seul (2 fixations) et avec un masque de 10°.
  - Les décalages de phase RINEX (`SYS / PHASE SHIFT`) sont tous nuls : ce n'est pas la cause.
  - Inverser le signe des OSB de phase ne change rien (1 fixation) : ce n'est pas un signe global.
  - Les OSB de CODE couvrent GPS L1C/L1W/L2W/L2X (pas L5) et Galileo L1X/L5X (pas L7) ; les bandes
    sans biais sont marquées non éligibles (`phase_bias_ok`, à confirmer dans `ar.rs`). Reste à examiner, bande par bande,
    les signaux retenus par `select_bands` et les biais effectivement appliqués.
- **Défaut annexe** : `gnss-ppp` rejette le fichier OSB officiel de CODE (« stream did not contain valid
  UTF-8 », `crates/hub/src/bin/gnss_ppp.rs`, lecture par `read_to_string`). Le levé de 24 h du hub
  (`survey.rs`) télécharge ces mêmes fichiers CODE : il est probablement touché aussi.

### Jeu 1 après correction du moteur (8/11/2026, nuit)

Trois défauts de `gnss-engine` trouvés grâce à ce jeu et corrigés sur `travail/banc-mrtklib` (outil de
diagnostic : `cargo run --release -p gnss-engine --example diag_ar`) :

1. **PCO satellite d'une seule fréquence.** `PreciseProvider::sat_state` appliquait le PCO de la
   bande 1 à toutes les bandes ; le commentaire annonçait des écarts « de l'ordre du cm ». En Galileo,
   E1 et E5a diffèrent de 8 à 15 cm selon le satellite (ANTEX igs20), soit une erreur de 0,2 à
   0,6 cycle sur la large voie, propre à chaque satellite et presque constante : exactement les
   fractions observées (E23 +0,33, E05 −0,24). Correction : nouvelle méthode
   `SatProvider::sat_pco_delta` (écart de centre de phase de la bande, projeté sur la ligne de visée
   dans `ppp.rs`) ; fournisseurs sans SP3 inchangés.
2. **Code d'une bande sans biais satellite.** Les produits CODE n'ont pas de biais pour GPS C5 ni
   Galileo C7. Le code de ces bandes, avec son biais propre au satellite, passait dans l'ionosphère
   estimée et décalait toutes les ambiguïtés du satellite. Correction : quand la bande de référence
   a un biais de code, le code d'une autre bande sans biais est écarté.
3. **Bande sans biais de phase.** Gardée (GPS L5), elle donnait de fausses fixations et 3 cm de
   hauteur en trop : les horloges CODE se rapportent à L1/L2, et les GPS IIF ont un biais d'horloge
   inter-fréquences variable sur L5. Correction : quand la bande de référence a un biais de phase,
   une bande qui n'en a pas est écartée tout entière.

| gnss-engine, `gnss-ppp post` | Avant | Après | MRTKLIB (G+E) |
| --- | --- | --- | --- |
| GPS seul, fixation | 0 % | 79 % | — |
| Galileo seul, fixation | 0 % (2 époques) | 82 % | — |
| GPS + Galileo, fixation | 0 % | 14 % | 32 % |
| Galileo seul, écart 3D à MRTKLIB | — | 16 mm | |
| GPS seul, écart E / N / U à MRTKLIB | — | 0 / −3 / +30 mm | |

Restent :

- **GPS + Galileo ensemble** fixe encore mal (14 %) : les ambiguïtés Galileo sont jugées
  incohérentes. Les positions GPS seul et Galileo seul diffèrent de 25 mm en hauteur, ce que
  l'absence de calibration de l'antenne récepteur dans ce jeu (« TRM159900.00 GSI6 ») explique
  vraisemblablement : ses PCO diffèrent entre L1/L2 et E1/E5a. Le test de cohérence de gnss-engine,
  plus strict que celui de MRTKLIB, refuse alors. **À vérifier sur le jeu 2** (stations IGS, antennes
  calibrées) avant de toucher au test.
- **Convergence plus lente** que MRTKLIB (29 min en Galileo, plus d'une heure en GPS, contre 6 min).

Tests : `cargo test -p gnss-engine -p rtkc-hub -p station-core` passe (144, 132 et 309 tests),
dont un test du PCO par bande (`products.rs`, `bia_et_antex`). Ces corrections touchent le service
temps réel `gnss-ppp live` et le levé du hub ; elles sont à valider sur le serveur d'essai avant fusion.

### Jeu 1 : fausses fixations et combinaison GPS + Galileo (9/11/2026, nuit)

**Fausses fixations.** Les séries de positions montraient des fixations fausses pendant la
convergence : à 7,5 min, GPS seul « fixé » à +120 mm E et −159 mm U, Galileo seul à **−485 mm E**.
Après 30 min, les fixations sont justes et stables au centimètre. Cause : une ambiguïté devenait
candidate dès que sa variance flottante passait sous **25 cycles²** (écart-type de 5 cycles) ; le
taux de réussite, calculé sur une covariance encore optimiste, ne les arrêtait pas. Balayage du seuil
(antenne approchée « TRM159900.00 NONE », fausse fixation = plus de 5 cm en plan ou 10 cm en hauteur
de la solution finale) :

| `max_var_cycles2` | GPS : fixées / fausses | Galileo : fixées / fausses | Première fixation juste |
| --- | --- | --- | --- |
| 25 (ancien) | 198 / 27 | 159 / 21 | 14-20 min |
| 1 | 180 / 7 | 156 / 6 | 14-20 min |
| **0,25 (nouveau)** | **171 / 0** | **125 / 0** | 31-35 min |
| 0,1 | 76 / 0 | 44 / 0 | 58-82 min |

Nouveau défaut `ArConfig::max_var_cycles2 = 0,25`. Il vaut aussi pour les lignes de base RTK
(contrôle du pilier, surveillance du hub), où les ambiguïtés convergent bien plus vite. Essais du
simulateur : les quatre essais d'`ar.rs` qui portent sur autre chose (maintien, recherche tronquée,
biais faux) gardent explicitement l'ancien seuil (`sim_ar()`) ; les deux essais de vitesse de
convergence (`ppp_ar_fixe`, `ppp_ar_trois_frequences`) acceptent désormais une première fixation
jusqu'à 35 min (le simulateur fixe à 27-29 min, contre moins de 20 et 6 min avant).

Le banc compte désormais les fausses fixations (`gnss_engine_no_false_fix`, bloquant) :

| `gnss-ppp post` (sans antenne récepteur) | GPS | Galileo | G + E | MRTKLIB (G+E) |
| --- | --- | --- | --- | --- |
| Fixation | 69 % | 73 % | 18 % | 32 % |
| Première fixation | 34 min | 32 min | 23 min | 6 min |
| Fausses fixations | 0 | 0 | 0 | **5** |

**Antenne récepteur.** En imposant l'antenne la plus proche de l'ANTEX (même modèle, sans le
radôme GSI6), GPS seul et Galileo seul tombent à 12 mm de F5 en hauteur au lieu de 70-80 mm, et
concordent à 4 mm : le décalage commun venait bien de l'antenne absente.

**GPS + Galileo ensemble** : la cause n'est **pas** l'antenne (même échec avec l'antenne approchée)
ni un écart de position entre systèmes (4 mm). Les fractions des ambiguïtés Galileo sont les mêmes
seules ou combinées ; c'est la covariance plus serrée de la combinaison qui fait échouer le test de
cohérence (χ² environ deux fois le seuil). Pistes écartées : PCV des satellites (essayées, aucun
gain, hauteur GPS dégradée : retirées), pondération entre systèmes (résidus de phase ~1 mm dans les
deux). Pistes restantes : erreurs corrélées dans le temps non modélisées (covariance des ambiguïtés
trop optimiste sur 2 h), modèle d'attitude Galileo. **À reprendre sur le jeu 2** (antennes
calibrées, 24 h), avant de toucher au test de cohérence.

### Jeu 4 : lignes de base réelles (10/11/2026, écrit, pas encore lancé sur données réelles)

Étape 1 du chantier C-4 ([`docs/rtk-reseau.md`](../rtk-reseau.md), § 7) : avant tout RTK réseau,
mesurer le calcul RTK du moteur sur de vraies lignes de base, face à MRTKLIB et aux
coordonnées publiées, en GPS, Galileo, puis les deux, par distance. Protocole, paires, points à
vérifier et marche à suivre : [`bench/mrtklib/README.md`](../../bench/mrtklib/README.md), « Jeu 4 ».

Essai hors ligne (`jeux/lignes-de-base-simule.sh`, paire simulée à 8,7 km, deux sessions d'une
heure à 30 s, MRTKLIB v0.7.17), puis les trois jeux de constellations sur les mêmes fichiers
(`jeux/lignes-de-base.sh calculer --work … --catalogue …/source/catalogue.json --session-h 1`). Il
prouve la chaîne, pas la performance : le simulateur partage les conventions du moteur, et sa
constellation est maigre (4 à 6 satellites par système au-dessus de 15°). Deux états du moteur, sur
les mêmes fichiers : avant #86 (`main` à `c7efe91`) et après (#86 fusionnée à la main, `5df5d08`,
puis revérifié sur `main` à `50acd55`, qui la contient : mêmes chiffres à une ou deux unités près).

Taux de fixation / fausses fixations / pire écart d'une époque fixée en plan, en hauteur (mm) :

| | gnss-engine avant #86 | gnss-engine après #86 | MRTKLIB |
| --- | --- | --- | --- |
| Statique, GPS seul | 92 % / **7** / 170, 210 | 87 % / 0 / 5, 19 | 95 % / 0 / 16, 18 |
| Statique, Galileo seul | 92 % / **7** / 121, 267 | 78 % / 0 / 3, 29 | 47 % / 0 / 14, 32 |
| Statique, GPS + Galileo | 92 % / 0 / 3, 29 | 92 % / 0 / 4, 16 | 68 % / 0 / 16, 19 |
| Cinématique, GPS seul | 92 % / **18** / 370, 520 | 68 % / **7** / 180, 274 | 94 % / 2 / 49, 123 |
| Cinématique, Galileo seul | 91 % / **22** / 123, 588 | 66 % / **14** / 82, 575 | 36 % / 0 / 21, 89 |
| Cinématique, GPS + Galileo | 92 % / 0 / 14, 56 | 92 % / 0 / 14, 39 | 66 % / 2 / 49, 123 |

(Le simulateur ne redonnait pas les mêmes mesures d'un lancement à l'autre : ces chiffres bougeaient
d'une ou deux unités. Corrigé depuis : voir « Défauts du moteur corrigés », A.)

- **La chaîne du banc est juste** : les deux moteurs retrouvent le repère du rover à travers les
  hauteurs d'antenne (1,5 m et 0,8 m) ; en statique, biais médian de 0 à 12 mm en plan et de
  moins de 10 mm en hauteur.
- **Avant #86 : fausses fixations en une seule constellation.** Pendant les une à trois minutes qui
  suivent sa première fixation, la position est annoncée « fixée » alors qu'elle n'est pas encore
  déterminée (écart-type annoncé de 11 à 22 cm en hauteur). Les deux sessions commencent par une
  fixation fausse.
- **#86 les supprime en statique**, au prix d'une première fixation plus tardive (4,5 min → 8 à
  9 min de médiane) et d'un taux plus bas. En GPS + Galileo rien ne change.
- **Il en reste en cinématique, en une seule constellation, même après #86** : 7 et 14 époques
  « fixées » hors seuil, **toutes avec 4 satellites** et un écart-type annoncé de 14 à 44 cm en
  hauteur. Les entiers sont peut-être justes ; c'est la position qui n'est pas déterminée au
  centimètre (quatre satellites, aucune redondance) et qui porte quand même l'étiquette « fixée ».
  À confirmer sur données réelles, où les satellites sont plus nombreux ; côté moteur, la règle
  « fixé = position déterminée » serait à étendre au mode cinématique. Non corrigé ici (corrigé
  depuis : « Défauts du moteur corrigés », D).
- MRTKLIB perd un tiers des époques simulées (dilution de précision de la constellation simulée
  trop forte pour son contrôle) : sans portée pour les données réelles.

### Jeu 4, paire simulée : défauts du moteur corrigés (10/11/2026)

Décision du propriétaire : corriger les défauts du cœur GNSS trouvés par le banc avant d'aller plus
loin dans le C-4. Chaque correction est mesurée sur la paire simulée, **mêmes fichiers avant et
après** (MRTKLIB v0.7.17, `f4d5a02`). Trois jeux de fichiers, tous de la même paire (8,7 km, mêmes
graines) :

| Jeu | Durée, cadence | Sessions | Sert à |
| --- | --- | --- | --- |
| « court » | 2 h à 30 s | 2 × 1 h | celui de `jeux/lignes-de-base-simule.sh` et du tableau ci-dessus |
| « long » | 14 h à 30 s | 14 × 1 h | plus de démarrages à froid et de géométries : ce que le court ne montre pas |
| « 1 Hz » | 2 h à 1 s | 8 × 15 min | la cadence d'un rover |

#### A. Simulateur reproductible

`gnss-sim files` ne redonnait pas les mêmes fichiers pour les mêmes graines. Trois causes :

1. Avec `rcv_seed=` (un récepteur à sa propre graine, le cas des deux stations du banc), les biais
   de code et de phase du récepteur étaient retirés en parcourant une table de hachage, dont l'ordre
   change à chaque lancement : les mêmes six tirages allaient à d'autres bandes, et **toutes** les
   mesures changeaient (3 766 lignes sur 4 023 de `sim.obs` entre deux lancements).
2. Les biais de phase d'un satellite étaient rangés dans les messages SSR dans l'ordre d'une autre
   table de hachage (`combine_biases`, qui sert aussi au flux combiné de `gnss-ssr` : même contenu,
   ordre variable) : `sim.rtcm` différait (242 trames sur 1 016), même sans `rcv_seed=`.
3. Les deux RINEX portaient l'heure du système.

Corrections : tables triées pour les biais du récepteur, biais de phase rangés par signal, RINEX du
simulateur datés du début de la simulation. Essais : `memes_graines_memes_mesures` (moteur, huit
mondes de mêmes graines) et `files_memes_graines_memes_octets` (`gnss-sim files` lancé cinq fois :
les sept fichiers identiques octet pour octet).

Effet sur le banc, jeu court, trois lancements complets (simulation puis calcul) :

| gnss-engine, cinématique | Avant (trois lancements) | Après (trois lancements) |
| --- | --- | --- |
| GPS seul : fausses fixations ; pire écart plan, hauteur (mm) | 7, 8, 7 ; 172 à 180, 268 à 277 | 8, 8, 8 ; 178, 272 |
| Galileo seul : idem | 13, 13, 14 ; 81 à 83, 569 à 575 | 15, 15, 15 ; 81, 567 |
| Positions de gnss-engine (`gnss.csv`, 12 cas) | différentes | identiques octet pour octet |

Le tableau de référence pour les corrections suivantes (moteur inchangé, fichiers désormais fixes ;
taux de fixation / fausses fixations / pire écart d'une époque fixée en plan, en hauteur, en mm) :

| Jeu court | gnss-engine | MRTKLIB |
| --- | --- | --- |
| Statique, GPS seul | 87 % / 0 / 5, 19 | 95 % / 0 / 16, 18 |
| Statique, Galileo seul | 78 % / 0 / 3, 29 | 47 % / 0 / 14, 31 |
| Statique, GPS + Galileo | 92 % / 0 / 4, 16 | 68 % / 0 / 16, 20 |
| Cinématique, GPS seul | 68 % / **8** / 178, 272 | 94 % / 2 / 49, 125 |
| Cinématique, Galileo seul | 66 % / **15** / 81, 567 | 36 % / 0 / 21, 89 |
| Cinématique, GPS + Galileo | 92 % / 0 / 14, 39 | 66 % / 2 / 49, 125 |

#### B. Calibration d'antenne : repli sur le même type sans radôme

Quand l'ANTEX ne connaît pas une antenne avec son radôme, gnss-engine n'appliquait **aucune**
calibration (et, en ligne de base, aucune non plus à l'autre station), alors que MRTKLIB prend
celle du même type sans radôme (`searchpcv`), comme les centres d'analyse de l'IGS. L'erreur
laissée était le décalage entier du centre de phase (5 à 15 cm en hauteur pour une antenne
géodésique ; en ligne de base, la différence des deux antennes) au lieu de l'effet du seul radôme
(quelques millimètres).

Correction : `Antex::receiver_or_no_radome` (calibration exacte, sinon la calibration **générique**
du même type sans radôme ; jamais celle, individuelle, d'un autre exemplaire), employée par
`gnss-ppp post`, `gnss-ppp ppk`, le PPP et le RTK temps réel du hub. Le repli est toujours dit :
message sur la sortie d'erreur, `setup.base|rover.antenna_calibration` = `no_radome` et
`antenna_model` dans le bilan de `ppk`, `antenna.calibration` dans celui de `post`, `feed.point`
(PPP) et note de la liaison (RTK) dans le hub.

Mesure (essai `ppk::tests::calibration_sans_radome_en_repli`, paire simulée à 12 km, centres de
phase à 6 cm et 15 cm au-dessus de l'ARP, radôme du rover inconnu de l'ANTEX) :

| Écart en hauteur au repère du rover, dernière époque fixée | Avant (aucune calibration) | Après (repli) |
| --- | --- | --- |
| | **+91,0 mm** | +1,0 mm |

**Sur données réelles : jeu 1** (GEONET 3034, antenne « TRM159900.00 GSI6 » ; l'ANTEX fourni
contient « TRM159900.00 NONE », pas le radôme GSI6). `gnss-ppp post` prend maintenant seul la
calibration sans radôme, ce que l'essai du 9/11 faisait à la main (« antenne approchée »). Le banc
ne donnait pas à MRTKLIB le type de l'antenne (sa configuration PPP ne le lit dans l'en-tête RINEX
que si on le demande, `type = "*"`) : `ppp.sh` le fait désormais, pour que les deux moteurs
appliquent la même calibration.

Hauteur par rapport à F5 sur les 30 min finales, et taux de fixation :

| 2 h, PPP-AR statique | gnss-engine avant | gnss-engine après | MRTKLIB sans type d'antenne | MRTKLIB avec |
| --- | --- | --- | --- | --- |
| GPS seul | +74,1 mm ; 68 % | **+4,9 mm** ; 70 % | +82,7 mm ; 3 % | −7,4 mm ; 9 % |
| Galileo seul | +61,0 mm ; 73 % | **+6,8 mm** ; 52 % | (aucune solution juste) | (idem) |
| GPS + Galileo | +77,0 mm ; 17 % | **+9,7 mm** ; 9 % | +70,0 mm ; 32 % | +10,0 mm ; 38 % |
| Fausses fixations (G, E, G + E) | 0, 0, 0 | 0, 0, 0 | 0, 0, 5 | 0, 0, 5 |

- Le décalage de 6 à 8 cm au-dessus de F5 disparaît (5 à 10 mm), et GPS seul et Galileo seul
  s'accordent à 2 mm en hauteur (13 mm avant).
- **Les deux moteurs, chacun avec son repli, tombent à 0,3 mm l'un de l'autre en hauteur** en
  GPS + Galileo (8,6 mm en 3D, contre 13,3 mm sans calibration) : le repli de gnss-engine fait bien
  ce que fait celui de MRTKLIB.
- **Galileo fixe moins** (73 % → 52 %, et 17 % → 9 % avec GPS) : la calibration sans radôme de
  cette antenne ne contient que GPS et GLONASS L1 / L2 (calibration au robot de 2017, dans
  l'`igs20.atx` lui-même). Galileo E1 et E5a prennent donc les valeurs GPS L1 et L2 (repli de
  fréquence, déjà signalé par `antenna_fallbacks`), et le test de cohérence refuse 52 époques
  (aucune avant) : des ambiguïtés E5a corrigées avec une variation de phase qui n'est pas la leur.
  La position, elle, est juste. Ce n'est pas le repli sur le radôme qui est en cause mais celui
  sur la fréquence : à reprendre avec une antenne calibrée sur Galileo (jeu 2, jeu 4).

La paire simulée du banc n'a pas d'antenne : ses tableaux ne changent pas. Le jeu 4 réel dira ce
qu'il en est des stations RGP / EPN (colonne « Calibration » de `preparation.md`). **À vérifier
sur le serveur d'essai avant fusion** : la hauteur PPP d'une base du hub dont le radôme n'est pas calibré change
du décalage de son centre de phase.

#### C. Délai de première fixation en PPK

Constat de départ : `gnss-ppp ppk` n'essayait de fixer une ambiguïté qu'à sa dixième époque
(`min_arc_epochs` = 10 quelle que soit la cadence) : jamais avant 4,5 min à 30 s, quand MRTKLIB
fixe dès la première époque.

**Ce n'était que la moitié de la cause.** Avec l'arc minimal ramené à 2 époques, et même à 1, la
première fixation ne bouge pas (jeu long : 5,0 min en GPS + Galileo, 9 à 10 min en une
constellation, à tous les réglages de 10 à 1 époque). Époque par époque (jeu court, statique) :

| Époque (30 s) | GPS + Galileo, 12 satellites | GPS seul, 6 satellites |
| --- | --- | --- |
| 1 à 3 (1 à 7) | « trop peu d'ambiguïtés éligibles (0 < 4) » | idem jusqu'à la 7e |
| 4 à 9 (8 à 13) | fixation partielle, « position pas encore fixée » | idem |
| 10 (14) | fixée, 27 ambiguïtés sur 27 | fixée, 15 sur 15 |

Le frein est le **seuil de variance des ambiguïtés candidates** (`max_var_cycles2` = 0,25 cycle²),
posé le 9/11 pour le PPP (jeu 1), où une fixation prématurée était fausse, et appliqué aussi aux
lignes de base (suite n° 6 ci-dessous : « vérifier qu'il ne retarde pas trop »). Il retardait :
une ambiguïté n'entrait dans la recherche qu'une fois son flottant connu à un demi-cycle près, ce
que le code seul donne en plusieurs minutes à 30 s ; la position, elle, n'est déclarée fixée que
lorsque les ambiguïtés qui la portent sont toutes là (contrôle de #86).

Correction, dans `ppk.rs` seulement (le PPP et le RTK temps réel du hub gardent leurs réglages) :

1. arc minimal **compté en temps** : 10 s d'arc et au moins deux époques, d'après la cadence
   mesurée du rover (10 époques à 1 Hz comme avant, 2 à 30 s, 100 à 10 Hz) ;
2. seuil de variance des candidates à **1 cycle²** en PPK.

Balayage du seuil, arc minimal en temps ; première fixation médiane en minutes, GPS + Galileo
(statique / cinématique), et fausses fixations de ces deux cas :

| Seuil (cycles²) | Simulé 8,7 km, 30 s, 14 démarrages | Réel base nulle de la station d'essai, 30 s, 18 démarrages | Réel base nulle, 1 Hz, 123 démarrages |
| --- | --- | --- | --- |
| 0,25 (avant) | 5,0 / 4,5 ; 0 | 5,0 à 5,5 / 4,0 à 4,2 ; 0 | 0,9 à 1,0 / 0,6 à 0,7 ; 0 |
| **1 (retenu)** | 1,0 / 1,0 ; 0 | 1,0 à 1,5 / 1,0 à 1,2 ; 0 | 0,2 / 0,1 à 0,2 ; 0 |
| 4 | 0,5 / 0,5 ; 0 | 0,5 / 0,5 ; 0 | 0,1 à 0,2 / 0,1 à 0,2 ; 0 |
| 25 (pas de seuil) | 0,5 / 0,5 ; 0 | 0,5 / 0,5 ; 0 | comme 4 |

La **base nulle réelle** est l'enregistrement du jeu 3 (10/11/2026, 2 h à 1 Hz, mosaic-X5, UM980
et X20P sur la même antenne, trois paires), converti en RINEX et rejoué par le banc en démarrages
à froid de 20 min (30 s) et de 3 min (1 Hz) : de vrais récepteurs et leurs erreurs de code
corrélées, mais ni multitrajet différentiel ni atmosphère. Aucune fausse fixation à aucun seuil,
en une ou deux constellations, statique ou cinématique (846 calculs par seuil : 108 à 30 s, 738 à
1 Hz). La valeur 1 prend l'essentiel du gain ;
aller à 4 ou supprimer le seuil gagne encore une époque, à décider sur des lignes réelles non
nulles (jeu 4).

Avant / après la correction, mêmes fichiers (taux de fixation ; première fixation médiane, la plus
tardive, en minutes ; fausses fixations) :

| | Avant | Après |
| --- | --- | --- |
| **Jeu court** (2 × 1 h, 30 s) : statique G / E / G + E | 87 %, 7,8 ; 78 %, 9,0 ; 92 %, 4,5 ; fausses 0 / 0 / 0 | 90 %, 6,0 ; 82 %, 8,0 ; **96 %, 1,5** ; fausses 0 / 0 / 0 |
| cinématique G / E / G + E | 68 %, 11,0 ; 66 %, 20,2 ; 92 %, 4,5 ; fausses 8 / 15 / 0 | 72 %, 8,5 ; 71 %, 17,2 ; **98 %, 1,0** ; fausses 8 / 15 / 0 |
| **Jeu long** (14 × 1 h, 30 s) : statique G / E / G + E | 83 %, 9,0 (16) ; 79 %, 10,2 (23) ; 92 %, 5,0 (6) ; fausses 0 / 1 / 0 | 87 %, 6,0 (16) ; 84 %, 5,0 (23) ; **98 %, 1,0 (2)** ; fausses 0 / **8** / 0 |
| cinématique G / E / G + E | 76 %, 11,0 ; 71 %, 10,5 ; 92 %, 4,5 (5) ; fausses 24 / 80 / 0 | 82 %, 7,5 ; 79 %, 5,8 ; **98 %, 1,0 (1)** ; fausses 24 / 80 / 0 |
| **Jeu 1 Hz** (8 × 15 min) : statique G / E / G + E | 77 %, 2,0 ; 64 %, 3,5 ; 92 %, 1,1 ; fausses 0 / 0 / 0 | 81 %, 1,4 ; 65 %, 3,5 ; **98 %, 0,2** ; fausses 0 / 0 / 0 |
| cinématique G / E / G + E | 80 %, 2,1 ; 51 %, 2,5 ; 95 %, 0,7 ; fausses 108 / 13 / 0 | 89 %, 1,0 ; 55 %, 1,2 ; **99 %, 0,1** ; fausses 108 / 13 / 0 |
| **Réel, base nulle, 30 s** (18 démarrages de 20 min) : statique G / E / G + E | 65 %, 6,2 ; 52 %, 7,5 à 9 ; 73 %, 5 à 5,5 ; fausses 0 | 90 %, 2,0 ; 79 %, 3 à 3,5 ; **93 %, 1 à 1,5** ; fausses 0 |
| cinématique G / E / G + E | 71 %, 5,2 à 5,5 ; 47 %, 8 à 10 ; 76 %, 4,5 ; fausses 0 | 91 %, 1,5 ; 78 %, 3 à 3,5 ; **94 %, 1 à 1,2** ; fausses 0 |
| **Réel, base nulle, 1 Hz** (123 démarrages de 3 min) : statique G / E / G + E | 43 %, 1,6 ; 28 %, 1,6 à 2,1 ; 66 %, 0,9 à 1,0 ; fausses 0 | 86 %, 0,3 ; 65 %, 0,5 à 0,7 ; **94 %, 0,2** ; fausses 0 |
| cinématique G / E / G + E | 63 %, 1,0 ; 31 %, 1,6 à 2,0 ; 76 %, 0,6 à 0,7 ; fausses 0 | 88 %, 0,2 ; 64 %, 0,5 à 0,7 ; **94 %, 0,1 à 0,2** ; fausses 0 |

- En GPS + Galileo la première fixation passe de 4,5 à 5 min à **1 à 1,5 min** à 30 s (2e ou
  3e époque ; MRTKLIB : 1re), et d'une minute à **12 s** à 1 Hz sur les vrais récepteurs (de 40 s
  à 10 s en cinématique) ; le taux de fixation gagne 4 à 28 points ; aucune fausse fixation.
- En une seule constellation le gain est plus faible sur la paire simulée (4 à 6 satellites : le
  flottant reste long à converger), net sur les vrais récepteurs (7 à 10 satellites).
- **Une régression assumée, levée par D** : en Galileo seul statique, jeu long, 8 fausses
  fixations au lieu de 1. C'est la même session, à 4 satellites, écart-type annoncé de 29 à 69 cm
  en hauteur : le défaut D (position étiquetée « fixée » sans être déterminée), que la fixation
  plus précoce montre sept époques plus tôt. Les fausses fixations du cinématique en une
  constellation (défaut D aussi) ne changent pas en nombre.

#### D. « Fixée » veut dire position précise, en cinématique aussi

Ce qui restait après #86 : des époques étiquetées « fixées » avec quatre satellites d'une seule
constellation, un écart-type annoncé de 14 à 44 cm en hauteur, et des erreurs de plusieurs
décimètres. Le jeu long en montre davantage que le court, jusqu'à 6,7 m en plan et 9,5 m en
hauteur, et une session en statique. Les entiers sont justes (toutes les ambiguïtés sont fixées,
rapport de variance de #86 égal à 1) ; c'est la position qui n'est pas déterminée : quatre
satellites et une position libre à chaque époque ne laissent aucune redondance, et la position
vaut l'ionosphère différentielle multipliée par la dilution de précision. Le contrôle de #86
compare à une fixation complète : il ne voit rien quand la fixation complète elle-même est faible.

**Choix, d'après les mesures.** Sur les jeux long et 1 Hz (22 sessions), en une seule
constellation, 26 457 époques fixées dont 233 fausses (225 en cinématique, 8 en statique) :

| Règle essayée | Fausses restantes | Époques justes retirées, cinématique | Époques justes retirées, statique |
| --- | --- | --- | --- |
| aucune | 233 | — | — |
| au moins 5 satellites | 0 | 405 | **2 083** (16 % des époques fixées) |
| **écart-type annoncé ≤ 5 cm en plan et 10 cm en hauteur (retenue)** | 0 | 421, dont 170 seulement étaient au centimètre | **2** |
| écart-type annoncé ≤ 2,5 cm et 5 cm | 0 | 1 633 de plus (un quart des époques fixées en Galileo seul) | 202 de plus |

- Toutes les fausses fixations ont quatre satellites **et** un écart-type annoncé d'au moins
  13,9 cm en hauteur ; aucune époque annoncée sous 10 cm n'est fausse. Le moteur le savait : sa
  covariance est honnête (écart médian de 0,4 écart-type, 2 au plus), seule l'étiquette mentait.
- « Au moins cinq satellites » retire les mêmes époques en cinématique, mais aussi, en statique,
  celles où la position accumulée depuis des minutes reste déterminée avec quatre satellites. Le
  contrôle porte donc sur l'écart-type annoncé.
- Seuils : 5 cm en plan (√(σ_est² + σ_nord²)) et 10 cm en hauteur, la tolérance au-delà de
  laquelle le banc compte une époque fixée comme fausse. Le moteur ne déclare plus fixée une
  position qu'il annonce lui-même hors tolérance. Des seuils plus bas ne retirent aucune fausse
  fixation de plus.

Dans le moteur : `ArConfig::max_pos_sigma_h_m` et `max_pos_sigma_u_m` (0 par défaut, PPP inchangé ;
5 cm et 10 cm pour les lignes de base, `BaselineConfig`), refus `PositionImprecise` (« ambiguïtés
fixées (9 combinaisons entières sur 9), mais géométrie trop faible : position connue à 0,04 m en
plan et 0,29 m en hauteur seulement »). Comme pour #86, seul le statut change : la position
contrainte par les entiers reste publiée avec sa covariance. Il vaut aussi pour le RTK temps réel
du hub (même `BaselineConfig`). Essais : `baseline::tests::fixee_veut_dire_position_precise`
(la paire du banc, GPS seul cinématique : 7 fausses fixations sur 181 époques fixées sans le
contrôle, 0 sur 162 avec, les 19 époques retirées étant toutes celles à quatre satellites),
`quatre_satellites_en_statique_restent_fixes`, `ar::tests::refus_position_imprecise`.

Ce contrôle **ne remplace pas** celui de #86. Il arrête aussi la plupart des fixations partielles
qui ne déterminent pas la position, mais pas celles d'un flottant trop sûr de lui : avec des
erreurs de code corrélées comme sur les vrais récepteurs (essai
`code_correle_sans_fausse_fixation`), 35 époques fausses sans aucun contrôle, 6 avec celui-ci
seul, 0 avec les deux.

Avant / après ce contrôle, mêmes fichiers, moteur après A, B et C (taux de fixation / fausses
fixations / pire écart d'une époque fixée en plan, en hauteur, en mm) :

| | Jeu court avant | après | Jeu long avant | après | Jeu 1 Hz avant | après |
| --- | --- | --- | --- | --- | --- | --- |
| Statique, GPS seul | 90 % / 0 / 4, 19 | 90 % / 0 / 4, 19 | 87 % / 0 / 24, 22 | 87 % / 0 / 24, 22 | 81 % / 0 / 5, 11 | 81 % / 0 / 5, 11 |
| Statique, Galileo seul | 82 % / 0 / 3, 29 | 82 % / 0 / 3, 29 | 84 % / **8** / 94, 916 | 84 % / **0** / 13, 90 | 65 % / 0 / 4, 26 | 65 % / 0 / 4, 26 |
| Statique, GPS + Galileo | 96 % / 0 / 12, 17 | 96 % / 0 / 12, 17 | 98 % / 0 / 12, 17 | 98 % / 0 / 12, 17 | 98 % / 0 / 5, 13 | 98 % / 0 / 5, 13 |
| Cinématique, GPS seul | 72 % / **8** / 178, 272 | 64 % / **0** / 29, 53 | 82 % / **24** / 6 716, 9 489 | 79 % / **0** / 29, 71 | 89 % / **108** / 278, 430 | 83 % / **0** / 17, 41 |
| Cinématique, Galileo seul | 71 % / **15** / 81, 567 | 58 % / **0** / 18, 48 | 79 % / **80** / 81, 950 | 70 % / **0** / 40, 100 | 55 % / **13** / 35, 237 | 55 % / **0** / 13, 38 |
| Cinématique, GPS + Galileo | 98 % / 0 / 16, 39 | 98 % / 0 / 16, 39 | 98 % / 0 / 18, 51 | 98 % / 0 / 18, 51 | 99 % / 0 / 11, 36 | 99 % / 0 / 11, 36 |

- **Fausses fixations : 233 → 0** sur les jeux long et 1 Hz (23 → 0 sur le jeu court, qui est le
  début du long), statique et cinématique, G, E et G + E.
- **GPS + Galileo ne change pas** d'une époque (17 437 époques fixées sur les jeux long et 1 Hz),
  ni le statique GPS seul.
- **Données réelles** (base nulle de la station d'essai, 846 démarrages à froid, voir C) : aucune époque
  retirée, aucune fausse fixation avant comme après (7 à 10 satellites par constellation).
- En une seule constellation cinématique, le taux de fixation baisse de 0 à 13 points : ce sont
  les époques à quatre satellites, publiées désormais comme flottantes avec leur vraie précision.
- **Limite** : il reste, en une constellation cinématique, des époques fixées annoncées entre 5
  et 10 cm en hauteur et justes à 10 cm près seulement (pire écart : 99,7 mm pour 81 mm
  annoncés, Galileo seul, 6 satellites). La tolérance est tenue, de peu : sur la constellation
  maigre du simulateur, le cinématique en une constellation est au décimètre en hauteur, pas au
  centimètre.

**Bilan des quatre corrections sur le jeu court** (celui du premier tableau du jeu 4 ; taux de
fixation / fausses fixations / pire écart plan, hauteur en mm / première fixation médiane en min) :

| | gnss-engine avant (après A) | gnss-engine après (A à D) | MRTKLIB |
| --- | --- | --- | --- |
| Statique, GPS seul | 87 % / 0 / 5, 19 / 7,8 | 90 % / 0 / 4, 19 / 6,0 | 95 % / 0 / 16, 18 / 0,5 |
| Statique, Galileo seul | 78 % / 0 / 3, 29 / 9,0 | 82 % / 0 / 3, 29 / 8,0 | 47 % / 0 / 14, 31 / 2,0 |
| Statique, GPS + Galileo | 92 % / 0 / 4, 16 / 4,5 | 96 % / 0 / 12, 17 / 1,5 | 68 % / 0 / 16, 20 / 0,0 |
| Cinématique, GPS seul | 68 % / **8** / 178, 272 / 11,0 | 64 % / **0** / 29, 53 / 8,5 | 94 % / 2 / 49, 125 / 0,2 |
| Cinématique, Galileo seul | 66 % / **15** / 81, 567 / 20,2 | 58 % / **0** / 18, 48 / 17,2 | 36 % / 0 / 21, 89 / 14,5 |
| Cinématique, GPS + Galileo | 92 % / 0 / 14, 39 / 4,5 | 98 % / 0 / 16, 39 / 1,0 | 66 % / 2 / 49, 125 / 0,0 |

En statique GPS + Galileo, le pire écart en plan d'une époque fixée passe de 4 à 12 mm : ce sont
les époques fixées plus tôt (C), loin de la tolérance de 5 cm.

`jeux/lignes-de-base-simule.sh` calcule désormais ce tableau entier (les trois jeux de
constellations) et en fait un essai : il échoue si gnss-engine publie une seule fausse fixation,
fixe moins de la moitié des époques d'un cas, ou fixe pour la première fois après 2,5 min en
GPS + Galileo. Avec le moteur d'avant, il échoue sur les quatre défauts attendus (8 et 15 fausses
fixations en cinématique, première fixation à 270 s en statique et en cinématique) ; le simulateur
étant reproductible, son verdict ne varie plus d'un lancement à l'autre.

#### E. Longues distances : rien de changé, ce qu'il faudrait

Trois réglages de la ligne de base (`baseline.rs`) sont pensés pour quelques dizaines de
kilomètres. Décision du propriétaire : **ne pas y toucher avant de les avoir mesurés sur données
réelles** (jeu 4). Ce qu'il faudrait, et ce que le jeu 4 doit montrer d'abord :

| Réglage actuel | Ce qui manque au-delà de ≈ 30 à 60 km | Ce qu'il faudrait dans le moteur | À mesurer d'abord sur le jeu 4 |
| --- | --- | --- | --- |
| **Marée terrestre** : coupée dans la différence (`tides: false`), supposée identique aux deux bouts | La marée solide n'est pas la même aux deux bouts. Calculée avec le modèle du moteur (`tides::solid_tide`, 14 jours) : ±0,5 mm en hauteur à 8,7 km, ±1,7 mm à 30 km, ±3,5 mm à 60 km, **±8 mm à 137 km** (MARS → GRAS ; ±2 mm en plan), avec une période de 12 h. La surcharge océanique s'y ajoute entre une station de côte et une station de l'intérieur | Appliquer la marée solide aux deux stations : à la position de A dans son modèle (distance géométrique rajoutée à la simple différence) et à B dans le filtre (`tides: true`) ; `tides::solid_tide` existe (IERS 2010). Surcharge océanique : même chemin, avec les coefficients BLQ des deux stations (`--blq`, déjà lu par le PPP) | Sur les paires de 60 km et plus, statique, sessions de 2 h sur 24 h : une erreur de hauteur de période 12 h, en phase avec la marée différentielle calculée (±3,5 mm à 60 km, ±8 mm à 137 km) ; sous 30 km, rien à attendre |
| **Troposphère relative** : un seul retard zénithal relatif, a priori `1 mm + 2 ppm × longueur + 1 cm par 100 m de dénivelé`, **plafonné à 5 cm** (atteint à 25 km ou 490 m), bruit de 10⁻⁹ m²/s (2 mm par heure), pas de pentes ; modèle hydrostatique d'atmosphère standard aux deux bouts, humidité fixe de 70 % | Avec un grand dénivelé (NICA → GRAS, MARS → GRAS : ≈ 1 250 m), l'erreur du modèle sur la différence de retard humide peut dépasser le plafond ; le filtre ne peut alors pas l'absorber : biais en hauteur (deux à trois fois l'erreur zénithale) et ambiguïtés jugées incohérentes. Au-delà de 50 km, les pentes horizontales pèsent quelques millimètres à 15° | (1) Plafond selon la ligne (10 à 15 cm pour 1 000 m de dénivelé) au lieu de 5 cm partout ; (2) bruit de processus croissant avec la longueur (≈ 5 mm/√h au-delà de 30 km) ; (3) deux états de pente (nord, est ; `models::gradient_mapping` existe) au-delà de ≈ 50 km, si on descend le masque sous 15° ; (4) a priori par un modèle saisonnier (GPT) plutôt que l'atmosphère standard | Hauteur par rapport aux coordonnées publiées, par paire, en fonction du dénivelé (NICA → GRAS, 25 km et ≈ 1 250 m, contre MARS → AXPV, 24 km en plaine) ; retard relatif estimé : bute-t-il sur son a priori (résidus de phase qui croissent quand l'élévation baisse) ? ; comparaison au profil « longue » de MRTKLIB, qui estime la troposphère |
| **Ionosphère différentielle** : Gauss–Markov centré sur zéro, écart-type au zénith de **2 ppm × longueur** (au moins 1 cm : 12 cm à 60 km, 27 cm à 137 km), temps de corrélation 600 s | 2 ppm est un ordre de grandeur de jour calme aux latitudes moyennes ; près du maximum solaire (2024-2026), l'après-midi, la différence atteint 5 à 10 ppm. Si la vraie différence vaut plusieurs fois l'écart-type du modèle, les flottants sont biaisés : refus (« incohérent ») au mieux, fausse fixation au pire. Trop lâche, la solution devient sans ionosphère : lente mais sûre | (1) Régler le ppm sur les résidus mesurés (95e centile des états d'ionosphère estimés après fixation, par distance et heure locale), ou le rendre adaptatif (variance suivie sur les innovations) ; (2) au-delà d'un seuil de distance, ne plus contraindre (ionosphère estimée, comme le profil « longue » de MRTKLIB) et fixer par voies larges puis sans ionosphère ; (3) revoir les 600 s | États d'ionosphère estimés (après fixation) rapportés à leur écart-type, par classe de distance et heure locale : doivent rester de l'ordre de 1 ; nombre de refus « incohérent » et de fausses fixations à 30, 60 et 100 km, matin contre après-midi ; délai de première fixation contre MRTKLIB |
| **Orbites radiodiffusées** (pas un réglage, une limite) | 1 m d'erreur d'orbite pèse 0,5 mm à 10 km et 7 mm à 137 km, par satellite | Orbites précises (SP3 rapides, ou SSR déjà combinées par `gnss-ssr`) pour les lignes de plus de ≈ 50 km : `BaselineProvider` devrait accepter un fournisseur précis | Écart à la position publiée à 100 km avec les éphémérides radiodiffusées puis avec un SP3 du jour, sur les mêmes fichiers |

Indication, **simulée seulement** (paire à 136 km et 1 040 m de dénivelé, 14 sessions d'une heure
à 30 s, GPS + Galileo statique, moteur après A à D) : aucune fixation, **aucune fausse fixation**,
pour gnss-engine comme pour MRTKLIB ; le flottant de fin de session est décalé de 1 à 6 cm vers
l'est et de 1 à 7 cm en hauteur pour 1 à 2 cm annoncés. La marée différentielle n'en explique
qu'une petite part (±8 mm en hauteur, ±2 mm en plan) ; le reste vient surtout des orbites
radiodiffusées du simulateur, fausses de 1 à 3 m (7 à 20 mm par satellite à cette distance), et
de son atmosphère, qui n'est pas réaliste si loin. Cela dit seulement qu'à 136 km le moteur
refuse au lieu de fixer faux, et que sa covariance flottante y est optimiste. Les chiffres qui
comptent viendront du jeu 4.

### Suites

1. Corriger la lecture des fichiers de produits (octets puis décodage tolérant).
2. ~~Trouver la cause des refus de fixation~~ : trois causes corrigées (voir ci-dessus) ; reste la
   combinaison GPS + Galileo, à reprendre après le jeu 2.
3. Lancer le jeu 2 sur trois stations IGS (par exemple ZIM2, WTZR, BRUX) depuis le PC ou le serveur d'essai.
4. Lancer le jeu 3 (`jeux/base-nulle-54.sh 120 STN STN2 STN3 STN4`) depuis le PC ou le serveur d'essai ; il lit
   les flux sur le caster comme un rover, sans aucune commande vers la station d'essai.
5. Appliquer la règle « avertissement seulement » tant que les seuils ne sont pas tenus.
6. Vérifier sur le serveur d'essai que le nouveau seuil (0,25 cycle²) ne retarde pas trop la fixation des lignes
   de base RTK du hub et du contrôle du pilier (attendu : non, elles convergent en quelques minutes).
   **Mesuré depuis en PPK : il retardait** (4,5 à 10 min à 30 s ; voir « C »). `gnss-ppp ppk` est
   passé à 1 cycle² ; le RTK temps réel du hub garde 0,25 et des arcs de 30 époques : à revoir avec
   les mêmes mesures.
7. Lancer le jeu 4 depuis le PC (marche à suivre dans le README du banc), vérifier les stations
   (`preparation.md`), verser les tableaux, puis décider D1 : le moteur est-il assez sain pour le
   RTK réseau ?
8. Après les corrections du 10/11/2026 (A à D), sur le serveur d'essai avant fusion : (B) la hauteur PPP des
   bases dont le radôme n'est pas calibré change du décalage de leur centre de phase (lister ces
   bases : `feed.point` contient « calibration sans radôme ») ; (D) le contrôle « position
   précise » vaut aussi pour le RTK temps réel du hub : vérifier que le taux de fixation des
   liaisons entre bases ne baisse pas (attendu : non, elles ont bien plus de quatre satellites).
9. Jeu 4 réel avec ce moteur : confirmer le délai de première fixation (C) et l'absence de fausse
   fixation (D) sur de vraies lignes non nulles ; décider alors du seuil de variance du RTK temps
   réel (0,25 cycle², arcs de 30 époques) et d'un seuil PPK au-delà de 1 cycle².
10. Longues distances (E) : mesurer d'abord marée, troposphère et ionosphère différentielles sur
    le jeu 4, puis seulement modifier `baseline.rs`.
