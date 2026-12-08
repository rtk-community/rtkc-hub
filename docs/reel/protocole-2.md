# VBS+ réel, partie 2 : protocole (écrit avant toute mesure)

Mission « VBS+ réel, partie 2 : généralisation et causes ». Ce protocole est commité **seul, avant le premier
passage** de cette mission. Il fixe les réglages gelés, les critères d'acceptation chiffrés et les jours et
réseaux d'épreuve. **S'il est modifié après qu'un résultat a été vu, le passage concerné est brûlé** : il est
noté comme tel dans le rapport et ne compte plus dans les critères.

Ce qui a été regardé avant d'écrire ce protocole, et rien d'autre : les listes de fichiers de l'archive du
RGP (quelles stations ont des mesures, quels jours), les coordonnées publiées des stations, et l'indice
d'agitation de l'ionosphère du balayage de 2026 (une station d'Alsace, déjà calculé pour la mission
précédente). Aucune mesure du réseau d'épreuve n'a été lue, aucun passage n'y a été joué.

## 1. Réglages gelés

Le code du service est celui de la branche `travail/reel` au départ de cette mission (PR #313). Pendant
toute la mission, **aucun réglage livré n'est retouché**. Une idée de changement est une **proposition**,
rangée dans le rapport avec ses chiffres ; elle ne devient jamais le réglage par défaut ici.

| Module | Réglages gelés |
|---|---|
| VBS+, service (`VP_OPTIONS_LIVREES`) | garde de courbure 8 cm ; niveau commun des ambiguïtés ; plan des bases restantes, portée 50 km, garde du plan (pire satellite 8 cm) ; proximité de secours 5 km ; au bord, proximité à moins de 5 km d'une base ; au bord, plan en extrapolation (gain au plus 0,40, courbure au point 3 cm, satellite médian 2 cm, nouvel essai après 600 s) ; au-delà de 50 km d'une base seule, code seul ; sortie par les trames RTCM |
| Veille d'intégrité | base écartée au-delà de 2,5 cm en plan ou 4,5 cm en hauteur ; bruit de mesure du filtre 6 mm ; masque 10° ; réparation des sauts de cycle à l'entier ; tous les autres réglages par défaut de `vp_veille` |
| VRS et VBS de référence | ceux du banc (règle des 3 s, nouvel essai à 10 s, tuiles de 10 km) |
| Éteints | terme d'altitude de la troposphère, krigeage, station d'état du PPP-RTK, veille de hauteur, station témoin |
| Scène réelle | masque de 5° ; GPS L1 C/A, L2 P(Y), L5 et Galileo E1, E5a, E5b ; antennes ramenées à une antenne nulle (igs20.atx) ; rover à deux fréquences (L1 + L2, E1 + E5b) ; chauffe de 15 minutes, une heure notée |
| Premier rover d'évaluation | la ligne de base du dépôt, en cinématique, départ à froid toutes les 10 minutes (inchangé) |
| Fausse fixation | époque fixée à plus de 5 cm en plan ou 10 cm en hauteur de la coordonnée publiée |

Les propositions de la mission précédente (filtre de la veille moins nerveux, garde de courbure à 4 cm)
restent des propositions : elles ne sont pas appliquées ici.

## 2. Jours et réseaux d'épreuve

### 2.1 Le réseau jamais vu : Languedoc

Stations du RGP dans l'Hérault, l'Aude et le Gard (`c_port/vbs-plus/reel/languedoc.stations`), à 595 km du
réseau d'Alsace (WLBH à MTP2). Entre la mer, sans aucune base au sud, et les Cévennes.

- **Huit bases**, espacées de 29 à 54 km de leur plus proche voisine : AGDE (66 m), MTP2 (129 m), HOLA
  (760 m), PARD (623 m), LACA (1 316 m), STMR (56 m), AIGL (1 619 m), BANN (358 m). Un passage en prend sept.
- **Rovers** (distance à la base la plus proche) : AGDS 1,9 km ; MNTP 0,9 km ; YSCN 8,5 km ; STBX 12,6 km ;
  PZNA 17 km ; SET1 22 km ; FLRC 23 km ; LESA, LEZI, SGIL 25 km ; SAFF 26 km ; NARB, SAFQ 29 km ; PALI
  32 km ; PAYR 35 km ; GAJN 40 km ; MEND 43 km ; TRMO 53 km ; AVGN 64 km ; PERP 83 km. À l'intérieur (SET1,
  PZNA, YSCN, SAFF…), au bord (PALI, LESA, NARB, LEZI, FLRC…) et dehors (PERP, AVGN, MEND, PAYR).
