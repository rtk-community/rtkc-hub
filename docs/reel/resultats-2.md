# VBS+ réel, partie 2 : généralisation et causes — résultats

**État : terminé. Toutes les mesures demandées sont faites, y compris les points décidés par le propriétaire le 24/11/2026.** Rapport rempli partie par partie (un commit et une poussée par partie). Résumé pour le propriétaire : § 10 (tableau des critères) et § 11 (bilan et décisions). Les règles
sont dans `protocole-2.md` et ses amendements `protocole-2-D.md` à `protocole-2-I.md` et `protocole-2-SET1.md`, tous commités seuls
avant la première mesure qu'ils encadrent.

| Pièce | Commit | Date (heure de Paris) |
|---|---|---|
| Protocole (sujets A, B, C) | `6c91d68f` | 23/11/2026 05:11 |
| Amendements D, E, F, G | `fbad1fdd`, `acbad49b`, `1181bf15`, `d0c40f02` | 23/11/2026 05:31 |
| Amendement D précisé (temps d'établissement du détecteur), avant toute mesure réelle du sujet D | `b518f47f` | 23/11/2026 06:30 |
| Gel du second rover d'évaluation | `72e3ab2a` | 23/11/2026 06:52, avant tout passage du Languedoc |
| Amendement LACA (base sans coordonnée publiée), avant tout résultat ouvert | `94b99de6` | 23/11/2026 06:57 |
| Amendements D et E précisés après la mise au point sur l'Alsace, avant toute mesure sur les jeux d'épreuve | `fbf27d58`, `d9ae2d7f` | 23/11/2026 10:37 |
| Amendement D (pannes posées par le temps), amendements I (durée de chauffe), H (terme d'altitude) et SET1 (vérification), chacun avant la mesure qu'il encadre | `f6d26b38`, `15e5ca5a`, `fe905cd2`, `e25009a8` | 24/11/2026 04:28 |
| Banc : un dérangement impossible à poser est refusé (binaire final des mesures du 24/11) | `8b919f87` | 24/11/2026 05:00 |

Vocabulaire : une **fausse fixation** est une époque où le rover annonce une position fixée fausse de plus de
5 cm en plan ou de 10 cm en hauteur. Un **épisode** est une suite de telles époques sur un même rover et une
même voie, sans interruption de plus d'une minute. Les quatre **voies** sont la base seule (la base la plus
proche), le VRS, le VBS et le VBS+.

## En bref

- **Le VBS+ se généralise à moitié.** Sur un réseau jamais vu (Languedoc, relief, 5 jours), il fixe un peu
  plus que le VRS jusqu'à 50 km, et sa veille voit les pannes injectées. Mais il a **plus d'épisodes de
  fausse fixation** que le VRS (84 contre 58), et deux rovers d'évaluation indépendants le disent.
- **On sait d'où ils viennent** : du régime « au bord du réseau », où le VBS+ extrapole sans tenir compte de
  l'altitude (38 épisodes sur 50 pour un rover, 110 sur 126 pour l'autre). Dans un triangle de bases, il ne
  trompe pratiquement jamais un rover. Le terme d'altitude, déjà écrit, retire 31 à 36 % des épisodes sur
  l'ensemble des passages du Languedoc, mais il en ajoute ailleurs et il aggrave l'Alsace : **à reprendre**
  (§ 6.6).
- **Le rover d'évaluation comptait beaucoup.** Le second rover fixe 99 % du temps de près (le premier : 33 à
  77 %) et ne classe pas les voies pareil. Le « biais de hauteur de 10 cm » de la mission précédente venait
  du premier rover, pas de la correction.
- **La veille à seuils adaptatifs** divise par cent les fausses alertes en Alsace, mais n'apporte presque
  rien dans le Languedoc et voit mal une dérive lente. **La dérive lente en hauteur reste non détectée.**
- **Le service tient la journée** : 10 ms de calcul par seconde pour vingt rovers, mémoire stable, grille
  exacte.
- **Les chiffres sont fragiles** : cinq jours n'établissent qu'un écart de 76 % entre deux voies ; il faut
  environ 72 jours pour un écart de 20 %.
- **Trois heures de service suffisent à dégrader le VBS+** : la veille livrée écarte des bases à tort, elles
  s'accumulent, et le VBS+ fixe moins (30 → 27 % dans le Languedoc, 18 → 9 % en Alsace). Confirmé avec le
  même binaire pour les deux durées (§ 7.4).
- Sur 16 critères chiffrés : 2 tenus en entier (E2, F1), 8 tenus en partie, 6 non tenus (A1, A2 de peu, D3, D4,
  E1, F4) : § 10. S'y ajoutent les deux mesures demandées le 24/11 : terme d'altitude « à reprendre » (§ 6.6),
  effet de trois heures de service confirmé (§ 7.4). Aucun réglage livré n'a été changé : sept décisions sont laissées au
  propriétaire (§ 11).

## 1. Le second rover d'évaluation (sujet B) : construction, mise au point, gel

### 1.1 Ce qu'il est

Un second rover, écrit de zéro dans `c_port/vbs-plus/banc/vp_rover2.c`, sans rien modifier dans `c_port/`.
Il ne partage avec le premier (le rover du dépôt) ni filtre, ni recherche des entiers, ni portes de
validation ; il ne reprend du dépôt que le calcul de la position des satellites et les structures de
mesures.

| | Premier rover (dépôt) | Second rover (écrit ici) |
|---|---|---|
| Mesures | doubles différences | différences entre la station servie et le rover, satellite par satellite ; une horloge libre par constellation, fréquence et type de mesure |
| Fréquences | L1 et L2, E1 et E5b | les mêmes |
| Position | cinématique | cinématique : libre à chaque époque |
| Ionosphère | modèle du dépôt | une inconnue par satellite, tenue près de zéro d'autant plus fort que la station servie est proche |
| Entiers | méthode du dépôt | décorrélation puis énumération des deux meilleurs candidats, écrites ici |
| Portes | celles du dépôt | ratio ≥ 3, taux de succès ≥ 0,99, **six satellites au moins**, arcs de 5 s, résidus des phases à la solution fixée ≤ 2 cm |
| Après la fixation | – | tenue tant que le même jeu d'entiers reste le meilleur et que les phases s'accordent ; la solution flottante n'est jamais contrainte |

Dans le banc, il reçoit exactement les mêmes corrections que le premier, aux mêmes époques, avec les mêmes
départs à froid toutes les dix minutes. Ses compteurs vont dans un second tableau.

### 1.2 Mise au point, sur le jeu de mise au point seulement

Le jeu de mise au point est celui du protocole : le banc simulé et l'Alsace du 14 novembre. **Aucun passage du
Languedoc n'a été joué avant le gel.** Trois réglages ont été décidés sur ce jeu.

1. **La porte des résidus et la marche des ambiguïtés.** La première version fixait 62,5 % du temps sur les
   deux lignes de base les plus courtes (0,3 et 1,1 km), puis perdait sa fixation au bout de trois minutes :
   son filtre, qui suppose un bruit blanc, se croyait trop sûr face au multitrajet réel (lent), et une porte
   qui en dépendait refusait ensuite les bons entiers. Remède : une porte sur les résidus des phases à la
   solution fixée (indépendante de la confiance du filtre) et des ambiguïtés qui peuvent dériver très
   lentement. Résultat sur ces deux lignes : **99,3 %** d'époques fixées, aucune fausse fixation.
2. **Six satellites au moins pour fixer** (cinq au départ). Mesure sur 24 passages du 14 novembre :

   | Second rover, 14 novembre | Rovers « GPS seul » : VBS+ fixé | …fausses fixations (base / VRS / VBS+) | Jackknife : fausses fixations du VBS+ | Deux constellations : VBS+ fixé / fausses |
   |---|---:|---:|---:|---:|
   | cinq satellites | 32,7 % | 131 / 150 / 1 909 | 481 | 68,1 % / 11 |
   | **six satellites (gelé)** | 21,7 % | 131 / 132 / 261 | 187 | 68,1 % / 11 |
   | six satellites et ionosphère tenue à 2 cm au lieu de 5 mm | 5,9 % | 0 / 0 / 2 | 0 | 49,9 % / 171 |

   Avec cinq satellites sur deux fréquences, il reste trop peu de redondance : un jeu d'entiers faux passe
   toutes les portes avec un ratio de 5 à 15. Six satellites retirent 86 % de ces fausses fixations. Relâcher
   en plus l'ionosphère supposée fait s'effondrer le taux de fixation (le rover ne fixe presque plus) : non
   retenu.
3. Rien d'autre n'a été réglé : masques (10° pour utiliser un satellite, 15° pour fixer son ambiguïté), bruits
   supposés (50 cm de code, 5 mm de phase au zénith), ionosphère (5 mm + 1 mm par km de distance à la station
   servie) sont restés à leurs valeurs de départ.

Ce qui reste, et qui est dit ici avant l'épreuve : sur les rovers « GPS seul », le second rover garde des
fausses fixations (quelques épisodes, souvent à 9–12 cm d'erreur, pour moitié par tenue d'une fixation dont
le ratio est retombé). Il fixe plus souvent que le premier rover et se trompe un peu plus souvent que lui sur
ces rovers-là.

### 1.3 Gel

Les portes du second rover sont **gelées par le commit `72e3ab2a`**, avant le premier passage du Languedoc
(premier passage joué à 07:05 le même jour). Tout changement ultérieur de `vp_rover2.c` sera
signalé ici et brûlera les passages concernés.

Contrôles de ce commit : gcc-14 et clang-18 en `-std=c23 -Wall -Wextra -Wpedantic -Werror` ; ASan et UBSan sur
tous les essais ; fuzz (30 s par cible, dont la nouvelle cible du second rover : recherche des entiers sur des
matrices quelconques, époques aux mesures abîmées) ; outil de mutation sur `vp_rover2.c` (résultat au § 1.4).

### 1.4 Outil de mutation

`outils/mutation.py` (écrit ici, aucun outil extérieur) change une chose à la fois dans un fichier source (une
comparaison, un « et » en « ou », un plus en moins, un vrai en faux…), recompile et rejoue les essais. Un
mutant qui survit montre une ligne que les essais ne voient pas.

Sur `banc/vp_rover2.c`, 150 mutants tirés au sort (graine 1) sur 956 endroits possibles :

| Essais du second rover | Mutants tués | Survivants |
|---|---:|---:|
| 8 essais (avant) | 96 (64 %) | 54 |
| 12 essais (après ajout de quatre essais visant les survivants) | 103 (69 %) | 47 |

