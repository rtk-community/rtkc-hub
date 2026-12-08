# Banc IGS : trois stations, jour 2026-299 (26/10/2026)

Premier passage réel du jeu 2 (`bench/mrtklib/jeux/igs.sh`), lancé une seule fois par cas le 10/11/2026
sur le PC Windows (Docker Desktop, image `bench/mrtklib/Dockerfile`), depuis `main` à jour
(`e54c3f7`) + #28 + #39. Le moteur n'a pas été modifié.

- Stations : ZIM200CHE (Zimmerwald), WTZR00DEU (Wettzell), BRUX00BEL (Bruxelles).
- 24 h à 30 s (2880 époques), PPP-AR statique, masque 15°, produits CODE finaux (orbites, horloges,
  OSB), ANTEX igs20.
- Référence : SINEX **final de CODE** (le SINEX combiné IGS n'existe pas dans le dossier semaine
  2442 de BKG ; repli prévu par #39).
- Seuils de `compare.py` : écart à la référence ≤ 20 mm en plan et ≤ 40 mm en hauteur, écart entre
  moteurs ≤ 10 mm, moyenne des 60 dernières minutes.

## Synthèse

Écarts en mm. « Plan / Haut » : écart horizontal et écart vertical (signé) à la référence.

| Station | Systèmes | Fixation gnss-engine | Fixation MRTKLIB | Fausses fix. gnss-engine | Fausses fix. MRTKLIB | gnss-engine plan / haut | MRTKLIB plan / haut | Écart entre moteurs 3D | Contrôles tenus |
|---|---|---|---|---|---|---|---|---|---|
| ZIM200CHE | G | 22 % | 22 % | 0 | 29 | 3 / −44 | 23 / +19 | 67 | 4/7 |
| ZIM200CHE | E | 45 % | 1 % | 0 | 10 | 5 / +5 | 676 / +4609 | 4654 | 4/7 |
| ZIM200CHE | G,E | 9 % | 72 % | 0 | 1 | 5 / −18 | 10 / +17 | 36 | 5/7 |
| WTZR00DEU | G | 25 % | 35 % | 0 | 2 | 4 / −45 | 30 / +205 | 251 | 2/7 |
| WTZR00DEU | E | 63 % | 0 % | 0 | 4 | 6 / +6 | 750 / +5167 | 5216 | 4/7 |
| WTZR00DEU | G,E | 12 % | 72 % | 0 | 1 | 6 / −18 | 21 / +219 | 237 | 3/7 |
| BRUX00BEL | G | 30 % | 25 % | 0 | 0 | 5 / −42 | 13 / +482 | 524 | 4/7 |
| BRUX00BEL | E | 47 % | aucune solution | 0 | — | 6 / +7 | — | — | — |
| BRUX00BEL | G,E | 12 % | 68 % | 0 | 0 | 5 / −14 | 8 / +487 | 502 | 4/7 |

Détail de chaque cas : `<STATION>-<systèmes>.md` (et `.json`, sauf BRUX00BEL-E).

## Ce que disent ces chiffres

1. **Position de gnss-engine : bonne en plan partout** (3 à 6 mm), **jamais de fausse fixation**
   (0 sur les 9 cas).
2. **Hauteur de gnss-engine : un biais propre au GPS.** GPS seul : −42 à −45 mm sur les trois
   stations (au-delà du seuil de 40 mm) ; Galileo seul : +5 à +7 mm ; GPS+Galileo : −14 à −18 mm.
   Le même biais sur trois antennes différentes (TRM59800, LEIAR25.R3, JAVRINGANT_DM) désigne une
   cause commune côté GPS (à chercher : correction d'antenne ou de biais propre aux signaux GPS),
   pas une hauteur d'antenne.
3. **Fixation de gnss-engine faible en GPS+Galileo** : 9 à 12 %, contre 68 à 72 % pour MRTKLIB ;
   alors que gnss-engine fixe mieux que MRTKLIB en Galileo seul (45 à 63 % contre 0 à 1 %). La
   combinaison des deux constellations est le point faible du moteur sur ces données.
4. **MRTKLIB n'est pas une référence fiable dans cette configuration** : Galileo seul hors d'usage
   (écarts de plusieurs mètres, aucune solution à BRUX : il se rabat sur la bande E5a+b, `L8Q`),
   et sa hauteur suit la hauteur d'antenne déclarée (BRUX : +482 mm pour 469 mm déclarés).

## Limite du banc relevée (non corrigée)

`igs.sh` affirme que « l'écart ENTRE moteurs n'en dépend pas » (de la hauteur d'antenne). Les
résultats montrent le contraire : à BRUX (hauteur 0,469 m), MRTKLIB sort le point de référence de
l'antenne et gnss-engine le repère de la station, d'où ~0,5 m d'écart « entre moteurs » qui ne dit
rien des moteurs. À WTZR (0,071 m), la hauteur n'explique qu'une partie de l'écart. Le contrôle
`engines_agree` n'est donc pas interprétable tant que les deux moteurs ne sortent pas le même point.
Corriger demande de choisir où ramener les deux solutions (repère ou ARP) : décision laissée au banc
(#28), pas faite ici.

## Corrections apportées au banc pour ce passage

| Fichier | Problème | Correction |
|---|---|---|
| `compare.py` | quand un moteur ne donne aucune position (BRUX00BEL, Galileo seul, MRTKLIB), le script s'arrêtait sans `resultat.md` : le cas disparaissait des résultats | écrit quand même `resultat.md`, avec « aucune solution » dans la colonne du moteur vide ; code de sortie 2 et pas de JSON, comme avant (`historique.py` attend les deux moteurs) ; essai `SolutionVide` dans `test_banc.py` |

Rien d'autre n'a cassé : adresses, noms de fichiers et décompression (Hatanaka, gzip) ont fonctionné
du premier coup avec les corrections déjà présentes dans #39 (adresse `download.aiub.unibe.ch`,
repli sur le SINEX de CODE). Le message `curl: (22) … 404` de chaque journal est le test
d'existence du SINEX combiné IGS, suivi du repli : attendu, sans effet sur le résultat.

## Deuxième passage : moteur après #54 (10/11/2026)

Mêmes 9 cas, **mêmes fichiers** que le premier passage (aucun nouveau téléchargement), image du
banc reconstruite sur `main` à `01f9fa1` (#54 : secondes intercalaires des signaux, marées
IERS 2010, surcharge océanique, MSM7, encodeurs). Résultats détaillés dans `apres-54/`.

gnss-engine, avant → après #54. « Haut » : écart vertical signé à la référence ; « Plan » : écart
horizontal ; moyenne des 60 dernières minutes, en mm.

| Station | Systèmes | Haut (mm) | Plan (mm) | Fixation | Première fixation | Fausses fixations |
|---|---|---|---|---|---|---|
| ZIM200CHE | G | −44 → −45 | 3 → 3 | 22 → 22 % | 48 → 48 min | 0 → 0 |
| ZIM200CHE | E | +5 → +4 | 5 → 5 | 45 → 44 % | 35 → 35 min | 0 → 0 |
| ZIM200CHE | G,E | −18 → −18 | 5 → 5 | 9 → 9 % | 30 → 30 min | 0 → 0 |
| WTZR00DEU | G | −45 → −46 | 4 → 4 | 25 → 26 % | 40 → 40 min | 0 → 0 |
| WTZR00DEU | E | +6 → +6 | 6 → 5 | 63 → 65 % | 34 → 34 min | 0 → 0 |
| WTZR00DEU | G,E | −18 → −18 | 6 → 5 | 12 → 12 % | 30 → 30 min | 0 → 0 |
| BRUX00BEL | G | −42 → −42 | 5 → 5 | 30 → 31 % | 42 → 42 min | 0 → 0 |
| BRUX00BEL | E | +7 → +6 | 6 → 5 | 47 → 48 % | — → 28 min | 0 → 0 |
| BRUX00BEL | G,E | −14 → −15 | 5 → 5 | 12 → 12 % | 26 → 26 min | 0 → 0 |

BRUX00BEL en Galileo seul : pas de JSON (MRTKLIB sans solution) ; la première fixation du premier
passage n'a pas été conservée (« — »), celle du second est lue dans `gnss.csv`.

**Lecture.** #54 ne change presque rien sur ces données : au plus 1 mm sur les écarts et 2 points
de taux de fixation. **Le biais vertical propre au GPS demeure** (−42 à −46 mm en GPS seul sur les
trois stations, au-delà du seuil de 40 mm ; +4 à +6 mm en Galileo seul) : il ne vient donc ni des
marées, ni de la surcharge océanique, ni des secondes intercalaires. Pistes restantes : correction
d'antenne propre aux fréquences GPS (ANTEX), biais de code ou de phase GPS (OSB), choix des signaux
GPS. La fixation faible en GPS+Galileo est elle aussi inchangée.