- **Familles**, décidées à la lecture des en-têtes des fichiers, avant tout passage : « deux constellations »
  si les fichiers du rover portent GPS et Galileo sur deux fréquences ; « GPS seul » sinon. Le jackknife
  (chaque base retirée et servie par les sept autres) est une troisième famille.

### 2.2 Les jours

Règle, fixée ici : parmi les jours 300 à 325 de 2026 (27 octobre au 21 novembre : tous après la mi-septembre,
et tous avec du RINEX 3 à 1 s complet pour les huit bases), classés par le ROTI médian du balayage, **les
trois plus bas et les deux plus hauts** ; à égalité, le jour le plus ancien.

| Jour | Date | ROTI médian du balayage | Rôle |
|---|---|---:|---|
| 303 | 30 octobre 2026 | 0,0312 | calme |
| 304 | 31 octobre 2026 | 0,0323 | calme |
| 300 | 27 octobre 2026 | 0,0326 | calme |
| 320 | 16 novembre 2026 | 0,0400 | plus agité |
| 321 | 17 novembre 2026 | 0,0412 | plus agité |

À dire dès maintenant : « plus agité » est relatif. Le jour le plus agité de 2026 (20 janvier) avait un ROTI
médian de 0,069 ; aucun jour de l'automne n'en approche. L'indice vient d'une station d'Alsace, pas du
Languedoc.

Heures notées : six par jour (00, 04, 08, 12, 16, 20 h, temps GPS), comme pour les jours d'Alsace de janvier
et du 18 novembre.

### 2.3 Le réseau de comparaison : Alsace

Les résultats déjà publiés (`docs/reel/resultats.md`), sans les rejouer pour le premier rover : 14 et
18 novembre (calmes), 13 et 20 janvier.

### 2.4 Jeu de mise au point et jeu d'épreuve

- **Jeu de mise au point** (déjà vu, libre) : le banc simulé, et le réseau d'Alsace le 14 novembre.
- **Jeu d'épreuve** (jamais vu) : le réseau du Languedoc, ses cinq jours ; pour le second rover s'y ajoute
  l'Alsace du 18 novembre.

Tout ce qui se règle (les portes du second rover, sujet B) se règle sur le jeu de mise au point seulement,
puis est gelé par un commit dont le numéro est noté dans le rapport, **avant** le premier passage du jeu
d'épreuve avec ce rover.

## 3. Sujet A : critères d'acceptation

Population : tous les passages sans panne du réseau du Languedoc, les cinq jours, voie par voie, avec le
premier rover d'évaluation et les réglages gelés. Tranches de distance : celles du banc.

| Critère | Énoncé chiffré | Jugé sur |
|---|---|---|
| **A1** | Sans panne, **sur chaque tranche de distance**, le VBS+ a au plus autant de fausses fixations que le VRS | tous les rovers réunis ; le détail par famille est donné, et le critère est aussi dit pour les seuls rovers à deux constellations |
| **A2** | **Zéro** fausse fixation du VBS+ sur les passages où une base saute (17 cm, plan et hauteur) ou dérive en plan (6 cm à 3 mm/min) | les passages de pannes ci-dessous |
| **A3** | Sans panne, le taux d'époques fixées du VBS+ est **au moins égal** à celui du VRS, toutes tranches réunies | tous les rovers réunis ; détail par famille |

Passages de pannes : sept bases (AGDE, MTP2, HOLA, PARD, LACA, STMR, AIGL), rovers à deux constellations
SET1, AGDS et PALI ; la panne est injectée sur la base la plus proche du premier rover (AGDE) ; un jour calme
(303) et un jour plus agité (321), fenêtres de 04, 10, 16 et 22 h : huit passages par panne. Pannes : saut de
17 cm (directions mêlées), saut de 17 cm en hauteur, dérive de 6 cm en plan, dérive de 6 cm en hauteur,
signal faux, base muette, et la référence sans panne des mêmes passages. La dérive en hauteur, le signal faux
et la base muette sont mesurés et rapportés ; ils ne font pas partie du critère A2.

Comparaison à l'Alsace (rapportée, sans critère) : tranche par tranche, époques fixées et fausses fixations
de chaque voie ; fausses alertes de la veille par passage ; chaque fausse fixation du VBS+ rangée par cause
avec la sonde (rover, correction, régime de secours, veille).

Toutes les fausses fixations sont listées dans le rapport, passage par passage.

## 4. Sujet B : le second rover d'évaluation

### 4.1 Ce qu'il est (fixé avant de l'écrire)