Les quatre essais ajoutés : dénivelé de 600 m (troposphère du modèle), écarts-types annoncés, tenue de la
fixation, reprise après un trou de mesures. Les 47 survivants sont de trois sortes : des bornes de boucle ou
de seuil déplacées d'un cran (« < » devenu « <= » : sans effet sur le résultat, ou visible seulement sous
ASan) ; des lignes qui ne comptent que sur données réelles (marche lente des ambiguïtés, ionosphère
pondérée : le simulateur n'a pas le bruit lent qui les rend nécessaires) ; la réutilisation des emplacements
de satellites (il faut plus de quarante satellites différents dans un passage). Les essais ne voient donc
pas tout : c'est dit, et c'est une des raisons de juger ce rover sur le réel, par comparaison au premier.

**Sur le code final** (commit `8b919f87`, 24/11/2026), une passe de 100 mutants tirés au sort par module
(graine 1), chiffres bruts :

| Module | Essais | Endroits mutables | Mutants tués | Survivants |
|---|---|---:|---:|---:|
| `src/vp_adapt.c` (veille adaptative) | `t_adapt` | 170 | 68 | 32 |
| `src/vp_veille.c` (veille livrée) | `t_veille` | 1 260 | 46 | 54 |
| `banc/vp_reel.c` (scène réelle, dont le refus ajouté) | `t_reel` | 799 | 45 | 55 |

Les survivants n'ont pas été relus un par un. Par sorte : dans `vp_adapt.c`, 22 sur 32 sont des bornes
déplacées d'un cran ; dans `vp_veille.c`, 13 bornes, 12 opérations changées (plus en moins, fois en divisé)
et 6 « ou » devenus « et » ; dans `vp_reel.c`, 19 bornes et 20 « et » ou « ou » inversés. Moins d'un mutant
sur deux est tué dans la veille livrée et dans la scène réelle : leurs essais sont nettement moins serrés
que ceux des modules écrits pendant cette mission. `t_veille` ne joue qu'une partie des chemins de la veille
(le reste est couvert par `t_banc`, que cette passe ne lançait pas) ; `vp_reel.c` est surtout de la lecture
de fichiers, jugée par le fuzz plus que par les essais. C'est une faiblesse connue, pas corrigée ici.

## 2. Outillage ajouté pour cette mission

- **Journée entière** : les mesures sont lues au fil de l'eau, un quart d'heure en mémoire (une journée
  chargée d'un bloc demanderait 25 Go). Preuve : un passage réel de 75 minutes lu d'un bloc et par quarts
  d'heure rend exactement les mêmes tableaux pour les deux rovers ; essai
  `une_scene_lue_par_tranches_rend_les_memes_mesures_et_le_meme_jeu`.
- **Pannes libres** : saut, dérive ou silence d'une base, donnés par le nom de la base et l'instant (pour les
  pannes tirées au sort des sujets D et E et les coupures du sujet F).
- **Fausses fixations par épisodes** et intervalles de confiance par bootstrap sur les jours :
  `reel/episodes.py` (amendement G).
- **Cadence** : temps de calcul de chaque époque (service et rovers d'évaluation à part) et mémoire, pour le
  sujet F.

## 3. Sujet A : un réseau jamais vu (Languedoc)

### 3.1 Ce qui a été joué

Le réseau du protocole : huit bases du RGP entre Agde, Montpellier, les Cévennes et le Larzac (AGDE, MTP2,
HOLA, PARD, LACA, STMR, AIGL, BANN ; 25 à 70 km entre voisines, de 56 à 1 619 m d'altitude), à plus de 600 km
de l'Alsace, et vingt stations servies comme rovers (trois à deux constellations, dix-sept « GPS seul »),
plus le jackknife des huit bases. Cinq jours (27, 30 et 31 octobre, calmes ; 16 et 17 novembre, plus agités),
six fenêtres de 75 minutes par jour : **360 passages, 840 heures-rover par voie**, avec les deux rovers
d'évaluation en même temps. Réglages livrés, gelés. Binaire figé au commit de gel du second rover.

Deux incidents de données, traités sans regarder les résultats des voies :

1. **La base LACA n'avait pas de coordonnée publiée** les semaines des trois jours calmes (elle n'entre dans
   les combinaisons hebdomadaires du RGP que le 4 novembre). Amendement `protocole-2-LACA.md`, commité seul
   avant tout résultat ouvert : LACA prend sa coordonnée du 4 novembre, et cette coordonnée est vérifiée par
   mesure. Écart mesuré entre la position de LACA vue depuis les sept autres bases et cette coordonnée :
   0,5 / 0,4 / 0,4 cm en plan et 0,8 / 0,2 / 0,8 cm en hauteur les 27, 30 et 31 octobre (seuils de
   l'amendement : 2 et 4 cm). Coordonnée valable ; le repli prévu n'a pas servi.
2. **La vérité de SET1 est fausse de 51 cm en hauteur.** Le fichier de mesures de SET1 annonce une antenne
   50 cm au-dessus du repère ; avec cette hauteur, toutes les voies et les deux rovers placent SET1 51 cm trop
   bas, à 1 mm près d'un jour à l'autre ; en ignorant cette hauteur, l'écart tombe à 2 mm. La coordonnée
   publiée de SET1 est donc celle de son antenne, pas d'un repère 50 cm plus bas. Tels que joués, les passages
   de SET1 comptent chaque époque fixée comme fausse (67 000 à 104 000 époques par voie) : ils sont
   **brûlés**, et dits comme tels. Ils ont été rejoués avec la hauteur d'antenne ignorée
   (`--sans-hauteur-antenne SET1`) : SET1 n'a alors **aucune** fausse fixation, dans aucune voie, pour aucun
   des deux rovers. Les tableaux ci-dessous utilisent ce rejeu ; le retirer complètement ne change aucun
   verdict (les nombres de fausses fixations sont les mêmes, à l'unité près).

   **Vérification indépendante de l'écart de SET1** (décision du propriétaire du 24/11/2026 : rien n'est
   signalé à l'IGN ; amendement `protocole-2-SET1.md`, commité seul avant la mesure). Deux éléments.

   *Sans aucun calcul de position* : la position approchée écrite dans l'en-tête des fichiers de SET1 est
   0,50 m plus bas que sa coordonnée publiée (−0,498 m le 27 octobre, −0,495 m le 17 novembre), alors que
   pour AGDE, MTP2, AGDS, PALI et HOLA cet écart en hauteur va de −3 à +5 mm. L'en-tête de SET1 annonce une
   antenne 0,5 m au-dessus du repère : la coordonnée publiée est donc à la hauteur de l'antenne, pas du
   repère.

   *Par la mesure, depuis une autre base et à d'autres heures* : SET1 servi par le réseau sans AGDE (base
   seule : MTP2, à 29,6 km), à 02 h et 14 h les 27 octobre et 17 novembre (heures jamais jouées), avec et
   sans la hauteur d'antenne de l'en-tête. Erreur moyenne en hauteur des époques fixées de la base seule :

   | Jour, heure | Rover d'évaluation | Époques fixées | SET1, avec la hauteur de l'en-tête | SET1, sans | Témoin MNTP (à 0,9 km de MTP2) |
   |---|---|---:|---:|---:|---:|
   | 27 oct., 02 h | premier | 360 | −53,9 cm | −3,9 cm | +2,3 cm |
   | 27 oct., 14 h | premier | 941 | −47,6 cm | +2,4 cm | +1,6 cm |
   | 17 nov., 02 h | premier | 57 | −51,5 cm | −1,4 cm | +0,4 cm |
   | 17 nov., 14 h | premier | 114 | −49,4 cm | +0,6 cm | +1,9 cm |
   | 27 oct., 14 h | second | 411 | −47,5 cm | +2,5 cm | +1,2 cm |
   | 17 nov., 14 h | second | 374 | −40,6 cm | +9,4 cm | +1,1 cm |

   (Le second rover ne fixe pas SET1 à 02 h. Les deux colonnes de SET1 diffèrent de 50,0 cm par
   construction : c'est la même solution, jugée contre deux vérités.)

   Verdict selon l'amendement (par jour et par rover fixant au moins 300 époques : entre −46 et −56 cm avec
   la hauteur, entre −5 et +5 cm sans, témoin entre −5 et +5 cm) : **tenu le 27 octobre pour les deux
   rovers** (−49,3 et −47,5 cm ; +0,7 et +2,5 cm) ; **le 17 novembre, non jugé pour le premier rover** (171
   époques fixées seulement, à −50,1 cm) et **non tenu à la lettre pour le second** (−40,6 cm et +9,4 cm, soit
   4 à 5 cm hors de la fenêtre). Le témoin est toujours bon (+0,4 à +2,3 cm). Ce que je lis : depuis une
   autre base et à d'autres heures, SET1 est toujours un demi-mètre trop bas avec la hauteur de l'en-tête,
   et à quelques centimètres sans elle ; aucun cas ne le place juste **avec** cette hauteur, ce qui aurait
   contredit le constat. L'écart du second rover le 17 novembre (9 cm à 30 km, un jour agité, 10 % d'époques
   fixées) est de l'ordre de ses erreurs de hauteur à cette distance ; je ne peux pas l'expliquer mieux.

   Ce qui contredirait encore le constat : la fiche de la station disant que la coordonnée publiée est bien
   celle du repère et que l'antenne est 0,5 m plus haut ; ou une mesure sur un sixième jour (non téléchargé :
   aucun jour nouveau) plaçant SET1 juste avec la hauteur de l'en-tête. Limite : « un autre jour » veut dire
   ici d'autres heures de deux des cinq jours déjà utilisés. Cette vérification ne dit pas **lequel** des
   deux est faux, la coordonnée publiée ou l'en-tête.

### 3.2 Résultat, premier rover d'évaluation (celui de la mission précédente)

Époques fixées, puis fausses fixations en époques et en épisodes (un épisode : une suite d'époques fausses
du même rover sur la même voie, sans trou de plus d'une minute).

| Tranche (km) | Heures-rover | Base seule | VRS | VBS+ | Fausses, base seule | Fausses, VRS | Fausses, VBS+ |
|---|---:|---:|---:|---:|---:|---:|---:|
| 0–5 | 60 | 42,8 % | 42,1 % | 42,6 % | 0 | 6 (3 épisodes) | 0 |
| 5–10 | 30 | 7,9 % | 3,2 % | 3,0 % | 50 (3) | 17 (3) | 12 (2) |
| 10–15 | 30 | 68,6 % | 68,6 % | 68,2 % | 168 (1) | 168 (1) | 166 (1) |
| 15–20 | 30 | 39,1 % | 53,3 % | 53,4 % | 207 (3) | 0 | 30 (1) |
| 20–30 | 300 | 40,2 % | 41,7 % | 43,9 % | 2 664 (36) | 2 664 (36) | 2 369 (58) |
| 30–40 | 120 | 37,9 % | 38,8 % | 38,1 % | 85 (4) | 98 (7) | 113 (12) |
| 40–50 | 150 | 16,7 % | 16,7 % | 16,4 % | 252 (8) | 252 (8) | 274 (10) |
| 50–75 | 90 | 22,0 % | 22,0 % | 0 % | 504 (16) | 504 (16) | 0 |
| 75–100 | 30 | 17,1 % | 17,1 % | 0 % | 318 (14) | 318 (14) | 0 |
| **jusqu'à 50** | 720 | 34,9 % | 36,0 % | **36,8 %** | 3 426 (55) | 3 205 (58) | **2 964 (84)** |
| **toutes** | 840 | 32,9 % | 33,8 % | **31,5 %** | 4 248 (85) | 4 027 (88) | **2 964 (84)** |

Ce que cela dit.

- **Jusqu'à 50 km, le VBS+ fixe un peu plus que le VRS** (36,8 % contre 36,0 % ; écart +0,8 point,
  intervalle à 95 % par bootstrap sur les jours : −0,0 à +1,6) **et plus que la base seule** (+1,9 point,
  intervalle +1,2 à +2,5). L'avantage est net entre 15 et 30 km pour les rovers à deux constellations (20 à
  30 km : 57,2 % contre 51,2 % pour le VRS et 46,5 % pour la base seule).
- **Au-delà de 50 km, le VBS+ ne sert plus en phase** (c'est son réglage livré), là où la base seule et le
  VRS fixent encore 17 à 22 % du temps au prix de 30 épisodes de fausse fixation. Sur toutes les distances,
  le VBS+ fixe donc moins (31,5 % contre 33,8 %) et se trompe moins en époques (2 964 contre 4 027).
- **En épisodes de fausse fixation, jusqu'à 50 km, le VBS+ en a plus** que le VRS : 84 contre 58 (écart de
  +3,6 épisodes par 100 heures-rover, intervalle −0,7 à +6,5 : non établi sur toutes les tranches réunies,
  **établi entre 20 et 30 km** : +7,3, intervalle +1,0 à +11,3). En époques il en a moins (2 964 contre
  3 205) : ses épisodes sont plus nombreux et plus courts.
- La précision du rover d'évaluation lui-même reste la limite : à moins de 5 km, il ne fixe que 42,8 % du
  temps en base seule (son plafond en Alsace : 51 à 77 %).

### 3.3 Où sont les fausses fixations du VBS+

Les 84 épisodes du VBS+ (premier rover) sont listés un par un dans `episodes-languedoc.md`, avec les autres
voies. Deux sortes :

- **34 épisodes communs aux voies** : au même moment, le même rover se trompe aussi en base seule et en VRS.
  C'est le rover d'évaluation (ou la longue ligne de base) qui se trompe, pas la correction.
- **50 épisodes propres au VBS+**. Ils se concentrent sur quatre stations « GPS seul » de l'ouest et du nord
  du réseau, en moyenne montagne : **SAFQ et SAFF** (Saint-Affrique, à 26 et 29 km de la base la plus
  proche : 27 épisodes propres), **FLRC** (Florac, 23 km : 6) et **PAYR** (35 km : 2). Le second rover, qui
  ne partage rien avec le premier, désigne **les mêmes stations** (SAFQ 29, SAFF 26, FLRC 24, PAYR 15
  épisodes propres au VBS+ sur ses 126). Le régime du VBS+ à ces instants est donné au § 3.6.

Les rovers à deux constellations (SET1, AGDS, PALI et le jackknife) ont peu de fausses fixations dans toutes
les voies : 3 épisodes en base seule, 9 en VRS, 12 en VBS+ sur 330 heures-rover.

**La plupart sont des erreurs de hauteur seule.** Sur les 84 épisodes du VBS+ (premier rover), 60 ont une
erreur en plan de moins de 3 cm et une erreur en hauteur de 10 à 16 cm ; c'est le cas de 41 des 85 épisodes de
la base seule, de 42 des 88 du VRS, et de 100 des 162 épisodes du VBS+ pour le second rover. Dans ces
épisodes le rover est au bon endroit en plan : c'est sa hauteur qui passe de peu le seuil de 10 cm. C'est la
signature étudiée au sujet C (§ 6).

### 3.4 Jours calmes et jours plus agités

| Premier rover, toutes distances | Fixées : base / VRS / VBS+ | Épisodes de fausse fixation : base / VRS / VBS+ |
|---|---:|---:|
| Trois jours calmes (27, 30, 31 octobre), SET1 retiré | 36,0 % / 36,2 % / 33,0 % | 34 / 32 / 46 |
| Deux jours plus agités (16, 17 novembre), SET1 retiré | 25,6 % / 26,4 % / 25,1 % | 51 / 56 / 38 |

Les jours plus agités, toutes les voies fixent dix points de moins ; la base seule et le VRS se trompent plus
(surtout au-delà de 50 km), le VBS+ pas plus. Rappel du protocole : « plus agité » est relatif, l'automne 2026
est calme.

### 3.5 Comparaison avec l'Alsace, tranche par tranche

Rovers à deux constellations, premier rover, époques fixées (base seule / VRS / VBS+) :

| Tranche (km) | Alsace, 14 novembre (mission précédente) | Languedoc, cinq jours |
|---|---:|---:|
| 0–5 | 64 à 77 % / 73 à 77 % / 65 à 68 % | 52,4 % / 51,0 % / 53,0 % |
| 20–30 | 20,6 % / 32,7 % / 34,3 % | 46,5 % / 51,2 % / 57,2 % |
| 30–40 | 3,5 % / 3,5 % / 9,1 % | 48,1 % / 49,3 % / 47,7 % |
| 40–50 | 10,3 % / 10,3 % / 8,8 % | 20,3 % / 20,3 % / 19,8 % |
| 50–75 | 3,8 % / 3,8 % / 0 % | 28,8 % / 28,8 % / 0 % |

Le Languedoc fixe mieux à distance que l'Alsace, y compris en base seule (la cause n'est pas mesurée ici :
sites, saison ou stations). Le classement des voies est le même dans les deux réseaux : le VBS+ est
devant entre 15 et 30 km, à égalité ou un peu derrière au-delà de 30 km, et ne sert plus au-delà de 50 km.
Pour les rovers « GPS seul », même constat qu'en Alsace : toutes les voies ont des fausses fixations (c'est
la limite d'un rover à une constellation), et le VBS+ en a moins en époques.

### 3.6 Régime du VBS+ pendant ses fausses fixations

Les 75 passages où le VBS+ a un épisode ont été rejoués avec le journal des métriques, qui dit minute par
minute dans quel régime le VBS+ sert chaque rover (les 75 rejeux rendent exactement les tableaux de la
campagne). Régime du VBS+ au début de chaque épisode :

| Régime du VBS+ | Premier rover : épisodes propres au VBS+ | …communs aux voies | Second rover : propres au VBS+ | …communs aux voies |
|---|---:|---:|---:|---:|
| **au bord du réseau** (station virtuelle par le plan des bases, en extrapolation) | **38** | 3 | **110** | 1 |
| base seule (repli sur la base la plus proche, ou seule base en vue) | 11 | 29 | 12 | 5 |
| dans un triangle de bases (le cas normal) | 1 | 1 | 2 | 30 |
| non lu (épisode dans la dernière minute) | 0 | 1 | 2 | 0 |
| **total** | **50** | **34** | **126** | **36** |

C'est le constat le plus net du sujet A, et les deux rovers le font : **les fausses fixations que le VBS+
ajoute viennent du régime « au bord »** (76 % des épisodes propres au VBS+ pour le premier rover, 87 % pour
le second). Dans un triangle de bases, le VBS+ ne trompe pratiquement jamais un rover : 1 et 2 épisodes
propres en 840 heures-rover (les 30 épisodes « communs » du second rover dans un triangle sont ceux d'AIGL
et de YSCN, qu'il a aussi en VRS : c'est ce rover-là qui se trompe, § 6). Les stations touchées sont celles
du § 3.3 : SAFQ, SAFF, FLRC, PAYR, hors du contour du réseau, à 23–35 km de la base la plus proche, servies
par le plan en extrapolation.

