# Protocole, amendement SET1 : vérification indépendante de l'écart de 51 cm

Amendement au protocole `protocole-2.md`, commité seul **avant la mesure de vérification**. Décision du
propriétaire du 24/11/2026 : ne rien signaler à l'IGN ; ajouter au rapport une vérification indépendante de
l'écart de 51 cm en hauteur entre la coordonnée publiée de SET1 et la hauteur d'antenne de son fichier de
mesures, et dire ce qui la contredirait.

## 1. Ce qui est déjà vu

- Sujet A (rapport, § 3.1) : sur les cinq jours, avec la hauteur d'antenne de l'en-tête (0,5 m), toutes les
  voies et les deux rovers placent SET1 51 cm trop bas ; sans elle, 2 mm. Dans tous ces passages, la base la
  plus proche de SET1 était **AGDE**, aux heures 00, 04, 08, 12, 16 et 20.
- En préparant cet amendement (lecture d'en-têtes, aucun calcul de position) : la position approchée écrite
  dans l'en-tête de SET1 est 0,50 m plus bas que sa coordonnée publiée, alors que pour AGDE, MTP2, AGDS, PALI
  et HOLA cet écart en hauteur est de 0 à 5 mm.

## 2. La vérification

Indépendante de ce qui précède par la base, par les heures et par le jeu de bases :

- SET1 servi par le réseau **sans AGDE** (MTP2, HOLA, PARD, LACA, STMR, AIGL, BANN) : la base seule est alors
  **MTP2** (Montpellier, à 29,6 km), jamais utilisée pour SET1 jusqu'ici ;
- à des **heures jamais jouées** : 02 h et 14 h, les 27 octobre et 17 novembre (les deux jours extrêmes) ;
- une fois avec la hauteur d'antenne de l'en-tête, une fois sans ; les deux rovers d'évaluation ; grandeur :
  erreur moyenne en hauteur des époques fixées de la voie « base seule » (`reel/hauteur-bilan.py`) ;
- témoin dans les mêmes passages : la station **MNTP** (Montpellier, à 0,9 km de MTP2), servie comme rover par
  le même réseau, dont la hauteur d'antenne d'en-tête est nulle : elle doit tomber à quelques centimètres dans
  les deux cas.

Limite dite d'avance : la décision « aucun jour nouveau » interdit de télécharger un sixième jour. « Un autre
jour » veut donc dire ici d'autres heures de deux des cinq jours déjà utilisés, avec une autre base.

## 3. Ce qui confirmerait, ce qui contredirait

Le constat est **confirmé** si, pour chaque jour et chaque rover d'évaluation qui fixe au moins 300 époques :
avec la hauteur de l'en-tête, la hauteur moyenne de SET1 est entre −46 et −56 cm ; sans elle, entre −5 et
+5 cm ; et le témoin MNTP reste entre −5 et +5 cm.

Il serait **contredit** par l'un de ces résultats :

- depuis MTP2, SET1 tombe juste (à 5 cm près) **avec** la hauteur de l'en-tête : l'écart viendrait alors du
  couple AGDE – SET1 (coordonnée ou antenne d'AGDE), pas de SET1 ;
- l'écart change de plus de 5 cm d'un jour à l'autre ou d'une base à l'autre : ce ne serait pas une hauteur
  d'antenne constante ;
- le témoin MNTP s'écarte lui aussi de plus de 5 cm : le défaut serait dans la méthode ou dans le réseau.

Hors de portée de cette vérification, et dit comme tel : savoir **lequel** des deux est faux (la coordonnée
publiée ou la hauteur de l'en-tête). Il faudrait la fiche de la station ou une mesure sur place.