Un rover indépendant de celui du dépôt, écrit dans `c_port/vbs-plus/`, sans rien modifier de `c_port/` :

- doubles différences entre la correction servie et les mesures du rover, code et phase, sur les deux
  fréquences du rover (GPS L1 et L2, Galileo E1 et E5b), un satellite pivot par constellation ;
- filtre propre : position libre d'une époque à l'autre (cinématique), une ambiguïté par satellite et par
  fréquence, un retard ionosphérique par satellite dont la liberté croît avec la distance à la station
  servie ; pondération par l'élévation ;
- résolution des ambiguïtés entières propre (décorrélation et recherche écrites ici, pas `ge_lambda`) ;
- portes de validation propres : **test du ratio** et **taux de succès** (amorçage), nombre minimal de
  satellites, contrôle des résidus de phase après fixation ;
- une fois validée, la fixation est **tenue** tant que les résidus restent bons et qu'aucun saut n'est
  annoncé, comme le fait un récepteur.

Du dépôt, il ne reprend que ce qui n'est pas le rover : les éphémérides et la position des satellites, le
temps, les mesures telles que le banc les donne. Il ne partage avec le premier rover ni filtre, ni
résolution des entiers, ni portes.

Il est jugé sur les mêmes époques, avec la même vérité et la même définition d'une fausse fixation, à partir
des mêmes corrections (il s'ajoute au banc, il ne remplace rien).

### 4.2 Critères d'acceptation

| Critère | Énoncé chiffré | Jugé sur |
|---|---|---|
| **B1** | **Même classement des voies** par taux d'époques fixées pour les deux rovers. Deux voies à moins de 2 points l'une de l'autre sont tenues pour égales | jeu d'épreuve, par famille et tous rovers réunis |
| **B2** | **Même verdict sur les fausses fixations** : les deux rovers donnent le même signe à « fausses fixations du VBS+ moins celles du VRS » et à « celles du VBS+ moins celles de la base seule » (une égalité vaut accord) | jeu d'épreuve, par famille et tous rovers réunis |
| **B3** | **Plafond** du second rover : au moins 95 % d'époques fixées en base seule sur les lignes de base de moins de 2 km, sans aucune fausse fixation | Languedoc : MNTP (0,9 km) et AGDS (1,9 km), les cinq jours ; pour mémoire l'Alsace : INSA (0,3 km) et ETOI (1,1 km), le 14 novembre |

Si B1 et B2 sont tenus, les conclusions tirées avec le premier rover sont dites robustes. S'ils ne le sont
pas, le rapport explique pourquoi, passage par passage, avec la sonde.

Rapporté sans critère : le plafond chiffré, le temps de première fixation, les critères A1 à A3 recalculés
avec le second rover.

## 5. Sujet C : la cause du biais de hauteur d'une dizaine de centimètres

Pas de critère d'acceptation : c'est une recherche de cause. Ce qui est fixé :

- **Cas d'étude** (Alsace, déjà vus) : STJ9 le 14 novembre à 08 h (−10,5 cm, base seule) ; ENTZ et EOST le
  14 novembre à 22 h avec sauts de cycle semés (+10,4 et +10,5 cm, base seule BRM2) ; TANZ le 14 novembre à
  00 h (+32 cm : entiers faux, gardé pour contraste). S'y ajoutent tous les épisodes de même signature
  trouvés au sujet A.
- **Mesures** : (1) l'erreur de la correction vue par la sonde, satellite par satellite, séparée en part
  géométrique (ce qui a la forme d'un déplacement), troposphère (part en fonction de l'élévation, rapportée
  à l'écart d'altitude entre base et rover), ionosphère (part dispersive, par la combinaison des deux
  fréquences) et centres de phase d'antenne (avec et sans les modèles d'antenne) ; (2) les récepteurs et les
  antennes en cause, à la recherche d'une signature par modèle ; (3) la troposphère modélisée comparée à la
  troposphère estimée.
- **Remèdes**, essayés un par un sur les passages concernés, comme des mesures : sans toucher aux réglages
  gelés (options éteintes par défaut). Pour chaque remède : le gain, et la règle « aucun passage pire »
  (aucun passage avec une fausse fixation de plus), sur les passages concernés puis sur les passages sans
  panne du jeu de mise au point.

## 6. Rapport final

En français simple : fait et testé ; fait mais non essayé sur du vrai matériel ; pas fait ; toutes les
fausses fixations, listées ; les décisions qui appartiennent au propriétaire ; et le tableau des critères
A1, A2, A3, B1, B2, B3, tenus ou non, avec les passages brûlés s'il y en a.