En Alsace, la mission précédente avait trouvé la même chose tout près d'une base (d'où le réglage « au bord,
à moins de 5 km d'une base, la base seule ») ; le Languedoc montre que le problème existe aussi **plus
loin**. Le remède évident (au bord, ne pas extrapoler : servir la base seule) est une **proposition** : les
réglages sont gelés pendant cette mission, et le mesurer sur ce réseau-ci serait régler sur le jeu d'épreuve.

### 3.7 Pannes injectées (critère A2)

Passages du protocole : bases AGDE, MTP2, HOLA, PARD, LACA, STMR, AIGL ; rovers SET1 (hauteur d'antenne
ignorée, § 3.1), AGDS et PALI ; panne sur AGDE, la base la plus proche du premier rover ; 30 octobre et
17 novembre, fenêtres de 04, 10, 16 et 22 h : huit passages par panne, 24 heures-rover. Fausses fixations en
époques (épisodes), pour les deux rovers d'évaluation.

| Panne sur AGDE | Premier rover : base / VRS / **VBS+** | Second rover : base / VRS / **VBS+** | La veille écarte AGDE |
|---|---:|---:|---|
| aucune (référence) | 105 (1) / 2 (2) / **74 (3)** | 0 / 4 (1) / **218 (5)** | une fausse alerte (un passage sur huit) |
| saut de 17 cm, plan et hauteur | 6 607 (35) / 6 546 (35) / **97 (4)** | 9 925 (15) / 9 906 (16) / **361 (3)** | 8 fois sur 8, à l'époque du saut |
| dérive de 6 cm en plan | 17 625 (62) / 16 706 (65) / **97 (4)** | 27 461 (19) / 26 884 (19) / **431 (4)** | 8 fois sur 8, entre 2,5 et 4,8 cm de dérive |
| dérive de 6 cm en hauteur | 2 157 (13) / 811 (5) / **69 (2)** | 20 (1) / 0 / **131 (2)** | 6 fois sur 8, tard (entre la fin de la dérive et 25 minutes après) |
| signal faux (une phase qui glisse) | 389 (6) / 219 (2) / **389 (6)** | 78 (4) / 65 (5) / **340 (12)** | la référence seulement |
| base muette (30 s puis 5 minutes) | 105 (1) / 107 (3) / **77 (4)** | 0 / 0 / **213 (5)** | la référence seulement |

Ce que cela dit.

- **La veille fait son travail** sur ce réseau jamais vu : saut vu à l'époque même, dérive en plan vue entre
  2,5 et 4,8 cm, dans les huit passages. Là où la base seule et le VRS donnent 6 500 à 27 000 époques
  fausses, le VBS+ en donne une centaine (premier rover) à quelques centaines (second rover).
- **Mais pas zéro.** En retirant les épisodes qui existent déjà dans la référence sans panne (mêmes instants,
  mêmes rovers), il reste, **dans un passage sur huit** (30 octobre, 16 h), des fausses fixations dues à la
  panne : pour le premier rover, **deux épisodes sur PALI (28 époques : 12 s à 29 cm, puis 22 s à 16 cm)**,
  dix minutes après que la base a été écartée ; pour le second rover, un épisode de 230 époques au même
  moment (45 cm). Ce n'est pas la base fausse qui trompe le rover (elle est déjà écartée) : c'est le réseau
  **privé d'AGDE** qui sert moins bien PALI, alors en bord de réseau. Le même épisode apparaît d'ailleurs
  avec la base simplement muette (second rover, 73 époques).
- La dérive en hauteur reste vue trop tard (sujet E), sans fausse fixation de plus pour le VBS+ sur ces
  passages.
- Le « signal faux » (une seule phase d'un seul satellite d'AGDE qui glisse) laisse des fausses fixations au
  VBS+ pour les deux rovers (6 et 12 épisodes, 10 à 20 cm en hauteur, sur PALI et SET1 surtout) : autant que
  la base seule pour le premier rover, plus pour le second.

**Critère A2 : non tenu, de peu.** Zéro fausse fixation sur 7 passages sur 8 ; 28 époques (premier rover)
sur le huitième, après l'écartement de la base, pour le saut comme pour la dérive en plan.

### 3.8 Critères du sujet A

| Critère | Énoncé | Résultat |
|---|---|---|
| **A1** | Par tranche, sans panne, le VBS+ a au plus autant de fausses fixations que le VRS | **Non tenu.** En époques : tenu sur 6 tranches sur 9, non tenu de 15 à 20 km (30 contre 0), de 30 à 40 km (113 contre 98) et de 40 à 50 km (274 contre 252). En épisodes : non tenu aussi de 20 à 30 km (58 contre 36, écart établi). Rovers à deux constellations seuls : non tenu (12 épisodes contre 9) |
| **A2** | Zéro fausse fixation du VBS+ sur le saut et la dérive en plan injectés | **Non tenu, de peu** : zéro sur 7 passages sur 8 ; 28 époques (2 épisodes sur PALI) sur le huitième, dues au réseau privé de la base écartée (§ 3.7). Base seule et VRS : 6 500 à 17 600 époques fausses |
| **A3** | Taux d'époques fixées du VBS+ au moins égal à celui du VRS, toutes tranches, sans panne | **Non tenu tel qu'écrit** (31,5 % contre 33,8 %), parce que le VBS+ ne sert pas en phase au-delà de 50 km. **Tenu jusqu'à 50 km** (36,8 % contre 36,0 %) |

## 4. Sujet B : les deux rovers d'évaluation sur les mêmes passages

### 4.1 Le second rover sur le Languedoc

| Tranche (km) | Base seule | VRS | VBS+ | Fausses, base seule | Fausses, VRS | Fausses, VBS+ |
|---|---:|---:|---:|---:|---:|---:|
| 0–5 | 99,2 % | 99,1 % | 98,2 % | 19 (2 épisodes) | 19 (2) | 0 |
| 5–10 | 29,2 % | 30,2 % | 30,4 % | 1 (1) | 1 986 (17) | 1 345 (11) |
| 10–15 | 88,0 % | 88,0 % | 87,8 % | 0 | 0 | 0 |
| 15–20 | 60,3 % | 86,1 % | 86,8 % | 0 | 1 (1) | 0 |
| 20–30 | 19,2 % | 21,5 % | 49,3 % | 17 (5) | 17 (5) | 11 667 (94) |
| 30–40 | 21,9 % | 32,2 % | 43,9 % | 0 | 1 709 (24) | 3 231 (51) |
| 40–50 | 2,0 % | 2,0 % | 3,2 % | 0 | 0 | 82 (6) |
| 50–100 | 0,8 % | 0,8 % | 0 % | 1 (1) | 1 (1) | 0 |
| **jusqu'à 50** | 27,7 % | 31,5 % | **45,3 %** | 37 (8) | 3 732 (49) | **16 325 (162)** |
| **toutes** | 23,9 % | 27,1 % | **38,8 %** | 38 (9) | 3 733 (50) | **16 325 (162)** |

Le second rover n'a pas le même caractère que le premier : il fixe très bien de près (99 % à moins de 5 km,
88 % à 10–15 km), fixe peu en base seule au-delà de 20 km et s'y trompe très rarement (9 épisodes en 840
heures-rover), et **profite beaucoup plus d'une station virtuelle** : avec le VBS+ il passe de 19 % à 49 %
d'époques fixées entre 20 et 30 km. Mais il **croit la station virtuelle sur parole** (il la traite comme une
base toute proche, ionosphère presque nulle) : quand la correction du VBS+ est moins bonne, il fixe faux là
où le premier rover, plus lent, ne fixe pas.

### 4.2 Les deux rovers s'accordent-ils ?

| Question | Premier rover | Second rover | Accord |
|---|---|---|---|
| Classement des voies par époques fixées, Languedoc, toutes distances | VRS 33,8 % ≈ base 32,9 % > VBS+ 31,5 % | VBS+ 38,8 % > VRS 27,1 % > base 23,9 % | **non** |
| …jusqu'à 50 km | VBS+ 36,8 % ≈ VRS 36,0 % ≈ base 34,9 % (à moins de 2 points : égales) | VBS+ 45,3 % > VRS 31,5 % > base 27,7 % | même tête, écarts très différents |
| …Alsace, 18 novembre | VRS 19,7 % > VBS+ 17,3 % > base 14,2 % | VRS 28,8 % > VBS+ 26,2 % > base 19,6 % | **oui** |
| Épisodes de fausse fixation, VBS+ moins VRS, Languedoc jusqu'à 50 km | +26 (84 contre 58) | +113 (162 contre 49) | **oui sur le signe** |
| …toutes distances | −4 (84 contre 88) | +112 (162 contre 50) | **non** (le VBS+ ne sert pas au-delà de 50 km, où seul le premier rover se trompe) |
| Épisodes, VBS+ moins base seule, Languedoc jusqu'à 50 km | +29 (84 contre 55) | +154 (162 contre 8) | **oui sur le signe** |
| …Alsace, 18 novembre | +6 (40 contre 34) ; VBS+ moins VRS : +3 | +46 (51 contre 5) ; VBS+ moins VRS : +28 | **oui sur le signe** |
| Stations où le VBS+ se trompe seul | SAFQ, SAFF, FLRC, PAYR (35 épisodes sur 50) | SAFQ, SAFF, FLRC, PAYR (94 sur 126) | **oui** |
| Fausses fixations du VBS+ en époques, contre le VRS | moins (2 964 contre 4 027) | plus (16 325 contre 3 733) | **non** |

Ce qui est robuste (les deux rovers le disent) : **jusqu'à 50 km, le VBS+ a plus d'épisodes de fausse
fixation que le VRS et que la base seule**, et ces épisodes en plus sont aux mêmes endroits. Ce qui dépend
du rover : combien le VBS+ fait gagner en époques fixées (de rien à +14 points), et si le bilan en époques
fausses est favorable. La conclusion de la mission précédente « le VBS+ a moins de fausses fixations que le
VRS » ne valait donc que pour le premier rover et en comptant les époques : comptée en épisodes, ou jugée
par un rover qui fixe plus volontiers, elle s'inverse.

### 4.3 Le plafond du second rover

Sur les lignes de base de moins de 2 km, en base seule :

| Ligne de base | Premier rover | Second rover |
|---|---:|---:|
| MTP2 → MNTP, 0,9 km (GPS seul), 30 heures | 33,2 %, aucune fausse fixation | 99,1 %, 19 époques fausses en 2 épisodes (5 à 7 cm) |
| AGDE → AGDS, 1,9 km (deux constellations), 30 heures | 52,4 %, aucune | 99,3 %, aucune |
| Pour mémoire, Alsace (jeu de mise au point) : EOST → INSA 0,3 km et ETOI 1,1 km | 51,5 % | 99,3 %, aucune |

Le plafond du second rover est de **99 %**, contre 33 à 77 % pour le premier : le plafond bas constaté à la
mission précédente était bien une limite du premier rover d'évaluation, pas des données ni du service.

### 4.4 Critères du sujet B

| Critère | Énoncé | Résultat |
|---|---|---|
| **B1** | Même classement des voies par époques fixées pour les deux rovers | **Non tenu** sur le Languedoc (le second rover met le VBS+ nettement devant, le premier le met à égalité ou derrière) ; tenu sur l'Alsace du 18 novembre |
| **B2** | Même signe de « VBS+ moins VRS » et de « VBS+ moins base seule » en fausses fixations | **Tenu en épisodes jusqu'à 50 km** (le VBS+ en a plus, pour les deux rovers, dans les deux réseaux) ; non tenu en époques ni sur toutes les distances |
| **B3** | Plafond du second rover : au moins 95 % d'époques fixées à moins de 2 km en base seule, sans fausse fixation | Taux **tenu** (99,1 % et 99,3 %) ; « sans fausse fixation » **non tenu** : 2 épisodes (19 époques, 5 à 7 cm) sur MNTP, GPS seul |

## 5. Sujet G : budget statistique

### 5.1 Ce que le banc peut établir

Les fausses fixations sont rares et groupées : tout est compté en **épisodes**, et les intervalles sont
tirés **par jour** (10 000 tirages, graine 20261123). Sur le Languedoc, premier rover :

| VBS+ contre VRS | Valeur |
|---|---|
| Épisodes par jour, VBS+ | 18, 11, 17, 21, 17 (moyenne 16,8 ; dispersion 0,8 fois celle d'un tirage au hasard) |
| Épisodes par jour, VRS | 9, 9, 14, 20, 36 (moyenne 17,6 ; dispersion **7,2 fois** celle d'un tirage au hasard) |
| Écart par jour (VBS+ moins VRS) | +9, +2, +3, +1, −19 (moyenne −0,8 ; écart-type 10,6) |
| **Jours nécessaires pour confirmer un écart de 20 %** (3,5 épisodes par jour), confiance 95 %, puissance 80 %, jours appariés | **72 jours** (157 sans appariement) |
| Plus petit écart que cinq jours permettent d'établir | 13 épisodes par jour, soit **76 %** du nombre du VRS |

Même calcul pour le second rover : écart par jour +35, +21, +19, +8, +29 (moyenne +22,4, écart-type 10,3) ;
l'écart observé (VBS+ trois fois plus d'épisodes que le VRS) est établi avec cinq jours, mais un écart de
20 % demanderait 208 jours.

### 5.2 Ce que les données permettent de conclure, et ce qu'elles ne permettent pas

- **Elles permettent** : de dire que le VBS+ ne sert pas au-delà de 50 km et y évite des fausses fixations
  (établi) ; qu'entre 20 et 30 km il a plus d'épisodes que le VRS pour les deux rovers (établi) ; que le
  second rover fixe bien plus avec le VBS+ et s'y trompe bien plus (établi) ; que les écarts d'époques
  fixées de quelques points entre voies sont réels ou non, tranche par tranche (intervalles du § 3.2).
- **Elles ne permettent pas** : de classer le VBS+ et le VRS en fausses fixations pour le premier rover,
  toutes tranches réunies (écart −0,5 épisode par 100 heures-rover, intervalle −6,2 à +3,7) ; ni de
  confirmer ou d'écarter un écart de 20 %. Un seul jour pèse lourd : le 17 novembre, le VRS a 36 épisodes
  (dont 12 au-delà de 50 km), soit plus que les trois jours calmes réunis (32).
- **La mission précédente** concluait sur un ou deux jours par saison et en époques : avec ce qu'on mesure
  ici, ses écarts de fausses fixations entre voies (par exemple 1 119 contre 1 650 époques) n'étaient pas
  établis. Ils restent des constats, pas des preuves.
- Pour trancher à 20 % près, il faut de l'ordre de **deux à trois mois de jours rejoués** sur un réseau, ou
  plusieurs réseaux en parallèle. Le banc sait le faire (une journée de 72 passages se rejoue en un quart
  d'heure sur ce poste) ; ce sont les données à 1 s qu'il faut télécharger.

## 6. Sujet C : la cause du biais de hauteur d'une dizaine de centimètres

### 6.1 Ce que c'est, mesuré de nouveau

Les trois cas d'étude du protocole ont été rejoués avec la sonde (l'erreur de la correction vue par un rover
dont la position est connue, satellite par satellite) et les deux rovers d'évaluation.

| Cas (Alsace, 14 novembre) | Voie | Premier rover | Second rover, mêmes corrections |
|---|---|---|---|
| STJ9, 08 h | VBS+, après une fausse alerte de la veille sur la base voisine | fixé à **−9,4 cm** en hauteur pendant 4 minutes (182 époques), plan juste, 15 satellites | aucun épisode |
| ENTZ, 22 h, sauts de cycle semés | VBS+ | **+8,2 cm** pendant 7 minutes (281 époques), plan juste, 14 satellites | aucun épisode |
| EOST, 22 h, sauts de cycle semés | VBS+ | **+9,6 cm** pendant 3 minutes (98 époques), plan juste | aucun épisode |
| TANZ, 00 h (contraste) | VRS et VBS+ | +31 cm et 15 cm en plan, 5 satellites : entiers faux | ne fixe pas (il lui faut six satellites) |

Première constatation : dans ces passages, **la voie « base seule » elle-même n'a pas ce biais** (aucun
épisode au-delà de 7 cm pour ces rovers). Il apparaît dans le VBS+ quand celui-ci se replie sur une autre
base que d'habitude (base voisine écartée à tort par la veille, ou sauts de cycle réparés), et **seulement
pour le premier rover** : le second rover, servi par exactement les mêmes corrections aux mêmes instants, ne
se trompe pas.

### 6.2 Mesure 1 : l'erreur de la correction, décomposée

Pendant chaque épisode, l'écart de phase de la correction (au vrai emplacement du rover) est séparé en part
dispersive (ionosphère, par la combinaison des deux fréquences) et part non dispersive (géométrie et
troposphère), puis la part non dispersive est ajustée sur une forme de troposphère (1 / sinus de
l'élévation) et sur une forme de hauteur (sinus de l'élévation). Outil : `reel/sonde-hauteur.py`.

| Fenêtre | Part non dispersive, par satellite | Ionosphère, par satellite | Troposphère seule (retard zénithal) | Forme de hauteur seule |
|---|---:|---:|---:|---:|
| STJ9, VBS+, pendant l'épisode | 11 mm | 25 mm | +9 mm | −21 mm |
| STJ9, VBS+, les 20 minutes d'avant | 16 mm | 20 mm | +1 mm | −4 mm |
| STJ9, base seule, pendant l'épisode | 10 mm | 14 mm | +2 mm | −8 mm |
| ENTZ, VBS+, pendant l'épisode | 14 mm | 21 mm | +5 mm | −20 mm |
| ENTZ, VBS+, la demi-heure d'avant | 12 mm | 22 mm | +4 mm | −13 mm |
| EOST, VBS+, pendant l'épisode | 13 mm | 19 mm | +2 mm | −8 mm |

Pendant les épisodes, la correction du VBS+ n'est fausse que de 1 à 1,5 cm par satellite en part non
dispersive, à peine plus qu'avant ; ce qui a la forme d'une hauteur vaut 1 à 2 cm, ce qui a la forme d'une
troposphère 2 à 9 mm au zénith. **Rien, dans la correction, ne vaut 10 cm de hauteur.** La part
ionosphérique est de 2 à 2,5 cm par satellite : la base qui sert est plus loin que d'habitude.

**Cause, par élimination et par le second rover : c'est le premier rover d'évaluation qui se trompe**, pas
la correction. Avec une correction un peu moins bonne (base plus lointaine, 2 cm d'ionosphère par
satellite), son filtre valide un jeu d'entiers qui laisse le plan juste et décale la hauteur d'une dizaine de
centimètres ; le second rover, sur les mêmes mesures, ne le fait pas. Ce n'est donc pas une signature de la
troposphère ni des antennes de ces stations, et ce n'est pas propre à l'Alsace : sur le Languedoc, la
majorité des fausses fixations a cette même forme (plan juste, hauteur de 10 à 16 cm ; § 3.3).

### 6.3 Mesure 2 : récepteurs, antennes, altitude

Pour chercher une signature par station, l'erreur moyenne en hauteur des époques fixées de la voie « base
seule » a été relevée pour 44 couples rover – base (16 passages d'Alsace et 48 du Languedoc, les deux
rovers ; outil `reel/hauteur-bilan.py`).

| | Premier rover (39 couples avec assez d'époques fixées) | Second rover (28 couples) |
|---|---|---|
| Erreur moyenne en hauteur, tous couples | +0,0 cm | −0,2 cm |
| Écart-type d'un couple à l'autre | 1,4 cm | 1,8 cm |
| Couples au-delà de 2,5 cm | 5 | 5 |
| **Pente avec l'écart d'altitude** (rover moins base) | **+0,16 cm par 100 m** (corrélation 0,46) | **−0,24 cm par 100 m** (corrélation −0,48) |
| Écart-type, altitude retirée | 1,2 cm | 1,6 cm |

- **Aucun couple n'a de biais moyen de 10 cm** : le plus grand vaut 3,8 cm. Le « biais de 10 cm » est fait
  d'épisodes, pas d'un décalage permanent.
- **L'altitude compte, et c'est le modèle de troposphère de chaque rover qui le montre** : les deux rovers
  ont une pente de signe opposé (ils n'ont pas le même modèle). Exemples : LACA, 693 m au-dessus de sa base
  à 29 km : +0,3 cm pour le premier rover, −3,8 cm pour le second ; AIGL (+859 m) : +1,2 et −3,0 cm ; MAKS
  (+870 m) : +3,7 cm pour le premier. Deux à quatre centimètres pour 700 à 900 m de dénivelé.
- **Pas de signature par modèle d'antenne** qu'on puisse isoler : tous les couples ont deux modèles
  différents, et une fois l'altitude retirée il reste 1,2 à 1,6 cm d'un couple à l'autre, sans famille qui
  se détache (les antennes sont déjà ramenées à une antenne nulle par le fichier de l'IGS).

Les modèles d'antenne, eux, font bien leur travail. Mesuré en les retirant (second rover, 27 couples) : la
hauteur moyenne d'un couple change de −4,5 à +9,0 cm (2,8 cm en médiane), avec une signature nette par modèle
(antennes GPPVC6050 : +4 à +6 cm ; TPSCR.G3 : −3 à −4,5 cm ; LEIAR25 : +9 cm), et l'écart-type d'un couple à
l'autre passe de 1,8 à 4,0 cm. Avec les modèles, cette signature a disparu.

### 6.4 Mesure 3 : troposphère modélisée ou estimée, et remèdes

Chaque remède est une option éteinte par défaut, mesurée sans toucher aux réglages gelés, avec la règle
« aucun passage pire » (aucun passage avec une fausse fixation de plus).

**Remède 1 : le rover estime la troposphère qui reste** (second rover, une inconnue de plus : le retard
zénithal entre les deux extrémités). Sur les 64 passages du § 6.3 :

| Second rover | Troposphère du modèle (gelé) | Troposphère estimée |
|---|---:|---:|
| Pente de la hauteur avec l'écart d'altitude | −0,24 cm par 100 m | +0,08 cm par 100 m |
| LACA (+693 m), AIGL (+859 m) : hauteur moyenne | −3,8 et −3,0 cm | −1,0 et −0,2 cm |
| Époques fixées, base seule / VRS / VBS+ | 27,4 % / 31,3 % / 41,3 % | 14,0 % / 19,0 % / 29,0 % |
| MTP2 → MNTP, 0,9 km : époques fixées | 99 % | 52 % |
| Fausses fixations, base seule / VRS / VBS+ | 245 / 1 362 / 3 135 | 1 640 / 1 797 / 4 017 |
| Passages avec plus de fausses fixations (base seule / VRS / VBS+) | – | 29 / 28 / 30 sur 64 |

Le biais lié à l'altitude disparaît, comme attendu : c'est bien la troposphère du modèle qui le crée. Mais
une inconnue de plus affaiblit le rover : il fixe moitié moins et se trompe plus, sur une trentaine de
passages. **Remède refusé par la règle.** Pour corriger 2 à 4 cm de hauteur en montagne, il vaut mieux un
meilleur modèle qu'une inconnue de plus.

**Remède 2 : le terme d'altitude de la troposphère du VBS+** (option `--altitude`, écrite et écartée à la
mission précédente : elle n'apportait rien en Alsace). Le Languedoc a des bases de 56 à 1 619 m et des rovers
jusqu'à 1 000 m plus bas que leur base : le VBS+ y extrapole la part non dispersive sans tenir compte de
l'altitude. Rejeu des 75 passages où le VBS+ a un épisode :

| VBS+, 75 passages concernés | Premier rover | Second rover |
|---|---:|---:|
| Fausses fixations, époques | 2 964 → **1 613** | 16 325 → **5 728** |
| Épisodes | 84 → **51** | 162 → **89** |
| …sur SAFQ, SAFF, FLRC et PAYR | 50 → 20 | 96 → 39 |
| Époques fixées | 27,8 % → 28,5 % | 39,4 % → 39,8 % |
| Passages avec moins de fausses fixations | 18 | 36 |
| Passages avec **plus** | **6** (17 → 229, 7 → 55, 3 → 36, 3 → 14, 173 → 178, 7 → 14) | **15** |

C'est **la cause principale des fausses fixations propres au VBS+ sur ce réseau** : le terme d'altitude en
retire 40 % des épisodes pour le premier rover et 45 % pour le second, aux stations désignées au § 3.3, sans
perte d'époques fixées. Mais il **ne passe pas la règle** : six passages (quinze pour le second rover) ont
des fausses fixations de plus, et sur le jeu de mise au point (Alsace, 14 novembre, 47 passages, mesuré à la
mission précédente) il donnait 407 → 396 avec deux passages pires, dont le rover de montagne MAKS.
**Proposition pour le propriétaire**, pas un changement : le gain est net en relief marqué, le terme est à
reprendre (les passages pires montrent qu'il corrige trop dans certains cas) avant de l'allumer.

**Remède 3 : au bord du réseau, ne plus extrapoler** (option `--sans-bord-plan` : la base la plus proche
seule). Mêmes 75 passages :

| VBS+, 75 passages concernés | Premier rover | Second rover |
|---|---:|---:|
| Fausses fixations, époques | 2 964 → 3 160 | 16 325 → **3 044** |
| Épisodes | 84 → **54** | 162 → **39** |
| Époques fixées | 27,8 % → 28,0 % | 39,4 % → **25,0 %** |
| Passages avec moins de fausses fixations | 20 | 41 |
| Passages avec **plus** | **12** (dont 0 → 101, 108 → 428, 47 → 267) | 1 (3 → 5) |

Pour le second rover, c'est presque le remède parfait en fausses fixations (quatre fois moins d'épisodes, un
seul passage un peu pire), mais il perd alors ce que le VBS+ lui apportait au bord (14 points d'époques
fixées). Pour le premier rover, retirer l'extrapolation fait retomber le VBS+ sur la base seule lointaine,
où ce rover se trompe aussi : moins d'épisodes, mais plus d'époques fausses et douze passages pires.
**Refusé par la règle** ; l'arbitrage dépend du rover servi, donc il appartient au propriétaire.

### 6.5 Conclusion du sujet C

- Le « biais de hauteur de 10 cm » de la mission précédente n'est **pas** un défaut de la correction : c'est
  le premier rover d'évaluation qui valide un jeu d'entiers à la hauteur fausse quand la correction se
  dégrade un peu (§ 6.1, § 6.2). Le second rover ne le fait pas dans ces cas.
- Il existe par ailleurs un **vrai** effet de hauteur, plus petit et systématique : 2 à 4 cm pour 700 à 900 m
  de dénivelé, dû au modèle de troposphère du rover (§ 6.3).
- Et sur un réseau en relief, le VBS+ lui-même crée des erreurs de hauteur de 10 à 16 cm **au bord du
  réseau**, parce qu'il y extrapole sans tenir compte de l'altitude : c'est la cause principale de ses
  fausses fixations sur le Languedoc, et le terme d'altitude en retire 40 à 45 % sur les 75 passages où le
  VBS+ avait un épisode (§ 6.4). Aucun des trois remèdes ne passe la règle « aucun passage pire » : ce sont
  trois propositions. Le terme d'altitude a ensuite été mesuré sur tous les passages : § 6.6.


### 6.6 Le terme d'altitude sur tous les passages (amendement H)

Décision du propriétaire du 24/11/2026 : mesurer le terme d'altitude avec un critère écrit d'avance, y
compris sur les passages qui empirent, sans changer de réglage livré. L'amendement `protocole-2-H.md` a été
commité seul avant la mesure. L'option `--altitude` est jouée telle qu'elle est, sur les 360 passages du
Languedoc et les passages de l'Alsace du 18 novembre, pour les deux rovers d'évaluation.

**Contrôle fait d'abord** : le binaire final, sans l'option, a rejoué 60 passages du Languedoc et 12
d'Alsace ; tous ses compteurs (quatre voies, deux rovers) sont égaux à ceux de la référence. La référence du
sujet A est donc gardée. En Alsace, 70 passages sur 72 sont comparés : les deux autres n'ont pas de mesures
pour un de leurs rovers (FOUG), ni dans la référence ni ici.

Chiffres bruts, VBS+, sans l'option → avec l'option :

| | Premier rover | Second rover |
|---|---:|---:|
| **Languedoc, 360 passages** : épisodes de fausse fixation | 84 → 58 (−31 %) | 162 → 103 (−36 %) |
| …intervalle à 95 % de l'écart d'épisodes (bootstrap sur les 5 jours) | −44 à −6 | −87 à −28 |
| …époques de fausse fixation | 2 964 → 1 814 | 16 325 → 7 984 |
| …époques fixées | 31,5 % → 32,2 % (+0,6 point) | 38,8 % → 39,1 % (+0,3 point) |
| …passages qui empirent | 11 sur 360 (3,1 %) | 24 sur 360 (6,7 %) |
| …passages qui s'améliorent | 18 | 36 |
| …époques fausses ajoutées dans les passages qui empirent | 517 | 3 663 |
| …époques fausses retirées dans les passages qui s'améliorent | 1 667 | 12 004 |
| …passages sans fausse fixation avant, qui en ont avec l'option | 5 sur 312 | 10 sur 301 |
| …pire aggravation d'un passage | 17 → 229 époques | 0 → 1 270 époques |
| **Alsace du 18 novembre, 70 passages** : épisodes | 40 → 41 | 51 → 53 |
| …époques de fausse fixation | 1 249 → 1 494 | 3 516 → 4 814 |
| …époques fixées | 17,2 % → 16,9 % | 26,2 % → 26,2 % |
| …passages qui empirent | 9 sur 70 (12,9 %) | 11 sur 70 (15,7 %) |
| …passages qui s'améliorent | 1 | 3 |
| …pire aggravation d'un passage | 0 → 175 époques | 0 → 917 époques |

Épisodes par tranche de distance à la base la plus proche (Languedoc ; intervalle à 95 % de l'écart, bootstrap
sur les jours, graine 20261123) :

| Tranche | Premier rover | Second rover |
|---|---|---|
| 5–10 km | 2 → 2 | 11 → 12 [0 ; +3] |
| 15–20 km | 1 → 0 [−3 ; 0] | 0 → 2 [0 ; +4] |
| 20–30 km | 58 → 31 [−40 ; −10] | 94 → 40 [−67 ; −38] |
| 30–40 km | 12 → 12 [−9 ; +9] | 51 → 42 [−32 ; +10] |
| 40–50 km | 10 → 12 [0 ; +6] | 6 → 7 [−3 ; +6] |

Critères écrits d'avance :

| Critère | Premier rover | Second rover |
|---|---|---|
| **H1** au moins 30 % d'épisodes en moins (Languedoc) | **oui** (−31 %) | **oui** (−36 %) |
| **H2** aucun passage avec plus d'époques fausses | **non** (11 dans le Languedoc, 9 en Alsace) | **non** (24 et 11) |
| **H3** au plus 5 % de passages qui empirent (Languedoc) | **oui** (3,1 %) | **non** (6,7 %) |
| **H4** époques ajoutées ≤ un quart des époques retirées (Languedoc) | **non** (0,31) | **non** (0,31) |
| **H5** pas plus de 0,5 point d'époques fixées en moins | **oui** (+0,6) | **oui** (+0,3) |
| **H6** Alsace : pas plus d'épisodes, au plus 5 % de passages qui empirent | **non** (41 contre 40 ; 12,9 %) | **non** (53 contre 51 ; 15,7 %) |

**Verdict, selon la règle écrite d'avance : « à reprendre ».** Aucun des deux rovers ne tient H1, H3, H4, H5
et H6 ensemble. H2, la règle de la mission (« aucun passage pire »), n'est pas tenue. L'option reste éteinte.

Ce que la mesure apprend :

- **Le gain est réel mais étroit** : il est tout entier dans la tranche de 20 à 30 km (58 → 31 et 94 → 40
  épisodes, intervalles qui excluent zéro). Ailleurs, rien d'établi.
- **Le choix des 75 passages du § 6.4 flattait le remède**, comme l'amendement le craignait : sur ces
  passages le rapport des époques ajoutées aux époques retirées était de 0,19 ; sur les 360 il est de 0,31,
  parce que des passages sans aucune fausse fixation en reçoivent (5 pour un rover, 10 pour l'autre).
- **Les passages qui empirent se ressemblent** : ce sont surtout les passages où une base d'altitude est
  retirée du réseau et servie comme un rover (AIGL, à 1 619 m : 3 des 11 passages pires du premier rover, 8
  des 24 du second ; STMR), et le passage `gps-est`. Cela suggère que le terme corrige l'extrapolation
  vers le bas du réseau et la fausse vers une station haute ; ce n'est pas démontré.
- **Sur un réseau sans relief, il nuit** : en Alsace, 9 et 11 passages empirent pour 1 et 3 qui s'améliorent.
  Un terme d'altitude devrait peu changer là où il y a peu de dénivelé ; qu'il ajoute des fausses fixations
  suggère qu'il est mal estimé (son coefficient est tiré de bases presque à la même altitude), pas seulement
  mal appliqué. À vérifier avant de le reprendre.
- Non fait : la liste des passages qui empirent n'a pas été croisée avec le régime du VBS+ (dans un
  triangle, au bord), que l'amendement demandait de rapporter sans critère.

Listes complètes des passages qui empirent (époques fausses avant → après), premier rover, Languedoc :
`2026-10-27-h08-gps-est` 17 → 229 ; `2026-11-16-h00-jk-AIGL` 0 → 81 ; `2026-10-31-h00-jk-AIGL` 0 → 61 ;
`2026-11-16-h20-jk-AIGL` 0 → 53 ; `2026-10-27-h20-jk-STMR` 7 → 55 ; `2026-10-31-h16-gps-est` 3 → 36 ;
`2026-11-17-h12-jk-HOLA` 3 → 14 ; `2026-11-17-h16-jk-PARD` 7 → 14 ; `2026-10-27-h04-jk-STMR` 0 → 5 ;
`2026-11-17-h16-gps-est` 173 → 178 ; `2026-11-16-h20-gps-ouest` 0 → 1. Second rover, Languedoc, les dix
pires : `2026-10-27-h04-jk-STMR` 0 → 1 270 ; `2026-10-27-h08-gps-est` 94 → 715 ; `2026-11-16-h00-jk-AIGL`
0 → 445 ; `2026-10-30-h08-jk-AIGL` 273 → 650 ; `2026-10-27-h08-jk-AIGL` 0 → 260 ; `2026-10-31-h00-jk-AIGL`
0 → 176 ; `2026-10-27-h12-gal-cote` 4 → 161 ; `2026-10-27-h20-jk-STMR` 17 → 134 ; `2026-10-31-h20-jk-AIGL`
214 → 275 ; `2026-11-17-h12-jk-AIGL` 0 → 46 (les quatorze autres ajoutent de 1 à 28 époques). Alsace, premier
rover : `h00-jk-RIXH` 0 → 175 ; `h12-jk-RIXH` 18 → 48 ; `h16-jk-BAL2` 13 → 29 ; `h16-jk-AUBU` 12 → 21 ;
`h08-gps-nord` 181 → 188 ; `h04-gal-sud` 13 → 19 ; trois autres à une époque près. Alsace, second rover :
`h00-jk-RIXH` 0 → 917 ; `h12-jk-RIXH` 127 → 273 ; `h08-gps-nord` 541 → 658 ; `h16-gps-nord` 681 → 763 ;
`h04-jk-AUBU` 236 → 285 ; `h12-gal-nord` 211 → 247 ; `h20-jk-AUBU` 1 → 19 ; quatre autres de 1 à 3 époques.


## 7. Sujet D : une veille à seuils adaptatifs

### 7.1 Ce qui a été construit

*Note du 04/12/2026 : cette veille adaptative a été mise au point avec le filtre de la veille à 6 mm, qui est
toujours le filtre livré (un filtre à 12 mm a été essayé du 29/11 au 04/12/2026, puis refusé par le
propriétaire). Elle reste éteinte par défaut.*

Un détecteur de base déplacée dont le seuil suit le bruit mesuré de chaque base (`src/vp_adapt.c`), éteint
par défaut. Par base : le mouvement commun du réseau est retiré (médiane des autres bases : une vraie panne
ne touche qu'une base) ; le niveau et le bruit de la série sont mesurés sur une fenêtre glissante (médiane
et médiane des écarts absolus) ; l'écart au niveau est compté en écarts-types de la base ; ce qui dépasse une
marge s'accumule dans le temps (somme cumulée) et la base est signalée quand le cumul passe un seuil ; une
base signalée revient d'elle-même quand elle est revenue à son niveau.

### 7.2 Ce que la mise au point sur l'Alsace a appris (14 novembre, jeu de mise au point)

1. **Le déplacement que la veille calcule déjà ne convient pas.** Sur une base immobile il erre de 1 à 2 cm
   d'une heure à l'autre (ambiguïtés flottantes) et un mouvement réel se partage mal entre deux bases
   voisines. Avec lui, le détecteur garde une fausse alerte par base et par jour même avec une marge de six
   écarts-types. C'est la raison de fond des fausses alertes de la veille livrée : son seuil de 2,5 cm est
   dans le bruit de ce signal.
2. **Le réseau à ambiguïtés fixées donne un bien meilleur signal en plan.** Le module écrit pour le sujet E
   (`src/vp_commune.c`) lit à chaque époque le déplacement de chaque base sur les ambiguïtés fixées du cœur
   réseau, avec une seule troposphère pour tout le réseau. Mesuré sur 56 séries d'une journée : bruit de 5 mm
   sur 10 secondes ; niveau stable d'une heure à l'autre à 7 mm (médiane) et 16 mm (95 %) pour une base
   ordinaire, 28 mm (95 %) pour la pire. Une dérive de 2 cm/h et un saut de 3 cm injectés dans des mesures
   réelles y sont lus à 2 mm près.
3. **Ce signal ne voit pas bien un saut** (le cœur réseau refait ses entiers sur un saut), et la veille
   livrée le voit très bien. D'où deux chemins : le saut reste jugé par la veille livrée à l'époque même ;
   la dérive est jugée par le détecteur, sur des moyennes de cinq minutes.
4. **Compromis mesuré**, sur 43 jours-base sans panne et 20 dérives de 2 cm/h tirées au sort :

   | Marge (écarts-types) | Fausses alertes par base et par jour | Dérive vue | …avant 4 cm | …avant 5 cm |
   |---:|---:|---:|---:|---:|
   | 4 | 0,53 | 90 % | 90 % | 90 % |
   | 5 | 0,28 | 90 % | 75 % | 90 % |
   | **6 (gelé)** | **0,05** | 75 % | 65 % | 75 % |

   Avec ce signal, on ne peut pas avoir à la fois moins d'une fausse alerte par base tous les dix jours et la
   dérive vue avant 4 cm neuf fois sur dix : le niveau d'une base immobile bouge lui-même de 1,5 à 3 cm. Le
   réglage gelé privilégie les fausses alertes (c'est le défaut n° 1 constaté sur le réel) ; il est dit dans
   l'amendement, avant l'épreuve, que le critère D3 ne sera sans doute pas tenu.

Réglages gelés (`protocole-2-D.md`) : moyennes de 300 s, fenêtre de 6 h arrêtée 1 h avant l'instant jugé,
jugement après 3 h, marge de 6, cumul de 600, retour après 30 minutes ; garde absolue de 5 cm en plan et
9 cm en hauteur laissée à la veille pour une base dont le bruit est mesuré.

### 7.3 Épreuve, réglages gelés, sans retouche

Fausses alertes : journées entières sans panne, veille seule, huit réseaux de sept bases par région (chaque
base retirée à son tour) : 8 journées-réseau pour l'Alsace du 18 novembre, 40 pour le Languedoc. Pannes :
100 sauts de 5 cm et 100 dérives de 2 cm/h par région, tirés au sort (graines 2311 pour l'Alsace, 2312 pour
le Languedoc : jour, réseau, base, instant, direction ; `reel/pannes-tirees.py`). Les sauts sont jugés par le
chemin des sauts (la veille livrée, sur 40 minutes autour du saut), les dérives par le détecteur adaptatif
(fenêtres de six heures).

| Critère | Alsace, 18 novembre | Languedoc, cinq jours | Tenu ? |
|---|---|---|---|
| **D1** : au plus 0,1 fausse alerte par base et par jour | **0,043** (2 en 46 jours-base ; borne haute à 95 % : 0,14) | **0,155** (37 en 239 jours-base ; borne haute 0,20) | Alsace : **oui** ; Languedoc : **non** |
| **D2** : saut de 5 cm écarté en moins de 60 s dans 95 % des cas | 79 % (à l'époque même ; les 21 autres jamais en dix minutes) | 95 % (à l'époque même) | Alsace : **non** ; Languedoc : **oui** |
| **D3** : dérive de 2 cm/h écartée avant 4 cm dans 90 % des cas | 39 % (vue dans 50 % des cas ; médiane 3,4 cm) | 76 % (vue dans 83 % ; médiane 2,7 cm) | **non**, dans les deux régions (annoncé à l'amendement) |
| **D4** : aucun passage avec une fausse fixation de plus qu'avec la veille livrée | 3 passages sur 48 avec plus, 0 avec moins (§ 7.4) | 2 passages sur 240 avec plus, 1 avec moins (§ 7.4) | **non**, dans les deux régions ; la moitié « pannes de 17 cm et 6 cm » : 388 époques fausses contre 302 avec la veille livrée, critère « zéro » non tenu (§ 7.4) |

Pour comparaison, la veille livrée sur les mêmes réseaux, sans panne : **5,0 fausses alertes par base et par
jour en Alsace** (98 bases écartées à tort en 100 fenêtres de 40 minutes) et **0,26 dans le Languedoc** (5 en
100 fenêtres).

Ce que cela dit.

- **En Alsace, le détecteur adaptatif divise les fausses alertes par cent** (5,0 → 0,043 par base et par
  jour) sur un jour qu'il n'avait jamais vu. C'est le résultat utile du sujet D.
- **Dans le Languedoc, il n'apporte presque rien** (0,26 → 0,155) : la veille livrée y fait déjà peu de
  fausses alertes, et celles du détecteur viennent de deux bases du pourtour, BANN (16 sur 37) et AIGL (12),
  la plus éloignée et la plus haute (1 619 m), dont le déplacement lu par le réseau est moins stable. Le
  seuil suit bien le bruit de chaque base, mais un réglage fait sur un seul réseau ne se transporte pas tel
  quel : le taux visé n'est pas tenu ailleurs.
- **La cible d'une fausse alerte par base et par mois n'est pas atteinte** (0,033 par jour) : 0,043 en Alsace
  est proche, mais l'intervalle va jusqu'à 0,14 ; il faudrait des semaines de données pour le dire.
- **La dérive lente reste mal vue** : le niveau d'une base immobile bouge lui-même de 1,5 à 3 cm (§ 7.2),
  donc 2 cm/h n'est vue qu'après 2,7 à 3,4 cm, et pas toujours.
- **Le saut de 5 cm** est vu à l'époque même par la veille livrée, ou pas du tout dans les dix minutes qui
  suivent : 21 % des sauts d'Alsace et 5 % de ceux du Languedoc ne sont pas écartés (la raison n'a pas été
  cherchée). Le détecteur adaptatif ne rattrape pas ces cas (§ 7.2, point 3).

### 7.4 Critère D4 : fausses fixations du VBS+ avec cette veille

Les passages du sujet A (quatre fenêtres par jour : 04, 08, 12 et 16 h) rejoués deux fois avec **trois heures
de chauffe** : une fois avec la veille livrée, une fois avec la veille adaptative (réglages gelés, garde de
5 cm en plan et 9 cm en hauteur). Premier rover d'évaluation seulement (le second n'a pas été rejoué ici).
Languedoc : 240 passages sur cinq jours, 560 heures-rover. Alsace du 18 novembre : 48 passages, 120
heures-rover. Sans panne injectée.

| VBS+, premier rover | Languedoc, veille livrée | Languedoc, veille adaptative | Alsace, veille livrée | Alsace, veille adaptative |
|---|---:|---:|---:|---:|
| Époques fixées | 26,6 % | 27,1 % | 8,5 % | 10,6 % |
| Époques de fausse fixation | 2 112 | 2 147 | 387 | 611 |
| …en part des époques fixées | 0,39 % | 0,39 % | 1,05 % | 1,34 % |
| Épisodes de fausse fixation | 45 | 46 | 15 | 16 |
| Passages avec plus de fausses fixations qu'avec la veille livrée | – | **2** | – | **3** |
| Passages avec moins | – | 1 | – | 0 |
| Bases écartées pendant l'heure notée | 29 | 11, plus 7 signalées par le détecteur | 28 | 7, plus 0 |
| Bases revenues pendant l'heure notée | 24 | 114 | 28 | 106 |

Écart « adaptative moins livrée » dans le Languedoc, intervalle à 95 % par bootstrap sur les cinq jours :
époques fixées **+0,5 point** (de +0,2 à +0,8) ; époques fausses +35 (de −31 à +132) ; épisodes +1 (de −2 à
+4). L'Alsace n'a qu'un jour : pas d'intervalle.

Les passages qui changent :

| Passage | Fausses fixations, livrée → adaptative | Ce qui s'est passé |
|---|---:|---|
| Languedoc, 27 octobre, 04 h, rovers GPS du nord | 0 → 2 | un épisode de 2 époques, 10,5 cm en hauteur |
| Languedoc, 30 octobre, 12 h, rovers GPS de l'ouest | 0 → 44 | la veille livrée écarte une base pour 4,5 cm de dérive en hauteur ; la veille adaptative la garde (sa garde est à 9 cm) ; quatre minutes plus tard, un rover fixe à 12 cm en hauteur pendant 44 époques |
| Languedoc, 31 octobre, 04 h, rovers GPS de l'ouest | 11 → 0 | une base écartée à tort revient plus tôt : l'épisode disparaît |
| Alsace, 04 h, rover AUBU | 0 → 7 | un épisode, 12 cm en hauteur |
| Alsace, 08 h, rovers GPS du sud | 5 → 115 | deux bases écartées pendant la chauffe reviennent en cours d'heure ; le VBS+ sert alors plus de rovers par le réseau, et trois épisodes à 12–14 cm en hauteur apparaissent |
| Alsace, 16 h, rovers GPS du nord | 37 → 144 | même mécanisme : un épisode de 108 époques à 12 cm en hauteur en fin d'heure |

**Le critère D4 n'est pas tenu**, ni dans le Languedoc (2 passages avec plus de fausses fixations) ni en
Alsace (3 passages). Ce que cela dit :

- La veille adaptative fait ce qu'on lui demande : elle écarte moins de bases à tort et les rend plus vite
  (quatre fois plus de retours dans l'heure). Le VBS+ sert donc davantage par le réseau et fixe un peu plus.
- Mais **servir plus, c'est aussi tromper plus** le premier rover : tous les épisodes en plus sont des
  hauteurs fausses de 10 à 14 cm sur des rovers à une seule constellation, la signature du sujet C (§ 6). En
  Alsace, la part de fausses fixations parmi les époques fixées monte de 1,05 à 1,34 % ; dans le Languedoc
  elle ne bouge pas (0,39 %), et l'écart en époques fausses n'y est pas distinguable de zéro.
- Dans un cas (30 octobre, 12 h), la veille livrée avait écarté une base pour une dérive de 4,5 cm en
  hauteur et cela protégeait le rover : la garde de 9 cm en hauteur de la veille adaptative est plus lâche.

**Seconde moitié du critère : zéro fausse fixation sur les sauts de 17 cm et les dérives de 6 cm.**
Un premier lancement n'avait pas injecté les pannes (avec la lecture au fil de l'eau, le banc ignorait sans
message la panne d'un scénario nommé) ; ces rejeux ont été écartés et le banc refuse maintenant cette demande
avec un message clair (essai `un_derangement_impossible_par_tranches_est_refuse_avec_sa_raison`). Le rejeu
a été refait avec la panne posée par le temps (`--panne`), selon la précision du 24/11 de l'amendement D,
après avoir vérifié sur un passage déjà joué que les deux façons de poser la panne rendent **les mêmes
compteurs** pour les quatre voies (saut et dérive). Seize passages par veille : base AGDE en panne ; rovers
SET1, AGDS, PALI ; 30 octobre et 17 novembre ; trois heures de chauffe ; premier rover d'évaluation. Chiffres
bruts (10 800 époques-rover par passage) :

| Passage | Panne | Base écartée à (veille livrée) | Base écartée à (veille adaptative) | VBS+ fixées, livrée | VBS+ fixées, adaptative | VBS+ fausses, livrée | VBS+ fausses, adaptative | Base seule, fausses | VRS, fausses |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 30 oct., 04 h | saut | 1 200 s | 1 200 s | 4 389 | 4 389 | 0 | 0 | 282 | 252 |
| 30 oct., 04 h | dérive | 1 173 s | 1 500 s | 4 355 | 4 532 | 0 | 0 | 3 013 | 2 216 |
| 30 oct., 10 h | saut | 1 200 s | 1 200 s | 2 782 | 2 782 | 0 | 0 | 224 | 224 |
| 30 oct., 10 h | dérive | 1 168 s | 1 200 s | 2 721 | 2 782 | 0 | 0 | 1 878 | 1 878 |
| 30 oct., 16 h | saut | 1 200 s | 1 200 s | 2 799 | 2 799 | 57 | 57 | 130 | 128 |
| 30 oct., 16 h | dérive | 1 222 s | 1 200 s | 2 876 | 2 885 | 99 | 99 | 1 990 | 1 990 |
| 30 oct., 22 h | saut | 1 200 s | 1 200 s | 6 139 | 6 139 | 69 | 69 | 220 | 195 |
| 30 oct., 22 h | dérive | 1 218 s | 1 500 s | 6 477 | 6 446 | 69 | 69 | 1 702 | 1 737 |
| 17 nov., 04 h | saut | 1 200 s | 1 200 s | 5 307 | 5 307 | 0 | 0 | 175 | 177 |
| 17 nov., 04 h | dérive | 1 254 s | 1 500 s | 5 148 | 5 269 | 0 | 0 | 2 666 | 2 095 |
| 17 nov., 10 h | saut | 1 200 s | 1 200 s | 2 157 | 2 157 | 0 | 0 | 212 | 210 |
| 17 nov., 10 h | dérive | 1 344 s | 1 500 s | 2 385 | 2 097 | 0 | **11** | 2 165 | 2 190 |
| 17 nov., 16 h | saut | 1 200 s | 1 200 s | 2 490 | 2 490 | 0 | 0 | 180 | 173 |
| 17 nov., 16 h | dérive | 1 101 s | 1 500 s | 2 490 | 2 667 | 0 | 0 | 2 370 | 2 377 |
| 17 nov., 22 h | saut | 1 200 s | 1 200 s | 3 189 | 3 189 | 2 | 2 | 2 019 | 2 019 |
| 17 nov., 22 h | dérive | 1 290 s | 1 500 s | 3 225 | 3 604 | 6 | **81** | 1 841 | 1 844 |
| **Total, 8 sauts** | | | | 33,9 % | 33,9 % | **128** (4 épisodes) | **128** (4 épisodes) | 3 442 | 3 378 |
| **Total, 8 dérives** | | | | 34,3 % | 35,0 % | **174** (5 épisodes) | **260** (6 épisodes) | 17 625 | 16 327 |

Le saut est posé à 1 200 s, la dérive va de 600 à 1 800 s (3 mm par minute).

- **Le critère « zéro » n'est pas tenu** : 388 époques de fausse fixation du VBS+ avec la veille adaptative
  sur les 16 passages (10 épisodes), contre 302 avec la veille livrée (9 épisodes).
- **Sur les sauts, les deux veilles font exactement pareil** : le saut de 17 cm est vu à l'époque même par le
  chemin des sauts, qui est le même. Les 128 époques fausses viennent d'épisodes qui suivent l'écartement de
  la base (les rovers sont alors servis de plus loin) ; ils existent avec les deux veilles.
- **Sur les dérives, la veille adaptative écarte la base plus tard** : à 3,0 ou 4,5 cm de dérive (elle juge
  toutes les cinq minutes), contre 2,5 à 3,7 cm pour la veille livrée. Deux passages en ont des fausses
  fixations de plus (0 → 11 et 6 → 81) : dans le second, AGDS, à 1,9 km de la base, suit la base qui dérive
  pendant trois minutes et demie de plus. Aucun passage n'en a moins.
- À côté, la base seule et le VRS, qui n'ont pas de veille, font 3 400 époques fausses sur les sauts et
  16 000 à 17 600 sur les dérives : avec l'une ou l'autre veille, le VBS+ en retire 96 à 99 %.

**Constat hors critère : avec trois heures de chauffe, le VBS+ rend moins qu'avec un quart d'heure.** Mêmes
passages, mêmes heures, veille livrée dans les deux cas (base seule et VRS ne bougent pas) :

| VBS+, premier rover | Chauffe de 15 minutes (sujet A) | Chauffe de 3 heures |
|---|---:|---:|
| Languedoc, 240 passages : époques fixées | 30,1 % | 26,6 % |
| …époques de fausse fixation | 1 150 | 2 112 |
| Alsace du 18 novembre, 47 passages communs : époques fixées | 18,4 % | 8,2 % |
| …époques de fausse fixation | 1 061 | 379 |

La cause visible dans les journaux : les bases écartées à tort par la veille livrée **s'accumulent**. En
quatre heures, elle en écarte 229 dans le Languedoc (0,8 par base et par jour, trois fois le taux mesuré au
§ 7.3 sur des fenêtres de 40 minutes) et 213 en Alsace (3,8 par base et par jour), et moins de la moitié
reviennent (94 et 48). Le VBS+ sert alors de plus loin, ou ne sert plus. Les passages de 75 minutes du
sujet A et de la mission précédente ne laissaient pas à ce défaut le temps de se voir ; le § 9.4 ne l'avait
pas vu non plus (son réseau n'a eu que 3 bases écartées en 24 heures). Réserve de cette première lecture :
les deux séries ne sortaient pas du même binaire. La confirmation suit.

**Confirmation avec le même binaire (amendement I, `protocole-2-I.md`).** Les 288 passages ont été rejoués
avec une chauffe de 15 minutes par le binaire qui avait fait la série à 3 heures (`vp_banc_d6`, commit
`31efe1e5`). Contrôle : ses compteurs sont égaux, passage par passage, à ceux de la série du sujet A sortie
d'un autre binaire (240 passages sur 240 dans le Languedoc, 47 sur 47 en Alsace) ; les deux binaires
faisaient donc bien la même chose. Veille livrée, premier rover, mêmes passages, mêmes heures notées :

| | Chauffe de 15 minutes | Chauffe de 3 heures | Écart |
|---|---:|---:|---:|
| **Languedoc, 240 passages, 5 jours** : VBS+, époques fixées | 30,1 % | 26,6 % | −3,5 points [−4,7 ; −2,6] |
| …VBS+, époques de fausse fixation (épisodes) | 1 150 (44) | 2 112 (45) | +962 [−125 ; +2 020] |
| …base seule, époques fixées | 31,0 % | 31,0 % | 0,0 |
| …VRS, époques fixées | 32,4 % | 32,5 % | +0,1 |
| …bases écartées pendant la chauffe, puis revenues | 0, 0 | 200, 70 | |
| …bases écartées pendant l'heure notée, puis revenues | 26, 1 | 29, 24 | |
| …bases hors service au début de l'heure notée, par passage | 0,00 | 0,54 | |
| **Alsace du 18 novembre, 48 passages** : VBS+, époques fixées | 18,1 % | 8,5 % | −9,6 points |
| …VBS+, époques de fausse fixation (épisodes) | 1 075 (30) | 387 (15) | −688 |
| …base seule, époques fixées | 13,9 % | 13,9 % | 0,0 |
| …VRS, époques fixées | 20,0 % | 20,5 % | +0,5 |
| …bases écartées pendant la chauffe, puis revenues | 8, 0 | 185, 20 | |
| …bases écartées pendant l'heure notée, puis revenues | 88, 0 | 28, 28 | |
| …bases hors service au début de l'heure notée, par passage (sur 7) | 0,17 | 3,44 | |

Entre crochets : intervalle à 95 % par bootstrap sur les cinq jours (10 000 tirages, graine 20261123). Par
jour, dans le Languedoc, le VBS+ perd de 2,5 à 5,7 points de fixation, les cinq jours sur cinq.

- **I1, « le VBS+ fixe moins après trois heures » : confirmé.** −3,5 points dans le Languedoc (l'intervalle
  exclut zéro) et −9,6 points en Alsace ; le seuil écrit d'avance était 2 points dans chaque région.
- **I2, « la cause est l'accumulation des bases écartées » : confirmé dans le Languedoc, pas tout à fait à la
  lettre en Alsace.** Dans les deux régions il y a bien plus de bases hors service au début de l'heure notée
  (0 → 0,5 par passage ; 0,2 → 3,4 sur 7) et la base seule ne bouge pas. Mais le témoin VRS bouge de
  0,52 point en Alsace, pour une limite écrite à 0,5. Je le compte donc comme non tenu à la lettre en Alsace,
  même si le sens ne fait pas de doute.
- **Les bases écartées ne reviennent pas assez.** En trois heures de chauffe, la veille livrée écarte 200
  fois une base dans le Languedoc et n'en rend que 70 ; en Alsace 185 et 20. En Alsace, près de la moitié du
  réseau (3,4 bases sur 7) est hors service quand l'heure notée commence.
- **Sur 24 heures** (exécutions du § 9, déjà faites) : en Alsace, 13 écartements et 11 retours, jusqu'à 5
  bases sur 7 hors service en même temps (de 11 h à 16 h), des absences de 56 à 538 minutes (médiane
  d'environ 4 heures) ; dans le Languedoc, 3 écartements, jamais plus d'une base hors service.
- En Alsace, le VBS+ a moins d'époques fausses après trois heures (387 contre 1 075) : c'est qu'il fixe deux
  fois moins, pas qu'il se trompe moins.

C'est le chiffre le plus utile de ce paragraphe pour un service réel, qui tourne des jours. Aucun réglage
livré n'a été changé : décision 7 du § 11.

### 7.5 Jour agité (sans critère)

Le 20 janvier 2026, jour le plus agité de l'année, un seul des huit réseaux a pu être joué (la base AUBU n'a
pas de coordonnée publiée en janvier) : sept bases, 5 jours-base jugés. Le détecteur de plan y fait
**5 fausses alertes (1,0 par base et par jour)**, celui de hauteur 7 (1,4). Le seuil adaptatif **ne tient pas
son taux un jour agité** : le niveau des bases bouge alors plus vite que la fenêtre de six heures ne
l'apprend. Une seule journée-réseau, avec des stations qui n'ont que le GPS : c'est un constat, pas une
mesure fine.

## 8. Sujet E : la dérive lente en hauteur, par le mode commun

### 8.1 Ce qui a été construit

Le module `src/vp_commune.c` : à chaque époque, la hauteur de chaque base est estimée sur tout le réseau à la
fois, à partir des liaisons dont les ambiguïtés sont fixées, avec **une seule troposphère régionale** (une
pente vers l'est, une pente vers le nord, un terme selon l'altitude) ; la moyenne des hauteurs est posée à
zéro, et l'écart propre à une base est suivi par le détecteur du sujet D (hauteur seule).

### 8.2 Ce que la mise au point a montré

**La hauteur lue ainsi n'est pas assez stable.** Sur une base immobile, la moyenne de cinq minutes de sa
hauteur varie d'une heure à l'autre de 2,4 cm (médiane) à 7,7 cm (95 %), et jusqu'à 15 cm : la hauteur et la
troposphère se ressemblent trop dans les mesures (l'une varie comme le sinus de l'élévation, l'autre comme
son inverse), et ce que la troposphère réelle a de non plan passe dans la hauteur, amplifié. Une dérive de
2 cm/h est noyée dedans :

| Détecteur de hauteur (jeu de mise au point, 43 jours-base, 9 dérives de 2 cm/h et 20 sauts de 5 cm) | Fausses alertes par base et par jour | Dérives vues | Sauts de 5 cm vus |
|---|---:|---:|---:|
| hauteur du réseau à troposphère commune, marge 4 | 0,81 | 25 % | 20 % |
| …marge 6 | 0,33 | 0 % | 5 % |
| …**marge 8 (gelé)** | **0,07** | **0 %** | 0 % |
| hauteur de la veille livrée (ambiguïtés flottantes), marge 4 | 0,56 | 38 % (12 % avant 4 cm) | 55 % |
| …marge 6 | 0,05 | 12 % (aucune avant 5 cm) | 30 % |

Ni l'une ni l'autre des deux hauteurs disponibles ne permet de voir 2 cm/h avant 5 cm avec moins d'une
fausse alerte par base et par semaine. Le réglage gelé (marge 8) tient le critère des fausses alertes et ne
voit pas les dérives : il est dit dans l'amendement, avant l'épreuve, que le critère E1 ne sera pas tenu.

### 8.3 Épreuve, réglages gelés

Mêmes journées sans panne qu'au sujet D ; 100 dérives verticales de 2 cm/h par région, tirées au sort (mêmes
graines), fenêtres de six heures.

| Critère | Alsace, 18 novembre | Languedoc, cinq jours | Tenu ? |
|---|---|---|---|
| **E1** : dérive de 2 cm/h signalée avant 5 cm dans 90 % des cas | **2 %** (2 sur 100) | **1 %** (1 sur 100) | **non** |
| **E2** : au plus 1 fausse alerte par base et par semaine (0,14 par jour) | 0,13 (6 en 46 jours-base ; borne haute 0,26) | 0,10 (24 en 240 jours-base ; borne haute 0,14) | **oui**, de justesse |

**Le détecteur ne passe pas le critère E1, ni en Alsace ni dans le Languedoc**, et de très loin. La dérive
lente en hauteur reste non détectée. Ce n'est pas le détecteur qui est en cause mais le signal : avec une
troposphère régionale commune, la hauteur d'une base immobile varie d'elle-même de plusieurs centimètres
d'une heure à l'autre, autant que la dérive à voir. Le mode commun retire bien la troposphère qui est commune
(l'essai `une_hauteur_qui_change_se_lit_sur_sa_base_et_la_troposphere_qui_change_ne_touche_pas_les_hauteurs`
le montre), mais pas ce que la troposphère réelle a de local, et c'est ce reste qui domine.

Ce qu'il faudrait, et qui n'a pas été fait : suivre la troposphère de chaque base dans le temps (un retard
zénithal par base, qui évolue lentement, estimé sur des heures) au lieu de la refaire à chaque époque, ou
disposer d'une troposphère extérieure. C'est un chantier à part entière, de la taille de cette mission.

## 9. Sujet F : service continu de 24 heures

### 9.1 Ce qui a tourné

Le service VBS+ complet (veille, cœur réseau, fabrication, sortie RTCM, journal des métriques) et ses deux
rovers d'évaluation, **une journée entière en une seule exécution**, sans remise à zéro : 86 400 époques, sept
bases, **vingt rovers**, un seul cœur (le programme n'a qu'un fil). Les mesures sont lues au fil de l'eau, un
quart d'heure à la fois. Cinq exécutions :

| Exécution | Jour et réseau |
|---|---|
| référence Languedoc | 30 octobre ; AGDE, MTP2, HOLA, PARD, LACA, STMR, AIGL ; les 20 rovers du réseau |
| référence Alsace | 14 novembre ; DRUL, BRM2, WLBH, DBMH, BAL2, RIXH, AUBU ; 20 rovers |
| base coupée une heure | Languedoc, AGDE muette de 10:00 à 11:00 |
| redémarrage, état perdu | Languedoc : une exécution de 00:00 à 12:00, puis une autre lancée à 12:00 sans rien reprendre |

À dire : le poste était très chargé pendant ces exécutions (douze à quatorze calculs pour huit cœurs). Les
temps sont des temps de calcul du programme, pas des temps d'horloge ; ils sont donc peu sensibles à la
charge, mais pas insensibles.

### 9.2 Mesures

| Mesure | Languedoc | Alsace |
|---|---:|---:|
| **Mémoire** après une heure / à la fin / maximum | 476 / 474 / 589 Mo | 467 / 501 / 560 Mo |
| …pente après la première heure | −0,06 % par heure | +0,13 % par heure |
| **Temps de calcul du service par époque**, 20 rovers (veille, cœur réseau, quatre voies, sortie RTCM, journal) : médiane / 99 % | **10,4 ms / 14,9 ms** | **7,6 ms / 17,0 ms** |
| …avec les deux rovers d'évaluation des vingt rovers sur les quatre voies : médiane / 99 % | 60,7 ms / 91,1 ms | 88,5 ms / 124,1 ms |
| Époques de plus de 0,5 s | **1** sur 86 400 (6,7 s) | **1** sur 86 400 (7,0 s) |
| **Erreur d'horloge de la grille de sortie** | 0,000 ms | 0,000 ms |
| Époques de sortie hors grille, répétées ou en arrière | 0 | 0 |
| **Trous du flux** (20 rovers × 24 h) | 49 trous, 97 époques, le plus long 2 s | 36 trous, 65 époques, le plus long 2 s |
| Époques-rover servies | 99,994 % | 99,996 % |
| Bases écartées par la veille en 24 h (sans panne) | 3 | 13 |
| Débit de sortie par rover | 494 octets par seconde | 579 octets par seconde |

- **La cadence d'une seconde est tenue très largement** : le service demande 10 ms de calcul par époque pour
  vingt rovers, soit 1 % d'un cœur ; 99 % des époques sont sous 17 ms. Le gros du temps de la mesure (60 à
  90 ms) est celui des rovers d'évaluation du banc, qui n'existent pas dans un service réel.
- **L'époque isolée de 6,7 s** (une dans chaque exécution de référence) n'est pas du calcul : les mêmes
  mesures rejouées trois fois (exécution « matin », exécution « base coupée », et le segment seul de 04:00 à
  04:45) donnent 105 à 120 ms au plus pour cette époque. C'est le poste surchargé (mémoire d'échange
  utilisée). À la lettre, le critère « aucune époque au-delà d'une seconde » n'est pas tenu dans ces deux
  exécutions ; il l'est dans les trois autres.
- **Pas de fuite de mémoire** : la pente est de l'ordre du dixième de pour cent par heure, dans les deux
  sens.
- **Les trous** ne sont pas des pannes : ce sont les ruptures voulues du service, deux secondes sans
  correction pour un rover quand le VBS+ change sa base de référence (39 ruptures voulues comptées par le
  service dans le Languedoc). Ils touchent un ou deux rovers à la fois, jamais tous. À la lettre, « aucun
  trou » n'est pas tenu : 49 trous de 2 s en 480 heures-rover.

### 9.3 Coupure d'une base, retour, redémarrage

| Épreuve | Mesure |
|---|---|
| **AGDE muette de 10:00 à 11:00** | Les rovers de son triangle passent aussitôt sur la base seule ou sur le plan des bases restantes : aucun rover n'est privé de correction. |
| …fausses fixations du VBS+ de 10:00 à 11:30, contre la référence | **un épisode de plus** : MNTP, à 10:35, 51 époques à 11 cm en hauteur (second rover : 111 époques à 14 cm au même moment). Les deux autres épisodes de la période existent aussi dans la référence. |
| **Retour de la base** à 11:00 | Elle sert de nouveau dans un triangle **11 à 12 minutes** après son retour (le temps que le cœur réseau refixe ses liaisons) ; entre-temps les rovers restent servis par la base seule, la proximité ou le plan. |
| **Redémarrage à 12:00, état perdu** | Les vingt rovers sont servis **dès la première époque** (base seule ou proximité). Premier service par un triangle : 13 à 20 minutes après pour les rovers à deux constellations. Première fixation : 18 minutes en médiane, 58 minutes pour 90 % des rovers qui fixent (16 sur 20). |

### 9.4 Le continu contre les passages de 75 minutes

Pour les trois rovers servis par le même réseau dans les deux cas (30 octobre, époques fixées du VBS+,
premier rover) :

| Rover | 24 heures en continu | …aux heures des passages | Passages de 75 minutes |
|---|---:|---:|---:|
| SET1 | 71,6 % | 81,9 % | 81,5 % |
| AGDS | 44,3 % | 42,4 % | 48,8 % |
| PALI | 42,4 % | 35,4 % | 39,6 % |

Le service continu rend à peu près ce que rendent les passages aux mêmes heures : rejouer par passages de 75
minutes ne flattait pas le VBS+. Les heures non rejouées jusqu'ici (la nuit) fixent moins bien pour SET1.
Cela vaut pour ce réseau, où la veille n'a écarté que 3 bases en 24 heures : sur l'ensemble des réseaux,
trois heures de service font baisser le VBS+ (§ 7.4, constat hors critère).

### 9.5 Critères du sujet F

| Critère | Résultat |
|---|---|
| **F1** mémoire : pas plus de 1 % par heure | **Tenu** (−0,06 à +0,13 % par heure ; maximum 589 Mo) |
| **F2** calcul : 99 % des époques sous 0,5 s, aucune au-delà de 1 s, vingt rovers, un cœur | 99 % sous 0,5 s : **tenu** (17 ms pour le service, 124 ms avec les rovers d'évaluation). Aucune au-delà de 1 s : **non tenu à la lettre** dans deux exécutions (une époque de 6,7 s chacune, due au poste surchargé, non reproduite) ; à refaire sur un poste au repos |
| **F3** flux : aucun trou, erreur de grille d'au plus 0,5 ms | Grille : **tenu** (0,000 ms). Trous : **non tenu à la lettre** (49 ruptures voulues de 2 s en 24 h pour 20 rovers) |
| **F4** coupure d'une base : aucune fausse fixation du VBS+ de plus | **Non tenu** : un épisode de plus (MNTP, 51 époques) |

**Réponse à la question posée** : oui, la cadence d'une seconde est tenue sur un cœur avec vingt rovers, avec
une marge de l'ordre de cent ; et le flux n'a pas d'autre trou que les ruptures de deux secondes que le
service fait exprès quand il change de base de référence.

## Ce que ces mesures ne disent pas pour chaque usage

Contexte d'usage décidé par le propriétaire (24/11/2026). Le produit vise le rover d'arpentage, le robot
tondeuse, le tracteur, le drone aérien, le drone maritime et d'autres rovers terrestres ou marins. Deux
régimes : **A**, terrestre et proche (réseau dense de bases, lignes de base de 10 à 30 km) : c'est le terrain de
ce rapport ; **B**, maritime et zones isolées (plus de 50 km, ou corrections de type PPP-RTK) : suivi par
d'autres agents, **non abordé ici** (les tranches au-delà de 50 km des tableaux ne valent pas pour lui).

**Toutes les mesures de ce rapport viennent de stations fixes de bonne qualité** : récepteurs et antennes
géodésiques du RGP, posés sur des piliers ou des toits, ciel dégagé, une mesure par seconde. Les « rovers » sont
des stations permanentes servies comme des rovers. Le rover d'évaluation ne suppose rien du mouvement (il
recalcule la position à chaque époque), mais **l'antenne ne bouge pas**. Trois choses ne sont donc pas
couvertes, pour aucun usage :

- **le mouvement** : vitesse, virages, vibrations, inclinaison de l'antenne ;
- **le ciel masqué** : arbres, toits, façades, engin lui-même ;
- **les récepteurs et antennes bas coût**, côté rover comme côté base (les bases sont celles de l'IGN, pas des
  bases de particuliers).

| Usage | Ce que ces mesures disent | Ce qu'elles ne disent pas |
|---|---|---|
| **Arpentage** (canne, trépied) | Le cas le plus proche des données : antenne immobile, ciel dégagé. Taux de fixation, fausses fixations et hauteur par distance à la base valent comme ordre de grandeur pour un récepteur géodésique | Récepteur bas coût et petite antenne ; canne inclinée ; levé sous les arbres ou contre une façade ; temps de reprise du fixe après un masque |
| **Robot tondeuse** | Ce que la correction contient à 10–30 km d'un réseau dense, et la tenue du service dans la durée | Antenne près du sol (réflexions du sol), haies et murs, masques répétés, reprise du fixe après chaque masque, récepteur bas coût : rien de cela n'est mesuré |
| **Tracteur** | Idem ; continuité du flux et cadence du service (§ 9) | Vibrations, roulis en dévers (l'antenne n'est pas au-dessus de l'outil), demi-tours en bout de champ, lisières ; la reprise rapide du fixe **sans fausse fixation**, critère clé de ce régime, n'est mesurée qu'à l'arrêt (départ à froid toutes les dix minutes) |
| **Drone aérien** | L'effet de l'altitude sur la correction (§ 6) : un rover plus haut ou plus bas que les bases reçoit une troposphère mal extrapolée, ce qui vaut aussi pour un drone | Dynamique forte, virages inclinés qui masquent des satellites, vibrations, altitude qui change pendant le vol |
| **Drone maritime, rovers marins** | Rien : régime B, non abordé | Lignes de base longues, réflexions sur l'eau, roulis et tangage |

Ce qui ne dépend pas du rover, et reste donc valable pour tous les usages du régime A : ce que fait le
**service** (la veille et ses fausses alertes, les bases écartées qui s'accumulent, l'extrapolation au bord du
réseau, la cadence et la mémoire). Ce qui en dépend entièrement : les taux de fixation et les fausses
fixations, qui sont ceux de deux rovers logiciels sur des mesures de stations géodésiques. Aucun de ces chiffres
ne doit être lu comme la performance d'une tondeuse, d'un tracteur ou d'un drone.

## 10. Tableau des critères

| Sujet | Critère | Tenu ? | En une ligne |
|---|---|---|---|
| A | **A1** VBS+ au plus autant de fausses fixations que le VRS, par tranche | **non** | plus d'épisodes entre 15 et 50 km (84 contre 58 jusqu'à 50 km) ; moins au-delà de 50 km, où il ne sert pas |
| A | **A2** zéro fausse fixation sur saut et dérive en plan injectés | **non, de peu** | zéro sur 7 passages sur 8 ; 28 époques sur le huitième, après l'écartement de la base |
| A | **A3** taux d'époques fixées au moins égal à celui du VRS | **non tel qu'écrit**, oui jusqu'à 50 km | 31,5 % contre 33,8 % toutes distances ; 36,8 % contre 36,0 % jusqu'à 50 km |
| B | **B1** même classement des voies pour les deux rovers | **non** (Languedoc), oui (Alsace du 18 novembre) | le second rover met le VBS+ nettement devant |
| B | **B2** même signe des écarts de fausses fixations | **oui en épisodes jusqu'à 50 km**, non en époques | les deux rovers : le VBS+ a plus d'épisodes, aux mêmes stations |
| B | **B3** plafond du second rover ≥ 95 % à moins de 2 km, sans fausse fixation | taux **oui** (99 %), « sans fausse fixation » **non** | 2 épisodes (19 époques) sur MNTP |
| C | (pas de critère) | – | le « biais de 10 cm » vient du premier rover d'évaluation ; le vrai défaut du VBS+ est l'extrapolation au bord sans l'altitude |
| C | **H1 à H6** terme d'altitude sur tous les passages (amendement H, § 6.6) | H1 et H5 **oui** ; H2, H4, H6 **non** ; H3 oui pour un rover seulement | épisodes −31 % et −36 % dans le Languedoc, mais 11 et 24 passages pires, et l'Alsace empire : **à reprendre** |
| D | **I1, I2** effet de trois heures de service (amendement I, § 7.4) | I1 **confirmé** ; I2 confirmé dans le Languedoc, pas à la lettre en Alsace | VBS+ fixé −3,5 points (Languedoc) et −9,6 (Alsace) ; la veille livrée écarte 200 fois une base et n'en rend que 70 |
| D | **D1** au plus 0,1 fausse alerte par base et par jour | **oui** en Alsace (0,043), **non** dans le Languedoc (0,155) | veille livrée : 5,0 et 0,26 |
| D | **D2** saut de 5 cm écarté en 60 s dans 95 % des cas | **non** en Alsace (79 %), **oui** dans le Languedoc (95 %) | à l'époque même, ou pas du tout |
| D | **D3** dérive de 2 cm/h écartée avant 4 cm dans 90 % des cas | **non** (39 % et 76 %) | annoncé à l'amendement |
| D | **D4** pas de fausse fixation de plus qu'avec la veille livrée | **non** | 2 passages sur 240 (Languedoc) et 3 sur 48 (Alsace) en ont plus ; sur les sauts de 17 cm et dérives de 6 cm, 388 époques fausses (302 avec la veille livrée) au lieu de zéro |
| E | **E1** dérive verticale de 2 cm/h signalée avant 5 cm dans 90 % des cas | **non** (2 % et 1 %) | la hauteur lue varie d'elle-même d'autant |
| E | **E2** au plus 1 fausse alerte par base et par semaine | **oui**, de justesse (0,13 et 0,10 par jour) | |
| F | **F1** mémoire stable | **oui** | ±0,1 % par heure, 589 Mo au plus |
| F | **F2** cadence : 99 % sous 0,5 s, aucune époque au-delà de 1 s | 99 % : **oui** ; aucune : **non à la lettre** | service : 10 ms par époque pour 20 rovers ; une époque de 6,7 s due au poste, non reproduite |
| F | **F3** aucun trou, grille à 0,5 ms près | grille **oui** ; trous **non à la lettre** | 49 ruptures voulues de 2 s en 24 h |
| F | **F4** base coupée une heure : aucune fausse fixation de plus | **non** | un épisode de plus (51 époques) |
| G | (pas de critère) | – | 72 jours pour établir un écart de 20 % ; cinq jours n'établissent que 76 % |

Passages brûlés : ceux de SET1 (vérité fausse de 51 cm, § 3.1), remplacés par un rejeu à hauteur d'antenne
ignorée, dit comme tel. Protocole modifié après coup : jamais sur un critère ; trois précisions datées, toutes
commitées seules avant la mesure qu'elles encadrent (LACA, établissement du détecteur, réglages gelés des
sujets D et E).

## 11. Bilan

### Fait et testé

- Protocole et amendements commités seuls avant toute mesure du sujet qu'ils encadrent.
- **Second rover d'évaluation**, indépendant du premier, gelé avant le Languedoc ; essais `t_rover2` (12).
- **Sujet A** : 360 passages du Languedoc, deux rovers, pannes injectées, chaque épisode de fausse fixation
  listé (`episodes-languedoc.md`) et classé par régime du VBS+.
- **Sujet B** : les deux rovers sur les mêmes passages (Languedoc et Alsace du 18 novembre).
- **Sujet C** : cas d'étude à la sonde, 44 couples rover – base, trois remèdes mesurés.
- **Sujet D** : détecteur à seuils adaptatifs (`vp_adapt`, essais `t_adapt`, 13), réglé sur l'Alsace du
  14 novembre, éprouvé sans retouche sur l'Alsace du 18 novembre et le Languedoc (48 journées-réseau sans
  panne, 400 pannes tirées au sort).
- **Sujet E** : réseau à troposphère commune (`vp_commune`, essais `t_commune`, 6), 200 dérives verticales
  tirées au sort.
- **Sujet F** : cinq exécutions de 12 à 24 heures, vingt rovers.
- **Sujet G** : épisodes, bootstrap par jour, puissance du banc (`reel/episodes.py`).
- Outillage : lecture d'une journée au fil de l'eau (essai d'égalité au bit près avec la lecture d'un bloc),
  pannes posées par le temps, refus d'un dérangement impossible à poser sur une scène lue par tranches
  (essai dans `t_reel`, 11), outil de mutation (`vp_rover2` 69 %, `vp_commune` 73 % ; sur le code final :
  `vp_adapt` 68 %, `vp_veille` 46 %, `vp_reel` 45 % de mutants tués, § 1.4).
- Contrôles à chaque partie : gcc-14 et clang-18 en `-std=c23 -Wall -Wextra -Wpedantic -Werror`, ASan et
  UBSan sur tous les essais, fuzz (sept cibles, dont deux nouvelles).

### Fait mais non essayé sur du vrai matériel

Tout. Ce sont des rejeux de mesures publiques de stations permanentes (RGP), jugés par deux rovers logiciels.
Aucun récepteur de terrain, aucun flux réel, aucune connexion au serveur d'essai, à la station d'essai, à crtk.net ni à Centipède.

### Pas fait, ou fait en partie

- **Critère D4** : mesuré dans ses deux moitiés, non tenu (§ 7.4). Avec le premier rover seulement.
- **Outil de mutation** : repassé sur le code final (§ 1.4), mais les survivants de `vp_veille.c` et de
  `vp_reel.c` (plus d'un sur deux) n'ont pas été relus un par un et aucun essai n'a été ajouté pour eux.
- **Effet de la durée de service sur le VBS+** : confirmé (§ 7.4), cause visible, **aucun remède essayé**.
- **Terme d'altitude au bord du réseau** (amendement H) : mesuré (§ 6.6), verdict « à reprendre ». Il n'a pas
  été corrigé (aucune ligne de code changée pour ce sujet), et la liste des passages qui empirent n'a pas été
  croisée avec le régime du VBS+.
- **Jour agité** des sujets D et E : un seul réseau sur huit (coordonnée manquante en janvier).
- **Sujet E** : le détecteur demandé est construit et ne marche pas ; ce qui permettrait de voir une dérive
  verticale lente (troposphère de chaque base suivie dans le temps) n'est pas fait.
- **Sujet D** : le réglage n'a pas été refait par réseau ; les 21 % de sauts de 5 cm non vus en Alsace ne
  sont pas expliqués.
- **Sujet C** : la raison pour laquelle le premier rover valide une hauteur fausse de 10 cm n'est pas
  cherchée plus loin (c'est le rover du dépôt, hors de mes dossiers) ; le terme d'altitude n'est pas corrigé.
- **Sujet F** : pas d'exécution sur un poste au repos pour confirmer qu'aucune époque ne dépasse la seconde.
- Les pannes « sans critère » des amendements (dérive verticale de 1 cm/h, saut vertical de 5 cm) n'ont été
  jouées que sur le jeu de mise au point.

### Décisions qui appartiennent au propriétaire

1. **Le régime « au bord du réseau » du VBS+.** C'est de là que viennent ses fausses fixations en plus (38
   épisodes sur 50 pour un rover, 110 sur 126 pour l'autre). Trois voies mesurées, aucune sans passage pire :
   allumer le terme d'altitude (−40 % d'épisodes, à corriger d'abord) ; ne plus extrapoler au bord (excellent
   pour un rover qui fixe volontiers, mauvais pour un rover lent) ; ne rien changer. Je recommande de
   reprendre le terme d'altitude en premier : c'est la cause, et il ne coûte pas d'époques fixées.
   *Mesuré depuis sur tous les passages (§ 6.6) : −31 % et −36 % d'épisodes dans le Languedoc, mais 11 et 24
   passages pires, des fausses fixations dans des passages qui n'en avaient pas, et l'Alsace qui empire.
   Verdict écrit d'avance : « à reprendre ». Tel qu'il est, il ne peut pas devenir un réglage livré.*
2. **Quel rover sert de juge.** Les deux rovers d'évaluation ne classent pas les voies de la même façon. Le
   second ressemble davantage à un récepteur moderne (99 % de fixation de près, six satellites exigés). Je
   recommande de garder les deux dans le banc et de ne retenir que les conclusions sur lesquelles ils
   s'accordent ; un essai sur un vrai récepteur (UM980) trancherait.
3. **La veille adaptative.** Elle divise par cent les fausses alertes en Alsace, n'apporte presque rien dans
   le Languedoc, voit mal une dérive lente et ne tient pas un jour agité. Branchée, elle rend des bases plus
   vite et le VBS+ fixe un peu plus, mais quelques passages ont alors plus de fausses fixations (critère D4
   non tenu, § 7.4). Elle est éteinte par défaut. La mettre en service demande un réglage par réseau, ou
   d'accepter ses limites. *Décidé par le propriétaire le 24/11/2026 : elle reste éteinte par défaut.*
4. **La dérive lente en hauteur** reste non détectée après deux missions. *Décidé par le propriétaire le
   24/11/2026 : documentée comme limite connue* (README de `c_port/vbs-plus`, « Limites connues »). La voir
   demanderait un autre chantier (troposphère par base suivie dans le temps).
5. **SET1** : la hauteur d'antenne de son fichier de mesures ne s'accorde pas avec sa coordonnée publiée
   (51 cm). *Décidé par le propriétaire le 24/11/2026 : rien n'est signalé à l'IGN.* La vérification
   indépendante demandée est au § 3.1.
6. **Nombre de jours.** Pour confirmer un écart de 20 % de fausses fixations entre le VBS+ et le VRS, il faut
   environ 72 jours rejoués sur un réseau. À décider avant de retoucher un réglage sur la foi de quelques
   jours.
7. **Les bases écartées à tort qui s'accumulent.** Après trois heures de service, la veille livrée a écarté
   assez de bases pour que le VBS+ fixe nettement moins : −3,5 points dans le Languedoc, −9,6 en Alsace,
   confirmé avec le même binaire (§ 7.4). Elle écarte 200 fois une base en trois heures et n'en rend que 70
   (Languedoc) ; 185 et 20 en Alsace. Aucun remède n'a été essayé. C'est sans doute le
   défaut le plus gênant pour un service qui tourne en continu, et aucune des deux veilles ne le règle
   sans contrepartie.
   *Suite : un autre réglage de la veille (bruit du filtre 12 mm, seuil en plan 2,0 cm) a été retenu le
   29/11/2026, mesuré, puis refusé par le propriétaire le 04/12/2026. Mesuré dans `docs/reel/resultats-3.md` : deux à trois fois moins de bases
   écartées par passage d'une heure en Alsace, mais 29 % de moins seulement sur 24 heures d'affilée (bases hors
   service 38 % → 30 % du temps) et 9 % de moins sur deux réseaux jamais vus. Avec ce réglage comme avec le
   réglage livré, les bases écartées s'accumulent.*
